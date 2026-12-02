/*
 * QTests of J784S4 MCAN behaviours
 * that no other MCAN test shows.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * /j784s4-mcan-behav/pins (TRM SPRUJ52E 12.4.4.2 Table
 * 12-364: one MCANn_RX input and one MCANn_TX output per instance): all
 * 20 instances (MAIN MCAN0-17, MCU_MCAN0-1, bases of TRM Table 2-1 and
 * workbook sheet 155) on one can-bus; each sends one frame, each receives
 * the 19 frames of the others.
 *
 * /j784s4-mcan-behav/busoff-recovery: a node driven
 * Bus_Off (32 bit errors from a classic node's error frames for its FD
 * frame, TRM 12.4.4.3.3.3) has CCCR.INIT set (TRM 12.4.4.3.3.1); once INIT
 * is cleared it recovers after 129 sequences of 11 recessive bits, PSR.LEC
 * reading 5h (Bit0Error) after each sequence (workbook sheet 155 PSR.LEC
 * 5h: "During Bus_Off recovery this status is set each time a sequence of
 * 11 recessive bits has been monitored"), then error active with the
 * counters reset, PSR.BO 0 and IR.BO, and sends its pending frame. The
 * count, the counters and INIT during the recovery are the model's
 * choices (the HW-VERIFY mark at m_can_boff_arm() in hw/net/can/m_can.c).
 *
 * /j784s4-mcan-behav/esi-passive (TRM 12.4.4;
 * TRM 12.4.4.3.3.3, 12.4.4.3.10.3: the ESI bit sent depends on the
 * transmitter's error state, the Tx element's ESI being OR'ed with the
 * error passive flag): a node made error passive (16 tries of an FD frame
 * destroyed by a classic node's error frames, TEC 128) sends it with ESI
 * recessive although T0.ESI = 0; the receiver stores R0.ESI = 1 and sets
 * PSR.RESI. Error active again (TEC 127 after the success), its next FD
 * frame with T0.ESI = 0 carries ESI 0.
 *
 * Message RAM limits (TRM 12.4.4,
 * T3): an Rx FIFO holds at most 64 elements (TRM 12.4.4.3.7.2), the
 * standard filter list at most 128 elements (12.4.4.3.10.5), the extended
 * one 64 (12.4.4.3.10.6), the Tx buffers are 32 in all (12.4.4.3.8), the
 * Tx event FIFO at most 32 elements (12.4.4.3.8.8): a configured size
 * above the limit acts as the limit (/j784s4-mcan-behav/ram-limits).
 *
 * /j784s4-mcan-behav/asm-counters (TRM 12.4.4;
 * TRM 12.4.4.3.3.5: in restricted operation REC and TEC are frozen while
 * CEL counts): a classic node (FDOE = 0) in restricted operation sees an
 * FD frame's form error (PSR.LEC 2, ECR.CEL 1) and its REC stays 0; out
 * of restricted operation the same frame raises REC to 1.
 *
 * /j784s4-mcan-behav/brs-timing (TRM 12.4.4;
 * TRM 12.4.4.3.3.3: in an FD frame with BRS the data phase uses the data
 * bit timing DBTP, the arbitration phase the nominal NBTP): with the bus
 * at 500 kbit/s nominal and DBTP at its reset (0A33h: 16 tq of the 80 MHz
 * clock, 5 Mbit/s) a 64-byte FD frame with BRS holds the bus for well
 * under 400 us (a frame queued behind it is sent by then), the same frame
 * without BRS for more than 1 ms. Timing default (bitrate).
 *
 * Rows C6-C16, T4-T7, R7, R8 of TRM 12.4.4, from
 * TI's TRM text (expectations as TI states them):
 * - /init-counters (C6; 12.4.4.3.3.1: setting INIT leaves the counters
 *   of the Error Management Logic unchanged): REC 1 and TEC 8 stay
 *   through INIT, a millisecond in INIT and CCE.
 * - /cce-idle (C8; 12.4.4.3.3.1: Tx and Rx Handler idle while CCE = 1):
 *   a node in configuration mode neither stores nor acknowledges a frame;
 *   back in normal operation it takes the retransmission.
 * - /remote-no-answer (C9; 12.4.4.3.3.2 note: no automated transmission
 *   on reception of a remote frame): a remote frame is stored, the Tx
 *   buffer holding its ID is not sent.
 * - /classic-with-fdoe (C10; 12.4.4.3.3.3, Table 12-369: Classic CAN
 *   always possible, the element's FDF picks the format): with FDOE =
 *   BRSE = 1 an element with FDF = 0 (BRS 1) goes out as Classic CAN.
 * - /asm-no-error-frame (C12; 12.4.4.3.3.5: in restricted operation no
 *   active error frames, no dominant bits on errors): a classic node in
 *   ASM leaves an FD frame alone, a third node stores it; out of ASM the
 *   classic node's error frame destroys it.
 * - /loopback-rx-off (C15; 12.4.4.3.3.9.1: in internal loopback the RX
 *   pin is disconnected): another node's frame is neither received nor
 *   acknowledged (its sender reads an ACK error); the own frame is.
 * - /timeout-tcp (C16; 12.4.4.3.5: the timeout counter uses the
 *   timestamp prescaler TSCC.TCP): TCP 3 at 2 us bit time, one count per
 *   8 us, IR.TOO after 100 counts (800 us).
 * - /fifo-cancel-other (T4; 12.4.4.3.8.3: cancelling a Tx FIFO buffer
 *   other than the one at the get index leaves the get index): TFGI stays.
 * - /queue-same-id (T5; 12.4.4.3.8.4: same ID in two queue buffers, the
 *   lower buffer number first).
 * - /queue-put-index (T6, T7; 12.4.4.3.8.4: each add request moves the
 *   put index to the next free buffer, TFQF when the queue is full;
 *   software may request any queue buffer without a pending request).
 * - /rxbuf-exact (R7, R8; 12.4.4.3.10.5, 12.4.4.3.10.6: with SFEC/EFEC
 *   111 SFT/EFT is ignored and the ID must match SFID1/EFID1 exactly, for
 *   extended IDs after the XIDAM AND only).
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define NMCAN   20

/* MAIN MCAN0-13, MCAN14-17, MCU_MCAN0-1 (TRM Table 2-1) */
static uint64_t SS(int n)
{
    return n < 14 ? 0x02700000ULL + n * 0x10000 :
           n < 18 ? 0x02680000ULL + (n - 14) * 0x10000 :
                    0x40520000ULL + (n - 18) * 0x40000;
}

