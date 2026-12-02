/*
 * TI K3 DMPAC dense optical flow (DOF) engine: registers and HTS start
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Sources: TI's register workbook J784S4_Registers_Public_20250808, sheet
 * 86_DMPAC0_DOF_0 (regions DOFCORE MMR, 4 KB at 0x0F480000, and MMR_RAM,
 * 256 KB at 0x0F4C0000; TRM SPRUJ52E 2.1 memory map, 6.8 DMPAC); TI's PDK
 * pdk_j784s4_11_02_02_10: ti/csl/src/ip/dmpac/V0/cslr_dmpac.h
 * (CSL_dmpac_dofRegs: TREE[16] at 0x80 + 0x20 * t, DOFCSHIST[16] at
 * 0x300), ti/csl/soc/j784s4/src/cslr_intr_dmpac0_intd_0.h (DOF row done,
 * frame done, read error, write error, MP0 read status error on
 * DMPAC0_INTD_0 inputs 0-4), ti/drv/vhwa (the DOF driver). Only facts
 * are taken: offsets, resets, field bit ranges and access. The register
 * table is generated (ti-k3-dmpac-dof-regs.c.inc).
 *
 * Modelled:
 * - Every DOFCORE register at its offset with TI's reset; R/W fields
 *   stored, R fields and reserved bits ignore writes. PID reads TI's
 *   reset (read-only).
 * - Start: the "hts-start" input (the DMPAC HTS's start of a DOF frame).
 *   A rising edge while CR.DOF_EN_CFG is 1 sets STAT.DOFACT_STS (the
 *   engine is processing a frame), clears STAT.CURPAXADDRX/Y and latches
 *   the frame size from RES; while DOF_EN_CFG is 0 it is ignored.
 *   HW-VERIFY(dmpac): an HTS start with CR.DOF_EN_CFG = 0 does not start the engine, and writing DOF_EN_CFG = 0 during a frame ends it (DOFACT_STS reads 0); TI: sheet 86 CR says DOF_EN_CFG enables the engine and STAT DOFACT_STS says 1 means a frame is being processed, silent on both cases; check: on a board run the PDK vhwa DOF test, break after the HTS pipeline start, read 0x0F480008 bit 0 (1), write 0x0F480004 with bit 0 clear and read it again.
 * - Rows: each rising edge of the "hts-tstart" input while a frame runs
 *   processes one row of 2x2 paxels: STAT.CURPAXADDRY reads that row,
 *   CURPAXADDRX the row's last paxel, and DOF_ROW_DONE (intd 0) pulses.
 *   The frame has RES.HEIGHT_CFG / 2 rows of RES.WIDTH_CFG / 2 paxels
 *   (sizes outside TI's 32..2048 x 16..1024 are a guest error and are
 *   clamped to that range); with its last row DOF_FRAME_DONE (intd 1)
 *   pulses and DOFACT_STS reads 0. The paxel address keeps the last
 *   paxel until the next frame start.
 *   HW-VERIFY(dmpac): one DOF_ROW_DONE per row of 2x2 paxels (HEIGHT_CFG / 2 a frame), STAT.CURPAXADDRY = that row and CURPAXADDRX = WIDTH_CFG / 2 - 1 after it, DOF_FRAME_DONE and DOFACT_STS 0 with the last row, the address kept after the frame; TI: sheet 86 STAT gives the 2x2 paxel address fields (10 and 9 bits: 2048 / 2 and 1024 / 2), RES the size limits, the appendix the DOF_ROW_DONE and DOF_FRAME_DONE events, silent on the row unit, the event count and the address after a frame; check: on a board run TI's vhwa DOF test at 1280x720, count DOF_ROW_DONE in DMPAC0_INTD_0 (STATUS_REG_LEVEL_DMPAC_OUT_0_0 bit 0) per frame (360) and read 0x0F480008 after the frame (0x0009FECE: X 639, Y 359, DOFACT 0).
 * - DOFCSHIST at 0x300 (PDK overlay, and the sheet's instance address
 *   0F48 0300h); the sheet's offset column says 0x380.
 *   HW-VERIFY(dmpac): the confidence score histogram DOFCSHIST_0..15 is at 0x0F480300..0x0F48033C; TI: sheet 86 gives offset 380h + 4j but instance address 0F48 0300h, the PDK overlay (CSL_dmpac_dofRegs) 0x300; check: on a board after a DOF frame read 0x0F480300..0x0F48033C (non-zero bins summing to the pixel count) and 0x0F480380 (0).
 * - TREE_*_j: 16 decision trees of 8 registers at 0x80 + 0x20 * t (PDK
 *   overlay; the sheet gives no count or stride).
 * - The engine memories (MMR_RAM: PSE, SRB0-15, CSRAMGRD, CSRAMIIR,
 *   MFRAM0/1): read 0, writes ignored (the sheet: read-only data, reset 0).
 * - Interrupt outputs "intd" 0-4 to DMPAC0_INTD_0 inputs 0-4: row done
 *   and frame done as above; read error, write error and MP0 read status
 *   error are never raised (no SL2/VBUSM transfers are made).
 * Not modelled: the flow engine itself (TI's proprietary algorithm: no
 * flow vectors, confidence scores, histogram or PSA signature are
 * produced, so PSA_SIGNATURE reads FFFFFFFFh, DOFCSHIST 0), the paxel
 * address within a row, sparse output, its SL2/UTC data path and its
 * error detection. Without "hts-tstart" pulses (nothing in the SoC drives
 * them yet: the HTS model has no task-start outputs) a frame started
 * stays active until DOF_EN_CFG is cleared or the device is reset.
 * A system reset brings TI's reset values back (legacy reset).
 * Accesses are 32 bits wide.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/core/sysbus.h"
#include "hw/core/irq.h"
#include "hw/misc/ti-k3-dmpac-dof.h"
#include "migration/vmstate.h"

typedef struct {
    uint32_t off;
    uint32_t count;
    uint32_t stride;
    uint32_t reset;
    uint32_t wmask;
    const char *name;
} TIK3DofReg;

static const TIK3DofReg dof_regs[] = {
#include "ti-k3-dmpac-dof-regs.c.inc"
};

#define DOF_CR              0x004
#define DOF_CR_DOF_EN       (1u << 0)
#define DOF_STAT            0x008
#define DOF_STAT_DOFACT     (1u << 0)
#define DOF_RES             0x010

static const TIK3DofReg *dof_find(hwaddr addr)
{
    for (size_t i = 0; i < ARRAY_SIZE(dof_regs); i++) {
        const TIK3DofReg *r = &dof_regs[i];
        uint32_t span = r->count > 1 ? r->stride * r->count : 4;

        if (addr >= r->off && addr < r->off + span &&
            (r->count == 1 ? addr == r->off
                           : (addr - r->off) % r->stride == 0)) {
            return r;
        }
    }
    return NULL;
}

static uint64_t dof_mmr_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3DmpacDofState *s = opaque;

    if (!dof_find(addr)) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-k3-dmpac-dof: read of reserved offset 0x%03"
                      HWADDR_PRIx "\n", addr);
        return 0;
    }
    if (addr == DOF_STAT) {
        return s->regs[addr / 4] | (s->active ? DOF_STAT_DOFACT : 0);
    }
    return s->regs[addr / 4];
}

static void dof_mmr_write(void *opaque, hwaddr addr, uint64_t val,
                          unsigned size)
{
    TIK3DmpacDofState *s = opaque;
    const TIK3DofReg *r = dof_find(addr);

    if (!r) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-k3-dmpac-dof: write of reserved offset 0x%03"
                      HWADDR_PRIx "\n", addr);
        return;
    }
    s->regs[addr / 4] = (s->regs[addr / 4] & ~r->wmask) |
                        ((uint32_t)val & r->wmask);
    if (addr == DOF_CR && !(s->regs[addr / 4] & DOF_CR_DOF_EN)) {
        s->active = false;
    }
}

static const MemoryRegionOps dof_mmr_ops = {
    .read = dof_mmr_read,
    .write = dof_mmr_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

static uint64_t dof_ram_read(void *opaque, hwaddr addr, unsigned size)
{
    return 0;
}

static void dof_ram_write(void *opaque, hwaddr addr, uint64_t val,
                          unsigned size)
{
    qemu_log_mask(LOG_GUEST_ERROR,
                  "ti-k3-dmpac-dof: write to read-only engine memory 0x%05"
                  HWADDR_PRIx "\n", addr);
}

static const MemoryRegionOps dof_ram_ops = {
    .read = dof_ram_read,
    .write = dof_ram_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

/* Frame size from RES at the frame start; TI's limits 32..2048 x 16..1024. */
static void dof_latch_frame(TIK3DmpacDofState *s)
{
    uint32_t res = s->regs[DOF_RES / 4];
    uint32_t w = extract32(res, 0, 12);
    uint32_t h = extract32(res, 16, 11);

    if (w < 32 || w > 2048 || h < 16 || h > 1024) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-k3-dmpac-dof: frame size %ux%u outside "
                      "32..2048 x 16..1024\n", w, h);
    }
    w = MIN(MAX(w, 32), 2048);
    h = MIN(MAX(h, 16), 1024);
    s->cols = w / 2;
    s->rows = h / 2;
    s->rows_done = 0;
    s->regs[DOF_STAT / 4] = 0;
}

