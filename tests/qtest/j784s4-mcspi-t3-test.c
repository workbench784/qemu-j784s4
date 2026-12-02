/*
 * QTest: J784S4 McSPI behaviours of TRM SPRUJ52E 12.1.5 listed in
 * TRM 12.1.5 that no other McSPI
 * test shows. Expectations from TI's documents only (the TRM text and the
 * register workbook sheet 157 MCSPI0). Test only, no model change.
 *
 * Instances: main_spi0 (MCSPI0) as a controller with spi-logger targets on
 * its bus; the SoC's internal link of TRM 5.5.25.3, MCU_MCSPI2 (controller)
 * -> MCSPI4 (peripheral). Word timing off: a word ends the moment it is
 * loaded.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define SPI0            0x02100000ULL   /* main_spi0 */
#define MCSPI4          0x02140000ULL
#define MCU_MCSPI2      0x40320000ULL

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
#define RX_ONLY         (1u << 12)
#define TX_ONLY         (2u << 12)
#define DMAW            (1u << 14)
#define DMAR            (1u << 15)
#define DPE0            (1u << 16)
#define DPE1            (1u << 17)
#define IS              (1u << 18)
#define FORCE           (1u << 20)
#define FFEW            (1u << 27)
#define FFER            (1u << 28)
#define PINS            (IS | DPE1)     /* D0 out, D1 in */
#define PINS_MIRROR     DPE0            /* D0 in, D1 out: the other end */

#define RXS             (1u << 0)
#define EOT             (1u << 2)
#define TXFFE           (1u << 3)
#define RXFFE           (1u << 5)

#define I_TX_EMPTY(n)       (1u << (4 * (n)))
#define I_TX_UNDERFLOW(n)   (1u << (4 * (n) + 1))
#define I_RX_FULL(n)        (1u << (4 * (n) + 2))
#define I_RX0_OVERFLOW      (1u << 3)
#define I_EOW               (1u << 17)

#define XL_AEL(v)       (v)
#define XL_WCNT(v)      ((v) << 16)

#define GIC_PATH        "/machine/soc/gic"
#define GIC_MCSPI4      188             /* MCSPI4: INTID 220 */
#define SPI0_PATH       "/machine/soc/main_spi0"
#define MCSPI4_PATH     "/machine/soc/main_spi4"

#define L0              "/machine/peripheral/l0"
#define L2              "/machine/peripheral/l2"

static uint32_t rd(QTestState *qts, uint64_t b, uint32_t off)
{
    return qtest_readl(qts, b + off);
}

static void wr(QTestState *qts, uint64_t b, uint32_t off, uint32_t v)
{
    qtest_writel(qts, b + off, v);
}

static void assert_last_tx(QTestState *qts, const char *path, const char *hex)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': 'last-tx' } }", path);

    g_assert_cmpstr(qdict_get_str(r, "return"), ==, hex);
    qobject_unref(r);
}

static int64_t transactions(QTestState *qts, const char *path)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': 'transactions' } }",
                         path);
    int64_t v = qdict_get_int(r, "return");

    qobject_unref(r);
    return v;
}

/*
 * The machine, main_spi0, MCSPI4 and MCU_MCSPI2 soft-reset (SYSCONFIG
 * SOFTRESET); MCU_MCSPI2 a single-channel controller; @extra: more
 * options (targets).
 */
static QTestState *start(const char *extra)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm "
                                  "-global ti-mcspi.bit-timing=off %s",
                                  extra ? extra : "");

    wr(qts, SPI0, SYSCONFIG, 0x15 | 0x2);
    wr(qts, MCSPI4, SYSCONFIG, 0x15 | 0x2);
    wr(qts, MCU_MCSPI2, SYSCONFIG, 0x15 | 0x2);
    wr(qts, MCU_MCSPI2, MODULCTRL, MOD_SINGLE);
    return qts;
}

