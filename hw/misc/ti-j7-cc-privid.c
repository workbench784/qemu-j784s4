/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * TI J7 compute cluster Priv-ID and debug configuration registers.
 *
 * TI's register workbook J784S4_Registers_Public_20250808, sheet 61
 * (COMPUTE_CLUSTER0_DMSC_WRAP_0), region CC; TRM SPRUJ52E
 * Table 2-1 names the blocks COMPUTE_CLUSTERHP0_DMSC_PRIVID (0x45830000,
 * 16 KB) and the compute cluster debug configuration (0x45900000, 16 KB).
 *
 * Priv-ID block, a page of 0x100 per COREPAC p (MSMC port, TRM 6.1.1
 * Table 6-1): p 0 and 1 the A72 clusters, 4-7 the C7x cores. In a page:
 * COREc_CPU_PRIVID at 8c (PRIVID 7:0) and COREc_CPU_PRIVID_LOCK at 8c + 4
 * (LOCK bit 0) for c 0-3, CACHEACC_PRIVID at 0x20 and its LOCK at 0x24.
 * Resets: the CPU Priv IDs 1-4 (A72SS0), 6-9 (A72SS1), 15h-18h, 1Ah-1Dh,
 * 1Fh-22h, 24h-27h (C71SS0-3), CACHEACC 5, Ah, 19h, 1Eh, 23h, 28h, locks 0.
 *
 * Debug block: MSMC_DBG_CFG at 0, COREPACp_COREc_DBG_CFG at
 * 0x10 (p + 1) + 4c, MSMCn_DBG_CFG (n 4-7) at 0x100 + 0x10 (n - 4); each
 * SPNIDEN 15:12, SPIDEN 11:8, NIDEN 7:4, DBGEN 3:0, reset AAAAh.
 *
 * Modelled:
 * - an A72 core's accesses carry its CPU_PRIVID (the firewalls and the
 *   CBASS null error loggers see it: ti_j784s4_who() asks
 *   ti_j7_cc_privid_a72());
 * - a LOCK of 1 freezes its Priv ID register and itself until reset;
 * - system firmware's programming: at reset, after TI's values, the A72
 *   CPU_PRIVIDs take property "a72-sysfw-privid" (the machine: 1, TISCI's
 *   priv-id list: every A72 host is 1), unlocked.
 * Stored only: CACHEACC_PRIVID (QEMU's A72 has no L2 of its own that
 * writes back or snoops: its accesses go straight out as the core's),
 * the C7x cores' Priv IDs (no C7x core runs), the MSMC DBG_CFG words and
 * the SPIDEN/SPNIDEN fields (no external debugger: QEMU's gdbstub does
 * not consult them, and the A72's DBGAUTHSTATUS_EL1 is QEMU's).
 * - COREPAC0/1_COREc_DBG_CFG DBGEN (3:0) and NIDEN (7:4) drive A72 core
 *   4p + c's debug authentication inputs (TRM 13.3.12: the security
 *   manager may allow non-invasive debug only), enabled at Ah as the
 *   R5F's SEC_MMR DBG_CFG: DBGEN low, the core ignores debug events
 *   (breakpoints, watchpoints, software step); DBGEN and NIDEN both
 *   low, its PMU event counters stop (the cycle counter too with
 *   PMCR.DP), as arm_cpu_set_debug_auth() gives.
 * Their resets and access (PRIVID 7:0, LOCK 0, DBG 15:0, the rest R 0)
 * are qtest /j784s4-evm/cc/privid.
 *
 * HW-VERIFY(bus): CACHEACC_PRIVID of a COREPAC is the Priv ID of its cluster cache's own (write-back, snoop) transactions, so a firewall sees it only on such traffic, which QEMU's A72 (no L2 of its own) never makes; TI: sheet 61 gives the register with reset 5, Ah, 19h, 1Eh, 23h, 28h and "configuration" only, TRM 6.1 is silent; check: on a board, a firewall region at a DDR page allowing only Priv ID 1 (A72): dirty that page from Linux and evict it (or let L2 write it back): a firewall exception naming Priv ID 5 means it is the cache's
 * HW-VERIFY(bus): CC_COREPAC4-7_COREc_CPU_PRIVID (C71SS0-3) are the C7x cores' Priv IDs on their accesses; no C7x core runs in the model, so they only store (and lock); TI: sheet 61 resets 15h-18h, 1Ah-1Dh, 1Fh-22h, 24h-27h, TISCI J784S4 priv-id list (C7x hosts); check: with C7x firmware up, a firewall region allowing only the C7x's TISCI Priv ID: its accesses pass, and a change of 0x45830400 to another value makes them fault
 * HW-VERIFY(a72): the DBG_CFG fields (DBGEN 3:0, NIDEN 7:4, SPIDEN 11:8, SPNIDEN 15:12, reset Ah each, Reset Source mod_por_rst_n) drive the cores' and the MSMC's debug authentication inputs, enabled only at Ah as SEC_MMR0's R5F DBG_CFG (the model: DBGEN and NIDEN reach the A72 core, SPIDEN/SPNIDEN and the MSMC words are stored only, DBGAUTHSTATUS_EL1 stays QEMU's own, and Secure PMU counting follows MDCR_EL3.SPME alone); the power-on-only reset is not separate from the block's other registers (a MAIN reset keeps the whole block); TI: sheet 61 field names only, TRM 6.3.2.10 is silent on the encoding; check: from the MCU R5 (CCS) write 0x45900010 = 0x5555 and read A72 core 0's DBGAUTHSTATUS_EL1 through the DAP: its NSID/SID fields change if the encoding is "Ah enabled"
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/cpu.h"
#include "target/arm/cpu.h"
#include "migration/vmstate.h"
#include "hw/misc/ti-j7-cc-privid.h"

