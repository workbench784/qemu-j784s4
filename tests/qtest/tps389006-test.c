/*
 * QTest for the TI TPS389006-Q1 voltage supervisor (-device tps389006 on
 * j784s4-evm's wkup_i2c0, address 0x30), reached through the OMAP I2C
 * (V2) registers: reset values, thresholds and a monitored voltage
 * crossing them (latched UV/OV faults, NIRQ), write-1-to-clear only once
 * the cause is gone, IDLE and auto-mask, register protection, BIST and
 * FAILSAFE, FORCE_NIRQ, 4x scaling, PEC (TI SNVSBM4D).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define B                    0x42120000ULL    /* wkup_i2c0 */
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

#define ADDR            0x30
#define PATH            "/machine/peripheral/svs"

/* bank 0 */
#define INT_SRC         0x10
#define INT_MONITOR     0x11
#define INT_UVHF        0x12
#define INT_UVLF        0x14
#define INT_OVHF        0x16
#define INT_OVLF        0x18
#define INT_CONTROL     0x22
#define INT_TEST        0x23
#define VMON_STAT       0x30
#define TEST_INFO       0x31
#define OFF_STAT        0x32
#define MON_LVL(n)      (0x40 + (n) - 1)
#define BANK_SEL        0xf0
#define PROT1           0xf1
#define PROT2           0xf2
#define PROT_MON        0xf3
#define I2CADDR         0xf9
#define DEV_CFG         0xfa
/* bank 1 */
#define VMON_CTL        0x10
#define VMON_MISC       0x11
#define TEST_CFG        0x12
#define IEN_UVHF        0x13
#define IEN_UVLF        0x14
#define IEN_OVHF        0x15
#define IEN_OVLF        0x16
#define IEN_CONTROL     0x1b
#define IEN_TEST        0x1c
#define MON_CH_EN       0x1e
#define VRANGE_MULT     0x1f
#define UV_HF(n)        (0x10 + 0x10 * (n))
#define OV_HF(n)        (0x11 + 0x10 * (n))
#define UV_LF(n)        (0x12 + 0x10 * (n))
#define OV_LF(n)        (0x13 + 0x10 * (n))
#define FLT_HF(n)       (0x14 + 0x10 * (n))
#define FC_LF(n)        (0x15 + 0x10 * (n))
#define TI_CONTROL      0x9f
#define AMSK_ON         0xa1
#define SEQ_TOUT_LSB    0xa6
#define SEQ_UP_THLD     0xa8

static void i2c_reset(QTestState *qts)
{
    qtest_writew(qts, B + I2C_V2_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, B + I2C_V2_SYSS);
}

static QTestState *start(const char *extra)
{
    QTestState *qts = qtest_initf("-global ti-k3-i2c.bus-timing=off "
                                  "-machine j784s4-evm "
                                  "-device tps389006,id=svs,bus=i2c-bus.9,"
                                  "address=0x30%s", extra);

    i2c_reset(qts);
    return qts;
}

/* Returns true if every byte was acknowledged. */
static bool tx(QTestState *qts, const uint8_t *b, int n, bool stop)
{
    bool ack;

    qtest_writew(qts, B + I2C_V2_SA, ADDR);
    qtest_writew(qts, B + I2C_V2_CNT, n);
    qtest_writew(qts, B + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_TRX | I2C_CON_STT |
                 (stop ? I2C_CON_STP : 0));
    for (int i = 0; i < n; i++) {
        qtest_writew(qts, B + I2C_V2_DATA, b[i]);
    }
    ack = !(qtest_readw(qts, B + I2C_V2_IRQSTATUS_RAW) & I2C_STAT_NACK);
    if (!ack) {
        i2c_reset(qts);
    }
    return ack;
}

static void rd(QTestState *qts, uint8_t reg, uint8_t *b, int n)
{
    g_assert_true(tx(qts, &reg, 1, false));
    qtest_writew(qts, B + I2C_V2_CNT, n);
    qtest_writew(qts, B + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT | I2C_CON_STP);
    for (int i = 0; i < n; i++) {
        b[i] = qtest_readw(qts, B + I2C_V2_DATA) & 0xff;
    }
}

static uint8_t rd1(QTestState *qts, uint8_t reg)
{
    uint8_t v;

    rd(qts, reg, &v, 1);
    return v;
}

static bool wr1(QTestState *qts, uint8_t reg, uint8_t v)
{
    uint8_t b[2] = { reg, v };

    return tx(qts, b, 2, true);
}

static void bank(QTestState *qts, int n)
{
    g_assert_true(wr1(qts, BANK_SEL, n));
}

/* bank-1 register write / read, back in bank 0 afterwards */
static bool w1(QTestState *qts, uint8_t reg, uint8_t v)
{
    bool ok;

    bank(qts, 1);
    ok = wr1(qts, reg, v);
    bank(qts, 0);
    return ok;
}

