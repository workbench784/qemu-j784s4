/*
 * TI K3 interrupt router (INTR), as on the J784S4
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Registers: TI's J784S4 TRM SPRUJ52E (revised September 2025), §9.3
 *   "Interrupt Router" (p. 843), and its register spreadsheet
 *   J784S4_Registers_Public_20250808.xlsx, sheets GPIOMUX_INTRTR0,
 *   WKUP_GPIOMUX_INTRTR0 and NAVSS0_INTR_0: PID at 0x0 (0x66948100),
 *   MUXCNTL_j at 0x4 + 4j for each output j, bit 16 INT_ENABLE, the low
 *   bits MUX_CNTL (the input routed to output j; 7:0, 6:0 and 8:0 for
 *   180, 120 and 490 inputs: as many bits as the input count needs).
 * - Input and output counts: TI's TISCI documentation 12.02.03, J784S4
 *   interrupt_cfg.html (set by the SoC as properties).
 * - How it is used: Linux v7.3 drivers/irqchip/irq-ti-sci-intr.c, read as
 *   a reference only (nothing copied): the driver never touches the
 *   registers, the firmware programs them on TISCI RM_IRQ_SET.
 *
 * What is modelled
 * ----------------
 * - Output j = INT_ENABLE_j ? input[MUX_CNTL_j] : 0, as a level. A mux
 *   value at or above the input count keeps the output low (logged as a
 *   guest error when written by MMIO).
 * - PID read-only; MUXCNTL read/write by MMIO (32-bit), the bits outside
 *   INT_ENABLE and the MUX_CNTL field read 0. Reset: MUXCNTL 0, outputs
 *   low; the input levels are kept (they are the sources' state).
 * - ti_k3_intr_set_route()/clear_route() for the DMSC model.
 *
 * Not modelled, or a choice
 * -------------------------
 * - Pulse outputs (OUTP, the GPIO routers): the model forwards levels.
 *   TRM SPRUJ52E 12.1 lists the GPIO interrupts as "Pulse" ("generates an
 *   interrupt pulse"); its width and how a router passes it: not found in
 *   TRM chapter 9 or 12.1 (grep pulse). Linux takes those lines as rising
 *   edge and QEMU's GIC latches an edge on a rising level, so this is
 *   enough for Linux (our reading).
 * - Interrupt status (the 16 NAVSS VIRT_ALIAS views: hw/arm/ti-j784s4.c) or
 *   anything else beyond PID and MUXCNTL (not in the spreadsheet sheets
 *   used); accesses past the last MUXCNTL read 0, logged.
 * - Firewalls and who may write MUXCNTL: any MMIO write is taken.
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/intc/ti-k3-intr.h"
#include "migration/vmstate.h"
#include "trace.h"

static void ti_k3_intr_update(TIK3IntrState *s, uint32_t out)
{
    uint32_t v = s->muxcntl[out];
    uint32_t in = v & s->mux_mask;
    int level = 0;

    if ((v & TI_K3_INTR_INT_ENABLE) && in < s->num_inputs) {
        level = s->in_level[in];
    }
    qemu_set_irq(s->out[out], level);
}

/* HW-VERIFY(gic): an interrupt router output follows its selected input as a level, also for pulse sources (the GPIO bank interrupts through GPIOMUX_INTRTR0 and WKUP_GPIOMUX_INTRTR0, MAIN2MCU_PLS_INTRTR0): no pulse is shaped, so the output stays high as long as the source holds its line; TI: TRM 12.1 lists the GPIO interrupts as "Pulse" ("generates an interrupt pulse"); its width and how a router passes it are in neither chapter 9.3 nor 12.1; check: route one GPIO bank interrupt to a GIC SPI (TISCI RM_IRQ_SET 0x1000 on GPIOMUX_INTRTR0, device 10), set that SPI level-sensitive in GICD_ICFGR, cause one GPIO edge and do not clear the GPIO's interrupt status: the SPI firing again after every EOI means a held level (the model); firing once means a pulse, which only matters to software that configures these SPIs as level (Linux uses rising edge, where both behave the same) */
static void ti_k3_intr_set_input(void *opaque, int n, int level)
{
    TIK3IntrState *s = opaque;

    if (n < 0 || n >= s->num_inputs) {
        return;
    }
    level = !!level;
    trace_ti_k3_intr_input(s->tisci_dev_id, n, level);
    if (s->in_level[n] == level) {
        return;
    }
    s->in_level[n] = level;
    for (uint32_t j = 0; j < s->num_outputs; j++) {
        uint32_t v = s->muxcntl[j];

        if ((v & TI_K3_INTR_INT_ENABLE) && (v & s->mux_mask) == n) {
            qemu_set_irq(s->out[j], level);
        }
    }
}

