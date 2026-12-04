/*
 * TI K3 secure proxy
 *
 * Copyright (c) 2025 CMBLU Energy AG
 * Author: Wadim Mueller <wafgo01@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef TI_SEC_PROXY_H
#define TI_SEC_PROXY_H

#include "hw/core/sysbus.h"
#include "hw/core/register.h"
#include "system/dma.h"
#include "qom/object.h"

#define TYPE_TI_SEC_PROXY "ti.sec-proxy"

/* MMRS registers by word: PID 0x0, CONFIG 0x4, GLB_EVT 0x14 (index 5) */
#define RMAX_TI_SEC_PROXY (6)

OBJECT_DECLARE_SIMPLE_TYPE(TISecProxyState, TI_SEC_PROXY)

typedef void (*TISecProxyMsgCb)(void *opaque,
                               uint16_t thread_id,
                               const uint32_t *words,
                               size_t nwords);

enum TISciThreadIds {
    MAIN_0_R5_0_READ_RESPONSE_THREAD_ID = 0,
    MAIN_0_R5_0_WRITE_THREAD_ID = 1,
    MAIN_0_R5_1_READ_RESPONSE_THREAD_ID = 2,
    MAIN_0_R5_1_WRITE_THREAD_ID = 3,
    MAIN_0_R5_2_READ_RESPONSE_THREAD_ID = 4,
    MAIN_0_R5_2_WRITE_THREAD_ID = 5,
    MAIN_0_R5_3_READ_RESPONSE_THREAD_ID = 6,
    MAIN_0_R5_3_WRITE_THREAD_ID = 7,
    A53_0_READ_RESPONSE_THREAD_ID = 8,
    A53_0_WRITE_THREAD_ID = 9,
    A53_1_READ_RESPONSE_THREAD_ID = 10,
    A53_1_WRITE_THREAD_ID = 11,
    A53_2_READ_RESPONSE_THREAD_ID = 12,
    A53_2_WRITE_THREAD_ID = 13,
    A53_3_READ_RESPONSE_THREAD_ID = 14,
    A53_3_WRITE_THREAD_ID = 15,
    M4_0_READ_RESPONSE_THREAD_ID = 16,
    M4_0_WRITE_THREAD_ID = 17,
    MAIN_1_R5_0_READ_RESPONSE_THREAD_ID = 18,
    MAIN_1_R5_0_WRITE_THREAD_ID = 19,
    MAIN_1_R5_1_READ_RESPONSE_THREAD_ID = 20,
    MAIN_1_R5_1_WRITE_THREAD_ID = 21,
    MAIN_1_R5_2_READ_RESPONSE_THREAD_ID = 22,
    MAIN_1_R5_2_WRITE_THREAD_ID = 23,
    MAIN_1_R5_3_READ_RESPONSE_THREAD_ID = 24,
    MAIN_1_R5_3_WRITE_THREAD_ID = 25,
    A53_4_READ_RESPONSE_THREAD_ID = 26,
    A53_4_WRITE_THREAD_ID = 27,
    ICSSG_0_READ_RESPONSE_THREAD_ID = 28,
    ICSSG_0_WRITE_THREAD_ID = 29,
    ICSSG_1_READ_RESPONSE_THREAD_ID = 30,
    ICSSG_1_WRITE_THREAD_ID = 31,
    SEC_PROXY_THREAD_ID_MAX,
};

#define SEC_PROXY_MSG_MAX_WORDS (16)
#define SEC_PROXY_MSG_FIFO_DEPTH (16)

/*
 * Depth of a read (firmware-to-host) thread: messages it holds before a
 * push is dropped. "read-thread-depths" sets it per thread, up to
 * SEC_PROXY_READ_DEPTH_MAX; without it SEC_PROXY_READ_DEPTH_DEFAULT
 * (chosen, not TI's: TI's depths are per SoC and thread).
 */
#define SEC_PROXY_READ_DEPTH_DEFAULT (8)
/* J784S4: the DM's NAVSS0 thread 341 holds 103 (TISCI sec_proxy.html) */
#define SEC_PROXY_READ_DEPTH_MAX (128)
/* Queue-route messages a read thread holds beyond its depth (model's). */
#define SEC_PROXY_SPILL_MAX (1024)

