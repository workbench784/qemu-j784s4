/*
 * TI J784S4: the DMPAC's hardware thread scheduler (DMPAC0_HTS_0)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_J784S4_DMPAC_HTS_H
#define HW_MISC_TI_J784S4_DMPAC_HTS_H

#include "hw/core/sysbus.h"
#include "qemu/timer.h"
#include "qom/object.h"

#define TYPE_TI_J784S4_DMPAC_HTS "ti-j784s4-dmpac-hts"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4DmpacHtsState, TI_J784S4_DMPAC_HTS)

/* the TRM's region DMPAC0_HTS_S_VBUSP (Table 2-1) */
#define TI_J784S4_DMPAC_HTS_SIZE    0x8000
/* the words up to the sheet's last register (0x2658) */
#define TI_J784S4_DMPAC_HTS_WORDS   (0x265c / 4)
/* pipelines (PIPELINE_CONTROL_0-6) */
#define TI_J784S4_DMPAC_HTS_NPIPES  7
/* DMPAC0_INTD_0 inputs: PIPE_DONE 0-3; TDONE / WDTIMER_ERR of HWA 0, 1, 7, 8 */
#define TI_J784S4_DMPAC_HTS_NPIPE_EV 4
#define TI_J784S4_DMPAC_HTS_NHWA_EV  4
/*
 * "engine" outputs, in the order of the DMPAC top block's "hts" inputs:
 * DOF start, DOF task start, SDE init, SDE task start
 */
#define TI_J784S4_DMPAC_HTS_NENGINE  4

typedef struct TIJ784S4DmpacHtsPipeTimer {
    TIJ784S4DmpacHtsState *s;
    int p;
} TIJ784S4DmpacHtsPipeTimer;

struct TIJ784S4DmpacHtsState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    /* indexed by offset / 4; words with no register stay 0 */
    uint32_t regs[TI_J784S4_DMPAC_HTS_WORDS];
    /* by offset / 4: index in the register table, -1 none */
    int16_t index[TI_J784S4_DMPAC_HTS_WORDS];
    /* registers whose "stored only" line is out (not migrated) */
    unsigned long *logged;

    /* a frame of pipeline p runs (PIPE_EN 0 -> 1 until done) */
    uint8_t run;
    /* the frame of pipeline p is held (see hts_pipe_held) */
    uint8_t stalled;
    /* the HWA0 (DOF) watchdog expired in the current frame */
    bool wdt_fired;
    /* a host SET_PEND waits on spare consumer i (HWA12 / HWA13 CONS0) */
    uint8_t host_pend;
    /* QEMU_CLOCK_VIRTUAL ns at the start of pipeline p's frame */
    int64_t run_start[TI_J784S4_DMPAC_HTS_NPIPES];
    QEMUTimer *pipe_timer[TI_J784S4_DMPAC_HTS_NPIPES];
    TIJ784S4DmpacHtsPipeTimer pipe_cb[TI_J784S4_DMPAC_HTS_NPIPES];
    QEMUTimer *wdt_timer;
    qemu_irq pipe_done[TI_J784S4_DMPAC_HTS_NPIPE_EV];
    qemu_irq tdone[TI_J784S4_DMPAC_HTS_NHWA_EV];
    qemu_irq wdt_err[TI_J784S4_DMPAC_HTS_NHWA_EV];
    qemu_irq engine[TI_J784S4_DMPAC_HTS_NENGINE];

    /* properties */
    uint32_t frame_ns;          /* simulated time from PIPE_EN to done */
    uint64_t clk_hz;            /* DMPAC clock, watchdog and BW limiter */
};

#endif
