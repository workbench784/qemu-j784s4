/*
 * TI J784S4: the DMPAC's format converters DMPAC0_FOCO_0 and DMPAC0_FOCO_1
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_J784S4_DMPAC_FOCO_H
#define HW_MISC_TI_J784S4_DMPAC_FOCO_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_J784S4_DMPAC_FOCO "ti-j784s4-dmpac-foco"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4DmpacFocoState, TI_J784S4_DMPAC_FOCO)

/* one FOCO's 16 KB: the core at 0x000, its LSE at 0x200 (PDK CSL map) */
#define TI_J784S4_DMPAC_FOCO_SIZE   0x4000
/* the words up to the sheets' last register (LSE DBG_4 at 0x440) */
#define TI_J784S4_DMPAC_FOCO_WORDS  (0x444 / 4)
/* format conversion channels = LSE input buffers = LSE output channels */
#define TI_J784S4_DMPAC_FOCO_NCH    4
/* events: frame done, SL2 read error, SL2 write error */
#define TI_J784S4_DMPAC_FOCO_NEVT   3
/* DMPAC SL2 (TRM Table 2-1 DMPAC0 ..._CBASS_STRIPE_MSRAM_SLV) */
#define TI_J784S4_DMPAC_SL2_BASE    0x4f01000000ULL
#define TI_J784S4_DMPAC_SL2_SIZE    0x80000

struct TIJ784S4DmpacFocoState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    uint32_t regs[TI_J784S4_DMPAC_FOCO_WORDS];
    /* by offset / 4: index in the register table, -1 none */
    int16_t index[TI_J784S4_DMPAC_FOCO_WORDS];
    /* FOCO operations (HTS starts) seen per channel since the HTS init */
    uint32_t ops[TI_J784S4_DMPAC_FOCO_NCH];
    bool frame_done;
    bool start_level;
    bool init_level;

    /* "done" (to the HTS) */
    qemu_irq done;
    /* "event" 0-2: FR_DONE_EVT, SL2_RD_ERR, SL2_WR_ERR (DMPAC INTD order) */
    qemu_irq event[TI_J784S4_DMPAC_FOCO_NEVT];

    uint64_t sl2_base;
    uint32_t sl2_size;
};

#endif
