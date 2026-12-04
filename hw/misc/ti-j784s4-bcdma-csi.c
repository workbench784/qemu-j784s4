/*
 * TI J784S4 BCDMA CSI (NAVSS0_BCDMA_0, TISCI device 281): register stub
 *
 * Copyright (c) 2026 the qemu-j784s4 contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A well-made stub with the tchans' TR engine
 * (docs/j784s4/blocks/camera/model.md,
 * "BCDMA CSI"; the Tx side below bc_tx_run()):
 * every register of workbook sheet 164
 * (NAVSS0_BCDMA_0) in the GCFG, TCHAN, RCHAN, RING, TCHANRT, RCHANRT
 * and RINGRT regions with the sheet's reset value and access; the
 * addresses and sizes from TRM SPRUJ52E 2.1 (03-2-memory-maps.md
 * lines 913, 958-963).  Behaviour that answers:
 *  - CTL (TCHANRT/RCHANRT +0x000, sheet lines 171, 248): EN, TDOWN,
 *    PAUSE R/W, FTDOWN writable and read as 0 (erratum i2146), ERROR
 *    and RX_STARVATION read-only (below).  A teardown (TDOWN or FTDOWN
 *    with EN) completes at once on an idle channel (a tchan holding a
 *    descriptor: bc_tx_teardown()): EN clears;
 *    TX_TEARDOWN stays set once the teardown has completed (line 173);
 *    RX_TEARDOWN is set when it completes (line 250); PCNT, BCNT and
 *    SBCNT go back to 0 (TRM 10.1.3.27, 10.1.3.32: the channel's state
 *    and counters return to reset);
 *    the channel's reverse ring gets ROCC.TDOWN_COMPLETE (line 337).
 *  - RCHAN_THREAD_j: the rchan's PSI-L pairing (RM_PSIL_PAIR writes the
 *    CSI_RX_IF source thread, unpair 0): that thread's frames go to the
 *    first rchan naming it.  RCHANRT_PEER0-15: the named thread's
 *    realtime registers 0x400-0x40f (kept per thread); naming no
 *    CSI_RX_IF thread, a PEERn access reads 0 and sets GCFG
 *    PSIL_TO.TOUT.
 *  - TCHAN_THREAD_j: the tchan's PSI-L pairing (RM_PSIL_PAIR writes the
 *    CSI_TX_IF destination thread, unpair 0); the tchan's TRs run while
 *    that thread's PEER8 ENABLE is set (bc_tx_run()).  TCHANRT_PEER0-15:
 *    the named CSI_TX_IF thread's
 *    realtime registers 0x400-0x40f (kept per thread); naming none, as
 *    on the Rx side.
 *  - TCHAN_TST_SCHED_j PRIORITY: the tchan's scheduling bin; the TR
 *    engine serves the bins in strict priority and each bin in round
 *    robin (bc_tx_run()).
 *  - PEER8 (+0x220, PEER_RT_EN in TI Linux k3-udma.h: ENABLE 31,
 *    TEARDOWN 30): ENABLE lets an Rx thread send; TEARDOWN with ENABLE
 *    is the peer's teardown; the model's reading is that the peer
 *    answers at once, so ENABLE and TEARDOWN clear and the channel
 *    tears down as above.
 *  - PCNT, BCNT, SBCNT (R/WTD): a write decrements by the value.
 *  - RINGRT: FDB/RDB ENTRY_CNT (signed, Linux writes -1 to pop) add to
 *    FOCC/ROCC (clamped to 0 and the ring's SIZE); RDB.TDOWN_ACK clears
 *    ROCC.TDOWN_COMPLETE (line 333); a write to RING_BA_LO, RING_BA_HI
 *    or RING_SIZE resets the ring: both occupancies and the pointers
 *    (lines 158, 160, 165: writing any of them resets its ring, the
 *    occupancies cleared and the pointers back at the start; TI Linux k3-ringacc.c k3_ringacc_ring_reset() writes SIZE for it).
 *  - RCHANRT_CTL RX_STARVATION: set when a frame meets an empty ring,
 *    cleared by a positive FDB (TRM 10.1.3.34.1.4); RX_ERROR: set by a
 *    null-icnt0 TR or a TR type above 3 (TRM 10.1.3.29.1, Table 10-97),
 *    which also pause the channel under RCFG RX_PAUSE_ON_ERR; cleared
 *    on re-enable.  The rchans' TR engine (EOL, short and long packets,
 *    RX_IGNORE_LONG): ti_bcdma_csi_frame().
 *    TX_ERROR (set by a failed Tx TR, bc_tx_tr_error()) clears on a
 *    write of 0.
 *  - STATUS0 TRING_PEND/RRING_PEND: the forward ring holds entries.
 *  - PCNT + 1 per descriptor the frame source completes.
 *  - CRED (0x458e8000, 1 KB): CRED_j / CRED_VIRT_j stored with their
 *    masks, not applied to the model's accesses.
 *  - The ALIAS64K windows (MMIO 8-13, decoded here) and, mapped by the
 *    SoC (ti_j784s4_realize_bcdma_csi()), the VIRT_ALIAS_0-15 copies of
 *    the 7 base regions: the same registers.
 * Register tables generated from the register workbook.
 * Not modelled, each logged under -d unimp: data on a CSI_TX_IF link
 * (the Tx TRs' bytes are counted and dropped), Rx TR events, the other
 * STATUS0/STATUS1 bits, the GCFG timeout, emulation,
 * power-management and debug functions, the credentials, the
 * VIRT_ALIAS isolation.  Ring numbering: tchan j is ring
 * j, rchan j ring 16 + j (TI Linux k3-udma.c:615-618, bchan_cnt 0).
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "hw/core/sysbus.h"
#include "migration/vmstate.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/ti-j784s4-bcdma-csi.h"
#include "hw/intc/ti-k3-inta.h"
#include "system/dma.h"
#include "qemu/units.h"
#include "qemu/main-loop.h"
#include "hw/dma/ti-k3-tr.h"

#define NT  TI_BCDMA_CSI_NUM_TCHAN
#define NR  TI_BCDMA_CSI_NUM_RCHAN
#define NRING TI_BCDMA_CSI_NUM_RINGS

typedef struct BcReg {
    uint32_t off, reset, wmask;
    bool log;           /* a write is stored only: log it */
    const char *name;
} BcReg;

/*
 * The register tables (GCFG, TCHAN_*_j, RCHAN_*_j, RING_*_j, CRED), offsets,
 * resets and R/W masks generated from sheet 164 (NAVSS0_BCDMA_0).
 */
#include "ti-j784s4-bcdma-csi-regs.c.inc"

#define GCFG_PSIL_TO    0x010
#define PSIL_TO_TOUT    BIT(31)
#define RCFG_THREAD     0x068   /* RCHAN_THREAD_j, THREAD_ID 15:0 */
#define TCFG_THREAD     0x068   /* TCHAN_THREAD_j, THREAD_ID 15:0 */
#define TCFG_ST_SCHED   0x080   /* TCHAN_TST_SCHED_j, PRIORITY 1:0 */
#define RT_CTL          0x000
#define RT_SWTRIG       0x008
#define RT_STATUS0      0x040
#define RT_STATUS1      0x044
#define RT_STDATA       0x080   /* to 0x0fc */
#define RT_PEER0        0x200   /* PEER0-15 to 0x23c */
#define RT_PEER8        0x220
#define RT_PCNT         0x400
#define RT_BCNT         0x408
#define RT_SBCNT        0x410
#define CTL_EN          BIT(31)
#define CTL_TDOWN       BIT(30)
#define CTL_PAUSE       BIT(29)
#define CTL_FTDOWN      BIT(28)
#define CTL_WMASK       0xf0000000u
#define CTL_RX_STARVATION BIT(1)    /* RCHANRT_CTL, sheet 165 */
#define CTL_ERROR       BIT(0)      /* TX_ERROR / RX_ERROR */
#define STATUS0_RING_PEND BIT(31)   /* TRING_PEND / RRING_PEND */
#define TR_RESP_SUBMISSION_ERR 3    /* ti-cppi5.h, info 0: ICNT0 was 0 */
#define PEER_RT_ENABLE  BIT(31)
#define PEER_RT_TDOWN   BIT(30)
#define STATUS0_BUSY    BIT(25)     /* TCHANRT_STATUS0 BUSY */
#define STATUS1_CHANNEL_BUSY BIT(6) /* TCHANRT_STATUS1 CHANNEL_BUSY */
#define TCFG_PAUSE_ON_ERR BIT(31)   /* TCHAN_TCFG TX_PAUSE_ON_ERR */
#define TCFG_TDTYPE     BIT(9)      /* TCHAN_TCFG TX_TDTYPE */
#define TCFG_NOTDPKT    BIT(8)      /* TCHAN_TCFG TX_NOTDPKT */

#define RINGRT_STEP     0x2000
#define RINGRT_FDB      0x0010
#define RINGRT_FOCC     0x0018
#define RINGRT_RDB      0x1010
#define RINGRT_ROCC     0x1018
#define ROCC_TDOWN_COMPLETE BIT(31)
#define RDB_TDOWN_ACK   BIT(31)

static const BcReg *bc_find(const BcReg *t, size_t n, uint32_t off)
{
    for (size_t i = 0; i < n; i++) {
        if (t[i].off == off) {
            return &t[i];
        }
    }
    return NULL;
}

static const char *const region_name[TI_BCDMA_NUM_MMIO] = {
    "gcfg", "tchan", "rchan", "ring", "tchanrt", "rchanrt", "ringrt", "cred",
    "alias64k-tchan", "alias64k-rchan", "alias64k-ring", "alias64k-tchanrt",
    "alias64k-rchanrt", "alias64k-ringrt",
};

/*
 * The end of a teardown of tchan or rchan @ch: EN clears, RX_TEARDOWN
 * stays on an rchan, the reverse ring gets TDOWN_COMPLETE, and the
 * channel's counters go back to their reset values (TRM 10.1.3.27 and
 * 10.1.3.32, graceful and forced: "channel state and counters are
 * reset", as the UDMAP model's counters_reset()).
 * HW-VERIFY(dma): a BCDMA CSI teardown, graceful or forced, leaves TCHANRT/RCHANRT PCNT, BCNT and SBCNT at 0, a descriptor returned by the teardown itself counted before that; TI: TRM SPRUJ52E 10.1.3.27 / 10.1.3.32 (graceful and forced: "the channel state and counters are reset"), sheet 165 gives the counters reset 0 and no teardown note; check: on a board, run one TR on rchan r (CSI capture) so RCHANRT_PCNT (0x35D00400 + r*0x1000) reads 1, write RCHANRT_CTL (0x35D00000 + r*0x1000) = C0000000h, read PCNT again: 0 means the model is right
 */
static void bc_tdown_complete(TIJ784S4BcdmaCsiState *s, bool rx, int ch)
{
    uint32_t *rt = rx ? s->rrt[ch] : s->trt[ch];
    uint32_t *ctl = &rt[RT_CTL / 4];

    rt[RT_PCNT / 4] = 0;
    rt[RT_BCNT / 4] = 0;
    rt[RT_SBCNT / 4] = 0;
    *ctl &= ~CTL_EN;
    if (rx) {
        *ctl |= CTL_TDOWN;
    }
    s->rocc[rx ? NT + ch : ch] |= ROCC_TDOWN_COMPLETE;
}

/*
 * The PSI-L pairing of an rchan is its RCHAN_THREAD_j (sheet 165: it
 * pairs the Rx DMA channel with one thread): the CSI_RX_IF
 * thread it names sends to it, its PEERn reach that thread.
 * HW-VERIFY(dma): RM_PSIL_PAIR of a CSI_RX_IF context thread with a BCDMA CSI rchan writes the source thread to RCHAN_THREAD_j THREAD_ID (unpair writes 0), and the rchan's PEERn reach the thread named there; TI: sheet 165 RCHAN_THREAD_j pairs the Rx DMA channel with one destination thread, RCHANRT_PEERn holds the paired peer's realtime register data (its meaning set by the peer); who writes THREAD_ID is not said (the main UDMAP model reads its THREAD_j the same way, hw/dma/ti-k3-udmap.c); check: with a Linux capture running on rchan r, read 0x35880068 + r*0x100: the CSI context thread (4940h + 20h n + j) means the reading is right
 */
static uint32_t bc_rx_thread(TIJ784S4BcdmaCsiState *s, int ch)
{
    return s->rcfg[ch][RCFG_THREAD / 4] & 0xffff;
}

/* The rchan a CSI_RX_IF thread sends to: the first that names it */
static int bc_thread_rchan(TIJ784S4BcdmaCsiState *s, uint32_t thread)
{
    for (int ch = 0; ch < NR; ch++) {
        if (bc_rx_thread(s, ch) == thread) {
            return ch;
        }
    }
    return -1;
}

/*
 * The PSI-L pairing of a tchan is its TCHAN_THREAD_j (sheet 165: it
 * pairs the Tx DMA channel with one destination thread): its
 * PEERn reach the CSI_TX_IF destination thread named there.
 * HW-VERIFY(dma): RM_PSIL_PAIR of a BCDMA CSI tchan (source thread 2000h + j) with a CSI_TX_IF destination thread (C900h-C93Fh) writes the destination to TCHAN_THREAD_j THREAD_ID (unpair writes 0), and the tchan's TCHANRT_PEERn reach the thread named there, kept per thread; TI: sheet 165 TCHAN_THREAD_j pairs the Tx DMA channel with one destination thread, TCHANRT_PEERn reaches the remote peer's realtime register at 0x400 (+ n); TRM 10.2.9.2.4 Tables 10-141/10-146 give the CSI_TX_IF threads; who writes THREAD_ID is not said (the main UDMAP model reads its TCHAN_THREAD_j the same way); check: with the CSI TX driver of the TI SDK streaming on tchan t, read 0x35840068 + t*0x100: a value in C900h-C93Fh means the reading is right
 */
static uint32_t bc_tx_thread(TIJ784S4BcdmaCsiState *s, int ch)
{
    return s->tcfg[ch][TCFG_THREAD / 4] & 0xffff;
}

/*
 * RT_PEERn of channel @ch: the realtime register 0x400 + n of the thread
 * its THREAD_j names, a CSI_RX_IF context thread for an rchan, a
 * CSI_TX_IF thread for a tchan (the only PSI-L threads the BCDMA CSI
 * reaches); NULL when it names no such thread: the PSI-L configuration
 * transaction times out (GCFG PSIL_TO.TOUT).
 * HW-VERIFY(dma): a BCDMA CSI RCHANRT_PEERn access while RCHAN_THREAD_j names no CSI_RX_IF thread reads 0, drops the write and sets GCFG_PSIL_TO.TOUT (bit 31); TI: sheet 165 GCFG_PSIL_TO is the timeout of PSI-L configuration transactions and does not name the PEERn accesses (the main UDMAP model's reading, hw/dma/ti-k3-udmap.c ti_k3_udmap_peer_access()); check: on an idle rchan r with RCHAN_THREAD_j 0 (0x35880068 + r*0x100) read 0x35D00200 + r*0x1000, then 0x311A0010: 0 and bit 31 set mean the reading is right
 * HW-VERIFY(dma): a BCDMA CSI TCHANRT_PEERn access while TCHAN_THREAD_j names no CSI_TX_IF thread reads 0, drops the write and sets GCFG_PSIL_TO.TOUT (bit 31), as on the Rx side; TI: as for RCHANRT_PEERn (sheet 165 PSIL_TO does not name the PEERn accesses); check: on an idle tchan t with TCHAN_THREAD_j 0 (0x35840068 + t*0x100) read 0x35C00200 + t*0x1000, then 0x311A0010: 0 and bit 31 set mean the reading is right
 */
