/*
 * TI K3 CPTS (Common Platform Time Sync): the time-stamp counter of the
 * CPSW2G/CPSW9G Ethernet switches and the NAVSS (main_cpts)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Sources: TRM SPRUJ52E 11.1 and its CPSW
 * copies (12.2.1.2.7.x); the register sheets 165 NAVSS0_CPTS_0
 * (NAVSS), 69 CPSW1 (CPSW2G) and 70 CPSW_9XUSS_J7AM0
 * (CPSW9G) of J784S4_Registers_Public_20250808; TI Linux 11.02.18
 * am65-cpts.c as a reference only (event types, GENF/ESTF stride 0x20).
 *
 * Model:
 * - The counter runs on QEMU_CLOCK_VIRTUAL at the RCLK rate: the "rclk"
 *   clock input when it is connected and running, else the "rclk-hz"
 *   property. Each RCLK tick adds TS_ADD_VAL + 1 (64-bit mode; the TRM
 *   wants ADD_VAL 0 in 32-bit mode, a guest error that is logged, the
 *   value still applies). CPTS_EN = 0 holds the counter at 0.
 * - TS_PPM (64-bit mode): one count added (TS_PPM_DIR 0) or subtracted
 *   (1) every TS_PPM RCLK ticks; TS_NUDGE: the two's complement value is
 *   added to the counter once and the register reads 0 after it (the
 *   TRM's example adds the nudge to the counter value).
 * - 32-bit mode: the low 32 bits count, rollover and half-rollover
 *   events (types 1, 2) at 0x00000000 and 0x80000000.
 * - Event FIFO of TS_CONFIG's depth (the register sheet: 0x20 for NAVSS
 *   and CPSW9G; Linux's AM65_CPTS_FIFO_DEPTH is 16) or the fifo-depth
 *   property; a push to a full FIFO is dropped and logged (the TRM: no
 *   overrun indication).
 * - Events: TS_PUSH (0), HW1-8_TS_PUSH rising edges on GPIO inputs
 *   "hw-ts-push" 0-7 with HWn_TS_PUSH_EN (3, PORT_NUMBER n), the
 *   comparator (6), and RX/TX/host events a CPSW pushes. Only while
 *   CPTS_EN is set.
 * - TS_COMP (GPIO "ts-comp"): non-toggle, an event and TS_COMP asserted
 *   for TS_COMP_LEN ticks when the counter reaches TS_COMP_VAL with a
 *   non-zero length, the rising edge (and the event) three ticks after
 *   the match (11.1.2.6.1); toggle mode, toggling every TS_COMP_LEN
 *   ticks from that edge (TS_COMP_NUDGE once), no events. Asserted low
 *   when TS_COMP_POLARITY is 0. A target already passed when armed does not match in 64-bit
 *   mode; in 32-bit mode it matches each time the low 32 bits reach it.
 *   "Reaches" is >=: with ADD_VAL > 0 the exact value can be skipped
 *   (a reading; the TRM says "compares").
 * - TS_SYNC (GPIO "ts-sync"): counter bit 16 + TS_SYNC_SEL, two ticks
 *   after the count (11.1.2.7), held low after a TS_SYNC_SEL write until
 *   the bit next changes.
 * - GENFn / ESTFn (GPIO "genf", "estf"): from the comparison on, cycles
 *   of LENGTH ticks (nudge once, PPM: one tick added or with PPM_DIR
 *   removed per PPM ticks), each cycle high for the first half (a
 *   reading: the TRM gives no duty cycle), output inverted by
 *   POLARITY_INV. LENGTH 0 stops it; with TS_GENF_CLR_EN (NAVSS, CPSW9G)
 *   the output also goes inactive, else it holds its level (reading).
 * - INT_TEST (a reading: the sheets say "Interrupt test" and give
 *   TS_PEND_RAW R/W; no TRM text): while it is set a write to
 *   INTSTAT_RAW bit 0 sets or clears TS_PEND_RAW; clearing INT_TEST
 *   clears that test bit. EVNT_PEND (sysbus irq 0) = TS_PEND_RAW &
 *   TS_PEND_EN.
 * - ESTFn: as GENFn; at each cycle start the owner's hook
 *   (ti_k3_cpts_set_estf_hook(): the CPSW's EST, ESTFn = MAC port n + 1)
 *   gets the cycle's start and length in virtual ns, and period 0 when
 *   the generator stops.
 * - Ethernet RX/TX (4, 5) and host transmit (7) events are decoded and
 *   pushed by the CPSW (hw/net/ti-k3-cpsw.c, ti_k3_cpts_push_event());
 *   TS_RX_NO_EVENT (CPSW9G, NAVSS) drops the RX ones. TSTAMP_EN ("Host
 *   Receive Timestamp Enable") is read by the CPSW for the host RX status
 *   words 0/1 (ti_k3_cpts_host_rx_ts()).
 * - RFTCLK_SEL: stored. On the J784S4 the RCLK mux is the CTRL_MMR's
 *   CPTS_CLKSEL (TRM 12.2.1.2.7.1/.3: "selected through the
 *   CTRLMMR_MCU_ENET_CLKSEL register", CTRLMMR_CPSW_CLKSEL; sheet 76
 *   CPSW2_CLKSEL, NAVSS_CLKSEL), modelled by the clock engine, whose
 *   output is the "rclk" input; TI's Linux k3 DTs have no refclk-mux
 *   node, so nothing drives a mux from RFTCLK_SEL. A change is logged
 *   under -d unimp.
 * - 8-byte accesses are split into two 32-bit ones.
 * - Not modelled: SEQUENCE_EN (TI's documents give only its name:
 *   stored, logged under -d unimp).
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-clock.h"
#include "hw/timer/ti-k3-cpts.h"
#include "migration/vmstate.h"

#define R_IDVER             0x00
#define R_CONTROL           0x04
#define R_RFTCLK_SEL        0x08
#define R_TS_PUSH           0x0c
#define R_TS_LOAD_VAL       0x10
#define R_TS_LOAD_EN        0x14
#define R_TS_COMP_VAL       0x18
#define R_TS_COMP_LEN       0x1c
#define R_INTSTAT_RAW       0x20
#define R_INTSTAT_MASKED    0x24
#define R_INT_ENABLE        0x28
#define R_TS_COMP_NUDGE     0x2c
#define R_EVENT_POP         0x30
#define R_EVENT_0           0x34
#define R_EVENT_1           0x38
#define R_EVENT_2           0x3c
#define R_EVENT_3           0x40
#define R_TS_LOAD_HIGH_VAL  0x44
#define R_TS_COMP_HIGH_VAL  0x48
#define R_TS_ADD_VAL        0x4c
#define R_TS_PPM_LOW_VAL    0x50
#define R_TS_PPM_HIGH_VAL   0x54
#define R_TS_NUDGE_VAL      0x58
#define R_TS_CONFIG         0xd0
#define R_GENF_BASE         0xe0
#define R_ESTF_BASE         0x200
#define GEN_STRIDE          0x20

#define CTL_CPTS_EN         (1u << 0)
#define CTL_INT_TEST        (1u << 1)
#define CTL_COMP_POLARITY   (1u << 2)
#define CTL_TSTAMP_EN       (1u << 3)
#define CTL_SEQUENCE_EN     (1u << 4)
#define CTL_MODE64          (1u << 5)
#define CTL_COMP_TOG        (1u << 6)
#define CTL_PPM_DIR         (1u << 7)
#define CTL_HW_PUSH_SHIFT   8
#define CTL_RX_NO_EVENT     (1u << 16)
#define CTL_GENF_CLR_EN     (1u << 17)
#define CTL_SYNC_SEL_SHIFT  28
#define CTL_RESET           CTL_COMP_POLARITY

#define GEN_PPM_DIR         (1u << 0)
#define GEN_POLARITY_INV    (1u << 1)

#define NEVER               UINT64_MAX

/*
 * TRM SPRUJ52E 11.1.2.6.1: the TS_COMP rising edge three RCLK after the
 * compare; 11.1.2.7: TS_SYNC two RCLK after the count.
 * HW-VERIFY(cpts): a non-toggle compare event is pushed at the TS_COMP rising edge (three RCLK after the match) and carries the count that matched (TS_COMP_VAL when the count hits it exactly), not the count at the edge; TI: 11.1.2.6.1 puts a compare event in the event FIFO as TS_COMP asserts, silent on the event's TIME_STAMP; check: main_cpts 0x310D0000: CONTROL 0x04 = 0x25, TS_ADD_VAL 0x4C = 0, TS_COMP_HIGH_VAL 0x48 / TS_COMP_VAL 0x18 = a count 1 s ahead, TS_COMP_LEN 0x1C = 100, then pop the event (EVENT_1 0x38 type 6) and compare EVENT_0 0x34 with TS_COMP_VAL (equal, or 3 more)
 */
