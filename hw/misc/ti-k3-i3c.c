/*
 * TI K3 MCU_I3C: the Cadence I3C master's interrupt registers
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What this is
 * ------------
 * The J784S4's MCU_I3C0/1 (TRM SPRUJ52E 12.1.4; register workbook
 * J784S4_Registers_Public_20250808 sheet 132 MCU_I3C0, core region
 * I3C_VBP2APB_WRAP_CORE_VBP_MIPI_I3C_MST at 0x40B88000 / 0x40B98000) are a
 * Cadence I3C master (DEV_ID 5034h, REV_ID CAD13C25h). Every core register
 * but the interrupt block is a stub of ti-j784s4-unmodelled.c (TI's reset
 * values and stored R/W fields, table ti-j784s4-stub-regs.c.inc from the
 * same sheet), so Linux's i3c-master-cdns.c reads its IDs and
 * configuration. This device lies over that stub for the two interrupt
 * blocks, core offsets 0x20-0x33 and 0x40-0x53, where the registers are
 * views of one state each (sheet 132):
 *   MST_IER 0x20 (W, write 1 enables), MST_IDR 0x24 (W, write 1
 *   disables), MST_IMR 0x28 (R, the enables), MST_ICR 0x2C (W, write 1
 *   clears the status), MST_ISR 0x30 (R, the status); the same for the
 *   target side at 0x40-0x50 (SLV_IER/IDR/IMR/ICR/ISR).
 * Output INT (sysbus IRQ 0) is high while (MST_ISR & MST_IMR) or
 * (SLV_ISR & SLV_IMR) is non-zero. Outputs 1 (FATAL) and 2 (NONFATAL) are
 * the ASF safety lines to MCU_ESM0; they stay low.
 *
 * Not modelled: the I3C/I2C bus, its targets and everything that would
 * set a status bit (command and data FIFOs, DAA, IBI, hot-join, the
 * target role). With no bus nothing ever raises a status bit, so INT stays
 * low; a command written to CMD0/CMD1_FIFO is stored nowhere and never
 * completes (a driver's transfer times out). The ASF registers (0x300 on)
 * are stub words: ASF_INT_TEST raises nothing.
 * HW-VERIFY(i3c): MST_ISR / SLV_ISR are latched status bits cleared only by MST_ICR / SLV_ICR and the line is their AND with IMR (a level); TI: sheet 132 gives ISR as R, ICR/IER/IDR as W "write 1", IMR as R, TRM 12.1.4 silent on edge vs level; check: on a board enable MST_IER bit 5 CMDD_EMP (0x40B88020 = 0x20), queue one command, then read MST_ISR 0x40B88030 and the GIC pending bit of SPI 854 before and after writing MST_ICR 0x40B8802C = 0x20
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/core/sysbus.h"
#include "hw/core/irq.h"
#include "hw/misc/ti-k3-i3c.h"
#include "migration/vmstate.h"

/* offsets from the device's window, core offset 0x20 */
#define I3C_WIN_BASE    0x20
#define MST_IER         (0x20 - I3C_WIN_BASE)
#define MST_IDR         (0x24 - I3C_WIN_BASE)
#define MST_IMR         (0x28 - I3C_WIN_BASE)
#define MST_ICR         (0x2c - I3C_WIN_BASE)
#define MST_ISR         (0x30 - I3C_WIN_BASE)
#define SLV_IER         (0x40 - I3C_WIN_BASE)
#define SLV_IDR         (0x44 - I3C_WIN_BASE)
#define SLV_IMR         (0x48 - I3C_WIN_BASE)
#define SLV_ICR         (0x4c - I3C_WIN_BASE)
#define SLV_ISR         (0x50 - I3C_WIN_BASE)

/* sheet 132 MST_ISR bits 18:14 and 12:0; SLV_ISR bits 21:0 */
#define MST_INT_MASK    0x0007dfffu
#define SLV_INT_MASK    0x003fffffu

/*
 * MST_STATUS0 (0x34), CMDR (0x38) and IBIR (0x3c) lie between these
 * and SLV_STATUS0-1 (0x54, 0x58) after them (sheet 132): the windows are
 * 0x20-0x33 and 0x40-0x53, mapped as two regions so those words stay the
 * stub's.
 */
#define I3C_MST_WIN     0x14
#define I3C_SLV_WIN     0x14

static void ti_k3_i3c_update(TIK3I3CState *s)
{
    qemu_set_irq(s->irq[TI_K3_I3C_IRQ_INT],
                 (s->mst_isr & s->mst_imr) || (s->slv_isr & s->slv_imr));
}