/* main_spi0 with a logger target on SPIEN0 (l0) answering @pat */
static QTestState *start_spi0(const char *pat)
{
    g_autofree char *extra = g_strdup_printf(
        "-device spi-logger,id=l0,bus=main_spi0,cs=0,pattern=%s", pat);

    return start(extra);
}

/*
 * One controller word on MCU_MCSPI2 channel 0 (SPIEN0 active low, held by
 * FORCE around the word): what MCSPI4 sent back.
 */
static uint32_t cword(QTestState *qts, uint32_t tx)
{
    const uint32_t conf = WL(8) | EPOL | PINS;
    uint32_t rx;

    wr(qts, MCU_MCSPI2, CHCONF(0), conf | FORCE);
    wr(qts, MCU_MCSPI2, CHCTRL(0), 1);
    wr(qts, MCU_MCSPI2, TX(0), tx);
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(0)) & EOT);
    rx = rd(qts, MCU_MCSPI2, RX(0));
    wr(qts, MCU_MCSPI2, CHCTRL(0), 0);
    wr(qts, MCU_MCSPI2, CHCONF(0), conf);
    return rx;
}

/*
 * MCSPI4 as the peripheral (its reset mode, MODULCTRL MS 1) on SPIEN0,
 * active low, 8-bit words, data lines mirroring the controller's; channel
 * 0 enabled, the events of the enable cleared.
 */
static void periph(QTestState *qts, uint32_t extra)
{
    g_assert_cmphex(rd(qts, MCSPI4, MODULCTRL), ==, MOD_MS);
    wr(qts, MCSPI4, CHCONF(0), WL(8) | EPOL | PINS_MIRROR | extra);
    wr(qts, MCSPI4, CHCTRL(0), 1);
    wr(qts, MCSPI4, IRQSTATUS, 0xffffffff);
}

/*
 * 12.1.5.2, Table 12-33: in controller mode SPIDAT[0] and SPIDAT[1]
 * are inputs or outputs by IS, DPE0 and DPE1. With DPE0 and DPE1 both 1
 * the controller transmits on neither line: the target sees 0 for the
 * word written; it still receives on the IS line (SPIDAT[1]). With DPE0
 * 0 again (SPIDAT[0] an output) the word goes out.
 */
static void test_ctrl_no_tx_line(void)
{
    QTestState *qts = start_spi0("a1");

    wr(qts, SPI0, MODULCTRL, 0);        /* automatic SPIEN per word */
    wr(qts, SPI0, CHCONF(0), WL(8) | EPOL | IS | DPE0 | DPE1);
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, TX(0), 0x5a);
    g_assert_true(rd(qts, SPI0, CHSTAT(0)) & EOT);
    assert_last_tx(qts, L0, "00");
    g_assert_cmphex(rd(qts, SPI0, RX(0)), ==, 0xa1);

    wr(qts, SPI0, CHCTRL(0), 0);
    wr(qts, SPI0, CHCONF(0), WL(8) | EPOL | PINS);
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, TX(0), 0x5b);
    assert_last_tx(qts, L0, "5b");
    g_assert_cmphex(rd(qts, SPI0, RX(0)), ==, 0xa1);
    g_assert_cmpint(transactions(qts, L0), ==, 2);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.3.1: in controller mode the McSPI initiates the transfer.
 * In peripheral mode (MS 1, the reset value) an enabled channel with its
 * TX written starts nothing on the bus (no select, no word, no EOT); the
 * word goes out when MODULCTRL makes the module the controller.
 */
