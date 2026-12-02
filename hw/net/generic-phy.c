/*
 * Generic Ethernet PHYs with only IEEE 802.3 registers, as a device the
 * MAC model embeds, as it embeds a ti-dp83867
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The registers, sources and limits are in hw/net/generic-phy-core.c.
 * This file adds the QOM type, its properties (variant, phy-id, pma-id,
 * pcs-id, an-id, speed, half-duplex, master), reset and migration.
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/core/qdev-properties.h"
#include "hw/net/generic-phy.h"
#include "migration/vmstate.h"
#include "hw/core/irq.h"

static void generic_phy_update_irq(GenericPhyState *s)
{
    /* HW-VERIFY(board): the modelled PHYs' interrupt output is active high (high while an unmasked event is pending) and their reset input is active low, holding the PHY off MDIO while low; TI: not a TI part; the real pins' polarity and the GPIO numbers a board config wires them to are chosen, the data sheets are NDA-only; check: on a TDA4VP88 board: scope each PHY's INT pin while unplugging its link, and compare the schematic's GPIO nets and pull-ups with the board's config */
    qemu_set_irq(s->irq, generic_phy_core_irq(&s->r));
}

uint16_t generic_phy_read(GenericPhyState *s, unsigned reg)
{
    uint16_t v = generic_phy_core_read(&s->r, reg);

    generic_phy_update_irq(s);      /* INSR reads clear */
    return v;
}

void generic_phy_write(GenericPhyState *s, unsigned reg, uint16_t val)
{
    generic_phy_core_write(&s->r, reg, val);
    generic_phy_update_irq(s);
}

void generic_phy_reset(GenericPhyState *s)
{
    generic_phy_core_reset(&s->r);
    generic_phy_update_irq(s);
}

void generic_phy_set_link(GenericPhyState *s, bool up)
{
    generic_phy_core_set_link(&s->r, up);
    generic_phy_update_irq(s);
}

bool generic_phy_link_is_up(GenericPhyState *s)
{
    return generic_phy_core_link_is_up(&s->r);
}

uint16_t generic_phy_c45_read(GenericPhyState *s, unsigned devad,
                              unsigned reg)
{
    uint16_t v = generic_phy_core_c45_read(&s->r, devad, reg);

    generic_phy_update_irq(s);
    return v;
}

void generic_phy_c45_write(GenericPhyState *s, unsigned devad, unsigned reg,
                           uint16_t val)
{
    generic_phy_core_c45_write(&s->r, devad, reg, val);
    generic_phy_update_irq(s);
}

bool generic_phy_has_c22(GenericPhyState *s)
{
    return generic_phy_core_has_c22(&s->r);
}

static void generic_phy_reset_hold(Object *obj, ResetType type)
{
    generic_phy_reset(GENERIC_PHY(obj));
}

/* GPIO in "reset-n": active low, the PHY reset and held while low */
static void generic_phy_reset_n(void *opaque, int n, int level)
{
    GenericPhyState *s = opaque;

    generic_phy_core_set_reset(&s->r, !level);
    generic_phy_update_irq(s);
}

/* GPIO in "wake": a rising edge wakes the PHY */
static void generic_phy_wake_in(void *opaque, int n, int level)
{
    GenericPhyState *s = opaque;

    if (level && !s->wake_level) {
        generic_phy_core_wake(&s->r);
        generic_phy_update_irq(s);
    }
    s->wake_level = level;
}

static void generic_phy_init(Object *obj)
{
    GenericPhyState *s = GENERIC_PHY(obj);

    qdev_init_gpio_out_named(DEVICE(obj), &s->irq, "int", 1);
    qdev_init_gpio_in_named(DEVICE(obj), generic_phy_reset_n, "reset-n", 1);
    qdev_init_gpio_in_named(DEVICE(obj), generic_phy_wake_in, "wake", 1);
}

static void generic_phy_realize(DeviceState *dev, Error **errp)
{
    GenericPhyState *s = GENERIC_PHY(dev);
    const char *err = generic_phy_core_check(&s->r);

    if (err) {
        error_setg(errp, "generic-phy: %s", err);
        return;
    }
    generic_phy_core_reset(&s->r);
}

