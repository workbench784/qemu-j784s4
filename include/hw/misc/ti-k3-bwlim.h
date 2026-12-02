/*
 * TI K3 VBUSM bandwidth/transaction limiter, write or read (register file)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_K3_BWLIM_H
#define HW_MISC_TI_K3_BWLIM_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_BWLIM "ti-k3-bwlim"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3BwlimState, TI_K3_BWLIM)

#define TI_K3_BWLIM_SIZE    0x1000
#define TI_K3_BWLIM_NREGS   (0x440 / 4)

/* One statistics block: the bandwidth one (0x220) or the transaction one. */
typedef struct TIK3BwlimStats {
    uint64_t last_cycle;    /* interface cycle of the last fold */
    uint64_t win_cycles;    /* cycles into the current window */
    bool thr_hit;           /* threshold condition held in this window */
} TIK3BwlimStats;

struct TIK3BwlimState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    uint32_t regs[TI_K3_BWLIM_NREGS];
    TIK3BwlimStats stats[2];
    uint64_t clock_hz;
    bool is_read;           /* a read limiter: RD_ blocks at 0x100/0x300 */
};

#endif
