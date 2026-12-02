/*
 * TI J784S4: the compute cluster debug wrapper's counter/timer sets and
 * debug-unit ownership words
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Sources
 * -------
 * - TI register workbook J784S4_Registers_Public_20250808.xlsx, sheet 061
 *   (60_COMPUTE_CLUSTER0_DEBUG_WRAP_): the regions
 *   COMPUTE_CLUSTER_DEBUG_WRAP_0_CTSET (cluster, the MSMC's set) and
 *   ..._VBUSP_CFG_AN_n_VBUSP_DBG_CTSET_DBG_CTSET (n = 4..7, one per C71x)
 *   have the 190 registers, offsets and resets of the DMPAC CTSET2
 *   (sheet 85, hw/misc/ti-k3-ctset2.c) one for one; the C71x core debug
 *   blocks ..._VBUSP_CFG_AN_n_VBUSP_DBG_CPAC0_DBG_CPAC0 carry the same set
 *   at +0x8000 less CTINTVLR0-15 (174 registers).
 * - Bases: PDK ti/csl/soc/j784s4/src/cslr_soc_baseaddress.h
 *   (CSL_COMPUTE_CLUSTER0_CTSET_BASE, ..._AN_n_CTSET, ..._CPAC0) and the
 *   workbook's instance addresses; TRM SPRUJ52E 13.4.3, 13.4.4.
 *
 * Nine ti-k3-ctset2 instances lie over the unmodelled map (which keeps the
 * stub rows of sheet 061 underneath, now hidden). Their interrupt outputs
 * go to the cluster's debug interrupt aggregation, which is not modelled:
 * not connected. No MSMC or C71x event reaches them (no C71x code runs).
 *
 * Ownership words (ti-j784s4-dbg-own, one 4-byte device each, over the
 * stub rows): DBG_OWN (+0x18), AET_OWN (+0x1004), TRC_OWN (+0x2004) of
 * each C71x CPAC0 (AN_4-7), AGGREGATOR_OWN (+0x8) of the six CPT2
 * aggregators (cluster AGR0 0x4C30140000, AGR1 0x4C30180000, AN_4-7 AGR0
 * 0x4C33040000 + n x 1 MB). Sheet 061 gives CLAIM (bit 0, R/W) and OWN
 * (2:1, R; DBG_OWN's R/W), no encoding or protocol; both are TI's ctools
 * (vision_apps app_utils/utils/ctools, cpt2_access.h l.46-50 and cpt2.c
 * claim_module() l.561, SDK 11.02.02.04): OWN 0 free, 1 debugger,
 * 2 application; CLAIM 1 written while free takes the unit for the
 * writer (a debug access, MemTxAttrs.debug, is the debugger); CLAIM 0
 * written frees it (ctools' debugger takes an application's unit by
 * writing CLAIM 0 then 1). CLAIM reads back as written; reserved bits
 * TI gives as R/W are stored. A system reset frees every unit.
 * HW-VERIFY(debug): OWN encoding and protocol of DBG_OWN, AET_OWN, TRC_OWN and AGGREGATOR_OWN as ctools uses it for the CPT2 probe: CLAIM 1 while free gives OWN 1 (debugger) or 2 (application), CLAIM 0 frees from any owner, a claim while owned changes nothing, CLAIM reads back as written, a write to DBG_OWN's OWN field (R/W in the sheet) is ignored; TI: sheet 061 gives the fields and access only; check: from the A72 write 1 to 0x4C33040008 and read 5, write 0 and read 0; then the same on 0x4C31400018 (DBG_OWN) with 0x7 written: read 5.
 * HW-VERIFY(debug): the CPAC0 set at +0x8000 has no interval timers and its 0x840-0x87C words are reserved; TI: sheet 061 lists CPAC0 +0x8000..+0x9818 without CTINTVLR0-15, the CTSET regions with them; check: on a board write 0x1234 to 0x4C31408840 and read 0, and to 0x4C33000840 and read 0x1234.
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/arm/ti-j784s4.h"
#include "system/address-spaces.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "qemu/bitops.h"

#define J784S4_CC_CTSET_BASE        0x4c30100000ULL
#define J784S4_CC_AN_CTSET_BASE     0x4c33000000ULL /* + n x 0x100000 */
#define J784S4_CC_AN_CPAC0_BASE     0x4c31400000ULL /* + n x 0x400000 */
#define J784S4_CC_CPAC0_CTSET_OFF   0x8000
#define J784S4_CC_AGR0_BASE         0x4c30140000ULL /* AGR1 at +0x40000 */
#define J784S4_CC_AN_AGR0_BASE      0x4c33040000ULL /* + n x 0x100000 */

