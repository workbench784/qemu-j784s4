/*
 * QTest: J784S4 McSPI, TRM SPRUJ52E 12.1.5.4 (programming guide): TI's
 * transfer sequences run as written on the model, one case per table or
 * figure (rows of TRM 12.1.5.4).
 *
 * - 12.1.5.4.1.1, Tables 12-39 to 12-41: the mode set in CHCONF TRM, the
 *   status bits reset (cleared by 1s, 12.1.5.3.7.3).
 * - 12.1.5.4.1.1.1, Table 12-42: the common sequence, interrupt driven;
 *   several channels' sequences at once in multichannel mode.
 * - 12.1.5.4.1.1.3 to 12.1.5.4.1.1.7, Tables 12-44 to 12-59: the end of
 *   transfer sequences (transmit-and-receive, transmit-only, normal and
 *   turbo receive-only, peripheral receive-only), with interrupts and
 *   with DMA requests.
 * - 12.1.5.4.1.1.8, Figures 12-49 to 12-53: the FIFO flows with and
 *   without word count; the FIFO for one direction only.
 * - 12.1.5.4.1.1.9, Tables 12-62, 12-63, 12-65: the procedures without
 *   the FIFO, polling and interrupt.
 *
 * The routines of TI's tables run in the test: on the interrupt line
 * (the GIC input, intercepted) or, as TI allows ("an internal call if
 * the module is used in polling"), on IRQSTATUS; a DMA handler is the
 * test serving the request line (intercepted) with the TX write or the
 * RX read the PDMA would make. The controller is MCU_MCSPI2 (single
 * channel, FORCE holding the select) with spi-logger targets on its bus;
 * the peripheral is MCSPI4 on the internal link MCU_MCSPI2 -> MCSPI4
 * (TRM 5.5.25.3). Word timing is off: a word ends when it starts.
 * Expectations from TI's documents only.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MCSPI4          0x02140000ULL
#define MCU_MCSPI2      0x40320000ULL
#define MCU_MCSPI2_PATH "/machine/soc/mcu_spi2"
#define MCSPI4_PATH     "/machine/soc/main_spi4"
#define GIC_PATH        "/machine/soc/gic"
#define GIC_MCU_MCSPI2  850     /* INTID 882 - 32 (appendix) */
#define GIC_MCSPI4      188     /* INTID 220 - 32 */

#define SYSCONFIG       0x110
#define IRQSTATUS       0x118
#define IRQENABLE       0x11c
#define MODULCTRL       0x128
#define CHCONF(n)       (0x12c + 0x14 * (n))
#define CHSTAT(n)       (0x130 + 0x14 * (n))
#define CHCTRL(n)       (0x134 + 0x14 * (n))
#define TX(n)           (0x138 + 0x14 * (n))
#define RX(n)           (0x13c + 0x14 * (n))
#define XFERLEVEL       0x17c

#define MOD_SINGLE      (1u << 0)
#define MOD_MS          (1u << 2)

#define WL(b)           (((b) - 1) << 7)
#define EPOL            (1u << 6)
#define TRM_MASK        (3u << 12)
#define TRM_RX_ONLY     (1u << 12)
#define TRM_TX_ONLY     (2u << 12)
#define DMAW            (1u << 14)
#define DMAR            (1u << 15)
#define DPE1            (1u << 17)
#define IS              (1u << 18)
#define TURBO           (1u << 19)
#define FORCE           (1u << 20)
#define FFEW            (1u << 27)
#define FFER            (1u << 28)
#define PINS            (IS | DPE1)     /* D0 out, D1 in */
#define CONF            (WL(8) | EPOL | PINS)

#define RXS             (1u << 0)
#define TXS             (1u << 1)
#define EOT             (1u << 2)
#define TXFFE           (1u << 3)
#define RXFFE           (1u << 5)

#define I_TX_EMPTY(n)   (1u << (4 * (n)))
#define I_RX_FULL(n)    (1u << (4 * (n) + 2))
#define I_CH(n)         (0xfu << (4 * (n)))     /* TI's "0b1111" */
#define I_EOW           (1u << 17)

#define XL_AEL(v)       (v)
#define XL_AFL(v)       ((v) << 8)
#define XL_WCNT(v)      ((v) << 16)

#define LOG0    "-device spi-logger,id=l0,bus=mcu_spi2,cs=0,pattern=c3"
#define LOG1    "-device spi-logger,id=l1,bus=mcu_spi2,cs=1," \
                "pattern=a1b2c3d4e5f6"

/* What the target on CS1 answers, word after word in one select */
static const uint8_t pat[] = { 0xa1, 0xb2, 0xc3, 0xd4, 0xe5, 0xf6 };

static uint32_t rd(QTestState *qts, uint64_t b, uint32_t off)
{
    return qtest_readl(qts, b + off);
}

static void wr(QTestState *qts, uint64_t b, uint32_t off, uint32_t v)
{
    qtest_writel(qts, b + off, v);
}

static QTestState *start(const char *extra)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm "
                                  "-global ti-mcspi.bit-timing=off %s",
                                  extra ? extra : "");

    wr(qts, MCSPI4, SYSCONFIG, 0x15 | 0x2);
    wr(qts, MCU_MCSPI2, SYSCONFIG, 0x15 | 0x2);
    wr(qts, MCU_MCSPI2, MODULCTRL, MOD_SINGLE);     /* single controller */
    return qts;
}

static char *qom_get_str(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", path, prop);
    char *s = g_strdup(qdict_get_str(r, "return"));

    qobject_unref(r);
    return s;
}

static int64_t qom_get_int(QTestState *qts, const char *path,
                           const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", path, prop);
    int64_t v = qdict_get_int(r, "return");

    qobject_unref(r);
    return v;
}

