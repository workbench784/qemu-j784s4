/*
 * TI K3 ring accelerator (classic RINGACC), as on the J784S4 NAVSS
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - TI's J784S4 TRM SPRUJ52E (revised September 2025), §10.2.4: ring
 *   modes (§10.2.4.2.2.1), the 4 KiB FIFO window of each ring with its
 *   512-byte head, tail and peek-head spaces and right-justified data
 *   (Table 10-121), push, pop and doorbell sequences (§10.2.4.2.2.4-8),
 *   mismatched element sizes (§10.2.4.2.2.9), up and down events
 *   (§10.2.4.2.3), bus errors (§10.2.4.2.4), monitors and the overflow
 *   ring (§10.2.4.2.5.1-5); §10.2.5.2, the proxy (states, writes, reads,
 *   errors, events); the memory map (NAVSS0_UDMASS_RINGACC0_CFG_RT
 *   0x3c000000, SRC_FIFOS 0x38000000, CFG 0x31080000, GCFG 0x31160000,
 *   ISC 0x45870000 32 KB, MCU ISC 0x45820000 16 KB).
 * - Register resets and fields: the register spreadsheet
 *   J784S4_Registers_Public_20250808.xlsx, sheets 201/202 (RINGACC: RT DB
 *   0x10, OCC 0x18, INDX 0x1c, HWOCC 0x20, HWINDX 0x24, all 0; GCFG
 *   REVISION 0x663C0101, OVRFLOW 0, ERROR_EVT 0xffff, ERROR_LOG PUSH 31,
 *   QUEUE 15:0; MON_CONTROL EVT/SOURCE/MODE and the DATA0/1 meaning per
 *   mode; ISC RING_CONTROL/CONTROL2) and 192/193 (proxy: PID 0x66349100,
 *   CONFIG 0x40, GLB_EVT, PROXY_CTL, PROXY_STATUS.ERROR, PROXY_EVT_REG).
 *   Writing RING_BA_LO, RING_BA_HI or RING_SIZE resets that ring.
 * - How Linux uses it: Linux drivers/soc/ti/k3-ringacc.c (TI 11.02.18),
 *   read as a reference only (nothing copied): message-mode rings pushed
 *   by an 8-byte memcpy_toio to tail + 0x1f8 and popped by memcpy_fromio
 *   from head + 0x1f8 (larger elements only through a proxy); OCC bits
 *   20:0; ring-mode doorbells of +n / -n, the count a signed 8-bit field
 *   (sheet 200 RINGRT_DB_j ENTRY_CNT); a DMA ring reset by rewriting SIZE;
 *   the proxy's PROXY_CTL (queue, mode, ELSIZE) then the element's bytes
 *   at data + 512 - size. Ring configuration comes from the firmware
 *   (TISCI RM_RING_CFG), here ti_k3_ringacc_ring_cfg() from the DMSC model.
 *
 * What is modelled
 * ----------------
 * - num-rings rings, each with base (48 bits), count (20 bits), mode,
 *   element size 4 << size bytes (4..256), order id, virtid, asel (stored,
 *   not used), event (reset 0xffff, no event), occupancy, two indices.
 * - Ring memory is guest memory at the base, by address_space_memory
 *   with memory-only attributes and the ring accelerator's Route ID; or,
 *   with the "dst-memory" link set, by the DST port's own view, which the
 *   SoC gives the memories only the ring accelerator reaches (TRM
 *   SPRUJ52E 10.2.4.1.3, Table 10-118: the MSRAMs "accessible only from
 *   the ring accelerator (DST port)").
 * - Every bus access to a ring's FIFO window is one operation (TRM
 *   10.2.4.2.2.4-9): a write inside the element (the last element-size
 *   bytes of a 512-byte space) is a push that stores only the written
 *   bytes at their place in the element, a read is a pop that returns the
 *   accessed bytes; index and occupancy move by one either way. An access
 *   that starts before the element ("more data") is ignored (a read gives
 *   0s); an 8-byte-element ring accepts up to 8 more bytes before its
 *   element and drops them (an access wholly inside them does nothing).
 * - Head space: read pops the head (all modes), write pushes at the head
 *   (not ring mode); tail space: write pushes at the tail (all modes),
 *   read pops the tail (not ring mode); peek head: read without pop (not
 *   ring mode), writes ignored; peek tail and above: reserved. In ring
 *   mode the bus side works at HWINDX (pushes and pops alike, TRM
 *   10.2.4.2.2.4/5) and INDX follows the doorbells only
 *   (10.2.4.2.2.1.6); in the other modes INDX is the read index and
 *   HWINDX the write index.
 * - Ring mode doorbells: the signed count added to the occupancy, INDX
 *   moved by its magnitude; one that would take the occupancy below 0 or
 *   above the count is a guest error and ignored.
 * - Credentials mode (10.2.4.2.2.1.3): each operation takes two elements
 *   of storage, the message in element 2k and the credentials word in
 *   element 2k + 1; OCC, INDX and HWINDX count operations (capacity
 *   SIZE / 2). The credentials word is the word just before the message
 *   in the window: a write that covers it stores it, a read that covers
 *   it returns it; a push without it stores 0 (TI calls such a write
 *   illegal; taken, -d guest_errors).
 * - Overflow (10.2.4.2.5.5, GCFG_OVRFLOW, 0xffff off): a push to a full
 *   ring puts the push data and then the full ring's number, as two
 *   elements, on the overflow ring, if that ring is configured, not the
 *   full ring itself and has room for both; else the data is lost. Guest,
 *   proxy and hardware-side pushes alike.
 * - Bus errors (10.2.4.2.4): a ring memory access that fails on a legal
 *   push or pop (not a peek) captures ERROR_LOG (PUSH, QUEUE) if none is
 *   pending and sends an up event to GCFG_ERROR_EVT (0xffff: none); a
 *   read of ERROR_LOG with a log pending sends the down event and lets a
 *   new error be captured (the content stays).
 * - Monitors (10.2.4.2.5.1-4, 32 of them): mode 1 statistics (DATA0
 *   pushes, DATA1 pops of the queue, bus operations of the guest, the
 *   proxy and the hardware side; cleared when read), mode 2 thresholds
 *   (DATA0 low, DATA1 high, R/W; the up event while the occupancy is
 *   below low or above high, "a threshold is broken", the down event
 *   when it is back within them), mode 3 watermarks
 *   (loaded with the current occupancy at set-up and when read), mode 4
 *   starvation (DATA0 counts pops of the empty queue, cleared when read).
 * - OCC and HWOCC both read the occupancy (no memory latency here).
 * - Events: an up event (0 -> >0) and a down event (>0 -> 0) to the linked
 *   INTA at the ring's event number, from every path; with the SoC's
 *   event route set (ti_k3_ringacc_set_route()), to the INTA whose global
 *   event range holds the number (TI's PDK maps the rings of either ring
 *   accelerator to the MCU INTA when it runs on the MCU R5F cluster 0 and
 *   to the main INTA elsewhere: drv/udma/soc/j784s4/udma_soc.c
 *   Udma_initDrvHandle(); TI Linux maps both to the main INTA).
 * - GCFG: REVISION at 0x0 read-only, TRACE_CTL, OVRFLOW, ERROR_EVT
 *   stored, ERROR_LOG as above; proxy GCFG: PID 0x0, CONFIG 0x4 read-only,
 *   GLB_EVT stored (register workbook sheets 192/193, 200/201).
 * - CFG (0x100 per ring): RING_BA_LO/HI, RING_SIZE, RING_EVENT and
 *   RING_ORDERID as views of the ring state the DMSC's RM_RING_CFG and
 *   event map set; a write acts as that message would; a write of BA_LO,
 *   BA_HI or SIZE (and an RM_RING_CFG with any of them valid) resets the
 *   ring (occupancy and indices 0).
 * - ISC (sysbus region 9, 0x20 per ring): RING_CONTROL_j (NOPRIV, PRIV,
 *   PASS, NONSEC, SEC, PRIV_ID, LOCK W1TS, ENABLE) and RING_CONTROL2_j
 *   (PASS_V, ATYPE, VIRTID) stored; once LOCK is set neither register of
 *   that ring can be changed until reset.
 * - Credentials (10.2.4.2.2.4-8): a ring memory access keeps the command
 *   attributes of the push or pop that caused it (a FIFO window access,
 *   a proxy's target burst): its Priv-ID, secure and privilege as the
 *   firewalls see the pusher (ti_k3_ringacc_set_creds()); only address
 *   and Route ID are replaced. With the ring's ISC region enabled
 *   (RING_CONTROL ENABLE 0xA) the ISC replaces them as its fields say
 *   (PRIV_ID unless PASS, SEC/NONSEC, PRIV/NOPRIV), for hardware-side
 *   pushes and pops (the UDMAP) on the ring accelerator's own.
 * - The 64 proxies (10.2.5.2), each with its own 256-byte buffer in
 *   PROXY_BUF DATA_j (proxy p: words 64p..64p+63, message byte 0 at the
 *   buffer's byte 0) and the states idle, write and read. PROXY_CTL is
 *   latched at the first data access of a message. Data accesses of 1, 2,
 *   4 or 8 bytes; a write stores just its enabled bytes at their place in
 *   the buffer (10.2.5.2.6.1), a read returns just the bytes it accesses
 *   (10.2.5.2.6.2). Writes are buffered;
 *   the write covering the window's last byte sends the whole element of
 *   ELSIZE bytes to the queue as one push (mode 0 head, 1 tail). The first
 *   read pops (or, mode 2, peeks) one whole element into the buffer, later
 *   reads come from the buffer, the read covering the last byte ends the
 *   message. An element size other than the ring's follows the ring's own
 *   rule (less: a partial element; more: ignored by the ring).
 * - Proxy errors (10.2.5.2.6, .8, .9): PROXY_CTL changed in the middle of
 *   a message, a read in write state or a write in read state, ELSIZE 7
 *   (512 bytes, beyond the 256-byte buffer), a data access before the
 *   element (and its credentials word for a credentials-mode queue), a
 *   queue number beyond num-rings or MODE 3 (peek tail, not in this
 *   device): PROXY_STATUS.ERROR set, the buffer flushed, no target
 *   access, the proxy idle.
 * - Permission inheritance (10.2.5.2.7): a proxy's target burst (the push
 *   the final byte write sends, the pop or peek of the first read) carries
 *   that host access's attributes (secure, privilege, debug, the master
 *   and so its Priv-ID) to the queue's FIFO window, where the SoC's
 *   firewalls check it as the host's (ti_k3_ringacc_set_target_check():
 *   on J784S4 the FIFO firewalls 4128/4160, MCU 6272/6288). A refused
 *   burst leaves the queue as it is, logged by that firewall.
 * - Debug reads (MemTxAttrs.debug: gdbstub, the monitor; TI's emudbg) have
 *   no side effect (TRM 10.2.4.2.4, 10.2.4.2.5.6, 10.2.5.2.10): one of a
 *   FIFO window reads the element a read there would pop or peek and
 *   leaves the ring (occupancy, indices, events, monitors, trace, error
 *   log) as it is; one of a proxy's data reads its buffer, never the
 *   target, and leaves the proxy's state as it is.
 * - Reset: every ring unconfigured (count 0), event 0xffff, proxies idle.
 *
 * Not modelled, or inferred
 * -------------------------
 * - Inferred: the layout of a credentials-mode operation (message in
 *   element 2k, credentials word at the start of element 2k + 1) and the
 *   credentials word's content (the word the pusher wrote; TI gives no
 *   layout); that OCC and the indices count operations there.
 * - Inferred: the overflow ring's first element is the push data at its
 *   place in the element, zero-filled, the second the ring number in its
 *   first word, zero-filled; a hardware-side push still fails.
 * - Inferred: monitor statistics count successful pushes and pops and
 *   the elements of ring-mode doorbells (+n writes, -n reads), not pushes
 *   to a full ring; starvation counts pops, not
 *   peeks, and sends an up event at a starvation and the down event when
 *   DATA0 is read; the watermark monitor sends no event; a mode or queue
 *   write sets a monitor up again (counts cleared, watermarks loaded) and
 *   ends a pending event with its down event. SOURCE other than 0
 *   (reserved on this device) is taken as the element count, -d unimp.
 * - Inferred, "error mode" (10.2.5.2.8): while PROXY_STATUS.ERROR is set
 *   the proxy ignores data accesses (writes dropped, reads 0) until
 *   software writes ERROR back to 0. The proxy error event follows
 *   STATUS.ERROR: an up event to PROXY_EVT_REG_j and to GLB_EVT ERR_EVENT
 *   (each unless 0xffff) when it is set, the down event when software
 *   clears it.
 * - Not proxy errors by TI's list: a push to a full ring, a pop of an
 *   empty one (the ring's own handling: overflow, zeros), an unconfigured
 *   queue (the ring ignores the access).
 * - Inferred: 0x20 per ISC region is read from the region sizes (32 KB
 *   for 1024 rings, 16 KB for 286). The ISC's VIRTID, ATYPE and PASS_V
 *   (RING_CONTROL2) are stored only: QEMU accesses carry no virt ID.
 * HW-VERIFY(dma): credentials mode stores the message in element 2k and the pusher's credentials word at the start of element 2k+1, OCC and the indices count operations; TI: 10.2.4.2.2.1.3 "two elements of storage", layout and credentials content silent; check: RING_SIZE QMODE 2 ELSIZE 0, two 4-byte tail pushes at 0x38000000 + ring*0x1000 + 0x3fc, dump ring memory, read RINGRT_OCC/INDX/HWINDX
 * HW-VERIFY(dma): an overflow puts the push data (zero-filled to the overflow ring's element) and then the full ring's number on the GCFG_OVRFLOW ring (reset 0: ring 0); TI: 10.2.4.2.5.5 "first the push data, and then the ring number", element format silent; check: fill a 2-element message ring, push once more, pop twice from the overflow ring
 * HW-VERIFY(dma): monitor statistics count bus pushes and pops and the elements of ring-mode doorbells; each MON_DATA register is cleared (watermark: reloaded) by its own read; a starvation sends an up event and the read of DATA0 the down event; TI: 10.2.4.2.5.2-4 "cleared when the monitor value is read", events for modes other than thresholds silent; check: MON_CONTROL mode 1/3/4 at 0x32000000 + m*0x1000 on a ring, push/pop/doorbell, read DATA0 then DATA1 twice
 * HW-VERIFY(dma): after a proxy error the proxy ignores data accesses until software writes PROXY_STATUS.ERROR to 0, and the error event is level-like (down event at the clear); TI: 10.2.5.2.6 "goes back to idle state" against 10.2.5.2.8 "error mode", event polarity silent; check: proxy 0x33000000 + p*0x1000: write half a 16-byte message, change PROXY_CTL, write the other half, read STATUS and both rings' OCC
 * HW-VERIFY(dma): a write of RING_BA_LO or RING_BA_HI alone resets the ring, also from TISCI RM_RING_CFG with only the address valid; TI: workbook RING_BA_LO/HI "A write to this register will reset the associated ring", the firmware's write order silent; check: push to a message ring, RM_RING_CFG valid_params 0x1, read RINGRT_OCC
 * HW-VERIFY(dma): the ISC registers are 0x20 apart per ring, LOCK freezes both of that ring's registers, and software can write them (no firewall to DMSC only); TI: workbook RINGACC0_ISC RING_CONTROL_j "+ formula", Table 2-1 region sizes; check: write/read 0x45870000 and 0x45870020 from A72 EL1
 * - QM mode (refused by ti_k3_ringacc_ring_cfg(); "no longer supported in
 *   this device"), the trace buffer's flow control and the time field
 *   (see Tracing below), order ids (stored: QEMU's bus has no order id),
 *   virtualisation, asel, the ring update port, memory latency (the
 *   hardware and software occupancies are one), the virtual alias
 *   regions.
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/host-utils.h"
#include "hw/core/qdev-properties.h"
#include "hw/dma/ti-k3-ringacc.h"
#include "hw/misc/ti-k3-routeid.h"
#include "hw/intc/ti-k3-inta.h"
#include "migration/vmstate.h"
#include "system/dma.h"
#include "trace.h"

#define TI_K3_RINGACC_MAX_RINGS     1024
#define TI_K3_RING_STRIDE           0x1000
#define TI_K3_RING_CFG_STRIDE       0x100
#define TI_K3_RING_FIFO_WINDOW      0x200
#define TI_K3_RING_FIFO_HEAD        0x000
#define TI_K3_RING_FIFO_TAIL        0x200
#define TI_K3_RING_FIFO_PEEK_HEAD   0x400
#define TI_K3_RING_RT_DB            0x10
#define TI_K3_RING_RT_OCC           0x18
#define TI_K3_RING_RT_INDX          0x1c
#define TI_K3_RING_RT_HWOCC         0x20
#define TI_K3_RING_RT_HWINDX        0x24
#define TI_K3_RING_COUNT_MASK       0xfffffU
#define TI_K3_RING_MAX_ELEM         256
#define TI_K3_RING_SIZE_MAX         6
#define TI_K3_RINGACC_GCFG_SIZE     0x400
#define TI_K3_RINGACC_PROXY_GCFG_SIZE 0x100
#define TI_K3_RINGACC_PROXY_TARGET_SIZE 0x40000
#define TI_K3_RINGACC_PROXIES       64      /* TRM Table 10-126 */
#define TI_K3_RINGACC_PROXY_STEP    0x1000
#define TI_K3_RINGACC_PROXY_CTL     0x000
#define TI_K3_RINGACC_PROXY_STATUS  0x004
#define TI_K3_RINGACC_PROXY_DATA    0x200
#define TI_K3_RINGACC_PROXY_ERROR   (1U << 31)
#define TI_K3_RINGACC_PROXY_BUF_WORDS 4096  /* BUF DATA_j, j = 0 to 4095 */
#define TI_K3_RINGACC_PROXY_BUF_BYTES 256   /* per proxy, Table 10-126 */
#define TI_K3_RINGACC_MONITORS      32      /* TRM Table 10-117 */
#define TI_K3_RINGACC_MON_STEP      0x1000  /* TRM memory map: 128 KB / 32 */
#define TI_K3_RINGACC_EVT_STEP      0x1000  /* TRM memory map: 256 KB / 64 */
#define TI_K3_RINGACC_ISC_STEP      0x20    /* 32 KB / 1024 rings */
#define TI_K3_RING_CFGR_BA_LO        0x40
#define TI_K3_RING_CFGR_BA_HI        0x44
#define TI_K3_RING_CFGR_SIZE         0x48
#define TI_K3_RING_CFGR_EVENT        0x4c
#define TI_K3_RING_CFGR_ORDERID      0x50
#define TI_K3_RINGACC_TRACE_CTL     0x10
#define TI_K3_TRACE_EN              (1U << 31)
#define TI_K3_TRACE_ALL_QUEUES      (1U << 30)
#define TI_K3_TRACE_MSG             (1U << 29)
#define TI_K3_TRACE_PUSH            1       /* msgtype, Table 10-122 */
#define TI_K3_TRACE_POP             2       /* Table 10-123 */
#define TI_K3_TRACE_PEEK            3       /* Table 10-124 */
#define TI_K3_TRACE_HEADER          0x009   /* "Standard Trace Header" */
#define TI_K3_RINGACC_TRACE_WORDS   (2 + TI_K3_RING_MAX_ELEM / 4 + 1)
#define TI_K3_RINGACC_OVRFLOW       0x20
#define TI_K3_RINGACC_ERROR_EVT     0x40
#define TI_K3_RINGACC_ERROR_LOG     0x44
#define TI_K3_RINGACC_ERROR_LOG_PUSH (1U << 31)

