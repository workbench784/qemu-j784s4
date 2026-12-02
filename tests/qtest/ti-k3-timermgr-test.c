/*
 * QTest for the TI K3 NAVSS Timer Manager (NAVSS0_TIMERMGR_0/1) on the
 * j784s4-evm machine
 *
 * Expected values: TRM SPRUJ52E 11.2 (counter, SETUP relative to the
 * count, expiry when the count is greater, SET re-arm, MASS_ENABLE,
 * MAX_TIMER, rollover) and the register workbook sheets 205/206 (resets,
 * fields); the page stride from TI's PDK CSL cslr_timer_mgr.h (page *
 * 1000h + entry * 100h). The tick is 200 MHz (EON_TICK_EVT). The OES
 * event route through TISCI and the INTA: ti-k3-navss-test.c
 * /ti-k3-navss/timermgr-oes-route.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define TM_CFG(i)           (0x30e80000ULL + 0x1000ULL * (i))
#define TM_OES(i, n)        (0x30f00000ULL + 0x1000ULL * (i) + 4ULL * (n))
#define TM_TIMERS(i)        (0x32200000ULL + 0x40000ULL * (i))
#define TM_SETUP(i, n)      (TM_TIMERS(i) + 0x1000ULL * ((n) >> 4) + \
                             0x100ULL * ((n) & 15))
#define TM_CONTROL(i, n)    (TM_SETUP(i, n) + 4)
#define TM_ALIAS64K(i, n)   (0x4a22000000ULL + 0x400000ULL * (i) + \
                             0x10000ULL * ((n) >> 4) + 0x100ULL * ((n) & 15))
#define VIRT_ALIAS(n, a)    (0x4b00000000ULL + 0x10000000ULL * (n) + \
                             ((a) - 0x30000000ULL))

#define PID                 0x000
#define CNTL                0x004
#define COUNTER             0x008
#define TIMEOUT_STATUS0     0x0a0
#define TIMEOUT_STATUS1     0x0a4
#define TIMEOUT_BANK0       0x0a8
#define STATUS(j)           (0x100 + 4 * (j))

#define TICK_NS             5

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm");
}

static uint32_t rd(QTestState *qts, int i, uint32_t off)
{
    return qtest_readl(qts, TM_CFG(i) + off);
}

static void ticks(QTestState *qts, uint64_t n)
{
    qtest_clock_step(qts, n * TICK_NS);
}

/* Resets of both instances (sheets 205, 206) and their views */
static void test_resets(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 2; i++) {
        g_assert_cmphex(rd(qts, i, PID), ==, 0x66f82901);
        g_assert_cmphex(rd(qts, i, CNTL), ==, 0x7fe);
        g_assert_cmphex(rd(qts, i, COUNTER), ==, 0);
        g_assert_cmphex(rd(qts, i, TIMEOUT_STATUS0), ==, 0);
        g_assert_cmphex(rd(qts, i, TIMEOUT_STATUS1), ==, 0);
        g_assert_cmphex(rd(qts, i, TIMEOUT_BANK0), ==, 0);
        g_assert_cmphex(rd(qts, i, STATUS(0)), ==, 0);
        g_assert_cmphex(rd(qts, i, STATUS(31)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, TM_OES(i, 0)), ==, 0xffff);
        g_assert_cmphex(qtest_readl(qts, TM_OES(i, 1023)), ==, 0xffff);
        g_assert_cmphex(qtest_readl(qts, TM_SETUP(i, 1023)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, TM_CONTROL(i, 1023)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, VIRT_ALIAS(15, TM_CFG(i))), ==,
                        0x66f82901);
    }
    /* PID, COUNTER, TIMEOUT_STATUS0/1, BANK0 and STATUS_j are R only */
    qtest_writel(qts, TM_CFG(0) + PID, 0);
    qtest_writel(qts, TM_CFG(0) + COUNTER, 0x1234);
    qtest_writel(qts, TM_CFG(0) + TIMEOUT_STATUS0, 0xffffffff);
    qtest_writel(qts, TM_CFG(0) + TIMEOUT_STATUS1, 0xffffffff);
    qtest_writel(qts, TM_CFG(0) + TIMEOUT_BANK0, 0xffffffff);
    qtest_writel(qts, TM_CFG(0) + STATUS(5), 0xffffffff);
    g_assert_cmphex(rd(qts, 0, PID), ==, 0x66f82901);
    g_assert_cmphex(rd(qts, 0, COUNTER), ==, 0);
    g_assert_cmphex(rd(qts, 0, TIMEOUT_STATUS0), ==, 0);
    g_assert_cmphex(rd(qts, 0, TIMEOUT_STATUS1), ==, 0);
    g_assert_cmphex(rd(qts, 0, TIMEOUT_BANK0), ==, 0);
    g_assert_cmphex(rd(qts, 0, STATUS(5)), ==, 0);
    /* CNTL: 31:13 and 11 reserved, MASS_ENABLE (12) reads 0 */
    qtest_writel(qts, TM_CFG(1) + CNTL, 0xffffeffe);
    g_assert_cmphex(rd(qts, 1, CNTL), ==, 0x7fe);
    /* OES 15:0 R/W, 31:16 reserved */
    qtest_writel(qts, TM_OES(0, 5), 0xabcd1234);
    g_assert_cmphex(qtest_readl(qts, TM_OES(0, 5)), ==, 0x1234);
    g_assert_cmphex(qtest_readl(qts, VIRT_ALIAS(3, TM_OES(0, 5))), ==,
                    0x1234);
    /* CONTROL: SET and TIMER_EXPIRED never read back from a write */
    qtest_writel(qts, TM_CONTROL(0, 17), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 17)), ==, 0x101);
    /* the views: VIRT_ALIAS and ALIAS64K show the same timer */
    qtest_writel(qts, TM_SETUP(0, 17), 0x1234);
    g_assert_cmphex(qtest_readl(qts, TM_ALIAS64K(0, 17)), ==, 0x1234);
    g_assert_cmphex(qtest_readl(qts, VIRT_ALIAS(7, TM_SETUP(0, 17))), ==,
                    0x1234);
    qtest_writel(qts, TM_ALIAS64K(1, 1023), 77);
    g_assert_cmphex(qtest_readl(qts, TM_SETUP(1, 1023)), ==, 77);
    qtest_writel(qts, TM_ALIAS64K(1, 1023) + 4, 0x100);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(1, 1023)), ==, 0x100);
    g_assert_cmphex(qtest_readl(qts, VIRT_ALIAS(0, TM_CONTROL(1, 1023))),
                    ==, 0x100);
    /* 8/16/64-bit accesses: slices of the 32-bit registers, merged writes */
    g_assert_cmphex(qtest_readb(qts, TM_CFG(0) + CNTL), ==, 0xfe);
    g_assert_cmphex(qtest_readw(qts, TM_CFG(0) + CNTL), ==, 0x7fe);
    g_assert_cmphex(qtest_readb(qts, TM_CFG(0) + PID + 3), ==, 0x66);
    g_assert_cmphex(qtest_readq(qts, TM_CFG(0) + PID), ==,
                    0x000007fe66f82901ULL);
    qtest_writeb(qts, TM_OES(0, 6) + 1, 0x12);
    g_assert_cmphex(qtest_readl(qts, TM_OES(0, 6)), ==, 0x12ff);
    qtest_writew(qts, TM_SETUP(0, 18) + 2, 0xbeef);
    g_assert_cmphex(qtest_readl(qts, TM_SETUP(0, 18)), ==, 0xbeef0000);
    /* instance 1 is its own */
    g_assert_cmphex(qtest_readl(qts, TM_SETUP(1, 17)), ==, 0);
    qtest_quit(qts);
}

