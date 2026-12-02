/*
 * TI K3 (J784S4) EPWM: enhanced pulse-width modulator
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance: TRM SPRUJ52E 12.4.2 (EPWM: time base 12.4.2.3.2, counter
 * compare 12.4.2.3.3, action qualifier 12.4.2.3.4, dead band 12.4.2.3.5,
 * PWM chopper 12.4.2.3.6, trip zones 12.4.2.3.7, event trigger
 * 12.4.2.3.8, HRPWM 12.4.2.3.9); register workbook
 * J784S4_Registers_Public_20250808 sheet 113_EPWM0 (offsets, resets,
 * fields); what TI's software writes: MCAL Pwm (epwm_hw V0_1, HRCTL at
 * 40h), MCAL Icu example (CTRL_MMR EPWMn_CTRL TB_CLKEN, EALLOW), Linux
 * 11.02.18 pwm-tiehrpwm.c (16-bit accesses).
 * Model note: docs/j784s4/blocks/epwm-ecap-eqep/model.md.
 *
 * The time base runs in simulated time (QEMU_CLOCK_VIRTUAL) at
 * TBCLK = FICLK / (HSPCLKDIV x CLKDIV), FICLK the "ficlk-hz" property
 * (125 MHz). The counter is computed from the time; a QEMU timer is armed
 * only for the next counter value at which something the guest can see
 * happens (an action-qualifier action, an event-trigger count, a shadow
 * load, a sync out, the end of a cycle-by-cycle trip). The pins EPWMxA/B
 * are the GPIO outputs "out" 0/1 (action qualifier -> dead band -> trip
 * zone). A pin's high impedance (TZCTL TZA/TZB 0 on a trip) is its output
 * enable "out-en" 0/1 going low (1 = driven); the pin level then reads
 * low. Not modelled: the PWM chopper on the pins (PCCTL stored), the
 * HRPWM edge placement (TBPHSHR, CMPAHR, HRCTL stored; CMPAHR shadowed
 * with CMPA), debug suspend (FREE_SOFT stored).
 * The SOCA/SOCB pulse generators (12.4.2.3.8.3, Figures 12-291/12-292)
 * are modelled from the TRM text although sheet 113 shows those ETSEL,
 * ETPS, ETFLG, ETCLR and ETFRC bits as reserved; the pulses are the GPIO
 * outputs "soc" 0 (SOCA) / 1 (SOCB).
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "qemu/host-utils.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/timer/ti-k3-epwm.h"
#include "migration/vmstate.h"

#define R_TBCTL     0x00
#define R_TBSTS     0x02
#define R_TBPHSHR   0x04
#define R_TBPHS     0x06
#define R_TBCNT     0x08
#define R_TBPRD     0x0a
#define R_CMPCTL    0x0e
#define R_CMPAHR    0x10
#define R_CMPA      0x12
#define R_CMPB      0x14
#define R_AQCTLA    0x16
#define R_AQCTLB    0x18
#define R_AQSFRC    0x1a
#define R_AQCSFRC   0x1c
#define R_DBCTL     0x1e
#define R_DBRED     0x20
#define R_DBFED     0x22
#define R_TZSEL     0x24
#define R_TZCTL     0x28
#define R_TZEINT    0x2a
#define R_TZFLG     0x2c
#define R_TZCLR     0x2e
#define R_TZFRC     0x30
#define R_ETSEL     0x32
#define R_ETPS      0x34
#define R_ETFLG     0x36
#define R_ETCLR     0x38
#define R_ETFRC     0x3a
#define R_PCCTL     0x3c
#define R_HRCTL     0x40
#define R_PID       0x5c

#define EPWM_PID    0x44d10903u     /* sheet 113: EPWM_PID reset */

/* TBCTL */
#define TBCTL_CTRMODE(v)    ((v) & 3)
#define TBCTL_PHSEN         BIT(2)
#define TBCTL_PRDLD         BIT(3)
#define TBCTL_SYNCOSEL(v)   (((v) >> 4) & 3)
#define TBCTL_SWFSYNC       BIT(6)
#define TBCTL_HSPCLKDIV(v)  (((v) >> 7) & 7)
#define TBCTL_CLKDIV(v)     (((v) >> 10) & 7)
#define TBCTL_PHSDIR        BIT(13)
#define MODE_UP     0
#define MODE_DOWN   1
#define MODE_UPDOWN 2
#define MODE_STOP   3
/* TBSTS */
#define TBSTS_CTRDIR        BIT(0)
#define TBSTS_SYNCI         BIT(1)
#define TBSTS_CTRMAX        BIT(2)
/* CMPCTL */
#define CMPCTL_LOADA(v)     ((v) & 3)
#define CMPCTL_LOADB(v)     (((v) >> 2) & 3)
#define CMPCTL_SHDWAMODE    BIT(4)
#define CMPCTL_SHDWBMODE    BIT(6)
#define CMPCTL_SHDWAFULL    BIT(8)
#define CMPCTL_SHDWBFULL    BIT(9)
/* AQSFRC */
#define AQSFRC_ACTSFA(v)    ((v) & 3)
#define AQSFRC_OTSFA        BIT(2)
#define AQSFRC_ACTSFB(v)    (((v) >> 3) & 3)
#define AQSFRC_OTSFB        BIT(5)
#define AQSFRC_RLDCSF(v)    (((v) >> 6) & 3)
/* TZ */
#define TZ_INT              BIT(0)
#define TZ_CBC              BIT(1)
#define TZ_OST              BIT(2)
/* ETSEL / ETPS */
#define ETSEL_MASK          0xff0f      /* 7:4 reserved */
#define ETPS_PRD_MASK       0x3303      /* INTPRD, SOCAPRD, SOCBPRD */
#define ETPS_CNT_MASK       0xcc0c      /* the counts, read only */

/* events at one counter value (bit positions = AQCTL field index) */
#define EV_ZRO  BIT(0)
#define EV_PRD  BIT(1)
#define EV_CAU  BIT(2)
#define EV_CAD  BIT(3)
#define EV_CBU  BIT(4)
#define EV_CBD  BIT(5)

static void epwm_schedule(TIK3EpwmState *s);
static void epwm_update_pins(TIK3EpwmState *s, int64_t t);

static int64_t epwm_now(void)
{
    return qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
}

/* TBCLK divisor: HSPCLKDIV 0 -> 1, k -> 2k; CLKDIV k -> 2^k (TBCTL field) */
static uint32_t epwm_div(uint16_t tbctl)
{
    uint32_t hsp = TBCTL_HSPCLKDIV(tbctl);

    return (hsp ? 2 * hsp : 1) << TBCTL_CLKDIV(tbctl);
}

/*
 * The time of tick @k after the epoch (rounded up). muldiv64() takes a
 * 32-bit divisor and multiplier: TBCLK ticks are FICLK cycles / div.
 */
static int64_t epwm_tick_time(TIK3EpwmState *s, uint64_t k)
{
    uint64_t cyc = k * s->div;
    uint64_t t = muldiv64(cyc, NANOSECONDS_PER_SECOND, s->ficlk_hz);

    if (muldiv64(t, s->ficlk_hz, NANOSECONDS_PER_SECOND) != cyc) {
        t++;
    }
    return s->epoch_ns + t;
}

static uint64_t epwm_ticks_at(TIK3EpwmState *s, int64_t now)
{
    if (now <= s->epoch_ns) {
        return 0;
    }
    return muldiv64(now - s->epoch_ns, s->ficlk_hz,
                    NANOSECONDS_PER_SECOND) / s->div;
}

static void epwm_irq_pulse(qemu_irq irq)
{
    qemu_irq_raise(irq);
    qemu_irq_lower(irq);
}

/* ---- event trigger (12.4.2.3.8) ---- */

