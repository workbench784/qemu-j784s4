/*
 * Behaviour qtests for the J784S4 camera inputs CSI_RX_IF0-2 and DPHY_RX0-2
 * (TRM 12.7.1; each case names its TRM section).
 *
 * Expectations from TI's documents: TRM SPRUJ52E 12.7.1 (CSI_RX_IF), 12.7.2
 * (DPHY_RX), 5.2/5.3 (LPSCs); register workbook J784S4_Registers_Public_
 * 20250808 sheets 74_csi_rx_if0 (INFO_IRQS, ERROR_IRQS, ASF_*, STREAMn_*,
 * CSI_RX_IF_VP0/1, ecc_aggr), 98_DPHY_RX0, 115_ESM0; appendix J784S4_
 * Appendix_Public_20250628 sheet 1 (interrupt destinations).  Vision scope:
 * the registers answer so firmware inits, runs
 * and does not hang (read-back, status, done bits); no image processing.
 * The frame-dependent cases use the machine's CSI-2 source (frames on
 * VC 0 once the clock lane and data lane 0 are enabled and a stream runs).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"

/* TRM Table 2-1 */
#define SHIM(i)         (0x04500000ULL + (i) * 0x10000ULL)
#define CORE(i)         (SHIM(i) + 0x4000)
#define INTD(i)         (SHIM(i) + 0x8000)
#define ECC(i)          (0x02a30000ULL + (i) * 0x1000ULL)
#define DPHY(i)         (0x04580000ULL + (i) * 0x10000ULL)
#define DPHY_WRAP(i)    (DPHY(i) + 0x1000)
#define ESM0            0x00700000ULL
#define PSC0            0x00400000ULL
#define LVL_ROUTER      0x00a10000ULL   /* MAIN2MCU_LVL_INTRTR0 */

/* sheet 74 csi_rx_if (shim) */
#define SH_VP0          0x08
#define SH_VP1          0x0c
#define SH_CNTL         0x10
/* sheet 74 csirx */
#define C_SOFT_RESET    0x004
#define C_STATIC_CFG    0x008
#define C_MON_IRQS      0x018
#define C_MON_MASK      0x01c
#define C_INFO_IRQS     0x020
#define C_INFO_MASK     0x024
#define C_ERR_IRQS      0x028
#define C_ERR_MASK      0x02c
#define C_DPHY_LANE     0x040
#define C_INTEG_DEBUG   0x060
#define C_S(n)          (0x100 + (n) * 0x100)
#define S_CTRL          0x00
#define S_STATUS        0x04
#define S_DATA_CFG      0x08
#define S_CFG           0x0c
#define S_MON_CTRL      0x10
#define S_MON_FRAME     0x14
#define S_MON_LB        0x18
#define S_TIMER         0x1c
#define S_FCC_CFG       0x20
#define S_FCC_CTRL      0x24
#define S_FIFO_FILL     0x28
#define C_ASF_STATUS    0x900
#define C_ASF_RAW       0x904
#define C_ASF_MASK      0x908
#define C_ASF_TEST      0x90c
#define C_ASF_FATAL_SEL 0x910
#define CTRL_START      BIT(0)
#define CTRL_STOP       BIT(1)
#define CTRL_ABORT      BIT(2)
#define CTRL_SOFT_RST   BIT(4)
#define STATUS_RUNNING  BIT(31)
#define INFO_SP_RCVD    BIT(0)
#define INFO_LP_RCVD    BIT(1)
#define INFO_STOP(n)    BIT(7 + 2 * (n))
#define INFO_ABORT(n)   BIT(8 + 2 * (n))
#define ERR_INVALID_ACCESS BIT(8)
/* clock lane and data lane 0 enabled, out of reset (bits 4, 16, 0, 12) */
#define LANES_1         (BIT(4) | BIT(16) | BIT(0) | BIT(12))
/* sheet 74 ecc_aggr */
#define E_VECTOR        0x008
#define E_SEC_EOI       0x03c
#define E_SEC_STATUS    0x040
#define E_SEC_EN_SET    0x080
#define E_DED_EOI       0x13c
#define E_DED_STATUS    0x140
#define E_DED_EN_SET    0x180
/* sheet 98 */
#define D_CMN_TBIT2     0x020
#define D_ISO_CL        0x0c10
#define W_CMN_READY     BIT(30)
#define W_PSO_CMN       BIT(24)
#define W_RSTB_CMN      BIT(23)

/* appendix sheet 1: GIC SPI_IN 184/185/186 + 4i = SPI 152/153/154 + 4i */
#define SPI_CSI_IRQ(i)   (152 + 4 * (i))
#define SPI_CSI_ERR(i)   (153 + 4 * (i))
#define SPI_CSI_LEVEL(i) (154 + 4 * (i))
/* ESM0 events (appendix sheet 1) */
#define ESM_EV_ERR(i)      (196 + (i))
#define ESM_EV_FATAL(i)    (200 + 2 * (i))
#define ESM_EV_NONFATAL(i) (201 + 2 * (i))
#define ESM_EV_CORR(i)     (206 + 2 * (i))
#define ESM_EV_UNCORR(i)   (207 + 2 * (i))

#define MS              (1000 * 1000)

static QTestState *start(const char *extra)
{
    g_autofree char *a = g_strdup_printf("-machine j784s4-evm%s -display none",
                                         extra ? extra : "");
    QTestState *q = qtest_init(a);

    if (!extra) {
        qtest_irq_intercept_in(q, "/machine/soc/gic");
    }
    return q;
}

static uint32_t rd(QTestState *q, uint64_t a)
{
    return qtest_readl(q, a);
}

