/*
 * TI J784S4 DMSC model: clock outputs to the timers and RTIs, and the
 * CTRL_MMR timer and RTI clock selects (hand-written, not generated)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Clock and parent ids: the generated clock table (ti-dmsc-j784s4.c,
 *   TI's TISCI documentation for the J784S4): TIMER_TCLK_CLK is clock 2 of
 *   the timers (97-116 TIMER0-19, 35 MCU_TIMER0, 117-125 MCU_TIMER1-9),
 *   RTI_CLK clock 0 of the RTIs (348-368); TIMERn_CLKSEL_VD (422-431 for
 *   the odd main timers, 417-421 for the odd MCU timers) are the selects
 *   feeding the odd timers' parent 3.
 * - Select values: TI's J784S4_Registers_Public_20250808.xlsx, sheet
 *   76_CTRL_MMR0, CTRL_MMR_CFG0_TIMERn_CLKSEL (0x00108100 + 4n, CLK_SEL
 *   bits 3:0; TIMER16-19 also AFS_SRC_EN bit 23) and
 *   CTRL_MMR_CFG0_MCU_TIMERn_CLKSEL (0x40f08100 + 4n, bits 2:0).
 * - Which TISCI parent a select value is: TRM SPRUJ52E Table 5-35 (Clock
 *   Mapping) gives each select value's source in its Mux Value column
 *   (MAIN_TIMER_0 FCLK, TIMER0_CLKSEL[3:0] 0-15; MCU_TIMER_0 FCLK,
 *   MCU_TIMER0_CLKSEL 0-7; MAIN_RTI_A72SS_0 FCLK, WWD0_CLKSEL[2:0] 0-7;
 *   MCU_RTI_R5FSS_CORE_0 FCLK, MCU_RTI0_CLKSEL 0-3), and those sources are
 *   TISCI's parents by name (value 2, the sheet's MAIN_PLL0_HSDIV1_CLKOUT,
 *   is the table's MAIN_PLL_0.HSDIVOUT8_CLK, TISCI's
 *   POSTDIV3_16FFT_MAIN_0_HSDIVOUT8). The even timers' TIMER_TCLK_CLK
 *   parents 3-18 and MCU_TIMER0's 3-10 are in that value order; the
 *   *_CLKSEL_VD muxes list theirs in another order, so the main ones need
 *   a map.
 * - RTI selects: the same sheet, CTRL_MMR_CFG0_WWDn_CLKSEL (0x00108380 + 4n
 *   for WWD0-7, 15-19, 28-31; 0x00108600, 0x00108604 for WWD32-33; CLK_SEL
 *   bits 2:0: HFOSC0, LFXOSC, CLK_12M_RC, CLK_32K, HFOSC1 (4-7)) and
 *   CTRL_MMR_CFG0_MCU_RTI0-1_CLKSEL (0x40f08180, 0x40f08184; values 0-3,
 *   the same first four). RTI_CLK's TISCI parents 1-8 are in that order
 *   (HFOSC0, LPXOSC, RCOSC_12P5M, RCOSC_32K, HFOSC1 and its three DUPs;
 *   the MCU RTIs' 1-4), so value v is parent 1 + v (Table 5-35's rows
 *   above).
 * - TIMER16 and TIMER18 have no TISCI mux for their select: parent 3 of
 *   their TIMER_TCLK_CLK (MAIN_TIMER_CLKSEL_OUT16/18) takes the rate of
 *   TIMER0's parent for the value: sheet 76 TIMER16_CLKSEL CLK_SEL lists
 *   the same 16 values as TIMER0_CLKSEL, and Table 5-35 gives MAIN_TIMER_16
 *   FCLK value 0 as MAIN_TIMER_CLKSEL.OUT16.
 */

#include "qemu/osdep.h"
#include "hw/misc/ti-dmsc-soc.h"

/* Value v -> parent 3 + v of TIMER0's (and the even timers') TCLK mux. */
static const uint8_t main_tclk[16] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18,
};

/*
 * Value v -> parent of TIMERn_CLKSEL_VD: 0 HFOSC0 1, 1 HFOSC1 2,
 * 2 MAIN_PLL0_HSDIV1 (POSTDIV3_MAIN_0_HSDIVOUT8) 9, 3 CLK_12M_RC 10,
 * 4 MAIN_PLL3_HSDIV3 11, 5 MCU_EXT_REFCLK0 12, 6 EXT_REFCLK1 13,
 * 7 LFXOSC 14, 8 CPTS_RFT_CLK 15, 9 MAIN_PLL1_HSDIV3 16,
 * 10 MAIN_PLL2_HSDIV6 3, 11 MAIN_PLL4_HSDIV2 4, 12 CPTS_GENF2 5,
 * 13 CPTS_GENF3 6, 14 CPSW2G_CPTS_GENF0 7, 15 CPSW9X CPTS_GENF0 8.
 */
/* HW-VERIFY(clk): the CTRL_MMR0 TIMERn_CLKSEL value of an odd main timer maps to the TISCI parent of its TIMERn_CLKSEL_VD mux (devices 422-431) by source name: values 0-15 are parents 1, 2, 9, 10, 11, 12, 13, 14, 15, 16, 3, 4, 5, 6, 7, 8; TI: sheet 76 names each select value's source, TISCI clocks lists the _VD muxes' parents in another order; no TI table ties value to parent id (matched by name: inferred); check: SET_CLOCK_PARENT (0x0102) dev 422 clk 0 to parent 9, then read TIMER1_CLKSEL at 0x00108104 (devmem2 0x00108104 w): bits 3:0 = 2 means the map is right for that entry; repeat for the parents of interest */
static const uint8_t main_vd[16] = {
    1, 2, 9, 10, 11, 12, 13, 14, 15, 16, 3, 4, 5, 6, 7, 8,
};

/* MCU: value v -> parent 3 + v of MCU_TIMER0's mux, 1 + v of a _VD. */
static const uint8_t mcu_tclk[8] = { 3, 4, 5, 6, 7, 8, 9, 10 };
static const uint8_t mcu_vd[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };

/* RTIs: value v -> parent 1 + v of RTI_CLK (8 main, 4 MCU values). */
static const uint8_t rti_clk[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
static const uint8_t mcu_rti_clk[4] = { 1, 2, 3, 4 };

#define TIMER_TCLK 2
#define AFS_SRC_EN (1U << 23)

#define EVEN(dev, map, mask) \
    { (dev), TIMER_TCLK, 0, (map), ARRAY_SIZE(map), (mask), 0, 0, 0, 0 }
#define ODD(vd, dev, map, mask, unimp) \
    { (vd), 0, 0, (map), ARRAY_SIZE(map), (mask), (unimp), \
      (dev), 3, TIMER_TCLK }
/* TIMER16/18: no TISCI mux; the rate of TIMER0's parent for the value. */
#define RTI(dev, map) { (dev), 0, 0, (map), ARRAY_SIZE(map), 0x7, 0, 0, 0, 0 }
/* HW-VERIFY(clk): TIMER16 and TIMER18 have no TISCI mux for TIMER16/18_CLKSEL: parent 3 of their TIMER_TCLK_CLK (MAIN_TIMER_CLKSEL_OUT16/18) runs at the rate of TIMER0's parent for the same select value; TI: sheet 76 TIMER16_CLKSEL lists the same 16 sources as TIMER0_CLKSEL and TRM Table 5-35 gives MAIN_TIMER_16 FCLK as MAIN_TIMER_CLKSEL.OUT16; TISCI gives that parent no rate (inferred); check: write TIMER16_CLKSEL 0x00108140 bits 3:0 (kick-unlock partition 2 of CTRL_MMR0 first) and GET_FREQ (0x010e) dev 113 clk 2 (k3conf dump clock 113): the rate should follow the selected source as it does for TIMER0 (dev 97) */
#define AFS(dev) \
    { (dev), 3, 97, main_tclk, 16, 0xf, AFS_SRC_EN, (dev), 3, TIMER_TCLK }

static const TIDmscClkSel j784s4_clksels[] = {
    /* 0-19: CTRL_MMR0 TIMER0-19_CLKSEL */
    EVEN(97, main_tclk, 0xf),  ODD(422, 98, main_vd, 0xf, 0),
    EVEN(99, main_tclk, 0xf),  ODD(423, 100, main_vd, 0xf, 0),
    EVEN(101, main_tclk, 0xf), ODD(424, 102, main_vd, 0xf, 0),
    EVEN(103, main_tclk, 0xf), ODD(425, 104, main_vd, 0xf, 0),
    EVEN(105, main_tclk, 0xf), ODD(426, 106, main_vd, 0xf, 0),
    EVEN(107, main_tclk, 0xf), ODD(427, 108, main_vd, 0xf, 0),
    EVEN(109, main_tclk, 0xf), ODD(428, 110, main_vd, 0xf, 0),
    EVEN(111, main_tclk, 0xf), ODD(429, 112, main_vd, 0xf, 0),
    AFS(113), ODD(430, 114, main_vd, 0xf, AFS_SRC_EN),
    AFS(115), ODD(431, 116, main_vd, 0xf, AFS_SRC_EN),
    /* 20-29: MCU CTRL_MMR0 MCU_TIMER0-9_CLKSEL */
    EVEN(35, mcu_tclk, 0x7),  ODD(417, 117, mcu_vd, 0x7, 0),
    EVEN(118, mcu_tclk, 0x7), ODD(418, 119, mcu_vd, 0x7, 0),
    EVEN(120, mcu_tclk, 0x7), ODD(419, 121, mcu_vd, 0x7, 0),
    EVEN(122, mcu_tclk, 0x7), ODD(420, 123, mcu_vd, 0x7, 0),
    EVEN(124, mcu_tclk, 0x7), ODD(421, 125, mcu_vd, 0x7, 0),
    /*
     * 30-50: the RTIs' RTI_CLK in device order 348-368: RTI0-7, 16-19, 15,
     * 28-33 (CTRL_MMR0 WWDn_CLKSEL), MCU_RTI0-1 (MCU CTRL_MMR0).
     */
    RTI(348, rti_clk), RTI(349, rti_clk), RTI(350, rti_clk),
    RTI(351, rti_clk), RTI(352, rti_clk), RTI(353, rti_clk),
    RTI(354, rti_clk), RTI(355, rti_clk), RTI(356, rti_clk),
    RTI(357, rti_clk), RTI(358, rti_clk), RTI(359, rti_clk),
    RTI(360, rti_clk), RTI(361, rti_clk), RTI(362, rti_clk),
    RTI(363, rti_clk), RTI(364, rti_clk), RTI(365, rti_clk),
    RTI(366, rti_clk), RTI(367, mcu_rti_clk), RTI(368, mcu_rti_clk),
};

/*
 * Outputs "clk-out-<dev>-<clk>": the 30 timers' TIMER_TCLK_CLK, then the
 * 21 RTIs' RTI_CLK, then the CPTS reference clocks: MCU_CPSW0, CPSW2G
 * and CPSW9G CPTS_RFT_CLK, main_cpts (NAVSS0_CPTS_0) RCLK, the GTC's
 * GTC_CLK, the GPU's GPU_PLL_CLK, then the OSPI0 and OSPI1 reference
 * clocks.
 */
static const TIDmscClkOut j784s4_clk_outs[] = {
    { 97, 2 }, { 98, 2 }, { 99, 2 }, { 100, 2 }, { 101, 2 },
    { 102, 2 }, { 103, 2 }, { 104, 2 }, { 105, 2 }, { 106, 2 },
    { 107, 2 }, { 108, 2 }, { 109, 2 }, { 110, 2 }, { 111, 2 },
    { 112, 2 }, { 113, 2 }, { 114, 2 }, { 115, 2 }, { 116, 2 },
    { 35, 2 }, { 117, 2 }, { 118, 2 }, { 119, 2 }, { 120, 2 },
    { 121, 2 }, { 122, 2 }, { 123, 2 }, { 124, 2 }, { 125, 2 },
    { 348, 0 }, { 349, 0 }, { 350, 0 }, { 351, 0 }, { 352, 0 },
    { 353, 0 }, { 354, 0 }, { 355, 0 }, { 356, 0 }, { 357, 0 },
    { 358, 0 }, { 359, 0 }, { 360, 0 }, { 361, 0 }, { 362, 0 },
    { 363, 0 }, { 364, 0 }, { 365, 0 }, { 366, 0 }, { 367, 0 },
    { 368, 0 },
    { 63, 3 }, { 62, 3 }, { 64, 3 }, { 282, 0 },
    /* GTC_CLK, the GTC's count rate (TRM 12.9.1.2.2) */
    { 61, 0 },
    /* GPU_PLL_CLK, the GPU's core clock (its TIMER, ti-j784s4-gpu) */
    { 181, 1 },
    /*
     * MCU_FSS0_OSPI_0/1 OSPI_RCLK_CLK: OSPI_RCLK, the mux of
     * MCU_OSPIn_CLKSEL CLK_SEL (TRM 12.3.2.1.3 Table 12-209; sheet 76:
     * 0 MCU_PLL1_HSDIV4_CLKOUT, 1 MCU_PLL2_HSDIV4_CLKOUT), the rate of
     * the controllers' SPI clock and auto-poll timing (xlnx-versal-ospi)
     */
    { 161, 7 }, { 162, 7 },
};

/*
 * The clock engine. Sources: TI TISCI 12.02.03 pll_data
 * (19.2 MHz defaults), TRM SPRUJ52E Table 5-35 (sources and fixed
 * dividers), J784S4_Registers_Public_20250808.xlsx sheet 76 (selects and
 * resets). Mux value v is parent base + v: Table 5-35's Mux Value rows
 * (MAIN_GTC_0 GTC_CLKSEL, MAIN_CPSW9_0/CPSW2_0 CPTS_RFT_CLK, MAIN_EMMC8_0/
 * EMMC4_0 EMMC0/1_CLKSEL, MCU_OSPI_0 RCLK, MCU_MCAN_0/1, MAIN_MCAN_n) list
 * the sources in TISCI's parent order (checked by name, 2026-11-29). A
 * select's reset value is the CTRL_MMR's (sheet 76; EMMC1_CLKSEL resets to
 * 1, Table 5-35's Default Mux Value 1 for MAIN_EMMC4_0).
 */
enum {
    N_HFOSC0, N_M0H0, N_M0H2, N_M0H4, N_M0H5, N_M0H6, N_M1H0, N_M1H1,
    N_M1H2, N_M3H1, N_M3H2, N_U0H0, N_U1H2, N_U1H3, N_U1H4, N_U2H1,
    N_U2H3, N_U2H4, N_MSYS, N_USYS, N_MSYS2, N_USYS2, N_M2H1, N_U2H0,
    N_UOBS,
    N_GEN,      /* the generated nodes (ti-dmsc-j784s4-hsdiv.c.inc) */
};
#define PN(dom, pll, h) { 0, TI_DMSC_REG_##dom##_PLL, (pll), (h) }
static const TIDmscClkNode j784s4_clk_nodes[] = {
    [N_HFOSC0] = { 19200000 },
    [N_M0H0] = PN(MAIN, 0, 0), [N_M0H2] = PN(MAIN, 0, 2),
    [N_M0H4] = PN(MAIN, 0, 4), [N_M0H5] = PN(MAIN, 0, 5),
    [N_M0H6] = PN(MAIN, 0, 6), [N_M1H0] = PN(MAIN, 1, 0),
    [N_M1H1] = PN(MAIN, 1, 1), [N_M1H2] = PN(MAIN, 1, 2),
    [N_M3H1] = PN(MAIN, 3, 1), [N_M3H2] = PN(MAIN, 3, 2),
    [N_U0H0] = PN(MCU, 0, 0), [N_U1H2] = PN(MCU, 1, 2),
    [N_U1H3] = PN(MCU, 1, 3), [N_U1H4] = PN(MCU, 1, 4),
    [N_U2H1] = PN(MCU, 2, 1), [N_U2H3] = PN(MCU, 2, 3),
    [N_U2H4] = PN(MCU, 2, 4), [N_M2H1] = PN(MAIN, 2, 1),
    [N_U2H0] = PN(MCU, 2, 0),
    /*
     * The MCU_OBSCLK divider's input: TISCI's 200 MHz for
     * MCU_OBSCLK_DIV_OUT0 at CLK_DIV 0, whatever CLK_SEL picks.
     */
    /* HW-VERIFY(clk): the MCU_OBSCLK output divider's input is 200 MHz whatever MCU_OBSCLK_CTRL CLK_SEL selects (the model does not follow the select's sixteen sources); TI: sheet 76 lists CLK_SEL's sources (reset 3: MCU_PLLCTL_OBSCLK), TISCI clocks.html gives MCU_OBSCLK_DIV_OUT0 200 MHz and no parents; check: GET_FREQ (0x010e) 157/192 at the U-Boot prompt, then scope the MCU_OBSCLK0 pin at CLK_SEL 3 and 2 (MCU_PLL0_HSDIV0) */
    [N_UOBS] = { 200000000 },
    /*
     * MAIN_SYSCLK0 and MCU_SYSCLK0: the PLL controllers' SYSCLKOUT (MAIN
     * PLL0 / MCU PLL0 HSDIVOUT0, or the PLL reference in bypass: U-Boot
     * clk-data.c l.38-41, l.194-197, k3_pll_ctrl_wrap_*_sysclkout_clk) /
     * PLLDIV1, the TISCI K3_PLL_CTRL_WRAP_*_CHIP_DIV1 clocks (clk-data.c
     * l.297, 409: +0x118); / PLLDIV2 the CHIP_DIV24 ones (l.419, 420:
     * +0x11c), which no TISCI clock names (clocks.html searched).
     */
    [N_MSYS] = { 0, TI_DMSC_REG_MAIN_PLL, 0, 0, TI_DMSC_REG_MAIN_PLLCTRL, 1 },
    [N_USYS] = { 0, TI_DMSC_REG_MCU_PLL, 0, 0, TI_DMSC_REG_WKUP_PLLCTRL, 1 },
    [N_MSYS2] = { 0, TI_DMSC_REG_MAIN_PLL, 0, 0, TI_DMSC_REG_MAIN_PLLCTRL,
                  2 },
    [N_USYS2] = { 0, TI_DMSC_REG_MCU_PLL, 0, 0, TI_DMSC_REG_WKUP_PLLCTRL,
                  2 },
    /*
     * Every PLL output a TISCI clock id is named after (TI's clocks page;
     * tools/clk/j784s4-hsdiv-links.py).
     */
#define TI_DMSC_HSDIV_NODES
#include "ti-dmsc-j784s4-hsdiv.c.inc"
#undef TI_DMSC_HSDIV_NODES
};
#define LR(d, c, n, pd) { (d), (c), TI_DMSC_LINK_RATE, (n), (pd) }
#define LUART(d, n) { (d), 0, TI_DMSC_LINK_DIV, N_M1H0, 0, \
                      TI_DMSC_REG_MAIN_MMR, 0x81c0 + 4 * (n), 0, 2 }
