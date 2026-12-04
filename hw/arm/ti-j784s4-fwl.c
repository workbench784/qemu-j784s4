/*
 * TI J784S4 firewalls: enforcement, the CBASS_FW register view and the
 * _GLB exception loggers
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Sources (paths under downloads/):
 * - TRM SPRUJ52E 3.2.3-3.2.4 (ti-trm-spruj52/md/spruj52e-j784s4-am69a-
 *   public-trm/04-3-system-interconnect.md l.156-806): the region check
 *   (3.2.4.2.1 l.583-663), the violation codes and logged fields (Table
 *   3-2 l.674-729), the logger's control and notification (l.664-673),
 *   channelized firewalls (3.2.4.2.2.1 l.770-806), the special Priv-IDs
 *   (Table 3-1 l.264-269: 0xC3 wild card, 0xC5 block);
 * - the firewalls and what they protect: appendix 20250628 sheets 004-006
 *   (Start/End Address per interface), generated with the loggers into
 *   ti-j784s4-fwl.c.inc by scripts/ti-dmsc-gen-fwl.py;
 * - the registers: the DMSC holds them (hw/misc/ti-dmsc.c, FWL_SET/GET and
 *   system firmware's boot configuration, TISCI 12.02.03 J784S4 Firewall
 *   Descriptions); the _GLB sheets of the register workbook 20250808
 *   (e.g. sheet 19, CBASS_INFRA_NON_SAFE0, l.2487-2534).
 *
 * Enforcement: QEMU checks no access by default, so the model maps an
 * overlay (an I/O region above everything in the system address space)
 * over each protected range a firewall's enabled regions or channels do
 * not leave open to every master (wild card Priv-ID with read and write
 * for secure and non-secure, privileged and user). An access there is
 * checked against every firewall whose range holds the address and whose
 * path the master takes, then passed on to the region below (found by
 * walking the memory tree without the overlays) or dropped with an error
 * response (MEMTX_ERROR: a CPU takes an external abort, a DMA its error
 * path) and logged in the firewall's _GLB logger. Ranges left open, and
 * firewalls whose regions all have ENABLE 0, cost nothing; a restrictive
 * region over RAM makes that RAM slow (I/O, executed one instruction a block).
 *
 * The check, per firewall (TRM 3.2.4.2.1): no enabled region (ENABLE
 * 0xA): code 1, "All regions are disabled", when some region's ENABLE is
 * neither 0 nor 0xA, else pass (a reading, fwl_armed(): every CONTROL
 * resets to 0 in the workbook, the boot ROM runs before any firewall is
 * set, and U-Boot's remove_fwl_configs and TI's SBL "remove" a firewall by
 * writing CONTROL 0 to every region); a transaction crossing 4 KB: code 8;
 * the foreground region holding the address, else the background one,
 * else code 2; a Priv-ID slot with the master's Priv-ID or 0xC3, else
 * code 3; with CACHE_MODE 0, a CACHEABLE bit of the master's world (user
 * or supervisor: "either the user cacheable permission or the supervisor
 * cacheable permission") passes ("the firewall ignores the read and write
 * checks for any transaction (cacheable or not)"), and a cacheable
 * transaction without one gets code 4; then the slot's read or write bit
 * for the master's secure/privilege, else code 6 or 7. A channelized
 * firewall: the channel at the address, disabled: pass ("the transaction
 * is passed through unmodified"); crossing the channel (or, where a
 * cover row guards only the first chan_len bytes of each channel's
 * block, those bytes): code 8; then the slots. The DRUs' channelized
 * firewalls (304, 368, 400, 432, 464) guard, besides the appendix's
 * DRU_ATOMIC channels, each channel's CHRT_CTL and CHRT_SWTRIG and its
 * three nonatomic submission sets (TRM 10.4.3.6; rows added by
 * scripts/ti-dmsc-gen-fwl.py, HW-VERIFY there); where the DRU's region
 * firewall covers the same word both must pass (fwl_check() evaluates
 * every cover row over the address).
 * Debug accesses (gdbstub, the monitor's) are not checked: QEMU's
 * debugger is no SoC master (a choice). The check-other master below is a
 * debug master (the debug subsystem's, a JTAG debugger's access) while
 * other-debug is set: with its Priv-ID in a slot, the slot's DEBUG bit of
 * the master's world and level passes it whatever the read and write bits
 * ("the firewall ignores the read and write checks for any debug
 * transactions"), and without it the slot gives code 5 ("Debug error"),
 * whatever the CACHEABLE bits (TRM 3.2.4.2.1's violation list: a "debug
 * access to non-debugable" region); DATA2 bit 11 logs it.
 * HW-VERIFY(bus): a debug access through a slot with a CACHEABLE bit and
 * no DEBUG bit (CACHE_MODE 0) is a code-5 error; TI: TRM 3.2.4.2.1 says a
 * CACHEABLE bit ignores the read and write checks "for any transaction"
 * and lists a debug access to a non-debugable region as a violation,
 * silent on which wins; check: on a board, from CCS through the DAP read
 * a region whose debugger slot has SEC_SUPV_CACHEABLE and no DEBUG bit,
 * then the _GLB HEADER1 CODE and DATA2 bit 11. A transaction is cacheable when
 * MemTxAttrs.cacheable is set: target/arm sets it for an A72 access
 * through a Normal inner write-back or write-through translation with
 * SCTLR.C set (instruction fetches: the translation alone); R5F (MPU),
 * DMA and qtest accesses are never cacheable.
 * HW-VERIFY(bus): an A72 access through a Normal inner write-back or
 * write-through mapping (data: SCTLR.C set) reaches the firewalls as a
 * cacheable transaction, any other access as non-cacheable; TI: TRM
 * 3.2.4.2.1 and Table 3-2 (DATA2.CACHEABLE) silent on which A72 accesses
 * are cacheable; check: on a board, TF-A reads a region with no C bit and
 * CACHE_MODE 0 through a Normal WB mapping and through a Device mapping,
 * then HEADER1.CODE and DATA2.CACHEABLE (bit 10).
 *
 * The master: its Route ID and Priv ID as the catch-all gives them
 * (ti_j784s4_unmod_who(): A72s Priv ID 1, R5s 96/97 and 212-217, the DMA
 * masters with Route IDs their appendix Priv IDs); MemTxAttrs.secure and
 * .user; for the masters whose ISC the model knows (eMMC0/1, the R5F
 * cores) all three as that ISC rewrites them (hw/misc/ti-k3-cbass-isc.c).
 * qtest's own accesses and those of no modelled master (monitor, DMA
 * without a Route ID) are not checked (so the qtests that act as a
 * TISCI host keep working), unless the property check-other is set: they
 * are then the master other-privid, other-secure, other-user (TIFS's by
 * default: Priv ID 202, secure, privileged), all settable at run time.
 * One exception with check-other off: on the firewalls of the property
 * qtest-host-fwls (default 4688, 4704, 6152, 6156) qtest's own accesses
 * are checked as a host's, the master qtest-host-privid, -secure, -user
 * (an A72 at EL1/EL2 non-secure by default: Priv ID 1, the TISCI priv-id
 * list's a72_non_secure_supervisor), all settable at run time. These are
 * the secure proxies' SEC_PROXY0_CFG_MMRS, CFG_RT and CFG_SCFG firewalls
 * (appendix sheet 005; channelized 4688 / 6152, one channel a thread's
 * RT page, and region based 4704 / 6156), which system firmware sets up
 * at boot as TIFS's, "tifs,rwcd" and "everyone,r" (TISCI 12.02.03 J784S4
 * Firewall Descriptions; channel 5 of 6152 the same with the slots
 * swapped): only TIFS writes a thread's setup, status and threshold, and
 * TIFS is the DMSC model, which uses the proxy's own interface
 * (hw/misc/ti-sec-proxy.c), never the bus. A qtest there plays a TISCI
 * host (tests/qtest/indep/ secproxy and tisci), and every master but TIFS
 * gets the same answer from those slots, so which host it plays does not
 * matter. The proxies' target data firewalls (4720 / 6264: a different
 * owner per thread) stay unchecked for qtest, which plays several hosts
 * there. TI's Linux ti-msgmgr.c and U-Boot k3-sec-proxy.c only read RT
 * and SCFG (a thread in error is reported and given up, never cleared).
 * HW-VERIFY(tisci): a host (A72, R5F) write to a secure proxy thread's RT THREAD_STATUS_j (writing 0 to clear ERROR) or THREAD_THR_j, or to SCFG THREAD_CTL_j, is blocked by TIFS's boot firewalls (code 7, logged in NAVSS0_MODSS_DMSC_GLB / MCU_NAVSS0_MODSS_DMSC_GLB) and only TIFS clears a thread's error; TI: TISCI 12.02.03 J784S4 Firewall Descriptions give 4688 channels 0-369 and 4704 region 0 (0x31140000-0x329FFFFF) "tifs,rwcd" / "everyone,r" (6152 / 6156 the same for MCU NAVSS0), TRM 10.2.6.2.6.5 says the error holds "until the status bit is cleared" and is silent on who clears it; check: from U-Boot on the EVM, on free thread 200 (in no TISCI allocation, so its direction is not known beforehand): md.l 0x324C8000 1 (RT STATUS; DIR bit 30), then put the thread in error the way its direction allows: DIR 0 (outbound) md.l 0x32CC8004 1 (a read of an outbound thread), DIR 1 (inbound) mw.l 0x32CC8004 0 (a write to an inbound thread); md.l 0x324C8000 1 (bit 31 set), mw.l 0x324C8000 0 (the write's error response may come back as an SError), md.l 0x324C8000 1 (bit 31 still set: the model is right) and md.l 0x45B0A024 5 (HEADER0 SRC_ID 4704 or 4688, DATA0 0x324C8000; DATA2 bits 13 WRITE and 9 PRIV set and bit 8 SECURE clear, from EL2 non-secure; record the rest of DATA2, whose PRIV_ID 7:0 Table 3-2 marks not used and whose ROUTEID is the model's reading)
 *
 * The _GLB loggers (TRM l.664-673, Table 3-2): on a violation, unless
 * CONTROL DISABLE_F, HEADER0 TYPE_F 1, SRC_ID the Firewall ID, DEST_ID
 * from DESTINATION_ID; HEADER1 CODE; DATA0/1 the address; DATA2 PRIV_ID,
 * SECURE, PRIV, CACHEABLE, DEBUG, READ, WRITE, ROUTEID; DATA3 BYTECNT; the
 * notification raised (masked by DISABLE_PEND) to the DMSC. One violation
 * is held until the notification clears (reading DATA3, or PEND_CLEAR);
 * later ones count in the property held-N only (a choice, as the null
 * error loggers of 3.2.5). PEND_SET sets the notification; reading
 * PEND_SET or PEND_CLEAR returns it.
 *
 * The CBASS_FW registers at 0x45000000 + 0x400 x ID (region i at +0x20 i:
 * CONTROL, PERMISSION_0-2, START_ADDRESS_L/H, END_ADDRESS_L/H; channel i
 * at +0x20 i: CONTROL, PERMISSION_0-2) read and write the DMSC's store;
 * firewall 639 (WKUP_SMS0_FWMGR_0) keeps them TIFS's.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/cutils.h"
#include "qapi/error.h"
#include "qapi/visitor.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/irq.h"
#include "migration/vmstate.h"
#include "system/memory.h"
#include "system/tcg.h"
#include "exec/translation-block.h"
#include "hw/core/cpu.h"
#include "target/arm/cpu.h"
#include "hw/arm/ti-j784s4-fwl.h"
#include "hw/arm/ti-j784s4-unmodelled.h"
#include "hw/misc/ti-k3-routeid.h"

#include "ti-j784s4-fwl.c.inc"

#define FWL_BASE        0x45000000ULL
#define FWL_VIEW_SIZE   0x00700000ULL
#define GLB_BASE        0x45b00000ULL
#define GLB_VIEW_SIZE   0x00100000ULL
#define GLB_SIZE        0x400

#define PRIVID_WILDCARD 0xc3
#define PRIVID_BLOCK    0xc5
#define CTL_ENABLED     0xa
#define CTL_BACKGROUND  0x100
#define CTL_CACHE_MODE  0x200

typedef struct TIJ784S4FwlView {
    hwaddr off;                 /* from FWL_BASE */
    uint32_t size;
    int fwl;                    /* DMSC index */
} TIJ784S4FwlView;

