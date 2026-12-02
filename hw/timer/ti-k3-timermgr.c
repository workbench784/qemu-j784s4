/*
 * TI K3 NAVSS Timer Manager (NAVSS0_TIMERMGR_0/1)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Behaviour: TRM SPRUJ52E 11.2 (pages 1074-1080): 11.2.1.1 features
 *   (1024 32-bit timers, 32 STATUS registers, the TIMEOUT_STATUS0/1
 *   quick-read pair, TIMEOUT_STATUS_BANK0, pages of 16 timers per 4 KB),
 *   11.2.2.1 (counter, compare "count greater than a timer value",
 *   SETUP writes relative to the count, CONTROL SET re-arms from the kept
 *   value), 11.2.2.2.1 (rollover bit), 11.2.2.5 (an expired timer that is
 *   disabled or reset sends an event deactivation), 11.2.2.6 (Output
 *   Event Lookup, the OES RAM: one 16-bit event number per timer, FFFFh =
 *   no event), 11.2.3.1.1-11.2.3.1.3 (initialization, touch, disable,
 *   enable, MASS_ENABLE after MAX_TIMER).
 * - Registers and resets: register workbook J784S4_Registers_Public_20250808
 *   sheets 205_NAVSS0_TIMERMGR_0 and 206_NAVSS0_TIMERMGR_1: CFG_CONFIG
 *   PID 0h = 66F82901h, CNTL 4h = 7FEh (12 MASS_ENABLE W reads 0, 10:1
 *   MAX_TIMER, 0 ENABLE), COUNTER 8h, TIMEOUT_STATUS0 A0h (23 VALID0,
 *   22:12 EXPIRED_TIMER0, 11:0 NUM_EXPIRED_TIMERS), TIMEOUT_STATUS1 A4h
 *   (23 VALID2, 22:12 EXPIRED_TIMER2, 11 VALID1, 10:0 EXPIRED_TIMER1),
 *   TIMEOUT_STATUS_BANK0 A8h, STATUS_j 100h + 4j (j 0-31); CFG_OES
 *   OES_EVENTIDX_j 4j (j 0-1023, 15:0 R/W, FFFFh); CFG_TIMERS SETUP_j_k
 *   0h and CONTROL_j_k 4h (8 AUTO_RESET, 2 TIMER_EXPIRED R, 1 SET_TIMER W
 *   reads 0, 0 TIMER_ENABLED).
 * - The page/entry stride (the workbook gives "+ formula" only): TI's
 *   PDK 11.02.02.10 CSL csl/src/ip/timer_mgr/V0 cslr_timer_mgr.h
 *   (CSL_TIMER_MGR_TIMERS_PAGE_ENTRY_SETUP(PAGE, ENTRY) = PAGE * 1000h +
 *   ENTRY * 100h) and priv/csl_timer_mgr.c (timer n = page n >> 4, entry
 *   n & 0xF); read as a reference, nothing copied.
 * - Events: TRM 10.2.7.1.3 Table 10-138: MODSS_INTA0 takes the global
 *   events of TIMER_MGR0, MODSS_INTA1 those of TIMER_MGR1 (level). The
 *   SoC links each instance to its MODSS INTA.
 * - The tick: TISCI's J784S4 clock table gives EON_TICK_EVT of devices 317
 *   and 318 (hw/misc/ti-dmsc-j784s4.c, 200 MHz in the model's table); the
 *   rate is the "tick-hz" property.
 * - Who programs the OES: the timer's owner, not the firmware. TI's RM
 *   (PDK 11.02.02.10 sciclient rm_pm_hal rm/drivers/irq/rm_irq.c
 *   irq_vint_map(), irq_program_oes_register(); soc/j784s4/irq_cfg.c
 *   evt_rt_srcs) takes TIMERMGR_0/1 as event sources but registers no OES
 *   handler for them (only the ring accelerators, UDMAPs, proxies and IAs
 *   call rm_irq_oes_src_register()), so RM_IRQ_SET maps the event in the
 *   INTA and leaves OES_EVENTIDX_j to the host (hw/misc/ti-dmsc.c).
 *
 * Limits
 * ------
 * - Expiry is exact: a timer expires on the first tick its count passes
 *   its value; the scan over the timer RAM (10 us a pass, 11.2.2.3), the
 *   ECC RAM stalls, the VBUS wait states and the event FIFO's latency are
 *   not modelled. HW-VERIFY lines below give the choices made where TI is
 *   silent.
 * - The ECC of the timer RAMs (NAVSS ECC aggregator) is not modelled.
 */

