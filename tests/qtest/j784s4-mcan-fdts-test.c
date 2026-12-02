/*
 * QTests of the J784S4 MCAN: timestamps of CAN FD frames.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Sources: TRM SPRUJ52E 12.4.4.3.4 (Timestamp Generation), 12.4.4.3.4.1
 * ("For CAN FD operation mode the MCAN core requires an External
 * Timestamp Counter"; ICLK / MCANSS_EXT_TS_PRESCALER, MCANSS_CTRL[6]
 * EXT_TS_CNTR_EN) and the register workbook sheet 155 (MCAN_TSCC TSS,
 * TCP; MCAN_TSCV; Rx element R1[15:0] RXTS, Tx event element E1[15:0]
 * TXTS). Behaviour row X1 of the TRM 12.4.4.x MCAN rows (docs tree).
 *
 * fd-ext: TSS = 2, both nodes in FD operation: an FD frame with bit rate
 * switching gets the wrapper's counter as its Rx timestamp and as its Tx
 * event timestamp. fd-internal: TSS = 1 in FD operation counts nominal
 * bit times (the model's reading, the HW-VERIFY mark at m_can_tsc() in
 * hw/net/can/m_can.c).
 *
 * main_mcan0 and main_mcan1 on one can-bus, message RAM as TI's dtb
 * bosch,mram-cfg (ti-mcan-test's layout), timing=bitrate (the default).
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

/* MCANSS wrapper */
#define SS_CTRL     0x04
#define SS_PRESC    0x24

#define SS_CTRL_DBGSUSP_FREE    0x08
#define SS_CTRL_EXT_TS_EN       0x40

/* core */
#define DBTP    0x0c
#define CCCR    0x18
#define NBTP    0x1c
#define TSCC    0x20
#define TSCV    0x24
#define SIDFC   0x84
#define XIDFC   0x88
#define RXF0C   0xa0
#define RXF0S   0xa4
#define RXBC    0xac
#define RXF1C   0xb0
#define RXESC   0xbc
#define TXBC    0xc0
#define TXFQS   0xc4
#define TXESC   0xc8
#define TXBAR   0xd0
#define TXBTO   0xd8
#define TXEFC   0xf0
#define TXEFS   0xf4

#define INIT    0x1
#define CCE     0x2
#define FDOE    0x100
#define BRSE    0x200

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
/* 2 Mbit/s data phase: DBRP 0, DTSEG1 29, DTSEG2 8 (40 tq), DSJW 3 */
#define DBTP_2M     (29 << 8 | 8 << 4 | 3)

#define STD(id)     ((uint32_t)(id) << 18)
#define DLC(n)      ((uint32_t)(n) << 16)
#define EL1_EFC     (1u << 23)
#define EL1_FDF     (1u << 21)
#define EL1_BRS     (1u << 20)

/* the wrapper's counter: 125 MHz ICLK / 125 = one tick a microsecond */
#define PRESC_1US   125

