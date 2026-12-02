/*
 * QTest: TI J784S4 NAVSS Timer Manager (TRM SPRUJ52E 11.2) by behaviour:
 * the rows of TRM 11.2 that had no case
 * (the initialization sequence, touch, disable and enable while running,
 * the power-down order, the invalid OES event, the counter epochs), and
 * those of TRM 11.2 (a touch keeps
 * ENABLE; SET goes with the enable after a SETUP write).
 *
 * Sources: TRM SPRUJ52E 11.2.2.1 (count, SETUP relative to it, expiry
 * when the count is greater), 11.2.2.2.1 (rollover bit, epochs), 11.2.2.5
 * (a disabled or re-set expired timer sends an event deactivation),
 * 11.2.2.6 (OES lookup, FFFFh = no event), 11.2.3.1.1 (initialization
 * steps 1-5), 11.2.3.1.2.1-3 (touch, disable, enable; a touch writes 3
 * because the timer stays enabled; SETUP implies SET but SET is still
 * written with the enable), 11.2.3.1.3 (power
 * down: timers first, then ENABLE 0; the FIFO drains on its own); TRM
 * 10.2.7.1.3 Table 10-138 (TIMER_MGR0 events go to NAVSS0_MODSS_INTA_0)
 * and 10.2.7.2.2.1 Table 10-104 (IMAP_j: REGNUM 16:8, BITNUM 5:0); the
 * register workbook J784S4_Registers_Public_20250808 sheets 205
 * (NAVSS0_TIMERMGR_0: CNTL 4h, COUNTER 8h, TIMEOUT_STATUS0 A0h, CONTROL_j_k
 * bits 2 TIMER_EXPIRED, 1 SET_TIMER, 0 TIMER_ENABLED) and 186
 * (NAVSS0_MODSS_INTA_0: IMAP 0x30900000, VINT 0x33C00000). The timer page
 * stride (page * 1000h + entry * 100h) is TI's PDK CSL cslr_timer_mgr.h.
 *
 * The tick is EON_TICK_EVT, 200 MHz: 5 ns a count. TIMERMGR_0's events
 * are 20480 + n in MODSS_INTA_0; this test maps them straight in IMAP.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define TM_CFG              0x30e80000ULL
#define CNTL                (TM_CFG + 0x004)
#define COUNTER             (TM_CFG + 0x008)
#define TIMEOUT_STATUS0     (TM_CFG + 0x0a0)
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

#define MODSS0_EVT          20480
#define MODSS0_IMAP(e)      (0x30900000ULL + 8ULL * ((e) - MODSS0_EVT))
#define MODSS0_VINT(v)      (0x33c00000ULL + 0x1000ULL * (v))
#define MODSS1_VINT(v)      (0x33c40000ULL + 0x1000ULL * (v))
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

/* Timer n's OES event 20480 + n, mapped to MODSS_INTA_0 VINT v bit b. */
static void route(QTestState *qts, unsigned n, unsigned v, unsigned b)
{
    qtest_writel(qts, TM_OES(n), MODSS0_EVT + n);
    qtest_writeq(qts, MODSS0_IMAP(MODSS0_EVT + n), (v << 8) | b);
    qtest_writeq(qts, MODSS0_VINT(v) + ENABLE_SET,
                 qtest_readq(qts, MODSS0_VINT(v) + ENABLE_SET) | (1ULL << b));
}

static uint64_t vint_status(QTestState *qts, unsigned v)
{
    return qtest_readq(qts, MODSS0_VINT(v) + STATUS_SET);
}

/*
 * 11.2.3.1.1, the five steps in TI's order, with 16 timers in use: step 1
 * MAX_TIMER (ENABLE 0), step 2 the OES map of every timer, step 3 the
 * SETUP values, step 4 MASS_ENABLE in a later write than MAX_TIMER and
 * two timers disabled again in CONTROL_j_k, step 5 ENABLE. Each timer is
 * set up before the manager runs (11.2.1.1) and expires once the count
 * passes its value (11.2.2.1), sending its OES event (11.2.2.6); timer
 * 16 lies past MAX_TIMER and is never visited (11.2.2.3).
 */