/*
 * Three event-trigger channels: 0 the interrupt (ETINT), 1 SOCA, 2 SOCB.
 * ETSEL SOCASEL 10:8, SOCAEN 11, SOCBSEL 14:12; ETPS SOCAPRD 9:8, SOCACNT
 * 11:10; ETFLG/ETCLR/ETFRC SOCA bit 2 (12.4.2.3.8.3 text and figures).
 * HW-VERIFY(epwm): ETSEL SOCBEN is bit 15, ETPS SOCBPRD 13:12 and SOCBCNT 15:14, ETFLG/ETCLR/ETFRC SOCB bit 3 (the SOCA layout shifted, as on TI's other ePWMs); TI: 12.4.2.3.8.3 gives the SOCA bit positions and SOCBSEL 14:12 only, sheet 113 lists all these bits as reserved; check: EPWM0 (0x03000000) write ETSEL (0x32) 0xffff and ETPS (0x34) 0xffff: reading 0xff0f and 0x3303 means the bits exist; then ETFRC (0x3a) = 8 with SOCBPRD 1: ETFLG (0x36) bit 3 set
 */
static const struct {
    uint8_t sel, en, prd, cnt, flg;
} et_ch[3] = {
    { 0, 3, 0, 2, 0 },                  /* INTSEL, INTEN, INTPRD, INTCNT */
    { 8, 11, 8, 10, 2 },                /* SOCA */
    { 12, 15, 12, 14, 3 },              /* SOCB */
};

static unsigned epwm_et_prd(TIK3EpwmState *s, int ch)
{
    return extract32(s->etps, et_ch[ch].prd, 2);
}

static unsigned epwm_et_cnt(TIK3EpwmState *s, int ch)
{
    return extract32(s->etps, et_ch[ch].cnt, 2);
}

static void epwm_et_set_cnt(TIK3EpwmState *s, int ch, unsigned cnt)
{
    s->etps = deposit32(s->etps, et_ch[ch].cnt, 2, cnt);
}

/*
 * The count has reached the period: the interrupt (channel 0) if enabled
 * and the flag clear (the count clears), else the count holds there (one
 * pending). A SOC channel pulses whenever it is enabled, its flag only
 * latching the pulse (12.4.2.3.8.3: "it does not stop further pulse
 * generation"); disabled, its count holds at the period as the
 * interrupt's does.
 * HW-VERIFY(epwm): ETFLG.INT is set only when an ETINT pulse is sent (INTEN = 1), with INTEN = 0 INTCNT holds at INTPRD and the flag stays 0; TI: ETPS INTCNT text says the counter stops at INTPRD when interrupts are disabled, ETFRC text says "the INT flag bit will be set regardless"; check: EPWM0 (0x03000000) INTSEL = 1, INTEN = 0, INTPRD = 1 with the counter running, read ETFLG (0x36) and ETPS (0x34)
 * HW-VERIFY(epwm): setting SOCAEN/SOCBEN while the SOC count holds at its period sends the pulse at once (as INTEN does for a pending interrupt); TI: 12.4.2.3.8.3 says SOCAEN = 0 stops the pulses while events are counted up to the period, not what enabling then does; check: EPWM0 SOCASEL = 1, SOCAEN = 0, SOCAPRD = 1, counter running for one zero, then ETSEL SOCAEN = 1 with the counter stopped (TBCTL CTRMODE 3): ETFLG bit 2 set and ETPS SOCACNT 0 means at once
 */
static void epwm_et_check(TIK3EpwmState *s, int ch)
{
    unsigned prd = epwm_et_prd(s, ch);

    if (!prd || epwm_et_cnt(s, ch) != prd ||
        !(s->etsel & BIT(et_ch[ch].en)) ||
        (ch == 0 && (s->etflg & 1))) {
        return;
    }
    s->etflg |= BIT(et_ch[ch].flg);
    epwm_et_set_cnt(s, ch, 0);
    epwm_irq_pulse(ch ? s->soc[ch - 1] : s->etint);
}

static void epwm_et_event(TIK3EpwmState *s, int ch)
{
    unsigned prd = epwm_et_prd(s, ch), cnt = epwm_et_cnt(s, ch);

    if (!prd) {
        return;                         /* period 0: counter disabled */
    }
    if (cnt < prd) {
        epwm_et_set_cnt(s, ch, cnt + 1);
    }
    epwm_et_check(s, ch);
}

static bool epwm_et_wants(TIK3EpwmState *s, int ch, unsigned ev)
{
    static const uint8_t sel_ev[8] = {
        0, EV_ZRO, EV_PRD, 0, EV_CAU, EV_CAD, EV_CBU, EV_CBD,
    };

    return sel_ev[extract32(s->etsel, et_ch[ch].sel, 3)] & ev;
}

/* a counter event can still change a channel's count */
static bool epwm_et_busy(TIK3EpwmState *s, int ch)
{
    unsigned prd = epwm_et_prd(s, ch);

    return prd && extract32(s->etsel, et_ch[ch].sel, 3) &&
           epwm_et_cnt(s, ch) < prd;
}

/* ---- trip zones (12.4.2.3.7) ---- */

static void epwm_tz_irq(TIK3EpwmState *s)
{
    uint16_t pend = s->tzflg & s->tzeint & (TZ_CBC | TZ_OST);

    if (pend && !(s->tzflg & TZ_INT)) {
        s->tzflg |= TZ_INT;
        epwm_irq_pulse(s->tripzint);
    }
}

static void epwm_trip(TIK3EpwmState *s, bool ost)
{
    if (ost) {
        s->ost = true;
        s->tzflg |= TZ_OST;
    } else {
        s->cbc = true;
        s->tzflg |= TZ_CBC;
    }
    epwm_tz_irq(s);
}

/* the selected trip inputs that are low (asserted) */
static void epwm_tz_eval(TIK3EpwmState *s)
{
    uint8_t low = ~s->tz_in & 0x3f;

    if (low & (s->tzsel >> 8)) {
        epwm_trip(s, true);
    }
    if (low & s->tzsel) {
        epwm_trip(s, false);
    }
}

/* ---- action qualifier (12.4.2.3.4) ---- */

static void epwm_aq_apply(TIK3EpwmState *s, int o, unsigned act)
{
    switch (act) {
    case 1:
        s->aq[o] = false;
        break;
    case 2:
        s->aq[o] = true;
        break;
    case 3:
        s->aq[o] = !s->aq[o];
        break;
    }
}

/* continuous software force: AQCSFRC CSFx 1 low, 2 high */
static void epwm_aq_csf(TIK3EpwmState *s)
{
    for (int o = 0; o < 2; o++) {
        unsigned csf = (s->aqcsfrc >> (2 * o)) & 3;

        if (csf == 1 || csf == 2) {
            s->aq[o] = csf == 2;
        }
    }
}

/*
 * Simultaneous events: TRM 12.4.2.3.4.3 Table 12-330 priorities, highest
 * first; the highest event with an action other than "do nothing" acts.
 * HW-VERIFY(epwm): among simultaneous events only the highest-priority one whose AQCTL action is not "do nothing" acts (a "do nothing" event of higher priority does not mask a lower one); TI: 12.4.2.3.4.3 Table 12-330 gives the priorities, silent on "do nothing" events; check: EPWM0 up mode TBPRD = CMPA = 100, AQCTLA PRD = 0, CAU = 2 (set), watch EPWM0_A go high at the period
 */
