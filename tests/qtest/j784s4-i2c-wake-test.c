/*
 * QTest for the J784S4 I2C controllers' idle wake-up (ti-k3-i2c, TRM
 * SPRUJ52E 12.1.3.3.4 Table 12-18, 12.1.3.4.1.1.2, 5.5.19; workbook
 * J784S4_Registers_Public_20250808 sheet 131 I2C_SYSC, I2C_WE).
 *
 * The clock stop request is driven straight into the controller's GPIO
 * input "clkstop-req" (WKUP_I2C0's and MCU_I2C0's LPSCs are always on, so
 * no PSC transition reaches them), and the GPIO input "arbitration" is
 * another controller on the bus: its START (1) and its STOP (0, BF).
 *
 * - wakeup: WKUP_I2C0 (the instance with CLKSTOP_WAKEUP, 5.5.19.1) in
 *   smart-idle wakeup-capable mode (IDLEMODE 3) with ENAWAKEUP and WE.BF:
 *   the output "clkstop-wakeup" rises at the BF of a transfer seen while
 *   the clock stop is acknowledged, falls when BF is cleared, and falls
 *   when the request drops.
 * - enables: no wake-up with ENAWAKEUP 0, in smart-idle (IDLEMODE 2), or
 *   for an event whose WE bit is 0; WE.STC wakes at the START.
 * - stc: STC is set by a START on the bus only while the functional clock
 *   is off (12.1.3.4.1.1.2 step 7, "the functional clock must be
 *   inactive"), not when the clock runs.
 * - mcu-none: MCU_I2C0 (clock stop wake-up "not supported", 5.5.19.2):
 *   the same set-up never raises the output; STC is still set.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define WKUP            0x42120000ULL
#define WKUP_PATH       "/machine/soc/wkup_i2c0"
#define MCU             0x40b00000ULL
#define MCU_PATH        "/machine/soc/mcu_i2c0"

#define SYSC            0x10
#define IRQSTATUS_RAW   0x24
#define WE              0x34

#define ST_STC   (1 << 6)
#define ST_BF    (1 << 8)

#define SYSC_ENAWAKEUP  (1 << 2)
#define IDLE_SMART      (2 << 3)
#define IDLE_SMART_WAKE (3 << 3)

static QTestState *init(const char *path)
{
    QTestState *qts = qtest_init("-machine j784s4-evm -display none "
                                 "-global ti-k3-i2c.bus-timing=off");

    qtest_irq_intercept_out_named(qts, path, "clkstop-wakeup");
    return qts;
}

static void wr(QTestState *qts, uint64_t b, uint32_t off, uint16_t v)
{
    qtest_writew(qts, b + off, v);
}

static uint16_t rd(QTestState *qts, uint64_t b, uint32_t off)
{
    return qtest_readw(qts, b + off);
}

static void req(QTestState *qts, const char *path, int level)
{
    qtest_set_irq_in(qts, path, "clkstop-req", 0, level);
}

static void other(QTestState *qts, const char *path, int level)
{
    qtest_set_irq_in(qts, path, "arbitration", 0, level);
}

static void test_wakeup(void)
{
    QTestState *qts = init(WKUP_PATH);

    wr(qts, WKUP, SYSC, IDLE_SMART_WAKE | SYSC_ENAWAKEUP);
    wr(qts, WKUP, WE, ST_BF);
    g_assert_cmphex(rd(qts, WKUP, SYSC), ==, 0x1c);
    g_assert_cmphex(rd(qts, WKUP, WE), ==, ST_BF);
    req(qts, WKUP_PATH, 1);
    g_assert_false(qtest_get_irq(qts, 0));

    /* another controller's START: STC (not enabled in WE), no wake-up */
    other(qts, WKUP_PATH, 1);
    g_assert_cmphex(rd(qts, WKUP, IRQSTATUS_RAW) & ST_STC, ==, ST_STC);
    g_assert_false(qtest_get_irq(qts, 0));
    /* its STOP: BF, enabled in WE: the wake-up request */
    other(qts, WKUP_PATH, 0);
    g_assert_cmphex(rd(qts, WKUP, IRQSTATUS_RAW) & ST_BF, ==, ST_BF);
    g_assert_true(qtest_get_irq(qts, 0));
    /* BF cleared: the request falls */
    wr(qts, WKUP, IRQSTATUS_RAW, ST_BF);
    g_assert_false(qtest_get_irq(qts, 0));

    /* again; then the clock comes back (the request drops) */
    other(qts, WKUP_PATH, 1);
    other(qts, WKUP_PATH, 0);
    g_assert_true(qtest_get_irq(qts, 0));
    req(qts, WKUP_PATH, 0);
    g_assert_false(qtest_get_irq(qts, 0));
    /* BF is still set: stopping the clock again requests at once */
    req(qts, WKUP_PATH, 1);
    g_assert_true(qtest_get_irq(qts, 0));
    /* WE.BF cleared while the clock is stopped: the request falls */
    wr(qts, WKUP, WE, 0);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

