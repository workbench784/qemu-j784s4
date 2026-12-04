/*
 * QTest for the TI TPS62872 / TPS62873 step-down converters (tps6287x),
 * by -device on j784s4-evm's wkup_i2c0 (i2c-bus.9) next to the EVM's own
 * TPS62873s at 0x40/0x43, reached through the SoC's I2C controller: the
 * reset values per variant and VSEL address (SLVSFJ3E/SLVSGC5E Table 7-5,
 * section 8), VSET and VRANGE to the "microvolt" property (Table 7-4,
 * 7.3.6.1), EN, SWEN and the soft start to PG (6.5 td(EN)2, td(RAMP),
 * Table 7-7), the STATUS flags from the board-side properties (current
 * limit per part, hiccup, thermal warning/shutdown with hysteresis, power
 * bad) latched until read (section 8.5), CONTROL1 RESET (7.5.4) and the
 * 40 us PG deglitch on a window fault (6.5 td(PG)), and the DVS ramp at the
 * VRAMP slew rate with PG blanking (7.3.6.4, Table 7-6, 7.3.14.1).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/timer.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define I2C_BASE    0x42120000ULL   /* wkup_i2c0 */
#define I2C_SYSC    0x10
#define I2C_STAT    0x24
#define I2C_SYSS    0x90
#define I2C_CNT     0x98
#define I2C_DATA    0x9c
#define I2C_CON     0xa4
#define I2C_SA      0xac

#define R72         0x41            /* tps62872 Y1, VSEL short to GND */
#define R73         0x42            /* tps62873 Z4, VSEL short to VIN */
#define RY2         0x31            /* tps62872 Y2, VSEL short to GND */
#define P72         "/machine/peripheral/r72"
#define P73         "/machine/peripheral/r73"
#define PY2         "/machine/peripheral/ry2"

#define VSET        0
#define CONTROL1    1
#define CONTROL2    2
#define CONTROL3    3
#define STATUS      4

#define TD_EN2      (100 * SCALE_US)
#define TD_RAMP_1MS (1000 * SCALE_US)   /* SSTIME 01b, the default */
#define TD_PG       (40 * SCALE_US)     /* td(PG), PG falling-edge deglitch */
#define T_SETTLE    (3000 * SCALE_US)   /* past any DVS ramp at VRAMP 10b */

static void reg_wr(QTestState *q, uint8_t addr, uint8_t reg, uint8_t v)
{
    qtest_writew(q, I2C_BASE + I2C_SA, addr);
    qtest_writew(q, I2C_BASE + I2C_CNT, 2);
    qtest_writew(q, I2C_BASE + I2C_CON, 0x8603);    /* EN MST TRX STT STP */
    qtest_writew(q, I2C_BASE + I2C_DATA, reg);
    qtest_writew(q, I2C_BASE + I2C_DATA, v);
    g_assert_false(qtest_readw(q, I2C_BASE + I2C_STAT) & 2);    /* NACK */
}

static uint8_t reg_rd(QTestState *q, uint8_t addr, uint8_t reg)
{
    qtest_writew(q, I2C_BASE + I2C_SA, addr);
    qtest_writew(q, I2C_BASE + I2C_CNT, 1);
    qtest_writew(q, I2C_BASE + I2C_CON, 0x8601);    /* EN MST TRX STT */
    qtest_writew(q, I2C_BASE + I2C_DATA, reg);
    g_assert_false(qtest_readw(q, I2C_BASE + I2C_STAT) & 2);
    qtest_writew(q, I2C_BASE + I2C_CNT, 1);
    qtest_writew(q, I2C_BASE + I2C_CON, 0x8403);    /* EN MST STT STP */
    return qtest_readw(q, I2C_BASE + I2C_DATA) & 0xff;
}

static int64_t qom_int(QTestState *q, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(q, "{'execute':'qom-get','arguments':{"
                         "'path':%s,'property':%s}}", path, prop);
    int64_t v = qdict_get_int(r, "return");

    qobject_unref(r);
    return v;
}

static void qom_set_int(QTestState *q, const char *path, const char *prop,
                        int v)
{
    qtest_qmp_assert_success(q, "{'execute':'qom-set','arguments':{"
                             "'path':%s,'property':%s,'value':%d}}",
                             path, prop, v);
}

