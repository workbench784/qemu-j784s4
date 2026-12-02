/*
 * TI K3 interrupt aggregator (INTA), as on the J784S4 NAVSS
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Registers: TI's J784S4 TRM SPRUJ52E (revised September 2025), §10.2.7,
 *   and its register spreadsheet J784S4_Registers_Public_20250808.xlsx,
 *   sheet 213 (NAVSS0_UDMASS_INTA_0): the INTR region, 0x1000 per VINT,
 *   64-bit ENABLE_SET 0x0, ENABLE_CLEAR 0x8, STATUS_SET 0x10,
 *   STATUS_CLEAR 0x18, STATUSM 0x20, all reset 0. The TRM's memory map
 *   puts NAVSS0_UDMASS_INTA0_CFG_INTR at 0x33d00000, 1 MiB (256 VINTs).
 * - Events: TRM §10.2.4.2.3 (ring accelerator) and §10.2.7: an "up"
 *   event sets the status bit the IMAP gives the event, a "down" event
 *   clears it; VINTR_PEND[v] is the OR of STATUS & ENABLE of VINT v.
 * - How Linux uses it: Linux v7.3 and TI's 11.02.18
 *   drivers/irqchip/irq-ti-sci-inta.c, read as a reference only (nothing
 *   copied): readq of STATUSM in the chained handler, writeq of
 *   ENABLE_SET/ENABLE_CLEAR to unmask/mask; the event map (IMAP) is set by
 *   the firmware on TISCI RM_IRQ_SET, here ti_k3_inta_map_event().
 *
 * What is modelled
 * ----------------
 * - num-vints VINTs of 64 status and 64 enable bits, by 1-, 2-, 4- and
 *   8-byte accesses: a narrower access reaches its own bytes of the 64-bit
 *   register (TRM 10.2.7.2.2.4: a write to ENABLE_SET or ENABLE_CLEAR acts
 *   on the 1 bits "within written bytes"; the STATUS registers alike).
 *   ENABLE_SET/STATUS_SET set the written bits, ENABLE_CLEAR/STATUS_CLEAR
 *   clear them; reads of the SET and CLEAR registers give the raw enable
 *   or status, STATUSM gives STATUS & ENABLE and is read-only.
 * - GPIO output v (VINTR_PEND[v]) is a level, high while STATUSM != 0.
 * - The event map: global events event-base .. event-base + num-events - 1
 *   each to at most one (VINT, bit), from the DMSC model. The level of
 *   every global event is kept, mapped or not; mapping an event whose
 *   level is high sets the bit at once.
 * - Reset: enables, status, maps and levels to 0 (the event sources are
 *   reset with the SoC too).
 *
 * Not modelled, and readings
 * --------------------------
 * - MMIO 1-7 (sheet 213, TRM 10.2.7): CFG (REVISION, INTCAP, AUXCAP,
 *   read-only, from properties), IMAP (R/W, maps the event like the DMSC
 *   does, and the DMSC's maps show in it; 8 bytes apart, as TI's PDK
 *   SCICLIENT_IA_ENTRY_INTMAP_LO), UNMAP (8 bytes apart), GCNTCFG, L2G and
 *   MCAST (32 bytes apart: the TRM memory map's region sizes, a reading),
 *   GCNTRTI (GEVI_COUNT_j 0x1000 apart; a write subtracts, TRM
 *   10.2.7.2.2.6). MMIO 8, 9: the ALIAS64K copies of INTR and GCNTRTI (one
 *   VINT or counter per 64 KiB). Region sizes follow the TRM memory map.
 * - The map regions work (TRM 10.2.7.2.2.6-8, ti_k3_inta_etl_event()):
 *   global event counting with GEVI_MAP egress, LEVI pins to LEVI_MAP
 *   global events, multicast, and the unmapped-event path (UENTRY0-5,
 *   ti_k3_inta_unmapped_event(): an unmapped event index goes out as its
 *   UNMAP register's UMAPIDX, or sets its IRQMODE bit). Sources of
 *   unmapped events: the GPIO input "unmapped-event" n; the DMSC writes
 *   UNMAP for RM_IRQ_SET of an unmapped source (src_id = this INTA). The
 *   CSI BCDMA model still sends the global event the DMSC gave it rather
 *   than its unmapped index (hw/misc/ti-j784s4-bcdma-csi.c).
 * - The VIRT_ALIAS copies are the SoC's (aliases of these regions).
 * - Status bits follow event messages (TRM SPRUJ52E 10.2.7.2.2.1-2: an
 *   up event sets the mapped bit, a down event clears it, the Interrupt
 *   Source Clear register clears it, enables do not affect it). So a
 *   STATUS_CLEAR write while the mapped event is still high leaves the
 *   bit clear until the next up message, and several events mapped to
 *   one bit set and clear it in message order: the bit follows the last
 *   message or clear (my reading of that text; TI's firmware gives every
 *   event its own bit).
 * - Accesses inside a VINT's 4 KiB past STATUSM read 0, logged.
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/intc/ti-k3-inta.h"
#include "migration/vmstate.h"
#include "trace.h"

#define TI_K3_INTA_MAX_VINTS    1024
#define TI_K3_INTA_MAX_EVENTS   65535
#define TI_K3_INTA_NO_VINT      0xffffU

/*
 * The event-map regions: unmapped events, GEVI counter egress, local to
 * global events, multicast.
 */
enum {
    TI_K3_INTA_MAP_UNMAP,
    TI_K3_INTA_MAP_GCNTCFG,
    TI_K3_INTA_MAP_L2G,
    TI_K3_INTA_MAP_MCAST,
    TI_K3_INTA_MAP_NUM
};

typedef struct TIK3IntaMap {
    MemoryRegion mr;
    struct TIK3IntaState *s;
    const char *name;
    uint64_t *reg;
    uint32_t num;          /* registers, @stride bytes apart from @first */
    uint32_t stride;
    uint32_t first;        /* offset of register 0 in the region */
    uint64_t reset;
    uint64_t mask;
} TIK3IntaMap;

struct TIK3IntaState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq *out;

    /* Properties */
    uint32_t num_vints;
    uint32_t num_events;
    uint32_t event_base;
    uint16_t tisci_dev_id;

    /* State, num_vints each */
    uint64_t *enable;
    uint64_t *status;
    uint8_t *out_level;
    /* State, num_events each, indexed by gevt - event_base */
    uint16_t *ev_vint;     /* TI_K3_INTA_NO_VINT: not mapped */
    uint8_t *ev_bit;
    uint8_t *ev_level;

    /* CFG identity (sheet 213/212 CFG_REVISION, INTCAP, AUXCAP) */
    uint32_t revision;
    uint32_t num_gevi;
    uint32_t num_levi;
    uint32_t num_mevi;
    uint32_t num_unmap;
    bool map_irqmode;

    MemoryRegion cfg_mr;
    MemoryRegion imap_mr;
    MemoryRegion gcntrti_mr;
    MemoryRegion intr64k_mr;
    MemoryRegion gcntrti64k_mr;
    TIK3IntaMap map[TI_K3_INTA_MAP_NUM];
    uint64_t *imap;        /* num_events: REGNUM 16:8, BITNUM 5:0 */
    uint32_t *count;       /* num_gevi: GEVI_COUNT_j CCNT */

    /* Global event ranges of the GEVI counters and the multicast block */
    uint32_t mevt_base;
    uint32_t gevt_base;
    uint8_t *levi_level;   /* num_levi: the LEVI pins' levels */
    uint8_t *unmap_level;  /* map[UNMAP].num: "unmapped-event" input levels */
    TIK3IntaFabricFn fabric;
    void *fabric_opaque;
};

