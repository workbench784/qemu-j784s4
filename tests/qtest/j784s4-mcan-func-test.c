/*
 * QTests of the J784S4 MCAN functions beyond ti-mcan-test: protocol
 * status and fault confinement, the timestamp wrap and the timeout
 * counter, transmit pause, DAR, clock stop, transmitter delay
 * compensation, the Tx event element as transmitted, Rx Buffer New Data
 * and filtering, reserved addresses and message RAM failures, Tx FIFO
 * cancellation, PSR.ACT, the RAM watchdog value, cancelling a request
 * whose transmissions failed, a Tx Handler message RAM access failure.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * main_mcan0 sends, main_mcan1 receives (one can-bus), message RAM as
 * TI's dtb bosch,mram-cfg (ti-mcan-test's layout). Sources: TRM SPRUJ52E
 * 12.4.4 and the register workbook sheet 155 (each test names its line).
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

#define DBTP    0x0c
#define TEST    0x10
#define RWD     0x14
#define CCCR    0x18
#define NBTP    0x1c
#define TSCC    0x20
#define TSCV    0x24
#define TOCC    0x28
#define TOCV    0x2c
#define ECR     0x40
#define PSR     0x44
#define TDCR    0x48
#define IR      0x50
#define IE      0x54
#define ILE     0x5c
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
#define RXESC   0xbc
#define TXBC    0xc0
#define TXFQS   0xc4
#define TXESC   0xc8
#define TXBRP   0xcc
#define TXBAR   0xd0
#define TXBCR   0xd4
#define TXBTO   0xd8
#define TXBCF   0xdc
#define TXBTIE  0xe0
#define TXEFC   0xf0
#define TXEFS   0xf4

#define INIT    0x1
#define CCE     0x2
#define ASM     0x4
#define CSA     0x8
#define CSR     0x10
#define DAR     0x40
#define FDOE    0x100
#define BRSE    0x200
#define TXP     0x4000

#define IR_TSW  (1u << 16)
#define IR_MRAF (1u << 17)
#define IR_TOO  (1u << 18)
#define IR_DRX  (1u << 19)
#define IR_ELO  (1u << 22)
#define IR_EP   (1u << 23)
#define IR_EW   (1u << 24)
#define IR_PEA  (1u << 27)
#define IR_ARA  (1u << 29)

#define SIDF_OFF 0x0000
#define XIDF_OFF 0x0200
#define RXF0_OFF 0x0400
#define RXF1_OFF 0x1600
#define RXB_OFF  0x2800
#define TXE_OFF  0x3a00
#define TXB_OFF  0x3b00
#define ELEM     72

/* 500 kbit/s at the 80 MHz cclk: NBRP 0, NTSEG1 138, NTSEG2 19 (160 tq) */
#define NBTP_500K   (138 << 8 | 19)
/* a classic 4-byte standard frame at 500 kbit/s: 174 us (ti-mcan-test) */
#define FRAME_4B_NS 174000

static QTestState *start(const char *extra)
{
    return qtest_initf("-object can-bus,id=canbus "
                       "-machine j784s4-evm,mcan-main0-bus=canbus,"
                       "mcan-main1-bus=canbus %s", extra);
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

/* configuration mode with the Linux-like layout; stays in INIT | CCE */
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
    wr(q, n, TXBTIE, 0xffffffff);
}

static void run(QTestState *q, int n, uint32_t cccr)
{
    wr(q, n, CCCR, cccr & ~(INIT | CCE));
}

/* one frame into the TX FIFO; returns its buffer */
static int tx(QTestState *q, int n, uint32_t t0, uint32_t t1, uint32_t d0)
{
    int put = (rd(q, n, TXFQS) >> 16) & 0x1f;
    uint64_t a = MRAM(n) + TXB_OFF + put * ELEM;

    qtest_writel(q, a, t0);
    qtest_writel(q, a + 4, t1);
    qtest_writel(q, a + 8, d0);
    wr(q, n, TXBAR, 1u << put);
    return put;
}

#define STD(id)     ((uint32_t)(id) << 18)
#define XTD         (1u << 30)
#define RTR         (1u << 29)
#define ESI         (1u << 31)
#define EFC         (1u << 23)
#define FDF         (1u << 21)
#define BRS         (1u << 20)
#define DLC(n)      ((uint32_t)(n) << 16)

/*
 * PSR (sheet 155 l.129-142): LEC 0 after a frame sent or received
 * without error, 7 ("no change") after a read; RFDF, RBRS, RESI from a
 * received FD frame, cleared on read; an FD frame with BRS clears DLEC
 * and leaves LEC (the sheet's LEC note).
 * HW-VERIFY(mcan): an FD frame with BRS transferred without error clears PSR.DLEC only and leaves PSR.LEC as it was (7 after a read); TI: sheet 155 PSR.LEC note says the event is shown in DLEC instead of LEC, PSR.LEC's own text says LEC is cleared by any message transferred without error; check: read PSR, send one FD frame with BRS between two MCANs, read PSR on both: LEC 7 and DLEC 0, or both 0
 */
static void test_psr(void)
{
    QTestState *q = start("-global m_can.timing=instant");

    config(q, 0, FDOE | BRSE);
    config(q, 1, FDOE | BRSE);
    run(q, 0, FDOE | BRSE);
    run(q, 1, FDOE | BRSE);
    g_assert_cmphex(rd(q, 0, PSR) & 0x707, ==, 0x707);
    tx(q, 0, STD(0x123), DLC(4), 0);
    g_assert_cmphex(rd(q, 0, PSR) & 0x7f07, ==, 0x700);  /* LEC 0 */
    g_assert_cmphex(rd(q, 0, PSR) & 7, ==, 7);
    g_assert_cmphex(rd(q, 1, PSR) & 0x7f07, ==, 0x700);  /* classic: no RFDF */
    /* FD with BRS and ESI from the buffer */
    tx(q, 0, STD(0x124) | ESI, FDF | BRS | DLC(15), 0);
    /* with BRS the event is shown in DLEC "instead of" LEC (LEC note) */
    g_assert_cmphex(rd(q, 1, PSR) & 0x7f07, ==, 0x3807);  /* RFDF RBRS RESI */
    g_assert_cmphex(rd(q, 1, PSR) & 0x7f07, ==, 0x0707);  /* cleared on read */
    g_assert_cmphex(rd(q, 0, PSR) & 0x707, ==, 0x007);    /* DLEC 0, LEC 7 */
    /* FD without BRS: DLEC stays 7 */
    rd(q, 1, PSR);
    tx(q, 0, STD(0x125), FDF | DLC(8), 0);
    g_assert_cmphex(rd(q, 1, PSR) & 0x7f07, ==, 0x2700);  /* RFDF, DLEC 7 */
    qtest_quit(q);
}