static uint64_t CORE(int n)
{
    return SS(n) + (n < 18 ? 0x1000 : 0x8000);
}

static uint64_t MRAM(int n)
{
    return n < 18 ? SS(n) + 0x8000 : SS(n) - 0x20000;
}

#define CCCR    0x18
#define NBTP    0x1c
#define ECR     0x40
#define PSR     0x44
#define IR      0x50
#define GFC     0x80
#define SIDFC   0x84
#define XIDFC   0x88
#define RXF0C   0xa0
#define RXF0S   0xa4
#define RXF1C   0xb0
#define RXF1S   0xb4
#define RXESC   0xbc
#define TXBC    0xc0
#define TXFQS   0xc4
#define TXESC   0xc8
#define TXEFC   0xf0
#define TXEFS   0xf4
#define TXBRP   0xcc
#define TXBAR   0xd0
#define TXBCR   0xd4
#define TXBTO   0xd8
#define TXBCF   0xdc

#define INIT    0x1
#define CCE     0x2
#define ASM     0x4
#define FDOE    0x100

#define PSR_BO  (1u << 7)
#define PSR_EP  (1u << 5)
#define PSR_RESI (1u << 11)
#define R0_ESI  (1u << 31)
#define XTD     (1u << 30)
#define EFC     (1u << 23)
#define FNF     (1u << 24)          /* RXFnS.FnF, TXEFS.EFF */
#define FNL     (1u << 25)          /* RXFnS.RFnL, TXEFS.TEFL */
#define IR_RF0L (1u << 3)
#define IR_TEFL (1u << 15)

/* free Message RAM between the Rx FIFO 0 (64 x 72 bytes) and the Tx buffers */
#define FREE_OFF 0x1600
#define IR_BO   (1u << 25)

#define RXF0_OFF 0x0400
#define TXB_OFF  0x3b00
#define ELEM     72

/* 500 kbit/s at the 80 MHz cclk: NBRP 0, NTSEG1 138, NTSEG2 19 (160 tq) */
#define NBTP_500K   (138 << 8 | 19)
#define BIT_NS      2000
#define SEQ_NS      (11 * BIT_NS)

#define STD(id)     ((uint32_t)(id) << 18)
#define FDF         (1u << 21)
#define BRS         (1u << 20)
#define BRSE        0x200
#define DLC(n)      ((uint32_t)(n) << 16)

static uint32_t rd(QTestState *q, int n, uint32_t off)
{
    return qtest_readl(q, CORE(n) + off);
}

static void wr(QTestState *q, int n, uint32_t off, uint32_t v)
{
    qtest_writel(q, CORE(n) + off, v);
}

/* configuration: Rx FIFO 0 of 64 at RXF0_OFF, 32 Tx buffers, 64 bytes */
static void config(QTestState *q, int n, uint32_t cccr)
{
    wr(q, n, CCCR, INIT);
    wr(q, n, CCCR, INIT | CCE);
    wr(q, n, CCCR, INIT | CCE | cccr);
    wr(q, n, NBTP, NBTP_500K);
    wr(q, n, SIDFC, 0);
    wr(q, n, XIDFC, 0);
    wr(q, n, RXF0C, RXF0_OFF | 64 << 16);
    wr(q, n, RXESC, 0x777);
    wr(q, n, TXBC, TXB_OFF | 32 << 16);
    wr(q, n, TXESC, 7);
    wr(q, n, CCCR, cccr);
}

/* a frame into dedicated Tx buffer b and its add request */
static void tx(QTestState *q, int n, int b, uint32_t t0, uint32_t t1)
{
    uint64_t a = MRAM(n) + TXB_OFF + b * ELEM;

    qtest_writel(q, a, t0);
    qtest_writel(q, a + 4, t1);
    qtest_writel(q, a + 8, 0x11223344);
    wr(q, n, TXBAR, 1u << b);
}

