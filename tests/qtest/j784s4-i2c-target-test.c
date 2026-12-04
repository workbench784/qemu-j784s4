/*
 * QTest for the J784S4 I2C controllers' target (slave) mode (ti-k3-i2c,
 * TRM SPRUJ52E 12.1.3.2.2.7/8, 12.1.3.3.6, 12.1.3.3.2.2): main_i2c2 is
 * made a target on main_i2c1's bus (a ti-k3-i2c-target linked to it) and
 * main_i2c1 addresses it as the bus controller. Own addresses I2C_OA and
 * OA1-3 with I2C_ACTOA, the general call (GC), AAS, the target RX and TX
 * FIFOs with RRDY/RDR, XRDY, ROVR and XUDF holding SCL until the host
 * serves them, SBLOCK clock blocking, a repeated START that turns the
 * target into a transmitter, and the cases where it is not addressed;
 * 10-bit addressing (TRM 12.1.3.2.2.4.1, Figure 12-10 (b)): main_i2c1
 * with I2C_CON XSA, main_i2c2 with a 10-bit own address (XOA0).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define M               0x02010000ULL   /* main_i2c1: the bus controller */
#define T               0x02020000ULL   /* main_i2c2: the target */

#define SYSC            0x10
#define PSC             0xb0
#define SCLL            0xb4
#define SCLH            0xb8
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
#define OA2             0xc8
#define OA3             0xcc
#define ACTOA           0xd0
#define SBLOCK          0xd4

#define ST_NACK  (1 << 1)
#define ST_ARDY  (1 << 2)
#define ST_RRDY  (1 << 3)
#define ST_XRDY  (1 << 4)
#define ST_GC    (1 << 5)
#define ST_BF    (1 << 8)
#define ST_AAS   (1 << 9)
#define ST_XUDF  (1 << 10)
#define ST_ROVR  (1 << 11)
#define ST_BB    (1 << 12)
#define ST_RDR   (1 << 13)
#define ST_XDR   (1 << 14)
#define BUF_RXFIFO_CLR  (1 << 14)
#define BUF_TXFIFO_CLR  (1 << 6)
#define CON_EN   (1 << 15)
#define CON_MST  (1 << 10)
#define CON_TRX  (1 << 9)
#define CON_XSA  (1 << 8)
#define CON_XOA0 (1 << 7)
#define CON_STP  (1 << 1)
#define CON_STT  (1 << 0)
#define SYSC_SRST (1 << 1)

#define OWN0     0x30
#define OWN1     0x31
#define OWN2     0x32
#define OWN3     0x33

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

static QTestState *init_timing(const char *timing)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm -display none "
                      "-global ti-k3-i2c.bus-timing=%s "
                      "-device ti-k3-i2c-target,bus=i2c-bus.1,"
                      "controller=/machine/soc/main_i2c2", timing);

    psc_set(qts, 0x00400000ULL, 0, 7, 3);
    psc_set(qts, 0x00400000ULL, 1, 46, 3);
    psc_set(qts, 0x00400000ULL, 1, 47, 3);
    setup(qts, M);
    setup(qts, T);
    /* the target: enabled without MST, four own addresses */
    wr(qts, T, OA, OWN0);
    wr(qts, T, OA1, OWN1);
    wr(qts, T, OA2, OWN2);
    wr(qts, T, OA3, OWN3);
    return qts;
}

static QTestState *init(void)
{
    return init_timing("off");
}

/* The bus controller starts a write of @n bytes to @addr */
static void m_start_write(QTestState *qts, uint8_t addr, int n, bool stop)
{
    wr(qts, M, BUF, BUF_RXFIFO_CLR | BUF_TXFIFO_CLR);
    wr(qts, M, IRQSTATUS, 0xffff);
    wr(qts, M, SA, addr);
    wr(qts, M, CNT, n);
    wr(qts, M, CON, CON_EN | CON_MST | CON_TRX | CON_STT |
       (stop ? CON_STP : 0));
}

