/*
 * QTest for the J784S4 DMPAC0_INTD_0 interrupt distributor (ti-k3-dmpac-intd)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TI: register workbook J784S4_Registers_Public_20250808 sheet
 * 92_DMPAC0_INTD_0 (offsets, resets, field access, the event bits);
 * TRM SPRUJ52E 6.7.2.4 (the CP_INTD rules); appendix "Interrupts
 * (outputs)" (SYSTEM_INTR_LEVEL_OUT_0/1 to GIC SPI_IN 206/207).
 * Every one of the 119 registers is read at reset; each behaviour the
 * model claims is measured.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS    "-machine j784s4-evm,offscope-alarm=off"
#define BASE            0x0f401000ULL
#define INTD_PATH       "/machine/soc/dmpac-intd"
#define GIC_PATH        "/machine/soc/gic"
#define GIC_LINE(n)     (206 - 32 + (n))    /* SPI_IN 206 + n */

#define REVISION        0x000
#define EOI             0x010
#define VECTOR          0x014
#define VECTOR_LINE(set, n) (0xa80 + 4 * (2 * (set) + (n)))
#define ENABLE(set, n, k)   (0x100 + 0x38 * (set) + 0x1c * (n) + 4 * (k))
#define ENABLE_CLR(set, n, k) (ENABLE(set, n, k) + 0x200)
#define STATUS(set, n, k)   (0x500 + 0x38 * (set) + 0x1c * (n) + 4 * (k))
#define STATUS_CLR(set, n, k) (STATUS(set, n, k) + 0x200)

enum { LEVEL, PULSE };

/* sheet 92: the event bits of each group, and the level-type ones */
static const uint32_t mask[7] = {
    0x03ff001f, 0x0f0f030f, 0x0000000f, 0xffffffff, 0xffffffff,
    0xffffffff, 0x00000003,
};
static const uint32_t level_bits[7] = { 0, 0x000f0000, 0, 0, 0, 0, 0 };

static uint32_t rd(QTestState *qts, uint32_t off)
{
    return qtest_readl(qts, BASE + off);
}

static void wr(QTestState *qts, uint32_t off, uint32_t v)
{
    qtest_writel(qts, BASE + off, v);
}

static void event(QTestState *qts, int n, int level)
{
    qtest_set_irq_in(qts, INTD_PATH, "event", n, level);
}

static void pulse(QTestState *qts, int n)
{
    event(qts, n, 1);
    event(qts, n, 0);
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_irq_intercept_in(qts, GIC_PATH);
    return qts;
}

/* all 119 registers read TI's reset; reserved words between read 0 */
static void test_reset_values(void)
{
    QTestState *qts = start();
    int count = 3;

    g_assert_cmphex(rd(qts, REVISION), ==, 0x6690a200);
    g_assert_cmphex(rd(qts, EOI), ==, 0);
    g_assert_cmphex(rd(qts, VECTOR), ==, 0);
    for (int set = 0; set < 2; set++) {
        for (int n = 0; n < 2; n++) {
            g_assert_cmphex(rd(qts, VECTOR_LINE(set, n)), ==, 0);
            count++;
            for (int k = 0; k < 7; k++) {
                g_assert_cmphex(rd(qts, ENABLE(set, n, k)), ==, 0);
                g_assert_cmphex(rd(qts, ENABLE_CLR(set, n, k)), ==, 0);
                g_assert_cmphex(rd(qts, STATUS(set, n, k)), ==, 0);
                g_assert_cmphex(rd(qts, STATUS_CLR(set, n, k)), ==, 0);
                count += 4;
            }
        }
    }
    g_assert_cmpint(count, ==, 119);
    g_assert_cmphex(rd(qts, 0x004), ==, 0);
    g_assert_cmphex(rd(qts, 0x170), ==, 0);
    g_assert_cmphex(rd(qts, 0xa90), ==, 0);
    g_assert_false(qtest_get_irq(qts, GIC_LINE(0)));
    g_assert_false(qtest_get_irq(qts, GIC_LINE(1)));
    qtest_quit(qts);
}

