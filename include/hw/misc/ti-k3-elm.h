/*
 * TI K3 Error Location Module (ELM0, J784S4 TRM 12.3.5)
 *
 * See hw/misc/ti-k3-elm.c for the provenance and limits.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_K3_ELM_H
#define HW_MISC_TI_K3_ELM_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_ELM "ti-k3-elm"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3ElmState, TI_K3_ELM)

#define TI_K3_ELM_MMIO_SIZE     0x1000
#define TI_K3_ELM_POLYS         8       /* syndrome polynomial contexts */
#define TI_K3_ELM_FRAGS         7       /* SYNDROME_FRAGMENT_0..6 */
#define TI_K3_ELM_LOCS          16      /* ERROR_LOCATION_0..15 */

struct TIK3ElmState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    qemu_irq irq;

    uint32_t sysconfig;
    uint32_t sysstatus;
    uint32_t irqstatus;
    uint32_t irqenable;
    uint32_t location_config;
    uint32_t page_ctrl;
    uint32_t syndrome[TI_K3_ELM_POLYS][TI_K3_ELM_FRAGS];
    uint32_t location_status[TI_K3_ELM_POLYS];
    uint32_t error_location[TI_K3_ELM_POLYS][TI_K3_ELM_LOCS];
};

#endif
