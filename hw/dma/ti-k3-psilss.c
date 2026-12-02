/*
 * TI K3 PSI-L subsystem (PSILSS) MMRs
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Sources: TI's register workbook J784S4_Registers_Public_20250808,
 * sheets 71 (CPSW_PSILSS0), 73 (CSI_PSILSS0), 83 (DEBUG_PSILSS0),
 * 94 (DMPAC_VPAC_PSILSS0), 154 (MAIN_USART_PSILSS0), 196
 * (MCU_NAVSS0_PSILSS_0) and 197 (NAVSS0_PSILSS_0, with its VIRT_ALIAS_0-15
 * copies): PID R, CONFIG.ENDPOINTS R, EVENT.EVT 15:0 R/W FFFFh ("the
 * event to produce" for a link down), LINK.STATUS 31:0 R 0h ("the status
 * of the endpoint links"), DOWN.STATUS 31:0 R/W1TC 0h ("which links are
 * down"); TRM SPRUJ52E 10.2.9.2.3 (Link Down Detection): the MMRs show
 * the current link status of all PSI-L endpoints and track the links that
 * went down from active to down while the PSILSS is not in reset; the
 * detection can generate an event; an endpoint's reset takes its link
 * down; the hardware does not clean up traffic.
 *
 * The model:
 * - PID and CONFIG read the instance's values (properties); writes are
 *   ignored (logged).
 * - LINK bit n is the level of GPIO in "link"[n] (endpoint n's link up);
 *   bits at and above ENDPOINTS read 0.
 * - A link going from up to down while the PSILSS is out of reset sets
 *   DOWN bit n and sends global event EVENT.EVT (one "up" message, count
 *   1) into the event fabric, unless EVT is FFFFh. DOWN is W1C; a link
 *   coming up does not clear it. Edges while the PSILSS itself is in
 *   reset latch nothing.
 * - Reset: EVENT FFFFh, DOWN 0; LINK keeps following its inputs (the
 *   endpoints' own resets drive them).
 * - The PSI-L traffic itself (thread map routing, data width conversion)
 *   is the UDMAP's synchronous PSI-L interface (ti-k3-psil.h); nothing of
 *   it passes through this device, and a link that is down does not stop
 *   it (TI: the hardware does not clean up; software idles first).
 */
/* HW-VERIFY(dma): PSILSS LINK/DOWN bit n is endpoint n in the order of the instance's TRM configuration table (Tables 10-142 to 10-146: bit 0 the stream to NAVSS0, then the slave endpoints as listed), 1 = link up in LINK and 1 = went down in DOWN; TI: 10.2.9.2.3 and the sheets give no bit order or polarity (CONFIG.ENDPOINTS matches the table's row count: 3, 5, 5, 6, 6); check: on the EVM read CSI_PSILSS0 LINK 0x03410020 after PORz, again after TISCI SET_DEVICE on CSI_RX_IF0 (dev 72) and after it is turned off, and DOWN 0x03410040 after that: which bit follows RX0 and whether DOWN latches it */
/* HW-VERIFY(dma): a PSILSS link-down sends global event EVENT.EVT once (an "up" message, count 1, into the event fabric, i.e. the INTA whose range holds EVT) and EVT FFFFh (the reset value) sends none; TI: sheets "the event to produce", 10.2.9.2.3 "this detection can generate an event", 10.2.9.2.2 unmapped events go to the default output to an event aggregator; no text on the message type or on FFFFh; check: map a global event of the main UDMASS INTA (TISCI RM_IRQ_SET) to a VINT bit, write it to CSI_PSILSS0 EVENT 0x03410010, turn CSI_RX_IF0 on then off, and read the VINT's STATUS */
#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/dma/ti-k3-psilss.h"
#include "migration/vmstate.h"
#include "trace.h"

static uint32_t psilss_ep_mask(TIK3PsilssState *s)
{
    uint32_t n = s->config & 0xffff;

    return n >= 32 ? UINT32_MAX : (1u << n) - 1;
}

static uint64_t psilss_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3PsilssState *s = opaque;

    switch (addr) {
    case TI_K3_PSILSS_PID:
        return s->pid;
    case TI_K3_PSILSS_CONFIG:
        return s->config;
    case TI_K3_PSILSS_EVENT:
        return s->event;
    case TI_K3_PSILSS_LINK:
        return s->link & psilss_ep_mask(s);
    case TI_K3_PSILSS_DOWN:
        return s->down;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-psilss: read of reserved 0x%"
                  HWADDR_PRIx "\n", addr);
    return 0;
}

