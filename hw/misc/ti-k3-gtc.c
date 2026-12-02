/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Copyright (c) 2026 CMBLU Energy AG
 * Author: Wadim Mueller <wafgo01@gmail.com>
 *
 * TI K3 Global Timebase Counter (GTC).
 *
 * The GTC is the SoC's ARMv8 system counter (TRM SPRUJ52E 12.9.1): a
 * 64-bit up counter, disabled at power-up, whose value the A72s' generic
 * timers count on (A72SS CNTVALUEB, TRM 6.2.2.7). Four 4 KiB frames
 * (12.9.1.2.5; TI's register workbook 20250808 sheet 129,
 * GTC0): GTC_CFG0 peripheral MMRs (PID, GTC_PID, PUSHEVT),
 * GTC_CFG1 counter control (CNTCR, CNTSR, CNTCV_LO/HI, CNTFID0, CNTFID1),
 * GTC_CFG2 counter status (CNTCVS_LO/HI, read-only) and GTC_CFG3 timer
 * control (CNTTIDR: no memory-mapped timers). mmio 0 is CFG1 (the one
 * frame the AM64x maps), 1 CFG0, 2 CFG2, 3 CFG3.
 *
 * Reset: the "cntcr" and "cntfid0" properties (TI's reset is 0 and 0, the
 * counter off, TRM 12.9.1.1.1 "Disabled at power-up"; a SoC whose boot
 * path stands in for TI's R5 SPL passes what that SPL leaves; the AM64x
 * defaults are 1 and 200 MHz). The count resets to 0. A reset announced
 * by ti_k3_gtc_next_reset_warm() (the J784S4's MCU_RESETz-class warm
 * resets: TRM SPRUJ52E 5.3.7.3 step 1i lists the GTC among the blocks
 * MCU_RESETz does not reset) leaves every register and the count as they
 * are: the counter runs on through it.
 *
 * The count (only with "counter-hz" set): GTC_CLK edges since the counter
 * was last started, loaded or changed rate, plus the count then. GTC_CLK
 * is the "clk" input when connected (the J784S4: the DMSC's clock 61/0,
 * which follows CTRLMMR_GTC_CLKSEL and the PLLs, TRM 12.9.1.2.2), else
 * "counter-hz". A rate change counts on from the count so far; 0 Hz holds
 * it. CNTCR.EN clear holds the value, a CNTCV write while disabled loads
 * it, EN set counts on from it (12.9.1.2.2); a CNTCV write while enabled
 * is ignored (guest error). ti_k3_gtc_count() and ti_k3_gtc_count_to_ns()
 * give the count to the CPUs, which the SoC connects (the A72s' CNTPCT
 * then follow EN, a CNTCV load and GTC_CLK); listeners hear of every
 * stop, start, load and rate change.
 *
 * The push event (TRM 12.9.1.2.4, Table 12-486 GTC_GTC_PUSH_EVENT_0;
 * sheet 129 GTC_PUSHEVT): GPIO output TI_K3_GTC_PUSH_EVENT is bit
 * PUSHEVT (5:0) of the count, as a level: high for 2^n GTC_CLK edges in
 * every 2^(n+1), so its rising edges (a CPTS hardware push, an INTA
 * LEVI) come at count 2^n mod 2^(n+1). A timer fires at each toggle;
 * a stop, start, load, rate change, PUSHEVT write or reset sets the
 * level from the count at once (a load or a new select can toggle it),
 * and the output holds while the count holds. Not modelled: a selected
 * bit that holds each level for less than TI_K3_GTC_PUSH_MIN_NS of
 * QEMU's virtual time while counting (bit 7 and below at 200 or 250
 * MHz, PUSHEVT's reset value 0 among them: 100 MHz at 200 MHz) keeps
 * the output low (LOG_UNIMP once per such bit): a timer per GTC_CLK
 * edge would stall the VM, and TRM 11.1.2.9.4 means hardware pushes to
 * be rare (the CPTS event FIFO would overrun).
 *
 * Not modelled: CNTFID0's
 * value has no effect on the rate (as on the chip: the rate is GTC_CLK,
 * the CNTFID0 register only tells software; a value other than GTC_CLK's
 * rate warns, once per value). HDBG is stored; QEMU's virtual clock
 * stops whenever the VM is stopped, so the count halts on a debug stop
 * whatever HDBG says, and CNTSR.DBGH reads 0.
 *
 * Accesses: byte and half-word accesses act on the containing 32-bit
 * register; a 64-bit read of CNTCV or CNTCVS returns the count in one
 * access, other 64-bit accesses act as two 32-bit ones, low word first
 * (the sheet gives 32-bit registers only: a choice). Writes to read-only
 * registers are ignored (guest error); offsets the sheet does not list
 * read 0 (LOG_UNIMP). With "counter-hz" 0 (the AM64x) CNTCV, CNTCVS and
 * the other new registers stay unimplemented as before.
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/error-report.h"
#include "qemu/timer.h"
#include "qemu/host-utils.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-clock.h"
#include "migration/vmstate.h"
#include "hw/misc/ti-k3-gtc.h"