static uint32_t *bc_peer(TIJ784S4BcdmaCsiState *s, bool rx, int ch,
                         uint32_t r)
{
    uint32_t t = rx ? bc_rx_thread(s, ch) : bc_tx_thread(s, ch);
    uint32_t n = (r - RT_PEER0) / 4;

    if (rx && t - TI_BCDMA_CSI_PEER_FIRST < TI_BCDMA_CSI_NUM_PEERS) {
        return &s->peer_rt[t - TI_BCDMA_CSI_PEER_FIRST][n];
    }
    if (!rx && t - TI_BCDMA_CSI_TX_PEER_FIRST < TI_BCDMA_CSI_NUM_TX_PEERS) {
        return &s->tx_peer_rt[t - TI_BCDMA_CSI_TX_PEER_FIRST][n];
    }
    s->gcfg[GCFG_PSIL_TO / 4] |= PSIL_TO_TOUT;
    qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-bcdma-csi: %s%d PEER%u: no "
                  "PSI-L thread 0x%04x answers (%s), PSIL_TO.TOUT set\n",
                  rx ? "rchan" : "tchan", ch, n, t,
                  rx ? "RCHAN_THREAD" : "TCHAN_THREAD");
    return NULL;
}

static void bc_occ_add(TIJ784S4BcdmaCsiState *s, uint32_t *occ, int ring,
                       uint32_t v)
{
    int32_t n = (int32_t)(*occ & 0x1ffff) + (int8_t)(v & 0xff);
    int32_t size = s->ring[ring][2] & 0xffff;

    /* HW-VERIFY(csi): a BCDMA CSI ring doorbell (RINGRT FDB or RDB ENTRY_CNT) that would take the occupancy below 0 or above RING_SIZE is clamped: FOCC or ROCC reads 0 or the ring size; TI: workbook sheet 164 (NAVSS0_BCDMA_0) gives ENTRY_CNT as a signed count added to the occupancy; the out-of-range case is not defined; check: on an idle BCDMA CSI ring j (not in use by Linux) with RING_SIZE 8 and FOCC 0 write FFh (-1) to FDB at 0x35E00010 + j*0x2000 and read FOCC at 0x35E00018 + j*0x2000, then write 9 and read again: 0 and then 8 mean the model is right; 1FFFFh or 9 mean the count wraps or is not limited */
    *occ = (*occ & ~0x1ffffu) | (uint32_t)MAX(0, MIN(n, size));
}

/*
 * A ring's event level: its reverse ring holds completions or the
 * teardown marker (ROCC count or TDOWN_COMPLETE), what Linux's ring
 * interrupt pops (TI k3-ringacc.c:1235-1262, k3-udma.c:363-380).  The
 * event goes to the INTA as the global event the DMSC mapped to the
 * ring's unmapped event index (tchan j ring j: 0xa00 + j; rchan r ring
 * 16 + r: 0x1000 + r), on each change, as the ring accelerator's do
 * (hw/intc/ti-k3-inta.h ti_k3_inta_event()).  The tchans' data events
 * (0x800 + t) are their TR events (bc_tx_tr_event()); the rchans'
 * (0xe00 + r) those of the frame source's TRs (bc_rx_tr_event()).
 */
static int bc_ring_slot(int ring)
{
    return ring < NT ? NT + ring : 2 * NT + NR + (ring - NT);
}

static void bc_ring_events(TIJ784S4BcdmaCsiState *s)
{
    for (int j = 0; j < NRING; j++) {
        int slot = bc_ring_slot(j);
        uint8_t level = (s->rocc[j] & (0x1ffff | ROCC_TDOWN_COMPLETE)) != 0;

        if (level != s->ev_level[slot]) {
            s->ev_level[slot] = level;
            if (s->inta && s->event[slot] != TI_K3_EVENT_NONE) {
                ti_k3_inta_event(s->inta, s->event[slot], level);
            }
        }
    }
}

void ti_bcdma_csi_set_event(TIJ784S4BcdmaCsiState *s, int slot,
                            uint32_t gevt)
{
    if (s->inta && s->ev_level[slot] && s->event[slot] != TI_K3_EVENT_NONE) {
        ti_k3_inta_event(s->inta, s->event[slot], false);
    }
    s->event[slot] = gevt;
    if (s->inta && s->ev_level[slot] && gevt != TI_K3_EVENT_NONE) {
        ti_k3_inta_event(s->inta, gevt, true);
    }
}

/*
 * The Tx side: a tchan's TR engine (TRM 10.2.3.2.5.2 Transmit Operation,
 * 10.2.11.1.7 Tx Per-Split-Channel Buffers: the BCDMA Tx split channel
 * reads payload from memory and sends it to the remote peripheral over
 * PSI-L).  Every BCDMA CSI tchan is CHAN_TYPE 10 (TCFG read-only Ah,
 * third party, pass by reference), so it runs the UDMAP's third-party Tx
 * path (hw/dma/ti-k3-udmap-engine.c tr_step() with a split channel), with
 * the TR records, patterns and triggers that engine and this one share
 * (include/hw/dma/ti-k3-tr.h):
 *  - it runs while TCHANRT_CTL EN is set and PAUSE clear, its forward
 *    ring (ring j) holds a descriptor pointer and its PSI-L peer can take
 *    data: TCHAN_THREAD_j names a CSI_TX_IF thread whose PEER8 ENABLE is
 *    set (what Linux's udma_start() writes for MEM_TO_DEV before EN);
 *  - the element at the channel's read index is the descriptor (as the
 *    Rx side: ASEL bits 63:48 masked), a CPPI5 TR descriptor (type 3,
 *    last TR index 13:0, reload count 28:20 and index 19:14 of word 0,
 *    TR record size 16 << word 1 bits 26:24); another type, a record
 *    size code above 3 or an unreadable header: completed unexecuted
 *    with TX_ERROR (the UDMAP's desc_reject());
 *  - each TR, types 0-3 (one to four dimensions, TRM 10.1.2.3): ICNT0 0
 *    is answered SUBMISSION_ERR (03h) and a type above 3 UNSUPPORTED_ERR
 *    TR_TYPE (04h), no data moved; else its bytes are read from memory in
 *    pattern order (CSF SA_INDIRECT: the address points at the real one)
 *    and go to the peer, BCNT and SBCNT counting them; a bus error reads
 *    zeros, is answered TRANSFER_ERR (91h: read, CBA status 1) and the
 *    TR goes on (TRM 10.1.3.20.1); TRIGGER0/1 gate it at their level
 *    (SWTRIG below), as the UDMAP's;
 *  - a TR's error sets TX_ERROR and, with TCFG TX_PAUSE_ON_ERR, PAUSE
 *    (the channel stops after that TR until software clears PAUSE);
 *  - each TR's 4-byte response goes after the last record (the Rx
 *    side's layout); after the last TR the descriptor restarts at its
 *    reload index while the reload count lasts (1FFh: until a teardown);
 *  - completion: the same element is the reverse ring's next entry (the
 *    dual ring, as on the Rx side), FOCC - 1, ROCC + 1, PCNT + 1, the
 *    ring event follows ROCC;
 *  - TR events (the tchan's data event, bc_tx_tr_event()): per TR
 *    EVENT_SIZE, none under CSF SUPR_EVT;
 *  - TCHANRT_STATUS0 BUSY while a descriptor is held, STATUS1
 *    CHANNEL_BUSY also while the enabled channel's ring holds entries
 *    (bc_rt_read());
 *  - teardown: TDOWN with EN on an idle channel completes at once (as
 *    before); with a descriptor held it waits for that descriptor (no
 *    further one is fetched), FTDOWN or the peer's PEER8 teardown returns
 *    the held descriptor to the reverse ring unfinished and completes at
 *    once; EN cleared drops the held descriptor (the UDMAP's reading);
 *    under TCFG TX_TDTYPE 1 a graceful completion waits for the
 *    CSI_TX_IF thread's answer (bc_tx_tdown_done()).
 * The CSI_TX_IF has no PSI-L data input in the model (ti-j784s4-csi2tx.c:
 * stream 0 has no source), so the peer takes every byte and nothing is
 * sent on a link.  Run in a bottom half (as the UDMAP's engine), at most
 * TI_BCDMA_TX_BUDGET bytes a run, each descriptor and each TR costing 64.
 * HW-VERIFY(dma): a BCDMA CSI tchan holds its descriptor (no data read, no completion) while TCHAN_THREAD_j names no CSI_TX_IF thread or that thread's PEER8 ENABLE (bit 31) is clear, and runs it once the peer is enabled; TI: TRM 10.2.3.2.5.2 and 10.2.11.1.7 say the Tx data goes to the paired peer over PSI-L, not what an unpaired or disabled peer does to the channel (the UDMAP model drops data to an unpaired thread); check: on a board with CSI_TX_IF0 powered, enable tchan t (0x35C00000 + t*0x1000 = 80000000h) with a one-TR descriptor in its ring before writing 80000000h to TCHANRT_PEER8 (0x35C00220 + t*0x1000), read TCHANRT_PCNT (0x35C00400 + t*0x1000): 0 until PEER8 is written, then 1, means the model is right
 * HW-VERIFY(dma): a graceful TCHANRT_CTL teardown (TDOWN with EN) of a BCDMA CSI tchan holding a descriptor completes that descriptor first (its TRs run and it is returned to the reverse ring) and only then sets ROCC.TDOWN_COMPLETE, while FTDOWN returns it unfinished at once; TI: TRM 10.2.3.2.2.4 "Tx Teardown" describes the channel finishing the work in progress before the teardown completion, not what happens to a descriptor that waits for a trigger; check: tchan t with one type 1 TR whose TRIGGER0 is global trigger 0 (flags bits 9:8 = 1), enable it and its peer, write C0000000h to its CTL: ROCC (0x35E01018 + t*0x2000) stays 0 until 1 is written to TCHANRT_SWTRIG (0x35C00008 + t*0x1000), then reads 80000001h (one descriptor and the marker)
 */
#define TI_BCDMA_TX_BUDGET  (1024 * 1024)
#define TX_COST             64      /* each descriptor and each TR */
#define TX_CHUNK            4096
#define TR_TYPE_MAX_SPLIT   3
#define RESP_UNSUP_TR_TYPE  0x04    /* UNSUPPORTED_ERR, TR_TYPE */
#define RESP_TRANSFER_RD    0x91    /* TRANSFER_ERR, read, CBA status 1 */
#define CSF_SA_INDIRECT     BIT(0)
#define CSF_SUPR_EVT        BIT(2)
#define TR_RELOAD_FOREVER   0x1ff

static void bc_tx_kick(TIJ784S4BcdmaCsiState *s)
{
    if (s->tx_bh) {
        qemu_bh_schedule(s->tx_bh);
    }
}

/* tchan @ch's peer takes data: a CSI_TX_IF thread with PEER8 ENABLE */
static bool bc_tx_peer_ready(TIJ784S4BcdmaCsiState *s, int ch)
{
    uint32_t t = bc_tx_thread(s, ch);

    return t - TI_BCDMA_CSI_TX_PEER_FIRST < TI_BCDMA_CSI_NUM_TX_PEERS &&
           (s->tx_peer_rt[t - TI_BCDMA_CSI_TX_PEER_FIRST][8] &
            PEER_RT_ENABLE);
}

/* The held descriptor of tchan @ch to its reverse ring: FOCC - 1, ROCC + 1 */
static void bc_tx_complete(TIJ784S4BcdmaCsiState *s, int ch)
{
    uint32_t size = s->ring[ch][2] & 0xffff;

    s->tx[ch].busy = false;
    if (size) {
        s->hw_idx[ch] = (s->hw_idx[ch] + 1) % size;
    }
    bc_occ_add(s, &s->focc[ch], ch, 0xff);      /* -1 */
    bc_occ_add(s, &s->rocc[ch], ch, 1);
    s->trt[ch][RT_PCNT / 4] += 1;
}

/* The held descriptor of rchan @ch to its reverse ring */
static void bc_rx_complete(TIJ784S4BcdmaCsiState *s, int ch)
{
    int ring = NT + ch;
    uint32_t size = s->ring[ring][2] & 0xffff;

    s->rx[ch].busy = false;
    if (size) {
        s->hw_idx[ring] = (s->hw_idx[ring] + 1) % size;
    }
    bc_occ_add(s, &s->focc[ring], ring, 0xff);      /* -1 */
    bc_occ_add(s, &s->rocc[ring], ring, 1);
    s->rrt[ch][RT_PCNT / 4] += 1;   /* one completed packet (descriptor) */
}

/*
 * The end of a graceful teardown of tchan @ch with no descriptor held.
 * TCFG TX_TDTYPE 0: the completion now.  TX_TDTYPE 1: the teardown
 * goes to the paired CSI_TX_IF thread and the completion waits for its
 * answer (sheet 165 TCHAN_TCFG TX_TDTYPE: "immediately return a
 * teardown completion response ... or wait until a teardown completion
 * message has been received from the remote peer"); the model's thread
 * answers at once while its PEER8 ENABLE is set, its ENABLE clearing.
 * A thread not paired or not enabled does not answer: the teardown
 * stays pending (TX_TEARDOWN and TX_ENABLE set) until the thread is
 * enabled, a forced teardown, the peer's own teardown or EN cleared.
 * HW-VERIFY(dma): a BCDMA CSI tchan with TCFG TX_TDTYPE 1 torn down (TDOWN with EN, idle) while its CSI_TX_IF thread is enabled completes at once and leaves the thread's PEER8 ENABLE clear, and with the thread not enabled stays at C0000000h with no TDOWN_COMPLETE until the thread is enabled; TI: sheet 165 TCHAN_TCFG TX_TDTYPE says the channel waits for "a teardown completion message ... from the remote peer", not when a CSI_TX_IF thread sends it nor what a disabled thread does; check: pair tchan t with a CSI_TX_IF thread, write 200h | reset to TCHAN_TCFG (0x35840000 + t*0x100), enable the tchan (0x35C00000 + t*0x1000 = 80000000h) but not the thread, write C0000000h to the CTL: CTL reading C0000000h and ROCC (0x35E01018 + t*0x2000) 0 until 80000000h is written to TCHANRT_PEER8 (0x35C00220 + t*0x1000) mean the model is right
 */