static bool qom_bool(QTestState *q, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(q, "{'execute':'qom-get','arguments':{"
                         "'path':%s,'property':%s}}", path, prop);
    bool v = qdict_get_bool(r, "return");

    qobject_unref(r);
    return v;
}

static uint32_t uv(QTestState *q, const char *path)
{
    return qom_int(q, path, "microvolt");
}

static QTestState *init(void)
{
    QTestState *q = qtest_init("-global ti-k3-i2c.bus-timing=off "
                               "-machine j784s4-evm "
                               "-device tps62872,id=r72,bus=i2c-bus.9,"
                               "address=0x41 "
                               "-device tps62873,id=r73,bus=i2c-bus.9,"
                               "address=0x42,variant=Z4 "
                               "-device tps62872,id=ry2,bus=i2c-bus.9,"
                               "address=0x31,variant=Y2");

    qtest_writew(q, I2C_BASE + I2C_SYSC, 2);        /* SRST */
    (void)qtest_readw(q, I2C_BASE + I2C_SYSS);
    qtest_irq_intercept_out_named(q, P72, "pg");
    return q;
}

/* Section 8 reset values; VSET by variant and VSEL (Table 7-5) */
static void test_reset(void)
{
    QTestState *q = init();
    static const struct {
        uint8_t addr;
        const char *path;
        uint8_t vset, control2;
        uint32_t uv, rated;
    } d[] = {
        { R72, P72, 0x46, 0x09, 750000, 12000 },
        { R73, P73, 0x5f, 0x09, 875000, 15000 },
        { RY2, PY2, 0x46, 0x0d, 1500000, 12000 },   /* 0.8 V + 70 * 10 mV */
    };

    for (int i = 0; i < ARRAY_SIZE(d); i++) {
        g_assert_cmphex(reg_rd(q, d[i].addr, VSET), ==, d[i].vset);
        g_assert_cmphex(reg_rd(q, d[i].addr, CONTROL1), ==, 0x2a);
        g_assert_cmphex(reg_rd(q, d[i].addr, CONTROL2), ==, d[i].control2);
        g_assert_cmphex(reg_rd(q, d[i].addr, CONTROL3), ==, 0x00);
        g_assert_cmphex(reg_rd(q, d[i].addr, STATUS), ==, 0x02);
        /* PBUV from power-up: gone, cleared by the read */
        g_assert_cmphex(reg_rd(q, d[i].addr, STATUS), ==, 0x00);
        for (int r = 5; r < 8; r++) {
            g_assert_cmphex(reg_rd(q, d[i].addr, r), ==, 0x00);
        }
        g_assert_cmpuint(uv(q, d[i].path), ==, d[i].uv);
        g_assert_cmpuint(qom_int(q, d[i].path, "rated-current-ma"), ==,
                         d[i].rated);
    }
    /* the EVM's own two are untouched */
    g_assert_cmphex(reg_rd(q, 0x40, VSET), ==, 0x50);
    g_assert_cmphex(reg_rd(q, 0x43, VSET), ==, 0x50);
    /* reserved bits read 0; STATUS is read-only */
    reg_wr(q, R72, CONTROL2, 0xf9);
    g_assert_cmphex(reg_rd(q, R72, CONTROL2), ==, 0x09);
    reg_wr(q, R72, CONTROL3, 0xff);
    g_assert_cmphex(reg_rd(q, R72, CONTROL3), ==, 0x03);
    reg_wr(q, R72, STATUS, 0xff);
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x00);
    qtest_quit(q);
}

