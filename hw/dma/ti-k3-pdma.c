/*
 * TI K3 PDMA: a peripheral DMA's PSI-L endpoint threads
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A PDMA (TRM SPRUJ52E §10.3, "Peripheral DMA") sits between a group of
 * peripherals without a PSI-L port of their own (ADC, McASP, McSPI, UART)
 * and the UDMAP: each of its channels is a PSI-L thread, source threads
 * reading a peripheral FIFO towards an rchan (DEV_TO_MEM), destination
 * threads (bit 15 set) writing what a tchan sends into one. TI's Linux
 * never touches the PDMA's own registers; it configures it through the
 * UDMA channel's PEER registers, which the hardware forwards over PSI-L
 * (TRM §10.3.1.2.5.2).
 *
 * Modelled: the threads, registered with the UDMAP that serves them, and
 * each thread's PSI-L configuration registers (below). One device per
 * PDMA. The X-Y channels of a PDMA with a data path (on the J784S4
 * MCU_PDMA3 for the ADCs, MCU_PDMA0-2, PDMA_SPI_G0/G1, PDMA_USART_G0-G2;
 * hw/arm/ti-j784s4.c) and the MCAN mode channels given their MCAN buffer
 * addresses (MCU_PDMA0 4-6, MCU_PDMA2 1-3, PDMA_MCAN) register with
 * ti_k3_udmap_psil_register(), so the firmware's RM_PSIL_PAIR and UNPAIR
 * of their threads are ACKed. Every thread of a "cfg-only" PDMA (McASP,
 * debug) registers with
 * ti_k3_udmap_psil_register_cfg_only(): they answer configuration
 * transactions with the same registers, RM_PSIL_PAIR keeps its NAK (a
 * Linux driver then falls back to PIO), and what the channel would do
 * with its peripheral once RT_ENABLE.ENABLE is set is logged once per
 * thread under -d unimp.
 *
 * The thread registers (TRM 10.3.1.3; PDMA_PSILCFG_RX for a source
 * thread, Tables 10-158 to 10-184; PDMA_PSILCFG_TX for a destination
 * thread, Tables 10-186 to 10-206; "not memory mapped and are accessed
 * indirectly via CFG_PROXY modules in NAVSS", and by the paired UDMA
 * channel's PEERn registers = word 0x400 + n). One state for both ways
 * in: the UDMAP passes both to the cfg op here.
 *  - 0x0 PEER_THREAD_ID, 0x1 PEER_CREDIT (source), 0x2 ENABLE: generic,
 *    held by the UDMAP (hw/dma/ti-k3-udmap.c). "A one-to-zero transition
 *    on this bit fully resets the channel", "including TR and pairing
 *    registers" (10.3.1.2.4.7, 10.3.1.2.5.6): the registers below go to
 *    their reset values. The UDMAP does not tell an endpoint of an ENABLE
 *    write, so the transition is seen at the thread's next register
 *    access or unpairing (a write of word 0x2 passed to the cfg op is
 *    taken as that notice, should the UDMAP send one).
 *  - 0x40 CAPABILITIES (destination): read-only 02000007h, width 2
 *    (16 bytes), 7 credits (Table 10-190).
 *  - 0x400 STATIC_TR: BURST 31 (X-Y burst addressing), ACC32 30 (32-bit
 *    FIFO accesses), X 26:24, Y 11:0; the rest reads 0. 0x401
 *    STATIC_TR_Z (source only): EOL 31, Z 11:0.
 *  - 0x402 DEBUG_1 (Y 15:0 the elements left of the event in service;
 *    source: Z 31:16 the FIFO completions of the open packet), 0x403
 *    DEBUG_2 (source: INEVENT 31 while an event is in service or read
 *    data is held, TDOWN 30 while a teardown is in progress, PAUSE 29,
 *    SPACE 28 while the Rx FIFO has room, XSPACE 27 while it has room to
 *    start an event (pdma_rx_xspace()),
 *    BUFFER 26 the MCAN Rx buffer of the next event, EVENTCNT 19:16 the
 *    pending request;
 *    destination: FLUSH 30, PAUSE 29), 0x40f DEBUG_3 (source: Z, full
 *    width): state, read-only here.
 *  - 0x404 BYTE_COUNT: the bytes moved from or to the peripheral,
 *    "write-to-decrement", wraps, 0 on a channel reset.
 *  - 0x405 AASRC FIFO_CONFIG (GROUPMODE 31, LASTSLOT 23:20, FIRSTSLOT
 *    19:16, DMAREQMASK 15:0 stored; DMAREQRESET 30 "self-clearing", reads
 *    0), 0x406 / 0x407 AASRC ORDER_TABLE0 / 1 (R/W, reset 76543210h /
 *    FEDCBA98h): stored. No PDMA of the J784S4 has an AASRC channel
 *    (10.3.1.1.1: "does not support ... AASRC" for each), so they do
 *    nothing.
 *  - 0x408 RT_ENABLE: ENABLE 31 (stays 0 on a write of 1 while the peer
 *    enable register's global enable is 0), TDOWN 30,
 *    PAUSE 29, FREE 0 R/W; destination also FLUSH 28 R/W and ERROR 2
 *    ("can only be set by hardware": never set here, reads 0); IDLE 1
 *    read-only. TDOWN on a source thread: the channel stops, sends the
 *    teardown message to the UDMAP if it has a data path and a paired
 *    rchan, "will then clear the ENABLE bit ..., however the TDOWN bit
 *    will remain set" (10.3.1.2.5.5). A destination thread gets TDOWN
 *    from its tchan's teardown message, or by a direct write; with
 *    nothing held the teardown is complete at once: ENABLE clears, TDOWN
 *    stays (10.3.1.2.4.6). PAUSE: no new burst is started; requests stay
 *    pending.
 * Any other word address: no such register (the UDMAP reads 0).
 *
 * MCU_PDMA3's channels, TRM SPRUJ52E §10.3.2.1.4, Table 10-213: channel n
 * (thread 0x7400 + n) reads ADC0 FIFO0 at 0x40208100 on the pulse event
 * MCU_ADC0_FIFO0_PULSE_0, ADC0 FIFO1 at 0x40208200 (pulse), ADC1 FIFO0 at
 * 0x40218100 on the level event MCU_ADC1_FIFO0_LEVEL_0, ADC1 FIFO1 at
 * 0x40218200 (level), X-Y mode; the SoC gives the addresses as
 * "src-fifo" and wires the ADCs' "dma-req" outputs to the named GPIO
 * inputs "dma-req" n.
 *
 * The RX data path, X-Y FIFO mode (TRM §10.3.1.2.3.1.1, §10.3.1.2.5.3.1):
 * on its DMA request a source thread makes "a total of 'Y' parameter
 * reads of 'X' parameter bytes from the data FIFO address", one element
 * per read, and passes the bytes over PSI-L to its rchan (here
 * ti_k3_udmap_psil_send_tr(), the rchan in TR mode places them by its
 * TRs). X and Y are the static TR the host writes to the paired rchan's
 * PEER0 (STATIC_TR_XY: X 26:24, Y 11:0; Linux udma_start()), forwarded
 * over PSI-L (§10.3.1.2.5.2) into the thread's STATIC_TR here, served only
 * while the thread's RT_ENABLE (the rchan's PEER8) has ENABLE set and PAUSE
 * clear. X codes 0-4 are 1, 2, 3,
 * 4 and 8 byte elements (Table 10-166; Linux udma_configure_statictr()). The request
 * is taken as a level: bursts follow each other while it stays high
 * (the ADC's request after "the previous DMA access did not empty the
 * FIFO", TRM §12.1.1.3.3.2), from a bottom half, never inside the
 * peripheral's register access that raised it. An element of up to 4
 * bytes is read as one 32-bit access, its low X bytes kept (the ADC's DMA
 * port takes 32-bit accesses only, TRM §12.1.1.1.2; my reading of how
 * the PDMA's 2-byte reads land there), an 8-byte one as two. Bytes the
 * rchan can't take (no free TR descriptor) stay in the channel's Rx FIFO
 * of 128 bytes ("8 x 128-bit data FIFO per source channel", 10.3.1.1.1)
 * and are sent when it has space; meanwhile reads go on while the FIFO
 * has room: an event starts only with room for its Y elements (an event
 * larger than the FIFO: an empty FIFO), its elements are read one by one
 * while there is room for the next (DEBUG_1 Y the rest), the packet and
 * line boundaries inside the held data kept (pdma_mark()). A teardown
 * request drops them and is answered at once.
 *
 * Generalised for every X-Y channel ("src-fifo", "dst-fifo" the data FIFO
 * addresses of TRM 10.3.2; element accesses at pdma_fifo_access()): the
 * rchan may be TR mode (above) or packet mode (Linux's UART and McSPI
 * channels, pkt_mode in k3-psil-j784s4.c): there the bytes make a packet
 * closed after Z FIFO operations and go with ti_k3_udmap_psil_send().
 * Requests: "src-edge-mask" / "dst-edge-mask" channels count rising edges
 * (TRM 10.3.1.2.3.2, 2-bit counter), the others take the level as above;
 * MCAN mode channels are pulse triggered by their type (pdma_is_edge()).
 *
 * The MCAN mode data path (TRM 10.3.1.2.3.1.2, 10.3.1.2.4.4.2,
 * 10.3.1.2.5.3.2; pdma_mcan_tx(), pdma_mcan_rx()): a Tx channel writes
 * the tchan's packet into its MCAN Tx buffer Y bytes at a time (the
 * 8-byte header once), writes TXBAR, waits for the MCAN's TX DMA pulse
 * before the next fragment; an Rx channel takes the MCAN's filter event
 * code (three pins, Table 10-155) as one event for the channel and Rx
 * buffer it names, reads Y bytes of that buffer (past the header after a
 * packet's first), clears its NDAT1 bit, and closes the packet after Z
 * buffers. No TI driver uses it (Linux m_can and PDK MCAN take no DMA).
 *
 * The TX data path, X-Y FIFO mode (TRM 10.3.1.2.4.4.1): what the paired
 * tchan sends (TR pieces or packets; SOP/EOP ignored, Table 10-154) goes
 * into the channel's 128-byte FIFO, refused while full (the tchan waits
 * for ti_k3_udmap_psil_kick()); on each request of its "dma-req-tx" input
 * Y elements of X bytes are written to the FIFO address as the data is
 * there (pdma_tx_service()). PAUSE stops at a request boundary, FLUSH
 * discards and runs free from the write that sets it (a refused tchan
 * sends again), the tchan's teardown completes once the held data is
 * written or flushed, ENABLE cleared drops it. A channel whose peripheral
 * stopped requesting (a McASP stopped before TI Linux terminates its DMA)
 * holds up to its 128 bytes until FLUSH.
 *
 * X-Y burst mode (static TR BURST, 10.3.1.2.4.4.1.1; pdma_burst_access()):
 * the element address increments by a 32-bit data phase per sample within
 * 64-byte windows. MCAN BURST, "a simple linear burst across the transfer
 * window", moves the same bytes as the model's linear 32-bit word accesses.
 *
 * End of line: with STATIC_TR_Z EOL the burst that completes Z carries
 * an EOL instead of the EOP (Table 10-168; Z 0: no packet end), passed
 * to a TR-mode rchan with the data (ti_k3_udmap_psil_send_tr() @eol); a
 * packet-mode rchan takes it as TRM Table 10-92's "EOL Asserted
 * Prematurely" on a packet channel: an error, the open packet flushed
 * (ti_k3_udmap_psil_eol()).
 * Emulation suspend (10.3.1.2.2.3; pdma_halted()): with the emulation
 * control input ("emususp", GPIO in) high, a channel whose RT_ENABLE.FREE
 * is 0 starts no new X-Y transfer (Rx burst, Tx event, MCAN buffer) and
 * acts as if paused: request edges are still counted, the transfer in
 * service ends at its X-Y boundary first; FREE 1 runs on. The input low:
 * the channels go on. The SoC drives no debug suspend into the input.
 * Not modelled: AASRC transfers (no J784S4 PDMA has an AASRC channel, 10.3.1.1.1);
 * a packet-mode rchan gets a packet only when it is closed (the
 * hardware streams it into the descriptor as it goes). The PDMA's own
 * register regions are elsewhere: the PSI-L config proxy
 * (hw/dma/ti-k3-navss-regs.c) and the PDMA5-7 ECC aggregators
 * (ti-k3-ecc-aggr, hw/misc/ti-k3-safety.c; hw/arm/ti-j784s4.c).
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/core/qdev-properties.h"
#include "hw/dma/ti-k3-pdma.h"
#include "system/address-spaces.h"
#include "system/memory.h"
#include "system/reset.h"
#include "migration/vmstate.h"
#include "trace.h"

static TIK3PdmaThread *pdma_thread(TIK3PdmaState *s, uint32_t thread)
{
    if (thread >= s->src_first && thread - s->src_first < s->src_count) {
        return &s->src[thread - s->src_first];
    }
    if (thread >= s->dst_first && thread - s->dst_first < s->dst_count) {
        return &s->dst[thread - s->dst_first];
    }
    return NULL;
}

/*
 * The UDMAP that serves @thread: the one it was paired from last. PSI-L
 * is one thread space for the whole SoC (TRM SPRUJ52E 10.2.1, Table 5-71,
 * the system thread map), so a PDMA's thread can be paired with a MAIN
 * or an MCU NAVSS UDMA channel; the SoC links the second as "udmap2" and
 * the PDMA registers its threads with both. Each UDMAP keeps its own copy
 * of the generic pairing registers (0x0-0x2), as written through its own
 * PSILCFG proxy: the model takes them from the pairing UDMAP.
 */
