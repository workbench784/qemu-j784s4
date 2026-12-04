/*
 * QTest for the J784S4 DSS_DSI0/1 and DPHY_TX0/1 register models
 * (hw/display/ti-j784s4-dsi.c, docs/j784s4/blocks/dss/model.md): reset values
 * from TI's
 * register workbook (sheets 101_DSS_DSI0, 99_DPHY_TX0), access types, the
 * D-PHY PLL lock / CMN ready sequence of TI Linux cdns-dphy.c (j721e ops)
 * with its calibration wait, lock time, divider and PSM checks (sheet 99),
 * the DSI lock and lane ready of cdns-dsi-core.c, and the MCTL_MAIN_STS
 * flags and the FUNC interrupt (TRM SPRUJ52E 12.6.4.7.4.1); the FUNC line's
 * other sinks (MAIN2MCU_LVL_INTRTR0 IN 224/225, MAIN R5 INTR_IN 76/77) and
 * the ASF with its fatal / non-fatal lines to ESM0 (appendix 002).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define GIC_PATH        "/machine/soc/gic"

#define DPHY_TX0        0x04480000ULL
#define DPHY_TX1        0x04481000ULL
#define DSI0            0x04800000ULL
#define DSI1            0x04900000ULL
#define DSI0_WRAP       0x04710000ULL
#define DSI1_WRAP       0x04720000ULL
#define DSI0_SPI        600     /* GIC SPI_IN 632, TI dtb GIC_SPI 600 */
#define DSI1_SPI        601     /* GIC SPI_IN 633 (appendix 002) */
#define ESM0_RAW(ev)    (0x00700400ULL + ((ev) / 32) * 0x20)
#define MAIN2MCU_LVL_MUXCNTL(o) (0x00a10004ULL + (o) * 4)

/* DSI registers (sheet 101, TI Linux cdns-dsi-core.c) */
#define IP_CONF                 0x000
#define MCTL_MAIN_DATA_CTL      0x004
#define MCTL_MAIN_PHY_CTL       0x008
#define MCTL_MAIN_EN            0x00c
#define MCTL_DPHY_CFG0          0x010
#define MCTL_MAIN_STS           0x024
#define MCTL_LANE_STS           0x02c
#define DIRECT_CMD_SEND         0x080
#define DIRECT_CMD_MAIN_SETTINGS 0x084
#define DIRECT_CMD_STS          0x088
#define DIRECT_CMD_WRDAT        0x090
#define DIRECT_CMD_STS_CTL      0x138
#define DIRECT_CMD_STS_CLR      0x158
#define DIRECT_CMD_STS_FLAG     0x178
#define VID_MAIN_CTL            0x0b0
#define MCTL_MAIN_STS_CTL       0x130
#define MCTL_MAIN_STS_CLR       0x150
#define MCTL_MAIN_STS_FLAG      0x170
#define DPI_CFG                 0x1ac
#define ID_REG                  0x1fc
#define ASF_INT_STATUS          0x200
#define ASF_INT_RAW_STATUS      0x204
#define ASF_INT_MASK            0x208
#define ASF_INT_TEST            0x20c
#define ASF_FATAL_NONFATAL_SELECT 0x210
#define WRAP_ASF_STATUS         0x010   /* DSI_DSI_0_ASF_STATUS */
#define ASF_TRANS_TO_FAULT_STATUS 0x238

/* D-PHY TX registers (sheet 99, TI Linux cdns-dphy.c) */
#define DPHY_CMN_SSM            0x020
#define DPHY_CMN_PWM            0x040
#define DPHY_BAND_CFG           0xb00
#define WIZ_MOD_VER             0xf00
#define WIZ_PLL_CTRL            0xf04
#define WIZ_STATUS              0xf08
#define WIZ_RST_CTRL            0xf0c
#define WIZ_PSM_FREQ            0xf10
#define WIZ_IPCONFIG            0xf14
#define DPHY_CMN_FBDIV          0x04c
#define DPHY_CMN_OPIPDIV        0x050
#define DPHY_PSM_CFG            0xb04
#define DPHY_CLK0_TM            0x154   /* CLK0_TX_DIG_TBIT14 */
#define DPHY_DL_TM(k)           (0x26c + 0x100 * (k))   /* DLk_TX_DIG_TBIT20 */
#define WIZ_PLLRES              0xff8
#define WIZ_DIAG_TEST           0xffc
#define PLL_LOCK                0x80000000u
#define CMN_READY               0x80000000u

/* SSM_WAIT_BGCAL_EN at reset (14h us) and the model's PLL lock time */
#define BGCAL_NS                20000
#define LOCK_NS                 10000

static QTestState *start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    qtest_irq_intercept_in(q, GIC_PATH);
    return q;
}

static void test_reset(void)
{
    QTestState *q = start();
    uint64_t dsi[] = { DSI0, DSI1 };
    uint64_t wrap[] = { DSI0_WRAP, DSI1_WRAP };
    uint64_t dphy[] = { DPHY_TX0, DPHY_TX1 };

    for (int i = 0; i < 2; i++) {
        /* cdns-dsi-core.c:1322 REV_VENDOR_ID(ID_REG) must be 0xcad */
        g_assert_cmphex(qtest_readl(q, dsi[i] + ID_REG), ==, 0xCADD5131);
        g_assert_cmphex(qtest_readl(q, dsi[i] + ID_REG) >> 20, ==, 0xcad);
        g_assert_cmphex(qtest_readl(q, dsi[i] + IP_CONF), ==, 0x948490D0);
        g_assert_cmphex(qtest_readl(q, dsi[i] + MCTL_DPHY_CFG0), ==, 0x600);
        g_assert_cmphex(qtest_readl(q, dsi[i] + VID_MAIN_CTL), ==,
                        0x80000000);
        g_assert_cmphex(qtest_readl(q, dsi[i] + DPI_CFG), ==, 0x08000000);
        g_assert_cmphex(qtest_readl(q, dsi[i] + ASF_INT_MASK), ==, 0x7f);
        g_assert_cmphex(qtest_readl(q, dsi[i] + MCTL_MAIN_STS), ==, 0);
        g_assert_cmphex(qtest_readl(q, wrap[i] + 0x0), ==, 0x640A1101);

        g_assert_cmphex(qtest_readl(q, dphy[i] + WIZ_MOD_VER), ==,
                        0x69923801);
        g_assert_cmphex(qtest_readl(q, dphy[i] + WIZ_PLL_CTRL), ==,
                        0x10FF0101);
        /* not ready; the supply-good bits read 1 (HW-VERIFY in the model) */
        g_assert_cmphex(qtest_readl(q, dphy[i] + WIZ_STATUS), ==, 0x6);
        g_assert_cmphex(qtest_readl(q, dphy[i] + WIZ_PSM_FREQ), ==, 1);
        g_assert_cmphex(qtest_readl(q, dphy[i] + WIZ_IPCONFIG), ==, 1);
        g_assert_cmphex(qtest_readl(q, dphy[i] + DPHY_CMN_SSM), ==, 0x28);
        g_assert_cmphex(qtest_readl(q, dphy[i] + DPHY_CMN_PWM), ==,
                        0x800000);
    }
    g_assert_false(qtest_get_irq(q, DSI0_SPI));
    g_assert_false(qtest_get_irq(q, DSI1_SPI));
    qtest_quit(q);
}