/*
 * TCFG TX_NOTDPKT suppresses the teardown packet the tchan sends out
 * its PSI-L data interface (sheet 165 TCHAN_TCFG TX_NOTDPKT; TRM
 * 10.2.3.2.2.4 "Tx Teardown": the channel "will send a Teardown packet
 * out the outbound Payload Data PSI-L interface").  The peer learns of
 * the teardown through that packet (TRM 10.3.1.2.4.6: the paired DMA
 * "communicates the teardown state through the PSI-L data channel"),
 * so under TX_TDTYPE 1 a thread that gets no packet sends no completion
 * message: the teardown stays pending until a forced teardown, the
 * peer's own teardown (PEER8 ENABLE with TEARDOWN) or EN cleared.
 * Under TX_TDTYPE 0 the packet has no state the model shows.
 * HW-VERIFY(dma): a BCDMA CSI tchan with TCFG TX_TDTYPE 1 and TX_NOTDPKT 1 torn down gracefully (TDOWN with EN, idle) never completes on its own, even with its CSI_TX_IF thread enabled (CTL stays C0000000h, no ROCC.TDOWN_COMPLETE, the thread's PEER8 ENABLE stays set), and a forced teardown then completes it; TI: sheet 165 gives TX_NOTDPKT as suppressing "the single data phase teardown packet" and TX_TDTYPE 1 as waiting for the remote peer's completion message, not that the two together never complete, nor what a CSI_TX_IF thread does without the packet (Linux's k3-psil-priv.h reads notdpkt as suppressing the teardown completion message); check: pair tchan t with a CSI_TX_IF thread and enable the thread (0x35C00220 + t*0x1000 = 80000000h), write 300h | reset to TCHAN_TCFG (0x35840000 + t*0x100), enable the tchan, write C0000000h to its CTL (0x35C00000 + t*0x1000): CTL still C0000000h and ROCC (0x35E01018 + t*0x2000) 0 after 1 ms mean the model is right
 */
static bool bc_tx_tdown_done(TIJ784S4BcdmaCsiState *s, int ch)
{
    uint32_t t = bc_tx_thread(s, ch);

    if (s->tcfg[ch][0] & TCFG_TDTYPE) {
        if ((s->tcfg[ch][0] & TCFG_NOTDPKT) || !bc_tx_peer_ready(s, ch)) {
            return false;
        }
        s->tx_peer_rt[t - TI_BCDMA_CSI_TX_PEER_FIRST][8] &=
            ~(PEER_RT_ENABLE | PEER_RT_TDOWN);
    }
    bc_tdown_complete(s, false, ch);
    return true;
}

/*
 * A teardown of tchan @ch: graceful (@forced false) with a descriptor
 * held waits for it (bc_tx_run() completes the teardown after it);
 * otherwise the held descriptor goes back unfinished and the teardown
 * completes now.
 */
static void bc_tx_teardown(TIJ784S4BcdmaCsiState *s, int ch, bool forced)
{
    if (s->tx[ch].busy && !forced) {
        bc_tx_kick(s);
        return;
    }
    if (s->tx[ch].busy) {
        qemu_log_mask(LOG_UNIMP, "ti-j784s4-bcdma-csi: tchan%d forced "
                      "teardown: descriptor 0x%" PRIx64 " returned at TR "
                      "%u unfinished\n", ch, s->tx[ch].desc,
                      s->tx[ch].tr_idx);
        bc_tx_complete(s, ch);
        bc_tdown_complete(s, false, ch);
        return;
    }
    if (forced) {
        bc_tdown_complete(s, false, ch);
    } else if (!bc_tx_tdown_done(s, ch)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-bcdma-csi: tchan%d "
                      "teardown (TX_TDTYPE 1) waits for thread 0x%04x: %s\n",
                      ch, bc_tx_thread(s, ch),
                      (s->tcfg[ch][0] & TCFG_NOTDPKT) ?
                      "TX_NOTDPKT, no teardown packet sent" : "not enabled");
    }
}

/* Pop tchan @ch's next descriptor: 1 taken, 0 rejected, -1 none */
static int bc_tx_pop(TIJ784S4BcdmaCsiState *s, int ch)
{
    AddressSpace *as = &address_space_memory;
    TIBcdmaTxChan *tc = &s->tx[ch];
    uint32_t *rg = s->ring[ch], size = rg[2] & 0xffff, info[2], code = 0;
    uint64_t base = (uint64_t)(rg[1] & 0xf) << 32 | rg[0], elem;
    const char *why = NULL;

    if (!(s->focc[ch] & 0x1ffff) || !size) {
        return -1;
    }
    if (dma_memory_read(as, base + 8ULL * (s->hw_idx[ch] % size), &elem, 8,
                        MEMTXATTRS_UNSPECIFIED) != MEMTX_OK) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-bcdma-csi: tchan%d ring "
                      "element unreadable\n", ch);
        s->trt[ch][RT_CTL / 4] |= CTL_ERROR;
        return -1;
    }
    tc->desc = le64_to_cpu(elem) & MAKE_64BIT_MASK(0, 48);
    tc->busy = true;
    if (dma_memory_read(as, tc->desc, info, 8, MEMTXATTRS_UNSPECIFIED) !=
        MEMTX_OK) {
        why = "header unreadable";
    } else if ((le32_to_cpu(info[0]) >> 30) != 3) {
        why = "not a TR descriptor";
    } else if ((code = (le32_to_cpu(info[1]) >> 24) & 7) > 3) {
        why = "TR record size code above 3";
    }
    if (why) {
        /* HW-VERIFY(dma): a BCDMA CSI tchan's descriptor that is not a TR descriptor (word 0 bits 31:30 not 3), has a TR record size code above 3 or cannot be read is returned unexecuted to the reverse ring (PCNT + 1) and TCHANRT_CTL TX_ERROR (bit 0) is set; TI: TRM 10.1.2.4.1.1 Table 10-88 has submission error "Bad descriptor type" as a TR response code, where it goes for a descriptor without a TR record is not said (the UDMAP model's reading, desc_reject()); check: push a pointer to a host descriptor (word 0 = 40000040h) to tchan t's ring, enable the tchan and its peer: ROCC (0x35E01018 + t*0x2000) 1 and TCHANRT_CTL bit 0 set mean the model is right */
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-bcdma-csi: tchan%d "
                      "descriptor 0x%" PRIx64 ": %s; returned unexecuted\n",
                      ch, tc->desc, why);
        s->trt[ch][RT_CTL / 4] |= CTL_ERROR;
        bc_tx_complete(s, ch);
        return 0;
    }
    tc->ntr = (le32_to_cpu(info[0]) & 0x3fff) + 1;
    tc->recsz = 16U << code;
    tc->tr_reload = (le32_to_cpu(info[0]) >> 20) & 0x1ff;
    tc->tr_reload_idx = (le32_to_cpu(info[0]) >> 14) & 0x3f;
    tc->tr_idx = 0;
    tc->tr_done = 0;
    tc->tr_allow[0] = tc->tr_allow[1] = 0;
    tc->tr_err = 0;
    return 1;
}

/*
 * Tx channel @ch's TR (data) event: tdcomp_evtbase + channel (TRM 10.1.3.24
 * Table 10-95; the DMSC maps it as unmapped index 0x800 + ch), a pulse to
 * the INTA as the UDMAP's chan_evt() sends (an up event sets the mapped
 * status bit).
 */
static void bc_tx_tr_event(TIJ784S4BcdmaCsiState *s, int ch)
{
    if (s->inta && s->event[ch] != TI_K3_EVENT_NONE) {
        ti_k3_inta_event(s->inta, s->event[ch], true);
    }
}

static void bc_tx_tr_error(TIJ784S4BcdmaCsiState *s, int ch, uint8_t status,
                           const char *what, uint64_t addr)
{
    TIBcdmaTxChan *tc = &s->tx[ch];

    if (tc->tr_err) {
        return;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-bcdma-csi: tchan%d TR %u: %s "
                  "(0x%" PRIx64 ")\n", ch, tc->tr_idx, what, addr);
    tc->tr_err = status;
    s->trt[ch][RT_CTL / 4] |= CTL_ERROR;
    if (s->tcfg[ch][0] & TCFG_PAUSE_ON_ERR) {
        s->trt[ch][RT_CTL / 4] |= CTL_PAUSE;
    }
}

/*
 * TCHANRT_STDATA_j_k (0x80-0xfc): the channel's working state, laid out
 * as TRM 10.2.11.1.3.1 Table 10-150 ("applies to TX, RX and BC"): the
 * current TR's tr_dim1-3 (0x84-0x8c), tr_icnt0-3 (0x90, 0x94: icnt0/2 in
 * 15:0, icnt1/3 in 31:16), tr_addr (0xa0 31:0, 0xa4 3:0 its bits 35:32).
 * Latched when the tchan takes up a TR (also one that then fails, the
 * registers being there to find an error's cause) and kept after it.
 * HW-VERIFY(dma): a BCDMA tchan's STDATA words 0x84-0xa4 show the TR it holds or last held (its DIM1-3, ICNT0-3 and the address' bits 35:0), an absent count of a lower TR type as 1 and an absent stride as 0, and keep them after the TR completes; the other words (0x80 reload/trigger state, the remaining counts 0x98-0x9c, descriptor pointer and indices 0xa4-0xb0) read 0 here; TI: Table 10-150 names the fields and their bits only (two of them twice, reload_count and trigger1_type), not when they are written, what an idle channel shows, nor the tr_addr width; check: tchan t, one type 1 TR (ICNT0 64, ICNT1 2, DIM1 64, address A) waiting on global trigger 0: read 0x35C00084 + t*0x1000 (40h), 0x35C00090 + t*0x1000 (00020040h), 0x35C000A0 + t*0x1000 (A 31:0), then again after SWTRIG
 */
static void bc_tx_stdata(TIJ784S4BcdmaCsiState *s, int ch,
                         const TIK3TrRecord *t)
{
    uint32_t *sd = &s->trt[ch][RT_STDATA / 4];

    sd[1] = t->dim[1];
    sd[2] = t->dim[2];
    sd[3] = t->dim[3];
    sd[4] = t->icnt[0] | (uint32_t)t->icnt[1] << 16;
    sd[5] = t->icnt[2] | (uint32_t)t->icnt[3] << 16;
    sd[8] = t->addr;
    sd[9] = (t->addr >> 32) & 0xf;
}

/*
 * Run the current TR of tchan @ch up to *@budget bytes.  True: the TR is
 * finished (its status in tr_err); false: the budget ran out or it waits
 * for a trigger.
 */
static bool bc_tx_tr_step(TIJ784S4BcdmaCsiState *s, int ch, uint64_t *budget,
                          uint8_t *cmd_id)
{
    AddressSpace *as = &address_space_memory;
    TIBcdmaTxChan *tc = &s->tx[ch];
    uint64_t rec_addr = tc->desc + (uint64_t)tc->recsz * (1 + tc->tr_idx);
    uint8_t rec[32] = { 0 }, buf[TX_CHUNK];
    uint64_t n_total;
    bool has_trig, supr;
    unsigned evsz;
    TIK3TrRecord t;

    if (dma_memory_read(as, rec_addr, rec, MIN(tc->recsz, sizeof(rec)),
                        MEMTXATTRS_UNSPECIFIED) != MEMTX_OK) {
        bc_tx_tr_error(s, ch, RESP_TRANSFER_RD, "TR record unreadable",
                       rec_addr);
        return true;
    }
    *cmd_id = (ldl_le_p(rec) >> 16) & 0xff;
    if ((rec[0] & 0xf) > TR_TYPE_MAX_SPLIT) {
        /* HW-VERIFY(dma): a BCDMA CSI tchan (type 10, split TR) answers a TR of type 4 or above with UNSUPPORTED_ERR TR_TYPE (response 04h) and moves no data, as the UDMAP model's split channels; TI: TRM 10.1.2.4.1.1 Table 10-89 lists "TR_TYPE" as an unsupported-feature code, which types a BCDMA Tx channel takes is not said apart from the split channel's purpose (10.2.11.1.7); check: one type 15 TR on tchan t (peer enabled): read its response word behind the record: 04h means the model is right */
        bc_tx_tr_error(s, ch, RESP_UNSUP_TR_TYPE, "a Tx split channel takes "
                       "TR types 0-3", rec[0] & 0xf);
        return true;
    }
    ti_k3_tr_split_parse(&t, rec);
    bc_tx_stdata(s, ch, &t);
    n_total = ti_k3_tr_total(t.icnt);
    if (!n_total) {
        bc_tx_tr_error(s, ch, TR_RESP_SUBMISSION_ERR, "ICNT0 is 0", 0);
        return true;
    }
    if ((t.flags >> 24) & CSF_SA_INDIRECT) {
        uint8_t p[8];

        if (dma_memory_read(as, t.addr & TI_K3_TR_ADDR_MASK, p, 8,
                            MEMTXATTRS_UNSPECIFIED) != MEMTX_OK) {
            bc_tx_tr_error(s, ch, RESP_TRANSFER_RD, "indirect source "
                           "address unreadable", t.addr);
            return true;
        }
        t.addr = ldq_le_p(p);
    }
    has_trig = (t.flags >> 8) & 0x33;
    /* Table 10-52 EVENT_SIZE (bits 7:6), Table 10-65 SUPR_EVT */
    evsz = (t.flags >> 6) & 3;
    supr = (t.flags >> 24) & CSF_SUPR_EVT;
    while (tc->tr_done < n_total) {
        uint64_t run, n;
        uint64_t sa = ti_k3_tr_pattern_addr(t.addr, t.icnt, t.dim,
                                            tc->tr_done, &run);

        if (has_trig &&
            tc->tr_done >= ti_k3_tr_trig_allowed(t.flags, tc->tr_allow,
                                                 n_total) &&
            !ti_k3_tr_take_trigger(t.flags, t.icnt, tc->tr_done,
                                   tc->tr_allow, tc->trig_cnt, n_total)) {
            return false;
        }
        if (*budget == 0) {
            return false;
        }
        n = MIN(MIN(run, n_total - tc->tr_done), MIN(*budget, TX_CHUNK));
        if (has_trig) {
            n = MIN(n, ti_k3_tr_trig_allowed(t.flags, tc->tr_allow,
                                             n_total) - tc->tr_done);
        }
        if (dma_memory_read(as, sa, buf, n, MEMTXATTRS_UNSPECIFIED) !=
            MEMTX_OK) {
            /* the transfer goes on with what came back (10.1.3.10.3) */
            memset(buf, 0, n);
            bc_tx_tr_error(s, ch, RESP_TRANSFER_RD, "bus error reading", sa);
        }
        /* to the CSI_TX_IF thread: taken (no data input modelled there) */
        tc->tr_done += n;
        s->trt[ch][RT_BCNT / 4] += n;
        s->trt[ch][RT_SBCNT / 4] += n;
        *budget -= n;
        /*
         * Table 10-64: EVENT_SIZE 1-3, an event at each ICNT1/2/3
         * decrement; the last one is the TR's end, sent below.  A type
         * without that loop (ICNT 1) has its event at the end only.
         */
        if (evsz && !supr && tc->tr_done < n_total &&
            tc->tr_done % ti_k3_tr_level_unit(t.icnt, evsz) == 0) {
            bc_tx_tr_event(s, ch);
        }
    }
    /*
     * The completion event (EVENT_SIZE 0) or the last decrement's, also
     * after a bus error (the TR ran to its end); an error TR that moved
     * nothing returned above without one, as the UDMAP's tr_step().
     * HW-VERIFY(dma): a BCDMA CSI tchan sends its TR event (unmapped index 0x800 + t) once per TR at its end for EVENT_SIZE 0 and at each ICNT1/2/3 decrement for EVENT_SIZE 1/2/3, none with CSF SUPR_EVT, and none for a TR answered 03h/04h without moving data; TI: TRM Table 10-64 and 10.1.3.24 (data events "if the suppress event bit is not set in the TR"), whether an error TR sends one is not said; check: map tchan t's event 0x800 + t with TISCI RM_IRQ_SET to an INTA VINT bit, run one TR with ICNT0 = 0 and read the VINT status (0x33D00010 + v*0x1000): clear means the model is right
     */
    if (!supr) {
        bc_tx_tr_event(s, ch);
    }
    return true;
}

