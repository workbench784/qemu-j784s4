/*
 * QTest: a fan (gpio-fan) with its supply on a SoC GPIO output and its
 * tachometer on a SoC GPIO input, wired by gpio-wire
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * main_gpio0 60 switches the supply, main_gpio0 61 reads the tach (pins
 * made up for the test). pad-electrical=off: every pad
 * drives, so the test needs no PADCONFIG writes. The tach is read in
 * IN_DATA while the virtual clock is stepped in quanta shorter than half
 * a tach period, so every edge is seen.
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define FAN         "/machine/peripheral/fan0"
#define MAIN0       0x00600000ULL
#define SET1        (MAIN0 + 0x38)      /* register set 1: pins 32-63 */
#define DIR1        (SET1 + 0x00)
#define SET_DATA1   (SET1 + 0x08)
#define CLR_DATA1   (SET1 + 0x0c)
#define IN_DATA1    (SET1 + 0x10)
#define PWR_BIT     (1u << (60 - 32))
#define TACH_BIT    (1u << (61 - 32))

#define MS          1000000LL
#define QUANTUM     (MS / 2)

static QTestState *start(const char *machine_extra, const char *fan_extra)
{
    return qtest_initf("-machine j784s4-evm,pad-electrical=off %s "
                       "-device gpio-fan,id=fan0%s "
                       "-device gpio-wire,from=/machine/soc/main-gpio0:60,"
                       "to=" FAN ":power:0 "
                       "-device gpio-wire,from=" FAN ":tach:0,"
                       "to=/machine/soc/main-gpio0:61",
                       machine_extra, fan_extra);
}

static void power(QTestState *q, bool on)
{
    qtest_writel(q, DIR1, ~PWR_BIT);
    qtest_writel(q, on ? SET_DATA1 : CLR_DATA1, PWR_BIT);
}

static bool tach(QTestState *q)
{
    return qtest_readl(q, IN_DATA1) & TACH_BIT;
}

/* level changes on the tach pin over @ns of virtual time */
static int edges(QTestState *q, int64_t ns)
{
    bool last = tach(q);
    int n = 0;

    for (int64_t t = 0; t < ns; t += QUANTUM) {
        bool now;

        qtest_clock_step(q, MIN(QUANTUM, ns - t));
        now = tach(q);
        n += now != last;
        last = now;
    }
    return n;
}

static void set_rpm(QTestState *q, int rpm)
{
    qtest_qmp_assert_success(q, "{'execute':'qom-set','arguments':{"
                             "'path':%s,'property':'rpm','value':%d}}",
                             FAN, rpm);
}

static int64_t get_rpm(QTestState *q)
{
    QDict *r = qtest_qmp(q, "{'execute':'qom-get','arguments':{"
                         "'path':%s,'property':'rpm'}}", FAN);
    int64_t v = qdict_get_int(r, "return");

    qobject_unref(r);
    return v;
}

/* Supply off: the tach stays high (pulled up), whatever rpm says. */
static void test_power_off(void)
{
    QTestState *q = start("", ",rpm=3000");

    g_assert_false(qtest_qom_get_bool(q, FAN, "powered"));
    g_assert_true(tach(q));
    g_assert_cmpint(edges(q, 200 * MS), ==, 0);
    g_assert_true(tach(q));
    /* the supply pin as an input (reset state) does not power it either */
    g_assert_false(qtest_qom_get_bool(q, FAN, "powered"));
    qtest_quit(q);
}

/*
 * 3000 rpm, 2 pulses per revolution: 100 Hz, an edge every 5 ms, the
 * first one falling; 20 edges in 100 ms. Power off mid-pulse: the tach
 * goes high at once and stays.
 */
static void test_count(void)
{
    QTestState *q = start("", ",rpm=3000");

    power(q, true);
    g_assert_true(qtest_qom_get_bool(q, FAN, "powered"));
    g_assert_true(tach(q));
    qtest_clock_step(q, 5 * MS - 1);
    g_assert_true(tach(q));
    qtest_clock_step(q, 1);
    g_assert_false(tach(q));
    g_assert_false(qtest_qom_get_bool(q, FAN, "tach"));
    qtest_clock_step(q, 5 * MS);
    g_assert_true(tach(q));
    /* from 10 ms: edges at 15 .. 110 ms, the 22nd high again */
    g_assert_cmpint(edges(q, 100 * MS), ==, 20);
    g_assert_true(tach(q));
    /* 117.5 ms: low since 115 ms; power off */
    qtest_clock_step(q, 7500000);
    g_assert_false(tach(q));
    power(q, false);
    g_assert_false(qtest_qom_get_bool(q, FAN, "powered"));
    g_assert_true(tach(q));
    g_assert_cmpint(edges(q, 100 * MS), ==, 0);
    qtest_quit(q);
}