static TIK3UdmapState *pdma_u(TIK3PdmaState *s, uint32_t thread)
{
    TIK3PdmaThread *t = pdma_thread(s, thread);

    return t && t->via && s->udmap2 ? s->udmap2 : s->udmap;
}

bool ti_k3_pdma_paired(TIK3PdmaState *s, uint32_t thread, uint32_t *peer)
{
    TIK3PdmaThread *t = pdma_thread(s, thread);

    if (t && t->paired && peer) {
        *peer = t->peer;
    }
    return t && t->paired;
}

#define PDMA_BURSTS_PER_RUN     64
/* element writes of all destination threads in one bottom-half run */
#define PDMA_TX_WRITES_PER_RUN  4096
/*
 * The per-channel data FIFO, "8x128-bit word deep" for each destination
 * and each source channel (TRM 10.3.1.1.1): a tchan's data is refused
 * while what is held and the new data would not fit (one piece is always
 * taken into an empty FIFO: the UDMAP model hands over up to 4 KiB, or a
 * whole packet, at once).
 */
#define PDMA_CHAN_FIFO          TI_K3_PDMA_CHAN_FIFO
/* an open packet towards a packet-mode rchan is closed at this size */
#define PDMA_PKT_MAX            (1U << 20)
/*
 * "The PDMA provides a 2-bit counter per event input" (TRM 10.3.1.2.3.2).
 * HW-VERIFY(dma): an edge-triggered PDMA channel counts at most 3 DMA requests not yet served and a further edge is lost, edges are counted only while RT_ENABLE.ENABLE (and the thread's global enable) is set, also while PAUSE is set, and each counted edge starts one X-Y transfer of Y elements; TI: TRM SPRUJ52E 10.3.1.2.3.2 "a 2-bit counter per event input to accommodate startup latency" (saturation not said), Table 10-206 ENABLE "clears DMA event counts and ignores all future DMA events", PAUSE "continues to accept and count DMA events from the peripherals but will not act on them" (TX; the RX table is taken alike); check: UART0 in DMA mode 1 paired to PDMA thread 0x4700 with Y = 1: with the rchan PAUSEd (PEER_RT_EN 0xA0000000 at RCHANRT + 0x220), receive 5 bytes in internal loopback (RX trigger 1), read PDMA DEBUG_2 EVENTCNT (PSILCFG proxy word 0x403 bits 19:16: expected 3), unpause: 3 bytes must arrive in the rchan buffer and 2 stay in the UART RX FIFO
 */
#define PDMA_EVCNT_MAX          3

static const uint8_t es_of_x[8] = { 1, 2, 3, 4, 8, 0, 0, 0 };

#define STATIC_TR_MASK          0xc7000fffU     /* BURST, ACC32, X, Y */
#define STATIC_TR_BURST         (1U << 31)
#define STATIC_TR_ACC32         (1U << 30)
/* X-Y burst mode: bursts are split at a 64-byte transfer window */
#define PDMA_BURST_WINDOW       64
#define STATIC_TR_Z_MASK        0x80000fffU     /* EOL, Z */
#define FIFO_CONFIG_MASK        0x80ffffffU     /* not DMAREQRESET (30) */
#define ORDER_TABLE0_RESET      0x76543210U
#define ORDER_TABLE1_RESET      0xfedcba98U
#define RT_ENABLE_SRC_MASK      (TI_K3_PDMA_RT_ENABLE_ENABLE | \
                                 TI_K3_PDMA_RT_ENABLE_TDOWN | \
                                 TI_K3_PDMA_RT_ENABLE_PAUSE | \
                                 TI_K3_PDMA_RT_ENABLE_FREE)
#define RT_ENABLE_DST_MASK      (RT_ENABLE_SRC_MASK | \
                                 TI_K3_PDMA_RT_ENABLE_FLUSH)

/*
 * A channel reset (a one-to-zero transition of the thread's global
 * ENABLE, TRM 10.3.1.2.4.7 / 10.3.1.2.5.6; the device's reset): the
 * registers at their reset values, nothing held.
 * HW-VERIFY(dma): the AASRC ORDER_TABLE0/1 registers reset to 76543210h / FEDCBA98h and exist (as storage) on a PDMA without AASRC channels; TI: SPRUJ52E Tables 10-178/10-180/10-202/10-204 give the ENTRYn resets 0h-Fh while the register headings (10.3.1.3.1.10 etc.) say "[reset = 0h]", and 10.3.1.1.1 says no J784S4 PDMA supports AASRC; check: PSILCFG proxy (0x31F78000: CMDB 0x104 = F0000406h, CMDA 0x100 = C0004700h, RDATA 0x140) read of word 0x406 / 0x407 of thread 0x4700 after reset, then write 0 and read back
 */
/*
 * PAUSE, or emulation suspend on a channel that honours it (FREE 0).
 * HW-VERIFY(dma): a channel suspended by EMUSUSP keeps counting its DMA request edges (as under PAUSE) and serves them on the resume, and its RT_ENABLE and DEBUG_2 read as before the suspend (no PAUSE bit set); TI: TRM SPRUJ52E 10.3.1.2.2.3 "stop processing receive and transmit TRs for each channel at the next TR boundary", a TR in flight halts "at its next FIFO boundary as configured through the 'X' and 'Y' parameters", silent on events and on register state while suspended; check: halt the core whose debug suspend feeds the PDMA with a debugger while a McSPI drives PDMA thread 0x4600 (FREE 0) in DMA mode: the rchan's BCNT stays, DEBUG_2 EVENTCNT (PSILCFG proxy word 0x403 bits 19:16) rises to 3, and the counted bursts arrive on the resume
 */
static bool pdma_halted(TIK3PdmaState *s, TIK3PdmaThread *t)
{
    return (t->rt_enable & TI_K3_PDMA_RT_ENABLE_PAUSE) ||
           (s->emususp && !(t->rt_enable & TI_K3_PDMA_RT_ENABLE_FREE));
}

static void pdma_channel_reset(TIK3PdmaThread *t)
{
    t->static_tr = 0;
    t->static_tr_z = 0;
    t->byte_count = 0;
    t->fifo_config = 0;
    t->order_table[0] = ORDER_TABLE0_RESET;
    t->order_table[1] = ORDER_TABLE1_RESET;
    t->rt_enable = 0;
    t->z_count = 0;
    t->hold_len = 0;
    t->hold_eop = false;
    t->hold_eol = false;
    t->hold_wait = false;
    t->n_marks = 0;
    t->y_left = 0;
    t->evcnt = 0;
    t->tdown_pending = false;
    t->mcan_given = false;
    t->mcan_off = 0;
    t->mcan_bufs = 0;
    t->mcan_ev_new = 0;
    t->fe_acc = 0;
}

/*
 * The held data is dropped (a disabled, flushed or reset destination
 * channel "discards all held data", Table 10-206); a tchan whose data was
 * refused is told it can send again (it is dropped in turn, the credits
 * kept going: "It maintains data exchange with the UDMA-P").
 */
static void pdma_drop_held(TIK3PdmaState *s, TIK3PdmaThread *t,
                           uint32_t thread)
{
    t->hold_len = 0;
    t->hold_eop = false;
    t->hold_eol = false;
    t->hold_wait = false;
    t->n_marks = 0;
    t->y_left = 0;
    t->mcan_off = 0;
    t->mcan_given = false;
    if (t->tx_refused) {
        t->tx_refused = false;
        ti_k3_udmap_psil_kick(pdma_u(s, thread), thread);
    }
}

/* The thread's global enable (word 0x2), noticing its fall */
static bool pdma_global_en(TIK3PdmaState *s, TIK3PdmaThread *t,
                           uint32_t thread)
{
    bool en = ti_k3_udmap_psil_thread_enabled(pdma_u(s, thread), thread);

    if (t->global_en && !en) {
        trace_ti_k3_pdma_chan_reset(thread);
        pdma_channel_reset(t);
        pdma_drop_held(s, t, thread);
    }
    t->global_en = en;
    return en;
}

static bool pdma_is_mcan(TIK3PdmaState *s, uint32_t thread)
{
    uint32_t i = (thread & ~TI_K3_PSIL_DST_THREAD) -
                 (s->src_count ? s->src_first :
                  s->dst_first & ~TI_K3_PSIL_DST_THREAD);

    return i < 64 && (s->mcan_mask >> i) & 1;
}

/* The thread's buffer or FIFO address (0: none given) */
static uint64_t pdma_fifo(TIK3PdmaState *s, uint32_t thread)
{
    bool dst = thread & TI_K3_PSIL_DST_THREAD;
    uint32_t i = thread - (dst ? s->dst_first : s->src_first);

    if (dst) {
        return i < s->num_dst_fifo ? s->dst_fifo[i] : 0;
    }
    return i < s->num_src_fifo ? s->src_fifo[i] : 0;
}

/*
 * Whether the thread moves data: a channel of a PDMA with a path, an MCAN
 * mode one only with its MCAN buffer address
 */
static bool pdma_has_path(TIK3PdmaState *s, uint32_t thread)
{
    return !s->cfg_only &&
           (!pdma_is_mcan(s, thread) || pdma_fifo(s, thread));
}

/*
 * Edge (or pulse) triggered: each rising edge one event. An MCAN mode
 * channel is by its type, a property of the PDMA channel itself (each
 * channel is fixed at design time as X-Y FIFO or MCAN, TRM 10.3.1.2.3.1;
 * an Rx channel waits idle for a pulse on its DMA request input,
 * 10.3.1.2.5.3.2; the Tx side waits for its MCAN TX event,
 * 10.3.1.2.4.4.2, a high-going pulse, 12.4.4.3.2.2). An X-Y channel's trigger type is the SoC's
 * ("Trigger Type" of each input in the event maps of 10.3.2): the edge
 * masks.
 */
static bool pdma_is_edge(TIK3PdmaState *s, uint32_t thread)
{
    bool dst = thread & TI_K3_PSIL_DST_THREAD;
    uint32_t i = thread - (dst ? s->dst_first : s->src_first);

    if (pdma_is_mcan(s, thread)) {
        return true;
    }
    return i < 64 && ((dst ? s->dst_edge_mask : s->src_edge_mask) >> i) & 1;
}

/*
 * A peripheral that drops its request once a burst has moved its
 * trigger's worth and raises it again at once while its condition holds
 * (the UARTs, "rearm" masks from the SoC). The UART model shows that drop
 * itself, a zero-time low pulse on the line (hw/char/ti-am64-uart.c
 * ti_uart_update_dma(), HW-VERIFY(uart) there), which pdma_req_in()
 * counts as the next edge; so the PDMA does not count a request still
 * high at a burst's end again (it did before the UART showed the drop:
 * both together counted each burst's re-raise twice). The "rearm" masks
 * now only take a request already high when the channel is enabled
 * (pdma_rt_enable_write()).
 * HW-VERIFY(dma): a UART's TX (RX) DMA request into its PDMA X-Y channel falls when the burst of Y = trigger level bytes has been written (read) and rises again for a next burst while the TX FIFO still has trigger-level room (the RX FIFO still holds a trigger level), so an edge-triggered PDMA channel sees one edge per burst; TI: TRM SPRUJ52E 12.1.6.3.6.4.2: the RX request drops once the DMA has read the threshold's number of bytes, the TX request once the TLR spaces are written, and TX rises again when the FIFO has room for UART_TLR's number of bytes; 10.3.1.2.3.2 the PDMA counts edges; how long the request stays low is not said; PDK UART_dma.c l.181/225 sets elemCnt (Y) = the trigger level; check: MCU_UART0 in DMA mode 1, TX trigger 8 (FCR 0x0f), PDMA thread 0xf300 Y = 8 with 32 bytes queued on its tchan: all 32 bytes must leave the UART (4 bursts) without the request being toggled by software
 */
static bool pdma_rearms(TIK3PdmaState *s, uint32_t thread)
{
    bool dst = thread & TI_K3_PSIL_DST_THREAD;
    uint32_t i = thread - (dst ? s->dst_first : s->src_first);

    return i < 64 && ((dst ? s->dst_rearm_mask : s->src_rearm_mask) >> i) & 1;
}

static void pdma_rearm(TIK3PdmaState *s, TIK3PdmaThread *t, uint32_t thread)
{
    if (t->req && pdma_rearms(s, thread) && pdma_is_edge(s, thread) &&
        (t->rt_enable & TI_K3_PDMA_RT_ENABLE_ENABLE) &&
        t->evcnt < PDMA_EVCNT_MAX) {
        t->evcnt++;
        trace_ti_k3_pdma_event(thread, t->evcnt);
    }
}

/* A request waits: an edge counted, or the level high */
static bool pdma_pending(TIK3PdmaState *s, TIK3PdmaThread *t,
                         uint32_t thread)
{
    return pdma_is_edge(s, thread) ? t->evcnt : t->req;
}

/*
 * One element of @es bytes at the channel's FIFO address, "a single 'X'
 * element in size" (TRM 10.3.1.2.4.4.1, 10.3.1.2.5.3.1): an access of the
 * element's size (1, 2 or 4 bytes); with ACC32 ("all accesses will have
 * XCNT=4", Table 10-166/10-192) or the PDMA's fifo-acc32, and for 3-byte
 * elements, a 32-bit access whose low bytes are the element's (zero
 * above on a write); an 8-byte element as two 32-bit accesses at the
 * same address (a 32-bit VBUSP master, 10.3.1.1.1).
 * HW-VERIFY(dma): a PDMA element of 3 bytes (X code 2) is one 32-bit access with the top byte 0 on a write and dropped on a read, and one of 8 bytes (X code 4) two 32-bit accesses to the same FIFO address, low word first; TI: TRM 10.3.1.2.4.4.1: one DMA write per X element, 10.3.1.1.1 a 32-bit VBUSP interface, 10.3.1.2.4.4.1.1: no 64-bit samples in a burst on the 32-bit bus, use two 32-bit samples; how a 24-bit or 64-bit element reaches a 32-bit port outside burst mode is not said; check: McSPI0 channel 0 in DMA TX mode, word length 24 (CHCONF WL 0x17), PDMA thread 0xc600 X = 2, Y = 1, a buffer of 0x11223344 0x55667788: scope or loop back the SPI data: 0x223344 then 0x667788 (the model) or the bytes repacked (not the model)
 */
