/*
 * TI J784S4 camera output: CSI_TX_IF (the TI shim, the Cadence CSI2TX
 * v2 controller and the INTD, one 64 KiB window per instance). See
 * hw/misc/ti-j784s4-csi2tx.c and docs/j784s4/blocks/camera/model.md.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_MISC_TI_J784S4_CSI2TX_H
#define HW_MISC_TI_J784S4_CSI2TX_H

#include "hw/core/sysbus.h"
#include "qom/object.h"
#include "qemu/timer.h"

#define TYPE_TI_J784S4_CSI2TX "ti-j784s4-csi2tx"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4Csi2TxState, TI_J784S4_CSI2TX)

/* SHIM 0x0000, CSI2TX_V2 0x4000, INTD 0x8000 (TRM Table 2-1: 4 KiB each) */
#define TI_CSI2TX_MMIO_SIZE     0x10000
#define TI_CSI2TX_REG_WORDS     (0x8b00 / 4)  /* up to INTD 0x8a84 */

/* Output lines, appendix 002-interrupts-outputs (csi-tx-if0.md) names. */
enum {
    TI_CSI2TX_IRQ_INTERRUPT,    /* CSI_TX_IFn_CSI_INTERRUPT_OUT_0 */
    TI_CSI2TX_IRQ_LEVEL,        /* CSI_TX_IFn_CSI_LEVEL_OUT_0 */
    TI_CSI2TX_IRQ_FATAL,        /* CSI_TX_IFn_CSI_FATAL_OUT_0 (ESM0) */
    TI_CSI2TX_IRQ_NONFATAL,     /* CSI_TX_IFn_CSI_NONFATAL_OUT_0 (ESM0) */
    TI_CSI2TX_NUM_IRQS,
};

struct TIJ784S4Csi2TxState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    qemu_irq irq[TI_CSI2TX_NUM_IRQS];
    uint32_t regs[TI_CSI2TX_REG_WORDS];
    bool cfg_active;        /* STATUS CONFIGURATION_ACTIVE */
    bool cfg_pending;       /* request seen during a frame: enter at FE */
    bool frame_active;      /* colour bar frame between FS and FE */
    bool cb_armed;          /* colour bar timer armed for the next event */
    bool ulps;              /* lanes in ULPS (STATUS ULP_MODE_ACTIVE) */
    bool ulps_exiting;      /* wakeup time running */
    bool ulps_clk_awake;    /* clock lane out of ULPS (DPHY_CLK_WAKEUP) */
    bool ulps_dl_awake;     /* data lanes out of ULPS (DPHY_ULPS_WAKEUP) */
    bool ulps_clk_done;     /* DEBUG ULPS_WAKEUP_COUNT_DONE_CL */
    bool ulps_dl_done;      /* DEBUG ULPS_WAKEUP_COUNT_DONE_DL */
    int64_t ulps_clk_due;   /* QEMU_CLOCK_VIRTUAL ns: clock lane awake */
    int64_t ulps_dl_due;    /* QEMU_CLOCK_VIRTUAL ns: data lanes awake */
    uint32_t frames;        /* colour bar frames sent (for tracing) */
    QEMUTimer *cb_timer;
    QEMUTimer *ulps_timer;
};

/*
 * TIK3EccErrorFn (hw/misc/ti-k3-safety.h) of CSI_TX_IFn's ECC aggregators
 * (CSI_TX_IFn_ECC_AGGR, CSI_TX_IFn_ECC_AGGR_BYTE), @opaque the CSI_TX_IF:
 * the RAM errors as the ASF's SRAM faults (TRM Table 12-478).
 */
/*
 * A CSI_RX_IF loopback frame offered to stream 0 (the SoC's CTRL_MMR0
 * CSI_RX_LOOPBACK mux); @whole: the CSI_RX_IF's Stream1 output it,
 * @bad: it carried a packet error.
 */
void ti_j784s4_csi2tx_retransmit(TIJ784S4Csi2TxState *s, bool whole,
                                 bool bad);
void ti_j784s4_csi2tx_ecc_error(void *opaque, unsigned ram, uint32_t row,
                                bool ded);
void ti_j784s4_csi2tx_byte_ecc_error(void *opaque, unsigned ram,
                                     uint32_t row, bool ded);

#endif
