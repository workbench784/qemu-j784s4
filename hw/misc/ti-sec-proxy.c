/*
 * TI SEC PROXY SysBus device
 *
 * Copyright (c) 2025 CMBLU Energy AG
 * Author: Wadim Mueller <wafgo01@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TI K3 SoCs use it as mailbox transport to the DMSC/SYSFW endpoint.
 *
 * Origin: the AM64x QEMU series by Wadim Mueller. Reworked to be SoC data
 * driven so that other K3 SoCs (J784S4) can use it.
 *
 * Reference: the "ti,am654-secure-proxy" layout as driven by Linux
 * drivers/mailbox/ti-msgmgr.c (am654_desc):
 *   - each thread t owns a 0x1000 window in each of the three regions;
 *   - rt:          thread status at 0x1000 * t (CUR_CNT bits 7:0);
 *   - scfg:        thread control at 0x1000 + 0x1000 * t, DIR bit 31
 *                  (1: firmware-to-host, the host reads; 0: host writes);
 *   - target_data: message words 0x4..0x3c of the thread window (15 words,
 *                  60 bytes); the access to 0x3c is the commit point.
 *
 * SoC data (properties): "num-threads" (<= 512), "region-size" (size of the
 * scfg, rt and target_data regions, must hold num-threads windows),
 * "read-threads" (the firmware-to-host threads) and "read-thread-depths"
 * (their queue depths, in the order of "read-threads"). With "read-threads"
 * empty the AM64x rule applies: even threads are read threads, odd are
 * write threads. Without "read-thread-depths" every read thread holds
 * SEC_PROXY_READ_DEPTH_DEFAULT (8, chosen) messages. "read-thread-sources"
 * (one per read thread) is the SRC_THR its messages carry in the private
 * word (TRM SPRUJ52E 10.2.6.2.2.2; the J784S4: the DM's write thread that
 * TISCI sec_proxy.html names for the host's response or notify thread).
 * "write-threads" and "write-thread-credits" (one per write thread) give
 * TI's allocation of the host-to-firmware threads and their Number of
 * Messages: the thread's credits and the reset of SCFG THREAD_CTL MAX_CNT
 * (also set for read threads, to their depth), which RT STATUS MAX_CNT
 * reads; a thread in neither list is unallocated and its STATUS reads 0
 * (workbook sheet 204 reset). Without "write-threads" every other thread
 * writes with 16 credits (the AM64x). "mmrs-pid" and
 * "mmrs-config" are the reset values of the MMRS pid and config registers
 * (the SoC's register workbook); 0, the default, keeps the AM64x ones.
 *
 * Who writes: this device takes every write that reaches it. On the
 * J784S4 the SoC's firewalls (hw/arm/ti-j784s4-fwl.c) keep the mmrs, rt
 * and scfg regions TIFS's, as system firmware sets them at boot (TISCI
 * J784S4 Firewall Descriptions 4688/4704, 6152/6156: "tifs,rwcd",
 * "everyone,r"): a host's write there is blocked before it gets here,
 * and qtest's too while the firewall model's check-other is off (its
 * qtest-host-fwls; with check-other on, qtest is the master other-privid
 * and its writes land as TIFS's while that is 202, the default). TIFS
 * (the DMSC model) uses the C interface below, never the bus.
 *
 * Read threads queue: each push appends a message, up to the thread's
 * depth, and the status count (CUR_CNT) is the number queued; reading the
 * completion byte (the message's final byte, 0x3f, by an access of any
 * size that holds it: 8, 16, 32 or 64 bits) takes the oldest, and the next one is then
 * readable; with none left the thread reads an all-0 message (TRM SPRUJ52E
 * 10.2.6.2.6.2, 10.2.6.2.2.3). A push to a full thread is dropped and
 * logged (LOG_GUEST_ERROR); the messages queued stay as they are. A write
 * thread sends its message when its completion byte is written. A debug
 * read (MemTxAttrs.debug: gdbstub, the monitor) has no side effect and
 * reads the current buffer (TRM 10.2.6.2.13).
 *
 * Not modelled:
 *   - credits: a write thread reports its "write-thread-credits" (16
 *     without them), unless its receiver set them
 *     (ti_sec_proxy_set_credits(), the DMSC: its queue's free slots);
 *     then a commit with no credit left is not sent (logged) and stays in
 *     the buffer until the completion byte is written again; a write
 *     thread with no receiver keeps its credits (its messages go nowhere);
 *   - read thread queue depths other than SoC data: TI's real depth of a
 *     thread not given in "read-thread-depths" is unknown here;
 *   - scfg (TI register workbook sheets 203/204): the global BUFFER,
 *     TARGET and ORDERID registers and per thread CTL MAX_CNT/QUEUE,
 *     EVT_MAP and DST are stored with TI's resets, DIR reads the model's
 *     direction (a write that would turn a thread round is logged, not
 *     taken); BUFFER_L/H place the external buffer (ti_sec_proxy_ext_msg()),
 *     TARGET is not used, and the threads the DMSC sends and takes on
 *     (TI's allocation) keep their fixed routing;
 *   - the queue route (since 2026-12-01; ti_sec_proxy_route()): an
 *     outbound thread with no firmware receiver sends its message to the
 *     target queue its THREAD_CTL QUEUE names (TRM 10.2.6.2.1.1,
 *     10.2.6.2.8); the inbound thread its THREAD_DST names takes it when
 *     its own QUEUE is that queue (workbook THREAD_DST "based on the
 *     queue numbers"): the message, its private word SRC_THR the sender
 *     (10.2.6.2.2.2), joins that thread's queue, and the sender's credit
 *     comes back when it is read (10.2.6.2.2.1). Such a thread's credits
 *     are its THREAD_CTL MAX_CNT (written MAX_CNT loads them and
 *     allocates the thread), a send takes one, a completion with none
 *     left keeps the message (10.2.6.2.6.1). A queue no inbound thread
 *     of the proxy takes is a ring of the ring accelerator: the 64-byte
 *     target write burst (10.2.6.2.1.1 eq. 17, ti_sec_proxy_burst())
 *     pushes the message, private word first, to the ring at TARGET +
 *     queue * 4 KB of the linked ring accelerator's FIFOS window
 *     (ti_sec_proxy_set_target_ring()), taking a credit; a burst the
 *     ring does not take loses the message, the credit kept; one outside
 *     the window is logged under -d unimp.
 *     The route needs THREAD_DST written since the reset (the reset's
 *     QUEUE 0 / DST 0 everywhere is not TIFS's boot programming);
 *   - an inbound thread on the queue route holds messages past its depth
 *     (the rest of its target ring, up to SEC_PROXY_SPILL_MAX); its count
 *     CUR_CNT saturates at 255 and loses the arrivals past it, so after a
 *     saturate it reads 0 (the empty message) with messages still in the
 *     ring, read once later arrivals count again (TRM 10.2.6.2.2.1);
 *   - when num-threads windows fill the scfg region exactly, the control
 *     register of the last thread (at 0x1000 * num-threads) lies outside
 *     it (the J784S4's 370 threads fit their 2 MiB regions, its MCU
 *     proxy's 90 their 512 KiB);
 *   - rt: THR_CNT stored; STATUS ERROR set by the error state (TRM
 *     10.2.6.2.6.5: an access past the message, the wrong direction),
 *     cleared by writing it 0;
 *   - threshold and error events (TRM 10.2.6.2.10-11): levels of the
 *     EVT_MAP THR_EVT / ERR_EVT global events into the INTA given by
 *     ti_sec_proxy_set_inta() (J784S4 main proxy: the main NAVSS INTA;
 *     the MCU and SA3 proxies and the AM64x have none, so no event); the
 *     global error event GLB_EVT is stored only (no condition for it in
 *     TI's documents), logged under -d unimp;
 *   - MMRS: pid, config and glb_evt only, with AM64x reset values unless
 *     "mmrs-pid"/"mmrs-config" set them (config does not follow
 *     "num-threads");
 *   - one interrupt line for all threads, raised by a push, lowered when a
 *     completed read empties its thread;
 *   - migration: the MMRs and per thread its message count and the 16
 *     message words (a read thread's oldest message, a write thread's
 *     words written before the commit); a read thread's further messages
 *     in the subsection "ti-sec-proxy/thread/queue". Committed requests
 *     wait in the DMSC's queue, which migrates them; the credits a
 *     receiver set (ti_sec_proxy_set_credits()) are the thread counts
 *     saved here.
 */

#include "qemu/osdep.h"
#include "qemu/cutils.h"
#include "hw/misc/ti-sec-proxy.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "hw/core/sysbus.h"
#include "hw/core/register.h"
#include "qemu/log.h"
#include "qapi/error.h"
#include "hw/intc/ti-k3-inta.h"
#include "hw/dma/ti-k3-ringacc.h"
#include "hw/core/irq.h"
#include "system/address-spaces.h"
#include "qemu/bswap.h"
#include "trace.h"

#define SEC_PROXY_MAX_MSG (16)

REG32(SEC_PROXY_0_thread_status, 0x0)
FIELD(SEC_PROXY_0_thread_status, ERROR, 31, 1)
FIELD(SEC_PROXY_0_thread_status, DIR, 30, 1)
FIELD(SEC_PROXY_0_thread_status, MAX_CNT, 16, 8)
FIELD(SEC_PROXY_0_thread_status, CUR_CNT, 0, 8)

REG32(SEC_PROXY_0_thread_threshold, 0x4)
FIELD(SEC_PROXY_0_thread_threshold, THR_CNT, 0, 8)

REG32(SEC_PROXY_0_thread_private, 0x0)
FIELD(SEC_PROXY_0_thread_private, SRC_THR, 0, 10)

REG32(SEC_PROXY_0_thread_message, 0x4)

REG32(SEC_PROXY_0_buffer_l, 0x0)
REG32(SEC_PROXY_0_buffer_h, 0x4)
FIELD(SEC_PROXY_0_buffer_h, BASE_H, 0, 16)

REG32(SEC_PROXY_0_target_l, 0x8)
REG32(SEC_PROXY_0_target_h, 0xc)
FIELD(SEC_PROXY_0_target_h, TARGET_H, 0, 16)

REG32(SEC_PROXY_0_orderid, 0x10)
FIELD(SEC_PROXY_0_orderid, ORDERID, 0, 4)
FIELD(SEC_PROXY_0_orderid, REPLACE, 4, 1)

REG32(SEC_PROXY_0_thread_ctl, 0x0)
FIELD(SEC_PROXY_0_thread_ctl, QUEUE, 0, 16)
FIELD(SEC_PROXY_0_thread_ctl, MAX_CNT, 16, 8)
FIELD(SEC_PROXY_0_thread_ctl, DIR, 31, 1)

REG32(SEC_PROXY_0_thread_evt_map, 0x4)
FIELD(SEC_PROXY_0_thread_evt_map, THR_EVT, 0, 16)
FIELD(SEC_PROXY_0_thread_evt_map, ERR_EVT, 16, 16)

REG32(SEC_PROXY_0_thread_dst, 0x8)
FIELD(SEC_PROXY_0_thread_dst, THREAD, 0, 16)

REG32(SEC_PROXY_0_pid, 0x0)
FIELD(SEC_PROXY_0_pid, SCHEME, 30, 2)
FIELD(SEC_PROXY_0_pid, BU, 28, 2)
FIELD(SEC_PROXY_0_pid, FUNC, 16, 12)
FIELD(SEC_PROXY_0_pid, RTL, 11, 5)
FIELD(SEC_PROXY_0_pid, MAJOR, 8, 3)
FIELD(SEC_PROXY_0_pid, CUSTOM, 6, 2)
FIELD(SEC_PROXY_0_pid, MINOR, 0, 6)

REG32(SEC_PROXY_0_config, 0x4)
FIELD(SEC_PROXY_0_config, MSG_SIZE, 16, 16)
FIELD(SEC_PROXY_0_config, THREADS, 0, 16)

