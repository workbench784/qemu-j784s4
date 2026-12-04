/*
 * QTest: the J784S4 McSPI's DMA request lines (ti-mcspi "dma-tx" n,
 * "dma-rx" n), against TI TRM SPRUJ52E 12.1.5.3.8 (asserted when the
 * channel is enabled and TXn is empty / RXn holds a new word, masked by
 * CHCONF.DMAW / DMAR, de-asserted when TXn is loaded / RXn is read) and
 * 12.1.5.3.6.1-2 (with the FIFO: a request per AEL + 1 bytes free / AFL + 1
 * bytes in, down after the first access, no new one until AEL + 1 / AFL + 1
 * bytes were written / read). The PDMA counts rising edges (Tables 10-207
 * to 10-221, trigger type Edge), so every case counts them: exactly one per
 * request, none from reads or writes of other registers.
 *
 * The lines are watched by qtest_irq_intercept_out_named() (one list per
 * QEMU: "dma-tx" in one, "dma-rx" in another) and the rising edges counted
 * by qtest_get_irq_raises(). Channels 0-3 each, main_spi0, single channel
 * mode, 8-bit words, CLKD 0 (50 MHz FCLK: 160 ns a word).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define SPI0            0x02100000ULL   /* main_spi0 */
#define SPI0_PATH       "/machine/soc/main_spi0"

#define HL_REV          0x000
#define HL_HWINFO       0x004
#define HL_SYSCONFIG    0x010
#define REVISION        0x100
#define SYSCONFIG       0x110
#define SYSSTATUS       0x114
#define IRQSTATUS       0x118
#define IRQENABLE       0x11c
#define WAKEUPENABLE    0x120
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
#define MOD_SYSTEST     (1u << 3)
#define MOD_FDAA        (1u << 8)
#define SOFTRESET       (1u << 1)

#define WL(b)           (((b) - 1) << 7)
#define EPOL            (1u << 6)
#define RX_ONLY         (1u << 12)
#define TX_ONLY         (2u << 12)
#define DMAW            (1u << 14)
#define DMAR            (1u << 15)
#define DPE1            (1u << 17)
#define IS              (1u << 18)
#define FORCE           (1u << 20)
#define FFEW            (1u << 27)
#define FFER            (1u << 28)
#define CONF            (WL(8) | EPOL | IS | DPE1 | FORCE)

#define XFER(wcnt, afl, ael) (((wcnt) << 16) | ((afl) << 8) | (ael))

#define WORD_NS         160     /* 8 bits at 50 MHz, CLKD 0 */

static uint32_t rd(QTestState *qts, uint32_t off)
{
    return qtest_readl(qts, SPI0 + off);
}

static void wr(QTestState *qts, uint32_t off, uint32_t v)
{
    qtest_writel(qts, SPI0 + off, v);
}

/* main_spi0 with its "dma-tx" (rx false) or "dma-rx" lines intercepted. */
static QTestState *start(bool rx, bool timing)
{
    QTestState *qts = qtest_initf(
        "-machine j784s4-evm%s "
        "-device spi-logger,id=l0,bus=main_spi0,cs=0,pattern=a1b2c3d4 "
        "-device spi-logger,id=l1,bus=main_spi0,cs=1,pattern=a1b2c3d4",
        timing ? "" : " -global ti-mcspi.bit-timing=off");

    qtest_irq_intercept_out_named(qts, SPI0_PATH, rx ? "dma-rx" : "dma-tx");
    wr(qts, SYSCONFIG, 0x15 | SOFTRESET);
    wr(qts, MODULCTRL, MOD_SINGLE);
    return qts;
}

/* The line of channel n: its level and its rising edges so far. */
static void check(QTestState *qts, int n, bool level, unsigned rises)
{
    g_assert_cmpint(qtest_get_irq(qts, n), ==, level);
    g_assert_cmpuint(qtest_get_irq_raises(qts, n), ==, rises);
}

/* The other channels' lines: low, never raised. */
static void check_others(QTestState *qts, int n)
{
    for (int i = 0; i < 4; i++) {
        if (i != n) {
            check(qts, i, false, 0);
        }
    }
}

