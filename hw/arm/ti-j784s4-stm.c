/*
 * TI J784S4 STM0: the STM_SS software message trace block (TRM SPRUJ52E
 * 13.3.5), an Arm CoreSight STM-500. Register sheet 239_STM0, region
 * csstm, at 0x4C3D200000; the stimulus ports at 0x09000000 (16 MB, TRM
 * Table 2-1 STM0_STIMULUS). Its CTI (0x4C3D201000, region cscti) stays
 * with the CoreSight layer of ti-j784s4-unmodelled.c.
 *
 * Sources: the workbook J784S4_Registers_Public_20250808 sheet 239
 * (offsets, fields, access, resets: TI's word wins where it differs);
 * TRM 13.3.5.1-2 (64 masters, address bits 23:8 the channel, 7:0 the
 * message, 29:24 the master from the initiator's bus ID); Arm IHI 0054A
 * "System Trace Macrocell Programmers' Model Architecture Specification"
 * v1.0 (the behaviour of each register: 2.3, 2.5, 3.1-3.3, 4.2, 4.3);
 * Linux drivers/hwtracing/coresight/coresight-stm.c (ti-linux 11.02.18:
 * the same location map, STM_FLAG_* offsets).
 *
 * The model: a write to an enabled stimulus port with STMTCSR.EN set
 * makes one STP packet (data, flag or trigger; marked, timestamped,
 * guaranteed or invariant timing by the address and the overrides),
 * counted and kept as text (QOM "msg-count", "last-msg") and traced
 * (trace event ti_j784s4_stm_packet). Trigger events pulse the named
 * GPIO outputs "trigout" (STMSPTER match, TRIG write, STMHETER match,
 * ASYNC) and, when STMSPTRIGCSR asks, make the ATB trigger (ATID 7Dh,
 * payload TRACEID). No ATB stream leaves the block: the funnel, the TBR
 * and the TPIU behind it are not modelled, so the packets go nowhere
 * else; there is no back-pressure, so nothing is ever dropped and BUSY
 * reads 0.
 *
 * Limits: hardware event inputs are not wired (TI does not say what
 * drives STM0's 64 events), so STMHEER/STMHETER/STMHEMCR store and bank
 * but trace nothing; the DMA request is not wired; STMAUXCR (FIFO and
 * priority tuning) changes nothing; the ATB integration registers drive
 * no ATB pins.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

/* HW-VERIFY(debug): the STP master of a stimulus write is the low 6 bits of the initiator's Route ID (an A72 or R5F core's or a DMA's), qtest and unknown initiators master 0; TI: TRM 13.3.5.2 says bits 29:24 come from "address lookups" of the VBUSM RouteID without the table; check: on a board enable STM0 (STMTCSR = 1, STMSPER = FFFFFFFFh) and write 0x09000018 from A72 core 0 and from MCU R5F0, capture the STP on the TBR or a probe and read the master of each */
/* HW-VERIFY(debug): STM packets are counted toward STMSYNCR's period as 1 header byte + the data bytes + 8 for a timestamp, an ASYNC follows when the count reaches the period, and also when STMTCSR.EN goes 0 -> 1 and when STMSYNCR is written with EN set (Arm IHI 0054A 2.3.13); a compressed data packet (STMTCSR.COMPEN) carries the smallest of 1/2/4/8 bytes that holds the value; TI: silent (sheet 239 resets only); check: capture STM0's STP on the TBR with STMSYNCR = 100h and count bytes between ASYNC packets */
/* HW-VERIFY(debug): STMHEMCR.ERRDETECT reads 0 and ignores writes although STMHEFEAT1R.HEERR = 1 and Arm IHI 0054A 4.2.1 makes it RW, and STMHEEXTMUXR stores 8 bits although STMHEFEAT1R.HEEXTMUXSIZE = 0; TI: sheet 239 gives STMHEMCR ERRDETECT (bit 2) R and STMHEEXTMUXR EXTMUX (7:0) R/W, both with no description; check: write 4h to 0x4C3D200D64 and FFh to 0x4C3D200D68 (unlocked) and read both back */
/* HW-VERIFY(debug): the STM's DMA request (STMDMASTARTR/STOPR/STATR) drives no DMA channel and STMITATBCTR2 (ATREADY, AFVALID from the trace funnel) reads 0 in integration mode; TI: TRM 13.3.5 names no DMA event for STM0, sheet 239 resets only; check: STMDMASTARTR = 1 then read STMDMASTATR (1h) and look for an event in the DMA event maps */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "qemu/host-utils.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/arm/ti-j784s4-stm.h"
#include "hw/arm/ti-j784s4-unmodelled.h"
#include "trace.h"

