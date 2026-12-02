/*
 * QTest for the am69-sk machine (TI SK-AM69): it starts, and its I2C
 * targets answer through the OMAP I2C (V2) registers as
 * j784s4-board-eeprom-test does: the board ID EEPROM at wkup_i2c0 0x51
 * (64 KiB, TI's K3 records named "AM69-SK"), PMIC-A at 0x48, exp1
 * (TCA6416) at main_i2c0 0x21, exp2 (TCA6408) and the PCA9543 mux at
 * main_i2c1 0x21 and 0x70; the EVM's addresses there (0x50, 0x22) NACK.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define MAIN_I2C0_BASE       0x02000000ULL
#define MAIN_I2C1_BASE       0x02010000ULL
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

#define EEPROM_SIZE     (64 * 1024)

static QTestState *sk_init(void)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off -machine am69-sk");
    static const uint64_t bases[] = {
        MAIN_I2C0_BASE, MAIN_I2C1_BASE, WKUP_I2C0_BASE
    };

    for (int i = 0; i < ARRAY_SIZE(bases); i++) {
        qtest_writew(qts, bases[i] + I2C_V2_SYSC, I2C_SYSC_SRST);
        (void)qtest_readw(qts, bases[i] + I2C_V2_SYSS);
    }
    return qts;
}

/* Returns true if the target acknowledged. */
static bool i2c_tx(QTestState *qts, uint64_t base, uint8_t addr,
                   const uint8_t *b, int n, bool stop)
{
    qtest_writew(qts, base + I2C_V2_SA, addr);
    qtest_writew(qts, base + I2C_V2_CNT, n);
    qtest_writew(qts, base + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_TRX | I2C_CON_STT |
                 (stop ? I2C_CON_STP : 0));
    for (int i = 0; i < n; i++) {
        qtest_writew(qts, base + I2C_V2_DATA, b[i]);
    }
    return !(qtest_readw(qts, base + I2C_V2_IRQSTATUS_RAW) & I2C_STAT_NACK);
}

/* @nb address bytes (big-endian), repeated start, @n bytes read. */
static void i2c_read(QTestState *qts, uint64_t base, uint8_t addr,
                     uint32_t off, int nb, uint8_t *b, int n)
{
    uint8_t a[2] = { nb == 2 ? off >> 8 : off, off & 0xff };

    g_assert_true(i2c_tx(qts, base, addr, a, nb, false));
    qtest_writew(qts, base + I2C_V2_CNT, n);
    qtest_writew(qts, base + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT | I2C_CON_STP);
    for (int i = 0; i < n; i++) {
        b[i] = qtest_readw(qts, base + I2C_V2_DATA) & 0xff;
    }
}

static uint8_t reg_read(QTestState *qts, uint64_t base, uint8_t addr,
                        uint8_t reg)
{
    uint8_t v;

    i2c_read(qts, base, addr, reg, 1, &v, 1);
    return v;
}

static void reg_write(QTestState *qts, uint64_t base, uint8_t addr,
                      uint8_t reg, uint8_t val)
{
    uint8_t b[2] = { reg, val };

    g_assert_true(i2c_tx(qts, base, addr, b, 2, true));
}

static void test_board_eeprom(void)
{
    static const uint8_t head[10] = {
        0xaa, 0x55, 0x33, 0xee, 0x01, 0x0b, 0x01, 0x10, 0x2e, 0x00
    };
    QTestState *qts = sk_init();
    uint8_t b[0x120], z = 0;

    /* the EVM's layout (j784s4-board-eeprom-test), the SK's name */
    i2c_read(qts, WKUP_I2C0_BASE, 0x51, 0, 2, b, sizeof(b));
    g_assert_cmpmem(b, 10, head, 10);
    g_assert_cmpmem(b + 0x0a, 16, "AM69-SK\0\0\0\0\0\0\0\0\0", 16);
    g_assert_cmpmem(b + 0x34, 4, "0001", 4);
    g_assert_cmphex(b[0x38], ==, 0x11);
    g_assert_cmphex(b[0x4c], ==, 0x13);
    g_assert_cmphex(b[0x111], ==, 0xfe);
    g_assert_cmphex(b[0x112], ==, 0xff);
    /* 64 KiB: the last two bytes are erased (the offset is 16 bits) */
    i2c_read(qts, WKUP_I2C0_BASE, 0x51, EEPROM_SIZE - 2, 2, b, 2);
    g_assert_cmphex(b[0], ==, 0xff);
    g_assert_cmphex(b[1], ==, 0xff);
    /* the EVM's 0x50 is not there */
    g_assert_false(i2c_tx(qts, WKUP_I2C0_BASE, 0x50, &z, 1, true));
    qtest_quit(qts);
}

static void test_pmic(void)
{
    QTestState *qts = sk_init();
    uint8_t z = 0;

    g_assert_true(i2c_tx(qts, WKUP_I2C0_BASE, 0x48, &z, 1, true));
    qtest_quit(qts);
}

