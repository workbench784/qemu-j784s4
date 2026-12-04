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

#ifndef NET_CAN_EMU_H
#define NET_CAN_EMU_H

#include "qemu/queue.h"
#include "qom/object.h"

/* NOTE: the following two structures is copied from <linux/can.h>. */

/*
 * Controller Area Network Identifier structure
 *
 * bit 0-28    : CAN identifier (11/29 bit)
 * bit 29      : error frame flag (0 = data frame, 1 = error frame)
 * bit 30      : remote transmission request flag (1 = rtr frame)
 * bit 31      : frame format flag (0 = standard 11 bit, 1 = extended 29 bit)
 */
typedef uint32_t qemu_canid_t;

typedef struct qemu_can_frame {
    qemu_canid_t    can_id;  /* 32 bit CAN_ID + EFF/RTR/ERR flags */
    uint8_t         can_dlc; /* data length code: 0 .. 8 */
    uint8_t         flags;
    uint8_t         data[64] QEMU_ALIGNED(8);
} qemu_can_frame;

/* Keep defines for QEMU separate from Linux ones for now */

#define QEMU_CAN_EFF_FLAG 0x80000000U /* EFF/SFF is set in the MSB */
#define QEMU_CAN_RTR_FLAG 0x40000000U /* remote transmission request */
#define QEMU_CAN_ERR_FLAG 0x20000000U /* error message frame */

#define QEMU_CAN_SFF_MASK 0x000007FFU /* standard frame format (SFF) */
#define QEMU_CAN_EFF_MASK 0x1FFFFFFFU /* extended frame format (EFF) */

#define QEMU_CAN_FRMF_BRS     0x01 /* bit rate switch (2nd bitrate for data) */
#define QEMU_CAN_FRMF_ESI     0x02 /* error state ind. of transmitting node */
#define QEMU_CAN_FRMF_TYPE_FD 0x10 /* internal bit ind. of CAN FD frame */
/*
 * A classic frame's DLC 9-15 (8 data bytes on the wire, ISO 11898-1): the
 * DLC as sent minus 8 in bits 7:5, can_dlc being 8; 0: the DLC is can_dlc.
 * What Linux's struct can_frame carries in len8_dlc. Clients that don't
 * know it see an 8-byte frame.
 */
#define QEMU_CAN_FRMF_LEN8_DLC_SHIFT 5
#define QEMU_CAN_FRMF_LEN8_DLC_MASK  0xe0

/**
 * struct qemu_can_filter - CAN ID based filter in can_register().
 * @can_id:   relevant bits of CAN ID which are not masked out.
 * @can_mask: CAN mask (see description)
 *
 * Description:
 * A filter matches, when
 *
 *          <received_can_id> & mask == can_id & mask
 *
 * The filter can be inverted (QEMU_CAN_INV_FILTER bit set in can_id) or it can
 * filter for error message frames (QEMU_CAN_ERR_FLAG bit set in mask).
 */
typedef struct qemu_can_filter {
    qemu_canid_t    can_id;
    qemu_canid_t    can_mask;
} qemu_can_filter;

/* QEMU_CAN_INV_FILTER can be set in qemu_can_filter.can_id */
#define QEMU_CAN_INV_FILTER 0x20000000U

typedef struct CanBusClientState CanBusClientState;

#define TYPE_CAN_BUS "can-bus"
OBJECT_DECLARE_SIMPLE_TYPE(CanBusState, CAN_BUS)

/*
 * Fault confinement state of a controller (ISO 11898-1), for error
 * injection from a host bridge and state change notices back to it.
 * QEMU's can-bus has no bit-level errors: a controller enters these
 * states only by injection or by its own model (an ACK error, say).
 */
typedef enum CanBusErrorState {
    CAN_BUS_ERR_ACTIVE = 0,
    CAN_BUS_ERR_WARNING = 1,
    CAN_BUS_ERR_PASSIVE = 2,
    CAN_BUS_ERR_BUS_OFF = 3,
} CanBusErrorState;

typedef enum CanBusRxRoom {
    CAN_BUS_RX_NONE = 0,
    CAN_BUS_RX_ROOM = 1,
    CAN_BUS_RX_FULL = 2,
} CanBusRxRoom;

typedef struct CanBusClientInfo {
    bool (*can_receive)(CanBusClientState *);
    ssize_t (*receive)(CanBusClientState *,
        const struct qemu_can_frame *frames, size_t frames_cnt);
    /* optional: put the controller in an error state (injection) */
    void (*set_error_state)(CanBusClientState *, CanBusErrorState st,
                            uint8_t tec, uint8_t rec);
    /*
     * optional: would this node destroy the frame with an error frame (a
     * classic CAN controller seeing an FD frame, say)? Asked of every other
     * client before a frame is delivered; a node that answers true does
     * its own error accounting, and then nobody receives the frame.
     */
    bool (*destroys_frame)(CanBusClientState *,
                           const struct qemu_can_frame *frame);
    /* optional: another client holds the bus dominant, or lets it go */
    void (*bus_dominant)(CanBusClientState *, bool held);
    /*
     * optional, QEMU-only back-pressure (no CAN bus has it): would this
     * node store the frame now (ROOM), would it take it but has no room
     * (FULL: its FIFO or buffer is full), or neither (NONE: it doesn't
     * listen, its filters reject the frame, or it never holds the bus)?
     * Asked of every other client by can_bus_frame_held(); a client
     * without it never holds a frame. No side effects.
     */
    CanBusRxRoom (*rx_room)(CanBusClientState *,
                            const struct qemu_can_frame *frame);
    /* optional: another client made room (can_bus_client_rx_room_freed) */
    void (*rx_room_freed)(CanBusClientState *, CanBusClientState *from);
    /* optional: another client's error state changed */
    void (*error_state_changed)(CanBusClientState *,
                                CanBusClientState *from,
                                CanBusErrorState st, uint8_t tec,
                                uint8_t rec);
    /*
     * optional: bus arbitration. Is this node about to start a frame at
     * virtual time now (bus idle, a request pending)? Then *key is its
     * arbitration field in bus order, dominant 0, lower wins (ISO
     * 11898-1: base ID << 20, RTR or SRR << 19, IDE << 18, extension << 1,
     * the extended RTR), and the node makes sure it runs its
     * transmitter at now.
     */
    bool (*arb_ready)(CanBusClientState *, int64_t now, uint64_t *key);
    /*
     * optional: two nodes with the same arbitration field start a frame
     * together (can_bus_arbitration_tie()). tie_frame: the frame this node
     * sends and whether it is error passive; until its tie_result it does
     * not take the other node's frame as received. tie_result: what came
     * of its frame, a CAN_BUS_TIE_* value.
     */
    bool (*tie_frame)(CanBusClientState *, qemu_can_frame *f, bool *passive);
    void (*tie_result)(CanBusClientState *, int result);
} CanBusClientInfo;

