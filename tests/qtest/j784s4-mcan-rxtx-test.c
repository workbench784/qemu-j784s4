/*
 * QTests of J784S4 MCAN Rx/Tx handling as TI documents it in
 * TRM 12.4.4, TRM
 * SPRUJ52E 12.4.4.3.7-12.4.4.3.10, expectations as TI states them:
 *
 * - /fifo1 (W4; 12.4.4.3.7.2: the two Rx FIFOs are set up through
 *   MCAN_RXF0C and MCAN_RXF1C; 12.4.4.3.7.1: a filter element can send its
 *   frames to either FIFO): a standard filter with SFEC 2 stores into Rx
 *   FIFO 1 at RXF1C.F1SA; IR.RF1N on each, IR.RF1W at the watermark
 *   F1WM, RXF1S.F1F and IR.RF1F when full (PI = GI); RXF1A moves the get
 *   index and the fill level; Rx FIFO 0 stays empty.
 * - /overwrite-ack (W6; 12.4.4.3.7.2.2: in overwrite mode software writes
 *   the last element read to FnAI, the get index moves past it and the
 *   full condition is reset): FIFO 0 of 2 in overwrite mode after 3
 *   frames (full, GI 1); acknowledging element 1 gives fill 1, GI 0, F0F
 *   0; acknowledging element 0 empties it.
 * - /element-sizes (W12; 12.4.4.3.10.1: the element size is set apart for
 *   Rx FIFO 0 (RXESC.F0DS), Rx FIFO 1 (F1DS) and the Rx buffers (RBDS)):
 *   F0DS 8 bytes, F1DS 16 bytes, RBDS 64 bytes; three 64-byte FD frames
 *   (R1.DLC 15, 12.4.4.3.10.2) land at strides of 4, 6 and 18 words, each
 *   with the data bytes its element holds.
 * - /tx-element (W15-W18; 12.4.4.3.10.3: a standard ID is written to
 *   T0[28:18]; ESI, FDF and BRS are evaluated only with CCCR.FDOE; a
 *   classic DLC 9-15 means 8 data bytes; 12.4.4.3.10.4: the Tx event
 *   element holds a standard ID in E0[28:18] and the DLC): a classic node
 *   (FDOE 0) sends an element with ESI, FDF, BRS and DLC 12 as a classic
 *   frame with 8 data bytes and no ESI; the receiver stores ID 123h in
 *   R0[28:18], FDF 0, BRS 0, DLC 12; the Tx event element has E0 =
 *   123h << 18, E1 FDF 0, BRS 0, DLC 12, ET 1, MM as written.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* MAIN MCAN0/1 (TRM Table 2-1): wrapper, core +1000h, Message RAM +8000h */
static uint64_t CORE(int n)
{
    return 0x02700000ULL + n * 0x10000 + 0x1000;
}

static uint64_t MRAM(int n)
{
    return 0x02700000ULL + n * 0x10000 + 0x8000;
}

#define CCCR    0x18
#define NBTP    0x1c
#define IR      0x50
#define GFC     0x80
#define SIDFC   0x84
#define XIDFC   0x88
#define NDAT1   0x98
#define RXF0C   0xa0
#define RXF0S   0xa4
#define RXF0A   0xa8
#define RXBC    0xac
#define RXF1C   0xb0
#define RXF1S   0xb4
#define RXF1A   0xb8
#define RXESC   0xbc
#define TXBC    0xc0
#define TXESC   0xc8
#define TXBAR   0xd0
#define TXBTO   0xd8
#define TXEFC   0xf0
#define TXEFS   0xf4

#define INIT    0x1
#define CCE     0x2
#define FDOE    0x100
#define BRSE    0x200

#define IR_RF0N (1u << 0)
#define IR_RF1N (1u << 4)
#define IR_RF1W (1u << 5)
#define IR_RF1F (1u << 6)
#define IR_RF1L (1u << 7)
#define IR_TEFN (1u << 12)
#define FNF     (1u << 24)

#define FILL(v) ((v) & 0x7f)
#define GI(v)   (((v) >> 8) & 0x3f)
#define PI(v)   (((v) >> 16) & 0x3f)

/* Message RAM layout (bytes) */
#define SIDF_OFF 0x0000
#define RXF0_OFF 0x0100
#define RXF1_OFF 0x0200
#define RXB_OFF  0x0400
#define TXEF_OFF 0x0800
#define TXB_OFF  0x3b00
#define TELEM    72                 /* Tx element of 64 data bytes */

