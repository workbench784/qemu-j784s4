/*
 * TI K3 CBASS initiator-side security controls (J784S4 <CBASS>_ISC)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * See hw/misc/ti-k3-cbass-isc.c.
 */

#ifndef HW_MISC_TI_K3_CBASS_ISC_H
#define HW_MISC_TI_K3_CBASS_ISC_H

#include "hw/core/sysbus.h"
#include "qom/object.h"
#include "hw/misc/ti-k3-cbass-err.h"

#define TYPE_TI_K3_CBASS_ISC "ti-k3-cbass-isc"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3CbassIsc, TI_K3_CBASS_ISC)

/* The register sheets with CBASS ISC regions (the CBASS each sits in) */
enum {
    TI_K3_CBASS_ISC_MCU_CBASS0,
    TI_K3_CBASS_ISC_AC_NONSAFE0,
    TI_K3_CBASS_ISC_DATADEBUG0,
    TI_K3_CBASS_ISC_HC2_0,
    TI_K3_CBASS_ISC_IPPHY_SAFE0,
    TI_K3_CBASS_ISC_RC0,
    TI_K3_CBASS_ISC_PULSAR0_MEM,
    TI_K3_CBASS_ISC_PULSAR1_MEM,
    TI_K3_CBASS_ISC_PULSAR1_PERIPH,
    TI_K3_CBASS_ISC_VPAC_SCRM,  /* 248_VPAC0: the VPACs' SL2 interconnects */
    TI_K3_CBASS_ISC_NUM
};

/* One initiator port's ISC: numbered regions, then the default region */
typedef struct TIK3CbassIscEndpoint {
    const char *name;   /* the workbook's register name prefix */
    int cbass;          /* TI_K3_CBASS_ISC_* */
    uint64_t base;
    uint32_t regions;   /* numbered regions (DEF_CONTROL follows them) */
    uint8_t privid;     /* default Priv-ID (PRIV_ID reset) */
} TIK3CbassIscEndpoint;

extern const TIK3CbassIscEndpoint ti_k3_cbass_isc_endpoints[];
extern const int ti_k3_cbass_isc_num_endpoints;

/* The attributes an ISC rewrites (TRM SPRUJ52E 3.2.3.1, Figure 3-3) */
typedef struct TIK3CbassIscAttrs {
    uint8_t privid;
    bool secure;
    bool priv;
} TIK3CbassIscAttrs;

/*
 * One ISC region's CONTROL word @c applied to @a (TRM SPRUJ52E 3.2.3, the
 * workbook's ISC CONTROL fields): PRIV_ID 15:8 unless PASS 21, SEC 19:16
 * 0xA makes it secure (winning over NONSEC 20), PRIV 25:24 ORed into and
 * NOPRIV 27:26 cleared from the priv attribute (privileged enters as 01b).
 * The caller checks ENABLE 3:0.
 */
static inline void ti_k3_isc_ctl_apply(uint32_t c, TIK3CbassIscAttrs *a)
{
    uint32_t p;

    if (!(c & (1u << 21))) {
        a->privid = (c >> 8) & 0xff;
    }
    if (((c >> 16) & 0xf) == 0xa) {
        a->secure = true;
    } else if (c & (1u << 20)) {
        a->secure = false;
    }
    p = a->priv ? 1 : 0;
    p |= (c >> 24) & 3;
    p &= ~((c >> 26) & 3);
    a->priv = p != 0;
}

typedef struct TIK3CbassIscPort {
    TIK3CbassIsc *s;
    int ep;
} TIK3CbassIscPort;

struct TIK3CbassIsc {
    SysBusDevice parent_obj;

    /* one per endpoint, at its base (more than sysbus's mmio limit) */
    MemoryRegion *iomem;
    TIK3CbassIscPort *ports;    /* their opaques */
    bool *logged;               /* per endpoint: "no master" logged */
    uint32_t nregs;             /* words in regs */
    uint32_t *regs;             /* per endpoint, (regions + 1) x 8 words */
    uint32_t *first;            /* per endpoint: its first word in regs */
    /* the CBASSes' null-error loggers (links, may be NULL) */
    TIK3CbassErr *err[TI_K3_CBASS_ISC_NUM];
};

/* The endpoint index of the master with TI Route ID @routeid, or -1. */
int ti_k3_cbass_isc_of_route(uint16_t routeid);

/*
 * Pass @a (the attributes as the master issued them) through the ISC of
 * the master with Route ID @routeid for an access to @addr. False (and
 * @a unchanged) when the model knows no ISC for that master.
 */
bool ti_k3_cbass_isc_apply(TIK3CbassIsc *s, uint16_t routeid, uint64_t addr,
                           TIK3CbassIscAttrs *a);

/*
 * The Route ID of the port an access to @addr by the R5F core leaves on,
 * the core's main-port (CPUc_RMST/WMST) Route ID being @routeid: a MAIN
 * R5F core's PBDG_RMSTc/WMSTc (its VBUSM peripheral port) for
 * 0x02000000-0x03FFFFFF, else @routeid.
 */
uint16_t ti_k3_cbass_isc_r5f_port(uint16_t routeid, uint64_t addr);

/*
 * The null-error logger of the CBASS the master with Route ID @routeid
 * enters the interconnect through, when the model routes that master's
 * decode errors there (a DMA master whose ISC sits in a sub-CBASS), and
 * that CBASS's name into @name; else NULL.
 */
TIK3CbassErr *ti_k3_cbass_isc_entry_err(TIK3CbassIsc *s, uint16_t routeid,
                                        const char **name);

#endif
