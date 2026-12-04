/*
 * TI K3 NAVSS Peripheral Virtualization Unit (PVU): the QOM device around
 * hw/misc/ti-k3-pvu-core.c (registers, TLB lookup, translation, faults
 * and gaskets; the sources and limits are listed there).
 *
 * MMIO regions (TRM SPRUJ52E Table 2-1; the SoC maps them):
 *   0  IO_PVUx_CFG_MMRS, 4 KB
 *   1  IO_PVUx_CFG_TLBIF_TLB, 256 KB (TLB j at j x 1000h)
 *   2  ALIAS64K_IO_PVUx_CFG_TLBIF_TLB, 4 MB (TLB j at j x 10000h)
 *   3  PVU0_SRC_TOG_CFG, 1 KB (PVU0 only: has-tog)
 *   4  PVU0_CFG_TOG_CFG, 1 KB (PVU0 only)
 * IRQs (levels): 0 EXP_INTR; 1 and 2 the SRC and CFG gaskets' error
 * outputs (PVU0 only).
 *
 * Accesses of 1 to 8 bytes; a narrow write changes only its byte lanes,
 * a 64-bit access is two 32-bit ones. While PVU0_CFG_TOG_CFG is in flush
 * mode, the MMRS and TLB windows answer with a bus error (the core's
 * HW-VERIFY); an access to the MMRS that an armed gasket times out (the
 * self-test, ti_k3_pvu_tog_timeout()) does too.
 *
 * The VPAC LDCs' reads (LDC0_M_MST) come here when their CBASS_AC_NONSAFE0
 * QoS map gives ATYPE 1 (ti-j784s4.c j784s4_ldc_read()), and the R5F
 * cores' accesses when theirs do (j784s4_r5_gate_rw()), and the MMCSD
 * hosts' DMA when their CBASS_HC2_0 / CBASS_RC0 port maps do
 * (j784s4_mmcsd_translate()). No other DMA
 * master of the model sends virtual (atype 1) transactions yet:
 * TI gives no virtID or atype source for a UDMA channel that a model
 * could follow (the channel's virtID comes from NAVSS0_DMA_VIRTID, sheets
 * 166/167, not modelled). A master reaches the PVU with
 * ti_k3_pvu_dma_rw(); qtests and debugging reach it with the "translate"
 * property:
 *   qom-set <pvu> translate "addr=0x10000000,virtid=0,len=4[,key=value...]"
 *   qom-get <pvu> probe-result
 * keys: addr, len, virtid, class (chanID bits 11:10), atype (default 1),
 * write, exec, priv, secure, pfable, privid, route; dma=1 also does the
 * access on the system address space (len 1, 2, 4 or 8; data=<value> for
 * a write). The answer:
 *   "<passed|translated|faulted> addr=0x.. atype=N secure=N tlb=N
 *    entry=N code=N logged=N[ memtx=N data=0x..]"
 * A probe is a real transaction: a fault is logged and raises EXP_INTR.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/bswap.h"
#include "qemu/cutils.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/ti-k3-pvu.h"
#include "migration/vmstate.h"
#include "system/address-spaces.h"

static inline unsigned pvu_shift(hwaddr addr)
{
    return (addr & 3) * 8;
}

static inline uint32_t pvu_lanes(unsigned size)
{
    return size >= 4 ? 0xffffffffu : (1u << (size * 8)) - 1;
}

static void pvu_set_irq(void *opaque, bool level)
{
    TIK3PvuState *s = opaque;

    qemu_set_irq(s->irq, level);
}

static void pvu_set_tog_irq(void *opaque, int tog, bool level)
{
    TIK3PvuState *s = opaque;

    qemu_set_irq(s->tog_irq[tog], level);
}

/* PVU0_CFG_TOG_CFG in flush mode: the configuration port is cut off */
static bool pvu_cfg_flushed(TIK3PvuState *s)
{
    return ti_k3_pvu_tog_flushing(&s->core, TI_K3_PVU_TOG_CFG);
}

/* ---------------------------------------------------------------- MMRS */

