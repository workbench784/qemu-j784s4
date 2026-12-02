/*
 * qtest cases for J784S4 behaviour (TRM SPRUJ52E 6.7.3.3-6.7.3.7,
 * VISS): the CAC debug events of a VISS frame
 * (TRM 6.7.3.3.2.4.2 Table 6-148; sheet 248_VPAC0 CAC_DBG_CTL /
 * CAC_DBG_STAT), on the VPAC0 VISS0 model (hw/misc/ti-j784s4-vpac-viss.c).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"

#define VPAC0           0x03800000ULL

#define ENABLE          0x000004
#define   VISS0_ENABLE  BIT(0)
#define PIPE_CTL(p)     (0x010000 + (p) * 4)
#define HWA0_SCH        0x010100

#define VISS_CNTL       0x100010
#define   CAC_EN        BIT(2)
#define CAC_DBG_CTL     0x180100
#define CAC_DBG_STAT    0x180104
#define   DBG_EN        BIT(0)
#define   DBG_SOL       BIT(1)
#define   DBG_SOF       BIT(2)
#define   DBG_EOL       BIT(3)
#define   DBG_EOF       BIT(4)
#define   DBG_ALL       (DBG_SOL | DBG_SOF | DBG_EOL | DBG_EOF)

static uint32_t rd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, VPAC0 + off);
}

static void wr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, VPAC0 + off, v);
}

/* VISS0 enabled, HWA0 scheduled on pipeline 0 */
static QTestState *viss_start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    wr(q, ENABLE, VISS0_ENABLE);
    wr(q, HWA0_SCH, 1);                 /* SCH_EN, PIPELINE_NUM 0 */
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

/*
 * C7: with CAC on, DBG_EN and SOF_EN set, the frame start sets
 * CAC_DBG_STAT.SOF (cac_in_vs_event) with SOL; the frame end adds EOL and
 * EOF; each bit is R/W1TC.
 */
static void test_cac_sof(void)
{
    QTestState *q = viss_start();

    wr(q, VISS_CNTL, CAC_EN);
    wr(q, CAC_DBG_CTL, DBG_EN | DBG_ALL);
    g_assert_cmphex(rd(q, CAC_DBG_STAT), ==, 0);

    frame_begin(q);
    g_assert_cmphex(rd(q, CAC_DBG_STAT), ==, DBG_SOL | DBG_SOF);
    frame_end(q);
    g_assert_cmphex(rd(q, CAC_DBG_STAT), ==, DBG_ALL);

    wr(q, CAC_DBG_STAT, DBG_SOF);                       /* R/W1TC */
    g_assert_cmphex(rd(q, CAC_DBG_STAT), ==, DBG_SOL | DBG_EOL | DBG_EOF);
    wr(q, CAC_DBG_STAT, 0xffffffff);
    g_assert_cmphex(rd(q, CAC_DBG_STAT), ==, 0);
    qtest_quit(q);
}

/* C7: SOF_EN set but DBG_EN clear: no event ("set to 0 to disable all") */
static void test_cac_sof_dbg_off(void)
{
    QTestState *q = viss_start();

    wr(q, VISS_CNTL, CAC_EN);
    wr(q, CAC_DBG_CTL, DBG_ALL);
    frame_begin(q);
    g_assert_cmphex(rd(q, CAC_DBG_STAT), ==, 0);
    frame_end(q);
    g_assert_cmphex(rd(q, CAC_DBG_STAT), ==, 0);
    qtest_quit(q);
}

/* C7: DBG_EN and SOF_EN set but CAC off (VISS_CNTL.CAC_EN clear): no event */
static void test_cac_sof_cac_off(void)
{
    QTestState *q = viss_start();

    wr(q, VISS_CNTL, 0);
    wr(q, CAC_DBG_CTL, DBG_EN | DBG_ALL);
    frame_begin(q);
    g_assert_cmphex(rd(q, CAC_DBG_STAT), ==, 0);
    frame_end(q);
    g_assert_cmphex(rd(q, CAC_DBG_STAT), ==, 0);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-trm-6.7.3.3-viss-cac/cac-sof", test_cac_sof);
    qtest_add_func("/j784s4-trm-6.7.3.3-viss-cac/cac-sof-dbg-off",
                   test_cac_sof_dbg_off);
    qtest_add_func("/j784s4-trm-6.7.3.3-viss-cac/cac-sof-cac-off",
                   test_cac_sof_cac_off);
    return g_test_run();
}
