/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * TI J784S4 NAVSS0 DMA VirtID blocks: NAVSS0_NAV_DDR0_VIRTID_CFG_MMRS
 * (0x30A02000) and NAV_DDR1 (0x30A03000), 256 bytes each, and their
 * NAVSS0_VIRT_ALIAS_0-15 copies at 0x4B00000000 + 0x10000000 n + (base -
 * 0x30000000) (TRM SPRUJ52E Table 2-1).
 *
 * Provenance: TI's register workbook J784S4_Registers_Public_20250808,
 * sheets 166 (166_NAVSS0_DMA_VIRTID_0) and 167 (167_NAVSS0_DMA_VIRTID_1):
 *   PID     0x00  66382100h, read-only (SCHEME 31:30 1h, BU 29:28 2h,
 *                 FUNC 27:16 638h, RTL 15:11 4h, MAJOR 10:8 1h,
 *                 CUSTOM 7:6 0h, MINOR 5:0 0h);
 *   WINDOW_j 0x10 + 4j, j 0-15: VIRTID 11:0 R/W, reset 0 (mod_g_rst_n);
 *                 31:12 reserved.
 * Each VIRT_ALIAS_n region of the workbook has the same registers and
 * resets; the SoC maps the aliases onto this device's one register file.
 *
 * What the model does: the registers as TI gives them (PID read-only,
 * VIRTID 12 bits, reserved bits read 0, reset 0), the alias windows as
 * views of the same registers, and the VirtID per window for a consumer
 * (ti_j784s4_navss_virtid_window()). What it does not: tag the NAVSS's
 * DDR-side transactions with the VirtID (QEMU's MemTxAttrs carry none;
 * the PVU is the consumer that would use it).
 *
 * Sub-word access: an 8- or 16-bit access is served from the 32-bit
 * register that holds the bytes (little-endian byte lanes): a read returns
 * those bytes; a write changes only the bytes written and leaves the
 * register's other bytes as they were (the write function merges, so a
 * byte write cannot clear VIRTID's other bits); PID stays read-only and
 * the reserved bits read 0 at every width.
 *
 * HW-VERIFY(bus): an 8- or 16-bit access to a VIRTID register (PID, WINDOW_j) completes and acts on the addressed bytes of the 32-bit register only, a sub-word write leaving the other bytes unchanged (byte enables); TI: silent on sub-word access to this block; check: on the EVM write 0x123 to 0x30A02010 with a 32-bit store, then LDRB of 0x30A02010 and 0x30A02011 (0x23, 0x01) and LDRH of 0x30A02000 and 0x30A02002 (0x2100, 0x6638); STRB 0x45 to 0x30A02010 and read 0x145 with a 32-bit load
 *
 * HW-VERIFY(navss): a "window" of these blocks is one of the 16 VIRT_ALIAS windows (WINDOW_j the VirtID of accesses made for VIRT_ALIAS_j), and the VIRT_ALIAS copies of the two blocks are the same registers, not 16 separate copies; TI: the workbook's field text "VirtID for window a" only, TRM chapter 10 silent on these blocks; check: on the EVM write 0x123 at 0x30A02010 and read 0x4B00A02010 and 0x4BF0A02010 (same value: aliases)
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/bitops.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"
#include "hw/misc/ti-j784s4-navss-virtid.h"

#define VIRTID_PID          0x66382100
#define VIRTID_WINDOW0      0x10
#define VIRTID_MASK         0xfff

uint16_t ti_j784s4_navss_virtid_window(TIJ784S4NavssVirtidState *s,
                                       unsigned j)
{
    return j < TI_J784S4_NAVSS_VIRTID_WINDOWS ? s->window[j] : 0;
}

static bool virtid_window_of(hwaddr off, unsigned *j)
{
    if (off >= VIRTID_WINDOW0 &&
        off < VIRTID_WINDOW0 + 4 * TI_J784S4_NAVSS_VIRTID_WINDOWS) {
        *j = (off - VIRTID_WINDOW0) / 4;
        return true;
    }
    return false;
}

static uint64_t virtid_read(void *opaque, hwaddr off, unsigned size)
{
    TIJ784S4NavssVirtidState *s = opaque;
    unsigned shift = (off & 3) * 8;
    unsigned j;

    /* 8/16-bit: the addressed bytes of the 32-bit register */
    if (off < 4) {
        return extract32(VIRTID_PID, shift, size * 8);
    }
    if (virtid_window_of(off, &j)) {
        return extract32(s->window[j], shift, size * 8);
    }
    qemu_log_mask(LOG_GUEST_ERROR, "%s: read of reserved offset 0x%"
                  HWADDR_PRIx "\n", object_get_canonical_path_component(
                      OBJECT(s)), off);
    return 0;
}

static void virtid_write(void *opaque, hwaddr off, uint64_t val,
                         unsigned size)
{
    TIJ784S4NavssVirtidState *s = opaque;
    unsigned j;

    if (!virtid_window_of(off, &j)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write of 0x%" PRIx64 " to %s "
                      "offset 0x%" HWADDR_PRIx ", ignored\n",
                      object_get_canonical_path_component(OBJECT(s)), val,
                      off < 4 ? "read-only PID" : "reserved", off);
        return;
    }
    /* 8/16-bit: only the written bytes change (byte enables) */
    s->window[j] = deposit32(s->window[j], (off & 3) * 8, size * 8, val) &
                   VIRTID_MASK;
    if (!s->warned && s->window[j]) {
        s->warned = true;
        qemu_log_mask(LOG_UNIMP, "%s: VIRTID set; NAVSS DDR transactions "
                      "are not tagged with it\n",
                      object_get_canonical_path_component(OBJECT(s)));
    }
}

static const MemoryRegionOps virtid_ops = {
    .read = virtid_read,
    .write = virtid_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    /*
     * 8/16/32-bit, aligned. impl 1, not 4: with impl 4 the memory core
     * hands a sub-word write on as a 32-bit write of the zero-extended
     * value (the register's other bytes would be cleared) and a sub-word
     * access at byte 1-3 of a register with that unaligned offset.
     */
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

static void virtid_reset(DeviceState *dev)
{
    TIJ784S4NavssVirtidState *s = TI_J784S4_NAVSS_VIRTID(dev);

    memset(s->window, 0, sizeof(s->window));
}

static void virtid_init(Object *obj)
{
    TIJ784S4NavssVirtidState *s = TI_J784S4_NAVSS_VIRTID(obj);

    memory_region_init_io(&s->iomem, obj, &virtid_ops, s,
                          TYPE_TI_J784S4_NAVSS_VIRTID,
                          TI_J784S4_NAVSS_VIRTID_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
}

static const VMStateDescription vmstate_virtid = {
    .name = TYPE_TI_J784S4_NAVSS_VIRTID,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(window, TIJ784S4NavssVirtidState,
                             TI_J784S4_NAVSS_VIRTID_WINDOWS),
        VMSTATE_END_OF_LIST()
    },
};

static void virtid_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->vmsd = &vmstate_virtid;
    device_class_set_legacy_reset(dc, virtid_reset);
}

static const TypeInfo virtid_info = {
    .name = TYPE_TI_J784S4_NAVSS_VIRTID,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIJ784S4NavssVirtidState),
    .instance_init = virtid_init,
    .class_init = virtid_class_init,
};

static void virtid_register_types(void)
{
    type_register_static(&virtid_info);
}

type_init(virtid_register_types)
