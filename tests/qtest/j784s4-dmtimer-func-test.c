/*
 * QTests for the J784S4 DM timers' functions (ti-k3-dmtimer-v2 and the
 * SoC's timer pins): overflow timing, one-shot, the 1 ms tick, overflow
 * filtering, capture, PWM, the TIMERIO muxes, cascading and the MCU
 * timers' MCU_ESM0 events.
 *
 * Sources: TRM SPRUJ52E 12.9.3.3 (functions), 5.5.8.3 (cascade, pin
 * muxes); register workbook J784S4_Registers_Public_20250808 sheet 76
 * (CTRL_MMR_CFG0_TIMERn_CTRL 0x4200, TIMERIOn_CTRL 0x4280, MCU likewise);
 * TI appendix J784S4_Appendix_Public_20250628 (MCU_ESM0 events 54-63).
 *
 * All timers count at 19.2 MHz after reset (HFOSC0): a tick is 52.083 ns.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS        "-machine j784s4-evm,ctrlmmr-lock=off"

#define TIMER(n)            (0x02400000ULL + 0x10000ULL * (n))
#define MCU_TIMER(n)        (0x40400000ULL + 0x10000ULL * (n))
#define CTRL_MMR0           0x00100000ULL
#define MCU_CTRL_MMR0       0x40f00000ULL
#define TIMER_CTRL(n)       (0x4200 + 4 * (n))
#define TIMERIO_CTRL(n)     (0x4280 + 4 * (n))
#define CASCADE_EN          (1u << 8)
#define MCU_ESM0_RAW1       (0x40800000ULL + 0x400 + 0x20)

#define TIOCP_CFG           0x10
#define IRQSTATUS_RAW       0x24
#define IRQSTATUS           0x28
#define TCLR                0x38
#define TCRR                0x3c
#define TLDR                0x40
#define TMAR                0x4c
#define TCAR1               0x50
#define TCAR2               0x58
#define TPIR                0x5c
#define TNIR                0x60
#define TCVR                0x64
#define TOCR                0x68
#define TOWR                0x6c

#define IRQ_MAT             (1u << 0)
#define IRQ_OVF             (1u << 1)
#define IRQ_TCAR            (1u << 2)
#define ST                  (1u << 0)
#define AR                  (1u << 1)
#define CE                  (1u << 6)
#define SCPWM               (1u << 7)
#define TCM(n)              ((n) << 8)
#define TRG(n)              ((n) << 10)
#define PT                  (1u << 12)
#define CAPT_MODE           (1u << 13)
#define GPO_CFG             (1u << 14)
#define EMUFREE             (1u << 1)
#define IDLEMODE_SMART      (2u << 2)

#define US                  1000
#define TICK_NS(k)          (((k) * 1000000000ULL + 19199999) / 19200000)

static uint32_t rd(QTestState *qts, uint64_t base, uint32_t off)
{
    return qtest_readl(qts, base + off);
}

static void wr(QTestState *qts, uint64_t base, uint32_t off, uint32_t val)
{
    qtest_writel(qts, base + off, val);
}

/*
 * The virtual time for a start: qtest has no read of the clock and
 * "clock_step 0" fails (no advance), so step 1 ns and take the result.
 */
static int64_t clock_now(QTestState *qts)
{
    return qtest_clock_step(qts, 1);
}

/* Set the virtual clock to @ns after @t0 (fails if that is in the past). */
static void step_to(QTestState *qts, int64_t t0, int64_t ns)
{
    qtest_clock_set(qts, t0 + ns);
}

