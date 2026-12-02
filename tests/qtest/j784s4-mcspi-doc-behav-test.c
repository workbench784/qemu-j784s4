/*
 * QTest: J784S4 McSPI behaviours of TRM SPRUJ52E 12.1.5.1-12.1.5.3 listed in
 * TRM 12.1.5.3 that no other
 * McSPI test shows. Expectations from TI's documents only (the TRM text
 * and the register workbook sheet 157 MCSPI0).
 *
 * Instances: main_spi0 (MCSPI0) as a controller with spi-logger targets on
 * its bus; the SoC's internal links of TRM 5.5.25.3, MCU_MCSPI2 (controller)
 * -> MCSPI4 (peripheral) and MCSPI3 (controller) -> MCU_MCSPI1
 * (peripheral). Word timing off: a word ends the moment it is loaded.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define SPI0            0x02100000ULL   /* main_spi0 */
#define MCSPI3          0x02130000ULL
#define MCSPI4          0x02140000ULL
#define MCU_MCSPI1      0x40310000ULL
#define MCU_MCSPI2      0x40320000ULL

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

#define MOD_SINGLE      (1u << 0)
#define MOD_PIN34       (1u << 1)
#define MOD_MS          (1u << 2)
#define MOD_SYSTEST     (1u << 3)
#define MOD_MOA         (1u << 7)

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
#define SBE             (1u << 23)
#define SBPOL           (1u << 24)
#define FFEW            (1u << 27)
#define FFER            (1u << 28)
#define PINS            (IS | DPE1)     /* D0 out, D1 in */
#define PINS_MIRROR     DPE0            /* D0 in, D1 out: the other end */

#define SYST_SPIENDIR   (1u << 10)

#define RXS             (1u << 0)
#define TXS             (1u << 1)
#define EOT             (1u << 2)
#define TXFFE           (1u << 3)
#define TXFFF           (1u << 4)
#define RXFFE           (1u << 5)
#define RXFFF           (1u << 6)
#define FIFO_BITS       (TXFFE | TXFFF | RXFFE | RXFFF)

#define I_TX_EMPTY(n)       (1u << (4 * (n)))
#define I_TX_UNDERFLOW(n)   (1u << (4 * (n) + 1))
#define I_RX_FULL(n)        (1u << (4 * (n) + 2))
#define I_RX0_OVERFLOW      (1u << 3)
#define I_EOW               (1u << 17)

#define XL_AEL(v)       (v)
#define XL_AFL(v)       ((v) << 8)
#define XL_WCNT(v)      ((v) << 16)

#define GIC_PATH        "/machine/soc/gic"
#define GIC_SPI0        184             /* MCSPI0: INTID 216 */
#define GIC_MCSPI4      188             /* MCSPI4: INTID 220 */
#define MCSPI4_PATH     "/machine/soc/main_spi4"

#define L0              "/machine/peripheral/l0"
#define L1              "/machine/peripheral/l1"

static uint32_t rd(QTestState *qts, uint64_t b, uint32_t off)
{
    return qtest_readl(qts, b + off);
}

static void wr(QTestState *qts, uint64_t b, uint32_t off, uint32_t v)
{
    qtest_writel(qts, b + off, v);
}

static QDict *qom_get(QTestState *qts, const char *path, const char *prop)
{
    return qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                     "{ 'path': %s, 'property': %s } }", path, prop);
}

static void assert_last_tx(QTestState *qts, const char *path, const char *hex)
{
    QDict *r = qom_get(qts, path, "last-tx");

    g_assert_cmpstr(qdict_get_str(r, "return"), ==, hex);
    qobject_unref(r);
}

static int64_t transactions(QTestState *qts, const char *path)
{
    QDict *r = qom_get(qts, path, "transactions");
    int64_t v = qdict_get_int(r, "return");

    qobject_unref(r);
    return v;
}

/*
 * The machine, every McSPI used here soft-reset (SYSCONFIG SOFTRESET);
 * MCU_MCSPI2 a single-channel controller; @extra: more options (targets).
 */
static QTestState *start(const char *extra)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm "
                                  "-global ti-mcspi.bit-timing=off %s",
                                  extra ? extra : "");
    static const uint64_t insts[] = {
        SPI0, MCSPI3, MCSPI4, MCU_MCSPI1, MCU_MCSPI2,
    };

    for (int i = 0; i < ARRAY_SIZE(insts); i++) {
        wr(qts, insts[i], SYSCONFIG, 0x15 | 0x2);
    }
    wr(qts, MCU_MCSPI2, MODULCTRL, MOD_SINGLE);
    return qts;
}

/* main_spi0 with logger targets on SPIEN0 (l0) and SPIEN1 (l1) */
static QTestState *start_spi0(const char *pat0, const char *pat1)
{
    g_autofree char *extra = g_strdup_printf(
        "-device spi-logger,id=l0,bus=main_spi0,cs=0,pattern=%s "
        "-device spi-logger,id=l1,bus=main_spi0,cs=1,pattern=%s",
        pat0, pat1);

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
 * active low, 8-bit words, data lines mirroring the controller's (it
 * receives on SPIDAT[0], sends on SPIDAT[1]); channel 0 enabled, the
 * events of the enable cleared.
 */
static void periph(QTestState *qts, uint32_t extra)
{
    g_assert_cmphex(rd(qts, MCSPI4, MODULCTRL), ==, MOD_MS);
    wr(qts, MCSPI4, CHCONF(0), WL(8) | EPOL | PINS_MIRROR | extra);
    wr(qts, MCSPI4, CHCTRL(0), 1);
    wr(qts, MCSPI4, IRQSTATUS, 0xffffffff);
}