/* 500 kbit/s nominal at the 80 MHz clock (as j784s4-mcan-behav-test) */
#define NBTP_500K   (138 << 8 | 19)

#define STD(id)     ((uint32_t)(id) << 18)
#define ESI         (1u << 31)
#define FDF         (1u << 21)
#define BRS         (1u << 20)
#define EFC         (1u << 23)
#define MM(v)       ((uint32_t)(v) << 24)
#define DLC(n)      ((uint32_t)(n) << 16)

/* standard filter element: SFT, SFEC, SFID1, SFID2 */
#define SF(sft, sfec, id1, id2) \
    ((uint32_t)(sft) << 30 | (uint32_t)(sfec) << 27 | \
     (uint32_t)(id1) << 16 | (uint32_t)(id2))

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

static QTestState *bus_start(void)
{
    return qtest_init("-global m_can.timing=instant "
                      "-object can-bus,id=cb -machine j784s4-evm,"
                      "mcan-main0-bus=cb,mcan-main1-bus=cb");
}

/*
 * Node n into configuration mode with the common setup: no filters, Rx
 * FIFO 0 of 8 elements of 64 bytes, 32 Tx buffers of 64 bytes, a Tx event
 * FIFO of 4; left with INIT = CCE = 1 for the case's own settings.
 */
static void cfg_enter(QTestState *q, int n, uint32_t mode)
{
    wr(q, n, CCCR, INIT);
    wr(q, n, CCCR, INIT | CCE);
    wr(q, n, CCCR, INIT | CCE | mode);
    wr(q, n, NBTP, NBTP_500K);
    wr(q, n, SIDFC, 0);
    wr(q, n, XIDFC, 0);
    wr(q, n, RXF0C, RXF0_OFF | 8 << 16);
    wr(q, n, RXF1C, 0);
    wr(q, n, RXESC, 0x777);
    wr(q, n, TXBC, TXB_OFF | 32 << 16);
    wr(q, n, TXESC, 7);
    wr(q, n, TXEFC, TXEF_OFF | 4 << 16);
}

static void cfg_leave(QTestState *q, int n, uint32_t mode)
{
    wr(q, n, CCCR, mode);
    g_assert_cmphex(rd(q, n, CCCR) & INIT, ==, 0);
}

/* data byte k of a frame with ID id */
static uint8_t pat(uint32_t id, unsigned k)
{
    return (uint8_t)(id + 7 * k + 1);
}

/* element T0/T1 and 64 data bytes into Tx buffer b of node n, request it */
static void tx(QTestState *q, int n, int b, uint32_t t0, uint32_t t1)
{
    uint32_t a = TXB_OFF + b * TELEM;
    uint32_t id = (t0 >> 18) & 0x7ff;

    qtest_writel(q, MRAM(n) + a, t0);
    qtest_writel(q, MRAM(n) + a + 4, t1);
    for (unsigned w = 0; w < 16; w++) {
        uint32_t v = 0;

        for (unsigned k = 0; k < 4; k++) {
            v |= (uint32_t)pat(id, 4 * w + k) << (8 * k);
        }
        qtest_writel(q, MRAM(n) + a + 8 + 4 * w, v);
    }
    wr(q, n, TXBAR, 1u << b);
    g_assert_cmphex(rd(q, n, TXBTO) & (1u << b), ==, 1u << b);
}

/* the element at off of node n holds a frame of ID id with nbytes data */
static void check_elem(QTestState *q, int n, uint32_t off, uint32_t id,
                       unsigned nbytes)
{
    g_assert_cmphex(ram(q, n, off), ==, STD(id));
    for (unsigned k = 0; k < nbytes; k++) {
        uint32_t w = ram(q, n, off + 8 + (k & ~3u));

        g_assert_cmphex((w >> (8 * (k & 3))) & 0xff, ==, pat(id, k));
    }
}

