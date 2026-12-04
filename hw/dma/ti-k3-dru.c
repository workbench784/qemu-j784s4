/*
 * TI K3 Data Routing Unit (DRU): the J784S4's DRU0 (COMPUTE_CLUSTER0,
 * 0x6D000000), the C71SS DRUs DRU4-7 (0x68A00000 + 16 MB k, inside
 * each ti-j784s4-c7x), DMPAC0_DRU_0 and the four VPAC UTC DRUs (VPAC0
 * UTC0 0x03A00000, UTC1 0x03B00000; VPAC1 UTC0 0x03E00000, UTC1
 * 0x03F00000), one model of TI's one IP
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - TI's J784S4 TRM SPRUJ52E (September 2025) 10.4 "Data Routing Unit":
 *   10.4.3.1 (channels, queues, direct TR submission, TR removal,
 *   teardown), 10.4.3.4 (output events, Table 10-235 EVENT_SIZE), 10.4.3.5
 *   (TR formats: the DMA architecture's), 10.4.3.7 (errors), Table 10-236
 *   (SoC DRU features); 10.1.2.3 (the TR: Table 10-52 FLAGS, Tables 10-58
 *   to 10-62 the words each TR type has, Table 10-65 configuration
 *   specific flags, Table 10-68 FMTFLAGS, 10.1.2.3.5.16 DICNT3) and
 *   10.1.2.4.1.1 (Table 10-87 STATUS_TYPE, 10-88 submission error, 10-89
 *   unsupported feature INFO). The register workbook
 *   J784S4_Registers_Public_20250808.xlsx sheets 063 (DRU0) and 064-067
 *   (DRU4-7; sheets 32-40 are the same registers in C71SS0's view): the
 *   same DRU_PID 662C0902h and DRU_CAPABILITIES 188D9000D0F20h (TR types
 *   5, 8, 9, 10, 11; STATIC, local and global triggers; no EOL; no
 *   configuration specific features; AMODE up to 1, ELTYPE up to Bh, DFMT
 *   up to 1, SECTR up to 1), the QUEUE_CFG_j / QUEUE_STATUS_j (j 0-6),
 *   SET, CHNRT, CHRT, ATOMIC, CHCORE and CAUSE field tables; MMU_PID
 *   60F00000h.
 * - Channel strides (sheet 063 gives none for DRU0's channel arrays) and
 *   the register layout: TI's PDK 11.02 drv/udma/src/dru/V0/V0_2/
 *   cslr_dru.h CSL_DRU_t (CHNRT, CHRT, CHATOMIC, CHCORE 0x100 per channel,
 *   CHCORE's sets 0x40 apart), read as a reference only.
 * - DMPAC0_DRU_0 (0x0F600000, the DMPAC's UTC): the same block with the
 *   register workbook's sheet 088 (87_DMPAC0_DRU_0): DRU_PID 662C0900h,
 *   DRU_CAPABILITIES 59000D0F00h (TR types 8-11), QUEUE_CFG_j j 0-4; no
 *   PRI_MASK0, MMU or CHCORE in the sheet or in the TRM map (2.1: DRU,
 *   SET, QUEUE, CHNRT, CHRT, CHATOMIC, CAUSE), and neither CHNRT_CFG
 *   ATYPE (bit 25) nor CHRT_CTL FORCED_TEARDOWN (bit 28) in the sheet's
 *   field tables, its CHATOMIC_DEBUG words R (Table 10-236: no atomic
 *   direct submission), so properties "pid", "capabilities",
 *   "num-queues", "cpu-submit" and "forced-teardown" set the instance.
 * - The VPAC UTC DRUs: TRM 6.7.2.6 (UTC0 32 channels, UTC1 64), 6.7.2.4
 *   Tables 6-125 / 6-126 (their events into the VPAC INTD), 10.4.3.8
 *   Table 10-236 (no cache warm, no atomic or nonatomic direct TR
 *   submission, no data reformatting, events as a bit vector); workbook
 *   sheet 248_VPAC0 regions VPAC_DRU_UTC_VPAC0/1: DRU_PID 662C1102h (UTC0)
 *   and 662C0902h (UTC1), DRU_CAPABILITIES 59000D0F00h (TR types 8-11),
 *   QUEUE_CFG_j j 0-4, no MMU, uTLB or CHCORE region, CHNRT CFG without
 *   ATYPE; unlike DMPAC0_DRU_0 the sheet has PRI_MASK0 (MASK63-0 R/W)
 *   and CHRT_CTL FORCED_TEARDOWN. Properties "num-chans", "pid",
 *   "capabilities", "num-queues", "cpu-submit" false and "pri-mask0"
 *   true set them.
 * - How it is driven: TI's PDK 11.02 drv/udma (udma_ch.c
 *   Udma_chConfigUtc/Enable/Disable, udma_dru.c Udma_chDruSubmitTr,
 *   csl_dru.h CSL_druChSubmitTr: 32-bit writes of words 1-15, then word
 *   0; udma_event.c CSL_druChSetEvent) and its examples
 *   udma_dru_direct_tr_test (direct TR submission, completion polled at
 *   the INTA) and udma_dru_test (the UDMA's PSI-L path).
 *
 * What is modelled
 * ----------------
 * - The configuration space: PID, CAPABILITIES, PRI_MASK0, QUEUE_CFG_j
 *   (stored), QUEUE_STATUS_j (the channels whose head TR waits in the
 *   queue: queue_status()), the per-channel CFG / CHOES0 / CHST_SCHED (a write to an
 *   enabled channel, or to a channel that does not exist, is an address
 *   error and changes nothing: 10.4.3.1.2.1), CHRT_CTL, CHRT_SWTRIG,
 *   CHRT_STATUS_DET / STATUS_CNT, DRU_CAUSE_y.
 * - The CMMU and uTLB registers (+A000h-+FFFFh; cpu-submit instances, i.e.
 *   DRU0; a ti-j784s4-c7x keeps its own register file over DRU4-7's):
 *   TI's resets and field access from sheet 063 (ti-k3-dru-mmu.c.inc,
 *   generated; the uTLB arrays' 8 x 40h from sheet
 *   40), R/W fields stored, W fields read 0, MMU_PID and the R fields
 *   read their resets; a TLB_INV write sets TLB_INVC COMP (HW-VERIFY at
 *   mmu_write()).
 * - Direct TR submission (10.4.3.1.3.1) through the three nonatomic sets
 *   per channel: words 1-15 are stored, the write that holds word 0 (bits
 *   31:0 of SUBMIT_WORD0_1: a 32-bit write at +0 or a 64-bit write)
 *   submits; an address error if the channel is not CPU-owned and
 *   enabled, is tearing down, its FIFO is full or the TR type is not one
 *   DRU_CAPABILITIES lists. The atomic set needs one 64-byte burst; every
 *   master in QEMU writes at most 8 bytes at once, so a write there is the
 *   TRM's address error; reading it gives the TR at the head of the
 *   channel FIFO, the DEBUG NEXT_TR sets the ones behind it (STATIC reads
 *   0 once a teardown is asked for, 10.4.3.1.5).
 * - TR execution, never inside an MMIO write: a bottom half moves at most
 *   BH_BUDGET bytes, work left over goes on SLICE_NS of virtual time
 *   later, BH_BUDGET bytes per slice. Types 8 and 9 (4D block move), 10
 *   and 11 (2D block move), each with the words its table gives (Tables
 *   10-59 to 10-62: type 8 and 10 have no DICNT, the destination walks
 *   the source counts; 10 and 11 have no ICNT2/3, DIM2/3, DDIM2/3; 11 has
 *   DICNT0/1 only), from the source to the destination pattern
 *   (include/hw/dma/ti-k3-tr.h, the UDMAP engine's); a zero ICNT1-3 or
 *   DICNT1-3 counts as 1 (10.1.2.3.5.16, as the UDMAP engine); type 5
 *   (cache warm: no data, no cache here). STATIC (types 8 and 9 only,
 *   Table 10-52) TRs repeat until a teardown, with or without a trigger
 *   (10.1.2.3.4.2); the TRs behind wait. FMTFLAGS AMODE 1, circular
 *   addressing (10.1.2.3.6.1.2, 10.1.2.3.6.6.1, 10.4.3.5.2): per loop
 *   level linear or circular block 0/1 (AM0-3, CBK0/1) on the side DIR
 *   picks, TI's address_add() and mask code; an AMx of 3 is the
 *   unsupported feature INFO 8. FMTFLAGS ELTYPE 1-7 (10.1.2.3.6.3,
 *   Table 10-70: elements of 1.5, 2, 3, 4, 8, 16 and 32 bytes): a row
 *   is ICNT0 elements, its bytes rounded up to a whole byte
 *   (10.1.2.3.5.1); DIM1-3 stay address offsets; STATUS_CNT counts
 *   elements. FMTFLAGS DFMT 1, constant copy (10.1.2.3.6.4, Table
 *   10-71): nothing is read, the ADDR field is the constant written to
 *   each destination element of 1, 2, 3, 4 or 8 bytes (see the HW-VERIFY
 *   at fmt_dfmt_ok()). FMTFLAGS SECTR 1 (10.1.2.3.6.5, Tables 10-72
 *   to 10-78): before the TR's first read the 64-byte secondary TR at
 *   ADDR is fetched (once per run of the TR, after its trigger), its
 *   ADDR becomes the source's and, for SEC_TR_TYPE 0 (multiple buffer
 *   interleave), its 4 or 8 offsets pick the buffer of each ICNT1 row
 *   (see the HW-VERIFYs at pattern_addr() and sec_fetch()). TRIGGER0
 *   with its type against
 *   CHRT_SWTRIG's GLOBAL_TRIGGER0/1 and LOCAL_TRIGGER0, as the UDMAP's
 *   engine; TRIGGER1 is reserved for a direct TR (Table 10-52) and
 *   ignored. EVENT_SIZE events (Table 10-235) to the global event in
 *   CHOES0_j (the SoC's route) and the channel's LOCALOUT line; COMPLETE
 *   / ERROR lines at each TR's end. STATUS_DET CMD_ID and STATUS_CNT the
 *   counts of the last part given to the write side.
 * - Errors (10.4.3.7, Tables 10-87 to 10-89), in CHRT_STATUS_DET
 *   TYPE/INFO (kept until a teardown), DRU_CAUSE T_ERR and the ERROR
 *   line: ICNT0 (or DICNT0) 0 or byte totals that differ: submission
 *   error (3/0), no data; configuration specific flags (the DRU has none)
 *   and FMTFLAGS: unsupported feature (4, INFO the field); a bus error:
 *   transfer error (1, INFO bit 3 set for a read), the TR writes nothing
 *   more (the flush mode of 10.4.3.4) and ends; the next TR goes on.
 *   PAUSE_ON_ERR pauses the channel (CHRT_CTL PAUSE): writing PAUSE 0
 *   goes on with the next TR, a teardown drops the TRs left.
 * - Teardown (10.4.3.1.5): TEARDOWN stops new submissions; the TRs in the
 *   FIFO run, and when it is empty the whole CHRT_CTL clears (see the
 *   HW-VERIFY at teardown_check() on the field text that disagrees).
 *   FORCED_TEARDOWN drops the FIFO at once.
 * - The SET registers (dru_set +4000h) pulse the local lines.
 *
 * Not modelled
 * ------------
 * - (Modelled since: PSI-L TR submission from the UDMA's external
 *   channels, CHAN_TYPE_OWNER 1, with the "udmap" link: psil_tr(); such a
 *   channel takes no direct TR, address error as the TRM says; a PSI-L TR
 *   for a channel the UDMA does not own is answered at once with a
 *   submission error, INFO 2.)
 * - FMTFLAGS values DRU_CAPABILITIES allows other than the ones above:
 *   ELTYPE 8-Bh (elements of one size read, of another written: Table
 *   10-70 gives the two sizes, no TI text the bits kept, added or their
 *   order), 1.5-byte elements whose source and destination rows differ
 *   (odd ICNT0 or DICNT0) or as a constant, a constant for 16- and
 *   32-byte elements (the constant is "up to" 64 bits), a secondary TR
 *   with the constant copy or with circular addressing on the source,
 *   compression of 10.4.3.3: logged once with -d unimp, the TR ends as
 *   the unsupported feature it would be beyond the capability. DFMT 2-4
 *   (transpose, reverse, reverse transpose) are beyond DFMT's maximum of
 *   1 in DRU_CAPABILITIES: unsupported feature, TI's answer (see the
 *   HW-VERIFY at fmt_dfmt_ok() on 10.4.3.5.1). The CMMU's function
 *   (S1_EN, the table walk, TDAR translations, the TLB and uTLB lookups)
 *   and ATYPE (virtual addresses): all addresses are physical, logged
 *   once; no public TI document gives the CMMU's walk.
 *   Queue arbitration, QoS, ORDERID, REARB_WAIT: stored only; channels
 *   run in queue then channel order. ECC, the embedded firewalls, the
 *   protocol error.
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/main-loop.h"
#include "qemu/timer.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/irq.h"
#include "hw/dma/ti-k3-dru.h"
#include "hw/dma/ti-k3-udmap.h"
#include "hw/dma/ti-k3-tr.h"
#include "hw/misc/ti-k3-routeid.h"
#include "system/address-spaces.h"
#include "system/dma.h"
#include "migration/vmstate.h"
#include "trace.h"

/* DRU0's (sheet 063): the property defaults */
#define DRU_PID                 0x662C0902ULL
#define DRU_CAPABILITIES        0x188D9000D0F20ULL

