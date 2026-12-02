/*
 * QTest for the Epson RX8130CE RTC (hw/rtc/rx8130.c) as the Toradex
 * Aquila AM69 SoM has it: wkup_i2c0 address 0x32, /machine/som-rtc on
 * aquila-am69-dev, reached through the OMAP I2C (V2) registers. Section
 * and table numbers are those of Epson's application manual ETM50E-10:
 * - the initial register values (13.2.2 Table 13) with a good and a dead
 *   backup cell, the bits that exist (13.2.1 Table 12), the write-0-to-
 *   clear flags, the address going round in its row of 16 (19.6), a read
 *   without an address;
 * - the clock: running from -rtc base=, a burst set as Linux's
 *   rtc-ds1307 does it, the sub-second clear on a write of SEC (14.1.1),
 *   STOP (18.5), the week counter (14.1.2), a leap day (14.1.3);
 * - the alarm (14.3) with day, week and AE settings, AF and /IRQ;
 * - the time update interrupt (14.4): UF, UIE, the tRTN1 release;
 * - the wake-up timer (14.2): every source clock, TE, TF, TIE, TSTP,
 *   TBKE/TBKON, STOP, a preset of 0, the counter read back;
 * - the supply flags VLF, VBLF, VBFF (14.5, 15.5, 15.6);
 * - the software reset of 18.2; a machine reset keeps it all.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/timer.h"
#include "libqtest.h"

#define RTC_I2C_BASE         0x42120000ULL    /* wkup_i2c0 */
#define I2C_V2_SYSC          0x10
#define I2C_V2_IRQSTATUS_RAW 0x24
#define I2C_V2_SYSS          0x90
#define I2C_V2_CNT           0x98
#define I2C_V2_DATA          0x9c
#define I2C_V2_CON           0xa4
#define I2C_V2_SA            0xac

#define I2C_SYSC_SRST   (1 << 1)
#define I2C_STAT_NACK   (1 << 1)
#define I2C_CON_EN      (1 << 15)
#define I2C_CON_MST     (1 << 10)
#define I2C_CON_TRX     (1 << 9)
#define I2C_CON_STP     (1 << 1)
#define I2C_CON_STT     (1 << 0)

#define RTC_ADDR        0x32
#define RTC_PATH        "/machine/som-rtc"

#define R_SEC           0x10
#define R_MIN           0x11
#define R_WEEK          0x13
#define R_ALMIN         0x17
#define R_TC0           0x1a
#define R_TC1           0x1b
#define R_EXT           0x1c
#define R_FLAG          0x1d
#define R_CTRL0         0x1e
#define R_CTRL1         0x1f
#define R_RAM0          0x20
#define R_DOFF          0x30
#define R_EXT1          0x31

#define EXT_WADA        0x08
#define EXT_TE          0x10
#define EXT_USEL        0x20
#define FLAG_VBFF       0x01
#define FLAG_VLF        0x02
#define FLAG_RSF        0x04
#define FLAG_AF         0x08
#define FLAG_TF         0x10
#define FLAG_UF         0x20
#define FLAG_VBLF       0x80
#define CTRL0_TBKE      0x01
#define CTRL0_TBKON     0x02
#define CTRL0_TSTP      0x04
#define CTRL0_AIE       0x08
#define CTRL0_TIE       0x10
#define CTRL0_UIE       0x20
#define CTRL0_STOP      0x40
#define CTRL0_TEST      0x80
#define CTRL1_INIEN     0x10
#define CTRL1_CHGEN     0x20

#define SEC             NANOSECONDS_PER_SECOND
#define TRTN_NS         7570000     /* tRTN1, and tRTN2 below 4096 Hz */

static void i2c_reset(QTestState *qts)
{
    qtest_writew(qts, RTC_I2C_BASE + I2C_V2_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, RTC_I2C_BASE + I2C_V2_SYSS);
}

#define BASE_ARGS "-rtc base=2026-12-31T23:59:58,clock=vm"

static QTestState *rtc_init(const char *args)
{
    QTestState *qts = qtest_initf("-global ti-k3-i2c.bus-timing=off -machine aquila-am69-dev %s", args);

    i2c_reset(qts);
    return qts;
}

/* Returns true if the target acknowledged. */
static bool rtc_tx(QTestState *qts, const uint8_t *b, int n, bool stop)
{
    qtest_writew(qts, RTC_I2C_BASE + I2C_V2_SA, RTC_ADDR);
    qtest_writew(qts, RTC_I2C_BASE + I2C_V2_CNT, n);
    qtest_writew(qts, RTC_I2C_BASE + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_TRX | I2C_CON_STT |
                 (stop ? I2C_CON_STP : 0));
    for (int i = 0; i < n; i++) {
        qtest_writew(qts, RTC_I2C_BASE + I2C_V2_DATA, b[i]);
    }
    return !(qtest_readw(qts, RTC_I2C_BASE + I2C_V2_IRQSTATUS_RAW) &
             I2C_STAT_NACK);
}

