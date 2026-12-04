/*
 * TI AM64x/OMAP mailbox
 *
 * Copyright (c) 2025 CMBLU Energy AG
 * Author: Wadim Mueller <wafgo01@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Written for the AM64x series (patch 8, "ti-mailbox"); the OMAP4
 *   register layout ("MBOX_INTR_CFG_TYPE2") as Linux's
 *   drivers/mailbox/omap-mailbox.c uses it for "ti,am654-mailbox"
 *   (Linux v7.3, read as a reference, nothing copied).
 * - Generalised for J784S4 from TI's SPRUJ52E TRM: section 7.1.1.2,
 *   Table 7-1 (MAILBOX0 and MAILBOX1: 4 users, 12 clusters, 16 message
 *   queues, FIFO depth 4) and the register spreadsheet
 *   J784S4_Registers_Public_20250808.xlsx, sheet NAVSS0_MAILBOX_0
 *   (REVISION 0x66FCA100, IRQ_STATUS_RAW reset 0xAAAAAAAA, the STATUS_CLR
 *   rule "if the hardware still has pending, enabled events, the
 *   interrupt will fire again").
 *
 * Properties: "revision" (REVISION's value, default the AM64x series'
 * 0x66FC8900), "num-users" (1-4), "num-fifos" (message queues, 1-16),
 * "fifo-depth" (1-4), "mailbox-id" (a number for the trace events).
 * Each user has one interrupt output (sysbus IRQ u), a level: high while
 * (raw status & enable) != 0.
 *
 * Limits
 * ------
 * - The new-message and not-full events are levels computed from the
 *   FIFOs. IRQ_EOI bit u (u < num-users) gives user u's line a new
 *   edge (low, then high) when it is high; else, and bits 31:4, nothing.
 *   HW-VERIFY(mailbox-eoi): EOIu re-triggers a still-pending user
 *   interrupt; TI: workbook IRQ_EOI (the end-of-interrupt register software
 *   writes to clear an interrupt), EOIu per user, chapter 7.1 silent
 *   (TI's ADC12_IRQ_EOI text: a new interrupt fires if sources are still
 *   pending); check: on a board,
 *   route a user to an edge-counting input, leave a message pending with
 *   its event enabled and count interrupts per EOI write.
 * - A write of 1 to IRQ_STATUS_CLR_j for an event that is still pending
 *   and enabled (a queue that still holds a message, one that still has
 *   room) gives user j's line a new edge (low, then high): the workbook's
 *   "if the hardware still has pending, enabled events, the interrupt
 *   will fire again in two cycles" (NAVSS0_MAILBOX_0 IRQ_STATUS_CLR_j).
 *   The status reads 1 again at once (a read comes later than two cycles).
 *   HW-VERIFY(ipc): the user's line is low for those two cycles only when no other enabled event of that user is pending, so an acknowledge gives a new rising edge only when the acknowledged events alone held the line; TI: workbook IRQ_STATUS_CLR_j "the interrupt will fire again in two cycles", TRM 7.1.3.4 (one interrupt per user, the OR of its unmasked events) silent on the line in between; check: on a board point the user's line at an edge counter (main INTA LEVI 52 + 4c + u through LEVI_MAP to a counted global event, GEVI_COUNT_j at 0x33800000 + 0x1000 j), leave two messages in queue 0 with NEWMSG0 enabled and write 1 to IRQ_STATUS_CLR_u bit 0: the count goes up by one; then enable NEWMSG1 with a message in queue 1 too and acknowledge bit 0 again: the model expects no count
 * - A write of 1 to IRQ_STATUS_RAW_j sets the bit for two cycles of the
 *   module clock to test interrupt generation, still subject to the
 *   enables; a write of 0 does nothing (workbook NAVSS0_MAILBOX_0
 *   IRQ_STATUS_RAW_j). The forced bits drop when a virtual-clock timer
 *   ends, raw-pulse-ns after the last such write (all users' forced bits
 *   together); IRQ_STATUS_CLR_j clears them sooner. Within the pulse the
 *   bit reads 1 and an enabled one raises the user's line.
 *   HW-VERIFY(ipc): the pulse lasts 8 ns (two cycles of a 250 MHz module clock, MAIN_SYSCLK0 / 2) and a pulse that short reaches the GIC as an interrupt through the interrupt router; TI: workbook IRQ_STATUS_RAW_j "for two cycles", Table 7-3 lists no clock input for MAILBOX0, TRM 7.1.3.4 silent on the line; check: on a board write 1 to 0x31F80100 (IRQ_STATUS_RAW_0 bit 0) with IRQ_ENABLE_SET_0 bit 0 set and the user's line routed to a counted INTA event, then read 0x31F80100: bit 0 clear, the count up by one
 * - No ownership checks between users (the TRM says the hardware has
 *   none either).
 * - Byte and halfword accesses: a partial write is ignored without a bus
 *   error (TRM 7.1.1.1), a partial read gives its bytes (MESSAGE_m: of
 *   the queue head, not taken off); see ti_mailbox_read_any().
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "hw/core/sysbus.h"
#include "qemu/module.h"
#include "qemu/bitops.h"
#include "hw/core/cpu.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/ti-mailbox.h"
#include "trace.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "migration/vmstate.h"
#include "qom/object.h"

#define TI_MAILBOX_MMIO_SIZE 0x200

#define MAILBOX_REVISION 0x00
#define MAILBOX_SYSCONFIG 0x10
#define MAILBOX_MESSAGE_BASE 0x40
#define MAILBOX_FIFO_STATUS_BASE 0x80
#define MAILBOX_MSG_STATUS_BASE 0xC0
#define MAILBOX_IRQ_RAW_BASE 0x100
#define MAILBOX_IRQ_CLR_BASE 0x104
#define MAILBOX_IRQ_EN_SET_BASE 0x108
#define MAILBOX_IRQ_EN_CLR_BASE 0x10C
#define MAILBOX_IRQ_STRIDE 0x10
#define MAILBOX_IRQ_EOI 0x140


static uint32_t ti_mailbox_hw_raw_status(const TIMailboxState *s)
{
    uint32_t raw = 0;

    for (int i = 0; i < s->num_fifos; i++) {
        const Fifo32 *f = &s->mbox[i];
        uint32_t count = fifo32_num_used((Fifo32 *)f);

        if (count > 0) {
            raw |= BIT(i * 2);
        }
        if (count < s->fifo_depth) {
            raw |= BIT(i * 2 + 1);
        }
    }

    return raw;
}

static void ti_mailbox_update_irqs(TIMailboxState *s)
{
    uint32_t hw_raw = ti_mailbox_hw_raw_status(s);

    for (int user = 0; user < s->num_users; user++) {
        TIMailboxUser *u = &s->users[user];
        uint32_t raw = (hw_raw & ~u->raw_clear_mask) | u->raw_set;
        uint32_t masked = raw & u->irq_enable;
        trace_ti_mailbox_irq_eval(s->mailbox_id, user, hw_raw, raw,
                                  u->irq_enable, masked);
        bool level = masked != 0;
        if (level != u->irq_level) {
            trace_ti_mailbox_irq(s->mailbox_id, user, level, raw, u->irq_enable,
                                 masked);
            u->irq_level = level;
        }
        qemu_set_irq(u->irq, level);
    }
}

static bool ti_mailbox_fifo_push(TIMailboxState *s, int mb, uint32_t val)
{
    Fifo32 *f = &s->mbox[mb];
    uint32_t used_before = fifo32_num_used(f);
    bool ok = used_before < s->fifo_depth;

    if (ok) {
        fifo32_push(f, val);
    }
    trace_ti_mailbox_fifo_push(s->mailbox_id, mb, s->fifo_depth, used_before,
                               val, ok);
    return ok;
}

static bool ti_mailbox_fifo_pop(TIMailboxState *s, int mb, uint32_t *val)
{
    Fifo32 *f = &s->mbox[mb];
    uint32_t used_before = fifo32_num_used(f);
    bool ok = !fifo32_is_empty(f);
    uint32_t out = 0;

    if (ok) {
        out = fifo32_pop(f);
    }
    if (val) {
        *val = out;
    }
    trace_ti_mailbox_fifo_pop(s->mailbox_id, mb, s->fifo_depth, used_before,
                              out, ok);
    return ok;
}

static void ti_mailbox_fmt_opt_int(char *buf, size_t len, const char *key,
                                   int value)
{
    if (value < 0) {
        buf[0] = '\0';
        return;
    }

    snprintf(buf, len, " %s=%d", key, value);
}

static void ti_mailbox_fmt_cpu(char *buf, size_t len)
{
    if (!current_cpu) {
        snprintf(buf, len, " cpu=?");
        return;
    }

    snprintf(buf, len, " cpu=%s:%d", object_get_typename(OBJECT(current_cpu)),
             current_cpu->cpu_index);
}

static void ti_mailbox_irq_bits_to_str(uint32_t val, char *buf, size_t len)
{
    size_t pos = 0;
    bool first = true;

    for (int bit = 0; bit < TI_MAILBOX_NUM_MBOX * 2; bit++) {
        if (!(val & BIT(bit))) {
            continue;
        }
        if (pos < len) {
            int mbox = bit / 2;
            const char *event = (bit % 2 == 0) ? "newmsg" : "notfull";
            int n = snprintf(buf + pos, len - pos, "%s%s:%d", first ? "" : ",",
                             event, mbox);
            if (n < 0 || (size_t)n >= len - pos) {
                pos = len - 1;
                break;
            }
            pos += n;
            first = false;
        }
    }

    if (first) {
        g_strlcpy(buf, "-", len);
    }
}

static const char *ti_mailbox_reg_name(hwaddr off, int *mbox, int *user)
{
    *mbox = -1;
    *user = -1;

    switch (off) {
    case MAILBOX_REVISION:
        return "MAILBOX_REVISION";
    case MAILBOX_SYSCONFIG:
        return "MAILBOX_SYSCONFIG";
    case MAILBOX_IRQ_EOI:
        return "MAILBOX_IRQ_EOI";
    default:
        break;
    }

    if (off >= MAILBOX_MESSAGE_BASE &&
        off < MAILBOX_MESSAGE_BASE + TI_MAILBOX_NUM_MBOX * 4) {
        *mbox = (off - MAILBOX_MESSAGE_BASE) / 4;
        return "MAILBOX_MESSAGE_y";
    }

    if (off >= MAILBOX_FIFO_STATUS_BASE &&
        off < MAILBOX_FIFO_STATUS_BASE + TI_MAILBOX_NUM_MBOX * 4) {
        *mbox = (off - MAILBOX_FIFO_STATUS_BASE) / 4;
        return "MAILBOX_FIFO_STATUS_y";
    }

    if (off >= MAILBOX_MSG_STATUS_BASE &&
        off < MAILBOX_MSG_STATUS_BASE + TI_MAILBOX_NUM_MBOX * 4) {
        *mbox = (off - MAILBOX_MSG_STATUS_BASE) / 4;
        return "MAILBOX_MSG_STATUS_y";
    }

    if (off >= MAILBOX_IRQ_RAW_BASE &&
        off < MAILBOX_IRQ_RAW_BASE +
                  TI_MAILBOX_NUM_USERS_MAX * MAILBOX_IRQ_STRIDE) {
        int rel;

        *user = (off - MAILBOX_IRQ_RAW_BASE) / MAILBOX_IRQ_STRIDE;
        rel = (off - MAILBOX_IRQ_RAW_BASE) % MAILBOX_IRQ_STRIDE;
        switch (rel) {
        case 0:
            return "MAILBOX_IRQ_STATUS_RAW_j";
        case 4:
            return "MAILBOX_IRQ_STATUS_CLR_j";
        case 8:
            return "MAILBOX_IRQ_ENABLE_SET_j";
        case 0x0C:
            return "MAILBOX_IRQ_ENABLE_CLR_j";
        default:
            return "MAILBOX_IRQ_UNKNOWN";
        }
    }

    return "UNKNOWN";
}

static uint64_t ti_mailbox_read(void *opaque, hwaddr off, unsigned size)
{
    TIMailboxState *s = opaque;
    uint32_t hw_raw;
    uint32_t raw;
    uint32_t val;
    int mb;
    int user;

    (void)size;

#define TI_MAILBOX_TRACE_READ(_val)                                            \
    do {                                                                       \
        char irq_bits[64];                                                     \
        char trace_cpu_str[64];                                                \
        char trace_mbox_str[24];                                               \
        char trace_user_str[24];                                               \
        char trace_bits_str[96];                                               \
        int trace_mbox;                                                        \
        int trace_user;                                                        \
        const char *trace_reg =                                                \
            ti_mailbox_reg_name(off, &trace_mbox, &trace_user);                \
        const char *trace_bits = "-";                                          \
        const char *trace_bits_strp = "";                                      \
        if (!strcmp(trace_reg, "MAILBOX_IRQ_STATUS_RAW_j") ||                  \
            !strcmp(trace_reg, "MAILBOX_IRQ_STATUS_CLR_j") ||                  \
            !strcmp(trace_reg, "MAILBOX_IRQ_ENABLE_SET_j") ||                  \
            !strcmp(trace_reg, "MAILBOX_IRQ_ENABLE_CLR_j")) {                  \
            ti_mailbox_irq_bits_to_str((uint32_t)(_val), irq_bits,             \
                                       sizeof(irq_bits));                      \
            trace_bits = irq_bits;                                             \
            snprintf(trace_bits_str, sizeof(trace_bits_str), " irq_bits=%s",   \
                     trace_bits);                                              \
            trace_bits_strp = trace_bits_str;                                  \
        }                                                                      \
        ti_mailbox_fmt_cpu(trace_cpu_str, sizeof(trace_cpu_str));              \
        ti_mailbox_fmt_opt_int(trace_mbox_str, sizeof(trace_mbox_str), "mbox", \
                               trace_mbox);                                    \
        ti_mailbox_fmt_opt_int(trace_user_str, sizeof(trace_user_str), "user", \
                               trace_user);                                    \
        trace_ti_mailbox_read(                                                 \
            (uint64_t)off, (uint32_t)(_val), size, trace_reg, s->mailbox_id,   \
            trace_cpu_str, trace_mbox_str, trace_user_str, trace_bits_strp);   \
        return (_val);                                                         \
    } while (0)

    switch (off) {
    case MAILBOX_REVISION:
        TI_MAILBOX_TRACE_READ(s->revision);
    case MAILBOX_SYSCONFIG:
        TI_MAILBOX_TRACE_READ(0);
    case MAILBOX_IRQ_EOI:
        TI_MAILBOX_TRACE_READ(0);
    default:
        break;
    }

    if (off >= MAILBOX_MESSAGE_BASE &&
        off < MAILBOX_MESSAGE_BASE + TI_MAILBOX_NUM_MBOX * 4) {
        mb = (off - MAILBOX_MESSAGE_BASE) / 4;
        if (mb >= s->num_fifos) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: read of absent mailbox %d\n",
                          TYPE_TI_MAILBOX, mb);
            TI_MAILBOX_TRACE_READ(0);
        }
        if (!ti_mailbox_fifo_pop(s, mb, &val)) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: read empty mailbox %d\n",
                          TYPE_TI_MAILBOX, mb);
            TI_MAILBOX_TRACE_READ(0);
        }
        ti_mailbox_update_irqs(s);
        TI_MAILBOX_TRACE_READ(val);
    }

    if (off >= MAILBOX_FIFO_STATUS_BASE &&
        off < MAILBOX_FIFO_STATUS_BASE + TI_MAILBOX_NUM_MBOX * 4) {
        mb = (off - MAILBOX_FIFO_STATUS_BASE) / 4;
        if (mb >= s->num_fifos) {
            TI_MAILBOX_TRACE_READ(0);
        }
        TI_MAILBOX_TRACE_READ(
            fifo32_num_used(&s->mbox[mb]) >= s->fifo_depth ? 1 : 0);
    }

    if (off >= MAILBOX_MSG_STATUS_BASE &&
        off < MAILBOX_MSG_STATUS_BASE + TI_MAILBOX_NUM_MBOX * 4) {
        mb = (off - MAILBOX_MSG_STATUS_BASE) / 4;
        if (mb >= s->num_fifos) {
            TI_MAILBOX_TRACE_READ(0);
        }
        TI_MAILBOX_TRACE_READ(fifo32_num_used(&s->mbox[mb]) & 0x7);
    }

    if (off >= MAILBOX_IRQ_RAW_BASE &&
        off < MAILBOX_IRQ_RAW_BASE +
                  TI_MAILBOX_NUM_USERS_MAX * MAILBOX_IRQ_STRIDE) {
        user = (off - MAILBOX_IRQ_RAW_BASE) / MAILBOX_IRQ_STRIDE;
        if (user >= s->num_users) {
            TI_MAILBOX_TRACE_READ(0);
        }
        hw_raw = ti_mailbox_hw_raw_status(s);
        raw =
            (hw_raw & ~s->users[user].raw_clear_mask) | s->users[user].raw_set;
        if ((off - MAILBOX_IRQ_RAW_BASE) % MAILBOX_IRQ_STRIDE == 0) {
            TI_MAILBOX_TRACE_READ(raw);
        }
        if ((off - MAILBOX_IRQ_RAW_BASE) % MAILBOX_IRQ_STRIDE == 4) {
            TI_MAILBOX_TRACE_READ(raw & s->users[user].irq_enable);
        }
        if ((off - MAILBOX_IRQ_RAW_BASE) % MAILBOX_IRQ_STRIDE == 8) {
            TI_MAILBOX_TRACE_READ(s->users[user].irq_enable);
        }
        if ((off - MAILBOX_IRQ_RAW_BASE) % MAILBOX_IRQ_STRIDE == 0x0C) {
            TI_MAILBOX_TRACE_READ(s->users[user].irq_enable);
        }
    }

    qemu_log_mask(LOG_GUEST_ERROR,
                  "%s: invalid read offset 0x%" HWADDR_PRIx "\n",
                  TYPE_TI_MAILBOX, off);
    TI_MAILBOX_TRACE_READ(0);

#undef TI_MAILBOX_TRACE_READ
}

static void ti_mailbox_write(void *opaque, hwaddr off, uint64_t val,
                             unsigned size)
{
    TIMailboxState *s = opaque;
    int mb;
    int user;
    int rel;

    (void)size;

    {
        char irq_bits[64];
        char trace_cpu_str[64];
        char trace_mbox_str[24];
        char trace_user_str[24];
        char trace_bits_str[96];
        int trace_mbox;
        int trace_user;
        const char *trace_reg =
            ti_mailbox_reg_name(off, &trace_mbox, &trace_user);
        const char *trace_bits = "-";
        const char *trace_bits_strp = "";

        if (!strcmp(trace_reg, "MAILBOX_IRQ_STATUS_RAW_j") ||
            !strcmp(trace_reg, "MAILBOX_IRQ_STATUS_CLR_j") ||
            !strcmp(trace_reg, "MAILBOX_IRQ_ENABLE_SET_j") ||
            !strcmp(trace_reg, "MAILBOX_IRQ_ENABLE_CLR_j")) {
            ti_mailbox_irq_bits_to_str((uint32_t)val, irq_bits,
                                       sizeof(irq_bits));
            trace_bits = irq_bits;
            snprintf(trace_bits_str, sizeof(trace_bits_str), " irq_bits=%s",
                     trace_bits);
            trace_bits_strp = trace_bits_str;
        }

        ti_mailbox_fmt_cpu(trace_cpu_str, sizeof(trace_cpu_str));
        ti_mailbox_fmt_opt_int(trace_mbox_str, sizeof(trace_mbox_str), "mbox",
                               trace_mbox);
        ti_mailbox_fmt_opt_int(trace_user_str, sizeof(trace_user_str), "user",
                               trace_user);
        trace_ti_mailbox_write((uint64_t)off, (uint32_t)val, size, trace_reg,
                               s->mailbox_id, trace_cpu_str, trace_mbox_str,
                               trace_user_str, trace_bits_strp);
    }

    switch (off) {
    case MAILBOX_SYSCONFIG:
        if (val & 0x1) {
            for (int i = 0; i < TI_MAILBOX_NUM_MBOX; i++) {
                fifo32_reset(&s->mbox[i]);
            }
            for (int i = 0; i < s->num_users; i++) {
                TIMailboxUser *u = &s->users[i];

                u->irq_enable = 0;
                u->raw_set = 0;
                u->raw_clear_mask = 0;
            }
            ti_mailbox_update_irqs(s);
        }
        return;
    case MAILBOX_IRQ_EOI:
        /* EOIu: a still-pending user line gives a new edge (Limits). */
        for (int i = 0; i < s->num_users; i++) {
            TIMailboxUser *u = &s->users[i];

            if ((val & BIT(i)) && u->irq_level) {
                trace_ti_mailbox_irq(s->mailbox_id, i, true, 0,
                                     u->irq_enable, 0);
                qemu_set_irq(u->irq, 0);
                qemu_set_irq(u->irq, 1);
            }
        }
        return;
    default:
        break;
    }

    if (off >= MAILBOX_MESSAGE_BASE &&
        off < MAILBOX_MESSAGE_BASE + TI_MAILBOX_NUM_MBOX * 4) {
        mb = (off - MAILBOX_MESSAGE_BASE) / 4;
        {
            char trace_cpu_str[64];
            uint64_t pc = current_cpu
                              ? (uint64_t)current_cpu->cc->get_pc(current_cpu)
                              : 0;

            ti_mailbox_fmt_cpu(trace_cpu_str, sizeof(trace_cpu_str));
            trace_ti_mailbox_msg_write_pc(s->mailbox_id, mb, pc, trace_cpu_str);
        }
        if (mb >= s->num_fifos) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: write to absent mailbox %d\n",
                          TYPE_TI_MAILBOX, mb);
            return;
        }
        if (!ti_mailbox_fifo_push(s, mb, (uint32_t)val)) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: mailbox %d full\n",
                          TYPE_TI_MAILBOX, mb);
            return;
        }
        ti_mailbox_update_irqs(s);
        if (s->msg_hook[mb] && !s->msg_hold[mb]) {
            uint32_t msg;

            /* The stand-in reads the queue as its core would. */
            ti_mailbox_fifo_pop(s, mb, &msg);
            ti_mailbox_update_irqs(s);
            s->msg_hook[mb](s->msg_hook_opaque[mb], mb, msg);
        }
        return;
    }

    if (off >= MAILBOX_IRQ_RAW_BASE &&
        off < MAILBOX_IRQ_RAW_BASE +
                  TI_MAILBOX_NUM_USERS_MAX * MAILBOX_IRQ_STRIDE) {
        user = (off - MAILBOX_IRQ_RAW_BASE) / MAILBOX_IRQ_STRIDE;
        if (user >= s->num_users) {
            return;
        }
        rel = (off - MAILBOX_IRQ_RAW_BASE) % MAILBOX_IRQ_STRIDE;
        uint32_t mask = (uint32_t)val;

        if (rel == 0) {
            if (mask == 0) {
                return;
            }
            s->users[user].raw_set |= mask;
            trace_ti_mailbox_raw_set(s->mailbox_id, user, mask,
                                     s->users[user].raw_set);
            ti_mailbox_update_irqs(s);
            /* two cycles, then the forced bits drop (header) */
            timer_mod(s->raw_timer,
                      qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + s->raw_pulse_ns);
            return;
        }
        if (rel == 4) {
            TIMailboxUser *u = &s->users[user];
            uint32_t raw, pend;

            if (mask == 0) {
                return;
            }
            u->raw_set &= ~mask;
            u->raw_clear_mask &= ~mask;
            trace_ti_mailbox_raw_clear(s->mailbox_id, user, mask,
                                       u->raw_set, u->raw_clear_mask);
            ti_mailbox_update_irqs(s);
            /*
             * An acknowledged event that is still pending and enabled fires
             * again (Limits): the line falls and rises, unless an enabled
             * event this write did not clear holds it high.
             */
            raw = (ti_mailbox_hw_raw_status(s) & ~u->raw_clear_mask) |
                  u->raw_set;
            pend = raw & u->irq_enable;
            if ((pend & mask) && !(pend & ~mask) && u->irq_level) {
                trace_ti_mailbox_irq(s->mailbox_id, user, true, raw,
                                     u->irq_enable, pend);
                qemu_set_irq(u->irq, 0);
                qemu_set_irq(u->irq, 1);
            }
            return;
        }
        if (rel == 8) {
            s->users[user].irq_enable |= mask;
            trace_ti_mailbox_irq_enable(s->mailbox_id, user, 1, mask,
                                        s->users[user].irq_enable);
            ti_mailbox_update_irqs(s);
            return;
        }
        if (rel == 0x0C) {
            s->users[user].irq_enable &= ~mask;
            trace_ti_mailbox_irq_enable(s->mailbox_id, user, 0, mask,
                                        s->users[user].irq_enable);
            ti_mailbox_update_irqs(s);
            return;
        }
    }

    qemu_log_mask(LOG_GUEST_ERROR,
                  "%s: invalid write offset 0x%" HWADDR_PRIx "\n",
                  TYPE_TI_MAILBOX, off);
}

