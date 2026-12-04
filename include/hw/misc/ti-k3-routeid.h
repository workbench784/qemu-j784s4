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
/*
 * Set with a Route ID: the access carries its own credentials, Priv-ID in
 * MemTxAttrs.pid, secure in .secure, privilege as !.user, as a master that
 * replaced only the Route ID (and the address) of another's access left
 * them, with its ISC already applied (a ring accelerator's ring memory
 * access for a push or pop, TRM SPRUJ52E 10.2.4.2.2.4-8).
 */
#define TI_K3_ROUTEID_CREDS 0x4000

/*
 * Set with a Route ID and not TI_K3_ROUTEID_CREDS: the access carries the
 * channel number its master gives it (a ring accelerator's ring memory
 * access: the ring number), bits 7:0 in MemTxAttrs.pid and bit 8 in
 * requester_id bit 12, read by an ISC region in channel mode (CH_MODE,
 * TRM SPRUJ52E 3.2.3.1). Channels 0-511 only.
 */
#define TI_K3_ROUTEID_CHAN      0x2000
#define TI_K3_ROUTEID_CHAN_HI   0x1000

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

/*
 * @base with Route ID @rid and the credentials @privid, @secure, @priv
 * kept (TI_K3_ROUTEID_CREDS).
 */
static inline MemTxAttrs ti_k3_routeid_creds_attrs(MemTxAttrs base,
                                                   uint16_t rid,
                                                   uint8_t privid,
                                                   bool secure, bool priv)
{
    base = ti_k3_routeid_attrs(base, rid);
    base.requester_id |= TI_K3_ROUTEID_CREDS;
    base.pid = privid;
    base.secure = secure;
    base.user = !priv;
    return base;
}

/* True and the kept Priv-ID in @privid if @attrs carry credentials. */
static inline bool ti_k3_routeid_creds(MemTxAttrs attrs, uint8_t *privid)
{
    const uint16_t both = TI_K3_ROUTEID_VALID | TI_K3_ROUTEID_CREDS;

    if (attrs.unspecified || (attrs.requester_id & both) != both) {
        return false;
    }
    *privid = attrs.pid;
    return true;
}

/* @attrs (with a Route ID, no credentials) carrying channel @chan. */
static inline MemTxAttrs ti_k3_routeid_chan_attrs(MemTxAttrs attrs,
                                                  uint16_t chan)
{
    attrs.requester_id |= TI_K3_ROUTEID_CHAN;
    if (chan & 0x100) {
        attrs.requester_id |= TI_K3_ROUTEID_CHAN_HI;
    }
    attrs.pid = chan & 0xff;
    return attrs;
}

/* True and the channel number in @chan if @attrs carry one. */
static inline bool ti_k3_routeid_chan(MemTxAttrs attrs, uint16_t *chan)
{
    const uint16_t f = TI_K3_ROUTEID_VALID | TI_K3_ROUTEID_CHAN |
                       TI_K3_ROUTEID_CREDS;

    if (attrs.unspecified ||
        (attrs.requester_id & f) != (TI_K3_ROUTEID_VALID |
                                     TI_K3_ROUTEID_CHAN)) {
        return false;
    }
    *chan = attrs.pid |
            (attrs.requester_id & TI_K3_ROUTEID_CHAN_HI ? 0x100 : 0);
    return true;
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

/*
 * A master TI gives no Route ID but the firewalls still tell apart (its
 * initiator firewall): requester_id with this bit and not
 * TI_K3_ROUTEID_VALID, the low bits the TI_K3_INITIATOR_* number.
 */
#define TI_K3_INITIATOR_TAG     0x4000
#define TI_K3_INITIATOR_DRU0    1       /* COMPUTE_CLUSTER0 DRU0 */

static inline MemTxAttrs ti_k3_initiator_attrs(MemTxAttrs base, uint16_t tag)
{
    base.unspecified = false;
    base.requester_id = TI_K3_INITIATOR_TAG | (tag & 0xfff);
    return base;
}

static inline bool ti_k3_initiator_get(MemTxAttrs attrs, uint16_t *tag)
{
    if (attrs.unspecified || (attrs.requester_id & TI_K3_ROUTEID_VALID) ||
        !(attrs.requester_id & TI_K3_INITIATOR_TAG)) {
        return false;
    }
    *tag = attrs.requester_id & 0xfff;
    return true;
}

#endif