static unsigned rxstat(QTestState *qts, uint64_t b)
{
    return (rd(qts, b, BUFSTAT) >> 8) & 0x3f;
}

/*
 * Target receiver (TRM 12.1.3.2.2.8): AAS and ACTOA from the address
 * (OA), BB while addressed; AAS is a level a write of 1 does not clear;
 * the bytes in the RX FIFO with RRDY at the threshold (RXTRSH 3: 4
 * bytes) and RDR for the tail after the STOP (12.1.3.3.7.3, "receive
 * mode (controller or target)", with the draining feature enabled by
 * RDR_IE); BF and ARDY at the STOP.
 */
static void test_receive(void)
{
    QTestState *qts = init();
    uint16_t s;

    wr(qts, T, BUF, 3 << 8);
    wr(qts, T, IRQENABLE_SET, ST_AAS | ST_RRDY | ST_RDR);   /* draining on */
    m_start_write(qts, OWN0, 6, true);

    s = rd(qts, T, IRQSTATUS_RAW);
    g_assert_cmphex(s & (ST_AAS | ST_BB | ST_RRDY), ==, ST_AAS | ST_BB);
    g_assert_cmphex(rd(qts, T, ACTOA), ==, 1);
    g_assert_cmphex(rd(qts, T, IRQSTATUS) & (ST_AAS | ST_BB), ==,
                    ST_AAS | ST_BB);
    wr(qts, T, IRQSTATUS_RAW, ST_AAS);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & ST_AAS, ==, ST_AAS);

    for (int i = 0; i < 6; i++) {
        wr(qts, M, DATA, 0x11 + i);
        if (i == 3) {
            g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & ST_RRDY, ==,
                            ST_RRDY);
        }
    }
    s = rd(qts, M, IRQSTATUS_RAW);
    g_assert_cmphex(s & (ST_ARDY | ST_NACK | ST_BB), ==, ST_ARDY);

    s = rd(qts, T, IRQSTATUS_RAW);
    g_assert_cmphex(s & (ST_AAS | ST_BB | ST_BF | ST_ARDY | ST_RRDY), ==,
                    ST_BF | ST_ARDY | ST_RRDY);
    g_assert_cmphex(rd(qts, T, ACTOA), ==, 0);
    g_assert_cmpuint(rxstat(qts, T), ==, 6);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(rd(qts, T, DATA), ==, 0x11 + i);
    }
    s = rd(qts, T, IRQSTATUS_RAW);
    g_assert_cmphex(s & (ST_RRDY | ST_RDR), ==, ST_RDR);
    g_assert_cmphex(rd(qts, T, DATA), ==, 0x15);
    g_assert_cmphex(rd(qts, T, DATA), ==, 0x16);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & (ST_RRDY | ST_RDR), ==, 0);
    qtest_quit(qts);
}

/*
 * The target's RX FIFO full: ROVR, SCL held (TRM 12.1.3.2.2.8), the bus
 * controller waits with its bytes; each DATA read lets one more in.
 */
static void test_receive_overrun(void)
{
    QTestState *qts = init();

    m_start_write(qts, OWN0, 40, true);
    for (int i = 0; i < 40; i++) {
        wr(qts, M, DATA, i);
    }
    g_assert_cmpuint(rxstat(qts, T), ==, 32);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & (ST_ROVR | ST_AAS), ==,
                    ST_ROVR | ST_AAS);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_BB), ==,
                    ST_BB);
    for (int i = 0; i < 8; i++) {
        g_assert_cmphex(rd(qts, T, DATA), ==, i);
    }
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_BB), ==,
                    ST_ARDY);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & (ST_ROVR | ST_AAS | ST_BF),
                    ==, ST_BF);
    for (int i = 8; i < 40; i++) {
        g_assert_cmphex(rd(qts, T, DATA), ==, i);
    }
    qtest_quit(qts);
}

