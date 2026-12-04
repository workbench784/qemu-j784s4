/*
 * TI K3 power/sleep controller (PSC)
 *
 * See hw/misc/ti-k3-psc.c for the provenance and limits.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_K3_PSC_H
#define HW_MISC_TI_K3_PSC_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_PSC "ti-k3-psc"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3PscState, TI_K3_PSC)

#define TI_K3_PSC_MAX_PD        64
#define TI_K3_PSC_MAX_LPSC      128
#define TI_K3_PSC_MMIO_SIZE     0x1000
/* modules one LPSC's clock stop handshake can reach (MCAN4-9: six) */
#define TI_K3_PSC_CLKSTOP_MODS  8

struct TIK3PscState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;

    uint32_t pdctl[TI_K3_PSC_MAX_PD];
    uint32_t pdstat[TI_K3_PSC_MAX_PD];
    uint32_t mdctl[TI_K3_PSC_MAX_LPSC];
    uint32_t mdstat[TI_K3_PSC_MAX_LPSC];
    uint32_t railctl, railsel;
    /* MERRPR_j, PERRPR_j, EPCPR_j: pending error / EPC bits (see the .c) */
    uint32_t merrpr[TI_K3_PSC_MAX_LPSC / 32];
    uint32_t perrpr[TI_K3_PSC_MAX_PD / 32];
    uint32_t epcpr[TI_K3_PSC_MAX_PD / 32];
    qemu_irq psc_int;                       /* the combined PSC interrupt */
    qemu_irq lpsc_on[TI_K3_PSC_MAX_LPSC];   /* LPSC n in ENABLE */
    qemu_irq lpsc_rst[TI_K3_PSC_MAX_LPSC];  /* pulse: module reset asserted */
    /* LPSC n's module reset asserted: edges only, see the .c */
    qemu_irq lpsc_mrst[TI_K3_PSC_MAX_LPSC];

    uint32_t num_pd;
    uint32_t num_lpsc;
    /* "alwayson": domain 0 and LPSC 0 are on from reset (see the .c) */
    bool alwayson;
    /*
     * "boot-lpsc": an LPSC (and its power domain) that is on from reset
     * because the boot core it controls runs (UINT32_MAX: none; see the .c)
     */
    uint32_t boot_lpsc;
    /*
     * "rom-lpscs": LPSCs 0-31 (bit n: LPSC n) that TI's boot ROM leaves in
     * Enable, with their power domains on (0: none; see the .c)
     */
    uint32_t rom_lpscs;
    /*
     * "pd-on": a mask of power domains on from reset (PDCTL.NEXT and
     * PDSTAT on), their LPSCs left in SwRstDisable (see the .c)
     */
    uint64_t pd_on;
    /*
     * "aon-pds": a mask of always-on power domains ("PD can be disabled:
     * No"): on from reset as "pd-on", and a GO with PDCTL.NEXT off leaves
     * them on (see the .c)
     */
    uint64_t aon_pds;
    /*
     * "efuse-smrflex": the eFuse SmartReflex class 0 bits GBLSTAT.EF_SMRFLEX
     * (27:16) shows; 12 bits, 0 when no board gives them (see the .c)
     */
    uint32_t efuse_smrflex;
    /*
     * "on-lpsc": LPSCs in Enable from reset, with their power domains on:
     * the state the boot flow leaves when QEMU stands in for it (the .c)
     */
    uint32_t num_on_lpsc;
    uint8_t *on_lpsc;
    /* "lpsc-pd": the power domain of each LPSC; none given: domain 0 */
    uint32_t num_lpsc_pd;
    uint8_t *lpsc_pd;
    /* Called after every GO (a register write or the DMSC's) */
    void (*notify)(void *opaque);
    void *notify_opaque;
    /*
     * Called before a register read and by ti_k3_psc_refresh(): the
     * DMSC brings the LPSCs that follow a CPU's power up to date (an A72
     * core started or stopped by QEMU's own PSCI, see hw/misc/ti-dmsc.c)
     */
    void (*refresh)(void *opaque);
    void *refresh_opaque;
    /*
     * Clock stop handshake (see the .c): per LPSC, the modules wired by
     * ti_k3_psc_clkstop_connect(), their request lines, which of them
     * acknowledge (bit per module), whether the request is up and whether
     * a GO waits for the acknowledges (PTSTAT busy).
     */
    uint8_t cs_nmod[TI_K3_PSC_MAX_LPSC];
    qemu_irq cs_req[TI_K3_PSC_MAX_LPSC][TI_K3_PSC_CLKSTOP_MODS];
    uint8_t cs_ack[TI_K3_PSC_MAX_LPSC];
    uint8_t cs_req_up[TI_K3_PSC_MAX_LPSC];
    uint8_t cs_wait[TI_K3_PSC_MAX_LPSC];
    /*
     * ti_k3_psc_next_reset_warm(): the next reset is a warm one that
     * spares reset-isolated LPSCs (MDCTL.RESETISO) and their power
     * domains; iso_kept marks the LPSCs the reset's enter phase spared,
     * for its hold phase (not migrated: set and used within one reset)
     */
    bool warm_next;
    uint8_t iso_kept[TI_K3_PSC_MAX_LPSC];
};

/*
 * The DMSC's (TI firmware's) path to a PSC: SET_DEVICE and
 * SET_DEVICE_RESETS drive the LPSCs of a device (hw/misc/ti-dmsc.c).
 * MDCTL.NEXT values: 0 SwRstDisable, 1 SyncReset, 2 Disable, 3 Enable.
 */
void ti_k3_psc_set_module(TIK3PscState *s, unsigned lpsc, unsigned next,
                          bool lrstz, bool reset_iso);
void ti_k3_psc_set_domain(TIK3PscState *s, unsigned pd, bool on);
unsigned ti_k3_psc_module_state(const TIK3PscState *s, unsigned lpsc);
bool ti_k3_psc_domain_on(const TIK3PscState *s, unsigned pd);
unsigned ti_k3_psc_lpsc_domain(const TIK3PscState *s, unsigned lpsc);
uint32_t ti_k3_psc_num_lpsc(const TIK3PscState *s);
void ti_k3_psc_set_notify(TIK3PscState *s, void (*fn)(void *opaque),
                          void *opaque);
/* MDCTL.LRSTZ (bit 8) of @lpsc: 1 local reset released */
bool ti_k3_psc_module_lrstz(const TIK3PscState *s, unsigned lpsc);
/* MDCTL.RESETISO (bit 12) of @lpsc: the module is reset-isolated */
bool ti_k3_psc_module_reset_iso(const TIK3PscState *s, unsigned lpsc);
/*
 * The next reset of @s is a warm one (RESET_REQz, SW_MAIN_WARMRST): an
 * LPSC with MDCTL.RESETISO set and its power domain keep their state
 * (TRM SPRUJ52E 5.3.7.5 step 3); the flag falls with that reset.
 */
void ti_k3_psc_next_reset_warm(TIK3PscState *s);
void ti_k3_psc_set_refresh(TIK3PscState *s, void (*fn)(void *opaque),
                           void *opaque);
/* Before reading the LPSC states outside a register read (psc-gate) */
void ti_k3_psc_refresh(TIK3PscState *s);
/*
 * Wire one module of LPSC @lpsc into its clock stop handshake: @req is
 * the module's clock stop request input; the module drives the returned
 * line with its acknowledge (level). Call before the machine's first
 * reset.
 */
qemu_irq ti_k3_psc_clkstop_connect(TIK3PscState *s, unsigned lpsc,
                                   qemu_irq req);

#endif
