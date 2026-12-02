/*
 * TI K3 VBUSM bandwidth/transaction limiter, write or read (register file)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Sources: TI's register workbook J784S4_Registers_Public_20250808, sheets
 * 26_cnm_wave521cl_main_0_pri_m_v and 27_cnm_wave521cl_main_1_pri_m_v
 * (23 registers each, the same layout; the C table ti-k3-bwlim-regs.c.inc
 * is generated). The TRM
 * (SPRUJ52E) has no text for these limiters: the behaviour below is the
 * sheets' field descriptions. Only facts are taken: offsets, resets, field
 * bit ranges and access. Instances on J784S4: CODEC0's write limiter at
 * 0x48001000, CODEC1's at 0x4800F000 (TRM Table 2-1, 4 KB each).
 *
 * Read limiters (property "read"): sheet 133_Igpu_main_0_m0_vbusm_r_asyn
 * gives the same 23 registers with RD_ names 0x100 lower: RD_BW_* at
 * 0x100-0x138, RD_TXN* at 0x300-0x33C, PID and CTRL where they are; every
 * field, access and reset is the write sheets' (compared field by field).
 * The model keeps the write layout inside and moves a read limiter's
 * offsets by 0x100; the write offsets 0x200-0x23C and 0x400-0x43C are
 * reserved in a read limiter. Instances: CODEC0's read limiter at
 * 0x48000000, CODEC1's at 0x4800E000 (TRM map regions; no sheet).
 *
 * Modelled:
 * - Every register at its offset with TI's reset and TI's R/W bits;
 *   read-only and reserved bits read their reset and ignore writes.
 * - WR_BW_STATS / WR_TXN_STATS: WINDOW (31:16) written 0 becomes 1024
 *   (0x400); CLR (bit 8) is write-only, reads 0, and zeroes the block's
 *   counters and its OVERFLOW bit; EN (bit 0) starts and stops the block's
 *   statistics windows.
 * - WR_TXN LIMIT (15:0) written 0 becomes 64 (0x40).
 * - Statistics windows: a window is WINDOW cycles of the interface clock
 *   (property "clock-frequency", QEMU virtual time). While EN is set
 *   WR_BW_WINDOWS_CNT / WR_TXN_WINDOWS_CNT count the windows elapsed since
 *   collection began.
 *   HW-VERIFY(bwlim): the limiter's interface clock is 250 MHz; TI: silent (TRM 5.5.36.2 points to the clock tables, which do not name the limiter); check: on a board set WR_BW_STATS to 0x04000001 (window 1024, EN), wait 1 s, read WR_BW_WINDOWS_CNT (250 MHz gives about 244140).
 *   HW-VERIFY(bwlim): clearing EN drops the window in progress and setting it starts a new one; a WINDOW write while EN restarts the window in progress; TI: silent; check: on a board time WR_BW_WINDOWS_CNT across EN 0/1 toggles.
 * - No traffic flows through the model (the codec's DMA is not modelled),
 *   so the bytes per window and the outstanding write transactions are 0.
 *   From that: WR_BW_STATS_CIR, _PIR, WR_BW_THRSHLD_CNT (bytes greater
 *   than the threshold), WR_BYTES_MAX, WR_TXN_LIMIT_CNT and _TOTAL (the
 *   limit is at least 1), WR_TXN_MAX, WR_BW_INFO and WR_TXN_INFO stay 0;
 *   WR_TXN_THRESHOLD_CNT (windows with outstanding transactions greater
 *   than or equal to the threshold) and WR_TXN_THRESHOLD_TOTAL (cycles of
 *   the same) count while the effective threshold is 0. The effective
 *   threshold is WR_TXN_STATS_THRSHLD saturated at WR_TXN LIMIT (TI); the
 *   register reads back what was written.
 *   HW-VERIFY(bwlim): a threshold of 0 counts every window and every cycle (0 outstanding >= 0); TI: sheet 26 WR_TXN_THRESHOLD_CNT/_TOTAL count at or above the threshold; check: on a board with the codec idle set WR_TXN_STATS_THRSHLD 0, WR_TXN_STATS 0x04000001, read WR_TXN_THRESHOLD_CNT = WR_TXN_WINDOWS_CNT.
 *   HW-VERIFY(bwlim): WR_TXN_STATS_THRSHLD reads back the value written, not the saturated one; TI: sheet 26 says the threshold saturates at the limit, not what reads back; check: on a board write 0x100 to +0x424 and read it with WR_TXN LIMIT 0x40.
 * - OVERFLOW (bit 9 of the STATS register): set when one of the block's
 *   32-bit counters wraps; the counter wraps to 0 and counts on.
 *   HW-VERIFY(bwlim): a counter wraps (does not saturate) and sets OVERFLOW; TI: sheet 26 "Statistics overflow error" only; check: not practical on a board (2^32 windows).
 * Not modelled: the rate limiting itself (CTRL enables, CIR, PIR, burst
 * offset, the region filter, the three-colour marker) and the outstanding
 * transaction limit: QEMU's accesses complete at once and nothing is
 * throttled; those registers store their R/W bits.
 * A system reset brings TI's reset values back (legacy reset). Accesses
 * are 32-bit; other sizes are rejected by the bus. Offsets TI does not
 * name read 0 and ignore writes (guest error logged).
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qemu/host-utils.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/ti-k3-bwlim.h"
#include "migration/vmstate.h"
#include "trace.h"

typedef struct BwlimReg {
    uint16_t off;
    uint32_t reset;
    uint32_t rw;
    uint32_t wo;
} BwlimReg;

static const BwlimReg bwlim_regs[] = {
#include "ti-k3-bwlim-regs.c.inc"
};

enum {
    R_BW_STATS          = 0x220 / 4,
    R_BW_STATS_THRSHLD  = 0x224 / 4,
    R_BW_WINDOWS_CNT    = 0x228 / 4,
    R_BW_STATS_CIR      = 0x22c / 4,
    R_BW_BYTES_MAX      = 0x238 / 4,
    R_TXN               = 0x400 / 4,
    R_TXN_STATS         = 0x420 / 4,
    R_TXN_STATS_THRSHLD = 0x424 / 4,
    R_TXN_WINDOWS_CNT   = 0x428 / 4,
    R_TXN_LIMIT_CNT     = 0x42c / 4,
    R_TXN_THRESHOLD_CNT = 0x430 / 4,
    R_TXN_THRESHOLD_TOT = 0x438 / 4,
    R_TXN_MAX           = 0x43c / 4,
};

#define STATS_EN            (1u << 0)
#define STATS_CLR           (1u << 8)
#define STATS_OVERFLOW      (1u << 9)
#define STATS_WINDOW_SH     16
#define STATS_WINDOW_RESET  0x400u
#define TXN_LIMIT_RESET     0x40u

enum { BLK_BW, BLK_TXN };

/* The STATS register and the counters of each block (first, last). */
static const struct {
    unsigned stats, first, last;
} bwlim_blk[2] = {
    [BLK_BW]  = { R_BW_STATS,  R_BW_WINDOWS_CNT,  R_BW_BYTES_MAX },
    [BLK_TXN] = { R_TXN_STATS, R_TXN_WINDOWS_CNT, R_TXN_MAX },
};

