/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * TI J7 MSMC configuration registers (COMPUTE_CLUSTERHP0_MSMC_CFGS0 and
 * MSMC2_CFGS0): a stub.
 *
 * TI's register workbook 20250808 sheet 59 (060-59-compute-cluster0-
 * core-core.csv): COMPUTE_CLUSTER_CORE_CORE_MSMC_CFGS0 (35 registers at
 * 0x6e000000) and MSMC2_CFGS0 (37 at 0x6c800000: PRIO_ARB_CTRL and
 * AW_NC_OVERRIDE besides; property "msmc2"). Function text: TRM SPRUJ52E
 * 8.1 (09-8-memory-controllers.md). The registers are 64 bits wide;
 * 32-bit accesses act on either half.
 *
 * Every register has the sheet's reset and access (R/W fields stored,
 * R fields fixed, W-only fields read 0). What the model does:
 * - The busy windows (TRM 8.1.2.3.2, 8.1.2.3.3, 8.1.2.14.2). Writing a
 *   new value to CACHE_CTRL CACHE_SIZE starts the size transition:
 *   SZ_TRANSITION reads 1, CACHE_SIZE reads the previous value and
 *   further CACHE_SIZE writes are ignored until it ends; then
 *   SZ_TRANSITION reads 0, CACHE_SIZE the new value, and the carve-out
 *   below moves. Writing 1 to WBINV_CTRL SRAM_SF_WBINV or EMIF_SF_WBINV
 *   starts a snoop filter writeback-invalidate: WBINV_ACTIVE reads 1
 *   until it ends, and while it does writes to the two triggers and to
 *   CACHE_SIZE are ignored; the triggers are also ignored during a size
 *   transition. An ignored write is dropped, not done later. The model
 *   has no cache and no snoop filter: a window is time only
 *   (TI_J7_MSMC_WALK_NS of QEMU_CLOCK_VIRTUAL per snoop filter walked,
 *   TI gives no duration). It ends by its timer, so also for software
 *   that never reads the bit; a register access after the deadline ends
 *   it before it is served, so a poll loop never sees it longer. The
 *   other CACHE_CTRL fields are stored at any time. Reset ends a window
 *   with nothing done.
 * - CACHE_SIZE (once its transition has ended) carves the cache from
 *   the SRAM's top (TRM 8.1.2.3.2: "the
 *   memory-mapped space shrinks by the same amount ... from the top ...
 *   any accesses to this space return an addressing error"): with the
 *   "sram-size" property set, CACHE_SIZE n (Table 8-3: 0-8 way groups;
 *   9-15 read as 8, our choice) takes n of "sram-groups" equal parts of
 *   the SRAM (8 MB in 8 groups: 1 MB each, our reading of Tables 8-2, 8-3
 *   and TISCI's msmc_cache_size step of 1 MB), mmio 2 laid over them.
 *   The SRAM's contents there are kept, not used as cache.
 * - The null slave (8.1.2.5, Table 8-4 "Invalid Memory Range: Addressing
 *   Error"): an access to the carved-out top (mmio 2) or to the SRAM
 *   window past the SRAM ("window-size", mmio 1: Table 2-1's 64 MB over
 *   Table 8-6's 8 MB) answers a decode error, sets SMIRSTAT.NULL_SLV and
 *   counts in NULL_SLV_CNT (7:0, stops at FFh: our choice); while the flag
 *   is clear it also captures the access ("captures a single null slave
 *   error event": the first after SMIRC, our reading): NULL_SLV_STAT0
 *   ADDR, NULL_SLV_STAT1 BYTECNT, and the command's ROUTEID, PRIVID, EMU,
 *   SECURE and PRIV as the SoC names its master (ti_j7_msmc_set_who(); the
 *   J784S4 machine: the Route ID and Priv ID the CBASS null error loggers
 *   and firewalls see; without it ROUTEID and PRIVID 0, the rest from the
 *   access's MemTxAttrs). OPCODE and MEMTYPE read 0: TI gives neither
 *   field's encoding.
 * - The null-target error: SMIRWS sets, SMIRC clears the raw flag
 *   (SMIRSTAT, same offset as SMIRWS for reads), SMIEWS/SMIEC set and
 *   clear its enable (SMIESTAT), SMESTAT = raw & enable.
 * Not modelled (LOG_UNIMP once each): the L3 cache itself (the policies,
 * RT/NRT_WAY_SELECT and DBGTAGCTL are stored; DBGTAGVIEW reads 0, no
 * tags), the scrub engine (SMEDCC stored), firewall flushes and the other
 * null slave causes of Table 8-4, and the error interrupt (no line
 * wired; no TI driver reads these registers). The
 * starvation bounds SBNDCOH0-12, SBNDDRU, SBNDRESP, COHCTRL, PRIO_ARB_CTRL
 * and AW_NC_OVERRIDE only shape arbitration and coherence traffic: stored.
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qapi/error.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"
#include "qemu/timer.h"
#include "hw/misc/ti-j7-msmc.h"

typedef struct TIJ7MsmcReg {
    hwaddr off;
    const char *name;
    uint64_t reset;
    uint64_t rw;        /* R/W bits */
    bool msmc2_only;
    bool unimp;         /* writing it asks for a function not modelled */
} TIJ7MsmcReg;

/* HW-VERIFY(c7x): the MSMC starvation bound registers SBNDCOH0-12 (offsets 6000h-6060h), SBNDDRU (6100h) and SBNDRESP (6200h) reset to 003F003F_003F0040h: the low byte (SBNDM_NRT) is 40h as the register's Reset says, not the 3Fh of its field row; the same in MSMC_CFGS0, MSMC2_CFGS0 and each C71SS MSMC1_CFGS0; TI: workbook sheet 59 (and the C71SS MSMC1_CFGS0 sheets) contradicts itself: register Reset ends in 40h, field SBNDM_NRT[7:0] reset 3Fh; the TRM gives no value; check: before any software writes them (JTAG on the MCU R5F right after reset, or U-Boot if the SPLs leave them alone) read the low word of SBNDCOH0 at 0x6E006000 (md.l 0x6e006000 1) and of a C71SS's at 0x68806000: the model is right at 003F0040h; 003F003Fh means the field rows hold */
#define SBND(n, o) { o, "SBNDCOH" #n, 0x003f003f003f0040ULL, \
                     0x00ff00ff00ff00ffULL }

/* sheet 59; index = TI_J7_MSMC_R_* */
static const TIJ7MsmcReg ti_j7_msmc_regs[TI_J7_MSMC_NREGS] = {
    { 0x0000, "PID", 0, 0 },
    /* HW-VERIFY(c7x): an MSMC L3 cache size transition (a new value written to CACHE_CTRL CACHE_SIZE, MSMC_CFGS0 0x6E001000 and MSMC2_CFGS0 0x6C801000) lasts 10 us: SZ_TRANSITION (bit 4) reads 1 and CACHE_SIZE the previous value for that long, whatever the old and new sizes; a write of the value CACHE_SIZE already holds starts no transition; the SRAM window changes when the transition ends, not when it starts; TI: TRM 8.1.2.3.2 says the hardware holds SZ_TRANSITION at 1 during the transition, ignores further CACHE_SIZE writes and reads back the previous value, and that "writing a new value" begins it; the duration, a write of the same value and the moment the memory-mapped space shrinks are not said; check: by JTAG on an A72 at EL3 before the caches are enabled (or in the R5 SPL), read CACHE_CTRL at 0x6E001000, write a different cache size and read it back in a loop, counting the reads with bit 4 set and timing them; then write the size it now holds and read once: bit 4 clear means the same-value reading is right; during a transition from 0 to 1 read 0x707FFFF0: data means the window shrinks at the end, a bus error that it shrinks at once */
    { 0x1000, "CACHE_CTRL", 0, 0x50f, false, true },
    { 0x1008, "CACHE_STAT", 0, 0 },
    { 0x2048, "COHCTRL", 0, 0x1 },
    { 0x3080, "SMEDCC", 0x80000000ULL, 0x800000ffULL, false, true },
    { 0x4000, "WBINV_CTRL", 0, 0 },
    { 0x5000, "SMESTAT", 0, 0 },
    { 0x5008, "SMIRSTAT/SMIRWS", 0, 0 },
    { 0x5010, "SMIRC", 0, 0 },
    { 0x5018, "SMIESTAT/SMIEWS", 0, 0 },
    { 0x5020, "SMIEC", 0, 0 },
    SBND(0, 0x6000), SBND(1, 0x6008), SBND(2, 0x6010), SBND(3, 0x6018),
    SBND(4, 0x6020), SBND(5, 0x6028), SBND(6, 0x6030), SBND(7, 0x6038),
    SBND(8, 0x6040), SBND(9, 0x6048), SBND(10, 0x6050), SBND(11, 0x6058),
    SBND(12, 0x6060),
    { 0x6100, "SBNDDRU", 0x003f003f003f0040ULL, 0x00ff00ff00ff00ffULL },
    { 0x6200, "SBNDRESP", 0x003f003f003f0040ULL, 0x00ff00ff00ff00ffULL },
    { 0x7000, "DBGTAGCTL", 0, 0x10f3fff001fULL, false, true },
    { 0x7080, "DBGTAGVIEW", 0, 0 },
    { 0x8000, "RT_WAY_SELECT", 0x303, 0x0f0f3333, false, true },
    { 0x8008, "NRT_WAY_SELECT", 0x303, 0x0f0f3333, false, true },
    { 0x9000, "PRIO_ARB_CTRL", 0x800000, 0x83ff030f, true },
    { 0xa000, "NULL_SLV_STAT0", 0, 0 },
    { 0xa008, "NULL_SLV_STAT1", 0, 0 },
    { 0xa018, "NULL_SLV_CNT", 0, 0xff },
    { 0xb000, "AW_NC_OVERRIDE", 0, 0xf, true },
};

#define MSMC_CACHE_CTRL   0x1000
#define MSMC_CACHE_SIZE   0xfULL
#define MSMC_SZ_TRANSITION (1ULL << 4)
#define MSMC_WBINV_CTRL   0x4000
#define MSMC_EMIF_SF_WBINV (1ULL << 0)
#define MSMC_SRAM_SF_WBINV (1ULL << 4)
#define MSMC_WBINV_ACTIVE (1ULL << 8)
/* one walk over a snoop filter's entries: TI gives no time, see below */
#define TI_J7_MSMC_WALK_NS 10000
#define MSMC_SMESTAT      0x5000
#define MSMC_SMIR         0x5008
#define MSMC_SMIRC        0x5010
#define MSMC_SMIE         0x5018
#define MSMC_SMIEC        0x5020
#define MSMC_NULL_SLV     1ULL
#define MSMC_NULL_STAT0   0xa000
#define MSMC_NULL_STAT1   0xa008
#define MSMC_NULL_CNT     0xa018
#define NULL_STAT1_BYTECNT 0x3ffULL       /* 9:0 */
#define NULL_STAT1_ROUTEID_SHIFT 12     /* 23:12 */
#define NULL_STAT1_PRIVID_SHIFT 24      /* 31:24 */
#define NULL_STAT1_EMU    (1ULL << 44)
#define NULL_STAT1_SECURE (1ULL << 48)
#define NULL_STAT1_PRIV_SHIFT 52        /* 53:52 */

static int ti_j7_msmc_find(TIJ7MsmcState *s, hwaddr off)
{
    for (int i = 0; i < TI_J7_MSMC_NREGS; i++) {
        const TIJ7MsmcReg *r = &ti_j7_msmc_regs[i];

        if (r->off == off && (s->msmc2 || !r->msmc2_only)) {
            return i;
        }
    }
    return -1;
}

static uint64_t ti_j7_msmc_get(TIJ7MsmcState *s, int i)
{
    switch (ti_j7_msmc_regs[i].off) {
    case MSMC_SMESTAT:
        return s->null_raw & s->null_en;
    case MSMC_SMIR:
        return s->null_raw;
    case MSMC_SMIE:
        return s->null_en;
    case MSMC_CACHE_CTRL:
        /* CACHE_SIZE: the previous value while SZ_TRANSITION is 1 */
        return s->reg[i] | (s->resize_busy ? MSMC_SZ_TRANSITION : 0);
    case MSMC_WBINV_CTRL:   /* the triggers are write-only */
        return s->wbinv_busy ? MSMC_WBINV_ACTIVE : 0;
    case MSMC_SMIRC:
    case MSMC_SMIEC:
        return 0;
    default:
        return s->reg[i];
    }
}

/* Lay mmio 2 over the SRAM's top CACHE_SIZE way groups (none: off). */
static void ti_j7_msmc_carve_update(TIJ7MsmcState *s)
{
    uint64_t n, size;

    if (!s->sram_size) {
        return;
    }
    n = MIN(s->reg[ti_j7_msmc_find(s, MSMC_CACHE_CTRL)] & MSMC_CACHE_SIZE,
            s->sram_groups);
    size = s->sram_size / s->sram_groups * n;
    memory_region_transaction_begin();
    if (size) {
        memory_region_set_size(&s->carve, size);
        memory_region_set_address(&s->carve,
                                  s->sram_base + s->sram_size - size);
    }
    memory_region_set_enabled(&s->carve, size != 0);
    memory_region_transaction_commit();
}

/* The snoop filter walk has reached its end: the operation is done. */
static void ti_j7_msmc_busy_done(TIJ7MsmcState *s)
{
    timer_del(&s->busy_timer);
    s->wbinv_busy = false;
    if (s->resize_busy) {
        int i = ti_j7_msmc_find(s, MSMC_CACHE_CTRL);

        s->resize_busy = false;
        s->reg[i] = (s->reg[i] & ~MSMC_CACHE_SIZE) | s->resize_size;
        ti_j7_msmc_carve_update(s);
    }
}

static void ti_j7_msmc_busy_timer(void *opaque)
{
    ti_j7_msmc_busy_done(opaque);
}

/*
 * Before a register access is served: a window whose time is over has
 * ended, although the main loop may not have run the timer yet.
 */
static void ti_j7_msmc_busy_sync(TIJ7MsmcState *s)
{
    if ((s->resize_busy || s->wbinv_busy) &&
        timer_expired(&s->busy_timer,
                      qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL))) {
        ti_j7_msmc_busy_done(s);
    }
}

/* Start a window of @walks snoop filter walks. */
static void ti_j7_msmc_busy_start(TIJ7MsmcState *s, unsigned walks)
{
    timer_mod(&s->busy_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
              (int64_t)walks * TI_J7_MSMC_WALK_NS);
}

/*
 * NULL_SLV_STAT1 of a command (workbook sheet 59; TRM 8.1.2.5 lists the
 * fields captured).
 * HW-VERIFY(bus): the MSMC null slave's NULL_SLV_STAT1 holds the command's Route ID (23:12) and Priv ID (31:24) as the CBASS null error loggers and firewalls see them (an A72 core's: ROUTEID 0, PRIVID its CC CPU_PRIVID), EMU (44) 1 only for a debugger's access, and PRIV (53:52) 01b for a privileged access, 00b for a user one; TI: TRM 8.1.2.5 lists ROUTEID, PRIVID, OPCODE, MEMTYPE, EMU, SEC and PRIV as captured and workbook sheet 59 gives the field positions, neither gives PRIV's or OPCODE's encoding; the 01b follows the ISC model's reading of its 2-bit PRIV field (hw/misc/ti-k3-cbass-isc.c); check: in U-Boot on the EVM (EL2, non-secure, privileged): mw.q 0x6e005010 1 (SMIRC), md.l 0x70800000 1 (past the 8 MB SRAM: a bus error), md.q 0x6e00a008 1: the model is right at 0x0010000001000004 (PRIV 1, SECURE 0, PRIVID 1, ROUTEID 0, BYTECNT 4); a 2 in bits 53:52 means the encoding is TI's VBUSM one, which the model then must follow; record OPCODE (37:32) and MEMTYPE (41:40) for a read
 */
static uint64_t ti_j7_msmc_cmd_stat1(TIJ7MsmcState *s, hwaddr addr,
                                     unsigned size, bool write,
                                     MemTxAttrs attrs)
{
    TIJ7MsmcCmdInfo ci = {
        .secure = attrs.secure,
        .priv = !attrs.unspecified && !attrs.user,
        .emu = attrs.debug,
    };

    if (s->who) {
        s->who(s->who_opaque, addr, attrs, write, &ci);
    }
    return (size & NULL_STAT1_BYTECNT) |
           (uint64_t)(ci.routeid & 0xfff) << NULL_STAT1_ROUTEID_SHIFT |
           (uint64_t)ci.privid << NULL_STAT1_PRIVID_SHIFT |
           (ci.emu ? NULL_STAT1_EMU : 0) |
           (ci.secure ? NULL_STAT1_SECURE : 0) |
           (uint64_t)(ci.priv ? 1 : 0) << NULL_STAT1_PRIV_SHIFT;
}

/* An access the null slave takes (TRM 8.1.2.5): flag, count, capture. */
static void ti_j7_msmc_null_slave(TIJ7MsmcState *s, hwaddr addr,
                                  unsigned size, bool write,
                                  MemTxAttrs attrs)
{
    int c = ti_j7_msmc_find(s, MSMC_NULL_CNT);

    if (!(s->null_raw & MSMC_NULL_SLV)) {
        s->reg[ti_j7_msmc_find(s, MSMC_NULL_STAT0)] = addr;
        s->reg[ti_j7_msmc_find(s, MSMC_NULL_STAT1)] =
            ti_j7_msmc_cmd_stat1(s, addr, size, write, attrs);
    }
    s->null_raw |= MSMC_NULL_SLV;
    if ((s->reg[c] & 0xff) != 0xff) {
        s->reg[c]++;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-msmc: %u-byte access at 0x%"
                  HWADDR_PRIx " %s: addressing error (null slave)\n", size,
                  addr, addr >= s->sram_base &&
                  addr < s->sram_base + s->window_size ?
                  "outside the memory-mapped SRAM" : "with no path to its "
                  "target");
}

void ti_j7_msmc_null_access(TIJ7MsmcState *s, hwaddr addr, unsigned size,
                            bool write, MemTxAttrs attrs)
{
    ti_j7_msmc_null_slave(s, addr, size, write, attrs);
}

void ti_j7_msmc_set_who(TIJ7MsmcState *s, TIJ7MsmcWhoFn fn, void *opaque)
{
    s->who = fn;
    s->who_opaque = opaque;
}

static MemTxResult ti_j7_msmc_null_read(void *opaque, hwaddr addr,
                                        uint64_t *data, unsigned size,
                                        MemTxAttrs attrs)
{
    TIJ7MsmcState *s = opaque;

    *data = 0;
    ti_j7_msmc_null_slave(s, s->sram_base + addr, size, false, attrs);
    return MEMTX_DECODE_ERROR;
}

static MemTxResult ti_j7_msmc_null_write(void *opaque, hwaddr addr,
                                         uint64_t data, unsigned size,
                                         MemTxAttrs attrs)
{
    TIJ7MsmcState *s = opaque;

    ti_j7_msmc_null_slave(s, s->sram_base + addr, size, true, attrs);
    return MEMTX_DECODE_ERROR;
}

static MemTxResult ti_j7_msmc_carve_read(void *opaque, hwaddr addr,
                                         uint64_t *data, unsigned size,
                                         MemTxAttrs attrs)
{
    TIJ7MsmcState *s = opaque;

    *data = 0;
    ti_j7_msmc_null_slave(s, s->carve.addr + addr, size, false, attrs);
    return MEMTX_DECODE_ERROR;
}

static MemTxResult ti_j7_msmc_carve_write(void *opaque, hwaddr addr,
                                          uint64_t data, unsigned size,
                                          MemTxAttrs attrs)
{
    TIJ7MsmcState *s = opaque;

    ti_j7_msmc_null_slave(s, s->carve.addr + addr, size, true, attrs);
    return MEMTX_DECODE_ERROR;
}

static const MemoryRegionOps ti_j7_msmc_null_ops = {
    .read_with_attrs = ti_j7_msmc_null_read,
    .write_with_attrs = ti_j7_msmc_null_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
};

static const MemoryRegionOps ti_j7_msmc_carve_ops = {
    .read_with_attrs = ti_j7_msmc_carve_read,
    .write_with_attrs = ti_j7_msmc_carve_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
};

static void ti_j7_msmc_set(TIJ7MsmcState *s, int i, uint64_t v)
{
    const TIJ7MsmcReg *r = &ti_j7_msmc_regs[i];

    switch (r->off) {
    /* HW-VERIFY(c7x): an MSMC snoop filter writeback-invalidate (WBINV_CTRL written with SRAM_SF_WBINV bit 4 or EMIF_SF_WBINV bit 0 set, MSMC_CFGS0 0x6E004000 and MSMC2_CFGS0 0x6C804000) lasts 10 us per snoop filter named in the write (20 us for both): WBINV_ACTIVE (bit 8) reads 1 for that long, also with the L3 cache size 0 and nothing cached; TI: TRM 8.1.2.3.3 and 8.1.2.14.2 say WBINV_ACTIVE is 1 from the trigger until all invalidations are complete, that both written together are done one after the other, and that the two triggers and CACHE_SIZE ignore writes meanwhile; how long the operation runs is not said; check: from U-Boot or by JTAG on an A72 with the MSMC L3 cache enabled, write 1h, 10h and 11h to 0x6E004000 and read it back in a loop each time, counting the reads with bit 8 set and timing them: the times replace the 10 us; bit 8 clear at the first read with CACHE_SIZE 0 means an empty filter is walked in no time software can see */
    case MSMC_WBINV_CTRL:
        v &= MSMC_SRAM_SF_WBINV | MSMC_EMIF_SF_WBINV;
        if (!v) {
            return;
        }
        if (s->wbinv_busy || s->resize_busy) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-msmc: WBINV_CTRL "
                          "trigger written with %s 1: ignored\n",
                          s->wbinv_busy ? "WBINV_ACTIVE" :
                          "SZ_TRANSITION");
            return;
        }
        /* the external snoop filter, then the internal SRAM one */
        s->wbinv_busy = true;
        ti_j7_msmc_busy_start(s, ctpop64(v));
        return;
    case MSMC_SMIR:
        s->null_raw |= v & MSMC_NULL_SLV;
        return;
    case MSMC_SMIRC:
        s->null_raw &= ~(v & MSMC_NULL_SLV);
        return;
    case MSMC_SMIE:
        s->null_en |= v & MSMC_NULL_SLV;
        return;
    case MSMC_SMIEC:
        s->null_en &= ~(v & MSMC_NULL_SLV);
        return;
    }
    if (r->off == MSMC_CACHE_CTRL) {
        /* a 32-bit write of the other half carries the bit as read */
        v &= ~MSMC_SZ_TRANSITION;
    }
    if (!r->rw) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-msmc: %s is read-only, "
                      "write ignored\n", r->name);
        return;
    }
    if (v & ~r->rw) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-msmc: %s 0x%" PRIx64
                      ": read-only bits ignored\n", r->name, v);
    }
    if (r->off == MSMC_CACHE_CTRL) {
        uint64_t old = s->reg[i] & MSMC_CACHE_SIZE;
        uint64_t new = v & MSMC_CACHE_SIZE;

        /* the other fields are stored; CACHE_SIZE only through a walk */
        v = (v & ~MSMC_CACHE_SIZE) | old;
        if (new == old) {
            /* not a new value: no transition */
        } else if (s->wbinv_busy || s->resize_busy) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-msmc: CACHE_SIZE %u "
                          "written with %s 1: ignored\n", (unsigned)new,
                          s->wbinv_busy ? "WBINV_ACTIVE" : "SZ_TRANSITION");
        } else {
            s->resize_busy = true;
            s->resize_size = new;
            ti_j7_msmc_busy_start(s, 1);
        }
    }
    s->reg[i] = (s->reg[i] & ~r->rw) | (v & r->rw);
    if (r->unimp && !(s->warned & (1ULL << i))) {
        s->warned |= 1ULL << i;
        qemu_log_mask(LOG_UNIMP, "ti-j7-msmc: %s written: stored, its "
                      "function (L3 cache, scrubbing) is not modelled%s\n",
                      r->name, r->off == MSMC_CACHE_CTRL ?
                      " beyond CACHE_SIZE's carve-out" : "");
    }
}