static void test_access(void)
{
    QTestState *q = start();

    /* read-only: ID_REG, IP_CONF, WIZ MOD_VER */
    qtest_writel(q, DSI0 + ID_REG, 0);
    g_assert_cmphex(qtest_readl(q, DSI0 + ID_REG), ==, 0xCADD5131);
    qtest_writel(q, DSI0 + IP_CONF, 0);
    g_assert_cmphex(qtest_readl(q, DSI0 + IP_CONF), ==, 0x948490D0);
    qtest_writel(q, DPHY_TX0 + WIZ_MOD_VER, 0);
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_MOD_VER), ==, 0x69923801);

    /* R/W with reserved bits: MCTL_DPHY_CFG0 0x001F07F3 */
    qtest_writel(q, DSI0 + MCTL_DPHY_CFG0, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_DPHY_CFG0), ==, 0x001F07F3);
    /* DSI1 is a separate instance */
    g_assert_cmphex(qtest_readl(q, DSI1 + MCTL_DPHY_CFG0), ==, 0x600);

    /* write-only registers read 0 */
    qtest_writel(q, DSI0 + DIRECT_CMD_SEND, 0x12345678);
    g_assert_cmphex(qtest_readl(q, DSI0 + DIRECT_CMD_SEND), ==, 0);

    /* WIZ PLL_CTRL: PLL_LOCK (bit 31) is read-only, bits 27:26, 15:14,
     * 7:5 reserved */
    qtest_writel(q, DPHY_TX0 + WIZ_PLL_CTRL, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_PLL_CTRL), ==, 0x73FF3F1F);
    /* WIZ STATUS is read-only */
    qtest_writel(q, DPHY_TX0 + WIZ_STATUS, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_STATUS), ==, 0x6);

    /* the wrapper's DPI_SECURE: bit 0 R/W, bit 1 R/W1TC */
    qtest_writel(q, DSI0_WRAP + 0xc, 3);
    g_assert_cmphex(qtest_readl(q, DSI0_WRAP + 0xc), ==, 1);
    /* the wrapper's DPI_CONTROL (cdns-dsi-j721e.c DSI_WRAP_DPI_0_EN) */
    qtest_writel(q, DSI0_WRAP + 0x4, 1);
    g_assert_cmphex(qtest_readl(q, DSI0_WRAP + 0x4), ==, 1);

    /* an offset with no register reads 0 */
    g_assert_cmphex(qtest_readl(q, DSI0 + 0x1000), ==, 0);
    qtest_quit(q);
}

/* cdns-dphy.c cdns_dphy_power_on() with the j721e ops, then the DSI. */
static void dphy_power_on(QTestState *q, uint64_t dphy)
{
    qtest_writel(q, dphy + WIZ_PSM_FREQ, 19);
    qtest_writel(q, dphy + DPHY_CMN_PWM,
                 qtest_readl(q, dphy + DPHY_CMN_PWM) | 6 | (0x101 << 10) |
                 (8 << 20));
    /* IPDIV 2, OPDIV 2, FBDIV 0x1b8: PLL_PD and PLL_PSO 0 */
    qtest_writel(q, dphy + WIZ_PLL_CTRL, 2 | (2 << 8) | (0x1b8 << 16));
    g_assert_false(qtest_readl(q, dphy + WIZ_PLL_CTRL) & 0x80000000u);
    qtest_writel(q, dphy + WIZ_RST_CTRL, 0x80000000u);
    g_assert_false(qtest_readl(q, dphy + WIZ_PLL_CTRL) & 0x80000000u);
    qtest_writel(q, dphy + DPHY_BAND_CFG, 7 | (7 << 5));
    /* start the TX state machine: SSM_EN | TX_MODE_EN, keep the wait time */
    qtest_writel(q, dphy + DPHY_CMN_SSM,
                 (qtest_readl(q, dphy + DPHY_CMN_SSM) & 0x1fe) | 1 | (1 << 9));
    /* wait_for_pll_lock / wait_for_cmn_ready: 20 us calibration + lock */
    qtest_clock_step(q, BGCAL_NS + LOCK_NS);
}

