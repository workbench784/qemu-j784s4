/*
 * QTests: J784S4 PLL output behaviours and the eFuse-trimmed oscillator
 * registers, as TI describes them.
 *
 * PLL outputs are counted by a DCC (the SoC's clock comparator, TRM
 * SPRUJ52E 12.10.1) as on a board: Clock0 CLK_12M_RC with COUNT0 at its
 * largest keeps the window open for STEP_NS, COUNT1 counts the PLL
 * output down from SEED (sheet 77 DCC registers); the DCC inputs are
 * those of TRM Table 5-35 (MAIN_DCC_n INPUT1_CLK, DCC_CLKSRC1 values).
 *
 * PLL fields: workbook J784S4_Registers_Public_20250808 sheets 219/220
 * (PLL_CFG CTRL, DIV_CTRL, FREQ_CTRL0/1, HSDIV_CTRLk); TRM 5.4.8.4.1
 * (Tables 5-44, 5-45, Figures 5-18, 5-19); keys 5.4.8.10.1.1.
 * Trims: sheet 76 WKUP_CTRL_MMR0 HFOSC0_TRIM (8018h), HFOSC1_TRIM
 * (801Ch), RC12M_OSC_TRIM (8024h): R/W fields, reset value type efuse;
 * TRM 5.3.7.2 step 3: the fuses load into registers after MCU_PORz.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "j784s4-tisci.h"

#define MAIN_PLL(n)     (0x00680000ull + (n) * 0x1000ull)
#define DCC_MAIN(n)     (0x00800000ull + (n) * 0x4000ull)

#define PLL_KICK0       0x10
#define PLL_KICK1       0x14
#define PLL_CTRL        0x20
#define PLL_STAT        0x24
#define PLL_FREQ_CTRL0  0x30
#define PLL_FREQ_CTRL1  0x34
#define PLL_DIV_CTRL    0x38
#define PLL_HSDIV(k)    (0x80 + 4 * (k))

#define CTRL_BYPASS_EN      (1u << 31)
#define CTRL_BYP_LOCKLOSS   (1u << 16)
#define CTRL_PLL_EN         (1u << 15)
#define CTRL_INTL_BYP_EN    (1u << 8)
#define CTRL_POSTDIV_EN     (1u << 4)
#define CTRL_DSM_EN         (1u << 1)
#define CTRL_DAC_EN         (1u << 0)
#define HSDIV_RESET         (1u << 31)
#define HSDIV_CLKOUT_EN     (1u << 15)

#define KICK0_KEY       0x68ef3490
#define KICK1_KEY       0xd172bc5a

#define SEED            0xfffff
#define STEP_NS         1000000     /* 1 ms: a count is the rate in kHz */
#define FREF_KHZ        19200       /* HFOSC0 of the EVM's boot pins */

#define WKUP_MMR        0x43000000ull
#define HFOSC0_TRIM     0x8018
#define HFOSC1_TRIM     0x801c
#define RC12M_OSC_TRIM  0x8024
#define P2_KICK0        0x9008
#define P2_KICK1        0x900c
#define PROXY1          0x2000

/*
 * The rate in kHz of DCC @dcc's Clock1 input @src: edges counted in 1 ms
 * (TRM 12.10.1.2; sheet 77 DCCGCTRL, DCCCNTSEED0/1, DCCVALIDSEED0,
 * DCCCNT1, DCCCLKSRC0/1).
 */
static uint32_t dcc_khz(QTestState *q, uint64_t dcc, unsigned src)
{
    uint32_t n;

    qtest_writel(q, dcc + 0x00, 0xa005);        /* DCCENA off */
    qtest_writel(q, dcc + 0x28, 0xa002);        /* CLKSRC0 CLK_12M_RC */
    qtest_writel(q, dcc + 0x24, 0xa000 | src);  /* CLKSRC1 */
    qtest_writel(q, dcc + 0x08, SEED);          /* CNTSEED0 */
    qtest_writel(q, dcc + 0x0c, 0x100);         /* VALIDSEED0 */
    qtest_writel(q, dcc + 0x10, SEED);          /* CNTSEED1 */
    qtest_writel(q, dcc + 0x00, 0xa00a);        /* single shot, DCCENA on */
    qtest_clock_step(q, STEP_NS);
    n = SEED - qtest_readl(q, dcc + 0x20);      /* COUNT1 */
    g_assert_cmphex(qtest_readl(q, dcc + 0x14), ==, 0);    /* still open */
    qtest_writel(q, dcc + 0x00, 0xa005);
    return n;
}