static void test_ctrl_initiates(void)
{
    QTestState *qts = start_spi0("a1");

    g_assert_true(rd(qts, SPI0, MODULCTRL) & MOD_MS);
    wr(qts, SPI0, CHCONF(0), WL(8) | EPOL | PINS);
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, TX(0), 0x5a);
    g_assert_false(rd(qts, SPI0, CHSTAT(0)) & EOT);
    g_assert_cmpint(transactions(qts, L0), ==, 0);

    wr(qts, SPI0, MODULCTRL, 0);        /* controller, automatic SPIEN */
    g_assert_true(rd(qts, SPI0, CHSTAT(0)) & EOT);
    g_assert_cmpint(transactions(qts, L0), ==, 1);
    assert_last_tx(qts, L0, "5a");
    g_assert_cmphex(rd(qts, SPI0, RX(0)), ==, 0xa1);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.3.3: controller transmit-only, the hardware disables the
 * RX_FULL event, also for a channel with the receive FIFO (FFER): words go
 * out, nothing enters the FIFO (RXFFE stays 1, RXS 0), no RXx_FULL.
 */
static void test_ctrl_tx_only_fifo_no_rx_full(void)
{
    QTestState *qts = start_spi0("a1b2");

    wr(qts, SPI0, MODULCTRL, MOD_SINGLE);
    wr(qts, SPI0, XFERLEVEL, 0);                /* AFL 0: one byte */
    wr(qts, SPI0, CHCONF(0), WL(8) | EPOL | PINS | TX_ONLY | FFER | FORCE);
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, IRQSTATUS, 0xffffffff);
    wr(qts, SPI0, TX(0), 0x01);
    wr(qts, SPI0, TX(0), 0x02);
    g_assert_true(rd(qts, SPI0, CHSTAT(0)) & EOT);
    g_assert_false(rd(qts, SPI0, IRQSTATUS) & I_RX_FULL(0));
    g_assert_cmphex(rd(qts, SPI0, CHSTAT(0)) & (RXS | RXFFE), ==, RXFFE);
    wr(qts, SPI0, CHCTRL(0), 0);
    wr(qts, SPI0, CHCONF(0), WL(8) | EPOL | PINS);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.3.3: controller transmit-only, the hardware disables the
 * DMA read request, also with the receive FIFO and DMAR set: no rising
 * edge on "dma-rx" 0 for two words. Contrast: transmit-and-receive with
 * the same FIFO setting raises it at the first word (AFL 0).
 */
static void test_ctrl_tx_only_fifo_no_dma_read(void)
{
    QTestState *qts = start_spi0("a1b2");
    const uint32_t conf = WL(8) | EPOL | PINS | FFER | DMAR | FORCE;

    qtest_irq_intercept_out_named(qts, SPI0_PATH, "dma-rx");
    wr(qts, SPI0, MODULCTRL, MOD_SINGLE);
    wr(qts, SPI0, XFERLEVEL, 0);
    wr(qts, SPI0, CHCONF(0), conf | TX_ONLY);
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, TX(0), 0x01);
    wr(qts, SPI0, TX(0), 0x02);
    g_assert_true(rd(qts, SPI0, CHSTAT(0)) & EOT);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 0);

    wr(qts, SPI0, CHCTRL(0), 0);
    wr(qts, SPI0, CHCONF(0), conf);             /* transmit-and-receive */
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, TX(0), 0x03);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 1);
    wr(qts, SPI0, CHCTRL(0), 0);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.3.4: controller receive-only, RXx_FULL is set each time a
 * received word moves from the shift register to RX: cleared after each
 * word, it comes again with the next one (one dummy TX write; each RX
 * read lets the next word in).
 */
static void test_ctrl_rx_only_rx_full_per_word(void)
{
    QTestState *qts = start_spi0("a1b2c3");
    static const uint32_t pat[] = { 0xa1, 0xb2, 0xc3 };

    wr(qts, SPI0, MODULCTRL, MOD_SINGLE);
    wr(qts, SPI0, CHCONF(0), WL(8) | EPOL | PINS | RX_ONLY | FORCE);
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, IRQSTATUS, 0xffffffff);
    wr(qts, SPI0, TX(0), 0);                    /* the dummy write */
    for (int i = 0; i < 3; i++) {
        g_assert_true(rd(qts, SPI0, IRQSTATUS) & I_RX_FULL(0));
        wr(qts, SPI0, IRQSTATUS, I_RX_FULL(0));
        g_assert_false(rd(qts, SPI0, IRQSTATUS) & I_RX_FULL(0));
        g_assert_cmphex(rd(qts, SPI0, RX(0)), ==, pat[i]);
    }
    wr(qts, SPI0, CHCTRL(0), 0);
    wr(qts, SPI0, CHCONF(0), WL(8) | EPOL | PINS);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.3.5.2: keeping SPIEN active (single channel, FORCE) works
 * for every channel and every controller sequence: channel 2 sends two
 * words transmit-only, is disabled, switched to receive-only with FORCE
 * kept and receives two words; the target on SPIEN2 sees all four in one
 * select (one transaction, ended by FORCE 0).
 */
