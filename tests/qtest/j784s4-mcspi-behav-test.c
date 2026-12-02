/*
 * QTest: J784S4 McSPI behaviours of TRM SPRUJ52E 12.1.5 not covered by the
 * other McSPI tests.
 *
 * - Peripheral transmit-only (12.1.5.3.4.3, CHCONF_0 TRM 2): the TX_0 word
 *   goes to the controller and CHSTAT_0 EOT is set at the end of each word.
 * - Peripheral receive-only (12.1.5.3.4.4, TRM 1): "the MCSPI_TX_0 register
 *   content is always loaded into the shift register whether it is updated
 *   or not", TX0_UNDERFLOW is raised and "does not prevent transmission";
 *   at EOT the received word is in RX_0.
 * - Peripheral RX FIFO (12.1.5.3.7.2.3): RX0_FULL once AFL + 1 bytes are
 *   held, no new RX0_FULL before AFL + 1 reads.
 * - Controller receive-only (12.1.5.3.3.4, the end of a transfer of
 *   12.1.5.4.1.1, Table 12-43): one dummy TX write starts it, each RX read
 *   starts the next word, a word left in RX stops it; disabling the channel
 *   before reading the last word ends the transfer with exactly the words
 *   read (N - 1 reads with the channel on, the last one after the disable).
 *
 * - Rows of TRM 12.1.5: D2 transmit-only masks
 *   the DMA read request, D25 receive-only makes one DMA write request,
 *   D4 FORCE holds SPIEN over a disable / re-enable, D21 the RX FIFO is
 *   read out after the channel is disabled, D31 a full peripheral RX FIFO
 *   overflows, D13 a peripheral shifts at the controller's clock, D7
 *   TURBO does nothing with two channels enabled, D9 SBPOL changes
 *   between words, D29 / D32 loading WCNT again restarts a halted FIFO
 *   channel (controller, peripheral).
 *
 * The peripheral cases use the SoC's internal link MCU_MCSPI2 (controller)
 * -> MCSPI4 (peripheral) of TRM 5.5.25.3. Expectations from TI's documents
 * only.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MCSPI4          0x02140000ULL
#define MCU_MCSPI2      0x40320000ULL

#define SYSCONFIG       0x110
#define IRQSTATUS       0x118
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
#define TRM_RX_ONLY     (1u << 12)
#define TRM_TX_ONLY     (2u << 12)
#define CLKD(v)         ((v) << 2)
#define DMAW            (1u << 14)
#define DMAR            (1u << 15)
#define DPE1            (1u << 17)
#define IS              (1u << 18)
#define TURBO           (1u << 19)
#define FORCE           (1u << 20)
#define SBE             (1u << 23)
#define SBPOL           (1u << 24)
#define FFEW            (1u << 27)
#define FFER            (1u << 28)
#define PINS            (IS | DPE1)     /* D0 out, D1 in */

#define RXS             (1u << 0)
#define TXS             (1u << 1)
#define EOT             (1u << 2)
#define TXFFE           (1u << 3)
#define RXFFE           (1u << 5)
#define RXFFF           (1u << 6)

#define I_TX_UNDERFLOW0 (1u << 1)
#define I_RX_FULL0      (1u << 2)
#define I_RX0_OVERFLOW  (1u << 3)
#define I_EOW           (1u << 17)

#define MCU_MCSPI2_PATH "/machine/soc/mcu_spi2"

#define XL_AFL(v)       ((v) << 8)
#define XL_WCNT(v)      ((v) << 16)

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

/* One controller word on MCU_MCSPI2 channel 0, selected by FORCE. */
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

/* MCSPI4 as the peripheral on SPIEN0, active low, channel 0 */
static void periph(QTestState *qts, uint32_t extra)
{
    g_assert_cmphex(rd(qts, MCSPI4, MODULCTRL), ==, MOD_MS);
    wr(qts, MCSPI4, CHCONF(0), WL(8) | EPOL | PINS | extra);
    wr(qts, MCSPI4, CHCTRL(0), 1);
    wr(qts, MCSPI4, IRQSTATUS, 0xffffffff);
}