/*
 * Target transmitter (TRM 12.1.3.2.2.7) at OA1: ACTOA bit 1; the bytes
 * the host wrote go out, then the empty TX FIFO holds SCL (XUDF, XRDY)
 * until the host writes more.
 */
static void test_transmit(void)
{
    QTestState *qts = init();

    for (int i = 0; i < 3; i++) {
        wr(qts, T, DATA, 0xa0 + i);
    }
    wr(qts, M, IRQSTATUS, 0xffff);
    wr(qts, M, SA, OWN1);
    wr(qts, M, CNT, 5);
    wr(qts, M, CON, CON_EN | CON_MST | CON_STT | CON_STP);

    g_assert_cmphex(rd(qts, T, ACTOA), ==, 2);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) &
                    (ST_AAS | ST_XUDF | ST_XRDY | ST_BB), ==,
                    ST_AAS | ST_XUDF | ST_XRDY | ST_BB);
    g_assert_cmpuint(rxstat(qts, M), ==, 3);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & ST_ARDY, ==, 0);

    wr(qts, T, DATA, 0xa3);
    wr(qts, T, DATA, 0xa4);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) &
                    (ST_AAS | ST_XUDF | ST_BF | ST_BB), ==, ST_BF);
    g_assert_cmphex(rd(qts, T, ACTOA), ==, 0);
    for (int i = 0; i < 5; i++) {
        g_assert_cmphex(rd(qts, M, DATA), ==, 0xa0 + i);
    }
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);
    qtest_quit(qts);
}

/* The bus controller reads @n bytes from @addr, with the STOP */
static void m_read(QTestState *qts, uint8_t addr, int n)
{
    wr(qts, M, IRQSTATUS, 0xffff);
    wr(qts, M, SA, addr);
    wr(qts, M, CNT, n);
    wr(qts, M, CON, CON_EN | CON_MST | CON_STT | CON_STP);
}

/*
 * Bytes left in the target's TX FIFO (TRM 12.1.3.3.7.1 note):
 * in target transmit mode the bus controller ends the read when it likes
 * (NACK on its last byte, then the STOP), so what the host wrote beyond
 * that stays in the TX FIFO and goes out first in the next read, until
 * the host clears it with I2C_BUF TXFIFO_CLR. XDR is not raised in target
 * transmit mode, even with XDR_IE (the draining feature) set: the length
 * is the bus controller's (HW-VERIFY in hw/i2c/ti_k3_i2c.c).
 */
static void test_transmit_leftover(void)
{
    QTestState *qts = init();

    wr(qts, T, IRQENABLE_SET, ST_XDR);      /* draining on, against the note */
    for (int i = 0; i < 5; i++) {
        wr(qts, T, DATA, 0xb0 + i);
    }
    m_read(qts, OWN0, 2);
    g_assert_cmphex(rd(qts, M, DATA), ==, 0xb0);
    g_assert_cmphex(rd(qts, M, DATA), ==, 0xb1);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) &
                    (ST_AAS | ST_BF | ST_XDR | ST_BB), ==, ST_BF);
    g_assert_cmphex(rd(qts, T, ACTOA), ==, 0);

    /* the next read gets the bytes left over */
    wr(qts, T, IRQSTATUS, 0xffff);
    m_read(qts, OWN0, 1);
    g_assert_cmphex(rd(qts, M, DATA), ==, 0xb2);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & (ST_BF | ST_XDR), ==, ST_BF);

    /* TXFIFO_CLR drops 0xb3, 0xb4: the host's new byte goes out */
    wr(qts, T, BUF, BUF_TXFIFO_CLR);
    wr(qts, T, DATA, 0xc5);
    m_read(qts, OWN0, 1);
    g_assert_cmphex(rd(qts, M, DATA), ==, 0xc5);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);
    qtest_quit(qts);
}


/*
 * Target transmitter with a TX threshold of one byte (I2C_BUF XTRSH 0,
 * TRM 12.1.3.4.1.1.3): the host cannot know how many bytes the bus
 * controller will read, so it gives one byte at each XRDY/XUDF. Each byte
 * goes out at once and SCL is held again (XUDF) until the next; after
 * the bus controller's last byte and STOP nothing is left in the TX FIFO,
 * so the next read starts from an empty FIFO.
 */