#include "qemu/osdep.h"
#include "qemu/bitops.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qapi/error.h"
#include "hw/timer/ti-k3-timermgr.h"
#include "hw/intc/ti-k3-inta.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "trace.h"

#define TM_PID              0x000
#define TM_CNTL             0x004
#define TM_COUNTER          0x008
#define TM_TIMEOUT_STATUS0  0x0a0
#define TM_TIMEOUT_STATUS1  0x0a4
#define TM_TIMEOUT_BANK0    0x0a8
#define TM_STATUS0          0x100
#define TM_STATUS_NUM       32

#define TM_PID_VALUE        0x66f82901
#define TM_CNTL_RESET       0x7fe
#define TM_CNTL_ENABLE      (1u << 0)
#define TM_CNTL_MAX_SHIFT   1
#define TM_CNTL_MAX_MASK    (0x3ffu << TM_CNTL_MAX_SHIFT)
#define TM_CNTL_MASS_ENABLE (1u << 12)

#define TM_SETUP            0x0
#define TM_CONTROL          0x4
#define TM_CTL_ENABLED      (1u << 0)
#define TM_CTL_SET          (1u << 1)
#define TM_CTL_EXPIRED      (1u << 2)
#define TM_CTL_AUTO_RESET   (1u << 8)
#define TM_CTL_RW           (TM_CTL_AUTO_RESET | TM_CTL_ENABLED)

static unsigned tm_max_timer(TIK3TimermgrState *s)
{
    return (s->cntl & TM_CNTL_MAX_MASK) >> TM_CNTL_MAX_SHIFT;
}

static bool tm_enabled(TIK3TimermgrState *s)
{
    return s->cntl & TM_CNTL_ENABLE;
}

/* The 64-bit tick count; COUNTER is its low word (the epochs). */
static uint64_t tm_count(TIK3TimermgrState *s)
{
    int64_t now;

    if (!tm_enabled(s) || !s->tick_hz) {
        return s->count_base;
    }
    now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    return s->count_base + muldiv64(now - s->ns_base, s->tick_hz,
                                    NANOSECONDS_PER_SECOND);
}

static void tm_send(TIK3TimermgrState *s, unsigned n, bool up)
{
    uint16_t evt = s->timer[n].oes;

    trace_ti_k3_timermgr_event(s->tisci_dev_id, n, evt, up);
    /* HW-VERIFY(timermgr): OES_EVENTIDX FFFFh sends nothing (11.2.2.6); any other number goes to the instance's MODSS INTA (TIMERMGR_0 -> NAVSS0_MODSS_INTA_0, events 20480-21503; _1 -> MODSS_INTA_1, 22528-23551), and a number outside that INTA's range is dropped; TI: TRM 10.2.7.1.3 Table 10-138 names the MODSS INTAs as the only receivers, silent on numbers outside their range; check: on an EVM program OES_EVENTIDX_0 of TIMERMGR_0 (0x30F00000) to 20480 and map event 20480 to VINT 0 bit 0 of MODSS_INTA_0 (TISCI RM_IRQ_SET src 317, ia 310), let timer 0 expire and read the VINT's STATUS at 0x33C00010: bit 0 set means the route is right; then repeat with event 100 (the main UDMASS INTA's) and read that INTA's map target: no bit means it is dropped */
    if (evt == TI_K3_TIMERMGR_OES_NONE || !s->inta) {
        return;
    }
    ti_k3_inta_event(TI_K3_INTA(s->inta), evt, up);
}