REG32(SEC_PROXY_0_glb_evt, 0x14)
FIELD(SEC_PROXY_0_glb_evt, ERR_EVENT, 0, 16)

/*
 * GLB_EVT ERR_EVENT 15:0 (sheet 203 l.31-35): "Global error event
 * destination. 0xFFFF disables the event". TI's documents name no
 * condition that raises the global error (TRM 10.2.6 searched), so the
 * value is stored and no event is sent: a stub, logged under -d unimp.
 */
static void ti_sec_proxy_glb_evt_post_write(RegisterInfo *reg, uint64_t val)
{
    if ((val & 0xffff) != TI_K3_EVENT_NONE) {
        qemu_log_mask(LOG_UNIMP, "ti-sec-proxy: GLB_EVT ERR_EVENT 0x%04x "
                      "stored; the global error event is not modelled\n",
                      (unsigned)(val & 0xffff));
    }
}

static RegisterAccessInfo sec_proxy_mmrs_regs_info[] = {
    {
        .name = "SEC_PROXY_0_pid",
        .addr = A_SEC_PROXY_0_pid,
        .ro = 0xffffffff,
        .reset = 1714843904,
    },
    {
        .name = "SEC_PROXY_0_config",
        .addr = A_SEC_PROXY_0_config,
        .ro = 0xffffffff,
        .reset = 4194380,
    },
    {
        .name = "SEC_PROXY_0_glb_evt",
        .addr = A_SEC_PROXY_0_glb_evt,
        .rsvd = 0xffff0000,
        .reset = 65535,
        .post_write = ti_sec_proxy_glb_evt_post_write,
    }
};

static const MemoryRegionOps ti_sec_proxy_scfg_ops;
static void ti_sec_proxy_events(TISecProxyState *s,
                                struct TISecProxyThreadInfo *ti);
static const MemoryRegionOps ti_sec_proxy_rt_ops;
static const MemoryRegionOps ti_sec_proxy_target_ops;

static bool ti_sec_proxy_is_read_thread(TISecProxyState *s, uint32_t t)
{
    if (s->num_read_threads == 0) {
        /* AM64x rule: even threads are firmware-to-host, odd host-to-fw. */
        return (t % 2) == 0;
    }
    for (uint32_t i = 0; i < s->num_read_threads; i++) {
        if (s->read_threads[i] == t) {
            return true;
        }
    }
    return false;
}

/* Depth of read thread t: its "read-thread-depths" entry, or the default. */
static uint32_t ti_sec_proxy_read_depth(TISecProxyState *s, uint32_t t)
{
    for (uint32_t i = 0; i < s->num_read_thread_depths; i++) {
        if (s->read_threads[i] == t) {
            return s->read_thread_depths[i];
        }
    }
    return SEC_PROXY_READ_DEPTH_DEFAULT;
}

/* Index of thread t in the uint32 list @l of @n entries, or -1. */
static int ti_sec_proxy_list_find(const uint32_t *l, uint32_t n, uint32_t t)
{
    for (uint32_t i = 0; i < n; i++) {
        if (l[i] == t) {
            return i;
        }
    }
    return -1;
}

/*
 * RT STATUS CUR_CNT: an outbound thread's credits; an inbound thread's
 * pending messages as its count saw them. TRM SPRUJ52E 10.2.6.2.2.1: "The
 * credit count saturates at 255, so if there can be more messages in the
 * system for that proxy thread than 255 then multiple proxy threads
 * should be used, or the count can become mismatched after a saturate."
 */
static uint32_t ti_sec_proxy_cur(const struct TISecProxyThreadInfo *ti)
{
    return ti->is_outbound ? ti->num_messages :
           ti->num_messages + ti->num_spill - ti->lost;
}

/* Slot of the n-th message of a read thread, n = 0 the oldest. */
static uint32_t *ti_sec_proxy_slot(struct TISecProxyThreadInfo *ti,
                                   uint32_t n)
{
    return n ? &ti->queue[(n - 1) * SEC_PROXY_MSG_MAX_WORDS]
             : ti->current_message;
}

static void ti_sec_proxy_realize(DeviceState *dev_soc, Error **errp)
{
    ERRP_GUARD();
    TISecProxyState *s = TI_SEC_PROXY(dev_soc);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev_soc);

    if (s->num_threads == 0 || s->num_threads > SEC_PROXY_MAX_THREADS) {
        error_setg(errp, "ti-sec-proxy: num-threads=%u, must be 1..%u",
                   s->num_threads, SEC_PROXY_MAX_THREADS);
        return;
    }
    if ((uint64_t)s->num_threads * SEC_PROXY_THREAD_STRIDE > s->region_size) {
        error_setg(errp, "ti-sec-proxy: region-size=0x%" PRIx64
                   " too small for %u threads of 0x%x bytes",
                   s->region_size, s->num_threads, SEC_PROXY_THREAD_STRIDE);
        return;
    }
    for (uint32_t i = 0; i < s->num_read_threads; i++) {
        if (s->read_threads[i] >= s->num_threads) {
            error_setg(errp, "ti-sec-proxy: read-threads[%u]=%u, must be "
                       "below num-threads=%u", i, s->read_threads[i],
                       s->num_threads);
            return;
        }
    }
    if (s->num_read_thread_depths &&
        s->num_read_thread_depths != s->num_read_threads) {
        error_setg(errp, "ti-sec-proxy: read-thread-depths has %u entries, "
                   "read-threads %u", s->num_read_thread_depths,
                   s->num_read_threads);
        return;
    }
    if (s->num_read_thread_sources &&
        s->num_read_thread_sources != s->num_read_threads) {
        error_setg(errp, "ti-sec-proxy: read-thread-sources has %u entries, "
                   "read-threads %u", s->num_read_thread_sources,
                   s->num_read_threads);
        return;
    }
    if (s->num_write_thread_credits != s->num_write_threads) {
        error_setg(errp, "ti-sec-proxy: write-thread-credits has %u "
                   "entries, write-threads %u", s->num_write_thread_credits,
                   s->num_write_threads);
        return;
    }
    for (uint32_t i = 0; i < s->num_write_threads; i++) {
        if (s->write_threads[i] >= s->num_threads ||
            ti_sec_proxy_list_find(s->read_threads, s->num_read_threads,
                                   s->write_threads[i]) >= 0 ||
            s->write_thread_credits[i] == 0 ||
            s->write_thread_credits[i] > UINT8_MAX) {
            error_setg(errp, "ti-sec-proxy: write-threads[%u]=%u (credits "
                       "%u): past num-threads, also a read thread, or "
                       "credits not 1..255", i, s->write_threads[i],
                       s->write_thread_credits[i]);
            return;
        }
    }
    for (uint32_t i = 0; i < s->num_read_thread_depths; i++) {
        if (s->read_thread_depths[i] == 0 ||
            s->read_thread_depths[i] > SEC_PROXY_READ_DEPTH_MAX) {
            error_setg(errp, "ti-sec-proxy: read-thread-depths[%u]=%u, must "
                       "be 1..%u", i, s->read_thread_depths[i],
                       SEC_PROXY_READ_DEPTH_MAX);
            return;
        }
    }

    memory_region_init_io(&s->iomem_scfg, OBJECT(s), &ti_sec_proxy_scfg_ops, s,
                          "ti-sec-proxy-scfg", s->region_size);
    sysbus_init_mmio(sbd, &s->iomem_scfg);

    memory_region_init_io(&s->iomem_rt, OBJECT(s), &ti_sec_proxy_rt_ops, s,
                          "ti-sec-proxy-rt", s->region_size);
    sysbus_init_mmio(sbd, &s->iomem_rt);

    memory_region_init_io(&s->iomem_target_data, OBJECT(s),
                          &ti_sec_proxy_target_ops, s, "ti-sec-proxy-target",
                          s->region_size);
    sysbus_init_mmio(sbd, &s->iomem_target_data);

    for (uint32_t i = 0; i < s->num_threads; ++i) {
        struct TISecProxyThreadInfo *ti = &s->thread_info[i];
        int r = ti_sec_proxy_list_find(s->read_threads, s->num_read_threads,
                                       i);
        int w = ti_sec_proxy_list_find(s->write_threads,
                                       s->num_write_threads, i);

        ti->thread_id = i;
        ti->is_outbound = !ti_sec_proxy_is_read_thread(s, i);
        ti->allocated = !s->num_write_threads || r >= 0 || w >= 0;
        ti->num_messages = ti->is_outbound ? SEC_PROXY_MSG_MAX_WORDS : 0;
        ti->max_cnt = 0;
        if (s->num_write_threads) {
            /* TI's allocation: credits and depth, MAX_CNT programmed */
            ti->num_messages = w >= 0 ? s->write_thread_credits[w] : 0;
            ti->max_cnt = w >= 0 ? s->write_thread_credits[w] :
                          r >= 0 ? ti_sec_proxy_read_depth(s, i) : 0;
        }
        ti->src_thread = (r >= 0 && s->num_read_thread_sources) ?
                         s->read_thread_sources[r] & 0x3ff : 0;
        ti->alloc_reset = ti->allocated;
        ti->credits_reset = ti->is_outbound ? ti->num_messages : 0;
        memset(ti->current_message, 0, sizeof(ti->current_message));
        ti->depth = ti->is_outbound ? 0 : ti_sec_proxy_read_depth(s, i);
        if (ti->depth > 1) {
            ti->queue = g_new0(uint32_t, (ti->depth - 1) *
                                         SEC_PROXY_MSG_MAX_WORDS);
        }
    }
}

static void ti_sec_proxy_unrealize(DeviceState *dev)
{
    TISecProxyState *s = TI_SEC_PROXY(dev);

    for (uint32_t i = 0; i < s->num_threads; ++i) {
        g_clear_pointer(&s->thread_info[i].queue, g_free);
        g_clear_pointer(&s->thread_info[i].spill, g_free);
    }
}

/* --- Backend API exported to DMSC -------------------------------------- */
bool ti_sec_proxy_register_msg_cb(TISecProxyState *sp, uint16_t thread_id,
                                  TISecProxyMsgCb cb, void *opaque,
                                  Error **errp)
{
    if (thread_id >= sp->num_threads) {
        error_setg(errp, "%s: thread %u past its %u threads",
                   object_get_canonical_path_component(OBJECT(sp)),
                   thread_id, sp->num_threads);
        return false;
    }

    sp->thread_info[thread_id].cb = cb;
    sp->thread_info[thread_id].cb_opaque = opaque;
    return true;
}

/*
 * Bit 31 of a queued message's private word: a message of the queue
 * route (ti_sec_proxy_route()), whose read gives its sender (SRC_THR 9:0)
 * its credit back. Word 0 reads 9:0 only, so it is never seen.
 */
#define SEC_PROXY_ROUTED        (1u << 31)

/*
 * Queue a message on @thread_id with private word @word0 (an inbound
 * thread), or put it in an outbound thread's buffer. Returns the thread's
 * new count, 0 when it was dropped.
 */