static void test_fifo1(void)
{
    QTestState *q = bus_start();
    uint32_t st;

    cfg_enter(q, 0, 0);
    cfg_leave(q, 0, 0);
    cfg_enter(q, 1, 0);
    wr(q, 1, GFC, 2u << 4 | 2u << 2);              /* non-matching: reject */
    qtest_writel(q, MRAM(1) + SIDF_OFF, SF(0, 2, 0x100, 0x1ff));
    wr(q, 1, SIDFC, SIDF_OFF | 1 << 16);
    wr(q, 1, RXESC, 0);                             /* 8-byte elements */
    wr(q, 1, RXF1C, 2u << 24 | 3u << 16 | RXF1_OFF); /* watermark 2, size 3 */
    cfg_leave(q, 1, 0);

    tx(q, 0, 0, STD(0x110), DLC(8));
    st = rd(q, 1, RXF1S);
    g_assert_cmpuint(FILL(st), ==, 1);
    g_assert_cmpuint(PI(st), ==, 1);
    g_assert_cmphex(rd(q, 1, IR) & (IR_RF1N | IR_RF1W | IR_RF0N), ==,
                    IR_RF1N);
    check_elem(q, 1, RXF1_OFF, 0x110, 8);
    g_assert_cmpuint(FILL(rd(q, 1, RXF0S)), ==, 0);

    tx(q, 0, 1, STD(0x111), DLC(8));
    g_assert_cmphex(rd(q, 1, IR) & IR_RF1W, ==, IR_RF1W);
    g_assert_cmphex(rd(q, 1, IR) & IR_RF1F, ==, 0);
    check_elem(q, 1, RXF1_OFF + 16, 0x111, 8);

    tx(q, 0, 2, STD(0x112), DLC(8));
    st = rd(q, 1, RXF1S);
    g_assert_cmpuint(FILL(st), ==, 3);
    g_assert_cmpuint(PI(st), ==, GI(st));
    g_assert_cmphex(st & FNF, ==, FNF);
    g_assert_cmphex(rd(q, 1, IR) & IR_RF1F, ==, IR_RF1F);
    g_assert_cmphex(rd(q, 1, IR) & IR_RF1L, ==, 0);

    wr(q, 1, RXF1A, 0);
    st = rd(q, 1, RXF1S);
    g_assert_cmpuint(GI(st), ==, 1);
    g_assert_cmpuint(FILL(st), ==, 2);
    g_assert_cmphex(st & FNF, ==, 0);
    g_assert_cmpuint(FILL(rd(q, 1, RXF0S)), ==, 0);
    qtest_quit(q);
}

static void test_overwrite_ack(void)
{
    QTestState *q = bus_start();
    uint32_t st;

    cfg_enter(q, 0, 0);
    cfg_leave(q, 0, 0);
    cfg_enter(q, 1, 0);
    wr(q, 1, RXF0C, 1u << 31 | 2u << 16 | RXF0_OFF);  /* overwrite, size 2 */
    cfg_leave(q, 1, 0);

    tx(q, 0, 0, STD(0x120), DLC(1));
    tx(q, 0, 1, STD(0x121), DLC(1));
    tx(q, 0, 2, STD(0x122), DLC(1));
    st = rd(q, 1, RXF0S);
    g_assert_cmpuint(FILL(st), ==, 2);
    g_assert_cmpuint(GI(st), ==, 1);
    g_assert_cmphex(st & FNF, ==, FNF);
    /* read from the get index on: element 1 the oldest, element 0 newest */
    g_assert_cmphex(ram(q, 1, RXF0_OFF + TELEM), ==, STD(0x121));
    g_assert_cmphex(ram(q, 1, RXF0_OFF), ==, STD(0x122));

    wr(q, 1, RXF0A, 1);
    st = rd(q, 1, RXF0S);
    g_assert_cmpuint(FILL(st), ==, 1);
    g_assert_cmpuint(GI(st), ==, 0);
    g_assert_cmphex(st & FNF, ==, 0);
    wr(q, 1, RXF0A, 0);
    st = rd(q, 1, RXF0S);
    g_assert_cmpuint(FILL(st), ==, 0);
    g_assert_cmpuint(GI(st), ==, 1);

    /* a new frame goes to the put index (1), the FIFO not full */
    tx(q, 0, 3, STD(0x123), DLC(1));
    st = rd(q, 1, RXF0S);
    g_assert_cmpuint(FILL(st), ==, 1);
    g_assert_cmphex(st & FNF, ==, 0);
    g_assert_cmphex(ram(q, 1, RXF0_OFF + TELEM), ==, STD(0x123));
    qtest_quit(q);
}

