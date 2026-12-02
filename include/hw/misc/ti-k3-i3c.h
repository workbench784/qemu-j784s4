/*
 * TI K3 MCU_I3C: the Cadence I3C master's interrupt registers
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_MISC_TI_K3_I3C_H
#define HW_MISC_TI_K3_I3C_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_I3C "ti-k3-i3c"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3I3CState, TI_K3_I3C)

/* sysbus IRQs: INT (to GIC, VIMs), FATAL and NONFATAL (ASF, to MCU_ESM0) */
enum {
    TI_K3_I3C_IRQ_INT,
    TI_K3_I3C_IRQ_FATAL,
    TI_K3_I3C_IRQ_NONFATAL,
    TI_K3_I3C_NUM_IRQ,
};

/* MMIO 0: core 0x20-0x33 (MST_IER-MST_ISR); MMIO 1: 0x40-0x53 (SLV_*) */
#define TI_K3_I3C_MST_OFF 0x20
#define TI_K3_I3C_SLV_OFF 0x40

struct TIK3I3CState {
    SysBusDevice parent_obj;
    MemoryRegion mst, slv;
    qemu_irq irq[TI_K3_I3C_NUM_IRQ];
    uint32_t mst_imr, mst_isr, slv_imr, slv_isr;
};

#endif
