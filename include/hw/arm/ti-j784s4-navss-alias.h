/*
 * TI J784S4: the main NAVSS's ALIAS64K and forwarding windows
 * (hw/arm/ti-j784s4-navss-alias.c)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_ARM_TI_J784S4_NAVSS_ALIAS_H
#define HW_ARM_TI_J784S4_NAVSS_ALIAS_H

#include "system/memory.h"

/*
 * Map at @addr of @sysmem a window of @size bytes in which the 4 KB page n
 * of @target is at 64 KB * n (the rest of each 64 KB page has no register).
 */
void ti_j784s4_navss_alias64k(Object *owner, MemoryRegion *sysmem,
                              MemoryRegion *target, hwaddr addr,
                              uint64_t size, const char *name);

/*
 * How an address-forwarding window lays out its base window:
 * FLAT: offset for offset (the VIRT_ALIAS_n views);
 * 64K: the 4 KB page n of the base at 64 KB * n;
 * 64K_SCFG: the secure proxy's SCFG, whose 4 KB page 0 holds the global
 * registers and page n + 1 thread n's: page 0 at 0, page n + 1 at
 * 64 KB * n + 4 KB, so that thread n's registers are in 64 KB page n in
 * all three of its windows.
 */
typedef enum TIJ784S4NavssFwdLayout {
    TI_J784S4_NAVSS_FWD_FLAT,
    TI_J784S4_NAVSS_FWD_64K,
    TI_J784S4_NAVSS_FWD_64K_SCFG,
} TIJ784S4NavssFwdLayout;

/*
 * Map at @addr of @sysmem a window of @size bytes whose accesses go, as
 * @layout places them, to the system address space at @base (a window of
 * @base_size bytes), with the caller's attributes: whatever answers
 * there, the SoC's firewall overlays included, answers the alias.
 */
void ti_j784s4_navss_fwd(Object *owner, MemoryRegion *sysmem, hwaddr addr,
                         uint64_t size, hwaddr base, uint64_t base_size,
                         TIJ784S4NavssFwdLayout layout, const char *name);

#endif
