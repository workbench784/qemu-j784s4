/*
 * TI K3 DM timer, v2 register layout (DMTIMER1MS, TIDR 0x50003900)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Registers, fields, access and reset values: TI's J784S4 TRM SPRUJ52E
 *   (revised September 2025), register workbook
 *   J784S4_Registers_Public_20250808.xlsx, sheet 241_TIMER0 (DMTIMER1MS_*,
 *   TIMER0-19 at 0x02400000 + n * 0x10000, MCU_TIMER0-9 at 0x40400000 +
 *   n * 0x10000; workbook sheet 241). Behaviour: TRM 12.9.3 "Timers"
 *   (pages 2176-2195) and 5.5.8 (integration: cascading, TIMERIO muxes).
 * - What software does: TI Linux 11.02.18 drivers/clocksource/
 *   timer-ti-dm.c and drivers/pwm/pwm-omap-dmtimer.c, TI U-Boot 11.02.18
 *   drivers/timer/omap-timer.c, read as references only (nothing copied).
 *   A non-zero TIDR[31:16] makes Linux pick the "v2" layout.
 * - The counting engine is new code (QEMU timers on the virtual clock,
 *   exact tick times from the functional clock rate).
 *
 * What is modelled (TRM 12.9.3.3)
 * -------------------------------
 * - The counter: up-counting from TCRR at fclk / PS (PS = 2^(PTV+1) with
 *   PRE, else 1). The overflow event comes when TCRR reaches 0xFFFFFFFF
 *   (12.9.3.3.12.1.1 Note); one tick later the counter wraps: reloaded
 *   from TLDR (AR 1) or stopped at 0 with ST cleared (one-shot,
 *   12.9.3.3.5). Only counting reaches 0xFFFFFFFF: a counter written to
 *   0xFFFFFFFF wraps at its next tick without an overflow event (reading
 *   of the PWM text "start the counter at 0xFFFF FFFE ... to ensure an
 *   overflow first").
 * - Compare (12.9.3.3.7): with CE, the match event when the counter
 *   reaches TMAR, and when a write (TCRR, TTGR, TMAR, TCLR setting CE)
 *   makes them equal ("reset value matching effect").
 * - The 1 ms tick (12.9.3.3.5.1, Table 12-493): at each auto-reload the
 *   signs of Add1 = TCVR + TPIR, Add2 = TCVR + TNIR and Add3 = Add1 +
 *   Add2 choose TLDR or TLDR - 1, and TCVR becomes Add2 or Add1 (inferred:
 *   the accumulator keeps the error of the periods taken; with TPIR, TNIR
 *   and TCVR 0 the reload is TLDR, as the TRM says).
 * - TOCR/TOWR (12.9.3.3.5.1): overflows counted, the interrupt only when
 *   TOCR equals TOWR (then TOCR = 0).
 * - Interrupts: IRQSTATUS_RAW (W1 sets), IRQSTATUS (raw AND enable; W1
 *   clears), IRQSTATUS_SET/CLR; one level line (TRM Table 12-490
 *   TIMER_INTR_PEND, Level), so IRQ_EOI is stored only ("Unused when
 *   using the level interrupt line", sheet).
 * - PWM output (12.9.3.3.9): TRG 1 overflow, 2 overflow and match; PT 0
 *   pulse (a zero-width pulse away from the current level: QEMU lines have
 *   no duration), PT 1 toggle, the first toggle with TRG 2 an overflow
 *   (Note); SCPWM sets the line while stopped or with TRG 0; TRG cleared
 *   while running stops the modulation at the next overflow, the line then
 *   SCPWM (reading). The line is "pwm"; GPO_CFG drives "gpocfg".
 * - Capture (12.9.3.3.6): edges of the "capture" input per TCM (1 rising,
 *   2 falling, 3 both) store the counter in TCAR1 (CAPT_MODE 0: first
 *   event, interrupt) or TCAR1 then TCAR2 (CAPT_MODE 1: interrupt on the
 *   second); later edges are ignored until TCAR_IT_FLAG is cleared by a
 *   write of 1 or TCM goes from 0 to a capture mode.
 * - Cascade (5.5.8.3): with "cascade-en" the counter counts the rising
 *   edges of "cascade-clk" (the previous even timer's PWM output) through
 *   its prescaler instead of the functional clock.
 * - Posted writes (12.9.3.3.12.1.1): with TSICR POSTED, a write to TCLR,
 *   TCRR, TLDR, TTGR, TMAR, TPIR, TNIR, TCVR, TOCR or TOWR sets its TWPS
 *   W_PEND bit for 3 functional clock cycles (TRM: 2.5 to 3.5); the write
 *   itself takes effect at once, except that a start (TCLR ST 0 to 1)
 *   begins counting when that bit clears and a stop (ST 1 to 0) ends it
 *   then (12.9.3.3.10 ST latency). A TPIR or TNIR write while a TCVR write
 *   is pending discards the TCVR write: TCVR goes back to its value from
 *   before it (12.9.3.3.12.1.1 Note).
 * - TIOCP_CFG SOFTRESET (12.9.3.3.3) resets the module and reads 0; TSICR
 *   SFT resets the functional part (TCLR, TCRR, TLDR, TMAR, TCAR1/2, TPIR,
 *   TNIR, TCVR, TOCR, TOWR, the capture logic, the PWM line); TTGR reads
 *   0xFFFFFFFF (sheet); TSICR READ_MODE and READ_AFTER_IDLE are write-only
 *   (sheet access W, read 0) and change read timing only.
 * - Emulation (12.9.3.3.11): input "suspend" (PI_SUSPEND, high while a
 *   debugger halts the core) freezes the prescaler and counter when
 *   TIOCP_CFG EMUFREE is 0, so no overflow or match comes; EMUFREE 1 runs
 *   on. Nothing on the SoC drives it: QEMU's gdb stop halts the whole
 *   virtual clock, which is EMUFREE 0's freeze for every timer at once.
 *
 * Not modelled (stored, -d unimp once)
 * ------------------------------------
 * - TIOCP_CFG IDLEMODE: the clock-stop handshake with the PSC (the PSC
 *   model asks no module). IRQWAKEEN is stored: smart-idle with wake-up is
 *   not supported on this device (TRM 12.9.3.1.2), so it has no function.
 * - Timing below one access: the ST resynchronization latency of a
 *   non-posted write, and non-posted stalls. A write made while one is pending to the same
 *   register replaces it (TRM: the previous one is discarded), which a
 *   write that takes effect at once gives as well.
 *
 * The functional clock is clock input "clk" (on the J784S4 the DMSC
 * model's output for the timer's TISCI TIMER_TCLK_CLK, which follows TISCI
 * SET_CLOCK_PARENT / SET_FREQ and the CTRL_MMR clock selects); a change
 * while counting keeps the count. Without a connected clock, the
 * "clock-frequency" property.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/host-utils.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-clock.h"
#include "hw/timer/ti-k3-dmtimer-v2.h"
#include "migration/vmstate.h"
#include "trace.h"

#define A_TIDR              0x00
#define A_TIOCP_CFG         0x10
#define A_IRQ_EOI           0x20
#define A_IRQSTATUS_RAW     0x24
#define A_IRQSTATUS         0x28
#define A_IRQSTATUS_SET     0x2c
#define A_IRQSTATUS_CLR     0x30
#define A_IRQWAKEEN         0x34
#define A_TCLR              0x38
#define A_TCRR              0x3c
#define A_TLDR              0x40
#define A_TTGR              0x44
#define A_TWPS              0x48
#define A_TMAR              0x4c
#define A_TCAR1             0x50
#define A_TSICR             0x54
#define A_TCAR2             0x58
#define A_TPIR              0x5c
#define A_TNIR              0x60
#define A_TCVR              0x64
#define A_TOCR              0x68
#define A_TOWR              0x6c

#define TIDR_VALUE          0x50003900u
/* rd_msb_reg / wr_lsb_reg: no half of a 16-bit access is held */
#define NO_REG              0xffff

