/*
 * TI J784S4 camera inputs: CSI_RX_IF (the TI shim, the Cadence CSI2RX
 * controller and the INTD, one 64 KiB window per instance) and the
 * Cadence DPHY_RX. See hw/misc/ti-j784s4-csi2.c and
 * docs/j784s4/blocks/camera/model.md.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_MISC_TI_J784S4_CSI2_H
#define HW_MISC_TI_J784S4_CSI2_H

#include "hw/core/sysbus.h"
#include "qom/object.h"
#include "qemu/timer.h"

#define TYPE_TI_J784S4_CSI2RX "ti-j784s4-csi2rx"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4Csi2RxState, TI_J784S4_CSI2RX)
#define TYPE_TI_J784S4_DPHY_RX "ti-j784s4-dphy-rx"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4DphyRxState, TI_J784S4_DPHY_RX)

/* Window sizes: TI's dtb reg sizes (0x1000 shim, 0x1000 bridge) span 64K. */
#define TI_CSI2RX_MMIO_SIZE     0x10000
#define TI_CSI2RX_REG_WORDS     (0x8b00 / 4)  /* up to INTD 0x8a84 */
#define TI_DPHY_RX_MMIO_SIZE    0x1100
#define TI_DPHY_RX_REG_WORDS    (0x1100 / 4)

/* Output lines, appendix 002-interrupts-outputs.csv order. */
enum {
    TI_CSI2RX_IRQ_CSI,      /* CSI_RX_IFn_CSI_IRQ_OUT_0 */
    TI_CSI2RX_IRQ_ERR,      /* CSI_RX_IFn_CSI_ERR_IRQ_OUT_0 */
    TI_CSI2RX_IRQ_LEVEL,    /* CSI_RX_IFn_CSI_LEVEL_OUT_0 */
    TI_CSI2RX_IRQ_FATAL,    /* CSI_RX_IFn_CSI_FATAL_OUT_0 (ASF, to ESM0) */
    TI_CSI2RX_IRQ_NONFATAL, /* CSI_RX_IFn_CSI_NONFATAL_OUT_0 (ASF, to ESM0) */
    TI_CSI2RX_NUM_IRQS,
};

#define TI_CSI2RX_SRC_MAX   8   /* channels of the model's sensor */

struct TIJ784S4Csi2RxState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    qemu_irq irq[TI_CSI2RX_NUM_IRQS];
    uint32_t regs[TI_CSI2RX_REG_WORDS];
    /* The frame source (docs/j784s4/blocks/camera/model.md) */
    QEMUTimer *frame_timer;
    uint32_t frame;                 /* frames sent so far */
    uint32_t fnum;                  /* CSI-2 frame number of the last FS */
    uint32_t fcc[4];                /* per stream: frame capture state */
    /* the stream monitor timers (STREAMn_TIMER), one QEMU timer for all */
    QEMUTimer *mon_timer;
    int64_t mon_deadline[4];        /* per stream: ns of the interrupt, -1 */
    uint32_t instance;              /* property: n of CSI_RX_IFn */
    bool test_pattern;              /* property: send frames */
    uint32_t inject_error;          /* property: next frame's bad packet */
    uint32_t error_inject;          /* property: the frames' errors */
    /*
     * property "source": the sensor's channels, each a virtual channel and
     * a long-packet data type ("vc:dt,...", DT in hex;
     * docs/j784s4/blocks/camera/model.md)
     */
    char *source;
    uint32_t src_n;                 /* channels in source */
    uint8_t src_vc[TI_CSI2RX_SRC_MAX];
    uint8_t src_dt[TI_CSI2RX_SRC_MAX];
    uint32_t src_bytes[TI_CSI2RX_SRC_MAX];  /* bytes of one line */
    struct TIJ784S4BcdmaCsiState *bcdma;    /* link "bcdma" */
    struct TIJ784S4DphyRxState *dphy;       /* link "dphy": the PPI */
    /*
     * Stream1's loopback output to the CSI_TX_IFs (TRM 12.7.1.3.1), set by
     * the SoC, which muxes it by CTRL_MMR0 CSI_RX_LOOPBACK (5.5.6.3):
     * called per frame Stream1 takes, @whole if it output the frame,
     * @bad if the frame had a packet error.
     */
    void (*loopback)(void *opaque, uint32_t instance, bool whole, bool bad);
    void *loopback_opaque;
};

#define TI_DPHY_RX_NUM_LANE_WINDOWS 5   /* CLK0, DL0-DL3 RX_DIG */

typedef struct TIJ784S4DphyRxState TIJ784S4DphyRxState;

typedef struct TIDphyRxWindow {
    MemoryRegion mr;
    TIJ784S4DphyRxState *s;
    int lane;       /* 0 = CLK0, 1-4 = DL0-DL3 */
} TIDphyRxWindow;

struct TIJ784S4DphyRxState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    /*
     * the PMA lane test registers, one window each
     * (docs/j784s4/blocks/camera/model.md)
     */
    TIDphyRxWindow lane_win[TI_DPHY_RX_NUM_LANE_WINDOWS];
    uint32_t regs[TI_DPHY_RX_REG_WORDS];
    TIJ784S4Csi2RxState *csi;   /* link "csi": the CSI_RX_IF it feeds */
    /*
     * property "ulps-lanes" (the model's sensor, not TI's): the lanes the
     * transmitter holds in ULPS, DPHY_LANE_CONTROL layout (bits 0-3 DL0-3,
     * bit 4 the clock lane)
     */
    uint32_t ulps_lanes;
};

#endif