/* REVISION and the vectors are read-only; EOI_VECTOR keeps bits 7:0 */
static void test_readonly_eoi(void)
{
    QTestState *qts = start();

    wr(qts, REVISION, 0);
    g_assert_cmphex(rd(qts, REVISION), ==, 0x6690a200);
    wr(qts, VECTOR, 0xffffffff);
    g_assert_cmphex(rd(qts, VECTOR), ==, 0);
    for (int i = 0; i < 4; i++) {
        wr(qts, 0xa80 + 4 * i, 0xffffffff);
        g_assert_cmphex(rd(qts, 0xa80 + 4 * i), ==, 0);
    }
    wr(qts, EOI, 0xffffffff);
    g_assert_cmphex(rd(qts, EOI), ==, 0xff);
    wr(qts, EOI, 0x5);
    g_assert_cmphex(rd(qts, EOI), ==, 0x5);
    g_assert_false(qtest_get_irq(qts, GIC_LINE(0)));
    qtest_quit(qts);
}

/* ENABLE (write 1 to set) and ENABLE_CLR (write 1 to clear): one state */
static void test_enable_views(void)
{
    QTestState *qts = start();

    for (int set = 0; set < 2; set++) {
        for (int n = 0; n < 2; n++) {
            for (int k = 0; k < 7; k++) {
                wr(qts, ENABLE(set, n, k), 0xffffffff);
                g_assert_cmphex(rd(qts, ENABLE(set, n, k)), ==, mask[k]);
                g_assert_cmphex(rd(qts, ENABLE_CLR(set, n, k)), ==, mask[k]);
                /* the other words are untouched */
                if (k > 0) {
                    g_assert_cmphex(rd(qts, ENABLE(set, n, k - 1)), ==, 0);
                }
                if (set || n) {
                    g_assert_cmphex(rd(qts, ENABLE(0, 0, k)), ==,
                                    (set == 0 && n == 0) ? mask[k] : 0);
                }
                /* zeros neither set nor clear */
                wr(qts, ENABLE(set, n, k), 0);
                wr(qts, ENABLE_CLR(set, n, k), 0);
                g_assert_cmphex(rd(qts, ENABLE(set, n, k)), ==, mask[k]);
                wr(qts, ENABLE_CLR(set, n, k), 0x1);
                g_assert_cmphex(rd(qts, ENABLE(set, n, k)), ==,
                                mask[k] & ~1u);
                wr(qts, ENABLE_CLR(set, n, k), 0xffffffff);
                g_assert_cmphex(rd(qts, ENABLE_CLR(set, n, k)), ==, 0);
            }
        }
    }
    /* status is not touched by the enables */
    g_assert_cmphex(rd(qts, STATUS(0, 0, 0)), ==, 0);
    qtest_quit(qts);
}

/* STATUS (write 1 to set) and STATUS_CLR (write 1 to clear): one state */
static void test_status_views(void)
{
    QTestState *qts = start();

    for (int set = 0; set < 2; set++) {
        for (int n = 0; n < 2; n++) {
            for (int k = 0; k < 7; k++) {
                uint32_t m = mask[k] & ~level_bits[k];

                wr(qts, STATUS(set, n, k), 0xffffffff);
                g_assert_cmphex(rd(qts, STATUS(set, n, k)), ==, m);
                g_assert_cmphex(rd(qts, STATUS_CLR(set, n, k)), ==, m);
                /* not enabled: the line stays low */
                g_assert_false(qtest_get_irq(qts, GIC_LINE(n)));
                wr(qts, STATUS_CLR(set, n, k), m & -m);
                g_assert_cmphex(rd(qts, STATUS(set, n, k)), ==, m & (m - 1));
                wr(qts, STATUS_CLR(set, n, k), 0xffffffff);
                g_assert_cmphex(rd(qts, STATUS(set, n, k)), ==, 0);
            }
        }
    }
    qtest_quit(qts);
}