/* csstm offsets (sheet 239) */
#define R_DMASTARTR     0xC04
#define R_DMASTOPR      0xC08
#define R_DMASTATR      0xC0C
#define R_DMACTLR       0xC10
#define R_DMAIDR        0xCFC
#define R_HEER          0xD00
#define R_HETER         0xD20
#define R_HEBSR         0xD60
#define R_HEMCR         0xD64
#define R_HEEXTMUXR     0xD68
#define R_HEMASTR       0xDF4
#define R_HEFEAT1R      0xDF8
#define R_HEIDR         0xDFC
#define R_SPER          0xE00
#define R_SPTER         0xE20
#define R_SPSCR         0xE60
#define R_SPMSCR        0xE64
#define R_SPOVERRIDER   0xE68
#define R_SPMOVERRIDER  0xE6C
#define R_SPTRIGCSR     0xE70
#define R_TCSR          0xE80
#define R_TSSTIMR       0xE84
#define R_TSFREQR       0xE8C
#define R_SYNCR         0xE90
#define R_AUXCR         0xE94
#define R_FEAT1R        0xEA0
#define R_FEAT2R        0xEA4
#define R_FEAT3R        0xEA8
#define R_ITTRIGGER     0xEE8
#define R_ITATBDATA0    0xEEC
#define R_ITATBCTR2     0xEF0
#define R_ITATBID       0xEF4
#define R_ITATBCTR0     0xEF8
#define R_ITCTRL        0xF00
#define R_CLAIMSET      0xFA0
#define R_CLAIMCLR      0xFA4
#define R_LAR           0xFB0
#define R_LSR           0xFB4
#define R_AUTHSTATUS    0xFB8
#define R_DEVARCH       0xFBC
#define R_DEVID         0xFC8
#define R_DEVTYPE       0xFCC

#define CS_KEY          0xC5ACCE55u

/* fields (sheet 239) */
#define TCSR_EN         (1u << 0)
#define TCSR_TSEN       (1u << 1)
#define TCSR_SYNCEN     (1u << 2)       /* R, 1 */
#define TCSR_COMPEN     (1u << 5)
#define TCSR_TRACEID    (0x7Fu << 16)
#define TCSR_RW         (TCSR_EN | TCSR_TSEN | TCSR_COMPEN | TCSR_TRACEID)
#define TRIG_CTL        (1u << 0)       /* STMSPTRIGCSR */
#define TRIG_STATUS     (1u << 1)
#define TRIG_CLEAR      (1u << 2)
#define TRIG_ATB_TE     (1u << 3)
#define TRIG_ATB_DIR    (1u << 4)
#define TRIG_RW         (TRIG_CTL | TRIG_ATB_TE | TRIG_ATB_DIR)
#define HEMCR_RW        0x93u           /* EN, COMPEN, TRIGCTL, ATBTRIGEN */
#define HEMCR_TRIGSTAT  (1u << 5)
#define HEMCR_TRIGCLR   (1u << 6)
#define SPSCR_RW        0xFFF00003u     /* PORTSEL 31:20, PORTCTL 1:0 */
#define MSCR_RW         0x007F8001u     /* MASTSEL 22:15, MASTCTL 0 */
#define SPOVER_RW       0xFFFF8007u     /* PORTSEL 31:15, OVERTS, OVERCTL */
#define SYNCR_RW        0x1FF8u         /* MODE 12, COUNT 11:3 */
#define AUXCR_RW        0x87u

