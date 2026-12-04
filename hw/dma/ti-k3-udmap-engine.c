/*
 * TI K3 UDMAP: channel realtime registers, the block-copy engine and
 * packet mode (host descriptors over PSI-L)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The part of the UDMAP model (hw/dma/ti-k3-udmap.c, where the provenance
 * and limits are written down) that needs no QOM and no system memory:
 * memory goes through the engine's mem_rw callback, rings through the
 * ring accelerator's calls and PSI-L endpoints through the psil_*
 * callbacks, so tests/unit/test-ti-k3-udmap-engine.c runs it against a
 * ring double and an endpoint double.
 *
 * TR descriptors (CPPI 5.0; TI's Linux 11.02.18 include/linux/dma/
 * ti-cppi5.h as a reference, nothing copied): a 16-byte header (pkt_info0
 * type 31:30 = 3, reload count 28:20, reload index 19:14, last TR index
 * 13:0; pkt_info1 record size code 26:24, 16 << code bytes; pkt_info2
 * return queue 15:0), padded to one record, then the TR records, then one
 * 4-byte response per TR (status 7:0, cmd_id 23:16).
 *
 * Host descriptors (ti-cppi5.h's cppi5_host_desc_t; TRM SPRUJ52E
 * §10.1.3.2 tables 10-3 to 10-12): pkt_info0 type 31:30 = 1, EPIB present
 * 29, psdata location 28, psdata words 27:22, packet length 21:0;
 * pkt_info1 error 31:28, flow id 13:0; pkt_info2 packet type 31:27,
 * return policy 18, return queue 15:0; pkt_info3 source tag 31:16,
 * destination tag 15:0; next descriptor at 16, buffer pointer at 24, its
 * length at 32 (27:0), original buffer length at 36, original buffer
 * pointer at 40, the EPIB (4 words) at 48 if present, then the psdata.
 * Host buffer descriptors have the same layout without the packet words.
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "qemu/log.h"
#include "hw/dma/ti-k3-udmap.h"
#include "hw/dma/ti-k3-tr.h"
#include "trace.h"

#define ADDR_MASK               ((1ULL << 48) - 1)

#define DESC_TYPE_TR            3
#define TR_TYPE15               15
#define TR15_SIZE               64
#define CSF_SA_INDIRECT         (1U << 0)
#define CSF_DA_INDIRECT         (1U << 1)
#define CSF_EOL_ICNT0           (1U << 4)   /* ti-cppi5.h CPPI5_TR_CSF_EOL_ICNT0 */
#define I2234_ICNT0_MIN         64
#define I2320_TCM_WINDOW        0x20000     /* ATCM, BTCM at +0x10000 */

/* TR response status: type 3:0, info 7:4 (ti-cppi5.h's enums). */
#define RESP_NONE               0x00
/*
 * TRANSFER_ERR (TRM 10.1.2.4.1.1.1): STATUS_INFO bit 3 read (1) or write
 * (0), 2:0 the CBA status. Its codes are not listed in the DMA chapter;
 * the VBUSM RSTATUS/WSTATUS tables (6-170, 6-171: 1 addressing, 2
 * protection, 4 data error) are taken for them (our reading). The device's
 * mem_rw sets e->mem_cba_status on a failure (1 if it does not).
 */
/* HW-VERIFY(dma): a block-copy TR whose memory access fails is answered TRANSFER_ERR with STATUS_INFO bits 2:0 = 1 when no target decodes the address and 4 when the target answers with an error (response byte 91h or 94h for the read side, 11h or 14h for the write side); TI: TRM 10.1.2.4.1.1.1 gives STATUS_INFO as bit 3 read/write and bits 2:0 the CBA status without listing the codes; the VBUSM RSTATUS/WSTATUS codes of Tables 6-170/6-171 (1 addressing, 2 protection, 4 data error) are taken for them; check: on a type 12 block-copy tchan (the one Linux dmatest uses, or a bare-metal test after TISCI RM_UDMAP_TX_CH_CFG 0x1205) push a TR descriptor with one type 15 TR whose source address lies in a reserved hole of TRM Table 2-1, wait for the descriptor on the completion ring and read the 4-byte response word behind the TR record: bits 7:0 = 91h means the model is right */
#define RESP_TRANSFER(rd, cba)  (((rd) ? 0x80 : 0) | (((cba) & 7) << 4) | 1)
#define RESP_TRANSFER_RD        RESP_TRANSFER(true, e->mem_cba_status)
#define RESP_TRANSFER_WR        RESP_TRANSFER(false, e->mem_cba_status)
#define RESP_ABORTED            0x02    /* ABORTED_ERR: PSI-L drop */
#define RESP_SUBMISSION_ICNT0   0x03    /* SUBMISSION_ERR, ICNT0 was 0 */
#define RESP_UNSUP_TR_TYPE      0x04    /* UNSUPPORTED_ERR, TR_TYPE */
#define RESP_UNSUP_CFG          0x34    /* UNSUPPORTED_ERR, CFG_SPECIFIC */
/* Table 10-87/10-90: transfer exception (5), short (0) or long (1) packet */
#define RESP_EXC_SHORT          0x05
#define RESP_EXC_LONG           0x15
/* Table 10-90: short (2) or long (3) line, an EOL early or late */
#define RESP_EXC_SHORT_LINE     0x25
#define RESP_EXC_LONG_LINE      0x35
#define TR_EOL_ADV(flags)       (((flags) >> 28) & 7)  /* CSF bits 6:4 */
#define RESP_TDOWN_FLUSH        0x06    /* Table 10-87: teardown flush */
#define CSF_SUPR_EVT            (1U << 2)
#define CSF_EOP                 (1U << 7)
#define DESC_TYPE_MONO          2
#define RELOAD_FOREVER          0x1ff

/*
 * Teardown-complete message (TRM §10.1.3.4, §10.1.3.12): bit 31 set for a
 * forced teardown, 0 for a graceful one; channel 13:4; marker 3:0 = 1.
 */
#define TDCM(ch, forced)        (((forced) ? 0x80000000ULL : 0) | \
                                 (((ch) & 0x3ff) << 4) | 1)

/* Host descriptor fields (see the top of this file). */
#define DESC_TYPE_HOST          1
#define HD_INFO0                0
#define HD_INFO1                4
#define HD_INFO2                8
#define HD_INFO3                12
#define HD_NEXT                 16
#define HD_BUF                  24
#define HD_BUFLEN               32
#define HD_OBUFLEN              36
#define HD_OBUF                 40
#define HD_EPIB                 48
#define HD_SIZE                 48
#define INFO0_EPIB              (1U << 29)
#define INFO0_PSLOC             (1U << 28)
#define INFO0_PSWORDS(v)        (((v) >> 22) & 0x3f)
#define INFO0_PKTLEN(v)         ((v) & 0x3fffff)
#define INFO2_RETPOLICY         (1U << 18)
#define BUFLEN_MASK             0x0fffffff
#define RING_NONE               0xffff

/* Budget every TR costs, so a descriptor of failing TRs ends a run too. */
#define TR_MIN_COST             64
#define CHUNK                   4096

static bool is_bcopy(const TIK3UdmapChan *c)
{
    return c->chan_type == TI_K3_UDMAP_CHAN_BCOPY_PBRR ||
           c->chan_type == TI_K3_UDMAP_CHAN_BCOPY_PBVR;
}

/*
 * A packet tchan: type 2 only. Type 3 (single buffer packet) is an Rx type
 * (workbook sheet 209 RCFG_j RX_CHAN_TYPE 3; TCFG_j TX_CHAN_TYPE 3-9
 * RESERVED), so a tchan written with it does nothing.
 */
static bool is_pkt(const TIK3UdmapChan *c)
{
    return c->chan_type == TI_K3_UDMAP_CHAN_PKT_PBRR;
}

/* A packet rchan: type 2, or 3 (single buffer, 10.1.3.16) */
static bool is_rx_pkt(const TIK3UdmapChan *c)
{
    return c->chan_type == TI_K3_UDMAP_CHAN_PKT_PBRR ||
           c->chan_type == TI_K3_UDMAP_CHAN_PKT_PBRR_SB;
}

/* TR-mode (third-party) rchans, fed TR data by a PDMA (TRM §10.1.2) */
static bool is_tr_rx(const TIK3UdmapChan *c)
{
    return c->chan_type == TI_K3_UDMAP_CHAN_3RDP_PBRR ||
           c->chan_type == TI_K3_UDMAP_CHAN_3RDP_PBVR;
}

/* Pass by value: TRs and responses in the rings themselves (10.1.3.9) */
static bool is_pbv(const TIK3UdmapChan *c)
{
    return c->chan_type == TI_K3_UDMAP_CHAN_BCOPY_PBVR ||
           c->chan_type == TI_K3_UDMAP_CHAN_3RDP_PBVR;
}

/* Channels the engine runs from their TX ring. */
static bool runs_ring(const TIK3UdmapChan *c)
{
    if (c->ext) {
        return is_tr_rx(c);     /* an echan: third-party TRs (10/11) */
    }
    return is_bcopy(c) || is_pkt(c) || is_tr_rx(c);
}

static void chan_evt(TIK3UdmapEngine *e, uint16_t gevt)
{
    if (gevt != TI_K3_EVENT_NONE && e->chan_event) {
        e->chan_event(e->opaque, gevt);
    }
}

/*
 * An error on a channel (TRM Table 10-91, 10.1.3.20.1): the error flag,
 * the error event (TEOES / REOES) and, with PAUSE_ON_ERR, the pause the
 * host has to clear.
 */
static void chan_error(TIK3UdmapEngine *e, TIK3UdmapChan *c)
{
    c->ctl |= TI_K3_UDMAP_CTL_ERROR;
    chan_evt(e, c->err_event);
    if (c->pause_on_err) {
        c->ctl |= TI_K3_UDMAP_CTL_PAUSE;
    }
}

static void counters_reset(TIK3UdmapChan *c)
{
    /* TRM 10.1.3.4 step 5: a teardown resets counters and statistics */
    c->pcnt = c->bcnt = c->sbcnt = 0;
}

/* The rchan index of PSI-L thread @thread, or -1. */
static int32_t rchan_of_thread(TIK3UdmapEngine *e, uint32_t thread)
{
    uint32_t base = e->psil_base | TI_K3_PSIL_DST_THREAD;

    return thread >= base && thread - base < e->num_rchans ?
           (int32_t)(thread - base) : -1;
}

/* The tchan index of PSI-L thread @thread, or -1. */
static int32_t tchan_of_thread(TIK3UdmapEngine *e, uint32_t thread)
{
    return thread >= e->psil_base && thread - e->psil_base < e->num_tchans ?
           (int32_t)(thread - e->psil_base) : -1;
}

static void rx_teardown_request(TIK3UdmapEngine *e, uint32_t ri);
static void rx_teardown_done(TIK3UdmapEngine *e, uint32_t ri,
                             TIK3UdmapChan *r);

static TIK3UdmapChan *chan(TIK3UdmapEngine *e, bool tx, uint32_t ch)
{
    if (tx) {
        if (ch < e->num_tchans) {
            return &e->tchan[ch];
        }
        return ch - e->num_tchans < e->num_echans ?
               &e->echan[ch - e->num_tchans] : NULL;
    }
    return ch < e->num_rchans ? &e->rchan[ch] : NULL;
}

bool ti_k3_udmap_engine_rt_read(TIK3UdmapEngine *e, bool tx, uint32_t ch,
                                uint32_t off, uint32_t *val)
{
    TIK3UdmapChan *c = chan(e, tx, ch);

    *val = 0;
    if (!c) {
        return false;
    }
    switch (off) {
    case TI_K3_UDMAP_RT_CTL:
        /*
         * Erratum i2146 (SPRZ536C): FTDOWN is not readable, it reads 0
         * also while the forced teardown is in flight. The engine keeps
         * the bit internally until the teardown is done.
         */
        /* HW-VERIFY(dma): TX/RX_FORCED_TEARDOWN reads 0 at all times (erratum i2146), also after the teardown; TI: SPRZ536C i2146 "not readable" against the workbook TCHANRT_CTL_j bit 28 "will remain set after a channel teardown is complete" (the independent case udma/tx-teardown-forced follows the workbook); check: write 0xD0000000 to 0x35000000 + ch*0x1000 on an enabled idle channel, read it back after EN clears */
        *val = c->ctl & ~TI_K3_UDMAP_CTL_FTDOWN;
        return true;
    case TI_K3_UDMAP_RT_SWTRIG:
        *val = 0;               /* TRIGGER is NA/W */
        return true;
    case TI_K3_UDMAP_RT_PCNT:
        *val = c->pcnt;
        return true;
    case TI_K3_UDMAP_RT_BCNT:
        *val = c->bcnt;
        return true;
    case TI_K3_UDMAP_RT_SBCNT:
        *val = c->sbcnt;
        return true;
    }
    if (off >= TI_K3_UDMAP_RT_PEER(0) &&
        off < TI_K3_UDMAP_RT_PEER(TI_K3_UDMAP_RT_PEER_NUM) && !(off & 3)) {
        *val = c->peer[(off - TI_K3_UDMAP_RT_PEER(0)) / 4];
        return true;
    }
    return false;
}

static void ctl_write(TIK3UdmapEngine *e, bool tx, uint32_t ch,
                      TIK3UdmapChan *c, uint32_t val)
{
    uint32_t old = c->ctl;
    uint32_t err = old & TI_K3_UDMAP_CTL_ERROR;

    /*
     * ERROR (bit 0) is access R in both CTL registers (workbook sheet 209
     * TCHANRT_CTL_j / RCHANRT_CTL_j): a write never sets it. TX_ERROR clears
     * on a written 0; RX_ERROR clears when the channel is turned off and
     * on again, taken here as the EN 0 -> 1 edge.
     */
    /* HW-VERIFY(dma): RX_ERROR clears on the write that sets RX_ENABLE again after it was 0 (not on the write that clears it), and a 1 written to bit 0 of either CTL register is ignored; TI: workbook sheet 209 RCHANRT_CTL_j bit 0 clears on disabling and re-enabling the channel, TCHANRT_CTL_j bit 0 on a written 0, both access R; check: provoke an Rx error (e.g. a flow with no free descriptor and error handling 0), write 0 to 0x34000000 + ch*0x1000 and read bit 0 (still 1 expected), write 80000000h and read again (0 expected); on an idle tchan with ERROR 0 write 80000001h to 0x35000000 + ch*0x1000 and read bit 0 (0 expected) */
    if (tx) {
        if (!(val & TI_K3_UDMAP_CTL_ERROR)) {
            err = 0;
        }
    } else if (!(old & TI_K3_UDMAP_CTL_EN) && (val & TI_K3_UDMAP_CTL_EN)) {
        err = 0;
    }
    val &= TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_TDOWN |
           TI_K3_UDMAP_CTL_PAUSE | TI_K3_UDMAP_CTL_FTDOWN;
    val |= err;
    c->ctl = val;
    trace_ti_k3_udmap_ctl(tx ? "tchan" : "rchan", ch, val);
    if (!(val & TI_K3_UDMAP_CTL_EN)) {
        /* HW-VERIFY(dma): writing TCHANRT_CTL with EN = 0 (no teardown) while a descriptor is being transferred drops that descriptor: it is neither finished nor returned to any ring, and the channel is idle at once; TI: not established in this pass (the model's header calls it a choice; TRM 10.1.3.4 describes only teardown as the way to stop a running channel); check: start a block copy of several megabytes on a type 12 tchan, write 0 to 0x35000000 + ch*0x1000 before it ends, then read the completion ring's RINGRT_OCC (0x3C000018 + ring*0x1000) and the destination buffer: occupancy 0 and a partly written buffer mean the model is right */
        if (c->busy) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "ti-k3-udmap: tchan %u disabled with descriptor "
                          "0x%" PRIx64 " in flight, dropped\n", ch, c->desc);
            c->busy = false;
        }
        c->blocked = false;
        c->starved = false;
        c->starve_until = 0;
        c->trig_wait = false;
        c->pbv = false;
        c->rx_in_pkt = false;
        /* an echan's TR at the UTC: its late response is dropped */
        c->utc_wait = c->utc_resp = false;
        return;
    }
    if (!tx) {
        /*
         * The host's own RX_TEARDOWN (TRM §10.1.3.12: as a fallback the
         * host may set RX_TEARDOWN itself): nothing is pending in the
         * model's ingress, it completes at once. RX_TEARDOWN then reads 1
         * (workbook sheet 208 RCHANRT_CTL_j bit 30: set once the teardown
         * has completed), EN clear (TRM 10.1.3.4).
         */
        /* HW-VERIFY(dma): a host write of RCHANRT_CTL with RX_TEARDOWN (bit 30) on an enabled Rx channel completes within the write: the next read shows EN = 0 and RX_TEARDOWN = 1; TI: TRM 10.1.3.12 lets the host write RX_TEARDOWN directly and 10.2.3.2.2.5 says the UDMA waits for packets held in the Rx per-channel FIFO and then de-asserts EN; workbook RCHANRT_CTL_j bit 30 is set once the teardown has completed; the time this takes on an idle channel is not said; check: on an enabled idle rchan (no packet arriving) write C0000000h to 0x34000000 + ch*0x1000 and read it back in the next access: 40000000h means the model is right; 80000000h or C0000000h for some time means software must poll */
        if (val & (TI_K3_UDMAP_CTL_TDOWN | TI_K3_UDMAP_CTL_FTDOWN)) {
            /* the teardown record goes to the RCQ (10.1.3.12 step 5) */
            rx_teardown_done(e, ch, c);
            return;
        }
        /* Enabled or un-paused: a peer that was refused may send again. */
        if ((!(old & TI_K3_UDMAP_CTL_EN) ||
             ((old & TI_K3_UDMAP_CTL_PAUSE) &&
              !(val & TI_K3_UDMAP_CTL_PAUSE))) &&
            (is_rx_pkt(c) || is_tr_rx(c)) && c->paired) {
            c->starved = false;
            c->starve_until = 0;
            c->space_pending = true;
            e->kick(e->opaque);
        }
        return;
    }
    if (val & TI_K3_UDMAP_CTL_FTDOWN) {
        c->trig_wait = false;   /* no more waiting for triggers */
    }
    if (val & (TI_K3_UDMAP_CTL_TDOWN | TI_K3_UDMAP_CTL_FTDOWN) ||
        runs_ring(c)) {
        e->kick(e->opaque);
    }
}

