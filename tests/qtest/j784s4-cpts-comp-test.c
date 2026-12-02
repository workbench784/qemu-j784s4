/*
 * QTests for the CPTS compare output in toggle mode (ti-k3-cpts, the
 * CPTS of NAVSS0, main_cpts, on j784s4-evm; CPSW0's CPTS is the same
 * model): TRM SPRUJ52E 11.1.2.6.2 and 12.2.2.3.7.9.3. The rows
 * TRM 11.1.2 and
 * TRM 12.2.2 had no case that shows one RCLK:
 * TS_COMP_NUDGE FFh takes exactly one RCLK period off a single high or
 * low time, 01h adds exactly one, and with TS_COMP_POLARITY 0 the
 * toggling output is asserted low.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Offsets: TI's register workbook J784S4_Registers_Public_20250808.xlsx
 * (CPTS of NAVSS0), as tests/qtest/ti-k3-cpts-test.c uses them.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define CPTS            0x310d0000ULL
#define DEV             "/machine/soc/main_cpts"
#define CONTROL         0x04
#define   CTL_EN                (1u << 0)
#define   CTL_COMP_POLARITY     (1u << 2)
#define   CTL_MODE64            (1u << 5)
#define   CTL_COMP_TOG          (1u << 6)
#define TS_PUSH         0x0c
#define TS_COMP_VAL     0x18
#define TS_COMP_LEN     0x1c
#define INTSTAT_RAW     0x20
#define TS_COMP_NUDGE   0x2c
#define EVENT_POP       0x30
#define EVENT_0         0x34
#define EVENT_1         0x38
#define EVENT_3         0x40
#define TS_COMP_HIGH    0x48
#define TS_ADD_VAL      0x4c

#define RCLK_NS         4       /* 250 MHz */
#define LEN             250     /* RCLK periods: 1 us */

static uint32_t rd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, CPTS + off);
}

static void wr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, CPTS + off, v);
}

/* The 64-bit time stamp now, by a time stamp push event. */
static uint64_t now(QTestState *q)
{
    uint64_t t;

    wr(q, TS_PUSH, 1);
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 1);
    g_assert_cmphex(rd(q, EVENT_1) >> 20 & 0xf, ==, 0);
    t = rd(q, EVENT_0) | (uint64_t)rd(q, EVENT_3) << 32;
    wr(q, EVENT_POP, 1);
    return t;
}

/*
 * Step 1 ns at a time until the output is @level: the virtual time of
 * that edge.
 */
static int64_t edge(QTestState *q, bool level)
{
    for (int i = 0; i < 4 * LEN * RCLK_NS; i++) {
        int64_t t = qtest_clock_step(q, 1);

        if (qtest_get_irq(q, 0) == level) {
            return t;
        }
    }
    g_assert_not_reached();
    return 0;
}

/*
 * Toggle mode with TS_COMP_POLARITY @pol, 1 ns per count (TS_ADD_VAL 3):
 * the compare 10 us ahead; the output is at its inactive level until
 * then (low with polarity 1, high with 0).
 */
static QTestState *start(bool pol)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint32_t ctl = CTL_EN | CTL_MODE64 | CTL_COMP_TOG |
                   (pol ? CTL_COMP_POLARITY : 0);
    uint64_t t0;

    qtest_irq_intercept_out_named(q, DEV, "ts-comp");
    wr(q, TS_ADD_VAL, 3);
    wr(q, CONTROL, ctl);
    g_assert_cmpint(qtest_get_irq(q, 0), ==, !pol);
    t0 = now(q) + 10000;
    wr(q, TS_COMP_HIGH, t0 >> 32);
    wr(q, TS_COMP_VAL, t0);
    wr(q, TS_COMP_LEN, LEN);
    qtest_clock_step(q, 9000);
    g_assert_cmpint(qtest_get_irq(q, 0), ==, !pol);
    return q;
}

/*
 * C35, C36 (TRM 11.1.2.6.2), C598 (12.2.2.3.7.9.3): in toggle mode each
 * high and low time is TS_COMP_LEN RCLK periods; TS_COMP_NUDGE FFh makes
 * one single time one RCLK period (4 ns) shorter, 01h one longer; the
 * register reads 0 once the nudge is taken and the times after are
 * TS_COMP_LEN again. The model takes the nudge at the next edge, for the
 * time that starts there.
 */
static void test_nudge_one_rclk(void)
{
    static const struct {
        uint8_t nudge;
        int ns;
    } n[] = { { 0xff, -RCLK_NS }, { 0x01, RCLK_NS }, { 0xfe, -2 * RCLK_NS } };
    QTestState *q = start(true);
    bool lvl = true;
    int64_t e0, e1;

    e0 = edge(q, lvl);                      /* the compare: asserted */
    lvl = !lvl;
    e1 = edge(q, lvl);
    g_assert_cmpint(e1 - e0, ==, LEN * RCLK_NS);
    for (size_t i = 0; i < ARRAY_SIZE(n); i++) {
        int64_t d[3];

        wr(q, TS_COMP_NUDGE, n[i].nudge);
        g_assert_cmphex(rd(q, TS_COMP_NUDGE), ==, n[i].nudge);
        /* the time under way, the nudged one, the one after */
        for (int k = 0; k < 3; k++) {
            e0 = e1;
            lvl = !lvl;
            e1 = edge(q, lvl);
            d[k] = e1 - e0;
            if (k == 0) {
                g_assert_cmphex(rd(q, TS_COMP_NUDGE), ==, 0);
            }
        }
        g_test_message("nudge %02x: %" PRId64 " %" PRId64 " %" PRId64,
                       n[i].nudge, d[0], d[1], d[2]);
        g_assert_cmpint(d[0], ==, LEN * RCLK_NS);
        g_assert_cmpint(d[1], ==, LEN * RCLK_NS + n[i].ns);
        g_assert_cmpint(d[2], ==, LEN * RCLK_NS);
    }
    /* no compare events in toggle mode */
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0);
    qtest_quit(q);
}

/*
 * C38 (TRM 11.1.2.6.2), C601 (12.2.2.3.7.9.3): toggle mode with
 * TS_COMP_POLARITY 0: the output is high until the compare, goes low
 * (asserted) there for TS_COMP_LEN RCLK periods, then high for as long,
 * and so on: the opposite levels of polarity 1 at the same times.
 */
static void test_toggle_polarity0(void)
{
    QTestState *q = start(false);
    int64_t e0, e1;

    g_assert_true(qtest_get_irq(q, 0));
    e0 = edge(q, false);                    /* the compare: low */
    for (int k = 0; k < 4; k++) {
        e1 = edge(q, k % 2 == 0);
        g_assert_cmpint(e1 - e0, ==, LEN * RCLK_NS);
        e0 = e1;
    }
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0);
    /* TS_COMP_LEN 0 stops it: back to the inactive level, high */
    wr(q, TS_COMP_LEN, 0);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_clock_step(q, 4 * LEN * RCLK_NS);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-cpts-comp/nudge-one-rclk", test_nudge_one_rclk);
    qtest_add_func("/j784s4-cpts-comp/toggle-polarity0",
                   test_toggle_polarity0);
    return g_test_run();
}