#define CPTS_COMP_DELAY     3
#define CPTS_SYNC_DELAY     2

/* ---- RCLK ticks and the counter ---- */

static uint64_t cpts_tick(TIK3CptsState *s)
{
    int64_t ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - s->ns_base;

    return s->tick_base + muldiv64(MAX(ns, 0), s->hz, NANOSECONDS_PER_SECOND);
}

/* The virtual ns at which RCLK tick @t has begun. */
static int64_t cpts_tick_ns(TIK3CptsState *s, uint64_t t)
{
    uint64_t d = t > s->tick_base ? t - s->tick_base : 0;
    uint64_t ns = muldiv64(d, NANOSECONDS_PER_SECOND, s->hz);

    if (muldiv64(ns, s->hz, NANOSECONDS_PER_SECOND) < d) {
        ns++;
    }
    return s->ns_base + MIN(ns, (uint64_t)INT64_MAX / 2);
}

static bool cpts_en(TIK3CptsState *s)
{
    return s->control & CTL_CPTS_EN;
}

static bool cpts_mode64(TIK3CptsState *s)
{
    return s->control & CTL_MODE64;
}

static uint64_t cpts_ppm(TIK3CptsState *s)
{
    return cpts_mode64(s) ?
           ((uint64_t)(s->ppm_hi & 0x3ff) << 32 | s->ppm_lo) : 0;
}

/* The internal 64-bit count at RCLK tick @t (t >= t0). */
static uint64_t cpts_value_at(TIK3CptsState *s, uint64_t t)
{
    uint64_t d, v, p;

    if (!cpts_en(s)) {
        return 0;
    }
    d = t > s->t0 ? t - s->t0 : 0;
    v = s->c0 + d * ((s->add_val & 7) + 1);
    p = cpts_ppm(s);
    if (p) {
        v = (s->control & CTL_PPM_DIR) ? v - d / p : v + d / p;
    }
    return v;
}

/* The first RCLK tick at which the internal count is >= @v. */
static uint64_t cpts_tick_for(TIK3CptsState *s, uint64_t v)
{
    uint64_t k = (s->add_val & 7) + 1, p = cpts_ppm(s), d;
    double rate;

    if (!cpts_en(s)) {
        return NEVER;
    }
    if (v <= s->c0) {
        return s->t0;
    }
    rate = k;
    if (p) {
        rate += (s->control & CTL_PPM_DIR) ? -1.0 / p : 1.0 / p;
    }
    if ((double)(v - s->c0) / rate > (double)(1ULL << 60)) {
        return NEVER;
    }
    d = (uint64_t)((double)(v - s->c0) / rate);
    d = d > 4 ? d - 4 : 0;
    while (cpts_value_at(s, s->t0 + d) < v) {
        d++;
    }
    return s->t0 + d;
}

/* The counter as software sees it. */
static uint64_t cpts_visible(TIK3CptsState *s, uint64_t v)
{
    return cpts_mode64(s) ? v : (uint32_t)v;
}

uint64_t ti_k3_cpts_now(TIK3CptsState *s)
{
    return cpts_visible(s, cpts_value_at(s, cpts_tick(s)));
}

/* ---- events and the interrupt ---- */

static void cpts_update_irq(TIK3CptsState *s)
{
    bool raw = s->fifo_num || s->int_test_raw;

    qemu_set_irq(s->irq, raw && (s->int_enable & 1));
}

/* HW-VERIFY(cpts): the event FIFO holds TS_CONFIG EVNT_FIFO_DEPTH events (20h on the CPSW9G and NAVSS CPTS, 32 on the CPSW2G) and an event arriving at a full FIFO is lost, the older ones kept; TI: 11.1.2.5 "No overrun indication supported", 11.1.2.9.4 "or events will be lost", Figure 11-2 draws 16 entries, 12.2.1.2.7.8 (CPSW2G) says 32 locations, 12.2.2.3.7.8 (CPSW9G) says 10 locations, sheets 71/166 TS_CONFIG 20h (followed for the CPSW9G); check: CPSW0 CPTS 0x0C03D000: CONTROL 0x04 = 0x21, write TS_PUSH 0x0C = 1 forty times 1 ms apart, then count EVENT_POP 0x30 = 1 until INTSTAT_RAW 0x20 reads 0 and see whether the first or the last pushes were kept (EVENT_0 0x34 time stamps) */
static void cpts_push(TIK3CptsState *s, unsigned type, unsigned port,
                      uint32_t ev1_low, uint32_t ev2, uint64_t ts)
{
    TIK3CptsEvent *e;

    if (!cpts_en(s)) {
        return;
    }
    if (s->fifo_num >= s->fifo_depth) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-cpts: event FIFO full, "
                      "event type %u dropped\n", type);
        return;
    }
    e = &s->fifo[s->fifo_num++];
    e->ev[0] = (uint32_t)ts;
    e->ev[1] = ((port & 0x1f) << 24) | ((type & 0xf) << 20) |
               (ev1_low & 0x200fffff);
    e->ev[2] = ev2 & 0xff;
    e->ev[3] = cpts_mode64(s) ? ts >> 32 : 0;
    cpts_update_irq(s);
}

