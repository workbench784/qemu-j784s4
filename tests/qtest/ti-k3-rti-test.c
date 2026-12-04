/*
 * QTests for the TI K3 RTI watchdog (ti-k3-rti) on the j784s4-evm machine
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * watchdog0 (RTI0, GIC SPI 208) and watchdog8 (RTI15, no GIC line), at
 * 32 kHz: one tick is 31.25 us. DWDPRLD 3 gives a period of 4 * 2^13
 * ticks = 1.024 s.
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "j784s4-tisci.h"
#include "qobject/qdict.h"

#define WDT0                0x02200000ULL
#define WDT8                0x022f0000ULL
#define WDT0_SPI            208

#define RTIDWDCTRL          0x90
#define RTIDWDPRLD          0x94
#define RTIWDSTATUS         0x98
#define RTIWDKEY            0x9c
#define RTIDWDCNTR          0xa0
#define RTIDWWDRXNCTRL      0xa4
#define RTIDWWDSIZECTRL     0xa8
#define RTIINTCLRENABLE     0xac

#define DWDCTRL_OFF         0x5312aced
#define DWDCTRL_ON          0xa98559da
#define RXN_RESET           0x5
#define RXN_NMI             0xa
#define WIN_50              0x50

#define ST_DWDST            (1u << 1)
#define ST_KEYST            (1u << 2)
#define ST_START            (1u << 3)
#define ST_END              (1u << 4)
#define ST_DWWD             (1u << 5)

#define PRLD                3
#define PERIOD_TICKS        ((PRLD + 1) << 13)
#define TICK_NS             31250
#define MS                  1000000LL

/*
 * The RTI's own reaction is the ESM event only (the board's behaviour, the
 * default of a bare machine; tests/qtest/indep/safety-indep-test.c covers
 * it). These cases check the stand-in the boards turn on for -kernel and
 * tispl=: QEMU's watchdog action when the ESM does not drive its pin.
 */
#define FALLBACK "-global ti-k3-rti.fallback-reset=on"

static QTestState *start(const char *extra)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm %s", extra);

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    /*
     * RTI_CLK resets to HFOSC0 (19.2 MHz); switch all 21 RTIs (TISCI 348-
     * 368) to parent 4, WKUP_RCOSC_32K, as TI's dtb does for Linux.
     */
    for (uint32_t dev = 348; dev <= 368; dev++) {
        g_assert_true(tisci_set_parent(qts, dev, 0, 4));
    }
    return qts;
}

static uint32_t rd(QTestState *qts, uint64_t base, uint32_t off)
{
    return qtest_readl(qts, base + off);
}

static void wr(QTestState *qts, uint64_t base, uint32_t off, uint32_t val)
{
    qtest_writel(qts, base + off, val);
}

static void ping(QTestState *qts, uint64_t base)
{
    wr(qts, base, RTIWDKEY, 0xe51a);
    wr(qts, base, RTIWDKEY, 0xa35c);
}

static void wdt_start(QTestState *qts, uint64_t base, uint32_t rxn,
                      uint32_t win)
{
    wr(qts, base, RTIDWDPRLD, PRLD);
    wr(qts, base, RTIDWWDRXNCTRL, rxn);
    wr(qts, base, RTIDWWDSIZECTRL, win);
    wr(qts, base, RTIDWDCTRL, DWDCTRL_ON);
}

/*
 * QEMU throttles WATCHDOG events to one per second (virtual time under
 * qtest), so each test waits for one event at most per second.
 */
static void expect_watchdog_event(QTestState *qts, const char *action)
{
    QDict *ev = qtest_qmp_eventwait_ref(qts, "WATCHDOG");
    QDict *data = qdict_get_qdict(ev, "data");

    g_assert_cmpstr(qdict_get_str(data, "action"), ==, action);
    qobject_unref(ev);
}

static void test_reset_values(void)
{
    QTestState *qts = start("");

    g_assert_cmphex(rd(qts, WDT0, RTIDWDCTRL), ==, DWDCTRL_OFF);
    g_assert_cmphex(rd(qts, WDT0, RTIDWDPRLD), ==, 0xfff);
    g_assert_cmphex(rd(qts, WDT0, RTIWDSTATUS), ==, 0);
    g_assert_cmphex(rd(qts, WDT0, RTIWDKEY), ==, 0xa35c);
    g_assert_cmphex(rd(qts, WDT0, RTIDWDCNTR), ==, 0x1ffffff);
    g_assert_cmphex(rd(qts, WDT0, RTIDWWDRXNCTRL), ==, RXN_RESET);
    g_assert_cmphex(rd(qts, WDT0, RTIDWWDSIZECTRL), ==, 0x5);
    g_assert_cmphex(rd(qts, WDT0, RTIINTCLRENABLE), ==, 0x05050505);
    g_assert_cmphex(rd(qts, 0x40610000ULL, RTIDWDCTRL), ==, DWDCTRL_OFF);
    /* Off: keys and time do nothing. */
    wr(qts, WDT0, RTIWDKEY, 0x1234);
    qtest_clock_step(qts, 1000 * MS);
    g_assert_cmphex(rd(qts, WDT0, RTIWDSTATUS), ==, 0);
    g_assert_cmphex(rd(qts, WDT0, RTIDWDCNTR), ==, 0x1ffffff);
    qtest_quit(qts);
}