static void wr(QTestState *q, uint64_t a, uint32_t v)
{
    qtest_writel(q, a, v);
}

/* ESM0 raw status of a level event (sheet 115 ESM_RAW_j) */
static bool esm_raw(QTestState *q, int ev)
{
    return rd(q, ESM0 + 0x400 + (ev / 32) * 0x20) & BIT(ev % 32);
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

/*
 * TRM 12.7.1.3.8.13: lanes, the DPHY_RX started (TRM 12.7.2.3.1.2-3, as
 * TI Linux cdns-dphy-rx.c: the CSI_RX_IF receives over the PPI only from
 * a ready PHY, 12.7.2.1.3.1), stream configuration (all VCs, all DTs),
 * then START; the shim's pixel reset released (sheet 74 CSI_RX_IF_CNTL).
 */
static void stream_start(QTestState *q, int i, unsigned streams)
{
    wr(q, SHIM(i) + SH_CNTL, 1);
    wr(q, CORE(i) + C_DPHY_LANE, LANES_1);
    wr(q, DPHY(i) + D_CMN_TBIT2, BIT(0) | BIT(10) | (0x14u << 1));
    wr(q, DPHY_WRAP(i), W_RSTB_CMN);
    for (int n = 0; n < 4; n++) {
        if (streams & BIT(n)) {
            wr(q, CORE(i) + C_S(n) + S_DATA_CFG, 0);
            wr(q, CORE(i) + C_S(n) + S_CTRL, CTRL_START);
            g_assert_cmphex(rd(q, CORE(i) + C_S(n) + S_STATUS) &
                            STATUS_RUNNING, ==, STATUS_RUNNING);
        }
    }
}

/* INFO_IRQS SP_RCVD and LP_RCVD: a frame has come in (sheet 74). */
static bool wait_frame(QTestState *q, int i)
{
    return poll(q, CORE(i) + C_INFO_IRQS, INFO_SP_RCVD | INFO_LP_RCVD,
                INFO_SP_RCVD | INFO_LP_RCVD, MS, 1000 * MS);
}

/*
 * STOP ends the stream; once the stop has finished the stream's
 * stop interrupt is raised (sheet 74 STREAMn_CTRL STOP; INFO_IRQS
 * STREAMn_STOP_IRQ bits 7/9/11/13, R/W1TC; TRM 12.7.1.3.8.4: wait for
 * STREAM_STATUS[31] to return to idle).
 */
static void test_stream_stop_irq(void)
{
    QTestState *q = start(NULL);

    for (int i = 0; i < 3; i++) {
        stream_start(q, i, 0xf);
        for (int n = 0; n < 4; n++) {
            wr(q, CORE(i) + C_S(n) + S_CTRL, CTRL_STOP);
            g_assert_true(poll(q, CORE(i) + C_S(n) + S_STATUS,
                               STATUS_RUNNING, 0, MS, 100 * MS));
        }
        g_assert_cmphex(rd(q, CORE(i) + C_INFO_IRQS) & 0x7f80, ==,
                        INFO_STOP(0) | INFO_STOP(1) | INFO_STOP(2) |
                        INFO_STOP(3));
        wr(q, CORE(i) + C_INFO_IRQS, INFO_STOP(1));
        g_assert_cmphex(rd(q, CORE(i) + C_INFO_IRQS) & 0x7f80, ==,
                        INFO_STOP(0) | INFO_STOP(2) | INFO_STOP(3));
        wr(q, CORE(i) + C_INFO_IRQS, 0x7fff);
        g_assert_cmphex(rd(q, CORE(i) + C_INFO_IRQS) & 0x7f80, ==, 0);
    }
    qtest_quit(q);
}

/*
 * ABORT stops the stream "at once" and generates stream_abort_irq
 * (sheet 74 STREAMn_CTRL ABORT; INFO_IRQS STREAMn_ABORT_IRQ bits
 * 8/10/12/14; TRM 12.7.1.3.8.4).
 */
static void test_stream_abort_irq(void)
{
    QTestState *q = start(NULL);

    for (int i = 0; i < 3; i++) {
        stream_start(q, i, 0x3);
        for (int n = 0; n < 2; n++) {
            wr(q, CORE(i) + C_S(n) + S_CTRL, CTRL_ABORT);
            g_assert_true(poll(q, CORE(i) + C_S(n) + S_STATUS,
                               STATUS_RUNNING, 0, MS, 10 * MS));
        }
        g_assert_cmphex(rd(q, CORE(i) + C_INFO_IRQS) & 0x7f80, ==,
                        INFO_ABORT(0) | INFO_ABORT(1));
        wr(q, CORE(i) + C_INFO_IRQS, 0x7fff);
        g_assert_cmphex(rd(q, CORE(i) + C_INFO_IRQS) & 0x7f80, ==, 0);
    }
    qtest_quit(q);
}

/*
 * INFO_IRQS & INFO_IRQS_MASK_CFG drive CSI_IRQ (TRM 12.7.1.3.4 Table
 * 12-465; appendix: GIC SPI_IN 184 + 4i); W1C drops it, a masked event
 * leaves it low.
 */
static void test_info_irq_line(void)
{
    QTestState *q = start(NULL);

    for (int i = 0; i < 3; i++) {
        g_assert_false(qtest_get_irq(q, SPI_CSI_IRQ(i)));
        stream_start(q, i, 0x1);
        wr(q, CORE(i) + C_S(0) + S_CTRL, CTRL_STOP);
        g_assert_true(poll(q, CORE(i) + C_INFO_IRQS, INFO_STOP(0),
                           INFO_STOP(0), MS, 100 * MS));
        g_assert_false(qtest_get_irq(q, SPI_CSI_IRQ(i)));
        wr(q, CORE(i) + C_INFO_MASK, INFO_STOP(0));
        g_assert_true(qtest_get_irq(q, SPI_CSI_IRQ(i)));
        g_assert_false(qtest_get_irq(q, SPI_CSI_ERR(i)));
        wr(q, CORE(i) + C_INFO_IRQS, INFO_STOP(0));
        g_assert_false(qtest_get_irq(q, SPI_CSI_IRQ(i)));
        wr(q, CORE(i) + C_INFO_MASK, 0);
        wr(q, CORE(i) + C_INFO_IRQS, 0x7fff);
    }
    qtest_quit(q);
}

/*
 * ERROR_IRQS & ERROR_IRQS_MASK_CFG drive CSI_ERR_IRQ (TRM 12.7.1.3.4
 * Tables 12-463/12-465; appendix: GIC SPI_IN 185 + 4i and ESM0 event
 * 196 + i); W1C clears.  Source: INVALID_ACCESS_IRQ "Invalid access to the
 * configuration register space" (sheet 74), from a write to an offset of
 * the csirx space that holds no register (the HW-VERIFY in csi.md).
 */
static void test_error_irq_line(void)
{
    QTestState *q = start(NULL);

    for (int i = 0; i < 3; i++) {
        g_assert_false(qtest_get_irq(q, SPI_CSI_ERR(i)));
        g_assert_false(esm_raw(q, ESM_EV_ERR(i)));
        wr(q, CORE(i) + 0x500, 0x12345678);
        g_assert_cmphex(rd(q, CORE(i) + C_ERR_IRQS) & ERR_INVALID_ACCESS, ==,
                        ERR_INVALID_ACCESS);
        g_assert_false(qtest_get_irq(q, SPI_CSI_ERR(i)));
        wr(q, CORE(i) + C_ERR_MASK, ERR_INVALID_ACCESS);
        g_assert_true(qtest_get_irq(q, SPI_CSI_ERR(i)));
        g_assert_true(esm_raw(q, ESM_EV_ERR(i)));
        wr(q, CORE(i) + C_ERR_IRQS, ERR_INVALID_ACCESS);
        g_assert_cmphex(rd(q, CORE(i) + C_ERR_IRQS), ==, 0);
        g_assert_false(qtest_get_irq(q, SPI_CSI_ERR(i)));
        wr(q, CORE(i) + C_ERR_MASK, 0);
    }
    qtest_quit(q);
}

/*
 * A write to ASF_INT_TEST sets the event once in both the raw and
 * the masked status, as the mask allows; ASF_INT_STATUS is the raw status
 * where the mask bit is clear; a clearing write to either status register
 * clears both (sheet 74 ASF_INT_*).
 */
static void test_asf_test_mask(void)
{
    QTestState *q = start(NULL);

    for (int i = 0; i < 3; i++) {
        wr(q, CORE(i) + C_ASF_TEST, 0x7f);          /* all masked at reset */
        g_assert_cmphex(rd(q, CORE(i) + C_ASF_RAW), ==, 0x7f);
        g_assert_cmphex(rd(q, CORE(i) + C_ASF_STATUS), ==, 0);
        wr(q, CORE(i) + C_ASF_RAW, 0x7f);
        g_assert_cmphex(rd(q, CORE(i) + C_ASF_RAW), ==, 0);
        wr(q, CORE(i) + C_ASF_MASK, 0x7f & ~0x09u);
        wr(q, CORE(i) + C_ASF_TEST, 0x7f);
        g_assert_cmphex(rd(q, CORE(i) + C_ASF_STATUS), ==, 0x09);
        wr(q, CORE(i) + C_ASF_STATUS, 0x01);        /* clears both */
        g_assert_cmphex(rd(q, CORE(i) + C_ASF_STATUS), ==, 0x08);
        g_assert_cmphex(rd(q, CORE(i) + C_ASF_RAW) & 1, ==, 0);
        wr(q, CORE(i) + C_ASF_RAW, 0x08);
        g_assert_cmphex(rd(q, CORE(i) + C_ASF_STATUS), ==, 0);
        wr(q, CORE(i) + C_ASF_RAW, 0x7f);
        wr(q, CORE(i) + C_ASF_MASK, 0x7f);
    }
    qtest_quit(q);
}

/*
 * Any set bit in ASF_INT_STATUS drives CSI_FATAL or CSI_NONFATAL,
 * whichever ASF_FATAL_NONFATAL_SELECT chooses (TRM 12.7.1.3.4 Table 12-465; appendix: ESM0 200 + 2i /
 * 201 + 2i).
 */
static void test_asf_esm(void)
{
    QTestState *q = start(NULL);

    for (int i = 0; i < 3; i++) {
        g_assert_false(esm_raw(q, ESM_EV_FATAL(i)));
        g_assert_false(esm_raw(q, ESM_EV_NONFATAL(i)));
        wr(q, CORE(i) + C_ASF_MASK, 0x7e);
        wr(q, CORE(i) + C_ASF_TEST, 0x01);          /* select reset 0x7f */
        g_assert_cmphex(rd(q, CORE(i) + C_ASF_STATUS), ==, 0x01);
        g_assert_true(esm_raw(q, ESM_EV_FATAL(i)));
        g_assert_false(esm_raw(q, ESM_EV_NONFATAL(i)));
        wr(q, CORE(i) + C_ASF_STATUS, 0x01);
        wr(q, CORE(i) + C_ASF_FATAL_SEL, 0x7e);     /* bit 0 non-fatal */
        wr(q, CORE(i) + C_ASF_TEST, 0x01);
        g_assert_true(esm_raw(q, ESM_EV_NONFATAL(i)));
        wr(q, CORE(i) + C_ASF_STATUS, 0x01);
        wr(q, CORE(i) + C_ASF_FATAL_SEL, 0x7f);
        wr(q, CORE(i) + C_ASF_MASK, 0x7f);
    }
    qtest_quit(q);
}

/*
 * ECC aggregator SEC/DED pending status (sheet 74 ecc_aggr
 * SEC/DED_STATUS_REG0 R/W1TS, ENABLE_SET) to CORR_LEVEL / UNCORR_LEVEL
 * (TRM 12.7.1.3.7; appendix: ESM0 206 + 2i / 207 + 2i).
 */
static void test_ecc_esm(void)
{
    QTestState *q = start(NULL);

    for (int i = 0; i < 3; i++) {
        g_assert_false(esm_raw(q, ESM_EV_CORR(i)));
        g_assert_false(esm_raw(q, ESM_EV_UNCORR(i)));
        wr(q, ECC(i) + E_SEC_EN_SET, 0x02);
        wr(q, ECC(i) + E_SEC_STATUS, 0x02);
        g_assert_cmphex(rd(q, ECC(i) + E_SEC_STATUS), ==, 0x02);
        g_assert_true(esm_raw(q, ESM_EV_CORR(i)));
        g_assert_false(esm_raw(q, ESM_EV_UNCORR(i)));
        wr(q, ECC(i) + E_DED_EN_SET, 0x40);
        wr(q, ECC(i) + E_DED_STATUS, 0x40);
        g_assert_cmphex(rd(q, ECC(i) + E_DED_STATUS), ==, 0x40);
        g_assert_true(esm_raw(q, ESM_EV_UNCORR(i)));
        wr(q, ECC(i) + E_SEC_EOI, 1);
        wr(q, ECC(i) + E_DED_EOI, 1);
    }
    qtest_quit(q);
}

/*
 * ECC_AGGR_VECTOR RD_SVBUS: writing 1 starts a serial VBUS read;
 * RD_SVBUS_DONE shows that read finished and any write clears it
 * (sheet 74 ecc_aggr).
 */
static void test_ecc_svbus(void)
{
    QTestState *q = start(NULL);

    for (int i = 0; i < 3; i++) {
        wr(q, ECC(i) + E_VECTOR, BIT(15) | (0x10u << 16) | 1);
        g_assert_true(poll(q, ECC(i) + E_VECTOR, BIT(24), BIT(24),
                           1000, MS));
        wr(q, ECC(i) + E_VECTOR, BIT(24));
        g_assert_cmphex(rd(q, ECC(i) + E_VECTOR) & BIT(24), ==, 0);
    }
    qtest_quit(q);
}

/* MAIN PSC0 module state (TRM 5.3: PDCTL, MDCTL, PTCMD, PTSTAT, MDSTAT) */
static bool psc_set(QTestState *q, int pd, int lpsc, uint32_t next)
{
    wr(q, PSC0 + 0x300 + pd * 4, rd(q, PSC0 + 0x300 + pd * 4) | 1);
    wr(q, PSC0 + 0xa00 + lpsc * 4,
       (rd(q, PSC0 + 0xa00 + lpsc * 4) & ~0x1fu) | next);
    wr(q, PSC0 + 0x120, BIT(pd));
    if (!poll(q, PSC0 + 0x128, BIT(pd), 0, 10000, 10 * MS)) {
        return false;
    }
    return (rd(q, PSC0 + 0x800 + lpsc * 4) & 0x1f) == next;
}

/*
 * CSI_RX_IF takes its asynchronous, active-low hardware reset from
 * the device LPSC (TRM 12.7.1.3.2; 12.7.2.1.3 for DPHY_RX); TRM 5.2:
 * CSI_RX_IF0-2 LPSC 53-55, DPHY_RX0-2 LPSC 58-60, PD 2: a SwRstDisable ->
 * Enable cycle returns the registers to their reset values (sheet 74
 * STATIC_CFG 43210100h, CSI_RX_IF_VP0 0, sheet 98 CMN_DIG_TBIT2 28h).
 */
static void test_lpsc_reset(void)
{
    QTestState *q = start(NULL);

    for (int i = 0; i < 3; i++) {
        g_assert_true(psc_set(q, 2, 53 + i, 3));
        g_assert_true(psc_set(q, 2, 58 + i, 3));
        wr(q, CORE(i) + C_STATIC_CFG, 0x12340200);
        wr(q, SHIM(i) + SH_VP0, (100u << 16) | 200u);
        wr(q, DPHY(i) + D_CMN_TBIT2, 0x401);
        g_assert_cmphex(rd(q, CORE(i) + C_STATIC_CFG), ==, 0x12340200);
        g_assert_true(psc_set(q, 2, 53 + i, 0));
        g_assert_true(psc_set(q, 2, 58 + i, 0));
        g_assert_true(psc_set(q, 2, 53 + i, 3));
        g_assert_true(psc_set(q, 2, 58 + i, 3));
        g_assert_cmphex(rd(q, CORE(i) + C_STATIC_CFG), ==, 0x43210100);
        g_assert_cmphex(rd(q, SHIM(i) + SH_VP0), ==, 0);
        g_assert_cmphex(rd(q, DPHY(i) + D_CMN_TBIT2), ==, 0x28);
    }
    qtest_quit(q);
}

/*
 * The DPHY_RX common comes ready (wrapper LANE CMN_READY,
 * "completion of the startup process of the common module") only with
 * O_CMN_SSM_EN / O_CMN_RX_MODE_EN set (sheet 98 CMN_DIG_TBIT2), the
 * common out of reset (LANE_RSTB_CMN "0: asserted 1: released") and
 * powered (PSO_CMN "1: CMN is power OFF"); TRM 12.7.2.3.1.2.1: the common
 * is configured before it is released from reset.  The HW-VERIFY on the
 * reading is in csi.md and the model.
 */
static void test_dphy_cmn_ready(void)
{
    QTestState *q = start(NULL);

    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(rd(q, DPHY_WRAP(i)) & W_CMN_READY, ==, 0);
        wr(q, DPHY(i) + D_CMN_TBIT2, BIT(0) | BIT(10) | (0x14u << 1));
        qtest_clock_step(q, MS);
        g_assert_cmphex(rd(q, DPHY_WRAP(i)) & W_CMN_READY, ==, 0);
        wr(q, DPHY_WRAP(i), W_RSTB_CMN);
        g_assert_true(poll(q, DPHY_WRAP(i), W_CMN_READY, W_CMN_READY,
                           10000, 10 * MS));
        /*
         * Figure 12-537: a lane comes ready on its own release once the
         * common is ready; the lanes are released from CSI_RX_IFn
         * DPHY_LANE_CONTROL (TI Linux cdns-csi2rx.c writes it before
         * phy_power_on)
         */
        g_assert_cmphex(rd(q, DPHY(i) + D_ISO_CL) & 1, ==, 0);
        wr(q, CORE(i) + C_DPHY_LANE, LANES_1);
        g_assert_cmphex(rd(q, DPHY(i) + D_ISO_CL) & 1, ==, 1);
        /* Powered off */
        wr(q, DPHY_WRAP(i), W_RSTB_CMN | W_PSO_CMN);
        g_assert_true(poll(q, DPHY_WRAP(i), W_CMN_READY, 0, 10000, 10 * MS));
        wr(q, DPHY_WRAP(i), W_RSTB_CMN);
        g_assert_true(poll(q, DPHY_WRAP(i), W_CMN_READY, W_CMN_READY,
                           10000, 10 * MS));
        /* reset asserted again */
        wr(q, DPHY_WRAP(i), 0);
        g_assert_true(poll(q, DPHY_WRAP(i), W_CMN_READY, 0, 10000, 10 * MS));
    }
    qtest_quit(q);
}

