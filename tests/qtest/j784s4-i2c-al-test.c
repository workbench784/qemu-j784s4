/*
 * QTest for the J784S4 I2C controllers' arbitration loss and the receive
 * draining of target receive mode (ti-k3-i2c, TRM SPRUJ52E 12.1.3).
 *
 * Arbitration (12.1.3.2.2.9, the AL branch of Figures 12-19 to 12-22):
 * the GPIO input "arbitration" of main_i2c1 is another controller
 * transmitting on its bus, holding SDA low where main_i2c1 sends a 1.
 * main_i2c1 loses at the address byte or at a transmitted data byte with a
 * 1 bit: AL, STT/STP/MST cleared (target receiver), BB until the other
 * controller's STOP (the line falls), then BF. A byte of zeros and the
 * bytes of a controller read do not lose.
 *
 * Target receive draining (12.1.3.3.7.3, "receive mode (controller or
 * target)"): main_i2c2, a target on main_i2c1's bus (ti-k3-i2c-target),
 * raises RDR for a tail below its RX threshold once the external
 * controller's STOP ends the transfer, with the draining feature enabled
 * (RDR_IE).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define M               0x02010000ULL   /* main_i2c1: the bus controller */
#define T               0x02020000ULL   /* main_i2c2: a target on its bus */
#define M_PATH          "/machine/soc/main_i2c1"

#define SYSC            0x10
#define IRQSTATUS_RAW   0x24
#define IRQSTATUS       0x28
#define IRQENABLE_SET   0x2c
#define SYSS            0x90
#define BUF             0x94
#define CNT             0x98
#define DATA            0x9c
#define CON             0xa4
#define OA              0xa8
#define SA              0xac
#define BUFSTAT         0xc0

#define ST_AL    (1 << 0)
#define ST_NACK  (1 << 1)
#define ST_ARDY  (1 << 2)
#define ST_RRDY  (1 << 3)
#define ST_BF    (1 << 8)
#define ST_AAS   (1 << 9)
#define ST_BB    (1 << 12)
#define ST_RDR   (1 << 13)
#define BUF_RXFIFO_CLR  (1 << 14)
#define BUF_TXFIFO_CLR  (1 << 6)
#define CON_EN   (1 << 15)
#define CON_MST  (1 << 10)
#define CON_TRX  (1 << 9)
#define CON_STP  (1 << 1)
#define CON_STT  (1 << 0)
#define SYSC_SRST (1 << 1)

#define OWN0     0x30

static uint16_t rd(QTestState *qts, uint64_t b, uint32_t off)
{
    return qtest_readw(qts, b + off);
}

static void wr(QTestState *qts, uint64_t b, uint32_t off, uint16_t v)
{
    qtest_writew(qts, b + off, v);
}

/* PSC transitions (TRM 5.2), as tests/qtest/indep/i2c-indep-test.c */
static void psc_set(QTestState *qts, uint64_t psc, int pd, int lpsc,
                    uint32_t next)
{
    qtest_writel(qts, psc + 0x300 + pd * 4,
                 qtest_readl(qts, psc + 0x300 + pd * 4) | 1u);
    qtest_writel(qts, psc + 0xa00 + lpsc * 4,
                 (qtest_readl(qts, psc + 0xa00 + lpsc * 4) & ~0x1fu) | next);
    qtest_writel(qts, psc + 0x120, 1u << pd);
    for (int t = 0; t < 1000; t++) {
        if (!(qtest_readl(qts, psc + 0x128) & (1u << pd))) {
            break;
        }
        qtest_clock_step(qts, 10000);
    }
}

/* Soft reset, I2C_EN, all status cleared (TRM 12.1.3.4.1.1.1.1) */
static void setup(QTestState *qts, uint64_t b)
{
    wr(qts, b, CON, 0);
    wr(qts, b, SYSC, SYSC_SRST);
    wr(qts, b, CON, CON_EN);
    g_assert_cmphex(rd(qts, b, SYSS) & 1, ==, 1);
    wr(qts, b, IRQSTATUS, 0xffff);
}

