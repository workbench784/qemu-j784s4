/*
 * QTests of J784S4 MCAN behaviours (TRM 12.4.4)
 * (the project's docs tree; TRM SPRUJ52E 12.4.4.1-12.4.4.3.5) that no other
 * MCAN test shows. main_mcan0 sends, main_mcan1 receives (one can-bus),
 * Message RAM as j784s4-mcan-func-test (TI's dtb bosch,mram-cfg layout).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * - /j784s4-mcan-t2a/tdc-enable (row A12; TRM 12.4.4.3.3.4.1, 12.4.4.3.3.4.2:
 *   transmitter delay compensation is switched on by DBTP.TDC, the
 *   measurement runs in each CAN FD frame sent with it): an FD frame sent
 *   with DBTP.TDC = 0 leaves PSR.TDCV at 0 whatever TDCR.TDCO holds; with
 *   DBTP.TDC = 1 the next FD frame sets it (TDCO 10, no transceiver delay).
 * - /j784s4-mcan-t2a/ext-ts-capture (row A15; TRM 12.4.4.3.4.1: the external
 *   16-bit counter replaces the internal one for receive and transmit
 *   timestamps; 12.4.4.3.4: the counter value at the start of a frame is
 *   stored in RXTS / TXTS): both nodes with TSCC.TSS = 2 and their
 *   wrapper's counter enabled (ICLK 125 MHz, PRESCALER 0 = 1): after 1 us
 *   (125 counts) a frame is sent; the receiver's Rx FIFO element has RXTS
 *   125, the sender's Tx event element TXTS 125; with the counter disabled
 *   (reset to 0) the next frame carries 0.
 * - /j784s4-mcan-t2a/toc-etoc (
 *   TRM 12.4.4.3.5: the timeout counter is enabled by TOCC.ETOC): in
 *   continuous mode with ETOC = 0 TOCV stays at TOP and IR.TOO stays 0 while
 *   the node runs; with ETOC = 1 it counts down.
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

#define SS_CTRL 0x04

#define DBTP    0x0c
#define CCCR    0x18
#define NBTP    0x1c
#define TSCC    0x20
#define TOCC    0x28
#define TOCV    0x2c
#define PSR     0x44
#define TDCR    0x48
#define IR      0x50
#define SIDFC   0x84
#define XIDFC   0x88
#define RXF0C   0xa0
#define RXF0S   0xa4
#define RXF0A   0xa8
#define RXBC    0xac
#define RXF1C   0xb0
#define RXESC   0xbc
#define TXBC    0xc0
#define TXFQS   0xc4
#define TXESC   0xc8
#define TXBAR   0xd0
#define TXEFC   0xf0
#define TXEFS   0xf4
#define TXEFA   0xf8

#define INIT    0x1
#define CCE     0x2
#define FDOE    0x100
#define BRSE    0x200

#define IR_TOO  (1u << 18)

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

#define STD(id)     ((uint32_t)(id) << 18)
#define EFC         (1u << 23)
#define FDF         (1u << 21)
#define BRS         (1u << 20)
#define DLC(n)      ((uint32_t)(n) << 16)

#define TDCV(q, n)  ((rd(q, n, PSR) >> 16) & 0x7f)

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
}

static void run(QTestState *q, int n, uint32_t cccr)
{
    wr(q, n, CCCR, cccr & ~(INIT | CCE));
}

/* one frame into the TX FIFO */
static void tx(QTestState *q, int n, uint32_t t0, uint32_t t1, uint32_t d0)
{
    int put = (rd(q, n, TXFQS) >> 16) & 0x1f;
    uint64_t a = MRAM(n) + TXB_OFF + put * ELEM;

    qtest_writel(q, a, t0);
    qtest_writel(q, a + 4, t1);
    qtest_writel(q, a + 8, d0);
    wr(q, n, TXBAR, 1u << put);
}

static void test_tdc_enable(void)
{
    QTestState *q = start("-global m_can.timing=instant");

    config(q, 0, FDOE | BRSE);
    config(q, 1, FDOE | BRSE);
    wr(q, 0, DBTP, 0x0a33);                         /* TDC = 0 */
    wr(q, 0, TDCR, 10 << 8 | 5);                    /* TDCO 10, TDCF 5 */
    run(q, 0, FDOE | BRSE);
    run(q, 1, FDOE | BRSE);
    tx(q, 0, STD(0x100), FDF | BRS | DLC(1), 0x11);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);  /* the frame went */
    g_assert_cmpuint(TDCV(q, 0), ==, 0);             /* no measurement */
    tx(q, 0, STD(0x100), FDF | DLC(1), 0x22);
    g_assert_cmpuint(TDCV(q, 0), ==, 0);
    /* DBTP.TDC = 1: the next FD frame measures */
    wr(q, 0, CCCR, INIT);
    wr(q, 0, CCCR, INIT | CCE | FDOE | BRSE);
    wr(q, 0, DBTP, 1 << 23 | 0x0a33);
    run(q, 0, FDOE | BRSE);
    tx(q, 0, STD(0x100), FDF | BRS | DLC(1), 0x33);
    g_assert_cmpuint(TDCV(q, 0), ==, 10);
    qtest_quit(q);
}

