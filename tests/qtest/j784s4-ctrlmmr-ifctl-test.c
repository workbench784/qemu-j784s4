/*
 * QTest: the j784s4-evm's CTRL_MMR interface controls and power/status
 * registers (TI register workbook J784S4_Registers_Public_20250808 sheet
 * 76_CTRL_MMR0; TRM SPRUJ52E 5.1.2.8, 5.1.2.10, 5.1.2.14), one test per
 * family:
 * - EQEP_STAT follows EQEPn's phase error flag (QINT_EN_FLG QPEI_FLG);
 * - MCASP1-4_CTRL route a McASP's AFSR/AFSX pin to AXR14/AXR15 of
 *   McASPn (a receive slot on serializer 15 takes the level);
 * - NONFW_CBA_ERR_STAT follows the MAIN, MCU and WKUP CBASS0 null-error
 *   loggers' held error; DBG/FW/MAIN_CBA_ERR_STAT and NONFW MAIN_INFRA_NS
 *   follow the per-segment loggers (CBASS_DEBUG0, the three firewall
 *   CBASSes, the MAIN data segments), NONFW bits 0 and 4 aggregate
 *   MAIN_CBA_ERR_STAT and DBG_CBA_ERR_STAT;
 * - SMS_WFI_STATUS, PM_PERMISSION, IO_VOLTAGE_STAT (property
 *   io-voltage-stat) read-only with the model's values; BOOT_PROGRESS a
 *   32-bit R/W word;
 * - the electrical controls (I2C HS_MCS_EN, SDIO1 DRV_STR, USB0 PHY core
 *   voltage), BOOT_PROGRESS and WKUP_GPIO_CTRL (WAKEN acts on the
 *   WKUP_GPIO clock stop, j784s4-gpio-gate-test) are not logged under
 *   -d unimp, nor CSI_RX_LOOPBACK (the CSI_RX to CSI_TX loopback mux,
 *   j784s4-csi2tx-test); the stubs (SERDESn_CTRL, SOCA/SOCB_SEL, DPHY_TXn,
 *   VUSR_CTRL, MCU_I3C0_CTRL0/1, CC_FLUSH_CTRLn, MAIN_VDOM_CTRL) store their
 *   R/W fields with TI's resets and are logged once; DEEPSLEEP_CTRL
 *   (modelled: the pads' deep sleep, j784s4-gpio-test
 *   /j784s4-gpio/pad-deep-sleep) stores them unlogged;
 * - each family's Proxy1 copy (+0x2000) is the same register.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

/* the kick locks off: every partition writable without its keys */
#define MACHINE             "-machine j784s4-evm,ctrlmmr-lock=off"
#define MAIN                0x00100000ULL
#define MCU                 0x40f00000ULL
#define WKUP                0x43000000ULL
#define PROXY1              0x2000

#define EQEP_STAT           (MAIN + 0x41a0)
#define EQEP(n)             (0x03200000ULL + 0x10000 * (n))
#define QINT_EN_FLG         0x30
#define QINT_CLR_FRC        0x34
#define QPEI                (1u << 2)       /* QPEI_EN / _CLR; flag << 16 */

#define MCASP_CTRL(n)       (MAIN + 0x4580 + 4 * (n))
#define MCASP(n)            (0x02b00000ULL + 0x10000 * (n))
#define PFUNC               0x010
#define PDIR                0x014
#define PDOUT               0x018
#define RGBLCTL             0x060
#define RMASK               0x064
#define RFMT                0x068
#define AFSRCTL             0x06c
#define RTDM                0x078
#define XGBLCTL             0x0a0
#define ACLKXCTL            0x0b0
#define AHCLKXCTL           0x0b4
#define AFSXCTL             0x0ac
#define XTDM                0x0b8
#define SRCTL(k)            (0x180 + 4 * (k))
#define RBUF(k)             (0x280 + 4 * (k))
#define AFSX                (1u << 28)
#define AFSR                (1u << 31)
#define SLOT_NS             31250   /* 24.576 MHz / 24, 32-bit slots */