static void epwm_aq_events(TIK3EpwmState *s, unsigned ev, bool incr)
{
    static const uint8_t up[] = { EV_PRD, EV_CBU, EV_CAU, EV_ZRO };
    static const uint8_t down[] = { EV_ZRO, EV_CBD, EV_CAD, EV_PRD };
    static const uint8_t ud_inc[] = { EV_CBU, EV_CAU, EV_ZRO, EV_CBD, EV_CAD };
    static const uint8_t ud_dec[] = { EV_CBD, EV_CAD, EV_PRD, EV_CBU, EV_CAU };
    const uint8_t *list;
    int n;

    switch (TBCTL_CTRMODE(s->tbctl)) {
    case MODE_UP:
        list = up;
        n = ARRAY_SIZE(up);
        break;
    case MODE_DOWN:
        list = down;
        n = ARRAY_SIZE(down);
        break;
    default:
        list = incr ? ud_inc : ud_dec;
        n = 5;
        break;
    }
    for (int o = 0; o < 2; o++) {
        for (int i = 0; i < n; i++) {
            unsigned act;

            if (!(ev & list[i])) {
                continue;
            }
            act = (s->aqctl[o] >> (2 * ctz32(list[i]))) & 3;
            if (act) {
                epwm_aq_apply(s, o, act);
                break;
            }
        }
    }
    epwm_aq_csf(s);
}

/* ---- time base (12.4.2.3.2) ---- */

static unsigned epwm_cycle(TIK3EpwmState *s)
{
    switch (TBCTL_CTRMODE(s->tbctl)) {
    case MODE_UPDOWN:
        return 2 * s->tbprd;
    default:
        return s->tbprd + 1;
    }
}

/* does any counter event between now and the next access matter? */
static bool epwm_busy(TIK3EpwmState *s)
{
    return s->aqctl[0] || s->aqctl[1] || s->prd_pending || s->csf_pending ||
           s->phs_pending ||
           (((s->cmpctl & CMPCTL_SHDWAFULL) || s->cmpahr_pending) &&
            CMPCTL_LOADA(s->cmpctl) != 3) ||
           ((s->cmpctl & CMPCTL_SHDWBFULL) && CMPCTL_LOADB(s->cmpctl) != 3) ||
           epwm_et_busy(s, 0) || epwm_et_busy(s, 1) || epwm_et_busy(s, 2) ||
           TBCTL_SYNCOSEL(s->tbctl) == 1 || TBCTL_SYNCOSEL(s->tbctl) == 2 ||
           s->cbc;
}

/* moving up in up-down mode (a count above TBPRD turns down) */
static bool epwm_moving_up(TIK3EpwmState *s)
{
    switch (TBCTL_CTRMODE(s->tbctl)) {
    case MODE_UP:
        return true;
    case MODE_DOWN:
        return false;
    default:
        /* turns at TBPRD and at 0 (a count above TBPRD counts down) */
        return s->cnt == 0 || (s->up && s->cnt < s->tbprd);
    }
}

static uint32_t epwm_dist1(TIK3EpwmState *s);

/* ticks to the next counter value where an event can happen (>= 1) */
static uint32_t epwm_dist(TIK3EpwmState *s)
{
    return s->phs_pending ? 1 : MAX(epwm_dist1(s), 1);
}

static uint32_t epwm_dist1(TIK3EpwmState *s)
{
    uint32_t c = s->cnt, prd = s->tbprd, best;
    uint32_t v[3] = { s->cmpa, s->cmpb, prd };

    switch (TBCTL_CTRMODE(s->tbctl)) {
    case MODE_UP:
        if (c == prd || c == 0xffff) {
            return 1;                   /* to 0 */
        }
        best = c < prd ? prd : 0xffff;
        for (int i = 0; i < 2; i++) {
            if (v[i] > c && v[i] < best) {
                best = v[i];
            }
        }
        return best - c;
    case MODE_DOWN:
        if (c == 0) {
            return 1;                   /* to TBPRD */
        }
        best = 0;
        for (int i = 0; i < 3; i++) {
            if (v[i] < c && v[i] > best) {
                best = v[i];
            }
        }
        return c - best;
    default:
        if (epwm_moving_up(s)) {
            best = prd;
            for (int i = 0; i < 2; i++) {
                if (v[i] > c && v[i] < best) {
                    best = v[i];
                }
            }
            return best - c;
        }
        best = 0;
        for (int i = 0; i < 3; i++) {
            if (v[i] < c && v[i] > best) {
                best = v[i];
            }
        }
        return c - best;
    }
}

/* the shadow loads at a zero (@zro) or period (@prd) event */
static void epwm_shadow_loads(TIK3EpwmState *s, bool zro, bool prd)
{
    static const bool at[4][2] = {
        { true, false }, { false, true }, { true, true }, { false, false },
    };

    if (zro && s->prd_pending) {
        s->tbprd = s->tbprd_sh;
        s->prd_pending = false;
    }
    if ((zro && at[CMPCTL_LOADA(s->cmpctl)][0]) ||
        (prd && at[CMPCTL_LOADA(s->cmpctl)][1])) {
        if (s->cmpctl & CMPCTL_SHDWAFULL) {
            s->cmpa = s->cmpa_sh;
            s->cmpctl &= ~CMPCTL_SHDWAFULL;
        }
        if (s->cmpahr_pending) {
            s->cmpahr = s->cmpahr_sh;
            s->cmpahr_pending = false;
        }
    }
    if ((s->cmpctl & CMPCTL_SHDWBFULL) &&
        ((zro && at[CMPCTL_LOADB(s->cmpctl)][0]) ||
         (prd && at[CMPCTL_LOADB(s->cmpctl)][1]))) {
        s->cmpb = s->cmpb_sh;
        s->cmpctl &= ~CMPCTL_SHDWBFULL;
    }
    /*
     * HW-VERIFY(epwm): AQSFRC.RLDCSF 0 loads the AQCSFRC shadow at counter zero, 1 at period, 2 at either, 3 writes AQCSFRC at once (immediate); TI: sheet 113 RLDCSF field has no value list, 12.4.2.3.4 silent; check: EPWM0 RLDCSF = 0, running up mode, write AQCSFRC CSFA = 1 and watch EPWM0_A go low only at the next counter zero
     */
    if (s->csf_pending &&
        ((zro && at[AQSFRC_RLDCSF(s->aqsfrc)][0]) ||
         (prd && at[AQSFRC_RLDCSF(s->aqsfrc)][1]))) {
        s->aqcsfrc = s->aqcsfrc_sh;
        s->csf_pending = false;
        epwm_aq_csf(s);
    }
}

/*
 * The counter has just arrived at s->cnt, moving up (@arrived_up) or
 * down, at time @t: the events there (12.4.2.3.3.3, Table 12-330 and the
 * compare-greater-than-period rules).
 * HW-VERIFY(epwm): in up-down mode a CMPA or CMPB at or above TBPRD gives its "up" event (CAU/CBU) at the period match; TI: 12.4.2.3.4.3 says the event occurs at the period match, silent on which of the up/down actions applies; check: EPWM0 up-down, TBPRD = 100, CMPA = 200, AQCTLA CAU = 2, CAD = 1, ZRO = 1: EPWM0_A high from the period to zero means CAU
 */