/* Peripheral transmit-only (TRM 2): TX_0 out, EOT at each word */
static void test_periph_tx_only(void)
{
    QTestState *qts = start(NULL);

    periph(qts, TRM_TX_ONLY);
    g_assert_false(rd(qts, MCSPI4, CHSTAT(0)) & EOT);
    wr(qts, MCSPI4, TX(0), 0xa5);
    g_assert_cmphex(cword(qts, 0x11), ==, 0xa5);
    g_assert_true(rd(qts, MCSPI4, CHSTAT(0)) & EOT);
    g_assert_true(rd(qts, MCSPI4, CHSTAT(0)) & TXS);
    wr(qts, MCSPI4, TX(0), 0x5a);
    g_assert_false(rd(qts, MCSPI4, CHSTAT(0)) & TXS);
    g_assert_cmphex(cword(qts, 0x22), ==, 0x5a);
    g_assert_true(rd(qts, MCSPI4, CHSTAT(0)) & EOT);
    g_assert_true(rd(qts, MCSPI4, CHSTAT(0)) & TXS);
    qtest_quit(qts);
}

/*
 * Peripheral receive-only (TRM 1): TX_0 loaded into the shift register
 * at every word, updated or not; TX0_UNDERFLOW without stopping; the word
 * received in RX_0 at EOT.
 */
static void test_periph_rx_only(void)
{
    QTestState *qts = start(NULL);

    periph(qts, TRM_RX_ONLY);
    wr(qts, MCSPI4, TX(0), 0x3c);       /* loaded before the select */
    g_assert_cmphex(cword(qts, 0x11), ==, 0x3c);
    g_assert_cmphex(rd(qts, MCSPI4, CHSTAT(0)) & (EOT | RXS), ==, EOT | RXS);
    g_assert_false(rd(qts, MCSPI4, IRQSTATUS) & I_TX_UNDERFLOW0);
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x11);
    g_assert_false(rd(qts, MCSPI4, CHSTAT(0)) & RXS);

    /* TX_0 not written again: the same word out, TX0_UNDERFLOW */
    g_assert_cmphex(cword(qts, 0x22), ==, 0x3c);
    g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_TX_UNDERFLOW0);
    g_assert_cmphex(rd(qts, MCSPI4, CHSTAT(0)) & (EOT | RXS), ==, EOT | RXS);
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x22);
    /* and again: transmission goes on */
    g_assert_cmphex(cword(qts, 0x33), ==, 0x3c);
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x33);
    qtest_quit(qts);
}

/*
 * Peripheral RX FIFO: RX0_FULL as soon as AFL + 1 bytes are held, no
 * new RX0_FULL until AFL + 1 reads (12.1.5.3.7.2.3). AFL 1: two bytes.
 */
static void test_periph_fifo_afl(void)
{
    QTestState *qts = start(NULL);

    wr(qts, MCSPI4, XFERLEVEL, XL_AFL(1));
    periph(qts, TRM_RX_ONLY | FFER);
    wr(qts, MCSPI4, TX(0), 0);
    cword(qts, 0x40);
    g_assert_false(rd(qts, MCSPI4, IRQSTATUS) & I_RX_FULL0);
    cword(qts, 0x41);
    g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_RX_FULL0);
    wr(qts, MCSPI4, IRQSTATUS, I_RX_FULL0);
    g_assert_false(rd(qts, MCSPI4, IRQSTATUS) & I_RX_FULL0);
    /* two more bytes in, no read: no new event */
    cword(qts, 0x42);
    cword(qts, 0x43);
    g_assert_false(rd(qts, MCSPI4, IRQSTATUS) & I_RX_FULL0);
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x40);
    g_assert_false(rd(qts, MCSPI4, IRQSTATUS) & I_RX_FULL0);
    /* the AFL + 1 = 2nd read: two bytes still held, the next event */
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x41);
    g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_RX_FULL0);
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x42);
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x43);
    g_assert_true(rd(qts, MCSPI4, CHSTAT(0)) & RXFFE);
    qtest_quit(qts);
}

static char *qom_get_str(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", path, prop);
    char *s = g_strdup(qdict_get_str(r, "return"));

    qobject_unref(r);
    return s;
}

#define TLOG "/machine/peripheral/tlog"

/*
 * Controller receive-only end of transfer (12.1.5.3.3.4; Table 12-43,
 * N - 1 words read with the channel on, the last after disabling it):
 * exactly N words go over the bus.
 */