/* The bytes the target @id got in its last select */
static void check_tx(QTestState *qts, const char *id, const char *want)
{
    g_autofree char *path = g_strdup_printf("/machine/peripheral/%s", id);
    char *s = qom_get_str(qts, path, "last-tx");

    g_assert_cmpstr(s, ==, want);
    g_free(s);
}

/* One controller word on MCU_MCSPI2 channel 0 to MCSPI4, selected by FORCE */
static uint32_t cword(QTestState *qts, uint32_t tx)
{
    uint32_t rx;

    wr(qts, MCU_MCSPI2, CHCONF(0), CONF | FORCE);
    wr(qts, MCU_MCSPI2, CHCTRL(0), 1);
    wr(qts, MCU_MCSPI2, TX(0), tx);
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(0)) & EOT);
    rx = rd(qts, MCU_MCSPI2, RX(0));
    wr(qts, MCU_MCSPI2, CHCTRL(0), 0);
    wr(qts, MCU_MCSPI2, CHCONF(0), CONF);
    return rx;
}

/*
 * 12.1.5.4.1.1, Tables 12-39 to 12-41: the mode is set per channel in
 * CHCONF TRM (0 transmit-and-receive, 2 transmit-only, 1 receive-only)
 * with the rest of the channel's configuration, and the status bits are
 * reset. The tables give the value 0 for that reset; the bits clear on a
 * 1 (12.1.5.3.7.3, Table 12-42's 0b1111): a 0 leaves them.
 */
static void test_init_modes(void)
{
    QTestState *qts = start(LOG1);

    /* Table 12-41, TRM 0: the word received sets RXS and RX1_FULL */
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | FORCE);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    g_assert_true(rd(qts, MCU_MCSPI2, IRQSTATUS) & I_TX_EMPTY(1));
    wr(qts, MCU_MCSPI2, IRQSTATUS, 0);
    g_assert_true(rd(qts, MCU_MCSPI2, IRQSTATUS) & I_TX_EMPTY(1));
    wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1));
    g_assert_cmphex(rd(qts, MCU_MCSPI2, IRQSTATUS) & I_CH(1), ==, 0);
    wr(qts, MCU_MCSPI2, TX(1), 0x11);
    g_assert_cmphex(rd(qts, MCU_MCSPI2, CHSTAT(1)) & (RXS | EOT), ==,
                    RXS | EOT);
    g_assert_true(rd(qts, MCU_MCSPI2, IRQSTATUS) & I_RX_FULL(1));
    g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, 0xa1);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);

    /* Table 12-40, TRM 2: the word goes out, nothing is received */
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | FORCE | TRM_TX_ONLY);
    wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1));
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    wr(qts, MCU_MCSPI2, TX(1), 0x22);
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & EOT);
    g_assert_false(rd(qts, MCU_MCSPI2, CHSTAT(1)) & RXS);
    g_assert_false(rd(qts, MCU_MCSPI2, IRQSTATUS) & I_RX_FULL(1));
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);

    /*
     * Table 12-39, TRM 1: no TX1_EMPTY at the enable (12.1.5.3.7.1.1);
     * one dummy write, then a word each time RX is read
     */
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | FORCE | TRM_RX_ONLY);
    wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1));
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    g_assert_false(rd(qts, MCU_MCSPI2, IRQSTATUS) & I_TX_EMPTY(1));
    g_assert_false(rd(qts, MCU_MCSPI2, CHSTAT(1)) & RXS);
    wr(qts, MCU_MCSPI2, TX(1), 0);
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & RXS);
    g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, 0xc3);
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & RXS);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, 0xd4);
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | TRM_RX_ONLY);     /* select off */
    check_tx(qts, "l1", "11220000");
    qtest_quit(qts);
}

/*
 * 12.1.5.4.1.1.1, Table 12-42, interrupt driven: status reset (0b1111),
 * events enabled, channel configured and started; the first write
 * request (TX0_EMPTY) raises the line, the TX write starts the word, its
 * end (RX0_FULL) raises the line again; the channel is stopped.
 */
static void test_common_sequence(void)
{
    QTestState *qts = start(LOG0);

    qtest_irq_intercept_in(qts, GIC_PATH);
    wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(0));
    wr(qts, MCU_MCSPI2, IRQENABLE, I_TX_EMPTY(0) | I_RX_FULL(0));
    wr(qts, MCU_MCSPI2, CHCONF(0), CONF | FORCE);
    g_assert_false(qtest_get_irq(qts, GIC_MCU_MCSPI2));
    wr(qts, MCU_MCSPI2, CHCTRL(0), 1);
    g_assert_true(qtest_get_irq(qts, GIC_MCU_MCSPI2));
    g_assert_cmphex(rd(qts, MCU_MCSPI2, IRQSTATUS) & I_CH(0), ==,
                    I_TX_EMPTY(0));
    wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(0));
    g_assert_false(qtest_get_irq(qts, GIC_MCU_MCSPI2));
    wr(qts, MCU_MCSPI2, TX(0), 0xa5);
    g_assert_true(qtest_get_irq(qts, GIC_MCU_MCSPI2));
    g_assert_true(rd(qts, MCU_MCSPI2, IRQSTATUS) & I_RX_FULL(0));
    wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(0));
    g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(0)), ==, 0xc3);
    g_assert_false(qtest_get_irq(qts, GIC_MCU_MCSPI2));
    wr(qts, MCU_MCSPI2, CHCTRL(0), 0);
    wr(qts, MCU_MCSPI2, CHCONF(0), CONF);
    check_tx(qts, "l0", "a5");
    qtest_quit(qts);
}

/*
 * 12.1.5.4.1.1.1: in multichannel controller mode the sequences of
 * several channels run at the same time. Channels 1 and 2 (SINGLE 0,
 * one select per word), one interrupt routine serving both: three words
 * each, each channel its own events and data.
 */