#define PAC_PRESENT     0xf3u           /* COREPAC 0, 1, 4-7 */
#define PAC_A72         0x03u
#define PRIVID_MASK     0xffu
#define LOCK_MASK       0x1u
#define DBG_MASK        0xffffu
#define DBG_RESET       0xaaaau

/* TI's reset of COREPAC @p's register @i (0-3 CPU cores, 4 CACHEACC) */
static uint32_t privid_reset(unsigned p, unsigned i)
{
    static const uint8_t base[TI_J7_CC_PRIVID_NPAC] = {
        0x01, 0x06, 0, 0, 0x15, 0x1a, 0x1f, 0x24,
    };

    return base[p] + i;
}

static bool pac_present(unsigned p)
{
    return p < TI_J7_CC_PRIVID_NPAC && (PAC_PRESENT & (1u << p));
}

uint8_t ti_j7_cc_privid_a72(TIJ7CcPrividState *s, unsigned cluster,
                            unsigned core)
{
    assert(cluster < 2 && core < 4);
    return s->privid[cluster][core];
}

static uint64_t ti_j7_cc_privid_read(void *opaque, hwaddr addr,
                                     unsigned size)
{
    TIJ7CcPrividState *s = opaque;
    unsigned p = addr >> 8, off = addr & 0xff;

    if (pac_present(p) && off < 0x28) {
        unsigned i = off / 8;

        return off & 4 ? s->lock[p][i] : s->privid[p][i];
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-cc-privid: read of 0x%"
                  HWADDR_PRIx ", not in TI's sheet 61\n", addr);
    return 0;
}

static void ti_j7_cc_privid_write(void *opaque, hwaddr addr, uint64_t val,
                                  unsigned size)
{
    TIJ7CcPrividState *s = opaque;
    unsigned p = addr >> 8, off = addr & 0xff, i = off / 8;

    if (!pac_present(p) || off >= 0x28) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-cc-privid: write of 0x%"
                      HWADDR_PRIx ", not in TI's sheet 61\n", addr);
        return;
    }
    /*
     * HW-VERIFY(bus): a LOCK of 1 makes its Priv ID register and the LOCK itself read-only until the next reset (writes ignored); TI: sheet 61 gives *_PRIVID_LOCK bit 0 "configuration", R/W, reset 0, and no text on what it locks or whether it can be cleared; check: from the MCU R5 (CCS, a DMSC-privileged view) on a part whose firmware has not locked it, write 0x45830408 = 0x30 (COREPAC4 = C71SS0 core 1, no A72 traffic affected), read it, write 0x4583040C = 1, write 0x45830408 = 0x31 and 0x4583040C = 0: the model is right when 0x45830408 still reads 0x30 and 0x4583040C reads 1
     */
    if (s->lock[p][i]) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-cc-privid: 0x%" HWADDR_PRIx
                      " locked, write 0x%" PRIx64 " ignored\n", addr, val);
        return;
    }
    if (off & 4) {
        s->lock[p][i] = val & LOCK_MASK;
    } else {
        s->privid[p][i] = val & PRIVID_MASK;
    }
}