/*
 * 12.1.5.2, Table 12-34: in peripheral mode SPIDAT[0] and SPIDAT[1]
 * are input or output by CHCONF_0 IS, DPE0 and DPE1. Mirroring the
 * controller (which sends on SPIDAT[0] and receives on SPIDAT[1]): IS 0
 * receives on SPIDAT[0], DPE1 0 sends on SPIDAT[1]: the words cross. With
 * DPE0 and DPE1 both 1 the peripheral sends on neither line: its TX_0
 * word does not reach the controller; it still receives.
 */
static void test_periph_data_lines(void)
{
    QTestState *qts = start(NULL);

    periph(qts, 0);
    wr(qts, MCSPI4, TX(0), 0x3c);
    g_assert_cmphex(cword(qts, 0x5a), ==, 0x3c);
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x5a);

    wr(qts, MCSPI4, CHCTRL(0), 0);
    wr(qts, MCSPI4, CHCONF(0), WL(8) | EPOL | DPE0 | DPE1);
    wr(qts, MCSPI4, CHCTRL(0), 1);
    wr(qts, MCSPI4, TX(0), 0x3d);
    g_assert_cmphex(cword(qts, 0x5b), !=, 0x3d);
    g_assert_true(rd(qts, MCSPI4, CHSTAT(0)) & RXS);
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x5b);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.3.2: in multichannel mode each word is shifted with its
 * own channel's configuration: channel 0 with 8-bit words, channel 1 with
 * 12-bit words and a start bit (SBE, SBPOL 1: 13 bits, two bytes on the
 * bus), taking turns; each word in its own select (automatic SPIEN).
 */
static void test_ctrl_own_config(void)
{
    QTestState *qts = start_spi0("ff", "ff");

    wr(qts, SPI0, MODULCTRL, 0);                    /* multichannel */
    wr(qts, SPI0, CHCONF(0), WL(8) | EPOL | PINS | TX_ONLY);
    wr(qts, SPI0, CHCONF(1), WL(12) | EPOL | PINS | TX_ONLY | SBE | SBPOL);
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, CHCTRL(1), 1);
    wr(qts, SPI0, TX(0), 0xab);
    wr(qts, SPI0, TX(1), 0xabc);
    wr(qts, SPI0, TX(0), 0xcd);
    g_assert_true(rd(qts, SPI0, CHSTAT(0)) & EOT);
    g_assert_true(rd(qts, SPI0, CHSTAT(1)) & EOT);
    g_assert_cmpint(transactions(qts, L0), ==, 2);
    g_assert_cmpint(transactions(qts, L1), ==, 1);
    assert_last_tx(qts, L0, "cd");
    assert_last_tx(qts, L1, "1abc");
    qtest_quit(qts);
}

/*
 * 12.1.5.3.3.3: controller transmit-only: "transmission starts only
 * after data is loaded" into TX: the enabled channel shifts nothing (EOT
 * 0, the selected target sees no byte) until TX is written.
 */
static void test_ctrl_tx_only_waits(void)
{
    QTestState *qts = start_spi0("ff", "ff");
    const uint32_t conf = WL(8) | EPOL | PINS | TX_ONLY;

    wr(qts, SPI0, MODULCTRL, MOD_SINGLE);
    wr(qts, SPI0, CHCONF(0), conf | FORCE);
    wr(qts, SPI0, CHCTRL(0), 1);
    g_assert_cmphex(rd(qts, SPI0, CHSTAT(0)) & (TXS | EOT), ==, TXS);
    wr(qts, SPI0, CHCONF(0), conf);                 /* select off */
    g_assert_cmpint(transactions(qts, L0), ==, 0);  /* not a byte */
    wr(qts, SPI0, CHCONF(0), conf | FORCE);
    g_assert_false(rd(qts, SPI0, CHSTAT(0)) & EOT);
    wr(qts, SPI0, TX(0), 0x42);
    g_assert_true(rd(qts, SPI0, CHSTAT(0)) & EOT);
    wr(qts, SPI0, CHCTRL(0), 0);
    wr(qts, SPI0, CHCONF(0), conf);
    g_assert_cmpint(transactions(qts, L0), ==, 1);
    assert_last_tx(qts, L0, "42");
    qtest_quit(qts);
}

/*
 * 12.1.5.3.3.5: single-channel controller in 3-pin mode (PIN34 1,
 * SPIEN not used) with the transmit FIFO: the FIFO writes start the
 * transfer, no FORCE involved.
 */
static void test_ctrl_pin34_fifo_start(void)
{
    QTestState *qts = start_spi0("ff", "ff");

    wr(qts, SPI0, MODULCTRL, MOD_SINGLE | MOD_PIN34);
    wr(qts, SPI0, CHCONF(0), WL(8) | PINS | TX_ONLY | FFEW);
    wr(qts, SPI0, CHCTRL(0), 1);
    g_assert_false(rd(qts, SPI0, CHSTAT(0)) & EOT);
    wr(qts, SPI0, TX(0), 0x31);
    wr(qts, SPI0, TX(0), 0x32);
    g_assert_cmphex(rd(qts, SPI0, CHSTAT(0)) & (EOT | TXFFE), ==,
                    EOT | TXFFE);
    wr(qts, SPI0, CHCTRL(0), 0);
    assert_last_tx(qts, L0, "3132");
    qtest_quit(qts);
}

/*
 * 12.1.5.3.3.5.2: single-channel controller, 4-pin: with EPOL 0
 * writing FORCE 1 drives SPIEN[i] high and FORCE 0 drives it low; with
 * EPOL 1 the opposite. The line levels are
 * read where they arrive: MCSPI3's SPIEN lines are MCU_MCSPI1's select
 * inputs (TRM 5.5.25.3), and MCU_MCSPI1 in system test mode with SPIENDIR
 * input reads them in SYST SPIEN_0-3 (sheet 157 MCSPI_SYST).
 */
static uint32_t spien_levels(QTestState *qts)
{
    return rd(qts, MCU_MCSPI1, SYST) & 0xf;
}