static void dof_hts_start(void *opaque, int n, int level)
{
    TIK3DmpacDofState *s = opaque;
    bool rising = level && !s->start_level;

    s->start_level = level;
    if (!rising) {
        return;
    }
    if (!(s->regs[DOF_CR / 4] & DOF_CR_DOF_EN)) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-k3-dmpac-dof: HTS start while CR.DOF_EN_CFG is 0\n");
        return;
    }
    s->active = true;
    dof_latch_frame(s);
}

static void dof_hts_tstart(void *opaque, int n, int level)
{
    TIK3DmpacDofState *s = opaque;
    bool rising = level && !s->tstart_level;
    uint32_t stat;

    s->tstart_level = level;
    if (!rising || !s->active) {
        return;
    }
    stat = deposit32(s->regs[DOF_STAT / 4], 1, 9, s->rows_done);
    s->regs[DOF_STAT / 4] = deposit32(stat, 10, 10, s->cols - 1);
    s->rows_done++;
    qemu_irq_pulse(s->intd[TI_K3_DMPAC_DOF_ROW_DONE]);
    if (s->rows_done >= s->rows) {
        s->active = false;
        qemu_irq_pulse(s->intd[TI_K3_DMPAC_DOF_FRAME_DONE]);
    }
}

static void dof_reset(DeviceState *dev)
{
    TIK3DmpacDofState *s = TI_K3_DMPAC_DOF(dev);

    memset(s->regs, 0, sizeof(s->regs));
    for (size_t i = 0; i < ARRAY_SIZE(dof_regs); i++) {
        const TIK3DofReg *r = &dof_regs[i];

        for (uint32_t j = 0; j < r->count; j++) {
            s->regs[(r->off + j * r->stride) / 4] = r->reset;
        }
    }
    s->active = false;
    s->start_level = false;
    s->tstart_level = false;
    s->rows = 0;
    s->cols = 0;
    s->rows_done = 0;
}