typedef struct FwlMaster {
    uint16_t routeid;
    uint8_t privid;
    bool secure, priv, navss0;
    bool cacheable;             /* MemTxAttrs.cacheable (A72 Normal WB/WT) */
    bool other;                 /* qtest, or no modelled master */
    bool qtest;                 /* qtest's own access */
    int a72_cluster;            /* -1: not an A72 */
    bool debug;                 /* a debug transaction (other-debug) */
    uint16_t initiator;         /* TI_K3_INITIATOR_*: 0 none */
} FwlMaster;

static const TIDmscFwl *fwl_of(TIJ784S4Fwl *s, int f)
{
    return &s->dmsc->soc_data->fwls[f];
}

static const uint32_t *fwl_regs(TIJ784S4Fwl *s, int f, uint32_t r)
{
    return &s->dmsc->fwl_regs[(s->dmsc->fwl_first[f] + r) *
                              TI_DMSC_FWL_WORDS];
}

static uint64_t reg_start(const uint32_t *w)
{
    return ((uint64_t)w[5] << 32) | (w[4] & ~0xfffU);
}

static uint64_t reg_end(const uint32_t *w)
{
    return ((uint64_t)w[7] << 32) | w[6] | 0xfff;
}

/*
 * A region based firewall none of whose regions is enabled: "armed" (it
 * blocks every access, code 1 "No region enabled", TRM 3.2.4.2.1) when a
 * region's ENABLE field holds a value other than 0 and 0xA; with every
 * ENABLE at 0 it passes everything.
 * HW-VERIFY(bus): a firewall whose regions all have CONTROL.ENABLE 0 passes
 * every access, and one with no ENABLE at 0xA but some ENABLE neither 0 nor
 * 0xA blocks with code 1; TI: TRM 3.2.4.2.1 lists "All regions are disabled"
 * as a violation (code 1) without exception, yet every CONTROL resets to 0
 * (workbook), the boot ROM runs before any firewall is set, and TI's U-Boot
 * (arch/arm/mach-k3/r5/common.c remove_fwl_regions, control = 0, run on
 * firewall 1050 MCU MSRAM among others) and PDK SBL (sbl_sci_client.c
 * l.656-662) disable every region, background too, then go on using the
 * memory; check: on a board, set firewall 1050 region 1 CONTROL to 0x0 and
 * then to 0x5 by TISCI_MSG_SET_FWL_REGION (the other 7 regions 0), read
 * 0x41C00100 from an A72 each time and read the MCU _GLB logger's HEADER1
 * CODE.
 */
static bool fwl_armed(TIJ784S4Fwl *s, int f)
{
    const TIDmscFwl *d = fwl_of(s, f);

    for (uint32_t r = 0; r < d->regions; r++) {
        if (fwl_regs(s, f, r)[0] & 0xf) {
            return true;
        }
    }
    return false;
}