/* the read-only words: TI's resets */
static const struct {
    hwaddr off;
    uint32_t val;
} stm_ro[] = {
    { R_DMAIDR, 0x2 }, { R_HEMASTR, 0x80 }, { R_HEFEAT1R, 0x200035 },
    { R_HEIDR, 0x11 }, { R_FEAT1R, 0x6587D1 }, { R_FEAT2R, 0x114F2 },
    { R_FEAT3R, 0x7F }, { R_AUTHSTATUS, 0xAA }, { R_DEVARCH, 0x47710A63 },
    { R_DEVID, 0x10000 }, { R_DEVTYPE, 0x63 },
    { 0xFD0, 0x4 }, { 0xFD4, 0 }, { 0xFD8, 0 }, { 0xFDC, 0 },
    { 0xFE0, 0x63 }, { 0xFE4, 0xB9 }, { 0xFE8, 0x1B }, { 0xFEC, 0 },
    { 0xFF0, 0xD }, { 0xFF4, 0x90 }, { 0xFF8, 0x5 }, { 0xFFC, 0xB1 },
};

/*
 * Arm IHI 0054A 2.3.5-2.3.8: a selection field picks one item or a
 * power-of-two block: the trailing zeros N are a mask, the 1 above them
 * a marker, the bits above the marker the item's high bits. 0 selects
 * nothing (UNPREDICTABLE in Arm's words).
 */
static bool stm_selects(uint32_t field, uint32_t item)
{
    unsigned n;

    if (!field) {
        return false;
    }
    n = ctz32(field);
    return (item >> n) == (field >> (n + 1));
}

/* STMSPMSCR / STMSPMOVERRIDER: does the register apply to @m? */
static bool stm_master_applies(uint32_t mscr, unsigned m)
{
    return !(mscr & 1) || stm_selects(extract32(mscr, 15, 8), m);
}

/* Arm IHI 0054A 2.3.5-2.3.6, Tables 2-7 and 2-9 */
static bool stm_port_enabled(TIJ784S4StmState *s, unsigned m, unsigned p)
{
    unsigned ctl = s->spscr & 3;

    if (!stm_master_applies(s->spmscr, m) || !(s->sper & (1u << (p & 31)))) {
        return false;
    }
    return ctl != 3 || stm_selects(extract32(s->spscr, 20, 12), p >> 5);
}

static bool stm_port_trig_enabled(TIJ784S4StmState *s, unsigned m,
                                  unsigned p)
{
    unsigned ctl = s->spscr & 3;

    if (!stm_port_enabled(s, m, p) || !(s->spter & (1u << (p & 31)))) {
        return false;
    }
    return ctl == 0 || ctl == 2 ||
           stm_selects(extract32(s->spscr, 20, 12), p >> 5);
}

static void stm_pulse(TIJ784S4StmState *s, unsigned n)
{
    s->n_trig++;
    if (!(s->itctrl & 1)) {             /* integration mode owns them */
        qemu_irq_pulse(s->trigout[n]);
    }
}

static uint64_t stm_timestamp(TIJ784S4StmState *s)
{
    uint64_t ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    return s->tsfreq ? muldiv64(ns, s->tsfreq, NANOSECONDS_PER_SECOND) : ns;
}

static void stm_async(TIJ784S4StmState *s);

/* one STP packet: count it, keep its text, count its bytes for STMSYNCR */
static void G_GNUC_PRINTF(3, 4) stm_packet(TIJ784S4StmState *s,
                                           unsigned bytes,
                                           const char *fmt, ...)
{
    uint32_t period;
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(s->last, sizeof(s->last), fmt, ap);
    va_end(ap);
    s->n_msgs++;
    trace_ti_j784s4_stm_packet(s->last);
    if (!bytes) {
        return;
    }
    s->sync_bytes += bytes;
    period = (s->syncr & (1u << 12)) ? 1u << extract32(s->syncr, 7, 5)
                                     : s->syncr & 0xFFF;
    if (period && s->sync_bytes >= period) {
        stm_async(s);
    }
}

static void stm_async(TIJ784S4StmState *s)
{
    s->sync_bytes = 0;
    stm_packet(s, 0, "ASYNC");
    stm_pulse(s, TI_J784S4_STM_TRIG_ASYNC);
}

