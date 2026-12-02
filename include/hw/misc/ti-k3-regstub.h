/*
 * TI K3 table-driven register stub (FSS, OSPI wrapper, SDHCI tail)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_MISC_TI_K3_REGSTUB_H
#define HW_MISC_TI_K3_REGSTUB_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_REGSTUB "ti-k3-regstub"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3RegStubState, TI_K3_REGSTUB)

/* One 32-bit word of a register sheet (generated tables) */
typedef struct TIK3StubReg {
    uint16_t off;
    uint32_t reset, rw, w1tc, w1ts, wo;
    const char *name;
} TIK3StubReg;

typedef struct TIK3StubTable {
    const char *name;
    const TIK3StubReg *regs;
    unsigned n;
} TIK3StubTable;

struct TIK3RegStubState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    char *table_name;
    uint32_t window_offset;     /* the table offset of the window's byte 0 */
    uint32_t size;
    const TIK3StubTable *table;
    uint32_t nregs;
    uint32_t *val;
    unsigned long *logged;      /* one -d unimp line per register */
    /*
     * Status bits set a short time after reset (ti-k3-regstub.c
     * regstub_init_bits[]: OSPI_CFG_STAT, HyperBus RAM_STAT / DLL_STAT)
     */
    QEMUTimer *init_timer;
    unsigned n_init;
    int init_reg[2];
    uint32_t init_bits[2];
    /*
     * The stub that holds UHS2_ERR_INTR_STS when it is not this one (link
     * "uhs2-err": the SDHCI's 0x100-0xfff stub, whose
     * FORCE_UHSII_ERR_INT_STS sets it, points at its 0x80-0xf3 stub)
     */
    TIK3RegStubState *uhs2_err;
};

/*
 * Set @mask bits of the register at table offset @off to @val (a register
 * another model drives, e.g. CQ_CAPABILITIES from the SS's CTL_CFG_1).
 */
void ti_k3_regstub_set_bits(TIK3RegStubState *s, uint32_t off, uint32_t mask,
                            uint32_t val);

#endif