/* MON_CONTROL.MODE (sheet 201) */
#define TI_K3_MON_OFF               0
#define TI_K3_MON_STATS             1
#define TI_K3_MON_THRESHOLD         2
#define TI_K3_MON_WATERMARK         3
#define TI_K3_MON_STARVATION        4

/* RING_CONTROL_j: NOPRIV, PRIV, PASS, NONSEC, SEC, PRIV_ID, LOCK, ENABLE */
#define TI_K3_ISC_CTL_MASK          0x0f3fff1fU
#define TI_K3_ISC_CTL_LOCK          (1U << 4)
#define TI_K3_ISC_CTL2_MASK         0xbfff0000U  /* PASS_V, ATYPE, VIRTID */
#define TI_K3_ISC_CTL2_VIRTID       0x0fff0000U
/* RING_ORDERID_j (sheet 201): REPLACE 4, ORDERID 3:0 */
#define TI_K3_RING_ORDERID_REPLACE  (1U << 4)
#define TI_K3_RING_ORDERID_ID       0xfU

/* Proxy states (TRM 10.2.5.2.4) */
enum {
    TI_K3_PROXY_IDLE,
    TI_K3_PROXY_WRITE,
    TI_K3_PROXY_READ,
};

typedef struct TIK3Ring {
    uint64_t base;
    uint32_t count;
    uint32_t occ;
    uint32_t indx;      /* message: read index; ring: software index */
    uint32_t hwindx;    /* message: write index; ring: hardware index */
    uint16_t event;
    uint16_t virtid;
    uint8_t mode;
    uint8_t size;
    uint8_t order_id;
    uint8_t asel;
    bool bus_err_logged;    /* once per ring until its base changes */
} TIK3Ring;

struct TIK3RingaccState {
    SysBusDevice parent_obj;

    MemoryRegion rt;
    MemoryRegion fifos;
    MemoryRegion proxy_gcfg;
    MemoryRegion proxy_target;
    MemoryRegion cfg;
    MemoryRegion gcfg;
    MemoryRegion proxy_buf;
    MemoryRegion mon;
    MemoryRegion proxy_evt;
    MemoryRegion isc;

    /* Properties and links */
    uint32_t num_rings;
    uint16_t tisci_dev_id;
    uint16_t route_id;          /* "route-id": TI Route ID, 0 none */
    char *route_name;           /* "route-name": the master's TI name */
    uint32_t revision;
    uint32_t proxy_pid;
    uint32_t proxy_config;
    TIK3IntaState *inta;
    MemoryRegion *dst_mr;       /* "dst-memory": DST port view, or NULL */
    AddressSpace dst_as;
    AddressSpace *dst;          /* ring memory: &dst_as or system memory */
    TIK3RingEventRoute *route;
    void *route_opaque;
    TIK3RingTargetCheck *target_check;  /* the proxies' target firewalls */
    void *target_check_opaque;
    hwaddr target_fifo_base;
    TIK3RingCreds *creds;               /* the pusher's credentials */
    void *creds_opaque;
    bool host_valid;                    /* host: this push's or pop's */
    TIK3CbassIscAttrs host;

    TIK3RingNotify *notify;
    void *notify_opaque;

    /* State */
    TIK3Ring *rings;
    /* GCFG (sheet 200/201) and the proxy (sheet 192/193) */
    uint32_t trace_ctl;
    uint32_t ovrflow;
    uint32_t error_evt;
    uint32_t error_log;
    bool error_pending;
    uint32_t glb_evt;
    uint32_t proxy_ctl[TI_K3_RINGACC_PROXIES];
    uint32_t proxy_status[TI_K3_RINGACC_PROXIES];
    uint32_t proxy_buf_data[TI_K3_RINGACC_PROXY_BUF_WORDS];
    uint8_t proxy_state[TI_K3_RINGACC_PROXIES];
    uint32_t proxy_latch[TI_K3_RINGACC_PROXIES];  /* PROXY_CTL of the message */
    uint32_t proxy_cred[TI_K3_RINGACC_PROXIES];   /* its credentials word */
    bool trace_logged;
    TIK3RingTraceSink *trace_sink;
    void *trace_opaque;
    uint32_t trace_msg[TI_K3_RINGACC_TRACE_WORDS];  /* the last message */
    uint32_t trace_len;                             /* its words */
    uint32_t trace_count;                           /* messages sent */
    uint32_t mon_regs[TI_K3_RINGACC_MONITORS][4];
    bool mon_up[TI_K3_RINGACC_MONITORS];          /* event sent up */
    uint32_t proxy_evt_reg[TI_K3_RINGACC_PROXIES];
    bool mon_src_logged;
    uint32_t isc_ctl[TI_K3_RINGACC_MAX_RINGS];
    uint32_t isc_ctl2[TI_K3_RINGACC_MAX_RINGS];
};

static uint32_t ti_k3_ring_elem(const TIK3Ring *r)
{
    return 4U << r->size;
}

static bool ti_k3_ring_cred(const TIK3Ring *r)
{
    return r->mode == TI_K3_RING_MODE_CREDENTIALS;
}

/* Operations the ring holds: credentials mode takes two elements each. */
static uint32_t ti_k3_ring_cap(const TIK3Ring *r)
{
    return ti_k3_ring_cred(r) ? r->count / 2 : r->count;
}

/* Address of operation slot @idx (its message element). */
static hwaddr ti_k3_ring_addr(const TIK3Ring *r, uint32_t idx)
{
    return r->base + (hwaddr)idx * ti_k3_ring_elem(r) *
                     (ti_k3_ring_cred(r) ? 2 : 1);
}

static void ti_k3_ringacc_send(TIK3RingaccState *s, uint32_t evt, bool up)
{
    if (evt != TI_K3_EVENT_NONE && s->route) {
        s->route(s->route_opaque, evt, up);
    } else if (evt != TI_K3_EVENT_NONE && s->inta) {
        ti_k3_inta_event(s->inta, evt, up);
    }
}

/*
 * Ring memory, memory only: ring pushes and pops run from UDMAP and CPSW
 * transfers, under their re-entrancy guards, not this device's. With the
 * ring accelerator's Route ID ("route-id"; 0: none): on the J784S4
 * RINGACC0.DST 200 (main, TRM SPRUJ52E Table 5-72), 3624 (MCU, Table 5-75
 * and the appendix's Route ID sheet). False on a bus error.
 */
static bool ti_k3_ring_mem(TIK3RingaccState *s, uint32_t n, hwaddr addr,
                           uint8_t *elem, uint32_t len, bool is_write)
{
    MemTxAttrs attrs = { .memory = true };
    MemTxResult r;

    if (!len) {
        return true;
    }
    if (s->route_id) {
        attrs = ti_k3_routeid_attrs(attrs, s->route_id);
        /* HW-VERIFY(navss): a ring memory access carries its ring number as the channel ID a DMSC-side ISC region in channel mode (CH_MODE 1, START_ADDRESS_L 11:0) matches; TI: TRM SPRUJ52E 3.2.3.1 and the MODSS sheet give CH_MODE "match a channel ID instead of an address range", silent on which channel number a RINGACC0.DST access carries; check: on the EVM from TIFS-privileged code MCU firewall 1050 region 1 for Priv-ID 0x55 only over MCU MSRAM, ring 100 based at 0x41C10000, 0x45818810 = 100 (START_ADDRESS_L), 0x45818800 = 0x552A (CH_MODE, ENABLE Ah, PRIV_ID 0x55), push one element by a CPU write to 0x2B0643F8: the element lands if the channel is the ring number; then START_ADDRESS_L = 101: blocked, DATA2 PRIV_ID 0x52 */
        if (n < 0x200) {
            attrs = ti_k3_routeid_chan_attrs(attrs, n);
        }
    }
    if (s->route_id && s->creds && n < s->num_rings) {
        uint32_t ctl = s->isc_ctl[n];
        bool isc = (ctl & 0xf) == 0xa;
        TIK3CbassIscAttrs c = s->host;
        bool have = s->host_valid;

        /* HW-VERIFY(dma): a ring memory access keeps the pusher's (popper's) Priv-ID, secure and privilege, and an enabled ring ISC region (RING_CONTROL ENABLE 0xA) replaces them as the CBASS ISCs do (PRIV_ID unless PASS, SEC 0xA / NONSEC, PRIV / NOPRIV), also for UDMAP-side pushes on the ring accelerator's own (Priv-ID 74 main, 82 MCU); TI: TRM 10.2.4.2.2.4-8 "unaltered remainder of command attributes", the workbook's RINGACC0_ISC RING_CONTROL fields; whether the ISC applies to UDMAP-side accesses is not said; check: ring r based in NAVSS0 MSRAM 0x30000000, firewall 4161 region 0 for Priv-ID 1 NS supervisor only, push from A72 Linux user space (devmem through a proxy): the ring memory keeps 0; then RING_CONTROL_r (0x45870000 + r*0x20) = 0x0100010A and push again: the element lands */
        if (!have && isc) {
            have = s->creds(s->creds_opaque, attrs, is_write, addr, &c);
        }
        if (have) {
            if (isc) {
                ti_k3_isc_ctl_apply(ctl, &c);
            }
            attrs = ti_k3_routeid_creds_attrs(attrs, s->route_id, c.privid,
                                              c.secure, c.priv);
        }
    }

    r = is_write ?
        dma_memory_write(s->dst, addr, elem, len, attrs) :
        dma_memory_read(s->dst, addr, elem, len, attrs);
    if (r == MEMTX_OK) {
        return true;
    }
    /*
     * Ring memory is memory only: a ring base aimed at a register block
     * or a hole is refused in system/physmem.c before any device, so no
     * CBASS null error names the master; this line does (review
     * m17fixmerge S5), once per ring until its base changes (every push
     * and pop would repeat it).
     */
    if (n < s->num_rings && !s->rings[n].bus_err_logged) {
        s->rings[n].bus_err_logged = true;
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: ring %u: bus "
                      "error %s ring memory at 0x%" HWADDR_PRIx
                      " by %s (route %u)%s (logged once per ring until "
                      "its base changes)\n",
                      s->tisci_dev_id, n,
                      is_write ? "writing" : "reading", addr,
                      s->route_name ? s->route_name : "the ring "
                      "accelerator", s->route_id,
                      r == MEMTX_ACCESS_ERROR ?
                      ", refused: not RAM" : "");
    }
    if (!is_write) {
        memset(elem, 0, len);
    }
    return false;
}

/*
 * The push or pop by a host access with @attrs at FIFO window offset @a
 * starts: its credentials go with its ring memory accesses until
 * ti_k3_ring_host_end().
 */
static void ti_k3_ring_host_begin(TIK3RingaccState *s, MemTxAttrs attrs,
                                  bool write, hwaddr a)
{
    s->host_valid = s->creds && !attrs.debug &&
                    s->creds(s->creds_opaque, attrs, write,
                             s->target_fifo_base + a, &s->host);
}

static void ti_k3_ring_host_end(TIK3RingaccState *s)
{
    s->host_valid = false;
}

/*
 * TRM 10.2.4.2.4: a bus error on a legal push or pop is logged if no log
 * is pending, with an up event to GCFG_ERROR_EVT.
 */