/* @got within 1 kHz (one count of rounding) of @want */
static void assert_khz(uint32_t got, uint32_t want)
{
    g_assert_cmpuint(got + 1, >=, want);
    g_assert_cmpuint(got, <=, want + 1);
}

static void pll_unlock(QTestState *q, uint64_t b)
{
    qtest_writel(q, b + PLL_KICK0, KICK0_KEY);
    qtest_writel(q, b + PLL_KICK1, KICK1_KEY);
}

/* Past a PLL's lock window: 128 FPFD cycles of 19.2 MHz, 6.7 us. */
static void relock(QTestState *q)
{
    qtest_clock_step(q, 20 * 1000);
}

/*
 * MAIN PLL1 (PER0) as TI's firmware leaves it (TISCI pll_data, 19.2 MHz
 * table): M 100, no fraction, POST_DIV1 2, POST_DIV2 1: VCO 1920 MHz,
 * FOUTPOSTDIV 960 MHz. MAIN_DCC1 CLKSRC1 4 counts HSDIV0, 8 HSDIV6
 * (Table 5-35).
 */
#define PLL1            MAIN_PLL(1)
#define PLL1_DCC        DCC_MAIN(1)
#define PLL1_SRC_H0     4
#define PLL1_SRC_H6     8

/*
 * CTRL CLK_POSTDIV_EN (bit 4) clear: "Post divide powered down.
 * FOUTPOSTDIV and all auxiliary PLL clocks ... are held low" (sheet 220).
 * The HSDIVs that divide FOUTPOSTDIV (HSDIV5-9, Figure 5-19) stop, those
 * on the VCO (HSDIV0-4) run on.
 */
static void test_postdiv_en(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint32_t ctrl;

    pll_unlock(q, PLL1);
    qtest_writel(q, PLL1 + PLL_HSDIV(0), HSDIV_CLKOUT_EN | 9);     /* / 10 */
    qtest_writel(q, PLL1 + PLL_HSDIV(6), HSDIV_CLKOUT_EN | 47);    /* / 48 */
    ctrl = qtest_readl(q, PLL1 + PLL_CTRL);
    g_assert_cmphex(ctrl & (CTRL_BYPASS_EN | CTRL_PLL_EN | CTRL_POSTDIV_EN),
                    ==, CTRL_PLL_EN | CTRL_POSTDIV_EN);
    assert_khz(dcc_khz(q, PLL1_DCC, PLL1_SRC_H0), 192000);
    assert_khz(dcc_khz(q, PLL1_DCC, PLL1_SRC_H6), 20000);

    qtest_writel(q, PLL1 + PLL_CTRL, ctrl & ~CTRL_POSTDIV_EN);
    assert_khz(dcc_khz(q, PLL1_DCC, PLL1_SRC_H0), 192000);
    g_assert_cmpuint(dcc_khz(q, PLL1_DCC, PLL1_SRC_H6), ==, 0);

    qtest_writel(q, PLL1 + PLL_CTRL, ctrl);
    assert_khz(dcc_khz(q, PLL1_DCC, PLL1_SRC_H6), 20000);
    qtest_quit(q);
}

