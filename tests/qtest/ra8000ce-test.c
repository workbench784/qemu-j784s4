/*
 * QTest for the Epson RA8000CE RTC (-device ra8000ce on j784s4-evm's
 * mcu_i2c1, address 0x32), reached through the OMAP I2C (V2) registers:
 * the reset values of Epson ETM64E-03 4.1/4.2, the running calendar from
 * -rtc base=, the power-on flags, setting the time with STOP, the 1/1024 s
 * counter, the binary counter, the in-bank address increment, mirrors,
 * the SRAM mode of banks 6/7, a system reset, the time update interrupt
 * (3.5), the alarm (3.6) and the wakeup timer (3.7) with the /INT output
 * (GPIO out "int-b").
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
#define R_SEC           0x00
#define R_ALM_MIN       0x07
#define R_ALM_HOUR      0x08
#define R_ALM_WEEK      0x09
#define R_WTCNT_L       0x0a
#define R_TCTL          0x0d
#define R_INTF          0x0e
#define R_TSTP_INTE     0x0f
#define R_SUBSEC_L      0x10
#define R_SEC_MIR       0x12
#define R_OFS_SUBSEC_L  0x1a
#define R_TCTL_MIR1     0x1d
#define R_INTF_MIR1     0x1e
#define R_CNTSEL        0x1f
#define R_EVIN1_CFG     0x21
#define R_BUF1_STAT     0x28
#define R_BUF1_CFG2     0x29
#define R_ALM_SEC       0x30
#define R_ALM_MIN_MIR   0x31
#define R_UPDISEL       0x34
#define R_TCTL_MIR3     0x3d
#define R_INTF_MIR3     0x3e
#define R_TSTP_INTE_MIR 0x3f
#define R_INTF_MIR4     0x45
#define R_BUF_INTF      0x46
#define R_EVNT_INTF     0x47
#define R_SRAM          0x60

#define INTE_STOP       0x01
#define INTE_AIE        0x08
#define INTE_UIE        0x20
#define INTE_CSEL       0x40        /* CSEL reset value, kept */
#define INTF_AF         0x08
#define INTF_UF         0x20
#define TCTL_TSEL       0x02        /* TSEL reset value, kept */
#define TCTL_WADA       0x08
#define TCTL_USEL0      0x20
#define UPDISEL_USEL1   0x02
#define R_WTICFG        0x38
#define R_WTCTL         0x39
#define INTE_TIE        0x10
#define INTF_TF         0x10
#define TCTL_TE         0x10
#define NS              NANOSECONDS_PER_SECOND
#define ALM_X           0x80
#define SRAMMOD         0x40

static void i2c_reset(QTestState *qts)
{
    qtest_writew(qts, RTC_I2C_BASE + I2C_V2_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, RTC_I2C_BASE + I2C_V2_SYSS);
}

