/*
 * TI K3 PLL controller (PLLCTRL0, WKUP_PLLCTRL0 of the J784S4)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_K3_PLLCTRL_H
#define HW_MISC_TI_K3_PLLCTRL_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_PLLCTRL "ti-k3-pllctrl"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3PllCtrlState, TI_K3_PLLCTRL)

/* TRM SPRUJ52E Table 2-1 (03-2-memory-maps.md l.75, l.3672): 512 B */
#define TI_K3_PLLCTRL_SIZE      0x200
#define TI_K3_PLLCTRL_NDIV      2

struct TIK3PllCtrlState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    uint32_t pllctl;
    uint32_t plldiv[TI_K3_PLLCTRL_NDIV];    /* as written */
    uint32_t ratio[TI_K3_PLLCTRL_NDIV];     /* applied by GOSET: div - 1 */
    uint32_t pllcmd;
    uint32_t alnctl;
    uint32_t dchange;
    uint32_t other[TI_K3_PLLCTRL_SIZE / 4];  /* stub: stored, unmodelled */

    void (*notify)(void *opaque);
    void *notify_opaque;
    bool (*lock_fn)(void *opaque);  /* the PLL's STAT.LOCK; none: 1 */
    void *lock_opaque;
};

/* The divider PLLDIV1 (n = 0) or PLLDIV2 (n = 1) applies: 1-32. */
uint32_t ti_k3_pllctrl_div(TIK3PllCtrlState *s, unsigned n);
/* SYSCLKOUT's mux: true for the PLL clock, false for the bypass clock. */
bool ti_k3_pllctrl_pll_selected(TIK3PllCtrlState *s);
void ti_k3_pllctrl_set_notify(TIK3PllCtrlState *s, void (*fn)(void *),
                              void *opaque);
void ti_k3_pllctrl_set_lock_source(TIK3PllCtrlState *s,
                                   bool (*fn)(void *), void *opaque);

#endif
