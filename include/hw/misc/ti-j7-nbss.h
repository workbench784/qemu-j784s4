/* SPDX-License-Identifier: GPL-2.0-or-later */
/* TI J7 NAVSS North Bridge (NBSS) configuration registers: a stub. */
#ifndef HW_MISC_TI_J7_NBSS_H
#define HW_MISC_TI_J7_NBSS_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_J7_NBSS "ti-j7-nbss"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ7NbssState, TI_J7_NBSS)

#define TI_J7_NBSS_FRAME_SIZE 0x100

struct TIJ7NbssState {
    SysBusDevice parent_obj;
    MemoryRegion iomem[4];  /* REGS0, NB0, NB1, MSMC0 slave VIRTID */

    uint32_t threadmap[2];  /* NB0, NB1 THREADMAP */
    uint32_t virtid[16];    /* WINDOW_0-15 VIRTID */
    bool warned_virtid;
};

#endif /* HW_MISC_TI_J7_NBSS_H */
