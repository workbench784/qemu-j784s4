/*
 * TI K3 NAVSS register blocks around the UDMAP: the PSI-L configuration
 * proxy (PSILCFG)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Sources: TI's register workbook J784S4_Registers_Public_20250808,
 * sheets 194/195 (MCU_NAVSS0_PSILCFG_0, NAVSS0_PSILCFG_0); TRM SPRUJ52E
 * §10.3 (PDMA).
 * The PSI-L subsystem MMRs (PSILSS, sheets 196/197) are their own model,
 * hw/dma/ti-k3-psilss.c. The PDMAs' own register windows (PDMA5-7_REGS at
 * 0x027E0000 + n * 0x1000, sheet 218: their ECC aggregators) are
 * ti-k3-ecc-aggr instances (hw/misc/ti-k3-safety.c; hw/arm/ti-j784s4.c
 * ti_j784s4_pdma_ecc()).
 *
 * A stub, every register with TI's reset and access:
 *
 * - PSILCFG: REVISION read-only, PSIL_TO stored. A CMDA write with
 *   PROXY_BUSY set runs one configuration transaction on the PSI-L thread
 *   PROXY_THREAD_ID at the word CMDB.PROXY_ADDRESS at once, so BUSY reads
 *   0 (done) as a poll expects: a write (PROXY_DIR 0) writes WDATA under
 *   the byte enables to the thread's register, a read (PROXY_DIR 1) gives
 *   it in RDATA, both through the linked UDMAP (psilcfg_run(): pairing,
 *   enables, an endpoint's own registers take effect). A thread no PSI-L
 *   endpoint of either NAVSS answers (no UDMAP channel thread and no
 *   registered endpoint) times out: PROXY_TOUT and PSIL_TO.TOUT set.
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/dma/ti-k3-udmap.h"
#include "migration/vmstate.h"

/* PSILCFG proxy */

#define TYPE_TI_K3_PSILCFG "ti-k3-psilcfg"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3PsilcfgState, TI_K3_PSILCFG)

#define PSILCFG_SIZE        0x200
#define PSILCFG_REVISION    0x000
#define PSILCFG_PSIL_TO     0x010
#define PSILCFG_CMDA        0x100
#define PSILCFG_CMDB        0x104
#define PSILCFG_WDATA       0x108
#define PSILCFG_RDATA       0x140
#define CMDA_BUSY           (1U << 31)
#define CMDA_DIR_READ       (1U << 30)
#define CMDA_TOUT           (1U << 29)
#define PSILCFG_WORDS       64

typedef struct TIK3PsilcfgWord {
    uint16_t thread;
    uint16_t addr;
    uint32_t val;
} TIK3PsilcfgWord;

struct TIK3PsilcfgState {
    SysBusDevice parent_obj;
    MemoryRegion mr;
    uint32_t revision;
    TIK3UdmapState *udmap;
    uint32_t psil_to;
    uint32_t cmda;
    uint32_t cmdb;
    uint32_t wdata;
    uint32_t rdata;
    uint32_t num_words;
    TIK3PsilcfgWord words[PSILCFG_WORDS];
    bool logged;
};

/*
 * A configuration transaction (TRM SPRUJ52E 10.2.8.2.2.4): the addressed
 * thread's register is read or written through the UDMAP, which holds the
 * threads of its NAVSS (its own channels' and every registered endpoint's:
 * ti_k3_udmap_psil_cfg_read/write()) and passes on to the other NAVSS's
 * what it does not hold, so a write takes effect (pairing, enables, an
 * endpoint's own registers). A thread nobody answers for ends
 * the transaction with PROXY_TOUT and PSIL_TO.TOUT. The @words table of
 * the first version is kept for migration only.
 */
static void psilcfg_run(TIK3PsilcfgState *s)
{
    uint16_t thread = s->cmda & 0xffff, addr = s->cmdb & 0xffff;
    bool read = s->cmda & CMDA_DIR_READ;
    uint32_t mask = 0, cur = 0;
    bool ok;

    s->cmda &= ~CMDA_BUSY;
    for (int b = 0; b < 4; b++) {
        if (s->cmdb & (1U << (28 + b))) {
            mask |= 0xffU << (8 * b);
        }
    }
    /* byte enables: ti_k3_udmap_psil_cfg_write_be() */
    ok = s->udmap && (read ?
         ti_k3_udmap_psil_cfg_read(s->udmap, thread, addr, &cur) :
         ti_k3_udmap_psil_cfg_write_be(s->udmap, thread, addr, s->wdata,
                                       mask));
    if (!ok) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-psilcfg: %s of thread 0x%04x "
                      "word 0x%x: no endpoint, timeout\n",
                      read ? "read" : "write", thread, addr);
        s->cmda |= CMDA_TOUT;
        s->psil_to |= 1U << 31;
        return;
    }
    if (read) {
        s->rdata = cur;
    }
}

