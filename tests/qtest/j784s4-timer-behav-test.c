/*
 * QTest: TI J784S4 timer modules (TRM SPRUJ52E 12.9) by behaviour: the
 * RTI windowed watchdogs (12.9.2) and the DMTimer PWM output (12.9.3),
 * the rows of TRM 12.9 that had no case.
 *
 * Sources: TRM SPRUJ52E 12.9.2.1.3 (Tables 12-487/12-488: RTI_RST,
 * RTI_POR_RST, RTI_INTR_WWD_0), 12.9.2.2.2 (DWD), 12.9.2.2.3 (DWWD),
 * 12.9.2.2.4 (warm reset), 5.5.31.1 (unsupported RTI features), 5.3
 * (MAIN and MCU warm resets), 12.9.3.3.9 (PWM); register workbook
 * J784S4_Registers_Public_20250808 sheets 236 (RTI0: RTIWDKEY Table 2,
 * RTIDWWDSIZECTRL, RTIDWWDRXNCTRL notes), 76 (CTRL_MMR0 WWDn_CLKSEL,
 * TIMERIOn_CTRL; WKUP_CTRL_MMR0 MAIN/MCU_WARM_RST_CTRL), 241 (TIMER0);
 * appendix J784S4_Appendix_Public_20250628 sheet 1 (RTI0_INTR_WWD_OUT_0
 * to GIC500SS SPI_IN_240 and ESM0 pulse event 688).
 *
 * RTI0 counts at its reset clock, HFOSC0 (19.2 MHz on the EVM): a tick is
 * 52.083 ns. A bare machine: no fallback watchdog action, the violation's
 * only effect is RTI_INTR_WWD (ESM0 event 688).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define RTI0                0x02200000ULL
#define MCU_RTI0            0x40600000ULL
#define RTI0_GIC            (240 - 32)  /* GIC500SS_SPI_IN_240 */
#define ESM0_RAW21          (0x00700000ULL + 0x400 + 21 * 0x20)
#define ESM_RTI0            (1u << 16)  /* event 688 = group 21, bit 16 */

#define RTIGCTRL            0x00
#define RTICOMPCTRL         0x0c
#define RTIFRC0             0x10
#define RTICPUC0            0x18
#define RTICOMP0            0x50
#define RTIUDCP0            0x54
#define RTISETINT           0x80
#define RTIINTFLAG          0x88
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
#define KEY_ARM             0xe51a
#define KEY_SERVICE         0xa35c
#define RXN_NMI             0xa
#define WIN_100             0x5
#define WIN_50              0x50
#define WIN_25              0x500

#define ST_DWDST            (1u << 1)
#define ST_KEYST            (1u << 2)
#define ST_START            (1u << 3)
#define ST_END              (1u << 4)
#define ST_DWWD             (1u << 5)

#define CTRL_MMR0           0x00100000ULL
#define WWD0_CLKSEL         (CTRL_MMR0 + 0x8380)
#define TIMERIO_CTRL(n)     (CTRL_MMR0 + 0x4280 + 4 * (n))
#define WKUP_CTRL           0x43000000ULL
#define MAIN_WARM_RST_CTRL  (WKUP_CTRL + 0x18174)
#define MCU_WARM_RST_CTRL   (WKUP_CTRL + 0x1817c)
#define SW_WARMRST          0x00060000  /* 4'b0110 in bits 19:16 */

#define US                  1000LL
#define MS                  1000000LL
#define HZ                  19200000ULL         /* HFOSC0 on the EVM */
#define TICKS(ns)           ((uint64_t)(ns) * HZ / 1000000000ULL)

static uint32_t rd(QTestState *qts, uint64_t base, uint32_t off)
{
    return qtest_readl(qts, base + off);
}

static void wr(QTestState *qts, uint64_t base, uint32_t off, uint32_t val)
{
    qtest_writel(qts, base + off, val);
}

/* TRM 5.1.2.3: partition p of a CTRL_MMR, KICK0 then KICK1 */
static void unlock(QTestState *qts, uint64_t mmr, int p)
{
    qtest_writel(qts, mmr + p * 0x4000 + 0x1008, 0x68ef3490);
    qtest_writel(qts, mmr + p * 0x4000 + 0x100c, 0xd172bc5a);
}

