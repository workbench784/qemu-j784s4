/*
 * QTest: J784S4 McSPI target (peripheral) mode over the SoC's internal
 * links (TRM SPRUJ52E 5.5.25.3): MCSPI3 as initiator of MCU_MCSPI1, and
 * MCU_MCSPI2 of MCSPI4 (which has no initiator mode). Channel 0 only;
 * SPIENSLV, EPOL, TX0_UNDERFLOW, RX0_OVERFLOW, own word lengths, the
 * FIFO with WCNT, 3-pin mode, a select dropped inside a word, system
 * test mode's select inputs, MCU_SPI1_CTRL.SPI1_LINKDIS.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MCSPI3          0x02130000ULL
#define MCSPI4          0x02140000ULL
#define MCU_MCSPI0      0x40300000ULL
#define MCU_MCSPI1      0x40310000ULL
#define MCU_MCSPI2      0x40320000ULL

#define SYSCONFIG       0x110
#define IRQSTATUS       0x118
#define SYST            0x124
#define MODULCTRL       0x128
#define CHCONF(n)       (0x12c + 0x14 * (n))
#define CHSTAT(n)       (0x130 + 0x14 * (n))
#define CHCTRL(n)       (0x134 + 0x14 * (n))
#define TX(n)           (0x138 + 0x14 * (n))
#define RX(n)           (0x13c + 0x14 * (n))
#define XFERLEVEL       0x17c

/* MCU_CTRL_MMR0 partition 1: MCU_SPI1_CTRL and the LOCK1 kick registers */
#define MCU_CTRL_MMR0   0x40f00000ULL
#define MCU_SPI1_CTRL   0x4060
#define LOCK1_KICK0     0x5008
#define LOCK1_KICK1     0x500c

#define MOD_SINGLE      (1u << 0)
#define MOD_PIN34       (1u << 1)
#define MOD_MS          (1u << 2)
#define MOD_SYSTEST     (1u << 3)

#define WL(b)           (((b) - 1) << 7)
#define EPOL            (1u << 6)
#define RX_ONLY         (1u << 12)
#define TX_ONLY         (2u << 12)
#define DPE1            (1u << 17)
#define IS              (1u << 18)
#define FORCE           (1u << 20)
#define SPIENSLV(n)     ((n) << 21)
#define FFEW            (1u << 27)
#define FFER            (1u << 28)
#define PINS            (IS | DPE1)

#define RXS             (1u << 0)
#define TXS             (1u << 1)
#define EOT             (1u << 2)
#define RXFFE           (1u << 5)

#define I_TX_EMPTY0     (1u << 0)
#define I_TX_EMPTY(n)   (1u << (4 * (n)))
#define I_TX_UNDERFLOW0 (1u << 1)
#define I_RX_FULL0      (1u << 2)
#define I_RX_OVERFLOW0  (1u << 3)
#define I_EOW           (1u << 17)

static uint32_t rd(QTestState *qts, uint64_t b, uint32_t off)
{
    return qtest_readl(qts, b + off);
}

static void wr(QTestState *qts, uint64_t b, uint32_t off, uint32_t v)
{
    qtest_writel(qts, b + off, v);
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm -global ti-mcspi.bit-timing=off");
    static const uint64_t all[] = { MCSPI3, MCSPI4, MCU_MCSPI1, MCU_MCSPI2 };

    for (int i = 0; i < ARRAY_SIZE(all); i++) {
        wr(qts, all[i], SYSCONFIG, 0x15 | 0x2);
    }
    return qts;
}

/* The initiator's word on channel ch, its select by FORCE around it. */
static uint32_t iword(QTestState *qts, uint64_t b, int ch, uint32_t conf,
                      uint32_t tx)
{
    uint32_t rx;

    wr(qts, b, CHCONF(ch), conf | FORCE);
    wr(qts, b, CHCTRL(ch), 1);
    wr(qts, b, TX(ch), tx);
    rx = rd(qts, b, RX(ch));
    wr(qts, b, CHCTRL(ch), 0);
    wr(qts, b, CHCONF(ch), conf);
    return rx;
}

