/*
 * QTest for the J784S4's SERDES2 (WIZ + Cadence Torrent) and the CTRL_MMR0
 * SERDES lane function selects
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS        "-machine j784s4-evm,offscope-alarm=off," \
                            "ctrlmmr-lock=off"

#define SERDES2             0x05020000ULL
#define WIZ_MOD_VER         0x400
#define WIZ_SERDES_CTRL     0x404
#define WIZ_SERDES_TOP_CTRL 0x408
#define WIZ_SERDES_RST      0x40c
#define WIZ_LANECTL(n)      (0x480 + 0x40 * (n))
#define PHY_RESET_N         (1u << 31)
#define PMA_CMN_CTRL1       0xe000
#define CMN_READY           1u

#define CTRL_MMR0           0x00100000ULL
#define SERDES_LN_CTRL(i)   \
    ((i) < 12 ? 0x4080 + 4 * (i) : 0x40c0 + 4 * ((i) - 12))

/* Resets from the register sheet, then the WIZ's 32-bit read-back. */
static void test_wiz(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmphex(qtest_readl(qts, SERDES2 + WIZ_MOD_VER), ==, 0x698a3803);
    g_assert_cmphex(qtest_readl(qts, SERDES2 + WIZ_SERDES_TOP_CTRL), ==,
                    0x08000000);
    g_assert_cmphex(qtest_readl(qts, SERDES2 + WIZ_SERDES_RST), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SERDES2 + WIZ_LANECTL(2)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SERDES2 + 0x40), ==, 0x10003);

    /* MOD_VER is read-only */
    qtest_writel(qts, SERDES2 + WIZ_MOD_VER, 0);
    g_assert_cmphex(qtest_readl(qts, SERDES2 + WIZ_MOD_VER), ==, 0x698a3803);

    qtest_writel(qts, SERDES2 + WIZ_SERDES_CTRL, 0x80000000);
    qtest_writel(qts, SERDES2 + WIZ_LANECTL(2), 0xc0000000);
    g_assert_cmphex(qtest_readl(qts, SERDES2 + WIZ_SERDES_CTRL), ==,
                    0x80000000);
    g_assert_cmphex(qtest_readl(qts, SERDES2 + WIZ_LANECTL(2)), ==,
                    0xc0000000);
    /* a 16-bit read sees each half */
    g_assert_cmphex(qtest_readw(qts, SERDES2 + WIZ_LANECTL(2) + 2), ==,
                    0xc000);

    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, SERDES2 + WIZ_SERDES_CTRL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SERDES2 + WIZ_LANECTL(2)), ==, 0);
    qtest_quit(qts);
}

/* cmn_ready follows the WIZ's PHY_RESET_N; Torrent 16-bit storage. */
static void test_torrent(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    /* sheet: the word at 0xe000 resets to 0xc0000 (CMN_CTRL2 = 0xc) */
    g_assert_cmphex(qtest_readw(qts, SERDES2 + PMA_CMN_CTRL1), ==, 0);
    g_assert_cmphex(qtest_readw(qts, SERDES2 + PMA_CMN_CTRL1 + 2), ==, 0xc);

    /* bit 0 is not writable; the others are stored */
    qtest_writew(qts, SERDES2 + PMA_CMN_CTRL1, 0x0041);
    g_assert_cmphex(qtest_readw(qts, SERDES2 + PMA_CMN_CTRL1), ==, 0x0040);

    qtest_writel(qts, SERDES2 + WIZ_SERDES_RST, PHY_RESET_N);
    /* cmn_ready and cmn_refclk_active (bit 4) */
    g_assert_cmphex(qtest_readw(qts, SERDES2 + PMA_CMN_CTRL1), ==,
                    0x0050 | CMN_READY);
    qtest_writel(qts, SERDES2 + WIZ_SERDES_RST, 0);
    g_assert_cmphex(qtest_readw(qts, SERDES2 + PMA_CMN_CTRL1) & CMN_READY,
                    ==, 0);
    qtest_writel(qts, SERDES2 + WIZ_SERDES_RST, PHY_RESET_N);

    /* common CDB, TX lane 2 (0x4000 + (2 << 10)), PCS lane: 16-bit regs */
    qtest_writew(qts, SERDES2 + 0x0094, 0x1234);
    qtest_writew(qts, SERDES2 + 0x0096, 0xabcd);
    qtest_writew(qts, SERDES2 + 0x4800 + 0x2, 0x5a5a);
    qtest_writew(qts, SERDES2 + 0xd200 + 0x14, 0x0001);
    g_assert_cmphex(qtest_readw(qts, SERDES2 + 0x0094), ==, 0x1234);
    g_assert_cmphex(qtest_readw(qts, SERDES2 + 0x0096), ==, 0xabcd);
    g_assert_cmphex(qtest_readl(qts, SERDES2 + 0x0094), ==, 0xabcd1234);
    g_assert_cmphex(qtest_readw(qts, SERDES2 + 0x4802), ==, 0x5a5a);
    g_assert_cmphex(qtest_readw(qts, SERDES2 + 0xd214), ==, 0x0001);

    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readw(qts, SERDES2 + PMA_CMN_CTRL1), ==, 0);
    g_assert_cmphex(qtest_readw(qts, SERDES2 + 0x0094), ==, 0);
    g_assert_cmphex(qtest_readw(qts, SERDES2 + 0x4802), ==, 0);
    qtest_quit(qts);
}

/*
 * Every instance (SERDES0, 1, 2, 4): sheet resets, then the init sequence
 * of TI's phy-j721e-wiz.c / phy-cadence-torrent.c (lane resets release
 * p_enable, the PHY reset PHY_RESET_N), then the bits phy_on and the DP
 * path poll: cmn_ready, PLL ready/locked, PCIe/USB lane phy_status.
 */
#define PMA_CMN_CTRL2       0xe002
#define PMA_PLL_RAW_CTRL    0xe006
#define ISO_LINK_CTRL(n)    (0xd016 + 0x200 * (n))
#define P_ENABLE            (2u << 30)
/* PLL0 ready, clk_en_ack, locked; PLL1 disabled (PHY_PLL_CFG bit 1 0) */
#define PLLS_RUNNING        0x59
#define PHY_PLL_CFG         0xc01c
#define DPTX                0x0a030a00ULL

static const struct {
    const char *path;
    uint64_t base;
} serdes_inst[] = {
    { "/ti-j7-serdes10g/init/serdes0", 0x05060000ULL },
    { "/ti-j7-serdes10g/init/serdes1", 0x05070000ULL },
    { "/ti-j7-serdes10g/init/serdes2", 0x05020000ULL },
    { "/ti-j7-serdes10g/init/serdes4", 0x05050000ULL },
};

static void test_init(const void *data)
{
    uint64_t b = serdes_inst[GPOINTER_TO_INT(data)].base;
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmphex(qtest_readl(qts, b + WIZ_MOD_VER), ==, 0x698a3803);
    g_assert_cmphex(qtest_readl(qts, b + WIZ_SERDES_TOP_CTRL), ==,
                    0x08000000);
    g_assert_cmphex(qtest_readw(qts, b + PMA_CMN_CTRL1), ==, 0);
    g_assert_cmphex(qtest_readw(qts, b + PMA_CMN_CTRL2), ==, 0xc);
    g_assert_cmphex(qtest_readw(qts, b + PMA_PLL_RAW_CTRL), ==, 0x3);
    for (int n = 0; n < 4; n++) {
        g_assert_cmphex(qtest_readw(qts, b + ISO_LINK_CTRL(n)), ==, 0x23);
    }

    /* lane resets 1 and 4 released (lanes 0 and 3), then the PHY reset */
    qtest_writel(qts, b + WIZ_LANECTL(0), P_ENABLE);
    qtest_writel(qts, b + WIZ_LANECTL(3), P_ENABLE);
    g_assert_cmphex(qtest_readw(qts, b + ISO_LINK_CTRL(0)), ==, 0x23);
    qtest_writel(qts, b + WIZ_SERDES_RST, PHY_RESET_N);
    g_assert_cmphex(qtest_readw(qts, b + PMA_CMN_CTRL1) & CMN_READY, ==,
                    CMN_READY);
    g_assert_cmphex(qtest_readw(qts, b + PMA_CMN_CTRL2), ==, PLLS_RUNNING);
    g_assert_cmphex(qtest_readw(qts, b + ISO_LINK_CTRL(0)), ==, 0x21);
    g_assert_cmphex(qtest_readw(qts, b + ISO_LINK_CTRL(1)), ==, 0x23);
    g_assert_cmphex(qtest_readw(qts, b + ISO_LINK_CTRL(3)), ==, 0x21);
    /* a 32-bit read of the word at 0xe000 sees both */
    g_assert_cmphex(qtest_readl(qts, b + PMA_CMN_CTRL1), ==,
                    (PLLS_RUNNING << 16) | 0x10 | CMN_READY);
    /* PHY_PLL_CFG bit 1: both PLLs used, PLL1 runs too */
    qtest_writew(qts, b + PHY_PLL_CFG, 0x3);
    g_assert_cmphex(qtest_readw(qts, b + PMA_CMN_CTRL2), ==, 0xf3);
    qtest_writew(qts, b + PHY_PLL_CFG, 0x1);

    /* DP rate change: PLL0 off shows disabled, on again shows ready */
    qtest_writew(qts, b + PMA_PLL_RAW_CTRL, 0x2);
    g_assert_cmphex(qtest_readw(qts, b + PMA_CMN_CTRL2), ==, 0xc);
    qtest_writew(qts, b + PMA_PLL_RAW_CTRL, 0x3);
    g_assert_cmphex(qtest_readw(qts, b + PMA_CMN_CTRL2), ==, PLLS_RUNNING);
    /* status bits are read-only */
    qtest_writew(qts, b + PMA_CMN_CTRL2, 0);
    g_assert_cmphex(qtest_readw(qts, b + PMA_CMN_CTRL2), ==, PLLS_RUNNING);

    /* PHY reset again: everything falls back */
    qtest_writel(qts, b + WIZ_SERDES_RST, 0);
    g_assert_cmphex(qtest_readw(qts, b + PMA_CMN_CTRL1), ==, 0);
    g_assert_cmphex(qtest_readw(qts, b + PMA_CMN_CTRL2), ==, 0xc);
    g_assert_cmphex(qtest_readw(qts, b + ISO_LINK_CTRL(0)), ==, 0x23);

    if (b == 0x05050000ULL) {
        /* SERDES4's DPTX PHY registers: sheet reset, acks follow requests */
        g_assert_cmphex(qtest_readl(qts, DPTX + 0x00), ==, 0x0d0e0331);
        qtest_writel(qts, DPTX + 0x24, 0xf);
        qtest_writel(qts, DPTX + 0x2c, 0x08080808);
        g_assert_cmphex(qtest_readl(qts, DPTX + 0x28), ==, 0);
        g_assert_cmphex(qtest_readl(qts, DPTX + 0x34), ==, 0);
        qtest_writel(qts, b + WIZ_SERDES_RST, PHY_RESET_N);
        g_assert_cmphex(qtest_readl(qts, DPTX + 0x34), ==, 1);
        g_assert_cmphex(qtest_readl(qts, DPTX + 0x28), ==, 0xf);
        g_assert_cmphex(qtest_readl(qts, DPTX + 0x30), ==, 0x08080808);
        qtest_writel(qts, DPTX + 0x2c, 0);
        g_assert_cmphex(qtest_readl(qts, DPTX + 0x30), ==, 0);
    }

    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readw(qts, b + PMA_CMN_CTRL2), ==, 0xc);
    g_assert_cmphex(qtest_readl(qts, b + WIZ_LANECTL(0)), ==, 0);
    qtest_quit(qts);
}

/* CTRL_MMR0 SERDESn_LNm_CTRL: 2-bit read/write, reset 0. */
static void test_lane_mux(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int i = 0; i < 16; i++) {
        uint64_t a = CTRL_MMR0 + SERDES_LN_CTRL(i);

        g_assert_cmphex(qtest_readl(qts, a), ==, 0);
        qtest_writel(qts, a, 0xfffffff0 | (i & 3));
        g_assert_cmphex(qtest_readl(qts, a), ==, i & 3);
    }
    /* the gap 0x40b0-0x40bc is no lane register */
    qtest_writel(qts, CTRL_MMR0 + 0x40b0, 3);
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + 0x40b0), ==, 0);

    qtest_system_reset(qts);
    for (int i = 0; i < 16; i++) {
        g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + SERDES_LN_CTRL(i)), ==,
                        0);
    }
    qtest_quit(qts);
}

/*
 * Sheet 251 (WIZ16B8M4CT3) per register: the "_j" lane rows reset in all
 * four lanes (TX lane stride 0x400: TX_TXCC_CTRL 0x4080 0x2a84; RX lane
 * 0x400: RX_PSC_A0 0x8000 0x091d); read-only words keep their reset
 * (MOD_VER); R/W bits only are written (CMN_CTRL1 0xe000: bit 6 only);
 * the WIZ PHY_PWR_TIMEOUT interrupt: raw W1TS, status = raw & enable W1TC,
 * enable set/clear (the line to ESM0 input 156 is not checked here).
 */
static void test_sheet(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off,"
                                 "ctrlmmr-lock=off");
    uint64_t b = 0x05060000ULL;

    for (int n = 0; n < 4; n++) {
        g_assert_cmphex(qtest_readw(qts, b + 0x4080 + 0x400 * n), ==, 0x2a84);
        g_assert_cmphex(qtest_readw(qts, b + 0x8000 + 0x400 * n), ==, 0x091d);
    }
    qtest_writel(qts, b + 0x400, 0);
    g_assert_cmphex(qtest_readl(qts, b + 0x400), ==, 0x698a3803);
    qtest_writew(qts, b + 0xe000, 0xffff);
    g_assert_cmphex(qtest_readw(qts, b + 0xe000), ==, 0x0040);
    /* WIZ interrupt */
    qtest_writel(qts, b + 0x440, 0x5);
    g_assert_cmphex(qtest_readl(qts, b + 0x440), ==, 0x5);
    g_assert_cmphex(qtest_readl(qts, b + 0x444), ==, 0);
    qtest_writel(qts, b + 0x448, 0x4);
    g_assert_cmphex(qtest_readl(qts, b + 0x44c), ==, 0x4);
    g_assert_cmphex(qtest_readl(qts, b + 0x444), ==, 0x4);
    qtest_writel(qts, b + 0x444, 0x4);
    g_assert_cmphex(qtest_readl(qts, b + 0x440), ==, 0x1);
    g_assert_cmphex(qtest_readl(qts, b + 0x444), ==, 0);
    qtest_writel(qts, b + 0x44c, 0xf);
    g_assert_cmphex(qtest_readl(qts, b + 0x448), ==, 0);
    qtest_quit(qts);
}