#define TI_K3_GTC_CFG0_SIZE  0x400     /* TRM Table 2-1: 1 KB */
#define TI_K3_GTC_SIZE       0x4000    /* CFG1-3: 16 KB each */

/* GTC_CFG0 */
#define GTC_PID              0x000
#define GTC_GTC_PID          0x004
#define GTC_PUSHEVT          0x008
#define GTC_PID_VAL          0x61800209u
#define GTC_GTC_PID_VAL      0x661a0000u
#define GTC_PUSHEVT_MASK     0x3fu
/* the shortest level the push event output is driven for (see above) */
#define TI_K3_GTC_PUSH_MIN_NS  1000
/* GTC_CFG1 */
#define GTC_CNTCR            0x000   /* bit 0 EN, bit 1 HDBG, 31:8 FCREQ */
#define GTC_CNTSR            0x004
#define GTC_CNTCV_LO         0x008
#define GTC_CNTCV_HI         0x00c
#define GTC_CNTFID0          0x020
#define GTC_CNTFID1          0x024
#define GTC_CNTCR_EN         (1U << 0)
#define GTC_CNTCR_RW         0x3u
/* GTC_CFG2 */
#define GTC_CNTCVS_LO        0x000
#define GTC_CNTCVS_HI        0x004
/* GTC_CFG3 */
#define GTC_CNTTIDR          0x008

enum { GTC_FRAME_CFG0, GTC_FRAME_CFG1, GTC_FRAME_CFG2, GTC_FRAME_CFG3 };

/*
 * The count's rate: GTC_CLK when the "clk" input is connected (0 Hz, a
 * source without a rate, holds the count), else "counter-hz".
 */
static uint64_t ti_k3_gtc_hz(TIK3GtcState *s)
{
    if (clock_has_source(s->clk)) {
        return clock_get_hz(s->clk);
    }
    return s->counter_hz;
}

static bool ti_k3_gtc_enabled(TIK3GtcState *s)
{
    return s->cntcr & GTC_CNTCR_EN;
}

/* GTC_CLK edges since base_ns at the current rate */
static uint64_t ti_k3_gtc_elapsed(TIK3GtcState *s, int64_t now)
{
    return now > s->base_ns ?
           muldiv64(now - s->base_ns, ti_k3_gtc_hz(s), NANOSECONDS_PER_SECOND)
           : 0;
}