void ti_k3_udmap_engine_trigger(TIK3UdmapEngine *e, bool tx, uint32_t ch,
                                unsigned which)
{
    TIK3UdmapChan *c = chan(e, tx, ch);

    if (!c || which > 2) {
        return;
    }
    /* an overflowing counter loses the event, no error (10.1.2.3.4.4) */
    if (c->trig_cnt[which] != UINT32_MAX) {
        c->trig_cnt[which]++;
    }
    if (tx && c->trig_wait) {
        c->trig_wait = false;
        e->kick(e->opaque);
    } else if (!tx && c->trig_wait) {
        /* a split Rx TR waited for it: its peer may send again */
        c->trig_wait = false;
        c->space_pending = true;
        e->kick(e->opaque);
    }
}

bool ti_k3_udmap_engine_rt_write(TIK3UdmapEngine *e, bool tx, uint32_t ch,
                                 uint32_t off, uint32_t val)
{
    TIK3UdmapChan *c = chan(e, tx, ch);

    if (!c) {
        return false;
    }
    switch (off) {
    case TI_K3_UDMAP_RT_CTL:
        ctl_write(e, tx, ch, c, val);
        return true;
    case TI_K3_UDMAP_RT_SWTRIG:
        /*
         * TRIGGER (bit 0, NA/W): "the trigger event" of the channel. Which
         * of the three trigger sources it is the TRM does not say; it is
         * taken as global trigger 0 (inferred).
         * HW-VERIFY(dma): TCHANRT_SWTRIG.TRIGGER raises the channel's global trigger 0; TI: workbook TCHANRT_SWTRIG_j "will cause the trigger event to be sent to this channel", which of the three trigger sources is not said; check: type 15 TR with TRIGGER0 = 1 (global 0), then with TRIGGER0 = 2 and 3, write 1 to 0x35000008 + ch*0x1000 and see which one runs
         */
        if (val & 1) {
            ti_k3_udmap_engine_trigger(e, tx, ch, 0);
        }
        return true;
    /* The counters decrement by the value written (TRM, Linux alike). */
    case TI_K3_UDMAP_RT_PCNT:
        c->pcnt -= val;
        return true;
    case TI_K3_UDMAP_RT_BCNT:
        c->bcnt -= val;
        return true;
    case TI_K3_UDMAP_RT_SBCNT:
        c->sbcnt -= val;
        return true;
    }
    if (off >= TI_K3_UDMAP_RT_PEER(0) &&
        off < TI_K3_UDMAP_RT_PEER(TI_K3_UDMAP_RT_PEER_NUM) && !(off & 3)) {
        c->peer[(off - TI_K3_UDMAP_RT_PEER(0)) / 4] = val;
        /*
         * An rchan's PEER_RT_EN.TEARDOWN goes to the PSI-L source thread
         * (TRM §10.1.3.12; Linux k3_udma_glue_tdown_rx_chn()).
         */
        if (!tx && off == TI_K3_UDMAP_RT_PEER_RT_EN &&
            (val & TI_K3_UDMAP_PEER_RT_EN_TEARDOWN)) {
            rx_teardown_request(e, ch);
        } else if (!tx && off == TI_K3_UDMAP_RT_PEER_RT_EN &&
                   (val & TI_K3_UDMAP_PEER_RT_EN_ENABLE) && is_tr_rx(c) &&
                   c->paired) {
            /* the PDMA's channel enabled (PSI-L): it may serve requests */
            c->space_pending = true;
            e->kick(e->opaque);
        }
        return true;
    }
    return false;
}

void ti_k3_udmap_engine_ring_notify(TIK3UdmapEngine *e, uint32_t ring)
{
    uint32_t ch = ring - e->tx_ring_base;

    if (ring >= e->tx_ring_base && ch < e->num_tchans + e->num_echans) {
        TIK3UdmapChan *c = chan(e, true, ch);

        if ((c->ctl & TI_K3_UDMAP_CTL_EN) && runs_ring(c)) {
            e->kick(e->opaque);
        }
    }
    /* A free descriptor queue a starved rchan waits on. */
    for (uint32_t i = 0; i < e->num_rchans; i++) {
        TIK3UdmapChan *r = &e->rchan[i];

        if (r->starved && r->starved_ring == ring) {
            r->starved = false;
            r->space_pending = true;
            e->kick(e->opaque);
        }
    }
}

static void ring_push(TIK3UdmapEngine *e, TIK3UdmapChan *c, uint32_t ch,
                      uint32_t ring, uint64_t elem)
{
    const char *kind = c >= e->rchan && c < e->rchan + e->num_rchans ?
                       "rchan" : "tchan";

    if (!e->ringacc || !ti_k3_ringacc_hw_push(e->ringacc, ring, elem)) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-k3-udmap: %s %u: push of 0x%" PRIx64 " to ring "
                      "%u failed (no ring, unconfigured or full), dropped\n",
                      kind, ch, elem, ring);
        c->ctl |= TI_K3_UDMAP_CTL_ERROR;
        return;
    }
    trace_ti_k3_udmap_push(kind, ch, ring, elem);
}

static bool tx_deliver(TIK3UdmapEngine *e, uint32_t ch, TIK3UdmapChan *c,
                       const TIK3PsilPacket *pkt);

/*
 * TRM §10.1.3.4: a packet tchan sends the teardown packet to its peer,
 * then EN clears (TX_TEARDOWN stays set) and the teardown-complete
 * message goes to the CQ. The
 * peer's PEER_RT_EN.ENABLE clears too (Linux checks it, "TX tdown peer
 * not stopped"). False if the peer refused the teardown packet (graceful
 * teardown only): the channel stays blocked until the peer's kick.
 */
static bool teardown(TIK3UdmapEngine *e, uint32_t ch, TIK3UdmapChan *c)
{
    bool forced = c->ctl & TI_K3_UDMAP_CTL_FTDOWN;

    /*
     * TX_NOTDPKT (TCFG_j bit 8, supr_tdpkt) is read as TI's PDK reads it
     * (supressTdCqPkt, set when the channel has no teardown CQ): the
     * teardown complete message to the TCQ is suppressed, the PSI-L
     * teardown packet still goes. Read as the workbook's words ("the single
     * data phase teardown packet") PDK's udma_unit case 13690 times out:
     * the peer is never told of the teardown (measured 2026-11-30).
     */
    /* HW-VERIFY(dma): TX_NOTDPKT = 1 suppresses the teardown complete message (TDCM) to the TCQ and the PSI-L teardown packet to the peer still goes; TI: two readings: workbook sheet 209 TCHAN_TCFG_j bit 8 "suppress sending the single data phase teardown packet" and TRM 10.2.3.2.2.4, which names the teardown packet (PSI-L) and the teardown completion record (Tx default queue) apart, point at the PSI-L packet; PDK names the field supressTdCqPkt and sets it exactly when it gives no TCQ (udma_ch.c Udma_chConfigTx "TD CQ not used", txcq_qnum 0xFFFF) and then waits for the peer to stop, which needs the packet; the model follows PDK (the other reading fails PDK's udma_unit case 13690); check: TISCI RM_UDMAP_TX_CH_CFG of a packet tchan with tx_supr_tdpkt = 1 and a real TCQ, pair it with a PSI-L peer, enable both, write C0000000h to 0x35000000 + ch*0x1000, then pop the TCQ and read the peer's RT enable through PEER8 (0x35000220 + ch*0x1000): no TDCM and the peer disabled means the model is right */
    if ((is_pkt(c) || is_tr_rx(c)) && c->paired) {
        TIK3PsilPacket td = {
            .teardown = true,
            .flow_id = TI_K3_PSIL_FLOW_NONE,
        };

        /* TX_TDTYPE 1: still waiting for the peer's completion message */
        if (c->tdown_peer == 1 && !forced) {
            return false;
        }
        if (!c->tdown_peer) {
            if (!tx_deliver(e, ch, c, &td) && !forced) {
                c->blocked = true;
                return false;
            }
            /*
             * TCHAN_TCFG_j TX_TDTYPE (bit 9) = 1: "wait until remote peer
             * sends back a completion message"; 0: "return immediately
             * once all traffic is complete in UDMAP". The completion
             * waits for ti_k3_udmap_psil_tdown_done() from a peer that
             * sends one (its tdown_ack op); a forced teardown waits not.
             */
            /* HW-VERIFY(dma): with TX_TDTYPE = 1 a peer model that sends no teardown completion message of its own (the CPSW, SA2UL, PDMA models and our own Rx channels: no tdown_ack op) counts as having sent it when it takes the teardown packet, so the TCQ record and EN clear come at once; TI: TCHAN_TCFG_j bit 9 says only that the channel waits for the remote PSI-L peer's completion message, not when each peripheral sends it; check: on a board, a main UDMA Tx channel paired with a PDMA thread (Linux sets TX_TDTYPE for PDMA_XY peers), with the PDMA's own channel held (its peripheral not draining), write C0000000h to TCHANRT_CTL at 0x35000000 + ch*0x1000 and read it back: EN still set until the PDMA drains means a later message, which the model lacks for those peers */
            if (c->tdtype && !forced && e->psil_tdown_ack &&
                e->psil_tdown_ack(e->opaque, c->peer_thread)) {
                c->tdown_peer = 1;
                return false;
            }
        }
    }
    c->tdown_peer = 0;
    /*
     * TX_TEARDOWN stays 1 once the teardown has completed (workbook sheet
     * 208 TCHANRT_CTL_j bit 30); EN clears.
     */
    c->ctl &= ~(TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_FTDOWN);
    c->ctl |= TI_K3_UDMAP_CTL_TDOWN;
    c->blocked = false;
    c->trig_wait = false;
    counters_reset(c);
    if (is_pkt(c)) {
        c->peer[8] &= ~(TI_K3_UDMAP_PEER_RT_EN_ENABLE |
                        TI_K3_UDMAP_PEER_RT_EN_TEARDOWN);
    }
    trace_ti_k3_udmap_teardown("tchan", ch, c->cq, c->supr_tdpkt);
    /*
     * No message with supr_tdpkt, nor for a channel configured with no
     * completion queue (TCQ 0xFFFF, PDK's "TD CQ not used"): it has
     * nowhere to go, and that is no error.
     */
    if (!c->supr_tdpkt && c->cq != RING_NONE) {
        ring_push(e, c, ch, c->cq, TDCM(ch, forced));
    }
    return true;
}

/* A descriptor that can't run: back to @ring as it is, ERROR set. */
/* HW-VERIFY(dma): a descriptor popped by a block-copy tchan that is not a TR descriptor (word 0 bits 31:30 not 3), has a TR record size code above 3 or cannot be read is pushed back unexecuted (to its return queue, or the channel's completion queue when the header is unreadable) and TCHANRT_CTL.TX_ERROR (bit 0) is set; TI: TRM 10.1.2.4.1.1.3 Table 10-88 has submission error STATUS_INFO 5 "Bad descriptor type", a TR response code, so a response may be expected; where it would go for a descriptor that has no TR record and whether the descriptor comes back is not said; check: on a type 12 tchan push a pointer to a host packet descriptor (word 0 = 40000040h, word 2 = the completion ring number), then read the completion ring occupancy (RINGRT_OCC 0x3C000018 + ring*0x1000) and TCHANRT_CTL at 0x35000000 + ch*0x1000: the pointer returned and bit 0 set means the model is right; a channel that hangs with the descriptor swallowed means it is not */
static void desc_reject(TIK3UdmapEngine *e, uint32_t ch, TIK3UdmapChan *c,
                        uint64_t ptr, uint32_t ring, const char *why)
{
    qemu_log_mask(LOG_GUEST_ERROR,
                  "ti-k3-udmap: tchan %u: descriptor 0x%" PRIx64 ": %s; "
                  "returned unexecuted\n", ch, ptr, why);
    c->ctl |= TI_K3_UDMAP_CTL_ERROR;
    ring_push(e, c, ch, ring, ptr);
}

static void desc_start(TIK3UdmapEngine *e, uint32_t ch, TIK3UdmapChan *c,
                       uint64_t ptr)
{
    uint8_t hdr[16];
    uint32_t info0, info1, ring, code;

    trace_ti_k3_udmap_pop(ch, e->tx_ring_base + ch, ptr);
    for (uint32_t i = 0; i < e->num_tcm_lint; i++) {
        uint64_t base = e->tcm_lint[i];

        /*
         * Erratum i2320 (SPRZ536C, "Workaround: None"): descriptors and
         * TRs must not be in an R5F's TCM. Works here, with a warning.
         */
        if ((ptr & ADDR_MASK) >= base &&
            (ptr & ADDR_MASK) < base + I2320_TCM_WINDOW) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: tchan %u: "
                          "descriptor 0x%" PRIx64 " in R5F TCM (erratum "
                          "i2320: not supported on silicon; works here)\n",
                          ch, (uint64_t)(ptr & ADDR_MASK));
            break;
        }
    }
    if (!e->mem_rw(e->opaque, ptr & ADDR_MASK, hdr, sizeof(hdr), false,
                   false)) {
        desc_reject(e, ch, c, ptr, c->cq, "header not readable");
        return;
    }
    info0 = ldl_le_p(&hdr[0]);
    info1 = ldl_le_p(&hdr[4]);
    ring = ldl_le_p(&hdr[8]) & 0xffff;
    if (ring == 0xffff) {
        ring = c->cq;
    }
    if (info0 >> 30 != DESC_TYPE_TR) {
        desc_reject(e, ch, c, ptr, ring,
                    "not a TR descriptor (host and monolithic descriptors "
                    "are not modelled)");
        return;
    }
    code = (info1 >> 24) & 7;
    if (code > 3) {
        desc_reject(e, ch, c, ptr, ring, "TR record size code above 3");
        return;
    }
    c->busy = true;
    c->pbv = false;
    c->desc = ptr;
    c->tr_count = (info0 & 0x3fff) + 1;
    c->tr_size = 16 << code;
    /* Table 10-42: reload count 28:20 (0x1ff: forever), reload index 19:14 */
    c->tr_reload = (info0 >> 20) & 0x1ff;
    c->tr_reload_idx = (info0 >> 14) & 0x3f;
    c->tr_idx = 0;
    c->tr_done = 0;
    c->tr_allow[0] = c->tr_allow[1] = 0;
    c->tr_err = 0;
    c->ret_ring = ring;
    trace_ti_k3_udmap_desc(ch, ptr, c->tr_count, c->tr_size, ring);
}

/* The 64-byte TR record and its patterns: include/hw/dma/ti-k3-tr.h */
typedef TIK3TrRecord TR15;

static void tr15_parse(TR15 *t, const uint8_t *b)
{
    ti_k3_tr_parse(t, b);
    ti_k3_tr_zero_counts_as_one(t->icnt);
    ti_k3_tr_zero_counts_as_one(t->dicnt);
}

static uint64_t total(const uint16_t *cnt)
{
    return ti_k3_tr_total(cnt);
}

static uint64_t pattern_addr(uint64_t base, const uint16_t *cnt,
                             const int64_t *dim, uint64_t k, uint64_t *run)
{
    return ti_k3_tr_pattern_addr(base, cnt, dim, k, run);
}

static TIK3PsilStatus rx_tr(TIK3UdmapEngine *e, uint32_t ri,
                            const uint8_t *data, uint32_t len,
                            uint32_t *taken, bool eop, bool eol, bool drop);

/*
 * The line of a split TR's CSF EOL_ADV (Table 10-65): 1-3 ICNT0,
 * ICNT0 x ICNT1, ICNT0 x ICNT1 x ICNT2 bytes, 4 the whole TR; 0 none
 * (Tx: SOL/EOL match SOP/EOP; Rx: EOL ignored), 5-7 reserved (none).
 */
static uint64_t eol_unit(uint32_t flags, const uint16_t *cnt,
                         uint64_t n_total)
{
    unsigned adv = TR_EOL_ADV(flags);

    if (adv >= 1 && adv <= 3) {
        return ti_k3_tr_level_unit(cnt, adv);
    }
    return adv == 4 ? n_total : 0;
}

/* A split TR (types 0-3) as a TR15: include/hw/dma/ti-k3-tr.h */
static void tr_split_parse(TR15 *t, const uint8_t *b)
{
    ti_k3_tr_split_parse(t, b);
}

static uint64_t level_unit(const uint16_t *cnt, unsigned level)
{
    return ti_k3_tr_level_unit(cnt, level);
}

/* the most ICNT decrement events one dropped TR gives at once */
#define DROP_EVENTS_MAX 65536u

/* TR triggers: include/hw/dma/ti-k3-tr.h ti_k3_tr_trig_allowed() */
static uint64_t tr_allowed(const TIK3UdmapChan *c, const TR15 *t,
                           uint64_t n_total)
{
    return ti_k3_tr_trig_allowed(t->flags, c->tr_allow, n_total);
}

static bool tr_take_trigger(TIK3UdmapChan *c, const TR15 *t, uint64_t n_total)
{
    return ti_k3_tr_take_trigger(t->flags, t->icnt, c->tr_done, c->tr_allow,
                                 c->trig_cnt, n_total);
}

/*
 * Hand @n bytes of a split TR's stream to tchan @ch's PSI-L peer; *@taken
 * of them were taken. False: the peer can take no more now (the channel is
 * blocked until its space call).
 */
static bool tx_tr_deliver(TIK3UdmapEngine *e, uint32_t ch, TIK3UdmapChan *c,
                          const uint8_t *buf, uint32_t n, bool eop, bool eol,
                          uint32_t *taken)
{
    int32_t ri;

    *taken = n;
    if (!c->paired) {
        return true;            /* a disabled or unpaired thread drops */
    }
    ri = rchan_of_thread(e, c->peer_thread);
    if (ri >= 0) {
        if (!is_tr_rx(&e->rchan[ri])) {
            return true;
        }
        if (rx_tr(e, ri, buf, n, taken, eop, eol, false) ==
            TI_K3_PSIL_NO_DESC) {
            return false;
        }
        *taken = n;
        return true;
    }
    if (e->psil_receive) {
        TIK3PsilPacket pkt = {
            .data = buf, .len = n, .tr_mode = true, .eop = eop,
            .flow_id = TI_K3_PSIL_FLOW_NONE,
        };

        if (!e->psil_receive(e->opaque, c->peer_thread, &pkt)) {
            *taken = 0;
            return false;
        }
    }
    return true;
}

