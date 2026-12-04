/*
 * QTest for the TI K3 PLL_CFG and PSC models on the J784S4 machine, the
 * sequences TI U-Boot 11.02.18's clk-k3-pll.c and ti-power-domain.c run.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define MCU_PLL     0x40d00000
#define MAIN_PLL    0x00680000
#define WKUP_PSC    0x42000000
#define MAIN_PSC    0x00400000

static void test_pll(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    uint32_t p1 = MCU_PLL + 0x1000;

    /* Reset values (TRM workbook), CFG per PLL. */
    g_assert_cmphex(qtest_readl(qts, MCU_PLL + 0x00), ==, 0x61801001);
    g_assert_cmphex(qtest_readl(qts, MCU_PLL + 0x08), ==, 0x00030801);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x08), ==, 0x001f0801);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL + 0x08), ==, 0x01ff0801);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL + 28 * 0x1000 + 0x08), ==,
                    0x00010801);
    /*
     * CTRL: a PLL the firmware starts is out of bypass with PLL_EN (MCU
     * PLL1, j784s4_pll_init_values()); one it leaves keeps the workbook's
     * reset, BYPASS_EN set: its outputs are FREF (since all 22 PLLs of
     * TISCI pll_data are programmed, none is left: MAIN PLL28, DDR,
     * M 111 + FRAC, is started too). DSM_EN
     * and DAC_EN only with a fractional M (TI U-Boot clk-k3-pll.c on a
     * FRACF PLL): MCU PLL1 M 125 integer, MCU PLL0 104 + FRAC.
     */
    g_assert_cmphex(qtest_readl(qts, p1 + 0x20), ==, 0x00018010);
    g_assert_cmphex(qtest_readl(qts, MCU_PLL + 0x20), ==, 0x00018013);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL + 28 * 0x1000 + 0x20), ==,
                    0x00018013);
    /*
     * Frequency, divider and HSDIV resets: TI TISCI 12.02.03 pll_data
     * (the state the ROM and DMSC firmware leave): MCU PLL1 M 125, M2 1,
     * HSDIV0 /6; MCU PLL0 M 104 + 2796203/2^24; MAIN PLL1 HSDIV0 /10.
     */
    g_assert_cmphex(qtest_readl(qts, p1 + 0x30), ==, 125);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x38), ==, 0x01010001);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x80), ==, 0x8005);
    g_assert_cmphex(qtest_readl(qts, MCU_PLL + 0x30), ==, 104);
    g_assert_cmphex(qtest_readl(qts, MCU_PLL + 0x34), ==, 2796203);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL + 0x1080), ==, 0x8009);

    /* Locked: a write is dropped. */
    qtest_writel(qts, p1 + 0x30, 0x64);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x30), ==, 125);

    /* KICK0 then KICK1 unlocks; KEY0 bit 0 shows it. */
    qtest_writel(qts, p1 + 0x10, 0x68ef3490);
    qtest_writel(qts, p1 + 0x14, 0xd172bc5a);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x10), ==, 0x68ef3491);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x24), ==, 1); /* started */
    qtest_writel(qts, p1 + 0x30, 0x64);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x30), ==, 0x64);
    /*
     * A new M while running: LOCK low until 128 FPFD cycles pass (TRM
     * 5.4.8.4.1.2.2; FREF 19.2 MHz, REF_DIV 1: 6.67 us); the same value
     * again is no change.
     */
    g_assert_cmphex(qtest_readl(qts, p1 + 0x24), ==, 0);
    qtest_clock_step(qts, 6600);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x24), ==, 0);
    qtest_clock_step(qts, 100);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x24), ==, 1);
    qtest_writel(qts, p1 + 0x30, 0x64);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x24), ==, 1);

    /* HSDIV clock-out enable on a present divider (4), none on 5. */
    qtest_writel(qts, p1 + 0x90, 0x8000);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x90), ==, 0x8000);
    qtest_writel(qts, p1 + 0x94, 0x8000);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x94), ==, 0);

    /*
     * PLL_EN: STAT.LOCK 128 FPFD cycles later (REF_DIV 2 here: 13.3 us);
     * CAL_EN with it: CAL_STAT.CAL_LOCK in integer mode only; in
     * fractional mode (CTRL.DSM_EN) no calibration, CAL_LOCK stays 0
     * (TRM 5.4.8.10.1.3.1).
     */
    qtest_writel(qts, p1 + 0x20, 0x80010011);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x24), ==, 0);
    qtest_writel(qts, p1 + 0x38, 0x01010002);
    qtest_writel(qts, p1 + 0x20, 0x80018013);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x24), ==, 0);
    qtest_clock_step(qts, 13300);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x24), ==, 0);
    qtest_clock_step(qts, 100);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x24), ==, 1);
    qtest_writel(qts, p1 + 0x38, 0x01010001);
    qtest_clock_step(qts, 6700);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x24), ==, 1);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x64), ==, 0);
    qtest_writel(qts, p1 + 0x60, 0x80120000);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x64), ==, 0);
    qtest_writel(qts, p1 + 0x20, 0x80018011);
    qtest_clock_step(qts, 20000);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x24), ==, 1);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x64), ==, 0x80000000);
    qtest_writel(qts, p1 + 0x20, 0x80018013);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x64), ==, 0);
    qtest_writel(qts, p1 + 0x20, 0x80018011);
    qtest_clock_step(qts, 20000);
    qtest_writel(qts, p1 + 0x60, 0x00120000);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x64), ==, 0);

    /* A wrong KICK0 locks again. */
    qtest_writel(qts, p1 + 0x10, 0);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x10), ==, 0);
    qtest_writel(qts, p1 + 0x30, 0x20);
    g_assert_cmphex(qtest_readl(qts, p1 + 0x30), ==, 0x64);
    qtest_quit(qts);
}

