/*
 * Generic board fan: a supply switched by a GPIO, a tachometer output
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * No part is named: a board fan whose supply a SoC GPIO switches and whose
 * tachometer a SoC GPIO reads. No datasheet: the behaviour is that of the
 * common 3- and 4-pin PC-style brushless DC fan, whose open-collector
 * tachometer ("sense") output gives 2 pulses per revolution (Intel "4-Wire
 * Pulse Width Modulation (PWM) Controlled Fans" specification, Rev. 1.3,
 * September 2005, section 2.1.3 "Tachometer output signal": two pulses per
 * revolution, open collector, pulled up on the motherboard). New code;
 * QEMU's led.c and tja1043.c read for the GPIO/QOM/reset structure.
 * QEMU has no fan device to reuse: the only tachometer code in hw/
 * (npcm7xx_mft.c, aspeed_pwm.c) is the SoC side that measures a fan,
 * with the fan's rpm as a property of the measuring block.
 *
 * What is modelled
 * ----------------
 * - GPIO in "power" (1 line): 1 = the fan's supply is on (active high).
 * - GPIO out "tach" (1 line): while powered with rpm > 0 the line
 *   toggles every 30e9 / (rpm * pulses-per-rev) ns of the virtual clock,
 *   i.e. pulses-per-rev full low/high pulses per revolution, 50 % duty.
 *   The edge times are counted from the start of the run (power on, an
 *   rpm change, reset exit), so they do not drift. Stopped (no power or
 *   rpm 0) the line is high: the open collector is off and the board's
 *   pull-up holds it. Each run starts high; its first edge is falling.
 * - Spin-up and spin-down are immediate: the full rpm at power on, none
 *   at power off, a new rpm at once (a real fan takes seconds).
 * - QOM: "rpm" (uint32, read/write at any time, also -device rpm=N,
 *   0..1000000, default 0), "pulses-per-rev" (uint32 1..16, default 2,
 *   before realize only), "powered" (bool, read-only: the supply level),
 *   "tach" (bool, read-only: the tach level).
 * - Reset (with the system; the device is on no qdev bus): the run
 *   restarts at reset exit (the tach high, edges counted afresh). The
 *   power input keeps its level (it is the wire's: the GPIO that drives
 *   it sends a change of its own at its reset), and rpm, a property of
 *   the board, is kept.
 * - Migration: the levels, rpm, the run's start and edge count, the timer.
 *
 * Not modelled
 * ------------
 * - A PWM speed input (4-wire fans), stall/locked-rotor behaviour, the
 *   spin-up time, rpm ripple, tach jitter.
 * - Undervoltage: any level 1 on "power" runs the fan at full rpm.
 *
 * HW-VERIFY(fan): the tachometer gives 2 pulses per revolution (property pulses-per-rev); TI: not a TI part, no fan part is named; Intel's 4-wire fan specification Rev. 1.3 2.1.3 gives 2; check: on a TDA4VP88 board run the fan, scope the tach pin and count pulses per second against the fan's rated or measured rpm
 * HW-VERIFY(fan): the supply GPIO is active high (1 = fan on); TI: silent (board design); check: on a TDA4VP88 board drive the supply GPIO 1 and 0 and see which one spins the fan
 * HW-VERIFY(fan): the tach line reads high when the fan is stopped or unpowered (open collector off, pulled up on the board); TI: silent (board design); Intel's 4-wire fan specification Rev. 1.3 2.1.3 gives an open-collector output with the pull-up on the motherboard; check: on a TDA4VP88 board with the fan supply off read the tach GPIO's IN_DATA bit; with the fan stopped by hand while powered note the level too (a real fan may stop with the output on)
 * HW-VERIFY(fan): the fan reaches its rpm at once at power on and stops at once at power off; TI: silent; check: on a TDA4VP88 board scope the tach pin after switching the supply on and off: the model leaves out the seconds of spin-up and run-down
 */

