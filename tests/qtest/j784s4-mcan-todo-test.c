/*
 * QTests for the "todo: qtest" rows of the TRM 12.4.4.x MCAN behaviour
 * rows (the project's docs tree; TRM SPRUJ52E 12.4.4):
 * behaviours the model has and no other MCAN test shows. main_mcan0 sends,
 * main_mcan1 receives, main_mcan2 looks on (one can-bus).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * - /j784s4-mcan-todo/rxbuf-63 (row R9; TRM 12.4.4.3.7.3, 12.4.4.3.10.2: up
 *   to 64 dedicated Rx buffers): filter elements that store into Rx buffers
 *   63, 32, 31, 0 (standard) and 62 (extended); each frame lands in its
 *   element at RXBC.RBSA + index x element size, New Data bit index (NDAT1
 *   0-31, NDAT2 32-63) sets, the word after buffer 63 is untouched, both Rx
 *   FIFOs stay empty; buffer 63 is taken again once its New Data bit is
 *   cleared.
 * - /j784s4-mcan-todo/dual-same-id (row R12; TRM 12.4.4.3.7.1.2: a dual ID
 *   filter with both IDs equal filters one specific ID): SFT 1 with SFID1 =
 *   SFID2 = 155h takes 155h and neither neighbour (154h, 156h, 555h);
 *   EFT 1 with EFID1 = EFID2 = 1234567h takes that ID alone.
 * - /j784s4-mcan-todo/txp-other-node (row T15; TRM 12.4.4.3.8.1: the
 *   transmit pause lets other nodes send, even with lower-priority IDs):
 *   node 0 with CCCR.TXP has 100h and 101h requested; node 1 requests 7FFh
 *   when node 0's first frame ends: the looker-on gets 100h, 7FFh, 101h,
 *   and 101h waits for the end of 7FFh on the bus. Without TXP node 0's
 *   second frame starts at the end of the first and the order is 100h,
 *   101h, 7FFh, node 1's request waiting while 101h is on the bus.
 * - /j784s4-mcan-todo/arbitration (TRM 12.4.4.3.8.2: requested buffers
 *   compete externally with the other nodes' frames; 12.4.4.1, ISO
 *   11898-1 arbitration): while node 2's frame is on the bus node 0
 *   requests 300h, then node 1 200h; both wait, and at the frame's end 200h
 *   wins and 300h follows at its end. A standard and an extended frame of
 *   the same base ID requested in that order the other way round: the
 *   standard frame goes first. Of one ID a data frame goes before a
 *   remote frame (RTR dominant in the arbitration field), and a standard
 *   remote frame still before an extended frame of its base ID (IDE).
 * - /j784s4-mcan-todo/same-id-senders (ISO 11898-1 arbitration, bit
 *   error and error flags; TRM 12.4.4.3.8.2): nodes 0 and 1 start the
 *   same standard ID together at the end of node 2's frame. Equal frames:
 *   one copy reaches node 2, both senders read TXBTO, TEC 0, and neither
 *   stores the other's copy. Data 11h on node 0 and 12h on node 1: the
 *   first differing bit is recessive on node 1, whose active error flag
 *   destroys the frame: both read LEC 4 (Bit1Error) and TEC + 8 per try,
 *   nothing reaches node 2; after 16 tries both are error passive (TEC
 *   128), and on the 17th node 1's passive error flag lets node 0's frame
 *   through (TEC 127, error active again; node 1 TEC 136), node 1's own
 *   frame follows at its end (TEC 135).
 * - /j784s4-mcan-todo/three-same-id-senders (ISO 11898-1 arbitration, bit
 *   error and error flags; TRM 12.4.4.3.8.2): nodes 0, 1 and 2 start the
 *   same standard ID together at the end of node 3's frame. Three equal
 *   frames: one copy reaches node 3, all three read TXBTO and TEC 0.
 *   Data 11h, 11h and 12h: node 2's active error flag destroys the frame,
 *   all three read LEC 4 and TEC + 8 per try; after 16 tries all are error
 *   passive, and on the 17th node 2 drops out with its passive flag while
 *   nodes 0 and 1 complete their equal frames as one (TEC 127 each, node 2
 *   TEC 136); node 2's own frame follows at its end (TEC 135). Node 3
 *   gets 11h once and 12h; node 2 stores neither 11h copy.
 * - /j784s4-mcan-todo/rate-mismatch (ISO 11898-1 bit stuffing and error
 *   flags; TRM 12.4.4.3.3.5): node 1 runs at 250 kbit/s, nodes 0 and 2 at
 *   500 kbit/s. Node 0's frame reads as a stuff error at node 1 (LEC 1,
 *   IR.PEA, REC + 1 per try), whose active error flag destroys it: node 0
 *   reads LEC 4 and TEC + 8 per try, node 2 gets nothing; after 32 tries node 0
 *   is bus-off and node 1's REC is 32.
 * - /j784s4-mcan-todo/data-rate-mismatch (sheet 155 PSR.DLEC, IR.PED;
 *   TRM 12.4.4.3.3.4 bit rate switching): FD frames with BRS, equal
 *   nominal rates, node 1's data rate half the others'. Node 1 reads
 *   DLEC 1 with LEC unchanged, IR.PED (not PEA), REC + 1 per try; its
 *   active error flag destroys the frame: node 0 reads DLEC 4, IR.PED and
 *   TEC + 8 per try, bus-off after 32; node 2 gets nothing.
 * - /j784s4-mcan-todo/data-rate-search: the same with node 1 in restricted
 *   operation: DLEC 1 and IR.PED, REC frozen, CEL + 1, the frame reaches
 *   node 2; at the sender's data rate node 1 stores the next frame, DLEC 0.
 * - /j784s4-mcan-todo/rate-search (TRM 12.4.4.3.3.5: restricted operation
 *   for software that tests bit rates, leaving it after a valid frame):
 *   node 1 in restricted operation (CCCR.ASM) at 250 kbit/s reads the stuff
 *   error (LEC 1, CEL + 1) with REC frozen at 0, sends no error flag, so
 *   node 0's frame reaches node 2 and node 0 reads TXBTO with TEC 0; node 1
 *   stores nothing. Set to 500 kbit/s, still in ASM, node 1 stores the
 *   next frame and reads LEC 0.
 * - /j784s4-mcan-todo/ram-order (row X3; TRM 12.4.4.3.10.1: the Message RAM
 *   sections may be placed in any order): both nodes with the sections in
 *   the reverse of the usual order (Tx buffers first, then Tx event FIFO,
 *   Rx buffers, Rx FIFO 1, Rx FIFO 0, extended filters, standard filters
 *   last); frames through each filter list land in Rx FIFO 0, Rx FIFO 1
 *   and an Rx buffer, the Tx events in the sender's Tx event FIFO, the
 *   filter elements are unchanged, IR.MRAF stays 0.
 *
 * Row X2 (TOCC.ETOC) is /j784s4-mcan-t2a/toc-etoc of j784s4-mcan-t2a-test.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

static uint64_t SS(int n)
{
    return 0x02700000ULL + n * 0x10000;
}

static uint64_t CORE(int n)
{
    return SS(n) + 0x1000;
}

static uint64_t MRAM(int n)
{
    return SS(n) + 0x8000;
}

#define CCCR    0x18
#define NBTP    0x1c
#define IR      0x50
#define GFC     0x80
#define SIDFC   0x84
#define XIDFC   0x88
#define NDAT1   0x98
#define NDAT2   0x9c
#define RXF0C   0xa0
#define RXF0S   0xa4
#define RXBC    0xac
#define RXF1C   0xb0
#define RXF1S   0xb4
#define RXESC   0xbc
#define TXBC    0xc0
#define TXFQS   0xc4
#define TXESC   0xc8
#define TXBRP   0xcc
#define TXBAR   0xd0
#define TXBTO   0xd8
#define TXEFC   0xf0
#define TXEFS   0xf4

#define INIT    0x1
#define CCE     0x2
#define TXP     0x4000

#define IR_MRAF (1u << 17)
#define IR_DRX  (1u << 19)

/* the usual layout (TI's dtb bosch,mram-cfg), bytes */
#define SIDF_OFF 0x0000
#define XIDF_OFF 0x0200
#define RXF0_OFF 0x0400
#define RXF1_OFF 0x1600
#define RXB_OFF  0x2800
#define TXE_OFF  0x3a00
#define TXB_OFF  0x3b00
#define ELEM     72

