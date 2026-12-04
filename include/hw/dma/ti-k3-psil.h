/*
 * TI K3 PSI-L: the packet streaming interface between a NAVSS UDMAP and
 * the peripherals it serves (CPSW, SA2UL, ...), as a C interface
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * On the hardware a UDMAP tchan streams packets over PSI-L to a peripheral's
 * destination thread, and a peripheral's source thread streams packets to a
 * UDMAP rchan, which places them through an RX flow into free descriptors
 * (TRM SPRUJ52E §10.1.3). Threads are paired by the firmware (TISCI
 * RM_PSIL_PAIR). Thread numbers are PSI-L's own: a destination thread has
 * bit 15 set (TI_K3_PSIL_DST_THREAD), e.g. on the J784S4 the MCU CPSW's
 * TX threads are 0xf000-0xf007 and its RX source thread is 0x7000 (TI's
 * Linux 11.02.18 drivers/dma/ti/k3-psil-j784s4.c).
 *
 * Here a peripheral model registers its thread ranges with the UDMAP that
 * serves it, with callbacks for what the UDMAP sends to it; it sends to the
 * UDMAP with ti_k3_udmap_psil_send(). Everything is synchronous, in the
 * main loop. The packet's buffers are valid only during the call.
 *
 * The UDMAP side is in hw/dma/ti-k3-udmap.c.
 */

#ifndef HW_DMA_TI_K3_PSIL_H
#define HW_DMA_TI_K3_PSIL_H

typedef struct TIK3UdmapState TIK3UdmapState;

/* The PSI-L destination-thread bit (Linux K3_PSIL_DST_THREAD_ID_OFFSET). */
#define TI_K3_PSIL_DST_THREAD           0x8000

/* EPIB, 4 words (CPPI5, TRM §10.1.3.2). */
#define TI_K3_PSIL_EPIB_WORDS           4
/* Protocol-specific data: at most 32 words in a host descriptor (CPPI5). */
#define TI_K3_PSIL_PSDATA_MAX_WORDS     32

/* Flow id "none": the rchan's default flow is used (Linux 0x3FFF on TX). */
#define TI_K3_PSIL_FLOW_NONE            0x3fff

/*
 * One packet on PSI-L. @data/@len is the whole payload, gathered from or
 * to be scattered into the descriptor's buffers by the UDMAP. The tags and
 * the flow id are the host descriptor's (pkt_info1, pkt_info3): on TX the
 * UDMAP passes the descriptor's; on RX the peripheral sets them and the
 * RX flow's tag selectors decide what the descriptor gets.
 *
 * @teardown: not a packet but the PSI-L teardown message (TRM §10.1.3.12):
 * from a tchan it tells the endpoint its stream ends; from an endpoint
 * source thread it answers a teardown the UDMAP asked for (ops->teardown),
 * and the UDMAP then completes the rchan's teardown.
 */
typedef struct TIK3PsilPacket {
    const uint8_t *data;
    uint32_t len;
    bool epib_present;
    uint32_t epib[TI_K3_PSIL_EPIB_WORDS];
    uint8_t psdata_words;
    uint32_t psdata[TI_K3_PSIL_PSDATA_MAX_WORDS];
    uint16_t src_tag;
    uint16_t dst_tag;
    uint16_t flow_id;
    uint8_t pkt_type;
    uint8_t err;
    /*
     * pkt_info1 protocol-specific flags 27:24 and packet ID 23:14 (TRM
     * Table 10-4): a tchan passes the descriptor's, an rchan writes them
     * into the received descriptor ("Rx Overwrite: Yes"); 0 from a
     * peripheral that sets none.
     */
    uint8_t ps_flags;
    uint16_t pkt_id;
    bool teardown;
    /*
     * TR-mode data from a split-TR tchan (channel type 10/11, TRM
     * 10.1.3.8): @data/@len is a piece of the stream, not a packet;
     * @eop: the packet ends with it.
     */
    bool tr_mode;
    bool eop;
    /*
     * @drop: the source asserted the PSI-L drop signal with a data phase
     * of this packet (rstrm_drop, TRM 10.2.3.2.4.1): a packet-mode rchan
     * discards the whole packet and recycles its free descriptors, with
     * no notification to the host.
     */
    bool drop;
} TIK3PsilPacket;

/* What ti_k3_udmap_psil_send() did with a packet. */
typedef enum TIK3PsilStatus {
    TI_K3_PSIL_OK = 0,
    /*
     * The RX flow has no free descriptor (starvation with error handling
     * 1, "wait", TRM §10.1.3.20.2.1): nothing was written; try again after
     * ops->space.
     */
    TI_K3_PSIL_NO_DESC,
    /* The thread is not paired, or its rchan is not enabled: dropped. */
    TI_K3_PSIL_NOT_PAIRED,
    /* Dropped for another reason (no flow, bad descriptor): logged. */
    TI_K3_PSIL_DROPPED,
} TIK3PsilStatus;