/* Table 7-4: VSET to the output; a VRANGE change waits for a VSET write */
static void test_vset(void)
{
    QTestState *q = init();

    reg_wr(q, R72, VSET, 0x64);
    qtest_clock_step(q, T_SETTLE);                  /* DVS ramp */
    g_assert_cmphex(reg_rd(q, R72, VSET), ==, 0x64);
    g_assert_cmpuint(uv(q, P72), ==, 900000);       /* 0.4 V + 100 * 5 mV */
    g_assert_cmpuint(uv(q, P73), ==, 875000);
    reg_wr(q, R72, CONTROL2, 0x0d);                 /* VRANGE 11b */
    g_assert_cmpuint(uv(q, P72), ==, 900000);
    reg_wr(q, R72, VSET, 0x0a);
    qtest_clock_step(q, T_SETTLE);                  /* DVS ramp */
    g_assert_cmpuint(uv(q, P72), ==, 900000);       /* 0.8 V + 10 * 10 mV */
    reg_wr(q, R72, VSET, 0xff);
    qtest_clock_step(q, T_SETTLE);                  /* DVS ramp */
    g_assert_cmpuint(uv(q, P72), ==, 3350000);
    reg_wr(q, R72, CONTROL2, 0x01);                 /* VRANGE 00b */
    reg_wr(q, R72, VSET, 0xff);
    qtest_clock_step(q, T_SETTLE);                  /* DVS ramp */
    g_assert_cmpuint(uv(q, P72), ==, 718750);       /* 0.4 V + 255 * 1.25 */
    reg_wr(q, R72, CONTROL2, 0x05);                 /* VRANGE 01b */
    reg_wr(q, R72, VSET, 0x10);
    qtest_clock_step(q, T_SETTLE);                  /* DVS ramp */
    g_assert_cmpuint(uv(q, P72), ==, 440000);       /* 0.4 V + 16 * 2.5 */
    /* PG stays high through all of it */
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 0);
    qtest_quit(q);
}

/* EN, td(EN)2 + td(RAMP) to PG; SWEN without the enable delay */
static void test_enable(void)
{
    QTestState *q = init();

    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x02);
    qtest_set_irq_in(q, P72, "en", 0, 0);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmpuint(uv(q, P72), ==, 0);
    /* output down: PBUV stays present while disabled */
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x02);
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x02);
    /* registers are kept and writable with EN low (7.3.4) */
    reg_wr(q, R72, VSET, 0x50);
    g_assert_cmpuint(uv(q, P72), ==, 0);

    qtest_set_irq_in(q, P72, "en", 0, 1);
    g_assert_cmpuint(uv(q, P72), ==, 800000);
    /* a VSET written in soft start applies after it (7.3.6.2) */
    reg_wr(q, R72, VSET, 0x5a);
    g_assert_cmpuint(uv(q, P72), ==, 800000);
    qtest_clock_step(q, TD_EN2 + TD_RAMP_1MS - 1);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x02);
    qtest_clock_step(q, 1);
    g_assert_true(qtest_get_irq(q, 0));
    /* then it ramps 50 mV at VRAMP 10b, 1.25 mV/us: 40 us */
    g_assert_cmpuint(uv(q, P72), ==, 800000);
    qtest_clock_step(q, 40 * SCALE_US);
    g_assert_cmpuint(uv(q, P72), ==, 850000);
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x02);  /* latched */
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x00);

    /* SWEN 0: off; SWEN 1: SSTIME 2 ms ramp, no enable delay */
    reg_wr(q, R72, CONTROL1, 0x0a);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmpuint(uv(q, P72), ==, 0);
    reg_wr(q, R72, CONTROL2, 0x0a);                 /* SSTIME 10b */
    reg_wr(q, R72, CONTROL1, 0x2a);
    qtest_clock_step(q, 2 * TD_RAMP_1MS - 1);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_clock_step(q, 1);
    g_assert_true(qtest_get_irq(q, 0));

    /* the other part is not affected */
    g_assert_cmpuint(uv(q, P73), ==, 875000);
    qtest_quit(q);
}

/* 6.5 ILIM: 22 A is over the TPS62872's limit, not the TPS62873's */
static void test_current_limit(void)
{
    QTestState *q = init();

    reg_rd(q, R72, STATUS);
    reg_rd(q, R73, STATUS);
    qom_set_int(q, P72, "load-ma", 22000);
    qom_set_int(q, P73, "load-ma", 22000);
    g_assert_cmphex(reg_rd(q, R73, STATUS), ==, 0x00);
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x10);  /* ILIM */
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x10);  /* still there */
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 0);
    qom_set_int(q, P73, "load-ma", 25000);
    g_assert_cmphex(reg_rd(q, R73, STATUS), ==, 0x10);

    /* HICCUPEN: HICCUP, the output down (PBUV), PG low (7.3.13.2) */
    reg_wr(q, R72, CONTROL1, 0x2e);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x32);
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x22);
    qom_set_int(q, P72, "load-ma", 1000);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x22);
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x00);
    qtest_quit(q);
}

