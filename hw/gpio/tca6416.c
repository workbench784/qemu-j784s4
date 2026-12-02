/*
 * TI TCA6416(A) 16-bit and TCA6408(A) 8-bit I2C I/O expanders
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * New in this project, for the SK-AM69 (am69-sk machine): "ti,tca6416"
 * exp1 at main_i2c0 0x21 and "ti,tca6408" exp2 at main_i2c1 0x21 (TI
 * ti-linux-kernel 11.02.18 k3-am69-sk.dts). The shape follows this
 * tree's hw/gpio/tca6424.c (no AI bit here, other register map).
 *
 * Register map and the way Linux addresses it: TI's 11.02.18
 * drivers/gpio/gpio-pca953x.c (read as a reference): both are
 * PCA953X_TYPE; the bank shift is fls((ngpio - 1) / 8), so 1 for the
 * TCA6416 (input 0-1, output 2-3, polarity inversion 4-5, configuration
 * 6-7) and 0 for the TCA6408 (input 0, output 1, polarity 2, config 3,
 * the PCA9554 map). With at most two banks the driver uses its plain
 * regmap with use_single_read/write: one register per transfer, a
 * command byte (the register address) before each.
 *
 * From TI's data sheets TCA6416A SCPS194F and TCA6408A SCPS192E: reset
 * values output 0xff, polarity 0x00, configuration 0xff (all inputs; the
 * register tables' DEFAULT rows); on the TCA6416 the eight registers form
 * four pairs, and the byte after one register's data goes to the other
 * register of its pair (SCPS194F §8.6). On
 * the TCA6408 the pointer stays: SCPS192E §8.6.2 describes no increment
 * (searched: §8.6.2 and the register tables; my reading). A command byte
 * past the map is logged as a guest error and reads return 0 (behaviour
 * not given in either sheet). Nothing is measured on a board.
 *
 * Modelled
 * --------
 * Input registers read the pin levels XOR polarity: an output pin
 * (config bit 0) reads its output bit, an input pin its GPIO input line
 * (unnamed in-lines; an undriven line reads high, as with pull-ups).
 * Unnamed GPIO out-lines carry the pin levels, changed only on a level
 * change. Not modelled: INT (the SK's dtb gives neither an interrupt),
 * RESET, bus timeouts.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/gpio/tca6416.h"
#include "hw/core/irq.h"
#include "migration/vmstate.h"
#include "trace.h"

enum { TCA6416_INPUT, TCA6416_OUTPUT, TCA6416_POLARITY, TCA6416_CONFIG };

static unsigned tca6416_nports(TCA6416State *s)
{
    return TCA6416_GET_CLASS(s)->nports;
}

static uint16_t tca6416_word(TCA6416State *s, const uint8_t *b)
{
    return tca6416_nports(s) == 2 ? (b[0] | (b[1] << 8)) : b[0];
}

static uint16_t tca6416_pins(TCA6416State *s)
{
    uint16_t cfg = tca6416_word(s, s->config);

    return (tca6416_word(s, s->output) & ~cfg) |
           (tca6416_word(s, s->ext) & cfg);
}

/*
 * INT (data sheet 8.5.3 / 8.3.x "Interrupt Output"): any edge of a pin in
 * input mode against the inputs as last read; it resets when the pin
 * returns or when its port is read. Open drain, active low: "int" 0.
 */
static void tca6416_update_int(TCA6416State *s)
{
    uint16_t diff = (tca6416_pins(s) ^ tca6416_word(s, s->snap)) & tca6416_word(s, s->config);

    qemu_set_irq(s->int_out, !diff);
}

static void tca6416_update(TCA6416State *s)
{
    uint16_t level = tca6416_pins(s);
    uint16_t diff = level ^ s->level;

    s->level = level;
    for (int i = 0; i < 8 * tca6416_nports(s); i++) {
        if (diff & BIT(i)) {
            trace_tca6416_line(object_get_typename(OBJECT(s)), i,
                               (level >> i) & 1);
            qemu_set_irq(s->out[i], (level >> i) & 1);
        }
    }
    tca6416_update_int(s);
}