static uint8_t r1(QTestState *qts, uint8_t reg)
{
    uint8_t v;

    bank(qts, 1);
    v = rd1(qts, reg);
    bank(qts, 0);
    return v;
}

/* MONn's voltage, no time passing (the HF debounce not yet run) */
static void set_uv_now(QTestState *qts, int ch, uint32_t uv)
{
    g_autofree char *prop = g_strdup_printf("mon%d-microvolt", ch);
    QDict *r = qtest_qmp(qts, "{'execute':'qom-set','arguments':{"
                         "'path':%s,'property':%s,'value':%u}}",
                         PATH, prop, uv);

    g_assert_false(qdict_haskey(r, "error"));
    qobject_unref(r);
}

/* MONn's voltage, then 1 us: past the reset debounce of 0.1 us */
static void set_uv(QTestState *qts, int ch, uint32_t uv)
{
    set_uv_now(qts, ch, uv);
    qtest_clock_step(qts, 1000);
}

static bool nirq(QTestState *qts)
{
    return qtest_qom_get_bool(qts, PATH, "nirq");
}

/* SNVSBM4D 7.5: the reset values of Tables 7-9 and 7-92 */
static void test_reset_values(void)
{
    QTestState *qts = start("");

    g_assert_true(nirq(qts));
    g_assert_cmphex(rd1(qts, BANK_SEL), ==, 0x00);
    g_assert_cmphex(rd1(qts, INT_SRC), ==, 0x00);
    g_assert_cmphex(rd1(qts, INT_MONITOR), ==, 0x00);
    g_assert_cmphex(rd1(qts, INT_UVHF), ==, 0x00);
    g_assert_cmphex(rd1(qts, INT_TEST), ==, 0x00);
    /* BIST at POR done, VDD, NIRQ, SLEEP, ACT, SYNC high */
    g_assert_cmphex(rd1(qts, VMON_STAT), ==, 0x7e);
    g_assert_cmphex(rd1(qts, TEST_INFO), ==, 0x00);
    g_assert_cmphex(rd1(qts, OFF_STAT), ==, 0x00);
    g_assert_cmphex(rd1(qts, PROT1), ==, 0x00);
    g_assert_cmphex(rd1(qts, PROT2), ==, 0x00);
    g_assert_cmphex(rd1(qts, PROT_MON), ==, 0x3f);
    g_assert_cmphex(rd1(qts, I2CADDR), ==, ADDR);
    g_assert_cmphex(rd1(qts, DEV_CFG), ==, 0x00);
    /* 0.8 V at 1x: (0.8 - 0.2) / 5 mV = 120; 3.3 V saturates */
    g_assert_cmphex(rd1(qts, MON_LVL(1)), ==, 120);
    g_assert_cmphex(rd1(qts, MON_LVL(6)), ==, 255);

    bank(qts, 1);
    g_assert_cmphex(rd1(qts, BANK_SEL), ==, 0x01);
    g_assert_cmphex(rd1(qts, VMON_CTL), ==, 0x00);
    g_assert_cmphex(rd1(qts, VMON_MISC), ==, 0x0c);
    g_assert_cmphex(rd1(qts, TEST_CFG), ==, 0x03);
    g_assert_cmphex(rd1(qts, IEN_UVHF), ==, 0x00);
    g_assert_cmphex(rd1(qts, MON_CH_EN), ==, 0x00);
    g_assert_cmphex(rd1(qts, VRANGE_MULT), ==, 0x00);
    for (int n = 1; n <= 6; n++) {
        g_assert_cmphex(rd1(qts, UV_HF(n)), ==, 0x00);
        g_assert_cmphex(rd1(qts, OV_HF(n)), ==, 0xff);
        g_assert_cmphex(rd1(qts, UV_LF(n)), ==, 0x00);
        g_assert_cmphex(rd1(qts, OV_LF(n)), ==, 0xff);
        g_assert_cmphex(rd1(qts, FLT_HF(n)), ==, 0x00);
        g_assert_cmphex(rd1(qts, FC_LF(n)), ==, 0x14);
    }
    g_assert_cmphex(rd1(qts, TI_CONTROL), ==, 0x02);
    g_assert_cmphex(rd1(qts, AMSK_ON), ==, 0xff);
    g_assert_cmphex(rd1(qts, SEQ_UP_THLD), ==, 0x1f);
    /* a reserved address NACKs */
    g_assert_false(wr1(qts, 0x26, 0x00));

    /* a system reset brings back the reset values */
    g_assert_true(wr1(qts, UV_HF(1), 0x55));
    qtest_system_reset(qts);
    i2c_reset(qts);
    g_assert_cmphex(rd1(qts, BANK_SEL), ==, 0x00);
    g_assert_cmphex(r1(qts, UV_HF(1)), ==, 0x00);
    qtest_quit(qts);
}