static void service(QTestState *qts, uint64_t rti)
{
    wr(qts, rti, RTIWDKEY, KEY_ARM);
    wr(qts, rti, RTIWDKEY, KEY_SERVICE);
}

static void wdt_start(QTestState *qts, uint64_t rti, uint32_t prld,
                      uint32_t rxn, uint32_t size)
{
    wr(qts, rti, RTIDWDPRLD, prld);
    wr(qts, rti, RTIDWWDRXNCTRL, rxn);
    wr(qts, rti, RTIDWWDSIZECTRL, size);
    wr(qts, rti, RTIDWDCTRL, DWDCTRL_ON);
}

/* RTIDWDCNTR right after a load: PRLD in the upper 12 bits, 13 ones */
static uint32_t loaded(uint32_t prld)
{
    return (prld << 13) | 0x1fff;
}

/*
 * A read at the instant of a (re)load: the loaded value, or one less. With
 * this test's RTI clock (not a whole number of nanoseconds per tick) the
 * model's first tick falls within the same nanosecond (job
 * 20261201-091148-sup-3237283 read 01FFFFFEh); on the board a read always
 * arrives some cycles after the load, so TI gives no exact value here.
 */
static void assert_reloaded(QTestState *qts, uint64_t rti, uint32_t full)
{
    uint32_t c = rd(qts, rti, RTIDWDCNTR);

    g_assert_cmphex(c, <=, full);
    g_assert_cmphex(c, >=, full - 1);
}

/*
 * TRM 12.9.2 caution, 12.9.2.2.3 note, 5.5.31.1: on this device the
 * RTI is a windowed watchdog only; Table 12-488 lists one output,
 * RTI_INTR_WWD_0. A counter-block compare that matches with its
 * interrupt enabled sets its flag and drives nothing out of the RTI (no
 * GIC line, no ESM event); a watchdog violation does reach RTI0's line.
 */
static void test_rti_dwwd_only_output(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    wr(qts, RTI0, RTICPUC0, 1);             /* FRC0 steps every 2 ticks */
    wr(qts, RTI0, RTICOMPCTRL, 0);          /* COMP0 on FRC0 */
    wr(qts, RTI0, RTICOMP0, 10);
    wr(qts, RTI0, RTIUDCP0, 10);
    wr(qts, RTI0, RTISETINT, 0x1);          /* SETINT0 */
    wr(qts, RTI0, RTIGCTRL, 1);             /* CNT0EN */
    qtest_clock_step(qts, 10 * US);         /* 192 ticks: FRC0 96 */
    g_assert_cmpuint(rd(qts, RTI0, RTIFRC0), >=, 95);
    g_assert_cmphex(rd(qts, RTI0, RTIINTFLAG) & 0x1, ==, 0x1);
    g_assert_cmpuint(qtest_get_irq_raises(qts, RTI0_GIC), ==, 0);
    g_assert_false(qtest_get_irq(qts, RTI0_GIC));
    g_assert_cmphex(qtest_readl(qts, ESM0_RAW21) & ESM_RTI0, ==, 0);

    /* the watchdog's violation is RTI_INTR_WWD: GIC SPI_IN_240, ESM 688 */
    wdt_start(qts, RTI0, 0xfff, RXN_NMI, WIN_100);
    wr(qts, RTI0, RTIWDKEY, 0x1234);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, ST_KEYST | ST_DWWD);
    g_assert_cmpuint(qtest_get_irq_raises(qts, RTI0_GIC), ==, 1);
    g_assert_cmphex(qtest_readl(qts, ESM0_RAW21) & ESM_RTI0, ==, ESM_RTI0);
    qtest_quit(qts);
}

/*
 * R5, TRM Table 12-488: RTI_INTR_WWD_0 is a pulse. RTI0's line to the GIC
 * (SPI_IN_240) pulses once per event, in the reset reaction (5h, the
 * reset value) as in Ah; clearing RTIWDSTATUS moves no line; an expiry
 * while a flag is still set is no new event (12.9.2.2.3: "No second
 * exception for a time out").
 */
