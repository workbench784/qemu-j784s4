/*
 * qtest for the J784S4 VPAC INTD (VPAC_CP_INTD_CFG_INTD_CFG, VPAC + 0x4000;
 * hw/misc/ti-j784s4-vpac.c and ti-j784s4-vpac-top.c.inc): every register
 * of the block in VPAC0 and VPAC1.
 *
 * Values: TI's register workbook J784S4_Registers_Public_20250808 sheet
 * 248_VPAC0, region VPAC_CP_INTD_CFG_INTD_CFG (REVISION 6690A200h, EOI_REG
 * EOI_VECTOR 7:0 R/W, INTR_VECTOR_REG R, per line n 0-5 and group k 0-7 a
 * level set and a pulse set of ENABLE (R/W1TS), ENABLE_CLR (R/W1TC),
 * STATUS (R/W1TS) and STATUS_CLR (R/W1TC); STATUS group 3 bits 16-19,
 * SPARE_PEND_0/1, are R). Behaviour: TRM SPRUJ52E 6.7.2.4 (Table 6-119:
 * ENABLE maps an event to its line, ENABLE_CLR unmaps it, STATUS captures
 * the mapped events that are pending, STATUS_CLR clears a pulse event's
 * pending status; Tables 6-120 to 6-127: the event bits of each group).
 * The events come in through the device's "intd-event" input (32 k + bit),
 * the lines are GIC SPI_IN 200-205 (VPAC0) and 654-659 (VPAC1).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"

#define GIC_PATH        "/machine/soc/gic"
#define VPAC0           0x03800000ULL
#define VPAC1           0x03c00000ULL
#define SPI_VPAC0(n)    (168 + (n))     /* SPI_IN 200 + n */
#define SPI_VPAC1(n)    (622 + (n))     /* SPI_IN 654 + n */

#define INTD_REVISION   0x004000
#define INTD_EOI        0x004010
#define INTD_VECTOR     0x004014
/* set 0 level, 1 pulse; the ENABLE_CLR / STATUS_CLR views at + 0x200 */
#define INTD_EN(set, n, k) (0x004100 + (set) * 0xc0 + (n) * 0x20 + (k) * 4)
#define INTD_ST(set, n, k) (0x004500 + (set) * 0xc0 + (n) * 0x20 + (k) * 4)
#define CLR             0x200
#define INTD_VEC(set, n) (0x004a80 + (set) * 0x18 + (n) * 4)

#define NOUT            6
#define NGRP            8

/* Sheet 248: the event bits of each group (ENABLE / ENABLE_CLR) */
static const uint32_t en_mask[NGRP] = {
    0x07ffffff,     /* 0 VISS, Table 6-120: bits 0-24 + 25-26 */
    0x000001ff,     /* 1 LDC, Table 6-121 */
    0x0000070f,     /* 2 MSC 0-3, NF 8-10, Tables 6-122 / 6-123 */
    0x075ffaff,     /* 3 HTS, Table 6-124 */
    0xffffffff, 0xffffffff, 0xffffffff,     /* 4-6 UTC, Tables 6-125/126 */
    0x0000001f,     /* 7, Table 6-127 */
};
/* STATUS group 3 bits 16-19 (SPARE_PEND_0/1 pulse and level) are R */
#define G3_RO           0x000f0000

static uint32_t st_mask(int k)
{
    return k == 3 ? en_mask[k] & ~G3_RO : en_mask[k];
}

static const char *dev_path(int i)
{
    return i ? "/machine/soc/vpac1" : "/machine/soc/vpac0";
}

static uint64_t base(int i)
{
    return i ? VPAC1 : VPAC0;
}

static int spi(int i, int n)
{
    return i ? SPI_VPAC1(n) : SPI_VPAC0(n);
}

static QTestState *start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    qtest_irq_intercept_in(q, GIC_PATH);
    return q;
}

static uint32_t rd(QTestState *q, int i, uint32_t off)
{
    return qtest_readl(q, base(i) + off);
}