/* IMAP_j (TRM 10.2.7 Table 10-104, sheet 213 IMAP_ENTRY_IMAP_j). */
#define TI_K3_INTA_IMAP_MASK    0x1ff3fULL
#define TI_K3_INTA_GCNTRTI_STRIDE 0x1000
/*
 * UNMAP: UENTRY0..5_MAP_j at 0x3000 + 0x1000 n (sheet 213 l.18-47). TI's
 * CSL (cslr_intaggr_v0.h CSL_INTAGGR_UNMAP_UNMAP_MAP(i) = 8 i) indexes
 * the region by unmapped event: the register at offset 8 i is event i's,
 * so UENTRY0_MAP_0 (3000h) is unmapped event 600h and the six blocks
 * cover events 600h-11FFh (the CSI BCDMA's 800h-10xxh among them).
 */
#define TI_K3_INTA_UNMAP_FIRST  0x3000
#define TI_K3_INTA_UNMAP_SLOTS  (6 * 0x1000 / 8)
#define TI_K3_INTA_UNMAP_INDEX0 (TI_K3_INTA_UNMAP_FIRST / 8)

static void ti_k3_inta_update(TIK3IntaState *s, uint32_t vint)
{
    int level = !!(s->status[vint] & s->enable[vint]);

    if (s->out_level[vint] != level) {
        s->out_level[vint] = level;
        trace_ti_k3_inta_vint(s->tisci_dev_id, vint, level);
    }
    qemu_set_irq(s->out[vint], level);
}

static void ti_k3_inta_set_bit(TIK3IntaState *s, uint32_t vint, uint32_t bit,
                               bool level)
{
    if (level) {
        s->status[vint] |= 1ULL << bit;
    } else {
        s->status[vint] &= ~(1ULL << bit);
    }
    ti_k3_inta_update(s, vint);
}

static bool ti_k3_inta_event_index(TIK3IntaState *s, uint32_t gevt,
                                   uint32_t *idx)
{
    if (gevt < s->event_base || gevt - s->event_base >= s->num_events) {
        return false;
    }
    *idx = gevt - s->event_base;
    return true;
}

bool ti_k3_inta_map_event(TIK3IntaState *s, uint32_t gevt, uint32_t vint,
                          uint32_t bit)
{
    uint32_t i;

    if (!ti_k3_inta_event_index(s, gevt, &i) || vint >= s->num_vints ||
        bit >= TI_K3_INTA_BITS_PER_VINT ||
        s->ev_vint[i] != TI_K3_INTA_NO_VINT) {
        return false;
    }
    s->ev_vint[i] = vint;
    s->ev_bit[i] = bit;
    s->imap[i] = ((uint64_t)vint << 8) | bit;
    trace_ti_k3_inta_map(s->tisci_dev_id, gevt, vint, bit, 1);
    if (s->ev_level[i]) {
        ti_k3_inta_set_bit(s, vint, bit, true);
    }
    return true;
}

bool ti_k3_inta_event_mapped(TIK3IntaState *s, uint32_t gevt, uint32_t vint,
                             uint32_t bit)
{
    uint32_t i;

    return ti_k3_inta_event_index(s, gevt, &i) && s->ev_vint[i] == vint &&
           s->ev_bit[i] == bit;
}

bool ti_k3_inta_unmap_event(TIK3IntaState *s, uint32_t gevt, uint32_t vint,
                            uint32_t bit)
{
    uint32_t i;

    if (!ti_k3_inta_event_index(s, gevt, &i) || s->ev_vint[i] != vint ||
        s->ev_bit[i] != bit) {
        return false;
    }
    s->ev_vint[i] = TI_K3_INTA_NO_VINT;
    s->ev_bit[i] = 0;
    s->imap[i] = 0;
    trace_ti_k3_inta_map(s->tisci_dev_id, gevt, vint, bit, 0);
    ti_k3_inta_set_bit(s, vint, bit, false);
    return true;
}

void ti_k3_inta_set_enable(TIK3IntaState *s, uint32_t vint, uint32_t bit,
                           bool on)
{
    if (vint >= s->num_vints || bit >= TI_K3_INTA_BITS_PER_VINT) {
        return;
    }
    if (on) {
        s->enable[vint] |= 1ull << bit;
    } else {
        s->enable[vint] &= ~(1ull << bit);
    }
    ti_k3_inta_update(s, vint);
}

void ti_k3_inta_event(TIK3IntaState *s, uint32_t gevt, bool level)
{
    uint32_t i;

    if (!ti_k3_inta_event_index(s, gevt, &i)) {
        trace_ti_k3_inta_event_none(s->tisci_dev_id, gevt, level);
        return;
    }
    s->ev_level[i] = level;
    if (s->ev_vint[i] == TI_K3_INTA_NO_VINT) {
        trace_ti_k3_inta_event_none(s->tisci_dev_id, gevt, level);
        return;
    }
    trace_ti_k3_inta_event(s->tisci_dev_id, gevt, level, s->ev_vint[i],
                           s->ev_bit[i]);
    /* HW-VERIFY(dma): an INTA VINT status bit follows event messages only: after a STATUS_CLEAR write the bit stays 0 although the mapped ring is still non-empty, until that ring's next 0 to non-zero transition, and with two events mapped to one bit a down event of either clears it; TI: TRM 10.2.7.2.2.1-2: an up event sets the specified bit, a down event clears that same bit, software clears it through the status clear register, enables do not affect it; a clear while the source is still asserted is not described; check: with a ring event mapped to VINT v bit b (TISCI RM_IRQ_SET 0x1000, or a ring Linux uses), push two elements to the message-mode ring so the bit sets, write 1 << b to STATUS_CLEAR at 0x33D00018 + v*0x1000, pop one element (the ring stays non-empty) and read STATUS_SET at 0x33D00010 + v*0x1000: bit b still 0 means the model is right; bit b set again means the status is level-driven */
    ti_k3_inta_set_bit(s, s->ev_vint[i], s->ev_bit[i], level);
}

void ti_k3_inta_set_fabric(TIK3IntaState *s, TIK3IntaFabricFn fn,
                           void *opaque)
{
    s->fabric = fn;
    s->fabric_opaque = opaque;
}