bool ti_k3_cpts_host_rx_ts(TIK3CptsState *s)
{
    return cpts_en(s) && (s->control & CTL_TSTAMP_EN);
}

bool ti_k3_cpts_enabled(TIK3CptsState *s)
{
    return cpts_en(s);
}

void ti_k3_cpts_set_estf_hook(TIK3CptsState *s, TIK3CptsEstfFn fn,
                              void *opaque)
{
    s->estf_fn = fn;
    s->estf_opaque = opaque;
}

void ti_k3_cpts_push_event(TIK3CptsState *s, unsigned type, unsigned port,
                           uint32_t ev1_low, uint32_t ev2, uint64_t ts)
{
    if (type == TI_K3_CPTS_EV_RX && s->genf_clr &&
        (s->control & CTL_RX_NO_EVENT)) {
        return;
    }
    cpts_push(s, type, port, ev1_low, ev2, ts);
}

/* ---- the comparator, GENF/ESTF and TS_SYNC ---- */

static uint64_t cpts_comp_val(TIK3CptsState *s)
{
    return (uint64_t)s->comp_hi << 32 | s->comp_lo;
}

/*
 * The internal count at which a comparison with @cmp next matches, from
 * internal count @cur on: 64-bit mode only if not passed, 32-bit mode
 * the next time the low 32 bits reach it.
 */
/* HW-VERIFY(cpts): a compare (TS_COMP, GENFn, ESTFn) matches at the first RCLK tick whose count is >= the compare value, so with TS_ADD_VAL > 0 a value between two counts still matches; a 64-bit compare value already passed when it is armed never matches; TI: 11.1.2.6.1 / 11.1.2.8 "when the TIME_STAMP value compares with", silent on skipped values and on a value in the past; check: CPSW0 CPTS 0x0C03D000: CONTROL 0x04 = 0x21, TS_ADD_VAL 0x4C = 7, TS_COMP_HIGH_VAL 0x48 / TS_COMP_VAL 0x18 = a count 1 s ahead with the low 3 bits = 1 (never an exact count), TS_COMP_LEN 0x1C = 1000: see whether a compare event (EVENT_1 0x38 type 6) arrives; repeat with a compare value below the current count */
static uint64_t cpts_match_target(TIK3CptsState *s, uint64_t cmp,
                                  uint64_t cur)
{
    uint64_t t;

    if (cpts_mode64(s)) {
        return cmp >= cur ? cmp : NEVER;
    }
    t = (cur & ~0xffffffffULL) | (uint32_t)cmp;
    return t >= cur ? t : t + (1ULL << 32);
}

static void cpts_set_comp_out(TIK3CptsState *s)
{
    bool pol = s->control & CTL_COMP_POLARITY;

    qemu_set_irq(s->out_comp, pol ? s->comp_level : !s->comp_level);
}

static void cpts_set_gen_out(TIK3CptsState *s, unsigned i)
{
    TIK3CptsGen *g = &s->gen[i];
    bool v = g->level ^ !!(g->control & GEN_POLARITY_INV);

    if (i < TI_K3_CPTS_GENF_MAX) {
        qemu_set_irq(s->out_genf[i], v);
    } else {
        qemu_set_irq(s->out_estf[i - TI_K3_CPTS_GENF_MAX], v);
    }
}

static bool cpts_gen_exists(TIK3CptsState *s, unsigned i)
{
    return i < TI_K3_CPTS_GENF_MAX ? i < s->num_genf :
           i - TI_K3_CPTS_GENF_MAX < s->num_estf;
}

static void cpts_comp_arm(TIK3CptsState *s, uint64_t cur)
{
    if (!cpts_en(s) || !s->comp_len) {
        s->comp_state = 0;
        if (s->comp_level) {
            s->comp_level = false;
            cpts_set_comp_out(s);
        }
        return;
    }
    if (s->comp_state >= 2 && (s->control & CTL_COMP_TOG)) {
        return;                 /* toggling goes on with the new length */
    }
    if (s->comp_state < 2) {
        s->comp_state = 1;
        s->comp_target = cpts_match_target(s, cpts_comp_val(s), cur);
    }
}

/* An ESTFn generator stops: its CPSW port's EST reverts to the fetch list. */
static void cpts_estf_stop(TIK3CptsState *s, unsigned i)
{
    unsigned e = i - TI_K3_CPTS_GENF_MAX;

    if (i >= TI_K3_CPTS_GENF_MAX && (s->estf_on & (1u << e))) {
        s->estf_on &= ~(1u << e);
        if (s->estf_fn) {
            s->estf_fn(s->estf_opaque, e, 0, 0);
        }
    }
}

static void cpts_gen_arm(TIK3CptsState *s, unsigned i, uint64_t cur)
{
    TIK3CptsGen *g = &s->gen[i];

    if (!cpts_en(s) || !g->length) {
        g->running = false;
        g->target = NEVER;
        cpts_estf_stop(s, i);
        return;
    }
    if (!g->running) {
        g->target = cpts_match_target(s, (uint64_t)g->comp_hi << 32 |
                                      g->comp_lo, cur);
    }
}

/* Recompute every count-based target after a change of the counter. */
static void cpts_rearm(TIK3CptsState *s, uint64_t cur)
{
    cpts_comp_arm(s, cur);
    for (unsigned i = 0; i < TI_K3_CPTS_GEN_MAX; i++) {
        if (cpts_gen_exists(s, i)) {
            cpts_gen_arm(s, i, cur);
        }
    }
}

static unsigned cpts_sync_bit(TIK3CptsState *s)
{
    unsigned sel = s->control >> CTL_SYNC_SEL_SHIFT;

    return sel ? 16 + sel : 0;
}

/* HW-VERIFY(cpts): each GENFn/ESTFn cycle is active for its first half (LENGTH + 1) / 2 RCLK periods and inactive for the rest; TI: 11.1.2.8 "The first cycle after comparison is active high when the TS_GENFn_POLARITY bit is low", no duty cycle given (Linux am65-cpts.c names GENF a PPS / periodic output of period LENGTH); check: main_cpts 0x310D0000 GENF0 (COMP_LOW 0xE0, COMP_HIGH 0xE4, LENGTH 0xEC = 250000000 at a 250 MHz RCLK): scope SYNC0_OUT routed from TIMESYNC_INTRTR0 in 4, or time stamp both edges with a second CPTS's HW push, and read the high time */
static void cpts_gen_cycle(TIK3CptsState *s, unsigned i, uint64_t start)
{
    TIK3CptsGen *g = &s->gen[i];
    uint64_t p = (uint64_t)(g->ppm_hi & 0x3ff) << 32 | g->ppm_lo;
    int64_t len = g->length;

    if (g->nudge & 0xff) {
        len += (int8_t)g->nudge;
        g->nudge = 0;
    }
    if (p) {
        uint64_t a = start - g->ppm_base;
        int64_t n = (a + g->length) / p - a / p;

        len += (g->control & GEN_PPM_DIR) ? -n : n;
    }
    len = MAX(len, 1);
    g->running = true;
    g->level = true;
    g->end = start + len;
    g->edge = (len + 1) / 2 < len ? start + (len + 1) / 2 : NEVER;
    cpts_set_gen_out(s, i);
    if (i >= TI_K3_CPTS_GENF_MAX) {
        unsigned e = i - TI_K3_CPTS_GENF_MAX;

        s->estf_on |= 1u << e;
        if (s->estf_fn) {
            int64_t t = cpts_tick_ns(s, start);

            s->estf_fn(s->estf_opaque, e, t, cpts_tick_ns(s, g->end) - t);
        }
    }
}