static uint32_t *ti_j7_cc_dbg_reg(TIJ7CcPrividState *s, hwaddr addr)
{
    if (addr == 0) {
        return &s->msmc_dbg[0];
    }
    if (addr >= 0x10 && addr < 0x90) {
        unsigned p = addr / 0x10 - 1, c = (addr & 0xf) / 4;

        return pac_present(p) ? &s->core_dbg[p][c] : NULL;
    }
    if (addr >= 0x100 && addr < 0x140 && !(addr & 0xf)) {
        return &s->msmc_dbg[1 + (addr - 0x100) / 0x10];
    }
    return NULL;
}

#define DBG_DBGEN(v)    ((v) & 0xfu)
#define DBG_NIDEN(v)    (((v) >> 4) & 0xfu)

/* COREPAC @p CORE @c's DBG_CFG to its A72 core's DBGEN and NIDEN inputs */
static void ti_j7_cc_dbg_apply(TIJ7CcPrividState *s, unsigned p, unsigned c)
{
    CPUState *cs;

    if (!(PAC_A72 & (1u << p))) {
        return;
    }
    cs = s->a72_cpu[4 * p + c];
    if (cs) {
        arm_cpu_set_debug_auth(ARM_CPU(cs),
                               DBG_DBGEN(s->core_dbg[p][c]) == 0xa,
                               DBG_NIDEN(s->core_dbg[p][c]) == 0xa);
    }
}

static void ti_j7_cc_dbg_apply_all(TIJ7CcPrividState *s)
{
    for (unsigned p = 0; p < 2; p++) {
        for (unsigned c = 0; c < 4; c++) {
            ti_j7_cc_dbg_apply(s, p, c);
        }
    }
}

static uint64_t ti_j7_cc_dbg_read(void *opaque, hwaddr addr, unsigned size)
{
    uint32_t *r = ti_j7_cc_dbg_reg(opaque, addr);

    if (!r) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-cc-privid: debug read of 0x%"
                      HWADDR_PRIx ", not in TI's sheet 61\n", addr);
        return 0;
    }
    return *r;
}

static void ti_j7_cc_dbg_write(void *opaque, hwaddr addr, uint64_t val,
                               unsigned size)
{
    TIJ7CcPrividState *s = opaque;
    uint32_t *r = ti_j7_cc_dbg_reg(s, addr);

    if (!r) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-cc-privid: debug write of 0x%"
                      HWADDR_PRIx ", not in TI's sheet 61\n", addr);
        return;
    }
    *r = val & DBG_MASK;
    if (addr >= 0x10 && addr < 0x30) {
        ti_j7_cc_dbg_apply(s, addr / 0x10 - 1, (addr & 0xf) / 4);
    }
}

