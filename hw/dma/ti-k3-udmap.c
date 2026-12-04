/*
 * TI K3 NAVSS unified DMA (UDMAP), as on the J784S4 main NAVSS
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Registers and resets: TI's J784S4 TRM SPRUJ52E (revised September
 *   2025), §10.1 "Unified DMA Controller (UDMAP)", and its register
 *   spreadsheet J784S4_Registers_Public_20250808.xlsx, sheet 209
 *   (NAVSS0_UDMAP_0): REVISION 0x4E5A5A02, PERF_CTRL 0x40, PSIL_TO 0x400,
 *   CAP0 0xB800F, CAP1 0, CAP2 0x014A0055, CAP3 0x010100E0, RFLOWFWOES
 *   0xFFFF (sheet 208, the MCU UDMAP, differs in CAP2/CAP3: properties).
 *   The teardown-complete message (bit 31 forced, channel 13:4, 3:0 = 1):
 *   TRM §10.1.3.4 (TX) and §10.1.3.12 (RX); the block-copy sequence:
 *   §10.1.3.8; host packet descriptors: §10.1.3.2 (tables 10-3 to 10-12);
 *   host packet TX: §10.1.3.6; RX: §10.1.3.16; descriptor starvation:
 *   §10.1.3.20.2.1; the RX flow tag selectors (0 keep, 1 the flow's
 *   constant, 2 flow_id[7:0], 4 the remote tag's byte, 5 dest_tag[15:8]
 *   for destination tags): the sheet's RFLOW RFC field descriptions.
 * - How it is used: Linux v7.3 drivers/dma/ti/k3-udma.{c,h} and TI's
 *   ti-linux-kernel 11.02.18 k3-udma.c, k3-udma-common.c (identical on the
 *   memcpy path), k3-udma-glue.c (the CPSW's channel, flow and teardown
 *   sequences), net/ethernet/ti/am65-cpsw-nuss.c (its host descriptors),
 *   include/linux/dma/ti-cppi5.h, read as a reference only (nothing
 *   copied). Linux reads GCFG CAP2 and CAP3, the channels' CTL, PEER_RT_EN
 *   and counters; it never touches the tchan, rchan and rflow
 *   configuration regions, which the firmware programs on TISCI.
 *
 * What is modelled
 * ----------------
 * - GCFG: REVISION and CAP0-3 read-only; PERF_CTRL TIMEOUT_CNT the Rx
 *   starvation wait ("clock-hz" clocks, a virtual-clock timer); EMU_CTRL,
 *   PSIL_TO, UTC_CTRL and RFLOWFWOES stored; channel and flow counts from CAP2
 *   (tchans 8:0, rchans 26:18) and CAP3 (rflows 13:0).
 * - tchanrt and rchanrt: CTL (EN, TDOWN, PAUSE, FTDOWN, ERROR), SWTRIG and
 *   PEER0-15 stored, PCNT/BCNT/SBCNT decremented by the value written;
 *   STATUS0/1 read 0 and ignore writes (the workbook gives them no
 *   field); STDATA reads 0 (the state mapping tables it names are not in
 *   the TRM; -d unimp).
 * - Channel configuration, RX flow configuration and PSI-L pairs as the
 *   DMSC model sets them (ti_k3_udmap_tx_ch_cfg() and the others).
 * - The engine (ti-k3-udmap-engine.c) in a bottom half. Block copy: a
 *   type 12/13 tchan with EN pops descriptor pointers from its ring
 *   (tx-ring-base + tchan), executes the TR descriptor's type-15 TRs
 *   (four dimensions on both sides) by address_space_memory accesses in
 *   chunks, writes each TR's response, counts the bytes in BCNT and SBCNT
 *   and the descriptor in PCNT, and pushes the pointer to the descriptor's
 *   return ring (pkt_info2 15:0, 0xffff: the channel's completion ring).
 *   It starts on EN and on the ring accelerator's notify of a push. TDOWN
 *   (or FTDOWN) with EN: after the descriptor in flight, EN clears, TDOWN
 *   stays set (workbook sheet 208 TCHANRT_CTL_j bit 30: "This field will
 *   remain set after a channel teardown is complete") and the
 *   teardown-complete message goes to the completion ring (unless
 *   supr_tdpkt). At most 1 MiB per bottom-half run, then it yields;
 *   every popped descriptor costs 64 bytes of it and every TR 64 more, a
 *   rejected one too, so a descriptor that returns to its own TX ring
 *   makes a busy guest, never a stuck main loop.
 * - Packet mode, TX: a type 2 tchan pops host packet descriptors from
 *   its ring (ring or message mode), gathers the buffer chain (next_desc,
 *   any length, TRM 10.2.3.1.1) up to the packet length, takes the EPIB and
 *   psdata unless tx_filt_einfo/tx_filt_pswords, the tags, flow id,
 *   packet type and error, and hands the packet to its PSI-L peer: a
 *   registered endpoint (include/hw/dma/ti-k3-psil.h) or one of our
 *   rchans (loopback). Taken, the descriptor goes to pkt_info2's return
 *   queue (0xffff: the CQ), PCNT/BCNT count; refused, the tchan holds it
 *   and waits for ti_k3_udmap_psil_kick(). A bad descriptor (not host,
 *   unreadable, more than 32 psdata words, a chain linking back to
 *   itself or shorter than the packet length) goes back unsent with CTL.ERROR.
 *   Each popped descriptor costs 64 of the budget, each buffer 64 and
 *   the bytes. Teardown: the teardown packet to the peer (a graceful
 *   teardown waits for the peer to take it; TX_TDTYPE 1 waits further
 *   for a peer's completion message, ti_k3_udmap_psil_tdown_done(), when
 *   its endpoint sends one), then EN and PEER_RT_EN's
 *   ENABLE clear and the marker goes to the CQ unless supr_tdpkt;
 *   graceful teardown fetches no more descriptors, which stay in the ring.
 * - Packet mode, RX: ti_k3_udmap_psil_send() from an endpoint's source
 *   thread reaches the type 2/3 rchan paired with it (enabled, else
 *   NOT_PAIRED). The flow is the packet's flow id if within the rchan's
 *   flowid_start/cnt, else the default flow (= rchan index). The flow's
 *   FDQ0 gives the first descriptor, FDQ1-3 the 2nd, 3rd and later; the
 *   data goes to the original buffer (+ sop_offset in the first), buffer
 *   pointer, length and next_desc are written, then pkt_info0 (host,
 *   EPIB if einfo_present, psdata words if psinfo_present, length),
 *   pkt_info1 (error, flow), pkt_info2 (packet type), pkt_info3 (tags by
 *   the selectors), the EPIB (zero if the packet has none) and psdata;
 *   the descriptor goes to dest_qnum. A free queue found empty returns
 *   every descriptor taken to its queue and writes nothing (TRM: as if
 *   the transfer had not happened); error handling 1: NO_DESC, and the
 *   endpoint's space callback runs (in the bottom half) when that queue
 *   gets a guest push; error handling 0: dropped and counted (drops).
 *   Enabling a paired packet rchan calls space too. Teardown: the guest's
 *   PEER_RT_EN.TEARDOWN on the rchan goes to the source (ops->teardown);
 *   its teardown packet clears EN and PEER_RT_EN, and a marker goes to
 *   the rchan's CQ unless that is 0xffff (Linux's CPSW).
 * - PSI-L endpoints: peripheral models register their thread ranges
 *   (ti_k3_udmap_psil_register()); RM_PSIL_PAIR then pairs a tchan with
 *   a registered destination thread or a registered source thread with
 *   an rchan, each endpoint thread with one channel, and calls ops->pair.
 *
 * Not modelled, or inferred
 * -------------------------
 * - Modelled since the list above was written, described at their
 *   functions in ti-k3-udmap-engine.c and below: monolithic descriptors
 *   (TX and RX), return policy 1, pass-by-value block copy (type 13),
 *   split TRs of types 0-3 on the 3rd-party channel types 10/11 (TX to a
 *   PSI-L peer, RX from one: EOP, short and long packets), TR reload,
 *   indirect addresses, TR triggers (SWTRIG, and the inbound trigger
 *   events: ti_k3_udmap_trigger_event()), the TR completion and error
 *   events (TOES/TEOES/ROES/REOES), pause on error, the flow ID firewall
 *   (RFLOWFWSTAT, RFLOWFWOES), the size-threshold free queues, the
 *   threads' PSI-L configuration registers (psil_cfg()) and PEERn.
 * - External UTC channels (echans, CAP2 ECHAN_CNT): Tx channel numbers
 *   after the tchans, type 10/11; each TR goes whole over PSI-L to the
 *   UTC thread GCFG UTC_CTRL maps it to (ti_k3_udmap_utc_register(): on the
 *   J784S4 DRU0 and the VPAC / DMPAC UTC DRUs), the echan waits for its Transfer Response, writes it as
 *   its own and counts TCHAN_TCREDIT down and up (utc_step() in
 *   ti-k3-udmap-engine.c).
 * - The Tx scheduler: TCHAN_TST_SCHED_j's four bins, strict priority
 *   between them, round robin within one, a descriptor a turn
 *   (ti_k3_udmap_engine_run()).
 * - Tx and Rx clock stop (TRM 10.2.3.2.2.6/7): GPIO "clkstop-req" in and
 *   "clkstop-ack" out, line 0 Tx, line 1 Rx (ti_k3_udmap_engine_clkstop()).
 *   The SoC does not drive them (the TRM names no controller for them).
 * - psdata in the SOP buffer of a host descriptor (word 0 bit 28 on Tx,
 *   RFLOW_RFA RX_PS_LOCATION on Rx; ti-k3-udmap-engine.c pkt_tx(),
 *   rx_packet()).
 * - Not modelled: early return,
 *   the PSI-L destination queue override,
 *   block-copy TR types other than 15 and split TR types above 3 (an
 *   error response, UNSUPPORTED_ERR TR_TYPE; type 4 too, as CAP0 TYPE4 =
 *   0 and CAP1 = 0 say, though 10.2.3.1.1 lists it: HW-VERIFY in
 *   tr_step()), STATIC TRs, EOL
 *   delimiters, bus priorities (TPRI_CTRL/RPRI_CTRL), QoS, burst sizes,
 *   credit, fetch size and ATYPE (stored only), the Rx scheduling bins
 *   (RST_SCHED: Rx runs when its peer sends), emulation suspend, PSI-L
 *   flow control timing
 *   (everything is synchronous), data between the two NAVSS (their
 *   configuration crosses: ti_k3_udmap_set_psil_other()).
 * - src_tag_hi_sel 4 takes the remote tag's bits 7:0, like lo_sel 4
 *   (sheet 210 RFLOW_RFC; TRM §12.2.1 CPSW TX INFO word 3 SRC_ID).
 * - A forced TX teardown returns a held packet unsent to the CQ (TRM
 *   §10.1.3.4, TX_FORCED_TEARDOWN: "Completes any packets which have been
 *   prefetched with or without transferring any data").
 * - RX keeps pkt_info2 but the packet type (TRM Table 10-5: Rx Overwrite
 *   "No" for all but 31:27); the RX teardown marker goes to the rchan's
 *   CQ (TRM 10.1.3: "the queue specified in the Rx Channel Completion
 *   Queue register"). pkt_info1's packet id and PS flags (TRM Table
 *   10-4: Rx Overwrite "Yes") travel with the packet: a tchan sends its
 *   descriptor's, an rchan writes the packet's (0 from a peripheral that
 *   sets none; HW-VERIFY at rx_info1() in ti-k3-udmap-engine.c).
 * - Response statuses for bad TRs (TRM Tables 10-87 to 10-89): a zero
 *   ICNT0 gives SUBMISSION_ERR "ICNT0 was 0" (a zero DICNT0 too, a
 *   choice), source and destination totals that differ UNSUPPORTED_ERR
 *   CFG_SPECIFIC (a choice: the TRM says only they "must equal"), a bus
 *   error TRANSFER_ERR, STATUS_INFO read (8) or write (0) | CBA status 1
 *   (TRM 10.1.2.4.1.1.1; 1 = addressing error, Table 6-170, our reading).
 *   A descriptor that is not TR mode or unreadable goes back
 *   unexecuted to its return ring with CTL.ERROR set (a choice).
 * - Counters: Linux decrements the tchan's BCNT and
 *   SBCNT by the length after each memcpy. Register workbook
 *   workbook sheet 209 (NAVSS0_UDMAP_0): TCHANRT/RCHANRT BCNT "Current completed
 *   payload byte count", SBCNT "Current started byte count", both R/WTD
 *   (a write decrements), reset 0; the model counts both at completion.
 * - EN cleared with a descriptor in flight drops it; an rchan's own
 *   CTL.TDOWN completes at once (no FIFO to drain, TRM 10.2.3.2.2.5), EN
 *   clear and TDOWN left set (sheet 208 RCHANRT_CTL_j bit 30: "will be
 *   set after a channel teardown is complete"), as at the end of a
 *   teardown its PSI-L source sends.
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/main-loop.h"
#include "qemu/module.h"
#include "qemu/host-utils.h"
#include "qemu/timer.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/dma/ti-k3-udmap.h"
#include "hw/intc/ti-k3-inta.h"
#include "hw/misc/ti-k3-routeid.h"
#include "migration/vmstate.h"
#include "system/dma.h"
#include "trace.h"

/*
 * TR data may reach any bus target; descriptors, TR records, responses and
 * packet buffers memory only (the packet RX path runs from the CPSW's
 * receive under the CPSW's re-entrancy guard, not this device's: a buffer
 * or descriptor in UDMAP or ring accelerator registers would otherwise
 * rewrite them mid-packet).
 */
/*
 * Both carry the UDMAP's Route ID by direction (properties route-id-rd,
 * route-id-wr; 0: none): on the J784S4 UDMA0.UMEMR 171 / UMEMW 170 (main,
 * TRM SPRUJ52E Table 5-72), 3587 / 3586 (MCU, Table 5-75). A choice: the
 * TRM lists four UDMA ports (MEM0, MEM1, UMEMW, UMEMR) but not which
 * carries which traffic (searched: UMEMR|UMEMW|MEM0 over the whole TRM
 * text, found only in those tables); UMEMR/UMEMW are taken for TR data
 * and descriptors alike.
 */
/*
 * GCFG PERF_CTRL TIMEOUT_CNT, in clocks of the UDMAP's clock, as the
 * engine's starvation wait.
 */
/* HW-VERIFY(dma): TIMEOUT_CNT counts cycles of a 250 MHz UDMAP clock (MAIN_SYSCLK0 500 MHz / 2), so the reset 40h is 256 ns; TI: workbook PERF_CTRL "timeout duration in clock cycles", the clock is not named (TRM 5.4.2 puts the NAVSS PBIST and probes on MAIN_SYSCLK0); check: no direct check (a starvation wait is not visible to software except as latency); closest: CPSW Rx with a flow of error handling 1 and an empty free queue, TIMEOUT_CNT FFFFh vs 1, time from a free-queue push to the packet's arrival on the Rx ring */
static void ti_k3_udmap_perf_update(TIK3UdmapState *s)
{
    uint32_t cnt = s->perf_ctrl & 0xffff;

    s->eng.starve_wait_ns = s->clk_hz ?
        muldiv64(cnt, NANOSECONDS_PER_SECOND, s->clk_hz) : 0;
    if (cnt && !s->eng.starve_wait_ns) {
        s->eng.starve_wait_ns = 1;      /* under 1 ns: still a wait */
    }
}

static int64_t ti_k3_udmap_now_ns(void *opaque)
{
    return qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
}

static void ti_k3_udmap_kick_at(void *opaque, int64_t when_ns)
{
    TIK3UdmapState *s = opaque;

    timer_mod_anticipate_ns(s->starve_timer, when_ns);
}

static void ti_k3_udmap_starve_timer(void *opaque)
{
    TIK3UdmapState *s = opaque;

    qemu_bh_schedule(s->bh);
}