/* the ATB trigger: a one-byte transaction, ATID 7Dh, payload TRACEID */
static void stm_atb_trigger(TIJ784S4StmState *s)
{
    stm_packet(s, 0, "ATBTRIG ATID=0x7d TRACEID=0x%x",
               extract32(s->tcsr, 16, 7));
}

/* a match by STMSPTER (Arm IHI 0054A 2.5.1) */
static void stm_spte_trigger(TIJ784S4StmState *s)
{
    if (s->sptrigcsr & TRIG_CTL) {
        if (s->sptrigcsr & TRIG_STATUS) {
            return;                     /* single-shot: only the first */
        }
        s->sptrigcsr |= TRIG_STATUS;
    }
    stm_pulse(s, TI_J784S4_STM_TRIG_SPTE);
    if (s->sptrigcsr & TRIG_ATB_TE) {
        stm_atb_trigger(s);
    }
}

/* timestamp the packet? (TSEN, the address, OVERTS, FORCETS) */
static bool stm_take_ts(TIJ784S4StmState *s, bool want)
{
    if (!(s->tcsr & TCSR_TSEN)) {
        return false;
    }
    if (want || (s->spover & 4) || s->force_ts) {
        s->force_ts = false;
        return true;
    }
    return false;
}

static void stm_stim_write(TIJ784S4StmState *s, hwaddr addr, uint64_t val,
                           unsigned size, MemTxAttrs attrs)
{
    unsigned port = extract64(addr, 8, 16);
    unsigned loc = addr & 0xFF;
    bool data = !(loc & 0x60), invariant = loc & 0x80;
    bool ts_want = !(loc & 0x08);
    unsigned m, payload = size;
    uint64_t dv;
    uint16_t rid;
    uint8_t priv;
    bool ts;

    if ((loc & 0x60) == 0x20 || (loc & 0x60) == 0x40 || (loc & 7)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-stm: %u-byte write to "
                      "reserved or unaligned stimulus location 0x%" HWADDR_PRIx
                      "\n", size, addr);
        return;
    }
    if (!(s->tcsr & TCSR_EN) || (s->itctrl & 1)) {
        return;                         /* STM off, or integration mode */
    }
    ti_j784s4_access_ids(attrs, true, &rid, &priv);
    m = rid & 0x3F;
    if (stm_port_trig_enabled(s, m, port)) {
        stm_spte_trigger(s);
    }
    if (!stm_port_enabled(s, m, port)) {
        return;
    }
    /* STMSPOVERRIDER / STMSPMOVERRIDER (Arm IHI 0054A 2.3.7-2.3.8) */
    if ((s->spover & 3) && stm_master_applies(s->spmover, m) &&
        stm_selects(extract32(s->spover, 15, 17), port)) {
        invariant = (s->spover & 3) == 2 ? true :
                    (s->spover & 3) == 1 ? false : invariant;
    }
    if (!data) {
        bool trig = loc & 0x10;

        ts = stm_take_ts(s, ts_want);
        if (trig) {
            stm_pulse(s, TI_J784S4_STM_TRIG_SW);
            if (s->sptrigcsr & TRIG_ATB_DIR) {
                stm_atb_trigger(s);
            }
        }
        stm_packet(s, 1 + (ts ? 8 : 0), "M%u C%u %s %s%s", m, port,
                   trig ? "TRIG" : "FLAG", invariant ? "I" : "G",
                   ts ? " TS" : "");
        return;
    }
    if (s->tcsr & TCSR_COMPEN) {
        payload = val <= 0xFF ? 1 : val <= 0xFFFF ? 2 :
                  val <= 0xFFFFFFFFull ? 4 : 8;
        payload = MIN(payload, size);
    }
    dv = val & MAKE_64BIT_MASK(0, payload * 8);
    ts = stm_take_ts(s, ts_want);
    if (ts) {
        stm_packet(s, 1 + payload + 8,
                   "M%u C%u D%u%s %s TS 0x%" PRIx64 " @%" PRIu64, m, port,
                   payload * 8, !(loc & 0x10) ? "M" : "",
                   invariant ? "I" : "G",
                   dv, stm_timestamp(s));
    } else {
        stm_packet(s, 1 + payload, "M%u C%u D%u%s %s 0x%" PRIx64, m, port,
                   payload * 8, !(loc & 0x10) ? "M" : "",
                   invariant ? "I" : "G",
                   dv);
    }
}