/*
 * An FD frame at a classic node (FDOE = 0): "leads to the transmission
 * of an error frame" (TRM 12.4.4.3.3.3). The classic node: LEC form error
 * (2), IR.PEA, REC + 1, ECR.CEL + 1 (cleared on read, l.123). The error
 * frame destroys the frame: the sender reads LEC 4 (Bit1Error), TEC + 8,
 * keeps the request and retransmits a frame time later, 32 tries to
 * bus-off (PSR.BO, CCCR.INIT; TXBRP stays). After 128 errors the classic
 * node is error passive (REC 127 with RP) and its error flag recessive:
 * the frame is no longer destroyed (and, with nobody else to acknowledge
 * it, counts as sent only because the case runs with force-ack=on), the
 * classic node still counts the form error; CEL
 * stops at 255 and the next error sets IR.ELO (l.123); a good frame
 * brings REC back to 127, error active (ISO 11898-1 rule h).
 * HW-VERIFY(mcan): a classic node (FDOE = 0) that gets an FD frame reads PSR.LEC = 2 (form error) and its REC goes up by 1; TI: 12.4.4.3.3.3 says only that an error frame is transmitted, silent on the error code and the count; check: send an FD frame from one MCAN to another with CCCR.FDOE = 0 and read its PSR and ECR
 * HW-VERIFY(mcan): the sender of an FD frame that a classic node destroys with its error frame reads PSR.LEC = 4 (Bit1Error), TEC + 8 per try, and goes bus-off after 32 tries if the classic node stays error active; TI: 12.4.4.3.3.3 says only that the classic node transmits an error frame, silent on what the sender reads; check: two MCANs on a bus, receiver with CCCR.FDOE = 0, send one FD frame and read the sender's PSR, ECR and TXBRP
 */
static void test_fd_at_classic(void)
{
    QTestState *q = start("-global m_can.timing=instant "
                          "-global m_can.force-ack=on");
    uint32_t ecr;

    config(q, 0, FDOE);
    config(q, 1, 0);
    wr(q, 1, IE, 0x3fefffff);
    run(q, 0, FDOE);
    run(q, 1, 0);
    tx(q, 0, STD(0x100), FDF | DLC(9), 0);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 0);
    g_assert_cmphex(rd(q, 1, PSR) & 7, ==, 2);
    g_assert_cmphex(rd(q, 1, IR) & IR_PEA, ==, IR_PEA);
    ecr = rd(q, 1, ECR);
    g_assert_cmphex(ecr, ==, 1 << 16 | 1 << 8);         /* CEL 1, REC 1 */
    g_assert_cmphex(rd(q, 1, ECR), ==, 1 << 8);         /* CEL cleared */
    /* the sender: bit error, TEC 8, still pending */
    g_assert_cmphex(rd(q, 0, PSR) & 0xe7, ==, 4);
    g_assert_cmphex(rd(q, 0, ECR), ==, 1 << 16 | 8);
    g_assert_cmphex(rd(q, 0, IR) & IR_PEA, ==, IR_PEA);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 0);
    /* 31 retransmissions: bus-off */
    for (int i = 1; i < 32; i++) {
        qtest_clock_step(q, 1000000);
    }
    g_assert_cmphex(rd(q, 0, PSR) & 0xe0, ==, 0xe0);    /* BO EW EP */
    g_assert_cmphex(rd(q, 0, CCCR) & INIT, ==, INIT);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
    g_assert_cmphex(rd(q, 1, ECR) & 0xffff, ==, 32 << 8);
    /*
     * recovery (INIT cleared: 2.84 ms, 129 x 11 bits of 2 us) and 32 more,
     * twice: REC 96, error warning
     */
    for (int k = 0; k < 2; k++) {
        wr(q, 0, CCCR, FDOE);
        for (int i = 1; i < 32; i++) {
            qtest_clock_step(q, 1000000);
        }
    }
    g_assert_cmphex(rd(q, 1, ECR) & 0xffff, ==, 96 << 8);
    g_assert_cmphex(rd(q, 1, PSR) & 0x60, ==, 0x40);    /* EW */
    g_assert_cmphex(rd(q, 1, IR) & IR_EW, ==, IR_EW);
    /* 32 more: the classic node error passive, the sender bus-off again */
    wr(q, 0, CCCR, FDOE);
    for (int i = 1; i < 32; i++) {
        qtest_clock_step(q, 1000000);
    }
    ecr = rd(q, 1, ECR);
    g_assert_cmphex(ecr & 0xffff, ==, 0x8000 | 127 << 8);   /* RP, REC 127 */
    g_assert_cmphex(rd(q, 1, PSR) & 0x20, ==, 0x20);    /* EP */
    g_assert_cmphex(rd(q, 0, PSR) & 0x80, ==, 0x80);
    /*
     * a passive error flag destroys nothing: the pending frame goes, after
     * the Bus_Off recovery (129 x 11 bits of 2 us, m_can_boff_timer())
     */
    wr(q, 0, CCCR, FDOE);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
    qtest_clock_step(q, 3000000);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 0);
    g_assert_cmphex((rd(q, 1, ECR) >> 16) & 0xff, ==, 1);
    /* CEL to 255, then ELO */
    for (int i = 0; i < 255; i++) {
        tx(q, 0, STD(0x100), FDF | DLC(9), 0);
    }
    g_assert_cmphex(rd(q, 1, IR) & IR_ELO, ==, 0);
    tx(q, 0, STD(0x100), FDF | DLC(9), 0);
    g_assert_cmphex(rd(q, 1, IR) & IR_ELO, ==, IR_ELO);
    g_assert_cmphex((rd(q, 1, ECR) >> 16) & 0xff, ==, 255);
    /* a good classic frame: REC 127, error active again */
    wr(q, 1, IR, 0xffffffff);
    tx(q, 0, STD(0x101), DLC(1), 0);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    g_assert_cmphex(rd(q, 1, ECR) & 0xffff, ==, 127 << 8);
    g_assert_cmphex(rd(q, 1, PSR) & 0x60, ==, 0x40);    /* EW, not EP */
    g_assert_cmphex(rd(q, 1, IR) & IR_EP, ==, IR_EP);
    qtest_quit(q);
}

/*
 * ACK errors (the default; nobody else running): TEC + 8 per try,
 * error warning at 96, passive at 128, then no more (an error passive
 * sender's ACK error, ISO 11898-1 rule c exception 1): 16 tries, a frame
 * time apart (the automatic retransmission); once a receiver runs the
 * frame goes, TEC 127, error active again (IR.EP).
 */
static void test_ack_errors(void)
{
    QTestState *q = start("");

    config(q, 0, 0);
    config(q, 1, 0);
    run(q, 0, 0);
    tx(q, 0, STD(0x123), DLC(4), 0);
    g_assert_cmphex(rd(q, 0, ECR), ==, 1 << 16 | 8);
    g_assert_cmphex(rd(q, 0, PSR) & 0x67, ==, 3);       /* LEC ACK */
    qtest_clock_step(q, 11 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, ECR) & 0xff, ==, 96);
    g_assert_cmphex(rd(q, 0, PSR) & 0x60, ==, 0x40);
    qtest_clock_step(q, 4 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, ECR) & 0xff, ==, 128);
    g_assert_cmphex(rd(q, 0, PSR) & 0x60, ==, 0x60);
    qtest_clock_step(q, 10 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, ECR), ==, 128);            /* CEL read: 0 */
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
    wr(q, 0, IR, 0xffffffff);
    run(q, 1, 0);
    qtest_clock_step(q, FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 0, ECR), ==, 127);
    g_assert_cmphex(rd(q, 0, PSR) & 0x60, ==, 0x40);
    g_assert_cmphex(rd(q, 0, IR) & IR_EP, ==, IR_EP);
    qtest_quit(q);
}

/*
 * TSCV (l.104): TSS = 1 counts TCP + 1 bit times, wraps with IR.TSW; a
 * write resets it. NBTP 1 Mbit/s-ish fast: NBRP 0, NTSEG1 1, NTSEG2 0: 4
 * cclk = 50 ns a bit; TCP 1: 100 ns a tick, the wrap 6553.6 us.
 */