/* 7.3.16 and 6.5: TWARN 150/130 degC, TSHUT 170/150 degC */
static void test_thermal(void)
{
    QTestState *q = init();

    reg_rd(q, R72, STATUS);
    qom_set_int(q, P72, "temperature", 155);
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x08);
    qom_set_int(q, P72, "temperature", 140);
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x08);  /* hysteresis */
    qom_set_int(q, P72, "temperature", 125);
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x08);  /* latched */
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x00);

    qom_set_int(q, P72, "temperature", 175);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmpuint(uv(q, P72), ==, 0);
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x0e);
    qom_set_int(q, P72, "temperature", 160);
    g_assert_cmpuint(uv(q, P72), ==, 0);
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x0e);
    /* below 150: a new soft start without the enable delay */
    qom_set_int(q, P72, "temperature", 140);
    g_assert_cmpuint(uv(q, P72), ==, 750000);
    qtest_clock_step(q, TD_RAMP_1MS - 1);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_clock_step(q, 1);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x0e);
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x08);  /* TWARN until 130 */
    qtest_quit(q);
}

/* 7.3.14.1: the window comparator's PBUV / PBOV, PG low */
static void test_power_bad(void)
{
    QTestState *q = init();

    reg_rd(q, R72, STATUS);
    qtest_qom_set_bool(q, P72, "output-ov", true);
    qtest_clock_step(q, TD_PG);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x01);
    qtest_qom_set_bool(q, P72, "output-ov", false);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_qom_set_bool(q, P72, "output-uv", true);
    qtest_clock_step(q, TD_PG);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x03);
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x02);
    qtest_qom_set_bool(q, P72, "output-uv", false);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x02);
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x00);
    qtest_quit(q);
}

/* 7.5.4: CONTROL1 RESET restores the defaults and starts up again */
/*
 * 6.5 td(PG): a window fault reaches PG only after 40 us; a shorter one
 * leaves PG high but latches its flag; PG rises at once; EN low pulls PG
 * low at once (no deglitch when the converter stops).
 */
static void test_pg_deglitch(void)
{
    QTestState *q = init();

    /* the intercept learns PG's level from its edges: one fault first */
    qtest_qom_set_bool(q, P72, "output-ov", true);
    qtest_clock_step(q, TD_PG);
    qtest_qom_set_bool(q, P72, "output-ov", false);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 1);
    reg_rd(q, R72, STATUS);
    reg_rd(q, R72, STATUS);
    /* 39.999 us of under voltage: filtered */
    qtest_qom_set_bool(q, P72, "output-uv", true);
    qtest_clock_step(q, TD_PG - 1);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_qom_set_bool(q, P72, "output-uv", false);
    qtest_clock_step(q, 2 * TD_PG);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 1);
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x02);
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x00);
    /* over voltage lasting 40 us: PG low at td(PG), high at once after */
    qtest_qom_set_bool(q, P72, "output-ov", true);
    qtest_clock_step(q, TD_PG - 1);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_clock_step(q, 1);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 1);
    qtest_qom_set_bool(q, P72, "output-ov", false);
    g_assert_true(qtest_get_irq(q, 0));
    /* two faults back to back: the deglitch counts from the first */
    qtest_qom_set_bool(q, P72, "output-uv", true);
    qtest_clock_step(q, TD_PG / 2);
    qtest_qom_set_bool(q, P72, "output-ov", true);
    qtest_clock_step(q, TD_PG / 2);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_qom_set_bool(q, P72, "output-uv", false);
    qtest_qom_set_bool(q, P72, "output-ov", false);
    g_assert_true(qtest_get_irq(q, 0));
    /* a pending deglitch, then EN low: PG low at once, no late edge */
    qtest_qom_set_bool(q, P72, "output-uv", true);
    qtest_clock_step(q, TD_PG / 2);
    qtest_set_irq_in(q, P72, "en", 0, 0);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_qom_set_bool(q, P72, "output-uv", false);
    qtest_clock_step(q, 2 * TD_PG);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 3);
    qtest_quit(q);
}

