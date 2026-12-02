/*
 * NXP TJA1043 high-speed CAN transceiver
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * NXP TJA1043 "High-speed CAN transceiver", Product data sheet Rev. 7.0,
 * 29 September 2026 (https://www.nxp.com/docs/en/data-sheet/TJA1043.pdf),
 * section and table numbers below are that document's.
 * New code, no code taken (QEMU's m_can.c and can_core.c read for the
 * can-bus client API).
 *
 * What it is
 * ----------
 * A device between a CAN controller and the board's CAN bus: a client of
 * the board bus (link "canbus", may be unset) and of a private bus it
 * creates (child "inner-bus", tja1043_inner_bus()), on which the
 * controller sits. Frames pass from the controller to the board bus only
 * in Normal, from the board bus to the controller in Normal and
 * Listen-only; in Standby, Go-to-Sleep and Sleep nothing passes.
 * GPIO lines (qdev, named, one each): inputs "stb-n", "en", "wake",
 * outputs "err-n", "inh" (1 = high, 0 = floating in Sleep).
 *
 * What is modelled
 * ----------------
 * - The modes of Table 5 with VCC, VIO and VBAT valid (UVNOM and UVBAT
 *   stay cleared): STB_N=H EN=H Normal, STB_N=H EN=L Listen-only,
 *   STB_N=L EN=L Standby, STB_N=L EN=H Go-to-Sleep and, after th
 *   (property hold-us, default 50 = th max, virtual clock), Sleep. With
 *   the Wake flag set and STB_N=L the part is in Standby (from Sleep too);
 *   Sleep is kept with STB_N=L whatever EN does, and left by STB_N=H or a
 *   wake. A change of STB_N or EN in Go-to-Sleep stops the hold (7.2.4).
 * - INH high in every mode but Sleep (Table 5).
 * - The flags of 7.3 on ERR_N (low = shown flag set), Table 6: Pwon
 *   (shown in Listen-only entered from Standby, Go-to-Sleep or Sleep,
 *   cleared on entering Normal), Wake (shown in Standby, Go-to-Sleep and
 *   Sleep, cleared on entering Normal), Wake-up source (shown in Normal
 *   before the 4th dominant-to-recessive TXD edge, here: until the first
 *   frame is sent; cleared on leaving Normal), Bus failure (shown in Normal
 *   after that) and Local failure (shown in Listen-only entered from
 *   Normal). Power-on (reset) sets Pwon, Wake and Wake-up source (7.3.3).
 * - Remote wake (7.3.5): a frame on the board bus while in Standby,
 *   Go-to-Sleep or Sleep sets Wake, a frame-level stand-in for the
 *   dominant-recessive-dominant pattern; the frame is not delivered.
 * - Local wake (7.3.4, 7.7): an edge on WAKE whose new level stays for
 *   wake-filter-us (default 5 = twake min) sets Wake and Wake-up source,
 *   in Standby, Go-to-Sleep and Sleep (inferred: the datasheet's local
 *   wake is a low-power-mode detector). The WAKE level is also the QOM
 *   bool "wake" (qom-set drives the pin, as the input line does).
 * - The can-bus error-state hooks pass through: an injection from the
 *   board bus reaches the controller, the controller's state changes reach
 *   the board bus, in every mode.
 * - QOM read-only: "mode" (normal, listen-only, standby, go-to-sleep,
 *   sleep), "flags" (TJA1043_F_*), "err-n", "inh", "dropped-tx",
 *   "dropped-rx". Migration: the whole state and both timers.
 *
 * Not modelled (limits)
 * ---------------------
 * - Bit-level behaviour: the wake pattern's timing (twake(busdom),
 *   twake(busrec), tto(wake)bus), the loop delay, TXD and bus dominant
 *   time-outs, SPLIT. Bus failure and Local failure are never set (no
 *   faults on QEMU's can-bus); the transmitter is never switched off by
 *   them.
 * - Undervoltage (UVNOM, UVBAT, tdet(uv), trec(uv)): supplies are ideal.
 * - RXD in the low-power modes (low once Wake is set, 7.2.3): the
 *   controller sees nothing; a controller frame sent while not in Normal
 *   is dropped and counted (on hardware a bit error, RXD stays recessive;
 *   with m_can's no-ack-error=on it is an ACK error).
 * - STB_N and EN act one at a time, at once: a GPIO write that changes
 *   both passes through the mode in between (the GPIO model sends its
 *   lines in bit order), as a driver setting them one by one does; a
 *   pass through Normal clears Pwon and Wake.
 * - The 8 us ERR_N settling after a mode change: ERR_N changes at once.
 *   The datasheet gives no mode-change time; mode changes are immediate.
 */