static void test_multichannel(void)
{
    QTestState *qts = start("-device spi-logger,id=l1,bus=mcu_spi2,cs=1,"
                            "pattern=a1 "
                            "-device spi-logger,id=l2,bus=mcu_spi2,cs=2,"
                            "pattern=b2");
    const int n = 3;
    int wc[3] = { 0 }, rc[3] = { 0 };
    int guard = 0;

    qtest_irq_intercept_in(qts, GIC_PATH);
    wr(qts, MCU_MCSPI2, MODULCTRL, 0);
    wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1) | I_CH(2));
    wr(qts, MCU_MCSPI2, IRQENABLE, I_TX_EMPTY(1) | I_RX_FULL(1) |
                                   I_TX_EMPTY(2) | I_RX_FULL(2));
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF);
    wr(qts, MCU_MCSPI2, CHCONF(2), CONF);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    wr(qts, MCU_MCSPI2, CHCTRL(2), 1);
    while (wc[1] < n || rc[1] < n || wc[2] < n || rc[2] < n) {
        uint32_t st;

        g_assert_cmpint(++guard, <, 50);
        g_assert_true(qtest_get_irq(qts, GIC_MCU_MCSPI2));
        st = rd(qts, MCU_MCSPI2, IRQSTATUS);
        wr(qts, MCU_MCSPI2, IRQSTATUS, st & (I_CH(1) | I_CH(2)));
        for (int ch = 1; ch <= 2; ch++) {
            if ((st & I_TX_EMPTY(ch)) && wc[ch] < n) {
                wr(qts, MCU_MCSPI2, TX(ch), (ch << 4) | wc[ch]++);
            }
            if (st & I_RX_FULL(ch)) {
                g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(ch)), ==,
                                ch == 1 ? 0xa1 : 0xb2);
                rc[ch]++;
            }
        }
    }
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    wr(qts, MCU_MCSPI2, CHCTRL(2), 0);
    g_assert_cmpint(qom_get_int(qts, "/machine/peripheral/l1",
                                "transactions"), ==, n);
    g_assert_cmpint(qom_get_int(qts, "/machine/peripheral/l2",
                                "transactions"), ==, n);
    check_tx(qts, "l1", "12");
    check_tx(qts, "l2", "22");
    qtest_quit(qts);
}

/*
 * 12.1.5.4.1.1.3, Tables 12-44 and 12-45 (controller and peripheral):
 * on TXx_EMPTY one TX write, on RXx_FULL one RX read; after N of each
 * the channel is stopped. Controller MCU_MCSPI2 channel 1, then the
 * peripheral MCSPI4 channel 0 with MCU_MCSPI2 clocking the words.
 */
static void test_txrx_irq(void)
{
    QTestState *qts = start(LOG1);
    const int n = 4;
    int wc = 0, rc = 0, guard = 0;

    qtest_irq_intercept_in(qts, GIC_PATH);
    wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1));
    wr(qts, MCU_MCSPI2, IRQENABLE, I_TX_EMPTY(1) | I_RX_FULL(1));
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | FORCE);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    while (wc < n || rc < n) {
        uint32_t st;

        g_assert_cmpint(++guard, <, 20);
        g_assert_true(qtest_get_irq(qts, GIC_MCU_MCSPI2));
        st = rd(qts, MCU_MCSPI2, IRQSTATUS);
        wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1));
        if ((st & I_TX_EMPTY(1)) && wc < n) {
            wr(qts, MCU_MCSPI2, TX(1), 0x10 + wc++);
        }
        if (st & I_RX_FULL(1)) {
            g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, pat[rc++]);
        }
    }
    g_assert_false(qtest_get_irq(qts, GIC_MCU_MCSPI2));
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF);
    check_tx(qts, "l1", "10111213");

    /* the peripheral */
    g_assert_cmphex(rd(qts, MCSPI4, MODULCTRL), ==, MOD_MS);
    wr(qts, MCSPI4, IRQSTATUS, I_CH(0));
    wr(qts, MCSPI4, IRQENABLE, I_TX_EMPTY(0) | I_RX_FULL(0));
    wr(qts, MCSPI4, CHCONF(0), CONF);
    wr(qts, MCSPI4, CHCTRL(0), 1);
    wc = rc = guard = 0;
    while (wc < n || rc < n) {
        uint32_t st;

        g_assert_cmpint(++guard, <, 20);
        if (!qtest_get_irq(qts, GIC_MCSPI4)) {
            /* no event: the external controller clocks the next word */
            g_assert_cmphex(cword(qts, 0x60 + rc), ==, 0x40 + rc);
            continue;
        }
        st = rd(qts, MCSPI4, IRQSTATUS);
        wr(qts, MCSPI4, IRQSTATUS, I_CH(0));
        if ((st & I_TX_EMPTY(0)) && wc < n) {
            wr(qts, MCSPI4, TX(0), 0x40 + wc++);
        }
        if (st & I_RX_FULL(0)) {
            g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x60 + rc++);
        }
    }
    wr(qts, MCSPI4, CHCTRL(0), 0);
    qtest_quit(qts);
}

/*
 * 12.1.5.4.1.1.3 with DMA: write_count and read_count reach N when the
 * two DMA handlers have made their N accesses. One request line can be
 * watched per run: first the write requests (N served, and the one for
 * the TX register left empty after the last word, which the stop drops),
 * then the read requests (N, each served by its read).
 */
