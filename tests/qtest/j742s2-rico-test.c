/*
 * QTest: the Rico example board, docs/config/j7/rico.cfg, a made-up
 * camera board given to j742s2-evm as configuration only. Each part
 * answers where the file puts it:
 *  - main_i2c5: the PCA9543 switch at 0x70, the OV5640 at 0x3c behind
 *    its channel 0 only; the TCA6424 at 0x22 and the TPS62873 at 0x41,
 *    wired together: expander P11 drives the converter's EN, its PG
 *    comes back on P20;
 *  - main_i2c4: the RX6110 at 0x32, counting across a new year;
 *  - the gpio-fan: powered by expander P10, its tach on main_gpio0 30;
 *  - main_spi0 CS 0: the SPI target answering "RICO";
 *  - OSPI0: the MT35XU01G's JEDEC ID and its SFDP signature;
 *  - part: TDA4APE6, JTAG_USER_ID 0x2beb0007, the GPU cut.
 *
 * The configuration file is read as readconfig-test reads QEMU's own:
 * by a path under docs/config, which configure links into the build tree.
 * pad-electrical=off lets the tach reach main_gpio0 without a pinmux
 * (TI's R5 SPL would program it on a real board).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/timer.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define CFG                 "docs/config/j7/rico.cfg"

/* part */
#define WKUP_JTAG_USER_ID   0x43000018ULL
#define WKUP_DEVICE_FEATURE1 0x43000064ULL

/* main_i2c4 and main_i2c5, OMAP I2C V2 registers */
#define MAIN_I2C4           0x02040000ULL
#define MAIN_I2C5           0x02050000ULL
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

#define PCA9543             0x70
#define OV5640              0x3c
#define TCA6424             0x22
#define TPS62873            0x41
#define RX6110              0x32

#define CAMPWR              "/machine/peripheral/campwr"
#define FAN                 "/machine/peripheral/fan"
#define SPI_TARGET          "/machine/peripheral/spi-target"

/* main_gpio0 set 0 (pins 0-31): IN_DATA */
#define GPIO0_IN_DATA0      0x00600020ULL
#define TACH_BIT            (1u << 30)

/* main_spi0, McSPI */
#define SPI0                0x02100000ULL
#define SYSCONFIG           0x110
#define SYSSTATUS           0x114
#define MODULCTRL           0x128
#define CHCONF0             0x12c
#define CHSTAT0             0x130
#define CHCTRL0             0x134
#define TX0                 0x138
#define RX0                 0x13c
#define CHCONF_WL8          (7u << 7)
#define CHCONF_EPOL         (1u << 6)
#define CHCONF_DPE1         (1u << 17)
#define CHCONF_IS           (1u << 18)
#define CHCONF_FORCE        (1u << 20)
#define CHSTAT_RXS          (1u << 0)
#define CHSTAT_TXS          (1u << 1)
#define CHSTAT_EOT          (1u << 2)

/* OSPI0: Cadence registers and the direct-access data window */
#define OSPI0               0x47040000ULL
#define OSPI0_DATA          0x500000000ULL
#define DEV_INSTR_RD        0x04
#define DEV_SIZE            0x14
#define CMD_CTRL            0x90
#define CMD_RD_LO           0xa0
#define CMD_RD_HI           0xa4
#define CMD_OPCODE(op)      ((uint32_t)(op) << 24)
#define CMD_RD(n)           ((1u << 23) | (((n) - 1) << 20))
#define CMD_EXEC            1u
#define INSTR_DUMMY(c)      ((uint32_t)(c) << 24)
#define RDID                0x9f
#define RDSFDP              0x5a