static uint64_t ti_k3_i3c_read(TIK3I3CState *s, hwaddr off)
{
    switch (off) {
    case MST_IMR:
        return s->mst_imr;
    case MST_ISR:
        return s->mst_isr;
    case SLV_IMR:
        return s->slv_imr;
    case SLV_ISR:
        return s->slv_isr;
    default:
        return 0;               /* IER, IDR, ICR: write-only, read 0 */
    }
}

static void ti_k3_i3c_write(TIK3I3CState *s, hwaddr off, uint32_t v)
{
    switch (off) {
    case MST_IER:
        s->mst_imr |= v & MST_INT_MASK;
        break;
    case MST_IDR:
        s->mst_imr &= ~v;
        break;
    case MST_ICR:
        s->mst_isr &= ~v;
        break;
    case SLV_IER:
        s->slv_imr |= v & SLV_INT_MASK;
        break;
    case SLV_IDR:
        s->slv_imr &= ~v;
        break;
    case SLV_ICR:
        s->slv_isr &= ~v;
        break;
    default:                    /* IMR, ISR: read-only */
        qemu_log_mask(LOG_GUEST_ERROR,
                      "%s: write 0x%x to read-only offset 0x%" HWADDR_PRIx
                      "\n", object_get_canonical_path_component(OBJECT(s)),
                      v, off + I3C_WIN_BASE);
        return;
    }
    ti_k3_i3c_update(s);
}

static uint64_t ti_k3_i3c_mst_read(void *opaque, hwaddr addr, unsigned size)
{
    return ti_k3_i3c_read(opaque, addr);
}

static void ti_k3_i3c_mst_write(void *opaque, hwaddr addr, uint64_t val,
                                unsigned size)
{
    ti_k3_i3c_write(opaque, addr, val);
}

static uint64_t ti_k3_i3c_slv_read(void *opaque, hwaddr addr, unsigned size)
{
    return ti_k3_i3c_read(opaque, addr + SLV_IER);
}

static void ti_k3_i3c_slv_write(void *opaque, hwaddr addr, uint64_t val,
                                unsigned size)
{
    ti_k3_i3c_write(opaque, addr + SLV_IER, val);
}

static const MemoryRegionOps ti_k3_i3c_mst_ops = {
    .read = ti_k3_i3c_mst_read,
    .write = ti_k3_i3c_mst_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static const MemoryRegionOps ti_k3_i3c_slv_ops = {
    .read = ti_k3_i3c_slv_read,
    .write = ti_k3_i3c_slv_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void ti_k3_i3c_reset_hold(Object *obj, ResetType type)
{
    TIK3I3CState *s = TI_K3_I3C(obj);

    s->mst_imr = s->mst_isr = s->slv_imr = s->slv_isr = 0;
    ti_k3_i3c_update(s);
}

static void ti_k3_i3c_init(Object *obj)
{
    TIK3I3CState *s = TI_K3_I3C(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->mst, obj, &ti_k3_i3c_mst_ops, s,
                          "ti-k3-i3c.mst-int", I3C_MST_WIN);
    memory_region_init_io(&s->slv, obj, &ti_k3_i3c_slv_ops, s,
                          "ti-k3-i3c.slv-int", I3C_SLV_WIN);
    sysbus_init_mmio(sbd, &s->mst);
    sysbus_init_mmio(sbd, &s->slv);
    for (int i = 0; i < TI_K3_I3C_NUM_IRQ; i++) {
        sysbus_init_irq(sbd, &s->irq[i]);
    }
}

static const VMStateDescription vmstate_ti_k3_i3c = {
    .name = TYPE_TI_K3_I3C,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(mst_imr, TIK3I3CState),
        VMSTATE_UINT32(mst_isr, TIK3I3CState),
        VMSTATE_UINT32(slv_imr, TIK3I3CState),
        VMSTATE_UINT32(slv_isr, TIK3I3CState),
        VMSTATE_END_OF_LIST()
    },
};

static void ti_k3_i3c_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->vmsd = &vmstate_ti_k3_i3c;
    rc->phases.hold = ti_k3_i3c_reset_hold;
}

static const TypeInfo ti_k3_i3c_info = {
    .name = TYPE_TI_K3_I3C,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3I3CState),
    .instance_init = ti_k3_i3c_init,
    .class_init = ti_k3_i3c_class_init,
};

static void ti_k3_i3c_register(void)
{
    type_register_static(&ti_k3_i3c_info);
}
type_init(ti_k3_i3c_register)