/*
 * The implementer's tests of the behaviour from sheet 251's field texts:
 * POR_EN, isolation, PLL_CFG, LANESTS, PHY_INTERRUPT_STS, refclk detect,
 * power island overrides, loopback, lane PMA status.
 */
#define S1                  0x05070000ULL
#define PCS_INT_STS(n)      (0xd024 + 0x200 * (n))
#define PMA_XCVR_CTRL(n)    (0xf000 + 0x200 * (n))
#define PMA_ISO_XCVR(n)     (0xf006 + 0x200 * (n))
#define PMA_ISO_PWRST(n)    (0xf016 + 0x200 * (n))
#define PMA_PSM_HI(n)       (0xf022 + 0x200 * (n))
#define ISOLATION_CTRL      0xe01e

static void test_behaviour(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    /* POR_EN: Torrent registers back to reset, accesses ignored */
    qtest_writew(qts, S1 + 0x0094, 0x1234);
    qtest_writel(qts, S1 + WIZ_SERDES_CTRL, 0x80000000);
    g_assert_cmphex(qtest_readw(qts, S1 + 0x0094), ==, 0);
    qtest_writew(qts, S1 + 0x0094, 0x5678);
    qtest_writel(qts, S1 + WIZ_SERDES_RST, PHY_RESET_N);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_CMN_CTRL1), ==, 0);
    qtest_writel(qts, S1 + WIZ_SERDES_CTRL, 0);
    g_assert_cmphex(qtest_readw(qts, S1 + 0x0094), ==, 0);
    g_assert_cmphex(qtest_readw(qts, S1 + 0x40 + 2), ==, 0x1);  /* reset */
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_CMN_CTRL1), ==, 0x11);

    /* LANESTS: IP_SEL from CTRL_MMR0 SERDES1_LNm_CTRL, base lane */
    qtest_writel(qts, CTRL_MMR0 + 0x4090, 1);   /* lane 0: PCIe0 lane 0 */
    qtest_writel(qts, CTRL_MMR0 + 0x4094, 1);   /* lane 1: PCIe0 lane 1 */
    qtest_writel(qts, S1 + WIZ_LANECTL(0), 0x80000000);
    qtest_writel(qts, S1 + WIZ_LANECTL(1), 0x40000000);
    g_assert_cmphex(qtest_readl(qts, S1 + 0x48c), ==, 0x12);
    g_assert_cmphex(qtest_readl(qts, S1 + 0x4cc), ==, 0x10);
    qtest_writel(qts, CTRL_MMR0 + 0x4094, 0);   /* lane 1: Q/SGMII lane 4 */
    g_assert_cmphex(qtest_readl(qts, S1 + 0x4cc), ==, 0x02);
    g_assert_cmphex(qtest_readl(qts, S1 + 0x50c), ==, 0);
    g_assert_cmphex(qtest_readl(qts, S1 + 0x488), ==, 0);  /* no align */

    /* lane PMA status: psm_ready and pll_clk_en_ack follow the lane */
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_PSM_HI(0)), ==, 0x1000);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_PSM_HI(2)), ==, 0);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_XCVR(0)), ==, 0x8000);
    /* near-end serial loopback: CDR lock and signal detect */
    qtest_writew(qts, S1 + PMA_XCVR_CTRL(0) + 2, 0x1);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_XCVR_CTRL(0)), ==, 0x10);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_XCVR(0)), ==, 0x8008);
    g_assert_cmphex(qtest_readw(qts, S1 + 0x8102) & 0x2000, ==, 0x2000);

    /* PHY_INTERRUPT_STS: write 1 raises WIZ raw, read clears */
    qtest_writew(qts, S1 + PCS_INT_STS(2), 0x8001);
    g_assert_cmphex(qtest_readl(qts, S1 + 0x440), ==, 0x4);
    g_assert_cmphex(qtest_readw(qts, S1 + PCS_INT_STS(2)), ==, 0x8001);
    g_assert_cmphex(qtest_readw(qts, S1 + PCS_INT_STS(2)), ==, 0x8000);

    /*
     * external refclk detect: start (write-only) gives valid, detected
     * after the delays and interval (5.58 us at the sheet resets)
     */
    g_assert_cmphex(qtest_readw(qts, S1 + 0xc028), ==, 0);
    qtest_writew(qts, S1 + 0xc028, 1);
    g_assert_cmphex(qtest_readw(qts, S1 + 0xc028), ==, 0);
    qtest_clock_step(qts, 5580);
    g_assert_cmphex(qtest_readw(qts, S1 + 0xc028), ==, 0x300);

    /* power island input override: acks follow suspend/recover */
    qtest_writew(qts, S1 + 0x0082, 0x8800);
    g_assert_cmphex(qtest_readw(qts, S1 + 0x0082) & 0x0d00, ==, 0x0c00);
    qtest_writew(qts, S1 + 0x0082, 0x8200);
    g_assert_cmphex(qtest_readw(qts, S1 + 0x0082) & 0x0d00, ==, 0x0100);

    /* PMA isolation: ISO registers drive reset, PLLs and lane acks */
    qtest_writew(qts, S1 + ISOLATION_CTRL, 0xd001);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_CMN_CTRL1) & 1, ==, 1);
    qtest_writew(qts, S1 + 0xe008, 0x0044);     /* cmn_reset_n 0, reqs */
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_CMN_CTRL1) & 0x21, ==, 0x20);
    g_assert_cmphex(qtest_readw(qts, S1 + 0xe008) & 0x80, ==, 0x80);
    qtest_writew(qts, S1 + 0xe008, 0x0001);
    qtest_writew(qts, S1 + 0xe00a, 0x0005);     /* PLL0 en, clk_en */
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_CMN_CTRL2), ==, 0x59);
    qtest_writew(qts, S1 + 0xe00a, 0x0001);     /* no clk_en: no ack */
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_CMN_CTRL2), ==, 0x48);
    qtest_writew(qts, S1 + 0xe00a, 0x0005);
    qtest_writew(qts, S1 + PMA_ISO_PWRST(0), 0x0004);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_PWRST(0)), ==, 0x0404);
    qtest_writew(qts, S1 + PMA_ISO_XCVR(0), 0x0280);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_XCVR(0)) & 0x8e00, ==,
                    0x8200);
    qtest_clock_step(qts, 100 * 1000);      /* TX_RCVDET_ST_TMR 9C4h */
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_XCVR(0)) & 0x8e00, ==,
                    0x8600);
    /* PHY macro common isolation: PHY_ISO_CMN_CTRL bit 0 is phy_reset_n */
    qtest_writew(qts, S1 + ISOLATION_CTRL, 0xc000);
    qtest_writew(qts, S1 + 0xc010, 0x0000);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_CMN_CTRL1) & 1, ==, 0);
    qtest_writew(qts, S1 + 0xc010, 0x0001);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_CMN_CTRL1) & 1, ==, 1);
    g_assert_cmphex(qtest_readw(qts, S1 + 0xc010), ==, 0x1001);
    qtest_quit(qts);
}

/*
 * The isolation data path in near-end serial loopback (sheet 251 C008h
 * PHY_PIPE_LANE_DSBL, D000h/D00Ch PCS ISO Tx, D010h/D01Ch PCS ISO Rx,
 * F01Ch PHY_PMA_ISO_DATA): resets, then data sent through the
 * isolation registers comes back on the lane's receive side.
 */
#define PIPE_LANE_DSBL      0xc008
#define PCS_ISO_TX_CTRL(n)  (0xd000 + 0x200 * (n))
#define PCS_ISO_TX_DATA(n)  (0xd00c + 0x200 * (n))
#define PCS_ISO_RX_CTRL(n)  (0xd010 + 0x200 * (n))
#define PCS_ISO_RX_DATA(n)  (0xd01c + 0x200 * (n))
#define PMA_XCVR_LPBK(n)    (0xf002 + 0x200 * (n))
#define PMA_ISO_LINK_MODE(n) (0xf014 + 0x200 * (n))
#define PMA_ISO_DATA(n)     (0xf01c + 0x200 * (n))

