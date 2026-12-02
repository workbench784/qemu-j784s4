/*
 * ti-cpsw-peer: the interface of a CPSW port's MAC-to-MAC peer device
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * See include/hw/net/ti-cpsw-peer.h.
 */

#include "qemu/osdep.h"
#include "hw/net/ti-cpsw-peer.h"

NetClientState *ti_cpsw_peer_uplink(Object *obj)
{
    return TI_CPSW_PEER_GET_CLASS(obj)->uplink(obj);
}

static const TypeInfo ti_cpsw_peer_info = {
    .name = TYPE_TI_CPSW_PEER,
    .parent = TYPE_INTERFACE,
    .class_size = sizeof(TICpswPeerClass),
};

static void ti_cpsw_peer_register_types(void)
{
    type_register_static(&ti_cpsw_peer_info);
}

type_init(ti_cpsw_peer_register_types)