static void test_rti_intr_pulse(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    wdt_start(qts, RTI0, 0, 0x5, WIN_100);      /* 8192 ticks, 427 us */
    wr(qts, RTI0, RTIWDKEY, 0x1234);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, ST_KEYST | ST_DWWD);
    g_assert_cmpuint(qtest_get_irq_raises(qts, RTI0_GIC), ==, 1);
    g_assert_false(qtest_get_irq(qts, RTI0_GIC));
    g_assert_cmphex(qtest_readl(qts, ESM0_RAW21) & ESM_RTI0, ==, ESM_RTI0);
    wr(qts, RTI0, RTIWDSTATUS, ST_DWWD);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, 0);
    g_assert_cmpuint(qtest_get_irq_raises(qts, RTI0_GIC), ==, 1);
    g_assert_false(qtest_get_irq(qts, RTI0_GIC));
    /* the expiry: a second pulse */
    qtest_clock_step(qts, 500 * US);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==,
                    ST_DWDST | ST_END | ST_DWWD);
    g_assert_cmpuint(qtest_get_irq_raises(qts, RTI0_GIC), ==, 2);
    g_assert_false(qtest_get_irq(qts, RTI0_GIC));
    /* the wrap (2^25 ticks, 1.75 s) with the flags set: none */
    qtest_clock_step(qts, 2000 * MS);
    g_assert_cmpuint(qtest_get_irq_raises(qts, RTI0_GIC), ==, 2);
    qtest_quit(qts);
}

/*
 * TRM 12.9.2.1.1 and Table 12-487, sheet 76 WWD0_CLKSEL: RTI_FCLK is
 * chosen in the system module (CTRL_MMR0 partition 2): 0 HFOSC0 (the
 * reset value), 2 CLK_12M_RC, 3 CLK_32K. The watchdog's down counter
 * follows the selected clock (12.9.2.2.2: "decremented with RTI_FCLK
 * frequency").
 */
static uint32_t rti0_ticks_in(QTestState *qts, int64_t ns)
{
    uint32_t c = rd(qts, RTI0, RTIDWDCNTR);

    qtest_clock_step(qts, ns);
    return c - rd(qts, RTI0, RTIDWDCNTR);
}

static void test_rti_fclk_select(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint32_t n;

    g_assert_cmphex(qtest_readl(qts, WWD0_CLKSEL), ==, 0);
    wdt_start(qts, RTI0, 0xfff, RXN_NMI, WIN_100);
    /* HFOSC0: 19 200 ticks a millisecond */
    n = rti0_ticks_in(qts, 1 * MS);
    g_assert_cmpuint(n, >=, 19199);
    g_assert_cmpuint(n, <=, 19201);

    unlock(qts, CTRL_MMR0, 2);
    qtest_writel(qts, WWD0_CLKSEL, 3);      /* CLK_32K */
    g_assert_cmphex(qtest_readl(qts, WWD0_CLKSEL), ==, 3);
    n = rti0_ticks_in(qts, 100 * MS);
    g_assert_cmpuint(n, >=, 3200 - 1);      /* 32 kHz, 100 ms */
    g_assert_cmpuint(n, <=, 3277 + 1);

    qtest_writel(qts, WWD0_CLKSEL, 2);      /* CLK_12M_RC, 12-12.5 MHz */
    n = rti0_ticks_in(qts, 1 * MS);
    g_assert_cmpuint(n, >=, 12000 - 1);
    g_assert_cmpuint(n, <=, 12500 + 1);

    qtest_writel(qts, WWD0_CLKSEL, 0);      /* back to HFOSC0 */
    n = rti0_ticks_in(qts, 1 * MS);
    g_assert_cmpuint(n, >=, 19199);
    g_assert_cmpuint(n, <=, 19201);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, 0);
    qtest_quit(qts);
}

/*
 * R4, Table 12-487 (RTI_RST, RTI_POR_RST), 12.9.2.2.2 ("any system reset
 * will disable the DWD"), sheet 236 (every field "Reset Source:
 * mod_g_rst_n"): a power-on reset of the machine puts an RTI that was
 * enabled, counting, in violation and with its counter blocks running
 * back to sheet 236's resets, its watchdog off and not counting.
 */