static void test_ctrl_force_any_channel(void)
{
    QTestState *qts = start("-device spi-logger,id=l2,bus=main_spi0,cs=2,"
                            "pattern=a1b2c3");
    const uint32_t conf = WL(8) | EPOL | PINS;

    wr(qts, SPI0, MODULCTRL, MOD_SINGLE);
    wr(qts, SPI0, CHCONF(2), conf | TX_ONLY | FORCE);
    wr(qts, SPI0, CHCTRL(2), 1);
    wr(qts, SPI0, TX(2), 0x11);
    wr(qts, SPI0, TX(2), 0x22);
    g_assert_true(rd(qts, SPI0, CHSTAT(2)) & EOT);
    wr(qts, SPI0, CHCTRL(2), 0);
    wr(qts, SPI0, CHCONF(2), conf | RX_ONLY | FORCE);
    wr(qts, SPI0, CHCTRL(2), 1);
    wr(qts, SPI0, TX(2), 0);                    /* the dummy write */
    g_assert_cmphex(rd(qts, SPI0, RX(2)), ==, 0xc3);
    g_assert_true(rd(qts, SPI0, CHSTAT(2)) & RXS);  /* the next word */
    wr(qts, SPI0, CHCTRL(2), 0);
    g_assert_cmpint(transactions(qts, L2), ==, 0);
    wr(qts, SPI0, CHCONF(2), conf);             /* FORCE 0: deselect */
    g_assert_cmpint(transactions(qts, L2), ==, 1);
    assert_last_tx(qts, L2, "11220000");
    qtest_quit(qts);
}

/*
 * 12.1.5.3.4.3: a peripheral in transmit-only mode keeps receiving,
 * also into the receive FIFO (FFER): the word arrives in the FIFO and
 * RX0_FULL is set (AFL 0), which is why software must mask it.
 */
static void test_periph_tx_only_fifo_rx_full(void)
{
    QTestState *qts = start(NULL);

    periph(qts, TX_ONLY | FFER);
    wr(qts, MCSPI4, TX(0), 0x11);
    g_assert_cmphex(cword(qts, 0x5a), ==, 0x11);
    g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_RX_FULL(0));
    g_assert_cmphex(rd(qts, MCSPI4, CHSTAT(0)) & (RXS | RXFFE), ==, RXS);
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x5a);
    g_assert_true(rd(qts, MCSPI4, CHSTAT(0)) & RXFFE);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.4.3: a peripheral in transmit-only mode with the receive
 * FIFO and DMAR makes DMA read requests (why software must disable them):
 * up when the word is in the FIFO, down at the RX_0 read.
 */
static void test_periph_tx_only_fifo_dma_read(void)
{
    QTestState *qts = start(NULL);

    qtest_irq_intercept_out_named(qts, MCSPI4_PATH, "dma-rx");
    periph(qts, TX_ONLY | FFER | DMAR);
    wr(qts, MCSPI4, TX(0), 0x11);
    g_assert_false(qtest_get_irq(qts, 0));
    cword(qts, 0x5a);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 1);
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x5a);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

/*
 * 12.1.5.3.4.4: a peripheral in receive-only mode still raises
 * TX0_EMPTY (why software must mask it): at the enable, and again when a
 * word takes TX_0 into the shift register.
 */
