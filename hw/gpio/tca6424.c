/*
 * TI TCA6424(A) 24-bit I2C I/O expander
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * New in this project; the shape (an I2C target with a register pointer,
 * GPIO lines in and out) follows QEMU's hw/gpio/pca9554.c, no code taken.
 * QEMU's pca9554 (8 bits, four registers at 0-3) and pca9552 (an LED
 * driver) do not fit the 24-bit register map.
 *
 * Register map and the way Linux addresses it: TI's ti-linux-kernel
 * 11.02.18 drivers/gpio/gpio-pca953x.c (read as a reference), which
 * TI's 6.12.57 kernel binds to "ti,tca6424" (TI's k3-j784s4-evm.dtb,
 * exp2 at main_i2c0 0x22): 24 lines, PCA953X_TYPE, three banks, so the
 * bank shift is fls((24 - 1) / 8) = 2 (pca953x_bank_shift()): input
 * 0x00-0x02, output 0x04-0x06, polarity inversion 0x08-0x0a,
 * configuration 0x0c-0x0e (pca953x_recalc_addr()); with more than two
 * banks it uses the auto-increment regmap: command bit 7 (REG_ADDR_AI)
 * set on every read and write, and bulk transfers of three bytes that
 * stay inside one register group.
 *
 * From TI's TCA6424A data sheet SCPS193D: the resets output 0xff, polarity 0x00,
 * configuration 0xff (all lines inputs; the register tables' DEFAULT
 * rows); the control register powers up with AI 1 and pointer 0
 * (§8.6.1); with AI the pointer's two low bits step on after each byte
 * so the three banks are written or read in turn, a fourth byte written
 * overwrites the first register again, and reserved registers are passed
 * over (§8.6.1): the pointer steps within its bank of
 * three (0x04, 0x05, 0x06, 0x04, ...), bits 3:2 never change; without
 * AI it stays. The reserved addresses 0x03, 0x07, 0x0b, 0x0f are not
 * to be accessed (behaviour not given): here they read 0 and ignore
 * writes, each such access logged as a guest error, and with AI a
 * pointer at one steps to its bank's first register (a choice). Nothing
 * is measured on a board.
 *
 * Modelled
 * --------
 * - The input registers read the pin levels XOR the polarity bits: a pin
 *   configured as output (config bit 0) reads its output bit, an input
 *   pin the level on the GPIO input line of that number (24 unnamed
 *   input lines; a line nobody drives is taken as high, as with the
 *   board's pull-ups: inferred).
 * - 24 unnamed GPIO output lines carry the pin levels; they change only
 *   when a level changes (on writes to output or config, on an input
 *   line change).
 * - Not modelled: the INT output (TI's dtb gives exp2 no interrupts, and
 *   the driver then polls nothing), the RESET pin, bus timeouts.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/gpio/tca6424.h"
#include "hw/core/irq.h"
#include "migration/vmstate.h"
#include "trace.h"

#define TCA6424_REG_INPUT       0x0
#define TCA6424_REG_OUTPUT      0x1
#define TCA6424_REG_POLARITY    0x2
#define TCA6424_REG_CONFIG      0x3
#define TCA6424_CMD_AI          0x80
#define TCA6424_PTR_MASK        0x0f

static uint32_t tca6424_bytes(const uint8_t *b)
{
    return b[0] | (b[1] << 8) | (b[2] << 16);
}

static uint32_t tca6424_pins(TCA6424State *s)
{
    uint32_t cfg = tca6424_bytes(s->config);

    return (tca6424_bytes(s->output) & ~cfg) | (tca6424_bytes(s->ext) & cfg);
}

/*
 * INT (data sheet 8.5.3 / 8.3.x "Interrupt Output"): any edge of a pin in
 * input mode against the inputs as last read; it resets when the pin
 * returns or when its port is read. Open drain, active low: "int" 0.
 */
static void tca6424_update_int(TCA6424State *s)
{
    uint32_t diff = (tca6424_pins(s) ^ tca6424_bytes(s->snap)) & tca6424_bytes(s->config);

    qemu_set_irq(s->int_out, !diff);
}

static void tca6424_update(TCA6424State *s)
{
    uint32_t level = tca6424_pins(s);
    uint32_t diff = level ^ s->level;

    s->level = level;
    for (int i = 0; i < TCA6424_NR_LINES; i++) {
        if (diff & BIT(i)) {
            trace_tca6424_line(i, (level >> i) & 1);
            qemu_set_irq(s->out[i], (level >> i) & 1);
        }
    }
    tca6424_update_int(s);
}