static const BwlimReg *bwlim_find(unsigned idx)
{
    for (int i = 0; i < ARRAY_SIZE(bwlim_regs); i++) {
        if (bwlim_regs[i].off == idx * 4) {
            return &bwlim_regs[i];
        }
    }
    return NULL;
}

static uint64_t bwlim_now_cycle(TIK3BwlimState *s)
{
    return muldiv64(qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL), s->clock_hz,
                    NANOSECONDS_PER_SECOND);
}

static void bwlim_add(TIK3BwlimState *s, int b, unsigned idx, uint64_t n)
{
    uint64_t v = (uint64_t)s->regs[idx] + n;

    if (v > UINT32_MAX) {
        s->regs[bwlim_blk[b].stats] |= STATS_OVERFLOW;
    }
    s->regs[idx] = (uint32_t)v;
}

/* The threshold condition: outstanding (0, no traffic) >= threshold. */
static bool bwlim_txn_thr_cond(TIK3BwlimState *s)
{
    uint32_t thr = MIN(s->regs[R_TXN_STATS_THRSHLD], s->regs[R_TXN]);

    return thr == 0;
}

/* Bring block @b's counters up to now. */
static void bwlim_fold(TIK3BwlimState *s, int b)
{
    TIK3BwlimStats *st = &s->stats[b];
    uint32_t stats = s->regs[bwlim_blk[b].stats];
    uint64_t window = stats >> STATS_WINDOW_SH;
    uint64_t now = bwlim_now_cycle(s);
    uint64_t delta, nwin;
    bool cond;

    if (!(stats & STATS_EN)) {
        st->last_cycle = now;
        return;
    }
    delta = now - st->last_cycle;
    st->last_cycle = now;
    if (!delta) {
        return;
    }
    cond = b == BLK_TXN && bwlim_txn_thr_cond(s);
    st->win_cycles += delta;
    nwin = st->win_cycles / window;
    st->win_cycles %= window;
    if (nwin) {
        bwlim_add(s, b, bwlim_blk[b].first, nwin);
    }
    if (b != BLK_TXN) {
        return;
    }
    if (cond) {
        bwlim_add(s, b, R_TXN_THRESHOLD_TOT, delta);
        /* every window that ended here, and the one in progress, saw it */
        if (nwin) {
            bwlim_add(s, b, R_TXN_THRESHOLD_CNT, nwin);
        }
        st->thr_hit = st->win_cycles != 0;
    } else {
        if (nwin) {
            if (st->thr_hit) {
                bwlim_add(s, b, R_TXN_THRESHOLD_CNT, 1);
            }
            st->thr_hit = false;
        }
    }
}