static void test_dphy(void)
{
    QTestState *q = start();

    dphy_power_on(q, DPHY_TX0);
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_PLL_CTRL), ==,
                    0x80000000u | 2 | (2 << 8) | (0x1b8 << 16));
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_STATUS), ==, 0x80000006u);
    /* the other D-PHY did not move */
    g_assert_cmphex(qtest_readl(q, DPHY_TX1 + WIZ_STATUS), ==, 0x6);

    /* power-down, power shut-off and CMN shut-off drop lock and ready */
    qtest_writel(q, DPHY_TX0 + WIZ_PLL_CTRL,
                 qtest_readl(q, DPHY_TX0 + WIZ_PLL_CTRL) | (1 << 28));
    g_assert_false(qtest_readl(q, DPHY_TX0 + WIZ_PLL_CTRL) & 0x80000000u);
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_STATUS), ==, 0x6);
    qtest_writel(q, DPHY_TX0 + WIZ_PLL_CTRL,
                 qtest_readl(q, DPHY_TX0 + WIZ_PLL_CTRL) & ~(1u << 28));
    /* the PLL relocks after the lock time; the calibration is long done */
    g_assert_false(qtest_readl(q, DPHY_TX0 + WIZ_PLL_CTRL) & 0x80000000u);
    qtest_clock_step(q, LOCK_NS);
    g_assert_true(qtest_readl(q, DPHY_TX0 + WIZ_PLL_CTRL) & 0x80000000u);
    qtest_writel(q, DPHY_TX0 + WIZ_IPCONFIG, 0x80000001u);
    g_assert_false(qtest_readl(q, DPHY_TX0 + WIZ_PLL_CTRL) & 0x80000000u);
    /* CMN back on: the start-up machine runs its calibration again */
    qtest_writel(q, DPHY_TX0 + WIZ_IPCONFIG, 1);
    qtest_clock_step(q, BGCAL_NS);
    g_assert_false(qtest_readl(q, DPHY_TX0 + WIZ_STATUS) & 0x80000000u);
    qtest_clock_step(q, LOCK_NS);
    g_assert_true(qtest_readl(q, DPHY_TX0 + WIZ_STATUS) & 0x80000000u);
    /* cdns_dphy_power_off(): SSM_EN cleared */
    qtest_writel(q, DPHY_TX0 + DPHY_CMN_SSM,
                 qtest_readl(q, DPHY_TX0 + DPHY_CMN_SSM) & ~1u);
    g_assert_false(qtest_readl(q, DPHY_TX0 + WIZ_PLL_CTRL) & 0x80000000u);
    g_assert_false(qtest_readl(q, DPHY_TX0 + WIZ_STATUS) & 0x80000000u);
    qtest_quit(q);
}

/*
 * cdns_dphy_power_on() up to "Start TX state machine" with the given
 * WIZ PLL_CTRL word, without waiting.
 */
static void dphy_start(QTestState *q, uint64_t dphy, uint32_t pll_ctrl)
{
    qtest_writel(q, dphy + WIZ_PSM_FREQ, 19);
    qtest_writel(q, dphy + WIZ_PLL_CTRL, pll_ctrl);
    qtest_writel(q, dphy + WIZ_RST_CTRL, 0x80000000u);
    qtest_writel(q, dphy + DPHY_BAND_CFG, 7 | (7 << 5));
    qtest_writel(q, dphy + DPHY_CMN_SSM,
                 (qtest_readl(q, dphy + DPHY_CMN_SSM) & 0x1fe) | 1 | (1 << 9));
}

#define PLL_WORD(ip, op, fb)    ((ip) | ((op) << 8) | ((fb) << 16))

static bool dphy_locked(QTestState *q, uint64_t dphy)
{
    return qtest_readl(q, dphy + WIZ_PLL_CTRL) & PLL_LOCK;
}

/* Start-up timing: calibration wait, lock time, ready, the DSI's view. */
static void test_dphy_timing(void)
{
    QTestState *q = start();

    /* the DSI watches the lock: PLL_LOCK_EN */
    qtest_writel(q, DSI0 + MCTL_MAIN_STS_CTL, 1);
    dphy_start(q, DPHY_TX0, PLL_WORD(2, 2, 0x1b8));
    /* SSM_WAIT_BGCAL_EN 14h us, then the lock time */
    qtest_clock_step(q, BGCAL_NS + LOCK_NS - 1);
    g_assert_false(dphy_locked(q, DPHY_TX0));
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_STATUS), ==, 0x6);
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS), ==, 0);
    g_assert_false(qtest_get_irq(q, DSI0_SPI));
    qtest_clock_step(q, 1);
    g_assert_true(dphy_locked(q, DPHY_TX0));
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_STATUS), ==, 0x80000006u);
    /* the lock reached the DSI by itself: flag and interrupt */
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS), ==, 1);
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS_FLAG), ==, 1);
    g_assert_true(qtest_get_irq(q, DSI0_SPI));
    qtest_writel(q, DSI0 + MCTL_MAIN_STS_CTL, 0);

    /* power off (SSM_EN 0), then on with a 100 us calibration wait */
    qtest_writel(q, DPHY_TX0 + DPHY_CMN_SSM, (0x14 << 1) | (1 << 9));
    g_assert_false(dphy_locked(q, DPHY_TX0));
    qtest_writel(q, DPHY_TX0 + DPHY_CMN_SSM, (100 << 1) | 1 | (1 << 9));
    qtest_clock_step(q, 100000 + LOCK_NS - 1);
    g_assert_false(dphy_locked(q, DPHY_TX0));
    qtest_clock_step(q, 1);
    g_assert_true(dphy_locked(q, DPHY_TX0));

    /* without TX_MODE_EN the PLL locks but CMN is not ready */
    qtest_writel(q, DPHY_TX0 + DPHY_CMN_SSM, (100 << 1) | 1);
    g_assert_true(dphy_locked(q, DPHY_TX0));
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_STATUS), ==, 0x6);
    qtest_writel(q, DPHY_TX0 + DPHY_CMN_SSM, (100 << 1) | 1 | (1 << 9));
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_STATUS), ==, 0x80000006u);

    /* the lane reset stops it all but keeps the PMA and WIZ settings */
    qtest_writel(q, DPHY_TX0 + WIZ_RST_CTRL, 0);
    g_assert_false(dphy_locked(q, DPHY_TX0));
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_PLL_CTRL), ==,
                    PLL_WORD(2, 2, 0x1b8));
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + DPHY_CMN_SSM), ==,
                    (100 << 1) | 1 | (1 << 9));
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_PSM_FREQ), ==, 19);
    qtest_writel(q, DPHY_TX0 + WIZ_RST_CTRL, 0x80000000u);
    qtest_clock_step(q, 100000 + LOCK_NS);
    g_assert_true(dphy_locked(q, DPHY_TX0));

    /* a new divider set relocks */
    qtest_writel(q, DPHY_TX0 + WIZ_PLL_CTRL, PLL_WORD(2, 2, 0x1b9));
    g_assert_false(dphy_locked(q, DPHY_TX0));
    qtest_clock_step(q, LOCK_NS);
    g_assert_true(dphy_locked(q, DPHY_TX0));
    /* DPHY_TX1 never started */
    g_assert_false(dphy_locked(q, DPHY_TX1));
    qtest_quit(q);
}