/* Run tchan @ch until it is idle, waits or the budget is spent */
static void bc_tx_chan_run(TIJ784S4BcdmaCsiState *s, int ch,
                           uint64_t *budget)
{
    TIBcdmaTxChan *tc = &s->tx[ch];
    uint32_t *ctl = &s->trt[ch][RT_CTL / 4];
    int r;

    while (*budget) {
        if (!(*ctl & CTL_EN) || (*ctl & CTL_PAUSE)) {
            return;
        }
        if (!tc->busy) {
            if (*ctl & CTL_FTDOWN) {
                bc_tdown_complete(s, false, ch);
                return;
            }
            if (*ctl & CTL_TDOWN) {
                bc_tx_tdown_done(s, ch);
                return;
            }
            if (!bc_tx_peer_ready(s, ch)) {
                return;
            }
            *budget -= MIN(*budget, TX_COST);
            r = bc_tx_pop(s, ch);
            if (r < 0) {
                return;
            } else if (r == 0) {
                continue;       /* rejected: the next one */
            }
        }
        if (!bc_tx_peer_ready(s, ch)) {
            return;
        }
        while (tc->tr_idx < tc->ntr) {
            uint8_t cmd_id = 0, resp[4];

            if (*ctl & CTL_PAUSE) {
                return;         /* paused on an error: the host resumes */
            }
            if (!bc_tx_tr_step(s, ch, budget, &cmd_id)) {
                return;
            }
            *budget -= MIN(*budget, TX_COST);
            resp[0] = tc->tr_err;
            resp[1] = 0;
            resp[2] = cmd_id;
            resp[3] = 0;
            dma_memory_write(&address_space_memory,
                             tc->desc + (uint64_t)tc->recsz * (tc->ntr + 1) +
                             4ULL * tc->tr_idx, resp, sizeof(resp),
                             MEMTXATTRS_UNSPECIFIED);
            tc->tr_idx++;
            tc->tr_done = 0;
            tc->tr_allow[0] = tc->tr_allow[1] = 0;
            tc->tr_err = 0;
            /* Table 10-42: reload from the reload index (1FFh: forever) */
            if (tc->tr_idx == tc->ntr && tc->tr_reload &&
                !(*ctl & (CTL_TDOWN | CTL_FTDOWN))) {
                if (tc->tr_reload != TR_RELOAD_FOREVER) {
                    tc->tr_reload--;
                }
                tc->tr_idx = MIN(tc->tr_reload_idx, tc->ntr - 1);
            }
            if (*budget == 0) {
                break;
            }
        }
        if (tc->tr_idx < tc->ntr) {
            return;
        }
        bc_tx_complete(s, ch);
    }
}

/*
 * The tchans in the order of their scheduling bins (TCHAN_TST_SCHED_j
 * PRIORITY, sheet 165: 0 high .. 3 low, "Arbitration between bins is
 * performed in a strict priority fashion", "All channels within a given
 * bin are serviced in a round robin order"): bin 0's channels first,
 * each bin from the channel after the one whose run spent the budget
 * last time (tx_rr), so that a channel with endless work (a reload 1FFh
 * TR) shares a run's budget with the others of its bin and starves the
 * lower bins, as TI's text says.
 * HW-VERIFY(dma): a BCDMA CSI tchan of a higher TST_SCHED bin (PRIORITY 0 highest) takes all the Tx bandwidth while it has data to send and its peer takes it, a lower bin's tchan moving nothing meanwhile, and tchans of one bin share it in turn; TI: sheet 165 TCHAN_TST_SCHED_j PRIORITY ("strict priority", "round robin" within a bin, "Only channels which are enabled and which have sufficient free space in their Per Channel FIFO"), the round robin's granularity (bursts) and the FIFO condition are not modelled (the model rotates per budget of TI_BCDMA_TX_BUDGET bytes); check: two tchans paired with CSI_TX_IF threads, each with a reload 1FFh TR of 64 KB, PRIORITY 3 on the lower-numbered one and 0 on the other: the first's TCHANRT_BCNT (0x35C00408 + t*0x1000) stays 0 while the second's grows; both PRIORITY 3: both grow
 */
static void bc_tx_run(void *opaque)
{
    TIJ784S4BcdmaCsiState *s = opaque;
    uint64_t budget = TI_BCDMA_TX_BUDGET;

    for (int bin = 0; bin < TI_BCDMA_TX_BINS && budget; bin++) {
        for (int i = 0; i < NT && budget; i++) {
            int ch = (s->tx_rr[bin] + i) % NT;

            if ((s->tcfg[ch][TCFG_ST_SCHED / 4] & 3) != bin) {
                continue;
            }
            bc_tx_chan_run(s, ch, &budget);
            if (!budget) {
                s->tx_rr[bin] = (ch + 1) % NT;  /* the next run: after it */
            }
        }
    }
    bc_ring_events(s);
    if (!budget) {
        qemu_bh_schedule(s->tx_bh);     /* more to do: yield first */
    }
}

static uint64_t bc_rt_read(TIJ784S4BcdmaCsiState *s, bool rx, int j,
                           uint32_t r)
{
    uint32_t *rt = rx ? s->rrt[j] : s->trt[j];

    if (r == RT_CTL) {
        /*
         * Erratum i2146 (SPRZ536C, silicon revision 1.0): "The force
         * teardown bit field will not remain set in the read back of the
         * realtime TX/RX registers after a force teardown is initiated".
         * HW-VERIFY(dma): BCDMA TCHANRT/RCHANRT_CTL FORCED_TEARDOWN (bit 28) reads 0 at all times, as the UDMA's; TI: SPRZ536C i2146 is filed under UDMA ("realtime TX/RX registers"), the BCDMA workbook sheet 165 says the bit "will remain set after a channel teardown is complete"; that the erratum holds for the BCDMA is the test-writer's ruling (same register layout); check: enable BCDMA tchan 0, write TCHANRT_CTL = 0xD0000000 (EN, TDOWN, FTDOWN) and read it back: bit 28 clear means the reading is right
         */
        return rt[0] & ~CTL_FTDOWN;
    }
    if (r >= RT_PEER0 && r < RT_PEER0 + 0x40) {
        uint32_t *p = bc_peer(s, rx, j, r);

        return p ? *p : 0;
    }
    if (r == RT_PCNT || r == RT_BCNT || r == RT_SBCNT ||
        (r >= RT_STDATA && r < RT_STDATA + 0x80)) {
        return rt[r / 4];   /* Tx STDATA: bc_tx_stdata() */
    }
    if (r == RT_STATUS0) {
        /*
         * TRING_PEND / RRING_PEND (sheet 165): "The channel ring has a
         * descriptor", the channel's forward ring holds entries.
         * TCHANRT_STATUS0 BUSY "The channel is busy": the tchan holds a
         * descriptor (popped from its ring, not yet returned: running,
         * waiting for a trigger, its peer or a cleared PAUSE).  The other
         * bits are the engine's in-flight state: 0 (not modelled).
         * HW-VERIFY(dma): BCDMA TCHANRT_STATUS0 BUSY (bit 25) reads 1 from the moment the tchan takes a descriptor from its ring until it returns it to the reverse ring (also while it waits for a trigger or is paused), and STATUS1 CHANNEL_BUSY (bit 6) reads 1 while BUSY is set or the channel is enabled with entries in its forward ring; TI: sheet 165 gives BUSY "The channel is busy" and CHANNEL_BUSY "Channel has outstanding work to do", TRM 10.2.11 says nothing more; check: tchan t with one type 1 TR whose TRIGGER0 is global trigger 0 (flags 0xd01), peer and channel enabled: read 0x35C00040 + t*0x1000 (bit 25) and 0x35C00044 + t*0x1000 (bit 6): both 1 before and both 0 after a write of 1 to TCHANRT_SWTRIG (0x35C00008 + t*0x1000)
         */
        uint32_t v = (s->focc[rx ? NT + j : j] & 0x1ffff) ?
                     STATUS0_RING_PEND : 0;

        return v | (!rx && s->tx[j].busy ? STATUS0_BUSY : 0);
    }
    if (r == RT_STATUS1 && !rx) {
        /* CHANNEL_BUSY "outstanding work": held, or enabled with work */
        bool work = (rt[RT_CTL / 4] & CTL_EN) && (s->focc[j] & 0x1ffff);

        return (s->tx[j].busy || work) ? STATUS1_CHANNEL_BUSY : 0;
    }
    /* SWTRIG write-only, RCHANRT STATUS1: idle, 0. */
    return 0;
}

static bool bc_rt_valid(uint32_t r)
{
    return r == RT_CTL || r == RT_SWTRIG || r == RT_STATUS0 ||
           r == RT_STATUS1 || (r >= RT_STDATA && r < RT_STDATA + 0x80) ||
           (r >= RT_PEER0 && r < RT_PEER0 + 0x40) || r == RT_PCNT ||
           r == RT_BCNT || r == RT_SBCNT;
}

static uint64_t bc_read(void *opaque, hwaddr off, unsigned size)
{
    TIBcdmaRegion *rg = opaque;
    TIJ784S4BcdmaCsiState *s = rg->s;
    uint32_t r;
    int j;

    switch (rg->id) {
    case TI_BCDMA_GCFG:
        if (bc_find(gcfg_regs, ARRAY_SIZE(gcfg_regs), off)) {
            if (off == 0x7c) {
                qemu_log_mask(LOG_UNIMP, "ti-j784s4-bcdma-csi: GCFG_DBGDATA "
                              "read: debug readout not modelled\n");
            }
            return s->gcfg[off / 4];
        }
        break;
    case TI_BCDMA_TCHAN:
        if (bc_find(tcfg_regs, ARRAY_SIZE(tcfg_regs), off & 0xff)) {
            return s->tcfg[off / 0x100][(off & 0xff) / 4];
        }
        break;
    case TI_BCDMA_RCHAN:
        if (bc_find(rcfg_regs, ARRAY_SIZE(rcfg_regs), off & 0xff)) {
            return s->rcfg[off / 0x100][(off & 0xff) / 4];
        }
        break;
    case TI_BCDMA_RING:
        j = off / 0x100;
        r = off & 0xff;
        if (j < NRING && r >= 0x40 && r <= 0x48) {
            return s->ring[j][(r - 0x40) / 4];
        }
        break;
    case TI_BCDMA_TCHANRT:
    case TI_BCDMA_RCHANRT:
        j = off / 0x1000;
        r = off & 0xfff;
        if (bc_rt_valid(r)) {
            return bc_rt_read(s, rg->id == TI_BCDMA_RCHANRT, j, r);
        }
        break;
    case TI_BCDMA_CRED:
        return s->cred[off / 8][(off & 7) / 4];
    case TI_BCDMA_RINGRT:
        j = off / RINGRT_STEP;
        r = off % RINGRT_STEP;
        if (j < NRING) {
            if (r == RINGRT_FOCC) {
                return s->focc[j];
            } else if (r == RINGRT_ROCC) {
                return s->rocc[j];
            } else if (r == RINGRT_FDB || r == RINGRT_RDB) {
                return 0;   /* doorbells are write-only (NA/W) */
            }
        }
        break;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-bcdma-csi: %s read of "
                  "reserved offset 0x%" HWADDR_PRIx "\n",
                  region_name[rg->id], off);
    return 0;
}

static void bc_cfg_write(const BcReg *t, size_t n, uint32_t *regs,
                         const char *what, int j, uint32_t r, uint32_t v,
                         bool enabled)
{
    const BcReg *reg = bc_find(t, n, r);

    if (!reg) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-bcdma-csi: %s%d write of "
                      "reserved offset 0x%x\n", what, j, r);
        return;
    }
    if (enabled && r == 0) {
        /* sheet 165 lines 105, 133: "may only be written when ... 0" */
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-bcdma-csi: %s%d %s "
                      "written with the channel enabled\n", what, j,
                      reg->name);
    }
    regs[r / 4] = (regs[r / 4] & ~reg->wmask) | (v & reg->wmask);
    if (reg->log) {
        qemu_log_mask(LOG_UNIMP, "ti-j784s4-bcdma-csi: %s%d %s = 0x%x: "
                      "stored, its function not modelled\n", what, j,
                      reg->name, v);
    }
}

/*
 * A teardown of rchan @ch (its CTL, or its peer's at the end of a
 * packet): a descriptor held between packets (a TR marked EOP ended the
 * last one) goes back to the reverse ring unfinished, then the teardown
 * completes (TRM 10.1.3.32: the channel finishes the packet in flight;
 * the model's packets arrive whole, so none is in flight).
 * HW-VERIFY(dma): a BCDMA CSI rchan torn down while it holds a descriptor part-way (a TR marked EOP ended the last packet, later TRs wait for the next) returns that descriptor to the reverse ring before ROCC.TDOWN_COMPLETE, its unrun TRs' responses unwritten; TI: TRM 10.1.3.32 describes the teardown of a packet in flight, not of a descriptor between packets; check: capture into a descriptor of two type 1 TRs (ICNT0 1280, ICNT1 480 each, the first marked EOP), tear the channel down after one frame: ROCC (0x35E21018 + r*0x2000) reading 80000001h means the model is right
 */
static void bc_rx_teardown(TIJ784S4BcdmaCsiState *s, int ch)
{
    if (s->rx[ch].busy) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-bcdma-csi: rchan%d "
                      "teardown: descriptor 0x%" PRIx64 " returned at TR %u "
                      "unfinished\n", ch, s->rx[ch].desc, s->rx[ch].tr_idx);
        bc_rx_complete(s, ch);
    }
    bc_tdown_complete(s, true, ch);
}

