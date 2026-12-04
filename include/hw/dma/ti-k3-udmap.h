/*
 * TI K3 NAVSS unified DMA (UDMAP), as on the J784S4 main NAVSS
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * See hw/dma/ti-k3-udmap.c for the provenance and limits of this model.
 * Register map from TI's J784S4 TRM SPRUJ52E §10.1 and its register sheet
 * (NAVSS0_UDMAP_0): GCFG (REVISION 0x0, PERF_CTRL 0x4, EMU_CTRL 0x8,
 * PSIL_TO 0x10, UTC_CTRL 0x1c, CAP0-3 0x20-0x2c, RFLOWFWOES 0x80,
 * RFLOWFWSTAT 0x88); tchanrt and rchanrt at 0x1000 per channel (CTL 0x0,
 * SWTRIG 0x8, PEER0-15 0x200-0x23c, PCNT 0x400, BCNT 0x408, SBCNT 0x410).
 *
 * Interface:
 *  - properties: "revision", "perf-ctrl", "psil-to", "cap0".."cap3",
 *    "rflowfwoes" (the TRM's resets; CAP2 and CAP3 give the channel and
 *    flow counts), "tisci-dev-id" (319 main, 329 MCU), "navss-dev-id"
 *    (TISCI nav_id of PSI-L pairing: 280 main), "ringacc-dev-id"
 *    (its rings' TISCI device: 315 main, 328 MCU), "psil-base"
 *    (0x1000 main, 0x6000 MCU: the tchans' PSI-L source threads; rchan
 *    destination threads are (psil-base + n) | 0x8000), "tx-ring-base"
 *    (ring of tchan 0; tchan n submits on ring tx-ring-base + n);
 *  - a link "ringacc" (TYPE_TI_K3_RINGACC): its rings carry the
 *    descriptor pointers (include/hw/dma/ti-k3-ringacc.h);
 *  - sysbus MMIO regions: 0 GCFG, 1 rchanrt, 2 tchanrt (Linux's
 *    reg-names "gcfg", "rchanrt", "tchanrt"), 3 tchan, 4 rchan, 5 rflow
 *    (the firmware's configuration regions, views of the TISCI state);
 *  - the calls below, for the DMSC model's RM_UDMAP_* and RM_PSIL_*;
 *  - for peripheral models, the PSI-L endpoint interface of
 *    include/hw/dma/ti-k3-psil.h (packet mode over PSI-L).
 */

#ifndef HW_DMA_TI_K3_UDMAP_H
#define HW_DMA_TI_K3_UDMAP_H

#include "hw/core/sysbus.h"
#include "hw/dma/ti-k3-ringacc.h"
#include "hw/intc/ti-k3-inta.h"
#include "qom/object.h"

#define TYPE_TI_K3_UDMAP "ti-k3-udmap"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3UdmapState, TI_K3_UDMAP)

#include "hw/dma/ti-k3-psil.h"

/* GCFG registers */
#define TI_K3_UDMAP_GCFG_REVISION       0x00
#define TI_K3_UDMAP_GCFG_PERF_CTRL      0x04
#define TI_K3_UDMAP_GCFG_EMU_CTRL       0x08
#define TI_K3_UDMAP_GCFG_PSIL_TO        0x10
#define TI_K3_UDMAP_GCFG_UTC_CTRL       0x1c
#define TI_K3_UDMAP_GCFG_CAP(i)         (0x20 + 4 * (i))
#define TI_K3_UDMAP_GCFG_PERF(i)        (0x40 + 4 * (i))
#define TI_K3_UDMAP_GCFG_PM(i)          (0x60 + 4 * (i))
#define TI_K3_UDMAP_GCFG_DBGADDR        0x78
#define TI_K3_UDMAP_GCFG_DBGDATA        0x7c
#define TI_K3_UDMAP_GCFG_RFLOWFWOES     0x80
#define TI_K3_UDMAP_GCFG_RFLOWFWSTAT    0x88
#define TI_K3_UDMAP_GCFG_SIZE           0x100

/* Channel realtime registers, 0x1000 per channel */
#define TI_K3_UDMAP_RT_STRIDE           0x1000
#define TI_K3_UDMAP_RT_CTL              0x000
#define TI_K3_UDMAP_RT_SWTRIG           0x008
#define TI_K3_UDMAP_RT_STATUS0          0x040
#define TI_K3_UDMAP_RT_STATUS1          0x044
#define TI_K3_UDMAP_RT_STDATA           0x080   /* STDATA_j_k, to 0x1fc */
#define TI_K3_UDMAP_RT_PEER(i)          (0x200 + 4 * (i))
#define TI_K3_UDMAP_RT_PEER_NUM         16
#define TI_K3_UDMAP_RT_PCNT             0x400
#define TI_K3_UDMAP_RT_BCNT             0x408
#define TI_K3_UDMAP_RT_SBCNT            0x410

#define TI_K3_UDMAP_CTL_EN              (1U << 31)
#define TI_K3_UDMAP_CTL_TDOWN           (1U << 30)
#define TI_K3_UDMAP_CTL_PAUSE           (1U << 29)
#define TI_K3_UDMAP_CTL_FTDOWN          (1U << 28)
#define TI_K3_UDMAP_CTL_ERROR           (1U << 0)

