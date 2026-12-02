/*
 * TI K3 DDPA: the debug power-AP request bridge (WKUP_DDPA0)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_MISC_TI_K3_DDPA_H
#define HW_MISC_TI_K3_DDPA_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_DDPA "ti-k3-ddpa"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3DdpaState, TI_K3_DDPA)

/* the four debug directives, in sheet 78's order */
enum {
    TI_K3_DDPA_INHIBITSLEEP,
    TI_K3_DDPA_FORCEACTIVE,
    TI_K3_DDPA_BLOCKRESET,
    TI_K3_DDPA_ASSERTRESET,
    TI_K3_DDPA_KINDS,
};

/* INHIBITSLEEP and FORCEACTIVE have an acknowledgement each way */
#define TI_K3_DDPA_ACK_KINDS    2
#define TI_K3_DDPA_AP_PORTS     32      /* power-AP ports */
#define TI_K3_DDPA_PSC_WORDS    2       /* 64 PSC ports */
#define TI_K3_DDPA_SIZE         0x400

struct TIK3DdpaState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    qemu_irq intr;
    qemu_irq ap_ack[TI_K3_DDPA_ACK_KINDS][TI_K3_DDPA_AP_PORTS];

    uint32_t ap_req[TI_K3_DDPA_KINDS];      /* power-AP input levels */
    uint32_t flag[TI_K3_DDPA_KINDS];        /* DEBUGSS_*_REQ_SET/CLR */
    uint32_t ack[TI_K3_DDPA_ACK_KINDS];     /* DEBUGSS_*_ACK_SET/CLR */
    uint32_t psc[TI_K3_DDPA_KINDS][TI_K3_DDPA_PSC_WORDS];
    uint32_t bypass;
    uint32_t int_en;
};

#endif