/* DVS: the VRAMP slew rates (Table 7-6) and PGBLNKDVS (7.3.14.1) */
static void test_dvs(void)
{
    QTestState *q = init();

    reg_wr(q, R72, VSET, 0x50);                     /* 0.8 V */
    qtest_clock_step(q, T_SETTLE);
    g_assert_cmpuint(uv(q, P72), ==, 800000);
    /* VRAMP 10b (reset), 1.25 mV/us: 50 mV up in 40 us */
    reg_wr(q, R72, VSET, 0x5a);
    g_assert_cmpuint(uv(q, P72), ==, 800000);
    qtest_clock_step(q, 20 * SCALE_US);
    g_assert_cmpuint(uv(q, P72), ==, 825000);
    qtest_clock_step(q, 20 * SCALE_US);
    g_assert_cmpuint(uv(q, P72), ==, 850000);
    /* VRAMP 00b, 10 mV/us: 50 mV down in 5 us */
    reg_wr(q, R72, CONTROL1, 0x28);
    reg_wr(q, R72, VSET, 0x50);
    qtest_clock_step(q, 2 * SCALE_US);
    g_assert_cmpuint(uv(q, P72), ==, 830000);
    qtest_clock_step(q, 3 * SCALE_US);
    g_assert_cmpuint(uv(q, P72), ==, 800000);
    /* VRAMP 11b, 0.5 mV/us: 50 mV up in 100 us */
    reg_wr(q, R72, CONTROL1, 0x2b);
    reg_wr(q, R72, VSET, 0x5a);
    qtest_clock_step(q, 50 * SCALE_US);
    g_assert_cmpuint(uv(q, P72), ==, 825000);
    qtest_clock_step(q, 50 * SCALE_US);
    g_assert_cmpuint(uv(q, P72), ==, 850000);
    qtest_clock_step(q, 50 * SCALE_US);
    g_assert_cmpuint(uv(q, P72), ==, 850000);
    /* VRAMP 01b, 5 mV/us; a new VSET mid-ramp ramps on from there */
    reg_wr(q, R72, CONTROL1, 0x29);
    reg_wr(q, R72, VSET, 0x6e);                     /* 0.95 V: 30 us */
    qtest_clock_step(q, 10 * SCALE_US);
    g_assert_cmpuint(uv(q, P72), ==, 900000);
    reg_wr(q, R72, VSET, 0x50);
    qtest_clock_step(q, 4 * SCALE_US);
    g_assert_cmpuint(uv(q, P72), ==, 880000);
    qtest_clock_step(q, 16 * SCALE_US);
    g_assert_cmpuint(uv(q, P72), ==, 800000);
    reg_rd(q, R72, STATUS);
    reg_rd(q, R72, STATUS);
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 0);

    /* PGBLNKDVS 0: a window fault in the ramp pulls PG low after td(PG) */
    reg_wr(q, R72, CONTROL1, 0x2b);                 /* VRAMP 11b */
    reg_wr(q, R72, VSET, 0x64);                     /* 100 mV: 200 us */
    qtest_qom_set_bool(q, P72, "output-uv", true);
    qtest_clock_step(q, TD_PG);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_qom_set_bool(q, P72, "output-uv", false);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_clock_step(q, T_SETTLE);
    g_assert_cmpuint(uv(q, P72), ==, 900000);
    reg_rd(q, R72, STATUS);
    reg_rd(q, R72, STATUS);
    /* PGBLNKDVS 1: PG high for the 200 us ramp, the flag still latched */
    reg_wr(q, R72, CONTROL3, 0x01);
    reg_wr(q, R72, VSET, 0x50);
    qtest_qom_set_bool(q, P72, "output-uv", true);
    qtest_clock_step(q, 200 * SCALE_US - 1);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x02);
    qtest_clock_step(q, 1);                         /* ramp done */
    g_assert_cmpuint(uv(q, P72), ==, 800000);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_clock_step(q, TD_PG - 1);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_clock_step(q, 1);
    g_assert_false(qtest_get_irq(q, 0));
    /* a ramp starting with PG low lets it high at once */
    reg_wr(q, R72, VSET, 0x5a);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_qom_set_bool(q, P72, "output-uv", false);
    qtest_clock_step(q, T_SETTLE);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 2);

    /* EN low mid-ramp: off, and the next start-up goes to VSET */
    reg_wr(q, R72, VSET, 0x64);
    qtest_clock_step(q, 10 * SCALE_US);
    qtest_set_irq_in(q, P72, "en", 0, 0);
    g_assert_cmpuint(uv(q, P72), ==, 0);
    qtest_set_irq_in(q, P72, "en", 0, 1);
    g_assert_cmpuint(uv(q, P72), ==, 900000);
    qtest_quit(q);
}

