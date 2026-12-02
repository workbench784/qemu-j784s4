/*
 * TI J784S4: the main NAVSS's ALIAS64K windows of the UDMAP, the ring
 * accelerator and the PSI-L configuration proxy; windows that forward by
 * address (the secure proxy's ALIAS64K and VIRT_ALIAS views,
 * ti_j784s4_navss_fwd(), at the end of this file)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TRM SPRUJ52E memory map (03-2-memory-maps.md l.1311, 1336, 1352, 1353,
 * 1362, 1363) and register workbook J784S4_Registers_Public_20250808
 * sheets 195, 201, 209 (rows NAVSS_*_ALIAS64K_*, the same registers and
 * resets as the UDMASS rows): each ALIAS64K window is 16 times its base
 * window, NAVSS0_ALIAS64K_UDMAP0_CFG_RCHANRT 0x4A40000000 8 MB against
 * NAVSS0_UDMASS_UDMAP0_CFG_RCHANRT 0x34000000 512 KB, and so on. The
 * model's reading: the 4 KB page of channel, ring or monitor n of the base
 * window appears at 64 KB * n in the alias window, so that a hypervisor
 * can hand single channels or rings to a guest by 64 KB page (TI's
 * INTA64K windows the same way, hw/intc/ti-k3-inta.c ti_k3_inta_64k()).
 * The registers are the device's own: an access through the alias is
 * dispatched to the base region at page * 4 KB + offset, with the
 * caller's attributes. The rest of each 64 KB page has no register: it
 * reads 0 and ignores writes, logged as a guest error.
 *
 * HW-VERIFY(dma): in the ALIAS64K windows of the main UDMAP RT, ring accelerator RT/FIFOs/monitors and PSILCFG, the 4 KB page n of the base window is at 64 KB * n and the other 60 KB of each 64 KB page read 0; TI: the memory map gives only the windows (16x the base size) and the workbook only the offsets of page 0 ("+ formula"); check: in U-Boot md.l 0x35001000 1 and md.l 0x4A50010000 1 (tchan 1 RT CTL, same value), mw.l 0x4A50010000 0x20000000 then md.l 0x35001000 1 (PAUSE seen; restore 0), md.l 0x4A50011000 1 (expected 0)
 *
 * HW-VERIFY(dma): the PSILCFG proxy's 8 KB ALIAS64K window (0x4A1F780000) holds its 512 B of registers at offset 0 and nothing else; TI: memory map l.1311 gives 8 KB for a 512 B base (16x, as the other windows), the workbook gives the offsets 0h-140h; check: md.l 0x4A1F780000 1 (REVISION 66C00100h expected) and md.l 0x4A1F780200 1, 0x4A1F781000 1 (0 expected; a copy of REVISION would mean a 512 B stride)
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "exec/memop.h"
#include "qemu/bswap.h"
#include "system/memory.h"
#include "system/address-spaces.h"
#include "hw/arm/ti-j784s4-navss-alias.h"

#define ALIAS64K_PAGE   0x10000
#define BASE_PAGE       0x1000

typedef struct TIJ784S4Alias64K {
    MemoryRegion mr;
    MemoryRegion *target;
    char *name;
} TIJ784S4Alias64K;

/* The base region's offset for an alias offset, or -1 where no register */
static int64_t alias64k_off(TIJ784S4Alias64K *a, hwaddr addr, unsigned size)
{
    uint64_t tsize = memory_region_size(a->target);
    hwaddr in = addr & (ALIAS64K_PAGE - 1);
    hwaddr off = (addr / ALIAS64K_PAGE) * BASE_PAGE + in;

    if (in + size > MIN(BASE_PAGE, tsize) || off + size > tsize) {
        return -1;
    }
    return off;
}

static MemTxResult alias64k_read(void *opaque, hwaddr addr, uint64_t *data,
                                 unsigned size, MemTxAttrs attrs)
{
    TIJ784S4Alias64K *a = opaque;
    int64_t off = alias64k_off(a, addr, size);

    *data = 0;
    if (off < 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: read of 0x%" HWADDR_PRIx
                      " (size %u), no register\n", a->name, addr, size);
        return MEMTX_OK;
    }
    return memory_region_dispatch_read(a->target, off, data,
                                       size_memop(size) | MO_LE, attrs);
}

static MemTxResult alias64k_write(void *opaque, hwaddr addr, uint64_t data,
                                  unsigned size, MemTxAttrs attrs)
{
    TIJ784S4Alias64K *a = opaque;
    int64_t off = alias64k_off(a, addr, size);

    if (off < 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write of 0x%" HWADDR_PRIx
                      " (size %u) = 0x%" PRIx64 ", no register\n", a->name,
                      addr, size, data);
        return MEMTX_OK;
    }
    return memory_region_dispatch_write(a->target, off, data,
                                        size_memop(size) | MO_LE, attrs);
}