/* Sheet 99 PLL_CTRL divider values and ranges, DPHY_REF_CLK 19.2 MHz. */
static void test_dphy_dividers(void)
{
    static const struct {
        uint32_t pll;
        bool lock;
    } dc[] = {
        { PLL_WORD(2, 2, 0x1b8), true },    /* TI Linux, 1056 Mbps */
        { PLL_WORD(3, 2, 0x1b8), false },   /* IPDIV not 1/2/4/8 */
        { PLL_WORD(1, 2, 0xdc), false },    /* PFD 19.2 MHz: not < 19.2 */
        { PLL_WORD(4, 2, 0x370), false },   /* PFD 4.8 MHz: under 9.6 */
        { PLL_WORD(2, 0, 0x1b8), false },   /* OPDIV 0 */
        { PLL_WORD(2, 3, 0x1b8), false },   /* OPDIV not 1/2/4/8/16 */
        { PLL_WORD(2, 16, 0x1b8), true },   /* OPDIV 16 */
        { PLL_WORD(2, 2, 0), false },       /* FBDIV 0 */
        { PLL_WORD(2, 1, 260), false },     /* VCO 2496 MHz */
        { PLL_WORD(2, 1, 261), true },      /* VCO 2505.6 MHz */
        { PLL_WORD(2, 16, 534), true },     /* TI Linux at 159 Mbps */
        { PLL_WORD(2, 16, 535), false },    /* VCO 5136 MHz */
        { PLL_WORD(2, 2, 0x1b8) | (1u << 30), true },   /* PSO_DISABLE */
    };
    QTestState *q = start();

    for (size_t i = 0; i < G_N_ELEMENTS(dc); i++) {
        qtest_system_reset(q);
        dphy_start(q, DPHY_TX0, dc[i].pll);
        qtest_clock_step(q, BGCAL_NS + LOCK_NS);
        g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_PLL_CTRL), ==,
                        dc[i].pll | (dc[i].lock ? PLL_LOCK : 0));
        g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_STATUS), ==,
                        (dc[i].lock ? CMN_READY : 0) | 0x6);
    }

    /*
     * cdns_dphy_ref_set_pll_cfg(): the PMA test overrides carry the
     * divider set; WIZ FBDIV 0 and IPDIV 3 alone would not lock.
     */
    qtest_system_reset(q);
    qtest_writel(q, DPHY_TX0 + DPHY_CMN_OPIPDIV,
                 (1 << 6) | (2 << 7) | 1 | (2 << 1));
    qtest_writel(q, DPHY_TX0 + DPHY_CMN_FBDIV,
                 (1u << 21) | (1u << 10) | (108u << 22) | (330u << 11));
    dphy_start(q, DPHY_TX0, PLL_WORD(3, 2, 0));
    qtest_clock_step(q, BGCAL_NS + LOCK_NS);
    g_assert_true(dphy_locked(q, DPHY_TX0));
    /* an override to OP_DIV 0 loses the lock */
    qtest_writel(q, DPHY_TX0 + DPHY_CMN_OPIPDIV, (1 << 6) | 1 | (2 << 1));
    g_assert_false(dphy_locked(q, DPHY_TX0));
    /* the overrides off: back to the (invalid) WIZ values */
    qtest_writel(q, DPHY_TX0 + DPHY_CMN_OPIPDIV, 0);
    qtest_writel(q, DPHY_TX0 + DPHY_CMN_FBDIV, 0);
    qtest_writel(q, DPHY_TX0 + WIZ_PLL_CTRL, PLL_WORD(2, 2, 0x1b8));
    qtest_clock_step(q, LOCK_NS);
    g_assert_true(dphy_locked(q, DPHY_TX0));
    /* FB low count alone forced: 0 + (440 - 108 - 2) + 2 = 332, VCO 3187 */
    qtest_writel(q, DPHY_TX0 + DPHY_CMN_FBDIV, 1u << 21);
    g_assert_false(dphy_locked(q, DPHY_TX0));
    qtest_clock_step(q, LOCK_NS);
    g_assert_true(dphy_locked(q, DPHY_TX0));
    qtest_quit(q);
}

/* The PSM divider: WIZ PSM_FREQ or PCS_TX_DIG_TBIT1; 0 stops the PHY. */
static void test_dphy_psm(void)
{
    QTestState *q = start();

    dphy_start(q, DPHY_TX0, PLL_WORD(2, 2, 0x1b8));
    qtest_writel(q, DPHY_TX0 + WIZ_PSM_FREQ, 0);
    qtest_clock_step(q, 10 * (BGCAL_NS + LOCK_NS));
    g_assert_false(dphy_locked(q, DPHY_TX0));
    /* the PCS override gives the PSM clock: the machine starts now */
    qtest_writel(q, DPHY_TX0 + DPHY_PSM_CFG, (19 << 1) | 1);
    qtest_clock_step(q, BGCAL_NS + LOCK_NS - 1);
    g_assert_false(dphy_locked(q, DPHY_TX0));
    qtest_clock_step(q, 1);
    g_assert_true(dphy_locked(q, DPHY_TX0));
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_STATUS), ==, 0x80000006u);
    /* override with 0: stopped, though WIZ would now give 19 */
    qtest_writel(q, DPHY_TX0 + WIZ_PSM_FREQ, 19);
    qtest_writel(q, DPHY_TX0 + DPHY_PSM_CFG, 1);
    g_assert_false(dphy_locked(q, DPHY_TX0));
    qtest_writel(q, DPHY_TX0 + DPHY_PSM_CFG, 0);
    qtest_clock_step(q, BGCAL_NS + LOCK_NS);
    g_assert_true(dphy_locked(q, DPHY_TX0));
    qtest_quit(q);
}