static void test_iso_loopback(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = S1;

    /* sheet resets, every lane */
    g_assert_cmphex(qtest_readl(qts, b + PIPE_LANE_DSBL), ==, 0x137f);
    for (int n = 0; n < 4; n++) {
        g_assert_cmphex(qtest_readl(qts, b + PCS_ISO_TX_CTRL(n)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + PCS_ISO_TX_DATA(n)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + PCS_ISO_RX_CTRL(n)), ==,
                        0x00400010);
        g_assert_cmphex(qtest_readl(qts, b + PCS_ISO_RX_DATA(n)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(n)), ==, 0);
    }
    /* RX status and data are read-only */
    qtest_writel(qts, b + PCS_ISO_RX_DATA(0), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, b + PCS_ISO_RX_DATA(0)), ==, 0);
    qtest_writew(qts, b + PCS_ISO_RX_CTRL(0), 0xffff);
    g_assert_cmphex(qtest_readw(qts, b + PCS_ISO_RX_CTRL(0)), ==, 0x0390);
    qtest_writew(qts, b + PCS_ISO_RX_CTRL(0), 0);
    /* LANE_DSBL: bits 7:0 R/W */
    qtest_writew(qts, b + PIPE_LANE_DSBL + 2, 0xffff);
    g_assert_cmphex(qtest_readw(qts, b + PIPE_LANE_DSBL + 2), ==, 0x00ff);
    qtest_writew(qts, b + PIPE_LANE_DSBL + 2, 0);

    /* PHY out of reset, lane 0 runs, serial loopback, no isolation */
    qtest_writel(qts, b + WIZ_SERDES_RST, PHY_RESET_N);
    qtest_writel(qts, b + WIZ_LANECTL(0), 0x80000000);
    qtest_writel(qts, b + PCS_ISO_TX_DATA(0), 0x12345678);
    qtest_writew(qts, b + PCS_ISO_TX_CTRL(0), 0x5000);
    g_assert_cmphex(qtest_readw(qts, b + PCS_ISO_RX_CTRL(0)), ==, 0x0010);
    qtest_writew(qts, b + PMA_XCVR_LPBK(0), 1);
    /* signal back, but the PIPE Tx data is the controller's: none */
    g_assert_cmphex(qtest_readw(qts, b + PCS_ISO_RX_CTRL(0)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, b + PCS_ISO_RX_DATA(0)), ==, 0);

    /*
     * PHY macro isolation of lane 0: at the reset pipe_l0_powerdown (D016h
     * bits 6:4 = 2) the transmitter is idle, nothing comes back; in P0
     * the ISO Tx data does (P0s and P2 send nothing either).
     */
    qtest_writew(qts, b + ISOLATION_CTRL, 0x8001);
    g_assert_cmphex(qtest_readw(qts, b + ISO_LINK_CTRL(0)) & 0x71, ==,
                    0x21);
    g_assert_cmphex(qtest_readl(qts, b + PCS_ISO_RX_DATA(0)), ==, 0);
    g_assert_cmphex(qtest_readw(qts, b + PCS_ISO_RX_CTRL(0)), ==, 0x0010);
    g_assert_cmphex(qtest_readw(qts, b + PMA_XCVR_CTRL(0)) & 0x10, ==, 0);
    qtest_writew(qts, b + ISO_LINK_CTRL(0), 0x0011);
    g_assert_cmphex(qtest_readl(qts, b + PCS_ISO_RX_DATA(0)), ==, 0);
    qtest_writew(qts, b + ISO_LINK_CTRL(0), 0x0031);
    g_assert_cmphex(qtest_readl(qts, b + PCS_ISO_RX_DATA(0)), ==, 0);
    qtest_writew(qts, b + ISO_LINK_CTRL(0), 0x0001);
    g_assert_cmphex(qtest_readl(qts, b + PCS_ISO_RX_DATA(0)), ==, 0x12345678);
    g_assert_cmphex(qtest_readw(qts, b + PCS_ISO_RX_CTRL(0)), ==, 0x5028);
    qtest_writew(qts, b + PCS_ISO_TX_DATA(0) + 2, 0xcafe);
    g_assert_cmphex(qtest_readw(qts, b + PCS_ISO_RX_DATA(0) + 2), ==, 0xcafe);
    g_assert_cmphex(qtest_readw(qts, b + PCS_ISO_RX_DATA(0)), ==, 0x5678);
    /* lane 1 is not isolated and doesn't run: nothing */
    qtest_writel(qts, b + PCS_ISO_TX_DATA(1), 0x11111111);
    qtest_writew(qts, b + PMA_XCVR_LPBK(1), 1);
    g_assert_cmphex(qtest_readl(qts, b + PCS_ISO_RX_DATA(1)), ==, 0);
    g_assert_cmphex(qtest_readw(qts, b + PCS_ISO_RX_CTRL(1)), ==, 0x0010);

    /* pipe_tx_elec_idle: nothing sent, the loopback loses its signal */
    qtest_writew(qts, b + PCS_ISO_TX_CTRL(0), 0x5010);
    g_assert_cmphex(qtest_readl(qts, b + PCS_ISO_RX_DATA(0)), ==, 0);
    g_assert_cmphex(qtest_readw(qts, b + PCS_ISO_RX_CTRL(0)), ==, 0x0010);
    g_assert_cmphex(qtest_readw(qts, b + PMA_XCVR_CTRL(0)) & 0x10, ==, 0);
    g_assert_cmphex(qtest_readw(qts, b + PMA_ISO_XCVR(0)) & 0x8, ==, 0);
    qtest_writew(qts, b + PCS_ISO_TX_CTRL(0), 0x5000);
    g_assert_cmphex(qtest_readw(qts, b + PMA_XCVR_CTRL(0)) & 0x10, ==, 0x10);

    /* PIPE lane disable: electrical idle, no Rx data */
    qtest_writew(qts, b + PIPE_LANE_DSBL + 2, 0x1);
    g_assert_cmphex(qtest_readl(qts, b + PCS_ISO_RX_DATA(0)), ==, 0);
    g_assert_cmphex(qtest_readw(qts, b + PCS_ISO_RX_CTRL(0)), ==, 0x0010);
    g_assert_cmphex(qtest_readw(qts, b + PMA_XCVR_CTRL(0)) & 0x10, ==, 0);
    g_assert_cmphex(qtest_readw(qts, b + 0x8102) & 0x2000, ==, 0);
    qtest_writew(qts, b + PIPE_LANE_DSBL + 2, 0x2);     /* other lane */
    g_assert_cmphex(qtest_readl(qts, b + PCS_ISO_RX_DATA(0)), ==, 0xcafe5678);
    qtest_writew(qts, b + PIPE_LANE_DSBL + 2, 0);

    /* phy_l0_reset_n (ISO_LINK_CTRL bit 0) low: no Rx data */
    qtest_writew(qts, b + ISO_LINK_CTRL(0), 0x0000);
    g_assert_cmphex(qtest_readl(qts, b + PCS_ISO_RX_DATA(0)), ==, 0);
    g_assert_cmphex(qtest_readw(qts, b + PCS_ISO_RX_CTRL(0)) & 0x20, ==, 0);
    qtest_writew(qts, b + ISO_LINK_CTRL(0), 0x0001);
    g_assert_cmphex(qtest_readl(qts, b + PCS_ISO_RX_DATA(0)), ==, 0xcafe5678);

    /* loopback off: nothing received */
    qtest_writew(qts, b + PMA_XCVR_LPBK(0), 0);
    g_assert_cmphex(qtest_readl(qts, b + PCS_ISO_RX_DATA(0)), ==, 0);
    g_assert_cmphex(qtest_readw(qts, b + PCS_ISO_RX_CTRL(0)), ==, 0x0010);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0);

    /* PMA isolation of lane 0: tx_td written, rx_rd read in loopback */
    qtest_writew(qts, b + ISOLATION_CTRL, 0x9001);
    qtest_writel(qts, b + PMA_ISO_DATA(0), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0);
    qtest_writew(qts, b + PMA_XCVR_LPBK(0), 1);
    /*
     * ... once the lane has its PLL clock (F006h bit 7, acked in bit 15)
     * and took the power state A0 (F016h request 01h, TI's Torrent driver
     * code): at the reset power state (no request) nothing comes back.
     */
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0);
    g_assert_cmphex(qtest_readw(qts, b + PMA_ISO_XCVR(0)) & 0x8008, ==, 0);
    qtest_writew(qts, b + PMA_ISO_PWRST(0), 0x0001);
    g_assert_cmphex(qtest_readw(qts, b + PMA_ISO_PWRST(0)), ==, 0x0101);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0);
    qtest_writew(qts, b + PMA_ISO_XCVR(0), 0x0080);
    g_assert_cmphex(qtest_readw(qts, b + PMA_ISO_XCVR(0)) & 0x8088, ==,
                    0x8088);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0x000fffff);
    /* A2 is not a sending state; back in A0 the request is dropped */
    qtest_writew(qts, b + PMA_ISO_PWRST(0), 0x0004);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0);
    qtest_writew(qts, b + PMA_ISO_PWRST(0), 0x0001);
    qtest_writew(qts, b + PMA_ISO_PWRST(0), 0x0000);
    g_assert_cmphex(qtest_readw(qts, b + PMA_ISO_PWRST(0)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0x000fffff);
    qtest_writel(qts, b + PMA_ISO_DATA(0), 0x000a5a5a);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0x000a5a5a);
    qtest_writew(qts, b + PMA_ISO_DATA(0), 0x1234);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0x000a1234);
    /* the PCS is bypassed: its lane disable and ISO Rx don't apply */
    qtest_writew(qts, b + PIPE_LANE_DSBL + 2, 0x1);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0x000a1234);
    g_assert_cmphex(qtest_readl(qts, b + PCS_ISO_RX_DATA(0)), ==, 0);
    qtest_writew(qts, b + PIPE_LANE_DSBL + 2, 0);
    /* tx_reset_n or rx_reset_n low: nothing received */
    qtest_writew(qts, b + PMA_ISO_LINK_MODE(0), 0x4000);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0);
    qtest_writew(qts, b + PMA_ISO_LINK_MODE(0), 0x8000);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0);
    qtest_writew(qts, b + PMA_ISO_LINK_MODE(0), 0xc000);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0x000a1234);
    /* PLL clock off: nothing sent */
    qtest_writew(qts, b + PMA_ISO_XCVR(0), 0x0000);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0);
    qtest_writew(qts, b + PMA_ISO_XCVR(0), 0x0080);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0x000a1234);
    /* out of isolation: rx_rd is the line's, no far end */
    qtest_writew(qts, b + ISOLATION_CTRL, 0);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0);
    /* back in PMA isolation the lane must take A0 again */
    qtest_writew(qts, b + ISOLATION_CTRL, 0x9001);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0);
    qtest_writew(qts, b + PMA_ISO_PWRST(0), 0x0001);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0x000a1234);

    /*
     * POR_EN (WIZ SERDES_CTRL bit 31) puts the SERDES in reset: tx_td
     * goes back to F01Ch's reset 0h, so after the POR, set up again,
     * nothing of the old data comes back.
     */
    qtest_writel(qts, b + PMA_ISO_DATA(0), 0x000a5a5a);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0x000a5a5a);
    qtest_writel(qts, b + WIZ_SERDES_CTRL, 0x80000000);
    qtest_writel(qts, b + WIZ_SERDES_CTRL, 0);
    qtest_writew(qts, b + ISOLATION_CTRL, 0x9001);
    qtest_writew(qts, b + PMA_XCVR_LPBK(0), 1);
    qtest_writew(qts, b + PMA_ISO_XCVR(0), 0x0080);
    qtest_writew(qts, b + PMA_ISO_PWRST(0), 0x0001);
    g_assert_cmphex(qtest_readw(qts, b + PMA_ISO_XCVR(0)) & 0x8008, ==,
                    0x8008);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0);
    qtest_writew(qts, b + PMA_ISO_DATA(0), 0x0042);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0x00000042);
    qtest_writew(qts, b + ISOLATION_CTRL, 0);

    /* a system reset clears the stored tx_td */
    qtest_system_reset(qts);
    qtest_writel(qts, b + WIZ_SERDES_RST, PHY_RESET_N);
    qtest_writel(qts, b + WIZ_LANECTL(0), 0x80000000);
    qtest_writew(qts, b + ISOLATION_CTRL, 0x9001);
    qtest_writew(qts, b + PMA_XCVR_LPBK(0), 1);
    qtest_writew(qts, b + PMA_ISO_XCVR(0), 0x0080);
    qtest_writew(qts, b + PMA_ISO_PWRST(0), 0x0001);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0);
    qtest_quit(qts);
}

/*
 * The PMA power state controller (sheet 251 TX_PSC_A0-A3 4200h-4206h,
 * RX_PSC_A0-A3 8000h-8006h per lane): a transmitter sends in its power
 * state only with the serializer (bit 0) and driver (bit 4) enables, the
 * receiver locks and returns data only with RX enable (bit 0) and detects
 * the signal only with signal detect enable (bit 8).
 */
#define TX_PSC(n, st)       (0x4200 + 0x400 * (n) + 2 * (st))
#define RX_PSC(n, st)       (0x8000 + 0x400 * (n) + 2 * (st))
#define RX_CDRLF_CNFG2(n)   (0x8102 + 0x400 * (n))

static bool cdr(QTestState *qts, uint64_t b)
{
    bool lock = qtest_readw(qts, b + PMA_XCVR_CTRL(0)) & 0x10;

    g_assert_cmpint(lock, ==,
                    !!(qtest_readw(qts, b + RX_CDRLF_CNFG2(0)) & 0x2000));
    return lock;
}

static bool sigdet(QTestState *qts, uint64_t b)
{
    return qtest_readw(qts, b + PMA_ISO_XCVR(0)) & 0x8;
}

static void test_psc(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = S1;

    /* sheet resets in every lane; bits 15:12 (TX) / 15:13 (RX) read-only */
    for (int n = 0; n < 4; n++) {
        g_assert_cmphex(qtest_readl(qts, b + TX_PSC(n, 0)), ==, 0x04af00ff);
        g_assert_cmphex(qtest_readl(qts, b + TX_PSC(n, 2)), ==, 0x04ae04ae);
        g_assert_cmphex(qtest_readl(qts, b + RX_PSC(n, 0)), ==, 0x091d091d);
        g_assert_cmphex(qtest_readl(qts, b + RX_PSC(n, 2)), ==, 0x00000900);
    }
    qtest_writel(qts, b + TX_PSC(3, 0), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, b + TX_PSC(3, 0)), ==, 0x0fff0fff);
    qtest_writel(qts, b + RX_PSC(3, 2), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, b + RX_PSC(3, 2)), ==, 0x1fff1fff);
    qtest_writel(qts, b + TX_PSC(3, 0), 0x04af00ff);
    qtest_writel(qts, b + RX_PSC(3, 2), 0x00000900);

    /* lane 0 runs in serial loopback, out of isolation: A0 */
    qtest_writel(qts, b + WIZ_SERDES_RST, PHY_RESET_N);
    qtest_writel(qts, b + WIZ_LANECTL(0), 0x80000000);
    qtest_writew(qts, b + PMA_XCVR_LPBK(0), 1);
    g_assert_true(cdr(qts, b));
    g_assert_true(sigdet(qts, b));
    /* RX enable off: no lock, the signal is still detected */
    qtest_writew(qts, b + RX_PSC(0, 0), 0x091c);
    g_assert_false(cdr(qts, b));
    g_assert_true(sigdet(qts, b));
    g_assert_cmphex(qtest_readw(qts, b + PCS_ISO_RX_CTRL(0)) & 0x10, ==, 0);
    /* signal detect off: lock, no detect, PIPE rx_elec_idle */
    qtest_writew(qts, b + RX_PSC(0, 0), 0x081d);
    g_assert_true(cdr(qts, b));
    g_assert_false(sigdet(qts, b));
    g_assert_cmphex(qtest_readw(qts, b + PCS_ISO_RX_CTRL(0)) & 0x10, ==,
                    0x10);
    qtest_writew(qts, b + RX_PSC(0, 0), 0x091d);
    /* TX driver or serializer off: nothing on the line */
    qtest_writew(qts, b + TX_PSC(0, 0), 0x00ef);
    g_assert_false(cdr(qts, b));
    g_assert_false(sigdet(qts, b));
    qtest_writew(qts, b + TX_PSC(0, 0), 0x00fe);
    g_assert_false(cdr(qts, b));
    /* TI's Torrent A0 values (00F3h, 00FBh) send; another lane's don't care */
    qtest_writew(qts, b + TX_PSC(0, 0), 0x00f3);
    qtest_writew(qts, b + TX_PSC(1, 0), 0x0000);
    g_assert_true(cdr(qts, b));
    g_assert_true(sigdet(qts, b));
    qtest_writew(qts, b + TX_PSC(0, 0), 0x00ff);
    qtest_writew(qts, b + TX_PSC(1, 0), 0x00ff);

    /* PHY macro isolation, P0 = A0: the ISO Tx data needs RX enable */
    qtest_writew(qts, b + ISOLATION_CTRL, 0x8001);
    qtest_writew(qts, b + ISO_LINK_CTRL(0), 0x0001);
    qtest_writel(qts, b + PCS_ISO_TX_DATA(0), 0x12345678);
    g_assert_cmphex(qtest_readl(qts, b + PCS_ISO_RX_DATA(0)), ==, 0x12345678);
    qtest_writew(qts, b + RX_PSC(0, 0), 0x091c);
    g_assert_cmphex(qtest_readl(qts, b + PCS_ISO_RX_DATA(0)), ==, 0);
    g_assert_cmphex(qtest_readw(qts, b + PCS_ISO_RX_CTRL(0)) & 0x30, ==, 0);
    qtest_writew(qts, b + RX_PSC(0, 0), 0x091d);
    g_assert_cmphex(qtest_readl(qts, b + PCS_ISO_RX_DATA(0)), ==, 0x12345678);

    /* PMA isolation: the state the PMA took decides */
    qtest_writew(qts, b + ISOLATION_CTRL, 0x9001);
    qtest_writew(qts, b + PMA_ISO_XCVR(0), 0x0080);
    qtest_writel(qts, b + PMA_ISO_DATA(0), 0x000a5a5a);
    qtest_writew(qts, b + PMA_ISO_PWRST(0), 0x0004);            /* A2 */
    g_assert_cmphex(qtest_readw(qts, b + PMA_ISO_PWRST(0)), ==, 0x0404);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0);
    g_assert_false(sigdet(qts, b));
    qtest_writew(qts, b + TX_PSC(0, 2), 0x04bf);    /* A2 driver on */
    g_assert_true(sigdet(qts, b));                  /* RX_PSC_A2 900h */
    g_assert_false(cdr(qts, b));
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0);
    qtest_writew(qts, b + RX_PSC(0, 2), 0x0901);
    g_assert_true(cdr(qts, b));
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0x000a5a5a);
    qtest_writew(qts, b + PMA_ISO_PWRST(0), 0x0008);            /* A3 */
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0);
    g_assert_false(sigdet(qts, b));
    qtest_writew(qts, b + PMA_ISO_PWRST(0), 0x0002);            /* A1 */
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0);
    qtest_writew(qts, b + TX_PSC(0, 1), 0x04bf);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0x000a5a5a);
    qtest_writew(qts, b + PMA_ISO_PWRST(0), 0x0001);            /* A0 */
    qtest_writew(qts, b + PMA_ISO_PWRST(0), 0x0000);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0x000a5a5a);
    qtest_writew(qts, b + TX_PSC(0, 0), 0x00ef);
    g_assert_cmphex(qtest_readl(qts, b + PMA_ISO_DATA(0)), ==, 0);

    /* POR_EN brings the power state configuration back to its reset */
    qtest_writel(qts, b + WIZ_SERDES_CTRL, 0x80000000);
    qtest_writel(qts, b + WIZ_SERDES_CTRL, 0);
    g_assert_cmphex(qtest_readl(qts, b + TX_PSC(0, 0)), ==, 0x04af00ff);
    g_assert_cmphex(qtest_readl(qts, b + RX_PSC(0, 2)), ==, 0x00000900);
    qtest_quit(qts);
}

#define SERDES0             0x05060000ULL
#define WIZ_SERDES_TYPEC    0x410
#define WIZ_IRQ_RAW         0x440
#define WIZ_IRQ_STS         0x444
#define WIZ_IRQ_EN_SET      0x448
#define PHY_STATE_CHG_TMO   0xc014
#define PCS_ISO_LINK_CTRL(n) (0xd016 + 0x200 * (n))
#define PCS_INT_STS(n)      (0xd024 + 0x200 * (n))
#define ESM0_RAW(ev)        (0x00700400ULL + ((ev) / 32) * 0x20)