static void test_exp1_tca6416(void)
{
    QTestState *qts = sk_init();
    uint8_t b[2], z = 0;

    /* reset: outputs high, polarity 0, all inputs (undriven: high) */
    g_assert_cmphex(reg_read(qts, MAIN_I2C0_BASE, 0x21, 6), ==, 0xff);
    g_assert_cmphex(reg_read(qts, MAIN_I2C0_BASE, 0x21, 4), ==, 0x00);
    g_assert_cmphex(reg_read(qts, MAIN_I2C0_BASE, 0x21, 1), ==, 0xff);
    /* port 0 outputs 0x5a: the input register reads the pins */
    reg_write(qts, MAIN_I2C0_BASE, 0x21, 2, 0x5a);
    reg_write(qts, MAIN_I2C0_BASE, 0x21, 6, 0x00);
    g_assert_cmphex(reg_read(qts, MAIN_I2C0_BASE, 0x21, 0), ==, 0x5a);
    /* polarity inverts the input register */
    reg_write(qts, MAIN_I2C0_BASE, 0x21, 4, 0x0f);
    g_assert_cmphex(reg_read(qts, MAIN_I2C0_BASE, 0x21, 0), ==, 0x55);
    /* two bytes from 6: the pointer moves to the pair's other register */
    i2c_read(qts, MAIN_I2C0_BASE, 0x21, 6, 1, b, 2);
    g_assert_cmphex(b[0], ==, 0x00);
    g_assert_cmphex(b[1], ==, 0xff);
    /* the EVM's TCA6424 at 0x22 is not there */
    g_assert_false(i2c_tx(qts, MAIN_I2C0_BASE, 0x22, &z, 1, true));
    qtest_quit(qts);
}

static void test_exp2_tca6408(void)
{
    QTestState *qts = sk_init();
    uint8_t b[2];

    g_assert_cmphex(reg_read(qts, MAIN_I2C1_BASE, 0x21, 3), ==, 0xff);
    g_assert_cmphex(reg_read(qts, MAIN_I2C1_BASE, 0x21, 2), ==, 0x00);
    reg_write(qts, MAIN_I2C1_BASE, 0x21, 1, 0xa5);
    reg_write(qts, MAIN_I2C1_BASE, 0x21, 3, 0xf0);
    /* low nibble driven 0x5, high nibble undriven inputs: 0xf5 */
    g_assert_cmphex(reg_read(qts, MAIN_I2C1_BASE, 0x21, 0), ==, 0xf5);
    /* no pointer step on the TCA6408 */
    i2c_read(qts, MAIN_I2C1_BASE, 0x21, 3, 1, b, 2);
    g_assert_cmphex(b[0], ==, 0xf0);
    g_assert_cmphex(b[1], ==, 0xf0);
    qtest_quit(qts);
}

static void test_cam_mux(void)
{
    QTestState *qts = sk_init();
    uint8_t v = 0x01, r;

    g_assert_true(i2c_tx(qts, MAIN_I2C1_BASE, 0x70, &v, 1, true));
    qtest_writew(qts, MAIN_I2C1_BASE + I2C_V2_SA, 0x70);
    qtest_writew(qts, MAIN_I2C1_BASE + I2C_V2_CNT, 1);
    qtest_writew(qts, MAIN_I2C1_BASE + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT | I2C_CON_STP);
    r = qtest_readw(qts, MAIN_I2C1_BASE + I2C_V2_DATA) & 0xff;
    g_assert_cmphex(r & 0x03, ==, 0x01);

    /*
     * TI SCPS169B §8.6.2: "If multiple bytes are received by the PCA9543A,
     * it saves the last byte received."
     */
    {
        uint8_t m[3] = { 0x01, 0x03, 0x02 };

        g_assert_true(i2c_tx(qts, MAIN_I2C1_BASE, 0x70, m, 3, true));
    }
    qtest_writew(qts, MAIN_I2C1_BASE + I2C_V2_SA, 0x70);
    qtest_writew(qts, MAIN_I2C1_BASE + I2C_V2_CNT, 1);
    qtest_writew(qts, MAIN_I2C1_BASE + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT | I2C_CON_STP);
    r = qtest_readw(qts, MAIN_I2C1_BASE + I2C_V2_DATA) & 0xff;
    g_assert_cmphex(r & 0x03, ==, 0x02);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/am69-sk/board-eeprom", test_board_eeprom);
    qtest_add_func("/am69-sk/pmic", test_pmic);
    qtest_add_func("/am69-sk/exp1-tca6416", test_exp1_tca6416);
    qtest_add_func("/am69-sk/exp2-tca6408", test_exp2_tca6408);
    qtest_add_func("/am69-sk/cam-mux", test_cam_mux);
    return g_test_run();
}