static void ti_k3_ring_bus_error(TIK3RingaccState *s, uint32_t n, bool push)
{
    if (s->error_pending) {
        return;
    }
    s->error_log = (push ? TI_K3_RINGACC_ERROR_LOG_PUSH : 0) | (n & 0xffff);
    s->error_pending = true;
    trace_ti_k3_ringacc_bus_error(s->tisci_dev_id, n, push);
    ti_k3_ringacc_send(s, s->error_evt, true);
}

/* Monitors (TRM 10.2.4.2.5.1-4) */

static uint32_t ti_k3_mon_mode(TIK3RingaccState *s, uint32_t m)
{
    return s->mon_regs[m][0] & 7;
}

static uint32_t ti_k3_mon_evt(TIK3RingaccState *s, uint32_t m)
{
    return s->mon_regs[m][0] >> 16;
}

static uint32_t ti_k3_mon_occ(TIK3RingaccState *s, uint32_t m)
{
    uint32_t q = s->mon_regs[m][1];

    return q < s->num_rings ? s->rings[q].occ : 0;
}

static void ti_k3_mon_event(TIK3RingaccState *s, uint32_t m, bool up)
{
    if (s->mon_up[m] == up) {
        return;
    }
    s->mon_up[m] = up;
    trace_ti_k3_ringacc_mon_event(s->tisci_dev_id, m, ti_k3_mon_evt(s, m),
                                  up);
    ti_k3_ringacc_send(s, ti_k3_mon_evt(s, m), up);
}

/* The data source (the element count) of monitor @m is now @occ. */
static void ti_k3_mon_level(TIK3RingaccState *s, uint32_t m, uint32_t occ)
{
    uint32_t *d = s->mon_regs[m];

    switch (ti_k3_mon_mode(s, m)) {
    case TI_K3_MON_THRESHOLD:
        /*
         * HW-VERIFY(dma): a threshold monitor's event is up while the source is below DATA0 (low) or above DATA1 (high) and goes down when it is back within them, also at set-up; TI: TRM 10.2.4.2.5.1: crossing below the low or above the high value raises the up or down event, as an interrupt or status (which event for which crossing, and the set-up, not said), PDK udma_test_ring_monitor.c low-threshold case l.878-901 waits for an interrupt after dequeuing below data0 with data1 = ring depth, enet_lwip_example main.c l.618-628 low threshold "to get only low threshold event"; check: MON_CONTROL mode 2 EVT e mapped in an INTA, DATA0 4 DATA1 16 on a 16-element ring, push 8, pop 5: the INTA status bit is set; push 2 (5 elements): it clears
         */
        ti_k3_mon_event(s, m, occ < d[2] || occ > d[3]);
        break;
    case TI_K3_MON_WATERMARK:
        d[2] = MIN(d[2], occ);
        d[3] = MAX(d[3], occ);
        break;
    }
}

typedef enum {
    TI_K3_MON_OP_PUSH,
    TI_K3_MON_OP_POP,
    TI_K3_MON_OP_STARVE,
} TIK3MonOp;

static void ti_k3_mon_op(TIK3RingaccState *s, uint32_t n, TIK3MonOp op)
{
    for (uint32_t m = 0; m < TI_K3_RINGACC_MONITORS; m++) {
        uint32_t *d = s->mon_regs[m];

        if (d[1] != n) {
            continue;
        }
        switch (ti_k3_mon_mode(s, m)) {
        case TI_K3_MON_STATS:
            if (op == TI_K3_MON_OP_PUSH) {
                d[2]++;
            } else if (op == TI_K3_MON_OP_POP) {
                d[3]++;
            }
            break;
        case TI_K3_MON_STARVATION:
            if (op == TI_K3_MON_OP_STARVE) {
                d[2]++;
                ti_k3_mon_event(s, m, true);
            }
            break;
        }
    }
}

/*
 * Monitor @m set up (mode or queue written): TRM 10.2.4.2.5.2 "after
 * initial setup or clearing, the watermark values will load the current
 * value".
 */
static void ti_k3_mon_setup(TIK3RingaccState *s, uint32_t m)
{
    uint32_t *d = s->mon_regs[m];
    uint32_t occ = ti_k3_mon_occ(s, m);

    switch (ti_k3_mon_mode(s, m)) {
    case TI_K3_MON_STATS:
    case TI_K3_MON_STARVATION:
        d[2] = d[3] = 0;
        break;
    case TI_K3_MON_WATERMARK:
        d[2] = d[3] = occ;
        break;
    case TI_K3_MON_THRESHOLD:
        ti_k3_mon_level(s, m, occ);
        break;
    }
}

bool ti_k3_ringacc_mon_cfg(TIK3RingaccState *s, uint32_t mon, uint32_t valid,
                           uint32_t source, uint32_t mode, uint32_t queue,
                           uint32_t data0, uint32_t data1)
{
    uint32_t *d;

    if (mon >= TI_K3_RINGACC_MONITORS) {
        return false;
    }
    d = s->mon_regs[mon];
    /* a new set-up: a pending event ends, as a MON_CONTROL write does */
    ti_k3_mon_event(s, mon, false);
    if (valid & 1) {
        d[0] = (d[0] & ~0xf00u) | ((source & 0xf) << 8);
    }
    if (valid & 2) {
        d[0] = (d[0] & ~7u) | (mode & 7);
    }
    if (valid & 4) {
        d[1] = queue & 0xffff;
    }
    /*
     * HW-VERIFY(dma): RM_RING_MON_CFG's data0_val/data1_val are written to MON_DATA0/1 only in threshold mode (the mode after the request's mode field), and the monitor is set up again (counts cleared, watermarks loaded) by every request; TI: rm_ra.html data0_val/data1_val "ignored for other monitor modes", the set-up on a firmware write silent; check: RM_RING_MON_CFG mode 2 data0 1 data1 3 on a ring with 2 elements, read MON_DATA0/1 (0x2a280008/c + m*0x1000 for the MCU ring accelerator)
     */
    if ((d[0] & 7) == TI_K3_MON_THRESHOLD) {
        if (valid & 8) {
            d[2] = data0;
        }
        if (valid & 0x10) {
            d[3] = data1;
        }
    }
    if ((d[0] & 0xf00) && (d[0] & 7) && !s->mon_src_logged) {
        s->mon_src_logged = true;
        qemu_log_mask(LOG_UNIMP, "ti-k3-ringacc %u: monitor %u SOURCE %u "
                      "(reserved on this device) taken as the element "
                      "count\n", s->tisci_dev_id, mon, (d[0] >> 8) & 0xf);
    }
    ti_k3_mon_setup(s, mon);
    return true;
}

bool ti_k3_ringacc_mon_set_event(TIK3RingaccState *s, uint32_t mon,
                                 uint32_t gevt)
{
    bool up;

    if (mon >= TI_K3_RINGACC_MONITORS || gevt > TI_K3_EVENT_NONE) {
        return false;
    }
    up = s->mon_up[mon];
    if (up) {
        ti_k3_ringacc_send(s, ti_k3_mon_evt(s, mon), false);
    }
    s->mon_regs[mon][0] = (s->mon_regs[mon][0] & 0xffff) | (gevt << 16);
    if (up) {
        ti_k3_ringacc_send(s, gevt, true);
    }
    return true;
}

static void ti_k3_ring_set_occ(TIK3RingaccState *s, uint32_t n,
                               uint32_t occ)
{
    TIK3Ring *r = &s->rings[n];
    bool was = r->occ != 0;

    r->occ = occ;
    for (uint32_t m = 0; m < TI_K3_RINGACC_MONITORS; m++) {
        if (s->mon_regs[m][1] == n) {
            ti_k3_mon_level(s, m, occ);
        }
    }
    if (was == (occ != 0)) {
        return;
    }
    trace_ti_k3_ringacc_event(s->tisci_dev_id, n, r->event, occ != 0);
    ti_k3_ringacc_send(s, r->event, occ != 0);
}

static void ti_k3_ring_reset(TIK3RingaccState *s, uint32_t n)
{
    ti_k3_ring_set_occ(s, n, 0);
    s->rings[n].indx = 0;
    s->rings[n].hwindx = 0;
}

bool ti_k3_ringacc_ring_cfg(TIK3RingaccState *s, uint32_t ring,
                            const TIK3RingCfg *cfg)
{
    /* RING_BA_LO, RING_BA_HI, RING_SIZE: "a write ... will reset" */
    const uint32_t resets = TI_K3_RING_CFG_ADDR_LO | TI_K3_RING_CFG_ADDR_HI |
                            TI_K3_RING_CFG_COUNT | TI_K3_RING_CFG_MODE |
                            TI_K3_RING_CFG_SIZE;
    TIK3Ring *r;

    if (ring >= s->num_rings ||
        ((cfg->valid & TI_K3_RING_CFG_MODE) &&
         cfg->mode > TI_K3_RING_MODE_CREDENTIALS) ||
        ((cfg->valid & TI_K3_RING_CFG_SIZE) &&
         cfg->size > TI_K3_RING_SIZE_MAX)) {
        return false;
    }
    r = &s->rings[ring];
    if (cfg->valid & (TI_K3_RING_CFG_ADDR_LO | TI_K3_RING_CFG_ADDR_HI)) {
        r->bus_err_logged = false;
    }
    if (cfg->valid & TI_K3_RING_CFG_ADDR_LO) {
        r->base = (r->base & ~0xffffffffULL) | (uint32_t)cfg->base;
    }
    if (cfg->valid & TI_K3_RING_CFG_ADDR_HI) {
        r->base = (r->base & 0xffffffffULL) |
                  (cfg->base & 0xffff00000000ULL);
    }
    if (cfg->valid & TI_K3_RING_CFG_COUNT) {
        r->count = cfg->count & TI_K3_RING_COUNT_MASK;
    }
    if (cfg->valid & TI_K3_RING_CFG_MODE) {
        r->mode = cfg->mode;
    }
    if (cfg->valid & TI_K3_RING_CFG_SIZE) {
        r->size = cfg->size;
    }
    /*
     * TISCI rm_ra RM_RING_CFG order_id: "Ring bus order ID value to be
     * programmed into the orderid field of the ring's RING_ORDERID
     * register. When valid, the replace field of the ring's RING_ORDERID
     * register will be set to 1" (sheet 201 RING_ORDERID_j: REPLACE 4,
     * ORDERID 3:0).
     */
    if (cfg->valid & TI_K3_RING_CFG_ORDER_ID) {
        r->order_id = TI_K3_RING_ORDERID_REPLACE |
                      (cfg->order_id & TI_K3_RING_ORDERID_ID);
    }
    /*
     * virtid: "Ring virt ID value to be programmed into the virtid field
     * of the ring's RING_CONTROL2 ISC region register" (sheet 201
     * ISC_RING_CONTROL2_j VIRTID 27:16); a LOCKed ISC region keeps it.
     */
    if (cfg->valid & TI_K3_RING_CFG_VIRTID) {
        r->virtid = cfg->virtid;
        if (!(s->isc_ctl[ring] & TI_K3_ISC_CTL_LOCK)) {
            s->isc_ctl2[ring] = (s->isc_ctl2[ring] &
                                 ~TI_K3_ISC_CTL2_VIRTID) |
                                ((uint32_t)(cfg->virtid & 0xfff) << 16);
        }
    }
    if (cfg->valid & TI_K3_RING_CFG_ASEL) {
        r->asel = cfg->asel;
    }
    trace_ti_k3_ringacc_cfg(s->tisci_dev_id, ring, cfg->valid, r->base,
                            r->count, r->mode, ti_k3_ring_elem(r));
    if (cfg->valid & resets) {
        ti_k3_ring_reset(s, ring);
    }
    return true;
}

bool ti_k3_ringacc_set_event(TIK3RingaccState *s, uint32_t ring,
                             uint32_t gevt)
{
    TIK3Ring *r;

    if (ring >= s->num_rings || gevt > TI_K3_EVENT_NONE) {
        return false;
    }
    r = &s->rings[ring];
    trace_ti_k3_ringacc_set_event(s->tisci_dev_id, ring, r->event, gevt);
    if (r->occ) {
        ti_k3_ringacc_send(s, r->event, false);
    }
    r->event = gevt;
    if (r->occ) {
        ti_k3_ringacc_send(s, r->event, true);
    }
    return true;
}

uint32_t ti_k3_ringacc_get_event(TIK3RingaccState *s, uint32_t ring)
{
    return ring < s->num_rings ? s->rings[ring].event : TI_K3_EVENT_NONE;
}

uint32_t ti_k3_ringacc_occ(TIK3RingaccState *s, uint32_t ring)
{
    return ring < s->num_rings ? s->rings[ring].occ : 0;
}

/*
 * One ring operation: a bus access of @len bytes at offset @off of the
 * 512-byte space @space of ring @n's FIFO window (TRM Table 10-121,
 * 10.2.4.2.2.9). @guest: from a guest or proxy access (guest errors are
 * logged and a push notifies), else from the hardware side.
 */
typedef enum {
    TI_K3_RING_OK,          /* the operation was done */
    TI_K3_RING_IGNORED,     /* not an operation (dropped, or not legal) */
    TI_K3_RING_FULL,        /* a push to a full ring */
    TI_K3_RING_EMPTY,       /* a pop of an empty ring */
} TIK3RingResult;

/*
 * Where the access starts relative to the ring's element: the first
 * window offset taken (the credentials word's in credentials mode).
 * Returns false for an access that starts before it ("more data"); a
 * write into the 8 bytes an 8-byte ring allows before its element is
 * trimmed to the element (TRM 10.2.4.2.2.9, old QM compatibility), and
 * @len may then be 0.
 */
static bool ti_k3_ring_window(TIK3RingaccState *s, uint32_t n, bool write,
                              uint32_t *off, const uint8_t **wdata,
                              uint32_t *len)
{
    TIK3Ring *r = &s->rings[n];
    uint32_t esz = ti_k3_ring_elem(r);
    uint32_t first = TI_K3_RING_FIFO_WINDOW - esz;
    uint32_t lo = ti_k3_ring_cred(r) ? first - 4 : first;

    if (*off >= lo) {
        return true;
    }
    if (write && !ti_k3_ring_cred(r) && esz == 8 &&
        *off >= TI_K3_RING_FIFO_WINDOW - 16) {
        uint32_t skip = MIN(first - *off, *len);

        *wdata += skip;
        *len -= skip;
        *off += skip;
        return true;
    }
    return false;
}

/*
 * Tracing (TRM 10.2.4.2.5.7, GCFG TRACE_CTL): with EN set, every push, pop
 * and peek of the selected queue (QUEUE), or of every queue (ALL_QUEUES),
 * makes one trace message: word 1 the standard trace header 0x009 with the
 * msgtype in 15:9 and the time in 31:16 (0: "to be replaced by trace
 * hardware"), word 2 the queue in 15:0 and in bit 31 push-to-head for a
 * push, empty for a pop or peek, then with MSG set the message data the
 * operation carried (Tables 10-122 to 10-124). The message goes to the
 * trace sink (ti_k3_ringacc_set_trace_sink(); none is wired: TI's trace
 * VBUSP target is the debug subsystem) and is kept as the "trace-last"
 * and "trace-count" properties.
 * HW-VERIFY(dma): a sink here takes each message at once, so the trace buffer (two messages plus headers) never fills and no message is dropped; the message data is the bytes the operation carried (a credentials-mode ring's credentials word first; a partial-element access only its bytes, zero-padded to a word), and a push to a full ring is traced as the push it makes to the overflow ring; TI: 10.2.4.2.5.7 drops a message when the buffer lacks space, data "length dependent on message size", full rings silent; check: on the EVM with the trace routed to an ETB, TRACE_CTL = 0xe0000000 | ring, push 2 and pop 3 on an 8-byte ring, read the trace
 */