/* the reverse layout of /ram-order, bytes */
#define R_TXB_OFF  0x0000       /* 4 Tx buffers */
#define R_TXE_OFF  0x0120       /* 4 Tx event elements */
#define R_RXB_OFF  0x0140       /* Rx buffers 0 and 1 */
#define R_RXF1_OFF 0x01d0       /* 2 elements */
#define R_RXF0_OFF 0x0260       /* 2 elements */
#define R_XIDF_OFF 0x02f0       /* 2 elements */
#define R_SIDF_OFF 0x0300       /* 3 elements */

/* 500 kbit/s at the 80 MHz cclk: NBRP 0, NTSEG1 138, NTSEG2 19 (160 tq) */
#define NBTP_500K   (138 << 8 | 19)
/* a classic 4-byte standard frame at 500 kbit/s: 174 us (ti-mcan-test) */
#define FRAME_4B_NS 174000
/* the transmit pause: two bit times */
#define PAUSE_NS    4000

#define STD(id)     ((uint32_t)(id) << 18)
#define XTD         (1u << 30)
#define RTR         (1u << 29)
#define EFC         (1u << 23)
#define MM(n)       ((uint32_t)(n) << 24)
#define DLC(n)      ((uint32_t)(n) << 16)

/* standard filter element: SFT, SFEC, SFID1, SFID2 */
#define SF(sft, sfec, id1, id2) \
    ((uint32_t)(sft) << 30 | (uint32_t)(sfec) << 27 | \
     (uint32_t)(id1) << 16 | (uint32_t)(id2))
/* extended filter element words: EFEC, EFID1; EFT, EFID2 */
#define XF0(efec, id1)  ((uint32_t)(efec) << 29 | (uint32_t)(id1))
#define XF1(eft, id2)   ((uint32_t)(eft) << 30 | (uint32_t)(id2))

#define FILL(v)     ((v) & 0x7f)
#define FIDX(r1)    (((r1) >> 24) & 0xff)       /* ANMF and FIDX */

static QTestState *start(const char *extra)
{
    return qtest_initf("-object can-bus,id=canbus "
                       "-machine j784s4-evm,mcan-main0-bus=canbus,"
                       "mcan-main1-bus=canbus,mcan-main2-bus=canbus %s",
                       extra);
}

static uint32_t rd(QTestState *q, int n, uint32_t off)
{
    return qtest_readl(q, CORE(n) + off);
}

static void wr(QTestState *q, int n, uint32_t off, uint32_t v)
{
    qtest_writel(q, CORE(n) + off, v);
}

static uint32_t ram(QTestState *q, int n, uint32_t off)
{
    return qtest_readl(q, MRAM(n) + off);
}

static void ramw(QTestState *q, int n, uint32_t off, uint32_t v)
{
    qtest_writel(q, MRAM(n) + off, v);
}

/* configuration mode with the usual layout; stays in INIT | CCE */
static void config(QTestState *q, int n, uint32_t cccr)
{
    wr(q, n, CCCR, INIT);
    wr(q, n, CCCR, INIT | CCE);
    wr(q, n, CCCR, INIT | CCE | cccr);
    wr(q, n, NBTP, NBTP_500K);
    wr(q, n, SIDFC, SIDF_OFF);
    wr(q, n, XIDFC, XIDF_OFF);
    wr(q, n, RXF0C, RXF0_OFF | 64 << 16);
    wr(q, n, RXF1C, RXF1_OFF | 64 << 16);
    wr(q, n, RXBC, RXB_OFF);
    wr(q, n, RXESC, 0x777);
    wr(q, n, TXEFC, TXE_OFF | 32 << 16);
    wr(q, n, TXBC, TXB_OFF | 32 << 24);
    wr(q, n, TXESC, 7);
}

/* configuration mode with the reverse layout; stays in INIT | CCE */
static void config_reverse(QTestState *q, int n)
{
    wr(q, n, CCCR, INIT);
    wr(q, n, CCCR, INIT | CCE);
    wr(q, n, NBTP, NBTP_500K);
    wr(q, n, TXBC, R_TXB_OFF | 4 << 24);
    wr(q, n, TXESC, 7);
    wr(q, n, TXEFC, R_TXE_OFF | 4 << 16);
    wr(q, n, RXBC, R_RXB_OFF);
    wr(q, n, RXF1C, R_RXF1_OFF | 2 << 16);
    wr(q, n, RXF0C, R_RXF0_OFF | 2 << 16);
    wr(q, n, RXESC, 0x777);
    wr(q, n, XIDFC, R_XIDF_OFF | 2 << 16);
    wr(q, n, SIDFC, R_SIDF_OFF | 3 << 16);
}