static uint64_t ti_j7_msmc_read(void *opaque, hwaddr addr, unsigned size)
{
    TIJ7MsmcState *s = opaque;
    int i = ti_j7_msmc_find(s, addr & ~7);

    if (i < 0) {
        qemu_log_mask(LOG_UNIMP, "ti-j7-msmc: read of 0x%" HWADDR_PRIx
                      ", not in TI's sheet 59\n", addr);
        return 0;
    }
    ti_j7_msmc_busy_sync(s);
    return extract64(ti_j7_msmc_get(s, i), (addr & 7) * 8, size * 8);
}

static void ti_j7_msmc_write(void *opaque, hwaddr addr, uint64_t val,
                             unsigned size)
{
    TIJ7MsmcState *s = opaque;
    int i = ti_j7_msmc_find(s, addr & ~7);
    uint64_t v;

    if (i < 0) {
        qemu_log_mask(LOG_UNIMP, "ti-j7-msmc: write of 0x%" HWADDR_PRIx
                      ", not in TI's sheet 59\n", addr);
        return;
    }
    ti_j7_msmc_busy_sync(s);
    /* a 32-bit write merges into its half of the 64-bit register */
    v = size == 8 ? val :
        deposit64(ti_j7_msmc_get(s, i), (addr & 7) * 8, size * 8, val);
    if (size != 8) {
        /* trigger and set/clear registers act on the bits written only */
        switch (ti_j7_msmc_regs[i].off) {
        case MSMC_WBINV_CTRL: case MSMC_SMIR: case MSMC_SMIRC:
        case MSMC_SMIE: case MSMC_SMIEC:
            v = (addr & 7) ? val << 32 : val;
            break;
        }
    }
    ti_j7_msmc_set(s, i, v);
}