/*
 * CSI_RX_IF_VP0/VP1 EN_CFG at 1 locks the register's other fields
 * against writes; IH_CFG/IW_CFG writes blocked while enabled (sheet 74).
 */
static void test_vp_lock(void)
{
    QTestState *q = start(NULL);

    for (int i = 0; i < 3; i++) {
        for (uint64_t vp = SH_VP0; vp <= SH_VP1; vp += 4) {
            wr(q, SHIM(i) + vp, (100u << 16) | 200u);
            wr(q, SHIM(i) + vp, BIT(31) | (100u << 16) | 200u);
            wr(q, SHIM(i) + vp, BIT(31) | (7u << 16) | 9u);
            g_assert_cmphex(rd(q, SHIM(i) + vp), ==,
                            BIT(31) | (100u << 16) | 200u);
            wr(q, SHIM(i) + vp, 0);
            g_assert_cmphex(rd(q, SHIM(i) + vp) >> 31, ==, 0);
            wr(q, SHIM(i) + vp, (7u << 16) | 9u);
            g_assert_cmphex(rd(q, SHIM(i) + vp), ==, (7u << 16) | 9u);
            wr(q, SHIM(i) + vp, 0);
        }
    }
    qtest_quit(q);
}

/*
 * With the link up and a stream running the protocol block
 * flags the packets (INFO_IRQS SP_RCVD, LP_RCVD "Short/Long Packet
 * received by the protocol module") and INTEGRATION_DEBUG shows its FSM
 * (one-hot) and the last short packet's DT (a short packet DT 0-0Fh)
 * (sheet 74).
 */