/*
 * Each stimulus access under -d unimp, as the unmodelled layer logged the
 * window before this model: address, initiator and what it made.
 */
static void stm_stim_log(TIJ784S4StmState *s, hwaddr addr, bool write,
                         uint64_t val, unsigned size, MemTxAttrs attrs,
                         const char *what)
{
    uint16_t rid;
    uint8_t priv;

    if (!qemu_loglevel_mask(LOG_UNIMP)) {
        return;
    }
    ti_j784s4_access_ids(attrs, write, &rid, &priv);
    qemu_log("STM0_STIMULUS: %u-byte %s 0x%" HWADDR_PRIx " = 0x%" PRIx64
             " (port %u, Route ID %u): %s\n", size,
             write ? "write" : "read",
             (hwaddr)(TI_J784S4_STM_STIM_BASE + addr), val,
             (unsigned)extract64(addr, 8, 16), rid, what);
}

static MemTxResult stm_stim_read_attrs(void *opaque, hwaddr addr,
                                       uint64_t *data, unsigned size,
                                       MemTxAttrs attrs)
{
    *data = 0;                          /* Arm IHI 0054A 3.1: reads 0 */
    stm_stim_log(TI_J784S4_STM(opaque), addr, false, 0, size, attrs,
                 "reads 0");
    return MEMTX_OK;
}

static MemTxResult stm_stim_write_attrs(void *opaque, hwaddr addr,
                                        uint64_t data, unsigned size,
                                        MemTxAttrs attrs)
{
    TIJ784S4StmState *s = TI_J784S4_STM(opaque);
    uint64_t n = s->n_msgs;

    stm_stim_write(s, addr, data, size, attrs);
    stm_stim_log(s, addr, true, data, size, attrs,
                 s->n_msgs != n ? s->last : "no packet");
    return MEMTX_OK;
}

static const MemoryRegionOps stm_stim_ops = {
    .read_with_attrs = stm_stim_read_attrs,
    .write_with_attrs = stm_stim_write_attrs,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 1,
    .impl.max_access_size = 8,
};

static uint64_t stm_cfg_read(void *opaque, hwaddr off, unsigned size)
{
    TIJ784S4StmState *s = TI_J784S4_STM(opaque);
    unsigned bank = s->hebsr & 1;

    switch (off) {
    case R_DMASTATR:
        return s->dma_active;
    case R_DMACTLR:
        return s->dmactl;
    case R_HEER:
        return s->heer[bank];
    case R_HETER:
        return s->heter[bank];
    case R_HEBSR:
        return s->hebsr;
    case R_HEMCR:
        return s->hemcr;
    case R_HEEXTMUXR:
        return s->heextmux;
    case R_SPER:
        return s->sper;
    case R_SPTER:
        return s->spter;
    case R_SPSCR:
        return s->spscr;
    case R_SPMSCR:
        return s->spmscr;
    case R_SPOVERRIDER:
        return s->spover;
    case R_SPMOVERRIDER:
        return s->spmover;
    case R_SPTRIGCSR:
        /* TRIGSTATUS means something only in single-shot mode */
        return s->sptrigcsr & ((s->sptrigcsr & TRIG_CTL) ? ~0u : ~TRIG_STATUS);
    case R_TCSR:
        return s->tcsr | TCSR_SYNCEN;   /* BUSY 0: nothing is ever queued */
    case R_TSFREQR:
        return s->tsfreq;
    case R_SYNCR:
        return s->syncr;
    case R_AUXCR:
        return s->auxcr;
    case R_ITCTRL:
        return s->itctrl;
    case R_CLAIMSET:
        return 0xF;
    case R_CLAIMCLR:
        return s->claim;
    case R_LSR:
        return s->locked ? 3 : 1;
    }
    for (size_t i = 0; i < ARRAY_SIZE(stm_ro); i++) {
        if (stm_ro[i].off == off) {
            return stm_ro[i].val;
        }
    }
    return 0;           /* write-only words, ITATBCTR2, reserved words */
}