static void cpts_schedule(TIK3CptsState *s);

/*
 * Run everything due up to RCLK tick @now in time order (comparator,
 * generators, rollovers, TS_SYNC edges).
 */
static void cpts_run(TIK3CptsState *s, uint64_t now)
{
    for (int guard = 0; guard < 100000; guard++) {
        uint64_t best = NEVER, t, v;
        int what = -1;          /* 0 comp, 1 roll, 2 sync, 10+i gen */

        if (!cpts_en(s)) {
            return;
        }
        if (s->comp_state == 1 && s->comp_target != NEVER) {
            t = cpts_tick_for(s, s->comp_target);
            if (t < best) {
                best = t, what = 0;
            }
        } else if (s->comp_state >= 2 && s->comp_edge < best) {
            best = s->comp_edge, what = 0;
        }
        if (!cpts_mode64(s)) {
            v = (s->c0 | 0x7fffffffULL) + 1;
            t = cpts_tick_for(s, v);
            if (t < best) {
                best = t, what = 1;
            }
        }
        if (cpts_sync_bit(s)) {
            unsigned b = cpts_sync_bit(s);

            /* the next change of bit b (c0 is the last processed value) */
            v = ((s->c0 >> b) + 1) << b;
            t = cpts_tick_for(s, v);
            if (t < best) {
                best = t, what = 2;
            }
        }
        if (s->sync_edge < best) {
            best = s->sync_edge, what = 3;
        }
        for (unsigned i = 0; i < TI_K3_CPTS_GEN_MAX; i++) {
            TIK3CptsGen *g = &s->gen[i];

            if (!cpts_gen_exists(s, i) || !g->length) {
                continue;
            }
            if (g->running) {
                t = g->level && g->edge != NEVER ? g->edge : g->end;
            } else if (g->target != NEVER) {
                t = cpts_tick_for(s, g->target);
            } else {
                continue;
            }
            if (t < best) {
                best = t, what = 10 + i;
            }
        }
        if (best > now || what < 0) {
            return;
        }
        v = cpts_value_at(s, best);
        if (what == 0) {
            if (s->comp_state == 1) {
                /* 11.1.2.6.1: the rising edge three RCLK after the match */
                s->comp_state = 3;
                s->comp_stamp = cpts_visible(s, v);
                s->comp_edge = best + CPTS_COMP_DELAY;
            } else if (s->comp_state == 3) {
                s->comp_state = 2;
                s->comp_level = true;
                s->comp_edge = best + s->comp_len;
                if (!(s->control & CTL_COMP_TOG)) {
                    cpts_push(s, TI_K3_CPTS_EV_COMP, 0, 0, 0, s->comp_stamp);
                }
            } else if (s->control & CTL_COMP_TOG) {
                int64_t len = s->comp_len;

                if (s->comp_nudge & 0xff) {
                    len += (int8_t)s->comp_nudge;
                    s->comp_nudge = 0;
                }
                s->comp_level = !s->comp_level;
                s->comp_edge = best + MAX(len, 1);
            } else {
                s->comp_level = false;
                s->comp_state = 1;
                s->comp_target = cpts_mode64(s) ? NEVER :
                                 s->comp_target + (1ULL << 32);
            }
            cpts_set_comp_out(s);
        } else if (what == 1) {
            /* rebase at the crossing so the next one is 2^31 later */
            unsigned type = (v & 0x80000000ULL) ? TI_K3_CPTS_EV_HALF :
                            TI_K3_CPTS_EV_ROLL;

            s->c0 = (uint32_t)v;
            s->t0 = best;
            cpts_rearm(s, s->c0);
            cpts_push(s, type, 0, 0, 0, s->c0);
        } else if (what == 2) {
            unsigned b = cpts_sync_bit(s);

            s->c0 = cpts_visible(s, v);
            s->t0 = best;
            cpts_rearm(s, s->c0);
            /* 11.1.2.7: the output two RCLK after the count */
            s->sync_next = (s->c0 >> b) & 1;
            s->sync_edge = best + CPTS_SYNC_DELAY;
        } else if (what == 3) {
            s->sync_edge = NEVER;
            s->sync_level = s->sync_next;
            qemu_set_irq(s->out_sync, s->sync_level);
        } else {
            unsigned i = what - 10;
            TIK3CptsGen *g = &s->gen[i];

            if (!g->running) {
                g->ppm_base = best;
                cpts_gen_cycle(s, i, best);
            } else if (g->level && g->edge == best) {
                g->level = false;
                cpts_set_gen_out(s, i);
            } else {
                cpts_gen_cycle(s, i, best);
            }
        }
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-cpts: too many edges at once\n");
}

static uint64_t cpts_next_tick(TIK3CptsState *s)
{
    uint64_t best = NEVER, t;

    if (!cpts_en(s)) {
        return NEVER;
    }
    if (s->comp_state == 1 && s->comp_target != NEVER) {
        best = MIN(best, cpts_tick_for(s, s->comp_target));
    } else if (s->comp_state >= 2) {
        best = MIN(best, s->comp_edge);
    }
    best = MIN(best, s->sync_edge);
    if (!cpts_mode64(s)) {
        best = MIN(best, cpts_tick_for(s, (s->c0 | 0x7fffffffULL) + 1));
    }
    if (cpts_sync_bit(s)) {
        unsigned b = cpts_sync_bit(s);

        best = MIN(best, cpts_tick_for(s, ((s->c0 >> b) + 1) << b));
    }
    for (unsigned i = 0; i < TI_K3_CPTS_GEN_MAX; i++) {
        TIK3CptsGen *g = &s->gen[i];

        if (!cpts_gen_exists(s, i) || !g->length) {
            continue;
        }
        if (g->running) {
            t = g->level && g->edge != NEVER ? g->edge : g->end;
        } else if (g->target != NEVER) {
            t = cpts_tick_for(s, g->target);
        } else {
            continue;
        }
        best = MIN(best, t);
    }
    return best;
}

static void cpts_schedule(TIK3CptsState *s)
{
    uint64_t t = cpts_next_tick(s);

    if (t == NEVER) {
        timer_del(s->timer);
    } else {
        timer_mod(s->timer, cpts_tick_ns(s, t));
    }
}

/* Catch up to now, then: counter c0 = its value now, t0 = now. */
static uint64_t cpts_rebase(TIK3CptsState *s)
{
    uint64_t now = cpts_tick(s);

    cpts_run(s, now);
    s->c0 = cpts_en(s) ? cpts_visible(s, cpts_value_at(s, now)) : 0;
    s->t0 = now;
    return s->c0;
}

static void cpts_timer_cb(void *opaque)
{
    TIK3CptsState *s = opaque;

    cpts_run(s, cpts_tick(s));
    cpts_schedule(s);
}

/* ---- the HW push inputs ---- */

static void cpts_hw_push(void *opaque, int n, int level)
{
    TIK3CptsState *s = opaque;
    uint32_t bit = 1u << n;
    bool rise = level && !(s->hw_level & bit);

    s->hw_level = level ? s->hw_level | bit : s->hw_level & ~bit;
    if (rise && (s->control & (1u << (CTL_HW_PUSH_SHIFT + n)))) {
        cpts_run(s, cpts_tick(s));
        cpts_push(s, TI_K3_CPTS_EV_HW, n + 1, 0, 0, ti_k3_cpts_now(s));
        cpts_schedule(s);
    }
}

/* ---- registers ---- */

static uint32_t *cpts_gen_reg(TIK3CptsState *s, hwaddr off, unsigned *idx)
{
    unsigned i, r;

    if (off >= R_GENF_BASE && off < R_GENF_BASE + s->num_genf * GEN_STRIDE) {
        i = (off - R_GENF_BASE) / GEN_STRIDE;
        r = (off - R_GENF_BASE) % GEN_STRIDE;
    } else if (off >= R_ESTF_BASE &&
               off < R_ESTF_BASE + s->num_estf * GEN_STRIDE) {
        i = TI_K3_CPTS_GENF_MAX + (off - R_ESTF_BASE) / GEN_STRIDE;
        r = (off - R_ESTF_BASE) % GEN_STRIDE;
    } else {
        return NULL;
    }
    *idx = i;
    switch (r) {
    case 0x00: return &s->gen[i].comp_lo;
    case 0x04: return &s->gen[i].comp_hi;
    case 0x08: return &s->gen[i].control;
    case 0x0c: return &s->gen[i].length;
    case 0x10: return &s->gen[i].ppm_lo;
    case 0x14: return &s->gen[i].ppm_hi;
    case 0x18: return &s->gen[i].nudge;
    }
    return NULL;
}

bool ti_k3_cpts_reg_read(TIK3CptsState *s, hwaddr off, uint64_t *val)
{
    uint32_t *g;
    unsigned i;

    cpts_run(s, cpts_tick(s));
    switch (off) {
    case R_IDVER:
        *val = s->idver;
        return true;
    case R_CONTROL:
        *val = s->control;
        return true;
    case R_RFTCLK_SEL:
        *val = s->rftclk_sel;
        return true;
    case R_TS_PUSH:
    case R_TS_LOAD_EN:
    case R_EVENT_POP:
        *val = 0;
        return true;
    case R_TS_LOAD_VAL:
        *val = s->load_lo;
        return true;
    case R_TS_LOAD_HIGH_VAL:
        *val = s->load_hi;
        return true;
    case R_TS_COMP_VAL:
        *val = s->comp_lo;
        return true;
    case R_TS_COMP_HIGH_VAL:
        *val = s->comp_hi;
        return true;
    case R_TS_COMP_LEN:
        *val = s->comp_len;
        return true;
    case R_TS_COMP_NUDGE:
        *val = s->comp_nudge;
        return true;
    case R_INTSTAT_RAW:
        *val = s->fifo_num || s->int_test_raw;
        return true;
    case R_INTSTAT_MASKED:
        *val = (s->fifo_num || s->int_test_raw) && (s->int_enable & 1);
        return true;
    case R_INT_ENABLE:
        *val = s->int_enable;
        return true;
    case R_EVENT_0:
    case R_EVENT_1:
    case R_EVENT_2:
    case R_EVENT_3:
        *val = s->fifo_num ? s->fifo[0].ev[(off - R_EVENT_0) / 4] : 0;
        return true;
    case R_TS_ADD_VAL:
        *val = s->add_val;
        return true;
    case R_TS_PPM_LOW_VAL:
        *val = s->ppm_lo;
        return true;
    case R_TS_PPM_HIGH_VAL:
        *val = s->ppm_hi;
        return true;
    case R_TS_NUDGE_VAL:
        *val = s->nudge;
        return true;
    case R_TS_CONFIG:
        if (s->ts_config) {
            *val = s->ts_config;
            return true;
        }
        return false;
    }
    g = cpts_gen_reg(s, off, &i);
    if (g) {
        *val = *g;
        return true;
    }
    return false;
}

static void cpts_apply_nudge(TIK3CptsState *s)
{
    if ((s->nudge & 0xff) && cpts_en(s) && cpts_mode64(s)) {
        s->c0 += (int64_t)(int8_t)s->nudge;
        s->nudge = 0;
    }
}

/* HW-VERIFY(cpts): LENGTH = 0 stops a generator with its output held at the level it had, or driven inactive when CONTROL TS_GENF_CLR_EN (bit 17, NAVSS and CPSW9G CPTS) is set; a COMP or first non-zero LENGTH write re-arms it from the compare value; TI: sheets 71/166 TS_GENF_CLR_EN: a clear enable for GENF and ESTF (the name only), 11.1.2.8 asks for LENGTH 0 while the compare value and the rest of the set-up are written; check: main_cpts 0x310D0000: run GENF0 at 1 Hz, write LENGTH 0xEC = 0 while the output is high, read the pin (SYNC0_OUT through TIMESYNC_INTRTR0) with CONTROL bit 17 clear and set */
static void cpts_gen_write(TIK3CptsState *s, unsigned i, uint32_t *reg,
                           uint32_t val)
{
    TIK3CptsGen *g = &s->gen[i];
    uint64_t cur = cpts_rebase(s);
    uint32_t old_len = g->length;

    if (reg == &g->control) {
        val &= GEN_PPM_DIR | GEN_POLARITY_INV;
    } else if (reg == &g->ppm_hi) {
        val &= 0x3ff;
    } else if (reg == &g->nudge) {
        val &= 0xff;
    }
    *reg = val;
    if (reg == &g->ppm_lo || reg == &g->ppm_hi) {
        g->ppm_base = s->t0;
    }
    if (reg == &g->length && !val) {
        g->running = false;
        if (s->genf_clr && (s->control & CTL_GENF_CLR_EN)) {
            g->level = false;
        }
    } else if ((reg == &g->length && !old_len) ||
               reg == &g->comp_lo || reg == &g->comp_hi) {
        g->running = false;
        cpts_estf_stop(s, i);
    }
    cpts_gen_arm(s, i, cur);
    cpts_set_gen_out(s, i);
}

/* HW-VERIFY(cpts): with CONTROL INT_TEST (bit 1) set a write to INTSTAT_RAW bit 0 sets or clears TS_PEND_RAW without an event in the FIFO, and clearing INT_TEST clears that test bit; TI: sheets 70/71/166 CONTROL INT_TEST "Interrupt Test" and INTSTAT_RAW TS_PEND_RAW R/W, no text in 11.1 or 12.2.2.3.7; check: CPSW0 CPTS 0x0C03D000: CONTROL 0x04 = 0x7, INT_ENABLE 0x28 = 1, write INTSTAT_RAW 0x20 = 1, read 0x20 and 0x24 and see GIC INTID 48 (SPI 16, CPSW0 EVNT_PEND) pending; then CONTROL = 0x5 and read 0x20 again */
/* HW-VERIFY(cpts): CONTROL SEQUENCE_EN (bit 4) changes nothing (stored only); TI: sheets 70/71/166 "Sequence Enable", the name only, no text in 11.1 or 12.2.2.3.7; check: CPSW0 CPTS 0x0C03D000 CONTROL 0x04 = 0x31, push (TS_PUSH 0x0C = 1) twice and compare EVENT_0-3 (0x34-0x40) with the same pushes at CONTROL = 0x21 */
/* HW-VERIFY(cpts): NAVSS0_CPTS_0 CPTS_RFTCLK_SEL_REG (0x310D0008, main_cpts) only stores its bits 4:0 and the counter runs from the RCLK that CTRL_MMR NAVSS_CLKSEL CPTS_CLKSEL (0x00108098 bits 3:0, the clock engine's TISCI 282/0) selects, whatever RFTCLK_SEL holds: on this SoC the "REFCLK_SEL to RCLK mux" output of TRM 11.1.2.1 Figure 11-1 goes to no mux; TI: TRM SPRUJ52E 11.1.2.1 (RFTCLK_SEL drives the RCLK mux), 11.1.2.2 step 3 (write it with the desired reference clock), sheet 166 RFTCLK_SEL R/W reset 0, sheet 76 NAVSS_CLKSEL CPTS_CLKSEL; TI's k3-j784s4-main.dtsi cpts@310d0000 has no refclk-mux node; nothing ties the two together; check: Linux on the EVM: phc_ctl on the main CPTS PHC (am65-cpts, /dev/ptpN for 310d0000) "cmp" twice 10 s apart, then devmem2 0x310D0008 w 1 and repeat: an unchanged rate means the model is right (write 0 back) */
/* HW-VERIFY(cpts): CPSW_CPTS_RFTCLK_SEL_REG (CPTS + 08h: CPSW9G 0x0C03D008, MCU_CPSW0 0x4603D008) only stores its bits 4:0: the CPTS counter runs from the reference clock the CTRL_MMR selects (CPSW_CLKSEL at 0x00108090 for CPSW9G, MCU_ENET_CLKSEL CPTS_CLKSEL bits 11:8 at 0x40F08050 for MCU_CPSW0) whatever RFTCLK_SEL holds; TI: sheets 70/71 give RFTCLK_SEL as bits 4:0 R/W reset 0 and sheet 76 gives MCU_ENET_CLKSEL CPTS_CLKSEL; what the CPTS's own select does on this SoC was not established in this pass; check: Linux on the EVM with the MCU CPSW2G interface up (CPTS enabled): run phc_ctl /dev/ptp0 cmp twice 10 s apart and note the drift of the PHC against the system clock, then devmem2 0x4603D008 w 1 and repeat: the same PHC rate means the model is right, a changed or stopped PHC means RFTCLK_SEL acts (write 0 back with devmem2 0x4603D008 w 0) */
bool ti_k3_cpts_reg_write(TIK3CptsState *s, hwaddr off, uint32_t val)
{
    uint32_t *g, old;
    unsigned i;
    uint64_t cur;

    switch (off) {
    case R_IDVER:
    case R_INTSTAT_MASKED:
    case R_TS_CONFIG:
    case R_EVENT_0:
    case R_EVENT_1:
    case R_EVENT_2:
    case R_EVENT_3:
        return true;            /* read-only */
    case R_CONTROL:
        cpts_rebase(s);
        old = s->control;
        s->control = val & (s->genf_clr ? 0xf003ffff : 0xf000ffff);
        if (!(old & CTL_CPTS_EN) && cpts_en(s)) {
            s->c0 = 0;          /* starts from 0 (TRM 11.1.2.3/4) */
            s->comp_state = 0;
            s->sync_edge = NEVER;
            for (i = 0; i < TI_K3_CPTS_GEN_MAX; i++) {
                s->gen[i].running = false;
            }
        }
        if (!cpts_mode64(s)) {
            s->c0 = (uint32_t)s->c0;
            if (s->add_val & 7) {
                qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-cpts: TS_ADD_VAL %u "
                              "in 32-bit mode (the TRM wants 0)\n",
                              s->add_val & 7);
            }
        }
        if ((s->control & ~old) & CTL_SEQUENCE_EN) {
            qemu_log_mask(LOG_UNIMP, "ti-k3-cpts: CONTROL SEQUENCE_EN set: "
                          "TI's documents give only its name (stored "
                          "only)\n");
        }
        if (!(s->control & CTL_INT_TEST)) {
            s->int_test_raw = false;
        }
        if ((old ^ s->control) >> CTL_SYNC_SEL_SHIFT) {
            s->sync_level = false;
            s->sync_edge = NEVER;
            qemu_set_irq(s->out_sync, 0);
        }
        cpts_apply_nudge(s);
        cpts_rearm(s, s->c0);
        cpts_set_comp_out(s);
        cpts_update_irq(s);
        break;
    case R_RFTCLK_SEL:
        if ((val & 0x1f) != s->rftclk_sel) {
            qemu_log_mask(LOG_UNIMP, "ti-k3-cpts: RFTCLK_SEL %u stored: "
                          "the RCLK mux is the CTRL_MMR's CPTS_CLKSEL (the "
                          "rate stays the SoC's)\n", val & 0x1f);
        }
        s->rftclk_sel = val & 0x1f;
        return true;
    case R_TS_PUSH:
        if (val & 1) {
            cpts_run(s, cpts_tick(s));
            cpts_push(s, TI_K3_CPTS_EV_PUSH, 0, 0, 0, ti_k3_cpts_now(s));
        }
        break;
    case R_TS_LOAD_VAL:
        s->load_lo = val;
        return true;
    case R_TS_LOAD_HIGH_VAL:
        s->load_hi = val;
        return true;
    case R_TS_LOAD_EN:
        if ((val & 1) && cpts_en(s)) {
            cpts_rebase(s);
            s->c0 = cpts_mode64(s) ?
                    ((uint64_t)s->load_hi << 32 | s->load_lo) : s->load_lo;
            cpts_rearm(s, s->c0);
        }
        break;
    case R_TS_COMP_VAL:
    case R_TS_COMP_HIGH_VAL:
    case R_TS_COMP_LEN:
        cur = cpts_rebase(s);
        if (off == R_TS_COMP_VAL) {
            s->comp_lo = val;
        } else if (off == R_TS_COMP_HIGH_VAL) {
            s->comp_hi = val;
        } else {
            s->comp_len = val;
        }
        if (off != R_TS_COMP_LEN || !val) {
            s->comp_state = 0;  /* a new value re-arms; length 0 stops */
        }
        if (s->comp_state == 0 && s->comp_level) {
            s->comp_level = false;
            cpts_set_comp_out(s);
        }
        cpts_comp_arm(s, cur);
        break;
    case R_TS_COMP_NUDGE:
        s->comp_nudge = val & 0xff;
        return true;
    case R_INTSTAT_RAW:
        if (s->control & CTL_INT_TEST) {
            s->int_test_raw = val & 1;
            cpts_update_irq(s);
        }
        return true;
    case R_INT_ENABLE:
        s->int_enable = val & 1;
        cpts_update_irq(s);
        return true;
    case R_EVENT_POP:
        if ((val & 1) && s->fifo_num) {
            s->fifo_num--;
            memmove(&s->fifo[0], &s->fifo[1],
                    s->fifo_num * sizeof(s->fifo[0]));
            cpts_update_irq(s);
        }
        return true;
    case R_TS_ADD_VAL:
        /* HW-VERIFY(cpts): a non-zero TS_ADD_VAL in 32-bit mode still adds TS_ADD_VAL + 1 per RCLK (logged as a guest error); TI: 11.1.2.3 "The TS_INC_VAL[2:0] value must be zero in 32-bit mode" (the field is TS_ADD_VAL on sheet 166), silent on what a non-zero value does; check: main_cpts 0x310D0000: CONTROL 0x04 = 0x1 (32-bit), TS_ADD_VAL 0x4C = 3, two TS_PUSH 0x0C 1 ms apart: EVENT_0 differs by 1000000 (4 per RCLK at 250 MHz) or by 250000 (the value ignored) */
        cpts_rebase(s);
        s->add_val = val & 7;
        if (s->add_val && cpts_en(s) && !cpts_mode64(s)) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-cpts: TS_ADD_VAL %u in "
                          "32-bit mode (the TRM wants 0)\n", s->add_val);
        }
        cpts_rearm(s, s->c0);
        break;
    case R_TS_PPM_LOW_VAL:
    case R_TS_PPM_HIGH_VAL:
        cpts_rebase(s);
        if (off == R_TS_PPM_LOW_VAL) {
            s->ppm_lo = val;
        } else {
            s->ppm_hi = val & 0x3ff;
        }
        cpts_rearm(s, s->c0);
        break;
    case R_TS_NUDGE_VAL:
        cpts_rebase(s);
        s->nudge = val & 0xff;
        cpts_apply_nudge(s);
        cpts_rearm(s, s->c0);
        break;
    default:
        g = cpts_gen_reg(s, off, &i);
        if (!g) {
            return false;
        }
        cpts_gen_write(s, i, g, val);
        break;
    }
    cpts_schedule(s);
    return true;
}