/*
 * Reads of every register but the data registers RXn and DAFRX, and
 * writes that do not serve the request (IRQSTATUS clear, IRQENABLE,
 * WAKEUPENABLE, CHCONF rewritten, FORCE toggled as Linux does for its
 * chip select): the line of channel n stays as it is, with no edge.
 */
static void unrelated(QTestState *qts, int n, uint32_t conf)
{
    static const uint32_t regs[] = {
        HL_REV, HL_HWINFO, HL_SYSCONFIG, REVISION, SYSCONFIG, SYSSTATUS,
        IRQSTATUS, IRQENABLE, WAKEUPENABLE, SYST, MODULCTRL, XFERLEVEL,
        DAFTX,
    };
    bool level = qtest_get_irq(qts, n);
    unsigned rises = qtest_get_irq_raises(qts, n);

    for (int r = 0; r < ARRAY_SIZE(regs); r++) {
        (void)rd(qts, regs[r]);
    }
    for (int i = 0; i < 4; i++) {
        (void)rd(qts, CHCONF(i));
        (void)rd(qts, CHSTAT(i));
        (void)rd(qts, CHCTRL(i));
        (void)rd(qts, TX(i));
    }
    check(qts, n, level, rises);
    wr(qts, IRQSTATUS, 0xffffffff);
    wr(qts, IRQENABLE, 0x2777f);
    wr(qts, IRQENABLE, 0);
    wr(qts, WAKEUPENABLE, 0);
    wr(qts, CHCONF(n), conf);
    wr(qts, CHCONF(n), conf & ~FORCE);
    wr(qts, CHCONF(n), conf);
    check(qts, n, level, rises);
}

/*
 * Without the FIFO, transmit-receive: up while TXn is empty; a TXn write
 * takes it down, the word goes to the shift register at once (bit timing
 * off) and TXn is empty again: up, a second edge. Rule 3 holds the next
 * word while RXn is full: down until RXn is read.
 */
static void test_tx_plain(void)
{
    for (int n = 0; n < 4; n++) {
        QTestState *qts = start(false, false);
        uint32_t conf = CONF | DMAW;

        wr(qts, CHCONF(n), conf);
        check(qts, n, false, 0);                /* channel disabled */
        wr(qts, CHCTRL(n), 1);
        check(qts, n, true, 1);                 /* TXn empty */
        unrelated(qts, n, conf);
        check(qts, n, true, 1);
        wr(qts, TX(n), 0x10);                   /* served, shifted at once */
        check(qts, n, true, 2);
        unrelated(qts, n, conf);
        wr(qts, TX(n), 0x11);                   /* RXn full: TXn waits */
        check(qts, n, false, 2);
        unrelated(qts, n, conf);
        (void)rd(qts, RX(n));                   /* 0x11 goes: TXn empty */
        check(qts, n, true, 3);
        (void)rd(qts, RX(n));                   /* RX read: not the TX line */
        check(qts, n, true, 3);
        wr(qts, CHCONF(n), CONF);               /* DMAW 0: masked */
        check(qts, n, false, 3);
        wr(qts, CHCONF(n), conf);               /* unmasked: a request */
        check(qts, n, true, 4);
        wr(qts, CHCTRL(n), 0);                  /* disabled */
        check(qts, n, false, 4);
        check_others(qts, n);
        qtest_quit(qts);
    }
}

/*
 * Without the FIFO, receive: up when RXn holds a new word, down at the RXn
 * read. Receive-only: each read lets the next word in at once (bit timing
 * off): down and up again, one edge per word.
 */
