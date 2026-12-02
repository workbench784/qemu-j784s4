/*
 * TI K3 HyperBus Memory Controller (HBMC, J784S4 TRM 12.3.3) and an
 * optional HyperRAM on its chip select 0
 *
 * See hw/misc/ti-k3-hbmc.c for the provenance and limits.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_K3_HBMC_H
#define HW_MISC_TI_K3_HBMC_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_HBMC "ti-k3-hbmc"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3HbmcState, TI_K3_HBMC)

#define TI_K3_HBMC_MMIO_SIZE    0x100
#define TI_K3_HBMC_CS           2       /* CS0#, CS1# (TRM 12.3.3.1.1) */

struct TIK3HbmcState {
    SysBusDevice parent_obj;

    MemoryRegion mmio;                  /* hyperbus_core (sheet 120) */
    MemoryRegion data;                  /* the data port, 4 GiB */
    MemoryRegion ram;                   /* the HyperRAM's array */
    qemu_irq irq;                       /* HPB_INTR_OUT_0 */

    /* hyperbus_core */
    uint32_t csr;
    uint32_t ier;
    uint32_t mbar[TI_K3_HBMC_CS];
    uint32_t mcr[TI_K3_HBMC_CS];
    uint32_t mtr[TI_K3_HBMC_CS];
    uint32_t gpor;
    uint32_t wpr;
    uint32_t lbr;
    bool mem_int;                       /* the memory's INT# (1: asserted) */

    /* the loop-back path (LBR): the last write's data */
    uint64_t loop_data;

    /* the HyperRAM on CS0 (property "hyperram-size", 0: none) */
    uint64_t ram_size;
    uint16_t cr0, cr1;                  /* its configuration registers */
};

#endif