/* the line is the OR of STATUS & ENABLE of its two sets */
static void test_line(void)
{
    QTestState *qts = start();

    for (int n = 0; n < 2; n++) {
        for (int set = 0; set < 2; set++) {
            g_assert_false(qtest_get_irq(qts, GIC_LINE(n)));
            wr(qts, STATUS(set, n, 3), 1u << 7);
            g_assert_false(qtest_get_irq(qts, GIC_LINE(n)));
            wr(qts, ENABLE(set, n, 3), 1u << 6);
            g_assert_false(qtest_get_irq(qts, GIC_LINE(n)));
            wr(qts, ENABLE(set, n, 3), 1u << 7);
            g_assert_true(qtest_get_irq(qts, GIC_LINE(n)));
            g_assert_false(qtest_get_irq(qts, GIC_LINE(!n)));
            /* enable off: the status stays, the line drops */
            wr(qts, ENABLE_CLR(set, n, 3), 1u << 7);
            g_assert_false(qtest_get_irq(qts, GIC_LINE(n)));
            g_assert_cmphex(rd(qts, STATUS(set, n, 3)), ==, 1u << 7);
            wr(qts, ENABLE(set, n, 3), 1u << 7);
            g_assert_true(qtest_get_irq(qts, GIC_LINE(n)));
            wr(qts, STATUS_CLR(set, n, 3), 1u << 7);
            g_assert_false(qtest_get_irq(qts, GIC_LINE(n)));
            wr(qts, ENABLE_CLR(set, n, 3), 0xffffffff);
        }
    }
    qtest_quit(qts);
}

/* a pulse-type event latches where enabled at that moment */
static void test_event_latch(void)
{
    QTestState *qts = start();
    const int ev = 33;          /* HTS PIPE_DONE_1: group 1 bit 1 */

    wr(qts, ENABLE(LEVEL, 0, 1), 1u << 1);
    wr(qts, ENABLE(PULSE, 1, 1), 1u << 1);
    pulse(qts, ev);
    g_assert_cmphex(rd(qts, STATUS(LEVEL, 0, 1)), ==, 1u << 1);
    g_assert_cmphex(rd(qts, STATUS(PULSE, 1, 1)), ==, 1u << 1);
    g_assert_cmphex(rd(qts, STATUS(LEVEL, 1, 1)), ==, 0);
    g_assert_cmphex(rd(qts, STATUS(PULSE, 0, 1)), ==, 0);
    g_assert_true(qtest_get_irq(qts, GIC_LINE(0)));
    g_assert_true(qtest_get_irq(qts, GIC_LINE(1)));
    /* STATUS_CLR of one set and line clears only that one */
    wr(qts, STATUS_CLR(LEVEL, 0, 1), 1u << 1);
    g_assert_cmphex(rd(qts, STATUS(LEVEL, 0, 1)), ==, 0);
    g_assert_false(qtest_get_irq(qts, GIC_LINE(0)));
    g_assert_true(qtest_get_irq(qts, GIC_LINE(1)));
    wr(qts, STATUS_CLR(PULSE, 1, 1), 1u << 1);
    g_assert_false(qtest_get_irq(qts, GIC_LINE(1)));
    /* an event while disabled is not captured, enabling later shows none */
    wr(qts, ENABLE_CLR(LEVEL, 0, 1), 1u << 1);
    pulse(qts, ev);
    wr(qts, ENABLE(LEVEL, 0, 1), 1u << 1);
    g_assert_cmphex(rd(qts, STATUS(LEVEL, 0, 1)), ==, 0);
    g_assert_false(qtest_get_irq(qts, GIC_LINE(0)));
    /* latched on 0 -> 1 only: a held input does not set it again */
    event(qts, ev, 1);
    g_assert_cmphex(rd(qts, STATUS(LEVEL, 0, 1)), ==, 1u << 1);
    wr(qts, STATUS_CLR(LEVEL, 0, 1), 1u << 1);
    event(qts, ev, 1);
    g_assert_cmphex(rd(qts, STATUS(LEVEL, 0, 1)), ==, 0);
    event(qts, ev, 0);
    g_assert_cmphex(rd(qts, STATUS(LEVEL, 0, 1)), ==, 0);
    /* the last input, CTSET_PULSE 193, and a DRU channel event */
    wr(qts, ENABLE(LEVEL, 0, 6), 1u << 1);
    wr(qts, ENABLE(LEVEL, 0, 4), 1u << 31);
    pulse(qts, 193);
    pulse(qts, 128 + 31);
    g_assert_cmphex(rd(qts, STATUS(LEVEL, 0, 6)), ==, 1u << 1);
    g_assert_cmphex(rd(qts, STATUS(LEVEL, 0, 4)), ==, 1u << 31);
    /* an input with no event bit (5) does nothing */
    wr(qts, ENABLE(LEVEL, 0, 0), 0xffffffff);
    pulse(qts, 5);
    g_assert_cmphex(rd(qts, STATUS(LEVEL, 0, 0)), ==, 0);
    qtest_quit(qts);
}