/* NAVSS0's own masters (Route IDs of the model's NAVSS0 DMA) */
static bool navss0_route(uint16_t rid)
{
    return rid == 160 || (rid >= 168 && rid <= 171) || rid == 200;
}

static void fwl_master(TIJ784S4Fwl *s, MemTxAttrs attrs, bool write,
                       FwlMaster *m, TIK3CbassErrInfo *e, GString *line)
{
    TIJ784S4WhoKind who = ti_j784s4_unmod_who(line, attrs, write, e);

    m->a72_cluster = -1;
    m->debug = false;
    m->navss0 = false;
    m->other = false;
    m->qtest = who == TI_J784S4_WHO_QTEST;
    m->cacheable = false;
    if (who == TI_J784S4_WHO_DMA || who == TI_J784S4_WHO_CPU) {
        m->routeid = e->routeid;
        m->privid = e->privid;
        /* as the master's ISC left them (ti_j784s4_unmod_who()) */
        m->secure = e->secure;
        m->priv = e->priv;
        m->cacheable = attrs.cacheable;
        m->navss0 = who == TI_J784S4_WHO_DMA && navss0_route(e->routeid);
        if (who == TI_J784S4_WHO_CPU && current_cpu) {
            ARMCPU *cpu = ARM_CPU(current_cpu);

            if (arm_feature(&cpu->env, ARM_FEATURE_AARCH64)) {
                m->a72_cluster = (cpu->mp_affinity >> 8) & 0xff;
            }
        }
    } else {
        m->other = true;
        m->routeid = 0;
        m->privid = s->other_privid;
        m->secure = s->other_secure;
        m->priv = !s->other_user;
        m->debug = s->other_debug;
        e->debug = m->debug;
        e->privid = m->privid;
        e->secure = m->secure;
        e->priv = m->priv;
    }
    /*
     * A master with no Route ID the firewalls tell apart (DRU0): the
     * other master's Priv-ID, secure and privilege; checked on its own
     * initiator firewall (fwl_check()).
     * HW-VERIFY(bus): a DRU0 transfer carries one fixed Priv-ID, secure and privileged, the model's other-privid (TIFS's 202 by default); TI: the appendix ISC and Priv ID sheet (003-isc-and-priv-id) has no DRU row and the Route ID sheet (008-route-id) no DRU Route ID, the initiator firewall sheet (004) gives firewall 284 (3 regions, DRU_0_MSMC, every address); whether a DRU transfer carries its submitter's Priv-ID or a fixed one is not said; check: on the EVM enable 284 region 0 over every address with one slot for a Priv-ID other than the submitter's, run a DRU0 TR copy, read HEADER0/1 and DATA2 of COMPUTE_CLUSTERHP0 DRU0_FW GLB (0x45BC7000)
     */
    m->initiator = 0;
    if (ti_k3_initiator_get(attrs, &m->initiator)) {
        m->qtest = false;
    }
}

/* qtest as the host of qtest-host-fwls (see the head of this file) */
static void fwl_as_host(TIJ784S4Fwl *s, FwlMaster *m, TIK3CbassErrInfo *e)
{
    m->privid = s->host_privid;
    m->secure = s->host_secure;
    m->priv = !s->host_user;
    e->privid = m->privid;
    e->secure = m->secure;
    e->priv = m->priv;
}

static bool fwl_host_checked(TIJ784S4Fwl *s, uint16_t id)
{
    for (guint i = 0; s->host_fwls && i < s->host_fwls->len; i++) {
        if (g_array_index(s->host_fwls, uint16_t, i) == id) {
            return true;
        }
    }
    return false;
}

static bool path_taken(const TIJ784S4FwlCover *c, const FwlMaster *m)
{
    switch (c->path) {
    case TI_J784S4_FWL_PATH_NAVSS0:
        return m->navss0;
    case TI_J784S4_FWL_PATH_A72SS0:
        return m->a72_cluster == 0;
    case TI_J784S4_FWL_PATH_A72SS1:
        return m->a72_cluster == 1;
    case TI_J784S4_FWL_PATH_DRU0:
        return m->initiator == TI_K3_INITIATOR_DRU0;
    default:
        return true;
    }
}

/*
 * Slots of one region or channel: 0 pass, else the violation code.
 * HW-VERIFY(bus): a slot's C bit of either level (user or supervisor) of the master's world, with CACHE_MODE 0, opens the read and write checks for every access of that world, cacheable or not, and a cacheable access with neither C bit set gets code 4; TI: TRM 3.2.4.2.1 lets a cacheable access into the region when the user or the supervisor cacheable bit is set and, for a region made cacheable by its y_CACHEABLE bit, skips the read and write checks for every transaction whether cacheable or not, silent
 on whether the other level's bit makes the region cacheable for a non-cacheable access; check: on a board, slot A72 with secure supervisor W and SEC_USER_CACHEABLE only, CACHE_MODE 0, read the word from TF-A with the MMU off, and then with no C bit read it through a Normal write-back mapping and read HEADER1.CODE.
 */
static int fwl_slots(TIJ784S4Fwl *s, int f, const uint32_t *w, bool write,
                     const FwlMaster *m)
{
    int code = 3;
    unsigned group = m->secure ? (m->priv ? 0 : 4) : (m->priv ? 8 : 12);
    unsigned world = m->secure ? 0 : 8;
    bool cache_check = !(w[0] & CTL_CACHE_MODE);

    for (unsigned k = 0; k < fwl_of(s, f)->slots && k < 3; k++) {
        uint32_t p = w[1 + k];
        uint8_t id = p >> 16;
        unsigned bits = (p >> group) & 0xf;
        /* the C bit of the world's supervisor (bit 2) or user (bit 6) */
        bool c = (p >> world) & 0x44;

        if (id == PRIVID_BLOCK || (id != PRIVID_WILDCARD && id != m->privid)) {
            continue;
        }
        if (m->debug) {
            /* the DEBUG bit (bit 3 of the group): read/write unchecked */
            if (bits & 8) {
                return 0;
            }
            code = code == 3 ? 5 : code;
            continue;
        }
        if (cache_check && c) {
            return 0;
        }
        if (cache_check && m->cacheable) {
            code = code == 3 ? 4 : code;
            continue;
        }
        if (bits & (write ? 1 : 2)) {
            return 0;
        }
        if (code == 3) {
            code = write ? 7 : 6;
        }
    }
    return code;
}

