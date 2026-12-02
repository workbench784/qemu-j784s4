/*
 * TI K3 hardware spinlock (NAVSS0_SPINLOCK_0, "ti,am654-hwspinlock")
 *
 * See hw/misc/ti-k3-hwspinlock.c for the provenance and limits.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_K3_HWSPINLOCK_H
#define HW_MISC_TI_K3_HWSPINLOCK_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_HWSPINLOCK "ti-k3-hwspinlock"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3HwSpinlockState, TI_K3_HWSPINLOCK)

/* SYSSTATUS.NUM_LOCKS is locks / 32; Linux accepts 32, 64, 128 or 256. */
#define TI_K3_HWSPINLOCK_MAX_LOCKS  256
#define TI_K3_HWSPINLOCK_MMIO_SIZE  0x1000

struct TIK3HwSpinlockState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;

    /* One bit per lock: 1 = taken. */
    uint32_t taken[TI_K3_HWSPINLOCK_MAX_LOCKS / 32];

    uint32_t num_locks;
    uint32_t revision;
};

#endif