static void test_ctrl_rx_only_end(void)
{
    QTestState *qts = start("-device spi-logger,id=tlog,bus=mcu_spi2,cs=1,"
                            "pattern=a1b2c3d4e5");
    const uint32_t conf = WL(8) | EPOL | PINS | TRM_RX_ONLY;
    static const uint8_t pat[] = { 0xa1, 0xb2, 0xc3, 0xd4, 0xe5 };
    const int n = 4;
    char *s;

    wr(qts, MCU_MCSPI2, CHCONF(1), conf | FORCE);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    wr(qts, MCU_MCSPI2, TX(1), 0);              /* the dummy write */
    for (int i = 0; i < n - 1; i++) {
        g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & RXS);
        g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, pat[i]);
    }
    /* the last word arrived: RX held full, nothing more shifted */
    g_assert_cmphex(rd(qts, MCU_MCSPI2, CHSTAT(1)) & (RXS | EOT), ==,
                    RXS | EOT);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, pat[n - 1]);
    g_assert_false(rd(qts, MCU_MCSPI2, CHSTAT(1)) & RXS);
    wr(qts, MCU_MCSPI2, CHCONF(1), conf);       /* select off */
    s = qom_get_str(qts, TLOG, "last-tx");
    g_assert_cmpstr(s, ==, "00000000");         /* n words, no more */
    g_free(s);
    qtest_quit(qts);
}

/*
 * Single-channel controller, switching channels (12.1.5.3.3.5.1): wait
 * for EOT, disable the channel, enable the other one; the next word goes
 * out on the other channel's SPIEN (channel i fixed to SPIEN[i],
 * 12.1.5.3.3.1), the first channel's target sees nothing more.
 */
static void test_ctrl_switch_channel(void)
{
    QTestState *qts = start("-device spi-logger,id=l1,bus=mcu_spi2,cs=1,"
                            "pattern=11 "
                            "-device spi-logger,id=l2,bus=mcu_spi2,cs=2,"
                            "pattern=22");
    const uint32_t conf = WL(8) | EPOL | PINS;
    char *s;

    wr(qts, MCU_MCSPI2, CHCONF(1), conf | FORCE);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    wr(qts, MCU_MCSPI2, TX(1), 0xa1);
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & EOT);
    g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, 0x11);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    wr(qts, MCU_MCSPI2, CHCONF(1), conf);
    wr(qts, MCU_MCSPI2, CHCONF(2), conf | FORCE);
    wr(qts, MCU_MCSPI2, CHCTRL(2), 1);
    wr(qts, MCU_MCSPI2, TX(2), 0xa2);
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(2)) & EOT);
    g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(2)), ==, 0x22);
    wr(qts, MCU_MCSPI2, CHCTRL(2), 0);
    wr(qts, MCU_MCSPI2, CHCONF(2), conf);
    s = qom_get_str(qts, "/machine/peripheral/l1", "last-tx");
    g_assert_cmpstr(s, ==, "a1");
    g_free(s);
    s = qom_get_str(qts, "/machine/peripheral/l2", "last-tx");
    g_assert_cmpstr(s, ==, "a2");
    g_free(s);
    qtest_quit(qts);
}

/*
 * Sheet 157 CHiCONF: bits 22:21 are SPIENSLV (R/W)
 * in CH0CONF only, RESERVED_1 (R, 0) in CH1CONF-CH3CONF; every instance.
 */
static void test_chconf_spienslv(void)
{
    QTestState *qts = start(NULL);
    static const uint64_t insts[] = {
        0x02100000, 0x02110000, 0x02120000, 0x02130000, 0x02140000,
        0x02150000, 0x02160000, 0x02170000, 0x40300000, 0x40310000,
        0x40320000,
    };

    for (int i = 0; i < ARRAY_SIZE(insts); i++) {
        wr(qts, insts[i], CHCONF(0), 0x00660000);
        g_assert_cmphex(rd(qts, insts[i], CHCONF(0)), ==, 0x00660000);
        for (int n = 1; n < 4; n++) {
            wr(qts, insts[i], CHCONF(n), 0x00660000);
            g_assert_cmphex(rd(qts, insts[i], CHCONF(n)), ==, 0x00060000);
        }
    }
    qtest_quit(qts);
}

/*
 * TRM 12.1.5 (12.1.5.3.3.3): a controller
 * channel in transmit-only mode (TRM 2) gives no DMA read request, the
 * hardware masks it even with CHCONF DMAR set; in transmit/receive mode
 * (TRM 0) the same word does raise it (12.1.5.3.8).
 */