static void run(QTestState *q, int n, uint32_t cccr)
{
    wr(q, n, CCCR, cccr & ~(INIT | CCE));
}

/* one frame into the TX FIFO whose buffers start at txb */
static void tx_at(QTestState *q, int n, uint32_t txb, uint32_t t0,
                  uint32_t t1, uint32_t d0)
{
    unsigned put = (rd(q, n, TXFQS) >> 16) & 0x1f;
    uint32_t a = txb + put * ELEM;

    ramw(q, n, a, t0);
    ramw(q, n, a + 4, t1);
    ramw(q, n, a + 8, d0);
    wr(q, n, TXBAR, 1u << put);
}

static void tx(QTestState *q, int n, uint32_t t0, uint32_t t1, uint32_t d0)
{
    tx_at(q, n, TXB_OFF, t0, t1, d0);
}

/* the standard ID of element i of node n's Rx FIFO 0 (usual layout) */
static unsigned rxf0_id(QTestState *q, int n, unsigned i)
{
    return (ram(q, n, RXF0_OFF + i * ELEM) >> 18) & 0x7ff;
}

static void test_rxbuf_63(void)
{
    QTestState *q = start("-global m_can.timing=instant");
    static const struct {
        unsigned id, buf;
    } std[] = {
        { 0x100, 63 }, { 0x101, 32 }, { 0x102, 31 }, { 0x103, 0 },
    };
    uint64_t ndat = 0;

    config(q, 0, 0);
    config(q, 1, 0);
    wr(q, 1, SIDFC, SIDF_OFF | (uint32_t)ARRAY_SIZE(std) << 16);
    wr(q, 1, XIDFC, XIDF_OFF | 1 << 16);
    wr(q, 1, GFC, 0x3f);                            /* reject non-matching */
    for (unsigned i = 0; i < ARRAY_SIZE(std); i++) {
        ramw(q, 1, SIDF_OFF + i * 4, SF(0, 7, std[i].id, std[i].buf));
    }
    ramw(q, 1, XIDF_OFF, XF0(7, 0x1abcdef));
    ramw(q, 1, XIDF_OFF + 4, XF1(0, 62));
    /* the word after Rx buffer 63: the Tx event FIFO's first */
    g_assert_cmphex(RXB_OFF + 64 * ELEM, ==, TXE_OFF);
    ramw(q, 1, TXE_OFF, 0x5a5a5a5a);
    run(q, 0, 0);
    run(q, 1, 0);

    for (unsigned i = 0; i < ARRAY_SIZE(std); i++) {
        uint32_t e = RXB_OFF + std[i].buf * ELEM;

        tx(q, 0, STD(std[i].id), DLC(1), 0x11 + i);
        ndat |= 1ULL << std[i].buf;
        g_assert_cmphex(rd(q, 1, NDAT1), ==, (uint32_t)ndat);
        g_assert_cmphex(rd(q, 1, NDAT2), ==, (uint32_t)(ndat >> 32));
        g_assert_cmphex(ram(q, 1, e), ==, STD(std[i].id));
        g_assert_cmpuint(FIDX(ram(q, 1, e + 4)), ==, i);
        g_assert_cmphex(ram(q, 1, e + 8), ==, 0x11 + i);
    }
    g_assert_cmphex(rd(q, 1, IR) & IR_DRX, ==, IR_DRX);
    /* an extended frame into Rx buffer 62 */
    tx(q, 0, XTD | 0x1abcdef, DLC(1), 0x55);
    ndat |= 1ULL << 62;
    g_assert_cmphex(rd(q, 1, NDAT1), ==, (uint32_t)ndat);
    g_assert_cmphex(rd(q, 1, NDAT2), ==, (uint32_t)(ndat >> 32));
    g_assert_cmphex(ram(q, 1, RXB_OFF + 62 * ELEM), ==, XTD | 0x1abcdef);
    g_assert_cmpuint(FIDX(ram(q, 1, RXB_OFF + 62 * ELEM + 4)), ==, 0);
    g_assert_cmphex(ram(q, 1, RXB_OFF + 62 * ELEM + 8), ==, 0x55);
    /* nothing past the last buffer, nothing in the FIFOs, no RAM failure */
    g_assert_cmphex(ram(q, 1, TXE_OFF), ==, 0x5a5a5a5a);
    g_assert_cmpuint(FILL(rd(q, 1, RXF0S)), ==, 0);
    g_assert_cmpuint(FILL(rd(q, 1, RXF1S)), ==, 0);
    g_assert_cmphex(rd(q, 1, IR) & IR_MRAF, ==, 0);
    /* buffer 63 is free again once its New Data bit is cleared */
    wr(q, 1, NDAT2, 1u << 31);
    g_assert_cmphex(rd(q, 1, NDAT2), ==, (uint32_t)(ndat >> 32) & ~(1u << 31));
    tx(q, 0, STD(0x100), DLC(1), 0x66);
    g_assert_cmphex(rd(q, 1, NDAT2), ==, (uint32_t)(ndat >> 32));
    g_assert_cmphex(ram(q, 1, RXB_OFF + 63 * ELEM + 8), ==, 0x66);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    qtest_quit(q);
}