/* A read from where the address stands (19.6 3) */
static void rtc_read_next(QTestState *qts, uint8_t *b, int n)
{
    qtest_writew(qts, RTC_I2C_BASE + I2C_V2_SA, RTC_ADDR);
    qtest_writew(qts, RTC_I2C_BASE + I2C_V2_CNT, n);
    qtest_writew(qts, RTC_I2C_BASE + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT | I2C_CON_STP);
    for (int i = 0; i < n; i++) {
        b[i] = qtest_readw(qts, RTC_I2C_BASE + I2C_V2_DATA) & 0xff;
    }
}

/* Address, repeated start, read (19.6 2) */
static void rtc_read(QTestState *qts, uint8_t reg, uint8_t *b, int n)
{
    g_assert_true(rtc_tx(qts, &reg, 1, false));
    rtc_read_next(qts, b, n);
}

static uint8_t rtc_read1(QTestState *qts, uint8_t reg)
{
    uint8_t v;

    rtc_read(qts, reg, &v, 1);
    return v;
}

static void rtc_write(QTestState *qts, uint8_t reg, const uint8_t *v, int n)
{
    g_autofree uint8_t *b = g_malloc(n + 1);

    b[0] = reg;
    memcpy(b + 1, v, n);
    g_assert_true(rtc_tx(qts, b, n + 1, true));
}

static void rtc_write1(QTestState *qts, uint8_t reg, uint8_t v)
{
    rtc_write(qts, reg, &v, 1);
}

static void check_time(QTestState *qts, const uint8_t *want)
{
    uint8_t t[7];

    rtc_read(qts, R_SEC, t, 7);
    for (int i = 0; i < 7; i++) {
        g_assert_cmphex(t[i], ==, want[i]);
    }
}

/*
 * Watches /IRQ. The pin's level is reported from its next update on, so
 * one is forced by a flag write that changes nothing.
 */
static void nirq_watch(QTestState *qts)
{
    qtest_irq_intercept_out_named(qts, RTC_PATH, "nirq");
    rtc_write1(qts, R_FLAG, 0xff);
    g_assert_true(qtest_get_irq(qts, 0));
}

static bool nirq(QTestState *qts)
{
    return qtest_get_irq(qts, 0);
}

static void set_tc(QTestState *qts, uint16_t preset)
{
    uint8_t b[2] = { preset & 0xff, preset >> 8 };

    rtc_write(qts, R_TC0, b, 2);
}

static uint16_t get_tc(QTestState *qts)
{
    uint8_t b[2];

    rtc_read(qts, R_TC0, b, 2);
    return b[0] | (b[1] << 8);
}

/* Table 13 with a good cell; the clock counts across a new year. */
static void test_reset_running(void)
{
    /* SEC MIN HOUR WEEK(Thursday) DAY MONTH YEAR */
    static const uint8_t t0[7] = { 0x58, 0x59, 0x23, 0x10, 0x31, 0x12, 0x26 };
    static const uint8_t t1[7] = { 0x01, 0x00, 0x00, 0x20, 0x01, 0x01, 0x27 };
    QTestState *qts = rtc_init(BASE_ARGS);

    g_assert_cmphex(rtc_read1(qts, R_EXT), ==, 0x04);
    /* VLF 0: the cell kept the time; RSF 1 */
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, FLAG_RSF);
    g_assert_cmphex(rtc_read1(qts, R_CTRL0), ==, 0);
    g_assert_cmphex(rtc_read1(qts, R_CTRL1), ==, 0);
    g_assert_cmphex(rtc_read1(qts, R_DOFF), ==, 0);
    g_assert_cmphex(rtc_read1(qts, R_EXT1), ==, 0);
    check_time(qts, t0);
    qtest_clock_step(qts, 3 * SEC);
    check_time(qts, t1);
    qtest_quit(qts);
}

