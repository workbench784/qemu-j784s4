/*
 * QTest: NAVSS0_SPINLOCK_0 loses its locks when its LPSC is powered off
 *
 * TRM SPRUJ52E 7.2.2.2: powering the spinlock module off loses the locks
 * (software powers it off only when no lock would be lost). The module is
 * on MAIN PSC0 LPSC 0, LPSC_main_alwayson (Table 5-11; TISCI device 316),
 * whose module reset is MAIN NAVSS's (Table 5-28). A GO into Disable
 * (module reset released) keeps the locks; a GO into SwRstDisable (module
 * reset asserted) frees every lock; back in Enable a lock is free again.
 * The NAVSS0 mailboxes take the same module reset (TRM 7.1.2.1 Table 7-3:
 * MAILBOX0_RST is MODSS_RST, source LPSC): SwRstDisable empties their
 * queues and clears their interrupt enables, Disable keeps them.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define PSC0                0x00400000
#define PSC_PTCMD           (PSC0 + 0x120)
#define PSC_MDSTAT0         (PSC0 + 0x800)
#define PSC_MDCTL0          (PSC0 + 0xa00)
#define SPINLOCK            0x30e00000
#define SL_SYSSTATUS        (SPINLOCK + 0x014)
#define SL_LOCK(j)          (SPINLOCK + 0x800 + 4 * (j))
#define SL_NUM_LOCKS_8      0x08000000u     /* 256 locks = 8 groups */
#define MBOX0_C0            0x31f80000      /* NAVSS0_MAILBOX_0 cluster 0 */
#define MBOX1_C11           0x31f9b000      /* NAVSS0_MAILBOX1_0 cluster 11 */
#define MB_MESSAGE(b, m)    ((b) + 0x40 + 4 * (m))
#define MB_MSG_STATUS(b, m) ((b) + 0xc0 + 4 * (m))
#define MB_IRQ_EN_SET(b, u) ((b) + 0x108 + 0x10 * (u))
#define MBX(m, k)           ((m) ? 0x31f90000ULL + (k) * 0x1000 : \
                                   0x31f80000ULL + (k) * 0x1000)
#define MBX_MESSAGE(q)      (0x040 + 4 * (q))
#define MBX_MSG_STATUS(q)   (0x0c0 + 4 * (q))
#define MBX_IRQ_RAW(u)      (0x100 + 0x10 * (u))
#define MBX_IRQ_EN_SET(u)   (0x108 + 0x10 * (u))
#define MBX_NEWMSG(q)       (1u << (2 * (q)))

static void lpsc0_go(QTestState *qts, uint32_t next)
{
    qtest_writel(qts, PSC_MDCTL0, next);
    qtest_writel(qts, PSC_PTCMD, 1);        /* GO, power domain 0 */
    g_assert_cmphex(qtest_readl(qts, PSC_MDSTAT0) & 0x1f, ==, next);
}

static void test_lpsc_off_frees(void)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off "
                                 "-machine j784s4-evm,ctrlmmr-lock=off");

    g_assert_cmphex(qtest_readl(qts, PSC_MDSTAT0) & 0x1f, ==, 3);
    g_assert_cmphex(qtest_readl(qts, SL_SYSSTATUS), ==, SL_NUM_LOCKS_8);
    /* lock 0 (group 0) and lock 40 (group 1) taken */
    g_assert_cmphex(qtest_readl(qts, SL_LOCK(0)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SL_LOCK(40)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SL_SYSSTATUS), ==, SL_NUM_LOCKS_8 | 3);

    /* Disable: clock off, module reset released: the locks are kept */
    lpsc0_go(qts, 2);
    g_assert_cmphex(qtest_readl(qts, SL_SYSSTATUS), ==, SL_NUM_LOCKS_8 | 3);
    g_assert_cmphex(qtest_readl(qts, SL_LOCK(0)), ==, 1);

    /* SwRstDisable: the module reset asserted, every lock lost */
    lpsc0_go(qts, 0);
    g_assert_cmphex(qtest_readl(qts, SL_SYSSTATUS), ==, SL_NUM_LOCKS_8);

    /* Enable again: lock 0 is free, a read takes it */
    lpsc0_go(qts, 3);
    g_assert_cmphex(qtest_readl(qts, SL_SYSSTATUS), ==, SL_NUM_LOCKS_8);
    g_assert_cmphex(qtest_readl(qts, SL_LOCK(0)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SL_LOCK(40)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SL_SYSSTATUS), ==, SL_NUM_LOCKS_8 | 3);
    qtest_quit(qts);
}

/* A GO that leaves LPSC 0 in Enable is no module reset: locks kept */
static void test_lpsc_enable_go_keeps(void)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off "
                                 "-machine j784s4-evm,ctrlmmr-lock=off");

    g_assert_cmphex(qtest_readl(qts, SL_LOCK(255)), ==, 0);
    lpsc0_go(qts, 3);
    g_assert_cmphex(qtest_readl(qts, SL_SYSSTATUS), ==,
                    SL_NUM_LOCKS_8 | 0x80);
    g_assert_cmphex(qtest_readl(qts, SL_LOCK(255)), ==, 1);
    qtest_quit(qts);
}