static void test_transmit_xtrsh0(void)
{
    QTestState *qts = init();

    wr(qts, T, BUF, 0);                     /* XTRSH 0: threshold 1 */
    m_read(qts, OWN0, 4);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) &
                        (ST_AAS | ST_XUDF | ST_XRDY), ==,
                        ST_AAS | ST_XUDF | ST_XRDY);
        g_assert_cmpuint(rxstat(qts, M), ==, i);
        wr(qts, T, DATA, 0xc0 + i);
    }
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & (ST_AAS | ST_XUDF), ==, 0);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(rd(qts, M, DATA), ==, 0xc0 + i);
    }
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);

    /* nothing left over: the next read waits for the host again */
    m_read(qts, OWN0, 1);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & (ST_AAS | ST_XUDF), ==,
                    ST_AAS | ST_XUDF);
    g_assert_cmpuint(rxstat(qts, M), ==, 0);
    wr(qts, T, DATA, 0xc4);
    g_assert_cmphex(rd(qts, M, DATA), ==, 0xc4);
    qtest_quit(qts);
}

/*
 * Target transmitter with the TX threshold 1 (TRM 12.1.3.4.1.1.3: I2C_BUF
 * XTRSH 0 in target transmit mode, as the bus controller's length is not
 * known in advance): XRDY asks for one byte at a time, the host writes one
 * byte per XRDY, so when the bus controller ends the read nothing is left
 * in the TX FIFO and the next read gets the host's next byte (with a
 * higher threshold the bytes beyond the read stay: transmit-leftover).
 */
static void test_transmit_threshold_one(void)
{
    QTestState *qts = init();

    wr(qts, T, BUF, 0);                     /* XTRSH 0: threshold 1 */
    m_read(qts, OWN0, 4);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) &
                        (ST_XRDY | ST_XUDF | ST_BF), ==, ST_XRDY | ST_XUDF);
        g_assert_cmpuint(rxstat(qts, M), ==, i);
        g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & ST_ARDY, ==, 0);
        wr(qts, T, IRQSTATUS, ST_XRDY | ST_XUDF);
        wr(qts, T, DATA, 0xd0 + i);
    }
    g_assert_cmpuint(rxstat(qts, M), ==, 4);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & (ST_AAS | ST_BF | ST_BB), ==,
                    ST_BF);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(rd(qts, M, DATA), ==, 0xd0 + i);
    }
    /* ARDY of a read once the host has read the RX FIFO */
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);

    /* nothing left over: the next read gets the host's next byte */
    wr(qts, T, IRQSTATUS, 0xffff);
    m_read(qts, OWN0, 1);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & ST_XUDF, ==, ST_XUDF);
    wr(qts, T, DATA, 0xe5);
    g_assert_cmphex(rd(qts, M, DATA), ==, 0xe5);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);
    qtest_quit(qts);
}

/*
 * Clock stretching as bus time (TRM 12.1.3.2.2.10): with bus-timing on, a
 * target whose TX FIFO is empty holds SCL low (XUDF, 12.1.3.2.2.7) and the
 * bus controller's read waits however long that lasts (1 ms here, some
 * 8000 of its SCL periods) with BB set and no byte received; once the
 * host writes, the read goes on in bus time (no ARDY at once) and ends.
 */