static bool ti_k3_udmap_mem_rw(void *opaque, uint64_t addr, void *buf,
                               uint64_t len, bool is_write, bool tr_data)
{
    TIK3UdmapState *s = opaque;
    uint16_t rid = is_write ? s->route_id_wr : s->route_id_rd;
    MemTxAttrs attrs = tr_data ? MEMTXATTRS_UNSPECIFIED
                               : (MemTxAttrs){ .memory = true };
    MemTxResult r;

    if (rid) {
        attrs = ti_k3_routeid_attrs(attrs, rid);
    }

    r = is_write ?
        dma_memory_write(&address_space_memory, addr, buf, len, attrs) :
        dma_memory_read(&address_space_memory, addr, buf, len, attrs);
    /*
     * Descriptors, TR records, responses and packet buffers are memory
     * only: one aimed at a register block or a hole is refused in
     * system/physmem.c before any device, so no CBASS null error names
     * the master; this line does. The engine's
     * own line names the channel. Once per direction until an access of
     * that direction succeeds again (a bad packet buffer would repeat it
     * for every packet).
     */
    if (r != MEMTX_OK && !tr_data && !s->mem_err_logged[is_write]) {
        s->mem_err_logged[is_write] = true;
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap %u: %s (route %u) "
                      "%s 0x%" PRIx64 " (%" PRIu64 " bytes)%s; once until "
                      "a %s succeeds again\n", s->tisci_dev_id,
                      s->route_name ? s->route_name : "the UDMAP", rid,
                      is_write ? "writing" : "reading", addr, len,
                      r == MEMTX_ACCESS_ERROR ? " refused: not RAM" :
                      " bus error", is_write ? "write" : "read");
    } else if (r == MEMTX_OK && !tr_data) {
        s->mem_err_logged[is_write] = false;
    }
    /*
     * A slave error (MEMTX_ERROR, e.g. a TRM block
     * under the "fault" policy) is CBA status 4 data error; a decode
     * error or a memory-only refusal (no RAM there) 1 addressing error
     * (VBUSM status, TRM Table 6-170/6-171; our reading).
     */
    if (r != MEMTX_OK) {
        s->eng.mem_cba_status = r == MEMTX_ERROR ? 4 : 1;
    }
    return r == MEMTX_OK;
}

/*
 * Emulation suspend (TRM SPRUJ52E 10.2.3.2.2.10, Table 10-115): with the
 * emulation control input ("emususp", GPIO in) high, GCFG EMU_CTRL SOFT 1
 * and FREE 0 suspend the DMA; input low, SOFT 0 or FREE 1: normal
 * operation. Suspended, no channel starts a new packet or descriptor: the
 * bottom half does not run the engine, and a PSI-L peer's packet (or TR
 * data) for an rchan is not taken (TI_K3_PSIL_NO_DESC), so the peer keeps
 * it and sends it again on the space notification the resume gives every
 * enabled paired rchan. The SoC drives no debug suspend into the input
 * (nothing in the model halts a core for a debugger), so on the machine
 * the DMA always runs normally; a test or a board model drives it.
 */
/* HW-VERIFY(dma): suspended, the engine stops between its runs: a host packet (sent whole) completes, but a block-copy or TR descriptor still running when its run's 1 MB budget ran out stops there until the resume, Rx TR data of a packet already begun is refused too, a Tx teardown (TDOWN) waits for the resume while an Rx teardown (the host's RCHANRT_CTL write or a peer's teardown packet) still completes; TI: TRM SPRUJ52E 10.2.3.2.2.10 (each channel stops at its next packet boundary, a packet in progress completes), silent on TR descriptors and teardowns; check: on a board, with a debugger halting the core whose suspend line feeds the main NAVSS (emususp) and EMU_CTRL (0x31150008) = 2, start a 4 MB block copy on a tchan just before the halt: the model is right if its BCNT (0x35000408 + ch*0x1000) stays below 4 MB during the halt */
static bool ti_k3_udmap_suspended(TIK3UdmapState *s)
{
    return s->emususp && (s->emu_ctrl & 2) &&   /* SOFT */
           !(s->emu_ctrl & 1);                  /* FREE */
}

/* A new emususp level or EMU_CTRL: on a resume, run and tell peers. */
static void ti_k3_udmap_emu_set(TIK3UdmapState *s, bool emususp,
                                uint32_t emu_ctrl)
{
    bool was = ti_k3_udmap_suspended(s);

    s->emususp = emususp;
    s->emu_ctrl = emu_ctrl;
    if (!was || ti_k3_udmap_suspended(s)) {
        return;
    }
    for (uint32_t i = 0; i < s->eng.num_rchans; i++) {
        TIK3UdmapChan *r = &s->eng.rchan[i];

        if (r->paired && (r->ctl & TI_K3_UDMAP_CTL_EN)) {
            r->space_pending = true;
        }
    }
    qemu_bh_schedule(s->bh);
}

static void ti_k3_udmap_emususp(void *opaque, int n, int level)
{
    TIK3UdmapState *s = TI_K3_UDMAP(opaque);

    ti_k3_udmap_emu_set(s, level != 0, s->emu_ctrl);
}

static bool ti_k3_udmap_emususp_needed(void *opaque)
{
    TIK3UdmapState *s = opaque;

    return s->emususp;
}

static const VMStateDescription vmstate_ti_k3_udmap_emususp = {
    .name = "ti-k3-udmap/emususp",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_k3_udmap_emususp_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(emususp, TIK3UdmapState),
        VMSTATE_END_OF_LIST()
    },
};

static void ti_k3_udmap_kick(void *opaque)
{
    TIK3UdmapState *s = opaque;

    qemu_bh_schedule(s->bh);
}

/* The clock stop acknowledges as the engine's state stands now. */
static void ti_k3_udmap_clkstop_update(TIK3UdmapState *s)
{
    qemu_set_irq(s->clkstop_ack[0],
                 ti_k3_udmap_engine_clkstop_ack(&s->eng, true));
    qemu_set_irq(s->clkstop_ack[1],
                 ti_k3_udmap_engine_clkstop_ack(&s->eng, false));
}

/*
 * "clkstop-req" line 0 tcs_clkstop_req, 1 rcs_clkstop_req (TRM
 * 10.2.3.2.2.6/7): the UDMA's own inputs; on the SoC the clock stop
 * controller that drives them is not named by the TRM, and nothing in
 * this machine drives them yet.
 */
static void ti_k3_udmap_clkstop_req(void *opaque, int n, int level)
{
    TIK3UdmapState *s = opaque;

    ti_k3_udmap_engine_clkstop(&s->eng, n == 0, level);
    ti_k3_udmap_clkstop_update(s);
}

static void ti_k3_udmap_bh(void *opaque)
{
    TIK3UdmapState *s = opaque;

    if (ti_k3_udmap_suspended(s)) {
        return;                 /* ti_k3_udmap_emu_set() runs it again */
    }
    if (ti_k3_udmap_engine_run(&s->eng, TI_K3_UDMAP_RUN_BUDGET)) {
        qemu_bh_schedule(s->bh);
    }
    ti_k3_udmap_clkstop_update(s);
}

static TIK3UdmapChan *thread_chan(TIK3UdmapState *s, uint32_t thread,
                                  bool tx);
static TIK3PsilEndpoint *psil_endpoint(TIK3UdmapState *s, uint32_t thread);
static void psil_relink(TIK3UdmapState *s);
static void ti_k3_udmap_chan_event(void *opaque, uint32_t gevt);
static bool psil_cfg(TIK3UdmapState *s, uint32_t thread, uint32_t addr,
                     bool write, uint32_t *val);

/*
 * The Rx flow ID firewall trapped a packet (TRM 10.1.3.15; workbook
 * RFLOWFWSTAT: once PEND is set the other fields are not modified until
 * software writes it to 0; RFLOWFWOES: the event).
 */
static void ti_k3_udmap_flow_fw(void *opaque, uint32_t flow, uint32_t ch)
{
    TIK3UdmapState *s = opaque;

    if (!(s->rflowfwstat & (1U << 31))) {
        s->rflowfwstat = (1U << 31) | (flow & 0x3fff) << 16 | (ch & 0x1ff);
        if (s->rflowfwoes != TI_K3_EVENT_NONE) {
            ti_k3_udmap_chan_event(s, s->rflowfwoes);
        }
    }
}

/*
 * A channel's PEERn register is the paired peer thread's realtime register
 * 0x400 + n, reached over PSI-L by the UDMAP's built-in proxy (TRM
 * 10.2.3.2.1; workbook TCHANRT_PEERn_j). The peer is the thread in the
 * channel's THREAD_j register. An endpoint with a cfg op gets the access;
 * a thread nobody answers for sets GCFG PSIL_TO.TOUT. The value is also
 * kept in the channel (the engine's view, and what endpoints without a
 * cfg op read with ti_k3_udmap_psil_peer()).
 * HW-VERIFY(dma): a PEERn access to a thread that does not exist sets GCFG_PSIL_TO.TOUT (bit 31) and reads 0; TI: workbook UDMAP GCFG_PSIL_TO "timeout watchdog on PSI-L config transactions", PEERn accesses not named; check: TCHAN_THREAD_j = 0xdf00, read TCHANRT_PEER8_j (0x35000220 + j*0x1000), then GCFG 0x31150010 bit 31
 */
static bool ti_k3_udmap_peer_access(TIK3UdmapState *s, bool tx, uint32_t ch,
                                    uint32_t n, bool write, uint32_t *val)
{
    TIK3UdmapChan *c = tx ? &s->eng.tchan[ch] : &s->eng.rchan[ch];
    uint32_t target = c->thread;
    TIK3UdmapChan *own = thread_chan(s, target, true);
    TIK3PsilEndpoint *ep;

    if (!own) {
        own = thread_chan(s, target, false);
    }
    if (own) {
        if (n == 8 && write) {
            own->psil_rt8 = *val & 0xe0000001;
        }
        return false;           /* the channel's stored value stands */
    }
    ep = psil_endpoint(s, target);
    if (!ep && s->psil_other &&
        psil_cfg(s->psil_other, target, 0x400 + n, write, val)) {
        return !write;          /* a thread of the other NAVSS answered */
    }
    if (!ep) {
        s->psil_to |= 1U << 31;
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: %s %u PEER%u: no PSI-L "
                      "thread 0x%04x answers, PSIL_TO.TOUT set\n",
                      tx ? "tchan" : "rchan", ch, n, target);
        if (!write) {
            *val = 0;
            return true;
        }
        return false;
    }
    if (ep->ops->cfg) {
        return ep->ops->cfg(ep->opaque, target, 0x400 + n, write, val) &&
               !write;
    }
    return false;
}

static void ti_k3_udmap_ring_notify(void *opaque, uint32_t ring)
{
    TIK3UdmapState *s = opaque;

    ti_k3_udmap_engine_ring_notify(&s->eng, ring);
}

static uint64_t ti_k3_udmap_gcfg_read(void *opaque, hwaddr off, unsigned size)
{
    TIK3UdmapState *s = opaque;
    uint64_t v = 0;

    switch (off) {
    case TI_K3_UDMAP_GCFG_REVISION:
        v = s->revision;
        break;
    case TI_K3_UDMAP_GCFG_PERF_CTRL:
        v = s->perf_ctrl;
        break;
    case TI_K3_UDMAP_GCFG_EMU_CTRL:
        v = s->emu_ctrl;
        break;
    case TI_K3_UDMAP_GCFG_PSIL_TO:
        v = s->psil_to;
        break;
    case TI_K3_UDMAP_GCFG_UTC_CTRL:
        v = s->utc_ctrl;
        break;
    case TI_K3_UDMAP_GCFG_CAP(0) ... TI_K3_UDMAP_GCFG_CAP(3):
        v = s->cap[(off - TI_K3_UDMAP_GCFG_CAP(0)) / 4];
        break;
    case TI_K3_UDMAP_GCFG_RFLOWFWOES:
        v = s->rflowfwoes;
        break;
    case TI_K3_UDMAP_GCFG_RFLOWFWSTAT:
        v = s->rflowfwstat;
        break;
    case TI_K3_UDMAP_GCFG_PERF(0) ... TI_K3_UDMAP_GCFG_PERF(3):
        v = s->perf[(off - TI_K3_UDMAP_GCFG_PERF(0)) / 4];
        break;
    case TI_K3_UDMAP_GCFG_PM(0) ... TI_K3_UDMAP_GCFG_PM(1):
        v = s->pm[(off - TI_K3_UDMAP_GCFG_PM(0)) / 4];
        break;
    case TI_K3_UDMAP_GCFG_DBGADDR:
        v = s->dbgaddr;
        break;
    case TI_K3_UDMAP_GCFG_DBGDATA:
        /* DBG_DATA R/NA 0h: the internal units' debug state */
        /* HW-VERIFY(dma): DBGDATA reads 0 whatever DBGADDR selects; TI: sheets 208/209 give DBGADDR's DBG_EN/DBG_UNIT/DBG_ADDR and DBGDATA "read only debug data" with no unit or offset map; check: on a board write DBGADDR (0x31150078) 0x80000000 | unit << 8 for units 0-3 and read DBGDATA (0x3115007C): nonzero data means the model lacks a map TI does not publish */
        if (!s->unimp_logged[0]) {
            s->unimp_logged[0] = true;
            qemu_log_mask(LOG_UNIMP, "ti-k3-udmap: GCFG DBGDATA (unit 0x%02x "
                          "offset 0x%02x) not modelled, reads 0\n",
                          (s->dbgaddr >> 8) & 0xff, s->dbgaddr & 0xff);
        }
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "ti-k3-udmap: GCFG read of 0x%02" HWADDR_PRIx
                      " not modelled, 0\n", off);
        break;
    }
    trace_ti_k3_udmap_gcfg_read(off, v);
    return v;
}

static void ti_k3_udmap_gcfg_write(void *opaque, hwaddr off, uint64_t v,
                                   unsigned size)
{
    TIK3UdmapState *s = opaque;

    trace_ti_k3_udmap_gcfg_write(off, v);
    switch (off) {
    /*
     * Each stores its R/W fields only (sheet 209 / 208 GCFG). PERF0-3
     * (virtualized read/write command throttling), PM0-1 (clock gating
     * inhibit) and DBGADDR (debug data select) have no effect in QEMU:
     * bus commands complete at once, there is no clock gating and no
     * published debug map. UTC_CTRL maps the external UTC channels
     * (echan_cnt 256 on the main UDMAP, 0 on the MCU one, TRM Table
     * 10-108) to their UTC threads: ti_k3_udmap_utc_send().
     */
    case TI_K3_UDMAP_GCFG_PERF_CTRL:
        s->perf_ctrl = v & 0xffff;              /* TIMEOUT_CNT */
        ti_k3_udmap_perf_update(s);
        break;
    case TI_K3_UDMAP_GCFG_EMU_CTRL:
        ti_k3_udmap_emu_set(s, s->emususp, v & 3);  /* SOFT, FREE */
        break;
    case TI_K3_UDMAP_GCFG_PSIL_TO:
        s->psil_to = v & 0x8000ffff;            /* TOUT, TOUT_CNT */
        break;
    case TI_K3_UDMAP_GCFG_UTC_CTRL:
        s->utc_ctrl = v & 0xffff;               /* UTC_CHAN_START */
        break;
    case TI_K3_UDMAP_GCFG_RFLOWFWOES:
        s->rflowfwoes = v & 0xffff;
        break;
    case TI_K3_UDMAP_GCFG_PERF(0) ... TI_K3_UDMAP_GCFG_PERF(3): {
        /* VRD_THRESHn 23:16, VWR_THRESHn 7:0; PERF2 VRD only, PERF3 VWR only */
        static const uint32_t mask[4] = { 0xff00ff, 0xff00ff, 0xff0000, 0xff };
        unsigned i = (off - TI_K3_UDMAP_GCFG_PERF(0)) / 4;

        s->perf[i] = v & mask[i];
        break;
    }
    case TI_K3_UDMAP_GCFG_PM(0) ... TI_K3_UDMAP_GCFG_PM(1):
        s->pm[(off - TI_K3_UDMAP_GCFG_PM(0)) / 4] = v;
        break;
    case TI_K3_UDMAP_GCFG_DBGADDR:
        s->dbgaddr = v & 0x8000ffff;            /* DBG_EN, DBG_UNIT, DBG_ADDR */
        break;
    case TI_K3_UDMAP_GCFG_RFLOWFWSTAT:
        /* PEND, FLOWID, CHANNEL, all R/W; set by the flow ID firewall */
        s->rflowfwstat = v & 0xbfff01ff;
        break;
    case TI_K3_UDMAP_GCFG_REVISION:
    case TI_K3_UDMAP_GCFG_CAP(0) ... TI_K3_UDMAP_GCFG_CAP(3):
    case TI_K3_UDMAP_GCFG_DBGDATA:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: GCFG 0x%02" HWADDR_PRIx
                      " is read-only\n", off);
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "ti-k3-udmap: GCFG write of 0x%02"
                      HWADDR_PRIx " not modelled\n", off);
        break;
    }
}