/* A timer's expiry is cleared (disable, touch, SETUP write). */
static void tm_clear_expired(TIK3TimermgrState *s, unsigned n)
{
    if (s->timer[n].expired_seq) {
        s->timer[n].expired_seq = 0;
        /* HW-VERIFY(timermgr): an expired timer that is touched (CONTROL SET, or a SETUP write) or disabled loses TIMER_EXPIRED, its STATUS_j bit and its place in TIMEOUT_STATUS0/1, and sends an event deactivation (down) for its OES event; TI: TRM 11.2.2.5 says disabled or reset timers send the deactivation, 11.2.3.1.3 that disabled expired timers give the aggregator its event-down; silent on a touch; check: on an EVM let TIMERMGR_0 timer 0 expire with its OES event mapped to a MODSS_INTA_0 VINT bit, write 3 to CONTROL_0_0 (0x32200004) and read CONTROL bit 2 and the VINT's STATUS bit: both 0 means the model is right */
        tm_send(s, n, false);
    }
}

static void tm_arm(TIK3TimermgrState *s, unsigned n, uint64_t count)
{
    s->timer[n].deadline = count + s->timer[n].setup;
}

static bool tm_armed(TIK3TimermgrState *s, unsigned n)
{
    TIK3TimermgrTimer *t = &s->timer[n];

    return n <= tm_max_timer(s) && (t->control & TM_CTL_ENABLED) &&
           (!t->expired_seq || (t->control & TM_CTL_AUTO_RESET));
}

static void tm_schedule(TIK3TimermgrState *s, uint64_t count)
{
    uint64_t next = UINT64_MAX;
    int64_t ns;

    if (!tm_enabled(s) || !s->tick_hz) {
        timer_del(s->qtimer);
        return;
    }
    for (unsigned n = 0; n < TI_K3_TIMERMGR_NUM_TIMERS; n++) {
        if (tm_armed(s, n) && s->timer[n].deadline < next) {
            next = s->timer[n].deadline;
        }
    }
    if (next == UINT64_MAX) {
        timer_del(s->qtimer);
        return;
    }
    /* expiry when the count is greater: tick deadline + 1 */
    next += 1;
    if (next <= count) {
        next = count + 1;
    }
    ns = s->ns_base + (int64_t)muldiv64(next - s->count_base,
                                        NANOSECONDS_PER_SECOND, s->tick_hz);
    /* round up so the count has reached next when it fires */
    while (muldiv64(ns - s->ns_base, s->tick_hz, NANOSECONDS_PER_SECOND) <
           next - s->count_base) {
        ns++;
    }
    timer_mod(s->qtimer, ns);
}

/*
 * Expire every armed timer whose value the count has passed, in order of
 * their values (then of their IDs), and arm the next callback.
 */
static void tm_update(TIK3TimermgrState *s)
{
    uint64_t count = tm_count(s);

    if (!tm_enabled(s)) {
        tm_schedule(s, count);
        return;
    }
    for (;;) {
        int best = -1;

        for (unsigned n = 0; n < TI_K3_TIMERMGR_NUM_TIMERS; n++) {
            TIK3TimermgrTimer *t = &s->timer[n];

            if (!tm_armed(s, n) || count <= t->deadline) {
                continue;
            }
            if (best < 0 || t->deadline < s->timer[best].deadline) {
                best = n;
            }
        }
        if (best < 0) {
            break;
        }
        /* HW-VERIFY(timermgr): a timer expires on the first tick at which the count is greater than its value (SETUP + the count when it was set), at once, and timers that expire together are ordered for TIMEOUT_STATUS0/1 by value, then by ID; TI: TRM 11.2.2.1 "greater than", 11.2.2.3 the sequential scan that finds expiries up to one 10-us pass later (11.2.1.1) in visit order; check: on an EVM with ENABLE 1 write SETUP_0_0 (0x32200000) = 100 and CONTROL_0_0 = 3, poll COUNTER (0x30E80008) and CONTROL_0_0 bit 2: the first count read with bit 2 set minus the count when set should be 101 (the model) or up to 10 us of ticks more (the scan) */
        trace_ti_k3_timermgr_expire(s->tisci_dev_id, best,
                                    (uint32_t)count);
        if (s->timer[best].control & TM_CTL_AUTO_RESET) {
            /* HW-VERIFY(timermgr): an AUTO_RESET timer at expiry is re-armed from the count then (count + SETUP), sets TIMER_EXPIRED and its STATUS bit (kept until a touch or disable) and sends its OES event (up) at every expiry; TI: sheet 205 CONTROL AUTO_RESET restarts the timer on expiry, making it periodic, silent on the status and the event of each period; check: on an EVM set SETUP_0_0 = 2000000, CONTROL_0_0 = 0x103, map timer 0's event to a MODSS_INTA_0 VINT bit, clear the VINT STATUS bit after each expiry and count them over 1 s: about 100 (200 MHz tick) with TIMER_EXPIRED staying 1 means the model is right */
            if (!s->timer[best].expired_seq) {
                s->timer[best].expired_seq = ++s->next_seq;
            }
            tm_arm(s, best, count);
            tm_send(s, best, true);
        } else {
            s->timer[best].expired_seq = ++s->next_seq;
            tm_send(s, best, true);
        }
    }
    tm_schedule(s, count);
}