static size_t ti_sec_proxy_queue_msg(TISecProxyState *sp, uint16_t thread_id,
                                     uint32_t word0, const uint32_t *words,
                                     size_t nbytes)
{
    struct TISecProxyThreadInfo *ti;

    if (thread_id >= sp->num_threads) {
        return 0;
    }

    ti = &sp->thread_info[thread_id];
    if (nbytes > sizeof(ti->current_message) - sizeof(uint32_t)) {
        return 0;
    }

    if (!ti->is_outbound) {
        uint32_t *slot;

        if (ti->num_messages >= ti->depth &&
            (!(word0 & SEC_PROXY_ROUTED) ||
             ti->num_spill >= SEC_PROXY_SPILL_MAX)) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "ti-sec-proxy: read thread %u full (%u messages, "
                          "the host has not read them), message dropped\n",
                          thread_id, ti->depth + ti->num_spill);
            return 0;
        }
        if (ti_sec_proxy_cur(ti) >= 255) {
            /* the count saturates; the message is kept all the same */
            /* HW-VERIFY(tisci): a message arriving at an inbound secure proxy thread whose CUR_CNT is 255 is still kept in its ring and read once the count lets it (CUR_CNT back above 0 by a later message), the oldest first; TI: TRM SPRUJ52E 10.2.6.2.2.1 says the count saturates at 255 and "can become mismatched after a saturate", not what becomes of the message; check: from TIFS's side route two free outbound threads (MAX_CNT 200 and 100) to one inbound thread on a ring of 512 elements, send 300 messages, read RT STATUS CUR_CNT (255), read 255 messages, CUR_CNT 0 and the next read all 0s, then send one more: the read gets the 256th message sent */
            ti->lost++;
        }
        if (ti->num_messages >= ti->depth) {
            ti->spill = g_renew(uint32_t, ti->spill, (ti->num_spill + 1) *
                                SEC_PROXY_MSG_MAX_WORDS);
            slot = &ti->spill[ti->num_spill * SEC_PROXY_MSG_MAX_WORDS];
            memset(slot, 0, SEC_PROXY_MSG_MAX_WORDS * sizeof(uint32_t));
            slot[0] = word0;
            memcpy(&slot[1], words, nbytes);
            ti->num_spill++;
            qemu_irq_raise(sp->irq_evt);
            ti_sec_proxy_events(sp, ti);
            return ti_sec_proxy_cur(ti);
        }
        slot = ti_sec_proxy_slot(ti, ti->num_messages);
        memset(slot, 0, SEC_PROXY_MSG_MAX_WORDS * sizeof(uint32_t));
        /*
         * The private word: SRC_THR 9:0, "Proxy source thread of message"
         * (workbook sheet 204 THREAD_DATA_j; TRM SPRUJ52E 10.2.6.2.2.2).
         */
        slot[0] = word0;
        memcpy(&slot[1], words, nbytes);
    } else {
        /* A write thread: no queue, as before (no consumer uses this). */
        memcpy(&ti->current_message[1], words, nbytes);
    }
    qemu_irq_raise(sp->irq_evt);

    ti->num_messages++;
    ti_sec_proxy_events(sp, ti);
    return ti_sec_proxy_cur(ti);
}

size_t ti_sec_proxy_push_msg(TISecProxyState *sp, uint16_t thread_id,
                             const uint32_t *words, size_t nbytes)
{
    /* SRC_THR: the sender's thread as the SoC gives it */
    return ti_sec_proxy_queue_msg(sp, thread_id,
                                  thread_id < sp->num_threads ?
                                  sp->thread_info[thread_id].src_thread : 0,
                                  words, nbytes);
}

/*
 * The queue route of an outbound thread @j that has no firmware receiver
 * (no callback): its message goes to the target queue THREAD_CTL QUEUE
 * names (TRM SPRUJ52E 10.2.6.2.1.1: the proxy writes the message to the
 * queue's tail; 10.2.6.2.8: the target resource the thread maps to).
 * THREAD_DST names the proxy thread this outbound thread's messages go
 * to, by queue number (workbook sheet 204 THREAD_DST_j THREAD): when that
 * thread is inbound and its own QUEUE is the same queue it reads the
 * message (10.2.6.2.1.1: an inbound thread reads its queue's head), the
 * private word's SRC_THR the sender (10.2.6.2.2.2). A send takes one of
 * the sender's credits, a completion with none keeps the message in the
 * thread (10.2.6.2.2.1, 10.2.6.2.6.1); the credit comes back when the
 * message is read (ti_sec_proxy_credit_back()). A queue no inbound thread
 * of the proxy takes is a ring of the ring accelerator (Table 10-131's
 * target), which the model does not reach from here: logged, the credit
 * kept (as before this route: the message goes nowhere). The route is
 * taken once THREAD_DST has been written since the reset: TIFS programs
 * the threads at boot, and the reset values (QUEUE 0, DST 0 for every
 * thread) are not a route; a thread nobody programmed sends nowhere, as
 * before.
 */
/* HW-VERIFY(tisci): a message completed on an outbound secure proxy thread whose THREAD_CTL QUEUE equals the QUEUE of the inbound thread its THREAD_DST names is read on that inbound thread (CUR_CNT +1, the private word's SRC_THR 9:0 the sending thread), the sender's CUR_CNT drops by one and comes back when the message is read; TI: TRM SPRUJ52E 10.2.6.2.1.1 (writes to the queue's tail, reads from its head), 10.2.6.2.2.1-2 (credits, private word), workbook THREAD_DST (the thread its messages go to, by queue number); that the message reaches the destination only through a ring of the ring accelerator programmed for it, and what DST does beyond naming the thread, TI does not say; check: from TIFS's side (CCS on the MCU R5F with the main proxy's SCFG writable) give two free main proxy threads, outbound 300 and inbound 301 (DIR 1), MAX_CNT 2 and QUEUE of a free ring set up in NAVSS0_RINGACC0, THREAD_DST(300) = 301, write a 60-byte message to 0x32D2C004-0x32D2C03C, then read RT STATUS 0x3252C000 (CUR_CNT 1 expected) and 0x3252D000 (CUR_CNT 1), the message at 0x32D2D004 with word 0 bits 9:0 = 300 (0x12C) */
/*
 * The target burst of a queue-route message whose queue no inbound proxy
 * thread here reads (TRM SPRUJ52E 10.2.6.2.1.1 eq. 17): the 64-byte
 * message, word 0 the private word (SRC_THR 9:0 the sender, 10.2.6.2.2.2),
 * is written at TARGET + queue * 4 KB + 0x400 - 64, bursting to 0x3FF of
 * the queue's 4 KB: the tail space of a ring's FIFO window, one push. It
 * carries the permissions of the message's final byte write (10.2.6.2.7).
 * Sent: the sender's credit is taken; it comes back when an inbound proxy
 * thread reads the message (10.2.6.2.2.1). Returns false when the burst
 * does not reach a ring the model links (logged under -d unimp).
 */
static bool ti_sec_proxy_burst(TISecProxyState *s, int j, uint32_t q,
                               MemTxAttrs attrs)
{
    struct TISecProxyThreadInfo *src = &s->thread_info[j];
    uint32_t len = SEC_PROXY_MSG_MAX_WORDS * sizeof(uint32_t);
    uint64_t target = ((uint64_t)(s->scfg_glb[3] &
                                  R_SEC_PROXY_0_target_h_TARGET_H_MASK) << 32) |
                      s->scfg_glb[2];
    uint64_t addr = target + (uint64_t)q * 0x1000 + 0x400 - len;
    uint8_t buf[SEC_PROXY_MSG_MAX_WORDS * sizeof(uint32_t)];
    MemTxResult res;

    if (!s->target_ringacc || addr < s->target_fifos ||
        (addr - s->target_fifos) % 0x1000 != 0x400 - len) {
        return false;
    }
    stl_le_p(buf, j & R_SEC_PROXY_0_thread_private_SRC_THR_MASK);
    for (int w = 1; w < SEC_PROXY_MSG_MAX_WORDS; w++) {
        stl_le_p(buf + 4 * w, src->current_message[w]);
    }
    res = ti_k3_ringacc_bus_burst(s->target_ringacc,
                                  (addr - s->target_fifos) / 0x1000, true,
                                  buf, len, attrs);
    if (res == MEMTX_DECODE_ERROR) {
        return false;
    }
    if (res != MEMTX_OK) {
        /* HW-VERIFY(secproxy): a target write burst the ring accelerator does not take (ring not configured, full, or its memory faulting) loses the message and leaves the sender's credit; TI: TRM SPRUJ52E 10.2.6.2.12 describes only the target read's bus error (corrupt data, credit to thread 0), not a write's; check: from TIFS's side route a free outbound main proxy thread (QUEUE q, THREAD_DST a thread not reading q) to ring 768+q of NAVSS0_RINGACC0 left unconfigured, send one message, read RT STATUS CUR_CNT of the sender (credit unchanged expected) and the ring's RT OCC (0) */
        qemu_log_mask(LOG_GUEST_ERROR, "ti-sec-proxy: thread %d: target "
                      "burst to 0x%" PRIx64 " (queue %u) not taken by the "
                      "ring accelerator, message lost, credit kept\n", j,
                      addr, q);
        return true;
    }
    src->num_messages--;
    ti_sec_proxy_events(s, src);
    return true;
}

/*
 * The ring an inbound thread reads beyond the proxy's own messages: its
 * THREAD_CTL QUEUE's, by the target read burst at TARGET + queue * 4 KB +
 * 0x200 - 64, bursting to 0x1FF of the queue's 4 KB, the head space of a
 * ring's FIFO window (TRM SPRUJ52E 10.2.6.2.1.1 eq. 18). -1: none (the
 * thread is outbound, its QUEUE not written since the reset, or the burst
 * reaches no ring the model links).
 */
static int ti_sec_proxy_read_ring(TISecProxyState *s,
                                  const struct TISecProxyThreadInfo *ti)
{
    uint32_t len = SEC_PROXY_MSG_MAX_WORDS * sizeof(uint32_t);
    uint64_t target = ((uint64_t)(s->scfg_glb[3] &
                                  R_SEC_PROXY_0_target_h_TARGET_H_MASK) << 32) |
                      s->scfg_glb[2];
    uint64_t addr = target +
                    (uint64_t)(ti->scfg_ctl &
                               R_SEC_PROXY_0_thread_ctl_QUEUE_MASK) * 0x1000 +
                    0x200 - len;

    if (ti->is_outbound || !ti->dst_set || !s->target_ringacc ||
        addr < s->target_fifos ||
        (addr - s->target_fifos) % 0x1000 != 0x200 - len ||
        (addr - s->target_fifos) / 0x1000 > INT32_MAX) {
        return -1;
    }
    return (addr - s->target_fifos) / 0x1000;
}

/* Messages waiting in an inbound thread's ring (its count adds them) */
static uint32_t ti_sec_proxy_ring_cnt(TISecProxyState *s,
                                      const struct TISecProxyThreadInfo *ti)
{
    int ring = ti_sec_proxy_read_ring(s, ti);

    /* HW-VERIFY(secproxy): an inbound secure proxy thread's RT STATUS CUR_CNT counts the messages in its queue's ring that reached it by another thread's target write burst (the ring's RT OCC), and its first read pops the oldest of them; TI: TRM SPRUJ52E 10.2.6.2.1.1 and 10.2.6.2.2.1 say the inbound thread reads the queue's head and its count says how many messages wait, not how the count learns of ring elements the proxy did not deliver itself; check: from TIFS's side route free outbound main proxy thread 300 (QUEUE q, THREAD_DST 11 with 11's QUEUE not q) into ring 768+q of NAVSS0_RINGACC0 (message mode, 64-byte elements), send two messages, then set thread 11's QUEUE to q and read RT STATUS 0x3240B000: CUR_CNT 2 expected, and 0x32C0B000 word 0 = 300 */
    return ring < 0 ? 0 : ti_k3_ringacc_occ(s->target_ringacc, ring);
}

/*
 * The first read of inbound thread @t with no message of its own while
 * its queue's ring holds one: the target read burst pops it (TRM SPRUJ52E
 * 10.2.6.2.1.1 eq. 18, 10.2.6.2.6.2) with the permissions of that first
 * read (10.2.6.2.7); the message's private word names the sender, whose
 * credit comes back once the message is read (10.2.6.2.2.1-2). A bus
 * error on the burst gives corrupt data, 0s here, so SRC_THR reads 0 and
 * the credit goes to thread 0: the real sender's is lost (10.2.6.2.12).
 */
