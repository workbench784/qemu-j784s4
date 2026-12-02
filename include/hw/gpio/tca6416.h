/*
 * TI TCA6416(A) 16-bit and TCA6408(A) 8-bit I2C I/O expanders
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_GPIO_TCA6416_H
#define HW_GPIO_TCA6416_H

#include "hw/i2c/i2c.h"
#include "qom/object.h"

#define TYPE_TCA6416 "tca6416"
#define TYPE_TCA6408 "tca6408"
OBJECT_DECLARE_TYPE(TCA6416State, TCA6416Class, TCA6416)

#define TCA6416_MAX_PORTS   2
#define TCA6416_MAX_LINES   (TCA6416_MAX_PORTS * 8)

struct TCA6416State {
    I2CSlave parent_obj;

    uint8_t output[TCA6416_MAX_PORTS];
    uint8_t polarity[TCA6416_MAX_PORTS];
    uint8_t config[TCA6416_MAX_PORTS];  /* 1: input, 0: output */
    uint8_t ext[TCA6416_MAX_PORTS];     /* level the board drives in */
    uint8_t pointer;                    /* register address */
    bool cmd_next;                      /* next byte written is a command */
    uint16_t level;                     /* last pin levels sent out */

    uint8_t snap[TCA6416_MAX_PORTS];   /* inputs as last read (INT reference) */
    bool in_reset;                      /* RESET pin low */
    qemu_irq int_out;                   /* INT, active low ("int") */
    qemu_irq out[TCA6416_MAX_LINES];
};

struct TCA6416Class {
    I2CSlaveClass parent_class;
    uint8_t nports;                     /* 2: TCA6416, 1: TCA6408 */
};

#endif /* HW_GPIO_TCA6416_H */
