/*
 * QTest: the Private example board, docs/config/j7/private.cfg, a made-up
 * board given to am69-sk as configuration only (the AM6958 part). Each
 * part answers where the file puts it:
 *  - mcu_i2c0: a TCA6416 at 0x20 and an RX8130 at 0x32;
 *  - mcu_i2c1: a TCA6408 at 0x20, an RA8000CE at 0x32 and a TPS62872
 *    at 0x41;
 *  - the wires: TCA6416 P00 holds the TCA6408 in reset while low, P01
 *    lights the status LED, TCA6408 P0 drives the converter's EN, its PG
 *    comes back on TCA6408 P1 and the RA8000CE's /INT on P2;
 *  - part: AM6958, JTAG_USER_ID 0x2be30005, no C7x/MMA, DMPAC or VPAC.
 *
 * The configuration file is read as readconfig-test reads QEMU's own:
 * by a path under docs/config, which configure links into the build tree.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/timer.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define CFG                 "docs/config/j7/private.cfg"

/* part */
#define WKUP_JTAG_USER_ID   0x43000018ULL
#define WKUP_DEVICE_FEATURE1 0x43000064ULL

/* mcu_i2c0 and mcu_i2c1, OMAP I2C V2 registers */
#define MCU_I2C0            0x40b00000ULL
#define MCU_I2C1            0x40b10000ULL
#define I2C_SYSC            0x10
#define I2C_IRQSTATUS_RAW   0x24
#define I2C_SYSS            0x90
#define I2C_CNT             0x98
#define I2C_DATA            0x9c
#define I2C_CON             0xa4
#define I2C_SA              0xac
#define I2C_SYSC_SRST       (1 << 1)
#define I2C_STAT_NACK       (1 << 1)
#define I2C_CON_EN          (1 << 15)
#define I2C_CON_MST         (1 << 10)
#define I2C_CON_TRX         (1 << 9)
#define I2C_CON_STP         (1 << 1)
#define I2C_CON_STT         (1 << 0)

#define PEXP                0x20        /* TCA6416 on mcu_i2c0 */
#define PEXP2               0x20        /* TCA6408 on mcu_i2c1 */
#define RTC                 0x32        /* RX8130 on mcu_i2c0 */
#define RTC2                0x32        /* RA8000CE on mcu_i2c1 */
#define PWR                 0x41        /* TPS62872 on mcu_i2c1 */

/* TCA6416: input 0-1, output 2-3, polarity 4-5, configuration 6-7 */
#define X16_IN0             0x00
#define X16_OUT0            0x02
#define X16_POL0            0x04
#define X16_CFG0            0x06
/* TCA6408: input 0, output 1, polarity 2, configuration 3 */
#define X8_IN               0x00
#define X8_OUT              0x01
#define X8_POL              0x02
#define X8_CFG              0x03
#define X8_PG               (1u << 1)
#define X8_INT              (1u << 2)

/* RX8130 */
#define RX_SEC              0x10
#define RX_FLAG             0x1d
#define RX_FLAG_VLF         (1u << 1)

/* RA8000CE */
#define RA_SEC              0x00
#define RA_TCTL             0x0d
#define RA_INTF             0x0e
#define RA_TSTP_INTE        0x0f
#define RA_UPDISEL          0x34
#define RA_TCTL_USEL0       (1u << 5)
#define RA_INTF_UF          (1u << 5)
#define RA_INTE_STOP        (1u << 0)
#define RA_INTE_UIE         (1u << 5)
#define RA_UPDISEL_USEL1    (1u << 1)

#define PEXP_PATH           "/machine/peripheral/pexp"
#define PWR_PATH            "/machine/peripheral/pwr"
#define LED_PATH            "/machine/peripheral/led"

static QTestState *start(const char *extra)
{
    QTestState *qts = qtest_initf("-readconfig " CFG " "
                                  "-global ti-k3-i2c.bus-timing=off %s",
                                  extra);

    qtest_writew(qts, MCU_I2C0 + I2C_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, MCU_I2C0 + I2C_SYSS);
    qtest_writew(qts, MCU_I2C1 + I2C_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, MCU_I2C1 + I2C_SYSS);
    return qts;
}

/* I2C: a write of n bytes; false on a NACK (the controller is reset) */
static bool i2c_tx(QTestState *qts, uint64_t i2c, uint8_t addr,
                   const uint8_t *b, int n, bool stop)
{
    bool ack;

    qtest_writew(qts, i2c + I2C_SA, addr);
    qtest_writew(qts, i2c + I2C_CNT, n);
    qtest_writew(qts, i2c + I2C_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_TRX | I2C_CON_STT |
                 (stop ? I2C_CON_STP : 0));
    for (int i = 0; i < n; i++) {
        qtest_writew(qts, i2c + I2C_DATA, b[i]);
    }
    ack = !(qtest_readw(qts, i2c + I2C_IRQSTATUS_RAW) & I2C_STAT_NACK);
    if (!ack) {
        qtest_writew(qts, i2c + I2C_SYSC, I2C_SYSC_SRST);
        (void)qtest_readw(qts, i2c + I2C_SYSS);
    }
    return ack;
}

