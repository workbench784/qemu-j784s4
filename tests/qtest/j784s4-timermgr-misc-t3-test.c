/*
 * QTest: TI J784S4 NAVSS Timer Manager (TRM SPRUJ52E 11.2.3), the rows of
 * TRM 11.2.3: MAX_TIMER is inclusive, an OES
 * entry rewritten while running, a timer enabled with no SETUP write,
 * MASS_ENABLE reads 0, one timer's touch or enable leaves the others
 * alone, a disabled expired timer leaves the status registers, and the
 * counter, the expiries and re-set timers across ENABLE 0 -> 1.
 *
 * Sources: TRM SPRUJ52E 11.2.2.1 (count, SETUP relative to it, expiry
 * when the count is greater), 11.2.3.1.1 (initialization steps 1-5),
 * 11.2.3.1.2 (enable, disable, touch while running), 11.2.3.1.2.2
 * (disable), 11.2.3.1.3 (power down and up without reset); register
 * workbook J784S4_Registers_Public_20250808 sheet 205 (NAVSS0_TIMERMGR_0:
 * CNTL 4h with 12 MASS_ENABLE W, 10:1 MAX_TIMER, 0 ENABLE; COUNTER 8h;
 * TIMEOUT_STATUS0 A0h, TIMEOUT_STATUS1 A4h, TIMEOUT_STATUS_BANK0 A8h,
 * STATUS_j 100h + 4j; CONTROL_j_k bits 2 TIMER_EXPIRED, 1 SET_TIMER,
 * 0 TIMER_ENABLED) and sheet 186 (NAVSS0_MODSS_INTA_0: IMAP 0x30900000,
 * VINT 0x33C00000); the timer page stride (page * 1000h + entry * 100h)
 * is TI's PDK CSL cslr_timer_mgr.h.
 *
 * The tick is EON_TICK_EVT, 200 MHz: 5 ns a count.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define TM_CFG              0x30e80000ULL
#define CNTL                (TM_CFG + 0x004)
#define COUNTER             (TM_CFG + 0x008)
#define TIMEOUT_STATUS0     (TM_CFG + 0x0a0)
#define TIMEOUT_STATUS1     (TM_CFG + 0x0a4)
#define TIMEOUT_BANK0       (TM_CFG + 0x0a8)
#define TM_STATUS(j)        (TM_CFG + 0x100 + 4ULL * (j))
#define TM_OES(n)           (0x30f00000ULL + 4ULL * (n))
#define TM_SETUP(n)         (0x32200000ULL + 0x1000ULL * ((n) >> 4) + \
                             0x100ULL * ((n) & 15))
#define TM_CONTROL(n)       (TM_SETUP(n) + 4)

#define CNTL_ENABLE         (1u << 0)
#define CNTL_MAX(m)         ((uint32_t)(m) << 1)
#define CNTL_MASS_ENABLE    (1u << 12)
#define CTL_ENABLED         (1u << 0)
#define CTL_SET             (1u << 1)
#define CTL_EXPIRED         (1u << 2)
#define CTL_ARM             (CTL_ENABLED | CTL_SET)     /* "write a 3" */

#define ST0_VALID0          (1u << 23)
#define ST1_VALID1          (1u << 11)
#define ST1_VALID2          (1u << 23)

#define MODSS0_EVT          20480
#define MODSS0_IMAP(e)      (0x30900000ULL + 8ULL * ((e) - MODSS0_EVT))
#define MODSS0_VINT(v)      (0x33c00000ULL + 0x1000ULL * (v))
#define ENABLE_SET          0x00
#define STATUS_SET          0x10

#define TICK_NS             5

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm");
}

static void ticks(QTestState *qts, uint64_t n)
{
    qtest_clock_step(qts, n * TICK_NS);
}

static uint32_t control(QTestState *qts, unsigned n)
{
    return qtest_readl(qts, TM_CONTROL(n));
}

/* MODSS_INTA_0 event e mapped to VINT v bit b, the bit enabled. */
static void map_event(QTestState *qts, unsigned e, unsigned v, unsigned b)
{
    qtest_writeq(qts, MODSS0_IMAP(e), (v << 8) | b);
    qtest_writeq(qts, MODSS0_VINT(v) + ENABLE_SET,
                 qtest_readq(qts, MODSS0_VINT(v) + ENABLE_SET) | (1ULL << b));
}