void ti_k3_ringacc_set_trace_sink(TIK3RingaccState *s, TIK3RingTraceSink *fn,
                                  void *opaque)
{
    s->trace_sink = fn;
    s->trace_opaque = opaque;
}

static void ti_k3_ring_trace(TIK3RingaccState *s, uint32_t n, uint32_t type,
                             bool flag, const uint8_t *data, uint32_t len)
{
    uint32_t *w = s->trace_msg;
    uint32_t nw = 2;

    if (!(s->trace_ctl & TI_K3_TRACE_EN) ||
        (!(s->trace_ctl & TI_K3_TRACE_ALL_QUEUES) &&
         (s->trace_ctl & 0xffff) != n)) {
        return;
    }
    w[0] = (type << 9) | TI_K3_TRACE_HEADER;
    w[1] = ((uint32_t)flag << 31) | (n & 0xffff);
    if ((s->trace_ctl & TI_K3_TRACE_MSG) && data) {
        for (uint32_t i = 0; i < len && nw < TI_K3_RINGACC_TRACE_WORDS;
             i += 4) {
            uint8_t b[4] = { 0 };

            memcpy(b, data + i, MIN(4, len - i));
            w[nw++] = ldl_le_p(b);
        }
    }
    s->trace_len = nw;
    s->trace_count++;
    trace_ti_k3_ringacc_trace(s->tisci_dev_id, n, type, flag, nw);
    if (s->trace_sink) {
        s->trace_sink(s->trace_opaque, w, nw);
    }
}

static TIK3RingResult ti_k3_ring_overflow(TIK3RingaccState *s, uint32_t n,
                                          uint32_t eoff, const uint8_t *data,
                                          uint32_t len, bool guest);

static TIK3RingResult ti_k3_ring_write_op(TIK3RingaccState *s, uint32_t n,
                                          uint32_t space, uint32_t off,
                                          const uint8_t *data, uint32_t len,
                                          bool guest)
{
    TIK3Ring *r = &s->rings[n];
    uint32_t esz = ti_k3_ring_elem(r);
    uint32_t first = TI_K3_RING_FIFO_WINDOW - esz;
    bool head = space == TI_K3_RING_FIFO_HEAD;
    uint32_t cap, idx, cred = 0;
    bool has_cred = false, ok;
    uint8_t credb[4];
    const uint8_t *msg;
    uint32_t mlen;

    if (!r->count) {
        if (guest) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: push to ring "
                          "%u, not configured, ignored\n", s->tisci_dev_id,
                          n);
        }
        return TI_K3_RING_IGNORED;
    }
    if ((space != TI_K3_RING_FIFO_HEAD && space != TI_K3_RING_FIFO_TAIL) ||
        (head && r->mode == TI_K3_RING_MODE_RING)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: write of ring %u "
                      "offset 0x%x, %s, ignored\n", s->tisci_dev_id, n,
                      space + off, head ? "a head push in ring mode" :
                      "not a push space");
        return TI_K3_RING_IGNORED;
    }
    if (!ti_k3_ring_window(s, n, true, &off, &data, &len)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: push at 0x%x "
                      "before ring %u's %u-byte element (more data than the "
                      "element), ignored\n", s->tisci_dev_id, space + off, n,
                      esz);
        return TI_K3_RING_IGNORED;
    }
    if (!len) {
        return TI_K3_RING_IGNORED;  /* wholly in the 8 bytes allowed */
    }
    msg = data;
    mlen = len;
    if (ti_k3_ring_cred(r)) {
        if (off < first) {
            cred = ldl_le_p(data);
            has_cred = true;
            data += 4;
            len -= 4;
            off = first;
        } else if (guest) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: push to "
                          "credentials-mode ring %u without the credentials "
                          "word (TI: illegal), stored as 0\n",
                          s->tisci_dev_id, n);
        }
    }
    cap = ti_k3_ring_cap(r);
    if (r->occ >= cap) {
        return ti_k3_ring_overflow(s, n, off - first, data, len, guest);
    }
    if (head) {
        r->indx = (r->indx + cap - 1) % cap;
        idx = r->indx;
    } else {
        idx = r->hwindx;
        r->hwindx = (r->hwindx + 1) % cap;
    }
    ok = ti_k3_ring_mem(s, n, ti_k3_ring_addr(r, idx) + off - first,
                        (uint8_t *)data, len, true);
    if (ti_k3_ring_cred(r)) {
        stl_le_p(credb, has_cred ? cred : 0);
        ok &= ti_k3_ring_mem(s, n, ti_k3_ring_addr(r, idx) + esz, credb, 4,
                             true);
    }
    if (!ok) {
        ti_k3_ring_bus_error(s, n, true);
    }
    ti_k3_ring_set_occ(s, n, r->occ + 1);
    ti_k3_mon_op(s, n, TI_K3_MON_OP_PUSH);
    ti_k3_ring_trace(s, n, TI_K3_TRACE_PUSH, head, msg, mlen);
    return TI_K3_RING_OK;
}

/*
 * TRM 10.2.4.2.5.5: a push to a full ring goes to the overflow ring as two
 * elements, the push data and then the ring number.
 */
static TIK3RingResult ti_k3_ring_overflow(TIK3RingaccState *s, uint32_t n,
                                          uint32_t eoff, const uint8_t *data,
                                          uint32_t len, bool guest)
{
    uint32_t q = s->ovrflow;
    uint8_t elem[TI_K3_RING_MAX_ELEM] = { 0 };
    TIK3Ring *o;
    uint32_t oesz;

    if (q == 0xffff || q >= s->num_rings || q == n ||
        !s->rings[q].count ||
        s->rings[q].occ + 2 > ti_k3_ring_cap(&s->rings[q]) ||
        s->rings[q].mode == TI_K3_RING_MODE_CREDENTIALS) {
        if (guest) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: push to full "
                          "ring %u, lost%s\n", s->tisci_dev_id, n,
                          q == 0xffff ? "" : " (no room on the overflow "
                          "ring)");
        }
        trace_ti_k3_ringacc_overflow(s->tisci_dev_id, n, q, 0);
        return TI_K3_RING_FULL;
    }
    o = &s->rings[q];
    oesz = ti_k3_ring_elem(o);
    if (eoff < oesz) {
        memcpy(elem + eoff, data, MIN(len, oesz - eoff));
    }
    ti_k3_ring_write_op(s, q, TI_K3_RING_FIFO_TAIL,
                        TI_K3_RING_FIFO_WINDOW - oesz, elem, oesz, false);
    memset(elem, 0, oesz);
    stl_le_p(elem, n);
    ti_k3_ring_write_op(s, q, TI_K3_RING_FIFO_TAIL,
                        TI_K3_RING_FIFO_WINDOW - oesz, elem, oesz, false);
    trace_ti_k3_ringacc_overflow(s->tisci_dev_id, n, q, 1);
    if (guest && s->notify) {
        s->notify(s->notify_opaque, q);
    }
    return TI_K3_RING_FULL;
}

static TIK3RingResult ti_k3_ring_read_op(TIK3RingaccState *s, uint32_t n,
                                         uint32_t space, uint32_t off,
                                         uint8_t *data, uint32_t len,
                                         bool guest)
{
    TIK3Ring *r = &s->rings[n];
    uint32_t esz = ti_k3_ring_elem(r);
    uint32_t first = TI_K3_RING_FIFO_WINDOW - esz;
    bool ring_mode = r->mode == TI_K3_RING_MODE_RING;
    bool peek = space == TI_K3_RING_FIFO_PEEK_HEAD;
    bool tail = space == TI_K3_RING_FIFO_TAIL;
    uint32_t cap, idx;
    bool ok = true;
    uint8_t *msg = data;
    uint32_t mlen;

    memset(data, 0, len);
    if (!r->count) {
        if (guest) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: pop of ring "
                          "%u, not configured\n", s->tisci_dev_id, n);
        }
        return TI_K3_RING_IGNORED;
    }
    if ((space != TI_K3_RING_FIFO_HEAD && !tail && !peek) ||
        (ring_mode && space != TI_K3_RING_FIFO_HEAD)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: read of ring %u "
                      "offset 0x%x, %s\n", s->tisci_dev_id, n, space + off,
                      ring_mode ? "not supported in ring mode" :
                      "reserved");
        return TI_K3_RING_IGNORED;
    }
    if (!ti_k3_ring_window(s, n, false, &off, NULL, &len)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: read at 0x%x "
                      "before ring %u's %u-byte element (more data than the "
                      "element), reads 0\n", s->tisci_dev_id, space + off,
                      n, esz);
        return TI_K3_RING_IGNORED;
    }
    if (!r->occ) {
        if (!peek) {
            ti_k3_mon_op(s, n, TI_K3_MON_OP_STARVE);
        }
        ti_k3_ring_trace(s, n, peek ? TI_K3_TRACE_PEEK : TI_K3_TRACE_POP,
                         true, NULL, 0);
        if (guest) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: %s of empty "
                          "ring %u reads 0\n", s->tisci_dev_id,
                          peek ? "peek" : "pop", n);
        }
        return TI_K3_RING_EMPTY;
    }
    msg = data;
    mlen = len;
    cap = ti_k3_ring_cap(r);
    /*
     * HW-VERIFY(dma): a ring-mode bus pop (or push, ti_k3_ring_write_op()) moves HWINDX and the occupancy, never INDX, which only the doorbells move; TI: TRM 10.2.4.2.2.1.6 "the Index register follows the software control of the ring through the doorbell registers", while the sequences of 10.2.4.2.2.4/5 have the ring accelerator increment the "software index" when the write status or read data returns; check: ring-mode ring r with 4-byte elements (TISCI RM_RING_CFG), three words in its ring memory, write 3 to RINGRT_DB at 0x3C000010 + r*0x1000, read the head FIFO at 0x380001FC + r*0x1000 once, then RINGRT_INDX at 0x3C00001C + r*0x1000: 3 means the model is right, 4 that a bus pop moves INDX too
     */
    if (ring_mode) {
        idx = r->hwindx;
        r->hwindx = (r->hwindx + 1) % cap;
    } else if (tail) {
        r->hwindx = (r->hwindx + cap - 1) % cap;
        idx = r->hwindx;
    } else {
        idx = r->indx;
        if (!peek) {
            r->indx = (r->indx + 1) % cap;
        }
    }
    if (ti_k3_ring_cred(r) && off < first) {
        ok = ti_k3_ring_mem(s, n, ti_k3_ring_addr(r, idx) + esz, data,
                            MIN(4, len), false);
        data += 4;
        len = len > 4 ? len - 4 : 0;
        off = first;
    }
    ok &= ti_k3_ring_mem(s, n, ti_k3_ring_addr(r, idx) + off - first, data,
                         len, false);
    if (peek) {
        ti_k3_ring_trace(s, n, TI_K3_TRACE_PEEK, false, msg, mlen);
        return TI_K3_RING_OK;
    }
    if (!ok) {
        ti_k3_ring_bus_error(s, n, false);
    }
    ti_k3_ring_set_occ(s, n, r->occ - 1);
    ti_k3_mon_op(s, n, TI_K3_MON_OP_POP);
    ti_k3_ring_trace(s, n, TI_K3_TRACE_POP, false, msg, mlen);
    return TI_K3_RING_OK;
}

/* The hardware side: one whole element at the tail, zero-filled. */
static bool ti_k3_ring_hw_push(TIK3RingaccState *s, uint32_t n,
                               const uint8_t *buf, uint32_t len)
{
    uint8_t elem[TI_K3_RING_MAX_ELEM] = { 0 };
    uint32_t esz;

    if (!s->rings[n].count) {
        return false;
    }
    esz = ti_k3_ring_elem(&s->rings[n]);
    memcpy(elem, buf, MIN(len, esz));
    return ti_k3_ring_write_op(s, n, TI_K3_RING_FIFO_TAIL,
                               TI_K3_RING_FIFO_WINDOW - esz, elem, esz,
                               false) == TI_K3_RING_OK;
}

/* The hardware side: one whole element from the head. */
static bool ti_k3_ring_hw_pop(TIK3RingaccState *s, uint32_t n, uint8_t *elem)
{
    uint32_t esz;

    if (!s->rings[n].count) {
        return false;
    }
    esz = ti_k3_ring_elem(&s->rings[n]);
    return ti_k3_ring_read_op(s, n, TI_K3_RING_FIFO_HEAD,
                              TI_K3_RING_FIFO_WINDOW - esz, elem, esz,
                              false) == TI_K3_RING_OK;
}

bool ti_k3_ringacc_hw_push(TIK3RingaccState *s, uint32_t ring, uint64_t elem)
{
    uint8_t data[8];
    bool ok;

    if (ring >= s->num_rings) {
        return false;
    }
    stq_le_p(data, elem);
    ok = ti_k3_ring_hw_push(s, ring, data, sizeof(data));
    trace_ti_k3_ringacc_hw(s->tisci_dev_id, ring, "push", elem, ok,
                           s->rings[ring].occ);
    return ok;
}

bool ti_k3_ringacc_hw_pop(TIK3RingaccState *s, uint32_t ring, uint64_t *elem)
{
    uint8_t data[TI_K3_RING_MAX_ELEM];
    TIK3Ring *r;
    bool ok;

    if (ring >= s->num_rings) {
        return false;
    }
    r = &s->rings[ring];
    ok = ti_k3_ring_hw_pop(s, ring, data);
    if (ok) {
        *elem = ti_k3_ring_elem(r) >= 8 ? ldq_le_p(data) : ldl_le_p(data);
    }
    trace_ti_k3_ringacc_hw(s->tisci_dev_id, ring, "pop", ok ? *elem : 0, ok,
                           r->occ);
    return ok;
}

uint32_t ti_k3_ringacc_elem_size(TIK3RingaccState *s, uint32_t ring)
{
    return ring < s->num_rings && s->rings[ring].count ?
           ti_k3_ring_elem(&s->rings[ring]) : 0;
}

bool ti_k3_ringacc_hw_push_buf(TIK3RingaccState *s, uint32_t ring,
                               const uint8_t *buf, uint32_t len)
{
    bool ok;

    if (ring >= s->num_rings) {
        return false;
    }
    ok = ti_k3_ring_hw_push(s, ring, buf, len);
    trace_ti_k3_ringacc_hw(s->tisci_dev_id, ring, "push",
                           len >= 8 ? ldq_le_p(buf) : ldl_le_p(buf), ok,
                           s->rings[ring].occ);
    return ok;
}

bool ti_k3_ringacc_hw_pop_buf(TIK3RingaccState *s, uint32_t ring,
                              uint8_t *buf, uint32_t len)
{
    uint8_t data[TI_K3_RING_MAX_ELEM] = { 0 };
    TIK3Ring *r;
    bool ok;

    if (ring >= s->num_rings) {
        return false;
    }
    r = &s->rings[ring];
    ok = ti_k3_ring_hw_pop(s, ring, data);
    memset(buf, 0, len);
    if (ok) {
        memcpy(buf, data, MIN(len, ti_k3_ring_elem(r)));
    }
    trace_ti_k3_ringacc_hw(s->tisci_dev_id, ring, "pop",
                           ok ? ldl_le_p(data) : 0, ok, r->occ);
    return ok;
}