/*
 * PEER8: the peer's PSI-L realtime enable (its thread register 0x408),
 * Linux UDMA_CHAN_RT_PEER_RT_EN_REG and UDMA_PEER_RT_EN_* (k3-udma.h).
 */
#define TI_K3_UDMAP_RT_PEER_RT_EN       TI_K3_UDMAP_RT_PEER(8)

/*
 * The firmware's configuration regions (register workbook sheets 208-210,
 * NAVSS_UDMAP_0 TCHAN, RCHAN and RFLOW; strides as TI's U-Boot 11.02.18
 * k3-udma-hwdef.h and the dtb windows: 0x100 per channel, 0x40 per flow).
 */
#define TI_K3_UDMAP_CHCFG_STRIDE        0x100
#define TI_K3_UDMAP_CFG_CFG             0x00    /* TCFG_j / RCFG_j */
#define TI_K3_UDMAP_CFG_TCREDIT         0x04
#define TI_K3_UDMAP_CFG_CQ              0x14    /* TCQ_j / RCQ_j */
#define TI_K3_UDMAP_CFG_OES             0x20    /* TOES_j / ROES_j */
#define TI_K3_UDMAP_CFG_EOES            0x60    /* TEOES_j / REOES_j */
#define TI_K3_UDMAP_CFG_PRI_CTRL        0x64
#define TI_K3_UDMAP_CFG_THREAD          0x68
#define TI_K3_UDMAP_CFG_TFIFO_DEPTH     0x70
#define TI_K3_UDMAP_CFG_ST_SCHED        0x80
#define TI_K3_UDMAP_CFG_RFLOW_RNG       0xf0
#define TI_K3_UDMAP_RFLOW_STRIDE        0x40
#define TI_K3_UDMAP_RFLOW_REGS          8       /* RFA .. RFH */
#define TI_K3_UDMAP_PEER_RT_EN_ENABLE   (1U << 31)
#define TI_K3_UDMAP_PEER_RT_EN_TEARDOWN (1U << 30)

/* TISCI channel types (Linux ti_sci_protocol.h) */
#define TI_K3_UDMAP_CHAN_PKT_PBRR       2
#define TI_K3_UDMAP_CHAN_PKT_PBRR_SB    3
#define TI_K3_UDMAP_CHAN_3RDP_PBRR      10
#define TI_K3_UDMAP_CHAN_3RDP_PBVR      11
#define TI_K3_UDMAP_CHAN_BCOPY_PBRR     12
#define TI_K3_UDMAP_CHAN_BCOPY_PBVR     13

/*
 * valid_params bits of RM_UDMAP_TX_CH_CFG and RX_CH_CFG (Linux
 * include/linux/soc/ti/ti_sci_protocol.h): common, then TX and RX only.
 */
#define TI_K3_UDMAP_CH_PAUSE_ON_ERR     (1U << 0)
#define TI_K3_UDMAP_CH_ATYPE            (1U << 1)
#define TI_K3_UDMAP_CH_CHAN_TYPE        (1U << 2)
#define TI_K3_UDMAP_CH_FETCH_SIZE       (1U << 3)
#define TI_K3_UDMAP_CH_CQ_QNUM          (1U << 4)
#define TI_K3_UDMAP_CH_PRIORITY         (1U << 5)
#define TI_K3_UDMAP_CH_QOS              (1U << 6)
#define TI_K3_UDMAP_CH_ORDER_ID         (1U << 7)
#define TI_K3_UDMAP_CH_SCHED_PRIORITY   (1U << 8)
#define TI_K3_UDMAP_CH_BURST_SIZE       (1U << 14)
#define TI_K3_UDMAP_TX_FILT_EINFO       (1U << 9)
#define TI_K3_UDMAP_TX_FILT_PSWORDS     (1U << 10)
#define TI_K3_UDMAP_TX_SUPR_TDPKT       (1U << 11)
#define TI_K3_UDMAP_TX_CREDIT_COUNT     (1U << 12)
#define TI_K3_UDMAP_TX_FDEPTH           (1U << 13)
#define TI_K3_UDMAP_TX_TDTYPE           (1U << 15)
#define TI_K3_UDMAP_TX_EXT_CH_TYPE      (1U << 16)
#define TI_K3_UDMAP_RX_FLOWID_START     (1U << 9)
#define TI_K3_UDMAP_RX_FLOWID_CNT       (1U << 10)
#define TI_K3_UDMAP_RX_IGNORE_SHORT     (1U << 11)
#define TI_K3_UDMAP_RX_IGNORE_LONG      (1U << 12)

/* TI_K3_PSIL_DST_THREAD and the endpoint interface: hw/dma/ti-k3-psil.h. */

/* Tx scheduling bins (TCHAN_TST_SCHED_j PRIORITY 0-3, 0 high) */
#define TI_K3_UDMAP_SCHED_BINS          4

/*
 * One channel's state: what the firmware configured (RM_UDMAP_TX_CH_CFG
 * or RX_CH_CFG, field for field), the PSI-L peer, the realtime registers
 * and, for a tchan, the engine's progress through the descriptor it holds
 * (block copy: the TR; packet mode: the host packet, held while the peer
 * refuses it).
 */
