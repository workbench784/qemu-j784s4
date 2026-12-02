/*
 * Independent tests for the board devices, part 1: the I2C GPIO
 * expanders of the J784S4 EVM.
 *
 * Written from TI's documents only:
 *  - TCA6416A data sheet SCPS194F (sections 8.3.3, 8.3.4, 8.6);
 *  - TCA6424A data sheet SCPS193D (sections 8.5, 8.6);
 *  - TI's device tree k3-j784s4-j742s2-evm-common.dtsi: main_i2c0 holds
 *    exp1 "ti,tca6416" at 0x20 and exp2 "ti,tca6424" at 0x22;
 *  - third reading: Linux drivers/gpio/gpio-pca953x.c.
 *
 *
 * The P-port pins, INT and RESET are reached as a black box through the
 * gpio lists "info qtree" shows on /machine/exp1 and /machine/exp2
 * (unnamed in/out lists = the P port, "reset" in, "int" out).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "board-indep-common.h"

#define BUS      BI2C_MAIN0
#define A16      0x20
#define A24      0x22
#define P16      "/machine/exp1"
#define P24      "/machine/exp2"

/* TCA6416A Table 8-4 */
#define R16_IN0   0
#define R16_IN1   1
#define R16_OUT0  2
#define R16_OUT1  3
#define R16_POL0  4
#define R16_POL1  5
#define R16_CFG0  6
#define R16_CFG1  7
/* TCA6424A Table 8-4 */
#define R24_IN0   0x00
#define R24_OUT0  0x04
#define R24_POL0  0x08
#define R24_CFG0  0x0c
#define R24_AI    0x80

typedef struct Exp {
    const char *name, *path;
    uint8_t addr;
    int nports;
    uint8_t in0, out0, pol0, cfg0;   /* command byte of port 0 */
} Exp;

static const Exp exp16 = { "tca6416", P16, A16, 2,
                           R16_IN0, R16_OUT0, R16_POL0, R16_CFG0 };
static const Exp exp24 = { "tca6424", P24, A24, 3,
                           R24_IN0, R24_OUT0, R24_POL0, R24_CFG0 };

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm -display none");

    bi2c_init(qts, BUS);
    return qts;
}

static int rd(QTestState *qts, const Exp *e, uint8_t cmd)
{
    return bi2c_read(qts, BUS, e->addr, cmd);
}

static void wr(QTestState *qts, const Exp *e, uint8_t cmd, uint8_t v)
{
    g_assert_true(bi2c_write(qts, BUS, e->addr, cmd, v));
}

static void pin(QTestState *qts, const Exp *e, int n, int level)
{
    qtest_set_irq_in(qts, e->path, NULL, n, level);
}

/* ------------------------------------------------------------------ */

/*
 * B-EXP-1.  TCA6416A 8.6.1 Table 8-3 (ADDR low: 0x20), TCA6424A 8.4.1
 * Table 8-3 (ADDR low: 0x22); dts reg = <0x20>, <0x22>.  The other ADDR
 * setting (0x21, 0x23) is not on the bus.
 */
static void test_address(void)
{
    QTestState *qts = start();

    g_assert_true(bi2c_probe(qts, BUS, A16));
    g_assert_true(bi2c_probe(qts, BUS, A24));
    g_assert_false(bi2c_probe(qts, BUS, 0x21));
    g_assert_false(bi2c_probe(qts, BUS, 0x23));
    /* the bus still works after the NACKs */
    g_assert_cmpint(rd(qts, &exp16, R16_CFG0), >=, 0);
    qtest_quit(qts);
}

/*
 * B-EXP-2.  Power-up defaults: TCA6416A Table 8-4 (output 1111 1111,
 * polarity 0000 0000, configuration 1111 1111), TCA6424A Table 8-4 the
 * same for its three ports.
 */
static void test_defaults(gconstpointer data)
{
    const Exp *e = data;
    QTestState *qts = start();

    for (int p = 0; p < e->nports; p++) {
        g_assert_cmphex(rd(qts, e, e->out0 + p), ==, 0xff);
        g_assert_cmphex(rd(qts, e, e->pol0 + p), ==, 0x00);
        g_assert_cmphex(rd(qts, e, e->cfg0 + p), ==, 0xff);
    }
    qtest_quit(qts);
}

