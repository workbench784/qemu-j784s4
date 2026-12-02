/*
 * TI K3 R5FSS COMMON0 EVNT_BUS_VBUSP_MMRS (event bus ECC counters), J784S4
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_MISC_TI_K3_R5FSS_EVNTBUS_H
#define HW_MISC_TI_K3_R5FSS_EVNTBUS_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_R5FSS_EVNTBUS "ti-k3-r5fss-evntbus"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3R5fssEvntBusState, TI_K3_R5FSS_EVNTBUS)

#define TI_K3_R5FSS_EVNTBUS_MMIO_SIZE 0x100
/* ESM_STATUS bits / outputs: CPU0 SB, CPU0 MB, CPU1 SB, CPU1 MB */
#define TI_K3_R5FSS_EVNTBUS_IRQ_NUM 4
/* GPIO in "event" n: CPU c, single (0) / multi (1), event bus e */
#define TI_K3_R5FSS_EVNTBUS_EVENT(c, mb, e) ((c) * 16 + (mb) * 9 + (e))
#define TI_K3_R5FSS_EVNTBUS_EVENTS 32
/* Named GPIO out: DISABLE_CR COMBINE_TCM_LOCKSTEP_MODE */
#define TI_K3_R5FSS_EVNTBUS_COMBINE_DIS "combine-tcm-disable"

struct TIK3R5fssEvntBusState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq[TI_K3_R5FSS_EVNTBUS_IRQ_NUM];
    qemu_irq combine_dis;

    uint32_t disable_cr;
    uint8_t cnt[TI_K3_R5FSS_EVNTBUS_EVENTS];   /* 2-bit counters */
    uint32_t esm_set;                           /* ESM_SET-forced bits */
    uint32_t mask;                              /* MASK_ESM_SET/CLR */
    bool logged;
};

#endif