static void epwm_arrive(TIK3EpwmState *s, bool arrived_up, int64_t t)
{
    uint16_t c = s->cnt, prd = s->tbprd;
    unsigned ev = 0;
    bool incr = arrived_up;
    int mode = TBCTL_CTRMODE(s->tbctl);

    if (c == 0) {
        ev |= EV_ZRO;
        incr = true;
    }
    if (c == prd) {
        ev |= EV_PRD;
        incr = false;
    }
    switch (mode) {
    case MODE_UP:
        if (c == s->cmpa && s->cmpa <= prd) {
            ev |= EV_CAU;
        }
        if (c == s->cmpb && s->cmpb <= prd) {
            ev |= EV_CBU;
        }
        break;
    case MODE_DOWN:
        if ((c == s->cmpa && s->cmpa < prd) || (c == prd && s->cmpa >= prd)) {
            ev |= EV_CAD;
        }
        if ((c == s->cmpb && s->cmpb < prd) || (c == prd && s->cmpb >= prd)) {
            ev |= EV_CBD;
        }
        break;
    default:
        if (arrived_up) {
            if ((c == s->cmpa && s->cmpa < prd) ||
                (c == prd && s->cmpa >= prd)) {
                ev |= EV_CAU;
            }
            if ((c == s->cmpb && s->cmpb < prd) ||
                (c == prd && s->cmpb >= prd)) {
                ev |= EV_CBU;
            }
        } else {
            /*
             * A compare of 0 matches as the count comes down into zero:
             * CAD/CBD, as Fig 12-269's text needs.
             * HW-VERIFY(epwm): in up-down mode a CMPA or CMPB of 0 gives its "down" event (CAD/CBD) at TBCNT = 0, not CAU/CBU; TI: 12.4.2.3.4.4 Fig 12-269 text says CAU set / CAD clear with CMPA = 0 is low the whole period, the same figure's case labels (CMPA = 0: 100 %), the 50-0 % note (PRD clear, CAU set, CMPA = 0: 50 %) and Table 12-330 (TBCNT = 0 counts as incrementing) say CAU; check: EPWM0 up-down, TBPRD = 4, CMPA = 0, AQCTLA CAU = 2 (set), CAD = 1 (clear), TB_CLKEN on, scope EPWM0_A: low all the time means the model is right, high all the time means CAU
             */
            if (c == s->cmpa) {
                ev |= EV_CAD;
            }
            if (c == s->cmpb) {
                ev |= EV_CBD;
            }
        }
        break;
    }
    if (c == 0xffff) {
        s->tbsts |= TBSTS_CTRMAX;
    }
    if (ev) {
        epwm_aq_events(s, ev, incr);
    }
    for (int ch = 0; ch < 3; ch++) {
        if (epwm_et_wants(s, ch, ev)) {
            epwm_et_event(s, ch);
        }
    }
    /* SYNCOSEL 1: TBCNT = 0; 2: TBCNT = CMPB */
    if ((TBCTL_SYNCOSEL(s->tbctl) == 1 && c == 0) ||
        (TBCTL_SYNCOSEL(s->tbctl) == 2 && c == s->cmpb)) {
        epwm_irq_pulse(s->synco);
    }
    /* cycle-by-cycle trip ends at zero when no input holds it */
    if ((ev & EV_ZRO) && s->cbc && !(~s->tz_in & 0x3f & s->tzsel)) {
        s->cbc = false;
    }
    epwm_shadow_loads(s, ev & EV_ZRO, ev & EV_PRD);
    epwm_update_pins(s, t);
}

/* move the counter @n ticks (no event value strictly inside) */
static void epwm_move(TIK3EpwmState *s, uint32_t n, uint32_t d)
{
    int mode = TBCTL_CTRMODE(s->tbctl);
    bool up = epwm_moving_up(s);

    if (n < d) {
        s->cnt = up ? s->cnt + n : s->cnt - n;
        if (mode == MODE_UPDOWN) {
            s->up = up;
        }
        return;
    }
    switch (mode) {
    case MODE_UP:
        s->cnt = (s->cnt == s->tbprd || s->cnt == 0xffff) ? 0 : s->cnt + d;
        break;
    case MODE_DOWN:
        s->cnt = s->cnt == 0 ? s->tbprd : s->cnt - d;
        break;
    default:
        s->cnt = up ? s->cnt + d : s->cnt - d;
        s->up = up ? s->cnt != s->tbprd : s->cnt == 0;
        break;
    }
}

/* the sync load (12.4.2.3.2.3.2): TBPHS into TBCNT, PHSDIR in up-down */
static void epwm_phs_load(TIK3EpwmState *s)
{
    s->phs_pending = false;
    s->cnt = s->tbphs;
    if (TBCTL_CTRMODE(s->tbctl) == MODE_UPDOWN) {
        s->up = !!(s->tbctl & TBCTL_PHSDIR);
    }
}

/* run the time base from s->ticks to @target ticks */
static void epwm_walk(TIK3EpwmState *s, uint64_t target)
{
    int mode = TBCTL_CTRMODE(s->tbctl);

    if (mode == MODE_UPDOWN && s->tbprd == 0) {
        if (s->phs_pending && s->ticks < target) {
            epwm_phs_load(s);
        }
        s->ticks = target;              /* up-down with TBPRD 0: stays */
        return;
    }
    while (s->ticks < target) {
        uint64_t n = target - s->ticks;
        uint32_t d, cyc = epwm_cycle(s);
        bool up;

        if (s->phs_pending) {
            /* this TBCLK edge loads TBPHS instead of counting */
            epwm_phs_load(s);
            s->ticks++;
            continue;
        }

        /* whole cycles where nothing matters: skip them */
        if (!epwm_busy(s) && s->cnt <= s->tbprd && n > 2ull * cyc) {
            uint64_t skip = (n / cyc - 1) * cyc;

            if (mode == MODE_UP && s->tbprd == 0xffff) {
                s->tbsts |= TBSTS_CTRMAX;
            }
            s->ticks += skip;
            continue;
        }
        d = epwm_dist(s);
        up = epwm_moving_up(s);
        if (n < d) {
            epwm_move(s, n, d);
            s->ticks = target;
            break;
        }
        epwm_move(s, d, d);
        s->ticks += d;
        epwm_arrive(s, up, epwm_tick_time(s, s->ticks));
    }
}

/* bring the counter to @now */
static void epwm_advance(TIK3EpwmState *s, int64_t now)
{
    if (s->running) {
        epwm_walk(s, epwm_ticks_at(s, now));
    }
}

/* restart the tick count at @now (after a rate or run change) */
static void epwm_rebase(TIK3EpwmState *s, int64_t now)
{
    s->running = s->tb_clken && TBCTL_CTRMODE(s->tbctl) != MODE_STOP &&
                 s->ficlk_hz;
    s->div = epwm_div(s->tbctl);
    s->epoch_ns = now;
    s->ticks = 0;
    epwm_schedule(s);
}

static void epwm_schedule(TIK3EpwmState *s)
{
    if (!s->running || !epwm_busy(s) ||
        (TBCTL_CTRMODE(s->tbctl) == MODE_UPDOWN && s->tbprd == 0)) {
        timer_del(s->timer);
        return;
    }
    timer_mod(s->timer, epwm_tick_time(s, s->ticks + epwm_dist(s)));
}

static void epwm_timer_cb(void *opaque)
{
    TIK3EpwmState *s = opaque;

    epwm_advance(s, epwm_now());
    epwm_schedule(s);
}

/* ---- dead band (12.4.2.3.5) and trip zone actions on the pins ---- */

static int64_t epwm_tbclk_ns(TIK3EpwmState *s, uint32_t n)
{
    return muldiv64((uint64_t)n * epwm_div(s->tbctl), NANOSECONDS_PER_SECOND,
                    s->ficlk_hz ? s->ficlk_hz : 1);
}

static void epwm_db_resolve(TIK3EpwmState *s, int64_t t)
{
    if (s->red_at >= 0 && s->red_at <= t) {
        s->red = true;
        s->red_at = -1;
    }
    if (s->fed_at >= 0 && s->fed_at <= t) {
        s->fed = false;
        s->fed_at = -1;
    }
}