/* Send a global event message out on an egress ETL, into the fabric. */
static void ti_k3_inta_egress(TIK3IntaState *s, uint32_t gevt, bool up,
                              uint32_t cnt, unsigned hops)
{
    if (!s->fabric) {
        qemu_log_mask(LOG_UNIMP, "ti-k3-inta %u: global event %u (up %d) "
                      "sent, no event fabric connected\n", s->tisci_dev_id,
                      gevt, up);
        return;
    }
    if (hops >= TI_K3_INTA_MAX_HOPS) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-inta %u: global event %u "
                      "dropped after %u INTA passes (a map loop)\n",
                      s->tisci_dev_id, gevt, hops);
        return;
    }
    s->fabric(s->fabric_opaque, gevt, up, cnt, hops + 1);
}

/*
 * The IRQMODE form of a map field (sheet 213 GEVI_MAP_j, GEVI_MCMAP_j,
 * UENTRY*_MAP_j IRQMODE: "act like a mapper with bitnum in 5:0 and regnum
 * in 14:6"): set (up) or clear (down) that status bit directly.
 */
static void ti_k3_inta_irqmode(TIK3IntaState *s, uint32_t field, bool up)
{
    uint32_t vint = (field >> 6) & 0x1ff, bit = field & 0x3f;

    if (vint >= s->num_vints) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-inta %u: IRQMODE regnum %u "
                      "past VINT %u\n", s->tisci_dev_id, vint,
                      s->num_vints - 1);
        return;
    }
    ti_k3_inta_set_bit(s, vint, bit, up);
}

/*
 * One egress of a map field: IRQMODE (if this INTA has it) sets the bit,
 * else GEVIDX 15:0 is the egress global event, 0xFFFF disabled.
 */
static void ti_k3_inta_map_egress(TIK3IntaState *s, uint32_t field, bool up,
                                  uint32_t cnt, unsigned hops)
{
    if (s->map_irqmode && (field & (1U << 31))) {
        ti_k3_inta_irqmode(s, field, up);
    } else if ((field & 0xffff) != TI_K3_EVENT_NONE) {
        ti_k3_inta_egress(s, field & 0xffff, up, cnt, hops);
    }
}

/* GEVI counter j's 0 -> non-zero (up) or non-zero -> 0 (down) event. */
static void ti_k3_inta_count_egress(TIK3IntaState *s, uint32_t j, bool up,
                                    unsigned hops)
{
    ti_k3_inta_map_egress(s, s->map[TI_K3_INTA_MAP_GCNTCFG].reg[j], up, 1,
                          hops);
}

bool ti_k3_inta_etl_event(TIK3IntaState *s, uint32_t gevt, bool up,
                          uint32_t cnt, unsigned hops)
{
    uint32_t i;

    if (ti_k3_inta_event_index(s, gevt, &i)) {
        /*
         * SEVT: Event to Interrupt Bit Steering (TRM 10.2.7.2.2.1): up
         * sets the IMAP bit, down clears it, 'cnt' ignored. A message,
         * not a source level: ev_level is left as it is.
         */
        if (s->ev_vint[i] == TI_K3_INTA_NO_VINT) {
            trace_ti_k3_inta_etl(s->tisci_dev_id, gevt, up, cnt,
                                 "SEVT, not mapped");
            return true;
        }
        trace_ti_k3_inta_etl(s->tisci_dev_id, gevt, up, cnt, "SEVT");
        ti_k3_inta_set_bit(s, s->ev_vint[i], s->ev_bit[i], up);
        return true;
    }
    if (s->num_gevi && gevt >= s->gevt_base &&
        gevt - s->gevt_base < s->num_gevi) {
        /*
         * GEVT: Global Event Counting (TRM 10.2.7.2.2.6): an up message
         * adds 'cnt', saturating at 0xFFFFFFFF; down messages are
         * ignored; 0 -> non-zero sends GEVI_MAP_j's up event.
         */
        uint32_t j = gevt - s->gevt_base, old = s->count[j];

        trace_ti_k3_inta_etl(s->tisci_dev_id, gevt, up, cnt, "GEVT");
        if (!up) {
            return true;
        }
        s->count[j] = (uint64_t)old + cnt > UINT32_MAX ? UINT32_MAX :
                      old + cnt;
        trace_ti_k3_inta_count(s->tisci_dev_id, j, s->count[j]);
        if (!old && s->count[j]) {
            ti_k3_inta_count_egress(s, j, true, hops);
        }
        return true;
    }
    if (s->num_mevi && gevt >= s->mevt_base &&
        gevt - s->mevt_base < s->num_mevi) {
        /*
         * MEVT: Global Event Multicast (TRM 10.2.7.2.2.8): the message
         * goes out again as GEVIDX0 and GEVIDX1 (or their IRQMODE bits).
         */
        uint64_t reg = s->map[TI_K3_INTA_MAP_MCAST].reg[gevt - s->mevt_base];

        trace_ti_k3_inta_etl(s->tisci_dev_id, gevt, up, cnt, "MEVT");
        ti_k3_inta_map_egress(s, (uint32_t)reg, up, cnt, hops);
        ti_k3_inta_map_egress(s, (uint32_t)(reg >> 32), up, cnt, hops);
        return true;
    }
    return false;
}

/*
 * LEVI pin @n (LEVI_PEND_IN_n): Local Event to Global Event Conversion
 * (TRM 10.2.7.2.2.7). Each rising edge sends one up message with count 1
 * to LEVI_MAP_n's GEVIDX (0xFFFF: disabled). LEVI_MAP MODE (0 pulsed, 1
 * rising edge) chooses between counting clock cycles high and counting
 * edges; QEMU has no FICLK cycles, so a pulse counts once in both modes
 * (my reading: K3 sources feeding LEVIs give one-cycle pulses).
 */
/* HW-VERIFY(dma): each rising edge on an INTA local event pin (LEVI_PEND_IN_n, e.g. a NAVSS mailbox interrupt) sends one up event with count 1 to LEVI_MAP_n.GEVIDX, the same in LEVI_MAP MODE 0 (pulsed) and 1 (rising edge), however long the pin stays high; TI: TRM 10.2.7.2.2.7: mode 0 counts the clock cycles the pin is high, mode 1 counts edges; the pulse width of the sources wired to the LEVIs (the appendix interrupt inputs sheet) is not given, one cycle is assumed; check: point LEVI_MAP_n (0x31100000 + 20h*n, n = 4-51 for NAVSS0_MAILBOX1) in MODE 0 at a counted global event, write one mailbox message so its interrupt rises and stays pending, then read the event's GEVI_COUNT_j at 0x33800000 + j*0x1000: 1 means the model is right; a large or growing count means a level source is counted every cycle */
static void ti_k3_inta_levi(void *opaque, int n, int level)
{
    TIK3IntaState *s = opaque;
    uint32_t gevidx;

    level = !!level;
    if (s->levi_level[n] == level) {
        return;
    }
    s->levi_level[n] = level;
    gevidx = s->map[TI_K3_INTA_MAP_L2G].reg[n] & 0xffff;
    trace_ti_k3_inta_levi(s->tisci_dev_id, n, level, gevidx);
    if (level && gevidx != TI_K3_EVENT_NONE) {
        ti_k3_inta_egress(s, gevidx, true, 1, 0);
    }
}