#define DBG_CBA_ERR_STAT    (WKUP + 0x200)
#define FW_CBA_ERR_STAT     (WKUP + 0x204)
#define NONFW_CBA_ERR_STAT  (WKUP + 0x208)
#define MAIN_CBA_ERR_STAT   (WKUP + 0x210)
#define MAIN_ERR            0x00b00000ULL
#define MCU_ERR             0x47100000ULL
#define WKUP_ERR            0x42400000ULL
#define ERR_RAW             0x50
#define ERR_ENABLED         0x54
#define HOLE_MAIN           0x800ULL
#define HOLE_MCU            0x40108000ULL
#define HOLE_WKUP           0x42020000ULL

#define BOOT_PROGRESS       (WKUP + 0x44)
#define PM_PERMISSION       (WKUP + 0x14300)
#define SMS_WFI_STATUS      (WKUP + 0x14400)
#define IO_VOLTAGE_STAT     (WKUP + 0x180b0)
#define ACSPCIE_CTRL(n)     (MAIN + 0x18090 + 4 * (n))

/* EQEP_STAT PHASE_ERRn: QPEI_FLG of EQEPn, forced and cleared */
static void test_eqep_stat(void)
{
    QTestState *q = qtest_init(MACHINE);

    g_assert_cmphex(qtest_readl(q, EQEP_STAT), ==, 0);
    for (int n = 0; n < 3; n++) {
        qtest_writel(q, EQEP(n) + QINT_CLR_FRC, QPEI << 16);    /* FRC */
        g_assert_cmphex(qtest_readl(q, EQEP(n) + QINT_EN_FLG) &
                        (QPEI << 16), ==, QPEI << 16);
        g_assert_cmphex(qtest_readl(q, EQEP_STAT), ==, 1u << n);
        g_assert_cmphex(qtest_readl(q, EQEP_STAT + PROXY1), ==, 1u << n);
        qtest_writel(q, EQEP_STAT, 0);                          /* R */
        g_assert_cmphex(qtest_readl(q, EQEP_STAT), ==, 1u << n);
        qtest_writel(q, EQEP(n) + QINT_CLR_FRC, QPEI);          /* CLR */
        g_assert_cmphex(qtest_readl(q, EQEP_STAT), ==, 0);
    }
    /* the enable does not gate the output */
    qtest_writel(q, EQEP(1) + QINT_EN_FLG, QPEI);
    qtest_writel(q, EQEP(1) + QINT_CLR_FRC, QPEI << 16);
    g_assert_cmphex(qtest_readl(q, EQEP_STAT), ==, 2);
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, EQEP_STAT), ==, 0);
    qtest_quit(q);
}

static void mcasp_wr(QTestState *q, int n, unsigned off, uint32_t v)
{
    qtest_writel(q, MCASP(n) + off, v);
}

/* McASPn serializer 15 a receiver, 2-slot TDM, 32-bit slots, running */
static void mcasp_rx15(QTestState *q, int n)
{
    mcasp_wr(q, n, SRCTL(15), 0x2);
    mcasp_wr(q, n, ACLKXCTL, 0x20);             /* CLKXM 1, ASYNC 0 */
    mcasp_wr(q, n, AHCLKXCTL, 0x8000 | 23);
    mcasp_wr(q, n, AFSXCTL, (2 << 7) | 0x2);
    mcasp_wr(q, n, AFSRCTL, (2 << 7) | 0x2);
    mcasp_wr(q, n, XTDM, 0x3);
    mcasp_wr(q, n, RTDM, 0x3);
    mcasp_wr(q, n, RFMT, 0x80f0);
    mcasp_wr(q, n, RMASK, 0xffffffff);
    mcasp_wr(q, n, XGBLCTL, 0x300);
    mcasp_wr(q, n, RGBLCTL, 0x3);
    mcasp_wr(q, n, RGBLCTL, 0x7);               /* RSRCLR */
    mcasp_wr(q, n, RGBLCTL, 0xf);               /* RSMRST */
    mcasp_wr(q, n, XGBLCTL, 0xf00);
    mcasp_wr(q, n, XGBLCTL, 0x1f00);            /* XFRST: slots run */
}