static void test_psc(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    g_assert_cmphex(qtest_readl(qts, WKUP_PSC), ==, 0x44820200);
    /*
     * Reset values, register workbook J784S4_Registers_Public_20250808
     * sheets 222 (MAIN) and 223 (WKUP): MDSTAT_j and MDCTL_j 0h, every
     * field, so LRSTZ (bit 8 of both: local reset asserted) and
     * LRSTDONE (MDSTAT bit 9) are 0. Except LPSC 0 of both, the always-on
     * LPSC_wkup_alwayson / LPSC_main_alwayson (TRM SPRUJ52E Tables 5-13,
     * 5-11; ti-k3-psc "alwayson"): Enable, MDSTAT 1E03h, MDCTL 3. And
     * MAIN LPSC 80 (A72SS0_CORE0): this machine (no MCU R5F) runs A72
     * core 0 from reset, and a core's LPSC follows the core (the DMSC,
     * hw/misc/ti-dmsc.c ti_dmsc_psc_follow_core()): Enable, LRSTZ 0.
     */
    for (int m = 0; m < 128; m++) {
        uint32_t st = m ? 0 : 0x1e03, ctl = m ? 0 : 3;

        if (m < 22) {
            g_assert_cmphex(qtest_readl(qts, WKUP_PSC + 0x800 + m * 4), ==,
                            st);
            g_assert_cmphex(qtest_readl(qts, WKUP_PSC + 0xa00 + m * 4), ==,
                            ctl);
        }
        if (m == 80) {
            st = 0x1e03;
            ctl = 3;
        }
        g_assert_cmphex(qtest_readl(qts, MAIN_PSC + 0x800 + m * 4), ==, st);
        g_assert_cmphex(qtest_readl(qts, MAIN_PSC + 0xa00 + m * 4), ==, ctl);
    }
    /* ti_pd_get, ti_lpsc_transition(ENABLE): PDCTL, MDCTL, GO, wait. */
    /* LPSC 9 is in domain 0, LPSC 43 in 1 (TRM Table 5-11, dev-data.c) */
    qtest_writel(qts, MAIN_PSC + 0x300 + 0 * 4, 1);
    qtest_writel(qts, MAIN_PSC + 0xa00 + 9 * 4, 0x103);
    qtest_writel(qts, MAIN_PSC + 0xa00 + 43 * 4, 0x103);
    g_assert_cmphex(qtest_readl(qts, MAIN_PSC + 0x800 + 9 * 4), ==, 0);
    qtest_writel(qts, MAIN_PSC + 0x120, 1u << 0);
    g_assert_cmphex(qtest_readl(qts, MAIN_PSC + 0x128), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN_PSC + 0x200 + 0 * 4), ==, 0x301);
    g_assert_cmphex(qtest_readl(qts, MAIN_PSC + 0x800 + 9 * 4), ==, 0x1f03);
    /* a GO moves only the LPSCs of its domains: 43 waits for domain 1 */
    g_assert_cmphex(qtest_readl(qts, MAIN_PSC + 0x800 + 43 * 4), ==, 0);
    qtest_writel(qts, MAIN_PSC + 0x300 + 1 * 4, 1);
    qtest_writel(qts, MAIN_PSC + 0x120, 1u << 1);
    g_assert_cmphex(qtest_readl(qts, MAIN_PSC + 0x200 + 1 * 4), ==, 0x301);
    g_assert_cmphex(qtest_readl(qts, MAIN_PSC + 0x800 + 43 * 4), ==, 0x1f03);
    /* SWRSTDISABLE again: clock and module reset off, not busy. */
    qtest_writel(qts, MAIN_PSC + 0xa00 + 9 * 4, 0);
    qtest_writel(qts, MAIN_PSC + 0x120, 1u << 1);
    g_assert_cmphex(qtest_readl(qts, MAIN_PSC + 0x800 + 9 * 4), ==, 0x1f03);
    qtest_writel(qts, MAIN_PSC + 0x120, 1u << 0);
    g_assert_cmphex(qtest_readl(qts, MAIN_PSC + 0x800 + 9 * 4), ==, 0xa00);
    /* PTCMD_H: domain 38 (bit 6) holds LPSC 120 and 121 */
    qtest_writel(qts, MAIN_PSC + 0xa00 + 120 * 4, 3);
    qtest_writel(qts, MAIN_PSC + 0xa00 + 119 * 4, 3);
    qtest_writel(qts, MAIN_PSC + 0x124, 1u << 6);
    g_assert_cmphex(qtest_readl(qts, MAIN_PSC + 0x800 + 120 * 4), ==, 0x1e03);
    g_assert_cmphex(qtest_readl(qts, MAIN_PSC + 0x800 + 119 * 4), ==, 0);
    qtest_quit(qts);
}