static void test_tsw(void)
{
    QTestState *q = start("-global m_can.timing=instant");

    config(q, 0, 0);
    wr(q, 0, NBTP, 1 << 8 | 0);
    wr(q, 0, TSCC, 1 << 16 | 1);
    wr(q, 0, IE, IR_TSW);
    run(q, 0, 0);
    qtest_clock_step(q, 100 * 1000);
    g_assert_cmpuint(rd(q, 0, TSCV), ==, 1000);
    wr(q, 0, TSCV, 0);                                  /* reset */
    g_assert_cmpuint(rd(q, 0, TSCV), ==, 0);
    qtest_clock_step(q, 6553600 - 100);
    g_assert_cmphex(rd(q, 0, IR) & IR_TSW, ==, 0);
    qtest_clock_step(q, 200);
    g_assert_cmphex(rd(q, 0, IR) & IR_TSW, ==, IR_TSW);
    g_assert_cmpuint(rd(q, 0, TSCV), ==, 1);        /* 6553.7 us: 65537 */
    wr(q, 0, IR, IR_TSW);
    qtest_clock_step(q, 6553600);
    g_assert_cmphex(rd(q, 0, IR) & IR_TSW, ==, IR_TSW);
    /* TSS = 2: the wrapper's counter, a write has no impact */
    wr(q, 0, CCCR, INIT);
    wr(q, 0, CCCR, INIT | CCE);
    wr(q, 0, TSCC, 2);
    run(q, 0, 0);
    qtest_writel(q, SS(0) + 0x04, 0x48);    /* EXT_TS_CNTR_EN, prescaler 0 */
    qtest_clock_step(q, 1000);              /* 125 ticks at 125 MHz */
    wr(q, 0, TSCV, 0);
    g_assert_cmpuint(rd(q, 0, TSCV), ==, 125);
    qtest_quit(q);
}

/*
 * Timeout counter (TRM 12.4.4.3.5, l.107-114), TCP 0, 50 ns bits: TOP 100
 * = 5 us. Continuous: starts with INIT = 0 from TOCV (preset to TOP while
 * CCE is set, also to a TOP written then: the mark below), IR.TOO
 * at 0 and restarted at once; a TOCV write presets it. Rx
 * FIFO 0 controlled: preset while empty, counts from the first element,
 * stays 0 after IR.TOO, preset again when the FIFO is emptied.
 * HW-VERIFY(mcan): a write to TOCC in configuration mode (CCE = 1) presets TOCV to the new TOP at once, so the counter starts from it when INIT is cleared; TI: 12.4.4.3.3.1 says TOC is preset to TOP when CCE is set, 12.4.4.3.5 that an empty FIFO presets it, silent on a TOP written after CCE was set; check: set CCE, write TOCC.TOP = 100h, read TOCV, then clear INIT with ETOC = 1 in continuous mode and read TOCV again
 */
static void test_timeout(void)
{
    QTestState *q = start("-global m_can.timing=instant");

    config(q, 0, 0);
    wr(q, 0, NBTP, 1 << 8 | 0);
    wr(q, 0, TOCC, 100 << 16 | 1);
    g_assert_cmpuint(rd(q, 0, TOCV), ==, 100);      /* CCE set: follows TOP */
    wr(q, 0, CCCR, INIT);
    wr(q, 0, CCCR, INIT | CCE);                     /* preset to 100 */
    g_assert_cmpuint(rd(q, 0, TOCV), ==, 100);
    qtest_clock_step(q, 1000);
    g_assert_cmpuint(rd(q, 0, TOCV), ==, 100);      /* INIT: stopped */
    run(q, 0, 0);
    qtest_clock_step(q, 1000);
    g_assert_cmpuint(rd(q, 0, TOCV), ==, 80);
    wr(q, 0, TOCV, 0);                              /* preset */
    g_assert_cmpuint(rd(q, 0, TOCV), ==, 100);
    qtest_clock_step(q, 4950);
    g_assert_cmphex(rd(q, 0, IR) & IR_TOO, ==, 0);
    qtest_clock_step(q, 50);
    g_assert_cmphex(rd(q, 0, IR) & IR_TOO, ==, IR_TOO);
    g_assert_cmpuint(rd(q, 0, TOCV), ==, 100);      /* restarted */
    qtest_clock_step(q, 2500);
    g_assert_cmpuint(rd(q, 0, TOCV), ==, 50);
    /* controlled by Rx FIFO 0 on main_mcan1 */
    config(q, 1, 0);
    wr(q, 1, NBTP, 1 << 8 | 0);
    wr(q, 1, TOCC, 100 << 16 | 2 << 1 | 1);
    wr(q, 1, CCCR, INIT);
    wr(q, 1, CCCR, INIT | CCE);
    run(q, 1, 0);
    qtest_clock_step(q, 10000);
    g_assert_cmpuint(rd(q, 1, TOCV), ==, 100);      /* FIFO empty */
    wr(q, 1, TOCV, 0);                              /* no effect */
    tx(q, 0, STD(0x100), DLC(1), 0);
    qtest_clock_step(q, 1000);
    g_assert_cmpuint(rd(q, 1, TOCV), ==, 80);
    tx(q, 0, STD(0x100), DLC(1), 0);                /* still counting */
    qtest_clock_step(q, 4000);
    g_assert_cmphex(rd(q, 1, IR) & IR_TOO, ==, IR_TOO);
    qtest_clock_step(q, 5000);
    g_assert_cmpuint(rd(q, 1, TOCV), ==, 0);        /* stays 0 */
    wr(q, 1, RXF0A, 0);
    g_assert_cmpuint(rd(q, 1, TOCV), ==, 0);        /* one element left */
    wr(q, 1, RXF0A, 1);
    g_assert_cmpuint(rd(q, 1, TOCV), ==, 100);      /* empty: preset */
    qtest_quit(q);
}

/*
 * Transmit pause (TRM 12.4.4.3.8.1, CCCR.TXP l.80): two bit times (4 us
 * at 500 kbit/s) after a frame sent: the second of two queued frames
 * leaves 174 + 4 us after the first (174 us without, ti-mcan-test).
 */
static void test_txp(void)
{
    QTestState *q = start("");

    config(q, 0, TXP);
    config(q, 1, 0);
    run(q, 0, TXP);
    run(q, 1, 0);
    tx(q, 0, STD(0x100), DLC(4), 0);
    tx(q, 0, STD(0x101), DLC(4), 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    qtest_clock_step(q, FRAME_4B_NS + 3999);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    qtest_clock_step(q, 1);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 3);
    qtest_quit(q);
}

/*
 * Tx event element as transmitted (TRM Table 12-373): ET 10 in DAR mode,
 * FDF/BRS as sent (FDF ignored with FDOE = 0, Table 12-369); a remote
 * frame with FDF set goes classic even with FDOE (Table 12-372 RTR).
 */
static void test_tx_event(void)
{
    QTestState *q = start("-global m_can.timing=instant");
    uint32_t e1;

    config(q, 0, DAR);
    config(q, 1, 0);
    run(q, 0, DAR);
    run(q, 1, 0);
    tx(q, 0, STD(0x100), 0x5a << 24 | EFC | FDF | BRS | DLC(2), 0);
    e1 = ram(q, 0, TXE_OFF + 4);
    g_assert_cmphex(e1 & 0xfff00000, ==, 0x5a << 24 | 2 << 22);    /* classic */
    g_assert_cmphex((e1 >> 16) & 0xf, ==, 2);
    g_assert_cmphex(rd(q, 0, TXBCF), ==, 0);
    /* FD node, RTR with FDF: a classic remote frame */
    config(q, 0, FDOE | BRSE);
    config(q, 1, FDOE | BRSE);
    run(q, 0, FDOE | BRSE);
    run(q, 1, FDOE | BRSE);
    tx(q, 0, STD(0x200) | RTR, EFC | FDF | BRS | DLC(3), 0);
    g_assert_cmphex(ram(q, 1, RXF0_OFF), ==, STD(0x200) | RTR);
    g_assert_cmphex(ram(q, 1, RXF0_OFF + 4) & 0x003f0000, ==, DLC(3));
    g_assert_cmphex(ram(q, 0, TXE_OFF), ==, STD(0x200) | RTR);
    g_assert_cmphex(ram(q, 0, TXE_OFF + 4) & 0x00f00000, ==, 1 << 22);
    /* a data frame with FDF and BRS: FD with BRS in the event */
    tx(q, 0, STD(0x201), EFC | FDF | BRS | DLC(9), 0);
    g_assert_cmphex(ram(q, 0, TXE_OFF + 8 + 4) & 0x00f00000, ==,
                    1 << 22 | FDF | BRS);
    qtest_quit(q);
}