#include "qemu/osdep.h"
#include "qemu/module.h"
#include "qemu/host-utils.h"
#include "qemu/timer.h"
#include "qapi/error.h"
#include "qapi/visitor.h"
#include "hw/core/irq.h"
#include "hw/core/qdev.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/resettable.h"
#include "migration/vmstate.h"
#include "system/reset.h"
#include "qom/object.h"
#include "trace.h"

#define TYPE_GPIO_FAN "gpio-fan"
OBJECT_DECLARE_SIMPLE_TYPE(GpioFanState, GPIO_FAN)

#define GPIO_FAN_MAX_RPM        1000000
#define GPIO_FAN_MAX_PPR        16

struct GpioFanState {
    DeviceState parent_obj;

    qemu_irq tach_out;
    QEMUTimer *timer;

    /* properties */
    uint32_t rpm;
    uint32_t ppr;

    /* state */
    bool powered;
    bool tach;
    int64_t run_start;      /* virtual ns of the current run's start */
    uint64_t run_edges;     /* edges of the current run so far */
};

static bool gpio_fan_spinning(GpioFanState *s)
{
    return s->powered && s->rpm;
}

/* virtual ns of the current run's edge @k (k >= 1) */
static int64_t gpio_fan_edge_time(GpioFanState *s, uint64_t k)
{
    /* half a tach period is 60e9 / (rpm * ppr) / 2 = 30e9 / (rpm * ppr) */
    return s->run_start + muldiv64(k * 30, NANOSECONDS_PER_SECOND,
                                   s->rpm * s->ppr);
}

static void gpio_fan_set_tach(GpioFanState *s, bool level)
{
    if (s->tach != level) {
        s->tach = level;
        qemu_set_irq(s->tach_out, level);
    }
}

/* Stop the run, or start a new one from now if the fan spins. */
static void gpio_fan_restart(GpioFanState *s)
{
    timer_del(s->timer);
    gpio_fan_set_tach(s, true);
    s->run_edges = 0;
    if (gpio_fan_spinning(s)) {
        s->run_start = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        timer_mod(s->timer, gpio_fan_edge_time(s, 1));
    }
}

static void gpio_fan_timer(void *opaque)
{
    GpioFanState *s = opaque;

    if (!gpio_fan_spinning(s)) {
        return;
    }
    s->run_edges++;
    gpio_fan_set_tach(s, !s->tach);
    timer_mod(s->timer, gpio_fan_edge_time(s, s->run_edges + 1));
}

static void gpio_fan_power_in(void *opaque, int n, int level)
{
    GpioFanState *s = opaque;
    bool on = level != 0;

    if (on == s->powered) {
        return;
    }
    trace_gpio_fan_power(on, s->rpm);
    s->powered = on;
    gpio_fan_restart(s);
}

static void gpio_fan_get_rpm(Object *obj, Visitor *v, const char *name,
                             void *opaque, Error **errp)
{
    GpioFanState *s = GPIO_FAN(obj);

    visit_type_uint32(v, name, &s->rpm, errp);
}

static void gpio_fan_set_rpm(Object *obj, Visitor *v, const char *name,
                             void *opaque, Error **errp)
{
    GpioFanState *s = GPIO_FAN(obj);
    uint32_t rpm;

    if (!visit_type_uint32(v, name, &rpm, errp)) {
        return;
    }
    if (rpm > GPIO_FAN_MAX_RPM) {
        error_setg(errp, "gpio-fan: rpm %u is above %u", rpm,
                   GPIO_FAN_MAX_RPM);
        return;
    }
    if (rpm == s->rpm) {
        return;
    }
    trace_gpio_fan_rpm(s->rpm, rpm);
    s->rpm = rpm;
    /* before realize only the value is stored; reset exit starts the run */
    if (DEVICE(obj)->realized) {
        gpio_fan_restart(s);
    }
}

static void gpio_fan_reset_hold(Object *obj, ResetType type)
{
    GpioFanState *s = GPIO_FAN(obj);

    timer_del(s->timer);
    s->run_edges = 0;
    s->run_start = 0;
}