/* Dead cell: a power-on reset, FLAG 06h, time from 2000; VLF, VBLF. */
static void test_battery_off(void)
{
    static const uint8_t t0[7] = { 0x00, 0x00, 0x00, 0x40, 0x01, 0x01, 0x00 };
    QTestState *qts = rtc_init(BASE_ARGS " -global rx8130.battery-ok=off");

    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, FLAG_RSF | FLAG_VLF);
    g_assert_cmphex(rtc_read1(qts, R_EXT), ==, 0x04);
    check_time(qts, t0);
    rtc_write1(qts, R_FLAG, 0xff);      /* a 1 is ignored: nothing changes */
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, FLAG_RSF | FLAG_VLF);
    rtc_write1(qts, R_FLAG, (uint8_t)~FLAG_VLF);    /* as Linux's set_time */
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, FLAG_RSF);
    rtc_write1(qts, R_FLAG, 0);
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, 0);

    /* VBLF (Table 42): needs INIEN once, and VBLFE or CHGEN */
    rtc_write1(qts, R_EXT1, 1);
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, 0);
    rtc_write1(qts, R_CTRL1, CTRL1_INIEN);
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, FLAG_VBLF);
    rtc_write1(qts, R_CTRL1, 0);        /* goes on with INIEN back at 0 */
    rtc_write1(qts, R_FLAG, 0);
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, FLAG_VBLF);
    rtc_write1(qts, R_EXT1, 0);
    rtc_write1(qts, R_FLAG, 0);
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, 0);
    rtc_write1(qts, R_CTRL1, CTRL1_CHGEN);
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, FLAG_VBLF);
    /* no full charge with a dead cell */
    rtc_write1(qts, R_CTRL1, CTRL1_INIEN | CTRL1_CHGEN);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_VBFF, ==, 0);
    qtest_quit(qts);
}

/* Good cell: no VBLF; VBFF while charging with a full-charge level set. */
static void test_battery_ok_flags(void)
{
    QTestState *qts = rtc_init(BASE_ARGS);

    rtc_write1(qts, R_FLAG, 0);
    rtc_write1(qts, R_EXT1, 1);
    rtc_write1(qts, R_CTRL1, CTRL1_INIEN);
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, 0);
    rtc_write1(qts, R_CTRL1, CTRL1_INIEN | CTRL1_CHGEN);
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, FLAG_VBFF);
    rtc_write1(qts, R_FLAG, 0);         /* read only */
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, FLAG_VBFF);
    /* BFVSEL 11b: charging without limit, no detection (Table 39) */
    rtc_write1(qts, R_CTRL1, CTRL1_INIEN | CTRL1_CHGEN | 0x03);
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, 0);
    rtc_write1(qts, R_CTRL1, CTRL1_CHGEN);
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, 0);
    qtest_quit(qts);
}

/* Which bits exist, the address rows, a read without an address. */
static void test_access(void)
{
    static const uint8_t ones[7] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    static const uint8_t mask[7] = { 0x7f, 0x7f, 0x3f, 0x7f, 0x3f, 0x1f, 0xff };
    static const uint8_t t[7] = { 0x00, 0x00, 0x00, 0x01, 0x01, 0x01, 0x00 };
    static const uint8_t ram[4] = { 0xde, 0xad, 0xbe, 0xef };
    static const uint8_t wrap[2] = { 0x11, 0x22 };
    QTestState *qts = rtc_init(BASE_ARGS);
    uint8_t b[4];

    /* time registers, held by STOP */
    rtc_write1(qts, R_CTRL0, CTRL0_STOP);
    rtc_write(qts, R_SEC, ones, 7);
    check_time(qts, mask);
    rtc_write(qts, R_SEC, t, 7);
    rtc_write1(qts, R_CTRL0, 0);
    check_time(qts, t);

    /* alarm: AE and the RAM bits, all 8 */
    rtc_write(qts, R_ALMIN, ones, 3);
    rtc_read(qts, R_ALMIN, b, 3);
    g_assert_cmpmem(b, 3, ones, 3);
    /* timer counter: the preset reads back with TE 0 */
    set_tc(qts, 0xa55a);
    g_assert_cmphex(get_tc(qts), ==, 0xa55a);
    set_tc(qts, 0);

    rtc_write1(qts, R_EXT, 0xef);       /* all but TE */
    g_assert_cmphex(rtc_read1(qts, R_EXT), ==, 0xef);
    rtc_write1(qts, R_EXT, 0x04);
    rtc_write1(qts, R_CTRL0, 0x3f);
    g_assert_cmphex(rtc_read1(qts, R_CTRL0), ==, 0x3f);
    rtc_write1(qts, R_CTRL0, CTRL0_TEST);
    g_assert_cmphex(rtc_read1(qts, R_CTRL0), ==, CTRL0_TEST);
    rtc_write1(qts, R_CTRL0, 0);
    rtc_write1(qts, R_CTRL1, 0xff);     /* bit 3 is 0 */
    g_assert_cmphex(rtc_read1(qts, R_CTRL1), ==, 0xf7);
    rtc_write1(qts, R_CTRL1, 0);
    rtc_write1(qts, R_DOFF, 0xff);
    g_assert_cmphex(rtc_read1(qts, R_DOFF), ==, 0xff);
    rtc_write1(qts, R_EXT1, 0xff);      /* VBLFE only */
    g_assert_cmphex(rtc_read1(qts, R_EXT1), ==, 0x01);
    rtc_write1(qts, R_EXT1, 0);

    /* flags: a written 1 sets nothing, bit 6 is 0 */
    rtc_write1(qts, R_FLAG, 0);
    rtc_write1(qts, R_FLAG, 0xff);
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, 0);

    /* RAM 20h-23h, a burst */
    rtc_write(qts, R_RAM0, ram, 4);
    rtc_read(qts, R_RAM0, b, 4);
    g_assert_cmpmem(b, 4, ram, 4);

    /* the manufacturer's addresses: 0, writes ignored */
    rtc_write1(qts, 0x24, 0x55);
    g_assert_cmphex(rtc_read1(qts, 0x24), ==, 0);
    g_assert_cmphex(rtc_read1(qts, 0x0f), ==, 0);
    g_assert_cmphex(rtc_read1(qts, 0x32), ==, 0);
    g_assert_cmphex(rtc_read1(qts, 0x40), ==, 0);
    g_assert_cmphex(rtc_read1(qts, 0x90), ==, 0);

    /* 19.6: 1Fh -> 10h, 2Fh -> 20h, 3Fh -> 30h */
    rtc_write1(qts, R_CTRL1, 0x41);
    rtc_read(qts, R_CTRL1, b, 2);
    g_assert_cmphex(b[0], ==, 0x41);
    g_assert_cmphex(b[1], ==, 0x00);    /* SEC */
    rtc_write1(qts, R_CTRL1, 0);
    rtc_read(qts, 0x2f, b, 2);
    g_assert_cmphex(b[0], ==, 0x00);
    g_assert_cmphex(b[1], ==, 0xde);
    rtc_read(qts, 0x3f, b, 2);
    g_assert_cmphex(b[0], ==, 0x00);
    g_assert_cmphex(b[1], ==, 0xff);    /* DOFF */
    rtc_write(qts, 0x2f, wrap, 2);
    g_assert_cmphex(rtc_read1(qts, R_RAM0), ==, 0x22);

    /* a read without an address goes on: 21h, 22h */
    rtc_read_next(qts, b, 2);
    g_assert_cmphex(b[0], ==, 0xad);
    g_assert_cmphex(b[1], ==, 0xbe);
    qtest_quit(qts);
}

