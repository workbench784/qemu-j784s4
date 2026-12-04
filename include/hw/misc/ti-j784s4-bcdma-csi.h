/*
 * TI J784S4 BCDMA CSI (NAVSS0_BCDMA_0, TISCI device 281): register stub
 *
 * Copyright (c) 2026 the qemu-j784s4 contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_J784S4_BCDMA_CSI_H
#define HW_MISC_TI_J784S4_BCDMA_CSI_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_J784S4_BCDMA_CSI "ti-j784s4-bcdma-csi"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4BcdmaCsiState, TI_J784S4_BCDMA_CSI)

/* GCFG_CAP2 0x802000 (sheet 165 line 47): 0 bchan, 16 tchan, 32 rchan. */
#define TI_BCDMA_CSI_NUM_TCHAN  16
#define TI_BCDMA_CSI_NUM_RCHAN  32
#define TI_BCDMA_CSI_NUM_RINGS  (TI_BCDMA_CSI_NUM_TCHAN + \
                                 TI_BCDMA_CSI_NUM_RCHAN)

/*
 * The BCDMA's unmapped event indices (its event output to the INTA,
 * TI Linux 11.02.18 k3-udma.c:1927-1934, j721s2_bcdma_csi_soc_data,
 * the soc data of the J784S4's "ti,j721s2-dmss-bcdma-csi"): tchan t's
 * data event 0x800 + t and ring event 0xa00 + t, rchan r's 0xe00 + r and
 * 0x1000 + r.  Slots in TIJ784S4BcdmaCsiState.event in that order.
 */
#define TI_BCDMA_CSI_OES_TCHAN_DATA 0x800
#define TI_BCDMA_CSI_OES_TCHAN_RING 0xa00
#define TI_BCDMA_CSI_OES_RCHAN_DATA 0xe00
#define TI_BCDMA_CSI_OES_RCHAN_RING 0x1000
#define TI_BCDMA_CSI_NUM_EVENTS (2 * TI_BCDMA_CSI_NUM_RINGS)

/* PSI-L: the BCDMA's own threads (k3-udma.c:1976, psil_base 0x2000). */
#define TI_BCDMA_CSI_PSIL_BASE  0x2000
#define TI_BCDMA_CSI_PSIL_DST   0x8000
/*
 * The PSI-L threads the BCDMA CSI reaches: the CSI_RX_IF0-2 context
 * source threads 0x4940 + 0x20 n + j (TI k3-psil-j784s4.c:130-225).
 */
#define TI_BCDMA_CSI_PEER_FIRST 0x4940
#define TI_BCDMA_CSI_NUM_PEERS  0x60
/*
 * The PSI-L threads a BCDMA CSI tchan reaches: the CSI_TX_IF0-1
 * destination threads 0xc900-0xc93f (TRM SPRUJ52E 10.2.9.2.4, Table
 * 10-141: CSI_TX_IF0 0x4900, CSI_TX_IF1 0x4920; Table 10-146: TX0_STRM
 * and TX1_STRM, 32 destination threads each, 32K + 18688 to 18751).
 */
#define TI_BCDMA_CSI_TX_PEER_FIRST 0xc900
#define TI_BCDMA_CSI_NUM_TX_PEERS  0x40

/* The MMIO regions in sysbus order (TRM SPRUJ52E 2.1 memory map). */
enum {
    TI_BCDMA_GCFG,      /* 0x311a0000, 256 B */
    TI_BCDMA_TCHAN,     /* 0x35840000, 4 KB */
    TI_BCDMA_RCHAN,     /* 0x35880000, 8 KB */
    TI_BCDMA_RING,      /* 0x35900000, 16 KB */
    TI_BCDMA_TCHANRT,   /* 0x35c00000, 64 KB */
    TI_BCDMA_RCHANRT,   /* 0x35d00000, 128 KB */
    TI_BCDMA_RINGRT,    /* 0x35e00000, 512 KB */
    TI_BCDMA_NUM_REGIONS,
    /*
     * MMIO 7: CRED 0x458e8000, 1 KB (TRM 2.1 l.1053); MMIO 8-13: the
     * ALIAS64K windows of TCHAN .. RINGRT (0x4a58400000 .. 0x4a5e000000,
     * 16 times the base sizes, l.1354-1359), decoded by the device with
     * 16 times the base index stride (a reading, HW-VERIFY in the .c).
     */
    TI_BCDMA_CRED = TI_BCDMA_NUM_REGIONS,
    TI_BCDMA_A64K_FIRST,
    TI_BCDMA_NUM_MMIO = TI_BCDMA_A64K_FIRST + TI_BCDMA_NUM_REGIONS - 1
};

/* CRED: 128 pairs CRED_j, CRED_VIRT_j, 8 bytes apart (1 KB; a reading) */
#define TI_BCDMA_CSI_NUM_CRED   128
/* TCHAN_TST_SCHED_j PRIORITY: 4 scheduling bins */
#define TI_BCDMA_TX_BINS        4