/*
 * Unmapped events (sheet 213 UENTRY0-5_MAP_j: the register sets the global
 * event index an unmapped event leaves by; with IRQMODE it maps like the
 * other mappers, bit number in 5:0, register number in 14:6; TI CSL
 * cslr_intaggr_v0.h): an event
 * message from a source with no global event of its own goes out again
 * as UMAPIDX, the same up or down, count 1; UMAPIDX FFFFh drops it; with
 * IRQMODE the message sets (up) or clears (down) that VINT status bit.
 */
/* HW-VERIFY(dma): an unmapped event message is forwarded as one global event message per message, up as up and down as down, with count 1, and with IRQMODE an up sets and a down clears the bit, as the INTA's other map registers do; TI: sheet 213 UENTRY*_MAP_j gives the register (egress global event index, IRQMODE) only; the TRM INTR_AGGR chapter (10.2.7.2) does not describe the unmapped event path; check: map a BCDMA CSI tchan's ring event by TISCI RM_IRQ_SET (src_id = the INTA, 321, src_index 0xa00 + j), read UENTRY at 0x30880000 + 8 * (0xa00 + j) (the global event SYSFW chose), then complete one transfer on that channel and read VINT STATUS_SET: the bit set, and clear again after popping the ring, means the model is right */
static bool ti_k3_inta_unmap_slot(TIK3IntaState *s, uint32_t index,
                                  uint32_t *j)
{
    TIK3IntaMap *m = &s->map[TI_K3_INTA_MAP_UNMAP];

    if (index < TI_K3_INTA_UNMAP_INDEX0 ||
        index - TI_K3_INTA_UNMAP_INDEX0 >= m->num) {
        return false;
    }
    *j = index - TI_K3_INTA_UNMAP_INDEX0;
    return true;
}

bool ti_k3_inta_unmapped_event(TIK3IntaState *s, uint32_t index, bool up)
{
    uint32_t j;
    uint64_t reg;

    if (!ti_k3_inta_unmap_slot(s, index, &j)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-inta %u: unmapped event 0x%x "
                      "has no UNMAP register\n", s->tisci_dev_id, index);
        return false;
    }
    reg = s->map[TI_K3_INTA_MAP_UNMAP].reg[j];
    trace_ti_k3_inta_unmapped(s->tisci_dev_id, index, up, reg);
    ti_k3_inta_map_egress(s, (uint32_t)reg, up, 1, 0);
    return true;
}

bool ti_k3_inta_set_unmap(TIK3IntaState *s, uint32_t index, uint32_t gevt)
{
    uint32_t j;

    if (!ti_k3_inta_unmap_slot(s, index, &j)) {
        return false;
    }
    s->map[TI_K3_INTA_MAP_UNMAP].reg[j] = gevt & 0xffff;
    return true;
}

/* GPIO "unmapped-event" n: unmapped event n, rising up, falling down. */
static void ti_k3_inta_unmapped_in(void *opaque, int n, int level)
{
    TIK3IntaState *s = opaque;
    uint32_t j;

    level = !!level;
    if (!ti_k3_inta_unmap_slot(s, n, &j)) {
        ti_k3_inta_unmapped_event(s, n, level);     /* logs it */
        return;
    }
    if (s->unmap_level[j] == level) {
        return;
    }
    s->unmap_level[j] = level;
    ti_k3_inta_unmapped_event(s, n, level);
}

static uint64_t ti_k3_inta_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3IntaState *s = opaque;
    uint32_t vint = addr / TI_K3_INTA_VINT_STRIDE;
    hwaddr reg = addr % TI_K3_INTA_VINT_STRIDE;
    unsigned shift = (reg & 7) * 8;
    uint64_t v;

    switch (reg & ~7ULL) {
    case TI_K3_INTA_REG_ENABLE_SET:
    case TI_K3_INTA_REG_ENABLE_CLEAR:
        v = s->enable[vint];
        break;
    case TI_K3_INTA_REG_STATUS_SET:
    case TI_K3_INTA_REG_STATUS_CLEAR:
        v = s->status[vint];
        break;
    case TI_K3_INTA_REG_STATUSM:
        v = s->status[vint] & s->enable[vint];
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-k3-inta %u: read of VINT %u offset 0x%" HWADDR_PRIx
                      ", no register\n", s->tisci_dev_id, vint, reg);
        v = 0;
        break;
    }
    v >>= shift;
    if (size < 8) {
        v &= MAKE_64BIT_MASK(0, size * 8);
    }
    trace_ti_k3_inta_read(s->tisci_dev_id, addr, size, v);
    return v;
}

static void ti_k3_inta_write(void *opaque, hwaddr addr, uint64_t val,
                             unsigned size)
{
    TIK3IntaState *s = opaque;
    uint32_t vint = addr / TI_K3_INTA_VINT_STRIDE;
    hwaddr reg = addr % TI_K3_INTA_VINT_STRIDE;
    /* the written bytes only (TRM 10.2.7.2.2.4) */
    uint64_t bits = (size < 8 ? val & MAKE_64BIT_MASK(0, size * 8) : val) <<
                    ((reg & 7) * 8);

    trace_ti_k3_inta_write(s->tisci_dev_id, addr, size, val);
    switch (reg & ~7ULL) {
    case TI_K3_INTA_REG_ENABLE_SET:
        s->enable[vint] |= bits;
        break;
    case TI_K3_INTA_REG_ENABLE_CLEAR:
        s->enable[vint] &= ~bits;
        break;
    case TI_K3_INTA_REG_STATUS_SET:
        s->status[vint] |= bits;
        break;
    case TI_K3_INTA_REG_STATUS_CLEAR:
        s->status[vint] &= ~bits;
        break;
    case TI_K3_INTA_REG_STATUSM:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-k3-inta %u: write to VINT %u STATUSM, read-only\n",
                      s->tisci_dev_id, vint);
        return;
    default:
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-k3-inta %u: write of VINT %u offset 0x%" HWADDR_PRIx
                      ", no register\n", s->tisci_dev_id, vint, reg);
        return;
    }
    ti_k3_inta_update(s, vint);
}

static const MemoryRegionOps ti_k3_inta_ops = {
    .read = ti_k3_inta_read,
    .write = ti_k3_inta_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 8,
        .unaligned = false,
    },
    .impl = {
        .min_access_size = 1,
        .max_access_size = 8,
    },
};