static void test_ctrl_tx_only_no_dma_read(void)
{
    QTestState *qts = start(NULL);
    const uint32_t conf = WL(8) | EPOL | PINS | DMAR | FORCE;

    qtest_irq_intercept_out_named(qts, MCU_MCSPI2_PATH, "dma-rx");
    wr(qts, MCU_MCSPI2, CHCONF(0), conf | TRM_TX_ONLY);
    wr(qts, MCU_MCSPI2, CHCTRL(0), 1);
    wr(qts, MCU_MCSPI2, TX(0), 0x77);
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(0)) & EOT);
    g_assert_false(rd(qts, MCU_MCSPI2, CHSTAT(0)) & RXS);
    wr(qts, MCU_MCSPI2, TX(0), 0x78);
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(0)) & EOT);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 0);
    wr(qts, MCU_MCSPI2, CHCTRL(0), 0);
    wr(qts, MCU_MCSPI2, CHCONF(0), conf);       /* TRM 0 */
    wr(qts, MCU_MCSPI2, CHCTRL(0), 1);
    wr(qts, MCU_MCSPI2, TX(0), 0x79);
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(0)) & RXS);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 1);
    (void)rd(qts, MCU_MCSPI2, RX(0));
    g_assert_false(qtest_get_irq(qts, 0));
    wr(qts, MCU_MCSPI2, CHCTRL(0), 0);
    wr(qts, MCU_MCSPI2, CHCONF(0), conf & ~FORCE);
    qtest_quit(qts);
}

/*
 * D25 (12.1.5.4.1.1.8.1, Table 12-42): controller receive-only (TRM 1)
 * with DMAW: one DMA write request, the one the dummy TX write serves;
 * the following words start on RX reads and raise none.
 */
static void test_ctrl_rx_only_one_dma_write(void)
{
    QTestState *qts = start("-device spi-logger,id=tlog,bus=mcu_spi2,cs=1,"
                            "pattern=a1b2c3d4e5");
    const uint32_t conf = WL(8) | EPOL | PINS | TRM_RX_ONLY | DMAW;
    static const uint8_t pat[] = { 0xa1, 0xb2, 0xc3, 0xd4 };

    qtest_irq_intercept_out_named(qts, MCU_MCSPI2_PATH, "dma-tx");
    wr(qts, MCU_MCSPI2, CHCONF(1), conf | FORCE);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, 0);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    g_assert_true(qtest_get_irq(qts, 1));       /* TX empty: the request */
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, 1);
    wr(qts, MCU_MCSPI2, TX(1), 0);              /* the dummy write */
    g_assert_false(qtest_get_irq(qts, 1));
    for (int i = 0; i < 3; i++) {
        g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & RXS);
        g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, pat[i]);
        g_assert_false(qtest_get_irq(qts, 1));
    }
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, pat[3]);
    wr(qts, MCU_MCSPI2, CHCONF(1), conf);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, 1);
    qtest_quit(qts);
}

/*
 * D4 (12.1.5.3.3.5.2): single controller, 4-pin, FORCE 1: SPIEN stays
 * active while the channel is disabled, reconfigured and enabled again,
 * so two sequences go out under one select; FORCE 0 ends it.
 */
static void test_ctrl_force_over_reenable(void)
{
    QTestState *qts = start("-device spi-logger,id=tlog,bus=mcu_spi2,cs=1,"
                            "pattern=ff");
    const uint32_t conf = WL(8) | EPOL | PINS;
    char *s;

    wr(qts, MCU_MCSPI2, CHCONF(1), conf | FORCE);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    wr(qts, MCU_MCSPI2, TX(1), 0x11);
    (void)rd(qts, MCU_MCSPI2, RX(1));
    wr(qts, MCU_MCSPI2, TX(1), 0x22);
    (void)rd(qts, MCU_MCSPI2, RX(1));
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    wr(qts, MCU_MCSPI2, CHCONF(1), conf | FORCE | TRM_TX_ONLY);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    wr(qts, MCU_MCSPI2, TX(1), 0x33);
    wr(qts, MCU_MCSPI2, TX(1), 0x44);
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & EOT);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    wr(qts, MCU_MCSPI2, CHCONF(1), conf | TRM_TX_ONLY);     /* release */
    s = qom_get_str(qts, TLOG, "last-tx");
    g_assert_cmpstr(s, ==, "11223344");
    g_free(s);
    qtest_quit(qts);
}

