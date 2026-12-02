/*
 * QTest for J784S4 behaviours (TRM SPRUJ52E
 * 12.1.3, I2C) that no other case shows: the target-mode flows of
 * TRM 12.1.3.4.1.1.3 (Figures 12-23 and 12-24, note A), where the host
 * clears XRDY, RDR, RRDY and ARDY by writing 1 to each in I2C_IRQSTATUS,
 * and ARDY tells it the registers can be updated.
 *
 * main_i2c2 is a target on main_i2c1's bus (a ti-k3-i2c-target linked to
 * it), main_i2c1 the bus controller, as in j784s4-i2c-target-test. The
 * event ARDY goes with the write of 1; the level conditions RRDY, RDR and
 * XRDY come back at once while their condition holds (12.1.3.3.7.1: "If
 * the condition is still present after clearing the previous interrupt,
 * another interrupt request is generated") and are gone once the host has
 * served the FIFO or the access has ended.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define M               0x02010000ULL   /* main_i2c1: the bus controller */
#define T               0x02020000ULL   /* main_i2c2: the target */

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
#define OA1             0xc4
#define ACTOA           0xd0

#define ST_NACK  (1 << 1)
#define ST_ARDY  (1 << 2)
#define ST_RRDY  (1 << 3)
#define ST_XRDY  (1 << 4)
#define ST_BF    (1 << 8)
#define ST_AAS   (1 << 9)
#define ST_XUDF  (1 << 10)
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
#define OWN1     0x31
#define OWN1_NEW 0x41

static uint16_t rd(QTestState *qts, uint64_t b, uint32_t off)
{
    return qtest_readw(qts, b + off);
}

static void wr(QTestState *qts, uint64_t b, uint32_t off, uint16_t v)
{
    qtest_writew(qts, b + off, v);
}

/* PSC transitions (TRM 5.2), as tests/qtest/j784s4-i2c-target-test.c */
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
    wr(qts, T, OA1, OWN1);
    return qts;
}

/* The bus controller starts a write (@trx) or read of @n bytes, with STP */
static void m_start(QTestState *qts, uint8_t addr, int n, bool trx)
{
    wr(qts, M, BUF, BUF_RXFIFO_CLR | BUF_TXFIFO_CLR);
    wr(qts, M, IRQSTATUS, 0xffff);
    wr(qts, M, SA, addr);
    wr(qts, M, CNT, n);
    wr(qts, M, CON, CON_EN | CON_MST | CON_STT | CON_STP |
       (trx ? CON_TRX : 0));
}

static unsigned rxstat(QTestState *qts, uint64_t b)
{
    return (rd(qts, b, BUFSTAT) >> 8) & 0x3f;
}

/*
 * Target receiver (Figure 12-24 note A), RXTRSH 3 (4 bytes), draining on
 * (RDR_IE): RRDY at four bytes; a write of 1 to RRDY while the four bytes
 * are still in the RX FIFO leaves it set (the condition holds); reading
 * them clears it while the access goes on (AAS). After the STOP: ARDY,
 * BF and RDR for the 2-byte tail; a write of 1 to ARDY clears it (raw and
 * enabled status), RDR stays while the tail waits and is gone once read.
 */
static void test_target_receive(void)
{
    QTestState *qts = init();
    uint16_t s;

    wr(qts, T, BUF, 3 << 8);
    wr(qts, T, IRQENABLE_SET, ST_RRDY | ST_RDR | ST_ARDY);
    m_start(qts, OWN0, 6, true);
    for (int i = 0; i < 4; i++) {
        wr(qts, M, DATA, 0x11 + i);
    }
    s = rd(qts, T, IRQSTATUS_RAW);
    g_assert_cmphex(s & (ST_AAS | ST_RRDY | ST_RDR | ST_ARDY), ==,
                    ST_AAS | ST_RRDY);
    g_assert_cmphex(rd(qts, T, IRQSTATUS) & ST_RRDY, ==, ST_RRDY);

    wr(qts, T, IRQSTATUS, ST_RRDY);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & ST_RRDY, ==, ST_RRDY);
    g_assert_cmphex(rd(qts, T, IRQSTATUS) & ST_RRDY, ==, ST_RRDY);
    g_assert_cmpuint(rxstat(qts, T), ==, 4);

    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(rd(qts, T, DATA), ==, 0x11 + i);
    }
    s = rd(qts, T, IRQSTATUS_RAW);
    g_assert_cmphex(s & (ST_AAS | ST_RRDY | ST_RDR), ==, ST_AAS);
    g_assert_cmphex(rd(qts, T, IRQSTATUS) & ST_RRDY, ==, 0);

    wr(qts, M, DATA, 0x15);
    wr(qts, M, DATA, 0x16);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);
    s = rd(qts, T, IRQSTATUS_RAW);
    g_assert_cmphex(s & (ST_AAS | ST_BF | ST_ARDY | ST_RRDY | ST_RDR), ==,
                    ST_BF | ST_ARDY | ST_RDR);
    g_assert_cmphex(rd(qts, T, IRQSTATUS) & (ST_ARDY | ST_RDR), ==,
                    ST_ARDY | ST_RDR);

    wr(qts, T, IRQSTATUS, ST_ARDY);
    s = rd(qts, T, IRQSTATUS_RAW);
    g_assert_cmphex(s & (ST_BF | ST_ARDY | ST_RDR), ==, ST_BF | ST_RDR);
    g_assert_cmphex(rd(qts, T, IRQSTATUS) & ST_ARDY, ==, 0);

    wr(qts, T, IRQSTATUS, ST_RDR);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & ST_RDR, ==, ST_RDR);
    g_assert_cmpuint(rxstat(qts, T), ==, 2);
    g_assert_cmphex(rd(qts, T, DATA), ==, 0x15);
    g_assert_cmphex(rd(qts, T, DATA), ==, 0x16);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & (ST_RDR | ST_RRDY), ==, 0);

    wr(qts, T, IRQSTATUS, ST_BF);
    s = rd(qts, T, IRQSTATUS_RAW);
    g_assert_cmphex(s & (ST_BF | ST_ARDY | ST_RRDY | ST_RDR | ST_AAS), ==, 0);
    qtest_quit(qts);
}