/*
 * MDCFG_j.PWRDOM (bits 20:16) is the LPSC's domain, TRM SPRUJ52E Tables
 * 5-11 (MAIN), 5-12 (BOLTON_PSC0 at 0x00420000) and 5-13 (WKUP); the
 * field is 5 bits, so MAIN domains 32-42 give their low 5 bits (the
 * model's choice). BOLTON_PSC0 has 27 LPSCs: MDCFG/MDCTL 27 is past it.
 */
#define BOLTON_PSC  0x00420000

static void test_psc_domains(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    static const struct { uint32_t base; unsigned lpsc, pd; } t[] = {
        { WKUP_PSC, 18, 0 }, { WKUP_PSC, 19, 1 }, { WKUP_PSC, 21, 1 },
        { MAIN_PSC, 33, 0 }, { MAIN_PSC, 34, 1 }, { MAIN_PSC, 64, 5 },
        { MAIN_PSC, 78, 14 }, { MAIN_PSC, 79, 14 }, { MAIN_PSC, 80, 15 },
        { MAIN_PSC, 81, 16 }, { MAIN_PSC, 109, 31 }, { MAIN_PSC, 110, 0 },
        { MAIN_PSC, 121, 38 & 0x1f }, { MAIN_PSC, 127, 42 & 0x1f },
        { BOLTON_PSC, 7, 0 }, { BOLTON_PSC, 12, 3 }, { BOLTON_PSC, 13, 3 },
        { BOLTON_PSC, 26, 7 },
    };

    for (unsigned i = 0; i < ARRAY_SIZE(t); i++) {
        g_assert_cmphex(qtest_readl(qts, t[i].base + 0x600 + t[i].lpsc * 4),
                        ==, t[i].pd << 16);
    }
    /* U-Boot's psc 1 LPSC 12/13 (emif_data_3/emif_cfg_3), domain 3 */
    qtest_writel(qts, BOLTON_PSC + 0x300 + 3 * 4, 1);
    qtest_writel(qts, BOLTON_PSC + 0xa00 + 12 * 4, 3);
    qtest_writel(qts, BOLTON_PSC + 0xa00 + 13 * 4, 3);
    qtest_writel(qts, BOLTON_PSC + 0x120, 1u << 3);
    g_assert_cmphex(qtest_readl(qts, BOLTON_PSC + 0x800 + 12 * 4), ==, 0x1e03);
    g_assert_cmphex(qtest_readl(qts, BOLTON_PSC + 0x800 + 13 * 4), ==, 0x1e03);
    /* past the 27 LPSCs and 8 domains: unimplemented, read 0 */
    qtest_writel(qts, BOLTON_PSC + 0xa00 + 27 * 4, 3);
    g_assert_cmphex(qtest_readl(qts, BOLTON_PSC + 0xa00 + 27 * 4), ==, 0);
    qtest_writel(qts, BOLTON_PSC + 0x300 + 8 * 4, 1);
    g_assert_cmphex(qtest_readl(qts, BOLTON_PSC + 0x300 + 8 * 4), ==, 0);
    qtest_quit(qts);
}

