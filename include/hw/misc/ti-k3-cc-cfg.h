/*
 * TI K3 compute cluster configuration (COMPUTE_CLUSTER_CFG_WRAP CC)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_MISC_TI_K3_CC_CFG_H
#define HW_MISC_TI_K3_CC_CFG_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_CC_CFG "ti-k3-cc-cfg"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3CcCfgState, TI_K3_CC_CFG)

#define TI_K3_CC_CFG_MMIO_SIZE  0x10000

struct TIK3CcCfgState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;

    uint32_t bisor[2];
    uint32_t cc_cntrl;
};

#endif