static void test_rti_reset_inputs(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    wr(qts, RTI0, RTICPUC0, 3);
    wr(qts, RTI0, RTIGCTRL, 1);
    wr(qts, RTI0, RTISETINT, 0x5);
    wr(qts, RTI0, RTIINTCLRENABLE, 0x0f0f0f0f);
    wdt_start(qts, RTI0, 0x10, RXN_NMI, WIN_50);
    qtest_clock_step(qts, 1 * MS);
    wr(qts, RTI0, RTIWDKEY, 0x1234);        /* violation: flags set */
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, ST_KEYST | ST_DWWD);
    g_assert_cmpuint(rd(qts, RTI0, RTIFRC0), >, 0);

    qtest_system_reset(qts);
    g_assert_cmphex(rd(qts, RTI0, RTIDWDCTRL), ==, DWDCTRL_OFF);
    g_assert_cmphex(rd(qts, RTI0, RTIDWDPRLD), ==, 0xfff);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, 0);
    g_assert_cmphex(rd(qts, RTI0, RTIWDKEY), ==, KEY_SERVICE);
    g_assert_cmphex(rd(qts, RTI0, RTIDWDCNTR), ==, 0x1ffffff);
    g_assert_cmphex(rd(qts, RTI0, RTIDWWDRXNCTRL), ==, 0x5);
    g_assert_cmphex(rd(qts, RTI0, RTIDWWDSIZECTRL), ==, 0x5);
    g_assert_cmphex(rd(qts, RTI0, RTIGCTRL), ==, 0);
    g_assert_cmphex(rd(qts, RTI0, RTICPUC0), ==, 0);
    g_assert_cmphex(rd(qts, RTI0, RTISETINT), ==, 0);
    g_assert_cmphex(rd(qts, RTI0, RTIINTCLRENABLE), ==, 0x05050505);
    g_assert_cmphex(rd(qts, RTI0, RTIFRC0), ==, 0);
    /* nothing counts after the reset; the watchdog takes its enable again */
    qtest_clock_step(qts, 10 * MS);
    g_assert_cmphex(rd(qts, RTI0, RTIDWDCNTR), ==, 0x1ffffff);
    g_assert_cmphex(rd(qts, RTI0, RTIFRC0), ==, 0);
    wdt_start(qts, RTI0, 0xfff, RXN_NMI, WIN_100);
    g_assert_cmphex(rd(qts, RTI0, RTIDWDCTRL), ==, DWDCTRL_ON);
    qtest_quit(qts);
}

/*
 * R15, sheet 236 RTIWDKEY "Table 2. Example of a WDKEY sequence", step by
 * step: A35Ch with no E51Ah before it does nothing; E51Ah, also repeated,
 * arms; the next A35Ch services (the counter reloads); any other value is
 * a violation at once (KEYST, DWWD: "wrong key or key-sequence").
 */
static void test_rti_key_sequence_table(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    const uint32_t full = loaded(0xfff);
    uint32_t c;

    wdt_start(qts, RTI0, 0xfff, RXN_NMI, WIN_100);
    assert_reloaded(qts, RTI0, full);
    qtest_clock_step(qts, 1 * MS);

    /* steps 1, 2: A35Ch, A35Ch: no action */
    wr(qts, RTI0, RTIWDKEY, KEY_SERVICE);
    wr(qts, RTI0, RTIWDKEY, KEY_SERVICE);
    c = rd(qts, RTI0, RTIDWDCNTR);
    g_assert_cmpuint(c, <, full - TICKS(1 * MS) + 2);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, 0);
    /* steps 3-5: E51Ah three times: armed, no reload, no violation */
    wr(qts, RTI0, RTIWDKEY, KEY_ARM);
    wr(qts, RTI0, RTIWDKEY, KEY_ARM);
    wr(qts, RTI0, RTIWDKEY, KEY_ARM);
    g_assert_cmpuint(rd(qts, RTI0, RTIDWDCNTR), <=, c);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, 0);
    /* step 6: A35Ch: the watchdog is serviced */
    wr(qts, RTI0, RTIWDKEY, KEY_SERVICE);
    assert_reloaded(qts, RTI0, full);
    qtest_clock_step(qts, 1 * MS);
    /* step 7: A35Ch: no action */
    wr(qts, RTI0, RTIWDKEY, KEY_SERVICE);
    g_assert_cmpuint(rd(qts, RTI0, RTIDWDCNTR), <, full - TICKS(1 * MS) + 2);
    /* steps 8, 9: E51Ah, A35Ch: serviced */
    wr(qts, RTI0, RTIWDKEY, KEY_ARM);
    wr(qts, RTI0, RTIWDKEY, KEY_SERVICE);
    assert_reloaded(qts, RTI0, full);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ESM0_RAW21) & ESM_RTI0, ==, 0);
    /* steps 10, 11: E51Ah, 2345h: a wrong key, at once */
    wr(qts, RTI0, RTIWDKEY, KEY_ARM);
    wr(qts, RTI0, RTIWDKEY, 0x2345);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, ST_KEYST | ST_DWWD);
    g_assert_cmphex(qtest_readl(qts, ESM0_RAW21) & ESM_RTI0, ==, ESM_RTI0);
    qtest_quit(qts);
}