static void wr(QTestState *q, int i, uint32_t off, uint32_t v)
{
    qtest_writel(q, base(i) + off, v);
}

static void event(QTestState *q, int i, int k, int bit)
{
    qtest_set_irq_in(q, dev_path(i), "intd-event", k * 32 + bit, 1);
    qtest_set_irq_in(q, dev_path(i), "intd-event", k * 32 + bit, 0);
}

/* every STATUS word of VPAC i is 0 but (set, n, k), which reads want */
static void check_status_only(QTestState *q, int i, int set, int n, int k,
                              uint32_t want)
{
    for (int s = 0; s < 2; s++) {
        for (int m = 0; m < NOUT; m++) {
            for (int g = 0; g < NGRP; g++) {
                uint32_t w = (s == set && m == n && g == k) ? want : 0;

                g_assert_cmphex(rd(q, i, INTD_ST(s, m, g)), ==, w);
                if (s == set && m == n && g == k) {
                    g_assert_cmphex(rd(q, i, INTD_ST(s, m, g) + CLR), ==, w);
                }
            }
        }
    }
}

/* line n of VPAC i is high, every other line of both VPACs low */
static void check_lines(QTestState *q, int i, int n, bool high)
{
    for (int j = 0; j < 2; j++) {
        for (int m = 0; m < NOUT; m++) {
            bool want = high && j == i && m == n;

            g_assert_cmpint(qtest_get_irq(q, spi(j, m)), ==, want);
        }
    }
}

/*
 * Reset: REVISION 6690A200h, every other INTD word 0 (sheet 248), the six
 * lines of both VPACs low.
 */
static void test_reset(void)
{
    QTestState *q = start();

    for (int i = 0; i < 2; i++) {
        g_assert_cmphex(rd(q, i, INTD_REVISION), ==, 0x6690a200);
        g_assert_cmphex(rd(q, i, INTD_EOI), ==, 0);
        g_assert_cmphex(rd(q, i, INTD_VECTOR), ==, 0);
        for (int set = 0; set < 2; set++) {
            for (int n = 0; n < NOUT; n++) {
                for (int k = 0; k < NGRP; k++) {
                    g_assert_cmphex(rd(q, i, INTD_EN(set, n, k)), ==, 0);
                    g_assert_cmphex(rd(q, i, INTD_EN(set, n, k) + CLR), ==, 0);
                    g_assert_cmphex(rd(q, i, INTD_ST(set, n, k)), ==, 0);
                    g_assert_cmphex(rd(q, i, INTD_ST(set, n, k) + CLR), ==, 0);
                }
                g_assert_cmphex(rd(q, i, INTD_VEC(set, n)), ==, 0);
            }
        }
        for (int n = 0; n < NOUT; n++) {
            g_assert_false(qtest_get_irq(q, spi(i, n)));
        }
    }
    /* REVISION and the vectors are read-only */
    wr(q, 0, INTD_REVISION, 0);
    g_assert_cmphex(rd(q, 0, INTD_REVISION), ==, 0x6690a200);
    wr(q, 0, INTD_VECTOR, 0xffffffff);
    g_assert_cmphex(rd(q, 0, INTD_VECTOR), ==, 0);
    wr(q, 0, INTD_VEC(0, 0), 0xffffffff);
    g_assert_cmphex(rd(q, 0, INTD_VEC(0, 0)), ==, 0);
    qtest_quit(q);
}

/*
 * ENABLE / ENABLE_CLR (Table 6-119): one enable register in two views.
 * A 1 written to ENABLE sets the bit (R/W1TS: a 0 leaves it), a 1 written
 * to ENABLE_CLR clears it (R/W1TC); both views read it; only the group's
 * event bits exist. Each word is its own: no other word changes. With no
 * status pending the line stays low.
 */
