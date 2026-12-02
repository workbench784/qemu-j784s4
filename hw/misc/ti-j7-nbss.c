/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * TI J7 NAVSS North Bridge (NBSS) configuration registers: a stub.
 *
 * TI's register workbook 20250808 sheets 189-191 (190-189-navss0-nbss-0,
 * 191-190-navss0-north-0, 192-191-navss0-north-1); TRM SPRUJ52E 10.2.10
 * and Table 2-1. Four 256-byte frames, mmio 0-3:
 *   0 NBSS_CFG_REGS0_MMRS (0x03700000): PID 66436200h;
 *   1 NBSS_NB0_CFG_MMRS (0x03702000): PID 66100101h, THREADMAP (0x10);
 *   2 NBSS_NB1_CFG_MMRS (0x03703000): the same, THREADMAP 2:0;
 *   3 NBSS_CFG_MSMC0_SLV_VIRTID_CFG_MMRS (0x03710000): PID 66382100h,
 *     WINDOW_0-15 (0x10 + 4j), VIRTID 11:0.
 * THREADMAP (NB0 1:0, NB1 2:0 R/W, reset 0: sheet 190 l.26, sheet 191 l.26,
 * "Bit[2] orderid 10-15"; TI's U-Boot R5 SPL writes BIT(1) to NB0 and
 * BIT(2) to NB1, j784s4_init.c setup_navss_nb()) picks the VBUSM.C thread (real-time or not) per
 * order-ID group: stored, it only orders traffic. VIRTID (R/W, reset 0)
 * tags the MSMC slave windows' accesses with a virtual ID for the
 * firewalls: stored, not modelled (LOG_UNIMP once). PIDs read-only.
 * NBSS_CFG_ECCAGGR0 (0x03701000) is an ECC aggregator, not here.
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"
#include "hw/misc/ti-j7-nbss.h"

static const uint32_t ti_j7_nbss_pid[4] = {
    0x66436200, 0x66100101, 0x66100101, 0x66382100,
};
static const char *const ti_j7_nbss_frame[4] = {
    "NBSS_CFG_REGS0", "NBSS_NB0_CFG", "NBSS_NB1_CFG", "MSMC0_SLV_VIRTID_CFG",
};

static uint32_t *ti_j7_nbss_reg(TIJ7NbssState *s, int f, hwaddr off,
                                uint32_t *mask)
{
    if ((f == 1 || f == 2) && off == 0x10) {
        *mask = f == 1 ? 0x3 : 0x7;
        return &s->threadmap[f - 1];
    }
    if (f == 3 && off >= 0x10 && off < 0x50) {
        *mask = 0xfff;
        return &s->virtid[(off - 0x10) / 4];
    }
    return NULL;
}

static uint64_t ti_j7_nbss_read(TIJ7NbssState *s, int f, hwaddr off)
{
    uint32_t mask, *r;

    if (off == 0) {
        return ti_j7_nbss_pid[f];
    }
    r = ti_j7_nbss_reg(s, f, off, &mask);
    if (!r) {
        qemu_log_mask(LOG_UNIMP, "ti-j7-nbss: %s: read of 0x%" HWADDR_PRIx
                      ", not in TI's sheet\n", ti_j7_nbss_frame[f], off);
        return 0;
    }
    return *r;
}

static void ti_j7_nbss_write(TIJ7NbssState *s, int f, hwaddr off,
                             uint64_t val)
{
    uint32_t mask, *r;

    if (off == 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-nbss: %s: PID is read-only\n",
                      ti_j7_nbss_frame[f]);
        return;
    }
    r = ti_j7_nbss_reg(s, f, off, &mask);
    if (!r) {
        qemu_log_mask(LOG_UNIMP, "ti-j7-nbss: %s: write of 0x%" HWADDR_PRIx
                      ", not in TI's sheet\n", ti_j7_nbss_frame[f], off);
        return;
    }
    if (val & ~mask) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-nbss: %s 0x%" HWADDR_PRIx
                      ": reserved bits ignored\n", ti_j7_nbss_frame[f], off);
    }
    *r = val & mask;
    if (f == 3 && !s->warned_virtid) {
        s->warned_virtid = true;
        qemu_log_mask(LOG_UNIMP, "ti-j7-nbss: MSMC0 slave VIRTID written: "
                      "stored, accesses are not tagged\n");
    }
}

#define TI_J7_NBSS_OPS(n)                                                   \
static uint64_t ti_j7_nbss_read_##n(void *opaque, hwaddr off, unsigned sz) \
{                                                                           \
    return ti_j7_nbss_read(opaque, n, off);                                 \
}                                                                           \
static void ti_j7_nbss_write_##n(void *opaque, hwaddr off, uint64_t val,  \
                                 unsigned sz)                              \
{                                                                           \
    ti_j7_nbss_write(opaque, n, off, val);                                  \
}
TI_J7_NBSS_OPS(0)
TI_J7_NBSS_OPS(1)
TI_J7_NBSS_OPS(2)
TI_J7_NBSS_OPS(3)

#define TI_J7_NBSS_MROPS(n) {                                               \
    .read = ti_j7_nbss_read_##n, .write = ti_j7_nbss_write_##n,             \
    .endianness = DEVICE_LITTLE_ENDIAN,                                     \
    .valid.min_access_size = 4, .valid.max_access_size = 4,                 \
    .impl.min_access_size = 4, .impl.max_access_size = 4, }
static const MemoryRegionOps ti_j7_nbss_ops[4] = {
    TI_J7_NBSS_MROPS(0), TI_J7_NBSS_MROPS(1),
    TI_J7_NBSS_MROPS(2), TI_J7_NBSS_MROPS(3),
};

static void ti_j7_nbss_reset(DeviceState *dev)
{
    TIJ7NbssState *s = TI_J7_NBSS(dev);

    memset(s->threadmap, 0, sizeof(s->threadmap));
    memset(s->virtid, 0, sizeof(s->virtid));
}

static void ti_j7_nbss_init(Object *obj)
{
    TIJ7NbssState *s = TI_J7_NBSS(obj);

    for (int i = 0; i < 4; i++) {
        memory_region_init_io(&s->iomem[i], obj, &ti_j7_nbss_ops[i], s,
                              ti_j7_nbss_frame[i], TI_J7_NBSS_FRAME_SIZE);
        sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem[i]);
    }
}

static const VMStateDescription vmstate_ti_j7_nbss = {
    .name = TYPE_TI_J7_NBSS,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(threadmap, TIJ7NbssState, 2),
        VMSTATE_UINT32_ARRAY(virtid, TIJ7NbssState, 16),
        VMSTATE_END_OF_LIST()
    },
};

static void ti_j7_nbss_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->vmsd = &vmstate_ti_j7_nbss;
    device_class_set_legacy_reset(dc, ti_j7_nbss_reset);
}

static const TypeInfo ti_j7_nbss_info = {
    .name = TYPE_TI_J7_NBSS,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIJ7NbssState),
    .instance_init = ti_j7_nbss_init,
    .class_init = ti_j7_nbss_class_init,
};

static void ti_j7_nbss_register_types(void)
{
    type_register_static(&ti_j7_nbss_info);
}

type_init(ti_j7_nbss_register_types)
