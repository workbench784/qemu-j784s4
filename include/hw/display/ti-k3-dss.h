/*
 * TI K3 DSS DISPC registers, as on the J784S4 (DSS0)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_DISPLAY_TI_K3_DSS_H
#define HW_DISPLAY_TI_K3_DSS_H

#include "hw/core/sysbus.h"
#include "qom/object.h"
#include "qemu/timer.h"

#define TYPE_TI_K3_DSS "ti-k3-dss"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3DssState, TI_K3_DSS)

/* the 17 register regions, 64 KiB each, with one gap (TRM Table 2-1) */
#define TI_K3_DSS_SIZE          0x120000
/* registers of sheet 101-100-dss0 */
#define TI_K3_DSS_NREGS         1115
/* hosts: COMMON_M, COMMON_S0, COMMON_S1, COMMON_S2 */
#define TI_K3_DSS_NUM_HOST      4
/* video ports VP1-VP4 */
#define TI_K3_DSS_NUM_VP        4
/* internal diagnostic (safety) sub-regions of a video port */
#define TI_K3_DSS_NUM_SAFETY    8
/*
 * sysbus IRQs: DISPC_FUNC_IRQ_PROC0-3 are 0-3, DISPC_SAFETY_ERROR_IRQ_PROC0-3
 * from TI_K3_DSS_IRQ_SAFETY
 */
#define TI_K3_DSS_IRQ_SAFETY    TI_K3_DSS_NUM_HOST

/* a video port's frame timing (the work copy of its timing registers) */
typedef struct TIK3DssVp {
    QEMUTimer *timer;
    int64_t frame_start;    /* QEMU_CLOCK_VIRTUAL ns */
    int64_t frame_ns;
    uint32_t htotal;        /* pixel clocks per line */
    uint32_t vbase;         /* lines per frame, even field */
    int32_t vdelta;         /* odd field: lines more than the even one */
    uint32_t vtotal;        /* lines of this frame (field) */
    int32_t line;           /* next programmed line event, -1 none */
    bool running;           /* sending frames */
    bool stopping;          /* disabled: ends after this frame */
    bool odd;               /* interlaced: this field is odd */
    uint32_t active_w;      /* pixels per line (PPL + 1) */
    uint32_t active_h;      /* lines of the even field (LPP + 1) */
    /* the work copy of the safety check registers and its state */
    uint32_t safety_attr[TI_K3_DSS_NUM_SAFETY];
    uint32_t safety_pos[TI_K3_DSS_NUM_SAFETY];
    uint32_t safety_size[TI_K3_DSS_NUM_SAFETY];
    uint32_t safety_ref[TI_K3_DSS_NUM_SAFETY];
    uint32_t safety_prev[TI_K3_DSS_NUM_SAFETY];   /* last signature */
    uint32_t safety_count[TI_K3_DSS_NUM_SAFETY];  /* frozen frames */
    uint32_t safety_frames[TI_K3_DSS_NUM_SAFETY]; /* frames since enable */
    bool safety_have[TI_K3_DSS_NUM_SAFETY];       /* safety_prev valid */
    uint32_t safety_seed;
    uint64_t background;    /* OVR_DEFAULT_COLOR2:DEFAULT_COLOR, ARGB12 */
    bool misr_ok;           /* the output is the background only */
} TIK3DssVp;

struct TIK3DssState {
    SysBusDevice parent_obj;

    MemoryRegion mmio;
    /* DISPC_FUNC_IRQ_PROC0-3, one per host */
    qemu_irq irq[TI_K3_DSS_NUM_HOST];
    /* DISPC_SAFETY_ERROR_IRQ_PROC0-3 */
    qemu_irq irq_safety[TI_K3_DSS_NUM_HOST];
    uint32_t val[TI_K3_DSS_NREGS];
    TIK3DssVp vp[TI_K3_DSS_NUM_VP];
    /* the video ports' pixel clock (from outside DSS0) */
    uint32_t pixel_clock_hz;
};

#endif