static const MemoryRegionOps ti_j7_cc_privid_ops = {
    .read = ti_j7_cc_privid_read,
    .write = ti_j7_cc_privid_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static const MemoryRegionOps ti_j7_cc_dbg_ops = {
    .read = ti_j7_cc_dbg_read,
    .write = ti_j7_cc_dbg_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void ti_j7_cc_privid_reset(DeviceState *dev)
{
    TIJ7CcPrividState *s = TI_J7_CC_PRIVID(dev);

    for (unsigned p = 0; p < TI_J7_CC_PRIVID_NPAC; p++) {
        for (unsigned i = 0; i < 5; i++) {
            s->privid[p][i] = pac_present(p) ? privid_reset(p, i) : 0;
            s->lock[p][i] = 0;
        }
        for (unsigned c = 0; c < 4; c++) {
            s->core_dbg[p][c] = pac_present(p) ? DBG_RESET : 0;
        }
        /*
         * HW-VERIFY(bus): by the time any A72 core runs, system firmware has set CC_COREPAC0/1_COREc_CPU_PRIVID of all eight A72 cores to 1 (unlocked) and left CACHEACC_PRIVID and the C7x Priv IDs at TI's reset; TI: sheet 61 resets 1-4 and 6-9, TISCI 12.02.03 J784S4 Firewall Descriptions "List of priv-ids" (a72_secure_supervisor, a72_non_secure_supervisor, a72_non_secure_user all 1) and TI's software (OP-TEE sa2ul.c FW_BIG_ARM_PRIVID, U-Boot FWPRIVID_ARMV8 = 1) use 1 for every A72 core; who writes them and when is not said; check: from the MCU R5 (CCS) after Linux has booted, read 0x45830000-0x4583001C and 0x45830100-0x4583011C: 1 in every PRIVID word means the model is right, 1-4 / 6-9 means firmware leaves the reset and the firewalls see per-core IDs
         */
        if ((PAC_A72 & (1u << p)) && s->a72_sysfw_privid) {
            for (unsigned c = 0; c < 4; c++) {
                s->privid[p][c] = s->a72_sysfw_privid;
            }
        }
    }
    for (unsigned n = 0; n < TI_J7_CC_PRIVID_NDBG; n++) {
        s->msmc_dbg[n] = DBG_RESET;
    }
    ti_j7_cc_dbg_apply_all(s);
}

static int ti_j7_cc_privid_post_load(void *opaque, int version_id)
{
    ti_j7_cc_dbg_apply_all(opaque);
    return 0;
}

static void ti_j7_cc_privid_init(Object *obj)
{
    TIJ7CcPrividState *s = TI_J7_CC_PRIVID(obj);

    memory_region_init_io(&s->privid_io, obj, &ti_j7_cc_privid_ops, s,
                          "ti-j7-cc-privid", TI_J7_CC_PRIVID_SIZE);
    memory_region_init_io(&s->dbg_io, obj, &ti_j7_cc_dbg_ops, s,
                          "ti-j7-cc-dbg-cfg", TI_J7_CC_PRIVID_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->privid_io);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->dbg_io);
}

static const VMStateDescription vmstate_ti_j7_cc_privid = {
    .name = TYPE_TI_J7_CC_PRIVID,
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = ti_j7_cc_privid_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_2DARRAY(privid, TIJ7CcPrividState,
                               TI_J7_CC_PRIVID_NPAC, 5),
        VMSTATE_UINT32_2DARRAY(lock, TIJ7CcPrividState,
                               TI_J7_CC_PRIVID_NPAC, 5),
        VMSTATE_UINT32_2DARRAY(core_dbg, TIJ7CcPrividState,
                               TI_J7_CC_PRIVID_NPAC, 4),
        VMSTATE_UINT32_ARRAY(msmc_dbg, TIJ7CcPrividState,
                             TI_J7_CC_PRIVID_NDBG),
        VMSTATE_END_OF_LIST()
    },
};

static const Property ti_j7_cc_privid_props[] = {
    DEFINE_PROP_UINT8("a72-sysfw-privid", TIJ7CcPrividState,
                      a72_sysfw_privid, 0),
};

static void ti_j7_cc_privid_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->vmsd = &vmstate_ti_j7_cc_privid;
    device_class_set_legacy_reset(dc, ti_j7_cc_privid_reset);
    device_class_set_props(dc, ti_j7_cc_privid_props);
    dc->user_creatable = false;
}

static const TypeInfo ti_j7_cc_privid_types[] = {
    {
        .name = TYPE_TI_J7_CC_PRIVID,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIJ7CcPrividState),
        .instance_init = ti_j7_cc_privid_init,
        .class_init = ti_j7_cc_privid_class_init,
    },
};

DEFINE_TYPES(ti_j7_cc_privid_types)