/* A read of n bytes, after n_off offset bytes and a repeated start */
static void i2c_rd(QTestState *qts, uint64_t i2c, uint8_t addr,
                   const uint8_t *off, int n_off, uint8_t *b, int n)
{
    if (n_off) {
        g_assert_true(i2c_tx(qts, i2c, addr, off, n_off, false));
    } else {
        qtest_writew(qts, i2c + I2C_SA, addr);
    }
    qtest_writew(qts, i2c + I2C_CNT, n);
    qtest_writew(qts, i2c + I2C_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT | I2C_CON_STP);
    for (int i = 0; i < n; i++) {
        b[i] = qtest_readw(qts, i2c + I2C_DATA) & 0xff;
    }
}

static uint8_t rd8(QTestState *qts, uint64_t i2c, uint8_t addr, uint8_t reg)
{
    uint8_t v;

    i2c_rd(qts, i2c, addr, &reg, 1, &v, 1);
    return v;
}

static void wr8(QTestState *qts, uint64_t i2c, uint8_t addr, uint8_t reg,
                uint8_t v)
{
    uint8_t b[2] = { reg, v };

    g_assert_true(i2c_tx(qts, i2c, addr, b, 2, true));
}

static QDict *qom_get(QTestState *qts, const char *path, const char *prop)
{
    return qtest_qmp(qts, "{'execute':'qom-get','arguments':{"
                     "'path':%s,'property':%s}}", path, prop);
}

static int64_t qom_int(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qom_get(qts, path, prop);
    int64_t v = qdict_get_int(r, "return");

    qobject_unref(r);
    return v;
}

static bool has_object(QTestState *qts, const char *path)
{
    QDict *r = qom_get(qts, path, "type");
    bool ok = qdict_haskey(r, "return");

    qobject_unref(r);
    return ok;
}

static void check_type(QTestState *qts, const char *path, const char *type)
{
    QDict *r = qom_get(qts, path, "type");

    g_assert_cmpstr(qdict_get_str(r, "return"), ==, type);
    qobject_unref(r);
}

/* every part on its bus at its address, with its reset values */
static void test_parts(void)
{
    QTestState *qts = start("");

    check_type(qts, PEXP_PATH, "tca6416");
    check_type(qts, "/machine/peripheral/pexp2", "tca6408");
    check_type(qts, "/machine/peripheral/rtc", "rx8130");
    check_type(qts, "/machine/peripheral/rtc2", "ra8000ce");
    check_type(qts, PWR_PATH, "tps62872");
    check_type(qts, LED_PATH, "led");

    /* TCA6416: all inputs, output latches high, no inversion; undriven */
    for (int i = 0; i < 2; i++) {
        g_assert_cmphex(rd8(qts, MCU_I2C0, PEXP, X16_CFG0 + i), ==, 0xff);
        g_assert_cmphex(rd8(qts, MCU_I2C0, PEXP, X16_OUT0 + i), ==, 0xff);
        g_assert_cmphex(rd8(qts, MCU_I2C0, PEXP, X16_POL0 + i), ==, 0x00);
        g_assert_cmphex(rd8(qts, MCU_I2C0, PEXP, X16_IN0 + i), ==, 0xff);
    }

    /* TCA6408: the same; P0 high (EN), P1 PG high, P2 /INT high */
    g_assert_cmphex(rd8(qts, MCU_I2C1, PEXP2, X8_CFG), ==, 0xff);
    g_assert_cmphex(rd8(qts, MCU_I2C1, PEXP2, X8_OUT), ==, 0xff);
    g_assert_cmphex(rd8(qts, MCU_I2C1, PEXP2, X8_POL), ==, 0x00);
    g_assert_cmphex(rd8(qts, MCU_I2C1, PEXP2, X8_IN), ==, 0xff);

    /* TPS62872 at 0x41: VSET 0x46 = 0.75 V, CONTROL1/2 reset, STATUS */
    g_assert_cmphex(rd8(qts, MCU_I2C1, PWR, 0x00), ==, 0x46);
    g_assert_cmphex(rd8(qts, MCU_I2C1, PWR, 0x01), ==, 0x2a);
    g_assert_cmphex(rd8(qts, MCU_I2C1, PWR, 0x02), ==, 0x09);
    g_assert_cmphex(rd8(qts, MCU_I2C1, PWR, 0x04), ==, 0x02);
    g_assert_cmphex(rd8(qts, MCU_I2C1, PWR, 0x04), ==, 0x00);
    g_assert_cmpint(qom_int(qts, PWR_PATH, "microvolt"), ==, 750000);
    g_assert_cmpint(qom_int(qts, PWR_PATH, "rated-current-ma"), ==, 12000);

    /* the buses kept apart: the converter only on mcu_i2c1 */
    {
        uint8_t z = 0;

        g_assert_false(i2c_tx(qts, MCU_I2C0, PWR, &z, 1, true));
    }
    qtest_quit(qts);
}