typedef struct TIK3UdmapChan {
    /* Configuration (firmware) */
    uint8_t pause_on_err;
    uint8_t atype;
    uint8_t chan_type;
    uint8_t priority;
    uint8_t qos;
    uint8_t orderid;
    uint8_t sched_priority;
    uint8_t burst_size;
    uint16_t fetch_size;        /* 32-bit words */
    uint16_t cq;                /* completion ring */
    uint8_t filt_einfo;         /* TX only */
    uint8_t filt_pswords;
    uint8_t supr_tdpkt;
    uint8_t credit_count;
    uint8_t tdtype;
    uint8_t ext_ch_type;
    uint16_t fdepth;
    uint16_t flowid_start;      /* RX only */
    uint16_t flowid_cnt;
    uint8_t ignore_short;
    uint8_t ignore_long;
    /* PSI-L pairing: the peer thread, valid if paired */
    bool paired;
    uint16_t peer_thread;
    /* Realtime registers */
    uint32_t ctl;
    uint32_t swtrig;
    uint32_t peer[TI_K3_UDMAP_RT_PEER_NUM];
    uint32_t pcnt;
    uint32_t bcnt;
    uint32_t sbcnt;
    /* Block-copy engine, tchans only: the descriptor in progress */
    bool busy;
    uint64_t desc;              /* its address */
    uint32_t tr_count;
    uint32_t tr_size;           /* bytes, 16 << RECSIZE */
    uint32_t tr_idx;            /* the TR being executed */
    uint64_t tr_done;           /* bytes of that TR done */
    uint16_t ret_ring;
    /*
     * TR-mode RX (type 10/11 rchan, hw/dma/ti-k3-udmap-engine.c rx_tr()):
     * the descriptor in progress uses @busy .. @ret_ring as above, its
     * reloads left (0x1ff: forever) and reload index here.
     */
    uint16_t tr_reload;
    uint16_t tr_reload_idx;
    /*
     * Packet mode. TX: @blocked, the peer refused the held packet (or the
     * teardown packet), retried on ti_k3_udmap_psil_kick(). RX: @starved,
     * a packet found ring @starved_ring empty with error handling 1;
     * @space_pending, that ring got a push (or the rchan was enabled) and
     * the peer is to be told in the bottom half; @drops, packets dropped
     * for want of a free descriptor with error handling 0.
     */
    bool blocked;
    /*
     * TX_TDTYPE 1 teardown: 1, the teardown packet went to the peer and
     * the channel waits for its completion message; 2, it came.
     */
    uint8_t tdown_peer;
    bool starved;
    bool space_pending;
    uint16_t starved_ring;
    /* PERF_CTRL TIMEOUT_CNT: no retry before this (ns, virtual clock) */
    int64_t starve_until;
    uint32_t drops;
    /*
     * The channel's own (TR) event: the global event RM_IRQ_SET gave it
     * with the UDMAP as source (TI_K3_EVENT_NONE: none).
     */
    uint16_t event;
    /*
     * TEOES_j / REOES_j (the error event, stored: no error event is
     * raised) and THREAD_j as the guest last wrote it (a read gives the
     * peer of a recorded PSI-L pair instead).
     */
    uint16_t err_event;
    uint16_t thread;
    /*
     * The channel's own PSI-L thread registers (configuration space 0x0
     * PEER_THREAD_ID: width 28:24, thread 15:0; 0x1 PEER_CREDIT 7:0; 0x2
     * ENABLE bit 31), written by the configuration proxy or RM_PSIL_PAIR.
     * @paired / @peer_thread above are derived from them (and from the
     * peer's) by the device's relink.
     */
    uint32_t psil_peer;
    uint8_t psil_credit;
    bool psil_en;
    uint32_t psil_rt8;          /* the thread's realtime enable, 0x408 */
    /*
     * TR engine: a pass-by-value TR popped from the ring (@pbv, @pbv_tr);
     * the trigger counters (global 0, global 1, local event; TRM
     * 10.1.2.3.4.4), how many bytes of the current TR the triggers taken
     * so far allow, one per TR trigger 0/1 (@tr_allow) and whether it
     * waits for one (@trig_wait);
     * an error was seen in the current TR (@tr_err: its response status).
     * TR-mode RX: @rx_discard, a long packet's rest is thrown away up to
     * its EOP (TRM 10.1.3.20.2.6); @rx_line_end, the last byte written
     * ended a line of the TR's CSF EOL_ADV level (or the TR) by count, so
     * an EOL that follows ends nothing more and data that follows before
     * an EOL makes the line long (TRM 10.1.3.20.2.4, Table 10-65).
     */
    bool pbv;
    uint8_t pbv_tr[64];
    uint32_t trig_cnt[3];
    uint64_t tr_allow[2];
    bool trig_wait;
    uint8_t tr_err;
    bool rx_discard;
    /*
     * TR-mode RX: the PSI-L drop signal came with a data phase of the
     * packet (TRM 10.2.3.2.5.4.2): its data is thrown away up to its EOP.
     */
    bool rx_drop;
    /*
     * TR-mode RX: a packet has begun (data taken) and its EOP has not
     * come yet; an Rx clock stop request waits for its end.
     */
    bool rx_in_pkt;
    bool rx_line_end;
    /*
     * External UTC channel (echan, TRM 10.1.1.7): @ext marks one (set at
     * reset); @utc_wait, its current TR went to the UTC over PSI-L and
     * the channel waits for the Transfer Response; @utc_resp, it came,
     * with status @utc_status (hw/dma/ti-k3-udmap-engine.c utc_step()).
     */
    bool ext;
    bool utc_wait;
    bool utc_resp;
    uint8_t utc_status;
} TIK3UdmapChan;

