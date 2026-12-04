/*
 * Behaviour cases for TRM SPRUJ52E 5.5 module integration, first half
 * (TRM 5.5, rows S55A-<n>; each case
 * names its row).
 *
 * S55A-19 (TRM 5.5.5.1): the CSI_RX integration has the monitor's line
 * count error, frame mismatch, frame count error, FCC start/stop,
 * line/byte and timer interrupts on stream 0 only.
 * S55A-64 (TRM 5.5.17.2, appendix J784S4_Appendix_Public_20250628 sheet
 * 002-interrupts-outputs): ELM0's line also reaches MAIN2MCU_LVL_INTRTR0
 * input 7 and the R5FSS cores' VIM input 279.  GPMC0's GPMC_SINTERRUPT
 * likewise reaches MAIN2MCU_LVL_INTRTR0 input 8 and VIM input 278.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"

#define MS              (1000 * 1000)

static uint32_t rd(QTestState *q, uint64_t a)
{
    return qtest_readl(q, a);
}

static void wr(QTestState *q, uint64_t a, uint32_t v)
{
    qtest_writel(q, a, v);
}

/* Poll until (reg & mask) == want, stepping virtual time. */
static bool poll(QTestState *q, uint64_t a, uint32_t mask, uint32_t want,
                 int64_t step, int64_t limit)
{
    for (int64_t t = 0; t <= limit; t += step) {
        if ((rd(q, a) & mask) == want) {
            return true;
        }
        qtest_clock_step(q, step);
    }
    return (rd(q, a) & mask) == want;
}

/* CSI_RX_IF0 (TRM Table 2-1; register workbook sheet 74) */
#define CSI_SHIM        0x04500000ULL
#define CSI_CORE        (CSI_SHIM + 0x4000)
#define SH_CNTL         0x10
#define C_MON_IRQS      0x018
#define C_INFO_IRQS     0x020
#define C_DPHY_LANE     0x040
#define C_INTEG_DEBUG   0x060
#define C_S(n)          (CSI_CORE + 0x100 + (n) * 0x100)
#define S_CTRL          0x00
#define S_STATUS        0x04
#define S_DATA_CFG      0x08
#define S_MON_CTRL      0x10
#define S_MON_LB        0x18
#define S_TIMER         0x1c
#define S_FCC_CFG       0x20
#define S_FCC_CTRL      0x24
#define STATUS_RUNNING  BIT(31)
#define INFO_FRAME      (BIT(0) | BIT(1))   /* SP_RCVD, LP_RCVD */
/* clock lane and data lane 0 enabled, out of reset (bits 4, 16, 0, 12) */
#define LANES_1         (BIT(4) | BIT(16) | BIT(0) | BIT(12))
/* DPHY_RX0, CSI_RX_IF0's PHY (TRM 12.7.2.1.3.1; sheet 98) */
#define DPHY0           0x04580000ULL
#define D_CMN_TBIT2     0x020
#define D_WRAP_LANE     0x1000
#define W_CMN_READY     BIT(30)
#define W_RSTB_CMN      BIT(23)
/* MONITOR_IRQS, stream 0 byte: TIMER 0, LB 1, FCC_START 3, FCC_STOP 4,
 * LINE_CNT_ERROR 7 */
#define MON_S0_SEEN     (BIT(0) | BIT(1) | BIT(3) | BIT(4) | BIT(7))

/*
 * S55A-19: streams 0 and 1 of CSI_RX_IF0 both run with the frame monitor
 * (FRAME_LENGTH 0xffff, longer than any frame), the timer (COUNT 0: an
 * interrupt every frame), the line/byte counter and the frame capture
 * counter (start and stop frames).  Stream 0 raises TIMER, LB, FCC_START,
 * FCC_STOP and LINE_CNT_ERROR; stream 1 counts the same frames and its
 * capture stops at the stop frame, but MONITOR_IRQS bits 31:8 stay 0.
 */