static void test_dual_same_id(void)
{
    QTestState *q = start("-global m_can.timing=instant");

    config(q, 0, 0);
    config(q, 1, 0);
    wr(q, 1, SIDFC, SIDF_OFF | 1 << 16);
    wr(q, 1, XIDFC, XIDF_OFF | 1 << 16);
    wr(q, 1, GFC, 0x3f);                            /* reject non-matching */
    ramw(q, 1, SIDF_OFF, SF(1, 1, 0x155, 0x155));   /* dual, to FIFO 0 */
    ramw(q, 1, XIDF_OFF, XF0(2, 0x1234567));        /* to FIFO 1 */
    ramw(q, 1, XIDF_OFF + 4, XF1(1, 0x1234567));    /* dual */
    run(q, 0, 0);
    run(q, 1, 0);

    tx(q, 0, STD(0x154), DLC(1), 0x01);
    tx(q, 0, STD(0x156), DLC(1), 0x02);
    tx(q, 0, STD(0x555), DLC(1), 0x03);
    g_assert_cmpuint(FILL(rd(q, 1, RXF0S)), ==, 0);
    tx(q, 0, STD(0x155), DLC(1), 0x04);
    g_assert_cmpuint(FILL(rd(q, 1, RXF0S)), ==, 1);
    g_assert_cmphex(ram(q, 1, RXF0_OFF), ==, STD(0x155));
    g_assert_cmpuint(FIDX(ram(q, 1, RXF0_OFF + 4)), ==, 0);
    g_assert_cmphex(ram(q, 1, RXF0_OFF + 8), ==, 0x04);
    g_assert_cmpuint(FILL(rd(q, 1, RXF1S)), ==, 0);

    tx(q, 0, XTD | 0x1234566, DLC(1), 0x05);
    tx(q, 0, XTD | 0x1234568, DLC(1), 0x06);
    tx(q, 0, XTD | 0x155, DLC(1), 0x07);
    g_assert_cmpuint(FILL(rd(q, 1, RXF1S)), ==, 0);
    tx(q, 0, XTD | 0x1234567, DLC(1), 0x08);
    g_assert_cmpuint(FILL(rd(q, 1, RXF1S)), ==, 1);
    g_assert_cmphex(ram(q, 1, RXF1_OFF), ==, XTD | 0x1234567);
    g_assert_cmpuint(FIDX(ram(q, 1, RXF1_OFF + 4)), ==, 0);
    g_assert_cmphex(ram(q, 1, RXF1_OFF + 8), ==, 0x08);
    g_assert_cmpuint(FILL(rd(q, 1, RXF0S)), ==, 1);
    /* all eight left the sender */
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 0xff);
    qtest_quit(q);
}

/* nodes 0-2 running on the bus, bit-rate timing; node 0 with cccr */
static QTestState *three_nodes(uint32_t cccr)
{
    QTestState *q = start("");

    config(q, 0, cccr);
    config(q, 1, 0);
    config(q, 2, 0);
    run(q, 0, cccr);
    run(q, 1, 0);
    run(q, 2, 0);
    return q;
}

static void test_txp_other_node(void)
{
    QTestState *q = three_nodes(TXP);

    /* node 0 pauses after each frame: node 1's frame gets in between */
    tx(q, 0, STD(0x100), DLC(4), 0);
    tx(q, 0, STD(0x101), DLC(4), 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    qtest_clock_step(q, FRAME_4B_NS);               /* the first has ended */
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 2);
    tx(q, 1, STD(0x7ff), DLC(4), 0);
    g_assert_cmphex(rd(q, 1, TXBTO), ==, 1);        /* sent in the pause */
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 2);
    g_assert_cmpuint(FILL(rd(q, 0, RXF0S)), ==, 1);
    g_assert_cmpuint(rxf0_id(q, 0, 0), ==, 0x7ff);
    qtest_clock_step(q, PAUSE_NS);                  /* 7FFh on the bus */
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    qtest_clock_step(q, FRAME_4B_NS - PAUSE_NS);    /* 7FFh has ended */
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 3);
    g_assert_cmpuint(FILL(rd(q, 2, RXF0S)), ==, 3);
    g_assert_cmpuint(rxf0_id(q, 2, 0), ==, 0x100);
    g_assert_cmpuint(rxf0_id(q, 2, 1), ==, 0x7ff);
    g_assert_cmpuint(rxf0_id(q, 2, 2), ==, 0x101);
    qtest_quit(q);

    /* no pause: node 0's second frame follows its first at once */
    q = three_nodes(0);
    tx(q, 0, STD(0x100), DLC(4), 0);
    tx(q, 0, STD(0x101), DLC(4), 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    qtest_clock_step(q, FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 3);
    tx(q, 1, STD(0x7ff), DLC(4), 0);
    g_assert_cmphex(rd(q, 1, TXBTO), ==, 0);        /* 101h on the bus */
    g_assert_cmphex(rd(q, 1, TXBRP), ==, 1);
    qtest_clock_step(q, FRAME_4B_NS);
    g_assert_cmphex(rd(q, 1, TXBTO), ==, 1);
    g_assert_cmpuint(FILL(rd(q, 2, RXF0S)), ==, 3);
    g_assert_cmpuint(rxf0_id(q, 2, 0), ==, 0x100);
    g_assert_cmpuint(rxf0_id(q, 2, 1), ==, 0x101);
    g_assert_cmpuint(rxf0_id(q, 2, 2), ==, 0x7ff);
    qtest_quit(q);
}