static uint8_t *tca6424_reg(TCA6424State *s, unsigned ptr)
{
    unsigned port = ptr & 3;

    if (port == 3) {
        return NULL;
    }
    switch (ptr >> 2) {
    case TCA6424_REG_OUTPUT:
        return &s->output[port];
    case TCA6424_REG_POLARITY:
        return &s->polarity[port];
    case TCA6424_REG_CONFIG:
        return &s->config[port];
    }
    return NULL;
}

static uint8_t tca6424_read_reg(TCA6424State *s, unsigned ptr)
{
    uint8_t *r;

    if ((ptr >> 2) == TCA6424_REG_INPUT && (ptr & 3) != 3) {
        uint8_t v = (tca6424_pins(s) >> (8 * (ptr & 3))) & 0xff;

        s->snap[ptr & 3] = v;           /* reading the port clears INT */
        tca6424_update_int(s);
        return v ^ s->polarity[ptr & 3];
    }
    r = tca6424_reg(s, ptr);
    if (!r) {
        /* HW-VERIFY(board): the TCA6424A's reserved command codes 03h, 07h, 0Bh and 0Fh read 0 and ignore writes, and with auto-increment the pointer steps from a reserved code to the first register of its bank; TI: data sheet SCPS193D 8.6.1 says reserved command codes must not be accessed and gives no behaviour for them; check: under TI's Linux on the EVM i2ctransfer -f -y 3 w1@0x22 0x03 r1 and i2ctransfer -f -y 3 w1@0x22 0x83 r4 and compare with the model (00, and 00 followed by input ports 0, 1, 2); reads only, no side effect */
        qemu_log_mask(LOG_GUEST_ERROR, "%s: read of reserved register "
                      "0x%02x: 0\n", __func__, ptr);
        return 0;
    }
    return *r;
}

static void tca6424_write_reg(TCA6424State *s, unsigned ptr, uint8_t val)
{
    uint8_t *r = tca6424_reg(s, ptr);

    if (s->in_reset) {
        return;     /* 8.5.2: held in reset while RESET is low */
    }
    if (!r) {
        qemu_log_mask(LOG_GUEST_ERROR, "%s: write 0x%02x to %s register "
                      "0x%02x ignored\n", __func__, val,
                      (ptr & 3) == 3 ? "reserved" : "input", ptr);
        return;
    }
    *r = val;
    tca6424_update(s);
}

static void tca6424_step(TCA6424State *s)
{
    if (s->ai) {
        uint8_t low = s->pointer & 3;

        /* SCPS193D §8.6.1: bits 1:0 step through the bank's 3 registers */
        s->pointer = (s->pointer & ~3) | (low >= 2 ? 0 : low + 1);
    }
}

static int tca6424_event(I2CSlave *i2c, enum i2c_event event)
{
    TCA6424State *s = TCA6424(i2c);

    if (event == I2C_START_SEND) {
        s->cmd_next = true;
    }
    return 0;
}

static uint8_t tca6424_recv(I2CSlave *i2c)
{
    TCA6424State *s = TCA6424(i2c);
    uint8_t val = tca6424_read_reg(s, s->pointer);

    trace_tca6424_read(s->pointer, val);
    tca6424_step(s);
    return val;
}

static int tca6424_send(I2CSlave *i2c, uint8_t data)
{
    TCA6424State *s = TCA6424(i2c);

    if (s->cmd_next) {
        s->cmd_next = false;
        s->ai = data & TCA6424_CMD_AI;
        s->pointer = data & TCA6424_PTR_MASK;
        if (data & 0x70) {
            qemu_log_mask(LOG_GUEST_ERROR, "%s: command 0x%02x has bits "
                          "6:4 set, taken as 0x%02x\n", __func__, data,
                          data & (TCA6424_CMD_AI | TCA6424_PTR_MASK));
        }
        trace_tca6424_command(data);
        return 0;
    }
    trace_tca6424_write(s->pointer, data);
    tca6424_write_reg(s, s->pointer, data);
    tca6424_step(s);
    return 0;
}

static void tca6424_set_input(void *opaque, int line, int level)
{
    TCA6424State *s = opaque;
    uint8_t bit = BIT(line & 7);

    if (level) {
        s->ext[line / 8] |= bit;
    } else {
        s->ext[line / 8] &= ~bit;
    }
    tca6424_update(s);
}