static uint32_t mcasp_slot_rbuf15(QTestState *q, int n)
{
    qtest_clock_step(q, SLOT_NS);
    return qtest_readl(q, MCASP(n) + RBUF(15));
}

/*
 * MCASP2_CTRL AXR15 from McASP1's AFSX (SRC 3), driven high as a GPIO
 * output: serializer 15 of McASP2 receives ones; EN 0, a "0" source
 * (SRC 10) or the pin low: zeros. AXR14 the same through bits 7, 3:0.
 */
static void test_mcasp_ctrl(void)
{
    QTestState *q = qtest_init(MACHINE " -display none");

    for (int n = 1; n <= 4; n++) {
        g_assert_cmphex(qtest_readl(q, MCASP_CTRL(n)), ==, 0);
        qtest_writel(q, MCASP_CTRL(n), 0xffffffff);
        g_assert_cmphex(qtest_readl(q, MCASP_CTRL(n)), ==, 0x008f008f);
        g_assert_cmphex(qtest_readl(q, MCASP_CTRL(n) + PROXY1), ==,
                        0x008f008f);
        qtest_writel(q, MCASP_CTRL(n), 0);
    }
    mcasp_wr(q, 1, PFUNC, AFSX | AFSR);
    mcasp_wr(q, 1, PDIR, AFSX | AFSR);
    mcasp_wr(q, 1, PDOUT, AFSX);                /* AFSX high, AFSR low */
    mcasp_rx15(q, 2);
    g_assert_cmphex(mcasp_slot_rbuf15(q, 2), ==, 0);
    qtest_writel(q, MCASP_CTRL(2), 0x00830000);     /* EN, McASP1_AFSX */
    g_assert_cmphex(mcasp_slot_rbuf15(q, 2), ==, 0xffffffff);
    qtest_writel(q, MCASP_CTRL(2) + PROXY1, 0x00820000);   /* AFSR: low */
    g_assert_cmphex(mcasp_slot_rbuf15(q, 2), ==, 0);
    qtest_writel(q, MCASP_CTRL(2), 0x00830000);
    g_assert_cmphex(mcasp_slot_rbuf15(q, 2), ==, 0xffffffff);
    mcasp_wr(q, 1, PDOUT, 0);                   /* the pin falls */
    g_assert_cmphex(mcasp_slot_rbuf15(q, 2), ==, 0);
    mcasp_wr(q, 1, PDOUT, AFSX);
    g_assert_cmphex(mcasp_slot_rbuf15(q, 2), ==, 0xffffffff);
    qtest_writel(q, MCASP_CTRL(2), 0x00030000);     /* EN 0: input 0 */
    g_assert_cmphex(mcasp_slot_rbuf15(q, 2), ==, 0);
    qtest_writel(q, MCASP_CTRL(2), 0x008a0000);     /* SRC 10: "0" */
    g_assert_cmphex(mcasp_slot_rbuf15(q, 2), ==, 0);
    /* AXR15's bits do not reach AXR14 */
    qtest_writel(q, MCASP_CTRL(2), 0x00000083);
    g_assert_cmphex(mcasp_slot_rbuf15(q, 2), ==, 0);
    qtest_quit(q);
}