static void test_ext_ts_capture(void)
{
    QTestState *q = start("-global m_can.timing=instant");
    uint32_t efs, gi;

    config(q, 0, 0);
    config(q, 1, 0);
    wr(q, 0, TSCC, 2);
    wr(q, 1, TSCC, 2);
    run(q, 0, 0);
    run(q, 1, 0);
    /* EXT_TS_CNTR_EN, DBGSUSP_FREE (its reset value) on both wrappers */
    qtest_writel(q, SS(0) + SS_CTRL, 0x48);
    qtest_writel(q, SS(1) + SS_CTRL, 0x48);
    qtest_clock_step(q, 1000);                      /* 125 at 125 MHz */
    tx(q, 0, STD(0x123), EFC | DLC(1), 0x44);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    g_assert_cmphex(ram(q, 1, RXF0_OFF) >> 18 & 0x7ff, ==, 0x123);
    g_assert_cmpuint(ram(q, 1, RXF0_OFF + 4) & 0xffff, ==, 125);   /* RXTS */
    efs = rd(q, 0, TXEFS);
    g_assert_cmpuint(efs & 0x3f, ==, 1);
    gi = (efs >> 8) & 0x1f;
    g_assert_cmpuint(ram(q, 0, TXE_OFF + gi * 8 + 4) & 0xffff, ==, 125);
    wr(q, 0, TXEFA, gi);
    wr(q, 1, RXF0A, 0);
    /* counter disabled: reset to 0, the next frame carries 0 */
    qtest_writel(q, SS(0) + SS_CTRL, 0x08);
    qtest_writel(q, SS(1) + SS_CTRL, 0x08);
    qtest_clock_step(q, 1000);
    tx(q, 0, STD(0x124), EFC | DLC(1), 0x55);
    g_assert_cmphex(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    g_assert_cmpuint(ram(q, 1, RXF0_OFF + ELEM + 4) & 0xffff, ==, 0);
    efs = rd(q, 0, TXEFS);
    g_assert_cmpuint(efs & 0x3f, ==, 1);
    gi = (efs >> 8) & 0x1f;
    g_assert_cmpuint(ram(q, 0, TXE_OFF + gi * 8 + 4) & 0xffff, ==, 0);
    qtest_quit(q);
}

static void test_toc_etoc(void)
{
    QTestState *q = start("-global m_can.timing=instant");

    /* 50 ns bits (NBRP 0, NTSEG1 1, NTSEG2 0: 4 cclk), TCP 0 */
    config(q, 0, 0);
    wr(q, 0, NBTP, 1 << 8 | 0);
    wr(q, 0, TOCC, 100 << 16);                      /* continuous, ETOC 0 */
    run(q, 0, 0);
    qtest_clock_step(q, 20000);                     /* 400 bit times */
    g_assert_cmpuint(rd(q, 0, TOCV), ==, 100);
    g_assert_cmphex(rd(q, 0, IR) & IR_TOO, ==, 0);
    /* ETOC = 1: counts down from TOP */
    wr(q, 0, CCCR, INIT);
    wr(q, 0, CCCR, INIT | CCE);
    wr(q, 0, TOCC, 100 << 16 | 1);
    wr(q, 0, CCCR, INIT);
    wr(q, 0, CCCR, INIT | CCE);                     /* preset to TOP */
    run(q, 0, 0);
    qtest_clock_step(q, 1000);
    g_assert_cmpuint(rd(q, 0, TOCV), ==, 80);
    qtest_clock_step(q, 4000);
    g_assert_cmphex(rd(q, 0, IR) & IR_TOO, ==, IR_TOO);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mcan-t2a/tdc-enable", test_tdc_enable);
    qtest_add_func("/j784s4-mcan-t2a/ext-ts-capture", test_ext_ts_capture);
    qtest_add_func("/j784s4-mcan-t2a/toc-etoc", test_toc_etoc);
    return g_test_run();
}