/* MCSPI3 -> MCU_MCSPI1: words both ways, SPIENSLV picks the select. */
static void test_link_basic(void)
{
    QTestState *qts = start();
    uint32_t iconf = WL(8) | EPOL | PINS;       /* active-low select */

    wr(qts, MCSPI3, MODULCTRL, MOD_SINGLE);
    wr(qts, MCSPI3, CHCONF(2), iconf);          /* SPIEN[2] idles high */
    /* the target: reset mode is MS = 1; SPIEN[2], active low */
    g_assert_cmphex(rd(qts, MCU_MCSPI1, MODULCTRL), ==, MOD_MS);
    wr(qts, MCU_MCSPI1, CHCONF(0), WL(8) | EPOL | PINS | SPIENSLV(2));
    wr(qts, MCU_MCSPI1, IRQSTATUS, 0xffffffff);
    wr(qts, MCU_MCSPI1, CHCTRL(0), 1);
    g_assert_true(rd(qts, MCU_MCSPI1, IRQSTATUS) & I_TX_EMPTY0);
    wr(qts, MCU_MCSPI1, TX(0), 0x5a);
    g_assert_false(rd(qts, MCU_MCSPI1, CHSTAT(0)) & TXS);

    /* a word on another select: not this target */
    g_assert_cmphex(iword(qts, MCSPI3, 1, iconf, 0x11), ==, 0);
    g_assert_false(rd(qts, MCU_MCSPI1, CHSTAT(0)) & RXS);

    /* on SPIEN[2]: exchanged */
    g_assert_cmphex(iword(qts, MCSPI3, 2, iconf, 0xc3), ==, 0x5a);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, CHSTAT(0)) & (RXS | TXS | EOT), ==,
                    RXS | TXS | EOT);
    g_assert_true(rd(qts, MCU_MCSPI1, IRQSTATUS) & I_RX_FULL0);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, RX(0)), ==, 0xc3);

    /* TX0 not written again: the old word, TX0_UNDERFLOW */
    wr(qts, MCU_MCSPI1, IRQSTATUS, 0xffffffff);
    g_assert_cmphex(iword(qts, MCSPI3, 2, iconf, 0xc4), ==, 0x5a);
    g_assert_true(rd(qts, MCU_MCSPI1, IRQSTATUS) & I_TX_UNDERFLOW0);

    /* RX0 not read: RX0_OVERFLOW, overwritten */
    g_assert_false(rd(qts, MCU_MCSPI1, IRQSTATUS) & I_RX_OVERFLOW0);
    wr(qts, MCU_MCSPI1, TX(0), 0x5b);
    g_assert_cmphex(iword(qts, MCSPI3, 2, iconf, 0xc5), ==, 0x5b);
    g_assert_true(rd(qts, MCU_MCSPI1, IRQSTATUS) & I_RX_OVERFLOW0);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, RX(0)), ==, 0xc5);

    /* the target's select polarity must match: EPOL 0 = active high */
    wr(qts, MCU_MCSPI1, CHCTRL(0), 0);
    wr(qts, MCU_MCSPI1, CHCONF(0), WL(8) | PINS | SPIENSLV(2));
    wr(qts, MCU_MCSPI1, CHCTRL(0), 1);
    /*
     * The initiator's EPOL 1 select idles high, which this target takes
     * as selected: the word starts with the select's "inactive" edge
     * and a word sent with the select active (low) is not seen.
     */
    wr(qts, MCU_MCSPI1, TX(0), 0x66);
    g_assert_cmphex(iword(qts, MCSPI3, 2, iconf, 0xc6), ==, 0);
    g_assert_false(rd(qts, MCU_MCSPI1, CHSTAT(0)) & RXS);
    /* with a matching active-high initiator it works */
    g_assert_cmphex(iword(qts, MCSPI3, 2, WL(8) | PINS, 0xc7), ==, 0x66);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, RX(0)), ==, 0xc7);
    qtest_quit(qts);
}

