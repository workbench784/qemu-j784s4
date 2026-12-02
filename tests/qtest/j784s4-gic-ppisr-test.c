/*
 * QTest: the J784S4 GIC-500's GICR_PPISR follows the PPI input lines
 * (register workbook sheet 124_COMPUTE_CLUSTER0_GIC500SS: GICR_PPISR at
 * SGI frame + C080h, bits 31:16 = status of PPIs ID16-ID31, reset 0;
 * TRM SPRUJ52E 9.2.1.2.2: the PPIs are wired inputs of each core's
 * redistributor).
 *
 * /j784s4-gic-ppisr/level: each PPI input of A72 core 0 driven high shows
 *   as bit INTID of that core's GICR_PPISR while the line is high and
 *   reads 0 again once it drops; two lines high show two bits; the other
 *   cores' registers stay 0; bits 15:0 (SGIs have no input line) stay 0.
 * /j784s4-gic-ppisr/per-core: the last core's PPI shows in its own
 *   redistributor only.
 * /j784s4-gic-ppisr/read-only: a write changes nothing, with the line low
 *   or high.
 *
 * The lines are driven at the GIC's own PPI inputs (qtest irq injection);
 * no guest code runs, so the cores' timers, PMU and maintenance outputs
 * that share these inputs stay low.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define GICR_SGI(n)     (0x01900000ULL + 0x20000ULL * (n) + 0x10000)
#define GICR_PPISR      0xc080

#define NUM_CORES       8       /* A72 cores, one redistributor each */
#define NUM_SPI         960     /* GIC inputs 0-959 are SPIs ID32-ID991 */
#define GIC_PATH        "/machine/soc/gic"

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm");
}

/* PPI @intid (16-31) input line of core @core */
static void ppi_set(QTestState *qts, int core, int intid, int level)
{
    qtest_set_irq_in(qts, GIC_PATH, NULL, NUM_SPI + 32 * core + intid, level);
}

static uint32_t ppisr(QTestState *qts, int core)
{
    return qtest_readl(qts, GICR_SGI(core) + GICR_PPISR);
}

static void test_level(void)
{
    QTestState *qts = start();

    for (int c = 0; c < NUM_CORES; c++) {
        g_assert_cmphex(ppisr(qts, c), ==, 0);
    }
    for (int id = 16; id < 32; id++) {
        ppi_set(qts, 0, id, 1);
        g_assert_cmphex(ppisr(qts, 0), ==, 1u << id);
        for (int c = 1; c < NUM_CORES; c++) {
            g_assert_cmphex(ppisr(qts, c), ==, 0);
        }
        /* still high: the bit is the line, not a latch cleared by a read */
        g_assert_cmphex(ppisr(qts, 0), ==, 1u << id);
        ppi_set(qts, 0, id, 0);
        g_assert_cmphex(ppisr(qts, 0), ==, 0);
    }

    /* two lines: each bit follows its own line */
    ppi_set(qts, 0, 27, 1);
    ppi_set(qts, 0, 30, 1);
    g_assert_cmphex(ppisr(qts, 0), ==, (1u << 27) | (1u << 30));
    ppi_set(qts, 0, 27, 0);
    g_assert_cmphex(ppisr(qts, 0), ==, 1u << 30);
    ppi_set(qts, 0, 30, 0);
    g_assert_cmphex(ppisr(qts, 0), ==, 0);
    qtest_quit(qts);
}

static void test_per_core(void)
{
    QTestState *qts = start();
    const int last = NUM_CORES - 1;

    ppi_set(qts, last, 23, 1);
    for (int c = 0; c < NUM_CORES; c++) {
        g_assert_cmphex(ppisr(qts, c), ==, c == last ? 1u << 23 : 0);
    }
    ppi_set(qts, 1, 16, 1);
    g_assert_cmphex(ppisr(qts, 1), ==, 1u << 16);
    g_assert_cmphex(ppisr(qts, last), ==, 1u << 23);
    g_assert_cmphex(ppisr(qts, 0), ==, 0);
    ppi_set(qts, last, 23, 0);
    g_assert_cmphex(ppisr(qts, last), ==, 0);
    g_assert_cmphex(ppisr(qts, 1), ==, 1u << 16);
    ppi_set(qts, 1, 16, 0);
    g_assert_cmphex(ppisr(qts, 1), ==, 0);
    qtest_quit(qts);
}

static void test_read_only(void)
{
    QTestState *qts = start();

    qtest_writel(qts, GICR_SGI(0) + GICR_PPISR, 0xffffffff);
    g_assert_cmphex(ppisr(qts, 0), ==, 0);
    ppi_set(qts, 0, 29, 1);
    qtest_writel(qts, GICR_SGI(0) + GICR_PPISR, 0);
    g_assert_cmphex(ppisr(qts, 0), ==, 1u << 29);
    qtest_writel(qts, GICR_SGI(0) + GICR_PPISR, 0xffffffff);
    g_assert_cmphex(ppisr(qts, 0), ==, 1u << 29);
    ppi_set(qts, 0, 29, 0);
    g_assert_cmphex(ppisr(qts, 0), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-gic-ppisr/level", test_level);
    qtest_add_func("/j784s4-gic-ppisr/per-core", test_per_core);
    qtest_add_func("/j784s4-gic-ppisr/read-only", test_read_only);
    return g_test_run();
}