/* TRM 12.9.3.3.12.1.1 Note: the overflow at 0xFFFFFFFF, the wrap after. */
static void test_overflow_timing(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = TIMER(2);
    int64_t t0;

    wr(qts, b, TLDR, 0x1000);
    wr(qts, b, TCRR, 0xffffffff - 9);
    t0 = clock_now(qts);
    wr(qts, b, TCLR, ST | AR);
    step_to(qts, t0, TICK_NS(9) - 1);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, 0);
    step_to(qts, t0, TICK_NS(9));
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, IRQ_OVF);
    g_assert_cmphex(rd(qts, b, TCRR), ==, 0xffffffff);
    step_to(qts, t0, TICK_NS(10));
    g_assert_cmphex(rd(qts, b, TCRR), ==, 0x1000);

    /* One-shot: ST stays set for the tick at 0xFFFFFFFF, then 0 / stop. */
    wr(qts, b, IRQSTATUS, IRQ_OVF);
    wr(qts, b, TCLR, 0);
    wr(qts, b, TCRR, 0xffffffff - 4);
    t0 = clock_now(qts);
    wr(qts, b, TCLR, ST);
    step_to(qts, t0, TICK_NS(4));
    g_assert_cmphex(rd(qts, b, TCRR), ==, 0xffffffff);
    g_assert_cmphex(rd(qts, b, TCLR) & ST, ==, ST);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, IRQ_OVF);
    step_to(qts, t0, TICK_NS(5));
    g_assert_cmphex(rd(qts, b, TCRR), ==, 0);
    g_assert_cmphex(rd(qts, b, TCLR) & ST, ==, 0);

    /* A counter written to 0xFFFFFFFF wraps without an overflow event. */
    wr(qts, b, IRQSTATUS, IRQ_OVF);
    wr(qts, b, TCLR, ST | AR);
    wr(qts, b, TCRR, 0xffffffff);
    qtest_clock_step(qts, 1 * US);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, 0);
    g_assert_cmpuint(rd(qts, b, TCRR), >=, 0x1000);
    g_assert_cmpuint(rd(qts, b, TCRR), <=, 0x1000 + 20);

    /* A match on the reload value comes at the wrap (tick 0). */
    wr(qts, b, TCLR, 0);
    wr(qts, b, TMAR, 0x1000);
    wr(qts, b, TCRR, 0xfffffffe);
    t0 = clock_now(qts);
    wr(qts, b, TCLR, ST | AR | CE);
    step_to(qts, t0, TICK_NS(2) - 1);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW) & IRQ_MAT, ==, 0);
    step_to(qts, t0, TICK_NS(2));
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW) & IRQ_MAT, ==, IRQ_MAT);
    qtest_quit(qts);
}

/*
 * TRM 12.9.3.3.5.1: TPIR 232000, TNIR -768000, TLDR 0xFFFFFFE0 make the
 * mean period 32.768 ticks (the TRM's 1 ms at 32.768 kHz); without them
 * it is 32. TOWR 0xFFFFFF masks the interrupt, TOCR counts overflows.
 */
static void test_1ms_tick(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = TIMER(6), c = TIMER(8);
    int64_t t0;
    int32_t cvr;

    for (int i = 0; i < 2; i++) {
        uint64_t t = i ? c : b;

        wr(qts, t, TLDR, 0xffffffe0);
        wr(qts, t, TCRR, 0xffffffe0);
        wr(qts, t, TOWR, 0xffffff);
    }
    wr(qts, b, TPIR, 232000);
    wr(qts, b, TNIR, (uint32_t)-768000);
    t0 = clock_now(qts);
    wr(qts, b, TCLR, ST | AR);
    wr(qts, c, TCLR, ST | AR);
    /* 32768 ticks: 1000 corrected periods, 1024 plain ones */
    step_to(qts, t0, TICK_NS(32768) - 1);
    g_assert_cmpuint(rd(qts, b, TOCR), >=, 999);
    g_assert_cmpuint(rd(qts, b, TOCR), <=, 1000);
    g_assert_cmpuint(rd(qts, c, TOCR), >=, 1023);
    g_assert_cmpuint(rd(qts, c, TOCR), <=, 1024);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, 0);
    /* The accumulator stays within one increment of 0. */
    cvr = rd(qts, b, TCVR);
    g_assert_cmpint(cvr, >, -768000);
    g_assert_cmpint(cvr, <, 768000);
    g_assert_cmpint(rd(qts, c, TCVR), ==, 0);
    qtest_quit(qts);
}

/* TOWR n: the interrupt on every (n + 1)th overflow. */
static void test_overflow_filter(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = MCU_TIMER(7);
    int n = 0;

    wr(qts, b, TLDR, 0xffffffff - 95);  /* 96 ticks, 5 us */
    wr(qts, b, TCRR, 0xffffffff - 95);
    wr(qts, b, TOWR, 2);
    wr(qts, b, TCLR, ST | AR);
    for (int i = 0; i < 9; i++) {
        qtest_clock_step(qts, 5 * US);
        if (rd(qts, b, IRQSTATUS_RAW) & IRQ_OVF) {
            n++;
            wr(qts, b, IRQSTATUS, IRQ_OVF);
        }
    }
    g_assert_cmpint(n, ==, 3);
    qtest_quit(qts);
}