/* level-type inputs (48-51): STATUS shows the enabled level, no set/clear */
static void test_level_input(void)
{
    QTestState *qts = start();
    const uint32_t b = 1u << 17;    /* input 49, HTS SPARE_PEND_LEVEL_0 */

    event(qts, 49, 1);
    g_assert_cmphex(rd(qts, STATUS(LEVEL, 0, 1)), ==, 0);
    g_assert_false(qtest_get_irq(qts, GIC_LINE(0)));
    wr(qts, ENABLE(LEVEL, 0, 1), b);
    g_assert_cmphex(rd(qts, STATUS(LEVEL, 0, 1)), ==, b);
    g_assert_true(qtest_get_irq(qts, GIC_LINE(0)));
    wr(qts, STATUS_CLR(LEVEL, 0, 1), b);
    g_assert_cmphex(rd(qts, STATUS(LEVEL, 0, 1)), ==, b);
    g_assert_true(qtest_get_irq(qts, GIC_LINE(0)));
    event(qts, 49, 0);
    g_assert_cmphex(rd(qts, STATUS(LEVEL, 0, 1)), ==, 0);
    g_assert_false(qtest_get_irq(qts, GIC_LINE(0)));
    /* software cannot set it */
    wr(qts, STATUS(LEVEL, 0, 1), b);
    g_assert_cmphex(rd(qts, STATUS(LEVEL, 0, 1)), ==, 0);
    g_assert_false(qtest_get_irq(qts, GIC_LINE(0)));
    /* nor does a pulse of it latch */
    pulse(qts, 49);
    g_assert_cmphex(rd(qts, STATUS(LEVEL, 0, 1)), ==, 0);
    qtest_quit(qts);
}

/* the vectors: the lowest STATUS & ENABLE input of the line, or of all */
static void test_vector(void)
{
    QTestState *qts = start();

    wr(qts, ENABLE(LEVEL, 0, 3), 0xffffffff);
    wr(qts, ENABLE(PULSE, 1, 1), 0xffffffff);
    pulse(qts, 96 + 5);
    g_assert_cmpuint(rd(qts, VECTOR_LINE(LEVEL, 0)), ==, 101);
    g_assert_cmpuint(rd(qts, VECTOR), ==, 101);
    pulse(qts, 56);
    g_assert_cmpuint(rd(qts, VECTOR_LINE(LEVEL, 0)), ==, 101);
    g_assert_cmpuint(rd(qts, VECTOR_LINE(PULSE, 1)), ==, 56);
    g_assert_cmpuint(rd(qts, VECTOR_LINE(LEVEL, 1)), ==, 0);
    g_assert_cmpuint(rd(qts, VECTOR), ==, 56);
    wr(qts, ENABLE_CLR(PULSE, 1, 1), 0xffffffff);
    g_assert_cmpuint(rd(qts, VECTOR_LINE(PULSE, 1)), ==, 0);
    g_assert_cmpuint(rd(qts, VECTOR), ==, 101);
    qtest_quit(qts);
}