/*
 * A write of RCHANRT_PEERn of rchan @ch: the CSI_RX_IF thread's register
 * 0x400 + n.  PEER8 is its PSI-L realtime enable (TRM 10.1.3.32: "the
 * teardown bit in the PSI-L source thread register 0x408"; TI Linux
 * k3-udma.h PEER_RT_EN ENABLE 31, TEARDOWN 30): ENABLE lets the thread
 * send (ti_bcdma_csi_frame()); TEARDOWN with ENABLE is the source's
 * teardown, answered at once (below).  The other registers: stored.
 * HW-VERIFY(csi): a CSI_RX_IF context thread keeps a value written through RCHANRT_PEERn (n other than 8) as its realtime register 0x400 + n and reads it back; TI: sheet 165 RCHANRT_PEERn "Peer realtime register data (varies by paired peer)", the CSI_RX_IF's PSI-L thread registers are not documented apart from 0x408 (TRM 10.1.3.32); check: with rchan r paired with a CSI context thread (Linux capture set up), write 12345678h to 0x35D00200 + r*0x1000 and read it back: 12345678h means stored, 0 means no such register
 */
static void bc_rx_peer_write(TIJ784S4BcdmaCsiState *s, int ch, uint32_t r,
                             uint32_t v)
{
    uint32_t *p = bc_peer(s, true, ch, r);
    int k;

    if (!p) {
        return;
    }
    *p = v;
    if (r != RT_PEER8) {
        qemu_log_mask(LOG_UNIMP, "ti-j784s4-bcdma-csi: rchan%d PEER%u = 0x%x: "
                      "stored at CSI_RX_IF thread 0x%04x (its register 0x%x "
                      "not documented)\n", ch, (r - RT_PEER0) / 4, v,
                      bc_rx_thread(s, ch), 0x400 + (r - RT_PEER0) / 4);
        return;
    }
    /* HW-VERIFY(csi): a write of RCHANRT_PEER8 (PEER_RT_EN) of a BCDMA CSI Rx channel with ENABLE (bit 31) and TEARDOWN (bit 30) is answered by the CSI_RX_IF peer within the write: both bits read 0 afterwards, RCHANRT_CTL shows EN = 0 and RX_TEARDOWN = 1 and the channel's reverse ring ROCC shows TDOWN_COMPLETE (bit 31); TI: TRM 10.1.3.12 has the host ask the peer for the teardown through the PSI-L peer registers; how long the CSI_RX_IF shim takes, and whether it answers while no frame arrives, is not said; check: on a board with no sensor traffic start a capture (Linux j721e-csi2rx stream on, Rx channel r), write C0000000h to 0x35D00220 + r*0x1000, then read it back, RCHANRT_CTL at 0x35D00000 + r*0x1000 and ROCC at 0x35E01018 + (16 + r)*0x2000: 0, 40000000h and bit 31 set at the first read means the model is right; a peer that never answers shows in Linux as a teardown timeout followed by a forced teardown */
    if ((v & PEER_RT_ENABLE) && (v & PEER_RT_TDOWN)) {
        *p &= ~(PEER_RT_ENABLE | PEER_RT_TDOWN);
        /* the teardown data phase goes where the thread's data goes */
        k = bc_thread_rchan(s, bc_rx_thread(s, ch));
        if (k >= 0 && (s->rrt[k][0] & CTL_EN)) {
            bc_rx_teardown(s, k);
        }
    }
}

/*
 * A write of TCHANRT_PEERn of tchan @ch: the CSI_TX_IF destination
 * thread's register 0x400 + n, kept per thread.  PEER8 (PEER_RT_EN):
 * ENABLE stored; TEARDOWN with ENABLE answered at once, both bits clear
 * and the tchan, if enabled, torn down (as before the pairing was
 * modelled).  The other registers: stored.
 * HW-VERIFY(csi): a CSI_TX_IF destination thread keeps a value written through TCHANRT_PEERn (n other than 8) as its realtime register 0x400 + n, and answers PEER8 ENABLE with TEARDOWN at once; TI: sheet 165 TCHANRT_PEERn "Peer realtime register data (varies by paired peer)", the CSI_TX_IF's PSI-L thread registers are not documented (the CSI-TX chapter 12.7.3 gives none); check: with tchan t paired with a CSI_TX_IF thread, write 12345678h to 0x35C00200 + t*0x1000 and read it back: 12345678h means stored, 0 means no such register
 */
static void bc_tx_peer_write(TIJ784S4BcdmaCsiState *s, int ch, uint32_t r,
                             uint32_t v)
{
    uint32_t *p = bc_peer(s, false, ch, r);

    if (!p) {
        return;
    }
    *p = v;
    if (r != RT_PEER8) {
        qemu_log_mask(LOG_UNIMP, "ti-j784s4-bcdma-csi: tchan%d PEER%u = 0x%x: "
                      "stored at CSI_TX_IF thread 0x%04x (its register 0x%x "
                      "not documented)\n", ch, (r - RT_PEER0) / 4, v,
                      bc_tx_thread(s, ch), 0x400 + (r - RT_PEER0) / 4);
    } else if ((v & PEER_RT_ENABLE) && (v & PEER_RT_TDOWN)) {
        *p &= ~(PEER_RT_ENABLE | PEER_RT_TDOWN);
        if (s->trt[ch][0] & CTL_EN) {
            bc_tx_teardown(s, ch, true);
        }
    }
    bc_tx_kick(s);
}

static void bc_rt_write(TIJ784S4BcdmaCsiState *s, bool rx, int j,
                        uint32_t r, uint32_t v)
{
    uint32_t *rt = rx ? s->rrt[j] : s->trt[j];
    const char *what = rx ? "rchan" : "tchan";

    if (r == RT_CTL) {
        uint32_t old = rt[0];

        rt[0] = (old & ~CTL_WMASK) | (v & CTL_WMASK);
        if (rx && (rt[0] & CTL_EN) && !(old & CTL_EN)) {
            /*
             * RX_ERROR clears when the channel is disabled and enabled
             * again (sheet 165 RCHANRT_CTL)
             */
            rt[0] &= ~CTL_ERROR;
        } else if (!rx && !(v & CTL_ERROR)) {
            /*
             * TX_ERROR clears on a write of 0 to it (sheet 165
             * TCHANRT_CTL; the field's access R, its text a write: the
             * text taken).  Set by a failed Tx TR (bc_tx_tr_error()).
             * HW-VERIFY(dma): BCDMA TCHANRT_CTL TX_ERROR (bit 0) clears when software writes CTL with bit 0 = 0; TI: sheet 165 gives the field access R but its text has it cleared by a write of 0 (RCHANRT_CTL RX_ERROR: cleared by disable and re-enable); check: on an idle BCDMA tchan submit a TR with icnt0 0, read TCHANRT_CTL (bit 0 set), write the read value with bit 0 cleared and read again: bit 0 clear means the text holds
             */
            rt[0] &= ~CTL_ERROR;
        }
        if (!(rt[0] & CTL_EN)) {
            /* EN cleared: the held one dropped */
            if (rx) {
                s->rx[j].busy = false;
            } else {
                s->tx[j].busy = false;
            }
        }
        if (!rx && (rt[0] & CTL_EN) && (rt[0] & (CTL_TDOWN | CTL_FTDOWN))) {
            bc_tx_teardown(s, j, rt[0] & CTL_FTDOWN);
        } else if ((rt[0] & CTL_EN) && (rt[0] & (CTL_TDOWN | CTL_FTDOWN))) {
            bc_rx_teardown(s, j);
        } else if ((rt[0] & CTL_EN) && !(old & CTL_EN)) {
            qemu_log_mask(LOG_UNIMP, "ti-j784s4-bcdma-csi: %s%d enabled: "
                          "%s\n", what, j,
                          rx ? "data only from the CSI_RX_IF frame source "
                          "(test pattern, TR types 0-3); no PSI-L data from a "
                          "real link" :
                          "TRs run to the CSI_TX_IF thread, bytes counted, "
                          "not sent on a link");
        }
        if (rx && (v & CTL_PAUSE)) {
            qemu_log_mask(LOG_UNIMP, "ti-j784s4-bcdma-csi: %s%d PAUSE: "
                          "stored only\n", what, j);
        }
        if (!rx) {
            bc_tx_kick(s);
        }
    } else if (!rx && r == RT_SWTRIG) {
        /* TRIGGER (bit 0): global trigger 0, the UDMAP model's reading */
        if ((v & 1) && s->tx[j].trig_cnt[0] != UINT32_MAX) {
            s->tx[j].trig_cnt[0]++;
            bc_tx_kick(s);
        }
    } else if (r == RT_SWTRIG) {
        /*
         * RCHANRT_SWTRIG TRIGGER (bit 0): global trigger 0, read as the
         * tchan's; taken by the next Rx TR waiting on it
         * (ti_bcdma_csi_frame()).  Bits 3:1: no trigger source here.
         */
        if ((v & 1) && s->rx[j].trig_cnt[0] != UINT32_MAX) {
            s->rx[j].trig_cnt[0]++;
        }
    } else if (rx && r >= RT_PEER0 && r < RT_PEER0 + 0x40) {
        bc_rx_peer_write(s, j, r, v);
    } else if (r >= RT_PEER0 && r < RT_PEER0 + 0x40) {
        bc_tx_peer_write(s, j, r, v);
    } else if (r == RT_PCNT || r == RT_BCNT || r == RT_SBCNT) {
        rt[r / 4] -= v;     /* R/WTD: write to decrement */
    } else if (rx && r >= RT_STDATA && r < RT_STDATA + 0x80) {
        rt[r / 4] = v;
    } else {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-bcdma-csi: %s%d write of "
                      "read-only or reserved offset 0x%x\n", what, j, r);
    }
}

static void bc_write_reg(void *opaque, hwaddr off, uint64_t val,
                         unsigned size)
{
    TIBcdmaRegion *rg = opaque;
    TIJ784S4BcdmaCsiState *s = rg->s;
    uint32_t v = val;
    const BcReg *reg;
    uint32_t r;
    int j;

    switch (rg->id) {
    case TI_BCDMA_GCFG:
        reg = bc_find(gcfg_regs, ARRAY_SIZE(gcfg_regs), off);
        if (reg && reg->wmask) {
            s->gcfg[off / 4] = (s->gcfg[off / 4] & ~reg->wmask) |
                               (v & reg->wmask);
            if (reg->log) {
                qemu_log_mask(LOG_UNIMP, "ti-j784s4-bcdma-csi: %s = 0x%x: "
                              "stored, its function not modelled\n",
                              reg->name, v);
            }
            return;
        }
        break;
    case TI_BCDMA_TCHAN:
        j = off / 0x100;
        bc_cfg_write(tcfg_regs, ARRAY_SIZE(tcfg_regs), s->tcfg[j], "tchan",
                     j, off & 0xff, v, s->trt[j][0] & CTL_EN);
        return;
    case TI_BCDMA_RCHAN:
        j = off / 0x100;
        bc_cfg_write(rcfg_regs, ARRAY_SIZE(rcfg_regs), s->rcfg[j], "rchan",
                     j, off & 0xff, v, s->rrt[j][0] & CTL_EN);
        return;
    case TI_BCDMA_RING:
        j = off / 0x100;
        r = off & 0xff;
        reg = bc_find(ring_regs, ARRAY_SIZE(ring_regs), r);
        if (j < NRING && reg) {
            s->ring[j][(r - 0x40) / 4] =
                (s->ring[j][(r - 0x40) / 4] & ~reg->wmask) | (v & reg->wmask);
            /* every one of the three resets the ring (sheet 165) */
            {
                s->focc[j] = 0;
                s->rocc[j] = 0;
                s->hw_idx[j] = 0;
                if (j >= NT) {
                    s->rx[j - NT].busy = false;
                }
            }
            return;
        }
        break;
    case TI_BCDMA_TCHANRT:
    case TI_BCDMA_RCHANRT:
        bc_rt_write(s, rg->id == TI_BCDMA_RCHANRT, off / 0x1000,
                    off & 0xfff, v);
        return;
    case TI_BCDMA_CRED:
        /* HW-VERIFY(dma): NAVSS0_CRED (0x458E8000, 1 KB) holds 128 pairs, CRED_j at 8 j and CRED_VIRT_j at 8 j + 4, all reset 0 and stored with their R/W fields; TI: sheet 165 gives CRED_CRED_j at 458E 8000h and CRED_CRED_VIRT_j at 458E 8004h "+ formula" (j = 0 only), TRM 2.1 the 1 KB region; check: mw.l 0x458E8008 0x07FF0000 then md.l 0x458E8000 4 (0, 0, 07FF0000h, 0 means pairs 8 bytes apart) */
        reg = &cred_regs[(off & 7) / 4];
        s->cred[off / 8][(off & 7) / 4] =
            (s->cred[off / 8][(off & 7) / 4] & ~reg->wmask) | (v & reg->wmask);
        qemu_log_mask(LOG_UNIMP, "ti-j784s4-bcdma-csi: %s%u = 0x%x: stored, "
                      "the credentials not applied to the model's accesses\n",
                      reg->name, (unsigned)(off / 8), v);
        return;
    case TI_BCDMA_RINGRT:
        j = off / RINGRT_STEP;
        r = off % RINGRT_STEP;
        if (j < NRING && r == RINGRT_FDB) {
            bc_occ_add(s, &s->focc[j], j, v);
            if (j < NT) {
                bc_tx_kick(s);
            }
            if (j >= NT && (int8_t)(v & 0xff) > 0) {
                /*
                 * RCHANRT_CTL RX_STARVATION clears on a doorbell write of
                 * a positive count (sheet 165; TRM
                 * 10.1.3.34.1.4)
                 */
                s->rrt[j - NT][0] &= ~CTL_RX_STARVATION;
            }
            qemu_log_mask(LOG_UNIMP, "ti-j784s4-bcdma-csi: ring%d FDB "
                          "0x%x: counted; %s\n", j, v,
                          j >= NT ? "only the frame source consumes it" :
                          "the tchan's TR engine consumes it");
            return;
        } else if (j < NRING && r == RINGRT_RDB) {
            if (v & RDB_TDOWN_ACK) {
                s->rocc[j] &= ~ROCC_TDOWN_COMPLETE;
            }
            bc_occ_add(s, &s->rocc[j], j, v);
            return;
        }
        break;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-bcdma-csi: %s write of "
                  "read-only or reserved offset 0x%" HWADDR_PRIx
                  " value 0x%x\n", region_name[rg->id], off, v);
}

/*
 * The DMSC side (TISCI device 281, hw/misc/ti-dmsc-navss.c).  The
 * register each TISCI field lands in, from sheet 165's field names (CSV
 * record numbers): RING_BA_LO (158), RING_BA_HI ADDR_HI 3:0 and ASEL
 * 19:16 (160-163), RING_SIZE SIZE 15:0 (169); TCFG TX_PAUSE_ON_ERR 31,
 * TX_ATYPE 25:24, TX_BURST_SIZE 11:10, TX_TDTYPE 9, TX_NOTDPKT 8
 * (105-114); RCFG RX_PAUSE_ON_ERR 31, RX_ATYPE 25:24, RX_IGNORE_LONG 14,
 * RX_BURST_SIZE 11:10 (133-142).  TISCI's supr_tdpkt taken as TX_NOTDPKT
 * (the same "no teardown packet" meaning): the model's reading.  Fields
 * the BCDMA registers don't have (fetch size, completion queue,
 * priority, QoS, order id, flows, credits, FIFO depth, filters, order_id
 * and virtid of a ring) are taken and not applied, logged under -d unimp.
 */