static void test_init_sequence(void)
{
    QTestState *qts = start();
    uint64_t want = 0;

    /* step 1 */
    qtest_writel(qts, CNTL, CNTL_MAX(15));
    g_assert_cmphex(qtest_readl(qts, CNTL), ==, CNTL_MAX(15));
    /* step 2: timer n -> event 20480 + n -> VINT 0 bit n */
    for (unsigned n = 0; n <= 16; n++) {
        route(qts, n, 0, n);
    }
    /* step 3: timer n expires 10 * (n + 1) counts after ENABLE */
    for (unsigned n = 0; n <= 16; n++) {
        qtest_writel(qts, TM_SETUP(n), 10 * (n + 1));
    }
    /* step 4: MASS_ENABLE (0..MAX_TIMER), then 4 and 9 off again */
    qtest_writel(qts, CNTL, CNTL_MASS_ENABLE | CNTL_MAX(15));
    g_assert_cmphex(control(qts, 0), ==, CTL_ENABLED);
    g_assert_cmphex(control(qts, 15), ==, CTL_ENABLED);
    g_assert_cmphex(control(qts, 16), ==, 0);
    qtest_writel(qts, TM_CONTROL(4), 0);
    qtest_writel(qts, TM_CONTROL(9), 0);
    qtest_writel(qts, TM_CONTROL(16), CTL_ENABLED);
    /* nothing counts or expires before step 5 */
    ticks(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, COUNTER), ==, 0);
    g_assert_cmphex(vint_status(qts, 0), ==, 0);
    /* step 5 */
    qtest_writel(qts, CNTL, CNTL_MAX(15) | CNTL_ENABLE);
    ticks(qts, 10);
    g_assert_cmphex(control(qts, 0), ==, CTL_ENABLED);
    g_assert_cmphex(vint_status(qts, 0), ==, 0);
    ticks(qts, 1);
    g_assert_cmphex(control(qts, 0), ==, CTL_ENABLED | CTL_EXPIRED);
    g_assert_cmphex(vint_status(qts, 0), ==, 1);
    /* count 161: every enabled timer up to 15 has expired */
    ticks(qts, 150);
    for (unsigned n = 0; n <= 15; n++) {
        if (n != 4 && n != 9) {
            want |= 1ULL << n;
            g_assert_cmphex(control(qts, n), ==, CTL_ENABLED | CTL_EXPIRED);
        }
    }
    g_assert_cmphex(vint_status(qts, 0), ==, want);
    g_assert_cmphex(control(qts, 4), ==, 0);
    g_assert_cmphex(control(qts, 9), ==, 0);
    /* 14 expired, timer 0 first */
    g_assert_cmphex(qtest_readl(qts, TIMEOUT_STATUS0), ==,
                    (1u << 23) | (0u << 12) | 14);
    /* timer 16 (value 170) is past MAX_TIMER: never */
    ticks(qts, 1000);
    g_assert_cmphex(control(qts, 16), ==, CTL_ENABLED);
    g_assert_cmphex(vint_status(qts, 0), ==, want);
    qtest_quit(qts);
}

/*
 * 11.2.2.6: OES entries reset to FFFFh, the invalid event; a timer whose
 * entry is FFFFh expires and no event reaches the interface (no VINT of
 * either MODSS INTA sets), while a timer with an event number sends it.
 */