#define LMUX(d, c, dom, reg, w, base) { (d), (c), TI_DMSC_LINK_MUX, 0, 0, \
                      TI_DMSC_REG_##dom##_MMR, (reg), 0, (w), (base) }
#define LMCAN(n) LR(245 + (n), 2, N_M0H4, 0), LR(245 + (n), 5, N_HFOSC0, 0)
#define LMUXS(d, c, dom, reg, sh, w, base) { (d), (c), TI_DMSC_LINK_MUX, 0, 0, \
                      TI_DMSC_REG_##dom##_MMR, (reg), (sh), (w), (base) }
#define MMCAN(n) LMUX(245 + (n), 1, MAIN, 0x8480 + 4 * (n), 2, 2)
#define LSYS(d, c, dom, pd) LR((d), (c), N_##dom##SYS, (pd))
#define N_MAINSYS N_MSYS
#define N_WKUPSYS N_USYS
static const TIDmscClkLink j784s4_clk_links[] = {
    /*
     * The TISCI clocks on SYSCLK0 (tools/clk/j784s4-sysclk-links.py):
     * they follow PLLDIV1 after a GOSET, and PLL0's HSDIV0.
     */
#include "ti-dmsc-j784s4-sysclk.c.inc"
    /* UART0-9 FCLK: MAIN PLL1 HSDIV0 / USARTn_CLK_CTRL CLK_DIV + 1 */
    LUART(146, 0), LUART(388, 1), LUART(389, 2), LUART(390, 3),
    LUART(391, 4), LUART(392, 5), LUART(393, 6), LUART(394, 7),
    LUART(395, 8), LUART(396, 9),
    /* I2C0-6 PISYS_CLK: MAIN PLL1 HSDIV0 / 2 (Table 5-35) */
    LR(270, 2, N_M1H0, 2), LR(271, 2, N_M1H0, 2), LR(272, 2, N_M1H0, 2),
    LR(273, 2, N_M1H0, 2), LR(274, 2, N_M1H0, 2), LR(275, 2, N_M1H0, 2),
    LR(276, 2, N_M1H0, 2),
    /* MCSPI0-7 CLKSPIREF: MAIN PLL0 HSDIV5 (50 MHz) */
    LR(376, 0, N_M0H5, 0), LR(377, 0, N_M0H5, 0), LR(378, 0, N_M0H5, 0),
    LR(379, 0, N_M0H5, 0), LR(380, 0, N_M0H5, 0), LR(381, 0, N_M0H5, 0),
    LR(382, 0, N_M0H5, 0), LR(383, 0, N_M0H5, 0),
    /* CPSW9G CPPI (MDIO fck): MAIN PLL1 HSDIV1; MCU_CPSW0: MCU_SYSCLK0 / 3 */
    LR(64, 0, N_M1H1, 0), LR(63, 0, N_USYS, 3),
    /* mux parents */
    LR(140, 3, N_M0H2, 0), LR(140, 4, N_M1H2, 0), LR(140, 6, N_M3H2, 0),
    LR(141, 5, N_M0H2, 0), LR(141, 6, N_M1H2, 0), LR(141, 8, N_M3H2, 0),
    LR(161, 8, N_U1H4, 0), LR(161, 9, N_U2H4, 0),
    LR(61, 1, N_M3H1, 0), LR(61, 2, N_M0H6, 0), LR(61, 15, N_U2H1, 0),
    LR(61, 16, N_MSYS, 0),
    LR(62, 4, N_M3H1, 0), LR(62, 5, N_M0H6, 0), LR(62, 18, N_U2H1, 0),
    LR(64, 4, N_M3H1, 0), LR(64, 5, N_M0H6, 0), LR(64, 18, N_U2H1, 0),
    /*
     * main_cpts RCLK 282/0: sheet 76 NAVSS_CLKSEL CPTS_CLKSEL (l.11722)
     * values 0, 1 are MAIN_PLL3_HSDIV1, MAIN_PLL0_HSDIV6 (TISCI parents
     * 1, 2), values 2, 3 the MCU_CPTS_REF_CLK and CPTS_RFT_CLK pins
     * (parents 3, 4, no rate); TISCI has no parent for values 4-15.
     */
    LR(282, 1, N_M3H1, 0), LR(282, 2, N_M0H6, 0),
    /*
     * MCU_CPSW0 CPTS_RFT_CLK 63/3: sheet 76 MCU_ENET_CLKSEL CPTS_CLKSEL
     * values 0, 1, 14 are MAIN_PLL3_HSDIV1, MAIN_PLL0_HSDIV6,
     * MCU_PLL2_HSDIV1 (TISCI parents 4, 5, 18) and 15 (the reset) is
     * "MCU_SYSCLK0 / 2" (parent 19, K3_PLL_CTRL_WRAP_WKUP_0_CHIP_DIV1_
     * CLK_CLK2; Table 5-35 l.391 calls it POST_CLK_MUX.OUT0): 500 MHz,
     * not the 1 GHz the generated table's chip_div1 rule gives it.
     */
    LR(63, 4, N_M3H1, 0), LR(63, 5, N_M0H6, 0), LR(63, 18, N_U2H1, 0),
    /* HW-VERIFY(clk): MCU_ENET_CLKSEL CPTS_CLKSEL value Fh (the reset value; TISCI parent 19 of MCU_CPSW0 CPTS_RFT_CLK 63/3, K3_PLL_CTRL_WRAP_WKUP_0_CHIP_DIV1_CLK_CLK2) is MCU_SYSCLK0 / 2 = 500 MHz, and parent 2 of MCU_R5FSS0_CORE0 CPU_CLK 346/0 (the same name with CLK3) is MCU_SYSCLK0 / 3 = 333 MHz: the number after CLK in the TISCI name is a divider; TI: sheet 76 MCU_ENET_CLKSEL names value Fh MCU_SYSCLK0 / 2, TRM SPRUJ52E Table 5-35 calls that source POST_CLK_MUX.OUT0 and gives no rate for it; that TISCI's CLK<n> suffix is this divider is a reading; check: after boot read MCU_ENET_CLKSEL at 0x40F08050 (bits 11:8 = Fh) and GET_FREQ (0x010e) dev 63 clk 3 (k3conf dump clock 63): 500000000 means the model is right, 1000000000 that the suffix is no divider */
    LR(63, 19, N_USYS, 2),
    /*
     * MCU_TIMER0-9_CLKSEL value 1: sheet 76 (l.50462,
     * 50507, 50552, 50597, 50642) "MCU_SYSCLK0 / 4", 250 MHz; TISCI parent
     * 4 of the even timers' TCLK (K3_PLL_CTRL_WRAP_WKUP_0_CHIP_DIV1_CLK_
     * CLK4) and parent 2 of the odd ones' _VD muxes 417-421. TRM Table
     * 5-35 l.658 gives POST_CLK_MUX.OUT0 with divider 1, and no rate for
     * POST_CLK_MUX.OUT0 (searched: it appears only in that table), so the
     * sheet's / 4 is that output's own division, as for 63/19's / 2.
     * MCU_SYSCLK0 is WKUP_PLLCTRL0's SYSCLKOUT / PLLDIV1 (N_USYS).
     */
    /* HW-VERIFY(clk): MCU_TIMERn_CLKSEL value 1 (TISCI parent 4 of the even MCU timers' TIMER_TCLK_CLK, K3_PLL_CTRL_WRAP_WKUP_0_CHIP_DIV1_CLK_CLK4; parent 2 of the _VD muxes 417-421) is MCU_SYSCLK0 / 4 = 250 MHz; TI: ambiguous: sheet 76 MCU_TIMER0_CLKSEL names value 1 "MCU_SYSCLK0 / 4", TRM SPRUJ52E Table 5-35 gives POST_CLK_MUX.OUT0 with divider 1 and no rate; check: SET_CLOCK_PARENT (0x0102) dev 35 clk 2 parent 4 then GET_FREQ (0x010e) 35/2 (k3conf dump clock 35), expect 250000000; or select value 1 at MCU_TIMER0_CLKSEL 0x40F08100 and run MCU_TIMER0 against a timer on HFOSC0: 250 MHz, not 1 GHz */
    LR(35, 4, N_USYS, 4), LR(118, 4, N_USYS, 4), LR(120, 4, N_USYS, 4),
    LR(122, 4, N_USYS, 4), LR(124, 4, N_USYS, 4),
    LR(417, 2, N_USYS, 4), LR(418, 2, N_USYS, 4), LR(419, 2, N_USYS, 4),
    LR(420, 2, N_USYS, 4), LR(421, 2, N_USYS, 4),
    /* GPMC parents 2-3 and MCU_CLKOUT0's 175-176: HSDIV / the suffix */
    LR(169, 2, N_M2H1, 6), LR(169, 3, N_M2H1, 4),
    LR(157, 175, N_U2H0, 5), LR(157, 176, N_U2H0, 10),
    LMCAN(0), LMCAN(1), LMCAN(2), LMCAN(3), LMCAN(4), LMCAN(5), LMCAN(6),
    LMCAN(7), LMCAN(8), LMCAN(9), LMCAN(10), LMCAN(11), LMCAN(12),
    LMCAN(13), LMCAN(14), LMCAN(15), LMCAN(16), LMCAN(17),
    LR(263, 2, N_U2H3, 0), LR(263, 4, N_U1H2, 0), LR(263, 5, N_HFOSC0, 0),
    LR(264, 2, N_U2H3, 0), LR(264, 4, N_U1H2, 0), LR(264, 5, N_HFOSC0, 0),
    /*
     * Every TISCI clock id named as a PLL HSDIV or VCO output (TI's clocks
     * page; tools/clk/j784s4-hsdiv-links.py): its rate is that output's,
     * computed from the PLL's registers. A clock linked by hand above
     * keeps that link (the DMSC drops the later duplicate).
     * HW-VERIFY(clk): a TISCI parent named ..._HSDIVOUT<h>_CLK<n> runs at that HSDIV output / n; TI: clocks page names only, sheet 76 names two such sources "/ n"; check: GET_FREQ 169/2 and 169/3 (GPMC parents, MAIN PLL2 HSDIV1 _CLK6/_CLK4) against HSDIV_CTRL1 0x00682084
     */
#define TI_DMSC_HSDIV_LINKS
#include "ti-dmsc-j784s4-hsdiv.c.inc"
#undef TI_DMSC_HSDIV_LINKS
    /* the muxes: CTRL_MMR selects */
    LMUX(140, 2, MAIN, 0x80b0, 2, 3), LMUX(141, 4, MAIN, 0x80b4, 2, 5),
    LMUX(161, 7, MCU, 0x8030, 1, 8), LMUX(61, 0, MAIN, 0x8030, 4, 1),
    LMUX(62, 3, MAIN, 0x8094, 4, 4), LMUX(64, 3, MAIN, 0x8090, 4, 4),
    LMUX(282, 0, MAIN, 0x8098, 4, 1),
    { 63, 3, TI_DMSC_LINK_MUX, 0, 0, TI_DMSC_REG_MCU_MMR, 0x8050, 8, 4, 4 },
    /* HW-VERIFY(clk): MCANn_CLKSEL[1:0] value v (CTRL_MMR0 0x00108480 + 4n, n = 0-17) is TISCI parent 2 + v of MCANn's MCANSS_CCLK_CLK mux (device 245 + n, clock 1), and MCU_MCAN0/1_CLKSEL (0x40F08020, 0x40F08024) the same for devices 263 and 264: value 0 is MAIN PLL0 HSDIV4 (MCU: MCU PLL2 HSDIV3), value 3 HFOSC0; TI: TRM SPRUJ52E Table 5-35 gives the sources per Mux Value and TISCI clocks names the parents; the pairing is by name and order (no TI table pairs a select value with a TISCI parent id); check: with MCAN0 off SET_CLOCK_PARENT (0x0102) dev 245 clk 1 parent 5, then devmem2 0x00108480 w: 3 means the model is right; the other way, unlock CTRL_MMR0 partition 2 (0x00109008 = 0x68ef3490, 0x0010900c = 0xd172bc5a), write 3 there and GET_CLOCK_PARENT (0x0103) 245/1: 5 */
    MMCAN(0), MMCAN(1), MMCAN(2), MMCAN(3), MMCAN(4), MMCAN(5), MMCAN(6),
    MMCAN(7), MMCAN(8), MMCAN(9), MMCAN(10), MMCAN(11), MMCAN(12),
    MMCAN(13), MMCAN(14), MMCAN(15), MMCAN(16), MMCAN(17),
    LMUX(263, 1, MCU, 0x8020, 2, 2), LMUX(264, 1, MCU, 0x8024, 2, 2),
    /*
     * Selects whose Table 5-35 rows the generator's port match misses, by
     * name from sheet 76 and TISCI's parent order: GPMC_CLKSEL[1:0]
     * (l.11818: values 0-3 are parents 1-4), MCU_OSPIn_CLKSEL CLK_SEL bit
     * 0 (RCLK, parents 8-9) and LOOPCLK_SEL bit 4 (ICLK: DQS pin, OCLK,
     * parents 3-4; U-Boot clk-data.c mcu_ospi*_iclk_sel), MCU_USART_CLKSEL
     * bit 0 (MCU_UART0 FCLK, parents 1-2), MCU_CLKOUT0_CTRL CLK_SEL bit 0
     * (RGMII_MHZ_50_CLK, / 2: parents 175-176), MCU_R5_CORE0_CLKSEL bit 0
     * (MCU_SYSCLK0, / 3: parents 1-2), SERDESn_CLKSEL CORE_REFCLK_SEL[1:0]
     * (HFOSC0, HFOSC1, MAIN PLL3 HSDIV4, MAIN PLL2 HSDIV4: parents 7-10).
     */
    /* HW-VERIFY(clk): for the muxes TRM Table 5-35's port match misses, CTRL_MMR select value v is TISCI parent (first parent + v) in list order: GPMC_CLKSEL[1:0] parents 1-4 of 169/0, MCU_OSPIn_CLKSEL bit 0 parents 8-9 of 161/7 and 162/7 and LOOPCLK_SEL bit 4 parents 3-4 of 161/2 and 162/2, MCU_USART_CLKSEL bit 0 parents 1-2 of 149/0, MCU_CLKOUT0_CTRL bit 0 parents 175-176 of 157/174, MCU_R5_CORE0_CLKSEL bit 0 parents 1-2 of 346/0, SERDESn_CLKSEL[1:0] parents 7-10 of 404-407/6; TI: sheet 76 names each value's source and TISCI clocks names each parent; the pairing is by name (no TI table gives it); check: for each mux SET_CLOCK_PARENT (0x0102) to a non-default parent on a device that is off, then read the select (GPMC_CLKSEL 0x001080D0, MCU_OSPI0_CLKSEL 0x40F08030, MCU_OSPI1 0x40F08034, MCU_USART_CLKSEL 0x40F081C0, MCU_CLKOUT0_CTRL 0x40F08010, MCU_R5_CORE0_CLKSEL 0x40F08080, SERDES0_CLKSEL 0x00108400): the field must equal parent minus the first parent */
    LMUX(169, 0, MAIN, 0x80d0, 2, 1),
    LMUX(162, 7, MCU, 0x8034, 1, 8),
    LMUXS(161, 2, MCU, 0x8030, 4, 1, 3), LMUXS(162, 2, MCU, 0x8034, 4, 1, 3),
    LMUX(149, 0, MCU, 0x81c0, 1, 1), LMUX(157, 174, MCU, 0x8010, 1, 175),
    LMUX(346, 0, MCU, 0x8080, 1, 1),
    LMUX(404, 6, MAIN, 0x8400, 2, 7), LMUX(405, 6, MAIN, 0x8410, 2, 7),
    LMUX(406, 6, MAIN, 0x8420, 2, 7), LMUX(407, 6, MAIN, 0x8440, 2, 7),
    /*
     * CTRL_MMR clock selects of TRM 5.1 that Table 5-35 does not name (or
     * names with a source that differs from TISCI's: UFS0), linked by the
     * sheet 76 field's value list against TISCI's parent order, each
     * checked value by value (a value TISCI has no parent for, "0" in the
     * sheet, leaves the mux as it is, as for the generated links):
     * OBSCLK0_CTRL CLK_SEL[4:0] (OBSCLK0 pin, BOARD0 OBSCLK0_IN 157/247,
     * parents 248-279; sheet values 10, 11, 15, 18, 23, 24 are "0"),
     * MCU_OBSCLK_CTRL OUT_MUX_SEL bit 24 (MCU_OBSCLK0_IN 157/191: the
     * divider's output, HFOSC0), AUDIO_REFCLKn_CTRL CLK_SEL[4:0]
     * (AUDIO_EXT_REFCLKn_IN 157/0, 157/34: McASP AHCLKR 0-4, AHCLKX
     * 12-16, ATCLK 24-27, MAIN PLL4 HSDIV2 28), MCASPn_AHCLKSEL AHCLKR_SEL
     * [3:0] and AHCLKX_SEL [11:8] (MCASPn AHCLKR_PIN /15, AHCLKX_PIN /33:
     * HFOSC1, HFOSC0, AUDIO_EXT_REFCLK0/1, ATCLK0-3 at 8-11), UFS0_CLKSEL
     * MCLK_SEL[1:0] (UFS0 UFSHCI_MCLK_CLK 387/3), VPAC_CLKSEL bit 0 (both
     * VPACs' MAIN_CLK 399/1 and 400/1: MAIN PLL25 HSDIV1, MAIN PLL2
     * HSDIV1), DSS_DISPC0_CLKSEL1 DPI1_PCLK[1:0] (218/5), CLKSEL2
     * DPI2_PCLK bit 0 (218/10 and 218/14: PLL16, PLL17 HSDIV0), CLKSEL3
     * DPI3_PCLK[2:0] (218/18, values 0-4).
     */
    /* HW-VERIFY(clk): these CTRL_MMR selects are TISCI's muxes with value v the parent (first parent + v): OBSCLK0_CTRL[4:0] of 157/247 (first 248), MCU_OBSCLK_CTRL[24] of 157/191 (192), AUDIO_REFCLK0/1_CTRL[4:0] of 157/0 (1) and 157/34 (35), MCASPn_AHCLKSEL[3:0] of 265+n/15 (16) and [11:8] of 265+n/33 (34), UFS0_CLKSEL[1:0] of 387/3 (4), VPAC_CLKSEL[0] of 399/1 and 400/1 (2), DSS_DISPC0_CLKSEL1[1:0] of 218/5 (6), CLKSEL2[0] of 218/10 (11) and 218/14 (15), CLKSEL3[2:0] of 218/18 (19); TI: sheet 76 gives each value's source and TISCI clocks.html each parent's name, they agree value by value (UFS0 value 3: sheet "EXT_REFCLK0 (pin)", Table 5-35 and TISCI EXT_REFCLK1), no TI table pairs them; check: per mux SET_CLOCK_PARENT (0x0102) to a second parent with the device off, then read the select (OBSCLK0_CTRL 0x00108000, MCU_OBSCLK_CTRL 0x43008000, AUDIO_REFCLK1_CTRL 0x001082E4: Linux's k3-j784s4-j742s2-main-common.dtsi assigns 157/34 parent 63, expect CLK_SEL 1Ch after boot, MCASP0_AHCLKSEL 0x00108240, UFS0_CLKSEL 0x001080C0: the dtsi's 387/3 parent 6 gives 2, VPAC_CLKSEL 0x001080F0, DSS_DISPC0_CLKSEL1-3 0x00108324-0x0010832C) */
    /* HW-VERIFY(clk): the TISCI rate of OBSCLK0_IN is the selected source's, not divided by OBSCLK0_CTRL CLK_DIV + 1 (the mux link carries no divider; MCU_OBSCLK0_IN's parent MCU_OBSCLK_DIV_OUT0 does follow MCU_OBSCLK_CTRL's loaded CLK_DIV); TI: sheet 76 says the pin gets the source / (CLK_DIV + 1), TISCI clocks.html gives OBSCLK0_IN no divider; check: GET_FREQ (0x010e) 157/247 after setting OBSCLK0_CTRL CLK_DIV 1 with CLK_DIV_LD, and scope the OBSCLK0 pin */
    /* HW-VERIFY(clk): VPAC_CLKSEL is one select for both VPAC0 and VPAC1 MAIN_CLK (a SET_CLOCK_PARENT of 399/1 also moves 400/1); TI: sheet 76 "VPAC clock selection", one register, TISCI has a mux per VPAC; check: SET_CLOCK_PARENT 399/1 parent 3, then GET_CLOCK_PARENT (0x0103) 400/1: 3 means one select */
    /* HW-VERIFY(clk): DPI lane 2's third source (TISCI 218/10 and 218/14 parent 13 / 17, DPI0_EXT_CLKSEL_OUT0) comes only from DSS_DISPC0_CLKSEL3 values 6-7, and CLKSEL3 values 5-7 (lane 3 on MAIN_PLL19 / EXTPCLKIN, with lane 0 = lane 1 for 5 and 7, lane 2 for 6 and 7) are not modelled: such a write leaves 218/2, 218/10, 218/14, 218/18 as they are, and SET_CLOCK_PARENT 218/10 parent 13 writes CLKSEL2 0 (parent 11); TI: sheet 76 DSS_DISPC0_CLKSEL3 notes that values 3'b1x1 move the DPI lane 0 pixel clock source too and values 3'b11x that of DPI lane 2, TISCI gives 218/18 five parents; check: write CLKSEL3 0x0010832C = 7 and GET_CLOCK_PARENT 218/2, 218/10, 218/18 */
    LMUX(157, 247, MAIN, 0x8000, 5, 248),
    /* MCU_OBSCLK_DIV_OUT0: / MCU_OBSCLK_CTRL CLK_DIV (bits 11:8) + 1 */
    { 157, 192, TI_DMSC_LINK_DIV, N_UOBS, 0, TI_DMSC_REG_WKUP_MMR, 0x8000,
      8, 4 },
    LMUXS(157, 191, WKUP, 0x8000, 24, 1, 192),
    LMUX(157, 0, MAIN, 0x82e0, 5, 1),
    LMUX(157, 34, MAIN, 0x82e4, 5, 35),
#define MAHCLK(n) LMUXS(265 + (n), 15, MAIN, 0x8240 + 4 * (n), 0, 4, 16), \
                  LMUXS(265 + (n), 33, MAIN, 0x8240 + 4 * (n), 8, 4, 34)
    MAHCLK(0), MAHCLK(1), MAHCLK(2), MAHCLK(3), MAHCLK(4),
#undef MAHCLK
    LMUX(387, 3, MAIN, 0x80c0, 2, 4),
    LMUX(399, 1, MAIN, 0x80f0, 1, 2),
    LMUX(400, 1, MAIN, 0x80f0, 1, 2),
    LMUX(218, 5, MAIN, 0x8324, 2, 6),
    LMUX(218, 10, MAIN, 0x8328, 1, 11),
    LMUX(218, 14, MAIN, 0x8328, 1, 15),
    LMUX(218, 18, MAIN, 0x832c, 3, 19),
    /*
     * The other TISCI muxes whose TRM Table 5-35 rows name a CTRL_MMR
     * CLKSEL (tools/clk/j784s4-mux-links.py, which also checks the hand
     * links above against TI's tables).
     */
#include "ti-dmsc-j784s4-mux.c.inc"
};