typedef struct TIJ784S4BcdmaCsiState TIJ784S4BcdmaCsiState;

/*
 * A tchan's TR engine state (hw/misc/ti-j784s4-bcdma-csi.c bc_tx_run()):
 * the descriptor it holds (@busy: popped from the forward ring, not yet
 * completed), its TR count, record size, reload count and index, the TR
 * in progress and how many of its bytes went to the peer, the trigger
 * counters (global 0, global 1, local event; TRM 10.1.2.3.4.4) and how
 * far the triggers taken let the TR go, and the TR's first error status.
 */
typedef struct TIBcdmaTxChan {
    bool busy;
    uint64_t desc;
    uint32_t ntr;
    uint32_t recsz;
    uint32_t tr_idx;
    uint32_t tr_reload;
    uint32_t tr_reload_idx;
    uint64_t tr_done;
    uint64_t tr_allow[2];
    uint32_t trig_cnt[3];
    uint8_t tr_err;
} TIBcdmaTxChan;

/*
 * An rchan's TR engine state (hw/misc/ti-j784s4-bcdma-csi.c
 * ti_bcdma_csi_frame()): the descriptor it holds between packets (@busy:
 * read from the forward ring, not yet completed; a TR marked EOP ended a
 * packet before the descriptor's last TR), its TR count, record size,
 * the next TR to run and its reload count and index (TRM Table 10-42),
 * and the trigger events pending (global trigger 0, global 1, local).
 */
typedef struct TIBcdmaRxChan {
    bool busy;
    uint64_t desc;
    uint32_t ntr;
    uint32_t recsz;
    uint32_t tr_idx;
    uint32_t reload;
    uint32_t reload_idx;
    uint32_t trig_cnt[3];
    uint64_t tr_done;
    uint64_t tr_allow[2];
    uint32_t tr_resp;
} TIBcdmaRxChan;

typedef struct TIBcdmaRegion {
    MemoryRegion mr;
    TIJ784S4BcdmaCsiState *s;
    int id;             /* the base region it decodes (an ALIAS64K: its base) */
    uint32_t stride;    /* ALIAS64K: the base index stride, else 0 */
} TIBcdmaRegion;

struct TIJ784S4BcdmaCsiState {
    SysBusDevice parent_obj;

    TIBcdmaRegion region[TI_BCDMA_NUM_MMIO];

    uint32_t gcfg[0x100 / 4];
    uint32_t tcfg[TI_BCDMA_CSI_NUM_TCHAN][0x100 / 4];
    uint32_t rcfg[TI_BCDMA_CSI_NUM_RCHAN][0x100 / 4];
    uint32_t ring[TI_BCDMA_CSI_NUM_RINGS][3];     /* BA_LO, BA_HI, SIZE */
    uint32_t trt[TI_BCDMA_CSI_NUM_TCHAN][0x1000 / 4];
    uint32_t rrt[TI_BCDMA_CSI_NUM_RCHAN][0x1000 / 4];
    uint32_t cred[TI_BCDMA_CSI_NUM_CRED][2];      /* CRED_j, CRED_VIRT_j */
    uint32_t focc[TI_BCDMA_CSI_NUM_RINGS];
    uint32_t rocc[TI_BCDMA_CSI_NUM_RINGS];
    /*
     * The realtime registers 0x400-0x40f of each CSI_RX_IF source thread
     * (TI_BCDMA_CSI_PEER_FIRST + i), reached through RCHANRT_PEER0-15 of
     * the rchan whose RCHAN_THREAD names it (the CSI_RX_IF's own
     * registers, kept here: the only way to them is this proxy).
     */
    uint32_t peer_rt[TI_BCDMA_CSI_NUM_PEERS][16];
    /*
     * The same of each CSI_TX_IF destination thread
     * (TI_BCDMA_CSI_TX_PEER_FIRST + i), reached through TCHANRT_PEER0-15
     * of the tchan whose TCHAN_THREAD names it.
     */
    uint32_t tx_peer_rt[TI_BCDMA_CSI_NUM_TX_PEERS][16];
    /* The tchans' TR engine (bc_tx_run()), run in @tx_bh */
    TIBcdmaTxChan tx[TI_BCDMA_CSI_NUM_TCHAN];
    /* per TST_SCHED bin, the tchan its round robin starts from */
    uint8_t tx_rr[TI_BCDMA_TX_BINS];
    QEMUBH *tx_bh;
    /* The rchans' TR engine (ti_bcdma_csi_frame()) */
    TIBcdmaRxChan rx[TI_BCDMA_CSI_NUM_RCHAN];
    /*
     * Set by the DMSC's TISCI handlers (hw/misc/ti-dmsc-navss.c): the
     * global event of each unmapped event (0xffff: none).
     */
    uint32_t event[TI_BCDMA_CSI_NUM_EVENTS];
    uint8_t ev_level[TI_BCDMA_CSI_NUM_EVENTS];  /* last level sent */
    uint32_t hw_idx[TI_BCDMA_CSI_NUM_RINGS];    /* the DMA's ring index */
    /* QOM link "inta": where the events go (the main INTA, 321). */
    struct TIK3IntaState *inta;
    /* Properties: the TISCI ids (281, its NAVSS 280, its INTA 321). */
    uint32_t tisci_dev_id;
    uint32_t navss_dev_id;
    uint32_t inta_dev_id;
};

