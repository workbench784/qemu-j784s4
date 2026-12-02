/*
 * QTest for the TI TMP1075 temperature sensor (hw/sensor/tmp1075.c) as
 * the Toradex Aquila AM69 has it: /machine/som-temp at wkup_i2c0 0x4f
 * and /machine/carrier-temp at mcu_i2c0 0x4f on aquila-am69-dev, reached
 * through the OMAP I2C (V2) registers. Section and table numbers are
 * those of TI's data sheet SBOS854F:
 * - the reset values (Table 7-5), 0 C until the first conversion
 *   (7.3.1), the pointer register (7.3.2.3), byte and word access to
 *   the configuration register (7.5.1.2 note), read-only registers;
 * - conversions from the "temperature" property: the data format (Table
 *   7-1), the four conversion rates (Table 7-8), shutdown and one-shot
 *   (7.4.1, 7.4.2);
 * - ALERT: comparator and interrupt mode, the fault queue, polarity,
 *   the limits, the rail values that disable it (7.4.4);
 * - the SMBus alert response (7.3.2.6), the general-call reset
 *   (7.3.2.7), a machine reset.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/timer.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MCU_I2C0_BASE        0x40b00000ULL
#define WKUP_I2C0_BASE       0x42120000ULL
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

#define TMP_ADDR        0x4f
#define SMBUS_ARA       0x0c
#define SOM_PATH        "/machine/som-temp"
#define CARRIER_PATH    "/machine/carrier-temp"

#define R_TEMP          0x00
#define R_CFGR          0x01
#define R_LLIM          0x02
#define R_HLIM          0x03
#define R_DIEID         0x0f

/* the configuration register's upper byte */
#define CFG_SD          0x01
#define CFG_TM          0x02
#define CFG_POL         0x04
#define CFG_F4          0x18    /* F1:F0 11b: 4 faults */
#define CFG_F2          0x08    /* 01b: 2 faults */
#define CFG_R220        0x60    /* R1:R0 11b: 220 ms */
#define CFG_OS          0x80

#define MS              1000000LL
#define CONV_NS         5500000LL   /* 6.5: ADC conversion time, typ. */
#define P27             27500000LL  /* R1:R0 00b */

static uint64_t bus = WKUP_I2C0_BASE;

static void i2c_reset(QTestState *qts)
{
    qtest_writew(qts, bus + I2C_V2_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, bus + I2C_V2_SYSS);
}

static QTestState *tmp_init(void)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off -machine aquila-am69-dev");

    bus = MCU_I2C0_BASE;
    i2c_reset(qts);
    bus = WKUP_I2C0_BASE;
    i2c_reset(qts);
    return qts;
}

/* Returns true if the target acknowledged. */
static bool i2c_tx(QTestState *qts, uint8_t addr, const uint8_t *b, int n,
                   bool stop)
{
    qtest_writew(qts, bus + I2C_V2_SA, addr);
    qtest_writew(qts, bus + I2C_V2_CNT, n);
    qtest_writew(qts, bus + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_TRX | I2C_CON_STT |
                 (stop ? I2C_CON_STP : 0));
    for (int i = 0; i < n; i++) {
        qtest_writew(qts, bus + I2C_V2_DATA, b[i]);
    }
    return !(qtest_readw(qts, bus + I2C_V2_IRQSTATUS_RAW) & I2C_STAT_NACK);
}

/* A read at @addr; returns false if it was not acknowledged. */
static bool i2c_rx(QTestState *qts, uint8_t addr, uint8_t *b, int n)
{
    qtest_writew(qts, bus + I2C_V2_SA, addr);
    qtest_writew(qts, bus + I2C_V2_CNT, n);
    qtest_writew(qts, bus + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT | I2C_CON_STP);
    if (qtest_readw(qts, bus + I2C_V2_IRQSTATUS_RAW) & I2C_STAT_NACK) {
        i2c_reset(qts);
        return false;
    }
    for (int i = 0; i < n; i++) {
        b[i] = qtest_readw(qts, bus + I2C_V2_DATA) & 0xff;
    }
    return true;
}

static void set_ptr(QTestState *qts, uint8_t reg)
{
    g_assert_true(i2c_tx(qts, TMP_ADDR, &reg, 1, true));
}

