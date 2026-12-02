/*
 * gpio-spi: an SPI master bit-banged on GPIO lines, with an SSI bus
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * See hw/ssi/gpio-spi.c for the behaviour and the limits.
 */

#ifndef HW_SSI_GPIO_SPI_H
#define HW_SSI_GPIO_SPI_H

#include "hw/core/sysbus.h"
#include "hw/ssi/ssi.h"
#include "qom/object.h"

#define TYPE_GPIO_SPI "gpio-spi"
OBJECT_DECLARE_SIMPLE_TYPE(GpioSpiState, GPIO_SPI)

#define GPIO_SPI_MAX_CS 8

struct GpioSpiState {
    SysBusDevice parent_obj;

    SSIBus *bus;
    qemu_irq miso_out;

    /* properties */
    char *bus_name;
    uint8_t num_cs;
    bool cpol;
    bool cpha;

    /* the line levels the board drives in */
    bool sclk;
    bool mosi;
    bool cs[GPIO_SPI_MAX_CS];
    /* the level driven on MISO */
    bool miso;
};

#endif /* HW_SSI_GPIO_SPI_H */