static MemTxResult pvu_mmrs_read(void *opaque, hwaddr addr, uint64_t *val,
                                 unsigned size, MemTxAttrs attrs)
{
    TIK3PvuState *s = opaque;

    if (ti_k3_pvu_tog_timeout(&s->core, s->mmrs.addr + addr, size, false) ||
        pvu_cfg_flushed(s)) {
        *val = 0;
        return MEMTX_ERROR;
    }
    *val = (ti_k3_pvu_mmrs_read(&s->core, addr & ~3u) >> pvu_shift(addr)) &
           pvu_lanes(size);
    return MEMTX_OK;
}

static MemTxResult pvu_mmrs_write(void *opaque, hwaddr addr, uint64_t val,
                                  unsigned size, MemTxAttrs attrs)
{
    TIK3PvuState *s = opaque;

    if (ti_k3_pvu_tog_timeout(&s->core, s->mmrs.addr + addr, size, true) ||
        pvu_cfg_flushed(s)) {
        return MEMTX_ERROR;
    }
    ti_k3_pvu_mmrs_write(&s->core, addr & ~3u,
                         (uint32_t)val << pvu_shift(addr),
                         pvu_lanes(size) << pvu_shift(addr));
    return MEMTX_OK;
}

static const MemoryRegionOps pvu_mmrs_ops = {
    .read_with_attrs = pvu_mmrs_read,
    .write_with_attrs = pvu_mmrs_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8 },
    .impl = { .min_access_size = 1, .max_access_size = 4 },
};

/* ---------------------------------------------------------------- TLBs */

static MemTxResult pvu_tlb_read(void *opaque, hwaddr addr, uint64_t *val,
                                unsigned size, MemTxAttrs attrs)
{
    TIK3PvuState *s = opaque;

    if (pvu_cfg_flushed(s)) {
        *val = 0;
        return MEMTX_ERROR;
    }
    *val = (ti_k3_pvu_tlb_read(&s->core, addr & ~3u) >> pvu_shift(addr)) &
           pvu_lanes(size);
    return MEMTX_OK;
}

static MemTxResult pvu_tlb_write(void *opaque, hwaddr addr, uint64_t val,
                                 unsigned size, MemTxAttrs attrs)
{
    TIK3PvuState *s = opaque;

    if (pvu_cfg_flushed(s)) {
        return MEMTX_ERROR;
    }
    ti_k3_pvu_tlb_write(&s->core, addr & ~3u,
                        (uint32_t)val << pvu_shift(addr),
                        pvu_lanes(size) << pvu_shift(addr));
    return MEMTX_OK;
}

static const MemoryRegionOps pvu_tlb_ops = {
    .read_with_attrs = pvu_tlb_read,
    .write_with_attrs = pvu_tlb_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8 },
    .impl = { .min_access_size = 1, .max_access_size = 4 },
};

/*
 * ALIAS64K: TLB j's 4 KB at j x 10000h; the rest of each 64 KB slot is
 * reserved (reads 0, writes are ignored).
 */
static bool pvu_tlb64k_off(hwaddr addr, uint32_t *off)
{
    uint32_t j = addr / 0x10000, o = addr % 0x10000;

    if (o >= TI_K3_PVU_TLB_STRIDE) {
        return false;
    }
    *off = j * TI_K3_PVU_TLB_STRIDE + o;
    return true;
}

static MemTxResult pvu_tlb64k_read(void *opaque, hwaddr addr, uint64_t *val,
                                   unsigned size, MemTxAttrs attrs)
{
    uint32_t off;

    if (!pvu_tlb64k_off(addr, &off)) {
        *val = 0;
        return pvu_cfg_flushed(opaque) ? MEMTX_ERROR : MEMTX_OK;
    }
    return pvu_tlb_read(opaque, off, val, size, attrs);
}

static MemTxResult pvu_tlb64k_write(void *opaque, hwaddr addr, uint64_t val,
                                    unsigned size, MemTxAttrs attrs)
{
    uint32_t off;

    if (!pvu_tlb64k_off(addr, &off)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-pvu: write of reserved "
                      "ALIAS64K TLB offset 0x%06" HWADDR_PRIx "\n", addr);
        return pvu_cfg_flushed(opaque) ? MEMTX_ERROR : MEMTX_OK;
    }
    return pvu_tlb_write(opaque, off, val, size, attrs);
}

