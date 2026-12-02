/*
 * QTests for the J784S4 MCU ADC's board-side inputs: the ADC's
 * "ain<n>-mv" properties and the ti-k3-adc-input / ti-k3-adc-ntc
 * devices (hw/adc/ti-k3-adc-input.c), on the j784s4-evm machine
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Expected codes: round(mV * 4096 / 1800), at most 4095 (the model's
 * reading of TRM SPRUJ52E 12.1.1.3.2 and TDA4VP-Q1 SPRSP79D 6.6.7, see
 * hw/adc/ti-k3-adc.c); the NTC's: 1800 mV * R / (10k + R) with
 * R = 10k * exp(3435 * (1/T - 1/298.15)), worked out to the uV:
 *   25 C: 900000 uV, code 2048;     85 C: 228133 uV, code 519;
 *  -40 C: 1730307 uV, code 3937;    0 C: 1334935 uV, code 3038;
 *   85 C, NTC to the supply: 1571867 uV, code 3577.
 * A step is as in ti-k3-adc-test.c: 15 SMPL_CLK cycles, 250 ns.
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define ADC0                0x40200000ULL
#define ADC1                0x40210000ULL
#define CONTROL             0x040
#define STEPENABLE          0x054
#define STEPCONFIG(j)       (0x064 + 8 * (j))
#define FIFO0WC             0x0e4
#define FIFO0DATA           0x100

#define ADC0_PATH           "/machine/soc/mcu-adc0"
#define ADC1_PATH           "/machine/soc/mcu-adc1"
#define MEM_INIT_NS         8534
#define T_STEP              250

static void qom_set_int(QTestState *qts, const char *path, const char *prop,
                        int64_t val)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                         "{ 'path': %s, 'property': %s, 'value': %" PRId64
                         " } }", path, prop, val);

    g_assert(qdict_haskey(r, "return"));
    qobject_unref(r);
}

static int64_t qom_get_int(QTestState *qts, const char *path,
                           const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", path, prop);
    int64_t v;

    g_assert(qdict_haskey(r, "return"));
    v = qdict_get_int(r, "return");
    qobject_unref(r);
    return v;
}

/*
 * One single-ended one-shot step (step 0, FIFO0, INM = ADCREFM, no step
 * id) on AIN @ch, as TI's Linux's raw read does; returns the FIFO word.
 */
static uint32_t convert(QTestState *qts, uint64_t adc, int ch)
{
    qtest_writel(qts, adc + CONTROL, 0x1);
    qtest_writel(qts, adc + STEPCONFIG(0), ((uint32_t)ch << 19) | (8U << 15));
    qtest_writel(qts, adc + STEPENABLE, 1U << 1);
    qtest_clock_step(qts, T_STEP);
    g_assert_cmpuint(qtest_readl(qts, adc + FIFO0WC), ==, 1);
    return qtest_readl(qts, adc + FIFO0DATA);
}

static QTestState *start(const char *extra)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm %s", extra);

    qtest_clock_step(qts, MEM_INIT_NS);
    return qts;
}

/* "ain<n>-mv" on the ADC: the code it gives, the mV it reads back */
static void test_ain_mv(void)
{
    QTestState *qts = start("");

    g_assert_cmpuint(qom_get_int(qts, ADC0_PATH, "vref-mv"), ==, 1800);
    qom_set_int(qts, ADC0_PATH, "ain3-mv", 1000);
    g_assert_cmpuint(qom_get_int(qts, ADC0_PATH, "adc-ch3"), ==, 2276);
    g_assert_cmpuint(qom_get_int(qts, ADC0_PATH, "ain3-mv"), ==, 1000);
    g_assert_cmphex(convert(qts, ADC0, 3), ==, 2276);
    /* live: the next conversion sees the new value */
    qom_set_int(qts, ADC0_PATH, "ain3-mv", 1650);
    g_assert_cmphex(convert(qts, ADC0, 3), ==, 3755);
    /* ends of the range: 0, 1 mV (code 2), full scale and above clamp */
    qom_set_int(qts, ADC1_PATH, "ain0-mv", 0);
    g_assert_cmphex(convert(qts, ADC1, 0), ==, 0);
    qom_set_int(qts, ADC1_PATH, "ain0-mv", 1);
    g_assert_cmpuint(qom_get_int(qts, ADC1_PATH, "adc-ch0"), ==, 2);
    g_assert_cmpuint(qom_get_int(qts, ADC1_PATH, "ain0-mv"), ==, 1);
    qom_set_int(qts, ADC1_PATH, "ain7-mv", 1800);
    g_assert_cmpuint(qom_get_int(qts, ADC1_PATH, "adc-ch7"), ==, 0xfff);
    qom_set_int(qts, ADC1_PATH, "ain7-mv", 3300);
    g_assert_cmpuint(qom_get_int(qts, ADC1_PATH, "adc-ch7"), ==, 0xfff);
    g_assert_cmpuint(qom_get_int(qts, ADC1_PATH, "ain7-mv"), ==, 1800);
    g_assert_cmphex(convert(qts, ADC1, 7), ==, 0xfff);
    /* a raw code set reads back in mV: 0x5a5 = 1445, 635.0 mV */
    qom_set_int(qts, ADC0_PATH, "adc-ch5", 0x5a5);
    g_assert_cmpuint(qom_get_int(qts, ADC0_PATH, "ain5-mv"), ==, 635);
    /* each input is its own: ADC0 AIN3 kept, ADC1 AIN3 untouched */
    g_assert_cmpuint(qom_get_int(qts, ADC0_PATH, "adc-ch3"), ==, 3755);
    g_assert_cmpuint(qom_get_int(qts, ADC1_PATH, "adc-ch3"), ==, 0);
    qtest_quit(qts);
}