static void dof_init(Object *obj)
{
    TIK3DmpacDofState *s = TI_K3_DMPAC_DOF(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->mmr, obj, &dof_mmr_ops, s,
                          "ti-k3-dmpac-dof.mmr", TI_K3_DMPAC_DOF_MMR_SIZE);
    memory_region_init_io(&s->ram, obj, &dof_ram_ops, s,
                          "ti-k3-dmpac-dof.ram", TI_K3_DMPAC_DOF_RAM_SIZE);
    sysbus_init_mmio(sbd, &s->mmr);
    sysbus_init_mmio(sbd, &s->ram);
    qdev_init_gpio_in_named(DEVICE(obj), dof_hts_start, "hts-start", 1);
    qdev_init_gpio_in_named(DEVICE(obj), dof_hts_tstart, "hts-tstart", 1);
    qdev_init_gpio_out_named(DEVICE(obj), s->intd, "intd",
                             TI_K3_DMPAC_DOF_NINTD);
}

static const VMStateDescription vmstate_dof = {
    .name = TYPE_TI_K3_DMPAC_DOF,
    .version_id = 2,
    .minimum_version_id = 2,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, TIK3DmpacDofState,
                             TI_K3_DMPAC_DOF_NWORDS),
        VMSTATE_BOOL(active, TIK3DmpacDofState),
        VMSTATE_BOOL(start_level, TIK3DmpacDofState),
        VMSTATE_BOOL(tstart_level, TIK3DmpacDofState),
        VMSTATE_UINT32(rows, TIK3DmpacDofState),
        VMSTATE_UINT32(cols, TIK3DmpacDofState),
        VMSTATE_UINT32(rows_done, TIK3DmpacDofState),
        VMSTATE_END_OF_LIST()
    },
};

static void dof_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, dof_reset);
    dc->vmsd = &vmstate_dof;
    dc->desc = "TI K3 DMPAC dense optical flow engine (registers)";
}

static const TypeInfo dof_info = {
    .name = TYPE_TI_K3_DMPAC_DOF,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3DmpacDofState),
    .instance_init = dof_init,
    .class_init = dof_class_init,
};

static void dof_register_types(void)
{
    type_register_static(&dof_info);
}

type_init(dof_register_types)
