/*
 * QTest: J784S4 I/O behaviours from TI's documentation (the UART modem
 * line case is /j784s4-misc-blocks-behav/uart-modem-mcu-wkup)
 *
 * - /j784s4-io-behav/mcspi/tx-empty-latch: TRM 12.1.5
 *   D35, the TX half (TRM 12.1.5.3.7.1.1): a TX write serves TXx_EMPTY
 *   (CHSTAT TXS goes 0) but leaves the IRQSTATUS bit and the line set
 *   until software writes the bit with 1. The RX half: /ti-mcspi/irq.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define SPI0            0x02100000ULL   /* main_spi0 */
#define SPI0_GIC        184
#define SYSCONFIG       0x110
#define SYSSTATUS       0x114
#define IRQSTATUS       0x118
#define IRQENABLE       0x11c
#define MODULCTRL       0x128
#define CHCONF(n)       (0x12c + 0x14 * (n))
#define CHSTAT(n)       (0x130 + 0x14 * (n))
#define CHCTRL(n)       (0x134 + 0x14 * (n))
#define TX(n)           (0x138 + 0x14 * (n))
#define CHCONF_WL(b)    (((b) - 1) << 7)
#define CHCONF_EPOL     (1u << 6)
#define CHCONF_TX_ONLY  (2u << 12)
#define CHCONF_IS       (1u << 18)
#define CHCONF_DPE1     (1u << 17)
#define CHCONF_FORCE    (1u << 20)
#define CHSTAT_TXS      (1u << 1)
#define IRQ_TX_EMPTY(n) (1u << (4 * (n)))

static uint32_t srd(QTestState *qts, uint32_t off)
{
    return qtest_readl(qts, SPI0 + off);
}

static void swr(QTestState *qts, uint32_t off, uint32_t v)
{
    qtest_writel(qts, SPI0 + off, v);
}

static void test_mcspi_tx_empty_latch(void)
{
    /* bit timing on (the default): a word takes its time in the shifter */
    QTestState *qts = qtest_init(
        "-machine j784s4-evm "
        "-device spi-logger,bus=main_spi0,cs=1,pattern=5a");
    uint32_t conf = CHCONF_WL(32) | CHCONF_EPOL | CHCONF_IS | CHCONF_DPE1 |
                    CHCONF_TX_ONLY | CHCONF_FORCE;
    int n;

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    swr(qts, SYSCONFIG, 0x15 | 0x2);            /* soft reset */
    g_assert_cmphex(srd(qts, SYSSTATUS), ==, 1);
    swr(qts, MODULCTRL, 0x1);                   /* single, controller */
    swr(qts, IRQSTATUS, 0xffffffff);
    swr(qts, IRQENABLE, IRQ_TX_EMPTY(1));
    swr(qts, CHCONF(1), conf);
    swr(qts, CHCTRL(1), 1);
    /* the enable makes TX1 empty: the event, the line high */
    g_assert_true(srd(qts, CHSTAT(1)) & CHSTAT_TXS);
    g_assert_true(srd(qts, IRQSTATUS) & IRQ_TX_EMPTY(1));
    g_assert_true(qtest_get_irq(qts, SPI0_GIC));

    /* serve it: TX writes until TX1 is full (one word may go on) */
    for (n = 0; n < 2 && (srd(qts, CHSTAT(1)) & CHSTAT_TXS); n++) {
        swr(qts, TX(1), 0x12345678 + n);
    }
    g_assert_false(srd(qts, CHSTAT(1)) & CHSTAT_TXS);   /* source gone */
    g_assert_true(srd(qts, IRQSTATUS) & IRQ_TX_EMPTY(1)); /* status kept */
    g_assert_true(qtest_get_irq(qts, SPI0_GIC));
    /* the line drops only at the write of 1 */
    swr(qts, IRQSTATUS, IRQ_TX_EMPTY(1));
    g_assert_false(srd(qts, IRQSTATUS) & IRQ_TX_EMPTY(1));
    g_assert_false(qtest_get_irq(qts, SPI0_GIC));

    /* the shifter takes the word: TX1 empty again, a new event */
    for (n = 0; n < 1000 && !(srd(qts, CHSTAT(1)) & CHSTAT_TXS); n++) {
        qtest_clock_step(qts, 10000);
    }
    g_assert_true(srd(qts, CHSTAT(1)) & CHSTAT_TXS);
    g_assert_true(srd(qts, IRQSTATUS) & IRQ_TX_EMPTY(1));
    g_assert_true(qtest_get_irq(qts, SPI0_GIC));
    swr(qts, IRQENABLE, 0);
    g_assert_false(qtest_get_irq(qts, SPI0_GIC));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-io-behav/mcspi/tx-empty-latch",
                   test_mcspi_tx_empty_latch);
    return g_test_run();
}