/* regions (CSL_DRU_t; TRM sheet 063 region bases) */
#define R_DRU                   0x00000
#define R_SET                   0x04000
#define R_QUEUE                 0x08000
#define R_MMU                   0x0A000
#define R_UTLB                  0x0C000
#define R_CHNRT                 0x40000
#define R_CHRT                  0x60000
#define R_ATOMIC                0x80000
#define R_CHCORE                0xA0000
#define R_CHCOREHI              0xC0000
#define R_CAUSE                 0xE0000
#define CH_STRIDE               0x100

#define CFG_PAUSE_ON_ERR        (1ULL << 31)
#define CFG_ATYPE               (1ULL << 25)
#define CFG_OWNER               (1ULL << 19)
#define CFG_WMASK               (CFG_PAUSE_ON_ERR | CFG_ATYPE | CFG_OWNER)
#define QUEUE_CFG_WMASK         0xFFFF07F7ULL

/*
 * DRU0's CMMU and uTLB registers (TRM 10.4.3.2: "the CMMU is same as the
 * one associated with C71SS"; the register workbook gives the fields, no
 * public TI document the CMMU's walk): TI's resets and access per field,
 * generated from the workbook. No translation is modelled.
 */
typedef struct TIK3DruMmuReg {
    hwaddr off;                 /* from the DRU base */
    unsigned count;
    hwaddr stride;
    uint64_t reset;
    uint64_t rw;                /* R/W fields: stored */
    uint64_t wo;                /* W fields: taken, read 0 */
    const char *name;
} TIK3DruMmuReg;

static const TIK3DruMmuReg dru_mmu_regs[] = {
#include "ti-k3-dru-mmu.c.inc"
};

#define MMU_TLB_INV             0x0A200
#define MMU_TLB_INVC            0x0A280
#define MMU_TLB_INVC_COMP       1ULL

#define CTL_ENABLE              (1U << 31)
#define CTL_TEARDOWN            (1U << 30)
#define CTL_PAUSE               (1U << 29)
#define CTL_FTDOWN              (1U << 28)

#define STATUS_CH_ACTIVE        (1ULL << 63)
#define STATUS_WR_ACTIVE        (1ULL << 62)
#define STATUS_RD_ACTIVE        (1ULL << 61)

/* TR FLAGS (TRM Table 10-52, shared with the UDMAP) */
#define TR_TYPE(f)              ((f) & 0xf)
#define TR_STATIC               (1U << 4)
#define TR_EVENT_SIZE(f)        (((f) >> 6) & 3)
#define TR_TRIGGER1_MASK        (0xfU << 12)    /* TRIGGER1, its TYPE */
#define TR_CMD_ID(f)            (((f) >> 16) & 0xff)
#define TR_CSF(f)               ((f) >> 24)

/*
 * CHRT_STATUS_DET STATUS_TYPE (3:0) and INFO (7:4): the TR response codes
 * of TRM 10.1.2.4.1.1 (Table 10-87 types, 10-88 submission error INFO,
 * 10-89 unsupported feature INFO).
 */
#define ST_TRANSFER             1
#define ST_SUBMISSION           3
#define ST_UNSUPPORTED          4
#define ERR_CODE(type, info)    ((uint8_t)((info) << 4 | (type)))
#define INFO_SUB_FULL           1       /* Table 10-88 */
#define INFO_SUB_OWNER          2
#define INFO_READ               8       /* 10.1.2.4.1.1.1: the read bit */
/* HW-VERIFY(dma): a bus error the DRU gets reports CBA status 1 in the low 3 bits of the transfer error's INFO (bit 3 is the TRM's read bit): 91h in STATUS_DET 7:0 for a read, 11h for a write; TI: TRM 10.1.2.4.1.1.1 gives the INFO layout (3-bit CBA status, read bit) but no CBA status values; check: DRU0 channel 0 enabled, one type 8 TR reading the unmapped 0x0000_0800 (nonatomic set 2, word 0 last at 0x6D0A0080), read 0x6D060010 bits 7:0; then one writing there */
#define INFO_CBA_ERR            1
#define INFO_CSF                3
/* HW-VERIFY(dma): a nonatomic submission of a TR with ICNT0 0, or of a type 9 or 11 TR whose DICNT0 is 0 or whose DICNT0-3 bytes differ from its ICNT0-3 bytes, is taken (no address error) and the TR ends as a submission error with INFO 0 (03h in STATUS_DET 7:0), no data moved; TI: Table 10-88 lists only "ICNT0 was 0", 10.1.2.3.5.16 says the totals "must equal", 10.1.2.4.1.1.3 returns a submission error "for a TR that is received that cannot be run", 10.4.3.1.3.1 checks "legal values" (address error) for the atomic set only; check: DRU0 channel 0, a type 8 TR with ICNT0 0 (see whether the write faults), then a type 9 TR with ICNT0 64 and DICNT0 32 (the rest 1), read 0x6D060010 bits 7:0 and the destination */

/*
 * DRU time: BH_BUDGET bytes at once (in the bottom half the MMIO write
 * schedules), then BH_BUDGET bytes per SLICE_NS of virtual time.
 * HW-VERIFY(dma): a DRU moves 1 MiB per 100 us (about 10 GB/s) over all its channels; TI: TRM 10.4 gives no transfer rate; check: on DRU0 time a type 8 TR of 64 MiB (ICNT0 65535, ICNT1 1024) with the A72's generic timer from the SUBMIT_WORD0_1 write until CHRT_STATUS_DET TR_CNT (0x6D060010 bits 23:16) reads 0
 */
#define BH_BUDGET               (1024 * 1024)
#define SLICE_NS                100000
#define CHUNK                   4096

/* FMTFLAGS fields (Table 10-68), their DRU_CAPABILITIES maximum and
 * their unsupported feature INFO (Table 10-89) */
static const struct {
    uint8_t shift, width, cap_shift, cap_width, info;
    const char *name;
} fmt_fields[] = {
    { 0, 3, 32, 3, 4, "AMODE" },
    { 4, 4, 35, 4, 5, "ELTYPE" },
    { 8, 4, 39, 4, 6, "DFMT" },
    { 12, 2, 43, 4, 7, "SECTR" },
};

/*
 * FMTFLAGS ELTYPE (7:4), TRM 10.1.2.3.6.3: the bits of an element for
 * the encodings with one size on both sides (Table 10-70, 0-7: 1, 1.5,
 * 2, 3, 4, 8, 16, 32 bytes). 8-Bh read elements of one size and write
 * another: not modelled, TI gives the sizes only.
 */
#define FMT_ELTYPE(fmt)         extract32(fmt, 4, 4)
#define FMT_DFMT(fmt)           extract32(fmt, 8, 4)
#define FMT_DFMT_CONST          1       /* Table 10-71: constant copy */

static const uint16_t eltype_bits[] = { 8, 12, 16, 24, 32, 64, 128, 256 };

/*
 * TRM 10.1.2.3.5.1: with FMTFLAGS the bytes of the inner loop are "ICNT0
 * times the Element size rounded up to the nearest byte"
 */
static uint32_t row_bytes(uint16_t cnt0, unsigned bits)
{
    return DIV_ROUND_UP((uint32_t)cnt0 * bits, 8);
}

/*
 * Whether ELTYPE @el is modelled for this TR: whole-byte elements
 * always; 1.5-byte elements when the source and destination rows hold
 * the same bytes (the same ICNT0 and DICNT0, or both even: no row ends
 * in half a byte). Zero counts are left to the submission error.
 */
static bool fmt_eltype_ok(const TIK3TrRecord *t, unsigned el)
{
    if (el >= ARRAY_SIZE(eltype_bits)) {
        return false;
    }
    if (eltype_bits[el] % 8 == 0 || !t->icnt[0] || !t->dicnt[0]) {
        return true;
    }
    return t->icnt[0] == t->dicnt[0] || !((t->icnt[0] | t->dicnt[0]) & 1);
}

/*
 * Whether DFMT @dfmt is modelled with the TR's ELTYPE: the constant copy
 * for elements of 1, 2, 3, 4 and 8 bytes.
 * HW-VERIFY(dma): a constant copy TR (FMTFLAGS DFMT 1) reads nothing and writes to every destination element the low bytes of the TR's 64-bit ADDR field, the least significant byte at the element's lowest address (a 2-byte element takes ADDR 15:0, an 8-byte one all of it); TI: Table 10-71 "Constant Copy. The input block is not an address but the address is up to a 64-bit constant", which bytes of ADDR an element shorter than 8 bytes takes and their order in memory are not said; check: DRU0 channel 0, a type 8 TR with FMTFLAGS 0x120 (DFMT 1, ELTYPE 2), ADDR 0x1122334455667788, ICNT0 4, the rest 1, DADDR 0x80200000 (nonatomic set 2, word 0 last at 0x6D0A0080): 88 77 88 77 88 77 88 77 at 0x80200000 means the model is right
 * HW-VERIFY(dma): DRU0 ends a TR with FMTFLAGS DFMT 2 (transpose), 3 or 4 as an unsupported feature, INFO 6 (64h in STATUS_DET 7:0), no data moved; TI: the documents disagree: DRU_CAPABILITIES DFMT, "Maximum data reformatting function that is supported", resets to 1 and Table 10-71 gives 1 as the constant copy and 2 as the transpose, while TRM 10.4.3.5 and 10.4.3.5.1 say "The DRU supports the transpose data reformatting function"; the register is followed; check: DRU0 channel 0, a type 8 TR with FMTFLAGS 0x240 (DFMT 2, ELTYPE 4), ICNT0 4, ICNT1 4, DIM1 16, DDIM1 16 over a 4 x 4 table of 32-bit words: read 0x6D060010 bits 7:0 (64h means the model is right) and the destination (rows as columns means the DRU transposes)
 */
static bool fmt_dfmt_ok(unsigned dfmt, unsigned el)
{
    return dfmt == FMT_DFMT_CONST && el < ARRAY_SIZE(eltype_bits) &&
           eltype_bits[el] % 8 == 0 && eltype_bits[el] <= 64;
}

/*
 * The TR's loops in bytes: level 0 is the row's bytes (row_bytes()),
 * levels 1-3 the counts; @bits the element's size (8 without FMTFLAGS:
 * type 5, or an ELTYPE the TR ends on)
 */
static unsigned tr_shape(const TIK3TrRecord *t, unsigned type, uint32_t fmt,
                         uint32_t *sc, uint32_t *dc)
{
    unsigned el = FMT_ELTYPE(fmt);
    unsigned bits = type == 5 || el >= ARRAY_SIZE(eltype_bits) ? 8 :
                    eltype_bits[el];

    sc[0] = row_bytes(t->icnt[0], bits);
    dc[0] = row_bytes(t->dicnt[0], bits);
    for (unsigned k = 1; k < 4; k++) {
        sc[k] = t->icnt[k];
        dc[k] = t->dicnt[k];
    }
    return bits;
}