/* The first error of the current TR: logged, flagged, remembered */
static void tr_error(TIK3UdmapEngine *e, uint32_t ch, TIK3UdmapChan *c,
                     TIK3UdmapChan *side, uint8_t status, const char *what,
                     uint64_t addr)
{
    if (c->tr_err) {
        return;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: tchan %u: TR %u: %s (0x%"
                  PRIx64 ")\n", ch, c->tr_idx, what, addr);
    c->tr_err = status;
    chan_error(e, side);
}

/*
 * An external UTC channel's TR (TRM 10.1.1.7, 10.1.3.21): the whole TR
 * record goes over PSI-L to the UTC channel the echan maps to (GCFG
 * UTC_CTRL), which moves the data and answers with one Transfer Response;
 * the echan waits for it (@blocked, so the scheduler passes it over) and
 * then completes the TR like its own: the response word in the
 * descriptor (or, pass by value, on the completion ring), the descriptor
 * returned after the last. TCHAN_TCREDIT COUNT goes down by one per TR
 * sent and up by one per response; with no credit the echan sends none.
 * The UDMA checks nothing in the TR (type, counts): the UTC answers with
 * its own error codes (10.1.3.22). No UDMA event: the TR's events are
 * the UTC's (10.1.1.8).
 * HW-VERIFY(dma): an external channel sends one TR at a time and the next only after the previous TR's response (TCREDIT COUNT dips by one while a TR is out, whatever the credit), TOES sends no event for it and a forced teardown gives up a TR whose response has not come (response 06h, teardown flush); TI: workbook TCHAN_TCREDIT_j COUNT "will then increment/decrement as TRs are submitted and responses are received", TRM 10.1.3.21 "Transfer Response operations will be returned in an order corresponding to the exact order", how many TRs the UDMA keeps outstanding, the echan's events and a teardown with a TR out are not said; check: echan k of the main UDMA mapped to DRU0 channel k (UTC_CTRL 0x3115001C = 0xC800, DRU0 CHNRT CFG OWNER set and CHRT_CTL ENABLE), TCREDIT 0x30B00004 + (85+k)*0x100 = 4, a descriptor of two type 8 TRs gated by DRU TRIGGER0: read TCREDIT while the first waits (3 means one out, 2 means both sent)
 */
static bool utc_step(TIK3UdmapEngine *e, uint32_t ch, TIK3UdmapChan *c,
                     const uint8_t *rec, uint8_t *status)
{
    int r;

    if (c->utc_wait) {
        if (!c->utc_resp && (c->ctl & TI_K3_UDMAP_CTL_FTDOWN)) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: echan %u: forced "
                          "teardown with a TR at the UTC, its response "
                          "given up\n", ch - e->num_tchans);
            c->utc_resp = true;
            c->utc_status = RESP_TDOWN_FLUSH;
        }
        if (!c->utc_resp) {
            c->blocked = true;          /* the response wakes it */
            return false;
        }
        c->utc_wait = c->utc_resp = false;
        if ((c->credit_count & 7) < 7) {
            c->credit_count++;
        }
        *status = c->utc_status;
        return true;
    }
    if (c->ctl & TI_K3_UDMAP_CTL_FTDOWN) {
        *status = RESP_TDOWN_FLUSH;     /* not sent: flushed */
        return true;
    }
    if (!(c->credit_count & 7)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: echan %u: TCREDIT "
                      "COUNT 0, the TR waits\n", ch - e->num_tchans);
        c->blocked = true;
        return false;
    }
    r = e->utc_send ? e->utc_send(e->opaque, ch - e->num_tchans, rec)
                    : TI_K3_UTC_TR_HELD;
    if (r == TI_K3_UTC_TR_HELD) {
        c->blocked = true;              /* held until the UTC's kick */
        return false;
    }
    if (r != TI_K3_UTC_TR_TAKEN) {
        /*
         * TRM 10.4.3.1.3.2: refused at submission, its Transfer Response
         * comes at once (the credit is back with it)
         */
        *status = r;
        return true;
    }
    c->credit_count--;
    c->utc_wait = true;
    c->utc_resp = false;
    c->blocked = true;
    return false;
}

void ti_k3_udmap_engine_utc_response(TIK3UdmapEngine *e, uint32_t echan,
                                     uint8_t status)
{
    TIK3UdmapChan *c = echan < e->num_echans ? &e->echan[echan] : NULL;

    if (!c || !c->utc_wait || c->utc_resp) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: echan %u: Transfer "
                      "Response 0x%02x with no TR out, dropped\n", echan,
                      status);
        return;
    }
    c->utc_resp = true;
    c->utc_status = status;
    c->blocked = false;
    e->kick(e->opaque);
}

void ti_k3_udmap_engine_utc_kick(TIK3UdmapEngine *e, uint32_t echan)
{
    TIK3UdmapChan *c = echan < e->num_echans ? &e->echan[echan] : NULL;

    if (c && c->blocked && !c->utc_wait) {
        c->blocked = false;
        e->kick(e->opaque);
    }
}

/*
 * Execute the current TR of tchan @ch, up to *@budget bytes. True when
 * the TR is finished and *@status holds its response status. False: the
 * budget ran out, or the TR waits for a trigger (@trig_wait) or for its
 * PSI-L peer (@blocked).
 *
 * Block copy channels take type 15 TRs (both sides in the TR); split
 * (third party) channels types 0-3, whose data goes to the PSI-L peer.
 * Errors as TRM Table 10-91: a null ICNT0 or an unsupported type ends just
 * that TR with no data and no transfer event; a bus error is flagged
 * (TX_ERROR for the read side; for a block copy's write side RX_ERROR of
 * the bonded Rx channel, 10.1.3.20.1.1) and the transfer goes on.
 * TI contradicts itself here: 10.2.3.2.5.2.5 has every Tx error stop the
 * TR and, without PAUSE_ON_ERR, flush the TR record (pass by value) or
 * the whole TR descriptor (pass by reference); Table 10-91 and 10.1.3.10
 * flush "just that TR" for a null ICNT0 or an unsupported type and flush
 * nothing on a bus error. The model follows Table 10-91.
 */
/* HW-VERIFY(dma): a Tx TR error ends only the failing TR, also in a pass by reference descriptor (its later TRs run and get their own responses), a null ICNT0 or unsupported type with no data and no TR event, a bus error with the transfer running to the TR's end and the event out; TI: Table 10-91 and 10.1.3.10.1-3 ("Just that TR", bus errors: data transfer yes, TR flush no, events yes) against 10.2.3.2.5.2.5 (TR processing stops there; PAUSE_ON_ERR 0: a pass by reference channel drops its whole TR descriptor); check: block copy tchan (PAUSE_ON_ERR 0), one TR descriptor of three type 15 TRs, the second with ICNT0 = 0, the third copying 64 bytes: responses 00h, 03h, 00h and the third TR's data copied mean Table 10-91 is right (the model); a third response of flush (or no data) means 10.2.3.2.5.2.5; then the same with the second TR reading an unmapped address: its data after the fault and its TR event seen means Table 10-91 */
static bool tr_step(TIK3UdmapEngine *e, uint32_t ch, TIK3UdmapChan *c,
                    uint64_t *budget, uint8_t *status, uint8_t *cmd_id)
{
    uint8_t rec[TR15_SIZE] = { 0 };
    uint64_t rec_addr = (c->desc & ADDR_MASK) +
                        (uint64_t)c->tr_size * (1 + c->tr_idx);
    bool split = is_tr_rx(c), has_trig, forced;
    TIK3UdmapChan *wside = !split && ch < e->num_rchans ? &e->rchan[ch] : c;
    /*
     * A block copy channel's TR events go out through its bonded rchan's
     * OES (RCHAN_ROES), a split TR's through TCHAN_TOES.
     * HW-VERIFY(dma): a block copy channel's TR events go out through RCHAN_ROES_j of the bonded rchan, its TCHAN_TOES_j sends none; TI: 10.2.3.2.5.1.2 "mapped ... by the TCHAN UDMA_TOES_j or RCHAN UDMA_ROES_j", which one for a block copy is not said; PDK udma_soc.c blkCopyTrIrqOffset = TISCI_UDMAP0_RX_OES_IRQ_SRC_IDX_START (udma_ch.c Udma_chSetChaining); check: block copy channel 10, ROES (0x30c00a20) = an INTA event, TOES (0x30b00a20) = 0xffff, one TR without SUPR_EVT, see the VINT bit; then swap the two and see none
     */
    uint16_t tr_event = wside != c ? wside->event : c->event;
    uint8_t buf[CHUNK];
    uint64_t n_total, eunit;
    uint32_t csf, evsz;
    TR15 t;

    e->mem_cba_status = 1;
    *cmd_id = 0;
    if (c->pbv) {
        memcpy(rec, c->pbv_tr, sizeof(rec));
    } else if (!e->mem_rw(e->opaque, rec_addr, rec,
                          MIN(c->tr_size, TR15_SIZE), false, false)) {
        tr_error(e, ch, c, c, RESP_TRANSFER_RD, "TR record not readable",
                 rec_addr);
        *status = c->tr_err;
        return true;
    }
    *cmd_id = (ldl_le_p(rec) >> 16) & 0xff;
    if (c->ext) {
        return utc_step(e, ch, c, rec, status);
    }
    /*
     * The TR types are those UDMAP_CAP0 gives (workbook reset B800Fh:
     * TYPE0-3 and TYPE15); TYPE4 reads 0 and CAP1 (reset 0) gives no
     * FMTFLAGS feature (AMODE, ELTYPE, DFMT, SECTR maxima 0), so a type 4
     * TR is answered UNSUPPORTED_ERR TR_TYPE as any other type the
     * channel does not take.
     */
    /* HW-VERIFY(dma): a type 4 TR (4D with FMTFLAGS, Table 10-57) on a split TR channel is answered UNSUPPORTED_ERR TR_TYPE (response 04h) and moves no data, as UDMAP_CAP0 TYPE4 = 0 says; TI: 10.2.3.1.1 lists "Type 0-4, and Type 15" TRs, while the workbook's CAP0 (reset B800Fh, bit 4 TYPE4 = 0) and CAP1 (reset 0h: no AMODE, ELTYPE, DFMT or SECTR) say the UDMA has no type 4 and no FMTFLAGS feature; check: read 0x31150020/24 (CAP0/CAP1) on a board, then a split Tx channel (TX_CHAN_TYPE 10) paired to an Rx TR channel with one type 4 TR (FMTFLAGS 0): response word 04h and no data at the Rx side means the model is right; data moved as a type 3 TR means type 4 is supported with CAP1's zero features */
    if (split ? (rec[0] & 0xf) > 3 : (rec[0] & 0xf) != TR_TYPE15) {
        tr_error(e, ch, c, c, RESP_UNSUP_TR_TYPE, split ?
                 "a split channel takes TR types 0-3" :
                 "block copy takes only type 15", rec[0] & 0xf);
        *status = c->tr_err;
        return true;
    }
    if (split) {
        tr_split_parse(&t, rec);
    } else {
        tr15_parse(&t, rec);
    }
    csf = t.flags >> 24;
    evsz = (t.flags >> 6) & 3;
    if (!split && c->tr_size < TR15_SIZE) {
        tr_error(e, ch, c, c, RESP_UNSUP_CFG,
                 "type 15 TR in a record under 64 bytes", c->tr_size);
        *status = c->tr_err;
        return true;
    }
    /* HW-VERIFY(dma): a type 15 TR with DICNT0 = 0 and ICNT0 not 0 is answered SUBMISSION_ERR "ICNT0 was 0" (response 03h) like a zero ICNT0, and one whose source and destination byte totals differ is answered UNSUPPORTED_ERR CONFIGURATION SPECIFIC (response 34h), both without copying a byte; TI: TRM 10.1.2.4.1.1 Tables 10-88 and 10-89 list "ICNT0 was 0" and the unsupported-feature codes but name neither case (the text says only that the two totals must be equal); check: block-copy tchan as for Linux dmatest, one type 15 TR with ICNT0 = 64 and DICNT0 = 0, then one with ICNT0 = 64 and DICNT0 = 32 (the other counts 1): read each TR's response word behind the TR record and the destination buffer: 03h and 34h with the buffer untouched mean the model is right */
    n_total = total(t.icnt);
    if (!n_total || (!split && !t.dicnt[0])) {
        tr_error(e, ch, c, c, RESP_SUBMISSION_ICNT0, "ICNT0 (or DICNT0) "
                 "is 0", 0);
        *status = c->tr_err;
        return true;
    }
    if (!split && n_total != total(t.dicnt)) {
        tr_error(e, ch, c, c, RESP_UNSUP_CFG, "source and destination byte "
                 "counts differ", n_total);
        *status = c->tr_err;
        return true;
    }
    /* Table 10-65 ISA / IDA: the TR's address points at the real one */
    if (csf & CSF_SA_INDIRECT) {
        uint8_t p[8];

        if (!e->mem_rw(e->opaque, t.addr & ADDR_MASK, p, 8, false, true)) {
            tr_error(e, ch, c, c, RESP_TRANSFER_RD,
                     "indirect source address not readable", t.addr);
            *status = c->tr_err;
            return true;
        }
        t.addr = ldq_le_p(p);
    }
    if (!split && (csf & CSF_DA_INDIRECT)) {
        uint8_t p[8];

        if (!e->mem_rw(e->opaque, t.daddr & ADDR_MASK, p, 8, false, true)) {
            tr_error(e, ch, c, c, RESP_TRANSFER_RD,
                     "indirect destination address not readable", t.daddr);
            *status = c->tr_err;
            return true;
        }
        t.daddr = ldq_le_p(p);
    }
    if (c->tr_done == 0 && !split) {
        trace_ti_k3_udmap_tr(ch, c->tr_idx, t.addr, t.daddr, n_total);
        /*
         * Erratum i2234 (SPRZ536C): a type 15 TR with ICNT0 under 64 and
         * without CSF EOL_ICNT0 can hang the channel on silicon. Linux
         * sets EOL_ICNT0 for UDMA (k3-udma.c). Not modelled as a hang (no
         * diagnosis in SIL): the copy completes, with a warning.
         */
        if (t.icnt[0] < I2234_ICNT0_MIN && !(csf & CSF_EOL_ICNT0)) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: tchan %u: TR %u: "
                          "type 15 with ICNT0 %u < 64 and no CSF EOL_ICNT0 "
                          "(erratum i2234: hangs on silicon; completes "
                          "here)\n", ch, c->tr_idx, t.icnt[0]);
        }
    }
    has_trig = (t.flags >> 8) & 0x33;
    forced = c->ctl & TI_K3_UDMAP_CTL_FTDOWN;
    eunit = split ? eol_unit(t.flags, t.icnt, n_total) : 0;
    while (c->tr_done < n_total) {
        uint64_t srun, drun = UINT64_MAX, n, da = 0;
        uint64_t sa = pattern_addr(t.addr, t.icnt, t.dim, c->tr_done, &srun);

        if (has_trig && !forced &&
            c->tr_done >= tr_allowed(c, &t, n_total) &&
            !tr_take_trigger(c, &t, n_total)) {
            c->trig_wait = true;
            return false;
        }
        if (*budget == 0) {
            return false;
        }
        if (!split) {
            da = pattern_addr(t.daddr, t.dicnt, t.ddim, c->tr_done, &drun);
        }
        n = MIN(MIN(srun, drun), MIN(n_total - c->tr_done, *budget));
        n = MIN(n, CHUNK);
        if (has_trig && !forced) {
            n = MIN(n, tr_allowed(c, &t, n_total) - c->tr_done);
        }
        if (split && eunit) {
            n = MIN(n, eunit - c->tr_done % eunit);   /* one line a chunk */
        }
        e->mem_cba_status = 1;
        if (!e->mem_rw(e->opaque, sa, buf, n, false, true)) {
            /* the transfer goes on with what came back (10.1.3.10.3) */
            memset(buf, 0, n);
            tr_error(e, ch, c, c, RESP_TRANSFER_RD, "bus error reading", sa);
        }
        if (split) {
            /*
             * EOP with the last data of the descriptor's last TR also when
             * no TR has CSF EOP set: TRM 10.1.3.20, note (4) of the receive
             * error table: "EOP on TR is true for all PBV TRs, the final TR
             * in a PBR, or if the user specified EOP in the TR flags" (the
             * test-writer's ruling of 2026-11-29 on udma/split-tr).
             */
            bool last = c->tr_done + n == n_total;
            bool eop = last && ((csf & CSF_EOP) ||
                                (c->tr_idx + 1 == c->tr_count &&
                                 !c->tr_reload));
            /*
             * Table 10-65 EOL on a source split TR: 1-4 put an EOL after
             * each line of ICNT0 ... ICNT0 x ICNT1 x ICNT2 x ICNT3 bytes;
             * 0: the EOL goes with the EOP (nothing apart from it).
             */
            bool eol = eunit && (c->tr_done + n) % eunit == 0;
            uint32_t taken = 0;
            bool ok = tx_tr_deliver(e, ch, c, buf, n, eop, eol, &taken);

            c->tr_done += taken;
            c->bcnt += taken;
            c->sbcnt += taken;
            *budget -= MIN(*budget, taken);
            if (!ok) {
                c->blocked = true;
                trace_ti_k3_udmap_pkt_blocked(ch, c->peer_thread);
                return false;
            }
            n = taken;
        } else {
            e->mem_cba_status = 1;
            /* HW-VERIFY(dma): a block copy's write bus error sets RX_ERROR of the Rx channel with the Tx channel's number and the TR's response carries transfer error 1 with the CBA status though the TR ran to its end; TI: 10.1.3.20.1.1 and Table 10-91 (flag set, data transfer yes), the bonded channel and the response status are not said; check: type 15 TR writing to an unmapped address, read 0x34000000 + ch*0x1000 bit 0 and the TR response word */
            if (!e->mem_rw(e->opaque, da, buf, n, true, true)) {
                tr_error(e, ch, c, wside, RESP_TRANSFER_WR,
                         "bus error writing", da);
            }
            c->tr_done += n;
            c->bcnt += n;
            /* HW-VERIFY(dma): TCHANRT_SBCNT and TCHANRT_BCNT advance together when a chunk of a block copy has been written: SBCNT is never seen ahead of BCNT; TI: workbook sheet 209 BCNT "Current completed payload byte count", SBCNT "Current started byte count", both decremented by the value written; how far started runs ahead of completed is not said; check: start a block copy of several megabytes (Linux dmatest with a large test_buf_size), halt the SoC by JTAG in mid-transfer (or poll from a second core) and read 0x35000410 + ch*0x1000 (SBCNT) and 0x35000408 + ch*0x1000 (BCNT): equal values at every sample mean the model is right; SBCNT larger means a driver can see bytes in flight that the model never shows */
            c->sbcnt += n;
            *budget -= n;
        }
        /* Table 10-64: an event at each ICNT1/2/3 decrement */
        if (evsz && n && c->tr_done < n_total && !(csf & CSF_SUPR_EVT) &&
            c->tr_done % level_unit(t.icnt, evsz) == 0) {
            chan_evt(e, tr_event);
        }
    }
    /* the completion event, or the last decrement's (bus errors: yes) */
    if (!(csf & CSF_SUPR_EVT)) {
        chan_evt(e, tr_event);
    }
    *status = c->tr_err;
    return true;
}

