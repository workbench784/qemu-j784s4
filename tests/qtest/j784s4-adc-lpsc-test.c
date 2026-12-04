/*
 * QTest: the MCU ADCs are reset by their LPSC's module reset
 *
 * TRM SPRUJ52E 5.3.2 Table 5-28: WKUP PSC0 drives MCU_ADC_0/1
 * rst_mod_g_rst_n; 5.2.2 Table 5-13: LPSC 15 MCU_ADC_0, 16 MCU_ADC_1
 * (PD 0). A GO into SwRstDisable brings that ADC's registers back to
 * their reset values (CLKDIV 0, STEPCONFIG0 40000h, IDLECONFIG 0); a GO
 * into Disable keeps them, the other ADC is untouched, and MCU_CTRL_MMR0's
 * MCU_ADCn_CTRL keeps its value.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define WKUP_PSC0       0x42000000ULL
#define PSC_PTCMD       (WKUP_PSC0 + 0x120)
#define PSC_MDSTAT(j)   (WKUP_PSC0 + 0x800 + 4 * (j))
#define PSC_MDCTL(j)    (WKUP_PSC0 + 0xa00 + 4 * (j))
#define PD_WKUP         0
#define SWRSTDISABLE    0
#define DISABLE         2
#define ENABLE          3
#define ADC(n)          (0x40200000ULL + (n) * 0x10000ULL)
#define CLKDIV          0x4c
#define IDLECONFIG      0x58
#define STEPCONFIG0     0x64
#define MCU_ADC_CTRL(n) (0x40f040b0ULL + 4 * (n))

static void lpsc_go(QTestState *q, int m, uint32_t next)
{
    qtest_writel(q, PSC_MDCTL(m), (qtest_readl(q, PSC_MDCTL(m)) & ~0x1fu) |
                 next);
    qtest_writel(q, PSC_PTCMD, 1u << PD_WKUP);
    g_assert_cmphex(qtest_readl(q, PSC_MDSTAT(m)) & 0x1f, ==, next);
}

static void adc_setup(QTestState *q, int n)
{
    qtest_writel(q, ADC(n) + CLKDIV, 7 + n);
    qtest_writel(q, ADC(n) + IDLECONFIG, 0x10 << n);
    qtest_writel(q, ADC(n) + STEPCONFIG0, 0x40000 | (0x4 << n));
    g_assert_cmphex(qtest_readl(q, ADC(n) + CLKDIV), ==, 7 + n);
}

static void assert_kept(QTestState *q, int n, uint32_t idle, uint32_t step)
{
    g_assert_cmphex(qtest_readl(q, ADC(n) + CLKDIV), ==, 7 + n);
    g_assert_cmphex(qtest_readl(q, ADC(n) + IDLECONFIG), ==, idle);
    g_assert_cmphex(qtest_readl(q, ADC(n) + STEPCONFIG0), ==, step);
}

static void assert_reset(QTestState *q, int n)
{
    g_assert_cmphex(qtest_readl(q, ADC(n) + CLKDIV), ==, 0);
    g_assert_cmphex(qtest_readl(q, ADC(n) + IDLECONFIG), ==, 0);
    g_assert_cmphex(qtest_readl(q, ADC(n) + STEPCONFIG0), ==, 0x40000);
}

/* Each LPSC resets its own ADC only, on SwRstDisable, not on Disable */
static void test_off_resets(void)
{
    for (int k = 0; k < 2; k++) {
        QTestState *q = qtest_init("-machine j784s4-evm");
        uint32_t idle[2], step[2], ctrl;

        lpsc_go(q, 15, ENABLE);
        lpsc_go(q, 16, ENABLE);
        for (int n = 0; n < 2; n++) {
            adc_setup(q, n);
            idle[n] = qtest_readl(q, ADC(n) + IDLECONFIG);
            step[n] = qtest_readl(q, ADC(n) + STEPCONFIG0);
            g_assert_cmphex(step[n], !=, 0x40000);
        }
        ctrl = qtest_readl(q, MCU_ADC_CTRL(k));

        lpsc_go(q, 15 + k, DISABLE);
        lpsc_go(q, 15 + k, ENABLE);
        for (int n = 0; n < 2; n++) {
            assert_kept(q, n, idle[n], step[n]);
        }

        lpsc_go(q, 15 + k, SWRSTDISABLE);
        lpsc_go(q, 15 + k, ENABLE);
        assert_reset(q, k);
        assert_kept(q, !k, idle[!k], step[!k]);
        g_assert_cmphex(qtest_readl(q, MCU_ADC_CTRL(k)), ==, ctrl);
        qtest_quit(q);
    }
}

/* A GO that leaves the LPSC in Enable is no module reset */
static void test_enable_go_keeps(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint32_t idle, step;

    lpsc_go(q, 15, ENABLE);
    adc_setup(q, 0);
    idle = qtest_readl(q, ADC(0) + IDLECONFIG);
    step = qtest_readl(q, ADC(0) + STEPCONFIG0);
    lpsc_go(q, 15, ENABLE);
    assert_kept(q, 0, idle, step);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-adc-lpsc/off-resets", test_off_resets);
    qtest_add_func("/j784s4-adc-lpsc/enable-go-keeps", test_enable_go_keeps);
    return g_test_run();
}