/*
 * B-EXP-3.  Output, polarity and configuration registers are read/write
 * bytes, each port its own register (Table 8-4 "Read/write byte").
 */
static void test_rw(gconstpointer data)
{
    const Exp *e = data;
    QTestState *qts = start();
    static const uint8_t pat[] = { 0x00, 0xa5, 0x5a, 0xff, 0x01, 0x80 };

    for (int g = 0; g < 3; g++) {
        uint8_t base = g == 0 ? e->out0 : g == 1 ? e->pol0 : e->cfg0;

        for (size_t k = 0; k < ARRAY_SIZE(pat); k++) {
            for (int p = 0; p < e->nports; p++) {
                wr(qts, e, base + p, pat[k] ^ (p * 0x11));
            }
            for (int p = 0; p < e->nports; p++) {
                g_assert_cmphex(rd(qts, e, base + p), ==,
                                (uint8_t)(pat[k] ^ (p * 0x11)));
            }
        }
    }
    qtest_quit(qts);
}

/*
 * B-EXP-4.  8.6.3 / 8.6.2: the Input Port registers "act only on read
 * operation.  Writes to these registers have no effect"; they "reflect the
 * incoming logic levels of the pins".
 */
static void test_input_follows_pins(gconstpointer data)
{
    const Exp *e = data;
    QTestState *qts = start();

    for (int n = 0; n < e->nports * 8; n++) {
        pin(qts, e, n, 0);
    }
    for (int p = 0; p < e->nports; p++) {
        g_assert_cmphex(rd(qts, e, e->in0 + p), ==, 0x00);
    }
    for (int n = 0; n < e->nports * 8; n++) {
        pin(qts, e, n, 1);
        for (int p = 0; p < e->nports; p++) {
            uint8_t want = p < n / 8 ? 0xff :
                           p > n / 8 ? 0x00 : (uint8_t)((2u << (n % 8)) - 1);
            g_assert_cmphex(rd(qts, e, e->in0 + p), ==, want);
        }
    }
    /* a write to an input register changes nothing */
    pin(qts, e, 3, 0);
    wr(qts, e, e->in0, 0x00);
    g_assert_cmphex(rd(qts, e, e->in0), ==, 0xf7);
    wr(qts, e, e->in0, 0xff);
    g_assert_cmphex(rd(qts, e, e->in0), ==, 0xf7);
    /* and did not land in another register */
    g_assert_cmphex(rd(qts, e, e->out0), ==, 0xff);
    g_assert_cmphex(rd(qts, e, e->cfg0), ==, 0xff);
    qtest_quit(qts);
}

/*
 * B-EXP-5.  Polarity Inversion: "If a bit in these registers is set, the
 * corresponding port pin's polarity is inverted" (input register read).
 */
static void test_polarity(gconstpointer data)
{
    const Exp *e = data;
    QTestState *qts = start();

    for (int n = 0; n < e->nports * 8; n++) {
        pin(qts, e, n, (n & 1));
    }
    for (int p = 0; p < e->nports; p++) {
        g_assert_cmphex(rd(qts, e, e->in0 + p), ==, 0xaa);
        wr(qts, e, e->pol0 + p, 0x0f);
        g_assert_cmphex(rd(qts, e, e->in0 + p), ==, 0xa5);
        wr(qts, e, e->pol0 + p, 0xff);
        g_assert_cmphex(rd(qts, e, e->in0 + p), ==, 0x55);
        wr(qts, e, e->pol0 + p, 0x00);
        g_assert_cmphex(rd(qts, e, e->in0 + p), ==, 0xaa);
    }
    qtest_quit(qts);
}

/*
 * B-EXP-6.  Output Port: "reads from these registers reflect the value that
 * is in the flip-flop controlling the output selection, not the actual pin
 * value"; "Bit values in these registers have no effect on pins defined as
 * inputs".
 */