static const MemoryRegionOps ti_k3_udmap_gcfg_ops = {
    .read = ti_k3_udmap_gcfg_read,
    .write = ti_k3_udmap_gcfg_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 8 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

static uint64_t ti_k3_udmap_rt_read(TIK3UdmapState *s, bool tx, hwaddr addr)
{
    uint32_t ch = addr / TI_K3_UDMAP_RT_STRIDE;
    uint32_t off = addr % TI_K3_UDMAP_RT_STRIDE;
    uint32_t v;

    if (ch < (tx ? s->eng.num_tchans : s->eng.num_rchans) &&
        (off == TI_K3_UDMAP_RT_SWTRIG || off == TI_K3_UDMAP_RT_STATUS0 ||
         off == TI_K3_UDMAP_RT_STATUS1 ||
         (off >= TI_K3_UDMAP_RT_STDATA && off < TI_K3_UDMAP_RT_PEER(0)))) {
        /*
         * SWTRIG is write-only (TRIGGER NA/W); STATUS0/1 have no field;
         * STDATA_j_k STATE_INFO R/NA 0h ("See Tx state mapping table",
         * which the TRM does not give): all read 0 (sheet 209/208).
         */
        /* HW-VERIFY(dma): TCHANRT/RCHANRT STATUS0_j and STATUS1_j read 0 and ignore writes; TI: workbook sheets 208/209 give the two registers no field (31:0 RESERVED, reset 0h, "a read only view of channel status bits"), so the silicon may report undocumented bits there; check: on the EVM read 0x35000040/0x35000044 + ch*0x1000 and 0x34000040/0x34000044 + ch*0x1000 for an idle and for a running channel (e.g. Linux's memcpy tchan during a dmatest run): anything but 0 means bits TI does not document */
        /*
         * STATUS0/1 are complete as TI gives them (no field); STDATA is
         * the channel state RAM, whose mapping the TRM does not give.
         */
        if (off >= TI_K3_UDMAP_RT_STDATA && !s->unimp_logged[3]) {
            s->unimp_logged[3] = true;
            qemu_log_mask(LOG_UNIMP, "ti-k3-udmap: %s STDATA (channel state "
                          "RAM) not modelled, read 0\n",
                          tx ? "tchanrt" : "rchanrt");
        }
        trace_ti_k3_udmap_rt_read(tx ? "tchan" : "rchan", ch, off, 0);
        return 0;
    }
    if (!ti_k3_udmap_engine_rt_read(&s->eng, tx, ch, off, &v)) {
        qemu_log_mask(LOG_UNIMP, "ti-k3-udmap: %s %u read of 0x%03x not "
                      "modelled, 0\n", tx ? "tchanrt" : "rchanrt", ch, off);
    } else if (off >= TI_K3_UDMAP_RT_PEER(0) &&
               off < TI_K3_UDMAP_RT_PEER(TI_K3_UDMAP_RT_PEER_NUM)) {
        uint32_t pv = v;

        if (ti_k3_udmap_peer_access(s, tx, ch,
                                    (off - TI_K3_UDMAP_RT_PEER(0)) / 4,
                                    false, &pv)) {
            v = pv;
        }
    }
    trace_ti_k3_udmap_rt_read(tx ? "tchan" : "rchan", ch, off, v);
    return v;
}

static void ti_k3_udmap_rt_write(TIK3UdmapState *s, bool tx, hwaddr addr,
                                 uint64_t v)
{
    uint32_t ch = addr / TI_K3_UDMAP_RT_STRIDE;
    uint32_t off = addr % TI_K3_UDMAP_RT_STRIDE;

    trace_ti_k3_udmap_rt_write(tx ? "tchan" : "rchan", ch, off, v);
    if (ch < (tx ? s->eng.num_tchans : s->eng.num_rchans) &&
        off >= TI_K3_UDMAP_RT_PEER(0) &&
        off < TI_K3_UDMAP_RT_PEER(TI_K3_UDMAP_RT_PEER_NUM) && !(off & 3)) {
        uint32_t pv = v;

        ti_k3_udmap_peer_access(s, tx, ch,
                                (off - TI_K3_UDMAP_RT_PEER(0)) / 4, true,
                                &pv);
    }
    if (!tx && ch < s->eng.num_rchans &&
        off >= TI_K3_UDMAP_RT_STDATA && off < TI_K3_UDMAP_RT_PEER(0)) {
        /*
         * RCHANRT_STDATA_j_k STATE_INFO is R/W in sheet 209 (TCHANRT's is
         * R/NA): a window onto the Rx state RAM, which the model has not;
         * the write is taken and has no effect, reads stay 0.
         */
        /* HW-VERIFY(dma): TCHANRT/RCHANRT_STDATA_j_k read 0 on an idle and on a running channel; TI: sheets 208/209 STATE_INFO reset 0h, "see Tx/Rx state mapping table", a table neither the TRM nor the workbook gives; check: on a board read STDATA_j_0..95 of a busy tchan (0x35000080 + j*0x1000) during a large block copy: nonzero words mean working state the model does not keep */
        if (!s->unimp_logged[4]) {
            s->unimp_logged[4] = true;
            qemu_log_mask(LOG_UNIMP, "ti-k3-udmap: rchanrt STDATA write "
                          "(Rx state RAM) not modelled, ignored\n");
        }
        return;
    }
    if (ch < (tx ? s->eng.num_tchans : s->eng.num_rchans) &&
        (off == TI_K3_UDMAP_RT_STATUS0 || off == TI_K3_UDMAP_RT_STATUS1 ||
         (off >= TI_K3_UDMAP_RT_STDATA && off < TI_K3_UDMAP_RT_PEER(0)))) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: %s %u 0x%03x is "
                      "read-only\n", tx ? "tchanrt" : "rchanrt", ch, off);
        return;
    }
    if (!ti_k3_udmap_engine_rt_write(&s->eng, tx, ch, off, v)) {
        qemu_log_mask(LOG_UNIMP, "ti-k3-udmap: %s %u write of 0x%03x not "
                      "modelled\n", tx ? "tchanrt" : "rchanrt", ch, off);
    }
    ti_k3_udmap_clkstop_update(s);
}

static uint64_t ti_k3_udmap_tchanrt_read(void *opaque, hwaddr addr,
                                         unsigned size)
{
    return ti_k3_udmap_rt_read(opaque, true, addr);
}

static void ti_k3_udmap_tchanrt_write(void *opaque, hwaddr addr, uint64_t v,
                                      unsigned size)
{
    ti_k3_udmap_rt_write(opaque, true, addr, v);
}

static uint64_t ti_k3_udmap_rchanrt_read(void *opaque, hwaddr addr,
                                         unsigned size)
{
    return ti_k3_udmap_rt_read(opaque, false, addr);
}

static void ti_k3_udmap_rchanrt_write(void *opaque, hwaddr addr, uint64_t v,
                                      unsigned size)
{
    ti_k3_udmap_rt_write(opaque, false, addr, v);
}

static const MemoryRegionOps ti_k3_udmap_tchanrt_ops = {
    .read = ti_k3_udmap_tchanrt_read,
    .write = ti_k3_udmap_tchanrt_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 8 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

static const MemoryRegionOps ti_k3_udmap_rchanrt_ops = {
    .read = ti_k3_udmap_rchanrt_read,
    .write = ti_k3_udmap_rchanrt_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 8 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

/* Tx channel @ch: a tchan, or an echan after the last tchan; or NULL */
static TIK3UdmapChan *ti_k3_udmap_tx_chan(TIK3UdmapState *s, uint32_t ch)
{
    if (ch < s->eng.num_tchans) {
        return &s->eng.tchan[ch];
    }
    return ch - s->eng.num_tchans < s->eng.num_echans ?
           &s->eng.echan[ch - s->eng.num_tchans] : NULL;
}

static bool chan_type_ok(uint8_t type, bool tx)
{
    switch (type) {
    case TI_K3_UDMAP_CHAN_PKT_PBRR:
    case TI_K3_UDMAP_CHAN_3RDP_PBRR:
    case TI_K3_UDMAP_CHAN_3RDP_PBVR:
    case TI_K3_UDMAP_CHAN_BCOPY_PBRR:
    case TI_K3_UDMAP_CHAN_BCOPY_PBVR:
        return true;
    case TI_K3_UDMAP_CHAN_PKT_PBRR_SB:
        return !tx;
    }
    return false;
}

/*
 * The TCHAN, RCHAN and RFLOW configuration regions (sheets 209/208 and
 * 210): views of the state RM_UDMAP_TX_CH_CFG, RX_CH_CFG, FLOW_CFG and
 * FLOW_SIZE_THRESH_CFG set, so the firmware's view and the engine's are
 * one. Writes store the R/W fields and take effect as a TISCI message
 * would; a channel's registers "may only be written when the channel is
 * disabled" (TCFG_j): a write with EN set is a guest error and ignored.
 */
static uint32_t chcfg_get(TIK3UdmapChan *c, bool tx, uint32_t off, bool *ok)
{
    *ok = true;
    switch (off) {
    case TI_K3_UDMAP_CFG_CFG:
        return (uint32_t)(c->pause_on_err & 1) << 31 |
               (tx ? (c->filt_einfo & 1) << 30 | (c->filt_pswords & 1) << 29
                   : (c->ignore_short & 1) << 15 | (c->ignore_long & 1) << 14) |
               (c->atype & 3) << 24 | (c->chan_type & 0xf) << 16 |
               (c->burst_size & 3) << 10 |
               (tx ? (c->tdtype & 1) << 9 | (c->supr_tdpkt & 1) << 8 : 0) |
               (c->fetch_size & 0x7f);
    case TI_K3_UDMAP_CFG_TCREDIT:
        if (tx) {
            return c->credit_count & 7;
        }
        break;
    case TI_K3_UDMAP_CFG_CQ:
        return c->cq;
    case TI_K3_UDMAP_CFG_OES:
        return c->event;
    case TI_K3_UDMAP_CFG_EOES:
        return c->err_event;
    case TI_K3_UDMAP_CFG_PRI_CTRL:
        return (c->priority & 7) << 28 | (c->qos & 7) << 16 |
               (c->orderid & 0xf);
    case TI_K3_UDMAP_CFG_THREAD:
        return c->thread;
    case TI_K3_UDMAP_CFG_TFIFO_DEPTH:
        if (tx) {
            return c->fdepth;
        }
        break;
    case TI_K3_UDMAP_CFG_ST_SCHED:
        return c->sched_priority & 3;
    case TI_K3_UDMAP_CFG_RFLOW_RNG:
        if (!tx) {
            return (c->flowid_cnt & 0x7fff) << 16 | (c->flowid_start & 0x3fff);
        }
        break;
    }
    *ok = false;
    return 0;
}

static bool chcfg_set(TIK3UdmapState *s, TIK3UdmapChan *c, bool tx,
                      uint32_t ch, uint32_t off, uint32_t v)
{
    bool ok;

    chcfg_get(c, tx, off, &ok);
    if (!ok) {
        return false;
    }
    /*
     * TCFG_j / RCFG_j and TCQ_j / RCQ_j take writes only while the
     * channel is off (workbook sheet 209); the other registers carry
     * no such line and take a write at any time (the independent flow
     * firewall case sets RFLOW_RNG on an enabled channel).
     */
    /* HW-VERIFY(dma): a write to TCFG/RCFG (offset 0) or TCQ/RCQ (offset 0x14) is ignored while the channel's realtime CTL.EN is 1, and the other TCHAN/RCHAN configuration registers (TCREDIT, TOES, TEOES, TPRI_CTRL, THREAD, TFIFO_DEPTH, TST_SCHED, RFLOW_RNG and the RCHAN set) take a write at any time; TI: workbook sheet 209 TCFG_j/RCFG_j and TCQ_j/RCQ_j "may only be written when the channel is disabled", no such line on the other registers; what a write to an enabled channel does is not said; check: the regions are firewalled to the DMSC (normal path: TISCI RM_UDMAP_TX_CH_CFG 0x1205), so by JTAG on the SMS core or with the firewall opened: on an enabled idle tchan read TCFG at 0x30B00000 + ch*0x100 and TCQ at 0x30B00014 + ch*0x100, write other values to both and read again: both old means the model is right */
    if ((c->ctl & TI_K3_UDMAP_CTL_EN) &&
        (off == TI_K3_UDMAP_CFG_CFG || off == TI_K3_UDMAP_CFG_CQ)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: %s %u cfg 0x%02x "
                      "written while enabled, ignored\n",
                      tx ? "tchan" : "rchan", ch, off);
        return true;
    }
    switch (off) {
    case TI_K3_UDMAP_CFG_CFG:
        c->pause_on_err = v >> 31;
        c->atype = (v >> 24) & 3;
        c->chan_type = (v >> 16) & 0xf;
        c->burst_size = (v >> 10) & 3;
        c->fetch_size = v & 0x7f;
        if (tx) {
            c->filt_einfo = (v >> 30) & 1;
            c->filt_pswords = (v >> 29) & 1;
            c->tdtype = (v >> 9) & 1;
            c->supr_tdpkt = (v >> 8) & 1;
        } else {
            c->ignore_short = (v >> 15) & 1;
            c->ignore_long = (v >> 14) & 1;
        }
        if (c->chan_type && !chan_type_ok(c->chan_type, tx)) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: %s %u channel type "
                          "%u is reserved; stored, the channel does nothing\n",
                          tx ? "tchan" : "rchan", ch, c->chan_type);
        }
        break;
    case TI_K3_UDMAP_CFG_TCREDIT:
        c->credit_count = v & 7;
        if (c->ext) {
            /* credit given: a TR held for want of it may go */
            ti_k3_udmap_engine_utc_kick(&s->eng, ch - s->eng.num_tchans);
        }
        break;
    case TI_K3_UDMAP_CFG_CQ:
        c->cq = v & 0xffff;
        break;
    case TI_K3_UDMAP_CFG_OES:
        c->event = v & 0xffff;
        break;
    case TI_K3_UDMAP_CFG_EOES:
        c->err_event = v & 0xffff;
        break;
    case TI_K3_UDMAP_CFG_PRI_CTRL:
        c->priority = (v >> 28) & 7;
        c->qos = (v >> 16) & 7;
        c->orderid = v & 0xf;
        break;
    case TI_K3_UDMAP_CFG_THREAD:
        /*
         * THREAD_ID: the peer thread the channel's transactions name
         * (workbook TCHAN_THREAD_j); the PSI-L link itself is the threads'
         * pairing registers (ti_k3_udmap_psil_cfg_write()).
         */
        c->thread = v & 0xffff;
        psil_relink(s);
        break;
    case TI_K3_UDMAP_CFG_TFIFO_DEPTH:
        /*
         * FDEPTH is 12:0 on the main UDMAP (reset 1000h, sheet 209) and
         * 10:0 on the MCU one (reset 400h, sheet 208): the field is as
         * wide as its reset, the largest depth. Stored only: the model
         * has no Tx FIFO, a depth changes no transfer.
         */
        /* HW-VERIFY(dma): every tchan's TFIFO_DEPTH resets to 1000h (main) / 400h (MCU) whatever its class, and a depth below the PSI-L width or not a multiple of it is stored as written; TI: sheets 208/209 say the reset "varies by channel class" (normal, high, ultra-high capacity) without the per-class buffer sizes, and give the minimum and the multiple rule without saying what a bad write does; check: on a board read TFIFO_DEPTH_j of tchan 0 (normal), the first high and the first ultra-high capacity tchan (CAP3) at 0x30B00070 + j*0x100, write 3 to one and read back */
        c->fdepth = v & ((s->tfifo_depth_reset << 1) - 1);
        break;
    case TI_K3_UDMAP_CFG_ST_SCHED:
        c->sched_priority = v & 3;
        break;
    case TI_K3_UDMAP_CFG_RFLOW_RNG:
        c->flowid_cnt = (v >> 16) & 0x7fff;
        c->flowid_start = v & 0x3fff;
        break;
    }
    return true;
}

static uint64_t ti_k3_udmap_chcfg_read(TIK3UdmapState *s, bool tx,
                                       hwaddr addr)
{
    uint32_t ch = addr / TI_K3_UDMAP_CHCFG_STRIDE;
    uint32_t off = addr % TI_K3_UDMAP_CHCFG_STRIDE;
    TIK3UdmapChan *c = NULL;
    uint32_t v = 0;
    bool ok = false;

    c = tx ? ti_k3_udmap_tx_chan(s, ch) :
        ch < s->eng.num_rchans ? &s->eng.rchan[ch] : NULL;
    if (c) {
        v = chcfg_get(c, tx, off, &ok);
    }
    if (!ok) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: %s cfg read of 0x%"
                      HWADDR_PRIx ": no register\n", tx ? "tchan" : "rchan",
                      addr);
    }
    trace_ti_k3_udmap_rt_read(tx ? "tchan-cfg" : "rchan-cfg", ch, off, v);
    return v;
}

static void ti_k3_udmap_chcfg_write(TIK3UdmapState *s, bool tx, hwaddr addr,
                                    uint64_t v)
{
    uint32_t ch = addr / TI_K3_UDMAP_CHCFG_STRIDE;
    uint32_t off = addr % TI_K3_UDMAP_CHCFG_STRIDE;
    TIK3UdmapChan *c;

    trace_ti_k3_udmap_rt_write(tx ? "tchan-cfg" : "rchan-cfg", ch, off, v);
    c = tx ? ti_k3_udmap_tx_chan(s, ch) :
        ch < s->eng.num_rchans ? &s->eng.rchan[ch] : NULL;
    if (!c || !chcfg_set(s, c, tx, ch, off, v)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: %s cfg write of 0x%"
                      HWADDR_PRIx ": no register\n", tx ? "tchan" : "rchan",
                      addr);
    }
}