/*
 * Linux's ds1307_set_time() for the rx8130: a 7-byte burst at 10h, then
 * VLF cleared. Sub-seconds, STOP, a single field, week and leap day.
 */
static void test_set_time(void)
{
    /* 2030-06-15 12:34:56, a Saturday */
    static const uint8_t t[7] = { 0x56, 0x34, 0x12, 0x40, 0x15, 0x06, 0x30 };
    static const uint8_t t2[7] = { 0x58, 0x34, 0x12, 0x40, 0x15, 0x06, 0x30 };
    /* 2028-02-28 23:59:59, WEEK set to Saturday (it is its own counter) */
    static const uint8_t l0[7] = { 0x59, 0x59, 0x23, 0x40, 0x28, 0x02, 0x28 };
    static const uint8_t l1[7] = { 0x00, 0x00, 0x00, 0x01, 0x29, 0x02, 0x28 };
    static const uint8_t l2[7] = { 0x00, 0x00, 0x00, 0x02, 0x01, 0x03, 0x28 };
    QTestState *qts = rtc_init(BASE_ARGS " -global rx8130.battery-ok=off");

    qtest_clock_step(qts, SEC / 2);
    rtc_write(qts, R_SEC, t, 7);
    rtc_write1(qts, R_FLAG, (uint8_t)~FLAG_VLF);
    check_time(qts, t);
    /* the second written is a whole one from the write (14.1.1) */
    qtest_clock_step(qts, SEC * 6 / 10);
    check_time(qts, t);
    qtest_clock_step(qts, SEC * 14 / 10);
    check_time(qts, t2);

    /* a single field written while counting sets that field, and a
     * write of MIN keeps the phase of the running second */
    qtest_clock_step(qts, SEC / 2);
    rtc_write1(qts, R_MIN, 0x40);
    g_assert_cmphex(rtc_read1(qts, R_SEC), ==, 0x58);
    qtest_clock_step(qts, SEC * 6 / 10);
    g_assert_cmphex(rtc_read1(qts, R_SEC), ==, 0x59);
    g_assert_cmphex(rtc_read1(qts, R_MIN), ==, 0x40);
    g_assert_cmphex(rtc_read1(qts, R_SEC + 2), ==, 0x12);

    /* STOP holds it; it starts from the registers at STOP 0 (18.5) */
    rtc_write1(qts, R_CTRL0, CTRL0_STOP);
    rtc_write(qts, R_SEC, t, 7);
    qtest_clock_step(qts, 5 * SEC);
    check_time(qts, t);
    rtc_write1(qts, R_CTRL0, 0);
    qtest_clock_step(qts, 2 * SEC);
    check_time(qts, t2);

    /* 29 February in a year divisible by 4; Saturday -> Sunday -> Monday */
    rtc_write(qts, R_SEC, l0, 7);
    qtest_clock_step(qts, SEC);
    check_time(qts, l1);
    qtest_clock_step(qts, 24 * 3600 * SEC);
    check_time(qts, l2);
    qtest_quit(qts);
}