/*
 * PLL_CFG writable fields (workbook J784S4_Registers_Public_20250808 sheet
 * 220, MCU PLL1 slot): SS_CTRL l.121 (31, 25:18, 15, 4, 0; reset
 * 80000000h), SS_SPREAD l.138 (19:16, 4:0; reset 10001h), CAL_CTRL l.150
 * (31, 20, 18:16, 15, 11:0; reset 20000h): reserved bits read 0.
 */
static void test_pll_masks(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    uint32_t p = MCU_PLL + 0x1000;

    g_assert_cmphex(qtest_readl(qts, p + 0x40), ==, 0x80000000);
    g_assert_cmphex(qtest_readl(qts, p + 0x44), ==, 0x00010001);
    g_assert_cmphex(qtest_readl(qts, p + 0x60), ==, 0x00020000);
    qtest_writel(qts, p + 0x10, 0x68ef3490);
    qtest_writel(qts, p + 0x14, 0xd172bc5a);
    qtest_writel(qts, p + 0x40, 0xffffffff);
    qtest_writel(qts, p + 0x44, 0xffffffff);
    qtest_writel(qts, p + 0x60, 0x7fffffff);
    g_assert_cmphex(qtest_readl(qts, p + 0x40), ==, 0x83fc8011);
    g_assert_cmphex(qtest_readl(qts, p + 0x44), ==, 0x000f001f);
    g_assert_cmphex(qtest_readl(qts, p + 0x60), ==, 0x00178fff);
    qtest_quit(qts);
}

/*
 * CTRL_MMR clock registers stored (sheet 77): resets, R/W masks and the
 * partition 2 proxy copy at + 0x2000 (TRM SPRUJ52E 5.1.2.4).
 */
#define WKUP_CTRL   0x43000000
#define MCU_CTRL    0x40f00000
#define MAIN_CTRL   0x00100000