#define TIOCP_SOFTRESET     (1u << 0)
#define TIOCP_EMUFREE       (1u << 1)
#define TIOCP_IDLEMODE      (3u << 2)
#define TIOCP_MASK          0xfu
#define TIOCP_RESET         0x8u

#define IRQ_MAT             (1u << 0)
#define IRQ_OVF             (1u << 1)
#define IRQ_TCAR            (1u << 2)
#define IRQ_MASK            0x7u

#define TCLR_ST             (1u << 0)
#define TCLR_AR             (1u << 1)
#define TCLR_PTV_SHIFT      2
#define TCLR_PTV_MASK       (7u << TCLR_PTV_SHIFT)
#define TCLR_PRE            (1u << 5)
#define TCLR_CE             (1u << 6)
#define TCLR_SCPWM          (1u << 7)
#define TCLR_TCM_SHIFT      8
#define TCLR_TCM_MASK       (3u << TCLR_TCM_SHIFT)
#define TCLR_TRG_SHIFT      10
#define TCLR_TRG_MASK       (3u << TCLR_TRG_SHIFT)
#define TCLR_PT             (1u << 12)
#define TCLR_CAPT_MODE      (1u << 13)
#define TCLR_GPO_CFG        (1u << 14)
#define TCLR_MASK           0x7fffu
/* Bits whose change restarts the counter's tick (prescaler reset). */
#define TCLR_RATE_BITS      (TCLR_PRE | TCLR_PTV_MASK)

#define TSICR_SFT           (1u << 1)
#define TSICR_POSTED        (1u << 2)
#define TSICR_READ_MODE     (1u << 3)
#define TSICR_READ_AFTER_IDLE (1u << 4)
/* Stored; only POSTED reads back (READ_MODE, READ_AFTER_IDLE: access W). */
#define TSICR_STORE         (TSICR_POSTED | TSICR_READ_MODE | \
                             TSICR_READ_AFTER_IDLE)
#define TSICR_READABLE      TSICR_POSTED

/* TWPS W_PEND_* bits (sheet 241 l. TWPS): TCLR 0 .. TOWR 9 */
#define WP_TCLR             (1u << 0)
#define WP_TCRR             (1u << 1)
#define WP_TLDR             (1u << 2)
#define WP_TTGR             (1u << 3)
#define WP_TMAR             (1u << 4)
#define WP_TPIR             (1u << 5)
#define WP_TNIR             (1u << 6)
#define WP_TCVR             (1u << 7)
#define WP_TOCR             (1u << 8)
#define WP_TOWR             (1u << 9)
/* The posted-write window, in functional clock cycles (TRM: 2.5-3.5). */
#define WP_CYCLES           3

#define TOCR_MASK           0xffffffu

#define NS                  NANOSECONDS_PER_SECOND
/* The event timer is not re-armed sooner than this after it ran. */
#define DMTIMER_MIN_REARM_NS 1000
/* Events taken in one catch-up before the counter is rebased (a storm). */
#define DMTIMER_MAX_EVENTS  (1u << 20)

/* The event time of a cascaded timer: its PT 0 pulse has no width. */
#define DMTIMER_NO_WIDTH    INT64_MIN

/*
 * Emulation suspend (12.9.3.3.11): with EMUFREE 0 the prescaler and the
 * counter are frozen while the "suspend" input is high; with EMUFREE 1 the
 * timer runs on.
 */
static bool dmtimer_frozen(TIK3DmTimerV2State *s)
{
    return s->suspend && !(s->tiocp_cfg & TIOCP_EMUFREE);
}

static bool dmtimer_counting(TIK3DmTimerV2State *s)
{
    return ((s->tclr & TCLR_ST) || s->stop_pending) && !s->cascade_en &&
           !dmtimer_frozen(s);
}

/* The functional clock: the clock input if connected, else the property. */
static uint32_t dmtimer_fclk_hz(TIK3DmTimerV2State *s)
{
    if (clock_has_source(s->clk)) {
        return MAX(clock_get_hz(s->clk), 1);
    }
    return s->freq_hz;
}

static uint32_t dmtimer_ps(TIK3DmTimerV2State *s)
{
    if (s->tclr & TCLR_PRE) {
        return 2u << ((s->tclr & TCLR_PTV_MASK) >> TCLR_PTV_SHIFT);
    }
    return 1;
}

static uint32_t dmtimer_tick_hz(TIK3DmTimerV2State *s)
{
    return MAX(dmtimer_fclk_hz(s) / dmtimer_ps(s), 1);
}

static int64_t dmtimer_now(void)
{
    return qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
}

/* Ticks of the current segment completed at @now. */
static uint64_t dmtimer_ticks_at(TIK3DmTimerV2State *s, int64_t now)
{
    if (now <= s->seg_ns) {
        return 0;
    }
    return muldiv64(now - s->seg_ns, s->seg_hz, NS);
}

/* The time of tick @k of the current segment (k < 2^33). */
static int64_t dmtimer_time_of(TIK3DmTimerV2State *s, uint64_t k)
{
    return s->seg_ns + (k * NS + s->seg_hz - 1) / s->seg_hz;
}

/* Ticks from the segment start until the counter reaches 0xFFFFFFFF. */
static uint64_t dmtimer_ovf_k(TIK3DmTimerV2State *s)
{
    return 0xffffffffull - s->seg_cnt;
}

/* The next tick index with an event (match, overflow, wrap). */
static uint64_t dmtimer_next_event(TIK3DmTimerV2State *s)
{
    uint64_t ovf = dmtimer_ovf_k(s);
    uint64_t e = ovf + 1;                       /* the wrap */

    if (ovf >= s->next_k) {
        e = ovf;
    }
    if ((s->tclr & TCLR_CE) && s->tmar >= s->seg_cnt) {
        uint64_t m = s->tmar - s->seg_cnt;

        if (m >= s->next_k && m < e) {
            e = m;
        }
    }
    return e;
}

static void dmtimer_update_irq(TIK3DmTimerV2State *s)
{
    int level = !!(s->irq_raw & s->irq_enable & IRQ_MASK);

    trace_ti_k3_dmtimer_v2_irq(s->name, s->irq_raw & s->irq_enable, level);
    qemu_set_irq(s->irq, level);
}

static void dmtimer_event(TIK3DmTimerV2State *s, uint32_t bits)
{
    s->irq_raw |= bits;
    dmtimer_update_irq(s);
}

static void dmtimer_set_pwm(TIK3DmTimerV2State *s, bool level)
{
    if (s->pwm_level != level) {
        s->pwm_level = level;
        trace_ti_k3_dmtimer_v2_pwm(s->name, level);
        qemu_set_irq(s->pwm, level);
    }
}

/* The end of a PT 0 pulse: the line back at its idle level. */
static void dmtimer_pulse_done(void *opaque)
{
    TIK3DmTimerV2State *s = opaque;

    if (s->pulse_pending) {
        s->pulse_pending = false;
        dmtimer_set_pwm(s, s->pulse_idle);
    }
}

static void dmtimer_pulse_cancel(TIK3DmTimerV2State *s)
{
    timer_del(s->pulse_timer);
    s->pulse_pending = false;
}

/*
 * A PT 0 pulse from event time @t (12.9.3.3.5, 12.9.3.3.7): an overflow
 * pulse lasts one prescaler period (PS functional clocks), a match pulse
 * one functional clock. A pulse due while one is still out ends that one
 * and starts again, so each event gives the line a rising edge; a pulse
 * already over by now (events taken late, or a cascaded timer) is a rise
 * and a fall at once.
 */
