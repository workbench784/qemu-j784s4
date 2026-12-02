/*
 * TI K3 General-Purpose Memory Controller (GPMC0, J784S4 TRM 12.3.4)
 *
 * See hw/misc/ti-k3-gpmc.c for the provenance and limits.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_K3_GPMC_H
#define HW_MISC_TI_K3_GPMC_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_GPMC "ti-k3-gpmc"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3GpmcState, TI_K3_GPMC)

#define TI_K3_GPMC_CFG_SIZE     0x400           /* register file, 1 KB */
#define TI_K3_GPMC_DATA_SIZE    0x8000000       /* data window, 128 MB */
#define TI_K3_GPMC_CS           8               /* GPMC_CONFIG1..7_j */
#define TI_K3_GPMC_CS_REGS      7
#define TI_K3_GPMC_WAIT_PINS    4
#define TI_K3_GPMC_FIFO         64              /* prefetch FIFO, bytes */
#define TI_K3_GPMC_HAM_RESULTS  9               /* GPMC_ECC_RESULT_j */
#define TI_K3_GPMC_BCH_BUFS     8               /* sectors */
#define TI_K3_GPMC_BCH_WORDS    7               /* BCH_RESULT_0..6 */
#define TI_K3_GPMC_BCH_SECTIONS 40              /* wrap-mode sections */

struct TIK3GpmcState {
    SysBusDevice parent_obj;
    MemoryRegion cfg;
    MemoryRegion data;
    qemu_irq irq;
    qemu_irq wp;
    /* the data window's SoC address (property), for decode and ERR */
    uint64_t data_base;

    uint32_t sysconfig;
    uint32_t sysstatus;
    uint32_t irqstatus;
    uint32_t irqenable;
    uint32_t timeout_control;
    uint32_t err_address;
    uint32_t err_type;
    uint32_t config;
    uint32_t cs[TI_K3_GPMC_CS][TI_K3_GPMC_CS_REGS];
    uint32_t prefetch_config1;
    uint32_t prefetch_config2;
    uint32_t prefetch_control;
    uint32_t ecc_config;
    uint32_t ecc_control;
    uint32_t ecc_size_config;
    uint32_t ecc_result[TI_K3_GPMC_HAM_RESULTS];
    uint32_t bch[TI_K3_GPMC_BCH_BUFS][TI_K3_GPMC_BCH_WORDS];

    /* WAIT0-3 input levels (gpio "wait") */
    uint32_t wait_level;

    /* Hamming accumulator: units in the current result, parity bits */
    uint32_t ham_count;
    uint32_t ham_acc;

    /* BCH sequencer: section index, nibbles done in it; done flag */
    uint32_t bch_section;
    uint32_t bch_nibbles;
    bool bch_done;

    /* prefetch / write-posting engine */
    uint8_t fifo[TI_K3_GPMC_FIFO];
    uint32_t fifo_count;        /* bytes held (both modes) */
    uint32_t fifo_last;         /* last byte read from the FIFO */
    uint32_t count_value;       /* COUNTVALUE */
    bool engine_waiting;        /* SYNCHROMODE: started, waiting for edge */
};

#endif