static void test_rx_plain(void)
{
    for (int n = 0; n < 4; n++) {
        QTestState *qts = start(true, false);
        uint32_t conf = CONF | DMAR;

        wr(qts, CHCONF(n), conf);
        wr(qts, CHCTRL(n), 1);
        check(qts, n, false, 0);                /* nothing received */
        unrelated(qts, n, conf);
        check(qts, n, false, 0);
        wr(qts, TX(n), 0x55);
        check(qts, n, true, 1);                 /* RXS */
        unrelated(qts, n, conf);
        check(qts, n, true, 1);
        (void)rd(qts, RX(n));
        check(qts, n, false, 1);                /* served */
        (void)rd(qts, RX(n));                   /* nothing new: stays */
        check(qts, n, false, 1);
        wr(qts, TX(n), 0x56);
        check(qts, n, true, 2);
        wr(qts, CHCONF(n), CONF);               /* DMAR 0: masked */
        check(qts, n, false, 2);
        wr(qts, CHCONF(n), conf);               /* unmasked: a request */
        check(qts, n, true, 3);
        wr(qts, CHCTRL(n), 0);
        check(qts, n, false, 3);

        /* receive-only: one dummy write, then a word per read */
        conf = CONF | DMAR | RX_ONLY;
        wr(qts, CHCONF(n), conf);
        wr(qts, CHCTRL(n), 1);
        check(qts, n, false, 3);
        wr(qts, TX(n), 0);
        check(qts, n, true, 4);
        for (unsigned i = 1; i <= 8; i++) {
            (void)rd(qts, RX(n));
            check(qts, n, true, 4 + i);
        }
        unrelated(qts, n, conf);
        check(qts, n, true, 12);
        wr(qts, CHCTRL(n), 0);
        check(qts, n, false, 12);
        check_others(qts, n);
        qtest_quit(qts);
    }
}

/* DMAW and DMAR 0: the same transfers never raise a line. */
static void test_masked(void)
{
    for (int rx = 0; rx < 2; rx++) {
        QTestState *qts = start(rx, false);

        for (int n = 0; n < 4; n++) {
            wr(qts, CHCONF(n), CONF);
            wr(qts, CHCTRL(n), 1);
            wr(qts, TX(n), 0x10);
            wr(qts, TX(n), 0x11);
            (void)rd(qts, RX(n));
            (void)rd(qts, RX(n));
            wr(qts, CHCTRL(n), 0);
            wr(qts, XFERLEVEL, XFER(4, 0, 0));
            wr(qts, CHCONF(n), CONF | FFER | FFEW);
            wr(qts, CHCTRL(n), 1);
            for (int i = 0; i < 4; i++) {
                wr(qts, TX(n), i);
            }
            for (int i = 0; i < 4; i++) {
                (void)rd(qts, RX(n));
            }
            wr(qts, CHCTRL(n), 0);
            wr(qts, CHCONF(n), CONF & ~FORCE);
            wr(qts, XFERLEVEL, 0);
        }
        for (int n = 0; n < 4; n++) {
            check(qts, n, false, 0);
        }
        qtest_quit(qts);
    }
}

/*
 * Transmit FIFO (12.1.5.3.6.2), bit timing off, transmit-only: the words
 * leave as they are written, so the FIFO stays empty. AEL 3 (4 bytes):
 * up at the enable, down at the first write, up again after the fourth.
 * AEL 0: down and up at every write, one edge each.
 */
static void test_tx_fifo(void)
{
    for (int n = 0; n < 4; n++) {
        QTestState *qts = start(false, false);
        uint32_t conf = CONF | TX_ONLY | FFEW | DMAW;
        unsigned r = 0;

        wr(qts, XFERLEVEL, XFER(0, 0, 3));
        wr(qts, CHCONF(n), conf);
        check(qts, n, false, 0);
        wr(qts, CHCTRL(n), 1);
        check(qts, n, true, ++r);
        unrelated(qts, n, conf);
        check(qts, n, true, r);
        for (int blk = 0; blk < 3; blk++) {
            for (int i = 1; i <= 4; i++) {
                wr(qts, TX(n), i);
                if (i < 4) {
                    check(qts, n, false, r);
                    unrelated(qts, n, conf);
                    check(qts, n, false, r);
                }
            }
            check(qts, n, true, ++r);
        }
        wr(qts, CHCTRL(n), 0);
        check(qts, n, false, r);

        wr(qts, XFERLEVEL, XFER(0, 0, 0));
        wr(qts, CHCTRL(n), 1);
        check(qts, n, true, ++r);
        for (int i = 0; i < 10; i++) {
            wr(qts, TX(n), i);
            check(qts, n, true, ++r);
        }
        wr(qts, CHCONF(n), conf & ~DMAW);
        check(qts, n, false, r);
        wr(qts, TX(n), 0xaa);
        check(qts, n, false, r);
        wr(qts, CHCTRL(n), 0);
        check_others(qts, n);
        qtest_quit(qts);
    }
}

/*
 * Receive FIFO (12.1.5.3.6.1), bit timing off, receive-only with WCNT 8:
 * the dummy write brings all 8 words in. AFL 3 (4 bytes): up, down at the
 * first read, up again after the fourth read (4 words left), then down
 * for good after the eighth. AFL 0: one edge per word while words are left.
 */