static void psilss_write(void *opaque, hwaddr addr, uint64_t v, unsigned size)
{
    TIK3PsilssState *s = opaque;

    switch (addr) {
    case TI_K3_PSILSS_EVENT:
        s->event = v & 0xffff;
        return;
    case TI_K3_PSILSS_DOWN:
        s->down &= ~(uint32_t)v;        /* R/W1TC */
        trace_ti_k3_psilss_down(object_get_canonical_path_component(
                                    OBJECT(s)), s->down);
        return;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-psilss: write of 0x%" PRIx64
                  " to read-only or reserved 0x%" HWADDR_PRIx "\n", v, addr);
}

static const MemoryRegionOps psilss_ops = {
    .read = psilss_read,
    .write = psilss_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

void ti_k3_psilss_set_fabric(TIK3PsilssState *s, TIK3IntaFabricFn fn,
                             void *opaque)
{
    s->fabric = fn;
    s->fabric_opaque = opaque;
}

/* GPIO in "link"[n]: endpoint n's link up (1) or down (0) */
static void psilss_link_in(void *opaque, int n, int level)
{
    TIK3PsilssState *s = opaque;
    uint32_t bit = 1u << n;
    bool was = s->link & bit;

    if (level) {
        s->link |= bit;
    } else {
        s->link &= ~bit;
    }
    trace_ti_k3_psilss_link(object_get_canonical_path_component(OBJECT(s)),
                            n, level, s->link);
    if (!was || level || s->in_reset) {
        return;
    }
    s->down |= bit;
    trace_ti_k3_psilss_down(object_get_canonical_path_component(OBJECT(s)),
                            s->down);
    if (s->event != TI_K3_PSILSS_EVT_NONE) {
        if (s->fabric) {
            s->fabric(s->fabric_opaque, s->event, true, 1, 0);
        } else {
            qemu_log_mask(LOG_UNIMP, "ti-k3-psilss: link-down event %u has "
                          "no event fabric\n", s->event);
        }
    }
}

static void psilss_reset_enter(Object *obj, ResetType type)
{
    TI_K3_PSILSS(obj)->in_reset = true;
}

static void psilss_reset_hold(Object *obj, ResetType type)
{
    TIK3PsilssState *s = TI_K3_PSILSS(obj);

    s->event = TI_K3_PSILSS_EVT_NONE;
    s->down = 0;
}

static void psilss_reset_exit(Object *obj, ResetType type)
{
    TI_K3_PSILSS(obj)->in_reset = false;
}

static void psilss_init(Object *obj)
{
    TIK3PsilssState *s = TI_K3_PSILSS(obj);

    memory_region_init_io(&s->mr, obj, &psilss_ops, s, "ti-k3-psilss",
                          0x1000);   /* the memory map's 4 KB */
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->mr);
}

static void psilss_realize(DeviceState *dev, Error **errp)
{
    TIK3PsilssState *s = TI_K3_PSILSS(dev);
    uint32_t n = s->config & 0xffff;

    if (n > TI_K3_PSILSS_MAX_EP) {
        error_setg(errp, "ti-k3-psilss: %u endpoints, at most %u", n,
                   TI_K3_PSILSS_MAX_EP);
        return;
    }
    qdev_init_gpio_in_named(dev, psilss_link_in, "link", n);
}

static const VMStateDescription vmstate_psilss = {
    .name = TYPE_TI_K3_PSILSS,
    .version_id = 2,
    .minimum_version_id = 2,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(event, TIK3PsilssState),
        VMSTATE_UINT32(link, TIK3PsilssState),
        VMSTATE_UINT32(down, TIK3PsilssState),
        VMSTATE_END_OF_LIST()
    },
};

static const Property psilss_props[] = {
    DEFINE_PROP_UINT32("pid", TIK3PsilssState, pid, 0x66c4c900),
    DEFINE_PROP_UINT32("config", TIK3PsilssState, config, 0x1e),
};

static void psilss_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = psilss_realize;
    dc->vmsd = &vmstate_psilss;
    device_class_set_props(dc, psilss_props);
    rc->phases.enter = psilss_reset_enter;
    rc->phases.hold = psilss_reset_hold;
    rc->phases.exit = psilss_reset_exit;
}

static const TypeInfo psilss_info = {
    .name = TYPE_TI_K3_PSILSS,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3PsilssState),
    .instance_init = psilss_init,
    .class_init = psilss_class_init,
};

static void psilss_register_types(void)
{
    type_register_static(&psilss_info);
}

type_init(psilss_register_types)
