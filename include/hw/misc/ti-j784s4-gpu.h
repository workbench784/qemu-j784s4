/*
 * TI J784S4 GPU wrapper registers (GPU_BXS464_WRAP0_GPU_SS_0)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_J784S4_GPU_H
#define HW_MISC_TI_J784S4_GPU_H

#include "hw/core/sysbus.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "hw/misc/ti-k3-ctrlmmr.h"
#include "hw/misc/ti-k3-gtc.h"
#include "qom/object.h"

#define TYPE_TI_J784S4_GPU "ti-j784s4-gpu"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4GpuState, TI_J784S4_GPU)

#define TI_J784S4_GPU_SIZE      0x80000
#define TI_J784S4_GPU_NUM_REGS  933

/* sysbus IRQ outputs */
#define TI_J784S4_GPU_IRQ_SAFETY    0   /* GPU_SAFETY_IRQ_OUT_0 */
#define TI_J784S4_GPU_IRQ_PWRCTRL   1   /* GPU_PWRCTRL_REQ_OUT_0 */
#define TI_J784S4_GPU_IRQ_OS0       2   /* OS_IRQ_OUT_0-3: 2-5 */
#define TI_J784S4_GPU_NUM_OS_IRQ    4
#define TI_J784S4_GPU_NUM_IRQ       (TI_J784S4_GPU_IRQ_OS0 + \
                                     TI_J784S4_GPU_NUM_OS_IRQ)

/* MAIN CTRL_MMR0: the GPU's general purpose and power control registers */
#define TI_J784S4_GPU_CMMR_GP_IN_REQ    0x4500
#define TI_J784S4_GPU_CMMR_GP_IN_ACK    0x4504
#define TI_J784S4_GPU_CMMR_GP_OUT_REQ   0x4508
#define TI_J784S4_GPU_CMMR_GP_OUT_ACK   0x450c
#define TI_J784S4_GPU_CMMR_PWR_REQ      0x45c0
#define TI_J784S4_GPU_CMMR_PWR_ACK      0x45c4

struct TIJ784S4GpuState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq[TI_J784S4_GPU_NUM_IRQ];
    Clock *clk;                 /* the GPU core clock; TIMER counts it */
    TIK3CtrlMmrState *ctrlmmr;  /* link "ctrlmmr": MAIN CTRL_MMR0 */
    TIK3GtcState *gtc;          /* link "gtc": SOC_TIMER_GRAY */

    uint64_t regs[TI_J784S4_GPU_NUM_REGS];
    uint64_t timer_cycles;      /* core cycles up to timer_ns */
    int64_t timer_ns;           /* QEMU_CLOCK_VIRTUAL */
    uint64_t timer_hz;          /* the core clock's rate since timer_ns */
    uint8_t handshake;          /* the pin states that raised their events */
    bool out_req;               /* gpio_tx_req as last driven */
    bool pwr_req;               /* pwrctrl_req as last driven */
};

/*
 * A guest write reached MAIN CTRL_MMR0 register @offset: the pins the GPU
 * takes from it (GP_IN_REQ, GP_OUT_ACK, PWR_ACK) may have changed.
 */
void ti_j784s4_gpu_ctrlmmr_written(TIJ784S4GpuState *s, hwaddr offset);

/*
 * The GPU's LPSC module reset (MAIN PSC0 LPSC 86 LPSC_gpucom): a cold reset
 * of the wrapper, after which its pins into CTRL_MMR0 follow the reset
 * registers.
 */
void ti_j784s4_gpu_module_reset(TIJ784S4GpuState *s);

#endif
