/*
 * QTest: WKUP_UART0 and MCU_MCAN0/1 are reset by their WKUP PSC0 LPSC's
 * module reset
 *
 * TRM SPRUJ52E 5.3.2 Table 5-28: WKUP PSC0 psc_mod_wklp_wkup_gpio_rst
 * drives WKUP_UART_0 usart_mod_g_rst_n, psc_mod_wklp_mcu_mcan_0/1 drive
 * MCU_MCANSS_0/1 mcanss_rst_mod_g_rst_n; 5.2.2 Table 5-13: LPSC 3
 * (WKUP_GPIO0/1, WKUP_I2C0, WKUP_UART0), 8 MCU_MCAN0, 9 MCU_MCAN1, PD 0.
 * A GO into SwRstDisable brings that LPSC's modules back to their reset
 * values; a GO into Disable keeps them, and the other LPSCs' modules are
 * untouched.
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
#define LPSC_WKUP_GPIO  3
#define LPSC_MCU_MCAN0  8

/* WKUP_UART0 (16550 layout) */
#define WKUP_UART0      0x42300000ULL
#define DLL             0x00
#define LCR             0x0c
#define MDR1            0x20
#define SCR             0x40

/* MCU_MCAN0/1 cores: MCANSS at 0x40520000 + n * 0x40000, core +8000h */
#define CORE(n)         (0x40528000ULL + (n) * 0x40000ULL)
#define CCCR            0x18
#define NBTP            0x1c
#define INIT            0x1
#define CCE             0x2
#define NBTP_RESET      0x06000a03
#define NBTP_500K       (138 << 8 | 19)

static void lpsc_go(QTestState *q, int m, uint32_t next)
{
    qtest_writel(q, PSC_MDCTL(m), (qtest_readl(q, PSC_MDCTL(m)) & ~0x1fu) |
                 next);
    qtest_writel(q, PSC_PTCMD, 1u << PD_WKUP);
    g_assert_cmphex(qtest_readl(q, PSC_MDSTAT(m)) & 0x1f, ==, next);
}

static void uart_setup(QTestState *q)
{
    qtest_writel(q, WKUP_UART0 + LCR, 0x80);
    qtest_writel(q, WKUP_UART0 + DLL, 26);
    qtest_writel(q, WKUP_UART0 + LCR, 0x03);
    qtest_writel(q, WKUP_UART0 + MDR1, 0);
    qtest_writel(q, WKUP_UART0 + SCR, 0x5a);
}

static bool uart_kept(QTestState *q)
{
    bool ok = qtest_readl(q, WKUP_UART0 + MDR1) == 0 &&
              qtest_readl(q, WKUP_UART0 + LCR) == 0x03 &&
              qtest_readl(q, WKUP_UART0 + SCR) == 0x5a;

    qtest_writel(q, WKUP_UART0 + LCR, 0x80);
    ok = ok && qtest_readl(q, WKUP_UART0 + DLL) == 26;
    qtest_writel(q, WKUP_UART0 + LCR, 0x03);
    return ok;
}

static void assert_uart_reset(QTestState *q)
{
    g_assert_cmphex(qtest_readl(q, WKUP_UART0 + MDR1), ==, 7);
    g_assert_cmphex(qtest_readl(q, WKUP_UART0 + LCR), ==, 0);
    g_assert_cmphex(qtest_readl(q, WKUP_UART0 + SCR), ==, 0);
    qtest_writel(q, WKUP_UART0 + LCR, 0x80);
    g_assert_cmphex(qtest_readl(q, WKUP_UART0 + DLL), ==, 0);
    qtest_writel(q, WKUP_UART0 + LCR, 0);
}

static void can_setup(QTestState *q, int n)
{
    qtest_writel(q, CORE(n) + CCCR, INIT);
    qtest_writel(q, CORE(n) + CCCR, INIT | CCE);
    qtest_writel(q, CORE(n) + NBTP, NBTP_500K);
    g_assert_cmphex(qtest_readl(q, CORE(n) + NBTP), ==, NBTP_500K);
}

static bool can_kept(QTestState *q, int n)
{
    return qtest_readl(q, CORE(n) + NBTP) == NBTP_500K &&
           (qtest_readl(q, CORE(n) + CCCR) & (INIT | CCE)) == (INIT | CCE);
}

static void assert_can_reset(QTestState *q, int n)
{
    g_assert_cmphex(qtest_readl(q, CORE(n) + NBTP), ==, NBTP_RESET);
    g_assert_cmphex(qtest_readl(q, CORE(n) + CCCR) & (INIT | CCE), ==, INIT);
}

static QTestState *start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    lpsc_go(q, LPSC_WKUP_GPIO, ENABLE);
    lpsc_go(q, LPSC_MCU_MCAN0, ENABLE);
    lpsc_go(q, LPSC_MCU_MCAN0 + 1, ENABLE);
    uart_setup(q);
    can_setup(q, 0);
    can_setup(q, 1);
    return q;
}

/* LPSC 3: Disable keeps WKUP_UART0, SwRstDisable resets it only */
static void test_wkup_uart0(void)
{
    QTestState *q = start();

    lpsc_go(q, LPSC_WKUP_GPIO, DISABLE);
    lpsc_go(q, LPSC_WKUP_GPIO, ENABLE);
    g_assert_true(uart_kept(q));

    lpsc_go(q, LPSC_WKUP_GPIO, SWRSTDISABLE);
    lpsc_go(q, LPSC_WKUP_GPIO, ENABLE);
    assert_uart_reset(q);
    g_assert_true(can_kept(q, 0));
    g_assert_true(can_kept(q, 1));
    qtest_quit(q);
}

/* LPSC 8/9: each resets its own MCU_MCAN only, on SwRstDisable */
static void test_mcu_mcan(void)
{
    for (int k = 0; k < 2; k++) {
        QTestState *q = start();

        lpsc_go(q, LPSC_MCU_MCAN0 + k, DISABLE);
        lpsc_go(q, LPSC_MCU_MCAN0 + k, ENABLE);
        g_assert_true(can_kept(q, k));

        lpsc_go(q, LPSC_MCU_MCAN0 + k, SWRSTDISABLE);
        lpsc_go(q, LPSC_MCU_MCAN0 + k, ENABLE);
        assert_can_reset(q, k);
        g_assert_true(can_kept(q, !k));
        g_assert_true(uart_kept(q));
        qtest_quit(q);
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/wkup-lpsc/wkup-uart0", test_wkup_uart0);
    qtest_add_func("/j784s4/wkup-lpsc/mcu-mcan", test_mcu_mcan);
    return g_test_run();
}