/*
 * HW-VERIFY(bus): CONTROL.CACHE_MODE 1 skips the cacheable check and 0
 * enables it (TRM 3.2.4.2.1), which with TI's after-boot CONTROL 0xA
 * (CACHE_MODE 0 on nearly every region, PDK safety_checkers_regcfg.h)
 * makes a cacheable access to a region without a C bit a code-4 error;
 * TI: TRM 3.2.4.2.1 "Setting to 0x1 ... CACHE_MODE bit ignores cacheable
 * check", the register workbook's CBASS_FW_REGION_i_CONTROL[9] "Set to 1
 * to check cache permissions. Set to 0 to ignore cache permissions": the
 * two disagree; check: on an EVM, by TISCI give one MSMC region (5140) a
 * slot with read/write and no C bit, CACHE_MODE 0, read it from an A72
 * through a Normal write-back mapping, then with CACHE_MODE 1, and read
 * the _GLB HEADER1 CODE each time.
 * HW-VERIFY(bus): a region or channel has 3 Priv-ID slots where the
 * appendix and workbook give 3 (every NAVSS channelized firewall
 * included); TI: TRM 3.2.4.2.2 "only 1 Priv-ID slot is provided for each
 * Channelized firewall" (Figure 3-9), workbook CH_i_PERMISSION_0-2 and
 * appendix 006 "3"; check: on an EVM TISCI_MSG_SET_FWL_REGION (0x9000) of
 * 4320 channel 100 with three different Priv-IDs, then GET (0x9001).
 * HW-VERIFY(bus): a decoded channel whose CONTROL.ENABLE is not 0xA passes
 * every access; TI: TRM 3.2.4.2.2.1 says a transaction whose "region is
 * not decoded during the firewall check" is "passed through unmodified",
 * silent on a decoded channel not enabled; check: on an EVM
 * after boot read ring 900's FIFO window (0x38000000 + 0x1000 x 900) from
 * the A72 and read NAVSS_UDMASS_DMSC_GLB HEADER1.
 * HW-VERIFY(bus): an access that crosses its channel's end (or a 4 KB
 * boundary) gets code 8, "4KB crossing error"; TI: Table 3-2 code 8 is the
 * 4 KB crossing, TRM 3.2.4.2.2.1 silent on a channel-crossing access;
 * check: from an R5F, an 8-byte access at the last 4 bytes of 4320
 * channel 60's page, then HEADER1.CODE.
 * HW-VERIFY(bus): 6244's channels cover 48 x 4 KB of MCU TCHANRT
 * (0x2AA00000-0x2AA2FFFF, appendix 006), while its region based twin 6248
 * region 4 resets to 0x2AA00000-0x2AA3FFFF; an access to 0x2AA30000-
 * 0x2AA3FFFF is in no 6244 channel and passes the channelized check; TI:
 * appendix 006 48 channels, workbook 6248 r4 0x40000 long, TRM silent;
 * check: md.l 0x2AA30000 from U-Boot and look for a violation logged in
 * MCU_NAVSS0_MODSS_DMSC_GLB (0x45B04000).
 * HW-VERIFY(bus): an access matching two enabled foreground regions, or
 * no foreground and two background regions, is blocked with code 2; TI:
 * TRM 3.2.4.1 "A firewall error will result in case a memory transaction
 * is made to the improper overlap regions", 3.2.4.2.1 Note "a software
 * mistake", neither gives the code (the model's choice: 2, as no single
 * region decides); check: on an EVM, by TISCI give firewall 1050 regions
 * 2 and 3 the same 4 KB of MCU MSRAM as foreground, read it from an A72
 * and read the MCU _GLB HEADER1 CODE.
 */
static int fwl_eval(TIJ784S4Fwl *s, const TIJ784S4FwlCover *c, int f,
                    hwaddr a, unsigned size, bool write, const FwlMaster *m)
{
    const TIDmscFwl *d = fwl_of(s, f);

    if (c->chan_size) {
        uint64_t rel = a - c->lo;
        uint32_t ch = c->chan_first + rel / c->chan_size;
        uint32_t span = c->chan_len ? c->chan_len : c->chan_size;
        const uint32_t *w;

        if (ch >= d->regions || rel % c->chan_size >= span) {
            return 0;
        }
        w = fwl_regs(s, f, ch);
        if ((w[0] & 0xf) != CTL_ENABLED) {
            return 0;
        }
        if (rel % c->chan_size + size > span ||
            (a & 0xfff) + size > 0x1000) {
            return 8;
        }
        return fwl_slots(s, f, w, write, m);
    } else {
        const uint32_t *fg = NULL, *bg = NULL;
        int nfg = 0, nbg = 0;
        bool any = false;

        for (uint32_t r = 0; r < d->regions; r++) {
            const uint32_t *w = fwl_regs(s, f, r);

            if ((w[0] & 0xf) != CTL_ENABLED) {
                continue;
            }
            any = true;
            /* c->local: see TIJ784S4FwlCover and the generator's VPAC_LOCAL */
            if (a - c->local < reg_start(w) || a - c->local > reg_end(w)) {
                continue;
            }
            if (w[0] & CTL_BACKGROUND) {
                bg = bg ? bg : w;
                nbg++;
            } else {
                fg = fg ? fg : w;
                nfg++;
            }
        }
        if (!any) {
            return fwl_armed(s, f) ? 1 : 0;
        }
        if ((a & 0xfff) + size > 0x1000) {
            return 8;
        }
        if (!fg && !bg) {
            return 2;
        }
        /* two of a kind over the address (TRM 3.2.4.1): an error */
        if (nfg > 1 || (!fg && nbg > 1)) {
            return 2;
        }
        return fwl_slots(s, f, fg ? fg : bg, write, m);
    }
}

static void glb_update(TIJ784S4Fwl *s, int g)
{
    TIJ784S4FwlGlbState *l = &s->glb[g];

    qemu_set_irq(s->glb_irq[g], l->pend && !(l->control & 2));
}

static void glb_log(TIJ784S4Fwl *s, int g, uint16_t id, int code,
                    hwaddr a, unsigned size, bool write,
                    const TIK3CbassErrInfo *e, const FwlMaster *m)
{
    TIJ784S4FwlGlbState *l;

    if (g < 0) {
        return;
    }
    l = &s->glb[g];
    if (l->control & 1) {
        return;                 /* DISABLE_F: "logging is disabled" */
    }
    if (l->pend) {
        l->held++;
        s->held++;
        return;
    }
    l->log[0] = 1u << 24 | (uint32_t)id << 8 | (l->dest_id & 0xff);
    l->log[1] = (uint32_t)code << 16;
    l->log[2] = (uint32_t)a;
    l->log[3] = (a >> 32) & 0xffff;
    l->log[4] = m->privid | m->secure << 8 | m->priv << 9 |
                (m->cacheable ? 1u << 10 : 0) | (e->debug ? 1u << 11 : 0) | (!write) << 12 | write << 13 |
                (uint32_t)(m->routeid & 0xfff) << 16;
    l->log[5] = size & 0x3ff;
    l->pend = true;
    glb_update(s, g);
}

static const char *const fwl_codes[] = {
    "", "no region enabled", "no region holds the address",
    "Priv-ID not authorized", "cacheable error", "debug error",
    "read error", "write error", "4KB crossing",
};

