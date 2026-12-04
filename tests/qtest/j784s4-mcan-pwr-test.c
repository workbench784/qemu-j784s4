/*
 * QTests of the J784S4 MCAN power down handshakes (TRM SPRUJ52E
 * 12.4.4.3.3.8 and its subsections): the clock stop request from the
 * PSC and its acknowledge, the automatic wakeup (MCANSS_CTRL AUTOWAKEUP,
 * WAKEUPREQEN), the wakeup request on a dominant RX, the debug suspend
 * (MCANSS_CTRL.DBGSUSP_FREE) with the read auto-clear disabled.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The SoC drives none of the wrapper's power down lines (its PSC model has
 * no clock stop handshake, QEMU no debug suspend signal), so the cases
 * drive the inputs "clkstop-req" and "dbg-suspend" of main_mcan0 through
 * qtest and watch its outputs "clkstop-ack" and "wakeup-req". main_mcan0
 * and main_mcan1 share one can-bus.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MCAN0   "/machine/soc/main-mcan0"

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

#define SS_CTRL 0x04

#define TEST    0x10
#define CCCR    0x18
#define NBTP    0x1c
#define ECR     0x40
#define PSR     0x44
#define SIDFC   0x84
#define XIDFC   0x88
#define RXF0C   0xa0
#define RXF0S   0xa4
#define RXF1C   0xb0
#define RXBC    0xac
#define RXESC   0xbc
#define TXBC    0xc0
#define TXFQS   0xc4
#define TXESC   0xc8
#define TXBRP   0xcc
#define TXBAR   0xd0
#define TXBCR   0xd4
#define TXBTO   0xd8
#define TXEFC   0xf0

#define INIT    0x1
#define CCE     0x2
#define CSA     0x8
#define CSR     0x10
#define CCCR_PWR (CSR | CSA | CCE | INIT)
#define CCCR_TEST 0x80
#define TEST_TX_DOM 0x40
#define TEST_RX  0x80

/* MCANSS_CTRL (workbook sheet 155): 5 AUTOWAKEUP, 4 WAKEUPREQEN, 3 FREE */
#define AUTOWAKEUP  0x20
#define WAKEUPREQEN 0x10
#define DBGSUSP_FREE 0x08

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

#define STD(id)     ((uint32_t)(id) << 18)
#define DLC(n)      ((uint32_t)(n) << 16)

static QTestState *start(void)
{
    return qtest_init("-object can-bus,id=canbus "
                      "-machine j784s4-evm,mcan-main0-bus=canbus,"
                      "mcan-main1-bus=canbus");
}

static uint32_t rd(QTestState *q, int n, uint32_t off)
{
    return qtest_readl(q, CORE(n) + off);
}

static void wr(QTestState *q, int n, uint32_t off, uint32_t v)
{
    qtest_writel(q, CORE(n) + off, v);
}

static void ss_wr(QTestState *q, int n, uint32_t off, uint32_t v)
{
    qtest_writel(q, SS(n) + off, v);
}