/* Run tchan @ch's descriptor; false if it could not finish now. */
static bool desc_run(TIK3UdmapEngine *e, uint32_t ch, TIK3UdmapChan *c,
                     uint64_t *budget)
{
    while (c->tr_idx < c->tr_count) {
        uint8_t status = RESP_NONE, cmd_id = 0, resp[4];
        uint64_t resp_addr;

        if (*budget == 0) {
            return false;
        }
        if (c->ctl & TI_K3_UDMAP_CTL_PAUSE) {
            return false;       /* paused on an error: the host resumes */
        }
        if (e->tx_clkstop && c->tr_done == 0) {
            return false;       /* clock stop: at a TR boundary */
        }
        if (!tr_step(e, ch, c, budget, &status, &cmd_id)) {
            return false;
        }
        *budget -= MIN(*budget, TR_MIN_COST);
        resp[0] = status;
        resp[1] = 0;
        resp[2] = cmd_id;
        resp[3] = 0;
        trace_ti_k3_udmap_tr_done(ch, c->tr_idx, status);
        if (c->pbv) {
            /* Direct TR: the response to the completion ring (10.1.3.9) */
            if (!e->ringacc ||
                !ti_k3_ringacc_hw_push_buf(e->ringacc, c->cq, resp,
                                           sizeof(resp))) {
                qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: tchan %u: TR "
                              "response to ring %u failed, dropped\n", ch,
                              c->cq);
                c->ctl |= TI_K3_UDMAP_CTL_ERROR;
            }
        } else {
            resp_addr = (c->desc & ADDR_MASK) +
                        (uint64_t)c->tr_size * (1 + c->tr_count) +
                        4ULL * c->tr_idx;
            if (!e->mem_rw(e->opaque, resp_addr, resp, sizeof(resp), true,
                           false)) {
                qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: tchan %u: TR "
                              "%u response at 0x%" PRIx64 " not writable\n",
                              ch, c->tr_idx, resp_addr);
            }
        }
        c->tr_idx++;
        c->tr_done = 0;
        c->tr_allow[0] = c->tr_allow[1] = 0;
        c->tr_err = 0;
        /*
         * Table 10-42: after the last TR the descriptor starts again at
         * its reload index while its reload count lasts (0x1ff: until a
         * teardown).
         */
        if (c->tr_idx == c->tr_count && !c->pbv && c->tr_reload &&
            !(c->ctl & (TI_K3_UDMAP_CTL_TDOWN | TI_K3_UDMAP_CTL_FTDOWN))) {
            if (c->tr_reload != RELOAD_FOREVER) {
                c->tr_reload--;
            }
            c->tr_idx = MIN(c->tr_reload_idx, c->tr_count - 1);
        }
    }
    /* HW-VERIFY(dma): PCNT counts each direct (pass by value) TR as one packet; TI: workbook TCHANRT_PCNT "completed packet count", direct TRs not named; check: one type 13 TR, read 0x35000400 + ch*0x1000 */
    c->busy = false;
    c->pcnt++;
    if (c->pbv) {
        c->pbv = false;
    } else {
        ring_push(e, c, ch, c->ret_ring, c->desc);
    }
    return true;
}

/* Packet mode: TX (TRM §10.1.3.6) */

static bool rd(TIK3UdmapEngine *e, uint64_t a, void *buf, uint64_t len)
{
    return e->mem_rw(e->opaque, a & ADDR_MASK, buf, len, false, false);
}

static bool wr(TIK3UdmapEngine *e, uint64_t a, const void *buf, uint64_t len)
{
    return e->mem_rw(e->opaque, a & ADDR_MASK, (void *)buf, len, true,
                     false);
}

static TIK3PsilStatus rx_packet(TIK3UdmapEngine *e, uint32_t ri,
                                const TIK3PsilPacket *pkt);

/*
 * Hand @pkt to tchan @ch's PSI-L peer: an endpoint's destination thread,
 * or one of this UDMAP's rchans (the loopback of a tchan paired with an
 * own rchan). True if it was taken or dropped, false if the peer cannot
 * take it now.
 */
static bool tx_deliver(TIK3UdmapEngine *e, uint32_t ch, TIK3UdmapChan *c,
                       const TIK3PsilPacket *pkt)
{
    int32_t ri;

    if (!c->paired) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: tchan %u: packet "
                      "channel not paired on PSI-L, packet dropped\n", ch);
        return true;
    }
    trace_ti_k3_udmap_pkt_tx(ch, c->peer_thread, pkt->len, pkt->teardown);
    ri = rchan_of_thread(e, c->peer_thread);
    if (ri >= 0) {
        return rx_packet(e, ri, pkt) != TI_K3_PSIL_NO_DESC;
    }
    if (!e->psil_receive) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: tchan %u: no PSI-L "
                      "endpoint at thread 0x%04x, packet dropped\n", ch,
                      c->peer_thread);
        return true;
    }
    return e->psil_receive(e->opaque, c->peer_thread, pkt);
}

/*
 * A host packet descriptor that can't be sent: back to @ring unsent,
 * CTL.ERROR set (as desc_reject() for TR descriptors).
 */
static void pkt_reject(TIK3UdmapEngine *e, uint32_t ch, TIK3UdmapChan *c,
                       uint32_t ring, const char *why)
{
    c->busy = false;
    desc_reject(e, ch, c, c->desc, ring, why);
}

/*
 * Send the host packet tchan @ch holds: read the descriptor, gather its
 * buffers (the packet descriptor's, then the host buffer descriptors
 * linked by next_desc) up to the packet length, offer the packet to the
 * peer and, once taken, return the descriptor to pkt_info2's return queue
 * (0xffff: the CQ), with return policy 1 each buffer descriptor first
 * (Linux's CPSW uses 0). Charges the bytes and
 * TI_K3_UDMAP_DESC_MIN_COST per buffer descriptor read to *@budget.
 */
static void pkt_tx(TIK3UdmapEngine *e, uint32_t ch, TIK3UdmapChan *c,
                   uint64_t *budget)
{
    uint8_t hd[HD_SIZE];
    uint32_t info0, info1, info2, info3, ring, len, psw, done = 0, nbufs = 0;
    uint32_t cap = TI_K3_UDMAP_PKT_BUFS_STEP;
    uint64_t next, key, sum = 0;
    bool mono, all, walk_all;
    /*
     * The buffers walked: address and length; with return policy 1 the
     * buffer descriptors and their return queues. No limit on the chain
     * (TRM 10.2.3.1.1 "unlimited" scatter/gather): the arrays grow.
     */
    g_autofree uint64_t *seg_buf = g_new(uint64_t, cap);
    g_autofree uint32_t *seg_len = g_new(uint32_t, cap);
    g_autofree uint64_t *bd = g_new(uint64_t, cap);
    g_autofree uint16_t *bd_ring = g_new(uint16_t, cap);
    g_autoptr(GHashTable) seen = NULL;
    g_autofree uint8_t *data = NULL;
    TIK3PsilPacket pkt = { 0 };
    uint8_t ext[(TI_K3_PSIL_EPIB_WORDS + TI_K3_PSIL_PSDATA_MAX_WORDS) * 4];
    uint32_t extlen;
    bool psloc;

    if (!rd(e, c->desc, hd, sizeof(hd))) {
        pkt_reject(e, ch, c, c->cq, "host descriptor not readable");
        return;
    }
    info0 = ldl_le_p(&hd[HD_INFO0]);
    info1 = ldl_le_p(&hd[HD_INFO1]);
    info2 = ldl_le_p(&hd[HD_INFO2]);
    info3 = ldl_le_p(&hd[HD_INFO3]);
    ring = info2 & 0xffff;
    if (ring == RING_NONE) {
        ring = c->cq;
    }
    mono = info0 >> 30 == DESC_TYPE_MONO;
    if (info0 >> 30 != DESC_TYPE_HOST && !mono) {
        pkt_reject(e, ch, c, ring, info0 >> 30 == DESC_TYPE_TR ?
                   "TR descriptor on a packet channel" :
                   "descriptor type 0 on a packet channel");
        return;
    }
    psw = INFO0_PSWORDS(info0);
    if (psw > TI_K3_PSIL_PSDATA_MAX_WORDS) {
        pkt_reject(e, ch, c, ring, "more than 32 psdata words");
        return;
    }
    /*
     * Word 0 bit 28 (Table 10-3): the PS words sit at the start of the SOP
     * buffer, "immediately prior to the data"; the buffer pointer points
     * at them and the buffer length counts the data only (Tables 10-9,
     * 10-11).  A monolithic descriptor keeps them in the descriptor.
     */
    psloc = !mono && (info0 & INFO0_PSLOC) && psw;
    len = INFO0_PKTLEN(info0);
    extlen = ((info0 & INFO0_EPIB) ? 16 : 0) + (psloc ? 0 : 4 * psw);
    /*
     * The EPIB and the PS words follow the descriptor's fixed words: 48
     * bytes in a host descriptor, 16 in a monolithic one (TRM 10.1.2.2.3,
     * Tables 10-32/10-34), whose data starts at the data offset of word 2
     * (26:18) from the descriptor's start.
     */
    if (extlen && !rd(e, c->desc + (mono ? 16 : HD_EPIB), ext, extlen)) {
        pkt_reject(e, ch, c, ring, "EPIB or psdata not readable");
        return;
    }

    /*
     * Walk the buffers: the packet descriptor's, then the host buffer
     * descriptors linked by next_desc (Table 10-3 word 0 21:0): the
     * packet length truncates the data; 3FFFFFh sends every buffer's
     * length; 0 sends nothing, the port only reclaims the descriptors.
     * With return policy 1 the DMA walks the rest of the chain to the
     * null pointer to return every buffer descriptor (10.1.3.6 step 11).
     */
    all = !mono && len == TI_K3_UDMAP_PKT_LEN_ALL;
    walk_all = all || (!mono && (info2 & INFO2_RETPOLICY));
    if (mono) {
        seg_buf[0] = (c->desc & ADDR_MASK) + ((info2 >> 18) & 0x1ff);
        seg_len[0] = len;
        next = 0;
    } else {
        seg_buf[0] = ldq_le_p(&hd[HD_BUF]);
        seg_len[0] = ldl_le_p(&hd[HD_BUFLEN]) & BUFLEN_MASK;
        next = ldq_le_p(&hd[HD_NEXT]);
        if (psloc) {
            if (!rd(e, seg_buf[0], ext + extlen, 4 * psw)) {
                pkt_reject(e, ch, c, ring, "psdata in the SOP buffer not "
                           "readable");
                return;
            }
            seg_buf[0] += 4 * psw;
        }
    }
    for (;;) {
        sum += seg_len[nbufs];
        nbufs++;
        *budget -= MIN(*budget, TI_K3_UDMAP_DESC_MIN_COST);
        if (!next || (!walk_all && sum >= len)) {
            break;
        }
        if (nbufs == cap) {
            cap *= 2;
            seg_buf = g_renew(uint64_t, seg_buf, cap);
            seg_len = g_renew(uint32_t, seg_len, cap);
            bd = g_renew(uint64_t, bd, cap);
            bd_ring = g_renew(uint16_t, bd_ring, cap);
        }
        /*
         * A chain that comes back to one of its own descriptors never
         * reaches the null pointer: the model's guard, not a TI limit.
         */
        /* HW-VERIFY(dma): a host buffer descriptor chain that links back to a descriptor already walked (with return policy 1 or packet length 3FFFFFh the DMA walks to the null pointer) is returned unsent with CTL.ERROR; TI: 10.2.3.1.1 "unlimited" scatter/gather, a cyclic chain is not mentioned (the hardware would presumably walk it forever and hang the channel); check: tchan, host descriptor with return policy 1 whose buffer descriptor's next pointer is the packet descriptor itself: TCHANRT_CTL bit 0 ERROR set or the channel never completing */
        if (!seen) {
            key = c->desc & ADDR_MASK;
            seen = g_hash_table_new_full(g_int64_hash, g_int64_equal,
                                         g_free, NULL);
            g_hash_table_add(seen, g_memdup2(&key, sizeof(key)));
        }
        key = next & ADDR_MASK;
        if (!g_hash_table_add(seen, g_memdup2(&key, sizeof(key)))) {
            pkt_reject(e, ch, c, ring, "buffer chain links back to itself");
            return;
        }
        if (!rd(e, next, hd, sizeof(hd))) {
            pkt_reject(e, ch, c, ring, "buffer descriptor not readable");
            return;
        }
        bd[nbufs] = next;
        bd_ring[nbufs] = ldl_le_p(&hd[HD_INFO2]) & 0xffff;
        seg_buf[nbufs] = ldq_le_p(&hd[HD_BUF]);
        seg_len[nbufs] = ldl_le_p(&hd[HD_BUFLEN]) & BUFLEN_MASK;
        next = ldq_le_p(&hd[HD_NEXT]);
    }
    if (all) {
        if (sum > TI_K3_UDMAP_PKT_MAX_LEN) {
            /*
             * The model's limit, not TI's: the Rx side drops packets above
             * 4M-1 bytes, the most a received packet length can say.
             */
            qemu_log_mask(LOG_UNIMP, "ti-k3-udmap: tchan %u: packet length "
                          "3FFFFFh over buffers of %" PRIu64 " bytes, more "
                          "than the model sends (4M-1)\n", ch, sum);
            pkt_reject(e, ch, c, ring, "untruncated packet above 4M-1 bytes");
            return;
        }
        len = sum;
    } else if (sum < len) {
        /* TRM: a packet length above the buffers' sum is a host error. */
        pkt_reject(e, ch, c, ring, "packet length above the buffers' sum");
        return;
    }

    /* Gather. */
    data = g_malloc(MAX(len, 1));
    for (uint32_t i = 0; i < nbufs && done < len; i++) {
        uint32_t n = MIN(seg_len[i], len - done);

        if (n && !rd(e, seg_buf[i], data + done, n)) {
            pkt_reject(e, ch, c, ring, "bus error reading a buffer");
            return;
        }
        done += n;
    }
    *budget -= MIN(*budget, len);

    pkt.data = data;
    pkt.len = len;
    if ((info0 & INFO0_EPIB) && !c->filt_einfo) {
        pkt.epib_present = true;
        for (int i = 0; i < TI_K3_PSIL_EPIB_WORDS; i++) {
            pkt.epib[i] = ldl_le_p(&ext[4 * i]);
        }
    }
    if (!c->filt_pswords) {
        uint32_t o = (info0 & INFO0_EPIB) ? 16 : 0;

        pkt.psdata_words = psw;
        for (uint32_t i = 0; i < psw; i++) {
            pkt.psdata[i] = ldl_le_p(&ext[o + 4 * i]);
        }
    }
    pkt.src_tag = info3 >> 16;
    pkt.dst_tag = info3 & 0xffff;
    pkt.flow_id = info1 & 0x3fff;
    pkt.err = info1 >> 28;
    pkt.ps_flags = (info1 >> 24) & 0xf;
    pkt.pkt_id = (info1 >> 14) & 0x3ff;
    pkt.pkt_type = info2 >> 27;
    /*
     * Packet length 0: nothing is sent (Table 10-3 word 0 21:0), only
     * the reclamation below.
     */
    /* HW-VERIFY(dma): a host packet descriptor with packet length 0 sends no packet to the PSI-L peer and leaves PCNT unchanged; its descriptors are returned as for a sent packet; TI: Table 10-3 word 0 bits 21:0: with length 0 nothing is sent and the descriptors and buffers are only returned as word 2 says; whether PCNT counts it is not said; check: on a paired packet tchan read TCHANRT_PCNT (0x35000400 + ch*0x1000), push a host descriptor with word 0 = C0000000h (length 0, one buffer) and read PCNT again and the return ring: PCNT unchanged, the descriptor returned and nothing received by the peer means the model is right */
    if (len && !tx_deliver(e, ch, c, &pkt)) {
        c->blocked = true;
        trace_ti_k3_udmap_pkt_blocked(ch, c->peer_thread);
        return;
    }
    c->busy = false;
    if (len) {
        c->pcnt++;
        c->bcnt += len;
        c->sbcnt += len;
    }
    /*
     * Return policy (Table 10-5, PD word 2 bit 18): 0 returns the packet,
     * still linked, to the packet descriptor's queue; 1 returns each
     * buffer descriptor, in sequence as it is emptied, to the queue in
     * its own word 2 (Table 10-22; 0xffff: the channel's completion
     * queue), then the rest of the chain to the null pointer, and the
     * packet descriptor last (TRM 10.1.3.6 steps 10-12).
     */
    if (!mono && (info2 & INFO2_RETPOLICY)) {
        for (uint32_t i = 1; i < nbufs; i++) {
            ring_push(e, c, ch, bd_ring[i] == RING_NONE ? c->cq : bd_ring[i],
                      bd[i]);
        }
    }
    ring_push(e, c, ch, ring, c->desc);
}

/* Packet mode: RX through a flow (TRM §10.1.3.16, §10.1.3.20.2.1) */

/* One byte of an RX tag by its flow selector (register sheet's RFLOW). */
static uint8_t tag_byte(uint32_t ri, uint8_t sel, uint8_t old, uint8_t val,
                        uint16_t flow, uint16_t tag, bool hi, bool dst)
{
    switch (sel) {
    case 0:
        return old;
    case 1:
        return val;
    case 2:
        return flow & 0xff;
    case 4:
        /*
         * Sheet 210 RFLOW_RFC: src lo and hi: src_tag[7:0]; dest lo and
         * hi: dest_tag[7:0]. TRM §12.2.1 (CPSW TX INFO word 3): SRC_ID
         * goes to bits 23:16 with lo_sel 4 or 31:24 with hi_sel 4.
         */
        return tag & 0xff;
    case 5:
        if (dst) {
            return tag >> 8;
        }
        break;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: rchan %u: reserved tag "
                  "selector %u, tag byte kept\n", ri, sel);
    return old;
}

/* Back to their free queues, in order: what a dropped packet popped. */
static void fdq_return(TIK3UdmapEngine *e, uint32_t ri, TIK3UdmapChan *r,
                       const uint64_t *desc, const uint16_t *ring, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        ring_push(e, r, ri, ring[i], desc[i]);
    }
}