static void test_txrx_dma(void)
{
    QTestState *qts = start(LOG1);
    const int n = 4;
    int wc = 0, rc = 0, guard = 0;

    qtest_irq_intercept_out_named(qts, MCU_MCSPI2_PATH, "dma-tx");
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | FORCE | DMAW | DMAR);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    while (wc < n || rc < n) {
        g_assert_cmpint(++guard, <, 20);
        if (qtest_get_irq(qts, 1) && wc < n) {
            wr(qts, MCU_MCSPI2, TX(1), 0x10 + wc++);
        }
        if (rd(qts, MCU_MCSPI2, CHSTAT(1)) & RXS) {     /* the read DMA */
            g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, pat[rc++]);
        }
    }
    g_assert_true(qtest_get_irq(qts, 1));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, n + 1);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    g_assert_false(qtest_get_irq(qts, 1));
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF);
    check_tx(qts, "l1", "10111213");
    qtest_quit(qts);

    qts = start(LOG1);
    wc = rc = guard = 0;
    qtest_irq_intercept_out_named(qts, MCU_MCSPI2_PATH, "dma-rx");
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | FORCE | DMAW | DMAR);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    while (wc < n || rc < n) {
        g_assert_cmpint(++guard, <, 20);
        if (wc < n && (rd(qts, MCU_MCSPI2, CHSTAT(1)) & TXS)) {
            wr(qts, MCU_MCSPI2, TX(1), 0x10 + wc++);   /* the write DMA */
        }
        if (qtest_get_irq(qts, 1)) {
            g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, pat[rc++]);
        }
    }
    g_assert_false(qtest_get_irq(qts, 1));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, n);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF);
    check_tx(qts, "l1", "10111213");
    qtest_quit(qts);
}

/*
 * 12.1.5.4.1.1.4.1, Tables 12-46 and 12-47: transmit-only with
 * interrupts: a TX write on each TXx_EMPTY until N words are written; the
 * next TXx_EMPTY marks the last transfer; CHSTAT EOT then tells the last
 * word is out and the channel is stopped.
 */
static void test_tx_only_irq(void)
{
    QTestState *qts = start(LOG1);
    const int n = 4;
    int wc = 0, guard = 0;
    bool last = false;

    qtest_irq_intercept_in(qts, GIC_PATH);
    wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1));
    wr(qts, MCU_MCSPI2, IRQENABLE, I_TX_EMPTY(1));
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | FORCE | TRM_TX_ONLY);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    while (!last) {
        uint32_t st;

        g_assert_cmpint(++guard, <, 20);
        g_assert_true(qtest_get_irq(qts, GIC_MCU_MCSPI2));
        st = rd(qts, MCU_MCSPI2, IRQSTATUS);
        wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1));
        if ((st & I_TX_EMPTY(1)) && wc < n) {
            wr(qts, MCU_MCSPI2, TX(1), 0x10 + wc++);
        } else if (wc >= n) {
            last = true;
        }
    }
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & EOT);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    g_assert_false(qtest_get_irq(qts, GIC_MCU_MCSPI2));
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | TRM_TX_ONLY);
    check_tx(qts, "l1", "10111213");
    qtest_quit(qts);
}

/*
 * 12.1.5.4.1.1.4.2, Tables 12-48 and 12-49: transmit-only with DMA: N
 * write requests served; then DMAW cleared (the request for a next word
 * drops); the routine's TXx_EMPTY with write_count N is the last
 * transfer; EOT; stop.
 */
static void test_tx_only_dma(void)
{
    QTestState *qts = start(LOG1);
    const int n = 4;
    int wc = 0;

    qtest_irq_intercept_out_named(qts, MCU_MCSPI2_PATH, "dma-tx");
    wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1));
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | FORCE | TRM_TX_ONLY | DMAW);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    while (wc < n) {
        g_assert_true(qtest_get_irq(qts, 1));
        wr(qts, MCU_MCSPI2, TX(1), 0x10 + wc++);       /* the DMA handler */
    }
    g_assert_true(qtest_get_irq(qts, 1));
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | FORCE | TRM_TX_ONLY);
    g_assert_false(qtest_get_irq(qts, 1));
    g_assert_true(rd(qts, MCU_MCSPI2, IRQSTATUS) & I_TX_EMPTY(1));
    wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1));
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & EOT);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, n + 1);
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | TRM_TX_ONLY);
    check_tx(qts, "l1", "10111213");
    qtest_quit(qts);
}

/*
 * 12.1.5.4.1.1.5.1, Tables 12-50 and 12-51: normal receive-only with
 * interrupts: the routine reads on RXx_FULL until N - 1 words are read;
 * the next RXx_FULL is the last request: the channel is stopped, then
 * the last word read. N words go over the bus, no more.
 */
static void test_rx_only_irq(void)
{
    QTestState *qts = start(LOG1);
    const int n = 4;
    int rc = 0, guard = 0;
    bool last = false;

    qtest_irq_intercept_in(qts, GIC_PATH);
    wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1));
    wr(qts, MCU_MCSPI2, IRQENABLE, I_RX_FULL(1));
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | FORCE | TRM_RX_ONLY);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    g_assert_false(qtest_get_irq(qts, GIC_MCU_MCSPI2));
    wr(qts, MCU_MCSPI2, TX(1), 0);          /* Table 12-42's TX write */
    while (!last) {
        uint32_t st;

        g_assert_cmpint(++guard, <, 20);
        g_assert_true(qtest_get_irq(qts, GIC_MCU_MCSPI2));
        st = rd(qts, MCU_MCSPI2, IRQSTATUS);
        wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1));
        if (st & I_RX_FULL(1)) {
            if (rc == n - 1) {
                last = true;
            } else {
                g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, pat[rc++]);
            }
        }
    }
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, pat[rc++]);
    g_assert_false(rd(qts, MCU_MCSPI2, CHSTAT(1)) & RXS);
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | TRM_RX_ONLY);
    check_tx(qts, "l1", "00000000");
    qtest_quit(qts);
}

/*
 * 12.1.5.4.1.1.5.2, Tables 12-52 and 12-53: normal receive-only with
 * DMA: N - 1 read requests served; DMAR cleared (the N-th word's request
 * drops); the routine's RXx_FULL with read_count N - 1; stop; the last
 * word read. N words on the bus.
 */