/*
 * MCU_SPI1_CTRL.SPI1_LINKDIS (TRM 5.5.25.3): 1 puts MCSPI3 and MCU_MCSPI1
 * on their pins, so the target sees no select and no word; 0 links them
 * again. MCU_MCSPI2 -> MCSPI4 has no such switch.
 */
static void test_linkdis(void)
{
    QTestState *qts = start();
    uint32_t iconf = WL(8) | EPOL | PINS;

    wr(qts, MCU_CTRL_MMR0, LOCK1_KICK0, 0x68ef3490);
    wr(qts, MCU_CTRL_MMR0, LOCK1_KICK1, 0xd172bc5a);
    g_assert_cmphex(rd(qts, MCU_CTRL_MMR0, MCU_SPI1_CTRL), ==, 0);
    wr(qts, MCSPI3, MODULCTRL, MOD_SINGLE);
    wr(qts, MCSPI3, CHCONF(0), iconf);
    wr(qts, MCU_MCSPI1, CHCONF(0), WL(8) | EPOL | PINS | SPIENSLV(0));
    wr(qts, MCU_MCSPI1, CHCTRL(0), 1);
    wr(qts, MCU_MCSPI1, TX(0), 0x3c);

    /* linked (the default) */
    g_assert_cmphex(iword(qts, MCSPI3, 0, iconf, 0x81), ==, 0x3c);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, RX(0)), ==, 0x81);

    /* LINKDIS = 1: the target sees nothing */
    wr(qts, MCU_MCSPI1, TX(0), 0x3d);
    wr(qts, MCU_CTRL_MMR0, MCU_SPI1_CTRL, 1);
    g_assert_cmphex(rd(qts, MCU_CTRL_MMR0, MCU_SPI1_CTRL), ==, 1);
    g_assert_cmphex(iword(qts, MCSPI3, 0, iconf, 0x82), ==, 0);
    g_assert_false(rd(qts, MCU_MCSPI1, CHSTAT(0)) & RXS);

    /* a select held across LINKDIS = 1 is seen as dropped */
    wr(qts, MCSPI3, CHCONF(0), iconf | FORCE);
    wr(qts, MCU_CTRL_MMR0, MCU_SPI1_CTRL, 0);
    wr(qts, MCSPI3, CHCTRL(0), 1);
    wr(qts, MCSPI3, TX(0), 0x83);
    g_assert_cmphex(rd(qts, MCSPI3, RX(0)), ==, 0x3d);
    wr(qts, MCU_CTRL_MMR0, MCU_SPI1_CTRL, 1);
    wr(qts, MCSPI3, TX(0), 0x84);
    g_assert_cmphex(rd(qts, MCSPI3, RX(0)), ==, 0);
    wr(qts, MCSPI3, CHCTRL(0), 0);
    wr(qts, MCSPI3, CHCONF(0), iconf);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, RX(0)), ==, 0x83);
    g_assert_false(rd(qts, MCU_MCSPI1, CHSTAT(0)) & RXS);

    /* LINKDIS = 0 again: linked; TX0 not rewritten: the old word */
    wr(qts, MCU_CTRL_MMR0, MCU_SPI1_CTRL, 0);
    g_assert_cmphex(iword(qts, MCSPI3, 0, iconf, 0x85), ==, 0x3d);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, RX(0)), ==, 0x85);
    qtest_quit(qts);
}