static uint64_t shape_total(const uint32_t *cnt)
{
    return (uint64_t)cnt[0] * cnt[1] * cnt[2] * cnt[3];
}

/* ti_k3_tr_level_unit() in bytes */
static uint64_t shape_unit(const uint32_t *cnt, unsigned level)
{
    uint64_t unit = cnt[0];

    for (unsigned k = 1; k < level; k++) {
        unit *= cnt[k];
    }
    return unit;
}

/*
 * FMTFLAGS AMODE 1, circular addressing (TRM 10.1.2.3.6.1.2, 10.4.3.5.2;
 * AMODE SPECIFIC per Tables 10-79, 10-80 and 10-82): CBK0 (19:16), CBK1
 * (23:20), AM0-3 (25:24 ... 31:30) per loop level (0 linear, 1 block 0,
 * 2 block 1, 3 reserved); DIR (bit 3) picks the side, the other is
 * linear.
 */
#define FMT_AMODE_CIRC          1
#define FMT_DIR                 (1U << 3)
#define INFO_AMODE_SPECIFIC     8

static bool fmt_circ_reserved(uint32_t fmt)
{
    for (unsigned k = 0; k < 4; k++) {
        if (extract32(fmt, 24 + 2 * k, 2) == 3) {
            return true;
        }
    }
    return false;
}

/*
 * Per loop level the address bits circular addressing holds fixed (0:
 * linear), by TI's compute_circular_address_masks() (10.1.2.3.6.6.1):
 * block 0 is 2^(CBK0 + 9) bytes, block 1 2^(CBK0 + CBK1 + 10) clamped to
 * 4 GB.
 * HW-VERIFY(dma): circular block 1 is 2^(CBK0 + CBK1 + 10) bytes up to 4 GB (encodings 19-23 give 256 MB to 4 GB, 24 and up 4 GB); TI: the mask code of 10.1.2.3.6.6.1 ("clamp to 4GB maximum size") and 10.1.2.3.6.6.1.1 ("Circular block 1 supports sizes ranging from 1K bytes to 4G bytes") say so, while Table 10-81 decodes 19-23 as 1M and marks 24-31 Reserved; the code is followed; check: DRU0 channel 0, a type 8 TR with FMTFLAGS AMODE 1, CBK0 15, CBK1 3, AM1 2 (0x08F30001), ICNT0 64, ICNT1 2, DIM1 0x100000 from 0x80000000: the second row read from 0x80100000 means the model is right, from 0x80000000 that the table's 1M is
 */
static void fmt_circ_masks(uint32_t fmt, uint64_t *mask)
{
    unsigned cbk0 = extract32(fmt, 16, 4), cbk1 = extract32(fmt, 20, 4);
    unsigned bs0 = cbk0 + 9, bs1 = MIN(cbk0 + cbk1 + 10, 32);

    for (unsigned k = 0; k < 4; k++) {
        unsigned am = extract32(fmt, 24 + 2 * k, 2);

        mask[k] = am == 1 ? ~0ULL << bs0 : am == 2 ? ~0ULL << bs1 : 0;
    }
}

/*
 * TI's address_add() (10.1.2.3.6.1.2) for an offset of @off: the bits of
 * @mask stay, the others wrap; n adds of one step are one add of n steps
 */
static uint64_t circ_add(uint64_t base, uint64_t off, uint64_t mask)
{
    return (base & mask) | ((base + off) & ~mask);
}

/*
 * ti_k3_tr_pattern_addr() with the loop levels' circular masks @mask:
 * the address of byte @k, and in @run how many bytes from there are
 * contiguous (to the end of the ICNT0 row or to the block's wrap);
 * @cnt is the TR's byte shape (tr_shape()). With @n_off interleave
 * offsets @off (a secondary TR, sec_fetch()) row i1 is line i1 / n_off
 * of buffer i1 % n_off: off[i1 % n_off] + (i1 / n_off) x DIM1.
 * HW-VERIFY(dma): with a multiple buffer interleave secondary TR of N offsets, row i of the TR (ICNT1 loop) is read at the secondary ADDR + OFFSET(i mod N) + (i div N) x DIM1 (+ the ICNT2/3 dimensions), the offsets signed 32-bit: buffer k starts at OFFSETk, so OFFSET0 is the first buffer's (usually 0); TI: Figure 10-4 draws buffer 2-4 at OFFSET1-3 and reads one line of each in turn, the Note "ICNT1 should be equal to the height of the transfer blocks times the number of offsets", while the text says "After finishing the inner loop the next address will be SEC_TR_ADDRESS + OFFSET0"; the figure is followed; check: DRU0 channel 0, a type 8 TR with FMTFLAGS 0x1000, ICNT0 16, ICNT1 8, DIM1 0x100, DDIM1 16, ADDR at a secondary TR of ADDR 0x80100000, word 2 0, OFFSET0-3 = 0x40, 0x1000, 0x2000, 0x3000: the destination's first 16 bytes from 0x80100040 means the model is right, from 0x80100000 that the text's reading holds
 */
static uint64_t pattern_addr(uint64_t base, const uint32_t *cnt,
                             const int64_t *dim, const uint64_t *mask,
                             const uint32_t *off, unsigned n_off,
                             uint64_t k, uint64_t *run)
{
    uint64_t i0 = k % cnt[0], q = k / cnt[0];
    uint64_t i1 = q % cnt[1], i2, i3, a;
    int64_t row = i1 * dim[1];

    q /= cnt[1];
    i2 = q % cnt[2];
    i3 = q / cnt[2];
    if (n_off) {
        row = (int64_t)(int32_t)off[i1 % n_off] + (i1 / n_off) * dim[1];
    }
    a = circ_add(base, i3 * dim[3], mask[3]);
    a = circ_add(a, i2 * dim[2], mask[2]);
    a = circ_add(a, row, mask[1]);
    a = circ_add(a, i0, mask[0]);
    *run = cnt[0] - i0;
    if (mask[0]) {
        *run = MIN(*run, (~mask[0] + 1) - (a & ~mask[0]));
    }
    return a & TI_K3_TR_ADDR_MASK;
}

/*
 * FMTFLAGS SECTR (13:12), TRM 10.1.2.3.6.5, Table 10-72: 1 fetches a
 * 64-byte secondary TR from the TR's ADDR before the first read (2, 128
 * bytes, is beyond DRU_CAPABILITIES' SECTR maximum of 1). Its words 0-1
 * are the real ADDR, word 2 the SECONDARY TR FLAGS (Tables 10-74/10-75:
 * SEC_TR_TYPE 3:0, 0 multiple buffer interleave, 1-15 reserved; Table
 * 10-77: NUMOFFSET 5:4, 0 four offsets, 1 eight, 2 sixteen), words 4 on
 * OFFSET0-15 (Table 10-78).
 */
#define FMT_SECTR(fmt)          extract32(fmt, 12, 2)
#define FMT_SECTR_64            1
#define INFO_SECTR              7       /* Table 10-89 */
#define SEC_TR_SIZE             64
#define SEC_FLAGS(b)            ldl_le_p((b) + 8)
#define SEC_TYPE_INTERLEAVE     0

static bool tr_type_ok(TIK3DruState *s, unsigned type)
{
    return (s->capabilities >> type) & 1;
}

static TIK3DruChan *chan_at(TIK3DruState *s, hwaddr off, hwaddr base,
                            uint32_t *ch)
{
    *ch = (off - base) / CH_STRIDE;
    return *ch < s->num_chans ? &s->chan[*ch] : NULL;
}

static uint8_t *fifo_entry(TIK3DruChan *c, unsigned i)
{
    return c->fifo[(c->fifo_head + i) % TI_K3_DRU_FIFO];
}

void ti_k3_dru_set_event_route(TIK3DruState *s,
                               void (*fn)(void *opaque, uint32_t gevt),
                               void *opaque)
{
    s->event = fn;
    s->event_opaque = opaque;
}

/* The channel's EVENT_SIZE event: PSI-L global event and LOCALOUT line */
static void chan_event(TIK3DruState *s, uint32_t ch)
{
    /*
     * HW-VERIFY(dma): EVT_NUM FFFFh in CHOES0_j sends no global event (the PSI-L event lane's "none"); any other value, 0 too (the reset), is sent; TI: TRM 10.4.3.4 and the workbook CHOES0 EVT_NUM ("global event number to generate") name no disabled value; TI's PDK writes UDMA_EVENT_INVALID (FFFFh) before it has an event (udma_ch.c Udma_chConfigUtc); check: DRU0 channel 0 with CHOES0 = 0 and a main INTA VINT bit mapped to global event 0 (TISCI RM_IRQ_SET), run one TR and read the VINT's STATUS: set means event 0 is sent
     */
    uint32_t gevt = s->chan[ch].choes0 & 0xffff;

    trace_ti_k3_dru_event(s->name, ch, gevt);
    if (gevt != 0xffff) {
        if (s->event) {
            s->event(s->event_opaque, gevt);
        } else {
            qemu_log_mask(LOG_UNIMP, "%s: channel %u event %u: no event "
                          "route\n", s->name, ch, gevt);
        }
    }
    qemu_irq_pulse(s->local_out[ch]);
}

static bool mem_rw(TIK3DruState *s, uint64_t addr, void *buf, uint64_t len,
                   bool is_write)
{
    MemTxAttrs attrs = MEMTXATTRS_UNSPECIFIED;

    if (s->route_id) {
        attrs = ti_k3_routeid_attrs(attrs, s->route_id);
    } else if (s->initiator_tag) {
        attrs = ti_k3_initiator_attrs(attrs, s->initiator_tag);
    }
    return (is_write ?
            dma_memory_write(&address_space_memory, addr, buf, len, attrs) :
            dma_memory_read(&address_space_memory, addr, buf, len, attrs))
           == MEMTX_OK;
}

static void tr_error(TIK3DruState *s, uint32_t ch, uint8_t code,
                     const char *what, uint64_t addr)
{
    TIK3DruChan *c = &s->chan[ch];

    if (c->tr_err) {
        return;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "%s: channel %u: %s (0x%" PRIx64 ")\n",
                  s->name, ch, what, addr);
    c->tr_err = true;
    c->cause_err = true;
    c->status_det = (c->status_det & ~0xffULL) | code;
}

/*
 * Fetch the head TR's secondary TR from @addr (TRM 10.1.2.3.6.5.2.2:
 * "The first access from the channel will be a read of the secondary
 * TR"; the channel loads the offsets and the secondary ADDR becomes the
 * TR's). Its STATUS_DET INFO/TYPE when it cannot be used, else 0.
 * HW-VERIFY(dma): a secondary TR whose SEC_TR_TYPE is 1-15 (reserved) or whose NUMOFFSET is 2 (16 offsets, a 128-byte secondary TR, under SECTR 1) or 3 ends the TR as an unsupported feature, INFO 7 (74h in STATUS_DET 7:0), no data moved; a bus error on its fetch is a transfer error on a read (INFO 9, 91h); TI: Table 10-75 gives 1-15 as "Reserved", Table 10-77 NUMOFFSET 0-2 and 10.1.2.3.6.5.2.2 "16 offsets will require 128 bytes", Table 10-89 INFO 7 "SECTR Field not supported", the reaction to these values is not said; check: DRU0 channel 0, a type 8 TR with FMTFLAGS 0x1000 (SECTR 1), ICNT0 16, ICNT1 4, its ADDR at a secondary TR whose word 2 is 1 (SEC_TR_TYPE 1): read 0x6D060010 bits 7:0 and the destination
 */
static uint8_t sec_fetch(TIK3DruState *s, TIK3DruChan *c, uint64_t addr,
                         const char **why)
{
    uint8_t b[SEC_TR_SIZE];
    uint32_t flags;
    unsigned n;

    if (!mem_rw(s, addr, b, sizeof(b), false)) {
        *why = "bus error reading the secondary TR";
        return ERR_CODE(ST_TRANSFER, INFO_READ | INFO_CBA_ERR);
    }
    flags = SEC_FLAGS(b);
    n = 4 << extract32(flags, 4, 2);
    if (extract32(flags, 0, 4) != SEC_TYPE_INTERLEAVE ||
        n > TI_K3_DRU_SEC_OFFSETS) {
        *why = "secondary TR: SEC_TR_TYPE reserved or NUMOFFSET beyond "
               "a 64-byte secondary TR";
        return ERR_CODE(ST_UNSUPPORTED, INFO_SECTR);
    }
    c->sec_addr = ldq_le_p(b) & TI_K3_TR_ADDR_MASK;
    c->sec_n = n;
    for (unsigned i = 0; i < n; i++) {
        c->sec_off[i] = ldl_le_p(b + 16 + 4 * i);
    }
    c->sec_loaded = true;
    return 0;
}

