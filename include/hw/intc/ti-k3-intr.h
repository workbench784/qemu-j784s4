/*
 * TI K3 interrupt router (INTR), as on the J784S4
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * See hw/intc/ti-k3-intr.c for the provenance and limits of this model.
 *
 * Interface:
 *  - properties "num-inputs", "num-outputs", "mmio-size" (0: 4 + 4 * the
 *    outputs), "tisci-dev-id" (the router's TISCI device id, for the
 *    DMSC's lookup);
 *  - unnamed qdev GPIO inputs 0 .. num-inputs - 1 (the router's inputs,
 *    level) and outputs 0 .. num-outputs - 1 (level);
 *  - sysbus MMIO region 0: PID and the MUXCNTL registers;
 *  - ti_k3_intr_set_route() and ti_k3_intr_clear_route() for the
 *    firmware model.
 */

#ifndef HW_INTC_TI_K3_INTR_H
#define HW_INTC_TI_K3_INTR_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_INTR "ti-k3-intr"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3IntrState, TI_K3_INTR)

#define TI_K3_INTR_PID              0x66948100
#define TI_K3_INTR_REG_PID          0x000
#define TI_K3_INTR_REG_MUXCNTL(j)   (0x004 + 4 * (j))
#define TI_K3_INTR_INT_ENABLE       (1U << 16)
/* Room for the largest J784S4 router field (9 bits, 512 inputs). */
#define TI_K3_INTR_MAX_INPUTS       1024
#define TI_K3_INTR_MAX_OUTPUTS      1024

struct TIK3IntrState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq *out;

    /* Properties */
    uint32_t num_inputs;
    uint32_t num_outputs;
    uint64_t mmio_size;
    uint16_t tisci_dev_id;

    uint32_t mux_mask;     /* MUX_CNTL field: enough bits for the inputs */

    /* State */
    uint32_t *muxcntl;     /* num_outputs: INT_ENABLE | MUX_CNTL */
    uint8_t *in_level;     /* num_inputs */
};

/*
 * Route input @in to output @out as TI's firmware does (TRM SPRUJ52E
 * §9.3): INT_ENABLE off, the mux set, INT_ENABLE on. False if @in or
 * @out is out of range (nothing changes).
 */
bool ti_k3_intr_set_route(TIK3IntrState *s, uint32_t out, uint32_t in);

/*
 * Clear INT_ENABLE of output @out if it routes input @in. False if @out
 * or @in is out of range, or @out is not enabled with input @in.
 */
bool ti_k3_intr_clear_route(TIK3IntrState *s, uint32_t out, uint32_t in);

#endif /* HW_INTC_TI_K3_INTR_H */