static void test_enable_views(void)
{
    QTestState *q = start();

    for (int i = 0; i < 2; i++) {
        for (int set = 0; set < 2; set++) {
            for (int n = 0; n < NOUT; n++) {
                for (int k = 0; k < NGRP; k++) {
                    uint32_t en = INTD_EN(set, n, k), m = en_mask[k];
                    uint32_t lo = m & -m;

                    wr(q, i, en, 0xffffffff);
                    g_assert_cmphex(rd(q, i, en), ==, m);
                    g_assert_cmphex(rd(q, i, en + CLR), ==, m);
                    wr(q, i, en, 0);                    /* W1TS: kept */
                    g_assert_cmphex(rd(q, i, en), ==, m);
                    wr(q, i, en + CLR, lo);
                    g_assert_cmphex(rd(q, i, en), ==, m & ~lo);
                    g_assert_cmphex(rd(q, i, en + CLR), ==, m & ~lo);
                    wr(q, i, en + CLR, 0);              /* W1TC: kept */
                    g_assert_cmphex(rd(q, i, en), ==, m & ~lo);
                    wr(q, i, en, lo);
                    g_assert_cmphex(rd(q, i, en), ==, m);
                    check_lines(q, i, n, false);
                    g_assert_cmphex(rd(q, i, INTD_VEC(set, n)), ==, 0);
                    g_assert_cmphex(rd(q, i, INTD_ST(set, n, k)), ==, 0);
                    /* the line's other words kept their own value */
                    for (int g = 0; g < NGRP; g++) {
                        g_assert_cmphex(rd(q, i, INTD_EN(set, n, g)), ==,
                                        g <= k ? en_mask[g] : 0);
                    }
                    g_assert_cmphex(rd(q, i, INTD_EN(!set, n, k)), ==,
                                    set ? en_mask[k] : 0);
                }
            }
        }
        /* ENABLE_CLR of all ones clears every word */
        for (int set = 0; set < 2; set++) {
            for (int n = 0; n < NOUT; n++) {
                for (int k = 0; k < NGRP; k++) {
                    wr(q, i, INTD_EN(set, n, k) + CLR, 0xffffffff);
                    g_assert_cmphex(rd(q, i, INTD_EN(set, n, k)), ==, 0);
                }
            }
        }
    }
    /* VPAC1's enables are its own */
    wr(q, 1, INTD_EN(0, 0, 0), 1);
    g_assert_cmphex(rd(q, 0, INTD_EN(0, 0, 0)), ==, 0);
    g_assert_cmphex(rd(q, 1, INTD_EN(0, 0, 0)), ==, 1);
    qtest_quit(q);
}

/*
 * STATUS / STATUS_CLR written by software: STATUS R/W1TS sets the group's
 * bits but group 3's SPARE_PEND 16-19 (R); STATUS_CLR R/W1TC clears.
 * A pending bit drives line n only while it is enabled (Table 6-119:
 * ENABLE "allows the corresponding module interrupt event to trigger the
 * respective system interrupt"); ENABLE_CLR drops the line and keeps the
 * status; the line's vector reads 32 x group + bit of the lowest enabled
 * pending event of its set.
 */