static void stall(QTestState *qts, int mask)
{
    qobject_unref(qtest_qmp(qts, "{'execute':'qom-set','arguments':{"
                            "'path':'/machine/soc/serdes0',"
                            "'property':'test-lane-stall','value':%d}}",
                            mask));
}

/*
 * The state change monitor (sheet 250 C014h, D024h, 440h): a lane whose
 * power-up hangs (the model's test input "test-lane-stall") past
 * PHY_STATE_CHG_TIMEOUT sets PHY_INTERRUPT_STS bit 0 and the lane's WIZ
 * PHY_PWR_TIMEOUT raw status, only with the monitor enabled (bit 15), and
 * the level reaches ESM0 event 156 when enabled.
 */
static void test_pwr_timeout(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    const uint64_t b = SERDES0;

    /* SERDES0 lanes 0 and 1 are PCIe1's (CTRL_MMR0 SERDES0_LN0/1_CTRL = 1) */
    qtest_writel(qts, CTRL_MMR0 + 0x5008, 0x68ef3490);
    qtest_writel(qts, CTRL_MMR0 + 0x500c, 0xd172bc5a);
    qtest_writel(qts, CTRL_MMR0 + SERDES_LN_CTRL(0), 1);
    qtest_writel(qts, CTRL_MMR0 + SERDES_LN_CTRL(1), 1);
    /* monitor off: a hanging lane 0 gives no event */
    stall(qts, 0x3);
    qtest_writel(qts, b + WIZ_LANECTL(0), 0x80000000);
    qtest_writel(qts, b + WIZ_SERDES_RST, PHY_RESET_N);
    g_assert_cmphex(qtest_readw(qts, b + ISO_LINK_CTRL(0)) & 2, ==, 2);
    qtest_clock_step(qts, 10 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, b + WIZ_IRQ_RAW), ==, 0);
    g_assert_cmphex(qtest_readw(qts, b + PCS_INT_STS(0)), ==, 0);

    /* monitor on for lane 0, timeout 0x30d4 << 4 cycles of 5 ns = 1 ms */
    g_assert_cmphex(qtest_readw(qts, b + PHY_STATE_CHG_TMO), ==, 0x30d4);
    qtest_writel(qts, b + WIZ_LANECTL(0), 0);
    qtest_writew(qts, b + PCS_INT_STS(0), 0x8000);
    qtest_writel(qts, b + WIZ_IRQ_EN_SET, 0x1);
    qtest_writel(qts, b + WIZ_LANECTL(0), 0x80000000);
    qtest_clock_step(qts, 900 * 1000);
    g_assert_cmphex(qtest_readl(qts, b + WIZ_IRQ_RAW), ==, 0);
    qtest_clock_step(qts, 200 * 1000);
    g_assert_cmphex(qtest_readl(qts, b + WIZ_IRQ_RAW), ==, 0x1);
    g_assert_cmphex(qtest_readl(qts, b + WIZ_IRQ_STS), ==, 0x1);
    g_assert_true(qtest_readl(qts, ESM0_RAW(156)) & (1u << (156 % 32)));
    /* bit 0 set, cleared by the read, the enable kept */
    g_assert_cmphex(qtest_readw(qts, b + PCS_INT_STS(0)), ==, 0x8001);
    g_assert_cmphex(qtest_readw(qts, b + PCS_INT_STS(0)), ==, 0x8000);
    /* the lane never came up */
    g_assert_cmphex(qtest_readw(qts, b + ISO_LINK_CTRL(0)) & 2, ==, 2);
    qtest_writel(qts, b + WIZ_IRQ_STS, 0x1);
    g_assert_cmphex(qtest_readl(qts, b + WIZ_IRQ_RAW), ==, 0);

    /* lane 1 of the same PCIe link is a slave lane: its monitor is off */
    qtest_writew(qts, b + PCS_INT_STS(1), 0x8000);
    qtest_writel(qts, b + WIZ_LANECTL(1), 0x80000000);
    qtest_clock_step(qts, 10 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, b + WIZ_IRQ_RAW), ==, 0);

    /* the hang ends: the lane runs, no further event */
    stall(qts, 0);
    g_assert_cmphex(qtest_readw(qts, b + ISO_LINK_CTRL(0)) & 2, ==, 0);
    qtest_clock_step(qts, 10 * 1000 * 1000);
    g_assert_cmphex(qtest_readl(qts, b + WIZ_IRQ_RAW), ==, 0);

    /* a shorter timeout: 0x10 << 4 cycles = 1280 ns */
    stall(qts, 0x1);
    qtest_writel(qts, b + WIZ_LANECTL(1), 0);
    qtest_writel(qts, b + WIZ_LANECTL(0), 0);
    qtest_writew(qts, b + PHY_STATE_CHG_TMO, 0x10);
    qtest_writel(qts, b + WIZ_LANECTL(0), 0x80000000);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, b + WIZ_IRQ_RAW), ==, 0);
    qtest_clock_step(qts, 400);
    g_assert_cmphex(qtest_readl(qts, b + WIZ_IRQ_RAW), ==, 0x1);
    qtest_quit(qts);
}

/*
 * SERDES_TYPEC (sheet 250 410h): LN23_SWAP exchanges the peripheral side
 * of lanes 2 and 3 (LANESTSn IP_SEL shows the other lane's CTRL_MMR0
 * selection; LANECTLn and the PHY's lane n registers stay together, as
 * TI's Linux expects for USB3); the swap bits are write protected while a
 * lane of the pair has P_ENABLE (bit 31), not with P_FORCE_ENABLE.
 */
static void test_lane_swap(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    const uint64_t b = SERDES0;

    qtest_writel(qts, CTRL_MMR0 + 0x5008, 0x68ef3490);
    qtest_writel(qts, CTRL_MMR0 + 0x500c, 0xd172bc5a);
    qtest_writel(qts, CTRL_MMR0 + SERDES_LN_CTRL(2), 1);    /* PCIe1 lane 2 */
    qtest_writel(qts, CTRL_MMR0 + SERDES_LN_CTRL(3), 2);    /* USB3_0 */
    qtest_writel(qts, b + WIZ_SERDES_RST, PHY_RESET_N);
    g_assert_cmphex(qtest_readl(qts, b + 0x50c) & 0x30, ==, 1 << 4);
    g_assert_cmphex(qtest_readl(qts, b + 0x54c) & 0x30, ==, 2 << 4);
    qtest_writel(qts, b + WIZ_SERDES_TYPEC, 1u << 31);
    g_assert_cmphex(qtest_readl(qts, b + 0x50c) & 0x30, ==, 2 << 4);
    g_assert_cmphex(qtest_readl(qts, b + 0x54c) & 0x30, ==, 1 << 4);
    /* TI Linux: USB3 on lane 2, P_ENABLE_FORCE: PHY lane 2 runs, master */
    qtest_writel(qts, b + WIZ_LANECTL(2), 0x40000000);
    g_assert_cmphex(qtest_readw(qts, b + PCS_ISO_LINK_CTRL(2)) & 2, ==, 0);
    g_assert_cmphex(qtest_readw(qts, b + PCS_ISO_LINK_CTRL(3)) & 2, ==, 2);
    g_assert_cmphex(qtest_readl(qts, b + 0x50c) & 0x32, ==, 2 << 4 | 2);
    /* P_FORCE_ENABLE does not protect the swap bits; P_ENABLE does */
    qtest_writel(qts, b + WIZ_SERDES_TYPEC, 0);
    g_assert_cmphex(qtest_readl(qts, b + WIZ_SERDES_TYPEC), ==, 0);
    qtest_writel(qts, b + WIZ_LANECTL(3), 0x80000000);
    qtest_writel(qts, b + WIZ_SERDES_TYPEC, 3u << 30);
    g_assert_cmphex(qtest_readl(qts, b + WIZ_SERDES_TYPEC), ==, 1u << 30);
    qtest_writel(qts, b + WIZ_LANECTL(0), 0x80000000);
    qtest_writel(qts, b + WIZ_SERDES_TYPEC, 0);
    g_assert_cmphex(qtest_readl(qts, b + WIZ_SERDES_TYPEC), ==, 1u << 30);
    qtest_writel(qts, b + WIZ_LANECTL(0), 0);
    qtest_writel(qts, b + WIZ_SERDES_TYPEC, 0);
    g_assert_cmphex(qtest_readl(qts, b + WIZ_SERDES_TYPEC), ==, 0);
    qtest_quit(qts);
}

/*
 * The CPSW9G's CPSGMII STATUS LOCK (bit 4) follows the SERDES lane on the
 * port's Q/SGMII lane, set by TI's sequence (Enet LLD board file
 * enet_board_j784s4_evm.c EnetBoard_serdesCfg() for the QSGMII card in
 * ENET-EXP-1: SERDES2 lane 2 IP2, MAC ports 1 (QSGMII main) and 3-5
 * (QSGMII_SUB); csl_serdes3.c for the register steps), which ETHFW's
 * CpswMacPort_setSgmiiInterface() checks ("SERDES PLL is not locked").
 */
#define CPSW9G              0x0c000000ULL
#define SGMII_STATUS(n)     (CPSW9G + 0x100 * (n) + 0x14)
#define SGMII_LOCK          (1u << 4)
#define ENET_CTRL(n)        (0x4044 + 4 * ((n) - 1))
#define SERDES2_LN2_CTRL    0x40a8

static void rmw(QTestState *qts, uint64_t a, uint32_t clr, uint32_t set)
{
    qtest_writel(qts, a, (qtest_readl(qts, a) & ~clr) | set);
}