/* HW-VERIFY(gic): any bus master may write an interrupt router's MUXCNTL_j by MMIO and the route takes effect at once (GPIOMUX_INTRTR0 at 0x00A00004 + 4*j, NAVSS0_INTR_0 at 0x310E0004 + 4*j): no firewall is modelled; TI: silent in TRM 9.3 on who may write; with SYSFW the routers are programmed through TISCI RM_IRQ_SET and Linux's irq-ti-sci-intr never writes them; check: from Linux, for an output j no driver uses (a free one of the node's ti,interrupt-ranges), `devmem2 0x00A00004+4*j w`, then write 00010005h and read back, then restore the old value: 00010005h read back means the model is right; a bus error or an unchanged value means SYSFW's firewall keeps other masters out */
static void ti_k3_intr_write_muxcntl(TIK3IntrState *s, uint32_t out,
                                     uint32_t v)
{
    s->muxcntl[out] = v & (TI_K3_INTR_INT_ENABLE | s->mux_mask);
    ti_k3_intr_update(s, out);
}

bool ti_k3_intr_set_route(TIK3IntrState *s, uint32_t out, uint32_t in)
{
    if (out >= s->num_outputs || in >= s->num_inputs) {
        return false;
    }
    trace_ti_k3_intr_route(s->tisci_dev_id, out, in, 1);
    /* TRM §9.3: disable, change the mux, enable. */
    ti_k3_intr_write_muxcntl(s, out, s->muxcntl[out] &
                             ~TI_K3_INTR_INT_ENABLE);
    ti_k3_intr_write_muxcntl(s, out, in);
    ti_k3_intr_write_muxcntl(s, out, in | TI_K3_INTR_INT_ENABLE);
    return true;
}

bool ti_k3_intr_clear_route(TIK3IntrState *s, uint32_t out, uint32_t in)
{
    if (out >= s->num_outputs || in >= s->num_inputs ||
        s->muxcntl[out] != (in | TI_K3_INTR_INT_ENABLE)) {
        return false;
    }
    /*
     * The whole register to 0, not just the enable: TI's PDK Sciclient
     * reads the mux field back to tell a free input from a used one
     * (sciclient_rm_irq.c, Sciclient_rmIrInpIsFree()); an input left in a
     * released output's mux kept TI's ipc_echo_test from setting its
     * route again after a remoteproc stop and start.
     */
    trace_ti_k3_intr_route(s->tisci_dev_id, out, in, 0);
    /* HW-VERIFY(tisci): RM_IRQ_RELEASE (0x1001) writes the released router output's whole MUXCNTL register to 0 (the mux field and the enable bit 16), not only the enable bit; TI: silent (rm_irq describes the message, not the register write; TI's PDK sciclient_rm_irq.c Sciclient_rmIrInpIsFree() reads the mux field back to tell a free input from a used one); check: in Linux request and free a GPIO interrupt (RM_IRQ_SET then RM_IRQ_RELEASE on GPIOMUX_INTRTR0), noting the router output j from the TISCI trace, then devmem2 0x00A00004 + 4*j w: 0 means the model is right, a left-over input number in the low bits means only the enable is cleared */
    ti_k3_intr_write_muxcntl(s, out, 0);
    return true;
}

static uint64_t ti_k3_intr_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3IntrState *s = opaque;
    uint64_t v = 0;

    if (addr == TI_K3_INTR_REG_PID) {
        v = TI_K3_INTR_PID;
    } else if ((addr - 4) / 4 < s->num_outputs) {
        v = s->muxcntl[(addr - 4) / 4];
    } else {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-k3-intr %u: read of 0x%" HWADDR_PRIx
                      " past the last MUXCNTL\n", s->tisci_dev_id, addr);
    }
    trace_ti_k3_intr_read(s->tisci_dev_id, addr, v);
    return v;
}

static void ti_k3_intr_write(void *opaque, hwaddr addr, uint64_t val,
                             unsigned size)
{
    TIK3IntrState *s = opaque;
    uint32_t out;

    trace_ti_k3_intr_write(s->tisci_dev_id, addr, val);
    if (addr == TI_K3_INTR_REG_PID) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-intr %u: write to PID\n",
                      s->tisci_dev_id);
        return;
    }
    out = (addr - 4) / 4;
    if (out >= s->num_outputs) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-k3-intr %u: write of 0x%" HWADDR_PRIx
                      " past the last MUXCNTL\n", s->tisci_dev_id, addr);
        return;
    }
    if ((val & s->mux_mask) >= s->num_inputs) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-k3-intr %u: MUXCNTL_%u selects input %u of %u, "
                      "output stays low\n", s->tisci_dev_id, out,
                      (uint32_t)(val & s->mux_mask), s->num_inputs);
    }
    ti_k3_intr_write_muxcntl(s, out, val);
}

static const MemoryRegionOps ti_k3_intr_ops = {
    .read = ti_k3_intr_read,
    .write = ti_k3_intr_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 4,
        .max_access_size = 4,
        .unaligned = false,
    },
    .impl = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