static void epwm_db_inputs(TIK3EpwmState *s, int64_t t)
{
    unsigned in = (s->dbctl >> 4) & 3;
    bool rs = s->aq[in & 1], fs = s->aq[(in >> 1) & 1];

    epwm_db_resolve(s, t);
    /* RED: rising edge delayed DBRED TBCLKs, falling at once */
    if (!rs) {
        s->red = false;
        s->red_at = -1;
    } else if (!s->red && s->red_at < 0) {
        if (s->dbred) {
            s->red_at = t + epwm_tbclk_ns(s, s->dbred);
        } else {
            s->red = true;
        }
    }
    /* FED: falling edge delayed DBFED TBCLKs, rising at once */
    if (fs) {
        s->fed = true;
        s->fed_at = -1;
    } else if (s->fed && s->fed_at < 0) {
        if (s->dbfed) {
            s->fed_at = t + epwm_tbclk_ns(s, s->dbfed);
        } else {
            s->fed = false;
        }
    }
    if (s->red_at >= 0 || s->fed_at >= 0) {
        int64_t next = s->red_at < 0 ? s->fed_at :
                       s->fed_at < 0 ? s->red_at : MIN(s->red_at, s->fed_at);

        timer_mod(s->db_timer, MAX(next, epwm_now()));
    } else {
        timer_del(s->db_timer);
    }
}

static void epwm_drive(TIK3EpwmState *s)
{
    unsigned out_mode = s->dbctl & 3, pol = (s->dbctl >> 2) & 3;
    bool a = s->aq[0], b = s->aq[1];
    bool red = s->red ^ (pol & 1), fed = s->fed ^ ((pol >> 1) & 1);
    bool lvl[2], en[2] = { true, true };

    lvl[0] = (out_mode & 2) ? red : a;
    lvl[1] = (out_mode & 1) ? fed : b;
    if (s->ost || s->cbc) {
        for (int o = 0; o < 2; o++) {
            switch ((s->tzctl >> (2 * o)) & 3) {
            case 0:
                /*
                 * High impedance (sheet 113 TZCTL TZA/TZB 0h): the output
                 * enable drops; the level reads low.
                 * HW-VERIFY(epwm): a TZA/TZB high-impedance trip turns the EPWMxA/B pad driver off (the board sees the pin float or its pull); TI: sheet 113 TZCTL "0h High impedance (EPWMxA = High-impedance state)", 12.4.2.3.7.3 Table 12-350, silent on the pad's pull; check: EPWM0 TZCTL = 0 (EALLOW on), TZFRC OST, measure EPWM0_A with a 10 kOhm pull-up and then a pull-down on the pin: it follows the pull
                 */
                en[o] = false;
                lvl[o] = false;
                break;
            case 2:
                lvl[o] = false;
                break;
            case 1:
                lvl[o] = true;
                break;
            }
        }
    }
    for (int o = 0; o < 2; o++) {
        if (en[o] != s->pin_en[o]) {
            s->pin_en[o] = en[o];
            qemu_set_irq(s->out_en[o], en[o]);
        }
        if (lvl[o] != s->pin[o]) {
            s->pin[o] = lvl[o];
            qemu_set_irq(s->out[o], lvl[o]);
        }
    }
}

static void epwm_update_pins(TIK3EpwmState *s, int64_t t)
{
    epwm_db_inputs(s, t);
    epwm_drive(s);
}

static void epwm_db_cb(void *opaque)
{
    TIK3EpwmState *s = opaque;

    epwm_update_pins(s, epwm_now());
}

/* ---- sync (12.4.2.3.2.2) ---- */

static void epwm_sync(TIK3EpwmState *s, bool hw)
{
    int64_t now = epwm_now();

    epwm_advance(s, now);
    if (hw) {
        s->tbsts |= TBSTS_SYNCI;
    }
    /*
     * PHSEN: TBCNT takes TBPHS "on the next TBCLK edge" (12.4.2.3.2.3.2):
     * a running time base loads at its next tick instead of counting.
     * HW-VERIFY(epwm): with the time base stopped (CTRL_MMR EPWMn_CTRL.TB_CLKEN = 0 or TBCTL.CTRMODE = 3) a sync with PHSEN = 1 loads TBPHS into TBCNT at once; TI: 12.4.2.3.2.3.2 says the load happens on the next TBCLK edge, silent on a stopped TBCLK or a frozen counter; check: EPWM1 TBPHS (0x03010006) = 0x1234, TBCTL (0x03010000) = 0x000f (frozen, PHSEN), 0x00104144 = 0 (TB_CLKEN off), write EPWM0 TBCTL (0x03000000) = 0x004b (SWFSYNC), read EPWM1 TBCNT (0x03010008): 0x1234 means the model is right
     */
    if (s->tbctl & TBCTL_PHSEN) {
        if (s->running) {
            s->phs_pending = true;
        } else {
            epwm_phs_load(s);
        }
    }
    if (TBCTL_SYNCOSEL(s->tbctl) == 0) {
        epwm_irq_pulse(s->synco);
    }
    epwm_schedule(s);
}

static void epwm_synci(void *opaque, int n, int level)
{
    if (level) {
        epwm_sync(opaque, true);
    }
}

static void epwm_tz_in(void *opaque, int n, int level)
{
    TIK3EpwmState *s = opaque;
    int64_t now = epwm_now();

    epwm_advance(s, now);
    s->tz_in = deposit32(s->tz_in, n, 1, !!level);
    if (!level) {
        epwm_tz_eval(s);
    }
    epwm_update_pins(s, now);
    epwm_schedule(s);
}

static void epwm_eallow_in(void *opaque, int n, int level)
{
    TIK3EpwmState *s = opaque;

    s->eallow = level;
}

static void epwm_tbclken_in(void *opaque, int n, int level)
{
    TIK3EpwmState *s = opaque;
    int64_t now = epwm_now();

    epwm_advance(s, now);
    s->tb_clken = level;
    epwm_rebase(s, now);
}

/* ---- registers ---- */

static uint16_t epwm_read16(TIK3EpwmState *s, hwaddr off)
{
    switch (off) {
    case R_TBCTL:
        return s->tbctl & ~TBCTL_SWFSYNC;
    case R_TBSTS:
        /*
         * CTRDIR: 1 in up mode, 0 in down mode, the direction in up-down
         * mode; frozen (CTRMODE 3) it keeps the last one, 0 after reset.
         * HW-VERIFY(epwm): TBSTS.CTRDIR reads 0 after reset and keeps the last direction while the counter is frozen; after reset an up-down count started at TBCNT > 0 goes down first (the direction latch resets to 0, "counting down"), one started at 0 goes up; TI: sheet 113 TBSTS reset 0h, CTRDIR reset 0h "At reset, the counter is frozen, therefore, this bit has no meaning", silent on a frozen counter and on the first up-down direction; check: after reset read EPWM0 TBSTS (0x03000002) = 0; then TBCNT = 500, TBPRD = 1000, TB_CLKEN on, CTRMODE = 2: TBCNT read soon after is below 500
         */
        return (s->tbsts & ~TBSTS_CTRDIR) |
               (TBCTL_CTRMODE(s->tbctl) == MODE_UP ? 1 :
                TBCTL_CTRMODE(s->tbctl) == MODE_DOWN ? 0 : s->up);
    case R_TBPHSHR:
        return s->tbphshr;
    case R_TBPHS:
        return s->tbphs;
    case R_TBCNT:
        return s->cnt;
    case R_TBPRD:
        return (s->tbctl & TBCTL_PRDLD) ? s->tbprd : s->tbprd_sh;
    case R_CMPCTL:
        return s->cmpctl;
    case R_CMPAHR:
        return (s->cmpctl & CMPCTL_SHDWAMODE) ? s->cmpahr : s->cmpahr_sh;
    case R_CMPA:
        return (s->cmpctl & CMPCTL_SHDWAMODE) ? s->cmpa : s->cmpa_sh;
    case R_CMPB:
        return (s->cmpctl & CMPCTL_SHDWBMODE) ? s->cmpb : s->cmpb_sh;
    case R_AQCTLA:
        return s->aqctl[0];
    case R_AQCTLB:
        return s->aqctl[1];
    case R_AQSFRC:
        return s->aqsfrc & ~(AQSFRC_OTSFA | AQSFRC_OTSFB);
    case R_AQCSFRC:
        return AQSFRC_RLDCSF(s->aqsfrc) == 3 ? s->aqcsfrc : s->aqcsfrc_sh;
    case R_DBCTL:
        return s->dbctl;
    case R_DBRED:
        return s->dbred;
    case R_DBFED:
        return s->dbfed;
    case R_TZSEL:
        return s->tzsel;
    case R_TZCTL:
        return s->tzctl;
    case R_TZEINT:
        return s->tzeint;
    case R_TZFLG:
        return s->tzflg;
    case R_ETSEL:
        return s->etsel;
    case R_ETPS:
        return s->etps;
    case R_ETFLG:
        return s->etflg;
    case R_PCCTL:
        return s->pcctl;
    case R_HRCTL:
        return s->hrctl;
    case R_PID:
        return EPWM_PID & 0xffff;
    case R_PID + 2:
        return EPWM_PID >> 16;
    case R_TZCLR:
    case R_TZFRC:
    case R_ETCLR:
    case R_ETFRC:
        return 0;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-epwm: read of 0x%02x\n",
                      (unsigned)off);
        return 0;
    }
}