/*
 * the watchdogs TI lists, each at its own base and each with
 * the workbook's resets (J784S4_Registers_Public_20250808 sheet 236_RTI0,
 * instances RTI0-7, 15-19, 28-33, MCU_RTI0-1: 21; TRM 1.1.3 Table 1-1 says
 * MCU 2 / MAIN 9: a HW-VERIFY(soc)). A
 * preload written to one stays in that one.
 */
static void test_instances(void)
{
    static const uint64_t rti[] = {
        0x02200000, 0x02210000, 0x02220000, 0x02230000, 0x02240000,
        0x02250000, 0x02260000, 0x02270000, 0x022f0000, 0x02300000,
        0x02310000, 0x02320000, 0x02330000, 0x023c0000, 0x023d0000,
        0x023e0000, 0x023f0000, 0x02540000, 0x02550000,
        0x40600000, 0x40610000,                 /* MCU_RTI0, MCU_RTI1 */
    };
    QTestState *qts = start("");

    g_assert_cmpuint(ARRAY_SIZE(rti), ==, 21);
    for (int i = 0; i < ARRAY_SIZE(rti); i++) {
        g_test_message("RTI at 0x%08" PRIx64, rti[i]);
        g_assert_cmphex(rd(qts, rti[i], RTIDWDCTRL), ==, DWDCTRL_OFF);
        g_assert_cmphex(rd(qts, rti[i], RTIDWDPRLD), ==, 0xfff);
        g_assert_cmphex(rd(qts, rti[i], RTIWDSTATUS), ==, 0);
        g_assert_cmphex(rd(qts, rti[i], RTIWDKEY), ==, 0xa35c);
        g_assert_cmphex(rd(qts, rti[i], RTIDWDCNTR), ==, 0x1ffffff);
        g_assert_cmphex(rd(qts, rti[i], RTIDWWDRXNCTRL), ==, RXN_RESET);
        g_assert_cmphex(rd(qts, rti[i], RTIDWWDSIZECTRL), ==, 0x5);
    }
    for (int i = 0; i < ARRAY_SIZE(rti); i++) {
        wr(qts, rti[i], RTIDWDPRLD, 0x100 + i);
        for (int j = 0; j < ARRAY_SIZE(rti); j++) {
            g_assert_cmphex(rd(qts, rti[j], RTIDWDPRLD), ==,
                            j <= i ? 0x100 + j : 0xfff);
        }
    }
    qtest_quit(qts);
}

static void test_preload_and_service(void)
{
    QTestState *qts = start(FALLBACK " -action watchdog=none");

    wdt_start(qts, WDT0, RXN_RESET, 0x5);
    g_assert_cmphex(rd(qts, WDT0, RTIDWDCTRL), ==, DWDCTRL_ON);
    g_assert_cmphex(rd(qts, WDT0, RTIDWDCNTR), ==, PERIOD_TICKS - 1);
    /* Counting down at 32 kHz. */
    qtest_clock_step(qts, 1000 * TICK_NS);
    g_assert_cmphex(rd(qts, WDT0, RTIDWDCNTR), ==, PERIOD_TICKS - 1 - 1000);
    /* Preload is locked, DWDCTRL takes one write: it can't be stopped. */
    wr(qts, WDT0, RTIDWDPRLD, 0x100);
    g_assert_cmphex(rd(qts, WDT0, RTIDWDPRLD), ==, PRLD);
    wr(qts, WDT0, RTIDWDCTRL, DWDCTRL_OFF);
    g_assert_cmphex(rd(qts, WDT0, RTIDWDCTRL), ==, DWDCTRL_ON);
    /* 0xA35C alone does nothing; repeated 0xE51A is fine. */
    wr(qts, WDT0, RTIWDKEY, 0xa35c);
    g_assert_cmphex(rd(qts, WDT0, RTIDWDCNTR), ==, PERIOD_TICKS - 1 - 1000);
    wr(qts, WDT0, RTIWDKEY, 0xe51a);
    /* Serviced: the counter is reloaded, five times past 1.024 s. */
    ping(qts, WDT0);
    g_assert_cmphex(rd(qts, WDT0, RTIDWDCNTR), ==, PERIOD_TICKS - 1);
    for (int i = 0; i < 5; i++) {
        qtest_clock_step(qts, 900 * MS);
        ping(qts, WDT0);
    }
    g_assert_cmphex(rd(qts, WDT0, RTIWDSTATUS), ==, 0);
    g_assert_cmphex(rd(qts, WDT0, RTIDWDCNTR), ==, PERIOD_TICKS - 1);
    qtest_quit(qts);
}

