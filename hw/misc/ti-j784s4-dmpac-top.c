/*
 * TI J784S4 DMPAC0 top registers (DMPAC_REGS_CFG_IP_MMRS at 0x0F400000)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Sources: TI's register workbook J784S4_Registers_Public_20250808, sheet
 * 84_DMPAC0, region DMPAC_DMPAC_REGS_DMPAC_REGS_CFG_IP_MMRS (PID 0x0,
 * ENABLE 0x18, CG_ENABLE_OVERRIDE 0x1C; every field reset by
 * mod_g_rst_n); TRM SPRUJ52E 2.1 (DMPAC0 at 0x0F400000), 6.8 (DMPAC);
 * the firewall table: firewall 5985 guards 0x0F400000-0x0F4003FF. Only
 * facts are taken: offsets, resets, field bit ranges and access.
 *
 * Modelled:
 * - PID reads 64801100h (FUNC 480h), read-only.
 * - ENABLE: SDE_EN (2), DOF_EN (1), DMPAC_EN (0) R/W, reset 0; the other
 *   bits read 0. CG_ENABLE_OVERRIDE: CG_OVERRIDE (0) R/W, reset 0, stored
 *   (the model has no clock gating to override).
 * - Other words of the 1 KB block read 0 and ignore writes (guest error).
 * - The engine enables: the HTS lines of the two engines go through this
 *   block ("hts" inputs, "engine" outputs, in the order of the enum in the
 *   header: DOF start and task start, SDE init and task start). A rising
 *   level reaches the DOF only while DMPAC_EN and DOF_EN are 1 and the SDE
 *   only while DMPAC_EN and SDE_EN are 1; otherwise it is dropped (the
 *   engine is gated). A falling level always passes.
 *   HW-VERIFY(dmpac): an HTS start, init or task start of the DOF (SDE) is lost while ENABLE.DMPAC_EN or ENABLE.DOF_EN (SDE_EN) is 0, as for a clock-gated engine; a frame already running is left as it is when an enable is cleared; TI: sheet 84 ENABLE names DMPAC_EN "DMPAC Enable", DOF_EN "Optical Flow Enable", SDE_EN "Stereo Enable", silent on what a disabled engine does with the HTS's starts and on clearing an enable mid-frame; check: on an EVM run TI's PDK vhwa DOF test once, then write 0x0F400018 = 0x5 (DOF_EN 0), submit one more frame and read 0x0F480008 (DOFCORE STAT) after 1 ms: DOFACT_STS 0 with no DOF_FRAME_DONE in DMPAC0_INTD_0 means the model is right
 *   In the SoC the HTS model drives the "hts" inputs (its "engine"
 *   outputs: DOF start, SDE init and task starts); the engines' own inputs
 *   stay reachable (their own qtests use them, ungated).
 * Reset: the system reset and DMPAC0's LPSC module reset (LPSC 103, with
 * the rest of DMPAC0 in ti-j784s4.c) bring the resets back.
 * Accesses are 32 bits wide.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/core/sysbus.h"
#include "hw/core/irq.h"
#include "hw/misc/ti-j784s4-dmpac-top.h"
#include "migration/vmstate.h"

#define TOP_PID             0x00
#define TOP_ENABLE          0x18
#define TOP_CG_OVERRIDE     0x1c

#define PID_RESET           0x64801100u
#define ENABLE_DMPAC_EN     (1u << 0)
#define ENABLE_DOF_EN       (1u << 1)
#define ENABLE_SDE_EN       (1u << 2)
#define ENABLE_MASK         0x7u
#define CG_OVERRIDE_MASK    0x1u

static bool top_line_enabled(TIJ784S4DmpacTop *s, int n)
{
    uint32_t need = ENABLE_DMPAC_EN;

    switch (n) {
    case TI_J784S4_DMPAC_TOP_DOF_START:
    case TI_J784S4_DMPAC_TOP_DOF_TSTART:
        need |= ENABLE_DOF_EN;
        break;
    default:
        need |= ENABLE_SDE_EN;
        break;
    }
    return (s->enable & need) == need;
}

static void top_hts_in(void *opaque, int n, int level)
{
    TIJ784S4DmpacTop *s = opaque;

    if (level && !top_line_enabled(s, n)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-dmpac-top: HTS line %d "
                      "dropped: ENABLE 0x%x gates its engine\n", n,
                      s->enable);
        return;
    }
    qemu_set_irq(s->engine[n], level);
}

static uint64_t top_read(void *opaque, hwaddr off, unsigned size)
{
    TIJ784S4DmpacTop *s = opaque;

    switch (off) {
    case TOP_PID:
        return PID_RESET;
    case TOP_ENABLE:
        return s->enable;
    case TOP_CG_OVERRIDE:
        return s->cg_override;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-dmpac-top: read of "
                      "reserved offset 0x%03" HWADDR_PRIx "\n", off);
        return 0;
    }
}

static void top_write(void *opaque, hwaddr off, uint64_t val, unsigned size)
{
    TIJ784S4DmpacTop *s = opaque;

    switch (off) {
    case TOP_PID:
        break;                              /* read-only */
    case TOP_ENABLE:
        s->enable = val & ENABLE_MASK;
        break;
    case TOP_CG_OVERRIDE:
        s->cg_override = val & CG_OVERRIDE_MASK;
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-dmpac-top: write of "
                      "0x%" PRIx64 " to reserved offset 0x%03" HWADDR_PRIx
                      ", ignored\n", val, off);
        break;
    }
}

static const MemoryRegionOps top_ops = {
    .read = top_read,
    .write = top_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void top_reset(DeviceState *dev)
{
    TIJ784S4DmpacTop *s = TI_J784S4_DMPAC_TOP(dev);

    s->enable = 0;
    s->cg_override = 0;
}

static void top_init(Object *obj)
{
    TIJ784S4DmpacTop *s = TI_J784S4_DMPAC_TOP(obj);

    memory_region_init_io(&s->iomem, obj, &top_ops, s,
                          "ti-j784s4-dmpac-top", TI_J784S4_DMPAC_TOP_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    qdev_init_gpio_in_named(DEVICE(obj), top_hts_in, "hts",
                            TI_J784S4_DMPAC_TOP_NLINES);
    qdev_init_gpio_out_named(DEVICE(obj), s->engine, "engine",
                             TI_J784S4_DMPAC_TOP_NLINES);
}

static const VMStateDescription vmstate_top = {
    .name = TYPE_TI_J784S4_DMPAC_TOP,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(enable, TIJ784S4DmpacTop),
        VMSTATE_UINT32(cg_override, TIJ784S4DmpacTop),
        VMSTATE_END_OF_LIST()
    },
};

static void top_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->vmsd = &vmstate_top;
    dc->desc = "TI J784S4 DMPAC0 top registers and engine enables";
    device_class_set_legacy_reset(dc, top_reset);
}

static const TypeInfo top_info = {
    .name = TYPE_TI_J784S4_DMPAC_TOP,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIJ784S4DmpacTop),
    .instance_init = top_init,
    .class_init = top_class_init,
};

static void top_register_types(void)
{
    type_register_static(&top_info);
}

type_init(top_register_types)
