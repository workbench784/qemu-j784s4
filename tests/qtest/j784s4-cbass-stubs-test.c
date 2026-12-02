/*
 * QTest: the J784S4 CBASS _ERR blocks other than MAIN/MCU/WKUP_CBASS0 and
 * the CBASS QoS registers (the implementer's tests).
 *
 * TI's text: the register workbook 20250808 _ERR sheets (ERR_PID, the
 * interrupt registers: RAW_STAT W1TS, ENABLED_STAT W1TC, ENABLE_SET,
 * ENABLE_CLR) and _QOS sheets (resets, R/W fields); the appendix's
 * interrupt inputs (<CBASS>_DEFAULT_ERR_INTR_OUT_0 at GIC500SS SPI_IN
 * 792, 793, 921, 953 = SPI 760, 761, 889, 921); TRM SPRUJ52E 3.2.1
 * l.134-140 (QoS priority read-back sequence).
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

static const struct {
    uint64_t base;
    uint32_t pid;
    int spi;
} blocks[] = {
    { 0x00b04000, 0x6600d101, 760 }, { 0x00b08000, 0x6600d101, 921 },
    { 0x02a80000, 0x6600d101, 889 }, { 0x02a83000, 0x66000902, 761 },
    { 0x02a84000, 0x6600d101, 761 }, { 0x02a85000, 0x6600d101, 761 },
    { 0x02a86000, 0x6600d101, 761 }, { 0x02a88000, 0x6600d101, 761 },
    { 0x02a89000, 0x6600d101, 761 }, { 0x02a8c000, 0x6600d101, 761 },
    { 0x02a8d000, 0x6600d101, 761 }, { 0x02a8f000, 0x6600d101, 761 },
    { 0x02a90000, 0x6600d101, 761 }, { 0x02a91000, 0x6600d101, 761 },
    { 0x02a92000, 0x6600d101, 761 }, { 0x02a94000, 0x6600d101, 761 },
    { 0x02a95000, 0x6600d101, 761 }, { 0x02a97000, 0x6600d101, 761 },
    { 0x02a98000, 0x6600d101, 761 }, { 0x47104000, 0x6600d101, 889 },
    { 0x47108000, 0x6600d101, 921 }, { 0x42404000, 0x6600d101, 921 },
};

/*
 * Each GIC SPI's OR gate (cbass-err-or-<spi>, its output to the GIC
 * input of that SPI) seen through qtest's interception, one gate a run
 * (qtest intercepts one device at a time).
 */
static void test_err_gate(const void *data)
{
    int spi = GPOINTER_TO_INT(data);
    QTestState *qts = qtest_init("-machine j784s4-evm");
    g_autofree char *gate = g_strdup_printf("/machine/soc/cbass-err-or-%d",
                                            spi);
    int n = 0;

    qtest_irq_intercept_out(qts, gate);
    for (int i = 0; i < ARRAY_SIZE(blocks); i++) {
        uint64_t b = blocks[i].base;

        if (blocks[i].spi != spi) {
            continue;
        }
        n++;
        g_assert_cmphex(qtest_readl(qts, b), ==, blocks[i].pid);
        for (uint32_t off = 0x04; off <= 0x60; off += 4) {
            g_assert_cmphex(qtest_readl(qts, b + off), ==, 0);
        }
        /* DESTINATION_ID 7:0 R/W */
        qtest_writel(qts, b + 0x04, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + 0x04), ==, 0xff);
        qtest_writel(qts, b + 0x04, 0);
        /* RAW_STAT W1TS: set, not enabled: no interrupt */
        qtest_writel(qts, b + 0x50, 1);
        g_assert_cmphex(qtest_readl(qts, b + 0x50), ==, 1);
        g_assert_cmphex(qtest_readl(qts, b + 0x54), ==, 0);
        g_assert_false(qtest_get_irq(qts, 0));
        /* ENABLE_SET: enabled, the SPI's gate high */
        qtest_writel(qts, b + 0x58, 1);
        g_assert_cmphex(qtest_readl(qts, b + 0x58), ==, 1);
        g_assert_cmphex(qtest_readl(qts, b + 0x54), ==, 1);
        g_assert_true(qtest_get_irq(qts, 0));
        /* ENABLED_STAT W1TC clears the raw status: line low */
        qtest_writel(qts, b + 0x54, 1);
        g_assert_cmphex(qtest_readl(qts, b + 0x50), ==, 0);
        g_assert_false(qtest_get_irq(qts, 0));
        /* ENABLE_CLR */
        qtest_writel(qts, b + 0x5c, 1);
        g_assert_cmphex(qtest_readl(qts, b + 0x58), ==, 0);
        qtest_writel(qts, b + 0x50, 1);
        g_assert_false(qtest_get_irq(qts, 0));
        qtest_writel(qts, b + 0x54, 1);
    }
    g_assert_cmpint(n, >, 0);
    qtest_quit(qts);
}

/*
 * QoS: a _QOS MAP register (MCU_CBASS0's, the MCU R5 CPU0 read port)
 * resets as the sheet gives, stores only its R/W fields, and follows the
 * TRM's priority sequence (write 7, read 7, write 0, read 0).
 */
static void test_qos(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    /* MCU_CBASS0 QoS, IPULSAR_SL_MCU_0_CPU0_RMST_MAP0: reset 7000h, R/W 3fff7ff0h */
    uint64_t map0 = 0x45d10000ULL + 0x100;

    g_assert_cmphex(qtest_readl(qts, map0), ==, 0x7000);
    qtest_writel(qts, map0, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, map0), ==, 0x3fff7ff0);
    /* EPRIORITY 14:12: 7 then 0 reads back: the register is implemented */
    qtest_writel(qts, map0, 0x7000);
    g_assert_cmphex(qtest_readl(qts, map0) >> 12 & 7, ==, 7);
    qtest_writel(qts, map0, 0);
    g_assert_cmphex(qtest_readl(qts, map0) >> 12 & 7, ==, 0);
    /* an offset between registers reads 0, a write is ignored */
    qtest_writel(qts, map0 + 4, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, map0 + 4), ==, 0);
    /* a system reset restores the reset value */
    qtest_writel(qts, map0, 0x1230);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, map0), ==, 0x7000);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_data_func("/j784s4-cbass-stubs/err-760", GINT_TO_POINTER(760),
                        test_err_gate);
    qtest_add_data_func("/j784s4-cbass-stubs/err-761", GINT_TO_POINTER(761),
                        test_err_gate);
    qtest_add_data_func("/j784s4-cbass-stubs/err-889", GINT_TO_POINTER(889),
                        test_err_gate);
    qtest_add_data_func("/j784s4-cbass-stubs/err-921", GINT_TO_POINTER(921),
                        test_err_gate);
    qtest_add_func("/j784s4-cbass-stubs/qos", test_qos);
    return g_test_run();
}
