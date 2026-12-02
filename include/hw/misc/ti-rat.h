/*
 * TI RAT (Region Address Translation)
 *
 * Copyright (c) 2025 CMBLU Energy AG
 * Author: Wadim Mueller <wafgo01@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef TI_RAT_H
#define TI_RAT_H

#include "hw/core/sysbus.h"
#include "system/memory.h"
#include "qom/object.h"

#define TYPE_TI_RAT "ti-rat"
OBJECT_DECLARE_SIMPLE_TYPE(TIRATState, TI_RAT)

#define TI_RAT_NUM_ENTRIES   16
/*
 * No Cortex-R5 AXI transaction crosses a 32-byte boundary (ARM DDI 0460D
 * 9.3.6): only a region smaller than this can be crossed.
 */
#define TI_RAT_GUARD_BLOCK   32

struct TIRATState;

typedef struct TIRATEntry {
    bool inserted;

    int idx;
    uint32_t ctrl_reg;
    uint32_t base_reg;
    uint32_t transl_reg;
    uint32_t transh_reg;

    uint64_t trans_base;   /* translated base of the mapped alias */
    uint64_t size;    /* bytes */
    uint64_t map_off; /* window offset of the mapped alias */

    MemoryRegion alias;
    /*
     * With "small-regions": a region smaller than TI_RAT_GUARD_BLOCK is
     * mapped as this I/O region over its aligned 32-byte block instead
     * of the alias; it sees whole accesses and checks them for crossing.
     */
    MemoryRegion guard;
    struct TIRATState *rat;
} TIRATEntry;

typedef struct TIRATState {
    SysBusDevice parent_obj;

    uint32_t ctrl;
    uint32_t pid;
    uint32_t config;
    /* DESTINATION_ID, EXCEPTION_LOGGING_CONTROL, PEND, ENABLE, EOI_REG */
    uint32_t dest_id, exc_ctrl, exc_pend, exc_en, eoi;
    /* EXCEPTION_LOGGING_HEADER0/1, DATA0-3: the logged exception */
    uint32_t exc_hdr[2];
    uint32_t exc_data[4];
    uint32_t exc_lost;      /* crossings not logged while one was held */
    uint32_t src_id;        /* property "src-id": HEADER0 SRC_ID bootstrap */
    bool small_regions;     /* property "small-regions" */
    qemu_irq irq;           /* the exception interrupt (EXP_INTR), level */
    AddressSpace target_as;
    MemoryRegion *window_root;
    MemoryRegion *target_root;
    MemoryRegion regs_mmio;
    MemoryRegion window_container;

    uint64_t window_base;
    uint64_t window_size;

    TIRATEntry ent[TI_RAT_NUM_ENTRIES];
} TIRATState;

#endif