/*
 * Upper bound of "num-threads"; the thread array is sized by it. The
 * J784S4's main proxy has 370 (TI's register workbook 20250808, sheet
 * 204-203 navss0-sec-proxy-0, SEC_PROXY0_CFG_MMRS_CONFIG THREADS reset
 * 0x172).
 */
#define SEC_PROXY_MAX_THREADS (512)
/* Each thread owns one 4 KiB window in the scfg, rt and target regions. */
#define SEC_PROXY_THREAD_STRIDE (0x1000)

struct TISecProxyThreadInfo {
    uint16_t thread_id;
    uint8_t num_messages;
    /*
     * With "write-threads" given: false for a thread in neither list,
     * which TI's allocation leaves out (STATUS reads 0, workbook sheet
     * 204 THREAD_STATUS_j reset). max_cnt: its Number of Messages
     * (credits of a write thread, depth of a read thread), the reset of
     * SCFG THREAD_CTL MAX_CNT. src_thread: the SRC_THR of the private
     * word of messages pushed to a read thread ("read-thread-sources").
     */
    bool allocated;
    uint8_t max_cnt;
    uint16_t src_thread;
    /*
     * The realize values of allocated and of an outbound thread's count
     * (its credits), which a reset restores: an outbound thread with no
     * firmware receiver takes its credits from SCFG THREAD_CTL MAX_CNT
     * and spends them on the queue route (ti_sec_proxy_route()).
     */
    bool alloc_reset;
    uint8_t credits_reset;
    /*
     * Write thread: the words being written. Read thread: the oldest
     * message, the one the host reads (when num_messages > 0).
     */
    uint32_t current_message[SEC_PROXY_MSG_MAX_WORDS];
    bool is_outbound;
    /*
     * Read thread: its depth, and the messages after the oldest one,
     * num_messages - 1 of them, SEC_PROXY_MSG_MAX_WORDS words each, in
     * order (depth - 1 slots, allocated at realize; NULL for depth 1 and
     * for write threads).
     */
    uint32_t depth;
    uint32_t *queue;
    uint32_t vm_queue_words;   /* migration: words of queue in the stream */
    /*
     * Read thread: queue-route messages beyond its depth (the rest of the
     * target ring, SEC_PROXY_SPILL_MAX at most), num_spill of them in
     * order after the queue; lost: arrivals the count could not take
     * once at 255, so RT STATUS CUR_CNT = num_messages + num_spill - lost
     * (ti_sec_proxy_cur()).
     */
    uint32_t *spill;
    uint32_t num_spill;
    uint32_t vm_spill_words;   /* migration: words of spill in the stream */
    uint32_t lost;
    /*
     * Set by ti_sec_proxy_set_credits(): num_messages of this outbound
     * thread is its receiver's free slots, a commit with none is not sent.
     * Configuration, not migrated (num_messages is).
     */
    bool credit_flow;
    /*
     * SCFG THREAD_CTL (MAX_CNT 23:16, QUEUE 15:0; DIR reads the model's
     * direction), THREAD_EVT_MAP, THREAD_DST and RT THREAD_THR THR_CNT as
     * written (workbook sheet 203 l.51-55, 82-102); error: the thread's
     * error state (RT STATUS ERROR, TRM 10.2.6.2.6.5). QUEUE and DST
     * route the messages of an outbound thread with no firmware receiver
     * (ti_sec_proxy_route()).
     */
    uint32_t scfg_ctl;
    uint32_t scfg_evt_map;
    uint32_t scfg_dst;
    bool dst_set;               /* THREAD_DST written since the reset */
    uint8_t thr_cnt;
    bool error;
    /*
     * Read thread in the read state (TRM SPRUJ52E 10.2.6.2.6.2): its
     * message fetched and copied to the external buffer by the first
     * read, the host's reads served from there until the completion byte.
     */
    bool reading;
    /* Callback invoked on commit (outbound only) */
    TISecProxyMsgCb cb;
    void *cb_opaque;
};