/* RM_UDMAP_FLOW_CFG's fields, stored as the firmware would program them. */
typedef struct TIK3UdmapFlow {
    uint32_t valid;             /* every bit ever set by a FLOW_CFG */
    uint8_t einfo_present;
    uint8_t psinfo_present;
    uint8_t error_handling;
    uint8_t desc_type;
    uint16_t sop_offset;
    uint16_t dest_qnum;
    uint8_t src_tag_hi;
    uint8_t src_tag_lo;
    uint8_t dest_tag_hi;
    uint8_t dest_tag_lo;
    uint8_t src_tag_hi_sel;
    uint8_t src_tag_lo_sel;
    uint8_t dest_tag_hi_sel;
    uint8_t dest_tag_lo_sel;
    uint16_t fdq_qnum[4];
    uint8_t ps_location;
    /*
     * RM_UDMAP_FLOW_SIZE_THRESH_CFG's fields (RFLOW_RFC 2:0, RFF, RFG,
     * RFH; sheet 210 l.890-926): thresholds 0-2 in 32-byte units, the
     * SOP free queues for sizes 1-3, and the per-threshold enables.
     */
    uint32_t sz_valid;          /* every bit ever set by a SIZE_THRESH_CFG */
    uint16_t size_thresh[3];
    uint16_t fdq0_sz_qnum[3];   /* rx_fdq0_sz1_qnum .. rx_fdq0_sz3_qnum */
    uint8_t size_thresh_en;
} TIK3UdmapFlow;

/* RM_UDMAP_TX_CH_CFG and RX_CH_CFG as the DMSC passes them on. */
typedef struct TIK3UdmapChCfg {
    uint32_t valid;             /* TI_K3_UDMAP_CH_*, _TX_* or _RX_* */
    uint8_t pause_on_err;
    uint8_t atype;
    uint8_t chan_type;
    uint16_t fetch_size;
    uint16_t cq_qnum;
    uint8_t priority;
    uint8_t qos;
    uint8_t orderid;
    uint8_t sched_priority;
    uint8_t burst_size;
    /* TX */
    uint8_t filt_einfo;
    uint8_t filt_pswords;
    uint8_t supr_tdpkt;
    uint8_t credit_count;
    uint16_t fdepth;
    uint8_t tdtype;
    uint8_t ext_ch_type;
    /* RX */
    uint16_t flowid_start;
    uint16_t flowid_cnt;
    uint8_t ignore_short;
    uint8_t ignore_long;
} TIK3UdmapChCfg;

/*
 * The engine (block copy and packet mode), apart from the device so a unit
 * test can run it against a ring double: hw/dma/ti-k3-udmap-engine.c.
 * Memory goes through @mem_rw (address_space_memory in the device), rings
 * through the ti_k3_ringacc_* calls on @ringacc; @kick asks for
 * ti_k3_udmap_engine_run() to be called soon (the device's bottom half).
 * PSI-L endpoints are reached through @psil_receive (a packet for
 * destination thread @thread; false: not taken now), @psil_teardown (an
 * rchan asks source thread @thread to tear down) and @psil_space (the
 * rchan paired with source thread @thread may take packets again); any of
 * them may be NULL (a packet for a missing receiver is dropped). The
 * device maps them to the registered TIK3PsilEndpointOps. @psil_base is
 * the tchans' first PSI-L thread (rchans: | TI_K3_PSIL_DST_THREAD).
 */
/* A UTC's destination threads, registered by ti_k3_udmap_utc_register() */
#define TI_K3_UDMAP_MAX_UTCS            8
typedef struct TIK3UdmapUtc {
    uint32_t first;
    uint32_t count;
    int (*tr)(void *opaque, uint32_t thread, const uint8_t *tr);
    void *opaque;
} TIK3UdmapUtc;