static void test_expiry_interrupt_reaction(void)
{
    QTestState *qts = start(FALLBACK " -action watchdog=none");

    wdt_start(qts, WDT0, RXN_NMI, 0x5);
    qtest_clock_step(qts, (PERIOD_TICKS - 1) * (int64_t)TICK_NS);
    g_assert_cmphex(rd(qts, WDT0, RTIDWDCNTR), ==, 0);
    g_assert_cmpuint(qtest_get_irq_raises(qts, WDT0_SPI), ==, 0);
    qtest_clock_step(qts, TICK_NS);
    expect_watchdog_event(qts, "none");
    g_assert_cmphex(rd(qts, WDT0, RTIWDSTATUS), ==,
                    ST_DWDST | ST_END | ST_DWWD);
    /* RTI_INTR_WWD is a pulse (TRM Table 12-488) */
    g_assert_cmpuint(qtest_get_irq_raises(qts, WDT0_SPI), ==, 1);
    g_assert_false(qtest_get_irq(qts, WDT0_SPI));
    /* The counter wraps around and goes on. */
    g_assert_cmphex(rd(qts, WDT0, RTIDWDCNTR), ==, 0x1ffffff);
    /* 1 to DWWD clears all flags; no line moves */
    wr(qts, WDT0, RTIWDSTATUS, ST_DWWD);
    g_assert_cmphex(rd(qts, WDT0, RTIWDSTATUS), ==, 0);
    g_assert_cmpuint(qtest_get_irq_raises(qts, WDT0_SPI), ==, 1);
    g_assert_false(qtest_get_irq(qts, WDT0_SPI));
    qtest_quit(qts);
}

static void test_expiry_resets(void)
{
    QTestState *qts = start(FALLBACK);

    /* Reset reaction, default action: QEMU resets the machine. */
    wdt_start(qts, WDT0, RXN_RESET, 0x5);
    qtest_clock_step(qts, 1100 * MS);
    expect_watchdog_event(qts, "reset");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(rd(qts, WDT0, RTIDWDCTRL), ==, DWDCTRL_OFF);
    g_assert_cmphex(rd(qts, WDT0, RTIWDSTATUS), ==, 0);
    g_assert_false(qtest_get_irq(qts, WDT0_SPI));
    /* The interrupt reaction resets too (the ESM path, see the model). */
    wdt_start(qts, WDT0, RXN_NMI, 0x50);
    qtest_clock_step(qts, 1100 * MS);
    expect_watchdog_event(qts, "reset");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(rd(qts, WDT0, RTIDWDCTRL), ==, DWDCTRL_OFF);
    qtest_quit(qts);
}

/*
 * A bare machine, as the board: a violation raises the ESM event and the
 * flags stay; no watchdog action, no reset (TRM Table 12-488).
 */
static void test_expiry_board(void)
{
    QTestState *qts = start("");

    wdt_start(qts, WDT0, RXN_NMI, 0x5);
    qtest_clock_step(qts, 1100 * MS);
    g_assert_cmphex(rd(qts, WDT0, RTIWDSTATUS), ==,
                    ST_DWDST | ST_END | ST_DWWD);
    g_assert_cmphex(rd(qts, WDT0, RTIDWDCTRL), ==, DWDCTRL_ON);
    /* ESM0 pulse event 688: group 21, bit 16 */
    g_assert_cmphex(qtest_readl(qts, 0x00700000 + 0x400 + 21 * 0x20), ==,
                    1u << 16);
    /* the counter went on from 0x1FFFFFF; no second event after a clear */
    g_assert_cmpuint(rd(qts, WDT0, RTIDWDCNTR), >, PERIOD_TICKS);
    wr(qts, WDT0, RTIWDSTATUS, ST_DWWD);
    g_assert_cmphex(rd(qts, WDT0, RTIWDSTATUS), ==, 0);
    qtest_quit(qts);
}

static void test_window_violation(void)
{
    QTestState *qts = start(FALLBACK " -action watchdog=none");

    /* 50 % window: open in the last 512 ms of the 1.024 s period. */
    wdt_start(qts, WDT0, RXN_NMI, WIN_50);
    qtest_clock_step(qts, 300 * MS);
    ping(qts, WDT0);
    expect_watchdog_event(qts, "none");
    g_assert_cmphex(rd(qts, WDT0, RTIWDSTATUS), ==, ST_START | ST_DWWD);
    g_assert_cmpuint(qtest_get_irq_raises(qts, WDT0_SPI), ==, 1);
    /* The early service didn't reload the counter. */
    g_assert_cmpuint(rd(qts, WDT0, RTIDWDCNTR), <, PERIOD_TICKS - 9000);
    wr(qts, WDT0, RTIWDSTATUS, ST_DWWD);
    g_assert_false(qtest_get_irq(qts, WDT0_SPI));
    /* In the window the service is good. */
    qtest_clock_step(qts, 300 * MS);
    ping(qts, WDT0);
    g_assert_cmphex(rd(qts, WDT0, RTIWDSTATUS), ==, 0);
    g_assert_cmphex(rd(qts, WDT0, RTIDWDCNTR), ==, PERIOD_TICKS - 1);
    qtest_quit(qts);
}

static void test_wrong_key(void)
{
    QTestState *qts = start(FALLBACK " -action watchdog=none");

    /* Any key but 0xE51A/0xA35C is a violation, even in the window. */
    wdt_start(qts, WDT0, RXN_NMI, 0x5);
    qtest_clock_step(qts, 100 * MS);
    wr(qts, WDT0, RTIWDKEY, 0xe51a);
    wr(qts, WDT0, RTIWDKEY, 0x2345);
    expect_watchdog_event(qts, "none");
    g_assert_cmphex(rd(qts, WDT0, RTIWDSTATUS), ==, ST_KEYST | ST_DWWD);
    g_assert_cmpuint(qtest_get_irq_raises(qts, WDT0_SPI), ==, 1);
    g_assert_false(qtest_get_irq(qts, WDT0_SPI));
    /* The sequence was broken: 0xA35C now does nothing. */
    wr(qts, WDT0, RTIWDKEY, 0xa35c);
    g_assert_cmpuint(rd(qts, WDT0, RTIDWDCNTR), <, PERIOD_TICKS - 3000);
    /* Clearing KEYST leaves DWWD; no second pulse */
    wr(qts, WDT0, RTIWDSTATUS, ST_KEYST);
    g_assert_cmphex(rd(qts, WDT0, RTIWDSTATUS), ==, ST_DWWD);
    g_assert_cmpuint(qtest_get_irq_raises(qts, WDT0_SPI), ==, 1);
    qtest_quit(qts);
}

