/*
 * TI K3 DMPAC dense optical flow (DOF) engine: registers and HTS start
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_K3_DMPAC_DOF_H
#define HW_MISC_TI_K3_DMPAC_DOF_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_DMPAC_DOF "ti-k3-dmpac-dof"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3DmpacDofState, TI_K3_DMPAC_DOF)

/* DOFCORE MMRs (TRM map: 4 KB) and the engine memories (256 KB). */
#define TI_K3_DMPAC_DOF_MMR_SIZE    0x1000
#define TI_K3_DMPAC_DOF_RAM_SIZE    0x40000
#define TI_K3_DMPAC_DOF_NWORDS      (TI_K3_DMPAC_DOF_MMR_SIZE / 4)
/* Outputs into DMPAC0_INTD_0 inputs 0-4 (PDK cslr_intr_dmpac0_intd_0.h). */
enum {
    TI_K3_DMPAC_DOF_ROW_DONE,
    TI_K3_DMPAC_DOF_FRAME_DONE,
    TI_K3_DMPAC_DOF_READ_ERROR,
    TI_K3_DMPAC_DOF_WRITE_ERROR,
    TI_K3_DMPAC_DOF_MP0_RD_ERROR,
    TI_K3_DMPAC_DOF_NINTD,
};

struct TIK3DmpacDofState {
    SysBusDevice parent_obj;
    MemoryRegion mmr;
    MemoryRegion ram;
    qemu_irq intd[TI_K3_DMPAC_DOF_NINTD];

    uint32_t regs[TI_K3_DMPAC_DOF_NWORDS];
    bool active;        /* STAT.DOFACT_STS */
    bool start_level;   /* the HTS start input */
    bool tstart_level;  /* the HTS task start input (one paxel row) */
    uint32_t rows;      /* paxel rows of the running frame (RES latched) */
    uint32_t cols;      /* paxels per row of the running frame */
    uint32_t rows_done;
};

#endif