static void ti_sec_proxy_ring_pull(TISecProxyState *s, int t,
                                   MemTxAttrs attrs)
{
    struct TISecProxyThreadInfo *ti = &s->thread_info[t];
    uint8_t buf[SEC_PROXY_MSG_MAX_WORDS * sizeof(uint32_t)];
    int ring = ti_sec_proxy_read_ring(s, ti);
    uint32_t occ;
    MemTxResult res;

    if (ring < 0 || ti->reading || ti_sec_proxy_cur(ti) || ti->num_spill) {
        return;
    }
    occ = ti_k3_ringacc_occ(s->target_ringacc, ring);
    if (!occ) {
        return;
    }
    res = ti_k3_ringacc_bus_burst(s->target_ringacc, ring, false, buf,
                                  sizeof(buf), attrs);
    if (res != MEMTX_OK &&
        ti_k3_ringacc_occ(s->target_ringacc, ring) == occ) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-sec-proxy: thread %d: target "
                      "read burst of ring %d not done by the ring "
                      "accelerator (its element is not 64 bytes?): the "
                      "empty message\n", t, ring);
        return;
    }
    ti->current_message[0] = SEC_PROXY_ROUTED |
                             (ldl_le_p(buf) &
                              R_SEC_PROXY_0_thread_private_SRC_THR_MASK);
    for (int w = 1; w < SEC_PROXY_MSG_MAX_WORDS; w++) {
        ti->current_message[w] = ldl_le_p(buf + 4 * w);
    }
    ti->num_messages = 1;
}

static void ti_sec_proxy_route(TISecProxyState *s, int j, MemTxAttrs attrs)
{
    struct TISecProxyThreadInfo *src = &s->thread_info[j], *dst;
    uint32_t q = src->scfg_ctl & R_SEC_PROXY_0_thread_ctl_QUEUE_MASK;
    uint32_t k = src->scfg_dst & R_SEC_PROXY_0_thread_dst_THREAD_MASK;

    if (!src->dst_set) {
        /* the reset's QUEUE 0 / DST 0 is not a route TIFS programmed */
        return;
    }
    if (!src->num_messages) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-sec-proxy: thread %d: message completed with no "
                      "credit, not sent; kept until its completion byte is "
                      "written again\n", j);
        return;
    }
    if (k >= s->num_threads || s->thread_info[k].is_outbound ||
        (s->thread_info[k].scfg_ctl & R_SEC_PROXY_0_thread_ctl_QUEUE_MASK)
        != q) {
        if (ti_sec_proxy_burst(s, j, q, attrs)) {
            return;
        }
        qemu_log_mask(LOG_UNIMP, "ti-sec-proxy: thread %d: message to target "
                      "queue %u, which THREAD_DST's thread %u does not read: "
                      "its target burst reaches no ring accelerator, "
                      "message dropped\n", j, q, k);
        return;
    }
    dst = &s->thread_info[k];
    if (dst->num_messages >= dst->depth &&
        dst->num_spill >= SEC_PROXY_SPILL_MAX) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-sec-proxy: thread %d: destination thread %u holds "
                      "%u messages (its ring in the model), message kept "
                      "until its completion byte is written again\n", j, k,
                      dst->depth + dst->num_spill);
        return;
    }
    ti_sec_proxy_queue_msg(s, k, SEC_PROXY_ROUTED | j,
                           &src->current_message[1],
                           (SEC_PROXY_MSG_MAX_WORDS - 1) * sizeof(uint32_t));
    src->num_messages--;
    ti_sec_proxy_events(s, src);
}

/*
 * A queue-route message from thread @j has been read: its credit comes
 * back (TRM 10.2.6.2.2.1 "When a message that was send by this proxy
 * thread is read by an inbound proxy thread then the credit is returned"),
 * up to the thread's MAX_CNT and the count's 255.
 */
static void ti_sec_proxy_credit_back(TISecProxyState *s, uint32_t j)
{
    struct TISecProxyThreadInfo *t;
    uint32_t max;

    if (j >= s->num_threads) {
        return;
    }
    t = &s->thread_info[j];
    max = (t->scfg_ctl >> 16) & 0xff;
    if (!t->is_outbound || t->cb || t->num_messages >= (max ? max : 255)) {
        return;
    }
    t->num_messages++;
    ti_sec_proxy_events(s, t);
}

uint32_t ti_sec_proxy_get_msg_words(TISecProxyState *sp)
{
    return sp->msg_words;
}

void ti_sec_proxy_reset_thread_count(TISecProxyState *sp, uint16_t thread_id)
{
    if (thread_id >= sp->num_threads) {
        return;
    }

    sp->thread_info[thread_id].num_messages = 0;
    sp->thread_info[thread_id].num_spill = 0;
    sp->thread_info[thread_id].lost = 0;
    ti_sec_proxy_events(sp, &sp->thread_info[thread_id]);
    memset(sp->thread_info[thread_id].current_message, 0,
           sizeof(sp->thread_info[thread_id].current_message));
}

/*
 * TRM SPRUJ52E 10.2.6.2.10 Threshold Events: an outbound thread signals
 * once N or more messages can be written, an inbound one once N or more
 * can be read, N the RT THR_CNT (sheet 203 l.51-55); with the threshold
 * 0, writing the counts raises no event; an event number of 0xFFFF
 * raises none. 10.2.6.2.11 Error Events: an
 * event when the thread detects an error, the same 0xFFFF rule. The
 * event numbers are SCFG THREAD_EVT_MAP THR_EVT 15:0 and ERR_EVT 31:16
 * (sheet 203 l.93-97). Model: each is a level into the INTA, as the ring
 * accelerator sends its ring events: threshold high while THR_CNT != 0
 * and the count (CUR_CNT: queued messages inbound, credits outbound) >=
 * THR_CNT, error high while RT STATUS ERROR is set. TI's text does not
 * say whether the ETL event is a pulse on each crossing or a level; the
 * level is a model choice.
 */
/* HW-VERIFY(tisci): a secure proxy thread's threshold and error events are levels into the interrupt aggregator: the threshold event stays high while THR_CNT is not 0 and the count is at or above it, the error event while RT STATUS.ERROR is set; TI: TRM SPRUJ52E 10.2.6.2.10 and 10.2.6.2.11 say when an event is generated, not whether it is a pulse per crossing or a level (model choice, as the ring accelerator's events); check: map a thread's THR_EVT (SCFG THREAD_EVT_MAP at scfg + 0x1000 + 0x1000 * t + 4) to a VINT of the main NAVSS INTA with RM_IRQ_SET, set THR_CNT 1, let two responses queue unread and clear the VINT status bit once: a bit that sets again at once is a level, one that stays clear until the next message is a pulse */
static void ti_sec_proxy_events(TISecProxyState *s,
                                struct TISecProxyThreadInfo *ti)
{
    uint16_t thr = ti->scfg_evt_map & 0xffff;
    uint16_t err = ti->scfg_evt_map >> 16;

    if (!s->inta) {
        return;
    }
    if (thr != TI_K3_EVENT_NONE) {
        ti_k3_inta_event(s->inta, thr,
                         ti->thr_cnt && ti_sec_proxy_cur(ti) >= ti->thr_cnt);
    }
    if (err != TI_K3_EVENT_NONE) {
        ti_k3_inta_event(s->inta, err, ti->error);
    }
}

/* Lower the events of @ti's map before the map changes. */
static void ti_sec_proxy_events_off(TISecProxyState *s,
                                    struct TISecProxyThreadInfo *ti)
{
    uint16_t thr = ti->scfg_evt_map & 0xffff;
    uint16_t err = ti->scfg_evt_map >> 16;

    if (s->inta && thr != TI_K3_EVENT_NONE) {
        ti_k3_inta_event(s->inta, thr, false);
    }
    if (s->inta && err != TI_K3_EVENT_NONE) {
        ti_k3_inta_event(s->inta, err, false);
    }
}

void ti_sec_proxy_set_target_ring(TISecProxyState *sp,
                                  struct TIK3RingaccState *ra,
                                  uint64_t fifos)
{
    sp->target_ringacc = ra;
    sp->target_fifos = fifos;
}

void ti_sec_proxy_set_inta(TISecProxyState *sp, struct TIK3IntaState *inta)
{
    sp->inta = inta;
}

void ti_sec_proxy_set_credits(TISecProxyState *sp, uint16_t thread_id,
                              uint8_t credits)
{
    struct TISecProxyThreadInfo *ti;

    if (thread_id >= sp->num_threads) {
        return;
    }
    ti = &sp->thread_info[thread_id];
    if (!ti->is_outbound) {
        return;
    }
    ti->credit_flow = true;
    ti->num_messages = credits;
    ti_sec_proxy_events(sp, ti);
}

/* Trace names; they are the AM64x thread assignment, so only used there. */
static const char *
ti_sec_proxy_get_thread_channel_name(TISecProxyState *s, uint32_t thread_id)
{
    const char *thread_names[] = {
        "MAIN_0_R5_0_READ_RESPONSE_THREAD", "MAIN_0_R5_0_WRITE_THREAD",
        "MAIN_0_R5_1_READ_RESPONSE_THREAD", "MAIN_0_R5_1_WRITE_THREAD",
        "MAIN_0_R5_2_READ_RESPONSE_THREAD", "MAIN_0_R5_2_WRITE_THREAD",
        "MAIN_0_R5_3_READ_RESPONSE_THREAD", "MAIN_0_R5_3_WRITE_THREAD",
        "A53_0_READ_RESPONSE_THREAD",       "A53_0_WRITE_THREAD",
        "A53_1_READ_RESPONSE_THREAD",       "A53_1_WRITE_THREAD",
        "A53_2_READ_RESPONSE_THREAD",       "A53_2_WRITE_THREAD",
        "A53_3_READ_RESPONSE_THREAD",       "A53_3_WRITE_THREAD",
        "M4_0_READ_RESPONSE_THREAD",        "M4_0_WRITE_THREAD",
        "MAIN_1_R5_0_READ_RESPONSE_THREAD", "MAIN_1_R5_0_WRITE_THREAD",
        "MAIN_1_R5_1_READ_RESPONSE_THREAD", "MAIN_1_R5_1_WRITE_THREAD",
        "MAIN_1_R5_2_READ_RESPONSE_THREAD", "MAIN_1_R5_2_WRITE_THREAD",
        "MAIN_1_R5_3_READ_RESPONSE_THREAD", "MAIN_1_R5_3_WRITE_THREAD",
        "A53_4_READ_RESPONSE_THREAD",       "A53_4_WRITE_THREAD",
        "ICSSG_0_READ_RESPONSE_THREAD",     "ICSSG_0_WRITE_THREAD",
        "ICSSG_1_READ_RESPONSE_THREAD",     "ICSSG_1_WRITE_THREAD"};

    if (s->num_read_threads == 0 && thread_id < ARRAY_SIZE(thread_names)) {
        return thread_names[thread_id];
    }
    return "UNKNOWN_THREAD";
}

/*
 * The messages go with the reset: a read thread's queue empties and a
 * write thread's words written before the commit are dropped (TRM
 * SPRUJ52E 10.2.6: the proxy's buffers are RAM of the module, nothing
 * says they survive its reset; reading: they don't). In the enter phase,
 * so that the receiver's hold (the DMSC: credits and the boot
 * notification, ti_dmsc_reset_hold()) comes after it whatever the order
 * of the devices. A write thread's count is its credits: 16, or its
 * receiver's, set again by that receiver's reset.
 */
/* HW-VERIFY(tisci): a reset of the SoC empties every secure proxy thread: queued responses and half-written requests are gone, THREAD_CTL, EVT_MAP, DST and THR_CNT are back at their start values; TI: silent: TRM SPRUJ52E 10.2.6 does not say whether the proxy's message RAM survives a warm reset (reading: it does not); check: no direct check from software that is itself reset; closest: after a warm reset (not a power-on) read the RT status of the A72 hosts' response threads (0x32401000, 0x32406000, 0x3240B000) from the R5 SPL before any request: CUR_CNT 0 on all means nothing survived */
static void ti_sec_proxy_reset_enter(Object *obj, ResetType type)
{
    TISecProxyState *s = TI_SEC_PROXY(obj);

    for (uint32_t i = 0; i < s->num_threads; i++) {
        struct TISecProxyThreadInfo *t = &s->thread_info[i];

        memset(t->current_message, 0, sizeof(t->current_message));
        t->reading = false;
        t->allocated = t->alloc_reset;
        if (!t->is_outbound) {
            t->num_messages = 0;
            t->num_spill = 0;
            t->lost = 0;
            if (t->queue) {
                memset(t->queue, 0, (t->depth - 1) *
                       SEC_PROXY_MSG_MAX_WORDS * sizeof(uint32_t));
            }
        } else if (!t->credit_flow) {
            /* the receiver's hold sets credit_flow threads' counts */
            t->num_messages = t->credits_reset;
        }
    }
}