/*
 * The rchan's teardown is done (the source's teardown packet came): EN
 * and the peer's enable clear, RX_TEARDOWN is set, and the
 * teardown-complete message goes to the rchan's CQ unless that is
 * 0xffff (Linux's CPSW sets 0xffff and does not wait for one on the
 * J784S4).
 */
static void rx_teardown_done(TIK3UdmapEngine *e, uint32_t ri,
                             TIK3UdmapChan *r)
{
    bool was_en = r->ctl & TI_K3_UDMAP_CTL_EN;
    bool forced = r->ctl & TI_K3_UDMAP_CTL_FTDOWN;

    /*
     * RX_TEARDOWN "will be set after a channel teardown is complete"
     * (workbook sheet 208 RCHANRT_CTL_j bit 30), for a channel that ran.
     */
    r->ctl &= ~(TI_K3_UDMAP_CTL_EN | TI_K3_UDMAP_CTL_FTDOWN);
    r->ctl |= was_en ? TI_K3_UDMAP_CTL_TDOWN : 0;
    r->peer[8] &= ~(TI_K3_UDMAP_PEER_RT_EN_ENABLE |
                    TI_K3_UDMAP_PEER_RT_EN_TEARDOWN);
    r->starved = r->space_pending = false;
    r->starve_until = 0;
    r->rx_discard = false;
    r->rx_drop = false;
    r->rx_line_end = false;
    r->trig_wait = false;
    r->rx_in_pkt = false;
    if (is_tr_rx(r) && r->busy) {
        /*
         * Teardown flush (TRM 10.1.2.4.1.1.6): a TR descriptor fetched in
         * anticipation of more data goes back to its return queue, its
         * unfinished TRs with status type 6.
         */
        uint8_t resp[4] = { RESP_TDOWN_FLUSH, 0, 0, 0 };

        if (r->pbv) {
            /* a direct TR: its flush response goes to the ring */
            resp[2] = (ldl_le_p(r->pbv_tr) >> 16) & 0xff;
            if (e->ringacc) {
                ti_k3_ringacc_hw_push_buf(e->ringacc, r->ret_ring, resp,
                                          sizeof(resp));
            }
            r->pbv = false;
            r->tr_done = 0;
        } else {
            for (uint32_t i = r->tr_idx; i < r->tr_count; i++) {
                wr(e, (r->desc & ADDR_MASK) +
                   (uint64_t)r->tr_size * (1 + r->tr_count) + 4ULL * i,
                   resp, sizeof(resp));
            }
            ring_push(e, r, ri, r->ret_ring, r->desc);
        }
        r->busy = false;
    }
    counters_reset(r);
    trace_ti_k3_udmap_teardown("rchan", ri, r->cq, 0);
    if (was_en && r->cq != RING_NONE) {
        ring_push(e, r, ri, r->cq, TDCM(ri, forced));
    }
}

static void rx_teardown_request(TIK3UdmapEngine *e, uint32_t ri)
{
    TIK3UdmapChan *r = &e->rchan[ri];

    if (r->paired && tchan_of_thread(e, r->peer_thread) < 0 &&
        e->psil_teardown) {
        /* The endpoint answers with a teardown packet, now or later. */
        e->psil_teardown(e->opaque, r->peer_thread);
        return;
    }
    /*
     * Unpaired, or the peer is one of our tchans (loopback; the tchan
     * goes on): nothing is in flight, done at once.
     */
    rx_teardown_done(e, ri, r);
}

/* The Rx tags of a descriptor's word 3 by the flow's selectors */
static uint32_t rx_tags(uint32_t ri, const TIK3UdmapFlow *f, uint32_t fid,
                        uint32_t info3, const TIK3PsilPacket *pkt)
{
    uint16_t stag, dtag;

    stag = tag_byte(ri, f->src_tag_hi_sel, info3 >> 24, f->src_tag_hi, fid,
                    pkt->src_tag, true, false) << 8 |
           tag_byte(ri, f->src_tag_lo_sel, info3 >> 16, f->src_tag_lo, fid,
                    pkt->src_tag, false, false);
    dtag = tag_byte(ri, f->dest_tag_hi_sel, info3 >> 8, f->dest_tag_hi, fid,
                    pkt->dst_tag, true, true) << 8 |
           tag_byte(ri, f->dest_tag_lo_sel, info3, f->dest_tag_lo, fid,
                    pkt->dst_tag, false, true);
    return (uint32_t)stag << 16 | dtag;
}

/*
 * Receive into a monolithic descriptor (TRM 10.1.3.17, 10.1.2.2.3): one
 * descriptor from FDQ0 holds the four packet words, the EPIB (at 16) and
 * the PS words after it when the flow says they are present, and the
 * data at the flow's SOP offset, which word 2 (26:18) records.
 */
/*
 * GCFG PERF_CTRL TIMEOUT_CNT (workbook sheet 209, TRM 10.2.3.2.4.2): an Rx
 * channel whose flow has error handling 1 and finds its free queue empty
 * waits at least TIMEOUT_CNT clocks before it looks at the queue again;
 * 0, no wait. A push in the meantime is taken when the wait is over. The
 * retry rate comes from one timer all channels share, period TIMEOUT_CNT:
 * the retry is at the first tick of that timer at least TIMEOUT_CNT clocks
 * after the starvation, so the wait is TIMEOUT_CNT up to twice that.
 */
/* HW-VERIFY(dma): the shared starvation timer runs free from the virtual clock's 0 with period TIMEOUT_CNT, and a starved Rx channel retries at its first tick no earlier than TIMEOUT_CNT clocks after the starvation (wait TIMEOUT_CNT to 2 x TIMEOUT_CNT - 1); TI: TRM 10.2.3.2.4.2 says all channels share one timer whose period is TIMEOUT_CNT, the wait is at least TIMEOUT_CNT and typically larger, not precise; the timer's phase and how a channel is matched to its ticks are not said; check: on a board with TIMEOUT_CNT = FFFFh (262 us at 250 MHz), starve two rchans (flows with error handling 1, empty FDQs) about 100 us apart, push one free descriptor to each FDQ at once, and time the two receptions: the same instant (one tick) means the model is right, 100 us apart means per-channel deadlines */
static void starve_wait(TIK3UdmapEngine *e, TIK3UdmapChan *r)
{
    uint64_t p = e->starve_wait_ns;

    r->starve_until = 0;
    if (e->now_ns && e->kick_at && p) {
        uint64_t earliest = e->now_ns(e->opaque) + p;

        r->starve_until = (earliest + p - 1) / p * p;
    }
}

/*
 * Word 1 of a received descriptor (TRM Table 10-4 for the host, 10-33 for
 * the monolithic descriptor; every field "Rx Overwrite: Yes"): error flags
 * 31:28, PS flags 27:24 and packet ID 23:14 from the packet, flow ID 13:0.
 */
/* HW-VERIFY(dma): on reception the UDMAP writes word 1 PS flags (27:24) and packet ID (23:14) from the PSI-L packet: a UDMA tchan passes its descriptor's, so a Tx-to-Rx loopback carries them across, and a peripheral that sets none gives 0 (whatever software left in the free descriptor is overwritten); TI: Table 10-4 marks both fields "Rx Overwrite: Yes" without saying where the value comes from; for the CPSW Figure 12-83 maps CRC_TYPE to the PS flags; check: UDMA Tx-to-Rx loopback (or CPSW Rx with free descriptors whose word 1 is 0FFFC000h) sending a host descriptor with word 1 = 0A557FFFh (PS flags Ah, packet ID 155h, no flow): the received word 1 with bits 27:14 = 0A554000h means the model is right; bits left at all ones mean they are not overwritten */
static uint32_t rx_info1(const TIK3PsilPacket *pkt, uint32_t fid)
{
    return (uint32_t)(pkt->err & 0xf) << 28 |
           (uint32_t)(pkt->ps_flags & 0xf) << 24 |
           (uint32_t)(pkt->pkt_id & 0x3ff) << 14 | fid;
}

static TIK3PsilStatus rx_mono(TIK3UdmapEngine *e, uint32_t ri,
                              TIK3UdmapChan *r, uint32_t fid,
                              TIK3UdmapFlow *f, const TIK3PsilPacket *pkt)
{
    uint32_t q = f->fdq_qnum[0], words, w = 0, info;
    uint8_t hd[16], ext[(TI_K3_PSIL_EPIB_WORDS +
                         TI_K3_PSIL_PSDATA_MAX_WORDS) * 4];
    uint64_t desc;

    if (!e->ringacc || !ti_k3_ringacc_hw_pop(e->ringacc, q, &desc)) {
        if (f->error_handling) {
            r->starved = true;
            r->starved_ring = q;
            starve_wait(e, r);
            trace_ti_k3_udmap_pkt_starved(ri, fid, q, 1);
            return TI_K3_PSIL_NO_DESC;
        }
        r->drops++;
        trace_ti_k3_udmap_pkt_starved(ri, fid, q, 0);
        return TI_K3_PSIL_DROPPED;
    }
    if (!rd(e, desc, hd, sizeof(hd))) {
        chan_error(e, r);
        memset(hd, 0, sizeof(hd));
    }
    if (pkt->len && !wr(e, desc + f->sop_offset, pkt->data, pkt->len)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: rchan %u: bus error "
                      "writing monolithic descriptor 0x%" PRIx64 "\n", ri,
                      desc);
        chan_error(e, r);
    }
    words = f->psinfo_present ? pkt->psdata_words : 0;
    stl_le_p(&hd[HD_INFO0], ((uint32_t)DESC_TYPE_MONO << 30) |
             (f->einfo_present ? INFO0_EPIB : 0) | (words << 22) | pkt->len);
    stl_le_p(&hd[HD_INFO1], rx_info1(pkt, fid));
    info = ldl_le_p(&hd[HD_INFO2]);
    stl_le_p(&hd[HD_INFO2], (info & 0x0003ffff) |
             ((uint32_t)pkt->pkt_type << 27) |
             ((uint32_t)f->sop_offset << 18));
    stl_le_p(&hd[HD_INFO3], rx_tags(ri, f, fid, ldl_le_p(&hd[HD_INFO3]),
                                    pkt));
    if (f->einfo_present) {
        for (int i = 0; i < TI_K3_PSIL_EPIB_WORDS; i++) {
            stl_le_p(&ext[4 * w++], pkt->epib_present ? pkt->epib[i] : 0);
        }
    }
    for (uint32_t i = 0; i < words; i++) {
        stl_le_p(&ext[4 * w++], pkt->psdata[i]);
    }
    if (!wr(e, desc, hd, sizeof(hd)) ||
        (w && !wr(e, desc + 16, ext, 4 * w))) {
        chan_error(e, r);
    }
    r->pcnt++;
    r->bcnt += pkt->len;
    r->sbcnt += pkt->len;
    trace_ti_k3_udmap_pkt_rx(ri, fid, pkt->len, 1, f->dest_qnum,
                             ldl_le_p(&hd[HD_INFO3]) >> 16);
    ring_push(e, r, ri, f->dest_qnum, desc);
    return TI_K3_PSIL_OK;
}

static TIK3PsilStatus rx_packet(TIK3UdmapEngine *e, uint32_t ri,
                                const TIK3PsilPacket *pkt)
{
    TIK3UdmapChan *r = &e->rchan[ri];
    TIK3UdmapFlow *f;
    uint32_t sop_q;
    /* the free descriptors taken: no limit (10.2.3.1.1), grown as needed */
    uint32_t cap = TI_K3_UDMAP_PKT_BUFS_STEP;
    g_autofree uint64_t *desc = g_new(uint64_t, cap);
    g_autofree uint64_t *addr = g_new(uint64_t, cap);
    g_autofree uint32_t *blen = g_new(uint32_t, cap);
    g_autofree uint16_t *ring = g_new(uint16_t, cap);
    uint32_t fid, n = 0, room = 0, off = 0, words, w;
    uint8_t hd[HD_SIZE], ext[(TI_K3_PSIL_EPIB_WORDS +
                              TI_K3_PSIL_PSDATA_MAX_WORDS) * 4];
    uint32_t info2, info3, psb;
    uint16_t stag, dtag;

    if (pkt->teardown) {
        rx_teardown_done(e, ri, r);
        return TI_K3_PSIL_OK;
    }
    if (!(r->ctl & TI_K3_UDMAP_CTL_EN)) {
        return TI_K3_PSIL_NOT_PAIRED;
    }
    if (r->ctl & TI_K3_UDMAP_CTL_PAUSE) {
        /* RX_PAUSE: the packet waits at the source (TRM 10.1.3.5) */
        /* HW-VERIFY(dma): a paused Rx channel holds the sender (no drop), data flows again when RX_PAUSE clears; TI: 10.1.3.5 pause "halts" the channel, what PSI-L does with arriving data is not said; check: loopback Tx to Rx with RCHANRT_CTL = EN|PAUSE, send, clear PAUSE, packet arrives once */
        r->starved = true;
        r->starved_ring = RING_NONE;
        return TI_K3_PSIL_NO_DESC;
    }
    if (e->rx_clkstop) {
        /* Rx clock stop (10.2.3.2.2.7): held at the source, as RX_PAUSE */
        r->starved = true;
        r->starved_ring = RING_NONE;
        return TI_K3_PSIL_NO_DESC;
    }
    if (!is_rx_pkt(r)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: rchan %u: packet for "
                      "a channel of type %u, dropped\n", ri, r->chan_type);
        return TI_K3_PSIL_DROPPED;
    }
    if (pkt->drop) {
        /*
         * The source's drop signal (TRM 10.2.3.2.4.1): latched for the
         * thread until the packet's EOP, which in this model comes with
         * the packet, so the whole packet goes and the next one is
         * received as normal. Its free descriptors are recycled: none
         * stays taken, nothing reaches the host's queues, no
         * notification.
         */
        /* HW-VERIFY(dma): a packet the PSI-L source drops is discarded whole on a packet-mode Rx channel without popping a free descriptor (the same queues as popping and recycling them), RCHANRT PCNT is not counted and no event or completion is given; the packet after it is received normally; TI: 10.2.3.2.4.1 says the descriptors are "flushed and recycled rather than passed to the host" with "no notification to the host", whether recycled descriptors go back to the head or the tail of their free queue and whether PCNT counts the dropped packet is not said; check: CPSW port with a frame the CPSW drops after it has started on PSI-L (an RX error late in the frame), FDQ RINGRT occupancy, the order of the descriptors popped next and RCHANRT_PCNT before and after */
        r->drops++;
        return TI_K3_PSIL_OK;
    }
    /*
     * The Rx flow ID firewall (TRM 10.1.3.15): a packet without an
     * explicit flow (0x3fff, TI's CPPI5 "default flow" value) takes the
     * default flow, the channel number; an explicit one must be the
     * channel number or inside the channel's flow range, else the packet
     * is dropped and trapped (RFLOWFWSTAT, the RFLOWFWOES event).
     */
    /* HW-VERIFY(dma): flow ID 3FFFh in a Tx descriptor means "no explicit flow": the Rx channel's default flow (= channel number); TI: 10.1.3.15: with no flow given, the default flow ID equals the channel number; the value 3FFFh is TI Linux's CPPI5_INFO1_DESC_FLOWID_DEFAULT (ti-cppi5.h); check: UDMA Tx to Rx loopback with PD word 1 flow 0x3fff and RFLOW_RNG excluding it: packet lands on flow = rchan, RFLOWFWSTAT stays 0 */
    fid = pkt->flow_id;
    if (fid == TI_K3_PSIL_FLOW_NONE) {
        fid = ri;
    } else if (fid != ri && !(r->flowid_cnt && fid >= r->flowid_start &&
                              fid - r->flowid_start < r->flowid_cnt)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: rchan %u: flow %u is "
                      "outside the channel's range, packet dropped (flow "
                      "ID firewall)\n", ri, fid);
        if (e->flow_fw) {
            e->flow_fw(e->opaque, fid, ri);
        }
        return TI_K3_PSIL_DROPPED;
    }
    if (fid >= e->num_rflows || pkt->len > TI_K3_UDMAP_PKT_MAX_LEN ||
        pkt->psdata_words > TI_K3_PSIL_PSDATA_MAX_WORDS) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: rchan %u: no flow %u, "
                      "or a packet over the limits, dropped\n", ri, fid);
        return TI_K3_PSIL_DROPPED;
    }
    f = &e->rflow[fid];
    if (f->desc_type == DESC_TYPE_MONO) {
        return rx_mono(e, ri, r, fid, f, pkt);
    }
    if (f->desc_type != 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: rflow %u: reserved "
                      "descriptor type %u, dropped\n", fid, f->desc_type);
        return TI_K3_PSIL_DROPPED;
    }
    /*
     * RFLOW_RFA RX_PS_LOCATION (sheet 210; Table 10-3 word 0 bit 28): the
     * PS words go to the start of the SOP buffer, the data after them;
     * the buffer pointer written points at the PS words, the buffer
     * length counts the data only (Tables 10-9, 10-11).
     */
    words = f->psinfo_present ? pkt->psdata_words : 0;
    psb = f->ps_location ? 4 * words : 0;

    /*
     * Free descriptors: FDQ0 for the first buffer, 1, 2, 3 for the rest.
     * The first buffer's queue by packet size when RFLOW_RFC
     * RX_SIZE_THRESH_EN has bits set (sheet 210 l.890, RFF/RFG/RFH
     * l.909-926): size <= thresh0 << 5 takes FDQ0_SZ0, <= thresh1 << 5
     * SZ1, <= thresh2 << 5 SZ2. Past the last enabled threshold the next
     * size's queue (my reading for the largest packets: SZ3 after
     * thresh2; the sheet's l.890 text is cut).
     */
    /* HW-VERIFY(dma): with RFLOW_RFC RX_SIZE_THRESH_EN bits set, a packet longer than the last enabled threshold takes its first descriptor from the next size queue (FDQ0_SZ1 after threshold 0, SZ2 after threshold 1, SZ3 after threshold 2); TI: workbook sheet 210 RFLOW_RFC RX_SIZE_THRESH_EN and RFLOW_RFF/RFG/RFH give the three thresholds (length <= thresh << 5 selects SZ0, SZ1, SZ2); the sentence for longer packets is cut off in the sheet; check: Rx flow (TISCI RM_UDMAP_FLOW_SIZE_THRESH_CFG 0x1231) with all three thresholds enabled at 64, 128 and 256 bytes and four different free queues, send a 512-byte packet into the channel (CPSW loopback) and see which free queue lost a descriptor (RINGRT_OCC 0x3C000018 + ring*0x1000): the FDQ0_SZ3 queue means the model is right */
    sop_q = f->fdq_qnum[0];
    for (int i = 0; i < 3; i++) {
        if (!(f->size_thresh_en & (1U << i))) {
            continue;
        }
        if (pkt->len <= ((uint32_t)f->size_thresh[i] << 5)) {
            sop_q = i ? f->fdq0_sz_qnum[i - 1] : f->fdq_qnum[0];
            break;
        }
        sop_q = f->fdq0_sz_qnum[i];
    }
    do {
        uint32_t q = n ? f->fdq_qnum[MIN(n, 3)] : sop_q;
        uint32_t skip = n ? 0 : f->sop_offset;
        uint32_t olen;

        if (n == cap) {
            cap *= 2;
            desc = g_renew(uint64_t, desc, cap);
            addr = g_renew(uint64_t, addr, cap);
            blen = g_renew(uint32_t, blen, cap);
            ring = g_renew(uint16_t, ring, cap);
        }
        if (!e->ringacc || !ti_k3_ringacc_hw_pop(e->ringacc, q, &desc[n])) {
            fdq_return(e, ri, r, desc, ring, n);
            if (f->error_handling) {
                r->starved = true;
                r->starved_ring = q;
                starve_wait(e, r);
                trace_ti_k3_udmap_pkt_starved(ri, fid, q, 1);
                return TI_K3_PSIL_NO_DESC;
            }
            r->drops++;
            trace_ti_k3_udmap_pkt_starved(ri, fid, q, 0);
            return TI_K3_PSIL_DROPPED;
        }
        ring[n] = q;
        if (!rd(e, desc[n], hd, sizeof(hd))) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: rflow %u: free "
                          "descriptor 0x%" PRIx64 " not readable, packet "
                          "dropped\n", fid, desc[n]);
            fdq_return(e, ri, r, desc, ring, n + 1);
            return TI_K3_PSIL_DROPPED;
        }
        olen = ldl_le_p(&hd[HD_OBUFLEN]) & BUFLEN_MASK;
        skip = MIN(skip, olen);
        if (!n) {
            /* HW-VERIFY(dma): with RX_PS_LOCATION the PS words take the first 4 x count bytes of the SOP buffer after the SOP offset and the data follows them in the rest of that buffer's original length; TI: Table 10-3 bit 28: the PS words sit in the SOP buffer just ahead of the data, Table 10-11: the buffer length leaves out the PS bytes at the buffer's start; how the SOP offset and the PS words share the buffer is not said; check: Rx flow with RFLOW_RFA bits 29 (PS present) and 25 set and SOP offset 0, a packet with 4 PS words (CPSW Rx, or a UDMA loopback): word 6/7 = the original buffer pointer, the buffer's first 16 bytes the PS words, word 8 the data length */
            skip = MIN(skip + psb, olen);
        }
        addr[n] = ldq_le_p(&hd[HD_OBUF]) + skip;
        blen[n] = MIN(olen - skip, pkt->len - room);
        room += blen[n];
        n++;
    } while (room < pkt->len);

    /* Data, then the buffer descriptors, then the packet descriptor. */
    for (uint32_t i = 0; i < n; i++) {
        if (blen[i] && !wr(e, addr[i], pkt->data + off, blen[i])) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: rchan %u: bus "
                          "error writing buffer 0x%" PRIx64 "\n", ri,
                          addr[i]);
            r->ctl |= TI_K3_UDMAP_CTL_ERROR;
        }
        off += blen[i];
        stq_le_p(&hd[0], i + 1 < n ? desc[i + 1] : 0);
        stq_le_p(&hd[8], addr[i] - (i ? 0 : psb));
        stl_le_p(&hd[16], blen[i]);
        if (!wr(e, desc[i] + HD_NEXT, hd, 20)) {
            r->ctl |= TI_K3_UDMAP_CTL_ERROR;
        }
    }
    if (!rd(e, desc[0], hd, 16)) {
        r->ctl |= TI_K3_UDMAP_CTL_ERROR;
    }
    stl_le_p(&hd[HD_INFO0], (DESC_TYPE_HOST << 30) |
             (f->einfo_present ? INFO0_EPIB : 0) |
             (psb ? INFO0_PSLOC : 0) | (words << 22) | pkt->len);
    /*
     * Word 1 (Table 10-4, every field "Rx Overwrite: Yes"): error flags,
     * PS flags, packet ID from the packet (a UDMA tchan's: its
     * descriptor's), the flow ID the flow taken.
     */
    stl_le_p(&hd[HD_INFO1], rx_info1(pkt, fid));
    info2 = ldl_le_p(&hd[HD_INFO2]);
    info2 = (info2 & 0x07ffffff) | ((uint32_t)pkt->pkt_type << 27);
    stl_le_p(&hd[HD_INFO2], info2);
    info3 = ldl_le_p(&hd[HD_INFO3]);
    stag = tag_byte(ri, f->src_tag_hi_sel, info3 >> 24, f->src_tag_hi, fid,
                    pkt->src_tag, true, false) << 8 |
           tag_byte(ri, f->src_tag_lo_sel, info3 >> 16, f->src_tag_lo, fid,
                    pkt->src_tag, false, false);
    dtag = tag_byte(ri, f->dest_tag_hi_sel, info3 >> 8, f->dest_tag_hi, fid,
                    pkt->dst_tag, true, true) << 8 |
           tag_byte(ri, f->dest_tag_lo_sel, info3, f->dest_tag_lo, fid,
                    pkt->dst_tag, false, true);
    stl_le_p(&hd[HD_INFO3], (uint32_t)stag << 16 | dtag);
    if (!wr(e, desc[0], hd, 16)) {
        r->ctl |= TI_K3_UDMAP_CTL_ERROR;
    }
    w = 0;
    if (f->einfo_present) {
        for (int i = 0; i < TI_K3_PSIL_EPIB_WORDS; i++) {
            stl_le_p(&ext[4 * w++], pkt->epib_present ? pkt->epib[i] : 0);
        }
    }
    for (uint32_t i = 0; i < words; i++) {
        stl_le_p(&ext[4 * w++], pkt->psdata[i]);
    }
    if (psb) {
        /* the PS words before the data in the SOP buffer */
        w -= words;
        if (!wr(e, addr[0] - psb, &ext[4 * w], psb)) {
            r->ctl |= TI_K3_UDMAP_CTL_ERROR;
        }
    }
    if (w && !wr(e, desc[0] + HD_EPIB, ext, 4 * w)) {
        r->ctl |= TI_K3_UDMAP_CTL_ERROR;
    }
    r->pcnt++;
    r->bcnt += pkt->len;
    r->sbcnt += pkt->len;
    trace_ti_k3_udmap_pkt_rx(ri, fid, pkt->len, n, f->dest_qnum, stag);
    ring_push(e, r, ri, f->dest_qnum, desc[0]);
    return TI_K3_PSIL_OK;
}