/* both clocks at QEMU's RTC time, counting across a new year */
static void test_rtc(void)
{
    /* SEC MIN HOUR WEEK(one-hot, Thursday) DAY MONTH YEAR */
    static const uint8_t t0[7] = { 0x58, 0x59, 0x23, 0x10, 0x31, 0x12, 0x26 };
    static const uint8_t t1[7] = { 0x01, 0x00, 0x00, 0x20, 0x01, 0x01, 0x27 };
    QTestState *qts = start("-rtc base=2026-12-31T23:59:58,clock=vm");
    uint8_t rx = RX_SEC, ra = RA_SEC, t[7];

    g_assert_cmphex(rd8(qts, MCU_I2C0, RTC, RX_FLAG) & RX_FLAG_VLF, ==, 0);
    g_assert_cmphex(rd8(qts, MCU_I2C1, RTC2, RA_INTF), ==, 0);
    i2c_rd(qts, MCU_I2C0, RTC, &rx, 1, t, 7);
    g_assert_cmpmem(t, 7, t0, 7);
    i2c_rd(qts, MCU_I2C1, RTC2, &ra, 1, t, 7);
    g_assert_cmpmem(t, 7, t0, 7);

    qtest_clock_step(qts, 3 * NANOSECONDS_PER_SECOND);
    i2c_rd(qts, MCU_I2C0, RTC, &rx, 1, t, 7);
    g_assert_cmpmem(t, 7, t1, 7);
    i2c_rd(qts, MCU_I2C1, RTC2, &ra, 1, t, 7);
    g_assert_cmpmem(t, 7, t1, 7);
    qtest_quit(qts);
}

/* TCA6416 P00 low holds the TCA6408 in reset: its registers return */
static void test_reset_line(void)
{
    QTestState *qts = start("");

    wr8(qts, MCU_I2C1, PEXP2, X8_OUT, 0x5a);
    wr8(qts, MCU_I2C1, PEXP2, X8_POL, 0x0f);
    g_assert_cmphex(rd8(qts, MCU_I2C1, PEXP2, X8_OUT), ==, 0x5a);
    g_assert_cmphex(rd8(qts, MCU_I2C1, PEXP2, X8_POL), ==, 0x0f);

    /* P00 an output, driven low, then high again */
    wr8(qts, MCU_I2C0, PEXP, X16_OUT0, 0xfe);
    wr8(qts, MCU_I2C0, PEXP, X16_CFG0, 0xfe);
    g_assert_cmphex(rd8(qts, MCU_I2C0, PEXP, X16_IN0) & 1, ==, 0);
    wr8(qts, MCU_I2C0, PEXP, X16_OUT0, 0xff);
    g_assert_cmphex(rd8(qts, MCU_I2C0, PEXP, X16_IN0) & 1, ==, 1);

    g_assert_cmphex(rd8(qts, MCU_I2C1, PEXP2, X8_OUT), ==, 0xff);
    g_assert_cmphex(rd8(qts, MCU_I2C1, PEXP2, X8_POL), ==, 0x00);
    g_assert_cmphex(rd8(qts, MCU_I2C1, PEXP2, X8_CFG), ==, 0xff);

    /* out of reset it takes writes again */
    wr8(qts, MCU_I2C1, PEXP2, X8_OUT, 0xa5);
    g_assert_cmphex(rd8(qts, MCU_I2C1, PEXP2, X8_OUT), ==, 0xa5);
    qtest_quit(qts);
}

/* the status LED on P01: the line the wire carries follows the pin */
static void test_led(void)
{
    QTestState *qts = start("");

    g_assert_true(has_object(qts, LED_PATH));
    qtest_irq_intercept_out(qts, PEXP_PATH);

    wr8(qts, MCU_I2C0, PEXP, X16_OUT0, 0xfd);
    wr8(qts, MCU_I2C0, PEXP, X16_CFG0, 0xfd);
    g_assert_false(qtest_get_irq(qts, 1));
    wr8(qts, MCU_I2C0, PEXP, X16_OUT0, 0xff);
    g_assert_true(qtest_get_irq(qts, 1));
    wr8(qts, MCU_I2C0, PEXP, X16_OUT0, 0xfd);
    g_assert_false(qtest_get_irq(qts, 1));
    qtest_quit(qts);
}