void ti_k3_ringacc_set_route(TIK3RingaccState *s, TIK3RingEventRoute *fn,
                             void *opaque)
{
    s->route = fn;
    s->route_opaque = opaque;
}

void ti_k3_ringacc_set_creds(TIK3RingaccState *s, TIK3RingCreds *fn,
                             void *opaque)
{
    s->creds = fn;
    s->creds_opaque = opaque;
}

void ti_k3_ringacc_set_target_check(TIK3RingaccState *s,
                                    TIK3RingTargetCheck *fn, void *opaque,
                                    hwaddr fifo_base)
{
    s->target_check = fn;
    s->target_check_opaque = opaque;
    s->target_fifo_base = fifo_base;
}

bool ti_k3_ringacc_has_route(TIK3RingaccState *s)
{
    return s->route != NULL;
}

void ti_k3_ringacc_set_notify(TIK3RingaccState *s, TIK3RingNotify *fn,
                              void *opaque)
{
    s->notify = fn;
    s->notify_opaque = opaque;
}

static void ti_k3_ring_notify(TIK3RingaccState *s, uint32_t ring)
{
    if (s->notify) {
        s->notify(s->notify_opaque, ring);
    }
}

/*
 * A bus master's burst of @len bytes into ring @ring's FIFO window: a write
 * ends at the tail space's last byte (one push of a whole element), a read
 * at the head space's (one pop), TRM SPRUJ52E 10.2.6.2.1.1 eq. 17/18 for
 * the secure proxy's target burst. @attrs are the burst's credentials, as
 * for a host access to the FIFOS window. MEMTX_DECODE_ERROR: no such ring
 * or burst; MEMTX_ERROR: the operation was not done (ring not configured,
 * full, empty, or the ring memory access failed).
 */
MemTxResult ti_k3_ringacc_bus_burst(TIK3RingaccState *s, uint32_t ring,
                                    bool write, uint8_t *buf, uint32_t len,
                                    MemTxAttrs attrs)
{
    uint32_t space = write ? TI_K3_RING_FIFO_TAIL : TI_K3_RING_FIFO_HEAD;
    uint32_t off = TI_K3_RING_FIFO_WINDOW - len;
    TIK3RingResult res;

    if (ring >= s->num_rings || !len || len > TI_K3_RING_FIFO_WINDOW) {
        return MEMTX_DECODE_ERROR;
    }
    ti_k3_ring_host_begin(s, attrs, write,
                          (hwaddr)ring * TI_K3_RING_STRIDE + space + off);
    if (write) {
        res = ti_k3_ring_write_op(s, ring, space, off, buf, len, true);
    } else {
        memset(buf, 0, len);
        res = ti_k3_ring_read_op(s, ring, space, off, buf, len, true);
    }
    ti_k3_ring_host_end(s);
    if (write && res == TI_K3_RING_OK) {
        ti_k3_ring_notify(s, ring);
    }
    return res == TI_K3_RING_OK ? MEMTX_OK : MEMTX_ERROR;
}

/* RT region */

static uint64_t ti_k3_ringacc_rt_read(void *opaque, hwaddr addr,
                                      unsigned size)
{
    TIK3RingaccState *s = opaque;
    uint32_t n = addr / TI_K3_RING_STRIDE;
    TIK3Ring *r = &s->rings[n];
    uint64_t v = 0;

    switch (addr % TI_K3_RING_STRIDE) {
    case TI_K3_RING_RT_DB:
        break;
    case TI_K3_RING_RT_OCC:
    case TI_K3_RING_RT_HWOCC:
        v = r->occ;
        break;
    case TI_K3_RING_RT_INDX:
        v = r->indx;
        break;
    case TI_K3_RING_RT_HWINDX:
        v = r->hwindx;
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "ti-k3-ringacc %u: RT read of ring %u "
                      "offset 0x%" HWADDR_PRIx "\n", s->tisci_dev_id, n,
                      addr % TI_K3_RING_STRIDE);
        break;
    }
    trace_ti_k3_ringacc_rt_read(s->tisci_dev_id, n,
                                addr % TI_K3_RING_STRIDE, v);
    return v;
}

static void ti_k3_ringacc_doorbell(TIK3RingaccState *s, uint32_t n,
                                   int32_t cnt)
{
    TIK3Ring *r = &s->rings[n];
    int64_t occ = (int64_t)r->occ + cnt;

    if (r->mode != TI_K3_RING_MODE_RING || !r->count) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: doorbell of ring "
                      "%u, which is not a configured ring-mode ring\n",
                      s->tisci_dev_id, n);
        return;
    }
    /* HW-VERIFY(dma): a ring-mode doorbell write (RINGRT_DB ENTRY_CNT) that would take the occupancy below 0 or above the ring's element count is ignored: occupancy and index stay as they were; TI: TRM 10.2.4.2.2.6 (Host Doorbell Access) adds the doorbell value to both occupancies and the ring-mode text makes software guarantee it never pops more than the ring holds; workbook sheet 200 RINGRT_DB_j ENTRY_CNT: a signed count added to the ring occupancy; the out-of-range case is not defined; check: configure a free general purpose ring r in ring mode with 8 elements (TISCI RM_RING_CFG 0x1110), write FFh (-1) to RINGRT_DB at 0x3C000010 + r*0x1000 while it is empty and read RINGRT_OCC at 0x3C000018 + r*0x1000, then write 9 and read again: 0 both times means the model is right; a wrapped (1FFFFFh) or added (9) occupancy means it is not */
    if (occ < 0 || occ > r->count) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: doorbell %d on "
                      "ring %u with occupancy %u of %u, ignored\n",
                      s->tisci_dev_id, cnt, n, r->occ, r->count);
        return;
    }
    r->indx = (r->indx + (uint32_t)(cnt < 0 ? -cnt : cnt)) % r->count;
    ti_k3_ring_set_occ(s, n, occ);
    /*
     * HW-VERIFY(dma): a ring-mode doorbell of +n counts n writes and one of -n n reads in a statistics monitor (MON_DATA0/1); TI: TRM 10.2.4.2.5.4: the monitor counts queue writes and queue reads (doorbells not mentioned), PDK udma_test_ring_monitor.c l.288-316 pushes elemCnt by CSL_ringaccPush64 (ring memory + RINGRT_DB) and expects data0 == elemCnt, data1 == 0; check: MON_CONTROL mode 1 on a ring-mode ring, write 3 to RINGRT_DB, read MON_DATA0 (3) and MON_DATA1 (0), write FDh, read DATA1 (3)
     */
    for (int32_t i = 0; i < (cnt < 0 ? -cnt : cnt); i++) {
        ti_k3_mon_op(s, n, cnt > 0 ? TI_K3_MON_OP_PUSH : TI_K3_MON_OP_POP);
    }
    if (cnt > 0) {
        ti_k3_ring_notify(s, n);
    }
}

static void ti_k3_ringacc_rt_write(void *opaque, hwaddr addr, uint64_t val,
                                   unsigned size)
{
    TIK3RingaccState *s = opaque;
    uint32_t n = addr / TI_K3_RING_STRIDE;

    trace_ti_k3_ringacc_rt_write(s->tisci_dev_id, n,
                                 addr % TI_K3_RING_STRIDE, val);
    switch (addr % TI_K3_RING_STRIDE) {
    case TI_K3_RING_RT_DB:
        ti_k3_ringacc_doorbell(s, n, (int8_t)(val & 0xff));
        break;
    case TI_K3_RING_RT_OCC:
    case TI_K3_RING_RT_INDX:
    case TI_K3_RING_RT_HWOCC:
    case TI_K3_RING_RT_HWINDX:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: write to read-only "
                      "RT offset 0x%" HWADDR_PRIx " of ring %u\n",
                      s->tisci_dev_id, addr % TI_K3_RING_STRIDE, n);
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "ti-k3-ringacc %u: RT write of ring %u "
                      "offset 0x%" HWADDR_PRIx "\n", s->tisci_dev_id, n,
                      addr % TI_K3_RING_STRIDE);
        break;
    }
}

static const MemoryRegionOps ti_k3_ringacc_rt_ops = {
    .read = ti_k3_ringacc_rt_read,
    .write = ti_k3_ringacc_rt_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

/* FIFOS region: each access one operation (see the header) */

/*
 * A debug read of ring @n's FIFO window (MemTxAttrs.debug: gdbstub, the
 * monitor; TI's emudbg): TRM 10.2.4.2.5.6, an emudbg pop does not update
 * the ring state; 10.2.4.2.4, it captures no bus error. It reads the
 * element a read there would pop (or peek), from ring memory, and leaves
 * occupancy, indices, events, monitors, trace and error log alone; an
 * unconfigured or empty ring, or an access a read could not make, reads 0.
 * HW-VERIFY(dma): an emudbg read of a ring's head (or message-mode tail) FIFO window returns the element a pop there would return and leaves RINGRT_OCC and INDX/HWINDX unchanged; TI: TRM 10.2.4.2.5.6 says an emudbg pop does not update the ring state and 10.2.4.2.4 that it captures no bus error, the data it returns is not said; check: with CCS on an A72 (debug access through the DAP) read 0x380001FC + r*0x1000 of a message-mode ring r with 4-byte elements holding two, then from the core read RINGRT_OCC at 0x3C000018 + r*0x1000 (2) and pop twice (the first element comes first)
 */
static void ti_k3_ring_debug_read(TIK3RingaccState *s, uint32_t n,
                                  uint32_t space, uint32_t off,
                                  uint8_t *data, uint32_t len)
{
    TIK3Ring *r = &s->rings[n];
    MemTxAttrs attrs = { .memory = true, .debug = 1 };
    bool ring_mode = r->mode == TI_K3_RING_MODE_RING;
    bool tail = space == TI_K3_RING_FIFO_TAIL;
    bool peek = space == TI_K3_RING_FIFO_PEEK_HEAD;
    uint32_t esz, first, cap, idx;

    memset(data, 0, len);
    if (!r->count || !r->occ ||
        (space != TI_K3_RING_FIFO_HEAD && !tail && !peek) ||
        (ring_mode && space != TI_K3_RING_FIFO_HEAD) ||
        !ti_k3_ring_window(s, n, false, &off, NULL, &len)) {
        return;
    }
    esz = ti_k3_ring_elem(r);
    first = TI_K3_RING_FIFO_WINDOW - esz;
    cap = ti_k3_ring_cap(r);
    idx = ring_mode ? r->hwindx :
          tail ? (r->hwindx + cap - 1) % cap : r->indx;
    if (ti_k3_ring_cred(r) && off < first) {
        address_space_read(s->dst,
                           ti_k3_ring_addr(r, idx) + esz, attrs, data,
                           MIN(4, len));
        data += 4;
        len = len > 4 ? len - 4 : 0;
        off = first;
    }
    if (len) {
        address_space_read(s->dst,
                           ti_k3_ring_addr(r, idx) + off - first, attrs,
                           data, len);
    }
}

static MemTxResult ti_k3_ringacc_fifo_read(void *opaque, hwaddr addr,
                                           uint64_t *pv, unsigned size,
                                           MemTxAttrs attrs)
{
    TIK3RingaccState *s = opaque;
    uint32_t n = addr / TI_K3_RING_STRIDE;
    uint32_t space = addr % TI_K3_RING_STRIDE & ~(TI_K3_RING_FIFO_WINDOW - 1);
    uint32_t off = addr % TI_K3_RING_FIFO_WINDOW;
    uint8_t data[8];
    TIK3RingResult res;
    uint64_t v;

    if (attrs.debug) {
        ti_k3_ring_debug_read(s, n, space, off, data, size);
        *pv = size == 8 ? ldq_le_p(data) : ldl_le_p(data);
        return MEMTX_OK;
    }

    /* HW-VERIFY(dma): a message-mode pop (a read of the head FIFO) from an empty ring reads 0 and leaves occupancy and indices unchanged; TI: TRM 10.2.4.2.5.6 says a pop from an empty ring pops no item and 10.2.4.2.5.4 counts it as a starvation event; the data value the read returns is not said; check: message-mode ring r with 4-byte elements and occupancy 0: read the head FIFO at 0x380001FC + r*0x1000, then RINGRT_OCC at 0x3C000018 + r*0x1000 and RINGRT_INDX at 0x3C00001C + r*0x1000: data 0 and both unchanged means the model is right */
    ti_k3_ring_host_begin(s, attrs, false, addr);
    res = ti_k3_ring_read_op(s, n, space, off, data, size, true);
    ti_k3_ring_host_end(s);
    v = size == 8 ? ldq_le_p(data) : ldl_le_p(data);
    trace_ti_k3_ringacc_fifo(s->tisci_dev_id, n,
                             res != TI_K3_RING_OK ? "read-none" :
                             space == TI_K3_RING_FIFO_PEEK_HEAD ? "peek" :
                             "pop", space + off, v, s->rings[n].occ);
    *pv = v;
    return MEMTX_OK;
}

static MemTxResult ti_k3_ringacc_fifo_write(void *opaque, hwaddr addr,
                                            uint64_t val, unsigned size,
                                            MemTxAttrs attrs)
{
    TIK3RingaccState *s = opaque;
    uint32_t n = addr / TI_K3_RING_STRIDE;
    uint32_t space = addr % TI_K3_RING_STRIDE & ~(TI_K3_RING_FIFO_WINDOW - 1);
    uint32_t off = addr % TI_K3_RING_FIFO_WINDOW;
    uint8_t data[8];
    TIK3RingResult res;

    stq_le_p(data, val);
    ti_k3_ring_host_begin(s, attrs, true, addr);
    res = ti_k3_ring_write_op(s, n, space, off, data, size, true);
    ti_k3_ring_host_end(s);
    trace_ti_k3_ringacc_fifo(s->tisci_dev_id, n,
                             res == TI_K3_RING_OK ? "push" : "write-none",
                             space + off, val, s->rings[n].occ);
    if (res == TI_K3_RING_OK) {
        ti_k3_ring_notify(s, n);
    }
    return MEMTX_OK;
}

static const MemoryRegionOps ti_k3_ringacc_fifo_ops = {
    .read_with_attrs = ti_k3_ringacc_fifo_read,
    .write_with_attrs = ti_k3_ringacc_fifo_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 8 },
    .impl = { .min_access_size = 4, .max_access_size = 8 },
};

/*
 * GCFG (sheet 200/201 RINGACC0_CFG_GCFG): REVISION read-only; TRACE_CTL
 * selects the trace messages (ti_k3_ring_trace());
 * OVRFLOW the overflow ring (0xffff off), ERROR_EVT the bus error event;
 * ERROR_LOG the bus error log (read-only; a read ends a pending log).
 */
static uint64_t ti_k3_ringacc_gcfg_read(void *opaque, hwaddr addr,
                                        unsigned size)
{
    TIK3RingaccState *s = opaque;

    switch (addr) {
    case 0x0:
        return s->revision;
    case TI_K3_RINGACC_TRACE_CTL:
        return s->trace_ctl;
    case TI_K3_RINGACC_OVRFLOW:
        return s->ovrflow;
    case TI_K3_RINGACC_ERROR_EVT:
        return s->error_evt;
    case TI_K3_RINGACC_ERROR_LOG:
        if (s->error_pending) {
            s->error_pending = false;
            ti_k3_ringacc_send(s, s->error_evt, false);
        }
        return s->error_log;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: GCFG read of reserved "
                  "0x%" HWADDR_PRIx "\n", s->tisci_dev_id, addr);
    return 0;
}

