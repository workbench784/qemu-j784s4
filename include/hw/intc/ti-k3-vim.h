/*
 * TI K3 R5FSS Vectored Interrupt Manager (VIM)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_INTC_TI_K3_VIM_H
#define HW_INTC_TI_K3_VIM_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_VIM "ti-k3-vim"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3VimState, TI_K3_VIM)

#define TI_K3_VIM_NUM_IRQ       512
#define TI_K3_VIM_NUM_GROUPS    (TI_K3_VIM_NUM_IRQ / 32)
#define TI_K3_VIM_NUM_PRI       16
#define TI_K3_VIM_MMIO_SIZE     0x10000

struct TIK3VimState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;
    qemu_irq fiq;

    uint32_t raw[TI_K3_VIM_NUM_GROUPS];
    uint32_t en[TI_K3_VIM_NUM_GROUPS];
    uint32_t map[TI_K3_VIM_NUM_GROUPS];
    uint32_t type[TI_K3_VIM_NUM_GROUPS];
    uint32_t level[TI_K3_VIM_NUM_GROUPS];
    uint8_t pri[TI_K3_VIM_NUM_IRQ];
    uint32_t vec[TI_K3_VIM_NUM_IRQ];
    uint32_t dedvec;
    /*
     * VIM RAM ECC error injection in force (TRM SPRUJ52E 6.3.2.6.6, the
     * ECC aggregator's ECC_CTRL of RAM ID 27): its FORCE_SEC (b3),
     * FORCE_DED (b4), FORCE_N_ROW (b5), ERROR_ONCE (b6); the row.
     */
    uint32_t ecc_ctrl;
    uint32_t ecc_row;
    /*
     * Who reports a vector load's forced error (the core's ECC aggregator,
     * TRM 6.3.2.6.6 "Control and reporting are done by the R5FSS ECC
     * aggregator"): ti_k3_vim_set_ecc_report(); unset: nobody.
     */
    void (*ecc_report)(void *opaque, uint32_t row);
    void *ecc_report_opaque;
    /* Active interrupts, nested: [0] is the current one (ACTIRQ/ACTFIQ). */
    uint32_t irq_act[TI_K3_VIM_NUM_PRI];
    uint32_t fiq_act[TI_K3_VIM_NUM_PRI];
    uint32_t irq_depth;
    uint32_t fiq_depth;
    /* QOM link "cpu": the R5 whose VIC port this VIM feeds; unset: none */
    Object *cpu;
};

/*
 * An ECC aggregator write of the VIM RAM's ECC_CTRL (@ctrl) with
 * ECC_ERR_CTRL1 (@row, the vector number) for VIM @s.
 */
void ti_k3_vim_ecc_inject(TIK3VimState *s, uint32_t ctrl, uint32_t row);

/*
 * @fn(@opaque, row) is called when a vector load meets the forced error
 * (SEC or DED, as ECC_CTRL holds it), before ERROR_ONCE uses it up.
 */
void ti_k3_vim_set_ecc_report(TIK3VimState *s,
                              void (*fn)(void *opaque, uint32_t row),
                              void *opaque);

#endif