/* NONFW_CBA_ERR_STAT bits 0, 2, 3: the CBASS0 null-error loggers */
static void test_cba_err_stat(void)
{
    QTestState *q = qtest_init(MACHINE);
    static const struct {
        uint64_t hole, err;
        uint32_t bit;
    } c[] = {
        { HOLE_MAIN, MAIN_ERR, 1u << 0 },
        { HOLE_MCU, MCU_ERR, 1u << 2 },
        { HOLE_WKUP, WKUP_ERR, 1u << 3 },
    };

    g_assert_cmphex(qtest_readl(q, NONFW_CBA_ERR_STAT), ==, 0);
    for (size_t i = 0; i < ARRAY_SIZE(c); i++) {
        qtest_writel(q, c[i].hole, 0x12345678);
        g_assert_cmphex(qtest_readl(q, NONFW_CBA_ERR_STAT), ==, c[i].bit);
        g_assert_cmphex(qtest_readl(q, NONFW_CBA_ERR_STAT + PROXY1), ==,
                        c[i].bit);
        qtest_writel(q, NONFW_CBA_ERR_STAT, 0);                 /* R */
        g_assert_cmphex(qtest_readl(q, NONFW_CBA_ERR_STAT), ==, c[i].bit);
        g_assert_cmphex(qtest_readl(q, MAIN_CBA_ERR_STAT), ==, 0);
        qtest_writel(q, c[i].err + ERR_ENABLED, 1);    /* cleared by SW */
        g_assert_cmphex(qtest_readl(q, NONFW_CBA_ERR_STAT), ==, 0);
    }
    qtest_writel(q, HOLE_MAIN, 0);
    g_assert_cmphex(qtest_readl(q, NONFW_CBA_ERR_STAT), ==, 1);
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, NONFW_CBA_ERR_STAT), ==, 0);
    /* the other three: read-only, 0 */
    qtest_writel(q, DBG_CBA_ERR_STAT, 0xffffffff);
    qtest_writel(q, FW_CBA_ERR_STAT, 0xffffffff);
    qtest_writel(q, MAIN_CBA_ERR_STAT, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, DBG_CBA_ERR_STAT), ==, 0);
    g_assert_cmphex(qtest_readl(q, FW_CBA_ERR_STAT), ==, 0);
    g_assert_cmphex(qtest_readl(q, MAIN_CBA_ERR_STAT), ==, 0);
    qtest_quit(q);
}

/*
 * The per-segment loggers: RAW_STAT set by software (W1TS) holds an error
 * as a capture does; each sets its one bit and the aggregates, clears with
 * the logger (ENABLED_STAT W1TC) and with a reset.
 */