/* Every firewall the access crosses: MEMTX_OK or MEMTX_ERROR. */
static MemTxResult fwl_check(TIJ784S4Fwl *s, hwaddr a, unsigned size,
                             bool write, MemTxAttrs attrs)
{
    const int n = ARRAY_SIZE(j784s4_fwl_cover);
    TIK3CbassErrInfo e = { .addr = a, .write = write, .bytecnt = size };
    FwlMaster m;
    int lo = 0, hi = n - 1, j = -1;
    bool as_host, counted = false;

    if (attrs.debug) {
        return MEMTX_OK;
    }
    fwl_master(s, attrs, write, &m, &e, NULL);
    as_host = m.other && !s->check_other && m.qtest &&
              s->host_fwls && s->host_fwls->len;
    if (m.other && !s->check_other && !as_host && !m.initiator) {
        return MEMTX_OK;
    }
    if (as_host) {
        fwl_as_host(s, &m, &e);
    } else {
        s->checked++;
    }
    while (lo <= hi) {
        int mid = (lo + hi) / 2;

        if (j784s4_fwl_cover[mid].lo <= a) {
            j = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    for (; j >= 0 && s->cover_maxhi[j] >= a; j--) {
        const TIJ784S4FwlCover *c = &j784s4_fwl_cover[j];
        int f = s->cover_fwl[j], code;

        if (f < 0 || a > c->hi || !path_taken(c, &m) ||
            (as_host && !fwl_host_checked(s, c->id)) ||
            /* a tagged master unchecked elsewhere: its own firewall only */
            (m.initiator && !s->check_other &&
             c->path == TI_J784S4_FWL_PATH_ALL)) {
            continue;
        }
        if (as_host && !counted) {
            /* qtest counts once, and only on the listed firewalls */
            s->checked++;
            counted = true;
        }
        code = fwl_eval(s, c, f, a, size, write, &m);
        if (code) {
            g_autoptr(GString) who = g_string_new(NULL);

            fwl_master(s, attrs, write, &m, &e, who);
            if (as_host) {
                fwl_as_host(s, &m, &e);
                g_string_append(who, " as a host");
            }
            s->blocked++;
            qemu_log_mask(LOG_GUEST_ERROR,
                          "ti-j784s4-fwl: firewall %u blocked %s of %u at "
                          "0x%" HWADDR_PRIx " by %s: code %d (%s)\n",
                          c->id, write ? "write" : "read", size, a, who->str,
                          code, fwl_codes[code]);
            glb_log(s, c->glb, c->id, code, a, size, write, &e, &m);
            return MEMTX_ERROR;
        }
    }
    return MEMTX_OK;
}

/*
 * The region an address reaches without the overlays: the memory tree's
 * own order (subregions by priority, aliases followed, a container's gaps
 * falling through), as the flat view renders it.
 */
static MemoryRegion *fwl_below(TIJ784S4Fwl *s, MemoryRegion *mr, hwaddr a,
                               hwaddr *off)
{
    MemoryRegion *sub;

    while (mr->alias) {
        a += mr->alias_offset;
        mr = mr->alias;
    }
    QTAILQ_FOREACH(sub, &mr->subregions, subregions_link) {
        MemoryRegion *r;

        if (sub == &s->ovl || !sub->enabled || a < sub->addr ||
            !int128_lt(int128_make64(a - sub->addr), sub->size)) {
            continue;
        }
        r = fwl_below(s, sub, a - sub->addr, off);
        if (r) {
            return r;
        }
    }
    if (mr->terminates) {
        *off = a;
        return mr;
    }
    return NULL;
}

static MemTxResult fwl_pass(TIJ784S4Fwl *s, hwaddr a, uint64_t *data,
                            unsigned size, bool write, MemTxAttrs attrs)
{
    hwaddr off;
    MemoryRegion *mr = fwl_below(s, s->root, a, &off);
    MemOp op = size_memop(size) | MO_LE;

    if (!mr) {
        return MEMTX_DECODE_ERROR;
    }
    /*
     * A memory-only access (MemTxAttrs.memory: ring memory, UDMAP and
     * SA2UL data) the firewalls let through goes on only to RAM, as
     * physmem.c's flatview_access_allowed() would have refused it without
     * the overlay.
     */
    if (attrs.memory && !memory_region_is_ram(mr)) {
        return MEMTX_ACCESS_ERROR;
    }
    if (memory_region_is_ram(mr) && !memory_region_is_ram_device(mr)) {
        uint8_t *p = (uint8_t *)memory_region_get_ram_ptr(mr) + off;

        if (!write) {
            *data = ldn_le_p(p, size);
        } else if (!mr->readonly && !mr->rom_device) {
            stn_le_p(p, size, *data);
            memory_region_set_dirty(mr, off, size);
            if (tcg_enabled()) {
                ram_addr_t ra = memory_region_get_ram_addr(mr) + off;

                tb_invalidate_phys_range(current_cpu, ra, ra + size - 1);
            }
        }
        return MEMTX_OK;
    }
    if (size > 1 && mr->ops) {
        unsigned max = mr->ops->valid.max_access_size ?: 4;

        /*
         * The overlay takes up to 8 bytes, unaligned; the device below may
         * take less (the secure proxy's 4): what the flat view would have
         * split, split here, low half first (little endian).
         */
        if (size > max || (!mr->ops->valid.unaligned && (off & (size - 1)))) {
            unsigned h = size / 2;
            uint64_t lo = *data & MAKE_64BIT_MASK(0, h * 8);
            uint64_t hi = *data >> (h * 8);
            MemTxResult r;

            r = fwl_pass(s, a, &lo, h, write, attrs);
            r |= fwl_pass(s, a + h, &hi, h, write, attrs);
            if (!write) {
                *data = lo | (hi << (h * 8));
            }
            return r;
        }
    }
    return write ? memory_region_dispatch_write(mr, off, *data, op, attrs)
                 : memory_region_dispatch_read(mr, off, data, op, attrs);
}

static MemTxResult ovl_read(void *opaque, hwaddr addr, uint64_t *data,
                            unsigned size, MemTxAttrs attrs)
{
    TIJ784S4FwlOvl *o = opaque;
    MemTxResult r = fwl_check(o->s, o->base + addr, size, false, attrs);

    *data = 0;
    return r == MEMTX_OK ? fwl_pass(o->s, o->base + addr, data, size, false,
                                    attrs) : r;
}

static MemTxResult ovl_write(void *opaque, hwaddr addr, uint64_t data,
                             unsigned size, MemTxAttrs attrs)
{
    TIJ784S4FwlOvl *o = opaque;
    MemTxResult r = fwl_check(o->s, o->base + addr, size, true, attrs);

    return r == MEMTX_OK ? fwl_pass(o->s, o->base + addr, &data, size, true,
                                    attrs) : r;
}

static const MemoryRegionOps ovl_ops = {
    .read_with_attrs = ovl_read,
    .write_with_attrs = ovl_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8, .unaligned = true },
    .impl = { .min_access_size = 1, .max_access_size = 8, .unaligned = true },
};

/* A region or channel open to every master: no check needed. */
static bool open_to_all(TIJ784S4Fwl *s, int f, const uint32_t *w)
{
    if (!w) {
        return false;
    }
    for (unsigned k = 0; k < fwl_of(s, f)->slots && k < 3; k++) {
        uint32_t p = w[1 + k];

        if ((p >> 16 & 0xff) != PRIVID_WILDCARD) {
            continue;
        }
        /* CACHE_MODE 0: a C bit opens its world, a cacheable access needs it */
        if (w[0] & CTL_CACHE_MODE ? (p & 0x3333) == 0x3333 :
            (p & 0x44) && (p & 0x4400)) {
            return true;
        }
    }
    return false;
}

typedef struct FwlRange {
    uint64_t lo, hi;
} FwlRange;

static void add_range(GArray *a, uint64_t lo, uint64_t hi)
{
    FwlRange *last = a->len ? &g_array_index(a, FwlRange, a->len - 1) : NULL;

    if (last && lo <= last->hi + 1) {
        last->hi = MAX(last->hi, hi);
    } else {
        FwlRange r = { lo, hi };

        g_array_append_val(a, r);
    }
}

static gint cmp_u64(gconstpointer a, gconstpointer b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;

    return x < y ? -1 : x > y;
}

/* The ranges of firewall f an access may be blocked in. */
static GArray *fwl_need(TIJ784S4Fwl *s, int f)
{
    GArray *need = g_array_new(false, false, sizeof(FwlRange));
    GArray *cov = s->covers[f];
    const TIDmscFwl *d = fwl_of(s, f);
    bool any = false;

    if (!s->enforce || !cov || !cov->len) {
        return need;
    }
    for (uint32_t r = 0; r < d->regions && !any; r++) {
        any = (fwl_regs(s, f, r)[0] & 0xf) == CTL_ENABLED;
    }
    if (!any) {
        /* region based, armed with no region enabled: code 1 everywhere */
        if (d->kind != TI_DMSC_FWL_CHANNEL && fwl_armed(s, f)) {
            for (guint i = 0; i < cov->len; i++) {
                const TIJ784S4FwlCover *c =
                    &j784s4_fwl_cover[g_array_index(cov, int, i)];

                if (!c->chan_size) {
                    add_range(need, c->lo, c->hi);
                }
            }
        }
        return need;
    }
    for (guint i = 0; i < cov->len; i++) {
        const TIJ784S4FwlCover *c =
            &j784s4_fwl_cover[g_array_index(cov, int, i)];

        if (c->chan_size) {
            uint64_t nch = (c->hi - c->lo + 1) / c->chan_size;

            for (uint64_t k = 0; k < nch && c->chan_first + k < d->regions;
                 k++) {
                const uint32_t *w = fwl_regs(s, f, c->chan_first + k);

                if ((w[0] & 0xf) == CTL_ENABLED && !open_to_all(s, f, w)) {
                    add_range(need, c->lo + k * c->chan_size,
                              c->lo + k * c->chan_size +
                              (c->chan_len ? c->chan_len : c->chan_size) - 1);
                }
            }
            continue;
        }
        /* region based: piecewise over the enabled regions' bounds */
        g_autoptr(GArray) cut = g_array_new(false, false, sizeof(uint64_t));
        uint64_t x = c->lo;

        g_array_append_val(cut, x);
        for (uint32_t r = 0; r < d->regions; r++) {
            const uint32_t *w = fwl_regs(s, f, r);
            uint64_t b[2] = { reg_start(w) + c->local,
                              reg_end(w) + 1 + c->local };

            if ((w[0] & 0xf) != CTL_ENABLED) {
                continue;
            }
            for (int k = 0; k < 2; k++) {
                if (b[k] > c->lo && b[k] <= c->hi) {
                    g_array_append_val(cut, b[k]);
                }
            }
        }
        g_array_sort(cut, cmp_u64);
        for (guint k = 0; k < cut->len; k++) {
            uint64_t a = g_array_index(cut, uint64_t, k);
            uint64_t e = k + 1 < cut->len ?
                         g_array_index(cut, uint64_t, k + 1) - 1 : c->hi;
            const uint32_t *fg = NULL, *bg = NULL;
            int nfg = 0, nbg = 0;

            if (e < a) {
                continue;
            }
            for (uint32_t r = 0; r < d->regions; r++) {
                const uint32_t *w = fwl_regs(s, f, r);

                if ((w[0] & 0xf) != CTL_ENABLED ||
                    a < reg_start(w) + c->local ||
                    a > reg_end(w) + c->local) {
                    continue;
                }
                if (w[0] & CTL_BACKGROUND) {
                    bg = bg ? bg : w;
                    nbg++;
                } else {
                    fg = fg ? fg : w;
                    nfg++;
                }
            }
            /* an improper overlap is code 2 however open (fwl_eval) */
            if (nfg > 1 || (!fg && nbg > 1) ||
                !open_to_all(s, f, fg ? fg : bg)) {
                add_range(need, a, e);
            }
        }
    }
    return need;
}

static void fwl_rebuild(TIJ784S4Fwl *s, int f)
{
    g_autoptr(GArray) need = fwl_need(s, f);
    GPtrArray *old = s->ovls[f];
    bool same = old && old->len == need->len;

    for (guint i = 0; same && i < need->len; i++) {
        TIJ784S4FwlOvl *o = g_ptr_array_index(old, i);
        FwlRange *r = &g_array_index(need, FwlRange, i);

        same = o->base == r->lo &&
               int128_get64(o->mr.size) == r->hi - r->lo + 1;
    }
    if (same || (!old && !need->len)) {
        return;
    }
    memory_region_transaction_begin();
    if (old) {
        for (guint i = 0; i < old->len; i++) {
            TIJ784S4FwlOvl *o = g_ptr_array_index(old, i);

            /*
             * Not freed: the flat views still in RCU use point at it
             * (freeing here crashed under load). Kept disabled for good:
             * a few hundred bytes a change.
             */
            memory_region_del_subregion(&s->ovl, &o->mr);
        }
        g_ptr_array_set_size(old, 0);
    } else {
        old = s->ovls[f] = g_ptr_array_new();
    }
    for (guint i = 0; i < need->len; i++) {
        FwlRange *r = &g_array_index(need, FwlRange, i);
        TIJ784S4FwlOvl *o = g_new0(TIJ784S4FwlOvl, 1);
        g_autofree char *name = g_strdup_printf("fwl-%u-%u",
                                                fwl_of(s, f)->id, i);

        o->s = s;
        o->base = r->lo;
        memory_region_init_io(&o->mr, OBJECT(s), &ovl_ops, o, name,
                              r->hi - r->lo + 1);
        o->mr.disable_reentrancy_guard = true;
        /* memory-only DMA (rings, UDMAP data) reaches the check too */
        o->mr.memory_guard = true;
        memory_region_add_subregion(&s->ovl, r->lo, &o->mr);
        g_ptr_array_add(old, o);
    }
    memory_region_transaction_commit();
}

void ti_j784s4_fwl_notify(void *opaque, int fwl)
{
    TIJ784S4Fwl *s = opaque;

    if (!s->covers) {
        return;
    }
    if (fwl >= 0) {
        fwl_rebuild(s, fwl);
        return;
    }
    memory_region_transaction_begin();
    for (uint32_t f = 0; f < s->num_fwls; f++) {
        fwl_rebuild(s, f);
    }
    memory_region_transaction_commit();
}

/*
 * An access a device issues for a master inside the model (a NAVSS proxy's
 * target burst, TRM 10.2.5.2.7, carrying the host's attributes): checked
 * as the overlays check a bus access (fwl_check()), logged the same way.
 */
MemTxResult ti_j784s4_fwl_access(void *opaque, hwaddr a, unsigned size,
                                 bool write, MemTxAttrs attrs)
{
    TIJ784S4Fwl *s = opaque;

    if (!s->enforce || !s->cover_fwl) {
        return MEMTX_OK;
    }
    return fwl_check(s, a, size, write, attrs);
}

bool ti_j784s4_fwl_creds(void *opaque, MemTxAttrs attrs, bool write,
                         hwaddr a, TIK3CbassIscAttrs *c)
{
    TIJ784S4Fwl *s = opaque;
    TIK3CbassErrInfo e = { .addr = a, .write = write };
    FwlMaster m;

    fwl_master(s, attrs, write, &m, &e, NULL);
    if (m.other && !s->check_other) {
        return false;
    }
    c->privid = m.privid;
    c->secure = m.secure;
    c->priv = m.priv;
    return true;
}

void ti_j784s4_fwl_set_bypass(TIJ784S4Fwl *s, bool bypass)
{
    if (!s->covers) {
        return;
    }
    memory_region_transaction_begin();
    memory_region_set_enabled(&s->ovl, !bypass);
    memory_region_transaction_commit();
}

void ti_j784s4_fwl_module_reset(TIJ784S4Fwl *s, const char *glb,
                                uint16_t lo, uint16_t hi)
{
    for (uint32_t g = 0; g < s->num_glb && g < ARRAY_SIZE(j784s4_fwl_glbs);
         g++) {
        if (!strcmp(j784s4_fwl_glbs[g].name, glb)) {
            s->held -= s->glb[g].held;
            memset(&s->glb[g], 0, sizeof(s->glb[g]));
            glb_update(s, g);
        }
    }
    ti_dmsc_fwl_module_reset(s->dmsc, lo, hi);
}

/* CBASS_FW register view */

static int fwview_find(TIJ784S4Fwl *s, hwaddr off)
{
    int lo = 0, hi = (int)s->num_fwview - 1, j = -1;

    while (lo <= hi) {
        int mid = (lo + hi) / 2;

        if (s->fwviews[mid].off <= off) {
            j = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    if (j < 0 || off >= s->fwviews[j].off + s->fwviews[j].size) {
        return -1;
    }
    return j;
}

static uint64_t fwview_read(void *opaque, hwaddr off, unsigned size)
{
    TIJ784S4Fwl *s = opaque;
    int j = fwview_find(s, off);
    hwaddr rel;

    if (j < 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-fwl: read of no firewall "
                      "register at 0x%" HWADDR_PRIx "\n", (hwaddr)(FWL_BASE + off));
        return 0;
    }
    rel = off - s->fwviews[j].off;
    return ti_dmsc_fwl_reg_read(s->dmsc, s->fwviews[j].fwl, rel / 0x20,
                                (rel % 0x20) / 4);
}

static void fwview_write(void *opaque, hwaddr off, uint64_t val,
                         unsigned size)
{
    TIJ784S4Fwl *s = opaque;
    int j = fwview_find(s, off);
    hwaddr rel;

    if (j < 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-fwl: write to no firewall "
                      "register at 0x%" HWADDR_PRIx "\n", (hwaddr)(FWL_BASE + off));
        return;
    }
    rel = off - s->fwviews[j].off;
    ti_dmsc_fwl_reg_write(s->dmsc, s->fwviews[j].fwl, rel / 0x20,
                          (rel % 0x20) / 4, val);
}

static const MemoryRegionOps fwview_ops = {
    .read = fwview_read,
    .write = fwview_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

/* _GLB loggers */

static int glb_find(hwaddr off)
{
    for (unsigned i = 0; i < ARRAY_SIZE(j784s4_fwl_glbs); i++) {
        hwaddr b = j784s4_fwl_glbs[i].base - GLB_BASE;

        if (off >= b && off < b + GLB_SIZE) {
            return i;
        }
    }
    return -1;
}

static uint64_t glb_read(void *opaque, hwaddr off, unsigned size)
{
    TIJ784S4Fwl *s = opaque;
    int g = glb_find(off);
    TIJ784S4FwlGlbState *l;
    hwaddr r;

    if (g < 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-fwl: read of no _GLB "
                      "logger at 0x%" HWADDR_PRIx "\n", (hwaddr)(GLB_BASE + off));
        return 0;
    }
    l = &s->glb[g];
    r = off - (j784s4_fwl_glbs[g].base - GLB_BASE);
    switch (r) {
    case 0x00:
        return j784s4_fwl_glbs[g].pid;
    case 0x04:
        return l->dest_id;
    case 0x20:
        return l->control;
    case 0x24 ... 0x34:
        return l->log[(r - 0x24) / 4];
    case 0x38: {
        uint32_t v = l->log[5];

        /* "automatically cleared when ... DATA3 register is read" */
        l->pend = false;
        glb_update(s, g);
        return v;
    }
    case 0x40:
    case 0x44:
        return l->pend && !(l->control & 2);
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-fwl: %s +0x%" HWADDR_PRIx
                      " is no register\n", j784s4_fwl_glbs[g].name, r);
        return 0;
    }
}