static void ti_sec_proxy_reset_hold(Object *obj, ResetType type)
{
    TISecProxyState *s = TI_SEC_PROXY(obj);
    bool pending = false;

    for (int i = 0; i < ARRAY_SIZE(s->regs_info); ++i) {
        register_reset(&s->regs_info[i]);
    }
    if (s->mmrs_pid) {
        s->regs[R_SEC_PROXY_0_pid] = s->mmrs_pid;
    }
    if (s->mmrs_config) {
        s->regs[R_SEC_PROXY_0_config] = s->mmrs_config;
    }
    memset(s->scfg_glb, 0, sizeof(s->scfg_glb));
    s->scfg_glb[2] = s->scfg_target_l;
    for (int i = 0; i < SEC_PROXY_MAX_THREADS; i++) {
        struct TISecProxyThreadInfo *t = &s->thread_info[i];

        /*
         * THREAD_CTL resets to 0 (sheet 203 l.82-92); TIFS programs
         * MAX_CNT of each allocated thread at boot (reading of TRM
         * SPRUJ52E 10.2.6.2.2.1: the credits are "the max count of the
         * SEC_PROXY_CTL", TISCI sec_proxy.html's Number of Messages).
         */
        /* HW-VERIFY(tisci): SCFG THREAD_CTL.MAX_CNT (bits 23:16) of each allocated secure proxy thread reads TI's "Number of Messages" for that thread from boot (programmed by TIFS), and RT THREAD_STATUS.MAX_CNT mirrors it; a thread in no allocation reads 0; TI: workbook sheets 203/204 give THREAD_CTL reset 0; TRM SPRUJ52E 10.2.6.2.2.1 says the credits are "the max count of the SEC_PROXY_CTL" and TISCI sec_proxy gives Number of Messages per thread: that TIFS writes the one into the other is a reading; check: read the main proxy's THREAD_CTL of thread 13 (A72_2 low priority, 20 messages) at 0x3280E000 (scfg 0x32800000 + 0x1000 + 0x1000 * 13) and RT status at 0x3240D000: bits 23:16 = 0x14 in both means the model is right; the scfg region may be readable only from a secure context (JTAG on the MCU R5F or TF-A) */
        t->scfg_ctl = (uint32_t)t->max_cnt << 16;
        t->scfg_evt_map = 0xffffffff;   /* sheet 203 l.93-97 */
        t->scfg_dst = 0;
        t->dst_set = false;
        t->thr_cnt = 0;
        t->error = false;
        pending |= i < s->num_threads && !t->is_outbound &&
                   ti_sec_proxy_cur(t);
    }
    /* a receiver's hold may have pushed already (boot notification) */
    qemu_set_irq(s->irq_evt, pending);
}

static const Property ti_sec_proxy_props[] = {
    DEFINE_PROP_UINT32("num-threads", TISecProxyState, num_threads, 32),
    DEFINE_PROP_UINT64("region-size", TISecProxyState, region_size, 0x80000),
    DEFINE_PROP_ARRAY("read-threads", TISecProxyState, num_read_threads,
                      read_threads, qdev_prop_uint32, uint32_t),
    DEFINE_PROP_ARRAY("read-thread-depths", TISecProxyState,
                      num_read_thread_depths, read_thread_depths,
                      qdev_prop_uint32, uint32_t),
    DEFINE_PROP_ARRAY("read-thread-sources", TISecProxyState,
                      num_read_thread_sources, read_thread_sources,
                      qdev_prop_uint32, uint32_t),
    DEFINE_PROP_ARRAY("write-threads", TISecProxyState, num_write_threads,
                      write_threads, qdev_prop_uint32, uint32_t),
    DEFINE_PROP_ARRAY("write-thread-credits", TISecProxyState,
                      num_write_thread_credits, write_thread_credits,
                      qdev_prop_uint32, uint32_t),
    DEFINE_PROP_UINT32("mmrs-pid", TISecProxyState, mmrs_pid, 0),
    DEFINE_PROP_UINT32("mmrs-config", TISecProxyState, mmrs_config, 0),
    DEFINE_PROP_UINT32("scfg-target-l", TISecProxyState, scfg_target_l, 0),
};

/*
 * A read thread's oldest message travels in the thread's version 1 fields
 * (num_messages, current_message), the others, if any, in the subsection
 * "ti-sec-proxy/thread/queue". A stream without it (from before the queue)
 * holds at most one message whatever its count says: post_load keeps that
 * one.
 */
static int ti_sec_proxy_thread_pre_save(void *opaque)
{
    struct TISecProxyThreadInfo *ti = opaque;

    ti->vm_queue_words = (!ti->is_outbound && ti->num_messages > 1) ?
                         (ti->num_messages - 1) * SEC_PROXY_MSG_MAX_WORDS : 0;
    ti->vm_spill_words = ti->num_spill * SEC_PROXY_MSG_MAX_WORDS;
    return 0;
}

static int ti_sec_proxy_thread_pre_load(void *opaque)
{
    struct TISecProxyThreadInfo *ti = opaque;

    ti->vm_queue_words = 0;     /* stays 0 without the subsection */
    ti->num_spill = 0;          /* these three too */
    ti->vm_spill_words = 0;
    ti->lost = 0;
    return 0;
}

static int ti_sec_proxy_thread_post_load(void *opaque, int version_id)
{
    struct TISecProxyThreadInfo *ti = opaque;

    if (ti->is_outbound) {
        return ti->vm_queue_words ? -EINVAL : 0;
    }
    if (!ti->vm_queue_words) {
        /* No subsection: one message at most (a stream from before). */
        ti->num_messages = MIN(ti->num_messages, 1);
        return 0;
    }
    if (ti->num_messages < 2 || ti->num_messages > ti->depth ||
        ti->vm_queue_words !=
        (ti->num_messages - 1) * SEC_PROXY_MSG_MAX_WORDS) {
        return -EINVAL;
    }
    return 0;
}

static bool ti_sec_proxy_thread_queue_needed(void *opaque)
{
    struct TISecProxyThreadInfo *ti = opaque;

    return ti->vm_queue_words > 0;
}

/* Before the words are loaded: they must fit in this thread's queue. */
static bool ti_sec_proxy_thread_queue_fits(void *opaque, int version_id)
{
    struct TISecProxyThreadInfo *ti = opaque;

    return ti->queue && ti->depth > 1 &&
           ti->vm_queue_words % SEC_PROXY_MSG_MAX_WORDS == 0 &&
           ti->vm_queue_words <= (ti->depth - 1) * SEC_PROXY_MSG_MAX_WORDS;
}

/* Messages past the depth and the count's lost arrivals (saturation). */
static bool ti_sec_proxy_thread_spill_needed(void *opaque)
{
    struct TISecProxyThreadInfo *ti = opaque;

    return ti->num_spill || ti->lost;
}

static int ti_sec_proxy_thread_spill_pre_load(void *opaque)
{
    struct TISecProxyThreadInfo *ti = opaque;

    g_clear_pointer(&ti->spill, g_free);    /* the load allocates it */
    return 0;
}

static int ti_sec_proxy_thread_spill_post_load(void *opaque, int version_id)
{
    struct TISecProxyThreadInfo *ti = opaque;

    if (ti->is_outbound || ti->num_spill > SEC_PROXY_SPILL_MAX ||
        ti->vm_spill_words != ti->num_spill * SEC_PROXY_MSG_MAX_WORDS ||
        (ti->num_spill && ti->num_messages != ti->depth) ||
        ti->lost > ti->num_messages + ti->num_spill ||
        ti_sec_proxy_cur(ti) > 255) {
        return -EINVAL;
    }
    return 0;
}

static const VMStateDescription vmstate_ti_sec_proxy_thread_spill = {
    .name = "ti-sec-proxy/thread/spill",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_sec_proxy_thread_spill_needed,
    .pre_load = ti_sec_proxy_thread_spill_pre_load,
    .post_load = ti_sec_proxy_thread_spill_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(num_spill, struct TISecProxyThreadInfo),
        VMSTATE_UINT32(lost, struct TISecProxyThreadInfo),
        VMSTATE_UINT32(vm_spill_words, struct TISecProxyThreadInfo),
        VMSTATE_VARRAY_UINT32_ALLOC(spill, struct TISecProxyThreadInfo,
                                    vm_spill_words, 1, vmstate_info_uint32,
                                    uint32_t),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_sec_proxy_thread_queue = {
    .name = "ti-sec-proxy/thread/queue",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_sec_proxy_thread_queue_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(vm_queue_words, struct TISecProxyThreadInfo),
        VMSTATE_VALIDATE("read queue fits", ti_sec_proxy_thread_queue_fits),
        VMSTATE_VARRAY_UINT32(queue, struct TISecProxyThreadInfo,
                              vm_queue_words, 1, vmstate_info_uint32,
                              uint32_t),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_sec_proxy_thread_cfg_needed(void *opaque)
{
    struct TISecProxyThreadInfo *t = opaque;

    return t->scfg_ctl || t->scfg_evt_map != 0xffffffff || t->scfg_dst ||
           t->thr_cnt || t->error;
}

static const VMStateDescription vmstate_ti_sec_proxy_thread_cfg = {
    .name = "ti-sec-proxy/thread/cfg",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_sec_proxy_thread_cfg_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(scfg_ctl, struct TISecProxyThreadInfo),
        VMSTATE_UINT32(scfg_evt_map, struct TISecProxyThreadInfo),
        VMSTATE_UINT32(scfg_dst, struct TISecProxyThreadInfo),
        VMSTATE_UINT8(thr_cnt, struct TISecProxyThreadInfo),
        VMSTATE_BOOL(error, struct TISecProxyThreadInfo),
        VMSTATE_END_OF_LIST()
    },
};

/*
 * The queue route's state: a thread outside TI's allocation given credits
 * (THREAD_CTL MAX_CNT), a destination programmed (THREAD_DST written).
 */
static bool ti_sec_proxy_thread_route_needed(void *opaque)
{
    struct TISecProxyThreadInfo *t = opaque;

    return t->allocated != t->alloc_reset || t->dst_set;
}

static const VMStateDescription vmstate_ti_sec_proxy_thread_route = {
    .name = "ti-sec-proxy/thread/route",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_sec_proxy_thread_route_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(allocated, struct TISecProxyThreadInfo),
        VMSTATE_BOOL(dst_set, struct TISecProxyThreadInfo),
        VMSTATE_END_OF_LIST()
    },
};

/* A read thread between its message's first read and completion byte */
static bool ti_sec_proxy_thread_reading_needed(void *opaque)
{
    struct TISecProxyThreadInfo *t = opaque;

    return t->reading;
}