static QTestState *rtc_init(const char *args)
{
    QTestState *qts = qtest_initf("-global ti-k3-i2c.bus-timing=off "
                                  "-machine j784s4-evm -device ra8000ce,"
                                  "bus=i2c-bus.8,address=0x32,id=rtc %s",
                                  args);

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

/* A read with no address byte: it goes on from the last address. */
static void rtc_read_on(QTestState *qts, uint8_t *b, int n)
{
    qtest_writew(qts, RTC_I2C_BASE + I2C_V2_SA, RTC_ADDR);
    qtest_writew(qts, RTC_I2C_BASE + I2C_V2_CNT, n);
    qtest_writew(qts, RTC_I2C_BASE + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT | I2C_CON_STP);
    for (int i = 0; i < n; i++) {
        b[i] = qtest_readw(qts, RTC_I2C_BASE + I2C_V2_DATA) & 0xff;
    }
}

/* Address byte, repeated start, read (Figure 3.10) */
static void rtc_read(QTestState *qts, uint8_t reg, uint8_t *b, int n)
{
    g_assert_true(rtc_tx(qts, &reg, 1, false));
    rtc_read_on(qts, b, n);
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

static void check_regs(QTestState *qts, uint8_t reg, const uint8_t *want,
                       int n)
{
    g_autofree uint8_t *b = g_malloc(n);

    rtc_read(qts, reg, b, n);
    for (int i = 0; i < n; i++) {
        if (b[i] != want[i]) {
            g_test_message("register 0x%02x", reg + i);
        }
        g_assert_cmphex(b[i], ==, want[i]);
    }
}

static void check_time(QTestState *qts, const uint8_t *want)
{
    check_regs(qts, R_SEC, want, 7);
}

#define BASE_ARGS "-rtc base=2026-12-31T23:59:58,clock=vm"
#define POR_ARGS  BASE_ARGS " -global ra8000ce.battery-ok=off"

/*
 * Battery good: the reset values of 4.2 (undefined bits 0), flags 0, QEMU's
 * RTC time in BCD and its mirrors; it counts across a new year.
 */
static void test_reset_running(void)
{
    /* SEC MIN HOUR WEEK(one-hot, Thursday) DAY MONTH YEAR */
    static const uint8_t t0[7] = { 0x58, 0x59, 0x23, 0x10, 0x31, 0x12, 0x26 };
    static const uint8_t t1[7] = { 0x01, 0x00, 0x00, 0x20, 0x01, 0x01, 0x27 };
    /* ALM_MIN..TSTP_INTE */
    static const uint8_t bank0[9] = {
        0x80, 0x80, 0x80, 0x01, 0x00, 0x00, 0x02, 0x00, 0x40,
    };
    /* OFS_SUBSEC_H..CNTSEL */
    static const uint8_t bank1[7] = { 0x00, 0x02, 0x00, 0x00, 0x02, 0x00, 0x07 };
    static const uint8_t bank2[10] = {
        0x00, 0x08, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x40, 0x00,
    };
    /* ALM_SEC..UPDISEL, WTICFG..TSTP_INTE_MIR */
    static const uint8_t bank3a[5] = { 0x00, 0x80, 0x80, 0x80, 0x00 };
    static const uint8_t bank3b[8] = {
        0x00, 0x00, 0x01, 0x00, 0x00, 0x02, 0x00, 0x40,
    };
    /* WRCMD_CFG..EVNT_INTF */
    static const uint8_t bank4[7] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00 };
    static const uint8_t bank5[5] = { 0x00, 0x00, 0x00, 0x00, 0x00 };
    QTestState *qts = rtc_init(BASE_ARGS);

    check_time(qts, t0);
    check_regs(qts, R_ALM_MIN, bank0, 9);
    check_regs(qts, R_SEC_MIR, t0, 7);
    check_regs(qts, 0x19, bank1, 7);
    check_regs(qts, 0x20, bank2, 10);
    check_regs(qts, R_ALM_SEC, bank3a, 5);
    check_regs(qts, 0x38, bank3b, 8);
    check_regs(qts, 0x41, bank4, 7);
    g_assert_cmphex(rtc_read1(qts, 0x51), ==, bank5[0]);
    g_assert_cmphex(rtc_read1(qts, 0x52), ==, bank5[1]);
    g_assert_cmphex(rtc_read1(qts, 0x54), ==, bank5[3]);
    g_assert_cmphex(rtc_read1(qts, 0x55), ==, bank5[4]);
    g_assert_cmphex(rtc_read1(qts, R_SUBSEC_L), ==, 0);
    g_assert_cmphex(rtc_read1(qts, R_SUBSEC_L + 1), ==, 0);

    qtest_clock_step(qts, 3 * NANOSECONDS_PER_SECOND);
    check_time(qts, t1);
    check_regs(qts, R_SEC_MIR, t1, 7);
    qtest_quit(qts);
}

/*
 * Power-on reset (no cell): INTF 0xc3 at all four addresses, the calendar
 * from 2000-01-01 (a Saturday); flags clear by writing 0 only, VLF not at
 * 0x45 (read-only there).
 */
static void test_power_on(void)
{
    static const uint8_t t0[7] = { 0x00, 0x00, 0x00, 0x40, 0x01, 0x01, 0x00 };
    QTestState *qts = rtc_init(POR_ARGS);

    check_time(qts, t0);
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, 0xc3);
    g_assert_cmphex(rtc_read1(qts, R_INTF_MIR1), ==, 0xc3);
    g_assert_cmphex(rtc_read1(qts, R_INTF_MIR3), ==, 0xc3);
    g_assert_cmphex(rtc_read1(qts, R_INTF_MIR4), ==, 0xc3);
    rtc_write1(qts, R_INTF, 0xff);              /* 1 keeps, sets nothing */
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, 0xc3);
    rtc_write1(qts, R_INTF_MIR4, 0x00);
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, 0x02);
    rtc_write1(qts, R_INTF_MIR1, 0x00);
    g_assert_cmphex(rtc_read1(qts, R_INTF_MIR3), ==, 0x00);

    /* BUF_INTF.RSTOF: write 0 to clear; BUF1_STAT read-only */
    rtc_write1(qts, R_BUF_INTF, 0xff);
    g_assert_cmphex(rtc_read1(qts, R_BUF_INTF), ==, 0x10);
    rtc_write1(qts, R_BUF_INTF, 0x00);
    g_assert_cmphex(rtc_read1(qts, R_BUF_INTF), ==, 0x00);
    rtc_write1(qts, R_EVNT_INTF, 0xff);
    g_assert_cmphex(rtc_read1(qts, R_EVNT_INTF), ==, 0x00);
    rtc_write1(qts, R_BUF1_STAT, 0x00);
    g_assert_cmphex(rtc_read1(qts, R_BUF1_STAT), ==, 0x40);
    qtest_quit(qts);
}

/*
 * Initial settings (2.2.3) and setting the time (3.2): STOP 1, a burst
 * write of SEC..YEAR, STOP 0. Stopped, nothing counts; writing SEC zeroes
 * the 1/1024 s counter, SEC_MIR does not.
 */