/*
 * Byte and halfword accesses (TRM SPRUJ52E 7.1.1.1: "partial writes do
 * not advance the FIFO pointers"): a partial write is ignored, with no bus
 * error; a partial read returns the addressed bytes of the 32-bit value,
 * and of a MESSAGE register without taking the message off the queue.
 * HW-VERIFY(ipc): a byte or halfword write to any mailbox register is ignored (not only a MESSAGE write) and answers without a bus error, and a partial read of MESSAGE_m returns the queue head's bytes without a pop; TI: 7.1.1.1 says only that partial writes do not advance the FIFO pointers, silent on the other registers, on reads and on an error response; check: on a board strb 0x31F80040 (MESSAGE_0) and strh 0x31F80108 (IRQ_ENABLE_SET_0), see no abort, MSG_STATUS_0 0x31F800C0 and IRQ_ENABLE_SET_0 still 0; then queue a word, ldrb 0x31F80040 and read MSG_STATUS_0 (expect 1)
 */
static uint64_t ti_mailbox_read_any(void *opaque, hwaddr off, unsigned size)
{
    TIMailboxState *s = opaque;
    hwaddr word = off & ~(hwaddr)3;
    uint32_t val = 0;

    if (size == 4) {
        return ti_mailbox_read(opaque, off, size);
    }
    if (word >= MAILBOX_MESSAGE_BASE &&
        word < MAILBOX_MESSAGE_BASE + TI_MAILBOX_NUM_MBOX * 4) {
        int mb = (word - MAILBOX_MESSAGE_BASE) / 4;
        uint8_t buf[4];

        if (mb < s->num_fifos &&
            fifo8_peek_buf(&s->mbox[mb].fifo, buf, 4) == 4) {
            val = ldl_le_p(buf);
        }
    } else {
        val = ti_mailbox_read(opaque, word, 4);
    }
    return extract32(val, (off & 3) * 8, size * 8);
}

