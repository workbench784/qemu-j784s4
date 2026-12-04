/*
 * TI J784S4 firewalls: enforcement, the CBASS_FW register view and the
 * _GLB exception loggers (see hw/arm/ti-j784s4-fwl.c)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_TI_J784S4_FWL_H
#define HW_ARM_TI_J784S4_FWL_H

#include "hw/core/sysbus.h"
#include "qom/object.h"
#include "hw/misc/ti-dmsc.h"
#include "hw/misc/ti-k3-cbass-isc.h"

#define TYPE_TI_J784S4_FWL "ti-j784s4-fwl"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4Fwl, TI_J784S4_FWL)

/* Which masters cross a firewall (generated table, TI_J784S4_FWL_PATH_*) */
enum {
    TI_J784S4_FWL_PATH_ALL,
    TI_J784S4_FWL_PATH_NAVSS0,  /* NAVSS0's own masters (UDMAP, rings) */
    TI_J784S4_FWL_PATH_A72SS0,  /* initiator firewall: A72 cluster 0 */
    TI_J784S4_FWL_PATH_A72SS1,
    TI_J784S4_FWL_PATH_DRU0,    /* initiator firewall: DRU0 */
};

typedef struct TIJ784S4FwlCover {
    uint64_t lo, hi;            /* protected range, inclusive */
    uint16_t id;                /* Firewall ID */
    uint16_t chan_first;        /* channelized: channel number at lo */
    uint32_t chan_size;         /* channelized: bytes a channel; 0: region */
    uint8_t path;
    int16_t glb;                /* logger index, -1: none */
    uint16_t chan_len;          /* channelized: bytes guarded from each
                                   channel's start; 0: all chan_size */
    uint64_t local;             /* region START/END relative to it (the
                                   VPACs' SCRP and SCRM firewalls); 0: SoC */
} TIJ784S4FwlCover;

typedef struct TIJ784S4FwlGlb {
    const char *name;
    uint64_t base;
    uint32_t pid;               /* 0: no PID row in the workbook */
} TIJ784S4FwlGlb;

typedef struct TIJ784S4FwlGlbState {
    uint32_t dest_id;
    uint32_t control;
    uint32_t log[6];            /* HEADER0, HEADER1, DATA0-3 */
    bool pend;
    uint32_t held;              /* violations not logged: one was pending */
} TIJ784S4FwlGlbState;

typedef struct TIJ784S4FwlOvl {
    MemoryRegion mr;
    struct TIJ784S4Fwl *s;
    hwaddr base;
} TIJ784S4FwlOvl;

struct TIJ784S4Fwl {
    SysBusDevice parent_obj;

    /* properties */
    TIDmscState *dmsc;
    MemoryRegion *root;         /* the system address space's root */
    bool enforce;
    uint8_t other_privid;       /* qtest and no-modelled-master accesses */
    bool other_secure;
    bool other_user;
    bool other_debug;           /* a debug transaction (DebugSS) */
    bool check_other;           /* check qtest/unknown masters too */
    /*
     * Firewalls on which qtest's own accesses are checked as a host's
     * (qtest-host-fwls) when check-other is off, and that host's identity.
     */
    char *host_fwls_str;
    GArray *host_fwls;          /* uint16_t Firewall IDs */
    uint8_t host_privid;
    bool host_secure;
    bool host_user;

    MemoryRegion ovl;           /* the enforcement overlays' container */
    MemoryRegion fwview;        /* CBASS_FW registers, 0x45000000 */
    MemoryRegion glbview;       /* _GLB loggers, 0x45b00000 */
    uint32_t num_glb;
    TIJ784S4FwlGlbState *glb;
    qemu_irq *glb_irq;
    uint32_t num_fwls;
    GPtrArray **ovls;           /* per DMSC firewall index */
    GArray **covers;            /* cover indices per DMSC firewall index */
    int32_t *cover_fwl;         /* DMSC firewall index per cover entry */
    uint64_t *cover_maxhi;
    uint32_t num_fwview;
    struct TIJ784S4FwlView *fwviews;
    uint64_t checked, blocked;
    uint32_t held;              /* all loggers' held violations */
};

/* The DMSC's fwl_notify. */
void ti_j784s4_fwl_notify(void *opaque, int fwl);

/*
 * Take the enforcement overlays out of the map (true) or put them back
 * (false), each in its own memory transaction: for a scan of the map's
 * devices (the MAIN reset's domain scan), which the overlays would hide.
 */
void ti_j784s4_fwl_set_bypass(TIJ784S4Fwl *s, bool bypass);

/*
 * A module reset of the subsystem holding firewalls @lo..@hi (IDs) and
 * the _GLB logger named @glb: those firewalls to the workbook's resets,
 * the logger cleared.
 */
void ti_j784s4_fwl_module_reset(TIJ784S4Fwl *s, const char *glb,
                                uint16_t lo, uint16_t hi);

/*
 * Check an access a device issues with another master's attributes (a
 * proxy's target burst) against the firewalls over @a, as a bus access
 * through the overlays would be (logged, counted): MEMTX_OK or
 * MEMTX_ERROR. @opaque: the TIJ784S4Fwl (a TIK3RingTargetCheck).
 */
MemTxResult ti_j784s4_fwl_access(void *opaque, hwaddr a, unsigned size,
                                 bool write, MemTxAttrs attrs);

/*
 * The credentials (Priv-ID, secure, privilege) the firewalls see for an
 * access with @attrs at @a, as its master's ISC leaves them: false for a
 * master the firewalls do not check (qtest unless check-other). @opaque:
 * the TIJ784S4Fwl (a TIK3RingCreds).
 */
bool ti_j784s4_fwl_creds(void *opaque, MemTxAttrs attrs, bool write,
                         hwaddr a, TIK3CbassIscAttrs *c);

#endif