static void test_set_time(void)
{
    /* 2030-06-15 12:34:56, a Saturday */
    static const uint8_t t[7] = { 0x56, 0x34, 0x12, 0x40, 0x15, 0x06, 0x30 };
    static const uint8_t t2[7] = { 0x58, 0x34, 0x12, 0x40, 0x15, 0x06, 0x30 };
    QTestState *qts = rtc_init(BASE_ARGS);
    uint8_t sub[2];

    rtc_write1(qts, R_TSTP_INTE, INTE_STOP);
    g_assert_cmphex(rtc_read1(qts, R_TSTP_INTE_MIR), ==, INTE_STOP);
    rtc_write(qts, R_SEC, t, 7);
    qtest_clock_step(qts, 5 * NANOSECONDS_PER_SECOND);
    check_time(qts, t);                         /* stopped */
    rtc_read(qts, R_SUBSEC_L, sub, 2);
    g_assert_cmphex(sub[0], ==, 0);
    g_assert_cmphex(sub[1], ==, 0);
    rtc_write1(qts, R_TSTP_INTE, 0x00);
    qtest_clock_step(qts, 2 * NANOSECONDS_PER_SECOND +
                          NANOSECONDS_PER_SECOND / 2);
    check_time(qts, t2);
    rtc_read(qts, R_SUBSEC_L, sub, 2);          /* 512/1024 s */
    g_assert_cmphex(sub[0], ==, 0x00);
    g_assert_cmphex(sub[1], ==, 0x80);

    /* SEC_MIR keeps the sub-second, SEC zeroes it */
    rtc_write1(qts, R_SEC_MIR, 0x10);
    rtc_read(qts, R_SUBSEC_L, sub, 2);
    g_assert_cmphex(sub[1], ==, 0x80);
    g_assert_cmphex(rtc_read1(qts, R_SEC), ==, 0x10);
    rtc_write1(qts, R_SEC, 0x20);
    rtc_read(qts, R_SUBSEC_L, sub, 2);
    g_assert_cmphex(sub[1], ==, 0x00);
    qtest_clock_step(qts, NANOSECONDS_PER_SECOND / 4);
    rtc_read(qts, R_SUBSEC_L, sub, 2);          /* 256/1024 s */
    g_assert_cmphex(sub[0], ==, 0x00);
    g_assert_cmphex(sub[1], ==, 0x40);
    g_assert_cmphex(rtc_read1(qts, R_SEC), ==, 0x20);

    /* writing SUBSEC sets the sub-second: 1020/1024, then the carry */
    rtc_write(qts, R_SUBSEC_L, (const uint8_t[]){ 0x00, 0xff }, 2);
    qtest_clock_step(qts, NANOSECONDS_PER_SECOND / 128);
    g_assert_cmphex(rtc_read1(qts, R_SEC), ==, 0x21);
    qtest_quit(qts);
}

/*
 * The binary counter (CNTSEL.ACCBCD 0): SEC_BIN0-4 at 0x12-0x16, 33 bits;
 * SEC..YEAR read 0 and ignore writes; BINCNTEN 0 freezes it alone,
 * BCDCNTEN 0 the calendar alone.
 */
static void test_bin(void)
{
    static const uint8_t z[7] = { 0 };
    static const uint8_t b3[5] = { 0x03, 0x00, 0x00, 0x00, 0x00 };
    static const uint8_t big[5] = { 0xfe, 0xff, 0xff, 0xff, 0x01 };
    static const uint8_t wrap[5] = { 0x00, 0x00, 0x00, 0x00, 0x00 };
    QTestState *qts = rtc_init(POR_ARGS);

    qtest_clock_step(qts, 3 * NANOSECONDS_PER_SECOND);
    rtc_write1(qts, R_CNTSEL, 0x03);
    check_regs(qts, R_SEC, z, 7);
    check_regs(qts, R_SEC_MIR, b3, 5);
    g_assert_cmphex(rtc_read1(qts, 0x17), ==, 0);
    rtc_write1(qts, R_SEC + 1, 0x45);           /* ignored in BIN mode */

    rtc_write(qts, R_SEC_MIR, big, 5);
    check_regs(qts, R_SEC_MIR, big, 5);
    qtest_clock_step(qts, 2 * NANOSECONDS_PER_SECOND);
    check_regs(qts, R_SEC_MIR, wrap, 5);        /* 2^33 - 2 + 2 */

    rtc_write1(qts, R_CNTSEL, 0x01);            /* BIN counter stopped */
    qtest_clock_step(qts, 5 * NANOSECONDS_PER_SECOND);
    check_regs(qts, R_SEC_MIR, wrap, 5);
    rtc_write1(qts, R_CNTSEL, 0x05);            /* BCD view: 10 s run */
    g_assert_cmphex(rtc_read1(qts, R_SEC), ==, 0x10);
    g_assert_cmphex(rtc_read1(qts, R_SEC + 1), ==, 0x00);
    rtc_write1(qts, R_CNTSEL, 0x06);            /* BCD stopped, BIN runs */
    qtest_clock_step(qts, 4 * NANOSECONDS_PER_SECOND);
    g_assert_cmphex(rtc_read1(qts, R_SEC), ==, 0x10);
    rtc_write1(qts, R_CNTSEL, 0x02);
    g_assert_cmphex(rtc_read1(qts, R_SEC_MIR), ==, 0x04);
    qtest_quit(qts);
}