static void test_cba_err_segments(void)
{
    QTestState *q = qtest_init(MACHINE);
    static const struct {
        uint64_t err, stat;
        uint32_t bit, nonfw;
    } c[] = {
        { 0x02a80000ULL, DBG_CBA_ERR_STAT, 1u << 1, 1u << 4 },  /* DEBUG0 */
        { 0x00b08000ULL, FW_CBA_ERR_STAT, 1u << 2, 0 },         /* FW0 */
        { 0x47108000ULL, FW_CBA_ERR_STAT, 1u << 1, 0 },     /* MCU FW0 */
        { 0x42404000ULL, FW_CBA_ERR_STAT, 1u << 0, 0 },     /* WKUP FW */
        { 0x00b04000ULL, NONFW_CBA_ERR_STAT, 1u << 5, 1u << 5 }, /* INFRA NS */
        { 0x02a85000ULL, MAIN_CBA_ERR_STAT, 1u << 0, 1 },   /* AC_NONSAFE0 */
        { 0x02a84000ULL, MAIN_CBA_ERR_STAT, 1u << 1, 1 },   /* AC_CFG0 */
        { 0x02a8c000ULL, MAIN_CBA_ERR_STAT, 1u << 2, 1 },   /* RC0 */
        { 0x02a8d000ULL, MAIN_CBA_ERR_STAT, 1u << 3, 1 },   /* RC_CFG0 */
        { 0x02a97000ULL, MAIN_CBA_ERR_STAT, 1u << 4, 1 },   /* AC_CFG_NS */
        { 0x02a89000ULL, MAIN_CBA_ERR_STAT, 1u << 5, 1 },   /* HC_CFG0 */
        { 0x02a83000ULL, MAIN_CBA_ERR_STAT, 1u << 6, 1 },   /* HC2_0 */
        { 0x02a86000ULL, MAIN_CBA_ERR_STAT, 1u << 7, 1 },   /* DATADEBUG0 */
        { 0x02a88000ULL, MAIN_CBA_ERR_STAT, 1u << 9, 1 },   /* CSI0 */
        { 0x02a8f000ULL, MAIN_CBA_ERR_STAT, 1u << 10, 1 },  /* IPPHY0 */
        { 0x02a94000ULL, MAIN_CBA_ERR_STAT, 1u << 13, 1 },  /* IPPHY_SAFE0 */
        { 0x02a90000ULL, MAIN_CBA_ERR_STAT, 1u << 16, 1 },  /* PULSAR0_MEM */
        { 0x02a91000ULL, MAIN_CBA_ERR_STAT, 1u << 17, 1 },  /* PULSAR0_SLV */
        { 0x02a92000ULL, MAIN_CBA_ERR_STAT, 1u << 18, 1 },  /* PULSAR1_MEM */
    };
    /* no bit: PULSAR1_PERIPH_SWITCH, AC_MERGER, MCU_CBASS_DEBUG0 */
    static const uint64_t none[] = {
        0x02a95000ULL, 0x02a98000ULL, 0x47104000ULL,
    };
    static const uint64_t reg[] = {
        DBG_CBA_ERR_STAT, FW_CBA_ERR_STAT, NONFW_CBA_ERR_STAT,
        MAIN_CBA_ERR_STAT,
    };

    for (size_t i = 0; i < ARRAY_SIZE(c); i++) {
        qtest_writel(q, c[i].err + ERR_RAW, 1);
        g_assert_cmphex(qtest_readl(q, c[i].stat), ==,
                        c[i].stat == NONFW_CBA_ERR_STAT ? c[i].nonfw
                                                        : c[i].bit);
        g_assert_cmphex(qtest_readl(q, c[i].stat + PROXY1), ==,
                        qtest_readl(q, c[i].stat));
        if (c[i].stat != NONFW_CBA_ERR_STAT) {
            g_assert_cmphex(qtest_readl(q, NONFW_CBA_ERR_STAT), ==,
                            c[i].nonfw);
        }
        qtest_writel(q, c[i].stat, 0);                          /* R */
        g_assert_cmphex(qtest_readl(q, c[i].stat), !=, 0);
        qtest_writel(q, c[i].err + ERR_ENABLED, 1);    /* cleared by SW */
        for (size_t r = 0; r < ARRAY_SIZE(reg); r++) {
            g_assert_cmphex(qtest_readl(q, reg[r]), ==, 0);
        }
    }
    for (size_t i = 0; i < ARRAY_SIZE(none); i++) {
        qtest_writel(q, none[i] + ERR_RAW, 1);
        for (size_t r = 0; r < ARRAY_SIZE(reg); r++) {
            g_assert_cmphex(qtest_readl(q, reg[r]), ==, 0);
        }
        qtest_writel(q, none[i] + ERR_ENABLED, 1);
    }
    /* two segments: the aggregate holds until both clear */
    qtest_writel(q, 0x02a90000ULL + ERR_RAW, 1);
    qtest_writel(q, 0x02a83000ULL + ERR_RAW, 1);
    g_assert_cmphex(qtest_readl(q, MAIN_CBA_ERR_STAT), ==, 0x00010040);
    qtest_writel(q, 0x02a90000ULL + ERR_ENABLED, 1);
    g_assert_cmphex(qtest_readl(q, MAIN_CBA_ERR_STAT), ==, 0x00000040);
    g_assert_cmphex(qtest_readl(q, NONFW_CBA_ERR_STAT), ==, 1);
    /* with the MAIN catch-all: bit 0 stays while either holds */
    qtest_writel(q, HOLE_MAIN, 0);
    qtest_writel(q, 0x02a83000ULL + ERR_ENABLED, 1);
    g_assert_cmphex(qtest_readl(q, MAIN_CBA_ERR_STAT), ==, 0);
    g_assert_cmphex(qtest_readl(q, NONFW_CBA_ERR_STAT), ==, 1);
    qtest_writel(q, MAIN_ERR + ERR_ENABLED, 1);
    g_assert_cmphex(qtest_readl(q, NONFW_CBA_ERR_STAT), ==, 0);
    /* a reset clears the loggers and the bits */
    qtest_writel(q, 0x02a80000ULL + ERR_RAW, 1);
    qtest_writel(q, 0x00b08000ULL + ERR_RAW, 1);
    qtest_writel(q, 0x02a92000ULL + ERR_RAW, 1);
    g_assert_cmphex(qtest_readl(q, NONFW_CBA_ERR_STAT), ==, 0x11);
    qtest_system_reset(q);
    for (size_t r = 0; r < ARRAY_SIZE(reg); r++) {
        g_assert_cmphex(qtest_readl(q, reg[r]), ==, 0);
    }
    qtest_quit(q);
}