static void test_arbitration(void)
{
    QTestState *q = three_nodes(0);

    /* node 2's frame holds the bus; nodes 0 and 1 request meanwhile */
    tx(q, 2, STD(0x050), DLC(4), 0);
    g_assert_cmphex(rd(q, 2, TXBTO), ==, 1);
    tx(q, 0, STD(0x300), DLC(4), 0);               /* requested first */
    tx(q, 1, STD(0x200), DLC(4), 0);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);        /* the bus is busy */
    g_assert_cmphex(rd(q, 1, TXBRP), ==, 1);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 0);
    g_assert_cmphex(rd(q, 1, TXBTO), ==, 0);
    qtest_clock_step(q, FRAME_4B_NS);               /* 050h ended: 200h wins */
    g_assert_cmphex(rd(q, 1, TXBTO), ==, 1);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 0);
    qtest_clock_step(q, FRAME_4B_NS + 1);           /* 200h ended: 300h */
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmpuint(FILL(rd(q, 2, RXF0S)), ==, 2);
    g_assert_cmpuint(rxf0_id(q, 2, 0), ==, 0x200);
    g_assert_cmpuint(rxf0_id(q, 2, 1), ==, 0x300);
    qtest_quit(q);

    /* same base ID: standard (IDE dominant) before extended */
    q = three_nodes(0);
    tx(q, 2, STD(0x050), DLC(4), 0);
    tx(q, 1, XTD | STD(0x200) | 0x15, DLC(4), 0);   /* requested first */
    tx(q, 0, STD(0x200), DLC(4), 0);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
    g_assert_cmphex(rd(q, 1, TXBRP), ==, 1);
    qtest_clock_step(q, FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmphex(rd(q, 1, TXBRP), ==, 1);
    qtest_clock_step(q, FRAME_4B_NS + 1);
    g_assert_cmphex(rd(q, 1, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 1, TXBTO), ==, 1);
    g_assert_cmpuint(FILL(rd(q, 2, RXF0S)), ==, 2);
    g_assert_cmphex(ram(q, 2, RXF0_OFF), ==, STD(0x200));
    g_assert_cmphex(ram(q, 2, RXF0_OFF + ELEM), ==, XTD | STD(0x200) | 0x15);
    qtest_quit(q);

    /* same ID: a data frame (RTR dominant) before a remote frame */
    q = three_nodes(0);
    tx(q, 2, STD(0x050), DLC(4), 0);
    tx(q, 1, STD(0x200) | RTR, DLC(4), 0);         /* requested first */
    tx(q, 0, STD(0x200), DLC(4), 0);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
    g_assert_cmphex(rd(q, 1, TXBRP), ==, 1);
    qtest_clock_step(q, FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmphex(rd(q, 1, TXBRP), ==, 1);
    g_assert_cmphex(rd(q, 1, TXBTO), ==, 0);
    qtest_clock_step(q, FRAME_4B_NS + 1);
    g_assert_cmphex(rd(q, 1, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 1, TXBTO), ==, 1);
    g_assert_cmpuint(FILL(rd(q, 2, RXF0S)), ==, 2);
    g_assert_cmphex(ram(q, 2, RXF0_OFF), ==, STD(0x200));
    g_assert_cmphex(ram(q, 2, RXF0_OFF + ELEM), ==, STD(0x200) | RTR);
    qtest_quit(q);

    /* a standard remote frame still before an extended one (IDE) */
    q = three_nodes(0);
    tx(q, 2, STD(0x050), DLC(4), 0);
    tx(q, 1, XTD | STD(0x200), DLC(4), 0);          /* requested first */
    tx(q, 0, STD(0x200) | RTR, DLC(4), 0);
    qtest_clock_step(q, FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmphex(rd(q, 1, TXBRP), ==, 1);
    qtest_clock_step(q, FRAME_4B_NS + 1);
    g_assert_cmphex(rd(q, 1, TXBTO), ==, 1);
    g_assert_cmpuint(FILL(rd(q, 2, RXF0S)), ==, 2);
    g_assert_cmphex(ram(q, 2, RXF0_OFF), ==, STD(0x200) | RTR);
    g_assert_cmphex(ram(q, 2, RXF0_OFF + ELEM), ==, XTD | STD(0x200));
    qtest_quit(q);
}

#define ECR     0x40
#define PSR     0x44
#define PSR_EP  (1u << 5)
#define TEC(q, n)   (rd(q, n, ECR) & 0xff)

static void test_same_id_senders(void)
{
    QTestState *q = three_nodes(0);

    /* the same frame from two senders goes out once */
    tx(q, 2, STD(0x050), DLC(4), 0);
    tx(q, 0, STD(0x200), DLC(4), 0x11);
    tx(q, 1, STD(0x200), DLC(4), 0x11);
    qtest_clock_step(q, FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmphex(rd(q, 1, TXBTO), ==, 1);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 1, TXBRP), ==, 0);
    g_assert_cmpuint(TEC(q, 0), ==, 0);
    g_assert_cmpuint(TEC(q, 1), ==, 0);
    qtest_clock_step(q, FRAME_4B_NS);
    g_assert_cmpuint(FILL(rd(q, 2, RXF0S)), ==, 1);
    g_assert_cmpuint(rxf0_id(q, 2, 0), ==, 0x200);
    g_assert_cmphex(ram(q, 2, RXF0_OFF + 8), ==, 0x11);
    g_assert_cmpuint(FILL(rd(q, 0, RXF0S)), ==, 1);     /* 050h only */
    g_assert_cmpuint(FILL(rd(q, 1, RXF0S)), ==, 1);
    qtest_quit(q);

    /* different data: bit errors until node 1 is error passive */
    q = three_nodes(0);
    tx(q, 2, STD(0x050), DLC(4), 0);
    tx(q, 0, STD(0x200), DLC(4), 0x11);
    tx(q, 1, STD(0x200), DLC(4), 0x12);
    qtest_clock_step(q, FRAME_4B_NS);
    g_assert_cmpuint(rd(q, 0, PSR) & 7, ==, 4);
    g_assert_cmpuint(rd(q, 1, PSR) & 7, ==, 4);
    for (int i = 1; i <= 16; i++) {
        g_assert_cmpuint(TEC(q, 0), ==, 8 * i);
        g_assert_cmpuint(TEC(q, 1), ==, 8 * i);
        g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
        g_assert_cmphex(rd(q, 1, TXBRP), ==, 1);
        g_assert_cmpuint(FILL(rd(q, 2, RXF0S)), ==, 0);
        if (i < 16) {
            qtest_clock_step(q, FRAME_4B_NS);
        }
    }
    g_assert_cmphex(rd(q, 0, PSR) & PSR_EP, ==, PSR_EP);
    g_assert_cmphex(rd(q, 1, PSR) & PSR_EP, ==, PSR_EP);
    qtest_clock_step(q, FRAME_4B_NS);           /* node 1's flag is passive */
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmpuint(TEC(q, 0), ==, 127);
    g_assert_cmphex(rd(q, 0, PSR) & PSR_EP, ==, 0);
    g_assert_cmphex(rd(q, 1, TXBRP), ==, 1);
    g_assert_cmpuint(TEC(q, 1), ==, 136);
    qtest_clock_step(q, FRAME_4B_NS);           /* node 0's frame ended */
    g_assert_cmphex(rd(q, 1, TXBTO), ==, 1);
    g_assert_cmpuint(TEC(q, 1), ==, 135);
    g_assert_cmpuint(FILL(rd(q, 2, RXF0S)), ==, 2);
    g_assert_cmphex(ram(q, 2, RXF0_OFF + 8), ==, 0x11);
    g_assert_cmphex(ram(q, 2, RXF0_OFF + ELEM + 8), ==, 0x12);
    g_assert_cmpuint(FILL(rd(q, 1, RXF0S)), ==, 1);     /* 050h only */
    g_assert_cmpuint(FILL(rd(q, 0, RXF0S)), ==, 2);
    qtest_quit(q);
}

#define REC(q, n)   ((rd(q, n, ECR) >> 8) & 0x7f)
#define CEL(q, n)   ((rd(q, n, ECR) >> 16) & 0xff)
#define PSR_BO      (1u << 7)
#define ASM         0x4
#define IR_PEA      (1u << 27)
/* 250 kbit/s: NBRP 1, the 500 kbit/s segments */
#define NBTP_250K   (1u << 16 | NBTP_500K)

static void test_rate_mismatch(void)
{
    QTestState *q = start("");

    config(q, 0, 0);
    config(q, 1, 0);
    config(q, 2, 0);
    wr(q, 1, NBTP, NBTP_250K);
    run(q, 0, 0);
    run(q, 1, 0);
    run(q, 2, 0);
    tx(q, 0, STD(0x200), DLC(4), 0x11);
    qtest_clock_step(q, FRAME_4B_NS);
    g_assert_cmpuint(rd(q, 1, PSR) & 7, ==, 1);         /* stuff error */
    g_assert_cmphex(rd(q, 1, IR) & IR_PEA, ==, IR_PEA);
    /* one try or more (an error frame is shorter than the frame) */
    g_assert_cmpuint(REC(q, 1), >=, 1);
    g_assert_cmpuint(rd(q, 0, PSR) & 7, ==, 4);         /* Bit1Error */
    g_assert_cmpuint(TEC(q, 0), ==, 8 * REC(q, 1));     /* per try */
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
    g_assert_cmpuint(FILL(rd(q, 2, RXF0S)), ==, 0);
    g_assert_cmpuint(FILL(rd(q, 1, RXF0S)), ==, 0);
    qtest_clock_step(q, 64 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, PSR) & PSR_BO, ==, PSR_BO);
    g_assert_cmpuint(REC(q, 1), ==, 32);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 0);
    g_assert_cmpuint(FILL(rd(q, 2, RXF0S)), ==, 0);
    g_assert_cmpuint(FILL(rd(q, 1, RXF0S)), ==, 0);
    qtest_quit(q);
}