static void test_stretch_time(void)
{
    QTestState *qts = init_timing("on");

    m_read(qts, OWN0, 2);
    qtest_clock_step(qts, 1000000);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & (ST_AAS | ST_XUDF), ==,
                    ST_AAS | ST_XUDF);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_BB), ==,
                    ST_BB);
    g_assert_cmpuint(rxstat(qts, M), ==, 0);

    wr(qts, T, DATA, 0x5a);
    wr(qts, T, DATA, 0xa5);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & ST_ARDY, ==, 0);
    g_assert_cmpuint(rxstat(qts, M), ==, 0);
    qtest_clock_step(qts, 20000);       /* 20 us: 160 periods of M's SCL */
    g_assert_cmpuint(rxstat(qts, M), ==, 2);
    g_assert_cmphex(rd(qts, M, DATA), ==, 0x5a);
    g_assert_cmphex(rd(qts, M, DATA), ==, 0xa5);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & ST_BF, ==, ST_BF);
    qtest_quit(qts);
}

/*
 * A write of the register pointer at OA3, then a repeated START for the
 * read (format (c), TRM 12.1.3.2.2.4): AAS and ACTOA stay, the target
 * turns transmitter.
 */
static void test_repeated_start(void)
{
    QTestState *qts = init();

    wr(qts, T, DATA, 0xc1);
    wr(qts, T, DATA, 0xc2);
    m_start_write(qts, OWN3, 1, false);
    wr(qts, M, DATA, 0x07);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);
    g_assert_cmphex(rd(qts, T, ACTOA), ==, 8);
    g_assert_cmpuint(rxstat(qts, T), ==, 1);

    wr(qts, M, IRQSTATUS, 0xffff);
    wr(qts, M, CNT, 2);
    wr(qts, M, CON, CON_EN | CON_MST | CON_STT | CON_STP);
    g_assert_cmphex(rd(qts, M, DATA), ==, 0xc1);
    g_assert_cmphex(rd(qts, M, DATA), ==, 0xc2);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);
    g_assert_cmphex(rd(qts, T, DATA), ==, 0x07);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & (ST_AAS | ST_BF), ==, ST_BF);
    g_assert_cmphex(rd(qts, T, ACTOA), ==, 0);
    qtest_quit(qts);
}

/*
 * SBLOCK (TRM 12.1.3.3.2.2): with OA0_EN the clock is blocked after the
 * address phase at OA, until the host clears the bit; OA1_EN does not
 * block an access at OA.
 */
static void test_sblock(void)
{
    QTestState *qts = init();

    wr(qts, T, SBLOCK, 2);
    m_start_write(qts, OWN0, 1, true);
    wr(qts, M, DATA, 0x42);
    g_assert_cmpuint(rxstat(qts, T), ==, 1);
    g_assert_cmphex(rd(qts, T, DATA), ==, 0x42);

    wr(qts, T, SBLOCK, 1);
    m_start_write(qts, OWN0, 2, true);
    wr(qts, M, DATA, 0x5a);
    wr(qts, M, DATA, 0xa5);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & ST_AAS, ==, ST_AAS);
    g_assert_cmpuint(rxstat(qts, T), ==, 0);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_BB), ==,
                    ST_BB);
    wr(qts, T, SBLOCK, 0);
    g_assert_cmpuint(rxstat(qts, T), ==, 2);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_BB), ==,
                    ST_ARDY);
    g_assert_cmphex(rd(qts, T, DATA), ==, 0x5a);
    g_assert_cmphex(rd(qts, T, DATA), ==, 0xa5);
    qtest_quit(qts);
}

/* The general call (address 0): GC (W1C) and AAS, the byte received */
static void test_general_call(void)
{
    QTestState *qts = init();

    m_start_write(qts, 0x00, 1, true);
    wr(qts, M, DATA, 0x06);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & (ST_GC | ST_BF | ST_AAS),
                    ==, ST_GC | ST_BF);
    g_assert_cmphex(rd(qts, T, DATA), ==, 0x06);
    wr(qts, T, IRQSTATUS_RAW, ST_GC);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & ST_GC, ==, 0);
    qtest_quit(qts);
}

/* The bus controller's address is NACKed */
static void expect_nack(QTestState *qts, uint8_t addr)
{
    m_start_write(qts, addr, 1, true);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & ST_NACK, ==, ST_NACK);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & (ST_AAS | ST_GC), ==, 0);
    g_assert_cmphex(rd(qts, T, ACTOA), ==, 0);
}