/* COUNTER counts the tick only while CNTL.ENABLE is 1 */
static void test_counter(void)
{
    QTestState *qts = start();

    ticks(qts, 1000);
    g_assert_cmphex(rd(qts, 0, COUNTER), ==, 0);
    qtest_writel(qts, TM_CFG(0) + CNTL, 0x7ff);
    ticks(qts, 1000);
    g_assert_cmphex(rd(qts, 0, COUNTER), ==, 1000);
    g_assert_cmphex(rd(qts, 1, COUNTER), ==, 0);
    qtest_writel(qts, TM_CFG(0) + CNTL, 0x7fe);
    ticks(qts, 1000);
    g_assert_cmphex(rd(qts, 0, COUNTER), ==, 1000);
    qtest_writel(qts, TM_CFG(0) + CNTL, 0x7ff);
    ticks(qts, 24);
    g_assert_cmphex(rd(qts, 0, COUNTER), ==, 1024);
    qtest_quit(qts);
}

/*
 * A timer expires when the count is greater than count-at-set + SETUP;
 * the quick-read registers, STATUS_j and the bank bits follow.
 */
static void test_expiry_status(void)
{
    QTestState *qts = start();

    qtest_writel(qts, TM_SETUP(0, 40), 100);
    qtest_writel(qts, TM_CONTROL(0, 40), 1);
    /* disabled manager: no expiry */
    ticks(qts, 500);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 40)), ==, 1);
    qtest_writel(qts, TM_CFG(0) + CNTL, 0x7ff);
    ticks(qts, 100);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 40)), ==, 1);
    g_assert_cmphex(rd(qts, 0, TIMEOUT_STATUS0), ==, 0);
    ticks(qts, 1);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 40)), ==, 5);
    g_assert_cmphex(rd(qts, 0, STATUS(1)), ==, 1u << 8);
    g_assert_cmphex(rd(qts, 0, TIMEOUT_STATUS0), ==,
                    (1u << 23) | (40u << 12) | 1);
    g_assert_cmphex(rd(qts, 0, TIMEOUT_STATUS1), ==, 0);
    g_assert_cmphex(rd(qts, 0, TIMEOUT_BANK0), ==, 1u << 1);
    /* stays expired (no AUTO_RESET) */
    ticks(qts, 1000);
    g_assert_cmphex(rd(qts, 0, TIMEOUT_STATUS0) & 0xfff, ==, 1);

    /* three more, expiring in the order 1023, 3, 900 */
    qtest_writel(qts, TM_SETUP(0, 3), 20);
    qtest_writel(qts, TM_SETUP(0, 900), 30);
    qtest_writel(qts, TM_SETUP(0, 1023), 10);
    qtest_writel(qts, TM_CONTROL(0, 3), 1);
    qtest_writel(qts, TM_CONTROL(0, 900), 1);
    qtest_writel(qts, TM_CONTROL(0, 1023), 1);
    ticks(qts, 31);
    g_assert_cmphex(rd(qts, 0, TIMEOUT_STATUS0), ==,
                    (1u << 23) | (40u << 12) | 4);
    g_assert_cmphex(rd(qts, 0, TIMEOUT_STATUS1), ==,
                    (1u << 23) | (3u << 12) | (1u << 11) | 1023);
    g_assert_cmphex(rd(qts, 0, STATUS(0)), ==, 1u << 3);
    g_assert_cmphex(rd(qts, 0, STATUS(28)), ==, 1u << 4);
    g_assert_cmphex(rd(qts, 0, STATUS(31)), ==, 1u << 31);
    g_assert_cmphex(rd(qts, 0, TIMEOUT_BANK0), ==,
                    (1u << 0) | (1u << 1) | (1u << 28) | (1u << 31));
    /* disable the first: the slots move up */
    qtest_writel(qts, TM_CONTROL(0, 40), 0);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 40)), ==, 0);
    g_assert_cmphex(rd(qts, 0, TIMEOUT_STATUS0), ==,
                    (1u << 23) | (1023u << 12) | 3);
    g_assert_cmphex(rd(qts, 0, TIMEOUT_STATUS1), ==,
                    (1u << 23) | (900u << 12) | (1u << 11) | 3);
    g_assert_cmphex(rd(qts, 0, TIMEOUT_BANK0), ==,
                    (1u << 0) | (1u << 28) | (1u << 31));
    /* a SETUP write touches: re-armed from now, expiry cleared */
    qtest_writel(qts, TM_SETUP(0, 1023), 50);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 1023)), ==, 1);
    g_assert_cmphex(rd(qts, 0, TIMEOUT_STATUS0) & 0xfff, ==, 2);
    ticks(qts, 50);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 1023)), ==, 1);
    ticks(qts, 1);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 1023)), ==, 5);
    /* SET (write 3) re-arms from the kept SETUP */
    qtest_writel(qts, TM_CONTROL(0, 3), 3);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 3)), ==, 1);
    ticks(qts, 20);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 3)), ==, 1);
    ticks(qts, 1);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 3)), ==, 5);
    /* the other instance saw none of it */
    g_assert_cmphex(rd(qts, 1, TIMEOUT_STATUS0), ==, 0);
    qtest_quit(qts);
}

