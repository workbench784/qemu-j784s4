/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TI K3 Compute Cluster Level Event Controller (CLEC)
 *
 * The J784S4's CLEC (COMPUTE_CLUSTERHP0_CLEC, 0x78000000, 128 MB; TRM
 * SPRUJ52E Table 2-1 and 9.2.2) routes 2048 input events to the C71x
 * DSPs, the A72 clusters, the DRU and the SoC through a RAM routing
 * table: one 64 KB page per event j, its map and routing register
 * CLEC_EVT_CFG_MRR_j at 0x1000, its send (ESR) and clear (ECR) registers
 * at 0x3000 and 0x4000; page 0 also holds the global registers (PID at
 * 0x0, event flags EFR at 0xa000, dropped flags EDR at 0xb000, the
 * secure and non-secure event locks GELRS and GELRNS at 0xc000, 0xd000).
 * MRR_j at 0x1000 + j * 0x10000 is TI U-Boot's CLEC_MRR_REG()
 * (ti-u-boot-2025.01 arch/arm/mach-k3/j784s4/j784s4_init.c: CLEC_MRR_OFFSET
 * 0x1000, CLEC_MRR_STRIDE 0x10000), which its R5 SPL writes for slots 512
 * and 513 (the A72 clusters' EVENTO); TI's register workbook lists the
 * first MRR at 0x11000 "+ formula" without saying which j that is.
 *
 * Modelled: the MRRs and both locks are stored and read back, PID reads
 * its reset value. TRM 9.2.2.2.3's error responses: a privilege error
 * (MEMTX_ERROR) on a non-secure access to an MRR_j, ESR_j or ECR_j whose
 * MRR_j.S is set, on an MRR write while GELRS.LOCK is set, and on an
 * ESR_j write while MRR_j.ESE is 0; an address error (MEMTX_DECODE_ERROR)
 * on unimplemented space, a read of ESR_j / ECR_j and a write of PID,
 * EFR or EDR; an access that errors changes nothing. GELRNS.LOCK set
 * drops MRR writes of the S = 0 events (no error). An event happens on
 * an input's rising edge (GPIO in j = event j; the SoC gives
 * SOC_EVENTS_IN n as event n) or on an ESR_j write (sent only with
 * MRR_j.ESE set, as above). An event is looked
 * up in its MRR (TRM 9.2.2.2.1): EXT_EVTNUM 128 and up goes to the DRU or
 * the A72s whatever RTMAP says, one pulse of GPIO out "dru-arm-evt"
 * EXT_EVTNUM - 128 per event (the SoC leaves these lines unconnected:
 * QEMU's DRU has no event trigger input and its Cortex-A72 no EVENTI;
 * which number is which DRU or A72 input is TI-silent); below 128 RTMAP is the
 * destination: no bit set drops the event (its EDR flag), RTMAP bit 1
 * (TI's CSL_CLEC_RTMAP_SYS) sends it to SoC out EXT_EVTNUM, bits 5:2 are
 * the C7x cores: bit 2 + n sends C7X_EVTNUM on C7X_COREPAC(4 + n)_EVENT_OUT
 * to C71SS n, one pulse of GPIO out "c7x-evt" n * 64 + C7X_EVTNUM per
 * event, each core of the bitmap at once (single-cast, broadcast; the
 * SoC leaves these lines unconnected: no C7x runs code here), bit 0 alone
 * (CSL_CLEC_RTMAP_DISABLE, the reset value) sends it nowhere. A routed
 * event sets its pending flag in EFR (TRM 9.2.2.2.1: "maintains pending
 * interrupt information in an CLEC_EFR_k register. Firmware needs to
 * clear this pending interrupt bit"); ECR_j bit 0 (ECR_FLAG) clears it
 * and the dropped flag. SoC out k (GPIO out "soc-out" k; TRM 9.2.2.1:
 * always level) is high while an event routed to it is pending; an input
 * still high with MRR_j.IS_LVL set (the reset value) when ECR clears the
 * flag happens again (TRM 9.2.2.1: level and pulse inputs). The ESM
 * outputs (GPIO out "esm-out" k) are TRM Table 9-2's fixed map: each is
 * the OR of its sources' levels (GPIO in "esm-src" k * 4 + i), whatever
 * the MRRs say. An MRR write that leaves IS_LVL set while the input is
 * high and the flag clear is an event at once, as after ECR. Not
 * modelled: what the DRU and A72 EVENTI receivers do, EXT_EVTNUM 64-127,
 * MRR AC_DRU (bit 22), stored with no behaviour,
 * the CLEC's internal events (TI gives them no number: "dropped event",
 * the "invalid event number" event of 9.2.2.2.1, the error events),
 * MRR.EVTPF, ECR_PFLAG (bit 1: LOG_UNIMP, ignored), the routing table's
 * ECC.
 * MRR writable bits: S 31, ESE 30, IS_LVL 24, AC_DRU 22, RTMAP 21:16,
 * EXT_EVTNUM 15:8, C7X_EVTNUM 5:0. The workbook gives EXT_EVTNUM as 13:8
 * with 15:14 reserved, but the TRM's text (9.2.2.2.1) speaks of
 * EXT_EVNUM 15:8 and values of 128 or more, and U-Boot writes 192 and
 * 193 there: 15:8 is taken.
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/host-utils.h"
#include "hw/core/irq.h"
#include "migration/vmstate.h"
#include "hw/misc/ti-k3-clec.h"
#include "trace.h"

#define CLEC_PID            0x0000
#define CLEC_EFR            0xa000      /* 64 words, one bit per event */
#define CLEC_EDR            0xb000
#define CLEC_FLAG_WORDS     TI_K3_CLEC_FLAG_WORDS
#define CLEC_GELRS          0xc000
#define CLEC_GELRNS         0xd000
/* HW-VERIFY(c7x): the CLEC map and routing register of event j, CLEC_EVT_CFG_MRR_j, is at 0x78001000 + j*0x10000, ESR_j and ECR_j 0x2000 and 0x3000 above it (event 0 in the global page, event 512 at 0x7A001000, all 2048 events inside Table 2-1's 128 MB); TI: workbook sheet 58 lists the first MRR at 11000h "+ formula" without saying which j that is, TRM 9.2.2.2.2 only "64KB apart"; TI U-Boot (ti-u-boot-2025.01 j784s4_init.c) defines CLEC_MRR_REG(slot) = 0x78000000 + 0x1000 + slot * 0x10000 and writes slots 512/513 (CLEC_ARM_COREPAC0/1_SLOT); check: from a secure master (CCS JTAG on MCU R5F core 0) read 0x78001000 (81010000h means it is MRR_0), write C1020000h (S, ESE, IS_LVL, RTMAP 2) to 0x78011000 and 0 to 0x78013000, then read 0x7800A000 (EFR_0): bit 1 set means the model is right, bit 0 set means 0x78011000 is MRR_0 */
#define CLEC_MRR            0x1000
#define CLEC_ESR            0x3000
#define CLEC_ECR            0x4000

#define CLEC_PID_RESET      0x60100100
#define CLEC_MRR_RESET      0x81010000  /* S, IS_LVL, RTMAP 1 */
/* HW-VERIFY(c7x): CLEC_EVT_CFG_MRR_j EXT_EVTNUM is bits 15:8 (8 bits, values up to 255), all writable; TI: the documents disagree: workbook sheet 58 gives EXT_EVTNUM as 13:8 with 15:14 reserved, TRM 9.2.2.2.1 speaks of EXT_EVNUM 15:8 and of values of 128 and more; TI U-Boot writes 192 and 193; the TRM text is followed; check: at the U-Boot prompt of a TI SDK boot `md.l 0x7a001000 1`: bits 15:8 = C1h (193) means the model is right; 01h (bits 15:14 lost) means the workbook is */
#define CLEC_MRR_WMASK      0xc17fff3f
#define CLEC_MRR_S          (1u << 31)
#define CLEC_MRR_ESE        (1u << 30)
#define CLEC_MRR_IS_LVL     (1u << 24)
#define CLEC_MRR_RTMAP(m)   (((m) >> 16) & 0x3f)
#define CLEC_MRR_EXT(m)     (((m) >> 8) & 0xff)
#define CLEC_MRR_C7X(m)     ((m) & 0x3f)
#define CLEC_RTMAP_C7X0     2           /* RTMAP bit of C71SS0 */
#define CLEC_RTMAP_SYS      0x02        /* TI CSL CSL_CLEC_RTMAP_SYS */
#define CLEC_EXT_DRU_ARM    128         /* TRM 9.2.2.2.1 note */
#define CLEC_ECR_FLAG       1u
#define CLEC_ECR_PFLAG      2u
#define CLEC_LOCK           1u

/*
 * HW-VERIFY(c7x): for EXT_EVTNUM below 128 RTMAP is decoded as TI's CSL names its values: bit 1 (CSL_CLEC_RTMAP_SYS) sends the event to SOC_EVENTS_OUT_LEVEL_<EXT_EVTNUM> (EXT_EVTNUM 0-63), bits 5:2 select C7x cores, 0 (no bit) drops it and sets its EDR flag, 1 alone (CSL_CLEC_RTMAP_DISABLE "Send event to none", the reset value) sends it nowhere and is not counted as dropped; EXT_EVTNUM 128 and up is never dropped; TI: TRM 9.2.2.2.1 queues the event to every destination port whose bitmap bit is set, and with no bit set drops it without delivery while raising the dropped-event interrupt, and its note (RTMAP don't care for EXT_EVNUM >= 128), names no bit; TI PDK csl_clec.h CSL_ClecRouteMap gives DISABLE 1, SYS 2, CPU_n n<<2; check: from a secure master route event 5 (MRR 0x78051000) with C1000500h (RTMAP 0, EXT 5), C1010500h (RTMAP 1) and C1020500h (RTMAP 2), each time write 0x78053000 (ESR_5) and read 0x7800B000 (EDR_0 bit 5) and GIC SPI 517's pending bit: set/low, clear/low, clear/high mean the model is right; ECR_5 (0x78054000) = 1 between tries
 */
/* Event @j's destination: SoC out k (0-63), -1 nowhere, -2 dropped */
static int ti_k3_clec_dest(uint32_t mrr)
{
    unsigned ext = CLEC_MRR_EXT(mrr), rtmap = CLEC_MRR_RTMAP(mrr);

    if (ext >= CLEC_EXT_DRU_ARM) {
        return -1;              /* DRU / A72 EVENTI: not lines here */
    }
    if (!rtmap) {
        return -2;
    }
    if ((rtmap & CLEC_RTMAP_SYS) && ext < TI_K3_CLEC_SOC_OUTS) {
        return ext;
    }
    return -1;
}

/*
 * The SoC outputs: SoC out k is high while an event whose MRR sends it
 * to k is pending in EFR. A raised output can come back as an input
 * (the SoC loops SOC_EVENTS_OUT_LEVEL_k, GIC SPI_IN 512 + k or
 * 736 + k - 32, into the CLEC's SOC_EVENTS_IN of the same number), so a
 * nested update only asks the running one to look again.
 * HW-VERIFY(c7x): SOC_EVENTS_OUT_LEVEL_k stays high from the event's routing until ECR_j (ECR_FLAG) clears the event's EFR flag, and follows a rewrite of MRR_j while the flag is pending; TI: TRM 9.2.2.1 says only "SoC out interrupt is always level regardless of input interrupt type", 9.2.2.2.1 that firmware clears the pending EFR bit; check: from a secure master write C1020500h to 0x78051000 (event 5 to SoC out 5), 0 to 0x78053000 (ESR_5): GIC SPI 517 pending (GICD_ISPENDR16 0x01800240 bit 5) and still after its clear-pending (GICD_ICPENDR16 0x018002C0 bit 5); then 1 to 0x78054000 (ECR_5) and clear-pending again: bit 5 stays clear
 */
static void ti_k3_clec_update(TIK3ClecState *s)
{
    if (s->updating) {
        s->update_again = true;
        return;
    }
    s->updating = true;
    do {
        uint64_t want = 0;

        s->update_again = false;
        for (unsigned w = 0; w < CLEC_FLAG_WORDS; w++) {
            for (uint32_t v = s->efr[w]; v; v &= v - 1) {
                int k = ti_k3_clec_dest(s->mrr[w * 32 + ctz32(v)]);

                if (k >= 0) {
                    want |= 1ull << k;
                }
            }
        }
        for (unsigned k = 0; k < TI_K3_CLEC_SOC_OUTS && !s->update_again;
             k++) {
            uint64_t bit = 1ull << k;

            if ((want ^ s->soc_out) & bit) {
                s->soc_out ^= bit;
                qemu_set_irq(s->soc_irq[k], !!(want & bit));
            }
        }
    } while (s->update_again);
    s->updating = false;
}

/*
 * HW-VERIFY(c7x): an event j with EXT_EVTNUM below 128 and RTMAP bit 2 + n set goes to C71SS n (C7X_COREPAC(4 + n)_EVENT_OUT) as event C7X_EVTNUM, once per event, every core of the bitmap at once, also while its EFR flag is still pending (an ESR_j write or a new input edge sends it again); TI: TRM 9.2.2.2.1 sends the event to each destination port set in the bitmap, so to one or to several, sheet 58 C7X_EVTNUM 5:0 and RTMAP 21:16 with no bit named, appendix sheet 2 C7X_COREPAC4..7_EVENT_OUT_OUT_0..5 to C71SS0..3_CORE0 MSMC_C7X_EVT_IN_0..5, TI's CSL CPU bits 5:2 (CPU_ALL 0xF << 2); silent on which bit is which core and on a second event while the flag is pending; check: on an EVM run TI's ipc_echo_test with c71_0 only, then from a secure master scan MRR_j (0x78001000 + 0x10000 j) for the event TI's C7x IPC driver programmed for its mailbox: RTMAP 04h (bit 2) for c71_0 means the model's bit order is right
 */
static void ti_k3_clec_to_c7x(TIK3ClecState *s, uint32_t mrr)
{
    unsigned rtmap = CLEC_MRR_RTMAP(mrr);

    if (CLEC_MRR_EXT(mrr) >= CLEC_EXT_DRU_ARM) {
        /*
         * TRM 9.2.2.2.1 note: RTMAP don't care, the event number only.
         * HW-VERIFY(c7x): an event j with EXT_EVTNUM 128-255 is sent on the CLEC's DRU/A72 event output EXT_EVTNUM - 128, once per event (also while its EFR flag is still pending), whatever RTMAP holds (0 included: not dropped, no EDR flag); TI: TRM 9.2.2.2.1 says events "mapped to DRU and ARM" look only at the event number, RTMAP "don't care" for EXT_EVNUM 128 or higher, silent on which number reaches which DRU trigger or A72 EVENTI input; TI U-Boot's R5 SPL routes slots 512/513 (the A72 clusters' EVENTO) with EXT_EVTNUM 192/193; check: on an EVM after U-Boot, from a secure master read MRR_512 (0x7A001000, EXT 192) and EDR_16 (0x7800B040) after an A72 SEV: bit 0 clear and EFR_16 (0x7800A040) bit 0 set mean the model is right
         */
        qemu_irq_pulse(s->ext_irq[CLEC_MRR_EXT(mrr) -
                                  TI_K3_CLEC_EXT_EVT_BASE]);
        return;
    }
    for (unsigned n = 0; n < TI_K3_CLEC_C7X_CORES; n++) {
        if (rtmap & BIT(CLEC_RTMAP_C7X0 + n)) {
            qemu_irq_pulse(s->c7x_irq[n * TI_K3_CLEC_C7X_EVTS +
                                      CLEC_MRR_C7X(mrr)]);
        }
    }
}

/*
 * Event @evt happens: routed (pending in EFR) or dropped (EDR).
 * HW-VERIFY(c7x): a dropped event sets only its EDR flag (bit j % 32 of EDR_(j / 32)), not its EFR flag, and ECR_j with ECR_FLAG clears both flags of event j; TI: TRM 9.2.2.2.1 says a dropped event asserts "an interrupt dropped event", workbook sheet 58 DROP_FLAG_EDR_j 31:0 R "dropped event flags", silent on the bit layout and on how EDR clears; check: from a secure master write C1000500h (RTMAP 0) to 0x78051000, 0 to 0x78053000 (ESR_5): 0x7800B000 bit 5 set, 0x7800A000 bit 5 clear; then 1 to 0x78054000 (ECR_5): 0x7800B000 bit 5 clear
 */
static void ti_k3_clec_event(TIK3ClecState *s, unsigned evt)
{
    uint32_t bit = BIT(evt % 32);
    int dest = ti_k3_clec_dest(s->mrr[evt]);

    if (dest == -2) {
        s->edr[evt / 32] |= bit;
        trace_ti_k3_clec_flag(evt);
        return;
    }
    ti_k3_clec_to_c7x(s, s->mrr[evt]);
    if (s->efr[evt / 32] & bit) {
        return;                 /* already pending: nothing changes */
    }
    s->efr[evt / 32] |= bit;
    trace_ti_k3_clec_flag(evt);
    if (dest >= 0) {            /* only then can a SoC output change */
        ti_k3_clec_update(s);
    }
}

/* GPIO in @evt: event @evt's input line */
static void ti_k3_clec_set_event(void *opaque, int evt, int level)
{
    TIK3ClecState *s = TI_K3_CLEC(opaque);
    uint32_t bit = BIT(evt % 32);
    bool was = s->level[evt / 32] & bit;

    if (level) {
        s->level[evt / 32] |= bit;
        if (!was) {
            ti_k3_clec_event(s, evt);
        }
    } else {
        s->level[evt / 32] &= ~bit;
    }
}

/* GPIO in "esm-src" @n: source n % 4 of ESM output n / 4 (Table 9-2) */
static void ti_k3_clec_set_esm_src(void *opaque, int n, int level)
{
    TIK3ClecState *s = TI_K3_CLEC(opaque);
    unsigned k = n / TI_K3_CLEC_ESM_SRCS;
    uint64_t bit = 1ull << k;

    if (level) {
        s->esm_src[k] |= BIT(n % TI_K3_CLEC_ESM_SRCS);
    } else {
        s->esm_src[k] &= ~BIT(n % TI_K3_CLEC_ESM_SRCS);
    }
    if (!!s->esm_src[k] != !!(s->esm_out & bit)) {
        s->esm_out ^= bit;
        qemu_set_irq(s->esm_irq[k], !!s->esm_src[k]);
    }
}

void ti_k3_clec_set_secure_fn(TIK3ClecState *s,
                              bool (*fn)(MemTxAttrs, hwaddr, bool))
{
    s->secure_master = fn;
}

/*
 * TRM 9.2.2.2.3: a non-secure read or write of the registers of an event
 * with MRR_j.S set (its MRR, ESR and ECR) is a privilege error. qtest's
 * own accesses and the machine's stand-ins (no security state) are
 * secure here, as is a master the SoC says is (ti_k3_clec_set_secure_fn).
 * HW-VERIFY(c7x): the CLEC answers an address error with a decode error and a privilege error with a slave error, each a synchronous external abort (an R5F core's data abort); a read that errors returns 0 and a write that errors changes nothing; TI: TRM 9.2.2.2.3 says the CLEC "returns" these errors, silent on their bus encoding and on what an errored access does (the A72s do not reach the CLEC at all: Table 3-3, 8.1.2.14.5, the SoC's gate); check: CCS JTAG on MCU R5FSS0 core 0 (secure, as the R5 SPL writes the MRRs): read 0x78000004 (a hole): a data abort, DFSR external abort; then set its CPU0_RMST ISC default region non-secure (0x45810080 |= 0x100000) and read 0x78011000 (MRR_1, S = 1 at reset): the same abort
 */
static bool ti_k3_clec_ns_denied(TIK3ClecState *s, hwaddr addr, bool write,
                                 MemTxAttrs attrs)
{
    unsigned evt = addr / TI_K3_CLEC_EVT_STRIDE;
    hwaddr reg = addr % TI_K3_CLEC_EVT_STRIDE;

    if (reg != CLEC_MRR && reg != CLEC_ESR && reg != CLEC_ECR) {
        return false;           /* the global registers: no event's */
    }
    if (!(s->mrr[evt] & CLEC_MRR_S) || attrs.secure || attrs.unspecified) {
        return false;
    }
    return !(s->secure_master && s->secure_master(attrs, addr, write));
}

/* page 0's read-only flag words, EFR_k and EDR_k */
static bool ti_k3_clec_flag_reg(unsigned evt, hwaddr reg, hwaddr base)
{
    return evt == 0 && reg >= base && reg < base + 4 * CLEC_FLAG_WORDS;
}

static MemTxResult ti_k3_clec_read(void *opaque, hwaddr addr, uint64_t *data,
                                   unsigned size, MemTxAttrs attrs)
{
    TIK3ClecState *s = TI_K3_CLEC(opaque);
    unsigned evt = addr / TI_K3_CLEC_EVT_STRIDE;
    hwaddr reg = addr % TI_K3_CLEC_EVT_STRIDE;
    MemTxResult r = MEMTX_OK;
    uint64_t val = 0;

    if (ti_k3_clec_ns_denied(s, addr, false, attrs)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-clec: non-secure read of "
                      "0x%" HWADDR_PRIx " (event %u, MRR.S 1): privilege "
                      "error\n", addr, evt);
        r = MEMTX_ERROR;
    } else if (reg == CLEC_MRR) {
        val = s->mrr[evt];
    } else if (evt == 0 && reg == CLEC_PID) {
        val = CLEC_PID_RESET;
    } else if (evt == 0 && reg == CLEC_GELRS) {
        val = s->gelrs;
    } else if (evt == 0 && reg == CLEC_GELRNS) {
        val = s->gelrns;
    } else if (ti_k3_clec_flag_reg(evt, reg, CLEC_EFR)) {
        val = s->efr[(reg - CLEC_EFR) / 4];
    } else if (ti_k3_clec_flag_reg(evt, reg, CLEC_EDR)) {
        val = s->edr[(reg - CLEC_EDR) / 4];
    } else {
        /* TRM 9.2.2.2.3: ESR_j, ECR_j (write-only) and unimplemented space */
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-clec: read of %s 0x%"
                      HWADDR_PRIx ": address error\n",
                      reg == CLEC_ESR || reg == CLEC_ECR ? "write-only" :
                      "unimplemented", addr);
        r = MEMTX_DECODE_ERROR;
    }
    trace_ti_k3_clec_read(addr, val);
    *data = val;
    return r;
}