static void test_rx_fifo(void)
{
    for (int n = 0; n < 4; n++) {
        QTestState *qts = start(true, false);
        uint32_t conf = CONF | RX_ONLY | FFER | DMAR;
        unsigned r = 0;

        wr(qts, XFERLEVEL, XFER(8, 3, 0));
        wr(qts, CHCONF(n), conf);
        wr(qts, CHCTRL(n), 1);
        check(qts, n, false, 0);
        wr(qts, TX(n), 0);
        check(qts, n, true, ++r);
        unrelated(qts, n, conf);
        check(qts, n, true, r);
        for (int i = 1; i <= 8; i++) {
            (void)rd(qts, RX(n));
            if (i == 4) {
                check(qts, n, true, ++r);       /* 4 more in the FIFO */
            } else {
                check(qts, n, false, r);
                unrelated(qts, n, conf);
                check(qts, n, false, r);
            }
        }
        wr(qts, CHCTRL(n), 0);
        check(qts, n, false, r);

        wr(qts, XFERLEVEL, XFER(8, 0, 0));
        wr(qts, CHCTRL(n), 1);
        wr(qts, TX(n), 0);
        check(qts, n, true, ++r);
        for (int i = 1; i <= 8; i++) {
            (void)rd(qts, RX(n));
            if (i < 8) {
                check(qts, n, true, ++r);
            } else {
                check(qts, n, false, r);        /* FIFO empty */
            }
        }
        wr(qts, CHCTRL(n), 0);
        check_others(qts, n);
        qtest_quit(qts);
    }
}

/*
 * The rise points in time (bit timing on, 160 ns a word), channel 0 and 3.
 * Without the FIFO: a TXn write with the shift register busy holds TXn
 * full until the word in it ends; RXS (and "dma-rx") at the word's end.
 */
static void test_plain_timing(void)
{
    for (int n = 0; n < 4; n += 3) {
        QTestState *qts = start(false, true);

        wr(qts, CHCONF(n), CONF | TX_ONLY | DMAW);
        wr(qts, CHCTRL(n), 1);
        check(qts, n, true, 1);
        wr(qts, TX(n), 0x01);                   /* into the shift register */
        check(qts, n, true, 2);
        wr(qts, TX(n), 0x02);                   /* waits in TXn */
        check(qts, n, false, 2);
        qtest_clock_step(qts, WORD_NS - 1);
        check(qts, n, false, 2);
        qtest_clock_step(qts, 1);               /* 0x01 ends, 0x02 loads */
        check(qts, n, true, 3);
        qtest_clock_step(qts, 4 * WORD_NS);     /* nothing more to send */
        check(qts, n, true, 3);
        wr(qts, CHCTRL(n), 0);
        check(qts, n, false, 3);
        qtest_quit(qts);

        qts = start(true, true);
        wr(qts, CHCONF(n), CONF | DMAR);
        wr(qts, CHCTRL(n), 1);
        wr(qts, TX(n), 0x01);
        check(qts, n, false, 0);
        qtest_clock_step(qts, WORD_NS - 1);
        check(qts, n, false, 0);
        qtest_clock_step(qts, 1);               /* the word is in */
        check(qts, n, true, 1);
        (void)rd(qts, RX(n));
        check(qts, n, false, 1);
        wr(qts, CHCTRL(n), 0);
        qtest_quit(qts);
    }
}

/*
 * The FIFO's rise points in time. Transmit-only, AEL 31 (32 bytes), 64
 * bytes of FIFO: up at the enable; the first write loads the shift
 * register, writes 2-32 fill 31 entries and the 32nd write makes the
 * next request (33 free); writes 33-64 leave 1 free: down. Then 31 word
 * ends free 31 more: up at the 31st, not before.
 * Receive-only, AFL 3 (4 bytes): up at the end of the 4th word.
 */