/*
 * D21 (12.1.5.3.6.3): controller with the receive FIFO (FFER) and WCNT 3:
 * EOW after the third word; the channel can then be disabled and the
 * words still in the RX FIFO read out, CHSTAT RXFFE telling when it is
 * empty.
 */
static void test_ctrl_fifo_read_after_disable(void)
{
    QTestState *qts = start("-device spi-logger,id=tlog,bus=mcu_spi2,cs=1,"
                            "pattern=a1b2c3d4e5");
    const uint32_t conf = WL(8) | EPOL | PINS | FFER;
    static const uint8_t pat[] = { 0xa1, 0xb2, 0xc3 };

    wr(qts, MCU_MCSPI2, XFERLEVEL, XL_WCNT(3) | XL_AFL(2));
    wr(qts, MCU_MCSPI2, CHCONF(1), conf | FORCE);
    wr(qts, MCU_MCSPI2, IRQSTATUS, 0xffffffff);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    for (int i = 0; i < 3; i++) {
        wr(qts, MCU_MCSPI2, TX(1), 0x10 + i);
    }
    g_assert_true(rd(qts, MCU_MCSPI2, IRQSTATUS) & I_EOW);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    for (int i = 0; i < 3; i++) {
        g_assert_false(rd(qts, MCU_MCSPI2, CHSTAT(1)) & RXFFE);
        g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, pat[i]);
    }
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & RXFFE);
    wr(qts, MCU_MCSPI2, CHCONF(1), conf);       /* select off */
    qtest_quit(qts);
}

/*
 * D31 (12.1.5.3.7.2.4): a peripheral whose RX FIFO is full (64 one-byte
 * words, FFER alone, 12.1.5.3.6 Table 12-38) takes a new word anyway:
 * RX0_OVERFLOW is set and FIFO data is overwritten (which entry TI does
 * not say: HW-VERIFY in hw/ssi/ti-mcspi.c; the first 63 are checked).
 */
static void test_periph_fifo_overflow(void)
{
    QTestState *qts = start(NULL);
    int i;

    periph(qts, TRM_RX_ONLY | FFER);
    wr(qts, MCSPI4, TX(0), 0);
    for (i = 0; i < 64; i++) {
        cword(qts, i);
    }
    g_assert_true(rd(qts, MCSPI4, CHSTAT(0)) & RXFFF);
    g_assert_false(rd(qts, MCSPI4, IRQSTATUS) & I_RX0_OVERFLOW);
    cword(qts, 0x80);
    g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_RX0_OVERFLOW);
    g_assert_true(rd(qts, MCSPI4, CHSTAT(0)) & RXFFF);
    for (i = 0; i < 63; i++) {
        g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, i);
    }
    (void)rd(qts, MCSPI4, RX(0));
    g_assert_true(rd(qts, MCSPI4, CHSTAT(0)) & RXFFE);
    qtest_quit(qts);
}

/*
 * D13 (12.1.5.3.4.1): a peripheral shifts at the external controller's
 * SPICLK; its own CHCONF_0 CLKD is not used. With word timing on, the
 * controller at CLKD 0 (FCLK / 1) and the peripheral at CLKD 15
 * (FCLK / 32768, 5.2 ms a word if it counted): the peripheral holds the
 * word when the controller's ends, within 2 us.
 */
static void test_periph_controller_clock(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    const uint32_t conf = WL(8) | EPOL | PINS;

    wr(qts, MCSPI4, SYSCONFIG, 0x15 | 0x2);
    wr(qts, MCU_MCSPI2, SYSCONFIG, 0x15 | 0x2);
    wr(qts, MCU_MCSPI2, MODULCTRL, MOD_SINGLE);
    periph(qts, TRM_RX_ONLY | CLKD(15));
    wr(qts, MCSPI4, TX(0), 0);
    wr(qts, MCU_MCSPI2, CHCONF(0), conf | CLKD(0) | FORCE);
    wr(qts, MCU_MCSPI2, CHCTRL(0), 1);
    wr(qts, MCU_MCSPI2, TX(0), 0x3c);
    qtest_clock_step(qts, 2000);
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(0)) & EOT);
    g_assert_true(rd(qts, MCSPI4, CHSTAT(0)) & RXS);
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x3c);
    wr(qts, MCU_MCSPI2, CHCTRL(0), 0);
    wr(qts, MCU_MCSPI2, CHCONF(0), conf);
    qtest_quit(qts);
}

