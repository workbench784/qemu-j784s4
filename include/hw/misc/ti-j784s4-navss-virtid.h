/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * TI J784S4 NAVSS0 DMA VirtID blocks (NAV_DDR0/NAV_DDR1_VIRTID_CFG_MMRS).
 */
#ifndef HW_MISC_TI_J784S4_NAVSS_VIRTID_H
#define HW_MISC_TI_J784S4_NAVSS_VIRTID_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_J784S4_NAVSS_VIRTID "ti-j784s4-navss-virtid"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4NavssVirtidState, TI_J784S4_NAVSS_VIRTID)

#define TI_J784S4_NAVSS_VIRTID_SIZE     0x100
#define TI_J784S4_NAVSS_VIRTID_WINDOWS  16

struct TIJ784S4NavssVirtidState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;

    uint32_t window[TI_J784S4_NAVSS_VIRTID_WINDOWS];   /* VIRTID 11:0 */
    bool warned;
};

/*
 * The VirtID WINDOW_@j holds (11:0), for the consumer that tags a
 * transaction with it (the PVU); @j out of range reads 0.
 */
uint16_t ti_j784s4_navss_virtid_window(TIJ784S4NavssVirtidState *s,
                                       unsigned j);

#endif /* HW_MISC_TI_J784S4_NAVSS_VIRTID_H */