static void glb_write(void *opaque, hwaddr off, uint64_t val, unsigned size)
{
    TIJ784S4Fwl *s = opaque;
    int g = glb_find(off);
    TIJ784S4FwlGlbState *l;
    hwaddr r;

    if (g < 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-fwl: write to no _GLB "
                      "logger at 0x%" HWADDR_PRIx "\n", (hwaddr)(GLB_BASE + off));
        return;
    }
    l = &s->glb[g];
    r = off - (j784s4_fwl_glbs[g].base - GLB_BASE);
    switch (r) {
    case 0x04:
        l->dest_id = val & 0xff;
        break;
    case 0x20:
        l->control = val & 3;
        break;
    case 0x40:
        if (val & 1) {
            l->pend = true;
        }
        break;
    case 0x44:
        if (val & 1) {
            l->pend = false;
        }
        break;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-fwl: write to %s +0x%"
                      HWADDR_PRIx " (read-only or no register)\n",
                      j784s4_fwl_glbs[g].name, r);
        return;
    }
    glb_update(s, g);
}

static const MemoryRegionOps glb_ops = {
    .read = glb_read,
    .write = glb_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static bool fwl_get_bool(Object *obj, Error **errp, bool *p)
{
    return *p;
}

static bool get_other_secure(Object *obj, Error **errp)
{
    return fwl_get_bool(obj, errp, &TI_J784S4_FWL(obj)->other_secure);
}

static void set_other_secure(Object *obj, bool v, Error **errp)
{
    TI_J784S4_FWL(obj)->other_secure = v;
}

static bool get_check_other(Object *obj, Error **errp)
{
    return TI_J784S4_FWL(obj)->check_other;
}

static void set_check_other(Object *obj, bool v, Error **errp)
{
    TI_J784S4_FWL(obj)->check_other = v;
}

static bool get_other_user(Object *obj, Error **errp)
{
    return fwl_get_bool(obj, errp, &TI_J784S4_FWL(obj)->other_user);
}

static void set_other_user(Object *obj, bool v, Error **errp)
{
    TI_J784S4_FWL(obj)->other_user = v;
}

static bool get_other_debug(Object *obj, Error **errp)
{
    return fwl_get_bool(obj, errp, &TI_J784S4_FWL(obj)->other_debug);
}

static void set_other_debug(Object *obj, bool v, Error **errp)
{
    TI_J784S4_FWL(obj)->other_debug = v;
}

static bool get_host_secure(Object *obj, Error **errp)
{
    return fwl_get_bool(obj, errp, &TI_J784S4_FWL(obj)->host_secure);
}

static void set_host_secure(Object *obj, bool v, Error **errp)
{
    TI_J784S4_FWL(obj)->host_secure = v;
}

static bool get_host_user(Object *obj, Error **errp)
{
    return fwl_get_bool(obj, errp, &TI_J784S4_FWL(obj)->host_user);
}

static void set_host_user(Object *obj, bool v, Error **errp)
{
    TI_J784S4_FWL(obj)->host_user = v;
}

static char *get_host_fwls(Object *obj, Error **errp)
{
    return g_strdup(TI_J784S4_FWL(obj)->host_fwls_str);
}

static bool fwl_covered(uint16_t id)
{
    for (int i = 0; i < (int)ARRAY_SIZE(j784s4_fwl_cover); i++) {
        if (j784s4_fwl_cover[i].id == id) {
            return true;
        }
    }
    return false;
}

/* "4688,4704": decimal Firewall IDs, comma separated; "" none */
static void set_host_fwls(Object *obj, const char *v, Error **errp)
{
    TIJ784S4Fwl *s = TI_J784S4_FWL(obj);
    g_auto(GStrv) ids = g_strsplit(v, ",", -1);
    GArray *a = g_array_new(false, false, sizeof(uint16_t));

    for (int i = 0; ids[i]; i++) {
        const char *t = g_strstrip(ids[i]);
        uint64_t id;
        uint16_t id16;

        if (!*t) {
            continue;
        }
        if (qemu_strtou64(t, NULL, 10, &id) || id > UINT16_MAX) {
            error_setg(errp, "ti-j784s4-fwl: qtest-host-fwls: bad "
                       "Firewall ID '%s'", t);
            g_array_free(a, true);
            return;
        }
        id16 = id;
        if (!fwl_covered(id16)) {
            error_setg(errp, "ti-j784s4-fwl: qtest-host-fwls: Firewall ID "
                       "%u has no region in the model's map", id16);
            g_array_free(a, true);
            return;
        }
        g_array_append_val(a, id16);
    }
    if (s->host_fwls) {
        g_array_free(s->host_fwls, true);
    }
    s->host_fwls = a;
    g_free(s->host_fwls_str);
    s->host_fwls_str = g_strdup(v);
}

static void ti_j784s4_fwl_realize(DeviceState *dev, Error **errp)
{
    TIJ784S4Fwl *s = TI_J784S4_FWL(dev);
    const TIDmscSocData *d;
    GArray *views;

    if (!s->dmsc || !s->root) {
        error_setg(errp, "ti-j784s4-fwl: dmsc and memory links needed");
        return;
    }
    d = s->dmsc->soc_data;
    s->num_fwls = d->num_fwls;
    s->ovls = g_new0(GPtrArray *, s->num_fwls);
    s->covers = g_new0(GArray *, s->num_fwls);
    s->cover_fwl = g_new(int32_t, ARRAY_SIZE(j784s4_fwl_cover));
    s->cover_maxhi = g_new(uint64_t, ARRAY_SIZE(j784s4_fwl_cover));
    for (int i = 0; i < (int)ARRAY_SIZE(j784s4_fwl_cover); i++) {
        int f = ti_dmsc_fwl_index(s->dmsc, j784s4_fwl_cover[i].id);

        s->cover_fwl[i] = f;
        s->cover_maxhi[i] = MAX(i ? s->cover_maxhi[i - 1] : 0,
                                j784s4_fwl_cover[i].hi);
        if (f >= 0) {
            if (!s->covers[f]) {
                s->covers[f] = g_array_new(false, false, sizeof(int));
            }
            g_array_append_val(s->covers[f], i);
        }
    }
    views = g_array_new(false, false, sizeof(TIJ784S4FwlView));
    for (uint32_t f = 0; f < d->num_fwls; f++) {
        TIJ784S4FwlView v = {
            .off = (hwaddr)d->fwls[f].id * 0x400,
            .size = d->fwls[f].regions * 0x20,
            .fwl = f,
        };

        if (v.off + v.size <= FWL_VIEW_SIZE) {
            g_array_append_val(views, v);
        }
    }
    s->num_fwview = views->len;
    s->fwviews = (TIJ784S4FwlView *)g_array_free(views, false);

    s->num_glb = ARRAY_SIZE(j784s4_fwl_glbs);
    s->glb = g_new0(TIJ784S4FwlGlbState, s->num_glb);
    s->glb_irq = g_new0(qemu_irq, s->num_glb);
    qdev_init_gpio_out_named(dev, s->glb_irq, "exception", s->num_glb);

    memory_region_init(&s->ovl, OBJECT(s), "fwl-overlays", UINT64_MAX);
    memory_region_add_subregion_overlap(s->root, 0, &s->ovl, INT_MAX);
    memory_region_init_io(&s->fwview, OBJECT(s), &fwview_ops, s,
                          "cbass-fw-registers", FWL_VIEW_SIZE);
    memory_region_init_io(&s->glbview, OBJECT(s), &glb_ops, s,
                          "cbass-glb-loggers", GLB_VIEW_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->fwview);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->glbview);
}