static void test_clkctl_regs(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    /* WKUP MAIN_PLL0_CLKSEL l.10096: reset 800000h; 31, 23, 0 R/W */
    g_assert_cmphex(qtest_readl(qts, WKUP_CTRL + 0x8080), ==, 0x00800000);
    qtest_writel(qts, WKUP_CTRL + 0x8080, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, WKUP_CTRL + 0x8080), ==, 0x80800001);
    g_assert_cmphex(qtest_readl(qts, WKUP_CTRL + 0xa080), ==, 0x80800001);
    /* WKUP MCU_PLL_CLKSEL: 31, 23, 8 */
    qtest_writel(qts, WKUP_CTRL + 0xa050, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, WKUP_CTRL + 0x8050), ==, 0x80800100);
    /* WKUP_GPIO_CLKSEL 1:0 */
    qtest_writel(qts, WKUP_CTRL + 0x8070, 0xff);
    g_assert_cmphex(qtest_readl(qts, WKUP_CTRL + 0x8070), ==, 0x3);
    /* MCU_CLKOUT0_CTRL: CLK_EN 4, CLK_SEL 0; MCU_USART_CLKSEL 0 */
    qtest_writel(qts, MCU_CTRL + 0x8010, 0xff);
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL + 0x8010), ==, 0x11);
    qtest_writel(qts, MCU_CTRL + 0x81c0, 0xff);
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL + 0xa1c0), ==, 0x1);
    /* MAIN OBSCLK0_CTRL reset 1Dh; AUDIO_REFCLK1_CTRL reset 1Fh */
    g_assert_cmphex(qtest_readl(qts, MAIN_CTRL + 0x8000), ==, 0x1d);
    g_assert_cmphex(qtest_readl(qts, MAIN_CTRL + 0x82e4), ==, 0x1f);
    /* MAIN EMMC1_CLKSEL through its proxy copy */
    g_assert_cmphex(qtest_readl(qts, MAIN_CTRL + 0xa0b4), ==, 0x1);
    qtest_quit(qts);
}

/*
 * WKUP_PLLCTRL0 (0x42010000) and PLLCTRL0 (0x00410000): offsets from TI's
 * TF-A ti_clk_pllctrl.c l.24-29, U-Boot clk-data.c l.297/409/419/420 and
 * TI Linux davinci/pll.c l.34-73; fields from TRM SPRUJ52E Table 5-55.
 */
static void test_pllctrl(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    static const uint64_t base[2] = { 0x42010000, 0x00410000 };

    for (int i = 0; i < 2; i++) {
        uint64_t b = base[i];

        /* resets: PLLCTL PLLENSRC, PLLDIV1 0x8000, PLLDIV2 0, LOCK */
        g_assert_cmphex(qtest_readl(qts, b + 0x000), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + 0x100), ==, 0x20);
        g_assert_cmphex(qtest_readl(qts, b + 0x118), ==, 0x8000);
        g_assert_cmphex(qtest_readl(qts, b + 0x11c), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + 0x138), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + 0x13c), ==, 0x2);
        g_assert_cmphex(qtest_readl(qts, b + 0x140), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + 0x144), ==, 0);

        /* writable bits */
        qtest_writel(qts, b + 0x100, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + 0x100), ==, 0x13b);
        qtest_writel(qts, b + 0x100, 0x20);
        qtest_writel(qts, b + 0x140, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + 0x140), ==, 0x3);

        /* a divider change waits for GOSET 0 -> 1 (DCHANGE) */
        qtest_writel(qts, b + 0x118, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + 0x118), ==, 0x801f);
        qtest_writel(qts, b + 0x11c, 0x8017);
        g_assert_cmphex(qtest_readl(qts, b + 0x144), ==, 0x3);
        qtest_writel(qts, b + 0x138, 1);
        g_assert_cmphex(qtest_readl(qts, b + 0x144), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + 0x138), ==, 1);
        g_assert_cmphex(qtest_readl(qts, b + 0x13c), ==, 0x2);
        /* GOSET still 1: a new ratio stays pending */
        qtest_writel(qts, b + 0x118, 0x8000);
        qtest_writel(qts, b + 0x138, 1);
        g_assert_cmphex(qtest_readl(qts, b + 0x144), ==, 0x1);
        qtest_writel(qts, b + 0x138, 0);
        qtest_writel(qts, b + 0x138, 1);
        g_assert_cmphex(qtest_readl(qts, b + 0x144), ==, 0);

        /* read-only: PLLSTAT, DCHANGE, REVID */
        qtest_writel(qts, b + 0x13c, 0);
        qtest_writel(qts, b + 0x144, 0xffffffff);
        qtest_writel(qts, b + 0x000, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + 0x13c), ==, 0x2);
        g_assert_cmphex(qtest_readl(qts, b + 0x144), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + 0x000), ==, 0);
        /* stub (davinci map, not named by the TRM): stored; SYSTAT RO */
        g_assert_cmphex(qtest_readl(qts, b + 0x110), ==, 0);
        qtest_writel(qts, b + 0x110, 0x1234);
        g_assert_cmphex(qtest_readl(qts, b + 0x110), ==, 0x1234);
        qtest_writel(qts, b + 0x150, 0x1234);
        g_assert_cmphex(qtest_readl(qts, b + 0x150), ==, 0);
        /* outside the map: 0, dropped */
        qtest_writel(qts, b + 0x1f0, 0x1234);
        g_assert_cmphex(qtest_readl(qts, b + 0x1f0), ==, 0);
    }
    /* the two are apart */
    qtest_writel(qts, base[0] + 0x140, 1);
    g_assert_cmphex(qtest_readl(qts, base[1] + 0x140), ==, 0x3);
    qtest_quit(qts);
}