static void test_output_reg_is_flipflop(gconstpointer data)
{
    const Exp *e = data;
    QTestState *qts = start();

    for (int n = 0; n < 8; n++) {
        pin(qts, e, n, 0);
    }
    g_assert_cmphex(rd(qts, e, e->out0), ==, 0xff);  /* pins low, FF high */
    wr(qts, e, e->out0, 0x3c);
    g_assert_cmphex(rd(qts, e, e->out0), ==, 0x3c);
    g_assert_cmphex(rd(qts, e, e->in0), ==, 0x00);   /* still all inputs */
    qtest_quit(qts);
}

/*
 * B-EXP-7.  8.3.1 I/O port + Configuration register: a pin configured as
 * output is driven with its Output Port bit; the Input Port register
 * "reflect[s] the incoming logic levels of the pins, regardless of whether
 * the pin is defined as an input or an output".
 */
static void test_output_drives_pin(gconstpointer data)
{
    const Exp *e = data;
    QTestState *qts = start();

    qtest_irq_intercept_out(qts, e->path);
    for (int p = 0; p < e->nports; p++) {
        wr(qts, e, e->out0 + p, 0x00);
        wr(qts, e, e->cfg0 + p, 0x00);      /* all outputs, driving 0 */
    }
    for (int p = 0; p < e->nports; p++) {
        wr(qts, e, e->out0 + p, 0xc5);
        for (int b = 0; b < 8; b++) {
            g_assert_cmpint(qtest_get_irq(qts, p * 8 + b), ==,
                            (0xc5 >> b) & 1);
        }
        g_assert_cmphex(rd(qts, e, e->in0 + p), ==, 0xc5);
        wr(qts, e, e->out0 + p, 0x3a);
        for (int b = 0; b < 8; b++) {
            g_assert_cmpint(qtest_get_irq(qts, p * 8 + b), ==,
                            (0x3a >> b) & 1);
        }
        g_assert_cmphex(rd(qts, e, e->in0 + p), ==, 0x3a);
    }
    qtest_quit(qts);
}

/*
 * B-EXP-8.  TCA6416A 8.6.4.1: "After sending data to one register, the next
 * data byte is sent to the other register in the pair ... if the first byte
 * is send to Output Port 1 (register 3), the next byte is stored in Output
 * Port 0 (register 2)."  8.6.4.2: reads alternate in the pair the same way.
 */
static void test_6416_pair(void)
{
    const Exp *e = &exp16;
    QTestState *qts = start();
    uint8_t d[4];

    for (int g = 1; g < 4; g++) {           /* output, polarity, config */
        uint8_t base = g * 2;
        const uint8_t w2[2] = { 0x12, 0x34 };
        const uint8_t w3[3] = { 0x56, 0x78, 0x9a };

        g_assert_true(bi2c_write_n(qts, BUS, e->addr, base, w2, 2));
        g_assert_cmphex(rd(qts, e, base), ==, 0x12);
        g_assert_cmphex(rd(qts, e, base + 1), ==, 0x34);
        /* starting at the upper register wraps to the lower */
        g_assert_true(bi2c_write_n(qts, BUS, e->addr, base + 1, w2, 2));
        g_assert_cmphex(rd(qts, e, base + 1), ==, 0x12);
        g_assert_cmphex(rd(qts, e, base), ==, 0x34);
        /* a third byte overwrites the first register again */
        g_assert_true(bi2c_write_n(qts, BUS, e->addr, base, w3, 3));
        g_assert_cmphex(rd(qts, e, base), ==, 0x9a);
        g_assert_cmphex(rd(qts, e, base + 1), ==, 0x78);
        /* multi-byte read alternates: reg, other, reg, other */
        g_assert_true(bi2c_read_n(qts, BUS, e->addr, base + 1, d, 4));
        g_assert_cmphex(d[0], ==, 0x78);
        g_assert_cmphex(d[1], ==, 0x9a);
        g_assert_cmphex(d[2], ==, 0x78);
        g_assert_cmphex(d[3], ==, 0x9a);
    }
    /* the pair of one group never spills into the next group */
    g_assert_cmphex(rd(qts, e, R16_CFG0), ==, 0x9a);
    g_assert_cmphex(rd(qts, e, R16_POL1), ==, 0x78);
    qtest_quit(qts);
}

