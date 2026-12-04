/*
 * QTest for the Epson RX6110 RTC (-device rx6110 on j784s4-evm's
 * mcu_i2c1, address 0x32), reached through the OMAP I2C (V2) registers: the running clock
 * from -rtc base=, Linux's rtc-rx6110 init and set_time sequence, STOP,
 * the dead-cell VLF flag, user RAM, a system reset, and the alarm,
 * fixed-cycle timer and time update interrupts on the /IRQ pin.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/timer.h"
#include "libqtest.h"

#define RTC_I2C_BASE         0x40b10000ULL    /* mcu_i2c1 */
#define I2C_V2_SYSC          0x10
#define I2C_V2_IRQSTATUS_RAW 0x24
#define I2C_V2_IRQSTATUS     0x28
#define I2C_V2_IRQENABLE_SET 0x2c
#define I2C_V2_BUF           0x94
#define I2C_V2_SYSS          0x90
#define I2C_V2_BUFSTAT       0xc0
#define I2C_V2_CNT           0x98
#define I2C_V2_DATA          0x9c
#define I2C_V2_CON           0xa4
#define I2C_V2_SA            0xac

#define I2C_SYSC_SRST   (1 << 1)
#define I2C_STAT_AL     (1 << 0)
#define I2C_STAT_NACK   (1 << 1)
#define I2C_STAT_ARDY   (1 << 2)
#define I2C_STAT_RRDY   (1 << 3)
#define I2C_STAT_XRDY   (1 << 4)
#define I2C_STAT_RDR    (1 << 13)
#define I2C_STAT_XDR    (1 << 14)
#define I2C_BUF_RXFIF_CLR (1 << 14)
#define I2C_BUF_TXFIF_CLR (1 << 6)
#define I2C_CON_EN      (1 << 15)
#define I2C_CON_MST     (1 << 10)
#define I2C_CON_TRX     (1 << 9)
#define I2C_CON_STP     (1 << 1)
#define I2C_CON_STT     (1 << 0)

#define RTC_ADDR        0x32
#define R_SEC           0x10
#define R_WEEK          0x13
#define R_ALMIN         0x18
#define R_EXT           0x1d
#define R_FLAG          0x1e
#define R_CTRL          0x1f
#define R_USER0         0x20
#define R_RES1          0x17
#define R_IRQ           0x32
#define FLAG_VLF        0x02
#define FLAG_AF         0x08
#define FLAG_TF         0x10
#define FLAG_UF         0x20
#define R_ALHOUR        0x19
#define R_ALWD          0x1a
#define R_TC0           0x1b
#define R_TC1           0x1c
#define EXT_TE          0x10
#define EXT_USEL        0x20
#define EXT_WADA        0x08
#define CTRL_AIE        0x08
#define CTRL_TIE        0x10
#define CTRL_UIE        0x20
#define CTRL_TSTP       0x04
#define AL_AE           0x80
#define MS              (1000 * 1000LL)
#define CTRL_STOP       0x40
#define READ_FLAG       0x80    /* Linux's regmap read_flag_mask */

static void i2c_reset(QTestState *qts)
{
    qtest_writew(qts, RTC_I2C_BASE + I2C_V2_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, RTC_I2C_BASE + I2C_V2_SYSS);
}