static void test_enables(void)
{
    QTestState *qts = init(WKUP_PATH);

    wr(qts, WKUP, WE, ST_BF | ST_STC);
    req(qts, WKUP_PATH, 1);

    /* IDLEMODE 3 without ENAWAKEUP: no wake-up */
    wr(qts, WKUP, SYSC, IDLE_SMART_WAKE);
    other(qts, WKUP_PATH, 1);
    other(qts, WKUP_PATH, 0);
    g_assert_cmphex(rd(qts, WKUP, IRQSTATUS_RAW) & (ST_STC | ST_BF), ==,
                    ST_STC | ST_BF);
    g_assert_false(qtest_get_irq(qts, 0));
    /* smart-idle (2) with ENAWAKEUP: not wakeup-capable, no wake-up */
    wr(qts, WKUP, SYSC, IDLE_SMART | SYSC_ENAWAKEUP);
    g_assert_false(qtest_get_irq(qts, 0));
    /* IDLEMODE 3 with ENAWAKEUP: the pending events request at once */
    wr(qts, WKUP, SYSC, IDLE_SMART_WAKE | SYSC_ENAWAKEUP);
    g_assert_true(qtest_get_irq(qts, 0));
    wr(qts, WKUP, IRQSTATUS_RAW, ST_STC | ST_BF);
    g_assert_false(qtest_get_irq(qts, 0));

    /* WE.STC only: the START wakes, before the STOP */
    wr(qts, WKUP, WE, ST_STC);
    other(qts, WKUP_PATH, 1);
    g_assert_true(qtest_get_irq(qts, 0));
    wr(qts, WKUP, IRQSTATUS_RAW, ST_STC);
    g_assert_false(qtest_get_irq(qts, 0));
    /* the STOP's BF is not enabled in WE */
    other(qts, WKUP_PATH, 0);
    g_assert_cmphex(rd(qts, WKUP, IRQSTATUS_RAW) & ST_BF, ==, ST_BF);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

static void test_stc(void)
{
    QTestState *qts = init(WKUP_PATH);

    /* the clock runs (no request): a START sets no STC */
    wr(qts, WKUP, SYSC, IDLE_SMART_WAKE | SYSC_ENAWAKEUP);
    other(qts, WKUP_PATH, 1);
    other(qts, WKUP_PATH, 0);
    g_assert_cmphex(rd(qts, WKUP, IRQSTATUS_RAW) & ST_STC, ==, 0);
    /* no-idle (1): the request is not acknowledged, the clock runs */
    wr(qts, WKUP, SYSC, 1 << 3);
    req(qts, WKUP_PATH, 1);
    other(qts, WKUP_PATH, 1);
    other(qts, WKUP_PATH, 0);
    g_assert_cmphex(rd(qts, WKUP, IRQSTATUS_RAW) & ST_STC, ==, 0);
    /* force-idle (0): acknowledged at once, the START is seen */
    wr(qts, WKUP, SYSC, 0);
    other(qts, WKUP_PATH, 1);
    g_assert_cmphex(rd(qts, WKUP, IRQSTATUS_RAW) & ST_STC, ==, ST_STC);
    other(qts, WKUP_PATH, 0);
    qtest_quit(qts);
}

static void test_mcu_none(void)
{
    QTestState *qts = init(MCU_PATH);

    wr(qts, MCU, SYSC, IDLE_SMART_WAKE | SYSC_ENAWAKEUP);
    wr(qts, MCU, WE, ST_BF | ST_STC);
    g_assert_cmphex(rd(qts, MCU, WE), ==, ST_BF | ST_STC);
    req(qts, MCU_PATH, 1);
    other(qts, MCU_PATH, 1);
    other(qts, MCU_PATH, 0);
    g_assert_cmphex(rd(qts, MCU, IRQSTATUS_RAW) & (ST_STC | ST_BF), ==,
                    ST_STC | ST_BF);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-i2c-wake/wakeup", test_wakeup);
    qtest_add_func("/j784s4-i2c-wake/enables", test_enables);
    qtest_add_func("/j784s4-i2c-wake/stc", test_stc);
    qtest_add_func("/j784s4-i2c-wake/mcu-none", test_mcu_none);
    return g_test_run();
}
