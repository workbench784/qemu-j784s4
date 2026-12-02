/*
 * QTest: J784S4 McSPI functions as the initiator (ti-mcspi), against TI
 * TRM SPRUJ52E 12.1.5: word lengths 4-32, the data lines (IS, DPE0/1),
 * start bit, multi-channel and 3-pin selects, the scheduling rules
 * (Rule 3, TURBO, transmit-only, receive-only), the FIFO (both ways, AEL
 * and AFL requests, WCNT with EOW, halt and index read-back, TXFFE and
 * TXFFF, MOA, FDAA with DAFTX/DAFRX, two channels asking for it), the
 * DMA request lines, system test mode and the interrupt's R5 VIM inputs.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define SPI0            0x02100000ULL   /* main_spi0 */

#define SYSCONFIG       0x110
#define IRQSTATUS       0x118
#define IRQENABLE       0x11c
#define SYST            0x124
#define MODULCTRL       0x128
#define CHCONF(n)       (0x12c + 0x14 * (n))
#define CHSTAT(n)       (0x130 + 0x14 * (n))
#define CHCTRL(n)       (0x134 + 0x14 * (n))
#define TX(n)           (0x138 + 0x14 * (n))
#define RX(n)           (0x13c + 0x14 * (n))
#define XFERLEVEL       0x17c
#define DAFTX           0x180
#define DAFRX           0x1a0

#define MOD_SINGLE      (1u << 0)
#define MOD_PIN34       (1u << 1)
#define MOD_MS          (1u << 2)
#define MOD_SYSTEST     (1u << 3)
#define MOD_MOA         (1u << 7)
#define MOD_FDAA        (1u << 8)

#define WL(b)           (((b) - 1) << 7)
#define EPOL            (1u << 6)
#define RX_ONLY         (1u << 12)
#define TX_ONLY         (2u << 12)
#define DMAW            (1u << 14)
#define DMAR            (1u << 15)
#define DPE0            (1u << 16)
#define DPE1            (1u << 17)
#define IS              (1u << 18)
#define TURBO           (1u << 19)
#define FORCE           (1u << 20)
#define SBE             (1u << 23)
#define SBPOL           (1u << 24)
#define FFEW            (1u << 27)
#define FFER            (1u << 28)
#define PINS            (IS | DPE1)     /* D0 out, D1 in: Linux's default */

#define RXS             (1u << 0)
#define TXS             (1u << 1)
#define EOT             (1u << 2)
#define TXFFE           (1u << 3)
#define TXFFF           (1u << 4)
#define RXFFE           (1u << 5)
#define RXFFF           (1u << 6)

#define I_TX_EMPTY(n)   (1u << (4 * (n)))
#define I_RX_FULL(n)    (1u << (4 * (n) + 2))
#define I_EOW           (1u << 17)

#define L0              "/machine/peripheral/l0"
#define L1              "/machine/peripheral/l1"

static uint32_t rd(QTestState *qts, uint32_t off)
{
    return qtest_readl(qts, SPI0 + off);
}

static void wr(QTestState *qts, uint32_t off, uint32_t v)
{
    qtest_writel(qts, SPI0 + off, v);
}

static char *qom_str(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", path, prop);
    char *s = g_strdup(qdict_get_str(r, "return"));

    qobject_unref(r);
    return s;
}

static int64_t qom_int(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", path, prop);
    int64_t v = qdict_get_int(r, "return");

    qobject_unref(r);
    return v;
}

static void assert_last_tx(QTestState *qts, const char *path, const char *hex)
{
    g_autofree char *s = qom_str(qts, path, "last-tx");

    g_assert_cmpstr(s, ==, hex);
}

static QTestState *start(const char *pattern0, const char *pattern1)
{
    QTestState *qts = qtest_initf(
        "-machine j784s4-evm -global ti-mcspi.bit-timing=off "
        "-device spi-logger,id=l0,bus=main_spi0,cs=0,pattern=%s "
        "-device spi-logger,id=l1,bus=main_spi0,cs=1,pattern=%s",
        pattern0, pattern1);

    wr(qts, SYSCONFIG, 0x15 | 0x2);
    wr(qts, MODULCTRL, MOD_SINGLE);
    return qts;
}

