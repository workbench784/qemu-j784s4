/*
 * QTest: J784S4 WKUP_CTRL_MMR0 MAIN_PWR_CTRL / MCU_PWR_CTRL (sheet 76
 * l.52404-52413): WAKE_EN forces PMIC_WAKE0 / PMIC_WAKE1 (the SoC's
 * "pmic-wake" 0 / 1), MAIN_PWR_CTRL PWR_EN with PMCTRL_SYS PMIC_EN drives
 * PMIC_POWER_EN1; resets and writable bits.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define WKUP_MMR        0x43000000ULL
#define MAIN_PWR_CTRL   (WKUP_MMR + 0x04004)
#define MCU_PWR_CTRL    (WKUP_MMR + 0x04008)
#define PMCTRL_SYS      (WKUP_MMR + 0x14080)

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
}

static void test_resets(void)
{
    QTestState *q = start();

    g_assert_cmphex(qtest_readl(q, MAIN_PWR_CTRL), ==, 0x1);
    g_assert_cmphex(qtest_readl(q, MCU_PWR_CTRL), ==, 0x0);
    qtest_writel(q, MAIN_PWR_CTRL, 0xffffffff);
    qtest_writel(q, MCU_PWR_CTRL, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, MAIN_PWR_CTRL), ==, 0x10001);
    g_assert_cmphex(qtest_readl(q, MCU_PWR_CTRL), ==, 0x10000);
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, MAIN_PWR_CTRL), ==, 0x1);
    g_assert_cmphex(qtest_readl(q, MCU_PWR_CTRL), ==, 0x0);
    qtest_quit(q);
}

static void test_wake_en(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc", "pmic-wake");
    qtest_writel(q, MCU_PWR_CTRL, 0x10000);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_true(qtest_get_irq(q, 1));
    qtest_writel(q, MCU_PWR_CTRL, 0);
    g_assert_false(qtest_get_irq(q, 1));
    qtest_writel(q, MAIN_PWR_CTRL, 0x10001);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_false(qtest_get_irq(q, 1));
    qtest_writel(q, MAIN_PWR_CTRL, 0x1);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

static void test_pwr_en(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc", "pmic-power-en1");
    qtest_system_reset(q);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_writel(q, MAIN_PWR_CTRL, 0);              /* PWR_EN 0 */
    g_assert_cmphex(qtest_readl(q, PMCTRL_SYS), ==, 0x10);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_writel(q, MAIN_PWR_CTRL, 1);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_writel(q, PMCTRL_SYS, 0x20);              /* WE, PMIC_EN 0 */
    g_assert_false(qtest_get_irq(q, 0));
    qtest_writel(q, PMCTRL_SYS, 0x30);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-ctrlmmr-left/pwr-ctrl-resets", test_resets);
    qtest_add_func("/j784s4-ctrlmmr-left/wake-en", test_wake_en);
    qtest_add_func("/j784s4-ctrlmmr-left/pwr-en", test_pwr_en);
    return g_test_run();
}