/* SMS_WFI_STATUS, PM_PERMISSION, IO_VOLTAGE_STAT, BOOT_PROGRESS */
static void test_power_status(void)
{
    QTestState *q = qtest_init(MACHINE);

    g_assert_cmphex(qtest_readl(q, SMS_WFI_STATUS), ==, 1);    /* TIFS */
    qtest_writel(q, SMS_WFI_STATUS, 0);
    g_assert_cmphex(qtest_readl(q, SMS_WFI_STATUS), ==, 1);
    g_assert_cmphex(qtest_readl(q, SMS_WFI_STATUS + PROXY1), ==, 1);
    g_assert_cmphex(qtest_readl(q, PM_PERMISSION), ==, 0);
    qtest_writel(q, PM_PERMISSION, 1);
    g_assert_cmphex(qtest_readl(q, PM_PERMISSION), ==, 0);
    g_assert_cmphex(qtest_readl(q, IO_VOLTAGE_STAT), ==, 0x206);
    qtest_writel(q, IO_VOLTAGE_STAT, 0);
    g_assert_cmphex(qtest_readl(q, IO_VOLTAGE_STAT + PROXY1), ==, 0x206);
    g_assert_cmphex(qtest_readl(q, BOOT_PROGRESS), ==, 0);
    qtest_writel(q, BOOT_PROGRESS, 0xa5c3f00f);
    g_assert_cmphex(qtest_readl(q, BOOT_PROGRESS), ==, 0xa5c3f00f);
    g_assert_cmphex(qtest_readl(q, BOOT_PROGRESS + PROXY1), ==, 0xa5c3f00f);
    /* ACSPCIEn_CTRL BANDGAP_OK (bit 24, R) 1, PWRDN1/0 reset 1 */
    for (int n = 0; n < 2; n++) {
        g_assert_cmphex(qtest_readl(q, ACSPCIE_CTRL(n)), ==, 0x01000003);
        qtest_writel(q, ACSPCIE_CTRL(n), 0);
        g_assert_cmphex(qtest_readl(q, ACSPCIE_CTRL(n)), ==, 0x01000000);
    }
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, BOOT_PROGRESS), ==, 0);
    g_assert_cmphex(qtest_readl(q, ACSPCIE_CTRL(1)), ==, 0x01000003);
    qtest_quit(q);

    q = qtest_init(MACHINE " "
                   "-global ti-j784s4.io-voltage-stat=0xffffffff");
    g_assert_cmphex(qtest_readl(q, IO_VOLTAGE_STAT), ==, 0x10707);
    qtest_quit(q);
}

/* Stored controls: reset, R/W bits, Proxy1; unimp log only for stubs */
static const struct {
    uint64_t addr;
    uint32_t reset, rw;
    const char *name;
    bool logged;
} ctl[] = {
    { MAIN + 0x40e0, 0, 0x100, "SERDES0_CTRL", true },
    { MAIN + 0x40e4, 0, 0x100, "SERDES1_CTRL", true },
    { MAIN + 0x40e8, 0, 0x100, "SERDES2_CTRL", true },
    { MAIN + 0x40f0, 0, 0x100, "SERDES4_CTRL", true },
    { MAIN + 0x4160, 0, 0x3, "SOCA_SEL", true },
    { MAIN + 0x4164, 0, 0x3, "SOCB_SEL", true },
    { MAIN + 0x4300, 0, 0x3, "DPHY_TX0_CTRL", true },
    { MAIN + 0x4304, 0, 0x3, "DPHY_TX1_CTRL", true },
    { MAIN + 0x43f0, 0x8, 0xf, "CSI_RX_LOOPBACK", false },
    { MAIN + 0x4520, 0x101, 0x0f010101, "VUSR_CTRL", true },
    { MAIN + 0x46c0, 0, 0xff, "CC_FLUSH_CTRL0", true },
    { MAIN + 0x46fc, 0, 0xff, "CC_FLUSH_CTRL15", true },
    { MCU + 0x4070, 0x01020000, 0x7fff010f, "MCU_I3C0_CTRL0", true },
    { MCU + 0x4074, 0, 0xff03ffff, "MCU_I3C0_CTRL1", true },
    { WKUP + 0x18070, 0, 0x1, "MAIN_VDOM_CTRL", true },
    { WKUP + 0x18160, 0, 0x101, "DEEPSLEEP_CTRL", false },
    { WKUP + 0x4020, 0, 0x1, "WKUP_GPIO_CTRL", false },
    { MAIN + 0x42e0, 0, 0x1, "I2C0_CTRL", false },
    { MCU + 0x4080, 0, 0x1, "MCU_I2C0_CTRL", false },
    { MCU + 0x4084, 0, 0x1, "MCU_I2C1_CTRL", false },
    { WKUP + 0x4030, 0, 0x1, "WKUP_I2C0_CTRL", false },
    { MAIN + 0x4008, 0x80000000, 0x80000000, "USB0_PHY_CTRL", false },
};