/*
 * The TR as its TYPE lays it out (TRM Tables 10-58 to 10-62): type 8 and
 * 10 have no DICNT (words 14-15 reserved: the destination walks the
 * source counts with DDIM1-3), type 9 has DICNT0-3, type 11 DICNT0/1;
 * types 10 and 11 have no ICNT2/3, DIM2/3, DDIM2/3 (words 5-7 and 12-13
 * reserved). A zero ICNT1-3 or DICNT1-3 counts as 1 (TRM 10.1.2.3.5.16:
 * a zero count is "NOT included in the multiplication"; the UDMAP engine
 * reads it so too). TRIGGER1 and its type are "reserved for a Direct TR"
 * (Table 10-52): cleared, the TR runs on TRIGGER0 alone.
 * HW-VERIFY(dma): a TR with ICNT1, ICNT2 or ICNT3 = 0 (or DICNT1-3 of a type 9 TR) runs as if that count were 1; TI: TRM 10.1.2.3.5.16 leaves zero counts out of the totals, the loop nest of 10.1.2.3.2.1 would run a zero count no times, what the DRU moves is not said; check: DRU0 channel 0 enabled, a type 8 TR with ICNT0 64, ICNT1 0, ICNT2 = ICNT3 = 1 (nonatomic set 2, word 0 last at 0x6D0A0080): 64 bytes copied and 0x6D060010 bits 7:0 reading 0 means the model is right
 */
static void tr_read(TIK3TrRecord *t, const uint8_t *rec)
{
    unsigned type;

    ti_k3_tr_parse(t, rec);
    t->flags &= ~TR_TRIGGER1_MASK;
    type = TR_TYPE(t->flags);
    if (type == 10 || type == 11) {
        t->icnt[2] = t->icnt[3] = 1;
        t->dim[2] = t->dim[3] = 0;
        t->ddim[2] = t->ddim[3] = 0;
    }
    if (type == 11) {
        t->dicnt[2] = t->dicnt[3] = 1;
    } else if (type != 9) {
        memcpy(t->dicnt, t->icnt, sizeof(t->dicnt));
    }
    ti_k3_tr_zero_counts_as_one(t->icnt);
    ti_k3_tr_zero_counts_as_one(t->dicnt);
}

/*
 * Why the TR cannot run: its STATUS_DET INFO/TYPE (0: it can), and in
 * *@why for the log
 */
static uint8_t tr_check(TIK3DruState *s, uint32_t ch, const TIK3TrRecord *t,
                        uint32_t fmt, const char **why)
{
    unsigned type = TR_TYPE(t->flags);

    /* HW-VERIFY(dma): a TR with any configuration specific flag (FLAGS 31:24) set ends as an unsupported feature, INFO 3 (34h in STATUS_DET 7:0), no data moved, no event suppressed; TI: DRU_CAPABILITIES RSVD_CONF_SPEC "This implementation has no configuration specific features", Table 10-65 gives SUPR_EVT and the other flags to types 0-4 and 15 only, Table 10-89 INFO 3 "CONFIGURATION SPECIFIC not supported"; whether the DRU checks or ignores the field is not said; check: DRU0 channel 0, a type 8 TR of 64 bytes with FLAGS bit 26 (SUPR_EVT) set: read 0x6D060010 bits 7:0, the destination and the channel's INTA event */
    if (TR_CSF(t->flags)) {
        *why = "configuration specific flags (the DRU has none)";
        return ERR_CODE(ST_UNSUPPORTED, INFO_CSF);
    }
    /*
     * TRM 10.1.3.22.1.2: a TR type the UTC does not support ends as
     * UNSUPPORTED_ERR TR_TYPE (04h). Only a TR from PSI-L gets here with
     * one: a direct submission of it is refused (submit()).
     */
    if (!tr_type_ok(s, type)) {
        *why = "a TR type DRU_CAPABILITIES does not list";
        return ERR_CODE(ST_UNSUPPORTED, 0);
    }
    if (type == 5) {
        return 0;           /* cache warm: word 8 is CACHE FLAGS (10-58) */
    }
    for (unsigned i = 0; i < ARRAY_SIZE(fmt_fields); i++) {
        unsigned v = extract32(fmt, fmt_fields[i].shift, fmt_fields[i].width);
        unsigned max = extract64(s->capabilities, fmt_fields[i].cap_shift,
                                 fmt_fields[i].cap_width);

        if (!v) {
            continue;
        }
        if (i == 0 && v == FMT_AMODE_CIRC && v <= max) {
            /* HW-VERIFY(dma): a circular addressing TR (AMODE 1) with an AMx of 3 ends as an unsupported feature, INFO 8 (84h in STATUS_DET 7:0), no data moved; TI: Table 10-82 gives AMx 11b as "Reserved", Table 10-89 INFO 8 "AMODE SPECIFIC Field not supported", whether the DRU checks AMx is not said; check: DRU0 channel 0, a type 8 TR of 64 bytes with FMTFLAGS 0x03000001 (AM0 3): read 0x6D060010 bits 7:0 and the destination */
            if (fmt_circ_reserved(fmt)) {
                *why = "AMODE SPECIFIC: an AMx of 3 (reserved)";
                return ERR_CODE(ST_UNSUPPORTED, INFO_AMODE_SPECIFIC);
            }
            continue;               /* circular addressing: modelled */
        }
        if (i == 1 && v <= max && fmt_eltype_ok(t, v)) {
            continue;               /* one element size on both sides */
        }
        if (i == 2 && v <= max && fmt_dfmt_ok(v, FMT_ELTYPE(fmt))) {
            continue;               /* constant copy */
        }
        /*
         * a 64-byte secondary TR on a read side that is linear: not with
         * the constant copy (nothing read) or circular addressing on the
         * source (DIR 0)
         */
        if (i == 3 && v == FMT_SECTR_64 && v <= max &&
            FMT_DFMT(fmt) != FMT_DFMT_CONST &&
            !((fmt & 7) == FMT_AMODE_CIRC && !(fmt & FMT_DIR))) {
            continue;
        }
        if (v <= max && !s->fmt_logged) {
            s->fmt_logged = true;
            qemu_log_mask(LOG_UNIMP, "%s: channel %u: TR FMTFLAGS %s %u "
                          "(DRU_CAPABILITIES allows up to %u) not "
                          "modelled: the TR ends as unsupported\n", s->name,
                          ch, fmt_fields[i].name, v, max);
        }
        *why = fmt_fields[i].name;
        return ERR_CODE(ST_UNSUPPORTED, fmt_fields[i].info);
    }
    if (!t->icnt[0] || !t->dicnt[0]) {
        *why = "ICNT0 (or DICNT0) is 0";
        return ERR_CODE(ST_SUBMISSION, 0);
    }
    if (ti_k3_tr_total(t->icnt) != ti_k3_tr_total(t->dicnt)) {
        *why = "source and destination byte totals differ";
        return ERR_CODE(ST_SUBMISSION, 0);
    }
    return 0;
}

/*
 * CHRT_STATUS_CNT: the counts the byte shape @cnt has left at byte @k of
 * the pattern; its row is @el0 elements of @bits bits (the elements
 * begun count as given)
 */
static uint64_t cnt_left(const uint32_t *cnt, uint16_t el0, unsigned bits,
                         uint64_t k)
{
    uint64_t i0, q, i1, i2, i3;

    if (!cnt[0]) {              /* a TR with ICNT0 0: its counts */
        return (uint64_t)cnt[1] << 16 | (uint64_t)cnt[2] << 32 |
               (uint64_t)cnt[3] << 48;
    }
    i0 = k % cnt[0];
    q = k / cnt[0];
    i1 = q % cnt[1];
    q /= cnt[1];
    i2 = q % cnt[2];
    i3 = q / cnt[2];
    return (el0 - i0 * 8 / bits) | (uint64_t)(cnt[1] - i1) << 16 |
           (uint64_t)(cnt[2] - i2) << 32 | (uint64_t)(cnt[3] - i3) << 48;
}

/* The TR gives a part to the write side: STATUS_DET CMD_ID, STATUS_CNT */
static void tr_given(TIK3DruChan *c, const TIK3TrRecord *t,
                     const uint32_t *dc, unsigned bits, uint64_t k)
{
    /* HW-VERIFY(dma): CHRT_STATUS_DET CMD_ID and CHRT_STATUS_CNT change when a TR gives data to the write side (CMD_ID also when a TR without data ends), STATUS_CNT holds the destination counts left at the start of that part (ICNT0 bytes left in the row, ICNT1-3 the loops left, the current one counted) and the TR's whole counts while it waits at its start; TI: the workbook's fields are "the last cmd_id given to the write queue" and "the last icnt0-3 given to the write queue", the size of a part is not said (the model gives at most a row of 4 KiB); check: DRU0 channel 0, a type 8 TR of 3 rows of 8 bytes gated by TRIGGER0 type 0, read 0x6D060018 before and after each GLOBAL_TRIGGER0 (0x6D060008 = 1) */
    c->status_det = (c->status_det & ~0xff00ULL) |
                    ((uint64_t)TR_CMD_ID(t->flags) << 8);
    c->status_cnt = cnt_left(dc, t->dicnt[0], bits, k);
}

/* Remove the head TR; the TR's end */
static void tr_retire(TIK3DruState *s, uint32_t ch)
{
    TIK3DruChan *c = &s->chan[ch];

    c->fifo_head = (c->fifo_head + 1) % TI_K3_DRU_FIFO;
    c->fifo_len--;
    c->tr_done = 0;
    c->sec_loaded = false;
    c->tr_allow[0] = c->tr_allow[1] = 0;
    trace_ti_k3_dru_tr_done(s->name, ch, c->tr_err);
    if ((c->cfg & CFG_OWNER) && s->udmap) {
        /*
         * A TR from the UDMA: its Transfer Response, with this TR's
         * STATUS_DET TYPE/INFO (10.1.3.21: one per TR, in order)
         */
        ti_k3_udmap_utc_response(s->udmap, s->psil_thread + ch,
                                 c->tr_err ? c->status_det & 0xff : 0);
    }
    if (c->tr_err) {
        qemu_irq_pulse(s->error[ch]);
        if (c->cfg & CFG_PAUSE_ON_ERR) {
            /*
             * CFG PAUSE_ON_ERR: "the channel will pause and wait for SW to
             * investigate and un-pause the channel"
             * HW-VERIFY(dma): with PAUSE_ON_ERR a TR's error sets CHRT_CTL PAUSE (it reads 1 after the error); writing PAUSE 0 goes on with the next TR, a TEARDOWN drops the TRs left and completes; TI: the workbook's PAUSE_ON_ERR text (pause, SW un-pauses) and TRM 10.4.3.1.5 ("the tear down mechanism can be used to restart the channel") give both ways, neither says whether the PAUSE bit shows it; check: DRU0 channel 0 with CFG 0x80000000, one TR reading the unmapped 0x0000_0800 and one good TR behind it, read 0x6D060000 and the second TR's destination, write 0x80000000 to 0x6D060000 and read the destination again
             */
            c->ctl |= CTL_PAUSE;
            c->err_paused = true;
        }
    } else {
        qemu_irq_pulse(s->complete[ch]);
    }
    c->tr_err = false;
}