static const VMStateDescription vmstate_ti_sec_proxy_thread_reading = {
    .name = "ti-sec-proxy/thread/reading",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_sec_proxy_thread_reading_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(reading, struct TISecProxyThreadInfo),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_sec_proxy_scfg_needed(void *opaque)
{
    TISecProxyState *s = opaque;

    return s->scfg_glb[0] || s->scfg_glb[1] || s->scfg_glb[3] ||
           s->scfg_glb[4] || s->scfg_glb[2] != s->scfg_target_l;
}

static const VMStateDescription vmstate_ti_sec_proxy_scfg = {
    .name = TYPE_TI_SEC_PROXY "/scfg",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_sec_proxy_scfg_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(scfg_glb, TISecProxyState, 5),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_sec_proxy_thread = {
    .name = "ti-sec-proxy/thread",
    .version_id = 1,
    .minimum_version_id = 1,
    .pre_save = ti_sec_proxy_thread_pre_save,
    .pre_load = ti_sec_proxy_thread_pre_load,
    .post_load = ti_sec_proxy_thread_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(num_messages, struct TISecProxyThreadInfo),
        VMSTATE_UINT32_ARRAY(current_message, struct TISecProxyThreadInfo,
                             SEC_PROXY_MSG_MAX_WORDS),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_sec_proxy_thread_queue,
        &vmstate_ti_sec_proxy_thread_cfg,
        &vmstate_ti_sec_proxy_thread_route,
        &vmstate_ti_sec_proxy_thread_reading,
        &vmstate_ti_sec_proxy_thread_spill,
        NULL
    },
};

static const VMStateDescription vmstate_ti_sec_proxy = {
    .name = TYPE_TI_SEC_PROXY,
    .version_id = 3,
    /* 2: SEC_PROXY_MAX_THREADS 256 -> 512; 3: regs 3 -> 6 (GLB_EVT) */
    .minimum_version_id = 3,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(regs, TISecProxyState, RMAX_TI_SEC_PROXY),
        VMSTATE_STRUCT_ARRAY(thread_info, TISecProxyState,
                             SEC_PROXY_MAX_THREADS, 1,
                             vmstate_ti_sec_proxy_thread,
                             struct TISecProxyThreadInfo),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_sec_proxy_scfg,
        NULL
    },
};

static void ti_sec_proxy_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->realize = ti_sec_proxy_realize;
    dc->unrealize = ti_sec_proxy_unrealize;
    device_class_set_props(dc, ti_sec_proxy_props);
    rc->phases.enter = ti_sec_proxy_reset_enter;
    rc->phases.hold = ti_sec_proxy_reset_hold;
    dc->vmsd = &vmstate_ti_sec_proxy;
}

static const MemoryRegionOps ti_sec_proxy_mmr_ops = {
    .read = register_read_memory,
    .write = register_write_memory,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

/* Return the byte lanes of a 32-bit register an access of size bytes hits. */
static uint64_t ti_sec_proxy_lanes(uint32_t reg_val, hwaddr off, unsigned size)
{
    int byte = off & 0x3;

    switch (size) {
    case 1:
        return (reg_val >> (8 * byte)) & 0xffu;
    case 2:
        /*
         * Odd halfword accesses are rounded down. Guest drivers use aligned
         * accesses, but this keeps byte-lane handling tolerant.
         */
        return (reg_val >> (8 * (byte & ~1))) & 0xffffu;
    case 4:
        return reg_val;
    default:
        /* Shouldn't happen given .valid, but be defensive. */
        return 0;
    }
}

/* Thread of a rt or target_data access, or -1 if past num-threads. */
static int ti_sec_proxy_thread(TISecProxyState *s, const char *region,
                               hwaddr addr, bool is_write)
{
    hwaddr t = addr / SEC_PROXY_THREAD_STRIDE;

    if (t >= s->num_threads) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-sec-proxy: %s %s at 0x%" HWADDR_PRIx
                      ": thread %" HWADDR_PRIu " >= num-threads %u\n",
                      region, is_write ? "write" : "read", addr, t,
                      s->num_threads);
        return -1;
    }
    return t;
}

/*
 * SCFG global window, sheet 203 l.56-79: BUFFER_L 31:0, BUFFER_H 15:0,
 * TARGET_L 31:0, TARGET_H 15:0, ORDERID REPLACE 4 + ORDERID 3:0.
 * THREAD_CTL keeps MAX_CNT 23:16 and QUEUE 15:0 (l.82-90).
 */
#define SCFG_GLB_SIZE 0x14
#define SCFG_CTL_MASK 0x00ffffffu
static const uint32_t scfg_glb_mask[5] = {
    0xffffffff, 0xffff, 0xffffffff, 0xffff, 0x1f,
};

/* Merge a 1/2/4-byte write at byte offset @off into the 32-bit @old. */
static uint32_t ti_sec_proxy_merge(uint32_t old, uint64_t value, hwaddr off,
                                   unsigned size)
{
    unsigned sh = 8 * (off & 3);
    uint32_t m = size >= 4 ? 0xffffffffu : ((1u << (8 * size)) - 1) << sh;

    return (old & ~m) | (((uint32_t)value << sh) & m);
}

/*
 * The thread's error state, TRM 10.2.6.2.6.5: an access past the message
 * or against the thread's direction; the buffer is lost and further data
 * accesses are ignored until RT STATUS ERROR is written 0.
 */
static void ti_sec_proxy_set_error(TISecProxyState *s, int t, const char *why)
{
    struct TISecProxyThreadInfo *ti = &s->thread_info[t];

    qemu_log_mask(LOG_GUEST_ERROR, "ti-sec-proxy: thread %d: %s, thread "
                  "in error state\n", t, why);
    /* HW-VERIFY(tisci): a thread put in the error state (an access past the 64-byte message or against its direction) ignores data accesses until RT THREAD_STATUS is written with bit 31 = 0; an outbound thread loses its half-written message, an inbound thread keeps its queued messages; TI: TRM SPRUJ52E 10.2.6.2.6.5 describes the error state and its exit; what happens to messages already queued on an inbound thread is not said (model choice); check: with two responses pending on A72_2's response thread 11, write a word to its data window (0x32C0B004) to force the error, read RT status 0x3240B000 (bit 31 set), write it with bit 31 clear and read the count (bits 7:0) and the messages: both still there means the model is right; needs a test driver in place of ti-msgmgr */
    ti->error = true;
    ti->reading = false;
    if (ti->is_outbound) {
        memset(ti->current_message, 0, sizeof(ti->current_message));
    }
    ti_sec_proxy_events(s, ti);
}

/*
 * scfg: thread t's control register is at 0x1000 + 0x1000 * t
 * (SPROXY_THREAD_CTRL_OFFSET in Linux ti-msgmgr.c), followed by its event
 * map (+0x4) and destination (+0x8). Below 0x1000 is the global window.
 */
static int ti_sec_proxy_scfg_thread(TISecProxyState *s, hwaddr addr,
                                    bool is_write)
{
    hwaddr t;

    if (addr < SEC_PROXY_THREAD_STRIDE) {
        return -1;
    }
    t = addr / SEC_PROXY_THREAD_STRIDE - 1;
    if (t >= s->num_threads) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-sec-proxy: scfg %s at 0x%" HWADDR_PRIx
                      ": thread %" HWADDR_PRIu " >= num-threads %u\n",
                      is_write ? "write" : "read", addr, t, s->num_threads);
        return -1;
    }
    return t;
}

static uint64_t ti_sec_proxy_read_scfg(void *opaque, hwaddr addr, unsigned size)
{
    TISecProxyState *s = opaque;
    int thread_num = ti_sec_proxy_scfg_thread(s, addr, false);
    hwaddr off = addr % SEC_PROXY_THREAD_STRIDE;
    int reg = off / 4;
    uint32_t reg_val = 0;

    if (addr < SCFG_GLB_SIZE) {
        return ti_sec_proxy_lanes(s->scfg_glb[addr / 4], addr, size);
    }
    if (thread_num < 0) {
        return 0;
    }

    trace_ti_sec_proxy_read_scfg(
        ti_sec_proxy_get_thread_channel_name(s, thread_num), reg, addr);
    switch (reg) {
    case R_SEC_PROXY_0_thread_ctl:
        reg_val = (s->thread_info[thread_num].scfg_ctl & SCFG_CTL_MASK) |
                  (s->thread_info[thread_num].is_outbound ?
                   0 : R_SEC_PROXY_0_thread_ctl_DIR_MASK);
        break;
    case 1:
        reg_val = s->thread_info[thread_num].scfg_evt_map;
        break;
    case 2:
        reg_val = s->thread_info[thread_num].scfg_dst;
        break;
    }
    return ti_sec_proxy_lanes(reg_val, off, size);
}

static void ti_sec_proxy_write_scfg(void *opaque, hwaddr addr, uint64_t value,
                                    unsigned size)
{
    TISecProxyState *s = opaque;
    int thread_num = ti_sec_proxy_scfg_thread(s, addr, true);
    hwaddr off = addr % SEC_PROXY_THREAD_STRIDE;
    int reg = off / 4;
    struct TISecProxyThreadInfo *t;

    if (addr < SCFG_GLB_SIZE) {
        uint32_t *r = &s->scfg_glb[addr / 4];

        *r = ti_sec_proxy_merge(*r, value, addr, size) &
             scfg_glb_mask[addr / 4];
        return;
    }
    if (thread_num < 0) {
        return;
    }
    t = &s->thread_info[thread_num];

    trace_ti_sec_proxy_write_scfg(
        ti_sec_proxy_get_thread_channel_name(s, thread_num), reg, addr, value);
    switch (reg) {
    case R_SEC_PROXY_0_thread_ctl: {
        /*
         * DIR 31 (sheet 203 l.83-85, "0 = outbound, write only. 1 =
         * inbound, read only", reset 0) reads as TIFS programs it from
         * the routing at boot; the routing is fixed in the model, so a
         * write that would turn the thread round is a stub: logged,
         * not taken. On the J784S4 no host but TIFS can write SCFG at
         * all: TISCI's J784S4 Firewall Descriptions (List of Region
         * Based Firewalls) give firewalls 4704 (0x31140000-0x329FFFFF)
         * and 6156 (0x285B0000-0x2A47FFFF), owner tifs, set at boot to
         * "tifs,rwcd" and "everyone,r"; the TRM appendix's Target
         * Firewalls sheet puts the NAVSS0 and MCU_NAVSS0 proxies' MMRS,
         * RT and SCFG behind them. No firewall is modelled here.
         */
        uint32_t dir = t->is_outbound ? 0 : R_SEC_PROXY_0_thread_ctl_DIR_MASK;
        uint32_t v = ti_sec_proxy_merge(t->scfg_ctl | dir, value, off, size);
        uint32_t max = (v >> 16) & 0xff;

        if ((v & R_SEC_PROXY_0_thread_ctl_DIR_MASK) != dir) {
            qemu_log_mask(LOG_UNIMP, "ti-sec-proxy: thread %d: THREAD_CTL "
                          "DIR change not modelled (the direction is fixed)"
                          "\n", thread_num);
        }
        if (t->cb && (v & 0xffff) != (t->scfg_ctl & 0xffff)) {
            /* the DMSC's threads keep their fixed routing */
            qemu_log_mask(LOG_UNIMP, "ti-sec-proxy: thread %d: THREAD_CTL "
                          "QUEUE 0x%x stored, the firmware's routing kept\n",
                          thread_num, v & 0xffff);
        }
        if (t->is_outbound && !t->cb && !t->credit_flow &&
            (off & 3) <= 2 && (off & 3) + size > 2) {
            /*
             * An outbound thread with no firmware receiver: MAX_CNT is
             * its credits (TRM 10.2.6.2.2.1 "SEC_PROXY_CTL_j register
             * sets the max credits each outbound proxy thread contains"),
             * loaded by a write of its byte; a thread so given credits is
             * allocated (its RT STATUS reads its state).
             */
            /* HW-VERIFY(tisci): writing SCFG THREAD_CTL MAX_CNT of an outbound secure proxy thread loads its credit count (RT THREAD_STATUS CUR_CNT) with the new value at once, and a thread outside TI's allocation then reads its RT STATUS (DIR, MAX_CNT, CUR_CNT) instead of 0; TI: TRM SPRUJ52E 10.2.6.2.2.1 says THREAD_CTL "sets the max credits", not when the current count takes it (reading: at the write; a thread reset may be what loads it); check: from TIFS's side (CCS on the MCU R5F, main proxy SCFG writable) write 0x00030000 to THREAD_CTL of free thread 300 (0x3292D000) and read RT STATUS 0x3252C000: 0x00030003 means the model is right, 0x00030000 that the count loads only on a thread reset */
            t->num_messages = max;
            t->allocated = t->allocated || max;
            ti_sec_proxy_events(s, t);
        }
        if (!t->is_outbound) {
            /* its QUEUE set: it reads that queue's ring (read_ring()) */
            t->dst_set = true;
        }
        t->scfg_ctl = v & SCFG_CTL_MASK;
        break;
    }
    case 1:
        ti_sec_proxy_events_off(s, t);
        t->scfg_evt_map = ti_sec_proxy_merge(t->scfg_evt_map, value, off,
                                             size);
        ti_sec_proxy_events(s, t);
        break;
    case 2: {
        /*
         * THREAD_DST THREAD 15:0 (sheet 203 l.100-102): the thread, by
         * queue number, that receives this outbound thread's messages;
         * inbound threads ignore it. Stored; it routes an outbound thread
         * with no
         * firmware receiver (ti_sec_proxy_route()); the DMSC's threads
         * keep their fixed routing, so a new destination of one is logged.
         */
        uint32_t v = ti_sec_proxy_merge(t->scfg_dst, value, off, size) &
                     0xffff;

        if (t->is_outbound && t->cb && v != t->scfg_dst) {
            qemu_log_mask(LOG_UNIMP, "ti-sec-proxy: thread %d: THREAD_DST "
                          "%u stored, the firmware's routing kept\n",
                          thread_num, v);
        }
        t->dst_set = true;
        t->scfg_dst = v;
        break;
    }
    }
}