static void test_pins(void)
{
    GString *cmd = g_string_new("-global m_can.timing=instant "
                                "-object can-bus,id=cb -machine j784s4-evm");
    QTestState *q;

    for (int n = 0; n < NMCAN; n++) {
        if (n < 18) {
            g_string_append_printf(cmd, ",mcan-main%d-bus=cb", n);
        } else {
            g_string_append_printf(cmd, ",mcan-mcu%d-bus=cb", n - 18);
        }
    }
    q = qtest_init(cmd->str);
    g_string_free(cmd, true);

    for (int n = 0; n < NMCAN; n++) {
        config(q, n, 0);
    }
    for (int n = 0; n < NMCAN; n++) {
        tx(q, n, 0, STD(0x100 + n), DLC(4));
        g_assert_cmphex(rd(q, n, TXBRP), ==, 0);
        g_assert_cmphex(rd(q, n, TXBTO), ==, 1);
    }
    for (int n = 0; n < NMCAN; n++) {
        uint32_t ids = 0;

        g_assert_cmpuint(rd(q, n, RXF0S) & 0x7f, ==, NMCAN - 1);
        for (int k = 0; k < NMCAN - 1; k++) {
            uint32_t r0 = qtest_readl(q, MRAM(n) + RXF0_OFF + k * ELEM);

            ids |= 1u << (((r0 >> 18) & 0x7ff) - 0x100);
        }
        /* every other instance's frame, not its own */
        g_assert_cmphex(ids, ==, ((1u << NMCAN) - 1) & ~(1u << n));
    }
    qtest_quit(q);
}

/* Bus_Off of node 0 through 32 destroyed FD frames (node 1 classic) */
static void drive_bus_off(QTestState *q)
{
    tx(q, 0, 0, STD(0x100), FDF | DLC(9));
    for (int i = 0; i < 100 && !(rd(q, 0, PSR) & PSR_BO); i++) {
        qtest_clock_step(q, 1000000);
    }
    g_assert_cmphex(rd(q, 0, PSR) & PSR_BO, ==, PSR_BO);
    g_assert_cmphex(rd(q, 0, CCCR) & INIT, ==, INIT);
    g_assert_cmphex(rd(q, 0, ECR) & 0xff, ==, 255);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
}

static void test_busoff_recovery(void)
{
    QTestState *q = qtest_init("-global m_can.timing=instant "
                               "-object can-bus,id=cb -machine j784s4-evm,"
                               "mcan-main0-bus=cb,mcan-main1-bus=cb");
    uint32_t psr;

    config(q, 0, FDOE);
    config(q, 1, 0);
    drive_bus_off(q);

    /* node 1 now takes FD frames; node 0 leaves INIT: the recovery */
    config(q, 1, FDOE);
    wr(q, 0, IR, 0xffffffff);
    rd(q, 0, PSR);
    wr(q, 0, CCCR, FDOE);
    g_assert_cmphex(rd(q, 0, CCCR) & INIT, ==, 0);
    psr = rd(q, 0, PSR);
    g_assert_cmphex(psr & PSR_BO, ==, PSR_BO);
    g_assert_cmphex(psr & 7, ==, 7);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);

    /* LEC 5h after each sequence of 11 recessive bits */
    qtest_clock_step(q, SEQ_NS);
    g_assert_cmphex(rd(q, 0, PSR) & 7, ==, 5);
    qtest_clock_step(q, SEQ_NS - BIT_NS);
    g_assert_cmphex(rd(q, 0, PSR) & 7, ==, 7);
    qtest_clock_step(q, BIT_NS);
    psr = rd(q, 0, PSR);
    g_assert_cmphex(psr & 7, ==, 5);
    g_assert_cmphex(psr & PSR_BO, ==, PSR_BO);

    /* a frame of node 1 meanwhile: node 0 neither stores nor acknowledges */
    tx(q, 1, 0, STD(0x200), DLC(1));
    g_assert_cmphex(rd(q, 1, PSR) & 7, ==, 3);          /* AckError */
    g_assert_cmphex(rd(q, 1, TXBRP), ==, 1);
    g_assert_cmphex(rd(q, 0, RXF0S) & 0x7f, ==, 0);
    wr(q, 1, TXBCR, 1);
    g_assert_cmphex(rd(q, 1, TXBCF), ==, 1);

    /* still Bus_Off one ns before the 129th sequence ends */
    qtest_clock_step(q, 127 * SEQ_NS - 1);
    g_assert_cmphex(rd(q, 0, PSR) & PSR_BO, ==, PSR_BO);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 0);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 0);
    g_assert_cmphex(rd(q, 0, IR) & IR_BO, ==, 0);

    /* recovered: error active, counters 0, IR.BO, the frame sent */
    qtest_clock_step(q, 1);
    psr = rd(q, 0, PSR);
    g_assert_cmphex(psr & 0xe0, ==, 0);                 /* BO EW EP */
    g_assert_cmphex(psr & 7, ==, 0);                    /* sent, no error */
    g_assert_cmphex(rd(q, 0, IR) & IR_BO, ==, IR_BO);
    g_assert_cmphex(rd(q, 0, ECR) & 0xffff, ==, 0);     /* TEC REC RP */
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);

    /* INIT set during a recovery stops it; clearing INIT starts it over */
    config(q, 1, 0);
    drive_bus_off(q);
    wr(q, 0, TXBCR, 1);                                 /* nothing to send */
    wr(q, 0, CCCR, FDOE);
    qtest_clock_step(q, 100 * SEQ_NS);
    wr(q, 0, CCCR, FDOE | INIT);
    qtest_clock_step(q, 200 * SEQ_NS);
    g_assert_cmphex(rd(q, 0, PSR) & PSR_BO, ==, PSR_BO);
    wr(q, 0, CCCR, FDOE);
    qtest_clock_step(q, 129 * SEQ_NS - 1);
    g_assert_cmphex(rd(q, 0, PSR) & PSR_BO, ==, PSR_BO);
    qtest_clock_step(q, 1);
    g_assert_cmphex(rd(q, 0, PSR) & PSR_BO, ==, 0);
    g_assert_cmphex(rd(q, 0, ECR) & 0xffff, ==, 0);
    qtest_quit(q);
}