static const MemoryRegionOps pvu_tlb64k_ops = {
    .read_with_attrs = pvu_tlb64k_read,
    .write_with_attrs = pvu_tlb64k_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8 },
    .impl = { .min_access_size = 1, .max_access_size = 4 },
};

/* ---------------------------------------------------------------- gaskets */

static uint64_t pvu_tog_read(TIK3PvuState *s, int tog, hwaddr addr,
                             unsigned size)
{
    return (ti_k3_pvu_tog_read(&s->core, tog, addr & ~3u) >>
            pvu_shift(addr)) & pvu_lanes(size);
}

static void pvu_tog_write(TIK3PvuState *s, int tog, hwaddr addr,
                          uint64_t val, unsigned size)
{
    ti_k3_pvu_tog_write(&s->core, tog, addr & ~3u,
                        (uint32_t)val << pvu_shift(addr),
                        pvu_lanes(size) << pvu_shift(addr));
}

static uint64_t pvu_src_tog_read(void *opaque, hwaddr addr, unsigned size)
{
    return pvu_tog_read(opaque, TI_K3_PVU_TOG_SRC, addr, size);
}

static void pvu_src_tog_write(void *opaque, hwaddr addr, uint64_t val,
                              unsigned size)
{
    pvu_tog_write(opaque, TI_K3_PVU_TOG_SRC, addr, val, size);
}

static uint64_t pvu_cfg_tog_read(void *opaque, hwaddr addr, unsigned size)
{
    return pvu_tog_read(opaque, TI_K3_PVU_TOG_CFG, addr, size);
}

static void pvu_cfg_tog_write(void *opaque, hwaddr addr, uint64_t val,
                              unsigned size)
{
    pvu_tog_write(opaque, TI_K3_PVU_TOG_CFG, addr, val, size);
}

static const MemoryRegionOps pvu_tog_ops[TI_K3_PVU_NUM_TOGS] = {
    [TI_K3_PVU_TOG_SRC] = {
        .read = pvu_src_tog_read,
        .write = pvu_src_tog_write,
        .endianness = DEVICE_LITTLE_ENDIAN,
        .valid = { .min_access_size = 1, .max_access_size = 8 },
        .impl = { .min_access_size = 1, .max_access_size = 4 },
    },
    [TI_K3_PVU_TOG_CFG] = {
        .read = pvu_cfg_tog_read,
        .write = pvu_cfg_tog_write,
        .endianness = DEVICE_LITTLE_ENDIAN,
        .valid = { .min_access_size = 1, .max_access_size = 8 },
        .impl = { .min_access_size = 1, .max_access_size = 4 },
    },
};

/* ---------------------------------------------------------------- DMA */

static MemTxResult pvu_dma_rw(TIK3PvuState *s, const TIK3PvuTxn *t,
                              void *buf, MemTxAttrs attrs, TIK3PvuResult *r)
{
    ti_k3_pvu_translate(&s->core, t, r);
    if (r->outcome == TI_K3_PVU_FAULTED) {
        if (!t->write) {
            memset(buf, 0, t->len);
        }
        return MEMTX_ERROR;
    }
    attrs.secure = r->secure;
    return address_space_rw(&address_space_memory, r->addr, attrs, buf,
                            t->len, t->write);
}

MemTxResult ti_k3_pvu_dma_rw(TIK3PvuState *s, const TIK3PvuTxn *t,
                             void *buf, MemTxAttrs attrs)
{
    TIK3PvuResult r;

    return pvu_dma_rw(s, t, buf, attrs, &r);
}

/* ---------------------------------------------------------------- probe */

