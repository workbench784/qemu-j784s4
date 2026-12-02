/*
 * Microchip (Microsemi) VSC8514 quad QSGMII gigabit PHY: one of its four
 * PHYs as a device the MAC model embeds, as it embeds a ti-dp83867
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The registers, sources and limits are in hw/net/vsc8514-core.c. This
 * file adds the QOM type, the "port" property (0-3, the PHY's place in
 * its package: TI's quad-port overlay has the package at MDIO 0x10-0x13,
 * so port = MDIO address - 0x10), reset, migration and trace.
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/core/qdev-properties.h"
#include "hw/net/vsc8514.h"
#include "migration/vmstate.h"
#include "trace.h"

uint16_t vsc8514_read(VSC8514State *s, unsigned reg)
{
    uint16_t val = vsc8514_core_read(&s->r, reg);

    trace_vsc8514_read(s->r.port, s->r.page, reg, val);
    return val;
}

void vsc8514_write(VSC8514State *s, unsigned reg, uint16_t val)
{
    trace_vsc8514_write(s->r.port, s->r.page, reg, val);
    vsc8514_core_write(&s->r, reg, val);
}

void vsc8514_reset(VSC8514State *s)
{
    vsc8514_core_reset(&s->r);
}

void vsc8514_set_link(VSC8514State *s, bool up)
{
    trace_vsc8514_link(s->r.port, up);
    vsc8514_core_set_link(&s->r, up);
}

bool vsc8514_link_is_up(VSC8514State *s)
{
    return vsc8514_core_link_is_up(&s->r);
}

static void vsc8514_reset_hold(Object *obj, ResetType type)
{
    vsc8514_reset(VSC8514(obj));
}

static void vsc8514_realize(DeviceState *dev, Error **errp)
{
    VSC8514State *s = VSC8514(dev);

    if (s->r.port > 3) {
        error_setg(errp, "vsc8514: port %u out of range 0-3", s->r.port);
    }
}

static int vsc8514_post_load(void *opaque, int version_id)
{
    VSC8514State *s = opaque;

    return s->r.csr_count > VSC8514_CSR_SLOTS ||
           s->r.mmd_count > VSC8514_MMD_SLOTS ? -EINVAL : 0;
}

static const VMStateDescription vmstate_vsc8514 = {
    .name = TYPE_VSC8514,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = vsc8514_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(r.link_up, VSC8514State),
        VMSTATE_UINT16(r.page, VSC8514State),
        VMSTATE_UINT16(r.bmcr, VSC8514State),
        VMSTATE_UINT16(r.anar, VSC8514State),
        VMSTATE_UINT16(r.ctrl1000, VSC8514State),
        VMSTATE_UINT16_2DARRAY(r.regs, VSC8514State, VSC8514_NPAGES,
                               VSC8514_NREGS),
        VMSTATE_UINT32_ARRAY(r.csr_key, VSC8514State, VSC8514_CSR_SLOTS),
        VMSTATE_UINT32_ARRAY(r.csr_val, VSC8514State, VSC8514_CSR_SLOTS),
        VMSTATE_UINT32(r.csr_count, VSC8514State),
        VMSTATE_UINT16(r.mmd_ctrl, VSC8514State),
        VMSTATE_UINT16(r.mmd_addr, VSC8514State),
        VMSTATE_UINT32_ARRAY(r.mmd_key, VSC8514State, VSC8514_MMD_SLOTS),
        VMSTATE_UINT16_ARRAY(r.mmd_val, VSC8514State, VSC8514_MMD_SLOTS),
        VMSTATE_UINT32(r.mmd_count, VSC8514State),
        VMSTATE_END_OF_LIST()
    }
};

static const Property vsc8514_properties[] = {
    DEFINE_PROP_UINT8("port", VSC8514State, r.port, 0),
};

static void vsc8514_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->realize = vsc8514_realize;
    dc->vmsd = &vmstate_vsc8514;
    dc->desc = "Microchip VSC8514 QSGMII PHY (one of four)";
    dc->user_creatable = false;
    device_class_set_props(dc, vsc8514_properties);
    rc->phases.hold = vsc8514_reset_hold;
}

static const TypeInfo vsc8514_types[] = {
    {
        .name          = TYPE_VSC8514,
        .parent        = TYPE_DEVICE,
        .instance_size = sizeof(VSC8514State),
        .class_init    = vsc8514_class_init,
    },
};

DEFINE_TYPES(vsc8514_types)