static void test_ctrl_force_levels(void)
{
    QTestState *qts = start(NULL);
    const uint32_t conf = WL(8) | PINS;

    wr(qts, MCU_MCSPI1, MODULCTRL, MOD_MS | MOD_SYSTEST);
    wr(qts, MCU_MCSPI1, SYST, SYST_SPIENDIR);
    wr(qts, MCSPI3, MODULCTRL, MOD_SINGLE);
    wr(qts, MCSPI3, CHCONF(0), conf);               /* EPOL 0, FORCE 0 */
    g_assert_cmphex(spien_levels(qts) & 0x1, ==, 0);
    wr(qts, MCSPI3, CHCONF(0), conf | FORCE);
    g_assert_cmphex(spien_levels(qts) & 0x1, ==, 0x1);
    wr(qts, MCSPI3, CHCONF(0), conf);
    g_assert_cmphex(spien_levels(qts) & 0x1, ==, 0);

    /* any channel: channel 2's line */
    wr(qts, MCSPI3, CHCONF(2), conf | FORCE);
    g_assert_cmphex(spien_levels(qts) & 0x5, ==, 0x4);
    wr(qts, MCSPI3, CHCONF(2), conf);
    g_assert_cmphex(spien_levels(qts) & 0x5, ==, 0);

    /* EPOL 1: FORCE 0 high, FORCE 1 low */
    wr(qts, MCSPI3, CHCONF(0), conf | EPOL);
    g_assert_cmphex(spien_levels(qts) & 0x1, ==, 0x1);
    wr(qts, MCSPI3, CHCONF(0), conf | EPOL | FORCE);
    g_assert_cmphex(spien_levels(qts) & 0x1, ==, 0);
    wr(qts, MCSPI3, CHCONF(0), conf | EPOL);
    g_assert_cmphex(spien_levels(qts) & 0x1, ==, 0x1);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.3.6: start-bit mode is available only in controller mode:
 * a peripheral with CHCONF_0 SBE (and SBPOL) set exchanges plain 8-bit
 * words with a controller that sends no start bit.
 */
static void test_periph_no_start_bit(void)
{
    QTestState *qts = start(NULL);

    periph(qts, SBE | SBPOL);
    wr(qts, MCSPI4, TX(0), 0xa5);
    g_assert_cmphex(cword(qts, 0x3c), ==, 0xa5);
    g_assert_true(rd(qts, MCSPI4, CHSTAT(0)) & RXS);
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x3c);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.4.2, 12.1.5.3.8: a peripheral's channel 0 makes DMA write
 * requests: none while disabled, asserted with TX_0 empty once enabled,
 * down when TX_0 is loaded, up again when a word has taken TX_0 into the
 * shift register, down at the disable.
 */
static void test_periph_dma_write(void)
{
    QTestState *qts = start(NULL);

    qtest_irq_intercept_out_named(qts, MCSPI4_PATH, "dma-tx");
    wr(qts, MCSPI4, CHCONF(0), WL(8) | EPOL | PINS_MIRROR | DMAW);
    g_assert_false(qtest_get_irq(qts, 0));
    wr(qts, MCSPI4, CHCTRL(0), 1);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 1);
    wr(qts, MCSPI4, TX(0), 0x11);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmphex(cword(qts, 0x5a), ==, 0x11);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 2);
    wr(qts, MCSPI4, CHCTRL(0), 0);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

/*
 * 12.1.5.3.4.2, 12.1.5.3.8: the DMA read request of a peripheral's
 * channel 0: up when a word has arrived in RX_0, down when RX_0 is read.
 */
static void test_periph_dma_read(void)
{
    QTestState *qts = start(NULL);

    qtest_irq_intercept_out_named(qts, MCSPI4_PATH, "dma-rx");
    periph(qts, DMAR);
    wr(qts, MCSPI4, TX(0), 0x11);
    g_assert_false(qtest_get_irq(qts, 0));
    cword(qts, 0x5a);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 1);
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x5a);
    g_assert_false(qtest_get_irq(qts, 0));
    wr(qts, MCSPI4, TX(0), 0x12);
    cword(qts, 0x5b);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 2);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.4.3: for a peripheral in transmit-only mode (TRM 2) TI
 * has software disable RX0_FULL, RX0_OVERFLOW and the DMA read request
 * "due to the state of the MCSPI_RX_0 register": RX_0 still takes each
 * word, RX0_FULL comes, and a word arriving while RX_0 is unread sets
 * RX0_OVERFLOW (contrast: a controller in transmit-only mode masks them
 * itself, 12.1.5.3.3.3).
 */
static void test_periph_tx_only_rx_state(void)
{
    QTestState *qts = start(NULL);

    periph(qts, TX_ONLY);
    wr(qts, MCSPI4, TX(0), 0x11);
    g_assert_cmphex(cword(qts, 0x5a), ==, 0x11);
    g_assert_true(rd(qts, MCSPI4, CHSTAT(0)) & RXS);
    g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_RX_FULL(0));
    g_assert_false(rd(qts, MCSPI4, IRQSTATUS) & I_RX0_OVERFLOW);
    wr(qts, MCSPI4, TX(0), 0x12);
    g_assert_cmphex(cword(qts, 0x5b), ==, 0x12);
    g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_RX0_OVERFLOW);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.6: in round-robin mode the FIFO serves one channel, the
 * one with FFER/FFEW (channel 0 here); channel 1 keeps its own TX and RX
 * registers (RXS, RX1_FULL, no FIFO status bits) between channel 0's
 * FIFO words.
 */