/*
 * HW-VERIFY(epwm): with CTRL_MMR0 EPWMn_CTRL.EALLOW = 0 writes to TZSEL, TZCTL, TZEINT, TZCLR, TZFRC and HRCTL are ignored; TI: sheet 76 EPWM0_CTRL_EALLOW "Enable write access to ePWM tripzone and HRPWM config registers", 12.4.2.3.7.2 names the EALLOW protection of the TZ registers, silent on what a write without it does; check: with 0x00104140 = 1 (TB_CLKEN only) write EPWM0 TZSEL (0x03000024) = 0x0101 and read it back (0 expected), then with 0x00104140 = 0x11 again (0x0101)
 */
static bool epwm_eallow_ok(TIK3EpwmState *s, hwaddr off)
{
    if (s->eallow) {
        return true;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-epwm: write of 0x%02x without "
                  "CTRL_MMR EPWMn_CTRL.EALLOW, ignored\n", (unsigned)off);
    return false;
}

/*
 * CMPAHR is shadowed with CMPA (12.4.2.3.9.3 Table 12-353 "Shadowed:
 * Yes", the 24-bit "CMPA shadow" of 12.4.2.3.9.1 and "the same
 * shadowing as in regular PWM mode", 12.4.2.3.9.4): with SHDWAMODE = 0
 * reads and writes go to the shadow, taken into the active register at
 * CMPA's load strobe (LOADAMODE); SHDWAMODE = 1 the active register.
 * A 16-bit CMPAHR write does not set SHDWAFULL.
 * HW-VERIFY(epwm): CMPAHR is shadowed with CMPA and loaded at CMPA's strobe also when only CMPAHR was written; TI: Table 12-353 and 12.4.2.3.9.1/12.4.2.3.9.4 say shadowed, Table 12-356 says "No", the workbook CMPAHR field is silent; check: EPWM0 CMPCTL = 0 (shadow, load at zero), counter frozen, write CMPAHR (0x03000010) = 0x1200, then CMPCTL = 0x10 (immediate) and read CMPAHR: 0 means shadowed
 */
static void epwm_write_cmpahr(TIK3EpwmState *s, uint16_t v)
{
    if (s->cmpctl & CMPCTL_SHDWAMODE) {
        s->cmpahr = v & 0xff00;
    } else {
        s->cmpahr_sh = v & 0xff00;
        s->cmpahr_pending = true;
    }
}

static void epwm_write16(TIK3EpwmState *s, hwaddr off, uint16_t v,
                         int64_t now)
{
    uint16_t old;

    switch (off) {
    case R_TBCTL:
        old = s->tbctl;
        s->tbctl = v & ~TBCTL_SWFSYNC;
        if ((old ^ v) & 0x1f83) {       /* CTRMODE, HSPCLKDIV, CLKDIV */
            if (TBCTL_CTRMODE(v) == MODE_UP) {
                s->up = true;
            } else if (TBCTL_CTRMODE(v) == MODE_DOWN) {
                s->up = false;
            }
            epwm_rebase(s, now);
        }
        if (v & TBCTL_SWFSYNC) {
            epwm_sync(s, false);
        }
        break;
    case R_TBSTS:
        s->tbsts &= ~(v & (TBSTS_SYNCI | TBSTS_CTRMAX));
        break;
    case R_TBPHSHR:
        s->tbphshr = v & 0xff00;
        break;
    case R_TBPHS:
        s->tbphs = v;
        break;
    case R_TBCNT:
        s->cnt = v;
        break;
    case R_TBPRD:
        if (s->tbctl & TBCTL_PRDLD) {
            s->tbprd = v;
        } else {
            s->tbprd_sh = v;
            s->prd_pending = true;
        }
        break;
    case R_CMPCTL:
        s->cmpctl = (s->cmpctl & (CMPCTL_SHDWAFULL | CMPCTL_SHDWBFULL)) |
                    (v & 0x5f);
        break;
    case R_CMPAHR:
        epwm_write_cmpahr(s, v);
        break;
    case R_CMPA:
        if (s->cmpctl & CMPCTL_SHDWAMODE) {
            s->cmpa = v;
        } else {
            s->cmpa_sh = v;
            s->cmpctl |= CMPCTL_SHDWAFULL;
        }
        break;
    case R_CMPB:
        if (s->cmpctl & CMPCTL_SHDWBMODE) {
            s->cmpb = v;
        } else {
            s->cmpb_sh = v;
            s->cmpctl |= CMPCTL_SHDWBFULL;
        }
        break;
    case R_AQCTLA:
    case R_AQCTLB:
        s->aqctl[off == R_AQCTLB] = v & 0xfff;
        break;
    case R_AQSFRC:
        s->aqsfrc = v & 0xdb;
        if (v & AQSFRC_OTSFA) {
            epwm_aq_apply(s, 0, AQSFRC_ACTSFA(v));
        }
        if (v & AQSFRC_OTSFB) {
            epwm_aq_apply(s, 1, AQSFRC_ACTSFB(v));
        }
        epwm_aq_csf(s);
        break;
    case R_AQCSFRC:
        if (AQSFRC_RLDCSF(s->aqsfrc) == 3) {
            s->aqcsfrc = s->aqcsfrc_sh = v & 0xf;
            epwm_aq_csf(s);
        } else {
            s->aqcsfrc_sh = v & 0xf;
            s->csf_pending = true;
        }
        break;
    case R_DBCTL:
        s->dbctl = v & 0x3f;
        break;
    case R_DBRED:
        s->dbred = v & 0x3ff;
        break;
    case R_DBFED:
        s->dbfed = v & 0x3ff;
        break;
    case R_PCCTL:
        s->pcctl = v & 0x7ff;
        break;
    case R_TZSEL:
        if (epwm_eallow_ok(s, off)) {
            s->tzsel = v;
            epwm_tz_eval(s);
        }
        break;
    case R_TZCTL:
        if (epwm_eallow_ok(s, off)) {
            s->tzctl = v & 0xf;
        }
        break;
    case R_TZEINT:
        if (epwm_eallow_ok(s, off)) {
            s->tzeint = v & (TZ_CBC | TZ_OST);
            epwm_tz_irq(s);
        }
        break;
    case R_TZCLR:
        if (epwm_eallow_ok(s, off)) {
            if (v & TZ_OST) {
                s->tzflg &= ~TZ_OST;
                s->ost = false;
            }
            if (v & TZ_CBC) {
                s->tzflg &= ~TZ_CBC;
            }
            if (v & TZ_INT) {
                s->tzflg &= ~TZ_INT;
                epwm_tz_irq(s);
            }
            /* a selected input still low trips again at once */
            epwm_tz_eval(s);
        }
        break;
    case R_TZFRC:
        if (epwm_eallow_ok(s, off)) {
            if (v & TZ_OST) {
                epwm_trip(s, true);
            }
            if (v & TZ_CBC) {
                epwm_trip(s, false);
            }
        }
        break;
    case R_ETSEL:
        s->etsel = v & ETSEL_MASK;
        for (int ch = 0; ch < 3; ch++) {
            epwm_et_check(s, ch);
        }
        break;
    /*
     * A write to INTPRD clears INTCNT (12.4.2.3.8.3, no interrupt from
     * it), except a non-zero value equal to INTCNT, which fires if
     * enabled and the flag is clear (sheet 113 ETPS INTPRD text); a value
     * below INTCNT ("undefined" in the field text) clears it too.
     * The SOC counts follow the same rule with SOCAPRD / SOCBPRD (TI
     * gives the SOC generators the interrupt generator's behaviour).
     * HW-VERIFY(epwm): every ETPS write clears INTCNT except a non-zero INTPRD equal to INTCNT, which keeps it and fires if INTEN = 1 and ETFLG.INT = 0; TI: 12.4.2.3.8.3: an INTPRD write zeroes INTCNT, so no interrupt comes of it; the ETPS INTPRD field: an INTPRD written equal to the count fires the interrupt when enabled with the flag clear, a value below the count is undefined; check: EPWM0 INTSEL = 1, INTPRD = 3, after two zero events (INTCNT 2) write INTPRD = 3 again: INTCNT 0; after two more write INTPRD = 2 with INTEN = 1: ETFLG.INT = 1
     * HW-VERIFY(epwm): SOCACNT / SOCBCNT clear on every ETPS write as INTCNT does (kept only for a non-zero SOCxPRD equal to the count, which then pulses if SOCxEN = 1); TI: 12.4.2.3.8.3 says only that the SOC counters work like the interrupt generator; check: EPWM0 SOCASEL = 1, SOCAEN = 0, SOCAPRD = 3, after two zero events (SOCACNT 2, ETPS 0x0b00) write ETPS = 0x0300: ETPS reads 0x0300
     */
    case R_ETPS:
        for (int ch = 0; ch < 3; ch++) {
            unsigned prd = extract32(v, et_ch[ch].prd, 2);

            if (!prd || prd != epwm_et_cnt(s, ch)) {
                epwm_et_set_cnt(s, ch, 0);
            }
        }
        s->etps = (s->etps & ETPS_CNT_MASK) | (v & ETPS_PRD_MASK);
        for (int ch = 0; ch < 3; ch++) {
            epwm_et_check(s, ch);
        }
        break;
    case R_ETCLR:
        /* INT 0, SOCA 2, SOCB 3 */
        s->etflg &= ~(v & 0xd);
        if (v & 1) {
            epwm_et_check(s, 0);
        }
        break;
    case R_ETFRC:
        for (int ch = 0; ch < 3; ch++) {
            if (v & BIT(et_ch[ch].flg)) {
                epwm_et_event(s, ch);
            }
        }
        break;
    case R_HRCTL:
        if (epwm_eallow_ok(s, off)) {
            s->hrctl = v & 0xf;
        }
        break;
    case R_ETFLG:
    case R_TZFLG:
    case R_PID:
    case R_PID + 2:
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-epwm: write of 0x%02x\n",
                      (unsigned)off);
        break;
    }
}