static uint64_t ti_k3_gtc_cntcv(TIK3GtcState *s)
{
    if (!ti_k3_gtc_enabled(s)) {
        return s->cntcv_held;
    }
    return s->cntcv_base +
           ti_k3_gtc_elapsed(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
}

/* Count on from now: before a rate change and when the counter starts. */
static void ti_k3_gtc_rebase(TIK3GtcState *s, uint64_t count)
{
    s->cntcv_base = count;
    s->base_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
}

uint64_t ti_k3_gtc_count(TIK3GtcState *s)
{
    return ti_k3_gtc_cntcv(s);
}

int64_t ti_k3_gtc_count_to_ns(TIK3GtcState *s, uint64_t count)
{
    uint64_t hz = ti_k3_gtc_hz(s);
    int64_t now_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint64_t delta, off;

    if (!ti_k3_gtc_enabled(s) || !hz) {
        return INT64_MAX;
    }
    if (count <= s->cntcv_base + ti_k3_gtc_elapsed(s, now_ns)) {
        return now_ns;
    }
    /* the first ns after base_ns at which the count reaches @count */
    delta = count - s->cntcv_base;
    if (delta / hz >= INT64_MAX / NANOSECONDS_PER_SECOND) {
        return INT64_MAX;
    }
    off = muldiv64(delta, NANOSECONDS_PER_SECOND, hz);
    if (muldiv64(off, hz, NANOSECONDS_PER_SECOND) < delta) {
        off++;
    }
    if (off > INT64_MAX - s->base_ns) {
        return INT64_MAX;
    }
    return s->base_ns + off;
}

void ti_k3_gtc_add_listener(TIK3GtcState *s, Notifier *n)
{
    notifier_list_add(&s->count_changed, n);
}

/* the next reset leaves the GTC alone (a warm reset of the SoC) */
void ti_k3_gtc_next_reset_warm(TIK3GtcState *s)
{
    s->warm_next = true;
}

/* the next reset is a power-on after all (MCU_PORz): it resets the GTC */
void ti_k3_gtc_next_reset_cold(TIK3GtcState *s)
{
    s->warm_next = false;
}

/*
 * The push event: bit PUSHEVT of the count (TRM 12.9.1.2.4).
 */
/* HW-VERIFY(a72): the GTC push event (GTC_GTC_PUSH_EVENT_0, into TIMESYNC_INTRTR0 IN_1) is the level of the count bit PUSHEVT selects, high for 2^n GTC_CLK cycles out of every 2^(n+1), rising when the count reaches 2^n mod 2^(n+1); TI: TRM 12.9.1.2.4 (one counter bit through a 64:1 mux, events at up to half GTC_CLK) and sheet 129 (PUSHEVT picks the counter bit driven on push_evt), but Table 12-486 types the output Pulse, with no width; for a level: Table 11-3 (TIMESYNC_INTRTR0 inputs are Level) and 11.1.2.9.4 (a CPTS hardware push input must stay asserted for 10 or more RCLK periods, longer than one GTC_CLK cycle); check: PUSHEVT = 19 (0x00A80008), route TIMESYNC_INTRTR0 IN_1 to MCU_CPSW0 CPTS HW3 (MUXCNTL_24 at 0x00A40064 = 0x10001), enable the CPTS and HW3_TS_PUSH_EN, then pop two HW push events: 2^20 GTC_CLK cycles (5.24288 ms at 200 MHz) apart means a rising edge per period (the model); then route IN_1 to the SYNC0_OUT pin too (MUXCNTL_34 at 0x00A4008C = 0x10001, the pin muxed to SYNC0_OUT) and scope its high time: 2.62144 ms is a level (the model), a few ns a pulse */
static bool ti_k3_gtc_push_bit(TIK3GtcState *s, uint64_t count)
{
    return (count >> s->pushevt) & 1;
}

/* the selected bit holds each level for less than TI_K3_GTC_PUSH_MIN_NS */
static bool ti_k3_gtc_push_too_fast(TIK3GtcState *s)
{
    uint64_t hz = ti_k3_gtc_hz(s);

    return hz && (1ULL << s->pushevt) <
                 muldiv64(TI_K3_GTC_PUSH_MIN_NS, hz, NANOSECONDS_PER_SECOND);
}

static void ti_k3_gtc_push_set(TIK3GtcState *s, bool level)
{
    if (s->push_level != level) {
        s->push_level = level;
        qemu_set_irq(s->push_out, level);
    }
}

/* time the toggle after count @from (none while the count holds) */
static void ti_k3_gtc_push_arm(TIK3GtcState *s, uint64_t from)
{
    unsigned n = s->pushevt;
    int64_t when;

    timer_del(s->push_timer);
    if ((from >> n) == (UINT64_MAX >> n)) {
        return;     /* the bit never toggles again: no 64-bit rollover */
    }
    s->push_next = ((from >> n) + 1) << n;
    when = ti_k3_gtc_count_to_ns(s, s->push_next);
    if (when != INT64_MAX) {
        timer_mod(s->push_timer, when);
    }
}

static void ti_k3_gtc_push_tick(void *opaque)
{
    TIK3GtcState *s = opaque;

    /* the level from push_next on, then the toggle after it */
    ti_k3_gtc_push_set(s, ti_k3_gtc_push_bit(s, s->push_next));
    ti_k3_gtc_push_arm(s, s->push_next);
}

/* the count, its rate or PUSHEVT changed: the level now, the next toggle */
static void ti_k3_gtc_push_update(TIK3GtcState *s)
{
    uint64_t count = ti_k3_gtc_cntcv(s);

    timer_del(s->push_timer);
    if (ti_k3_gtc_enabled(s) && ti_k3_gtc_push_too_fast(s)) {
        uint64_t hz = ti_k3_gtc_hz(s);

        if (s->warned_push_sel != s->pushevt + 1) {
            s->warned_push_sel = s->pushevt + 1;
            qemu_log_mask(LOG_UNIMP, "ti-k3-gtc: PUSHEVT %u: the bit "
                          "toggles every %" PRIu64 " ns at %" PRIu64 " Hz, "
                          "under %d ns: the push event output is held "
                          "low\n", s->pushevt,
                          muldiv64(1ULL << s->pushevt,
                                   NANOSECONDS_PER_SECOND, hz),
                          hz, TI_K3_GTC_PUSH_MIN_NS);
        }
        ti_k3_gtc_push_set(s, false);
        return;
    }
    /* HW-VERIFY(a72): the push event follows the count only: while CNTCR.EN is 0 it holds the level of the selected bit, and a CNTCV load while stopped or a PUSHEVT write sets it from the new count or bit at once (a rising edge into TIMESYNC_INTRTR0 if the bit goes 0 to 1); TI: silent (TRM 12.9.1.2.4 names only the mux, not when its output changes); check: from CCS over JTAG or from the MCU R5F with the A72s halted (CNTCR.EN = 0 stops every A72's CNTPCT, so U-Boot or Linux on the A72s would hang), route IN_1 to MCU_CPSW0 CPTS HW3 as for the push event above with HW3_TS_PUSH_EN set: clear CNTCR.EN (0x00A90000 = 2), wait 1 s: no HW push event; with EN still 0 and PUSHEVT 19, write CNTCV_LO (0x00A90008) = 0, then 0x00080000: one HW push event (the model) or none (the mux output only follows a counting counter); set EN again: events every 5.24288 ms; side effect: the A72s' timers jump with the load, so reset the board afterwards */
    ti_k3_gtc_push_set(s, ti_k3_gtc_push_bit(s, count));
    ti_k3_gtc_push_arm(s, count);
}

static void ti_k3_gtc_changed(TIK3GtcState *s)
{
    ti_k3_gtc_push_update(s);
    notifier_list_notify(&s->count_changed, s);
}

/* the 32-bit register at aligned offset @reg of @frame */
static uint32_t ti_k3_gtc_reg_read(TIK3GtcState *s, int frame, hwaddr reg,
                                   bool *ok)
{
    *ok = true;
    switch (frame) {
    case GTC_FRAME_CFG1:
        switch (reg) {
        case GTC_CNTCR:
            return s->cntcr;
        case GTC_CNTFID0:
            return s->cntfid0;
        case GTC_CNTCV_LO:
        case GTC_CNTCV_HI:
        case GTC_CNTSR:
        case GTC_CNTFID1:
            if (!s->counter_hz) {
                break;
            }
            if (reg == GTC_CNTCV_LO) {
                return ti_k3_gtc_cntcv(s);
            } else if (reg == GTC_CNTCV_HI) {
                return ti_k3_gtc_cntcv(s) >> 32;
            }
            return 0;   /* CNTSR (FCACK 0, DBGH 0), CNTFID1 (table end) */
        }
        break;
    case GTC_FRAME_CFG0:
        switch (reg) {
        case GTC_PID:
            return GTC_PID_VAL;
        case GTC_GTC_PID:
            return GTC_GTC_PID_VAL;
        case GTC_PUSHEVT:
            return s->pushevt;
        }
        break;
    case GTC_FRAME_CFG2:
        if (reg == GTC_CNTCVS_LO) {
            return ti_k3_gtc_cntcv(s);
        } else if (reg == GTC_CNTCVS_HI) {
            return ti_k3_gtc_cntcv(s) >> 32;
        }
        break;
    case GTC_FRAME_CFG3:
        if (reg == GTC_CNTTIDR) {
            return 0;   /* no memory-mapped timer frames */
        }
        break;
    }
    *ok = false;
    return 0;
}

static const char *const ti_k3_gtc_frame_name[] = {
    "GTC_CFG0", "GTC_CFG1", "GTC_CFG2", "GTC_CFG3",
};

static uint64_t ti_k3_gtc_frame_read(TIK3GtcState *s, int frame,
                                     hwaddr addr, unsigned size)
{
    unsigned shift = (addr & 3) * 8;
    bool ok;
    uint32_t v;

    if (size == 8) {
        /* CNTCV and CNTCVS in one read, no carry between the halves */
        if (s->counter_hz &&
            ((frame == GTC_FRAME_CFG1 && addr == GTC_CNTCV_LO) ||
             (frame == GTC_FRAME_CFG2 && addr == GTC_CNTCVS_LO))) {
            return ti_k3_gtc_cntcv(s);
        }
        return ti_k3_gtc_frame_read(s, frame, addr, 4) |
               ti_k3_gtc_frame_read(s, frame, addr + 4, 4) << 32;
    }
    v = ti_k3_gtc_reg_read(s, frame, addr & ~3, &ok);
    if (!ok) {
        qemu_log_mask(LOG_UNIMP, "ti-k3-gtc: %s: unimplemented read "
                      "@0x%" HWADDR_PRIx "\n", ti_k3_gtc_frame_name[frame],
                      addr);
        return 0;
    }
    return extract32(v, shift, MIN(size * 8, 32 - shift));
}

static void ti_k3_gtc_write_cntcr(TIK3GtcState *s, uint32_t val)
{
    bool was_on = ti_k3_gtc_enabled(s);

    if (val & ~GTC_CNTCR_RW) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-gtc: CNTCR 0x%x: FCREQ (31:8) "
                      "is read-only, ignored\n", val);
    }
    if (was_on && !(val & GTC_CNTCR_EN)) {
        /* hold the count where it stopped */
        s->cntcv_held = ti_k3_gtc_cntcv(s);
    }
    s->cntcr = val & GTC_CNTCR_RW;
    if (!was_on && (val & GTC_CNTCR_EN)) {
        /* count on from the held (or loaded) value */
        ti_k3_gtc_rebase(s, s->cntcv_held);
    }
    if (was_on != ti_k3_gtc_enabled(s)) {
        ti_k3_gtc_changed(s);
    }
}