typedef struct TIK3UdmapEngine {
    uint32_t num_tchans;
    uint32_t num_rchans;
    uint32_t num_rflows;
    /*
     * External UTC channels (CAP2 ECHAN_CNT, 17:9): Tx channel numbers
     * num_tchans .. num_tchans + num_echans - 1 (their TCHAN / TCHANRT
     * registers and Tx rings follow the tchans', as Linux k3-udma.c
     * counts rings: tchan_cnt + echan_cnt + rchan). Their TRs go whole to
     * a UTC over PSI-L (@utc_send: echan index, TR record; returns as a
     * UTC's tr callback, TI_K3_UTC_TR_HELD also when no UTC is there) and
     * complete on ti_k3_udmap_engine_utc_response().
     */
    uint32_t num_echans;
    TIK3UdmapChan *echan;
    int (*utc_send)(void *opaque, uint32_t echan, const uint8_t *tr);
    TIK3UdmapChan *tchan;
    TIK3UdmapChan *rchan;
    TIK3UdmapFlow *rflow;
    uint32_t tx_ring_base;
    TIK3RingaccState *ringacc;
    /*
     * @tr_data: a block-copy TR's source or destination, which may be any
     * bus target (TI's OSPI driver reads the flash's DAC window by UDMA
     * memcpy); every other access (descriptors, TR records and
     * responses, packet buffers) reaches memory only, so a guest pointer
     * into device registers fails as a bus error instead of running their
     * handlers from inside the engine.
     */
    bool (*mem_rw)(void *opaque, uint64_t addr, void *buf, uint64_t len,
                   bool is_write, bool tr_data);
    /* CBA status of mem_rw's last failure (1 addressing, 4 data error) */
    uint8_t mem_cba_status;
    void (*kick)(void *opaque);
    bool (*psil_receive)(void *opaque, uint32_t thread,
                         const TIK3PsilPacket *pkt);
    void (*psil_teardown)(void *opaque, uint32_t thread);
    /* True: the peer on @thread sends a teardown completion message */
    bool (*psil_tdown_ack)(void *opaque, uint32_t thread);
    void (*psil_space)(void *opaque, uint32_t thread);
    /* A channel's TR event (global event @gevt) fires; may be NULL */
    void (*chan_event)(void *opaque, uint32_t gevt);
    /*
     * The Rx flow ID firewall trapped a packet with flow @flow on rchan
     * @ch (TRM 10.1.3.15: RFLOWFWSTAT, RFLOWFWOES); may be NULL.
     */
    void (*flow_fw)(void *opaque, uint32_t flow, uint32_t ch);
    /*
     * The starvation wait of GCFG PERF_CTRL TIMEOUT_CNT: the time now (ns)
     * and a kick at a later time. Both NULL: no wait.
     */
    int64_t (*now_ns)(void *opaque);
    void (*kick_at)(void *opaque, int64_t when_ns);
    uint64_t starve_wait_ns;    /* TIMEOUT_CNT in ns, 0: no wait */
    void *opaque;
    uint32_t psil_base;
    /* Tx round-robin start per scheduling bin (TCHAN_TST_SCHED_j) */
    uint32_t rr[TI_K3_UDMAP_SCHED_BINS];
    /*
     * The clock stop requests (TRM 10.2.3.2.2.6 tcs_clkstop_req, 10.2.3.2.2.7
     * rcs_clkstop_req): Tx stops at the next TR or packet boundary, Rx
     * takes no new packet (ti_k3_udmap_engine_clkstop()).
     */
    bool tx_clkstop;
    bool rx_clkstop;
    /* R5F TCM SoC windows for the erratum i2320 warning (may be none) */
    const uint64_t *tcm_lint;
    uint32_t num_tcm_lint;
} TIK3UdmapEngine;

/* Bytes the engine moves per ti_k3_udmap_engine_run() call at most. */
#define TI_K3_UDMAP_RUN_BUDGET          (1024 * 1024)
/*
 * Budget each descriptor popped costs, whether it runs or is rejected, so a
 * run pops at most TI_K3_UDMAP_RUN_BUDGET / TI_K3_UDMAP_DESC_MIN_COST.
 */
#define TI_K3_UDMAP_DESC_MIN_COST       64

/*
 * Realtime register access for tchan (@tx) or rchan @ch at offset @off.
 * Writes to PCNT, BCNT and SBCNT subtract the value written. False for a
 * channel or offset that has no register (reads give 0, writes nothing).
 */
bool ti_k3_udmap_engine_rt_read(TIK3UdmapEngine *e, bool tx, uint32_t ch,
                                uint32_t off, uint32_t *val);
bool ti_k3_udmap_engine_rt_write(TIK3UdmapEngine *e, bool tx, uint32_t ch,
                                 uint32_t off, uint32_t val);
/* A ring got new elements (the ring accelerator's notify). */
void ti_k3_udmap_engine_ring_notify(TIK3UdmapEngine *e, uint32_t ring);
/*
 * Run enabled block-copy and packet tchans until they are idle, blocked
 * or @budget bytes are moved, after telling starved rchans' peers of new
 * space; true if work remains (call again). Every popped descriptor costs
 * TI_K3_UDMAP_DESC_MIN_COST, a packet its bytes and that cost per buffer.
 */
bool ti_k3_udmap_engine_run(TIK3UdmapEngine *e, uint64_t budget);
/*
 * A packet from PSI-L source thread @src_thread into the rchan paired
 * with it (ti_k3_udmap_psil_send()), and a destination thread's "can take
 * packets again" (ti_k3_udmap_psil_kick()).
 */
TIK3PsilStatus ti_k3_udmap_engine_psil_send(TIK3UdmapEngine *e,
                                            uint32_t src_thread,
                                            const TIK3PsilPacket *pkt);
void ti_k3_udmap_engine_psil_kick(TIK3UdmapEngine *e, uint32_t dst_thread);
void ti_k3_udmap_engine_psil_tdown_done(TIK3UdmapEngine *e,
                                        uint32_t dst_thread);
/*
 * TR-mode data (no packet boundary) from source thread @src_thread into
 * the type 10/11 rchan paired with it: *@taken bytes of @len were written
 * (TI_K3_PSIL_NO_DESC: the rest waits for the endpoint's space call).
 * @eop: the sender closes its packet with this data (a PDMA after Z FIFO
 * operations, TRM Table 10-168); it counts once all @len bytes are taken.
 * @eol: an end of line follows the data (a PDMA with STATIC_TR_Z EOL set);
 * it counts, as @eop, once all @len bytes are taken (TRM 10.1.3.20.2.4).
 * @drop: the source's PSI-L drop signal came with this data phase
 * (TRM 10.2.3.2.5.4.2): the packet is thrown away up to its EOP.
 */