static void test_cpsgmii_lock(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off,"
                                 "ctrlmmr-lock=off,"
                                 "cpsw9g-port1-mode=qsgmii,"
                                 "cpsw9g-port3-mode=qsgmii,"
                                 "cpsw9g-port4-mode=qsgmii");
    static const int locked[] = { 1, 3, 4, 5 }, unlocked[] = { 2, 6, 7, 8 };

    /* no SERDES configured: no lock (and no link) on any port */
    for (int n = 1; n <= 8; n++) {
        g_assert_cmphex(qtest_readl(qts, SGMII_STATUS(n)), ==, 0);
    }
    /* EnetBoard_setEnetControl(): port 1 QSGMII main, 3-5 QSGMII_SUB */
    qtest_writel(qts, CTRL_MMR0 + ENET_CTRL(1), 4);
    for (int n = 3; n <= 5; n++) {
        qtest_writel(qts, CTRL_MMR0 + ENET_CTRL(n), 6);
    }
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + ENET_CTRL(1)), ==, 4);
    /* CSL_serdesPorReset() */
    rmw(qts, SERDES2 + WIZ_SERDES_CTRL, 0, 1u << 31);
    rmw(qts, SERDES2 + WIZ_SERDES_CTRL, 1u << 31, 0);
    /* CSL_serdesIPSelect(): SERDES2 lane 2 IP2, Q/SGMII lane 1 */
    rmw(qts, CTRL_MMR0 + SERDES2_LN2_CTRL, 3, 1);
    /* CSL_serdesDisablePllAndLanes() */
    rmw(qts, SERDES2 + WIZ_SERDES_RST, PHY_RESET_N, 0);
    rmw(qts, SERDES2 + WIZ_LANECTL(2), 3u << 30, 0);
    /* CSL_serdesLaneEnable(): lane 2 P_ENABLE | FORCE | comma align */
    rmw(qts, SERDES2 + WIZ_LANECTL(2), 0xfu << 28, 0x7u << 28);
    g_assert_cmphex(qtest_readl(qts, SGMII_STATUS(1)) & SGMII_LOCK, ==, 0);
    /* CSL_serdesReleaseReset(), then the PLL_OK poll: E000h bit 22 */
    rmw(qts, SERDES2 + WIZ_SERDES_RST, 0, PHY_RESET_N);
    g_assert_cmphex(qtest_readl(qts, SERDES2 + PMA_CMN_CTRL1) & (1u << 22),
                    ==, 1u << 22);
    for (int i = 0; i < ARRAY_SIZE(locked); i++) {
        g_assert_cmphex(qtest_readl(qts, SGMII_STATUS(locked[i])) &
                        SGMII_LOCK, ==, SGMII_LOCK);
    }
    /* port 2: SERDES1 lane 3 (in reset); 6-8: SERDES2 lanes 1, 3 off, 2 IP2 */
    for (int i = 0; i < ARRAY_SIZE(unlocked); i++) {
        g_assert_cmphex(qtest_readl(qts, SGMII_STATUS(unlocked[i])), ==, 0);
    }

    /* the lane disabled: the main port and its sub ports lose lock */
    rmw(qts, SERDES2 + WIZ_LANECTL(2), 3u << 30, 0);
    g_assert_cmphex(qtest_readl(qts, SGMII_STATUS(1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SGMII_STATUS(3)), ==, 0);
    rmw(qts, SERDES2 + WIZ_LANECTL(2), 0, 1u << 31);
    g_assert_cmphex(qtest_readl(qts, SGMII_STATUS(3)) & SGMII_LOCK, ==,
                    SGMII_LOCK);
    /* port 1 QSGMII_SUB too: no QSGMII main left, so no lock on 1, 3-5 */
    qtest_writel(qts, CTRL_MMR0 + ENET_CTRL(1), 6);
    g_assert_cmphex(qtest_readl(qts, SGMII_STATUS(1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SGMII_STATUS(4)), ==, 0);
    qtest_writel(qts, CTRL_MMR0 + ENET_CTRL(1), 4);
    /* lane 2 back to IP1 (Q/SGMII lane 7): lane 1 has no SERDES */
    rmw(qts, CTRL_MMR0 + SERDES2_LN2_CTRL, 3, 0);
    g_assert_cmphex(qtest_readl(qts, SGMII_STATUS(1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SGMII_STATUS(7)) & SGMII_LOCK, ==,
                    SGMII_LOCK);
    rmw(qts, CTRL_MMR0 + SERDES2_LN2_CTRL, 3, 1);
    /* the PHY reset: no PLL, no lock */
    rmw(qts, SERDES2 + WIZ_SERDES_RST, PHY_RESET_N, 0);
    g_assert_cmphex(qtest_readl(qts, SGMII_STATUS(1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SGMII_STATUS(5)), ==, 0);
    qtest_quit(qts);
}

/*
 * A TDA4VP88 board with four Ethernet ports on the CPSW9G uses these SERDES
 * lanes for them: SERDES4 lane 3, SERDES1 lane 3, SERDES4
 * lane 1, SERDES1 lane 0. The J784S4 wires each lane to one CPSW9G port
 * only (TRM 12.2.5.1.4.1.4 Table 12-199, "CPSW9X Channel and SERDES
 * Mapping": channels 1-2 SERDES1/SERDES2 lanes 2-3, 3-4 SERDES1 lanes 0-1
 * with no select, 5-8 SERDES2 IP1 or SERDES4 IP2 lanes 0-3; sheet 76
 * SERDESn_LNm_CTRL texts), so those lanes lock CPSW9G ports 8, 2, 6 and 3,
 * never ports 1 and 4. CPSW9G ports 1-4 are reached by SERDES1 lanes 2, 3,
 * 0 and 1 (IP1). BOARD4_CPSW9G is that board's CPSW9G machine config.
 */
#define BOARD4_CPSW9G \
    "cpsw9g-port1-phy=rtl9010,cpsw9g-port1-phy-addr=3," \
    "cpsw9g-port1-phy-id=0x03813330,cpsw9g-port1-speed=1000," \
    "cpsw9g-port1-master=on,cpsw9g-port1-mode=sgmii," \
    "cpsw9g-port2-phy=none,cpsw9g-port2-phy-addr=none," \
    "cpsw9g-port2-mode=sgmii," \
    "cpsw9g-port3-phy=rtl9010,cpsw9g-port3-phy-addr=2," \
    "cpsw9g-port3-phy-id=0x03813330,cpsw9g-port3-speed=1000," \
    "cpsw9g-port3-master=on,cpsw9g-port3-mode=sgmii," \
    "cpsw9g-port4-phy=mvq324x,cpsw9g-port4-phy-addr=1," \
    "cpsw9g-port4-phy-id=0x01410f20,cpsw9g-port4-speed=2500," \
    "cpsw9g-port4-master=on,cpsw9g-port4-mode=2500base-x"
#define SERDES4             0x05050000ULL

/* TI's EnetBoard_serdesCfg() steps (csl_serdes3.c), lanes in 'lanes' */
static void serdes_sgmii_up(QTestState *qts, uint64_t b, int first_ln_ctrl,
                            unsigned lanes, uint32_t ip)
{
    rmw(qts, b + WIZ_SERDES_CTRL, 0, 1u << 31);
    rmw(qts, b + WIZ_SERDES_CTRL, 1u << 31, 0);
    for (int l = 0; l < 4; l++) {
        if (lanes & (1u << l)) {
            rmw(qts, CTRL_MMR0 + SERDES_LN_CTRL(first_ln_ctrl + l), 3, ip);
        }
    }
    rmw(qts, b + WIZ_SERDES_RST, PHY_RESET_N, 0);
    for (int l = 0; l < 4; l++) {
        if (lanes & (1u << l)) {
            rmw(qts, b + WIZ_LANECTL(l), 0xfu << 28, 0x7u << 28);
        }
    }
    rmw(qts, b + WIZ_SERDES_RST, 0, PHY_RESET_N);
    g_assert_cmphex(qtest_readl(qts, b + PMA_CMN_CTRL1) & (1u << 22),
                    ==, 1u << 22);
}

static void assert_locked_ports(QTestState *qts, unsigned ports)
{
    for (int n = 1; n <= 8; n++) {
        g_assert_cmphex(qtest_readl(qts, SGMII_STATUS(n)) & SGMII_LOCK, ==,
                        ports & (1u << n) ? SGMII_LOCK : 0);
    }
}

static void test_board4_lanes(void)
{
    /* CTRL_MMR0 locked at reset: the kick is the board software's step */
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off,"
                                 BOARD4_CPSW9G);

    assert_locked_ports(qts, 0);
    qtest_writel(qts, CTRL_MMR0 + 0x5008, 0x68ef3490);
    qtest_writel(qts, CTRL_MMR0 + 0x500c, 0xd172bc5a);
    /* the board's lanes: SERDES1 lanes 0, 3 IP1 (Q/SGMII 3, 2) ... */
    serdes_sgmii_up(qts, S1, 4, 1u << 0 | 1u << 3, 0);
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + SERDES_LN_CTRL(4)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + SERDES_LN_CTRL(7)), ==, 0);
    assert_locked_ports(qts, 1u << 2 | 1u << 3);
    /* ... SERDES4 lanes 1, 3 IP2 (Q/SGMII 6, 8) */
    serdes_sgmii_up(qts, SERDES4, 12, 1u << 1 | 1u << 3, 1);
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + SERDES_LN_CTRL(13)), ==, 1);
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + SERDES_LN_CTRL(15)), ==, 1);
    assert_locked_ports(qts, 1u << 2 | 1u << 3 | 1u << 6 | 1u << 8);
    /* no select gives SERDES4 lane 3 to port 1 or 4: eDP (0) drops port 8 */
    rmw(qts, CTRL_MMR0 + SERDES_LN_CTRL(15), 3, 0);
    assert_locked_ports(qts, 1u << 2 | 1u << 3 | 1u << 6);
    for (uint32_t v = 2; v <= 3; v++) {
        rmw(qts, CTRL_MMR0 + SERDES_LN_CTRL(15), 3, v);
        assert_locked_ports(qts, 1u << 2 | 1u << 3 | 1u << 6);
    }
    /* CPSW9G ports 1 and 4 come from SERDES1 lanes 2 and 1 (IP1) only */
    serdes_sgmii_up(qts, S1, 4, 0xf, 0);
    assert_locked_ports(qts, 0x1e | 1u << 6);
    qtest_quit(qts);
}

/*
 * Sheet 251's registers whose function has no effect the model can show
 * (the PLL, calibration and state machine timers, PLL dividers and charge
 * pump trims, the receiver equaliser and signal detect tuning, transmitter
 * de-emphasis and margining coefficients, lane power state words, the
 * isolation-mode values of those, the PIPE/USB timing words, the WIZ lane
 * dividers, alignment, refclk modes and DTB mux), on SERDES0/1/2/4, lane
 * rows on all four lanes: the sheet's reset, the R/W bits written, the R
 * bits keep their reset. Rows: the words docs/j784s4/blocks/pcie-usb-serdes/registers.md listed as
 * stub on 2026-12-01, values from the sheet's table
 * (hw/misc/ti-j7-serdes10g-regs.c.inc).
 * WIZ words 32-bit, Torrent registers 16-bit: offset, reset, R/W bits.
 */
typedef struct SerdesReg {
    uint32_t off, reset, rw;
} SerdesReg;

static const SerdesReg serdes_wiz_regs[] = {
    { 0x0408, 0x08000000, 0xfcb00000 },
    { 0x0484, 0x00000000, 0x007f01ff },
    { 0x0488, 0x00000000, 0x00000000 },
    { 0x04c4, 0x00000000, 0x007f01ff },
    { 0x04c8, 0x00000000, 0x00000000 },
    { 0x0504, 0x00000000, 0x007f01ff },
    { 0x0508, 0x00000000, 0x00000000 },
    { 0x0544, 0x00000000, 0x007f01ff },
    { 0x0548, 0x00000000, 0x00000000 },
    { 0x05f8, 0x00000000, 0x0000001f },
};