static void cap_pin(QTestState *qts, bool mcu, int pin, int level)
{
    qtest_set_irq_in(qts, "/machine/soc", mcu ? "mcu-timer-io" : "timer-io",
                     pin, level);
}

/* TRM 12.9.3.3.6 and Table 12-500; CAP_SEL picks the pin (sheet 76). */
static void test_capture(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = TIMER(2), m = MCU_TIMER(1);
    uint32_t v;

    qtest_writel(qts, CTRL_MMR0 + TIMER_CTRL(2), 3);    /* TIMERIO3 */
    wr(qts, b, TCLR, ST | GPO_CFG | TCM(1));
    qtest_clock_step(qts, 10 * US);
    /* another pin: nothing */
    cap_pin(qts, false, 4, 1);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, 0);
    /* first rising edge -> TCAR1 and the flag */
    cap_pin(qts, false, 3, 1);
    v = rd(qts, b, TCAR1);
    g_assert_cmpuint(v, >=, 190);
    g_assert_cmpuint(v, <=, 194);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, IRQ_TCAR);
    /* later edges are ignored until the flag is cleared */
    cap_pin(qts, false, 3, 0);
    qtest_clock_step(qts, 10 * US);
    cap_pin(qts, false, 3, 1);
    g_assert_cmphex(rd(qts, b, TCAR1), ==, v);
    g_assert_cmphex(rd(qts, b, TCAR2), ==, 0);
    wr(qts, b, IRQSTATUS, IRQ_TCAR);
    cap_pin(qts, false, 3, 0);  /* falling: not captured with TCM 1 */
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, 0);
    qtest_clock_step(qts, 10 * US);
    cap_pin(qts, false, 3, 1);
    g_assert_cmpuint(rd(qts, b, TCAR1), >=, v + 2 * 192 - 2);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, IRQ_TCAR);
    wr(qts, b, IRQSTATUS, IRQ_TCAR);

    /* CAPT_MODE 1, both edges: TCAR1 then TCAR2, the flag on the second */
    wr(qts, b, TCLR, ST | GPO_CFG | TCM(3) | CAPT_MODE);
    cap_pin(qts, false, 3, 0);
    v = rd(qts, b, TCAR1);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, 0);
    qtest_clock_step(qts, 5 * US);
    cap_pin(qts, false, 3, 1);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, IRQ_TCAR);
    g_assert_cmpuint(rd(qts, b, TCAR2) - v, >=, 95);
    g_assert_cmpuint(rd(qts, b, TCAR2) - v, <=, 97);
    /* TCM 0 -> capture mode clears the flag and restarts the logic */
    wr(qts, b, TCLR, ST | GPO_CFG | CAPT_MODE);
    wr(qts, b, TCLR, ST | GPO_CFG | TCM(2));
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, 0);
    cap_pin(qts, false, 3, 0);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, IRQ_TCAR);

    /* MCU: mcu_timer1 on MCU_TIMERIO9 */
    qtest_writel(qts, MCU_CTRL_MMR0 + TIMER_CTRL(1), 9);
    wr(qts, m, TCRR, 0x4242);
    wr(qts, m, TCLR, GPO_CFG | TCM(1));
    cap_pin(qts, true, 9, 1);
    g_assert_cmphex(rd(qts, m, TCAR1), ==, 0x4242);
    g_assert_cmphex(rd(qts, m, IRQSTATUS_RAW), ==, IRQ_TCAR);
    qtest_quit(qts);
}

/*
 * TRM 12.9.3.3.9 as TI Linux pwm-omap-dmtimer drives it: TRG 2, toggle,
 * AR, CE, start at 0xFFFFFFFE; high for TMAR - TLDR + 1 ticks.
 */