/*
 * TISCI RM_RING_CFG of ring @ring (valid_params bits as TISCI's
 * tisci_msg_rm_ring_cfg_req: 0 addr_lo, 1 addr_hi, 2 count, 3 mode,
 * 4 size, 5 order_id, 6 virtid, 7 asel).  False (nothing changed) for a
 * ring past 47, a mode other than ring mode (0) or an element size other
 * than 8 bytes (code 1): RING_SIZE QMODE and RING_ELSIZE are read-only
 * (sheet 165 records 165, 167).
 */
bool ti_bcdma_csi_ring_cfg(TIJ784S4BcdmaCsiState *s, uint32_t ring,
                           uint32_t valid, uint32_t addr_lo,
                           uint32_t addr_hi, uint32_t count, uint8_t mode,
                           uint8_t size, uint8_t asel);

/*
 * TISCI RM_UDMAP_TX_CH_CFG / RX_CH_CFG of channel @ch (valid_params bits
 * as hw/dma/ti-k3-udmap.h's TI_K3_UDMAP_*): pause_on_err, atype,
 * burst_size, RX ignore_long, TX tdtype and supr_tdpkt go to TCFG/RCFG.
 * False (nothing changed) for a channel past the count, an enabled
 * channel, or a chan_type other than 10 (TR, the read-only CHAN_TYPE).
 */
bool ti_bcdma_csi_ch_cfg(TIJ784S4BcdmaCsiState *s, bool rx, uint32_t ch,
                         uint32_t valid, uint8_t pause_on_err,
                         uint8_t atype, uint8_t chan_type,
                         uint8_t burst_size, uint8_t rx_ignore_long,
                         uint8_t tx_tdtype, uint8_t tx_supr_tdpkt);

/*
 * The slot in @event of unmapped event index @index, with its channel
 * (@rx, @ch); -1 if @index is not one of the BCDMA's events.
 */
int ti_bcdma_csi_event_slot(uint32_t index, bool *rx, uint32_t *ch);

/*
 * Trigger event @index (0-95) of the BCDMA's trigger range: global
 * trigger @index & 1 of channel @index >> 1 (Tx 0-15, then Rx); false
 * if there is no such channel.
 */
bool ti_bcdma_csi_trigger_event(TIJ784S4BcdmaCsiState *s, uint32_t index);

/*
 * The DMSC mapped (or, with 0xffff, unmapped) event slot @slot to global
 * event @gevt: a level already high moves with it.
 */
void ti_bcdma_csi_set_event(TIJ784S4BcdmaCsiState *s, int slot,
                            uint32_t gevt);

/* Fills @buf with @n bytes of a frame's packet from its byte @off on */
typedef void TIBcdmaCsiFill(void *opaque, uint8_t *buf, size_t n,
                            uint64_t off);

/*
 * One frame from PSI-L thread @thread into the rchan paired with it, as
 * one PSI-L packet of @lines lines of @line_bytes bytes (an EOL after
 * each line, the EOP after the last), the bytes as @fill(@opaque, ...)
 * gives them (the CSI_RX_IF shim's stored data, csi2rx_fill()): false if
 * no rchan is paired, enabled, peer-enabled and given a descriptor.
 */
bool ti_bcdma_csi_frame(TIJ784S4BcdmaCsiState *s, uint32_t thread,
                        uint32_t lines, uint32_t line_bytes,
                        TIBcdmaCsiFill *fill, void *opaque);

/*
 * PSI-L pair / unpair rchan @ch with source thread @src (its
 * RCHAN_THREAD_j THREAD_ID set to @src / to 0): false if pairing a
 * paired rchan or unpairing one not paired with @src.
 */
bool ti_bcdma_csi_psil(TIJ784S4BcdmaCsiState *s, bool pair, uint32_t ch,
                       uint32_t src);

/*
 * PSI-L pair / unpair tchan @ch with destination thread @dst (its
 * TCHAN_THREAD_j THREAD_ID set to @dst / to 0): false if pairing a
 * paired tchan or unpairing one not paired with @dst.
 */
bool ti_bcdma_csi_psil_tx(TIJ784S4BcdmaCsiState *s, bool pair, uint32_t ch,
                          uint32_t dst);

#endif