static void test_fifo_round_robin(void)
{
    QTestState *qts = start_spi0("a1", "d4");
    const uint32_t conf = WL(8) | EPOL | PINS;

    wr(qts, SPI0, MODULCTRL, 0);                    /* multichannel */
    wr(qts, SPI0, CHCONF(0), conf | FFER | FFEW);
    wr(qts, SPI0, CHCONF(1), conf);
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, CHCTRL(1), 1);
    wr(qts, SPI0, IRQSTATUS, 0xffffffff);
    wr(qts, SPI0, TX(0), 0x10);
    wr(qts, SPI0, TX(1), 0x20);
    wr(qts, SPI0, TX(0), 0x11);
    /* channel 0: both words in its receive FIFO */
    g_assert_false(rd(qts, SPI0, CHSTAT(0)) & RXFFE);
    g_assert_true(rd(qts, SPI0, CHSTAT(0)) & TXFFE);
    /* channel 1: its RX register */
    g_assert_cmphex(rd(qts, SPI0, CHSTAT(1)) & (RXS | FIFO_BITS), ==, RXS);
    g_assert_true(rd(qts, SPI0, IRQSTATUS) & I_RX_FULL(1));
    g_assert_cmphex(rd(qts, SPI0, RX(1)), ==, 0xd4);
    g_assert_false(rd(qts, SPI0, CHSTAT(1)) & RXS);
    g_assert_cmphex(rd(qts, SPI0, RX(0)), ==, 0xa1);
    g_assert_cmphex(rd(qts, SPI0, RX(0)), ==, 0xa1);
    g_assert_true(rd(qts, SPI0, CHSTAT(0)) & RXFFE);
    g_assert_cmpint(transactions(qts, L0), ==, 2);
    g_assert_cmpint(transactions(qts, L1), ==, 1);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.6.1, 12.1.5.3.6.2: AFL is used with FFER, AEL with FFEW;
 * on a channel without the FIFO, XFERLEVEL AFL 3 / AEL 3 (four bytes)
 * change nothing: RX0_FULL and TX0_EMPTY come at every word.
 */
static void test_levels_need_fifo(void)
{
    QTestState *qts = start_spi0("a1b2", "ff");
    const uint32_t conf = WL(8) | EPOL | PINS;

    wr(qts, SPI0, MODULCTRL, MOD_SINGLE);
    wr(qts, SPI0, XFERLEVEL, XL_AFL(3) | XL_AEL(3));
    wr(qts, SPI0, CHCONF(0), conf | FORCE);
    wr(qts, SPI0, CHCTRL(0), 1);
    for (int i = 0; i < 2; i++) {
        wr(qts, SPI0, IRQSTATUS, 0xffffffff);
        wr(qts, SPI0, TX(0), 0x01 + i);
        g_assert_cmphex(rd(qts, SPI0, IRQSTATUS) &
                        (I_RX_FULL(0) | I_TX_EMPTY(0)), ==,
                        I_RX_FULL(0) | I_TX_EMPTY(0));
        g_assert_cmphex(rd(qts, SPI0, RX(0)), ==, i ? 0xb2 : 0xa1);
    }
    wr(qts, SPI0, CHCTRL(0), 0);
    wr(qts, SPI0, CHCONF(0), conf);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.6.4: MOA moves several words per 32-bit access only for
 * the FIFO channel, in a direction whose FIFO is enabled, and for words of
 * up to 16 bits (CHCONF WL below 16). Otherwise a 32-bit access is one
 * word: no FIFO (8-bit words); FFEW only (the transmit side takes four
 * words, the receive register one word per read); 24-bit FIFO words.
 */
static void test_moa_limits(void)
{
    QTestState *qts = start_spi0("a1b2c3d4", "ff");
    const uint32_t conf = WL(8) | EPOL | PINS;
    const uint32_t conf24 = WL(24) | EPOL | PINS | TX_ONLY;

    wr(qts, SPI0, MODULCTRL, MOD_SINGLE | MOD_MOA);

    /* no FIFO: one word, the low 8 bits */
    wr(qts, SPI0, CHCONF(0), conf | TX_ONLY | FORCE);
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, TX(0), 0x44332211);
    wr(qts, SPI0, CHCTRL(0), 0);
    wr(qts, SPI0, CHCONF(0), conf | TX_ONLY);
    assert_last_tx(qts, L0, "11");

    /* FFEW only: four words go in, RX gives one word per read */
    wr(qts, SPI0, CHCONF(0), conf | FFEW | FORCE);
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, TX(0), 0x44332211);
    g_assert_cmphex(rd(qts, SPI0, RX(0)), ==, 0xa1);
    g_assert_cmphex(rd(qts, SPI0, RX(0)), ==, 0xb2);
    g_assert_cmphex(rd(qts, SPI0, RX(0)), ==, 0xc3);
    g_assert_cmphex(rd(qts, SPI0, RX(0)), ==, 0xd4);
    g_assert_false(rd(qts, SPI0, CHSTAT(0)) & RXS);
    wr(qts, SPI0, CHCTRL(0), 0);
    wr(qts, SPI0, CHCONF(0), conf | FFEW);
    assert_last_tx(qts, L0, "11223344");

    /* 24-bit FIFO words (WL 23): one word per access */
    wr(qts, SPI0, CHCONF(0), conf24 | FFEW | FORCE);
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, TX(0), 0x00332211);
    g_assert_true(rd(qts, SPI0, CHSTAT(0)) & TXFFE);
    wr(qts, SPI0, CHCTRL(0), 0);
    wr(qts, SPI0, CHCONF(0), conf24 | FFEW);
    assert_last_tx(qts, L0, "332211");
    qtest_quit(qts);
}

/*
 * 12.1.5.3.7.1.2: TXx_UNDERFLOW "if the MCSPI_TX register or the
 * FIFO is empty": multichannel, channel 0 with the transmit FIFO (loaded
 * once, drained), channel 1 without. The rotation passes channel 0, whose
 * FIFO is empty, to serve channel 1's second word: TX0_UNDERFLOW.
 */