struct TISecProxyState {
    SysBusDevice parent_obj;
    MemoryRegion iomem_scfg;
    MemoryRegion iomem_rt;
    MemoryRegion iomem_target_data;
    RegisterInfoArray *reg_array;
    qemu_irq irq_evt;
    /*
     * Where the threads' threshold and error events go (TRM 10.2.6.2.10,
     * 10.2.6.2.11), set by ti_sec_proxy_set_inta(); NULL: none sent.
     */
    struct TIK3IntaState *inta;
    /*
     * The ring accelerator whose FIFOS window (at target_fifos) the target
     * bursts of the queue route reach (TRM 10.2.6.2.1.1), set by
     * ti_sec_proxy_set_target_ring(); NULL: not reached (logged).
     */
    struct TIK3RingaccState *target_ringacc;
    uint64_t target_fifos;
    uint32_t regs[RMAX_TI_SEC_PROXY];
    RegisterInfo regs_info[RMAX_TI_SEC_PROXY];
    struct TISecProxyThreadInfo thread_info[SEC_PROXY_MAX_THREADS];
    /*
     * SCFG global registers BUFFER_L, BUFFER_H, TARGET_L, TARGET_H,
     * ORDERID (sheet 203 l.56-79); "scfg-target-l" is TARGET_L's reset.
     */
    uint32_t scfg_glb[5];
    uint32_t scfg_target_l;
    uint32_t msg_words;

    /* SoC data, set by the SoC before realize (properties) */
    uint32_t num_threads;      /* "num-threads": threads in use, <= 512 */
    uint64_t region_size;      /* "region-size": size of scfg, rt, target */
    uint32_t num_read_threads; /* "read-threads": firmware-to-host threads */
    uint32_t *read_threads;    /* empty: the AM64x odd/even rule */
    /* "read-thread-depths": one per "read-threads" entry, or empty */
    uint32_t num_read_thread_depths;
    uint32_t *read_thread_depths;
    /* "read-thread-sources": one per "read-threads" entry, or empty */
    uint32_t num_read_thread_sources;
    uint32_t *read_thread_sources;
    /*
     * "write-threads", "write-thread-credits" (one per entry): the
     * host-to-firmware threads and their Number of Messages. Empty: every
     * thread not in "read-threads" writes, with 16 credits; given: a
     * thread in neither list is unallocated.
     */
    uint32_t num_write_threads;
    uint32_t *write_threads;
    uint32_t num_write_thread_credits;
    uint32_t *write_thread_credits;
    /* "mmrs-pid", "mmrs-config": MMRS reset values; 0: the AM64x ones */
    uint32_t mmrs_pid;
    uint32_t mmrs_config;
};


/*
 * Backend API used by ti-dmsc, resp. other consumers. register_msg_cb()
 * fails with @errp on a thread id at or past "num-threads" (the caller's
 * realize passes it on, so a misconfigured consumer stops QEMU at start);
 * push_msg() ignores such a thread id and returns 0. Call these after the
 * secure proxy is realized.
 *
 * push_msg() on a read thread appends the message to its queue and returns
 * the thread's new message count; when the queue already holds its depth
 * the message is dropped with a LOG_GUEST_ERROR line and 0 is returned.
 */
bool ti_sec_proxy_register_msg_cb(TISecProxyState *sp,
                                  uint16_t thread_id,
                                  TISecProxyMsgCb cb,
                                  void *opaque, Error **errp);

size_t ti_sec_proxy_push_msg(TISecProxyState *sp, uint16_t thread_id,
                             const uint32_t *words, size_t nbytes);

uint32_t ti_sec_proxy_get_msg_words(TISecProxyState *sp);

/*
 * Empty a firmware-to-host thread (its count and queue) before requeueing
 * unsolicited messages, e.g. at reset.
 */
void ti_sec_proxy_reset_thread_count(TISecProxyState *sp, uint16_t thread_id);

/*
 * Back-pressure on a host-write thread: its status count (credits) reads
 * @credits, the free slots of the receiver's queue. The receiver calls it
 * again whenever a message is queued or taken. A commit while the count
 * is 0 is not sent (LOG_GUEST_ERROR line, the message kept in the buffer
 * until its completion byte is written again) and the callback is not
 * called. Threads never set keep the fixed count of 16.
 */
/*
 * Send the threads' threshold and error events (SCFG THREAD_EVT_MAP
 * THR_EVT, ERR_EVT) to @inta as levels of those global events.
 */
void ti_sec_proxy_set_inta(TISecProxyState *sp, struct TIK3IntaState *inta);
/* The ring accelerator and its FIFOS window base the target bursts reach */
void ti_sec_proxy_set_target_ring(TISecProxyState *sp,
                                  struct TIK3RingaccState *ra,
                                  uint64_t fifos);

void ti_sec_proxy_set_credits(TISecProxyState *sp, uint16_t thread_id,
                              uint8_t credits);
#endif