/*
 * MON1 window 0.75-0.85 V (code 0x6E / 0x82): below UV sets UVHF and
 * UVLF and pulls NIRQ low (7.3.6); the flags stay after recovery and a
 * W1C clears them only once the voltage is back (Tables 7-13/7-14).
 */
static void test_uv_ov_nirq(void)
{
    QTestState *qts = start("");

    qtest_irq_intercept_out_named(qts, PATH, "nirq");
    qtest_system_reset(qts);
    i2c_reset(qts);
    g_assert_true(qtest_get_irq(qts, 0));

    g_assert_true(w1(qts, UV_HF(1), 0x6e));
    g_assert_true(w1(qts, OV_HF(1), 0x82));
    g_assert_true(w1(qts, UV_LF(1), 0x6e));
    g_assert_true(w1(qts, OV_LF(1), 0x82));
    g_assert_cmphex(r1(qts, UV_HF(1)), ==, 0x6e);
    g_assert_true(w1(qts, IEN_UVHF, 0x01));
    g_assert_true(w1(qts, IEN_UVLF, 0x01));
    g_assert_true(w1(qts, MON_CH_EN, 0x01));
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rd1(qts, INT_SRC), ==, 0x00);

    set_uv(qts, 1, 700000);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_false(nirq(qts));
    g_assert_cmphex(rd1(qts, INT_UVHF), ==, 0x01);
    g_assert_cmphex(rd1(qts, INT_UVLF), ==, 0x01);
    g_assert_cmphex(rd1(qts, INT_MONITOR), ==, 0x03);
    g_assert_cmphex(rd1(qts, INT_SRC), ==, 0x01);
    g_assert_cmphex(rd1(qts, MON_LVL(1)), ==, 100);
    g_assert_cmphex(rd1(qts, VMON_STAT) & 0x10, ==, 0x00);   /* ST_NIRQ */

    /* W1C while the fault is still there: no effect */
    g_assert_true(wr1(qts, INT_UVHF, 0x01));
    g_assert_cmphex(rd1(qts, INT_UVHF), ==, 0x01);

    /* recovered: still latched, NIRQ still low */
    set_uv(qts, 1, 800000);
    g_assert_cmphex(rd1(qts, INT_UVHF), ==, 0x01);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_true(wr1(qts, INT_UVHF, 0x01));
    g_assert_cmphex(rd1(qts, INT_UVHF), ==, 0x00);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_true(wr1(qts, INT_UVLF, 0x01));
    g_assert_cmphex(rd1(qts, INT_SRC), ==, 0x00);
    g_assert_true(qtest_get_irq(qts, 0));

    /* above OV with only IEN_OVLF off: nothing; enabling latches */
    set_uv(qts, 1, 900000);
    g_assert_cmphex(rd1(qts, INT_OVHF), ==, 0x00);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_true(w1(qts, IEN_OVHF, 0x01));
    g_assert_cmphex(rd1(qts, INT_OVHF), ==, 0x01);
    g_assert_cmphex(rd1(qts, INT_OVLF), ==, 0x00);
    g_assert_false(qtest_get_irq(qts, 0));
    /* un-mapping does not release NIRQ (7.3.6) */
    g_assert_true(w1(qts, IEN_OVHF, 0x00));
    g_assert_false(qtest_get_irq(qts, 0));
    set_uv(qts, 1, 800000);
    g_assert_true(wr1(qts, INT_OVHF, 0xff));
    g_assert_true(qtest_get_irq(qts, 0));

    /* a disabled channel never faults */
    g_assert_true(w1(qts, IEN_UVHF, 0x02));
    set_uv(qts, 2, 100000);
    g_assert_cmphex(rd1(qts, INT_UVHF), ==, 0x00);
    g_assert_cmphex(rd1(qts, OFF_STAT), ==, 0x02);  /* below 200 mV */
    qtest_quit(qts);
}

/* 4x scaling: MON6 3.3 V reads (3.3 / 4 - 0.2) / 5 mV = 125 (7.3.7) */
static void test_scaling(void)
{
    QTestState *qts = start("");

    g_assert_true(w1(qts, VRANGE_MULT, 0x20));
    g_assert_cmphex(rd1(qts, MON_LVL(6)), ==, 125);
    /* OV_HF 0x96 at 4x: (0.2 + 0.75) * 4 = 3.8 V; 3.9 V trips */
    g_assert_true(w1(qts, OV_HF(6), 0x96));
    g_assert_true(w1(qts, IEN_OVHF, 0x20));
    g_assert_true(w1(qts, MON_CH_EN, 0x20));
    g_assert_cmphex(rd1(qts, INT_OVHF), ==, 0x00);
    set_uv(qts, 6, 3900000);
    g_assert_cmphex(rd1(qts, INT_OVHF), ==, 0x20);
    g_assert_false(nirq(qts));
    qtest_quit(qts);
}