static void pdma_bus(uint32_t thread, uint64_t a, uint8_t *w, uint32_t n,
                     bool write)
{
    if (address_space_rw(&address_space_memory, a, MEMTXATTRS_UNSPECIFIED,
                         w, n, write) != MEMTX_OK) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-pdma: thread 0x%04x: bus "
                      "error %s FIFO 0x%" PRIx64 "\n", thread,
                      write ? "writing" : "reading", a);
    }
}

/*
 * X-Y burst mode (static TR BURST, TRM 10.3.1.2.4.4.1.1, Tables 10-166 /
 * 10-192): the VBUSP address steps up through the burst, a burst is split
 * at a 64-byte transfer window, each bus data phase carries one sample
 * (the PDMA's 32-bit VBUSP, 10.3.1.1.1), and writes leave gaps in the
 * byte enables where needed; a read keeps only the sample's bytes of the
 * data phase (24 bits for a 3-byte sample). Element @k of the request is at the
 * FIFO address + 4 (k mod 16): a 32-bit read whose low X bytes are the
 * sample, a write of the sample's X bytes (32 bits with ACC32 or for a
 * 3-byte sample, the top byte 0). No 64-bit samples in a burst on the
 * 32-bit bus: an 8-byte element is moved as outside burst mode.
 * HW-VERIFY(dma): in X-Y burst mode element k of a DMA request is at the channel's FIFO address + 4 * (k mod 16), each 64-byte sub-burst starting again at the FIFO address, a read is a 32-bit data phase whose low X bytes are the sample and a write carries the sample in the low byte lanes; TI: TRM 10.3.1.2.4.4.1.1 (address increments, 64-byte transfer window, one sample per data phase, gapped byte enables), silent on where a sub-burst after the first starts and on which byte lanes hold a short sample; check: McASP0 TX in DMA mode through its data port (MCASP0_DMA 0x02B08000, AFIFO on), PDMA thread 0xc400 static TR BURST 1, ACC32 1, X 3, Y 24, one DMA request, with a CTools/bus trace of the PDMA's VBUSP writes: addresses 0x02B08000-0x02B0803C then 0x02B08000-0x02B0801C mean the model is right
 */
static void pdma_burst_access(TIK3PdmaState *s, TIK3PdmaThread *t,
                              uint32_t thread, uint64_t fifo, uint8_t *buf,
                              uint32_t es, uint32_t k, bool write)
{
    uint64_t a = fifo + 4 * (k % (PDMA_BURST_WINDOW / 4));
    uint8_t w[4] = { 0 };

    if (write) {
        bool acc32 = s->fifo_acc32 || (t->static_tr & STATIC_TR_ACC32) ||
                     es == 3;

        memcpy(w, buf, es);
        pdma_bus(thread, a, w, acc32 ? 4 : es, true);
    } else {
        pdma_bus(thread, a, w, 4, false);
        memcpy(buf, w, es);
    }
}

static void pdma_fifo_access(TIK3PdmaState *s, TIK3PdmaThread *t,
                             uint32_t thread, uint64_t fifo, uint8_t *buf,
                             uint32_t es, uint32_t k, bool write)
{
    bool acc32 = s->fifo_acc32 || (t->static_tr & STATIC_TR_ACC32) ||
                 es == 3 || es == 8;
    uint32_t n = acc32 ? 4 : es;

    if ((t->static_tr & STATIC_TR_BURST) && es <= 4) {
        pdma_burst_access(s, t, thread, fifo, buf, es, k, write);
        return;
    }
    if ((t->static_tr & STATIC_TR_BURST) && k == 0) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-pdma: thread 0x%04x: BURST "
                      "with 64-bit elements (not supported on a 32-bit "
                      "bus); moved without burst\n", thread);
    }
    for (uint32_t o = 0; o < es; o += n) {
        uint8_t w[4] = { 0 };

        if (write) {
            memcpy(w, buf + o, MIN(es - o, n));
        }
        pdma_bus(thread, fifo, w, n, write);
        if (!write) {
            memcpy(buf + o, w, MIN(es - o, n));
        }
    }
}

/*
 * Source threads: the held data as segments, each up to the next packet
 * or line boundary (mark), the last one open. pdma_mark() closes the held
 * data with a boundary; pdma_seg() is the first segment's length and
 * flags; pdma_take() removes @n bytes from the front (a mark reached is
 * gone with them).
 */
static void pdma_mark(TIK3PdmaThread *t, uint8_t flags)
{
    if (t->n_marks && t->mark_end[t->n_marks - 1] == t->hold_len) {
        t->mark_flags[t->n_marks - 1] = flags;
        return;
    }
    if (t->n_marks < TI_K3_PDMA_MAX_MARKS && t->hold_len) {
        t->mark_end[t->n_marks] = t->hold_len;
        t->mark_flags[t->n_marks++] = flags;
    }
}

static uint32_t pdma_seg(TIK3PdmaThread *t, uint8_t *flags)
{
    *flags = t->n_marks ? t->mark_flags[0] : 0;
    return t->n_marks ? t->mark_end[0] : t->hold_len;
}

static void pdma_take(TIK3PdmaThread *t, uint32_t n)
{
    uint32_t k = 0;

    n = MIN(n, t->hold_len);
    memmove(t->hold, t->hold + n, t->hold_len - n);
    t->hold_len -= n;
    for (uint32_t i = 0; i < t->n_marks; i++) {
        if (t->mark_end[i] > n) {
            t->mark_end[k] = t->mark_end[i] - n;
            t->mark_flags[k++] = t->mark_flags[i];
        }
    }
    t->n_marks = k;
}

/* Nothing held any more (a teardown, a drop) */
static void pdma_src_clear(TIK3PdmaThread *t)
{
    t->hold_len = 0;
    t->n_marks = 0;
    t->hold_eop = false;
    t->hold_eol = false;
    t->hold_wait = false;
}

/*
 * The first packet held (towards a packet-mode rchan) goes to the rchan:
 * false if it has no free descriptor yet (the packet waits for
 * ops->space).
 */
static bool pdma_pkt_send(TIK3PdmaState *s, TIK3PdmaThread *t,
                          uint32_t thread)
{
    uint8_t flags;
    uint32_t len = pdma_seg(t, &flags);
    TIK3PsilPacket pkt = {
        .data = t->hold, .len = len,
        .flow_id = TI_K3_PSIL_FLOW_NONE,
    };
    TIK3PsilStatus st = ti_k3_udmap_psil_send(pdma_u(s, thread), thread, &pkt);

    if (st == TI_K3_PSIL_NO_DESC) {
        t->hold_wait = true;
        return false;
    }
    if (st != TI_K3_PSIL_OK) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-pdma: thread 0x%04x: packet of "
                      "%u bytes dropped (rchan not enabled)\n", thread, len);
    }
    pdma_take(t, len);
    t->hold_wait = false;
    return true;
}

/*
 * A source thread's teardown is complete (TRM 10.3.1.2.5.5): nothing is
 * read any more, the teardown message goes to the paired rchan, ENABLE
 * clears, TDOWN stays. The paired DMA gets the teardown only after the
 * channel's earlier data has all gone out: an open packet towards a
 * packet-mode rchan is closed and sent first.
 * HW-VERIFY(dma): at a source thread's teardown the bytes of a packet not yet closed by Z (towards a packet-mode rchan) are sent as a packet of their own before the teardown message, and bytes the rchan has no descriptor for are dropped; TI: TRM 10.3.1.2.5.5: the paired DMA sees the teardown only after the channel's earlier data has been flushed; how the open packet ends is not said; check: UART0 RX in DMA mode, packet-mode rchan paired to thread 0x4700, static TR Y = 1 Z = 16, receive 5 bytes in loopback, then PEER_RT_EN = C0000000h: the rchan's completion queue must get a 5-byte descriptor before the teardown marker
 */
static void pdma_src_teardown_done(TIK3PdmaState *s, TIK3PdmaThread *t,
                                   uint32_t thread, bool answer)
{
    TIK3PsilPacket td = { .teardown = true };

    trace_ti_k3_pdma_teardown(thread);
    if (answer && t->hold_len && !t->hold_wait &&
        ti_k3_udmap_psil_peer_mode(pdma_u(s, thread), thread) == 0) {
        pdma_mark(t, TI_K3_PDMA_MARK_EOP);
        pdma_pkt_send(s, t, thread);
    }
    t->tdown_pending = false;
    pdma_src_clear(t);
    t->y_left = 0;
    t->z_count = 0;
    t->evcnt = 0;
    t->mcan_bufs = 0;
    t->rt_enable &= ~TI_K3_PDMA_RT_ENABLE_ENABLE;
    t->rt_enable |= TI_K3_PDMA_RT_ENABLE_TDOWN;
    if (answer) {
        ti_k3_udmap_psil_send(pdma_u(s, thread), thread, &td);
    }
}

/*
 * What is held for the rchan goes to it, segment by segment (TR mode: as
 * much as it takes; packet mode: each closed packet). What the rchan
 * cannot take stays in the channel's FIFO (hold_wait).
 */
static void pdma_src_flush(TIK3PdmaState *s, TIK3PdmaThread *t,
                           uint32_t thread)
{
    uint32_t taken, len;
    uint8_t flags;
    TIK3PsilStatus st;

    t->hold_wait = false;
    switch (ti_k3_udmap_psil_peer_mode(pdma_u(s, thread), thread)) {
    case 0:
        while (t->hold_len) {
            len = pdma_seg(t, &flags);
            if (flags & TI_K3_PDMA_MARK_EOL) {
                /*
                 * TRM Table 10-92: an error on a packet channel, the open
                 * packet's data flushed
                 */
                if (ti_k3_udmap_psil_eol(pdma_u(s, thread), thread) ==
                    TI_K3_PSIL_NO_DESC) {
                    t->hold_wait = true;
                    return;
                }
                qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-pdma: thread 0x%04x: "
                              "EOL to a packet-mode rchan, open packet of %u "
                              "bytes flushed\n", thread, len);
                pdma_take(t, len);
                continue;
            }
            if (!(flags & TI_K3_PDMA_MARK_EOP)) {
                if (t->hold_len < PDMA_PKT_MAX) {
                    return;
                }
                qemu_log_mask(LOG_UNIMP, "ti-k3-pdma: thread 0x%04x: open "
                              "packet closed at %u bytes (model limit)\n",
                              thread, t->hold_len);
                pdma_mark(t, TI_K3_PDMA_MARK_EOP);
            }
            if (!pdma_pkt_send(s, t, thread)) {
                return;
            }
        }
        return;
    case 1:
        while (t->hold_len) {
            len = pdma_seg(t, &flags);
            taken = 0;
            st = ti_k3_udmap_psil_send_tr(pdma_u(s, thread), thread, t->hold,
                                          len, &taken,
                                          flags & TI_K3_PDMA_MARK_EOP,
                                          flags & TI_K3_PDMA_MARK_EOL);
            if (st == TI_K3_PSIL_NO_DESC ||
                (st == TI_K3_PSIL_OK && taken < len)) {
                pdma_take(t, taken);
                t->hold_wait = true;
                return;
            }
            if (st != TI_K3_PSIL_OK) {
                qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-pdma: thread 0x%04x: %u "
                              "bytes dropped (rchan not enabled)\n", thread,
                              t->hold_len);
                break;
            }
            pdma_take(t, len);
        }
        break;
    default:
        break;
    }
    pdma_src_clear(t);
}

/*
 * The bytes of the source channel's FIFO in use: what waits for the rchan.
 * Data the rchan takes as it comes (a TR-mode rchan with space, a
 * packet-mode rchan's open packet, gathered here until Z closes it) does
 * not fill it.
 */
static uint32_t pdma_rx_fill(TIK3PdmaThread *t)
{
    return t->hold_wait ? t->hold_len : 0;
}

/*
 * Room in the source channel's FIFO to start serving a DMA event (DEBUG_2
 * XSPACE): its Y elements of X bytes, or the whole FIFO when the event is
 * larger than the FIFO.
 * HW-VERIFY(dma): a source X-Y channel starts serving a counted DMA event only when its 8 x 128-bit Rx FIFO has room for the event's whole Y elements of X bytes (an event larger than 128 bytes: when the FIFO is empty), then reads its elements one by one while the FIFO has room for the next, so with the rchan stalled (no TR descriptor) up to 128 bytes are read from the peripheral and the rest of an event waits in DEBUG_1 Y; TI: TRM SPRUJ52E 10.3.1.1.1 "8 x 128-bit data FIFO per source channel", 10.3.1.2.1.4 the Rx buffers' fullness makes the scheduler "initiate DMA opportunities to backfill the buffers", 10.3.1.2.5.3.1 reads "as quickly as possible given availability of data in the Rx channelized FIFO", Table 10-172 XSPACE "enough internal FIFO space available to start servicing a peripheral DMA event", Table 10-170 Y "the number of X sized samples yet to be read ... for the DMA event being serviced"; how much space "enough" is not said; check: MAIN_UART0 in internal loopback, DMA mode 1 with RX trigger 4, PDMA thread 0x4700 X 0 Y 4 paired with a TR-mode rchan whose free queue is empty, PEER_RT_EN ENABLE: send 64 bytes, then 64 more, then 64 more: RXFIFO_LVL (0x02800064) reads 0, 0, 64 (128 bytes taken into the PDMA's FIFO, none to memory) and the rchan's PEER3 (DEBUG_2) bits 28/27 SPACE/XSPACE read 1/1 after the first 64 and 0/0 after the second
 */