/* One full-duplex word on channel ch, select by FORCE around it. */
static uint32_t word(QTestState *qts, int ch, uint32_t conf, uint32_t tx)
{
    uint32_t rx;

    wr(qts, CHCONF(ch), conf | FORCE);
    wr(qts, CHCTRL(ch), 1);
    g_assert_true(rd(qts, CHSTAT(ch)) & TXS);
    wr(qts, TX(ch), tx);
    g_assert_true(rd(qts, CHSTAT(ch)) & EOT);
    g_assert_true(rd(qts, CHSTAT(ch)) & RXS);
    rx = rd(qts, RX(ch));
    wr(qts, CHCTRL(ch), 0);
    wr(qts, CHCONF(ch), conf);
    return rx;
}

/* Word lengths 4-32 (WL 3-31): ceil(bits / 8) bytes, MSB first. */
static void test_word_lengths(void)
{
    QTestState *qts = start("a1b2c3d4", "ff");
    static const struct {
        unsigned bits;
        uint32_t tx, rx;
        const char *bus;
    } c[] = {
        { 4,  0xf,        0x1,        "0f" },
        { 7,  0x7f,       0x21,       "7f" },
        { 8,  0x5a,       0xa1,       "5a" },
        { 9,  0x1ff,      0x1b2,      "01ff" },
        { 12, 0xabc,      0x1b2,      "0abc" },
        { 16, 0xbeef,     0xa1b2,     "beef" },
        { 17, 0x1abcd,    0x1b2c3,    "01abcd" },
        { 24, 0x123456,   0xa1b2c3,   "123456" },
        { 25, 0x1234567,  0x1b2c3d4,  "01234567" },
        { 32, 0xdeadbeef, 0xa1b2c3d4, "deadbeef" },
    };

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        uint32_t rx = word(qts, 0, WL(c[i].bits) | EPOL | PINS, c[i].tx);

        g_assert_cmphex(rx, ==, c[i].rx);
        assert_last_tx(qts, L0, c[i].bus);
    }
    /* bits above WL are not sent */
    g_assert_cmphex(word(qts, 0, WL(8) | EPOL | PINS, 0x1234), ==, 0xa1);
    assert_last_tx(qts, L0, "34");
    qtest_quit(qts);
}

/* CHCONF.IS, DPE0, DPE1: which line sends and which receives. */
static void test_data_lines(void)
{
    QTestState *qts = start("a1", "ff");
    uint32_t base = WL(8) | EPOL;

    /* D0 out, D1 in */
    g_assert_cmphex(word(qts, 0, base | IS | DPE1, 0x5c), ==, 0xa1);
    assert_last_tx(qts, L0, "5c");
    /* D1 out, D0 in: the same on QEMU's two-line bus */
    g_assert_cmphex(word(qts, 0, base | DPE0, 0x5d), ==, 0xa1);
    assert_last_tx(qts, L0, "5d");
    /* no line transmits: 0 goes out, the target's word comes in */
    g_assert_cmphex(word(qts, 0, base | IS | DPE0 | DPE1, 0x5e), ==, 0xa1);
    assert_last_tx(qts, L0, "00");
    /* receiving on the line it drives: its own word (one wire) */
    g_assert_cmphex(word(qts, 0, base | DPE1, 0x5f), ==, 0x5f);
    assert_last_tx(qts, L0, "5f");
    g_assert_cmphex(word(qts, 0, base | IS | DPE0, 0x60), ==, 0x60);
    qtest_quit(qts);
}

/* CHCONF.SBE / SBPOL: the start bit above the word. */
static void test_start_bit(void)
{
    QTestState *qts = start("a1b2", "ff");

    g_assert_cmphex(word(qts, 0, WL(8) | EPOL | PINS | SBE | SBPOL, 0x5a),
                    ==, 0xb2);
    assert_last_tx(qts, L0, "015a");
    g_assert_cmphex(word(qts, 0, WL(8) | EPOL | PINS | SBE, 0x5a), ==, 0xb2);
    assert_last_tx(qts, L0, "005a");
    g_assert_cmphex(word(qts, 0, WL(12) | EPOL | PINS | SBE | SBPOL, 0xabc),
                    ==, 0x1b2);
    assert_last_tx(qts, L0, "1abc");
    qtest_quit(qts);
}