static void stm_cfg_write_word(TIJ784S4StmState *s, hwaddr off, uint32_t v)
{
    unsigned bank = s->hebsr & 1;
    uint32_t old;

    switch (off) {
    case R_DMASTARTR:
        if (v & 1) {
            s->dma_active = true;
        }
        break;
    case R_DMASTOPR:
        if (v & 1) {
            s->dma_active = false;
        }
        break;
    case R_DMACTLR:
        s->dmactl = v & 0xC;
        break;
    case R_HEER:
        s->heer[bank] = v;
        break;
    case R_HETER:
        s->heter[bank] = v;
        break;
    case R_HEBSR:
        s->hebsr = v & 1;
        break;
    case R_HEMCR:
        s->hemcr = (s->hemcr & HEMCR_TRIGSTAT) | (v & HEMCR_RW);
        if ((v & HEMCR_TRIGCLR) && (s->hemcr & (1u << 4))) {
            s->hemcr &= ~HEMCR_TRIGSTAT;
        }
        break;
    case R_HEEXTMUXR:
        s->heextmux = v & 0xFF;
        break;
    case R_SPER:
        s->sper = v;
        break;
    case R_SPTER:
        s->spter = v;
        break;
    case R_SPSCR:
        s->spscr = v & SPSCR_RW;
        break;
    case R_SPMSCR:
        s->spmscr = v & MSCR_RW;
        break;
    case R_SPOVERRIDER:
        s->spover = v & SPOVER_RW;
        break;
    case R_SPMOVERRIDER:
        s->spmover = v & MSCR_RW;
        break;
    case R_SPTRIGCSR:
        s->sptrigcsr = (s->sptrigcsr & TRIG_STATUS) | (v & TRIG_RW);
        if ((v & TRIG_CLEAR) && (s->sptrigcsr & TRIG_CTL)) {
            s->sptrigcsr &= ~TRIG_STATUS;
        }
        break;
    case R_TCSR:
        old = s->tcsr;
        s->tcsr = v & TCSR_RW;
        if (!(old & TCSR_EN) && (s->tcsr & TCSR_EN)) {
            stm_async(s);
        }
        break;
    case R_TSSTIMR:
        if ((v & 1) && (s->tcsr & TCSR_TSEN)) {
            s->force_ts = true;
        }
        break;
    case R_TSFREQR:
        s->tsfreq = v;
        if ((s->tcsr & TCSR_EN) && (s->tcsr & TCSR_TSEN)) {
            stm_packet(s, 5, "FREQ %u", v);
        }
        break;
    case R_SYNCR:
        s->syncr = v & SYNCR_RW;
        s->sync_bytes = 0;
        if (s->tcsr & TCSR_EN) {
            stm_async(s);
        }
        break;
    case R_AUXCR:
        s->auxcr = v & AUXCR_RW;
        break;
    case R_ITCTRL:
        s->itctrl = v & 1;
        if (!s->itctrl) {
            s->ittrigger = 0;
            for (unsigned n = 0; n < TI_J784S4_STM_NTRIG; n++) {
                qemu_irq_lower(s->trigout[n]);
            }
        }
        break;
    case R_ITTRIGGER:
        if (s->itctrl & 1) {
            s->ittrigger = v & 0xF;
            for (unsigned n = 0; n < TI_J784S4_STM_NTRIG; n++) {
                qemu_set_irq(s->trigout[n], (v >> n) & 1);
            }
        }
        break;
    case R_CLAIMSET:
        s->claim |= v & 0xF;
        break;
    case R_CLAIMCLR:
        s->claim &= ~v;
        break;
    default:
        /* ITATBDATA0/ITATBID/ITATBCTR0 drive no modelled ATB; RO words */
        break;
    }
}