/*
 * FLT_HF (Table 7-114): a comparator output reaches INT_UVHF/INT_OVHF
 * only after it has been stable for UV_DEB/OV_DEB (0.1 us << code,
 * 102.4 us from 1010b); VHYS_HF (6.5, 5 mV below 1.475 V) holds a UV
 * fault until the voltage is 5 mV above the threshold; VHYS_LF is two
 * ADC codes.
 */
static void test_debounce_hysteresis(void)
{
    QTestState *qts = start("");

    /* MON1: UV_HF 0x6e = 0.75 V, OV_HF 0x82 = 0.85 V */
    g_assert_true(w1(qts, UV_HF(1), 0x6e));
    g_assert_true(w1(qts, OV_HF(1), 0x82));
    g_assert_true(w1(qts, UV_LF(1), 0x00));
    g_assert_true(w1(qts, OV_LF(1), 0xff));
    g_assert_true(w1(qts, FLT_HF(1), 0x75));    /* OV 12.8 us, UV 3.2 us */
    g_assert_cmphex(r1(qts, FLT_HF(1)), ==, 0x75);
    g_assert_true(w1(qts, IEN_UVHF, 0x01));
    g_assert_true(w1(qts, IEN_OVHF, 0x01));
    g_assert_true(w1(qts, MON_CH_EN, 0x01));
    set_uv(qts, 1, 800000);
    g_assert_cmphex(rd1(qts, INT_UVHF), ==, 0x00);

    /* a 3.1 us dip is filtered */
    set_uv_now(qts, 1, 700000);
    qtest_clock_step(qts, 3100);
    g_assert_cmphex(rd1(qts, INT_UVHF), ==, 0x00);
    g_assert_cmphex(rd1(qts, INT_MONITOR), ==, 0x00);
    g_assert_true(nirq(qts));
    set_uv_now(qts, 1, 800000);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(rd1(qts, INT_UVHF), ==, 0x00);

    /* a dip held for 3.2 us latches */
    set_uv_now(qts, 1, 700000);
    qtest_clock_step(qts, 3199);
    g_assert_cmphex(rd1(qts, INT_UVHF), ==, 0x00);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(rd1(qts, INT_UVHF), ==, 0x01);
    g_assert_false(nirq(qts));

    /* hysteresis: 0.754 V is above UV_HF but inside VHYS_HF */
    set_uv(qts, 1, 754000);
    g_assert_true(wr1(qts, INT_UVHF, 0x01));
    g_assert_cmphex(rd1(qts, INT_UVHF), ==, 0x01);
    set_uv(qts, 1, 755000);
    g_assert_true(wr1(qts, INT_UVHF, 0x01));
    g_assert_cmphex(rd1(qts, INT_UVHF), ==, 0x00);
    g_assert_true(nirq(qts));
    /* the comparator released: back below 0.75 V debounces afresh */
    set_uv_now(qts, 1, 749000);
    qtest_clock_step(qts, 3000);
    g_assert_cmphex(rd1(qts, INT_UVHF), ==, 0x00);
    qtest_clock_step(qts, 200);
    g_assert_cmphex(rd1(qts, INT_UVHF), ==, 0x01);
    set_uv(qts, 1, 800000);
    g_assert_true(wr1(qts, INT_UVHF, 0x01));

    /* OV: 12.8 us, and 0.846 V still inside the hysteresis */
    set_uv_now(qts, 1, 900000);
    qtest_clock_step(qts, 12799);
    g_assert_cmphex(rd1(qts, INT_OVHF), ==, 0x00);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(rd1(qts, INT_OVHF), ==, 0x01);
    set_uv(qts, 1, 846000);
    g_assert_true(wr1(qts, INT_OVHF, 0x01));
    g_assert_cmphex(rd1(qts, INT_OVHF), ==, 0x01);
    set_uv(qts, 1, 845000);
    g_assert_true(wr1(qts, INT_OVHF, 0x01));
    g_assert_cmphex(rd1(qts, INT_OVHF), ==, 0x00);

    /* codes 1010b-1111b all mean 102.4 us */
    g_assert_true(w1(qts, FLT_HF(1), 0xf0));
    set_uv_now(qts, 1, 900000);
    qtest_clock_step(qts, 102399);
    g_assert_cmphex(rd1(qts, INT_OVHF), ==, 0x00);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(rd1(qts, INT_OVHF), ==, 0x01);
    set_uv(qts, 1, 800000);
    g_assert_true(wr1(qts, INT_OVHF, 0x01));

    /* LF: UV_LF code 110 (0.75 V); held until two codes above */
    g_assert_true(w1(qts, UV_LF(1), 110));
    g_assert_true(w1(qts, IEN_UVHF, 0x00));
    g_assert_true(w1(qts, IEN_UVLF, 0x01));
    set_uv(qts, 1, 740000);                     /* code 108 */
    g_assert_cmphex(rd1(qts, INT_UVLF), ==, 0x01);
    set_uv(qts, 1, 755000);                     /* code 111 */
    g_assert_true(wr1(qts, INT_UVLF, 0x01));
    g_assert_cmphex(rd1(qts, INT_UVLF), ==, 0x01);
    set_uv(qts, 1, 760000);                     /* code 112 */
    g_assert_true(wr1(qts, INT_UVLF, 0x01));
    g_assert_cmphex(rd1(qts, INT_UVLF), ==, 0x00);
    qtest_quit(qts);
}