#include "qemu/osdep.h"
#include "qemu/module.h"
#include "qapi/error.h"
#include "qapi/visitor.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "system/reset.h"
#include "hw/net/can/tja1043.h"
#include "trace.h"

static const char *const tja1043_mode_name[] = {
    [TJA1043_MODE_NORMAL] = "normal",
    [TJA1043_MODE_LISTEN_ONLY] = "listen-only",
    [TJA1043_MODE_STANDBY] = "standby",
    [TJA1043_MODE_GO_TO_SLEEP] = "go-to-sleep",
    [TJA1043_MODE_SLEEP] = "sleep",
};

CanBusState *tja1043_inner_bus(TJA1043State *s)
{
    return s->inner_bus;
}

static bool tja1043_low_power(TJA1043State *s)
{
    return s->mode >= TJA1043_MODE_STANDBY;
}

/* The flag ERR_N shows in the current mode (Table 6). */
static bool tja1043_err_flag(TJA1043State *s)
{
    switch (s->mode) {
    case TJA1043_MODE_NORMAL:
        return s->flags & (s->tx_frames ? TJA1043_F_BUS_FAIL :
                           TJA1043_F_WAKE_SRC);
    case TJA1043_MODE_LISTEN_ONLY:
        return s->flags & (s->prev_mode == TJA1043_MODE_NORMAL ?
                           TJA1043_F_LOCAL_FAIL : TJA1043_F_PWON);
    default:
        return s->flags & TJA1043_F_WAKE;
    }
}

static void tja1043_outputs(TJA1043State *s)
{
    qemu_set_irq(s->err_n, !tja1043_err_flag(s));
    qemu_set_irq(s->inh, s->mode != TJA1043_MODE_SLEEP);
}

/* The mode the pins and the Wake flag select (Table 5). */
static TJA1043Mode tja1043_next_mode(TJA1043State *s)
{
    if (s->stb_n) {
        return s->en ? TJA1043_MODE_NORMAL : TJA1043_MODE_LISTEN_ONLY;
    }
    if (s->flags & TJA1043_F_WAKE) {
        return TJA1043_MODE_STANDBY;
    }
    if (s->mode == TJA1043_MODE_SLEEP) {
        return TJA1043_MODE_SLEEP;
    }
    return s->en ? TJA1043_MODE_GO_TO_SLEEP : TJA1043_MODE_STANDBY;
}

static void tja1043_set_mode(TJA1043State *s, TJA1043Mode m)
{
    TJA1043Mode old = s->mode;

    if (m == old) {
        return;
    }
    if (old == TJA1043_MODE_NORMAL) {
        s->flags &= ~TJA1043_F_WAKE_SRC;
    }
    if (old == TJA1043_MODE_GO_TO_SLEEP) {
        timer_del(s->sleep_timer);
    }
    switch (m) {
    case TJA1043_MODE_NORMAL:
        s->flags &= ~(TJA1043_F_PWON | TJA1043_F_WAKE);
        s->tx_frames = 0;
        break;
    case TJA1043_MODE_LISTEN_ONLY:
        s->prev_mode = old;
        break;
    case TJA1043_MODE_GO_TO_SLEEP:
        timer_mod(s->sleep_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  (int64_t)s->hold_us * SCALE_US);
        break;
    default:
        break;
    }
    s->mode = m;
    trace_tja1043_mode(DEVICE(s)->canonical_path, tja1043_mode_name[old],
                       tja1043_mode_name[m], s->flags);
}

static void tja1043_update(TJA1043State *s)
{
    tja1043_set_mode(s, tja1043_next_mode(s));
    tja1043_outputs(s);
}