static QTestState *init(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm -display none "
                      "-global ti-k3-i2c.bus-timing=off "
                      "-device ti-k3-i2c-target,bus=i2c-bus.1,"
                      "controller=/machine/soc/main_i2c2");

    psc_set(qts, 0x00400000ULL, 0, 7, 3);
    psc_set(qts, 0x00400000ULL, 1, 46, 3);
    psc_set(qts, 0x00400000ULL, 1, 47, 3);
    setup(qts, M);
    setup(qts, T);
    wr(qts, T, OA, OWN0);
    return qts;
}

/* Another controller starts (1) or ends with its STOP (0) */
static void other(QTestState *qts, int level)
{
    qtest_set_irq_in(qts, M_PATH, "arbitration", 0, level);
}

static void m_start(QTestState *qts, uint8_t addr, int n, bool tx)
{
    wr(qts, M, BUF, BUF_RXFIFO_CLR | BUF_TXFIFO_CLR);
    wr(qts, M, IRQSTATUS, 0xffff);
    wr(qts, M, SA, addr);
    wr(qts, M, CNT, n);
    wr(qts, M, CON, CON_EN | CON_MST | CON_STT | CON_STP |
       (tx ? CON_TRX : 0));
}

static unsigned rxstat(QTestState *qts, uint64_t b)
{
    return (rd(qts, b, BUFSTAT) >> 8) & 0x3f;
}

/*
 * Lost in the address phase (both controllers start at once, the other
 * with the lower address): AL with its enabled status, no ARDY or NACK,
 * STT, STP and MST cleared, the target never addressed; BB 1 until the
 * other controller's STOP, then BF. AL is W1C.
 */
static void test_address(void)
{
    QTestState *qts = init();
    uint16_t s;

    other(qts, 1);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & ST_BB, ==, ST_BB);
    wr(qts, M, IRQENABLE_SET, ST_AL);
    m_start(qts, OWN0, 2, true);

    s = rd(qts, M, IRQSTATUS_RAW);
    g_assert_cmphex(s & (ST_AL | ST_ARDY | ST_NACK | ST_BB | ST_BF), ==,
                    ST_AL | ST_BB);
    g_assert_cmphex(rd(qts, M, IRQSTATUS) & ST_AL, ==, ST_AL);
    g_assert_cmphex(rd(qts, M, CON) & (CON_STT | CON_STP | CON_MST), ==, 0);
    g_assert_cmphex(rd(qts, M, CON) & (CON_EN | CON_TRX), ==,
                    CON_EN | CON_TRX);
    g_assert_cmpuint(rd(qts, M, CNT), ==, 2);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & ST_AAS, ==, 0);

    wr(qts, M, IRQSTATUS, ST_AL);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & ST_AL, ==, 0);

    other(qts, 0);
    s = rd(qts, M, IRQSTATUS_RAW);
    g_assert_cmphex(s & (ST_BB | ST_BF | ST_AL), ==, ST_BF);
    qtest_quit(qts);
}

/*
 * Lost in a data byte (identical address bytes, arbitration goes on with
 * the data, 12.1.3.2.2.9): the bytes sent before reach the target, a
 * byte of zeros still goes (it matches the low SDA), the first byte with
 * a 1 loses: AL, MST/STP cleared, no ARDY, DCOUNT keeps the byte not sent.
 */