/* The register the pointer stands at, 16 bits */
static uint16_t rd_cur(QTestState *qts)
{
    uint8_t b[2];

    g_assert_true(i2c_rx(qts, TMP_ADDR, b, 2));
    return (b[0] << 8) | b[1];
}

static uint16_t rd16(QTestState *qts, uint8_t reg)
{
    set_ptr(qts, reg);
    return rd_cur(qts);
}

static uint8_t rd8(QTestState *qts, uint8_t reg)
{
    uint8_t b;

    set_ptr(qts, reg);
    g_assert_true(i2c_rx(qts, TMP_ADDR, &b, 1));
    return b;
}

static void wr16(QTestState *qts, uint8_t reg, uint16_t val)
{
    uint8_t b[3] = { reg, val >> 8, val & 0xff };

    g_assert_true(i2c_tx(qts, TMP_ADDR, b, 3, true));
}

/* One data byte: the register's upper byte (as Linux's lm75 for CFGR) */
static void wr8(QTestState *qts, uint8_t reg, uint8_t val)
{
    uint8_t b[2] = { reg, val };

    g_assert_true(i2c_tx(qts, TMP_ADDR, b, 2, true));
}

static void set_temp(QTestState *qts, const char *path, int mc)
{
    qtest_qmp_assert_success(qts, "{'execute': 'qom-set', 'arguments': "
                             "{'path': %s, 'property': 'temperature', "
                             "'value': %d}}", path, mc);
}

static int get_temp(QTestState *qts, const char *path)
{
    QDict *rsp = qtest_qmp(qts, "{'execute': 'qom-get', 'arguments': "
                           "{'path': %s, 'property': 'temperature'}}", path);
    int v = qdict_get_int(rsp, "return");

    qobject_unref(rsp);
    return v;
}

/* Sets the temperature and lets one conversion of the 27.5 ms cycle pass */
static void conv(QTestState *qts, int mc)
{
    set_temp(qts, SOM_PATH, mc);
    qtest_clock_step(qts, P27);
}

/*
 * Watches ALERT. The pin's level is reported from its next update on:
 * the configuration write forces one.
 */
static void alert_watch(QTestState *qts, uint8_t cfg)
{
    qtest_irq_intercept_out_named(qts, SOM_PATH, "alert");
    wr8(qts, R_CFGR, cfg);
    g_assert_cmpint(qtest_get_irq(qts, 0), ==, !(cfg & CFG_POL));
}

static bool pin(QTestState *qts)
{
    return qtest_get_irq(qts, 0);
}

/* Table 7-5; 0 C until the first conversion is complete (7.3.1). */
static void test_reset(void)
{
    QTestState *qts = tmp_init();

    /* the pointer's reset value is 00h: TEMP */
    g_assert_cmphex(rd_cur(qts), ==, 0x0000);
    g_assert_cmphex(rd16(qts, R_CFGR), ==, 0x00ff);
    g_assert_cmphex(rd16(qts, R_LLIM), ==, 0x4b00);
    g_assert_cmphex(rd16(qts, R_HLIM), ==, 0x5000);
    g_assert_cmphex(rd16(qts, R_DIEID), ==, 0x7500);
    g_assert_cmpint(get_temp(qts, SOM_PATH), ==, 25000);
    qtest_clock_step(qts, CONV_NS - 1);
    g_assert_cmphex(rd16(qts, R_TEMP), ==, 0x0000);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(rd16(qts, R_TEMP), ==, 0x1900);     /* 25 C */
    qtest_quit(qts);
}