static uint64_t vint_status(QTestState *qts, unsigned v)
{
    return qtest_readq(qts, MODSS0_VINT(v) + STATUS_SET);
}

/*
 * 11.2.3.1.1 step 1: MAX_TIMER is the highest timer ID in use, MAX_TIMER
 * + 1 timers: the timer whose ID equals MAX_TIMER is visited and expires,
 * the next one up is not.
 */
static void test_max_inclusive(void)
{
    QTestState *qts = start();

    qtest_writel(qts, CNTL, CNTL_MAX(7));
    qtest_writel(qts, TM_SETUP(7), 10);
    qtest_writel(qts, TM_SETUP(8), 10);
    qtest_writel(qts, TM_CONTROL(7), CTL_ENABLED);
    qtest_writel(qts, TM_CONTROL(8), CTL_ENABLED);
    qtest_writel(qts, CNTL, CNTL_MAX(7) | CNTL_ENABLE);
    ticks(qts, 11);
    g_assert_cmphex(control(qts, 7), ==, CTL_ENABLED | CTL_EXPIRED);
    g_assert_cmphex(control(qts, 8), ==, CTL_ENABLED);
    g_assert_cmphex(qtest_readl(qts, TM_STATUS(0)), ==, 1u << 7);
    qtest_quit(qts);
}

/*
 * 11.2.3.1.1 step 2: TI forbids writing the OES map once the manager runs
 * and gives no effect for it. The model takes the rewritten entry: the
 * next expiry sends the new event, and so does the event-down.
 */
static void test_oes_rewrite(void)
{
    QTestState *qts = start();

    map_event(qts, MODSS0_EVT + 6, 0, 6);
    map_event(qts, MODSS0_EVT + 7, 0, 7);
    qtest_writel(qts, TM_OES(6), MODSS0_EVT + 6);
    qtest_writel(qts, CNTL, CNTL_MAX(1023) | CNTL_ENABLE);
    qtest_writel(qts, TM_SETUP(6), 10);
    qtest_writel(qts, TM_CONTROL(6), CTL_ARM);
    qtest_writel(qts, TM_OES(6), MODSS0_EVT + 7);
    g_assert_cmphex(qtest_readl(qts, TM_OES(6)), ==, MODSS0_EVT + 7);
    ticks(qts, 11);
    g_assert_cmphex(control(qts, 6), ==, CTL_ENABLED | CTL_EXPIRED);
    g_assert_cmphex(vint_status(qts, 0), ==, 1u << 7);
    qtest_writel(qts, TM_CONTROL(6), 0);
    g_assert_cmphex(vint_status(qts, 0), ==, 0);
    qtest_quit(qts);
}

/*
 * 11.2.3.1.1 step 3: a timer used from the start needs its SETUP value
 * first. One enabled with none written (SETUP 0 after reset) expires on
 * the first count after ENABLE; one with a SETUP value waits for it.
 */
static void test_no_setup(void)
{
    QTestState *qts = start();

    g_assert_cmphex(qtest_readl(qts, TM_SETUP(20)), ==, 0);
    qtest_writel(qts, TM_SETUP(21), 10);
    qtest_writel(qts, TM_CONTROL(20), CTL_ENABLED);
    qtest_writel(qts, TM_CONTROL(21), CTL_ENABLED);
    qtest_writel(qts, CNTL, CNTL_MAX(1023) | CNTL_ENABLE);
    g_assert_cmphex(control(qts, 20), ==, CTL_ENABLED);
    ticks(qts, 1);
    g_assert_cmphex(control(qts, 20), ==, CTL_ENABLED | CTL_EXPIRED);
    g_assert_cmphex(control(qts, 21), ==, CTL_ENABLED);
    ticks(qts, 10);
    g_assert_cmphex(control(qts, 21), ==, CTL_ENABLED | CTL_EXPIRED);
    qtest_quit(qts);
}

/*
 * 11.2.3.1.1 step 4: MASS_ENABLE is a command: CNTL reads bit 12 as 0
 * after the write that enabled timers 0..MAX_TIMER.
 */
static void test_mass_enable_reads_0(void)
{
    QTestState *qts = start();

    qtest_writel(qts, CNTL, CNTL_MAX(3));
    qtest_writel(qts, CNTL, CNTL_MAX(3) | CNTL_MASS_ENABLE);
    g_assert_cmphex(qtest_readl(qts, CNTL), ==, CNTL_MAX(3));
    g_assert_cmphex(control(qts, 3), ==, CTL_ENABLED);
    g_assert_cmphex(control(qts, 4), ==, 0);
    qtest_quit(qts);
}