static void ti_mailbox_write_any(void *opaque, hwaddr off, uint64_t val,
                                 unsigned size)
{
    if (size != 4) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "%s: %u-byte write 0x%" PRIx64 " to offset 0x%"
                      HWADDR_PRIx " ignored (partial write)\n",
                      TYPE_TI_MAILBOX, size, val, off);
        return;
    }
    ti_mailbox_write(opaque, off, val, size);
}

static const MemoryRegionOps ti_mailbox_ops = {
    .read = ti_mailbox_read_any,
    .write = ti_mailbox_write_any,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .valid.unaligned = false,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

void ti_mailbox_set_msg_hook(TIMailboxState *s, int fifo,
                             TIMailboxMsgHook hook, void *opaque)
{
    assert(fifo >= 0 && fifo < TI_MAILBOX_NUM_MBOX);
    s->msg_hook[fifo] = hook;
    s->msg_hook_opaque[fifo] = opaque;
}

bool ti_mailbox_post(TIMailboxState *s, int fifo, uint32_t val)
{
    bool ok;

    if (fifo < 0 || fifo >= s->num_fifos) {
        return false;
    }
    ok = ti_mailbox_fifo_push(s, fifo, val);
    ti_mailbox_update_irqs(s);
    return ok;
}

void ti_mailbox_set_msg_hold(TIMailboxState *s, int fifo, bool hold)
{
    uint32_t msg;

    assert(fifo >= 0 && fifo < TI_MAILBOX_NUM_MBOX);
    s->msg_hold[fifo] = hold;
    while (!hold && s->msg_hook[fifo] && fifo < s->num_fifos &&
           !s->msg_hold[fifo] && ti_mailbox_fifo_pop(s, fifo, &msg)) {
        ti_mailbox_update_irqs(s);
        s->msg_hook[fifo](s->msg_hook_opaque[fifo], fifo, msg);
    }
}

void ti_mailbox_user_irq_enable(TIMailboxState *s, int user, uint32_t mask,
                                bool on)
{
    if (user < 0 || user >= s->num_users) {
        return;
    }
    if (on) {
        s->users[user].irq_enable |= mask;
    } else {
        s->users[user].irq_enable &= ~mask;
    }
    trace_ti_mailbox_irq_enable(s->mailbox_id, user, on, mask,
                                s->users[user].irq_enable);
    ti_mailbox_update_irqs(s);
}

static void ti_mailbox_raw_pulse_end(void *opaque)
{
    TIMailboxState *s = opaque;

    for (int i = 0; i < s->num_users; i++) {
        s->users[i].raw_set = 0;
    }
    ti_mailbox_update_irqs(s);
}

static void ti_mailbox_reset(DeviceState *dev)
{
    TIMailboxState *s = TI_MAILBOX(dev);

    trace_ti_mailbox_reset_state(s->mailbox_id);
    for (int i = 0; i < TI_MAILBOX_NUM_MBOX; i++) {
        fifo32_reset(&s->mbox[i]);
    }
    for (int i = 0; i < s->num_users; i++) {
        TIMailboxUser *u = &s->users[i];

        u->irq_enable = 0;
        u->raw_set = 0;
        u->raw_clear_mask = 0;
        u->irq_level = false;
    }
    timer_del(s->raw_timer);

    ti_mailbox_update_irqs(s);
}

static void ti_mailbox_realize(DeviceState *dev, Error **errp)
{
    TIMailboxState *s = TI_MAILBOX(dev);

    if (s->num_users == 0 || s->num_users > TI_MAILBOX_NUM_USERS_MAX) {
        error_setg(errp, "num-users must be between 1 and %u",
                   TI_MAILBOX_NUM_USERS_MAX);
        return;
    }

    if (s->num_fifos == 0 || s->num_fifos > TI_MAILBOX_NUM_MBOX) {
        error_setg(errp, "num-fifos must be between 1 and %u",
                   TI_MAILBOX_NUM_MBOX);
        return;
    }

    if (s->fifo_depth == 0 || s->fifo_depth > TI_MAILBOX_FIFO_DEPTH_MAX) {
        error_setg(errp, "fifo-depth must be between 1 and %u",
                   TI_MAILBOX_FIFO_DEPTH_MAX);
        return;
    }

    for (int i = 0; i < TI_MAILBOX_NUM_MBOX; i++) {
        fifo32_create(&s->mbox[i], s->fifo_depth);
    }

    s->raw_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, ti_mailbox_raw_pulse_end,
                                s);

    memory_region_init_io(&s->iomem, OBJECT(s), &ti_mailbox_ops, s,
                          TYPE_TI_MAILBOX, TI_MAILBOX_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->iomem);

    for (int i = 0; i < s->num_users; i++) {
        sysbus_init_irq(SYS_BUS_DEVICE(dev), &s->users[i].irq);
    }
}