static void tm_timer_cb(void *opaque)
{
    tm_update(opaque);
}

/* Expired timers in expiry order: the first @want IDs into @ids. */
static unsigned tm_expired(TIK3TimermgrState *s, int *ids, unsigned want)
{
    unsigned num = 0;

    for (unsigned i = 0; i < want; i++) {
        ids[i] = -1;
    }
    for (unsigned n = 0; n < TI_K3_TIMERMGR_NUM_TIMERS; n++) {
        uint32_t seq = s->timer[n].expired_seq;

        if (!seq) {
            continue;
        }
        num++;
        for (unsigned i = 0; i < want; i++) {
            if (ids[i] < 0 || seq < s->timer[ids[i]].expired_seq) {
                for (unsigned j = want - 1; j > i; j--) {
                    ids[j] = ids[j - 1];
                }
                ids[i] = n;
                break;
            }
        }
    }
    return num;
}

static uint32_t tm_status_word(TIK3TimermgrState *s, unsigned j)
{
    uint32_t v = 0;

    for (unsigned b = 0; b < 32; b++) {
        if (s->timer[32 * j + b].expired_seq) {
            v |= 1u << b;
        }
    }
    return v;
}

static uint64_t tm_cfg_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3TimermgrState *s = opaque;
    int ids[3];
    unsigned num;
    uint64_t v = 0;

    tm_update(s);
    switch (addr) {
    case TM_PID:
        v = TM_PID_VALUE;
        break;
    case TM_CNTL:
        v = s->cntl;
        break;
    case TM_COUNTER:
        v = (uint32_t)tm_count(s);
        break;
    case TM_TIMEOUT_STATUS0:
        /* HW-VERIFY(timermgr): TIMEOUT_STATUS0/1 give the timers that are expired now in the order they expired (a cleared one drops out and the next moves up), NUM_EXPIRED_TIMERS their number; TI: sheet 205 "the ID of the first timer to expire", "the second and third timers to expire", silent on how the slots refill as timers are cleared; check: on an EVM let timers 5, 3, 9 of TIMERMGR_0 expire in that order, read 0x30E800A0/A4 (expect 5 first, then 3, 9), disable timer 5 and read again: 3 first and 9 second means the model is right */
        num = tm_expired(s, ids, 3);
        v = MIN(num, 0xfffu);
        if (ids[0] >= 0) {
            v |= (1u << 23) | ((uint32_t)ids[0] << 12);
        }
        break;
    case TM_TIMEOUT_STATUS1:
        tm_expired(s, ids, 3);
        if (ids[1] >= 0) {
            v |= (1u << 11) | (uint32_t)ids[1];
        }
        if (ids[2] >= 0) {
            v |= (1u << 23) | ((uint32_t)ids[2] << 12);
        }
        break;
    case TM_TIMEOUT_BANK0:
        for (unsigned j = 0; j < TM_STATUS_NUM; j++) {
            if (tm_status_word(s, j)) {
                v |= 1u << j;
            }
        }
        break;
    default:
        if (addr >= TM_STATUS0 && addr < TM_STATUS0 + 4 * TM_STATUS_NUM &&
            !(addr & 3)) {
            v = tm_status_word(s, (addr - TM_STATUS0) / 4);
            break;
        }
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-timermgr %u: read of "
                      "unlisted CFG offset 0x%" HWADDR_PRIx "\n",
                      s->tisci_dev_id, addr);
        break;
    }
    return v;
}