/*
 * B-EXP-9.  TCA6424A 8.6.1: "If AI is 1, the 2 least significant bits are
 * automatically incremented after a read or write ... If more than 3 bytes
 * of data are written when AI is 1, previous data in the selected registers
 * will be overwritten.  Reserved registers are skipped"; 8.5.4.1: "if the
 * first byte is send to Output Port 2 (register 6), the next byte is stored
 * in Output Port 0 (register 4)."
 */
static void test_6424_auto_increment(void)
{
    const Exp *e = &exp24;
    QTestState *qts = start();
    uint8_t d[5];

    for (int g = 1; g < 4; g++) {
        uint8_t base = g * 4;
        const uint8_t w3[3] = { 0x11, 0x22, 0x33 };
        const uint8_t w4[4] = { 0x44, 0x55, 0x66, 0x77 };

        g_assert_true(bi2c_write_n(qts, BUS, e->addr, R24_AI | base, w3, 3));
        g_assert_cmphex(rd(qts, e, base), ==, 0x11);
        g_assert_cmphex(rd(qts, e, base + 1), ==, 0x22);
        g_assert_cmphex(rd(qts, e, base + 2), ==, 0x33);
        /* start at port 2: next byte goes to port 0, then port 1 */
        g_assert_true(bi2c_write_n(qts, BUS, e->addr, R24_AI | (base + 2),
                                   w3, 3));
        g_assert_cmphex(rd(qts, e, base + 2), ==, 0x11);
        g_assert_cmphex(rd(qts, e, base), ==, 0x22);
        g_assert_cmphex(rd(qts, e, base + 1), ==, 0x33);
        /* a fourth byte overwrites the first register */
        g_assert_true(bi2c_write_n(qts, BUS, e->addr, R24_AI | base, w4, 4));
        g_assert_cmphex(rd(qts, e, base), ==, 0x77);
        g_assert_cmphex(rd(qts, e, base + 1), ==, 0x55);
        g_assert_cmphex(rd(qts, e, base + 2), ==, 0x66);
        /* reads auto-increment and wrap in the group of three */
        g_assert_true(bi2c_read_n(qts, BUS, e->addr, R24_AI | (base + 1),
                                  d, 5));
        g_assert_cmphex(d[0], ==, 0x55);
        g_assert_cmphex(d[1], ==, 0x66);
        g_assert_cmphex(d[2], ==, 0x77);
        g_assert_cmphex(d[3], ==, 0x55);
        g_assert_cmphex(d[4], ==, 0x66);
    }
    /* nothing spilled from the configuration group into another one */
    g_assert_cmphex(rd(qts, e, R24_POL0 + 2), ==, 0x66);
    qtest_quit(qts);
}

/*
 * B-EXP-10.  TCA6424A 8.6.1: "If AI is 0, the 2 least significant bits are
 * not incremented after data is read or written.  During a read operation,
 * the same register bank is read each time.  During a write operation, data
 * is written to the same register bank each time."
 */
static void test_6424_no_increment(void)
{
    const Exp *e = &exp24;
    QTestState *qts = start();
    const uint8_t w3[3] = { 0x11, 0x22, 0x33 };
    uint8_t d[3];

    g_assert_true(bi2c_write_n(qts, BUS, e->addr, R24_OUT0 + 1, w3, 3));
    g_assert_cmphex(rd(qts, e, R24_OUT0), ==, 0xff);
    g_assert_cmphex(rd(qts, e, R24_OUT0 + 1), ==, 0x33);
    g_assert_cmphex(rd(qts, e, R24_OUT0 + 2), ==, 0xff);
    g_assert_true(bi2c_read_n(qts, BUS, e->addr, R24_OUT0 + 1, d, 3));
    g_assert_cmphex(d[0], ==, 0x33);
    g_assert_cmphex(d[1], ==, 0x33);
    g_assert_cmphex(d[2], ==, 0x33);
    qtest_quit(qts);
}

/*
 * The INT line as the machine shows it.  qtest reports only changes, so one
 * priming round (a pin change and a read of every input port) brings the
 * observed level in step; the idle level is then whatever the line shows
 * with no change pending.  INT is active low (open drain) in TI's text; the
 * cases only require "pending differs from idle".
 */
static void read_all_inputs(QTestState *qts, const Exp *e)
{
    for (int p = 0; p < e->nports; p++) {
        g_assert_cmpint(rd(qts, e, e->in0 + p), >=, 0);
    }
}