/*
 * TI's R5 SPL (U-Boot 11.02.18 k3-j784s4-r5.dtsi l.24-26, the A72's
 * remoteproc): GTC_CLK 61/0 to parent 2 (MAIN PLL0 HSDIV6, GTC_CLKSEL 1)
 * at 200 MHz, which its clk-k3 reaches with HSDIV6 / 5 (1000 MHz / 5).
 */
/* HW-VERIFY(clk): once TI's R5 SPL has run, GTC_CLKSEL reads 1 (MAIN_PLL0_HSDIV6_CLKOUT), MAIN PLL0 HSDIV6 divides by 5 and the GTC clock (TISCI 61/0, CNTFRQ) is 200 MHz; the model puts this state in place itself when no SPL runs (-kernel, tispl=); TI: sheet 76 gives GTC_CLKSEL reset 0 (MAIN_PLL3_HSDIV1_CLKOUT); the 200 MHz is TI U-Boot 11.02.18 k3-j784s4-r5.dtsi l.24-26 (clk-k3 register writes), while TISCI's pll_data default for HSDIV6 would give 250 MHz; check: at the U-Boot or Linux prompt read 0x00108030 (GTC_CLKSEL: expect 1), 0x00680098 (MAIN PLL0 HSDIV_CTRL6: expect 0x8004) and GET_FREQ dev 61 clk 0 (k3conf dump clock 61: 200000000); Linux's "arch_timer: cp15 timer(s) running at 200.00MHz" agrees */
static const TIDmscClkSpl j784s4_clk_spl[] = {
    { 61, 0, 2, 200000000 },
};

