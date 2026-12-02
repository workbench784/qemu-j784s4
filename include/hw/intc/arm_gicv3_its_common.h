/*
 * ITS support for ARM GICv3
 *
 * Copyright (c) 2015 Samsung Electronics Co., Ltd.
 * Written by Pavel Fedin
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, see <http://www.gnu.org/licenses/>.
 */

#ifndef QEMU_ARM_GICV3_ITS_COMMON_H
#define QEMU_ARM_GICV3_ITS_COMMON_H

#include "hw/core/sysbus.h"
#include "hw/intc/arm_gicv3_common.h"
#include "qom/object.h"

#define TYPE_ARM_GICV3_ITS "arm-gicv3-its"

#define ITS_CONTROL_SIZE 0x10000
#define ITS_TRANS_SIZE   0x10000
#define ITS_SIZE         (ITS_CONTROL_SIZE + ITS_TRANS_SIZE)

#define GITS_CTLR        0x0
#define GITS_IIDR        0x4
#define GITS_TYPER       0x8
#define GITS_CBASER      0x80
#define GITS_CWRITER     0x88
#define GITS_CREADR      0x90
#define GITS_BASER       0x100

#define GITS_TRANSLATER  0x0040

typedef struct {
    bool indirect;
    uint16_t entry_sz;
    uint32_t page_sz;
    uint32_t num_entries;
    uint64_t base_addr;
} TableDesc;

typedef struct {
    uint32_t num_entries;
    uint64_t base_addr;
} CmdQDesc;

/*
 * HW-VERIFY(gic): the J784S4's GIC-500 has 64 LPI cache entries (and so 64 ITE cache entries), fully associative, least recently used out; TI: silent (Arm DDI 0516E chapter 1 "Configurable options": 16-1024, powers of two; the ITE cache has as many entries as the LPI cache); check: map 128 events of one DeviceID, write GITS_TRKCTLR bit 0, send events 0..N-1 round-robin through GITS_TRANSLATER twice and read GITS_TRKICR: the second round hits for N up to the cache size and misses (bits 15:0) above it
 */
#define ITS_GIC500_CACHE_ENTRIES 64

struct GICv3ITSState {
    SysBusDevice parent_obj;

    MemoryRegion iomem_main;
    MemoryRegion iomem_its_cntrl;
    MemoryRegion iomem_its_translation;

    GICv3State *gicv3;

    int dev_fd; /* kvm device fd if backed by kvm vgic support */
    uint64_t gits_translater_gpa;
    bool translater_gpa_known;

    /* Registers */
    uint32_t ctlr;
    uint32_t iidr;
    uint64_t typer;
    uint32_t trk[8];   /* GIC-500 GITS_TRK* (gic500-impdef) */
    /*
     * gic500-impdef: the GIC-500's ITE and LPI caches, as keys in
     * most-recently-used order, for the GITS_TRKICR/TRKLCR hit and miss
     * counts. Not migrated: a migrated ITS starts with empty caches.
     */
    uint64_t ite_cache[ITS_GIC500_CACHE_ENTRIES];
    uint64_t lpi_cache[ITS_GIC500_CACHE_ENTRIES];
    uint32_t ite_cache_used;
    uint32_t lpi_cache_used;
    uint64_t cbaser;
    uint64_t cwriter;
    uint64_t creadr;
    uint64_t baser[8];
    /*
     * gic500-impdef: the GIC-500's hardware collections (GITS_TYPER.HCC 9),
     * each as its memory collection-table entry would be
     */
    uint64_t hw_cte[16];

    TableDesc  dt;
    TableDesc  ct;
    TableDesc  vpet;
    CmdQDesc   cq;

    Error *migration_blocker;
};

typedef struct GICv3ITSState GICv3ITSState;

void gicv3_its_init_mmio(GICv3ITSState *s, const MemoryRegionOps *ops,
                   const MemoryRegionOps *tops);

/*
 * gic500-impdef only: a GITS_TRANSLATER write of @eventid for a DeviceID
 * wider than MemTxAttrs.requester_id's 16 bits (a SoC's address-encoded
 * translater window, e.g. the J784S4's GIC_TRANSLATER). Returns false if
 * the ITS is not a gic500-impdef one (nothing done). An unmapped
 * DeviceID or EventID is dropped as for a GITS_TRANSLATER write.
 */
bool gicv3_its_gic500_translate(GICv3ITSState *s, uint32_t devid,
                                uint32_t eventid);

/*
 * The ITS should call this when it is realized to add itself
 * to its GIC's list of connected ITSes.
 */
static inline void gicv3_add_its(GICv3State *s, DeviceState *its)
{
    g_ptr_array_add(s->itslist, its);
}

/*
 * The ITS can use this for operations that must be performed on
 * every ITS connected to the same GIC that it is
 */
static inline void gicv3_foreach_its(GICv3State *s, GFunc func, void *opaque)
{
    g_ptr_array_foreach(s->itslist, func, opaque);
}

#define TYPE_ARM_GICV3_ITS_COMMON "arm-gicv3-its-common"
typedef struct GICv3ITSCommonClass GICv3ITSCommonClass;
DECLARE_OBJ_CHECKERS(GICv3ITSState, GICv3ITSCommonClass,
                     ARM_GICV3_ITS_COMMON, TYPE_ARM_GICV3_ITS_COMMON)

struct GICv3ITSCommonClass {
    /*< private >*/
    SysBusDeviceClass parent_class;
    /*< public >*/

    int (*send_msi)(GICv3ITSState *s, uint32_t data, uint16_t devid);
    void (*pre_save)(GICv3ITSState *s);
    void (*post_load)(GICv3ITSState *s);
};

/**
 * its_class_name:
 *
 * Return the ITS class name to use depending on whether KVM acceleration
 * and KVM CAP_SIGNAL_MSI are supported
 *
 * Returns: class name to use
 */
const char *its_class_name(void);

#endif