/*
 * TRM SPRUJ52E 12.9.2.2.4: an RTI counts only while its LPSC is in Enable.
 * RTI15 (watchdog8, TISCI 360) is PSC0 LPSC 86 on power domain 20 (TRM
 * Table 5-11); MDCTL NEXT 2 (Disable) holds RTIDWDCNTR, NEXT 3 resumes it.
 */
#define PSC0                0x00400000ULL
#define PSC_PTCMD           0x120
#define PSC_PDCTL(n)        (0x300 + 4 * (n))
#define PSC_MDSTAT(n)       (0x800 + 4 * (n))
#define PSC_MDCTL(n)        (0xa00 + 4 * (n))
#define RTI15_PD            20
#define RTI15_LPSC          86

static void rti15_lpsc(QTestState *qts, uint32_t next)
{
    wr(qts, PSC0, PSC_MDCTL(RTI15_LPSC), next);
    wr(qts, PSC0, PSC_PTCMD, 1u << RTI15_PD);
    g_assert_cmphex(rd(qts, PSC0, PSC_MDSTAT(RTI15_LPSC)) & 0x1f, ==, next);
}

/* RTI15's domain and LPSC on, as software does before using it */
static void rti15_on(QTestState *qts)
{
    wr(qts, PSC0, PSC_PDCTL(RTI15_PD), 1);
    rti15_lpsc(qts, 3);
}

static void test_no_gic_line(void)
{
    QTestState *qts = start(FALLBACK " -action watchdog=none");

    /* watchdog8 (RTI15) has no A72 GIC line; the action still happens. */
    rti15_on(qts);
    wdt_start(qts, WDT8, RXN_NMI, 0x5);
    qtest_clock_step(qts, 1100 * MS);
    expect_watchdog_event(qts, "none");
    g_assert_cmphex(rd(qts, WDT8, RTIWDSTATUS), ==,
                    ST_DWDST | ST_END | ST_DWWD);
    g_assert_cmphex(rd(qts, WDT0, RTIWDSTATUS), ==, 0);
    qtest_quit(qts);
}

/* The counter block as a stub with sheet 236's access per field */
static void test_counter_regs(void)
{
    QTestState *qts = start("");

    qtest_writel(qts, WDT0 + 0x00, 0xffffffff);     /* RTIGCTRL */
    g_assert_cmphex(qtest_readl(qts, WDT0 + 0x00), ==, 0x000f8003);
    qtest_writel(qts, WDT0 + 0x20, 0x1234);         /* RTICAFRC0: R */
    g_assert_cmphex(qtest_readl(qts, WDT0 + 0x20), ==, 0);
    qtest_writel(qts, WDT0 + 0x1c, 0x1234);         /* reserved */
    g_assert_cmphex(qtest_readl(qts, WDT0 + 0x1c), ==, 0);
    qtest_writel(qts, WDT0 + 0x80, 0x00070f0f);     /* RTISETINT W1TS */
    qtest_writel(qts, WDT0 + 0x84, 0x00000001);     /* RTICLEARINT W1TC */
    g_assert_cmphex(qtest_readl(qts, WDT0 + 0x80), ==, 0x00070f0e);
    g_assert_cmphex(qtest_readl(qts, WDT0 + 0x84), ==, 0x00070f0e);
    g_assert_cmphex(qtest_readl(qts, WDT0 + 0xac), ==, 0x05050505);
    qtest_writel(qts, WDT0 + 0xac, 0xffffffff);     /* INTCLRENABLE R/W */
    g_assert_cmphex(qtest_readl(qts, WDT0 + 0xac), ==, 0x0f0f0f0f);
    qtest_quit(qts);
}

/*
 * TRM 12.9.2.2.1, sheet 236: the counter blocks. RTICPUC0 1Fh: FRC0 steps
 * every 32 ticks of 32 kHz, once a millisecond.
 */
#define RTIGCTRL            0x00
#define RTITBCTRL           0x04
#define RTICAPCTRL          0x08
#define RTICOMPCTRL         0x0c
#define RTIFRC0             0x10
#define RTIUC0              0x14
#define RTICPUC0            0x18
#define RTICAFRC0           0x20
#define RTICAUC0            0x24
#define RTIFRC1             0x30
#define RTICOMP(x)          (0x50 + 8 * (x))
#define RTIUDCP(x)          (0x54 + 8 * (x))
#define RTITBLCOMP          0x70
#define RTITBHCOMP          0x74
#define RTIINTFLAG          0x88
#define RTICOMPCLR(x)       (0xb0 + 4 * (x))
#define TBINT               (1u << 16)
#define OVL0INT             (1u << 17)

