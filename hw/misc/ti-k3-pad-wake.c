/*
 * TI K3 pad configuration register with its wake-up latch (one pad)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * TI register workbook J784S4_Registers_Public_20250808.xlsx, sheet 77,
 * CTRL_MMR_CFG0_PADCONFIG62 @0x0011C0F8, reset 0x08214007: bit 31 LOCK,
 * 30 WKUP_EVT (R, "Wake event occurred on pin"), 29 WKUP_EN, 8 WK_LVL_POL,
 * 7 WK_LVL_EN (0 = wake on any change of the input, 1 = on a level), 3:0
 * MUXMODE; the other fields are stored. The WKUP PADCONFIGn have the same
 * layout.
 * New code.
 *
 * What it is
 * ----------
 * One PADCONFIG register (sysbus MMIO region 0, 4 bytes, mapped by the
 * board over the SoC's pad configuration RAM) and the pad's input level:
 * the qdev GPIO input "level" or the QOM bool "level" (qom-set drives
 * the pin from outside), passed on to the unnamed GPIO output 0 (the
 * GPIO module's in-line for the pad). WKUP_EVT is read-only and set when
 * the level changes while WKUP_EN is set (WK_LVL_EN = 0), or while the
 * level equals WK_LVL_POL with WKUP_EN set (WK_LVL_EN = 1, checked on a
 * level change and on a register write).
 *
 * Choices and limits (inferred, the workbook says no more)
 * --------------------------------------------------------
 * - WKUP_EVT is cleared by writing WKUP_EN = 0; nothing else clears it.
 * - LOCK = 1 makes the register read-only until reset.
 * - The latch is the pad's own; GPIO out "wake" follows WKUP_EVT. The
 *   board wires it to the SoC's IO chain (ti-j784s4-lpm.c), where
 *   PMCTRL_IO_0/1 GLOBAL_WUEN gates it and, in IO_ONLY_PLUS_DDR, it
 *   drives PMIC_WAKE.
 * - The level reaches the GPIO whatever MUXMODE says (as the GPIO model
 *   does for every pad); DEBOUNCE_SEL and the pulls have no effect.
 */

#include "qemu/osdep.h"
#include "qemu/module.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/resettable.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"
#include "trace.h"

#define TYPE_TI_K3_PAD_WAKE "ti-k3-pad-wake"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3PadWakeState, TI_K3_PAD_WAKE)

#define PAD_LOCK        (1u << 31)
#define PAD_WKUP_EVT    (1u << 30)
#define PAD_WKUP_EN     (1u << 29)
#define PAD_WK_LVL_POL  (1u << 8)
#define PAD_WK_LVL_EN   (1u << 7)

struct TIK3PadWakeState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    qemu_irq out;
    qemu_irq wake;      /* named "wake": WKUP_EVT, to the SoC's IO chain */
    uint32_t reg;
    bool level;
    uint32_t reset_value;
    bool retain;        /* QOM "retain-next-reset", one-shot */
};

/* HW-VERIFY(sleep): a PADCONFIG's WKUP_EVT (bit 30) latches on a pad event whenever WKUP_EN (bit 29) is set, also in active mode with the IO chain not isolated, and is cleared only by writing WKUP_EN = 0 (or by reset); writing 1 to WKUP_EVT does nothing; TI: the workbook's PADCONFIG rows give WKUP_EVT read-only (Wake event occurred on pin), WKUP_EN, WK_LVL_EN and WK_LVL_POL; when the latch is armed and what clears it are not said; check: Linux on the EVM: unlock WKUP partition 7 (devmem2 0x4301d008 w 0x68ef3490; devmem2 0x4301d00c w 0xd172bc5a); devmem2 0x4301c0bc w 0x20050180 (WKUP_PADCONFIG47, MCU_MCAN0_RX, wake on a high level: the value of TI's SDK low power page); devmem2 0x4301c0bc w reads bit 30 = 1 at once if the model is right (the pin idles high); devmem2 0x4301c0bc w 0x60050180 leaves bit 30 at 1; devmem2 0x4301c0bc w 0x00050180 clears it */
static void pad_wake_check(TIK3PadWakeState *s, bool changed)
{
    bool hit;

    if (!(s->reg & PAD_WKUP_EN) || (s->reg & PAD_WKUP_EVT)) {
        return;
    }
    if (s->reg & PAD_WK_LVL_EN) {
        hit = s->level == !!(s->reg & PAD_WK_LVL_POL);
    } else {
        hit = changed;
    }
    if (hit) {
        s->reg |= PAD_WKUP_EVT;
        trace_ti_k3_pad_wake_event(DEVICE(s)->canonical_path, s->level,
                                   s->reg);
        qemu_set_irq(s->wake, 1);
    }
}