static void test_ctrl_underflow_fifo(void)
{
    QTestState *qts = start_spi0("ff", "ff");
    const uint32_t conf = WL(8) | EPOL | PINS | TX_ONLY;

    wr(qts, SPI0, MODULCTRL, 0);                    /* multichannel */
    wr(qts, SPI0, CHCONF(0), conf | FFEW);
    wr(qts, SPI0, CHCONF(1), conf);
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, CHCTRL(1), 1);
    wr(qts, SPI0, IRQSTATUS, 0xffffffff);
    wr(qts, SPI0, TX(0), 0x01);                     /* FIFO word, sent */
    g_assert_true(rd(qts, SPI0, CHSTAT(0)) & TXFFE);
    wr(qts, SPI0, TX(1), 0x10);                     /* next in rotation */
    g_assert_false(rd(qts, SPI0, IRQSTATUS) & I_TX_UNDERFLOW(0));
    wr(qts, SPI0, TX(1), 0x11);                     /* passes channel 0 */
    g_assert_true(rd(qts, SPI0, IRQSTATUS) & I_TX_UNDERFLOW(0));
    g_assert_false(rd(qts, SPI0, IRQSTATUS) & I_TX_UNDERFLOW(1));
    g_assert_cmpint(transactions(qts, L1), ==, 2);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.7.1.3: controller with the receive FIFO, AFL 1 (two
 * bytes): RX0_FULL once two bytes are held, then no new RX0_FULL until
 * AFL + 1 = 2 reads, however many words are in. Receive-only with WCNT 6:
 * the dummy write brings six words in.
 */
static void test_ctrl_rx_fifo_afl(void)
{
    QTestState *qts = start_spi0("a1b2c3d4e5f6", "ff");
    const uint32_t conf = WL(8) | EPOL | PINS | RX_ONLY | FFER;
    static const uint8_t pat[] = { 0xa1, 0xb2, 0xc3, 0xd4, 0xe5, 0xf6 };

    wr(qts, SPI0, MODULCTRL, MOD_SINGLE);
    wr(qts, SPI0, XFERLEVEL, XL_WCNT(6) | XL_AFL(1));
    wr(qts, SPI0, CHCONF(0), conf | FORCE);
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, IRQSTATUS, 0xffffffff);
    wr(qts, SPI0, TX(0), 0);                        /* the dummy write */
    g_assert_true(rd(qts, SPI0, IRQSTATUS) & I_EOW);
    g_assert_true(rd(qts, SPI0, IRQSTATUS) & I_RX_FULL(0));
    for (int i = 0; i < 6; i++) {
        if (!(i & 1)) {
            wr(qts, SPI0, IRQSTATUS, I_RX_FULL(0));
        }
        g_assert_cmphex(rd(qts, SPI0, RX(0)), ==, pat[i]);
        /* after the 2nd and 4th read two bytes are still held */
        g_assert_cmphex(!!(rd(qts, SPI0, IRQSTATUS) & I_RX_FULL(0)), ==,
                        (i & 1) && i < 5);
    }
    g_assert_true(rd(qts, SPI0, CHSTAT(0)) & RXFFE);
    wr(qts, SPI0, CHCTRL(0), 0);
    wr(qts, SPI0, CHCONF(0), conf);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.7.1.4: EOW is raised for the channel configured to use
 * the FIFO: with WCNT 2 a channel without FFER/FFEW sends three words, no
 * EOW and no halt; with FFEW the same channel raises EOW after two words
 * and holds the third.
 */
static void test_eow_fifo_only(void)
{
    QTestState *qts = start_spi0("ff", "ff");
    const uint32_t conf = WL(8) | EPOL | PINS | TX_ONLY;

    wr(qts, SPI0, MODULCTRL, MOD_SINGLE);
    wr(qts, SPI0, XFERLEVEL, XL_WCNT(2));
    wr(qts, SPI0, CHCONF(0), conf | FORCE);
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, IRQSTATUS, 0xffffffff);
    for (int i = 0; i < 3; i++) {
        wr(qts, SPI0, TX(0), 0x01 + i);
        g_assert_true(rd(qts, SPI0, CHSTAT(0)) & EOT);
    }
    g_assert_false(rd(qts, SPI0, IRQSTATUS) & I_EOW);
    wr(qts, SPI0, CHCTRL(0), 0);
    wr(qts, SPI0, CHCONF(0), conf);
    assert_last_tx(qts, L0, "010203");

    wr(qts, SPI0, CHCONF(0), conf | FFEW | FORCE);
    wr(qts, SPI0, CHCTRL(0), 1);
    for (int i = 0; i < 3; i++) {
        wr(qts, SPI0, TX(0), 0x11 + i);
    }
    g_assert_true(rd(qts, SPI0, IRQSTATUS) & I_EOW);
    g_assert_false(rd(qts, SPI0, CHSTAT(0)) & TXFFE);   /* 0x13 waits */
    wr(qts, SPI0, CHCTRL(0), 0);
    wr(qts, SPI0, CHCONF(0), conf | FFEW);
    assert_last_tx(qts, L0, "1112");
    qtest_quit(qts);
}

/*
 * 12.1.5.3.7.2.1: a peripheral's TX0_EMPTY comes again each time a
 * word takes TX_0 into the shift register, not only at the enable.
 */
static void test_periph_tx0_empty_per_word(void)
{
    QTestState *qts = start(NULL);

    periph(qts, 0);
    for (int i = 0; i < 2; i++) {
        wr(qts, MCSPI4, TX(0), 0x11 + i);
        g_assert_false(rd(qts, MCSPI4, IRQSTATUS) & I_TX_EMPTY(0));
        g_assert_cmphex(cword(qts, 0x5a), ==, 0x11 + i);
        g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_TX_EMPTY(0));
        wr(qts, MCSPI4, IRQSTATUS, I_TX_EMPTY(0));
        (void)rd(qts, MCSPI4, RX(0));
    }
    qtest_quit(qts);
}

/*
 * 12.1.5.3.7.2.1: a peripheral with the transmit FIFO (FFEW), AEL 1
 * (two bytes): TX0_EMPTY at the enable (room for two bytes), then none
 * until two bytes have been written.
 */
