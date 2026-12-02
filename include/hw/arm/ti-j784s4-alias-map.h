/*
 * TI J784S4: where the system memory's aliases put regions outside it
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_ARM_TI_J784S4_ALIAS_MAP_H
#define HW_ARM_TI_J784S4_ALIAS_MAP_H

#include "system/memory.h"

/*
 * A memory access hook (MemoryAccessHook, include/system/memory.h) gets
 * the region that answered, never the alias, and the address in its root.
 * For a region that no container of the system memory holds and that an
 * alias in it maps (the C71SS DRU4-7: the ti-k3-dru child's region, mapped
 * into the C71SS window by two aliases, hw/misc/ti-j784s4-c7x.c
 * ti_c7x_dru_realize), that is an offset in the region, no address of the
 * system memory. The users: the out-of-scope alarm (ti-j784s4-offscope.c)
 * and the MMIO capture (ti-j784s4-capture.c).
 */

/* The window [@off, @off + @len) of @mr is at @start in the system memory. */
typedef struct TIJ784S4AliasMap {
    const MemoryRegion *mr;
    hwaddr off;
    uint64_t len;
    hwaddr start;
} TIJ784S4AliasMap;

typedef struct TIJ784S4AliasTable {
    TIJ784S4AliasMap *map;
    size_t n;
} TIJ784S4AliasTable;

/* Whether the walk goes into [@start, @start + @len) of the system memory. */
typedef bool (*TIJ784S4AliasFilter)(void *opaque, hwaddr start,
                                    uint64_t len);

/* Whether @mr is in the system memory's tree (the A72s' view). */
bool ti_j784s4_in_system_memory(const MemoryRegion *mr);

/*
 * Into @t: the regions outside the system memory that its aliases map,
 * walked from the system memory down through containers and aliases over
 * the parts @want takes (NULL: all of it). A region that answers
 * (terminates) once an alias has led out of the system memory's tree is
 * recorded with its window, in walk order. An alias whose target is in
 * the system memory is not followed: the hook sees that target's own
 * address (as for the NAVSS VIRT_ALIAS copies). Disabled subregions are
 * walked too (one may be enabled later); a region two windows map is
 * found at the first. From the main thread, once the machine is built.
 */
void ti_j784s4_alias_table_build(TIJ784S4AliasTable *t,
                                 TIJ784S4AliasFilter want, void *opaque);

/*
 * The address in the system memory of the access at @addr of @mr, a
 * region outside it that an alias maps, in *@abs; false if @t has none.
 */
bool ti_j784s4_alias_table_find(const TIJ784S4AliasTable *t,
                                const MemoryRegion *mr, hwaddr addr,
                                hwaddr *abs);

#endif
