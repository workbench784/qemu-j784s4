/*
 * QTest for a TPS6594-Q1 PMIC made from the command line, as a board
 * given by configuration has it: -device tps6594 on one I2C bus (I2C1),
 * -device tps6594-i2c2 on another (its I2C2 interface, the watchdog page)
 * and gpio-wire for its nINT and nRSTOUT lines, on the j784s4-evm machine
 * next to the machine's own PMIC-A. The cases: each interface answers on
 * its own bus only; both reach the one register file (SLVSEA7B 8.5,
 * 8.6.1); nINT goes low on an unmasked interrupt and high once every
 * pending bit is cleared (8.3.9); the lines reach the SoC's GPIO pins.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

/* the -device PMIC: I2C1 on main_i2c1 (i2c-bus.1), I2C2 on main_i2c2 */
#define I2C1_BASE            0x02010000ULL
#define I2C2_BASE            0x02020000ULL
#define WKUP_I2C0_BASE       0x42120000ULL     /* the machine's PMIC-A */
#define MAIN_GPIO0_BASE      0x00600000ULL
#define GPIO_IN_DATA01       0x20              /* pins 0-31 */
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

#define PMIC_ADDR       0x48    /* I2C1_ID */
#define PMIC_WD_ADDR    0x12    /* I2C2_ID */
#define PMIC_PATH       "/machine/peripheral/pmic1"
#define NINT_PIN        20      /* main_gpio0, chosen for the test */
#define NRSTOUT_PIN     21

#define DEV_REV         0x01
#define GPIO2_CONF      0x32
#define MASK_GPIO1_8_RISE 0x50
#define INT_TOP         0x5a
#define INT_GPIO        0x63
#define INT_GPIO1_8     0x64
#define INT_STARTUP     0x65
#define INT_MISC        0x66
#define INT_ESM         0x6c
#define FSM_NSLEEP_TRIGGERS 0x86
#define SCRATCH_PAD_1   0xc9
#define WD_QA_CFG       0x07    /* page 4 */

#define PMIC_ARGS \
    "-global ti-k3-i2c.bus-timing=off -machine j784s4-evm " \
    "-device tps6594,id=pmic1,bus=i2c-bus.1,address=0x48 " \
    "-device tps6594-i2c2,id=pmic1-i2c2,bus=i2c-bus.2,address=0x12," \
    "pmic=" PMIC_PATH " "

static bool tx(QTestState *qts, uint64_t bus, uint8_t addr, const uint8_t *b,
               int n, bool stop)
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

/* the controller reset clears a NACK left by an earlier probe */
static void bus_reset(QTestState *qts, uint64_t bus)
{
    qtest_writew(qts, bus + I2C_V2_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, bus + I2C_V2_SYSS);
}

/* true if @addr acknowledges on @bus */
static bool probe(QTestState *qts, uint64_t bus, uint8_t addr)
{
    uint8_t reg = 0;
    bool ack = tx(qts, bus, addr, &reg, 1, true);

    bus_reset(qts, bus);
    return ack;
}

static uint8_t rd(QTestState *qts, uint64_t bus, uint8_t addr, uint8_t reg)
{
    g_assert_true(tx(qts, bus, addr, &reg, 1, false));
    qtest_writew(qts, bus + I2C_V2_CNT, 1);
    qtest_writew(qts, bus + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT | I2C_CON_STP);
    return qtest_readw(qts, bus + I2C_V2_DATA) & 0xff;
}

static void wr(QTestState *qts, uint64_t bus, uint8_t addr, uint8_t reg,
               uint8_t v)
{
    uint8_t b[2] = { reg, v };

    g_assert_true(tx(qts, bus, addr, b, 2, true));
}

#define R1(qts, reg)        rd(qts, I2C1_BASE, PMIC_ADDR, reg)
#define W1(qts, reg, v)     wr(qts, I2C1_BASE, PMIC_ADDR, reg, v)

/*
 * After the power-up BIST_PASS_INT and ENABLE_INT are pending (nINT low)
 * until software sets the NSLEEP bits and clears them, as TI's Linux
 * tps6594-core does at probe (SLVUCI2A 6.1, 6.2).
 */