static void test_esi_passive(void)
{
    QTestState *q = qtest_init("-global m_can.timing=instant "
                               "-object can-bus,id=cb -machine j784s4-evm,"
                               "mcan-main0-bus=cb,mcan-main1-bus=cb");
    uint32_t r0;

    config(q, 0, FDOE);
    config(q, 1, 0);
    tx(q, 0, 0, STD(0x100), FDF | DLC(9));          /* T0.ESI = 0 */
    /* retried a frame time later each; 10 us steps to the 16th error */
    for (int i = 0; i < 100000 && !(rd(q, 0, PSR) & PSR_EP); i++) {
        qtest_clock_step(q, 10000);
    }
    g_assert_cmphex(rd(q, 0, ECR) & 0xff, ==, 128);
    g_assert_cmphex(rd(q, 0, PSR) & (PSR_EP | PSR_BO), ==, PSR_EP);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);

    config(q, 1, FDOE);                             /* now takes FD frames */
    rd(q, 1, PSR);
    qtest_clock_step(q, 1000000);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmpuint(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    r0 = qtest_readl(q, MRAM(1) + RXF0_OFF);
    g_assert_cmphex((r0 >> 18) & 0x7ff, ==, 0x100);
    g_assert_cmphex(r0 & R0_ESI, ==, R0_ESI);
    g_assert_cmphex(rd(q, 1, PSR) & PSR_RESI, ==, PSR_RESI);

    /* error active again: the buffer's ESI (0) goes out */
    g_assert_cmphex(rd(q, 0, PSR) & PSR_EP, ==, 0);
    tx(q, 0, 1, STD(0x101), FDF | DLC(1));
    g_assert_cmpuint(rd(q, 1, RXF0S) & 0x7f, ==, 2);
    r0 = qtest_readl(q, MRAM(1) + RXF0_OFF + ELEM);
    g_assert_cmphex((r0 >> 18) & 0x7ff, ==, 0x101);
    g_assert_cmphex(r0 & R0_ESI, ==, 0);
    qtest_quit(q);
}

/* node @n into configuration mode, @fn, and back to normal operation */
static void cce_begin(QTestState *q, int n)
{
    wr(q, n, CCCR, INIT);
    wr(q, n, CCCR, INIT | CCE);
}

static void test_ram_limits(void)
{
    QTestState *q = qtest_init("-global m_can.timing=instant "
                               "-object can-bus,id=cb -machine j784s4-evm,"
                               "mcan-main0-bus=cb,mcan-main1-bus=cb");
    uint32_t v;

    config(q, 0, 0);
    config(q, 1, 0);

    /* Rx FIFO 0 of size 100 (F0S) holds 64; the 65th is lost */
    cce_begin(q, 1);
    wr(q, 1, RXF0C, RXF0_OFF | 100 << 16);
    wr(q, 1, CCCR, 0);
    for (int i = 0; i < 64; i++) {
        tx(q, 0, 0, STD(0x100 + i), DLC(1));
    }
    v = rd(q, 1, RXF0S);
    g_assert_cmpuint(v & 0x7f, ==, 64);
    g_assert_cmphex(v & (FNF | FNL), ==, FNF);
    tx(q, 0, 0, STD(0x1ff), DLC(1));
    g_assert_cmphex(rd(q, 1, RXF0S) & (FNF | FNL), ==, FNF | FNL);
    g_assert_cmphex(rd(q, 1, IR) & IR_RF0L, ==, IR_RF0L);

    /* Tx event FIFO of size 40 (EFS) holds 32; the 33rd is lost */
    cce_begin(q, 0);
    wr(q, 0, TXEFC, FREE_OFF | 40 << 16);
    wr(q, 0, CCCR, 0);
    cce_begin(q, 1);
    wr(q, 1, RXF0C, RXF0_OFF | 64 << 16 | 1u << 31);   /* overwrite mode */
    wr(q, 1, CCCR, 0);
    for (int i = 0; i < 32; i++) {
        tx(q, 0, 0, STD(0x200), EFC | DLC(1));
    }
    v = rd(q, 0, TXEFS);
    g_assert_cmpuint(v & 0x3f, ==, 32);
    g_assert_cmphex(v & (FNF | FNL), ==, FNF);
    tx(q, 0, 0, STD(0x200), EFC | DLC(1));
    g_assert_cmphex(rd(q, 0, TXEFS) & (FNF | FNL), ==, FNF | FNL);
    g_assert_cmphex(rd(q, 0, IR) & IR_TEFL, ==, IR_TEFL);

    /*
     * R5: 129 standard filter elements (LSS), the first 128 disabled
     * (SFEC 0, filtering goes on), the 129th accepts 0x123 into FIFO 1;
     * non-matching standard frames rejected (GFC.ANFS 2): only 128 are
     * looked at, so the frame is rejected. With the match at element 128
     * (the 128th) it lands in FIFO 1.
     */
    cce_begin(q, 1);
    wr(q, 1, GFC, 2 << 4 | 2 << 2);
    wr(q, 1, RXF0C, RXF0_OFF | 64 << 16);
    wr(q, 1, RXF1C, (FREE_OFF + 0x400) | 4 << 16);
    for (int i = 0; i < 129; i++) {
        qtest_writel(q, MRAM(1) + FREE_OFF + 0x800 + 4 * i,
                     i == 128 ? (1u << 30 | 2u << 27 | 0x123u << 16 | 0x123)
                              : 0);
    }
    wr(q, 1, SIDFC, (FREE_OFF + 0x800) | 129 << 16);
    wr(q, 1, CCCR, 0);
    tx(q, 0, 0, STD(0x123), DLC(1));
    g_assert_cmpuint(rd(q, 1, RXF1S) & 0x7f, ==, 0);
    g_assert_cmpuint(rd(q, 1, RXF0S) & 0x7f, ==, 0);
    cce_begin(q, 1);
    qtest_writel(q, MRAM(1) + FREE_OFF + 0x800 + 4 * 127,
                 1u << 30 | 2u << 27 | 0x123u << 16 | 0x123);
    wr(q, 1, CCCR, 0);
    tx(q, 0, 0, STD(0x123), DLC(1));
    g_assert_cmpuint(rd(q, 1, RXF1S) & 0x7f, ==, 1);

    /* The same with 65 extended elements (LSE), the match at the 65th */
    cce_begin(q, 1);
    wr(q, 1, RXF1C, (FREE_OFF + 0x400) | 4 << 16);     /* FIFO 1 emptied */
    for (int i = 0; i < 65; i++) {
        uint64_t a = MRAM(1) + FREE_OFF + 0xc00 + 8 * i;

        qtest_writel(q, a, i == 64 ? (2u << 29 | 0x123456) : 0);
        qtest_writel(q, a + 4, i == 64 ? (1u << 30 | 0x123456) : 0);
    }
    wr(q, 1, XIDFC, (FREE_OFF + 0xc00) | 65 << 16);
    wr(q, 1, CCCR, 0);
    tx(q, 0, 0, XTD | 0x123456, DLC(1));
    g_assert_cmpuint(rd(q, 1, RXF1S) & 0x7f, ==, 0);
    cce_begin(q, 1);
    qtest_writel(q, MRAM(1) + FREE_OFF + 0xc00 + 8 * 63, 2u << 29 | 0x123456);
    qtest_writel(q, MRAM(1) + FREE_OFF + 0xc00 + 8 * 63 + 4,
                 1u << 30 | 0x123456);
    wr(q, 1, CCCR, 0);
    tx(q, 0, 0, XTD | 0x123456, DLC(1));
    g_assert_cmpuint(rd(q, 1, RXF1S) & 0x7f, ==, 1);

    /* 30 dedicated buffers leave 2 of a 5-element Tx FIFO (TFFL) */
    cce_begin(q, 0);
    wr(q, 0, TXBC, TXB_OFF | 30 << 16 | 5 << 24);
    wr(q, 0, CCCR, 0);
    g_assert_cmpuint(rd(q, 0, TXFQS) & 0x3f, ==, 2);
    qtest_quit(q);
}