/*
 * TRM 12.9.2.2.3 and sheet 236 WWDRXN: the reaction is "reset" (5h, the
 * reset value, and any value but Ah) or a non-maskable interrupt (Ah).
 * Table 12-488 gives the RTI one output, RTI_INTR_WWD_0, and Tables
 * 5-28/5-29 no RTI reset: on this SoC a violation in either reaction is
 * that output, ESM0 pulse event 688 for RTI0 (appendix); the reset comes
 * from the ESM error pin and the PMIC when software routes the event
 * there (qtest /j784s4-esm/rti-pmic-reset, reaction 5h). Here nothing is
 * routed: the flags stay, the machine runs on, the counter wraps.
 */
static void rti_reaction_case(uint32_t rxn)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(rd(qts, RTI0, RTIDWWDRXNCTRL), ==, 0x5);
    wdt_start(qts, RTI0, 0, rxn, WIN_100);      /* 8192 ticks, 427 us */
    qtest_clock_step(qts, 400 * US);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ESM0_RAW21) & ESM_RTI0, ==, 0);
    qtest_clock_step(qts, 100 * US);            /* expired at 426.7 us */
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==,
                    ST_DWDST | ST_END | ST_DWWD);
    g_assert_cmphex(qtest_readl(qts, ESM0_RAW21) & ESM_RTI0, ==, ESM_RTI0);
    /* no reset: still enabled, counting on from the wrap */
    g_assert_cmphex(rd(qts, RTI0, RTIDWDCTRL), ==, DWDCTRL_ON);
    g_assert_cmpuint(rd(qts, RTI0, RTIDWDCNTR), >, loaded(0));
    qtest_quit(qts);
}

static void test_rti_reaction(void)
{
    rti_reaction_case(0x5);         /* "reset" (reset value) */
    rti_reaction_case(0x3);         /* any other value: "reset" */
    rti_reaction_case(RXN_NMI);     /* non-maskable interrupt */
}

/*
 * R23, sheet 236 RTIDWWDSIZECTRL and RTIDWWDRXNCTRL notes: a change made
 * before the service window opens takes effect at once; one made while it
 * is open only after the next service. (TRM 12.9.2.2.3 says changes "will
 * only take effect after the next servicing"; the register notes are the
 * finer rule.) PRLD 3: 32768 ticks, 1706.7 us; the 50 % window opens
 * 853.3 us after a load, the 25 % one 1280 us after.
 */