static const SerdesReg serdes_phy_regs[] = {
    { 0x0040, 0x0003, 0xffff }, { 0x0042, 0x0001, 0x001f },
    { 0x0044, 0x0019, 0x007f }, { 0x0046, 0x0000, 0x0000 },
    { 0x0050, 0x0001, 0xffff }, { 0x0052, 0x0004, 0x000f },
    { 0x0054, 0x0032, 0x00ff }, { 0x0056, 0x0001, 0xffff },
    { 0x0058, 0x00d1, 0x03ff }, { 0x005a, 0x0001, 0xffff },
    { 0x0060, 0x0001, 0xffff }, { 0x0062, 0x0004, 0x000f },
    { 0x0064, 0x0032, 0x00ff }, { 0x0066, 0x0001, 0xffff },
    { 0x0068, 0x00d1, 0x03ff }, { 0x006a, 0x0001, 0xffff },
    { 0x00c8, 0x007d, 0x01ff }, { 0x00ca, 0x007d, 0x01ff },
    { 0x00e8, 0x0019, 0x007f }, { 0x00ea, 0x0007, 0x007f },
    { 0x0104, 0x0004, 0x0007 }, { 0x0106, 0x0000, 0xffff },
    { 0x0108, 0x03e8, 0x3fff }, { 0x010a, 0x0010, 0x3fff },
    { 0x010c, 0x0c5f, 0x3fff }, { 0x010e, 0x0000, 0x0000 },
    { 0x0110, 0x0c5f, 0x3fff }, { 0x0112, 0x0000, 0x0000 },
    { 0x0120, 0x0000, 0x01ff }, { 0x0122, 0x0000, 0xffff },
    { 0x0124, 0x0000, 0x0007 }, { 0x0126, 0x0000, 0x01ff },
    { 0x0128, 0x4004, 0xc00f }, { 0x012a, 0x001e, 0xffff },
    { 0x0130, 0x0002, 0x0003 }, { 0x0132, 0x0000, 0x7fff },
    { 0x0134, 0x0000, 0x007f }, { 0x0136, 0x0000, 0x007f },
    { 0x0138, 0x00c8, 0x0fff }, { 0x013a, 0x0004, 0xffff },
    { 0x013c, 0x00c8, 0x0fff }, { 0x013e, 0x0003, 0x0fff },
    { 0x0140, 0x0000, 0x01ff }, { 0x0142, 0x0000, 0xffff },
    { 0x0144, 0x0000, 0x0007 }, { 0x0146, 0x0000, 0x01ff },
    { 0x0148, 0x4004, 0xc00f }, { 0x014a, 0x0010, 0xffff },
    { 0x0150, 0x0002, 0x0003 }, { 0x0152, 0x0000, 0x7fff },
    { 0x0154, 0x0000, 0x007f }, { 0x0156, 0x0000, 0x007f },
    { 0x0184, 0x0004, 0x0007 }, { 0x0186, 0x0000, 0xffff },
    { 0x0188, 0x03e8, 0x3fff }, { 0x018a, 0x0010, 0x3fff },
    { 0x018c, 0x0c5f, 0x3fff }, { 0x018e, 0x0000, 0x0000 },
    { 0x0190, 0x0c5f, 0x3fff }, { 0x0192, 0x0000, 0x0000 },
    { 0x01a0, 0x0000, 0x01ff }, { 0x01a2, 0x0000, 0xffff },
    { 0x01a4, 0x0000, 0x0007 }, { 0x01a6, 0x0000, 0x01ff },
    { 0x01a8, 0x4004, 0xc00f }, { 0x01aa, 0x0010, 0xffff },
    { 0x01b0, 0x0002, 0x0003 }, { 0x01b2, 0x0000, 0x7fff },
    { 0x01b4, 0x0000, 0x007f }, { 0x01b6, 0x0000, 0x007f },
    { 0x01b8, 0x00c8, 0x0fff }, { 0x01ba, 0x0004, 0xffff },
    { 0x01bc, 0x00c8, 0x0fff }, { 0x01be, 0x0003, 0x0fff },
    { 0x0204, 0x002d, 0xffff }, { 0x0206, 0x0000, 0x007f },
    { 0x0208, 0x001e, 0x007f }, { 0x020a, 0x0006, 0x007f },
    { 0x0214, 0x802d, 0xffff }, { 0x0216, 0x0000, 0x007f },
    { 0x0218, 0x001e, 0x007f }, { 0x021a, 0x0006, 0x007f },
    { 0x0228, 0x02ee, 0x0fff }, { 0x022a, 0x0006, 0x0fff },
    { 0x0248, 0x0006, 0x00ff }, { 0x024a, 0x0002, 0x00ff },
    { 0x024c, 0x000e, 0x00ff }, { 0x024e, 0x0000, 0x0000 },
    { 0x0250, 0x012b, 0x03ff }, { 0x0252, 0x0000, 0x0000 },
    { 0x0340, 0x1012, 0xf133 }, { 0x0342, 0x0601, 0xff03 },
    { 0x0348, 0x0028, 0xffff }, { 0x034a, 0x0808, 0xffff },
    { 0x034c, 0x0000, 0x0f0f }, { 0x034e, 0x0001, 0xffff },
    { 0x0360, 0x1012, 0xf133 }, { 0x0362, 0x0400, 0xffff },
    { 0x0368, 0x0128, 0xffff }, { 0x036a, 0x0808, 0xffff },
    { 0x036c, 0x0000, 0x0f0f }, { 0x036e, 0x0001, 0xffff },
    { 0x0380, 0x1012, 0xf133 }, { 0x0382, 0x0400, 0xff03 },
    { 0x0388, 0x0128, 0xffff }, { 0x038a, 0x0808, 0xffff },
    { 0x038c, 0x0000, 0x0f0f }, { 0x038e, 0x0001, 0xffff },
    { 0x03c0, 0x0005, 0xffff }, { 0x03c2, 0x3600, 0x77f1 },
    { 0x4080, 0x2a84, 0x3fff }, { 0x4082, 0x0000, 0xffff },
    { 0x4480, 0x2a84, 0x3fff }, { 0x4482, 0x0000, 0xffff },
    { 0x4880, 0x2a84, 0x3fff }, { 0x4882, 0x0000, 0xffff },
    { 0x4c80, 0x2a84, 0x3fff }, { 0x4c82, 0x0000, 0xffff },
    { 0x4098, 0x001c, 0x00ff }, { 0x409a, 0x0011, 0x00ff },
    { 0x4498, 0x001c, 0x00ff }, { 0x449a, 0x0011, 0x00ff },
    { 0x4898, 0x001c, 0x00ff }, { 0x489a, 0x0011, 0x00ff },
    { 0x4c98, 0x001c, 0x00ff }, { 0x4c9a, 0x0011, 0x00ff },
    { 0x40a0, 0x0000, 0x00ff }, { 0x40a2, 0x0000, 0xffff },
    { 0x44a0, 0x0000, 0x00ff }, { 0x44a2, 0x0000, 0xffff },
    { 0x48a0, 0x0000, 0x00ff }, { 0x48a2, 0x0000, 0xffff },
    { 0x4ca0, 0x0000, 0x00ff }, { 0x4ca2, 0x0000, 0xffff },
    { 0x40c8, 0x0000, 0xffff }, { 0x40ca, 0x000d, 0x00ff },
    { 0x44c8, 0x0000, 0xffff }, { 0x44ca, 0x000d, 0x00ff },
    { 0x48c8, 0x0000, 0xffff }, { 0x48ca, 0x000d, 0x00ff },
    { 0x4cc8, 0x0000, 0xffff }, { 0x4cca, 0x000d, 0x00ff },
    { 0x40cc, 0x0010, 0xffff }, { 0x40ce, 0x000d, 0x00ff },
    { 0x44cc, 0x0010, 0xffff }, { 0x44ce, 0x000d, 0x00ff },
    { 0x48cc, 0x0010, 0xffff }, { 0x48ce, 0x000d, 0x00ff },
    { 0x4ccc, 0x0010, 0xffff }, { 0x4cce, 0x000d, 0x00ff },
    { 0x40d0, 0x0010, 0x00ff }, { 0x40d2, 0x0016, 0x00ff },
    { 0x44d0, 0x0010, 0x00ff }, { 0x44d2, 0x0016, 0x00ff },
    { 0x48d0, 0x0010, 0x00ff }, { 0x48d2, 0x0016, 0x00ff },
    { 0x4cd0, 0x0010, 0x00ff }, { 0x4cd2, 0x0016, 0x00ff },
    { 0x40e0, 0x0022, 0x00ff }, { 0x40e2, 0x0016, 0x00ff },
    { 0x44e0, 0x0022, 0x00ff }, { 0x44e2, 0x0016, 0x00ff },
    { 0x48e0, 0x0022, 0x00ff }, { 0x48e2, 0x0016, 0x00ff },
    { 0x4ce0, 0x0022, 0x00ff }, { 0x4ce2, 0x0016, 0x00ff },
    { 0x40e4, 0x001b, 0x00ff }, { 0x40e6, 0x0010, 0xffff },
    { 0x44e4, 0x001b, 0x00ff }, { 0x44e6, 0x0010, 0xffff },
    { 0x48e4, 0x001b, 0x00ff }, { 0x48e6, 0x0010, 0xffff },
    { 0x4ce4, 0x001b, 0x00ff }, { 0x4ce6, 0x0010, 0xffff },
    { 0x40ec, 0x0000, 0xffff }, { 0x40ee, 0x001b, 0x00ff },
    { 0x44ec, 0x0000, 0xffff }, { 0x44ee, 0x001b, 0x00ff },
    { 0x48ec, 0x0000, 0xffff }, { 0x48ee, 0x001b, 0x00ff },
    { 0x4cec, 0x0000, 0xffff }, { 0x4cee, 0x001b, 0x00ff },
    { 0x40f0, 0x0010, 0x00ff }, { 0x40f2, 0x0000, 0xffff },
    { 0x44f0, 0x0010, 0x00ff }, { 0x44f2, 0x0000, 0xffff },
    { 0x48f0, 0x0010, 0x00ff }, { 0x48f2, 0x0000, 0xffff },
    { 0x4cf0, 0x0010, 0x00ff }, { 0x4cf2, 0x0000, 0xffff },
    { 0x4180, 0x01f4, 0x8fff }, { 0x4182, 0x0006, 0xffff },
    { 0x4580, 0x01f4, 0x8fff }, { 0x4582, 0x0006, 0xffff },
    { 0x4980, 0x01f4, 0x8fff }, { 0x4982, 0x0006, 0xffff },
    { 0x4d80, 0x01f4, 0x8fff }, { 0x4d82, 0x0006, 0xffff },
    { 0x4184, 0x0096, 0x0fff }, { 0x4186, 0x08c4, 0xffff },
    { 0x4584, 0x0096, 0x0fff }, { 0x4586, 0x08c4, 0xffff },
    { 0x4984, 0x0096, 0x0fff }, { 0x4986, 0x08c4, 0xffff },
    { 0x4d84, 0x0096, 0x0fff }, { 0x4d86, 0x08c4, 0xffff },
    { 0x418c, 0x00a3, 0x00b3 }, { 0x418e, 0x0000, 0x0000 },
    { 0x458c, 0x00a3, 0x00b3 }, { 0x458e, 0x0000, 0x0000 },
    { 0x498c, 0x00a3, 0x00b3 }, { 0x498e, 0x0000, 0x0000 },
    { 0x4d8c, 0x00a3, 0x00b3 }, { 0x4d8e, 0x0000, 0x0000 },
    { 0x41c8, 0x0024, 0xffff }, { 0x41ca, 0x0012, 0xffff },
    { 0x45c8, 0x0024, 0xffff }, { 0x45ca, 0x0012, 0xffff },
    { 0x49c8, 0x0024, 0xffff }, { 0x49ca, 0x0012, 0xffff },
    { 0x4dc8, 0x0024, 0xffff }, { 0x4dca, 0x0012, 0xffff },
    { 0x41cc, 0x0000, 0x3333 }, { 0x41ce, 0x0001, 0x7777 },
    { 0x45cc, 0x0000, 0x3333 }, { 0x45ce, 0x0001, 0x7777 },
    { 0x49cc, 0x0000, 0x3333 }, { 0x49ce, 0x0001, 0x7777 },
    { 0x4dcc, 0x0000, 0x3333 }, { 0x4dce, 0x0001, 0x7777 },
    { 0x41d0, 0x0000, 0xffff }, { 0x41d2, 0x0000, 0xe0f0 },
    { 0x45d0, 0x0000, 0xffff }, { 0x45d2, 0x0000, 0xe0f0 },
    { 0x49d0, 0x0000, 0xffff }, { 0x49d2, 0x0000, 0xe0f0 },
    { 0x4dd0, 0x0000, 0xffff }, { 0x4dd2, 0x0000, 0xe0f0 },
    { 0x41d4, 0x00ff, 0x00ff }, { 0x41d6, 0x0006, 0x000f },
    { 0x45d4, 0x00ff, 0x00ff }, { 0x45d6, 0x0006, 0x000f },
    { 0x49d4, 0x00ff, 0x00ff }, { 0x49d6, 0x0006, 0x000f },
    { 0x4dd4, 0x00ff, 0x00ff }, { 0x4dd6, 0x0006, 0x000f },
    { 0x4200, 0x00ff, 0x0fff }, { 0x4202, 0x04af, 0x0fff },
    { 0x4600, 0x00ff, 0x0fff }, { 0x4602, 0x04af, 0x0fff },
    { 0x4a00, 0x00ff, 0x0fff }, { 0x4a02, 0x04af, 0x0fff },
    { 0x4e00, 0x00ff, 0x0fff }, { 0x4e02, 0x04af, 0x0fff },
    { 0x4204, 0x04ae, 0x0fff }, { 0x4206, 0x04ae, 0x0fff },
    { 0x4604, 0x04ae, 0x0fff }, { 0x4606, 0x04ae, 0x0fff },
    { 0x4a04, 0x04ae, 0x0fff }, { 0x4a06, 0x04ae, 0x0fff },
    { 0x4e04, 0x04ae, 0x0fff }, { 0x4e06, 0x04ae, 0x0fff },
    { 0x4244, 0x0000, 0xffff }, { 0x4246, 0x09c4, 0xffff },
    { 0x4644, 0x0000, 0xffff }, { 0x4646, 0x09c4, 0xffff },
    { 0x4a44, 0x0000, 0xffff }, { 0x4a46, 0x09c4, 0xffff },
    { 0x4e44, 0x0000, 0xffff }, { 0x4e46, 0x09c4, 0xffff },
    { 0x43cc, 0x0000, 0xffff }, { 0x43ce, 0x0000, 0xffff },
    { 0x47cc, 0x0000, 0xffff }, { 0x47ce, 0x0000, 0xffff },
    { 0x4bcc, 0x0000, 0xffff }, { 0x4bce, 0x0000, 0xffff },
    { 0x4fcc, 0x0000, 0xffff }, { 0x4fce, 0x0000, 0xffff },
    { 0x8000, 0x091d, 0x1fff }, { 0x8002, 0x091d, 0x1fff },
    { 0x8400, 0x091d, 0x1fff }, { 0x8402, 0x091d, 0x1fff },
    { 0x8800, 0x091d, 0x1fff }, { 0x8802, 0x091d, 0x1fff },
    { 0x8c00, 0x091d, 0x1fff }, { 0x8c02, 0x091d, 0x1fff },
    { 0x8004, 0x0900, 0x1fff }, { 0x8006, 0x0000, 0x1fff },
    { 0x8404, 0x0900, 0x1fff }, { 0x8406, 0x0000, 0x1fff },
    { 0x8804, 0x0900, 0x1fff }, { 0x8806, 0x0000, 0x1fff },
    { 0x8c04, 0x0900, 0x1fff }, { 0x8c06, 0x0000, 0x1fff },
    { 0x800c, 0x010f, 0x1fff }, { 0x800e, 0x0000, 0xffff },
    { 0x840c, 0x010f, 0x1fff }, { 0x840e, 0x0000, 0xffff },
    { 0x880c, 0x010f, 0x1fff }, { 0x880e, 0x0000, 0xffff },
    { 0x8c0c, 0x010f, 0x1fff }, { 0x8c0e, 0x0000, 0xffff },
    { 0x8088, 0x0019, 0x01ff }, { 0x808a, 0x007d, 0x01ff },
    { 0x8488, 0x0019, 0x01ff }, { 0x848a, 0x007d, 0x01ff },
    { 0x8888, 0x0019, 0x01ff }, { 0x888a, 0x007d, 0x01ff },
    { 0x8c88, 0x0019, 0x01ff }, { 0x8c8a, 0x007d, 0x01ff },
    { 0x8098, 0x0019, 0x01ff }, { 0x809a, 0x007d, 0x01ff },
    { 0x8498, 0x0019, 0x01ff }, { 0x849a, 0x007d, 0x01ff },
    { 0x8898, 0x0019, 0x01ff }, { 0x889a, 0x007d, 0x01ff },
    { 0x8c98, 0x0019, 0x01ff }, { 0x8c9a, 0x007d, 0x01ff },
    { 0x8104, 0x0003, 0x000f }, { 0x8106, 0x0000, 0xffff },
    { 0x8504, 0x0003, 0x000f }, { 0x8506, 0x0000, 0xffff },
    { 0x8904, 0x0003, 0x000f }, { 0x8906, 0x0000, 0xffff },
    { 0x8d04, 0x0003, 0x000f }, { 0x8d06, 0x0000, 0xffff },
    { 0x8120, 0x000c, 0x003f }, { 0x8122, 0x0000, 0x003f },
    { 0x8520, 0x000c, 0x003f }, { 0x8522, 0x0000, 0x003f },
    { 0x8920, 0x000c, 0x003f }, { 0x8922, 0x0000, 0x003f },
    { 0x8d20, 0x000c, 0x003f }, { 0x8d22, 0x0000, 0x003f },
    { 0x8210, 0x0009, 0x000f }, { 0x8212, 0x03e7, 0xffff },
    { 0x8610, 0x0009, 0x000f }, { 0x8612, 0x03e7, 0xffff },
    { 0x8a10, 0x0009, 0x000f }, { 0x8a12, 0x03e7, 0xffff },
    { 0x8e10, 0x0009, 0x000f }, { 0x8e12, 0x03e7, 0xffff },
    { 0x8214, 0x01e7, 0xffff }, { 0x8216, 0x0000, 0xffff },
    { 0x8614, 0x01e7, 0xffff }, { 0x8616, 0x0000, 0xffff },
    { 0x8a14, 0x01e7, 0xffff }, { 0x8a16, 0x0000, 0xffff },
    { 0x8e14, 0x01e7, 0xffff }, { 0x8e16, 0x0000, 0xffff },
    { 0x8220, 0x0009, 0x000f }, { 0x8222, 0x0080, 0xffff },
    { 0x8620, 0x0009, 0x000f }, { 0x8622, 0x0080, 0xffff },
    { 0x8a20, 0x0009, 0x000f }, { 0x8a22, 0x0080, 0xffff },
    { 0x8e20, 0x0009, 0x000f }, { 0x8e22, 0x0080, 0xffff },
    { 0x8230, 0x000d, 0x000f }, { 0x8232, 0x03c7, 0xffff },
    { 0x8630, 0x000d, 0x000f }, { 0x8632, 0x03c7, 0xffff },
    { 0x8a30, 0x000d, 0x000f }, { 0x8a32, 0x03c7, 0xffff },
    { 0x8e30, 0x000d, 0x000f }, { 0x8e32, 0x03c7, 0xffff },
    { 0x8290, 0x0005, 0xffff }, { 0x8292, 0x0c02, 0x1f1f },
    { 0x8690, 0x0005, 0xffff }, { 0x8692, 0x0c02, 0x1f1f },
    { 0x8a90, 0x0005, 0xffff }, { 0x8a92, 0x0c02, 0x1f1f },
    { 0x8e90, 0x0005, 0xffff }, { 0x8e92, 0x0c02, 0x1f1f },
    { 0x82e0, 0x0101, 0xffff }, { 0x82e2, 0x0519, 0x071f },
    { 0x86e0, 0x0101, 0xffff }, { 0x86e2, 0x0519, 0x071f },
    { 0x8ae0, 0x0101, 0xffff }, { 0x8ae2, 0x0519, 0x071f },
    { 0x8ee0, 0x0101, 0xffff }, { 0x8ee2, 0x0519, 0x071f },
    { 0x82e4, 0x0519, 0x071f }, { 0x82e6, 0x4000, 0xffff },
    { 0x86e4, 0x0519, 0x071f }, { 0x86e6, 0x4000, 0xffff },
    { 0x8ae4, 0x0519, 0x071f }, { 0x8ae6, 0x4000, 0xffff },
    { 0x8ee4, 0x0519, 0x071f }, { 0x8ee6, 0x4000, 0xffff },
    { 0x82ec, 0x0000, 0xffff }, { 0x82ee, 0x06f6, 0x0fff },
    { 0x86ec, 0x0000, 0xffff }, { 0x86ee, 0x06f6, 0x0fff },
    { 0x8aec, 0x0000, 0xffff }, { 0x8aee, 0x06f6, 0x0fff },
    { 0x8eec, 0x0000, 0xffff }, { 0x8eee, 0x06f6, 0x0fff },
    { 0x82f0, 0x4606, 0xffff }, { 0x82f2, 0x0000, 0xffff },
    { 0x86f0, 0x4606, 0xffff }, { 0x86f2, 0x0000, 0xffff },
    { 0x8af0, 0x4606, 0xffff }, { 0x8af2, 0x0000, 0xffff },
    { 0x8ef0, 0x4606, 0xffff }, { 0x8ef2, 0x0000, 0xffff },
    { 0x83c0, 0x0004, 0x000f }, { 0x83c2, 0x4ddd, 0x7fff },
    { 0x87c0, 0x0004, 0x000f }, { 0x87c2, 0x4ddd, 0x7fff },
    { 0x8bc0, 0x0004, 0x000f }, { 0x8bc2, 0x4ddd, 0x7fff },
    { 0x8fc0, 0x0004, 0x000f }, { 0x8fc2, 0x4ddd, 0x7fff },
    { 0x83c4, 0x0c01, 0x3ff3 }, { 0x83c6, 0x0000, 0x000f },
    { 0x87c4, 0x0c01, 0x3ff3 }, { 0x87c6, 0x0000, 0x000f },
    { 0x8bc4, 0x0c01, 0x3ff3 }, { 0x8bc6, 0x0000, 0x000f },
    { 0x8fc4, 0x0c01, 0x3ff3 }, { 0x8fc6, 0x0000, 0x000f },
    { 0x83c8, 0x0004, 0xffff }, { 0x83ca, 0x0b98, 0xffff },
    { 0x87c8, 0x0004, 0xffff }, { 0x87ca, 0x0b98, 0xffff },
    { 0x8bc8, 0x0004, 0xffff }, { 0x8bca, 0x0b98, 0xffff },
    { 0x8fc8, 0x0004, 0xffff }, { 0x8fca, 0x0b98, 0xffff },
    { 0x83d0, 0x1002, 0x70f7 }, { 0x83d2, 0x0000, 0xffff },
    { 0x87d0, 0x1002, 0x70f7 }, { 0x87d2, 0x0000, 0xffff },
    { 0x8bd0, 0x1002, 0x70f7 }, { 0x8bd2, 0x0000, 0xffff },
    { 0x8fd0, 0x1002, 0x70f7 }, { 0x8fd2, 0x0000, 0xffff },
    { 0x83e8, 0x0311, 0x7777 }, { 0x83ea, 0x0000, 0x7777 },
    { 0x87e8, 0x0311, 0x7777 }, { 0x87ea, 0x0000, 0x7777 },
    { 0x8be8, 0x0311, 0x7777 }, { 0x8bea, 0x0000, 0x7777 },
    { 0x8fe8, 0x0311, 0x7777 }, { 0x8fea, 0x0000, 0x7777 },
    { 0x83fc, 0x0000, 0xffff }, { 0x83fe, 0x0000, 0xffff },
    { 0x87fc, 0x0000, 0xffff }, { 0x87fe, 0x0000, 0xffff },
    { 0x8bfc, 0x0000, 0xffff }, { 0x8bfe, 0x0000, 0xffff },
    { 0x8ffc, 0x0000, 0xffff }, { 0x8ffe, 0x0000, 0xffff },
    { 0xc000, 0x0400, 0x07f3 }, { 0xc002, 0xbd51, 0xff7f },
    { 0xc004, 0x4400, 0xffff }, { 0xc006, 0x0820, 0xffff },
    { 0xc00c, 0x3d09, 0xffff }, { 0xc00e, 0x3c96, 0xffff },
    { 0xc020, 0x01c2, 0xffff }, { 0xc022, 0x2742, 0xffff },
    { 0xc024, 0x03e8, 0xffff }, { 0xc026, 0x1064, 0xffff },
    { 0xc040, 0x0a0a, 0xffff }, { 0xc042, 0x0000, 0xffff },
    { 0xc044, 0x1000, 0xffff }, { 0xc046, 0x0010, 0xffff },
    { 0xd004, 0x0000, 0x1f00 }, { 0xd006, 0x0000, 0x3f3f },
    { 0xd204, 0x0000, 0x1f00 }, { 0xd206, 0x0000, 0x3f3f },
    { 0xd404, 0x0000, 0x1f00 }, { 0xd406, 0x0000, 0x3f3f },
    { 0xd604, 0x0000, 0x1f00 }, { 0xd606, 0x0000, 0x3f3f },
    { 0xd008, 0x0000, 0x003f }, { 0xd00a, 0x0000, 0x0000 },
    { 0xd208, 0x0000, 0x003f }, { 0xd20a, 0x0000, 0x0000 },
    { 0xd408, 0x0000, 0x003f }, { 0xd40a, 0x0000, 0x0000 },
    { 0xd608, 0x0000, 0x003f }, { 0xd60a, 0x0000, 0x0000 },
    { 0xd018, 0x0000, 0x0000 }, { 0xd01a, 0x0000, 0x0000 },
    { 0xd218, 0x0000, 0x0000 }, { 0xd21a, 0x0000, 0x0000 },
    { 0xd418, 0x0000, 0x0000 }, { 0xd41a, 0x0000, 0x0000 },
    { 0xd618, 0x0000, 0x0000 }, { 0xd61a, 0x0000, 0x0000 },
    { 0xd020, 0x0000, 0x0003 }, { 0xd022, 0x0081, 0xffff },
    { 0xd220, 0x0000, 0x0003 }, { 0xd222, 0x0081, 0xffff },
    { 0xd420, 0x0000, 0x0003 }, { 0xd422, 0x0081, 0xffff },
    { 0xd620, 0x0000, 0x0003 }, { 0xd622, 0x0081, 0xffff },
    { 0xe00c, 0x1124, 0xffff }, { 0xe00e, 0x0000, 0x0000 },
    { 0xe014, 0x0000, 0x0000 }, { 0xe016, 0x0300, 0x0000 },
    { 0xe018, 0x0300, 0x0000 }, { 0xe01a, 0x0000, 0x0000 },
    { 0xf008, 0x0000, 0x0000 }, { 0xf00a, 0x0000, 0x1f00 },
    { 0xf208, 0x0000, 0x0000 }, { 0xf20a, 0x0000, 0x1f00 },
    { 0xf408, 0x0000, 0x0000 }, { 0xf40a, 0x0000, 0x1f00 },
    { 0xf608, 0x0000, 0x0000 }, { 0xf60a, 0x0000, 0x1f00 },
    { 0xf00c, 0x0000, 0x3f3f }, { 0xf00e, 0x0000, 0x003f },
    { 0xf20c, 0x0000, 0x3f3f }, { 0xf20e, 0x0000, 0x003f },
    { 0xf40c, 0x0000, 0x3f3f }, { 0xf40e, 0x0000, 0x003f },
    { 0xf60c, 0x0000, 0x3f3f }, { 0xf60e, 0x0000, 0x003f },
    { 0xf010, 0x0000, 0x0000 }, { 0xf012, 0x0000, 0x0107 },
    { 0xf210, 0x0000, 0x0000 }, { 0xf212, 0x0000, 0x0107 },
    { 0xf410, 0x0000, 0x0000 }, { 0xf412, 0x0000, 0x0107 },
    { 0xf610, 0x0000, 0x0000 }, { 0xf612, 0x0000, 0x0107 },
    { 0xf018, 0x0000, 0x0000 }, { 0xf01a, 0x0000, 0x3005 },
    { 0xf218, 0x0000, 0x0000 }, { 0xf21a, 0x0000, 0x3005 },
    { 0xf418, 0x0000, 0x0000 }, { 0xf41a, 0x0000, 0x3005 },
    { 0xf618, 0x0000, 0x0000 }, { 0xf61a, 0x0000, 0x3005 },
};


