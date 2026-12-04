/*
 * CAN common CAN bus emulation support
 *
 * Copyright (c) 2013-2014 Jin Yang
 * Copyright (c) 2014-2018 Pavel Pisa
 *
 * Initial development supported by Google GSoC 2013 from RTEMS project slot
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "qemu/osdep.h"
#include "chardev/char.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "qemu/sockets.h"
#include "qapi/error.h"
#include "net/can_emu.h"
#include "qom/object_interfaces.h"

/* CAN DLC to real data length conversion helpers */

static const uint8_t dlc2len[] = {
    0, 1, 2, 3, 4, 5, 6, 7,
    8, 12, 16, 20, 24, 32, 48, 64
};

/* get data length from can_dlc with sanitized can_dlc */
uint8_t can_dlc2len(uint8_t can_dlc)
{
    return dlc2len[can_dlc & 0x0F];
}

static const uint8_t len2dlc[] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8,                              /* 0 - 8 */
    9, 9, 9, 9,                                             /* 9 - 12 */
    10, 10, 10, 10,                                         /* 13 - 16 */
    11, 11, 11, 11,                                         /* 17 - 20 */
    12, 12, 12, 12,                                         /* 21 - 24 */
    13, 13, 13, 13, 13, 13, 13, 13,                         /* 25 - 32 */
    14, 14, 14, 14, 14, 14, 14, 14,                         /* 33 - 40 */
    14, 14, 14, 14, 14, 14, 14, 14,                         /* 41 - 48 */
    15, 15, 15, 15, 15, 15, 15, 15,                         /* 49 - 56 */
    15, 15, 15, 15, 15, 15, 15, 15                          /* 57 - 64 */
};

/* map the sanitized data length to an appropriate data length code */
uint8_t can_len2dlc(uint8_t len)
{
    if (unlikely(len > 64)) {
        return 0xF;
    }

    return len2dlc[len];
}

struct CanBusState {
    Object object;

    QTAILQ_HEAD(, CanBusClientState) clients;
    CanBusClientState *sender;
    int64_t send_vtime;
};

static void can_bus_instance_init(Object *object)
{
    CanBusState *bus = (CanBusState *)object;

    QTAILQ_INIT(&bus->clients);
}

int can_bus_insert_client(CanBusState *bus, CanBusClientState *client)
{
    client->bus = bus;
    QTAILQ_INSERT_TAIL(&bus->clients, client, next);
    return 0;
}

int can_bus_remove_client(CanBusClientState *client)
{
    CanBusState *bus = client->bus;
    if (bus == NULL) {
        return 0;
    }

    QTAILQ_REMOVE(&bus->clients, client, next);
    client->bus = NULL;
    return 1;
}

ssize_t can_bus_client_send(CanBusClientState *client,
             const struct qemu_can_frame *frames, size_t frames_cnt)
{
    int ret = 0;
    CanBusState *bus = client->bus;
    CanBusClientState *peer;
    if (bus == NULL) {
        return -1;
    }

    CanBusClientState *prev_sender = bus->sender;
    int64_t prev_vtime = bus->send_vtime;

    bus->sender = client;
    bus->send_vtime = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    /* an error frame from any node destroys the frame for all of them */
    QTAILQ_FOREACH(peer, &bus->clients, next) {
        if (peer != client && peer->info->destroys_frame) {
            for (size_t i = 0; i < frames_cnt; i++) {
                if (peer->info->destroys_frame(peer, &frames[i])) {
                    ret = CAN_BUS_SEND_ERROR_FRAME;
                }
            }
        }
    }
    if (ret == CAN_BUS_SEND_ERROR_FRAME) {
        bus->sender = prev_sender;
        bus->send_vtime = prev_vtime;
        return ret;
    }
    QTAILQ_FOREACH(peer, &bus->clients, next) {
        if (peer->info->can_receive(peer)) {
            if (peer == client) {
                /* No loopback support for now */
                continue;
            }
            if (peer->info->receive(peer, frames, frames_cnt) > 0) {
                ret = 1;
            }
        }
    }
    bus->sender = prev_sender;
    bus->send_vtime = prev_vtime;

    return ret;
}

bool can_bus_held_dominant(CanBusClientState *client)
{
    CanBusClientState *peer;

    if (client->bus == NULL) {
        return false;
    }
    QTAILQ_FOREACH(peer, &client->bus->clients, next) {
        if (peer != client && peer->drives_dominant) {
            return true;
        }
    }
    return false;
}

void can_bus_client_set_dominant(CanBusClientState *client, bool dominant)
{
    CanBusClientState *peer, *nxt;

    if (client->drives_dominant == dominant) {
        return;
    }
    client->drives_dominant = dominant;
    if (client->bus == NULL) {
        return;
    }
    QTAILQ_FOREACH_SAFE(peer, &client->bus->clients, next, nxt) {
        /* each peer's level: the wired-AND of everybody else's pins */
        if (peer != client && peer->info->bus_dominant &&
            (dominant || !can_bus_held_dominant(peer))) {
            peer->info->bus_dominant(peer, dominant);
        }
    }
}

bool can_bus_frame_held(CanBusClientState *client,
                        const struct qemu_can_frame *frames,
                        size_t frames_cnt)
{
    CanBusClientState *peer;
    bool full = false;

    if (client->bus == NULL) {
        return false;
    }
    QTAILQ_FOREACH(peer, &client->bus->clients, next) {
        if (peer == client || !peer->info->rx_room ||
            !peer->info->can_receive(peer)) {
            continue;
        }
        for (size_t i = 0; i < frames_cnt; i++) {
            switch (peer->info->rx_room(peer, &frames[i])) {
            case CAN_BUS_RX_ROOM:
                return false;
            case CAN_BUS_RX_FULL:
                full = true;
                break;
            default:
                break;
            }
        }
    }
    return full;
}