/*
 * 11.2.3.1.2: while the manager runs, a touch of one timer and the enable
 * of another leave every other timer's deadline as it was.
 */
static void test_one_timer_only(void)
{
    QTestState *qts = start();

    qtest_writel(qts, TM_SETUP(1), 100);
    qtest_writel(qts, TM_SETUP(2), 100);
    qtest_writel(qts, TM_SETUP(3), 30);
    qtest_writel(qts, TM_CONTROL(1), CTL_ENABLED);
    qtest_writel(qts, TM_CONTROL(2), CTL_ENABLED);
    qtest_writel(qts, CNTL, CNTL_MAX(1023) | CNTL_ENABLE);
    ticks(qts, 50);
    qtest_writel(qts, TM_CONTROL(1), CTL_ARM);     /* touch: 50 + 100 */
    qtest_writel(qts, TM_CONTROL(3), CTL_ARM);     /* enable: 50 + 30 */
    ticks(qts, 31);                                /* count 81 */
    g_assert_cmphex(control(qts, 3), ==, CTL_ENABLED | CTL_EXPIRED);
    g_assert_cmphex(control(qts, 2), ==, CTL_ENABLED);
    ticks(qts, 20);                                /* count 101 */
    g_assert_cmphex(control(qts, 2), ==, CTL_ENABLED | CTL_EXPIRED);
    g_assert_cmphex(control(qts, 1), ==, CTL_ENABLED);
    ticks(qts, 50);                                /* count 151 */
    g_assert_cmphex(control(qts, 1), ==, CTL_ENABLED | CTL_EXPIRED);
    qtest_quit(qts);
}

/*
 * 11.2.3.1.2.2: a disabled expired timer leaves the status registers:
 * STATUS_j, TIMEOUT_STATUS_BANK0, and TIMEOUT_STATUS0/1, where the
 * count drops and the next expired timer moves up.
 */
static void test_disable_status(void)
{
    QTestState *qts = start();

    qtest_writel(qts, CNTL, CNTL_MAX(1023) | CNTL_ENABLE);
    qtest_writel(qts, TM_SETUP(5), 10);
    qtest_writel(qts, TM_SETUP(3), 20);
    qtest_writel(qts, TM_SETUP(9), 30);
    qtest_writel(qts, TM_CONTROL(5), CTL_ARM);
    qtest_writel(qts, TM_CONTROL(3), CTL_ARM);
    qtest_writel(qts, TM_CONTROL(9), CTL_ARM);
    ticks(qts, 31);
    g_assert_cmphex(qtest_readl(qts, TIMEOUT_STATUS0), ==,
                    ST0_VALID0 | (5u << 12) | 3);
    g_assert_cmphex(qtest_readl(qts, TIMEOUT_STATUS1), ==,
                    ST1_VALID1 | 3 | ST1_VALID2 | (9u << 12));
    g_assert_cmphex(qtest_readl(qts, TM_STATUS(0)), ==,
                    (1u << 3) | (1u << 5) | (1u << 9));
    g_assert_cmphex(qtest_readl(qts, TIMEOUT_BANK0), ==, 1);
    qtest_writel(qts, TM_CONTROL(5), 0);
    g_assert_cmphex(control(qts, 5), ==, 0);
    g_assert_cmphex(qtest_readl(qts, TIMEOUT_STATUS0), ==,
                    ST0_VALID0 | (3u << 12) | 2);
    g_assert_cmphex(qtest_readl(qts, TIMEOUT_STATUS1), ==, ST1_VALID1 | 9);
    g_assert_cmphex(qtest_readl(qts, TM_STATUS(0)), ==,
                    (1u << 3) | (1u << 9));
    qtest_writel(qts, TM_CONTROL(3), 0);
    qtest_writel(qts, TM_CONTROL(9), 0);
    g_assert_cmphex(qtest_readl(qts, TIMEOUT_STATUS0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, TIMEOUT_STATUS1), ==, 0);
    g_assert_cmphex(qtest_readl(qts, TM_STATUS(0)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, TIMEOUT_BANK0), ==, 0);
    qtest_quit(qts);
}