static void tm_set_enable(TIK3TimermgrState *s, bool on)
{
    uint64_t count = tm_count(s);

    s->count_base = count;
    s->ns_base = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    s->cntl = (s->cntl & ~TM_CNTL_ENABLE) | (on ? TM_CNTL_ENABLE : 0);
}

static void tm_cfg_write(void *opaque, hwaddr addr, uint64_t val,
                         unsigned size)
{
    TIK3TimermgrState *s = opaque;

    tm_update(s);
    if (addr != TM_CNTL) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-timermgr %u: write to "
                      "read-only or unlisted CFG offset 0x%" HWADDR_PRIx
                      "\n", s->tisci_dev_id, addr);
        return;
    }
    trace_ti_k3_timermgr_cntl(s->tisci_dev_id, (uint32_t)val);
    if (val & TM_CNTL_MASS_ENABLE) {
        /* the MAX_TIMER in force before this write (11.2.3.1.1 step 4) */
        for (unsigned n = 0; n <= tm_max_timer(s); n++) {
            s->timer[n].control |= TM_CTL_ENABLED;
        }
    }
    /* HW-VERIFY(timermgr): a CNTL write that changes MAX_TIMER while ENABLE is 1 keeps the old MAX_TIMER (the field is taken only with the manager disabled); TI: TRM 11.2.3.1.1 "it can only be changed when TIMERMGR_CNTL[0] ENABLE = 0", silent on what such a write does; check: on an EVM write CNTL (0x30E80004) = 0x7FF, then 0x3FF and read it back: 0x7FF means the model is right, 0x3FF means the field is stored anyway */
    if (!tm_enabled(s)) {
        s->cntl = (s->cntl & ~TM_CNTL_MAX_MASK) | (val & TM_CNTL_MAX_MASK);
    }
    if (!!(val & TM_CNTL_ENABLE) != tm_enabled(s)) {
        tm_set_enable(s, val & TM_CNTL_ENABLE);
    }
    tm_update(s);
}

static uint64_t tm_oes_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3TimermgrState *s = opaque;

    return s->timer[addr / 4].oes;
}

static void tm_oes_write(void *opaque, hwaddr addr, uint64_t val,
                         unsigned size)
{
    TIK3TimermgrState *s = opaque;

    trace_ti_k3_timermgr_oes(s->tisci_dev_id, addr / 4, (uint16_t)val);
    s->timer[addr / 4].oes = val;
}

static bool tm_timer_reg(TIK3TimermgrState *s, hwaddr addr, unsigned *n,
                         unsigned *reg)
{
    unsigned page = addr / TI_K3_TIMERMGR_PAGE_SIZE;
    unsigned entry = (addr >> 8) & 0xf;

    *reg = addr & 0xff;
    *n = page * 16 + entry;
    /*
     * Under -d unimp, each timer access names the block and what of it is
     * not modelled (the scan's timing, the VBUS wait states while a setup
     * is pending, the timer RAMs' ECC); the CFG_CONFIG and CFG_OES
     * registers read TI's non-zero values and need no such line.
     */
    qemu_log_mask(LOG_UNIMP, "NAVSS0_TIMERMGR_%u CFG_TIMERS +0x%"
                  HWADDR_PRIx " (timer %u): the 10-us scan timing, VBUS "
                  "wait states and RAM ECC are not modelled\n",
                  s->tisci_dev_id - 317, addr, *n);
    if (*reg != TM_SETUP && *reg != TM_CONTROL) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-timermgr %u: access to "
                      "unlisted TIMERS offset 0x%" HWADDR_PRIx "\n",
                      s->tisci_dev_id, addr);
        return false;
    }
    return true;
}