static void test_asm_counters(void)
{
    QTestState *q = qtest_init("-global m_can.timing=instant "
                               "-object can-bus,id=cb -machine j784s4-evm,"
                               "mcan-main0-bus=cb,mcan-main1-bus=cb");

    config(q, 0, FDOE);
    config(q, 1, ASM);
    g_assert_cmphex(rd(q, 1, CCCR) & (ASM | INIT), ==, ASM);
    rd(q, 1, PSR);
    tx(q, 0, 0, STD(0x100), FDF | DLC(9));
    g_assert_cmphex(rd(q, 1, PSR) & 7, ==, 2);           /* form error */
    g_assert_cmphex(rd(q, 1, ECR) & 0xffffff, ==, 1 << 16); /* CEL 1, REC 0 */
    g_assert_cmpuint(rd(q, 1, RXF0S) & 0x7f, ==, 0);
    wr(q, 0, TXBCR, 1);

    config(q, 1, 0);                                    /* ASM left */
    rd(q, 1, ECR);
    tx(q, 0, 1, STD(0x101), FDF | DLC(9));
    g_assert_cmphex(rd(q, 1, ECR) & 0xffffff, ==, 1 << 16 | 1 << 8);
    wr(q, 0, TXBCR, 2);
    qtest_quit(q);
}

static void test_brs_timing(void)
{
    QTestState *q = qtest_init("-object can-bus,id=cb -machine j784s4-evm,"
                               "mcan-main0-bus=cb,mcan-main1-bus=cb");

    config(q, 0, FDOE | BRSE);
    config(q, 1, FDOE | BRSE);
    /* 64 bytes with BRS, then a classic frame behind it */
    tx(q, 0, 0, STD(0x100), FDF | BRS | DLC(15));
    tx(q, 0, 1, STD(0x200), DLC(1));
    g_assert_cmphex(rd(q, 0, TXBTO) & 3, ==, 1);
    qtest_clock_step(q, 400000);
    g_assert_cmphex(rd(q, 0, TXBTO) & 3, ==, 3);
    qtest_clock_step(q, 2000000);                   /* the bus idle again */

    /* the same without BRS: the data phase at the nominal rate */
    tx(q, 0, 2, STD(0x100), FDF | DLC(15));
    tx(q, 0, 3, STD(0x200), DLC(1));
    g_assert_cmphex(rd(q, 0, TXBTO) & 0xc, ==, 4);
    qtest_clock_step(q, 400000);
    g_assert_cmphex(rd(q, 0, TXBTO) & 0xc, ==, 4);
    qtest_clock_step(q, 600000);                    /* 1 ms */
    g_assert_cmphex(rd(q, 0, TXBTO) & 0xc, ==, 4);
    qtest_clock_step(q, 1000000);
    g_assert_cmphex(rd(q, 0, TXBTO) & 0xc, ==, 0xc);
    qtest_quit(q);
}

#define TESTR   0x10
#define TSCC    0x20
#define TOCC    0x28
#define TOCV    0x2c
#define XIDAM   0x90
#define NDAT1   0x98
#define RXBC    0xac
#define MON     0x20
#define CCCR_TEST 0x80
#define LBCK    0x10
#define RTR     (1u << 29)
#define ANMF    (1u << 31)
#define IR_TOO  (1u << 18)
#define TFQF    (1u << 21)
#define TFQPI(v) (((v) >> 16) & 0x1f)
#define TFGI(v)  (((v) >> 8) & 0x1f)

