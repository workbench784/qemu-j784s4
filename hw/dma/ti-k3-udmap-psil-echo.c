/*
 * TI K3 PSI-L echo endpoint: a test double of a packet peripheral
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Not a TI device. A minimal PSI-L endpoint (include/hw/dma/ti-k3-psil.h)
 * that qtests add with -device to give a UDMAP's packet paths a peer, as
 * the CPSW model does on the real machine: every packet a tchan sends to
 * one of its destination threads tx-thread .. tx-thread + tx-count - 1 is
 * sent back unchanged from its source thread rx-thread, with the source
 * tag set to 1 + the destination thread's index (like the CPSW's port
 * number) and the flow id set to "rx-flow". When the UDMAP has no free
 * descriptor (TI_K3_PSIL_NO_DESC) the packet is refused, and taken again
 * after the UDMAP's space callback (it kicks its threads). An RX teardown
 * request is answered at once with a teardown packet. A packet sent to
 * destination thread "drop-tx-thread" (0: none) goes back with the PSI-L
 * drop signal set, as a peripheral that drops a packet it has started
 * (TRM 10.2.3.2.4.1). With "tdown-ack-ns" set, a Tx teardown packet is
 * answered that many virtual ns later with the PSI-L teardown completion
 * message a tchan with TX_TDTYPE 1 waits for. Example:
 *   -device ti-k3-psil-echo,udmap=/machine/soc/main-udmap,tx-thread=0xca80,
 *           tx-count=8,rx-thread=0x4a80
 * Its default threads (TX 0xca80-0xca87, RX 0x4a80) are ones TI's
 * 11.02.18 k3-psil-j784s4.c leaves unassigned and no model registers on
 * j784s4-evm; the CPSW model has main CPSW1's and CPSW9G's (0xc640-0xc647,
 * 0x4640; 0xca00-0xca07, 0x4a00), the SA2UL model main SA2UL's
 * (0xca40-0xca47, 0x4a40-0x4a4f).
 * It keeps no guest-visible state and is not migratable (its vmstate is
 * marked unmigratable). Test-only: realize fails unless the qtest
 * accelerator is in use.
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "hw/core/qdev-properties.h"
#include "hw/dma/ti-k3-udmap.h"
#include "migration/vmstate.h"
#include "system/qtest.h"
#include "trace.h"

#define TYPE_TI_K3_PSIL_ECHO "ti-k3-psil-echo"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3PsilEchoState, TI_K3_PSIL_ECHO)

struct TIK3PsilEchoState {
    DeviceState parent_obj;

    TIK3UdmapState *udmap;
    uint32_t tx_thread;
    uint32_t tx_count;
    uint32_t rx_thread;
    uint32_t rx_flow;
    uint32_t drop_tx_thread;
    /* 0: none; else a Tx teardown's completion message this much later */
    uint64_t tdown_ack_ns;
    QEMUTimer *tdown_timer;
    uint32_t tdown_thread;
};

static bool echo_receive(void *opaque, uint32_t thread,
                         const TIK3PsilPacket *pkt)
{
    TIK3PsilEchoState *s = opaque;
    TIK3PsilPacket rx;
    TIK3PsilStatus st;

    if (pkt->teardown) {
        trace_ti_k3_psil_echo("tx teardown", thread, 0);
        if (s->tdown_ack_ns) {
            s->tdown_thread = thread;
            timer_mod(s->tdown_timer,
                      qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                      s->tdown_ack_ns);
        }
        return true;
    }
    rx = *pkt;
    rx.src_tag = thread - s->tx_thread + 1;
    rx.flow_id = s->rx_flow;
    rx.drop = s->drop_tx_thread && thread == s->drop_tx_thread;
    if (ti_k3_udmap_psil_peer_mode(s->udmap, s->rx_thread) == 1) {
        /*
         * A TR-mode rchan on the Rx thread takes the data as a stream
         * (third-party channel, TRM 10.2.3.2.5); a packet partly taken
         * when the rchan runs out of descriptors is not resumed (the
         * device sends whole packets only; tests give enough).
         */
        uint32_t taken = 0;

        st = ti_k3_udmap_psil_send_tr_drop(s->udmap, s->rx_thread,
                                           rx.data, rx.len, &taken,
                                           rx.tr_mode ? rx.eop : true,
                                           false, rx.drop);
        trace_ti_k3_psil_echo("echo tr", thread, st);
        return st != TI_K3_PSIL_NO_DESC || taken;
    }
    st = ti_k3_udmap_psil_send(s->udmap, s->rx_thread, &rx);
    trace_ti_k3_psil_echo("echo", thread, st);
    return st != TI_K3_PSIL_NO_DESC;
}

static void echo_tdown_msg(void *opaque)
{
    TIK3PsilEchoState *s = opaque;

    trace_ti_k3_psil_echo("tx teardown done", s->tdown_thread, 0);
    ti_k3_udmap_psil_tdown_done(s->udmap, s->tdown_thread);
}