static MemTxResult ti_k3_clec_write(void *opaque, hwaddr addr, uint64_t val,
                                    unsigned size, MemTxAttrs attrs)
{
    TIK3ClecState *s = TI_K3_CLEC(opaque);
    unsigned evt = addr / TI_K3_CLEC_EVT_STRIDE;
    hwaddr reg = addr % TI_K3_CLEC_EVT_STRIDE;
    uint32_t bit = BIT(evt % 32);

    trace_ti_k3_clec_write(addr, val);
    if (ti_k3_clec_ns_denied(s, addr, true, attrs)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-clec: non-secure write of "
                      "0x%" HWADDR_PRIx " (event %u, MRR.S 1): privilege "
                      "error, dropped\n", addr, evt);
        return MEMTX_ERROR;
    }
    if (reg == CLEC_MRR) {
        if (s->gelrs & CLEC_LOCK) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-clec: MRR %u written "
                          "while GELRS.LOCK is set: privilege error\n", evt);
            return MEMTX_ERROR;
        }
        /* HW-VERIFY(c7x): GELRNS.LOCK set locks the MRR of every event with S = 0 (its write dropped, no error response) and leaves the S = 1 events' MRRs writable; ESR still sends; TI: sheet 58 GELRNS "Event Lock reg for non-secure claim", TRM 9.2.2.2.2 "lock down the configuration of events, while still permitting write access to" ESR, 9.2.2.2.3 names a privilege error only for GELRS; check: from a secure master (CCS JTAG on MCU R5F core 0) first write 0x41020D00 to MRR_520 0x7A081000 (it resets with S = 1, which GELRNS leaves writable; this clears S), then 1 to 0x7800D000 (GELRNS), then 0x41020E00 to MRR_520 and 0xC1020E00 (S = 1) to MRR_521 0x7A091000, read both back (expected: 520 still 0x41020D00, 521 0xC1020E00, no abort) */
        if ((s->gelrns & CLEC_LOCK) && !(s->mrr[evt] & CLEC_MRR_S)) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-clec: MRR %u (S 0) written "
                          "while GELRNS.LOCK is set: dropped\n", evt);
            return MEMTX_OK;
        }
        s->mrr[evt] = val & CLEC_MRR_WMASK;
        if ((CLEC_MRR_RTMAP(s->mrr[evt]) & CLEC_RTMAP_SYS) &&
            CLEC_MRR_EXT(s->mrr[evt]) >= TI_K3_CLEC_SOC_OUTS &&
            CLEC_MRR_EXT(s->mrr[evt]) < CLEC_EXT_DRU_ARM) {
            qemu_log_mask(LOG_UNIMP, "ti-k3-clec: MRR %u sends to SoC out "
                          "%u: no such line (0-63), sent nowhere\n", evt,
                          CLEC_MRR_EXT(s->mrr[evt]));
        }
        /* HW-VERIFY(c7x): an MRR_j write that leaves IS_LVL set while event j's input is high and its EFR flag clear (IS_LVL 0 to 1, or a dropped event's RTMAP 0 to SYS) makes the event happen at once, as after ECR_j; TI: TRM 9.2.2.1 takes level and pulse inputs, 9.2.2.2.1 silent on an MRR write while the input is high; check: route TIMER0 (event 256) with MRR_256 0x79001000 = 00020500h (IS_LVL 0, SYS, out 5), hold the timer's output high, ECR_256 0x79004000 = 1, then write 01020500h (IS_LVL 1) and read EFR_8 0x7800A020 bit 0 (expected set) */
        if ((s->mrr[evt] & CLEC_MRR_IS_LVL) && (s->level[evt / 32] & bit) &&
            !(s->efr[evt / 32] & bit)) {
            ti_k3_clec_event(s, evt);
        }
        ti_k3_clec_update(s);
    } else if (evt == 0 && reg == CLEC_GELRS) {
        /* HW-VERIFY(c7x): GELRS and GELRNS take a write from any master, secure or not, so a non-secure master (a C7x, or an R5F core whose ISC clears the secure bit) can clear GELRS.LOCK; TI: TRM 9.2.2.2.3 names a privilege error only for "registers associated with a secure event", workbook sheet 58 gives GELRS/GELRNS as R/W, silent on who may write the locks; check: CCS JTAG on MCU R5F core 0: write 1 to 0x7800C000 (GELRS), set the core's CPU0_WMST and CPU0_RMST ISC default regions non-secure (0x45810480 and 0x45810080 |= 0x100000), write 0 to 0x7800C000 and read it: 0 and no data abort means the model is right, 1 or a data abort means the lock is secure-only */
        s->gelrs = val & CLEC_LOCK;
    } else if (evt == 0 && reg == CLEC_GELRNS) {
        s->gelrns = val & CLEC_LOCK;
    } else if ((evt == 0 && reg == CLEC_PID) ||
               ti_k3_clec_flag_reg(evt, reg, CLEC_EFR) ||
               ti_k3_clec_flag_reg(evt, reg, CLEC_EDR)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-clec: write of read-only 0x%"
                      HWADDR_PRIx ": address error\n", addr);
        return MEMTX_DECODE_ERROR;
    } else if (reg == CLEC_ESR) {
        /* TRM 9.2.2.2.3: ESR_j with MRR_j.ESE 0 is a privilege error */
        if (!(s->mrr[evt] & CLEC_MRR_ESE)) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-clec: ESR %u written "
                          "with MRR.ESE 0: privilege error, not sent\n", evt);
            return MEMTX_ERROR;
        }
        /* HW-VERIFY(c7x): with MRR_j.ESE set, any value written to CLEC_EVT_CFG_ESR_j sends event j once; TI: workbook sheet 58 gives ESR_j as "Event send reg", bits 31:0 W reserved, TRM 9.2.2.1 "MMR writes to trigger new events", silent on the value (TI's C75 CLEC header says its ESR "Ignores value written"); check: from a secure master (CCS JTAG on MCU R5F core 0; MRR_j.S is 1 at reset) write C1010000h to 0x78021000 (MRR_2: ESE, RTMAP 1), 0 to 0x78023000 (ESR_2) and read 0x7800a000 (EFR_0): bit 2 set means the model is right; then 1 to 0x78024000 (ECR_2), FFFFFFFFh to ESR_2 and read EFR_0 again: bit 2 set again means any value sends */
        ti_k3_clec_event(s, evt);
    } else if (reg == CLEC_ECR) {
        /* HW-VERIFY(c7x): ECR_j bit 0 (ECR_FLAG) clears event j's EFR flag, and an event input that is still high with MRR_j.IS_LVL set flags it again at once (a pulse input, IS_LVL 0, stays clear); TI: workbook sheet 58 names ECR_j "Event clear reg" with fields ECR_FLAG (0) and ECR_PFLAG (1), TRM 9.2.2.2.1 says firmware clears the pending bit and 9.2.2.1 that level and pulse inputs are taken, silent on a level still high; check: from a secure master (CCS JTAG on MCU R5F core 0; MRR_j.S is 1 at reset, a Non-secure ECR write would be refused): first show that ECR clears a flag whose input is low (MRR_0 0x78001000 = C1010000h, ESR_0 0x78003000, then ECR_0 0x78004000: bit 0 of 0x7800a000 clear), then write 1 to 0x00100100 (CTRL_MMR0 IPC_SET0, CLEC event 0), read 0x7800a000 (bit 0 set), write 1 to ECR_0 and read again: bit 0 set means a level re-flags; then 1 to 0x00100180 (IPC_CLR0), ECR_0 again: bit 0 clear */
        if (val & CLEC_ECR_PFLAG) {
            qemu_log_mask(LOG_UNIMP, "ti-k3-clec: ECR %u ECR_PFLAG (bit 1) "
                          "not modelled: ignored\n", evt);
        }
        if (val & CLEC_ECR_FLAG) {
            s->efr[evt / 32] &= ~bit;
            s->edr[evt / 32] &= ~bit;
            if ((s->mrr[evt] & CLEC_MRR_IS_LVL) &&
                (s->level[evt / 32] & bit)) {
                ti_k3_clec_event(s, evt);
            }
            ti_k3_clec_update(s);
        }
    } else {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-clec: write of unimplemented "
                      "0x%" HWADDR_PRIx " = 0x%" PRIx64 ": address error\n",
                      addr, val);
        return MEMTX_DECODE_ERROR;
    }
    return MEMTX_OK;
}

