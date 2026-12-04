/*
 * QTest for the J784S4 PLLs' spread spectrum modulation (SSMOD, TRM
 * SPRUJ52E 5.4.8.4.2, Table 5-46; workbook sheets 219/220 SS_CTRL at
 * +40h and SS_SPREAD at +44h of each PLL): every MCU and MAIN PLL's
 * output is counted by a DCC (the clock comparator, TRM 12.10.1) over
 * 50 us, as on a board, with the SSMOD bypassed, enabled with down spread
 * (mean SPREAD * 0.1 % lower: TI gives the lower span as twice the
 * programmed depth), center spread (mean unchanged), held in reset, and
 * on a PLL out of fractional mode; and the triangle itself (fm = FREF /
 * (4 * MOD_DIV)) seen by a DCC read within one modulation period.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MCU_PLL_BASE    0x40d00000ull
#define MAIN_PLL_BASE   0x00680000ull
#define DCC_MAIN(n)     (0x00800000ull + (n) * 0x4000)
#define DCC_MCU(n)      (0x40100000ull + (n) * 0x10000)

#define PLL_KICK0       0x10
#define PLL_KICK1       0x14
#define PLL_CTRL        0x20
#define PLL_SS_CTRL     0x40
#define PLL_SS_SPREAD   0x44
#define PLL_HSDIV(k)    (0x80 + 4 * (k))

#define SEED            0xfffff
#define STEP_NS         50000

/*
 * Each PLL, the DCC that sees one of its HSDIV outputs and the
 * DCCCLKSRC1 value that selects it (TRM Table 5-35, the model's
 * ti-j784s4-dcc-clk.c.inc).
 */
static const struct {
    bool mcu;
    unsigned pll, hsdiv;
    uint64_t dcc;
    unsigned src;
} plls[] = {
    { true, 0, 0, DCC_MCU(1), 5 },
    { true, 1, 0, DCC_MCU(0), 1 },
    { true, 2, 0, DCC_MCU(1), 0 },
    { false, 0, 8, DCC_MAIN(0), 1 },
    { false, 1, 0, DCC_MAIN(1), 4 },
    { false, 2, 4, DCC_MAIN(2), 4 },
    { false, 3, 0, DCC_MAIN(2), 8 },
    { false, 4, 0, DCC_MAIN(3), 1 },
    { false, 5, 0, DCC_MAIN(3), 2 },
    { false, 6, 0, DCC_MAIN(3), 6 },
    { false, 7, 0, DCC_MAIN(3), 7 },
    { false, 8, 0, DCC_MAIN(3), 8 },
    { false, 9, 0, DCC_MAIN(3), 4 },
    { false, 12, 0, DCC_MAIN(4), 3 },
    { false, 14, 0, DCC_MAIN(4), 5 },
    { false, 16, 0, DCC_MAIN(4), 8 },
    { false, 17, 0, DCC_MAIN(5), 3 },
    { false, 19, 0, DCC_MAIN(5), 2 },
    { false, 25, 0, DCC_MAIN(5), 4 },
    { false, 26, 0, DCC_MAIN(4), 4 },
    { false, 27, 0, DCC_MAIN(4), 7 },
    { false, 28, 0, DCC_MAIN(4), 2 },
};

static uint64_t pll_base(int i)
{
    return (plls[i].mcu ? MCU_PLL_BASE : MAIN_PLL_BASE) +
           plls[i].pll * 0x1000ull;
}

/*
 * Clock1 edges the DCC counts in STEP_NS: Clock0 CLK_12M_RC (CLKSRC0
 * value 2) with COUNT0 at its largest keeps the window open; COUNT1
 * counts down from SEED (TRM 12.10.1.2; sheet 77 DCC registers).
 */
static uint32_t dcc_count(QTestState *q, uint64_t dcc, unsigned src)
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

/* @nom lowered by @tenths * 0.1 %, as the model rounds (+-2 counts) */
static void assert_lower(uint32_t got, uint32_t nom, unsigned tenths)
{
    uint64_t want = (uint64_t)nom * (1000 - tenths) / 1000;

    g_assert_cmpuint(got, >=, want - 2);
    g_assert_cmpuint(got, <=, want + 2);
}