/*
 * The address: only its low 4 bits increment (0xF wraps to 0x0 in the
 * bank) and it is kept for a read without an address byte. Mirrors of
 * TCTL, TSTP_INTE, the alarms; read-only and write-only bits.
 */
static void test_address_mirrors(void)
{
    QTestState *qts = rtc_init(BASE_ARGS);
    uint8_t b[18], c[2];

    rtc_read(qts, R_SEC, b, 18);
    g_assert_cmphex(b[16], ==, b[0]);           /* 0x0F -> 0x00 */
    g_assert_cmphex(b[17], ==, b[1]);
    rtc_read(qts, R_TCTL, b, 1);
    rtc_read_on(qts, c, 2);                     /* goes on at 0x0E */
    g_assert_cmphex(c[0], ==, 0x00);
    g_assert_cmphex(c[1], ==, 0x40);

    rtc_write1(qts, R_TCTL_MIR3, 0xff);         /* bit 2 read-only */
    g_assert_cmphex(rtc_read1(qts, R_TCTL), ==, 0xfb);
    g_assert_cmphex(rtc_read1(qts, R_TCTL_MIR1), ==, 0xfb);
    rtc_write1(qts, R_TCTL, 0x02);
    rtc_write1(qts, R_ALM_MIN_MIR, 0x59);
    g_assert_cmphex(rtc_read1(qts, R_ALM_MIN), ==, 0x59);
    rtc_write1(qts, R_TSTP_INTE_MIR, 0x80);     /* CSEL 0b10, running */
    g_assert_cmphex(rtc_read1(qts, R_TSTP_INTE), ==, 0x80);
    rtc_write1(qts, R_OFS_SUBSEC_L, 0xff);      /* OFSFIN 1, OFSEN W */
    g_assert_cmphex(rtc_read1(qts, R_OFS_SUBSEC_L), ==, 0xfa);
    rtc_write1(qts, R_EVIN1_CFG, 0xff);
    g_assert_cmphex(rtc_read1(qts, R_EVIN1_CFG), ==, 0x1f);

    /* WTCNT preset 0x000000 reads 0x000001 */
    rtc_write(qts, R_WTCNT_L, (const uint8_t[]){ 0, 0, 0 }, 3);
    g_assert_cmphex(rtc_read1(qts, R_WTCNT_L), ==, 0x01);
    rtc_write(qts, R_WTCNT_L, (const uint8_t[]){ 0x34, 0x12, 0x00 }, 3);
    check_regs(qts, 0x3a, (const uint8_t[]){ 0x34, 0x12, 0x00 }, 3);
    qtest_quit(qts);
}

/*
 * Banks 6/7: the time stamp buffer, written only in SRAM mode; a system
 * reset (battery backed) keeps it, the flags and the clock.
 */
static void test_sram_reset(void)
{
    static const uint8_t ram[4] = { 0xde, 0xad, 0xbe, 0xef };
    static const uint8_t zero[4] = { 0 };
    QTestState *qts = rtc_init(POR_ARGS);

    rtc_write(qts, R_SRAM + 4, ram, 4);         /* direct mode: ignored */
    check_regs(qts, R_SRAM + 4, zero, 4);
    rtc_write1(qts, R_BUF1_CFG2, SRAMMOD);
    rtc_write(qts, R_SRAM + 4, ram, 4);
    check_regs(qts, R_SRAM + 4, ram, 4);
    rtc_write(qts, R_SRAM + 0x1c, ram, 1);      /* the last, 0x7c */
    g_assert_cmphex(rtc_read1(qts, R_SRAM + 0x1c), ==, 0xde);
    rtc_write1(qts, R_BUF1_CFG2, 0);
    check_regs(qts, R_SRAM + 4, ram, 4);        /* read in direct mode */

    rtc_write1(qts, R_INTF, 0);
    rtc_write1(qts, R_ALM_SEC, 0x30);
    qtest_clock_step(qts, 2 * NANOSECONDS_PER_SECOND);
    qtest_system_reset(qts);
    i2c_reset(qts);
    check_regs(qts, R_SRAM + 4, ram, 4);
    /* no new power-up; UF from the second updates (USEL 00, 3.5.2) */
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, INTF_UF);
    g_assert_cmphex(rtc_read1(qts, R_ALM_SEC), ==, 0x30);
    g_assert_cmphex(rtc_read1(qts, R_SEC), ==, 0x02);
    qtest_quit(qts);
}

/* /INT: GPIO out "int-b", 1 = Hi-Z (pulled up), 0 = low */
static void int_intercept(QTestState *qts)
{
    qtest_irq_intercept_out_named(qts, "/machine/peripheral/rtc", "int-b");
    rtc_write1(qts, R_INTF, 0);                 /* drives the level */
    g_assert_true(qtest_get_irq(qts, 0));
}

#define MS (NANOSECONDS_PER_SECOND / 1000)