/* A non-default reference: -global ti-k3-adc.vref-mv=1650 */
static void test_vref(void)
{
    QTestState *qts = start("-global ti-k3-adc.vref-mv=1650");

    qom_set_int(qts, ADC0_PATH, "ain1-mv", 825);
    g_assert_cmpuint(qom_get_int(qts, ADC0_PATH, "adc-ch1"), ==, 2048);
    qtest_quit(qts);
}

/* ti-k3-adc-input: a fixed voltage, set at creation and live */
static void test_input_device(void)
{
    QTestState *qts = start("-device ti-k3-adc-input,id=v0,adc=mcu-adc0,"
                            "channel=6,mv=1650");

    g_assert_cmpuint(qom_get_int(qts, ADC0_PATH, "adc-ch6"), ==, 3755);
    qom_set_int(qts, "/machine/peripheral/v0", "mv", 900);
    g_assert_cmpuint(qom_get_int(qts, ADC0_PATH, "adc-ch6"), ==, 2048);
    g_assert_cmphex(convert(qts, ADC0, 6), ==, 2048);
    g_assert_cmpuint(qom_get_int(qts, "/machine/peripheral/v0", "mv"), ==,
                     900);
    qtest_quit(qts);
}

/* ti-k3-adc-ntc: temperature to the code, both divider sides */
static void test_ntc(void)
{
    QTestState *qts = start("-device ti-k3-adc-ntc,id=t0,adc=mcu-adc1,"
                            "channel=2 "
                            "-device ti-k3-adc-ntc,id=t1,adc=mcu-adc0,"
                            "channel=4,ntc-high=on,temp-mc=85000");
    QDict *r;

    /* 25 C (the default): the divider's middle */
    g_assert_cmpint(qom_get_int(qts, "/machine/peripheral/t0", "temp-mc"),
                    ==, 25000);
    g_assert_cmpuint(qom_get_int(qts, ADC1_PATH, "adc-ch2"), ==, 2048);
    g_assert_cmphex(convert(qts, ADC1, 2), ==, 2048);
    qom_set_int(qts, "/machine/peripheral/t0", "temp-mc", 85000);
    g_assert_cmphex(convert(qts, ADC1, 2), ==, 519);
    qom_set_int(qts, "/machine/peripheral/t0", "temp-mc", -40000);
    g_assert_cmphex(convert(qts, ADC1, 2), ==, 3937);
    qom_set_int(qts, "/machine/peripheral/t0", "temp-mc", 0);
    g_assert_cmpuint(qom_get_int(qts, ADC1_PATH, "adc-ch2"), ==, 3038);
    /* NTC from the supply to the pin: rises as it warms */
    g_assert_cmpuint(qom_get_int(qts, ADC0_PATH, "adc-ch4"), ==, 3577);
    g_assert_cmphex(convert(qts, ADC0, 4), ==, 3577);
    /* at or below 0 K: refused, the value kept */
    r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                  "{ 'path': '/machine/peripheral/t0', "
                  "'property': 'temp-mc', 'value': -273150 } }");
    g_assert(qdict_haskey(r, "error"));
    qobject_unref(r);
    g_assert_cmpint(qom_get_int(qts, "/machine/peripheral/t0", "temp-mc"),
                    ==, 0);
    g_assert_cmpuint(qom_get_int(qts, ADC1_PATH, "adc-ch2"), ==, 3038);
    qtest_quit(qts);
}

/*
 * A system reset resets the ADC's registers (CONTROL 0x10: PD) but not
 * the board's inputs: they convert as before once the ADC is set up.
 */
static void test_reset(void)
{
    QTestState *qts = start("-device ti-k3-adc-ntc,id=t0,adc=mcu-adc1,"
                            "channel=1,temp-mc=-40000");

    qom_set_int(qts, ADC0_PATH, "ain2-mv", 1000);
    g_assert_cmphex(convert(qts, ADC0, 2), ==, 2276);
    qtest_writel(qts, ADC0 + STEPENABLE, 1U << 1);  /* a step running */
    qtest_system_reset(qts);
    qtest_clock_step(qts, MEM_INIT_NS);
    g_assert_cmphex(qtest_readl(qts, ADC0 + CONTROL), ==, 0x10);
    g_assert_cmphex(qtest_readl(qts, ADC0 + STEPENABLE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ADC0 + STEPCONFIG(0)), ==, 0x40000);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 0);
    g_assert_cmpuint(qom_get_int(qts, ADC0_PATH, "ain2-mv"), ==, 1000);
    g_assert_cmphex(convert(qts, ADC0, 2), ==, 2276);
    g_assert_cmpint(qom_get_int(qts, "/machine/peripheral/t0", "temp-mc"),
                    ==, -40000);
    g_assert_cmphex(convert(qts, ADC1, 1), ==, 3937);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("j784s4-adc-inputs/ain-mv", test_ain_mv);
    qtest_add_func("j784s4-adc-inputs/vref", test_vref);
    qtest_add_func("j784s4-adc-inputs/input-device", test_input_device);
    qtest_add_func("j784s4-adc-inputs/ntc", test_ntc);
    qtest_add_func("j784s4-adc-inputs/reset", test_reset);
    return g_test_run();
}
