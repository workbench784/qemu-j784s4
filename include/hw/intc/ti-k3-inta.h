/*
 * TI K3 interrupt aggregator (INTA), as on the J784S4 NAVSS
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * See hw/intc/ti-k3-inta.c for the provenance and limits of this model.
 * Register map from TI's J784S4 TRM SPRUJ52E §10.2.7 and its register
 * sheet (NAVSS0_UDMASS_INTA_0): 64-bit registers at 0x1000 per VINT:
 * ENABLE_SET 0x0, ENABLE_CLEAR 0x8, STATUS_SET 0x10, STATUS_CLEAR 0x18,
 * STATUSM 0x20, all reset 0.
 *
 * Interface (shared by the ring accelerator, UDMAP and DMSC models):
 *  - properties "num-vints" (256 on main NAVSS), "num-events" (the global
 *    events the INTA takes, counted from "event-base"), "event-base",
 *    "tisci-dev-id" (321 on main NAVSS, for the DMSC's lookup);
 *  - sysbus MMIO region 0: the VINT register region (Linux's "intr");
 *    the CFG, IMAP, UNMAP and the other firmware-only regions are not
 *    exposed (the DMSC model programs the state through the calls below);
 *  - unnamed qdev GPIO outputs 0 .. num-vints - 1: VINTR_PEND[v], a level,
 *    the OR over the 64 bits of STATUS & ENABLE; wired to the NAVSS
 *    interrupt router's inputs 0 .. 255;
 *  - ti_k3_inta_map_event() / ti_k3_inta_unmap_event() for the firmware
 *    model (RM_IRQ_SET / RM_IRQ_RELEASE, the event-map form);
 *  - ti_k3_inta_event() for event sources.
 *  - named qdev GPIO inputs "levi" 0 .. num-levi - 1: the local event
 *    pins (LEVI_PEND_IN), converted by LEVI_MAP_j to global events;
 *  - the event transport lanes (ETL): ti_k3_inta_etl_event() takes a
 *    global event message into this INTA's SEVT (IMAP steering), MEVT
 *    (multicast) or GEVT (counter) range; the egress messages (L2G,
 *    counter up/down, multicast) go to the fabric function the SoC sets
 *    with ti_k3_inta_set_fabric() (TI's "external event switch fabric",
 *    TRM SPRUJ52E 10.2.7.2.2.6-8), which hands each to the INTA whose
 *    range holds it.
 *
 * Event numbers are TISCI global event ids (the "global_event" field of
 * RM_IRQ_SET), not indices into the INTA.
 */

#ifndef HW_INTC_TI_K3_INTA_H
#define HW_INTC_TI_K3_INTA_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_INTA "ti-k3-inta"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3IntaState, TI_K3_INTA)

/* No event: the reset value of the event registers of TI's K3 sources. */
#define TI_K3_EVENT_NONE            0xffffU

#define TI_K3_INTA_VINT_STRIDE      0x1000
#define TI_K3_INTA_REG_ENABLE_SET   0x00
#define TI_K3_INTA_REG_ENABLE_CLEAR 0x08
#define TI_K3_INTA_REG_STATUS_SET   0x10
#define TI_K3_INTA_REG_STATUS_CLEAR 0x18
#define TI_K3_INTA_REG_STATUSM      0x20
#define TI_K3_INTA_BITS_PER_VINT    64

/*
 * Map global event @gevt to status bit @bit of VINT @vint, as TI's
 * firmware does for RM_IRQ_SET with an INTA as the destination. False if
 * @gevt, @vint or @bit is out of range, or @gevt is already mapped
 * (nothing changes). A level already high on @gevt sets the bit at once.
 */
bool ti_k3_inta_map_event(TIK3IntaState *s, uint32_t gevt, uint32_t vint,
                          uint32_t bit);

/* Whether global event @gevt is mapped to status bit @bit of VINT @vint. */
bool ti_k3_inta_event_mapped(TIK3IntaState *s, uint32_t gevt, uint32_t vint,
                             uint32_t bit);

/*
 * Undo ti_k3_inta_map_event(): clear the bit and the map. False if @gevt
 * is not mapped to @vint and @bit (nothing changes).
 */
bool ti_k3_inta_unmap_event(TIK3IntaState *s, uint32_t gevt, uint32_t vint,
                            uint32_t bit);

/*
 * Set (@on) or clear the enable of status bit @bit of VINT @vint, as the
 * ENABLE_SET / ENABLE_CLEAR registers do; the VINT's line follows. TI's
 * firmware enables a status bit when RM_IRQ_SET maps an event to it.
 */
void ti_k3_inta_set_enable(TIK3IntaState *s, uint32_t vint, uint32_t bit,
                           bool on);

/*
 * An event source's level for global event @gevt changed: true for TI's
 * "up" event (sets the mapped status bit), false for "down" (clears it).
 * Sources call this only on a change (for a ring: occupancy 0 -> >0 and
 * >0 -> 0). An unmapped or out-of-range @gevt is traced and its level
 * kept, so a later map sees it.
 */
void ti_k3_inta_event(TIK3IntaState *s, uint32_t gevt, bool level);

/*
 * The SoC's event switch fabric: deliver global event message @gevt (up
 * or down, count @cnt) to its destination; @hops counts the INTA
 * re-entries, for a loop guard.
 */
typedef void (*TIK3IntaFabricFn)(void *opaque, uint32_t gevt, bool up,
                                 uint32_t cnt, unsigned hops);

void ti_k3_inta_set_fabric(TIK3IntaState *s, TIK3IntaFabricFn fn,
                           void *opaque);

/*
 * A global event message from the fabric. False (nothing done) if @gevt
 * is in none of this INTA's SEVT, MEVT and GEVT ranges.
 */
bool ti_k3_inta_etl_event(TIK3IntaState *s, uint32_t gevt, bool up,
                          uint32_t cnt, unsigned hops);

/*
 * An unmapped event message (TI CSL cslr_intaggr_v0.h "Unmapped Event to
 * Interrupt Mapping Registers"; workbook sheet 213 UENTRY0-5_MAP_j): a
 * source with no global event of its own (the CSI BCDMA's channel and
 * ring events, Linux "ti,unmapped-event-sources") sends its event index
 * @index; the INTA sends it on as UNMAP[@index] UMAPIDX (0xFFFF: dropped)
 * or, with IRQMODE, sets (up) or clears (down) that VINT bit. False if
 * @index has no UNMAP register on this INTA. Also the named GPIO input
 * "unmapped-event" n (rising edge up, falling edge down).
 */
bool ti_k3_inta_unmapped_event(TIK3IntaState *s, uint32_t index, bool up);

/*
 * Firmware's write of UNMAP[@index] (what SYSFW's RM_IRQ_SET does for an
 * unmapped source): UMAPIDX = @gevt, IRQMODE 0; TI_K3_EVENT_NONE clears
 * it. False if @index has no UNMAP register.
 */
bool ti_k3_inta_set_unmap(TIK3IntaState *s, uint32_t index, uint32_t gevt);

/* Hops past this are dropped as a loop (logged). */
#define TI_K3_INTA_MAX_HOPS 16

#endif /* HW_INTC_TI_K3_INTA_H */
