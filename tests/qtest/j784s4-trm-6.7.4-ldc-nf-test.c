/*
 * qtest for behaviours of TRM SPRUJ52E 6.7.4 (VPAC LDC) and 6.7.6 (VPAC NF)
 * that firmware sees through the HTS and that the VPAC model already does
 * (hw/misc/ti-j784s4-vpac.c, ti-j784s4-vpac-top.c.inc).  Register
 * offsets: TI's register workbook J784S4_Registers_Public_20250808 sheet
 * 248_VPAC0 (HTS, INTD, LDC0, NF).  Frame-level only: the model runs a
 * frame whole (no per-line or per-block task handshake, no pixels).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"

#define GIC_PATH        "/machine/soc/gic"
#define VPAC0           0x03800000ULL
#define SPI_VPAC0(k)    (168 + (k))     /* SPI_IN 200 + k */

#define ENABLE          0x000004
#define   EN_LDC0       BIT(2)
#define   EN_NF         BIT(5)
#define INTD_EN_L(n, k) (0x004100 + (n) * 0x20 + (k) * 4)
#define INTD_ST_L(n, k) (0x004500 + (n) * 0x20 + (k) * 4)
#define PIPE_CTL(p)     (0x010000 + (p) * 4)
#define   PIPE_EN       BIT(0)
#define   HW_EN         BIT(1)
#define   HW_EVT(k)     ((k) << 2)
#define DBG_CNTL        0x010050
#define EVENT_GEN(k)    (0x010054 + (k) * 4)
#define   EV_HWA_INIT(h) (h)
#define   EV_HWA_EOP(h) (11 + (h))
#define HWA2_SCH        0x0105c0
#define HWA6_SCH        0x010f40
#define HWA6_HOP        0x010f44
#define HWA6_WDT        0x010f48
#define DMA48_SCH       0x016340
#define DMA48_HOP       0x016344
#define SCH_PAUSE       BIT(6)
#define LDC_CTRL        0x020008
#define NF_CONTROL      0x0c2004

/* INTD groups: 2 = MSC/NF (NF_FRAME_DONE bit 8), 3 = HTS */
#define NF_FRAME_DONE   BIT(8)
#define PIPE_DONE(p)    BIT(p)
#define WDT_ERR_HWA6    BIT(26)

static QTestState *start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    qtest_irq_intercept_in(q, GIC_PATH);
    return q;
}

static uint32_t rd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, VPAC0 + off);
}

static void wr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, VPAC0 + off, v);
}

static uint32_t sch_state(QTestState *q, uint32_t sch)
{
    return extract32(rd(q, sch), 7, 4);
}

/*
 * NF on pipeline 1: DMA48 (head of pipe, 480 lines) feeds HWA6 (NF),
 * TDONE_COUNT enabled on both; NF_FRAME_DONE and PIPE_DONE_1 enabled on
 * line 2.  @nf_on: the NF's VPAC ENABLE bit.
 */
static void nf_pipeline(QTestState *q, bool nf_on)
{
    wr(q, ENABLE, nf_on ? EN_NF : 0);
    wr(q, NF_CONTROL, 0);
    wr(q, DMA48_SCH, 0x1000 | 1 | (1 << 1));
    wr(q, DMA48_HOP, BIT(16) | (480 << 1) | 1);
    wr(q, HWA6_SCH, 0x1000 | 1 | (1 << 1));
    wr(q, HWA6_HOP, BIT(16) | (480 << 1));
    wr(q, INTD_EN_L(2, 2), NF_FRAME_DONE);
    wr(q, INTD_EN_L(2, 3), PIPE_DONE(1) | WDT_ERR_HWA6);
}