static uint64_t epwm_read(void *opaque, hwaddr off, unsigned size)
{
    TIK3EpwmState *s = opaque;
    uint64_t v;

    epwm_advance(s, epwm_now());
    v = epwm_read16(s, off & ~1);
    if (size == 1) {
        return extract32(v, (off & 1) * 8, 8);
    }
    if (size == 4) {
        v |= (uint64_t)epwm_read16(s, off + 2) << 16;
    }
    return v;
}

static void epwm_write(void *opaque, hwaddr off, uint64_t v, unsigned size)
{
    TIK3EpwmState *s = opaque;
    int64_t now = epwm_now();

    epwm_advance(s, now);
    if (size == 1) {
        /*
         * HW-VERIFY(epwm): an 8-bit write changes only its byte of the 16-bit register (the other byte keeps its value, W1TC status bits are not written back); TI: 12.4.2.1.1 allows 16- and 32-bit accesses only, silent on 8-bit; check: EPWM0 TBPRD (0x0300000A) = 0x1234, STRB 0x56 to 0x0300000B, read 0x5634
         */
        uint16_t cur = epwm_read16(s, off & ~1) &
                       (off == R_TBSTS || off == R_TBSTS + 1 ? ~6 : 0xffff);
        unsigned sh = (off & 1) * 8;

        v = deposit32(cur, sh, 8, v);
        off &= ~1;
        size = 2;
    }
    if (size == 4 && off == R_CMPAHR) {
        /* CMPA:CMPAHR in one access (12.4.2.3.3.3) */
        epwm_write_cmpahr(s, v);
        epwm_write16(s, R_CMPA, v >> 16, now);
    } else {
        epwm_write16(s, off, v, now);
        if (size == 4) {
            epwm_write16(s, off + 2, v >> 16, now);
        }
    }
    epwm_update_pins(s, now);
    epwm_schedule(s);
}

/* 16- and 32-bit as TI allows; 8-bit handled, 64-bit split in two */
static const MemoryRegionOps epwm_ops = {
    .read = epwm_read,
    .write = epwm_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl = { .min_access_size = 1, .max_access_size = 4 },
    .valid = { .min_access_size = 1, .max_access_size = 8 },
};

void ti_k3_epwm_set_ficlk(TIK3EpwmState *s, uint32_t hz)
{
    int64_t now = epwm_now();

    epwm_advance(s, now);
    s->ficlk_hz = hz;
    epwm_rebase(s, now);
}

static void epwm_reset_hold(Object *obj, ResetType type)
{
    TIK3EpwmState *s = TI_K3_EPWM(obj);

    timer_del(s->timer);
    timer_del(s->db_timer);
    s->tbctl = 0x83;                    /* sheet 113 TBCTL reset */
    s->tbsts = s->tbphshr = s->tbphs = s->tbprd = s->tbprd_sh = 0;
    s->cmpctl = s->cmpahr = s->cmpa = s->cmpa_sh = s->cmpb = s->cmpb_sh = 0;
    s->cmpahr_sh = 0;
    s->cmpahr_pending = false;
    s->aqctl[0] = s->aqctl[1] = s->aqsfrc = s->aqcsfrc = s->aqcsfrc_sh = 0;
    s->dbctl = s->dbred = s->dbfed = s->pcctl = s->hrctl = 0;
    s->tzsel = s->tzctl = s->tzeint = s->tzflg = 0;
    s->etsel = s->etps = s->etflg = 0;
    s->prd_pending = s->csf_pending = s->phs_pending = false;
    s->cnt = 0;
    s->up = false;                      /* sheet 113 TBSTS.CTRDIR reset 0h */
    s->aq[0] = s->aq[1] = false;
    s->red = s->fed = false;
    s->red_at = s->fed_at = -1;
    s->ost = s->cbc = false;
    /* CTRL_MMR EPWMn_CTRL resets to 0 with the system (sheet 76) */
    s->tb_clken = s->eallow = false;
    s->running = false;
    s->div = epwm_div(s->tbctl);
    s->epoch_ns = epwm_now();
    s->ticks = 0;
}