/* 14.3: the alarm as Linux's rx8130_set_alarm() arms it, then the rest. */
static void test_alarm(void)
{
    /* 2030-06-15 12:34:50, a Saturday */
    static const uint8_t t[7] = { 0x50, 0x34, 0x12, 0x40, 0x15, 0x06, 0x30 };
    static const uint8_t day[3] = { 0x35, 0x12, 0x15 };
    static const uint8_t hourly[3] = { 0x37, 0x80, 0x80 };
    static const uint8_t minutely[3] = { 0x80, 0x80, 0x80 };
    static const uint8_t sunday[3] = { 0x80, 0x80, 0x01 };
    static const uint8_t weekend[3] = { 0x80, 0x80, 0x41 };
    static const uint8_t wrong_day[3] = { 0x80, 0x80, 0x16 };
    QTestState *qts = rtc_init(BASE_ARGS);

    nirq_watch(qts);
    rtc_write(qts, R_SEC, t, 7);
    rtc_write1(qts, R_EXT, 0x04 | EXT_WADA);
    rtc_write1(qts, R_FLAG, 0);
    rtc_write(qts, R_ALMIN, day, 3);
    rtc_write1(qts, R_CTRL0, CTRL0_AIE);

    qtest_clock_step(qts, 9 * SEC);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_AF, ==, 0);
    g_assert_true(nirq(qts));
    qtest_clock_step(qts, SEC);                 /* 12:35:00 */
    g_assert_false(nirq(qts));
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_AF, ==, FLAG_AF);
    /* held, not released by itself */
    qtest_clock_step(qts, 30 * SEC);
    g_assert_false(nirq(qts));
    rtc_write1(qts, R_FLAG, (uint8_t)~FLAG_AF);
    g_assert_true(nirq(qts));
    qtest_clock_step(qts, 30 * SEC);            /* 12:36:00: no match */
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_AF, ==, 0);

    /* hour and day not compared: minute 37 of each hour */
    rtc_write(qts, R_ALMIN, hourly, 3);
    qtest_clock_step(qts, 60 * SEC);
    g_assert_false(nirq(qts));
    /* AIE gates the pin only (Table 25) */
    rtc_write1(qts, R_CTRL0, 0);
    g_assert_true(nirq(qts));
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_AF, ==, FLAG_AF);
    rtc_write1(qts, R_CTRL0, CTRL0_AIE);
    g_assert_false(nirq(qts));
    rtc_write1(qts, R_CTRL0, 0);
    rtc_write1(qts, R_FLAG, 0);

    /* the wrong day of the month; then all AE: once a minute; the flag
     * is set without AIE, and seen at the next access */
    rtc_write(qts, R_ALMIN, wrong_day, 3);
    qtest_clock_step(qts, 60 * SEC);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_AF, ==, 0);
    rtc_write(qts, R_ALMIN, minutely, 3);
    qtest_clock_step(qts, 60 * SEC);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_AF, ==, FLAG_AF);
    g_assert_true(nirq(qts));
    rtc_write1(qts, R_FLAG, 0);

    /* WADA 0: days of the week, several may be set (Table 26) */
    rtc_write1(qts, R_EXT, 0x04);
    rtc_write(qts, R_ALMIN, sunday, 3);
    qtest_clock_step(qts, 60 * SEC);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_AF, ==, 0);
    rtc_write(qts, R_ALMIN, weekend, 3);
    qtest_clock_step(qts, 60 * SEC);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_AF, ==, FLAG_AF);
    rtc_write1(qts, R_FLAG, 0);

    /* STOP 1: no alarm events (14.3.1) */
    rtc_write1(qts, R_CTRL0, CTRL0_STOP | CTRL0_AIE);
    qtest_clock_step(qts, 120 * SEC);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_AF, ==, 0);
    g_assert_true(nirq(qts));
    qtest_quit(qts);
}

