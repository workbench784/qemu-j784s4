/*
 * gpio-wire: a board wire between GPIO lines of existing devices, made
 * by configuration (-device gpio-wire,from=...,to=...[,to1=...]), also a
 * wired-AND (open-drain) net of several outputs (wired-and=on,from1=...)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * A board described by configuration rather than C needs its pins wired:
 * a GPIO module's output to a part's input, a part's interrupt to a GPIO
 * module's input. QEMU has no command-line way to do qdev_connect_gpio_out()
 * on devices the machine created; this device is one. At realize it takes
 * the output line "from" and drives the input lines "to", "to1" ... "to7"
 * (a fan-out, as one board net to several parts), passing the level on.
 *
 * A line is PATH:N (the device's unnamed GPIO N) or PATH:NAME:N (its
 * named GPIO list NAME, line N). PATH is a QOM path, absolute
 * (/machine/soc/main-gpio0) or partial if unambiguous. "from" names an
 * output (qdev_init_gpio_out*), "to*" inputs (qdev_init_gpio_in*).
 *
 *   -device gpio-wire,from=/machine/soc/main-gpio0:63,to=/machine/x:reset-n:0
 *
 * Wired-AND (wired-and=on): one net driven by up to 16 open-drain,
 * active-low outputs ("from", "from1" ... "from15") and pulled up on the
 * board, as a shared fault or interrupt line: the net is low while any
 * one output drives 0 and high once all of them drive 1 (released). The
 * wire has "inputs" input lines (default: as many as from* are given),
 * unnamed GPIO inputs 0..inputs-1 of the wire itself; from<i> drives
 * input i, an input no from* names stays released (1) until something
 * drives it (qtest's set_irq_in, a machine's qdev_connect_gpio_out());
 * with inputs= set, from= may be left out altogether.
 * The net reads high (the pull-up) from realize on, before any output
 * drives it. Without wired-and the wire has exactly one input, "from",
 * and passes each level on as it comes.
 *
 *   -device gpio-wire,wired-and=on,from=/machine/a:err-n:0,
 *           from1=/machine/b:err-n:0,to=/machine/soc/main-gpio0:1
 *
 * Errors at realize: a path that resolves to no device or to several, a
 * line the device doesn't have, an output already wired (by the machine,
 * by another gpio-wire or twice in this one), a from<i> at or past
 * "inputs", more than one input without wired-and. The wire is made once;
 * it can't be unplugged.
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "qom/object.h"

#define TYPE_GPIO_WIRE "gpio-wire"
OBJECT_DECLARE_SIMPLE_TYPE(GpioWireState, GPIO_WIRE)

#define GPIO_WIRE_MAX_TO 8
#define GPIO_WIRE_MAX_FROM 16

struct GpioWireState {
    DeviceState parent_obj;

    char *from[GPIO_WIRE_MAX_FROM];
    char *to[GPIO_WIRE_MAX_TO];
    uint32_t inputs;
    bool wired_and;
    qemu_irq out[GPIO_WIRE_MAX_TO];
    int n_out;

    /* wired-and: bit i = the level input i drives (1 = released), migrated */
    uint32_t levels;
};

static void gpio_wire_drive(GpioWireState *s, int level)
{
    for (int i = 0; i < s->n_out; i++) {
        qemu_set_irq(s->out[i], level);
    }
}

/* the net's level: low while any input drives 0 */
static int gpio_wire_and_level(GpioWireState *s)
{
    uint32_t all = (1u << s->inputs) - 1;     /* inputs <= 16 */

    return (s->levels & all) == all;
}

static void gpio_wire_set(void *opaque, int n, int level)
{
    GpioWireState *s = opaque;

    if (!s->wired_and) {
        gpio_wire_drive(s, level);
        return;
    }
    if (level) {
        s->levels |= 1u << n;
    } else {
        s->levels &= ~(1u << n);
    }
    gpio_wire_drive(s, gpio_wire_and_level(s));
}

