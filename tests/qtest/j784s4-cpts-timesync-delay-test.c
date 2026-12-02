/*
 * QTests of TRM SPRUJ52E
 * chapter 11 (Time Sync): NAVSS0_CPTS_0 (main_cpts, 0x310D0000, workbook
 * sheet 166) output delays and the 32-bit increment.
 *
 * - comp-delay (TRM 11.1.2.6.1): the TS_COMP rising edge comes three
 *   RCLK after TIME_STAMP compares with TS_COMP_VAL; the output stays
 *   asserted for TS_COMP_LEN RCLK; the compare event (type 6) is pushed
 *   when TS_COMP asserts. The event's time stamp is the count that
 *   compared (TI is silent: HW-VERIFY(cpts) in hw/timer/ti-k3-cpts.c).
 * - sync-lag (TRM 11.1.2.7): TS_SYNC (counter bit 17 with
 *   TS_SYNC_SEL 1) is two RCLK after the count: the output, and the time
 *   stamp a HW push of it takes through TIMESYNC_INTRTR0 (appendix: the
 *   NAVSS0 CPTS SYNC is the router's input 36, its output 0 the CPTS's
 *   HW1 push).
 * - add-val-32 (TRM 11.1.2.3): the TS_INC_VAL (TS_ADD_VAL) value must
 *   be zero in 32-bit mode; TI does not say what a non-zero value does:
 *   the model still adds TS_ADD_VAL + 1 per RCLK and logs a guest error
 *   (HW-VERIFY(cpts) in hw/timer/ti-k3-cpts.c).
 *
 * TS_ADD_VAL 0: one count per RCLK (250 MHz, 4 ns). Edges are found by
 * stepping 1 ns at a time; a TS_PUSH at the step that shows an edge
 * stamps the count of the RCLK period the edge began in, so the cases do
 * not depend on the RCLK phase.
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define CPTS            0x310d0000ULL
#define DEV             "/machine/soc/main_cpts"
#define CONTROL         0x04
#define TS_PUSH         0x0c
#define TS_LOAD_VAL     0x10
#define TS_LOAD_EN      0x14
#define TS_COMP_VAL     0x18
#define TS_COMP_LEN     0x1c
#define INTSTAT_RAW     0x20
#define INT_ENABLE      0x28
#define EVENT_POP       0x30
#define EVENT_0         0x34
#define EVENT_1         0x38
#define EVENT_3         0x40
#define TS_LOAD_HIGH    0x44
#define TS_COMP_HIGH    0x48
#define TS_ADD_VAL      0x4c

#define CTL_EN          0x1
#define CTL_MODE64      0x20
#define CTL_POL         0x4
#define CTL_HW1_EN      (1u << 8)
#define CTL_SYNC_SEL(v) ((uint32_t)(v) << 28)

#define EV_PUSH         0
#define EV_HW           3
#define EV_COMP         6

#define TSR_MUX(j)      (0x00a40000ULL + 4 + 4 * (j))   /* TIMESYNC_INTRTR0 */
#define TSR_EN          (1u << 16)
#define TSR_IN_SYNC     36
#define TSR_OUT_HW1     0

#define RCLK_NS         4

static uint32_t rd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, CPTS + off);
}

static void wr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, CPTS + off, v);
}

/* Pop one event: its type; its 64-bit time stamp in @ts. */
static unsigned pop(QTestState *q, uint64_t *ts)
{
    unsigned ev1;

    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 1);
    ev1 = rd(q, EVENT_1);
    *ts = rd(q, EVENT_0) | (uint64_t)rd(q, EVENT_3) << 32;
    wr(q, EVENT_POP, 1);
    return ev1 >> 20 & 0xf;
}

/* The count now, by a time stamp push. */
static uint64_t now(QTestState *q)
{
    uint64_t t;

    wr(q, TS_PUSH, 1);
    g_assert_cmpuint(pop(q, &t), ==, EV_PUSH);
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0);
    return t;
}

/* Step 1 ns at a time, at most @max ns, until GPIO 0 is @level. */
static void until(QTestState *q, bool level, int max)
{
    for (int i = 0; i < max; i++) {
        qtest_clock_step(q, 1);
        if (qtest_get_irq(q, 0) == level) {
            return;
        }
    }
    g_assert_not_reached();
}

/* main_cpts in 64-bit mode, TS_COMP_POLARITY 1, one count per RCLK. */
static QTestState *start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    wr(q, TS_ADD_VAL, 0);
    wr(q, CONTROL, CTL_EN | CTL_MODE64 | CTL_POL);
    return q;
}