static void config(QTestState *q, int n)
{
    wr(q, n, CCCR, INIT);
    wr(q, n, CCCR, INIT | CCE);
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

/* both nodes configured and running (INIT cleared) */
static QTestState *start_running(void)
{
    QTestState *q = start();

    config(q, 0);
    config(q, 1);
    wr(q, 0, CCCR, 0);
    wr(q, 1, CCCR, 0);
    return q;
}

static void tx(QTestState *q, int n, uint32_t id)
{
    int put = (rd(q, n, TXFQS) >> 16) & 0x1f;
    uint64_t a = MRAM(n) + TXB_OFF + put * ELEM;

    qtest_writel(q, a, STD(id));
    qtest_writel(q, a + 4, DLC(4));
    qtest_writel(q, a + 8, 0);
    wr(q, n, TXBAR, 1u << put);
}

static void psc_req(QTestState *q, int level)
{
    qtest_set_irq_in(q, MCAN0, "clkstop-req", 0, level);
}

static void dbg_suspend(QTestState *q, int level)
{
    qtest_set_irq_in(q, MCAN0, "dbg-suspend", 0, level);
}

/*
 * The PSC's clock stop request (TRM 12.4.4.3.3.8, 12.4.4.3.3.8.1,
 * graceful): CSR reads 1 while it is active; INIT once the pending Tx
 * requests are done and the bus is idle, then the acknowledge (not CSA,
 * which is the software source's); the core stays idle (INIT cannot be
 * cleared); the request removed: the acknowledge drops, INIT stays until
 * software clears it (no AUTOWAKEUP).
 */
static void test_psc_handshake(void)
{
    QTestState *q = start_running();

    qtest_irq_intercept_out_named(q, MCAN0, "clkstop-ack");
    tx(q, 0, 0x100);
    tx(q, 0, 0x101);                    /* waits for the bus */
    psc_req(q, 1);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, CSR);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_clock_step(q, FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 3);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, CSR);    /* bus busy */
    g_assert_false(qtest_get_irq(q, 0));
    qtest_clock_step(q, FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, CSR | INIT);
    g_assert_true(qtest_get_irq(q, 0));
    /* stays idle while stopped; the registers stay accessible */
    wr(q, 0, CCCR, 0);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, CSR | INIT);
    tx(q, 0, 0x102);
    qtest_clock_step(q, 4 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 1u << 2);
    /* removed: acknowledge low, CSR 0, INIT kept */
    psc_req(q, 0);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, INIT);
    qtest_clock_step(q, 4 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, INIT);
    /* software restarts: the pending frame goes out */
    wr(q, 0, CCCR, 0);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, 0);
    qtest_clock_step(q, 2 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 7);
    /* an idle node is acknowledged at once */
    psc_req(q, 1);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, CSR | INIT);
    g_assert_true(qtest_get_irq(q, 0));
    psc_req(q, 0);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/*
 * Automatic wakeup (TRM 12.4.4.3.3.8.1, 12.4.4.3.3.8.3): with AUTOWAKEUP
 * and WAKEUPREQEN the wrapper clears INIT once the request is removed and
 * the acknowledge drops; with AUTOWAKEUP alone (the model's reading, a
 * HW-VERIFY in ti-mcanss.c) or neither, INIT stays.
 */
static void test_autowakeup(void)
{
    static const struct {
        uint32_t ctrl;
        uint32_t cccr_after;
    } cases[] = {
        { DBGSUSP_FREE | AUTOWAKEUP | WAKEUPREQEN, 0 },
        { DBGSUSP_FREE | AUTOWAKEUP, INIT },
        { DBGSUSP_FREE | WAKEUPREQEN, INIT },
        { DBGSUSP_FREE, INIT },
    };

    for (int i = 0; i < ARRAY_SIZE(cases); i++) {
        QTestState *q = start_running();

        ss_wr(q, 0, SS_CTRL, cases[i].ctrl);
        psc_req(q, 1);
        g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, CSR | INIT);
        psc_req(q, 0);
        g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, cases[i].cccr_after);
        /* a woken node sends again */
        if (!cases[i].cccr_after) {
            tx(q, 0, 0x200);
            qtest_clock_step(q, 2 * FRAME_4B_NS);
            g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
            g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);
        }
        qtest_quit(q);
    }
}

/*
 * Wakeup request (TRM 12.4.4.3.3.8.3): with WAKEUPREQEN a dominant RX (a
 * frame from another node) while the clock is stopped raises it; it drops
 * when the request is removed and the acknowledge drops. Not raised
 * without WAKEUPREQEN, nor while the node runs (the model's reading).
 */
