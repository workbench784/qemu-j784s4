/*
 * qtest: behaviour cases of TRM SPRUJ52E 6.7.3.1
 * (VISS top level) on the J784S4 VPAC VISS model
 * (hw/misc/ti-j784s4-vpac-viss.c over hw/misc/ti-j784s4-vpac.c).
 *
 * TRM 6.7.3.1.8.3, Figure 6-57: the raw histogram inside NSF4V is
 * enabled on its own (NSF4VCORE_HIST_CTRL.HIST_EN), independently of
 * VISS_CNTL.NSF4V_EN.  What firmware sees of it: NSF4V_INT_STAT
 * LUT_CFG_ERR (bit 1) for an access to the histogram LUT while the
 * histogram uses it (HIST_EN and LUT_EN), RAWHIST_CFG_ERR (bit 2) for a
 * histogram read begun at HIST_0 and not finished at HIST_127 by the end
 * of the next frame (sheet 248 NSF4V_INT_STAT, HIST_CTRL).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"

#define VPAC0           0x03800000ULL

#define ENABLE          0x000004
#define   VISS0_ENABLE  BIT(0)
#define INTD_EN_L0(k)   (0x004100 + (k) * 4)
#define INTD_ST_L0(k)   (0x004500 + (k) * 4)
#define PIPE_CTL(p)     (0x010000 + (p) * 4)
#define HWA0_SCH        0x010100

#define VISS_CNTL       0x100010
#define   NSF4V_EN      BIT(1)
#define NSF4V_INT_STAT  0x100180
#define   LUT_CFG_ERR   BIT(1)
#define   RAWHIST_ERR   BIT(2)
#define HIST_CTRL       0x1405f0
#define   HIST_EN       BIT(0)
#define   HIST_LUT_EN   BIT(8)
#define   HIST_RESET    0x2000          /* INBITWDTH 10h */
#define RAWHIST(j)      (0x140800 + (j) * 4)
#define HIST_LUT(j)     (0x141000 + (j) * 4)

static uint32_t rd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, VPAC0 + off);
}

static void wr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, VPAC0 + off, v);
}

/* VISS0 enabled, HWA0 scheduled on pipeline 0, all group-0 events on */
static QTestState *viss_start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    wr(q, ENABLE, VISS0_ENABLE);
    wr(q, HWA0_SCH, 1);                 /* SCH_EN, PIPELINE_NUM 0 */
    wr(q, INTD_EN_L0(0), 0xffffffff);
    return q;
}

static void frame_begin(QTestState *q)
{
    wr(q, PIPE_CTL(0), 1);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 1);
}

static void frame_end(QTestState *q)
{
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 0);
}

/* Sheet 248 NSF4VCORE_HIST_CTRL: reset 2000h, R/W fields 23:16, 13:8, 5:0 */
static void test_hist_ctrl(void)
{
    QTestState *q = viss_start();

    g_assert_cmphex(rd(q, HIST_CTRL), ==, HIST_RESET);
    wr(q, HIST_CTRL, 0xffffffff);
    g_assert_cmphex(rd(q, HIST_CTRL), ==, 0x00ff3f3f);
    wr(q, HIST_CTRL, 0);
    g_assert_cmphex(rd(q, HIST_CTRL), ==, 0);
    qtest_quit(q);
}

/*
 * The histogram LUT is in use with HIST_EN and LUT_EN, NSF4V_EN
 * clear: an access to it in a frame sets LUT_CFG_ERR (W1C); with either
 * enable clear it does not.
 */
static void test_rawhist_lut_no_nsf4v(void)
{
    QTestState *q = viss_start();

    wr(q, VISS_CNTL, 0);                                /* NSF4V off */
    wr(q, HIST_CTRL, HIST_RESET | HIST_LUT_EN | HIST_EN);
    wr(q, HIST_LUT(0), 1);                              /* no frame */
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, 0);

    frame_begin(q);
    wr(q, HIST_LUT(0), 1);
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, LUT_CFG_ERR);
    wr(q, NSF4V_INT_STAT, LUT_CFG_ERR);
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, 0);
    rd(q, HIST_LUT(319));                               /* read too */
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, LUT_CFG_ERR);
    wr(q, NSF4V_INT_STAT, LUT_CFG_ERR);

    wr(q, HIST_CTRL, HIST_RESET | HIST_EN);             /* shift, no LUT */
    wr(q, HIST_LUT(0), 1);
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, 0);
    wr(q, HIST_CTRL, HIST_RESET | HIST_LUT_EN);         /* histogram off */
    wr(q, HIST_LUT(0), 1);
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, 0);

    wr(q, VISS_CNTL, NSF4V_EN);                         /* NSF4V alone */
    wr(q, HIST_LUT(0), 1);
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, 0);
    frame_end(q);
    qtest_quit(q);
}

/*
 * An unfinished raw-histogram read is reported at the frame end with
 * HIST_EN, NSF4V_EN clear; with HIST_EN clear (NSF4V_EN set) it is not,
 * and the begun read is forgotten at that frame end.
 */
static void test_rawhist_read_no_nsf4v(void)
{
    QTestState *q = viss_start();

    wr(q, VISS_CNTL, 0);
    wr(q, HIST_CTRL, HIST_RESET | HIST_EN);
    rd(q, RAWHIST(0));                                  /* incomplete */
    frame_begin(q);
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, 0);
    frame_end(q);
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, RAWHIST_ERR);
    wr(q, NSF4V_INT_STAT, RAWHIST_ERR);
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, 0);

    rd(q, RAWHIST(0));                                  /* complete */
    rd(q, RAWHIST(127));
    frame_begin(q);
    frame_end(q);
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, 0);

    wr(q, VISS_CNTL, NSF4V_EN);
    wr(q, HIST_CTRL, HIST_RESET);                       /* histogram off */
    rd(q, RAWHIST(0));
    frame_begin(q);
    frame_end(q);
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, 0);
    wr(q, HIST_CTRL, HIST_RESET | HIST_EN);             /* read forgotten */
    frame_begin(q);
    frame_end(q);
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, 0);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-trm-6.7.3.1-viss-hist/hist-ctrl", test_hist_ctrl);
    qtest_add_func("/j784s4-trm-6.7.3.1-viss-hist/rawhist-lut-no-nsf4v",
                   test_rawhist_lut_no_nsf4v);
    qtest_add_func("/j784s4-trm-6.7.3.1-viss-hist/rawhist-read-no-nsf4v",
                   test_rawhist_read_no_nsf4v);
    return g_test_run();
}