/*
 * TRM 10.1.3.3 and 10.1.3.11: every write to the Tx (Rx) channel
 * configuration registers overwrites the channel state "for all bytes that
 * are enabled for the write transaction". An 8- or 16-bit write therefore
 * replaces only the bytes it carries: the other bytes of the 32-bit
 * register keep their value (read, merge, write the whole register).
 * A sub-word read returns the addressed bytes of the register.
 */
static uint32_t ti_k3_udmap_subword_merge(uint32_t old, hwaddr addr,
                                          uint64_t v, unsigned size)
{
    unsigned shift = (addr & 3) * 8;
    uint32_t mask = (size >= 4 ? 0xffffffffu : ((1u << (size * 8)) - 1))
                    << shift;

    return (old & ~mask) | (((uint32_t)v << shift) & mask);
}

static uint64_t ti_k3_udmap_subword_extract(uint32_t v, hwaddr addr,
                                            unsigned size)
{
    return size >= 4 ? v : (v >> ((addr & 3) * 8)) &
                           ((1u << (size * 8)) - 1);
}

static uint64_t ti_k3_udmap_tchan_read(void *opaque, hwaddr addr, unsigned size)
{
    return ti_k3_udmap_subword_extract(
        ti_k3_udmap_chcfg_read(opaque, true, addr & ~3ULL), addr, size);
}

static void ti_k3_udmap_tchan_write(void *opaque, hwaddr addr, uint64_t v,
                                    unsigned size)
{
    if (size < 4) {
        v = ti_k3_udmap_subword_merge(
            ti_k3_udmap_chcfg_read(opaque, true, addr & ~3ULL), addr, v, size);
    }
    ti_k3_udmap_chcfg_write(opaque, true, addr & ~3ULL, v);
}

static uint64_t ti_k3_udmap_rchan_read(void *opaque, hwaddr addr, unsigned size)
{
    return ti_k3_udmap_subword_extract(
        ti_k3_udmap_chcfg_read(opaque, false, addr & ~3ULL), addr, size);
}

static void ti_k3_udmap_rchan_write(void *opaque, hwaddr addr, uint64_t v,
                                    unsigned size)
{
    if (size < 4) {
        v = ti_k3_udmap_subword_merge(
            ti_k3_udmap_chcfg_read(opaque, false, addr & ~3ULL), addr, v,
            size);
    }
    ti_k3_udmap_chcfg_write(opaque, false, addr & ~3ULL, v);
}

/* RFA-RFH (sheet 210, NAVSS_UDMAP_0_UDMASS_UDMAP0_CFG_RFLOW) */
static uint32_t rflow_get(const TIK3UdmapFlow *f, unsigned r)
{
    switch (r) {
    case 0:
        return (f->einfo_present & 1) << 30 | (f->psinfo_present & 1) << 29 |
               (f->error_handling & 1) << 28 | (f->desc_type & 3) << 26 |
               (f->ps_location & 1) << 25 | (f->sop_offset & 0x1ff) << 16 |
               f->dest_qnum;
    case 1:
        return (uint32_t)f->src_tag_hi << 24 | f->src_tag_lo << 16 |
               f->dest_tag_hi << 8 | f->dest_tag_lo;
    case 2:
        return (f->src_tag_hi_sel & 7) << 28 | (f->src_tag_lo_sel & 7) << 24 |
               (f->dest_tag_hi_sel & 7) << 20 | (f->dest_tag_lo_sel & 7) << 16 |
               (f->size_thresh_en & 7);
    case 3:
        return (uint32_t)f->fdq_qnum[0] << 16 | f->fdq_qnum[1];
    case 4:
        return (uint32_t)f->fdq_qnum[2] << 16 | f->fdq_qnum[3];
    case 5:
        return (uint32_t)f->size_thresh[0] << 16 | f->size_thresh[1];
    case 6:
        return (uint32_t)f->size_thresh[2] << 16 | f->fdq0_sz_qnum[0];
    default:
        return (uint32_t)f->fdq0_sz_qnum[1] << 16 | f->fdq0_sz_qnum[2];
    }
}

static void rflow_set(TIK3UdmapFlow *f, unsigned r, uint32_t v)
{
    switch (r) {
    case 0:
        f->einfo_present = (v >> 30) & 1;
        f->psinfo_present = (v >> 29) & 1;
        f->error_handling = (v >> 28) & 1;
        f->desc_type = (v >> 26) & 3;
        f->ps_location = (v >> 25) & 1;
        f->sop_offset = (v >> 16) & 0x1ff;
        f->dest_qnum = v & 0xffff;
        f->valid |= 0x4003f;
        break;
    case 1:
        f->src_tag_hi = v >> 24;
        f->src_tag_lo = v >> 16;
        f->dest_tag_hi = v >> 8;
        f->dest_tag_lo = v;
        f->valid |= 0x3c0;
        break;
    case 2:
        f->src_tag_hi_sel = (v >> 28) & 7;
        f->src_tag_lo_sel = (v >> 24) & 7;
        f->dest_tag_hi_sel = (v >> 20) & 7;
        f->dest_tag_lo_sel = (v >> 16) & 7;
        f->size_thresh_en = v & 7;
        f->valid |= 0x3c00;
        break;
    case 3:
        f->fdq_qnum[0] = v >> 16;
        f->fdq_qnum[1] = v;
        f->valid |= 0xc000;
        break;
    case 4:
        f->fdq_qnum[2] = v >> 16;
        f->fdq_qnum[3] = v;
        f->valid |= 0x30000;
        break;
    case 5:
        f->size_thresh[0] = v >> 16;
        f->size_thresh[1] = v;
        break;
    case 6:
        f->size_thresh[2] = v >> 16;
        f->fdq0_sz_qnum[0] = v;
        break;
    default:
        f->fdq0_sz_qnum[1] = v >> 16;
        f->fdq0_sz_qnum[2] = v;
        break;
    }
}

static uint64_t ti_k3_udmap_rflow_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3UdmapState *s = opaque;
    uint32_t n = addr / TI_K3_UDMAP_RFLOW_STRIDE;
    uint32_t r = (addr % TI_K3_UDMAP_RFLOW_STRIDE) / 4;
    uint32_t v = 0;

    if (n < s->eng.num_rflows && r < TI_K3_UDMAP_RFLOW_REGS) {
        v = rflow_get(&s->eng.rflow[n], r);
    } else {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: rflow read of 0x%"
                      HWADDR_PRIx ": no register\n", addr);
    }
    trace_ti_k3_udmap_rt_read("rflow", n, r * 4, v);
    return ti_k3_udmap_subword_extract(v, addr, size);
}

static void ti_k3_udmap_rflow_write(void *opaque, hwaddr addr, uint64_t v,
                                    unsigned size)
{
    TIK3UdmapState *s = opaque;
    uint32_t n = addr / TI_K3_UDMAP_RFLOW_STRIDE;
    uint32_t r = (addr % TI_K3_UDMAP_RFLOW_STRIDE) / 4;

    trace_ti_k3_udmap_rt_write("rflow", n, r * 4, v);
    if (n < s->eng.num_rflows && r < TI_K3_UDMAP_RFLOW_REGS) {
        /* byte enables, as for the channel configuration (10.1.3.11) */
        if (size < 4) {
            v = ti_k3_udmap_subword_merge(rflow_get(&s->eng.rflow[n], r),
                                          addr, v, size);
        }
        rflow_set(&s->eng.rflow[n], r, v);
    } else {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: rflow write of 0x%"
                      HWADDR_PRIx ": no register\n", addr);
    }
}

static const MemoryRegionOps ti_k3_udmap_tchan_ops = {
    .read = ti_k3_udmap_tchan_read,
    .write = ti_k3_udmap_tchan_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
};

static const MemoryRegionOps ti_k3_udmap_rchan_ops = {
    .read = ti_k3_udmap_rchan_read,
    .write = ti_k3_udmap_rchan_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
};

static const MemoryRegionOps ti_k3_udmap_rflow_ops = {
    .read = ti_k3_udmap_rflow_read,
    .write = ti_k3_udmap_rflow_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
};

static void ch_cfg_common(TIK3UdmapChan *c, const TIK3UdmapChCfg *cfg)
{
    uint32_t v = cfg->valid;

    if (v & TI_K3_UDMAP_CH_PAUSE_ON_ERR) {
        c->pause_on_err = cfg->pause_on_err;
    }
    if (v & TI_K3_UDMAP_CH_ATYPE) {
        c->atype = cfg->atype;
    }
    if (v & TI_K3_UDMAP_CH_CHAN_TYPE) {
        c->chan_type = cfg->chan_type;
    }
    if (v & TI_K3_UDMAP_CH_FETCH_SIZE) {
        c->fetch_size = cfg->fetch_size;
    }
    if (v & TI_K3_UDMAP_CH_CQ_QNUM) {
        c->cq = cfg->cq_qnum;
    }
    if (v & TI_K3_UDMAP_CH_PRIORITY) {
        c->priority = cfg->priority;
    }
    if (v & TI_K3_UDMAP_CH_QOS) {
        c->qos = cfg->qos;
    }
    if (v & TI_K3_UDMAP_CH_ORDER_ID) {
        c->orderid = cfg->orderid;
    }
    if (v & TI_K3_UDMAP_CH_SCHED_PRIORITY) {
        c->sched_priority = cfg->sched_priority;
    }
    if (v & TI_K3_UDMAP_CH_BURST_SIZE) {
        c->burst_size = cfg->burst_size;
    }
}

bool ti_k3_udmap_tx_ch_cfg(TIK3UdmapState *s, uint32_t index,
                           const TIK3UdmapChCfg *cfg)
{
    TIK3UdmapChan *c;
    uint32_t v = cfg->valid;

    c = ti_k3_udmap_tx_chan(s, index);
    if (!c ||
        ((v & TI_K3_UDMAP_CH_CHAN_TYPE) && !chan_type_ok(cfg->chan_type,
                                                         true))) {
        return false;
    }
    ch_cfg_common(c, cfg);
    if (v & TI_K3_UDMAP_TX_FILT_EINFO) {
        c->filt_einfo = cfg->filt_einfo;
    }
    if (v & TI_K3_UDMAP_TX_FILT_PSWORDS) {
        c->filt_pswords = cfg->filt_pswords;
    }
    if (v & TI_K3_UDMAP_TX_SUPR_TDPKT) {
        c->supr_tdpkt = cfg->supr_tdpkt;
    }
    if (v & TI_K3_UDMAP_TX_CREDIT_COUNT) {
        c->credit_count = cfg->credit_count;
    }
    if (v & TI_K3_UDMAP_TX_FDEPTH) {
        /* the TFIFO_DEPTH_j field: 12:0 main, 10:0 MCU */
        c->fdepth = cfg->fdepth & ((s->tfifo_depth_reset << 1) - 1);
    }
    if (v & TI_K3_UDMAP_TX_TDTYPE) {
        c->tdtype = cfg->tdtype;
    }
    if (v & TI_K3_UDMAP_TX_EXT_CH_TYPE) {
        c->ext_ch_type = cfg->ext_ch_type;
    }
    trace_ti_k3_udmap_ch_cfg("tchan", index, v, c->chan_type, c->cq);
    return true;
}

bool ti_k3_udmap_rx_ch_cfg(TIK3UdmapState *s, uint32_t index,
                           const TIK3UdmapChCfg *cfg)
{
    TIK3UdmapChan *c;
    uint32_t v = cfg->valid;

    if (index >= s->eng.num_rchans ||
        ((v & TI_K3_UDMAP_CH_CHAN_TYPE) && !chan_type_ok(cfg->chan_type,
                                                         false))) {
        return false;
    }
    c = &s->eng.rchan[index];
    ch_cfg_common(c, cfg);
    /* flowid_cnt 0 is what Linux sends for block copy: no extra flows. */
    if (v & TI_K3_UDMAP_RX_FLOWID_START) {
        c->flowid_start = cfg->flowid_start;
    }
    if (v & TI_K3_UDMAP_RX_FLOWID_CNT) {
        c->flowid_cnt = cfg->flowid_cnt;
    }
    if (v & TI_K3_UDMAP_RX_IGNORE_SHORT) {
        c->ignore_short = cfg->ignore_short;
    }
    if (v & TI_K3_UDMAP_RX_IGNORE_LONG) {
        c->ignore_long = cfg->ignore_long;
    }
    trace_ti_k3_udmap_ch_cfg("rchan", index, v, c->chan_type, c->cq);
    return true;
}

bool ti_k3_udmap_flow_cfg(TIK3UdmapState *s, uint32_t index, uint32_t valid,
                          const TIK3UdmapFlow *in)
{
    TIK3UdmapFlow *f;

    if (index >= s->eng.num_rflows) {
        return false;
    }
    f = &s->eng.rflow[index];
#define FLOW_FIELD(bit, field) \
    if (valid & (1U << (bit))) {       \
        f->field = in->field;          \
    }
    FLOW_FIELD(0, einfo_present);
    FLOW_FIELD(1, psinfo_present);
    FLOW_FIELD(2, error_handling);
    FLOW_FIELD(3, desc_type);
    FLOW_FIELD(4, sop_offset);
    FLOW_FIELD(5, dest_qnum);
    FLOW_FIELD(6, src_tag_hi);
    FLOW_FIELD(7, src_tag_lo);
    FLOW_FIELD(8, dest_tag_hi);
    FLOW_FIELD(9, dest_tag_lo);
    FLOW_FIELD(10, src_tag_hi_sel);
    FLOW_FIELD(11, src_tag_lo_sel);
    FLOW_FIELD(12, dest_tag_hi_sel);
    FLOW_FIELD(13, dest_tag_lo_sel);
    FLOW_FIELD(14, fdq_qnum[0]);
    FLOW_FIELD(15, fdq_qnum[1]);
    FLOW_FIELD(16, fdq_qnum[2]);
    FLOW_FIELD(17, fdq_qnum[3]);
    FLOW_FIELD(18, ps_location);
#undef FLOW_FIELD
    f->valid |= valid & 0x7ffff;
    trace_ti_k3_udmap_flow_cfg(index, valid);
    return true;
}

bool ti_k3_udmap_flow_size_thresh_cfg(TIK3UdmapState *s, uint32_t index,
                                      uint32_t valid,
                                      const TIK3UdmapFlow *in)
{
    TIK3UdmapFlow *f;

    if (index >= s->eng.num_rflows) {
        return false;
    }
    f = &s->eng.rflow[index];
    for (int i = 0; i < 3; i++) {
        if (valid & (1U << i)) {
            f->size_thresh[i] = in->size_thresh[i];
        }
        if (valid & (1U << (3 + i))) {
            f->fdq0_sz_qnum[i] = in->fdq0_sz_qnum[i];
        }
    }
    if (valid & (1U << 6)) {
        f->size_thresh_en = in->size_thresh_en & 7;
    }
    f->sz_valid |= valid & 0x7f;
    trace_ti_k3_udmap_flow_cfg(index, valid);
    return true;
}

void ti_k3_udmap_gcfg_cfg(TIK3UdmapState *s, uint32_t valid,
                          uint32_t perf_ctrl, uint32_t emu_ctrl,
                          uint32_t psil_to)
{
    if (valid & (1U << 0)) {
        s->perf_ctrl = perf_ctrl;
        ti_k3_udmap_perf_update(s);
    }
    if (valid & (1U << 1)) {
        ti_k3_udmap_emu_set(s, s->emususp, emu_ctrl & 3);
    }
    if (valid & (1U << 2)) {
        s->psil_to = psil_to;
    }
}

/* The tchan (@tx) or rchan a PSI-L thread is, or NULL. */
static TIK3UdmapChan *thread_chan(TIK3UdmapState *s, uint32_t thread,
                                  bool tx)
{
    uint32_t base = s->psil_base | (tx ? 0 : TI_K3_PSIL_DST_THREAD);
    uint32_t n = tx ? s->eng.num_tchans : s->eng.num_rchans;

    if (thread < base || thread - base >= n) {
        return NULL;
    }
    return tx ? &s->eng.tchan[thread - base] : &s->eng.rchan[thread - base];
}

bool ti_k3_udmap_owns_thread(TIK3UdmapState *s, uint32_t thread)
{
    return thread_chan(s, thread, true) || thread_chan(s, thread, false);
}

/*
 * Which event register @index names: *@reg the channel's OES or EOES
 * (*@tx, *@ch), or NULL with true for RFLOWFWOES (*@reg then points at
 * it); false if none.
 */