static QTestState *bus_start(int nodes)
{
    GString *cmd = g_string_new("-global m_can.timing=instant "
                                "-object can-bus,id=cb -machine j784s4-evm");
    QTestState *q;

    for (int n = 0; n < nodes; n++) {
        g_string_append_printf(cmd, ",mcan-main%d-bus=cb", n);
    }
    q = qtest_init(cmd->str);
    g_string_free(cmd, true);
    return q;
}

/* a frame into Tx buffer b, no add request */
static void put(QTestState *q, int n, int b, uint32_t t0, uint32_t t1,
                uint32_t data)
{
    uint64_t a = MRAM(n) + TXB_OFF + b * ELEM;

    qtest_writel(q, a, t0);
    qtest_writel(q, a + 4, t1);
    qtest_writel(q, a + 8, data);
}

static uint32_t rx0(QTestState *q, int n, int k, int word)
{
    return qtest_readl(q, MRAM(n) + RXF0_OFF + k * ELEM + 4 * word);
}

/* node n: 4 Tx buffers as a FIFO (TFQM 0) or queue (1), left in INIT */
static void txq_setup(QTestState *q, int n, bool queue)
{
    config(q, n, INIT | CCE);
    wr(q, n, TXBC, TXB_OFF | 4 << 24 | (queue ? 1u << 30 : 0));
    wr(q, n, CCCR, INIT);
}

static void test_init_counters(void)
{
    QTestState *q = bus_start(2);

    config(q, 0, 0);
    config(q, 1, FDOE);
    /* an FD frame at classic node 0: REC + 1 there */
    tx(q, 1, 0, STD(0x100), FDF | DLC(1));
    wr(q, 1, TXBCR, 1);
    /* node 1 in INIT: node 0's frame is not acknowledged, TEC + 8 */
    wr(q, 1, CCCR, FDOE | INIT);
    tx(q, 0, 0, STD(0x200), DLC(1));
    g_assert_cmphex(rd(q, 0, PSR) & 7, ==, 3);
    g_assert_cmphex(rd(q, 0, ECR) & 0xffff, ==, 1 << 8 | 8);

    wr(q, 0, CCCR, INIT);
    g_assert_cmphex(rd(q, 0, CCCR) & INIT, ==, INIT);
    g_assert_cmphex(rd(q, 0, ECR) & 0xffff, ==, 1 << 8 | 8);
    qtest_clock_step(q, 1000000);
    g_assert_cmphex(rd(q, 0, ECR) & 0xffff, ==, 1 << 8 | 8);
    wr(q, 0, CCCR, INIT | CCE);
    g_assert_cmphex(rd(q, 0, ECR) & 0xffff, ==, 1 << 8 | 8);
    qtest_quit(q);
}

static void test_cce_idle(void)
{
    QTestState *q = bus_start(2);

    config(q, 0, 0);
    config(q, 1, INIT | CCE);
    g_assert_cmphex(rd(q, 1, CCCR) & (INIT | CCE), ==, INIT | CCE);
    tx(q, 0, 0, STD(0x300), DLC(1));
    g_assert_cmpuint(rd(q, 1, RXF0S) & 0x7f, ==, 0);
    g_assert_cmphex(rd(q, 0, PSR) & 7, ==, 3);          /* no ACK */
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);

    wr(q, 1, CCCR, INIT);
    wr(q, 1, CCCR, 0);                                  /* normal operation */
    qtest_clock_step(q, 1000000);                       /* the retry */
    g_assert_cmpuint(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    qtest_quit(q);
}

