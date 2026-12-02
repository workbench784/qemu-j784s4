/*
 * ti-cpsw-peer: the interface of a board device that is a CPSW port's
 * MAC-to-MAC peer (an Ethernet switch, say), for a board to plug in by
 * its QOM type name
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A device implementing TYPE_TI_CPSW_PEER gives, once realized, the net
 * client the SoC's MAC is to take as its peer (uplink()). The J784S4 EVM
 * machine creates one for cpsw9g-switch-port=<n> (its type from
 * cpsw9g-switch-type=<type>, or the only type implementing this interface) and
 * hands its uplink to CPSW9G port n.
 */

#ifndef HW_NET_TI_CPSW_PEER_H
#define HW_NET_TI_CPSW_PEER_H

#include "qom/object.h"
#include "net/net.h"

#define TYPE_TI_CPSW_PEER "ti-cpsw-peer"

typedef struct TICpswPeerClass TICpswPeerClass;
DECLARE_CLASS_CHECKERS(TICpswPeerClass, TI_CPSW_PEER, TYPE_TI_CPSW_PEER)
#define TI_CPSW_PEER(obj) \
    INTERFACE_CHECK(TICpswPeer, (obj), TYPE_TI_CPSW_PEER)

typedef struct TICpswPeer TICpswPeer;

struct TICpswPeerClass {
    InterfaceClass parent_class;

    /* the realized device's net client facing the SoC's MAC */
    NetClientState *(*uplink)(Object *obj);
};

/* uplink() of @obj, a realized device implementing TYPE_TI_CPSW_PEER */
NetClientState *ti_cpsw_peer_uplink(Object *obj);

#endif /* HW_NET_TI_CPSW_PEER_H */