static void test_wakeup_req(void)
{
    QTestState *q = start_running();

    qtest_irq_intercept_out_named(q, MCAN0, "wakeup-req");
    ss_wr(q, 0, SS_CTRL, DBGSUSP_FREE | WAKEUPREQEN);
    /* running: a frame is received, no wakeup request */
    tx(q, 1, 0x300);
    qtest_clock_step(q, 2 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, RXF0S) & 0x7f, ==, 1);
    g_assert_false(qtest_get_irq(q, 0));
    /* stopped: the next frame raises it and is not received */
    psc_req(q, 1);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, CSR | INIT);
    g_assert_false(qtest_get_irq(q, 0));
    tx(q, 1, 0x301);
    qtest_clock_step(q, FRAME_4B_NS / 2);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmphex(rd(q, 0, RXF0S) & 0x7f, ==, 1);
    /* stays raised until the request is removed */
    qtest_clock_step(q, 4 * FRAME_4B_NS);
    g_assert_true(qtest_get_irq(q, 0));
    psc_req(q, 0);
    g_assert_false(qtest_get_irq(q, 0));
    wr(q, 1, TXBCR, 0xffffffff);        /* nobody acked it: drop it */
    qtest_clock_step(q, 4 * FRAME_4B_NS);
    /* without WAKEUPREQEN: none */
    ss_wr(q, 0, SS_CTRL, DBGSUSP_FREE);
    psc_req(q, 1);
    tx(q, 1, 0x302);
    qtest_clock_step(q, 2 * FRAME_4B_NS);
    g_assert_false(qtest_get_irq(q, 0));
    psc_req(q, 0);
    qtest_quit(q);
}

/*
 * Debug suspend (TRM 12.4.4.3.2, 12.4.4.3.3.8.2, MCANSS_CTRL.DBGSUSP_FREE
 * sheet 155): honoured with DBGSUSP_FREE = 0, a graceful clock stop
 * request to the core (INIT once the bus is idle; checked by reading
 * INIT); the read auto-clear of PSR (LEC to 7; a classic frame leaves
 * DLEC at 7) disabled while suspended; released, INIT stays (no
 * AUTOWAKEUP) and the auto-clear is
 * back. With DBGSUSP_FREE = 1 (the reset value) the suspend is
 * disregarded.
 */
static void test_dbg_suspend(void)
{
    QTestState *q = start_running();

    /* disregarded at reset (CTRL 8h) */
    dbg_suspend(q, 1);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, 0);
    dbg_suspend(q, 0);
    /* a good frame: LEC 0 */
    tx(q, 0, 0x400);
    qtest_clock_step(q, 2 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBTO), ==, 1);
    /* honoured */
    ss_wr(q, 0, SS_CTRL, 0);
    dbg_suspend(q, 1);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, CSR | INIT);
    g_assert_cmphex(rd(q, 0, PSR) & 0x7, ==, 0);
    g_assert_cmphex(rd(q, 0, PSR) & 0x7, ==, 0);     /* not cleared */
    /* DBGSUSP_FREE set while suspended: the request goes */
    ss_wr(q, 0, SS_CTRL, DBGSUSP_FREE);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, INIT);
    g_assert_cmphex(rd(q, 0, PSR) & 0x7, ==, 0);
    g_assert_cmphex(rd(q, 0, PSR) & 0x7, ==, 7);   /* auto-clear back */
    /* honoured again, then released: INIT stays */
    ss_wr(q, 0, SS_CTRL, 0);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, CSR | INIT);
    dbg_suspend(q, 0);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, INIT);
    /* with AUTOWAKEUP and WAKEUPREQEN the release restarts the node */
    ss_wr(q, 0, SS_CTRL, AUTOWAKEUP | WAKEUPREQEN);
    wr(q, 0, CCCR, 0);
    dbg_suspend(q, 1);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, CSR | INIT);
    dbg_suspend(q, 0);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, 0);
    qtest_quit(q);
}

/*
 * The fields TI lists with a read auto-clear (TRM 12.4.4.3.3.8.2: ECR.CEL,
 * PSR.LEC, DLEC, RESI, RBRS, RFDF, PXE) keep their value over reads while
 * the debug suspend is honoured, and are cleared by the first read after
 * it ends. Node 0 receives an FD frame with BRS and ESI from node 1
 * (RFDF, RBRS, RESI set; DLEC 0), then sends a frame nobody acknowledges
 * with DAR (LEC 3, CEL 1). PXE cannot be set: QEMU's can-bus carries no
 * res bit (its own row stays open).
 */