#define TISCI_RING_ADDR_LO  BIT(0)
#define TISCI_RING_ADDR_HI  BIT(1)
#define TISCI_RING_COUNT    BIT(2)
#define TISCI_RING_MODE     BIT(3)
#define TISCI_RING_SIZE     BIT(4)
#define TISCI_RING_ASEL     BIT(7)
#define TISCI_CH_PAUSE_ON_ERR   BIT(0)
#define TISCI_CH_ATYPE          BIT(1)
#define TISCI_CH_CHAN_TYPE      BIT(2)
#define TISCI_CH_BURST_SIZE     BIT(14)
#define TISCI_TX_SUPR_TDPKT     BIT(11)
#define TISCI_TX_TDTYPE         BIT(15)
#define TISCI_RX_IGNORE_LONG    BIT(12)
#define BCDMA_CHAN_TYPE_TR      10  /* TCFG/RCFG CHAN_TYPE reset Ah */

bool ti_bcdma_csi_ring_cfg(TIJ784S4BcdmaCsiState *s, uint32_t ring,
                           uint32_t valid, uint32_t addr_lo,
                           uint32_t addr_hi, uint32_t count, uint8_t mode,
                           uint8_t size, uint8_t asel)
{
    uint32_t *r;

    if (ring >= NRING || ((valid & TISCI_RING_MODE) && mode != 0) ||
        ((valid & TISCI_RING_SIZE) && size != 1 &&
         !((valid & TISCI_RING_COUNT) && count == 0))) {
        return false;
    }
    r = s->ring[ring];
    if (valid & TISCI_RING_ADDR_LO) {
        r[0] = addr_lo;
    }
    if (valid & TISCI_RING_ADDR_HI) {
        r[1] = (r[1] & ~0xfu) | (addr_hi & 0xf);
    }
    if (valid & TISCI_RING_ASEL) {
        r[1] = (r[1] & ~0xf0000u) | ((uint32_t)(asel & 0xf) << 16);
    }
    if (valid & TISCI_RING_COUNT) {
        r[2] = (r[2] & ~0xffffu) | (count & 0xffff);
    }
    if (valid & (TISCI_RING_ADDR_LO | TISCI_RING_COUNT | TISCI_RING_MODE |
                 TISCI_RING_SIZE)) {
        /* as a BA_LO write (record 158) and the ringacc's reset rule */
        s->focc[ring] = 0;
        s->rocc[ring] = 0;
        s->hw_idx[ring] = 0;
    }
    if (valid & ~(TISCI_RING_ADDR_LO | TISCI_RING_ADDR_HI |
                  TISCI_RING_COUNT | TISCI_RING_MODE | TISCI_RING_SIZE |
                  TISCI_RING_ASEL)) {
        qemu_log_mask(LOG_UNIMP, "ti-j784s4-bcdma-csi: RM_RING_CFG ring %u: "
                      "order_id/virtid (valid 0x%x) taken, no register "
                      "for them\n", ring, valid);
    }
    bc_ring_events(s);
    return true;
}

bool ti_bcdma_csi_ch_cfg(TIJ784S4BcdmaCsiState *s, bool rx, uint32_t ch,
                         uint32_t valid, uint8_t pause_on_err,
                         uint8_t atype, uint8_t chan_type,
                         uint8_t burst_size, uint8_t rx_ignore_long,
                         uint8_t tx_tdtype, uint8_t tx_supr_tdpkt)
{
    uint32_t applied = TISCI_CH_PAUSE_ON_ERR | TISCI_CH_ATYPE |
                       TISCI_CH_CHAN_TYPE | TISCI_CH_BURST_SIZE |
                       (rx ? TISCI_RX_IGNORE_LONG :
                        TISCI_TX_TDTYPE | TISCI_TX_SUPR_TDPKT);
    uint32_t *cfg, ctl;

    if (ch >= (rx ? NR : NT)) {
        return false;
    }
    cfg = rx ? &s->rcfg[ch][0] : &s->tcfg[ch][0];
    ctl = rx ? s->rrt[ch][RT_CTL / 4] : s->trt[ch][RT_CTL / 4];
    if ((ctl & CTL_EN) ||
        ((valid & TISCI_CH_CHAN_TYPE) && chan_type != BCDMA_CHAN_TYPE_TR)) {
        return false;
    }
    if (valid & TISCI_CH_PAUSE_ON_ERR) {
        *cfg = deposit32(*cfg, 31, 1, pause_on_err);
    }
    if (valid & TISCI_CH_ATYPE) {
        *cfg = deposit32(*cfg, 24, 2, atype);
    }
    if (valid & TISCI_CH_BURST_SIZE) {
        *cfg = deposit32(*cfg, 10, 2, burst_size);
    }
    if (rx && (valid & TISCI_RX_IGNORE_LONG)) {
        *cfg = deposit32(*cfg, 14, 1, rx_ignore_long);
    }
    if (!rx && (valid & TISCI_TX_TDTYPE)) {
        *cfg = deposit32(*cfg, 9, 1, tx_tdtype);
    }
    if (!rx && (valid & TISCI_TX_SUPR_TDPKT)) {
        *cfg = deposit32(*cfg, 8, 1, tx_supr_tdpkt);
    }
    if (valid & ~applied) {
        qemu_log_mask(LOG_UNIMP, "ti-j784s4-bcdma-csi: %s%u TISCI channel "
                      "cfg: valid_params 0x%x taken, not applied (no "
                      "BCDMA register for them)\n", rx ? "rchan" : "tchan",
                      ch, valid & ~applied);
    }
    return true;
}

/*
 * Inbound trigger event @index of the BCDMA's trigger range (TISCI
 * NAVSS0 BCDMA TRIGGER 50176-50271, TRM Table 5-70 "BCDMA Triggers"):
 * event 2n + g is global trigger g of channel n, the Rx channels after
 * the Tx channels, as the UDMAP's (Table 10-114, ti_k3_udmap_trigger_event()).
 * It counts as a TCHANRT/RCHANRT_SWTRIG write does for global trigger 0
 * and is taken by the next TR waiting on that trigger.
 * HW-VERIFY(dma): BCDMA trigger event 50176 + 2n + g is global trigger g of tchan n (n < 16) and of rchan n - 16 (n 16-47), and one for a channel past those present is lost; TI: Table 5-70 gives the BCDMA Triggers range at 50176 (1024 wide), TISCI J784S4 resources NAVSS0 BCDMA TRIGGER 96 events from 50176, the order of the events within the range is not given (the UDMAP's Table 10-114 order, Tx then Rx, is the model's reading); check: tchan 4 with a type 1 TR whose TRIGGER0 is global trigger 0 (flags 0xd01), peer enabled; steer main UDMAP block copy channel c's TR event (RCHAN_ROES, 0x30C00020 + c*0x100) to 50184 and run one TR on it: ROCC of the tchan's ring (0x35E09018) then reads 1, and 0 when steered to 50185 instead
 */
bool ti_bcdma_csi_trigger_event(TIJ784S4BcdmaCsiState *s, uint32_t index)
{
    uint32_t g = index & 1, ch = index >> 1;
    uint32_t *cnt;

    if (ch >= NT + NR) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-bcdma-csi: trigger event "
                      "%u: no channel %u\n", index, ch);
        return false;
    }
    cnt = ch < NT ? &s->tx[ch].trig_cnt[g] : &s->rx[ch - NT].trig_cnt[g];
    if (*cnt != UINT32_MAX) {
        (*cnt)++;
    }
    if (ch < NT) {
        bc_tx_kick(s);
    }
    return true;
}

int ti_bcdma_csi_event_slot(uint32_t index, bool *rx, uint32_t *ch)
{
    static const struct {
        uint32_t base, n;
        bool rx;
    } oes[] = {
        { TI_BCDMA_CSI_OES_TCHAN_DATA, NT, false },
        { TI_BCDMA_CSI_OES_TCHAN_RING, NT, false },
        { TI_BCDMA_CSI_OES_RCHAN_DATA, NR, true },
        { TI_BCDMA_CSI_OES_RCHAN_RING, NR, true },
    };
    int slot = 0;

    for (size_t i = 0; i < ARRAY_SIZE(oes); slot += oes[i].n, i++) {
        if (index >= oes[i].base && index - oes[i].base < oes[i].n) {
            *rx = oes[i].rx;
            *ch = index - oes[i].base;
            return slot + *ch;
        }
    }
    return -1;
}

bool ti_bcdma_csi_psil_tx(TIJ784S4BcdmaCsiState *s, bool pair, uint32_t ch,
                          uint32_t dst)
{
    if (ch >= NT || bc_tx_thread(s, ch) != (pair ? 0 : dst)) {
        return false;
    }
    /* TCHAN_THREAD_j THREAD_ID 15:0 (HW-VERIFY at bc_tx_thread()) */
    s->tcfg[ch][TCFG_THREAD / 4] = pair ? dst & 0xffff : 0;
    return true;
}

bool ti_bcdma_csi_psil(TIJ784S4BcdmaCsiState *s, bool pair, uint32_t ch,
                       uint32_t src)
{
    if (ch >= NR || bc_rx_thread(s, ch) != (pair ? 0 : src)) {
        return false;
    }
    /* RCHAN_THREAD_j THREAD_ID 15:0 (HW-VERIFY at bc_rx_thread()) */
    s->rcfg[ch][RCFG_THREAD / 4] = pair ? src & 0xffff : 0;
    return true;
}

static void bc_write(void *opaque, hwaddr off, uint64_t val, unsigned size)
{
    TIBcdmaRegion *rg = opaque;

    bc_write_reg(opaque, off, val, size);
    bc_ring_events(rg->s);
}

/*
 * The ALIAS64K windows (sheet 165 NAVSS_BCDMA_0_ALIAS64K_BCDMA0_CFG_*
 * rows: the base registers, offsets, resets and fields; TRM 2.1
 * l.1354-1359: each window 16 times its base region).  Index j of the
 * base region (stride 0x100, 0x1000 or 0x2000) is at 16 x stride x j
 * here, its registers at their base offsets; the rest of each index's
 * window is reserved.  The sheet's instance of j = 0 bears this out
 * where the readings differ: ALIAS64K RINGRT_RDB_j at 0x4A5E001010 and
 * ROCC at 0x4A5E001018, the base offsets, where the main UDMAP's reading
 * (hw/arm/ti-j784s4-navss-alias.c: the 4 KB page n at 64 KB n) would put
 * ring 0's reverse page at 0x4A5E010000.  For the 4 KB-stride RT regions
 * the two readings agree.
 * HW-VERIFY(dma): the BCDMA ALIAS64K index stride is 16 times the base window's (TCHAN/RCHAN/RING config 0x1000 per index, TCHANRT/RCHANRT 0x10000, RINGRT 0x20000) with each register at its base offset inside; TI: workbook sheet 165 gives the ALIAS64K instances as "004A 5840 0000h + formula" without the formula (j = 0 only: RINGRT_RDB_j at 004A 5E00 1010h, the base offset), TRM 2.1 gives only the window sizes (16 x the base) and no text describes the alias; check: read NAVSS_BCDMA_0_ALIAS64K_BCDMA0_CFG_TCHAN_TCHAN_TFIFO_DEPTH_j of tchan 1 at 0x4A58401070 (200h expected) and of the base window at 0x35840170, write RING_SIZE of ring 2 at 0x35900248 to 8 and read 0x4A59002048: 8 means the reading is right
 */
static bool bc_a64k_decode(TIBcdmaRegion *rg, hwaddr *off)
{
    hwaddr win = (hwaddr)rg->stride * 16;

    if (*off % win >= rg->stride) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-bcdma-csi: %s access of "
                      "reserved offset 0x%" HWADDR_PRIx "\n",
                      region_name[rg - rg->s->region], *off);
        return false;
    }
    *off = (*off / win) * rg->stride + *off % win;
    return true;
}

static uint64_t bc_a64k_read(void *opaque, hwaddr off, unsigned size)
{
    TIBcdmaRegion *rg = opaque;

    if (!bc_a64k_decode(rg, &off)) {
        return 0;
    }
    return bc_read(&rg->s->region[rg->id], off, size);
}

static void bc_a64k_write(void *opaque, hwaddr off, uint64_t val,
                          unsigned size)
{
    TIBcdmaRegion *rg = opaque;

    if (bc_a64k_decode(rg, &off)) {
        bc_write(&rg->s->region[rg->id], off, val, size);
    }
}