/* MAX_TIMER bounds the timers in use; MASS_ENABLE; CNTL while enabled */
static void test_max_timer(void)
{
    QTestState *qts = start();

    /* 16 timers: 0-15 */
    qtest_writel(qts, TM_CFG(0) + CNTL, 15 << 1);
    g_assert_cmphex(rd(qts, 0, CNTL), ==, 15 << 1);
    /* MASS_ENABLE reads 0 and enables 0..MAX_TIMER only */
    qtest_writel(qts, TM_CFG(0) + CNTL, (1 << 12) | (15 << 1));
    g_assert_cmphex(rd(qts, 0, CNTL), ==, 15 << 1);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 0)), ==, 1);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 15)), ==, 1);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 16)), ==, 0);
    /* with the old MAX_TIMER in the same write */
    qtest_writel(qts, TM_CFG(0) + CNTL, (1 << 12) | (31 << 1));
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 16)), ==, 0);
    g_assert_cmphex(rd(qts, 0, CNTL), ==, 31 << 1);
    qtest_writel(qts, TM_CFG(0) + CNTL, 15 << 1);
    for (int n = 0; n < 15; n++) {
        qtest_writel(qts, TM_CONTROL(0, n), 0);
    }
    /* timer 16 is past MAX_TIMER: it never expires */
    qtest_writel(qts, TM_SETUP(0, 15), 5);
    qtest_writel(qts, TM_SETUP(0, 16), 5);
    qtest_writel(qts, TM_CONTROL(0, 16), 1);
    qtest_writel(qts, TM_CFG(0) + CNTL, (15 << 1) | 1);
    ticks(qts, 10);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 15)), ==, 5);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 16)), ==, 1);
    g_assert_cmphex(rd(qts, 0, TIMEOUT_STATUS0), ==,
                    (1u << 23) | (15u << 12) | 1);
    /* MAX_TIMER does not change while ENABLE is 1 */
    qtest_writel(qts, TM_CFG(0) + CNTL, (1023 << 1) | 1);
    g_assert_cmphex(rd(qts, 0, CNTL), ==, (15 << 1) | 1);
    qtest_quit(qts);
}