/* HW-VERIFY(board): a TJA1043 takes a local wake-up (an edge on WAKE held 5 us) and a remote wake-up only in Standby, Go-to-Sleep and Sleep, never in Normal or Listen-only, and any one CAN frame on the bus counts as the remote wake-up pattern; TI: not a TI part; NXP's TJA1043 data sheet Rev. 7.0 7.3.4, 7.3.5 and 7.7 describe the wake-up detection; that the WAKE pin is ignored outside the low-power modes is the model's inference, and the dominant-recessive-dominant pattern timing is replaced by a whole frame; check: measure on a TDA4VP88 board (or a TJA1043 on a bench): in Normal toggle WAKE, then set STB_N and EN low and read ERR_N: high (no Wake flag) if the model is right; in Sleep send one classic CAN frame from another node and watch INH go high */
static void tja1043_wake_event(TJA1043State *s, uint32_t flags)
{
    if (!tja1043_low_power(s)) {
        return;
    }
    trace_tja1043_wake(DEVICE(s)->canonical_path,
                       flags & TJA1043_F_WAKE_SRC ? "pin" : "bus");
    s->flags |= flags;
    tja1043_update(s);
}

static void tja1043_sleep_timer(void *opaque)
{
    TJA1043State *s = opaque;

    if (s->mode == TJA1043_MODE_GO_TO_SLEEP) {
        tja1043_set_mode(s, TJA1043_MODE_SLEEP);
        tja1043_outputs(s);
    }
}

static void tja1043_wake_timer(void *opaque)
{
    TJA1043State *s = opaque;

    if (s->wake_pin != s->wake_stable) {
        s->wake_stable = s->wake_pin;
        tja1043_wake_event(s, TJA1043_F_WAKE | TJA1043_F_WAKE_SRC);
    }
}

static void tja1043_set_wake_pin(TJA1043State *s, bool level)
{
    s->wake_pin = level;
    if (level != s->wake_stable) {
        timer_mod(s->wake_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  (int64_t)s->wake_filter_us * SCALE_US);
    } else {
        timer_del(s->wake_timer);
    }
}

static void tja1043_gpio_in(void *opaque, int n, int level)
{
    TJA1043State *s = opaque;

    (void)n;
    s->stb_n = level;
    tja1043_update(s);
}

static void tja1043_en_in(void *opaque, int n, int level)
{
    TJA1043State *s = opaque;

    s->en = level;
    tja1043_update(s);
}

static void tja1043_wake_in(void *opaque, int n, int level)
{
    tja1043_set_wake_pin(opaque, level);
}

/* ---- can-bus: the controller side ---- */

static bool tja1043_can_receive(CanBusClientState *client)
{
    return true;
}

static ssize_t tja1043_ctrl_receive(CanBusClientState *client,
                                    const struct qemu_can_frame *frames,
                                    size_t n)
{
    TJA1043State *s = container_of(client, TJA1043State, ctrl_client);
    ssize_t ret = 0;

    if (s->mode != TJA1043_MODE_NORMAL || (s->flags & TJA1043_F_LOCAL_FAIL)) {
        s->dropped_tx += n;
        trace_tja1043_drop(DEVICE(s)->canonical_path, "tx",
                           tja1043_mode_name[s->mode], n);
        return 0;
    }
    if (s->board_client.bus) {
        ret = can_bus_client_send(&s->board_client, frames, n) > 0;
    }
    /* HW-VERIFY(board): a TJA1043 shows its Wake-up source flag on ERR_N in Normal until the first frame is sent, and then shows the Bus failure flag, which is never set; TI: not a TI part; NXP's TJA1043 data sheet Rev. 7.0 Table 6 and 7.3 say the Wake-up source flag is shown before the fourth dominant-to-recessive edge on TXD, which the frame-level model replaces by the first frame; check: measure on a TDA4VP88 board: after a local wake enter Normal and scope ERR_N and TXD while the first frame is sent: ERR_N going high during the first frame (at its fourth falling-to-rising TXD edge) agrees with the model at frame level */
    if (!s->tx_frames++) {
        tja1043_outputs(s);     /* past the 4th TXD edge: Bus failure */
    }
    return ret;
}