static void test_element_sizes(void)
{
    QTestState *q = bus_start();
    uint32_t r1;

    cfg_enter(q, 0, FDOE);
    cfg_leave(q, 0, FDOE);
    cfg_enter(q, 1, FDOE);
    wr(q, 1, GFC, 2u << 4 | 2u << 2);
    qtest_writel(q, MRAM(1) + SIDF_OFF, SF(0, 1, 0x100, 0x1ff));
    qtest_writel(q, MRAM(1) + SIDF_OFF + 4, SF(0, 2, 0x200, 0x2ff));
    qtest_writel(q, MRAM(1) + SIDF_OFF + 8, SF(0, 7, 0x300, 1));
    wr(q, 1, SIDFC, SIDF_OFF | 3 << 16);
    wr(q, 1, RXF0C, RXF0_OFF | 4 << 16);
    wr(q, 1, RXF1C, RXF1_OFF | 4 << 16);
    wr(q, 1, RXBC, RXB_OFF);
    /* RBDS 7 (64 bytes), F1DS 2 (16 bytes), F0DS 0 (8 bytes) */
    wr(q, 1, RXESC, 7u << 8 | 2u << 4 | 0);
    cfg_leave(q, 1, FDOE);

    /* two 64-byte FD frames each into FIFO 0, FIFO 1; one into buffer 1 */
    tx(q, 0, 0, STD(0x100), FDF | DLC(15));
    tx(q, 0, 1, STD(0x101), FDF | DLC(15));
    tx(q, 0, 2, STD(0x200), FDF | DLC(15));
    tx(q, 0, 3, STD(0x201), FDF | DLC(15));
    tx(q, 0, 4, STD(0x300), FDF | DLC(15));
    g_assert_cmpuint(FILL(rd(q, 1, RXF0S)), ==, 2);
    g_assert_cmpuint(FILL(rd(q, 1, RXF1S)), ==, 2);
    g_assert_cmphex(rd(q, 1, NDAT1), ==, 1u << 1);

    /* FIFO 0: 4-word elements, the first 8 data bytes */
    check_elem(q, 1, RXF0_OFF, 0x100, 8);
    check_elem(q, 1, RXF0_OFF + 16, 0x101, 8);
    r1 = ram(q, 1, RXF0_OFF + 4);
    g_assert_cmphex(r1 & (FDF | 0xf0000), ==, FDF | DLC(15));
    /* FIFO 1: 6-word elements, 16 data bytes */
    check_elem(q, 1, RXF1_OFF, 0x200, 16);
    check_elem(q, 1, RXF1_OFF + 24, 0x201, 16);
    /* Rx buffer 1 at RBSA + 18 words, all 64 data bytes */
    check_elem(q, 1, RXB_OFF + 72, 0x300, 64);
    r1 = ram(q, 1, RXB_OFF + 72 + 4);
    g_assert_cmphex(r1 & (FDF | 0xf0000), ==, FDF | DLC(15));
    qtest_quit(q);
}

static void test_tx_element(void)
{
    QTestState *q = bus_start();
    uint32_t r0, r1, e0, e1;

    cfg_enter(q, 0, 0);
    cfg_leave(q, 0, 0);                  /* classic: FDOE 0 */
    cfg_enter(q, 1, FDOE | BRSE);
    cfg_leave(q, 1, FDOE | BRSE);        /* the receiver could take FD */

    tx(q, 0, 0, ESI | STD(0x123), FDF | BRS | EFC | MM(0x5a) | DLC(12));
    g_assert_cmpuint(FILL(rd(q, 1, RXF0S)), ==, 1);
    r0 = ram(q, 1, RXF0_OFF);
    r1 = ram(q, 1, RXF0_OFF + 4);
    g_assert_cmphex(r0, ==, STD(0x123));             /* no ESI, XTD, RTR */
    g_assert_cmphex(r1 & (FDF | BRS), ==, 0);
    g_assert_cmphex(r1 & 0xf0000, ==, DLC(12));
    check_elem(q, 1, RXF0_OFF, 0x123, 8);

    /* the Tx event element */
    g_assert_cmphex(rd(q, 0, IR) & IR_TEFN, ==, IR_TEFN);
    g_assert_cmpuint(rd(q, 0, TXEFS) & 0x3f, ==, 1);
    e0 = ram(q, 0, TXEF_OFF);
    e1 = ram(q, 0, TXEF_OFF + 4);
    g_assert_cmphex(e0, ==, STD(0x123));
    g_assert_cmphex(e1 >> 24, ==, 0x5a);
    g_assert_cmphex((e1 >> 22) & 3, ==, 1);
    g_assert_cmphex(e1 & (FDF | BRS), ==, 0);
    g_assert_cmphex(e1 & 0xf0000, ==, DLC(12));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mcan-rxtx/fifo1", test_fifo1);
    qtest_add_func("/j784s4-mcan-rxtx/overwrite-ack", test_overwrite_ack);
    qtest_add_func("/j784s4-mcan-rxtx/element-sizes", test_element_sizes);
    qtest_add_func("/j784s4-mcan-rxtx/tx-element", test_tx_element);
    return g_test_run();
}