static MemTxResult stm_cfg_read_attrs(void *opaque, hwaddr off,
                                      uint64_t *data, unsigned size,
                                      MemTxAttrs attrs)
{
    *data = stm_cfg_read(opaque, off & ~3ull, 4);
    return MEMTX_OK;
}

static MemTxResult stm_cfg_write_attrs(void *opaque, hwaddr off,
                                       uint64_t data, unsigned size,
                                       MemTxAttrs attrs)
{
    TIJ784S4StmState *s = TI_J784S4_STM(opaque);

    if (size != 4 || (off & 3)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-stm: %u-byte write at "
                      "csstm+0x%" HWADDR_PRIx " ignored (32-bit registers)\n",
                      size, off);
        return MEMTX_OK;
    }
    if (off == R_LAR) {
        s->locked = data != CS_KEY;
        return MEMTX_OK;
    }
    if (s->locked && !attrs.debug) {
        return MEMTX_OK;                /* software lock: write ignored */
    }
    trace_ti_j784s4_stm_cfg_write(off, data);
    stm_cfg_write_word(s, off, data);
    return MEMTX_OK;
}

static const MemoryRegionOps stm_cfg_ops = {
    .read_with_attrs = stm_cfg_read_attrs,
    .write_with_attrs = stm_cfg_write_attrs,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
};

static void stm_reset_hold(Object *obj, ResetType type)
{
    TIJ784S4StmState *s = TI_J784S4_STM(obj);

    s->dmactl = 0;
    s->dma_active = false;
    memset(s->heer, 0, sizeof(s->heer));
    memset(s->heter, 0, sizeof(s->heter));
    s->hebsr = s->hemcr = s->heextmux = 0;
    s->sper = s->spter = s->spscr = s->spmscr = 0;
    s->spover = s->spmover = s->sptrigcsr = 0;
    s->tcsr = s->tsfreq = s->syncr = s->auxcr = 0;
    s->itctrl = s->ittrigger = 0;
    s->claim = 0;
    s->locked = true;
    s->force_ts = false;
    s->sync_bytes = 0;
    s->last[0] = '\0';
}

static char *stm_get_last(Object *obj, Error **errp)
{
    return g_strdup(TI_J784S4_STM(obj)->last);
}

static void stm_init(Object *obj)
{
    TIJ784S4StmState *s = TI_J784S4_STM(obj);

    memory_region_init_io(&s->cfg, obj, &stm_cfg_ops, s, "STM0_CXSTM",
                          0x1000);
    memory_region_init_io(&s->stim, obj, &stm_stim_ops, s, "STM0_STIMULUS",
                          TI_J784S4_STM_STIM_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->cfg);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->stim);
    qdev_init_gpio_out_named(DEVICE(obj), s->trigout, "trigout",
                             TI_J784S4_STM_NTRIG);
    object_property_add_uint64_ptr(obj, "msg-count", &s->n_msgs,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_uint64_ptr(obj, "trig-count", &s->n_trig,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_str(obj, "last-msg", stm_get_last, NULL);
}

static void stm_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->desc = "TI J784S4 STM0 (CoreSight STM-500, TRM 13.3.5)";
    dc->user_creatable = false;
    rc->phases.hold = stm_reset_hold;
}

static const TypeInfo stm_types[] = {
    {
        .name = TYPE_TI_J784S4_STM,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIJ784S4StmState),
        .instance_init = stm_init,
        .class_init = stm_class_init,
    },
};
DEFINE_TYPES(stm_types)

void ti_j784s4_stm_create(Object *soc, MemoryRegion *sysmem)
{
    DeviceState *dev = qdev_new(TYPE_TI_J784S4_STM);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);

    object_property_add_child(soc, "stm0", OBJECT(dev));
    sysbus_realize_and_unref(sbd, &error_fatal);
    /* over the unmodelled layer's stub rows and its STM0_STIMULUS log */
    memory_region_add_subregion_overlap(sysmem, TI_J784S4_STM_CFG_BASE,
                                        sysbus_mmio_get_region(sbd, 0), 1);
    memory_region_add_subregion_overlap(sysmem, TI_J784S4_STM_STIM_BASE,
                                        sysbus_mmio_get_region(sbd, 1), 1);
}
