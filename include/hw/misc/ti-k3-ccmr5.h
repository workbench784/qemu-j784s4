/*
 * TI K3 R5FSS CCMR5 (CPU compare module), COMPARE_CFG registers
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_MISC_TI_K3_CCMR5_H
#define HW_MISC_TI_K3_CCMR5_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_CCMR5 "ti-k3-ccmr5"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3Ccmr5State, TI_K3_CCMR5)

#define TI_K3_CCMR5_MMIO_SIZE 0x100
/* compare blocks: CCMSR1/KEYR1 CPU output, 2 VIM, 3 inactivity monitor */
#define TI_K3_CCMR5_BLOCKS 3

/*
 * sysbus IRQs (pulses, to the cluster's ESM): TI's names
 * SELFTEST_ERR, COMPARE_ERR, BUS_MONITOR_ERR, VIM_COMPARE_ERR,
 * CCM_COMPARE_STAT.
 */
enum {
    TI_K3_CCMR5_IRQ_SELFTEST,
    TI_K3_CCMR5_IRQ_COMPARE,
    TI_K3_CCMR5_IRQ_BUS_MONITOR,
    TI_K3_CCMR5_IRQ_VIM_COMPARE,
    TI_K3_CCMR5_IRQ_COMPARE_STAT,
    TI_K3_CCMR5_IRQ_NUM,
};

struct TIK3Ccmr5State {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq[TI_K3_CCMR5_IRQ_NUM];

    uint32_t sr[TI_K3_CCMR5_BLOCKS];
    uint32_t key[TI_K3_CCMR5_BLOCKS];
    uint32_t polcntrl;
    bool logged;    /* the -d unimp line about the compare was given */
};

#endif