static const MemoryRegionOps ti_sec_proxy_scfg_ops = {
    .read = ti_sec_proxy_read_scfg,
    .write = ti_sec_proxy_write_scfg,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
};

static uint64_t ti_sec_proxy_read_rt(void *opaque, hwaddr addr, unsigned size)
{
    TISecProxyState *s = opaque;
    int thread_num = ti_sec_proxy_thread(s, "rt", addr, false);
    hwaddr off = addr % SEC_PROXY_THREAD_STRIDE;
    struct TISecProxyThreadInfo *tinfo;
    uint32_t reg_val;
    uint64_t ret;

    if (thread_num < 0) {
        return 0;
    }
    tinfo = &s->thread_info[thread_num];

    if (off >= 4 && off < 8) {
        /* THREAD_THR_j THR_CNT 7:0, sheet 203 l.51-55 */
        reg_val = tinfo->thr_cnt;
    } else if (off < 4) {
        /*
         * THREAD_STATUS_j, sheet 203 l.36-50: ERROR 31, DIR 30, MAX_CNT
         * 23:16 (outbound: SCFG CTL MAX_CNT once written, before that the
         * model's credit count), CUR_CNT 7:0.
         */
        uint32_t max = (tinfo->scfg_ctl >> 16) & 0xff;

        if (!tinfo->allocated) {
            /* no host, no credits: the reset value 0 (sheet 204) */
            reg_val = tinfo->error ? 0x80000000u : 0;
        } else {
            reg_val = MIN(ti_sec_proxy_cur(tinfo) +
                          ti_sec_proxy_ring_cnt(s, tinfo), 255) |
                      (tinfo->error ? 0x80000000u : 0) |
                      (tinfo->is_outbound ? 0x0 : 0x40000000) |
                      (tinfo->is_outbound ?
                       ((max ? max : tinfo->num_messages) << 16) :
                       (max << 16));
        }
    } else {
        reg_val = 0;
    }

    ret = ti_sec_proxy_lanes(reg_val, off, size);
    trace_ti_sec_proxy_read_rt(
        ti_sec_proxy_get_thread_channel_name(s, thread_num), ret, addr);
    return ret;
}

static void ti_sec_proxy_write_rt(void *opaque, hwaddr addr, uint64_t value,
                                  unsigned size)
{
    TISecProxyState *s = opaque;
    int thread_num = ti_sec_proxy_thread(s, "rt", addr, true);
    hwaddr off = addr % SEC_PROXY_THREAD_STRIDE;
    struct TISecProxyThreadInfo *t;
    g_autofree char *path = NULL;

    if (thread_num < 0) {
        return;
    }
    t = &s->thread_info[thread_num];
    if (off >= 4 && off < 8) {
        t->thr_cnt = ti_sec_proxy_merge(t->thr_cnt, value, off, size) & 0xff;
        ti_sec_proxy_events(s, t);
        return;
    }
    if (off < 4) {
        /* ERROR (31) R/W: written 0 clears the error state, back to idle */
        if (off + size > 3 && !(ti_sec_proxy_merge(t->error ? 0x80000000u
                                                   : 0, value, off, size) &
                                0x80000000u)) {
            t->error = false;
            ti_sec_proxy_events(s, t);
        }
        return;
    }
    path = object_get_canonical_path(OBJECT(s));
    qemu_log_mask(LOG_UNIMP,
                  "%s: unimplemented rt write @0x%" HWADDR_PRIx
                  " (thread %d, reg 0x%" HWADDR_PRIx ") size %u value 0x%"
                  PRIx64 " ignored\n", path, addr, thread_num,
                  addr % SEC_PROXY_THREAD_STRIDE, size, value);
}

static const MemoryRegionOps ti_sec_proxy_rt_ops = {
    .read = ti_sec_proxy_read_rt,
    .write = ti_sec_proxy_write_rt,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
};

/* Word index of a target_data access, or -1 past the message window. */
static int ti_sec_proxy_target_word(hwaddr addr, bool is_write)
{
    int reg = (addr % SEC_PROXY_THREAD_STRIDE) >> 2;

    if (reg >= SEC_PROXY_MSG_MAX_WORDS) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-sec-proxy: target_data %s at 0x%" HWADDR_PRIx
                      ": word %d past the %d-word message window\n",
                      is_write ? "write" : "read", addr, reg,
                      SEC_PROXY_MSG_MAX_WORDS);
        return -1;
    }
    return reg;
}

/*
 * Does an access of @size at @addr of a thread window hold the message's
 * completion byte, its final byte (offset 0x3f)? Only then does a write
 * send the message or a read take it (TRM SPRUJ52E 10.2.6.2.2.3: "the
 * final byte in the full size of the message", any access size). The
 * access is aligned (.valid has no unaligned) and at most 4 bytes here:
 * a 64-bit access comes as its two words, the low one first (.impl), so
 * the one at 0x38 completes with its second word.
 */
static bool ti_sec_proxy_final_byte(hwaddr addr, unsigned size)
{
    hwaddr off = addr % SEC_PROXY_THREAD_STRIDE;

    return off < SEC_PROXY_MAX_MSG * 4 &&
           off + size >= SEC_PROXY_MAX_MSG * 4;
}

/*
 * The external buffer, TRM SPRUJ52E 10.2.6.2.2 and 10.2.6.2.6.3: the
 * proxy keeps each thread's message in memory at SCFG BUFFER_H:BUFFER_L,
 * one message size per thread, reached through its VBUSM master port;
 * every host read or write of a thread's data is a read or write there,
 * a completed write reads the whole message back from there for the
 * target, and a read that fetches a new message writes it there whole.
 * Only a one-message temporary buffer is inside the proxy.
 * HW-VERIFY(secproxy): thread t's message is at BUFFER + t * 64 (the 64-byte message size; one msg_size per thread, in thread order), word 0 there holds the private word's SRC_THR, the accesses carry no host credentials, and a BUFFER of 0 (the workbook reset; the model's TIFS stand-in programs none) means the model keeps the messages inside, as before this; TI: 10.2.6.2.2 gives the base and "one msg_size per proxy thread", not the order, the private word's place or the attributes, and says nothing of an unprogrammed base; check: from TIFS's side (CCS on the MCU R5F, main proxy SCFG 0x32800000 writable) read BUFFER_L/H, write a VERSION request to A72_2's low-priority thread 13 from Linux, then read 64 bytes at BUFFER + 13 * 64: words 1..2 the request means the layout is right
 */
static bool ti_sec_proxy_ext(TISecProxyState *s, int t, hwaddr *a)
{
    uint64_t base = ((uint64_t)(s->scfg_glb[1] & 0xffff) << 32) |
                    s->scfg_glb[0];

    if (!base) {
        return false;
    }
    *a = base + (hwaddr)t * SEC_PROXY_MAX_MSG * 4;
    return true;
}

static void ti_sec_proxy_ext_rw(hwaddr a, void *buf, hwaddr len,
                                bool is_write, bool debug)
{
    MemTxAttrs attrs = MEMTXATTRS_UNSPECIFIED;
    MemTxResult r;

    attrs.debug = debug;
    r = address_space_rw(&address_space_memory, a, attrs, buf, len,
                         is_write);
    if (r != MEMTX_OK) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "ti-sec-proxy: external buffer %s at 0x%" HWADDR_PRIx
                      " failed (BUFFER_L/H)\n", is_write ? "write" : "read",
                      a);
    }
}

/* The whole message of thread @t to (@to_ext) or from its external buffer */
static void ti_sec_proxy_ext_msg(TISecProxyState *s, int t, bool to_ext)
{
    struct TISecProxyThreadInfo *ti = &s->thread_info[t];
    uint8_t buf[SEC_PROXY_MSG_MAX_WORDS * 4];
    hwaddr a;

    if (!ti_sec_proxy_ext(s, t, &a)) {
        return;
    }
    if (to_ext) {
        stl_le_p(buf, ti->current_message[0] & 0x3ff);
        for (int w = 1; w < SEC_PROXY_MSG_MAX_WORDS; w++) {
            stl_le_p(buf + 4 * w, ti->current_message[w]);
        }
        ti_sec_proxy_ext_rw(a, buf, sizeof(buf), true, false);
        return;
    }
    ti_sec_proxy_ext_rw(a, buf, sizeof(buf), false, false);
    /* word 0 is the proxy's private word, not the host's */
    for (int w = 1; w < SEC_PROXY_MSG_MAX_WORDS; w++) {
        ti->current_message[w] = ldl_le_p(buf + 4 * w);
    }
}

/*
 * A host access of @size bytes at word @reg, byte @byte of thread @t's
 * message, made to its external buffer; false without one.
 */
static bool ti_sec_proxy_ext_access(TISecProxyState *s, int t, int reg,
                                    int byte, unsigned size, uint32_t *val,
                                    bool is_write, bool debug)
{
    uint8_t buf[4] = { 0 };
    hwaddr a;

    if (!ti_sec_proxy_ext(s, t, &a)) {
        return false;
    }
    if (size == 2) {
        byte &= ~1;             /* odd halfwords rounded down, as below */
    } else if (size == 4) {
        byte = 0;
    }
    a += 4 * reg + byte;
    if (is_write) {
        stl_le_p(buf, *val);
        ti_sec_proxy_ext_rw(a, buf, size, true, debug);
    } else {
        ti_sec_proxy_ext_rw(a, buf, size, false, debug);
        *val = ldl_le_p(buf);
    }
    return true;
}