static void test_rx_only_dma(void)
{
    QTestState *qts = start(LOG1);
    const int n = 4;
    int rc = 0;

    qtest_irq_intercept_out_named(qts, MCU_MCSPI2_PATH, "dma-rx");
    wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1));
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | FORCE | TRM_RX_ONLY | DMAR);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    wr(qts, MCU_MCSPI2, TX(1), 0);
    while (rc < n - 1) {
        g_assert_true(qtest_get_irq(qts, 1));
        g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, pat[rc++]);
    }
    g_assert_true(qtest_get_irq(qts, 1));
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | FORCE | TRM_RX_ONLY);
    g_assert_false(qtest_get_irq(qts, 1));
    g_assert_true(rd(qts, MCU_MCSPI2, IRQSTATUS) & I_RX_FULL(1));
    wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1));
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, pat[rc++]);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, n);
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | TRM_RX_ONLY);
    check_tx(qts, "l1", "00000000");
    qtest_quit(qts);
}

/*
 * 12.1.5.4.1.1.6.1, Tables 12-54 and 12-55: turbo receive-only with
 * interrupts: the routine reads on each RXx_FULL; at the one with N - 2
 * read it marks the last transfer; the main process waits for EOT and
 * stops the channel; the routine still finds the last words: N words
 * read, in order.
 */
static void test_turbo_rx_only_irq(void)
{
    QTestState *qts = start(LOG1);
    const int n = 5;
    int rc = 0, guard = 0;
    bool last = false, stopped = false;

    qtest_irq_intercept_in(qts, GIC_PATH);
    wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1));
    wr(qts, MCU_MCSPI2, IRQENABLE, I_RX_FULL(1));
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | FORCE | TRM_RX_ONLY | TURBO);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    wr(qts, MCU_MCSPI2, TX(1), 0);
    while (rc < n) {
        uint32_t st;

        g_assert_cmpint(++guard, <, 20);
        if (last && !stopped) {
            g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & EOT);
            wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
            stopped = true;
        }
        g_assert_true(qtest_get_irq(qts, GIC_MCU_MCSPI2));
        st = rd(qts, MCU_MCSPI2, IRQSTATUS);
        wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1));
        if (st & I_RX_FULL(1)) {
            if (rc == n - 2) {
                last = true;
            }
            g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, pat[rc++]);
        }
    }
    g_assert_true(stopped);
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | TRM_RX_ONLY | TURBO);
    qtest_quit(qts);
}

/*
 * 12.1.5.4.1.1.6.2, Tables 12-56 and 12-57: turbo receive-only with DMA:
 * N - 2 read requests served; DMAR cleared; RXx_FULL with read_count
 * N - 2 is the last transfer; EOT; stop; the routine reads the last two
 * words (RX, then the word the shift register held). N words on the bus.
 */
static void test_turbo_rx_only_dma(void)
{
    QTestState *qts = start(LOG1);
    const int n = 5;
    int rc = 0;

    qtest_irq_intercept_out_named(qts, MCU_MCSPI2_PATH, "dma-rx");
    wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1));
    wr(qts, MCU_MCSPI2, CHCONF(1),
       CONF | FORCE | TRM_RX_ONLY | TURBO | DMAR);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    wr(qts, MCU_MCSPI2, TX(1), 0);
    while (rc < n - 2) {
        g_assert_true(qtest_get_irq(qts, 1));
        g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, pat[rc++]);
    }
    g_assert_true(qtest_get_irq(qts, 1));
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | FORCE | TRM_RX_ONLY | TURBO);
    g_assert_false(qtest_get_irq(qts, 1));
    g_assert_true(rd(qts, MCU_MCSPI2, IRQSTATUS) & I_RX_FULL(1));
    wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1));
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & EOT);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    while (rc < n) {
        g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & RXS);
        g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, pat[rc++]);
    }
    g_assert_false(rd(qts, MCU_MCSPI2, CHSTAT(1)) & RXS);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, n - 1);
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | TRM_RX_ONLY | TURBO);
    check_tx(qts, "l1", "0000000000");
    qtest_quit(qts);
}

/*
 * 12.1.5.4.1.1.7, Tables 12-58 and 12-59: peripheral receive-only:
 * RX0_FULL for each word the controller sends, N reads, stop; with DMA
 * N read requests, each served by its read.
 */
static void test_periph_rx_only(void)
{
    QTestState *qts = start(NULL);
    const int n = 4;

    qtest_irq_intercept_in(qts, GIC_PATH);
    g_assert_cmphex(rd(qts, MCSPI4, MODULCTRL), ==, MOD_MS);
    wr(qts, MCSPI4, CHCONF(0), CONF | TRM_RX_ONLY);
    wr(qts, MCSPI4, CHCTRL(0), 1);
    wr(qts, MCSPI4, IRQSTATUS, I_CH(0));
    wr(qts, MCSPI4, IRQENABLE, I_RX_FULL(0));
    wr(qts, MCSPI4, TX(0), 0x3c);
    for (int i = 0; i < n; i++) {
        g_assert_false(qtest_get_irq(qts, GIC_MCSPI4));
        g_assert_cmphex(cword(qts, 0x70 + i), ==, 0x3c);
        g_assert_true(qtest_get_irq(qts, GIC_MCSPI4));
        g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_RX_FULL(0));
        wr(qts, MCSPI4, IRQSTATUS, I_CH(0));
        g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x70 + i);
    }
    g_assert_false(qtest_get_irq(qts, GIC_MCSPI4));
    wr(qts, MCSPI4, CHCTRL(0), 0);
    qtest_quit(qts);

    qts = start(NULL);
    qtest_irq_intercept_out_named(qts, MCSPI4_PATH, "dma-rx");
    wr(qts, MCSPI4, CHCONF(0), CONF | TRM_RX_ONLY | DMAR);
    wr(qts, MCSPI4, CHCTRL(0), 1);
    wr(qts, MCSPI4, TX(0), 0x3c);
    for (int i = 0; i < n; i++) {
        g_assert_false(qtest_get_irq(qts, 0));
        g_assert_cmphex(cword(qts, 0x70 + i), ==, 0x3c);
        g_assert_true(qtest_get_irq(qts, 0));
        g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x70 + i);
    }
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, n);
    wr(qts, MCSPI4, CHCTRL(0), 0);
    qtest_quit(qts);
}

