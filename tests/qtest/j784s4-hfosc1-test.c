/*
 * QTest: the J784S4 HFOSC1 oscillator (TRM SPRUJ52E 5.4.1, 5.4.5,
 * Table 5-36, 5.4.7.1.1, 5.4.8.3.2 Table 5-43; WKUP_CTRL_MMR0
 * HFOSC1_CTRL): the board's second crystal, disabled after reset, feeds a
 * MAIN PLL whose CLKSEL picks it once powered up or bypassed.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "j784s4-tisci.h"

#define WKUP_MMR            0x43000000ULL
#define HFOSC1_CTRL         (WKUP_MMR + 0x8014)
#define MAIN_PLL_CLKSEL(n)  (WKUP_MMR + 0x8080 + 4 * (n))
#define PD_C                (1u << 7)
#define BP_C                (1u << 4)

#define UART0_FCLK(q)       tisci_get((q), TISCI_GET_FREQ, 146, 0)

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
}

static bool set_hfosc1_hz(QTestState *qts, uint32_t hz)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                         "{ 'path': '/machine/soc', "
                         "'property': 'hfosc1-hz', 'value': %u } }", hz);
    bool ok = qdict_haskey(r, "return");

    qobject_unref(r);
    return ok;
}

static void settle(QTestState *qts)
{
    qtest_clock_step(qts, 20 * 1000);
}

/* UART0's clock (MAIN PLL1) scaled from HFOSC0's 19.2 MHz to @hz */
static void assert_scaled(uint64_t base, uint64_t now, uint64_t hz)
{
    uint64_t want = base * (hz / 1000) / 19200;

    g_assert_cmpuint(now, >=, want - want / 1000);
    g_assert_cmpuint(now, <=, want + want / 1000);
}

/* HFOSC1_CTRL resets to 80h: PD_C set, BP_C clear (sheet 76) */
static void test_reset(void)
{
    QTestState *qts = start();

    g_assert_cmphex(qtest_readl(qts, HFOSC1_CTRL), ==, 0x80);
    qtest_writel(qts, HFOSC1_CTRL, BP_C);
    g_assert_cmphex(qtest_readl(qts, HFOSC1_CTRL), ==, BP_C);
    qtest_writel(qts, HFOSC1_CTRL, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, HFOSC1_CTRL), ==, PD_C | BP_C);
    qtest_quit(qts);
}

/*
 * No HFOSC1 on the board (the default): a MAIN PLL moved to it has no
 * reference whatever HFOSC1_CTRL says.
 */
static void test_absent(void)
{
    QTestState *qts = start();

    g_assert_cmpuint(UART0_FCLK(qts), !=, 0);
    qtest_writel(qts, HFOSC1_CTRL, 0);
    qtest_writel(qts, MAIN_PLL_CLKSEL(1), 1);
    settle(qts);
    g_assert_cmpuint(UART0_FCLK(qts), ==, 0);
    qtest_quit(qts);
}

/*
 * A 25 MHz HFOSC1: disabled after reset (5.4.7.1.1), so a PLL moved to it
 * stops; PD_C cleared, the PLL runs at 25 / 19.2 of its HFOSC0 rate;
 * PD_C with BP_C passes the clock on XI; PD_C alone stops it again.
 */
static void test_power(void)
{
    QTestState *qts = start();
    uint64_t base = UART0_FCLK(qts);

    g_assert_cmpuint(base, !=, 0);
    g_assert_true(set_hfosc1_hz(qts, 25000000));
    qtest_writel(qts, MAIN_PLL_CLKSEL(1), 1);
    settle(qts);
    g_assert_cmpuint(UART0_FCLK(qts), ==, 0);
    qtest_writel(qts, HFOSC1_CTRL, 0);
    settle(qts);
    assert_scaled(base, UART0_FCLK(qts), 25000000);
    qtest_writel(qts, HFOSC1_CTRL, PD_C | BP_C);
    settle(qts);
    assert_scaled(base, UART0_FCLK(qts), 25000000);
    qtest_writel(qts, HFOSC1_CTRL, PD_C);
    settle(qts);
    g_assert_cmpuint(UART0_FCLK(qts), ==, 0);
    /* back on HFOSC0: as before */
    qtest_writel(qts, MAIN_PLL_CLKSEL(1), 0);
    settle(qts);
    g_assert_cmpuint(UART0_FCLK(qts), ==, base);
    qtest_quit(qts);
}

/* Table 5-36: the audio rates are accepted, other rates refused */
static void test_rates(void)
{
    QTestState *qts = start();
    uint64_t base = UART0_FCLK(qts);

    g_assert_false(set_hfosc1_hz(qts, 23000000));
    g_assert_false(set_hfosc1_hz(qts, 100000000));
    g_assert_true(set_hfosc1_hz(qts, 19200000));
    g_assert_true(set_hfosc1_hz(qts, 22579200));
    g_assert_true(set_hfosc1_hz(qts, 24576000));
    qtest_writel(qts, HFOSC1_CTRL, 0);
    qtest_writel(qts, MAIN_PLL_CLKSEL(1), 1);
    settle(qts);
    assert_scaled(base, UART0_FCLK(qts), 24576000);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-hfosc1/reset", test_reset);
    qtest_add_func("/j784s4-hfosc1/absent", test_absent);
    qtest_add_func("/j784s4-hfosc1/power", test_power);
    qtest_add_func("/j784s4-hfosc1/rates", test_rates);
    return g_test_run();
}