static uint64_t cpts_mmio_read(void *opaque, hwaddr off, unsigned size)
{
    uint64_t val = 0;

    if (!ti_k3_cpts_reg_read(opaque, off, &val)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-cpts: read of reserved "
                      "offset 0x%" HWADDR_PRIx "\n", off);
    }
    return val;
}

static void cpts_mmio_write(void *opaque, hwaddr off, uint64_t val,
                            unsigned size)
{
    if (!ti_k3_cpts_reg_write(opaque, off, val)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-cpts: write of reserved "
                      "offset 0x%" HWADDR_PRIx "\n", off);
    }
}

static const MemoryRegionOps cpts_ops = {
    .read = cpts_mmio_read,
    .write = cpts_mmio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    /*
     * 8-byte reads and writes are split in two 32-bit accesses: TI's
     * Linux 11.02.18 am65_cpts_suspend() copies GENF/ESTF with
     * memcpy_fromio (as hw/net/ti-k3-cpsw.c's window, branch
     * j784s4-w3-sleep 42b858316e).
     */
    .valid.min_access_size = 4,
    .valid.max_access_size = 8,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

/* ---- the RCLK ---- */

static uint64_t cpts_rate(TIK3CptsState *s)
{
    uint64_t hz = clock_has_source(s->rclk) ? clock_get_hz(s->rclk) : 0;

    return hz ? hz : MAX(s->rclk_hz, 1);
}

static void cpts_clk_update(void *opaque, ClockEvent event)
{
    TIK3CptsState *s = opaque;

    if (event == ClockPreUpdate) {
        cpts_rebase(s);
        s->tick_base = cpts_tick(s);
        s->ns_base = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    } else {
        s->hz = cpts_rate(s);
        cpts_schedule(s);
    }
}

/* ---- QOM ---- */

static void ti_k3_cpts_reset_hold(Object *obj, ResetType type)
{
    TIK3CptsState *s = TI_K3_CPTS(obj);

    s->control = CTL_RESET;
    s->rftclk_sel = 0;
    s->load_lo = s->load_hi = 0;
    s->comp_lo = s->comp_hi = s->comp_len = s->comp_nudge = 0;
    s->int_enable = 0;
    s->add_val = 0;
    s->ppm_lo = s->ppm_hi = 0;
    s->nudge = 0;
    s->int_test_raw = false;
    s->hz = cpts_rate(s);
    s->ns_base = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    s->tick_base = 0;
    s->t0 = 0;
    s->c0 = 0;
    s->comp_state = 0;
    s->comp_level = false;
    s->comp_target = NEVER;
    s->comp_edge = 0;
    s->comp_stamp = 0;
    s->sync_level = false;
    s->sync_edge = NEVER;
    s->sync_next = false;
    memset(s->gen, 0, sizeof(s->gen));
    s->estf_on = 0;
    for (unsigned i = 0; i < TI_K3_CPTS_GEN_MAX; i++) {
        s->gen[i].target = NEVER;
    }
    s->fifo_num = 0;
    timer_del(s->timer);
}

static void ti_k3_cpts_reset_exit(Object *obj, ResetType type)
{
    TIK3CptsState *s = TI_K3_CPTS(obj);

    qemu_set_irq(s->irq, 0);
    cpts_set_comp_out(s);
    qemu_set_irq(s->out_sync, 0);
    for (unsigned i = 0; i < TI_K3_CPTS_GEN_MAX; i++) {
        if (cpts_gen_exists(s, i)) {
            cpts_set_gen_out(s, i);
        }
    }
}

static void ti_k3_cpts_init(Object *obj)
{
    TIK3CptsState *s = TI_K3_CPTS(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &cpts_ops, s, "ti-k3-cpts",
                          TI_K3_CPTS_SIZE);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->irq);
    s->rclk = qdev_init_clock_in(DEVICE(obj), "rclk", cpts_clk_update, s,
                                 ClockPreUpdate | ClockUpdate);
    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, cpts_timer_cb, s);
}

