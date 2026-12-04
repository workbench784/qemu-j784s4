/*
 * TI K3 ring accelerator (classic RINGACC), as on the J784S4 NAVSS
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * See hw/dma/ti-k3-ringacc.c for the provenance and limits of this model.
 * TRM SPRUJ52E §10.2.4: RT 0x1000 per ring (DB 0x10, OCC 0x18, INDX 0x1c,
 * HWOCC 0x20, HWINDX 0x24), FIFOS 0x1000 per ring (head 0x0, tail 0x200,
 * peek-head 0x400, peek-tail 0x600; data right-justified in each 512-byte
 * window), CFG 0x100 per ring (BA_LO 0x40, BA_HI 0x44, SIZE 0x48, EVENT
 * 0x4c, ORDERID 0x50; firmware-only), GCFG (REVISION), proxy GCFG.
 *
 * Interface (shared by the UDMAP and DMSC models):
 *  - properties "num-rings" (1024 main, 286 MCU), "tisci-dev-id" (315 main,
 *    328 MCU), "revision", "proxy-pid", "proxy-config", and a link
 *    "inta" (TYPE_TI_K3_INTA) for the ring events;
 *  - sysbus MMIO regions: 0 RT, 1 FIFOS, 2 proxy GCFG, 3 proxy target,
 *    4 CFG, 5 GCFG (Linux's reg-names order: "rt", "fifos", "proxy_gcfg",
 *    "proxy_target", "cfg", and the GCFG the series' map names), 6 the
 *    proxy buffer (PROXY_BUF DATA_j), 7 the monitors, 8 PROXY_EVT_REG_j,
 *    9 the ISC (RING_CONTROL/CONTROL2, 0x20 per ring);
 *  - ring memory is guest memory at the ring's base, read and written with
 *    address_space_memory (asel is stored, not used);
 *  - the calls below.
 *
 * A ring's event: one "up" (occupancy 0 -> >0) and one "down" (>0 -> 0)
 * to the INTA at the global event in its EVENT register, from guest
 * FIFO and doorbell accesses and from the hardware side alike. With an
 * event route set (ti_k3_ringacc_set_route()) the event goes there, and
 * the route gives it to the INTA whose event range holds the number;
 * else to the "inta" link.
 */

#ifndef HW_DMA_TI_K3_RINGACC_H
#define HW_DMA_TI_K3_RINGACC_H

#include "hw/core/sysbus.h"
#include "qom/object.h"
#include "hw/misc/ti-k3-cbass-isc.h"

#define TYPE_TI_K3_RINGACC "ti-k3-ringacc"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3RingaccState, TI_K3_RINGACC)

/* RING_SIZE.QMODE (TRM) and TISCI's ring mode field alike. */
#define TI_K3_RING_MODE_RING        0
#define TI_K3_RING_MODE_MESSAGE     1
#define TI_K3_RING_MODE_CREDENTIALS 2
#define TI_K3_RING_MODE_QM          3

/*
 * TISCI_MSG_RM_RING_CFG's valid_params bits (Linux
 * include/linux/soc/ti/ti_sci_protocol.h, TI_SCI_MSG_VALUE_RM_RING_*).
 */
#define TI_K3_RING_CFG_ADDR_LO      (1U << 0)
#define TI_K3_RING_CFG_ADDR_HI      (1U << 1)
#define TI_K3_RING_CFG_COUNT        (1U << 2)
#define TI_K3_RING_CFG_MODE         (1U << 3)
#define TI_K3_RING_CFG_SIZE         (1U << 4)
#define TI_K3_RING_CFG_ORDER_ID     (1U << 5)
#define TI_K3_RING_CFG_VIRTID       (1U << 6)
#define TI_K3_RING_CFG_ASEL         (1U << 7)