static uint64_t tm_timers_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3TimermgrState *s = opaque;
    unsigned n, reg;

    tm_update(s);
    if (!tm_timer_reg(s, addr, &n, &reg)) {
        return 0;
    }
    if (reg == TM_SETUP) {
        return s->timer[n].setup;
    }
    return (s->timer[n].control & TM_CTL_RW) |
           (s->timer[n].expired_seq ? TM_CTL_EXPIRED : 0);
}

static void tm_timers_write(void *opaque, hwaddr addr, uint64_t val,
                            unsigned size)
{
    TIK3TimermgrState *s = opaque;
    TIK3TimermgrTimer *t;
    unsigned n, reg;
    uint64_t count;

    tm_update(s);
    if (!tm_timer_reg(s, addr, &n, &reg)) {
        return;
    }
    t = &s->timer[n];
    count = tm_count(s);
    trace_ti_k3_timermgr_timer_write(s->tisci_dev_id, n, reg,
                                     (uint32_t)val, (uint32_t)count);
    if (reg == TM_SETUP) {
        /* 11.2.2.1: a SETUP write sets the timer to count + value */
        t->setup = val;
        tm_arm(s, n, count);
        tm_clear_expired(s, n);
    } else {
        t->control = val & TM_CTL_RW;
        if (!(val & TM_CTL_ENABLED)) {
            /* 11.2.3.1.2.2: the timer's value is invalid while disabled */
            tm_clear_expired(s, n);
        } else if (val & TM_CTL_SET) {
            tm_arm(s, n, count);
            tm_clear_expired(s, n);
        }
    }
    tm_update(s);
}

/*
 * 8- and 16-bit accesses: a read returns the bytes of the 32-bit
 * register, a write merges into its current value (64-bit accesses are
 * split into two 32-bit ones by the memory core).
 */
/* HW-VERIFY(bus): an 8/16-bit read of a Timer Manager register returns those bytes of the 32-bit value and an 8/16-bit write changes only those bytes (read-merge-write, so a byte write to CONTROL_j_k with bit 1 set re-arms); TI: the sheets give 32-bit registers only, silent on narrower accesses; check: on an EVM read CNTL at 0x30E80004 with LDRB (0xFE) and LDRH (0x07FE), STRB 0x01 to 0x30E80005 and read CNTL: 0x1FE means merged bytes */
typedef uint64_t (*TmRead)(void *opaque, hwaddr addr, unsigned size);
typedef void (*TmWrite)(void *opaque, hwaddr addr, uint64_t val,
                        unsigned size);

static uint64_t tm_narrow_read(TmRead rd, void *opaque, hwaddr addr,
                               unsigned size)
{
    uint32_t v = rd(opaque, addr & ~3ULL, 4);

    return extract32(v, (addr & 3) * 8, size * 8);
}

static void tm_narrow_write(TmRead rd, TmWrite wr, void *opaque,
                            hwaddr addr, uint64_t val, unsigned size)
{
    uint32_t v;

    if (size == 4) {
        wr(opaque, addr, val, 4);
        return;
    }
    v = rd(opaque, addr & ~3ULL, 4);
    wr(opaque, addr & ~3ULL, deposit32(v, (addr & 3) * 8, size * 8, val),
       4);
}

#define TM_NARROW_OPS(name, rd, wr)                                         \
static uint64_t name##_read(void *opaque, hwaddr addr, unsigned size)      \
{                                                                           \
    return tm_narrow_read(rd, opaque, addr, size);                         \
}                                                                           \
static void name##_write(void *opaque, hwaddr addr, uint64_t val,          \
                         unsigned size)                                     \
{                                                                           \
    tm_narrow_write(rd, wr, opaque, addr, val, size);                      \
}                                                                           \
static const MemoryRegionOps name = {                                       \
    .read = name##_read,                                                    \
    .write = name##_write,                                                  \
    .endianness = DEVICE_LITTLE_ENDIAN,                                     \
    .valid.min_access_size = 1,                                             \
    .valid.max_access_size = 8,                                             \
    .impl.min_access_size = 1,                                              \
    .impl.max_access_size = 4,                                              \
};

TM_NARROW_OPS(tm_cfg_ops, tm_cfg_read, tm_cfg_write)
TM_NARROW_OPS(tm_oes_ops, tm_oes_read, tm_oes_write)
TM_NARROW_OPS(tm_timers_ops, tm_timers_read, tm_timers_write)