/*
 * The frame source's DMA side (docs/j784s4/blocks/camera/model.md, "Frame
 * source"): one
 * frame from PSI-L source thread @thread into the rchan paired with it,
 * as one PSI-L packet: the CSI_RX_IF counts each long packet's length as
 * a line, so an EOL ends each of @lines lines of @line_bytes bytes and
 * the frame end is the packet's EOP (TRM 12.7.1.3.6.1).
 * Taken when the rchan is enabled (RCHANRT CTL EN, not PAUSE), its peer
 * enabled (PEER8 PEER_RT_EN ENABLE, what Linux's udma_start() writes for
 * DEV_TO_MEM, k3-udma.c:218-251) and it holds a descriptor or its
 * forward ring holds one.  The descriptor is the ring element at the
 * channel's own read index (8 bytes, ASEL in bits 63:48 masked, as
 * Linux's k3_dmaring_remove_asel_from_elem()); it is read as a CPPI5 TR
 * descriptor (TI Linux include/linux/dma/ti-cppi5.h: pkt_info0 type 3
 * in 31:30, last TR index 13:0; pkt_info1 TR record size 16 << 26:24;
 * records from one record size in, the 4-byte responses after the last
 * record).  Its TRs run in order on the packet's bytes (the split Rx TR
 * engine, TRM 10.1.3.34; the pattern of each TR as the Tx side's,
 * include/hw/dma/ti-k3-tr.h):
 *  - types 0-3 (one to four dimensions) are written; a type above 3 is
 *    answered UNSUPPORTED_ERR TR_TYPE (04h) and ICNT0 0 SUBMISSION_ERR
 *    (03h), no data taken (the next TR gets it), the channel's ERROR
 *    flag set and, under RCFG RX_PAUSE_ON_ERR, PAUSE (Table 10-97: an
 *    error, pause selectable, just that TR);
 *  - EOL (TRM 10.1.3.34.1.1, Table 10-65 CSF EOL_ADV bits 30:28 of the
 *    flags): 0 ignores it; 1-3 end the line of ICNT0, ICNT0 x ICNT1 or
 *    ICNT0 x ICNT1 x ICNT2 bytes: the rest of that line is skipped (no
 *    data written there) and the next ICNT1, ICNT2 or ICNT3 iteration
 *    takes the next line; 4 ends the TR.  An EOL before the line is
 *    full is a short line (response 25h, transfer exception, Table
 *    10-90), a line full before its EOL a long line (35h): the bytes go
 *    on into the next line of the TR;
 *  - short packet (10.1.3.34.1.2): the packet's EOP before the TR is
 *    done ends it with what came (05h); the TRs after it, up to one
 *    marked EOP (CSF bit 31) or the descriptor's end, run with no data
 *    (05h), nothing written;
 *  - long packet (10.1.3.34.1.3, Table 10-97): a TR marked EOP that
 *    completes before the packet's EOP is answered 15h and the rest of
 *    the packet is thrown away, unless RCFG RX_IGNORE_LONG (bit 14):
 *    then the next TR takes it on; the next TR of the descriptor waits
 *    for the next packet (the descriptor stays held, @rx[ch]);
 *  - other TRs: response 0;
 *  - an error TR under RCFG RX_PAUSE_ON_ERR pauses the channel after
 *    it: the descriptor stays held, the rest of the packet is dropped,
 *    and the next TR waits for the first packet after PAUSE is cleared;
 *  - TR events (10.1.3.24, Table 10-95: the rchan's data event, index
 *    0xe00 + r; bc_rx_tr_event()): unless CSF SUPR_EVT (flags bit 26),
 *    one at the TR's end (EVENT_SIZE 0, flags 7:6) or one per ICNT1,
 *    ICNT2 or ICNT3 iteration (EVENT_SIZE 1-3, Table 10-64), sent when
 *    the TR ends (also a TR a short packet ends or leaves); none for a
 *    TR answered 03h/04h or unreadable (no data moved);
 *  - reload (Table 10-42, word 0 reload count 28:20, index 19:14): after
 *    the last TR, with a reload count left, the descriptor stays held,
 *    the count goes down by one (1FFh: forever, until a teardown) and
 *    the next packet starts at the reload index; the rest of this
 *    packet is thrown away, as at a descriptor's end.
 * The descriptor completes after its last TR with no reload left: the
 * same element is the reverse ring's next entry (the dual ring shares
 * its memory, TI k3-ringacc.c:863-872), FOCC - 1, ROCC + 1, PCNT + 1;
 * BCNT and SBCNT count the bytes written per packet; the ring event
 * follows ROCC
 * (bc_ring_events()).  The bytes come from the sender's @fill: the
 * CSI_RX_IF shim's test pattern as it stores it in memory
 * (csi2rx_fill(), TRM 12.7.1.3.5).
 * HW-VERIFY(dma): a BCDMA CSI rchan whose descriptor's last TR completes before the packet's EOP, that TR not marked EOP, completes the descriptor and throws the rest of the packet away (the next descriptor starts with the next packet), and an EOL on a line boundary the TR reached by itself does not move the TR again; TI: TRM 10.1.3.34.1.1-3 give EOL, short and long packets per TR, not what a descriptor boundary inside a packet does, nor an EOL that comes just as ICNT0 runs out; check: capture one 640x480 YUV422 frame (Linux j721e-csi2rx with the OV5640 overlay) into a descriptor of one type 1 TR, ICNT0 1280, ICNT1 240, no EOP flag, with a second descriptor queued: the second descriptor's buffer holding line 0 of the next frame (luma ramp from 0) means the model is right; holding line 240 means the packet runs on into it
 * HW-VERIFY(dma): a BCDMA split Rx TR answered short or long line/packet carries the transfer exception of Table 10-90 as response (05h, 15h, 25h, 35h: STATUS_TYPE 5, STATUS_INFO 0-3), the first exception the TR met, and the TRs a short packet leaves run with no data answered 05h; TI: TRM 10.1.2.4.1.1.5 gives the codes, the note to Table 10-87 that the code may not be the first one met, which response a TR that received nothing gets is not said; check: as above with ICNT1 481 (one line more than the frame): its response word reads 00000005h
 */
#define BC_FRAME_MAX        (64 * MiB)
#define RESP_SHORT_PACKET   0x05    /* TRANSFER_EXCEPTION, Table 10-90 */
#define RESP_LONG_PACKET    0x15
#define RESP_SHORT_LINE     0x25
#define RESP_LONG_LINE      0x35
#define TR_FLAG_EOP         BIT(31) /* CSF bit 7 (Table 10-65) */
#define TR_EOL_ADV(f)       (((f) >> 28) & 7)
#define RCFG_IGNORE_LONG    BIT(14)
#define RCFG_PAUSE_ON_ERR   BIT(31)
#define BC_RX_EVENTS_MAX    4096    /* the model's cap of events per TR */

/* Take rchan @ch's next descriptor from its forward ring: false if none */
static bool bc_rx_pop(TIJ784S4BcdmaCsiState *s, int ch)
{
    AddressSpace *as = &address_space_memory;
    TIBcdmaRxChan *rc = &s->rx[ch];
    int ring = NT + ch;
    uint32_t *rg = s->ring[ring], size = rg[2] & 0xffff, info[2];
    uint64_t base = (uint64_t)(rg[1] & 0xf) << 32 | rg[0], elem;

    if (dma_memory_read(as, base + 8ULL * (s->hw_idx[ring] % size), &elem,
                        8, MEMTXATTRS_UNSPECIFIED) != MEMTX_OK) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-bcdma-csi: rchan%d ring "
                      "element at 0x%" PRIx64 " unreadable\n", ch,
                      (uint64_t)(base + 8ULL * (s->hw_idx[ring] % size)));
        return false;
    }
    rc->desc = le64_to_cpu(elem) & MAKE_64BIT_MASK(0, 48);
    if (dma_memory_read(as, rc->desc, info, 8, MEMTXATTRS_UNSPECIFIED) !=
        MEMTX_OK || (le32_to_cpu(info[0]) >> 30) != 3) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-bcdma-csi: rchan%d "
                      "descriptor 0x%" PRIx64 " unreadable or not a TR "
                      "descriptor\n", ch, rc->desc);
        return false;
    }
    rc->ntr = (le32_to_cpu(info[0]) & 0x3fff) + 1;
    rc->recsz = 16U << ((le32_to_cpu(info[1]) >> 24) & 7);
    /* Table 10-42: reload count 28:20 (1FFh: forever), reload index 19:14 */
    rc->reload = (le32_to_cpu(info[0]) >> 20) & 0x1ff;
    rc->reload_idx = (le32_to_cpu(info[0]) >> 14) & 0x3f;
    rc->tr_idx = 0;
    rc->tr_done = 0;
    rc->tr_allow[0] = rc->tr_allow[1] = 0;
    rc->tr_resp = 0;
    rc->busy = true;
    return true;
}

/*
 * Rx channel @ch's TR (data) event: TRM 10.1.3.24 Table 10-95, unmapped
 * index 0xe00 + r (TI Linux k3-udma.c:1927-1934), a pulse to the global
 * event the DMSC mapped to it, as bc_tx_tr_event().
 */
static void bc_rx_tr_event(TIJ784S4BcdmaCsiState *s, int ch)
{
    uint32_t gevt = s->event[2 * NT + ch];

    if (s->inta && gevt != TI_K3_EVENT_NONE) {
        ti_k3_inta_event(s->inta, gevt, true);
    }
}

static void bc_rx_tr_error(TIJ784S4BcdmaCsiState *s, int ch, uint32_t i,
                           const char *what)
{
    s->rrt[ch][RT_CTL / 4] |= CTL_ERROR;
    if (s->rcfg[ch][0] & RCFG_PAUSE_ON_ERR) {
        s->rrt[ch][RT_CTL / 4] |= CTL_PAUSE;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-bcdma-csi: rchan%d TR %u: %s\n",
                  ch, i, what);
}

bool ti_bcdma_csi_frame(TIJ784S4BcdmaCsiState *s, uint32_t thread,
                        uint32_t lines, uint32_t line_bytes,
                        TIBcdmaCsiFill *fill, void *opaque)
{
    AddressSpace *as = &address_space_memory;
    TIBcdmaRxChan *rc;
    uint32_t *rt;
    uint64_t pkt, pos = 0, total = 0;
    bool pkt_end = false, i_taken = false;
    int ch, ring;

    ch = bc_thread_rchan(s, thread);
    if (ch < 0 || thread - TI_BCDMA_CSI_PEER_FIRST >= TI_BCDMA_CSI_NUM_PEERS) {
        return false;
    }
    rc = &s->rx[ch];
    rt = s->rrt[ch];
    ring = NT + ch;
    pkt = (uint64_t)lines * line_bytes;
    if (!(rt[RT_CTL / 4] & CTL_EN) || (rt[RT_CTL / 4] & CTL_PAUSE) ||
        !(s->peer_rt[thread - TI_BCDMA_CSI_PEER_FIRST][8] &
          PEER_RT_ENABLE) || !line_bytes || pkt > BC_FRAME_MAX) {
        return false;
    }
    if (!rc->busy &&
        (!(s->focc[ring] & 0x1ffff) || !(s->ring[ring][2] & 0xffff))) {
        /*
         * Descriptor starvation (TRM 10.1.3.34.1.4; sheet 165
         * RCHANRT_CTL RX_STARVATION: set when a packet arrives at the
         * port while the ring is empty): the flag is set; the frame is not
         * taken (the model's port does not hold it for a later
         * descriptor: a frame source has no back-pressure).
         */
        rt[RT_CTL / 4] |= CTL_RX_STARVATION;
        return false;
    }
    if (!rc->busy && !bc_rx_pop(s, ch)) {
        return false;
    }
    while (rc->tr_idx < rc->ntr) {
        uint32_t i = rc->tr_idx++;
        uint8_t rec[32] = { 0 };
        uint32_t resp = rc->tr_resp;
        unsigned adv, evsz;
        uint64_t n_total, unit = 0, k = rc->tr_done, nev = 0;
        bool has_trig;
        TIK3TrRecord t;

        if (dma_memory_read(as, rc->desc + (uint64_t)rc->recsz * (i + 1),
                            rec, MIN(rc->recsz, sizeof(rec)),
                            MEMTXATTRS_UNSPECIFIED) != MEMTX_OK) {
            resp = RESP_TRANSFER_RD;
            bc_rx_tr_error(s, ch, i, "TR record unreadable");
            goto respond;
        }
        if ((rec[0] & 0xf) > TR_TYPE_MAX_SPLIT) {
            /* HW-VERIFY(dma): a BCDMA CSI rchan answers a TR of type 4 or above with UNSUPPORTED_ERR TR_TYPE (response 04h), sets RX_ERROR (and PAUSE under RX_PAUSE_ON_ERR), takes no data and the next TR receives the packet's bytes; TI: TRM Table 10-97 "Unsupported TR Type: error, pause selectable, error flag, no data transfer, no data flush, just that TR", Table 10-89 the TR_TYPE code; the split TR types are 0-3 (Table 10-65); check: a capture descriptor whose TR 0 is type 8 and TR 1 type 1 (ICNT0 1280, ICNT1 1): TR 1's buffer holds line 0 of the frame and TR 0's response reads 4 */
            resp = RESP_UNSUP_TR_TYPE;
            bc_rx_tr_error(s, ch, i, "a split Rx channel takes TR types 0-3");
            goto respond;
        }
        ti_k3_tr_split_parse(&t, rec);
        has_trig = ((t.flags >> 8) & 0x33) && !pkt_end;
        if (has_trig && k >= ti_k3_tr_trig_allowed(t.flags, rc->tr_allow,
                                                    ti_k3_tr_total(t.icnt)) &&
            !ti_k3_tr_take_trigger(t.flags, t.icnt, k, rc->tr_allow,
                                   rc->trig_cnt, ti_k3_tr_total(t.icnt))) {
            /*
             * The TR waits for its trigger (TRM Table 10-52 TRIGGER0/1,
             * 10.1.2.3.2.1 "while (!TR_TRIG0)"): it stays the next TR.
             * HW-VERIFY(dma): a BCDMA CSI rchan TR whose TRIGGER0/1 selects a trigger takes no data until an event of each selected trigger is pending (RCHANRT_SWTRIG TRIGGER: global trigger 0), then takes one of each; TRIGGERn_TYPE 3 lets the whole TR run, types 0-2 one ICNT1, ICNT2 or ICNT3 iteration per event (ICNT0, ICNT0 x ICNT1, ICNT0 x ICNT1 x ICNT2 bytes), after which the TR stops for the next event; a packet that reaches a waiting TR at its start (or mid-TR) is not taken, the rest of one already begun is dropped and the TR, held, goes on with the next packet's first bytes after its next event (the CSI_RX_IF frame source has no back-pressure here); TI: Table 10-52 gates the TR per ICNT1/2/3 decrement for types 0-2 and the whole TR for type 3, sheet 165 RCHANRT_SWTRIG TRIGGER "global trigger 0", what the PSI-L port does with data while a TR waits is not said; check: capture into one type 1 TR (ICNT0 64, ICNT1 2, DIM1 100h) with flags 0x80000101 (TRIGGER0 global 0, type 0, EOP), write 1 to RCHANRT_SWTRIG (0x35D00008): after a frame RCHANRT_BCNT (0x35D00408) reads 40h, ROCC (0x35E21018 for rchan 0) 0 and row 1 untouched; write 1 again: after the next frame BCNT 80h, ROCC 1, row 1 holds that frame's first 64 bytes
             */
            rc->tr_idx = i;
            if (!total && !i_taken) {
                /* nothing of the packet taken: refused, as starvation */
                bc_ring_events(s);
                return false;
            }
            break;
        }
        if (!t.icnt[0]) {
            /*
             * Null icnt0 (TRM 10.1.3.29.1, Table 10-97): the TR is
             * trapped, no data moved, its response "Submission Error,
             * ICNT0 was 0" (ti-cppi5.h).
             */
            resp = TR_RESP_SUBMISSION_ERR;
            bc_rx_tr_error(s, ch, i, "icnt0 is 0 (submission error)");
            goto respond;
        }
        n_total = ti_k3_tr_total(t.icnt);
        /* Table 10-52 EVENT_SIZE (bits 7:6), Table 10-65 SUPR_EVT */
        evsz = (t.flags >> 6) & 3;
        if (!((t.flags >> 24) & CSF_SUPR_EVT)) {
            nev = evsz ? n_total / ti_k3_tr_level_unit(t.icnt, evsz) : 1;
        }
        adv = TR_EOL_ADV(t.flags);
        if (adv >= 1 && adv <= 3) {
            unit = ti_k3_tr_level_unit(t.icnt, adv);
        } else if (adv == 4) {
            unit = n_total;
        } else if (adv) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-j784s4-bcdma-csi: rchan%d TR "
                          "%u: EOL_ADV %u reserved, EOL ignored\n", ch, i,
                          adv);
        }
        if (pkt_end) {
            resp = RESP_SHORT_PACKET;   /* a TR the short packet left */
            goto respond;
        }
        while (k < n_total) {
            uint8_t buf[TX_CHUNK];
            uint64_t run, n, eol = (pos / line_bytes + 1) * line_bytes;
            uint64_t da = ti_k3_tr_pattern_addr(t.addr, t.icnt, t.dim, k,
                                                &run);

            if (pos >= pkt) {
                /* EOP before the TR is done: a short packet */
                resp = resp ? resp : RESP_SHORT_PACKET;
                break;
            }
            if (has_trig &&
                k >= ti_k3_tr_trig_allowed(t.flags, rc->tr_allow, n_total) &&
                !ti_k3_tr_take_trigger(t.flags, t.icnt, k, rc->tr_allow,
                                       rc->trig_cnt, n_total)) {
                /*
                 * TRIGGERn_TYPE 0-2: the iteration's events used up, the
                 * TR stops here, held, the rest of the packet dropped
                 * (HW-VERIFY above).
                 */
                break;
            }
            n = MIN(MIN(run, n_total - k), MIN(eol - pos, sizeof(buf)));
            if (has_trig) {
                n = MIN(n, ti_k3_tr_trig_allowed(t.flags, rc->tr_allow,
                                                 n_total) - k);
            }
            fill(opaque, buf, n, pos);
            dma_memory_write(as, da, buf, n, MEMTXATTRS_UNSPECIFIED);
            pos += n;
            k += n;
            total += n;
            if (!unit) {
                continue;
            }
            if (pos % line_bytes == 0) {
                /* an EOL: the rest of the TR's line is skipped */
                if (k % unit && k < n_total) {
                    resp = resp ? resp : RESP_SHORT_LINE;
                    k = MIN(QEMU_ALIGN_UP(k, unit), n_total);
                }
            } else if (k % unit == 0) {
                /* the TR's line is full, the EOL not yet come */
                resp = resp ? resp : RESP_LONG_LINE;
            }
        }
        if (k < n_total && pos < pkt) {
            /* stopped for its next trigger: held, the packet dropped */
            rc->tr_idx = i;
            rc->tr_done = k;
            rc->tr_resp = resp;
            break;
        }
        if (pos >= pkt) {
            pkt_end = true;
        } else if ((t.flags & TR_FLAG_EOP) &&
                   !(s->rcfg[ch][0] & RCFG_IGNORE_LONG)) {
            /* a long packet: the rest thrown away up to its EOP */
            resp = resp ? resp : RESP_LONG_PACKET;
            pos = pkt;
            pkt_end = true;
        }