static void pmic_ack_startup(QTestState *qts)
{
    W1(qts, FSM_NSLEEP_TRIGGERS, 0x03);         /* NSLEEP1B, NSLEEP2B */
    W1(qts, INT_MISC, 0x01);                    /* BIST_PASS_INT */
    W1(qts, INT_STARTUP, 0x26);                 /* ENABLE_INT, RTC, SOFT */
    g_assert_cmphex(R1(qts, INT_TOP), ==, 0);
}

static QTestState *pmic_start(const char *extra, bool ack)
{
    QTestState *qts = qtest_initf(PMIC_ARGS "%s", extra);

    bus_reset(qts, I2C1_BASE);
    bus_reset(qts, I2C2_BASE);
    bus_reset(qts, WKUP_I2C0_BASE);
    if (ack) {
        pmic_ack_startup(qts);
    }
    return qts;
}

/*
 * Each interface on its own bus: I2C1 (pages 0-3 at I2C1_ID + page) on
 * main_i2c1, I2C2 (page 4 at I2C2_ID) on main_i2c2; page 4 is not at
 * I2C1_ID + 4 while GPIO1/GPIO2 are SCL_I2C2/SDA_I2C2 (SLVSEA7B 8.5,
 * 8.6.1). The machine's PMIC-A on wkup_i2c0 is another device.
 */
static void test_two_buses(void)
{
    QTestState *qts = pmic_start("", true);

    g_assert_cmphex(R1(qts, DEV_REV), ==, 0x82);
    g_assert_true(probe(qts, I2C1_BASE, PMIC_ADDR + 1));
    g_assert_false(probe(qts, I2C1_BASE, PMIC_ADDR + 4));
    g_assert_false(probe(qts, I2C1_BASE, PMIC_WD_ADDR));
    g_assert_false(probe(qts, I2C2_BASE, PMIC_ADDR));
    g_assert_cmphex(rd(qts, I2C2_BASE, PMIC_WD_ADDR, WD_QA_CFG), ==, 0x0a);

    W1(qts, SCRATCH_PAD_1, 0x5c);
    g_assert_cmphex(R1(qts, SCRATCH_PAD_1), ==, 0x5c);
    g_assert_cmphex(rd(qts, WKUP_I2C0_BASE, PMIC_ADDR, SCRATCH_PAD_1), ==,
                    0x00);
    qtest_quit(qts);
}

/*
 * One register file behind both interfaces: a watchdog register written
 * over I2C2 reads back over I2C1 at I2C1_ID + 4 once GPIO2 is no longer
 * SDA_I2C2 (written over I2C1), and the other way round once it is again.
 */
static void test_shared_registers(void)
{
    QTestState *qts = pmic_start("", true);
    uint8_t gpio2 = R1(qts, GPIO2_CONF);

    g_assert_cmphex(gpio2 >> 5, ==, 2);          /* SDA_I2C2 (the NVM) */
    wr(qts, I2C2_BASE, PMIC_WD_ADDR, WD_QA_CFG, 0x5a);
    g_assert_cmphex(rd(qts, I2C2_BASE, PMIC_WD_ADDR, WD_QA_CFG), ==, 0x5a);

    W1(qts, GPIO2_CONF, 0x00);                   /* GPIO2: a GPIO input */
    g_assert_false(probe(qts, I2C2_BASE, PMIC_WD_ADDR));
    g_assert_cmphex(rd(qts, I2C1_BASE, PMIC_ADDR + 4, WD_QA_CFG), ==, 0x5a);
    wr(qts, I2C1_BASE, PMIC_ADDR + 4, WD_QA_CFG, 0x3a);

    W1(qts, GPIO2_CONF, gpio2);                  /* SDA_I2C2 again */
    g_assert_false(probe(qts, I2C1_BASE, PMIC_ADDR + 4));
    g_assert_cmphex(rd(qts, I2C2_BASE, PMIC_WD_ADDR, WD_QA_CFG), ==, 0x3a);
    qtest_quit(qts);
}

static void raise_int(QTestState *qts, uint8_t reg, uint8_t bits)
{
    QDict *rsp = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': {"
                           " 'path': '" PMIC_PATH "',"
                           " 'property': 'raise-int', 'value': %u } }",
                           (reg << 8) | bits);

    g_assert(qdict_haskey(rsp, "return"));
    qobject_unref(rsp);
}