/* register group and port of @ptr; false past the map */
static bool tca6416_decode(TCA6416State *s, unsigned ptr, unsigned *group,
                           unsigned *port)
{
    unsigned n = tca6416_nports(s);

    if (ptr >= 4 * n) {
        return false;
    }
    *group = n == 2 ? ptr >> 1 : ptr;
    *port = n == 2 ? ptr & 1 : 0;
    return true;
}

static uint8_t tca6416_read_reg(TCA6416State *s, unsigned ptr)
{
    unsigned group, port;

    if (!tca6416_decode(s, ptr, &group, &port)) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: read of register 0x%02x, "
                      "past the map\n", object_get_typename(OBJECT(s)), ptr);
        return 0;
    }
    switch (group) {
    case TCA6416_INPUT: {
        uint8_t v = (tca6416_pins(s) >> (8 * port)) & 0xff;

        s->snap[port] = v;              /* reading the port clears INT */
        tca6416_update_int(s);
        return v ^ s->polarity[port];
    }
    case TCA6416_OUTPUT:
        return s->output[port];
    case TCA6416_POLARITY:
        return s->polarity[port];
    default:
        return s->config[port];
    }
}

static void tca6416_write_reg(TCA6416State *s, unsigned ptr, uint8_t val)
{
    unsigned group, port;

    if (s->in_reset) {
        return;     /* 8.5.2: held in reset while RESET is low */
    }
    if (!tca6416_decode(s, ptr, &group, &port) || group == TCA6416_INPUT) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write 0x%02x to %s register "
                      "0x%02x, ignored\n", object_get_typename(OBJECT(s)),
                      val, ptr < 4 * tca6416_nports(s) ? "input" : "no",
                      ptr);
        return;
    }
    switch (group) {
    case TCA6416_OUTPUT:
        s->output[port] = val;
        break;
    case TCA6416_POLARITY:
        s->polarity[port] = val;
        break;
    default:
        s->config[port] = val;
        break;
    }
    tca6416_update(s);
}

/* HW-VERIFY(board): on a TCA6408A the register pointer stays where it is over a multi-byte read or write (every byte goes to the same register), and a command byte past the register map reads 0 on both the TCA6408A and the TCA6416A; TI: data sheet SCPS192E 8.6.2 describes no pointer increment for the TCA6408A (SCPS194F 8.6 gives the TCA6416A its register pairs), and neither sheet gives the behaviour past the map; check: under TI's Linux on the EVM i2ctransfer -f -y <n> w1@0x20 0x00 r2 on exp3 (main_i2c3 at 0x02030000; <n> is the bus i2cdetect -l shows for 2030000.i2c): two equal bytes (the input port twice) mean the model is right; i2ctransfer -f -y <n> w1@0x20 0x04 r1 for a code past the map */
static void tca6416_step(TCA6416State *s)
{
    if (tca6416_nports(s) == 2 && s->pointer < 8) {
        s->pointer ^= 1;            /* the other register of the pair */
    }
}

static int tca6416_event(I2CSlave *i2c, enum i2c_event event)
{
    TCA6416State *s = TCA6416(i2c);

    if (event == I2C_START_SEND) {
        s->cmd_next = true;
    }
    return 0;
}

static uint8_t tca6416_recv(I2CSlave *i2c)
{
    TCA6416State *s = TCA6416(i2c);
    uint8_t val = tca6416_read_reg(s, s->pointer);

    trace_tca6416_read(object_get_typename(OBJECT(s)), s->pointer, val);
    tca6416_step(s);
    return val;
}

static int tca6416_send(I2CSlave *i2c, uint8_t data)
{
    TCA6416State *s = TCA6416(i2c);

    if (s->cmd_next) {
        s->cmd_next = false;
        s->pointer = data;
        trace_tca6416_command(object_get_typename(OBJECT(s)), data);
        return 0;
    }
    trace_tca6416_write(object_get_typename(OBJECT(s)), s->pointer, data);
    tca6416_write_reg(s, s->pointer, data);
    tca6416_step(s);
    return 0;
}

static void tca6416_set_input(void *opaque, int line, int level)
{
    TCA6416State *s = opaque;
    uint8_t bit = BIT(line & 7);

    if (level) {
        s->ext[line / 8] |= bit;
    } else {
        s->ext[line / 8] &= ~bit;
    }
    tca6416_update(s);
}

