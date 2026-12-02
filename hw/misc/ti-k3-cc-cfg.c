/*
 * TI K3 compute cluster configuration (COMPUTE_CLUSTER_CFG_WRAP CC),
 * register file
 *
 * The J784S4's COMPUTE_CLUSTERHP0_CC (0x4d21000000, 64 KB; TRM SPRUJ52E
 * Table 2-1; TI's register workbook J784S4_Registers_Public_20250808,
 * sheet 58, COMPUTE_CLUSTER_CFG_WRAP_0_CC) holds five registers: the
 * A72 clusters' revisions ARM_0_REV and ARM_1_REV (0x0, 0x4, read-only
 * 0x60020000), their PBIST self-repair overrides ARM_0/1_PBIST_BISOR_CNTRL
 * (0x100, 0x104, bits 1:0) and CC_CNTRL (0x200): the DRU ctset selects
 * (23:16, 1:0) and the C71x DSPs' DSP_4..7_DEBUG_CLKEN_OVERRIDE (11:8).
 * TI U-Boot 11.02.18's R5 SPL sets the four overrides for errata i2437
 * (arch/arm/mach-k3/j784s4/j784s4_init.c board_init_f(), through the MCU
 * R5's RAT, since the block lies above 4 GiB).
 *
 * Modelled: the writable bits are stored and read back (qtest
 * j784s4-cc-cfg-test). Not modelled: what they control. BISOR selects
 * the A72 memories' self-repair mode during a PBIST; the PBISTs
 * (ti-k3-safety) test no memory and repair nothing, so no run's result
 * depends on it. The DRU ctset selects route debug events to the
 * DEBUG_WRAP (debug/trace: not modelled), and the C71x debug clock
 * overrides gate clocks of C71x cores the machine does not run. Other
 * offsets read 0 and ignore writes, logged as unimplemented.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "migration/vmstate.h"
#include "hw/misc/ti-k3-cc-cfg.h"
#include "trace.h"

#define CC_ARM_0_REV            0x000
#define CC_ARM_1_REV            0x004
#define CC_ARM_0_BISOR_CNTRL    0x100
#define CC_ARM_1_BISOR_CNTRL    0x104
#define CC_CC_CNTRL             0x200

#define CC_ARM_REV_VAL          0x60020000u
#define CC_BISOR_MASK           0x00000003u
#define CC_CNTRL_MASK           0x00ff0f03u

static uint64_t ti_k3_cc_cfg_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3CcCfgState *s = opaque;
    uint32_t val = 0;

    switch (addr) {
    case CC_ARM_0_REV:
    case CC_ARM_1_REV:
        val = CC_ARM_REV_VAL;
        break;
    case CC_ARM_0_BISOR_CNTRL:
    case CC_ARM_1_BISOR_CNTRL:
        val = s->bisor[(addr - CC_ARM_0_BISOR_CNTRL) / 4];
        break;
    case CC_CC_CNTRL:
        val = s->cc_cntrl;
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "ti-k3-cc-cfg: read of unmodelled 0x%"
                      HWADDR_PRIx "\n", addr);
        break;
    }
    trace_ti_k3_cc_cfg_read(addr, val);
    return val;
}

static void ti_k3_cc_cfg_write(void *opaque, hwaddr addr, uint64_t val,
                               unsigned size)
{
    TIK3CcCfgState *s = opaque;

    trace_ti_k3_cc_cfg_write(addr, val);
    switch (addr) {
    case CC_ARM_0_REV:
    case CC_ARM_1_REV:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-cc-cfg: ARM_%u_REV is "
                      "read-only\n", (unsigned)(addr / 4));
        break;
    case CC_ARM_0_BISOR_CNTRL:
    case CC_ARM_1_BISOR_CNTRL:
        s->bisor[(addr - CC_ARM_0_BISOR_CNTRL) / 4] = val & CC_BISOR_MASK;
        break;
    case CC_CC_CNTRL:
        s->cc_cntrl = val & CC_CNTRL_MASK;
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "ti-k3-cc-cfg: write of unmodelled 0x%"
                      HWADDR_PRIx " = 0x%" PRIx64 "\n", addr, val);
        break;
    }
}

static const MemoryRegionOps ti_k3_cc_cfg_ops = {
    .read = ti_k3_cc_cfg_read,
    .write = ti_k3_cc_cfg_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

static void ti_k3_cc_cfg_reset(DeviceState *dev)
{
    TIK3CcCfgState *s = TI_K3_CC_CFG(dev);

    s->bisor[0] = 0;
    s->bisor[1] = 0;
    s->cc_cntrl = 0;
}

static void ti_k3_cc_cfg_init(Object *obj)
{
    TIK3CcCfgState *s = TI_K3_CC_CFG(obj);

    memory_region_init_io(&s->iomem, obj, &ti_k3_cc_cfg_ops, s,
                          TYPE_TI_K3_CC_CFG, TI_K3_CC_CFG_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
}

static const VMStateDescription vmstate_ti_k3_cc_cfg = {
    .name = TYPE_TI_K3_CC_CFG,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(bisor, TIK3CcCfgState, 2),
        VMSTATE_UINT32(cc_cntrl, TIK3CcCfgState),
        VMSTATE_END_OF_LIST()
    },
};

static void ti_k3_cc_cfg_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, ti_k3_cc_cfg_reset);
    dc->vmsd = &vmstate_ti_k3_cc_cfg;
    dc->user_creatable = false;
}

static const TypeInfo ti_k3_cc_cfg_types[] = {
    {
        .name = TYPE_TI_K3_CC_CFG,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3CcCfgState),
        .instance_init = ti_k3_cc_cfg_init,
        .class_init = ti_k3_cc_cfg_class_init,
    },
};

DEFINE_TYPES(ti_k3_cc_cfg_types)
