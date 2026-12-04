/*
 * QTest: the MAIN UARTs are reset by their LPSC's module reset
 *
 * TRM SPRUJ52E 5.3.2 Table 5-28: MAIN PSC0 drives MAIN_UART_0-9
 * usart_mod_g_rst_n; 5.2.2 Table 5-11: LPSC 43 UART0-1, 44 UART2-3,
 * 45 UART4-9 (PD_mcanss, PD 1). A GO into SwRstDisable (module reset
 * asserted) brings every UART of that LPSC back to its reset values
 * (MDR1 7, LCR 0, SCR 0, divisor 0); a GO into Disable keeps them, and
 * the UARTs of the other LPSCs are untouched.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define PSC0            0x00400000ULL
#define PSC_PTCMD       (PSC0 + 0x120)
#define PSC_MDSTAT(j)   (PSC0 + 0x800 + 4 * (j))
#define PSC_MDCTL(j)    (PSC0 + 0xa00 + 4 * (j))
#define PD_MCANSS       1
#define SWRSTDISABLE    0
#define DISABLE         2
#define ENABLE          3
#define UART(n)         (0x02800000ULL + (n) * 0x10000ULL)
#define DLL             0x00
#define LCR             0x0c
#define MDR1            0x20
#define SCR             0x40

static void lpsc_go(QTestState *q, int m, uint32_t next)
{
    qtest_writel(q, PSC_MDCTL(m), (qtest_readl(q, PSC_MDCTL(m)) & ~0x1fu) |
                 next);
    qtest_writel(q, PSC_PTCMD, 1u << PD_MCANSS);
    g_assert_cmphex(qtest_readl(q, PSC_MDSTAT(m)) & 0x1f, ==, next);
}

/* UART @n: divisor 26, LCR 03h, MDR1 0 (16x), SCR @scr */
static void uart_setup(QTestState *q, int n, uint32_t scr)
{
    qtest_writel(q, UART(n) + LCR, 0x80);
    qtest_writel(q, UART(n) + DLL, 26);
    qtest_writel(q, UART(n) + LCR, 0x03);
    qtest_writel(q, UART(n) + MDR1, 0);
    qtest_writel(q, UART(n) + SCR, scr);
}

static bool uart_kept(QTestState *q, int n, uint32_t scr)
{
    bool ok = qtest_readl(q, UART(n) + MDR1) == 0 &&
              qtest_readl(q, UART(n) + LCR) == 0x03 &&
              qtest_readl(q, UART(n) + SCR) == scr;

    qtest_writel(q, UART(n) + LCR, 0x80);
    ok = ok && qtest_readl(q, UART(n) + DLL) == 26;
    qtest_writel(q, UART(n) + LCR, 0x03);
    return ok;
}

static void assert_reset(QTestState *q, int n)
{
    g_assert_cmphex(qtest_readl(q, UART(n) + MDR1), ==, 7);
    g_assert_cmphex(qtest_readl(q, UART(n) + LCR), ==, 0);
    g_assert_cmphex(qtest_readl(q, UART(n) + SCR), ==, 0);
    qtest_writel(q, UART(n) + LCR, 0x80);
    g_assert_cmphex(qtest_readl(q, UART(n) + DLL), ==, 0);
    qtest_writel(q, UART(n) + LCR, 0);
}

/* Each LPSC resets its own UARTs only, on SwRstDisable, not on Disable */
static void test_off_resets(void)
{
    static const struct { int lpsc, first, num; } g[] = {
        { 43, 0, 2 }, { 44, 2, 2 }, { 45, 4, 6 },
    };

    for (int k = 0; k < 3; k++) {
        QTestState *q = qtest_init("-machine j784s4-evm");

        for (int j = 0; j < 3; j++) {
            lpsc_go(q, g[j].lpsc, ENABLE);
        }
        for (int n = 0; n < 10; n++) {
            uart_setup(q, n, 0x50 + n);
        }

        lpsc_go(q, g[k].lpsc, DISABLE);
        lpsc_go(q, g[k].lpsc, ENABLE);
        for (int n = 0; n < 10; n++) {
            g_assert_true(uart_kept(q, n, 0x50 + n));
        }

        lpsc_go(q, g[k].lpsc, SWRSTDISABLE);
        lpsc_go(q, g[k].lpsc, ENABLE);
        for (int n = 0; n < 10; n++) {
            if (n >= g[k].first && n < g[k].first + g[k].num) {
                assert_reset(q, n);
            } else {
                g_assert_true(uart_kept(q, n, 0x50 + n));
            }
        }
        qtest_quit(q);
    }
}

/* A GO that leaves the LPSC in Enable is no module reset */
static void test_enable_go_keeps(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    lpsc_go(q, 44, ENABLE);
    uart_setup(q, 3, 0xa5);
    lpsc_go(q, 44, ENABLE);
    g_assert_true(uart_kept(q, 3, 0xa5));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-uart-lpsc/off-resets", test_off_resets);
    qtest_add_func("/j784s4-uart-lpsc/enable-go-keeps", test_enable_go_keeps);
    return g_test_run();
}