/*
 * 12.1.5.4.1.1.8.1: in transmit-and-receive mode the FIFO can serve one
 * direction, the other then uses its register word by word. FFEW alone:
 * three words wait in the TX FIFO, each goes when RX is read (Rule 3).
 * FFER alone: one TX write per TX1_EMPTY, the RX FIFO collects the words.
 */
static void test_fifo_one_direction(void)
{
    QTestState *qts = start(LOG1);
    int i;

    wr(qts, MCU_MCSPI2, XFERLEVEL, 0);
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | FORCE | FFEW);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    for (i = 0; i < 3; i++) {
        wr(qts, MCU_MCSPI2, TX(1), 0x10 + i);
    }
    g_assert_false(rd(qts, MCU_MCSPI2, CHSTAT(1)) & TXFFE);
    for (i = 0; i < 3; i++) {
        g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & RXS);
        g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, pat[i]);
    }
    g_assert_cmphex(rd(qts, MCU_MCSPI2, CHSTAT(1)) & (TXFFE | RXS), ==,
                    TXFFE);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);

    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | FORCE | FFER);
    wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1));
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    for (i = 3; i < 6; i++) {
        g_assert_true(rd(qts, MCU_MCSPI2, IRQSTATUS) & I_TX_EMPTY(1));
        wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1));
        wr(qts, MCU_MCSPI2, TX(1), 0x10 + i);
    }
    g_assert_cmphex(rd(qts, MCU_MCSPI2, CHSTAT(1)) & (RXS | RXFFE), ==, RXS);
    for (i = 3; i < 6; i++) {
        g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, pat[i]);
    }
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & RXFFE);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | FFER);
    check_tx(qts, "l1", "101112131415");
    qtest_quit(qts);
}

/*
 * The FIFO flows of 12.1.5.4.1.1.8 on MCU_MCSPI2 channel 1, one-byte
 * words: TI's soft variables (12.1.5.4.1.1.8.2) and the FIFO request
 * routine of Figures 12-49 to 12-53.
 */
typedef struct Flow {
    QTestState *qts;
    int ch;
    uint32_t conf;          /* FFER/FFEW and TRM */
    int wc, rc;             /* write_count, read_count: words left */
    int wrs, rrs;           /* write/read_request_size: AEL + 1, AFL + 1 */
    bool last_request;
    uint32_t tx;            /* the next word written */
    int got;                /* words read */
} Flow;

static void flow_read(Flow *f, int k)
{
    for (int i = 0; i < k; i++) {
        g_assert_cmphex(rd(f->qts, MCU_MCSPI2, RX(f->ch)), ==,
                        pat[f->got % ARRAY_SIZE(pat)]);
        f->got++;
    }
    f->rc -= k;
}

/*
 * Table 12-60: status reset, events enabled, CHCONF, XFERLEVEL, start;
 * receive-only: the one TX write (no TXx_EMPTY in controller receive-
 * only, 12.1.5.3.7.1.1: software writes it at once).
 */
static void flow_start(Flow *f, uint32_t wcnt)
{
    wr(f->qts, MCU_MCSPI2, IRQSTATUS, I_CH(f->ch) | I_EOW);
    wr(f->qts, MCU_MCSPI2, IRQENABLE,
       I_TX_EMPTY(f->ch) | I_RX_FULL(f->ch) | I_EOW);
    wr(f->qts, MCU_MCSPI2, CHCONF(f->ch), CONF | FORCE | f->conf);
    wr(f->qts, MCU_MCSPI2, XFERLEVEL,
       wcnt | XL_AFL(f->rrs - 1) | XL_AEL(f->wrs - 1));
    wr(f->qts, MCU_MCSPI2, CHCTRL(f->ch), 1);
    if ((f->conf & TRM_MASK) == TRM_RX_ONLY) {
        wr(f->qts, MCU_MCSPI2, TX(f->ch), 0);
    }
}

/*
 * The FIFO request routine, called while IRQSTATUS shows a request:
 * TXx_EMPTY: write_request_size words, or the last_write_request_size
 * left; RXx_FULL: read_request_size words, and with fewer than that left
 * the last request is marked.
 */
static bool flow_routine(Flow *f)
{
    uint32_t st = rd(f->qts, MCU_MCSPI2, IRQSTATUS);
    uint32_t ev = st & (I_TX_EMPTY(f->ch) | I_RX_FULL(f->ch));

    if (!ev) {
        return false;
    }
    wr(f->qts, MCU_MCSPI2, IRQSTATUS, ev);
    if (st & I_TX_EMPTY(f->ch)) {
        int k = MIN(f->wc, f->wrs);

        for (int i = 0; i < k; i++) {
            wr(f->qts, MCU_MCSPI2, TX(f->ch), f->tx++);
        }
        f->wc -= k;
    }
    if (st & I_RX_FULL(f->ch)) {
        if (f->rc >= f->rrs) {
            flow_read(f, f->rrs);
        }
        if (f->rc < f->rrs) {
            f->last_request = true;
        }
    }
    return true;
}

static void flow_run(Flow *f)
{
    int guard = 0;

    while (flow_routine(f)) {
        g_assert_cmpint(++guard, <, 100);
    }
}

/* Select off; the words the target got in the transfer */
static void flow_end(Flow *f, const char *want)
{
    wr(f->qts, MCU_MCSPI2, CHCONF(f->ch), CONF | f->conf);
    if (want) {
        check_tx(f->qts, "l1", want);
    }
}