/*
 * Sizes 1 to 8 pass through as they come: the base region's own ops
 * decide what is valid (a refused size comes back as its MemTxResult).
 */
static const MemoryRegionOps alias64k_ops = {
    .read_with_attrs = alias64k_read,
    .write_with_attrs = alias64k_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8 },
    .impl = { .min_access_size = 1, .max_access_size = 8 },
};

void ti_j784s4_navss_alias64k(Object *owner, MemoryRegion *sysmem,
                              MemoryRegion *target, hwaddr addr,
                              uint64_t size, const char *name)
{
    TIJ784S4Alias64K *a = g_new0(TIJ784S4Alias64K, 1);

    a->target = target;
    a->name = g_strdup_printf("ti-j784s4 %s-alias64k", name);
    memory_region_init_io(&a->mr, owner, &alias64k_ops, a, a->name, size);
    memory_region_add_subregion_overlap(sysmem, addr, &a->mr, 1);
}

/*
 * Windows that forward by address (ti_j784s4_navss_fwd()): an access goes
 * to the system address space at the base window's address, so the
 * firewall overlays over the base (hw/arm/ti-j784s4-fwl.c) check it as
 * they check an access there. Used for the secure proxy, whose RT and
 * SCFG only TIFS may write.
 */
typedef struct TIJ784S4NavssFwd {
    MemoryRegion mr;
    hwaddr base;
    uint64_t base_size;
    TIJ784S4NavssFwdLayout layout;
    char *name;
} TIJ784S4NavssFwd;

/* The base window's offset for a window offset, or -1 where no register */
static int64_t navss_fwd_off(TIJ784S4NavssFwd *f, hwaddr addr, unsigned size)
{
    hwaddr page = addr / ALIAS64K_PAGE;
    hwaddr in = addr & (ALIAS64K_PAGE - 1);
    hwaddr off;

    switch (f->layout) {
    case TI_J784S4_NAVSS_FWD_64K:
        if (in + size > BASE_PAGE) {
            return -1;
        }
        off = page * BASE_PAGE + in;
        break;
    case TI_J784S4_NAVSS_FWD_64K_SCFG:
        if (page == 0 && in + size <= BASE_PAGE) {
            off = in;
        } else if (in >= BASE_PAGE && in + size <= 2 * BASE_PAGE) {
            off = (page + 1) * BASE_PAGE + (in - BASE_PAGE);
        } else {
            return -1;
        }
        break;
    default:
        off = addr;
        break;
    }
    if (off + size > f->base_size) {
        return -1;
    }
    return off;
}

static MemTxResult navss_fwd_read(void *opaque, hwaddr addr, uint64_t *data,
                                  unsigned size, MemTxAttrs attrs)
{
    TIJ784S4NavssFwd *f = opaque;
    int64_t off = navss_fwd_off(f, addr, size);
    uint8_t buf[8] = { 0 };
    MemTxResult r;

    *data = 0;
    if (off < 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: read of 0x%" HWADDR_PRIx
                      " (size %u), no register\n", f->name, addr, size);
        return MEMTX_OK;
    }
    r = address_space_read(&address_space_memory, f->base + off, attrs, buf,
                           size);
    *data = ldn_le_p(buf, size);
    return r;
}

static MemTxResult navss_fwd_write(void *opaque, hwaddr addr, uint64_t data,
                                   unsigned size, MemTxAttrs attrs)
{
    TIJ784S4NavssFwd *f = opaque;
    int64_t off = navss_fwd_off(f, addr, size);
    uint8_t buf[8];

    if (off < 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write of 0x%" HWADDR_PRIx
                      " (size %u) = 0x%" PRIx64 ", no register\n", f->name,
                      addr, size, data);
        return MEMTX_OK;
    }
    stn_le_p(buf, size, data);
    return address_space_write(&address_space_memory, f->base + off, attrs,
                               buf, size);
}

static const MemoryRegionOps navss_fwd_ops = {
    .read_with_attrs = navss_fwd_read,
    .write_with_attrs = navss_fwd_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8 },
    .impl = { .min_access_size = 1, .max_access_size = 8 },
};

void ti_j784s4_navss_fwd(Object *owner, MemoryRegion *sysmem, hwaddr addr,
                         uint64_t size, hwaddr base, uint64_t base_size,
                         TIJ784S4NavssFwdLayout layout, const char *name)
{
    TIJ784S4NavssFwd *f = g_new0(TIJ784S4NavssFwd, 1);

    f->base = base;
    f->base_size = base_size;
    f->layout = layout;
    f->name = g_strdup_printf("ti-j784s4 %s", name);
    memory_region_init_io(&f->mr, owner, &navss_fwd_ops, f, f->name, size);
    /*
     * No state of its own: the access it forwards may reach a region of
     * the same owner (the SoC).
     */
    f->mr.disable_reentrancy_guard = true;
    memory_region_add_subregion_overlap(sysmem, addr, &f->mr, 1);
}