/*
 * Not addressed: another address; the target disabled (I2C_EN 0); a
 * controller (MST 1); the own address in 10-bit mode (XOA0).
 */
static void test_not_addressed(void)
{
    QTestState *qts = init();

    expect_nack(qts, 0x40);
    wr(qts, T, CON, 0);
    expect_nack(qts, OWN0);
    wr(qts, T, CON, CON_EN | CON_MST);
    expect_nack(qts, OWN0);
    wr(qts, T, CON, CON_EN | CON_XOA0);
    expect_nack(qts, OWN0);
    /* the other own addresses stay 7-bit */
    m_start_write(qts, OWN2, 1, true);
    wr(qts, M, DATA, 0x99);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);
    g_assert_cmphex(rd(qts, T, DATA), ==, 0x99);
    qtest_quit(qts);
}

/*
 * A soft reset of the target while it holds SCL (SBLOCK) ends its access:
 * the bus controller's next byte is NACKed.
 */
static void test_reset_releases(void)
{
    QTestState *qts = init();

    wr(qts, T, SBLOCK, 1);
    m_start_write(qts, OWN0, 2, true);
    wr(qts, M, DATA, 0x01);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==, 0);
    wr(qts, T, SYSC, SYSC_SRST);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & ST_NACK, ==, ST_NACK);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & ST_AAS, ==, 0);
    g_assert_cmphex(rd(qts, T, ACTOA), ==, 0);
    qtest_quit(qts);
}

/*
 * After the STOP of its own access as bus controller the hardware has
 * cleared STT, STP and MST and the module is a target receiver again
 * (TRM 12.1.3.4.1.1.3, Figures 12-19 to 12-22): main_i2c2 writes to an
 * absent address on its own bus (NACK, STOP), then main_i2c1 addresses it
 * at OA and it receives.
 */
static void test_after_stop(void)
{
    QTestState *qts = init();

    wr(qts, T, SA, 0x7f);
    wr(qts, T, CNT, 1);
    wr(qts, T, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
    wr(qts, T, DATA, 0x11);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & ST_NACK, ==, ST_NACK);
    g_assert_cmphex(rd(qts, T, CON) & (CON_EN | CON_MST | CON_STT | CON_STP),
                    ==, CON_EN);
    wr(qts, T, BUF, BUF_RXFIFO_CLR | BUF_TXFIFO_CLR);
    wr(qts, T, IRQSTATUS, 0xffff);

    m_start_write(qts, OWN0, 1, true);
    wr(qts, M, DATA, 0x77);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & ST_BF, ==, ST_BF);
    g_assert_cmpuint(rxstat(qts, T), ==, 1);
    g_assert_cmphex(rd(qts, T, DATA), ==, 0x77);
    qtest_quit(qts);
}

/*
 * In the target modes the module generates no clock (TRM 12.1.3.2.2.7,
 * 12.1.3.3.2.1): with bus timing on, the target's own PSC/SCLL/SCLH (the
 * slowest, about 1.4 ms per SCL period) do not slow the access; the bus
 * controller's (reset values: 12 SYS_CLK periods, 125 ns) alone give its
 * time: a START with the address, two bytes and the STOP, 29 SCL periods.
 */
static void test_no_clock(void)
{
    QTestState *qts = init_timing("on");

    wr(qts, T, CON, 0);
    wr(qts, T, PSC, 0xff);
    wr(qts, T, SCLL, 0xff);
    wr(qts, T, SCLH, 0xff);
    wr(qts, T, CON, CON_EN);

    m_start_write(qts, OWN0, 2, true);
    wr(qts, M, DATA, 0x12);
    wr(qts, M, DATA, 0x34);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & ST_ARDY, ==, 0);
    qtest_clock_step(qts, 20000);       /* 20 us: 160 periods of M's SCL */
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);
    g_assert_cmpuint(rxstat(qts, T), ==, 2);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & ST_BF, ==, ST_BF);
    g_assert_cmphex(rd(qts, T, DATA), ==, 0x12);
    g_assert_cmphex(rd(qts, T, DATA), ==, 0x34);
    qtest_quit(qts);
}