static void test_downspread_every_pll(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(plls); i++) {
        uint64_t b = pll_base(i);
        uint64_t d = plls[i].dcc;
        unsigned s = plls[i].src;
        uint32_t nom, n;

        /* the reset: SSMOD bypassed (sheets 219/220) */
        g_assert_cmphex(qtest_readl(q, b + PLL_SS_CTRL), ==, 0x80000000);
        g_assert_cmphex(qtest_readl(q, b + PLL_SS_SPREAD), ==, 0x00010001);
        qtest_writel(q, b + PLL_KICK0, 0x68ef3490);
        qtest_writel(q, b + PLL_KICK1, 0xd172bc5a);
        /* PLL_EN, CLK_POSTDIV_EN, DSM_EN (fractional mode), DAC_EN */
        qtest_writel(q, b + PLL_CTRL, 0x00008013);
        qtest_writel(q, b + PLL_HSDIV(plls[i].hsdiv), 0x8003);  /* on, / 4 */
        nom = dcc_count(q, d, s);
        g_assert_cmpuint(nom, >, 1000);
        g_assert_cmpuint(nom, <, SEED);

        /* down spread, 3.1 % (SPREAD 31), MOD_DIV 1: mean 3.1 % lower */
        qtest_writel(q, b + PLL_SS_SPREAD, 0x0001001f);
        qtest_writel(q, b + PLL_SS_CTRL, 0x00000010);
        g_assert_cmphex(qtest_readl(q, b + PLL_SS_CTRL), ==, 0x10);
        n = dcc_count(q, d, s);
        assert_lower(n, nom, 31);

        /* depth 1.6 % (SPREAD 16), MOD_DIV 15 */
        qtest_writel(q, b + PLL_SS_SPREAD, 0x000f0010);
        n = dcc_count(q, d, s);
        assert_lower(n, nom, 16);

        /* the modulator in reset (SS_CTRL.RESET): unmodulated */
        qtest_writel(q, b + PLL_SS_CTRL, 0x00008010);
        g_assert_cmpuint(dcc_count(q, d, s), ==, nom);

        /* center spread: the mean is the rate */
        qtest_writel(q, b + PLL_SS_CTRL, 0x00000000);
        g_assert_cmpuint(dcc_count(q, d, s), ==, nom);

        /* bypassed again (BYPASS_EN) */
        qtest_writel(q, b + PLL_SS_CTRL, 0x80000010);
        g_assert_cmpuint(dcc_count(q, d, s), ==, nom);
    }
    qtest_quit(q);
}

static void test_conditions(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint64_t b = MAIN_PLL_BASE + 14 * 0x1000;   /* MAIN PLL14 */
    uint64_t d = DCC_MAIN(4);
    uint32_t nom, n;

    qtest_writel(q, b + PLL_KICK0, 0x68ef3490);
    qtest_writel(q, b + PLL_KICK1, 0xd172bc5a);
    qtest_writel(q, b + PLL_CTRL, 0x00008013);
    qtest_writel(q, b + PLL_HSDIV(0), 0x8003);
    nom = dcc_count(q, d, 5);

    qtest_writel(q, b + PLL_SS_SPREAD, 0x0001000a);     /* 1.0 % */
    qtest_writel(q, b + PLL_SS_CTRL, 0x00000010);
    assert_lower(dcc_count(q, d, 5), nom, 10);

    /*
     * out of fractional mode (DSM_EN clear): integer divide mode, FRAC
     * (2796203 of TI's default for PLL14) unused (sheet 220 CTRL DSM_EN),
     * and no modulation: the same count with the SSMOD bypassed
     */
    qtest_writel(q, b + PLL_CTRL, 0x00008011);
    n = dcc_count(q, d, 5);
    g_assert_cmpuint(n, >=, (uint64_t)nom * 104 * (1 << 24) /
                            (104 * (1ull << 24) + 2796203) - 2);
    g_assert_cmpuint(n, <=, (uint64_t)nom * 104 * (1 << 24) /
                            (104 * (1ull << 24) + 2796203) + 2);
    qtest_writel(q, b + PLL_SS_CTRL, 0x80000010);
    g_assert_cmpuint(dcc_count(q, d, 5), ==, n);
    qtest_writel(q, b + PLL_SS_CTRL, 0x00000010);
    qtest_writel(q, b + PLL_CTRL, 0x00008013);
    assert_lower(dcc_count(q, d, 5), nom, 10);

    /* SPREAD 0 (reserved) and MOD_DIV 0 (1-15): no modulation */
    qtest_writel(q, b + PLL_SS_SPREAD, 0x00010000);
    g_assert_cmpuint(dcc_count(q, d, 5), ==, nom);
    qtest_writel(q, b + PLL_SS_SPREAD, 0x0000000a);
    g_assert_cmpuint(dcc_count(q, d, 5), ==, nom);
    qtest_writel(q, b + PLL_SS_SPREAD, 0x0001000a);

    /* WAVE_SEL 1 without the external table: the triangle stays */
    qtest_writel(q, b + PLL_SS_CTRL, 0x00000011);
    assert_lower(dcc_count(q, d, 5), nom, 10);

    /* PLL bypassed (CTRL.BYPASS_EN): FREF, not modulated */
    qtest_writel(q, b + PLL_CTRL, 0x80008013);
    nom = dcc_count(q, d, 5);
    qtest_writel(q, b + PLL_SS_CTRL, 0x80000010);
    g_assert_cmpuint(dcc_count(q, d, 5), ==, nom);

    /* writes while locked (no KICK) are dropped: SS_CTRL keeps its value */
    qtest_writel(q, b + PLL_KICK0, 0);
    qtest_writel(q, b + PLL_SS_CTRL, 0x00000010);
    g_assert_cmphex(qtest_readl(q, b + PLL_SS_CTRL), ==, 0x80000010);
    qtest_quit(q);
}