/* pulses-per-rev=1 at 1200 rpm: an edge every 25 ms, 4 in 100 ms */
static void test_ppr(void)
{
    QTestState *q = start("", ",rpm=1200,pulses-per-rev=1");

    power(q, true);
    g_assert_cmpint(edges(q, 100 * MS), ==, 4);
    g_assert_true(tach(q));
    qtest_quit(q);
}

/* an rpm change takes effect at once, the run starting afresh (high) */
static void test_rpm_change(void)
{
    QTestState *q = start("", "");

    /* rpm 0 (the default) while powered: stopped */
    g_assert_cmpint(get_rpm(q), ==, 0);
    power(q, true);
    g_assert_cmpint(edges(q, 100 * MS), ==, 0);
    g_assert_true(tach(q));
    /* 3000 rpm: 20 edges in 100 ms */
    set_rpm(q, 3000);
    g_assert_cmpint(get_rpm(q), ==, 3000);
    g_assert_cmpint(edges(q, 100 * MS), ==, 20);
    /* 7.5 ms more: low; 6000 rpm: high again, then an edge per 2.5 ms */
    qtest_clock_step(q, 7500000);
    g_assert_false(tach(q));
    set_rpm(q, 6000);
    g_assert_true(tach(q));
    g_assert_cmpint(edges(q, 100 * MS), ==, 40);
    /* 600 rpm: an edge per 25 ms */
    set_rpm(q, 600);
    g_assert_cmpint(edges(q, 100 * MS), ==, 4);
    /* back to 0: stopped, high */
    qtest_clock_step(q, 25 * MS);
    g_assert_false(tach(q));
    set_rpm(q, 0);
    g_assert_true(tach(q));
    g_assert_cmpint(edges(q, 100 * MS), ==, 0);
    /* above the limit: refused, the value kept */
    qobject_unref(qtest_qmp_assert_failure_ref(q,
        "{'execute':'qom-set','arguments':{'path':%s,'property':'rpm',"
        "'value':1000001}}", FAN));
    g_assert_cmpint(get_rpm(q), ==, 0);
    qtest_quit(q);
}

/*
 * System reset: the SoC GPIO goes back to all inputs, so a supply pin
 * nothing pulls up drops and the fan stops; rpm is kept. With a board
 * pull-up on the supply pin the fan runs on through the reset and its
 * run restarts at reset exit (the tach high, the first edge 5 ms later).
 */
static void test_reset(void)
{
    QTestState *q = start("", ",rpm=3000");

    power(q, true);
    qtest_clock_step(q, 7 * MS);
    g_assert_false(tach(q));
    qtest_qmp_assert_success(q, "{'execute':'system_reset'}");
    qtest_qmp_eventwait(q, "RESET");
    g_assert_false(qtest_qom_get_bool(q, FAN, "powered"));
    g_assert_true(tach(q));
    g_assert_cmpint(edges(q, 100 * MS), ==, 0);
    g_assert_cmpint(get_rpm(q), ==, 3000);
    power(q, true);
    g_assert_cmpint(edges(q, 100 * MS), ==, 20);
    qtest_quit(q);

    q = start("-global ti-j784s4.main-gpio0-pull-up-lo=0x1000000000000000",
              ",rpm=3000");
    g_assert_true(qtest_qom_get_bool(q, FAN, "powered"));
    g_assert_cmpint(edges(q, 100 * MS), ==, 20);
    qtest_clock_step(q, 7 * MS);
    g_assert_false(tach(q));
    qtest_qmp_assert_success(q, "{'execute':'system_reset'}");
    qtest_qmp_eventwait(q, "RESET");
    g_assert_true(qtest_qom_get_bool(q, FAN, "powered"));
    g_assert_true(tach(q));
    qtest_clock_step(q, 5 * MS - 1);
    g_assert_true(tach(q));
    qtest_clock_step(q, 1);
    g_assert_false(tach(q));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-gpio-fan/power-off", test_power_off);
    qtest_add_func("/j784s4-gpio-fan/count", test_count);
    qtest_add_func("/j784s4-gpio-fan/pulses-per-rev", test_ppr);
    qtest_add_func("/j784s4-gpio-fan/rpm-change", test_rpm_change);
    qtest_add_func("/j784s4-gpio-fan/reset", test_reset);
    return g_test_run();
}