/*
 * CFG: REVISION (0x0), INTCAP (0x8: VINTR_CNT 31:16, SEVT_CNT 15:0),
 * AUXCAP (0x10: UNMAP_CNT 63:48, MEVI_CNT 47:32, LEVI_CNT 31:16, GEVI_CNT
 * 15:0), all read-only (sheet 213 l.2-17, 212 l.2-17).
 */
static uint64_t ti_k3_inta_cfg_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3IntaState *s = opaque;
    uint64_t v;

    switch (addr & ~7ULL) {
    case 0x0:
        v = s->revision;
        break;
    case 0x8:
        v = ((uint64_t)s->num_vints << 16) | s->num_events;
        break;
    case 0x10:
        v = ((uint64_t)s->num_unmap << 48) | ((uint64_t)s->num_mevi << 32) |
            ((uint64_t)s->num_levi << 16) | s->num_gevi;
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-inta %u: CFG read of reserved "
                      "0x%" HWADDR_PRIx "\n", s->tisci_dev_id, addr);
        return 0;
    }
    return size == 4 ? (uint32_t)(v >> ((addr & 4) * 8)) : v;
}

static void ti_k3_inta_cfg_write(void *opaque, hwaddr addr, uint64_t val,
                                 unsigned size)
{
    TIK3IntaState *s = opaque;

    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-inta %u: CFG 0x%" HWADDR_PRIx
                  " is read-only\n", s->tisci_dev_id, addr);
}

/* A 4- or 8-byte write @val at @addr into the 64-bit register @reg. */
static uint64_t ti_k3_inta_merge(uint64_t reg, hwaddr addr, uint64_t val,
                                 unsigned size)
{
    if (size == 8) {
        return val;
    }
    if (addr & 4) {
        return deposit64(reg, 32, 32, val);
    }
    return deposit64(reg, 0, 32, val);
}

/*
 * IMAP_j (ENTRY[j]_INTMAP), one per steerable event: REGNUM 16:8, BITNUM
 * 5:0, R/W, reset 0 (sheet 213 l.137-141; TRM 10.2.7.2.2.1, Table 10-104:
 * IMAP_j = (VINT << 8) | bit). A write maps event j to that VINT and bit.
 * Reset leaves every event unmapped (a choice: TI gives reset 0, VINT 0
 * bit 0, and no event reaches an INTA before its source is configured).
 */
/* HW-VERIFY(dma): after reset no global event sets any VINT status bit until its IMAP_j is written (by MMIO or TISCI RM_IRQ_SET), although IMAP_j reads 0, which read literally is VINT 0 bit 0; TI: workbook sheet 213 IMAP_j reset 0 and TRM 10.2.7.2.2.1 Table 10-104 (REGNUM 16:8, BITNUM 5:0); no encoding for "unmapped" is given; check: no direct check under SYSFW (it owns IMAP and maps events itself); closest: on a board halted by JTAG before SYSFW's RM init, send an event whose IMAP_j is still 0 (push to a ring with RING_EVENT set) and read VINT 0 STATUS_SET at 0x33D00010: bit 0 clear means the model is right, bit 0 set means reset maps every event to VINT 0 bit 0 */
static uint64_t ti_k3_inta_imap_read(void *opaque, hwaddr addr,
                                     unsigned size)
{
    TIK3IntaState *s = opaque;
    uint32_t j = addr / 8;

    if (j >= s->num_events) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-inta %u: IMAP read past event "
                      "%u\n", s->tisci_dev_id, s->num_events - 1);
        return 0;
    }
    return size == 4 ? (uint32_t)(s->imap[j] >> ((addr & 4) * 8)) :
           s->imap[j];
}

static void ti_k3_inta_imap_write(void *opaque, hwaddr addr, uint64_t val,
                                  unsigned size)
{
    TIK3IntaState *s = opaque;
    uint32_t j = addr / 8, vint, bit;

    if (j >= s->num_events) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-inta %u: IMAP write past event "
                      "%u\n", s->tisci_dev_id, s->num_events - 1);
        return;
    }
    val = ti_k3_inta_merge(s->imap[j], addr, val, size) &
          TI_K3_INTA_IMAP_MASK;
    vint = val >> 8;
    bit = val & 0x3f;
    /* A new map leaves the status of the old bit as it is. */
    s->imap[j] = val;
    if (vint >= s->num_vints) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-inta %u: IMAP %u REGNUM %u past "
                      "VINT %u: event unmapped\n", s->tisci_dev_id, j, vint,
                      s->num_vints - 1);
        s->ev_vint[j] = TI_K3_INTA_NO_VINT;
        s->ev_bit[j] = 0;
        return;
    }
    s->ev_vint[j] = vint;
    s->ev_bit[j] = bit;
    trace_ti_k3_inta_map(s->tisci_dev_id, s->event_base + j, vint, bit, 1);
    if (s->ev_level[j]) {
        ti_k3_inta_set_bit(s, vint, bit, true);
    }
}

static uint64_t ti_k3_inta_map_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3IntaMap *m = opaque;
    uint32_t j;

    if (addr < m->first || (addr - m->first) / m->stride >= m->num ||
        (addr - m->first) % m->stride >= 8) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-inta %u: %s read of 0x%"
                      HWADDR_PRIx ", no register\n", m->s->tisci_dev_id,
                      m->name, addr);
        return 0;
    }
    j = (addr - m->first) / m->stride;
    return size == 4 ? (uint32_t)(m->reg[j] >> ((addr & 4) * 8)) : m->reg[j];
}

static void ti_k3_inta_map_write(void *opaque, hwaddr addr, uint64_t val,
                                 unsigned size)
{
    TIK3IntaMap *m = opaque;
    uint32_t j;

    if (addr < m->first || (addr - m->first) / m->stride >= m->num ||
        (addr - m->first) % m->stride >= 8) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-inta %u: %s write of 0x%"
                      HWADDR_PRIx ", no register\n", m->s->tisci_dev_id,
                      m->name, addr);
        return;
    }
    j = (addr - m->first) / m->stride;
    m->reg[j] = ti_k3_inta_merge(m->reg[j], addr, val, size) & m->mask;
}

/*
 * GEVI_COUNT_j (CCNT 31:0, R/W, reset 0, sheet 213 l.65-67): one per
 * countable event, 0x1000 apart (TI's CSL cslr_intaggr.h v0). Up messages
 * of global event gevt-base + j add to it (ti_k3_inta_etl_event()); a
 * write subtracts the value from the count (TRM 10.2.7.2.2.6), and a
 * count that reaches 0 sends GEVI_MAP_j's down event.
 */
static uint64_t ti_k3_inta_gcntrti_read(void *opaque, hwaddr addr,
                                        unsigned size)
{
    TIK3IntaState *s = opaque;
    uint32_t j = addr / TI_K3_INTA_GCNTRTI_STRIDE;

    if (j >= s->num_gevi || (addr % TI_K3_INTA_GCNTRTI_STRIDE) >= 8) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-inta %u: GCNTRTI read of 0x%"
                      HWADDR_PRIx ", no register\n", s->tisci_dev_id, addr);
        return 0;
    }
    return (addr & 4) ? 0 : s->count[j];
}