static void ti_k3_cpts_realize(DeviceState *dev, Error **errp)
{
    TIK3CptsState *s = TI_K3_CPTS(dev);

    if (!s->fifo_depth || s->fifo_depth > TI_K3_CPTS_FIFO_MAX) {
        error_setg(errp, "ti-k3-cpts: fifo-depth must be 1..%u",
                   TI_K3_CPTS_FIFO_MAX);
        return;
    }
    if (s->num_genf > TI_K3_CPTS_GENF_MAX ||
        s->num_estf > TI_K3_CPTS_ESTF_MAX) {
        error_setg(errp, "ti-k3-cpts: at most %u GENF and %u ESTF",
                   TI_K3_CPTS_GENF_MAX, TI_K3_CPTS_ESTF_MAX);
        return;
    }
    qdev_init_gpio_in_named(dev, cpts_hw_push, "hw-ts-push",
                            TI_K3_CPTS_HW_PUSH);
    qdev_init_gpio_out_named(dev, s->out_genf, "genf", s->num_genf);
    qdev_init_gpio_out_named(dev, s->out_estf, "estf", s->num_estf);
    qdev_init_gpio_out_named(dev, &s->out_comp, "ts-comp", 1);
    qdev_init_gpio_out_named(dev, &s->out_sync, "ts-sync", 1);
    s->hz = cpts_rate(s);
}