#define OWN_CLAIM       1u
#define OWN_SHIFT       1
#define OWN_MASK        (3u << OWN_SHIFT)
enum { OWN_FREE, OWN_DEBUGGER, OWN_APPLICATION };

static MemTxResult dbg_own_read(void *opaque, hwaddr addr, uint64_t *val,
                                unsigned size, MemTxAttrs attrs)
{
    TIJ784S4DbgOwnState *s = opaque;

    *val = extract32(s->value, (addr & 3) * 8, size * 8);
    return MEMTX_OK;
}

static MemTxResult dbg_own_write(void *opaque, hwaddr addr, uint64_t val,
                                 unsigned size, MemTxAttrs attrs)
{
    TIJ784S4DbgOwnState *s = opaque;
    unsigned sh = (addr & 3) * 8;
    uint32_t bytes = (uint32_t)MAKE_64BIT_MASK(sh, size * 8);
    uint32_t v = (uint32_t)(val << sh);
    uint32_t keep = s->rsvd_mask & bytes;
    uint32_t own = (s->value & OWN_MASK) >> OWN_SHIFT;

    s->value = (s->value & ~keep) | (v & keep);
    if (!(bytes & OWN_CLAIM)) {
        return MEMTX_OK;    /* CLAIM's byte not written: no command */
    }
    if (!(v & OWN_CLAIM)) {
        own = OWN_FREE;
    } else if (own == OWN_FREE) {
        own = attrs.debug ? OWN_DEBUGGER : OWN_APPLICATION;
    }
    s->value = (s->value & ~(OWN_MASK | OWN_CLAIM)) | (own << OWN_SHIFT) |
               (v & OWN_CLAIM);
    return MEMTX_OK;
}

static const MemoryRegionOps dbg_own_ops = {
    .read_with_attrs = dbg_own_read,
    .write_with_attrs = dbg_own_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
};

static void dbg_own_reset(DeviceState *dev)
{
    TI_J784S4_DBG_OWN(dev)->value = 0;      /* TI: reset 0h, free */
}

static void dbg_own_init(Object *obj)
{
    TIJ784S4DbgOwnState *s = TI_J784S4_DBG_OWN(obj);

    memory_region_init_io(&s->iomem, obj, &dbg_own_ops, s,
                          TYPE_TI_J784S4_DBG_OWN, 4);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
}

static const VMStateDescription vmstate_dbg_own = {
    .name = TYPE_TI_J784S4_DBG_OWN,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(value, TIJ784S4DbgOwnState),
        VMSTATE_END_OF_LIST()
    },
};

static const Property dbg_own_properties[] = {
    DEFINE_PROP_UINT32("rsvd-mask", TIJ784S4DbgOwnState, rsvd_mask, 0),
};

static void dbg_own_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, dbg_own_reset);
    device_class_set_props(dc, dbg_own_properties);
    dc->vmsd = &vmstate_dbg_own;
    dc->desc = "TI J784S4 debug-unit ownership word (CLAIM/OWN)";
    dc->user_creatable = false;
}

static const TypeInfo dbg_own_types[] = {
    {
        .name = TYPE_TI_J784S4_DBG_OWN,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIJ784S4DbgOwnState),
        .instance_init = dbg_own_init,
        .class_init = dbg_own_class_init,
    },
};

DEFINE_TYPES(dbg_own_types)