/*
 * Selects: multi-channel mode puts each word in its own select (SPIEN
 * generated per word); 3-pin mode selects the enabled channel's target
 * for as long as it is enabled (the model's choice).
 */
static void test_selects(void)
{
    QTestState *qts = start("11", "22");
    uint32_t conf = WL(8) | EPOL | PINS;

    wr(qts, MODULCTRL, 0);                      /* multi-channel */
    wr(qts, CHCONF(0), conf);
    wr(qts, CHCONF(1), conf);
    wr(qts, CHCTRL(0), 1);
    wr(qts, CHCTRL(1), 1);
    for (int i = 0; i < 3; i++) {
        wr(qts, TX(0), 0x30 + i);
        g_assert_cmphex(rd(qts, RX(0)), ==, 0x11);
    }
    g_assert_cmpint(qom_int(qts, L0, "transactions"), ==, 3);
    g_assert_cmpint(qom_int(qts, L1, "transactions"), ==, 0);
    wr(qts, TX(1), 0x40);
    g_assert_cmphex(rd(qts, RX(1)), ==, 0x22);
    g_assert_cmpint(qom_int(qts, L1, "transactions"), ==, 1);
    assert_last_tx(qts, L0, "32");
    wr(qts, CHCTRL(0), 0);
    wr(qts, CHCTRL(1), 0);

    /* FORCE has no effect in multi-channel mode */
    wr(qts, CHCONF(0), conf | FORCE);
    wr(qts, CHCTRL(0), 1);
    wr(qts, TX(0), 0x50);
    (void)rd(qts, RX(0));
    wr(qts, TX(0), 0x51);
    (void)rd(qts, RX(0));
    g_assert_cmpint(qom_int(qts, L0, "transactions"), ==, 5);
    wr(qts, CHCTRL(0), 0);
    wr(qts, CHCONF(0), conf);

    /* 3-pin mode: one transaction while the channel is enabled */
    wr(qts, MODULCTRL, MOD_SINGLE | MOD_PIN34);
    wr(qts, CHCTRL(0), 1);
    for (int i = 0; i < 3; i++) {
        wr(qts, TX(0), 0x60 + i);
        (void)rd(qts, RX(0));
    }
    g_assert_cmpint(qom_int(qts, L0, "transactions"), ==, 5);
    wr(qts, CHCTRL(0), 0);
    g_assert_cmpint(qom_int(qts, L0, "transactions"), ==, 6);
    assert_last_tx(qts, L0, "606162");
    qtest_quit(qts);
}

/*
 * Scheduling: a transmit-and-receive word waits while RX is full (Rule
 * 3); TURBO lets one more word into the shift register; transmit-only
 * overwrites RX without RXS; receive-only sends the TX register's word
 * again and again and raises no TXn_EMPTY.
 */