static void test_sheet_kept(void)
{
    static const uint64_t base[] = {
        0x05060000ULL, 0x05070000ULL, 0x05020000ULL, 0x05050000ULL,
    };
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int i = 0; i < ARRAY_SIZE(base); i++) {
        for (int k = 0; k < ARRAY_SIZE(serdes_wiz_regs); k++) {
            const SerdesReg *r = &serdes_wiz_regs[k];
            uint64_t a = base[i] + r->off;

            g_test_message("SERDES @0x%" PRIx64 " WIZ 0x%03x", base[i],
                           r->off);
            g_assert_cmphex(qtest_readl(qts, a), ==, r->reset);
            qtest_writel(qts, a, 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, a), ==,
                            (r->reset & ~r->rw) | r->rw);
            qtest_writel(qts, a, 0);
            g_assert_cmphex(qtest_readl(qts, a), ==, r->reset & ~r->rw);
            qtest_writel(qts, a, r->reset);
        }
        for (int k = 0; k < ARRAY_SIZE(serdes_phy_regs); k++) {
            const SerdesReg *r = &serdes_phy_regs[k];
            uint64_t a = base[i] + r->off;

            g_test_message("SERDES @0x%" PRIx64 " 0x%04x", base[i], r->off);
            g_assert_cmphex(qtest_readw(qts, a), ==, r->reset);
            qtest_writew(qts, a, 0xffff);
            g_assert_cmphex(qtest_readw(qts, a), ==,
                            (r->reset & ~r->rw & 0xffff) | r->rw);
            qtest_writew(qts, a, 0);
            g_assert_cmphex(qtest_readw(qts, a), ==, r->reset & ~r->rw);
            qtest_writew(qts, a, r->reset);
        }
    }
    qtest_quit(qts);
}

/*
 * Rows of docs/j784s4/blocks/pcie-usb-serdes/registers.md:
 * C020h/C024h refclk detect thresholds, delays and interval (C028h);
 * 4244h TX_RCVDET_ST_TMR and 408h PMA_CMN_REFCLK_DIG_DIV (receiver
 * detection time); 41C8h XCVR_DIAG_PLLDRC_CTRL (the lane's PLL by
 * standard mode: LANECTLn STANDARD_MODE, F014h in PMA isolation);
 * 488h + 40h n LANALIGNn (8B10B alignment in serial loopback).
 */
#define REFCLK_THRES        0xc020
#define REFCLK_INTERVAL     0xc024
#define REFCLK_OP_DELAY     0xc026
#define REFCLK_DET          0xc028
#define PLLDRC(n)           (0x41ca + 0x400 * (n))
#define RCVDET_ST_TMR(n)    (0x4246 + 0x400 * (n))
#define PMA_ISO_LINK_MODE(n) (0xf014 + 0x200 * (n))
#define LANALIGN(n)         (0x488 + 0x40 * (n))
#define P_ALIGN             (1u << 29)

static void test_refclk_det(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    /* sheet resets: 100 + 1000 + 16 APB cycles of 5 ns; 500 counted */
    g_assert_cmphex(qtest_readl(qts, S1 + REFCLK_THRES), ==, 0x274201c2);
    g_assert_cmphex(qtest_readl(qts, S1 + REFCLK_INTERVAL), ==, 0x106403e8);
    qtest_writew(qts, S1 + REFCLK_DET, 1);
    qtest_clock_step(qts, 5579);
    g_assert_cmphex(qtest_readw(qts, S1 + REFCLK_DET), ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readw(qts, S1 + REFCLK_DET), ==, 0x300);
    /* low threshold 501 > 500 counted: valid, not detected */
    qtest_writew(qts, S1 + REFCLK_THRES, 501);
    qtest_writew(qts, S1 + REFCLK_DET, 1);
    g_assert_cmphex(qtest_readw(qts, S1 + REFCLK_DET), ==, 0);
    qtest_clock_step(qts, 5580);
    g_assert_cmphex(qtest_readw(qts, S1 + REFCLK_DET), ==, 0x100);
    /* low 500 = count: detected; high 499 < count: not */
    qtest_writew(qts, S1 + REFCLK_THRES, 500);
    qtest_writew(qts, S1 + REFCLK_DET, 1);
    qtest_clock_step(qts, 5580);
    g_assert_cmphex(qtest_readw(qts, S1 + REFCLK_DET), ==, 0x300);
    qtest_writel(qts, S1 + REFCLK_THRES, (499u << 16) | 0);
    qtest_writew(qts, S1 + REFCLK_DET, 1);
    qtest_clock_step(qts, 5580);
    g_assert_cmphex(qtest_readw(qts, S1 + REFCLK_DET), ==, 0x100);
    /*
     * interval 2000 (1000 counted, within 0..1000), start delay 10, end
     * delay 4: (10 + 2000 + 4) x 5 ns = 10.07 us
     */
    qtest_writel(qts, S1 + REFCLK_THRES, (1000u << 16) | 0);
    qtest_writel(qts, S1 + REFCLK_INTERVAL, (0x040au << 16) | 2000);
    qtest_writew(qts, S1 + REFCLK_DET, 1);
    qtest_clock_step(qts, 10069);
    g_assert_cmphex(qtest_readw(qts, S1 + REFCLK_DET), ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readw(qts, S1 + REFCLK_DET), ==, 0x300);
    /* the result stays until the next start; POR_EN clears it */
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(qtest_readw(qts, S1 + REFCLK_DET), ==, 0x300);
    qtest_writel(qts, S1 + WIZ_SERDES_CTRL, 0x80000000);
    qtest_writel(qts, S1 + WIZ_SERDES_CTRL, 0);
    g_assert_cmphex(qtest_readw(qts, S1 + REFCLK_DET), ==, 0);
    g_assert_cmphex(qtest_readl(qts, S1 + REFCLK_THRES), ==, 0x274201c2);
    qtest_quit(qts);

    /* a board refclk of 19.2 MHz: 96 counted, below 1C2h */
    qts = qtest_init(MACHINE_ARGS
                     " -global ti-j7-serdes10g.ext-refclk-hz=19200000");
    qtest_writew(qts, S1 + REFCLK_DET, 1);
    qtest_clock_step(qts, 5580);
    g_assert_cmphex(qtest_readw(qts, S1 + REFCLK_DET), ==, 0x100);
    qtest_writew(qts, S1 + REFCLK_THRES, 96);
    qtest_writew(qts, S1 + REFCLK_DET, 1);
    qtest_clock_step(qts, 5580);
    g_assert_cmphex(qtest_readw(qts, S1 + REFCLK_DET), ==, 0x300);
    qtest_quit(qts);
}

/* S1 lane 0 running in PMA isolation with PLL0 (PHY logic) locked */
static QTestState *pma_iso_lane0(const char *extra)
{
    g_autofree char *args = g_strdup_printf("%s%s", MACHINE_ARGS, extra);
    QTestState *qts = qtest_init(args);

    qtest_writel(qts, S1 + WIZ_LANECTL(0), P_ENABLE);
    qtest_writel(qts, S1 + WIZ_SERDES_RST, PHY_RESET_N);
    qtest_writew(qts, S1 + ISOLATION_CTRL, 0x9001);
    qtest_writew(qts, S1 + PMA_ISO_XCVR(0), 0x0080);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_XCVR(0)) & 0x8000, ==,
                    0x8000);
    return qts;
}