/* Rows whose TI behaviour is the stored value, around a running PHY. */
static void test_dphy_store(void)
{
    QTestState *q = start();

    dphy_power_on(q, DPHY_TX0);
    g_assert_true(dphy_locked(q, DPHY_TX0));
    /* PLLRES "not being used currently": 7:0 R/W */
    qtest_writel(q, DPHY_TX0 + WIZ_PLLRES, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_PLLRES), ==, 0xff);
    /* DIAG_TEST: every bit reads back */
    qtest_writel(q, DPHY_TX0 + WIZ_DIAG_TEST, 0xa5c3e1f0);
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_DIAG_TEST), ==, 0xa5c3e1f0);
    qtest_writel(q, DPHY_TX0 + WIZ_DIAG_TEST, 0x5a3c1e0f);
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_DIAG_TEST), ==, 0x5a3c1e0f);
    /* IPCONFIG_CMN is for the RX IP only: stored, the TX keeps running */
    qtest_writel(q, DPHY_TX0 + WIZ_IPCONFIG, 0x7ffffffe);
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_IPCONFIG), ==, 6);
    /* CMN_RX_MODE_EN: stored, the TX keeps running */
    qtest_writel(q, DPHY_TX0 + DPHY_CMN_SSM,
                 qtest_readl(q, DPHY_TX0 + DPHY_CMN_SSM) | (1 << 10));
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + DPHY_CMN_SSM), ==,
                    0x28 | 1 | (1 << 9) | (1 << 10));
    /* MOD_VER is read-only */
    qtest_writel(q, DPHY_TX0 + WIZ_MOD_VER, 0);
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_MOD_VER), ==, 0x69923801);
    g_assert_true(dphy_locked(q, DPHY_TX0));
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_STATUS), ==, 0x80000006u);
    /* a machine reset stops the PHY and restores the sheet values */
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_PLL_CTRL), ==, 0x10ff0101);
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_STATUS), ==, 0x6);
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_DIAG_TEST), ==, 0);
    qtest_quit(q);
}

/*
 * The lane test muxes of sheet 99 (CLK0_TX_DIG_TBIT14, DL0-3_TX_DIG_TBIT20):
 * reset 0, every bit R/W on both instances, stored with no effect on a
 * running PHY or the DSI's lock (HW-VERIFY in the model), reset by a
 * machine reset.
 */
static void test_dphy_lane_tm(void)
{
    QTestState *q = start();
    uint64_t dphy[] = { DPHY_TX0, DPHY_TX1 };
    uint64_t tm[] = { DPHY_CLK0_TM, DPHY_DL_TM(0), DPHY_DL_TM(1),
                      DPHY_DL_TM(2), DPHY_DL_TM(3) };

    for (int i = 0; i < 2; i++) {
        for (int k = 0; k < ARRAY_SIZE(tm); k++) {
            g_assert_cmphex(qtest_readl(q, dphy[i] + tm[k]), ==, 0);
            qtest_writel(q, dphy[i] + tm[k], 0xa5c3e1f0);
            g_assert_cmphex(qtest_readl(q, dphy[i] + tm[k]), ==, 0xa5c3e1f0);
            qtest_writel(q, dphy[i] + tm[k], 0x5a3c1e0f);
            g_assert_cmphex(qtest_readl(q, dphy[i] + tm[k]), ==, 0x5a3c1e0f);
            qtest_writel(q, dphy[i] + tm[k], 0);
        }
    }
    /* one register per offset: the five do not alias each other */
    for (int k = 0; k < ARRAY_SIZE(tm); k++) {
        qtest_writel(q, DPHY_TX0 + tm[k], 0x100 + k);
    }
    for (int k = 0; k < ARRAY_SIZE(tm); k++) {
        g_assert_cmphex(qtest_readl(q, DPHY_TX0 + tm[k]), ==, 0x100 + k);
        g_assert_cmphex(qtest_readl(q, DPHY_TX1 + tm[k]), ==, 0);
    }

    dphy_power_on(q, DPHY_TX0);
    g_assert_true(dphy_locked(q, DPHY_TX0));
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS) & 1, ==, 1);
    /* force every analog lane input (global power-down included) */
    for (int k = 0; k < ARRAY_SIZE(tm); k++) {
        qtest_writel(q, DPHY_TX0 + tm[k], 0xffffffff);
        g_assert_cmphex(qtest_readl(q, DPHY_TX0 + tm[k]), ==, 0xffffffff);
    }
    qtest_clock_step(q, LOCK_NS);
    g_assert_true(dphy_locked(q, DPHY_TX0));
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_STATUS), ==, 0x80000006u);
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS) & 1, ==, 1);

    qtest_system_reset(q);
    for (int k = 0; k < ARRAY_SIZE(tm); k++) {
        g_assert_cmphex(qtest_readl(q, DPHY_TX0 + tm[k]), ==, 0);
    }
    qtest_quit(q);
}

/* cdns-dsi-core.c probe, cdns_dsi_init_link/hs_init, lanes ready. */
static void test_dsi_link(void)
{
    QTestState *q = start();
    uint32_t lanes = 4;

    /* probe: mask everything */
    qtest_writel(q, DSI0 + MCTL_MAIN_DATA_CTL, 0);
    qtest_writel(q, DSI0 + MCTL_MAIN_EN, 0);
    qtest_writel(q, DSI0 + MCTL_MAIN_PHY_CTL, 0);
    qtest_writel(q, DSI0 + MCTL_MAIN_STS_CTL, 0);

    /* cdns_dsi_hs_init(): all down, then the D-PHY, then the PLL */
    qtest_writel(q, DSI0 + MCTL_DPHY_CFG0, 0x3 | 0xf0 | 0x100 | 0x200 |
                 0x400);
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS), ==, 0);
    dphy_power_on(q, DPHY_TX0);
    qtest_writel(q, DSI0 + MCTL_MAIN_STS_CLR, 1);
    qtest_writel(q, DSI0 + MCTL_DPHY_CFG0, 0x1 | 0xf0 | 0x100 | 0x200);
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS), ==, 1);
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_LANE_STS), ==, 1u << 17);
    /* the lock is DPHY_TX0's: DSI1 does not see it */
    g_assert_cmphex(qtest_readl(q, DSI1 + MCTL_MAIN_STS), ==, 0);
    /* lanes out of reset, not started: not ready */
    qtest_writel(q, DSI0 + MCTL_DPHY_CFG0, 0x1 | 0xf0 | 0x100 | 0x200 |
                 (((1u << lanes) - 1) << 16) | (1u << 20));
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS), ==, 1);

    /* cdns_dsi_init_link(): CLK_LANE_EN | PLL_START | DATA_LANE_START(l) */
    qtest_writel(q, DSI0 + MCTL_MAIN_EN, (1 << 3) | 1 | (0xf << 4));
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS), ==, 0x3f);
    /* clock lane and four data lanes idle */
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_LANE_STS), ==,
                    (1u << 18) | (1u << 17) | 1 | (1 << 2) | (1 << 5) |
                    (1 << 7) |
                    (1 << 9));

    /* two lanes only */
    qtest_writel(q, DSI0 + MCTL_MAIN_EN, (1 << 3) | 1 | (0x3 << 4));
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS), ==, 0xf);

    /* the D-PHY loses lock: nothing is ready */
    qtest_writel(q, DPHY_TX0 + WIZ_PLL_CTRL,
                 qtest_readl(q, DPHY_TX0 + WIZ_PLL_CTRL) | (1 << 29));
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS), ==, 0);
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_LANE_STS), ==, 0);
    qtest_quit(q);
}