TIK3PsilStatus ti_k3_udmap_engine_psil_send_tr(TIK3UdmapEngine *e,
                                               uint32_t src_thread,
                                               const uint8_t *data,
                                               uint32_t len, uint32_t *taken,
                                               bool eop, bool eol, bool drop);
/*
 * An end of line from source thread @src_thread (a PDMA with STATIC_TR_Z
 * EOL set) to the packet-mode rchan paired with it: TRM Table 10-92 "EOL
 * Asserted Prematurely" on a packet channel, an error: RX_ERROR set,
 * paused under RX_PAUSE_ON_ERR, no data transfer and the data flushed
 * (TI_K3_PSIL_DROPPED: the sender discards its open packet). A paused rchan
 * holds it (TI_K3_PSIL_NO_DESC: again on the endpoint's space call).
 */
TIK3PsilStatus ti_k3_udmap_engine_psil_eol(TIK3UdmapEngine *e,
                                           uint32_t src_thread);
/* A trigger for tchan (@tx) or rchan @ch: 0, 1 global, 2 the local event */
void ti_k3_udmap_engine_trigger(TIK3UdmapEngine *e, bool tx, uint32_t ch,
                                unsigned which);
/*
 * The Tx (@tx) or Rx clock stop request input (TRM 10.2.3.2.2.6/7) set to
 * @req; and whether the acknowledge is up: the request is, and every Tx
 * channel stands at a TR or packet boundary (Rx: no rchan is inside a
 * packet).
 */
void ti_k3_udmap_engine_clkstop(TIK3UdmapEngine *e, bool tx, bool req);
bool ti_k3_udmap_engine_clkstop_ack(TIK3UdmapEngine *e, bool tx);
/* The rchan paired with @src_thread: 1 TR mode, 0 another type, -1 none */
int ti_k3_udmap_engine_psil_peer_mode(TIK3UdmapEngine *e,
                                      uint32_t src_thread);
/* PEER register @idx of the rchan paired with @src_thread; false: none */
bool ti_k3_udmap_engine_psil_peer(TIK3UdmapEngine *e, uint32_t src_thread,
                                  uint32_t idx, uint32_t *val);

/*
 * Buffers per packet: no limit (TRM 10.2.3.1.1 "unlimited" scatter/
 * gather); the per-packet arrays start at this size and double.
 */
#define TI_K3_UDMAP_PKT_BUFS_STEP       64
/* Most bytes in one packet: CPPI5's 22-bit packet length. */
#define TI_K3_UDMAP_PKT_MAX_LEN         ((1U << 22) - 1)
/* Host packet length 3FFFFFh: no truncation, every buffer sent (Table 10-3) */
#define TI_K3_UDMAP_PKT_LEN_ALL         0x3fffff
/* Back to reset: configuration, pairing, realtime state, flows. */
void ti_k3_udmap_engine_reset(TIK3UdmapEngine *e);
/*
 * The UTC's Transfer Response (TRM 10.1.3.21) for external channel
 * @echan's TR in flight: its status byte (TRM 10.1.2.4.1.1: type 3:0,
 * info 7:4; 0 complete).
 */
void ti_k3_udmap_engine_utc_response(TIK3UdmapEngine *e, uint32_t echan,
                                     uint8_t status);
/* The UTC of external channel @echan can take a TR again. */
void ti_k3_udmap_engine_utc_kick(TIK3UdmapEngine *e, uint32_t echan);

/* A peripheral's PSI-L thread range (ti_k3_udmap_psil_register()). */
typedef struct TIK3PsilEndpoint {
    uint32_t first;
    uint32_t count;
    const TIK3PsilEndpointOps *ops;
    void *opaque;
    uint32_t reg_base;          /* its first thread's index in psil_ep_reg */
    bool cfg_only;              /* answers configuration, has no data path */
} TIK3PsilEndpoint;

/* Endpoint threads' generic configuration registers (0x0, 0x1, 0x2). */
#define TI_K3_PSIL_MAX_EP_THREADS       512
typedef struct TIK3PsilThreadRegs {
    uint32_t peer;
    uint8_t credit;
    bool en;
} TIK3PsilThreadRegs;

struct TIK3UdmapState {
    SysBusDevice parent_obj;

    MemoryRegion gcfg_mr;
    MemoryRegion rchanrt_mr;
    MemoryRegion tchanrt_mr;
    MemoryRegion tchan_mr;      /* configuration: TCHAN, RCHAN, RFLOW */
    MemoryRegion rchan_mr;
    MemoryRegion rflow_mr;
    QEMUBH *bh;
    QEMUTimer *starve_timer;    /* the end of a TIMEOUT_CNT wait */
    /*
     * Clock stop handshake: named GPIO "clkstop-req" in, "clkstop-ack"
     * out, line 0 Tx (tcs_clkstop_req/ack), line 1 Rx (rcs_clkstop_*).
     */
    qemu_irq clkstop_ack[2];
    TIK3UdmapEngine eng;
    TIK3IntaState *inta;
    /* the other NAVSS's UDMAP, for PSI-L configuration (set_psil_other) */
    struct TIK3UdmapState *psil_other;
    /* the global event fabric for events the INTA link does not take */
    bool (*etl)(void *opaque, uint32_t gevt);
    void *etl_opaque;