static void test_pwm_toggle(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = TIMER(2);
    const uint32_t ldr = 0xffffffff - 191;      /* period 192 ticks, 10 us */
    int64_t t0;

    qtest_irq_intercept_out_named(qts, "/machine/soc", "timer-io-out");
    qtest_writel(qts, CTRL_MMR0 + TIMERIO_CTRL(0), 2);
    wr(qts, b, TLDR, ldr);
    wr(qts, b, TMAR, ldr + 95);                 /* high 96 ticks, 5 us */
    wr(qts, b, TCLR, TRG(2) | PT | AR | CE);
    wr(qts, b, TCRR, 0xfffffffe);
    g_assert_false(qtest_get_irq(qts, 0));
    t0 = clock_now(qts);
    wr(qts, b, TCLR, TRG(2) | PT | AR | CE | ST);
    /* the first overflow (1 tick) sets the line */
    step_to(qts, t0, TICK_NS(1));
    g_assert_true(qtest_get_irq(qts, 0));
    /* the match, 96 ticks after it, clears it */
    step_to(qts, t0, TICK_NS(97) - 1);
    g_assert_true(qtest_get_irq(qts, 0));
    step_to(qts, t0, TICK_NS(97));
    g_assert_false(qtest_get_irq(qts, 0));
    /* the next overflow, one period after the first */
    step_to(qts, t0, TICK_NS(193) - 1);
    g_assert_false(qtest_get_irq(qts, 0));
    step_to(qts, t0, TICK_NS(193));
    g_assert_true(qtest_get_irq(qts, 0));
    /* the pin mux: another timer on TIMERIO0 */
    qtest_writel(qts, CTRL_MMR0 + TIMERIO_CTRL(0), 3);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_writel(qts, CTRL_MMR0 + TIMERIO_CTRL(0), 2);
    g_assert_true(qtest_get_irq(qts, 0));
    /* stop: the line goes to SCPWM */
    wr(qts, b, TCLR, TRG(2) | PT | AR | CE);
    g_assert_false(qtest_get_irq(qts, 0));
    wr(qts, b, TCLR, TRG(2) | PT | AR | CE | SCPWM);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

/*
 * TCLR GPO_CFG is the pad direction (Tables 12-500, 12-502): 0 the timer
 * drives its TIMER_IO pin (PWM), 1 the pin is a capture input and the
 * timer no longer drives it; capture still sees the pin.
 */
static void test_gpocfg_dir(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = TIMER(2);

    qtest_irq_intercept_out_named(qts, "/machine/soc", "timer-io-out");
    qtest_writel(qts, CTRL_MMR0 + TIMERIO_CTRL(0), 2);
    wr(qts, b, TCLR, TRG(1) | PT | SCPWM);     /* stopped: SCPWM level */
    g_assert_true(qtest_get_irq(qts, 0));
    wr(qts, b, TCLR, TRG(1) | PT | SCPWM | GPO_CFG);
    g_assert_false(qtest_get_irq(qts, 0));     /* an input: not driven */
    wr(qts, b, TCLR, TRG(1) | PT | SCPWM);
    g_assert_true(qtest_get_irq(qts, 0));      /* driven again */
    /* another timer on the pin is not affected by TIMER2's GPO_CFG */
    wr(qts, TIMER(3), TCLR, TRG(1) | PT | SCPWM);
    wr(qts, b, TCLR, TRG(1) | PT | SCPWM | GPO_CFG);
    qtest_writel(qts, CTRL_MMR0 + TIMERIO_CTRL(0), 3);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_writel(qts, CTRL_MMR0 + TIMERIO_CTRL(0), 2);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

/* TRG cleared while running: modulation stops at the next overflow. */
static void test_pwm_trg_stop(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = TIMER(5);
    const uint32_t ldr = 0xffffffff - 191;

    qtest_irq_intercept_out_named(qts, "/machine/soc", "timer-io-out");
    qtest_writel(qts, CTRL_MMR0 + TIMERIO_CTRL(7), 5);
    wr(qts, b, TLDR, ldr);
    wr(qts, b, TCRR, 0xfffffffe);
    wr(qts, b, TCLR, TRG(1) | PT | AR | ST);    /* toggle on overflow */
    qtest_clock_step(qts, 1 * US);
    g_assert_true(qtest_get_irq(qts, 7));
    wr(qts, b, TCLR, TRG(0) | PT | AR | ST);    /* SCPWM 0, trigger off */
    g_assert_true(qtest_get_irq(qts, 7));       /* held until overflow */
    qtest_clock_step(qts, 10 * US);
    g_assert_false(qtest_get_irq(qts, 7));
    qtest_clock_step(qts, 10 * US);
    g_assert_false(qtest_get_irq(qts, 7));
    qtest_quit(qts);
}

/* MCU_TIMERIOn_CTRL OUT_SEL: reset 0xF (high), 0xA low, a timer. */
static void test_mcu_out_sel(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_irq_intercept_out_named(qts, "/machine/soc", "mcu-timer-io-out");
    /* the intercept starts low: an OUT_SEL write updates the pin */
    qtest_writel(qts, MCU_CTRL_MMR0 + TIMERIO_CTRL(4), 0xf);
    g_assert_true(qtest_get_irq(qts, 4));
    qtest_writel(qts, MCU_CTRL_MMR0 + TIMERIO_CTRL(4), 0xa);
    g_assert_false(qtest_get_irq(qts, 4));
    qtest_writel(qts, MCU_CTRL_MMR0 + TIMERIO_CTRL(4), 0xd);
    g_assert_true(qtest_get_irq(qts, 4));
    qtest_writel(qts, MCU_CTRL_MMR0 + TIMERIO_CTRL(4), 6);  /* mcu_timer6 */
    g_assert_false(qtest_get_irq(qts, 4));
    wr(qts, MCU_TIMER(6), TCLR, SCPWM);
    g_assert_true(qtest_get_irq(qts, 4));
    /*
     * A machine reset: OUT_SEL back to its reset value 0xF, "driven high"
     * (sheet 76 MCU_TIMERIOn_CTRL), whatever the pin was before.
     */
    qtest_writel(qts, MCU_CTRL_MMR0 + TIMERIO_CTRL(4), 0xa);
    g_assert_false(qtest_get_irq(qts, 4));
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + TIMERIO_CTRL(4)), ==,
                    0xf);
    g_assert_true(qtest_get_irq(qts, 4));
    qtest_quit(qts);
}