/*
 * TRM 12.8.2 (Tables 12-483, 12-484), sheet 76 DPHY_TX0_CTRL / DPHY_TX1_CTRL
 * LANE_FUNC_SEL (bits 1:0): 0 gives DPHY_TXn's PPI to DSI_n, 1 to
 * CSI_TX_IFn, 2-3 reserved; reset 0; bit 8 and 31:2 reserved.
 */
#define CTRL_MMR0_KICK0         0x00105008ULL
#define CTRL_MMR0_KICK1         0x0010500cULL
#define DPHY_TX_CTRL(n)         (0x00104300ULL + 4 * (n))

static void test_ppi_sel(void)
{
    QTestState *q = start();
    uint32_t link = 0x1 | 0xf0 | 0x100 | 0x200 | (0xfu << 16) | (1u << 20);

    /* reset 0: DSI mode */
    g_assert_cmphex(qtest_readl(q, DPHY_TX_CTRL(0)), ==, 0);
    g_assert_cmphex(qtest_readl(q, DPHY_TX_CTRL(1)), ==, 0);
    qtest_writel(q, CTRL_MMR0_KICK0, 0x68ef3490);
    qtest_writel(q, CTRL_MMR0_KICK1, 0xd172bc5a);
    /* only LANE_FUNC_SEL is writable, bit 8 included in the reserved bits */
    qtest_writel(q, DPHY_TX_CTRL(0), 0xffffffff);
    g_assert_cmphex(qtest_readl(q, DPHY_TX_CTRL(0)), ==, 3);
    qtest_writel(q, DPHY_TX_CTRL(0), 0x100);
    g_assert_cmphex(qtest_readl(q, DPHY_TX_CTRL(0)), ==, 0);

    /* DSI0 link up on DPHY_TX0 in DSI mode */
    dphy_power_on(q, DPHY_TX0);
    qtest_writel(q, DSI0 + MCTL_DPHY_CFG0, link);
    qtest_writel(q, DSI0 + MCTL_MAIN_EN, (1 << 3) | 1 | (0xf << 4));
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS), ==, 0x3f);
    qtest_writel(q, DSI0 + MCTL_MAIN_STS_CLR, 0x3f);
    qtest_writel(q, DSI0 + MCTL_MAIN_STS_CTL, 1 | (1 << 16));

    /* CSI mode: the PPI goes to CSI_TX_IF0, DSI0 sees no lock or ready */
    qtest_writel(q, DPHY_TX_CTRL(0), 1);
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS), ==, 0);
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_LANE_STS) & (1u << 17), ==, 0);
    /* the PHY itself stays locked */
    g_assert_true(dphy_locked(q, DPHY_TX0));
    /* the lock's falling edge flags PLL_LOCK */
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS_FLAG) & 1, ==, 1);
    g_assert_true(qtest_get_irq(q, DSI0_SPI));
    qtest_writel(q, DSI0 + MCTL_MAIN_STS_CLR, 0x3f);
    qtest_writel(q, DSI0 + MCTL_MAIN_STS_CTL, 0);

    /* reserved values connect neither */
    qtest_writel(q, DPHY_TX_CTRL(0), 2);
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS), ==, 0);
    qtest_writel(q, DPHY_TX_CTRL(0), 3);
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS), ==, 0);

    /* DPHY_TX1_CTRL does not touch DPHY_TX0 */
    qtest_writel(q, DPHY_TX_CTRL(0), 0);
    qtest_writel(q, DPHY_TX_CTRL(1), 1);
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS), ==, 0x3f);
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_LANE_STS) & (1u << 17), ==,
                    1u << 17);

    /* a machine reset returns DSI mode */
    qtest_writel(q, DPHY_TX_CTRL(0), 1);
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, DPHY_TX_CTRL(0)), ==, 0);
    g_assert_cmphex(qtest_readl(q, DPHY_TX_CTRL(1)), ==, 0);
    qtest_quit(q);
}

/* TRM 12.6.4.7.4.1: edge flags, clear, enables, the FUNC line. */
static void test_flags_irq(void)
{
    QTestState *q = start();

    /* flags are set on the edge even with the enables 0 */
    dphy_power_on(q, DPHY_TX0);
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS_FLAG), ==, 1);
    g_assert_false(qtest_get_irq(q, DSI0_SPI));
    /* enabling PLL_LOCK_EN raises the line on the pending flag */
    qtest_writel(q, DSI0 + MCTL_MAIN_STS_CTL, 1);
    g_assert_true(qtest_get_irq(q, DSI0_SPI));
    g_assert_false(qtest_get_irq(q, DSI1_SPI));
    /* write 1 to clear */
    qtest_writel(q, DSI0 + MCTL_MAIN_STS_CLR, 1);
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS_FLAG), ==, 0);
    g_assert_false(qtest_get_irq(q, DSI0_SPI));
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS_CLR), ==, 0);

    /* falling edge of PLL lock with PLL_LOCK_EDGE (bit 16) = 1 */
    qtest_writel(q, DSI0 + MCTL_MAIN_STS_CTL, 1 | (1 << 16));
    qtest_writel(q, DPHY_TX0 + WIZ_PLL_CTRL,
                 qtest_readl(q, DPHY_TX0 + WIZ_PLL_CTRL) | (1 << 28));
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS_FLAG), ==, 1);
    g_assert_true(qtest_get_irq(q, DSI0_SPI));
    qtest_writel(q, DSI0 + MCTL_MAIN_STS_CLR, 1);
    g_assert_false(qtest_get_irq(q, DSI0_SPI));
    /* a rising edge does not flag with EDGE = 1 */
    qtest_writel(q, DPHY_TX0 + WIZ_PLL_CTRL,
                 qtest_readl(q, DPHY_TX0 + WIZ_PLL_CTRL) & ~(1u << 28));
    qtest_clock_step(q, LOCK_NS);
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS), ==, 1);
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS_FLAG), ==, 0);

    /* clock lane ready flag (bit 1) and its enable */
    qtest_writel(q, DSI0 + MCTL_MAIN_STS_CTL, 2);
    qtest_writel(q, DSI0 + MCTL_DPHY_CFG0, 1u << 20);
    qtest_writel(q, DSI0 + MCTL_MAIN_EN, 1 << 3);
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS_FLAG), ==, 2);
    g_assert_true(qtest_get_irq(q, DSI0_SPI));

    /* a reset of the machine clears flags and line */
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS_FLAG), ==, 0);
    g_assert_cmphex(qtest_readl(q, DSI0 + MCTL_MAIN_STS_CTL), ==, 0);
    g_assert_false(qtest_get_irq(q, DSI0_SPI));
    g_assert_cmphex(qtest_readl(q, DPHY_TX0 + WIZ_PLL_CTRL), ==, 0x10FF0101);

    /* R/W1TC ASF status reads 0 and stays 0 */
    qtest_writel(q, DSI0 + ASF_TRANS_TO_FAULT_STATUS, 0xf);
    g_assert_cmphex(qtest_readl(q, DSI0 + ASF_TRANS_TO_FAULT_STATUS), ==, 0);
    qtest_quit(q);
}