/* The teardown completes once the channel's TR FIFO is empty */
static void teardown_check(TIK3DruState *s, uint32_t ch)
{
    TIK3DruChan *c = &s->chan[ch];

    if (!(c->ctl & (CTL_TEARDOWN | CTL_FTDOWN))) {
        return;
    }
    if (c->ctl & CTL_FTDOWN || c->err_paused || !(c->ctl & CTL_ENABLE)) {
        c->fifo_len = 0;
        c->tr_done = 0;
        c->sec_loaded = false;
        c->tr_err = false;
    }
    if (c->fifo_len) {
        return;
    }
    /*
     * HW-VERIFY(dma): a write of CHRT_CTL with TEARDOWN (bit 30) or FORCED_TEARDOWN (bit 28) reads back 0 once the teardown completes (at once on an idle channel): ENABLE and both teardown bits clear; TI: the documents disagree: TRM 10.4.3.1.5/10.4.3.1.5.1 clear TEARDOWN and ENABLE ("all other bits") when the FIFO is empty, while the workbook's field text says TEARDOWN "will remain set after a channel teardown is complete" (FORCED_TEARDOWN "will clear"); the section is followed for the whole register; check: DRU0 channel 0 idle, write 0xC0000000 to 0x6D060000 and read it back: 0 means the model is right, 0x40000000 that TEARDOWN stays set as the field text says
     * HW-VERIFY(dma): a channel's error detail (CHRT_STATUS_DET TYPE/INFO) and its DRU_CAUSE T_ERR bit stay set through later TRs that end well and clear, with its pending software triggers, when a teardown completes; TI: TRM 10.4.3.7 logs the details in STATUS_DET and "The DRU_CAUSE_y registers can be read to check if an error for the corresponding channel has occurred", 10.4.3.1.5 clears "all other bits in the DRU_CHRT_CTL_j register" and puts the channel back at configuration, when STATUS_DET and CAUSE clear is not said; check: make a TR fail on DRU0 channel 0 (see the TYPE/INFO check), read 0x6D060010 and 0x6D0E0000, write 0x40000000 to 0x6D060000 and read both again
     */
    c->ctl = 0;
    c->err_paused = false;
    c->cause_err = false;
    c->status_det &= ~0xffULL;
    memset(c->trig_cnt, 0, sizeof(c->trig_cnt));
    trace_ti_k3_dru_teardown(s->name, ch);
}

/* Whether a trigger's allowance is used up and none is pending */
static uint64_t tr_allowed(TIK3DruChan *c, const TIK3TrRecord *t,
                           uint64_t n_total)
{
    uint64_t allow = n_total;

    for (unsigned k = 0; k < 2; k++) {
        if ((t->flags >> (8 + 4 * k)) & 3) {
            allow = MIN(allow, c->tr_allow[k]);
        }
    }
    return allow;
}

/*
 * As the UDMAP engine's tr_take_trigger(): trigger k (TRIGGER0/1 select
 * 1 global 0, 2 global 1, 3 local 0; TRM Table 10-52) gates the TR at its
 * TYPE's level; one pending trigger frees one more unit.
 */
static bool tr_take_trigger(TIK3DruChan *c, const TIK3TrRecord *t,
                            const uint32_t *cnt, uint64_t n_total)
{
    for (unsigned k = 0; k < 2; k++) {
        unsigned sel = (t->flags >> (8 + 4 * k)) & 3;
        unsigned type = (t->flags >> (10 + 4 * k)) & 3;

        if (!sel || c->tr_allow[k] > c->tr_done) {
            continue;
        }
        if (!c->trig_cnt[sel - 1]) {
            return false;
        }
        c->trig_cnt[sel - 1]--;
        c->tr_allow[k] = type == 3 ? n_total :
                         MIN(n_total, c->tr_allow[k] +
                                      shape_unit(cnt, type + 1));
    }
    return true;
}

/*
 * Run channel @ch's head TR, up to *@budget bytes. True when it ended
 * (retired, or restarted if STATIC); false when it waits (trigger,
 * budget, pause).
 */
static bool tr_step(TIK3DruState *s, uint32_t ch, uint64_t *budget)
{
    TIK3DruChan *c = &s->chan[ch];
    const uint8_t *rec = fifo_entry(c, 0);
    uint8_t buf[CHUNK];
    uint32_t type, evsz;
    uint64_t n_total, smask[4], dmask[4];
    uint32_t fmt, sc[4], dc[4];
    unsigned ebits;
    TIK3TrRecord t;
    bool is_static, konst;

    tr_read(&t, rec);
    type = TR_TYPE(t.flags);
    fmt = ldl_le_p(rec + 32);
    ebits = tr_shape(&t, type, fmt, sc, dc);
    /* Table 10-71: the ADDR field is the constant, nothing is read */
    konst = type != 5 && FMT_DFMT(fmt) == FMT_DFMT_CONST;
    evsz = TR_EVENT_SIZE(t.flags);
    /* Table 10-52: STATIC "is only valid on Type 8 and type 9 TRs" */
    is_static = (t.flags & TR_STATIC) && (type == 8 || type == 9);
    if (c->tr_done == 0 && !c->tr_err) {
        const char *why = NULL;
        uint8_t err = tr_check(s, ch, &t, fmt, &why);

        c->status_cnt = cnt_left(dc, t.dicnt[0], ebits, 0);
        trace_ti_k3_dru_tr(s->name, ch, type, t.addr, t.daddr,
                           ti_k3_tr_total(t.icnt));
        if (err) {
            tr_error(s, ch, err, why, 0);
        }
        if ((c->cfg & CFG_ATYPE) && !s->mmu_logged) {
            s->mmu_logged = true;
            qemu_log_mask(LOG_UNIMP, "%s: channel %u: CFG ATYPE 1 (virtual "
                          "addresses): the MMU is not modelled, the TR's "
                          "addresses are taken as physical\n", s->name, ch);
        }
    }

    n_total = type == 5 || c->tr_err ? 0 : shape_total(sc);
    memset(smask, 0, sizeof(smask));
    memset(dmask, 0, sizeof(dmask));
    if ((fmt & 7) == FMT_AMODE_CIRC) {
        /* DIR: the side circular addressing applies to (10.1.2.3.6.2) */
        fmt_circ_masks(fmt, fmt & FMT_DIR ? dmask : smask);
    }
    while (c->tr_done < n_total) {
        uint64_t srun, drun, n, sa, da;
        bool trig = (t.flags >> 8) & 3;

        if (trig && c->tr_done >= tr_allowed(c, &t, n_total) &&
            !tr_take_trigger(c, &t, sc, n_total)) {
            return false;
        }
        if (*budget == 0 || (c->ctl & CTL_PAUSE) ||
            !(c->ctl & CTL_ENABLE)) {
            return false;
        }
        if (FMT_SECTR(fmt) && !c->sec_loaded) {
            /* Table 10-72: fetched "prior to the initial read" */
            const char *why = NULL;
            uint8_t err = sec_fetch(s, c, t.addr & TI_K3_TR_ADDR_MASK, &why);

            if (err) {
                tr_error(s, ch, err, why, t.addr);
                break;
            }
        }
        sa = pattern_addr(FMT_SECTR(fmt) ? c->sec_addr : t.addr, sc, t.dim,
                          smask, c->sec_off, FMT_SECTR(fmt) ? c->sec_n : 0,
                          c->tr_done, &srun);
        da = pattern_addr(t.daddr, dc, t.ddim, dmask, NULL, 0, c->tr_done,
                          &drun);
        if (konst) {
            srun = drun;
        }
        n = MIN(MIN(srun, drun), MIN(n_total - c->tr_done, *budget));
        n = MIN(n, CHUNK);
        if (trig) {
            n = MIN(n, tr_allowed(c, &t, n_total) - c->tr_done);
        }
        tr_given(c, &t, dc, ebits, c->tr_done);
        /*
         * A bus error ends the TR: what is read after it is flushed, so
         * the TR writes nothing more (TRM 10.4.3.4 error completion,
         * 10.4.3.7); the next TR goes on as after a normal end.
         */
        if (konst) {
            /* the row is whole elements: byte i0 is byte i0 % size of one */
            uint64_t i0 = c->tr_done % dc[0];

            for (uint64_t j = 0; j < n; j++) {
                buf[j] = t.addr >> (8 * ((i0 + j) % (ebits / 8)));
            }
        } else if (!mem_rw(s, sa, buf, n, false)) {
            tr_error(s, ch, ERR_CODE(ST_TRANSFER, INFO_READ | INFO_CBA_ERR),
                     "bus error reading", sa);
            break;
        }
        if (!mem_rw(s, da, buf, n, true)) {
            tr_error(s, ch, ERR_CODE(ST_TRANSFER, INFO_CBA_ERR),
                     "bus error writing", da);
            break;
        }
        c->tr_done += n;
        *budget -= n;
        /* Table 10-235: the last write of an ICNT1/2/3 loop */
        if (evsz && c->tr_done < n_total &&
            c->tr_done % shape_unit(dc, evsz) == 0) {
            chan_event(s, ch);
        }
    }
    /* the TR's end: complete, or with its error */
    c->status_det = (c->status_det & ~0xff00ULL) |
                    ((uint64_t)TR_CMD_ID(t.flags) << 8);
    /* HW-VERIFY(dma): a TR that ends with an error still sends its channel's global event (CHOES0) and LOCALOUT event, besides the ERROR line; TI: TRM 10.4.3.4 lists completion and error completion events per channel as separate local outputs, which of them the PSI-L global event follows is not said; 10.4.3.7 "proceeds ... as if the previous one has finished normally"; check: DRU0 channel 0 with a mapped global event, one TR reading an unmapped address, read the INTA VINT status */
    chan_event(s, ch);
    *budget -= MIN(*budget, TI_K3_DRU_TR_SIZE);
    if (is_static && !(c->ctl & (CTL_TEARDOWN | CTL_FTDOWN)) && !c->tr_err) {
        /* 10.1.2.3.4.2: a STATIC TR restarts until a teardown */
        c->tr_done = 0;
        c->sec_loaded = false;
        c->tr_allow[0] = c->tr_allow[1] = 0;
        return true;
    }
    tr_retire(s, ch);
    return true;
}

static bool chan_runnable(TIK3DruChan *c)
{
    return c->fifo_len && (c->ctl & CTL_ENABLE) && !(c->ctl & CTL_PAUSE) &&
           !c->err_paused;
}

/*
 * The DRU's work, never inside an MMIO write: from the bottom half the
 * writes schedule, and SLICE_NS later while there is more than a slice's
 * BH_BUDGET bytes to move
 */
static void ti_k3_dru_run(void *opaque)
{
    TIK3DruState *s = opaque;
    bool progress = true;

    if (!timer_pending(s->slice)) {
        s->budget = BH_BUDGET;              /* a new slice */
    }
    while (progress && s->budget) {
        progress = false;
        /* fixed order: queue 0 first, then the lower channel */
        for (unsigned q = 0; q < 8 && s->budget; q++) {
            for (uint32_t ch = 0; ch < s->num_chans && s->budget; ch++) {
                TIK3DruChan *c = &s->chan[ch];

                if ((c->chst_sched & 7) != q || !chan_runnable(c)) {
                    continue;
                }
                if (tr_step(s, ch, &s->budget)) {
                    progress = true;
                }
                teardown_check(s, ch);
            }
        }
    }
    if (!s->budget && !timer_pending(s->slice)) {
        timer_mod(s->slice, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + SLICE_NS);
    }
}

static void ti_k3_dru_slice(void *opaque)
{
    TIK3DruState *s = opaque;

    s->budget = BH_BUDGET;
    ti_k3_dru_run(s);
}

static void kick(TIK3DruState *s)
{
    qemu_bh_schedule(s->bh);
}