static bool event_reg(TIK3UdmapState *s, uint32_t index, bool *tx,
                      uint32_t *ch, uint16_t **reg, uint32_t **greg)
{
    uint32_t n;
    bool err;

    *reg = NULL;
    *greg = NULL;
    if (index == s->rflowfw_evt) {
        *greg = &s->rflowfwoes;
        return true;
    }
    if (index < s->tchan_eoes) {
        *tx = true, err = false, n = index;
    } else if (index < s->rchan_oes) {
        *tx = true, err = true, n = index - s->tchan_eoes;
    } else if (index < s->rchan_eoes) {
        *tx = false, err = false, n = index - s->rchan_oes;
    } else if (index < s->rflowfw_evt) {
        *tx = false, err = true, n = index - s->rchan_eoes;
    } else {
        return false;
    }
    if (n >= (*tx ? s->eng.num_tchans : s->eng.num_rchans)) {
        return false;
    }
    *ch = n;
    {
        TIK3UdmapChan *c = *tx ? &s->eng.tchan[n] : &s->eng.rchan[n];

        *reg = err ? &c->err_event : &c->event;
    }
    return true;
}

bool ti_k3_udmap_event_chan(TIK3UdmapState *s, uint32_t index, bool *tx,
                            uint32_t *ch)
{
    uint16_t *reg;
    uint32_t *greg;

    return event_reg(s, index, tx, ch, &reg, &greg) && reg;
}

bool ti_k3_udmap_event_is_global(TIK3UdmapState *s, uint32_t index)
{
    return index == s->rflowfw_evt;
}

bool ti_k3_udmap_set_event(TIK3UdmapState *s, uint32_t index, uint32_t gevt)
{
    uint16_t *reg;
    uint32_t *greg, ch;
    bool tx;

    if (!event_reg(s, index, &tx, &ch, &reg, &greg)) {
        return false;
    }
    if (reg) {
        trace_ti_k3_udmap_set_event(s->tisci_dev_id, index, *reg, gevt);
        *reg = gevt;
    } else {
        trace_ti_k3_udmap_set_event(s->tisci_dev_id, index, *greg, gevt);
        *greg = gevt & 0xffff;
    }
    return true;
}

uint32_t ti_k3_udmap_get_event(TIK3UdmapState *s, uint32_t index)
{
    uint16_t *reg;
    uint32_t *greg, ch;
    bool tx;

    if (!event_reg(s, index, &tx, &ch, &reg, &greg)) {
        return TI_K3_EVENT_NONE;
    }
    return reg ? *reg : *greg;
}

/*
 * PSI-L thread configuration (TRM 10.2.8.2.2.4): every source thread has
 * pairing registers (0x0 PEER_THREAD_ID, 0x1 PEER_CREDIT) and an enable
 * (0x2), every destination thread an enable and its capabilities (0x40).
 * Layout as the PDMA threads' (Tables 10-158 to 10-190: PEER_THREAD_ID
 * thread 15:0 and width 28:24, PEER_CREDIT 7:0, ENABLE bit 31,
 * CAPABILITIES width 28:24 and credits 7:0).
 * HW-VERIFY(dma): the UDMAP's own channel threads use the PDMA threads' register layout, an Rx channel thread's CAPABILITIES reads 02000007h, and its realtime 0x408 stores bits 31:29 and 0; TI: TRM gives the layout only for PDMA threads (10.3.1.3), silent for UDMA threads; check: PSILCFG proxy (0x31F78000 CMDB/CMDA) read of thread 0x9000 word 0x40, and write/read of thread 0x1000 words 0, 1, 2
 *
 * HW-VERIFY(dma): a UDMA Tx channel sends to the thread in TCHAN_THREAD_j (if 0: to its source thread's PEER_THREAD_ID); the UDMA channel threads' ENABLE (word 0x2 bit 31) resets to 1 and is writable, an endpoint thread's resets to 0; data flows only with both ends enabled, else the packet is consumed and dropped (descriptor returned); TI: workbook TCHAN_THREAD_j, 10.2.8.2.2.4, 10.2.3.2.2.8 ("when a thread is disabled ... drop"); the UDMA threads' own registers and resets are not given (the two independent tests pair by register in two ways: cpsw-indep-host writes only TCHAN_THREAD and the CPSW threads, dma-indep also the UDMA threads); check: PSILCFG read of thread 0x1000 and 0x9000 word 2 after reset; pair tchan t to CPSW 0xCA00 by TCHAN_THREAD_t + ENABLE of 0xCA00 only and send a packet
 *
 * A source thread S is linked to destination D when S is enabled, its
 * PEER_THREAD_ID names D, and D is enabled. The channels' @paired and
 * @peer_thread, which the engine uses, are derived from that here, and
 * endpoints are told (ops->pair). RM_PSIL_PAIR does the same register
 * writes the configuration proxy can do (TISCI rm_psil).
 */
static bool psil_thread_regs(TIK3UdmapState *s, uint32_t thread,
                             uint32_t **peer, uint8_t **credit, bool **en,
                             TIK3PsilEndpoint **epp)
{
    TIK3UdmapChan *c = thread_chan(s, thread, true);
    TIK3PsilEndpoint *ep;

    if (!c) {
        c = thread_chan(s, thread, false);
    }
    *epp = NULL;
    if (c) {
        *peer = &c->psil_peer;
        *credit = &c->psil_credit;
        *en = &c->psil_en;
        return true;
    }
    ep = psil_endpoint(s, thread);
    if (ep) {
        TIK3PsilThreadRegs *r = &s->psil_ep_reg[ep->reg_base + thread -
                                                ep->first];

        *peer = &r->peer;
        *credit = &r->credit;
        *en = &r->en;
        *epp = ep;
        return true;
    }
    return false;
}

/* The destination thread source @src is linked to, or -1. */
static int32_t psil_link(TIK3UdmapState *s, uint32_t src)
{
    uint32_t *peer, *dpeer, dst;
    uint8_t *credit;
    bool *en, *den;
    TIK3PsilEndpoint *ep;

    if ((src & TI_K3_PSIL_DST_THREAD) ||
        !psil_thread_regs(s, src, &peer, &credit, &en, &ep) || !*en) {
        return -1;
    }
    dst = *peer & 0xffff;
    if (!ep && thread_chan(s, src, true)->thread) {
        /*
         * A Tx channel names its destination in TCHAN_THREAD_j (the
         * 16-bit thread ID the channel drives on strm_o_thread_id for
         * every transaction, workbook).
         */
        dst = thread_chan(s, src, true)->thread;
    }
    if (!(dst & TI_K3_PSIL_DST_THREAD) ||
        !psil_thread_regs(s, dst, &dpeer, &credit, &den, &ep) || !*den) {
        return -1;
    }
    return dst;
}

static void psil_chan_set(TIK3UdmapState *s, TIK3UdmapChan *c, uint32_t own,
                          bool paired, uint32_t peer)
{
    bool was = c->paired;
    uint32_t old = c->peer_thread;
    TIK3PsilEndpoint *ep;

    if (was == paired && (!paired || old == peer)) {
        return;
    }
    if (was) {
        ep = psil_endpoint(s, old);
        trace_ti_k3_udmap_psil("unpair", own, old);
        if (ep && ep->ops->pair) {
            ep->ops->pair(ep->opaque, old, false, own);
        }
        c->blocked = c->starved = c->space_pending = false;
    }
    c->paired = paired;
    c->peer_thread = paired ? peer : 0;
    if (paired) {
        ep = psil_endpoint(s, peer);
        trace_ti_k3_udmap_psil("pair", own, peer);
        if (ep && ep->ops->pair) {
            ep->ops->pair(ep->opaque, peer, true, own);
        }
        if (c->ctl & TI_K3_UDMAP_CTL_EN) {
            if (own & TI_K3_PSIL_DST_THREAD) {
                c->space_pending = true;
            }
            qemu_bh_schedule(s->bh);
        }
    }
}

static void psil_relink(TIK3UdmapState *s)
{
    g_autofree int32_t *rsrc = g_new(int32_t, s->eng.num_rchans);

    for (uint32_t i = 0; i < s->eng.num_rchans; i++) {
        rsrc[i] = -1;
    }
    for (uint32_t i = 0; i < s->eng.num_tchans; i++) {
        uint32_t src = s->psil_base + i;
        int32_t dst = psil_link(s, src);
        TIK3UdmapChan *r = dst >= 0 ? thread_chan(s, dst, false) : NULL;
        TIK3PsilEndpoint *ep = dst >= 0 ? psil_endpoint(s, dst) : NULL;

        if (r) {
            rsrc[r - s->eng.rchan] = src;
        }
        psil_chan_set(s, &s->eng.tchan[i], src,
                      r || (ep && !ep->cfg_only), dst);
    }
    for (uint32_t i = 0; i < s->num_psil_ep; i++) {
        TIK3PsilEndpoint *ep = &s->psil_ep[i];

        if ((ep->first & TI_K3_PSIL_DST_THREAD) || ep->cfg_only) {
            continue;
        }
        for (uint32_t t = ep->first; t < ep->first + ep->count; t++) {
            int32_t dst = psil_link(s, t);
            TIK3UdmapChan *r = dst >= 0 ? thread_chan(s, dst, false) : NULL;

            if (r && rsrc[r - s->eng.rchan] < 0) {
                rsrc[r - s->eng.rchan] = t;
            }
        }
    }
    for (uint32_t i = 0; i < s->eng.num_rchans; i++) {
        psil_chan_set(s, &s->eng.rchan[i],
                      (s->psil_base | TI_K3_PSIL_DST_THREAD) + i,
                      rsrc[i] >= 0, rsrc[i]);
    }
}

bool ti_k3_udmap_psil_thread_enabled(TIK3UdmapState *s, uint32_t thread)
{
    uint32_t *peer;
    uint8_t *credit;
    bool *en;
    TIK3PsilEndpoint *ep;

    return psil_thread_regs(s, thread, &peer, &credit, &en, &ep) && *en;
}

static bool psil_cfg(TIK3UdmapState *s, uint32_t thread, uint32_t addr,
                     bool write, uint32_t *val)
{
    bool dst = thread & TI_K3_PSIL_DST_THREAD;
    uint32_t *peer;
    uint8_t *credit;
    bool *en;
    TIK3PsilEndpoint *ep;
    TIK3UdmapChan *c;

    if (!psil_thread_regs(s, thread, &peer, &credit, &en, &ep)) {
        return false;
    }
    switch (addr) {
    case 0x0:
    case 0x1:
        if (dst) {
            break;              /* a destination has no pairing registers */
        }
        if (!write) {
            *val = addr ? *credit : *peer;
        } else if (addr) {
            *credit = *val & 0xff;
        } else {
            *peer = *val & 0x1f00ffff;
            psil_relink(s);
        }
        return true;
    case 0x2:
        if (write) {
            bool was = *en;

            *en = *val >> 31;
            /*
             * A PDMA source thread: the one-to-zero transition "fully
             * resets the channel ... including TR and pairing registers"
             * (TRM 10.3.1.2.5.6, Table 10-164 ENABLE): PEER_THREAD_ID and
             * PEER_CREDIT back at 0h (Tables 10-160/162); the channel is
             * unpaired until paired again. Only this UDMAP's copy (a
             * thread paired from the other NAVSS keeps that one's).
             */
            if (was && !*en && !dst && ep && ep->ops->own_thread_regs) {
                *peer = 0;
                *credit = 0;
            }
            /* the endpoint sees its global enable change (a PDMA resets
             * its channel when it falls, TRM 10.3.1.3 ENABLE) */
            if (ep && ep->ops->cfg) {
                uint32_t v = *val;

                ep->ops->cfg(ep->opaque, thread, 0x2, true, &v);
            }
            psil_relink(s);
        } else {
            *val = (uint32_t)*en << 31;
        }
        return true;
    }
    if (ep) {
        uint32_t v = write ? *val : 0;

        if (ep->ops->cfg && ep->ops->cfg(ep->opaque, thread, addr, write,
                                         &v)) {
            if (!write) {
                *val = v;
            }
            return true;
        }
        if (!write) {
            /* CAPABILITIES of a destination: width 2 (16 B), 7 credits */
            *val = dst && addr == 0x40 ? 0x02000007 : 0;
        }
        return true;
    }
    c = thread_chan(s, thread, !dst);
    if (!write) {
        *val = dst && addr == 0x40 ? 0x02000007 :
               addr == 0x408 ? c->psil_rt8 : 0;
    } else if (addr == 0x408) {
        c->psil_rt8 = *val & 0xe0000001;
    }
    return true;
}

/*
 * The public transactions: a thread this UDMAP does not hold is asked of
 * the other NAVSS's UDMAP (TRM 5.5.26.2.2: the PSI-L configuration
 * network is one; either proxy reaches every thread).
 */
bool ti_k3_udmap_psil_cfg_read(TIK3UdmapState *s, uint32_t thread,
                               uint32_t addr, uint32_t *val)
{
    *val = 0;
    return psil_cfg(s, thread, addr, false, val) ||
           (s->psil_other && psil_cfg(s->psil_other, thread, addr, false,
                                      val));
}

bool ti_k3_udmap_psil_cfg_write(TIK3UdmapState *s, uint32_t thread,
                                uint32_t addr, uint32_t val)
{
    return psil_cfg(s, thread, addr, true, &val) ||
           (s->psil_other && psil_cfg(s->psil_other, thread, addr, true,
                                      &val));
}

bool ti_k3_udmap_psil_cfg_write_be(TIK3UdmapState *s, uint32_t thread,
                                   uint32_t addr, uint32_t val,
                                   uint32_t mask)
{
    uint32_t cur = 0;

    if (mask == UINT32_MAX) {
        return ti_k3_udmap_psil_cfg_write(s, thread, addr, val);
    }
    /*
     * BYTE_COUNT of an endpoint thread (PDMA, TRM 10.3.1.3: "write to
     * decrement") takes a disabled byte as 0, a storing register keeps it.
     * HW-VERIFY(dma): a PSILCFG write with some PROXY_BYTEN bits clear leaves the disabled bytes of a storing thread register as they were, and decrements BYTE_COUNT (word 0x404) by the enabled bytes only; TI: workbook PSILCFG CMDB PROXY_BYTEN "byte enables", TRM 10.2.8.2.2.4 gives no more; check: PSILCFG proxy 0x31F78000, thread 0x4700: write word 0x400 = C7000FFFh with BYTEN Fh, then 0 with BYTEN 1h (CMDB = 10000400h) and read it (expected C7000F00h)
     */
    if (addr == 0x404 && !ti_k3_udmap_owns_thread(s, thread) &&
        !(s->psil_other && ti_k3_udmap_owns_thread(s->psil_other, thread))) {
        return ti_k3_udmap_psil_cfg_write(s, thread, addr, val & mask);
    }
    if (!ti_k3_udmap_psil_cfg_read(s, thread, addr, &cur)) {
        return false;
    }
    return ti_k3_udmap_psil_cfg_write(s, thread, addr,
                                      (cur & ~mask) | (val & mask));
}

void ti_k3_udmap_set_psil_other(TIK3UdmapState *s, TIK3UdmapState *other)
{
    s->psil_other = other;
}

/* The source thread whose pairing registers name @dst, enabled; or -1 */
static int32_t psil_source_of(TIK3UdmapState *s, uint32_t dst)
{
    for (uint32_t i = 0; i < s->eng.num_tchans; i++) {
        TIK3UdmapChan *t = &s->eng.tchan[i];

        if (t->psil_en &&
            (t->thread ? t->thread : (t->psil_peer & 0xffff)) == dst) {
            return s->psil_base + i;
        }
    }
    for (uint32_t i = 0; i < s->num_psil_ep; i++) {
        TIK3PsilEndpoint *ep = &s->psil_ep[i];

        if (ep->first & TI_K3_PSIL_DST_THREAD) {
            continue;
        }
        for (uint32_t k = 0; k < ep->count; k++) {
            TIK3PsilThreadRegs *r = &s->psil_ep_reg[ep->reg_base + k];

            if (r->en && (r->peer & 0xffff) == dst) {
                return ep->first + k;
            }
        }
    }
    return -1;
}

/*
 * The UDMAP that holds @thread (a channel's or a registered endpoint's):
 * this one, else the other NAVSS's, else NULL.
 */
TIK3UdmapState *ti_k3_udmap_psil_holder(TIK3UdmapState *s, uint32_t thread)
{
    if (ti_k3_udmap_owns_thread(s, thread) || psil_endpoint(s, thread)) {
        return s;
    }
    if (s->psil_other && (ti_k3_udmap_owns_thread(s->psil_other, thread) ||
                          psil_endpoint(s->psil_other, thread))) {
        return s->psil_other;
    }
    return NULL;
}

