/*
 * TI K3 video codec (CODEC0/CODEC1, Chips&Media WAVE521CL): the host
 * interface and the V-CPU's boot and query handshakes, no coding
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_MISC_TI_K3_WAVE521_H
#define HW_MISC_TI_K3_WAVE521_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_WAVE521 "ti-k3-wave521"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3Wave521State, TI_K3_WAVE521)

/* The VPU window (TRM Table 2-1 CODEC0_VPU / CODEC1_VPU, 64 KB each) */
#define TI_K3_WAVE521_SIZE      0x10000
/* host registers (sheet 28_CODEC0, 0x00-0xC0) and the command file */
#define TI_K3_WAVE521_NREGS     (0x200 / 4)
/* V-CPU fast-IO space: 16-bit addresses (VPU_FIO_CTRL_ADDR FIO_ADDR) */
#define TI_K3_WAVE521_FIO_WORDS (0x10000 / 4)

struct TIK3Wave521State {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    qemu_irq irq;
    /* QOM path, set at realize: names the instance in logs */
    char *path;

    uint32_t regs[TI_K3_WAVE521_NREGS];
    uint32_t fio[TI_K3_WAVE521_FIO_WORDS];
    bool vcpu_running;

    /* properties: what the emulated firmware reports */
    uint32_t product_code;
    uint32_t fw_version;
};

#endif