static void ti_k3_intr_reset_hold(Object *obj, ResetType type)
{
    TIK3IntrState *s = TI_K3_INTR(obj);

    if (!s->muxcntl) {
        return;
    }
    /* The input levels are the sources' state: they stay. */
    memset(s->muxcntl, 0, s->num_outputs * sizeof(*s->muxcntl));
}

static void ti_k3_intr_reset_exit(Object *obj, ResetType type)
{
    TIK3IntrState *s = TI_K3_INTR(obj);

    for (uint32_t j = 0; j < s->num_outputs; j++) {
        qemu_set_irq(s->out[j], 0);
    }
}

static void ti_k3_intr_realize(DeviceState *dev, Error **errp)
{
    TIK3IntrState *s = TI_K3_INTR(dev);
    uint64_t need;

    if (s->num_inputs < 1 || s->num_inputs > TI_K3_INTR_MAX_INPUTS) {
        error_setg(errp, "ti-k3-intr: num-inputs must be 1..%u",
                   TI_K3_INTR_MAX_INPUTS);
        return;
    }
    if (s->num_outputs < 1 || s->num_outputs > TI_K3_INTR_MAX_OUTPUTS) {
        error_setg(errp, "ti-k3-intr: num-outputs must be 1..%u",
                   TI_K3_INTR_MAX_OUTPUTS);
        return;
    }
    need = TI_K3_INTR_REG_MUXCNTL(s->num_outputs);
    if (!s->mmio_size) {
        s->mmio_size = need;
    }
    if (s->mmio_size < need) {
        error_setg(errp, "ti-k3-intr: mmio-size 0x%" PRIx64 " is below the "
                   "0x%" PRIx64 " the MUXCNTL registers need", s->mmio_size,
                   need);
        return;
    }
    s->mux_mask = s->num_inputs > 1 ?
                  MAKE_64BIT_MASK(0, 32 - clz32(s->num_inputs - 1)) : 0;

    s->muxcntl = g_new0(uint32_t, s->num_outputs);
    s->in_level = g_new0(uint8_t, s->num_inputs);
    s->out = g_new0(qemu_irq, s->num_outputs);
    qdev_init_gpio_in(dev, ti_k3_intr_set_input, s->num_inputs);
    qdev_init_gpio_out(dev, s->out, s->num_outputs);
    memory_region_init_io(&s->iomem, OBJECT(s), &ti_k3_intr_ops, s,
                          TYPE_TI_K3_INTR, s->mmio_size);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
}

static void ti_k3_intr_finalize(Object *obj)
{
    TIK3IntrState *s = TI_K3_INTR(obj);

    g_free(s->muxcntl);
    g_free(s->in_level);
    g_free(s->out);
}

static int ti_k3_intr_post_load(void *opaque, int version_id)
{
    TIK3IntrState *s = opaque;

    for (uint32_t j = 0; j < s->num_outputs; j++) {
        s->muxcntl[j] &= TI_K3_INTR_INT_ENABLE | s->mux_mask;
    }
    for (uint32_t i = 0; i < s->num_inputs; i++) {
        s->in_level[i] = !!s->in_level[i];
    }
    return 0;
}

static const VMStateDescription vmstate_ti_k3_intr = {
    .name = TYPE_TI_K3_INTR,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = ti_k3_intr_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_VARRAY_UINT32(muxcntl, TIK3IntrState, num_outputs, 0,
                              vmstate_info_uint32, uint32_t),
        VMSTATE_VARRAY_UINT32(in_level, TIK3IntrState, num_inputs, 0,
                              vmstate_info_uint8, uint8_t),
        VMSTATE_END_OF_LIST()
    },
};

static const Property ti_k3_intr_props[] = {
    DEFINE_PROP_UINT32("num-inputs", TIK3IntrState, num_inputs, 0),
    DEFINE_PROP_UINT32("num-outputs", TIK3IntrState, num_outputs, 0),
    DEFINE_PROP_UINT64("mmio-size", TIK3IntrState, mmio_size, 0),
    DEFINE_PROP_UINT16("tisci-dev-id", TIK3IntrState, tisci_dev_id, 0),
};

static void ti_k3_intr_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = ti_k3_intr_realize;
    dc->vmsd = &vmstate_ti_k3_intr;
    rc->phases.hold = ti_k3_intr_reset_hold;
    rc->phases.exit = ti_k3_intr_reset_exit;
    device_class_set_props(dc, ti_k3_intr_props);
}

static const TypeInfo ti_k3_intr_types[] = {
    {
        .name = TYPE_TI_K3_INTR,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3IntrState),
        .instance_finalize = ti_k3_intr_finalize,
        .class_init = ti_k3_intr_class_init,
    },
};

DEFINE_TYPES(ti_k3_intr_types)