static void ti_k3_gtc_write_cntcv(TIK3GtcState *s, hwaddr reg, uint32_t val)
{
    if (ti_k3_gtc_enabled(s)) {
        /* HW-VERIFY(a72): a write to GTC CNTCV_LO or CNTCV_HI while CNTCR.EN = 1 is ignored: the counter keeps counting from its own value; TI: silent (TRM 12.9.1.2.2 describes loading a value only while the counter is disabled; sheet 129 marks CNTCV R; what a write with EN = 1 does is not stated); check: in U-Boot on the EVM (EN is 1 there): `md.l 0x00A90008 2`, `mw.l 0x00A9000C 0x00001234`, `md.l 0x00A90008 2`: CNTCV_HI not 0x1234 and CNTCV_LO still advancing from the old value means the model is right; side effect if the write does load: the system counter jumps (timeouts fire), so reset the board afterwards */
        /* TRM SPRUJ52E 12.9.1.2.2: a value is loaded while disabled */
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-gtc: CNTCV write while "
                      "CNTCR.EN is set, ignored\n");
        return;
    }
    s->cntcv_held = deposit64(s->cntcv_held, reg == GTC_CNTCV_LO ? 0 : 32,
                              32, val);
    ti_k3_gtc_changed(s);
}

static void ti_k3_gtc_write_cntfid0(TIK3GtcState *s, uint32_t v)
{
    uint64_t hz = ti_k3_gtc_hz(s);

    if (!s->warned_fid) {
        s->warned_fid = true;
        qemu_log_mask(LOG_UNIMP, "ti-k3-gtc: CNTFID0 written: stored, "
                      "the counter's rate (GTC_CLK) does not change\n");
    }
    if (s->counter_hz && v != hz && v != s->warned_fid_hz) {
        s->warned_fid_hz = v;
        warn_report("ti-k3-gtc: CNTFID0 written %u Hz, but the counter "
                    "runs at %" PRIu64 " Hz (GTC_CLK): time runs %s for "
                    "software using CNTFID0", v, hz,
                    v > hz ? "slow" : "fast");
    }
    s->cntfid0 = v;
}