/* The pointer, byte and word access, read-only registers. */
static void test_access(void)
{
    QTestState *qts = tmp_init();
    uint8_t b[4];

    /* CFGR: one byte is bits 15:8 (7.5.1.2 note); the low byte is R/W */
    wr8(qts, R_CFGR, 0x60);
    g_assert_cmphex(rd8(qts, R_CFGR), ==, 0x60);
    g_assert_cmphex(rd16(qts, R_CFGR), ==, 0x60ff);
    wr16(qts, R_CFGR, 0x1234);
    g_assert_cmphex(rd16(qts, R_CFGR), ==, 0x1234);
    wr16(qts, R_CFGR, 0xffff);          /* OS reads 0 */
    g_assert_cmphex(rd16(qts, R_CFGR), ==, 0x7fff);
    wr16(qts, R_CFGR, 0x00ff);

    /* the limits: 16 bits R/W (Figures 7-14, 7-15) */
    wr16(qts, R_LLIM, 0xa5a5);
    wr16(qts, R_HLIM, 0x5a5f);
    g_assert_cmphex(rd16(qts, R_LLIM), ==, 0xa5a5);
    g_assert_cmphex(rd16(qts, R_HLIM), ==, 0x5a5f);
    wr8(qts, R_LLIM, 0x4b);             /* one byte: the upper one */
    g_assert_cmphex(rd16(qts, R_LLIM), ==, 0x4ba5);

    /* read only */
    qtest_clock_step(qts, 300 * MS);
    wr16(qts, R_TEMP, 0x7ff0);
    g_assert_cmphex(rd16(qts, R_TEMP), ==, 0x1900);
    wr16(qts, R_DIEID, 0x1234);
    g_assert_cmphex(rd16(qts, R_DIEID), ==, 0x7500);

    /* no register at 04h-0Eh; P7:P4 are 0 */
    wr16(qts, 0x04, 0xffff);
    g_assert_cmphex(rd16(qts, 0x04), ==, 0x0000);
    g_assert_cmphex(rd16(qts, 0x0e), ==, 0x0000);
    g_assert_cmphex(rd16(qts, 0xff), ==, 0x7500);
    g_assert_cmphex(rd16(qts, 0x13), ==, 0x5a5f);

    /* the pointer stays for the next reads; bytes go MSB, LSB, again */
    g_assert_cmphex(rd_cur(qts), ==, 0x5a5f);
    g_assert_true(i2c_rx(qts, TMP_ADDR, b, 4));
    g_assert_cmphex(b[0], ==, 0x5a);
    g_assert_cmphex(b[1], ==, 0x5f);
    g_assert_cmphex(b[2], ==, 0x5a);
    g_assert_cmphex(b[3], ==, 0x5f);
    qtest_quit(qts);
}

/* Table 7-1 and the conversion cycle of Table 7-8. */
static void test_conversion(void)
{
    static const struct {
        int mc;
        uint16_t reg;
    } fmt[] = {
        { 127937, 0x7ff0 }, { 100000, 0x6400 }, { 80000, 0x5000 },
        { 75000, 0x4b00 }, { 50000, 0x3200 }, { 250, 0x0040 },
        { 63, 0x0010 }, { 0, 0x0000 }, { -63, 0xfff0 }, { -250, 0xffc0 },
        { -25000, 0xe700 }, { -50000, 0xce00 }, { -128000, 0x8000 },
    };
    static const struct {
        uint8_t cfg;
        int64_t ns;
    } rate[] = {
        { 0x20, 55 * MS }, { 0x40, 110 * MS }, { 0x60, 220 * MS },
        { 0x00, P27 },
    };
    QTestState *qts = tmp_init();
    QDict *rsp;

    qtest_clock_step(qts, CONV_NS);
    g_assert_cmphex(rd16(qts, R_TEMP), ==, 0x1900);
    /* a new temperature shows at the next conversion, 27.5 ms on */
    set_temp(qts, SOM_PATH, 50000);
    g_assert_cmpint(get_temp(qts, SOM_PATH), ==, 50000);
    qtest_clock_step(qts, P27 - 1);
    g_assert_cmphex(rd16(qts, R_TEMP), ==, 0x1900);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(rd16(qts, R_TEMP), ==, 0x3200);
    /* a change in the middle of a cycle waits for its end */
    qtest_clock_step(qts, 10 * P27 + 10 * MS);
    set_temp(qts, SOM_PATH, 25000);
    qtest_clock_step(qts, P27 - 10 * MS - 1);
    g_assert_cmphex(rd16(qts, R_TEMP), ==, 0x3200);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(rd16(qts, R_TEMP), ==, 0x1900);

    for (int i = 0; i < ARRAY_SIZE(fmt); i++) {
        conv(qts, fmt[i].mc);
        g_assert_cmphex(rd16(qts, R_TEMP), ==, fmt[i].reg);
    }
    /* outside the result's range */
    rsp = qtest_qmp(qts, "{'execute': 'qom-set', 'arguments': {'path': %s, "
                    "'property': 'temperature', 'value': 128000}}", SOM_PATH);
    g_assert_true(qdict_haskey(rsp, "error"));
    qobject_unref(rsp);

    /* conversion rate: the cycle starts again at the write, 5.5 ms on */
    for (int i = 0; i < ARRAY_SIZE(rate); i++) {
        wr8(qts, R_CFGR, rate[i].cfg);
        set_temp(qts, SOM_PATH, 10000 + 1000 * i);
        qtest_clock_step(qts, CONV_NS);
        g_assert_cmphex(rd16(qts, R_TEMP), ==, (10 + i) << 8);
        set_temp(qts, SOM_PATH, 20000 + 1000 * i);
        qtest_clock_step(qts, rate[i].ns - 1);
        g_assert_cmphex(rd16(qts, R_TEMP), ==, (10 + i) << 8);
        qtest_clock_step(qts, 1);
        g_assert_cmphex(rd16(qts, R_TEMP), ==, (20 + i) << 8);
    }
    qtest_quit(qts);
}