/*
 * Time update interrupt (3.5, Table 3.9, Figure 3.17): UF at the carry
 * of the counter USEL1:USEL0 select (second, minute, hour, none), set
 * whether UIE is 1 or not; with UIE 1 /INT low for tRTN1 (7.812 ms), UF
 * kept; writing UIE or UF 0 releases /INT at once. No event while STOP
 * is 1 or BCDCNTEN is 0 (3.5.1 note).
 */
static void test_update_irq(void)
{
    QTestState *qts = rtc_init(BASE_ARGS);      /* 23:59:58.000 */

    int_intercept(qts);
    rtc_write1(qts, R_ALM_WEEK, 0x00);          /* alarm on no day */
    /* reset: second update, UIE 0: UF, /INT stays Hi-Z */
    qtest_clock_step(qts, NANOSECONDS_PER_SECOND / 2);
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, 0);
    qtest_clock_step(qts, NANOSECONDS_PER_SECOND / 2);   /* 23:59:59 */
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, INTF_UF);
    g_assert_true(qtest_get_irq(qts, 0));

    /* the enabling procedure (3.5.2), minute update */
    rtc_write1(qts, R_TSTP_INTE, INTE_CSEL);
    rtc_write1(qts, R_TCTL, TCTL_TSEL | TCTL_USEL0);
    rtc_write1(qts, R_INTF, 0);
    rtc_write1(qts, R_TSTP_INTE, INTE_CSEL | INTE_UIE);
    qtest_clock_step(qts, NANOSECONDS_PER_SECOND / 2);
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, 0);     /* no carry yet */
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_clock_step(qts, NANOSECONDS_PER_SECOND / 2);   /* 00:00:00 */
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, INTF_UF);
    qtest_clock_step(qts, 7 * MS);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_clock_step(qts, MS);                  /* past tRTN1 */
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, INTF_UF);  /* kept */
    /* back on the whole second: 00:00:00.008 + 57.992 s = 00:00:58 */
    qtest_clock_step(qts, 58 * NANOSECONDS_PER_SECOND - 8 * MS);
    rtc_write1(qts, R_INTF, 0);
    qtest_clock_step(qts, NANOSECONDS_PER_SECOND);
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, 0);     /* seconds: none */

    /* writing UF 0 releases /INT before tRTN1 */
    qtest_clock_step(qts, NANOSECONDS_PER_SECOND);       /* 00:01:00 */
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_clock_step(qts, 2 * MS);
    rtc_write1(qts, R_INTF, 0);
    g_assert_true(qtest_get_irq(qts, 0));

    /* hour update; writing UIE 0 releases /INT before tRTN1 */
    rtc_write1(qts, R_TCTL, TCTL_TSEL);
    rtc_write1(qts, R_UPDISEL, UPDISEL_USEL1);
    rtc_write(qts, R_SEC, (const uint8_t[]){ 0x59, 0x59 }, 2);  /* 00:59:59 */
    rtc_write1(qts, R_INTF, 0);
    qtest_clock_step(qts, NANOSECONDS_PER_SECOND / 2);
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, 0);
    qtest_clock_step(qts, NANOSECONDS_PER_SECOND / 2);   /* 01:00:00 */
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, INTF_UF);
    rtc_write1(qts, R_TSTP_INTE, INTE_CSEL);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, INTF_UF);

    /* USEL1:USEL0 = 11: no event, not even at the hour */
    rtc_write1(qts, R_TCTL, TCTL_TSEL | TCTL_USEL0);
    rtc_write1(qts, R_INTF, 0);
    rtc_write1(qts, R_TSTP_INTE, INTE_CSEL | INTE_UIE);
    qtest_clock_step(qts, 3600 * NANOSECONDS_PER_SECOND);
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, 0);
    g_assert_true(qtest_get_irq(qts, 0));

    /* second update, but STOP 1, then BCDCNTEN 0: no event */
    rtc_write1(qts, R_UPDISEL, 0);
    rtc_write1(qts, R_TCTL, TCTL_TSEL);
    rtc_write1(qts, R_TSTP_INTE, INTE_CSEL | INTE_UIE | INTE_STOP);
    qtest_clock_step(qts, 3 * NANOSECONDS_PER_SECOND);
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, 0);
    rtc_write1(qts, R_CNTSEL, 0x06);            /* BCD counter off */
    rtc_write1(qts, R_TSTP_INTE, INTE_CSEL | INTE_UIE);
    qtest_clock_step(qts, 3 * NANOSECONDS_PER_SECOND);
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, 0);
    g_assert_true(qtest_get_irq(qts, 0));
    rtc_write1(qts, R_CNTSEL, 0x07);            /* on: the next carry */
    qtest_clock_step(qts, NANOSECONDS_PER_SECOND);
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, INTF_UF);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

/*
 * Alarm (3.6, Figure 3.20): AF when every field with X*AE 0 matches the
 * counters, ALM_WEEKDAY a day-of-week mask (WADA 0) or a BCD day (WADA 1),
 * every second with all X*AE 1; set whether AIE is 1 or not. /INT low
 * while AF and AIE are 1: AIE 0 releases it with AF kept, AF 0 releases
 * it. No alarm while BCDCNTEN is 0.
 */