static void test_oes_invalid(void)
{
    QTestState *qts = start();

    g_assert_cmphex(qtest_readl(qts, TM_OES(2)), ==, 0xffff);
    route(qts, 3, 1, 3);
    qtest_writel(qts, TM_SETUP(2), 10);
    qtest_writel(qts, TM_SETUP(3), 20);
    qtest_writel(qts, TM_CONTROL(2), CTL_ENABLED);
    qtest_writel(qts, TM_CONTROL(3), CTL_ENABLED);
    qtest_writel(qts, CNTL, CNTL_MAX(1023) | CNTL_ENABLE);
    ticks(qts, 11);
    g_assert_cmphex(control(qts, 2), ==, CTL_ENABLED | CTL_EXPIRED);
    g_assert_cmphex(control(qts, 3), ==, CTL_ENABLED);
    for (unsigned v = 0; v < 64; v++) {
        g_assert_cmphex(qtest_readq(qts, MODSS0_VINT(v) + STATUS_SET), ==, 0);
        g_assert_cmphex(qtest_readq(qts, MODSS1_VINT(v) + STATUS_SET), ==, 0);
    }
    ticks(qts, 10);
    g_assert_cmphex(control(qts, 3), ==, CTL_ENABLED | CTL_EXPIRED);
    g_assert_cmphex(vint_status(qts, 1), ==, 1u << 3);
    qtest_quit(qts);
}

/*
 * 11.2.2.2.1: a timer set so that count + value does not carry (rollover
 * bit 0) belongs to the epoch before the counter's FFFFFFFFh -> 0 wrap
 * and is expired after it, although its value is above the new count; a
 * timer whose sum carried (rollover bit 1) waits for the count to pass
 * its value in the new epoch.
 */
static void test_rollover_epoch(void)
{
    /* a 1 GHz tick (1 ns) so the wrap is 4.3 s of virtual time away */
    QTestState *qts = qtest_init("-machine j784s4-evm "
                                 "-global ti-k3-timermgr.tick-hz=1000000000");

    qtest_writel(qts, CNTL, CNTL_MAX(1023) | CNTL_ENABLE);
    qtest_clock_step(qts, 0xffffff00ULL);
    g_assert_cmphex(qtest_readl(qts, COUNTER), ==, 0xffffff00);
    qtest_writel(qts, TM_SETUP(1), 0x80);      /* 0xffffff80, no carry */
    qtest_writel(qts, TM_SETUP(2), 0x200);     /* 0x00000100, carry */
    qtest_writel(qts, TM_CONTROL(1), CTL_ENABLED);
    qtest_writel(qts, TM_CONTROL(2), CTL_ENABLED);
    /* across the wrap in one step, nothing read on the way */
    qtest_clock_step(qts, 0x180);
    g_assert_cmphex(qtest_readl(qts, COUNTER), ==, 0x80);
    g_assert_cmphex(control(qts, 1), ==, CTL_ENABLED | CTL_EXPIRED);
    g_assert_cmphex(control(qts, 2), ==, CTL_ENABLED);
    qtest_clock_step(qts, 0x80);
    g_assert_cmphex(control(qts, 2), ==, CTL_ENABLED);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(control(qts, 2), ==, CTL_ENABLED | CTL_EXPIRED);
    qtest_quit(qts);
}

/*
 * 11.2.3.1.2.1: a touch postpones a timeout. Writing 3 (ENABLE kept, SET)
 * to CONTROL_j_k restarts the timer from its kept SETUP value; writing a
 * new SETUP value sets the timer as well, with no SET write. Re-setting a
 * timer that had expired sends its event deactivation (11.2.2.5).
 */