/* 14.4: UF each second or minute; /IRQ low for tRTN1 with UIE. */
static void test_update(void)
{
    QTestState *qts = rtc_init(BASE_ARGS);

    nirq_watch(qts);
    rtc_write1(qts, R_FLAG, 0);
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, 0);
    qtest_clock_step(qts, SEC);                 /* 23:59:59 */
    g_assert_true(nirq(qts));                   /* UIE 0 */
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, FLAG_UF);
    rtc_write1(qts, R_FLAG, 0);
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, 0);

    rtc_write1(qts, R_CTRL0, CTRL0_UIE);
    qtest_clock_step(qts, SEC - 1);
    g_assert_true(nirq(qts));
    qtest_clock_step(qts, 1);                   /* 00:00:00 */
    g_assert_false(nirq(qts));
    qtest_clock_step(qts, TRTN_NS - 1);
    g_assert_false(nirq(qts));
    qtest_clock_step(qts, 1);                   /* released by itself */
    g_assert_true(nirq(qts));
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, FLAG_UF);   /* stays */

    qtest_clock_step(qts, SEC - TRTN_NS);       /* 00:00:01 */
    g_assert_false(nirq(qts));
    rtc_write1(qts, R_FLAG, 0);                 /* Table 29: at once */
    g_assert_true(nirq(qts));
    qtest_clock_step(qts, SEC);                 /* 00:00:02 */
    g_assert_false(nirq(qts));
    rtc_write1(qts, R_CTRL0, 0);                /* Table 30: at once */
    g_assert_true(nirq(qts));

    /* USEL 1: at the minute carry only */
    rtc_write1(qts, R_EXT, 0x04 | EXT_USEL);
    rtc_write1(qts, R_FLAG, 0);
    rtc_write1(qts, R_CTRL0, CTRL0_UIE);
    qtest_clock_step(qts, 57 * SEC);            /* 00:00:59 */
    g_assert_true(nirq(qts));
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, 0);
    qtest_clock_step(qts, SEC);                 /* 00:01:00 */
    g_assert_false(nirq(qts));
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, FLAG_UF);
    qtest_clock_step(qts, TRTN_NS);
    g_assert_true(nirq(qts));

    /* STOP 1: no update events (14.4.1) */
    rtc_write1(qts, R_CTRL0, CTRL0_STOP | CTRL0_UIE);
    rtc_write1(qts, R_EXT, 0x04);
    rtc_write1(qts, R_FLAG, 0);
    qtest_clock_step(qts, 5 * SEC);
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, 0);
    g_assert_true(nirq(qts));
    qtest_quit(qts);
}