static void test_rti_window_change_timing(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    wdt_start(qts, RTI0, 3, RXN_NMI, WIN_50);
    /* closed window: 25 % at once; at 1000 us the 50 % one would be open */
    qtest_clock_step(qts, 200 * US);
    wr(qts, RTI0, RTIDWWDSIZECTRL, WIN_25);
    qtest_clock_step(qts, 800 * US);
    service(qts, RTI0);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, ST_START | ST_DWWD);
    wr(qts, RTI0, RTIWDSTATUS, ST_DWWD);
    qtest_clock_step(qts, 400 * US);            /* 1400 us: in 25 % */
    service(qts, RTI0);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, 0);
    assert_reloaded(qts, RTI0, loaded(3));

    /* closed window again: 50 % at once, a service at 1000 us is good */
    qtest_clock_step(qts, 200 * US);
    wr(qts, RTI0, RTIDWWDSIZECTRL, WIN_50);
    qtest_clock_step(qts, 800 * US);
    service(qts, RTI0);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, 0);

    /* open window: 25 % waits for the service, which 50 % still allows */
    qtest_clock_step(qts, 1000 * US);
    wr(qts, RTI0, RTIDWWDSIZECTRL, WIN_25);
    g_assert_cmphex(rd(qts, RTI0, RTIDWWDSIZECTRL), ==, WIN_25);
    qtest_clock_step(qts, 50 * US);
    service(qts, RTI0);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, 0);
    /* after it, 25 %: 1000 us into the period is too early */
    qtest_clock_step(qts, 1000 * US);
    service(qts, RTI0);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, ST_START | ST_DWWD);
    qtest_quit(qts);
}

/*
 * TRM 12.9.2.2.4: an ordinary SoC warm reset resets the RTI with the
 * rest of the SoC; its counters stop and it raises no interrupts. A MAIN
 * warm reset (WKUP_CTRL_MMR0 MAIN_WARM_RST_CTRL
 * SW_WARMRST 0110b) resets the MAIN RTIs; MCU_RTI0, in the MCU domain,
 * keeps its state; a device warm reset (MCU_WARM_RST_CTRL) resets both.
 */
static void test_rti_warm_reset(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    wdt_start(qts, RTI0, 0x20, RXN_NMI, WIN_100);
    wdt_start(qts, MCU_RTI0, 0x30, RXN_NMI, WIN_100);
    wr(qts, RTI0, RTIWDKEY, 0x1234);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, ST_KEYST | ST_DWWD);
    qtest_clock_step(qts, 1 * MS);

    unlock(qts, WKUP_CTRL, 6);
    qtest_writel(qts, MAIN_WARM_RST_CTRL, SW_WARMRST);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(rd(qts, RTI0, RTIDWDCTRL), ==, DWDCTRL_OFF);
    g_assert_cmphex(rd(qts, RTI0, RTIDWDPRLD), ==, 0xfff);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, 0);
    g_assert_cmphex(rd(qts, RTI0, RTIDWDCNTR), ==, 0x1ffffff);
    qtest_clock_step(qts, 10 * MS);
    g_assert_cmphex(rd(qts, RTI0, RTIDWDCNTR), ==, 0x1ffffff);
    g_assert_cmphex(rd(qts, RTI0, RTIWDSTATUS), ==, 0);
    /* the MCU domain's RTI is not in the MAIN reset */
    g_assert_cmphex(rd(qts, MCU_RTI0, RTIDWDCTRL), ==, DWDCTRL_ON);
    g_assert_cmphex(rd(qts, MCU_RTI0, RTIDWDPRLD), ==, 0x30);

    /* the device warm reset: every RTI */
    unlock(qts, WKUP_CTRL, 6);
    qtest_writel(qts, MCU_WARM_RST_CTRL, SW_WARMRST);
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(rd(qts, MCU_RTI0, RTIDWDCTRL), ==, DWDCTRL_OFF);
    g_assert_cmphex(rd(qts, MCU_RTI0, RTIDWDPRLD), ==, 0xfff);
    g_assert_cmphex(rd(qts, RTI0, RTIDWDCTRL), ==, DWDCTRL_OFF);
    qtest_quit(qts);
}

/*
 * TRM 12.9.3.3.9 and Table 12-502, sheet 76 TIMERIOn_CTRL OUT_SEL:
 * the PWM output in pulse mode (PT 0) on a TIMER_IO pin: one pulse per
 * overflow with TRG 1, one per overflow and one per match with TRG 2,
 * the line back at SCPWM (0) between pulses. TIMER2 on TIMER_IO0; TLDR
 * gives a 192-tick period (10 us), TMAR a match 96 ticks after the
 * reload.
 */