static void epwm_reset_exit(Object *obj, ResetType type)
{
    TIK3EpwmState *s = TI_K3_EPWM(obj);

    for (int o = 0; o < 2; o++) {
        s->pin[o] = false;
        qemu_set_irq(s->out[o], 0);
        s->pin_en[o] = true;
        qemu_set_irq(s->out_en[o], 1);
    }
}

static void epwm_init(Object *obj)
{
    TIK3EpwmState *s = TI_K3_EPWM(obj);
    DeviceState *dev = DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &epwm_ops, s, TYPE_TI_K3_EPWM,
                          0x100);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->etint);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->tripzint);
    qdev_init_gpio_out_named(dev, s->out, TI_K3_EPWM_OUT, 2);
    qdev_init_gpio_out_named(dev, s->out_en, TI_K3_EPWM_OUT_EN, 2);
    qdev_init_gpio_out_named(dev, &s->synco, TI_K3_EPWM_SYNCO, 1);
    qdev_init_gpio_out_named(dev, s->soc, TI_K3_EPWM_SOC, 2);
    qdev_init_gpio_in_named(dev, epwm_synci, TI_K3_EPWM_SYNCI, 1);
    qdev_init_gpio_in_named(dev, epwm_tz_in, TI_K3_EPWM_TZ, TI_K3_EPWM_TZ_NUM);
    qdev_init_gpio_in_named(dev, epwm_tbclken_in, TI_K3_EPWM_TBCLKEN, 1);
    qdev_init_gpio_in_named(dev, epwm_eallow_in, TI_K3_EPWM_EALLOW, 1);
    s->tz_in = 0x3f;                    /* trip inputs idle high */
}

static void epwm_realize(DeviceState *dev, Error **errp)
{
    TIK3EpwmState *s = TI_K3_EPWM(dev);

    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, epwm_timer_cb, s);
    s->db_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, epwm_db_cb, s);
}

static void epwm_unrealize(DeviceState *dev)
{
    TIK3EpwmState *s = TI_K3_EPWM(dev);

    timer_free(s->timer);
    timer_free(s->db_timer);
}

static const VMStateDescription vmstate_epwm = {
    .name = TYPE_TI_K3_EPWM,
    .version_id = 3,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER_PTR(timer, TIK3EpwmState),
        VMSTATE_TIMER_PTR(db_timer, TIK3EpwmState),
        VMSTATE_UINT32(ficlk_hz, TIK3EpwmState),
        VMSTATE_UINT16(tbctl, TIK3EpwmState),
        VMSTATE_UINT16(tbsts, TIK3EpwmState),
        VMSTATE_UINT16(tbphshr, TIK3EpwmState),
        VMSTATE_UINT16(tbphs, TIK3EpwmState),
        VMSTATE_UINT16(tbprd, TIK3EpwmState),
        VMSTATE_UINT16(tbprd_sh, TIK3EpwmState),
        VMSTATE_UINT16(cmpctl, TIK3EpwmState),
        VMSTATE_UINT16(cmpahr, TIK3EpwmState),
        VMSTATE_UINT16(cmpa, TIK3EpwmState),
        VMSTATE_UINT16(cmpa_sh, TIK3EpwmState),
        VMSTATE_UINT16(cmpb, TIK3EpwmState),
        VMSTATE_UINT16(cmpb_sh, TIK3EpwmState),
        VMSTATE_UINT16_ARRAY(aqctl, TIK3EpwmState, 2),
        VMSTATE_UINT16(aqsfrc, TIK3EpwmState),
        VMSTATE_UINT16(aqcsfrc, TIK3EpwmState),
        VMSTATE_UINT16(aqcsfrc_sh, TIK3EpwmState),
        VMSTATE_UINT16(dbctl, TIK3EpwmState),
        VMSTATE_UINT16(dbred, TIK3EpwmState),
        VMSTATE_UINT16(dbfed, TIK3EpwmState),
        VMSTATE_UINT16(pcctl, TIK3EpwmState),
        VMSTATE_UINT16(hrctl, TIK3EpwmState),
        VMSTATE_UINT16(tzsel, TIK3EpwmState),
        VMSTATE_UINT16(tzctl, TIK3EpwmState),
        VMSTATE_UINT16(tzeint, TIK3EpwmState),
        VMSTATE_UINT16(tzflg, TIK3EpwmState),
        VMSTATE_UINT16(etsel, TIK3EpwmState),
        VMSTATE_UINT16(etps, TIK3EpwmState),
        VMSTATE_UINT16(etflg, TIK3EpwmState),
        VMSTATE_BOOL(prd_pending, TIK3EpwmState),
        VMSTATE_BOOL(csf_pending, TIK3EpwmState),
        VMSTATE_UINT16(cnt, TIK3EpwmState),
        VMSTATE_BOOL(up, TIK3EpwmState),
        VMSTATE_BOOL(running, TIK3EpwmState),
        VMSTATE_INT64(epoch_ns, TIK3EpwmState),
        VMSTATE_UINT64(ticks, TIK3EpwmState),
        VMSTATE_UINT32(div, TIK3EpwmState),
        VMSTATE_BOOL_ARRAY(aq, TIK3EpwmState, 2),
        VMSTATE_BOOL(red, TIK3EpwmState),
        VMSTATE_BOOL(fed, TIK3EpwmState),
        VMSTATE_INT64(red_at, TIK3EpwmState),
        VMSTATE_INT64(fed_at, TIK3EpwmState),
        VMSTATE_BOOL_ARRAY(pin, TIK3EpwmState, 2),
        VMSTATE_BOOL(ost, TIK3EpwmState),
        VMSTATE_BOOL(cbc, TIK3EpwmState),
        VMSTATE_UINT8(tz_in, TIK3EpwmState),
        VMSTATE_BOOL(tb_clken, TIK3EpwmState),
        VMSTATE_BOOL(eallow, TIK3EpwmState),
        VMSTATE_BOOL_V(phs_pending, TIK3EpwmState, 2),
        VMSTATE_UINT16_V(cmpahr_sh, TIK3EpwmState, 3),
        VMSTATE_BOOL_V(cmpahr_pending, TIK3EpwmState, 3),
        VMSTATE_BOOL_ARRAY_V(pin_en, TIK3EpwmState, 2, 3),
        VMSTATE_END_OF_LIST()
    }
};

static const Property epwm_properties[] = {
    /*
     * EPWM_FICLK: TISCI device EPWMn VBUSP_CLK = MAIN PLL0 CHIP_DIV1 / 4
     * HW-VERIFY(epwm): EPWM_FICLK (and so TBCLK at reset, FICLK / 2) is 125 MHz; TI: TRM 12.4.2.1.3 names EPWM_FICLK without a rate; TI's PM data (PDK sciclient rm_pm_hal soc/j784s4 devices.c, J784S4_DEV_EPWM0_VBUSP_CLK = MAIN PLL CHIP_DIV1 / 4, 500 MHz / 4); check: EPWM0 up mode TBPRD = 0xFFFF, HSPCLKDIV = CLKDIV = 0, TB_CLKEN = 1: TBCNT read twice 1 ms apart by the GTC differs by 125000 (mod 65536)
     */
    DEFINE_PROP_UINT32("ficlk-hz", TIK3EpwmState, ficlk_hz, 125000000),
};

static void epwm_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "TI K3 EPWM";
    dc->realize = epwm_realize;
    dc->unrealize = epwm_unrealize;
    dc->vmsd = &vmstate_epwm;
    rc->phases.hold = epwm_reset_hold;
    rc->phases.exit = epwm_reset_exit;
    device_class_set_props(dc, epwm_properties);
}

static const TypeInfo epwm_types[] = {
    {
        .name = TYPE_TI_K3_EPWM,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3EpwmState),
        .instance_init = epwm_init,
        .class_init = epwm_class_init,
    },
};

DEFINE_TYPES(epwm_types)