static void test_packets(void)
{
    QTestState *q = start(NULL);

    stream_start(q, 0, 0x1);
    g_assert_true(wait_frame(q, 0));
    for (int k = 0; k < 5; k++) {
        uint32_t v = rd(q, CORE(0) + C_INTEG_DEBUG);
        uint32_t fsm = v >> 28;

        g_assert_true(fsm == 1 || fsm == 2 || fsm == 4);
        g_assert_cmpuint((v >> 16) & 0x3f, <=, 0x0f);
        qtest_clock_step(q, 7 * MS);
    }
    wr(q, CORE(0) + C_INFO_IRQS, INFO_SP_RCVD | INFO_LP_RCVD);
    g_assert_cmphex(rd(q, CORE(0) + C_INFO_IRQS) & 3, ==, 0);
    g_assert_true(wait_frame(q, 0));
    qtest_quit(q);
}

/* The VC the source sends on (sheet 74 INTEGRATION_DEBUG PROT_VC). */
static uint32_t source_vc(QTestState *q, int i)
{
    return (rd(q, CORE(i) + C_INTEG_DEBUG) >> 22) & 0xf;
}

/*
 * Frame capture counter (TRM 12.7.1.3.8.9-10): FCC_CTRL
 * FRAME_COUNTER advances with the frames on FCC_VC; FCC_CFG start and stop
 * frames raise MONITOR_IRQS STREAM0_FCC_START_IRQ (bit 3) and
 * STREAM0_FCC_STOP_IRQ (bit 4); "stop once the stop frame is reached".
 */