static void test_scheduling(void)
{
    QTestState *qts = start("a1b2c3d4e5", "ff");
    uint32_t conf = WL(8) | EPOL | PINS | FORCE;

    /* Rule 3 */
    wr(qts, CHCONF(0), conf);
    wr(qts, CHCTRL(0), 1);
    g_assert_false(rd(qts, CHSTAT(0)) & EOT);
    wr(qts, TX(0), 0x01);
    g_assert_cmphex(rd(qts, CHSTAT(0)) & (RXS | TXS | EOT), ==,
                    RXS | TXS | EOT);
    wr(qts, TX(0), 0x02);
    g_assert_false(rd(qts, CHSTAT(0)) & TXS);       /* waits */
    g_assert_cmphex(rd(qts, RX(0)), ==, 0xa1);      /* lets it go */
    g_assert_cmphex(rd(qts, CHSTAT(0)) & (RXS | TXS), ==, RXS | TXS);
    g_assert_cmphex(rd(qts, RX(0)), ==, 0xb2);
    wr(qts, CHCTRL(0), 0);
    wr(qts, CHCONF(0), conf & ~FORCE);
    assert_last_tx(qts, L0, "0102");

    /* TURBO, transmit and receive: one word held in the shift register */
    wr(qts, CHCONF(0), conf | TURBO);
    wr(qts, CHCTRL(0), 1);
    wr(qts, TX(0), 0x11);                           /* -> RX */
    wr(qts, TX(0), 0x12);                           /* -> shift register */
    g_assert_true(rd(qts, CHSTAT(0)) & TXS);
    wr(qts, TX(0), 0x13);                           /* waits */
    g_assert_false(rd(qts, CHSTAT(0)) & TXS);
    g_assert_cmphex(rd(qts, RX(0)), ==, 0xa1);
    g_assert_true(rd(qts, CHSTAT(0)) & TXS);        /* 0x13 held now */
    g_assert_cmphex(rd(qts, RX(0)), ==, 0xb2);
    g_assert_cmphex(rd(qts, RX(0)), ==, 0xc3);
    g_assert_false(rd(qts, CHSTAT(0)) & RXS);
    wr(qts, CHCTRL(0), 0);
    wr(qts, CHCONF(0), conf & ~FORCE);
    assert_last_tx(qts, L0, "111213");

    /* transmit-only: RX overwritten, no RXS, no RX0_FULL */
    wr(qts, IRQSTATUS, 0xffffffff);
    wr(qts, CHCONF(0), conf | TX_ONLY);
    wr(qts, CHCTRL(0), 1);
    wr(qts, TX(0), 0x21);
    wr(qts, TX(0), 0x22);
    g_assert_false(rd(qts, CHSTAT(0)) & RXS);
    g_assert_false(rd(qts, IRQSTATUS) & I_RX_FULL(0));
    g_assert_true(rd(qts, IRQSTATUS) & I_TX_EMPTY(0));
    g_assert_cmphex(rd(qts, RX(0)), ==, 0xb2);
    wr(qts, CHCTRL(0), 0);
    wr(qts, CHCONF(0), conf & ~FORCE);

    /* receive-only: no TX0_EMPTY at the enable or later */
    wr(qts, IRQSTATUS, 0xffffffff);
    wr(qts, CHCONF(0), conf | RX_ONLY);
    wr(qts, CHCTRL(0), 1);
    g_assert_false(rd(qts, IRQSTATUS) & I_TX_EMPTY(0));
    wr(qts, TX(0), 0x3c);
    g_assert_cmphex(rd(qts, RX(0)), ==, 0xa1);
    wr(qts, CHCTRL(0), 0);
    g_assert_cmphex(rd(qts, RX(0)), ==, 0xb2);
    g_assert_false(rd(qts, IRQSTATUS) & I_TX_EMPTY(0));
    wr(qts, CHCONF(0), conf & ~FORCE);
    assert_last_tx(qts, L0, "3c3c");                /* the TX content */
    qtest_quit(qts);
}

/*
 * The FIFO, both ways (32 bytes each), transmit and receive with WCNT:
 * EOW and the halt, the index read back, the AFL request once per AFL+1
 * bytes read, TXFFE.
 */