static void ti_mailbox_finalize(Object *obj)
{
    TIMailboxState *s = TI_MAILBOX(obj);

    for (int i = 0; i < TI_MAILBOX_NUM_MBOX; i++) {
        fifo32_destroy(&s->mbox[i]);
    }
    if (s->raw_timer) {
        timer_free(s->raw_timer);
    }
}

static const Property ti_mailbox_properties[] = {
    DEFINE_PROP_UINT8("num-users", TIMailboxState, num_users,
                      TI_MAILBOX_NUM_USERS_DEFAULT),
    DEFINE_PROP_UINT8("fifo-depth", TIMailboxState, fifo_depth,
                      TI_MAILBOX_FIFO_DEPTH_DEFAULT),
    DEFINE_PROP_UINT8("num-fifos", TIMailboxState, num_fifos,
                      TI_MAILBOX_NUM_MBOX),
    DEFINE_PROP_UINT8("mailbox-id", TIMailboxState, mailbox_id, 0),
    DEFINE_PROP_UINT32("revision", TIMailboxState, revision,
                       TI_MAILBOX_REVISION_AM64X),
    /* IRQ_STATUS_RAW_j test write: two module clock cycles (header) */
    DEFINE_PROP_UINT32("raw-pulse-ns", TIMailboxState, raw_pulse_ns, 8),
};