static const MemoryRegionOps ti_j7_msmc_ops = {
    .read = ti_j7_msmc_read,
    .write = ti_j7_msmc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 8,
    .impl.min_access_size = 4,
    .impl.max_access_size = 8,
};

static void ti_j7_msmc_reset(DeviceState *dev)
{
    TIJ7MsmcState *s = TI_J7_MSMC(dev);

    for (int i = 0; i < TI_J7_MSMC_NREGS; i++) {
        s->reg[i] = ti_j7_msmc_regs[i].reset;
    }
    s->null_raw = 0;
    s->null_en = 0;
    timer_del(&s->busy_timer);
    s->resize_busy = false;
    s->wbinv_busy = false;
    s->resize_size = 0;
    ti_j7_msmc_carve_update(s);
}

static void ti_j7_msmc_init(Object *obj)
{
    TIJ7MsmcState *s = TI_J7_MSMC(obj);

    memory_region_init_io(&s->iomem, obj, &ti_j7_msmc_ops, s,
                          TYPE_TI_J7_MSMC, TI_J7_MSMC_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    timer_init_ns(&s->busy_timer, QEMU_CLOCK_VIRTUAL, ti_j7_msmc_busy_timer,
                  s);
}

static void ti_j7_msmc_realize(DeviceState *dev, Error **errp)
{
    TIJ7MsmcState *s = TI_J7_MSMC(dev);

    if (!s->sram_size) {
        return;
    }
    if (!s->sram_groups || s->sram_size % s->sram_groups ||
        s->window_size < s->sram_size) {
        error_setg(errp, "ti-j7-msmc: sram-size 0x%" PRIx64 " in %u way "
                   "groups, window 0x%" PRIx64 ": not usable", s->sram_size,
                   s->sram_groups, s->window_size);
        return;
    }
    memory_region_init_io(&s->null_win, OBJECT(s), &ti_j7_msmc_null_ops, s,
                          TYPE_TI_J7_MSMC "-null-slave", s->window_size);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->null_win);
    memory_region_init_io(&s->carve, OBJECT(s), &ti_j7_msmc_carve_ops, s,
                          TYPE_TI_J7_MSMC "-cache-carve", s->sram_size);
    memory_region_set_enabled(&s->carve, false);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->carve);
}