static QTestState *start(const char *extra)
{
    QTestState *qts = qtest_initf("-readconfig " CFG " "
                                  "-machine pad-electrical=off "
                                  "-global ti-k3-i2c.bus-timing=off "
                                  "-global ti-mcspi.bit-timing=off %s",
                                  extra);

    qtest_writew(qts, MAIN_I2C4 + I2C_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, MAIN_I2C4 + I2C_SYSS);
    qtest_writew(qts, MAIN_I2C5 + I2C_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, MAIN_I2C5 + I2C_SYSS);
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

/* OV5640: 16-bit register addresses, MSB first */
static uint8_t cam_rd(QTestState *qts, uint16_t reg)
{
    uint8_t a[2] = { reg >> 8, reg & 0xff };
    uint8_t v;

    i2c_rd(qts, MAIN_I2C5, OV5640, a, 2, &v, 1);
    return v;
}

static void mux_sel(QTestState *qts, uint8_t ctl)
{
    uint8_t v;

    g_assert_true(i2c_tx(qts, MAIN_I2C5, PCA9543, &ctl, 1, true));
    i2c_rd(qts, MAIN_I2C5, PCA9543, NULL, 0, &v, 1);
    g_assert_cmphex(v & 0x03, ==, ctl);
}

static QDict *qom_get(QTestState *qts, const char *path, const char *prop)
{
    return qtest_qmp(qts, "{'execute':'qom-get','arguments':{"
                     "'path':%s,'property':%s}}", path, prop);
}

static bool qom_bool(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qom_get(qts, path, prop);
    bool v = qdict_get_bool(r, "return");

    qobject_unref(r);
    return v;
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

/* the camera behind the switch: channel 0 only */
static void test_mux(void)
{
    QTestState *qts = start("");
    static const uint8_t id[2] = { 0x30, 0x0a };
    uint8_t v;

    i2c_rd(qts, MAIN_I2C5, PCA9543, NULL, 0, &v, 1);
    g_assert_cmphex(v & 0x03, ==, 0);               /* no channel */
    g_assert_false(i2c_tx(qts, MAIN_I2C5, OV5640, id, 2, true));

    mux_sel(qts, 0x01);
    g_assert_cmphex(cam_rd(qts, 0x300a), ==, 0x56); /* CHIP_ID */
    g_assert_cmphex(cam_rd(qts, 0x300b), ==, 0x40);

    mux_sel(qts, 0x02);
    g_assert_false(i2c_tx(qts, MAIN_I2C5, OV5640, id, 2, true));

    /* the board's other main_i2c5 parts answer whatever the switch does */
    g_assert_cmphex(rd8(qts, MAIN_I2C5, TCA6424, 0x0c), ==, 0xff);
    mux_sel(qts, 0x01);
    g_assert_cmphex(cam_rd(qts, 0x300a), ==, 0x56);
    qtest_quit(qts);
}

/* the expander, the camera supply behind it, and the fan */
static void test_power(void)
{
    QTestState *qts = start("");

    /* TCA6424 reset: all inputs, output latches high, no inversion */
    g_assert_cmphex(rd8(qts, MAIN_I2C5, TCA6424, 0x0d), ==, 0xff);
    g_assert_cmphex(rd8(qts, MAIN_I2C5, TCA6424, 0x05), ==, 0xff);
    g_assert_cmphex(rd8(qts, MAIN_I2C5, TCA6424, 0x09), ==, 0x00);
    g_assert_cmphex(rd8(qts, MAIN_I2C5, TCA6424, 0x02) & 1, ==, 1); /* PG */

    /* TPS62873 at 0x41: VSET 0x46 = 0.75 V, regulating */
    g_assert_cmphex(rd8(qts, MAIN_I2C5, TPS62873, 0x00), ==, 0x46);
    g_assert_cmphex(rd8(qts, MAIN_I2C5, TPS62873, 0x01), ==, 0x2a);
    g_assert_cmphex(rd8(qts, MAIN_I2C5, TPS62873, 0x02), ==, 0x09);
    g_assert_cmphex(rd8(qts, MAIN_I2C5, TPS62873, 0x04), ==, 0x02);
    g_assert_cmphex(rd8(qts, MAIN_I2C5, TPS62873, 0x04), ==, 0x00);
    g_assert_cmpint(qom_int(qts, CAMPWR, "microvolt"), ==, 750000);
    g_assert_cmpint(qom_int(qts, CAMPWR, "rated-current-ma"), ==, 15000);
    /* DVS ramps at VRAMP 10b, 1.25 mV/us: 50 mV in 40 us */
    wr8(qts, MAIN_I2C5, TPS62873, 0x00, 0x50);
    qtest_clock_step(qts, 100 * 1000);
    g_assert_cmpint(qom_int(qts, CAMPWR, "microvolt"), ==, 800000);
    wr8(qts, MAIN_I2C5, TPS62873, 0x00, 0x46);
    qtest_clock_step(qts, 100 * 1000);

    /* P11 driven low: EN low, the output off, PG low on P20 */
    wr8(qts, MAIN_I2C5, TCA6424, 0x05, 0xfd);
    wr8(qts, MAIN_I2C5, TCA6424, 0x0d, 0xfd);
    g_assert_cmphex(rd8(qts, MAIN_I2C5, TCA6424, 0x02) & 1, ==, 0);
    g_assert_cmpint(qom_int(qts, CAMPWR, "microvolt"), ==, 0);
    g_assert_true(qom_bool(qts, FAN, "powered"));

    /* P11 high again: PG rises once the soft start is over */
    wr8(qts, MAIN_I2C5, TCA6424, 0x05, 0xff);
    qtest_clock_step(qts, 10 * 1000 * 1000);
    g_assert_cmphex(rd8(qts, MAIN_I2C5, TCA6424, 0x02) & 1, ==, 1);
    g_assert_cmpint(qom_int(qts, CAMPWR, "microvolt"), ==, 750000);

    /* P10 driven low: the fan stops */
    wr8(qts, MAIN_I2C5, TCA6424, 0x05, 0xfe);
    wr8(qts, MAIN_I2C5, TCA6424, 0x0d, 0xfc);
    g_assert_false(qom_bool(qts, FAN, "powered"));
    g_assert_cmphex(rd8(qts, MAIN_I2C5, TCA6424, 0x02) & 1, ==, 1);
    qtest_quit(qts);
}

/* the fan's tach on main_gpio0 30: 3600 rpm, 2 pulses a turn, 120 Hz */
static void test_fan(void)
{
    QTestState *qts = start("");
    uint32_t last, edges = 0;

    g_assert_cmpint(qom_int(qts, FAN, "rpm"), ==, 3600);
    g_assert_true(qom_bool(qts, FAN, "powered"));
    last = qtest_readl(qts, GPIO0_IN_DATA0) & TACH_BIT;
    for (int i = 0; i < 100; i++) {
        uint32_t v;

        qtest_clock_step(qts, 1000 * 1000);
        v = qtest_readl(qts, GPIO0_IN_DATA0) & TACH_BIT;
        edges += v != last;
        last = v;
    }
    /* an edge every 4 166 667 ns: 24 in 100 ms, give or take one */
    g_assert_cmpuint(edges, >=, 23);
    g_assert_cmpuint(edges, <=, 25);

    /* unpowered: no edges */
    wr8(qts, MAIN_I2C5, TCA6424, 0x05, 0xfe);
    wr8(qts, MAIN_I2C5, TCA6424, 0x0d, 0xfe);
    last = qtest_readl(qts, GPIO0_IN_DATA0) & TACH_BIT;
    for (int i = 0; i < 20; i++) {
        qtest_clock_step(qts, 1000 * 1000);
        g_assert_cmphex(qtest_readl(qts, GPIO0_IN_DATA0) & TACH_BIT, ==,
                        last);
    }
    qtest_quit(qts);
}

/* the RX6110 on main_i2c4: QEMU's clock, across a new year; its RAM */
static void test_rtc(void)
{
    /* SEC MIN HOUR WEEK(one-hot, Thursday) DAY MONTH YEAR */
    static const uint8_t t0[7] = { 0x58, 0x59, 0x23, 0x10, 0x31, 0x12, 0x26 };
    static const uint8_t t1[7] = { 0x01, 0x00, 0x00, 0x20, 0x01, 0x01, 0x27 };
    static const uint8_t ram[3] = { 0x20, 0x52, 0x69 };
    QTestState *qts = start("-rtc base=2026-12-31T23:59:58,clock=vm");
    uint8_t reg = 0x10, t[7];

    g_assert_cmphex(rd8(qts, MAIN_I2C4, RX6110, 0x1e), ==, 0);  /* FLAG */
    i2c_rd(qts, MAIN_I2C4, RX6110, &reg, 1, t, 7);
    g_assert_cmpmem(t, 7, t0, 7);
    qtest_clock_step(qts, 3 * NANOSECONDS_PER_SECOND);
    i2c_rd(qts, MAIN_I2C4, RX6110, &reg, 1, t, 7);
    g_assert_cmpmem(t, 7, t1, 7);

    g_assert_true(i2c_tx(qts, MAIN_I2C4, RX6110, ram, 3, true));
    i2c_rd(qts, MAIN_I2C4, RX6110, ram, 1, t, 2);
    g_assert_cmpmem(t, 2, ram + 1, 2);

    /* nothing at the camera's addresses on this bus */
    g_assert_false(i2c_tx(qts, MAIN_I2C4, OV5640, ram, 1, true));
    qtest_quit(qts);
}

/* main_spi0 CS 0: the target answers "RICO" over and over */
static void test_spi(void)
{
    QTestState *qts = start("");
    static const uint8_t want[6] = { 0x52, 0x49, 0x43, 0x4f, 0x52, 0x49 };
    uint32_t conf = CHCONF_WL8 | CHCONF_EPOL | CHCONF_IS | CHCONF_DPE1;
    QDict *r;

    qtest_writel(qts, SPI0 + SYSCONFIG, 0x15 | 0x2);
    g_assert_cmphex(qtest_readl(qts, SPI0 + SYSSTATUS), ==, 1);
    qtest_writel(qts, SPI0 + MODULCTRL, 0x1);       /* single, master */
    qtest_writel(qts, SPI0 + CHCONF0, conf | CHCONF_FORCE);
    qtest_writel(qts, SPI0 + CHCTRL0, 1);
    for (int i = 0; i < 6; i++) {
        g_assert_true(qtest_readl(qts, SPI0 + CHSTAT0) & CHSTAT_TXS);
        qtest_writel(qts, SPI0 + TX0, 0xa0 + i);
        g_assert_true(qtest_readl(qts, SPI0 + CHSTAT0) & CHSTAT_RXS);
        g_assert_cmphex(qtest_readl(qts, SPI0 + RX0), ==, want[i]);
    }
    g_assert_true(qtest_readl(qts, SPI0 + CHSTAT0) & CHSTAT_EOT);
    qtest_writel(qts, SPI0 + CHCTRL0, 0);
    qtest_writel(qts, SPI0 + CHCONF0, conf);        /* CS off */

    g_assert_cmpint(qom_int(qts, SPI_TARGET, "transactions"), ==, 1);
    r = qom_get(qts, SPI_TARGET, "last-tx");
    g_assert_cmpstr(qdict_get_str(r, "return"), ==, "a0a1a2a3a4a5");
    qobject_unref(r);
    r = qom_get(qts, SPI_TARGET, "last-rx");
    g_assert_cmpstr(qdict_get_str(r, "return"), ==, "5249434f5249");
    qobject_unref(r);
    qtest_quit(qts);
}

/* OSPI0: the MT35XU01G */
static void test_ospi0(void)
{
    QTestState *qts = start("");
    static const uint8_t want[6] = { 0x2c, 0x5b, 0x1b, 0x10, 0x41, 0x00 };
    uint32_t size;
    uint64_t id;

    qtest_writel(qts, OSPI0 + CMD_CTRL, CMD_OPCODE(RDID) | CMD_RD(6) |
                 CMD_EXEC);
    g_assert_cmphex(qtest_readl(qts, OSPI0 + CMD_CTRL) & CMD_EXEC, ==, 0);
    id = qtest_readl(qts, OSPI0 + CMD_RD_LO) |
         (uint64_t)qtest_readl(qts, OSPI0 + CMD_RD_HI) << 32;
    for (int i = 0; i < 6; i++) {
        g_assert_cmphex((id >> (8 * i)) & 0xff, ==, want[i]);
    }

    /* SFDP by a direct read: 3-byte address, 8 dummy cycles */
    size = qtest_readl(qts, OSPI0 + DEV_SIZE);
    qtest_writel(qts, OSPI0 + DEV_SIZE, (size & ~0xfu) | 2);
    qtest_writel(qts, OSPI0 + DEV_INSTR_RD, RDSFDP | INSTR_DUMMY(8));
    g_assert_cmphex(qtest_readl(qts, OSPI0_DATA), ==, 0x50444653);
    qtest_quit(qts);
}

/* part: TDA4APE6, the GPU cut */
static void test_part(void)
{
    QTestState *qts = start("");
    QDict *r = qom_get(qts, "/machine", "part");

    g_assert_cmpstr(qdict_get_str(r, "return"), ==, "tda4ape6");
    qobject_unref(r);
    g_assert_cmphex(qtest_readl(qts, WKUP_JTAG_USER_ID), ==, 0x2beb0007);
    g_assert_cmphex(qtest_readl(qts, WKUP_DEVICE_FEATURE1), ==, 0x0007003f);
    g_assert_false(has_object(qts, "/machine/soc/gpu"));
    g_assert_true(has_object(qts, "/machine/soc/serdes0"));
    g_assert_true(has_object(qts, "/machine/soc/vpac1"));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j742s2-rico/mux", test_mux);
    qtest_add_func("/j742s2-rico/power", test_power);
    qtest_add_func("/j742s2-rico/fan", test_fan);
    qtest_add_func("/j742s2-rico/rtc", test_rtc);
    qtest_add_func("/j742s2-rico/spi", test_spi);
    qtest_add_func("/j742s2-rico/ospi0", test_ospi0);
    qtest_add_func("/j742s2-rico/part", test_part);
    return g_test_run();
}