/* Each side its own word length: the target frames ceil(WL/8) bytes. */
static void test_link_word_lengths(void)
{
    QTestState *qts = start();

    wr(qts, MCSPI3, MODULCTRL, MOD_SINGLE);
    wr(qts, MCU_MCSPI1, CHCONF(0), WL(16) | EPOL | PINS);
    wr(qts, MCU_MCSPI1, CHCTRL(0), 1);
    wr(qts, MCU_MCSPI1, TX(0), 0xbeef);
    /* one 16-bit initiator word = one target word */
    g_assert_cmphex(iword(qts, MCSPI3, 0, WL(16) | EPOL | PINS, 0x1234),
                    ==, 0xbeef);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, RX(0)), ==, 0x1234);
    /* two 8-bit initiator words in one select = one 16-bit target word */
    wr(qts, MCU_MCSPI1, TX(0), 0xcafe);
    wr(qts, MCSPI3, CHCONF(0), WL(8) | EPOL | PINS | FORCE);
    wr(qts, MCSPI3, CHCTRL(0), 1);
    wr(qts, MCSPI3, TX(0), 0x56);
    g_assert_cmphex(rd(qts, MCSPI3, RX(0)), ==, 0xca);
    g_assert_false(rd(qts, MCU_MCSPI1, CHSTAT(0)) & RXS);   /* half a word */
    wr(qts, MCSPI3, TX(0), 0x78);
    g_assert_cmphex(rd(qts, MCSPI3, RX(0)), ==, 0xfe);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, RX(0)), ==, 0x5678);
    /* half a word, then the select goes: dropped */
    wr(qts, MCSPI3, TX(0), 0x9a);
    (void)rd(qts, MCSPI3, RX(0));
    wr(qts, MCSPI3, CHCTRL(0), 0);
    wr(qts, MCSPI3, CHCONF(0), WL(8) | EPOL | PINS);
    g_assert_false(rd(qts, MCU_MCSPI1, CHSTAT(0)) & RXS);
    /* 12-bit words: 2 bytes, the top 4 bits dropped */
    wr(qts, MCU_MCSPI1, CHCTRL(0), 0);
    wr(qts, MCU_MCSPI1, CHCONF(0), WL(12) | EPOL | PINS);
    wr(qts, MCU_MCSPI1, CHCTRL(0), 1);
    wr(qts, MCU_MCSPI1, TX(0), 0xfabc);
    g_assert_cmphex(iword(qts, MCSPI3, 0, WL(12) | EPOL | PINS, 0x321),
                    ==, 0xabc);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, RX(0)), ==, 0x321);
    qtest_quit(qts);
}

/* The target's RX FIFO with WCNT: EOW, then it stops taking words. */
static void test_link_fifo(void)
{
    QTestState *qts = start();

    wr(qts, MCSPI3, MODULCTRL, MOD_SINGLE);
    wr(qts, MCU_MCSPI1, XFERLEVEL, 3 << 16);
    wr(qts, MCU_MCSPI1, CHCONF(0), WL(8) | EPOL | PINS | FFER | RX_ONLY);
    wr(qts, MCU_MCSPI1, CHCTRL(0), 1);
    for (int i = 0; i < 4; i++) {
        iword(qts, MCSPI3, 0, WL(8) | EPOL | PINS, 0x40 + i);
    }
    g_assert_true(rd(qts, MCU_MCSPI1, IRQSTATUS) & I_EOW);
    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(rd(qts, MCU_MCSPI1, RX(0)), ==, 0x40 + i);
    }
    g_assert_true(rd(qts, MCU_MCSPI1, CHSTAT(0)) & RXFFE);
    qtest_quit(qts);
}

/* 3-pin target: no select needed while channel 0 is enabled. */
static void test_link_pin34(void)
{
    QTestState *qts = start();

    wr(qts, MCSPI3, MODULCTRL, MOD_SINGLE | MOD_PIN34);
    wr(qts, MCU_MCSPI1, MODULCTRL, MOD_MS | MOD_PIN34);
    wr(qts, MCU_MCSPI1, CHCONF(0), WL(8) | PINS | SPIENSLV(3));
    wr(qts, MCU_MCSPI1, CHCTRL(0), 1);
    wr(qts, MCU_MCSPI1, TX(0), 0x99);
    g_assert_cmphex(iword(qts, MCSPI3, 1, WL(8) | PINS, 0x88), ==, 0x99);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, RX(0)), ==, 0x88);
    /* disabled: not taking part */
    wr(qts, MCU_MCSPI1, CHCTRL(0), 0);
    g_assert_cmphex(iword(qts, MCSPI3, 1, WL(8) | PINS, 0x87), ==, 0);
    qtest_quit(qts);
}

/*
 * MCU_MCSPI2 -> MCSPI4; MCSPI4 has no initiator mode: with MS = 0 it
 * shifts nothing. Channels 1-3 of a target do nothing.
 */