static const MemoryRegionOps ti_k3_clec_ops = {
    .read_with_attrs = ti_k3_clec_read,
    .write_with_attrs = ti_k3_clec_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

static void ti_k3_clec_reset_enter(Object *obj, ResetType type)
{
    TIK3ClecState *s = TI_K3_CLEC(obj);

    for (unsigned i = 0; i < TI_K3_CLEC_EVENTS; i++) {
        s->mrr[i] = CLEC_MRR_RESET;
    }
    s->gelrs = 0;
    s->gelrns = 0;
    /*
     * the input levels are the sources' (they lower them on their reset),
     * so are the ESM outputs (a fixed OR of sources)
     */
    memset(s->efr, 0, sizeof(s->efr));
    memset(s->edr, 0, sizeof(s->edr));
    s->updating = false;
}

/*
 * Out of reset (every source has set its line by now): the SoC outputs
 * fall first, and with them their loopback inputs; then an input still
 * high is an event at once, as after an ECR (MRR_j at reset has IS_LVL;
 * RTMAP 1 sends it nowhere).
 * HW-VERIFY(c7x): an event input that is high when the CLEC leaves reset sets its EFR flag at once (MRR_j resets with IS_LVL 1, so every input is taken as a level); TI: TRM 9.2.2.1 says the CLEC takes level and pulse inputs, workbook sheet 58 gives IS_LVL's reset as 1, silent on an input already high at reset; check: on an EVM keep MCU_TIMER0's interrupt (GIC SPI_IN 848, an MCU-domain source) high, do a MAIN domain warm reset from the MCU R5F (CTRLMMR_WKUP MAIN_WARM_RST_CTRL), then from a secure master read EFR_26 (0x7800A068) bit 16: set means the model is right
 */
static void ti_k3_clec_reset_exit(Object *obj, ResetType type)
{
    TIK3ClecState *s = TI_K3_CLEC(obj);

    ti_k3_clec_update(s);
    for (unsigned w = 0; w < CLEC_FLAG_WORDS; w++) {
        for (uint32_t v = s->level[w]; v; v &= v - 1) {
            ti_k3_clec_event(s, w * 32 + ctz32(v));
        }
    }
}

static void ti_k3_clec_init(Object *obj)
{
    TIK3ClecState *s = TI_K3_CLEC(obj);

    memory_region_init_io(&s->iomem, obj, &ti_k3_clec_ops, s,
                          TYPE_TI_K3_CLEC, TI_K3_CLEC_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->iomem);
    qdev_init_gpio_in(DEVICE(obj), ti_k3_clec_set_event, TI_K3_CLEC_EVENTS);
    qdev_init_gpio_in_named(DEVICE(obj), ti_k3_clec_set_esm_src,
                            TI_K3_CLEC_ESM_SRC,
                            TI_K3_CLEC_ESM_OUTS * TI_K3_CLEC_ESM_SRCS);
    qdev_init_gpio_out_named(DEVICE(obj), s->soc_irq, TI_K3_CLEC_SOC_OUT,
                             TI_K3_CLEC_SOC_OUTS);
    qdev_init_gpio_out_named(DEVICE(obj), s->esm_irq, TI_K3_CLEC_ESM_OUT,
                             TI_K3_CLEC_ESM_OUTS);
    qdev_init_gpio_out_named(DEVICE(obj), s->c7x_irq, TI_K3_CLEC_C7X_EVT,
                             TI_K3_CLEC_C7X_CORES * TI_K3_CLEC_C7X_EVTS);
    qdev_init_gpio_out_named(DEVICE(obj), s->ext_irq, TI_K3_CLEC_EXT_EVT,
                             TI_K3_CLEC_EXT_EVTS);
}

static const VMStateDescription vmstate_ti_k3_clec = {
    .name = TYPE_TI_K3_CLEC,
    .version_id = 3,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(mrr, TIK3ClecState, TI_K3_CLEC_EVENTS),
        VMSTATE_UINT32(gelrs, TIK3ClecState),
        VMSTATE_UINT32(gelrns, TIK3ClecState),
        VMSTATE_UINT32_ARRAY_V(efr, TIK3ClecState, TI_K3_CLEC_FLAG_WORDS, 2),
        VMSTATE_UINT32_ARRAY_V(level, TIK3ClecState, TI_K3_CLEC_FLAG_WORDS,
                               2),
        VMSTATE_UINT32_ARRAY_V(edr, TIK3ClecState, TI_K3_CLEC_FLAG_WORDS, 3),
        VMSTATE_UINT8_ARRAY_V(esm_src, TIK3ClecState, TI_K3_CLEC_ESM_OUTS,
                              3),
        VMSTATE_UINT64_V(soc_out, TIK3ClecState, 3),
        VMSTATE_UINT64_V(esm_out, TIK3ClecState, 3),
        VMSTATE_END_OF_LIST()
    },
};

static void ti_k3_clec_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    rc->phases.enter = ti_k3_clec_reset_enter;
    rc->phases.exit = ti_k3_clec_reset_exit;
    dc->vmsd = &vmstate_ti_k3_clec;
    dc->user_creatable = false;
}

static const TypeInfo ti_k3_clec_types[] = {
    {
        .name = TYPE_TI_K3_CLEC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3ClecState),
        .instance_init = ti_k3_clec_init,
        .class_init = ti_k3_clec_class_init,
    },
};

DEFINE_TYPES(ti_k3_clec_types)