static void test_remote_no_answer(void)
{
    QTestState *q = bus_start(2);
    uint32_t r0;

    config(q, 0, 0);
    config(q, 1, 0);
    put(q, 1, 0, STD(0x123), DLC(4), 0xcafe0123);       /* not requested */
    tx(q, 0, 0, STD(0x123) | RTR, DLC(4));
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmpuint(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    r0 = rx0(q, 1, 0, 0);
    g_assert_cmphex(r0 & (RTR | XTD | 0x1fffffff), ==, RTR | STD(0x123));
    qtest_clock_step(q, 1000000);
    g_assert_cmphex(rd(q, 1, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 1, TXBTO), ==, 0);
    g_assert_cmpuint(rd(q, 0, RXF0S) & 0x7f, ==, 0);
    qtest_quit(q);
}

static void test_classic_with_fdoe(void)
{
    QTestState *q = bus_start(2);
    uint32_t r1;

    config(q, 0, FDOE | BRSE);
    config(q, 1, FDOE | BRSE);
    rd(q, 1, PSR);
    tx(q, 0, 0, STD(0x130), BRS | DLC(8));              /* FDF 0 */
    g_assert_cmpuint(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    r1 = rx0(q, 1, 0, 1);
    g_assert_cmphex(r1 & (FDF | BRS), ==, 0);
    g_assert_cmphex((r1 >> 16) & 0xf, ==, 8);
    g_assert_cmphex(rx0(q, 1, 0, 2), ==, 0x11223344);
    g_assert_cmphex(rd(q, 1, PSR) & (1u << 13), ==, 0);    /* no RFDF */
    /* the element's FDF picks the format: FDF 1 is an FD frame */
    tx(q, 0, 1, STD(0x131), FDF | DLC(8));
    g_assert_cmpuint(rd(q, 1, RXF0S) & 0x7f, ==, 2);
    g_assert_cmphex(rx0(q, 1, 1, 1) & (FDF | BRS), ==, FDF);
    qtest_quit(q);
}

static void test_asm_no_error_frame(void)
{
    QTestState *q = bus_start(3);

    config(q, 0, FDOE);
    config(q, 1, ASM);                                  /* classic, ASM */
    config(q, 2, FDOE);
    tx(q, 0, 0, STD(0x140), FDF | DLC(9));
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmpuint(rd(q, 2, RXF0S) & 0x7f, ==, 1);
    g_assert_cmpuint(rd(q, 1, RXF0S) & 0x7f, ==, 0);

    /* out of ASM the classic node's error frame destroys the frame */
    config(q, 1, 0);
    tx(q, 0, 1, STD(0x141), FDF | DLC(9));
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 2);
    g_assert_cmpuint(rd(q, 2, RXF0S) & 0x7f, ==, 1);
    wr(q, 0, TXBCR, 2);
    qtest_quit(q);
}

static void test_loopback_rx_off(void)
{
    QTestState *q = bus_start(2);

    config(q, 0, CCCR_TEST | MON);
    wr(q, 0, TESTR, LBCK);
    g_assert_cmphex(rd(q, 0, TESTR) & LBCK, ==, LBCK);
    config(q, 1, 0);
    tx(q, 1, 0, STD(0x150), DLC(1));
    g_assert_cmpuint(rd(q, 0, RXF0S) & 0x7f, ==, 0);
    g_assert_cmphex(rd(q, 1, PSR) & 7, ==, 3);          /* no ACK */
    g_assert_cmphex(rd(q, 1, TXBRP), ==, 1);
    wr(q, 1, TXBCR, 1);
    /* its own frame comes back */
    tx(q, 0, 0, STD(0x151), DLC(1));
    g_assert_cmpuint(rd(q, 0, RXF0S) & 0x7f, ==, 1);
    g_assert_cmphex((rx0(q, 0, 0, 0) >> 18) & 0x7ff, ==, 0x151);
    qtest_quit(q);
}

static void test_timeout_tcp(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    config(q, 0, INIT | CCE);
    wr(q, 0, TSCC, 3 << 16);                            /* TCP 3 */
    wr(q, 0, TOCC, 100 << 16 | 1);                      /* continuous */
    wr(q, 0, IR, IR_TOO);
    wr(q, 0, CCCR, 0);
    g_assert_cmpuint(rd(q, 0, TOCV), ==, 100);
    qtest_clock_step(q, 80000);                         /* 10 x 4 bits */
    g_assert_cmpuint(rd(q, 0, TOCV), ==, 90);
    qtest_clock_step(q, 719999);
    g_assert_cmphex(rd(q, 0, IR) & IR_TOO, ==, 0);
    qtest_clock_step(q, 1);
    g_assert_cmphex(rd(q, 0, IR) & IR_TOO, ==, IR_TOO);
    qtest_quit(q);
}

static void test_fifo_cancel_other(void)
{
    QTestState *q = bus_start(2);
    uint32_t v;

    txq_setup(q, 0, false);
    config(q, 1, 0);
    for (int b = 0; b < 3; b++) {
        put(q, 0, b, STD(0x500 + b), DLC(1), b);
        wr(q, 0, TXBAR, 1u << b);
    }
    v = rd(q, 0, TXFQS);
    g_assert_cmpuint(TFQPI(v), ==, 3);
    g_assert_cmpuint(TFGI(v), ==, 0);
    wr(q, 0, TXBCR, 2);                                 /* not the get index */
    g_assert_cmphex(rd(q, 0, TXBCF), ==, 2);
    g_assert_cmpuint(TFGI(rd(q, 0, TXFQS)), ==, 0);
    wr(q, 0, CCCR, 0);
    g_assert_cmpuint(rd(q, 1, RXF0S) & 0x7f, ==, 2);
    g_assert_cmphex((rx0(q, 1, 0, 0) >> 18) & 0x7ff, ==, 0x500);
    g_assert_cmphex((rx0(q, 1, 1, 0) >> 18) & 0x7ff, ==, 0x502);
    qtest_quit(q);
}

static void test_queue_same_id(void)
{
    QTestState *q = bus_start(2);

    txq_setup(q, 0, true);
    config(q, 1, 0);
    put(q, 0, 2, STD(0x100), DLC(4), 0xbbbb0002);
    put(q, 0, 1, STD(0x100), DLC(4), 0xaaaa0001);
    wr(q, 0, TXBAR, 4);
    wr(q, 0, TXBAR, 2);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 6);
    wr(q, 0, CCCR, 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 6);
    g_assert_cmpuint(rd(q, 1, RXF0S) & 0x7f, ==, 2);
    g_assert_cmphex(rx0(q, 1, 0, 2), ==, 0xaaaa0001);
    g_assert_cmphex(rx0(q, 1, 1, 2), ==, 0xbbbb0002);
    qtest_quit(q);
}