static void test_fcc(void)
{
    QTestState *q = start(NULL);
    uint64_t s0 = CORE(0) + C_S(0);
    uint32_t vc, f0, f;
    bool moved = false;

    stream_start(q, 0, 0x1);
    g_assert_true(wait_frame(q, 0));
    vc = source_vc(q, 0);
    wr(q, s0 + S_MON_CTRL, BIT(15) | (vc << 11));
    wr(q, s0 + S_FCC_CTRL, (vc << 1) | 1);
    f0 = rd(q, s0 + S_FCC_CTRL) >> 16;
    for (int t = 0; t < 200 && !moved; t++) {
        qtest_clock_step(q, MS);
        moved = (rd(q, s0 + S_FCC_CTRL) >> 16) != f0;
    }
    g_assert_true(moved);
    f = rd(q, s0 + S_FCC_CTRL) >> 16;
    wr(q, s0 + S_FCC_CTRL, vc << 1);
    wr(q, s0 + S_FCC_CFG, ((f + 4) << 16) | (f + 2));
    wr(q, s0 + S_FCC_CTRL, (vc << 1) | 1);
    g_assert_true(poll(q, CORE(0) + C_MON_IRQS, 0x18, 0x18, MS, 1000 * MS));
    wr(q, CORE(0) + C_MON_IRQS, 0x18);
    g_assert_cmphex(rd(q, CORE(0) + C_MON_IRQS) & 0x18, ==, 0);
    qtest_quit(q);
}