static void test_touch(void)
{
    QTestState *qts = start();

    route(qts, 5, 0, 5);
    qtest_writel(qts, CNTL, CNTL_MAX(1023) | CNTL_ENABLE);
    qtest_writel(qts, TM_SETUP(5), 100);
    qtest_writel(qts, TM_CONTROL(5), CTL_ARM);
    g_assert_cmphex(control(qts, 5), ==, CTL_ENABLED);  /* SET reads 0 */
    /* touched at 60: not expired at 101, 101 counts after the touch */
    ticks(qts, 60);
    qtest_writel(qts, TM_CONTROL(5), CTL_ARM);
    ticks(qts, 60);
    g_assert_cmphex(control(qts, 5), ==, CTL_ENABLED);
    ticks(qts, 40);
    g_assert_cmphex(control(qts, 5), ==, CTL_ENABLED);
    g_assert_cmphex(vint_status(qts, 0), ==, 0);
    ticks(qts, 1);
    g_assert_cmphex(control(qts, 5), ==, CTL_ENABLED | CTL_EXPIRED);
    g_assert_cmphex(vint_status(qts, 0), ==, 1u << 5);
    /* a new SETUP value: the timer is set again, still enabled */
    qtest_writel(qts, TM_SETUP(5), 50);
    g_assert_cmphex(control(qts, 5), ==, CTL_ENABLED);
    g_assert_cmphex(vint_status(qts, 0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, TIMEOUT_STATUS0), ==, 0);
    ticks(qts, 50);
    g_assert_cmphex(control(qts, 5), ==, CTL_ENABLED);
    ticks(qts, 1);
    g_assert_cmphex(control(qts, 5), ==, CTL_ENABLED | CTL_EXPIRED);
    g_assert_cmphex(vint_status(qts, 0), ==, 1u << 5);
    /* a SET touch of the expired timer: event down, 50 + 1 counts again */
    qtest_writel(qts, TM_CONTROL(5), CTL_ARM);
    g_assert_cmphex(control(qts, 5), ==, CTL_ENABLED);
    g_assert_cmphex(vint_status(qts, 0), ==, 0);
    ticks(qts, 51);
    g_assert_cmphex(control(qts, 5), ==, CTL_ENABLED | CTL_EXPIRED);
    qtest_quit(qts);
}

/*
 * 11.2.3.1.2.2: a timer is disabled with its CONTROL_j_k enable bit; a
 * disabled timer does not expire, and an expired one sends its event
 * deactivation (11.2.2.5). Its time keeps running against the counter,
 * so enabled again without a set after that time it expires at once.
 * 11.2.3.1.2.3: to enable a timer while the manager runs, write 3
 * (ENABLE, SET); with a new value, write SETUP_j_k first (that write does
 * not enable the timer), then 3.
 */
static void test_disable_enable(void)
{
    QTestState *qts = start();

    route(qts, 6, 0, 6);
    qtest_writel(qts, CNTL, CNTL_MAX(1023) | CNTL_ENABLE);
    qtest_writel(qts, TM_SETUP(6), 100);
    qtest_writel(qts, TM_CONTROL(6), CTL_ARM);
    ticks(qts, 101);
    g_assert_cmphex(control(qts, 6), ==, CTL_ENABLED | CTL_EXPIRED);
    g_assert_cmphex(vint_status(qts, 0), ==, 1u << 6);
    /* disable: expiry and event gone */
    qtest_writel(qts, TM_CONTROL(6), 0);
    g_assert_cmphex(control(qts, 6), ==, 0);
    g_assert_cmphex(vint_status(qts, 0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, TIMEOUT_STATUS0), ==, 0);

    /* count 101: set (time 201), disabled at 151, past 201: no expiry */
    qtest_writel(qts, TM_CONTROL(6), CTL_ARM);
    ticks(qts, 50);
    qtest_writel(qts, TM_CONTROL(6), 0);
    ticks(qts, 100);
    g_assert_cmphex(control(qts, 6), ==, 0);
    g_assert_cmphex(vint_status(qts, 0), ==, 0);
    /* enabled again with no set: its time (201) has passed */
    qtest_writel(qts, TM_CONTROL(6), CTL_ENABLED);
    g_assert_cmphex(control(qts, 6), ==, CTL_ENABLED | CTL_EXPIRED);
    g_assert_cmphex(vint_status(qts, 0), ==, 1u << 6);

    /* TI's way: disabled, then 3: restarts from SETUP (100) */
    qtest_writel(qts, TM_CONTROL(6), 0);
    qtest_writel(qts, TM_CONTROL(6), CTL_ARM);
    g_assert_cmphex(control(qts, 6), ==, CTL_ENABLED);
    ticks(qts, 100);
    g_assert_cmphex(control(qts, 6), ==, CTL_ENABLED);
    ticks(qts, 1);
    g_assert_cmphex(control(qts, 6), ==, CTL_ENABLED | CTL_EXPIRED);

    /* a new value: SETUP alone leaves the timer disabled */
    qtest_writel(qts, TM_CONTROL(6), 0);
    qtest_writel(qts, TM_SETUP(6), 40);
    g_assert_cmphex(control(qts, 6), ==, 0);
    ticks(qts, 100);
    g_assert_cmphex(control(qts, 6), ==, 0);
    g_assert_cmphex(vint_status(qts, 0), ==, 0);
    qtest_writel(qts, TM_CONTROL(6), CTL_ARM);
    ticks(qts, 40);
    g_assert_cmphex(control(qts, 6), ==, CTL_ENABLED);
    ticks(qts, 1);
    g_assert_cmphex(control(qts, 6), ==, CTL_ENABLED | CTL_EXPIRED);
    g_assert_cmphex(vint_status(qts, 0), ==, 1u << 6);
    qtest_quit(qts);
}