static void ti_k3_gtc_frame_write(TIK3GtcState *s, int frame, hwaddr addr,
                                  uint64_t val, unsigned size)
{
    hwaddr reg = addr & ~3;
    unsigned shift = (addr & 3) * 8;
    bool ok;
    uint32_t v;

    if (size == 8) {
        ti_k3_gtc_frame_write(s, frame, addr, (uint32_t)val, 4);
        ti_k3_gtc_frame_write(s, frame, addr + 4, val >> 32, 4);
        return;
    }
    v = ti_k3_gtc_reg_read(s, frame, reg, &ok);
    if (!ok) {
        qemu_log_mask(LOG_UNIMP, "ti-k3-gtc: %s: unimplemented write "
                      "@0x%" HWADDR_PRIx "\n", ti_k3_gtc_frame_name[frame],
                      addr);
        return;
    }
    /* a byte or half-word write merges into the register */
    v = deposit32(v, shift, MIN(size * 8, 32 - shift), val);

    if (frame == GTC_FRAME_CFG1 && reg == GTC_CNTCR) {
        ti_k3_gtc_write_cntcr(s, v);
    } else if (frame == GTC_FRAME_CFG1 && reg == GTC_CNTFID0) {
        ti_k3_gtc_write_cntfid0(s, v);
    } else if (frame == GTC_FRAME_CFG1 &&
               (reg == GTC_CNTCV_LO || reg == GTC_CNTCV_HI)) {
        /* the sheet says R; TRM 12.9.1.2.2 loads it while disabled */
        ti_k3_gtc_write_cntcv(s, reg, v);
    } else if (frame == GTC_FRAME_CFG0 && reg == GTC_PUSHEVT) {
        if (v & ~GTC_PUSHEVT_MASK) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-gtc: PUSHEVT 0x%x: bits "
                          "31:6 reserved, ignored\n", v);
        }
        s->pushevt = v & GTC_PUSHEVT_MASK;
        ti_k3_gtc_push_update(s);
    } else {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-gtc: %s: write to read-only "
                      "register 0x%" HWADDR_PRIx ", ignored\n",
                      ti_k3_gtc_frame_name[frame], reg);
    }
}