static void test_rate_search(void)
{
    QTestState *q = start("");
    uint32_t ecr;

    config(q, 0, 0);
    config(q, 1, ASM);
    config(q, 2, 0);
    wr(q, 1, NBTP, NBTP_250K);
    run(q, 0, 0);
    run(q, 1, ASM);
    run(q, 2, 0);
    tx(q, 0, STD(0x200), DLC(4), 0x11);
    qtest_clock_step(q, 2 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmpuint(TEC(q, 0), ==, 0);
    g_assert_cmpuint(FILL(rd(q, 2, RXF0S)), ==, 1);
    g_assert_cmpuint(FILL(rd(q, 1, RXF0S)), ==, 0);
    g_assert_cmpuint(rd(q, 1, PSR) & 7, ==, 1);
    /* one read: a read of ECR clears CEL */
    ecr = rd(q, 1, ECR);
    g_assert_cmpuint((ecr >> 8) & 0x7f, ==, 0);         /* REC frozen */
    g_assert_cmpuint((ecr >> 16) & 0xff, ==, 1);        /* CEL counts */

    /* the next bit rate tried: valid, so the frame is stored */
    wr(q, 1, CCCR, INIT);
    wr(q, 1, CCCR, INIT | CCE);
    wr(q, 1, CCCR, INIT | CCE | ASM);
    wr(q, 1, NBTP, NBTP_500K);
    run(q, 1, ASM);
    tx(q, 0, STD(0x201), DLC(4), 0x22);
    qtest_clock_step(q, 2 * FRAME_4B_NS);
    g_assert_cmpuint(FILL(rd(q, 1, RXF0S)), ==, 1);
    g_assert_cmpuint(rxf0_id(q, 1, 0), ==, 0x201);
    g_assert_cmpuint(rd(q, 1, PSR) & 7, ==, 0);
    g_assert_cmpuint(FILL(rd(q, 2, RXF0S)), ==, 2);
    qtest_quit(q);
}

#define DBTP        0x0c
#define FDOE        0x100
#define BRSE        0x200
#define T1_FDF      (1u << 21)
#define T1_BRS      (1u << 20)
#define IR_PED      (1u << 28)
#define DLEC(psr)   (((psr) >> 8) & 7)
/* the reset DBTP (5 Mbit/s at 80 MHz) with DBRP 1: 2.5 Mbit/s */
#define DBTP_HALF   (1u << 16 | 0xa33)

static void test_data_rate_mismatch(void)
{
    QTestState *q = start("");
    uint32_t psr;

    for (int n = 0; n < 3; n++) {
        config(q, n, FDOE | BRSE);
    }
    wr(q, 1, DBTP, DBTP_HALF);
    for (int n = 0; n < 3; n++) {
        run(q, n, FDOE | BRSE);
    }
    tx(q, 0, STD(0x200), T1_FDF | T1_BRS | DLC(4), 0x11);
    qtest_clock_step(q, FRAME_4B_NS);
    psr = rd(q, 1, PSR);                /* one read: it sets LEC, DLEC 7 */
    g_assert_cmpuint(DLEC(psr), ==, 1);                 /* stuff error */
    g_assert_cmpuint(psr & 7, ==, 7);                   /* LEC unchanged */
    g_assert_cmphex(rd(q, 1, IR) & (IR_PED | IR_PEA), ==, IR_PED);
    g_assert_cmpuint(REC(q, 1), >=, 1);
    psr = rd(q, 0, PSR);
    g_assert_cmpuint(DLEC(psr), ==, 4);                 /* Bit1Error */
    g_assert_cmpuint(psr & 7, ==, 7);
    g_assert_cmphex(rd(q, 0, IR) & (IR_PED | IR_PEA), ==, IR_PED);
    g_assert_cmpuint(TEC(q, 0), ==, 8 * REC(q, 1));     /* per try */
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
    g_assert_cmpuint(FILL(rd(q, 2, RXF0S)), ==, 0);
    g_assert_cmpuint(FILL(rd(q, 1, RXF0S)), ==, 0);
    qtest_clock_step(q, 64 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, PSR) & PSR_BO, ==, PSR_BO);
    g_assert_cmpuint(REC(q, 1), ==, 32);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 0);
    g_assert_cmpuint(FILL(rd(q, 2, RXF0S)), ==, 0);
    qtest_quit(q);
}