static void pad_wake_set_level(TIK3PadWakeState *s, bool level)
{
    bool changed = level != s->level;

    s->level = level;
    qemu_set_irq(s->out, level);
    pad_wake_check(s, changed);
}

static uint64_t pad_wake_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3PadWakeState *s = opaque;

    return s->reg;
}

static void pad_wake_write(void *opaque, hwaddr addr, uint64_t val,
                           unsigned size)
{
    TIK3PadWakeState *s = opaque;

    trace_ti_k3_pad_wake_write(DEVICE(s)->canonical_path, val);
    if (s->reg & PAD_LOCK) {
        return;
    }
    s->reg = (val & ~PAD_WKUP_EVT) | (s->reg & PAD_WKUP_EVT);
    if (!(s->reg & PAD_WKUP_EN)) {
        s->reg &= ~PAD_WKUP_EVT;
        qemu_set_irq(s->wake, 0);
    }
    pad_wake_check(s, false);
}

static const MemoryRegionOps pad_wake_ops = {
    .read = pad_wake_read,
    .write = pad_wake_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void pad_wake_in(void *opaque, int n, int level)
{
    pad_wake_set_level(opaque, level);
}

static bool pad_wake_get_level(Object *obj, Error **errp)
{
    return TI_K3_PAD_WAKE(obj)->level;
}

static void pad_wake_set_level_prop(Object *obj, bool value, Error **errp)
{
    pad_wake_set_level(TI_K3_PAD_WAKE(obj), value);
}

static void pad_wake_reset_enter(Object *obj, ResetType type)
{
    TIK3PadWakeState *s = TI_K3_PAD_WAKE(obj);

    if (s->retain) {
        /*
         * The SoC's power-on out of IO_ONLY_PLUS_DDR: the isolated pad
         * keeps its configuration and its wake latch (ti-j784s4-lpm.c).
         */
        s->retain = false;
        return;
    }
    s->reg = s->reset_value & ~PAD_WKUP_EVT;    /* the level stays */
}

static void pad_wake_reset_exit(Object *obj, ResetType type)
{
    TIK3PadWakeState *s = TI_K3_PAD_WAKE(obj);

    qemu_set_irq(s->out, s->level);
    qemu_set_irq(s->wake, !!(s->reg & PAD_WKUP_EVT));
}

static bool pad_wake_get_retain(Object *obj, Error **errp)
{
    return TI_K3_PAD_WAKE(obj)->retain;
}

static void pad_wake_set_retain(Object *obj, bool value, Error **errp)
{
    TI_K3_PAD_WAKE(obj)->retain = value;
}

static void pad_wake_init(Object *obj)
{
    TIK3PadWakeState *s = TI_K3_PAD_WAKE(obj);

    memory_region_init_io(&s->iomem, obj, &pad_wake_ops, s,
                          TYPE_TI_K3_PAD_WAKE, 4);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    qdev_init_gpio_in_named(DEVICE(obj), pad_wake_in, "level", 1);
    qdev_init_gpio_out(DEVICE(obj), &s->out, 1);
    qdev_init_gpio_out_named(DEVICE(obj), &s->wake, "wake", 1);
    object_property_add_bool(obj, "level", pad_wake_get_level,
                             pad_wake_set_level_prop);
    object_property_add_bool(obj, "retain-next-reset", pad_wake_get_retain,
                             pad_wake_set_retain);
}

static const VMStateDescription vmstate_pad_wake = {
    .name = TYPE_TI_K3_PAD_WAKE,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(reg, TIK3PadWakeState),
        VMSTATE_BOOL(level, TIK3PadWakeState),
        VMSTATE_END_OF_LIST()
    },
};

static const Property pad_wake_properties[] = {
    DEFINE_PROP_UINT32("reset-value", TIK3PadWakeState, reset_value,
                       0x08214007),
};

static void pad_wake_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "TI K3 pad configuration register with wake-up latch";
    dc->vmsd = &vmstate_pad_wake;
    device_class_set_props(dc, pad_wake_properties);
    rc->phases.enter = pad_wake_reset_enter;
    rc->phases.exit = pad_wake_reset_exit;
}

static const TypeInfo pad_wake_types[] = {
    {
        .name = TYPE_TI_K3_PAD_WAKE,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3PadWakeState),
        .instance_init = pad_wake_init,
        .class_init = pad_wake_class_init,
    },
};

DEFINE_TYPES(pad_wake_types)