static const VMStateDescription vmstate_ti_mailbox_user = {
    .name = "ti-mailbox/user",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(irq_enable, TIMailboxUser),
        VMSTATE_UINT32(raw_set, TIMailboxUser),
        VMSTATE_UINT32(raw_clear_mask, TIMailboxUser),
        VMSTATE_BOOL(irq_level, TIMailboxUser),
        VMSTATE_END_OF_LIST()
    },
};

#define VMSTATE_TI_MAILBOX_FIFO(n) VMSTATE_FIFO32(mbox[n], TIMailboxState)

static const VMStateDescription vmstate_ti_mailbox = {
    .name = TYPE_TI_MAILBOX,
    .version_id = 2,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        /* All 16 FIFOs exist whatever num-fifos says (realize). */
        VMSTATE_TI_MAILBOX_FIFO(0), VMSTATE_TI_MAILBOX_FIFO(1),
        VMSTATE_TI_MAILBOX_FIFO(2), VMSTATE_TI_MAILBOX_FIFO(3),
        VMSTATE_TI_MAILBOX_FIFO(4), VMSTATE_TI_MAILBOX_FIFO(5),
        VMSTATE_TI_MAILBOX_FIFO(6), VMSTATE_TI_MAILBOX_FIFO(7),
        VMSTATE_TI_MAILBOX_FIFO(8), VMSTATE_TI_MAILBOX_FIFO(9),
        VMSTATE_TI_MAILBOX_FIFO(10), VMSTATE_TI_MAILBOX_FIFO(11),
        VMSTATE_TI_MAILBOX_FIFO(12), VMSTATE_TI_MAILBOX_FIFO(13),
        VMSTATE_TI_MAILBOX_FIFO(14), VMSTATE_TI_MAILBOX_FIFO(15),
        VMSTATE_STRUCT_ARRAY(users, TIMailboxState, TI_MAILBOX_NUM_USERS_MAX,
                             1, vmstate_ti_mailbox_user, TIMailboxUser),
        VMSTATE_TIMER_PTR_V(raw_timer, TIMailboxState, 2),
        VMSTATE_END_OF_LIST()
    },
};

static void ti_mailbox_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    device_class_set_legacy_reset(dc, ti_mailbox_reset);
    dc->realize = ti_mailbox_realize;
    dc->vmsd = &vmstate_ti_mailbox;
    dc->user_creatable = false;
    device_class_set_props(dc, ti_mailbox_properties);
}

static const TypeInfo ti_mailbox_types[] = {
    {
    .name = TYPE_TI_MAILBOX,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIMailboxState),
    .class_init = ti_mailbox_class_init,
    .instance_finalize = ti_mailbox_finalize,
    }
};

DEFINE_TYPES(ti_mailbox_types)