static QTestState *rtc_init(const char *args)
{
    QTestState *qts = qtest_initf("-global ti-k3-i2c.bus-timing=off -machine j784s4-evm -device rx6110,bus=i2c-bus.8,"
                                  "address=0x32 %s", args);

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

/* Register byte with bit 7 set (as Linux's regmap), repeated start, read */
static void rtc_read(QTestState *qts, uint8_t reg, uint8_t *b, int n)
{
    uint8_t p = reg | READ_FLAG;

    g_assert_true(rtc_tx(qts, &p, 1, false));
    qtest_writew(qts, RTC_I2C_BASE + I2C_V2_CNT, n);
    qtest_writew(qts, RTC_I2C_BASE + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT | I2C_CON_STP);
    for (int i = 0; i < n; i++) {
        b[i] = qtest_readw(qts, RTC_I2C_BASE + I2C_V2_DATA) & 0xff;
    }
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

#define BASE_ARGS "-rtc base=2026-12-31T23:59:58,clock=vm"

/* Battery good: VLF 0, QEMU's RTC time; it counts across a new year. */
static void test_running(void)
{
    /* SEC MIN HOUR WEEK(one-hot, Thursday) DAY MONTH YEAR */
    static const uint8_t t0[7] = { 0x58, 0x59, 0x23, 0x10, 0x31, 0x12, 0x26 };
    static const uint8_t t1[7] = { 0x01, 0x00, 0x00, 0x20, 0x01, 0x01, 0x27 };
    QTestState *qts = rtc_init(BASE_ARGS);

    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, 0);
    g_assert_cmphex(rtc_read1(qts, R_CTRL), ==, 0);
    check_time(qts, t0);
    qtest_clock_step(qts, 3 * NANOSECONDS_PER_SECOND);
    check_time(qts, t1);
    qtest_quit(qts);
}

/*
 * Linux's rx6110_init() then rx6110_set_time(): EXT.TE 0, the default
 * register patch, flags but VLF cleared; STOP 1, a burst write of the
 * time, VLF 0, STOP 0. It then counts from there; STOP freezes it.
 */
static void test_linux_set_time(void)
{
    /* 2030-06-15 12:34:56, a Saturday */
    static const uint8_t t[7] = { 0x56, 0x34, 0x12, 0x40, 0x15, 0x06, 0x30 };
    static const uint8_t t2[7] = { 0x58, 0x34, 0x12, 0x40, 0x15, 0x06, 0x30 };
    static const uint8_t patch[][2] = {
        { R_RES1, 0xb8 }, { 0x30, 0x00 }, { 0x31, 0x10 }, { R_IRQ, 0x00 },
        { R_ALMIN, 0 }, { R_ALMIN + 1, 0 }, { R_ALMIN + 2, 0 },
    };
    QTestState *qts = rtc_init(BASE_ARGS);
    uint8_t v;

    rtc_write1(qts, R_EXT, rtc_read1(qts, R_EXT) & ~0x10);
    for (int i = 0; i < ARRAY_SIZE(patch); i++) {
        rtc_write1(qts, patch[i][0], patch[i][1]);
        g_assert_cmphex(rtc_read1(qts, patch[i][0]), ==, patch[i][1]);
    }
    rtc_write1(qts, R_FLAG, rtc_read1(qts, R_FLAG) & FLAG_VLF);

    rtc_write1(qts, R_CTRL, rtc_read1(qts, R_CTRL) | CTRL_STOP);
    rtc_write(qts, R_SEC, t, 7);
    qtest_clock_step(qts, 5 * NANOSECONDS_PER_SECOND);
    check_time(qts, t);                 /* stopped */
    rtc_write1(qts, R_FLAG, rtc_read1(qts, R_FLAG) & ~FLAG_VLF);
    rtc_write1(qts, R_CTRL, rtc_read1(qts, R_CTRL) & ~CTRL_STOP);
    qtest_clock_step(qts, 2 * NANOSECONDS_PER_SECOND);
    check_time(qts, t2);

    /* a single field written while counting sets that field */
    rtc_write1(qts, R_SEC + 1, 0x40);
    rtc_read(qts, R_SEC, &v, 1);
    g_assert_cmphex(v, ==, 0x58);
    g_assert_cmphex(rtc_read1(qts, R_SEC + 1), ==, 0x40);
    g_assert_cmphex(rtc_read1(qts, R_SEC + 2), ==, 0x12);
    qtest_quit(qts);
}

/* Dead backup cell: VLF set, cleared only by writing 0; time from 2000. */
static void test_battery_off(void)
{
    static const uint8_t t0[7] = { 0x00, 0x00, 0x00, 0x40, 0x01, 0x01, 0x00 };
    QTestState *qts = rtc_init(BASE_ARGS " -global rx6110.battery-ok=off");

    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, FLAG_VLF);
    check_time(qts, t0);
    rtc_write1(qts, R_FLAG, 0xff);      /* 1 keeps, sets nothing */
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, FLAG_VLF);
    rtc_write1(qts, R_FLAG, 0);
    g_assert_cmphex(rtc_read1(qts, R_FLAG), ==, 0);
    qtest_quit(qts);
}