/*
 * TRM 6.7.6.4.3.2: the HTS raises INIT for the NF when its frame
 * starts and EOP when it ends; done is counted per line.  hwa_init[6]
 * (HTS_EVENT_GEN0) starts pipeline 2 with the NF frame, hwa_eop[6]
 * (HTS_EVENT_GEN1) starts pipeline 3 when it ends; HWA6 TDONE_COUNT is
 * the 480 lines of the frame.
 */
static void test_nf_init_eop(void)
{
    QTestState *q = start();

    nf_pipeline(q, true);
    wr(q, EVENT_GEN(0), EV_HWA_INIT(6));
    wr(q, EVENT_GEN(1), EV_HWA_EOP(6));
    wr(q, PIPE_CTL(2), HW_EN | HW_EVT(0));
    wr(q, PIPE_CTL(3), HW_EN | HW_EVT(1));
    wr(q, PIPE_CTL(1), PIPE_EN);
    g_assert_cmphex(rd(q, PIPE_CTL(2)), ==, HW_EN | HW_EVT(0) | PIPE_EN);
    g_assert_cmphex(rd(q, PIPE_CTL(3)), ==, HW_EN | HW_EVT(1));
    g_assert_cmphex(sch_state(q, HWA6_SCH), ==, 1);
    qtest_clock_step(q, 150000);                        /* frame 100 us */
    g_assert_cmphex(rd(q, PIPE_CTL(1)), ==, 0);
    g_assert_cmphex(rd(q, PIPE_CTL(3)), ==, HW_EN | HW_EVT(1) | PIPE_EN);
    g_assert_cmphex(rd(q, PIPE_CTL(2)), ==, HW_EN | HW_EVT(0));
    g_assert_cmphex(extract32(rd(q, HWA6_HOP), 17, 13), ==, 480);
    g_assert_cmphex(rd(q, INTD_ST_L(2, 2)), ==, NF_FRAME_DONE);
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, PIPE_CTL(3)), ==, HW_EN | HW_EVT(1));
    qtest_quit(q);
}

/*
 * TRM 6.7.6.4.3.1, 6.7.2.10: a debug halt of the HTS stalls an NF
 * frame (no NF_FRAME_DONE, no PIPE_DONE_1); after the resume it ends.
 */
static void test_nf_dbg_halt(void)
{
    QTestState *q = start();

    nf_pipeline(q, true);
    wr(q, DBG_CNTL, 1);                                 /* DBG_HALT */
    wr(q, PIPE_CTL(1), PIPE_EN);
    qtest_clock_step(q, 300000);
    g_assert_cmphex(rd(q, PIPE_CTL(1)), ==, PIPE_EN);  /* halted */
    g_assert_cmphex(sch_state(q, HWA6_SCH), ==, 1);
    g_assert_cmphex(rd(q, INTD_ST_L(2, 2)), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(2, 3)), ==, 0);
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(2)));
    wr(q, DBG_CNTL, 0);                                 /* resume */
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, PIPE_CTL(1)), ==, 0);
    g_assert_cmphex(sch_state(q, HWA6_SCH), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(2, 2)), ==, NF_FRAME_DONE);
    g_assert_cmphex(rd(q, INTD_ST_L(2, 3)), ==, PIPE_DONE(1));
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(2)));
    qtest_quit(q);
}

/*
 * Suspend.  PAUSE of the NF's scheduler (HWA6) holds the frame;
 * clearing it lets the frame end with NF_FRAME_DONE.
 */
static void test_nf_pause(void)
{
    QTestState *q = start();
    uint32_t sch;

    nf_pipeline(q, true);
    sch = rd(q, HWA6_SCH);
    wr(q, HWA6_SCH, sch | SCH_PAUSE);
    wr(q, PIPE_CTL(1), PIPE_EN);
    qtest_clock_step(q, 300000);
    g_assert_cmphex(rd(q, PIPE_CTL(1)), ==, PIPE_EN);
    g_assert_cmphex(rd(q, INTD_ST_L(2, 2)), ==, 0);
    wr(q, HWA6_SCH, sch);
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, PIPE_CTL(1)), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(2, 2)), ==, NF_FRAME_DONE);
    qtest_quit(q);
}