/* main_i2c2's own address OA in 10-bit mode */
#define OWN10    0x2a5

static void t_own10(QTestState *qts)
{
    wr(qts, T, CON, CON_EN | CON_XOA0);
    wr(qts, T, OA, OWN10);
}

/* The bus controller starts a 10-bit write of @n bytes to @addr */
static void m_start_write10(QTestState *qts, uint16_t addr, int n, bool stop)
{
    wr(qts, M, BUF, BUF_RXFIFO_CLR | BUF_TXFIFO_CLR);
    wr(qts, M, IRQSTATUS, 0xffff);
    wr(qts, M, SA, addr);
    wr(qts, M, CNT, n);
    wr(qts, M, CON, CON_EN | CON_MST | CON_TRX | CON_XSA | CON_STT |
       (stop ? CON_STP : 0));
}

static void expect_nack10(QTestState *qts, uint16_t addr)
{
    m_start_write10(qts, addr, 1, true);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_NACK | ST_ARDY), ==,
                    ST_NACK | ST_ARDY);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & (ST_AAS | ST_GC | ST_BF),
                    ==, 0);
    g_assert_cmphex(rd(qts, T, ACTOA), ==, 0);
    g_assert_cmpuint(rxstat(qts, T), ==, 0);
}

/*
 * 10-bit write (TRM 12.1.3.2.2.4.1, Figure 12-10 (b)): the controller
 * with XSA sends 11110XX0 and the address's last 8 bits; the target with
 * XOA0 is addressed only when both match its OA (AAS, ACTOA 1, the data
 * bytes in its RX FIFO, BF and ARDY at the STOP). The same low byte with
 * other XX bits, the same XX with another low byte, and the 7-bit address
 * of OA's low bits are NACKed and leave the target unaddressed; the 7-bit
 * own addresses OA1-3 still answer beside it.
 */
static void test_ten_bit_write(void)
{
    QTestState *qts = init();
    uint16_t s;

    t_own10(qts);
    expect_nack10(qts, 0x1a5);          /* XX 01: another first byte */
    expect_nack10(qts, 0x2a4);          /* XX 10, low byte 0xA4 */
    expect_nack10(qts, 0x0a5);
    expect_nack(qts, OWN10 & 0x7f);     /* 7-bit 0x25 */

    m_start_write10(qts, OWN10, 3, true);
    s = rd(qts, T, IRQSTATUS_RAW);
    g_assert_cmphex(s & (ST_AAS | ST_BB | ST_GC), ==, ST_AAS | ST_BB);
    g_assert_cmphex(rd(qts, T, ACTOA), ==, 1);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & ST_NACK, ==, 0);
    for (int i = 0; i < 3; i++) {
        wr(qts, M, DATA, 0x51 + i);
    }
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK | ST_BB),
                    ==, ST_ARDY);
    s = rd(qts, T, IRQSTATUS_RAW);
    g_assert_cmphex(s & (ST_AAS | ST_BB | ST_BF | ST_ARDY), ==,
                    ST_BF | ST_ARDY);
    g_assert_cmphex(rd(qts, T, ACTOA), ==, 0);
    g_assert_cmpuint(rxstat(qts, T), ==, 3);
    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(rd(qts, T, DATA), ==, 0x51 + i);
    }

    /* a 7-bit own address beside the 10-bit one */
    wr(qts, T, IRQSTATUS, 0xffff);
    m_start_write(qts, OWN1, 1, true);
    wr(qts, M, DATA, 0x66);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);
    g_assert_cmphex(rd(qts, T, DATA), ==, 0x66);
    qtest_quit(qts);
}

