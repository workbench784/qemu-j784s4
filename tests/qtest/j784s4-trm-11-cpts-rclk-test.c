/*
 * QTest: J784S4 behaviours (TRM SPRUJ52E
 * chapter 11, Time Sync) that no other case shows.
 *
 * - rclk-select (TRM 11.1.1.1 "selectable reference clock
 *   sources", 11.1.2.1/11.1.2.2): main_cpts (NAVSS0_CPTS_0, 0x310D0000)
 *   takes its RCLK from the mux CTRL_MMR0 NAVSS_CLKSEL CPTS_CLKSEL
 *   (0x00108098, sheet 76; TISCI device 282 clock 0). Value 0 is MAIN
 *   PLL3 HSDIV1 (TISCI parent 1), value 1 MAIN PLL0 HSDIV6 (parent 2).
 *   The case selects with CPTS_EN 0 (the TRM's order), enables, and the
 *   time stamp counts at the selected clock's rate; back to 0, the first
 *   rate again. RFTCLK_SEL in the CPTS itself is stored only (the
 *   J784S4's mux is the CTRL_MMR's: ti-k3-cpts-test /ti-k3-cpts/rftclk-sel).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "j784s4-tisci.h"

#define CPTS            0x310d0000ULL
#define CONTROL         0x04
#define TS_PUSH         0x0c
#define INTSTAT_RAW     0x20
#define EVENT_POP       0x30
#define EVENT_0         0x34
#define EVENT_1         0x38
#define EVENT_3         0x40
#define TS_ADD_VAL      0x4c
#define CTL_OFF         0x04    /* TS_COMP_POLARITY only: CPTS_EN 0 */
#define CTL_EN_64       0x25    /* CPTS_EN, TS_COMP_POLARITY, MODE_64BIT */

#define CTRL_MMR0       0x00100000ULL
#define NAVSS_CLKSEL    0x8098
#define DEV_CPTS        282     /* TISCI DEV_NAVSS0_CPTS_0 */
#define MS              1000000LL

/* A TS_PUSH event's 64-bit time stamp (type 0), popped. */
static uint64_t cpts_now(QTestState *q)
{
    uint64_t t;

    qtest_writel(q, CPTS + TS_PUSH, 1);
    g_assert_cmphex(qtest_readl(q, CPTS + INTSTAT_RAW), ==, 1);
    g_assert_cmpuint(qtest_readl(q, CPTS + EVENT_1) >> 20 & 0xf, ==, 0);
    t = qtest_readl(q, CPTS + EVENT_0) |
        (uint64_t)qtest_readl(q, CPTS + EVENT_3) << 32;
    qtest_writel(q, CPTS + EVENT_POP, 1);
    return t;
}

/* Enable in 64-bit mode with ADD_VAL 0 and check counts per ms = hz/1000. */
static void check_rate(QTestState *q, uint64_t hz)
{
    uint64_t t1, t2;

    qtest_writel(q, CPTS + TS_ADD_VAL, 0);
    qtest_writel(q, CPTS + CONTROL, CTL_EN_64);
    t1 = cpts_now(q);
    qtest_clock_step(q, MS);
    t2 = cpts_now(q);
    g_assert_cmpuint(t2 - t1, >=, hz / 1000 - 2);
    g_assert_cmpuint(t2 - t1, <=, hz / 1000 + 2);
    qtest_writel(q, CPTS + CONTROL, CTL_OFF);
}

static void test_rclk_select(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off,"
                               "spl-standin=on");
    uint64_t r0, r1;

    /* reset: CPTS_CLKSEL 0, parent 1 (MAIN PLL3 HSDIV1) */
    g_assert_cmphex(qtest_readl(q, CTRL_MMR0 + NAVSS_CLKSEL), ==, 0);
    g_assert_cmpuint(tisci_get(q, TISCI_GET_PARENT, DEV_CPTS, 0), ==, 1);
    r0 = tisci_get(q, TISCI_GET_FREQ, DEV_CPTS, 0);
    g_assert_cmpuint(r0, ==, tisci_get(q, TISCI_GET_FREQ, DEV_CPTS, 1));
    g_assert_cmpuint(r0, >, 0);
    check_rate(q, r0);

    /* CPTS_CLKSEL 1 with CPTS_EN 0: parent 2 (MAIN PLL0 HSDIV6) */
    qtest_writel(q, CTRL_MMR0 + NAVSS_CLKSEL, 1);
    g_assert_cmphex(qtest_readl(q, CTRL_MMR0 + NAVSS_CLKSEL), ==, 1);
    g_assert_cmpuint(tisci_get(q, TISCI_GET_PARENT, DEV_CPTS, 0), ==, 2);
    r1 = tisci_get(q, TISCI_GET_FREQ, DEV_CPTS, 0);
    g_assert_cmpuint(r1, ==, tisci_get(q, TISCI_GET_FREQ, DEV_CPTS, 2));
    g_assert_cmpuint(r1, >, 0);
    g_assert_cmpuint(r1, !=, r0);
    check_rate(q, r1);

    /* back to 0: the first source's rate */
    qtest_writel(q, CTRL_MMR0 + NAVSS_CLKSEL, 0);
    g_assert_cmpuint(tisci_get(q, TISCI_GET_PARENT, DEV_CPTS, 0), ==, 1);
    check_rate(q, r0);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-trm-11-cpts-rclk/rclk-select", test_rclk_select);
    return g_test_run();
}