static void ti_k3_inta_gcntrti_write(void *opaque, hwaddr addr, uint64_t val,
                                     unsigned size)
{
    TIK3IntaState *s = opaque;
    uint32_t j = addr / TI_K3_INTA_GCNTRTI_STRIDE;
    uint32_t dec = val;

    if (j >= s->num_gevi || (addr % TI_K3_INTA_GCNTRTI_STRIDE) >= 8) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-inta %u: GCNTRTI write of 0x%"
                      HWADDR_PRIx ", no register\n", s->tisci_dev_id, addr);
        return;
    }
    if (addr & 4) {
        return;
    }
    if (dec > s->count[j]) {
        /* TRM: "non-deterministic results"; the model stops at 0. */
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-inta %u: GEVI_COUNT_%u ack %u "
                      "above the count %u\n", s->tisci_dev_id, j, dec,
                      s->count[j]);
        dec = s->count[j];
    }
    if (dec && s->count[j]) {
        s->count[j] -= dec;
        trace_ti_k3_inta_count(s->tisci_dev_id, j, s->count[j]);
        if (!s->count[j]) {
            ti_k3_inta_count_egress(s, j, false, 0);
        }
    }
}

static const MemoryRegionOps ti_k3_inta_cfg_ops = {
    .read = ti_k3_inta_cfg_read,
    .write = ti_k3_inta_cfg_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 8 },
    .impl = { .min_access_size = 4, .max_access_size = 8 },
};

static const MemoryRegionOps ti_k3_inta_imap_ops = {
    .read = ti_k3_inta_imap_read,
    .write = ti_k3_inta_imap_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 8 },
    .impl = { .min_access_size = 4, .max_access_size = 8 },
};

static const MemoryRegionOps ti_k3_inta_map_ops = {
    .read = ti_k3_inta_map_read,
    .write = ti_k3_inta_map_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 8 },
    .impl = { .min_access_size = 4, .max_access_size = 8 },
};

static const MemoryRegionOps ti_k3_inta_gcntrti_ops = {
    .read = ti_k3_inta_gcntrti_read,
    .write = ti_k3_inta_gcntrti_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 8 },
    .impl = { .min_access_size = 4, .max_access_size = 8 },
};

/*
 * The ALIAS64K copies (TRM memory map NAVSS0_ALIAS64K_*_CFG_INTR and
 * _GCNTRTI, 03-2-memory-maps.md l.1348-1351; sheets 186/187/213
 * ALIAS64K_* rows with the same registers and resets): the same
 * registers, one VINT (or counter) per 64 KiB instead of per 4 KiB, so a
 * hypervisor can hand single VINTs to guests by page. Offsets past the
 * first 4 KiB of each 64 KiB read 0 and are logged by the 4 KiB handler.
 */
static hwaddr ti_k3_inta_64k(hwaddr addr, uint32_t stride)
{
    hwaddr off = addr & 0xffff;

    return (addr >> 16) * stride + (off < stride ? off : stride - 8);
}

static uint64_t ti_k3_inta_intr64k_read(void *opaque, hwaddr addr,
                                        unsigned size)
{
    if ((addr & 0xffff) >= TI_K3_INTA_VINT_STRIDE) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-inta: INTR alias64k read of 0x%"
                      HWADDR_PRIx ", no register\n", addr);
        return 0;
    }
    return ti_k3_inta_read(opaque, ti_k3_inta_64k(addr, TI_K3_INTA_VINT_STRIDE),
                           size);
}

static void ti_k3_inta_intr64k_write(void *opaque, hwaddr addr, uint64_t val,
                                     unsigned size)
{
    if ((addr & 0xffff) >= TI_K3_INTA_VINT_STRIDE) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-inta: INTR alias64k write of "
                      "0x%" HWADDR_PRIx ", no register\n", addr);
        return;
    }
    ti_k3_inta_write(opaque, ti_k3_inta_64k(addr, TI_K3_INTA_VINT_STRIDE), val,
                     size);
}

static uint64_t ti_k3_inta_gcntrti64k_read(void *opaque, hwaddr addr,
                                           unsigned size)
{
    if ((addr & 0xffff) >= TI_K3_INTA_GCNTRTI_STRIDE) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-inta: GCNTRTI alias64k read of "
                      "0x%" HWADDR_PRIx ", no register\n", addr);
        return 0;
    }
    return ti_k3_inta_gcntrti_read(opaque,
                                   ti_k3_inta_64k(addr,
                                                  TI_K3_INTA_GCNTRTI_STRIDE),
                                   size);
}

static void ti_k3_inta_gcntrti64k_write(void *opaque, hwaddr addr,
                                        uint64_t val, unsigned size)
{
    if ((addr & 0xffff) >= TI_K3_INTA_GCNTRTI_STRIDE) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-inta: GCNTRTI alias64k write "
                      "of 0x%" HWADDR_PRIx ", no register\n", addr);
        return;
    }
    ti_k3_inta_gcntrti_write(opaque,
                             ti_k3_inta_64k(addr, TI_K3_INTA_GCNTRTI_STRIDE),
                             val, size);
}

static const MemoryRegionOps ti_k3_inta_intr64k_ops = {
    .read = ti_k3_inta_intr64k_read,
    .write = ti_k3_inta_intr64k_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 1,
    .impl.max_access_size = 8,
};

static const MemoryRegionOps ti_k3_inta_gcntrti64k_ops = {
    .read = ti_k3_inta_gcntrti64k_read,
    .write = ti_k3_inta_gcntrti64k_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 8,
    .impl.min_access_size = 4,
    .impl.max_access_size = 8,
};

static void ti_k3_inta_reset_hold(Object *obj, ResetType type)
{
    TIK3IntaState *s = TI_K3_INTA(obj);

    if (!s->enable) {
        return;
    }
    memset(s->enable, 0, s->num_vints * sizeof(*s->enable));
    memset(s->status, 0, s->num_vints * sizeof(*s->status));
    memset(s->out_level, 0, s->num_vints);
    memset(s->ev_vint, 0xff, s->num_events * sizeof(*s->ev_vint));
    memset(s->ev_bit, 0, s->num_events);
    memset(s->ev_level, 0, s->num_events);
    memset(s->imap, 0, s->num_events * sizeof(*s->imap));
    memset(s->count, 0, s->num_gevi * sizeof(*s->count));
    memset(s->levi_level, 0, s->num_levi);
    memset(s->unmap_level, 0, s->map[TI_K3_INTA_MAP_UNMAP].num);
    for (int i = 0; i < TI_K3_INTA_MAP_NUM; i++) {
        for (uint32_t j = 0; j < s->map[i].num; j++) {
            s->map[i].reg[j] = s->map[i].reset;
        }
    }
}