/* User RAM, pointer bit 7, auto-increment; a system reset keeps it all. */
static void test_ram_reset(void)
{
    static const uint8_t ram[4] = { 0xde, 0xad, 0xbe, 0xef };
    QTestState *qts = rtc_init(BASE_ARGS " -global rx6110.battery-ok=off");
    uint8_t b[4];

    rtc_write(qts, R_USER0 + 0xc, ram, 4);
    rtc_read(qts, R_USER0 + 0xc, b, 4);
    g_assert_cmpmem(b, 4, ram, 4);
    rtc_write1(qts, R_FLAG, 0);
    qtest_system_reset(qts);
    i2c_reset(qts);
    rtc_read(qts, R_USER0 + 0xc, b, 4);
    g_assert_cmpmem(b, 4, ram, 4);
    /* no new power-up (UF counts the seconds since) */
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & ~FLAG_UF, ==, 0);
    qtest_quit(qts);
}

/* -device rx6110 with id=rtc, its /IRQ pin ("nirq") intercepted */
static QTestState *rtc_init_irq(const char *base)
{
    QTestState *qts = qtest_initf("-global ti-k3-i2c.bus-timing=off "
                                  "-machine j784s4-evm -device rx6110,"
                                  "bus=i2c-bus.8,address=0x32,id=rtc "
                                  "-rtc base=%s,clock=vm", base);

    i2c_reset(qts);
    qtest_irq_intercept_out_named(qts, "/machine/peripheral/rtc", "nirq");
    return qts;
}

/* The /IRQ pin: true = released (high), false = driven low */
static bool nirq(QTestState *qts)
{
    return qtest_get_irq(qts, 0);
}

/*
 * Alarm: compared at each minute carry, AE (bit 7) masks a field; a match
 * sets AF whether or not AIE; /IRQ is low while AF and AIE, released by
 * writing AF 0. WADA 1 compares the day of the month.
 */
static void test_alarm(void)
{
    QTestState *qts = rtc_init_irq("2026-01-01T00:00:30");   /* Thursday */

    rtc_write1(qts, R_ALMIN, 0x01);
    rtc_write1(qts, R_ALHOUR, 0x00);
    rtc_write1(qts, R_ALWD, 0x10);          /* Thursday */
    rtc_write1(qts, R_CTRL, CTRL_AIE);
    rtc_write1(qts, R_FLAG, 0);
    g_assert_true(nirq(qts));
    qtest_clock_step(qts, 20 * NANOSECONDS_PER_SECOND);      /* 00:00:50 */
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_AF, ==, 0);
    g_assert_true(nirq(qts));
    qtest_clock_step(qts, 20 * NANOSECONDS_PER_SECOND);      /* 00:01:10 */
    g_assert_false(nirq(qts));
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_AF, ==, FLAG_AF);
    rtc_write1(qts, R_FLAG, (uint8_t)~FLAG_AF);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_AF, ==, 0);
    g_assert_true(nirq(qts));

    /* minute 02 on a Friday only: no match today */
    rtc_write1(qts, R_ALMIN, 0x02);
    rtc_write1(qts, R_ALWD, 0x20);
    qtest_clock_step(qts, 60 * NANOSECONDS_PER_SECOND);      /* 00:02:10 */
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_AF, ==, 0);
    g_assert_true(nirq(qts));

    /* WADA 1: day 01, hour and minute masked: every minute today */
    rtc_write1(qts, R_ALMIN, AL_AE);
    rtc_write1(qts, R_ALHOUR, AL_AE);
    rtc_write1(qts, R_ALWD, 0x01);
    rtc_write1(qts, R_EXT, EXT_WADA);
    qtest_clock_step(qts, 60 * NANOSECONDS_PER_SECOND);      /* 00:03:10 */
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_AF, ==, FLAG_AF);
    g_assert_false(nirq(qts));
    rtc_write1(qts, R_CTRL, 0);             /* AIE 0 releases, AF stays */
    g_assert_true(nirq(qts));
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_AF, ==, FLAG_AF);
    qtest_quit(qts);
}

