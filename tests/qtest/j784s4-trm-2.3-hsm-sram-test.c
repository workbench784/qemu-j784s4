/*
 * QTest: behaviour cases of TRM SPRUJ52E 2.3 (WKUP memory map)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TRM 2.3: the HSM SRAM of Table 2-3, WKUP_SMS0_HSM_SRAM0_0
 * (0x43C00000, 128 KB), WKUP_SMS0_HSM_SRAM0_1 (0x43C20000, 64 KB) and
 * WKUP_SMS0_HSM_SRAM1 (0x43C30000, 64 KB), the window of TI's dtb node
 * "hsm" (256 KB), is memory: a word written at the first and last word
 * of each region and a byte inside reads back, the regions do not alias
 * one another, no CBASS error logger (MAIN 0x00B00000, MCU 0x47100000,
 * WKUP 0x42400000: ERR_INTR_RAW_STAT 0x50) records an access, and the
 * words just outside (Table 2-3 holes inside TI's dtb WKUP bus window)
 * keep reading 0 and are null errors: one of the three loggers captures
 * each with its address (EXCEPTION_LOGGING_DATA0 0x2C, TRM 3.2.5), as
 * j784s4-wkup-memmap-test's wkup-hole case. Before this case the window was a
 * log block: reads 0, writes lost.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS    "-machine j784s4-evm"

#define ERR_DATA0       0x2c
#define ERR_RAW         0x50
#define ERR_ENABLED     0x54    /* W1TC: clears RAW, rearms the capture */

typedef struct {
    const char *name;
    uint64_t base, size;
} Region;

/* TRM SPRUJ52E Table 2-3 */
static const Region hsm_sram[] = {
    { "WKUP_SMS0_HSM_SRAM0_0", 0x43c00000ULL, 0x20000ULL },
    { "WKUP_SMS0_HSM_SRAM0_1", 0x43c20000ULL, 0x10000ULL },
    { "WKUP_SMS0_HSM_SRAM1",   0x43c30000ULL, 0x10000ULL },
};

static const uint64_t loggers[] = {
    0x00b00000ULL, 0x47100000ULL, 0x42400000ULL,
};

static void assert_no_cbass_error(QTestState *qts)
{
    for (size_t i = 0; i < ARRAY_SIZE(loggers); i++) {
        g_assert_cmphex(qtest_readl(qts, loggers[i] + ERR_RAW), ==, 0);
    }
}

/* A hole word: reads 0, writes lost, one logger captures its address */
static void check_hole(QTestState *qts, uint64_t addr)
{
    unsigned hits = 0;

    qtest_writel(qts, addr, 0x11223344);
    g_assert_cmphex(qtest_readl(qts, addr), ==, 0);
    for (size_t i = 0; i < ARRAY_SIZE(loggers); i++) {
        if (qtest_readl(qts, loggers[i] + ERR_RAW) & 1) {
            g_assert_cmphex(qtest_readl(qts, loggers[i] + ERR_DATA0), ==,
                            (uint32_t)addr);
            qtest_writel(qts, loggers[i] + ERR_ENABLED, 1);
            hits++;
        }
    }
    g_assert_cmpuint(hits, ==, 1);
    assert_no_cbass_error(qts);
}

/* A6: HSM SRAM is read/write memory at TI's addresses */
static void test_hsm_sram(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    assert_no_cbass_error(qts);
    for (size_t i = 0; i < ARRAY_SIZE(hsm_sram); i++) {
        const Region *r = &hsm_sram[i];

        g_test_message("%s 0x%" PRIx64, r->name, r->base);
        qtest_writel(qts, r->base, 0x48530000u + i);
        qtest_writel(qts, r->base + r->size - 4, 0xa5c30000u + i);
        qtest_writeb(qts, r->base + r->size / 2 + 1, 0x5a);
    }
    for (size_t i = 0; i < ARRAY_SIZE(hsm_sram); i++) {
        const Region *r = &hsm_sram[i];

        g_assert_cmphex(qtest_readl(qts, r->base), ==, 0x48530000u + i);
        g_assert_cmphex(qtest_readl(qts, r->base + r->size - 4), ==,
                        0xa5c30000u + i);
        g_assert_cmphex(qtest_readl(qts, r->base + r->size / 2), ==,
                        0x00005a00u);
    }

    assert_no_cbass_error(qts);

    /* the 256 KB window ends where Table 2-3 says: holes around it */
    check_hole(qts, 0x43bffffcULL);
    check_hole(qts, 0x43c40000ULL);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-trm-2.3-hsm-sram/hsm-sram", test_hsm_sram);
    return g_test_run();
}