static void test_periph_fifo_ael(void)
{
    QTestState *qts = start(NULL);

    wr(qts, MCSPI4, XFERLEVEL, XL_AEL(1));
    wr(qts, MCSPI4, CHCONF(0), WL(8) | EPOL | PINS_MIRROR | FFEW);
    wr(qts, MCSPI4, IRQSTATUS, 0xffffffff);
    wr(qts, MCSPI4, CHCTRL(0), 1);
    g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_TX_EMPTY(0));
    wr(qts, MCSPI4, IRQSTATUS, I_TX_EMPTY(0));
    wr(qts, MCSPI4, TX(0), 0x21);
    g_assert_false(rd(qts, MCSPI4, IRQSTATUS) & I_TX_EMPTY(0));
    wr(qts, MCSPI4, TX(0), 0x22);
    g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_TX_EMPTY(0));
    g_assert_cmphex(cword(qts, 0x5a), ==, 0x21);
    g_assert_cmphex(cword(qts, 0x5b), ==, 0x22);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.7.2.2: a peripheral raises no TX0_UNDERFLOW while TX_0
 * has not been loaded since the enable (its old content goes out); once
 * loaded, a word with TX_0 not reloaded raises it.
 */
static void test_periph_no_underflow_first(void)
{
    QTestState *qts = start(NULL);

    periph(qts, 0);
    cword(qts, 0x5a);
    g_assert_true(rd(qts, MCSPI4, CHSTAT(0)) & EOT);
    g_assert_false(rd(qts, MCSPI4, IRQSTATUS) & I_TX_UNDERFLOW(0));
    (void)rd(qts, MCSPI4, RX(0));
    wr(qts, MCSPI4, TX(0), 0x11);
    g_assert_cmphex(cword(qts, 0x5b), ==, 0x11);
    g_assert_false(rd(qts, MCSPI4, IRQSTATUS) & I_TX_UNDERFLOW(0));
    (void)rd(qts, MCSPI4, RX(0));
    cword(qts, 0x5c);
    g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_TX_UNDERFLOW(0));
    qtest_quit(qts);
}

/*
 * 12.1.5.3.7.2.5: a peripheral FIFO channel with WCNT 0: the counter
 * is not used, no EOW, and words keep coming.
 */
static void test_periph_wcnt0(void)
{
    QTestState *qts = start(NULL);

    wr(qts, MCSPI4, XFERLEVEL, 0);
    periph(qts, RX_ONLY | FFER);
    wr(qts, MCSPI4, TX(0), 0);
    for (int i = 0; i < 5; i++) {
        cword(qts, 0x60 + i);
    }
    g_assert_false(rd(qts, MCSPI4, IRQSTATUS) & I_EOW);
    for (int i = 0; i < 5; i++) {
        g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x60 + i);
    }
    g_assert_true(rd(qts, MCSPI4, CHSTAT(0)) & RXFFE);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.7.3, 12.1.5.3.7.4: TXx_UNDERFLOW and RX0_OVERFLOW have no
 * source to remove: with both enabled on MCSPI4's line, a TX_0 write and
 * an RX_0 read leave both status bits and the line set; each goes only
 * when its bit is written with 1.
 */
static void test_no_source_events(void)
{
    QTestState *qts = start(NULL);
    const uint32_t ev = I_TX_UNDERFLOW(0) | I_RX0_OVERFLOW;

    qtest_irq_intercept_in(qts, GIC_PATH);
    periph(qts, 0);
    wr(qts, MCSPI4, IRQENABLE, ev);
    wr(qts, MCSPI4, TX(0), 0x11);
    cword(qts, 0x5a);
    g_assert_false(qtest_get_irq(qts, GIC_MCSPI4));
    cword(qts, 0x5b);                       /* TX_0 old, RX_0 unread */
    g_assert_cmphex(rd(qts, MCSPI4, IRQSTATUS) & ev, ==, ev);
    g_assert_true(qtest_get_irq(qts, GIC_MCSPI4));
    wr(qts, MCSPI4, TX(0), 0x12);
    (void)rd(qts, MCSPI4, RX(0));
    g_assert_cmphex(rd(qts, MCSPI4, IRQSTATUS) & ev, ==, ev);
    g_assert_true(qtest_get_irq(qts, GIC_MCSPI4));
    wr(qts, MCSPI4, IRQSTATUS, I_TX_UNDERFLOW(0));
    g_assert_cmphex(rd(qts, MCSPI4, IRQSTATUS) & ev, ==, I_RX0_OVERFLOW);
    g_assert_true(qtest_get_irq(qts, GIC_MCSPI4));
    wr(qts, MCSPI4, IRQSTATUS, I_RX0_OVERFLOW);
    g_assert_cmphex(rd(qts, MCSPI4, IRQSTATUS) & ev, ==, 0);
    g_assert_false(qtest_get_irq(qts, GIC_MCSPI4));
    qtest_quit(qts);
}

/*
 * 12.1.5.3.7.4: clearing the status bit of an event whose interrupt
 * is disabled "does not affect the interrupt line state": high while
 * another enabled event (RX0_FULL) is set, low when none is.
 */