static void dmtimer_pwm_pulse(TIK3DmTimerV2State *s, bool ovf, int64_t t)
{
    uint64_t fclk = dmtimer_fclk_hz(s);
    uint64_t clks = ovf ? dmtimer_ps(s) : 1;
    int64_t end = t == DMTIMER_NO_WIDTH ? t :
                  t + (int64_t)((clks * NS + fclk - 1) / fclk);
    bool idle = s->pulse_pending ? s->pulse_idle : s->pwm_level;

    dmtimer_pulse_cancel(s);
    dmtimer_set_pwm(s, idle);
    dmtimer_set_pwm(s, !idle);
    if (end <= dmtimer_now()) {
        dmtimer_set_pwm(s, idle);
        return;
    }
    s->pulse_idle = idle;
    s->pulse_pending = true;
    timer_mod(s->pulse_timer, end);
}

/*
 * An overflow (@ovf) or match event at @t on the PWM output (12.9.3.3.9).
 *
 * HW-VERIFY(dmtimer): TRG cleared while the timer runs holds the line until the next overflow, then the line takes SCPWM; TI: 12.9.3.3.9, "Modulation synchronously stops when the TRG bit field is cleared and overflow occurs", the level after it not said; check: PWM on a TIMER_IO pin with TRG 2 / PT 1, clear TRG mid-period, watch the pin on a scope.
 * HW-VERIFY(dmtimer): TRG 3 gives no trigger; TI: sheet 241 TCLR TRG lists 0, 1 and 2 only, 3 silent; check: TRG 3 with PT 1, watch the pin.
 * HW-VERIFY(dmtimer): a PT 0 pulse goes away from the line's current level (a low pulse when SCPWM is 1) and lasts PS functional clocks (overflow) or one functional clock (match); TI: 12.9.3.3.5 and 12.9.3.3.7, "one positive pulse (prescaler duration)" / "(timer clock duration)", Figure 12-562 (SCPWM 1) not readable as text; check: PT 0 with SCPWM 0 and 1, measure the pulse's polarity and width on the pin.
 */
static void dmtimer_pwm_event(TIK3DmTimerV2State *s, bool ovf, int64_t t)
{
    unsigned trg = (s->tclr & TCLR_TRG_MASK) >> TCLR_TRG_SHIFT;

    if (s->pwm_stop_pending) {
        if (ovf) {
            s->pwm_stop_pending = false;
            dmtimer_set_pwm(s, s->tclr & TCLR_SCPWM);
        }
        return;
    }
    if (trg == 0 || trg == 3 || (!ovf && trg != 2)) {
        return;
    }
    if (s->tclr & TCLR_PT) {
        if (ovf || s->pwm_ovf_seen) {
            dmtimer_set_pwm(s, !s->pwm_level);
        }
    } else {
        dmtimer_pwm_pulse(s, ovf, t);
    }
    if (ovf) {
        s->pwm_ovf_seen = true;
    }
}

static void dmtimer_match_event(TIK3DmTimerV2State *s, int64_t t)
{
    dmtimer_event(s, IRQ_MAT);
    dmtimer_pwm_event(s, false, t);
}

/* The counter reached 0xFFFFFFFF. */
static void dmtimer_overflow_event(TIK3DmTimerV2State *s, int64_t t)
{
    /* TOWR masks that many overflows before each interrupt. */
    if ((s->tocr & TOCR_MASK) == (s->towr & TOCR_MASK)) {
        s->tocr = 0;
        dmtimer_event(s, IRQ_OVF);
    } else {
        s->tocr = (s->tocr + 1) & TOCR_MASK;
    }
    dmtimer_pwm_event(s, true, t);
}

/*
 * The 1 ms tick: the reload value at an auto-reload (Table 12-493).
 *
 * HW-VERIFY(dmtimer): TCVR becomes Add1 (TCVR + TPIR) after a TLDR - 1 period and Add2 (TCVR + TNIR) after a TLDR period, and the table's two N/A rows load TLDR; TI: 12.9.3.3.5.1, Table 12-493 and Figure 12-558 give the three adders and the sign rule, silent on what is written back to TCVR; check: 32.768 kHz clock, TPIR 232000, TNIR -768000, TLDR 0xFFFFFFE0: read TCVR after each overflow and count the 32- and 33-tick periods in 1 s (768 and 232 expected).
 */
static uint32_t dmtimer_reload(TIK3DmTimerV2State *s)
{
    uint32_t a1 = s->tcvr + s->tpir;
    uint32_t a2 = s->tcvr + s->tnir;
    uint32_t a3 = a1 + a2;
    bool m1 = a1 >> 31, m2 = a2 >> 31, m3 = a3 >> 31;

    if ((m2 && m3) || (m1 && m2)) {
        s->tcvr = a1;
        return s->tldr - 1;
    }
    s->tcvr = a2;
    return s->tldr;
}

/*
 * Start a segment counting from @cnt at @t; @from_wrap: tick 0 counts.
 *
 * HW-VERIFY(dmtimer): a counter written to (or started at) 0xFFFFFFFF wraps at its next tick with no overflow event (next_k 1 skips tick 0); TI: 12.9.3.3.12.1.1 Note, the overflow comes "when the value of TIMER_TCRR reaches 0xFFFF FFFF", and 12.9.3.3.9 "start the counter at 0xFFFF FFFE value (to ensure an overflow first)"; a load of 0xFFFFFFFF itself silent; check: write TCRR 0xFFFFFFFF, start, read IRQSTATUS_RAW OVF after 2 ticks.
 */
static void dmtimer_seg_start(TIK3DmTimerV2State *s, int64_t t, uint32_t cnt,
                              bool from_wrap)
{
    s->seg_ns = t;
    s->seg_cnt = cnt;
    s->seg_hz = dmtimer_tick_hz(s);
    s->next_k = from_wrap ? 0 : 1;
}

/* Take every event due by now. */
static void dmtimer_sync(TIK3DmTimerV2State *s)
{
    int64_t now, et;
    uint64_t kn;
    unsigned n = 0;

    if (!dmtimer_counting(s)) {
        return;
    }
    now = dmtimer_now();
    kn = dmtimer_ticks_at(s, now);
    while (dmtimer_counting(s)) {
        uint64_t e = dmtimer_next_event(s);
        uint64_t ovf = dmtimer_ovf_k(s);
        bool match;

        if (e > kn) {
            return;
        }
        if (++n > DMTIMER_MAX_EVENTS) {
            if (!s->storm_logged) {
                qemu_log_mask(LOG_GUEST_ERROR, "%s: more than %u timer "
                              "events at once (TLDR 0x%x): counter rebased, "
                              "events dropped (logged once)\n", s->name,
                              DMTIMER_MAX_EVENTS, s->tldr);
                s->storm_logged = true;
            }
            dmtimer_seg_start(s, now, s->seg_cnt + kn, false);
            return;
        }
        match = (s->tclr & TCLR_CE) && s->tmar >= s->seg_cnt &&
                s->tmar - s->seg_cnt == e;
        s->next_k = e + 1;
        et = dmtimer_time_of(s, e);
        if (match) {
            dmtimer_match_event(s, et);
        }
        if (e == ovf) {
            dmtimer_overflow_event(s, et);
        }
        if (e == ovf + 1) {
            int64_t t = dmtimer_time_of(s, e);

            if (s->tclr & TCLR_AR) {
                dmtimer_seg_start(s, t, dmtimer_reload(s), true);
                kn = dmtimer_ticks_at(s, now);
            } else {
                /*
                 * HW-VERIFY(dmtimer): one-shot clears TCLR ST at the wrap; TI: 12.9.3.3.5, "the counter is stopped after counting overflow occurs (the counter value remains at 0)", the ST bit's read-back silent (sheet 241 TCLR ST: R/W); check: AR 0, start near overflow, read TCLR after the overflow.
                 */
                s->tclr &= ~TCLR_ST;
                s->stop_pending = false;
                timer_del(s->stop_timer);
                s->tcrr = 0;
            }
        }
    }
}