static void pvu_set_translate(Object *obj, const char *value, Error **errp)
{
    static const char *const outcome[] = {
        [TI_K3_PVU_PASSED] = "passed",
        [TI_K3_PVU_TRANSLATED] = "translated",
        [TI_K3_PVU_FAULTED] = "faulted",
    };
    TIK3PvuState *s = TI_K3_PVU(obj);
    TIK3PvuTxn t = { .len = 4, .atype = 1 };
    TIK3PvuResult r;
    g_auto(GStrv) items = g_strsplit(value, ",", 0);
    bool dma = false;
    uint64_t data = 0;
    uint8_t buf[8] = { 0 };
    MemTxResult res = MEMTX_OK;

    for (int i = 0; items[i]; i++) {
        g_auto(GStrv) kv = g_strsplit(items[i], "=", 2);
        uint64_t v;

        if (!kv[0] || !kv[1] || qemu_strtou64(kv[1], NULL, 0, &v) < 0) {
            error_setg(errp, "ti-k3-pvu: bad translate item '%s'", items[i]);
            return;
        }
        if (g_str_equal(kv[0], "addr")) {
            t.addr = v;
        } else if (g_str_equal(kv[0], "len")) {
            t.len = v;
        } else if (g_str_equal(kv[0], "virtid")) {
            t.virtid = v;
        } else if (g_str_equal(kv[0], "class")) {
            t.chan_class = v & 3;
        } else if (g_str_equal(kv[0], "atype")) {
            t.atype = v;
        } else if (g_str_equal(kv[0], "write")) {
            t.write = v;
        } else if (g_str_equal(kv[0], "exec")) {
            t.exec = v;
        } else if (g_str_equal(kv[0], "priv")) {
            t.priv = v;
        } else if (g_str_equal(kv[0], "secure")) {
            t.secure = v;
        } else if (g_str_equal(kv[0], "pfable")) {
            t.pfable = v;
        } else if (g_str_equal(kv[0], "privid")) {
            t.priv_id = v;
        } else if (g_str_equal(kv[0], "route")) {
            t.route_id = v;
        } else if (g_str_equal(kv[0], "dma")) {
            dma = v;
        } else if (g_str_equal(kv[0], "data")) {
            data = v;
        } else {
            error_setg(errp, "ti-k3-pvu: unknown translate key '%s'", kv[0]);
            return;
        }
    }
    g_free(s->probe_result);
    s->probe_result = NULL;
    if (dma) {
        if (t.len != 1 && t.len != 2 && t.len != 4 && t.len != 8) {
            error_setg(errp, "ti-k3-pvu: a dma probe takes len 1, 2, 4 or 8");
            return;
        }
        if (t.write) {
            stq_le_p(buf, data);
        }
        res = pvu_dma_rw(s, &t, buf, (MemTxAttrs) { .secure = t.secure },
                         &r);
        if (!t.write) {
            data = ldq_le_p(buf);
        }
    } else {
        ti_k3_pvu_translate(&s->core, &t, &r);
    }
    s->probe_result = g_strdup_printf("%s addr=0x%" PRIx64 " atype=%u "
                                      "secure=%u tlb=%d entry=%d code=%u "
                                      "logged=%u",
                                      outcome[r.outcome], r.addr, r.atype,
                                      r.secure, r.tlb, r.entry, r.code,
                                      r.logged);
    if (dma) {
        char *p = s->probe_result;

        s->probe_result = g_strdup_printf("%s memtx=%u data=0x%" PRIx64, p,
                                          res, data);
        g_free(p);
    }
}

static char *pvu_get_probe_result(Object *obj, Error **errp)
{
    TIK3PvuState *s = TI_K3_PVU(obj);

    return g_strdup(s->probe_result ? s->probe_result : "");
}

/* ---------------------------------------------------------------- QOM */

static void ti_k3_pvu_reset_hold(Object *obj, ResetType type)
{
    TIK3PvuState *s = TI_K3_PVU(obj);

    ti_k3_pvu_core_reset(&s->core);
}