static void test_periph_rx_only_tx_empty(void)
{
    QTestState *qts = start(NULL);

    wr(qts, MCSPI4, CHCONF(0), WL(8) | EPOL | PINS_MIRROR | RX_ONLY);
    wr(qts, MCSPI4, IRQSTATUS, 0xffffffff);
    wr(qts, MCSPI4, CHCTRL(0), 1);
    g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_TX_EMPTY(0));
    wr(qts, MCSPI4, IRQSTATUS, 0xffffffff);
    wr(qts, MCSPI4, TX(0), 0x3c);
    g_assert_false(rd(qts, MCSPI4, IRQSTATUS) & I_TX_EMPTY(0));
    g_assert_cmphex(cword(qts, 0x11), ==, 0x3c);
    g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_TX_EMPTY(0));
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x11);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.4.4: a peripheral in receive-only mode with DMAW still
 * makes DMA write requests (why software must disable them): up at the
 * enable (TX_0 empty), down at the TX_0 write, up again when a word has
 * taken TX_0 into the shift register.
 */
static void test_periph_rx_only_dma_write(void)
{
    QTestState *qts = start(NULL);

    qtest_irq_intercept_out_named(qts, MCSPI4_PATH, "dma-tx");
    wr(qts, MCSPI4, CHCONF(0), WL(8) | EPOL | PINS_MIRROR | RX_ONLY | DMAW);
    g_assert_false(qtest_get_irq(qts, 0));
    wr(qts, MCSPI4, CHCTRL(0), 1);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 1);
    wr(qts, MCSPI4, TX(0), 0x3c);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(cword(qts, 0x11), ==, 0x3c);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 2);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.7.1.1, 12.1.5.3.6: with the transmit FIFO, the TXx_EMPTY
 * of the enable needs room for AEL + 1 bytes: AEL 63 gives it when the
 * transmit direction has the whole 64 bytes (FFEW alone), not when it has
 * 32 (FFER and FFEW); AEL 31 then gives it.
 */