static QTestState *start(void)
{
    return qtest_initf("-object can-bus,id=canbus "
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

/* FD operation with bit rate switching, timestamp select tss, running */
static void setup(QTestState *q, int n, uint32_t tss)
{
    wr(q, n, CCCR, INIT);
    wr(q, n, CCCR, INIT | CCE);
    wr(q, n, CCCR, INIT | CCE | FDOE | BRSE);
    wr(q, n, NBTP, NBTP_500K);
    wr(q, n, DBTP, DBTP_2M);
    wr(q, n, TSCC, tss);                    /* TCP 0: one bit time a tick */
    wr(q, n, SIDFC, SIDF_OFF);
    wr(q, n, XIDFC, XIDF_OFF);
    wr(q, n, RXF0C, RXF0_OFF | 64 << 16);
    wr(q, n, RXF1C, RXF1_OFF | 64 << 16);
    wr(q, n, RXBC, RXB_OFF);
    wr(q, n, RXESC, 0x777);
    wr(q, n, TXEFC, TXE_OFF | 32 << 16);
    wr(q, n, TXBC, TXB_OFF | 32 << 24);
    wr(q, n, TXESC, 7);
    wr(q, n, CCCR, FDOE | BRSE);
    g_assert_cmphex(rd(q, n, CCCR) & (INIT | FDOE | BRSE), ==, FDOE | BRSE);
}

/* an FD frame with BRS and a Tx event from node n's Tx FIFO */
static void tx_fd(QTestState *q, int n, uint32_t id)
{
    int put = (rd(q, n, TXFQS) >> 16) & 0x1f;
    uint64_t a = MRAM(n) + TXB_OFF + put * ELEM;

    qtest_writel(q, a, STD(id));
    qtest_writel(q, a + 4, DLC(8) | EL1_FDF | EL1_BRS | EL1_EFC);
    qtest_writel(q, a + 8, 0x11223344);
    qtest_writel(q, a + 12, 0x55667788);
    wr(q, n, TXBAR, 1u << put);
}

/* checks of the one frame node 0 sent to node 1 */
static void check_frame(QTestState *q, uint32_t id,
                        uint32_t rx_lo, uint32_t rx_hi,
                        uint32_t tx_lo, uint32_t tx_hi)
{
    uint32_t r0, r1, e1, rxts, txts;

    g_assert_cmpuint(rd(q, 0, TXBTO), !=, 0);
    g_assert_cmpuint(rd(q, 1, RXF0S) & 0x7f, ==, 1);
    r0 = qtest_readl(q, MRAM(1) + RXF0_OFF);
    r1 = qtest_readl(q, MRAM(1) + RXF0_OFF + 4);
    g_assert_cmphex(r0 & STD(0x7ff), ==, STD(id));
    g_assert_cmphex(r1 & (EL1_FDF | EL1_BRS), ==, EL1_FDF | EL1_BRS);
    rxts = r1 & 0xffff;
    g_assert_cmpuint(rxts, >=, rx_lo);
    g_assert_cmpuint(rxts, <=, rx_hi);
    /* Tx event FIFO of node 0: one element, its timestamp */
    g_assert_cmpuint(rd(q, 0, TXEFS) & 0x3f, ==, 1);
    e1 = qtest_readl(q, MRAM(0) + TXE_OFF + 4);
    g_assert_cmphex(e1 & (EL1_FDF | EL1_BRS), ==, EL1_FDF | EL1_BRS);
    txts = e1 & 0xffff;
    g_assert_cmpuint(txts, >=, tx_lo);
    g_assert_cmpuint(txts, <=, tx_hi);
}

/*
 * TSS = 2 (TRM 12.4.4.3.4.1: the external counter CAN FD requires):
 * TSCV reads the wrapper's counter, which runs at ICLK / PRESCALER; the
 * FD frame's Rx timestamp and its Tx event timestamp are that counter's
 * value at the frame, between the readings before and after it.
 */
static void test_fd_ext(void)
{
    QTestState *q = start();
    uint32_t a0, a1, b0, b1;

    setup(q, 0, 2);
    setup(q, 1, 2);
    g_assert_cmpuint(rd(q, 1, TSCV), ==, 0);    /* counter not enabled */
    qtest_writel(q, SS(0) + SS_PRESC, PRESC_1US);
    qtest_writel(q, SS(1) + SS_PRESC, PRESC_1US);
    qtest_writel(q, SS(0) + SS_CTRL, SS_CTRL_DBGSUSP_FREE | SS_CTRL_EXT_TS_EN);
    qtest_clock_step(q, 3000 * 1000);           /* node 0's counter: 3000 */
    qtest_writel(q, SS(1) + SS_CTRL, SS_CTRL_DBGSUSP_FREE | SS_CTRL_EXT_TS_EN);
    qtest_clock_step(q, 100 * 1000);
    a0 = rd(q, 0, TSCV);
    a1 = rd(q, 1, TSCV);
    /* one tick a microsecond, node 1's counter started 3 ms later */
    g_assert_cmpuint(a1, >=, 99);
    g_assert_cmpuint(a1, <=, 101);
    g_assert_cmpuint(a0, >=, a1 + 2999);
    g_assert_cmpuint(a0, <=, a1 + 3001);
    tx_fd(q, 0, 0x123);
    qtest_clock_step(q, 1000 * 1000);
    b0 = rd(q, 0, TSCV);
    b1 = rd(q, 1, TSCV);
    g_assert_cmpuint(b1 - a1, >=, 999);
    g_assert_cmpuint(b1 - a1, <=, 1001);
    check_frame(q, 0x123, a1, b1, a0, b0);
    qtest_quit(q);
}

/*
 * TSS = 1 in FD operation: the internal counter keeps counting TCP + 1
 * nominal bit times (2 us at 500 kbit/s), not data-phase bit times
 * (0.5 us at 2 Mbit/s); FD frames take its value. The model's reading:
 * HW-VERIFY(mcan): with CCCR.FDOE = 1 (CAN FD operation) and TSCC.TSS = 1 (internal counter) TSCV keeps counting TSCC.TCP + 1 nominal bit times (NBTP), not data-phase bit times, and FD frames get its value as their Rx and Tx event timestamps; TI: TRM SPRUJ52E 12.4.4.3.4.1 says "For CAN FD operation mode the MCAN core requires an External Timestamp Counter" and 12.4.4.3.4 that the internal counter counts in bit times, silent on what TSS = 1 gives in FD operation; check: MCU_MCAN0 (wrapper 0x40520000, core 0x40528000; under Linux keep can0 up so its clocks stay on, and restart the interface afterwards) in configuration mode (CCCR 0x40528018 = 0x1 then 0x3), CCCR = 0x303 (FDOE, BRSE), NBTP 0x4052801C for 500 kbit/s, DBTP 0x4052800C for 2 Mbit/s, TSCC 0x40528020 = 0x1, CCCR = 0x300; read TSCV 0x40528024, wait 10 ms, read it again: the model is right if it rose by about 5000 (nominal 2 us bits), and an FD frame from a second node is stored with an RXTS between the two readings
 */
static void test_fd_internal(void)
{
    QTestState *q = start();
    uint32_t a0, a1, b0, b1;

    setup(q, 0, 1);
    setup(q, 1, 1);
    qtest_clock_step(q, 10000 * 1000);
    a0 = rd(q, 0, TSCV);
    a1 = rd(q, 1, TSCV);
    g_assert_cmpuint(a1, >=, 4999);
    g_assert_cmpuint(a1, <=, 5001);
    tx_fd(q, 0, 0x234);
    qtest_clock_step(q, 1000 * 1000);
    b0 = rd(q, 0, TSCV);
    b1 = rd(q, 1, TSCV);
    g_assert_cmpuint(b1 - a1, >=, 499);
    g_assert_cmpuint(b1 - a1, <=, 501);
    check_frame(q, 0x234, a1, b1, a0, b0);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-mcan-fdts/fd-ext", test_fd_ext);
    qtest_add_func("/j784s4-mcan-fdts/fd-internal", test_fd_internal);
    return g_test_run();
}