static void tm_reset_hold(Object *obj, ResetType type)
{
    TIK3TimermgrState *s = TI_K3_TIMERMGR(obj);

    timer_del(s->qtimer);
    memset(s->timer, 0, sizeof(s->timer));
    for (unsigned n = 0; n < TI_K3_TIMERMGR_NUM_TIMERS; n++) {
        s->timer[n].oes = TI_K3_TIMERMGR_OES_NONE;
    }
    s->cntl = TM_CNTL_RESET;
    s->count_base = 0;
    s->ns_base = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    s->next_seq = 0;
}

static void tm_realize(DeviceState *dev, Error **errp)
{
    TIK3TimermgrState *s = TI_K3_TIMERMGR(dev);

    if (s->inta && !object_dynamic_cast(s->inta, TYPE_TI_K3_INTA)) {
        error_setg(errp, "ti-k3-timermgr: inta is not a ti-k3-inta");
        return;
    }
    s->qtimer = timer_new_ns(QEMU_CLOCK_VIRTUAL, tm_timer_cb, s);
}

static void tm_init(Object *obj)
{
    TIK3TimermgrState *s = TI_K3_TIMERMGR(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->cfg, obj, &tm_cfg_ops, s, "timermgr-cfg",
                          TI_K3_TIMERMGR_CFG_SIZE);
    memory_region_init_io(&s->oes, obj, &tm_oes_ops, s, "timermgr-oes",
                          TI_K3_TIMERMGR_OES_SIZE);
    memory_region_init_io(&s->timers, obj, &tm_timers_ops, s,
                          "timermgr-timers", TI_K3_TIMERMGR_TIMERS_SIZE);
    sysbus_init_mmio(sbd, &s->cfg);
    sysbus_init_mmio(sbd, &s->oes);
    sysbus_init_mmio(sbd, &s->timers);
}

static const VMStateDescription vmstate_tm_timer = {
    .name = "ti-k3-timermgr-timer",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT64(deadline, TIK3TimermgrTimer),
        VMSTATE_UINT32(setup, TIK3TimermgrTimer),
        VMSTATE_UINT32(control, TIK3TimermgrTimer),
        VMSTATE_UINT32(expired_seq, TIK3TimermgrTimer),
        VMSTATE_UINT16(oes, TIK3TimermgrTimer),
        VMSTATE_END_OF_LIST()
    }
};

static const VMStateDescription vmstate_tm = {
    .name = "ti-k3-timermgr",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT_ARRAY(timer, TIK3TimermgrState,
                             TI_K3_TIMERMGR_NUM_TIMERS, 1, vmstate_tm_timer,
                             TIK3TimermgrTimer),
        VMSTATE_UINT32(cntl, TIK3TimermgrState),
        VMSTATE_UINT64(count_base, TIK3TimermgrState),
        VMSTATE_INT64(ns_base, TIK3TimermgrState),
        VMSTATE_UINT32(next_seq, TIK3TimermgrState),
        VMSTATE_TIMER_PTR(qtimer, TIK3TimermgrState),
        VMSTATE_END_OF_LIST()
    }
};

static const Property tm_properties[] = {
    DEFINE_PROP_UINT64("tick-hz", TIK3TimermgrState, tick_hz, 200000000),
    DEFINE_PROP_UINT16("tisci-dev-id", TIK3TimermgrState, tisci_dev_id, 317),
    DEFINE_PROP_LINK("inta", TIK3TimermgrState, inta, TYPE_TI_K3_INTA,
                     Object *),
};

static void tm_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "TI K3 NAVSS Timer Manager";
    dc->realize = tm_realize;
    dc->vmsd = &vmstate_tm;
    rc->phases.hold = tm_reset_hold;
    device_class_set_props(dc, tm_properties);
}

static const TypeInfo tm_info = {
    .name = TYPE_TI_K3_TIMERMGR,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3TimermgrState),
    .instance_init = tm_init,
    .class_init = tm_class_init,
};

static void tm_register_types(void)
{
    type_register_static(&tm_info);
}

type_init(tm_register_types)