/*
 * Clock stop (CCCR.CSR l.84): INIT then CSA once the pending requests are
 * done and the bus is idle; CSR cleared: CSA cleared, INIT stays.
 */
static void test_clock_stop(void)
{
    QTestState *q = start("");

    config(q, 0, 0);
    config(q, 1, 0);
    run(q, 0, 0);
    run(q, 1, 0);
    tx(q, 0, STD(0x100), DLC(4), 0);
    tx(q, 0, STD(0x101), DLC(4), 0);    /* waits for the bus */
    wr(q, 0, CCCR, CSR);
    g_assert_cmphex(rd(q, 0, CCCR) & 0x1b, ==, CSR);
    qtest_clock_step(q, FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 3);
    g_assert_cmphex(rd(q, 0, CCCR) & 0x1b, ==, CSR);    /* bus busy */
    qtest_clock_step(q, FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, CCCR) & 0x1b, ==, CSR | CSA | INIT);
    wr(q, 0, CCCR, INIT);
    g_assert_cmphex(rd(q, 0, CCCR) & 0x1b, ==, INIT);
    /* idle: at once */
    run(q, 0, 0);
    wr(q, 0, CCCR, CSR);
    g_assert_cmphex(rd(q, 0, CCCR) & 0x1b, ==, CSR | CSA | INIT);
    qtest_quit(q);
}

/*
 * Transmitter delay compensation (TRM 12.4.4.3.3.4.2, PSR.TDCV l.130):
 * updated by each FD frame sent with DBTP.TDC: the measured delay (0, no
 * transceiver) + TDCO, no earlier than TDCF; cleared when INIT is set.
 */
static void test_tdc(void)
{
    QTestState *q = start("-global m_can.timing=instant");

    config(q, 0, FDOE | BRSE);
    config(q, 1, FDOE | BRSE);
    wr(q, 0, DBTP, 1 << 23 | 0x0a33);
    wr(q, 0, TDCR, 10 << 8 | 5);
    run(q, 0, FDOE | BRSE);
    run(q, 1, FDOE | BRSE);
    tx(q, 0, STD(0x100), DLC(1), 0);                /* classic: none */
    g_assert_cmphex((rd(q, 0, PSR) >> 16) & 0x7f, ==, 0);
    tx(q, 0, STD(0x100), FDF | BRS | DLC(1), 0);
    g_assert_cmphex((rd(q, 0, PSR) >> 16) & 0x7f, ==, 10);
    wr(q, 0, CCCR, INIT);
    g_assert_cmphex((rd(q, 0, PSR) >> 16) & 0x7f, ==, 0);
    wr(q, 0, CCCR, INIT | CCE);
    wr(q, 0, TDCR, 10 << 8 | 20);
    run(q, 0, FDOE | BRSE);
    tx(q, 0, STD(0x100), FDF | DLC(1), 0);
    g_assert_cmphex((rd(q, 0, PSR) >> 16) & 0x7f, ==, 20);
    qtest_quit(q);
}

/*
 * A dedicated Rx Buffer whose New Data flag is set: a filter element that
 * points at that buffer gives no match, and acceptance filtering carries
 * on (TRM 12.4.4.3.7.3).
 */
static void test_rxbuf_ndat(void)
{
    QTestState *q = start("-global m_can.timing=instant");

    config(q, 0, 0);
    config(q, 1, 0);
    wr(q, 1, SIDFC, SIDF_OFF | 2 << 16);
    wr(q, 1, GFC, 0x3f);                            /* reject non-matching */
    qtest_writel(q, MRAM(1) + SIDF_OFF, 7u << 27 | 0x100 << 16 | 5);
    qtest_writel(q, MRAM(1) + SIDF_OFF + 4, 1u << 27 | 0x100 << 16 | 0x100);
    run(q, 0, 0);
    run(q, 1, 0);
    tx(q, 0, STD(0x100), DLC(1), 0x11);
    g_assert_cmphex(rd(q, 1, NDAT1), ==, 1 << 5);
    g_assert_cmphex(rd(q, 1, IR) & IR_DRX, ==, IR_DRX);
    g_assert_cmphex(ram(q, 1, RXB_OFF + 5 * ELEM + 8), ==, 0x11);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 0);
    tx(q, 0, STD(0x100), DLC(1), 0x22);             /* buffer 5 locked */
    g_assert_cmphex(ram(q, 1, RXB_OFF + 5 * ELEM + 8), ==, 0x11);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    g_assert_cmphex(ram(q, 1, RXF0_OFF + 4) >> 24, ==, 1);  /* FIDX 1 */
    g_assert_cmphex(ram(q, 1, RXF0_OFF + 8), ==, 0x22);
    wr(q, 1, NDAT1, 1 << 5);
    tx(q, 0, STD(0x100), DLC(1), 0x33);
    g_assert_cmphex(ram(q, 1, RXB_OFF + 5 * ELEM + 8), ==, 0x33);
    qtest_quit(q);
}

/*
 * IR.ARA (l.150): a reserved register; IR.MRAF: an Rx Handler access past
 * the 4352-word message RAM (a filter list at FLSSA 0xFFF0).
 */
static void test_ara_mraf(void)
{
    QTestState *q = start("-global m_can.timing=instant");

    config(q, 0, 0);
    config(q, 1, 0);
    wr(q, 1, SIDFC, 0xfff0 | 1 << 16);
    run(q, 0, 0);
    run(q, 1, 0);
    g_assert_cmphex(rd(q, 1, IR), ==, 0);
    g_assert_cmphex(rd(q, 1, 0x60), ==, 0);
    g_assert_cmphex(rd(q, 1, IR), ==, IR_ARA);
    wr(q, 1, IR, IR_ARA);
    tx(q, 0, STD(0x100), DLC(1), 0);
    g_assert_cmphex(rd(q, 1, IR) & IR_MRAF, ==, IR_MRAF);
    qtest_quit(q);
}

/*
 * Tx FIFO: cancelling the buffer at the Get Index moves the Get Index to
 * the next pending buffer (TRM 12.4.4.3.8.3); in INIT nothing is sent.
 */
static void test_fifo_cancel(void)
{
    QTestState *q = start("-global m_can.timing=instant");

    config(q, 0, 0);
    wr(q, 0, TXBC, TXB_OFF | 2 << 16 | 4 << 24);    /* 2 dedicated, FIFO 4 */
    wr(q, 0, CCCR, INIT);                           /* CCE 0: TXBAR works */
    for (int i = 0; i < 3; i++) {
        tx(q, 0, STD(0x100 + i), DLC(1), 0);
    }
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0x1c);
    g_assert_cmphex(rd(q, 0, TXFQS), ==, 5 << 16 | 2 << 8 | 1);
    wr(q, 0, TXBCR, 1 << 3);                        /* not the head */
    g_assert_cmphex(rd(q, 0, TXFQS), ==, 5 << 16 | 2 << 8 | 2);
    wr(q, 0, TXBCR, 1 << 2);                        /* the head */
    g_assert_cmphex(rd(q, 0, TXFQS), ==, 5 << 16 | 4 << 8 | 3);
    g_assert_cmphex(rd(q, 0, TXBCF), ==, 0xc);
    wr(q, 0, TXBCR, 1 << 4);                        /* the last: empty */
    g_assert_cmphex(rd(q, 0, TXFQS), ==, 5 << 16 | 5 << 8 | 4);
    qtest_quit(q);
}