static void test_counter_blocks(void)
{
    QTestState *qts = start("");

    wr(qts, WDT0, RTICPUC0, 31);
    wr(qts, WDT0, RTIGCTRL, 1);
    qtest_clock_step(qts, 100 * MS);            /* 3200 ticks */
    g_assert_cmphex(rd(qts, WDT0, RTIFRC0), ==, 100);
    g_assert_cmphex(rd(qts, WDT0, RTIUC0), ==, 0);
    qtest_clock_step(qts, MS / 2);              /* 16 ticks */
    /* RTIUC0 holds the count of the last RTIFRC0 read */
    g_assert_cmphex(rd(qts, WDT0, RTIUC0), ==, 0);
    g_assert_cmphex(rd(qts, WDT0, RTIFRC0), ==, 100);
    g_assert_cmphex(rd(qts, WDT0, RTIUC0), ==, 16);
    g_assert_cmphex(rd(qts, WDT0, RTIFRC1), ==, 0);     /* CNT1EN 0 */

    wr(qts, WDT0, RTIGCTRL, 0);                 /* stopped: they hold */
    qtest_clock_step(qts, 100 * MS);
    g_assert_cmphex(rd(qts, WDT0, RTIFRC0), ==, 100);
    g_assert_cmphex(rd(qts, WDT0, RTIUC0), ==, 16);

    /* preset: UC0 30 reaches RTICPUC0 in a tick, the next steps FRC0 */
    wr(qts, WDT0, RTIFRC0, 0x1000);
    wr(qts, WDT0, RTIUC0, 30);
    wr(qts, WDT0, RTIGCTRL, 1);
    qtest_clock_step(qts, 2 * TICK_NS);
    g_assert_cmphex(rd(qts, WDT0, RTIFRC0), ==, 0x1001);
    g_assert_cmphex(rd(qts, WDT0, RTIUC0), ==, 0);

    /*
     * FRC0 from FFFFFFFFh to 0 sets OVL0INT, and INT0-3: the four
     * compares at their reset 0 are on FRC0 (all W1TC)
     */
    wr(qts, WDT0, RTIGCTRL, 0);
    wr(qts, WDT0, RTIFRC0, 0xffffffff);
    wr(qts, WDT0, RTIUC0, 31);
    wr(qts, WDT0, RTIGCTRL, 1);
    g_assert_cmphex(rd(qts, WDT0, RTIINTFLAG), ==, 0);
    qtest_clock_step(qts, TICK_NS);
    g_assert_cmphex(rd(qts, WDT0, RTIFRC0), ==, 0);
    g_assert_cmphex(rd(qts, WDT0, RTIINTFLAG), ==, OVL0INT | 0xf);
    wr(qts, WDT0, RTIINTFLAG, OVL0INT | 0xf);
    g_assert_cmphex(rd(qts, WDT0, RTIINTFLAG), ==, 0);
    qtest_quit(qts);
}

/*
 * Compare 0 with auto-clear: set at FRC0 10, cleared at 20, each register
 * then 100h on; compare 1 without it stays set; compare 2 on the stopped
 * FRC1 never matches.
 */
static void test_compares(void)
{
    QTestState *qts = start("");

    wr(qts, WDT0, RTICPUC0, 31);
    wr(qts, WDT0, RTICOMPCTRL, 1u << 8);        /* COMPSEL2: FRC1 */
    wr(qts, WDT0, RTICOMP(0), 10);
    wr(qts, WDT0, RTIUDCP(0), 0x100);
    wr(qts, WDT0, RTICOMPCLR(0), 20);
    wr(qts, WDT0, RTIINTCLRENABLE, 0x05050500);
    wr(qts, WDT0, RTICOMP(1), 12);
    wr(qts, WDT0, RTICOMPCLR(1), 14);           /* auto-clear off: unused */
    wr(qts, WDT0, RTICOMP(2), 1);
    wr(qts, WDT0, RTIGCTRL, 1);

    qtest_clock_step(qts, 5 * MS);
    g_assert_cmphex(rd(qts, WDT0, RTIINTFLAG), ==, 0);
    qtest_clock_step(qts, 10 * MS);             /* FRC0 15 */
    g_assert_cmphex(rd(qts, WDT0, RTIINTFLAG), ==, 0x3);
    g_assert_cmphex(rd(qts, WDT0, RTICOMP(0)), ==, 10 + 0x100);
    g_assert_cmphex(rd(qts, WDT0, RTICOMPCLR(0)), ==, 20);
    g_assert_cmphex(rd(qts, WDT0, RTICOMP(1)), ==, 12);  /* RTIUDCP1 0 */
    qtest_clock_step(qts, 10 * MS);             /* FRC0 25 */
    g_assert_cmphex(rd(qts, WDT0, RTIINTFLAG), ==, 0x2);
    g_assert_cmphex(rd(qts, WDT0, RTICOMPCLR(0)), ==, 20 + 0x100);
    g_assert_cmphex(rd(qts, WDT0, RTICOMPCLR(1)), ==, 14);
    wr(qts, WDT0, RTIINTFLAG, 0x2);             /* W1TC */
    g_assert_cmphex(rd(qts, WDT0, RTIINTFLAG), ==, 0);

    /* the period: set again at 10Ah, cleared at 114h */
    qtest_clock_step(qts, (0x10a - 25) * MS);
    g_assert_cmphex(rd(qts, WDT0, RTIFRC0), ==, 0x10a);
    g_assert_cmphex(rd(qts, WDT0, RTIINTFLAG), ==, 0x1);
    g_assert_cmphex(rd(qts, WDT0, RTICOMP(0)), ==, 10 + 0x200);
    qtest_clock_step(qts, 10 * MS);
    g_assert_cmphex(rd(qts, WDT0, RTIINTFLAG), ==, 0);
    g_assert_cmphex(rd(qts, WDT0, RTICOMP(2)), ==, 1);
    qtest_quit(qts);
}