static void test_alarm(void)
{
    /* Thursday 2026-12-31 23:59:58; Friday is WEEKDAY bit 5 */
    QTestState *qts = rtc_init(BASE_ARGS);

    int_intercept(qts);
    /* no time update events (USEL 11) */
    rtc_write1(qts, R_UPDISEL, UPDISEL_USEL1);
    rtc_write1(qts, R_TCTL, TCTL_TSEL | TCTL_USEL0);

    /* the setting procedure (3.6.2): Friday 00:00:01 */
    rtc_write1(qts, R_TSTP_INTE, INTE_CSEL);
    rtc_write(qts, R_ALM_MIN, (const uint8_t[]){ 0x00, 0x00, 0x20 }, 3);
    rtc_write1(qts, R_ALM_SEC, 0x01);
    rtc_write1(qts, R_INTF, 0);
    rtc_write1(qts, R_TSTP_INTE, INTE_CSEL | INTE_AIE);
    qtest_clock_step(qts, 2 * NANOSECONDS_PER_SECOND);   /* 00:00:00 */
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, 0);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_clock_step(qts, NANOSECONDS_PER_SECOND);       /* 00:00:01 */
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, INTF_AF);
    qtest_clock_step(qts, NANOSECONDS_PER_SECOND);       /* no tRTN */
    g_assert_false(qtest_get_irq(qts, 0));
    rtc_write1(qts, R_TSTP_INTE, INTE_CSEL);    /* *2: AIE 0 */
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, INTF_AF);
    rtc_write1(qts, R_TSTP_INTE, INTE_CSEL | INTE_AIE);
    g_assert_false(qtest_get_irq(qts, 0));
    rtc_write1(qts, R_INTF, 0);                 /* *1: AF 0 */
    g_assert_true(qtest_get_irq(qts, 0));

    /* WADA 0, Thursday only: no alarm on Friday at 00:00:x */
    rtc_write1(qts, R_ALM_WEEK, 0x10);
    rtc_write1(qts, R_ALM_SEC, ALM_X);
    qtest_clock_step(qts, 3 * NANOSECONDS_PER_SECOND);
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, 0);

    /* WADA 1, day 1 (00:00, any second): AF; day 2: none */
    rtc_write1(qts, R_TCTL, TCTL_TSEL | TCTL_USEL0 | TCTL_WADA);
    rtc_write1(qts, R_ALM_WEEK, 0x01);
    qtest_clock_step(qts, NANOSECONDS_PER_SECOND);
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, INTF_AF);
    g_assert_false(qtest_get_irq(qts, 0));
    rtc_write1(qts, R_ALM_WEEK, 0x02);
    rtc_write1(qts, R_INTF, 0);
    qtest_clock_step(qts, NANOSECONDS_PER_SECOND);
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, 0);

    /* all X*AE 1: every second, AIE 0 too (AF only) */
    rtc_write1(qts, R_TSTP_INTE, INTE_CSEL);
    rtc_write(qts, R_ALM_MIN, (const uint8_t[]){ ALM_X, ALM_X, ALM_X }, 3);
    qtest_clock_step(qts, NANOSECONDS_PER_SECOND);
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, INTF_AF);
    g_assert_true(qtest_get_irq(qts, 0));
    rtc_write1(qts, R_INTF, 0);
    qtest_clock_step(qts, NANOSECONDS_PER_SECOND);
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, INTF_AF);

    /* BCDCNTEN 0: none */
    rtc_write1(qts, R_CNTSEL, 0x06);
    rtc_write1(qts, R_INTF, 0);
    qtest_clock_step(qts, 2 * NANOSECONDS_PER_SECOND);
    g_assert_cmphex(rtc_read1(qts, R_INTF), ==, 0);
    qtest_quit(qts);
}

/* /INT as the pin: true = released (Hi-Z), false = driven low */
static bool int_b(QTestState *qts)
{
    return qtest_get_irq(qts, 0);
}

static uint32_t wtcnt(QTestState *qts)
{
    uint8_t b[3];

    rtc_read(qts, R_WTCNT_L, b, 3);
    return b[0] | (b[1] << 8) | (b[2] << 16);
}

static void set_wtcnt(QTestState *qts, uint32_t v)
{
    rtc_write(qts, R_WTCNT_L, (const uint8_t[]){ v, v >> 8, v >> 16 }, 3);
}

/*
 * 3.7.2: count-down from the preset at 1 Hz; each reload sets TF and,
 * with TIE 1, /INT low for tRTN2 (7.812 ms); TF stays; TF or TIE written
 * 0 releases /INT; WTONETIM 1: no auto-return; TE 0 releases /INT and
 * WTCNT reads the preset again.
 */