static void tja1043_ctrl_error_changed(CanBusClientState *client,
                                       CanBusClientState *from,
                                       CanBusErrorState st, uint8_t tec,
                                       uint8_t rec)
{
    TJA1043State *s = container_of(client, TJA1043State, ctrl_client);

    can_bus_client_error_state_changed(&s->board_client, st, tec, rec);
}

static CanBusClientInfo tja1043_ctrl_info = {
    .can_receive = tja1043_can_receive,
    .receive = tja1043_ctrl_receive,
    .error_state_changed = tja1043_ctrl_error_changed,
};

/* ---- can-bus: the board side ---- */

static ssize_t tja1043_board_receive(CanBusClientState *client,
                                     const struct qemu_can_frame *frames,
                                     size_t n)
{
    TJA1043State *s = container_of(client, TJA1043State, board_client);

    if (tja1043_low_power(s)) {
        s->dropped_rx += n;
        trace_tja1043_drop(DEVICE(s)->canonical_path, "rx",
                           tja1043_mode_name[s->mode], n);
        if (!(s->flags & TJA1043_F_WAKE)) {
            tja1043_wake_event(s, TJA1043_F_WAKE);
        }
        return 0;
    }
    return can_bus_client_send(&s->ctrl_client, frames, n) > 0;
}

static void tja1043_board_set_error(CanBusClientState *client,
                                    CanBusErrorState st, uint8_t tec,
                                    uint8_t rec)
{
    TJA1043State *s = container_of(client, TJA1043State, board_client);

    can_bus_inject_error_state(&s->ctrl_client, -1, st, tec, rec);
}

static CanBusClientInfo tja1043_board_info = {
    .can_receive = tja1043_can_receive,
    .receive = tja1043_board_receive,
    .set_error_state = tja1043_board_set_error,
};

/* ---- QOM ---- */

static char *tja1043_get_mode(Object *obj, Error **errp)
{
    return g_strdup(tja1043_mode_name[TJA1043(obj)->mode]);
}

static bool tja1043_get_wake(Object *obj, Error **errp)
{
    return TJA1043(obj)->wake_pin;
}

static void tja1043_set_wake(Object *obj, bool value, Error **errp)
{
    tja1043_set_wake_pin(TJA1043(obj), value);
}

static bool tja1043_get_err_n(Object *obj, Error **errp)
{
    return !tja1043_err_flag(TJA1043(obj));
}

static bool tja1043_get_inh(Object *obj, Error **errp)
{
    return TJA1043(obj)->mode != TJA1043_MODE_SLEEP;
}

static void tja1043_reset_enter(Object *obj, ResetType type)
{
    TJA1043State *s = TJA1043(obj);

    /* power-on (7.3.3); the pin levels are the board's and stay */
    timer_del(s->sleep_timer);
    timer_del(s->wake_timer);
    s->flags = TJA1043_F_PWON | TJA1043_F_WAKE | TJA1043_F_WAKE_SRC;
    s->mode = TJA1043_MODE_STANDBY;
    s->prev_mode = TJA1043_MODE_STANDBY;
    s->tx_frames = 0;
    s->dropped_tx = 0;
    s->dropped_rx = 0;
    s->wake_stable = s->wake_pin;
}

static void tja1043_reset_exit(Object *obj, ResetType type)
{
    tja1043_update(TJA1043(obj));
}

static void tja1043_init(Object *obj)
{
    TJA1043State *s = TJA1043(obj);
    DeviceState *dev = DEVICE(obj);

    s->inner_bus = CAN_BUS(object_new(TYPE_CAN_BUS));
    object_property_add_child(obj, "inner-bus", OBJECT(s->inner_bus));
    object_unref(OBJECT(s->inner_bus));

    qdev_init_gpio_in_named(dev, tja1043_gpio_in, TJA1043_STB_N, 1);
    qdev_init_gpio_in_named(dev, tja1043_en_in, TJA1043_EN, 1);
    qdev_init_gpio_in_named(dev, tja1043_wake_in, TJA1043_WAKE, 1);
    qdev_init_gpio_out_named(dev, &s->err_n, TJA1043_ERR_N, 1);
    qdev_init_gpio_out_named(dev, &s->inh, TJA1043_INH, 1);

    s->sleep_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, tja1043_sleep_timer, s);
    s->wake_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, tja1043_wake_timer, s);

    object_property_add_str(obj, "mode", tja1043_get_mode, NULL);
    object_property_add_bool(obj, "wake", tja1043_get_wake, tja1043_set_wake);
    object_property_add_bool(obj, "err-n", tja1043_get_err_n, NULL);
    object_property_add_bool(obj, "inh", tja1043_get_inh, NULL);
    object_property_add_uint32_ptr(obj, "flags", &s->flags,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "dropped-tx", &s->dropped_tx,
                                   OBJ_PROP_FLAG_READ);
    object_property_add_uint32_ptr(obj, "dropped-rx", &s->dropped_rx,
                                   OBJ_PROP_FLAG_READ);
}