static void test_clear_masked_line(void)
{
    QTestState *qts = start_spi0("a1b2", "ff");
    const uint32_t conf = WL(8) | EPOL | PINS;

    qtest_irq_intercept_in(qts, GIC_PATH);
    wr(qts, SPI0, MODULCTRL, MOD_SINGLE);
    wr(qts, SPI0, IRQENABLE, I_RX_FULL(0));
    wr(qts, SPI0, CHCONF(0), conf | FORCE);
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, IRQSTATUS, 0xffffffff);
    g_assert_false(qtest_get_irq(qts, GIC_SPI0));
    wr(qts, SPI0, TX(0), 0x01);             /* RX0_FULL, TX0_EMPTY */
    g_assert_true(rd(qts, SPI0, IRQSTATUS) & I_TX_EMPTY(0));
    g_assert_true(qtest_get_irq(qts, GIC_SPI0));
    wr(qts, SPI0, IRQSTATUS, I_TX_EMPTY(0));    /* masked one: line stays */
    g_assert_false(rd(qts, SPI0, IRQSTATUS) & I_TX_EMPTY(0));
    g_assert_true(qtest_get_irq(qts, GIC_SPI0));
    wr(qts, SPI0, IRQSTATUS, I_RX_FULL(0));
    g_assert_false(qtest_get_irq(qts, GIC_SPI0));
    (void)rd(qts, SPI0, RX(0));
    wr(qts, SPI0, TX(0), 0x02);             /* both again */
    wr(qts, SPI0, IRQSTATUS, I_RX_FULL(0));
    g_assert_false(qtest_get_irq(qts, GIC_SPI0));
    wr(qts, SPI0, IRQSTATUS, I_TX_EMPTY(0));    /* low stays low */
    g_assert_false(qtest_get_irq(qts, GIC_SPI0));
    wr(qts, SPI0, CHCTRL(0), 0);
    wr(qts, SPI0, CHCONF(0), conf);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.7.1.3: controller RX0_FULL: the RX_0 read removes the
 * event's source (CHSTAT RXS 0) but the IRQSTATUS bit and the line stay
 * until the bit is written with 1.
 */
static void test_ctrl_rx_full_kept(void)
{
    QTestState *qts = start_spi0("a1", "ff");
    const uint32_t conf = WL(8) | EPOL | PINS;

    qtest_irq_intercept_in(qts, GIC_PATH);
    wr(qts, SPI0, MODULCTRL, MOD_SINGLE);
    wr(qts, SPI0, IRQENABLE, I_RX_FULL(0));
    wr(qts, SPI0, CHCONF(0), conf | FORCE);
    wr(qts, SPI0, CHCTRL(0), 1);
    wr(qts, SPI0, IRQSTATUS, 0xffffffff);
    wr(qts, SPI0, TX(0), 0x01);
    g_assert_true(rd(qts, SPI0, CHSTAT(0)) & RXS);
    g_assert_true(rd(qts, SPI0, IRQSTATUS) & I_RX_FULL(0));
    g_assert_true(qtest_get_irq(qts, GIC_SPI0));
    (void)rd(qts, SPI0, RX(0));
    g_assert_false(rd(qts, SPI0, CHSTAT(0)) & RXS);
    g_assert_true(rd(qts, SPI0, IRQSTATUS) & I_RX_FULL(0));
    g_assert_true(qtest_get_irq(qts, GIC_SPI0));
    wr(qts, SPI0, IRQSTATUS, I_RX_FULL(0));
    g_assert_false(rd(qts, SPI0, IRQSTATUS) & I_RX_FULL(0));
    g_assert_false(qtest_get_irq(qts, GIC_SPI0));
    wr(qts, SPI0, CHCTRL(0), 0);
    wr(qts, SPI0, CHCONF(0), conf);
    qtest_quit(qts);
}

/*
 * 12.1.5.3.7.2.1: peripheral TX0_EMPTY: the TX_0 write removes the
 * source (CHSTAT TXS 0) but the IRQSTATUS bit and the line stay until the
 * W1C.
 */
static void test_periph_tx0_empty_kept(void)
{
    QTestState *qts = start(NULL);

    qtest_irq_intercept_in(qts, GIC_PATH);
    periph(qts, 0);
    wr(qts, MCSPI4, TX(0), 0x11);
    g_assert_cmphex(cword(qts, 0x5a), ==, 0x11);
    (void)rd(qts, MCSPI4, RX(0));
    wr(qts, MCSPI4, IRQENABLE, I_TX_EMPTY(0));
    g_assert_true(rd(qts, MCSPI4, CHSTAT(0)) & TXS);
    g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_TX_EMPTY(0));
    g_assert_true(qtest_get_irq(qts, GIC_MCSPI4));
    wr(qts, MCSPI4, TX(0), 0x12);
    g_assert_false(rd(qts, MCSPI4, CHSTAT(0)) & TXS);
    g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_TX_EMPTY(0));
    g_assert_true(qtest_get_irq(qts, GIC_MCSPI4));
    wr(qts, MCSPI4, IRQSTATUS, I_TX_EMPTY(0));
    g_assert_false(rd(qts, MCSPI4, IRQSTATUS) & I_TX_EMPTY(0));
    g_assert_false(qtest_get_irq(qts, GIC_MCSPI4));
    qtest_quit(qts);
}

/*
 * 12.1.5.3.7.2.3: peripheral RX0_FULL: the RX_0 read removes the
 * source (CHSTAT RXS 0) but the IRQSTATUS bit and the line stay until the
 * W1C.
 */
static void test_periph_rx0_full_kept(void)
{
    QTestState *qts = start(NULL);

    qtest_irq_intercept_in(qts, GIC_PATH);
    periph(qts, 0);
    wr(qts, MCSPI4, IRQENABLE, I_RX_FULL(0));
    cword(qts, 0x5a);
    g_assert_true(rd(qts, MCSPI4, CHSTAT(0)) & RXS);
    g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_RX_FULL(0));
    g_assert_true(qtest_get_irq(qts, GIC_MCSPI4));
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x5a);
    g_assert_false(rd(qts, MCSPI4, CHSTAT(0)) & RXS);
    g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_RX_FULL(0));
    g_assert_true(qtest_get_irq(qts, GIC_MCSPI4));
    wr(qts, MCSPI4, IRQSTATUS, I_RX_FULL(0));
    g_assert_false(rd(qts, MCSPI4, IRQSTATUS) & I_RX_FULL(0));
    g_assert_false(qtest_get_irq(qts, GIC_MCSPI4));
    qtest_quit(qts);
}