static void ti_k3_ringacc_gcfg_write(void *opaque, hwaddr addr, uint64_t val,
                                     unsigned size)
{
    TIK3RingaccState *s = opaque;

    switch (addr) {
    case TI_K3_RINGACC_TRACE_CTL:
        s->trace_ctl = val & 0xe000ffff;        /* EN, ALL_QUEUES, MSG, QUEUE */
        if ((val & TI_K3_TRACE_EN) && !s->trace_sink && !s->trace_logged) {
            s->trace_logged = true;
            qemu_log_mask(LOG_UNIMP, "ti-k3-ringacc %u: trace enabled, no "
                          "trace sink: messages kept as trace-last only\n",
                          s->tisci_dev_id);
        }
        return;
    case TI_K3_RINGACC_OVRFLOW:
        s->ovrflow = val & 0xffff;
        return;
    case TI_K3_RINGACC_ERROR_EVT:
        if (s->error_pending) {
            ti_k3_ringacc_send(s, s->error_evt, false);
        }
        s->error_evt = val & 0xffff;
        if (s->error_pending) {
            ti_k3_ringacc_send(s, s->error_evt, true);
        }
        return;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: write of 0x%" PRIx64
                  " to read-only or reserved GCFG offset 0x%" HWADDR_PRIx "\n",
                  s->tisci_dev_id, val, addr);
}

/*
 * CFG (sheet 200/201 RINGACC0_CFG, 0x100 per ring): the firmware's view of
 * the ring state RM_RING_CFG and the RM_IRQ_SET event map set. A write
 * acts as the TISCI message would: BA_LO, BA_HI and SIZE reset the ring,
 * RING_EVENT moves a non-empty ring's level to the new event.
 */
static uint64_t ti_k3_ringacc_cfg_read(void *opaque, hwaddr addr,
                                       unsigned size)
{
    TIK3RingaccState *s = opaque;
    uint32_t n = addr / TI_K3_RING_CFG_STRIDE;
    TIK3Ring *r = &s->rings[n];

    switch (addr % TI_K3_RING_CFG_STRIDE) {
    case TI_K3_RING_CFGR_BA_LO:
        return (uint32_t)r->base;
    case TI_K3_RING_CFGR_BA_HI:
        return (r->base >> 32) & 0xffff;
    case TI_K3_RING_CFGR_SIZE:
        return (uint32_t)(r->mode & 3) << 30 | (r->size & 7) << 24 |
               (r->count & TI_K3_RING_COUNT_MASK);
    case TI_K3_RING_CFGR_EVENT:
        return r->event;
    case TI_K3_RING_CFGR_ORDERID:
        return r->order_id & 0x1f;              /* REPLACE, ORDERID */
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: CFG read of reserved "
                  "0x%" HWADDR_PRIx "\n", s->tisci_dev_id, addr);
    return 0;
}

static void ti_k3_ringacc_cfg_write(void *opaque, hwaddr addr, uint64_t val,
                                    unsigned size)
{
    TIK3RingaccState *s = opaque;
    uint32_t n = addr / TI_K3_RING_CFG_STRIDE;
    TIK3RingCfg cfg = { 0 };

    switch (addr % TI_K3_RING_CFG_STRIDE) {
    case TI_K3_RING_CFGR_BA_LO:
        cfg.valid = TI_K3_RING_CFG_ADDR_LO;
        cfg.base = (uint32_t)val;
        break;
    case TI_K3_RING_CFGR_BA_HI:
        cfg.valid = TI_K3_RING_CFG_ADDR_HI;
        cfg.base = (val & 0xffff) << 32;
        break;
    case TI_K3_RING_CFGR_SIZE:
        cfg.valid = TI_K3_RING_CFG_COUNT | TI_K3_RING_CFG_MODE |
                    TI_K3_RING_CFG_SIZE;
        cfg.mode = (val >> 30) & 3;
        cfg.size = (val >> 24) & 7;
        cfg.count = val & TI_K3_RING_COUNT_MASK;
        break;
    case TI_K3_RING_CFGR_EVENT:
        ti_k3_ringacc_set_event(s, n, val & 0xffff);
        return;
    case TI_K3_RING_CFGR_ORDERID:
        s->rings[n].order_id = val & 0x1f;
        return;
    default:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: CFG write of "
                      "reserved 0x%" HWADDR_PRIx "\n", s->tisci_dev_id, addr);
        return;
    }
    if (!ti_k3_ringacc_ring_cfg(s, n, &cfg)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: ring %u RING_SIZE "
                      "0x%" PRIx64 ": QM mode or element size code above 6, "
                      "ignored\n", s->tisci_dev_id, n, val);
    }
}

static const MemoryRegionOps ti_k3_ringacc_cfg_ops = {
    .read = ti_k3_ringacc_cfg_read,
    .write = ti_k3_ringacc_cfg_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

/*
 * Proxy target (sheet 192/193 PROXY0_TARGET0_DATA, 0x1000 per proxy as
 * Linux's K3_RINGACC_PROXY_TARGET_STEP; TRM 10.2.5.2): PROXY_CTL selects
 * the queue, the access mode (0 head, 1 tail, 2 peek head, 3 peek tail,
 * not in this device) and the element size; PROXY_DATA (0x200-0x3ff)
 * holds the message right-justified (10.2.5.2.5). Each proxy buffers one
 * message in its 256 bytes of PROXY_BUF and talks to the queue in one
 * operation per message.
 */
static uint8_t *ti_k3_proxy_bytes(TIK3RingaccState *s, uint32_t p)
{
    return (uint8_t *)&s->proxy_buf_data[p * TI_K3_RINGACC_PROXY_BUF_BYTES /
                                         4];
}

/* Byte @b of the message in proxy @p's buffer. */
static uint8_t ti_k3_proxy_buf_getb(TIK3RingaccState *s, uint32_t p,
                                    uint32_t b)
{
    return extract32(s->proxy_buf_data[p * 64 + b / 4], (b % 4) * 8, 8);
}

/* Store @v as byte @b of the message in proxy @p's buffer. */
static void ti_k3_proxy_buf_putb(TIK3RingaccState *s, uint32_t p,
                                 uint32_t b, uint8_t v)
{
    uint32_t *w = &s->proxy_buf_data[p * 64 + b / 4];

    *w = deposit32(*w, (b % 4) * 8, 8, v);
}

/* Message bytes [@b, @b + @len) of proxy @p's buffer, little endian. */
static void ti_k3_proxy_buf_get(TIK3RingaccState *s, uint32_t p, uint32_t b,
                                uint8_t *out, uint32_t len)
{
    const uint32_t *w = &s->proxy_buf_data[p * 64];

    for (uint32_t i = 0; i < len; i += 4) {
        stl_le_p(out + i, w[(b + i) / 4]);
    }
}

static void ti_k3_proxy_buf_put(TIK3RingaccState *s, uint32_t p, uint32_t b,
                                const uint8_t *in, uint32_t len)
{
    uint32_t *w = &s->proxy_buf_data[p * 64];

    for (uint32_t i = 0; i < len; i += 4) {
        w[(b + i) / 4] = ldl_le_p(in + i);
    }
}

static void ti_k3_proxy_set_error(TIK3RingaccState *s, uint32_t p, bool on)
{
    bool was = s->proxy_status[p] & TI_K3_RINGACC_PROXY_ERROR;

    if (on) {
        s->proxy_status[p] |= TI_K3_RINGACC_PROXY_ERROR;
    } else {
        s->proxy_status[p] &= ~TI_K3_RINGACC_PROXY_ERROR;
    }
    if (was == on) {
        return;
    }
    trace_ti_k3_ringacc_proxy_error(s->tisci_dev_id, p, on);
    ti_k3_ringacc_send(s, s->proxy_evt_reg[p], on);
    ti_k3_ringacc_send(s, s->glb_evt, on);
}

/* TRM 10.2.5.2.6: flush the buffer, no target access, idle, the event. */
static void ti_k3_proxy_error(TIK3RingaccState *s, uint32_t p,
                              const char *why)
{
    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: proxy %u error: %s; "
                  "the buffer is flushed\n", s->tisci_dev_id, p, why);
    memset(ti_k3_proxy_bytes(s, p), 0, TI_K3_RINGACC_PROXY_BUF_BYTES);
    s->proxy_cred[p] = 0;
    s->proxy_state[p] = TI_K3_PROXY_IDLE;
    ti_k3_proxy_set_error(s, p, true);
}

/*
 * Check a data access of proxy @p at window offset @off (TRM 10.2.5.2.6,
 * 10.2.5.2.8, 10.2.5.2.9). Returns false after an error (or in error
 * mode); else the queue, the ring space, the element size and the first
 * window offset of the message (its credentials word for a
 * credentials-mode queue).
 */
static bool ti_k3_proxy_check(TIK3RingaccState *s, uint32_t p, bool write,
                              uint32_t off, uint32_t *q, uint32_t *space,
                              uint32_t *esz, uint32_t *lo)
{
    uint32_t ctl = s->proxy_ctl[p];
    uint32_t mode = (ctl >> 16) & 3, elsize = (ctl >> 24) & 7;
    uint8_t st = s->proxy_state[p];

    if (s->proxy_status[p] & TI_K3_RINGACC_PROXY_ERROR) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: proxy %u data "
                      "access in error mode (PROXY_STATUS.ERROR set), "
                      "ignored\n", s->tisci_dev_id, p);
        return false;
    }
    if (st != TI_K3_PROXY_IDLE && ctl != s->proxy_latch[p]) {
        ti_k3_proxy_error(s, p, "PROXY_CTL rewritten while a message "
                          "was under way");
        return false;
    }
    if ((st == TI_K3_PROXY_WRITE && !write) ||
        (st == TI_K3_PROXY_READ && write)) {
        ti_k3_proxy_error(s, p, write ? "a write in the middle of a read" :
                          "a read in the middle of a write");
        return false;
    }
    *q = ctl & 0xffff;
    if (elsize == 7) {
        ti_k3_proxy_error(s, p, "ELSIZE 7, 512 bytes, beyond the 256-byte "
                          "buffer");
        return false;
    }
    if (*q >= s->num_rings) {
        ti_k3_proxy_error(s, p, "no such queue");
        return false;
    }
    if (mode == 3) {
        ti_k3_proxy_error(s, p, "peek tail, not supported in this device");
        return false;
    }
    *esz = 4U << elsize;
    *space = mode * TI_K3_RING_FIFO_WINDOW;
    *lo = TI_K3_RING_FIFO_WINDOW - *esz -
          (ti_k3_ring_cred(&s->rings[*q]) ? 4 : 0);
    if (off < *lo) {
        ti_k3_proxy_error(s, p, "an access before the element");
        return false;
    }
    return true;
}

/*
 * TRM 10.2.5.2.7: the target burst of proxy @p to queue @q (window @space,
 * from @lo to the window's end) carries the attributes of the host access
 * that sends it, the final byte write or the first read, so the queue's
 * firewall checks it as that host's. False: the firewall refused it.
 * HW-VERIFY(dma): a proxy target access a firewall refuses leaves the queue as it is and sets no PROXY_STATUS.ERROR; the host's final write completes (posted) and the host's first read gets the error response with data 0, the proxy back to idle with its buffer flushed; TI: TRM 10.2.5.2.7 says the host's secure, debug, priv, privid and virtid are passed on "so that they can be firewalled during the target access", 10.2.5.2.9 lists the proxy's errors without a refused target access, the response to the host is not said; check: on the EVM, enable firewall 4128 channel q (0x45000000 + 4128 * 0x400 + q * 0x20) for the A72's Priv-ID 1 supervisor only, push a 4-byte element through proxy p (PROXY_CTL at 0x33000000 + p * 0x1000 = q | 1 << 16, then a 4-byte write at offset 0x3fc) from EL1 (RINGRT_OCC of q at 0x3c000018 + q * 0x1000 reads 1) and from EL0 (OCC stays 1, the violation in NAVSS0_UDMASS_DMSC_GLB at 0x45b0b024 with SRC_ID 4128 and DATA2 PRIV 0), then read PROXY_STATUS (0) and pop from EL0 (the read's response)
 */
static bool ti_k3_proxy_target_ok(TIK3RingaccState *s, uint32_t p,
                                  uint32_t q, uint32_t space, uint32_t lo,
                                  bool write, MemTxAttrs attrs)
{
    hwaddr a;

    if (!s->target_check) {
        return true;
    }
    a = s->target_fifo_base + (hwaddr)q * TI_K3_RING_STRIDE + space + lo;
    if (s->target_check(s->target_check_opaque, a,
                        TI_K3_RING_FIFO_WINDOW - lo, write, attrs) ==
        MEMTX_OK) {
        return true;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: proxy %u target %s of "
                  "queue %u refused by a firewall: the queue is left as it "
                  "is\n", s->tisci_dev_id, p, write ? "write" : "read", q);
    trace_ti_k3_ringacc_proxy(s->tisci_dev_id, p,
                              write ? "target-write-refused" :
                              "target-read-refused", q, s->rings[q].occ);
    return false;
}

static uint64_t ti_k3_ringacc_proxy_data_read(TIK3RingaccState *s,
                                              uint32_t p, uint32_t off,
                                              unsigned size, MemTxAttrs attrs,
                                              MemTxResult *res)
{
    uint8_t burst[TI_K3_RING_MAX_ELEM + 4], data[8];
    uint32_t q, space, esz, lo, first;

    if (!ti_k3_proxy_check(s, p, false, off, &q, &space, &esz, &lo)) {
        return 0;
    }
    first = TI_K3_RING_FIFO_WINDOW - esz;
    if (s->proxy_state[p] == TI_K3_PROXY_IDLE) {
        /* 10.2.5.2.6.2: the first read reads the target in one burst */
        if (!ti_k3_proxy_target_ok(s, p, q, space, lo, false, attrs)) {
            /* nothing read: the buffer flushed, the proxy idle */
            memset(ti_k3_proxy_bytes(s, p), 0,
                   TI_K3_RINGACC_PROXY_BUF_BYTES);
            s->proxy_cred[p] = 0;
            *res = MEMTX_ERROR;
            return 0;
        }
        s->proxy_latch[p] = s->proxy_ctl[p];
        s->proxy_state[p] = TI_K3_PROXY_READ;
        ti_k3_ring_host_begin(s, attrs, false,
                              (hwaddr)q * TI_K3_RING_STRIDE + space + lo);
        ti_k3_ring_read_op(s, q, space, lo, burst,
                           TI_K3_RING_FIFO_WINDOW - lo, true);
        ti_k3_ring_host_end(s);
        s->proxy_cred[p] = lo < first ? ldl_le_p(burst) : 0;
        ti_k3_proxy_buf_put(s, p, 0, burst + (first - lo), esz);
        trace_ti_k3_ringacc_proxy(s->tisci_dev_id, p, "target-read", q,
                                  s->rings[q].occ);
    }
    /* 10.2.5.2.6.2: the accessed bytes only (the credentials word at lo) */
    for (uint32_t i = 0; i < size; i++) {
        uint32_t b = off + i;

        data[i] = b < first ? extract32(s->proxy_cred[p], (b - lo) * 8, 8) :
                  ti_k3_proxy_buf_getb(s, p, b - first);
    }
    if (off + size == TI_K3_RING_FIFO_WINDOW) {
        s->proxy_state[p] = TI_K3_PROXY_IDLE;
    }
    return ldn_le_p(data, size);
}

