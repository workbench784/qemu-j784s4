/*
 * TI J784S4 DSS_EDP0: the parts around the Cadence MHDP8546 core (TI's
 * INTG_CFG_VP wrapper, the secure APB register file SAPB, and the MHDPTX
 * ASF and DSC encoder banks of the APB region from 0x30a40 up).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_DISPLAY_TI_J784S4_EDP_H
#define HW_DISPLAY_TI_J784S4_EDP_H

#include "hw/core/sysbus.h"
#include "hw/display/cdns-mhdp8546.h"
#include "qom/object.h"

#define TYPE_TI_J784S4_EDP "ti-j784s4-edp"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4EdpState, TI_J784S4_EDP)

#define TI_J784S4_EDP_INTG_SIZE   0x100     /* sheet region INTG_CFG_VP */
#define TI_J784S4_EDP_SAPB_SIZE   0x100     /* sheet region ..._SAPB */
#define TI_J784S4_EDP_EXT_BASE    0x30a40   /* APB offset: after the PHY */
#define TI_J784S4_EDP_EXT_SIZE    (0x40000 - TI_J784S4_EDP_EXT_BASE)
#define TI_J784S4_EDP_NUM_DPI     6         /* dpi_0 .. dpi_5 */
#define TI_J784S4_EDP_SAPB_DEPTH  32        /* as the APB mailbox */

/* sysbus IRQ outputs, in this order */
enum {
    TI_J784S4_EDP_IRQ_SIRQ,     /* EDP_INTR_OUT_1: SAPB APB_STATUS_S */
    TI_J784S4_EDP_IRQ_ENC0,     /* EDP_INTR_OUT_2: DSC ENC0_INT */
    TI_J784S4_EDP_IRQ_ENC1,     /* EDP_INTR_OUT_3: DSC ENC1_INT */
    TI_J784S4_EDP_IRQ_ASF0,     /* EDP_INTR_ASF_OUT_0: MHDPTX fatal */
    TI_J784S4_EDP_IRQ_ASF1,     /* EDP_INTR_ASF_OUT_1: MHDPTX non-fatal */
    TI_J784S4_EDP_IRQ_ASF2,     /* EDP_INTR_ASF_OUT_2: DSC uncorrected */
    TI_J784S4_EDP_IRQ_ASF3,     /* EDP_INTR_ASF_OUT_3: DSC corrected */
    TI_J784S4_EDP_NUM_IRQ,
};

#define TI_J784S4_EDP_INTG_WORDS  (TI_J784S4_EDP_INTG_SIZE / 4)
#define TI_J784S4_EDP_SAPB_WORDS  (TI_J784S4_EDP_SAPB_SIZE / 4)
#define TI_J784S4_EDP_EXT_WORDS   (0x600 / 4)   /* 0x30a40..0x3103f */

struct TIJ784S4EdpState {
    SysBusDevice parent_obj;

    MemoryRegion intg_mem;
    MemoryRegion sapb_mem;
    MemoryRegion ext_mem;
    qemu_irq irq[TI_J784S4_EDP_NUM_IRQ];
    CdnsMhdpState *mhdp;        /* link: KEEP_ALIVE, the secure block */

    uint32_t intg[TI_J784S4_EDP_INTG_WORDS];
    uint32_t sapb[TI_J784S4_EDP_SAPB_WORDS];
    uint32_t ext[TI_J784S4_EDP_EXT_WORDS];
    uint32_t sapb_tx_count;     /* secure mailbox bytes not taken */
    /* from the generated sheet tables at realize, not migrated */
    uint32_t intg_wmask[TI_J784S4_EDP_INTG_WORDS];
    uint32_t intg_reset[TI_J784S4_EDP_INTG_WORDS];
    bool intg_known[TI_J784S4_EDP_INTG_WORDS];
    uint32_t sapb_wmask[TI_J784S4_EDP_SAPB_WORDS];
    uint32_t sapb_reset[TI_J784S4_EDP_SAPB_WORDS];
    bool sapb_known[TI_J784S4_EDP_SAPB_WORDS];
    uint32_t ext_wmask[TI_J784S4_EDP_EXT_WORDS];
    uint32_t ext_reset[TI_J784S4_EDP_EXT_WORDS];
    bool ext_known[TI_J784S4_EDP_EXT_WORDS];
    bool dpi_secure[TI_J784S4_EDP_NUM_DPI];
    bool phy_clk_valid;
};

#endif