/* The bus controller's write of one byte to @addr is NACKed */
static void expect_nack(QTestState *qts, uint8_t addr)
{
    m_start(qts, addr, 1, true);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & ST_NACK, ==, ST_NACK);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & ST_AAS, ==, 0);
}

/*
 * Target transmitter (Figure 12-23 note A), TXTRSH 1 (2 bytes): no XRDY
 * before it is addressed; addressed at OA1 for a 3-byte read with its TX
 * FIFO empty, XRDY (and XUDF): a write of 1 to XRDY leaves it set while
 * the FIFO still has room for the threshold. The host serves the bytes;
 * after the STOP XRDY and XUDF are gone, ARDY and BF set; a write of 1
 * clears ARDY. Then, ARDY having said the registers can be updated, the
 * host moves OA1: the next read at the new address is served from the TX
 * FIFO, the old address is NACKed.
 */
static void test_target_transmit(void)
{
    QTestState *qts = init();
    uint16_t s;

    wr(qts, T, BUF, 1);
    wr(qts, T, IRQENABLE_SET, ST_XRDY | ST_ARDY);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & (ST_XRDY | ST_XUDF), ==, 0);

    m_start(qts, OWN1, 3, false);
    g_assert_cmphex(rd(qts, T, ACTOA), ==, 2);
    s = rd(qts, T, IRQSTATUS_RAW);
    g_assert_cmphex(s & (ST_AAS | ST_XRDY | ST_XUDF | ST_ARDY), ==,
                    ST_AAS | ST_XRDY | ST_XUDF);
    g_assert_cmphex(rd(qts, T, IRQSTATUS) & ST_XRDY, ==, ST_XRDY);

    wr(qts, T, IRQSTATUS, ST_XRDY);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & ST_XRDY, ==, ST_XRDY);
    g_assert_cmphex(rd(qts, T, IRQSTATUS) & ST_XRDY, ==, ST_XRDY);

    for (int i = 0; i < 3; i++) {
        wr(qts, T, DATA, 0xa0 + i);
    }
    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(rd(qts, M, DATA), ==, 0xa0 + i);
    }
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);
    s = rd(qts, T, IRQSTATUS_RAW);
    g_assert_cmphex(s & (ST_AAS | ST_XRDY | ST_XUDF | ST_BF | ST_ARDY), ==,
                    ST_BF | ST_ARDY);
    g_assert_cmphex(rd(qts, T, ACTOA), ==, 0);

    wr(qts, T, IRQSTATUS, ST_ARDY | ST_BF);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & (ST_ARDY | ST_BF), ==, 0);
    g_assert_cmphex(rd(qts, T, IRQSTATUS) & ST_ARDY, ==, 0);

    /* registers updated after ARDY: OA1 moved */
    wr(qts, T, OA1, OWN1_NEW);
    wr(qts, T, DATA, 0xb0);
    m_start(qts, OWN1_NEW, 1, false);
    g_assert_cmphex(rd(qts, M, DATA), ==, 0xb0);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & (ST_ARDY | ST_BF), ==,
                    ST_ARDY | ST_BF);
    wr(qts, T, IRQSTATUS, 0xffff);
    expect_nack(qts, OWN1);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-trm-12.1.3-i2c-target/i43c/target-receive",
                   test_target_receive);
    qtest_add_func("/j784s4-trm-12.1.3-i2c-target/i43c/target-transmit",
                   test_target_transmit);
    return g_test_run();
}
