/*
 * TI K3 CBASS QoS registers (J784S4 <CBASS>_QOS), a well-made stub
 *
 * Sources: TRM SPRUJ52E 3.2.1: per master and channel CBASS_MAP_i
 * ORDERID 7:4 and EPRIORITY 14:12, the CBASS_GRP_MAP1/2_j ORDERIDx
 * fields; any processor may set a master's priority; TRM 3.2.1's
 * read-back check (a register that reads back 0x0 is absent).
 * Registers: every _QOS region of the register
 * workbook 20250808, generated into ti-k3-cbass-qos.c.inc by
 * scripts/ti-k3-cbass-qos-gen.py (12 blocks, 820 registers): offset,
 * reset and the R/W field mask; reserved fields read 0. The appendix's
 * 007-cbass0-qos-mmr.csv names the initiators and their capabilities.
 *
 * Stub: writes are stored and read back with TI's access; the function
 * (order ID path choice, arbitration priority, virtual ID, ASEL) has no
 * effect in an emulator with no bus timing and is logged under -d unimp
 * once per block on the first write that changes a value. Except: the
 * CBASS_AC_NONSAFE0 maps of the VPAC LDCs' LDC0_M_MST (ATYPE, VIRTID,
 * ORDERID and the group map's final order ID) steer the LDC's reads
 * through a NAVSS PVU (ti-j784s4.c j784s4_ldc_read(), read with
 * ti_k3_cbass_qos_reg()), and the R5F cores' RMST / WMST / VBUSM
 * peripheral port maps (MCU_CBASS0, pulsar0/1_mem_cbass0,
 * CBASS_IPPHY_SAFE0, pulsar1_periph_switch_cbass0) steer the cores'
 * accesses the same way (ti-j784s4.c j784s4_r5_gate_rw(), told of each
 * change through the changed hook). Offsets not in
 * the sheet read 0, writes ignored, logged under -d guest_errors.
 *
 * Sub-word access: an 8- or 16-bit access is served from the 32-bit
 * register that holds the bytes (little-endian byte lanes): a read returns
 * those bytes; a write changes only the R/W bits of the bytes written and
 * leaves the register's other bytes as stored (the write function merges).
 *
 * HW-VERIFY(bus): an 8- or 16-bit access to a QoS register completes and acts on the addressed bytes of the 32-bit register only, a sub-word write leaving the other bytes unchanged (byte enables); TI: silent on sub-word access to this block; check: on the EVM LDRB of 0x45D40101 (PROXY0_DST_MAP0 byte 1, reset 0x70) and LDRH of 0x45D40100 (0x7000) from the A72; STRB 0x30 to 0x45D40101 and read 0x3000 with a 32-bit load
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/bitops.h"
#include "qapi/error.h"
#include "migration/vmstate.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/ti-k3-cbass-qos.h"

#include "ti-k3-cbass-qos.c.inc"

static const TIK3CbassQosBlock *qos_block(TIK3CbassQos *s)
{
    return &ti_k3_cbass_qos_blocks[s->block];
}

static int qos_find(TIK3CbassQos *s, hwaddr off)
{
    const TIK3CbassQosBlock *b = qos_block(s);
    const TIK3CbassQosReg *r = &ti_k3_cbass_qos_regs[b->first];
    int lo = 0, hi = b->num - 1;

    while (lo <= hi) {
        int mid = (lo + hi) / 2;

        if (r[mid].off == off) {
            return mid;
        }
        if (r[mid].off < off) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return -1;
}

uint32_t ti_k3_cbass_qos_reg(TIK3CbassQos *s, uint32_t off)
{
    int i = qos_find(s, off & ~3u);

    return i < 0 ? 0 : s->regs[i];
}

static uint64_t qos_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3CbassQos *s = opaque;
    int i = qos_find(s, addr & ~3ULL);

    if (i < 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s %s: read of reserved offset "
                      "0x%" HWADDR_PRIx "\n", qos_block(s)->inst,
                      qos_block(s)->region, addr);
        return 0;
    }
    /* 8/16-bit: the addressed bytes of the 32-bit register */
    return extract32(s->regs[i], (addr & 3) * 8, size * 8);
}

static void qos_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    TIK3CbassQos *s = opaque;
    int i = qos_find(s, addr & ~3ULL);
    const TIK3CbassQosReg *r;
    uint32_t v;

    if (i < 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s %s: write of reserved offset "
                      "0x%" HWADDR_PRIx " (0x%" PRIx64 ")\n",
                      qos_block(s)->inst, qos_block(s)->region, addr, val);
        return;
    }
    r = &ti_k3_cbass_qos_regs[qos_block(s)->first + i];
    /* 8/16-bit: only the written bytes change (byte enables) */
    val = deposit32(s->regs[i], (addr & 3) * 8, size * 8, val);
    v = (s->regs[i] & ~r->rw) | (val & r->rw);
    if (v != s->regs[i] && !s->logged) {
        s->logged = true;
        qemu_log_mask(LOG_UNIMP, "%s %s: QoS settings stored, no effect "
                      "(order ID, priority, virtual ID: no bus model)\n",
                      qos_block(s)->inst, qos_block(s)->region);
    }
    if (v != s->regs[i]) {
        s->regs[i] = v;
        if (s->changed) {
            s->changed(s->changed_opaque);
        }
    }
}

static const MemoryRegionOps qos_ops = {
    .read = qos_read,
    .write = qos_write,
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

static void qos_reset_hold(Object *obj, ResetType type)
{
    TIK3CbassQos *s = TI_K3_CBASS_QOS(obj);
    const TIK3CbassQosBlock *b = qos_block(s);

    for (uint32_t i = 0; i < b->num; i++) {
        s->regs[i] = ti_k3_cbass_qos_regs[b->first + i].reset;
    }
    if (s->changed) {
        s->changed(s->changed_opaque);
    }
}

static void qos_realize(DeviceState *dev, Error **errp)
{
    TIK3CbassQos *s = TI_K3_CBASS_QOS(dev);
    const TIK3CbassQosBlock *b;

    if (s->block >= ti_k3_cbass_qos_num_blocks) {
        error_setg(errp, "ti-k3-cbass-qos: block %u out of range", s->block);
        return;
    }
    b = qos_block(s);
    s->num = b->num;
    s->regs = g_new0(uint32_t, b->num);
    memory_region_init_io(&s->iomem, OBJECT(dev), &qos_ops, s,
                          b->region, b->size);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->iomem);
}

static int qos_post_load(void *opaque, int version_id)
{
    TIK3CbassQos *s = opaque;

    if (s->changed) {
        s->changed(s->changed_opaque);
    }
    return 0;
}

static const VMStateDescription vmstate_qos = {
    .name = TYPE_TI_K3_CBASS_QOS,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = qos_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_EQUAL(num, TIK3CbassQos),
        VMSTATE_VARRAY_UINT32(regs, TIK3CbassQos, num, 0,
                              vmstate_info_uint32, uint32_t),
        VMSTATE_BOOL(logged, TIK3CbassQos),
        VMSTATE_END_OF_LIST()
    },
};

static const Property qos_properties[] = {
    DEFINE_PROP_UINT32("block", TIK3CbassQos, block, 0),
};

static void qos_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = qos_realize;
    dc->vmsd = &vmstate_qos;
    rc->phases.hold = qos_reset_hold;
    device_class_set_props(dc, qos_properties);
}

static const TypeInfo qos_info = {
    .name = TYPE_TI_K3_CBASS_QOS,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3CbassQos),
    .class_init = qos_class_init,
};

static void qos_register_types(void)
{
    type_register_static(&qos_info);
}

type_init(qos_register_types)