/* A write of word 0 of a nonatomic set: submit (10.4.3.1.3.1) */
static bool submit(TIK3DruState *s, uint32_t ch, const uint8_t *tr)
{
    TIK3DruChan *c = &s->chan[ch];
    uint32_t type = TR_TYPE(ldl_le_p(tr));
    const char *why = NULL;

    if (c->cfg & CFG_OWNER) {
        why = "owned by the UDMA (CHAN_TYPE_OWNER 1)";
    } else if (!(c->ctl & CTL_ENABLE)) {
        why = "not enabled";
    } else if (c->ctl & (CTL_TEARDOWN | CTL_FTDOWN)) {
        why = "tearing down";
    } else if (c->fifo_len >= TI_K3_DRU_FIFO) {
        /* HW-VERIFY(dma): a DRU channel holds 4 TRs (the one at its head and 3 behind it): a fifth direct submission while none has ended is refused with an address error; TI: TRM 10.4.3.1.4 gives "a small FIFO" without its depth; the depth is read from the registers that show it, ATOMIC_SUBMIT_CURR_TR (the head TR) and DEBUG_NEXT_TR_k (k = 0-2); check: DRU0 channel 0 enabled, submit five type 8 TRs gated by TRIGGER0 (FLAGS 0x308) through set 2 (word 0 last at 0x6D0A0080) and see the fifth write fault while 0x6D060010 TR_CNT (23:16) reads 4 */
        why = "full";
    } else if (!tr_type_ok(s, type)) {
        /* HW-VERIFY(dma): a nonatomic submission of a TR type DRU_CAPABILITIES does not list (only 5, 8, 9, 10, 11) is refused with an address error, as the atomic set's "legal values" check; TI: TRM 10.4.3.1.3.1 states the checks for the atomic set only, for the nonatomic sets only "channel full"; check: DRU0 channel 0 CPU-owned and enabled, write a type 15 TR to set 2 (word 0 last, 0x6D0A0080) and see whether the write faults and whether CHRT_STATUS_DET TR_CNT (0x6D060010 bits 23:16) counts it */
        why = "an unsupported TR type";
    }
    if (why) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: TR submission to channel %u "
                      "refused (address error): %s (TR type %u)\n", s->name,
                      ch, why, type);
        return false;
    }
    memcpy(fifo_entry(c, c->fifo_len), tr, TI_K3_DRU_TR_SIZE);
    c->fifo_len++;
    trace_ti_k3_dru_submit(s->name, ch, type, c->fifo_len);
    kick(s);
    return true;
}

/*
 * A TR from the UDMA's external channel over PSI-L (TRM 10.1.3.21, 10.4.1
 * "TRs from UDMA"): into the channel's FIFO like a direct one, only on a
 * channel the UDMA owns (CHNRT CFG CHAN_TYPE_OWNER 1), enabled and not
 * tearing down. The DRU checks the TR when it runs it (tr_check(): an
 * unsupported type or a zero ICNT0 is answered with its error code).
 * TRM 10.4.3.1.3.2: a TR that fails "channel ownership or FIFO fullness
 * check" gets "an immediate TR response" with the cause: submission error
 * (type 3) INFO 2 on a channel the UDMA does not own (CHAN_TYPE_OWNER 0,
 * a direct channel), INFO 1 on a full FIFO (Table 10-88). (An echan sends
 * its next TR only after the last one's response, so its DRU channel's
 * FIFO holds one PSI-L TR at most: INFO 1 is not reached from the UDMA.)
 * HW-VERIFY(dma): a PSI-L TR for a UDMA-owned DRU channel that is not enabled or tearing down is not taken: the UDMA holds it and sends it again once the channel is enabled; TI: TRM 10.4.3.1.3.2 names the ownership and FIFO checks only, the CHRT_CTL ENABLE text and 10.4.3.1.2 do not say what a TR for a disabled channel meets; check: DRU0 channel 0 with OWNER 1 and CHRT_CTL 0, a TR on echan 0 (UTC_CTRL 0xC800): read the echan's PCNT and TCREDIT, then write CHRT_CTL ENABLE and see the TR run
 */
static int psil_tr(void *opaque, uint32_t thread, const uint8_t *tr)
{
    TIK3DruState *s = opaque;
    uint32_t ch = (thread - s->psil_thread) & 0x7fff;
    TIK3DruChan *c;
    const char *why = NULL;

    if (ch >= s->num_chans) {
        return TI_K3_UTC_TR_HELD;
    }
    c = &s->chan[ch];
    if (!(c->cfg & CFG_OWNER)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: PSI-L TR for channel %u "
                      "refused: not owned by the UDMA (CHAN_TYPE_OWNER 0), "
                      "submission error\n", s->name, ch);
        return ERR_CODE(ST_SUBMISSION, INFO_SUB_OWNER);
    }
    if (c->fifo_len >= TI_K3_DRU_FIFO) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: PSI-L TR for channel %u "
                      "refused: FIFO full, submission error\n", s->name, ch);
        return ERR_CODE(ST_SUBMISSION, INFO_SUB_FULL);
    }
    if (!(c->ctl & CTL_ENABLE)) {
        why = "not enabled";
    } else if (c->ctl & (CTL_TEARDOWN | CTL_FTDOWN)) {
        why = "tearing down";
    }
    if (why) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: PSI-L TR for channel %u held: "
                      "%s\n", s->name, ch, why);
        return TI_K3_UTC_TR_HELD;
    }
    memcpy(fifo_entry(c, c->fifo_len), tr, TI_K3_DRU_TR_SIZE);
    c->fifo_len++;
    trace_ti_k3_dru_submit(s->name, ch, TR_TYPE(ldl_le_p(tr)), c->fifo_len);
    kick(s);
    return TI_K3_UTC_TR_TAKEN;
}

static void ctl_write(TIK3DruState *s, uint32_t ch, uint32_t v)
{
    TIK3DruChan *c = &s->chan[ch];
    uint32_t old = c->ctl;

    v &= CTL_ENABLE | CTL_TEARDOWN | CTL_PAUSE |
         (s->forced_teardown ? CTL_FTDOWN : 0);
    if (old & (CTL_TEARDOWN | CTL_FTDOWN)) {
        /*
         * a teardown in progress: FORCED_TEARDOWN can be added, PAUSE
         * changed (a paused channel drains once it is un-paused)
         */
        c->ctl = (c->ctl & ~CTL_PAUSE) | (v & (CTL_PAUSE | CTL_FTDOWN));
    } else {
        /*
         * HW-VERIFY(dma): writing ENABLE 0 to an enabled channel disables it (no TR starts or goes on, the FIFO is kept; ENABLE 1 again resumes); TI: the workbook's ENABLE field text ("Disabling a channel halts operation on the channel after the current block transfer") and TRM 10.4.3.1.2.2's note ("The channel can only be disabled through writing 0x1 to the ... TEARDOWN bit") disagree; TI's PDK writes ENABLE 0 only to a channel it is about to configure (csl_dru.c CSL_druChDisable from Udma_chConfigUtc); check: DRU0 channel 0 enabled with a TR waiting on a trigger (TRIGGER0 = 1), write 0 to 0x6D060000, read it back, then write 1 to 0x6D060008 (GLOBAL_TRIGGER0) and see whether the TR runs
         */
        if ((v & (CTL_TEARDOWN | CTL_FTDOWN)) && c->err_paused) {
            /* 10.4.3.1.5: after PAUSE_ON_ERR a teardown restarts the
             * channel: the TRs left go */
            c->fifo_len = 0;
            c->tr_done = 0;
            c->sec_loaded = false;
            c->tr_err = false;
        } else if (!(v & CTL_PAUSE)) {
            c->err_paused = false;      /* software un-paused it */
        }
        c->ctl = v;
    }
    trace_ti_k3_dru_ctl(s->name, ch, old, c->ctl);
    if ((c->cfg & CFG_OWNER) && s->udmap && (c->ctl & CTL_ENABLE) &&
        !(c->ctl & (CTL_TEARDOWN | CTL_FTDOWN))) {
        /* a PSI-L TR held for this channel may come now */
        ti_k3_udmap_utc_kick(s->udmap, s->psil_thread + ch);
    }
    if (c->ctl & (CTL_TEARDOWN | CTL_FTDOWN)) {
        if (!(old & CTL_ENABLE)) {
            c->fifo_len = 0;
        }
        teardown_check(s, ch);
    }
    kick(s);
}

/* HW-VERIFY(dma): CHRT_SWTRIG bits are pulses: a written 1 raises the trigger once and the register reads 0; a trigger raised while no TR waits for it is kept (counted) for the next TR that does; TI: the workbook's SWTRIG fields send the trigger event when 1 is written (R/W, no read value given); TRM 10.1.2.3.4.4-6 silent on early triggers; check: DRU0 channel 0 enabled and idle, write 1 to 0x6D060008 and read it back (0 means the model is right), then submit a type 8 TR with TRIGGER0 = 1, TRIGGER0_TYPE 3 and see it complete without another write */
static void swtrig_write(TIK3DruState *s, uint32_t ch, uint64_t v)
{
    TIK3DruChan *c = &s->chan[ch];

    for (unsigned k = 0; k < 3; k++) {
        if (v & (1ULL << k)) {
            /* bit 0 GLOBAL_TRIGGER0, 1 GLOBAL_TRIGGER1, 2 LOCAL_TRIGGER0 */
            c->trig_cnt[k]++;
        }
    }
    kick(s);
}

/*
 * QUEUE_STATUS_j: RD_TOTAL (35:27) and WR_TOTAL (17:9) count the channels
 * of queue j (CHST_SCHED QUEUE) whose head TR is in the queue, RD_TOP
 * (26:18) and WR_TOP (8:0) name the one the queue works on: the lowest
 * such channel, the one ti_k3_dru_run() serves first. A queue with no TR
 * reads 0.
 * HW-VERIFY(dma): QUEUE_STATUS_j's TOTAL fields count the channels of queue j holding a TR (one each: the head TR, as CHRT_STATUS_DET TR_IN_QUEUE_CNT reads 1), its TOP fields name the lowest of them, the read and write halves alike since the model moves a TR's data in one step; a channel's TR counts while it waits for a trigger, a disabled or paused channel's too; TI: the workbook gives TOP as "the channel that the read/write half is currently working on" and the same text for both TOTAL fields, TRM 10.4.3.1.1 "Every TR that is active is placed in one of the DRU queues", what TOTAL counts and what TOP reads with no TR is not said; check: DRU0 channels 2 and 5 on queue 3 (CHST_SCHED 0x6D040260 / 0x6D040560 = 3), enabled, a type 8 TR each gated by TRIGGER0 global 0 (FLAGS 0x108), read QUEUE_STATUS_3 at 0x6D008058, then GLOBAL_TRIGGER0 channel 2 (0x6D060208 = 1) and read it again
 */
static uint64_t queue_status(TIK3DruState *s, uint32_t q)
{
    uint64_t n = 0, top = 0;

    for (uint32_t ch = 0; ch < s->num_chans; ch++) {
        TIK3DruChan *c = &s->chan[ch];

        if ((c->chst_sched & 7) == q && c->fifo_len) {
            if (!n++) {
                top = ch;
            }
        }
    }
    n &= 0x1ff;
    top &= 0x1ff;
    return n << 27 | top << 18 | n << 9 | top;
}

static uint64_t cause_read(TIK3DruState *s, uint32_t y)
{
    uint64_t v = 0;

    for (unsigned i = 0; i < 16; i++) {
        uint32_t ch = y * 16 + i;

        if (ch < s->num_chans && s->chan[ch].cause_err) {
            v |= 1ULL << (4 * i + 1);       /* T_ERRi */
        }
    }
    return v;
}

/*
 * HW-VERIFY(dma): CHRT_STATUS_DET TR_CNT (23:16) counts the channel's TRs, the one running included (0-4), TR_IN_QUEUE_CNT (31:24) reads 1 while the channel has a TR (the head TR, in its queue) and 0 when it has none; TI: the workbook's TR_CNT is "the number of TRs in the channel FIFO", TR_IN_QUEUE_CNT "the number of TRs for the channel that are in the queue FIFO", how many TRs of a channel the queue holds is not said; check: DRU0 channel 0 enabled, three type 8 TRs gated by TRIGGER0 (FLAGS 0x308), read 0x6D060010 bits 31:16
 */
static uint64_t status_det(TIK3DruChan *c)
{
    uint64_t v = c->status_det & 0xffff;

    v |= (uint64_t)c->fifo_len << 16;                   /* TR_CNT */
    if (c->fifo_len) {
        v |= (uint64_t)1 << 24;                         /* TR_IN_QUEUE_CNT */
        v |= STATUS_CH_ACTIVE;
        if (c->tr_done) {
            v |= STATUS_RD_ACTIVE | STATUS_WR_ACTIVE;
        }
    }
    return v;
}