static void test_wakeup_timer(void)
{
    QTestState *qts = rtc_init(BASE_ARGS);

    int_intercept(qts);
    set_wtcnt(qts, 3);
    rtc_write1(qts, R_INTF, 0);
    rtc_write1(qts, R_TSTP_INTE, INTE_CSEL | INTE_TIE);
    rtc_write1(qts, R_TCTL, 0x02 | TCTL_TE);   /* 1 Hz */
    g_assert_cmphex(wtcnt(qts), ==, 3);
    qtest_clock_step(qts, NS);
    g_assert_cmphex(wtcnt(qts), ==, 2);
    qtest_clock_step(qts, NS);
    g_assert_cmphex(wtcnt(qts), ==, 1);
    g_assert_cmphex(rtc_read1(qts, R_INTF) & INTF_TF, ==, 0);
    g_assert_true(int_b(qts));
    qtest_clock_step(qts, NS);                  /* 0: reload, TF */
    g_assert_cmphex(wtcnt(qts), ==, 3);
    g_assert_cmphex(rtc_read1(qts, R_INTF) & INTF_TF, ==, INTF_TF);
    g_assert_false(int_b(qts));
    qtest_clock_step(qts, 7 * MS);
    g_assert_false(int_b(qts));
    qtest_clock_step(qts, MS);                  /* tRTN2 */
    g_assert_true(int_b(qts));
    g_assert_cmphex(rtc_read1(qts, R_INTF) & INTF_TF, ==, INTF_TF);

    /* TF written 0 ends the pulse at once */
    qtest_clock_step(qts, 3 * NS - 8 * MS);
    g_assert_false(int_b(qts));
    rtc_write1(qts, R_INTF, 0);
    g_assert_true(int_b(qts));

    /* WTONETIM 1: low until TIE is written 0 */
    rtc_write1(qts, R_WTICFG, 0x08);
    qtest_clock_step(qts, 3 * NS);
    g_assert_false(int_b(qts));
    qtest_clock_step(qts, 100 * MS);
    g_assert_false(int_b(qts));
    rtc_write1(qts, R_TSTP_INTE, INTE_CSEL);
    g_assert_true(int_b(qts));

    /* TIE 0: TF sets, /INT stays released */
    rtc_write1(qts, R_INTF, 0);
    qtest_clock_step(qts, 3 * NS - 100 * MS);
    g_assert_cmphex(rtc_read1(qts, R_INTF) & INTF_TF, ==, INTF_TF);
    g_assert_true(int_b(qts));

    /* TE 0 releases a held /INT; WTCNT reads the preset */
    rtc_write1(qts, R_TSTP_INTE, INTE_CSEL | INTE_TIE);
    qtest_clock_step(qts, 3 * NS);
    g_assert_false(int_b(qts));
    rtc_write1(qts, R_TCTL, 0x02);
    g_assert_true(int_b(qts));
    set_wtcnt(qts, 5);
    g_assert_cmphex(wtcnt(qts), ==, 5);
    qtest_clock_step(qts, 10 * NS);
    g_assert_cmphex(wtcnt(qts), ==, 5);

    /* a preset of 0: no count, no TF */
    set_wtcnt(qts, 0);
    rtc_write1(qts, R_INTF, 0);
    rtc_write1(qts, R_TCTL, 0x02 | TCTL_TE);
    qtest_clock_step(qts, 5 * NS);
    g_assert_cmphex(wtcnt(qts), ==, 1);
    g_assert_cmphex(rtc_read1(qts, R_INTF) & INTF_TF, ==, 0);
    qtest_quit(qts);
}

/*
 * 3.7.2: count-up from 1 (UPDOWNMOD 1), the 64 Hz and 1024 Hz clocks
 * (tRTN2 7.812 ms and 488 us); the reload past the preset sets TF.
 */
static void test_wakeup_clocks(void)
{
    QTestState *qts = rtc_init(BASE_ARGS);
    int64_t p64 = NS / 64;

    int_intercept(qts);
    set_wtcnt(qts, 2);
    rtc_write1(qts, R_WTICFG, 0x01);            /* count-up */
    rtc_write1(qts, R_INTF, 0);
    rtc_write1(qts, R_TSTP_INTE, INTE_CSEL | INTE_TIE);
    rtc_write1(qts, R_TCTL, 0x01 | TCTL_TE);    /* 64 Hz */
    g_assert_cmphex(wtcnt(qts), ==, 1);
    qtest_clock_step(qts, p64);
    g_assert_cmphex(wtcnt(qts), ==, 2);
    g_assert_true(int_b(qts));
    qtest_clock_step(qts, p64);                 /* past 2: 1, TF */
    g_assert_cmphex(wtcnt(qts), ==, 1);
    g_assert_cmphex(rtc_read1(qts, R_INTF) & INTF_TF, ==, INTF_TF);
    g_assert_false(int_b(qts));
    qtest_clock_step(qts, 7 * MS);
    g_assert_false(int_b(qts));
    qtest_clock_step(qts, MS);
    g_assert_true(int_b(qts));

    /* 1024 Hz, count-down from 4: TF after 4/1024 s, /INT for 488 us */
    rtc_write1(qts, R_TCTL, 0x02);
    set_wtcnt(qts, 4);
    rtc_write1(qts, R_WTICFG, 0x00);
    rtc_write1(qts, R_INTF, 0);
    rtc_write1(qts, R_TCTL, 0x00 | TCTL_TE);
    /* 3/1024 s is 2929687.5 ns: step onto the third count, not 0.5 ns short */
    qtest_clock_step(qts, 3 * NS / 1024 + 1);
    g_assert_cmphex(wtcnt(qts), ==, 1);
    g_assert_true(int_b(qts));
    qtest_clock_step(qts, NS / 1024);
    g_assert_cmphex(wtcnt(qts), ==, 4);
    g_assert_false(int_b(qts));
    qtest_clock_step(qts, 400 * 1000);
    g_assert_false(int_b(qts));
    qtest_clock_step(qts, 100 * 1000);
    g_assert_true(int_b(qts));
    qtest_quit(qts);
}