/*
 * The board's clocks into the SoC, BOARD0's clock outputs (TI's clocks
 * page; tools/clk/j784s4-hsdiv-links.py), and the mux parents they are.
 */
#define LB(bd, bc, d, c) { (bd), (bc), (d), (c) }
static const TIDmscClkBoard j784s4_clk_board[] = {
#define TI_DMSC_BOARD_LINKS
#include "ti-dmsc-j784s4-hsdiv.c.inc"
#undef TI_DMSC_BOARD_LINKS
};

const TIDmscClkMap ti_dmsc_j784s4_clk = {
    .outs = j784s4_clk_outs,
    .num_outs = ARRAY_SIZE(j784s4_clk_outs),
    .sels = j784s4_clksels,
    .num_sels = ARRAY_SIZE(j784s4_clksels),
    .nodes = j784s4_clk_nodes,
    .num_nodes = ARRAY_SIZE(j784s4_clk_nodes),
    .links = j784s4_clk_links,
    .num_links = ARRAY_SIZE(j784s4_clk_links),
    .pll_ref_hz = 19200000,
    /*
     * The PLL reference selects, WKUP_CTRL_MMR0 (sheet 76): MAIN_PLLn_CLKSEL
     * (0x8080 + 4n) CLK_SEL bit 0, HFOSC0 / HFOSC1 (TRM Table 5-35 l.3206,
     * MAIN_PLLCTRL_0 PLL_REFCLK_CLK as MAIN_PLL0_CLKSEL l.3336). HFOSC1 is
     * a board input TI's tables give no rate for (TISCI
     * BOARD_0_HFOSC1_CLK_OUT, 0 Hz here): a MAIN PLL on it stops; the
     * select's write is logged under -d unimp.
     * MCU_PLL_CLKSEL (0x8050) bit 8 CLKLOSS_SWTCH_EN is no select: TRM
     * SPRUJ52E 5.4.7.2, Figure 5-14, Table 5-41 and the sheet make it the
     * enable of the switch to CLK_12M_RC (12.5 MHz, TISCI RCOSC_12P5M)
     * when HFOSC0 stops; Table 5-35 (l.302, l.593-601) lists it as a
     * plain mux "1 = CLK_12M_RC", which the field's name and the three
     * other places contradict.
     * Warm-reset bypass (TRM 5.3.8, Table 5-33; the sheet's CLKSEL bits
     * 31 BYPASS_SW_OVRD and 23 BYP_WARM_RST): both set hold MCU PLL0-2
     * and MAIN PLL0, 4-9, 12, 14, 25-28 in bypass; MAIN PLL1-3, 16, 17
     * and 19 are "reset isolated", the bits do nothing there.
     */
    .ref_dom = TI_DMSC_REG_WKUP_MMR,
    .main_ref_reg = 0x8080,
    .mcu_ref_reg = 0x8050,
    .mcu_ref_shift = 8,
    .mcu_ref_loss_switch = true,
    .main_ref1_hz = 0,
    .mcu_ref1_hz = 12500000,
    .hfosc1_ctrl = 0x8014,     /* WKUP_CTRL_MMR0 HFOSC1_CTRL */
    /*
     * MAIN_PLL4_CLKSEL (0x8090) bit 4 XREF_SEL: TRM SPRUJ52E 5.4.8.3.2,
     * Table 5-43 and sheet 76: 0 the reference CLK_SEL picks, 1
     * EXT_REFCLK1 from the pins (TISCI BOARD0 157/99 EXT_REFCLK1_OUT; its
     * rate read from a parent option named after it, TIMER8's 105/9).
     */
    .xref_pll = 4,
    .xref_shift = 4,
    .xref_dev = 105,
    .xref_clk = 9,
    .warm_byp_bits = (1u << 31) | (1u << 23),
    .warm_byp_main = 0x1e0053f1,    /* 0, 4-9, 12, 14, 25-28 */
    .spl = j784s4_clk_spl,
    .num_spl = ARRAY_SIZE(j784s4_clk_spl),
    .board = j784s4_clk_board,
    .num_board = ARRAY_SIZE(j784s4_clk_board),
    /* the GTC follows GTC_CLK (output 61/0): no fixed-rate counter */
};
