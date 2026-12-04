/*
 * TI K3 PDMA: a peripheral DMA's PSI-L endpoint threads
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_DMA_TI_K3_PDMA_H
#define HW_DMA_TI_K3_PDMA_H

#include "hw/core/qdev.h"
#include "qemu/main-loop.h"
#include "hw/dma/ti-k3-udmap.h"
#include "qom/object.h"

#define TYPE_TI_K3_PDMA "ti-k3-pdma"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3PdmaState, TI_K3_PDMA)

/*
 * Threads one PDMA takes at most, per direction (PDMA_MCAN has 54, TRM
 * SPRUJ52E 10.3.1.1.1.5).
 */
#define TI_K3_PDMA_MAX_THREADS  64

/*
 * A channel's PSI-L thread registers (TRM 10.3.1.3, Tables 10-158 and
 * 10-186; word addresses), past the generic 0x0-0x2 the UDMAP holds.
 */
#define TI_K3_PDMA_CAPABILITIES         0x40    /* destination threads */
#define TI_K3_PDMA_STATIC_TR            0x400
#define TI_K3_PDMA_STATIC_TR_Z          0x401   /* source threads */
#define TI_K3_PDMA_DEBUG_1              0x402
#define TI_K3_PDMA_DEBUG_2              0x403
#define TI_K3_PDMA_BYTE_COUNT           0x404
#define TI_K3_PDMA_AASRC_FIFO_CONFIG    0x405
#define TI_K3_PDMA_AASRC_ORDER_TABLE0   0x406
#define TI_K3_PDMA_AASRC_ORDER_TABLE1   0x407
#define TI_K3_PDMA_RT_ENABLE            0x408
#define TI_K3_PDMA_DEBUG_3              0x40f   /* source threads */

#define TI_K3_PDMA_RT_ENABLE_ENABLE     (1U << 31)
#define TI_K3_PDMA_RT_ENABLE_TDOWN      (1U << 30)
#define TI_K3_PDMA_RT_ENABLE_PAUSE      (1U << 29)
#define TI_K3_PDMA_RT_ENABLE_FLUSH      (1U << 28)  /* destination threads */
#define TI_K3_PDMA_RT_ENABLE_ERROR      (1U << 2)   /* destination threads */
#define TI_K3_PDMA_RT_ENABLE_IDLE       (1U << 1)
#define TI_K3_PDMA_RT_ENABLE_FREE       (1U << 0)

/*
 * The per-channel data FIFO, "8x128-bit word deep" for each destination
 * and each source channel (TRM 10.3.1.1.1)
 */
#define TI_K3_PDMA_CHAN_FIFO    128
/* boundaries a source thread can hold: one per byte of its FIFO, + 1 */
#define TI_K3_PDMA_MAX_MARKS    (TI_K3_PDMA_CHAN_FIFO + 1)
#define TI_K3_PDMA_MARK_EOP     1
#define TI_K3_PDMA_MARK_EOL     2

