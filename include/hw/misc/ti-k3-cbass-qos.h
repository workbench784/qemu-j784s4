/*
 * TI K3 CBASS QoS registers (J784S4), a stub: see hw/misc/ti-k3-cbass-qos.c
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_MISC_TI_K3_CBASS_QOS_H
#define HW_MISC_TI_K3_CBASS_QOS_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_CBASS_QOS "ti-k3-cbass-qos"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3CbassQos, TI_K3_CBASS_QOS)

typedef struct TIK3CbassQosReg {
    uint32_t off;
    uint32_t reset;
    uint32_t rw;        /* the R/W field bits */
} TIK3CbassQosReg;

typedef struct TIK3CbassQosBlock {
    const char *inst;   /* the sheet's instance (column header) */
    const char *region; /* the sheet's region name */
    uint64_t base;
    uint32_t size;
    uint32_t first;     /* index into the register table */
    uint32_t num;
} TIK3CbassQosBlock;

extern const TIK3CbassQosBlock ti_k3_cbass_qos_blocks[];
extern const int ti_k3_cbass_qos_num_blocks;

struct TIK3CbassQos {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    uint32_t block;
    uint32_t num;
    uint32_t *regs;
    bool logged;
    /*
     * The SoC's hook, called after a write that changes a stored value,
     * after reset and after a load (ti-j784s4.c: the R5 cores' QoS gates).
     */
    void (*changed)(void *opaque);
    void *changed_opaque;
};

/* The stored register at byte offset @off of the block, 0 where none */
uint32_t ti_k3_cbass_qos_reg(TIK3CbassQos *s, uint32_t off);

#endif