/*
 * TRM 5.5.8.3: with TIMER1_CTRL CASCADE_EN, main_timer1 counts the PWM
 * edges of main_timer0 (here one pulse per overflow, every 5 us).
 */
static void test_cascade(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t t0b = TIMER(0), t1b = TIMER(1);

    wr(qts, t0b, TLDR, 0xffffffff - 95);
    wr(qts, t0b, TCRR, 0xffffffff - 95);
    wr(qts, t0b, TCLR, TRG(1) | AR | ST);       /* pulse per overflow */
    qtest_writel(qts, CTRL_MMR0 + TIMER_CTRL(1), CASCADE_EN);
    wr(qts, t1b, TCRR, 0xfffffffd);
    wr(qts, t1b, TLDR, 0x10);
    wr(qts, t1b, TCLR, ST | AR);
    /* 2.5 us in: no edge yet; the cascaded timer does not count */
    qtest_clock_step(qts, 2500);
    g_assert_cmphex(rd(qts, t1b, TCRR), ==, 0xfffffffd);
    /* 4 overflows of timer0: 0xFFFFFFFE, 0xFFFFFFFF (overflow), 0x10, 0x11 */
    qtest_clock_step(qts, 5 * US);
    g_assert_cmphex(rd(qts, t1b, TCRR), ==, 0xfffffffe);
    qtest_clock_step(qts, 5 * US);
    g_assert_cmphex(rd(qts, t1b, TCRR), ==, 0xffffffff);
    g_assert_cmphex(rd(qts, t1b, IRQSTATUS_RAW), ==, IRQ_OVF);
    qtest_clock_step(qts, 10 * US);
    g_assert_cmphex(rd(qts, t1b, TCRR), ==, 0x11);
    /* toggle mode: one rising edge every second overflow */
    wr(qts, t0b, TCLR, TRG(1) | PT | AR | ST);
    qtest_clock_step(qts, 40 * US);
    g_assert_cmpuint(rd(qts, t1b, TCRR), >=, 0x11 + 3);
    g_assert_cmpuint(rd(qts, t1b, TCRR), <=, 0x11 + 5);
    /* cascade off: back to the 19.2 MHz clock */
    qtest_writel(qts, CTRL_MMR0 + TIMER_CTRL(1), 0);
    wr(qts, t1b, TCRR, 0);
    qtest_clock_step(qts, 5 * US);
    g_assert_cmpuint(rd(qts, t1b, TCRR), >=, 95);
    g_assert_cmpuint(rd(qts, t1b, TCRR), <=, 97);
    qtest_quit(qts);
}

/* Appendix: MCU_TIMERn_INTR_PEND_OUT_0 -> MCU_ESM0 level event 54 + n. */
static void test_mcu_esm(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmphex(qtest_readl(qts, MCU_ESM0_RAW1) & (1u << 25), ==, 0);
    wr(qts, MCU_TIMER(3), 0x2c, IRQ_OVF);       /* IRQSTATUS_SET */
    wr(qts, MCU_TIMER(3), IRQSTATUS_RAW, IRQ_OVF);
    /* event 57 = group 1 bit 25 */
    g_assert_cmphex(qtest_readl(qts, MCU_ESM0_RAW1) & (1u << 25), ==,
                    1u << 25);
    qtest_quit(qts);
}