/*
 * A request whose transmissions fail (a lone node: ACK errors) stays
 * pending with automatic retransmission (TRM 12.4.4.3.3.7); cancelled
 * (TXBCR), it reads TXBCF without TXBTO (12.4.4.3.8.7) and is tried no
 * more (TEC stays).
 */
static void test_cancel_failed(void)
{
    QTestState *q = start("");
    uint32_t tec;

    config(q, 0, 0);
    run(q, 0, 0);
    g_assert_cmpint(tx(q, 0, STD(0x123), DLC(4), 0), ==, 0);
    g_assert_cmphex(rd(q, 0, PSR) & 7, ==, 3);          /* LEC ACK */
    qtest_clock_step(q, 3 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 0);
    tec = rd(q, 0, ECR) & 0xff;
    g_assert_cmpuint(tec, >=, 16);
    wr(q, 0, TXBCR, 1);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBCF), ==, 1);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 0);
    qtest_clock_step(q, 3 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 0);
    g_assert_cmpuint(rd(q, 0, ECR) & 0xff, ==, tec);
    qtest_quit(q);
}

/*
 * A Tx Handler message RAM access failure (workbook MCAN_CORE_IR[17]
 * MRAF; TRM 12.4.4.3.3.5): IR.MRAF, the transmission aborted, the node
 * switched into Restricted Operation (CCCR.ASM) until the host resets
 * ASM. The model's failure: a Tx buffer past the 4352-word RAM (one
 * dedicated buffer at its last word, 0x43FC: T1 lies beyond it).
 */
static void test_tx_mraf(void)
{
    QTestState *q = start("-global m_can.timing=instant");

    config(q, 0, 0);
    config(q, 1, 0);
    wr(q, 0, TXBC, 0x43fc | 1 << 16);
    run(q, 0, 0);
    run(q, 1, 0);
    qtest_writel(q, MRAM(0) + 0x43fc, STD(0x100));
    wr(q, 0, TXBAR, 1);
    g_assert_cmphex(rd(q, 0, IR) & IR_MRAF, ==, IR_MRAF);
    g_assert_cmphex(rd(q, 0, CCCR) & (ASM | INIT), ==, ASM);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 0);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 0);
    /* ASM reset by the host: the Tx Handler tries again, fails again */
    wr(q, 0, IR, IR_MRAF);
    wr(q, 0, CCCR, 0);
    g_assert_cmphex(rd(q, 0, IR) & IR_MRAF, ==, IR_MRAF);
    g_assert_cmphex(rd(q, 0, CCCR) & ASM, ==, ASM);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 0);
    qtest_quit(q);
}

/*
 * PSR.ACT (l.137): 11 transmitter on the sender, 10 receiver on the
 * receiver for the frame's bus time (timing=bitrate), then 01 idle.
 */
static void test_act(void)
{
    QTestState *q = start("");

    config(q, 0, 0);
    config(q, 1, 0);
    run(q, 0, 0);
    run(q, 1, 0);
    g_assert_cmphex((rd(q, 0, PSR) >> 3) & 3, ==, 1);
    tx(q, 0, STD(0x100), DLC(4), 0);
    g_assert_cmphex((rd(q, 0, PSR) >> 3) & 3, ==, 3);
    g_assert_cmphex((rd(q, 1, PSR) >> 3) & 3, ==, 2);
    qtest_clock_step(q, FRAME_4B_NS);
    g_assert_cmphex((rd(q, 0, PSR) >> 3) & 3, ==, 1);
    g_assert_cmphex((rd(q, 1, PSR) >> 3) & 3, ==, 1);
    qtest_quit(q);
}

/* RWD (l.72): WDV = WDC, the message RAM answering at once */
static void test_rwd(void)
{
    QTestState *q = start("");

    config(q, 0, 0);
    wr(q, 0, RWD, 0x55);
    g_assert_cmphex(rd(q, 0, RWD), ==, 0x5555);
    qtest_quit(q);
}

/*
 * A FIFO of size zero: storing into an Rx FIFO 1 configured with no
 * elements sets IR.RF1L as well (sheet 155 IR[7]), RXF1S.RF1L its copy;
 * storing into a Tx Event FIFO with no elements sets IR.TEFL as well
 * (IR[15]).
 */
static void test_fifo_size0(void)
{
    QTestState *q = start("-global m_can.timing=instant");

    config(q, 0, 0);
    wr(q, 0, TXEFC, TXE_OFF);               /* EFS 0 */
    config(q, 1, 0);
    wr(q, 1, RXF1C, RXF1_OFF);              /* F1S 0 */
    wr(q, 1, GFC, 1 << 4);                  /* ANFS: non-matching to FIFO 1 */
    run(q, 0, 0);
    run(q, 1, 0);
    tx(q, 0, STD(0x100), DLC(1) | EFC, 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmphex(rd(q, 0, IR) & (1u << 15), ==, 1u << 15);   /* TEFL */
    g_assert_cmphex(rd(q, 0, TXEFS), ==, 1 << 25);
    g_assert_cmphex(rd(q, 1, IR) & 0xf0, ==, 0x80);             /* RF1L */
    g_assert_cmphex(rd(q, 1, RXF1S), ==, 1 << 25);
    g_assert_cmphex(rd(q, 1, RXF0S), ==, 0);
    qtest_quit(q);
}

/*
 * A classic frame's DLC 9-15: 8 data bytes, the DLC stored as received
 * (TRM Table 12-371 R1.DLC "9h-Fh = CAN: received frame has 8 data bytes").
 */
static void test_classic_dlc(void)
{
    QTestState *q = start("-global m_can.timing=instant");

    config(q, 0, 0);
    config(q, 1, 0);
    run(q, 0, 0);
    run(q, 1, 0);
    tx(q, 0, STD(0x100), DLC(12), 0x44332211);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    g_assert_cmphex(ram(q, 1, RXF0_OFF + 4) & 0x00ff0000, ==, DLC(12));
    g_assert_cmphex(ram(q, 1, RXF0_OFF + 8), ==, 0x44332211);
    tx(q, 0, STD(0x101) | RTR, DLC(15), 0);
    g_assert_cmphex(ram(q, 1, RXF0_OFF + ELEM), ==, STD(0x101) | RTR);
    g_assert_cmphex(ram(q, 1, RXF0_OFF + ELEM + 4) & 0x00ff0000, ==, DLC(15));
    qtest_quit(q);
}

/*
 * Who acknowledges. Bus Monitoring Mode: the ACK bit "is
 * rerouted internally", the bus stays recessive (TRM 12.4.4.3.3.6): the
 * node receives, the sender reads an ACK error. Internal loopback: "RX
 * pin is disconnected" (12.4.4.3.3.9.1): nothing received from the bus.
 * Restricted operation: receives and acknowledges, sends nothing; its
 * request goes out once ASM is cleared (12.4.4.3.3.5).
 * HW-VERIFY(mcan): in Restricted Operation Mode (CCCR.ASM = 1, no loopback) a TXBAR request is neither sent nor cancelled: its MCAN_TXBRP bit stays set, and the frame goes out by itself once ASM is cleared, without a new TXBAR write (the model holds the request and sends it only at its next TX scan); TI: TRM SPRUJ52E 12.4.4.3.3.5 says only that a node in Restricted Operation sends no data and remote frames; silent on what happens to a pending request and on when it is sent after ASM is reset; check: MCU_MCAN0 (wrapper 0x40520000, core 0x40528000; under Linux keep can0 up so its clocks stay on, and restart the interface afterwards) on a bus with a second node and `candump` there: in configuration mode (CCCR 0x40528018 = 0x3) set ASM (CCCR = 0x7), leave it (CCCR = 0x4), write a TX buffer and TXBAR 0x405280D0 = 0x1, read TXBRP 0x405280CC (bit 0 set, nothing on the bus), then CCCR = 0x1, 0x3, 0x0 (ASM cleared): the reading is right if the frame appears on the bus and TXBTO 0x405280D8 bit 0 sets without another TXBAR write
 */
static void test_modes_ack(void)
{
    QTestState *q = start("-global m_can.timing=instant");

    /* bus monitoring */
    config(q, 0, 0);
    config(q, 1, 0x20);
    run(q, 0, 0);
    run(q, 1, 0x20);
    tx(q, 0, STD(0x100), DLC(1), 0);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    g_assert_cmphex(rd(q, 0, PSR) & 7, ==, 3);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
    /* internal loopback */
    config(q, 0, 0);
    config(q, 1, 0xa0);
    wr(q, 1, TEST, 0x10);
    run(q, 0, 0);
    run(q, 1, 0xa0);
    tx(q, 0, STD(0x101), DLC(1), 0);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 0);
    g_assert_cmphex(rd(q, 0, PSR) & 7, ==, 3);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
    /* restricted operation */
    config(q, 0, 0);
    config(q, 1, 0x4);
    run(q, 0, 0);
    run(q, 1, 0x4);
    tx(q, 0, STD(0x102), DLC(1), 0);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);            /* acknowledged */
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    wr(q, 0, RXF0A, 0);
    tx(q, 1, STD(0x103), DLC(1), 0);
    qtest_clock_step(q, 10 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 1, TXBRP), ==, 1);
    g_assert_cmphex(rd(q, 0, RXF0S) & 0x7f, ==, 0);
    wr(q, 1, CCCR, 0);
    g_assert_cmphex(rd(q, 1, CCCR) & 0x5, ==, 0);
    g_assert_cmphex(rd(q, 1, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 1, TXBTO), ==, 1);
    g_assert_cmphex(rd(q, 0, RXF0S) & 0x7f, ==, 1);
    qtest_quit(q);
}

