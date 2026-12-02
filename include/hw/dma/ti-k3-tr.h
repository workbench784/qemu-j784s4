/*
 * TI K3 DMA transfer request (TR) records: the parts the UDMAP's TR
 * engine and the DRU share
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance: TI's J784S4 TRM SPRUJ52E 10.1.2.3 ("Transfer Request
 * Record", the 64-byte record of the 4D block move types: FLAGS, ICNT0-3,
 * ADDR, DIM1-3, DDIM1-3, DADDR, DICNT0-3) and the loop nest of
 * 10.1.2.3.2.1; TI's PDK 11.02 csl_udmap_tr.h CSL_UdmapTR15 has the same
 * layout (read as a reference only). Moved here from ti-k3-udmap-engine.c
 * so the DRU model walks the same patterns.
 */

#ifndef HW_DMA_TI_K3_TR_H
#define HW_DMA_TI_K3_TR_H

#include "qemu/bswap.h"

#define TI_K3_TR_ADDR_MASK      ((1ULL << 48) - 1)
#define TI_K3_TR_RECORD_SIZE    64

/* A 64-byte 4D TR record, both sides (type 8-11 and 15 layout) */
typedef struct TIK3TrRecord {
    uint32_t flags;
    uint16_t icnt[4];
    uint64_t addr;
    int64_t dim[4];             /* dim[0] unused: icnt0 bytes are contiguous */
    uint16_t dicnt[4];
    uint64_t daddr;
    int64_t ddim[4];
} TIK3TrRecord;

static inline void ti_k3_tr_parse(TIK3TrRecord *t, const uint8_t *b)
{
    t->flags = ldl_le_p(b + 0);
    t->icnt[0] = lduw_le_p(b + 4);
    t->icnt[1] = lduw_le_p(b + 6);
    t->addr = ldq_le_p(b + 8);
    t->dim[0] = 0;
    t->dim[1] = (int32_t)ldl_le_p(b + 16);
    t->icnt[2] = lduw_le_p(b + 20);
    t->icnt[3] = lduw_le_p(b + 22);
    t->dim[2] = (int32_t)ldl_le_p(b + 24);
    t->dim[3] = (int32_t)ldl_le_p(b + 28);
    t->ddim[0] = 0;
    t->ddim[1] = (int32_t)ldl_le_p(b + 36);
    t->daddr = ldq_le_p(b + 40);
    t->ddim[2] = (int32_t)ldl_le_p(b + 48);
    t->ddim[3] = (int32_t)ldl_le_p(b + 52);
    t->dicnt[0] = lduw_le_p(b + 56);
    t->dicnt[1] = lduw_le_p(b + 58);
    t->dicnt[2] = lduw_le_p(b + 60);
    t->dicnt[3] = lduw_le_p(b + 62);
}

/*
 * A zero outer count (ICNT1-3, DICNT1-3) is "NOT included in the
 * multiplication" (TRM 10.1.2.3.5.16; 10.1.2.3.5.14-15 alike): it counts
 * as 1, for the totals check and for the loops. ICNT0 0 stays the
 * submission error of Table 10-88. The UDMAP engine and the DRU model
 * apply it after ti_k3_tr_parse().
 */
/* HW-VERIFY(dma): a TR with ICNT1, ICNT2 or ICNT3 (or DICNT1-3) = 0 runs as if that count were 1 (no error, the data moved); TI: TRM 10.1.2.3.5.16 DICNT3 "If any of the values are zero they are NOT included in the multiplication" (the totals check), while the loop nest of 10.1.2.3.2.1 would run a zero count no times; what the hardware moves is not said; check: block-copy tchan (type 12) as Linux dmatest, one type 15 TR with ICNT0 = 64, ICNT1 = 0, ICNT2 = ICNT3 = 1 and DICNT0 = 64, DICNT1-3 = 1: response 0 and 64 bytes copied means the model is right; response 0 with nothing copied means the loop reading holds */
static inline void ti_k3_tr_zero_counts_as_one(uint16_t *cnt)
{
    for (unsigned k = 1; k < 4; k++) {
        if (!cnt[k]) {
            cnt[k] = 1;
        }
    }
}

/* Bytes of a four-dimensional pattern */
static inline uint64_t ti_k3_tr_total(const uint16_t *cnt)
{
    return (uint64_t)cnt[0] * cnt[1] * cnt[2] * cnt[3];
}

/*
 * Address of byte @k of a four-dimensional pattern, and in @run how many
 * bytes from there are contiguous (to the end of the innermost count).
 */