/*
 * TBEXT: FRC0 from the NTU input, tied low: no step. UC0 still counts; at
 * RTITBHCOMP after RTITBLCOMP (UC0 8, then 4 after the wrap: tick 36) the
 * supervisor clears TBEXT, sets TBINT and (INC) steps FRC0; UC0 clocks
 * FRC0 again from there.
 */
static void test_timebase_supervisor(void)
{
    QTestState *qts = start("");

    wr(qts, WDT0, RTICPUC0, 31);
    wr(qts, WDT0, RTITBLCOMP, 8);
    wr(qts, WDT0, RTITBHCOMP, 4);
    wr(qts, WDT0, RTITBCTRL, 3);                /* INC | TBEXT */
    wr(qts, WDT0, RTIGCTRL, 1);
    qtest_clock_step(qts, 32 * TICK_NS);
    g_assert_cmphex(rd(qts, WDT0, RTIFRC0), ==, 0);
    g_assert_cmphex(rd(qts, WDT0, RTITBCTRL), ==, 3);
    g_assert_cmphex(rd(qts, WDT0, RTIINTFLAG), ==, 0);
    wr(qts, WDT0, RTICPUC0, 5);                 /* ignored with TBEXT */
    g_assert_cmphex(rd(qts, WDT0, RTICPUC0), ==, 31);
    qtest_clock_step(qts, 32 * TICK_NS);        /* tick 64 */
    g_assert_cmphex(rd(qts, WDT0, RTITBCTRL), ==, 2);
    g_assert_cmphex(rd(qts, WDT0, RTIINTFLAG), ==, TBINT);
    g_assert_cmphex(rd(qts, WDT0, RTIFRC0), ==, 2);
    g_assert_cmphex(rd(qts, WDT0, RTIUC0), ==, 0);
    qtest_quit(qts);
}

/* Capture event source 1 (RTICAPCTRL CAPCNTR0 1) copies UC0 and FRC0 */
static void test_capture(void)
{
    QTestState *qts = start("");

    wr(qts, WDT0, RTICPUC0, 31);
    wr(qts, WDT0, RTICAPCTRL, 1);
    wr(qts, WDT0, RTIGCTRL, 1);
    qtest_clock_step(qts, 7 * MS + 5 * TICK_NS);
    qtest_set_irq_in(qts, "/machine/soc/watchdog0", "capture", 0, 1);
    qtest_set_irq_in(qts, "/machine/soc/watchdog0", "capture", 0, 0);
    g_assert_cmphex(rd(qts, WDT0, RTICAFRC0), ==, 0);   /* source 0 */
    qtest_set_irq_in(qts, "/machine/soc/watchdog0", "capture", 1, 1);
    qtest_set_irq_in(qts, "/machine/soc/watchdog0", "capture", 1, 0);
    qtest_clock_step(qts, 3 * MS);
    /* RTICAUC0 shows UC0 only after RTICAFRC0 is read */
    g_assert_cmphex(rd(qts, WDT0, RTICAUC0), ==, 0);
    g_assert_cmphex(rd(qts, WDT0, RTICAFRC0), ==, 7);
    g_assert_cmphex(rd(qts, WDT0, RTICAUC0), ==, 5);
    g_assert_cmphex(rd(qts, WDT0, RTIFRC0), ==, 10);
    qtest_quit(qts);
}

static void test_lpsc_gates_counter(void)
{
    QTestState *qts = start("");
    uint32_t c1, c2, c3;

    /* LPSC 86 off from reset: enabled, the watchdog holds its preload */
    g_assert_cmphex(rd(qts, PSC0, PSC_MDSTAT(RTI15_LPSC)) & 0x1f, ==, 0);
    wr(qts, WDT8, RTIDWDPRLD, 0xfff);   /* 2^25 ticks: no expiry here */
    wr(qts, WDT8, RTIDWWDRXNCTRL, RXN_NMI);
    wr(qts, WDT8, RTIDWWDSIZECTRL, 0x5);
    wr(qts, WDT8, RTIDWDCTRL, DWDCTRL_ON);
    qtest_clock_step(qts, 100 * MS);
    g_assert_cmphex(rd(qts, WDT8, RTIDWDCNTR), ==, 0x01ffffff);

    rti15_on(qts);
    qtest_clock_step(qts, 100 * MS);
    c1 = rd(qts, WDT8, RTIDWDCNTR);
    g_assert_cmpuint(0x01ffffff - c1, >=, 3200 - 1);

    rti15_lpsc(qts, 2);                 /* Disable: the count holds */
    c2 = rd(qts, WDT8, RTIDWDCNTR);
    qtest_clock_step(qts, 500 * MS);
    g_assert_cmphex(rd(qts, WDT8, RTIDWDCNTR), ==, c2);
    g_assert_cmpuint(c1 - c2, <=, 1);

    rti15_lpsc(qts, 3);                 /* Enable: on from the held count */
    qtest_clock_step(qts, 100 * MS);
    c3 = rd(qts, WDT8, RTIDWDCNTR);
    g_assert_cmpuint(c2 - c3, >=, 3200 - 1);
    g_assert_cmpuint(c2 - c3, <=, 3200 + 1);
    g_assert_cmphex(rd(qts, WDT8, RTIWDSTATUS) & ST_DWDST, ==, 0);
    qtest_quit(qts);
}