/*
 * Ownership word i: 0-11 CPAC0 of AN_(4 + i / 3), DBG/AET/TRC_OWN;
 * 12-13 cluster AGR0/AGR1; 14-17 AN_4-7 AGR0. Reserved bits TI gives as
 * R/W: DBG_OWN 31:3 (and OWN, ignored), AET/TRC_OWN 31:3, none in
 * AGGREGATOR_OWN.
 */
static hwaddr ccdebug_own_base(unsigned i, uint32_t *rsvd)
{
    static const hwaddr cpac0_off[3] = { 0x18, 0x1004, 0x2004 };
    unsigned ncpac = 3 * TI_J784S4_C7X_NUM;

    if (i < ncpac) {
        *rsvd = 0xfffffff8;
        return J784S4_CC_AN_CPAC0_BASE + (i / 3) * 0x400000ULL +
               cpac0_off[i % 3];
    }
    *rsvd = 0;
    i -= ncpac;
    if (i < 2) {
        return J784S4_CC_AGR0_BASE + i * 0x40000ULL + 0x8;
    }
    return J784S4_CC_AN_AGR0_BASE + (i - 2) * 0x100000ULL + 0x8;
}

static hwaddr ccdebug_ctset_base(unsigned i)
{
    if (i == 0) {
        return J784S4_CC_CTSET_BASE;
    }
    if (i <= TI_J784S4_C7X_NUM) {
        return J784S4_CC_AN_CTSET_BASE + (i - 1) * 0x100000ULL;
    }
    return J784S4_CC_AN_CPAC0_BASE + (i - 1 - TI_J784S4_C7X_NUM) *
           0x400000ULL + J784S4_CC_CPAC0_CTSET_OFF;
}

void ti_j784s4_ccdebug_init(TIJ784S4State *s)
{
    for (unsigned i = 0; i < TI_J784S4_CC_CTSET_NUM; i++) {
        g_autofree char *name =
            i == 0 ? g_strdup("cc-ctset") :
            i <= TI_J784S4_C7X_NUM ? g_strdup_printf("cc-an%u-ctset", i + 3) :
            g_strdup_printf("cc-an%u-cpac0-ctset", i - TI_J784S4_C7X_NUM + 3);

        object_initialize_child(OBJECT(s), name, &s->cc_ctset[i],
                                TYPE_TI_K3_CTSET2);
    }
    for (unsigned i = 0; i < TI_J784S4_CC_OWN_NUM; i++) {
        g_autofree char *name = g_strdup_printf("cc-dbg-own[%u]", i);

        object_initialize_child(OBJECT(s), name, &s->cc_own[i],
                                TYPE_TI_J784S4_DBG_OWN);
    }
}

bool ti_j784s4_realize_ccdebug(TIJ784S4State *s, Error **errp)
{
    for (unsigned i = 0; i < TI_J784S4_CC_CTSET_NUM; i++) {
        SysBusDevice *sbd = SYS_BUS_DEVICE(&s->cc_ctset[i]);

        if (i > TI_J784S4_C7X_NUM &&
            !object_property_set_uint(OBJECT(sbd), "num-timers", 0, errp)) {
            return false;
        }
        if (!sysbus_realize(sbd, errp)) {
            return false;
        }
        memory_region_add_subregion(get_system_memory(),
                                    ccdebug_ctset_base(i),
                                    sysbus_mmio_get_region(sbd, 0));
    }
    for (unsigned i = 0; i < TI_J784S4_CC_OWN_NUM; i++) {
        SysBusDevice *sbd = SYS_BUS_DEVICE(&s->cc_own[i]);
        uint32_t rsvd;
        hwaddr base = ccdebug_own_base(i, &rsvd);

        if (!object_property_set_uint(OBJECT(sbd), "rsvd-mask", rsvd, errp) ||
            !sysbus_realize(sbd, errp)) {
            return false;
        }
        memory_region_add_subregion(get_system_memory(), base,
                                    sysbus_mmio_get_region(sbd, 0));
    }
    return true;
}
