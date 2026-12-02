/*
 * TI K3: a bus master's Route ID in MemTxAttrs
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A Route ID is the 12-bit number a K3 interconnect gives each master's
 * transactions to route the response back (TRM SPRUJ52E 3.2.2: "Each
 * master has one or multiple unique route IDs assigned to it ... There
 * are no software controls for the route ID"); the null-error and
 * firewall loggers record it (EXCEPTION_LOGGING_DATA2 27:16 ROUTEID).
 * The J784S4 values: the TRM appendix's Route ID sheet and Tables 5-72,
 * 5-75 (hw/arm/ti-j784s4-routeid.c.inc).
 *
 * The model carries it in MemTxAttrs.requester_id as 0x8000 | ID. Bit 15
 * says "this is a TI Route ID" (a choice: Route ID 0 is a real one,
 * MSMC0_MST's 0-127, so 0 cannot mean "none"); bits 14:12 stay 0. The
 * only other reader of requester_id on the J784S4 machine is the GICv3
 * ITS (GITS_TRANSLATER takes it as the DeviceID): a DMA write by one of
 * these masters to GITS_TRANSLATER would present DeviceID 0x80xx. No TI
 * software we hold does that (the ITS serves PCIe MSI, PCIe is not
 * modelled); which DeviceID a non-PCIe master gives the GIC-500 ITS on
 * silicon was not searched for.
 */

#ifndef HW_MISC_TI_K3_ROUTEID_H
#define HW_MISC_TI_K3_ROUTEID_H

#include "exec/memattrs.h"

#define TI_K3_ROUTEID_VALID 0x8000
#define TI_K3_ROUTEID_MASK  0xfff

/* @base with Route ID @rid (no longer unspecified). */
static inline MemTxAttrs ti_k3_routeid_attrs(MemTxAttrs base, uint16_t rid)
{
    base.unspecified = false;
    base.requester_id = TI_K3_ROUTEID_VALID | (rid & TI_K3_ROUTEID_MASK);
    return base;
}

/* The requester_id value for Route ID @rid. */
static inline uint16_t ti_k3_routeid_requester(uint16_t rid)
{
    return TI_K3_ROUTEID_VALID | (rid & TI_K3_ROUTEID_MASK);
}

/* True and the Route ID in @rid if @attrs carry one. */
static inline bool ti_k3_routeid_get(MemTxAttrs attrs, uint16_t *rid)
{
    if (attrs.unspecified || !(attrs.requester_id & TI_K3_ROUTEID_VALID)) {
        return false;
    }
    *rid = attrs.requester_id & TI_K3_ROUTEID_MASK;
    return true;
}

#endif