/*
 * Fixed-cycle timer: preset 5 at 1 Hz (TSEL 2); TE 0 -> 1 starts it; at
 * zero TF is set, the preset reloads, and with TIE /IRQ pulses low for
 * 7.57 ms. TSTP pauses it.
 */
static void test_timer(void)
{
    QTestState *qts = rtc_init_irq("2026-01-01T00:00:00");

    rtc_write1(qts, R_TC0, 5);
    rtc_write1(qts, R_TC1, 0);
    rtc_write1(qts, R_CTRL, CTRL_TIE);
    rtc_write1(qts, R_FLAG, 0);
    rtc_write1(qts, R_EXT, EXT_TE | 2);
    qtest_clock_step(qts, 5 * NANOSECONDS_PER_SECOND - MS);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, 0);
    g_assert_true(nirq(qts));
    qtest_clock_step(qts, 2 * MS);
    g_assert_false(nirq(qts));
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, FLAG_TF);
    qtest_clock_step(qts, 8 * MS);
    g_assert_true(nirq(qts));                       /* pulse ended */
    g_assert_cmphex(rtc_read1(qts, R_TC0), ==, 5);  /* preset reads back */

    rtc_write1(qts, R_FLAG, (uint8_t)~FLAG_TF);
    qtest_clock_step(qts, 5 * NANOSECONDS_PER_SECOND);         /* reloaded */
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, FLAG_TF);

    /* TSTP: no count while paused */
    rtc_write1(qts, R_FLAG, (uint8_t)~FLAG_TF);
    rtc_write1(qts, R_CTRL, CTRL_TIE | CTRL_TSTP);
    qtest_clock_step(qts, 12 * NANOSECONDS_PER_SECOND);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, 0);
    g_assert_true(nirq(qts));

    /* TE 0: stopped */
    rtc_write1(qts, R_CTRL, CTRL_TIE);
    rtc_write1(qts, R_EXT, 2);
    qtest_clock_step(qts, 12 * NANOSECONDS_PER_SECOND);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_TF, ==, 0);
    qtest_quit(qts);
}

/*
 * Time update: each second (USEL 0) or minute (USEL 1) carry sets UF,
 * with or without UIE; with UIE /IRQ pulses low for 7.57 ms.
 */
static void test_update(void)
{
    QTestState *qts = rtc_init_irq("2026-01-01T00:00:10");

    rtc_write1(qts, R_FLAG, 0);
    qtest_clock_step(qts, NANOSECONDS_PER_SECOND + MS);
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_UF, ==, FLAG_UF);
    g_assert_true(nirq(qts));                       /* UIE 0 */

    rtc_write1(qts, R_EXT, EXT_USEL);
    rtc_write1(qts, R_FLAG, 0);
    qtest_clock_step(qts, 5 * NANOSECONDS_PER_SECOND);       /* 00:00:16 */
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_UF, ==, 0);
    rtc_write1(qts, R_CTRL, CTRL_UIE);
    /* the once-a-second tick sees the carry 1 ms after it */
    qtest_clock_step(qts, 44 * NANOSECONDS_PER_SECOND + 2 * MS);
    g_assert_false(nirq(qts));
    g_assert_cmphex(rtc_read1(qts, R_FLAG) & FLAG_UF, ==, FLAG_UF);
    qtest_clock_step(qts, 10 * MS);
    g_assert_true(nirq(qts));                       /* pulse ended */
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/rx6110/running", test_running);
    qtest_add_func("/rx6110/linux-set-time", test_linux_set_time);
    qtest_add_func("/rx6110/battery-off", test_battery_off);
    qtest_add_func("/rx6110/ram-reset", test_ram_reset);
    qtest_add_func("/rx6110/alarm", test_alarm);
    qtest_add_func("/rx6110/timer", test_timer);
    qtest_add_func("/rx6110/update", test_update);

    return g_test_run();
}