static void test_fifo_both(void)
{
    QTestState *qts = start("a1b2c3d4e5f6a7", "ff");
    uint32_t conf = WL(8) | EPOL | PINS | FORCE | FFER | FFEW;

    wr(qts, XFERLEVEL, (6 << 16) | (1 << 8) | 0);   /* AFL 2 bytes */
    wr(qts, CHCONF(0), conf);
    wr(qts, IRQSTATUS, 0xffffffff);
    wr(qts, CHCTRL(0), 1);
    g_assert_true(rd(qts, IRQSTATUS) & I_TX_EMPTY(0));
    g_assert_cmphex(rd(qts, CHSTAT(0)) & (TXFFE | RXFFE | TXS),
                    ==, TXFFE | RXFFE | TXS);
    wr(qts, TX(0), 0x01);
    g_assert_false(rd(qts, IRQSTATUS) & I_RX_FULL(0));   /* 1 byte < 2 */
    for (int i = 2; i <= 4; i++) {
        wr(qts, TX(0), i);
    }
    g_assert_cmphex(rd(qts, XFERLEVEL), ==, (4 << 16) | (1 << 8));
    g_assert_true(rd(qts, IRQSTATUS) & I_RX_FULL(0));
    wr(qts, IRQSTATUS, I_RX_FULL(0));
    g_assert_cmphex(rd(qts, RX(0)), ==, 0xa1);
    g_assert_false(rd(qts, IRQSTATUS) & I_RX_FULL(0));   /* 1 of 2 read */
    g_assert_cmphex(rd(qts, RX(0)), ==, 0xb2);
    g_assert_true(rd(qts, IRQSTATUS) & I_RX_FULL(0));    /* 2 more in */
    wr(qts, TX(0), 0x05);
    wr(qts, TX(0), 0x06);
    g_assert_true(rd(qts, IRQSTATUS) & I_EOW);
    wr(qts, TX(0), 0x07);                       /* after WCNT: stays */
    g_assert_false(rd(qts, CHSTAT(0)) & TXFFE);
    g_assert_cmphex(rd(qts, XFERLEVEL), ==, (6 << 16) | (1 << 8));
    for (int i = 0; i < 4; i++) {
        static const uint32_t want[] = { 0xc3, 0xd4, 0xe5, 0xf6 };

        g_assert_cmphex(rd(qts, RX(0)), ==, want[i]);
    }
    g_assert_true(rd(qts, CHSTAT(0)) & RXFFE);
    wr(qts, CHCTRL(0), 0);
    wr(qts, CHCONF(0), conf & ~FORCE);
    assert_last_tx(qts, L0, "010203040506");
    qtest_quit(qts);
}

/*
 * Transmit FIFO alone (64 bytes): the AEL request once per AEL+1 bytes
 * written, TXFFF and TXS when full (WCNT 1 halts it after a word).
 */
static void test_fifo_tx(void)
{
    QTestState *qts = start("ff", "ff");
    uint32_t conf = WL(8) | EPOL | PINS | FORCE | FFEW | TX_ONLY;

    wr(qts, XFERLEVEL, (1 << 16) | 3);              /* AEL 4 bytes */
    wr(qts, CHCONF(0), conf);
    wr(qts, CHCTRL(0), 1);
    g_assert_true(rd(qts, IRQSTATUS) & I_TX_EMPTY(0));
    wr(qts, IRQSTATUS, 0xffffffff);
    wr(qts, TX(0), 0xa0);                           /* shifted: WCNT 1 */
    g_assert_true(rd(qts, IRQSTATUS) & I_EOW);
    for (int i = 1; i < 4; i++) {
        g_assert_false(rd(qts, IRQSTATUS) & I_TX_EMPTY(0));
        wr(qts, TX(0), 0xa0 + i);
    }
    g_assert_true(rd(qts, IRQSTATUS) & I_TX_EMPTY(0));  /* 4 written */
    for (int i = 4; i < 65; i++) {
        wr(qts, TX(0), 0xa0 + i);
    }
    g_assert_cmphex(rd(qts, CHSTAT(0)) & (TXFFF | TXFFE | TXS), ==, TXFFF);
    wr(qts, CHCTRL(0), 0);
    wr(qts, CHCONF(0), conf & ~FORCE);
    assert_last_tx(qts, L0, "a0");
    qtest_quit(qts);
}