/* 7.4.1, 7.4.2 */
static void test_shutdown_oneshot(void)
{
    QTestState *qts = tmp_init();

    qtest_clock_step(qts, CONV_NS);
    wr8(qts, R_CFGR, CFG_SD);
    set_temp(qts, SOM_PATH, 40000);
    qtest_clock_step(qts, 1000 * MS);
    g_assert_cmphex(rd16(qts, R_TEMP), ==, 0x1900);     /* no conversions */

    wr8(qts, R_CFGR, CFG_SD | CFG_OS);
    g_assert_cmphex(rd8(qts, R_CFGR), ==, CFG_SD);      /* OS reads 0 */
    qtest_clock_step(qts, CONV_NS - 1);
    g_assert_cmphex(rd16(qts, R_TEMP), ==, 0x1900);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(rd16(qts, R_TEMP), ==, 0x2800);
    /* one only: back in shutdown */
    set_temp(qts, SOM_PATH, 41000);
    qtest_clock_step(qts, 1000 * MS);
    g_assert_cmphex(rd16(qts, R_TEMP), ==, 0x2800);
    g_assert_cmphex(rd8(qts, R_CFGR), ==, CFG_SD);

    /* SD 0: continuous again, first result 5.5 ms on */
    wr8(qts, R_CFGR, 0);
    qtest_clock_step(qts, CONV_NS - 1);
    g_assert_cmphex(rd16(qts, R_TEMP), ==, 0x2800);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(rd16(qts, R_TEMP), ==, 0x2900);
    qtest_quit(qts);
}

/* 7.4.4.1, 7.4.4.3 and the fault queue. */
static void test_alert_comparator(void)
{
    QTestState *qts = tmp_init();

    qtest_clock_step(qts, CONV_NS);
    alert_watch(qts, 0);
    conv(qts, 79937);                   /* 79.9375 C: below HLIM */
    g_assert_true(pin(qts));
    conv(qts, 80000);                   /* at HLIM: active, low */
    g_assert_false(pin(qts));
    (void)rd16(qts, R_TEMP);            /* a read clears nothing here */
    g_assert_false(pin(qts));
    conv(qts, 77000);                   /* between the limits: stays */
    g_assert_false(pin(qts));
    conv(qts, 75000);                   /* at LLIM is not below it */
    g_assert_false(pin(qts));
    conv(qts, 74937);
    g_assert_true(pin(qts));
    conv(qts, 77000);                   /* between: stays inactive */
    g_assert_true(pin(qts));

    /* other limits: 20 C and 30 C; bits 3:0 are not compared */
    wr16(qts, R_LLIM, 0x140f);
    wr16(qts, R_HLIM, 0x1e0f);
    conv(qts, 30000);
    g_assert_false(pin(qts));
    conv(qts, 20000);
    g_assert_false(pin(qts));
    conv(qts, 19937);
    g_assert_true(pin(qts));
    wr16(qts, R_LLIM, 0x4b00);
    wr16(qts, R_HLIM, 0x5000);

    /* four consecutive faults (F1:F0 11b) */
    wr8(qts, R_CFGR, CFG_F4);
    for (int i = 0; i < 3; i++) {
        conv(qts, 85000);
        g_assert_true(pin(qts));
    }
    conv(qts, 85000);
    g_assert_false(pin(qts));
    for (int i = 0; i < 3; i++) {
        conv(qts, 70000);
        g_assert_false(pin(qts));
    }
    conv(qts, 70000);
    g_assert_true(pin(qts));
    /* a result under the limit starts the count again */
    conv(qts, 85000);
    conv(qts, 85000);
    conv(qts, 77000);
    for (int i = 0; i < 3; i++) {
        conv(qts, 85000);
        g_assert_true(pin(qts));
    }
    conv(qts, 85000);
    g_assert_false(pin(qts));

    /* a configuration write makes ALERT inactive and clears the count;
     * with two faults (01b) it is active again two conversions later */
    wr8(qts, R_CFGR, CFG_F2);
    g_assert_true(pin(qts));
    qtest_clock_step(qts, P27);
    g_assert_true(pin(qts));
    qtest_clock_step(qts, P27);
    g_assert_false(pin(qts));

    /* POL 1: active high (7.4.4.3) */
    wr8(qts, R_CFGR, CFG_POL);
    g_assert_false(pin(qts));
    qtest_clock_step(qts, P27);
    g_assert_true(pin(qts));
    conv(qts, 70000);
    g_assert_false(pin(qts));

    /* the rail values disable it (7.4.4) */
    wr8(qts, R_CFGR, 0);
    wr16(qts, R_LLIM, 0x8000);
    wr16(qts, R_HLIM, 0x7ff0);
    conv(qts, 127937);
    g_assert_true(pin(qts));
    conv(qts, -128000);
    g_assert_true(pin(qts));
    qtest_quit(qts);
}