static inline uint64_t ti_k3_tr_pattern_addr(uint64_t base,
                                             const uint16_t *cnt,
                                             const int64_t *dim, uint64_t k,
                                             uint64_t *run)
{
    uint64_t i0 = k % cnt[0], q = k / cnt[0];
    uint64_t i1 = q % cnt[1], i2, i3;

    q /= cnt[1];
    i2 = q % cnt[2];
    i3 = q / cnt[2];
    *run = cnt[0] - i0;
    return (base + i0 + i1 * dim[1] + i2 * dim[2] + i3 * dim[3]) &
           TI_K3_TR_ADDR_MASK;
}

/* Bytes one ICNT1 (@level 1), ICNT2 (2) or ICNT3 (3) decrement covers */
static inline uint64_t ti_k3_tr_level_unit(const uint16_t *cnt,
                                           unsigned level)
{
    uint64_t unit = cnt[0];

    for (unsigned k = 1; k < level; k++) {
        unit *= cnt[k];
    }
    return unit;
}

/*
 * A split TR (types 0-3: one to four dimensions, one address, the source
 * side of a third-party Tx channel or the destination of an Rx one; TRM
 * 10.1.2.3 Tables 10-53 to 10-56) as a TIK3TrRecord: the counts a type
 * does not have are 1, their strides 0.  Moved from
 * ti-k3-udmap-engine.c so the BCDMA's Tx channels
 * run the same TRs.
 */
static inline void ti_k3_tr_split_parse(TIK3TrRecord *t, const uint8_t *b)
{
    unsigned type = ldl_le_p(b) & 0xf;

    memset(t, 0, sizeof(*t));
    t->flags = ldl_le_p(b + 0);
    t->icnt[0] = lduw_le_p(b + 4);
    t->icnt[1] = type >= 1 ? lduw_le_p(b + 6) : 1;
    t->addr = ldq_le_p(b + 8);
    t->dim[1] = type >= 1 ? (int32_t)ldl_le_p(b + 16) : 0;
    t->icnt[2] = type >= 2 ? lduw_le_p(b + 20) : 1;
    t->icnt[3] = type >= 3 ? lduw_le_p(b + 22) : 1;
    t->dim[2] = type >= 2 ? (int32_t)ldl_le_p(b + 24) : 0;
    t->dim[3] = type >= 3 ? (int32_t)ldl_le_p(b + 28) : 0;
    ti_k3_tr_zero_counts_as_one(t->icnt);
}

/*
 * TR triggers (TRM Table 10-52 TRIGGER0/1 and their types, 10.1.2.3.4.4,
 * the loop nest of 10.1.2.3.2.1): each selected trigger gates the TR at
 * its own level; @tr_allow[k] is how far trigger k's events taken so far
 * let the TR go (an ICNT1, ICNT2 or ICNT3 decrement, or the whole TR).
 * The TR moves on only as far as every selected trigger allows: with
 * TRIGGER0 and TRIGGER1 both set it waits for both (10.1.2.3.2.1 "while
 * (!TR_TRIG0); while (!TR_TRIG1)").  Moved from ti-k3-udmap-engine.c,
 * shared with the BCDMA.
 */
static inline uint64_t ti_k3_tr_trig_allowed(uint32_t flags,
                                             const uint64_t *tr_allow,
                                             uint64_t n_total)
{
    uint64_t allow = n_total;

    for (unsigned k = 0; k < 2; k++) {
        if ((flags >> (8 + 4 * k)) & 3) {
            allow = MIN(allow, tr_allow[k]);
        }
    }
    return allow;
}

/*
 * At a point where a trigger's allowance is used up (@done bytes of the
 * TR moved), take one pending event of it from @trig_cnt (global 0,
 * global 1, local), trigger 0 first, as the pseudo-code's order. False:
 * one has none pending, the TR waits (a later trigger is not taken
 * before the one waited for).
 */
static inline bool ti_k3_tr_take_trigger(uint32_t flags, const uint16_t *icnt,
                                         uint64_t done, uint64_t *tr_allow,
                                         uint32_t *trig_cnt, uint64_t n_total)
{
    for (unsigned k = 0; k < 2; k++) {
        unsigned sel = (flags >> (8 + 4 * k)) & 3;
        unsigned type = (flags >> (10 + 4 * k)) & 3;

        if (!sel || tr_allow[k] > done) {
            continue;
        }
        if (!trig_cnt[sel - 1]) {
            return false;
        }
        trig_cnt[sel - 1]--;
        tr_allow[k] = type == 3 ? n_total :
                      MIN(n_total, tr_allow[k] +
                                   ti_k3_tr_level_unit(icnt, type + 1));
    }
    return true;
}

#endif