/*
 * 10-bit read (TRM 12.1.3.2.2.4.1: with R/W_ 1 the byte after 11110XX1 is
 * the target's data): a 10-bit write of one byte without STP, then a
 * repeated START with TRX 0 reads the target's TX FIFO; the target keeps
 * AAS and ACTOA through the repeated START. A 10-bit read with no 10-bit
 * write before it (after a STOP) is NACKed.
 */
static void test_ten_bit_read(void)
{
    QTestState *qts = init();

    t_own10(qts);
    wr(qts, T, DATA, 0xd1);
    wr(qts, T, DATA, 0xd2);

    m_start_write10(qts, OWN10, 1, false);
    wr(qts, M, DATA, 0x0c);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);
    g_assert_cmphex(rd(qts, T, ACTOA), ==, 1);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & (ST_AAS | ST_BB), ==,
                    ST_AAS | ST_BB);
    g_assert_cmpuint(rxstat(qts, T), ==, 1);

    wr(qts, M, IRQSTATUS, 0xffff);
    wr(qts, M, CNT, 2);
    wr(qts, M, CON, CON_EN | CON_MST | CON_XSA | CON_STT | CON_STP);
    g_assert_cmphex(rd(qts, M, DATA), ==, 0xd1);
    g_assert_cmphex(rd(qts, M, DATA), ==, 0xd2);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_ARDY | ST_NACK), ==,
                    ST_ARDY);
    g_assert_cmphex(rd(qts, T, DATA), ==, 0x0c);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & (ST_AAS | ST_BF | ST_BB),
                    ==, ST_BF);
    g_assert_cmphex(rd(qts, T, ACTOA), ==, 0);

    /* 11110XX1 alone, after the STOP: not addressed, NACK */
    wr(qts, T, IRQSTATUS, 0xffff);
    wr(qts, T, DATA, 0xd3);
    wr(qts, M, BUF, BUF_RXFIFO_CLR | BUF_TXFIFO_CLR);
    wr(qts, M, IRQSTATUS, 0xffff);
    wr(qts, M, CNT, 1);
    wr(qts, M, CON, CON_EN | CON_MST | CON_XSA | CON_STT | CON_STP);
    g_assert_cmphex(rd(qts, M, IRQSTATUS_RAW) & (ST_NACK | ST_ARDY), ==,
                    ST_NACK | ST_ARDY);
    g_assert_cmpuint(rxstat(qts, M), ==, 0);
    g_assert_cmphex(rd(qts, T, IRQSTATUS_RAW) & (ST_AAS | ST_XUDF), ==, 0);
    g_assert_cmphex(rd(qts, T, ACTOA), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-i2c/target/receive", test_receive);
    qtest_add_func("/j784s4-i2c/target/receive-overrun",
                   test_receive_overrun);
    qtest_add_func("/j784s4-i2c/target/transmit", test_transmit);
    qtest_add_func("/j784s4-i2c/target/transmit-leftover",
                   test_transmit_leftover);
    qtest_add_func("/j784s4-i2c/target/transmit-xtrsh0",
                   test_transmit_xtrsh0);
    qtest_add_func("/j784s4-i2c/target/transmit-threshold-one",
                   test_transmit_threshold_one);
    qtest_add_func("/j784s4-i2c/target/stretch-time", test_stretch_time);
    qtest_add_func("/j784s4-i2c/target/repeated-start", test_repeated_start);
    qtest_add_func("/j784s4-i2c/target/sblock", test_sblock);
    qtest_add_func("/j784s4-i2c/target/general-call", test_general_call);
    qtest_add_func("/j784s4-i2c/target/not-addressed", test_not_addressed);
    qtest_add_func("/j784s4-i2c/target/reset-releases", test_reset_releases);
    qtest_add_func("/j784s4-i2c/target/after-stop", test_after_stop);
    qtest_add_func("/j784s4-i2c/target/no-clock", test_no_clock);
    qtest_add_func("/j784s4-i2c/target/ten-bit-write", test_ten_bit_write);
    qtest_add_func("/j784s4-i2c/target/ten-bit-read", test_ten_bit_read);
    return g_test_run();
}