/* MOA: one 32-bit access moves 4 (WL 8) or 2 (WL 16) FIFO words. */
static void test_moa(void)
{
    QTestState *qts = start("a1b2c3d4", "ff");

    wr(qts, MODULCTRL, MOD_SINGLE | MOD_MOA);
    wr(qts, XFERLEVEL, (8 << 16) | (3 << 8));
    wr(qts, CHCONF(0), WL(8) | EPOL | PINS | FORCE | FFER | RX_ONLY);
    wr(qts, CHCTRL(0), 1);
    wr(qts, TX(0), 0);
    g_assert_cmphex(rd(qts, RX(0)), ==, 0xd4c3b2a1);
    g_assert_cmphex(rd(qts, RX(0)), ==, 0xd4c3b2a1);
    g_assert_true(rd(qts, CHSTAT(0)) & RXFFE);
    wr(qts, CHCTRL(0), 0);
    wr(qts, CHCONF(0), WL(8) | EPOL | PINS);

    wr(qts, XFERLEVEL, 0);
    wr(qts, CHCONF(0), WL(8) | EPOL | PINS | FORCE | FFEW | TX_ONLY);
    wr(qts, CHCTRL(0), 1);
    wr(qts, TX(0), 0x44332211);
    wr(qts, CHCTRL(0), 0);
    wr(qts, CHCONF(0), WL(8) | EPOL | PINS);
    assert_last_tx(qts, L0, "11223344");

    wr(qts, CHCONF(0), WL(16) | EPOL | PINS | FORCE | FFEW | TX_ONLY);
    wr(qts, CHCTRL(0), 1);
    wr(qts, TX(0), 0x44332211);
    wr(qts, CHCTRL(0), 0);
    wr(qts, CHCONF(0), WL(16) | EPOL | PINS);
    assert_last_tx(qts, L0, "22114433");

    /* WL above 16: MOA does not apply */
    wr(qts, CHCONF(0), WL(32) | EPOL | PINS | FORCE | FFEW | TX_ONLY);
    wr(qts, CHCTRL(0), 1);
    wr(qts, TX(0), 0x44332211);
    wr(qts, CHCTRL(0), 0);
    wr(qts, CHCONF(0), WL(32) | EPOL | PINS);
    assert_last_tx(qts, L0, "44332211");
    qtest_quit(qts);
}

/* FDAA: the FIFO channel's data through DAFTX/DAFRX only. */
static void test_fdaa(void)
{
    QTestState *qts = start("a1b2", "ff");

    wr(qts, XFERLEVEL, 2 << 16);
    wr(qts, CHCONF(1), WL(8) | EPOL | PINS | FORCE | FFER | RX_ONLY);
    wr(qts, CHCTRL(1), 1);
    g_assert_cmphex(rd(qts, DAFRX), ==, 0);         /* FDAA 0: null */
    wr(qts, TX(1), 0);
    wr(qts, MODULCTRL, MOD_SINGLE | MOD_FDAA);
    g_assert_cmphex(rd(qts, RX(1)), ==, 0);         /* not through RX1 */
    g_assert_cmphex(rd(qts, DAFRX), ==, 0xff);
    g_assert_cmphex(rd(qts, DAFRX), ==, 0xff);
    wr(qts, CHCTRL(1), 0);
    g_assert_cmphex(rd(qts, DAFRX), ==, 0);         /* channel disabled */
    wr(qts, CHCONF(1), WL(8) | EPOL | PINS);

    wr(qts, XFERLEVEL, 0);
    wr(qts, CHCONF(0), WL(8) | EPOL | PINS | FORCE | FFEW | TX_ONLY);
    wr(qts, CHCTRL(0), 1);
    wr(qts, DAFTX, 0x77);
    g_assert_cmphex(rd(qts, DAFTX), ==, 0x77);
    wr(qts, TX(0), 0x78);                           /* not through TX0 */
    wr(qts, CHCTRL(0), 0);
    wr(qts, CHCONF(0), WL(8) | EPOL | PINS);
    assert_last_tx(qts, L0, "77");
    qtest_quit(qts);
}

/* FIFO bits on two channels: the FIFO is not used (TRM 12.1.5.3.6). */
static void test_fifo_two_channels(void)
{
    QTestState *qts = start("a1b2", "c3d4");

    wr(qts, CHCONF(1), WL(8) | EPOL | PINS | FFEW);
    wr(qts, CHCONF(0), WL(8) | EPOL | PINS | FORCE | FFER | RX_ONLY);
    wr(qts, CHCTRL(0), 1);
    wr(qts, TX(0), 0);
    /* one word in the RX register, no FIFO status */
    g_assert_cmphex(rd(qts, CHSTAT(0)) & (RXS | RXFFE), ==, RXS);
    g_assert_cmphex(rd(qts, RX(0)), ==, 0xa1);
    wr(qts, CHCTRL(0), 0);
    g_assert_cmphex(rd(qts, RX(0)), ==, 0xb2);
    qtest_quit(qts);
}