#define PSR_AC_MASK 0x7f07      /* PXE, RFDF, RBRS, RESI, DLEC, LEC */
#define PSR_ROR3    0x3800      /* RFDF, RBRS, RESI */
#define FDOE        0x100
#define BRSE        0x200
#define DAR         0x40

static void test_dbg_suspend_autoclear(void)
{
    QTestState *q = start();
    uint64_t a = MRAM(1) + TXB_OFF;
    int i;

    config(q, 0);
    config(q, 1);
    wr(q, 0, CCCR, INIT | CCE | FDOE | BRSE | DAR);
    wr(q, 1, CCCR, INIT | CCE | FDOE | BRSE);
    wr(q, 0, CCCR, FDOE | BRSE | DAR);
    wr(q, 1, CCCR, FDOE | BRSE);
    /* node 1: FD frame, BRS, ESI (T0 bit 31, T1 FDF bit 21, BRS bit 20) */
    qtest_writel(q, a, 0x80000000u | STD(0x123));
    qtest_writel(q, a + 4, DLC(4) | 1u << 21 | 1u << 20);
    qtest_writel(q, a + 8, 0);
    wr(q, 1, TXBAR, 1);
    qtest_clock_step(q, 4 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 1, TXBTO), ==, 1);
    g_assert_cmphex(rd(q, 0, RXF0S) & 0x7f, ==, 1);
    /* node 1 stops: node 0's frame gets no ACK, DAR drops it */
    wr(q, 1, CCCR, INIT);
    tx(q, 0, 0x200);
    qtest_clock_step(q, 4 * FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, TXBRP), ==, 0);
    /* honoured suspend: INIT; nothing cleared by reads */
    ss_wr(q, 0, SS_CTRL, 0);
    dbg_suspend(q, 1);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, CSR | INIT);
    for (i = 0; i < 2; i++) {
        g_assert_cmphex(rd(q, 0, PSR) & PSR_AC_MASK, ==, PSR_ROR3 | 3);
        g_assert_cmphex((rd(q, 0, ECR) >> 16) & 0xff, ==, 1);
    }
    /* released: the first read returns the values and clears them */
    dbg_suspend(q, 0);
    g_assert_cmphex(rd(q, 0, PSR) & PSR_AC_MASK, ==, PSR_ROR3 | 3);
    g_assert_cmphex(rd(q, 0, PSR) & PSR_AC_MASK, ==, 0x707);
    g_assert_cmphex((rd(q, 0, ECR) >> 16) & 0xff, ==, 1);
    g_assert_cmphex((rd(q, 0, ECR) >> 16) & 0xff, ==, 0);
    qtest_quit(q);
}

/*
 * The TX pin with TEST.TX = 2 (dominant) across a clock stop: INIT set by
 * the clock stop (the PSC's request, CCCR.CSR or a graceful debug suspend)
 * makes the pin recessive as any INIT does (TRM 12.4.4.3.3.1,
 * 12.4.4.3.3.8); it stays recessive while the acknowledge holds INIT and
 * after the request is removed, and is dominant again once INIT is
 * cleared. A disregarded debug suspend (DBGSUSP_FREE = 1) leaves it.
 * Seen at node 0's TEST.RX (the echo of its own pin) and at node 1's
 * (the bus level). The model's reading, HW-VERIFY in m_can.c.
 */