static void tca6424_reset_hold(Object *obj, ResetType type)
{
    TCA6424State *s = TCA6424(obj);

    for (int i = 0; i < TCA6424_NR_PORTS; i++) {
        s->output[i] = 0xff;
        s->polarity[i] = 0x00;
        s->config[i] = 0xff;
    }
    s->pointer = 0;
    s->ai = true;
    s->cmd_next = false;
    for (int i = 0; i < TCA6424_NR_PORTS; i++) {
        s->snap[i] = (tca6424_pins(s) >> (8 * i)) & 0xff;
    }
}

static void tca6424_reset_exit(Object *obj, ResetType type)
{
    tca6424_update(TCA6424(obj));
}

/* RESET (8.5.2), active low: the registers at their defaults while low */
static void tca6424_set_reset(void *opaque, int n, int level)
{
    TCA6424State *s = opaque;

    s->in_reset = !level;
    if (!level) {
        tca6424_reset_hold(OBJECT(s), RESET_TYPE_COLD);
        tca6424_update(s);
    }
}

static void tca6424_init(Object *obj)
{
    TCA6424State *s = TCA6424(obj);

    qdev_init_gpio_in(DEVICE(obj), tca6424_set_input, TCA6424_NR_LINES);
    qdev_init_gpio_out(DEVICE(obj), s->out, TCA6424_NR_LINES);
    qdev_init_gpio_out_named(DEVICE(obj), &s->int_out, "int", 1);
    qdev_init_gpio_in_named(DEVICE(obj), tca6424_set_reset, "reset", 1);
    /* HW-VERIFY(board): every pin of the EVM's I/O expanders that is configured as an input reads 1, since nothing on the modelled board drives the lines (exp2 TCA6424 at main_i2c0 0x22, exp1 TCA6416 at main_i2c0 0x20, exp3 to exp5 TCA6408 at main_i2c3, 4 and 5 0x20; on the SK-AM69 exp1 at main_i2c0 0x21 and exp2 at main_i2c1 0x21), and their outputs switch nothing; TI: silent on the levels (the device trees give line names and hogs; the schematics, with the pull resistors and what each line is tied to, are not held); check: under TI's Linux on the EVM i2ctransfer -f -y 3 w1@0x22 0x80 r3 (the TCA6424's three input ports with auto-increment; main_i2c0 is bus 3) and i2ctransfer -f -y 3 w1@0x20 0x00 r2 for exp1: bits that read 0 on input pins are lines the board pulls low (presence detects, power-good signals) that the model shows high */
    /* Undriven inputs read high; the first update sends the levels. */
    memset(s->ext, 0xff, sizeof(s->ext));
    s->level = 0;
}

static bool tca6424_int_needed(void *opaque)
{
    return true;
}

static const VMStateDescription vmstate_tca6424_int = {
    .name = TYPE_TCA6424 "/int",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = tca6424_int_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8_ARRAY(snap, TCA6424State, TCA6424_NR_PORTS),
        VMSTATE_BOOL(in_reset, TCA6424State),
        VMSTATE_END_OF_LIST()
    }
};

static const VMStateDescription vmstate_tca6424 = {
    .name = TYPE_TCA6424,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_I2C_SLAVE(parent_obj, TCA6424State),
        VMSTATE_UINT8_ARRAY(output, TCA6424State, TCA6424_NR_PORTS),
        VMSTATE_UINT8_ARRAY(polarity, TCA6424State, TCA6424_NR_PORTS),
        VMSTATE_UINT8_ARRAY(config, TCA6424State, TCA6424_NR_PORTS),
        VMSTATE_UINT8_ARRAY(ext, TCA6424State, TCA6424_NR_PORTS),
        VMSTATE_UINT8(pointer, TCA6424State),
        VMSTATE_BOOL(ai, TCA6424State),
        VMSTATE_BOOL(cmd_next, TCA6424State),
        VMSTATE_UINT32(level, TCA6424State),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_tca6424_int,
        NULL
    }
};

static void tca6424_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    I2CSlaveClass *k = I2C_SLAVE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    k->event = tca6424_event;
    k->recv = tca6424_recv;
    k->send = tca6424_send;
    rc->phases.hold = tca6424_reset_hold;
    rc->phases.exit = tca6424_reset_exit;
    dc->vmsd = &vmstate_tca6424;
    dc->desc = "TI TCA6424 24-bit I2C I/O expander";
}

static const TypeInfo tca6424_types[] = {
    {
        .name          = TYPE_TCA6424,
        .parent        = TYPE_I2C_SLAVE,
        .instance_size = sizeof(TCA6424State),
        .instance_init = tca6424_init,
        .class_init    = tca6424_class_init,
    },
};

DEFINE_TYPES(tca6424_types)