/* The thread source @src names while enabled (TCHAN_THREAD first), or -1. */
static int32_t psil_named(TIK3UdmapState *s, uint32_t src)
{
    uint32_t *peer;
    uint8_t *credit;
    bool *en;
    TIK3PsilEndpoint *ep;
    TIK3UdmapChan *t = thread_chan(s, src, true);

    if (!psil_thread_regs(s, src, &peer, &credit, &en, &ep) || !*en) {
        return -1;
    }
    return t && t->thread ? t->thread : (*peer & 0xffff);
}

/*
 * A pair across the two NAVSS (TRM 5.5.26.2.2: an MCU_NAVSS0 endpoint may
 * pair with a NAVSS0 one and the other way round, and either subsystem's
 * configuration proxy may set up any endpoint of both): source @src of @hs with destination
 * @dst of @hd. The same register writes as a pair within one UDMAP; no
 * data crosses (the engines are not joined: see the header's "Not
 * modelled"), so neither channel is marked paired for the engine.
 */
static bool psil_pair_cross(TIK3UdmapState *hs, uint32_t src,
                            TIK3UdmapState *hd, uint32_t dst)
{
    TIK3UdmapChan *t = thread_chan(hs, src, true);
    TIK3UdmapChan *r = thread_chan(hd, dst, false);
    TIK3PsilEndpoint *sep = psil_endpoint(hs, src);
    TIK3PsilEndpoint *dep = psil_endpoint(hd, dst);
    uint32_t *peer, cap = 0;
    uint8_t *credit;
    bool *en;
    TIK3PsilEndpoint *ep;
    int32_t cur;

    if ((src & TI_K3_PSIL_DST_THREAD) || !(dst & TI_K3_PSIL_DST_THREAD) ||
        !((t && (r || (dep && !dep->cfg_only))) ||
          (r && sep && !sep->cfg_only))) {
        return false;
    }
    cur = psil_named(hs, src);
    if (cur > 0 && (uint32_t)cur != dst) {
        TIK3UdmapState *hc = ti_k3_udmap_psil_holder(hs, cur);

        if (hc && ti_k3_udmap_psil_thread_enabled(hc, cur)) {
            return false;
        }
    }
    cur = psil_source_of(hs, dst);
    if (cur >= 0 && (uint32_t)cur != src) {
        return false;
    }
    cur = psil_source_of(hd, dst);
    if (cur >= 0 && (uint32_t)cur != src) {
        return false;
    }
    ti_k3_udmap_psil_cfg_read(hd, dst, 0x40, &cap);
    psil_thread_regs(hs, src, &peer, &credit, &en, &ep);
    *peer = (cap & 0x1f000000) | dst;
    *credit = cap & 0xff;
    *en = true;
    psil_thread_regs(hd, dst, &peer, &credit, &en, &ep);
    *en = true;
    if (t) {
        t->thread = dst;
    }
    if (r) {
        r->thread = src;
    }
    trace_ti_k3_udmap_psil("pair across the NAVSS (no data path)", src, dst);
    psil_relink(hs);
    psil_relink(hd);
    return true;
}

static bool psil_unpair_cross(TIK3UdmapState *hs, uint32_t src,
                              TIK3UdmapState *hd, uint32_t dst)
{
    TIK3UdmapChan *t = thread_chan(hs, src, true);
    TIK3UdmapChan *r = thread_chan(hd, dst, false);
    uint32_t *peer;
    uint8_t *credit;
    bool *en;
    TIK3PsilEndpoint *ep;

    if ((!t && !r) || psil_named(hs, src) != (int32_t)dst ||
        !ti_k3_udmap_psil_thread_enabled(hd, dst)) {
        return false;
    }
    psil_thread_regs(hs, src, &peer, &credit, &en, &ep);
    *peer = 0;
    *credit = 0;
    *en = !ep;
    psil_thread_regs(hd, dst, &peer, &credit, &en, &ep);
    *en = !ep;
    if (t) {
        t->thread = 0;
    }
    if (r) {
        r->thread = 0;
    }
    trace_ti_k3_udmap_psil("unpair across the NAVSS", src, dst);
    psil_relink(hs);
    psil_relink(hd);
    return true;
}

/*
 * RM_PSIL_PAIR (TISCI rm_psil): the pairs taken are a tchan's source
 * thread with an rchan's destination thread (both ours), a tchan with a
 * registered endpoint destination thread, and a registered endpoint
 * source thread with an rchan (threads that only answer configuration are
 * refused: no data path). The firmware's work: the source gets the
 * destination's thread ID, width and credits, both are enabled, and the
 * THRD_ID of the UDMAP channels mapped to them is written.
 */
bool ti_k3_udmap_psil_pair(TIK3UdmapState *s, uint32_t src, uint32_t dst)
{
    TIK3UdmapChan *t = thread_chan(s, src, true);
    TIK3UdmapChan *r = thread_chan(s, dst, false);
    TIK3PsilEndpoint *sep = psil_endpoint(s, src);
    TIK3PsilEndpoint *dep = psil_endpoint(s, dst);
    uint32_t *peer, cap = 0;
    uint8_t *credit;
    bool *en;
    TIK3PsilEndpoint *ep;
    int32_t cur;
    TIK3UdmapState *hs = ti_k3_udmap_psil_holder(s, src);
    TIK3UdmapState *hd = ti_k3_udmap_psil_holder(s, dst);

    if (hs && hd && hs != hd) {
        return psil_pair_cross(hs, src, hd, dst);
    }
    if (hs && hs == hd && hs != s) {
        return ti_k3_udmap_psil_pair(hs, src, dst);
    }
    if (!((t && r) ||
          (t && dep && !dep->cfg_only && (dst & TI_K3_PSIL_DST_THREAD)) ||
          (r && sep && !sep->cfg_only && !(src & TI_K3_PSIL_DST_THREAD)))) {
        return false;
    }
    /* The same pair again is taken; another peer for either is not. */
    cur = psil_link(s, src);
    if (cur >= 0 && (uint32_t)cur != dst) {
        return false;
    }
    cur = psil_source_of(s, dst);
    if (cur >= 0 && (uint32_t)cur != src) {
        return false;
    }
    ti_k3_udmap_psil_cfg_read(s, dst, 0x40, &cap);
    psil_thread_regs(s, src, &peer, &credit, &en, &ep);
    *peer = (cap & 0x1f000000) | dst;
    *credit = cap & 0xff;
    *en = true;
    psil_thread_regs(s, dst, &peer, &credit, &en, &ep);
    *en = true;
    if (t) {
        t->thread = dst;
    }
    if (r) {
        r->thread = src;
    }
    psil_relink(s);
    return true;
}

bool ti_k3_udmap_psil_unpair(TIK3UdmapState *s, uint32_t src, uint32_t dst)
{
    TIK3UdmapChan *t = thread_chan(s, src, true);
    TIK3UdmapChan *r = thread_chan(s, dst, false);
    uint32_t *peer;
    uint8_t *credit;
    bool *en;
    TIK3PsilEndpoint *ep;
    TIK3UdmapState *hs = ti_k3_udmap_psil_holder(s, src);
    TIK3UdmapState *hd = ti_k3_udmap_psil_holder(s, dst);

    if (hs && hd && hs != hd) {
        return psil_unpair_cross(hs, src, hd, dst);
    }
    if (hs && hs == hd && hs != s) {
        return ti_k3_udmap_psil_unpair(hs, src, dst);
    }
    if ((!t && !r) || psil_link(s, src) != (int32_t)dst) {
        return false;
    }
    /* endpoint threads are disabled; the channels' own go back to reset */
    psil_thread_regs(s, src, &peer, &credit, &en, &ep);
    *peer = 0;
    *credit = 0;
    *en = !ep;
    psil_thread_regs(s, dst, &peer, &credit, &en, &ep);
    *en = !ep;
    if (t) {
        t->thread = 0;
    }
    if (r) {
        r->thread = 0;
    }
    psil_relink(s);
    return true;
}

/*
 * PSI-L endpoints (hw/dma/ti-k3-psil.h): a table of registered thread
 * ranges, the engine's psil_* callbacks mapped onto their ops, and the
 * send and kick calls passed to the engine.
 */
static TIK3PsilEndpoint *psil_endpoint(TIK3UdmapState *s, uint32_t thread)
{
    for (uint32_t i = 0; i < s->num_psil_ep; i++) {
        TIK3PsilEndpoint *ep = &s->psil_ep[i];

        if (thread >= ep->first && thread - ep->first < ep->count) {
            return ep;
        }
    }
    return NULL;
}

static bool psil_register(TIK3UdmapState *s, uint32_t first, uint32_t count,
                          const TIK3PsilEndpointOps *ops, void *opaque,
                          bool cfg_only);

bool ti_k3_udmap_psil_register(TIK3UdmapState *s, uint32_t first,
                               uint32_t count,
                               const TIK3PsilEndpointOps *ops, void *opaque)
{
    return psil_register(s, first, count, ops, opaque, false);
}

bool ti_k3_udmap_psil_register_cfg_only(TIK3UdmapState *s, uint32_t first,
                                        uint32_t count,
                                        const TIK3PsilEndpointOps *ops,
                                        void *opaque)
{
    return psil_register(s, first, count, ops, opaque, true);
}

static bool psil_register(TIK3UdmapState *s, uint32_t first, uint32_t count,
                          const TIK3PsilEndpointOps *ops, void *opaque,
                          bool cfg_only)
{
    uint64_t last = (uint64_t)first + count - 1;

    if (!count || !ops || last > 0xffff ||
        (first & TI_K3_PSIL_DST_THREAD) != (last & TI_K3_PSIL_DST_THREAD) ||
        s->num_psil_ep >= TI_K3_PSIL_MAX_ENDPOINTS ||
        s->num_psil_ep_threads + count > TI_K3_PSIL_MAX_EP_THREADS) {
        return false;
    }
    for (uint64_t t = first; t <= last; t++) {
        if (psil_endpoint(s, t) || ti_k3_udmap_owns_thread(s, t)) {
            return false;
        }
    }
    s->psil_ep[s->num_psil_ep++] = (TIK3PsilEndpoint) {
        .first = first, .count = count, .ops = ops, .opaque = opaque,
        .reg_base = s->num_psil_ep_threads, .cfg_only = cfg_only,
    };
    s->num_psil_ep_threads += count;
    return true;
}

bool ti_k3_udmap_psil_is_endpoint(TIK3UdmapState *s, uint32_t thread)
{
    return psil_endpoint(s, thread) != NULL;
}

void ti_k3_udmap_psil_reset_threads(TIK3UdmapState *s, uint32_t first,
                                    uint32_t count)
{
    for (uint32_t t = first; t < first + count; t++) {
        TIK3PsilEndpoint *ep = psil_endpoint(s, t);

        if (ep) {
            memset(&s->psil_ep_reg[ep->reg_base + t - ep->first], 0,
                   sizeof(s->psil_ep_reg[0]));
        }
    }
    psil_relink(s);
}

TIK3PsilStatus ti_k3_udmap_psil_send(TIK3UdmapState *s, uint32_t src_thread,
                                     const TIK3PsilPacket *pkt)
{
    TIK3PsilStatus st;

    /* a teardown packet goes through: its senders do not hold it */
    if (ti_k3_udmap_suspended(s) && !pkt->teardown &&
        ti_k3_udmap_engine_psil_peer_mode(&s->eng, src_thread) >= 0) {
        return TI_K3_PSIL_NO_DESC;      /* again on the resume's space */
    }
    st = ti_k3_udmap_engine_psil_send(&s->eng, src_thread, pkt);

    ti_k3_udmap_clkstop_update(s);
    return st;
}

TIK3PsilStatus ti_k3_udmap_psil_send_tr(TIK3UdmapState *s,
                                        uint32_t src_thread,
                                        const uint8_t *data, uint32_t len,
                                        uint32_t *taken, bool eop, bool eol)
{
    return ti_k3_udmap_psil_send_tr_drop(s, src_thread, data, len, taken,
                                         eop, eol, false);
}

TIK3PsilStatus ti_k3_udmap_psil_send_tr_drop(TIK3UdmapState *s,
                                             uint32_t src_thread,
                                             const uint8_t *data,
                                             uint32_t len, uint32_t *taken,
                                             bool eop, bool eol, bool drop)
{
    TIK3PsilStatus st;

    if (ti_k3_udmap_suspended(s) &&
        ti_k3_udmap_engine_psil_peer_mode(&s->eng, src_thread) >= 0) {
        *taken = 0;
        return TI_K3_PSIL_NO_DESC;      /* again on the resume's space */
    }
    st = ti_k3_udmap_engine_psil_send_tr(&s->eng, src_thread, data, len,
                                         taken, eop, eol, drop);

    ti_k3_udmap_clkstop_update(s);
    return st;
}

TIK3PsilStatus ti_k3_udmap_psil_eol(TIK3UdmapState *s, uint32_t src_thread)
{
    TIK3PsilStatus st;

    if (ti_k3_udmap_suspended(s) &&
        ti_k3_udmap_engine_psil_peer_mode(&s->eng, src_thread) >= 0) {
        return TI_K3_PSIL_NO_DESC;      /* again on the resume's space */
    }
    st = ti_k3_udmap_engine_psil_eol(&s->eng, src_thread);

    ti_k3_udmap_clkstop_update(s);
    return st;
}

int ti_k3_udmap_psil_peer_mode(TIK3UdmapState *s, uint32_t src_thread)
{
    return ti_k3_udmap_engine_psil_peer_mode(&s->eng, src_thread);
}

bool ti_k3_udmap_psil_peer(TIK3UdmapState *s, uint32_t src_thread,
                           uint32_t idx, uint32_t *val)
{
    return ti_k3_udmap_engine_psil_peer(&s->eng, src_thread, idx, val);
}

/*
 * A channel's event (a pulse: up only): to the global event fabric if it
 * takes the number (another INTA's, a channel trigger: TRM
 * 10.2.3.2.2.9.3), else into the NAVSS INTA ("inta") as a source event.
 */
static void ti_k3_udmap_chan_event(void *opaque, uint32_t gevt)
{
    TIK3UdmapState *s = opaque;

    if (s->etl && s->etl(s->etl_opaque, gevt)) {
        return;
    }
    if (s->inta) {
        ti_k3_inta_event(s->inta, gevt, true);
    }
}

void ti_k3_udmap_set_etl(TIK3UdmapState *s,
                         bool (*fn)(void *opaque, uint32_t gevt),
                         void *opaque)
{
    s->etl = fn;
    s->etl_opaque = opaque;
}

/*
 * Inbound trigger events (TRM 10.2.3.2.2.9.2, 10.2.3.2.5.1.1, Table
 * 10-114): event 2n + g is global trigger g of Tx channel n, the Rx
 * channels follow the Tx channels. The table's 170 Tx and 164 Rx events
 * are CAP2's 85 Tx and 82 Rx channels (workbook reset 014A0055h).
 * HW-VERIFY(dma): the Rx channels' triggers start at event 2 * CAP2.TCHAN_CNT of the UDMAP's trigger range (TISCI NAVSS0_UDMAP_0 TRIGGER 49152-50175, MCU 56320-56575), and a trigger event for a channel number past the channels present is lost; TI: TRM Table 10-114 (Tx 0-169, Rx 170-333), TISCI J784S4 interrupt_cfg "Global Events"; that the range starts with table entry 0 is the model's reading; check: type 15 TR with TRIGGER0 = 1 on tchan t, TOES of another tchan u = 49152 + 2 * t, run a TR on u and see t's TR run
 */
bool ti_k3_udmap_trigger_event(TIK3UdmapState *s, uint32_t index)
{
    uint32_t ntx = s->cap[2] & 0x1ff, g = index & 1, ch = index >> 1;
    bool tx = ch < ntx;

    if (!tx) {
        ch -= ntx;
    }
    if (ch >= (tx ? s->eng.num_tchans : s->eng.num_rchans)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: trigger event %u: no "
                      "%s channel %u\n", index, tx ? "Tx" : "Rx", ch);
        return false;
    }
    trace_ti_k3_udmap_trigger(tx, ch, g);
    ti_k3_udmap_engine_trigger(&s->eng, tx, ch, g);
    return true;
}

void ti_k3_udmap_psil_kick(TIK3UdmapState *s, uint32_t dst_thread)
{
    ti_k3_udmap_engine_psil_kick(&s->eng, dst_thread);
}

void ti_k3_udmap_psil_tdown_done(TIK3UdmapState *s, uint32_t dst_thread)
{
    ti_k3_udmap_engine_psil_tdown_done(&s->eng, dst_thread);
}

static bool ti_k3_udmap_ep_receive(void *opaque, uint32_t thread,
                                   const TIK3PsilPacket *pkt)
{
    TIK3PsilEndpoint *ep = psil_endpoint(opaque, thread);

    if (!ep) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: no PSI-L endpoint at "
                      "thread 0x%04x, packet dropped\n", thread);
        return true;
    }
    if (!ep->ops->receive) {
        return true;            /* configuration only: dropped */
    }
    return ep->ops->receive(ep->opaque, thread, pkt);
}