/* The fields of TISCI_MSG_RM_RING_CFG, as the firmware applies them. */
typedef struct TIK3RingCfg {
    uint32_t valid;     /* TI_K3_RING_CFG_* */
    uint64_t base;      /* addr_hi:addr_lo */
    uint32_t count;     /* elements, 20 bits */
    uint8_t mode;       /* TI_K3_RING_MODE_* */
    uint8_t size;       /* element size code: 4 << size bytes, 0..6 */
    uint8_t order_id;
    uint16_t virtid;
    uint8_t asel;
} TIK3RingCfg;

/*
 * Apply RM_RING_CFG to ring @ring: only the fields @cfg->valid names
 * change. Writing the size (count, mode or element size) resets the ring
 * (occupancy and indices to 0, a down event if it was non-empty), as a
 * RING_SIZE write does (TRM). False if @ring is out of range or a field
 * is invalid (QM mode, size code > 6); nothing changes then.
 */
bool ti_k3_ringacc_ring_cfg(TIK3RingaccState *s, uint32_t ring,
                            const TIK3RingCfg *cfg);

/*
 * Set ring @ring's EVENT register to global event @gevt
 * (TI_K3_EVENT_NONE: no event), as the firmware does for RM_IRQ_SET with
 * the ring accelerator as the source. A non-empty ring sends its up event
 * to the new @gevt at once. False if @ring is out of range.
 */
bool ti_k3_ringacc_set_event(TIK3RingaccState *s, uint32_t ring,
                             uint32_t gevt);

/*
 * Ring @ring's EVENT register: the global event it sends, or
 * TI_K3_EVENT_NONE (also if @ring is out of range).
 */
uint32_t ti_k3_ringacc_get_event(TIK3RingaccState *s, uint32_t ring);

/*
 * Ring monitor @mon set up by the system firmware (TISCI RM_RING_MON_CFG,
 * rm_ra.html: the monitor registers are read-only to the host): the fields
 * whose bit is set in @valid (0 source, 1 mode, 2 queue, 3 data0, 4 data1)
 * are written into MON_CONTROL, MON_QUEUE, MON_DATA0/1 and the monitor is
 * set up again. False if @mon is out of range.
 */
bool ti_k3_ringacc_mon_cfg(TIK3RingaccState *s, uint32_t mon, uint32_t valid,
                           uint32_t source, uint32_t mode, uint32_t queue,
                           uint32_t data0, uint32_t data1);

/*
 * The global event (MON_CONTROL EVT) of ring monitor @mon, programmed by
 * the system firmware at RM_IRQ_SET / RELEASE (TI_K3_EVENT_NONE: none).
 */
bool ti_k3_ringacc_mon_set_event(TIK3RingaccState *s, uint32_t mon,
                                 uint32_t gevt);

/* Occupancy of ring @ring in elements; 0 if out of range. */
uint32_t ti_k3_ringacc_occ(TIK3RingaccState *s, uint32_t ring);

/*
 * The hardware side (UDMAP): pop the element at the head of ring @ring
 * into @elem, or push @elem at its tail. Only the low 8 bytes of an
 * element are carried (UDMA rings use 8-byte elements; a larger element
 * is zero-filled above them on push and truncated on pop). False if
 * @ring is out of range or not configured, empty on pop, or full on push.
 */
bool ti_k3_ringacc_hw_pop(TIK3RingaccState *s, uint32_t ring,
                          uint64_t *elem);
bool ti_k3_ringacc_hw_push(TIK3RingaccState *s, uint32_t ring,
                           uint64_t elem);

/*
 * The same with an element of any size (pass-by-value TRs are 64-byte
 * elements, their responses 4-byte ones): pop the head element's first
 * @len bytes into @buf (zero-filled past the element size), or push @len
 * bytes of @buf as one element (only min(@len, element size) bytes are
 * written). ti_k3_ringacc_elem_size(): the ring's element size in bytes,
 * 0 if @ring is out of range or not configured.
 */
bool ti_k3_ringacc_hw_pop_buf(TIK3RingaccState *s, uint32_t ring,
                              uint8_t *buf, uint32_t len);