static int ti_k3_cpts_post_load(void *opaque, int version_id)
{
    TIK3CptsState *s = opaque;

    if (s->fifo_num > s->fifo_depth || !s->hz) {
        return -EINVAL;
    }
    cpts_schedule(s);
    return 0;
}

static const VMStateDescription vmstate_ti_k3_cpts_event = {
    .name = "ti-k3-cpts/event",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(ev, TIK3CptsEvent, 4),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_k3_cpts_gen = {
    .name = "ti-k3-cpts/gen",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(comp_lo, TIK3CptsGen),
        VMSTATE_UINT32(comp_hi, TIK3CptsGen),
        VMSTATE_UINT32(control, TIK3CptsGen),
        VMSTATE_UINT32(length, TIK3CptsGen),
        VMSTATE_UINT32(ppm_lo, TIK3CptsGen),
        VMSTATE_UINT32(ppm_hi, TIK3CptsGen),
        VMSTATE_UINT32(nudge, TIK3CptsGen),
        VMSTATE_BOOL(running, TIK3CptsGen),
        VMSTATE_BOOL(level, TIK3CptsGen),
        VMSTATE_UINT64(edge, TIK3CptsGen),
        VMSTATE_UINT64(end, TIK3CptsGen),
        VMSTATE_UINT64(target, TIK3CptsGen),
        VMSTATE_UINT64(ppm_base, TIK3CptsGen),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_k3_cpts = {
    .name = "ti-k3-cpts",
    .version_id = 3,
    .minimum_version_id = 3,
    .post_load = ti_k3_cpts_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(control, TIK3CptsState),
        VMSTATE_UINT32(rftclk_sel, TIK3CptsState),
        VMSTATE_UINT32(load_lo, TIK3CptsState),
        VMSTATE_UINT32(load_hi, TIK3CptsState),
        VMSTATE_UINT32(comp_lo, TIK3CptsState),
        VMSTATE_UINT32(comp_hi, TIK3CptsState),
        VMSTATE_UINT32(comp_len, TIK3CptsState),
        VMSTATE_UINT32(comp_nudge, TIK3CptsState),
        VMSTATE_UINT32(int_enable, TIK3CptsState),
        VMSTATE_UINT32(add_val, TIK3CptsState),
        VMSTATE_UINT32(ppm_lo, TIK3CptsState),
        VMSTATE_UINT32(ppm_hi, TIK3CptsState),
        VMSTATE_UINT32(nudge, TIK3CptsState),
        VMSTATE_BOOL(int_test_raw, TIK3CptsState),
        VMSTATE_UINT32(hw_level, TIK3CptsState),
        VMSTATE_UINT64(hz, TIK3CptsState),
        VMSTATE_INT64(ns_base, TIK3CptsState),
        VMSTATE_UINT64(tick_base, TIK3CptsState),
        VMSTATE_UINT64(t0, TIK3CptsState),
        VMSTATE_UINT64(c0, TIK3CptsState),
        VMSTATE_UINT32(comp_state, TIK3CptsState),
        VMSTATE_BOOL(comp_level, TIK3CptsState),
        VMSTATE_UINT64(comp_target, TIK3CptsState),
        VMSTATE_UINT64(comp_edge, TIK3CptsState),
        VMSTATE_UINT64(comp_stamp, TIK3CptsState),
        VMSTATE_BOOL(sync_level, TIK3CptsState),
        VMSTATE_UINT64(sync_edge, TIK3CptsState),
        VMSTATE_BOOL(sync_next, TIK3CptsState),
        VMSTATE_UINT32(estf_on, TIK3CptsState),
        VMSTATE_STRUCT_ARRAY(gen, TIK3CptsState, TI_K3_CPTS_GEN_MAX, 1,
                             vmstate_ti_k3_cpts_gen, TIK3CptsGen),
        VMSTATE_UINT32(fifo_num, TIK3CptsState),
        VMSTATE_STRUCT_ARRAY(fifo, TIK3CptsState, TI_K3_CPTS_FIFO_MAX, 1,
                             vmstate_ti_k3_cpts_event, TIK3CptsEvent),
        VMSTATE_TIMER_PTR(timer, TIK3CptsState),
        VMSTATE_END_OF_LIST()
    },
};

static const Property ti_k3_cpts_props[] = {
    DEFINE_PROP_UINT32("idver", TIK3CptsState, idver, 0x4e8a010c),
    DEFINE_PROP_UINT32("ts-config", TIK3CptsState, ts_config, 0),
    DEFINE_PROP_UINT32("num-genf", TIK3CptsState, num_genf, 2),
    DEFINE_PROP_UINT32("num-estf", TIK3CptsState, num_estf, 1),
    DEFINE_PROP_UINT32("fifo-depth", TIK3CptsState, fifo_depth, 16),
    DEFINE_PROP_BOOL("genf-clr", TIK3CptsState, genf_clr, false),
    DEFINE_PROP_UINT64("rclk-hz", TIK3CptsState, rclk_hz, 250000000),
};

static void ti_k3_cpts_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "TI K3 CPTS time sync";
    dc->realize = ti_k3_cpts_realize;
    dc->vmsd = &vmstate_ti_k3_cpts;
    device_class_set_props(dc, ti_k3_cpts_props);
    rc->phases.hold = ti_k3_cpts_reset_hold;
    rc->phases.exit = ti_k3_cpts_reset_exit;
}

static const TypeInfo ti_k3_cpts_types[] = {
    {
        .name = TYPE_TI_K3_CPTS,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3CptsState),
        .instance_init = ti_k3_cpts_init,
        .class_init = ti_k3_cpts_class_init,
    },
};

DEFINE_TYPES(ti_k3_cpts_types)