/* TCA6408 P0 drives the converter's EN; its PG comes back on P1 */
static void test_power(void)
{
    QTestState *qts = start("");

    g_assert_cmphex(rd8(qts, MCU_I2C1, PEXP2, X8_IN) & X8_PG, ==, X8_PG);

    wr8(qts, MCU_I2C1, PEXP2, X8_OUT, 0xfe);
    wr8(qts, MCU_I2C1, PEXP2, X8_CFG, 0xfe);
    g_assert_cmphex(rd8(qts, MCU_I2C1, PEXP2, X8_IN) & X8_PG, ==, 0);
    g_assert_cmpint(qom_int(qts, PWR_PATH, "microvolt"), ==, 0);

    /* EN high again: PG rises once the soft start is over */
    wr8(qts, MCU_I2C1, PEXP2, X8_OUT, 0xff);
    qtest_clock_step(qts, 10 * 1000 * 1000);
    g_assert_cmphex(rd8(qts, MCU_I2C1, PEXP2, X8_IN) & X8_PG, ==, X8_PG);
    g_assert_cmpint(qom_int(qts, PWR_PATH, "microvolt"), ==, 750000);

    /* a new VSET: 0x50 = 0.80 V */
    wr8(qts, MCU_I2C1, PWR, 0x00, 0x50);
    /* DVS ramps at VRAMP 10b, 1.25 mV/us: 50 mV in 40 us */
    qtest_clock_step(qts, 100 * 1000);
    g_assert_cmpint(qom_int(qts, PWR_PATH, "microvolt"), ==, 800000);
    qtest_quit(qts);
}

/* the RA8000CE's /INT on TCA6408 P2: low on a second's update */
static void test_rtc_int(void)
{
    QTestState *qts = start("-rtc base=2026-12-31T23:59:58,clock=vm");
    uint8_t v;
    int ms;

    g_assert_cmphex(rd8(qts, MCU_I2C1, PEXP2, X8_IN) & X8_INT, ==, X8_INT);

    /* update interrupt each second: USEL1:USEL0 = 00, UIE on, STOP off */
    v = rd8(qts, MCU_I2C1, RTC2, RA_TCTL);
    wr8(qts, MCU_I2C1, RTC2, RA_TCTL, v & ~RA_TCTL_USEL0);
    v = rd8(qts, MCU_I2C1, RTC2, RA_UPDISEL);
    wr8(qts, MCU_I2C1, RTC2, RA_UPDISEL, v & ~RA_UPDISEL_USEL1);
    v = rd8(qts, MCU_I2C1, RTC2, RA_TSTP_INTE);
    wr8(qts, MCU_I2C1, RTC2, RA_TSTP_INTE,
        (v & ~RA_INTE_STOP) | RA_INTE_UIE);
    g_assert_cmphex(rd8(qts, MCU_I2C1, PEXP2, X8_IN) & X8_INT, ==, X8_INT);

    /* a millisecond at a time up to the second's carry */
    for (ms = 0; ms < 1100; ms++) {
        qtest_clock_step(qts, 1000 * 1000);
        if (rd8(qts, MCU_I2C1, RTC2, RA_INTF) & RA_INTF_UF) {
            break;
        }
    }
    g_assert_cmpint(ms, <, 1100);
    g_assert_cmphex(rd8(qts, MCU_I2C1, PEXP2, X8_IN) & X8_INT, ==, 0);

    /* UF written 0: /INT back to Hi-Z at once, P2 high */
    wr8(qts, MCU_I2C1, RTC2, RA_INTF, 0);
    g_assert_cmphex(rd8(qts, MCU_I2C1, PEXP2, X8_IN) & X8_INT, ==, X8_INT);
    qtest_quit(qts);
}

/* part: AM6958, no C7x/MMA, DMPAC or VPAC; the GPU kept */
static void test_part(void)
{
    QTestState *qts = start("");
    QDict *r = qom_get(qts, "/machine", "part");

    g_assert_cmpstr(qdict_get_str(r, "return"), ==, "am6958");
    qobject_unref(r);
    g_assert_cmphex(qtest_readl(qts, WKUP_JTAG_USER_ID), ==, 0x2be30005);
    g_assert_cmphex(qtest_readl(qts, WKUP_DEVICE_FEATURE1) & 0x000f1000,
                    ==, 0x00001000);
    g_assert_true(has_object(qts, "/machine/soc/gpu"));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/am69-private/parts", test_parts);
    qtest_add_func("/am69-private/rtc", test_rtc);
    qtest_add_func("/am69-private/reset-line", test_reset_line);
    qtest_add_func("/am69-private/led", test_led);
    qtest_add_func("/am69-private/power", test_power);
    qtest_add_func("/am69-private/rtc-int", test_rtc_int);
    qtest_add_func("/am69-private/part", test_part);
    return g_test_run();
}