/*
 * 12.1.5.4.1.1.8.3, Figure 12-49: transmit-and-receive with word count:
 * blocks written on TXx_EMPTY and read on RXx_FULL; EOW after WCNT
 * words; stop; the words left below a block read after.
 */
static void test_fifo_txrx_wcnt(void)
{
    Flow f = { .qts = start(LOG1), .ch = 1, .conf = FFER | FFEW,
               .wc = 5, .rc = 5, .wrs = 2, .rrs = 2, .tx = 0x10 };

    flow_start(&f, XL_WCNT(5));
    flow_run(&f);
    g_assert_true(rd(f.qts, MCU_MCSPI2, IRQSTATUS) & I_EOW);
    wr(f.qts, MCU_MCSPI2, CHCTRL(1), 0);
    g_assert_cmpint(f.wc, ==, 0);
    g_assert_cmpint(f.rc, ==, 1);
    flow_read(&f, f.rc);
    g_assert_true(rd(f.qts, MCU_MCSPI2, CHSTAT(1)) & RXFFE);
    flow_end(&f, "1011121314");
    qtest_quit(f.qts);
}

/*
 * 12.1.5.4.1.1.8.4, Figure 12-50: transmit-and-receive without word
 * count: the routine marks the last request when fewer than a block are
 * left to read; the main process waits for CHSTAT TXFFE and EOT, stops
 * the channel and reads the words left.
 */
static void test_fifo_txrx_nowcnt(void)
{
    Flow f = { .qts = start(LOG1), .ch = 1, .conf = FFER | FFEW,
               .wc = 5, .rc = 5, .wrs = 2, .rrs = 2, .tx = 0x10 };

    flow_start(&f, 0);
    flow_run(&f);
    g_assert_true(f.last_request);
    g_assert_cmphex(rd(f.qts, MCU_MCSPI2, CHSTAT(1)) & (TXFFE | EOT), ==,
                    TXFFE | EOT);
    wr(f.qts, MCU_MCSPI2, CHCTRL(1), 0);
    g_assert_cmpint(f.rc, ==, 1);
    flow_read(&f, f.rc);
    g_assert_true(rd(f.qts, MCU_MCSPI2, CHSTAT(1)) & RXFFE);
    g_assert_false(rd(f.qts, MCU_MCSPI2, IRQSTATUS) & I_EOW);
    flow_end(&f, "1011121314");
    qtest_quit(f.qts);
}

/*
 * 12.1.5.4.1.1.8.5, Figure 12-51: transmit-only, with word count (wait
 * for EOW) and without (wait for write_count 0); then CHSTAT TXFFE and
 * EOT, and the stop.
 */
static void test_fifo_tx_only(void)
{
    QTestState *qts = start(LOG1);
    Flow f = { .qts = qts, .ch = 1, .conf = FFEW | TRM_TX_ONLY,
               .wc = 5, .wrs = 2, .rrs = 1, .tx = 0x10 };
    Flow g = { .qts = qts, .ch = 1, .conf = FFEW | TRM_TX_ONLY,
               .wc = 5, .wrs = 2, .rrs = 1, .tx = 0x20 };

    flow_start(&f, XL_WCNT(5));
    flow_run(&f);
    g_assert_true(rd(qts, MCU_MCSPI2, IRQSTATUS) & I_EOW);
    g_assert_cmphex(rd(qts, MCU_MCSPI2, CHSTAT(1)) & (TXFFE | EOT), ==,
                    TXFFE | EOT);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    g_assert_cmpint(f.wc, ==, 0);
    g_assert_cmpint(f.got, ==, 0);
    flow_end(&f, "1011121314");

    flow_start(&g, 0);
    flow_run(&g);
    g_assert_cmpint(g.wc, ==, 0);
    g_assert_cmphex(rd(qts, MCU_MCSPI2, CHSTAT(1)) & (TXFFE | EOT), ==,
                    TXFFE | EOT);
    g_assert_false(rd(qts, MCU_MCSPI2, IRQSTATUS) & I_EOW);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    flow_end(&g, "2021222324");
    qtest_quit(qts);
}

/*
 * 12.1.5.4.1.1.8.6, Figure 12-52 (after Table 12-60): receive-only with
 * word count: one TX write starts it; blocks read on RXx_FULL; EOW after
 * WCNT words; stop; the words left read. WCNT words on the bus.
 */
static void test_fifo_rx_only_wcnt(void)
{
    Flow f = { .qts = start(LOG1), .ch = 1, .conf = FFER | TRM_RX_ONLY,
               .rc = 5, .wrs = 1, .rrs = 2 };

    flow_start(&f, XL_WCNT(5));
    flow_run(&f);
    g_assert_true(rd(f.qts, MCU_MCSPI2, IRQSTATUS) & I_EOW);
    wr(f.qts, MCU_MCSPI2, CHCTRL(1), 0);
    g_assert_cmpint(f.rc, ==, 1);
    flow_read(&f, f.rc);
    g_assert_true(rd(f.qts, MCU_MCSPI2, CHSTAT(1)) & RXFFE);
    flow_end(&f, "0000000000");
    qtest_quit(f.qts);
}

/*
 * 12.1.5.4.1.1.8.7, Figure 12-53: receive-only without word count:
 * blocks read on RXx_FULL until fewer than a block are left (last
 * request); then one word at a time, each when CHSTAT shows one; stop.
 */
static void test_fifo_rx_only_nowcnt(void)
{
    Flow f = { .qts = start(LOG1), .ch = 1, .conf = FFER | TRM_RX_ONLY,
               .rc = 5, .wrs = 1, .rrs = 2 };

    flow_start(&f, 0);
    flow_run(&f);
    g_assert_true(f.last_request);
    g_assert_cmpint(f.rc, ==, 1);
    while (f.rc) {
        g_assert_true(rd(f.qts, MCU_MCSPI2, CHSTAT(1)) & RXS);
        flow_read(&f, 1);
    }
    wr(f.qts, MCU_MCSPI2, CHCTRL(1), 0);
    g_assert_cmpint(f.got, ==, 5);
    flow_end(&f, NULL);
    qtest_quit(f.qts);
}

