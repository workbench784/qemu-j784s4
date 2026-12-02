/*
 * QTest: NAVSS0_SPINLOCK_0 loses its locks when its LPSC is powered off
 *
 * TRM SPRUJ52E 7.2.2.2: powering the spinlock module off loses the locks
 * (software powers it off only when no lock would be lost). The module is
 * on MAIN PSC0 LPSC 0, LPSC_main_alwayson (Table 5-11; TISCI device 316),
 * whose module reset is MAIN NAVSS's (Table 5-28). A GO into Disable
 * (module reset released) keeps the locks; a GO into SwRstDisable (module
 * reset asserted) frees every lock; back in Enable a lock is free again.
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

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-spinlock-lpsc/off-frees", test_lpsc_off_frees);
    qtest_add_func("/j784s4-spinlock-lpsc/enable-go-keeps",
                   test_lpsc_enable_go_keeps);
    return g_test_run();
}