/*
 * Machine psc-gate (hw/arm/ti-j784s4-psc-gate.c): UART2 at 0x02820000
 * (TRM SPRUJ52E Table 2-1) is MAIN PSC0 LPSC 44 in PD 1 (TRM Table 5-11;
 * TISCI device 148), off from reset in a machine with no firmware.
 * MVR (+0x50) reads a non-zero constant, SPR (+0x1c) is a scratch byte.
 */
#define UART2       0x02820000
#define UART2_MVR   (UART2 + 0x50)
#define UART2_SPR   (UART2 + 0x1c)
#define UART2_LPSC  44

static void psc_go_pd1(QTestState *qts, bool pd_on, uint32_t next)
{
    qtest_writel(qts, MAIN_PSC + 0x300 + 1 * 4, pd_on);
    qtest_writel(qts, MAIN_PSC + 0xa00 + UART2_LPSC * 4, next);
    qtest_writel(qts, MAIN_PSC + 0x120, 1u << 1);
    g_assert_cmphex(qtest_readl(qts, MAIN_PSC + 0x800 + UART2_LPSC * 4) &
                    0x3f, ==, next);
}

/* log: the access goes through while the LPSC is off (logged once) */
static void test_psc_gate_log(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off,"
                                 "psc-gate=log");
    uint32_t mvr;

    g_assert_cmphex(qtest_readl(qts, MAIN_PSC + 0x800 + UART2_LPSC * 4),
                    ==, 0);
    mvr = qtest_readl(qts, UART2_MVR);
    g_assert_cmphex(mvr, !=, 0);
    qtest_writel(qts, UART2_SPR, 0x5a);
    g_assert_cmphex(qtest_readl(qts, UART2_SPR), ==, 0x5a);
    /* the same after the first (logged) access, and once it is on */
    g_assert_cmphex(qtest_readl(qts, UART2_MVR), ==, mvr);
    psc_go_pd1(qts, true, 3);
    g_assert_cmphex(qtest_readl(qts, UART2_MVR), ==, mvr);
    qtest_quit(qts);
}