    /* GCFG */
    uint32_t perf_ctrl;
    uint32_t emu_ctrl;
    bool emususp;               /* the "emususp" input's level */
    uint32_t psil_to;
    uint32_t utc_ctrl;
    uint32_t rflowfwoes;
    uint32_t perf[4];           /* PERF0-3: throttling thresholds, stored */
    uint32_t pm[2];             /* PM0-1: clock-gating inhibit, stored */
    uint32_t dbgaddr;
    uint32_t rflowfwstat;
    /* DBGDATA, SWTRIG, STATUS, STDATA read; RCHANRT STDATA write */
    bool unimp_logged[5];

    /* Properties */
    uint32_t revision;
    uint32_t perf_ctrl_reset;
    uint32_t clk_hz;            /* "clock-hz": the UDMAP's clock */
    uint32_t psil_to_reset;
    uint32_t cap[4];
    uint32_t rflowfwoes_reset;
    uint32_t tisci_dev_id;
    uint32_t num_tcm_lint;
    uint64_t *tcm_lint;          /* "tcm-lint": R5F TCM SoC windows */
    uint32_t navss_dev_id;
    uint32_t ringacc_dev_id;
    uint16_t route_id_rd;        /* "route-id-rd": TI Route ID, 0 none */
    uint16_t route_id_wr;
    char *route_name;            /* "route-name": the master's TI name */
    bool mem_err_logged[2];      /* memory-only access refused, by write */
    uint32_t psil_base;
    uint32_t tx_ring_base;
    uint32_t rchanrt_size;
    uint32_t tchanrt_size;
    uint32_t tfifo_depth_reset; /* "tfifo-depth": TFIFO_DEPTH_j's reset */
    uint32_t tchan_size;
    uint32_t rchan_size;
    uint32_t rflow_size;
    uint32_t rchan_oes;         /* "rchan-event-base": rchan n's event index */
    /*
     * The error events' indices (TISCI src_index, PDK sciclient soc/V6
     * TISCI_UDMAP0_TX_EOES / RX_EOES / RX_FLOW_EOES_IRQ_SRC_IDX_START):
     * "tchan-err-event-base" + n is TEOES_n, "rchan-err-event-base" + n
     * REOES_n, "rflow-fw-event" RFLOWFWOES.
     */
    uint32_t tchan_eoes;
    uint32_t rchan_eoes;
    uint32_t rflowfw_evt;
    TIK3RingaccState *ringacc;

    /* PSI-L endpoints, registered at realize (not migrated) */
    TIK3PsilEndpoint psil_ep[TI_K3_PSIL_MAX_ENDPOINTS];
    uint32_t num_psil_ep;
    uint32_t num_psil_ep_threads;
    /* UTCs that take external channels' TRs (ti_k3_udmap_utc_register()) */
    TIK3UdmapUtc utc[TI_K3_UDMAP_MAX_UTCS];
    uint32_t num_utc;
    /* migrated: indexed in registration order, which is fixed per machine */
    TIK3PsilThreadRegs psil_ep_reg[TI_K3_PSIL_MAX_EP_THREADS];
};

/*
 * For the DMSC model: apply RM_UDMAP_TX_CH_CFG / RX_CH_CFG to channel
 * @index (only the fields @cfg->valid names change), store
 * RM_UDMAP_FLOW_CFG for flow @index (@valid: its valid_params), and pair
 * or unpair PSI-L threads. False, with nothing changed, if the index is
 * out of range, the channel type is not one of TI_K3_UDMAP_CHAN_*, or the
 * threads are not a pair this UDMAP takes (pair: a tchan's source thread
 * with an rchan's destination thread or a registered endpoint's
 * destination thread, or a registered endpoint's source thread with an
 * rchan's, each thread with one peer; unpair: a pair made before).
 */
bool ti_k3_udmap_tx_ch_cfg(TIK3UdmapState *s, uint32_t index,
                           const TIK3UdmapChCfg *cfg);
bool ti_k3_udmap_rx_ch_cfg(TIK3UdmapState *s, uint32_t index,
                           const TIK3UdmapChCfg *cfg);
bool ti_k3_udmap_flow_cfg(TIK3UdmapState *s, uint32_t index, uint32_t valid,
                          const TIK3UdmapFlow *flow);
/*
 * RM_UDMAP_FLOW_SIZE_THRESH_CFG: @valid bits 0-6 (thresholds 0-2, the
 * size 1-3 queues, the enables) take those fields of @flow.
 */
bool ti_k3_udmap_flow_size_thresh_cfg(TIK3UdmapState *s, uint32_t index,
                                      uint32_t valid,
                                      const TIK3UdmapFlow *flow);
/*
 * RM_UDMAP_GCFG_CFG: @valid bits 0-3 write PERF_CTRL, EMU_CTRL, PSIL_TO
 * and RFLOWFWSTAT (the last as the firmware's register write; the model
 * holds no flow firewall status, so it has no effect).
 */
void ti_k3_udmap_gcfg_cfg(TIK3UdmapState *s, uint32_t valid,
                          uint32_t perf_ctrl, uint32_t emu_ctrl,
                          uint32_t psil_to);