static void test_status_sw(void)
{
    QTestState *q = start();

    for (int i = 0; i < 2; i++) {
        for (int set = 0; set < 2; set++) {
            for (int n = 0; n < NOUT; n++) {
                for (int k = 0; k < NGRP; k++) {
                    uint32_t en = INTD_EN(set, n, k), st = INTD_ST(set, n, k);
                    uint32_t sm = st_mask(k);
                    int hi = 31 - clz32(sm), lo = ctz32(sm);

                    wr(q, i, st, 0xffffffff);
                    check_status_only(q, i, set, n, k, sm);
                    check_lines(q, i, n, false);        /* not enabled */
                    g_assert_cmphex(rd(q, i, INTD_VEC(set, n)), ==, 0);

                    wr(q, i, en, BIT(hi));
                    check_lines(q, i, n, true);
                    g_assert_cmphex(rd(q, i, INTD_VEC(set, n)), ==,
                                    k * 32 + hi);
                    g_assert_cmphex(rd(q, i, INTD_VEC(!set, n)), ==, 0);
                    wr(q, i, en, BIT(lo));
                    g_assert_cmphex(rd(q, i, INTD_VEC(set, n)), ==,
                                    k * 32 + lo);

                    /* ENABLE_CLR: line low, status kept */
                    wr(q, i, en + CLR, BIT(lo) | BIT(hi));
                    check_lines(q, i, n, false);
                    g_assert_cmphex(rd(q, i, INTD_VEC(set, n)), ==, 0);
                    check_status_only(q, i, set, n, k, sm);

                    /* STATUS_CLR one bit, a 0 written to STATUS keeps */
                    wr(q, i, en, BIT(hi));
                    wr(q, i, st + CLR, BIT(hi));
                    g_assert_cmphex(rd(q, i, st), ==, sm & ~BIT(hi));
                    check_lines(q, i, n, false);
                    wr(q, i, st, 0);
                    g_assert_cmphex(rd(q, i, st), ==, sm & ~BIT(hi));
                    wr(q, i, st, BIT(hi));
                    check_lines(q, i, n, true);
                    wr(q, i, st + CLR, 0xffffffff);
                    check_status_only(q, i, set, n, k, 0);
                    check_lines(q, i, n, false);
                    wr(q, i, en + CLR, 0xffffffff);
                }
            }
        }
    }
    /* group 3's SPARE_PEND bits are R in STATUS and STATUS_CLR */
    wr(q, 0, INTD_ST(0, 0, 3), G3_RO);
    g_assert_cmphex(rd(q, 0, INTD_ST(0, 0, 3)), ==, 0);
    qtest_quit(q);
}

/*
 * Events (Tables 6-120 to 6-127): an event latches into STATUS of the set
 * and line that have it enabled and nowhere else; the line goes high; the
 * pending status stays after the event (pulse) until STATUS_CLR; the
 * vector names the lowest pending event; an event with its bit not
 * enabled is not captured.
 */
static void test_events(void)
{
    QTestState *q = start();

    for (int i = 0; i < 2; i++) {
        for (int set = 0; set < 2; set++) {
            for (int n = 0; n < NOUT; n++) {
                for (int k = 0; k < NGRP; k++) {
                    uint32_t en = INTD_EN(set, n, k), st = INTD_ST(set, n, k);
                    uint32_t sm = st_mask(k), acc = 0;

                    wr(q, i, en, 0xffffffff);
                    for (int b = 31; b >= 0; b--) {
                        if (!(sm & BIT(b))) {
                            continue;
                        }
                        event(q, i, k, b);
                        acc |= BIT(b);
                        g_assert_cmphex(rd(q, i, st), ==, acc);
                        g_assert_cmphex(rd(q, i, INTD_VEC(set, n)), ==,
                                        k * 32 + b);
                    }
                    check_status_only(q, i, set, n, k, sm);
                    check_lines(q, i, n, true);
                    g_assert_cmphex(rd(q, i, INTD_VEC(!set, n)), ==, 0);
                    /* the other VPAC captured nothing */
                    check_status_only(q, !i, set, n, k, 0);

                    /* cleared; an event not enabled is not captured */
                    wr(q, i, st + CLR, 0xffffffff);
                    check_lines(q, i, n, false);
                    wr(q, i, en + CLR, 0xffffffff);
                    for (int b = 0; b < 32; b++) {
                        if (sm & BIT(b)) {
                            event(q, i, k, b);
                        }
                    }
                    g_assert_cmphex(rd(q, i, st), ==, 0);
                    g_assert_cmphex(rd(q, i, INTD_ST(!set, n, k)), ==, 0);
                    check_lines(q, i, n, false);
                }
            }
        }
    }
    qtest_quit(q);
}

/*
 * Both sets of a line: an event enabled in the level and the pulse set of
 * line n latches in both; the line stays high until both are cleared or
 * unmapped; one event enabled on several lines latches in each.
 */