/*
 * 11.2.3.1.3: before power-down, disable every timer, then the manager
 * (ENABLE 0), without waiting for the event FIFO: the event-downs still
 * reach the aggregator and the counter stops. Clearing ENABLE alone
 * generates no event-down: a timer left expired stays asserted in the
 * interrupt aggregator.
 */
static void test_power_down(void)
{
    QTestState *qts = start();
    uint32_t c;

    route(qts, 1, 2, 1);
    route(qts, 2, 2, 2);
    qtest_writel(qts, CNTL, CNTL_MAX(1023) | CNTL_ENABLE);
    qtest_writel(qts, TM_SETUP(1), 10);
    qtest_writel(qts, TM_SETUP(2), 10);
    qtest_writel(qts, TM_CONTROL(1), CTL_ARM);
    qtest_writel(qts, TM_CONTROL(2), CTL_ARM);
    ticks(qts, 11);
    g_assert_cmphex(vint_status(qts, 2), ==, (1u << 1) | (1u << 2));
    /* TI's order, at once */
    qtest_writel(qts, TM_CONTROL(1), 0);
    qtest_writel(qts, TM_CONTROL(2), 0);
    qtest_writel(qts, CNTL, CNTL_MAX(1023));
    g_assert_cmphex(vint_status(qts, 2), ==, 0);
    c = qtest_readl(qts, COUNTER);
    ticks(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, COUNTER), ==, c);

    /* ENABLE 0 with timer 1 expired and enabled: its event stays up */
    qtest_writel(qts, CNTL, CNTL_MAX(1023) | CNTL_ENABLE);
    qtest_writel(qts, TM_CONTROL(1), CTL_ARM);
    ticks(qts, 11);
    g_assert_cmphex(vint_status(qts, 2), ==, 1u << 1);
    qtest_writel(qts, CNTL, CNTL_MAX(1023));
    ticks(qts, 1000);
    g_assert_cmphex(vint_status(qts, 2), ==, 1u << 1);
    qtest_quit(qts);
}

/*
 * 11.2.3.1.2.1: the timer stays enabled through a touch, so the touch is a
 * write of 3 (ENABLE, SET). CONTROL_j_k is written whole (sheet 205: bit 0
 * TIMER_ENABLED R/W, bit 1 SET_TIMER W): SET alone (2) writes ENABLE 0 and
 * disables the timer, which then never expires, and an expired one sends
 * its event deactivation (11.2.2.5).
 */
