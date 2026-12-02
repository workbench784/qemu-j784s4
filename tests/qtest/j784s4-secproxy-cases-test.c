/*
 * QTest for the J784S4 main secure proxy (NAVSS0_SEC_PROXY_0,
 * hw/misc/ti-sec-proxy.c): two producers on one target queue and a
 * THREAD_CTL rewrite with messages in flight.
 *
 * TRM SPRUJ52E 10.2.6.1.1 (several producers, one consumer per queue),
 * 10.2.6.2.2.1 (credits), 10.2.6.2.2.2 (the private word names the
 * sending thread, the credit goes back to it), 10.2.6.2.12 (a thread
 * reset restores its credit count to the default); register workbook
 * J784S4_Registers_Public_20250808 sheet 204 THREAD_CTL_j MAX_CNT/QUEUE,
 * THREAD_DST_j THREAD, THREAD_STATUS_j MAX_CNT/CUR_CNT.
 *
 * Threads: 300 and 301 are in no allocation of TISCI's J784S4 sec_proxy
 * page (free); 11 is A72_2's response thread (inbound, 22 messages). The
 * SCFG registers are TIFS's (firewall 4704): the cases write them as
 * TIFS, as j784s4-secproxy-regs-test's queue-route does. These are the
 * model's cases, not independent ones.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define RT              0x32400000ULL
#define SCFG            0x32800000ULL
#define TARGET          0x32c00000ULL

#define THR(t)          (0x1000ULL * (t))
#define STATUS(t)       (RT + THR(t))
#define CTL(t)          (SCFG + 0x1000 + THR(t))
#define DST(t)          (SCFG + 0x1008 + THR(t))
#define DATA(t, w)      (TARGET + THR(t) + 4 * (w))

#define ST_ERROR        (1u << 31)
#define ST_CUR(v)       ((v) & 0xff)
#define CTL_DIR         (1u << 31)
#define CTL_MAX(n)      ((uint32_t)(n) << 16)

#define RX              11
#define PA              300
#define PB              301
#define QUEUE           0x55

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm");
}

/* An SCFG write as TIFS (Priv ID 202): the boot firewalls let only it in */
static void tifs_writel(QTestState *qts, uint64_t a, uint32_t v)
{
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", true);
    qtest_writel(qts, a, v);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", false);
}

static unsigned cur(QTestState *qts, int t)
{
    return ST_CUR(qtest_readl(qts, STATUS(t)));
}

/* Write a whole message (words 1..15, the last completes) to thread t */
static void send_msg(QTestState *qts, int t, uint32_t first)
{
    for (int w = 1; w <= 15; w++) {
        qtest_writel(qts, DATA(t, w), first + w - 1);
    }
}

/*
 * Read the pending message of thread 11: its private word must name
 * @src, its words must be those of send_msg(@first); the read of the
 * last word completes it.
 */
static void take_msg(QTestState *qts, int src, uint32_t first)
{
    g_assert_cmphex(qtest_readl(qts, DATA(RX, 0)), ==, src);
    for (int w = 1; w <= 15; w++) {
        g_assert_cmphex(qtest_readl(qts, DATA(RX, w)), ==, first + w - 1);
    }
}

/* Thread @t outbound with @max credits on QUEUE, its destination 11 */
static void producer(QTestState *qts, int t, unsigned max)
{
    g_assert_cmphex(qtest_readl(qts, STATUS(t)), ==, 0);
    tifs_writel(qts, CTL(t), CTL_MAX(max) | QUEUE);
    tifs_writel(qts, DST(t), RX);
    g_assert_cmphex(qtest_readl(qts, CTL(t)), ==, CTL_MAX(max) | QUEUE);
    g_assert_cmphex(qtest_readl(qts, DST(t)), ==, RX);
    g_assert_cmphex(qtest_readl(qts, STATUS(t)), ==, CTL_MAX(max) | max);
}

/* Thread 11 reads QUEUE; returns its THREAD_CTL as it was */
static uint32_t consumer(QTestState *qts)
{
    uint32_t ctl = qtest_readl(qts, CTL(RX));

    g_assert_cmphex(ctl & CTL_DIR, ==, CTL_DIR);
    tifs_writel(qts, CTL(RX), (ctl & ~0xffffu) | QUEUE);
    g_assert_cmpuint(cur(qts, RX), ==, 0);
    return ctl;
}

/*
 * Two producers, one queue (TRM 10.2.6.1.1, 10.2.6.2.2.1-2): threads 300
 * (2 credits) and 301 (1 credit) send to thread 11. The messages are read
 * in the order sent; the private word of each names its sender and the
 * credit goes back to that thread only. A producer with no credit keeps
 * its message and does not hold the other one up; the kept message goes
 * when it is completed again with a credit back.
 */