static void ti_k3_ringacc_proxy_data_write(TIK3RingaccState *s, uint32_t p,
                                           uint32_t off, uint64_t val,
                                           unsigned size, MemTxAttrs attrs)
{
    uint8_t burst[TI_K3_RING_MAX_ELEM + 4], data[8];
    uint32_t q, space, esz, lo, first;
    TIK3RingResult res;

    if (!ti_k3_proxy_check(s, p, true, off, &q, &space, &esz, &lo)) {
        return;
    }
    first = TI_K3_RING_FIFO_WINDOW - esz;
    if (s->proxy_state[p] == TI_K3_PROXY_IDLE) {
        s->proxy_latch[p] = s->proxy_ctl[p];
        s->proxy_state[p] = TI_K3_PROXY_WRITE;
        memset(ti_k3_proxy_bytes(s, p), 0, TI_K3_RINGACC_PROXY_BUF_BYTES);
        s->proxy_cred[p] = 0;
    }
    /* 10.2.5.2.6.1: just the enabled bytes, at their place in the buffer */
    stq_le_p(data, val);
    for (uint32_t i = 0; i < size; i++) {
        uint32_t b = off + i;

        if (b < first) {
            s->proxy_cred[p] = deposit32(s->proxy_cred[p], (b - lo) * 8, 8,
                                         data[i]);
        } else {
            ti_k3_proxy_buf_putb(s, p, b - first, data[i]);
        }
    }
    if (off + size != TI_K3_RING_FIFO_WINDOW) {
        return;
    }
    /* 10.2.5.2.6.1: the last byte sends the whole message in one burst */
    s->proxy_state[p] = TI_K3_PROXY_IDLE;
    if (lo < first) {
        stl_le_p(burst, s->proxy_cred[p]);
    }
    ti_k3_proxy_buf_get(s, p, 0, burst + (first - lo), esz);
    if (space == TI_K3_RING_FIFO_PEEK_HEAD) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: proxy %u write in "
                      "peek mode: the queue ignores it\n", s->tisci_dev_id,
                      p);
        return;
    }
    if (!ti_k3_proxy_target_ok(s, p, q, space, lo, true, attrs)) {
        return;
    }
    ti_k3_ring_host_begin(s, attrs, true,
                          (hwaddr)q * TI_K3_RING_STRIDE + space + lo);
    res = ti_k3_ring_write_op(s, q, space, lo, burst,
                              TI_K3_RING_FIFO_WINDOW - lo, true);
    ti_k3_ring_host_end(s);
    trace_ti_k3_ringacc_proxy(s->tisci_dev_id, p, "target-write", q,
                              s->rings[q].occ);
    if (res == TI_K3_RING_OK) {
        ti_k3_ring_notify(s, q);
    }
}

/*
 * A debug read of proxy @p's data (TRM 10.2.5.2.10: an emudbg read only
 * reads the buffer, never the target, and returns no bus error): the
 * buffer at the access's place in the element of the message in progress
 * (PROXY_CTL as latched, or as now when idle), the credentials word
 * before it; no check, no state change, no error.
 * HW-VERIFY(dma): an emudbg read of a proxy's data window returns the proxy buffer's bytes at that place of the current element (the last message's data when idle), reads 0 before the element, and changes neither the proxy's state nor PROXY_STATUS nor the target ring; TI: TRM 10.2.5.2.10 says a debug read just reads the buffer and never causes a target read, the place of the data in the window is not said; check: with CCS on an A72 read 0x33000000 + p*0x1000 + 0x3F0 of a proxy p set to a message-mode ring of 16-byte elements holding one (PROXY_CTL tail, ELSIZE 2), then RINGRT_OCC of that ring (still 1) and PROXY_STATUS (0)
 */
static uint64_t ti_k3_ringacc_proxy_debug_read(TIK3RingaccState *s,
                                               uint32_t p, uint32_t off,
                                               unsigned size)
{
    uint32_t ctl = s->proxy_state[p] == TI_K3_PROXY_IDLE ?
                   s->proxy_ctl[p] : s->proxy_latch[p];
    uint32_t elsize = (ctl >> 24) & 7, first;
    uint8_t data[8] = { 0 };

    if (elsize == 7) {
        return 0;
    }
    first = TI_K3_RING_FIFO_WINDOW - (4U << elsize);
    for (uint32_t i = 0; i < size; i++) {
        uint32_t b = off + i;

        if (b >= first) {
            data[i] = ti_k3_proxy_buf_getb(s, p, b - first);
        } else if (b + 4 >= first) {
            data[i] = extract32(s->proxy_cred[p], (b + 4 - first) * 8, 8);
        }
    }
    return ldn_le_p(data, size);
}

static MemTxResult ti_k3_ringacc_proxy_read(void *opaque, hwaddr addr,
                                            uint64_t *pv, unsigned size,
                                            MemTxAttrs attrs)
{
    TIK3RingaccState *s = opaque;
    uint32_t p = addr / TI_K3_RINGACC_PROXY_STEP;
    uint32_t off = addr % TI_K3_RINGACC_PROXY_STEP;
    MemTxResult res = MEMTX_OK;

    *pv = 0;
    if (off == TI_K3_RINGACC_PROXY_CTL && size == 4) {
        *pv = s->proxy_ctl[p];
        return MEMTX_OK;
    }
    if (off == TI_K3_RINGACC_PROXY_STATUS && size == 4) {
        *pv = s->proxy_status[p];
        return MEMTX_OK;
    }
    if (off < TI_K3_RINGACC_PROXY_DATA ||
        off >= TI_K3_RINGACC_PROXY_DATA + TI_K3_RING_FIFO_WINDOW) {
        if (!attrs.debug) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: proxy read of "
                          "reserved 0x%" HWADDR_PRIx "\n", s->tisci_dev_id,
                          addr);
        }
        return MEMTX_OK;
    }
    if (attrs.debug) {
        *pv = ti_k3_ringacc_proxy_debug_read(s, p,
                                             off - TI_K3_RINGACC_PROXY_DATA,
                                             size);
        return MEMTX_OK;
    }
    *pv = ti_k3_ringacc_proxy_data_read(s, p, off - TI_K3_RINGACC_PROXY_DATA,
                                        size, attrs, &res);
    return res;
}

static MemTxResult ti_k3_ringacc_proxy_write(void *opaque, hwaddr addr,
                                             uint64_t val, unsigned size,
                                             MemTxAttrs attrs)
{
    TIK3RingaccState *s = opaque;
    uint32_t p = addr / TI_K3_RINGACC_PROXY_STEP;
    uint32_t off = addr % TI_K3_RINGACC_PROXY_STEP;

    if (off == TI_K3_RINGACC_PROXY_CTL && size == 4) {
        s->proxy_ctl[p] = val & 0x0703ffff;     /* ELSIZE, MODE, QUEUE */
        return MEMTX_OK;
    }
    if (off == TI_K3_RINGACC_PROXY_STATUS && size == 4) {
        ti_k3_proxy_set_error(s, p, val & TI_K3_RINGACC_PROXY_ERROR);
        return MEMTX_OK;
    }
    if (off < TI_K3_RINGACC_PROXY_DATA ||
        off >= TI_K3_RINGACC_PROXY_DATA + TI_K3_RING_FIFO_WINDOW) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: proxy write of "
                      "reserved 0x%" HWADDR_PRIx "\n", s->tisci_dev_id, addr);
        return MEMTX_OK;
    }
    ti_k3_ringacc_proxy_data_write(s, p, off - TI_K3_RINGACC_PROXY_DATA, val,
                                   size, attrs);
    return MEMTX_OK;
}

/*
 * 1 to 8 bytes: PROXY_CTL and PROXY_STATUS take 32-bit accesses only (any
 * other size there is logged and ignored, as a reserved offset); the data
 * window stores and returns the bytes accessed (TRM 10.2.5.2.6.1/.2).
 */
static const MemoryRegionOps ti_k3_ringacc_proxy_ops = {
    .read_with_attrs = ti_k3_ringacc_proxy_read,
    .write_with_attrs = ti_k3_ringacc_proxy_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8 },
    .impl = { .min_access_size = 1, .max_access_size = 8 },
};

/*
 * Proxy buffer (sheet 192/193 PROXY_BUF DATA_j, j = 0 to 4095): the
 * proxies' buffers, 256 bytes (64 words) each, proxy p's message from
 * word 64p on; read and written as stored words.
 */
static uint64_t ti_k3_ringacc_proxy_buf_read(void *opaque, hwaddr addr,
                                             unsigned size)
{
    TIK3RingaccState *s = opaque;

    return s->proxy_buf_data[addr / 4];
}

static void ti_k3_ringacc_proxy_buf_write(void *opaque, hwaddr addr,
                                          uint64_t val, unsigned size)
{
    TIK3RingaccState *s = opaque;

    s->proxy_buf_data[addr / 4] = val;
}

/*
 * Monitors (sheet 200/201 CFG_MON, 0x1000 each, 32: TRM Table 10-117 and
 * the memory map's 128 KB window; TRM 10.2.4.2.5.1-4): MON_CONTROL (EVT
 * 31:16, SOURCE 11:8, MODE 2:0, reset FFFF0000h), MON_QUEUE, MON_DATA0/1
 * by mode: 1 push and pop counts, 2 low and high thresholds (R/W), 3 low
 * and high watermarks, 4 the starvation count; read-only in 1, 3, 4.
 */
static uint64_t ti_k3_ringacc_mon_read(void *opaque, hwaddr addr,
                                       unsigned size)
{
    TIK3RingaccState *s = opaque;
    uint32_t m = addr / TI_K3_RINGACC_MON_STEP;
    uint32_t r = addr % TI_K3_RINGACC_MON_STEP;
    uint32_t *d = s->mon_regs[m];
    uint32_t v;

    if (r >= 0x10) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: monitor read of "
                      "reserved 0x%" HWADDR_PRIx "\n", s->tisci_dev_id, addr);
        return 0;
    }
    v = d[r / 4];
    if (r < 8) {
        return v;
    }
    switch (ti_k3_mon_mode(s, m)) {
    case TI_K3_MON_STATS:
        d[r / 4] = 0;
        break;
    case TI_K3_MON_WATERMARK:
        d[r / 4] = ti_k3_mon_occ(s, m);
        break;
    case TI_K3_MON_STARVATION:
        if (r == 8) {
            d[2] = 0;
            ti_k3_mon_event(s, m, false);
        }
        break;
    }
    return v;
}

static void ti_k3_ringacc_mon_write(void *opaque, hwaddr addr, uint64_t val,
                                    unsigned size)
{
    TIK3RingaccState *s = opaque;
    uint32_t m = addr / TI_K3_RINGACC_MON_STEP;
    uint32_t r = addr % TI_K3_RINGACC_MON_STEP;
    static const uint32_t mask[4] = { 0xffff0f07, 0xffff, ~0U, ~0U };
    uint32_t mode = ti_k3_mon_mode(s, m);

    if (r >= 0x10) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: monitor write of "
                      "reserved 0x%" HWADDR_PRIx "\n", s->tisci_dev_id, addr);
        return;
    }
    if (r >= 8) {
        if (mode == TI_K3_MON_STATS || mode == TI_K3_MON_WATERMARK ||
            mode == TI_K3_MON_STARVATION) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: monitor %u "
                          "DATA%u is read-only in mode %u\n",
                          s->tisci_dev_id, m, (r - 8) / 4, mode);
            return;
        }
        s->mon_regs[m][r / 4] = val;
        if (mode == TI_K3_MON_THRESHOLD) {
            ti_k3_mon_level(s, m, ti_k3_mon_occ(s, m));
        }
        return;
    }
    /* a new set-up: a pending event ends (to the old event number) */
    ti_k3_mon_event(s, m, false);
    s->mon_regs[m][r / 4] = val & mask[r / 4];
    if (r == 0 && (val & 0xf00) && (val & 7) && !s->mon_src_logged) {
        s->mon_src_logged = true;
        qemu_log_mask(LOG_UNIMP, "ti-k3-ringacc %u: monitor %u SOURCE %u "
                      "(reserved on this device) taken as the element "
                      "count\n", s->tisci_dev_id, m,
                      (unsigned)(val >> 8) & 0xf);
    }
    ti_k3_mon_setup(s, m);
}

static const MemoryRegionOps ti_k3_ringacc_mon_ops = {
    .read = ti_k3_ringacc_mon_read,
    .write = ti_k3_ringacc_mon_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

/* PROXY_EVT_REG_j (sheet 192/193 PROXY0_BUF_CFG, 0x1000 each) */
static uint64_t ti_k3_ringacc_proxy_evt_read(void *opaque, hwaddr addr,
                                             unsigned size)
{
    TIK3RingaccState *s = opaque;

    if (addr % TI_K3_RINGACC_EVT_STEP == 0) {
        return s->proxy_evt_reg[addr / TI_K3_RINGACC_EVT_STEP];
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: proxy event read of "
                  "reserved 0x%" HWADDR_PRIx "\n", s->tisci_dev_id, addr);
    return 0;
}

static void ti_k3_ringacc_proxy_evt_write(void *opaque, hwaddr addr,
                                          uint64_t val, unsigned size)
{
    TIK3RingaccState *s = opaque;
    uint32_t p = addr / TI_K3_RINGACC_EVT_STEP;
    bool err;

    if (addr % TI_K3_RINGACC_EVT_STEP == 0) {
        /* a pending error event moves to the new number */
        err = s->proxy_status[p] & TI_K3_RINGACC_PROXY_ERROR;
        if (err) {
            ti_k3_ringacc_send(s, s->proxy_evt_reg[p], false);
        }
        s->proxy_evt_reg[p] = val & 0xffff;
        if (err) {
            ti_k3_ringacc_send(s, s->proxy_evt_reg[p], true);
        }
        return;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: proxy event write of "
                  "reserved 0x%" HWADDR_PRIx "\n", s->tisci_dev_id, addr);
}

static const MemoryRegionOps ti_k3_ringacc_proxy_evt_ops = {
    .read = ti_k3_ringacc_proxy_evt_read,
    .write = ti_k3_ringacc_proxy_evt_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static const MemoryRegionOps ti_k3_ringacc_proxy_buf_ops = {
    .read = ti_k3_ringacc_proxy_buf_read,
    .write = ti_k3_ringacc_proxy_buf_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

/*
 * ISC (sheet 201/202 RINGACC0_ISC, 0x20 per ring: RING_CONTROL_j at +0,
 * RING_CONTROL2_j at +4): stored; LOCK (W1TS) freezes both until reset.
 * The credential replacement itself is not applied.
 */
static uint64_t ti_k3_ringacc_isc_read(void *opaque, hwaddr addr,
                                       unsigned size)
{
    TIK3RingaccState *s = opaque;
    uint32_t n = addr / TI_K3_RINGACC_ISC_STEP;

    if (n < s->num_rings) {
        switch (addr % TI_K3_RINGACC_ISC_STEP) {
        case 0x0:
            return s->isc_ctl[n];
        case 0x4:
            return s->isc_ctl2[n];
        }
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: ISC read of reserved "
                  "0x%" HWADDR_PRIx "\n", s->tisci_dev_id, addr);
    return 0;
}

static void ti_k3_ringacc_isc_write(void *opaque, hwaddr addr, uint64_t val,
                                    unsigned size)
{
    TIK3RingaccState *s = opaque;
    uint32_t n = addr / TI_K3_RINGACC_ISC_STEP;
    uint32_t reg = addr % TI_K3_RINGACC_ISC_STEP;

    if (n >= s->num_rings || (reg != 0x0 && reg != 0x4)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: ISC write of "
                      "reserved 0x%" HWADDR_PRIx "\n", s->tisci_dev_id, addr);
        return;
    }
    if (s->isc_ctl[n] & TI_K3_ISC_CTL_LOCK) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: ISC region %u is "
                      "locked, write of 0x%" PRIx64 " ignored\n",
                      s->tisci_dev_id, n, val);
        return;
    }
    if (reg == 0x4) {
        s->isc_ctl2[n] = val & TI_K3_ISC_CTL2_MASK;
        return;
    }
    s->isc_ctl[n] = val & TI_K3_ISC_CTL_MASK;
}

