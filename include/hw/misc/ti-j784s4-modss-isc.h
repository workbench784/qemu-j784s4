/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * TI J784S4 NAVSS MODSS DMSC-side ISCs (MCU_NAVSS0_MODSS_DMSC_ISC,
 * NAVSS0_MODSS_DMSC_ISC, NAVSS0_UDMASS_DMSC_ISC). See
 * hw/misc/ti-j784s4-modss-isc.c.
 */
#ifndef HW_MISC_TI_J784S4_MODSS_ISC_H
#define HW_MISC_TI_J784S4_MODSS_ISC_H

#include "hw/core/sysbus.h"
#include "qom/object.h"
#include "hw/misc/ti-k3-cbass-isc.h"

#define TYPE_TI_J784S4_MODSS_ISC "ti-j784s4-modss-isc"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4ModssIsc, TI_J784S4_MODSS_ISC)

#define TI_J784S4_MODSS_ISC_EPS     6       /* endpoints (master ports) */
#define TI_J784S4_MODSS_ISC_SIZE    0x400   /* each endpoint's window */
#define TI_J784S4_MODSS_ISC_WORDS   9       /* CONTROL..DEF_CONTROL */

typedef struct TIJ784S4ModssIscEndpoint {
    const char *name;   /* the workbook's register name prefix */
    uint64_t base;
    uint8_t privid;     /* default Priv-ID (PRIV_ID reset) */
} TIJ784S4ModssIscEndpoint;

extern const TIJ784S4ModssIscEndpoint ti_j784s4_modss_isc_endpoints[];

typedef struct TIJ784S4ModssIscPort {
    TIJ784S4ModssIsc *s;
    int ep;
} TIJ784S4ModssIscPort;

struct TIJ784S4ModssIsc {
    SysBusDevice parent_obj;
    MemoryRegion iomem[TI_J784S4_MODSS_ISC_EPS];
    TIJ784S4ModssIscPort port[TI_J784S4_MODSS_ISC_EPS];
    /* per endpoint, words 0x0-0x20 (the 0x4/0x8/0xC words reserved) */
    uint32_t regs[TI_J784S4_MODSS_ISC_EPS][TI_J784S4_MODSS_ISC_WORDS];
    bool logged[TI_J784S4_MODSS_ISC_EPS];
};

/*
 * Rewrite @a (Priv-ID, secure, privilege) of an access by the master with
 * TI Route ID @routeid to @addr as the endpoint of that master port does
 * (REGION_0 when enabled in address mode and holding @addr, or enabled
 * in channel mode with START_ADDRESS_L 11:0 equal to @chan, the access's
 * channel number or -1 for none; else DEF_CONTROL). False, @a untouched,
 * for a Route ID that is none of the five ports'. @s NULL: false.
 */
bool ti_j784s4_modss_isc_apply(TIJ784S4ModssIsc *s, uint16_t routeid,
                               uint64_t addr, int chan,
                               TIK3CbassIscAttrs *a);

#endif /* HW_MISC_TI_J784S4_MODSS_ISC_H */