static void test_queue_put_index(void)
{
    QTestState *q = bus_start(2);
    uint32_t v;

    txq_setup(q, 0, true);
    config(q, 1, 0);
    v = rd(q, 0, TXFQS);
    g_assert_cmphex(v & TFQF, ==, 0);
    g_assert_cmpuint(TFQPI(v), ==, 0);
    for (int b = 0; b < 3; b++) {
        put(q, 0, b, STD(0x400 + b), DLC(1), b);
        wr(q, 0, TXBAR, 1u << b);
        v = rd(q, 0, TXFQS);
        g_assert_cmphex(v & TFQF, ==, 0);
        g_assert_cmpuint(TFQPI(v), ==, b + 1);
    }
    put(q, 0, 3, STD(0x403), DLC(1), 3);
    wr(q, 0, TXBAR, 8);
    g_assert_cmphex(rd(q, 0, TXFQS) & TFQF, ==, TFQF);   /* queue full */
    wr(q, 0, TXBCR, 2);                                 /* buffer 1 freed */
    g_assert_cmphex(rd(q, 0, TXBCF), ==, 2);
    v = rd(q, 0, TXFQS);
    g_assert_cmphex(v & TFQF, ==, 0);
    g_assert_cmpuint(TFQPI(v), ==, 1);

    /* Any queue buffer without a pending request, not only the PI */
    wr(q, 0, TXBCR, 8);
    wr(q, 0, TXBAR, 8);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0xd);
    wr(q, 0, CCCR, 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 0xd);
    g_assert_cmpuint(rd(q, 1, RXF0S) & 0x7f, ==, 3);
    g_assert_cmphex((rx0(q, 1, 2, 0) >> 18) & 0x7ff, ==, 0x403);
    qtest_quit(q);
}

static void test_rxbuf_exact(void)
{
    QTestState *q = bus_start(2);
    uint64_t sf = MRAM(1) + FREE_OFF + 0x800, xf = MRAM(1) + FREE_OFF + 0xc00;

    config(q, 0, 0);
    config(q, 1, INIT | CCE);
    wr(q, 1, GFC, 0);                       /* non-matching: Rx FIFO 0 */
    /* SFT 2 (a classic filter), SFEC 7, SFID1 100h, SFID2 0: Rx buffer 0 */
    qtest_writel(q, sf, 2u << 30 | 7u << 27 | 0x100u << 16 | 0);
    wr(q, 1, SIDFC, (FREE_OFF + 0x800) | 1 << 16);
    /* EFEC 7, EFID1 1234 5600h; EFT 2 (classic), EFID2 1: Rx buffer 1 */
    qtest_writel(q, xf, 7u << 29 | 0x12345600);
    qtest_writel(q, xf + 4, 2u << 30 | 1);
    wr(q, 1, XIDFC, (FREE_OFF + 0xc00) | 1 << 16);
    wr(q, 1, XIDAM, 0x1fffff00);
    wr(q, 1, RXBC, FREE_OFF);
    wr(q, 1, CCCR, 0);

    /* a mask of 0 would match any ID: SFT is ignored, SFID1 only */
    tx(q, 0, 0, STD(0x123), DLC(1));
    g_assert_cmpuint(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    g_assert_cmphex(rx0(q, 1, 0, 1) & ANMF, ==, ANMF);
    g_assert_cmphex(rd(q, 1, NDAT1), ==, 0);
    tx(q, 0, 0, STD(0x100), DLC(1));
    g_assert_cmphex(rd(q, 1, NDAT1), ==, 1);
    g_assert_cmphex(qtest_readl(q, MRAM(1) + FREE_OFF), ==, STD(0x100));

    /* extended: EFT ignored, EFID1 after the XIDAM AND only */
    tx(q, 0, 0, XTD | 0x02345600, DLC(1));
    g_assert_cmpuint(rd(q, 1, RXF0S) & 0x7f, ==, 2);
    g_assert_cmphex(rx0(q, 1, 1, 1) & ANMF, ==, ANMF);
    g_assert_cmphex(rd(q, 1, NDAT1), ==, 1);
    tx(q, 0, 0, XTD | 0x12345678, DLC(1));
    g_assert_cmphex(rd(q, 1, NDAT1), ==, 3);
    g_assert_cmphex(qtest_readl(q, MRAM(1) + FREE_OFF + ELEM), ==,
                    XTD | 0x12345678);
    g_assert_cmpuint(rd(q, 1, RXF0S) & 0x7f, ==, 2);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mcan-behav/pins", test_pins);
    qtest_add_func("/j784s4-mcan-behav/busoff-recovery",
                   test_busoff_recovery);
    qtest_add_func("/j784s4-mcan-behav/esi-passive", test_esi_passive);
    qtest_add_func("/j784s4-mcan-behav/ram-limits", test_ram_limits);
    qtest_add_func("/j784s4-mcan-behav/asm-counters", test_asm_counters);
    qtest_add_func("/j784s4-mcan-behav/brs-timing", test_brs_timing);
    qtest_add_func("/j784s4-mcan-behav/init-counters", test_init_counters);
    qtest_add_func("/j784s4-mcan-behav/cce-idle", test_cce_idle);
    qtest_add_func("/j784s4-mcan-behav/remote-no-answer",
                   test_remote_no_answer);
    qtest_add_func("/j784s4-mcan-behav/classic-with-fdoe",
                   test_classic_with_fdoe);
    qtest_add_func("/j784s4-mcan-behav/asm-no-error-frame",
                   test_asm_no_error_frame);
    qtest_add_func("/j784s4-mcan-behav/loopback-rx-off",
                   test_loopback_rx_off);
    qtest_add_func("/j784s4-mcan-behav/timeout-tcp", test_timeout_tcp);
    qtest_add_func("/j784s4-mcan-behav/fifo-cancel-other",
                   test_fifo_cancel_other);
    qtest_add_func("/j784s4-mcan-behav/queue-same-id", test_queue_same_id);
    qtest_add_func("/j784s4-mcan-behav/queue-put-index",
                   test_queue_put_index);
    qtest_add_func("/j784s4-mcan-behav/rxbuf-exact", test_rxbuf_exact);
    return g_test_run();
}