/* Rollover: a timer set across FFFFFFFFh expires in the next epoch */
static void test_rollover(void)
{
    /* a 1 GHz tick (1 ns) so the wrap is 4.3 s of virtual time away */
    QTestState *qts = qtest_init("-machine j784s4-evm "
                                 "-global ti-k3-timermgr.tick-hz=1000000000");

    qtest_writel(qts, TM_CFG(0) + CNTL, 0x7ff);
    qtest_clock_step(qts, 0xffffff00ULL);
    g_assert_cmphex(rd(qts, 0, COUNTER), ==, 0xffffff00);
    qtest_writel(qts, TM_SETUP(0, 1), 0x200);
    qtest_writel(qts, TM_CONTROL(0, 1), 1);
    /* past the wrap, count 0x100: not yet */
    qtest_clock_step(qts, 0x200);
    g_assert_cmphex(rd(qts, 0, COUNTER), ==, 0x100);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 1)), ==, 1);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readl(qts, TM_CONTROL(0, 1)), ==, 5);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-k3-timermgr/resets", test_resets);
    qtest_add_func("/ti-k3-timermgr/counter", test_counter);
    qtest_add_func("/ti-k3-timermgr/expiry-status", test_expiry_status);
    qtest_add_func("/ti-k3-timermgr/max-timer", test_max_timer);
    qtest_add_func("/ti-k3-timermgr/rollover", test_rollover);
    return g_test_run();
}