static void test_link_mcspi4(void)
{
    QTestState *qts = start();

    wr(qts, MCU_MCSPI2, MODULCTRL, MOD_SINGLE);
    wr(qts, MCSPI4, CHCONF(0), WL(8) | EPOL | PINS);
    wr(qts, MCSPI4, CHCTRL(0), 1);
    wr(qts, MCSPI4, TX(0), 0x3c);
    g_assert_cmphex(iword(qts, MCU_MCSPI2, 0, WL(8) | EPOL | PINS, 0xa5),
                    ==, 0x3c);
    g_assert_cmphex(rd(qts, MCSPI4, RX(0)), ==, 0xa5);

    /*
     * target channel 1: "Reading from or writing to a channel register
     * other than channel 0 has no effect" (TRM 12.1.5.3.4.1 Note): the
     * TX1 write is dropped (it was stored before the area fixer's round)
     */
    wr(qts, MCSPI4, CHCONF(1), WL(8) | EPOL | PINS);
    wr(qts, MCSPI4, CHCTRL(1), 1);
    wr(qts, MCSPI4, TX(1), 0x77);
    g_assert_cmphex(rd(qts, MCSPI4, TX(1)), ==, 0);
    g_assert_cmphex(iword(qts, MCU_MCSPI2, 1, WL(8) | EPOL | PINS, 0xa6),
                    ==, 0);
    g_assert_false(rd(qts, MCSPI4, CHSTAT(1)) & RXS);
    wr(qts, MCSPI4, CHCTRL(1), 0);

    /* MCSPI4 as initiator: refused, nothing on MCU_MCSPI2's side */
    wr(qts, MCU_MCSPI2, MODULCTRL, MOD_MS);
    wr(qts, MCU_MCSPI2, CHCONF(0), WL(8) | EPOL | PINS);
    wr(qts, MCU_MCSPI2, CHCTRL(0), 1);
    wr(qts, MCSPI4, CHCTRL(0), 0);
    wr(qts, MCSPI4, MODULCTRL, MOD_SINGLE);
    wr(qts, MCSPI4, CHCONF(0), WL(8) | EPOL | PINS | FORCE);
    wr(qts, MCSPI4, CHCTRL(0), 1);
    wr(qts, MCSPI4, TX(0), 0x12);
    g_assert_false(rd(qts, MCSPI4, CHSTAT(0)) & (RXS | EOT));
    g_assert_false(rd(qts, MCU_MCSPI2, CHSTAT(0)) & RXS);
    qtest_quit(qts);
}

