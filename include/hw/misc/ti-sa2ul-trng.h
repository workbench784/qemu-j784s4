/*
 * TI SA2UL true random number generator (EIP-76 register subset)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_SA2UL_TRNG_H
#define HW_MISC_TI_SA2UL_TRNG_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_SA2UL_TRNG "ti-sa2ul-trng"
OBJECT_DECLARE_SIMPLE_TYPE(TISa2ulTrngState, TI_SA2UL_TRNG)

#define TI_SA2UL_TRNG_SIZE 0x1000
#define TI_SA2UL_TRNG_NREGS (0x80 / 4)

struct TISa2ulTrngState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    uint32_t regs[TI_SA2UL_TRNG_NREGS];
};

#endif