/*
 * Table 7-8: with ACT low (IDLE) only OVLF is monitored; ACT 0->1 puts
 * the AMSK_ON channels under auto-mask until they pass UVLF or
 * SEQ_TOUT (code + 1 ms) expires (7.3.2).
 */
static void test_idle_automask(void)
{
    QTestState *qts = start("");

    g_assert_true(w1(qts, UV_HF(1), 0x6e));
    g_assert_true(w1(qts, UV_LF(1), 0x6e));
    g_assert_true(w1(qts, OV_LF(1), 0x82));
    g_assert_true(w1(qts, IEN_UVHF, 0x01));
    g_assert_true(w1(qts, IEN_OVLF, 0x01));
    g_assert_true(w1(qts, SEQ_TOUT_LSB, 0x04));    /* 5 ms */
    g_assert_true(w1(qts, MON_CH_EN, 0x01));

    qtest_set_irq_in(qts, PATH, "act", 0, 0);
    g_assert_cmphex(rd1(qts, VMON_STAT) & 0x04, ==, 0x00);
    set_uv(qts, 1, 700000);
    g_assert_cmphex(rd1(qts, INT_UVHF), ==, 0x00);
    g_assert_true(nirq(qts));
    set_uv(qts, 1, 900000);
    g_assert_cmphex(rd1(qts, INT_OVLF), ==, 0x01);
    set_uv(qts, 1, 0);
    g_assert_true(wr1(qts, INT_OVLF, 0x01));
    g_assert_true(nirq(qts));

    /* ACT 0->1 with the rail still off: masked for 5 ms */
    qtest_set_irq_in(qts, PATH, "act", 0, 1);
    g_assert_cmphex(rd1(qts, INT_UVHF), ==, 0x00);
    qtest_clock_step(qts, 4 * 1000 * 1000);
    g_assert_cmphex(rd1(qts, INT_UVHF), ==, 0x00);
    qtest_clock_step(qts, 2 * 1000 * 1000);
    g_assert_cmphex(rd1(qts, INT_UVHF), ==, 0x01);
    g_assert_false(nirq(qts));
    set_uv(qts, 1, 800000);
    g_assert_true(wr1(qts, INT_UVHF, 0x01));

    /* again, the rail coming up ends the mask before the timeout */
    qtest_set_irq_in(qts, PATH, "act", 0, 0);
    set_uv(qts, 1, 0);
    qtest_set_irq_in(qts, PATH, "act", 0, 1);
    set_uv(qts, 1, 800000);
    set_uv(qts, 1, 700000);
    g_assert_cmphex(rd1(qts, INT_UVHF), ==, 0x01);
    qtest_quit(qts);
}

/* 7.3.10: a group is write-protected when set in PROT1 and PROT2 */
static void test_protection(void)
{
    QTestState *qts = start("");

    g_assert_true(wr1(qts, PROT1, 0x0a));       /* CFG, MON */
    g_assert_true(w1(qts, MON_CH_EN, 0x03));    /* only PROT1: writeable */
    g_assert_true(wr1(qts, PROT_MON, 0x01));    /* protect MON1 only */
    g_assert_true(wr1(qts, PROT2, 0x0a));
    g_assert_false(w1(qts, MON_CH_EN, 0x00));   /* NACK, not written */
    g_assert_cmphex(r1(qts, MON_CH_EN), ==, 0x03);
    g_assert_false(w1(qts, UV_HF(1), 0x10));
    g_assert_cmphex(r1(qts, UV_HF(1)), ==, 0x00);
    g_assert_true(w1(qts, UV_HF(2), 0x10));     /* MON2 not selected */
    g_assert_cmphex(r1(qts, UV_HF(2)), ==, 0x10);
    g_assert_true(w1(qts, IEN_UVHF, 0x01));     /* IEN group open */
    g_assert_false(wr1(qts, PROT_MON, 0x3f));
    /* bits can't be cleared by a write */
    g_assert_true(wr1(qts, PROT1, 0x00));
    g_assert_cmphex(rd1(qts, PROT1), ==, 0x0a);
    /* VMON_CTL.RESET_PROT: full device reset */
    g_assert_true(w1(qts, VMON_CTL, 0x08));
    g_assert_cmphex(rd1(qts, PROT1), ==, 0x00);
    g_assert_cmphex(rd1(qts, PROT2), ==, 0x00);
    g_assert_cmphex(r1(qts, MON_CH_EN), ==, 0x00);
    g_assert_cmphex(r1(qts, VMON_CTL), ==, 0x00);
    qtest_quit(qts);
}