/* System test mode: the initiator's SYST drives what the target reads. */
static void test_link_systest(void)
{
    QTestState *qts = start();

    wr(qts, MCSPI3, MODULCTRL, MOD_SINGLE | MOD_SYSTEST);
    wr(qts, MCU_MCSPI1, MODULCTRL, MOD_MS | MOD_SYSTEST);
    wr(qts, MCU_MCSPI1, SYST, 1u << 10);            /* SPIENDIR input */
    wr(qts, MCSPI3, SYST, 0x5);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, SYST) & 0xf, ==, 0x5);
    wr(qts, MCSPI3, SYST, 0xa);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, SYST), ==, (1u << 10) | 0xa);
    /* the initiator's inputs: not driven by the target, idle */
    wr(qts, MCSPI3, SYST, 1u << 10);
    g_assert_cmphex(rd(qts, MCSPI3, SYST) & 0xf, ==, 0);

    /*
     * SPICLK (bit 6), SPIDAT_1 (5), SPIDAT_0 (4) with their directions
     * SPIENDIR (10), SPIDATDIR1 (9), SPIDATDIR0 (8): an output bit of one
     * end is what the other end reads in its input bit (sheet 157
     * MCSPI_SYST; the link's wires, TRM 5.5.25.3)
     */
    wr(qts, MCU_MCSPI1, SYST, 0x700);               /* all inputs */
    wr(qts, MCSPI3, SYST, 0x60);                    /* SPICLK, SPIDAT_1 */
    g_assert_cmphex(rd(qts, MCSPI3, SYST), ==, 0x60);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, SYST), ==, 0x760);
    wr(qts, MCSPI3, SYST, 0x10);                    /* SPIDAT_0 */
    g_assert_cmphex(rd(qts, MCU_MCSPI1, SYST), ==, 0x710);
    /* a write to an input bit has no effect */
    wr(qts, MCU_MCSPI1, SYST, 0x700 | 0x6f);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, SYST), ==, 0x710);
    /* the target drives SPIDAT_0 and its selects, the initiator reads */
    wr(qts, MCSPI3, SYST, 0x500);                   /* SPIEN/CLK, DAT0 in */
    wr(qts, MCU_MCSPI1, SYST, 0x200 | 0x10 | 0x9);
    g_assert_cmphex(rd(qts, MCSPI3, SYST), ==, 0x500 | 0x10 | 0x9);
    wr(qts, MCU_MCSPI1, SYST, 0x200);
    g_assert_cmphex(rd(qts, MCSPI3, SYST), ==, 0x500);
    /* the other end out of system test mode drives none of them */
    wr(qts, MCU_MCSPI1, SYST, 0x200 | 0x10);
    wr(qts, MCU_MCSPI1, MODULCTRL, MOD_MS);
    g_assert_cmphex(rd(qts, MCSPI3, SYST), ==, 0x500);

    /* a McSPI on its pins: nothing drives them, inputs read 0 */
    wr(qts, MCU_MCSPI0, MODULCTRL, MOD_SYSTEST);
    wr(qts, MCU_MCSPI0, SYST, 0xff);
    g_assert_cmphex(rd(qts, MCU_MCSPI0, SYST), ==, 0xff);
    wr(qts, MCU_MCSPI0, SYST, 0x7ff);
    g_assert_cmphex(rd(qts, MCU_MCSPI0, SYST), ==, 0x780);
    qtest_quit(qts);
}

/*
 * Peripheral mode: only channel 0 can be enabled (TRM 12.1.5.3.4.1, its
 * Note, 12.1.5.4.1.1.8.1). A CHCTRL1-3 write is dropped: EN reads 0, no
 * TXn_EMPTY, CHSTAT TXS 0; setting MS clears an enable made in
 * controller mode. Channel 0 still enables.
 */
static void test_periph_ch123_enable(void)
{
    QTestState *qts = start();

    g_assert_cmphex(rd(qts, MCU_MCSPI1, MODULCTRL), ==, MOD_MS);
    wr(qts, MCU_MCSPI1, IRQSTATUS, 0xffffffff);
    for (int n = 1; n < 4; n++) {
        wr(qts, MCU_MCSPI1, CHCONF(n), WL(8) | EPOL | PINS);
        wr(qts, MCU_MCSPI1, CHCTRL(n), 0xff01);
        g_assert_cmphex(rd(qts, MCU_MCSPI1, CHCTRL(n)), ==, 0);
        g_assert_false(rd(qts, MCU_MCSPI1, CHSTAT(n)) & TXS);
        g_assert_false(rd(qts, MCU_MCSPI1, IRQSTATUS) & I_TX_EMPTY(n));
    }
    g_assert_cmphex(rd(qts, MCU_MCSPI1, IRQSTATUS), ==, 0);

    /* controller mode: channel 1 enables; MS = 1 then disables it */
    wr(qts, MCU_MCSPI1, MODULCTRL, MOD_SINGLE);
    wr(qts, MCU_MCSPI1, CHCTRL(1), 1);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, CHCTRL(1)), ==, 1);
    g_assert_true(rd(qts, MCU_MCSPI1, IRQSTATUS) & I_TX_EMPTY(1));
    wr(qts, MCU_MCSPI1, MODULCTRL, MOD_MS);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, CHCTRL(1)), ==, 0);
    g_assert_false(rd(qts, MCU_MCSPI1, CHSTAT(1)) & TXS);
    wr(qts, MCU_MCSPI1, MODULCTRL, MOD_SINGLE);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, CHCTRL(1)), ==, 0);
    wr(qts, MCU_MCSPI1, MODULCTRL, MOD_MS);

    /* channel 0 enables in peripheral mode, with TX0_EMPTY and TXS */
    wr(qts, MCU_MCSPI1, IRQSTATUS, 0xffffffff);
    wr(qts, MCU_MCSPI1, CHCONF(0), WL(8) | EPOL | PINS);
    wr(qts, MCU_MCSPI1, CHCTRL(0), 1);
    g_assert_cmphex(rd(qts, MCU_MCSPI1, CHCTRL(0)), ==, 1);
    g_assert_true(rd(qts, MCU_MCSPI1, CHSTAT(0)) & TXS);
    g_assert_true(rd(qts, MCU_MCSPI1, IRQSTATUS) & I_TX_EMPTY0);
    qtest_quit(qts);
}

