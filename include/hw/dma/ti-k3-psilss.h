/*
 * TI K3 PSI-L subsystem (PSILSS) MMRs: link status, link-down latch and
 * the link-down event (TRM SPRUJ52E 10.2.9)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * One model for every PSILSS instance (same IP: NAVSS0_PSILSS_0,
 * MCU_NAVSS0_PSILSS_0 and the peripherals' PSILSSs). Properties "pid" and
 * "config" give the instance's PID and CONFIG.ENDPOINTS (register
 * workbook). GPIO in "link"[n], one per endpoint (n < ENDPOINTS): 1 while
 * endpoint n's PSI-L link is up (the endpoint out of reset), 0 while it is
 * down. The link-down event goes out as a global event message through
 * the fabric set with ti_k3_psilss_set_fabric().
 */

#ifndef HW_DMA_TI_K3_PSILSS_H
#define HW_DMA_TI_K3_PSILSS_H

#include "hw/core/sysbus.h"
#include "hw/intc/ti-k3-inta.h"
#include "qom/object.h"

#define TYPE_TI_K3_PSILSS "ti-k3-psilss"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3PsilssState, TI_K3_PSILSS)

/* LINK and DOWN are 32-bit words: at most 32 endpoints per instance */
#define TI_K3_PSILSS_MAX_EP 32

#define TI_K3_PSILSS_PID    0x00
#define TI_K3_PSILSS_CONFIG 0x04
#define TI_K3_PSILSS_EVENT  0x10
#define TI_K3_PSILSS_LINK   0x20
#define TI_K3_PSILSS_DOWN   0x40

/* EVENT.EVT's reset value: no event is sent (see the model) */
#define TI_K3_PSILSS_EVT_NONE 0xffff

struct TIK3PsilssState {
    SysBusDevice parent_obj;
    MemoryRegion mr;
    uint32_t pid;
    uint32_t config;
    uint32_t event;
    uint32_t link;
    uint32_t down;
    bool in_reset;
    TIK3IntaFabricFn fabric;
    void *fabric_opaque;
};

void ti_k3_psilss_set_fabric(TIK3PsilssState *s, TIK3IntaFabricFn fn,
                             void *opaque);

#endif /* HW_DMA_TI_K3_PSILSS_H */