/*
 * TSS = 2: the wrapper's external counter is the timestamp, and its wrap
 * sets IR.TSW too (sheet 155 TSCV). ICLK 125 MHz, prescaler 1: 65536
 * ticks = 524.288 us.
 * HW-VERIFY(mcan): with TSCC.TSS = 2 (external timestamp counter) a rollover of the wrapper's 16-bit counter sets MCAN_IR.TSW (bit 16) in the core as well as MCANSS_IRS bit 0 (the model sets only MCANSS_IRS); TI: TRM SPRUJ52E 12.4.4.3.4 says IR.TSW is set when the timestamp counter wraps around, 12.4.4.3.4.1 describes the external counter's own rollover interrupt; neither says whether the external rollover reaches IR.TSW (the test writer's reading, marked not certain); check: MCU_MCAN0 (wrapper 0x40520000, core 0x40528000; under Linux keep can0 up so its clocks stay on, and restart the interface afterwards): in configuration mode (CCCR 0x40528018 = 0x1 then 0x3) write TSCC 0x40528020 = 0x2, CCCR = 0x0, clear IR 0x40528050 = 0x00010000, wrapper PRESCALER 0x40520024 = 0x1, CTRL 0x40520004 = 0x48 (EXT_TS_CNTR_EN), wait 1 ms (a rollover every 524 us at 125 MHz), read IR: the reading is right if bit 16 is set
 */
static void test_ext_tsw(void)
{
    QTestState *q = start("-global m_can.timing=instant");

    config(q, 0, 0);
    wr(q, 0, TSCC, 2);
    run(q, 0, 0);
    qtest_writel(q, SS(0) + 0x04, 0x48);    /* EXT_TS_CNTR_EN */
    qtest_clock_step(q, 500000);
    g_assert_cmphex(rd(q, 0, IR) & IR_TSW, ==, 0);
    qtest_clock_step(q, 30000);
    g_assert_cmphex(rd(q, 0, IR) & IR_TSW, ==, IR_TSW);
    g_assert_cmphex(qtest_readl(q, SS(0) + 0x10), ==, 1);   /* MCANSS_IRS */
    /* TSS = 0: the external wrap is not the core's */
    wr(q, 0, CCCR, INIT);
    wr(q, 0, CCCR, INIT | CCE);
    wr(q, 0, TSCC, 0);
    wr(q, 0, IR, IR_TSW);
    run(q, 0, 0);
    qtest_clock_step(q, 530000);
    g_assert_cmphex(rd(q, 0, IR) & IR_TSW, ==, 0);
    qtest_quit(q);
}

/*
 * TEST.TX = 2: a constant dominant level on the TX pin (sheet 155 TEST),
 * which holds the bus dominant. The other node: a stuff error (LEC 1),
 * IR.PEA, REC at the error passive level, PSR.ACT synchronizing; its Tx
 * request stays pending, no bus-off. The dominant node's TEST.RX reads 0.
 * Let go: the frame goes.
 * HW-VERIFY(mcan): while another node drives the bus dominant (TEST.TX = 2) an active node reads PSR.LEC = 1 (stuff error), IR.PEA, its REC at the error passive level (ECR.RP = 1, PSR.EP = 1), keeps its Tx requests pending and does not go bus-off; TI: 12.4.4.3.3.9 says only that the TX pin can drive a constant dominant value and that this interferes with all CAN protocol functions, silent on what the other nodes read; check: two MCANs on a bus, set CCCR.TEST and TEST.TX = 2 on one, request a frame on the other, read its PSR, ECR, IR and TXBRP after 10 ms
 */
static void test_tx_dominant(void)
{
    /* force-ack: the frame let go at the end has no running receiver */
    QTestState *q = start("-global m_can.timing=instant "
                          "-global m_can.force-ack=on");

    config(q, 0, 0);
    run(q, 0, 0);
    config(q, 1, 0x80);
    wr(q, 1, TEST, 2 << 5);
    run(q, 1, 0x80);            /* INIT 0: the pin goes dominant (M3) */
    g_assert_cmphex(rd(q, 1, TEST), ==, 2 << 5);        /* RX 0 */
    g_assert_cmphex(rd(q, 0, PSR) & 0xff, ==, 0x61);    /* EP EW, ACT 0, LEC 1 */
    g_assert_cmphex(rd(q, 0, ECR), ==, 1 << 16 | 0x8000 | 127 << 8);
    g_assert_cmphex(rd(q, 0, IR) & (IR_PEA | IR_EP | IR_EW), ==,
                    IR_PEA | IR_EP | IR_EW);
    tx(q, 0, STD(0x100), DLC(1), 0);
    qtest_clock_step(q, 10000000);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1);
    g_assert_cmphex(rd(q, 0, PSR) & 0x80, ==, 0);       /* no bus-off */
    g_assert_cmphex(rd(q, 0, CCCR) & INIT, ==, 0);
    wr(q, 1, TEST, 0);
    g_assert_cmphex(rd(q, 1, TEST), ==, 0x80);          /* RX recessive */
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    g_assert_cmphex((rd(q, 0, PSR) >> 3) & 3, ==, 1);   /* idle */
    qtest_quit(q);
}