static void test_fifo_timing(void)
{
    for (int n = 0; n < 4; n += 3) {
        QTestState *qts = start(false, true);

        wr(qts, XFERLEVEL, XFER(0, 0, 31));
        wr(qts, CHCONF(n), CONF | TX_ONLY | FFEW | DMAW);
        wr(qts, CHCTRL(n), 1);
        check(qts, n, true, 1);
        for (int i = 1; i <= 64; i++) {
            wr(qts, TX(n), i);
            check(qts, n, i == 32, i < 32 ? 1 : 2);
        }
        qtest_clock_step(qts, 30 * WORD_NS);
        check(qts, n, false, 2);
        qtest_clock_step(qts, WORD_NS);
        check(qts, n, true, 3);
        wr(qts, CHCTRL(n), 0);
        check(qts, n, false, 3);
        qtest_quit(qts);

        qts = start(true, true);
        wr(qts, XFERLEVEL, XFER(0, 3, 0));
        wr(qts, CHCONF(n), CONF | RX_ONLY | FFER | DMAR);
        wr(qts, CHCTRL(n), 1);
        wr(qts, TX(n), 0);                      /* the dummy word */
        qtest_clock_step(qts, 4 * WORD_NS - 1);
        check(qts, n, false, 0);
        qtest_clock_step(qts, 1);               /* 4 bytes in */
        check(qts, n, true, 1);
        for (int i = 1; i <= 4; i++) {
            (void)rd(qts, RX(n));
            check(qts, n, false, 1);
        }
        qtest_clock_step(qts, 4 * WORD_NS);     /* 4 more */
        check(qts, n, true, 2);
        wr(qts, CHCTRL(n), 0);
        check(qts, n, false, 2);
        qtest_quit(qts);
    }
}

/*
 * FDAA (DAFTX / DAFRX serve the FIFO channel's requests), the system
 * test mode (no transfers, no requests) and a soft reset (all down).
 */
static void test_daf_systest_reset(void)
{
    QTestState *qts = start(false, false);

    wr(qts, MODULCTRL, MOD_SINGLE | MOD_FDAA);
    wr(qts, XFERLEVEL, XFER(0, 0, 0));
    wr(qts, CHCONF(2), CONF | TX_ONLY | FFEW | DMAW);
    wr(qts, CHCTRL(2), 1);
    check(qts, 2, true, 1);
    wr(qts, TX(2), 0x01);                       /* TX2 not used with FDAA */
    check(qts, 2, true, 1);
    wr(qts, DAFTX, 0x01);
    check(qts, 2, true, 2);
    wr(qts, CHCTRL(2), 0);
    wr(qts, MODULCTRL, MOD_SINGLE | MOD_SYSTEST);
    wr(qts, CHCONF(2), CONF | DMAW);
    wr(qts, CHCTRL(2), 1);
    check(qts, 2, false, 2);                    /* system test: none */
    wr(qts, MODULCTRL, MOD_SINGLE);
    check(qts, 2, true, 3);
    wr(qts, SYSCONFIG, 0x15 | SOFTRESET);
    check(qts, 2, false, 3);
    qtest_quit(qts);

    qts = start(true, false);
    wr(qts, MODULCTRL, MOD_SINGLE | MOD_FDAA);
    wr(qts, XFERLEVEL, XFER(2, 0, 0));
    wr(qts, CHCONF(1), CONF | RX_ONLY | FFER | DMAR);
    wr(qts, CHCTRL(1), 1);
    wr(qts, TX(1), 0);
    check(qts, 1, true, 1);
    (void)rd(qts, RX(1));                       /* RX1 not used with FDAA */
    check(qts, 1, true, 1);
    (void)rd(qts, DAFRX);
    check(qts, 1, true, 2);
    (void)rd(qts, DAFRX);
    check(qts, 1, false, 2);
    qtest_quit(qts);
}

/*
 * The FIFO with WCNT (TRM 12.1.5.3.6.3, HW-VERIFY in the model): once
 * WCNT words were written, no further write request, also with the FIFO
 * empty again; the next enable starts a new count. AEL 0, WCNT 4, bit
 * timing off and on. Without this a PDMA, which keeps its channel from
 * one transfer to the next as TI's Linux does, takes a request after the
 * last word and writes the next transfer's first word ahead.
 */