/*
 * CTRL DSM_EN (bit 1): 0 turns the delta-sigma modulator off (integer
 * divide), 1 turns it on (fractional divide);
 * FOUTVCO = FREF / REFDIV x (FBDIV + FRAC / 2^24) (Table 5-44). MAIN
 * PLL14 (R5F) at TI's firmware default M 104, FRAC 2796203 (2000 MHz),
 * HSDIV0 / 4, counted by MAIN_DCC4 CLKSRC1 5 (HSDIVOUT0 / 4: 125 MHz).
 * With DSM_EN clear FRAC does not count: 19.2 x 104 = 1996.8 MHz,
 * 124.8 MHz at the DCC.
 */
static void test_integer_mode(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint64_t b = MAIN_PLL(14);
    uint32_t ctrl;

    g_assert_cmpuint(qtest_readl(q, b + PLL_FREQ_CTRL0), ==, 104);
    g_assert_cmpuint(qtest_readl(q, b + PLL_FREQ_CTRL1), ==, 2796203);
    pll_unlock(q, b);
    qtest_writel(q, b + PLL_HSDIV(0), HSDIV_CLKOUT_EN | 3);
    ctrl = qtest_readl(q, b + PLL_CTRL);
    g_assert_cmphex(ctrl & (CTRL_DSM_EN | CTRL_DAC_EN), ==,
                    CTRL_DSM_EN | CTRL_DAC_EN);
    assert_khz(dcc_khz(q, DCC_MAIN(4), 5), 125000);

    /* integer mode (DAC_EN "has no function" then): FRAC unused */
    qtest_writel(q, b + PLL_CTRL, ctrl & ~CTRL_DSM_EN);
    assert_khz(dcc_khz(q, DCC_MAIN(4), 5), 124800);
    qtest_writel(q, b + PLL_CTRL, ctrl & ~(CTRL_DSM_EN | CTRL_DAC_EN));
    assert_khz(dcc_khz(q, DCC_MAIN(4), 5), 124800);

    /* fractional mode again */
    qtest_writel(q, b + PLL_CTRL, ctrl);
    assert_khz(dcc_khz(q, DCC_MAIN(4), 5), 125000);

    /* an integer M in integer mode: 19.2 x 105 / 4 / 4 = 126 MHz */
    qtest_writel(q, b + PLL_CTRL, ctrl & ~CTRL_DSM_EN);
    qtest_writel(q, b + PLL_FREQ_CTRL0, 105);
    relock(q);
    assert_khz(dcc_khz(q, DCC_MAIN(4), 5), 126000);
    qtest_quit(q);
}

/*
 * CTRL INTL_BYP_EN (bit 8), the PLL's internal bypass: with 1 the output
 * clocks come from the FREF reference clock (sheet 220);
 * Figure 5-18 draws that BYPASS mux between the VCO and the post
 * dividers, so the HSDIVs divide FREF (HW-VERIFY in the model): HSDIV0
 * / 10 gives 1.92 MHz, HSDIV6 (FOUTPOSTDIV, / 2) / 48 0.2 MHz.
 */
static void test_intl_bypass(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint32_t ctrl;

    pll_unlock(q, PLL1);
    qtest_writel(q, PLL1 + PLL_HSDIV(0), HSDIV_CLKOUT_EN | 9);
    qtest_writel(q, PLL1 + PLL_HSDIV(6), HSDIV_CLKOUT_EN | 47);
    ctrl = qtest_readl(q, PLL1 + PLL_CTRL);
    g_assert_cmphex(ctrl & CTRL_INTL_BYP_EN, ==, 0);
    assert_khz(dcc_khz(q, PLL1_DCC, PLL1_SRC_H0), 192000);

    qtest_writel(q, PLL1 + PLL_CTRL, ctrl | CTRL_INTL_BYP_EN);
    g_assert_cmphex(qtest_readl(q, PLL1 + PLL_CTRL), ==,
                    ctrl | CTRL_INTL_BYP_EN);
    assert_khz(dcc_khz(q, PLL1_DCC, PLL1_SRC_H0), FREF_KHZ / 10);
    assert_khz(dcc_khz(q, PLL1_DCC, PLL1_SRC_H6), FREF_KHZ / 2 / 48);

    /* the external (glitch-free) bypass puts FREF itself on the outputs */
    qtest_writel(q, PLL1 + PLL_CTRL,
                 ctrl | CTRL_INTL_BYP_EN | CTRL_BYPASS_EN);
    assert_khz(dcc_khz(q, PLL1_DCC, PLL1_SRC_H0), FREF_KHZ);

    qtest_writel(q, PLL1 + PLL_CTRL, ctrl);
    assert_khz(dcc_khz(q, PLL1_DCC, PLL1_SRC_H0), 192000);
    qtest_quit(q);
}