/* The dru_mmu/dru_utlb slot of the 64-bit register at @off, or -1 */
static int mmu_slot(hwaddr off, const TIK3DruMmuReg **reg)
{
    int slot = 0;

    for (unsigned i = 0; i < ARRAY_SIZE(dru_mmu_regs); i++) {
        const TIK3DruMmuReg *m = &dru_mmu_regs[i];
        hwaddr span = m->count > 1 ? m->stride * m->count : 8;

        if (off >= m->off && off < m->off + span &&
            (m->count == 1 ? off == m->off : (off - m->off) % m->stride == 0)) {
            if (reg) {
                *reg = m;
            }
            return slot + (m->count > 1 ? (off - m->off) / m->stride : 0);
        }
        slot += m->count;
    }
    return -1;
}

static void mmu_reset(TIK3DruState *s)
{
    int slot = 0;

    QEMU_BUILD_BUG_ON(TI_K3_DRU_MMU_SLOTS < ARRAY_SIZE(dru_mmu_regs));
    for (unsigned i = 0; i < ARRAY_SIZE(dru_mmu_regs); i++) {
        for (unsigned j = 0; j < dru_mmu_regs[i].count; j++) {
            assert(slot < TI_K3_DRU_MMU_SLOTS);
            s->mmu[slot++] = dru_mmu_regs[i].reset;
        }
    }
    assert(slot == TI_K3_DRU_MMU_SLOTS);
}

/*
 * A write of @v under @mask to the CMMU/uTLB window at the 64-bit
 * register @r: the R/W fields are stored, the W fields read 0, R fields
 * and reserved bits keep their value; the CMMU itself is not modelled.
 */
static void mmu_write(TIK3DruState *s, hwaddr r, uint64_t v, uint64_t mask)
{
    const TIK3DruMmuReg *m = NULL;
    int i = mmu_slot(r, &m);

    if (i < 0) {
        return;                         /* reserved: dropped */
    }
    s->mmu[i] = (s->mmu[i] & ~(mask & m->rw)) | (v & mask & m->rw);
    if (r == MMU_TLB_INV && (mask & m->wo)) {
        /* HW-VERIFY(dma): a write to DRU0's DRU_MMU_TLB_INV (0x6D00A200) sets DRU_MMU_TLB_INVC COMP (bit 0 of 0x6D00A280) within the write, and COMP stays set until software writes it 0 (the C71SS register file's rule for DRU4-7); TI: workbook sheet 62 TLB_INVC COMP "Invalidation Completed" (R/W, reset 0) and the TLB_INV fields, 10.4.3.2 "the CMMU is same as the one associated with C71SS"; who sets and who clears COMP, and after how long, is not said; check: on a board, from the MCU R5F or a C7x, write 0 to 0x6D00A280, write an invalidate-all to 0x6D00A200 and read 0x6D00A280: bit 0 set at the first read means the model is right */
        s->mmu[mmu_slot(MMU_TLB_INVC, NULL)] |= MMU_TLB_INVC_COMP;
    }
    if (!s->mmu_logged && (mask & (m->rw | m->wo))) {
        s->mmu_logged = true;
        qemu_log_mask(LOG_UNIMP, "%s: CMMU/uTLB register %s written: "
                      "stored, no translation (addresses are physical)\n",
                      s->name, m->name);
    }
}

/* A 64-bit register's value; false: an address error */
static bool reg_read(TIK3DruState *s, hwaddr off, uint64_t *v)
{
    TIK3DruChan *c;
    uint32_t ch;

    *v = 0;
    if (off < R_SET) {
        switch (off) {
        case 0x0:
            *v = s->pid;
            break;
        case 0x8:
            *v = s->capabilities;
            break;
        case 0x40:
            *v = s->cpu_submit || s->pri_mask0_reg ? s->pri_mask0 : 0;
            break;
        }
        return true;
    }
    if (off < R_QUEUE) {
        return true;                        /* SET: write-only */
    }
    if (off < R_MMU) {
        off -= R_QUEUE;
        if (off < 8 * s->num_queues) {
            *v = s->queue_cfg[off / 8];
        } else if (off >= 0x40 && off < 0x40 + 8 * s->num_queues) {
            *v = queue_status(s, (off - 0x40) / 8);
        }
        return true;
    }
    if (off < R_CHNRT) {
        int i = s->cpu_submit ? mmu_slot(off, NULL) : -1;

        if (i >= 0) {
            *v = s->mmu[i];
        }
        return true;
    }
    if (off < R_CHRT) {
        c = chan_at(s, off, R_CHNRT, &ch);
        if (c) {
            switch (off & 0xff) {
            case 0x00:
                *v = c->cfg;
                break;
            case 0x20:
                *v = c->choes0;
                break;
            case 0x60:
                *v = c->chst_sched;
                break;
            }
        }
        return true;
    }
    if (off < R_ATOMIC) {
        c = chan_at(s, off, R_CHRT, &ch);
        if (c) {
            switch (off & 0xff) {
            case 0x00:
                *v = c->ctl;
                break;
            case 0x10:
                *v = status_det(c);
                break;
            case 0x18:
                *v = c->status_cnt;
                break;
            }
        }
        return true;
    }
    if (off < R_CHCORE) {
        /* CURR_TR (+0) and DEBUG NEXT_TR k (+40h + 40h k): the FIFO */
        c = chan_at(s, off, R_ATOMIC, &ch);
        if (c) {
            unsigned i = (off & 0xff) / TI_K3_DRU_TR_SIZE;

            if (i < c->fifo_len) {
                *v = ldq_le_p(fifo_entry(c, i) + (off & 0x38));
                if (!(off & 0x38) && (c->ctl & (CTL_TEARDOWN | CTL_FTDOWN))) {
                    *v &= ~(uint64_t)TR_STATIC;   /* 10.4.3.1.5 */
                }
            }
        }
        return true;
    }
    if (off >= R_CAUSE) {
        off -= R_CAUSE;
        if (off < 8 * DIV_ROUND_UP(s->num_chans, 16)) {
            *v = cause_read(s, off / 8);
        }
    }
    return true;                            /* CHCORE: write-only */
}

/*
 * A write of @size bytes (4 or 8) at @off. False: an address error.
 */
static bool reg_write(TIK3DruState *s, hwaddr off, uint64_t val,
                      unsigned size)
{
    hwaddr r = off & ~7ULL;
    unsigned sh = (off & 4) * 8;
    uint64_t mask = size == 8 ? ~0ULL : 0xffffffffULL << sh;
    uint64_t v = size == 8 ? val : val << sh;
    TIK3DruChan *c;
    uint32_t ch;

    if (r < R_SET) {
        if (r == 0x40 && (s->cpu_submit || s->pri_mask0_reg)) {
            s->pri_mask0 = (s->pri_mask0 & ~mask) | (v & mask);
        }
        return true;
    }
    if (r < R_QUEUE) {
        r -= R_SET;
        v &= mask;
        for (unsigned i = 0; i < 32; i++) {
            if (!(v & (1ULL << i))) {
                continue;
            }
            /* HW-VERIFY(dma): the SET registers pulse only the DRU's local lines (COMP_EVT_SET0 bit n: COMPLETE_EVENT n, ERR_EVT_SET0: ERROR_EVENT n, LOCAL_EVT_SET0: LOCALOUT_EVENT n, SHARED_EVT_SET bit 0: PROT_ERR), no PSI-L global event; TI: workbook sheet 063 "Set the Completion Event for channel n", what a set event reaches is not said; check: DRU0 channel 0 with a mapped global event (CHOES0), write 1 to 0x6D004040 and read the INTA VINT status and the CLEC's DRU0_COMPLETE_IN_0 event flag */
            if (r == 0x0 && i == 0) {
                qemu_irq_pulse(s->prot_err);
            } else if (i < s->num_chans) {
                if (r == 0x40) {
                    qemu_irq_pulse(s->complete[i]);
                } else if (r == 0x80) {
                    qemu_irq_pulse(s->error[i]);
                } else if (r == 0xc0) {
                    qemu_irq_pulse(s->local_out[i]);
                }
            }
        }
        return true;
    }
    if (r < R_MMU) {
        r -= R_QUEUE;
        if (r < 8 * s->num_queues) {
            uint64_t *q = &s->queue_cfg[r / 8];

            *q = (*q & ~(mask & QUEUE_CFG_WMASK)) |
                 (v & mask & QUEUE_CFG_WMASK);
        }
        return true;
    }
    if (r < R_CHNRT) {
        if (!s->cpu_submit) {
            /* HW-VERIFY(dma): a DRU without an MMU (DMPAC0_DRU_0, the VPAC UTCs) reads 0 and ignores writes between QUEUE and CHNRT (+0A000h-3FFFFh), no bus error; TI: sheets 87 and 248 have no region there and the TRM is silent on the hole; check: on the EVM read and write 0x03A0A000 (VPAC0 UTC0) and see whether the access faults */
            return true;                    /* QUEUE region, no MMU */
        }
        mmu_write(s, r, v, mask);
        return true;
    }
    if (r < R_CHRT) {
        uint64_t *p;

        c = chan_at(s, r, R_CHNRT, &ch);
        switch (r & 0xff) {
        case 0x00:
            p = c ? &c->cfg : NULL;
            /* ATYPE picks the MMU's virtual addresses: none, no ATYPE */
            mask &= s->cpu_submit ? CFG_WMASK : CFG_WMASK & ~CFG_ATYPE;
            break;
        case 0x20:
            p = c ? &c->choes0 : NULL;
            mask &= 0xffff;
            break;
        case 0x60:
            p = c ? &c->chst_sched : NULL;
            mask &= 7;
            break;
        default:
            return true;
        }
        if (!c || (c->ctl & CTL_ENABLE)) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: write of channel %u's "
                          "configuration (0x%" HWADDR_PRIx ") %s: address "
                          "error\n", s->name, ch, off,
                          c ? "while it is enabled" : "that does not exist");
            return false;
        }
        *p = (*p & ~mask) | (v & mask);
        return true;
    }
    if (r < R_ATOMIC) {
        c = chan_at(s, r, R_CHRT, &ch);
        if (!c) {
            return false;
        }
        if ((r & 0xff) == 0x00 && (mask & 0xffffffffULL)) {
            ctl_write(s, ch, v);
        } else if ((r & 0xff) == 0x08 && (mask & 7)) {
            swtrig_write(s, ch, v & mask & 7);
        }
        return true;
    }
    if (r < R_CHCORE) {
        c = chan_at(s, r, R_ATOMIC, &ch);
        if (!s->cpu_submit) {
            /* no atomic direct submission (Table 10-236): R, dropped */
            qemu_log_mask(LOG_GUEST_ERROR, "%s: write to 0x%" HWADDR_PRIx
                          ": read-only (no atomic submission set)\n",
                          s->name, off);
            return true;
        }
        if ((r & 0xff) < TI_K3_DRU_TR_SIZE || !c) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: %u-byte write to channel "
                          "%u's atomic submission set: it takes one "
                          "64-byte burst (TRM 10.4.3.1.3.1): address "
                          "error\n", s->name, size, ch);
            return false;
        }
        return true;                        /* DEBUG NEXT_TR: read-only */
    }
    if (r < R_CAUSE && !s->cpu_submit) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write to 0x%" HWADDR_PRIx
                      ": this DRU has no nonatomic submission sets (its "
                      "TRs come over PSI-L)\n", s->name, off);
        return true;
    }
    if (r < R_CHCOREHI) {
        unsigned k = (r & 0xff) / TI_K3_DRU_TR_SIZE;
        uint8_t *w;

        c = chan_at(s, r, R_CHCORE, &ch);
        if (!c || k >= TI_K3_DRU_SETS) {
            /* HW-VERIFY(dma): the fourth 40h slot of a channel's CHCORE block (+C0h, CSL's CORE[3]) is not a submission set and a write there is an address error; TI: TRM 10.4.3.1.3.1 and Table 10-236 give three nonatomic sets, PDK cslr_dru.h reserves four 64-byte slots per channel; check: DRU0 channel 0 enabled, write a type 8 TR to 0x6D0A00C0 (word 0 last) and see whether the write faults or the TR runs */
            qemu_log_mask(LOG_GUEST_ERROR, "%s: write to 0x%" HWADDR_PRIx
                          ": no such channel or submission set: address "
                          "error\n", s->name, off);
            return false;
        }
        w = c->set[k] + (r & 0x38);
        if (mask & 0xffffffffULL) {
            stl_le_p(w, v);
        }
        if (mask >> 32) {
            stl_le_p(w + 4, v >> 32);
        }
        /* HW-VERIFY(dma): a nonatomic TR is submitted by the write that holds word 0 (bits 31:0, FLAGS) of SUBMIT_WORD0_1: a 32-bit write at +0 or a 64-bit write; a 32-bit write at +4 (ICNT0/ICNT1) only stores; TI: TRM 10.4.3.1.3.1 "A write to the DRU_SUBMIT_WORD0_1_j_k register triggers the TR", for cores that cannot write a burst, not saying which half; TI's PDK csl_dru.h CSL_druChSubmitTr writes words 1-15 with 32-bit writes and word 0 last, which only works if the +0 write submits; check: DRU0 channel 0 enabled, write words 2-15 of a type 8 TR to 0x6D0A0088-0x6D0A00BC, write word 1 (32-bit, 0x6D0A0084) and see 0x6D060010 TR_CNT stay 0, then word 0 (0x6D0A0080) and see the TR run */
        if ((r & 0x3f) == 0 && (mask & 0xffffffffULL)) {
            return submit(s, ch, c->set[k]);
        }
        return true;
    }
    if (r >= R_CAUSE) {
        return true;                        /* read-only */
    }
    return true;
}