static bool pdma_rx_xspace(TIK3PdmaThread *t, uint32_t es, uint32_t y)
{
    return pdma_rx_fill(t) + MIN(es * y, PDMA_CHAN_FIFO) <= PDMA_CHAN_FIFO;
}

/*
 * Source thread @i: serve its DMA events (TRM 10.3.1.2.5.3.1): start one
 * while there is room (pdma_rx_xspace()), read its Y elements of X bytes
 * from the FIFO address one by one while the channel FIFO has room for
 * the next, pass them on. True if a whole event was served; false if
 * nothing (more) could be done.
 */
static bool pdma_burst(TIK3PdmaState *s, uint32_t i)
{
    TIK3PdmaThread *t = &s->src[i];
    uint32_t thread = s->src_first + i, xy, y, es, n, k0;
    uint64_t fifo = i < s->num_src_fifo ? s->src_fifo[i] : 0;
    int mode;

    if (!pdma_has_path(s, thread) || !t->paired || !fifo ||
        !pdma_global_en(s, t, thread) ||
        !(t->rt_enable & TI_K3_PDMA_RT_ENABLE_ENABLE) ||
        pdma_halted(s, t) || t->tdown_pending) {
        return false;
    }
    mode = ti_k3_udmap_psil_peer_mode(pdma_u(s, thread), thread);
    if (mode < 0) {
        return false;
    }
    xy = t->static_tr;
    es = es_of_x[(xy >> 24) & 7];
    y = xy & 0xfff;
    if (!es || !y) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-pdma: thread 0x%04x: static "
                      "TR XY 0x%08x has no element size or count\n", thread,
                      xy);
        return false;
    }
    if (!t->y_left) {
        if (!pdma_pending(s, t, thread) || !pdma_rx_xspace(t, es, y)) {
            return false;
        }
        if (pdma_is_edge(s, thread)) {
            t->evcnt--;
        }
        t->y_left = y;
    }
    while (t->y_left) {
        /*
         * at most what the FIFO has room for: a TR-mode rchan's data is
         * all in it until taken; a packet-mode rchan's open packet only
         * once a closed one waits (pdma_rx_fill())
         */
        n = t->y_left;
        if (mode == 1 || t->hold_wait) {
            n = MIN(n, (PDMA_CHAN_FIFO - MIN(t->hold_len,
                                             PDMA_CHAN_FIFO)) / es);
        }
        if (!n) {
            return false;               /* the FIFO is full */
        }
        k0 = y - MIN(t->y_left, y);
        t->hold = g_realloc(t->hold, t->hold_len + n * es);
        for (uint32_t k = 0; k < n; k++) {
            /* HW-VERIFY(dma): MCU_PDMA3 reads an element of 1 to 4 bytes (static TR X code 0-3) from the ADC's DMA FIFO address (0x40208100 for ADC0 FIFO0) as one 32-bit access and keeps its low X bytes, so each element pops exactly one FIFO word whatever X is; TI: TRM 10.3.1.2.5.3.1 says the thread makes Y reads of X bytes from the FIFO address and 12.1.1.1.2 that the ADC's DMA port takes 32-bit accesses only; how a 2-byte PDMA read lands on that port is not said; check: Linux IIO buffered capture on MCU_ADC0 with DMA (ti_am335x_adc, 16-bit samples, rchan paired to PSI-L thread 0x7400), several channels in the scan: the buffer must hold consecutive conversions in step order with none skipped or doubled; a pattern with every other sample missing would mean a 2-byte read pops the FIFO differently */
            pdma_fifo_access(s, t, thread, fifo, t->hold + t->hold_len + k * es,
                             es, k0 + k, false);
        }
        trace_ti_k3_pdma_burst(thread, es, n);
        t->hold_len += n * es;
        t->byte_count += n * es;
        t->y_left -= n;
        if (!t->y_left) {
            /*
             * A FIFO operation is complete; Z of them make a packet,
             * closed with an EOP (Table 10-168; Z 0: no packet
             * delineation). With the EOL flag the PDMA sends an end of
             * line instead: a TR-mode rchan moves its TR on by the TR's
             * EOL_ADV (TRM 10.1.3.20.2.4); a packet-mode rchan takes it
             * as an error and the open packet is flushed (Table 10-92
             * "EOL Asserted Prematurely", ti_k3_udmap_psil_eol()).
             * HW-VERIFY(dma): with STATIC_TR_Z EOL set the PDMA ends every Z FIFO operations with an EOL and never an EOP; TI: Table 10-168 "the PDMA will instead trigger an EOL at the completion of Z", whether an EOP ever follows is not said (what a packet-mode receiver does with the EOL: Table 10-92); check: MCU ADC0 through MCU_PDMA3 into a TR-mode rchan whose type 1 TR has ICNT0 = one burst, EOL_ADV 1, with EOL set and Z 1: each burst starts a new ICNT0 line, the TR's response 00h, no long packet
             */
            t->z_count++;
            if ((t->static_tr_z & 0xfff) &&
                t->z_count >= (t->static_tr_z & 0xfff)) {
                t->z_count = 0;
                pdma_mark(t, (t->static_tr_z & (1U << 31)) ?
                          TI_K3_PDMA_MARK_EOL : TI_K3_PDMA_MARK_EOP);
            }
        }
        if (!t->hold_wait) {
            pdma_src_flush(s, t, thread);
        }
    }
    return true;
}

/*
 * Destination thread @j: the requests served from the held data (TRM
 * 10.3.1.2.4.4.1): on each request "a total of 'Y' parameter writes of 'X'
 * parameter bytes to the data FIFO address", element by element as the
 * data is there; an element the tchan has not sent yet waits (DEBUG_1 Y
 * the elements left). PAUSE stops at the next request boundary, FLUSH
 * discards everything and runs free, a teardown from the tchan completes
 * once all the held data has been written.
 */
static void pdma_tx_service(TIK3PdmaState *s, uint32_t j, unsigned *budget)
{
    TIK3PdmaThread *t = &s->dst[j];
    uint32_t thread = s->dst_first + j, off = 0, es, y;
    uint64_t fifo = j < s->num_dst_fifo ? s->dst_fifo[j] : 0;

    if (!pdma_has_path(s, thread)) {
        return;
    }
    if (!t->paired || !pdma_global_en(s, t, thread) ||
        !(t->rt_enable & TI_K3_PDMA_RT_ENABLE_ENABLE)) {
        if (t->hold_len || t->tx_refused || t->y_left) {
            pdma_drop_held(s, t, thread);
        }
        t->evcnt = 0;
        return;
    }
    if (t->rt_enable & TI_K3_PDMA_RT_ENABLE_FLUSH) {
        /*
         * FLUSH: TX data is dropped rather than sent to the peripheral,
         * running free of DMA requests, PAUSE included (Table 10-206)
         */
        pdma_drop_held(s, t, thread);
        t->evcnt = 0;
    }
    es = es_of_x[(t->static_tr >> 24) & 7];
    y = t->static_tr & 0xfff;
    while (fifo && *budget) {
        if (!t->y_left) {
            if ((t->rt_enable & TI_K3_PDMA_RT_ENABLE_FLUSH) ||
                pdma_halted(s, t) || !pdma_pending(s, t, thread)) {
                break;
            }
            if (!es || !y) {
                qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-pdma: thread 0x%04x: "
                              "static TR XY 0x%08x has no element size or "
                              "count\n", thread, t->static_tr);
                break;
            }
            if (pdma_is_edge(s, thread)) {
                t->evcnt--;
            }
            t->y_left = y;
        }
        if (t->hold_len - off < es) {
            break;              /* the element waits for the tchan */
        }
        pdma_fifo_access(s, t, thread, fifo, t->hold + off, es,
                         y - t->y_left, true);
        off += es;
        t->y_left--;
        t->byte_count += es;
        (*budget)--;
        trace_ti_k3_pdma_tx_write(thread, es, fifo, t->y_left);
    }
    if (off) {
        memmove(t->hold, t->hold + off, t->hold_len - off);
        t->hold_len -= off;
    }
    if (t->tdown_pending && !t->hold_len) {
        /*
         * all data out to the peripheral: ENABLE clears, TDOWN stays set
         * (10.3.1.2.4.6)
         */
        trace_ti_k3_pdma_teardown(thread);
        t->tdown_pending = false;
        t->y_left = 0;
        t->evcnt = 0;
        t->rt_enable &= ~TI_K3_PDMA_RT_ENABLE_ENABLE;
        t->rt_enable |= TI_K3_PDMA_RT_ENABLE_TDOWN;
    }
    if (t->tx_refused && t->hold_len < PDMA_CHAN_FIFO) {
        t->tx_refused = false;
        ti_k3_udmap_psil_kick(pdma_u(s, thread), thread);
    }
}

/*
 * MCAN mode (TRM 10.3.1.2.3.1.2, 10.3.1.2.4.4.2, 10.3.1.2.5.3.2). The
 * MCAN's buffers are linear in its message RAM; the channel's buffer
 * address is its "Data FIFO Address" of the event maps (10.3.2: Tx
 * channel k of an MCAN at message RAM + 48h k, its Tx Buffer k; Rx
 * channel k at + 900h + 90h k, two 72-byte buffers, Rx Buffers 2k and
 * 2k + 1). A burst is at most one 72-byte MCAN buffer; the static TR's Y
 * is the bytes per buffer, clamped to 16..72 (Tables 10-166, 10-192), the 8-byte header included on a packet's first
 * buffer and skipped on the others.
 */
#define PDMA_MCAN_BUF           72
#define PDMA_MCAN_HDR           8

static uint32_t pdma_mcan_y(TIK3PdmaThread *t)
{
    return MIN(MAX(t->static_tr & 0xfff, 16), PDMA_MCAN_BUF);
}

/*
 * The MCAN channel index of @thread (the "mcan-mask" bit), and the first
 * channel of its MCAN's three: an MCAN's Tx (Rx) channels are the
 * consecutive runs of three in the mask from its lowest bit (TRM Tables
 * 10-207/208, 10-211/212, 10-214/215: MCANn TX_k / FE_k at 3n + k).
 */
static uint32_t pdma_mcan_index(TIK3PdmaState *s, uint32_t thread)
{
    return (thread & ~TI_K3_PSIL_DST_THREAD) -
           (s->src_count ? s->src_first :
            s->dst_first & ~TI_K3_PSIL_DST_THREAD);
}

static uint32_t pdma_mcan_first(TIK3PdmaState *s, uint32_t idx)
{
    uint32_t r = idx;

    while (r > 0 && (s->mcan_mask >> (r - 1)) & 1) {
        r--;
    }
    return r + (idx - r) / 3 * 3;
}

/*
 * The MCAN's message RAM takes 32-bit accesses: @n bytes as words, the
 * last one zero-padded on a write.
 * HW-VERIFY(dma): an MCAN mode PDMA channel reads and writes the MCAN message RAM in whole 32-bit words, a Tx fragment whose length is not a multiple of 4 writing zeros up to the word's end, an Rx read of Y bytes reading Y rounded up and keeping Y; TI: TRM 10.3.1.1.1.5 a 32-bit VBUSP read/write interface, 10.3.1.2.4.4.2.1 "a simple linear burst across the transfer window", byte enables not said; check: PDMA_MCAN Tx thread 0xc70a with Y = 18, one packet of 18 bytes after writing 0xffffffff to MCAN0 message RAM + 0x10/0x14: read 0x02708010/0x02708014 (the model: 0x0000xxxx, ffffffff)
 */
static void pdma_mcan_access(TIK3PdmaState *s, uint32_t thread,
                             uint64_t addr, uint8_t *buf, uint32_t n,
                             bool write)
{
    for (uint32_t o = 0; o < n; o += 4) {
        uint8_t w[4] = { 0 };

        if (write) {
            memcpy(w, buf + o, MIN(n - o, 4));
        }
        if (address_space_rw(&address_space_memory, addr + o,
                             MEMTXATTRS_UNSPECIFIED, w, 4, write) !=
            MEMTX_OK) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-pdma: thread 0x%04x: bus "
                          "error %s MCAN buffer 0x%" PRIx64 "\n", thread,
                          write ? "writing" : "reading", addr + o);
        }
        if (!write) {
            memcpy(buf + o, w, MIN(n - o, 4));
        }
    }
}

/*
 * The buffer goes back to the MCAN: "a write of a fixed value to a fixed
 * address after each DMA event is serviced" (10.3.1.2.3.1.2), "by
 * performing an MCAN register write" (Tx), "by writing a CAN register"
 * (Rx).
 * HW-VERIFY(dma): the PDMA's ownership write is MCAN_TXBAR = 1 << k for Tx channel k (Tx Buffer k pending) and MCAN_NDAT1 = 1 << b for Rx Buffer b (New Data cleared, write 1 to clear), b = 2k + the event's buffer bit, so the MCAN must have TXBC.TBSA = 0, RXBC.RBSA = 900h and 64-byte data fields for the PDMA's buffers to be the MCAN's buffers 0-2 / 0-5; TI: 10.3.1.2.3.1.2 "a fixed value to a fixed address", 10.3.1.2.4.4.2 "an MCAN register write", 10.3.1.2.5.3.2 "writing a CAN register", 12.4.4.3.2.2 "followed by writing 1 to the corresponding MCAN_TXBAR[0] AR bit"; which register and value is not said; check: MCAN0 in internal loopback with TBSA 0, RBSA 900h, 64-byte elements, filter SFEC 7 ID 5 code 2 to Rx Buffer 0; PDMA_MCAN Tx 0xc70a and Rx 0x470a paired with UDMA channels: send one 16-byte packet: MCAN0 TXBTO (0x027010d8) bit 0 set and NDAT1 (0x02701098) reads 0 after the Rx packet arrives
 */