/*
 * TRM 5.4.8.4.1.2.4 (ICG module) and Figure 5-19: an HSDIV output is
 * gated while HSDIV_CTRLk CLKOUT_EN is clear, and the divider is held
 * while RESET is set; PLL_EN clear powers the PLL down (5.4.8.4.1.2.5):
 * no output unless bypassed (Table 5-45, BYPASS_EN: FREF).
 */
static void test_hsdiv_gate(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint32_t ctrl;

    pll_unlock(q, PLL1);
    qtest_writel(q, PLL1 + PLL_HSDIV(0), HSDIV_CLKOUT_EN | 9);
    assert_khz(dcc_khz(q, PLL1_DCC, PLL1_SRC_H0), 192000);
    qtest_writel(q, PLL1 + PLL_HSDIV(0), 9);                   /* gated */
    g_assert_cmpuint(dcc_khz(q, PLL1_DCC, PLL1_SRC_H0), ==, 0);
    qtest_writel(q, PLL1 + PLL_HSDIV(0), HSDIV_RESET | HSDIV_CLKOUT_EN | 9);
    g_assert_cmpuint(dcc_khz(q, PLL1_DCC, PLL1_SRC_H0), ==, 0);
    qtest_writel(q, PLL1 + PLL_HSDIV(0), HSDIV_CLKOUT_EN | 19);    /* / 20 */
    assert_khz(dcc_khz(q, PLL1_DCC, PLL1_SRC_H0), 96000);

    ctrl = qtest_readl(q, PLL1 + PLL_CTRL);
    qtest_writel(q, PLL1 + PLL_CTRL,
                 ctrl & ~(CTRL_PLL_EN | CTRL_BYP_LOCKLOSS));
    g_assert_cmpuint(dcc_khz(q, PLL1_DCC, PLL1_SRC_H0), ==, 0);
    qtest_writel(q, PLL1 + PLL_CTRL,
                 (ctrl & ~(CTRL_PLL_EN | CTRL_BYP_LOCKLOSS)) | CTRL_BYPASS_EN);
    assert_khz(dcc_khz(q, PLL1_DCC, PLL1_SRC_H0), FREF_KHZ);
    qtest_writel(q, PLL1 + PLL_CTRL, ctrl);
    relock(q);
    g_assert_cmpuint(qtest_readl(q, PLL1 + PLL_STAT) & 1, ==, 1);
    assert_khz(dcc_khz(q, PLL1_DCC, PLL1_SRC_H0), 96000);
    qtest_quit(q);
}

/*
 * The oscillator trims take their reset value from the fuses (sheet 76
 * Reset Value Type "efuse"): the machine's efuse=
 * gives the fused value, the registers read it from reset, at their
 * Proxy1 address too; their fields are R/W (partition 2, kicked); a
 * power-on reset (QEMU's system reset) loads the fuses again.
 */
#define T0  0x81231234u
#define T1  0x02100f0fu
#define TRC 0x0000005du

static void check_trims(QTestState *q)
{
    g_assert_cmphex(qtest_readl(q, WKUP_MMR + HFOSC0_TRIM), ==, T0);
    g_assert_cmphex(qtest_readl(q, WKUP_MMR + HFOSC1_TRIM), ==, T1);
    g_assert_cmphex(qtest_readl(q, WKUP_MMR + RC12M_OSC_TRIM), ==, TRC);
    g_assert_cmphex(qtest_readl(q, WKUP_MMR + PROXY1 + HFOSC0_TRIM), ==, T0);
    g_assert_cmphex(qtest_readl(q, WKUP_MMR + PROXY1 + RC12M_OSC_TRIM), ==,
                    TRC);
}

