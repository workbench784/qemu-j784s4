/*
 * TI J784S4: where the system memory's aliases put regions outside it
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Shared by the out-of-scope alarm and the MMIO capture, whose memory
 * access hooks get the region that answered and the address in its root
 * (include/hw/arm/ti-j784s4-alias-map.h). The table is walked once from
 * the system memory; a lookup is a scan of its few entries (the C71SS
 * DRUs' two windows each, the RAM regions the machine maps by alias).
 */

#include "qemu/osdep.h"
#include "hw/arm/ti-j784s4-alias-map.h"
#include "system/address-spaces.h"

bool ti_j784s4_in_system_memory(const MemoryRegion *mr)
{
    while (mr->container) {
        mr = mr->container;
    }
    return mr == get_system_memory();
}

/*
 * From @mr, whose window [@off, @off + @len) is at @start in the system
 * memory; @outside once an alias has led out of the system memory's tree.
 */
static void alias_walk(GArray *a, TIJ784S4AliasFilter want, void *opaque,
                       MemoryRegion *mr, hwaddr off, uint64_t len,
                       hwaddr start, bool outside)
{
    MemoryRegion *sub;

    if (!len || (want && !want(opaque, start, len))) {
        return;
    }
    if (mr->alias) {
        if (!ti_j784s4_in_system_memory(mr->alias)) {
            alias_walk(a, want, opaque, mr->alias, off + mr->alias_offset,
                       len, start, true);
        }
        return;
    }
    QTAILQ_FOREACH(sub, &mr->subregions, subregions_link) {
        uint64_t size = memory_region_size(sub);
        hwaddr lo, hi;

        if (!size || sub->addr > off + (len - 1) ||
            sub->addr + (size - 1) < off) {
            continue;
        }
        lo = MAX(off, sub->addr);
        hi = MIN(off + (len - 1), sub->addr + (size - 1));
        alias_walk(a, want, opaque, sub, lo - sub->addr, hi - lo + 1,
                   start + (lo - off), outside);
    }
    if (outside && mr->terminates) {
        TIJ784S4AliasMap e = { mr, off, len, start };

        g_array_append_val(a, e);
    }
}

void ti_j784s4_alias_table_build(TIJ784S4AliasTable *t,
                                 TIJ784S4AliasFilter want, void *opaque)
{
    GArray *a = g_array_new(false, false, sizeof(TIJ784S4AliasMap));

    alias_walk(a, want, opaque, get_system_memory(), 0, UINT64_MAX, 0,
               false);
    t->n = a->len;
    t->map = (TIJ784S4AliasMap *)g_array_free(a, false);
}

bool ti_j784s4_alias_table_find(const TIJ784S4AliasTable *t,
                                const MemoryRegion *mr, hwaddr addr,
                                hwaddr *abs)
{
    for (size_t i = 0; i < t->n; i++) {
        const TIJ784S4AliasMap *e = &t->map[i];

        if (e->mr == mr && addr >= e->off && addr - e->off < e->len) {
            *abs = e->start + (addr - e->off);
            return true;
        }
    }
    return false;
}