/* 7.4.1: BIST complete interrupt; FAILSAFE on a failing BIST; FORCE_NIRQ */
static void test_bist_force(void)
{
    QTestState *qts = start("");

    g_assert_true(w1(qts, IEN_TEST, 0x02));
    g_assert_true(w1(qts, TI_CONTROL, 0x82));
    g_assert_cmphex(r1(qts, TI_CONTROL), ==, 0x02);
    g_assert_cmphex(rd1(qts, INT_TEST), ==, 0x02);
    g_assert_cmphex(rd1(qts, INT_SRC), ==, 0x04);
    g_assert_false(nirq(qts));
    g_assert_true(wr1(qts, INT_TEST, 0x02));
    g_assert_true(nirq(qts));

    g_assert_true(w1(qts, VMON_CTL, 0x01));
    g_assert_false(nirq(qts));
    g_assert_cmphex(rd1(qts, INT_SRC), ==, 0x00);
    g_assert_true(w1(qts, VMON_CTL, 0x00));
    g_assert_true(nirq(qts));
    qtest_quit(qts);

    qts = start(",bist-fail=on");
    g_assert_false(nirq(qts));
    g_assert_cmphex(rd1(qts, VMON_STAT) & 0xc0, ==, 0xc0);  /* FAILSAFE */
    g_assert_cmphex(rd1(qts, TEST_INFO), ==, 0x02);
    qtest_quit(qts);
}

static void set_temp(QTestState *qts, int degc)
{
    QDict *r = qtest_qmp(qts, "{'execute':'qom-set','arguments':{"
                         "'path':%s,'property':'temperature','value':%d}}",
                         PATH, degc);

    g_assert_false(qdict_haskey(r, "error"));
    qobject_unref(r);
}

/*
 * SNVSBM4D 6.5 (TSD 155 degC, hysteresis 20), Table 7-21 F_TSD (W1C only
 * once the fault has gone), Table 7-105 IEN_CONTROL.TSD.
 */
static void test_tsd(void)
{
    QTestState *qts = start("");

    g_assert_cmphex(rd1(qts, INT_CONTROL), ==, 0x00);
    g_assert_true(nirq(qts));

    /* hot with the interrupt disabled: F_TSD reads 0 */
    set_temp(qts, 160);
    g_assert_cmphex(rd1(qts, INT_CONTROL), ==, 0x00);
    g_assert_true(nirq(qts));

    /* enabling it while the fault is present latches F_TSD, NIRQ low */
    g_assert_true(w1(qts, IEN_CONTROL, 0x04));
    g_assert_cmphex(r1(qts, IEN_CONTROL), ==, 0x04);
    g_assert_cmphex(rd1(qts, INT_CONTROL), ==, 0x04);
    g_assert_cmphex(rd1(qts, INT_SRC) & 0x02, ==, 0x02);
    g_assert_false(nirq(qts));

    /* write-1-to-clear refused while hot, also inside the hysteresis */
    g_assert_true(wr1(qts, INT_CONTROL, 0x04));
    g_assert_cmphex(rd1(qts, INT_CONTROL), ==, 0x04);
    set_temp(qts, 140);
    g_assert_true(wr1(qts, INT_CONTROL, 0x04));
    g_assert_cmphex(rd1(qts, INT_CONTROL), ==, 0x04);
    g_assert_false(nirq(qts));

    /* below 135 degC the fault has gone: the flag stays until cleared */
    set_temp(qts, 134);
    g_assert_cmphex(rd1(qts, INT_CONTROL), ==, 0x04);
    g_assert_true(wr1(qts, INT_CONTROL, 0x04));
    g_assert_cmphex(rd1(qts, INT_CONTROL), ==, 0x00);
    g_assert_true(nirq(qts));

    /* the rising threshold: 155 is not over it, 156 is */
    set_temp(qts, 155);
    g_assert_cmphex(rd1(qts, INT_CONTROL), ==, 0x00);
    set_temp(qts, 156);
    g_assert_cmphex(rd1(qts, INT_CONTROL), ==, 0x04);
    g_assert_false(nirq(qts));
    qtest_quit(qts);
}

static uint8_t crc8(const uint8_t *b, int n)
{
    uint8_t crc = 0;

    for (int i = 0; i < n; i++) {
        crc ^= b[i];
        for (int j = 0; j < 8; j++) {
            crc = crc & 0x80 ? (crc << 1) ^ 0x07 : crc << 1;
        }
    }
    return crc;
}