static const VMStateDescription vmstate_generic_phy = {
    .name = TYPE_GENERIC_PHY,
    .version_id = 3,
    .minimum_version_id = 3,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(r.link_up, GenericPhyState),
        VMSTATE_UINT16(r.bmcr, GenericPhyState),
        VMSTATE_UINT16(r.anar, GenericPhyState),
        VMSTATE_UINT16(r.ctrl1000, GenericPhyState),
        VMSTATE_UINT16(r.mmd_ctrl, GenericPhyState),
        VMSTATE_UINT16(r.mmd_addr, GenericPhyState),
        VMSTATE_UINT16(r.pma_ctrl1, GenericPhyState),
        VMSTATE_UINT16(r.pma_ctrl2, GenericPhyState),
        VMSTATE_UINT16(r.pma_bt1_ctrl, GenericPhyState),
        VMSTATE_UINT16(r.pma_1000bt1_ctrl, GenericPhyState),
        VMSTATE_UINT16(r.pma_1000bt1_train, GenericPhyState),
        VMSTATE_UINT16(r.pcs_ctrl1, GenericPhyState),
        VMSTATE_UINT16(r.pcs_1000bt1_ctrl, GenericPhyState),
        VMSTATE_UINT16(r.an_ctrl1, GenericPhyState),
        VMSTATE_UINT16(r.an_adv, GenericPhyState),
        VMSTATE_UINT16(r.an_mgbt_ctrl, GenericPhyState),
        VMSTATE_UINT16(r.an_t1_ctrl, GenericPhyState),
        VMSTATE_UINT16_ARRAY(r.an_t1_adv, GenericPhyState, 3),
        VMSTATE_BOOL(r.role_master, GenericPhyState),
        VMSTATE_UINT16(r.rtl_page, GenericPhyState),
        VMSTATE_UINT16(r.rtl_insr, GenericPhyState),
        VMSTATE_UINT32_ARRAY(r.rtl_key, GenericPhyState,
                             GENERIC_PHY_RTL_SLOTS),
        VMSTATE_UINT16_ARRAY(r.rtl_val, GenericPhyState,
                             GENERIC_PHY_RTL_SLOTS),
        VMSTATE_UINT16(r.rtl_ginmr, GenericPhyState),
        VMSTATE_UINT16(r.mv_int_en, GenericPhyState),
        VMSTATE_UINT16(r.mv_int_stat, GenericPhyState),
        VMSTATE_BOOL(r.in_reset, GenericPhyState),
        VMSTATE_BOOL(wake_level, GenericPhyState),
        VMSTATE_END_OF_LIST()
    }
};

static const Property generic_phy_properties[] = {
    DEFINE_PROP_UINT32("variant", GenericPhyState, r.variant,
                       GENERIC_PHY_BASE_T),
    DEFINE_PROP_UINT32("phy-id", GenericPhyState, r.phy_id, 0),
    DEFINE_PROP_UINT32("pma-id", GenericPhyState, r.pma_id, 0),
    DEFINE_PROP_UINT32("pcs-id", GenericPhyState, r.pcs_id, 0),
    DEFINE_PROP_UINT32("an-id", GenericPhyState, r.an_id, 0),
    DEFINE_PROP_UINT32("speed", GenericPhyState, r.speed, 0),
    DEFINE_PROP_BOOL("half-duplex", GenericPhyState, r.half_duplex, false),
    DEFINE_PROP_BOOL("master", GenericPhyState, r.master, false),
};

static void generic_phy_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->realize = generic_phy_realize;
    dc->vmsd = &vmstate_generic_phy;
    dc->desc = "Generic IEEE 802.3 PHY (base-t, base-t1, c45-multigig, none, "
                "rtl9010, c45-multig-t1, mvq324x)";
    dc->user_creatable = false;
    device_class_set_props(dc, generic_phy_properties);
    rc->phases.hold = generic_phy_reset_hold;
}

static const TypeInfo generic_phy_types[] = {
    {
        .name          = TYPE_GENERIC_PHY,
        .parent        = TYPE_DEVICE,
        .instance_size = sizeof(GenericPhyState),
        .instance_init = generic_phy_init,
        .class_init    = generic_phy_class_init,
    },
};

DEFINE_TYPES(generic_phy_types)