static bool int_prime(QTestState *qts, const Exp *e)
{
    qtest_irq_intercept_out_named(qts, e->path, "int");
    for (int n = 0; n < e->nports * 8; n++) {
        pin(qts, e, n, 0);
    }
    read_all_inputs(qts, e);
    pin(qts, e, 0, 1);
    read_all_inputs(qts, e);
    pin(qts, e, 0, 0);
    read_all_inputs(qts, e);
    return qtest_get_irq(qts, 0);
}

/*
 * B-EXP-11.  8.3.3 / 8.5.3: "An interrupt is generated by any rising or
 * falling edge of the port inputs in the input mode ... Resetting the
 * interrupt circuit is achieved when data on the port is changed to the
 * original setting or when data is read from the port that generated the
 * interrupt."
 */
static void test_int_set_and_clear(gconstpointer data)
{
    const Exp *e = data;
    QTestState *qts = start();
    bool idle = int_prime(qts, e);

    for (int n = 0; n < e->nports * 8; n += 5) {
        /* rising edge, cleared by reading the port */
        pin(qts, e, n, 1);
        g_assert_cmpint(qtest_get_irq(qts, 0), !=, idle);
        g_assert_cmphex(rd(qts, e, e->in0 + n / 8), ==, 1u << (n % 8));
        g_assert_cmpint(qtest_get_irq(qts, 0), ==, idle);
        /* falling edge, cleared by reading the port */
        pin(qts, e, n, 0);
        g_assert_cmpint(qtest_get_irq(qts, 0), !=, idle);
        g_assert_cmphex(rd(qts, e, e->in0 + n / 8), ==, 0);
        g_assert_cmpint(qtest_get_irq(qts, 0), ==, idle);
        /* change and back to the original setting: cleared without a read */
        pin(qts, e, n, 1);
        g_assert_cmpint(qtest_get_irq(qts, 0), !=, idle);
        pin(qts, e, n, 0);
        g_assert_cmpint(qtest_get_irq(qts, 0), ==, idle);
    }
    qtest_quit(qts);
}

/*
 * B-EXP-12.  8.3.3: the interrupt is reset by a read "from the port that
 * generated the interrupt": reading another port, or the output/polarity/
 * configuration registers, leaves INT pending.
 */
static void test_int_other_port_keeps(gconstpointer data)
{
    const Exp *e = data;
    QTestState *qts = start();
    bool idle = int_prime(qts, e);

    pin(qts, e, 2, 1);                       /* port 0 changes */
    g_assert_cmpint(qtest_get_irq(qts, 0), !=, idle);
    g_assert_cmpint(rd(qts, e, e->in0 + 1), ==, 0);
    g_assert_cmpint(qtest_get_irq(qts, 0), !=, idle);
    g_assert_cmpint(rd(qts, e, e->out0), ==, 0xff);
    g_assert_cmpint(rd(qts, e, e->pol0), ==, 0);
    g_assert_cmpint(rd(qts, e, e->cfg0), ==, 0xff);
    g_assert_cmpint(qtest_get_irq(qts, 0), !=, idle);
    g_assert_cmpint(rd(qts, e, e->in0), ==, 4);
    g_assert_cmpint(qtest_get_irq(qts, 0), ==, idle);
    qtest_quit(qts);
}

/*
 * B-EXP-13.  8.3.3: "Reading from or writing to another device does not
 * affect the interrupt circuit, and a pin configured as an output cannot
 * cause an interrupt."
 */
static void test_int_output_pin_and_other_device(gconstpointer data)
{
    const Exp *e = data;
    const Exp *other = e == &exp16 ? &exp24 : &exp16;
    QTestState *qts = start();
    bool idle = int_prime(qts, e);

    /* pin 1 an output: its output bit toggling raises nothing */
    wr(qts, e, e->cfg0, 0xfd);
    read_all_inputs(qts, e);
    g_assert_cmpint(qtest_get_irq(qts, 0), ==, idle);
    wr(qts, e, e->out0, 0xfd);
    g_assert_cmpint(qtest_get_irq(qts, 0), ==, idle);
    wr(qts, e, e->out0, 0xff);
    g_assert_cmpint(qtest_get_irq(qts, 0), ==, idle);
    /* an input pin change is pending across traffic to the other chip */
    pin(qts, e, 4, 1);
    g_assert_cmpint(qtest_get_irq(qts, 0), !=, idle);
    for (int p = 0; p < other->nports; p++) {
        g_assert_cmpint(rd(qts, other, other->in0 + p), >=, 0);
    }
    wr(qts, other, other->pol0, 0x00);
    g_assert_cmpint(qtest_get_irq(qts, 0), !=, idle);
    read_all_inputs(qts, e);
    g_assert_cmpint(qtest_get_irq(qts, 0), ==, idle);
    qtest_quit(qts);
}

