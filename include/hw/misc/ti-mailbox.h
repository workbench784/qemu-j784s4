/*
 * TI mailbox (IPC)
 *
 * Copyright (c) 2025 CMBLU Energy AG
 * Author: Wadim Mueller <wafgo01@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * See hw/misc/ti-mailbox.c for the provenance, properties and limits.
 */

#ifndef TI_MAILBOX_H
#define TI_MAILBOX_H

#include "qemu/fifo32.h"
#include "qemu/timer.h"
#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_MAILBOX "ti-mailbox"
OBJECT_DECLARE_SIMPLE_TYPE(TIMailboxState, TI_MAILBOX)

#define TI_MAILBOX_NUM_MBOX 16
#define TI_MAILBOX_NUM_USERS_MAX 4
#define TI_MAILBOX_NUM_USERS_DEFAULT 4
#define TI_MAILBOX_FIFO_DEPTH_MAX 4
#define TI_MAILBOX_FIFO_DEPTH_DEFAULT 4
/* REVISION: the AM64x series' value (default) and J784S4's (SPRUJ52E). */
#define TI_MAILBOX_REVISION_AM64X 0x66FC8900
#define TI_MAILBOX_REVISION_J784S4 0x66FCA100

typedef struct TIMailboxUser {
    uint32_t irq_enable;
    uint32_t raw_set;
    uint32_t raw_clear_mask;
    bool irq_level;
    qemu_irq irq;
} TIMailboxUser;

/*
 * A stand-in for the core that reads message queue @fifo (no code of that
 * core runs): called after a write to MAILBOX_MESSAGE_fifo was queued; the
 * message has already been taken out of the queue, as the core would.
 */
typedef void (*TIMailboxMsgHook)(void *opaque, int fifo, uint32_t val);

struct TIMailboxState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    Fifo32 mbox[TI_MAILBOX_NUM_MBOX];
    TIMailboxUser users[TI_MAILBOX_NUM_USERS_MAX];
    uint8_t num_users;
    uint8_t num_fifos;
    uint8_t fifo_depth;
    uint8_t mailbox_id;
    uint32_t revision;
    /* IRQ_STATUS_RAW_j test write: the forced bits drop when this ends */
    QEMUTimer *raw_timer;
    uint32_t raw_pulse_ns;
    TIMailboxMsgHook msg_hook[TI_MAILBOX_NUM_MBOX];
    void *msg_hook_opaque[TI_MAILBOX_NUM_MBOX];
    /* the hook's core does not read the queue now (it is off): words stay */
    bool msg_hold[TI_MAILBOX_NUM_MBOX];
};

/* Install @hook for message queue @fifo (board wiring, before reset). */
void ti_mailbox_set_msg_hook(TIMailboxState *s, int fifo,
                             TIMailboxMsgHook hook, void *opaque);
/* Queue @val in @fifo as a write by another core would; false if full. */
bool ti_mailbox_post(TIMailboxState *s, int fifo, uint32_t val);
/*
 * The hook's core stops (@hold) or starts reading queue @fifo: while held,
 * written words stay in the queue as with a core that is off (the queue
 * fills, MSGSTATUS and IRQ_STATUS_RAW show them); on release the words
 * queued are taken and given to the hook in order. Owner state, not reset
 * by the mailbox's own reset.
 */
void ti_mailbox_set_msg_hold(TIMailboxState *s, int fifo, bool hold);
/*
 * What the core of user @user does with IRQ_ENABLE_SET_user (@on) or
 * IRQ_ENABLE_CLR_user (!@on) for the event bits @mask, e.g. TI IPC's
 * Mailbox_enableNewMsgInt() of a remote core whose code does not run here.
 */
void ti_mailbox_user_irq_enable(TIMailboxState *s, int user, uint32_t mask,
                                bool on);

#endif