/*
 * Table 3.13: WTSTOP suspends the count (kept, resumed), not with
 * WTSTOPCTL 1, where WTMODSEL 1 stops it (Normal mode); STOP stops it at
 * 1 Hz, not at 1024 Hz. WTRST reloads without TF, in count-down only
 * inside the WTRSTWIN window (Table 3.14).
 */
static void test_wakeup_control(void)
{
    QTestState *qts = rtc_init(BASE_ARGS);

    set_wtcnt(qts, 10);
    rtc_write1(qts, R_INTF, 0);
    rtc_write1(qts, R_TCTL, 0x02 | TCTL_TE);    /* 1 Hz, down */
    qtest_clock_step(qts, 2 * NS);
    g_assert_cmphex(wtcnt(qts), ==, 8);
    rtc_write1(qts, R_WTCTL, 0x01);             /* WTSTOP */
    qtest_clock_step(qts, 5 * NS);
    g_assert_cmphex(wtcnt(qts), ==, 8);
    rtc_write1(qts, R_WTCTL, 0x05);             /* WTSTOPCTL: WTSTOP off */
    qtest_clock_step(qts, NS);
    g_assert_cmphex(wtcnt(qts), ==, 7);
    rtc_write1(qts, R_WTCTL, 0x0c);             /* WTMODSEL 1: stopped */
    qtest_clock_step(qts, 3 * NS);
    g_assert_cmphex(wtcnt(qts), ==, 7);
    rtc_write1(qts, R_WTCTL, 0x00);
    qtest_clock_step(qts, NS);
    g_assert_cmphex(wtcnt(qts), ==, 6);

    /* STOP 1 at 1 Hz: stopped */
    rtc_write1(qts, R_TSTP_INTE, INTE_CSEL | INTE_STOP);
    qtest_clock_step(qts, 3 * NS);
    g_assert_cmphex(wtcnt(qts), ==, 6);
    rtc_write1(qts, R_TSTP_INTE, INTE_CSEL);
    qtest_clock_step(qts, NS);
    g_assert_cmphex(wtcnt(qts), ==, 5);

    /* WTRST: reload to the preset, no TF */
    rtc_write1(qts, R_WTCTL, 0x80);
    g_assert_cmphex(wtcnt(qts), ==, 10);
    g_assert_cmphex(rtc_read1(qts, R_WTCTL), ==, 0x00);   /* reads 0 */
    g_assert_cmphex(rtc_read1(qts, R_INTF) & INTF_TF, ==, 0);
    qtest_clock_step(qts, 3 * NS);
    g_assert_cmphex(wtcnt(qts), ==, 7);

    /* WTRSTWIN 01: accepted only at 2..1 */
    rtc_write1(qts, R_WTCTL, 0x10);
    rtc_write1(qts, R_WTCTL, 0x90);
    g_assert_cmphex(wtcnt(qts), ==, 7);
    qtest_clock_step(qts, 5 * NS);
    g_assert_cmphex(wtcnt(qts), ==, 2);
    rtc_write1(qts, R_WTCTL, 0x90);
    g_assert_cmphex(wtcnt(qts), ==, 10);
    g_assert_cmphex(rtc_read1(qts, R_INTF) & INTF_TF, ==, 0);

    /* STOP 1 at 1024 Hz: it goes on counting */
    rtc_write1(qts, R_WTCTL, 0x00);
    rtc_write1(qts, R_TCTL, 0x00);
    set_wtcnt(qts, 2048);
    rtc_write1(qts, R_TCTL, TCTL_TE);           /* 1024 Hz */
    rtc_write1(qts, R_TSTP_INTE, INTE_CSEL | INTE_STOP);
    qtest_clock_step(qts, NS);
    g_assert_cmphex(wtcnt(qts), ==, 1024);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/ra8000ce/reset-running", test_reset_running);
    qtest_add_func("/ra8000ce/power-on", test_power_on);
    qtest_add_func("/ra8000ce/set-time", test_set_time);
    qtest_add_func("/ra8000ce/bin", test_bin);
    qtest_add_func("/ra8000ce/address-mirrors", test_address_mirrors);
    qtest_add_func("/ra8000ce/sram-reset", test_sram_reset);
    qtest_add_func("/ra8000ce/update-irq", test_update_irq);
    qtest_add_func("/ra8000ce/alarm", test_alarm);
    qtest_add_func("/ra8000ce/wakeup-timer", test_wakeup_timer);
    qtest_add_func("/ra8000ce/wakeup-clocks", test_wakeup_clocks);
    qtest_add_func("/ra8000ce/wakeup-control", test_wakeup_control);

    return g_test_run();
}