/* CanBusClientInfo.tie_result */
#define CAN_BUS_TIE_SEND    (-1)    /* the other node stopped: send alone */
#define CAN_BUS_TIE_SENT    0       /* sent together, the same frame */
#define CAN_BUS_TIE_NOACK   3       /* sent together, not acknowledged */
#define CAN_BUS_TIE_BIT1    4       /* bit error at a differing bit */
/* bit error; the frame the others now send is not taken as received */
#define CAN_BUS_TIE_BIT1_RX 5
/* the others with the same frame start again, as if not tied */
#define CAN_BUS_TIE_AGAIN   6

struct CanBusClientState {
    CanBusClientInfo *info;
    CanBusState *bus;
    int link_down;
    QTAILQ_ENTRY(CanBusClientState) next;
    CanBusClientState *peer;
    char *model;
    char *name;
    void (*destructor)(CanBusClientState *);
    bool fd_mode;
    bool drives_dominant;   /* can_bus_client_set_dominant() */
};

/* can_bus_client_send(): the frame was destroyed by a node's error frame */
#define CAN_BUS_SEND_ERROR_FRAME (-2)

int can_bus_filter_match(struct qemu_can_filter *filter, qemu_canid_t can_id);

int can_bus_insert_client(CanBusState *bus, CanBusClientState *client);

int can_bus_remove_client(CanBusClientState *client);

/*
 * A client drives its TX pin dominant for good (a test mode), or stops:
 * the other clients are told (bus_dominant) when the bus level changes.
 */
void can_bus_client_set_dominant(CanBusClientState *client, bool dominant);
/* Does another client hold the bus dominant? */
bool can_bus_held_dominant(CanBusClientState *client);
/*
 * QEMU-only back-pressure: should the client hold its frames back (keep
 * them pending, to try again later) because at least one other client
 * would take them but has no room, and no other client would store them
 * now? Clients without rx_room (host bridges, other controllers) count
 * for neither. Delivery itself stays can_bus_client_send(): nothing here
 * refuses a frame, so a sender that doesn't ask (a host bridge) is never
 * held, and a held sender waits only for a guest to make room.
 */
bool can_bus_frame_held(CanBusClientState *client,
                        const struct qemu_can_frame *frames,
                        size_t frames_cnt);
/* A client made room (read its FIFO, freed a buffer, changed mode). */
void can_bus_client_rx_room_freed(CanBusClientState *client);

ssize_t can_bus_client_send(CanBusClientState *,
                            const struct qemu_can_frame *frames,
                            size_t frames_cnt);

/* Position of a client on its bus (0 = first inserted), -1 if none. */
int can_bus_client_index(CanBusClientState *client);
/* The client whose frames are being delivered right now, or NULL. */
CanBusClientState *can_bus_current_sender(CanBusState *bus);
/*
 * QEMU_CLOCK_VIRTUAL when the frames being delivered went on the bus:
 * one stamp for every receiver (the virtual clock moves on while they
 * run when it follows the host clock).
 */
int64_t can_bus_current_send_vtime(CanBusState *bus);

/*
 * Does another node on client's bus, ready to start a frame at now, have an
 * arbitration field lower than key? (CanBusClientInfo.arb_ready)
 */
bool can_bus_arbitration_lost(CanBusClientState *client, uint64_t key,
                              int64_t now);
/*
 * Another node on client's bus, ready to start a frame at now with the same
 * arbitration field key and the tie callbacks, or NULL.
 */
CanBusClientState *can_bus_arbitration_tie(CanBusClientState *client,
                                           uint64_t key, int64_t now);
/*
 * Every other node on client's bus ready to start a frame at now with the
 * same arbitration field key and the tie callbacks, at most max of them
 * into peers; returns their number.
 */
int can_bus_arbitration_ties(CanBusClientState *client, uint64_t key,
                             int64_t now, CanBusClientState **peers, int max);
/*
 * Put the client at index target (-1: every client but from) that has
 * set_error_state in state st; returns the number of clients reached.
 */
int can_bus_inject_error_state(CanBusClientState *from, int target,
                               CanBusErrorState st, uint8_t tec,
                               uint8_t rec);
/* A controller tells the other clients that its error state changed. */
void can_bus_client_error_state_changed(CanBusClientState *client,
                                        CanBusErrorState st, uint8_t tec,
                                        uint8_t rec);

int can_bus_client_set_filters(CanBusClientState *,
                               const struct qemu_can_filter *filters,
                               size_t filters_cnt);

uint8_t can_dlc2len(uint8_t can_dlc);

uint8_t can_len2dlc(uint8_t len);

#endif