static void test_ctrl_fifo_enable_tx_empty_ael(void)
{
    QTestState *qts = start_spi0("ff");
    const uint32_t conf = WL(8) | EPOL | PINS | TX_ONLY | FORCE;

    wr(qts, SPI0, MODULCTRL, MOD_SINGLE);
    wr(qts, SPI0, XFERLEVEL, XL_AEL(63));
    wr(qts, SPI0, CHCONF(0), conf | FFEW);
    wr(qts, SPI0, IRQSTATUS, 0xffffffff);
    wr(qts, SPI0, CHCTRL(0), 1);
    g_assert_true(rd(qts, SPI0, IRQSTATUS) & I_TX_EMPTY(0));

    wr(qts, SPI0, CHCTRL(0), 0);
    wr(qts, SPI0, CHCONF(0), conf | FFEW | FFER);
    wr(qts, SPI0, IRQSTATUS, 0xffffffff);
    wr(qts, SPI0, CHCTRL(0), 1);
    g_assert_false(rd(qts, SPI0, IRQSTATUS) & I_TX_EMPTY(0));

    wr(qts, SPI0, CHCTRL(0), 0);
    wr(qts, SPI0, XFERLEVEL, XL_AEL(31));
    wr(qts, SPI0, IRQSTATUS, 0xffffffff);
    wr(qts, SPI0, CHCTRL(0), 1);
    g_assert_true(rd(qts, SPI0, IRQSTATUS) & I_TX_EMPTY(0));
    wr(qts, SPI0, CHCTRL(0), 0);
    wr(qts, SPI0, CHCONF(0), WL(8) | EPOL | PINS);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.7.1.1: enabling a channel raises TXx_EMPTY except in
 * controller receive-only mode, also with the transmit FIFO (FFEW): no
 * TXx_EMPTY from the empty FIFO. Contrast: transmit-and-receive with the
 * same FIFO setting raises it.
 */
static void test_ctrl_rx_only_fifo_no_tx_empty(void)
{
    QTestState *qts = start_spi0("ff");
    const uint32_t conf = WL(8) | EPOL | PINS | FFEW | FORCE;

    wr(qts, SPI0, MODULCTRL, MOD_SINGLE);
    wr(qts, SPI0, XFERLEVEL, 0);
    wr(qts, SPI0, CHCONF(0), conf | RX_ONLY);
    wr(qts, SPI0, IRQSTATUS, 0xffffffff);
    wr(qts, SPI0, CHCTRL(0), 1);
    g_assert_false(rd(qts, SPI0, IRQSTATUS) & I_TX_EMPTY(0));

    wr(qts, SPI0, CHCTRL(0), 0);
    wr(qts, SPI0, CHCONF(0), conf);
    wr(qts, SPI0, IRQSTATUS, 0xffffffff);
    wr(qts, SPI0, CHCTRL(0), 1);
    g_assert_true(rd(qts, SPI0, IRQSTATUS) & I_TX_EMPTY(0));
    wr(qts, SPI0, CHCTRL(0), 0);
    wr(qts, SPI0, CHCONF(0), WL(8) | EPOL | PINS);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.7.1.2: TXx_UNDERFLOW is an event of an enabled channel.
 * Multichannel, channels 0 and 1 transmit-only: with channel 1 enabled,
 * loaded once and empty, a channel 0 word passing it over raises
 * TX1_UNDERFLOW; once channel 1 is disabled, it does not.
 */
static void test_ctrl_no_underflow_disabled(void)
{
    QTestState *qts = start_spi0("ff");
    const uint32_t conf = WL(8) | EPOL | PINS | TX_ONLY;

    wr(qts, SPI0, MODULCTRL, 0);                /* multichannel */
    wr(qts, SPI0, CHCONF(0), conf);
    wr(qts, SPI0, CHCONF(1), conf);
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, CHCTRL(1), 1);
    wr(qts, SPI0, TX(1), 0x11);
    wr(qts, SPI0, TX(0), 0x22);
    wr(qts, SPI0, IRQSTATUS, 0xffffffff);
    wr(qts, SPI0, TX(0), 0x23);
    g_assert_true(rd(qts, SPI0, IRQSTATUS) & I_TX_UNDERFLOW(1));

    wr(qts, SPI0, IRQSTATUS, 0xffffffff);
    wr(qts, SPI0, CHCTRL(1), 0);
    wr(qts, SPI0, TX(0), 0x24);
    wr(qts, SPI0, TX(0), 0x25);
    g_assert_true(rd(qts, SPI0, CHSTAT(0)) & EOT);
    g_assert_false(rd(qts, SPI0, IRQSTATUS) & I_TX_UNDERFLOW(1));
    qtest_quit(qts);
}

/*
 * 12.1.5.3.7.2.2: a peripheral's TX0_UNDERFLOW is set at every word
 * that finds TX_0 not reloaded, not only at the first: cleared, it comes
 * again with the next such word (the old TX_0 goes out each time).
 */
static void test_periph_underflow_each_word(void)
{
    QTestState *qts = start(NULL);

    periph(qts, 0);
    wr(qts, MCSPI4, TX(0), 0x3c);
    g_assert_cmphex(cword(qts, 0x11), ==, 0x3c);
    g_assert_false(rd(qts, MCSPI4, IRQSTATUS) & I_TX_UNDERFLOW(0));
    g_assert_cmphex(cword(qts, 0x12), ==, 0x3c);
    g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_TX_UNDERFLOW(0));
    wr(qts, MCSPI4, IRQSTATUS, I_TX_UNDERFLOW(0));
    g_assert_false(rd(qts, MCSPI4, IRQSTATUS) & I_TX_UNDERFLOW(0));
    g_assert_cmphex(cword(qts, 0x13), ==, 0x3c);
    g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_TX_UNDERFLOW(0));
    qtest_quit(qts);
}