/* on: reads 0 and writes dropped until MDCTL/PTCMD enable it */
static void test_psc_gate_on(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off,"
                                 "psc-gate=on");
    uint32_t mvr;

    g_assert_cmphex(qtest_readl(qts, UART2_MVR), ==, 0);
    qtest_writel(qts, UART2_SPR, 0x5a);
    /* Enable with PD 1 still off (PDSTAT.STATE 0): still gated */
    psc_go_pd1(qts, false, 3);
    g_assert_cmphex(qtest_readl(qts, MAIN_PSC + 0x200 + 1 * 4) & 1, ==, 0);
    g_assert_cmphex(qtest_readl(qts, UART2_MVR), ==, 0);
    /* PD 1 on, LPSC 44 Enable: the device answers; the write was lost */
    psc_go_pd1(qts, true, 3);
    mvr = qtest_readl(qts, UART2_MVR);
    g_assert_cmphex(mvr, !=, 0);
    g_assert_cmphex(qtest_readl(qts, UART2_SPR), ==, 0);
    qtest_writel(qts, UART2_SPR, 0x5a);
    g_assert_cmphex(qtest_readl(qts, UART2_SPR), ==, 0x5a);
    /* Disable (clock off, reset released): gated again */
    psc_go_pd1(qts, true, 2);
    g_assert_cmphex(qtest_readl(qts, UART2_MVR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, UART2_SPR), ==, 0);
    /* the PSC itself is not gated; Enable again: the device as it was */
    g_assert_cmphex(qtest_readl(qts, MAIN_PSC), ==, 0x44820200);
    psc_go_pd1(qts, true, 3);
    g_assert_cmphex(qtest_readl(qts, UART2_MVR), ==, mvr);
    g_assert_cmphex(qtest_readl(qts, UART2_SPR), ==, 0x5a);
    qtest_quit(qts);
}

/*
 * psc-gate=on for the two CPSW2G/CPSW9G instances (TRM SPRUJ52E 5.5.3,
 * 5.5.4; their LPSCs from TRM 5.2.2 Table 5-11): CPSW1 (CPSW2G0) at
 * 0x0C200000 is PD_CPSW2 37 / LPSC 119, CPSW_9XUSS_J7AM0 (CPSW9G0) at
 * 0x0C000000 PD_9GSS 4 / LPSC 63. The NUSS IDVER (+0) reads 0 while the
 * LPSC is off and the CPSW's identity once domain and LPSC are on.
 */
static void psc_go(QTestState *qts, unsigned pd, unsigned lpsc,
                   uint32_t next)
{
    qtest_writel(qts, MAIN_PSC + 0x300 + pd * 4, 1);
    qtest_writel(qts, MAIN_PSC + 0xa00 + lpsc * 4, next);
    qtest_writel(qts, MAIN_PSC + (pd < 32 ? 0x120 : 0x124),
                 1u << (pd % 32));
    g_assert_cmphex(qtest_readl(qts, MAIN_PSC + 0x800 + lpsc * 4) &
                    0x3f, ==, next);
}

static void test_psc_gate_cpsw(void)
{
    static const struct {
        uint64_t base;
        unsigned pd, lpsc;
    } cpsw[] = {
        { 0x0C200000, 37, 119 },        /* CPSW1, CPSW2G0 */
        { 0x0C000000, 4, 63 },          /* CPSW9G0 */
    };
    QTestState *qts = qtest_init("-machine j784s4-evm,psc-gate=on");

    for (int i = 0; i < ARRAY_SIZE(cpsw); i++) {
        g_assert_cmphex(qtest_readl(qts, cpsw[i].base), ==, 0);
        psc_go(qts, cpsw[i].pd, cpsw[i].lpsc, 3);
        g_assert_cmphex(qtest_readl(qts, cpsw[i].base) >> 16, ==, 0x6ba0);
        psc_go(qts, cpsw[i].pd, cpsw[i].lpsc, 2);
        g_assert_cmphex(qtest_readl(qts, cpsw[i].base), ==, 0);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-k3-pll/unlock-lock-hsdiv", test_pll);
    qtest_add_func("/ti-k3-psc/transition", test_psc);
    qtest_add_func("/ti-k3-psc/domains", test_psc_domains);
    qtest_add_func("/ti-k3-psc/gate-log", test_psc_gate_log);
    qtest_add_func("/ti-k3-psc/gate-on", test_psc_gate_on);
    qtest_add_func("/ti-k3-psc/gate-cpsw", test_psc_gate_cpsw);
    qtest_add_func("/ti-k3-pll/masks", test_pll_masks);
    qtest_add_func("/ti-k3-pllctrl/regs", test_pllctrl);
    qtest_add_func("/j784s4-ctrlmmr/clkctl-regs", test_clkctl_regs);
    return g_test_run();
}