#define TIMER2              0x02420000ULL
#define TCLR                0x38
#define TCRR                0x3c
#define TLDR                0x40
#define TMAR                0x4c
#define TCLR_ST             (1u << 0)
#define TCLR_AR             (1u << 1)
#define TCLR_CE             (1u << 6)
#define TCLR_TRG(n)         ((n) << 10)
#define TICK_NS(k)          (((k) * 1000000000ULL + HZ - 1) / HZ)
#define CLK_NS              TICK_NS(1)          /* one functional clock */
#define TCLR_PRE_PS4        ((1u << 5) | (1u << 2))  /* PRE, PTV 1: PS 4 */

/* the virtual time now (qtest has no clock read: step 1 ns) */
static int64_t clock_now(QTestState *qts)
{
    return qtest_clock_step(qts, 1);
}

/* the virtual clock to @ns after @t0 */
static void step_to(QTestState *qts, int64_t t0, int64_t ns)
{
    int64_t now = clock_now(qts);

    g_assert_cmpint(t0 + ns, >=, now);
    if (t0 + ns > now) {
        qtest_clock_step(qts, t0 + ns - now);
    }
}

static void test_dmtimer_pwm_pulse(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    const uint32_t ldr = 0xffffffff - 191;
    unsigned base;
    int64_t t0;

    qtest_irq_intercept_out_named(qts, "/machine/soc", "timer-io-out");
    unlock(qts, CTRL_MMR0, 1);
    qtest_writel(qts, TIMERIO_CTRL(0), 2);      /* OUT_SEL: TIMER2 */
    wr(qts, TIMER2, TLDR, ldr);
    wr(qts, TIMER2, TMAR, ldr + 95);

    /* TRG 1: overflows at ticks 1, 193, 385, 577, 769, 961 */
    wr(qts, TIMER2, TCRR, 0xfffffffe);
    base = qtest_get_irq_raises(qts, 0);
    t0 = clock_now(qts);
    wr(qts, TIMER2, TCLR, TCLR_TRG(1) | TCLR_AR | TCLR_ST);
    step_to(qts, t0, TICK_NS(1) - 1);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0) - base, ==, 0);
    step_to(qts, t0, TICK_NS(1));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0) - base, ==, 1);
    /* the pulse lasts one prescaler period: here one functional clock */
    g_assert_true(qtest_get_irq(qts, 0));
    step_to(qts, t0, TICK_NS(1) + CLK_NS - 1);
    g_assert_true(qtest_get_irq(qts, 0));
    step_to(qts, t0, TICK_NS(1) + CLK_NS);
    g_assert_false(qtest_get_irq(qts, 0));
    step_to(qts, t0, TICK_NS(961) - 1);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0) - base, ==, 5);
    step_to(qts, t0, TICK_NS(961));
    g_assert_true(qtest_get_irq(qts, 0));
    step_to(qts, t0, TICK_NS(961) + CLK_NS);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0) - base, ==, 6);
    g_assert_false(qtest_get_irq(qts, 0));

    /* TRG 2 with CE: overflow (tick 1), match (97), overflow (193) */
    wr(qts, TIMER2, TCLR, 0);
    wr(qts, TIMER2, TCRR, 0xfffffffe);
    base = qtest_get_irq_raises(qts, 0);
    t0 = clock_now(qts);
    wr(qts, TIMER2, TCLR, TCLR_TRG(2) | TCLR_CE | TCLR_AR | TCLR_ST);
    step_to(qts, t0, TICK_NS(97) - 1);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0) - base, ==, 1);
    step_to(qts, t0, TICK_NS(97));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0) - base, ==, 2);
    step_to(qts, t0, TICK_NS(193));
    g_assert_true(qtest_get_irq(qts, 0));
    step_to(qts, t0, TICK_NS(193) + CLK_NS);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0) - base, ==, 3);
    g_assert_false(qtest_get_irq(qts, 0));
    /* stopped: no more pulses */
    wr(qts, TIMER2, TCLR, TCLR_TRG(2) | TCLR_CE | TCLR_AR);
    base = qtest_get_irq_raises(qts, 0);
    qtest_clock_step(qts, 50 * US);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0) - base, ==, 0);
    qtest_quit(qts);
}

/*
 * TRM 12.9.3.3.5 and 12.9.3.3.7: a PT 0 pulse lasts one prescaler period
 * on an overflow ("prescaler duration": PS functional clocks) and one
 * functional clock on a match ("timer clock duration"). TIMER2 on
 * TIMER_IO0 with PS 4.
 */