/*
 * TRM 12.4.4.3.3.1: while CCCR.INIT is set the TX pin is recessive, also
 * with TEST.TX = 2 (dominant): the other node sees an idle bus and its
 * frame goes; clearing INIT drives the pin dominant (the other node's
 * errors as in tx-dominant); INIT set again by the hardware (clock stop,
 * CCCR.CSR, TRM 12.4.4.3.3.8) makes the pin recessive again.
 * The HW-VERIFY on which wins, INIT or TEST.TX: m_can_tx_pin_dominant().
 */
static void test_tx_dominant_init(void)
{
    QTestState *q = start("-global m_can.timing=instant "
                          "-global m_can.force-ack=on");

    config(q, 0, 0);
    run(q, 0, 0);
    config(q, 1, 0x80);
    wr(q, 1, TEST, 2 << 5);
    g_assert_cmphex(rd(q, 1, TEST), ==, 0x80 | 2 << 5);  /* RX recessive */
    g_assert_cmphex(rd(q, 0, ECR), ==, 0);
    g_assert_cmphex(rd(q, 0, IR) & (IR_PEA | IR_EP | IR_EW), ==, 0);
    tx(q, 0, STD(0x100), DLC(1), 0);
    qtest_clock_step(q, 10000000);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);

    run(q, 1, 0x80);                                    /* INIT 0 */
    g_assert_cmphex(rd(q, 1, TEST), ==, 2 << 5);        /* RX dominant */
    g_assert_cmphex(rd(q, 0, IR) & IR_PEA, ==, IR_PEA);
    g_assert_cmphex(rd(q, 0, ECR) & 0x8000, ==, 0x8000);

    wr(q, 1, CCCR, 0x80 | CSR);         /* clock stop: INIT and CSA set */
    g_assert_cmphex(rd(q, 1, CCCR) & INIT, ==, INIT);
    g_assert_cmphex(rd(q, 1, TEST), ==, 0x80 | 2 << 5);  /* recessive */
    tx(q, 0, STD(0x101), DLC(1), 0);
    qtest_clock_step(q, 10000000);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 0, TXBTO) & 2, ==, 2);
    qtest_quit(q);
}

/*
 * QEMU-only back-pressure (m_can.c m_can_rx_room(), opt-in property
 * rx-hold=on; not hardware: on a board, and by default, a full Rx FIFO in
 * blocking mode rejects the frame with RFnL, TRM 12.4.4.3.7.2.1). A flood of
 * frames, more than the receiver's Rx FIFO holds, from main_mcan0's Tx
 * FIFO to main_mcan1, whose reader takes one element per `every` frame
 * times. Returns the frames received, each checked in order (data word =
 * its number); *lost: RF0L seen.
 */
#define FLOOD_N     100
#define RXF_SMALL   4

static unsigned flood(QTestState *q, unsigned every, bool *lost)
{
    unsigned sent = 0, got = 0, next = 0;

    *lost = false;
    for (unsigned it = 0; it < 40 * FLOOD_N * every; it++) {
        uint32_t st;

        while (sent < FLOOD_N && (rd(q, 0, TXFQS) & 0x3f)) {
            tx(q, 0, STD(0x100), DLC(4), sent++);
        }
        qtest_clock_step(q, FRAME_4B_NS);
        st = rd(q, 1, RXF0S);
        if (st & (1u << 25)) {
            *lost = true;
        }
        if (it % every == 0 && (st & 0x7f)) {
            unsigned gi = (st >> 8) & 0x3f;
            uint32_t d = ram(q, 1, RXF0_OFF + gi * ELEM + 8);

            /* in order: never older than the last, gaps only if lost */
            g_assert_cmpuint(d, >=, next);
            if (!*lost) {
                g_assert_cmpuint(d, ==, next);
            }
            next = d + 1;
            got++;
            wr(q, 1, RXF0A, gi);
        }
        if (sent == FLOOD_N && !rd(q, 0, TXBRP) && !(st & 0x7f)) {
            break;
        }
    }
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    return got;
}

static void flood_setup(QTestState *q, uint32_t rxf0c_extra)
{
    config(q, 0, 0);
    config(q, 1, 0);
    wr(q, 1, RXF0C, rxf0c_extra | RXF0_OFF | RXF_SMALL << 16);
    run(q, 0, 0);
    run(q, 1, 0);
}

static void test_backpressure(void)
{
    static const char *const timing[] = { "bitrate", "instant" };

    for (int t = 0; t < 2; t++) {
        g_autofree char *opt = g_strdup_printf("-global m_can.rx-hold=on "
                                               "-global m_can.timing=%s",
                                               timing[t]);
        QTestState *q = start(opt);
        bool lost;

        flood_setup(q, 0);
        g_assert_cmpuint(flood(q, 8, &lost), ==, FLOOD_N);
        g_assert_false(lost);
        g_assert_cmphex(rd(q, 1, IR) & (1u << 3), ==, 0);   /* no RF0L */
        /* no error counted on either side, and no ACK errors */
        g_assert_cmphex(rd(q, 0, ECR) & 0xffff, ==, 0);
        g_assert_cmphex(rd(q, 1, ECR) & 0xffff, ==, 0);
        g_assert_cmphex(rd(q, 0, TXBTO), !=, 0);
        qtest_quit(q);
    }
}

/* the default (rx-hold off): the board's behaviour, the flood loses frames */
static void test_rx_hold_off(void)
{
    QTestState *q = start("");
    bool lost;
    unsigned got;

    flood_setup(q, 0);
    got = flood(q, 8, &lost);
    g_assert_true(lost);
    g_assert_cmpuint(got, <, FLOOD_N);
    g_assert_cmphex(rd(q, 1, IR) & (1u << 3), ==, 1u << 3);  /* RF0L */
    qtest_quit(q);
}

/* overwrite mode (RXF0C.F0OM = 1) always stores: never held, oldest go */
static void test_backpressure_overwrite(void)
{
    QTestState *q = start("-global m_can.rx-hold=on");

    flood_setup(q, 1u << 31);
    for (unsigned i = 0; i < 10; i++) {
        tx(q, 0, STD(0x100), DLC(4), i);
        qtest_clock_step(q, FRAME_4B_NS);
    }
    qtest_clock_step(q, 10 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, RXF_SMALL);
    /* the newest four: 6..9, the oldest at the get index */
    g_assert_cmphex(ram(q, 1, RXF0_OFF +
                        ((rd(q, 1, RXF0S) >> 8) & 0x3f) * ELEM + 8), ==, 6);
    g_assert_cmphex(rd(q, 1, IR) & (1u << 3), ==, 0);
    qtest_quit(q);
}

/*
 * What holds and what doesn't: a frame the receiver's filters reject is
 * sent while its FIFO is full; a frame for the full FIFO is held (TXBRP
 * set, no ACK error) until the FIFO is read; a receiver that goes to
 * INIT holds nothing (the frame goes on the bus, unacknowledged); an Rx
 * Buffer locked by NDAT with nothing behind it holds its frame until NDAT
 * is cleared.
 */