static int ti_j7_msmc_post_load(void *opaque, int version_id)
{
    ti_j7_msmc_carve_update(opaque);
    return 0;
}

static bool ti_j7_msmc_busy_needed(void *opaque)
{
    TIJ7MsmcState *s = opaque;

    return s->resize_busy || s->wbinv_busy;
}

static const VMStateDescription vmstate_ti_j7_msmc_busy = {
    .name = TYPE_TI_J7_MSMC "/busy",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_j7_msmc_busy_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_TIMER(busy_timer, TIJ7MsmcState),
        VMSTATE_BOOL(resize_busy, TIJ7MsmcState),
        VMSTATE_BOOL(wbinv_busy, TIJ7MsmcState),
        VMSTATE_UINT8(resize_size, TIJ7MsmcState),
        VMSTATE_END_OF_LIST()
    },
};

static const Property ti_j7_msmc_properties[] = {
    DEFINE_PROP_BOOL("msmc2", TIJ7MsmcState, msmc2, false),
    DEFINE_PROP_UINT64("sram-base", TIJ7MsmcState, sram_base, 0),
    DEFINE_PROP_UINT64("sram-size", TIJ7MsmcState, sram_size, 0),
    DEFINE_PROP_UINT64("window-size", TIJ7MsmcState, window_size, 0),
    DEFINE_PROP_UINT32("sram-groups", TIJ7MsmcState, sram_groups, 8),
};

static const VMStateDescription vmstate_ti_j7_msmc = {
    .name = TYPE_TI_J7_MSMC,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = ti_j7_msmc_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT64_ARRAY(reg, TIJ7MsmcState, TI_J7_MSMC_NREGS),
        VMSTATE_UINT64(null_raw, TIJ7MsmcState),
        VMSTATE_UINT64(null_en, TIJ7MsmcState),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_j7_msmc_busy,
        NULL
    },
};

static void ti_j7_msmc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_props(dc, ti_j7_msmc_properties);
    dc->vmsd = &vmstate_ti_j7_msmc;
    dc->realize = ti_j7_msmc_realize;
    device_class_set_legacy_reset(dc, ti_j7_msmc_reset);
}

static const TypeInfo ti_j7_msmc_info = {
    .name = TYPE_TI_J7_MSMC,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIJ7MsmcState),
    .instance_init = ti_j7_msmc_init,
    .class_init = ti_j7_msmc_class_init,
};

static void ti_j7_msmc_register_types(void)
{
    type_register_static(&ti_j7_msmc_info);
}

type_init(ti_j7_msmc_register_types)