#define TI_K3_GTC_FRAME_OPS(n, frame)                                       \
static uint64_t ti_k3_gtc_read_##n(void *opaque, hwaddr addr,              \
                                   unsigned size)                          \
{                                                                           \
    return ti_k3_gtc_frame_read(TI_K3_GTC(opaque), frame, addr, size);     \
}                                                                           \
static void ti_k3_gtc_write_##n(void *opaque, hwaddr addr, uint64_t val,  \
                                unsigned size)                             \
{                                                                           \
    ti_k3_gtc_frame_write(TI_K3_GTC(opaque), frame, addr, val, size);      \
}                                                                           \
static const MemoryRegionOps ti_k3_gtc_ops_##n = {                          \
    .read = ti_k3_gtc_read_##n,                                             \
    .write = ti_k3_gtc_write_##n,                                           \
    .endianness = DEVICE_LITTLE_ENDIAN,                                     \
    .valid.min_access_size = 1,                                             \
    .valid.max_access_size = 8,                                             \
    .impl.min_access_size = 1,                                              \
    .impl.max_access_size = 8,                                              \
};

TI_K3_GTC_FRAME_OPS(cfg0, GTC_FRAME_CFG0)
TI_K3_GTC_FRAME_OPS(cfg1, GTC_FRAME_CFG1)
TI_K3_GTC_FRAME_OPS(cfg2, GTC_FRAME_CFG2)
TI_K3_GTC_FRAME_OPS(cfg3, GTC_FRAME_CFG3)