static void test_data(void)
{
    QTestState *qts = init();
    uint16_t s;

    m_start(qts, OWN0, 4, true);
    wr(qts, M, DATA, 0x11);
    wr(qts, M, DATA, 0x22);
    g_assert_cmpuint(rxstat(qts, T), ==, 2);

    other(qts, 1);
    wr(qts, M, DATA, 0x00);
    g_assert_cmpuint(rxstat(qts, T), ==, 3);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & ST_AL, ==, 0);
    g_assert_cmphex(rd(qts, M, CON) & CON_MST, ==, CON_MST);

    wr(qts, M, DATA, 0x44);
    s = rd(qts, M, IRQSTATUS_RAW);
    g_assert_cmphex(s & (ST_AL | ST_ARDY | ST_NACK | ST_BB), ==,
                    ST_AL | ST_BB);
    g_assert_cmphex(rd(qts, M, CON) & (CON_STT | CON_STP | CON_MST), ==, 0);
    g_assert_cmpuint(rd(qts, M, CNT), ==, 1);
    g_assert_cmpuint(rxstat(qts, T), ==, 3);
    g_assert_cmphex(rd(qts, T, DATA), ==, 0x11);
    g_assert_cmphex(rd(qts, T, DATA), ==, 0x22);
    g_assert_cmphex(rd(qts, T, DATA), ==, 0x00);

    other(qts, 0);
    s = rd(qts, M, IRQSTATUS_RAW);
    g_assert_cmphex(s & (ST_AL | ST_BB | ST_BF), ==, ST_AL | ST_BF);
    qtest_quit(qts);
}

/*
 * A controller read: after the address phase the controller sends only
 * ACK bits (low), so another controller transmitting does not take the
 * bus from it: the read completes with ARDY, no AL.
 */
static void test_receive_keeps(void)
{
    QTestState *qts = init();

    wr(qts, T, DATA, 0xa0);
    wr(qts, T, DATA, 0xa1);
    m_start(qts, OWN0, 4, false);
    g_assert_cmpuint(rxstat(qts, M), ==, 2);

    other(qts, 1);
    wr(qts, T, DATA, 0xa2);
    wr(qts, T, DATA, 0xa3);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(rd(qts, M, DATA), ==, 0xa0 + i);
    }
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_AL | ST_ARDY), ==,
                    ST_ARDY);
    other(qts, 0);
    qtest_quit(qts);
}

/*
 * Target receive draining (TRM 12.1.3.3.7.3): RXTRSH 7 (8 bytes), a
 * 3-byte write from the bus controller. No RDR while the transfer runs;
 * after its STOP RDR with RXSTAT 3 (enabled status too), gone once the
 * three bytes are read. With RDR_IE 0 the draining feature is off and
 * RDR is not raised (the reading of IC34).
 */
static void test_target_rdr(void)
{
    QTestState *qts = init();
    uint16_t s;

    wr(qts, T, BUF, 7 << 8);
    wr(qts, T, IRQENABLE_SET, ST_RDR);
    m_start(qts, OWN0, 3, true);
    wr(qts, M, DATA, 0x51);
    wr(qts, M, DATA, 0x52);
    s = rd(qts, T, IRQSTATUS_RAW);
    g_assert_cmphex(s & (ST_AAS | ST_RDR | ST_RRDY), ==, ST_AAS);
    wr(qts, M, DATA, 0x53);

    s = rd(qts, T, IRQSTATUS_RAW);
    g_assert_cmphex(s & (ST_AAS | ST_RDR | ST_RRDY | ST_BF), ==,
                    ST_RDR | ST_BF);
    g_assert_cmphex(rd(qts, T, IRQSTATUS) & ST_RDR, ==, ST_RDR);
    g_assert_cmpuint(rxstat(qts, T), ==, 3);
    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(rd(qts, T, DATA), ==, 0x51 + i);
    }
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & ST_RDR, ==, 0);

    /* the draining feature off */
    wr(qts, T, IRQSTATUS, 0xffff);
    wr(qts, T, 0x30 /* IRQENABLE_CLR */, ST_RDR);
    m_start(qts, OWN0, 2, true);
    wr(qts, M, DATA, 0x61);
    wr(qts, M, DATA, 0x62);
    g_assert_cmpuint(rxstat(qts, T), ==, 2);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & (ST_RDR | ST_RRDY), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    if (!qtest_has_machine("j784s4-evm")) {
        g_test_skip("j784s4-evm machine not available");
        return g_test_run();
    }
    qtest_add_func("/j784s4-i2c/al/address", test_address);
    qtest_add_func("/j784s4-i2c/al/data", test_data);
    qtest_add_func("/j784s4-i2c/al/receive-keeps", test_receive_keeps);
    qtest_add_func("/j784s4-i2c/al/target-rdr", test_target_rdr);
    return g_test_run();
}