/* The DMA request lines (TRM 12.1.5.3.8), write side. */
static void test_dma_write(void)
{
    QTestState *qts = start("a1", "b2");

    qtest_irq_intercept_out_named(qts, "/machine/soc/main_spi0",
                                  "dma-tx");
    wr(qts, CHCONF(1), WL(8) | EPOL | PINS | FORCE | DMAW);
    g_assert_false(qtest_get_irq(qts, 1));          /* disabled */
    wr(qts, CHCTRL(1), 1);
    g_assert_true(qtest_get_irq(qts, 1));           /* TX empty */
    g_assert_false(qtest_get_irq(qts, 0));
    wr(qts, TX(1), 0x10);                           /* RX full: waits? */
    g_assert_true(qtest_get_irq(qts, 1));           /* shifted at once */
    wr(qts, TX(1), 0x11);                           /* Rule 3: held */
    g_assert_false(qtest_get_irq(qts, 1));
    (void)rd(qts, RX(1));
    g_assert_true(qtest_get_irq(qts, 1));
    wr(qts, CHCONF(1), WL(8) | EPOL | PINS | FORCE);
    g_assert_false(qtest_get_irq(qts, 1));          /* DMAW off */
    wr(qts, CHCTRL(1), 0);
    qtest_quit(qts);
}