/*
 * 11.2.3.1.3: with ENABLE 0 the counter holds; with ENABLE 1 again (no
 * reset) it goes on from the held count, not from 0.
 */
static void test_counter_resumes(void)
{
    QTestState *qts = start();

    qtest_writel(qts, CNTL, CNTL_MAX(1023) | CNTL_ENABLE);
    ticks(qts, 100);
    g_assert_cmphex(qtest_readl(qts, COUNTER), ==, 100);
    qtest_writel(qts, CNTL, CNTL_MAX(1023));
    ticks(qts, 500);
    g_assert_cmphex(qtest_readl(qts, COUNTER), ==, 100);
    qtest_writel(qts, CNTL, CNTL_MAX(1023) | CNTL_ENABLE);
    ticks(qts, 7);
    g_assert_cmphex(qtest_readl(qts, COUNTER), ==, 107);
    qtest_quit(qts);
}

/*
 * 11.2.3.1.3: an expired timer keeps TIMER_EXPIRED, its STATUS_j bit and
 * its TIMEOUT_STATUS0 slot after ENABLE 0 (only a disable clears them).
 */
static void test_expired_kept(void)
{
    QTestState *qts = start();

    qtest_writel(qts, CNTL, CNTL_MAX(1023) | CNTL_ENABLE);
    qtest_writel(qts, TM_SETUP(40), 10);
    qtest_writel(qts, TM_CONTROL(40), CTL_ARM);
    ticks(qts, 11);
    qtest_writel(qts, CNTL, CNTL_MAX(1023));
    ticks(qts, 100);
    g_assert_cmphex(control(qts, 40), ==, CTL_ENABLED | CTL_EXPIRED);
    g_assert_cmphex(qtest_readl(qts, TM_STATUS(1)), ==, 1u << 8);
    g_assert_cmphex(qtest_readl(qts, TIMEOUT_BANK0), ==, 1u << 1);
    g_assert_cmphex(qtest_readl(qts, TIMEOUT_STATUS0), ==,
                    ST0_VALID0 | (40u << 12) | 1);
    qtest_writel(qts, TM_CONTROL(40), 0);
    g_assert_cmphex(qtest_readl(qts, TIMEOUT_STATUS0), ==, 0);
    qtest_quit(qts);
}

/*
 * 11.2.3.1.3: timers are set again (SETUP, SET) while the manager is off;
 * after ENABLE 1 each runs its full SETUP time from the held count, none
 * expires at once, and nothing expires while ENABLE is 0.
 */
static void test_reset_while_off(void)
{
    QTestState *qts = start();

    qtest_writel(qts, CNTL, CNTL_MAX(1023) | CNTL_ENABLE);
    ticks(qts, 100);
    qtest_writel(qts, CNTL, CNTL_MAX(1023));
    qtest_writel(qts, TM_SETUP(12), 50);
    qtest_writel(qts, TM_CONTROL(12), CTL_ARM);
    ticks(qts, 1000);
    g_assert_cmphex(control(qts, 12), ==, CTL_ENABLED);
    qtest_writel(qts, CNTL, CNTL_MAX(1023) | CNTL_ENABLE);
    ticks(qts, 50);
    g_assert_cmphex(control(qts, 12), ==, CTL_ENABLED);
    ticks(qts, 1);
    g_assert_cmphex(control(qts, 12), ==, CTL_ENABLED | CTL_EXPIRED);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-timermgr-misc-t3/max-inclusive",
                   test_max_inclusive);
    qtest_add_func("/j784s4-timermgr-misc-t3/oes-rewrite", test_oes_rewrite);
    qtest_add_func("/j784s4-timermgr-misc-t3/no-setup", test_no_setup);
    qtest_add_func("/j784s4-timermgr-misc-t3/mass-enable-reads-0",
                   test_mass_enable_reads_0);
    qtest_add_func("/j784s4-timermgr-misc-t3/one-timer-only",
                   test_one_timer_only);
    qtest_add_func("/j784s4-timermgr-misc-t3/disable-status",
                   test_disable_status);
    qtest_add_func("/j784s4-timermgr-misc-t3/counter-resumes",
                   test_counter_resumes);
    qtest_add_func("/j784s4-timermgr-misc-t3/expired-kept",
                   test_expired_kept);
    qtest_add_func("/j784s4-timermgr-misc-t3/reset-while-off",
                   test_reset_while_off);
    return g_test_run();
}