static void pdma_mcan_ack(TIK3PdmaState *s, uint32_t thread, uint32_t bit)
{
    bool dst = thread & TI_K3_PSIL_DST_THREAD;
    uint32_t i = thread - (dst ? s->dst_first : s->src_first);
    uint64_t a = dst ? (i < s->num_dst_mcan_ack ? s->dst_mcan_ack[i] : 0) :
                       (i < s->num_src_mcan_ack ? s->src_mcan_ack[i] : 0);
    uint32_t v = 1U << bit;
    MemTxResult r = MEMTX_OK;

    trace_ti_k3_pdma_mcan_ack(thread, a, v);
    if (a) {
        address_space_stl_le(&address_space_memory, a, v,
                             MEMTXATTRS_UNSPECIFIED, &r);
    }
    if (r != MEMTX_OK) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-pdma: thread 0x%04x: bus error "
                      "writing MCAN register 0x%" PRIx64 "\n", thread, a);
    }
}

/*
 * An MCAN's filter event pins, inputs "dma-req" of its three Rx channels
 * (FE_k to channel 3n + k, Table 10-215). "The event bits determine the
 * channel and one of two CAN buffers to use" (10.3.1.2.5.3.2, Table
 * 10-155): the pins risen together make a code, FE2..FE0 = 010b/011b
 * channel offset 0 Rx buffer 0/1, 100b/101b offset 1 buffers 2/3,
 * 110b/111b offset 2 buffers 4/5, 000b/001b "Not used". The code is
 * taken when the last of its pins falls; the event is counted on the
 * channel the code names.
 * HW-VERIFY(dma): an MCAN mode Rx event is counted (2-bit counter, DEBUG_2 EVENTCNT) on the channel Table 10-155's code names, not on each pin's own channel, only while that channel's RT_ENABLE.ENABLE is set, and a code 000b/001b is dropped; TI: 10.3.1.2.5.3.2 Table 10-155 decodes FE2..FE0 to channel offset and buffer, 10.3.1.2.3.2 "a 2-bit counter per event input", silent on which counter an MCAN code counts in and on code 001b; check: MCU_MCAN0 filter element SFEC 7 ID 5 SFID2[8:6] = 2, MCU_PDMA0 Rx threads 0x7104-0x7106 enabled and paused through the PSILCFG proxy, receive one ID 5 frame: word 0x403 bits 19:16 of 0x7104 (model: 1) and of 0x7105 (model: 0)
 */
static void pdma_fe_in(TIK3PdmaState *s, uint32_t i, int level)
{
    TIK3PdmaThread *t = &s->src[i];
    uint32_t first = pdma_mcan_first(s, pdma_mcan_index(s, s->src_first + i));
    TIK3PdmaThread *g = &s->src[first];
    uint32_t code, c, thread;
    bool rise = level && !t->req;

    t->req = level;
    if (rise) {
        g->fe_acc |= 1U << (i - first);
        return;
    }
    if (level || !g->fe_acc) {
        return;
    }
    for (uint32_t k = first; k < first + 3 && k < s->src_count; k++) {
        if (s->src[k].req) {
            return;             /* a pin of the code is still high */
        }
    }
    code = g->fe_acc;
    g->fe_acc = 0;
    if (code < 2) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-pdma: thread 0x%04x: MCAN "
                      "filter event code %u is not used (Table 10-155)\n",
                      s->src_first + first, code);
        return;
    }
    c = first + (code >> 1) - 1;
    thread = s->src_first + c;
    t = &s->src[c];
    if (c < s->src_count && pdma_is_mcan(s, thread) &&
        pdma_global_en(s, t, thread) &&
        (t->rt_enable & TI_K3_PDMA_RT_ENABLE_ENABLE) &&
        t->evcnt < PDMA_EVCNT_MAX) {
        t->mcan_bufs |= (code & 1) << t->evcnt;
        t->evcnt++;
        trace_ti_k3_pdma_event(thread, t->evcnt);
        qemu_bh_schedule(s->bh);
    }
}

/*
 * MCAN mode Rx channel @i: one counted event served (10.3.1.2.5.3.2):
 * the PDMA copies Y bytes out of the matching CAN buffer, the 8-byte
 * header skipped on a packet's buffers after the first; the buffer goes
 * back to the MCAN; Z buffers make a packet (STATIC_TR_Z: the number of
 * Rx buffers read before the CPPI packet ends with EOP; 0 gives no packet
 * boundaries at all). False if nothing could be done.
 * HW-VERIFY(dma): on an MCAN Rx buffer after a packet's first the PDMA copies Y - 8 bytes from buffer offset 8 (Y counts the skipped header), so each buffer adds Y - 8 bytes; TI: Table 10-166: Y counts the 8-byte MCAN header on a packet's first fragment, 10.3.1.2.5.3.2: Y bytes are copied and the first 8 are skipped; check: MCU_MCAN0 two frames of 64 data bytes (ID 5, codes 2 then 3), MCU_PDMA0 Rx thread 0x7104 Y = 72 Z = 2 into a packet-mode rchan: the descriptor's packet length (model: 72 + 64 = 136)
 */
static bool pdma_mcan_rx(TIK3PdmaState *s, uint32_t i)
{
    TIK3PdmaThread *t = &s->src[i];
    uint32_t thread = s->src_first + i;
    uint32_t idx = pdma_mcan_index(s, thread);
    uint32_t k = idx - pdma_mcan_first(s, idx), buf, skip, n;
    uint64_t addr = pdma_fifo(s, thread);

    if (!t->evcnt || !t->paired || !addr ||
        !pdma_global_en(s, t, thread) ||
        !(t->rt_enable & TI_K3_PDMA_RT_ENABLE_ENABLE) ||
        pdma_halted(s, t) || t->tdown_pending ||
        t->hold_wait || ti_k3_udmap_psil_peer_mode(pdma_u(s, thread), thread) < 0) {
        return false;
    }
    buf = t->mcan_bufs & 1;
    t->mcan_bufs >>= 1;
    t->evcnt--;
    skip = t->z_count ? PDMA_MCAN_HDR : 0;
    n = pdma_mcan_y(t) - skip;
    t->hold = g_realloc(t->hold, t->hold_len + n);
    pdma_mcan_access(s, thread, addr + buf * PDMA_MCAN_BUF + skip,
                     t->hold + t->hold_len, n, false);
    trace_ti_k3_pdma_mcan_rx(thread, 2 * k + buf, n, t->z_count);
    pdma_mcan_ack(s, thread, 2 * k + buf);
    t->hold_len += n;
    t->byte_count += n;
    t->z_count++;
    if ((t->static_tr_z & 0xfff) && t->z_count >= (t->static_tr_z & 0xfff)) {
        t->z_count = 0;
        pdma_mark(t, TI_K3_PDMA_MARK_EOP);
    }
    pdma_src_flush(s, t, thread);
    return true;
}

/*
 * MCAN mode Tx channel @j (10.3.1.2.4.4.2): the PDMA "will start out
 * owning the TX buffer space"; with packet data from the tchan it copies
 * "the smaller of the remaining bytes in the packet or the value of the
 * 'Y' parameter" into Tx Buffer k, gives it to the MCAN (TXBAR), waits
 * for "the corresponding MCAN TX event", then refills it with the next
 * fragment, skipping the 8-byte header ("leaving the original contents
 * from the initial fragment copy in place"). The EOP "Closes current
 * MCAN packet" (Table 10-154). PAUSE stops before the next fragment,
 * FLUSH discards and runs free, a teardown from the tchan completes once
 * the held packet is written, a disable drops it and the PDMA owns the
 * buffer again.
 * HW-VERIFY(dma): an MCAN Tx event that comes while the PDMA owns its Tx buffer (nothing handed to the MCAN) stays counted and is taken by the next hand-over, which then does not wait; after a disable or a FLUSH the PDMA owns the buffer again; TI: 10.3.1.2.3.1.2 "the PDMA will start out owning the TX buffer space (instead of waiting for an initial DMA event from the MCAN)", silent on events counted while it owns it and on ownership after a disable; check: PDMA_MCAN Tx thread 0xc70a enabled and paused, MCAN0 sends a frame from Tx Buffer 0 by a CPU TXBAR write: DEBUG_2 EVENTCNT (word 0x403 bits 19:16) reads 1, then unpause and queue a 2-fragment packet: the second fragment is written without a further transmission
 */
static void pdma_mcan_tx(TIK3PdmaState *s, uint32_t j)
{
    TIK3PdmaThread *t = &s->dst[j];
    uint32_t thread = s->dst_first + j;
    uint32_t idx = pdma_mcan_index(s, thread);
    uint32_t k = idx - pdma_mcan_first(s, idx);
    uint64_t addr = pdma_fifo(s, thread);

    if (!pdma_global_en(s, t, thread) ||
        !(t->rt_enable & TI_K3_PDMA_RT_ENABLE_ENABLE)) {
        if (t->hold_len || t->tx_refused || t->mcan_given) {
            pdma_drop_held(s, t, thread);
        }
        t->evcnt = 0;
        t->mcan_ev_new = 0;
        return;
    }
    if (!t->paired) {
        return;                 /* the events stay counted */
    }
    if (t->rt_enable & TI_K3_PDMA_RT_ENABLE_FLUSH) {
        pdma_drop_held(s, t, thread);
        t->evcnt = 0;
        t->mcan_ev_new = 0;
    }
    for (;;) {
        uint32_t hdr, room, avail, n;

        if (t->mcan_given) {
            if (!t->evcnt) {
                break;
            }
            t->evcnt--;
            t->mcan_given = false;      /* the buffer is the PDMA's again */
        }
        if (t->hold_eop && t->mcan_off >= t->hold_len) {
            /* the packet is out */
            t->hold_len = 0;
            t->mcan_off = 0;
            t->hold_eop = false;
            t->hold_eol = false;
            if (t->tx_refused) {
                t->tx_refused = false;
                ti_k3_udmap_psil_kick(pdma_u(s, thread), thread);
            }
            continue;
        }
        if ((t->rt_enable & TI_K3_PDMA_RT_ENABLE_FLUSH) ||
            pdma_halted(s, t)) {
            break;
        }
        hdr = t->mcan_off ? PDMA_MCAN_HDR : 0;
        room = pdma_mcan_y(t) - hdr;
        avail = t->hold_len - t->mcan_off;
        if (!avail || (avail < room && !t->hold_eop)) {
            break;              /* the fragment waits for the tchan */
        }
        n = MIN(avail, room);
        pdma_mcan_access(s, thread, addr + hdr, t->hold + t->mcan_off, n,
                         true);
        trace_ti_k3_pdma_mcan_tx(thread, k, n, t->mcan_off);
        t->mcan_off += n;
        t->byte_count += n;
        t->mcan_given = true;
        pdma_mcan_ack(s, thread, k);
        if (t->hold_eop && t->mcan_off >= t->hold_len) {
            t->hold_len = 0;
            t->mcan_off = 0;
            t->hold_eop = false;
            t->hold_eol = false;
            if (t->tx_refused) {
                t->tx_refused = false;
                ti_k3_udmap_psil_kick(pdma_u(s, thread), thread);
            }
        }
        /*
         * One fragment per run: a TX event the TXBAR write brought at
         * once (an instant bus) is counted a round later
         * (pdma_mcan_ev_bh()), after the Rx channels, of this PDMA or
         * another, have served what that frame brought them.
         */
        qemu_bh_schedule(s->bh);
        break;
    }
    if (t->tdown_pending && !t->hold_len) {
        trace_ti_k3_pdma_teardown(thread);
        t->tdown_pending = false;
        t->evcnt = 0;
        t->rt_enable &= ~TI_K3_PDMA_RT_ENABLE_ENABLE;
        t->rt_enable |= TI_K3_PDMA_RT_ENABLE_TDOWN;
    }
}

/*
 * The source threads share the Rx PSI-L interface "by a round-robin
 * arbitration method" (TRM 10.3.1.2.1.4): a pass serves each thread with
 * work one FIFO operation (one X-Y burst, or one MCAN buffer), starting
 * after the thread served last, until nothing is left or the run's budget
 * is spent; the next run goes on from there. A thread whose level request
 * stays high (MCU_PDMA3's ADC1 FIFOs) never keeps the others waiting.
 * HW-VERIFY(dma): the round-robin grant is one FIFO operation (Y elements of X bytes) per thread per turn; TI: TRM 10.3.1.2.1.4 says only that all threads share the Rx PSI-L interface by round-robin arbitration, not its granularity; check: MCU_PDMA3 channels 2 and 3 (ADC1 FIFO0/FIFO1, level) both running into TR-mode rchans with Y 1: their rchans' BCNT grow in step, 4 bytes each per turn
 */