/*
 * TRM SPRUJ52E 12.9.2.2.4: in a reset-isolated warm reset the RTI of a
 * reset-isolated R5FSS is not reset; it stops counting until the R5FSS is
 * brought to Enable. RTI28 (watchdog13) sits on MAIN R5FSS0 core 0's
 * LPSC (PSC0 PD 24, LPSC 93); MDCTL.RESETISO is bit 12. A MAIN warm reset
 * (SW_MAIN_WARMRST) keeps it with RESETISO set, resets it without; a MAIN
 * power-on reset (SW_MAIN_POR) resets it either way. The warm reset keeps
 * the isolated LPSC's state too (5.3.7.5 step 3): in Disable (CLKSTOP)
 * the RTI holds its count till Enable, in Enable it counts on.
 */
#define WDT13               0x023c0000ULL
#define R5FSS0_PD           24
#define R5FSS0_C0_LPSC      93
#define MDCTL_RESETISO      (1u << 12)
#define WKUP_KICK0          0x43019008ULL       /* partition 6 */
#define WKUP_KICK1          0x4301900cULL
#define POR_RST_CTRL        0x43018170ULL
#define MAIN_WARM_RST       0x43018174ULL

static void r5fss0_c0_lpsc(QTestState *qts, uint32_t mdctl)
{
    wr(qts, PSC0, PSC_PDCTL(R5FSS0_PD), 1);
    wr(qts, PSC0, PSC_MDCTL(R5FSS0_C0_LPSC), mdctl);
    wr(qts, PSC0, PSC_PTCMD, 1u << R5FSS0_PD);
    g_assert_cmphex(rd(qts, PSC0, PSC_MDSTAT(R5FSS0_C0_LPSC)) & 0x1f, ==,
                    mdctl & 0x1f);
}

/* RTI28's DWD on, PRLD 0x7ff, NMI reaction: none of them reset values */
static void rti28_start(QTestState *qts)
{
    wr(qts, WDT13, RTIDWDPRLD, 0x7ff);
    wr(qts, WDT13, RTIDWWDRXNCTRL, RXN_NMI);
    wr(qts, WDT13, RTIDWDCTRL, DWDCTRL_ON);
}

static void main_reset(QTestState *qts, uint64_t reg)
{
    qtest_writel(qts, WKUP_KICK0, 0x68ef3490);
    qtest_writel(qts, WKUP_KICK1, 0xd172bc5a);
    qtest_writel(qts, reg, 0x60000);
    qtest_clock_step(qts, 1000);
}

static void rti28_was_reset(QTestState *qts)
{
    g_assert_cmphex(rd(qts, WDT13, RTIDWDCTRL), ==, DWDCTRL_OFF);
    g_assert_cmphex(rd(qts, WDT13, RTIDWDPRLD), ==, 0xfff);
    g_assert_cmphex(rd(qts, WDT13, RTIDWWDRXNCTRL), ==, RXN_RESET);
    g_assert_cmphex(rd(qts, WDT13, RTIDWDCNTR), ==, 0x1ffffff);
}