/* 7.4.4.2 and the SMBus alert response of 7.3.2.6. */
static void test_alert_interrupt(void)
{
    QTestState *qts = tmp_init();
    uint8_t b;

    qtest_clock_step(qts, CONV_NS);
    alert_watch(qts, CFG_TM);
    /* no alert: the response address is not acknowledged */
    g_assert_false(i2c_rx(qts, SMBUS_ARA, &b, 1));
    conv(qts, 85000);
    g_assert_false(pin(qts));
    /* it stays whatever the temperature does */
    conv(qts, 77000);
    conv(qts, 60000);
    g_assert_false(pin(qts));
    /* a read of any register clears it */
    g_assert_cmphex(rd16(qts, R_HLIM), ==, 0x5000);
    g_assert_true(pin(qts));
    /* now the compare is with LLIM: 85 C does nothing, 60 C alerts */
    conv(qts, 85000);
    conv(qts, 85000);
    g_assert_true(pin(qts));
    conv(qts, 60000);
    g_assert_false(pin(qts));
    /* the alert response: the address, bit 0 = not POL for LLIM */
    g_assert_true(i2c_rx(qts, SMBUS_ARA, &b, 1));
    g_assert_cmphex(b, ==, (TMP_ADDR << 1) | 1);
    g_assert_true(pin(qts));
    g_assert_false(i2c_rx(qts, SMBUS_ARA, &b, 1));
    /* and with HLIM again: 60 C does nothing, 85 C alerts, bit 0 = POL */
    conv(qts, 60000);
    conv(qts, 61000);
    g_assert_true(pin(qts));
    conv(qts, 85000);
    g_assert_false(pin(qts));
    g_assert_true(i2c_rx(qts, SMBUS_ARA, &b, 1));
    g_assert_cmphex(b, ==, TMP_ADDR << 1);
    g_assert_true(pin(qts));

    /* a shutdown clears it, and the history: HLIM is compared again */
    conv(qts, 60000);
    g_assert_false(pin(qts));
    wr8(qts, R_CFGR, CFG_TM | CFG_SD);
    g_assert_true(pin(qts));
    wr8(qts, R_CFGR, CFG_TM | CFG_F2);
    qtest_clock_step(qts, CONV_NS + P27);       /* 60 C twice: nothing */
    g_assert_true(pin(qts));
    conv(qts, 85000);                           /* one fault of two */
    g_assert_true(pin(qts));
    qtest_clock_step(qts, P27);
    g_assert_false(pin(qts));

    /* POL 1: active high; the response's bit 0 is POL for HLIM */
    wr8(qts, R_CFGR, CFG_TM | CFG_POL);
    g_assert_false(pin(qts));
    qtest_clock_step(qts, P27);
    g_assert_true(pin(qts));
    g_assert_true(i2c_rx(qts, SMBUS_ARA, &b, 1));
    g_assert_cmphex(b, ==, (TMP_ADDR << 1) | 1);
    g_assert_false(pin(qts));

    /* comparator mode: no alert response (7.4.4.1) */
    wr8(qts, R_CFGR, 0);
    qtest_clock_step(qts, P27);
    g_assert_false(pin(qts));                   /* active, low */
    g_assert_false(i2c_rx(qts, SMBUS_ARA, &b, 1));
    g_assert_false(pin(qts));
    qtest_quit(qts);
}