static void dmtimer_schedule(TIK3DmTimerV2State *s, bool from_cb)
{
    int64_t t;

    if (!dmtimer_counting(s)) {
        timer_del(s->timer);
        return;
    }
    t = dmtimer_time_of(s, dmtimer_next_event(s));
    if (from_cb) {
        t = MAX(t, s->last_cb_ns + DMTIMER_MIN_REARM_NS);
    }
    timer_mod(s->timer, t);
}

static void dmtimer_cb(void *opaque)
{
    TIK3DmTimerV2State *s = opaque;

    s->last_cb_ns = dmtimer_now();
    dmtimer_sync(s);
    dmtimer_schedule(s, true);
}

/* The counter now (after dmtimer_sync()). */
static uint32_t dmtimer_count(TIK3DmTimerV2State *s)
{
    if (!dmtimer_counting(s)) {
        return s->tcrr;
    }
    return s->seg_cnt + dmtimer_ticks_at(s, dmtimer_now());
}

/* Stop counting on the clock: keep the count in tcrr. */
static void dmtimer_freeze(TIK3DmTimerV2State *s)
{
    if (dmtimer_counting(s)) {
        s->tcrr = dmtimer_count(s);
    }
}

/* Load the counter with @cnt (prescaler reset) and go on counting. */
static void dmtimer_load(TIK3DmTimerV2State *s, uint32_t cnt)
{
    s->tcrr = cnt;
    s->presc_cnt = 0;
    if (dmtimer_counting(s)) {
        dmtimer_seg_start(s, dmtimer_now(), cnt, false);
    }
}

/*
 * A write made the counter equal to TMAR (or set CE while equal).
 *
 * HW-VERIFY(dmtimer): a match event at once when a TCRR, TTGR or TMAR write or a TCLR write setting CE leaves the counter equal to TMAR, running or stopped; TI: 12.9.3.3.7 compares the counter with TMAR all the time and has software write TIMER_TMAR before setting TIMER_TCLR[6] CE so the reset values give no spurious match (so CE with TCRR = TMAR = 0 matches); the three other writes silent; check: timer stopped, CE 1, write TMAR = TCRR, read IRQSTATUS_RAW MAT.
 */
static void dmtimer_check_match_now(TIK3DmTimerV2State *s)
{
    if ((s->tclr & TCLR_CE) && dmtimer_count(s) == s->tmar) {
        dmtimer_match_event(s, dmtimer_now());
    }
}

/*
 * One counting edge in cascade mode (the same rules as the clock).
 *
 * HW-VERIFY(dmtimer): cascaded, the odd timer counts the rising edges of the even timer's PWM line, through its own prescaler, and its functional clock select has no effect; TI: 12.9.3.1: TIMERi's PWM output edges, at the rate wanted, are what advance TIMERi+1's counter; 5.4 clock tables (the PWM output is FCLK parent 1, selected by TIMERn_CTRL[8]); which edge silent; check: TIMER0 PWM toggle mode at a known rate, CASCADE_EN on TIMER1, compare TIMER1's count with TIMER0's overflow count (1:2 for rising edges only).
 */
static void dmtimer_ext_tick(TIK3DmTimerV2State *s)
{
    if (s->tcrr == 0xffffffffu) {
        if (!(s->tclr & TCLR_AR)) {
            s->tclr &= ~TCLR_ST;
            s->tcrr = 0;
            return;
        }
        s->tcrr = dmtimer_reload(s);
        if ((s->tclr & TCLR_CE) && s->tcrr == s->tmar) {
            dmtimer_match_event(s, DMTIMER_NO_WIDTH);
        }
        if (s->tcrr == 0xffffffffu) {
            dmtimer_overflow_event(s, DMTIMER_NO_WIDTH);
        }
        return;
    }
    s->tcrr++;
    if ((s->tclr & TCLR_CE) && s->tcrr == s->tmar) {
        dmtimer_match_event(s, DMTIMER_NO_WIDTH);
    }
    if (s->tcrr == 0xffffffffu) {
        dmtimer_overflow_event(s, DMTIMER_NO_WIDTH);
    }
}

static void dmtimer_cascade_clk(void *opaque, int n, int level)
{
    TIK3DmTimerV2State *s = opaque;
    bool rise = level && !s->cascade_clk;

    s->cascade_clk = level;
    if (!rise || !s->cascade_en || !(s->tclr & TCLR_ST) ||
        dmtimer_frozen(s)) {
        return;
    }
    if (++s->presc_cnt < dmtimer_ps(s)) {
        return;
    }
    s->presc_cnt = 0;
    dmtimer_ext_tick(s);
}

/*
 * Enter or leave the frozen state: the count is kept, counting resumes
 * from it.
 *
 * HW-VERIFY(dmtimer): on leaving the emulation suspend the counter goes on from the frozen count with a fresh prescaler period (the part of a prescaler period done before the freeze is lost) and a pending posted write is not held; TI: 12.9.3.3.11, "the prescaler and timer are frozen and both resume on exit from emulation mode", the prescaler's phase and TWPS silent; check: TIMER2 PRE 1 PTV 7, EMUFREE 0, halt the R5F or A72 core the timer suspends with (CCS), resume, time the next count.
 */
static void dmtimer_set_frozen(TIK3DmTimerV2State *s, bool suspend,
                               uint32_t tiocp_cfg)
{
    dmtimer_sync(s);
    dmtimer_freeze(s);
    s->suspend = suspend;
    s->tiocp_cfg = tiocp_cfg;
    if (dmtimer_counting(s)) {
        dmtimer_seg_start(s, dmtimer_now(), s->tcrr, false);
    }
    dmtimer_schedule(s, false);
}

/* The PI_SUSPEND input: high while the debugger halts the core. */
static void dmtimer_suspend_in(void *opaque, int n, int level)
{
    TIK3DmTimerV2State *s = opaque;

    if (s->suspend == !!level) {
        return;
    }
    dmtimer_set_frozen(s, level, s->tiocp_cfg);
}

static void dmtimer_cascade_en(void *opaque, int n, int level)
{
    TIK3DmTimerV2State *s = opaque;

    if (s->cascade_en == !!level) {
        return;
    }
    dmtimer_sync(s);
    dmtimer_freeze(s);
    s->cascade_en = level;
    dmtimer_load(s, s->tcrr);
    dmtimer_schedule(s, false);
}

static void dmtimer_capture_in(void *opaque, int n, int level)
{
    TIK3DmTimerV2State *s = opaque;
    unsigned tcm = (s->tclr & TCLR_TCM_MASK) >> TCLR_TCM_SHIFT;
    bool rise = level;
    uint32_t v;

    if (s->cap_level == !!level) {
        return;
    }
    s->cap_level = level;
    if (tcm == 0 || (tcm == 1 && !rise) || (tcm == 2 && rise)) {
        return;
    }
    /*
     * HW-VERIFY(dmtimer): an edge is captured whether the timer is started or not (the frozen count is stored), and at once, not after two timer clocks; TI: 12.9.3.3.6 samples the pin with the functional clock ("input to prescaler"), 12.9.3.3.11 "internally synchronized on two timer-clock rising edges"; capture with ST 0 silent; check: ST 0, TCM 1, pulse the TIMER_IO pin, read IRQSTATUS_RAW TCAR and TCAR1.
     */
    dmtimer_sync(s);
    v = dmtimer_count(s);
    if (!(s->tclr & TCLR_CAPT_MODE)) {
        if (s->cap_count == 0) {
            s->tcar1 = v;
            s->cap_count = 1;
            dmtimer_event(s, IRQ_TCAR);
        }
    } else if (s->cap_count == 0) {
        s->tcar1 = v;
        s->cap_count = 1;
    } else if (s->cap_count == 1) {
        s->tcar2 = v;
        s->cap_count = 2;
        dmtimer_event(s, IRQ_TCAR);
    }
    dmtimer_schedule(s, false);
}

static void dmtimer_wp_done(void *opaque)
{
    TIK3DmTimerV2State *s = opaque;

    s->twps = 0;
}