typedef struct TIK3PsilEndpointOps {
    /*
     * A packet (or a teardown message) from the tchan paired with
     * destination thread @thread. True if taken; false if the endpoint
     * cannot take it now: the UDMAP keeps it and offers it again after
     * ti_k3_udmap_psil_kick().
     */
    bool (*receive)(void *opaque, uint32_t thread, const TIK3PsilPacket *pkt);
    /*
     * The rchan paired with source thread @thread asks for a teardown
     * (PEER_RT_EN.TEARDOWN): the endpoint stops sending on it and answers
     * with a packet whose @teardown is set, now or later.
     */
    void (*teardown)(void *opaque, uint32_t thread);
    /*
     * The rchan paired with source thread @thread may take packets again
     * (after TI_K3_PSIL_NO_DESC, or on enable). May be NULL.
     */
    void (*space)(void *opaque, uint32_t thread);
    /*
     * @thread was paired with (@paired, peer thread @peer) or unpaired
     * from a UDMAP thread by the firmware. May be NULL.
     */
    void (*pair)(void *opaque, uint32_t thread, bool paired, uint32_t peer);
    /*
     * A PSI-L configuration read or write (@write) of @thread's register
     * @addr (word address, TRM 10.2.8.2.2.4.2). The UDMAP keeps the
     * generic pairing registers itself (0x0 PEER_THREAD_ID, 0x1
     * PEER_CREDIT, 0x2 ENABLE) and asks the endpoint for every other
     * address, 0x40 CAPABILITIES of a destination thread included.
     * False: no such register (reads 0, writes ignored; the thread still
     * answers). May be NULL: only the generic registers exist, a
     * destination thread's capabilities read as width 2, 7 credits.
     */
    bool (*cfg)(void *opaque, uint32_t thread, uint32_t addr, bool write,
                uint32_t *val);
    /*
     * True: the generic registers (0x0-0x2) of the endpoint's threads are
     * its own (a PDMA's, TRM 10.3.1.3.1) and reset with it: the endpoint's
     * reset clears them (ti_k3_udmap_psil_reset_threads()), the UDMAP's
     * reset leaves them (an endpoint of another reset domain keeps its
     * pairing through it). False: the UDMAP's reset clears them.
     */
    bool own_thread_regs;
    /*
     * True: the endpoint answers a teardown packet on destination thread
     * @thread with a completion message of its own, later, by
     * ti_k3_udmap_psil_tdown_done(); a tchan with TX_TDTYPE 1 completes
     * its teardown only then. NULL or false: taking the teardown packet is
     * the message. May be NULL.
     */
    bool (*tdown_ack)(void *opaque, uint32_t thread);
} TIK3PsilEndpointOps;

/* Endpoint ranges a UDMAP takes at most. */
#define TI_K3_PSIL_MAX_ENDPOINTS        64

/*
 * Register threads @first .. @first + @count - 1 (all destination threads
 * or all source threads) as one endpoint's. Done at realize, before the
 * guest runs. False if the range overlaps the UDMAP's own threads or a
 * range registered before, mixes directions, or the table is full.
 * Only registered threads can be paired with RM_PSIL_PAIR.
 */
bool ti_k3_udmap_psil_register(TIK3UdmapState *s, uint32_t first,
                               uint32_t count,
                               const TIK3PsilEndpointOps *ops, void *opaque);
/*
 * The same for threads that only answer PSI-L configuration transactions
 * (a PDMA whose data path is not modelled): RM_PSIL_PAIR still refuses
 * them, so a driver's DMA request fails as before; @ops->cfg serves their
 * registers.
 */
bool ti_k3_udmap_psil_register_cfg_only(TIK3UdmapState *s, uint32_t first,
                                        uint32_t count,
                                        const TIK3PsilEndpointOps *ops,
                                        void *opaque);
/* Whether @thread is in a range registered with this UDMAP. */
bool ti_k3_udmap_psil_is_endpoint(TIK3UdmapState *s, uint32_t thread);
/*
 * An endpoint with @ops->own_thread_regs, from its reset hold: the generic
 * registers of its threads @first .. @first + @count - 1 back to reset
 * (no peer, no credit, disabled), and the UDMAP's derived pairing from
 * them at once (a relink; again at the UDMAP's own reset exit when it is
 * reset with the endpoint: the machine reset, a MAIN-domain reset).
 */
void ti_k3_udmap_psil_reset_threads(TIK3UdmapState *s, uint32_t first,
                                    uint32_t count);