static void ti_k3_inta_reset_exit(Object *obj, ResetType type)
{
    TIK3IntaState *s = TI_K3_INTA(obj);

    for (uint32_t v = 0; v < s->num_vints; v++) {
        qemu_set_irq(s->out[v], 0);
    }
}

static void ti_k3_inta_realize(DeviceState *dev, Error **errp)
{
    TIK3IntaState *s = TI_K3_INTA(dev);

    if (s->num_vints < 1 || s->num_vints > TI_K3_INTA_MAX_VINTS) {
        error_setg(errp, "ti-k3-inta: num-vints must be 1..%u",
                   TI_K3_INTA_MAX_VINTS);
        return;
    }
    if (s->num_events < 1 || s->num_events > TI_K3_INTA_MAX_EVENTS ||
        (uint64_t)s->event_base + s->num_events > TI_K3_EVENT_NONE) {
        error_setg(errp, "ti-k3-inta: event-base + num-events must be "
                   "1..0x%x", TI_K3_EVENT_NONE);
        return;
    }
    s->enable = g_new0(uint64_t, s->num_vints);
    s->status = g_new0(uint64_t, s->num_vints);
    s->out_level = g_new0(uint8_t, s->num_vints);
    s->ev_vint = g_new(uint16_t, s->num_events);
    memset(s->ev_vint, 0xff, s->num_events * sizeof(*s->ev_vint));
    s->ev_bit = g_new0(uint8_t, s->num_events);
    s->ev_level = g_new0(uint8_t, s->num_events);
    s->out = g_new0(qemu_irq, s->num_vints);
    qdev_init_gpio_out(dev, s->out, s->num_vints);
    s->levi_level = g_new0(uint8_t, MAX(s->num_levi, 1));
    if (s->num_levi) {
        qdev_init_gpio_in_named(dev, ti_k3_inta_levi, "levi", s->num_levi);
    }
    memory_region_init_io(&s->iomem, OBJECT(s), &ti_k3_inta_ops, s,
                          TYPE_TI_K3_INTA,
                          (uint64_t)s->num_vints * TI_K3_INTA_VINT_STRIDE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);

    /* MMIO 1-7: CFG, IMAP, UNMAP, GCNTCFG, L2G, MCAST, GCNTRTI. */
    s->imap = g_new0(uint64_t, s->num_events);
    s->count = g_new0(uint32_t, MAX(s->num_gevi, 1));
    memory_region_init_io(&s->cfg_mr, OBJECT(s), &ti_k3_inta_cfg_ops, s,
                          TYPE_TI_K3_INTA "-cfg", 0x20);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->cfg_mr);
    memory_region_init_io(&s->imap_mr, OBJECT(s), &ti_k3_inta_imap_ops, s,
                          TYPE_TI_K3_INTA "-imap",
                          pow2ceil((uint64_t)s->num_events * 8));
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->imap_mr);
    for (int i = 0; i < TI_K3_INTA_MAP_NUM; i++) {
        static const char *const names[] = {
            "UNMAP", "GEVI_MAP", "LEVI_MAP", "GEVI_MCMAP",
        };
        TIK3IntaMap *m = &s->map[i];
        uint64_t mode = s->map_irqmode ? 1ULL << 31 : 0;

        m->s = s;
        m->name = names[i];
        /*
         * GEVI_MAP, LEVI_MAP and GEVI_MCMAP 32 bytes apart: the TRM memory
         * map's region sizes are the power of two over count x 32 B in all
         * six cases (main GCNTCFG 16 KB / 512, L2G 8 KB / 132, MCAST 16 KB
         * / 512; MCU GCNT 8 KB / 256, I2G 512 B / 12, MCAST 4 KB / 128,
         * 03-2-memory-maps.md l.900-906, 3459-3466); a reading, the sheets
         * give "+ formula". UNMAP 8 bytes (UENTRY0-5 at 3000h-8FFFh).
         */
        /* HW-VERIFY(dma): the INTA map registers GEVI_MAP_j, LEVI_MAP_j and GEVI_MCMAP_j lie 32 bytes apart (register j at region base + 20h*j: main GCNTCFG 0x31040000, L2G 0x31100000, MCAST 0x31110000; MCU GCNT 0x28480000, I2G 0x28570000, MCAST 0x28580000); TI: workbook sheets 213 and 212 give their offsets only as "+ formula"; the TRM memory map's region sizes (main 16 KB for 512, 8 KB for 132, 16 KB for 512; MCU 8 KB for 256, 512 B for 12, 4 KB for 128) fit 32 bytes per register in all six; check: the regions belong to the DMSC, so by JTAG on the SMS core (or from the MCU R5 if the firewall lets it): write 1234h to 0x31100020 and read 0x31100000 to 0x3110003F: the value at +20h only, with LEVI_MAP_0 at +0h still FFFFh, means the model is right; the value showing as LEVI_MAP_4 of an 8-byte layout means it is not */
        m->stride = i == TI_K3_INTA_MAP_UNMAP ? 8 : 32;
        m->reset = 0xffff;
        m->mask = 0xffff | mode;
        switch (i) {
        case TI_K3_INTA_MAP_UNMAP:
            m->first = TI_K3_INTA_UNMAP_FIRST;
            m->num = s->num_unmap ? TI_K3_INTA_UNMAP_SLOTS : 0;
            break;
        case TI_K3_INTA_MAP_GCNTCFG:
            m->num = s->num_gevi;
            break;
        case TI_K3_INTA_MAP_L2G:
            /* LEVI_MAP MODE 31 on both INTAs (sheets 213 l.55, 212 l.21) */
            m->num = s->num_levi;
            m->mask = 0x8000ffff;
            break;
        case TI_K3_INTA_MAP_MCAST:
            m->num = s->num_mevi;
            m->reset = 0xffff0000ffffULL;
            m->mask = 0xffff0000ffffULL | mode | (mode << 32);
            break;
        }
        m->reg = g_new0(uint64_t, MAX(m->num, 1));
        memory_region_init_io(&m->mr, OBJECT(s), &ti_k3_inta_map_ops, m,
                              m->name,
                              pow2ceil(MAX((uint64_t)m->first +
                                           (uint64_t)m->num * m->stride,
                                           0x200)));
        sysbus_init_mmio(SYS_BUS_DEVICE(s), &m->mr);
    }
    s->unmap_level = g_new0(uint8_t, MAX(s->map[TI_K3_INTA_MAP_UNMAP].num, 1));
    if (s->map[TI_K3_INTA_MAP_UNMAP].num) {
        qdev_init_gpio_in_named(dev, ti_k3_inta_unmapped_in, "unmapped-event",
                                TI_K3_INTA_UNMAP_INDEX0 +
                                s->map[TI_K3_INTA_MAP_UNMAP].num);
    }
    memory_region_init_io(&s->gcntrti_mr, OBJECT(s), &ti_k3_inta_gcntrti_ops,
                          s, TYPE_TI_K3_INTA "-gcntrti",
                          (uint64_t)MAX(s->num_gevi, 1) *
                          TI_K3_INTA_GCNTRTI_STRIDE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->gcntrti_mr);
    /* MMIO 8, 9: the ALIAS64K copies of INTR and GCNTRTI */
    memory_region_init_io(&s->intr64k_mr, OBJECT(s), &ti_k3_inta_intr64k_ops,
                          s, TYPE_TI_K3_INTA "-intr-alias64k",
                          (uint64_t)s->num_vints * 0x10000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->intr64k_mr);
    memory_region_init_io(&s->gcntrti64k_mr, OBJECT(s),
                          &ti_k3_inta_gcntrti64k_ops, s,
                          TYPE_TI_K3_INTA "-gcntrti-alias64k",
                          (uint64_t)MAX(s->num_gevi, 1) * 0x10000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->gcntrti64k_mr);
}