/* GTC_CLK changes rate: count on at the new rate from the count so far. */
static void ti_k3_gtc_clk_update(void *opaque, ClockEvent event)
{
    TIK3GtcState *s = opaque;

    if (event == ClockPreUpdate) {
        if (ti_k3_gtc_enabled(s)) {
            ti_k3_gtc_rebase(s, ti_k3_gtc_cntcv(s));
        }
        return;
    }
    ti_k3_gtc_changed(s);
}

static void ti_k3_gtc_init(Object *obj)
{
    TIK3GtcState *s = TI_K3_GTC(obj);

    s->clk = qdev_init_clock_in(DEVICE(obj), "clk", ti_k3_gtc_clk_update, s,
                                ClockPreUpdate | ClockUpdate);
    memory_region_init_io(&s->iomem, obj, &ti_k3_gtc_ops_cfg1, s,
                          TYPE_TI_K3_GTC, TI_K3_GTC_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    memory_region_init_io(&s->iomem_cfg0, obj, &ti_k3_gtc_ops_cfg0, s,
                          TYPE_TI_K3_GTC "-cfg0", TI_K3_GTC_CFG0_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem_cfg0);
    memory_region_init_io(&s->iomem_cfg2, obj, &ti_k3_gtc_ops_cfg2, s,
                          TYPE_TI_K3_GTC "-cfg2", TI_K3_GTC_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem_cfg2);
    memory_region_init_io(&s->iomem_cfg3, obj, &ti_k3_gtc_ops_cfg3, s,
                          TYPE_TI_K3_GTC "-cfg3", TI_K3_GTC_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem_cfg3);
    notifier_list_init(&s->count_changed);
    qdev_init_gpio_out_named(DEVICE(obj), &s->push_out, TI_K3_GTC_PUSH_EVENT,
                             1);
    s->push_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, ti_k3_gtc_push_tick, s);
}

static void ti_k3_gtc_finalize(Object *obj)
{
    timer_free(TI_K3_GTC(obj)->push_timer);
}

static void ti_k3_gtc_reset(DeviceState *dev)
{
    TIK3GtcState *s = TI_K3_GTC(dev);

    if (s->warm_next) {
        /* counting on: tell the listeners (CPUs reset meanwhile) */
        s->warm_next = false;
        ti_k3_gtc_changed(s);
        return;
    }
    s->cntcr = s->reset_cntcr;
    s->cntfid0 = s->reset_cntfid0;
    s->pushevt = 0;
    s->cntcv_held = 0;
    ti_k3_gtc_rebase(s, 0);
    ti_k3_gtc_changed(s);
}

static const Property ti_k3_gtc_properties[] = {
    DEFINE_PROP_UINT32("cntcr", TIK3GtcState, reset_cntcr, 0x1),
    DEFINE_PROP_UINT32("cntfid0", TIK3GtcState, reset_cntfid0, 200000000),
    DEFINE_PROP_UINT32("counter-hz", TIK3GtcState, counter_hz, 0),
};

static bool ti_k3_gtc_cntcv_needed(void *opaque)
{
    return TI_K3_GTC(opaque)->counter_hz != 0;
}