/* 7.3.3, Tables 7-3/7-4 */
static void test_pec(void)
{
    QTestState *qts = start("");
    uint8_t r[2], p[4];

    g_assert_true(w1(qts, IEN_CONTROL, 0x01));
    bank(qts, 1);
    g_assert_true(wr1(qts, VMON_MISC, 0x0d));           /* EN_PEC */
    g_assert_true(wr1(qts, BANK_SEL, 0x00));            /* missing PEC: OK */
    g_assert_cmphex(rd1(qts, BANK_SEL), ==, 0x00);

    rd(qts, VMON_STAT, r, 2);
    p[0] = ADDR << 1;
    p[1] = VMON_STAT;
    p[2] = (ADDR << 1) | 1;
    p[3] = r[0];
    g_assert_cmphex(r[0], ==, 0x7e);
    g_assert_cmphex(r[1], ==, crc8(p, 4));

    /* good PEC: written; bad PEC: NACK, not written */
    {
        uint8_t w[3] = { BANK_SEL, 0x01, 0 };

        w[2] = crc8((uint8_t[]){ ADDR << 1, BANK_SEL, 0x01 }, 3);
        g_assert_true(tx(qts, w, 3, true));
        g_assert_cmphex(rd1(qts, BANK_SEL), ==, 0x01);
        w[0] = IEN_UVHF;
        w[2] = 0x00;
        g_assert_false(tx(qts, w, 3, true));
        g_assert_cmphex(rd1(qts, IEN_UVHF), ==, 0x00);
    }
    /* REQ_PEC: a write without PEC is dropped and flags F_PEC */
    g_assert_true(wr1(qts, VMON_MISC, 0x0f));   /* still no PEC: accepted */
    g_assert_cmphex(rd1(qts, VMON_MISC), ==, 0x0f);
    g_assert_true(nirq(qts));
    g_assert_true(wr1(qts, IEN_UVHF, 0x01));
    g_assert_cmphex(rd1(qts, IEN_UVHF), ==, 0x00);
    g_assert_false(nirq(qts));
    qtest_quit(qts);
}

/*
 * 7.4.3.3/7.4.3.4 sequence logging: tags, timestamps, the expected-order
 * check, the ready/overwrite flags and their ACKs, REC_START.
 */
#define SEQ_REC_STAT 0x34
#define SEQ_OW_STAT  0x35
#define SEQ_ORD_STAT 0x36
#define SEQ_ON_LOG1  0x50
#define SEQ_OFF_LOG1 0x60
#define SEQ_TIME1    0x90
#define INT_SEQ_ON   0x1a
#define IEN_SEQ_ON   0x17
#define SEQ_REC_CTL  0xa0
#define SEQ_ON_EXP1  0xb0