/* Read side, with the FIFO: up at AFL + 1 bytes, down at the first read. */
static void test_dma_read(void)
{
    QTestState *qts = start("a1b2c3d4", "ff");

    qtest_irq_intercept_out_named(qts, "/machine/soc/main_spi0",
                                  "dma-rx");
    wr(qts, CHCONF(0), WL(8) | EPOL | PINS | FORCE | DMAR);
    wr(qts, CHCTRL(0), 1);
    g_assert_false(qtest_get_irq(qts, 0));
    wr(qts, TX(0), 0x01);
    g_assert_true(qtest_get_irq(qts, 0));           /* RXS */
    (void)rd(qts, RX(0));
    g_assert_false(qtest_get_irq(qts, 0));
    wr(qts, CHCTRL(0), 0);
    wr(qts, CHCONF(0), WL(8) | EPOL | PINS);        /* select off */

    wr(qts, XFERLEVEL, (4 << 16) | (1 << 8));       /* AFL 2 bytes */
    wr(qts, CHCONF(0), WL(8) | EPOL | PINS | FORCE | DMAR | FFER | RX_ONLY);
    wr(qts, CHCTRL(0), 1);
    wr(qts, TX(0), 0);                              /* 4 words in */
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmphex(rd(qts, RX(0)), ==, 0xa1);
    g_assert_false(qtest_get_irq(qts, 0));          /* down after one */
    g_assert_cmphex(rd(qts, RX(0)), ==, 0xb2);
    g_assert_true(qtest_get_irq(qts, 0));           /* 2 read: again */
    wr(qts, CHCTRL(0), 0);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

/*
 * System test mode: no transfers; SYST.SPIEN_n is the select line level
 * (the logger is selected while SPIEN_0 is low).
 */
static void test_systest(void)
{
    QTestState *qts = start("a1", "b2");

    wr(qts, MODULCTRL, MOD_SINGLE | MOD_SYSTEST);
    wr(qts, SYST, 0xf);                     /* all selects high */
    wr(qts, CHCONF(0), WL(8) | EPOL | PINS);
    wr(qts, CHCTRL(0), 1);
    wr(qts, TX(0), 0x55);                   /* nothing moves */
    g_assert_false(rd(qts, CHSTAT(0)) & RXS);
    g_assert_cmphex(rd(qts, SYST), ==, 0xf);
    wr(qts, SYST, 0xe);                     /* SPIEN_0 low */
    wr(qts, SYST, 0xf);
    g_assert_cmpint(qom_int(qts, L0, "transactions"), ==, 0);
    /* back to functional mode: the word waiting in TX goes */
    wr(qts, MODULCTRL, MOD_SINGLE);
    g_assert_true(rd(qts, CHSTAT(0)) & RXS);
    g_assert_cmphex(rd(qts, RX(0)), ==, 0x00);  /* no select: no target */
    wr(qts, CHCTRL(0), 0);
    qtest_quit(qts);
}

/*
 * The interrupt reaches the R5 VIMs (TI's appendix, interrupt outputs):
 * main_spi1 to MAIN R5FSS0-2 input 153, mcu_spi2 to MCU R5FSS0 input 22
 * and MAIN R5FSS0-2 input 466.
 */
static void test_r5_vim(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,r5f=all");
    const uint64_t mcu2 = 0x40320000ULL;

    qtest_irq_intercept_in(qts, "/machine/soc/main-r5f1-0-vim");
    qtest_writel(qts, SPI0 + 0x10000 + IRQENABLE, I_TX_EMPTY(0));
    qtest_writel(qts, SPI0 + 0x10000 + MODULCTRL, MOD_SINGLE);
    qtest_writel(qts, SPI0 + 0x10000 + CHCTRL(0), 1);
    g_assert_true(qtest_get_irq(qts, 153));
    qtest_writel(qts, SPI0 + 0x10000 + IRQSTATUS, 0xffffffff);
    g_assert_false(qtest_get_irq(qts, 153));
    qtest_writel(qts, mcu2 + IRQENABLE, I_TX_EMPTY(0));
    qtest_writel(qts, mcu2 + MODULCTRL, MOD_SINGLE);
    qtest_writel(qts, mcu2 + CHCTRL(0), 1);
    g_assert_true(qtest_get_irq(qts, 466));
    qtest_quit(qts);

    qts = qtest_init("-machine j784s4-evm,r5f=all");
    qtest_irq_intercept_in(qts, "/machine/soc/mcu-r5f1-vim");
    qtest_writel(qts, mcu2 + IRQENABLE, I_TX_EMPTY(0));
    qtest_writel(qts, mcu2 + MODULCTRL, MOD_SINGLE);
    qtest_writel(qts, mcu2 + CHCTRL(0), 1);
    g_assert_true(qtest_get_irq(qts, 22));
    qtest_writel(qts, SPI0 + IRQENABLE, I_TX_EMPTY(0));
    qtest_writel(qts, SPI0 + MODULCTRL, MOD_SINGLE);
    qtest_writel(qts, SPI0 + CHCTRL(0), 1);
    g_assert_false(qtest_get_irq(qts, 152));    /* MAIN only via router */
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mcspi/func/word-lengths", test_word_lengths);
    qtest_add_func("/j784s4-mcspi/func/data-lines", test_data_lines);
    qtest_add_func("/j784s4-mcspi/func/start-bit", test_start_bit);
    qtest_add_func("/j784s4-mcspi/func/selects", test_selects);
    qtest_add_func("/j784s4-mcspi/func/scheduling", test_scheduling);
    qtest_add_func("/j784s4-mcspi/func/fifo-both", test_fifo_both);
    qtest_add_func("/j784s4-mcspi/func/fifo-tx", test_fifo_tx);
    qtest_add_func("/j784s4-mcspi/func/moa", test_moa);
    qtest_add_func("/j784s4-mcspi/func/fdaa", test_fdaa);
    qtest_add_func("/j784s4-mcspi/func/fifo-two-channels",
                   test_fifo_two_channels);
    qtest_add_func("/j784s4-mcspi/func/dma-tx", test_dma_write);
    qtest_add_func("/j784s4-mcspi/func/dma-rx", test_dma_read);
    qtest_add_func("/j784s4-mcspi/func/systest", test_systest);
    qtest_add_func("/j784s4-mcspi/func/r5-vim", test_r5_vim);
    return g_test_run();
}
