/*
 * QTest for the TCA6424 I/O expander (exp2) on the j784s4-evm machine,
 * reached through main_i2c0's OMAP I2C (V2) registers as Linux does.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define I2C0_BASE            0x02000000ULL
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

#define EXP2_ADDR       0x22
#define EXP2_PATH       "/machine/exp2"
#define AI              0x80

static QTestState *exp2_init(void)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off -machine j784s4-evm");

    qtest_writew(qts, I2C0_BASE + I2C_V2_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, I2C0_BASE + I2C_V2_SYSS);
    return qts;
}

static void exp2_tx(QTestState *qts, const uint8_t *b, int n, bool stop)
{
    qtest_writew(qts, I2C0_BASE + I2C_V2_SA, EXP2_ADDR);
    qtest_writew(qts, I2C0_BASE + I2C_V2_CNT, n);
    qtest_writew(qts, I2C0_BASE + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_TRX | I2C_CON_STT |
                 (stop ? I2C_CON_STP : 0));
    for (int i = 0; i < n; i++) {
        qtest_writew(qts, I2C0_BASE + I2C_V2_DATA, b[i]);
    }
    g_assert_cmphex(qtest_readw(qts, I2C0_BASE + I2C_V2_IRQSTATUS_RAW) &
                    I2C_STAT_NACK, ==, 0);
}

/* Command byte, repeated start, n bytes read (as regmap_bulk_read). */
static void exp2_read(QTestState *qts, uint8_t cmd, uint8_t *b, int n)
{
    exp2_tx(qts, &cmd, 1, false);
    qtest_writew(qts, I2C0_BASE + I2C_V2_CNT, n);
    qtest_writew(qts, I2C0_BASE + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT | I2C_CON_STP);
    for (int i = 0; i < n; i++) {
        b[i] = qtest_readw(qts, I2C0_BASE + I2C_V2_DATA) & 0xff;
    }
}

static uint32_t exp2_read3(QTestState *qts, uint8_t cmd)
{
    uint8_t b[3];

    exp2_read(qts, cmd, b, 3);
    return b[0] | (b[1] << 8) | (b[2] << 16);
}

static void exp2_write3(QTestState *qts, uint8_t cmd, uint32_t v)
{
    uint8_t b[4] = { cmd, v & 0xff, (v >> 8) & 0xff, (v >> 16) & 0xff };

    exp2_tx(qts, b, 4, true);
}

/* Reset values and the register map (input, output, polarity, config). */
static void test_reset_map(void)
{
    QTestState *qts = exp2_init();

    g_assert_cmphex(exp2_read3(qts, AI | 0x00), ==, 0xffffff);
    g_assert_cmphex(exp2_read3(qts, AI | 0x04), ==, 0xffffff);
    g_assert_cmphex(exp2_read3(qts, AI | 0x08), ==, 0x000000);
    g_assert_cmphex(exp2_read3(qts, AI | 0x0c), ==, 0xffffff);

    exp2_write3(qts, AI | 0x04, 0x563412);
    exp2_write3(qts, AI | 0x08, 0x0000f0);
    exp2_write3(qts, AI | 0x0c, 0x00ff0f);
    g_assert_cmphex(exp2_read3(qts, AI | 0x04), ==, 0x563412);
    g_assert_cmphex(exp2_read3(qts, AI | 0x08), ==, 0x0000f0);
    g_assert_cmphex(exp2_read3(qts, AI | 0x0c), ==, 0x00ff0f);
    qtest_quit(qts);
}

/*
 * AI steps bits 1:0 within the 3-register bank, bits 3:2 fixed (SCPS193D
 * §8.6.1); a fourth byte overwrites the bank's first register; without
 * AI the pointer stays.
 */
static void test_auto_increment(void)
{
    QTestState *qts = exp2_init();
    uint8_t cmd5[] = { 0x05, 0xaa, 0xbb };
    uint8_t b[4];

    exp2_write3(qts, AI | 0x04, 0x563412);
    exp2_tx(qts, cmd5, 3, true);
    g_assert_cmphex(exp2_read3(qts, AI | 0x04), ==, 0x56bb12);
    exp2_read(qts, 0x05, b, 2);
    g_assert_cmphex(b[0], ==, 0xbb);
    g_assert_cmphex(b[1], ==, 0xbb);

    /* config2 (0x0e), then config0 (0x0c) and config1 (0x0d) */
    exp2_write3(qts, AI | 0x0c, 0x7f80ff);
    exp2_read(qts, AI | 0x0e, b, 4);
    g_assert_cmphex(b[0], ==, 0x7f);
    g_assert_cmphex(b[1], ==, 0xff);
    g_assert_cmphex(b[2], ==, 0x80);
    g_assert_cmphex(b[3], ==, 0x7f);

    /* Four bytes from output0: 0x04, 0x05, 0x06, then 0x04 again. */
    {
        uint8_t w5[] = { AI | 0x04, 0x11, 0x22, 0x33, 0x44 };

        exp2_tx(qts, w5, 5, true);
    }
    g_assert_cmphex(exp2_read3(qts, AI | 0x04), ==, 0x332244);
    /* Polarity untouched by the burst. */
    g_assert_cmphex(exp2_read3(qts, AI | 0x08), ==, 0x000000);
    qtest_quit(qts);
}