/* PATH:N or PATH:NAME:N -> the device, the line's QOM property name */
static DeviceState *gpio_wire_parse(const char *spec, const char *what,
                                    bool out, char **prop, Error **errp)
{
    g_auto(GStrv) f = g_strsplit(spec, ":", -1);
    guint nf = g_strv_length(f);
    const char *name;
    unsigned long n;
    char *end;
    bool ambig = false;
    Object *obj;

    if (nf != 2 && nf != 3) {
        error_setg(errp, "gpio-wire: %s=%s: use PATH:N or PATH:NAME:N",
                   what, spec);
        return NULL;
    }
    n = strtoul(f[nf - 1], &end, 0);
    if (!f[nf - 1][0] || *end || n > INT_MAX) {
        error_setg(errp, "gpio-wire: %s=%s: '%s' is not a line number",
                   what, spec, f[nf - 1]);
        return NULL;
    }
    obj = object_resolve_path_type(f[0], TYPE_DEVICE, &ambig);
    if (!obj) {
        error_setg(errp, "gpio-wire: %s=%s: %s device '%s'", what, spec,
                   ambig ? "more than one" : "no", f[0]);
        return NULL;
    }
    name = nf == 3 ? f[1] : out ? "unnamed-gpio-out" : "unnamed-gpio-in";
    *prop = g_strdup_printf("%s[%lu]", name, n);
    if (!object_property_find(obj, *prop)) {
        error_setg(errp, "gpio-wire: %s=%s: %s has no GPIO %s %s", what,
                   spec, object_get_canonical_path(obj),
                   out ? "output" : "input", *prop);
        g_free(*prop);
        *prop = NULL;
        return NULL;
    }
    return DEVICE(obj);
}

static void gpio_wire_realize(DeviceState *dev, Error **errp)
{
    GpioWireState *s = GPIO_WIRE(dev);
    DeviceState *src[GPIO_WIRE_MAX_FROM] = { NULL };
    char *src_prop[GPIO_WIRE_MAX_FROM] = { NULL };
    uint32_t n_from = 0;

    for (int i = 0; i < GPIO_WIRE_MAX_FROM; i++) {
        if (s->from[i] && s->from[i][0]) {
            n_from = i + 1;
        }
    }
    if ((!n_from && !s->inputs) || !s->to[0]) {
        error_setg(errp, "gpio-wire: needs from= (or inputs=) and to=");
        return;
    }
    if (!s->inputs) {
        s->inputs = n_from;
    }
    if (s->inputs > GPIO_WIRE_MAX_FROM) {
        error_setg(errp, "gpio-wire: inputs=%u: at most %d", s->inputs,
                   GPIO_WIRE_MAX_FROM);
        return;
    }
    if (n_from > s->inputs) {
        error_setg(errp, "gpio-wire: from%u is past inputs=%u", n_from - 1,
                   s->inputs);
        return;
    }
    if (s->inputs > 1 && !s->wired_and) {
        error_setg(errp, "gpio-wire: %u inputs need wired-and=on",
                   s->inputs);
        return;
    }

    /* check every source before wiring any */
    for (int i = 0; i < n_from; i++) {
        g_autofree char *what = i ? g_strdup_printf("from%d", i) :
                                    g_strdup("from");

        if (!s->from[i] || !s->from[i][0]) {
            continue;
        }
        src[i] = gpio_wire_parse(s->from[i], what, true, &src_prop[i], errp);
        if (!src[i]) {
            goto out;
        }
        if (object_property_get_link(OBJECT(src[i]), src_prop[i], NULL)) {
            error_setg(errp, "gpio-wire: %s=%s: the output is already wired",
                       what, s->from[i]);
            goto out;
        }
        for (int j = 0; j < i; j++) {
            if (src[j] == src[i] && !strcmp(src_prop[j], src_prop[i])) {
                error_setg(errp, "gpio-wire: %s=%s: the output is named "
                           "twice", what, s->from[i]);
                goto out;
            }
        }
    }

    for (int i = 0; i < GPIO_WIRE_MAX_TO; i++) {
        g_autofree char *prop = NULL;
        DeviceState *dst;
        Object *irq;

        if (!s->to[i] || !s->to[i][0]) {
            continue;
        }
        dst = gpio_wire_parse(s->to[i], i ? "toN" : "to", false, &prop,
                              errp);
        if (!dst) {
            goto out;
        }
        irq = object_dynamic_cast(object_resolve_path_component(OBJECT(dst),
                                                                 prop),
                                  TYPE_IRQ);
        if (!irq) {
            error_setg(errp, "gpio-wire: to%s=%s: not a GPIO input",
                       i ? "N" : "", s->to[i]);
            goto out;
        }
        s->out[s->n_out++] = (qemu_irq)irq;
    }

    qdev_init_gpio_in(dev, gpio_wire_set, s->inputs);
    for (int i = 0; i < n_from; i++) {
        if (src[i] &&
            !object_property_set_link(OBJECT(src[i]), src_prop[i],
                                      OBJECT(qdev_get_gpio_in(dev, i)),
                                      errp)) {
            goto out;
        }
    }
    if (s->wired_and) {
        /* HW-VERIFY(board): a wired-AND net has a board pull-up and reads high while no output on it drives low, before any of them has driven it; TI: silent (a board net, not a SoC behaviour); NXP's TJA1043 data sheet Rev. 7.0 Table 3 gives ERR_N only as an active-low output, so how a board combines several of them (diodes, an AND gate, open-drain buffers) is the board's and not in hand; the model takes a low on any one as low on the net; check: on a TDA4VP88 board read the GPIO pin of the shared CAN ERR_N net with all transceivers released (Normal then Listen-only): IN_DATA bit 1 if the net is pulled up */
        s->levels = UINT32_MAX;
        gpio_wire_drive(s, 1);
    }
out:
    for (int i = 0; i < GPIO_WIRE_MAX_FROM; i++) {
        g_free(src_prop[i]);
    }
}

