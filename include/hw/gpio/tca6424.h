/*
 * TI TCA6424(A) 24-bit I2C I/O expander
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * See hw/gpio/tca6424.c for the sources and the limits.
 */

#ifndef HW_GPIO_TCA6424_H
#define HW_GPIO_TCA6424_H

#include "hw/i2c/i2c.h"
#include "qom/object.h"

#define TYPE_TCA6424 "tca6424"
OBJECT_DECLARE_SIMPLE_TYPE(TCA6424State, TCA6424)

#define TCA6424_NR_PORTS    3
#define TCA6424_NR_LINES    (TCA6424_NR_PORTS * 8)

struct TCA6424State {
    I2CSlave parent_obj;

    uint8_t output[TCA6424_NR_PORTS];
    uint8_t polarity[TCA6424_NR_PORTS];
    uint8_t config[TCA6424_NR_PORTS];   /* 1: input, 0: output */
    uint8_t ext[TCA6424_NR_PORTS];      /* level the board drives in */
    uint8_t pointer;                    /* register address, 0x00-0x0f */
    bool ai;                            /* command bit 7 */
    bool cmd_next;                      /* next byte written is a command */
    uint32_t level;                     /* last pin levels sent out */

    uint8_t snap[TCA6424_NR_PORTS];   /* inputs as last read (INT reference) */
    bool in_reset;                      /* RESET pin low */
    qemu_irq int_out;                   /* INT, active low ("int") */
    qemu_irq out[TCA6424_NR_LINES];
};

#endif /* HW_GPIO_TCA6424_H */