static void test_tx_pin_clkstop(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, MCAN0, "clkstop-ack");
    wr(q, 1, CCCR, INIT);
    wr(q, 1, CCCR, INIT | CCE);     /* TEST is writable with CCE */
    wr(q, 1, CCCR, INIT | CCE | CCCR_TEST);
    g_assert_cmphex(rd(q, 1, TEST), ==, TEST_RX);
    wr(q, 0, CCCR, INIT);
    wr(q, 0, CCCR, INIT | CCE);     /* TEST is writable with CCE */
    wr(q, 0, CCCR, INIT | CCE | CCCR_TEST);
    wr(q, 0, TEST, TEST_TX_DOM);
    g_assert_cmphex(rd(q, 0, TEST), ==, TEST_TX_DOM | TEST_RX);
    g_assert_cmphex(rd(q, 1, TEST), ==, TEST_RX);
    wr(q, 0, CCCR, CCCR_TEST);              /* INIT cleared: dominant */
    g_assert_cmphex(rd(q, 0, TEST), ==, TEST_TX_DOM);
    g_assert_cmphex(rd(q, 1, TEST), ==, 0);

    /* the PSC's request: INIT, recessive, then the acknowledge */
    psc_req(q, 1);
    qtest_clock_step(q, FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, CSR | INIT);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmphex(rd(q, 0, TEST), ==, TEST_TX_DOM | TEST_RX);
    g_assert_cmphex(rd(q, 1, TEST), ==, TEST_RX);
    wr(q, 0, CCCR, CCCR_TEST);              /* INIT held: still recessive */
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, CSR | INIT);
    g_assert_cmphex(rd(q, 0, TEST), ==, TEST_TX_DOM | TEST_RX);
    psc_req(q, 0);                          /* INIT stays (no AUTOWAKEUP) */
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, INIT);
    g_assert_cmphex(rd(q, 0, TEST), ==, TEST_TX_DOM | TEST_RX);
    g_assert_cmphex(rd(q, 1, TEST), ==, TEST_RX);
    wr(q, 0, CCCR, CCCR_TEST);              /* restart: dominant again */
    g_assert_cmphex(rd(q, 0, TEST), ==, TEST_TX_DOM);
    g_assert_cmphex(rd(q, 1, TEST), ==, 0);

    /* software's request: CSA */
    wr(q, 0, CCCR, CCCR_TEST | CSR);
    qtest_clock_step(q, FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, CSR | CSA | INIT);
    g_assert_cmphex(rd(q, 0, TEST), ==, TEST_TX_DOM | TEST_RX);
    g_assert_cmphex(rd(q, 1, TEST), ==, TEST_RX);
    wr(q, 0, CCCR, CCCR_TEST);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, 0);
    g_assert_cmphex(rd(q, 0, TEST), ==, TEST_TX_DOM);
    g_assert_cmphex(rd(q, 1, TEST), ==, 0);

    /* debug suspend: disregarded at reset (CTRL 8h), then graceful */
    dbg_suspend(q, 1);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, 0);
    g_assert_cmphex(rd(q, 0, TEST), ==, TEST_TX_DOM);
    dbg_suspend(q, 0);
    ss_wr(q, 0, SS_CTRL, 0);
    dbg_suspend(q, 1);
    qtest_clock_step(q, FRAME_4B_NS);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, CSR | INIT);
    g_assert_cmphex(rd(q, 0, TEST), ==, TEST_TX_DOM | TEST_RX);
    g_assert_cmphex(rd(q, 1, TEST), ==, TEST_RX);
    dbg_suspend(q, 0);
    g_assert_cmphex(rd(q, 0, CCCR) & CCCR_PWR, ==, INIT);
    g_assert_cmphex(rd(q, 0, TEST), ==, TEST_TX_DOM | TEST_RX);
    wr(q, 0, CCCR, CCCR_TEST);
    g_assert_cmphex(rd(q, 0, TEST), ==, TEST_TX_DOM);
    g_assert_cmphex(rd(q, 1, TEST), ==, 0);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mcan-pwr/psc-handshake", test_psc_handshake);
    qtest_add_func("/j784s4-mcan-pwr/autowakeup", test_autowakeup);
    qtest_add_func("/j784s4-mcan-pwr/wakeup-req", test_wakeup_req);
    qtest_add_func("/j784s4-mcan-pwr/dbg-suspend", test_dbg_suspend);
    qtest_add_func("/j784s4-mcan-pwr/dbg-suspend-autoclear",
                   test_dbg_suspend_autoclear);
    qtest_add_func("/j784s4-mcan-pwr/tx-pin-clkstop", test_tx_pin_clkstop);
    return g_test_run();
}