static void test_two_producers(void)
{
    QTestState *qts = start();

    producer(qts, PA, 2);
    producer(qts, PB, 1);
    consumer(qts);

    send_msg(qts, PA, 0xa100);
    g_assert_cmpuint(cur(qts, PA), ==, 1);
    g_assert_cmpuint(cur(qts, PB), ==, 1);
    send_msg(qts, PB, 0xb100);
    g_assert_cmpuint(cur(qts, PA), ==, 1);
    g_assert_cmpuint(cur(qts, PB), ==, 0);
    g_assert_cmpuint(cur(qts, RX), ==, 2);

    /* 301 has no credit: its second message stays, 300 still sends */
    send_msg(qts, PB, 0xb200);
    g_assert_cmpuint(cur(qts, RX), ==, 2);
    g_assert_cmpuint(cur(qts, PB), ==, 0);
    g_assert_cmphex(qtest_readl(qts, STATUS(PB)) & ST_ERROR, ==, 0);
    send_msg(qts, PA, 0xa200);
    g_assert_cmpuint(cur(qts, PA), ==, 0);
    g_assert_cmpuint(cur(qts, RX), ==, 3);

    /* 300's first: the credit is 300's, not 301's */
    take_msg(qts, PA, 0xa100);
    g_assert_cmpuint(cur(qts, RX), ==, 2);
    g_assert_cmpuint(cur(qts, PA), ==, 1);
    g_assert_cmpuint(cur(qts, PB), ==, 0);
    /* 301's first: now 301 has its credit */
    take_msg(qts, PB, 0xb100);
    g_assert_cmpuint(cur(qts, RX), ==, 1);
    g_assert_cmpuint(cur(qts, PA), ==, 1);
    g_assert_cmpuint(cur(qts, PB), ==, 1);

    /* 301's kept message goes when its last word is written again */
    qtest_writel(qts, DATA(PB, 15), 0xb200 + 14);
    g_assert_cmpuint(cur(qts, PB), ==, 0);
    g_assert_cmpuint(cur(qts, RX), ==, 2);

    take_msg(qts, PA, 0xa200);
    g_assert_cmpuint(cur(qts, PA), ==, 2);
    g_assert_cmpuint(cur(qts, PB), ==, 0);
    take_msg(qts, PB, 0xb200);
    g_assert_cmpuint(cur(qts, RX), ==, 0);
    g_assert_cmphex(qtest_readl(qts, STATUS(PA)), ==, CTL_MAX(2) | 2);
    g_assert_cmphex(qtest_readl(qts, STATUS(PB)), ==, CTL_MAX(1) | 1);
    /* nothing pending: an empty message, no source */
    g_assert_cmphex(qtest_readl(qts, DATA(RX, 0)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DATA(RX, 1)), ==, 0);
    qtest_quit(qts);
}

/*
 * THREAD_CTL rewritten with messages in flight (TRM 10.2.6.2.12: software
 * resets a thread "to restore" its credit count "back to the default";
 * sheet 204 THREAD_CTL_j MAX_CNT). Thread 300 has 3 credits and two
 * messages unread on thread 11. A rewrite of its THREAD_CTL loads the
 * credit count with MAX_CNT again; the two messages stay readable on
 * thread 11 and their credits, coming back, do not take the count above
 * MAX_CNT. A rewrite with a smaller MAX_CNT gives that count, and the
 * returns stop there. The inbound thread's count is its pending messages
 * and is not touched by either rewrite.
 * (When the count takes MAX_CNT, at the write or at a thread reset, TI
 * does not say: the HW-VERIFY(tisci) at the write in ti-sec-proxy.c.)
 */
static void test_ctl_rewrite_in_flight(void)
{
    QTestState *qts = start();
    uint32_t ctl_rx;

    producer(qts, PA, 3);
    ctl_rx = consumer(qts);

    send_msg(qts, PA, 0xc100);
    send_msg(qts, PA, 0xc200);
    g_assert_cmphex(qtest_readl(qts, STATUS(PA)), ==, CTL_MAX(3) | 1);
    g_assert_cmpuint(cur(qts, RX), ==, 2);

    /* the same value written again: the default count, 3 */
    tifs_writel(qts, CTL(PA), CTL_MAX(3) | QUEUE);
    g_assert_cmphex(qtest_readl(qts, STATUS(PA)), ==, CTL_MAX(3) | 3);
    g_assert_cmpuint(cur(qts, RX), ==, 2);
    /* the messages in flight are read; the count stays at MAX_CNT */
    take_msg(qts, PA, 0xc100);
    g_assert_cmpuint(cur(qts, PA), ==, 3);
    take_msg(qts, PA, 0xc200);
    g_assert_cmpuint(cur(qts, PA), ==, 3);
    g_assert_cmpuint(cur(qts, RX), ==, 0);

    /* a smaller MAX_CNT with three in flight */
    for (int n = 0; n < 3; n++) {
        send_msg(qts, PA, 0xd100 + 0x100 * n);
    }
    g_assert_cmpuint(cur(qts, PA), ==, 0);
    g_assert_cmpuint(cur(qts, RX), ==, 3);
    tifs_writel(qts, CTL(PA), CTL_MAX(1) | QUEUE);
    g_assert_cmphex(qtest_readl(qts, STATUS(PA)), ==, CTL_MAX(1) | 1);
    g_assert_cmpuint(cur(qts, RX), ==, 3);
    send_msg(qts, PA, 0xd400);
    g_assert_cmpuint(cur(qts, PA), ==, 0);
    g_assert_cmpuint(cur(qts, RX), ==, 4);
    for (int n = 0; n < 4; n++) {
        take_msg(qts, PA, 0xd100 + 0x100 * n);
        g_assert_cmpuint(cur(qts, PA), ==, 1);
    }
    g_assert_cmpuint(cur(qts, RX), ==, 0);

    /* the inbound thread's THREAD_CTL rewritten: its count is not reset */
    send_msg(qts, PA, 0xe100);
    g_assert_cmpuint(cur(qts, RX), ==, 1);
    tifs_writel(qts, CTL(RX), (ctl_rx & ~0xffffu) | QUEUE);
    g_assert_cmpuint(cur(qts, RX), ==, 1);
    take_msg(qts, PA, 0xe100);
    g_assert_cmpuint(cur(qts, RX), ==, 0);
    g_assert_cmphex(qtest_readl(qts, STATUS(PA)), ==, CTL_MAX(1) | 1);
    g_assert_cmphex(qtest_readl(qts, STATUS(PA)) & ST_ERROR, ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-secproxy-cases/two-producers",
                   test_two_producers);
    qtest_add_func("/j784s4-secproxy-cases/ctl-rewrite-in-flight",
                   test_ctl_rewrite_in_flight);
    return g_test_run();
}