static void test_reset_isolated_warm_reset(void)
{
    QTestState *qts = start("");
    uint32_t c1, c2, c3;

    /*
     * isolated, its R5FSS in CLKSTOP (LPSC in Disable): the warm reset
     * keeps the RTI and the LPSC (TRM 5.3.7.5 step 3), the RTI holds its
     * count until the LPSC is brought to Enable (12.9.2.2.4)
     */
    r5fss0_c0_lpsc(qts, MDCTL_RESETISO | 3);
    rti28_start(qts);
    qtest_clock_step(qts, 100 * MS);
    r5fss0_c0_lpsc(qts, MDCTL_RESETISO | 2);
    c1 = rd(qts, WDT13, RTIDWDCNTR);
    g_assert_cmpuint(c1, <, 0x00ffffff);
    main_reset(qts, MAIN_WARM_RST);
    g_assert_cmphex(rd(qts, PSC0, PSC_MDCTL(R5FSS0_C0_LPSC)), ==,
                    MDCTL_RESETISO | 2);
    g_assert_cmphex(rd(qts, PSC0, PSC_MDSTAT(R5FSS0_C0_LPSC)) & 0x1f, ==, 2);
    g_assert_cmphex(rd(qts, WDT13, RTIDWDCTRL), ==, DWDCTRL_ON);
    g_assert_cmphex(rd(qts, WDT13, RTIDWDPRLD), ==, 0x7ff);
    g_assert_cmphex(rd(qts, WDT13, RTIDWWDRXNCTRL), ==, RXN_NMI);
    c2 = rd(qts, WDT13, RTIDWDCNTR);
    g_assert_cmpuint(c1 - c2, <=, 1);
    qtest_clock_step(qts, 100 * MS);   /* LPSC out of Enable: no count */
    g_assert_cmphex(rd(qts, WDT13, RTIDWDCNTR), ==, c2);
    r5fss0_c0_lpsc(qts, 3);            /* Enable: on from the held count */
    qtest_clock_step(qts, 100 * MS);
    c3 = rd(qts, WDT13, RTIDWDCNTR);
    g_assert_cmpuint(c3, <, c2);
    g_assert_cmphex(rd(qts, WDT13, RTIWDSTATUS) & ST_DWDST, ==, 0);

    /*
     * isolated in Enable: "resets and clocks are not affected" (5.3.7.5
     * Note): the LPSC stays in Enable and the RTI counts on through it
     */
    r5fss0_c0_lpsc(qts, MDCTL_RESETISO | 3);
    rti28_start(qts);
    qtest_clock_step(qts, 100 * MS);
    c1 = rd(qts, WDT13, RTIDWDCNTR);
    main_reset(qts, MAIN_WARM_RST);
    g_assert_cmphex(rd(qts, PSC0, PSC_MDSTAT(R5FSS0_C0_LPSC)) & 0x1f, ==, 3);
    g_assert_cmphex(rd(qts, WDT13, RTIDWDCTRL), ==, DWDCTRL_ON);
    qtest_clock_step(qts, 100 * MS);
    g_assert_cmpuint(rd(qts, WDT13, RTIDWDCNTR), <, c1);

    /* isolated, but a MAIN power-on reset: the RTI is reset */
    r5fss0_c0_lpsc(qts, MDCTL_RESETISO | 3);
    main_reset(qts, POR_RST_CTRL);
    rti28_was_reset(qts);

    /* not isolated: the warm reset resets the RTI */
    r5fss0_c0_lpsc(qts, 3);
    rti28_start(qts);
    qtest_clock_step(qts, 100 * MS);
    g_assert_cmpuint(rd(qts, WDT13, RTIDWDCNTR), <, 0x00ffffff);
    main_reset(qts, MAIN_WARM_RST);
    rti28_was_reset(qts);
    qtest_quit(qts);
}

/*
 * RTI28-33 and MCU_RTI0/1's RTI_INTR_WWD reach both cores of
 * their R5F pair's VIM (appendix 002-interrupts-outputs.csv), with
 * r5f=all. A wrong key pulses the line (TRM Table 12-488), in reaction
 * 0xA and 5h alike.
 */
static void rti_vim_case(uint64_t rti, const char *vim, int line)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,r5f=all "
                                 "-global ti-k3-rti.fallback-reset=off");
    g_autofree char *path = g_strdup_printf("/machine/soc/%s", vim);

    qtest_irq_intercept_in(qts, path);
    qtest_writel(qts, rti + RTIDWWDRXNCTRL, 0xa);
    g_assert_cmpuint(qtest_get_irq_raises(qts, line), ==, 0);
    qtest_writel(qts, rti + RTIDWDCTRL, 0xa98559da);    /* on */
    qtest_writel(qts, rti + RTIWDKEY, 0x1234);          /* wrong key */
    g_assert_cmpuint(qtest_get_irq_raises(qts, line), ==, 1);
    g_assert_false(qtest_get_irq(qts, line));
    qtest_quit(qts);
}

static void test_r5_vim_lines(void)
{
    /* one QEMU per case (r5f=all is slow): each pair's first or second core */
    rti_vim_case(0x023c0000, "main-r5f0-1-vim", 2);     /* RTI28 */
    rti_vim_case(0x02550000, "main-r5f2-0-vim", 3);     /* RTI33 */
    rti_vim_case(0x40600000, "mcu-r5f0-vim", 42);       /* MCU_RTI0 */
    rti_vim_case(0x40610000, "mcu-r5f1-vim", 43);       /* MCU_RTI1 */
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/ti-k3-rti/reset-values", test_reset_values);
    qtest_add_func("/ti-k3-rti/instances", test_instances);
    qtest_add_func("/ti-k3-rti/counter-regs", test_counter_regs);
    qtest_add_func("/ti-k3-rti/counter-blocks", test_counter_blocks);
    qtest_add_func("/ti-k3-rti/compares", test_compares);
    qtest_add_func("/ti-k3-rti/timebase-supervisor",
                   test_timebase_supervisor);
    qtest_add_func("/ti-k3-rti/capture", test_capture);
    qtest_add_func("/ti-k3-rti/r5-vim-lines", test_r5_vim_lines);
    qtest_add_func("/ti-k3-rti/preload-and-service",
                   test_preload_and_service);
    qtest_add_func("/ti-k3-rti/expiry-interrupt-reaction",
                   test_expiry_interrupt_reaction);
    qtest_add_func("/ti-k3-rti/expiry-resets", test_expiry_resets);
    qtest_add_func("/ti-k3-rti/expiry-board", test_expiry_board);
    qtest_add_func("/ti-k3-rti/window-violation", test_window_violation);
    qtest_add_func("/ti-k3-rti/wrong-key", test_wrong_key);
    qtest_add_func("/ti-k3-rti/no-gic-line", test_no_gic_line);
    qtest_add_func("/ti-k3-rti/lpsc-gates-counter", test_lpsc_gates_counter);
    qtest_add_func("/ti-k3-rti/reset-isolated-warm-reset",
                   test_reset_isolated_warm_reset);

    return g_test_run();
}