static void tja1043_finalize(Object *obj)
{
    TJA1043State *s = TJA1043(obj);

    timer_free(s->sleep_timer);
    timer_free(s->wake_timer);
}

static void tja1043_realize(DeviceState *dev, Error **errp)
{
    TJA1043State *s = TJA1043(dev);

    s->ctrl_client.info = &tja1043_ctrl_info;
    s->ctrl_client.fd_mode = true;
    if (can_bus_insert_client(s->inner_bus, &s->ctrl_client) < 0) {
        error_setg(errp, "tja1043: cannot join its inner bus");
        return;
    }
    if (s->canbus) {
        s->board_client.info = &tja1043_board_info;
        s->board_client.fd_mode = true;
        if (can_bus_insert_client(s->canbus, &s->board_client) < 0) {
            error_setg(errp, "tja1043: cannot join the board bus");
            return;
        }
    }
    /* not on a qdev bus: reset with the system */
    qemu_register_resettable(OBJECT(dev));
}

static void tja1043_unrealize(DeviceState *dev)
{
    TJA1043State *s = TJA1043(dev);

    qemu_unregister_resettable(OBJECT(dev));
    can_bus_remove_client(&s->ctrl_client);
    if (s->board_client.bus) {
        can_bus_remove_client(&s->board_client);
    }
}

static const VMStateDescription vmstate_tja1043 = {
    .name = TYPE_TJA1043,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(stb_n, TJA1043State),
        VMSTATE_BOOL(en, TJA1043State),
        VMSTATE_BOOL(wake_pin, TJA1043State),
        VMSTATE_BOOL(wake_stable, TJA1043State),
        VMSTATE_UINT32(mode, TJA1043State),
        VMSTATE_UINT32(prev_mode, TJA1043State),
        VMSTATE_UINT32(flags, TJA1043State),
        VMSTATE_UINT32(tx_frames, TJA1043State),
        VMSTATE_UINT32(dropped_tx, TJA1043State),
        VMSTATE_UINT32(dropped_rx, TJA1043State),
        VMSTATE_TIMER_PTR(sleep_timer, TJA1043State),
        VMSTATE_TIMER_PTR(wake_timer, TJA1043State),
        VMSTATE_END_OF_LIST()
    },
};

static const Property tja1043_properties[] = {
    DEFINE_PROP_LINK("canbus", TJA1043State, canbus, TYPE_CAN_BUS,
                     CanBusState *),
    DEFINE_PROP_UINT32("hold-us", TJA1043State, hold_us, 50),
    DEFINE_PROP_UINT32("wake-filter-us", TJA1043State, wake_filter_us, 5),
};

static void tja1043_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "NXP TJA1043 high-speed CAN transceiver";
    dc->realize = tja1043_realize;
    dc->unrealize = tja1043_unrealize;
    dc->vmsd = &vmstate_tja1043;
    device_class_set_props(dc, tja1043_properties);
    rc->phases.enter = tja1043_reset_enter;
    rc->phases.exit = tja1043_reset_exit;
    set_bit(DEVICE_CATEGORY_NETWORK, dc->categories);
}

static const TypeInfo tja1043_types[] = {
    {
        .name = TYPE_TJA1043,
        .parent = TYPE_DEVICE,
        .instance_size = sizeof(TJA1043State),
        .instance_init = tja1043_init,
        .instance_finalize = tja1043_finalize,
        .class_init = tja1043_class_init,
    },
};

DEFINE_TYPES(tja1043_types)