typedef struct TIK3PdmaThread {
    bool paired;
    uint16_t peer;              /* the UDMA channel's thread */
    uint8_t via;                /* paired from: 0 "udmap", 1 "udmap2" */
    /* the peripheral's DMA request as last seen (a level) */
    bool req;
    /* edge-triggered channels: requests counted, not yet served (0-3) */
    uint8_t evcnt;
    /*
     * Source threads: bytes read from the peripheral not yet with the
     * rchan: a TR-mode burst's rest (no descriptor), or a packet-mode
     * rchan's open packet. Destination threads: the bytes the tchan
     * sent that are not yet written to the peripheral (the TCP FIFO).
     */
    uint32_t hold_len;
    uint8_t *hold;
    bool hold_eop;              /* the held data closes the packet (Z) */
    bool hold_eol;              /* an EOL follows it (Z with STATIC_TR_Z EOL) */
    /*
     * source threads: the held data waits for the rchan; reads go on
     * only while the Rx channel FIFO (TI_K3_PDMA_CHAN_FIFO bytes) has room
     */
    bool hold_wait;
    /*
     * Source threads: the packet / line boundaries inside the held data,
     * oldest first: mark_end[n] the held bytes up to the boundary,
     * mark_flags[n] TI_K3_PDMA_MARK_EOP or _EOL (TRM Table 10-168: Z FIFO
     * operations end a packet, or a line with STATIC_TR_Z EOL).
     */
    uint8_t n_marks;
    uint32_t mark_end[TI_K3_PDMA_MAX_MARKS];
    uint8_t mark_flags[TI_K3_PDMA_MAX_MARKS];
    /* elements left of the request (DMA event) in service, both ways */
    uint32_t y_left;
    /* destination threads: a tchan's data was refused (FIFO full) */
    bool tx_refused;
    /*
     * MCAN mode (TRM 10.3.1.2.4.4.2, 10.3.1.2.5.3.2). Destination: the Tx
     * buffer was handed to the MCAN (TXBAR written), the PDMA waits for
     * its TX event; mcan_off: the bytes of the held packet written so far.
     * Source: mcan_bufs bit n the Rx buffer (0/1 of the channel's two) of
     * the n-th counted event; fe_acc (on the first channel of an MCAN's
     * three) the filter event pins risen since they were last all low.
     */
    bool mcan_given;
    uint32_t mcan_off;
    uint8_t mcan_bufs;
    uint8_t fe_acc;
    /*
     * MCAN mode destination: TX events come in, not yet counted in
     * evcnt (they are, one bottom-half round later: pdma_mcan_ev_bh())
     */
    uint8_t mcan_ev_new;

    /* the thread's registers */
    uint32_t static_tr;
    uint32_t static_tr_z;
    uint32_t byte_count;
    uint32_t fifo_config;
    uint32_t order_table[2];
    uint32_t rt_enable;         /* ENABLE, TDOWN, PAUSE, FLUSH, FREE */
    uint32_t z_count;           /* FIFO completions of the open packet */
    /* the thread's global enable (word 0x2, the UDMAP's) as last seen */
    bool global_en;
    /*
     * A teardown not yet complete: a source thread's asked by
     * RT_ENABLE.TDOWN; a destination thread's from the tchan, waiting
     * for the held data to reach the peripheral.
     */
    bool tdown_pending;
    /* not migrated: the "no data path" note was logged */
    bool unimp_logged;
} TIK3PdmaThread;

struct TIK3PdmaState {
    DeviceState parent_obj;

    TIK3UdmapState *udmap;
    /* a second UDMAP that can pair the threads (the other NAVSS), or NULL */
    TIK3UdmapState *udmap2;
    uint32_t src_first;
    uint32_t src_count;
    uint32_t dst_first;
    uint32_t dst_count;
    /*
     * "cfg-only": the threads answer PSI-L configuration only (no data
     * path: RM_PSIL_PAIR refuses them, ti_k3_udmap_psil_register_cfg_only())
     */
    bool cfg_only;
    /*
     * "mcan-mask": bit n set: channel n of each direction is MCAN mode,
     * pulse triggered (each rising edge one event, whatever the edge
     * masks say); its "src-fifo" / "dst-fifo" entry is its MCAN buffer
     * address (the Rx channel's first of two), "src-mcan-ack" /
     * "dst-mcan-ack" the MCAN register written to give a buffer back
     * (NDAT1 / TXBAR). An MCAN channel without a buffer address has no
     * data path (as cfg-only).
     */
    uint64_t mcan_mask;
    uint32_t num_src_mcan_ack;
    uint64_t *src_mcan_ack;
    uint32_t num_dst_mcan_ack;
    uint64_t *dst_mcan_ack;
    /* "src-fifo": the peripheral FIFO address of each source thread */
    uint32_t num_src_fifo;
    uint64_t *src_fifo;
    /* "dst-fifo": the peripheral FIFO address of each destination thread */
    uint32_t num_dst_fifo;
    uint64_t *dst_fifo;
    /*
     * "src-edge-mask", "dst-edge-mask": bit n set: channel n's DMA request
     * is edge (or pulse) triggered, each rising edge one request (TRM
     * 10.3.1.2.3.2); clear: a level, served while it stays high
     */
    uint64_t src_edge_mask;
    uint64_t dst_edge_mask;
    /* a request already high at the channel enable counts (pdma_rearm()) */
    uint64_t src_rearm_mask;
    uint64_t dst_rearm_mask;
    /* "fifo-acc32": every FIFO access is 32 bits wide (the ADC's port) */
    bool fifo_acc32;
    bool emususp;               /* emulation control input level */
    QEMUBH *bh;
    uint32_t rr_next;           /* the Rx arbitration's next source thread */
    QEMUBH *mcan_ev_bh;         /* counts the MCAN TX events: mcan_ev_new */

    TIK3PdmaThread src[TI_K3_PDMA_MAX_THREADS];
    TIK3PdmaThread dst[TI_K3_PDMA_MAX_THREADS];
};

/* Whether PSI-L thread @thread of this PDMA is paired (and with which). */
bool ti_k3_pdma_paired(TIK3PdmaState *s, uint32_t thread, uint32_t *peer);

#endif /* HW_DMA_TI_K3_PDMA_H */