static bool ti_k3_udmap_ep_tdown_ack(void *opaque, uint32_t thread)
{
    TIK3PsilEndpoint *ep = psil_endpoint(opaque, thread);

    return ep && ep->ops->tdown_ack && ep->ops->tdown_ack(ep->opaque, thread);
}

static void ti_k3_udmap_ep_teardown(void *opaque, uint32_t thread)
{
    TIK3PsilEndpoint *ep = psil_endpoint(opaque, thread);

    trace_ti_k3_udmap_psil_ep("teardown request", thread, 0);
    if (ep && ep->ops->teardown) {
        ep->ops->teardown(ep->opaque, thread);
    } else {
        /* No one to answer: the teardown completes as if it had. */
        TIK3PsilPacket td = { .teardown = true };

        ti_k3_udmap_engine_psil_send(&TI_K3_UDMAP(opaque)->eng, thread, &td);
    }
}

static void ti_k3_udmap_ep_space(void *opaque, uint32_t thread)
{
    TIK3PsilEndpoint *ep = psil_endpoint(opaque, thread);

    trace_ti_k3_udmap_psil_ep("space", thread, 0);
    if (ep && ep->ops->space) {
        ep->ops->space(ep->opaque, thread);
    }
}

/*
 * External UTC channels (TRM 10.1.1.7, 10.1.3.21). GCFG UTC_CTRL
 * UTC_CHAN_START "specifies the starting PSI-L thread number for the
 * external UTC" (sheet 209): echan k sends its TRs to thread
 * UTC_CHAN_START + k, a destination thread (bit 15 forced: the UTC's
 * channels are PSI-L destinations, Table 5-71 MSMC DRU 0x4800-0x481F with
 * their 0xC800 twins). TI's PDK numbers the echans the same way
 * (udma_soc.h UDMA_UTC_START_CH_<utc> = the UTC's first thread - 4800h:
 * DRU0 echans 0-31, VPAC/DMPAC UTCs 32-255 at threads 4820h-48FFh).
 * HW-VERIFY(dma): echan k of the main UDMA (Tx channel number 85 + k, TCHAN/TCHANRT registers and Tx ring after the 85 tchans) sends its TRs to PSI-L destination thread (UTC_CHAN_START | 8000h) + k; TI: workbook UTC_CTRL "mapping of logical to physical thread IDs", "starting PSI-L thread number for the external UTC", CAP2 ECHAN_CNT 256; whether the start is written as the source (4800h) or destination (C800h) number, and which Tx channel numbers the echans have, is not said (Linux k3-udma.c counts the rings tchan, echan, rchan); check: UTC_CTRL (0x3115001C) = 0xC800, DRU0 channel 0 CHNRT CFG OWNER (bit 19) and CHRT_CTL ENABLE set, TCHAN_TCFG of Tx channel 85 = type 11, TCREDIT = 1, TCHANRT_CTL EN, push a type 8 TR (64 bytes) to Tx ring 85 and see the data move and a response on the TCQ; repeat with UTC_CTRL = 0x4800
 */
static uint32_t ti_k3_udmap_utc_base(TIK3UdmapState *s)
{
    return (s->utc_ctrl & 0xffff) | TI_K3_PSIL_DST_THREAD;
}

static int ti_k3_udmap_utc_send(void *opaque, uint32_t echan,
                                const uint8_t *tr)
{
    TIK3UdmapState *s = opaque;
    uint32_t thread = ti_k3_udmap_utc_base(s) + echan;

    for (uint32_t i = 0; i < s->num_utc; i++) {
        TIK3UdmapUtc *u = &s->utc[i];

        if (thread >= u->first && thread - u->first < u->count) {
            return u->tr(u->opaque, thread, tr);
        }
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: echan %u: no UTC on PSI-L "
                  "thread 0x%04x (UTC_CTRL 0x%04x), the TR waits\n", echan,
                  thread, s->utc_ctrl);
    return TI_K3_UTC_TR_HELD;
}

bool ti_k3_udmap_utc_register(TIK3UdmapState *s, uint32_t first,
                              uint32_t count,
                              int (*tr)(void *opaque, uint32_t thread,
                                        const uint8_t *tr),
                              void *opaque)
{
    if (s->num_utc >= TI_K3_UDMAP_MAX_UTCS || !count || !tr) {
        return false;
    }
    s->utc[s->num_utc++] = (TIK3UdmapUtc) {
        .first = first | TI_K3_PSIL_DST_THREAD, .count = count, .tr = tr,
        .opaque = opaque,
    };
    return true;
}

void ti_k3_udmap_utc_response(TIK3UdmapState *s, uint32_t thread,
                              uint8_t status)
{
    uint32_t base = ti_k3_udmap_utc_base(s);

    thread |= TI_K3_PSIL_DST_THREAD;
    if (thread < base || thread - base >= s->eng.num_echans) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-udmap: Transfer Response "
                      "from PSI-L thread 0x%04x: no echan maps to it "
                      "(UTC_CTRL 0x%04x), dropped\n", thread, s->utc_ctrl);
        return;
    }
    ti_k3_udmap_engine_utc_response(&s->eng, thread - base, status);
}

void ti_k3_udmap_utc_kick(TIK3UdmapState *s, uint32_t thread)
{
    uint32_t base = ti_k3_udmap_utc_base(s);

    thread |= TI_K3_PSIL_DST_THREAD;
    if (thread >= base && thread - base < s->eng.num_echans) {
        ti_k3_udmap_engine_utc_kick(&s->eng, thread - base);
    }
}

static void ti_k3_udmap_reset_hold(Object *obj, ResetType type)
{
    TIK3UdmapState *s = TI_K3_UDMAP(obj);

    s->perf_ctrl = s->perf_ctrl_reset;
    ti_k3_udmap_perf_update(s);
    timer_del(s->starve_timer);
    s->emu_ctrl = 0;
    s->psil_to = s->psil_to_reset;
    s->utc_ctrl = 0;
    s->rflowfwoes = s->rflowfwoes_reset;
    /* PERF0-3 resets, sheet 209 / 208: 80008h, 80008h, 100000h, 10h */
    s->perf[0] = 0x80008;
    s->perf[1] = 0x80008;
    s->perf[2] = 0x100000;
    s->perf[3] = 0x10;
    s->pm[0] = s->pm[1] = 0;
    s->dbgaddr = 0;
    s->rflowfwstat = 0;
    /*
     * The endpoints' generic thread registers, but not those an endpoint
     * keeps as its own (ops->own_thread_regs: a PDMA's, reset with the
     * PDMA, so an MCU PDMA on the MAIN UDMAP keeps its pairing through a
     * MAIN-domain reset).
     */
    for (uint32_t i = 0; i < s->num_psil_ep; i++) {
        TIK3PsilEndpoint *ep = &s->psil_ep[i];

        if (!ep->ops->own_thread_regs) {
            memset(&s->psil_ep_reg[ep->reg_base], 0,
                   ep->count * sizeof(s->psil_ep_reg[0]));
        }
    }
    /*
     * The channels' pairing ends with the reset: an endpoint still paired
     * with one is told (ops->pair false), as no relink would tell it once
     * the engine's reset has cleared the channel's paired state; the
     * reset exit pairs again what the thread registers still name.
     */
    for (uint32_t i = 0; i < s->eng.num_tchans; i++) {
        psil_chan_set(s, &s->eng.tchan[i], s->psil_base + i, false, 0);
    }
    for (uint32_t i = 0; i < s->eng.num_rchans; i++) {
        psil_chan_set(s, &s->eng.rchan[i],
                      (s->psil_base | TI_K3_PSIL_DST_THREAD) + i, false, 0);
    }
    ti_k3_udmap_engine_reset(&s->eng);
    /*
     * The configuration registers' resets that are not 0 (sheet 209 / 208):
     * TCFG_j / RCFG_j 400h (BURST_SIZE 1), TOES/TEOES/ROES/REOES FFFFh,
     * TFIFO_DEPTH_j FDEPTH 1000h (main) or 400h (MCU), RFLOW_RNG_j
     * 40000000h (FLOWID_CNT 4000h).
     */
    for (uint32_t i = 0; i < s->eng.num_tchans; i++) {
        s->eng.tchan[i].psil_en = true;
        s->eng.tchan[i].burst_size = 1;
        s->eng.tchan[i].err_event = TI_K3_EVENT_NONE;
        s->eng.tchan[i].fdepth = s->tfifo_depth_reset;
    }
    /* the echans' TCHAN registers reset as the tchans' (sheet 209) */
    for (uint32_t i = 0; i < s->eng.num_echans; i++) {
        s->eng.echan[i].burst_size = 1;
        s->eng.echan[i].err_event = TI_K3_EVENT_NONE;
        s->eng.echan[i].fdepth = s->tfifo_depth_reset;
    }
    for (uint32_t i = 0; i < s->eng.num_rchans; i++) {
        s->eng.rchan[i].psil_en = true;
        s->eng.rchan[i].burst_size = 1;
        s->eng.rchan[i].err_event = TI_K3_EVENT_NONE;
        s->eng.rchan[i].flowid_cnt = 0x4000;
    }
}

/*
 * The pairing the engine uses, derived again from the thread registers:
 * an endpoint that keeps its own (ops->own_thread_regs) may still name
 * one of the reset channels as its peer.
 */
static void ti_k3_udmap_reset_exit(Object *obj, ResetType type)
{
    psil_relink(TI_K3_UDMAP(obj));
    ti_k3_udmap_clkstop_update(TI_K3_UDMAP(obj));
}

static void ti_k3_udmap_realize(DeviceState *dev, Error **errp)
{
    TIK3UdmapState *s = TI_K3_UDMAP(dev);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);
    TIK3UdmapEngine *e = &s->eng;

    e->num_tchans = s->cap[2] & 0x1ff;
    e->num_echans = (s->cap[2] >> 9) & 0x1ff;
    e->num_rchans = (s->cap[2] >> 18) & 0x1ff;
    e->num_rflows = s->cap[3] & 0x3fff;
    if ((uint64_t)(e->num_tchans + e->num_echans) * TI_K3_UDMAP_RT_STRIDE >
        s->tchanrt_size ||
        (uint64_t)e->num_rchans * TI_K3_UDMAP_RT_STRIDE > s->rchanrt_size) {
        error_setg(errp, "ti-k3-udmap: CAP2's channels do not fit the "
                   "tchanrt/rchanrt sizes");
        return;
    }
    if ((uint64_t)(e->num_tchans + e->num_echans) *
        TI_K3_UDMAP_CHCFG_STRIDE > s->tchan_size ||
        (uint64_t)e->num_rchans * TI_K3_UDMAP_CHCFG_STRIDE > s->rchan_size ||
        (uint64_t)e->num_rflows * TI_K3_UDMAP_RFLOW_STRIDE > s->rflow_size) {
        error_setg(errp, "ti-k3-udmap: CAP2/CAP3's channels or flows do not "
                   "fit the tchan/rchan/rflow sizes");
        return;
    }
    e->tchan = g_new0(TIK3UdmapChan, e->num_tchans);
    e->echan = g_new0(TIK3UdmapChan, e->num_echans);
    e->rchan = g_new0(TIK3UdmapChan, e->num_rchans);
    e->rflow = g_new0(TIK3UdmapFlow, e->num_rflows);
    e->tx_ring_base = s->tx_ring_base;
    e->ringacc = s->ringacc;
    e->mem_rw = ti_k3_udmap_mem_rw;
    e->kick = ti_k3_udmap_kick;
    e->psil_receive = ti_k3_udmap_ep_receive;
    e->psil_teardown = ti_k3_udmap_ep_teardown;
    e->psil_tdown_ack = ti_k3_udmap_ep_tdown_ack;
    e->psil_space = ti_k3_udmap_ep_space;
    e->utc_send = ti_k3_udmap_utc_send;
    e->chan_event = ti_k3_udmap_chan_event;
    e->flow_fw = ti_k3_udmap_flow_fw;
    e->now_ns = ti_k3_udmap_now_ns;
    e->kick_at = ti_k3_udmap_kick_at;
    e->opaque = s;
    e->psil_base = s->psil_base;
    e->tcm_lint = s->tcm_lint;
    e->num_tcm_lint = s->num_tcm_lint;
    s->bh = qemu_bh_new_guarded(ti_k3_udmap_bh, s,
                                &dev->mem_reentrancy_guard);
    s->starve_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                   ti_k3_udmap_starve_timer, s);

    memory_region_init_io(&s->gcfg_mr, OBJECT(s), &ti_k3_udmap_gcfg_ops, s,
                          "ti-k3-udmap.gcfg", TI_K3_UDMAP_GCFG_SIZE);
    memory_region_init_io(&s->rchanrt_mr, OBJECT(s), &ti_k3_udmap_rchanrt_ops,
                          s, "ti-k3-udmap.rchanrt", s->rchanrt_size);
    memory_region_init_io(&s->tchanrt_mr, OBJECT(s), &ti_k3_udmap_tchanrt_ops,
                          s, "ti-k3-udmap.tchanrt", s->tchanrt_size);
    sysbus_init_mmio(sbd, &s->gcfg_mr);
    sysbus_init_mmio(sbd, &s->rchanrt_mr);
    sysbus_init_mmio(sbd, &s->tchanrt_mr);
    memory_region_init_io(&s->tchan_mr, OBJECT(s), &ti_k3_udmap_tchan_ops, s,
                          "ti-k3-udmap.tchan", s->tchan_size);
    memory_region_init_io(&s->rchan_mr, OBJECT(s), &ti_k3_udmap_rchan_ops, s,
                          "ti-k3-udmap.rchan", s->rchan_size);
    memory_region_init_io(&s->rflow_mr, OBJECT(s), &ti_k3_udmap_rflow_ops, s,
                          "ti-k3-udmap.rflow", s->rflow_size);
    sysbus_init_mmio(sbd, &s->tchan_mr);
    sysbus_init_mmio(sbd, &s->rchan_mr);
    sysbus_init_mmio(sbd, &s->rflow_mr);
    qdev_init_gpio_in_named(dev, ti_k3_udmap_clkstop_req, "clkstop-req", 2);
    qdev_init_gpio_out_named(dev, s->clkstop_ack, "clkstop-ack", 2);
    qdev_init_gpio_in_named(dev, ti_k3_udmap_emususp, "emususp", 1);
    if (s->ringacc) {
        ti_k3_ringacc_set_notify(s->ringacc, ti_k3_udmap_ring_notify, s);
    }
}

static void ti_k3_udmap_unrealize(DeviceState *dev)
{
    TIK3UdmapState *s = TI_K3_UDMAP(dev);

    if (s->ringacc) {
        ti_k3_ringacc_set_notify(s->ringacc, NULL, NULL);
    }
    qemu_bh_delete(s->bh);
    timer_free(s->starve_timer);
    g_free(s->eng.tchan);
    g_free(s->eng.echan);
    g_free(s->eng.rchan);
    g_free(s->eng.rflow);
}

static int ti_k3_udmap_post_load(void *opaque, int version_id)
{
    TIK3UdmapState *s = opaque;

    ti_k3_udmap_perf_update(s);
    if (version_id < 3) {
        /*
         * Before version 3 a pair was only the channels' @paired and
         * @peer_thread: give the threads the registers that say the same.
         */
        for (uint32_t i = 0; i < s->eng.num_tchans + s->eng.num_rchans; i++) {
            bool tx = i < s->eng.num_tchans;
            TIK3UdmapChan *c = tx ? &s->eng.tchan[i] :
                               &s->eng.rchan[i - s->eng.num_tchans];
            uint32_t own = tx ? s->psil_base + i :
                           (s->psil_base | TI_K3_PSIL_DST_THREAD) + i -
                           s->eng.num_tchans;
            uint32_t *peer;
            uint8_t *credit;
            bool *en;
            TIK3PsilEndpoint *ep;

            if (!c->paired) {
                continue;
            }
            c->psil_en = true;
            c->thread = c->peer_thread;
            if (tx) {
                c->psil_peer = 0x02000000 | c->peer_thread;
                c->psil_credit = 7;
            }
            if (psil_thread_regs(s, c->peer_thread, &peer, &credit, &en,
                                 &ep) && ep) {
                *en = true;
                if (!tx) {
                    *peer = 0x02000000 | own;
                    *credit = 7;
                }
            }
        }
    }
    /* Work left in flight or queued resumes. */
    qemu_bh_schedule(s->bh);
    return 0;
}

static bool ti_k3_udmap_chan_rx_drop_needed(void *opaque)
{
    return ((TIK3UdmapChan *)opaque)->rx_drop;
}

static const VMStateDescription vmstate_ti_k3_udmap_chan_rx_drop = {
    .name = "ti-k3-udmap/chan/rx-drop",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_k3_udmap_chan_rx_drop_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(rx_drop, TIK3UdmapChan),
        VMSTATE_END_OF_LIST()
    }
};