static void ti_k3_pvu_init(Object *obj)
{
    TIK3PvuState *s = TI_K3_PVU(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->mmrs, obj, &pvu_mmrs_ops, s, "ti-k3-pvu.mmrs",
                          TI_K3_PVU_MMRS_SIZE);
    memory_region_init_io(&s->tlb, obj, &pvu_tlb_ops, s, "ti-k3-pvu.tlb",
                          TI_K3_PVU_TLB_SIZE);
    memory_region_init_io(&s->tlb64k, obj, &pvu_tlb64k_ops, s,
                          "ti-k3-pvu.tlb64k", TI_K3_PVU_TLB64K_SIZE);
    memory_region_init_io(&s->tog[TI_K3_PVU_TOG_SRC], obj,
                          &pvu_tog_ops[TI_K3_PVU_TOG_SRC], s,
                          "ti-k3-pvu.src-tog", TI_K3_PVU_TOG_SIZE);
    memory_region_init_io(&s->tog[TI_K3_PVU_TOG_CFG], obj,
                          &pvu_tog_ops[TI_K3_PVU_TOG_CFG], s,
                          "ti-k3-pvu.cfg-tog", TI_K3_PVU_TOG_SIZE);
    sysbus_init_mmio(sbd, &s->mmrs);
    sysbus_init_mmio(sbd, &s->tlb);
    sysbus_init_mmio(sbd, &s->tlb64k);
    sysbus_init_mmio(sbd, &s->tog[TI_K3_PVU_TOG_SRC]);
    sysbus_init_mmio(sbd, &s->tog[TI_K3_PVU_TOG_CFG]);
    sysbus_init_irq(sbd, &s->irq);
    sysbus_init_irq(sbd, &s->tog_irq[TI_K3_PVU_TOG_SRC]);
    sysbus_init_irq(sbd, &s->tog_irq[TI_K3_PVU_TOG_CFG]);
}

static void ti_k3_pvu_realize(DeviceState *dev, Error **errp)
{
    TIK3PvuState *s = TI_K3_PVU(dev);

    s->core.set_irq = pvu_set_irq;
    s->core.set_tog_irq = pvu_set_tog_irq;
    s->core.opaque = s;
}

static void ti_k3_pvu_finalize(Object *obj)
{
    TIK3PvuState *s = TI_K3_PVU(obj);

    g_free(s->probe_result);
}

static const VMStateDescription vmstate_ti_k3_pvu = {
    .name = TYPE_TI_K3_PVU,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(core.mmrs, TIK3PvuState, TI_K3_PVU_MMRS_WORDS),
        VMSTATE_UINT32_ARRAY(core.chain, TIK3PvuState, TI_K3_PVU_NUM_TLBS),
        VMSTATE_UINT32_2DARRAY(core.entry, TIK3PvuState, TI_K3_PVU_NUM_TLBS,
                               TI_K3_PVU_NUM_ENTRIES * 8),
        VMSTATE_UINT32_2DARRAY(core.tog, TIK3PvuState, TI_K3_PVU_NUM_TOGS,
                               TI_K3_PVU_TOG_WORDS),
        VMSTATE_BOOL(core.irq_level, TIK3PvuState),
        VMSTATE_BOOL_ARRAY(core.tog_level, TIK3PvuState, TI_K3_PVU_NUM_TOGS),
        VMSTATE_END_OF_LIST()
    },
};

static const Property ti_k3_pvu_properties[] = {
    /* HEADER0.SRC_ID: Table 5-85 gives 16 for PVU0, 17 for PVU1 */
    DEFINE_PROP_UINT8("src-id", TIK3PvuState, core.src_id, 16),
    /* PVU0's two timeout gaskets (regions 3 and 4) */
    DEFINE_PROP_BOOL("has-tog", TIK3PvuState, core.has_tog, false),
};

static void ti_k3_pvu_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = ti_k3_pvu_realize;
    dc->vmsd = &vmstate_ti_k3_pvu;
    dc->desc = "TI K3 NAVSS peripheral virtualization unit";
    rc->phases.hold = ti_k3_pvu_reset_hold;
    device_class_set_props(dc, ti_k3_pvu_properties);
    object_class_property_add_str(klass, "translate", NULL,
                                  pvu_set_translate);
    object_class_property_add_str(klass, "probe-result",
                                  pvu_get_probe_result, NULL);
}

static const TypeInfo ti_k3_pvu_types[] = {
    {
        .name = TYPE_TI_K3_PVU,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3PvuState),
        .instance_init = ti_k3_pvu_init,
        .instance_finalize = ti_k3_pvu_finalize,
        .class_init = ti_k3_pvu_class_init,
    },
};

DEFINE_TYPES(ti_k3_pvu_types)