/*
 * 8.3.9: nINT is low while any unmasked interrupt bit is pending (INT_TOP
 * non-zero); a masked event sets no bit and leaves nINT alone; the bits
 * are write-1-to-clear and nINT goes high with the last one.
 */
static void test_nint(void)
{
    QTestState *qts = pmic_start("", false);

    qtest_irq_intercept_out_named(qts, PMIC_PATH, "nint");
    /* the start-up interrupts are pending: nINT low */
    g_assert_cmphex(R1(qts, INT_TOP), !=, 0);
    g_assert_false(qtest_get_irq(qts, 0));
    pmic_ack_startup(qts);
    g_assert_true(qtest_get_irq(qts, 0));

    /* GPIO8 rising edge, masked (the NVM): no bit, nINT stays high */
    qtest_set_irq_in(qts, PMIC_PATH, "gpio", 7, 1);
    g_assert_cmphex(R1(qts, INT_GPIO1_8), ==, 0);
    g_assert_true(qtest_get_irq(qts, 0));

    /* unmasked: GPIO8_INT, INT_GPIO, INT_TOP GPIO_INT, nINT low */
    W1(qts, MASK_GPIO1_8_RISE, 0x7f);
    qtest_set_irq_in(qts, PMIC_PATH, "gpio", 7, 0);
    qtest_set_irq_in(qts, PMIC_PATH, "gpio", 7, 1);
    g_assert_cmphex(R1(qts, INT_GPIO1_8), ==, 0x80);
    g_assert_cmphex(R1(qts, INT_GPIO), ==, 0x08);
    g_assert_cmphex(R1(qts, INT_TOP), ==, 0x04);
    g_assert_false(qtest_get_irq(qts, 0));

    /* a second source: ESM_MCU_PIN_INT */
    raise_int(qts, INT_ESM, 0x04);
    g_assert_cmphex(R1(qts, INT_TOP), ==, 0x84);

    /* a 0 written clears nothing; clearing one source keeps nINT low */
    W1(qts, INT_GPIO1_8, 0x00);
    g_assert_cmphex(R1(qts, INT_GPIO1_8), ==, 0x80);
    W1(qts, INT_GPIO1_8, 0x80);
    g_assert_cmphex(R1(qts, INT_GPIO1_8), ==, 0);
    g_assert_cmphex(R1(qts, INT_TOP), ==, 0x80);
    g_assert_false(qtest_get_irq(qts, 0));

    /* the last one: nINT released */
    W1(qts, INT_ESM, 0x04);
    g_assert_cmphex(R1(qts, INT_TOP), ==, 0);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

/*
 * The board's wires (gpio-wire): nINT and nRSTOUT to main_gpio0 inputs;
 * IN_DATA reads the levels: nRSTOUT released (high) in ACTIVE, nINT low
 * with the start-up interrupts pending and high once they are cleared.
 */
static void test_wired(void)
{
    QTestState *qts = pmic_start(
        "-device gpio-wire,from=" PMIC_PATH ":nint:0,"
        "to=/machine/soc/main-gpio0:" stringify(NINT_PIN) " "
        "-device gpio-wire,from=" PMIC_PATH ":nrstout:0,"
        "to=/machine/soc/main-gpio0:" stringify(NRSTOUT_PIN), false);
    uint32_t in = qtest_readl(qts, MAIN_GPIO0_BASE + GPIO_IN_DATA01);

    g_assert_cmphex(in & (1u << NINT_PIN), ==, 0);
    g_assert_cmphex(in & (1u << NRSTOUT_PIN), ==, 1u << NRSTOUT_PIN);
    pmic_ack_startup(qts);
    in = qtest_readl(qts, MAIN_GPIO0_BASE + GPIO_IN_DATA01);
    g_assert_cmphex(in & (1u << NINT_PIN), ==, 1u << NINT_PIN);
    raise_int(qts, INT_ESM, 0x04);
    in = qtest_readl(qts, MAIN_GPIO0_BASE + GPIO_IN_DATA01);
    g_assert_cmphex(in & (1u << NINT_PIN), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/tps6594-device/two-buses", test_two_buses);
    qtest_add_func("/tps6594-device/shared-registers", test_shared_registers);
    qtest_add_func("/tps6594-device/nint", test_nint);
    qtest_add_func("/tps6594-device/wired", test_wired);
    return g_test_run();
}