static void test_sequence_logging(void)
{
    QTestState *qts = start("");
    uint8_t misc;

    for (int r = 0x13; r <= 0x16; r++) {
        g_assert_true(w1(qts, r, 0x00));            /* IEN_UVHF..OVLF */
    }
    g_assert_true(w1(qts, 0x1f, 0x00));             /* VRANGE_MULT: 1x */
    g_assert_true(w1(qts, MON_CH_EN, 0x03));
    g_assert_true(w1(qts, UV_LF(1), 0x6e));         /* 0.75 V */
    g_assert_true(w1(qts, UV_LF(2), 0x6e));
    g_assert_true(w1(qts, SEQ_TOUT_LSB, 0x04));     /* 5 ms */
    g_assert_true(w1(qts, IEN_SEQ_ON, 0x03));
    g_assert_true(w1(qts, SEQ_ON_EXP1, 1));
    g_assert_true(w1(qts, SEQ_ON_EXP1 + 1, 2));

    /* ACT 1->0: Power OFF, both rails below 200 mV within one SYNC pulse */
    qtest_set_irq_in(qts, PATH, "act", 0, 0);
    g_assert_cmphex(rd1(qts, SEQ_REC_STAT) & 0xe0, ==, 0xa0);
    set_uv(qts, 1, 0);
    set_uv(qts, 2, 0);
    qtest_clock_step(qts, 6 * 1000 * 1000);
    g_assert_cmphex(rd1(qts, SEQ_REC_STAT), ==, 0x34);  /* SEQ 01b, OFF/TS_RDY */
    g_assert_cmphex(rd1(qts, SEQ_OFF_LOG1), ==, 1);
    g_assert_cmphex(rd1(qts, SEQ_OFF_LOG1 + 1), ==, 1);
    for (int a = SEQ_TIME1; a < SEQ_TIME1 + 4; a++) {
        rd1(qts, a);
    }
    /* EN_SEQ_OW/EN_TS_OW = 1: read out, so no longer ready */
    g_assert_cmphex(rd1(qts, SEQ_REC_STAT), ==, 0x20);

    /* ACT 0->1: MON1 up at 100 us, MON2 at 301 us */
    qtest_set_irq_in(qts, PATH, "act", 0, 1);
    g_assert_cmphex(rd1(qts, SEQ_REC_STAT), ==, 0x80);
    g_assert_cmphex(rd1(qts, SEQ_ORD_STAT), ==, 0);
    qtest_clock_step(qts, 100 * 1000);
    set_uv(qts, 1, 800000);
    qtest_clock_step(qts, 200 * 1000);
    set_uv(qts, 2, 800000);
    g_assert_cmphex(rd1(qts, SEQ_ORD_STAT), ==, 2);
    g_assert_cmphex(rd1(qts, SEQ_ON_LOG1), ==, 1);
    g_assert_cmphex(rd1(qts, SEQ_ON_LOG1 + 1), ==, 2);
    g_assert_cmphex(rd1(qts, SEQ_TIME1), ==, 0);
    g_assert_cmphex(rd1(qts, SEQ_TIME1 + 1), ==, 2);    /* 100 us / 50 */
    g_assert_cmphex(rd1(qts, SEQ_TIME1 + 3), ==, 6);    /* 301 us / 50 */
    g_assert_cmphex(rd1(qts, INT_SEQ_ON), ==, 0x00);
    g_assert_true(nirq(qts));
    qtest_clock_step(qts, 6 * 1000 * 1000);
    g_assert_cmphex(rd1(qts, SEQ_REC_STAT), ==, 0x18);  /* ON_RDY, TS_RDY */
    g_assert_cmphex(rd1(qts, SEQ_OW_STAT), ==, 0x00);

    /* again, MON2 20 us after MON1: one SYNC pulse, MON2 tagged 1 not 2 */
    qtest_set_irq_in(qts, PATH, "act", 0, 0);
    set_uv(qts, 1, 0);
    set_uv(qts, 2, 0);
    qtest_clock_step(qts, 6 * 1000 * 1000);
    qtest_set_irq_in(qts, PATH, "act", 0, 1);
    qtest_clock_step(qts, 100 * 1000);
    set_uv(qts, 1, 800000);
    qtest_clock_step(qts, 19 * 1000);
    set_uv(qts, 2, 800000);
    g_assert_cmphex(rd1(qts, SEQ_ON_LOG1 + 1), ==, 1);
    g_assert_cmphex(rd1(qts, INT_SEQ_ON), ==, 0x02);
    g_assert_false(nirq(qts));
    g_assert_true(wr1(qts, INT_SEQ_ON, 0x02));
    g_assert_cmphex(rd1(qts, INT_SEQ_ON), ==, 0x00);
    qtest_clock_step(qts, 6 * 1000 * 1000);

    /* EN_SEQ_OW = 0: OFF data unread, so a new OFF writes nothing */
    misc = r1(qts, VMON_MISC);
    g_assert_true(w1(qts, VMON_MISC, misc & ~0x04));
    qtest_set_irq_in(qts, PATH, "act", 0, 0);
    g_assert_cmphex(rd1(qts, SEQ_REC_STAT) & 0xe4, ==, 0xa4);
    g_assert_cmphex(rd1(qts, SEQ_OW_STAT) & 0x0f, ==, 0x0c);
    /* SEQ_ON_ACK | SEQ_OFF_ACK: ready and overwrite flags cleared */
    g_assert_true(w1(qts, SEQ_REC_CTL, 0x0c));
    g_assert_cmphex(rd1(qts, SEQ_REC_STAT) & 0x0c, ==, 0x00);
    g_assert_cmphex(rd1(qts, SEQ_OW_STAT) & 0x0f, ==, 0x00);
    g_assert_cmphex(r1(qts, SEQ_REC_CTL), ==, 0x00);

    /* REC_START with SEQ = 10b: a Sleep Exit recording */
    g_assert_true(w1(qts, SEQ_REC_CTL, 0xc0));
    g_assert_cmphex(rd1(qts, SEQ_REC_STAT) & 0xe0, ==, 0xc0);
    g_assert_cmphex(r1(qts, SEQ_REC_CTL), ==, 0x40);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/tps389006/reset-values", test_reset_values);
    qtest_add_func("/tps389006/uv-ov-nirq", test_uv_ov_nirq);
    qtest_add_func("/tps389006/scaling", test_scaling);
    qtest_add_func("/tps389006/debounce-hysteresis",
                   test_debounce_hysteresis);
    qtest_add_func("/tps389006/idle-automask", test_idle_automask);
    qtest_add_func("/tps389006/protection", test_protection);
    qtest_add_func("/tps389006/bist-force", test_bist_force);
    qtest_add_func("/tps389006/pec", test_pec);
    qtest_add_func("/tps389006/tsd", test_tsd);
    qtest_add_func("/tps389006/sequence-logging", test_sequence_logging);
    return g_test_run();
}