/*
 * D7 (12.1.5.3.3.5.3): TURBO has no effect while more than one channel is
 * enabled: rule 3 holds, a channel whose RX register is full is not
 * scheduled (its next word waits, TXS 0) while the other channel goes on;
 * the RX read lets it go. Multi-channel controller (MODULCTRL SINGLE 0),
 * channels 1 (TURBO) and 2.
 */
static void test_ctrl_turbo_two_channels(void)
{
    QTestState *qts = start("-device spi-logger,id=l1,bus=mcu_spi2,cs=1,"
                            "pattern=a1 "
                            "-device spi-logger,id=l2,bus=mcu_spi2,cs=2,"
                            "pattern=d4");
    const uint32_t conf = WL(8) | EPOL | PINS;

    wr(qts, MCU_MCSPI2, MODULCTRL, 0);          /* multi-channel */
    wr(qts, MCU_MCSPI2, CHCONF(1), conf | TURBO);
    wr(qts, MCU_MCSPI2, CHCONF(2), conf);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    wr(qts, MCU_MCSPI2, CHCTRL(2), 1);
    wr(qts, MCU_MCSPI2, TX(1), 0x11);
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & RXS);
    wr(qts, MCU_MCSPI2, TX(1), 0x12);
    g_assert_false(rd(qts, MCU_MCSPI2, CHSTAT(1)) & TXS);   /* waits */
    wr(qts, MCU_MCSPI2, TX(2), 0x21);
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(2)) & RXS);    /* ch 2 goes */
    g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(2)), ==, 0xd4);
    g_assert_false(rd(qts, MCU_MCSPI2, CHSTAT(1)) & TXS);
    g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, 0xa1);
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & TXS);    /* 0x12 went */
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & RXS);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    wr(qts, MCU_MCSPI2, CHCTRL(2), 0);
    qtest_quit(qts);
}

/*
 * D9 (12.1.5.3.3.6): SBPOL can change between two words with the channel
 * left enabled, written before the word's TX write: one select (FORCE),
 * a word with start bit 1, then SBPOL 0 and a word with start bit 0; the
 * target sees the start bit above each 8-bit word.
 */
static void test_ctrl_sbpol_between_words(void)
{
    QTestState *qts = start("-device spi-logger,id=tlog,bus=mcu_spi2,cs=1,"
                            "pattern=ff");
    const uint32_t conf = WL(8) | EPOL | PINS | SBE;
    char *s;

    wr(qts, MCU_MCSPI2, CHCONF(1), conf | SBPOL | FORCE);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    wr(qts, MCU_MCSPI2, TX(1), 0x5a);
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & EOT);
    (void)rd(qts, MCU_MCSPI2, RX(1));
    wr(qts, MCU_MCSPI2, CHCONF(1), conf | FORCE);   /* SBPOL 0, enabled */
    wr(qts, MCU_MCSPI2, TX(1), 0x5a);
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & EOT);
    (void)rd(qts, MCU_MCSPI2, RX(1));
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    wr(qts, MCU_MCSPI2, CHCONF(1), conf);
    s = qom_get_str(qts, TLOG, "last-tx");
    g_assert_cmpstr(s, ==, "015a005a");
    g_free(s);
    qtest_quit(qts);
}

/*
 * D29 (12.1.5.3.7.1.4): controller FIFO channel with WCNT 2: EOW after two
 * words, then halted (a third word waits in the TX FIFO, TXFFE 0) until
 * WCNT is loaded again, which restarts the count: the third word goes.
 */