/*
 * TR-mode RX (TRM SPRUJ52E §10.1.2.4, the TR descriptor and TR records;
 * CPPI 5.0 as in ti-cppi5.h): a type 10/11 rchan paired with a PDMA
 * source thread takes the bytes the PDMA reads from its peripheral (the
 * X-Y static TR's bursts, §10.3.1.2.5.3.1) and places them by the TRs of
 * the descriptor it pops from its flow's FDQ0 (the rchan's default flow,
 * = rchan index; TI's Linux pushes its TR descriptors to the rflow's
 * fd_ring, k3-udma-common.c udma_push_to_ring()). TR types 0-3 (1 to 4
 * dimensions: ICNT0..3, DIM1..3, the destination address). Per TR, at
 * the end its response (status 0) is written after the TRs, as for
 * block copy, and the channel's TR event fires (the global event TISCI
 * RM_IRQ_SET gave the rchan, src 319 index 0x400 + rchan, into the
 * NAVSS INTA) when EVENT_SIZE is 0 (completion), or at each ICNT1/2/3
 * decrement for EVENT_SIZE 1/2/3, unless CSF SUPR_EVT (bit 26). After the
 * last TR the descriptor starts again at its reload index while its
 * reload count (pkt_info0 28:20, 0x1ff forever: Linux's cyclic DMA)
 * lasts, else it goes to pkt_info2's return queue (0xffff: the flow's
 * destination queue) and PCNT counts. BCNT, SBCNT and PEER_BCNT
 * (PEER4, Linux's UDMA_CHAN_RT_PEER_BCNT_REG) count the bytes, so
 * Linux's residue (udma_tx_status) sees no bytes in flight.
 * A PDMA's packet close (Z of its static TR, Table 10-168) comes as @eop
 * of ti_k3_udmap_engine_psil_send_tr(). TR triggers (TRIGGER0/1 and
 * their types, 10.1.2.3.4.4; the Rx channels' slots of Table 10-114,
 * 10.2.3.2.5.1.1) gate the write as on the Tx side (tr_allowed(),
 * tr_take_trigger()): at a point no taken event allows, the rchan takes
 * no more data (the peer holds it: a tchan blocks, a PDMA waits) until
 * the trigger comes (10.2.3.2.5.3: the third-party write unit writes up
 * to "a trigger point"). An rchan of type 3RDP_PBVR (11) takes TR
 * records, not descriptor pointers, from FDQ0 and writes each TR's
 * response to the next element of the flow's destination queue (direct
 * TR, 10.1.3.19). An EOL (a split-TR tchan's CSF EOL_ADV 1-4, a
 * PDMA's STATIC_TR_Z EOL; @eol of rx_tr()) moves the TR on by its own
 * CSF EOL_ADV (Table 10-65, 10.1.3.20.2.4): 1-3 the rest of the line of
 * ICNT0, ICNT0 x ICNT1 or ICNT0 x ICNT1 x ICNT2 bytes is skipped (nothing
 * written there) and the next ICNT1/2/3 iteration takes the next byte; 4
 * ends the TR; 0 ignores it. An EOL before the line is full is a short
 * line (response 25h, Table 10-90), a line full with more data before
 * its EOL a long line (35h): the data goes on into the next line. Not
 * modelled on this side: indirect addressing, TR types above 3. The
 * final TR of a descriptor is EOP on TR (Table 10-92 note 4): a packet
 * going on past it is a long packet.
 */
#define TR_CSF_SUPR_EVT         (1U << 26)      /* CSF bit 2 */
#define TR_CSF_EOP              (1U << 31)      /* CSF bit 7 */

static bool rx_tr_desc_start(TIK3UdmapEngine *e, uint32_t ri,
                             TIK3UdmapChan *r)
{
    TIK3UdmapFlow *f = ri < e->num_rflows ? &e->rflow[ri] : NULL;
    uint32_t q = f ? f->fdq_qnum[0] : RING_NONE;
    uint8_t hdr[16];
    uint32_t info0, info1, ring;
    uint64_t ptr;

    if (f && e->ringacc && is_pbv(r) &&
        ti_k3_ringacc_hw_pop_buf(e->ringacc, q, r->pbv_tr,
                                 sizeof(r->pbv_tr))) {
        /*
         * Direct TR on Rx (TRM 10.1.3.19 steps 1, 4): the TR record is the
         * element of the Rx TR queue, read in one nominal-TR-sized move;
         * no descriptor.  Its response goes to the next entry of the
         * completion queue (step 6).
         * HW-VERIFY(dma): an Rx channel of type 3RDP_PBVR (11) takes its TR records from its default flow's FDQ0 and writes each response (4 bytes, Table 10-85) to the flow's DEST_QNUM; TI: 10.1.3.19 names only "the Rx TR Queue of the desired UDMA channel" and, for the response, "the Transmit Completion Ring" (a copy of 10.1.3.9's text) then "the Rx Completion Queues"; check: rchan of type 11 paired with a split-TR tchan, a 64-byte type 1 TR pushed to the FDQ0 ring, send 64 bytes: the data lands and the dest queue gains one element with status 0
         */
        r->busy = r->pbv = true;
        r->desc = 0;
        r->tr_count = 1;
        r->tr_size = sizeof(r->pbv_tr);
        r->tr_reload = r->tr_reload_idx = 0;
        r->tr_idx = 0;
        r->tr_done = 0;
        r->tr_err = 0;
        r->tr_allow[0] = r->tr_allow[1] = 0;
        r->ret_ring = f->dest_qnum;
        trace_ti_k3_udmap_desc(ri, 0, 1, r->tr_size, r->ret_ring);
        return true;
    }
    if (!f || !e->ringacc || is_pbv(r) ||
        !ti_k3_ringacc_hw_pop(e->ringacc, q, &ptr)) {
        r->starved = true;
        r->starved_ring = q;
        if (f && f->error_handling) {
            starve_wait(e, r);
        } else {
            r->starve_until = 0;
        }
        trace_ti_k3_udmap_pkt_starved(ri, ri, q, 1);
        return false;
    }
    if (!rd(e, ptr, hdr, sizeof(hdr))) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: rchan %u: TR "
                      "descriptor 0x%" PRIx64 " not readable\n", ri, ptr);
        r->ctl |= TI_K3_UDMAP_CTL_ERROR;
        ring_push(e, r, ri, f->dest_qnum, ptr);
        return false;
    }
    info0 = ldl_le_p(&hdr[0]);
    info1 = ldl_le_p(&hdr[4]);
    ring = ldl_le_p(&hdr[8]) & 0xffff;
    if (ring == RING_NONE) {
        ring = f->dest_qnum;
    }
    if (info0 >> 30 != DESC_TYPE_TR || ((info1 >> 24) & 7) > 3) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: rchan %u: descriptor "
                      "0x%" PRIx64 " is no TR descriptor (or its record "
                      "size code is above 3), returned unused\n", ri, ptr);
        r->ctl |= TI_K3_UDMAP_CTL_ERROR;
        ring_push(e, r, ri, ring, ptr);
        return false;
    }
    r->busy = true;
    r->desc = ptr;
    r->tr_count = (info0 & 0x3fff) + 1;
    r->tr_size = 16 << ((info1 >> 24) & 7);
    r->tr_reload = (info0 >> 20) & 0x1ff;
    r->tr_reload_idx = (info0 >> 14) & 0x3f;
    r->tr_idx = 0;
    r->tr_done = 0;
    r->tr_err = 0;
    r->tr_allow[0] = r->tr_allow[1] = 0;
    r->ret_ring = ring;
    trace_ti_k3_udmap_desc(ri, ptr, r->tr_count, r->tr_size, ring);
    return true;
}

static void rx_tr_event(TIK3UdmapEngine *e, uint32_t ri, TIK3UdmapChan *r)
{
    trace_ti_k3_udmap_tr_done(ri, r->tr_idx, 0x100 | (r->event & 0xff));
    if (r->event != TI_K3_EVENT_NONE && e->chan_event) {
        e->chan_event(e->opaque, r->event);
    }
}

/* The TR at @rec, as dimensions; false: a type this path doesn't take */
static bool rx_tr_parse(const uint8_t *rec, uint32_t *flags, uint16_t *cnt,
                        int64_t *dim, uint64_t *addr)
{
    unsigned type;

    *flags = ldl_le_p(rec);
    type = *flags & 0xf;
    cnt[0] = lduw_le_p(rec + 4);
    cnt[1] = type >= 1 ? lduw_le_p(rec + 6) : 1;
    cnt[2] = type >= 2 ? lduw_le_p(rec + 20) : 1;
    cnt[3] = type >= 3 ? lduw_le_p(rec + 22) : 1;
    *addr = ldq_le_p(rec + 8);
    dim[0] = 0;
    dim[1] = type >= 1 ? (int32_t)ldl_le_p(rec + 16) : 0;
    dim[2] = type >= 2 ? (int32_t)ldl_le_p(rec + 24) : 0;
    dim[3] = type >= 3 ? (int32_t)ldl_le_p(rec + 28) : 0;
    ti_k3_tr_zero_counts_as_one(cnt);
    return type <= 3;
}

/*
 * @eop: the incoming packet ends with this data (a split-TR tchan's EOP,
 * a PDMA's close after Z FIFO operations). A premature EOP (TRM 10.1.3.20.2.5, short
 * packet) ends the TR in progress with what came, status transfer
 * exception 5/0, and the following TRs without data up to one whose CSF
 * EOP is set or the descriptor's end; data after a TR marked EOP is thrown
 * away up to the EOP (10.1.3.20.2.6, long packet, 5/1). RCFG's
 * RX_IGNORE_SHORT / RX_IGNORE_LONG switch the two off.
 * HW-VERIFY(dma): a premature EOP completes, without data, the TRs up to the next one with CSF EOP or the descriptor's end; TI: 10.1.3.20.2.5: the remaining TRs still run so their events come out; which TRs is not said; check: split TR rchan with two 128-byte TRs on one descriptor, send 64 bytes + EOP, read both responses and the return queue
 */