/*
 * B-EXP-14.  8.3.3: "Each change of the I/Os after resetting is detected
 * and is transmitted as INT": two pins changed, one restored: still pending
 * until the second is restored or the port is read.
 */
static void test_int_two_pins(gconstpointer data)
{
    const Exp *e = data;
    QTestState *qts = start();
    bool idle = int_prime(qts, e);

    pin(qts, e, 0, 1);
    pin(qts, e, 9, 1);
    g_assert_cmpint(qtest_get_irq(qts, 0), !=, idle);
    pin(qts, e, 0, 0);
    g_assert_cmpint(qtest_get_irq(qts, 0), !=, idle);
    pin(qts, e, 9, 0);
    g_assert_cmpint(qtest_get_irq(qts, 0), ==, idle);
    /* two ports pending: reading one clears only its own */
    pin(qts, e, 0, 1);
    pin(qts, e, 9, 1);
    g_assert_cmpint(rd(qts, e, e->in0), ==, 1);
    g_assert_cmpint(qtest_get_irq(qts, 0), !=, idle);
    g_assert_cmpint(rd(qts, e, e->in0 + 1), ==, 2);
    g_assert_cmpint(qtest_get_irq(qts, 0), ==, idle);
    qtest_quit(qts);
}

/*
 * B-EXP-15.  8.3.4 Reset Input: "The TCA6416A registers and I2C/SMBus state
 * machine are changed to their default state once RESET is low (0).  When
 * RESET is high (1), the I/O levels at the P port can be changed externally
 * or through the controller."  TCA6424A 8.5.2 the same.
 */
static void test_reset_pin(gconstpointer data)
{
    const Exp *e = data;
    QTestState *qts = start();

    qtest_irq_intercept_out(qts, e->path);
    for (int p = 0; p < e->nports; p++) {
        wr(qts, e, e->out0 + p, 0x00);
        wr(qts, e, e->pol0 + p, 0x5a);
        wr(qts, e, e->cfg0 + p, 0x00);
    }
    g_assert_cmpint(qtest_get_irq(qts, 0), ==, 0);
    qtest_set_irq_in(qts, e->path, "reset", 0, 1);
    qtest_set_irq_in(qts, e->path, "reset", 0, 0);   /* RESET low */
    qtest_clock_step(qts, 1000);
    qtest_set_irq_in(qts, e->path, "reset", 0, 1);   /* released */
    for (int p = 0; p < e->nports; p++) {
        g_assert_cmphex(rd(qts, e, e->out0 + p), ==, 0xff);
        g_assert_cmphex(rd(qts, e, e->pol0 + p), ==, 0x00);
        g_assert_cmphex(rd(qts, e, e->cfg0 + p), ==, 0xff);
    }
    /* released: the controller can change the port again */
    wr(qts, e, e->out0, 0x0f);
    wr(qts, e, e->cfg0, 0x00);
    g_assert_cmphex(rd(qts, e, e->out0), ==, 0x0f);
    g_assert_cmphex(rd(qts, e, e->in0), ==, 0x0f);
    g_assert_cmpint(qtest_get_irq(qts, 0), ==, 1);
    g_assert_cmpint(qtest_get_irq(qts, 4), ==, 0);
    qtest_quit(qts);
}

/*
 * B-EXP-16.  8.3.4: while RESET is held low the registers stay at their
 * defaults (the device is held in reset): a write during reset is lost.
 * HW-VERIFY(board): a write sent while RESET is low is lost; TI: 8.3.4
 * says the registers "are changed to their default state once RESET is
 * low", silent on bus traffic during reset; check: hold the expander's
 * RESET low on the EVM, write a polarity register, release, read it.
 */