static void bwlim_restart(TIK3BwlimState *s, int b)
{
    s->stats[b].last_cycle = bwlim_now_cycle(s);
    s->stats[b].win_cycles = 0;
    s->stats[b].thr_hit = false;
}

static void bwlim_clear(TIK3BwlimState *s, int b)
{
    for (unsigned i = bwlim_blk[b].first; i <= bwlim_blk[b].last; i++) {
        s->regs[i] = 0;
    }
    s->regs[bwlim_blk[b].stats] &= ~STATS_OVERFLOW;
    bwlim_restart(s, b);
}

static int bwlim_block_of(unsigned idx)
{
    for (int b = 0; b < 2; b++) {
        if (idx == bwlim_blk[b].stats ||
            (idx >= bwlim_blk[b].first && idx <= bwlim_blk[b].last)) {
            return b;
        }
    }
    return -1;
}

/*
 * The write-layout offset of @addr: a read limiter's RD_BW_* (0x100) and
 * RD_TXN* (0x300) blocks sit 0x100 below the WR_ ones; its 0x200 and 0x400
 * blocks are reserved. Returns TI_K3_BWLIM_SIZE (reserved) for those.
 */
static hwaddr bwlim_xlate(TIK3BwlimState *s, hwaddr addr)
{
    if (!s->is_read || addr < 0x100) {
        return addr;
    }
    if (addr < 0x200 || (addr >= 0x300 && addr < 0x400)) {
        return addr + 0x100;
    }
    return TI_K3_BWLIM_SIZE;
}

static uint64_t bwlim_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3BwlimState *s = opaque;
    hwaddr woff = bwlim_xlate(s, addr);
    unsigned idx = woff / 4;
    int b;

    if (woff >= TI_K3_BWLIM_NREGS * 4 || !bwlim_find(idx)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: read of reserved offset 0x%"
                      HWADDR_PRIx "\n", TYPE_TI_K3_BWLIM, addr);
        return 0;
    }
    b = bwlim_block_of(idx);
    if (b >= 0) {
        bwlim_fold(s, b);
    }
    trace_ti_k3_bwlim_read(addr, s->regs[idx]);
    return s->regs[idx];
}