/*
 * A write to a functional register in posted mode: W_PEND for a while.
 *
 * HW-VERIFY(dmtimer): W_PEND stays set for 3 functional clock cycles and the write takes effect at once; TI: 12.9.3.3.10 CAUTION gives 2.5 to 3.5 functional clock cycles for a TCLR ST write, the other registers' time silent; check: 32 kHz clock, POSTED 1, write TLDR and poll TWPS, timing the bit with a fast timer.
 */
static void dmtimer_posted(TIK3DmTimerV2State *s, uint32_t bit)
{
    uint32_t hz = dmtimer_fclk_hz(s);

    if (!(s->tsicr & TSICR_POSTED)) {
        return;
    }
    s->twps |= bit;
    timer_mod(s->wp_timer, dmtimer_now() +
              ((uint64_t)WP_CYCLES * NS + hz - 1) / hz);
}

/*
 * TRM 12.9.3.3.12.1.1 Note: a TPIR or TNIR write while a posted TCVR
 * write is pending makes the timer evaluate TCVR again, and both the
 * value being written and the recalculated one are discarded.
 *
 * HW-VERIFY(dmtimer): the TPIR/TNIR write itself lands and the pending TCVR write is lost (TCVR keeps its value from before that write); TI: 12.9.3.3.12.1.1 Note: TIMER_TCVR is evaluated again and both the pending value and the recalculated one are thrown away; which register keeps what not said; check: 32 kHz functional clock, TSICR POSTED 1, TCVR 0, then TCVR 0x55 and TPIR 0x66 back to back, wait 1 ms, read TCVR and TPIR (model: 0 and 0x66).
 */
static void dmtimer_tcvr_discard(TIK3DmTimerV2State *s, const char *reg)
{
    if (!(s->twps & WP_TCVR)) {
        return;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "%s: %s written while a posted TCVR "
                  "write is pending: the TCVR write is discarded\n",
                  s->name, reg);
    s->tcvr = s->tcvr_old;
}

static void dmtimer_reset_functional(TIK3DmTimerV2State *s)
{
    s->tclr = 0;
    s->tcrr = 0;
    s->tldr = 0;
    s->tmar = 0;
    s->tcar1 = 0;
    s->tcar2 = 0;
    s->tpir = 0;
    s->tnir = 0;
    s->tcvr = 0;
    s->tcvr_old = 0;
    s->tocr = 0;
    s->towr = 0;
    s->twps = 0;
    s->cap_count = 0;
    s->presc_cnt = 0;
    s->pwm_ovf_seen = false;
    s->pwm_stop_pending = false;
    s->stop_pending = false;
    timer_del(s->timer);
    timer_del(s->wp_timer);
    timer_del(s->stop_timer);
    dmtimer_pulse_cancel(s);
    dmtimer_set_pwm(s, false);
    qemu_set_irq(s->gpocfg, 0);
}

/*
 * HW-VERIFY(dmtimer): TSICR POSTED resets to 0; TI: sheet 241 TSICR POSTED reset 0h, with the reset left to the SoC integration and software told to read the field, against 12.9.3.3.12.1.1 giving 1 as the default: TI's two documents disagree; check: read TSICR of TIMER0 and MCU_TIMER0 after a power-on reset.
 * HW-VERIFY(dmtimer): IRQWAKEEN is stored with no function, bits as the sheet names them (MAT 2, OVF 1, TCAR 0, the reverse of IRQSTATUS); TI: sheet 241 IRQWAKEEN; 12.9.3.1.2: no smart-idle with wake-up mode; TI's Linux writes the IRQSTATUS order (OVF is bit 1 in both); check: nothing to see on a board without the wake-up mode.
 */
static void dmtimer_reset_all(TIK3DmTimerV2State *s)
{
    s->tiocp_cfg = TIOCP_RESET;
    s->irq_eoi = 0;
    s->irq_raw = 0;
    s->irq_enable = 0;
    s->irq_wakeen = 0;
    /* HW-VERIFY(dmtimer): TSICR POSTED (bit 2) resets to 0 on all 30 timers; TI: sheet 241 gives reset 0h with the note that the value "depends on hardware integration"; check: a timer TI's software leaves alone, e.g. TIMER2 (0x02420000, its device on): mw.l 0x02420010 1 (TIOCP_CFG SOFTRESET), then md.l 0x02420054 1: bit 2 = 0 means the model is right */
    s->tsicr = 0;
    s->rd_msb_reg = NO_REG;
    s->wr_lsb_reg = NO_REG;
    dmtimer_reset_functional(s);
    dmtimer_update_irq(s);
}

/*
 * The module reset (TRM SPRUJ52E 5.3.2: a PSC's psc_mod_*_rst output
 * drives MAIN_TIMER_n / MCU_TIMER_n timer_mod_g_rst_n, "DMTIMERn Module
 * Reset"): every register back to its reset value, the counter stopped,
 * the interrupt and PWM lines low. The cascade enable and the capture
 * pin's level are CTRL_MMR's and the pad's, which the module reset does
 * not touch.
 */
/* HW-VERIFY(dmtimer): the module reset gives the same register values as TIOCP_CFG SOFTRESET (sheet 241 resets) and the timer is usable at once after it; TI: 5.3.2 names the reset line only, 12.9.3.3.3 describes the software reset; the model does not hold the timer in reset while its LPSC stays in SwRstDisable; check: set TLDR of TIMER8 (0x02480040), take PSC0 LPSC 11 to SwRstDisable and back to Enable (MDCTL_11 0x00400A2C, PTCMD 0x00400120 = 1), read TLDR */
static void dmtimer_mod_rst(void *opaque, int n, int level)
{
    TIK3DmTimerV2State *s = opaque;

    if (level) {
        trace_ti_k3_dmtimer_v2_mod_rst(s->name);
        dmtimer_sync(s);
        dmtimer_reset_all(s);
    }
}

static uint64_t dmtimer_read_reg(TIK3DmTimerV2State *s, hwaddr addr)
{
    switch (addr) {
    case A_TIDR:
        return TIDR_VALUE;
    case A_TIOCP_CFG:
        return s->tiocp_cfg;
    case A_IRQ_EOI:
        return s->irq_eoi;
    case A_IRQSTATUS_RAW:
        return s->irq_raw;
    case A_IRQSTATUS:
        return s->irq_raw & s->irq_enable;
    case A_IRQSTATUS_SET:
    case A_IRQSTATUS_CLR:
        return s->irq_enable;
    case A_IRQWAKEEN:
        return s->irq_wakeen;
    case A_TCLR:
        return s->tclr;
    case A_TCRR:
        return dmtimer_count(s);
    case A_TLDR:
        return s->tldr;
    case A_TTGR:
        return 0xffffffffu;
    case A_TWPS:
        return s->twps;
    case A_TMAR:
        return s->tmar;
    case A_TCAR1:
        return s->tcar1;
    case A_TCAR2:
        return s->tcar2;
    case A_TSICR:
        return s->tsicr & TSICR_READABLE;
    case A_TPIR:
        return s->tpir;
    case A_TNIR:
        return s->tnir;
    case A_TCVR:
        return s->tcvr;
    case A_TOCR:
        return s->tocr;
    case A_TOWR:
        return s->towr;
    default:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "%s: bad read offset 0x%" HWADDR_PRIx "\n",
                      __func__, addr);
        return 0;
    }
}