static void test_osc_trims(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,efuse="
                               "HFOSC0_TRIM=0x81231234,,"
                               "HFOSC1_TRIM=0x02100f0f,,"
                               "RC12M_OSC_TRIM=0x5d");

    check_trims(q);

    /* R/W once partition 2 is unlocked (TRM 5.1.2.3) */
    qtest_writel(q, WKUP_MMR + P2_KICK0, KICK0_KEY);
    qtest_writel(q, WKUP_MMR + P2_KICK1, KICK1_KEY);
    qtest_writel(q, WKUP_MMR + HFOSC0_TRIM, 0x80000003);
    qtest_writel(q, WKUP_MMR + RC12M_OSC_TRIM, 0x7f);
    g_assert_cmphex(qtest_readl(q, WKUP_MMR + HFOSC0_TRIM), ==, 0x80000003);
    g_assert_cmphex(qtest_readl(q, WKUP_MMR + RC12M_OSC_TRIM), ==, 0x7f);
    /* reserved bits read 0 */
    qtest_writel(q, WKUP_MMR + RC12M_OSC_TRIM, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, WKUP_MMR + RC12M_OSC_TRIM), ==, 0x7f);

    /* a power-on reset: the fused values again */
    qtest_system_reset(q);
    check_trims(q);
    qtest_quit(q);
}

/*
 * The fixed clock sources as TISCI reports them, through the parents of
 * MAIN RTI0's clock mux (dev 348 clk 0; TISCI J784S4 clocks page, parent
 * n is WWD0_CLKSEL value n - 1, TRM Table 5-35): HFOSC0 (Table 5-36,
 * 19.2 MHz on the EVM), WKUP_LF_CLKIN (GLUELOGIC_LPXOSC_CLKOUT, 32768 Hz,
 * Table 5-36), CLK_12M_RC (12.5 MHz, Table 5-37), CLK_32K (Table 5-35
 * "32 KHz"), HFOSC1 (off by default, 5.4.7.1.1: 0 Hz).
 */
static void test_fixed_sources(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    g_assert_cmpuint(tisci_get(q, TISCI_GET_FREQ, 348, 1), ==, 19200000);
    g_assert_cmpuint(tisci_get(q, TISCI_GET_FREQ, 348, 2), ==, 32768);
    g_assert_cmpuint(tisci_get(q, TISCI_GET_FREQ, 348, 3), ==, 12500000);
    g_assert_cmpuint(tisci_get(q, TISCI_GET_FREQ, 348, 4), ==, 32000);
    /*
     * CLK_32K's own clock (WKUP_J7AM_WAKEUP_16FF0 9/2, TRM 5.4.7.1.2:
     * CLK_12M_RC divided down) runs at the rate its mux parents give,
     * and a fixed clock keeps it
     */
    g_assert_cmpuint(tisci_get(q, TISCI_GET_FREQ, 9, 2), ==, 32000);
    g_assert_cmpuint(tisci_get(q, TISCI_GET_FREQ, 9, 1), ==, 12500000);
    g_assert_cmpuint(tisci_get(q, TISCI_GET_FREQ, 348, 5), ==, 0);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-clk-efuse-behav/pll/postdiv-en", test_postdiv_en);
    qtest_add_func("/j784s4-clk-efuse-behav/pll/integer-mode",
                   test_integer_mode);
    qtest_add_func("/j784s4-clk-efuse-behav/pll/intl-bypass",
                   test_intl_bypass);
    qtest_add_func("/j784s4-clk-efuse-behav/pll/hsdiv-gate", test_hsdiv_gate);
    qtest_add_func("/j784s4-clk-efuse-behav/efuse/osc-trims", test_osc_trims);
    qtest_add_func("/j784s4-clk-efuse-behav/clk/fixed-sources",
                   test_fixed_sources);
    return g_test_run();
}