/* 14.2: the wake-up timer. */
static void test_timer(void)
{
    QTestState *qts = rtc_init(BASE_ARGS);

    nirq_watch(qts);
    /* 18.7: TE 0, TF 0, TIE, the preset, TE 1; 1 Hz (TSEL 010b) */
    rtc_write1(qts, R_EXT, 0x02);
    rtc_write1(qts, R_FLAG, 0);
    rtc_write1(qts, R_CTRL0, CTRL0_TIE);
    set_tc(qts, 3);
    rtc_write1(qts, R_EXT, EXT_TE | 0x02);
    g_assert_cmphex(get_tc(qts), ==, 3);        /* the counting value */
    qtest_clock_step(qts, SEC);
    g_assert_cmphex(get_tc(qts), ==, 2);
    qtest_clock_step(qts, SEC * 3 / 2);
    g_assert_cmphex(get_tc(qts), ==, 1);
    g_assert_true(nirq(qts));
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, 0);
    qtest_clock_step(qts, SEC / 2);             /* zero */
    g_assert_false(nirq(qts));
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, FLAG_TF);
    g_assert_cmphex(get_tc(qts), ==, 3);        /* reloaded */
    qtest_clock_step(qts, TRTN_NS - 1);
    g_assert_false(nirq(qts));
    qtest_clock_step(qts, 1);                   /* tRTN2 */
    g_assert_true(nirq(qts));
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, FLAG_TF);
    rtc_write1(qts, R_FLAG, 0);

    /* TSTP holds the value, 0 goes on from it (Table 21) */
    rtc_write1(qts, R_CTRL0, CTRL0_TIE | CTRL0_TSTP);
    qtest_clock_step(qts, 5 * SEC);
    g_assert_cmphex(get_tc(qts), ==, 3);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, 0);
    rtc_write1(qts, R_CTRL0, CTRL0_TIE);
    qtest_clock_step(qts, 3 * SEC - 1);
    g_assert_true(nirq(qts));
    qtest_clock_step(qts, 1);
    g_assert_false(nirq(qts));
    rtc_write1(qts, R_FLAG, (uint8_t)~FLAG_TF); /* Table 18: at once */
    g_assert_true(nirq(qts));

    /* TE 0: the preset reads back, and can be written (Table 17) */
    rtc_write1(qts, R_EXT, 0x02);
    g_assert_cmphex(get_tc(qts), ==, 3);
    set_tc(qts, 1);
    g_assert_cmphex(get_tc(qts), ==, 1);
    /* TIE 0 and TE 0 release /IRQ at once (Tables 19, 17) */
    rtc_write1(qts, R_EXT, EXT_TE | 0x02);
    qtest_clock_step(qts, SEC);
    g_assert_false(nirq(qts));
    rtc_write1(qts, R_CTRL0, 0);
    g_assert_true(nirq(qts));
    rtc_write1(qts, R_CTRL0, CTRL0_TIE);
    qtest_clock_step(qts, SEC);
    g_assert_false(nirq(qts));
    rtc_write1(qts, R_EXT, 0x02);
    g_assert_true(nirq(qts));
    rtc_write1(qts, R_CTRL0, 0);
    rtc_write1(qts, R_FLAG, 0);

    /* 4096 Hz (000b): 4096 counts are a second (Table 22) */
    set_tc(qts, 4096);
    rtc_write1(qts, R_EXT, EXT_TE);
    qtest_clock_step(qts, SEC / 2);
    g_assert_cmphex(get_tc(qts), ==, 2048);
    qtest_clock_step(qts, SEC / 2 - 1);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, FLAG_TF);
    rtc_write1(qts, R_EXT, 0);
    rtc_write1(qts, R_FLAG, 0);

    /* 64 Hz (001b) */
    set_tc(qts, 64);
    rtc_write1(qts, R_EXT, EXT_TE | 0x01);
    qtest_clock_step(qts, SEC - 1);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, FLAG_TF);
    rtc_write1(qts, R_EXT, 0x01);
    rtc_write1(qts, R_FLAG, 0);

    /* 1/60 Hz (011b) and 1/3600 Hz (100b) */
    set_tc(qts, 2);
    rtc_write1(qts, R_EXT, EXT_TE | 0x03);
    qtest_clock_step(qts, 120 * SEC - 1);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, FLAG_TF);
    rtc_write1(qts, R_EXT, 0x03);
    rtc_write1(qts, R_FLAG, 0);
    set_tc(qts, 1);
    rtc_write1(qts, R_EXT, EXT_TE | 0x04);
    qtest_clock_step(qts, 3600 * SEC - 1);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, FLAG_TF);
    rtc_write1(qts, R_EXT, 0x04);
    rtc_write1(qts, R_FLAG, 0);

    /* a preset of 0: nothing (Table 22) */
    set_tc(qts, 0);
    rtc_write1(qts, R_EXT, EXT_TE | 0x02);
    qtest_clock_step(qts, 5 * SEC);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, 0);
    rtc_write1(qts, R_EXT, 0x02);

    /* TBKE 1: TBKON 1 counts in backup mode only, never here; TBKON 0
     * counts and TSTP is invalid (Tables 20, 21) */
    set_tc(qts, 1);
    rtc_write1(qts, R_CTRL0, CTRL0_TBKE | CTRL0_TBKON);
    rtc_write1(qts, R_EXT, EXT_TE | 0x02);
    qtest_clock_step(qts, 3 * SEC);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, 0);
    rtc_write1(qts, R_CTRL0, CTRL0_TBKE | CTRL0_TSTP);
    qtest_clock_step(qts, SEC);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, FLAG_TF);
    rtc_write1(qts, R_EXT, 0x02);
    rtc_write1(qts, R_FLAG, 0);

    /* STOP 1 stops the 1 Hz source, not the 4096 Hz one (Table 21) */
    rtc_write1(qts, R_CTRL0, CTRL0_STOP);
    set_tc(qts, 2);
    rtc_write1(qts, R_EXT, EXT_TE | 0x02);
    qtest_clock_step(qts, 5 * SEC);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, 0);
    g_assert_cmphex(get_tc(qts), ==, 2);
    rtc_write1(qts, R_EXT, 0x00);
    rtc_write1(qts, R_EXT, EXT_TE);
    qtest_clock_step(qts, SEC / 1000);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, FLAG_TF);
    qtest_quit(qts);
}

static void swrst_tail(QTestState *qts, uint8_t third)
{
    rtc_write1(qts, 0x50, 0x6c);
    rtc_write1(qts, 0x53, 0x01);
    rtc_write1(qts, 0x66, third);
    rtc_write1(qts, 0x6b, 0x02);
    rtc_write1(qts, 0x6b, 0x01);
}