static MemTxResult ti_k3_dru_read(void *opaque, hwaddr off, uint64_t *data,
                                  unsigned size, MemTxAttrs attrs)
{
    TIK3DruState *s = opaque;
    uint64_t v;

    if (!reg_read(s, off & ~7ULL, &v)) {
        return MEMTX_DECODE_ERROR;
    }
    *data = size == 8 ? v : (uint32_t)(v >> ((off & 4) * 8));
    trace_ti_k3_dru_read(s->name, off, *data, size);
    return MEMTX_OK;
}

static MemTxResult ti_k3_dru_write(void *opaque, hwaddr off, uint64_t data,
                                   unsigned size, MemTxAttrs attrs)
{
    TIK3DruState *s = opaque;

    trace_ti_k3_dru_write(s->name, off, data, size);
    return reg_write(s, off, data, size) ? MEMTX_OK : MEMTX_DECODE_ERROR;
}

static const MemoryRegionOps ti_k3_dru_ops = {
    .read_with_attrs = ti_k3_dru_read,
    .write_with_attrs = ti_k3_dru_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 4,
        .max_access_size = 8,
        .unaligned = false,
    },
    .impl = {
        .min_access_size = 4,
        .max_access_size = 8,
    },
};

static void ti_k3_dru_reset_hold(Object *obj, ResetType type)
{
    TIK3DruState *s = TI_K3_DRU(obj);

    s->pri_mask0 = 0;
    memset(s->queue_cfg, 0, sizeof(s->queue_cfg));
    mmu_reset(s);
    memset(s->chan, 0, sizeof(s->chan));
    s->fmt_logged = false;
    s->mmu_logged = false;
    timer_del(s->slice);
    s->budget = BH_BUDGET;
}

static void ti_k3_dru_realize(DeviceState *dev, Error **errp)
{
    TIK3DruState *s = TI_K3_DRU(dev);

    if (!s->num_chans || s->num_chans > TI_K3_DRU_MAX_CHANS) {
        error_setg(errp, "ti-k3-dru: num-chans must be 1-%u",
                   TI_K3_DRU_MAX_CHANS);
        return;
    }
    if (!s->num_queues || s->num_queues > TI_K3_DRU_QUEUES) {
        error_setg(errp, "ti-k3-dru: num-queues must be 1-%u",
                   TI_K3_DRU_QUEUES);
        return;
    }
    if (!s->name) {
        s->name = g_strdup("ti-k3-dru");
    }
    memory_region_init_io(&s->iomem, OBJECT(s), &ti_k3_dru_ops, s,
                          s->name, TI_K3_DRU_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->iomem);
    s->bh = qemu_bh_new_guarded(ti_k3_dru_run, s,
                                &dev->mem_reentrancy_guard);
    s->slice = timer_new_ns(QEMU_CLOCK_VIRTUAL, ti_k3_dru_slice, s);
    qdev_init_gpio_out_named(dev, s->complete, "complete",
                             TI_K3_DRU_MAX_CHANS);
    qdev_init_gpio_out_named(dev, s->error, "error", TI_K3_DRU_MAX_CHANS);
    qdev_init_gpio_out_named(dev, s->local_out, "local-out",
                             TI_K3_DRU_MAX_CHANS);
    qdev_init_gpio_out_named(dev, &s->prot_err, "prot-err", 1);
    if (s->udmap && s->psil_thread &&
        !ti_k3_udmap_utc_register(s->udmap, s->psil_thread, s->num_chans,
                                  psil_tr, s)) {
        error_setg(errp, "%s: PSI-L threads not registered", s->name);
        return;
    }
}

static void ti_k3_dru_unrealize(DeviceState *dev)
{
    TIK3DruState *s = TI_K3_DRU(dev);

    qemu_bh_delete(s->bh);
    timer_free(s->slice);
}

static int ti_k3_dru_post_load(void *opaque, int version_id)
{
    TIK3DruState *s = opaque;

    for (uint32_t ch = 0; ch < TI_K3_DRU_MAX_CHANS; ch++) {
        TIK3DruChan *c = &s->chan[ch];

        if (c->fifo_len > TI_K3_DRU_FIFO ||
            c->fifo_head >= TI_K3_DRU_FIFO ||
            c->sec_n > TI_K3_DRU_SEC_OFFSETS) {
            return -EINVAL;
        }
    }
    qemu_bh_schedule(s->bh);    /* a new slice: its budget is not migrated */
    return 0;
}

static const VMStateDescription vmstate_ti_k3_dru_chan = {
    .name = "ti-k3-dru-chan",
    .version_id = 2,
    .minimum_version_id = 2,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT64(cfg, TIK3DruChan),
        VMSTATE_UINT64(choes0, TIK3DruChan),
        VMSTATE_UINT64(chst_sched, TIK3DruChan),
        VMSTATE_UINT32(ctl, TIK3DruChan),
        VMSTATE_UINT64(status_det, TIK3DruChan),
        VMSTATE_UINT64(status_cnt, TIK3DruChan),
        VMSTATE_UINT8_2DARRAY(fifo, TIK3DruChan, TI_K3_DRU_FIFO,
                              TI_K3_DRU_TR_SIZE),
        VMSTATE_UINT8(fifo_head, TIK3DruChan),
        VMSTATE_UINT8(fifo_len, TIK3DruChan),
        VMSTATE_UINT8_2DARRAY(set, TIK3DruChan, TI_K3_DRU_SETS,
                              TI_K3_DRU_TR_SIZE),
        VMSTATE_UINT64(tr_done, TIK3DruChan),
        VMSTATE_UINT64_ARRAY(tr_allow, TIK3DruChan, 2),
        VMSTATE_UINT32_ARRAY(trig_cnt, TIK3DruChan, 3),
        VMSTATE_BOOL(tr_err, TIK3DruChan),
        VMSTATE_BOOL(err_paused, TIK3DruChan),
        VMSTATE_BOOL(cause_err, TIK3DruChan),
        VMSTATE_BOOL(psil_enabled, TIK3DruChan),
        VMSTATE_BOOL(sec_loaded, TIK3DruChan),
        VMSTATE_UINT8(sec_n, TIK3DruChan),
        VMSTATE_UINT64(sec_addr, TIK3DruChan),
        VMSTATE_UINT32_ARRAY(sec_off, TIK3DruChan, TI_K3_DRU_SEC_OFFSETS),
        VMSTATE_END_OF_LIST()
    }
};

static const VMStateDescription vmstate_ti_k3_dru = {
    .name = "ti-k3-dru",
    .version_id = 3,
    .minimum_version_id = 3,
    .post_load = ti_k3_dru_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT64(pri_mask0, TIK3DruState),
        VMSTATE_UINT64_ARRAY(queue_cfg, TIK3DruState, TI_K3_DRU_QUEUES),
        VMSTATE_UINT64_ARRAY(mmu, TIK3DruState, TI_K3_DRU_MMU_SLOTS),
        VMSTATE_STRUCT_ARRAY(chan, TIK3DruState, TI_K3_DRU_MAX_CHANS, 1,
                             vmstate_ti_k3_dru_chan, TIK3DruChan),
        VMSTATE_BOOL(fmt_logged, TIK3DruState),
        VMSTATE_BOOL(mmu_logged, TIK3DruState),
        VMSTATE_END_OF_LIST()
    }
};

static const Property ti_k3_dru_properties[] = {
    /* DRU0's 32; the VPAC UTC1 has 64 */
    DEFINE_PROP_UINT32("num-chans", TIK3DruState, num_chans, 32),
    /* the DRU's Route ID on its data accesses (firewalls); 0: none */
    DEFINE_PROP_UINT16("route-id", TIK3DruState, route_id, 0),
    /* without a Route ID: its TI_K3_INITIATOR_* number; 0: none */
    DEFINE_PROP_UINT16("initiator-tag", TIK3DruState, initiator_tag, 0),
    DEFINE_PROP_STRING("name", TIK3DruState, name),
    /*
     * The instance's DRU_PID, DRU_CAPABILITIES (TR types the nonatomic
     * submission takes) and QUEUE_CFG_j count; the defaults are DRU0's.
     */
    DEFINE_PROP_UINT64("pid", TIK3DruState, pid, DRU_PID),
    DEFINE_PROP_UINT64("capabilities", TIK3DruState, capabilities,
                       DRU_CAPABILITIES),
    DEFINE_PROP_UINT32("num-queues", TIK3DruState, num_queues,
                       TI_K3_DRU_QUEUES),
    /*
     * DRU0's PRI_MASK0, MMU/uTLB and CHCORE nonatomic submission sets.
     * false (DMPAC0_DRU_0, a UTC fed by PSI-L only): the register sheet
     * and the TRM map have none of them; they read 0 and take no write
     * (PRI_MASK0 stays with "pri-mask0", the VPAC UTCs). With no MMU,
     * CHNRT_CFG ATYPE (bit 25) takes no write either, and
     * with no atomic submission (Table 10-236) the CHATOMIC_DEBUG
     * CURR_TR words are read-only (a write is dropped, no address error).
     */
    DEFINE_PROP_BOOL("cpu-submit", TIK3DruState, cpu_submit, true),
    /*
     * CHRT_CTL FORCED_TEARDOWN (bit 28); false (DMPAC0_DRU_0): sheet 87
     * gives bits 28:0 as reserved, the bit takes no write.
     */
    DEFINE_PROP_BOOL("forced-teardown", TIK3DruState, forced_teardown,
                     true),
    /*
     * PRI_MASK0 on a DRU without cpu-submit: true for the VPAC UTCs
     * (sheet 248 gives MASK63-0 R/W), false for DMPAC0_DRU_0 (sheet 87
     * has none). With cpu-submit (DRU0, DRU4-7) PRI_MASK0 is always there.
     */
    DEFINE_PROP_BOOL("pri-mask0", TIK3DruState, pri_mask0_reg, false),
    DEFINE_PROP_LINK("udmap", TIK3DruState, udmap, TYPE_TI_K3_UDMAP,
                     TIK3UdmapState *),
    DEFINE_PROP_UINT32("psil-thread", TIK3DruState, psil_thread, 0),
};

static void ti_k3_dru_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = ti_k3_dru_realize;
    dc->unrealize = ti_k3_dru_unrealize;
    dc->vmsd = &vmstate_ti_k3_dru;
    rc->phases.hold = ti_k3_dru_reset_hold;
    device_class_set_props(dc, ti_k3_dru_properties);
    set_bit(DEVICE_CATEGORY_MISC, dc->categories);
}

static const TypeInfo ti_k3_dru_info = {
    .name = TYPE_TI_K3_DRU,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3DruState),
    .class_init = ti_k3_dru_class_init,
};

static void ti_k3_dru_register_types(void)
{
    type_register_static(&ti_k3_dru_info);
}

type_init(ti_k3_dru_register_types)