static void test_dmtimer_pulse_width(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    const int64_t ps4_ns = (4 * 1000000000ULL + HZ - 1) / HZ;   /* 209 */
    int64_t t0;

    qtest_irq_intercept_out_named(qts, "/machine/soc", "timer-io-out");
    unlock(qts, CTRL_MMR0, 1);
    qtest_writel(qts, TIMERIO_CTRL(0), 2);      /* OUT_SEL: TIMER2 */

    /* overflow at the first PS 4 tick (209 ns): high for 4 clocks */
    wr(qts, TIMER2, TLDR, 0xffffff00);
    wr(qts, TIMER2, TCRR, 0xfffffffe);
    t0 = clock_now(qts);
    wr(qts, TIMER2, TCLR, TCLR_PRE_PS4 | TCLR_TRG(1) | TCLR_AR | TCLR_ST);
    step_to(qts, t0, ps4_ns - 1);
    g_assert_false(qtest_get_irq(qts, 0));
    step_to(qts, t0, ps4_ns);
    g_assert_true(qtest_get_irq(qts, 0));
    step_to(qts, t0, 2 * ps4_ns - 1);
    g_assert_true(qtest_get_irq(qts, 0));
    step_to(qts, t0, 2 * ps4_ns);
    g_assert_false(qtest_get_irq(qts, 0));

    /* match at the second PS 4 tick (417 ns): high for one clock */
    wr(qts, TIMER2, TCLR, 0);
    wr(qts, TIMER2, TCRR, 0xfffffff0);
    wr(qts, TIMER2, TMAR, 0xfffffff2);
    t0 = clock_now(qts);
    wr(qts, TIMER2, TCLR, TCLR_PRE_PS4 | TCLR_TRG(2) | TCLR_CE |
       TCLR_AR | TCLR_ST);
    step_to(qts, t0, TICK_NS(8) - 1);           /* 2 x PS 4 = 8 clocks */
    g_assert_false(qtest_get_irq(qts, 0));
    step_to(qts, t0, TICK_NS(8));
    g_assert_true(qtest_get_irq(qts, 0));
    step_to(qts, t0, TICK_NS(8) + CLK_NS - 1);
    g_assert_true(qtest_get_irq(qts, 0));
    step_to(qts, t0, TICK_NS(8) + CLK_NS);
    g_assert_false(qtest_get_irq(qts, 0));

    /* stopped during a pulse: the line back at SCPWM (0) at once */
    wr(qts, TIMER2, TCLR, 0);
    wr(qts, TIMER2, TCRR, 0xfffffffe);
    t0 = clock_now(qts);
    wr(qts, TIMER2, TCLR, TCLR_PRE_PS4 | TCLR_TRG(1) | TCLR_AR | TCLR_ST);
    step_to(qts, t0, ps4_ns);
    g_assert_true(qtest_get_irq(qts, 0));
    wr(qts, TIMER2, TCLR, TCLR_PRE_PS4 | TCLR_TRG(1) | TCLR_AR);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-timer-behav/rti/dwwd-only-output",
                   test_rti_dwwd_only_output);
    qtest_add_func("/j784s4-timer-behav/rti/intr-pulse",
                   test_rti_intr_pulse);
    qtest_add_func("/j784s4-timer-behav/rti/fclk-select",
                   test_rti_fclk_select);
    qtest_add_func("/j784s4-timer-behav/rti/reset-inputs",
                   test_rti_reset_inputs);
    qtest_add_func("/j784s4-timer-behav/rti/key-sequence-table",
                   test_rti_key_sequence_table);
    qtest_add_func("/j784s4-timer-behav/rti/reaction",
                   test_rti_reaction);
    qtest_add_func("/j784s4-timer-behav/rti/window-change-timing",
                   test_rti_window_change_timing);
    qtest_add_func("/j784s4-timer-behav/rti/warm-reset",
                   test_rti_warm_reset);
    qtest_add_func("/j784s4-timer-behav/dmtimer/pwm-pulse",
                   test_dmtimer_pwm_pulse);
    qtest_add_func("/j784s4-timer-behav/dmtimer/pulse-width",
                   test_dmtimer_pulse_width);
    return g_test_run();
}
