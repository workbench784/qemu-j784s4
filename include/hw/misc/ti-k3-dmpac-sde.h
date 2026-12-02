/*
 * TI K3 DMPAC SDE: stereo disparity engine of the J784S4 DMPAC
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_K3_DMPAC_SDE_H
#define HW_MISC_TI_K3_DMPAC_SDE_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_DMPAC_SDE "ti-k3-dmpac-sde"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3DmpacSdeState, TI_K3_DMPAC_SDE)

/* TRM SPRUJ52E 2.1 memory map: MMR 4 KB, memory view 256 KB. */
#define TI_K3_DMPAC_SDE_MMR_SIZE    0x1000
#define TI_K3_DMPAC_SDE_RAM_SIZE    0x40000
#define TI_K3_DMPAC_SDE_NREGS       (TI_K3_DMPAC_SDE_MMR_SIZE / 4)

/* "intr" outputs, in the appendix's order (to DMPAC0_INTD_0 IN_16..19). */
enum {
    TI_K3_DMPAC_SDE_BLK_DONE,
    TI_K3_DMPAC_SDE_FRAME_DONE,
    TI_K3_DMPAC_SDE_READ_ERROR,
    TI_K3_DMPAC_SDE_WRITE_ERROR,
    TI_K3_DMPAC_SDE_NUM_INTR,
};

struct TIK3DmpacSdeState {
    SysBusDevice parent_obj;
    MemoryRegion mmr;
    MemoryRegion ram;
    qemu_irq intr[TI_K3_DMPAC_SDE_NUM_INTR];

    uint32_t regs[TI_K3_DMPAC_SDE_NREGS];
    bool busy;              /* a frame is in progress */
    bool medf;              /* CTRL.MEDFEN at the frame's init */
    uint32_t blocks;        /* blocks of this frame (latched at init) */
    uint32_t blocks_done;
};

#endif
