/*
 * J784S4 PLL: the switch to the reference clock when lock is lost
 * (CTRL.BYP_ON_LOCKLOSS)
 *
 * TRM SPRUJ52E 5.4.8.4.1.2.2 (PLL Lock): should a PLL lose lock, hardware
 * can hand its output over to the reference clock (FREF) through the
 * external glitch-free mux; the BYP_ON_LOCKLOSS bit of the PLL's CTRL
 * register turns that on, and once the PLL locks again the mux returns to
 * the PLL's own output. Table 5-45: HSDIV_CLKOUT = FREF until lock and
 * while relocking.
 *
 * The lock is lost in the model while the PLL's reference has stopped
 * (qom-set /machine/soc hfosc0-stopped) and for 128 FPFD cycles (6.67 us
 * at 19.2 MHz, REF_DIV 1) after the reference returns, after PLL_EN is
 * set and after a change of M or the dividers of a running PLL
 * (ti-k3-pll.c). MAIN PLL1 as TI's firmware leaves it: CTRL 00018010h
 * (BYP_ON_LOCKLOSS 1, PLL_EN 1), M 100, HSDIV0 / 10: 192 MHz, UART
 * FCLK (device 391 clock 0, HSDIV0 / 4) 48 MHz; FREF on HSDIV0: 4.8 MHz.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "j784s4-tisci.h"

#define MAIN_PLL1           0x00681000ULL
#define PLL_KICK0           0x10
#define PLL_KICK1           0x14
#define PLL_CTRL            0x20
#define PLL_STAT            0x24
#define PLL_FREQ_CTRL0      0x30
#define CTRL_BYP_LOCKLOSS   (1u << 16)
#define CTRL_PLL_EN         (1u << 15)

#define FCLK(q)             tisci_get((q), TISCI_GET_FREQ, 391, 0)
#define PLL_HZ              48000000
#define FREF_HZ             4800000     /* 19.2 MHz / 4 */

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    qtest_writel(qts, MAIN_PLL1 + PLL_KICK0, 0x68ef3490);
    qtest_writel(qts, MAIN_PLL1 + PLL_KICK1, 0xd172bc5a);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL1 + PLL_CTRL), ==, 0x00018010);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL1 + PLL_STAT) & 1, ==, 1);
    g_assert_cmpuint(FCLK(qts), ==, PLL_HZ);
    return qts;
}

static void set_hfosc0_stopped(QTestState *qts, bool stopped)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                         "{ 'path': '/machine/soc', "
                         "'property': 'hfosc0-stopped', 'value': %i } }",
                         stopped);

    g_assert_true(qdict_haskey(r, "return"));
    qobject_unref(r);
}

static bool locked(QTestState *qts)
{
    return qtest_readl(qts, MAIN_PLL1 + PLL_STAT) & 1;
}

/*
 * The lock window: LOCK 0 and @hz on the output until 128 FPFD cycles
 * (6667 ns) have passed, then LOCK 1 and @after, with no register write
 * in between.
 */
static void lock_window(QTestState *qts, uint64_t hz, uint64_t after)
{
    g_assert_false(locked(qts));
    g_assert_cmpuint(FCLK(qts), ==, hz);
    qtest_clock_step(qts, 6600);
    g_assert_false(locked(qts));
    g_assert_cmpuint(FCLK(qts), ==, hz);
    qtest_clock_step(qts, 100);
    g_assert_true(locked(qts));
    g_assert_cmpuint(FCLK(qts), ==, after);
}

/*
 * The reference stops and returns with BYP_ON_LOCKLOSS set: FREF (the
 * stopped clock: nothing) while it is away, FREF while the PLL relocks,
 * the PLL's rate once it has locked.
 */