/*
 * 12.1.5.3.7.2.4: RX0_OVERFLOW also in peripheral receive-only mode
 * (TRM 1): a word arriving with RX_0 unread sets it; RX_0 holds the new
 * word.
 */
static void test_periph_rx_only_overflow(void)
{
    QTestState *qts = start(NULL);

    periph(qts, RX_ONLY);
    wr(qts, MCSPI4, TX(0), 0x3c);
    cword(qts, 0x11);
    g_assert_true(rd(qts, MCSPI4, CHSTAT(0)) & RXS);
    g_assert_false(rd(qts, MCSPI4, IRQSTATUS) & I_RX0_OVERFLOW);
    cword(qts, 0x22);
    g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_RX0_OVERFLOW);
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x22);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.7.2.5: a peripheral's EOW (WCNT 2, receive FIFO) drives
 * MCSPI4's interrupt line when enabled; clearing the other status bits
 * leaves it high; only writing EOW with 1 clears it and drops the line.
 */
static void test_periph_eow_line(void)
{
    QTestState *qts = start(NULL);

    qtest_irq_intercept_in(qts, GIC_PATH);
    wr(qts, MCSPI4, XFERLEVEL, XL_WCNT(2));
    periph(qts, FFER);
    wr(qts, MCSPI4, IRQENABLE, I_EOW);
    wr(qts, MCSPI4, TX(0), 0x3c);
    cword(qts, 0x11);
    g_assert_false(rd(qts, MCSPI4, IRQSTATUS) & I_EOW);
    g_assert_false(qtest_get_irq(qts, GIC_MCSPI4));
    cword(qts, 0x22);
    g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_EOW);
    g_assert_true(qtest_get_irq(qts, GIC_MCSPI4));
    wr(qts, MCSPI4, IRQSTATUS, ~I_EOW);
    g_assert_cmphex(rd(qts, MCSPI4, IRQSTATUS), ==, I_EOW);
    g_assert_true(qtest_get_irq(qts, GIC_MCSPI4));
    wr(qts, MCSPI4, IRQSTATUS, I_EOW);
    g_assert_cmphex(rd(qts, MCSPI4, IRQSTATUS), ==, 0);
    g_assert_false(qtest_get_irq(qts, GIC_MCSPI4));
    qtest_quit(qts);
}

/*
 * 12.1.5.3.7.3 step 1, 12.1.5.3.7.4: software reads IRQSTATUS to see
 * which events occurred; the read changes nothing: the same bits on every
 * read, until they are written with 1.
 */
static void test_irqstatus_read_keeps(void)
{
    QTestState *qts = start_spi0("a1");
    uint32_t v;

    wr(qts, SPI0, MODULCTRL, MOD_SINGLE);
    wr(qts, SPI0, CHCONF(0), WL(8) | EPOL | PINS | FORCE);
    wr(qts, SPI0, IRQSTATUS, 0xffffffff);
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, TX(0), 0x5a);
    v = rd(qts, SPI0, IRQSTATUS);
    g_assert_cmphex(v & (I_TX_EMPTY(0) | I_RX_FULL(0)), ==,
                    I_TX_EMPTY(0) | I_RX_FULL(0));
    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(rd(qts, SPI0, IRQSTATUS), ==, v);
    }
    wr(qts, SPI0, IRQSTATUS, I_TX_EMPTY(0));
    g_assert_cmphex(rd(qts, SPI0, IRQSTATUS), ==, v & ~I_TX_EMPTY(0));
    g_assert_cmphex(rd(qts, SPI0, IRQSTATUS), ==, v & ~I_TX_EMPTY(0));
    wr(qts, SPI0, CHCTRL(0), 0);
    wr(qts, SPI0, CHCONF(0), WL(8) | EPOL | PINS);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.6.3, 12.1.5.4.1.1.8.3: with WCNT 0 software ends a FIFO
 * transfer by disabling the channel: after EN 0 no word is shifted,
 * also those still in the transmit FIFO, even once the hold on them
 * (RX full, rule 3) is gone.
 */