/* Inputs read the pin XOR polarity; output pins read their output bit. */
static void test_polarity_inputs(void)
{
    QTestState *qts = exp2_init();

    exp2_write3(qts, AI | 0x04, 0x00005a);
    exp2_write3(qts, AI | 0x0c, 0xffff00);
    g_assert_cmphex(exp2_read3(qts, AI | 0x00), ==, 0xffff5a);
    exp2_write3(qts, AI | 0x08, 0x0000ff);
    g_assert_cmphex(exp2_read3(qts, AI | 0x00), ==, 0xffffa5);

    /* An input pin follows its GPIO input line (line 21, USER_INPUT1). */
    qtest_set_irq_in(qts, EXP2_PATH, NULL, 21, 0);
    g_assert_cmphex(exp2_read3(qts, AI | 0x00), ==, 0xdfffa5);
    exp2_write3(qts, AI | 0x08, 0x200000);
    g_assert_cmphex(exp2_read3(qts, AI | 0x00), ==, 0xffff5a);
    qtest_quit(qts);
}

/* Output pins drive the GPIO output lines; inputs give the pin level. */
static void test_output_lines(void)
{
    QTestState *qts = exp2_init();

    qtest_irq_intercept_out(qts, EXP2_PATH);
    exp2_write3(qts, AI | 0x04, 0x000000);
    exp2_write3(qts, AI | 0x0c, 0x00ffff);
    g_assert_false(qtest_get_irq(qts, 16));
    g_assert_false(qtest_get_irq(qts, 17));

    /* Line 17 (ENET1_EXP_RESETZ, the MDIO reset-gpios) high. */
    exp2_write3(qts, AI | 0x04, 0x020000);
    g_assert_true(qtest_get_irq(qts, 17));
    g_assert_false(qtest_get_irq(qts, 16));

    /* Back to inputs: the undriven pins read high. */
    exp2_write3(qts, AI | 0x0c, 0xffffff);
    g_assert_true(qtest_get_irq(qts, 16));
    qtest_quit(qts);
}

/* A read of a reserved register gives 0 and one guest-error line. */
static void test_reserved_read_logged(void)
{
    g_autofree char *dir = g_dir_make_tmp("tca6424-XXXXXX", NULL);
    g_autofree char *log = g_strdup_printf("%s/qemu.log", dir);
    g_autofree char *args = g_strdup_printf("-global ti-k3-i2c.bus-timing=off -machine j784s4-evm "
                                            "-d guest_errors -D %s", log);
    g_autofree char *text = NULL;
    QTestState *qts;
    uint8_t b;
    const char *p;
    int n = 0;

    g_assert(dir);
    qts = qtest_init(args);
    qtest_writew(qts, I2C0_BASE + I2C_V2_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, I2C0_BASE + I2C_V2_SYSS);
    exp2_read(qts, 0x07, &b, 1);
    g_assert_cmphex(b, ==, 0);
    qtest_quit(qts);

    g_assert_true(g_file_get_contents(log, &text, NULL, NULL));
    for (p = text; (p = strstr(p, "read of reserved register 0x07")); p++) {
        n++;
    }
    g_assert_cmpint(n, ==, 1);
    unlink(log);
    g_assert_cmpint(rmdir(dir), ==, 0);
}

/*
 * The EVM's four expanders at 0x20 (TI 11.02.18 and mainline
 * k3-j784s4-j742s2-evm-common.dtsi): exp1 TCA6416 on main_i2c0, exp3-5
 * TCA6408 on main_i2c3-5. Each ACKs and reads its configuration register
 * 0xff (all inputs, SCPS194F / SCPS192E DEFAULT rows); a write to the
 * output register reads back. main_i2c1 has nothing at 0x20: NACK.
 */
static uint32_t bus_xfer(QTestState *qts, uint64_t base, const uint8_t *w,
                         int nw, uint8_t *r, int nr)
{
    uint32_t nack;

    qtest_writew(qts, base + I2C_V2_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, base + I2C_V2_SYSS);
    qtest_writew(qts, base + I2C_V2_SA, 0x20);
    qtest_writew(qts, base + I2C_V2_CNT, nw);
    qtest_writew(qts, base + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_TRX | I2C_CON_STT |
                 (nr ? 0 : I2C_CON_STP));
    for (int i = 0; i < nw; i++) {
        qtest_writew(qts, base + I2C_V2_DATA, w[i]);
    }
    nack = qtest_readw(qts, base + I2C_V2_IRQSTATUS_RAW) & I2C_STAT_NACK;
    if (nack || !nr) {
        return nack;
    }
    qtest_writew(qts, base + I2C_V2_CNT, nr);
    qtest_writew(qts, base + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT | I2C_CON_STP);
    for (int i = 0; i < nr; i++) {
        r[i] = qtest_readw(qts, base + I2C_V2_DATA) & 0xff;
    }
    return 0;
}