/* Send a packet from endpoint source thread @src_thread. */
TIK3PsilStatus ti_k3_udmap_psil_send(TIK3UdmapState *s, uint32_t src_thread,
                                     const TIK3PsilPacket *pkt);
/*
 * TR-mode data (a PDMA's X-Y bursts) from source thread @src_thread to
 * its TR-mode rchan: *@taken bytes were placed; TI_K3_PSIL_NO_DESC: the
 * rest waits for ops->space (send it again with the same @eop). @eop: the
 * packet ends with this data (the PDMA's close after Z FIFO operations).
 * @eol: an end of line follows the data (STATIC_TR_Z EOL, Table 10-168).
 */
TIK3PsilStatus ti_k3_udmap_psil_send_tr(TIK3UdmapState *s,
                                        uint32_t src_thread,
                                        const uint8_t *data, uint32_t len,
                                        uint32_t *taken, bool eop, bool eol);
/*
 * An end of line from source thread @src_thread to its packet-mode rchan
 * (STATIC_TR_Z EOL, Table 10-168): TRM Table 10-92 "EOL Asserted
 * Prematurely", an error on a packet channel; TI_K3_PSIL_DROPPED: the
 * open packet is flushed; TI_K3_PSIL_NO_DESC: it waits for ops->space.
 */
TIK3PsilStatus ti_k3_udmap_psil_eol(TIK3UdmapState *s, uint32_t src_thread);
/*
 * As ti_k3_udmap_psil_send_tr(), @drop: the source asserts the PSI-L drop
 * signal with this data phase (TRM 10.2.3.2.5.4.2): the rchan throws the
 * packet away up to its EOP and ends its TRs with an aborted response.
 */
TIK3PsilStatus ti_k3_udmap_psil_send_tr_drop(TIK3UdmapState *s,
                                             uint32_t src_thread,
                                             const uint8_t *data,
                                             uint32_t len, uint32_t *taken,
                                             bool eop, bool eol, bool drop);
/*
 * What the rchan paired with source thread @src_thread takes: 1 TR-mode
 * data (a type 10/11 channel, ti_k3_udmap_psil_send_tr()), 0 packets
 * (ti_k3_udmap_psil_send()), -1 no rchan is paired with it.
 */
int ti_k3_udmap_psil_peer_mode(TIK3UdmapState *s, uint32_t src_thread);
/*
 * The PEER register @idx (0-15, PEER0 at RT offset 0x200) of the rchan
 * paired with @src_thread, which the hardware forwards to the endpoint
 * over PSI-L (TRM §10.3.1.2.5.2: the PDMA's static TR and RT_EN).
 */
bool ti_k3_udmap_psil_peer(TIK3UdmapState *s, uint32_t src_thread,
                           uint32_t idx, uint32_t *val);
/* Endpoint destination thread @dst_thread can take packets again. */
void ti_k3_udmap_psil_kick(TIK3UdmapState *s, uint32_t dst_thread);
/* Endpoint destination thread @dst_thread's teardown completion message. */
void ti_k3_udmap_psil_tdown_done(TIK3UdmapState *s, uint32_t dst_thread);

/*
 * A UTC (TRM 10.1.1.8, 10.1.3.21) on PSI-L: its channels' destination
 * threads @first .. @first + @count - 1 take whole TR records (64 bytes)
 * from the UDMAP's external channels (echans): echan k sends to thread
 * (GCFG UTC_CTRL UTC_CHAN_START | TI_K3_PSIL_DST_THREAD) + k. @tr returns
 * TI_K3_UTC_TR_TAKEN if the TR was taken (it is copied; every TR taken is
 * answered, in order per channel, by one ti_k3_udmap_utc_response()
 * naming the same thread), TI_K3_UTC_TR_HELD for not now (the echan holds
 * it until ti_k3_udmap_utc_kick()), or a nonzero response status byte:
 * the TR is refused at submission and that is its immediate Transfer
 * Response (TRM 10.4.3.1.3.2). Done at realize; false if the table is
 * full.
 */
#define TI_K3_UTC_TR_TAKEN      0
#define TI_K3_UTC_TR_HELD       (-1)
bool ti_k3_udmap_utc_register(TIK3UdmapState *s, uint32_t first,
                              uint32_t count,
                              int (*tr)(void *opaque, uint32_t thread,
                                        const uint8_t *tr),
                              void *opaque);
/* The Transfer Response (status byte: type 3:0, info 7:4; 0 complete). */
void ti_k3_udmap_utc_response(TIK3UdmapState *s, uint32_t thread,
                              uint8_t status);
/* UTC thread @thread can take a TR again. */
void ti_k3_udmap_utc_kick(TIK3UdmapState *s, uint32_t thread);

#endif /* HW_DMA_TI_K3_PSIL_H */