static const MemoryRegionOps ti_k3_ringacc_isc_ops = {
    .read = ti_k3_ringacc_isc_read,
    .write = ti_k3_ringacc_isc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static uint64_t ti_k3_ringacc_proxy_gcfg_read(void *opaque, hwaddr addr,
                                              unsigned size)
{
    TIK3RingaccState *s = opaque;

    switch (addr) {
    case 0x0:
        return s->proxy_pid;
    case 0x4:
        return s->proxy_config;
    case 0x14:
        return s->glb_evt;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: proxy GCFG read of "
                  "reserved 0x%" HWADDR_PRIx "\n", s->tisci_dev_id, addr);
    return 0;
}

static void ti_k3_ringacc_proxy_gcfg_write(void *opaque, hwaddr addr,
                                           uint64_t val, unsigned size)
{
    TIK3RingaccState *s = opaque;

    if (addr == 0x14) {
        s->glb_evt = val & 0xffff;              /* GLB_EVT ERR_EVENT */
        return;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-ringacc %u: write of 0x%" PRIx64
                  " to read-only proxy GCFG offset 0x%" HWADDR_PRIx "\n",
                  s->tisci_dev_id, val, addr);
}

static const MemoryRegionOps ti_k3_ringacc_gcfg_ops = {
    .read = ti_k3_ringacc_gcfg_read,
    .write = ti_k3_ringacc_gcfg_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static const MemoryRegionOps ti_k3_ringacc_proxy_gcfg_ops = {
    .read = ti_k3_ringacc_proxy_gcfg_read,
    .write = ti_k3_ringacc_proxy_gcfg_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

static void ti_k3_ringacc_reset_hold(Object *obj, ResetType type)
{
    TIK3RingaccState *s = TI_K3_RINGACC(obj);

    if (!s->rings) {
        return;
    }
    /* The INTA is reset with the SoC: no events from here. */
    memset(s->rings, 0, s->num_rings * sizeof(*s->rings));
    for (uint32_t n = 0; n < s->num_rings; n++) {
        s->rings[n].event = TI_K3_EVENT_NONE;
    }
    s->trace_ctl = 0;
    s->trace_len = 0;
    s->trace_count = 0;
    s->ovrflow = 0;                             /* OVRFLOW reset 0h */
    s->error_evt = 0xffff;                      /* ERROR_EVT reset FFFFh */
    s->error_log = 0;
    s->error_pending = false;
    s->glb_evt = 0xffff;                        /* GLB_EVT reset FFFFh */
    memset(s->proxy_ctl, 0, sizeof(s->proxy_ctl));
    memset(s->proxy_status, 0, sizeof(s->proxy_status));
    memset(s->proxy_buf_data, 0, sizeof(s->proxy_buf_data));
    memset(s->proxy_state, 0, sizeof(s->proxy_state));
    memset(s->proxy_latch, 0, sizeof(s->proxy_latch));
    memset(s->proxy_cred, 0, sizeof(s->proxy_cred));
    memset(s->mon_regs, 0, sizeof(s->mon_regs));
    memset(s->mon_up, 0, sizeof(s->mon_up));
    for (int i = 0; i < TI_K3_RINGACC_MONITORS; i++) {
        s->mon_regs[i][0] = 0xffff0000;         /* MON_CONTROL reset */
    }
    for (int i = 0; i < TI_K3_RINGACC_PROXIES; i++) {
        s->proxy_evt_reg[i] = 0xffff;           /* PROXY_EVT_REG reset */
    }
    memset(s->isc_ctl, 0, sizeof(s->isc_ctl));
    memset(s->isc_ctl2, 0, sizeof(s->isc_ctl2));
}

/* "trace-last": the last trace message, words in hex, space separated. */
static char *ti_k3_ringacc_get_trace_last(Object *obj, Error **errp)
{
    TIK3RingaccState *s = TI_K3_RINGACC(obj);
    GString *g = g_string_new("");

    for (uint32_t i = 0; i < s->trace_len; i++) {
        g_string_append_printf(g, "%s%08x", i ? " " : "", s->trace_msg[i]);
    }
    return g_string_free(g, false);
}

static void ti_k3_ringacc_realize(DeviceState *dev, Error **errp)
{
    TIK3RingaccState *s = TI_K3_RINGACC(dev);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);
    Object *obj = OBJECT(dev);
    uint64_t rsize;

    if (s->num_rings < 1 || s->num_rings > TI_K3_RINGACC_MAX_RINGS) {
        error_setg(errp, "ti-k3-ringacc: num-rings must be 1..%u",
                   TI_K3_RINGACC_MAX_RINGS);
        return;
    }
    s->rings = g_new0(TIK3Ring, s->num_rings);
    if (s->dst_mr) {
        address_space_init(&s->dst_as, s->dst_mr, "ti-k3-ringacc.dst");
        s->dst = &s->dst_as;
    } else {
        s->dst = &address_space_memory;
    }
    object_property_add_uint32_ptr(obj, "trace-count", &s->trace_count,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_str(obj, "trace-last", ti_k3_ringacc_get_trace_last,
                            NULL);
    for (uint32_t n = 0; n < s->num_rings; n++) {
        s->rings[n].event = TI_K3_EVENT_NONE;
    }
    rsize = (uint64_t)s->num_rings * TI_K3_RING_STRIDE;

    memory_region_init_io(&s->rt, obj, &ti_k3_ringacc_rt_ops, s,
                          "ti-k3-ringacc.rt", rsize);
    memory_region_init_io(&s->fifos, obj, &ti_k3_ringacc_fifo_ops, s,
                          "ti-k3-ringacc.fifos", rsize);
    memory_region_init_io(&s->proxy_gcfg, obj, &ti_k3_ringacc_proxy_gcfg_ops,
                          s, "ti-k3-ringacc.proxy-gcfg",
                          TI_K3_RINGACC_PROXY_GCFG_SIZE);
    memory_region_init_io(&s->proxy_target, obj, &ti_k3_ringacc_proxy_ops, s,
                          "ti-k3-ringacc.proxy-target",
                          TI_K3_RINGACC_PROXY_TARGET_SIZE);
    memory_region_init_io(&s->cfg, obj, &ti_k3_ringacc_cfg_ops, s,
                          "ti-k3-ringacc.cfg",
                          (uint64_t)s->num_rings * TI_K3_RING_CFG_STRIDE);
    memory_region_init_io(&s->gcfg, obj, &ti_k3_ringacc_gcfg_ops, s,
                          "ti-k3-ringacc.gcfg", TI_K3_RINGACC_GCFG_SIZE);
    sysbus_init_mmio(sbd, &s->rt);
    sysbus_init_mmio(sbd, &s->fifos);
    sysbus_init_mmio(sbd, &s->proxy_gcfg);
    sysbus_init_mmio(sbd, &s->proxy_target);
    sysbus_init_mmio(sbd, &s->cfg);
    sysbus_init_mmio(sbd, &s->gcfg);
    memory_region_init_io(&s->proxy_buf, obj, &ti_k3_ringacc_proxy_buf_ops, s,
                          "ti-k3-ringacc.proxy-buf",
                          TI_K3_RINGACC_PROXY_BUF_WORDS * 4);
    sysbus_init_mmio(sbd, &s->proxy_buf);
    memory_region_init_io(&s->mon, obj, &ti_k3_ringacc_mon_ops, s,
                          "ti-k3-ringacc.mon",
                          TI_K3_RINGACC_MONITORS * TI_K3_RINGACC_MON_STEP);
    sysbus_init_mmio(sbd, &s->mon);
    memory_region_init_io(&s->proxy_evt, obj, &ti_k3_ringacc_proxy_evt_ops, s,
                          "ti-k3-ringacc.proxy-evt",
                          TI_K3_RINGACC_PROXIES * TI_K3_RINGACC_EVT_STEP);
    sysbus_init_mmio(sbd, &s->proxy_evt);
    /* 0x20 per ring, the TRM memory map's 32 KB (1024) and 16 KB (286) */
    memory_region_init_io(&s->isc, obj, &ti_k3_ringacc_isc_ops, s,
                          "ti-k3-ringacc.isc",
                          pow2ceil((uint64_t)s->num_rings *
                                   TI_K3_RINGACC_ISC_STEP));
    sysbus_init_mmio(sbd, &s->isc);
}

static void ti_k3_ringacc_finalize(Object *obj)
{
    TIK3RingaccState *s = TI_K3_RINGACC(obj);

    g_free(s->rings);
}

static int ti_k3_ringacc_post_load(void *opaque, int version_id)
{
    TIK3RingaccState *s = opaque;

    for (uint32_t n = 0; n < s->num_rings; n++) {
        TIK3Ring *r = &s->rings[n];

        r->count &= TI_K3_RING_COUNT_MASK;
        if (r->size > TI_K3_RING_SIZE_MAX || r->mode > TI_K3_RING_MODE_QM ||
            r->occ > r->count || (r->count && (r->indx >= r->count ||
                                               r->hwindx >= r->count))) {
            return -EINVAL;
        }
    }
    for (int p = 0; p < TI_K3_RINGACC_PROXIES; p++) {
        if (s->proxy_state[p] > TI_K3_PROXY_READ) {
            return -EINVAL;
        }
    }
    return 0;
}

static const VMStateDescription vmstate_ti_k3_ring = {
    .name = "ti-k3-ring",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT64(base, TIK3Ring),
        VMSTATE_UINT32(count, TIK3Ring),
        VMSTATE_UINT32(occ, TIK3Ring),
        VMSTATE_UINT32(indx, TIK3Ring),
        VMSTATE_UINT32(hwindx, TIK3Ring),
        VMSTATE_UINT16(event, TIK3Ring),
        VMSTATE_UINT16(virtid, TIK3Ring),
        VMSTATE_UINT8(mode, TIK3Ring),
        VMSTATE_UINT8(size, TIK3Ring),
        VMSTATE_UINT8(order_id, TIK3Ring),
        VMSTATE_UINT8(asel, TIK3Ring),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_k3_ringacc = {
    .name = TYPE_TI_K3_RINGACC,
    .version_id = 3,
    .minimum_version_id = 1,
    .post_load = ti_k3_ringacc_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_STRUCT_VARRAY_POINTER_UINT32(rings, TIK3RingaccState,
                                             num_rings, vmstate_ti_k3_ring,
                                             TIK3Ring),
        /* versions 1-2: the gathered push (ring, space, 256 bytes), gone */
        VMSTATE_UNUSED(4 + 4 + TI_K3_RING_MAX_ELEM),
        VMSTATE_UINT32_V(trace_ctl, TIK3RingaccState, 2),
        VMSTATE_UINT32_V(ovrflow, TIK3RingaccState, 2),
        VMSTATE_UINT32_V(error_evt, TIK3RingaccState, 2),
        VMSTATE_UINT32_V(glb_evt, TIK3RingaccState, 2),
        VMSTATE_UINT32_ARRAY_V(proxy_ctl, TIK3RingaccState,
                               TI_K3_RINGACC_PROXIES, 2),
        VMSTATE_UINT32_ARRAY_V(proxy_status, TIK3RingaccState,
                               TI_K3_RINGACC_PROXIES, 2),
        VMSTATE_UINT32_ARRAY_V(proxy_buf_data, TIK3RingaccState,
                               TI_K3_RINGACC_PROXY_BUF_WORDS, 2),
        VMSTATE_UINT32_2DARRAY_V(mon_regs, TIK3RingaccState,
                                 TI_K3_RINGACC_MONITORS, 4, 2),
        VMSTATE_UINT32_ARRAY_V(proxy_evt_reg, TIK3RingaccState,
                               TI_K3_RINGACC_PROXIES, 2),
        VMSTATE_UINT32_V(error_log, TIK3RingaccState, 3),
        VMSTATE_BOOL_V(error_pending, TIK3RingaccState, 3),
        VMSTATE_UINT8_ARRAY_V(proxy_state, TIK3RingaccState,
                              TI_K3_RINGACC_PROXIES, 3),
        VMSTATE_UINT32_ARRAY_V(proxy_latch, TIK3RingaccState,
                               TI_K3_RINGACC_PROXIES, 3),
        VMSTATE_UINT32_ARRAY_V(proxy_cred, TIK3RingaccState,
                               TI_K3_RINGACC_PROXIES, 3),
        VMSTATE_BOOL_ARRAY_V(mon_up, TIK3RingaccState,
                             TI_K3_RINGACC_MONITORS, 3),
        VMSTATE_UINT32_ARRAY_V(isc_ctl, TIK3RingaccState,
                               TI_K3_RINGACC_MAX_RINGS, 3),
        VMSTATE_UINT32_ARRAY_V(isc_ctl2, TIK3RingaccState,
                               TI_K3_RINGACC_MAX_RINGS, 3),
        VMSTATE_END_OF_LIST()
    },
};

static const Property ti_k3_ringacc_props[] = {
    DEFINE_PROP_UINT32("num-rings", TIK3RingaccState, num_rings, 1024),
    DEFINE_PROP_UINT16("tisci-dev-id", TIK3RingaccState, tisci_dev_id, 0),
    DEFINE_PROP_UINT16("route-id", TIK3RingaccState, route_id, 0),
    DEFINE_PROP_STRING("route-name", TIK3RingaccState, route_name),
    DEFINE_PROP_UINT32("revision", TIK3RingaccState, revision, 0x663c0101),
    DEFINE_PROP_UINT32("proxy-pid", TIK3RingaccState, proxy_pid, 0x66349100),
    DEFINE_PROP_UINT32("proxy-config", TIK3RingaccState, proxy_config, 0x40),
    DEFINE_PROP_LINK("inta", TIK3RingaccState, inta, TYPE_TI_K3_INTA,
                     TIK3IntaState *),
    DEFINE_PROP_LINK("dst-memory", TIK3RingaccState, dst_mr,
                     TYPE_MEMORY_REGION, MemoryRegion *),
};

static void ti_k3_ringacc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = ti_k3_ringacc_realize;
    dc->vmsd = &vmstate_ti_k3_ringacc;
    rc->phases.hold = ti_k3_ringacc_reset_hold;
    device_class_set_props(dc, ti_k3_ringacc_props);
}

static const TypeInfo ti_k3_ringacc_types[] = {
    {
        .name = TYPE_TI_K3_RINGACC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIK3RingaccState),
        .instance_finalize = ti_k3_ringacc_finalize,
        .class_init = ti_k3_ringacc_class_init,
    },
};

DEFINE_TYPES(ti_k3_ringacc_types)