/*
 * 12.1.5.3.3.1, 12.1.5.3.3.2 rule 2: TXi_UNDERFLOW of channels 1-3,
 * each with its own IRQSTATUS and IRQENABLE bit. main_spi0 multichannel
 * controller, channel 0 and channel n transmit-only: n sends one word,
 * 0 sends one; at 0's second word the arbiter passes over n, loaded once
 * and now empty: TXn_UNDERFLOW, no other underflow bit. The line follows
 * IRQENABLE bit 4n+1 alone.
 */
static void test_ctrl_underflow_ch123(void)
{
    const uint32_t all = I_TX_UNDERFLOW(0) | I_TX_UNDERFLOW(1) |
                         I_TX_UNDERFLOW(2) | I_TX_UNDERFLOW(3);

    for (int n = 1; n < 4; n++) {
        QTestState *qts = start(NULL);
        const uint32_t conf = WL(8) | PINS | TX_ONLY;

        qtest_irq_intercept_in(qts, GIC_PATH);
        wr(qts, SPI0, MODULCTRL, 0);
        wr(qts, SPI0, IRQENABLE, all & ~I_TX_UNDERFLOW(n));
        wr(qts, SPI0, CHCONF(0), conf);
        wr(qts, SPI0, CHCONF(n), conf);
        wr(qts, SPI0, CHCTRL(0), 1);
        wr(qts, SPI0, CHCTRL(n), 1);
        wr(qts, SPI0, IRQSTATUS, 0xffffffff);
        wr(qts, SPI0, TX(n), 0x10 + n);
        g_assert_true(rd(qts, SPI0, CHSTAT(n)) & EOT);
        wr(qts, SPI0, TX(0), 0x01);
        g_assert_true(rd(qts, SPI0, CHSTAT(0)) & EOT);
        g_assert_cmphex(rd(qts, SPI0, IRQSTATUS) & all, ==, 0);
        wr(qts, SPI0, TX(0), 0x02);
        g_assert_true(rd(qts, SPI0, CHSTAT(0)) & EOT);
        g_assert_cmphex(rd(qts, SPI0, IRQSTATUS) & all, ==,
                        I_TX_UNDERFLOW(n));
        g_assert_false(qtest_get_irq(qts, GIC_SPI0));
        wr(qts, SPI0, IRQENABLE, I_TX_UNDERFLOW(n));
        g_assert_true(qtest_get_irq(qts, GIC_SPI0));
        wr(qts, SPI0, IRQSTATUS, I_TX_UNDERFLOW(n));
        g_assert_cmphex(rd(qts, SPI0, IRQSTATUS) & all, ==, 0);
        g_assert_false(qtest_get_irq(qts, GIC_SPI0));
        qtest_quit(qts);
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mcspi-doc-behav/periph-data-lines",
                   test_periph_data_lines);
    qtest_add_func("/j784s4-mcspi-doc-behav/ctrl-own-config",
                   test_ctrl_own_config);
    qtest_add_func("/j784s4-mcspi-doc-behav/ctrl-tx-only-waits",
                   test_ctrl_tx_only_waits);
    qtest_add_func("/j784s4-mcspi-doc-behav/ctrl-pin34-fifo-start",
                   test_ctrl_pin34_fifo_start);
    qtest_add_func("/j784s4-mcspi-doc-behav/ctrl-force-levels",
                   test_ctrl_force_levels);
    qtest_add_func("/j784s4-mcspi-doc-behav/periph-no-start-bit",
                   test_periph_no_start_bit);
    qtest_add_func("/j784s4-mcspi-doc-behav/periph-dma-write",
                   test_periph_dma_write);
    qtest_add_func("/j784s4-mcspi-doc-behav/periph-dma-read",
                   test_periph_dma_read);
    qtest_add_func("/j784s4-mcspi-doc-behav/periph-tx-only-rx-state",
                   test_periph_tx_only_rx_state);
    qtest_add_func("/j784s4-mcspi-doc-behav/fifo-round-robin",
                   test_fifo_round_robin);
    qtest_add_func("/j784s4-mcspi-doc-behav/levels-need-fifo",
                   test_levels_need_fifo);
    qtest_add_func("/j784s4-mcspi-doc-behav/moa-limits", test_moa_limits);
    qtest_add_func("/j784s4-mcspi-doc-behav/ctrl-underflow-fifo",
                   test_ctrl_underflow_fifo);
    qtest_add_func("/j784s4-mcspi-doc-behav/ctrl-rx-fifo-afl",
                   test_ctrl_rx_fifo_afl);
    qtest_add_func("/j784s4-mcspi-doc-behav/eow-fifo-only",
                   test_eow_fifo_only);
    qtest_add_func("/j784s4-mcspi-doc-behav/periph-tx0-empty-per-word",
                   test_periph_tx0_empty_per_word);
    qtest_add_func("/j784s4-mcspi-doc-behav/periph-fifo-ael",
                   test_periph_fifo_ael);
    qtest_add_func("/j784s4-mcspi-doc-behav/periph-no-underflow-first",
                   test_periph_no_underflow_first);
    qtest_add_func("/j784s4-mcspi-doc-behav/periph-wcnt0", test_periph_wcnt0);
    qtest_add_func("/j784s4-mcspi-doc-behav/no-source-events",
                   test_no_source_events);
    qtest_add_func("/j784s4-mcspi-doc-behav/clear-masked-line",
                   test_clear_masked_line);
    qtest_add_func("/j784s4-mcspi-doc-behav/ctrl-rx-full-kept",
                   test_ctrl_rx_full_kept);
    qtest_add_func("/j784s4-mcspi-doc-behav/periph-tx0-empty-kept",
                   test_periph_tx0_empty_kept);
    qtest_add_func("/j784s4-mcspi-doc-behav/periph-rx0-full-kept",
                   test_periph_rx0_full_kept);
    qtest_add_func("/j784s4-mcspi-doc-behav/ctrl-underflow-ch123",
                   test_ctrl_underflow_ch123);
    return g_test_run();
}