/* A bus master's burst into a ring's FIFO window (secure proxy target) */
MemTxResult ti_k3_ringacc_bus_burst(TIK3RingaccState *s, uint32_t ring,
                                    bool write, uint8_t *buf, uint32_t len,
                                    MemTxAttrs attrs);
bool ti_k3_ringacc_hw_push_buf(TIK3RingaccState *s, uint32_t ring,
                               const uint8_t *buf, uint32_t len);
uint32_t ti_k3_ringacc_elem_size(TIK3RingaccState *s, uint32_t ring);

/*
 * The SoC's global event route for ring events: @gevt up or down to the
 * INTA whose SEVT range holds it. Set, it replaces the "inta" link, and
 * the DMSC accepts an event map to any INTA (RM_IRQ_SET's ia_id) whose
 * range holds the event (ti_k3_ringacc_has_route()).
 */
typedef void TIK3RingEventRoute(void *opaque, uint32_t gevt, bool up);
void ti_k3_ringacc_set_route(TIK3RingaccState *s, TIK3RingEventRoute *fn,
                             void *opaque);
bool ti_k3_ringacc_has_route(TIK3RingaccState *s);

/*
 * The proxy's target access (TRM 10.2.5.2.7): the burst a proxy sends to
 * (or reads from) a queue's FIFO window, at @addr = @fifo_base + queue *
 * 0x1000 + the window offset, @size bytes, carries the attributes of the
 * host's final byte write or first read, and the SoC's firewalls check it
 * as that host's: MEMTX_OK lets it reach the queue, anything else drops it.
 * NULL (the default): no check.
 */
typedef MemTxResult TIK3RingTargetCheck(void *opaque, hwaddr addr,
                                        unsigned size, bool write,
                                        MemTxAttrs attrs);
void ti_k3_ringacc_set_target_check(TIK3RingaccState *s,
                                    TIK3RingTargetCheck *fn, void *opaque,
                                    hwaddr fifo_base);

/*
 * The credentials (Priv-ID, secure, privilege) of an access with @attrs to
 * @addr as the SoC's firewalls see them; false: none to keep. With it set
 * (and a "route-id"), a ring memory access for a push or pop keeps the
 * pusher's or popper's credentials, replacing only address and Route ID
 * (TRM SPRUJ52E 10.2.4.2.2.4-8), the ring's ISC region (RING_CONTROL,
 * ENABLE 0xA) applied on top; a hardware-side push or pop (the UDMAP) has
 * the ring accelerator's own, with the ISC region applied. NULL (the
 * default): the ring accelerator's Route ID only.
 */
typedef bool TIK3RingCreds(void *opaque, MemTxAttrs attrs, bool write,
                           hwaddr addr, TIK3CbassIscAttrs *c);
void ti_k3_ringacc_set_creds(TIK3RingaccState *s, TIK3RingCreds *fn,
                             void *opaque);

/*
 * Called after the guest (a FIFO tail write, or a ring-mode doorbell)
 * makes ring @ring's occupancy grow: the UDMAP's cue to look at its
 * submission rings. One callback per ring accelerator; NULL to remove.
 */
typedef void TIK3RingNotify(void *opaque, uint32_t ring);
void ti_k3_ringacc_set_notify(TIK3RingaccState *s, TIK3RingNotify *fn,
                              void *opaque);

/*
 * The ring accelerator's trace output (TRM 10.2.4.2.5.7): each trace
 * message TRACE_CTL selects, @n 32-bit words (header, queue word, the
 * optional message data). One sink per ring accelerator; NULL to remove.
 */
typedef void TIK3RingTraceSink(void *opaque, const uint32_t *words,
                               unsigned n);
void ti_k3_ringacc_set_trace_sink(TIK3RingaccState *s, TIK3RingTraceSink *fn,
                                  void *opaque);

#endif /* HW_DMA_TI_K3_RINGACC_H */