static void test_tx_fifo_wcnt(void)
{
    for (int timing = 0; timing < 2; timing++) {
        QTestState *qts = start(false, timing);
        uint32_t conf = CONF | TX_ONLY | FFEW | DMAW;
        unsigned r = 0;

        wr(qts, XFERLEVEL, XFER(4, 0, 0));
        wr(qts, CHCONF(0), conf);
        wr(qts, CHCTRL(0), 1);
        check(qts, 0, true, ++r);
        for (int i = 0; i < 3; i++) {
            wr(qts, TX(0), 0x40 + i);
            check(qts, 0, true, ++r);
        }
        wr(qts, TX(0), 0x43);                   /* the 4th word: no more */
        check(qts, 0, false, r);
        qtest_clock_step(qts, 10 * WORD_NS);    /* all shifted, FIFO empty */
        g_assert_true(rd(qts, IRQSTATUS) & (1u << 17));     /* EOW */
        check(qts, 0, false, r);
        unrelated(qts, 0, conf);
        check(qts, 0, false, r);
        wr(qts, CHCTRL(0), 0);
        wr(qts, CHCTRL(0), 1);                  /* a new transfer */
        check(qts, 0, true, ++r);
        check_others(qts, 0);
        qtest_quit(qts);
    }
}

/*
 * The IRQSTATUS events with DMA and the FIFO: the 12.1.5.3.6.1/2 notes
 * say the IRQSTATUS bits are not there in DMA mode, while TI's DMA flow
 * tables read TXx_EMPTY and RXx_FULL from IRQSTATUS; the model sets them
 * as without DMA (the HW-VERIFY mark in hw/ssi/ti-mcspi.c). Transmit:
 * TX0_EMPTY with the request at the enable and again after AEL + 1
 * bytes. Receive: RX0_FULL with the request once AFL + 1 bytes are in.
 */
static void test_irqstatus_fifo(void)
{
    QTestState *qts = start(false, false);
    uint32_t conf = CONF | TX_ONLY | FFEW | DMAW;

    wr(qts, IRQSTATUS, 0xffffffff);
    wr(qts, XFERLEVEL, XFER(0, 0, 3));
    wr(qts, CHCONF(0), conf);
    wr(qts, CHCTRL(0), 1);
    check(qts, 0, true, 1);
    g_assert_cmphex(rd(qts, IRQSTATUS) & 1u, ==, 1u);   /* TX0_EMPTY */
    wr(qts, IRQSTATUS, 1u);
    g_assert_cmphex(rd(qts, IRQSTATUS) & 1u, ==, 0);
    for (int i = 1; i <= 4; i++) {
        wr(qts, TX(0), i);
    }
    check(qts, 0, true, 2);
    g_assert_cmphex(rd(qts, IRQSTATUS) & 1u, ==, 1u);
    wr(qts, CHCTRL(0), 0);
    qtest_quit(qts);

    qts = start(true, false);
    conf = CONF | RX_ONLY | FFER | DMAR;
    wr(qts, IRQSTATUS, 0xffffffff);
    wr(qts, XFERLEVEL, XFER(8, 3, 0));
    wr(qts, CHCONF(0), conf);
    wr(qts, CHCTRL(0), 1);
    check(qts, 0, false, 0);
    g_assert_cmphex(rd(qts, IRQSTATUS) & 4u, ==, 0);    /* RX0_FULL */
    wr(qts, TX(0), 0);
    check(qts, 0, true, 1);
    g_assert_cmphex(rd(qts, IRQSTATUS) & 4u, ==, 4u);
    wr(qts, CHCTRL(0), 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mcspi/dma/tx-plain", test_tx_plain);
    qtest_add_func("/j784s4-mcspi/dma/rx-plain", test_rx_plain);
    qtest_add_func("/j784s4-mcspi/dma/masked", test_masked);
    qtest_add_func("/j784s4-mcspi/dma/tx-fifo", test_tx_fifo);
    qtest_add_func("/j784s4-mcspi/dma/tx-fifo-wcnt", test_tx_fifo_wcnt);
    qtest_add_func("/j784s4-mcspi/dma/rx-fifo", test_rx_fifo);
    qtest_add_func("/j784s4-mcspi/dma/irqstatus-fifo", test_irqstatus_fifo);
    qtest_add_func("/j784s4-mcspi/dma/plain-timing", test_plain_timing);
    qtest_add_func("/j784s4-mcspi/dma/fifo-timing", test_fifo_timing);
    qtest_add_func("/j784s4-mcspi/dma/daf-systest-reset",
                   test_daf_systest_reset);
    return g_test_run();
}