/* TS_COMP rises three RCLK after the compare, the event with it. */
static void test_comp_delay(void)
{
    QTestState *q = start();
    const uint32_t len = 50;
    uint64_t c, ts;

    qtest_irq_intercept_out_named(q, DEV, "ts-comp");
    wr(q, INT_ENABLE, 1);
    c = now(q) + 200;
    wr(q, TS_COMP_HIGH, c >> 32);
    wr(q, TS_COMP_VAL, c);
    wr(q, TS_COMP_LEN, len);
    qtest_clock_step(q, 180 * RCLK_NS);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0);

    until(q, true, 40 * RCLK_NS);
    /* the event comes as TS_COMP asserts; it stamps the compared count */
    g_assert_cmpuint(pop(q, &ts), ==, EV_COMP);
    g_assert_cmphex(ts, ==, c);
    g_assert_cmphex(now(q), ==, c + 3);

    /* asserted for TS_COMP_LEN RCLK */
    until(q, false, (len + 4) * RCLK_NS);
    g_assert_cmphex(now(q), ==, c + 3 + len);
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0);
    qtest_quit(q);
}

/* TS_SYNC (bit 17) two RCLK after the count, both edges. */
static void test_sync_lag(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, DEV, "ts-sync");
    wr(q, TS_LOAD_HIGH, 0);
    wr(q, TS_LOAD_VAL, 0x1ff80);            /* bit 17 = 0 */
    wr(q, TS_LOAD_EN, 1);
    wr(q, CONTROL, CTL_EN | CTL_MODE64 | CTL_POL | CTL_SYNC_SEL(1));
    g_assert_false(qtest_get_irq(q, 0));
    qtest_clock_step(q, 0x70 * RCLK_NS);
    g_assert_false(qtest_get_irq(q, 0));
    until(q, true, 0x30 * RCLK_NS);
    g_assert_cmphex(now(q), ==, 0x20002);
    qtest_clock_step(q, (0x20000 - 0x20) * RCLK_NS);
    g_assert_true(qtest_get_irq(q, 0));
    until(q, false, 0x40 * RCLK_NS);
    g_assert_cmphex(now(q), ==, 0x40002);
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0);   /* no events of its own */
    qtest_quit(q);
}

/*
 * B17 as TI's software sees it: TS_SYNC through TIMESYNC_INTRTR0 into the
 * CPTS's own HW1 push; each HW1 event stamps 2 RCLK after bit 17 rose.
 */
static void test_sync_lag_push(void)
{
    QTestState *q = start();
    uint64_t ts;
    int n = 0;

    qtest_writel(q, TSR_MUX(TSR_OUT_HW1), TSR_EN | TSR_IN_SYNC);
    wr(q, TS_LOAD_HIGH, 0);
    wr(q, TS_LOAD_VAL, 0x10000);            /* bit 17 = 0 */
    wr(q, TS_LOAD_EN, 1);
    wr(q, CONTROL, CTL_EN | CTL_MODE64 | CTL_POL | CTL_HW1_EN |
       CTL_SYNC_SEL(1));
    qtest_clock_step(q, 0x88000 * RCLK_NS);  /* rises at 20000h, 60000h */
    while (rd(q, INTSTAT_RAW)) {
        g_assert_cmpuint(pop(q, &ts), ==, EV_HW);
        g_assert_cmphex(ts & 0x3ffff, ==, 0x20002);
        g_assert_cmphex(ts >> 18, ==, n);
        n++;
    }
    g_assert_cmpint(n, ==, 2);
    qtest_quit(q);
}

/* A non-zero TS_ADD_VAL in 32-bit mode still applies (TI silent). */
static void test_add_val_32(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint64_t t1, t2;

    wr(q, CONTROL, CTL_EN);                 /* 32-bit mode */
    wr(q, TS_ADD_VAL, 3);
    g_assert_cmphex(rd(q, TS_ADD_VAL), ==, 3);
    t1 = now(q);
    qtest_clock_step(q, 1000 * RCLK_NS);
    t2 = now(q);
    g_assert_cmphex(t2 >> 32, ==, 0);
    g_assert_cmpuint(t2 - t1, ==, 4000);    /* ADD_VAL + 1 per RCLK */
    wr(q, TS_ADD_VAL, 0);
    t1 = now(q);
    qtest_clock_step(q, 1000 * RCLK_NS);
    g_assert_cmpuint(now(q) - t1, ==, 1000);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-cpts-timesync-delay/cpts/comp-delay",
                   test_comp_delay);
    qtest_add_func("/j784s4-cpts-timesync-delay/cpts/sync-lag", test_sync_lag);
    qtest_add_func("/j784s4-cpts-timesync-delay/cpts/sync-lag-push",
                   test_sync_lag_push);
    qtest_add_func("/j784s4-cpts-timesync-delay/cpts/add-val-32",
                   test_add_val_32);
    return g_test_run();
}