/*
 * 12.1.5.4.1.1.9.1, Table 12-62: receive-only, polling: start, wait for
 * EOT, read RX, again, stop when no more data is expected. The dummy TX
 * write of 12.1.5.3.3.4 (not in the table) starts the reception.
 */
static void test_rx_only_poll(void)
{
    QTestState *qts = start(LOG1);

    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | FORCE | TRM_RX_ONLY);
    wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1));
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    g_assert_false(rd(qts, MCU_MCSPI2, CHSTAT(1)) & EOT);
    wr(qts, MCU_MCSPI2, TX(1), 0);
    for (int i = 0; i < 3; i++) {
        g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & EOT);
        g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, pat[i]);
    }
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | TRM_RX_ONLY);
    qtest_quit(qts);
}

/*
 * 12.1.5.4.1.1.9.2, Table 12-63: receive-only, interrupt: start, enable
 * RX0_FULL (IRQENABLE bit 2), the interrupt, IRQSTATUS RX0_FULL 1; the
 * event disabled (the line drops) and the channel stopped; the word read.
 */
static void test_rx_only_irq_method(void)
{
    QTestState *qts = start(LOG0);

    qtest_irq_intercept_in(qts, GIC_PATH);
    wr(qts, MCU_MCSPI2, CHCONF(0), CONF | FORCE | TRM_RX_ONLY);
    wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(0));
    wr(qts, MCU_MCSPI2, CHCTRL(0), 1);
    wr(qts, MCU_MCSPI2, IRQENABLE, I_RX_FULL(0));
    g_assert_false(qtest_get_irq(qts, GIC_MCU_MCSPI2));
    wr(qts, MCU_MCSPI2, TX(0), 0);
    g_assert_true(qtest_get_irq(qts, GIC_MCU_MCSPI2));
    g_assert_true(rd(qts, MCU_MCSPI2, IRQSTATUS) & I_RX_FULL(0));
    wr(qts, MCU_MCSPI2, IRQENABLE, 0);
    g_assert_false(qtest_get_irq(qts, GIC_MCU_MCSPI2));
    wr(qts, MCU_MCSPI2, CHCTRL(0), 0);
    g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(0)), ==, 0xc3);
    wr(qts, MCU_MCSPI2, CHCONF(0), CONF | TRM_RX_ONLY);
    check_tx(qts, "l0", "00");
    qtest_quit(qts);
}

/*
 * 12.1.5.4.1.1.9.4, Table 12-65: transmit-and-receive, polling: start,
 * write TX, wait for EOT, stop, then read RX: the word received stays
 * in RX after the stop. Twice.
 */
static void test_txrx_poll(void)
{
    QTestState *qts = start(LOG1);

    wr(qts, MCU_MCSPI2, CHCONF(1), CONF | FORCE);
    for (int i = 0; i < 2; i++) {
        wr(qts, MCU_MCSPI2, IRQSTATUS, I_CH(1));
        wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
        wr(qts, MCU_MCSPI2, TX(1), 0x5a + i);
        g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & EOT);
        wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
        g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & RXS);
        g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, pat[i]);
        g_assert_false(rd(qts, MCU_MCSPI2, CHSTAT(1)) & RXS);
    }
    wr(qts, MCU_MCSPI2, CHCONF(1), CONF);
    check_tx(qts, "l1", "5a5b");
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mcspi-prog/init-modes", test_init_modes);
    qtest_add_func("/j784s4-mcspi-prog/common-sequence",
                   test_common_sequence);
    qtest_add_func("/j784s4-mcspi-prog/multichannel", test_multichannel);
    qtest_add_func("/j784s4-mcspi-prog/txrx-irq", test_txrx_irq);
    qtest_add_func("/j784s4-mcspi-prog/txrx-dma", test_txrx_dma);
    qtest_add_func("/j784s4-mcspi-prog/tx-only-irq", test_tx_only_irq);
    qtest_add_func("/j784s4-mcspi-prog/tx-only-dma", test_tx_only_dma);
    qtest_add_func("/j784s4-mcspi-prog/rx-only-irq", test_rx_only_irq);
    qtest_add_func("/j784s4-mcspi-prog/rx-only-dma", test_rx_only_dma);
    qtest_add_func("/j784s4-mcspi-prog/turbo-rx-only-irq",
                   test_turbo_rx_only_irq);
    qtest_add_func("/j784s4-mcspi-prog/turbo-rx-only-dma",
                   test_turbo_rx_only_dma);
    qtest_add_func("/j784s4-mcspi-prog/periph-rx-only", test_periph_rx_only);
    qtest_add_func("/j784s4-mcspi-prog/fifo-one-direction",
                   test_fifo_one_direction);
    qtest_add_func("/j784s4-mcspi-prog/fifo-txrx-wcnt", test_fifo_txrx_wcnt);
    qtest_add_func("/j784s4-mcspi-prog/fifo-txrx-nowcnt",
                   test_fifo_txrx_nowcnt);
    qtest_add_func("/j784s4-mcspi-prog/fifo-tx-only", test_fifo_tx_only);
    qtest_add_func("/j784s4-mcspi-prog/fifo-rx-only-wcnt",
                   test_fifo_rx_only_wcnt);
    qtest_add_func("/j784s4-mcspi-prog/fifo-rx-only-nowcnt",
                   test_fifo_rx_only_nowcnt);
    qtest_add_func("/j784s4-mcspi-prog/rx-only-poll", test_rx_only_poll);
    qtest_add_func("/j784s4-mcspi-prog/rx-only-irq-method",
                   test_rx_only_irq_method);
    qtest_add_func("/j784s4-mcspi-prog/txrx-poll", test_txrx_poll);
    return g_test_run();
}