static void ti_k3_pdma_bh(void *opaque)
{
    TIK3PdmaState *s = opaque;
    unsigned bursts = 0, writes = PDMA_TX_WRITES_PER_RUN;
    bool more = true;

    for (uint32_t i = 0; i < s->src_count; i++) {
        TIK3PdmaThread *t = &s->src[i];
        uint32_t thread = s->src_first + i;

        if (t->tdown_pending) {
            /* asked through the configuration proxy, not by the rchan */
            pdma_src_teardown_done(s, t, thread,
                                   pdma_has_path(s, thread) && t->paired);
        }
        if (t->hold_wait) {
            t->hold_wait = false;
            pdma_src_flush(s, t, thread);
        }
    }
    while (more && bursts < PDMA_BURSTS_PER_RUN) {
        uint32_t start = s->rr_next;

        more = false;
        for (uint32_t k = 0; k < s->src_count &&
             bursts < PDMA_BURSTS_PER_RUN; k++) {
            uint32_t i = (start + k) % s->src_count;
            uint32_t thread = s->src_first + i;

            if (pdma_is_mcan(s, thread)) {
                if (!pdma_mcan_rx(s, i)) {
                    continue;
                }
            } else {
                /* pdma_burst checks pending, hold and the event count */
                if (!pdma_burst(s, i)) {
                    continue;
                }
            }
            bursts++;
            more = true;
            s->rr_next = (i + 1) % s->src_count;
        }
    }
    for (uint32_t j = 0; j < s->dst_count; j++) {
        if (pdma_is_mcan(s, s->dst_first + j)) {
            if (pdma_has_path(s, s->dst_first + j)) {
                pdma_mcan_tx(s, j);
            }
        } else {
            pdma_tx_service(s, j, &writes);
        }
    }
    if (bursts == PDMA_BURSTS_PER_RUN || !writes) {
        qemu_bh_schedule(s->bh);
    }
}

/*
 * A DMA request input: its level is kept; on an edge-triggered channel a
 * rising edge counts one request while the channel is enabled (TRM
 * 10.3.1.2.3.2, Table 10-206 ENABLE: a disabled channel "ignores all
 * future DMA events"). The edge is counted here, at the input, not in the
 * bottom half: a pulse (McSPI, MCAN), or a drop and re-raise in one
 * register access (UART, McSPI), that is over before the bottom half runs
 * is still one request (qtest ti-k3-pdma/rx-pulse).
 */
static void pdma_req_in(TIK3PdmaState *s, TIK3PdmaThread *t,
                        uint32_t thread, int level)
{
    bool rise = level && !t->req;

    t->req = level;
    if (rise && pdma_is_edge(s, thread) && pdma_global_en(s, t, thread) &&
        (t->rt_enable & TI_K3_PDMA_RT_ENABLE_ENABLE) &&
        t->evcnt < PDMA_EVCNT_MAX) {
        t->evcnt++;
        trace_ti_k3_pdma_event(thread, t->evcnt);
    }
    if (level) {
        qemu_bh_schedule(s->bh);
    }
}

/* "dma-req" n: source thread n's peripheral DMA request */
static void ti_k3_pdma_req(void *opaque, int n, int level)
{
    TIK3PdmaState *s = opaque;

    if (pdma_is_mcan(s, s->src_first + n)) {
        pdma_fe_in(s, n, level);
        return;
    }
    pdma_req_in(s, &s->src[n], s->src_first + n, level);
}

/* "dma-req-tx" n: destination thread n's peripheral DMA request */
static void ti_k3_pdma_req_tx(void *opaque, int n, int level)
{
    TIK3PdmaState *s = opaque;
    TIK3PdmaThread *t = &s->dst[n];
    uint32_t thread = s->dst_first + n;

    if (pdma_is_mcan(s, thread)) {
        bool rise = level && !t->req;

        t->req = level;
        if (rise && pdma_global_en(s, t, thread) &&
            (t->rt_enable & TI_K3_PDMA_RT_ENABLE_ENABLE) &&
            t->evcnt + t->mcan_ev_new < PDMA_EVCNT_MAX) {
            t->mcan_ev_new++;
            qemu_bh_schedule(s->mcan_ev_bh);
        }
        return;
    }
    pdma_req_in(s, t, thread, level);
}

/*
 * The MCAN TX events that came in are counted (and the Tx channels run),
 * one bottom-half round after they came. With an instant CAN bus
 * (m_can timing=instant) the TXBAR write of a fragment brings, before it
 * returns, both the receiving MCAN's filter event (which schedules the
 * receiving PDMA's bottom half) and the sender's TX event. Taken at once,
 * the sender's next fragment and TXBAR could come before the receiving
 * PDMA, another device with a bottom half of its own (MCU_MCAN0 on
 * MCU_PDMA0 to MCU_MCAN1 on MCU_PDMA2), copied its Rx buffer and cleared
 * NDAT: the next frame would find that Rx buffer locked and be lost. A
 * bottom half scheduled while bottom halves run runs in the next round,
 * so counting here lets every bottom half the frame scheduled run first,
 * as on silicon the next frame's transmission time does.
 */
static void pdma_mcan_ev_bh(void *opaque)
{
    TIK3PdmaState *s = opaque;

    for (uint32_t j = 0; j < s->dst_count; j++) {
        TIK3PdmaThread *t = &s->dst[j];

        if (t->mcan_ev_new) {
            t->evcnt = MIN(t->evcnt + t->mcan_ev_new, PDMA_EVCNT_MAX);
            t->mcan_ev_new = 0;
            trace_ti_k3_pdma_event(s->dst_first + j, t->evcnt);
            qemu_bh_schedule(s->bh);
        }
    }
}

static void ti_k3_pdma_space(void *opaque, uint32_t thread)
{
    TIK3PdmaState *s = opaque;

    qemu_bh_schedule(s->bh);
}

/*
 * Data from the paired tchan (TR-mode pieces or packets alike: SOP, EOP,
 * EOL are "Ignored" in X-Y mode, Table 10-154) into the destination
 * channel's FIFO; refused while it is full (the tchan waits for the kick).
 * A disabled channel drops it, still giving the credits back
 * (10.3.1.2.4.3.3).
 */
static bool ti_k3_pdma_receive(void *opaque, uint32_t thread,
                               const TIK3PsilPacket *pkt)
{
    TIK3PdmaState *s = opaque;
    TIK3PdmaThread *t = pdma_thread(s, thread);
    bool en;

    if (!t) {
        return true;
    }
    en = pdma_global_en(s, t, thread) &&
         (t->rt_enable & TI_K3_PDMA_RT_ENABLE_ENABLE);
    if (pkt->teardown) {
        /*
         * The tchan's teardown "will be reflected in the
         * PDMA_PSILCFG_TX_RT_ENABLE[30] TDOWN bit"; once the held data is
         * written "the enable state of the PDMA channel will be cleared
         * ..., but the teardown bit will remain high" (TRM 10.3.1.2.4.6).
         */
        t->rt_enable |= TI_K3_PDMA_RT_ENABLE_TDOWN;
        if (en && pdma_has_path(s, thread)) {
            t->tdown_pending = true;
            qemu_bh_schedule(s->bh);
        } else {
            t->rt_enable &= ~TI_K3_PDMA_RT_ENABLE_ENABLE;
        }
        return true;
    }
    if (!pdma_has_path(s, thread)) {
        qemu_log_mask(LOG_UNIMP, "ti-k3-pdma: thread 0x%04x: data path not "
                      "modelled (MCAN mode), %u bytes dropped\n", thread,
                      pkt->len);
        return true;
    }
    if (!en || (t->rt_enable & TI_K3_PDMA_RT_ENABLE_FLUSH)) {
        return true;
    }
    if (pdma_is_mcan(s, thread)) {
        /*
         * MCAN mode: one packet at a time, written out fragment by
         * fragment as the MCAN gives the Tx buffer back; the next waits
         * (the tchan holds it). TR-mode pieces gather up to their EOP.
         */
        if ((t->hold_len && t->hold_eop) ||
            t->hold_len + pkt->len > PDMA_PKT_MAX) {
            t->tx_refused = true;
            trace_ti_k3_pdma_tx_take(thread, pkt->len, t->hold_len, false);
            return false;
        }
        t->hold = g_realloc(t->hold, t->hold_len + pkt->len);
        memcpy(t->hold + t->hold_len, pkt->data, pkt->len);
        t->hold_len += pkt->len;
        t->hold_eop = pkt->tr_mode ? pkt->eop : true;
        trace_ti_k3_pdma_tx_take(thread, pkt->len, t->hold_len, true);
        qemu_bh_schedule(s->bh);
        return true;
    }
    if (t->hold_len && t->hold_len + pkt->len > PDMA_CHAN_FIFO) {
        t->tx_refused = true;
        trace_ti_k3_pdma_tx_take(thread, pkt->len, t->hold_len, false);
        return false;
    }
    t->hold = g_realloc(t->hold, t->hold_len + pkt->len);
    memcpy(t->hold + t->hold_len, pkt->data, pkt->len);
    t->hold_len += pkt->len;
    trace_ti_k3_pdma_tx_take(thread, pkt->len, t->hold_len, true);
    qemu_bh_schedule(s->bh);
    return true;
}

static void ti_k3_pdma_teardown(void *opaque, uint32_t thread)
{
    TIK3PdmaState *s = opaque;
    TIK3PsilPacket td = { .teardown = true };
    TIK3PdmaThread *t = pdma_thread(s, thread);

    if (t) {
        pdma_src_teardown_done(s, t, thread, true);
    } else {
        ti_k3_udmap_psil_send(pdma_u(s, thread), thread, &td);
    }
}

static void pdma_pair_via(void *opaque, uint32_t thread, bool paired,
                          uint32_t peer, uint8_t via)
{
    TIK3PdmaThread *t = pdma_thread(opaque, thread);

    trace_ti_k3_pdma_pair(thread, paired, peer);
    if (t) {
        if (!paired && t->paired && t->via != via) {
            return;     /* the other UDMAP's unpairing: not ours */
        }
        t->via = via;
        t->paired = paired;
        t->peer = paired ? peer : 0;
        pdma_global_en(opaque, t, thread);
        qemu_bh_schedule(((TIK3PdmaState *)opaque)->bh);
    }
}

static void ti_k3_pdma_pair(void *opaque, uint32_t thread, bool paired,
                            uint32_t peer)
{
    pdma_pair_via(opaque, thread, paired, peer, 0);
}

static void ti_k3_pdma_pair2(void *opaque, uint32_t thread, bool paired,
                             uint32_t peer)
{
    pdma_pair_via(opaque, thread, paired, peer, 1);
}

/* What the channel would do with its peripheral: said once per thread */
static void pdma_unimp_enable(TIK3PdmaState *s, TIK3PdmaThread *t,
                              uint32_t thread)
{
    bool dst = thread & TI_K3_PSIL_DST_THREAD;

    if (t->unimp_logged || pdma_has_path(s, thread)) {
        return;
    }
    t->unimp_logged = true;
    qemu_log_mask(LOG_UNIMP, "ti-k3-pdma: thread 0x%04x: RT_ENABLE.ENABLE "
                  "set, static TR 0x%08x: the %s %s the peripheral %s not "
                  "modelled (no data path)\n", thread, t->static_tr,
                  pdma_is_mcan(s, thread) ? "MCAN mode buffer transfers" :
                  "X-Y FIFO transfers", dst ? "to" : "from",
                  "are");
}

static void pdma_rt_enable_write(TIK3PdmaState *s, TIK3PdmaThread *t,
                                 uint32_t thread, uint32_t val)
{
    bool dst = thread & TI_K3_PSIL_DST_THREAD;
    bool was_en = t->rt_enable & TI_K3_PDMA_RT_ENABLE_ENABLE;

    val &= dst ? RT_ENABLE_DST_MASK : RT_ENABLE_SRC_MASK;
    if (!was_en && (val & TI_K3_PDMA_RT_ENABLE_ENABLE) && !t->global_en) {
        /*
         * ENABLE stays 0 while the peer enable register's global enable
         * is 0 (Tables 10-182, 10-206)
         */
        val &= ~TI_K3_PDMA_RT_ENABLE_ENABLE;
    }
    t->rt_enable = val;
    if (!was_en && (val & TI_K3_PDMA_RT_ENABLE_ENABLE)) {
        pdma_unimp_enable(s, t, thread);
        /*
         * A UART request already high when its channel is enabled is one
         * request: TI's PDK sets the UART's DMA mode 1 (FCR[3], TX FIFO
         * empty, so TX request high) at UART_open, before Udma_chEnable.
         * HW-VERIFY(dma): a UART DMA request that is already asserted when its PDMA channel's RT_ENABLE.ENABLE goes 0->1 counts as one request (the channel's edge detector sees it as it starts); TI: TRM SPRUJ52E Table 10-206 "ENABLE ... clears DMA event counts and ignores all future DMA events" while 0, 10.3.1.2.3.2 a 2-bit counter per event input, how a request held over the enable is taken not said; PDK UART_v1.c l.868-880 sets DMA mode 1 at open and UART_dma.c enables the channel later, which works on the EVM only if it counts; check: MCU_UART0 FCR = 0x0f (DMA mode 1, TX FIFO empty) first, then pair MCU UDMAP tchan with 0xf300, queue 8 bytes, enable the tchan and PEER_RT_EN: the 8 bytes leave the UART without a further FCR write
         */
        pdma_rearm(s, t, thread);
        if (t->evcnt) {
            qemu_bh_schedule(s->bh);
        }
    }
    if (was_en && !(val & TI_K3_PDMA_RT_ENABLE_ENABLE)) {
        /*
         * "When disabled, it discards all held data. It clears DMA event
         * counts" (Table 10-206; the source side taken alike)
         */
        t->evcnt = 0;
        t->mcan_ev_new = 0;
        t->mcan_bufs = 0;
        if (dst) {
            pdma_drop_held(s, t, thread);
            t->tdown_pending = false;
        } else {
            t->y_left = 0;      /* the event in service ends */
        }
    }
    if (dst && (val & TI_K3_PDMA_RT_ENABLE_ENABLE) &&
        (val & TI_K3_PDMA_RT_ENABLE_FLUSH)) {
        /*
         * FLUSH: TX data is dropped rather than sent to the peripheral,
         * running free of DMA requests (Table 10-206), from this write on: the held data goes and a
         * tchan whose data was refused sends again (dropped as it comes),
         * so the teardown behind it reaches the channel. FLUSH is the way
         * out when a teardown hangs on a peripheral that no longer
         * answers (10.3.1.2.4.6); TI Linux udma_stop() sets
         * PEER_RT_EN FLUSH before TX_TEARDOWN for every MEM_TO_DEV channel.
         */
        pdma_drop_held(s, t, thread);
        t->evcnt = 0;
        t->mcan_ev_new = 0;
    }
    if (!(val & TI_K3_PDMA_RT_ENABLE_TDOWN)) {
        t->tdown_pending = false;
        return;
    }
    if (dst && was_en && (val & TI_K3_PDMA_RT_ENABLE_ENABLE) &&
        t->hold_len && !(val & TI_K3_PDMA_RT_ENABLE_FLUSH)) {
        /* data held: the teardown completes once it is written */
        t->tdown_pending = true;
        return;
    }
    if (!dst && pdma_has_path(s, thread) && t->paired && was_en) {
        /*
         * The rchan's PEER_RT_EN write is followed by the UDMAP's
         * teardown request (ops->teardown), which completes it; a write
         * by the configuration proxy is completed from the bottom half.
         */
        t->tdown_pending = true;
        return;
    }
    /*
     * Nothing in flight: the teardown is complete at once.
     * HW-VERIFY(dma): a TDOWN written straight to a destination thread's RT_ENABLE (not propagated from the UDMA channel) tears the idle channel down at once: ENABLE reads 0, TDOWN stays 1; TI: SPRUJ52E Table 10-206 TDOWN is R/W and "should be set in the UDMA-P and it will automatically propagate", 10.3.1.2.4.6 "the enable state ... will be cleared ..., but the teardown bit will remain high"; a direct write is not described; check: PSILCFG proxy 0x31F78000, thread 0xc700: write word 0x2 = 80000000h, word 0x408 = 80000000h, then word 0x408 = C0000000h, read word 0x408 (expected 40000000h)
     */
    t->tdown_pending = false;
    t->hold_len = 0;
    t->n_marks = 0;
    t->y_left = 0;
    t->z_count = 0;
    t->rt_enable &= ~TI_K3_PDMA_RT_ENABLE_ENABLE;
}