static bool ti_k3_udmap_chan_rx_in_pkt_needed(void *opaque)
{
    return ((TIK3UdmapChan *)opaque)->rx_in_pkt;
}

static const VMStateDescription vmstate_ti_k3_udmap_chan_rx_in_pkt = {
    .name = "ti-k3-udmap/chan/rx-in-pkt",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_k3_udmap_chan_rx_in_pkt_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(rx_in_pkt, TIK3UdmapChan),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_k3_udmap_chan_tdown_peer_needed(void *opaque)
{
    return ((TIK3UdmapChan *)opaque)->tdown_peer;
}

static const VMStateDescription vmstate_ti_k3_udmap_chan_tdown_peer = {
    .name = "ti-k3-udmap/chan/tdown-peer",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_k3_udmap_chan_tdown_peer_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(tdown_peer, TIK3UdmapChan),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_k3_udmap_chan = {
    .name = "ti-k3-udmap/chan",
    .version_id = 10,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(pause_on_err, TIK3UdmapChan),
        VMSTATE_UINT8(atype, TIK3UdmapChan),
        VMSTATE_UINT8(chan_type, TIK3UdmapChan),
        VMSTATE_UINT8(priority, TIK3UdmapChan),
        VMSTATE_UINT8(qos, TIK3UdmapChan),
        VMSTATE_UINT8(orderid, TIK3UdmapChan),
        VMSTATE_UINT8(sched_priority, TIK3UdmapChan),
        VMSTATE_UINT8(burst_size, TIK3UdmapChan),
        VMSTATE_UINT16(fetch_size, TIK3UdmapChan),
        VMSTATE_UINT16(cq, TIK3UdmapChan),
        VMSTATE_UINT8(filt_einfo, TIK3UdmapChan),
        VMSTATE_UINT8(filt_pswords, TIK3UdmapChan),
        VMSTATE_UINT8(supr_tdpkt, TIK3UdmapChan),
        VMSTATE_UINT8(credit_count, TIK3UdmapChan),
        VMSTATE_UINT8(tdtype, TIK3UdmapChan),
        VMSTATE_UINT8(ext_ch_type, TIK3UdmapChan),
        VMSTATE_UINT16(fdepth, TIK3UdmapChan),
        VMSTATE_UINT16(flowid_start, TIK3UdmapChan),
        VMSTATE_UINT16(flowid_cnt, TIK3UdmapChan),
        VMSTATE_UINT8(ignore_short, TIK3UdmapChan),
        VMSTATE_UINT8(ignore_long, TIK3UdmapChan),
        VMSTATE_BOOL(paired, TIK3UdmapChan),
        VMSTATE_UINT16(peer_thread, TIK3UdmapChan),
        VMSTATE_UINT32(ctl, TIK3UdmapChan),
        VMSTATE_UINT32(swtrig, TIK3UdmapChan),
        VMSTATE_UINT32_ARRAY(peer, TIK3UdmapChan, TI_K3_UDMAP_RT_PEER_NUM),
        VMSTATE_UINT32(pcnt, TIK3UdmapChan),
        VMSTATE_UINT32(bcnt, TIK3UdmapChan),
        VMSTATE_UINT32(sbcnt, TIK3UdmapChan),
        VMSTATE_BOOL(busy, TIK3UdmapChan),
        VMSTATE_UINT64(desc, TIK3UdmapChan),
        VMSTATE_UINT32(tr_count, TIK3UdmapChan),
        VMSTATE_UINT32(tr_size, TIK3UdmapChan),
        VMSTATE_UINT32(tr_idx, TIK3UdmapChan),
        VMSTATE_UINT64(tr_done, TIK3UdmapChan),
        VMSTATE_UINT16(ret_ring, TIK3UdmapChan),
        VMSTATE_BOOL_V(blocked, TIK3UdmapChan, 2),
        VMSTATE_BOOL_V(starved, TIK3UdmapChan, 2),
        VMSTATE_BOOL_V(space_pending, TIK3UdmapChan, 2),
        VMSTATE_UINT16_V(starved_ring, TIK3UdmapChan, 2),
        VMSTATE_UINT32_V(drops, TIK3UdmapChan, 2),
        VMSTATE_UINT16_V(event, TIK3UdmapChan, 3),
        VMSTATE_UINT16_V(err_event, TIK3UdmapChan, 4),
        VMSTATE_UINT16_V(thread, TIK3UdmapChan, 4),
        VMSTATE_UINT16_V(tr_reload, TIK3UdmapChan, 5),
        VMSTATE_UINT16_V(tr_reload_idx, TIK3UdmapChan, 5),
        VMSTATE_UINT32_V(psil_peer, TIK3UdmapChan, 6),
        VMSTATE_UINT8_V(psil_credit, TIK3UdmapChan, 6),
        VMSTATE_BOOL_V(psil_en, TIK3UdmapChan, 6),
        VMSTATE_UINT32_V(psil_rt8, TIK3UdmapChan, 6),
        VMSTATE_BOOL_V(pbv, TIK3UdmapChan, 6),
        VMSTATE_UINT8_ARRAY_V(pbv_tr, TIK3UdmapChan, 64, 6),
        VMSTATE_UINT32_ARRAY_V(trig_cnt, TIK3UdmapChan, 3, 6),
        VMSTATE_UINT64_V(tr_allow[0], TIK3UdmapChan, 6),
        VMSTATE_BOOL_V(trig_wait, TIK3UdmapChan, 6),
        VMSTATE_UINT8_V(tr_err, TIK3UdmapChan, 6),
        VMSTATE_BOOL_V(rx_discard, TIK3UdmapChan, 6),
        VMSTATE_UINT64_V(tr_allow[1], TIK3UdmapChan, 7),
        VMSTATE_INT64_V(starve_until, TIK3UdmapChan, 8),
        VMSTATE_BOOL_V(rx_line_end, TIK3UdmapChan, 9),
        VMSTATE_BOOL_V(utc_wait, TIK3UdmapChan, 10),
        VMSTATE_BOOL_V(utc_resp, TIK3UdmapChan, 10),
        VMSTATE_UINT8_V(utc_status, TIK3UdmapChan, 10),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_k3_udmap_chan_rx_in_pkt,
        &vmstate_ti_k3_udmap_chan_rx_drop,
        &vmstate_ti_k3_udmap_chan_tdown_peer,
        NULL
    },
};

static const VMStateDescription vmstate_ti_k3_udmap_flow = {
    .name = "ti-k3-udmap/flow",
    .version_id = 2,
    .minimum_version_id = 2,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(valid, TIK3UdmapFlow),
        VMSTATE_UINT8(einfo_present, TIK3UdmapFlow),
        VMSTATE_UINT8(psinfo_present, TIK3UdmapFlow),
        VMSTATE_UINT8(error_handling, TIK3UdmapFlow),
        VMSTATE_UINT8(desc_type, TIK3UdmapFlow),
        VMSTATE_UINT16(sop_offset, TIK3UdmapFlow),
        VMSTATE_UINT16(dest_qnum, TIK3UdmapFlow),
        VMSTATE_UINT8(src_tag_hi, TIK3UdmapFlow),
        VMSTATE_UINT8(src_tag_lo, TIK3UdmapFlow),
        VMSTATE_UINT8(dest_tag_hi, TIK3UdmapFlow),
        VMSTATE_UINT8(dest_tag_lo, TIK3UdmapFlow),
        VMSTATE_UINT8(src_tag_hi_sel, TIK3UdmapFlow),
        VMSTATE_UINT8(src_tag_lo_sel, TIK3UdmapFlow),
        VMSTATE_UINT8(dest_tag_hi_sel, TIK3UdmapFlow),
        VMSTATE_UINT8(dest_tag_lo_sel, TIK3UdmapFlow),
        VMSTATE_UINT16_ARRAY(fdq_qnum, TIK3UdmapFlow, 4),
        VMSTATE_UINT8(ps_location, TIK3UdmapFlow),
        VMSTATE_UINT32(sz_valid, TIK3UdmapFlow),
        VMSTATE_UINT16_ARRAY(size_thresh, TIK3UdmapFlow, 3),
        VMSTATE_UINT16_ARRAY(fdq0_sz_qnum, TIK3UdmapFlow, 3),
        VMSTATE_UINT8(size_thresh_en, TIK3UdmapFlow),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_k3_udmap_echan_needed(void *opaque)
{
    TIK3UdmapEngine *e = opaque;

    return e->num_echans > 0;
}

static const VMStateDescription vmstate_ti_k3_udmap_echan = {
    .name = "ti-k3-udmap/engine/echan",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_k3_udmap_echan_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT_VARRAY_POINTER_UINT32(echan, TIK3UdmapEngine,
                                             num_echans,
                                             vmstate_ti_k3_udmap_chan,
                                             TIK3UdmapChan),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_k3_udmap_engine = {
    .name = "ti-k3-udmap/engine",
    .version_id = 3,
    .minimum_version_id = 3,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT_VARRAY_POINTER_UINT32(tchan, TIK3UdmapEngine,
                                             num_tchans,
                                             vmstate_ti_k3_udmap_chan,
                                             TIK3UdmapChan),
        VMSTATE_STRUCT_VARRAY_POINTER_UINT32(rchan, TIK3UdmapEngine,
                                             num_rchans,
                                             vmstate_ti_k3_udmap_chan,
                                             TIK3UdmapChan),
        VMSTATE_STRUCT_VARRAY_POINTER_UINT32(rflow, TIK3UdmapEngine,
                                             num_rflows,
                                             vmstate_ti_k3_udmap_flow,
                                             TIK3UdmapFlow),
        VMSTATE_UINT32_ARRAY(rr, TIK3UdmapEngine, TI_K3_UDMAP_SCHED_BINS),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_k3_udmap_echan,
        NULL
    },
};

static const VMStateDescription vmstate_ti_k3_psil_thread = {
    .name = "ti-k3-udmap/psil-thread",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(peer, TIK3PsilThreadRegs),
        VMSTATE_UINT8(credit, TIK3PsilThreadRegs),
        VMSTATE_BOOL(en, TIK3PsilThreadRegs),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_k3_udmap_clkstop_needed(void *opaque)
{
    TIK3UdmapState *s = opaque;

    return s->eng.tx_clkstop || s->eng.rx_clkstop;
}

static const VMStateDescription vmstate_ti_k3_udmap_clkstop = {
    .name = "ti-k3-udmap/clkstop",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_k3_udmap_clkstop_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(eng.tx_clkstop, TIK3UdmapState),
        VMSTATE_BOOL(eng.rx_clkstop, TIK3UdmapState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_k3_udmap = {
    .name = "ti-k3-udmap",
    .version_id = 4,
    .minimum_version_id = 1,
    .post_load = ti_k3_udmap_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(perf_ctrl, TIK3UdmapState),
        VMSTATE_UINT32(emu_ctrl, TIK3UdmapState),
        VMSTATE_UINT32(psil_to, TIK3UdmapState),
        VMSTATE_UINT32(utc_ctrl, TIK3UdmapState),
        VMSTATE_UINT32(rflowfwoes, TIK3UdmapState),
        VMSTATE_UINT32_ARRAY_V(perf, TIK3UdmapState, 4, 2),
        VMSTATE_UINT32_ARRAY_V(pm, TIK3UdmapState, 2, 2),
        VMSTATE_UINT32_V(dbgaddr, TIK3UdmapState, 2),
        VMSTATE_UINT32_V(rflowfwstat, TIK3UdmapState, 2),
        VMSTATE_STRUCT(eng, TIK3UdmapState, 1, vmstate_ti_k3_udmap_engine,
                       TIK3UdmapEngine),
        VMSTATE_STRUCT_ARRAY(psil_ep_reg, TIK3UdmapState,
                             TI_K3_PSIL_MAX_EP_THREADS, 3,
                             vmstate_ti_k3_psil_thread, TIK3PsilThreadRegs),
        VMSTATE_TIMER_PTR_V(starve_timer, TIK3UdmapState, 4),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_k3_udmap_clkstop,
        &vmstate_ti_k3_udmap_emususp,
        NULL
    },
};

/* Resets: TRM SPRUJ52E register sheet 209, NAVSS0_UDMAP_0 (main). */
static const Property ti_k3_udmap_props[] = {
    DEFINE_PROP_UINT32("revision", TIK3UdmapState, revision, 0x4e5a5a02),
    DEFINE_PROP_UINT32("perf-ctrl", TIK3UdmapState, perf_ctrl_reset, 0x40),
    DEFINE_PROP_UINT32("clock-hz", TIK3UdmapState, clk_hz, 250000000),
    DEFINE_PROP_UINT32("psil-to", TIK3UdmapState, psil_to_reset, 0x400),
    DEFINE_PROP_UINT32("cap0", TIK3UdmapState, cap[0], 0x000b800f),
    DEFINE_PROP_UINT32("cap1", TIK3UdmapState, cap[1], 0),
    DEFINE_PROP_UINT32("cap2", TIK3UdmapState, cap[2], 0x014a0055),
    DEFINE_PROP_UINT32("cap3", TIK3UdmapState, cap[3], 0x010100e0),
    DEFINE_PROP_UINT32("rflowfwoes", TIK3UdmapState, rflowfwoes_reset,
                       0xffff),
    DEFINE_PROP_UINT32("tisci-dev-id", TIK3UdmapState, tisci_dev_id, 319),
    /* SoC bases of R5F TCM windows: a descriptor there is erratum i2320 */
    DEFINE_PROP_ARRAY("tcm-lint", TIK3UdmapState, num_tcm_lint, tcm_lint,
                      qdev_prop_uint64, uint64_t),
    DEFINE_PROP_UINT32("navss-dev-id", TIK3UdmapState, navss_dev_id, 280),
    DEFINE_PROP_UINT32("ringacc-dev-id", TIK3UdmapState, ringacc_dev_id,
                       315),
    DEFINE_PROP_UINT32("psil-base", TIK3UdmapState, psil_base, 0x1000),
    /* Route IDs of its reads and writes (ti-k3-routeid.h); 0: none */
    DEFINE_PROP_UINT16("route-id-rd", TIK3UdmapState, route_id_rd, 0),
    DEFINE_PROP_UINT16("route-id-wr", TIK3UdmapState, route_id_wr, 0),
    DEFINE_PROP_STRING("route-name", TIK3UdmapState, route_name),
    DEFINE_PROP_UINT32("tx-ring-base", TIK3UdmapState, tx_ring_base, 0),
    DEFINE_PROP_UINT32("rchan-event-base", TIK3UdmapState, rchan_oes, 0x400),
    DEFINE_PROP_UINT32("tchan-err-event-base", TIK3UdmapState, tchan_eoes,
                       0x200),
    DEFINE_PROP_UINT32("rchan-err-event-base", TIK3UdmapState, rchan_eoes,
                       0x480),
    DEFINE_PROP_UINT32("rflow-fw-event", TIK3UdmapState, rflowfw_evt, 0x500),
    DEFINE_PROP_UINT32("rchanrt-size", TIK3UdmapState, rchanrt_size,
                       0x80000),
    DEFINE_PROP_UINT32("tchanrt-size", TIK3UdmapState, tchanrt_size,
                       0x200000),
    /* the dtb's tchan, rchan, rflow windows (main_udmap) */
    DEFINE_PROP_UINT32("tchan-size", TIK3UdmapState, tchan_size, 0x20000),
    DEFINE_PROP_UINT32("rchan-size", TIK3UdmapState, rchan_size, 0x8000),
    DEFINE_PROP_UINT32("rflow-size", TIK3UdmapState, rflow_size, 0x4000),
    DEFINE_PROP_UINT32("tfifo-depth", TIK3UdmapState, tfifo_depth_reset,
                       0x1000),
    DEFINE_PROP_LINK("ringacc", TIK3UdmapState, ringacc, TYPE_TI_K3_RINGACC,
                     TIK3RingaccState *),
    /* the NAVSS INTA the channels' TR events go to (may be unset) */
    DEFINE_PROP_LINK("inta", TIK3UdmapState, inta, TYPE_TI_K3_INTA,
                     TIK3IntaState *),
};

static void ti_k3_udmap_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = ti_k3_udmap_realize;
    dc->unrealize = ti_k3_udmap_unrealize;
    dc->vmsd = &vmstate_ti_k3_udmap;
    rc->phases.hold = ti_k3_udmap_reset_hold;
    rc->phases.exit = ti_k3_udmap_reset_exit;
    device_class_set_props(dc, ti_k3_udmap_props);
}

static const TypeInfo ti_k3_udmap_info = {
    .name = TYPE_TI_K3_UDMAP,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3UdmapState),
    .class_init = ti_k3_udmap_class_init,
};

static void ti_k3_udmap_register_types(void)
{
    type_register_static(&ti_k3_udmap_info);
}

type_init(ti_k3_udmap_register_types)