static void test_reset_held(gconstpointer data)
{
    const Exp *e = data;
    QTestState *qts = start();

    qtest_set_irq_in(qts, e->path, "reset", 0, 1);
    wr(qts, e, e->pol0, 0x33);
    qtest_set_irq_in(qts, e->path, "reset", 0, 0);
    /* the write may or may not be acknowledged; it must not stick */
    bi2c_write(qts, BUS, e->addr, e->pol0, 0x77);
    qtest_set_irq_in(qts, e->path, "reset", 0, 1);
    g_assert_cmphex(rd(qts, e, e->pol0), ==, 0x00);
    qtest_quit(qts);
}

/*
 * B-EXP-17.  A system reset is a power-up for the board devices
 * (8.5.1 Power-On Reset: registers and state machine initialise to their
 * default states).
 */
static void test_system_reset(gconstpointer data)
{
    const Exp *e = data;
    QTestState *qts = start();

    wr(qts, e, e->out0, 0x12);
    wr(qts, e, e->pol0, 0x34);
    wr(qts, e, e->cfg0, 0x56);
    qtest_system_reset(qts);
    bi2c_init(qts, BUS);
    g_assert_cmphex(rd(qts, e, e->out0), ==, 0xff);
    g_assert_cmphex(rd(qts, e, e->pol0), ==, 0x00);
    g_assert_cmphex(rd(qts, e, e->cfg0), ==, 0xff);
    qtest_quit(qts);
}

/*
 * B-EXP-18.  TI's dts hogs: exp1 P12 (AUDIO_MUX_SEL) output-low, exp2 P13
 * and P15 output-high: the sequence gpio-pca953x.c performs (output
 * register first, then direction) leaves the pins driven as hogged.
 */
static void test_dts_hogs(void)
{
    QTestState *qts = start();

    /* exp1 P12: port 1 bit 4, low (pca953x_gpio_direction_output) */
    wr(qts, &exp16, R16_OUT1, 0xff & ~0x10);
    wr(qts, &exp16, R16_CFG1, 0xff & ~0x10);
    g_assert_cmphex(rd(qts, &exp16, R16_IN1) & 0x10, ==, 0x00);
    /* exp2 P13, P15: port 1 bits 5 and 7, high */
    wr(qts, &exp24, R24_OUT0 + 1, 0xff);
    wr(qts, &exp24, R24_CFG0 + 1, 0xff & ~0xa0);
    g_assert_cmphex(rd(qts, &exp24, R24_IN0 + 1) & 0xa0, ==, 0xa0);
    qtest_quit(qts);
}

#define ADD2(name, fn) do {                                              \
        qtest_add_data_func("/board-indep/exp/tca6416/" name, &exp16, fn); \
        qtest_add_data_func("/board-indep/exp/tca6424/" name, &exp24, fn); \
    } while (0)

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/board-indep/exp/address", test_address);
    ADD2("defaults", test_defaults);
    ADD2("rw", test_rw);
    ADD2("input-follows-pins", test_input_follows_pins);
    ADD2("polarity", test_polarity);
    ADD2("output-reg-is-flipflop", test_output_reg_is_flipflop);
    ADD2("output-drives-pin", test_output_drives_pin);
    qtest_add_func("/board-indep/exp/tca6416/pair", test_6416_pair);
    qtest_add_func("/board-indep/exp/tca6424/auto-increment",
                   test_6424_auto_increment);
    qtest_add_func("/board-indep/exp/tca6424/no-increment",
                   test_6424_no_increment);
    ADD2("int-set-and-clear", test_int_set_and_clear);
    ADD2("int-other-port-keeps", test_int_other_port_keeps);
    ADD2("int-output-pin-and-other-device",
         test_int_output_pin_and_other_device);
    ADD2("int-two-pins", test_int_two_pins);
    ADD2("reset-pin", test_reset_pin);
    ADD2("reset-held", test_reset_held);
    ADD2("system-reset", test_system_reset);
    qtest_add_func("/board-indep/exp/dts-hogs", test_dts_hogs);
    return g_test_run();
}