void can_bus_client_rx_room_freed(CanBusClientState *client)
{
    CanBusClientState *peer;

    if (client->bus == NULL) {
        return;
    }
    QTAILQ_FOREACH(peer, &client->bus->clients, next) {
        if (peer != client && peer->info->rx_room_freed) {
            peer->info->rx_room_freed(peer, client);
        }
    }
}

int can_bus_client_index(CanBusClientState *client)
{
    CanBusClientState *peer;
    int i = 0;

    if (client->bus == NULL) {
        return -1;
    }
    QTAILQ_FOREACH(peer, &client->bus->clients, next) {
        if (peer == client) {
            return i;
        }
        i++;
    }
    return -1;
}

CanBusClientState *can_bus_current_sender(CanBusState *bus)
{
    return bus->sender;
}

int64_t can_bus_current_send_vtime(CanBusState *bus)
{
    return bus->send_vtime;
}

bool can_bus_arbitration_lost(CanBusClientState *client, uint64_t key,
                              int64_t now)
{
    CanBusState *bus = client->bus;
    CanBusClientState *peer;
    uint64_t k;

    if (!bus) {
        return false;
    }
    QTAILQ_FOREACH(peer, &bus->clients, next) {
        if (peer != client && !peer->link_down && peer->info->arb_ready &&
            peer->info->arb_ready(peer, now, &k) && k < key) {
            return true;
        }
    }
    return false;
}

CanBusClientState *can_bus_arbitration_tie(CanBusClientState *client,
                                           uint64_t key, int64_t now)
{
    CanBusState *bus = client->bus;
    CanBusClientState *peer;
    uint64_t k;

    if (!bus) {
        return NULL;
    }
    QTAILQ_FOREACH(peer, &bus->clients, next) {
        if (peer != client && !peer->link_down && peer->info->arb_ready &&
            peer->info->tie_frame && peer->info->tie_result &&
            peer->info->arb_ready(peer, now, &k) && k == key) {
            return peer;
        }
    }
    return NULL;
}

int can_bus_arbitration_ties(CanBusClientState *client, uint64_t key,
                             int64_t now, CanBusClientState **peers, int max)
{
    CanBusState *bus = client->bus;
    CanBusClientState *peer;
    uint64_t k;
    int n = 0;

    if (!bus) {
        return 0;
    }
    QTAILQ_FOREACH(peer, &bus->clients, next) {
        if (n < max && peer != client && !peer->link_down &&
            peer->info->arb_ready && peer->info->tie_frame &&
            peer->info->tie_result &&
            peer->info->arb_ready(peer, now, &k) && k == key) {
            peers[n++] = peer;
        }
    }
    return n;
}

int can_bus_inject_error_state(CanBusClientState *from, int target,
                               CanBusErrorState st, uint8_t tec,
                               uint8_t rec)
{
    CanBusClientState *peer, *nxt;
    int i = 0, n = 0;

    if (from->bus == NULL) {
        return 0;
    }
    QTAILQ_FOREACH_SAFE(peer, &from->bus->clients, next, nxt) {
        if (peer != from && (target < 0 || target == i) &&
            peer->info->set_error_state) {
            peer->info->set_error_state(peer, st, tec, rec);
            n++;
        }
        i++;
    }
    return n;
}

void can_bus_client_error_state_changed(CanBusClientState *client,
                                        CanBusErrorState st, uint8_t tec,
                                        uint8_t rec)
{
    CanBusClientState *peer;

    if (client->bus == NULL) {
        return;
    }
    QTAILQ_FOREACH(peer, &client->bus->clients, next) {
        if (peer != client && peer->info->error_state_changed) {
            peer->info->error_state_changed(peer, client, st, tec, rec);
        }
    }
}

int can_bus_filter_match(struct qemu_can_filter *filter, qemu_canid_t can_id)
{
    int m;
    if (((can_id | filter->can_mask) & QEMU_CAN_ERR_FLAG)) {
        return (filter->can_mask & QEMU_CAN_ERR_FLAG) != 0;
    }
    m = (can_id & filter->can_mask) == (filter->can_id & filter->can_mask);
    return filter->can_id & QEMU_CAN_INV_FILTER ? !m : m;
}

int can_bus_client_set_filters(CanBusClientState *client,
             const struct qemu_can_filter *filters, size_t filters_cnt)
{
    return 0;
}


static bool can_bus_prepare_delete(UserCreatable *uc, Error **errp)
{
    error_setg(errp, "Deleting CAN bus device '%s' is not supported",
               object_get_canonical_path_component(OBJECT(uc)));
    return false;
}

static void can_bus_class_init(ObjectClass *klass,
                               const void *class_data G_GNUC_UNUSED)
{
    UserCreatableClass *uc_klass = USER_CREATABLE_CLASS(klass);

    uc_klass->prepare_delete = can_bus_prepare_delete;
}

static const TypeInfo can_bus_info = {
    .parent = TYPE_OBJECT,
    .name = TYPE_CAN_BUS,
    .instance_size = sizeof(CanBusState),
    .instance_init = can_bus_instance_init,
    .class_init = can_bus_class_init,
    .interfaces = (const InterfaceInfo[]) {
        { TYPE_USER_CREATABLE },
        { }
    }
};

static void can_bus_register_types(void)
{
    type_register_static(&can_bus_info);
}

type_init(can_bus_register_types);