/*
 * RT_ENABLE as read: the stored bits and IDLE.
 * HW-VERIFY(dma): RT_ENABLE.IDLE reads 1 only while the thread's global ENABLE (word 0x2) is 1 and the channel is stopped with nothing held (source: PAUSE set or ENABLE clear; destination: ENABLE clear), and 0 after reset; TI: SPRUJ52E Tables 10-182 / 10-206: IDLE says a paused or disabled channel is idle as well, and is set only with PAUSE set or ENABLE clear; reset value 0h though ENABLE resets to 0; check: PSILCFG proxy 0x31F78000, thread 0x4700: read word 0x408 after reset (bit 1), write word 0x2 = 80000000h and read again, write word 0x408 = 80000000h and read, write A0000000h and read
 */
static uint32_t pdma_rt_enable_read(TIK3PdmaThread *t, bool dst)
{
    uint32_t v = t->rt_enable;
    bool en = v & TI_K3_PDMA_RT_ENABLE_ENABLE;
    bool stopped = !en || (!dst && (v & TI_K3_PDMA_RT_ENABLE_PAUSE));

    if (t->global_en && stopped && !t->hold_len && !t->tdown_pending &&
        !t->y_left) {
        v |= TI_K3_PDMA_RT_ENABLE_IDLE;
    }
    return v;
}

/*
 * DEBUG_2 as read.
 * HW-VERIFY(dma): the DEBUG_1/2/3 registers are state: a write does nothing, and with the channel stopped they read 0 except SPACE/XSPACE (1 while the thread is globally enabled and its Rx FIFO is empty); TI: SPRUJ52E Tables 10-170/172/184/194/196 type every field R/W with reset 0h and describe them only as state ("the current Y count", "implementation specific" STATE); check: PSILCFG proxy 0x31F78000, thread 0x4700: write FFFFFFFFh to words 0x402, 0x403, 0x40f and read them back, with word 0x2 = 0 and = 80000000h
 */
static uint32_t pdma_debug2_read(TIK3PdmaState *s, TIK3PdmaThread *t,
                                 uint32_t thread)
{
    bool dst = thread & TI_K3_PSIL_DST_THREAD;
    bool en = t->rt_enable & TI_K3_PDMA_RT_ENABLE_ENABLE;
    uint32_t es = es_of_x[(t->static_tr >> 24) & 7];
    uint32_t v = 0, evc;

    evc = pdma_is_edge(s, thread) ?
          MIN(t->evcnt + t->mcan_ev_new, PDMA_EVCNT_MAX) : (en && t->req);
    if (en && (t->rt_enable & TI_K3_PDMA_RT_ENABLE_PAUSE)) {
        v |= 1U << 29;
    }
    if (dst) {
        /*
         * INEVENT 31, FLUSH 30, PAUSE 29, DATA 28, XDATA 27, EVENTCNT
         * 19:16 (Table 10-196)
         */
        if (t->y_left) {
            v |= 1U << 31;
        }
        if (en && (t->rt_enable & TI_K3_PDMA_RT_ENABLE_FLUSH)) {
            v |= 1U << 30;
        }
        if (t->hold_len) {
            v |= 1U << 28;
        }
        if (es && t->hold_len >= es) {
            v |= 1U << 27;
        }
        return v | (en ? evc : 0) << 16;
    }
    /*
     * Source (Table 10-172): INEVENT 31 "in the middle of processing a
     * FIFO event" while data read from the peripheral is held for the
     * rchan; TDOWN 30, PAUSE 29, SPACE 28 / XSPACE 27, BUFFER 26 "the
     * current RX buffer (0/1) for the current MCAN receive operation",
     * STATE 23:20, EVENTCNT 19:16.
     * HW-VERIFY(dma): a source thread's DEBUG_2 INEVENT reads 1 while data the PDMA read from the peripheral waits for the rchan (no TR descriptor), BUFFER is the Rx buffer (0/1) of the oldest counted MCAN event not yet served (0 with none), and STATE reads 0; TI: Table 10-172 INEVENT "in the middle of processing a FIFO event", BUFFER "the current RX buffer (0/1) for the current MCAN receive operation", STATE "specific to the current implementation" (no codes given); check: MCU_MCAN0 filter SFEC 7 ID 6 to Rx Buffer 1 (code 3), MCU_PDMA0 Rx thread 0x7104 enabled and paused, receive one ID 6 frame: word 0x403 bit 26 (model: 1); UART0 thread 0x4700 X 0 Y 4 with an empty free queue, 8 bytes looped in and one request: word 0x403 bit 31 (model: 1)
     */
    if (t->hold_len || t->y_left) {
        v |= 1U << 31;
    }
    if (t->tdown_pending) {
        v |= 1U << 30;
    }
    /*
     * SPACE: "a non-zero amount of internal FIFO space"; XSPACE: "enough
     * ... to start servicing a peripheral DMA event" (pdma_rx_xspace(); an
     * MCAN mode channel, or no static TR yet: an empty FIFO)
     */
    if (t->global_en && pdma_rx_fill(t) < PDMA_CHAN_FIFO) {
        v |= 1U << 28;
    }
    if (t->global_en &&
        (pdma_is_mcan(s, thread) || !es || !(t->static_tr & 0xfff) ?
         !pdma_rx_fill(t) : pdma_rx_xspace(t, es, t->static_tr & 0xfff))) {
        v |= 1U << 27;
    }
    if (en && pdma_is_mcan(s, thread) && t->evcnt) {
        v |= (t->mcan_bufs & 1U) << 26;
    }
    if (en) {
        v |= evc << 16;
    }
    return v;
}

/*
 * A PSI-L configuration access to one of the threads' registers, from
 * the NAVSS configuration proxy or the paired UDMA channel's PEERn
 * register (ti-k3-psil.h). False: no such register.
 */
static bool ti_k3_pdma_cfg(void *opaque, uint32_t thread, uint32_t addr,
                           bool write, uint32_t *val)
{
    TIK3PdmaState *s = opaque;
    TIK3PdmaThread *t = pdma_thread(s, thread);
    bool dst = thread & TI_K3_PSIL_DST_THREAD;

    if (!t) {
        return false;
    }
    pdma_global_en(s, t, thread);
    trace_ti_k3_pdma_cfg(thread, addr, write, write ? *val : 0);
    switch (addr) {
    case TI_K3_PDMA_CAPABILITIES:
        if (!dst) {
            return false;
        }
        /*
         * HW-VERIFY(dma): a PDMA destination thread's CAPABILITIES reads 02000007h (LOCAL_CREDIT_CNT 7); TI: SPRUJ52E Table 10-190 gives LOCAL_CREDIT_CNT reset 7h, Figure 10-43 "R-8h", and 10.3.1.1.1 an "8x128-bit word deep data FIFO for each destination channel"; check: PSILCFG proxy 0x31F78000 read of word 0x40 of thread 0xc700 (CMDB 0x104 = F0000040h, CMDA 0x100 = C000C700h, RDATA 0x140)
         */
        if (!write) {
            *val = 0x02000007;
        }
        return true;
    case TI_K3_PDMA_STATIC_TR:
        if (write) {
            t->static_tr = *val & STATIC_TR_MASK;
        } else {
            *val = t->static_tr;
        }
        break;
    case TI_K3_PDMA_STATIC_TR_Z:
        if (dst) {
            return false;       /* Table 10-186 has no 401h */
        }
        if (write) {
            t->static_tr_z = *val & STATIC_TR_Z_MASK;
        } else {
            *val = t->static_tr_z;
        }
        break;
    case TI_K3_PDMA_DEBUG_1:
        if (!write && pdma_is_mcan(s, thread)) {
            /*
             * MCAN mode: Y "the next write offset to use when writing to
             * the CAN TX buffer" / "the read offset to use when read to
             * the CAN RX buffer", Z (Rx) "the zero based index of the
             * buffer currently being read, or the number of previously
             * completed buffers" (Tables 10-170, 10-194): the header's 8
             * bytes skipped past a packet's first buffer.
             */
            *val = dst ? (t->mcan_off ? PDMA_MCAN_HDR : 0) :
                   ((t->z_count & 0xffff) << 16) |
                   (t->z_count ? PDMA_MCAN_HDR : 0);
        } else if (!write) {
            /* Y: the elements of the event in service left (both ways) */
            *val = (t->y_left & 0xffff) |
                   (dst ? 0 : (t->z_count & 0xffff) << 16);
        }
        return true;
    case TI_K3_PDMA_DEBUG_2:
        if (!write) {
            *val = pdma_debug2_read(s, t, thread);
        }
        return true;
    case TI_K3_PDMA_DEBUG_3:
        if (dst) {
            return false;       /* Table 10-186 has no 40Fh */
        }
        if (!write) {
            *val = t->z_count;
        }
        return true;
    case TI_K3_PDMA_BYTE_COUNT:
        if (write) {
            t->byte_count -= *val;      /* "write-to-decrement" */
        } else {
            *val = t->byte_count;
        }
        return true;
    case TI_K3_PDMA_AASRC_FIFO_CONFIG:
        if (write) {
            t->fifo_config = *val & FIFO_CONFIG_MASK;
        } else {
            *val = t->fifo_config;
        }
        return true;
    case TI_K3_PDMA_AASRC_ORDER_TABLE0:
    case TI_K3_PDMA_AASRC_ORDER_TABLE1:
        if (write) {
            t->order_table[addr - TI_K3_PDMA_AASRC_ORDER_TABLE0] = *val;
        } else {
            *val = t->order_table[addr - TI_K3_PDMA_AASRC_ORDER_TABLE0];
        }
        return true;
    case TI_K3_PDMA_RT_ENABLE:
        if (write) {
            pdma_rt_enable_write(s, t, thread, *val);
        } else {
            *val = pdma_rt_enable_read(t, dst);
        }
        break;
    case 0x2:
        /* the UDMAP's own; a write passed here is its notice (seen above) */
        return false;
    default:
        return false;
    }
    if (write && pdma_has_path(s, thread)) {
        /* enabled, unpaused, a new static TR, a teardown: look again */
        qemu_bh_schedule(s->bh);
    }
    return true;
}

static const TIK3PsilEndpointOps ti_k3_pdma_ops = {
    .receive = ti_k3_pdma_receive,
    .teardown = ti_k3_pdma_teardown,
    .space = ti_k3_pdma_space,
    .pair = ti_k3_pdma_pair,
    .cfg = ti_k3_pdma_cfg,
    /* PEER_THREAD_ID, PEER_CREDIT, ENABLE are the PDMA's (10.3.1.3.1) */
    .own_thread_regs = true,
};

/*
 * The same, registered with "udmap2": a pairing from it is noted. Its
 * copy of the generic registers is the PDMA's too and resets with the
 * PDMA (ti_k3_pdma_reset_hold()), not with the second UDMAP.
 */
static const TIK3PsilEndpointOps ti_k3_pdma_ops2 = {
    .receive = ti_k3_pdma_receive,
    .teardown = ti_k3_pdma_teardown,
    .space = ti_k3_pdma_space,
    .pair = ti_k3_pdma_pair2,
    .cfg = ti_k3_pdma_cfg,
    .own_thread_regs = true,
};

/*
 * Register threads @first .. + @count with the UDMAP: runs of X-Y
 * channels with the data path (RM_PSIL_PAIR is ACKed), runs of MCAN mode
 * channels (no data path modelled) and every thread of a cfg-only PDMA
 * for configuration only (RM_PSIL_PAIR keeps its NAK).
 */