static void test_touch_keeps_enable(void)
{
    QTestState *qts = start();

    route(qts, 7, 0, 7);
    qtest_writel(qts, CNTL, CNTL_MAX(1023) | CNTL_ENABLE);
    qtest_writel(qts, TM_SETUP(7), 100);
    qtest_writel(qts, TM_CONTROL(7), CTL_ARM);
    ticks(qts, 60);
    /* SET alone: the timer is off */
    qtest_writel(qts, TM_CONTROL(7), CTL_SET);
    g_assert_cmphex(control(qts, 7), ==, 0);
    ticks(qts, 1000);
    g_assert_cmphex(control(qts, 7), ==, 0);
    g_assert_cmphex(vint_status(qts, 0), ==, 0);
    /* 3: on again, the full 100 + 1 counts from this write */
    qtest_writel(qts, TM_CONTROL(7), CTL_ARM);
    ticks(qts, 100);
    g_assert_cmphex(control(qts, 7), ==, CTL_ENABLED);
    ticks(qts, 1);
    g_assert_cmphex(control(qts, 7), ==, CTL_ENABLED | CTL_EXPIRED);
    g_assert_cmphex(vint_status(qts, 0), ==, 1u << 7);
    /* SET alone on the expired timer: off, its event down */
    qtest_writel(qts, TM_CONTROL(7), CTL_SET);
    g_assert_cmphex(control(qts, 7), ==, 0);
    g_assert_cmphex(vint_status(qts, 0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, TIMEOUT_STATUS0), ==, 0);
    qtest_quit(qts);
}

/*
 * 11.2.3.1.2.3: a SETUP_j_k write implies SET (it sets the timer to the
 * count + the value, 11.2.2.1, enabled or not), but SET is still written
 * as the timer is enabled. Enabled with 1 alone after a SETUP write, the
 * timer runs from that write: its time has passed after 100 counts and it
 * expires at once (11.2.3.1.2.2: a disabled timer's time keeps running).
 * Enabled with 3, it runs its full SETUP time from the enable.
 */
static void test_enable_needs_set(void)
{
    QTestState *qts = start();

    route(qts, 8, 0, 8);
    qtest_writel(qts, CNTL, CNTL_MAX(1023) | CNTL_ENABLE);
    /* disabled, new value 40, enabled 100 counts later with 1 */
    qtest_writel(qts, TM_SETUP(8), 40);
    g_assert_cmphex(control(qts, 8), ==, 0);
    ticks(qts, 100);
    qtest_writel(qts, TM_CONTROL(8), CTL_ENABLED);
    g_assert_cmphex(control(qts, 8), ==, CTL_ENABLED | CTL_EXPIRED);
    g_assert_cmphex(vint_status(qts, 0), ==, 1u << 8);
    /* off; new value 40, 100 counts, then 3: 40 + 1 counts from the 3 */
    qtest_writel(qts, TM_CONTROL(8), 0);
    g_assert_cmphex(vint_status(qts, 0), ==, 0);
    qtest_writel(qts, TM_SETUP(8), 40);
    ticks(qts, 100);
    qtest_writel(qts, TM_CONTROL(8), CTL_ARM);
    g_assert_cmphex(control(qts, 8), ==, CTL_ENABLED);
    ticks(qts, 40);
    g_assert_cmphex(control(qts, 8), ==, CTL_ENABLED);
    g_assert_cmphex(vint_status(qts, 0), ==, 0);
    ticks(qts, 1);
    g_assert_cmphex(control(qts, 8), ==, CTL_ENABLED | CTL_EXPIRED);
    g_assert_cmphex(vint_status(qts, 0), ==, 1u << 8);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-timermgr-doc-behav/init-sequence",
                   test_init_sequence);
    qtest_add_func("/j784s4-timermgr-doc-behav/oes-invalid",
                   test_oes_invalid);
    qtest_add_func("/j784s4-timermgr-doc-behav/rollover-epoch",
                   test_rollover_epoch);
    qtest_add_func("/j784s4-timermgr-doc-behav/touch", test_touch);
    qtest_add_func("/j784s4-timermgr-doc-behav/disable-enable",
                   test_disable_enable);
    qtest_add_func("/j784s4-timermgr-doc-behav/power-down", test_power_down);
    qtest_add_func("/j784s4-timermgr-doc-behav/touch-keeps-enable",
                   test_touch_keeps_enable);
    qtest_add_func("/j784s4-timermgr-doc-behav/enable-needs-set",
                   test_enable_needs_set);
    return g_test_run();
}