static void bwlim_write(void *opaque, hwaddr addr, uint64_t val64,
                        unsigned size)
{
    TIK3BwlimState *s = opaque;
    hwaddr woff = bwlim_xlate(s, addr);
    unsigned idx = woff / 4;
    uint32_t val = val64;
    const BwlimReg *r;
    uint32_t old;

    trace_ti_k3_bwlim_write(addr, val);
    r = woff < TI_K3_BWLIM_NREGS * 4 ? bwlim_find(idx) : NULL;
    if (!r) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write to reserved offset 0x%"
                      HWADDR_PRIx "\n", TYPE_TI_K3_BWLIM, addr);
        return;
    }
    switch (idx) {
    case R_BW_STATS:
    case R_TXN_STATS: {
        int b = idx == R_BW_STATS ? BLK_BW : BLK_TXN;

        bwlim_fold(s, b);
        old = s->regs[idx];
        s->regs[idx] = (old & ~r->rw) | (val & r->rw);
        if (!(s->regs[idx] >> STATS_WINDOW_SH)) {
            s->regs[idx] |= STATS_WINDOW_RESET << STATS_WINDOW_SH;
        }
        if (val & STATS_CLR) {
            bwlim_clear(s, b);
        } else if ((old ^ s->regs[idx]) & (STATS_EN | 0xffff0000u)) {
            /* EN toggled or WINDOW changed: a new window */
            bwlim_restart(s, b);
        }
        return;
    }
    case R_TXN:
    case R_TXN_STATS_THRSHLD:
        bwlim_fold(s, BLK_TXN);
        s->regs[idx] = (s->regs[idx] & ~r->rw) | (val & r->rw);
        if (idx == R_TXN && !s->regs[idx]) {
            s->regs[idx] = TXN_LIMIT_RESET;
        }
        return;
    default:
        s->regs[idx] = (s->regs[idx] & ~r->rw) | (val & r->rw);
        return;
    }
}

static const MemoryRegionOps bwlim_ops = {
    .read = bwlim_read,
    .write = bwlim_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

static void bwlim_reset(DeviceState *dev)
{
    TIK3BwlimState *s = TI_K3_BWLIM(dev);

    memset(s->regs, 0, sizeof(s->regs));
    for (int i = 0; i < ARRAY_SIZE(bwlim_regs); i++) {
        s->regs[bwlim_regs[i].off / 4] = bwlim_regs[i].reset;
    }
    bwlim_restart(s, BLK_BW);
    bwlim_restart(s, BLK_TXN);
}

static void bwlim_init(Object *obj)
{
    TIK3BwlimState *s = TI_K3_BWLIM(obj);

    memory_region_init_io(&s->iomem, obj, &bwlim_ops, s, TYPE_TI_K3_BWLIM,
                          TI_K3_BWLIM_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
}

static void bwlim_realize(DeviceState *dev, Error **errp)
{
    TIK3BwlimState *s = TI_K3_BWLIM(dev);

    if (!s->clock_hz) {
        error_setg(errp, "%s: clock-frequency must not be 0",
                   TYPE_TI_K3_BWLIM);
        return;
    }
}

static const VMStateDescription vmstate_bwlim_stats = {
    .name = "ti-k3-bwlim/stats",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT64(last_cycle, TIK3BwlimStats),
        VMSTATE_UINT64(win_cycles, TIK3BwlimStats),
        VMSTATE_BOOL(thr_hit, TIK3BwlimStats),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_bwlim = {
    .name = TYPE_TI_K3_BWLIM,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, TIK3BwlimState, TI_K3_BWLIM_NREGS),
        VMSTATE_STRUCT_ARRAY(stats, TIK3BwlimState, 2, 1,
                             vmstate_bwlim_stats, TIK3BwlimStats),
        VMSTATE_END_OF_LIST()
    },
};

static const Property bwlim_props[] = {
    DEFINE_PROP_UINT64("clock-frequency", TIK3BwlimState, clock_hz,
                       250000000),
    DEFINE_PROP_BOOL("read", TIK3BwlimState, is_read, false),
};

static void bwlim_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = bwlim_realize;
    device_class_set_legacy_reset(dc, bwlim_reset);
    dc->vmsd = &vmstate_bwlim;
    device_class_set_props(dc, bwlim_props);
    dc->desc = "TI K3 VBUSM bandwidth limiter";
}

static const TypeInfo bwlim_info = {
    .name = TYPE_TI_K3_BWLIM,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3BwlimState),
    .instance_init = bwlim_init,
    .class_init = bwlim_class_init,
};

static void bwlim_register_types(void)
{
    type_register_static(&bwlim_info);
}

type_init(bwlim_register_types)
