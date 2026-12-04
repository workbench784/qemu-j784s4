/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * TI J7 compute cluster Priv-ID and debug configuration registers
 * (COMPUTE_CLUSTERHP0_DMSC_PRIVID 0x45830000 and the debug configuration
 * block 0x45900000; workbook sheet 61, region CC).
 */
#ifndef HW_MISC_TI_J7_CC_PRIVID_H
#define HW_MISC_TI_J7_CC_PRIVID_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_J7_CC_PRIVID "ti-j7-cc-privid"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ7CcPrividState, TI_J7_CC_PRIVID)

#define TI_J7_CC_PRIVID_SIZE    0x4000  /* TRM Table 2-1: 16 KB each */
#define TI_J7_CC_PRIVID_NPAC    8       /* COREPAC 0, 1 (A72), 4-7 (C7x) */
#define TI_J7_CC_PRIVID_NDBG    5       /* MSMC, MSMC4-7 */

struct TIJ7CcPrividState {
    SysBusDevice parent_obj;
    MemoryRegion privid_io;     /* mmio 0: 0x45830000 */
    MemoryRegion dbg_io;        /* mmio 1: 0x45900000 */

    /* per COREPAC: CORE0-3 CPU_PRIVID, CACHEACC_PRIVID; and their LOCKs */
    uint32_t privid[TI_J7_CC_PRIVID_NPAC][5];
    uint32_t lock[TI_J7_CC_PRIVID_NPAC][5];
    uint32_t core_dbg[TI_J7_CC_PRIVID_NPAC][4];
    uint32_t msmc_dbg[TI_J7_CC_PRIVID_NDBG];

    /*
     * The Priv ID system firmware gives the A72 cores (TISCI's priv-id
     * list: 1 for every A72 host); 0: none, the registers keep TI's reset.
     */
    uint8_t a72_sysfw_privid;

    /*
     * A72 core 4p + c, whose DBGEN/NIDEN inputs COREPACp_COREc_DBG_CFG
     * drives; set by the SoC before realize, NULL: no such core.
     */
    CPUState *a72_cpu[8];
};

/* The Priv ID core @core of A72 cluster @cluster carries (its CPU_PRIVID). */
uint8_t ti_j7_cc_privid_a72(TIJ7CcPrividState *s, unsigned cluster,
                            unsigned core);

#endif /* HW_MISC_TI_J7_CC_PRIVID_H */