static void tca6416_reset_hold(Object *obj, ResetType type)
{
    TCA6416State *s = TCA6416(obj);

    memset(s->output, 0xff, sizeof(s->output));
    memset(s->polarity, 0x00, sizeof(s->polarity));
    memset(s->config, 0xff, sizeof(s->config));
    s->pointer = 0;
    s->cmd_next = false;
    for (int i = 0; i < TCA6416_MAX_PORTS; i++) {
        s->snap[i] = (tca6416_pins(s) >> (8 * i)) & 0xff;
    }
}

static void tca6416_reset_exit(Object *obj, ResetType type)
{
    tca6416_update(TCA6416(obj));
}

/* RESET (8.5.2), active low: the registers at their defaults while low */
static void tca6416_set_reset(void *opaque, int n, int level)
{
    TCA6416State *s = opaque;

    s->in_reset = !level;
    if (!level) {
        tca6416_reset_hold(OBJECT(s), RESET_TYPE_COLD);
        tca6416_update(s);
    }
}

static void tca6416_init(Object *obj)
{
    TCA6416State *s = TCA6416(obj);
    unsigned lines = 8 * tca6416_nports(s);

    qdev_init_gpio_in(DEVICE(obj), tca6416_set_input, lines);
    qdev_init_gpio_out(DEVICE(obj), s->out, lines);
    qdev_init_gpio_out_named(DEVICE(obj), &s->int_out, "int", 1);
    qdev_init_gpio_in_named(DEVICE(obj), tca6416_set_reset, "reset", 1);
    /* Undriven inputs read high; the first update sends the levels. */
    memset(s->ext, 0xff, sizeof(s->ext));
    s->level = 0;
}

static bool tca6416_int_needed(void *opaque)
{
    return true;
}

static const VMStateDescription vmstate_tca6416_int = {
    .name = TYPE_TCA6416 "/int",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = tca6416_int_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8_ARRAY(snap, TCA6416State, TCA6416_MAX_PORTS),
        VMSTATE_BOOL(in_reset, TCA6416State),
        VMSTATE_END_OF_LIST()
    }
};

static const VMStateDescription vmstate_tca6416 = {
    .name = TYPE_TCA6416,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_I2C_SLAVE(parent_obj, TCA6416State),
        VMSTATE_UINT8_ARRAY(output, TCA6416State, TCA6416_MAX_PORTS),
        VMSTATE_UINT8_ARRAY(polarity, TCA6416State, TCA6416_MAX_PORTS),
        VMSTATE_UINT8_ARRAY(config, TCA6416State, TCA6416_MAX_PORTS),
        VMSTATE_UINT8_ARRAY(ext, TCA6416State, TCA6416_MAX_PORTS),
        VMSTATE_UINT8(pointer, TCA6416State),
        VMSTATE_BOOL(cmd_next, TCA6416State),
        VMSTATE_UINT16(level, TCA6416State),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_tca6416_int,
        NULL
    }
};

static void tca6416_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    I2CSlaveClass *k = I2C_SLAVE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    k->event = tca6416_event;
    k->recv = tca6416_recv;
    k->send = tca6416_send;
    rc->phases.hold = tca6416_reset_hold;
    rc->phases.exit = tca6416_reset_exit;
    dc->vmsd = &vmstate_tca6416;
    dc->desc = "TI TCA6416 16-bit I2C I/O expander";
    TCA6416_CLASS(oc)->nports = 2;
}

static void tca6408_class_init(ObjectClass *oc, const void *data)
{
    DEVICE_CLASS(oc)->desc = "TI TCA6408 8-bit I2C I/O expander";
    TCA6416_CLASS(oc)->nports = 1;
}

static const TypeInfo tca6416_types[] = {
    {
        .name          = TYPE_TCA6416,
        .parent        = TYPE_I2C_SLAVE,
        .instance_size = sizeof(TCA6416State),
        .instance_init = tca6416_init,
        .class_size    = sizeof(TCA6416Class),
        .class_init    = tca6416_class_init,
    },
    {
        .name          = TYPE_TCA6408,
        .parent        = TYPE_TCA6416,
        .class_init    = tca6408_class_init,
    },
};

DEFINE_TYPES(tca6416_types)