static bool echo_tdown_ack(void *opaque, uint32_t thread)
{
    return ((TIK3PsilEchoState *)opaque)->tdown_ack_ns != 0;
}

static void echo_teardown(void *opaque, uint32_t thread)
{
    TIK3PsilEchoState *s = opaque;
    TIK3PsilPacket td = { .teardown = true };

    trace_ti_k3_psil_echo("rx teardown", thread, 0);
    ti_k3_udmap_psil_send(s->udmap, thread, &td);
}

static void echo_space(void *opaque, uint32_t thread)
{
    TIK3PsilEchoState *s = opaque;

    trace_ti_k3_psil_echo("space", thread, 0);
    for (uint32_t i = 0; i < s->tx_count; i++) {
        ti_k3_udmap_psil_kick(s->udmap, s->tx_thread + i);
    }
}

static void echo_pair(void *opaque, uint32_t thread, bool paired,
                      uint32_t peer)
{
    trace_ti_k3_psil_echo(paired ? "paired" : "unpaired", thread, peer);
}

static const TIK3PsilEndpointOps echo_ops = {
    .receive = echo_receive,
    .teardown = echo_teardown,
    .space = echo_space,
    .pair = echo_pair,
    .tdown_ack = echo_tdown_ack,
};

static void ti_k3_psil_echo_realize(DeviceState *dev, Error **errp)
{
    TIK3PsilEchoState *s = TI_K3_PSIL_ECHO(dev);

    if (!qtest_enabled()) {
        error_setg(errp, "ti-k3-psil-echo is a test device, only for the "
                   "qtest accelerator (-accel qtest)");
        return;
    }
    if (!s->udmap) {
        error_setg(errp, "ti-k3-psil-echo: property 'udmap' not set");
        return;
    }
    if (!(s->tx_thread & TI_K3_PSIL_DST_THREAD) ||
        (s->rx_thread & TI_K3_PSIL_DST_THREAD)) {
        error_setg(errp, "ti-k3-psil-echo: tx-thread must be a destination "
                   "thread (bit 15 set), rx-thread a source thread");
        return;
    }
    s->tdown_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, echo_tdown_msg, s);
    if (!ti_k3_udmap_psil_register(s->udmap, s->tx_thread, s->tx_count,
                                   &echo_ops, s) ||
        !ti_k3_udmap_psil_register(s->udmap, s->rx_thread, 1, &echo_ops,
                                   s)) {
        error_setg(errp, "ti-k3-psil-echo: threads 0x%04x+%u or 0x%04x "
                   "refused by the UDMAP", s->tx_thread, s->tx_count,
                   s->rx_thread);
        return;
    }
}

static const Property ti_k3_psil_echo_props[] = {
    DEFINE_PROP_LINK("udmap", TIK3PsilEchoState, udmap, TYPE_TI_K3_UDMAP,
                     TIK3UdmapState *),
    DEFINE_PROP_UINT32("tx-thread", TIK3PsilEchoState, tx_thread, 0xca80),
    DEFINE_PROP_UINT32("tx-count", TIK3PsilEchoState, tx_count, 8),
    DEFINE_PROP_UINT32("rx-thread", TIK3PsilEchoState, rx_thread, 0x4a80),
    DEFINE_PROP_UINT32("rx-flow", TIK3PsilEchoState, rx_flow,
                       TI_K3_PSIL_FLOW_NONE),
    DEFINE_PROP_UINT32("drop-tx-thread", TIK3PsilEchoState, drop_tx_thread,
                       0),
    DEFINE_PROP_UINT64("tdown-ack-ns", TIK3PsilEchoState, tdown_ack_ns, 0),
};

/*
 * A test device, never in a machine by default: it holds a packet only
 * for the length of a call, but it is not worth a stream format.
 */
static const VMStateDescription vmstate_ti_k3_psil_echo = {
    .name = TYPE_TI_K3_PSIL_ECHO,
    .unmigratable = 1,
};

static void ti_k3_psil_echo_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);

    dc->realize = ti_k3_psil_echo_realize;
    dc->user_creatable = true;
    dc->desc = "PSI-L echo endpoint (test device)";
    device_class_set_props(dc, ti_k3_psil_echo_props);
    dc->vmsd = &vmstate_ti_k3_psil_echo;
}

/*
 * A test-only device, not hardware: user-creatable because the qtests add
 * it with -device, but it refuses to realize unless the qtest accelerator
 * is in use (qtest_enabled()), so a production run cannot add it.
 */
static const TypeInfo ti_k3_psil_echo_info = {
    .name = TYPE_TI_K3_PSIL_ECHO,
    .parent = TYPE_DEVICE,
    .instance_size = sizeof(TIK3PsilEchoState),
    .class_init = ti_k3_psil_echo_class_init,
};

static void ti_k3_psil_echo_register_types(void)
{
    type_register_static(&ti_k3_psil_echo_info);
}

type_init(ti_k3_psil_echo_register_types)