static MemTxResult ti_sec_proxy_read_target(void *opaque, hwaddr addr,
                                            uint64_t *data, unsigned size,
                                            MemTxAttrs attrs)
{
    TISecProxyState *s = opaque;
    int thread_num;
    int reg;
    struct TISecProxyThreadInfo *tinfo;

    *data = 0;
    if (attrs.debug) {
        /*
         * An emulation debug read (gdbstub, the monitor's x) has no side
         * effect: no target read, no completion, no error state; it reads
         * the thread's current buffer even when its message has completed
         * (TRM SPRUJ52E 10.2.6.2.13).
         * HW-VERIFY(tisci): a debug read of a thread window returns the thread's current buffer whatever its direction or error state, the private word as SRC_THR, and past the 16 words 0; TI: TRM 10.2.6.2.13 says only that an emudbg read has no side effects and reads the current buffer; check: with CCS on an A72 (debug access through the DAP, emudbg set) read 0x32C0B004 and 0x32C0B03C of A72_2's response thread 11 with a response pending, then from Linux the RT status 0x3240B000 still counts it
         */
        hwaddr t = addr / SEC_PROXY_THREAD_STRIDE;
        hwaddr w = (addr % SEC_PROXY_THREAD_STRIDE) >> 2;

        if (t < s->num_threads && w < SEC_PROXY_MSG_MAX_WORDS) {
            uint32_t v;

            tinfo = &s->thread_info[t];
            *data = ti_sec_proxy_lanes(w ? tinfo->current_message[w] :
                                       tinfo->current_message[0] & 0x3ff,
                                       addr, size);
            /* the current buffer is the external one once in use */
            if (w && (tinfo->reading || tinfo->is_outbound) &&
                ti_sec_proxy_ext_access(s, t, w, addr & 3, size, &v,
                                        false, true)) {
                *data = v;
            }
        }
        return MEMTX_OK;
    }
    thread_num = ti_sec_proxy_thread(s, "target_data", addr, false);
    reg = ti_sec_proxy_target_word(addr, false);
    if (thread_num < 0) {
        return MEMTX_OK;
    }
    tinfo = &s->thread_info[thread_num];
    if (tinfo->error) {
        return MEMTX_OK;
    }
    if (reg < 0) {
        ti_sec_proxy_set_error(s, thread_num, "read past the message");
        return MEMTX_OK;
    }
    if (tinfo->is_outbound) {
        ti_sec_proxy_set_error(s, thread_num, "read of an outbound thread");
        return MEMTX_OK;
    }

    ti_sec_proxy_ring_pull(s, thread_num, attrs);
    /* a count of 0 reads the empty message, whatever the ring holds */
    *data = !ti_sec_proxy_cur(tinfo) ? 0 :
            ti_sec_proxy_lanes(reg ? tinfo->current_message[reg] :
                               tinfo->current_message[0] & 0x3ff, addr, size);
    /*
     * The first read of a waiting message fetches it and writes it whole
     * to the external buffer; this read and the further ones are served
     * from there (TRM SPRUJ52E 10.2.6.2.6.2, 10.2.6.2.6.3). With nothing
     * waiting the read gets the empty message, all 0s, from the proxy.
     */
    if (ti_sec_proxy_cur(tinfo)) {
        uint32_t v;

        if (!tinfo->reading) {
            ti_sec_proxy_ext_msg(s, thread_num, true);
            tinfo->reading = true;
        }
        if (reg && ti_sec_proxy_ext_access(s, thread_num, reg, addr & 3,
                                           size, &v, false, false)) {
            *data = v;
        }
    }

    /* Reading the completion byte of a read thread takes its message. */
    if (ti_sec_proxy_final_byte(addr, size)) {
        tinfo->reading = false;
        trace_ti_sec_proxy_complete_read(
            ti_sec_proxy_get_thread_channel_name(s, thread_num),
            tinfo->num_messages);
        if (!ti_sec_proxy_cur(tinfo)) {
            /*
             * Nothing pending as the count sees it: an empty message, and
             * messages past a saturate stay in the ring.
             */
            if (!tinfo->num_messages) {
                memset(tinfo->current_message, 0,
                       sizeof(tinfo->current_message));
            }
            qemu_irq_lower(s->irq_evt);
            ti_sec_proxy_events(s, tinfo);
            return MEMTX_OK;
        }
        if (tinfo->current_message[0] & SEC_PROXY_ROUTED) {
            ti_sec_proxy_credit_back(s, tinfo->current_message[0] & 0x3ff);
        }
        if (tinfo->num_messages > 1) {
            memcpy(tinfo->current_message, tinfo->queue,
                   sizeof(tinfo->current_message));
            memmove(tinfo->queue, &tinfo->queue[SEC_PROXY_MSG_MAX_WORDS],
                    (tinfo->num_messages - 2) * SEC_PROXY_MSG_MAX_WORDS *
                    sizeof(uint32_t));
            tinfo->num_messages--;
        } else {
            /*
             * Nothing pending now: a further read gets "an empty
             * message, where the data is all 0s" (TRM SPRUJ52E
             * 10.2.6.2.6.2, 10.2.6.2.2.1).
             */
            tinfo->num_messages = 0;
            memset(tinfo->current_message, 0, sizeof(tinfo->current_message));
        }
        if (tinfo->num_spill) {
            /* the ring's next message moves up into the queue */
            memcpy(ti_sec_proxy_slot(tinfo, tinfo->num_messages),
                   tinfo->spill, SEC_PROXY_MSG_MAX_WORDS * sizeof(uint32_t));
            memmove(tinfo->spill, &tinfo->spill[SEC_PROXY_MSG_MAX_WORDS],
                    (tinfo->num_spill - 1) * SEC_PROXY_MSG_MAX_WORDS *
                    sizeof(uint32_t));
            tinfo->num_spill--;
            tinfo->num_messages++;
        }
        if (!ti_sec_proxy_cur(tinfo)) {
            qemu_irq_lower(s->irq_evt);
        }
        ti_sec_proxy_events(s, tinfo);
    }
    return MEMTX_OK;
}

static MemTxResult ti_sec_proxy_write_target(void *opaque, hwaddr addr,
                                             uint64_t value, unsigned size,
                                             MemTxAttrs attrs)
{
    TISecProxyState *s = opaque;
    int thread_num = ti_sec_proxy_thread(s, "target_data", addr, true);
    int reg = ti_sec_proxy_target_word(addr, true);
    int byte = addr & 0x3;  /* byte offset within the 32-bit register */
    struct TISecProxyThreadInfo *tinfo;
    uint32_t cur, v32;

    if (thread_num < 0) {
        return MEMTX_OK;
    }
    tinfo = &s->thread_info[thread_num];
    if (tinfo->error) {
        return MEMTX_OK;
    }
    if (reg < 0) {
        ti_sec_proxy_set_error(s, thread_num, "write past the message");
        return MEMTX_OK;
    }
    if (!tinfo->is_outbound) {
        ti_sec_proxy_set_error(s, thread_num, "write to an inbound thread");
        return MEMTX_OK;
    }
    if (reg == 0) {
        /* The private word: writes are ignored (TRM 10.2.6.2.2.2). */
        return MEMTX_OK;
    }

    cur = tinfo->current_message[reg];
    v32 = (uint32_t)value;

    if (size == 1) {
        uint32_t mask = 0xffu << (8 * byte);
        cur = (cur & ~mask) | ((v32 & 0xffu) << (8 * byte));
    } else if (size == 2) {
        /* Round odd halfword writes down, same as in the read path. */
        int hbyte = (byte & ~1);
        uint32_t mask = 0xffffu << (8 * hbyte);
        cur = (cur & ~mask) | ((v32 & 0xffffu) << (8 * hbyte));
    } else if (size == 4) {
        cur = v32;
    } else {
        return MEMTX_OK;
    }

    tinfo->current_message[reg] = cur;
    /* the host's bytes go to the external buffer (TRM 10.2.6.2.6.3) */
    ti_sec_proxy_ext_access(s, thread_num, reg, byte, size, &v32, true,
                            false);

    /*
     * The message is sent when its completion byte (offset 0x3f) is
     * written, by an access of any size that holds it; a byte or
     * halfword write lower in the last word only stores its data (TRM
     * SPRUJ52E 10.2.6.2.2.3).
     */
    if (ti_sec_proxy_final_byte(addr, size)) {
        trace_ti_sec_proxy_complete_write(
            ti_sec_proxy_get_thread_channel_name(s, thread_num),
            tinfo->num_messages);
        /*
         * The whole message is read from the external buffer into the
         * temporary one for the target: bytes the host never wrote are
         * the buffer's earlier data (TRM 10.2.6.2.6.1, 10.2.6.2.6.3).
         */
        ti_sec_proxy_ext_msg(s, thread_num, false);

        if (tinfo->cb && tinfo->credit_flow && !tinfo->num_messages) {
            /*
             * No credit: the message is not sent and stays in the thread's
             * buffer, so that writing its completion byte again once a
             * credit is back sends it (TRM SPRUJ52E 10.2.6.2.6.1).
             */
            qemu_log_mask(LOG_GUEST_ERROR,
                          "ti-sec-proxy: thread %d: message completed with "
                          "no credit (receiver's queue full), not sent; "
                          "kept until its completion byte is written "
                          "again\n", thread_num);
        } else if (tinfo->cb) {
            trace_ti_sec_proxy_announce_callback(
                ti_sec_proxy_get_thread_channel_name(s, thread_num));
            /* Words 1..15 are the message; word 0 is not part of it. */
            tinfo->cb(tinfo->cb_opaque, thread_num, &tinfo->current_message[1],
                      SEC_PROXY_MSG_MAX_WORDS - 1);
        } else {
            ti_sec_proxy_route(s, thread_num, attrs);
        }
    }
    return MEMTX_OK;
}

/*
 * A thread's data takes byte, 32-bit and 64-bit accesses (TRM SPRUJ52E
 * 10.2.6.2.2.3: the completion byte "can be written by any size access,
 * whether byte, 32-bit, or 64-bit word"). The handlers above work on one
 * 32-bit word of the message; the memory core hands them a 64-bit access
 * as two 32-bit ones, the lower address first (.impl), so a 64-bit write
 * at 0x38 stores word 14, then stores word 15 and sends, and a 64-bit
 * read there returns both and takes the message. Without 8 in .valid an
 * A72's 64-bit load or store here got a bus error (qtest's readq/writeq
 * did not: the flat view splits those before the device).
 * HW-VERIFY(secproxy): a 64-bit access to a thread's data acts as its two 32-bit halves in address order (a 64-bit write at 0 leaves the private word alone and stores word 1; one past the message is the error of 10.2.6.2.6.5), and a 64-bit read holding the completion byte takes the message as a 32-bit read of 0x3c does; TI: TRM 10.2.6.2.2.3 names the 64-bit access for writing the completion byte and says "any size access", no more; check: on an A72 at EL1/EL2 non-secure (the boot firewall 4720 opens A72_2's threads to Priv ID 1 non-secure only; from EL3 use A72_0's threads 3 and 1, as the qtest does) `str x0, [x1, #0x38]` to a host's outbound thread (A72_2 low priority, 0x32C0D038) with a VERSION request in words 1..2, then RT STATUS of its response thread 11 (0x3240B000) counts 1, and `ldr x0, [x2, #0x38]` from 0x32C0B038 takes it (count 0)
 */
static const MemoryRegionOps ti_sec_proxy_target_ops = {
    .read_with_attrs = ti_sec_proxy_read_target,
    .write_with_attrs = ti_sec_proxy_write_target,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 1,
        .max_access_size = 8,
    },
    .impl = {
        .min_access_size = 1,
        .max_access_size = 4,
    },
};

static void ti_sec_proxy_init(Object *obj)
{
    TISecProxyState *s = TI_SEC_PROXY(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);
    s->reg_array = register_init_block32(DEVICE(obj), sec_proxy_mmrs_regs_info,
                                         ARRAY_SIZE(sec_proxy_mmrs_regs_info),
                                         s->regs_info, s->regs,
                                         &ti_sec_proxy_mmr_ops, true, 0x100);
    sysbus_init_mmio(sbd, &s->reg_array->mem);

    /* scfg, rt and target_data (MMIO 1..3) are sized and added in realize. */

    sysbus_init_irq(sbd, &s->irq_evt);
}

static const TypeInfo ti_sec_proxy_info = {
    .name = TYPE_TI_SEC_PROXY,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TISecProxyState),
    .class_init = ti_sec_proxy_class_init,
    .instance_init = ti_sec_proxy_init,
};

static void ti_sec_proxy_types(void)
{
    type_register_static(&ti_sec_proxy_info);
}

type_init(ti_sec_proxy_types)
