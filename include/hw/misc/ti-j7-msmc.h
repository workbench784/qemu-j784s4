/* SPDX-License-Identifier: GPL-2.0-or-later */
/* TI J7 MSMC configuration registers (MSMC_CFGS0): a stub. */
#ifndef HW_MISC_TI_J7_MSMC_H
#define HW_MISC_TI_J7_MSMC_H

#include "hw/core/sysbus.h"
#include "qemu/timer.h"
#include "qom/object.h"

#define TYPE_TI_J7_MSMC "ti-j7-msmc-cfg"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ7MsmcState, TI_J7_MSMC)

#define TI_J7_MSMC_SIZE   0x10000   /* the registers; TRM's window 16 MB */
#define TI_J7_MSMC_NREGS  35

/*
 * The originator of a command the null slave takes, as NULL_SLV_STAT1
 * captures it (TRM SPRUJ52E 8.1.2.5): ROUTEID, PRIVID, EMU, SEC, PRIV.
 */
typedef struct TIJ7MsmcCmdInfo {
    uint16_t routeid;       /* TI Route ID (12 bits), 0 if none */
    uint8_t privid;         /* TI Priv ID */
    bool secure;
    bool priv;              /* a privileged access */
    bool emu;               /* a debugger's (emulation) access */
} TIJ7MsmcCmdInfo;

/*
 * Fills @ci for the access now being dispatched with @attrs at the system
 * address @addr (a write if @write). Called from within a MemoryRegion
 * access.
 */
typedef void (*TIJ7MsmcWhoFn)(void *opaque, hwaddr addr, MemTxAttrs attrs,
                              bool write, TIJ7MsmcCmdInfo *ci);

struct TIJ7MsmcState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    MemoryRegion null_win;          /* mmio 1: the SRAM window past SRAM */
    MemoryRegion carve;             /* mmio 2: the SRAM's top, as cache */

    uint64_t reg[TI_J7_MSMC_NREGS];
    uint64_t null_raw, null_en;     /* null-target error flag, enable */
    /*
     * The snoop filter walk a cache resize and a writeback-invalidate
     * share (TRM 8.1.2.3.3): one of them at a time, until busy_timer.
     */
    QEMUTimer busy_timer;
    bool resize_busy;               /* CACHE_CTRL SZ_TRANSITION */
    bool wbinv_busy;                /* WBINV_CTRL WBINV_ACTIVE */
    uint8_t resize_size;            /* CACHE_SIZE when the resize ends */
    uint64_t warned;                /* LOG_UNIMP once per register */
    bool msmc2;                     /* MSMC2_CFGS0's extra registers */
    /* the SRAM behind this MSMC (0: none, no mmio 1 and 2) */
    uint64_t sram_base, sram_size, window_size;
    uint32_t sram_groups;           /* way groups; the cache takes 1 each */
    TIJ7MsmcWhoFn who;              /* the SoC's master lookup, or NULL */
    void *who_opaque;
};

/*
 * An access the MSMC cannot send to its target, at @addr (a system
 * address) and of @size bytes: its null slave takes it (TRM SPRUJ52E
 * 8.1.2.5, Table 8-4 addressing error) - the NULL_SLV event, count and
 * capture as for the SRAM window. The caller answers the access with
 * MEMTX_DECODE_ERROR.
 */
void ti_j7_msmc_null_access(TIJ7MsmcState *s, hwaddr addr, unsigned size,
                            bool write, MemTxAttrs attrs);

/*
 * The SoC's lookup of an access's Route ID, Priv ID, security, privilege
 * and emulation status for the null slave's capture (NULL: SECURE, PRIV
 * and EMU from @attrs, ROUTEID and PRIVID 0).
 */
void ti_j7_msmc_set_who(TIJ7MsmcState *s, TIJ7MsmcWhoFn fn, void *opaque);

#endif /* HW_MISC_TI_J7_MSMC_H */