/*
 * An IRQ event that tells software the flow stopped.  The NF gated
 * (VPAC ENABLE bit 5 clear) never ends its tasks: the pipeline holds and
 * HWA6's HTS watchdog (64K cycles of the 720 MHz VPAC clock, ~91 us after
 * the hold) sets WDTIMER_STATUS and WATCHDOGTIMER_ERR (INTD 3.26).
 * Enabling the NF lets the frame end.
 */
static void test_nf_gated_wdt(void)
{
    QTestState *q = start();

    nf_pipeline(q, false);
    wr(q, HWA6_WDT, 1);                                 /* WDTIMER_EN */
    wr(q, PIPE_CTL(1), PIPE_EN);
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, PIPE_CTL(1)), ==, PIPE_EN);  /* held */
    g_assert_cmphex(rd(q, INTD_ST_L(2, 3)), ==, 0);
    qtest_clock_step(q, 100000);                        /* +91 us */
    g_assert_cmphex(rd(q, HWA6_WDT), ==, 3);           /* STATUS */
    g_assert_cmphex(rd(q, INTD_ST_L(2, 3)), ==, WDT_ERR_HWA6);
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(2)));
    g_assert_cmphex(rd(q, INTD_ST_L(2, 2)), ==, 0);
    wr(q, ENABLE, EN_NF);
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, PIPE_CTL(1)), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(2, 2)), ==, NF_FRAME_DONE);
    g_assert_cmphex(rd(q, INTD_ST_L(2, 3)), ==,
                    WDT_ERR_HWA6 | PIPE_DONE(1));
    qtest_quit(q);
}

/*
 * TRM 6.7.4.2.2, 6.7.4.2.19: the LDC's output is gated by the HTS
 * and its last task raises EOP.  Frame level: PAUSE of HWA2 holds the LDC
 * frame (no hwa_eop[2]); released, the frame ends and hwa_eop[2]
 * (HTS_EVENT_GEN0) starts pipeline 1.
 */
static void test_ldc_gate_eop(void)
{
    QTestState *q = start();

    wr(q, ENABLE, EN_LDC0);
    wr(q, LDC_CTRL, 0x00022091);                        /* LDC_EN */
    wr(q, HWA2_SCH, 1 | SCH_PAUSE);                     /* pipe 0, paused */
    wr(q, EVENT_GEN(0), EV_HWA_EOP(2));
    wr(q, PIPE_CTL(1), HW_EN | HW_EVT(0));
    wr(q, PIPE_CTL(0), PIPE_EN);
    qtest_clock_step(q, 300000);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, PIPE_EN);  /* gated */
    g_assert_cmphex(rd(q, PIPE_CTL(1)), ==, HW_EN | HW_EVT(0));
    wr(q, HWA2_SCH, 1);                                 /* PAUSE 0 */
    qtest_clock_step(q, 150000);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 0);
    g_assert_cmphex(rd(q, PIPE_CTL(1)), ==, HW_EN | HW_EVT(0) | PIPE_EN);
    g_assert_cmphex(rd(q, LDC_CTRL) & BIT(0), ==, 0);  /* one-shot */
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-trm-6.7.4-ldc-nf/nf-init-eop", test_nf_init_eop);
    qtest_add_func("/j784s4-trm-6.7.4-ldc-nf/nf-dbg-halt", test_nf_dbg_halt);
    qtest_add_func("/j784s4-trm-6.7.4-ldc-nf/nf-pause", test_nf_pause);
    qtest_add_func("/j784s4-trm-6.7.4-ldc-nf/nf-gated-wdt", test_nf_gated_wdt);
    qtest_add_func("/j784s4-trm-6.7.4-ldc-nf/ldc-gate-eop", test_ldc_gate_eop);
    return g_test_run();
}