bool ti_k3_udmap_psil_pair(TIK3UdmapState *s, uint32_t src_thread,
                           uint32_t dst_thread);
bool ti_k3_udmap_psil_unpair(TIK3UdmapState *s, uint32_t src_thread,
                             uint32_t dst_thread);
/*
 * A PSI-L configuration transaction (TRM 10.2.8.2.2.4) to @thread's
 * register @addr (word address: 0x0 PEER_THREAD_ID, 0x1 PEER_CREDIT, 0x2
 * ENABLE, 0x40 CAPABILITIES, 0x400.. the realtime registers), as the
 * configuration proxy (PSILCFG), the channels' PEERn registers and
 * RM_PSIL_PAIR make them. False: no thread of that number answers (the
 * caller's timeout). The UDMAP's own channel threads and every registered
 * endpoint thread answer.
 */
bool ti_k3_udmap_psil_cfg_read(TIK3UdmapState *s, uint32_t thread,
                               uint32_t addr, uint32_t *val);
bool ti_k3_udmap_psil_cfg_write(TIK3UdmapState *s, uint32_t thread,
                                uint32_t addr, uint32_t val);
/*
 * The same write with byte enables (@mask: 0xff per enabled byte, the
 * proxy's PROXY_BYTEN). A disabled byte keeps what the register holds;
 * in a write-to-decrement register (an endpoint's BYTE_COUNT, word 0x404,
 * TRM 10.3.1.3) it counts as 0.
 */
bool ti_k3_udmap_psil_cfg_write_be(TIK3UdmapState *s, uint32_t thread,
                                   uint32_t addr, uint32_t val,
                                   uint32_t mask);
/*
 * The UDMAP of the other NAVSS: a configuration transaction (the PSILCFG
 * proxy's, a channel's PEERn) to a thread this UDMAP does not hold is
 * passed to it (TRM 5.5.26.2.2: one PSI-L configuration network; the
 * proxy of either NAVSS reaches every thread). Configuration only: data
 * does not cross between the two.
 */
void ti_k3_udmap_set_psil_other(TIK3UdmapState *s, TIK3UdmapState *other);
/*
 * The global event fabric (ETL): @fn gets every event a channel sends
 * (TOES/TEOES/ROES/REOES, RFLOWFWOES) first; false: not the fabric's, the
 * event goes to the "inta" link as a source event.
 */
void ti_k3_udmap_set_etl(TIK3UdmapState *s,
                         bool (*fn)(void *opaque, uint32_t gevt),
                         void *opaque);
/*
 * An inbound trigger event (TRM 10.2.3.2.2.9.2, Table 10-114): @index is
 * the event number inside this UDMAP's trigger range: 2 * n + g is global
 * trigger g of Tx channel n, the Rx channels follow the last Tx channel
 * of CAP2.TCHAN_CNT. False: no channel has that number.
 */
bool ti_k3_udmap_trigger_event(TIK3UdmapState *s, uint32_t index);
/* Thread @thread's ENABLE (configuration register 0x2 bit 31). */
bool ti_k3_udmap_psil_thread_enabled(TIK3UdmapState *s, uint32_t thread);
/* Whether @thread is one of this UDMAP's tchan or rchan PSI-L threads. */
bool ti_k3_udmap_owns_thread(TIK3UdmapState *s, uint32_t thread);
/*
 * The UDMAP holding PSI-L @thread (its channel's or a registered
 * endpoint's): @s, else the other NAVSS's (ti_k3_udmap_set_psil_other()),
 * else NULL. RM_PSIL_PAIR/UNPAIR take threads of either (TRM 5.5.26.2.2).
 */
TIK3UdmapState *ti_k3_udmap_psil_holder(TIK3UdmapState *s, uint32_t thread);

/*
 * The UDMAP as an RM_IRQ_SET event source (TISCI src_id = its TISCI id):
 * event index @index is tchan @index's OES below tchan-err-event-base,
 * tchan (@index - tchan-err-event-base)'s TEOES below rchan-event-base,
 * rchan (@index - rchan-event-base)'s ROES below rchan-err-event-base
 * (Linux's oes.udma_rchan, 0x400 on J7), rchan (@index -
 * rchan-err-event-base)'s REOES below rflow-fw-event, and rflow-fw-event
 * itself the flow ID firewall's RFLOWFWOES (J784S4: 0, 512, 1024, 1152,
 * 1280; PDK sciclient soc/V6 sciclient_fmwMsgParams.h l.360-364).
 * ti_k3_udmap_set_event() sets which global event that register sends
 * (TI_K3_EVENT_NONE: none); false if @index is none of them.
 * ti_k3_udmap_event_chan() tells whether @index is a channel's and which
 * (*@tx, *@ch); ti_k3_udmap_event_is_global() whether it is RFLOWFWOES.
 */
bool ti_k3_udmap_event_is_global(TIK3UdmapState *s, uint32_t index);
bool ti_k3_udmap_event_chan(TIK3UdmapState *s, uint32_t index, bool *tx,
                            uint32_t *ch);
bool ti_k3_udmap_set_event(TIK3UdmapState *s, uint32_t index, uint32_t gevt);
uint32_t ti_k3_udmap_get_event(TIK3UdmapState *s, uint32_t index);

#endif /* HW_DMA_TI_K3_UDMAP_H */