/*
 * cdns-dsi-core.c cdns_dsi_transfer() for a DCS short write (and its
 * interrupt handler): the write completes once data lane 1 is ready.
 */
static void dcs_write(QTestState *q, uint32_t nat)
{
    qtest_writel(q, DSI0 + DIRECT_CMD_MAIN_SETTINGS,
                 (1 << 16) | (0x05 << 8) | nat);
    qtest_writel(q, DSI0 + DIRECT_CMD_WRDAT, 0);   /* DCS nop */
    qtest_writel(q, DSI0 + DIRECT_CMD_STS_CLR, 0x7fe);
    qtest_writel(q, DSI0 + DIRECT_CMD_STS_CTL, 0x7fe);
    qtest_writel(q, DSI0 + DIRECT_CMD_SEND, 0);
}

static void test_direct_cmd(void)
{
    QTestState *q = start();

    /* link down: the write waits, CMD_TRANSMISSION, no interrupt */
    dcs_write(q, 0);
    g_assert_cmphex(qtest_readl(q, DSI0 + DIRECT_CMD_STS), ==, 1);
    g_assert_cmphex(qtest_readl(q, DSI0 + DIRECT_CMD_STS_FLAG), ==, 0);
    g_assert_false(qtest_get_irq(q, DSI0_SPI));

    /* cdns_dsi_init_link(): lanes up, the write goes out */
    dphy_power_on(q, DPHY_TX0);
    qtest_writel(q, DSI0 + MCTL_DPHY_CFG0, 0x1 | 0xf0 | 0x100 | 0x200 |
                 (0xf << 16) | (1u << 20));
    qtest_writel(q, DSI0 + MCTL_MAIN_EN, (1 << 3) | 1 | (0xf << 4));
    g_assert_cmphex(qtest_readl(q, DSI0 + DIRECT_CMD_STS), ==, 2);
    g_assert_cmphex(qtest_readl(q, DSI0 + DIRECT_CMD_STS_FLAG), ==, 2);
    g_assert_true(qtest_get_irq(q, DSI0_SPI));
    /* the handler masks the flag it saw */
    qtest_writel(q, DSI0 + DIRECT_CMD_STS_CTL, 0x7fe & ~2);
    g_assert_false(qtest_get_irq(q, DSI0_SPI));
    /* sticky until _CLR, which clears status and flag */
    g_assert_cmphex(qtest_readl(q, DSI0 + DIRECT_CMD_STS), ==, 2);
    qtest_writel(q, DSI0 + DIRECT_CMD_STS_CLR, 2);
    g_assert_cmphex(qtest_readl(q, DSI0 + DIRECT_CMD_STS), ==, 0);
    g_assert_cmphex(qtest_readl(q, DSI0 + DIRECT_CMD_STS_FLAG), ==, 0);
    qtest_writel(q, DSI0 + DIRECT_CMD_STS_CTL, 0);

    /* link up: a write completes at once */
    dcs_write(q, 0);
    g_assert_cmphex(qtest_readl(q, DSI0 + DIRECT_CMD_STS), ==, 2);
    g_assert_true(qtest_get_irq(q, DSI0_SPI));
    qtest_writel(q, DSI0 + DIRECT_CMD_STS_CLR, 0x7fe);
    g_assert_false(qtest_get_irq(q, DSI0_SPI));

    /* a trigger request: TRIGGER_COMPLETED */
    dcs_write(q, 5);
    g_assert_cmphex(qtest_readl(q, DSI0 + DIRECT_CMD_STS), ==, 4);
    g_assert_cmphex(qtest_readl(q, DSI0 + DIRECT_CMD_STS_FLAG), ==, 4);
    qtest_writel(q, DSI0 + DIRECT_CMD_STS_CLR, 0x7fe);

    /* a read (and a BTA request): no peripheral answers, nothing is set */
    dcs_write(q, 1);
    g_assert_cmphex(qtest_readl(q, DSI0 + DIRECT_CMD_STS), ==, 0);
    dcs_write(q, 6);
    g_assert_cmphex(qtest_readl(q, DSI0 + DIRECT_CMD_STS), ==, 0);
    g_assert_cmphex(qtest_readl(q, DSI0 + DIRECT_CMD_STS_FLAG), ==, 0);
    g_assert_false(qtest_get_irq(q, DSI0_SPI));
    /* DSI1 saw nothing */
    g_assert_cmphex(qtest_readl(q, DSI1 + DIRECT_CMD_STS), ==, 0);
    qtest_quit(q);
}

/* the FUNC line of DSI @n up: PLL lock flag with PLL_LOCK_EN */
static void func_raise(QTestState *q, int n)
{
    uint64_t dsi = n ? DSI1 : DSI0;

    dphy_power_on(q, n ? DPHY_TX1 : DPHY_TX0);
    qtest_writel(q, dsi + MCTL_MAIN_STS_CTL, 1);
}

static void func_clear(QTestState *q, int n)
{
    qtest_writel(q, (n ? DSI1 : DSI0) + MCTL_MAIN_STS_CLR, 1);
}