static const VMStateDescription vmstate_ti_k3_gtc_cntcv = {
    .name = TYPE_TI_K3_GTC "/cntcv",
    .version_id = 2,
    .minimum_version_id = 2,
    .needed = ti_k3_gtc_cntcv_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT64(cntcv_base, TIK3GtcState),
        VMSTATE_INT64(base_ns, TIK3GtcState),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_k3_gtc_clk_needed(void *opaque)
{
    return clock_has_source(TI_K3_GTC(opaque)->clk);
}

/* GTC_CLK's rate: the input keeps its own (the DMSC's outputs do not) */
static const VMStateDescription vmstate_ti_k3_gtc_clk = {
    .name = TYPE_TI_K3_GTC "/clk",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_k3_gtc_clk_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_CLOCK(clk, TIK3GtcState),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_k3_gtc_held_needed(void *opaque)
{
    TIK3GtcState *s = TI_K3_GTC(opaque);

    return s->counter_hz && !ti_k3_gtc_enabled(s);
}

/* the CNTCV held while CNTCR.EN is clear (cntcv_base is then stale) */
static const VMStateDescription vmstate_ti_k3_gtc_held = {
    .name = TYPE_TI_K3_GTC "/cntcv-held",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_k3_gtc_held_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT64(cntcv_held, TIK3GtcState),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_k3_gtc_pushevt_needed(void *opaque)
{
    return TI_K3_GTC(opaque)->pushevt != 0;
}

static const VMStateDescription vmstate_ti_k3_gtc_pushevt = {
    .name = TYPE_TI_K3_GTC "/pushevt",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_k3_gtc_pushevt_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(pushevt, TIK3GtcState),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_k3_gtc_push_needed(void *opaque)
{
    TIK3GtcState *s = TI_K3_GTC(opaque);

    return s->push_level || timer_pending(s->push_timer);
}

/* the push event output's level and its next toggle */
static const VMStateDescription vmstate_ti_k3_gtc_push = {
    .name = TYPE_TI_K3_GTC "/push",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_k3_gtc_push_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(push_level, TIK3GtcState),
        VMSTATE_UINT64(push_next, TIK3GtcState),
        VMSTATE_TIMER_PTR(push_timer, TIK3GtcState),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_k3_gtc_warm_needed(void *opaque)
{
    return TI_K3_GTC(opaque)->warm_next;
}

/* a warm reset requested and not yet done: the GTC stays over it */
static const VMStateDescription vmstate_ti_k3_gtc_warm = {
    .name = TYPE_TI_K3_GTC "/warm-next",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_k3_gtc_warm_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(warm_next, TIK3GtcState),
        VMSTATE_END_OF_LIST()
    },
};

/* without the push subsection the source's output was low and idle */
static int ti_k3_gtc_pre_load(void *opaque)
{
    TIK3GtcState *s = TI_K3_GTC(opaque);

    timer_del(s->push_timer);
    s->push_level = false;
    s->push_next = 0;
    s->warm_next = false;   /* no warm-next subsection: none pending */
    return 0;
}

/*
 * A source without the push subsection had the output low and no toggle
 * timed: from this model that means none was due; from a build before
 * the push event was driven, time the next toggle from the count (the
 * output stays low until then).
 */
static int ti_k3_gtc_post_load(void *opaque, int version_id)
{
    TIK3GtcState *s = TI_K3_GTC(opaque);

    if (!timer_pending(s->push_timer) && ti_k3_gtc_enabled(s) &&
        !ti_k3_gtc_push_too_fast(s)) {
        ti_k3_gtc_push_arm(s, ti_k3_gtc_cntcv(s));
    }
    return 0;
}

static const VMStateDescription vmstate_ti_k3_gtc = {
    .name = TYPE_TI_K3_GTC,
    .version_id = 1,
    .minimum_version_id = 1,
    .pre_load = ti_k3_gtc_pre_load,
    .post_load = ti_k3_gtc_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(cntcr, TIK3GtcState),
        VMSTATE_UINT32(cntfid0, TIK3GtcState),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_k3_gtc_cntcv,
        &vmstate_ti_k3_gtc_clk,
        &vmstate_ti_k3_gtc_held,
        &vmstate_ti_k3_gtc_pushevt,
        &vmstate_ti_k3_gtc_push,
        &vmstate_ti_k3_gtc_warm,
        NULL
    },
};

static void ti_k3_gtc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_props(dc, ti_k3_gtc_properties);
    dc->vmsd = &vmstate_ti_k3_gtc;
    device_class_set_legacy_reset(dc, ti_k3_gtc_reset);
}

static const TypeInfo ti_k3_gtc_info = {
    .name = TYPE_TI_K3_GTC,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3GtcState),
    .instance_init = ti_k3_gtc_init,
    .instance_finalize = ti_k3_gtc_finalize,
    .class_init = ti_k3_gtc_class_init,
};

static void ti_k3_gtc_register_types(void)
{
    type_register_static(&ti_k3_gtc_info);
}

type_init(ti_k3_gtc_register_types)