static void ti_k3_inta_finalize(Object *obj)
{
    TIK3IntaState *s = TI_K3_INTA(obj);

    g_free(s->enable);
    g_free(s->status);
    g_free(s->out_level);
    g_free(s->ev_vint);
    g_free(s->ev_bit);
    g_free(s->ev_level);
    g_free(s->out);
    g_free(s->imap);
    g_free(s->count);
    g_free(s->levi_level);
    for (int i = 0; i < TI_K3_INTA_MAP_NUM; i++) {
        g_free(s->map[i].reg);
    }
}

static int ti_k3_inta_post_load(void *opaque, int version_id)
{
    TIK3IntaState *s = opaque;

    for (uint32_t i = 0; i < s->num_events; i++) {
        if (s->ev_vint[i] >= s->num_vints ||
            s->ev_bit[i] >= TI_K3_INTA_BITS_PER_VINT) {
            s->ev_vint[i] = TI_K3_INTA_NO_VINT;
            s->ev_bit[i] = 0;
        }
        s->ev_level[i] = !!s->ev_level[i];
    }
    for (uint32_t n = 0; n < s->num_levi; n++) {
        s->levi_level[n] = !!s->levi_level[n];
    }
    for (uint32_t v = 0; v < s->num_vints; v++) {
        s->out_level[v] = !!(s->status[v] & s->enable[v]);
    }
    return 0;
}

static const VMStateDescription vmstate_ti_k3_inta = {
    .name = TYPE_TI_K3_INTA,
    .version_id = 3,
    .minimum_version_id = 3,
    .post_load = ti_k3_inta_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_VARRAY_UINT32(enable, TIK3IntaState, num_vints, 0,
                              vmstate_info_uint64, uint64_t),
        VMSTATE_VARRAY_UINT32(status, TIK3IntaState, num_vints, 0,
                              vmstate_info_uint64, uint64_t),
        VMSTATE_VARRAY_UINT32(ev_vint, TIK3IntaState, num_events, 0,
                              vmstate_info_uint16, uint16_t),
        VMSTATE_VARRAY_UINT32(ev_bit, TIK3IntaState, num_events, 0,
                              vmstate_info_uint8, uint8_t),
        VMSTATE_VARRAY_UINT32(ev_level, TIK3IntaState, num_events, 0,
                              vmstate_info_uint8, uint8_t),
        VMSTATE_VARRAY_UINT32(imap, TIK3IntaState, num_events, 0,
                              vmstate_info_uint64, uint64_t),
        VMSTATE_VARRAY_UINT32(count, TIK3IntaState, num_gevi, 0,
                              vmstate_info_uint32, uint32_t),
        VMSTATE_VARRAY_UINT32(map[0].reg, TIK3IntaState, map[0].num, 0,
                              vmstate_info_uint64, uint64_t),
        VMSTATE_VARRAY_UINT32(map[1].reg, TIK3IntaState, map[1].num, 0,
                              vmstate_info_uint64, uint64_t),
        VMSTATE_VARRAY_UINT32(map[2].reg, TIK3IntaState, map[2].num, 0,
                              vmstate_info_uint64, uint64_t),
        VMSTATE_VARRAY_UINT32(map[3].reg, TIK3IntaState, map[3].num, 0,
                              vmstate_info_uint64, uint64_t),
        VMSTATE_VARRAY_UINT32(levi_level, TIK3IntaState, num_levi, 0,
                              vmstate_info_uint8, uint8_t),
        VMSTATE_VARRAY_UINT32(unmap_level, TIK3IntaState, map[0].num, 0,
                              vmstate_info_uint8, uint8_t),
        VMSTATE_END_OF_LIST()
    },
};

static const Property ti_k3_inta_props[] = {
    DEFINE_PROP_UINT32("num-vints", TIK3IntaState, num_vints, 256),
    DEFINE_PROP_UINT32("num-events", TIK3IntaState, num_events, 4608),
    DEFINE_PROP_UINT32("event-base", TIK3IntaState, event_base, 0),
    DEFINE_PROP_UINT16("tisci-dev-id", TIK3IntaState, tisci_dev_id, 0),
    /*
     * Defaults: NAVSS0_UDMASS_INTA_0 (sheet 213 l.2-17; TRM Table 10-136:
     * GEVI 512, LEVI 132, MEVI 512). AUXCAP's register reset reads
     * 1020020000840210h, its GEVI_CNT field 200h: the fields are used.
     */
    DEFINE_PROP_UINT32("revision", TIK3IntaState, revision, 0x66961101),
    DEFINE_PROP_UINT32("num-gevi", TIK3IntaState, num_gevi, 512),
    DEFINE_PROP_UINT32("num-levi", TIK3IntaState, num_levi, 132),
    DEFINE_PROP_UINT32("num-mevi", TIK3IntaState, num_mevi, 512),
    DEFINE_PROP_UINT32("num-unmap", TIK3IntaState, num_unmap, 0x1020),
    DEFINE_PROP_BOOL("map-irqmode", TIK3IntaState, map_irqmode, true),
    /*
     * Global event ranges of the multicast (MEVT) and counter (GEVT)
     * inputs: TISCI 12.02.03 J784S4 "Global Events" (main INTA 32768 and
     * 36864, MCU INTA 34816 and 39936).
     */
    DEFINE_PROP_UINT32("mevt-base", TIK3IntaState, mevt_base, 32768),
    DEFINE_PROP_UINT32("gevt-base", TIK3IntaState, gevt_base, 36864),
};

static void ti_k3_inta_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = ti_k3_inta_realize;
    dc->vmsd = &vmstate_ti_k3_inta;
    rc->phases.hold = ti_k3_inta_reset_hold;
    rc->phases.exit = ti_k3_inta_reset_exit;
    device_class_set_props(dc, ti_k3_inta_props);
}

static const TypeInfo ti_k3_inta_types[] = {
    {
        .name = TYPE_TI_K3_INTA,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3IntaState),
        .instance_finalize = ti_k3_inta_finalize,
        .class_init = ti_k3_inta_class_init,
    },
};

DEFINE_TYPES(ti_k3_inta_types)