static void ti_j784s4_fwl_reset_hold(Object *obj, ResetType type)
{
    TIJ784S4Fwl *s = TI_J784S4_FWL(obj);

    for (uint32_t g = 0; g < s->num_glb; g++) {
        memset(&s->glb[g], 0, sizeof(s->glb[g]));
        glb_update(s, g);
    }
    s->checked = s->blocked = 0;
    s->held = 0;
}

static const VMStateDescription vmstate_glb = {
    .name = "ti-j784s4-fwl/glb",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(dest_id, TIJ784S4FwlGlbState),
        VMSTATE_UINT32(control, TIJ784S4FwlGlbState),
        VMSTATE_UINT32_ARRAY(log, TIJ784S4FwlGlbState, 6),
        VMSTATE_BOOL(pend, TIJ784S4FwlGlbState),
        VMSTATE_UINT32(held, TIJ784S4FwlGlbState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_fwl = {
    .name = "ti-j784s4-fwl",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_EQUAL(num_glb, TIJ784S4Fwl),
        VMSTATE_STRUCT_VARRAY_POINTER_UINT32(glb, TIJ784S4Fwl, num_glb,
                                             vmstate_glb,
                                             TIJ784S4FwlGlbState),
        VMSTATE_UINT64(checked, TIJ784S4Fwl),
        VMSTATE_UINT64(blocked, TIJ784S4Fwl),
        VMSTATE_UINT32(held, TIJ784S4Fwl),
        VMSTATE_END_OF_LIST()
    },
};

static const Property ti_j784s4_fwl_props[] = {
    DEFINE_PROP_LINK("dmsc", TIJ784S4Fwl, dmsc, TYPE_TI_DMSC, TIDmscState *),
    DEFINE_PROP_LINK("memory", TIJ784S4Fwl, root, TYPE_MEMORY_REGION,
                     MemoryRegion *),
    DEFINE_PROP_BOOL("enforce", TIJ784S4Fwl, enforce, true),
};

static void ti_j784s4_fwl_init(Object *obj)
{
    TIJ784S4Fwl *s = TI_J784S4_FWL(obj);

    object_property_add_uint64_ptr(obj, "checked", &s->checked,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_uint64_ptr(obj, "blocked", &s->blocked,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "held", &s->held,
                                   OBJ_PROP_FLAG_READ);
    /* settable at run time: qtest's identity (TIFS's by default) */
    s->other_privid = 202;
    s->other_secure = true;
    object_property_add_uint8_ptr(obj, "other-privid", &s->other_privid,
                                  OBJ_PROP_FLAG_READWRITE);
    object_property_add_bool(obj, "other-secure", get_other_secure,
                             set_other_secure);
    object_property_add_bool(obj, "other-user", get_other_user,
                             set_other_user);
    object_property_add_bool(obj, "other-debug", get_other_debug,
                             set_other_debug);
    object_property_add_bool(obj, "check-other", get_check_other,
                             set_check_other);
    /*
     * settable at run time: the firewalls where qtest plays a host, and
     * that host (an A72 at EL1/EL2 non-secure: Priv ID 1, TISCI priv-ids)
     */
    s->host_privid = 1;
    set_host_fwls(obj, "4688,4704,6152,6156", &error_abort);
    object_property_add_str(obj, "qtest-host-fwls", get_host_fwls,
                            set_host_fwls);
    object_property_add_uint8_ptr(obj, "qtest-host-privid", &s->host_privid,
                                  OBJ_PROP_FLAG_READWRITE);
    object_property_add_bool(obj, "qtest-host-secure", get_host_secure,
                             set_host_secure);
    object_property_add_bool(obj, "qtest-host-user", get_host_user,
                             set_host_user);
}

static void ti_j784s4_fwl_finalize(Object *obj)
{
    TIJ784S4Fwl *s = TI_J784S4_FWL(obj);

    if (s->host_fwls) {
        g_array_free(s->host_fwls, true);
    }
    g_free(s->host_fwls_str);
}

static void ti_j784s4_fwl_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = ti_j784s4_fwl_realize;
    dc->vmsd = &vmstate_fwl;
    rc->phases.hold = ti_j784s4_fwl_reset_hold;
    device_class_set_props(dc, ti_j784s4_fwl_props);
}

static const TypeInfo ti_j784s4_fwl_info = {
    .name = TYPE_TI_J784S4_FWL,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIJ784S4Fwl),
    .instance_init = ti_j784s4_fwl_init,
    .instance_finalize = ti_j784s4_fwl_finalize,
    .class_init = ti_j784s4_fwl_class_init,
};

static void ti_j784s4_fwl_register(void)
{
    type_register_static(&ti_j784s4_fwl_info);
}

type_init(ti_j784s4_fwl_register)
