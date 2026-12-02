/*
 * TI K3 DMPAC interrupt distributor (J784S4 DMPAC0_INTD_0)
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The inputs are the DMPAC sub-modules' events, numbered as TI's
 * DMPAC0_INTD_0_IP_INTR_IN_<n> (TRM appendix "Interrupts (inputs)", PDK
 * cslr_intr_dmpac0_intd_0.h): event n is group n / 32, bit n % 32 of the
 * ENABLE/STATUS registers.  Two ways in:
 *  - GPIO inputs "event" 0-223 (qdev_get_gpio_in_named(dev, "event", n)):
 *    a pulse-type event latches on 0 -> 1; a level-type one (TI: 48-51,
 *    HTS SPARE_PEND) shows its level;
 *  - ti_k3_dmpac_intd_event(s, n): one pulse of event n.
 * Outputs: sysbus IRQ 0 and 1 = DMPAC0_INTD_0_SYSTEM_INTR_LEVEL_OUT_0/1.
 */

#ifndef HW_MISC_TI_K3_DMPAC_INTD_H
#define HW_MISC_TI_K3_DMPAC_INTD_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_DMPAC_INTD "ti-k3-dmpac-intd"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3DmpacIntdState, TI_K3_DMPAC_INTD)

#define TI_K3_DMPAC_INTD_MMIO_SIZE  0x1000
#define TI_K3_DMPAC_INTD_GROUPS     7
#define TI_K3_DMPAC_INTD_EVENTS     (32 * TI_K3_DMPAC_INTD_GROUPS)
#define TI_K3_DMPAC_INTD_LINES      2
#define TI_K3_DMPAC_INTD_SETS       2   /* 0 LEVEL, 1 PULSE */
#define TI_K3_DMPAC_INTD_NWORDS     (TI_K3_DMPAC_INTD_SETS * \
                                     TI_K3_DMPAC_INTD_LINES * \
                                     TI_K3_DMPAC_INTD_GROUPS)

/* TI's input numbers used by the other DMPAC models */
#define TI_DMPAC_INTD_DOF_ROW_DONE          0
#define TI_DMPAC_INTD_DOF_FRAME_DONE        1
#define TI_DMPAC_INTD_DOF_READ_ERROR        2
#define TI_DMPAC_INTD_DOF_WRITE_ERROR       3
#define TI_DMPAC_INTD_DOF_MP0_RD_STATUS_ERR 4
#define TI_DMPAC_INTD_SDE_BLK_DONE          16
#define TI_DMPAC_INTD_SDE_FRAME_DONE        17
#define TI_DMPAC_INTD_SDE_READ_ERROR        18
#define TI_DMPAC_INTD_SDE_WRITE_ERROR       19
#define TI_DMPAC_INTD_FOCO_FR_DONE(f)       (20 + 3 * (f))
#define TI_DMPAC_INTD_FOCO_SL2_RD_ERR(f)    (21 + 3 * (f))
#define TI_DMPAC_INTD_FOCO_SL2_WR_ERR(f)    (22 + 3 * (f))
#define TI_DMPAC_INTD_HTS_PIPE_DONE(p)      (32 + (p))      /* p 0-3 */
#define TI_DMPAC_INTD_HTS_SPARE_DEC(i)      (40 + (i))      /* i 0-1 */
#define TI_DMPAC_INTD_HTS_SPARE_PEND_PULSE(i) (48 + 2 * (i))
#define TI_DMPAC_INTD_HTS_SPARE_PEND_LEVEL(i) (49 + 2 * (i))
#define TI_DMPAC_INTD_HTS_TDONE_0           56
#define TI_DMPAC_INTD_HTS_TDONE_1           57
#define TI_DMPAC_INTD_HTS_TDONE_7           58
#define TI_DMPAC_INTD_HTS_TDONE_8           59
#define TI_DMPAC_INTD_HTS_WDTIMER_ERR_0     64
#define TI_DMPAC_INTD_HTS_WDTIMER_ERR_1     65
#define TI_DMPAC_INTD_HTS_WDTIMER_ERR_7     66
#define TI_DMPAC_INTD_HTS_WDTIMER_ERR_8     67
#define TI_DMPAC_INTD_DRU_ERROR(c)          (96 + (c))      /* c 0-31 */
#define TI_DMPAC_INTD_DRU_COMPLETE(c)       (128 + (c))
#define TI_DMPAC_INTD_DRU_LOCAL_EVENT(c)    (160 + (c))
#define TI_DMPAC_INTD_DRU_PROT_ERROR        192
#define TI_DMPAC_INTD_CTSET_PULSE           193

struct TIK3DmpacIntdState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    qemu_irq out[TI_K3_DMPAC_INTD_LINES];

    /* ENABLE / ENABLE_CLR: one state, two views; index (set, line, group) */
    uint32_t enable[TI_K3_DMPAC_INTD_NWORDS];
    /* STATUS / STATUS_CLR, pulse-type bits (latched) */
    uint32_t status[TI_K3_DMPAC_INTD_NWORDS];
    /* the inputs' levels */
    uint32_t input[TI_K3_DMPAC_INTD_GROUPS];
    uint32_t eoi;
};

void ti_k3_dmpac_intd_event(TIK3DmpacIntdState *s, unsigned n);

#endif