static TIK3PsilStatus rx_tr_run(TIK3UdmapEngine *e, uint32_t ri,
                                const uint8_t *data, uint32_t len,
                                uint32_t *taken, bool eop, bool eol,
                                bool drop)
{
    TIK3UdmapChan *r = &e->rchan[ri];
    bool short_run = false, drop_run = false;
    /* an EOL that comes with the EOP is the packet's end (10.1.3.20.2.5) */
    bool eol_pend = eol && !eop;

    *taken = 0;
    if (!(r->ctl & TI_K3_UDMAP_CTL_EN)) {
        return TI_K3_PSIL_NOT_PAIRED;
    }
    if (r->ctl & TI_K3_UDMAP_CTL_PAUSE) {
        r->starved = true;      /* told of space when the pause ends */
        r->starved_ring = RING_NONE;
        return TI_K3_PSIL_NO_DESC;
    }
    if (r->rx_discard) {
        /* the rest of a long packet */
        *taken = len;
        if (eop) {
            r->rx_discard = false;
        }
        return TI_K3_PSIL_OK;
    }
    if (drop) {
        r->rx_drop = true;
    }
    if (r->rx_drop) {
        /*
         * Third-party Rx drop (TRM 10.2.3.2.5.4.2): the source's drop
         * signal with one data phase latches it for the thread; all data
         * up to the packet's EOP is thrown away, then the latch clears
         * and only this packet is gone. Its TRs are flushed at the EOP:
         * the current one and those after it up to the TR that ends the
         * packet complete without data, each with response type 2,
         * ABORTED_ERR (10.1.2.4.1.1.2, Table 10-93 "TR flush until EOP").
         */
        /* HW-VERIFY(dma): a dropped packet on a split TR rchan completes its TRs only at the packet's EOP (the TR in progress, else the first TR of the next descriptor, and the TRs after it up to the one with CSF EOP or the descriptor's last), each with a response of type 2 (ABORTED_ERR, byte 0 = 02h), with their events and the descriptor to the return queue as a normal end; data written before the drop stays; with no descriptor at the EOP the end waits for one; TI: 10.2.3.2.5.4.2 says the write unit flushes the packet and writes nothing more, and that a TR response gives the "dropped by source" code, 10.1.2.4.1.1.2 names type 2 aborted error, Table 10-93 "TR flush until EOP", when the flush happens and which TRs it ends are not said; check: CPSW port into a split TR rchan with two 2 KB TRs on one descriptor, a frame the CPSW drops after its first data phase: read both TR responses, the return queue and RCHANRT PCNT */
        eol_pend = false;
        if (!eop) {
            *taken = len;
            return TI_K3_PSIL_OK;
        }
        if (!r->busy && !rx_tr_desc_start(e, ri, r)) {
            if (r->starved) {
                return TI_K3_PSIL_NO_DESC;      /* the EOP waits */
            }
            r->rx_drop = false;
            *taken = len;
            return TI_K3_PSIL_DROPPED;
        }
        r->rx_drop = false;
        *taken = len;
        short_run = drop_run = true;
    }
    while (*taken < len || short_run || eol_pend) {
        uint8_t rec[32] = { 0 }, resp[4] = { 0 };
        uint64_t rec_addr, base = 0, n_total, eunit;
        uint16_t cnt[4] = { 1, 1, 1, 1 };
        int64_t dim[4] = { 0 };
        uint32_t flags = 0, evsz;
        bool ok, has_trig, trapped = false, tr_dropped = false;
        TR15 tt = { 0 };

        if (eol_pend && *taken == len && !short_run &&
            (r->rx_line_end || !r->busy)) {
            /*
             * The EOL closes a line the TR (or the TR before) filled by
             * its count: nothing more to skip.
             * HW-VERIFY(dma): an EOL that comes just as a split Rx TR reaches the end of its EOL_ADV line (or of the TR) by count moves nothing on: the next line (or TR) is not skipped and no long or short line is reported; TI: 10.1.3.20.2.4 "Each EOL that is received will cause the TR to advance to the next specified loop iteration", what an EOL on the boundary itself does is not said; check: PDMA source thread with STATIC_TR_Z EOL, Z 1, X-Y 4 x 16 bytes into an rchan whose type 1 TR has ICNT0 64, ICNT1 2, EOL_ADV 1: two bursts fill both lines, response 00h; 25h with the second line empty means an EOL on the boundary advances again
             */
            r->rx_line_end = false;
            eol_pend = false;
            break;
        }
        /*
         * PAUSE_ON_ERROR (TRM Table 10-92 note 1, 10.1.3.22.1): a channel
         * an error paused processes no new TR; the rest of the data waits
         * at the source until the host clears RX_PAUSE.
         */
        if ((r->ctl & TI_K3_UDMAP_CTL_PAUSE) && !short_run) {
            r->starved = true;
            r->starved_ring = RING_NONE;
            return TI_K3_PSIL_NO_DESC;
        }
        if (!r->busy && !rx_tr_desc_start(e, ri, r)) {
            return r->starved ? TI_K3_PSIL_NO_DESC : TI_K3_PSIL_DROPPED;
        }
        rec_addr = (r->desc & ADDR_MASK) +
                   (uint64_t)r->tr_size * (1 + r->tr_idx);
        if (r->pbv) {
            memcpy(rec, r->pbv_tr, sizeof(rec));
            ok = rx_tr_parse(rec, &flags, cnt, dim, &base);
        } else {
            ok = rd(e, rec_addr, rec, MIN(r->tr_size, sizeof(rec))) &&
                 rx_tr_parse(rec, &flags, cnt, dim, &base);
        }
        n_total = ok ? total(cnt) : 0;
        evsz = (flags >> 6) & 3;
        /*
         * A Rx TR error ends that TR (as Table 10-91 on the Tx side), not
         * the rest of the descriptor: 10.2.3.2.5.3.3 says the whole TR
         * descriptor is flushed without PAUSE_ON_ERR.
         */
        /* HW-VERIFY(dma): on a third-party Rx channel with RX_PAUSE_ON_ERR 0, a TR that cannot be run (type above 3, null ICNT0) or a write bus error ends only that TR (response 04h/03h, or the transfer error with the data placed up to the TR's end); the descriptor's later TRs take the following data; TI: 10.2.3.2.5.3.3 "stop processing the TR at that point" and without PAUSE_ON_ERR "flush the current Transfer Request Descriptor for channels in pass by reference mode", while Table 10-91 (Tx) and 10.1.3.10 flush "just that TR" and let a bus error transfer on; the Rx side has no table of its own; check: split TR rchan whose free descriptor has two type 1 TRs, the first with ICNT0 = 0, the second 64 bytes; paired tchan sends 64 bytes + EOP: responses 03h then 00h with the data in the second TR's buffer mean the model is right; a flush response for the second (or the data lost) means the descriptor is flushed */
        if (!ok || !n_total) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: rchan %u: TR %u "
                          "at 0x%" PRIx64 " unreadable, of a type above 3 "
                          "or empty: skipped\n", ri, r->tr_idx, rec_addr);
            resp[0] = !ok ? RESP_UNSUP_TR_TYPE : RESP_SUBMISSION_ICNT0;
            r->tr_done = n_total = 0;
            trapped = true;
            chan_error(e, r);
        }
        /* TR triggers: the helpers of the Tx side want flags and counts */
        tt.flags = flags;
        memcpy(tt.icnt, cnt, sizeof(tt.icnt));
        has_trig = n_total && ((flags >> 8) & 0x33);
        eunit = n_total ? eol_unit(flags, cnt, n_total) : 0;
        if (n_total && TR_EOL_ADV(flags) > 4) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: rchan %u: TR %u: "
                          "CSF EOL_ADV %u reserved, EOL ignored\n", ri,
                          r->tr_idx, TR_EOL_ADV(flags));
        }
        while (!short_run && r->tr_done < n_total && *taken < len) {
            uint64_t run, n;
            uint64_t da = pattern_addr(base, cnt, dim, r->tr_done, &run);

            /* HW-VERIFY(dma): a third-party Rx TR with TRIGGER0/1 set stops writing at each point its trigger type gates (whole TR, ICNT1/2/3 decrement) until the rchan's trigger event (Table 10-114: Rx channel slots after the Tx ones) comes, and the PSI-L peer holds the rest meanwhile; an event that came before the TR is counted and used (10.1.2.3.4.4 pending count); TI: 10.2.3.2.5.3 has the write unit write "up to ... a trigger point", 10.2.3.2.5.1.1 maps the Rx triggers, whether the Rx side counts early events as the Tx side does is not said; check: split TR rchan with a type 1 TR (ICNT0 32, ICNT1 2) with TRIGGER0 = global 0 type ICNT1 (flags bits 11:8 = 1h, 0x00000101), paired tchan sending 64 bytes: nothing lands until the rchan's trigger event; one event lands 32 bytes, a second the rest */
            if (has_trig && r->tr_done >= tr_allowed(r, &tt, n_total) &&
                !tr_take_trigger(r, &tt, n_total)) {
                r->trig_wait = true;
                return TI_K3_PSIL_NO_DESC;
            }
            n = MIN(MIN(run, n_total - r->tr_done), len - *taken);
            n = MIN(n, CHUNK);
            if (has_trig) {
                n = MIN(n, tr_allowed(r, &tt, n_total) - r->tr_done);
            }
            if (eunit) {
                n = MIN(n, eunit - r->tr_done % eunit);
                if (r->rx_line_end && r->tr_done && !r->tr_err) {
                    /*
                     * The line is full and data comes before its EOL: a
                     * long line; the data goes on into the next line.
                     * HW-VERIFY(dma): a split Rx TR whose EOL_ADV line is full when more data comes before an EOL answers TRANSFER_EXCEPTION long line (35h) and writes the data on into the next line of its pattern; a line that ends the TR is not reported long (the data goes to the next TR); TI: Table 10-90 code 3 "The incoming data EOL was encountered late (long line)", where the late data goes is not said; check: tchan split TR ICNT0 32 EOL_ADV 1 sending 64 bytes to an rchan type 1 TR ICNT0 16, ICNT1 4, EOL_ADV 1: response 35h and the 64 bytes in a row mean the model is right
                     */
                    r->tr_err = RESP_EXC_LONG_LINE;
                }
            }
            r->rx_line_end = false;
            if (!wr(e, da, data + *taken, n)) {
                if (!r->tr_err || (r->tr_err & 0xf) == 5) {
                    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: rchan %u: "
                                  "TR %u: bus error writing 0x%" PRIx64 "\n",
                                  ri, r->tr_idx, da);
                    r->tr_err = RESP_TRANSFER_WR;
                    chan_error(e, r);
                }
            }
            r->tr_done += n;
            *taken += n;
            r->bcnt += n;
            r->sbcnt += n;
            r->peer[4] += n;
            if (r->tr_done == n_total ||
                (eunit && r->tr_done % eunit == 0)) {
                r->rx_line_end = true;
            }
            /* ICNT1/2/3 decrement events (EVENT_SIZE 1-3) */
            if (evsz && r->tr_done < n_total &&
                !(flags & TR_CSF_SUPR_EVT)) {
                uint64_t unit = cnt[0];

                for (uint32_t k = 1; k < evsz; k++) {
                    unit *= cnt[k];
                }
                if (r->tr_done % unit == 0) {
                    rx_tr_event(e, ri, r);
                }
            }
        }
        if (eol_pend && *taken == len && !short_run && n_total &&
            r->tr_done < n_total) {
            eol_pend = false;
            if (eunit && !r->rx_line_end) {
                /*
                 * An EOL inside the line: a short line; the rest of the
                 * line is skipped (10.1.3.20.2.4, Table 10-65).
                 * HW-VERIFY(dma): an EOL before a split Rx TR's EOL_ADV line is full answers TRANSFER_EXCEPTION short line (25h), skips the rest of the line unwritten and gives one ICNT decrement event if the new position starts a unit of the TR's EVENT_SIZE; TI: 10.1.3.20.2.4 and Table 10-65 ("Clear any remaining ICNT0 bytes and increment ICNT1 by 1"), Table 10-90 code 2; whether skipped iterations give events is not said; check: PDMA source with STATIC_TR_Z EOL, Z 1, X-Y 4 x 4 bytes into an rchan type 1 TR ICNT0 64, ICNT1 2, EOL_ADV 1, EVENT_SIZE 1: bytes 16-63 untouched, the next burst at byte 64, response 25h, one ICNT1 event before the TR's completion event
                 */
                uint64_t was = r->tr_done;

                if (!r->tr_err) {
                    r->tr_err = RESP_EXC_SHORT_LINE;
                }
                /* the next line (an EOL at a line's start: it is empty) */
                r->tr_done = MIN((r->tr_done / eunit + 1) * eunit, n_total);
                r->rx_line_end = true;
                if (evsz && r->tr_done < n_total &&
                    !(flags & TR_CSF_SUPR_EVT)) {
                    uint64_t unit = cnt[0];

                    for (uint32_t k = 1; k < evsz; k++) {
                        unit *= cnt[k];
                    }
                    if (r->tr_done / unit != was / unit) {
                        rx_tr_event(e, ri, r);
                    }
                }
            } else {
                /* EOL_ADV 0 ignores it; a full line takes it as its end */
                r->rx_line_end = false;
            }
        }
        /* HW-VERIFY(dma): on an Rx channel with direct TR (3RDP_PBVR, r->pbv) each TR ends its packet whether or not the TR has CSF EOP: data the peer sends past the TR's count is a long packet (RESP_EXC_LONG, the rest discarded), never taken by the next TR; TI: TRM 10.1.3.19 describes direct TR receive without saying where a packet ends when a TR lacks EOP; check: type-11 rchan in 3RDP_PBVR, one 32-byte TR without CSF EOP then a second TR, the peer (e.g. a PSIL loopback tchan) sends one 64-byte packet: a long-packet response on the first TR means the model is right, the second TR taking bytes 32-63 means packets span TRs */
        if (r->tr_done < n_total) {
            if (!short_run && !(eop && *taken == len && !r->ignore_short)) {
                break;  /* the TR waits for more data */
            }
            /* a short packet: this TR ends here */
            short_run = true;
            resp[0] = drop_run ? RESP_ABORTED : RESP_EXC_SHORT;
        } else if (n_total && ((flags & TR_CSF_EOP) || r->pbv ||
                               (r->tr_idx + 1 == r->tr_count &&
                                !r->tr_reload)) &&
                   !r->ignore_long &&
                   (*taken < len || !eop) && !short_run &&
                   tchan_of_thread(e, r->peer_thread) >= 0) {
            /*
             * The packet goes on past a TR with EOP: a long packet
             * (10.1.3.20.2.6, 5/1).  EOP on TR per Table 10-92 note 4:
             * CSF EOP, every pass by value TR, or the final TR of a pass
             * by reference descriptor (as the Tx side closes its packet).
             * HW-VERIFY(dma): a split TR rchan's descriptor whose reload count is not yet spent has no final TR (its last TR is followed by the reload index, as Linux's cyclic DMA wants), so a packet running on is no long packet there; TI: Table 10-92 note 4 says only "the final TR in a PBR"; check: split TR rchan with a one-TR 64-byte descriptor of reload count 1, send one 128-byte packet: both halves land with response 0 (reload) or the second is dropped with 15h (long)
             */
            r->rx_discard = !eop;
            *taken = len;
            resp[0] = RESP_EXC_LONG;
        }
        tr_dropped = drop_run;
        if (drop_run) {
            resp[0] = RESP_ABORTED;
        } else if (r->tr_err && !resp[0]) {
            resp[0] = r->tr_err;
        }
        r->tr_err = 0;
        if (short_run && ((flags & TR_CSF_EOP) ||
                          r->tr_idx + 1 == r->tr_count)) {
            short_run = drop_run = false;  /* the packet's last TR */
        }
        /* The TR is done: its response, its event, the next TR. */
        resp[2] = (flags >> 16) & 0xff;
        if (r->pbv) {
            /* 10.1.3.19 step 6: the response, in TR order, to the ring */
            if (!ti_k3_ringacc_hw_push_buf(e->ringacc, r->ret_ring, resp,
                                           sizeof(resp))) {
                qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: rchan %u: TR "
                              "response to ring %u failed, dropped\n", ri,
                              r->ret_ring);
                r->ctl |= TI_K3_UDMAP_CTL_ERROR;
            }
        } else if (!wr(e, (r->desc & ADDR_MASK) +
                       (uint64_t)r->tr_size * (1 + r->tr_count) +
                       4ULL * r->tr_idx, resp, sizeof(resp))) {
            r->ctl |= TI_K3_UDMAP_CTL_ERROR;
        }
        /*
         * A trapped TR (null ICNT0, unsupported type) outputs no event,
         * not even end of TR (10.1.3.20.1.2/3, Table 10-92)
         */
        if (!trapped && !(flags & TR_CSF_SUPR_EVT)) {
            /*
             * A TR a drop runs on without data: "events will be generated
             * as normal" (10.1.3.20.2.3), so first the ICNT1/2/3
             * decrements of its EVENT_SIZE for the iterations not run.
             * HW-VERIFY(dma): a TR a PSI-L drop runs on without data gives, unless SUPR_EVT, the ICNT1/2/3 decrement events of its EVENT_SIZE for the iterations not yet run (at most 65536 per TR) and then its completion event, all at once; TI: 10.1.3.20.2.3 "continue executing the TRs but without data transfer up until a TR is completed for which the EOP condition was set. Events will be generated as normal", whether "as normal" covers the decrement events of iterations that move no data is not said; check: a PDMA or CPSW source that asserts drop into a split TR rchan whose descriptor has a type 1 TR ICNT0 8, ICNT1 4, EVENT_SIZE 1 and a 32-byte TR, the rchan's event a counted global event (GEVI counter): both responses 02h, no data placed, the descriptor on its return queue and the counter at 5 mean the model is right
             */
            if (tr_dropped && evsz && n_total && r->tr_done < n_total) {
                uint64_t unit = level_unit(cnt, evsz);
                uint64_t n = (n_total - 1) / unit - r->tr_done / unit;

                if (n > DROP_EVENTS_MAX) {
                    qemu_log_mask(LOG_UNIMP, "ti-k3-udmap: rchan %u: TR %u: "
                                  "%" PRIu64 " decrement events of a drop "
                                  "cut to %u\n", ri, r->tr_idx, n,
                                  DROP_EVENTS_MAX);
                    n = DROP_EVENTS_MAX;
                }
                while (n--) {
                    rx_tr_event(e, ri, r);
                }
            }
            rx_tr_event(e, ri, r);
        }
        r->tr_done = 0;
        r->tr_allow[0] = r->tr_allow[1] = 0;
        if (++r->tr_idx < r->tr_count) {
            continue;
        }
        short_run = drop_run = false;
        if (r->tr_reload) {
            if (r->tr_reload != 0x1ff) {
                r->tr_reload--;
            }
            r->tr_idx = MIN(r->tr_reload_idx, r->tr_count - 1);
            continue;
        }
        r->busy = false;
        r->pcnt++;
        if (r->pbv) {
            r->pbv = false;     /* the response was the completion */
        } else {
            ring_push(e, r, ri, r->ret_ring, r->desc);
        }
    }
    return TI_K3_PSIL_OK;
}

/*
 * TR-mode Rx data into rchan @ri: rx_tr_run(), unless an Rx clock stop
 * holds it at a packet boundary (TRM 10.2.3.2.2.7: the rest of a packet
 * already begun still comes in); keeps @rx_in_pkt for the acknowledge.
 */
static TIK3PsilStatus rx_tr(TIK3UdmapEngine *e, uint32_t ri,
                            const uint8_t *data, uint32_t len,
                            uint32_t *taken, bool eop, bool eol, bool drop)
{
    TIK3UdmapChan *r = &e->rchan[ri];
    TIK3PsilStatus st;

    if (e->rx_clkstop && !r->rx_in_pkt &&
        (r->ctl & TI_K3_UDMAP_CTL_EN)) {
        *taken = 0;
        r->starved = true;      /* told of space when the request ends */
        r->starved_ring = RING_NONE;
        return TI_K3_PSIL_NO_DESC;
    }
    st = rx_tr_run(e, ri, data, len, taken, eop, eol, drop);
    if (st == TI_K3_PSIL_OK || *taken) {
        r->rx_in_pkt = (r->ctl & TI_K3_UDMAP_CTL_EN) &&
                       !(eop && *taken == len);
    }
    return st;
}