static void test_reset_bit(void)
{
    QTestState *q = init();

    reg_rd(q, R72, STATUS);
    reg_wr(q, R72, VSET, 0x10);
    reg_wr(q, R72, CONTROL2, 0x0e);
    reg_wr(q, R72, CONTROL3, 0x01);
    reg_wr(q, R72, CONTROL1, 0x80);
    g_assert_cmphex(reg_rd(q, R72, CONTROL1), ==, 0x2a);    /* RESET reads 0 */
    g_assert_cmphex(reg_rd(q, R72, VSET), ==, 0x46);
    g_assert_cmphex(reg_rd(q, R72, CONTROL2), ==, 0x09);
    g_assert_cmphex(reg_rd(q, R72, CONTROL3), ==, 0x00);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmpuint(uv(q, P72), ==, 750000);
    qtest_clock_step(q, TD_EN2 + TD_RAMP_1MS);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x02);
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x00);
    qtest_quit(q);
}

/* True if a write to @addr is not acknowledged */
static bool reg_nack(QTestState *q, uint8_t addr, uint8_t reg)
{
    bool nack;

    qtest_writew(q, I2C_BASE + I2C_SA, addr);
    qtest_writew(q, I2C_BASE + I2C_CNT, 1);
    qtest_writew(q, I2C_BASE + I2C_CON, 0x8603);    /* EN MST TRX STT STP */
    qtest_writew(q, I2C_BASE + I2C_DATA, reg);
    nack = qtest_readw(q, I2C_BASE + I2C_STAT) & 2;
    return nack;
}

/*
 * SLVSGC5E 6.5, 7.4.1-7.4.4: UVLO and OVLO with their hysteresis, the
 * registers kept in UVLO, lost below the 1.4 V POR, td(EN)1 after it
 */
static void test_vin(void)
{
    QTestState *q = init();

    g_assert_cmpuint(qom_int(q, P72, "vin-mv"), ==, 3300);
    reg_wr(q, R72, CONTROL3, 0x02);                 /* SINGLE, kept */
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x02);
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x00);  /* regulating */

    /* UVLO: off below 2.5 V, on again only above 2.6 V */
    qom_set_int(q, P72, "vin-mv", 2550);
    g_assert_cmpuint(uv(q, P72), ==, 750000);
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x00);
    qom_set_int(q, P72, "vin-mv", 2450);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmpuint(uv(q, P72), ==, 0);
    qom_set_int(q, P72, "vin-mv", 2550);
    g_assert_cmpuint(uv(q, P72), ==, 0);
    /* back from UVLO without a POR: a new soft start, no td(EN)1 */
    qom_set_int(q, P72, "vin-mv", 2650);
    g_assert_cmpuint(uv(q, P72), ==, 750000);
    qtest_clock_step(q, TD_RAMP_1MS - 1);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_clock_step(q, 1);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmphex(reg_rd(q, R72, CONTROL3), ==, 0x02);
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x02);  /* PBUV latched */
    g_assert_cmphex(reg_rd(q, R72, STATUS), ==, 0x00);

    /* OVLO: off above 6.3 V, on again only below 6.2 V */
    qom_set_int(q, P72, "vin-mv", 6250);
    g_assert_true(qtest_get_irq(q, 0));
    qom_set_int(q, P72, "vin-mv", 6350);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmpuint(uv(q, P72), ==, 0);
    qom_set_int(q, P72, "vin-mv", 6250);
    g_assert_cmpuint(uv(q, P72), ==, 0);
    g_assert_cmphex(reg_rd(q, R72, CONTROL3), ==, 0x02);  /* I2C still up */
    qom_set_int(q, P72, "vin-mv", 6150);
    qtest_clock_step(q, TD_RAMP_1MS);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmpuint(uv(q, P72), ==, 750000);

    /* below POR: reset values, td(EN)1 (175 us) + td(RAMP) to PG */
    qom_set_int(q, P72, "vin-mv", 1300);
    g_assert_false(qtest_get_irq(q, 0));
    qom_set_int(q, P72, "vin-mv", 3300);
    qtest_clock_step(q, 175 * SCALE_US + TD_RAMP_1MS - 1);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_clock_step(q, 1);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmphex(reg_rd(q, R72, CONTROL3), ==, 0x00);
    g_assert_cmphex(reg_rd(q, R72, CONTROL1), ==, 0x2a);

    /* no acknowledge in UVLO */
    qom_set_int(q, P72, "vin-mv", 2400);
    g_assert_true(reg_nack(q, R72, STATUS));
    qtest_quit(q);
}