/*
 * 16-bit access (TRM SPRUJ52E 12.9.3.3.12, 12.9.3.3.12.2). The registers
 * are 32 bits wide; a 16-bit access takes the LSB half (offset + 0) first
 * and the MSB half (offset + 2) second:
 *  - read: TCRR, TCAR1 and TCAR2 change by themselves, so the LSB16 read
 *    captures the whole 32-bit value and the MSB16 read that follows gives
 *    the captured upper half ("atomic LSB16 + MSB16 capture"). One
 *    capture register: LSB/MSB reads of two registers cannot be
 *    interleaved (the Note of 12.9.3.3.12.2);
 *  - write: TCLR, TCRR, TLDR, TTGR, TMAR, TPIR, TNIR, TCVR, TOCR and TOWR
 *    "must be complete (the MSB must be written even if the MSB data is
 *    not used)": the LSB16 write is held and the register is written, with
 *    all its effects, by the MSB16 write. The other registers (the ones of
 *    the "not affected by the posted/nonposted mode" list) have their
 *    writable bits in the lower half: their LSB16 write is the write.
 */
/* HW-VERIFY(dmtimer): 16-bit access, where TI is silent: (1) an MSB16 read of TCRR/TCAR1/TCAR2 with no LSB16 read of the same register before it (or after an LSB16 read of another one) gives the live upper half; (2) an MSB16 write to a "must be complete" register with no LSB16 write to the same register held is dropped, and so is an MSB16 write to any other register (reserved or read-only bits only); (3) a 32-bit access neither uses nor drops a held half; (4) 8-bit access is refused (bus error); TI: 12.9.3.1.1 "32-bit access supported", 12.9.3.3.12 "accessible ... with 32-bit access", 12.9.3.3.12.2 gives only the LSB-first capture and the no-interleave note; check: on TIMER2 (0x02420000, started free-running) mw.w 0x02420040 0x1234; md.l 0x02420040 1 (model: unchanged); mw.w 0x02420042 0x5678; md.l (model 0x56781234); md.w 0x0242003c 1 then md.w 0x0242003e 1 around a carry into bit 16 */
static bool dmtimer_rd_captured(hwaddr reg)
{
    return reg == A_TCRR || reg == A_TCAR1 || reg == A_TCAR2;
}

static bool dmtimer_wr_complete(hwaddr reg)
{
    switch (reg) {
    case A_TCLR:
    case A_TCRR:
    case A_TLDR:
    case A_TTGR:
    case A_TMAR:
    case A_TPIR:
    case A_TNIR:
    case A_TCVR:
    case A_TOCR:
    case A_TOWR:
        return true;
    default:
        return false;
    }
}

static uint64_t dmtimer_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3DmTimerV2State *s = opaque;
    hwaddr reg = addr & ~(hwaddr)3;
    uint32_t val;

    if (size == 2 && (addr & 2) && s->rd_msb_reg == reg) {
        /* the upper half captured by the LSB16 read */
        val = s->rd_msb;
        s->rd_msb_reg = NO_REG;
        trace_ti_k3_dmtimer_v2_read(s->name, addr, val);
        return val;
    }
    dmtimer_sync(s);
    val = dmtimer_read_reg(s, reg);
    dmtimer_schedule(s, false);
    if (size == 2) {
        if (addr & 2) {
            val >>= 16;
        } else {
            if (dmtimer_rd_captured(reg)) {
                s->rd_msb = val >> 16;
                s->rd_msb_reg = reg;
            }
            val &= 0xffff;
        }
    }
    trace_ti_k3_dmtimer_v2_read(s->name, addr, val);
    return val;
}

/*
 * TRM 12.9.3.3.10 CAUTION: internal resynchronisation gives a TCLR ST
 * write 2.5 to 3.5 functional clock cycles of latency. In posted mode the
 * counter starts WP_CYCLES (3) cycles after the write, while TWPS
 * W_PEND_TCLR is set; the counter holds TCRR until then.
 *
 * HW-VERIFY(dmtimer): the start latency is applied in posted mode only and is a fixed 3 functional clocks; TI: 12.9.3.3.10 gives 2.5-3.5 cycles for any ST write, and 12.9.3.3.12.1.2 has a non-posted write stall the interconnect until it is synchronised, so the issuer sees the start at the write's completion; check: POSTED 1, 32 kHz clock, TCRR 0, write ST, read TCRR at once and after 100 us (model: 0, then 2).
 */
static void dmtimer_start_latency(TIK3DmTimerV2State *s)
{
    uint32_t hz = dmtimer_fclk_hz(s);

    if (!(s->tsicr & TSICR_POSTED) || !dmtimer_counting(s)) {
        return;
    }
    s->seg_ns += ((uint64_t)WP_CYCLES * NS + hz - 1) / hz;
}

/*
 * The same latency for a posted TCLR ST 1 -> 0 write: the counter goes on
 * for WP_CYCLES (3) functional clocks, its events included, while TCLR
 * reads back ST 0 and TWPS W_PEND_TCLR is set, then stops.
 *
 * HW-VERIFY(dmtimer): a posted stop takes effect a fixed 3 functional clocks after the write (non-posted: at the write), TCLR reads the written ST 0 at once, and the PWM line takes its stopped level at the write; TI: 12.9.3.3.10 CAUTION gives 2.5-3.5 functional clocks of latency for a TCLR ST write, the read-back and PWM timing in that window silent; check: POSTED 1, 32 kHz clock, timer running, write ST 0, read TCRR at once and after 200 us (model: 3 more counts).
 */
static void dmtimer_stop_done(void *opaque)
{
    TIK3DmTimerV2State *s = opaque;

    if (!s->stop_pending) {
        return;
    }
    dmtimer_sync(s);
    dmtimer_freeze(s);
    s->stop_pending = false;
    s->presc_cnt = 0;
    dmtimer_schedule(s, false);
}

static void dmtimer_write_tclr(TIK3DmTimerV2State *s, uint32_t val)
{
    uint32_t old = s->tclr;
    bool was_counting = dmtimer_counting(s);
    unsigned old_trg = (old & TCLR_TRG_MASK) >> TCLR_TRG_SHIFT;
    unsigned trg = (val & TCLR_TRG_MASK) >> TCLR_TRG_SHIFT;

    dmtimer_freeze(s);
    s->tclr = val;
    if (s->stop_pending && (val & TCLR_ST)) {
        /* a start over a pending stop: the stop is dropped */
        s->stop_pending = false;
        timer_del(s->stop_timer);
    }
    if ((old & TCLR_ST) && !(val & TCLR_ST) && was_counting &&
        (s->tsicr & TSICR_POSTED)) {
        uint32_t hz = dmtimer_fclk_hz(s);

        s->stop_pending = true;
        timer_mod(s->stop_timer, dmtimer_now() +
                  ((uint64_t)WP_CYCLES * NS + hz - 1) / hz);
    }
    if (!(old & TCLR_ST) && (val & TCLR_ST)) {
        /* start: counting from TCRR, prescaler reset */
        s->pwm_ovf_seen = false;
        s->pwm_stop_pending = false;
        dmtimer_load(s, s->tcrr);
        dmtimer_start_latency(s);
    } else if (was_counting && dmtimer_counting(s) &&
               ((old ^ val) & TCLR_RATE_BITS)) {
        /*
         * HW-VERIFY(dmtimer): a PRE or PTV change while counting resets the prescaler; TI: 12.9.3.3.8 and Table 12-494 reset it on overflow, TCRR write, TTGR write and stop, a divisor change silent; check: PTV 7, change PTV mid-period, time the next count.
         */
        dmtimer_load(s, s->tcrr);
    } else if (!(val & TCLR_ST)) {
        s->presc_cnt = 0;
    }
    /* The PWM line (12.9.3.3.9). */
    if (!(val & TCLR_ST)) {
        s->pwm_stop_pending = false;
        dmtimer_pulse_cancel(s);
        dmtimer_set_pwm(s, val & TCLR_SCPWM);
    } else if (trg == 0) {
        if (old_trg != 0 && (old & TCLR_ST)) {
            s->pwm_stop_pending = true;
        } else if (!s->pwm_stop_pending) {
            dmtimer_set_pwm(s, val & TCLR_SCPWM);
        }
    } else {
        s->pwm_stop_pending = false;
    }
    qemu_set_irq(s->gpocfg, !!(val & TCLR_GPO_CFG));
    /* TCM from no capture to a capture mode: the edge logic restarts. */
    if (!(old & TCLR_TCM_MASK) && (val & TCLR_TCM_MASK)) {
        s->cap_count = 0;
        s->irq_raw &= ~IRQ_TCAR;
        dmtimer_update_irq(s);
    }
    if (!(old & TCLR_CE)) {
        dmtimer_check_match_now(s);
    }
}