static int32_t rchan_paired_with(TIK3UdmapEngine *e, uint32_t src_thread)
{
    for (uint32_t i = 0; i < e->num_rchans; i++) {
        if (e->rchan[i].paired && e->rchan[i].peer_thread == src_thread) {
            return i;
        }
    }
    return -1;
}

TIK3PsilStatus ti_k3_udmap_engine_psil_send_tr(TIK3UdmapEngine *e,
                                               uint32_t src_thread,
                                               const uint8_t *data,
                                               uint32_t len, uint32_t *taken,
                                               bool eop, bool eol, bool drop)
{
    int32_t ri = rchan_paired_with(e, src_thread);

    *taken = 0;
    if (ri < 0) {
        return TI_K3_PSIL_NOT_PAIRED;
    }
    if (!is_tr_rx(&e->rchan[ri])) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: rchan %d: TR data for a "
                      "channel of type %u, dropped\n", ri,
                      e->rchan[ri].chan_type);
        return TI_K3_PSIL_DROPPED;
    }
    return rx_tr(e, ri, data, len, taken, eop, eol, drop);
}

/*
 * An EOL on a packet channel (TRM Table 10-92, "EOL Asserted Prematurely",
 * channel type "All Packet"): severity error, the error flag set, the
 * channel paused if RX_PAUSE_ON_ERR is set, no data transfer, the data
 * flushed, no event output. A packet channel has no lines, so every EOL is
 * early. A paused channel (or Rx clock stop) holds the sender, as
 * rx_packet() does for a packet.
 */
/* HW-VERIFY(dma): an EOL that a PDMA source thread sends with STATIC_TR_Z EOL set to a packet-mode rchan (no EOP: Z FIFO operations end with the EOL) sets RCHANRT_CTL RX_ERROR, pauses the channel under RX_PAUSE_ON_ERR, and the open packet's data is flushed: no descriptor is taken or completed; TI: Table 10-92 "EOL Asserted Prematurely" for "All Packet" channels: error, pauses channel "Selectable", error flag set, data transfer "No", data flush "Yes", event output "No"; which data the flush covers (the whole open packet, as modelled, or only what follows the EOL) is not said; check: MCU UART or ADC through its PDMA into a packet-mode rchan (TISCI RX_CH_CFG chan type 2) with STATIC_TR_Z = EOL | 1 and a host descriptor on the free queue: after one burst RCHANRT_CTL bit 0 set, the completion ring empty and the buffer unwritten mean the model is right */
TIK3PsilStatus ti_k3_udmap_engine_psil_eol(TIK3UdmapEngine *e,
                                           uint32_t src_thread)
{
    int32_t ri = rchan_paired_with(e, src_thread);
    TIK3UdmapChan *r;

    if (ri < 0) {
        return TI_K3_PSIL_NOT_PAIRED;
    }
    r = &e->rchan[ri];
    if (!(r->ctl & TI_K3_UDMAP_CTL_EN)) {
        return TI_K3_PSIL_NOT_PAIRED;
    }
    if (is_tr_rx(r)) {
        return TI_K3_PSIL_OK;           /* an EOL is a TR channel's line end */
    }
    if ((r->ctl & TI_K3_UDMAP_CTL_PAUSE) || e->rx_clkstop) {
        r->starved = true;
        r->starved_ring = RING_NONE;
        return TI_K3_PSIL_NO_DESC;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: rchan %d: EOL on a packet "
                  "channel (from thread 0x%04x): error, the packet's data "
                  "flushed (TRM Table 10-92)\n", ri, src_thread);
    chan_error(e, r);
    return TI_K3_PSIL_DROPPED;
}

int ti_k3_udmap_engine_psil_peer_mode(TIK3UdmapEngine *e,
                                      uint32_t src_thread)
{
    int32_t ri = rchan_paired_with(e, src_thread);

    if (ri < 0) {
        return -1;
    }
    return is_tr_rx(&e->rchan[ri]) ? 1 : 0;
}

bool ti_k3_udmap_engine_psil_peer(TIK3UdmapEngine *e, uint32_t src_thread,
                                  uint32_t idx, uint32_t *val)
{
    int32_t ri = rchan_paired_with(e, src_thread);

    if (ri < 0 || idx >= TI_K3_UDMAP_RT_PEER_NUM) {
        return false;
    }
    *val = e->rchan[ri].peer[idx];
    return true;
}

TIK3PsilStatus ti_k3_udmap_engine_psil_send(TIK3UdmapEngine *e,
                                            uint32_t src_thread,
                                            const TIK3PsilPacket *pkt)
{
    for (uint32_t i = 0; i < e->num_rchans; i++) {
        TIK3UdmapChan *r = &e->rchan[i];

        if (r->paired && r->peer_thread == src_thread) {
            return rx_packet(e, i, pkt);
        }
    }
    return TI_K3_PSIL_NOT_PAIRED;
}

/* The peer on @dst_thread sends its teardown completion message. */
void ti_k3_udmap_engine_psil_tdown_done(TIK3UdmapEngine *e,
                                        uint32_t dst_thread)
{
    for (uint32_t i = 0; i < e->num_tchans; i++) {
        TIK3UdmapChan *c = &e->tchan[i];

        if (c->paired && c->peer_thread == dst_thread &&
            c->tdown_peer == 1) {
            c->tdown_peer = 2;
            e->kick(e->opaque);
        }
    }
}

void ti_k3_udmap_engine_psil_kick(TIK3UdmapEngine *e, uint32_t dst_thread)
{
    for (uint32_t i = 0; i < e->num_tchans; i++) {
        TIK3UdmapChan *c = &e->tchan[i];

        if (c->paired && c->peer_thread == dst_thread && c->blocked) {
            c->blocked = false;
            e->kick(e->opaque);
        }
    }
}

/* Tell the peers of rchans that got space (bottom half, not in MMIO). */
static void rx_space(TIK3UdmapEngine *e)
{
    for (uint32_t i = 0; i < e->num_rchans; i++) {
        TIK3UdmapChan *r = &e->rchan[i];
        int32_t t;

        if (!r->space_pending) {
            continue;
        }
        if (r->starve_until && e->now_ns && e->kick_at &&
            e->now_ns(e->opaque) < r->starve_until) {
            /* TIMEOUT_CNT: not back in context before the wait is over */
            e->kick_at(e->opaque, r->starve_until);
            continue;
        }
        r->starve_until = 0;
        r->space_pending = false;
        if (!r->paired) {
            continue;
        }
        t = tchan_of_thread(e, r->peer_thread);
        if (t >= 0) {
            e->tchan[t].blocked = false;
        } else if (e->psil_space) {
            e->psil_space(e->opaque, r->peer_thread);
        }
    }
}

/*
 * Tx clock stop (TRM 10.2.3.2.2.6): the channel transfers nothing more
 * once it stands at a packet or TR boundary. A packet goes whole (sent
 * or held unsent), so a packet channel is always at one; a TR channel is
 * between TRs when the current TR has moved no byte yet.
 */
static bool tx_at_boundary(const TIK3UdmapChan *c)
{
    return !(c->ctl & TI_K3_UDMAP_CTL_EN) || !c->busy || is_pkt(c) ||
           c->tr_done == 0;
}

/* What one channel's turn at the Tx DMA unit came to. */
typedef enum {
    TX_IDLE,        /* nothing to do now, or waits for an event */
    TX_DONE,        /* it moved a descriptor on; it may have more */
    TX_YIELD,       /* the run's budget ran out */
} TxTurn;

/*
 * One turn of tchan @ch: at most one descriptor, started or continued,
 * run to its end (or until it waits, or the budget runs out); a forced
 * teardown's held packet going back, or the teardown itself. TX_DONE only
 * when a descriptor moved on, so a channel that waits (a graceful
 * teardown whose peer has not taken the packet yet) never makes the
 * scheduler scan again for nothing.
 */
static TxTurn tx_turn(TIK3UdmapEngine *e, uint32_t ch, TIK3UdmapChan *c,
                      uint64_t *budget)
{
    bool worked = false;

    while ((c->ctl & TI_K3_UDMAP_CTL_EN) &&
           !(c->ctl & TI_K3_UDMAP_CTL_PAUSE)) {
        uint64_t ptr;

        /* One descriptor a turn: it finished (or went back unrun). */
        if (worked && !c->busy) {
            return TX_DONE;
        }
        /* Tx clock stop: nothing more past a TR or packet boundary. */
        if (e->tx_clkstop && tx_at_boundary(c)) {
            return TX_IDLE;
        }
        worked = true;
        /* Refused by the peer: wait for its kick (FTDOWN: not). */
        if (c->blocked && !(c->ctl & TI_K3_UDMAP_CTL_FTDOWN)) {
            return TX_IDLE;
        }
        /* A TR waits for its trigger (FTDOWN stops the wait). */
        if (c->trig_wait && !(c->ctl & TI_K3_UDMAP_CTL_FTDOWN)) {
            return TX_IDLE;
        }
        c->trig_wait = false;
        if (c->busy && is_pkt(c)) {
            if (c->ctl & TI_K3_UDMAP_CTL_FTDOWN) {
                /* HW-VERIFY(dma): a forced Tx teardown (TCHANRT_CTL written with TX_TEARDOWN bit 30 and TX_FORCED_TEARDOWN bit 28) returns a packet the channel has fetched but its PSI-L peer has not yet accepted to the completion queue with none of its data sent, ahead of the teardown marker; TI: TRM SPRUJ52E 10.1.3.4, TX_FORCED_TEARDOWN: prefetched packets are completed, with their data sent or not; which of the two holds for a packet the peer is holding off is not said; check: no direct check without a peer that stalls; closest: on a main UDMA Tx channel whose peer takes no data (e.g. the CPSW9G thread with the host port's flow control holding it off), push one host packet descriptor to the channel's Tx ring, write D0000000h to TCHANRT_CTL at 0x35000000 + ch*0x1000 and pop the completion ring: the model is right if the descriptor comes back first, then the marker (bit 31 set, channel in bits 13:4, bits 3:0 = 1), and the peer has sent no frame */
                /* Forced: the held packet goes back unsent. */
                c->busy = c->blocked = false;
                ring_push(e, c, ch, c->cq, c->desc);
                continue;
            }
            c->blocked = false;
            pkt_tx(e, ch, c, budget);
            if (*budget == 0) {
                return TX_YIELD;
            }
            continue;
        }
        if (c->busy) {
            c->blocked = false;
            if (!desc_run(e, ch, c, budget)) {
                if (c->trig_wait || c->blocked ||
                    (c->ctl & TI_K3_UDMAP_CTL_PAUSE) ||
                    (e->tx_clkstop && *budget)) {
                    return TX_IDLE; /* waits for an event, not budget */
                }
                return TX_YIELD;
            }
            continue;
        }
        /* Teardown after the descriptor in flight, if any. */
        if (c->ctl & (TI_K3_UDMAP_CTL_TDOWN | TI_K3_UDMAP_CTL_FTDOWN)) {
            teardown(e, ch, c);
            return TX_IDLE;
        }
        if (!runs_ring(c) || !e->ringacc) {
            return TX_IDLE;
        }
        if (is_pbv(c)) {
            /* Direct TR (10.1.3.9): the TR record is the ring element */
            if (!ti_k3_ringacc_hw_pop_buf(e->ringacc,
                                          e->tx_ring_base + ch,
                                          c->pbv_tr,
                                          sizeof(c->pbv_tr))) {
                return TX_IDLE;
            }
            *budget -= MIN(*budget, TI_K3_UDMAP_DESC_MIN_COST);
            c->busy = c->pbv = true;
            c->desc = 0;
            c->tr_count = 1;
            c->tr_size = sizeof(c->pbv_tr);
            c->tr_reload = c->tr_idx = 0;
            c->tr_done = c->tr_allow[0] = c->tr_allow[1] = 0;
            c->tr_err = 0;
            c->ret_ring = c->cq;
            if (*budget == 0) {
                return TX_YIELD;
            }
            continue;
        }
        if (!ti_k3_ringacc_hw_pop(e->ringacc, e->tx_ring_base + ch,
                                  &ptr)) {
            return TX_IDLE;
        }
        /*
         * Every popped descriptor costs budget, a rejected one too: a
         * descriptor whose return ring is this channel's own TX ring
         * (pkt_info2, or the CQ set to it by TX_CH_CFG) comes straight
         * back, and without a cost this loop would never end, holding
         * the main loop. Charged, it ends the run and the bottom half
         * reschedules, so QEMU stays responsive.
         */
        *budget -= MIN(*budget, TI_K3_UDMAP_DESC_MIN_COST);
        if (is_pkt(c)) {
            /* A packet goes whole: sent (or held) at once. */
            trace_ti_k3_udmap_pop(ch, e->tx_ring_base + ch, ptr);
            c->busy = true;
            c->desc = ptr;
            pkt_tx(e, ch, c, budget);
        } else {
            desc_start(e, ch, c, ptr);
        }
        if (*budget == 0) {
            /* Started (or rejected): run it on the next call. */
            return TX_YIELD;
        }
    }
    return worked ? TX_DONE : TX_IDLE;
}

/*
 * The Tx scheduler (workbook sheet 209 TCHAN_TST_SCHED_j PRIORITY: four
 * bins, 0 high to 3 low, strict priority between the bins, round robin
 * within one, among the enabled channels that can move data). Each turn
 * is one descriptor; after every turn that moved one the scan starts
 * again at the high bin, so a higher-bin channel with work always goes
 * before a lower one.
 */
/* HW-VERIFY(dma): the Tx scheduler's unit of arbitration is one descriptor per turn (a block copy descriptor with all its TRs, or one host packet), and a channel that waits (for a trigger, a PSI-L peer that refuses, or paused) is passed over so the lower bins run; TI: workbook TCHAN_TST_SCHED_j PRIORITY gives the strict-priority bins and the round robin within a bin among enabled channels with FIFO space, not the unit (on the hardware it is the DMA units' data phases); check: two block copy tchans sharing one completion ring, TST_SCHED 3 on tchan A and 0 on tchan B, eight 1 MB descriptors queued on A and two on B; enable A, then B at once: B's two descriptors come back on the ring before A's last ones */
bool ti_k3_udmap_engine_run(TIK3UdmapEngine *e, uint64_t budget)
{
    rx_space(e);
    for (;;) {
        bool moved = false;

        for (uint32_t bin = 0; bin < TI_K3_UDMAP_SCHED_BINS && !moved;
             bin++) {
            uint32_t ntx = e->num_tchans + e->num_echans;

            for (uint32_t n = 0; n < ntx; n++) {
                uint32_t ch = (e->rr[bin] + n) % ntx;
                TIK3UdmapChan *c = chan(e, true, ch);
                TxTurn t;

                if ((c->sched_priority & 3) != bin) {
                    continue;
                }
                t = tx_turn(e, ch, c, &budget);
                if (t == TX_YIELD) {
                    e->rr[bin] = ch;        /* it goes on first next run */
                    return true;
                }
                if (t == TX_DONE) {
                    e->rr[bin] = (ch + 1) % ntx;
                    moved = true;
                    break;
                }
            }
        }
        if (!moved) {
            return false;
        }
    }
}

/*
 * Clock stop (TRM 10.2.3.2.2.6 Tx, 10.2.3.2.2.7 Rx). Requested, the Tx
 * side moves no byte past the next TR or packet boundary of any tchan
 * (tx_turn(), desc_run()); the Rx side takes no new packet (rx_packet(),
 * rx_tr(): the sender is held as by RX_PAUSE). The request withdrawn,
 * both go on where they stopped and held senders are told of space.
 */
/* HW-VERIFY(dma): while tcs_clkstop_req is asserted a Tx channel also starts no teardown and offers no held packet again, and while rcs_clkstop_req is asserted a PSI-L sender is held (no drop) but its teardown message still passes; the acknowledges fall as soon as their request falls; TI: TRM SPRUJ52E 10.2.3.2.2.6/7 say only that the UDMA stops at the next packet/TR boundary, asserts tcs_clkstop_ack/rcs_clkstop_ack once all channels have stopped and stays IDLE until the request is de-asserted; teardown during clock stop, what the PSI-L peer sees and when the acknowledge falls are not said; check: no software-visible pins: the LPSC of the NAVSS (PSC module state transition to disable with a transfer running) is the only driver, and a disable that never completes (PSC MDSTAT stuck in transition) with a channel mid-TR on a TR trigger would show the handshake waits for the boundary */
void ti_k3_udmap_engine_clkstop(TIK3UdmapEngine *e, bool tx, bool req)
{
    if (tx) {
        e->tx_clkstop = req;
    } else if (e->rx_clkstop != req) {
        e->rx_clkstop = req;
        for (uint32_t i = 0; !req && i < e->num_rchans; i++) {
            TIK3UdmapChan *r = &e->rchan[i];

            if (r->starved && r->starved_ring == RING_NONE &&
                !(r->ctl & TI_K3_UDMAP_CTL_PAUSE)) {
                r->starved = false;
                r->space_pending = true;
            }
        }
    }
    if (!req) {
        e->kick(e->opaque);
    }
}

bool ti_k3_udmap_engine_clkstop_ack(TIK3UdmapEngine *e, bool tx)
{
    if (!(tx ? e->tx_clkstop : e->rx_clkstop)) {
        return false;
    }
    for (uint32_t i = 0;
         i < (tx ? e->num_tchans + e->num_echans : e->num_rchans); i++) {
        if (tx ? !tx_at_boundary(chan(e, true, i)) :
            (e->rchan[i].rx_in_pkt &&
             (e->rchan[i].ctl & TI_K3_UDMAP_CTL_EN))) {
            return false;
        }
    }
    return true;
}

void ti_k3_udmap_engine_reset(TIK3UdmapEngine *e)
{
    memset(e->tchan, 0, sizeof(*e->tchan) * e->num_tchans);
    memset(e->rchan, 0, sizeof(*e->rchan) * e->num_rchans);
    memset(e->rflow, 0, sizeof(*e->rflow) * e->num_rflows);
    if (e->num_echans) {
        memset(e->echan, 0, sizeof(*e->echan) * e->num_echans);
    }
    for (uint32_t i = 0; i < e->num_tchans; i++) {
        e->tchan[i].event = TI_K3_EVENT_NONE;
    }
    for (uint32_t i = 0; i < e->num_echans; i++) {
        e->echan[i].event = TI_K3_EVENT_NONE;
        e->echan[i].ext = true;
    }
    for (uint32_t i = 0; i < e->num_rchans; i++) {
        e->rchan[i].event = TI_K3_EVENT_NONE;
    }
    memset(e->rr, 0, sizeof(e->rr));
}