/*
 * STREAMn_MONITOR_FRAME PACKET_SIZE "Size of the current payload"
 * and NB "Number of the last frame processed" on FRAME_MON_VC (sheet 74).
 */
static void test_monitor_frame(void)
{
    QTestState *q = start(NULL);
    uint64_t s0 = CORE(0) + C_S(0);
    uint32_t a, b;

    stream_start(q, 0, 0x1);
    g_assert_true(wait_frame(q, 0));
    wr(q, s0 + S_MON_CTRL, BIT(15) | (source_vc(q, 0) << 11));
    for (int t = 0; t < 200 && !(rd(q, s0 + S_MON_FRAME) >> 16); t++) {
        qtest_clock_step(q, MS);
    }
    a = rd(q, s0 + S_MON_FRAME);
    g_assert_cmphex(a >> 16, !=, 0);
    qtest_clock_step(q, 40 * MS);
    b = rd(q, s0 + S_MON_FRAME);
    g_assert_cmphex(b & 0xffff, !=, a & 0xffff);    /* a later frame */
    qtest_quit(q);
}

/*
 * The monitor timer interrupt (TRM 12.7.1.3.8.11: MONITOR_CTRL
 * TIMER_EN, TIMER_VC; with TIMER_EN 0 the timer does not count, yet the
 * interrupt still fires at each EOF; MONITOR_IRQS [0] STREAM0_TIMER_IRQ), every frame.
 */
static void test_timer_irq(void)
{
    QTestState *q = start(NULL);
    uint64_t s0 = CORE(0) + C_S(0);
    uint32_t vc;

    stream_start(q, 0, 0x1);
    g_assert_true(wait_frame(q, 0));
    vc = source_vc(q, 0);
    wr(q, s0 + S_TIMER, 0);
    wr(q, s0 + S_MON_CTRL, BIT(15) | (vc << 11) | BIT(10) | BIT(9) |
                           (vc << 5));
    g_assert_true(poll(q, CORE(0) + C_MON_IRQS, 1, 1, MS, 1000 * MS));
    wr(q, CORE(0) + C_MON_IRQS, 1);
    g_assert_cmphex(rd(q, CORE(0) + C_MON_IRQS) & 1, ==, 0);
    g_assert_true(poll(q, CORE(0) + C_MON_IRQS, 1, 1, MS, 1000 * MS));
    qtest_quit(q);
}

/*
 * The line/byte counter interrupt (TRM 12.7.1.3.8.12: MONITOR_LB
 * LINE_COUNT / BYTE_COUNT, MONITOR_CTRL LB_EN / LB_VC; in every frame
 * the interrupt fires at byte BYTE_COUNT of line LINE_COUNT; MONITOR_IRQS [1] STREAM0_LB_IRQ).
 */
static void test_lb_irq(void)
{
    QTestState *q = start(NULL);
    uint64_t s0 = CORE(0) + C_S(0);
    uint32_t vc;

    stream_start(q, 0, 0x1);
    g_assert_true(wait_frame(q, 0));
    vc = source_vc(q, 0);
    wr(q, s0 + S_MON_LB, (1u << 16) | 4);
    wr(q, s0 + S_MON_CTRL, BIT(15) | (vc << 11) | BIT(4) | vc);
    g_assert_true(poll(q, CORE(0) + C_MON_IRQS, 2, 2, MS, 1000 * MS));
    wr(q, CORE(0) + C_MON_IRQS, 2);
    g_assert_true(poll(q, CORE(0) + C_MON_IRQS, 2, 2, MS, 1000 * MS));
    qtest_quit(q);
}

/*
 * MONITOR_CTRL FRAME_LENGTH "frame length in lines to detect
 * truncated frames" (sheet 74): a FRAME_LENGTH longer than any frame flags
 * the frames on a frame-monitor bit of MONITOR_IRQS (FRAME_IRQ 2,
 * FRAME_CNT_ERROR 5, FRAME_MISMATCH 6, LINE_CNT_ERROR 7: TI does not say
 * which).
 */
static void test_truncated(void)
{
    QTestState *q = start(NULL);
    uint64_t s0 = CORE(0) + C_S(0);

    stream_start(q, 0, 0x1);
    g_assert_true(wait_frame(q, 0));
    wr(q, s0 + S_MON_CTRL, (0xffffu << 16) | BIT(15) |
                           (source_vc(q, 0) << 11));
    for (int t = 0; t < 200 && !(rd(q, CORE(0) + C_MON_IRQS) & 0xe4); t++) {
        qtest_clock_step(q, MS);
    }
    g_assert_cmphex(rd(q, CORE(0) + C_MON_IRQS) & 0xe4, !=, 0);
    qtest_quit(q);
}