static const VMStateDescription vmstate_gpio_wire = {
    .name = TYPE_GPIO_WIRE,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(levels, GpioWireState),
        VMSTATE_END_OF_LIST()
    },
};

static const Property gpio_wire_props[] = {
    DEFINE_PROP_STRING("from", GpioWireState, from[0]),
    DEFINE_PROP_STRING("from1", GpioWireState, from[1]),
    DEFINE_PROP_STRING("from2", GpioWireState, from[2]),
    DEFINE_PROP_STRING("from3", GpioWireState, from[3]),
    DEFINE_PROP_STRING("from4", GpioWireState, from[4]),
    DEFINE_PROP_STRING("from5", GpioWireState, from[5]),
    DEFINE_PROP_STRING("from6", GpioWireState, from[6]),
    DEFINE_PROP_STRING("from7", GpioWireState, from[7]),
    DEFINE_PROP_STRING("from8", GpioWireState, from[8]),
    DEFINE_PROP_STRING("from9", GpioWireState, from[9]),
    DEFINE_PROP_STRING("from10", GpioWireState, from[10]),
    DEFINE_PROP_STRING("from11", GpioWireState, from[11]),
    DEFINE_PROP_STRING("from12", GpioWireState, from[12]),
    DEFINE_PROP_STRING("from13", GpioWireState, from[13]),
    DEFINE_PROP_STRING("from14", GpioWireState, from[14]),
    DEFINE_PROP_STRING("from15", GpioWireState, from[15]),
    DEFINE_PROP_STRING("to", GpioWireState, to[0]),
    DEFINE_PROP_STRING("to1", GpioWireState, to[1]),
    DEFINE_PROP_STRING("to2", GpioWireState, to[2]),
    DEFINE_PROP_STRING("to3", GpioWireState, to[3]),
    DEFINE_PROP_STRING("to4", GpioWireState, to[4]),
    DEFINE_PROP_STRING("to5", GpioWireState, to[5]),
    DEFINE_PROP_STRING("to6", GpioWireState, to[6]),
    DEFINE_PROP_STRING("to7", GpioWireState, to[7]),
    /* 0: as many as from* are given */
    DEFINE_PROP_UINT32("inputs", GpioWireState, inputs, 0),
    DEFINE_PROP_BOOL("wired-and", GpioWireState, wired_and, false),
};

static void gpio_wire_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->desc = "wire from a device's GPIO output (or a wired-AND of "
               "several) to GPIO inputs";
    dc->realize = gpio_wire_realize;
    dc->vmsd = &vmstate_gpio_wire;
    device_class_set_props(dc, gpio_wire_props);
    set_bit(DEVICE_CATEGORY_MISC, dc->categories);
    /* a wire made once at startup: not a hotplug device */
    dc->hotpluggable = false;
}

static const TypeInfo gpio_wire_types[] = {
    {
        .name = TYPE_GPIO_WIRE,
        .parent = TYPE_DEVICE,
        .instance_size = sizeof(GpioWireState),
        .class_init = gpio_wire_class_init,
    },
};

DEFINE_TYPES(gpio_wire_types)