static void test_ctrl_disable_stops_fifo(void)
{
    QTestState *qts = start_spi0("a1");

    wr(qts, SPI0, MODULCTRL, 0);        /* automatic SPIEN: one per word */
    wr(qts, SPI0, XFERLEVEL, 0);
    wr(qts, SPI0, CHCONF(0), WL(8) | EPOL | PINS | FFEW);
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, TX(0), 0x01);         /* out; RX now full */
    wr(qts, SPI0, TX(0), 0x02);         /* these wait in the FIFO */
    wr(qts, SPI0, TX(0), 0x03);
    g_assert_cmpint(transactions(qts, L0), ==, 1);
    g_assert_false(rd(qts, SPI0, CHSTAT(0)) & TXFFE);
    wr(qts, SPI0, CHCTRL(0), 0);
    g_assert_cmphex(rd(qts, SPI0, RX(0)), ==, 0xa1);
    g_assert_false(rd(qts, SPI0, CHSTAT(0)) & RXS);
    g_assert_cmpint(transactions(qts, L0), ==, 1);
    g_assert_false(rd(qts, SPI0, CHSTAT(0)) & TXFFE);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-mcspi-t3/ctrl-no-tx-line", test_ctrl_no_tx_line);
    qtest_add_func("/j784s4-mcspi-t3/ctrl-initiates", test_ctrl_initiates);
    qtest_add_func("/j784s4-mcspi-t3/ctrl-tx-only-fifo-no-rx-full",
                   test_ctrl_tx_only_fifo_no_rx_full);
    qtest_add_func("/j784s4-mcspi-t3/ctrl-tx-only-fifo-no-dma-read",
                   test_ctrl_tx_only_fifo_no_dma_read);
    qtest_add_func("/j784s4-mcspi-t3/ctrl-rx-only-rx-full-per-word",
                   test_ctrl_rx_only_rx_full_per_word);
    qtest_add_func("/j784s4-mcspi-t3/ctrl-force-any-channel",
                   test_ctrl_force_any_channel);
    qtest_add_func("/j784s4-mcspi-t3/periph-tx-only-fifo-rx-full",
                   test_periph_tx_only_fifo_rx_full);
    qtest_add_func("/j784s4-mcspi-t3/periph-tx-only-fifo-dma-read",
                   test_periph_tx_only_fifo_dma_read);
    qtest_add_func("/j784s4-mcspi-t3/periph-rx-only-tx-empty",
                   test_periph_rx_only_tx_empty);
    qtest_add_func("/j784s4-mcspi-t3/periph-rx-only-dma-write",
                   test_periph_rx_only_dma_write);
    qtest_add_func("/j784s4-mcspi-t3/ctrl-fifo-enable-tx-empty-ael",
                   test_ctrl_fifo_enable_tx_empty_ael);
    qtest_add_func("/j784s4-mcspi-t3/ctrl-rx-only-fifo-no-tx-empty",
                   test_ctrl_rx_only_fifo_no_tx_empty);
    qtest_add_func("/j784s4-mcspi-t3/ctrl-no-underflow-disabled",
                   test_ctrl_no_underflow_disabled);
    qtest_add_func("/j784s4-mcspi-t3/periph-underflow-each-word",
                   test_periph_underflow_each_word);
    qtest_add_func("/j784s4-mcspi-t3/periph-rx-only-overflow",
                   test_periph_rx_only_overflow);
    qtest_add_func("/j784s4-mcspi-t3/periph-eow-line", test_periph_eow_line);
    qtest_add_func("/j784s4-mcspi-t3/irqstatus-read-keeps",
                   test_irqstatus_read_keeps);
    qtest_add_func("/j784s4-mcspi-t3/ctrl-disable-stops-fifo",
                   test_ctrl_disable_stops_fifo);
    return g_test_run();
}