static void test_csi_rx_stream0_only_monitor(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm -display none");
    uint32_t vc, f0, f;
    bool moved = false;

    wr(q, CSI_SHIM + SH_CNTL, 1);
    /*
     * DPHY_RX0 started as TI Linux cdns-dphy-rx.c does (TRM
     * 12.7.2.3.1.2): the CSI_RX_IF receives over the PPI only from a
     * ready PHY
     */
    wr(q, DPHY0 + D_CMN_TBIT2, BIT(0) | BIT(10) | (0x14u << 1));
    wr(q, DPHY0 + D_WRAP_LANE, W_RSTB_CMN);
    g_assert_cmphex(rd(q, DPHY0 + D_WRAP_LANE) & W_CMN_READY, ==,
                    W_CMN_READY);
    wr(q, CSI_CORE + C_DPHY_LANE, LANES_1);
    for (int n = 0; n < 2; n++) {
        wr(q, C_S(n) + S_DATA_CFG, 0);
        wr(q, C_S(n) + S_CTRL, 1);                  /* START */
        g_assert_cmphex(rd(q, C_S(n) + S_STATUS) & STATUS_RUNNING, ==,
                        STATUS_RUNNING);
    }
    g_assert_true(poll(q, CSI_CORE + C_INFO_IRQS, INFO_FRAME, INFO_FRAME,
                       MS, 1000 * MS));
    vc = (rd(q, CSI_CORE + C_INTEG_DEBUG) >> 22) & 0xf;

    /* the capture counters count the frames on the source's VC */
    for (int n = 0; n < 2; n++) {
        wr(q, C_S(n) + S_MON_CTRL, BIT(15) | (vc << 11));
        wr(q, C_S(n) + S_FCC_CTRL, (vc << 1) | 1);
    }
    f0 = rd(q, C_S(0) + S_FCC_CTRL) >> 16;
    for (int t = 0; t < 200 && !moved; t++) {
        qtest_clock_step(q, MS);
        moved = (rd(q, C_S(0) + S_FCC_CTRL) >> 16) != f0;
    }
    g_assert_true(moved);
    f = rd(q, C_S(0) + S_FCC_CTRL) >> 16;
    g_assert_cmphex(rd(q, C_S(1) + S_FCC_CTRL) >> 16, ==, f);

    for (int n = 0; n < 2; n++) {
        wr(q, C_S(n) + S_FCC_CTRL, vc << 1);
        wr(q, C_S(n) + S_FCC_CFG, ((f + 4) << 16) | (f + 2));
        wr(q, C_S(n) + S_MON_LB, (1u << 16) | 4);
        wr(q, C_S(n) + S_TIMER, 0);
        wr(q, C_S(n) + S_MON_CTRL, (0xffffu << 16) | BIT(15) | (vc << 11) |
                                   BIT(10) | BIT(9) | (vc << 5) |
                                   BIT(4) | vc);
    }
    wr(q, CSI_CORE + C_MON_IRQS, 0xffffffff);
    for (int n = 0; n < 2; n++) {
        wr(q, C_S(n) + S_FCC_CTRL, (vc << 1) | 1);
    }
    g_assert_true(poll(q, CSI_CORE + C_MON_IRQS, MON_S0_SEEN, MON_S0_SEEN,
                       MS, 1000 * MS));
    /* stream 1's capture ended at the stop frame too */
    g_assert_true(poll(q, C_S(1) + S_STATUS, STATUS_RUNNING, 0,
                       MS, 100 * MS));
    g_assert_cmphex(rd(q, C_S(1) + S_FCC_CTRL) >> 16, >=, f + 4);
    g_assert_cmphex(rd(q, CSI_CORE + C_MON_IRQS) & 0xffffff00, ==, 0);
    qtest_quit(q);
}

/* ELM0 (TRM 12.3.5; register workbook sheet 112_ELM0) */
#define ELM             0x05380000ULL
#define ELM_IRQSTS      0x018
#define ELM_IRQEN       0x01c
#define ELM_LOCCFG      0x020
#define ELM_FRAG(k)     (0x400 + 4 * (k))
#define ELM_VALID       BIT(16)
#define LVL_ROUTER      0x00a10000ULL   /* MAIN2MCU_LVL_INTRTR0 */
#define ELM_M2M_IN      7
#define ELM_R5_IN       279

/* context 0, all-zero syndrome: done at once, IRQSTATUS LOC_VALID_0 */
static void elm_raise(QTestState *q)
{
    wr(q, ELM + ELM_LOCCFG, 0x04200001);
    wr(q, ELM + ELM_IRQEN, 1);
    for (int k = 0; k < 6; k++) {
        wr(q, ELM + ELM_FRAG(k), 0);
    }
    wr(q, ELM + ELM_FRAG(6), ELM_VALID);
    g_assert_cmphex(rd(q, ELM + ELM_IRQSTS), ==, 1);
}

/*
 * S55A-64: ELM0's level line reaches MAIN2MCU_LVL_INTRTR0 input 7 (here
 * routed to output 5) and the MAIN R5FSS0 core 0 VIM input 279, and drops
 * with IRQSTATUS W1C.  (The GIC line, SPI_IN 41, is /j784s4/elm/gic-line.)
 */