static void test_rcvdet(void)
{
    QTestState *qts = pma_iso_lane0("");

    /* ST_TMR 9C4h of the 25 MHz digital refclk (100 MHz / 4): 100 us */
    g_assert_cmphex(qtest_readw(qts, S1 + RCVDET_ST_TMR(0)), ==, 0x9c4);
    qtest_writew(qts, S1 + PMA_ISO_XCVR(0), 0x0280);
    qtest_clock_step(qts, 99999);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_XCVR(0)) & 0x0e00, ==,
                    0x0200);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_XCVR(0)) & 0x0e00, ==,
                    0x0600);
    /* enable dropped: done drops; ST_TMR 100: 4 us after the next rise */
    qtest_writew(qts, S1 + PMA_ISO_XCVR(0), 0x0080);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_XCVR(0)) & 0x0e00, ==, 0);
    qtest_writew(qts, S1 + RCVDET_ST_TMR(0), 100);
    qtest_writew(qts, S1 + PMA_ISO_XCVR(0), 0x0280);
    qtest_clock_step(qts, 3999);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_XCVR(0)) & 0x0400, ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_XCVR(0)) & 0x0400, ==,
                    0x0400);
    /* the timer is per lane: lane 1's ST_TMR does not change lane 0's */
    qtest_writew(qts, S1 + RCVDET_ST_TMR(1), 1);
    g_assert_cmphex(qtest_readw(qts, S1 + RCVDET_ST_TMR(0)), ==, 100);
    qtest_quit(qts);

    /*
     * PMA_CMN_REFCLK_DIG_DIV 0 (divide by 1), set before the PHY reset
     * release: 9C4h cycles of 10 ns = 25 us
     */
    qts = qtest_init(MACHINE_ARGS);
    qtest_writel(qts, S1 + WIZ_SERDES_TOP_CTRL, 0);
    qtest_writel(qts, S1 + WIZ_LANECTL(0), P_ENABLE);
    qtest_writel(qts, S1 + WIZ_SERDES_RST, PHY_RESET_N);
    qtest_writew(qts, S1 + ISOLATION_CTRL, 0x9001);
    qtest_writew(qts, S1 + PMA_ISO_XCVR(0), 0x0280);
    qtest_clock_step(qts, 24999);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_XCVR(0)) & 0x0400, ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_XCVR(0)) & 0x0400, ==,
                    0x0400);
    qtest_quit(qts);

    /* no external refclk (board rate 0): detection never completes */
    qts = pma_iso_lane0(" -global ti-j7-serdes10g.ext-refclk-hz=0");
    qtest_writew(qts, S1 + PMA_ISO_XCVR(0), 0x0280);
    qtest_clock_step(qts, 10 * 1000 * 1000);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_XCVR(0)) & 0x0400, ==, 0);
    qtest_quit(qts);
}

static void test_plldrc(void)
{
    QTestState *qts = pma_iso_lane0("");

    /* sheet reset 0012h: PLL0 in every mode */
    g_assert_cmphex(qtest_readw(qts, S1 + PLLDRC(0)), ==, 0x0012);
    /* mode 0 takes PLL1 (10b), which is off (PHY_PLL_CFG bit 1 0) */
    qtest_writew(qts, S1 + PLLDRC(0), 0x0008);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_XCVR(0)) & 0x8000, ==, 0);
    qtest_writew(qts, S1 + PHY_PLL_CFG, 0x3);           /* PLL1 runs */
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_XCVR(0)) & 0x8000, ==,
                    0x8000);
    qtest_writew(qts, S1 + PMA_PLL_RAW_CTRL, 0x1);      /* PLL1 forced off */
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_XCVR(0)) & 0x8000, ==, 0);
    /* standard mode 1 (F014h bits 5:4) selects bits 7:6: PLL0 */
    qtest_writew(qts, S1 + PMA_ISO_LINK_MODE(0), 0xc010);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_XCVR(0)) & 0x8000, ==,
                    0x8000);
    /* mode 1 with PLL clock 1 from PLL1 (11b): no clock again */
    qtest_writew(qts, S1 + PLLDRC(0), 0x00c8);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_XCVR(0)) & 0x8000, ==, 0);
    /* PLL1 back: the lane has its clock and A0 sends in loopback */
    qtest_writew(qts, S1 + PMA_PLL_RAW_CTRL, 0x3);
    qtest_writew(qts, S1 + PMA_ISO_PWRST(0), 0x0001);
    qtest_writew(qts, S1 + PMA_XCVR_CTRL(0) + 2, 0x1);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_XCVR_CTRL(0)) & 0x10, ==, 0x10);
    qtest_quit(qts);

    /* out of isolation: LANECTLn STANDARD_MODE picks the field */
    qts = qtest_init(MACHINE_ARGS);
    qtest_writel(qts, S1 + WIZ_LANECTL(0), P_ENABLE);
    qtest_writel(qts, S1 + WIZ_SERDES_RST, PHY_RESET_N);
    qtest_writew(qts, S1 + PMA_XCVR_CTRL(0) + 2, 0x1);  /* loopback */
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_XCVR(0)) & 0x8008, ==,
                    0x8008);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_XCVR_CTRL(0)) & 0x10, ==, 0x10);
    qtest_writew(qts, S1 + PLLDRC(0), 0x0018);  /* mode 0: PLL1, 1: PLL0 */
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_XCVR(0)) & 0x8008, ==, 0);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_XCVR_CTRL(0)) & 0x10, ==, 0);
    qtest_writel(qts, S1 + WIZ_LANECTL(0), P_ENABLE | (1u << 24));
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_ISO_XCVR(0)) & 0x8008, ==,
                    0x8008);
    g_assert_cmphex(qtest_readw(qts, S1 + PMA_XCVR_CTRL(0)) & 0x10, ==, 0x10);
    qtest_quit(qts);
}

static void test_lanalign(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (int n = 0; n < 4; n++) {
        g_assert_cmphex(qtest_readl(qts, S1 + LANALIGN(n)), ==, 0);
    }
    /* lane 0 running in serial loopback: aligned only with P_ALIGN */
    qtest_writel(qts, S1 + WIZ_LANECTL(0), P_ENABLE);
    qtest_writel(qts, S1 + WIZ_LANECTL(2), P_ENABLE | P_ALIGN);
    qtest_writel(qts, S1 + WIZ_SERDES_RST, PHY_RESET_N);
    qtest_writew(qts, S1 + PMA_XCVR_CTRL(0) + 2, 0x1);
    g_assert_cmphex(qtest_readl(qts, S1 + LANALIGN(0)), ==, 0);
    qtest_writel(qts, S1 + WIZ_LANECTL(0), P_ENABLE | P_ALIGN);
    g_assert_cmphex(qtest_readl(qts, S1 + LANALIGN(0)), ==, 0x100);
    /* lane 2 aligns once it loops back too; lanes 1 and 3 never */
    g_assert_cmphex(qtest_readl(qts, S1 + LANALIGN(2)), ==, 0);
    qtest_writew(qts, S1 + PMA_XCVR_CTRL(2) + 2, 0x1);
    g_assert_cmphex(qtest_readl(qts, S1 + LANALIGN(2)), ==, 0x100);
    g_assert_cmphex(qtest_readl(qts, S1 + LANALIGN(1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, S1 + LANALIGN(3)), ==, 0);
    /* read only: a write changes nothing */
    qtest_writel(qts, S1 + LANALIGN(0), 0);
    g_assert_cmphex(qtest_readl(qts, S1 + LANALIGN(0)), ==, 0x100);
    /* no CDR lock (RX_PSC_A0 RX enable off, loopback off, PHY reset) */
    qtest_writew(qts, S1 + 0x8000, 0x091c);
    g_assert_cmphex(qtest_readl(qts, S1 + LANALIGN(0)), ==, 0);
    qtest_writew(qts, S1 + 0x8000, 0x091d);
    g_assert_cmphex(qtest_readl(qts, S1 + LANALIGN(0)), ==, 0x100);
    qtest_writew(qts, S1 + PMA_XCVR_CTRL(0) + 2, 0);
    g_assert_cmphex(qtest_readl(qts, S1 + LANALIGN(0)), ==, 0);
    qtest_writel(qts, S1 + WIZ_SERDES_RST, 0);
    g_assert_cmphex(qtest_readl(qts, S1 + LANALIGN(2)), ==, 0);
    qtest_quit(qts);
}

/*
 * TRM 12.2.5.1.4 Table 12-194: each SERDES's SERDES_ICLK (VBUS clock) and
 * SERDES_RST come from its own LPSC (PSC0: SERDES0 LPSC 64 PD 5, SERDES1
 * 65/6, SERDES2 69/10, SERDES4 68/9; CPSW9G 63/4; TRM 5.2.2 Table 5-11).
 * With the machine's psc-gate=on a SERDES whose LPSC is not in Enable
 * reads 0 and drops writes (HW-VERIFY(psc) in hw/arm/ti-j784s4-psc-gate.c);
 * its LPSC through SwRstDisable resets the WIZ and PHY, so
 * BOARD4_CPSW9G's port 2 (SERDES1 lane 3, IP1) loses its SGMII lock
 * until software brings the lane up again.
 */
#define PSC0                0x00400000ULL
#define PSC_PTCMD           0x120
#define PSC_PDCTL(n)        (0x300 + 4 * (n))
#define PSC_MDSTAT(n)       (0x800 + 4 * (n))
#define PSC_MDCTL(n)        (0xa00 + 4 * (n))
#define MOD_VER_RESET       0x698a3803

static void lpsc_set(QTestState *qts, unsigned pd, unsigned lpsc,
                     uint32_t next)
{
    qtest_writel(qts, PSC0 + PSC_PDCTL(pd),
                 qtest_readl(qts, PSC0 + PSC_PDCTL(pd)) | 1);
    qtest_writel(qts, PSC0 + PSC_MDCTL(lpsc), next);
    qtest_writel(qts, PSC0 + PSC_PTCMD, 1u << pd);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_MDSTAT(lpsc)) & 0x1f, ==,
                    next);
}

static void test_lpsc_gate(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off,"
                                 "ctrlmmr-lock=off,psc-gate=on,"
                                 BOARD4_CPSW9G);
    static const uint64_t base[] = { SERDES0, S1, SERDES2, SERDES4 };

    /* no LPSC enabled at reset: every SERDES reads 0, a write is dropped */
    for (int i = 0; i < ARRAY_SIZE(base); i++) {
        g_assert_cmphex(qtest_readl(qts, base[i] + WIZ_MOD_VER), ==, 0);
    }
    qtest_writel(qts, S1 + WIZ_LANECTL(3), 0x70000000);

    /* SERDES1's LPSC on: SERDES1 answers, the others stay gated */
    lpsc_set(qts, 6, 65, 3);
    g_assert_cmphex(qtest_readl(qts, S1 + WIZ_MOD_VER), ==, MOD_VER_RESET);
    g_assert_cmphex(qtest_readl(qts, S1 + WIZ_LANECTL(3)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SERDES0 + WIZ_MOD_VER), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SERDES2 + WIZ_MOD_VER), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SERDES4 + WIZ_MOD_VER), ==, 0);

    /* CPSW9G on, SERDES1 lane 3 up for SGMII: port 2 locks */
    lpsc_set(qts, 4, 63, 3);
    assert_locked_ports(qts, 0);
    serdes_sgmii_up(qts, S1, 4, 1u << 3, 0);
    assert_locked_ports(qts, 1u << 2);

    /* SERDES1's LPSC to SwRstDisable: gated again and the lane in reset */
    lpsc_set(qts, 6, 65, 0);
    g_assert_cmphex(qtest_readl(qts, S1 + WIZ_MOD_VER), ==, 0);
    assert_locked_ports(qts, 0);

    /* Enable again: WIZ and PHY at their resets, no lock until set up */
    lpsc_set(qts, 6, 65, 3);
    g_assert_cmphex(qtest_readl(qts, S1 + WIZ_MOD_VER), ==, MOD_VER_RESET);
    g_assert_cmphex(qtest_readl(qts, S1 + WIZ_SERDES_RST), ==, 0);
    g_assert_cmphex(qtest_readl(qts, S1 + WIZ_LANECTL(3)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, S1 + PMA_CMN_CTRL1) & (1u << 22), ==, 0);
    assert_locked_ports(qts, 0);
    serdes_sgmii_up(qts, S1, 4, 1u << 3, 0);
    assert_locked_ports(qts, 1u << 2);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-j7-serdes10g/wiz", test_wiz);
    qtest_add_func("/ti-j7-serdes10g/torrent", test_torrent);
    qtest_add_func("/ti-j7-serdes10g/lane-mux", test_lane_mux);
    for (int i = 0; i < ARRAY_SIZE(serdes_inst); i++) {
        qtest_add_data_func(serdes_inst[i].path, GINT_TO_POINTER(i),
                            test_init);
    }
    qtest_add_func("/ti-j7-serdes10g/sheet", test_sheet);
    qtest_add_func("/ti-j7-serdes10g/sheet-kept", test_sheet_kept);
    qtest_add_func("/ti-j7-serdes10g/behaviour", test_behaviour);
    qtest_add_func("/ti-j7-serdes10g/iso-loopback", test_iso_loopback);
    qtest_add_func("/ti-j7-serdes10g/psc", test_psc);
    qtest_add_func("/ti-j7-serdes10g/pwr-timeout", test_pwr_timeout);
    qtest_add_func("/ti-j7-serdes10g/lane-swap", test_lane_swap);
    qtest_add_func("/ti-j7-serdes10g/cpsgmii-lock", test_cpsgmii_lock);
    qtest_add_func("/ti-j7-serdes10g/board4-lanes", test_board4_lanes);
    qtest_add_func("/ti-j7-serdes10g/refclk-det", test_refclk_det);
    qtest_add_func("/ti-j7-serdes10g/rcvdet", test_rcvdet);
    qtest_add_func("/ti-j7-serdes10g/plldrc", test_plldrc);
    qtest_add_func("/ti-j7-serdes10g/lanalign", test_lanalign);
    qtest_add_func("/ti-j7-serdes10g/lpsc-gate", test_lpsc_gate);
    return g_test_run();
}