/*
 * Peripheral with the TX FIFO: on a TX0_UNDERFLOW the word sent is the
 * old FIFO entry at the read pointer, not the last word written (TRM
 * 12.1.5.3.7.2.2). 8-bit words, FFEW only: 64 entries; after 64 words
 * the read pointer is back on the first one.
 */
static void test_periph_fifo_underflow(void)
{
    QTestState *qts = start();
    uint32_t iconf = WL(8) | EPOL | PINS;

    wr(qts, MCSPI3, MODULCTRL, MOD_SINGLE);
    wr(qts, MCSPI3, CHCONF(0), iconf);          /* SPIEN[0] idles high */
    wr(qts, MCU_MCSPI1, CHCONF(0), iconf | FFEW);
    wr(qts, MCU_MCSPI1, CHCTRL(0), 1);
    for (int i = 0; i < 64; i++) {
        wr(qts, MCU_MCSPI1, TX(0), 0x80 + i);
    }
    for (int i = 0; i < 64; i++) {
        g_assert_cmphex(iword(qts, MCSPI3, 0, iconf, i), ==, 0x80 + i);
    }
    wr(qts, MCU_MCSPI1, IRQSTATUS, 0xffffffff);
    /* empty: the entry at the read pointer (0x80), not 0xbf */
    g_assert_cmphex(iword(qts, MCSPI3, 0, iconf, 0x40), ==, 0x80);
    g_assert_true(rd(qts, MCU_MCSPI1, IRQSTATUS) & I_TX_UNDERFLOW0);
    /* the read pointer did not move */
    g_assert_cmphex(iword(qts, MCSPI3, 0, iconf, 0x41), ==, 0x80);
    /* a new word goes into that entry and is sent next */
    wr(qts, MCU_MCSPI1, IRQSTATUS, 0xffffffff);
    wr(qts, MCU_MCSPI1, TX(0), 0x55);
    g_assert_cmphex(iword(qts, MCSPI3, 0, iconf, 0x42), ==, 0x55);
    g_assert_false(rd(qts, MCU_MCSPI1, IRQSTATUS) & I_TX_UNDERFLOW0);
    /* empty again: the next entry, its old word 0x81 */
    g_assert_cmphex(iword(qts, MCSPI3, 0, iconf, 0x43), ==, 0x81);
    g_assert_true(rd(qts, MCU_MCSPI1, IRQSTATUS) & I_TX_UNDERFLOW0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mcspi/target/basic", test_link_basic);
    qtest_add_func("/j784s4-mcspi/target/word-lengths",
                   test_link_word_lengths);
    qtest_add_func("/j784s4-mcspi/target/fifo", test_link_fifo);
    qtest_add_func("/j784s4-mcspi/target/pin34", test_link_pin34);
    qtest_add_func("/j784s4-mcspi/target/mcspi4", test_link_mcspi4);
    qtest_add_func("/j784s4-mcspi/target/systest", test_link_systest);
    qtest_add_func("/j784s4-mcspi/target/linkdis", test_linkdis);
    qtest_add_func("/j784s4-mcspi/target/periph-ch123-enable",
                   test_periph_ch123_enable);
    qtest_add_func("/j784s4-mcspi/target/periph-fifo-underflow",
                   test_periph_fifo_underflow);
    return g_test_run();
}