static void test_ref_loss(void)
{
    QTestState *qts = start();

    set_hfosc0_stopped(qts, true);
    g_assert_false(locked(qts));
    g_assert_cmpuint(FCLK(qts), ==, 0);
    qtest_clock_step(qts, 20 * 1000);
    g_assert_false(locked(qts));
    g_assert_cmpuint(FCLK(qts), ==, 0);

    set_hfosc0_stopped(qts, false);
    lock_window(qts, FREF_HZ, PLL_HZ);

    /* a second loss does the same */
    set_hfosc0_stopped(qts, true);
    g_assert_cmpuint(FCLK(qts), ==, 0);
    set_hfosc0_stopped(qts, false);
    lock_window(qts, FREF_HZ, PLL_HZ);
    qtest_quit(qts);
}

/*
 * BYP_ON_LOCKLOSS clear: no automatic bypass. The relocking PLL stays
 * on its own output (the model gives the programmed rate at once).
 */
static void test_ref_loss_no_bypass(void)
{
    QTestState *qts = start();

    qtest_writel(qts, MAIN_PLL1 + PLL_CTRL, 0x00008010);
    g_assert_true(locked(qts));
    g_assert_cmpuint(FCLK(qts), ==, PLL_HZ);

    set_hfosc0_stopped(qts, true);
    g_assert_false(locked(qts));
    g_assert_cmpuint(FCLK(qts), ==, 0);
    set_hfosc0_stopped(qts, false);
    lock_window(qts, PLL_HZ, PLL_HZ);

    /* the bit set while the PLL is locked changes nothing */
    qtest_writel(qts, MAIN_PLL1 + PLL_CTRL, 0x00018010);
    g_assert_true(locked(qts));
    g_assert_cmpuint(FCLK(qts), ==, PLL_HZ);
    qtest_quit(qts);
}

/*
 * "Before lock" (Table 5-45): a PLL that is switched off and on, or
 * whose multiplier changes while it runs, gives FREF until it has
 * locked; with BYP_ON_LOCKLOSS clear a PLL that is off gives nothing.
 */
static void test_before_lock(void)
{
    QTestState *qts = start();

    qtest_writel(qts, MAIN_PLL1 + PLL_CTRL, 0x00018010 & ~CTRL_PLL_EN);
    g_assert_false(locked(qts));
    g_assert_cmpuint(FCLK(qts), ==, FREF_HZ);
    qtest_clock_step(qts, 20 * 1000);
    g_assert_cmpuint(FCLK(qts), ==, FREF_HZ);
    qtest_writel(qts, MAIN_PLL1 + PLL_CTRL, 0x00018010);
    lock_window(qts, FREF_HZ, PLL_HZ);

    /* M 100 -> 110 while running: 19.2 x 110 / 10 / 4 = 52.8 MHz */
    qtest_writel(qts, MAIN_PLL1 + PLL_FREQ_CTRL0, 110);
    lock_window(qts, FREF_HZ, 52800000);
    /* the same M again is no change: no window */
    qtest_writel(qts, MAIN_PLL1 + PLL_FREQ_CTRL0, 110);
    g_assert_true(locked(qts));
    g_assert_cmpuint(FCLK(qts), ==, 52800000);

    /* without the bit: off is no clock, on is the PLL's rate at once */
    qtest_writel(qts, MAIN_PLL1 + PLL_CTRL,
                 0x00018010 & ~(CTRL_PLL_EN | CTRL_BYP_LOCKLOSS));
    g_assert_cmpuint(FCLK(qts), ==, 0);
    qtest_writel(qts, MAIN_PLL1 + PLL_CTRL, 0x00008010);
    lock_window(qts, 52800000, 52800000);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-pll-lockloss/ref-loss-fref-relock",
                   test_ref_loss);
    qtest_add_func("/j784s4-pll-lockloss/ref-loss-no-bypass-bit",
                   test_ref_loss_no_bypass);
    qtest_add_func("/j784s4-pll-lockloss/before-lock-fref",
                   test_before_lock);
    return g_test_run();
}