static bool pdma_register(TIK3PdmaState *s, uint32_t first, uint32_t count)
{
    uint32_t k = 0;

    while (k < count) {
        bool path = pdma_has_path(s, first + k);
        uint32_t n = 1;

        while (k + n < count && pdma_has_path(s, first + k + n) == path) {
            n++;
        }
        if (!(path ? ti_k3_udmap_psil_register :
              ti_k3_udmap_psil_register_cfg_only)(s->udmap, first + k, n,
                                                  &ti_k3_pdma_ops, s)) {
            return false;
        }
        if (s->udmap2 &&
            !(path ? ti_k3_udmap_psil_register :
              ti_k3_udmap_psil_register_cfg_only)(s->udmap2, first + k, n,
                                                  &ti_k3_pdma_ops2, s)) {
            return false;
        }
        k += n;
    }
    return true;
}

/* The emulation control input; on a resume the channels go on. */
static void ti_k3_pdma_emususp(void *opaque, int n, int level)
{
    TIK3PdmaState *s = TI_K3_PDMA(opaque);

    s->emususp = level != 0;
    if (!s->emususp) {
        qemu_bh_schedule(s->bh);
    }
}

static void ti_k3_pdma_realize(DeviceState *dev, Error **errp)
{
    TIK3PdmaState *s = TI_K3_PDMA(dev);

    if (!s->udmap) {
        error_setg(errp, "ti-k3-pdma: 'udmap' link not set");
        return;
    }
    if (s->src_count > TI_K3_PDMA_MAX_THREADS ||
        s->dst_count > TI_K3_PDMA_MAX_THREADS ||
        (!s->src_count && !s->dst_count)) {
        error_setg(errp, "ti-k3-pdma: 1 to %u threads, at most %u per "
                   "direction", 2 * TI_K3_PDMA_MAX_THREADS,
                   TI_K3_PDMA_MAX_THREADS);
        return;
    }
    if ((s->src_count && (s->src_first & TI_K3_PSIL_DST_THREAD)) ||
        (s->dst_count && !(s->dst_first & TI_K3_PSIL_DST_THREAD))) {
        error_setg(errp, "ti-k3-pdma: src-first must be a source thread, "
                   "dst-first a destination thread (bit 15)");
        return;
    }
    if ((s->src_count && !pdma_register(s, s->src_first, s->src_count)) ||
        (s->dst_count && !pdma_register(s, s->dst_first, s->dst_count))) {
        error_setg(errp, "ti-k3-pdma: the UDMAP refused threads 0x%04x+%u / "
                   "0x%04x+%u", s->src_first, s->src_count, s->dst_first,
                   s->dst_count);
        return;
    }
    s->bh = qemu_bh_new_guarded(ti_k3_pdma_bh, s, &dev->mem_reentrancy_guard);
    s->mcan_ev_bh = qemu_bh_new_guarded(pdma_mcan_ev_bh, s,
                                        &dev->mem_reentrancy_guard);
    /*
     * Not on a bus: the device takes the system reset by itself; a
     * MAIN-domain reset takes the MAIN PDMAs (hw/arm/ti-j784s4.c). Its
     * threads' generic registers, kept in each UDMAP it is registered
     * with, reset with it and not with a UDMAP (ops.own_thread_regs).
     */
    qemu_register_resettable(OBJECT(dev));
    qdev_init_gpio_in_named(dev, ti_k3_pdma_req, "dma-req", s->src_count);
    qdev_init_gpio_in_named(dev, ti_k3_pdma_req_tx, "dma-req-tx",
                            s->dst_count);
    qdev_init_gpio_in_named(dev, ti_k3_pdma_emususp, "emususp", 1);
}

static void ti_k3_pdma_reset_hold(Object *obj, ResetType type)
{
    TIK3PdmaState *s = TI_K3_PDMA(obj);

    /*
     * PEER_THREAD_ID, PEER_CREDIT, ENABLE: 0h (Tables 10-160/164/188), in
     * the second UDMAP's copy too (a MAIN PDMA's thread paired from the
     * MCU UDMAP is unpaired by a MAIN-domain reset, which leaves the MCU
     * UDMAP); first, so that the unpairing it tells is reset below.
     */
    if (s->udmap2) {
        ti_k3_udmap_psil_reset_threads(s->udmap2, s->src_first,
                                       s->src_count);
        ti_k3_udmap_psil_reset_threads(s->udmap2, s->dst_first,
                                       s->dst_count);
    }
    /* the request levels are the peripherals' and stay */
    for (int i = 0; i < TI_K3_PDMA_MAX_THREADS; i++) {
        s->src[i].paired = s->dst[i].paired = false;
        s->src[i].via = s->dst[i].via = 0;
        s->src[i].peer = s->dst[i].peer = 0;
        s->src[i].global_en = s->dst[i].global_en = false;
        s->src[i].tx_refused = s->dst[i].tx_refused = false;
        pdma_channel_reset(&s->src[i]);
        pdma_channel_reset(&s->dst[i]);
    }
    s->rr_next = 0;
    /* PEER_THREAD_ID, PEER_CREDIT, ENABLE: 0h (Tables 10-160/164/188) */
    ti_k3_udmap_psil_reset_threads(s->udmap, s->src_first, s->src_count);
    ti_k3_udmap_psil_reset_threads(s->udmap, s->dst_first, s->dst_count);
}

static const VMStateDescription vmstate_ti_k3_pdma_thread = {
    .name = "ti-k3-pdma/thread",
    /*
     * 4: hold_eop; 5: the TX and packet data path, edge requests; 6: MCAN
     * mode; 7: via (the pairing UDMAP); 8: mcan_ev_new; 9: hold_eol;
     * 10: the source FIFO's boundaries (marks)
     */
    .version_id = 10,
    .minimum_version_id = 5,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(paired, TIK3PdmaThread),
        VMSTATE_UINT16(peer, TIK3PdmaThread),
        VMSTATE_BOOL_V(req, TIK3PdmaThread, 2),
        VMSTATE_UINT32_V(hold_len, TIK3PdmaThread, 2),
        VMSTATE_VBUFFER_ALLOC_UINT32(hold, TIK3PdmaThread, 2, NULL,
                                     hold_len),
        VMSTATE_UINT32(static_tr, TIK3PdmaThread),
        VMSTATE_UINT32(static_tr_z, TIK3PdmaThread),
        VMSTATE_UINT32(byte_count, TIK3PdmaThread),
        VMSTATE_UINT32(fifo_config, TIK3PdmaThread),
        VMSTATE_UINT32_ARRAY(order_table, TIK3PdmaThread, 2),
        VMSTATE_UINT32(rt_enable, TIK3PdmaThread),
        VMSTATE_UINT32(z_count, TIK3PdmaThread),
        VMSTATE_BOOL(global_en, TIK3PdmaThread),
        VMSTATE_BOOL(tdown_pending, TIK3PdmaThread),
        VMSTATE_BOOL(hold_eop, TIK3PdmaThread),
        VMSTATE_UINT8_V(evcnt, TIK3PdmaThread, 5),
        VMSTATE_BOOL_V(hold_wait, TIK3PdmaThread, 5),
        VMSTATE_UINT32_V(y_left, TIK3PdmaThread, 5),
        VMSTATE_BOOL_V(tx_refused, TIK3PdmaThread, 5),
        VMSTATE_BOOL_V(mcan_given, TIK3PdmaThread, 6),
        VMSTATE_UINT32_V(mcan_off, TIK3PdmaThread, 6),
        VMSTATE_UINT8_V(mcan_bufs, TIK3PdmaThread, 6),
        VMSTATE_UINT8_V(fe_acc, TIK3PdmaThread, 6),
        VMSTATE_UINT8_V(via, TIK3PdmaThread, 7),
        VMSTATE_UINT8_V(mcan_ev_new, TIK3PdmaThread, 8),
        VMSTATE_BOOL_V(hold_eol, TIK3PdmaThread, 9),
        VMSTATE_UINT8_V(n_marks, TIK3PdmaThread, 10),
        VMSTATE_UINT32_ARRAY_V(mark_end, TIK3PdmaThread,
                               TI_K3_PDMA_MAX_MARKS, 10),
        VMSTATE_UINT8_ARRAY_V(mark_flags, TIK3PdmaThread,
                              TI_K3_PDMA_MAX_MARKS, 10),
        VMSTATE_END_OF_LIST()
    },
};

static int ti_k3_pdma_post_load(void *opaque, int version_id)
{
    TIK3PdmaState *s = opaque;

    for (uint32_t i = 0; i < TI_K3_PDMA_MAX_THREADS; i++) {
        TIK3PdmaThread *t = &s->src[i];

        if (t->n_marks > TI_K3_PDMA_MAX_MARKS) {
            return -EINVAL;
        }
        /* before version 10 a source thread's boundary was its hold_eop */
        if (!t->n_marks && (t->hold_eop || t->hold_eol)) {
            pdma_mark(t, t->hold_eop ? TI_K3_PDMA_MARK_EOP :
                         TI_K3_PDMA_MARK_EOL);
        }
        t->hold_eop = false;
        t->hold_eol = false;
    }

    for (uint32_t j = 0; j < TI_K3_PDMA_MAX_THREADS; j++) {
        if (s->dst[j].mcan_ev_new) {
            qemu_bh_schedule(s->mcan_ev_bh);
            break;
        }
    }
    return 0;
}

static bool ti_k3_pdma_emususp_needed(void *opaque)
{
    TIK3PdmaState *s = opaque;

    return s->emususp;
}

static const VMStateDescription vmstate_ti_k3_pdma_emususp = {
    .name = "ti-k3-pdma/emususp",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_k3_pdma_emususp_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(emususp, TIK3PdmaState),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_k3_pdma = {
    .name = "ti-k3-pdma",
    /*
     * 3: 64 threads per direction, the thread registers; 4: hold_eop;
     * 5: the TX and packet data path, edge requests; 6: MCAN mode;
     * 7: the thread's pairing UDMAP; 8: MCAN TX events not yet counted;
     * 9: the Rx arbitration's next source thread
     */
    .version_id = 9,
    .post_load = ti_k3_pdma_post_load,
    .minimum_version_id = 6,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT_ARRAY(src, TIK3PdmaState, TI_K3_PDMA_MAX_THREADS, 7,
                             vmstate_ti_k3_pdma_thread, TIK3PdmaThread),
        VMSTATE_STRUCT_ARRAY(dst, TIK3PdmaState, TI_K3_PDMA_MAX_THREADS, 7,
                             vmstate_ti_k3_pdma_thread, TIK3PdmaThread),
        VMSTATE_UINT32_V(rr_next, TIK3PdmaState, 9),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_k3_pdma_emususp,
        NULL
    }
};

static const Property ti_k3_pdma_properties[] = {
    DEFINE_PROP_LINK("udmap", TIK3PdmaState, udmap, TYPE_TI_K3_UDMAP,
                     TIK3UdmapState *),
    DEFINE_PROP_LINK("udmap2", TIK3PdmaState, udmap2, TYPE_TI_K3_UDMAP,
                     TIK3UdmapState *),
    DEFINE_PROP_UINT32("src-first", TIK3PdmaState, src_first, 0),
    DEFINE_PROP_UINT32("src-count", TIK3PdmaState, src_count, 0),
    DEFINE_PROP_UINT32("dst-first", TIK3PdmaState, dst_first,
                       TI_K3_PSIL_DST_THREAD),
    DEFINE_PROP_UINT32("dst-count", TIK3PdmaState, dst_count, 0),
    DEFINE_PROP_BOOL("cfg-only", TIK3PdmaState, cfg_only, false),
    DEFINE_PROP_UINT64("mcan-mask", TIK3PdmaState, mcan_mask, 0),
    DEFINE_PROP_ARRAY("src-fifo", TIK3PdmaState, num_src_fifo, src_fifo,
                      qdev_prop_uint64, uint64_t),
    DEFINE_PROP_ARRAY("dst-fifo", TIK3PdmaState, num_dst_fifo, dst_fifo,
                      qdev_prop_uint64, uint64_t),
    DEFINE_PROP_ARRAY("src-mcan-ack", TIK3PdmaState, num_src_mcan_ack,
                      src_mcan_ack, qdev_prop_uint64, uint64_t),
    DEFINE_PROP_ARRAY("dst-mcan-ack", TIK3PdmaState, num_dst_mcan_ack,
                      dst_mcan_ack, qdev_prop_uint64, uint64_t),
    DEFINE_PROP_UINT64("src-edge-mask", TIK3PdmaState, src_edge_mask, 0),
    DEFINE_PROP_UINT64("dst-edge-mask", TIK3PdmaState, dst_edge_mask, 0),
    DEFINE_PROP_UINT64("src-rearm-mask", TIK3PdmaState, src_rearm_mask, 0),
    DEFINE_PROP_UINT64("dst-rearm-mask", TIK3PdmaState, dst_rearm_mask, 0),
    DEFINE_PROP_BOOL("fifo-acc32", TIK3PdmaState, fifo_acc32, false),
};

static void ti_k3_pdma_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "TI K3 PDMA (PSI-L endpoint threads)";
    dc->realize = ti_k3_pdma_realize;
    dc->vmsd = &vmstate_ti_k3_pdma;
    rc->phases.hold = ti_k3_pdma_reset_hold;
    device_class_set_props(dc, ti_k3_pdma_properties);
    set_bit(DEVICE_CATEGORY_MISC, dc->categories);
}

static const TypeInfo ti_k3_pdma_info = {
    .name = TYPE_TI_K3_PDMA,
    .parent = TYPE_DEVICE,
    .instance_size = sizeof(TIK3PdmaState),
    .class_init = ti_k3_pdma_class_init,
};

static void ti_k3_pdma_register_types(void)
{
    type_register_static(&ti_k3_pdma_info);
}

type_init(ti_k3_pdma_register_types)