static void dmtimer_write_reg(TIK3DmTimerV2State *s, hwaddr addr,
                              uint32_t val)
{
    trace_ti_k3_dmtimer_v2_write(s->name, addr, val);
    dmtimer_sync(s);

    switch (addr) {
    case A_TIDR:
    case A_TWPS:
    case A_TCAR1:
    case A_TCAR2:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "%s: write to read-only offset 0x%" HWADDR_PRIx "\n",
                      __func__, addr);
        break;
    case A_TIOCP_CFG:
        if (val & TIOCP_SOFTRESET) {
            dmtimer_reset_all(s);
            break;
        }
        if (((val ^ s->tiocp_cfg) & TIOCP_IDLEMODE) &&
            !s->unimp_idle_logged) {
            qemu_log_mask(LOG_UNIMP, "%s: TIOCP_CFG IDLEMODE %u: the "
                          "clock-stop handshake with the PSC is not "
                          "modelled (stored only)\n", s->name,
                          (val & TIOCP_IDLEMODE) >> 2);
            s->unimp_idle_logged = true;
        }
        dmtimer_set_frozen(s, s->suspend, val & TIOCP_MASK);
        break;
    case A_IRQ_EOI:
        s->irq_eoi = val & 1;
        break;
    case A_IRQSTATUS_RAW:
        s->irq_raw |= val & IRQ_MASK;
        dmtimer_update_irq(s);
        break;
    case A_IRQSTATUS:
        if (val & IRQ_TCAR) {
            s->cap_count = 0;           /* a new capture is enabled */
        }
        s->irq_raw &= ~(val & IRQ_MASK);
        dmtimer_update_irq(s);
        break;
    case A_IRQSTATUS_SET:
        s->irq_enable |= val & IRQ_MASK;
        dmtimer_update_irq(s);
        break;
    case A_IRQSTATUS_CLR:
        s->irq_enable &= ~(val & IRQ_MASK);
        dmtimer_update_irq(s);
        break;
    case A_IRQWAKEEN:
        s->irq_wakeen = val & IRQ_MASK;
        break;
    case A_TCLR:
        dmtimer_posted(s, WP_TCLR);
        dmtimer_write_tclr(s, val & TCLR_MASK);
        break;
    case A_TCRR:
        dmtimer_posted(s, WP_TCRR);
        dmtimer_load(s, val);
        dmtimer_check_match_now(s);
        break;
    case A_TLDR:
        dmtimer_posted(s, WP_TLDR);
        s->tldr = val;
        break;
    case A_TTGR:
        dmtimer_posted(s, WP_TTGR);
        dmtimer_load(s, s->tldr);
        dmtimer_check_match_now(s);
        break;
    case A_TMAR:
        dmtimer_posted(s, WP_TMAR);
        s->tmar = val;
        dmtimer_check_match_now(s);
        break;
    case A_TSICR:
        /*
         * HW-VERIFY(dmtimer): SFT reads 0 (self-clearing) and leaves the interrupt status, enables, TIOCP_CFG and the POSTED bit written with it; TI: sheet 241 TSICR SFT (R/W), "This bit reset all the functional part of teh module", which registers and the read-back silent; check: set enables and TLDR, write SFT, read all back.
         */
        if (val & TSICR_SFT) {
            dmtimer_reset_functional(s);
        }
        s->tsicr = val & TSICR_STORE;
        break;
    case A_TPIR:
        dmtimer_tcvr_discard(s, "TPIR");
        dmtimer_posted(s, WP_TPIR);
        s->tpir = val;
        break;
    case A_TNIR:
        dmtimer_tcvr_discard(s, "TNIR");
        dmtimer_posted(s, WP_TNIR);
        s->tnir = val;
        break;
    case A_TCVR:
        if (!(s->twps & WP_TCVR)) {
            s->tcvr_old = s->tcvr;
        }
        dmtimer_posted(s, WP_TCVR);
        s->tcvr = val;
        break;
    case A_TOCR:
        dmtimer_posted(s, WP_TOCR);
        s->tocr = val & TOCR_MASK;
        break;
    case A_TOWR:
        dmtimer_posted(s, WP_TOWR);
        s->towr = val & TOCR_MASK;
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "%s: bad write offset 0x%" HWADDR_PRIx
                      " value 0x%" PRIx32 "\n", __func__, addr, val);
        break;
    }
    dmtimer_schedule(s, false);
}

/* 32-bit, or 16-bit LSB half then MSB half (see dmtimer_read()). */
static void dmtimer_write(void *opaque, hwaddr addr, uint64_t val64,
                          unsigned size)
{
    TIK3DmTimerV2State *s = opaque;
    hwaddr reg = addr & ~(hwaddr)3;
    uint32_t val = val64;

    if (size == 4) {
        dmtimer_write_reg(s, reg, val);
    } else if (!dmtimer_wr_complete(reg)) {
        if (!(addr & 2)) {
            dmtimer_write_reg(s, reg, val & 0xffff);
        }
    } else if (!(addr & 2)) {
        s->wr_lsb = val;
        s->wr_lsb_reg = reg;
    } else if (s->wr_lsb_reg == reg) {
        s->wr_lsb_reg = NO_REG;
        dmtimer_write_reg(s, reg, (val & 0xffff) << 16 | s->wr_lsb);
    } else {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "%s: MSB16 write to offset 0x%" HWADDR_PRIx
                      " with no LSB16 write before it: dropped\n",
                      __func__, addr);
    }
}

static const MemoryRegionOps dmtimer_ops = {
    .read = dmtimer_read,
    .write = dmtimer_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 2,
    .valid.max_access_size = 4,
};

static void dmtimer_reset_hold(Object *obj, ResetType type)
{
    TIK3DmTimerV2State *s = TI_K3_DMTIMER_V2(obj);

    /* CTRL_MMR TIMERn_CTRL CASCADE_EN resets to 0 with the timer. */
    s->cascade_en = false;
    dmtimer_reset_all(s);
}

/* A new rate: the counter goes on from its count at the new tick. */
static void dmtimer_clk_update(void *opaque, ClockEvent event)
{
    TIK3DmTimerV2State *s = opaque;

    trace_ti_k3_dmtimer_v2_clk(s->name, clock_get_hz(s->clk));
    if (dmtimer_counting(s)) {
        dmtimer_sync(s);
        dmtimer_freeze(s);
        if (dmtimer_counting(s)) {
            dmtimer_seg_start(s, dmtimer_now(), s->tcrr, false);
        }
        dmtimer_schedule(s, false);
    }
}

