/*
 * TI J784S4 STM0: the STM_SS (Arm CoreSight STM-500) software message
 * trace block, TRM SPRUJ52E 13.3.5, register sheet 239_STM0 (csstm).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_TI_J784S4_STM_H
#define HW_ARM_TI_J784S4_STM_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_J784S4_STM "ti-j784s4-stm"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4StmState, TI_J784S4_STM)

/* TRM Table 2-1: STM0_STIMULUS and STM0_CXSTM */
#define TI_J784S4_STM_STIM_BASE     0x09000000ULL
#define TI_J784S4_STM_STIM_SIZE     0x01000000ULL
#define TI_J784S4_STM_CFG_BASE      0x4C3D200000ULL

/* the trigger outputs (named GPIO "trigout"), as STMITTRIGGER orders them */
enum {
    TI_J784S4_STM_TRIG_SPTE = 0,    /* match by STMSPTER */
    TI_J784S4_STM_TRIG_SW = 1,      /* write to a TRIG location */
    TI_J784S4_STM_TRIG_HETE = 2,    /* match by STMHETER */
    TI_J784S4_STM_TRIG_ASYNC = 3,   /* ASYNC (synchronisation) out */
    TI_J784S4_STM_NTRIG = 4,
};

#define TI_J784S4_STM_NHE   64      /* STMHEFEAT1R.NUMHE 40h */

struct TIJ784S4StmState {
    SysBusDevice parent_obj;

    MemoryRegion cfg;               /* csstm, 4 KB */
    MemoryRegion stim;              /* stimulus ports, 16 MB */
    qemu_irq trigout[TI_J784S4_STM_NTRIG];

    /* registers (TI's sheet 239 csstm) */
    uint32_t dmactl;
    bool dma_active;
    uint32_t heer[2], heter[2];     /* one word per bank of 32 events */
    uint32_t hebsr, hemcr, heextmux;
    uint32_t sper, spter, spscr, spmscr, spover, spmover, sptrigcsr;
    uint32_t tcsr, tsfreq, syncr, auxcr;
    uint32_t itctrl, ittrigger;
    uint32_t claim;
    bool locked;

    /* trace state */
    bool force_ts;                  /* STMTSSTIMR.FORCETS pending */
    uint32_t sync_bytes;            /* bytes since the last ASYNC */
    uint64_t n_msgs;                /* STP packets made (all kinds) */
    uint64_t n_trig;                /* trigger events (outputs pulsed) */
    char last[128];                 /* the last packet, as text */
};

/* Make STM0 and map it over the SoC's unmodelled stub rows. */
void ti_j784s4_stm_create(Object *soc, MemoryRegion *sysmem);

#endif