static uint64_t psilcfg_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3PsilcfgState *s = opaque;

    switch (addr) {
    case PSILCFG_REVISION:
        return s->revision;
    case PSILCFG_PSIL_TO:
        return s->psil_to;
    case PSILCFG_CMDA:
        return s->cmda;
    case PSILCFG_CMDB:
        return s->cmdb;
    case PSILCFG_WDATA:
        return s->wdata;
    case PSILCFG_RDATA:
        return s->rdata;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-psilcfg: read of reserved 0x%"
                  HWADDR_PRIx "\n", addr);
    return 0;
}

static void psilcfg_write(void *opaque, hwaddr addr, uint64_t v,
                          unsigned size)
{
    TIK3PsilcfgState *s = opaque;

    switch (addr) {
    case PSILCFG_PSIL_TO:
        s->psil_to = v & 0x8000ffff;            /* TOUT, TOUT_CNT */
        return;
    case PSILCFG_CMDA:
        s->cmda = v & 0xe000ffff;   /* BUSY, DIR, TOUT, PROXY_THREAD_ID */
        if (s->cmda & CMDA_BUSY) {
            psilcfg_run(s);
        }
        return;
    case PSILCFG_CMDB:
        s->cmdb = v & 0xf000ffff;               /* PROXY_BYTEN, ADDRESS */
        return;
    case PSILCFG_WDATA:
        s->wdata = v;
        return;
    case PSILCFG_RDATA:
        s->rdata = v;                           /* R/W per the sheet */
        return;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-psilcfg: write of 0x%" PRIx64
                  " to read-only or reserved 0x%" HWADDR_PRIx "\n", v, addr);
}

static const MemoryRegionOps psilcfg_ops = {
    .read = psilcfg_read,
    .write = psilcfg_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static void psilcfg_reset_hold(Object *obj, ResetType type)
{
    TIK3PsilcfgState *s = TI_K3_PSILCFG(obj);

    s->psil_to = 0x400;
    s->cmda = s->cmdb = s->wdata = s->rdata = 0;
    s->num_words = 0;
    memset(s->words, 0, sizeof(s->words));
}

static void psilcfg_init(Object *obj)
{
    TIK3PsilcfgState *s = TI_K3_PSILCFG(obj);

    memory_region_init_io(&s->mr, obj, &psilcfg_ops, s, "ti-k3-psilcfg",
                          PSILCFG_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->mr);
}

static const VMStateDescription vmstate_psilcfg_word = {
    .name = "ti-k3-psilcfg/word",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT16(thread, TIK3PsilcfgWord),
        VMSTATE_UINT16(addr, TIK3PsilcfgWord),
        VMSTATE_UINT32(val, TIK3PsilcfgWord),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_psilcfg = {
    .name = TYPE_TI_K3_PSILCFG,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(psil_to, TIK3PsilcfgState),
        VMSTATE_UINT32(cmda, TIK3PsilcfgState),
        VMSTATE_UINT32(cmdb, TIK3PsilcfgState),
        VMSTATE_UINT32(wdata, TIK3PsilcfgState),
        VMSTATE_UINT32(rdata, TIK3PsilcfgState),
        VMSTATE_UINT32(num_words, TIK3PsilcfgState),
        VMSTATE_STRUCT_ARRAY(words, TIK3PsilcfgState, PSILCFG_WORDS, 1,
                             vmstate_psilcfg_word, TIK3PsilcfgWord),
        VMSTATE_END_OF_LIST()
    },
};

static const Property psilcfg_props[] = {
    DEFINE_PROP_UINT32("revision", TIK3PsilcfgState, revision, 0x66c00100),
    DEFINE_PROP_LINK("udmap", TIK3PsilcfgState, udmap, TYPE_TI_K3_UDMAP,
                     TIK3UdmapState *),
};

static void psilcfg_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->vmsd = &vmstate_psilcfg;
    device_class_set_props(dc, psilcfg_props);
    RESETTABLE_CLASS(klass)->phases.hold = psilcfg_reset_hold;
}

static const TypeInfo ti_k3_navss_regs_types[] = {
    {
        .name = TYPE_TI_K3_PSILCFG,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3PsilcfgState),
        .instance_init = psilcfg_init,
        .class_init = psilcfg_class_init,
    },
};

DEFINE_TYPES(ti_k3_navss_regs_types)