/* a system reset brings TI's resets back and drops the lines */
static void test_system_reset(void)
{
    QTestState *qts = start();

    wr(qts, ENABLE(LEVEL, 0, 0), 0x2);
    wr(qts, STATUS(LEVEL, 0, 0), 0x2);
    wr(qts, EOI, 3);
    g_assert_true(qtest_get_irq(qts, GIC_LINE(0)));
    qtest_system_reset(qts);
    g_assert_cmphex(rd(qts, ENABLE(LEVEL, 0, 0)), ==, 0);
    g_assert_cmphex(rd(qts, STATUS(LEVEL, 0, 0)), ==, 0);
    g_assert_cmphex(rd(qts, EOI), ==, 0);
    g_assert_cmphex(rd(qts, REVISION), ==, 0x6690a200);
    g_assert_false(qtest_get_irq(qts, GIC_LINE(0)));
    qtest_quit(qts);
}

/*
 * The SoC wiring of a source: DMPAC0_SDE_0's BLK_DONE / FRAME_DONE reach
 * inputs 16 / 17 (group 0 bits 16-17). A 128x64 frame is 14 blocks.
 */
#define SDE_PATH        "/machine/soc/dmpac-sde"
#define SDE_MMR         0x0f500000ULL
#define SDE_CTRL        0x04
#define SDE_IMGRES      0x0c
#define SDE_SDEEN       (1u << 1)

static void sde_pin(QTestState *qts, const char *name)
{
    qtest_set_irq_in(qts, SDE_PATH, name, 0, 1);
    qtest_set_irq_in(qts, SDE_PATH, name, 0, 0);
}

static void test_sde_source(void)
{
    QTestState *qts = start();

    wr(qts, ENABLE(LEVEL, 0, 0), 3u << 16);
    qtest_writel(qts, SDE_MMR + SDE_IMGRES, 0);
    qtest_writel(qts, SDE_MMR + SDE_CTRL, SDE_SDEEN);
    sde_pin(qts, "hts-init");
    g_assert_cmphex(rd(qts, STATUS(LEVEL, 0, 0)), ==, 0);
    sde_pin(qts, "hts-tstart");
    g_assert_cmphex(rd(qts, STATUS(LEVEL, 0, 0)), ==, 1u << 16);
    g_assert_true(qtest_get_irq(qts, GIC_LINE(0)));
    wr(qts, STATUS_CLR(LEVEL, 0, 0), 1u << 16);
    g_assert_false(qtest_get_irq(qts, GIC_LINE(0)));
    for (int i = 1; i < 14; i++) {
        sde_pin(qts, "hts-tstart");
    }
    g_assert_cmphex(rd(qts, STATUS(LEVEL, 0, 0)), ==, 3u << 16);
    g_assert_true(qtest_get_irq(qts, GIC_LINE(0)));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/dmpac-intd/reset-values", test_reset_values);
    qtest_add_func("/j784s4/dmpac-intd/readonly-eoi", test_readonly_eoi);
    qtest_add_func("/j784s4/dmpac-intd/enable-views", test_enable_views);
    qtest_add_func("/j784s4/dmpac-intd/status-views", test_status_views);
    qtest_add_func("/j784s4/dmpac-intd/line", test_line);
    qtest_add_func("/j784s4/dmpac-intd/event-latch", test_event_latch);
    qtest_add_func("/j784s4/dmpac-intd/level-input", test_level_input);
    qtest_add_func("/j784s4/dmpac-intd/vector", test_vector);
    qtest_add_func("/j784s4/dmpac-intd/system-reset", test_system_reset);
    qtest_add_func("/j784s4/dmpac-intd/sde-source", test_sde_source);
    return g_test_run();
}