static void gpio_fan_reset_exit(Object *obj, ResetType type)
{
    GpioFanState *s = GPIO_FAN(obj);

    gpio_fan_restart(s);
    /* the reader's view may be reset, or never told: send the level */
    qemu_set_irq(s->tach_out, s->tach);
}

static void gpio_fan_init(Object *obj)
{
    GpioFanState *s = GPIO_FAN(obj);
    DeviceState *dev = DEVICE(obj);

    qdev_init_gpio_in_named(dev, gpio_fan_power_in, "power", 1);
    qdev_init_gpio_out_named(dev, &s->tach_out, "tach", 1);
    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, gpio_fan_timer, s);
    s->tach = true;
}

static bool gpio_fan_get_powered(Object *obj, Error **errp)
{
    return GPIO_FAN(obj)->powered;
}

static bool gpio_fan_get_tach(Object *obj, Error **errp)
{
    return GPIO_FAN(obj)->tach;
}

static void gpio_fan_finalize(Object *obj)
{
    timer_free(GPIO_FAN(obj)->timer);
}

static void gpio_fan_realize(DeviceState *dev, Error **errp)
{
    GpioFanState *s = GPIO_FAN(dev);

    if (s->ppr == 0 || s->ppr > GPIO_FAN_MAX_PPR) {
        error_setg(errp, "gpio-fan: pulses-per-rev must be 1..%u",
                   GPIO_FAN_MAX_PPR);
        return;
    }
    /* not on a qdev bus: reset with the system */
    qemu_register_resettable(OBJECT(dev));
}

static void gpio_fan_unrealize(DeviceState *dev)
{
    GpioFanState *s = GPIO_FAN(dev);

    qemu_unregister_resettable(OBJECT(dev));
    timer_del(s->timer);
}

static const VMStateDescription vmstate_gpio_fan = {
    .name = TYPE_GPIO_FAN,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(rpm, GpioFanState),
        VMSTATE_BOOL(powered, GpioFanState),
        VMSTATE_BOOL(tach, GpioFanState),
        VMSTATE_INT64(run_start, GpioFanState),
        VMSTATE_UINT64(run_edges, GpioFanState),
        VMSTATE_TIMER_PTR(timer, GpioFanState),
        VMSTATE_END_OF_LIST()
    },
};

static const Property gpio_fan_properties[] = {
    DEFINE_PROP_UINT32("pulses-per-rev", GpioFanState, ppr, 2),
};

static void gpio_fan_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "Fan with a GPIO-switched supply and a tachometer output";
    dc->realize = gpio_fan_realize;
    dc->unrealize = gpio_fan_unrealize;
    dc->vmsd = &vmstate_gpio_fan;
    device_class_set_props(dc, gpio_fan_properties);
    rc->phases.hold = gpio_fan_reset_hold;
    rc->phases.exit = gpio_fan_reset_exit;
    set_bit(DEVICE_CATEGORY_MISC, dc->categories);

    object_class_property_add(klass, "rpm", "uint32", NULL,
                              gpio_fan_get_rpm, gpio_fan_set_rpm,
                              NULL, NULL);
    object_class_property_set_description(klass, "rpm",
        "Fan speed while powered, revolutions per minute (0 = stopped)");
    object_class_property_add_bool(klass, "powered", gpio_fan_get_powered,
                                   NULL);
    object_class_property_add_bool(klass, "tach", gpio_fan_get_tach, NULL);
}

static const TypeInfo gpio_fan_types[] = {
    {
        .name = TYPE_GPIO_FAN,
        .parent = TYPE_DEVICE,
        .instance_size = sizeof(GpioFanState),
        .instance_init = gpio_fan_init,
        .instance_finalize = gpio_fan_finalize,
        .class_init = gpio_fan_class_init,
    },
};

DEFINE_TYPES(gpio_fan_types)