static void test_evm_exp20(void)
{
    static const struct {
        int bus;
        uint8_t config, output;
        const char *path;
    } e[] = {
        { 0, 0x06, 0x02, "/machine/exp1" }, { 3, 0x03, 0x01, "/machine/exp3" },
        { 4, 0x03, 0x01, "/machine/exp4" }, { 5, 0x03, 0x01, "/machine/exp5" },
    };
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off -machine j784s4-evm");
    uint8_t v = 0;

    for (int i = 0; i < ARRAY_SIZE(e); i++) {
        uint64_t base = I2C0_BASE + e[i].bus * 0x10000ULL;
        uint8_t wr[2] = { e[i].output, 0x5a };

        g_assert(qtest_qom_get_bool(qts, e[i].path, "realized"));
        g_assert_cmphex(bus_xfer(qts, base, &e[i].config, 1, &v, 1), ==, 0);
        g_assert_cmphex(v, ==, 0xff);
        g_assert_cmphex(bus_xfer(qts, base, &e[i].output, 1, &v, 1), ==, 0);
        g_assert_cmphex(v, ==, 0xff);
        g_assert_cmphex(bus_xfer(qts, base, wr, 2, NULL, 0), ==, 0);
        g_assert_cmphex(bus_xfer(qts, base, &e[i].output, 1, &v, 1), ==, 0);
        g_assert_cmphex(v, ==, 0x5a);
    }
    g_assert_cmphex(bus_xfer(qts, I2C0_BASE + 0x10000, &e[0].config, 1,
                             &v, 1), !=, 0);
    qtest_quit(qts);
}

/*
 * TCA6424A 8.5.3 INT: an input pin's edge against the inputs as last read
 * asserts INT (low); the pin returning, or reading its port, releases it.
 * 8.5.2 RESET low: the registers at their defaults, writes ignored.
 */
static void test_int_reset(void)
{
    QTestState *qts = exp2_init();

    qtest_irq_intercept_out_named(qts, EXP2_PATH, "int");
    (void)exp2_read3(qts, AI | 0x00);
    qtest_set_irq_in(qts, EXP2_PATH, NULL, 3, 0);           /* P03 low */
    g_assert_false(qtest_get_irq(qts, 0));                  /* asserted */
    qtest_set_irq_in(qts, EXP2_PATH, NULL, 3, 1);           /* returns */
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_set_irq_in(qts, EXP2_PATH, NULL, 9, 0);           /* P11 low */
    g_assert_false(qtest_get_irq(qts, 0));
    (void)exp2_read3(qts, AI | 0x00);                       /* read: clear */
    g_assert_true(qtest_get_irq(qts, 0));
    exp2_write3(qts, AI | 0x0c, 0xfffffe);                  /* P00 output */
    qtest_set_irq_in(qts, EXP2_PATH, NULL, 0, 0);           /* not an input */
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_set_irq_in(qts, EXP2_PATH, "reset", 0, 0);
    g_assert_cmphex(exp2_read3(qts, AI | 0x0c), ==, 0xffffff);
    exp2_write3(qts, AI | 0x0c, 0x000000);                  /* ignored */
    g_assert_cmphex(exp2_read3(qts, AI | 0x0c), ==, 0xffffff);
    qtest_set_irq_in(qts, EXP2_PATH, "reset", 0, 1);
    exp2_write3(qts, AI | 0x0c, 0x00ff00);
    g_assert_cmphex(exp2_read3(qts, AI | 0x0c), ==, 0x00ff00);
    qtest_quit(qts);
}

/* TCA6416A / TCA6408A INT the same (exp1, exp3 on the EVM) */
static void test_int_6416(void)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off -machine j784s4-evm");
    uint8_t in = 0x00, v;

    qtest_irq_intercept_out_named(qts, "/machine/exp3", "int");
    qtest_set_irq_in(qts, "/machine/exp3", NULL, 5, 0);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(bus_xfer(qts, I2C0_BASE + 3 * 0x10000ULL, &in, 1, &v, 1),
                    ==, 0);
    g_assert_cmphex(v, ==, 0xdf);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/tca6424/reset-map", test_reset_map);
    qtest_add_func("/tca6424/evm-exp20", test_evm_exp20);
    qtest_add_func("/tca6424/int-reset", test_int_reset);
    qtest_add_func("/tca6424/int-6416", test_int_6416);
    qtest_add_func("/tca6424/auto-increment", test_auto_increment);
    qtest_add_func("/tca6424/polarity-inputs", test_polarity_inputs);
    qtest_add_func("/tca6424/output-lines", test_output_lines);
    qtest_add_func("/tca6424/reserved-read-logged",
                   test_reserved_read_logged);
    return g_test_run();
}