/*
 * An unmasked monitor event reaches the GIC (TRM 12.7.1.3.4 Table
 * 12-465 lists MONITOR_IRQS_MASK_CFG under CSI_LEVEL, SPI_IN 186 + 4i;
 * Table 12-463 differs: either line is accepted, as in csi.md) and drops
 * on W1C.
 */
static void test_monitor_line(void)
{
    QTestState *q = start(NULL);
    uint64_t s0 = CORE(0) + C_S(0);
    uint32_t vc;

    stream_start(q, 0, 0x1);
    g_assert_true(wait_frame(q, 0));
    vc = source_vc(q, 0);
    wr(q, s0 + S_MON_CTRL, BIT(15) | (vc << 11) | BIT(9) | (vc << 5));
    g_assert_true(poll(q, CORE(0) + C_MON_IRQS, 1, 1, MS, 1000 * MS));
    g_assert_false(qtest_get_irq(q, SPI_CSI_LEVEL(0)) ||
                   qtest_get_irq(q, SPI_CSI_IRQ(0)));
    wr(q, CORE(0) + C_MON_MASK, 1);
    g_assert_true(qtest_get_irq(q, SPI_CSI_LEVEL(0)) ||
                  qtest_get_irq(q, SPI_CSI_IRQ(0)));
    wr(q, s0 + S_MON_CTRL, 0);
    wr(q, CORE(0) + C_MON_IRQS, 0xff);
    g_assert_false(qtest_get_irq(q, SPI_CSI_LEVEL(0)) ||
                   qtest_get_irq(q, SPI_CSI_IRQ(0)));
    qtest_quit(q);
}

/*
 * STREAMn_FIFO_FILL_LVL MODE 1 holds the peak fill level until stop,
 * MODE 2 per frame (sheet 74): non-zero COUNT while frames come in.
 */
static void test_fifo_fill(void)
{
    QTestState *q = start(NULL);
    uint64_t s0 = CORE(0) + C_S(0), s1 = CORE(0) + C_S(1);

    wr(q, s0 + S_FIFO_FILL, 1u << 12);
    wr(q, s1 + S_FIFO_FILL, 2u << 12);
    stream_start(q, 0, 0x3);
    g_assert_true(wait_frame(q, 0));
    qtest_clock_step(q, 100 * MS);
    g_assert_cmphex(rd(q, s0 + S_FIFO_FILL) & 0x3ff, !=, 0);
    g_assert_cmphex(rd(q, s1 + S_FIFO_FILL) & 0x3ff, !=, 0);
    g_assert_cmphex((rd(q, s0 + S_FIFO_FILL) >> 12) & 3, ==, 1);
    qtest_quit(q);
}

/*
 * The CSI lines also reach MAIN2MCU_LVL_INTRTR0 inputs 254 + 3i ...
 * (CSI_IRQ 254, CSI_ERR_IRQ 255, CSI_LEVEL 256 for i = 0) and R5FSS0-2
 * core 0/1 VIM INTR_IN 79/78/80 + 3i (appendix sheet 1).  CSI_RX_IF1's
 * CSI_ERR_IRQ (INVALID_ACCESS unmasked): router IN 258, VIM 81.
 */
static void csi1_err(QTestState *q, bool on)
{
    if (on) {
        wr(q, CORE(1) + 0x500, 1);
        wr(q, CORE(1) + C_ERR_MASK, ERR_INVALID_ACCESS);
    } else {
        wr(q, CORE(1) + C_ERR_IRQS, ERR_INVALID_ACCESS);
    }
}

static void test_line_routes(void)
{
    QTestState *q = start(",r5f=all");

    qtest_irq_intercept_in(q, "/machine/soc/main-r5f0-0-vim");
    g_assert_false(qtest_get_irq(q, 81));
    csi1_err(q, true);
    g_assert_true(qtest_get_irq(q, 81));
    csi1_err(q, false);
    g_assert_false(qtest_get_irq(q, 81));
    qtest_quit(q);

    q = start("");
    qtest_irq_intercept_out(q, "/machine/soc/main2mcu-lvl-intr");
    wr(q, LVL_ROUTER + 0x4 + 4 * 5, BIT(16) | 258);
    g_assert_false(qtest_get_irq(q, 5));
    csi1_err(q, true);
    g_assert_true(qtest_get_irq(q, 5));
    csi1_err(q, false);
    g_assert_false(qtest_get_irq(q, 5));
    qtest_quit(q);
}

/*
 * 12.7.1.3.8.2-3: after reset the streams take all virtual channels and
 * data types (STREAMn_DATA_CFG 0), the lanes need no remapping
 * (STATIC_CFG 43210100h: DLn_MAP = n + 1), STREAMn_CFG reads the pixel
 * interface mode (0: pixel mode, one pixel per clock); 12.7.1.3.8.10-12:
 * MONITOR_IRQS_MASK_CFG is all 0 (every monitor interrupt disabled);
 * 12.7.1.3.7: the ECC aggregator serves the module's 8 RAMs (sheet 74
 * ECC_AGGR_REV 66A02A01h, ECC_AGGR_STAT NUM_RAMS 8).
 */
static void test_power_on_config(void)
{
    QTestState *q = start(NULL);

    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(rd(q, CORE(i) + C_STATIC_CFG), ==, 0x43210100);
        g_assert_cmphex(rd(q, CORE(i) + C_MON_MASK), ==, 0);
        for (int n = 0; n < 4; n++) {
            g_assert_cmphex(rd(q, CORE(i) + C_S(n) + S_DATA_CFG), ==, 0);
            g_assert_cmphex(rd(q, CORE(i) + C_S(n) + S_CFG), ==, 0);
        }
        g_assert_cmphex(rd(q, ECC(i) + 0x0), ==, 0x66a02a01);
        g_assert_cmphex(rd(q, ECC(i) + 0xc) & 0x7ff, ==, 8);
    }
    qtest_quit(q);
}