respond:
        i_taken = true;
        rc->tr_done = 0;
        rc->tr_allow[0] = rc->tr_allow[1] = 0;
        rc->tr_resp = 0;
        resp = cpu_to_le32(resp);
        dma_memory_write(as, rc->desc + (uint64_t)rc->recsz * (rc->ntr + 1) +
                         4 * i, &resp, 4, MEMTXATTRS_UNSPECIFIED);
        /* HW-VERIFY(dma): a BCDMA CSI rchan sends its TR event (unmapped index 0xe00 + r) once at a TR's end for EVENT_SIZE 0 and once per ICNT1/2/3 iteration for EVENT_SIZE 1/2/3 (all sent as the TR ends here, the INTA status bit is the same), none with CSF SUPR_EVT and none for a TR answered 03h/04h; a TR a short packet ends or leaves sends all of its events as if full; TI: Table 10-64 and 10.1.3.24 ("if the suppress event bit is not set in the TR"), what a short packet's TRs send is not said; check: map rchan r's event 0xe00 + r with TISCI RM_IRQ_SET to an INTA VINT bit, capture into one type 1 TR with SUPR_EVT and read the VINT status (0x33D00010 + v*0x1000): clear; the same TR without SUPR_EVT: set */
        for (uint64_t e = 0; e < MIN(nev, BC_RX_EVENTS_MAX); e++) {
            bc_rx_tr_event(s, ch);
        }
        if (rt[RT_CTL / 4] & CTL_PAUSE) {
            /* HW-VERIFY(dma): a BCDMA CSI rchan paused by a TR's error (RCFG RX_PAUSE_ON_ERR 1) stops after that TR: the descriptor stays held with its later TRs unrun, the rest of the packet is not written (the CSI_RX_IF frame source has no back-pressure, so the model drops it), and once software writes RCHANRT_CTL without PAUSE the next TR takes the next packet; a descriptor whose last TR failed completes as before; TI: sheet 165 RCFG RX_PAUSE_ON_ERR "1 = Channel will pause and wait for SW to investigate and un-pause the channel", Table 10-97 "Just that TR"; what becomes of the packet in flight is not said; check: capture into a descriptor of two type 1 TRs (TR 0 ICNT0 0, TR 1 ICNT0 1280 ICNT1 1) with RCFG 0x80000400: after a frame RCHANRT_CTL (0x35D00000 + r*0x1000) reads A0000001h, ROCC 0 and TR 1's buffer untouched; write 80000001h: after the next frame ROCC 1 and TR 1's buffer holds line 0 of that frame */
            break;
        }
        if (pkt_end && (ldl_le_p(rec) & TR_FLAG_EOP)) {
            /*
             * The TR marked EOP closes the packet (or the TRs a short
             * packet left): the next TR waits for the next packet.
             */
            break;
        }
    }
    if (rc->tr_idx >= rc->ntr && rc->reload) {
        /* Table 10-42: again from the reload index with the next packet */
        if (rc->reload != TR_RELOAD_FOREVER) {
            rc->reload--;
        }
        rc->tr_idx = MIN(rc->reload_idx, rc->ntr - 1);
    } else if (rc->tr_idx >= rc->ntr) {
        bc_rx_complete(s, ch);
    }
    rt[RT_BCNT / 4] += total;
    rt[RT_SBCNT / 4] += total;
    bc_ring_events(s);
    return true;
}

static const MemoryRegionOps bc_ops = {
    .read = bc_read,
    .write = bc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static const MemoryRegionOps bc_a64k_ops = {
    .read = bc_a64k_read,
    .write = bc_a64k_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void bc_reset(DeviceState *dev)
{
    TIJ784S4BcdmaCsiState *s = TI_J784S4_BCDMA_CSI(dev);

    memset(s->gcfg, 0, sizeof(s->gcfg));
    memset(s->tcfg, 0, sizeof(s->tcfg));
    memset(s->rcfg, 0, sizeof(s->rcfg));
    memset(s->trt, 0, sizeof(s->trt));
    memset(s->rrt, 0, sizeof(s->rrt));
    memset(s->cred, 0, sizeof(s->cred));    /* cred_regs[] resets: 0 */
    memset(s->focc, 0, sizeof(s->focc));
    memset(s->rocc, 0, sizeof(s->rocc));
    memset(s->peer_rt, 0, sizeof(s->peer_rt));
    memset(s->tx_peer_rt, 0, sizeof(s->tx_peer_rt));
    memset(s->ev_level, 0, sizeof(s->ev_level));
    memset(s->hw_idx, 0, sizeof(s->hw_idx));
    memset(s->tx, 0, sizeof(s->tx));
    memset(s->tx_rr, 0, sizeof(s->tx_rr));
    memset(s->rx, 0, sizeof(s->rx));
    for (int i = 0; i < TI_BCDMA_CSI_NUM_EVENTS; i++) {
        s->event[i] = 0xffff;
    }
    for (size_t i = 0; i < ARRAY_SIZE(gcfg_regs); i++) {
        s->gcfg[gcfg_regs[i].off / 4] = gcfg_regs[i].reset;
    }
    for (int j = 0; j < NT; j++) {
        for (size_t i = 0; i < ARRAY_SIZE(tcfg_regs); i++) {
            s->tcfg[j][tcfg_regs[i].off / 4] = tcfg_regs[i].reset;
        }
    }
    for (int j = 0; j < NR; j++) {
        for (size_t i = 0; i < ARRAY_SIZE(rcfg_regs); i++) {
            s->rcfg[j][rcfg_regs[i].off / 4] = rcfg_regs[i].reset;
        }
    }
    for (int j = 0; j < NRING; j++) {
        s->ring[j][0] = ring_regs[0].reset;
        s->ring[j][1] = ring_regs[1].reset;
        s->ring[j][2] = ring_regs[2].reset;
    }
}

static void bc_init(Object *obj)
{
    /* TRM 2.1 sizes (03-2-memory-maps.md l.913, 958-963, 1053) */
    static const uint64_t sizes[TI_BCDMA_NUM_REGIONS + 1] = {
        0x100, NT * 0x100, NR * 0x100, 0x4000, NT * 0x1000, NR * 0x1000,
        0x80000, TI_BCDMA_CSI_NUM_CRED * 8,
    };
    static const uint32_t stride[TI_BCDMA_NUM_REGIONS] = {
        0, 0x100, 0x100, 0x100, 0x1000, 0x1000, RINGRT_STEP,
    };
    TIJ784S4BcdmaCsiState *s = TI_J784S4_BCDMA_CSI(obj);

    for (int i = 0; i < TI_BCDMA_NUM_MMIO; i++) {
        g_autofree char *name = g_strdup_printf("bcdma-csi-%s",
                                                region_name[i]);
        /* ALIAS64K window i: base region i - TI_BCDMA_A64K_FIRST + 1 */
        bool a64k = i >= TI_BCDMA_A64K_FIRST;
        int id = a64k ? i - TI_BCDMA_A64K_FIRST + TI_BCDMA_TCHAN : i;

        s->region[i].s = s;
        s->region[i].id = id;
        s->region[i].stride = a64k ? stride[id] : 0;
        memory_region_init_io(&s->region[i].mr, obj,
                              a64k ? &bc_a64k_ops : &bc_ops, &s->region[i],
                              name, a64k ? sizes[id] * 16 : sizes[i]);
        sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->region[i].mr);
    }
    object_property_add_link(obj, "inta", TYPE_TI_K3_INTA,
                             (Object **)&s->inta,
                             qdev_prop_allow_set_link_before_realize,
                             OBJ_PROP_LINK_STRONG);
}

static void bc_realize(DeviceState *dev, Error **errp)
{
    TIJ784S4BcdmaCsiState *s = TI_J784S4_BCDMA_CSI(dev);

    s->tx_bh = qemu_bh_new_guarded(bc_tx_run, s, &dev->mem_reentrancy_guard);
}

static const VMStateDescription vmstate_bc_tx = {
    .name = TYPE_TI_J784S4_BCDMA_CSI "/tx",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(busy, TIBcdmaTxChan),
        VMSTATE_UINT64(desc, TIBcdmaTxChan),
        VMSTATE_UINT32(ntr, TIBcdmaTxChan),
        VMSTATE_UINT32(recsz, TIBcdmaTxChan),
        VMSTATE_UINT32(tr_idx, TIBcdmaTxChan),
        VMSTATE_UINT32(tr_reload, TIBcdmaTxChan),
        VMSTATE_UINT32(tr_reload_idx, TIBcdmaTxChan),
        VMSTATE_UINT64(tr_done, TIBcdmaTxChan),
        VMSTATE_UINT64_ARRAY(tr_allow, TIBcdmaTxChan, 2),
        VMSTATE_UINT32_ARRAY(trig_cnt, TIBcdmaTxChan, 3),
        VMSTATE_UINT8(tr_err, TIBcdmaTxChan),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_bc_rx = {
    .name = TYPE_TI_J784S4_BCDMA_CSI "/rx",
    .version_id = 4,
    .minimum_version_id = 4,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(busy, TIBcdmaRxChan),
        VMSTATE_UINT64(desc, TIBcdmaRxChan),
        VMSTATE_UINT32(ntr, TIBcdmaRxChan),
        VMSTATE_UINT32(recsz, TIBcdmaRxChan),
        VMSTATE_UINT32(tr_idx, TIBcdmaRxChan),
        VMSTATE_UINT32(reload, TIBcdmaRxChan),
        VMSTATE_UINT32(reload_idx, TIBcdmaRxChan),
        VMSTATE_UINT32_ARRAY(trig_cnt, TIBcdmaRxChan, 3),
        VMSTATE_UINT64(tr_done, TIBcdmaRxChan),
        VMSTATE_UINT64_ARRAY(tr_allow, TIBcdmaRxChan, 2),
        VMSTATE_UINT32(tr_resp, TIBcdmaRxChan),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_bc = {
    .name = TYPE_TI_J784S4_BCDMA_CSI,
    .version_id = 7,
    .minimum_version_id = 7,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(gcfg, TIJ784S4BcdmaCsiState, 0x40),
        VMSTATE_UINT32_2DARRAY(tcfg, TIJ784S4BcdmaCsiState, NT, 0x40),
        VMSTATE_UINT32_2DARRAY(rcfg, TIJ784S4BcdmaCsiState, NR, 0x40),
        VMSTATE_UINT32_2DARRAY(ring, TIJ784S4BcdmaCsiState, NRING, 3),
        VMSTATE_UINT32_2DARRAY(trt, TIJ784S4BcdmaCsiState, NT, 0x400),
        VMSTATE_UINT32_2DARRAY(rrt, TIJ784S4BcdmaCsiState, NR, 0x400),
        VMSTATE_UINT32_2DARRAY(cred, TIJ784S4BcdmaCsiState,
                               TI_BCDMA_CSI_NUM_CRED, 2),
        VMSTATE_UINT32_ARRAY(focc, TIJ784S4BcdmaCsiState, NRING),
        VMSTATE_UINT32_ARRAY(rocc, TIJ784S4BcdmaCsiState, NRING),
        VMSTATE_UINT32_2DARRAY(peer_rt, TIJ784S4BcdmaCsiState,
                               TI_BCDMA_CSI_NUM_PEERS, 16),
        VMSTATE_UINT32_2DARRAY(tx_peer_rt, TIJ784S4BcdmaCsiState,
                               TI_BCDMA_CSI_NUM_TX_PEERS, 16),
        VMSTATE_UINT32_ARRAY(event, TIJ784S4BcdmaCsiState,
                             TI_BCDMA_CSI_NUM_EVENTS),
        VMSTATE_UINT8_ARRAY(ev_level, TIJ784S4BcdmaCsiState,
                            TI_BCDMA_CSI_NUM_EVENTS),
        VMSTATE_UINT32_ARRAY(hw_idx, TIJ784S4BcdmaCsiState, NRING),
        VMSTATE_STRUCT_ARRAY(tx, TIJ784S4BcdmaCsiState, NT, 1,
                             vmstate_bc_tx, TIBcdmaTxChan),
        VMSTATE_UINT8_ARRAY(tx_rr, TIJ784S4BcdmaCsiState, TI_BCDMA_TX_BINS),
        VMSTATE_STRUCT_ARRAY(rx, TIJ784S4BcdmaCsiState, NR, 1,
                             vmstate_bc_rx, TIBcdmaRxChan),
        VMSTATE_END_OF_LIST()
    },
};

static const Property bc_props[] = {
    DEFINE_PROP_UINT32("tisci-dev-id", TIJ784S4BcdmaCsiState, tisci_dev_id,
                       281),
    DEFINE_PROP_UINT32("navss-dev-id", TIJ784S4BcdmaCsiState, navss_dev_id,
                       280),
    DEFINE_PROP_UINT32("inta-dev-id", TIJ784S4BcdmaCsiState, inta_dev_id,
                       321),
};

static void bc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_props(dc, bc_props);

    device_class_set_legacy_reset(dc, bc_reset);
    dc->realize = bc_realize;
    dc->vmsd = &vmstate_bc;
    dc->desc = "TI J784S4 BCDMA CSI register stub";
}

static const TypeInfo bc_info = {
    .name = TYPE_TI_J784S4_BCDMA_CSI,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIJ784S4BcdmaCsiState),
    .instance_init = bc_init,
    .class_init = bc_class_init,
};

static void bc_register_types(void)
{
    type_register_static(&bc_info);
}

type_init(bc_register_types)
