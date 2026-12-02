/*
 * NXP TJA1043 high-speed CAN transceiver
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * See hw/net/can/tja1043.c for provenance, what is modelled and limits.
 */

#ifndef HW_NET_CAN_TJA1043_H
#define HW_NET_CAN_TJA1043_H

#include "hw/core/qdev.h"
#include "hw/core/irq.h"
#include "net/can_emu.h"
#include "qemu/timer.h"
#include "qom/object.h"

#define TYPE_TJA1043 "tja1043"
OBJECT_DECLARE_SIMPLE_TYPE(TJA1043State, TJA1043)

/* qdev GPIO lines, one each (qdev_get_gpio_in_named(dev, name, 0)) */
#define TJA1043_STB_N   "stb-n"     /* in, active low */
#define TJA1043_EN      "en"        /* in */
#define TJA1043_WAKE    "wake"      /* in, the WAKE pin */
#define TJA1043_ERR_N   "err-n"     /* out, active low */
#define TJA1043_INH     "inh"       /* out, 1 = high, 0 = floating */

typedef enum TJA1043Mode {
    TJA1043_MODE_NORMAL = 0,
    TJA1043_MODE_LISTEN_ONLY = 1,
    TJA1043_MODE_STANDBY = 2,
    TJA1043_MODE_GO_TO_SLEEP = 3,
    TJA1043_MODE_SLEEP = 4,
} TJA1043Mode;

/* flags (datasheet 7.3), bits of TJA1043State.flags and of "flags" */
#define TJA1043_F_PWON          (1u << 0)
#define TJA1043_F_WAKE          (1u << 1)
#define TJA1043_F_WAKE_SRC      (1u << 2)   /* the wake came from WAKE */
#define TJA1043_F_BUS_FAIL      (1u << 3)   /* never set by the model */
#define TJA1043_F_LOCAL_FAIL    (1u << 4)   /* never set by the model */

struct TJA1043State {
    DeviceState parent_obj;

    /* board side: the CAN bus (link "canbus"), may be NULL */
    CanBusState *canbus;
    CanBusClientState board_client;
    /* controller side: the private bus the MCAN sits on ("inner-bus") */
    CanBusState *inner_bus;
    CanBusClientState ctrl_client;

    qemu_irq err_n;
    qemu_irq inh;
    QEMUTimer *sleep_timer;     /* Go-to-Sleep -> Sleep after hold-us */
    QEMUTimer *wake_timer;      /* WAKE pin filter, wake-filter-us */

    /* state, migrated */
    bool stb_n;
    bool en;
    bool wake_pin;
    bool wake_stable;           /* last WAKE level held for twake */
    uint32_t mode;              /* TJA1043Mode */
    uint32_t prev_mode;         /* the mode Listen-only was entered from */
    uint32_t flags;
    uint32_t tx_frames;         /* frames sent in Normal since entering it */
    uint32_t dropped_tx;        /* controller frames not sent (counter) */
    uint32_t dropped_rx;        /* bus frames not delivered (counter) */

    /* properties */
    uint32_t hold_us;           /* th, default 50 */
    uint32_t wake_filter_us;    /* twake, default 5 */
};

/* The controller-side bus, for the MCAN's "canbus" link. */
CanBusState *tja1043_inner_bus(TJA1043State *s);

#endif /* HW_NET_CAN_TJA1043_H */