/*
 * 7.3.10: output discharge (DISCHEN, reset 1) while off by EN, SWEN,
 * thermal shutdown, UVLO, OVLO, only once on since POR; 7.3.3 / Table 8-6:
 * EN pulled low during initialization and, with SINGLE = 0, at faults.
 */
static void test_discharge(void)
{
    QTestState *q = init();

    g_assert_cmphex(reg_rd(q, R72, CONTROL1), ==, 0x2a);    /* DISCHEN */
    g_assert_false(qom_bool(q, P72, "discharging"));        /* on */
    g_assert_false(qom_bool(q, P72, "en-pulldown"));

    reg_wr(q, R72, CONTROL1, 0x0a);                 /* SWEN 0 */
    g_assert_cmpuint(uv(q, P72), ==, 0);
    g_assert_true(qom_bool(q, P72, "discharging"));
    reg_wr(q, R72, CONTROL1, 0x02);                 /* DISCHEN 0 too */
    g_assert_false(qom_bool(q, P72, "discharging"));
    reg_wr(q, R72, CONTROL1, 0x2a);                 /* on again */
    g_assert_false(qom_bool(q, P72, "discharging"));

    /* thermal shutdown: discharge, EN pulled low with SINGLE = 0 only */
    qom_set_int(q, P72, "temperature", 175);
    g_assert_true(qom_bool(q, P72, "discharging"));
    g_assert_true(qom_bool(q, P72, "en-pulldown"));
    reg_wr(q, R72, CONTROL3, 0x02);                 /* SINGLE */
    g_assert_false(qom_bool(q, P72, "en-pulldown"));
    reg_wr(q, R72, CONTROL3, 0x00);
    qom_set_int(q, P72, "temperature", 25);
    g_assert_false(qom_bool(q, P72, "discharging"));
    g_assert_false(qom_bool(q, P72, "en-pulldown"));

    /* OVLO and UVLO: the same */
    qom_set_int(q, P72, "vin-mv", 6400);
    g_assert_true(qom_bool(q, P72, "discharging"));
    g_assert_true(qom_bool(q, P72, "en-pulldown"));
    qom_set_int(q, P72, "vin-mv", 3300);
    g_assert_false(qom_bool(q, P72, "en-pulldown"));
    qom_set_int(q, P72, "vin-mv", 2400);
    g_assert_true(qom_bool(q, P72, "discharging"));
    g_assert_true(qom_bool(q, P72, "en-pulldown"));

    /* below POR: nothing; back up: EN low through td(EN)1, no discharge
     * until the device has been on once */
    qom_set_int(q, P72, "vin-mv", 1300);
    g_assert_false(qom_bool(q, P72, "discharging"));
    g_assert_false(qom_bool(q, P72, "en-pulldown"));
    qom_set_int(q, P72, "vin-mv", 2000);            /* UVLO from POR */
    g_assert_true(qom_bool(q, P72, "en-pulldown"));
    g_assert_false(qom_bool(q, P72, "discharging"));
    qom_set_int(q, P72, "vin-mv", 3300);
    g_assert_true(qom_bool(q, P72, "en-pulldown"));
    qtest_clock_step(q, 175 * SCALE_US - 1);
    g_assert_true(qom_bool(q, P72, "en-pulldown"));
    qtest_clock_step(q, 1);
    g_assert_false(qom_bool(q, P72, "en-pulldown"));
    qtest_clock_step(q, TD_RAMP_1MS);
    g_assert_true(qtest_get_irq(q, 0));             /* on again */
    reg_wr(q, R72, CONTROL1, 0x0a);                 /* SWEN 0 */
    g_assert_true(qom_bool(q, P72, "discharging"));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/tps6287x/reset", test_reset);
    qtest_add_func("/tps6287x/vset", test_vset);
    qtest_add_func("/tps6287x/enable", test_enable);
    qtest_add_func("/tps6287x/current-limit", test_current_limit);
    qtest_add_func("/tps6287x/thermal", test_thermal);
    qtest_add_func("/tps6287x/power-bad", test_power_bad);
    qtest_add_func("/tps6287x/reset-bit", test_reset_bit);
    qtest_add_func("/tps6287x/pg-deglitch", test_pg_deglitch);
    qtest_add_func("/tps6287x/vin", test_vin);
    qtest_add_func("/tps6287x/discharge", test_discharge);
    qtest_add_func("/tps6287x/dvs", test_dvs);
    return g_test_run();
}