/*
 * TRM 12.9.3.3.11: in emulation (the timer's suspend input high, a
 * debugger halting the core) EMUFREE 0 freezes the prescaler and counter,
 * no overflow comes, and both resume on exit; EMUFREE 1 runs on.
 */
static void suspend(QTestState *qts, int level)
{
    qtest_set_irq_in(qts, "/machine/soc/main_timer2", "suspend", 0, level);
}

static void test_emufree(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t b = TIMER(2);
    int64_t t0;

    g_assert_cmphex(rd(qts, b, TIOCP_CFG), ==, IDLEMODE_SMART);
    t0 = clock_now(qts);
    wr(qts, b, TCLR, ST | AR);
    step_to(qts, t0, TICK_NS(10));
    g_assert_cmpuint(rd(qts, b, TCRR), ==, 10);

    /* EMUFREE 0 (reset): frozen while suspended. */
    suspend(qts, 1);
    qtest_clock_step(qts, 10 * US);
    g_assert_cmpuint(rd(qts, b, TCRR), ==, 10);
    g_assert_cmphex(rd(qts, b, TCLR) & ST, ==, ST);

    /* EMUFREE 1: runs on while suspended. */
    t0 = clock_now(qts);
    wr(qts, b, TIOCP_CFG, IDLEMODE_SMART | EMUFREE);
    g_assert_cmphex(rd(qts, b, TIOCP_CFG), ==, IDLEMODE_SMART | EMUFREE);
    step_to(qts, t0, TICK_NS(5));
    g_assert_cmpuint(rd(qts, b, TCRR), ==, 15);

    /* Back to EMUFREE 0: frozen again; resumes when the suspend ends. */
    wr(qts, b, TIOCP_CFG, IDLEMODE_SMART);
    qtest_clock_step(qts, 10 * US);
    g_assert_cmpuint(rd(qts, b, TCRR), ==, 15);
    t0 = clock_now(qts);
    suspend(qts, 0);
    step_to(qts, t0, TICK_NS(3));
    g_assert_cmpuint(rd(qts, b, TCRR), ==, 18);

    /* Frozen near overflow: no overflow until the suspend ends. */
    suspend(qts, 1);
    wr(qts, b, TLDR, 0x100);
    wr(qts, b, TCRR, 0xffffffff - 2);
    qtest_clock_step(qts, 10 * US);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, 0);
    g_assert_cmphex(rd(qts, b, TCRR), ==, 0xffffffff - 2);
    t0 = clock_now(qts);
    suspend(qts, 0);
    step_to(qts, t0, TICK_NS(2) - 1);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, 0);
    step_to(qts, t0, TICK_NS(2));
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, IRQ_OVF);
    step_to(qts, t0, TICK_NS(3));
    g_assert_cmphex(rd(qts, b, TCRR), ==, 0x100);

    /* EMUFREE 1: an overflow comes while suspended. */
    wr(qts, b, IRQSTATUS, IRQ_OVF);
    wr(qts, b, TIOCP_CFG, IDLEMODE_SMART | EMUFREE);
    suspend(qts, 1);
    wr(qts, b, TCRR, 0xffffffff - 2);
    qtest_clock_step(qts, 1 * US);
    g_assert_cmphex(rd(qts, b, IRQSTATUS_RAW), ==, IRQ_OVF);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-dmtimer/func/overflow-timing",
                   test_overflow_timing);
    qtest_add_func("/j784s4-dmtimer/func/1ms-tick", test_1ms_tick);
    qtest_add_func("/j784s4-dmtimer/func/overflow-filter",
                   test_overflow_filter);
    qtest_add_func("/j784s4-dmtimer/func/capture", test_capture);
    qtest_add_func("/j784s4-dmtimer/func/pwm-toggle", test_pwm_toggle);
    qtest_add_func("/j784s4-dmtimer/func/pwm-trg-stop", test_pwm_trg_stop);
    qtest_add_func("/j784s4-dmtimer/func/gpocfg-dir", test_gpocfg_dir);
    qtest_add_func("/j784s4-dmtimer/func/mcu-out-sel", test_mcu_out_sel);
    qtest_add_func("/j784s4-dmtimer/func/cascade", test_cascade);
    qtest_add_func("/j784s4-dmtimer/func/mcu-esm", test_mcu_esm);
    qtest_add_func("/j784s4-dmtimer/func/emufree", test_emufree);

    return g_test_run();
}