/*
 * 12.7.1.3.8.9-10, Figure 12-531: the stream outputs from the start frame
 * and stops once the stop frame is reached: FCC_STOP_IRQ, the pixel output
 * stops and STREAM_STATUS returns to idle (RUNNING 0, shim STREAMn_IDLE 1).
 */
static void test_fcc_stop_idle(void)
{
    QTestState *q = start(NULL);
    uint64_t s0 = CORE(0) + C_S(0);
    uint32_t vc, f;

    stream_start(q, 0, 0x1);
    g_assert_true(wait_frame(q, 0));
    vc = source_vc(q, 0);
    wr(q, s0 + S_MON_CTRL, BIT(15) | (vc << 11));
    qtest_clock_step(q, 40 * MS);
    f = rd(q, s0 + S_FCC_CTRL) >> 16;
    g_assert_cmphex(f, !=, 0);
    wr(q, s0 + S_FCC_CFG, ((f + 3) << 16) | (f + 1));
    wr(q, s0 + S_FCC_CTRL, (vc << 1) | 1);
    g_assert_true(poll(q, CORE(0) + C_MON_IRQS, BIT(4), BIT(4), MS,
                       1000 * MS));
    g_assert_cmphex(rd(q, CORE(0) + C_MON_IRQS) & BIT(3), ==, BIT(3));
    g_assert_cmphex(rd(q, s0 + S_STATUS) & STATUS_RUNNING, ==, 0);
    g_assert_cmphex(rd(q, SHIM(0) + SH_CNTL) & BIT(8), ==, BIT(8));
    qtest_quit(q);
}

/*
 * 12.7.1.3.8.10 step 1: FCC_CFG 0 ("Set to '0' for free-running"): with
 * FCC_EN set the stream outputs every frame, no FCC start or stop event,
 * the stream keeps running and FRAME_COUNTER follows the frames.
 */
static void test_fcc_free_run(void)
{
    QTestState *q = start(NULL);
    uint64_t s0 = CORE(0) + C_S(0);
    uint32_t vc, f0;

    stream_start(q, 0, 0x1);
    g_assert_true(wait_frame(q, 0));
    vc = source_vc(q, 0);
    wr(q, s0 + S_FCC_CFG, 0);
    wr(q, s0 + S_MON_CTRL, BIT(15) | (vc << 11));
    wr(q, s0 + S_FCC_CTRL, (vc << 1) | 1);
    qtest_clock_step(q, 40 * MS);
    f0 = rd(q, s0 + S_FCC_CTRL) >> 16;
    qtest_clock_step(q, 200 * MS);
    g_assert_cmpuint(rd(q, s0 + S_FCC_CTRL) >> 16, >, f0);
    g_assert_cmphex(rd(q, CORE(0) + C_MON_IRQS) & 0x18, ==, 0);
    g_assert_cmphex(rd(q, s0 + S_STATUS) & STATUS_RUNNING, ==,
                    STATUS_RUNNING);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-csi-rx-behav/stream-stop-irq",
                   test_stream_stop_irq);
    qtest_add_func("/j784s4-csi-rx-behav/stream-abort-irq",
                   test_stream_abort_irq);
    qtest_add_func("/j784s4-csi-rx-behav/info-irq-line", test_info_irq_line);
    qtest_add_func("/j784s4-csi-rx-behav/error-irq-line",
                   test_error_irq_line);
    qtest_add_func("/j784s4-csi-rx-behav/asf-test-mask", test_asf_test_mask);
    qtest_add_func("/j784s4-csi-rx-behav/asf-esm", test_asf_esm);
    qtest_add_func("/j784s4-csi-rx-behav/ecc-esm", test_ecc_esm);
    qtest_add_func("/j784s4-csi-rx-behav/ecc-svbus", test_ecc_svbus);
    qtest_add_func("/j784s4-csi-rx-behav/lpsc-reset", test_lpsc_reset);
    qtest_add_func("/j784s4-csi-rx-behav/dphy-cmn-ready",
                   test_dphy_cmn_ready);
    qtest_add_func("/j784s4-csi-rx-behav/vp-lock", test_vp_lock);
    qtest_add_func("/j784s4-csi-rx-behav/packets", test_packets);
    qtest_add_func("/j784s4-csi-rx-behav/fcc", test_fcc);
    qtest_add_func("/j784s4-csi-rx-behav/monitor-frame", test_monitor_frame);
    qtest_add_func("/j784s4-csi-rx-behav/timer-irq", test_timer_irq);
    qtest_add_func("/j784s4-csi-rx-behav/lb-irq", test_lb_irq);
    qtest_add_func("/j784s4-csi-rx-behav/truncated", test_truncated);
    qtest_add_func("/j784s4-csi-rx-behav/monitor-line", test_monitor_line);
    qtest_add_func("/j784s4-csi-rx-behav/fifo-fill", test_fifo_fill);
    qtest_add_func("/j784s4-csi-rx-behav/line-routes", test_line_routes);
    qtest_add_func("/j784s4-csi-rx-behav/power-on-config",
                   test_power_on_config);
    qtest_add_func("/j784s4-csi-rx-behav/fcc-stop-idle", test_fcc_stop_idle);
    qtest_add_func("/j784s4-csi-rx-behav/fcc-free-run", test_fcc_free_run);
    return g_test_run();
}