static void test_data_rate_search(void)
{
    QTestState *q = start("");
    uint32_t psr, ecr;

    config(q, 0, FDOE | BRSE);
    config(q, 1, FDOE | BRSE | ASM);
    config(q, 2, FDOE | BRSE);
    wr(q, 1, DBTP, DBTP_HALF);
    run(q, 0, FDOE | BRSE);
    run(q, 1, FDOE | BRSE | ASM);
    run(q, 2, FDOE | BRSE);
    tx(q, 0, STD(0x200), T1_FDF | T1_BRS | DLC(4), 0x11);
    qtest_clock_step(q, 2 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmpuint(TEC(q, 0), ==, 0);
    g_assert_cmpuint(FILL(rd(q, 2, RXF0S)), ==, 1);
    g_assert_cmpuint(FILL(rd(q, 1, RXF0S)), ==, 0);
    psr = rd(q, 1, PSR);
    g_assert_cmpuint(DLEC(psr), ==, 1);
    g_assert_cmphex(rd(q, 1, IR) & IR_PED, ==, IR_PED);
    ecr = rd(q, 1, ECR);                /* one read: it clears CEL */
    g_assert_cmpuint((ecr >> 8) & 0x7f, ==, 0);         /* REC frozen */
    g_assert_cmpuint((ecr >> 16) & 0xff, ==, 1);        /* CEL counts */

    /* the next data bit rate tried: valid, stored, DLEC 0 */
    wr(q, 1, CCCR, INIT);
    wr(q, 1, CCCR, INIT | CCE);
    wr(q, 1, CCCR, INIT | CCE | FDOE | BRSE | ASM);
    wr(q, 1, DBTP, 0xa33);
    run(q, 1, FDOE | BRSE | ASM);
    tx(q, 0, STD(0x201), T1_FDF | T1_BRS | DLC(4), 0x22);
    qtest_clock_step(q, 2 * FRAME_4B_NS);
    g_assert_cmpuint(FILL(rd(q, 1, RXF0S)), ==, 1);
    g_assert_cmpuint(rxf0_id(q, 1, 0), ==, 0x201);
    g_assert_cmpuint(DLEC(rd(q, 1, PSR)), ==, 0);
    g_assert_cmpuint(FILL(rd(q, 2, RXF0S)), ==, 2);
    qtest_quit(q);
}

/* nodes 0-3 running on the bus, bit-rate timing */
static QTestState *four_nodes(void)
{
    QTestState *q = start("-machine mcan-main3-bus=canbus");

    for (int n = 0; n < 4; n++) {
        config(q, n, 0);
    }
    for (int n = 0; n < 4; n++) {
        run(q, n, 0);
    }
    return q;
}

static void test_three_same_id_senders(void)
{
    QTestState *q = four_nodes();

    /* the same frame from three senders goes out once */
    tx(q, 3, STD(0x050), DLC(4), 0);
    for (int n = 0; n < 3; n++) {
        tx(q, n, STD(0x200), DLC(4), 0x11);
    }
    qtest_clock_step(q, FRAME_4B_NS);
    for (int n = 0; n < 3; n++) {
        g_assert_cmphex(rd(q, n, TXBTO), ==, 1);
        g_assert_cmphex(rd(q, n, TXBRP), ==, 0);
        g_assert_cmpuint(TEC(q, n), ==, 0);
    }
    qtest_clock_step(q, FRAME_4B_NS);
    g_assert_cmpuint(FILL(rd(q, 3, RXF0S)), ==, 1);
    g_assert_cmpuint(rxf0_id(q, 3, 0), ==, 0x200);
    g_assert_cmphex(ram(q, 3, RXF0_OFF + 8), ==, 0x11);
    for (int n = 0; n < 3; n++) {
        g_assert_cmpuint(FILL(rd(q, n, RXF0S)), ==, 1);     /* 050h only */
    }
    qtest_quit(q);

    /* 11h, 11h, 12h: bit errors until node 2 is error passive */
    q = four_nodes();
    tx(q, 3, STD(0x050), DLC(4), 0);
    tx(q, 0, STD(0x200), DLC(4), 0x11);
    tx(q, 1, STD(0x200), DLC(4), 0x11);
    tx(q, 2, STD(0x200), DLC(4), 0x12);
    qtest_clock_step(q, FRAME_4B_NS);
    for (int i = 1; i <= 16; i++) {
        for (int n = 0; n < 3; n++) {
            g_assert_cmpuint(rd(q, n, PSR) & 7, ==, 4);
            g_assert_cmpuint(TEC(q, n), ==, 8 * i);
            g_assert_cmphex(rd(q, n, TXBRP), ==, 1);
        }
        g_assert_cmpuint(FILL(rd(q, 3, RXF0S)), ==, 0);
        if (i < 16) {
            qtest_clock_step(q, FRAME_4B_NS);
        }
    }
    for (int n = 0; n < 3; n++) {
        g_assert_cmphex(rd(q, n, PSR) & PSR_EP, ==, PSR_EP);
    }
    qtest_clock_step(q, FRAME_4B_NS);           /* node 2's flag is passive */
    for (int n = 0; n < 2; n++) {
        g_assert_cmphex(rd(q, n, TXBTO), ==, 1);
        g_assert_cmpuint(TEC(q, n), ==, 127);
        g_assert_cmphex(rd(q, n, PSR) & PSR_EP, ==, 0);
    }
    g_assert_cmphex(rd(q, 2, TXBRP), ==, 1);
    g_assert_cmpuint(TEC(q, 2), ==, 136);
    qtest_clock_step(q, FRAME_4B_NS);           /* the 11h frame ended */
    g_assert_cmphex(rd(q, 2, TXBTO), ==, 1);
    g_assert_cmpuint(TEC(q, 2), ==, 135);
    g_assert_cmpuint(FILL(rd(q, 3, RXF0S)), ==, 2);
    g_assert_cmphex(ram(q, 3, RXF0_OFF + 8), ==, 0x11);
    g_assert_cmphex(ram(q, 3, RXF0_OFF + ELEM + 8), ==, 0x12);
    g_assert_cmpuint(FILL(rd(q, 2, RXF0S)), ==, 1);     /* 050h only */
    g_assert_cmpuint(FILL(rd(q, 0, RXF0S)), ==, 2);     /* 050h, 12h */
    g_assert_cmpuint(FILL(rd(q, 1, RXF0S)), ==, 2);
    qtest_quit(q);
}

static void test_ram_order(void)
{
    QTestState *q = start("-global m_can.timing=instant");
    static const uint32_t sidf[3] = {
        SF(1, 1, 0x100, 0x100),                     /* to FIFO 0 */
        SF(1, 2, 0x101, 0x101),                     /* to FIFO 1 */
        SF(0, 7, 0x102, 1),                         /* to Rx buffer 1 */
    };
    uint32_t efs;

    config_reverse(q, 0);
    config_reverse(q, 1);
    wr(q, 1, GFC, 0x3f);                            /* reject non-matching */
    for (unsigned i = 0; i < ARRAY_SIZE(sidf); i++) {
        ramw(q, 1, R_SIDF_OFF + i * 4, sidf[i]);
    }
    ramw(q, 1, R_XIDF_OFF, XF0(1, 0x1abcdef));      /* to FIFO 0 */
    ramw(q, 1, R_XIDF_OFF + 4, XF1(1, 0x1abcdef));
    ramw(q, 1, R_XIDF_OFF + 8, 0);                  /* disabled */
    ramw(q, 1, R_XIDF_OFF + 12, 0);
    run(q, 0, 0);
    run(q, 1, 0);

    tx_at(q, 0, R_TXB_OFF, STD(0x100), EFC | MM(1) | DLC(1), 0x11);
    tx_at(q, 0, R_TXB_OFF, STD(0x101), EFC | MM(2) | DLC(1), 0x22);
    tx_at(q, 0, R_TXB_OFF, STD(0x102), EFC | MM(3) | DLC(1), 0x33);
    tx_at(q, 0, R_TXB_OFF, XTD | 0x1abcdef, EFC | MM(4) | DLC(1), 0x44);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 0xf);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);

    /* the receiver: Rx FIFO 0 (two frames), Rx FIFO 1, Rx buffer 1 */
    g_assert_cmpuint(FILL(rd(q, 1, RXF0S)), ==, 2);
    g_assert_cmphex(ram(q, 1, R_RXF0_OFF), ==, STD(0x100));
    g_assert_cmpuint(FIDX(ram(q, 1, R_RXF0_OFF + 4)), ==, 0);
    g_assert_cmphex(ram(q, 1, R_RXF0_OFF + 8), ==, 0x11);
    g_assert_cmphex(ram(q, 1, R_RXF0_OFF + ELEM), ==, XTD | 0x1abcdef);
    g_assert_cmpuint(FIDX(ram(q, 1, R_RXF0_OFF + ELEM + 4)), ==, 0);
    g_assert_cmphex(ram(q, 1, R_RXF0_OFF + ELEM + 8), ==, 0x44);
    g_assert_cmpuint(FILL(rd(q, 1, RXF1S)), ==, 1);
    g_assert_cmphex(ram(q, 1, R_RXF1_OFF), ==, STD(0x101));
    g_assert_cmpuint(FIDX(ram(q, 1, R_RXF1_OFF + 4)), ==, 1);
    g_assert_cmphex(ram(q, 1, R_RXF1_OFF + 8), ==, 0x22);
    g_assert_cmphex(rd(q, 1, NDAT1), ==, 1 << 1);
    g_assert_cmphex(ram(q, 1, R_RXB_OFF + ELEM), ==, STD(0x102));
    g_assert_cmpuint(FIDX(ram(q, 1, R_RXB_OFF + ELEM + 4)), ==, 2);
    g_assert_cmphex(ram(q, 1, R_RXB_OFF + ELEM + 8), ==, 0x33);
    /* its filter lists are as written */
    for (unsigned i = 0; i < ARRAY_SIZE(sidf); i++) {
        g_assert_cmphex(ram(q, 1, R_SIDF_OFF + i * 4), ==, sidf[i]);
    }
    g_assert_cmphex(ram(q, 1, R_XIDF_OFF), ==, XF0(1, 0x1abcdef));
    g_assert_cmphex(ram(q, 1, R_XIDF_OFF + 4), ==, XF1(1, 0x1abcdef));

    /* the sender: four Tx events, in order, at TXEFC.EFSA */
    efs = rd(q, 0, TXEFS);
    g_assert_cmpuint(efs & 0x3f, ==, 4);
    g_assert_cmpuint((efs >> 8) & 0x1f, ==, 0);     /* get index */
    g_assert_cmphex(ram(q, 0, R_TXE_OFF), ==, STD(0x100));
    g_assert_cmphex(ram(q, 0, R_TXE_OFF + 8), ==, STD(0x101));
    g_assert_cmphex(ram(q, 0, R_TXE_OFF + 16), ==, STD(0x102));
    g_assert_cmphex(ram(q, 0, R_TXE_OFF + 24), ==, XTD | 0x1abcdef);
    for (unsigned i = 0; i < 4; i++) {
        g_assert_cmpuint(ram(q, 0, R_TXE_OFF + i * 8 + 4) >> 24, ==, i + 1);
    }
    /* its Tx buffers still hold what was written */
    g_assert_cmphex(ram(q, 0, R_TXB_OFF + 3 * ELEM), ==, XTD | 0x1abcdef);
    g_assert_cmphex(ram(q, 0, R_TXB_OFF + 3 * ELEM + 8), ==, 0x44);

    g_assert_cmphex(rd(q, 0, IR) & IR_MRAF, ==, 0);
    g_assert_cmphex(rd(q, 1, IR) & IR_MRAF, ==, 0);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mcan-todo/rxbuf-63", test_rxbuf_63);
    qtest_add_func("/j784s4-mcan-todo/dual-same-id", test_dual_same_id);
    qtest_add_func("/j784s4-mcan-todo/txp-other-node", test_txp_other_node);
    qtest_add_func("/j784s4-mcan-todo/arbitration", test_arbitration);
    qtest_add_func("/j784s4-mcan-todo/same-id-senders",
                   test_same_id_senders);
    qtest_add_func("/j784s4-mcan-todo/three-same-id-senders",
                   test_three_same_id_senders);
    qtest_add_func("/j784s4-mcan-todo/rate-mismatch", test_rate_mismatch);
    qtest_add_func("/j784s4-mcan-todo/rate-search", test_rate_search);
    qtest_add_func("/j784s4-mcan-todo/data-rate-mismatch",
                   test_data_rate_mismatch);
    qtest_add_func("/j784s4-mcan-todo/data-rate-search",
                   test_data_rate_search);
    qtest_add_func("/j784s4-mcan-todo/ram-order", test_ram_order);
    return g_test_run();
}
