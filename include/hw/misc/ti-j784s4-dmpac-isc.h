/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * TI J784S4 DMPAC0 SL2 DMSC-side ISCs (DMPAC_SL2_DMSC_ISC).
 * See hw/misc/ti-j784s4-dmpac-isc.c.
 */
#ifndef HW_MISC_TI_J784S4_DMPAC_ISC_H
#define HW_MISC_TI_J784S4_DMPAC_ISC_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_J784S4_DMPAC_ISC "ti-j784s4-dmpac-isc"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4DmpacIsc, TI_J784S4_DMPAC_ISC)

#define TI_J784S4_DMPAC_ISC_EPS     5       /* endpoints (SL2 master ports) */
#define TI_J784S4_DMPAC_ISC_SIZE    0x400   /* each endpoint's window */
#define TI_J784S4_DMPAC_ISC_WORDS   9       /* CONTROL..DEF_CONTROL */

typedef struct TIJ784S4DmpacIscEndpoint {
    const char *name;   /* the workbook's register name prefix */
    uint64_t base;
    uint8_t privid;     /* default Priv-ID (PRIV_ID reset) */
} TIJ784S4DmpacIscEndpoint;

extern const TIJ784S4DmpacIscEndpoint ti_j784s4_dmpac_isc_endpoints[];

typedef struct TIJ784S4DmpacIscPort {
    TIJ784S4DmpacIsc *s;
    int ep;
} TIJ784S4DmpacIscPort;

struct TIJ784S4DmpacIsc {
    SysBusDevice parent_obj;
    MemoryRegion iomem[TI_J784S4_DMPAC_ISC_EPS];
    TIJ784S4DmpacIscPort port[TI_J784S4_DMPAC_ISC_EPS];
    /* per endpoint, words 0x0-0x20 (the 0x4/0x8/0xC words reserved) */
    uint32_t regs[TI_J784S4_DMPAC_ISC_EPS][TI_J784S4_DMPAC_ISC_WORDS];
    bool logged[TI_J784S4_DMPAC_ISC_EPS];
};

#endif /* HW_MISC_TI_J784S4_DMPAC_ISC_H */