static void test_backpressure_cases(void)
{
    QTestState *q = start("-global m_can.rx-hold=on");
    int b;

    config(q, 0, 0);
    config(q, 1, 0);
    wr(q, 1, RXF0C, RXF0_OFF | 2 << 16);
    wr(q, 1, SIDFC, SIDF_OFF | 2 << 16);
    wr(q, 1, GFC, 0x3f);                            /* reject non-matching */
    qtest_writel(q, MRAM(1) + SIDF_OFF, 1u << 27 | 0x100 << 16 | 0x100);
    qtest_writel(q, MRAM(1) + SIDF_OFF + 4, 7u << 27 | 0x300 << 16 | 5);
    run(q, 0, 0);
    run(q, 1, 0);
    tx(q, 0, STD(0x100), DLC(1), 1);
    tx(q, 0, STD(0x100), DLC(1), 2);
    qtest_clock_step(q, 4 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 2);  /* full */
    /* rejected by the filters: not held */
    b = tx(q, 0, STD(0x200), DLC(1), 3);
    qtest_clock_step(q, 2 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBRP) & (1u << b), ==, 0);
    /* for the full FIFO: held, no error, no loss */
    b = tx(q, 0, STD(0x100), DLC(1), 4);
    qtest_clock_step(q, 20 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1u << b);
    g_assert_cmphex(rd(q, 0, ECR) & 0xff, ==, 0);
    g_assert_cmphex(rd(q, 0, PSR) & 7, !=, 3);       /* no ACK error */
    g_assert_cmphex(rd(q, 1, RXF0S) & (1u << 25), ==, 0);
    wr(q, 1, RXF0A, (rd(q, 1, RXF0S) >> 8) & 0x3f);  /* read one */
    qtest_clock_step(q, 2 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 2);
    /*
     * Held again; the receiver goes to INIT and holds nothing: the frame
     * goes on the bus, where nobody acknowledges it now (ACK errors, TEC
     * up); back in Normal operation with its FIFO still full it holds the
     * frame again (TEC stays), and one read lets it in.
     */
    b = tx(q, 0, STD(0x100), DLC(1), 5);
    qtest_clock_step(q, 4 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1u << b);
    wr(q, 1, CCCR, INIT);
    qtest_clock_step(q, 4 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1u << b);
    g_assert_cmpuint(rd(q, 0, ECR) & 0xff, >=, 8);
    wr(q, 1, CCCR, 0);
    qtest_clock_step(q, 2 * FRAME_4B_NS);
    {
        uint32_t tec = rd(q, 0, ECR) & 0xff;

        qtest_clock_step(q, 10 * FRAME_4B_NS);
        g_assert_cmpuint(rd(q, 0, ECR) & 0xff, ==, tec);
        g_assert_cmphex(rd(q, 0, TXBRP), ==, 1u << b);
    }
    wr(q, 1, RXF0A, (rd(q, 1, RXF0S) >> 8) & 0x3f);
    qtest_clock_step(q, 2 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 1, RXF0S) & (1u << 25), ==, 0);
    /* NDAT: buffer 5 locked, frame 0x300 has nowhere else to go: held */
    tx(q, 0, STD(0x300), DLC(1), 6);
    qtest_clock_step(q, 2 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 1, NDAT1), ==, 1 << 5);
    b = tx(q, 0, STD(0x300), DLC(1), 7);
    qtest_clock_step(q, 10 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1u << b);
    g_assert_cmphex(ram(q, 1, RXB_OFF + 5 * ELEM + 8), ==, 6);
    wr(q, 1, NDAT1, 1 << 5);
    qtest_clock_step(q, 2 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 1, NDAT1), ==, 1 << 5);
    g_assert_cmphex(ram(q, 1, RXB_OFF + 5 * ELEM + 8), ==, 7);
    qtest_quit(q);
}

/*
 * rx-hold-max-ms: a frame held that long is sent anyway and the full
 * receiver loses it (RF0L), so two guests can't stall each other for good.
 * A third node on the bus with room: nothing is held, the full one loses.
 */
static void test_backpressure_limits(void)
{
    QTestState *q = start("-global m_can.rx-hold=on "
                          "-global m_can.rx-hold-max-ms=5");
    int b;

    flood_setup(q, 0);
    for (unsigned i = 0; i < RXF_SMALL; i++) {
        tx(q, 0, STD(0x100), DLC(1), i);
    }
    qtest_clock_step(q, 10 * FRAME_4B_NS);
    b = tx(q, 0, STD(0x100), DLC(1), 9);
    qtest_clock_step(q, 2000000);                    /* 2 ms: held */
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1u << b);
    qtest_clock_step(q, 5000000);                    /* past 5 ms: sent */
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 1, RXF0S) & (1u << 25), ==, 1u << 25);
    qtest_quit(q);

    q = qtest_initf("-object can-bus,id=canbus -machine j784s4-evm,"
                    "mcan-main0-bus=canbus,mcan-main1-bus=canbus,"
                    "mcan-main2-bus=canbus -global m_can.rx-hold=on");
    flood_setup(q, 0);
    config(q, 2, 0);
    run(q, 2, 0);
    for (unsigned i = 0; i <= RXF_SMALL; i++) {
        tx(q, 0, STD(0x100), DLC(1), i);
        qtest_clock_step(q, 2 * FRAME_4B_NS);
    }
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    g_assert_cmphex(rd(q, 2, RXF0S) & 0x7f, ==, RXF_SMALL + 1);
    g_assert_cmphex(rd(q, 1, RXF0S) & (1u << 25), ==, 1u << 25);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mcan-func/psr", test_psr);
    qtest_add_func("/j784s4-mcan-func/fd-at-classic", test_fd_at_classic);
    qtest_add_func("/j784s4-mcan-func/ack-errors", test_ack_errors);
    qtest_add_func("/j784s4-mcan-func/tsw", test_tsw);
    qtest_add_func("/j784s4-mcan-func/timeout", test_timeout);
    qtest_add_func("/j784s4-mcan-func/txp", test_txp);
    qtest_add_func("/j784s4-mcan-func/tx-event", test_tx_event);
    qtest_add_func("/j784s4-mcan-func/clock-stop", test_clock_stop);
    qtest_add_func("/j784s4-mcan-func/tdc", test_tdc);
    qtest_add_func("/j784s4-mcan-func/rxbuf-ndat", test_rxbuf_ndat);
    qtest_add_func("/j784s4-mcan-func/ara-mraf", test_ara_mraf);
    qtest_add_func("/j784s4-mcan-func/fifo-cancel", test_fifo_cancel);
    qtest_add_func("/j784s4-mcan-func/cancel-failed", test_cancel_failed);
    qtest_add_func("/j784s4-mcan-func/tx-mraf", test_tx_mraf);
    qtest_add_func("/j784s4-mcan-func/act", test_act);
    qtest_add_func("/j784s4-mcan-func/rwd", test_rwd);
    qtest_add_func("/j784s4-mcan-func/fifo-size0", test_fifo_size0);
    qtest_add_func("/j784s4-mcan-func/classic-dlc", test_classic_dlc);
    qtest_add_func("/j784s4-mcan-func/modes-ack", test_modes_ack);
    qtest_add_func("/j784s4-mcan-func/ext-tsw", test_ext_tsw);
    qtest_add_func("/j784s4-mcan-func/tx-dominant", test_tx_dominant);
    qtest_add_func("/j784s4-mcan-func/tx-dominant-init",
                   test_tx_dominant_init);
    qtest_add_func("/j784s4-mcan-func/backpressure", test_backpressure);
    qtest_add_func("/j784s4-mcan-func/rx-hold-off", test_rx_hold_off);
    qtest_add_func("/j784s4-mcan-func/backpressure-overwrite",
                   test_backpressure_overwrite);
    qtest_add_func("/j784s4-mcan-func/backpressure-cases",
                   test_backpressure_cases);
    qtest_add_func("/j784s4-mcan-func/backpressure-limits",
                   test_backpressure_limits);
    return g_test_run();
}