/* 7.3.2.7: general call 06h; a machine reset; the carrier's sensor. */
static void test_resets_carrier(void)
{
    static const uint8_t gc_other = 0x04, gc_reset = 0x06;
    QTestState *qts = tmp_init();

    qtest_clock_step(qts, CONV_NS);
    wr16(qts, R_CFGR, 0x6812);
    wr16(qts, R_LLIM, 0x1000);
    wr16(qts, R_HLIM, 0x2000);
    set_temp(qts, SOM_PATH, 30000);
    qtest_clock_step(qts, 300 * MS);
    g_assert_cmphex(rd16(qts, R_TEMP), ==, 0x1e00);

    g_assert_true(i2c_tx(qts, 0x00, &gc_other, 1, true));
    g_assert_cmphex(rd16(qts, R_CFGR), ==, 0x6812);
    set_ptr(qts, R_HLIM);
    g_assert_true(i2c_tx(qts, 0x00, &gc_reset, 1, true));
    /* the pointer too: 00h, and TEMP 0 until the first conversion */
    g_assert_cmphex(rd_cur(qts), ==, 0x0000);
    g_assert_cmphex(rd16(qts, R_CFGR), ==, 0x00ff);
    g_assert_cmphex(rd16(qts, R_LLIM), ==, 0x4b00);
    g_assert_cmphex(rd16(qts, R_HLIM), ==, 0x5000);
    qtest_clock_step(qts, CONV_NS);
    g_assert_cmphex(rd16(qts, R_TEMP), ==, 0x1e00);

    /* the carrier's sensor on mcu_i2c0 is another one */
    bus = MCU_I2C0_BASE;
    g_assert_cmphex(rd16(qts, R_DIEID), ==, 0x7500);
    g_assert_cmphex(rd16(qts, R_TEMP), ==, 0x1900);
    set_temp(qts, CARRIER_PATH, -10000);
    wr16(qts, R_HLIM, 0x3000);
    qtest_clock_step(qts, P27);
    g_assert_cmphex(rd16(qts, R_TEMP), ==, 0xf600);
    bus = WKUP_I2C0_BASE;
    g_assert_cmphex(rd16(qts, R_TEMP), ==, 0x1e00);
    g_assert_cmphex(rd16(qts, R_HLIM), ==, 0x5000);

    /* a machine reset: power-up values; the temperature is the board's */
    wr16(qts, R_CFGR, 0x6812);
    qtest_system_reset(qts);
    i2c_reset(qts);
    g_assert_cmphex(rd_cur(qts), ==, 0x0000);
    g_assert_cmphex(rd16(qts, R_CFGR), ==, 0x00ff);
    qtest_clock_step(qts, CONV_NS);
    g_assert_cmphex(rd16(qts, R_TEMP), ==, 0x1e00);
    bus = MCU_I2C0_BASE;
    i2c_reset(qts);
    g_assert_cmphex(rd16(qts, R_HLIM), ==, 0x5000);
    g_assert_cmphex(rd16(qts, R_TEMP), ==, 0xf600);
    bus = WKUP_I2C0_BASE;
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/tmp1075/reset", test_reset);
    qtest_add_func("/tmp1075/access", test_access);
    qtest_add_func("/tmp1075/conversion", test_conversion);
    qtest_add_func("/tmp1075/shutdown-oneshot", test_shutdown_oneshot);
    qtest_add_func("/tmp1075/alert-comparator", test_alert_comparator);
    qtest_add_func("/tmp1075/alert-interrupt", test_alert_interrupt);
    qtest_add_func("/tmp1075/resets-carrier", test_resets_carrier);

    return g_test_run();
}