/*
 * The NAVSS0 mailboxes are on LPSC 0 too (TISCI devices 284 on): a GO into
 * Disable keeps their messages; SwRstDisable (module reset) empties every
 * FIFO and clears the user interrupt enables.
 */
static void test_lpsc_off_mailbox(void)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off "
                                 "-machine j784s4-evm,ctrlmmr-lock=off");

    qtest_writel(qts, MB_MESSAGE(MBOX0_C0, 0), 0x1234);
    qtest_writel(qts, MB_MESSAGE(MBOX0_C0, 0), 0x5678);
    qtest_writel(qts, MB_MESSAGE(MBOX1_C11, 3), 0xabcd);
    qtest_writel(qts, MB_IRQ_EN_SET(MBOX0_C0, 1), 0x1);
    g_assert_cmphex(qtest_readl(qts, MB_MSG_STATUS(MBOX0_C0, 0)), ==, 2);
    g_assert_cmphex(qtest_readl(qts, MB_MSG_STATUS(MBOX1_C11, 3)), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MB_IRQ_EN_SET(MBOX0_C0, 1)), ==, 1);

    /* Disable: module reset released, the messages stay */
    lpsc0_go(qts, 2);
    g_assert_cmphex(qtest_readl(qts, MB_MSG_STATUS(MBOX0_C0, 0)), ==, 2);
    g_assert_cmphex(qtest_readl(qts, MB_MSG_STATUS(MBOX1_C11, 3)), ==, 1);

    /* SwRstDisable: every FIFO empty, the enables cleared */
    lpsc0_go(qts, 0);
    lpsc0_go(qts, 3);
    g_assert_cmphex(qtest_readl(qts, MB_MSG_STATUS(MBOX0_C0, 0)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MB_MSG_STATUS(MBOX1_C11, 3)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MB_IRQ_EN_SET(MBOX0_C0, 1)), ==, 0);

    /* the mailbox works again after the reset */
    qtest_writel(qts, MB_MESSAGE(MBOX0_C0, 0), 0x9abc);
    g_assert_cmphex(qtest_readl(qts, MB_MSG_STATUS(MBOX0_C0, 0)), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MB_MESSAGE(MBOX0_C0, 0)), ==, 0x9abc);
    qtest_quit(qts);
}

/*
 * Mailbox0 cluster 3 and mailbox1 cluster 10 each hold a message with its
 * new-message interrupt enabled; a GO into Disable keeps both, a GO into
 * SwRstDisable empties the queues, clears the enables and leaves
 * IRQ_STATUS_RAW at its reset value (every NOTFULL bit set).
 */
static void test_lpsc_mbox_reset(void)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off "
                                 "-machine j784s4-evm,ctrlmmr-lock=off");
    const uint64_t b[2] = { MBX(0, 3), MBX(1, 10) };

    for (int i = 0; i < 2; i++) {
        qtest_writel(qts, b[i] + MBX_MESSAGE(6 + i), 0x77);
        qtest_writel(qts, b[i] + MBX_MESSAGE(6 + i), 0x78);
        qtest_writel(qts, b[i] + MBX_IRQ_EN_SET(2), MBX_NEWMSG(6 + i));
    }
    lpsc0_go(qts, 2);
    for (int i = 0; i < 2; i++) {
        g_assert_cmpuint(qtest_readl(qts, b[i] + MBX_MSG_STATUS(6 + i)),
                         ==, 2);
        g_assert_cmphex(qtest_readl(qts, b[i] + MBX_IRQ_EN_SET(2)), ==,
                        MBX_NEWMSG(6 + i));
    }
    lpsc0_go(qts, 0);
    lpsc0_go(qts, 3);
    for (int i = 0; i < 2; i++) {
        g_assert_cmpuint(qtest_readl(qts, b[i] + MBX_MSG_STATUS(6 + i)),
                         ==, 0);
        g_assert_cmphex(qtest_readl(qts, b[i] + MBX_IRQ_EN_SET(2)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b[i] + MBX_IRQ_RAW(2)), ==,
                        0xaaaaaaaau);
        /* usable again: a new message is queued */
        qtest_writel(qts, b[i] + MBX_MESSAGE(6 + i), 0x79);
        g_assert_cmpuint(qtest_readl(qts, b[i] + MBX_MSG_STATUS(6 + i)),
                         ==, 1);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-spinlock-lpsc/off-frees", test_lpsc_off_frees);
    qtest_add_func("/j784s4-spinlock-lpsc/enable-go-keeps",
                   test_lpsc_enable_go_keeps);
    qtest_add_func("/j784s4-spinlock-lpsc/off-mailbox", test_lpsc_off_mailbox);
    qtest_add_func("/j784s4-spinlock-lpsc/mbox-reset", test_lpsc_mbox_reset);
    return g_test_run();
}