/* MAIN_SYSCLK0 (DCC0 CLKSRC1 0: MAIN_SYSCLK0 / 2) follows MAIN PLL0 */
static void test_sysclk(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint64_t b = MAIN_PLL_BASE;
    uint32_t nom;

    nom = dcc_count(q, DCC_MAIN(0), 0);
    g_assert_cmpuint(nom, >, 1000);
    qtest_writel(q, b + PLL_KICK0, 0x68ef3490);
    qtest_writel(q, b + PLL_KICK1, 0xd172bc5a);
    qtest_writel(q, b + PLL_CTRL, qtest_readl(q, b + PLL_CTRL) | 0x2);
    g_assert_cmpuint(dcc_count(q, DCC_MAIN(0), 0), ==, nom);
    qtest_writel(q, b + PLL_SS_SPREAD, 0x00010014);     /* 2.0 % */
    qtest_writel(q, b + PLL_SS_CTRL, 0x00000010);
    assert_lower(dcc_count(q, DCC_MAIN(0), 0), nom, 20);
    qtest_quit(q);
}

/*
 * The triangle (TRM 5.4.8.4.2: fm = FREF / (4 * MOD_DIV), 128 steps of
 * the built-in wave, WAVE_SEL 0), on MAIN PLL14 with MOD_DIV 15 at the
 * EVM's 19.2 MHz FREF: a 3.125 us period. Down spread 3.1 % (SPREAD 31)
 * spans 6.2 % from the rate down; COUNT1 read while the window runs,
 * started with the SSMOD, is above the mean rate's count by rate x
 * 6.2 % x 3.125 us x 0.06 after 0.625 us (a fifth of the period: the
 * falling half), below it by x 0.04 after 1.875 us, and on the mean
 * after a whole period. Center spread gives the same shape on the rate.
 */
static void tri_check(QTestState *q, uint64_t d, double hz, double mean_hz,
                      double span)
{
    static const struct { int64_t step; double i; } at[] = {
        { 625, 0.06 }, { 1250, -0.04 }, { 1250, 0.0 },
    };
    double per = 3125e-9, t = 0;

    qtest_writel(q, d + 0x00, 0xa005);
    qtest_writel(q, d + 0x28, 0xa002);
    qtest_writel(q, d + 0x24, 0xa005);
    qtest_writel(q, d + 0x08, SEED);
    qtest_writel(q, d + 0x0c, 0x100);
    qtest_writel(q, d + 0x10, SEED);
    qtest_writel(q, d + 0x00, 0xa00a);
    for (int k = 0; k < ARRAY_SIZE(at); k++) {
        double want, got;

        qtest_clock_step(q, at[k].step);
        t += at[k].step * 1e-9;
        want = mean_hz * t + hz * span * per * at[k].i;
        got = SEED - qtest_readl(q, d + 0x20);
        g_assert_cmpfloat(got, >=, want - 2);
        g_assert_cmpfloat(got, <=, want + 2);
        if (span == 0) {
            continue;   /* no triangle: on the mean, checked above */
        }
        if (at[k].i > 0) {
            g_assert_cmpfloat(got, >, mean_hz * t + 1);
        } else if (at[k].i < 0) {
            g_assert_cmpfloat(got, <, mean_hz * t - 1);
        }
    }
    qtest_writel(q, d + 0x00, 0xa005);
}

static void test_triangle(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint64_t b = MAIN_PLL_BASE + 14 * 0x1000;   /* MAIN PLL14 */
    uint64_t d = DCC_MAIN(4);
    double hz;

    qtest_writel(q, b + PLL_KICK0, 0x68ef3490);
    qtest_writel(q, b + PLL_KICK1, 0xd172bc5a);
    qtest_writel(q, b + PLL_CTRL, 0x00008013);
    qtest_writel(q, b + PLL_HSDIV(0), 0x8000);  /* on, / 1 */
    hz = dcc_count(q, d, 5) * (1e9 / STEP_NS);
    /* the deviation must stand well above the +-2 of rounding */
    g_assert_cmpfloat(hz * 0.062 * 3125e-9 * 0.04, >, 3);

    /* down spread: SSMOD on (phase 0) and the DCC started together */
    qtest_writel(q, b + PLL_SS_SPREAD, 0x000f001f);
    qtest_writel(q, b + PLL_SS_CTRL, 0x00000010);
    tri_check(q, d, hz, hz * (1 - 0.031), 0.062);

    /* center spread, restarted from phase 0: the same triangle, mean = rate */
    qtest_writel(q, b + PLL_SS_CTRL, 0x80000010);
    qtest_writel(q, b + PLL_SS_CTRL, 0x00000000);
    tri_check(q, d, hz, hz, 0.062);

    /* bypassed: no triangle, the plain rate */
    qtest_writel(q, b + PLL_SS_CTRL, 0x80000000);
    tri_check(q, d, hz, hz, 0);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-pll-ss/downspread-every-pll",
                   test_downspread_every_pll);
    qtest_add_func("/j784s4-pll-ss/conditions", test_conditions);
    qtest_add_func("/j784s4-pll-ss/sysclk", test_sysclk);
    qtest_add_func("/j784s4-pll-ss/triangle", test_triangle);
    return g_test_run();
}
