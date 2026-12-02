/*
 * TI K3 CTSET2 (counter/timer set, hardware event trace and profiling)
 *
 * See hw/misc/ti-k3-ctset2.c for the provenance and limits.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_K3_CTSET2_H
#define HW_MISC_TI_K3_CTSET2_H

#include "hw/core/sysbus.h"
#include "qemu/timer.h"
#include "qom/object.h"

#define TYPE_TI_K3_CTSET2 "ti-k3-ctset2"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3Ctset2State, TI_K3_CTSET2)

#define TI_K3_CTSET2_MMIO_SIZE  0x2000
#define TI_K3_CTSET2_NREGS      (TI_K3_CTSET2_MMIO_SIZE / 4)
#define TI_K3_CTSET2_NCNT       32      /* CTCR0-31, CTCNTR0-31 */
#define TI_K3_CTSET2_NEVT       256     /* "event" inputs (INPSEL, 8 bits) */

struct TIK3Ctset2State {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    qemu_irq irq;

    /* One word per 32-bit register offset; unlisted words read 0. */
    uint32_t regs[TI_K3_CTSET2_NREGS];
    /* CTIRQENABLE_SET / CTIRQENABLE_CLR: one state, two views. */
    uint32_t irq_enable;
    /* CTINTVLR0-15 present (16) or not (0); see ti-k3-ctset2.c. */
    uint32_t num_timers;
    /* counters present; the first num_match_timers have an interval match */
    uint32_t num_counters;
    uint32_t num_match_timers;
    /* the counting clock (duration and watchdog modes) */
    uint32_t clk_hz;

    /* levels of the "event" inputs */
    uint32_t evt[TI_K3_CTSET2_NEVT / 32];
    /* clock cycle at which each counter's count was last brought up to date */
    uint64_t last_cyc[TI_K3_CTSET2_NCNT];
    /* counters stopped by an interval match without RESTART */
    uint32_t stopped;
    /* watchdog-mode counters started by their start event */
    uint32_t wd_run;
    /* chain-read shadows of the odd counters (CTCR2k CHNSDW) */
    uint32_t shadow[TI_K3_CTSET2_NCNT / 2];
    /* the next interval match or chain carry of a clocked counter */
    QEMUTimer *timer;
};

#endif