static void test_stored_controls(void)
{
    g_autofree char *log = NULL;
    g_autofree char *txt = NULL;
    int fd = g_file_open_tmp("ctrlmmr-ifctl-XXXXXX.log", &log, NULL);
    QTestState *q;

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    q = qtest_initf(MACHINE " -d unimp -D %s", log);
    for (size_t i = 0; i < ARRAY_SIZE(ctl); i++) {
        g_assert_cmphex(qtest_readl(q, ctl[i].addr), ==, ctl[i].reset);
        qtest_writel(q, ctl[i].addr, 0xffffffff);
        g_assert_cmphex(qtest_readl(q, ctl[i].addr), ==,
                        ctl[i].reset | ctl[i].rw);
        qtest_writel(q, ctl[i].addr + PROXY1, 0);
        g_assert_cmphex(qtest_readl(q, ctl[i].addr), ==,
                        ctl[i].reset & ~ctl[i].rw);
    }
    /* CC_FLUSH: the flush key 95h reads back */
    qtest_writel(q, MAIN + 0x46d0, 0x95);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x46d0), ==, 0x95);
    /* SDIO1_CTRL DRV_STR 4:0 R/W (fused reset) */
    qtest_writel(q, MAIN + 0x41b4, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, MAIN + 0x41b4), ==, 0x1f);
    /* the modelled ones of test_power_status: not logged either */
    qtest_writel(q, BOOT_PROGRESS, 1);
    qtest_readl(q, IO_VOLTAGE_STAT);
    qtest_readl(q, EQEP_STAT);
    qtest_writel(q, MCASP_CTRL(1), 0);
    qtest_quit(q);

    g_assert_true(g_file_get_contents(log, &txt, NULL, NULL));
    for (size_t i = 0; i < ARRAY_SIZE(ctl); i++) {
        g_autofree char *s = g_strdup_printf("(%s): register stored",
                                             ctl[i].name);

        if (ctl[i].logged) {
            g_assert_nonnull(strstr(txt, s));
        } else {
            g_assert_null(strstr(txt, s));
        }
    }
    g_assert_null(strstr(txt, "(SDIO1_CTRL): register stored"));
    g_assert_null(strstr(txt, "(BOOT_PROGRESS): register stored"));
    g_assert_null(strstr(txt, "(IO_VOLTAGE_STAT): register stored"));
    g_assert_null(strstr(txt, "(EQEP_STAT): register stored"));
    g_assert_null(strstr(txt, "(MCASP1_CTRL): register stored"));
    unlink(log);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-ctrlmmr-ifctl/eqep-stat", test_eqep_stat);
    qtest_add_func("/j784s4-ctrlmmr-ifctl/mcasp-ctrl", test_mcasp_ctrl);
    qtest_add_func("/j784s4-ctrlmmr-ifctl/cba-err-stat", test_cba_err_stat);
    qtest_add_func("/j784s4-ctrlmmr-ifctl/cba-err-segments",
                   test_cba_err_segments);
    qtest_add_func("/j784s4-ctrlmmr-ifctl/power-status", test_power_status);
    qtest_add_func("/j784s4-ctrlmmr-ifctl/stored-controls",
                   test_stored_controls);
    return g_test_run();
}