static void test_ctrl_wcnt_reload(void)
{
    QTestState *qts = start("-device spi-logger,id=tlog,bus=mcu_spi2,cs=1,"
                            "pattern=a1b2c3d4");
    const uint32_t conf = WL(8) | EPOL | PINS | FFER | FFEW;
    char *s;

    wr(qts, MCU_MCSPI2, XFERLEVEL, XL_WCNT(2));
    wr(qts, MCU_MCSPI2, CHCONF(1), conf | FORCE);
    wr(qts, MCU_MCSPI2, IRQSTATUS, 0xffffffff);
    wr(qts, MCU_MCSPI2, CHCTRL(1), 1);
    wr(qts, MCU_MCSPI2, TX(1), 0x01);
    wr(qts, MCU_MCSPI2, TX(1), 0x02);
    g_assert_true(rd(qts, MCU_MCSPI2, IRQSTATUS) & I_EOW);
    wr(qts, MCU_MCSPI2, TX(1), 0x03);           /* halted: waits */
    g_assert_false(rd(qts, MCU_MCSPI2, CHSTAT(1)) & TXFFE);
    wr(qts, MCU_MCSPI2, IRQSTATUS, I_EOW);
    wr(qts, MCU_MCSPI2, XFERLEVEL, XL_WCNT(2)); /* loaded again */
    g_assert_true(rd(qts, MCU_MCSPI2, CHSTAT(1)) & TXFFE);
    wr(qts, MCU_MCSPI2, TX(1), 0x04);
    g_assert_true(rd(qts, MCU_MCSPI2, IRQSTATUS) & I_EOW);
    for (int i = 0; i < 4; i++) {
        static const uint8_t pat[] = { 0xa1, 0xb2, 0xc3, 0xd4 };

        g_assert_cmphex(rd(qts, MCU_MCSPI2, RX(1)), ==, pat[i]);
    }
    wr(qts, MCU_MCSPI2, CHCTRL(1), 0);
    wr(qts, MCU_MCSPI2, CHCONF(1), conf);
    s = qom_get_str(qts, TLOG, "last-tx");
    g_assert_cmpstr(s, ==, "01020304");
    g_free(s);
    qtest_quit(qts);
}

/*
 * D32 (12.1.5.3.7.2.5): a peripheral FIFO channel with WCNT 2 takes no
 * word after EOW until WCNT is loaded again.
 */
static void test_periph_wcnt_reload(void)
{
    QTestState *qts = start(NULL);

    wr(qts, MCSPI4, XFERLEVEL, XL_WCNT(2));
    periph(qts, TRM_RX_ONLY | FFER);
    wr(qts, MCSPI4, TX(0), 0);
    cword(qts, 0x61);
    cword(qts, 0x62);
    g_assert_true(rd(qts, MCSPI4, IRQSTATUS) & I_EOW);
    cword(qts, 0x63);                           /* not taken */
    wr(qts, MCSPI4, XFERLEVEL, XL_WCNT(2));
    cword(qts, 0x64);                           /* taken */
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x61);
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x62);
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0x64);
    g_assert_true(rd(qts, MCSPI4, CHSTAT(0)) & RXFFE);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mcspi-behav/chconf-spienslv",
                   test_chconf_spienslv);
    qtest_add_func("/j784s4-mcspi-behav/periph-tx-only", test_periph_tx_only);
    qtest_add_func("/j784s4-mcspi-behav/periph-rx-only", test_periph_rx_only);
    qtest_add_func("/j784s4-mcspi-behav/periph-fifo-afl",
                   test_periph_fifo_afl);
    qtest_add_func("/j784s4-mcspi-behav/ctrl-rx-only-end",
                   test_ctrl_rx_only_end);
    qtest_add_func("/j784s4-mcspi-behav/ctrl-switch-channel",
                   test_ctrl_switch_channel);
    qtest_add_func("/j784s4-mcspi-behav/ctrl-tx-only-no-dma-read",
                   test_ctrl_tx_only_no_dma_read);
    qtest_add_func("/j784s4-mcspi-behav/ctrl-rx-only-one-dma-write",
                   test_ctrl_rx_only_one_dma_write);
    qtest_add_func("/j784s4-mcspi-behav/ctrl-force-over-reenable",
                   test_ctrl_force_over_reenable);
    qtest_add_func("/j784s4-mcspi-behav/ctrl-fifo-read-after-disable",
                   test_ctrl_fifo_read_after_disable);
    qtest_add_func("/j784s4-mcspi-behav/periph-fifo-overflow",
                   test_periph_fifo_overflow);
    qtest_add_func("/j784s4-mcspi-behav/periph-controller-clock",
                   test_periph_controller_clock);
    qtest_add_func("/j784s4-mcspi-behav/ctrl-turbo-two-channels",
                   test_ctrl_turbo_two_channels);
    qtest_add_func("/j784s4-mcspi-behav/ctrl-sbpol-between-words",
                   test_ctrl_sbpol_between_words);
    qtest_add_func("/j784s4-mcspi-behav/ctrl-wcnt-reload",
                   test_ctrl_wcnt_reload);
    qtest_add_func("/j784s4-mcspi-behav/periph-wcnt-reload",
                   test_periph_wcnt_reload);
    return g_test_run();
}