static void test_elm_line_routes(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off,"
                               "r5f=all -display none");

    qtest_irq_intercept_in(q, "/machine/soc/main-r5f0-0-vim");
    g_assert_false(qtest_get_irq(q, ELM_R5_IN));
    elm_raise(q);
    g_assert_true(qtest_get_irq(q, ELM_R5_IN));
    wr(q, ELM + ELM_IRQSTS, 1);
    g_assert_false(qtest_get_irq(q, ELM_R5_IN));
    qtest_quit(q);

    q = qtest_init("-machine j784s4-evm,offscope-alarm=off -display none");
    qtest_irq_intercept_out(q, "/machine/soc/main2mcu-lvl-intr");
    wr(q, LVL_ROUTER + 0x4 + 4 * 5, BIT(16) | ELM_M2M_IN);
    g_assert_false(qtest_get_irq(q, 5));
    elm_raise(q);
    g_assert_true(qtest_get_irq(q, 5));
    wr(q, ELM + ELM_IRQSTS, 1);
    g_assert_false(qtest_get_irq(q, 5));
    qtest_quit(q);
}

/* GPMC0 (TRM 12.3.4; register workbook sheet 127_GPMC0) */
#define GPMC            0x05390000ULL
#define GPMC_IRQSTATUS  0x018
#define GPMC_IRQENABLE  0x01c
#define GPMC_M2M_IN     8
#define GPMC_R5_IN      278

/*
 * WAIT0 is active low at reset (GPMC_CONFIG bit 8 = 0), so its rising edge
 * (wait to no-wait) sets IRQSTATUS WAIT0_EDGEDETECTION (bit 8, TRM 12.3.4
 * Table 12-230); with IRQENABLE bit 8 the line rises.
 */
static void gpmc_raise(QTestState *q)
{
    wr(q, GPMC + GPMC_IRQENABLE, BIT(8));
    qtest_set_irq_in(q, "/machine/soc/gpmc0", "wait", 0, 1);
    g_assert_cmphex(rd(q, GPMC + GPMC_IRQSTATUS), ==, BIT(8));
}

/*
 * S55A-64: GPMC0's GPMC_SINTERRUPT reaches MAIN2MCU_LVL_INTRTR0 input 8
 * (here routed to output 6) and the MAIN R5FSS0 core 0 VIM input 278, and
 * drops with IRQSTATUS W1C; ELM0's input 7 / VIM 279 stay low.  (The GIC
 * line, SPI_IN 40, is /j784s4/gpmc/gic-line.)
 */
static void test_gpmc_line_routes(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off,"
                               "r5f=all -display none");

    qtest_irq_intercept_in(q, "/machine/soc/main-r5f0-0-vim");
    g_assert_false(qtest_get_irq(q, GPMC_R5_IN));
    gpmc_raise(q);
    g_assert_true(qtest_get_irq(q, GPMC_R5_IN));
    g_assert_false(qtest_get_irq(q, ELM_R5_IN));
    wr(q, GPMC + GPMC_IRQSTATUS, BIT(8));
    g_assert_false(qtest_get_irq(q, GPMC_R5_IN));
    qtest_quit(q);

    q = qtest_init("-machine j784s4-evm,offscope-alarm=off -display none");
    qtest_irq_intercept_out(q, "/machine/soc/main2mcu-lvl-intr");
    wr(q, LVL_ROUTER + 0x4 + 4 * 6, BIT(16) | GPMC_M2M_IN);
    wr(q, LVL_ROUTER + 0x4 + 4 * 5, BIT(16) | ELM_M2M_IN);
    g_assert_false(qtest_get_irq(q, 6));
    gpmc_raise(q);
    g_assert_true(qtest_get_irq(q, 6));
    g_assert_false(qtest_get_irq(q, 5));
    wr(q, GPMC + GPMC_IRQSTATUS, BIT(8));
    g_assert_false(qtest_get_irq(q, 6));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-trm-5.5-integration-a/csi-rx-stream0-only-monitor",
                   test_csi_rx_stream0_only_monitor);
    qtest_add_func("/j784s4-trm-5.5-integration-a/elm-line-routes",
                   test_elm_line_routes);
    qtest_add_func("/j784s4-trm-5.5-integration-a/gpmc-line-routes",
                   test_gpmc_line_routes);
    return g_test_run();
}