static void dmtimer_init(Object *obj)
{
    TIK3DmTimerV2State *s = TI_K3_DMTIMER_V2(obj);
    DeviceState *dev = DEVICE(obj);

    s->clk = qdev_init_clock_in(dev, "clk", dmtimer_clk_update, s,
                                ClockUpdate);

    memory_region_init_io(&s->iomem, obj, &dmtimer_ops, s,
                          TYPE_TI_K3_DMTIMER_V2, TI_K3_DMTIMER_V2_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
    qdev_init_gpio_out_named(dev, &s->pwm, TI_K3_DMTIMER_V2_PWM, 1);
    qdev_init_gpio_out_named(dev, &s->gpocfg, TI_K3_DMTIMER_V2_GPOCFG, 1);
    qdev_init_gpio_in_named(dev, dmtimer_capture_in,
                            TI_K3_DMTIMER_V2_CAPTURE, 1);
    qdev_init_gpio_in_named(dev, dmtimer_cascade_clk,
                            TI_K3_DMTIMER_V2_CASCADE_CLK, 1);
    qdev_init_gpio_in_named(dev, dmtimer_cascade_en,
                            TI_K3_DMTIMER_V2_CASCADE_EN, 1);
    qdev_init_gpio_in_named(dev, dmtimer_mod_rst,
                            TI_K3_DMTIMER_V2_MOD_RST, 1);
    qdev_init_gpio_in_named(dev, dmtimer_suspend_in,
                            TI_K3_DMTIMER_V2_SUSPEND, 1);
}

static void dmtimer_realize(DeviceState *dev, Error **errp)
{
    TIK3DmTimerV2State *s = TI_K3_DMTIMER_V2(dev);

    if (!clock_has_source(s->clk) && s->freq_hz == 0) {
        error_setg(errp, "%s: clock-frequency must be non-zero",
                   TYPE_TI_K3_DMTIMER_V2);
        return;
    }
    s->name = object_get_canonical_path_component(OBJECT(dev));
    if (!s->name) {
        s->name = TYPE_TI_K3_DMTIMER_V2;
    }
    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, dmtimer_cb, s);
    s->wp_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, dmtimer_wp_done, s);
    s->stop_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, dmtimer_stop_done, s);
    s->pulse_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, dmtimer_pulse_done, s);
}

static void dmtimer_unrealize(DeviceState *dev)
{
    TIK3DmTimerV2State *s = TI_K3_DMTIMER_V2(dev);

    timer_free(s->timer);
    timer_free(s->wp_timer);
    timer_free(s->stop_timer);
    timer_free(s->pulse_timer);
}

static bool dmtimer_suspend_needed(void *opaque)
{
    TIK3DmTimerV2State *s = opaque;

    return s->suspend;
}

static const VMStateDescription vmstate_dmtimer_suspend = {
    .name = TYPE_TI_K3_DMTIMER_V2 "/suspend",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = dmtimer_suspend_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(suspend, TIK3DmTimerV2State),
        VMSTATE_END_OF_LIST()
    }
};

static bool dmtimer_stop_pending_needed(void *opaque)
{
    TIK3DmTimerV2State *s = opaque;

    return s->stop_pending;
}

static const VMStateDescription vmstate_dmtimer_stop_pending = {
    .name = TYPE_TI_K3_DMTIMER_V2 "/stop_pending",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = dmtimer_stop_pending_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(stop_pending, TIK3DmTimerV2State),
        VMSTATE_TIMER_PTR(stop_timer, TIK3DmTimerV2State),
        VMSTATE_END_OF_LIST()
    }
};

static const VMStateDescription vmstate_dmtimer = {
    .name = TYPE_TI_K3_DMTIMER_V2,
    .version_id = 5,
    .minimum_version_id = 5,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER_PTR(timer, TIK3DmTimerV2State),
        VMSTATE_TIMER_PTR(wp_timer, TIK3DmTimerV2State),
        VMSTATE_TIMER_PTR(pulse_timer, TIK3DmTimerV2State),
        VMSTATE_UINT32(tiocp_cfg, TIK3DmTimerV2State),
        VMSTATE_UINT32(irq_eoi, TIK3DmTimerV2State),
        VMSTATE_UINT32(irq_raw, TIK3DmTimerV2State),
        VMSTATE_UINT32(irq_enable, TIK3DmTimerV2State),
        VMSTATE_UINT32(irq_wakeen, TIK3DmTimerV2State),
        VMSTATE_UINT32(tclr, TIK3DmTimerV2State),
        VMSTATE_UINT32(tcrr, TIK3DmTimerV2State),
        VMSTATE_UINT32(tldr, TIK3DmTimerV2State),
        VMSTATE_UINT32(tmar, TIK3DmTimerV2State),
        VMSTATE_UINT32(tcar1, TIK3DmTimerV2State),
        VMSTATE_UINT32(tcar2, TIK3DmTimerV2State),
        VMSTATE_UINT32(tsicr, TIK3DmTimerV2State),
        VMSTATE_UINT32(twps, TIK3DmTimerV2State),
        VMSTATE_UINT32(tpir, TIK3DmTimerV2State),
        VMSTATE_UINT32(tnir, TIK3DmTimerV2State),
        VMSTATE_UINT32(tcvr, TIK3DmTimerV2State),
        VMSTATE_UINT32(tcvr_old, TIK3DmTimerV2State),
        VMSTATE_UINT32(tocr, TIK3DmTimerV2State),
        VMSTATE_UINT32(towr, TIK3DmTimerV2State),
        VMSTATE_INT64(seg_ns, TIK3DmTimerV2State),
        VMSTATE_UINT32(seg_cnt, TIK3DmTimerV2State),
        VMSTATE_UINT32(seg_hz, TIK3DmTimerV2State),
        VMSTATE_UINT64(next_k, TIK3DmTimerV2State),
        VMSTATE_INT64(last_cb_ns, TIK3DmTimerV2State),
        VMSTATE_BOOL(pwm_level, TIK3DmTimerV2State),
        VMSTATE_BOOL(pwm_ovf_seen, TIK3DmTimerV2State),
        VMSTATE_BOOL(pwm_stop_pending, TIK3DmTimerV2State),
        VMSTATE_BOOL(pulse_pending, TIK3DmTimerV2State),
        VMSTATE_BOOL(pulse_idle, TIK3DmTimerV2State),
        VMSTATE_BOOL(cap_level, TIK3DmTimerV2State),
        VMSTATE_UINT8(cap_count, TIK3DmTimerV2State),
        VMSTATE_BOOL(cascade_en, TIK3DmTimerV2State),
        VMSTATE_BOOL(cascade_clk, TIK3DmTimerV2State),
        VMSTATE_UINT32(presc_cnt, TIK3DmTimerV2State),
        VMSTATE_UINT16(rd_msb, TIK3DmTimerV2State),
        VMSTATE_UINT16(rd_msb_reg, TIK3DmTimerV2State),
        VMSTATE_UINT16(wr_lsb, TIK3DmTimerV2State),
        VMSTATE_UINT16(wr_lsb_reg, TIK3DmTimerV2State),
        VMSTATE_CLOCK(clk, TIK3DmTimerV2State),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_dmtimer_suspend,
        &vmstate_dmtimer_stop_pending,
        NULL
    }
};

static const Property dmtimer_properties[] = {
    /* The functional clock (TIMER_TCLK_CLK) in Hz, if "clk" is unconnected. */
    /* HW-VERIFY(dmtimer): a change of a timer's functional clock (TIMERn_CLKSEL, TISCI SET_CLOCK_PARENT or SET_FREQ) while it counts keeps TCRR and only changes the tick rate; TI: silent (sheet 76 CLK_SEL and the 5.4 tables give the sources; TRM 12.9.3 says nothing on switching the clock of a running timer); check: TIMER2 free-running (mw.l 0x02420038 3): read TCRR (0x0242003C), unlock CTRL_MMR0 partition 2 (mw.l 0x00109008 68ef3490; mw.l 0x0010900c d172bc5a), mw.l 0x00108108 3, read TCRR again twice: a count that goes on from the old value at the new rate, without a jump or a stop, means the model is right */
    DEFINE_PROP_UINT32("clock-frequency", TIK3DmTimerV2State, freq_hz,
                       19200000),
};

static void dmtimer_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "TI K3 DM timer (v2 layout)";
    dc->realize = dmtimer_realize;
    dc->unrealize = dmtimer_unrealize;
    dc->vmsd = &vmstate_dmtimer;
    rc->phases.hold = dmtimer_reset_hold;
    device_class_set_props(dc, dmtimer_properties);
}

static const TypeInfo dmtimer_types[] = {
    {
        .name = TYPE_TI_K3_DMTIMER_V2,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3DmTimerV2State),
        .instance_init = dmtimer_init,
        .class_init = dmtimer_class_init,
    },
};

DEFINE_TYPES(dmtimer_types)