/* 18.2: the software reset; time, alarm and RAM are kept. */
static void test_software_reset(void)
{
    /* 2030-06-15 12:34:56, a Saturday */
    static const uint8_t t[7] = { 0x56, 0x34, 0x12, 0x40, 0x15, 0x06, 0x30 };
    static const uint8_t t2[7] = { 0x58, 0x34, 0x12, 0x40, 0x15, 0x06, 0x30 };
    static const uint8_t ram[4] = { 0x01, 0x23, 0x45, 0x67 };
    static const uint8_t alarm[3] = { 0x35, 0x92, 0x15 };
    QTestState *qts = rtc_init(BASE_ARGS);
    uint8_t b[4];

    rtc_write(qts, R_SEC, t, 7);
    rtc_write(qts, R_RAM0, ram, 4);
    rtc_write(qts, R_ALMIN, alarm, 3);
    rtc_write1(qts, R_EXT, 0x2c);
    rtc_write1(qts, R_CTRL1, CTRL1_INIEN | CTRL1_CHGEN);
    rtc_write1(qts, R_DOFF, 0x85);
    rtc_write1(qts, R_EXT1, 1);
    rtc_write1(qts, R_FLAG, 0);
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, FLAG_VBFF);

    /* TEST alone, or a wrong value on the way: nothing */
    rtc_write1(qts, R_CTRL0, 0x00);
    rtc_write1(qts, R_CTRL0, CTRL0_TEST);
    swrst_tail(qts, 0x02);
    g_assert_cmphex(rtc_read1(qts, R_CTRL0), ==, CTRL0_TEST);
    g_assert_cmphex(rtc_read1(qts, R_EXT), ==, 0x2c);
    /* without TEST: nothing */
    rtc_write1(qts, R_CTRL0, 0x00);
    swrst_tail(qts, 0x03);
    g_assert_cmphex(rtc_read1(qts, R_EXT), ==, 0x2c);

    /* steps 4 to 10 */
    rtc_write1(qts, R_CTRL0, 0x00);
    rtc_write1(qts, R_CTRL0, CTRL0_TEST);
    swrst_tail(qts, 0x03);
    g_assert_cmphex(rtc_read1(qts, R_CTRL0), ==, 0);    /* TEST cleared */
    g_assert_cmphex(rtc_read1(qts, R_EXT), ==, 0x04);
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, FLAG_RSF | FLAG_VLF);
    g_assert_cmphex(rtc_read1(qts, R_CTRL1), ==, 0);
    g_assert_cmphex(rtc_read1(qts, R_DOFF), ==, 0);
    g_assert_cmphex(rtc_read1(qts, R_EXT1), ==, 0);
    rtc_read(qts, R_RAM0, b, 4);
    g_assert_cmpmem(b, 4, ram, 4);
    rtc_read(qts, R_ALMIN, b, 3);
    g_assert_cmpmem(b, 3, alarm, 3);
    check_time(qts, t);
    qtest_clock_step(qts, 2 * SEC);
    check_time(qts, t2);
    qtest_quit(qts);
}

/* A machine reset is no power-up: time, flags and RAM stay. */
static void test_system_reset(void)
{
    static const uint8_t ram[4] = { 0xde, 0xad, 0xbe, 0xef };
    static const uint8_t t[7] = { 0x56, 0x34, 0x12, 0x40, 0x15, 0x06, 0x30 };
    static const uint8_t t2[7] = { 0x57, 0x34, 0x12, 0x40, 0x15, 0x06, 0x30 };
    QTestState *qts = rtc_init(BASE_ARGS " -global rx8130.battery-ok=off");
    uint8_t b[4];

    rtc_write(qts, R_RAM0, ram, 4);
    rtc_write(qts, R_SEC, t, 7);
    rtc_write1(qts, R_FLAG, 0);
    rtc_write1(qts, R_EXT, 0x0c);
    qtest_system_reset(qts);
    i2c_reset(qts);
    rtc_read(qts, R_RAM0, b, 4);
    g_assert_cmpmem(b, 4, ram, 4);
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, 0);     /* no new VLF */
    g_assert_cmphex(rtc_read1(qts, R_EXT), ==, 0x0c);
    check_time(qts, t);
    qtest_clock_step(qts, SEC);
    check_time(qts, t2);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/rx8130/reset-running", test_reset_running);
    qtest_add_func("/rx8130/battery-off", test_battery_off);
    qtest_add_func("/rx8130/battery-ok-flags", test_battery_ok_flags);
    qtest_add_func("/rx8130/access", test_access);
    qtest_add_func("/rx8130/set-time", test_set_time);
    qtest_add_func("/rx8130/alarm", test_alarm);
    qtest_add_func("/rx8130/update", test_update);
    qtest_add_func("/rx8130/timer", test_timer);
    qtest_add_func("/rx8130/software-reset", test_software_reset);
    qtest_add_func("/rx8130/system-reset", test_system_reset);

    return g_test_run();
}