static void test_sets_and_lines(void)
{
    QTestState *q = start();

    for (int i = 0; i < 2; i++) {
        wr(q, i, INTD_EN(0, 2, 1), BIT(6));     /* LDC FR_DONE, level */
        wr(q, i, INTD_EN(1, 2, 1), BIT(6));     /* and pulse set */
        wr(q, i, INTD_EN(1, 4, 1), BIT(6));     /* and line 4 */
        event(q, i, 1, 6);
        g_assert_cmphex(rd(q, i, INTD_ST(0, 2, 1)), ==, BIT(6));
        g_assert_cmphex(rd(q, i, INTD_ST(1, 2, 1)), ==, BIT(6));
        g_assert_cmphex(rd(q, i, INTD_ST(1, 4, 1)), ==, BIT(6));
        g_assert_cmphex(rd(q, i, INTD_ST(0, 4, 1)), ==, 0);
        g_assert_true(qtest_get_irq(q, spi(i, 2)));
        g_assert_true(qtest_get_irq(q, spi(i, 4)));
        g_assert_cmphex(rd(q, i, INTD_VEC(0, 2)), ==, 32 + 6);
        g_assert_cmphex(rd(q, i, INTD_VEC(1, 2)), ==, 32 + 6);
        wr(q, i, INTD_ST(0, 2, 1) + CLR, BIT(6));
        g_assert_true(qtest_get_irq(q, spi(i, 2)));     /* pulse set */
        g_assert_cmphex(rd(q, i, INTD_VEC(0, 2)), ==, 0);
        wr(q, i, INTD_EN(1, 2, 1) + CLR, BIT(6));
        g_assert_false(qtest_get_irq(q, spi(i, 2)));
        g_assert_true(qtest_get_irq(q, spi(i, 4)));
        wr(q, i, INTD_ST(1, 4, 1) + CLR, BIT(6));
        g_assert_false(qtest_get_irq(q, spi(i, 4)));
        /* re-enabling a still pending bit raises the line again */
        wr(q, i, INTD_EN(1, 2, 1), BIT(6));
        g_assert_true(qtest_get_irq(q, spi(i, 2)));
        wr(q, i, INTD_ST(1, 2, 1) + CLR, BIT(6));
        g_assert_false(qtest_get_irq(q, spi(i, 2)));
    }
    qtest_quit(q);
}

/*
 * EOI_REG: EOI_VECTOR 7:0 R/W, 31:8 reserved (sheet 248); a write changes
 * no status and no line (the VPAC lines are levels, TRM 6.7.2.4).
 */
static void test_eoi(void)
{
    QTestState *q = start();

    for (int i = 0; i < 2; i++) {
        wr(q, i, INTD_EN(0, 0, 3), BIT(0));
        event(q, i, 3, 0);                      /* PIPE_DONE_0 */
        g_assert_true(qtest_get_irq(q, spi(i, 0)));
        wr(q, i, INTD_EOI, 0xffffffff);
        g_assert_cmphex(rd(q, i, INTD_EOI), ==, 0xff);
        g_assert_cmphex(rd(q, !i, INTD_EOI), ==, i ? 0x23 : 0);
        g_assert_true(qtest_get_irq(q, spi(i, 0)));
        g_assert_cmphex(rd(q, i, INTD_ST(0, 0, 3)), ==, BIT(0));
        wr(q, i, INTD_EOI, 0x123);
        g_assert_cmphex(rd(q, i, INTD_EOI), ==, 0x23);
        wr(q, i, INTD_ST(0, 0, 3) + CLR, BIT(0));
        g_assert_false(qtest_get_irq(q, spi(i, 0)));
        g_assert_cmphex(rd(q, i, INTD_EOI), ==, 0x23);
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-vpac-intd/reset", test_reset);
    qtest_add_func("/j784s4-vpac-intd/enable-views", test_enable_views);
    qtest_add_func("/j784s4-vpac-intd/status-sw", test_status_sw);
    qtest_add_func("/j784s4-vpac-intd/events", test_events);
    qtest_add_func("/j784s4-vpac-intd/sets-and-lines", test_sets_and_lines);
    qtest_add_func("/j784s4-vpac-intd/eoi", test_eoi);
    return g_test_run();
}