/*
 * Appendix 002 dss-dsi0.md / dss-dsi1.md: FUNC_INTR_OUT_0 to the MAIN
 * R5FSS0-2 CORE0/1 INTR_IN 76 / 77 and to MAIN2MCU_LVL_INTRTR0 IN 224 /
 * 225 (here routed to output 0, the MCU R5F VIM input 160).
 */
static void test_func_routes(void)
{
    for (int n = 0; n < 2; n++) {
        QTestState *q = qtest_init("-machine j784s4-evm,r5f=all");

        qtest_irq_intercept_in(q, "/machine/soc/main-r5f0-0-vim");
        g_assert_false(qtest_get_irq(q, 76 + n));
        func_raise(q, n);
        g_assert_true(qtest_get_irq(q, 76 + n));
        g_assert_false(qtest_get_irq(q, 77 - n));
        func_clear(q, n);
        g_assert_false(qtest_get_irq(q, 76 + n));
        qtest_quit(q);

        q = qtest_init("-machine j784s4-evm,r5f=all");
        qtest_irq_intercept_in(q, "/machine/soc/mcu-r5f0-vim");
        qtest_writel(q, MAIN2MCU_LVL_MUXCNTL(0), (224 + n) | (1u << 16));
        g_assert_false(qtest_get_irq(q, 160));
        func_raise(q, n);
        g_assert_true(qtest_get_irq(q, 160));
        func_clear(q, n);
        g_assert_false(qtest_get_irq(q, 160));
        qtest_quit(q);
    }
}

static bool esm(QTestState *q, int ev)
{
    return qtest_readl(q, ESM0_RAW(ev)) & (1u << (ev % 32));
}

/*
 * Sheet 101 ASF_INT_*: TEST sets RAW, STATUS is RAW & ~MASK, a write of 1
 * to either clears both, FATAL_NONFATAL_SELECT picks the output: ESM0 245
 * / 244 (DSI0), 248 / 247 (DSI1). The wrapper's DSI_0_ASF_STATUS shows RAW.
 */
static void test_asf(void)
{
    static const int fatal[2] = { 245, 248 };
    static const int nonfatal[2] = { 244, 247 };
    QTestState *q = start();

    for (int n = 0; n < 2; n++) {
        uint64_t dsi = n ? DSI1 : DSI0;
        uint64_t wrap = n ? DSI1_WRAP : DSI0_WRAP;

        g_assert_cmphex(qtest_readl(q, dsi + ASF_FATAL_NONFATAL_SELECT), ==,
                        0x7f);
        /* masked at reset: raw only, no line */
        qtest_writel(q, dsi + ASF_INT_TEST, 0x2);
        g_assert_cmphex(qtest_readl(q, dsi + ASF_INT_TEST), ==, 0);
        g_assert_cmphex(qtest_readl(q, dsi + ASF_INT_RAW_STATUS), ==, 0x2);
        g_assert_cmphex(qtest_readl(q, dsi + ASF_INT_STATUS), ==, 0);
        g_assert_cmphex(qtest_readl(q, wrap + WRAP_ASF_STATUS), ==, 0x2);
        g_assert_false(esm(q, fatal[n]));
        g_assert_false(esm(q, nonfatal[n]));
        /* unmasked: STATUS and the fatal line (SELECT resets to fatal) */
        qtest_writel(q, dsi + ASF_INT_MASK, 0);
        g_assert_cmphex(qtest_readl(q, dsi + ASF_INT_STATUS), ==, 0x2);
        g_assert_true(esm(q, fatal[n]));
        g_assert_false(esm(q, nonfatal[n]));
        /* a write to STATUS clears both */
        qtest_writel(q, dsi + ASF_INT_STATUS, 0x2);
        g_assert_cmphex(qtest_readl(q, dsi + ASF_INT_RAW_STATUS), ==, 0);
        g_assert_cmphex(qtest_readl(q, dsi + ASF_INT_STATUS), ==, 0);
        g_assert_cmphex(qtest_readl(q, wrap + WRAP_ASF_STATUS), ==, 0);
        /* non-fatal select, then a write to RAW clears both */
        qtest_writel(q, dsi + ASF_FATAL_NONFATAL_SELECT, 0);
        qtest_writel(q, dsi + ASF_INT_TEST, 0x41);
        g_assert_cmphex(qtest_readl(q, dsi + ASF_INT_STATUS), ==, 0x41);
        g_assert_true(esm(q, nonfatal[n]));
        qtest_writel(q, dsi + ASF_INT_RAW_STATUS, 0x41);
        g_assert_cmphex(qtest_readl(q, dsi + ASF_INT_STATUS), ==, 0);
        /* the wrapper's copy is read-only */
        qtest_writel(q, wrap + WRAP_ASF_STATUS, 0x7f);
        g_assert_cmphex(qtest_readl(q, wrap + WRAP_ASF_STATUS), ==, 0);
    }
    /* the ECC aggregators' uncorrected events (246 / 249) stay clear */
    g_assert_false(esm(q, 246));
    g_assert_false(esm(q, 249));
    g_assert_false(qtest_get_irq(q, DSI0_SPI));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-dsi/reset", test_reset);
    qtest_add_func("/j784s4-dsi/access", test_access);
    qtest_add_func("/j784s4-dsi/dphy", test_dphy);
    qtest_add_func("/j784s4-dsi/dphy-timing", test_dphy_timing);
    qtest_add_func("/j784s4-dsi/dphy-dividers", test_dphy_dividers);
    qtest_add_func("/j784s4-dsi/dphy-psm", test_dphy_psm);
    qtest_add_func("/j784s4-dsi/dphy-store", test_dphy_store);
    qtest_add_func("/j784s4-dsi/dphy-lane-tm", test_dphy_lane_tm);
    qtest_add_func("/j784s4-dsi/link", test_dsi_link);
    qtest_add_func("/j784s4-dsi/ppi-sel", test_ppi_sel);
    qtest_add_func("/j784s4-dsi/flags-irq", test_flags_irq);
    qtest_add_func("/j784s4-dsi/direct-cmd", test_direct_cmd);
    qtest_add_func("/j784s4-dsi/func-routes", test_func_routes);
    qtest_add_func("/j784s4-dsi/asf", test_asf);
    return g_test_run();
}
