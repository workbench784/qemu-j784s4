/*
 * gpio-spi: an SPI master bit-banged on GPIO lines, with an SSI bus
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * New in this project: a board device with GPIO in-lines for the lines
 * the SoC drives and a GPIO out-line for the one it reads, wired by
 * -device gpio-wire (hw/core/gpio-wire.c). The master's
 * side is the one Linux bit-bangs (drivers/spi/spi-gpio.c over
 * drivers/spi/spi-bitbang-txrx.h): per bit, in mode 0 (CPHA 0) it puts
 * MOSI, raises SCLK, reads MISO, lowers SCLK; in mode 1 (CPHA 1) it raises
 * SCLK, puts MOSI, lowers SCLK, reads MISO. The SPI modes are Motorola's
 * (CPOL: the idle level of SCLK; CPHA 0: the data is sampled on the
 * leading edge, CPHA 1: on the trailing edge).
 *
 * Behaviour
 * ---------
 * - Chip selects are active low. A level on "cs" N is passed on to the
 *   SSI_GPIO_CS input of the peripheral at cs=N on the bus (looked up at
 *   each change, so a peripheral may be added by -device after this one);
 *   peripherals at an index >= num-cs are held deselected.
 * - On each sampling edge of SCLK (the leading edge with cpha=off, the
 *   trailing edge with cpha=on) while a chip select is low, one
 *   ssi_transfer() carries the MOSI level as a 1-bit word, and the bit the
 *   peripheral returns is driven on "miso" at once: the master, which
 *   reads MISO after that edge, sees the bit the peripheral shifted out
 *   for this clock. So a peripheral on this bus must take 1-bit words (a
 *   peripheral model with a word-size property is set to 1, e.g.
 *   word-bits=1).
 * - MISO keeps the last bit driven while no chip select is low (QEMU
 *   lines have no high-impedance state).
 * - The levels the board drives in are board state: device reset leaves
 *   them, and at reset exit the chip-select levels are sent to the
 *   peripherals again (an SSI peripheral's CS input is not reset with it).
 *   Before the board drives them: SCLK at the CPOL level, MOSI 0, every
 *   chip select high (deselected).
 *
 * Interfaces
 * ----------
 * - GPIO in "sclk" (1), "mosi" (1), "cs" (num-cs); GPIO out "miso" (1).
 * - The SSI bus: named by "bus-name", else "<id>.0" (-device gpio-spi,
 *   id=X makes bus X.0; peripherals: -device <part>,bus=X.0,cs=N).
 * - A sysbus device without MMIO or IRQs: -device finds a bus= only on
 *   the system bus tree (qbus_find() in system/qdev-monitor.c), so the
 *   bridge sits on the system bus to make its SSI bus reachable, and the
 *   machine must allow it as a dynamic sysbus device
 *   (machine_class_allow_dynamic_sysbus_dev(); j784s4-evm does). It is
 *   reset with the system bus.
 * - Properties num-cs (1-8, default 1), cpol, cpha (default off: mode 0).
 *
 * Not modelled
 * ------------
 * - Words wider than one bit (a bit-banged bus has no word size), LSB
 *   first, 3-wire (MOSI as a bidirectional line), active-high chip
 *   selects, timing (any speed works).
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/core/irq.h"
#include "hw/core/qdev.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/resettable.h"
#include "hw/ssi/gpio-spi.h"
#include "migration/vmstate.h"
#include "qom/object.h"
#include "trace.h"

/* the SSI_GPIO_CS input of peripheral @dev, or NULL if it has none */
static qemu_irq gpio_spi_cs_line(DeviceState *dev)
{
    if (!object_property_find(OBJECT(dev), SSI_GPIO_CS "[0]")) {
        return NULL;
    }
    return qdev_get_gpio_in_named(dev, SSI_GPIO_CS, 0);
}

static void gpio_spi_send_cs(GpioSpiState *s, DeviceState *dev)
{
    SSIPeripheral *p = SSI_PERIPHERAL(dev);
    qemu_irq line = gpio_spi_cs_line(dev);
    bool level = p->cs_index < s->num_cs ? s->cs[p->cs_index] : true;

    if (line) {
        qemu_set_irq(line, level);
    }
}

static bool gpio_spi_selected(GpioSpiState *s)
{
    for (int i = 0; i < s->num_cs; i++) {
        if (!s->cs[i]) {
            return true;
        }
    }
    return false;
}

static void gpio_spi_set_sclk(void *opaque, int n, int level)
{
    GpioSpiState *s = opaque;
    bool old = s->sclk;
    bool leading, sample;
    uint32_t r;

    s->sclk = level;
    if (s->sclk == old) {
        return;
    }
    leading = s->sclk != s->cpol;
    sample = s->cpha ? !leading : leading;
    if (!sample || !gpio_spi_selected(s)) {
        return;
    }
    r = ssi_transfer(s->bus, s->mosi) & 1;
    trace_gpio_spi_bit(s->mosi, r);
    s->miso = r;
    qemu_set_irq(s->miso_out, r);
}

static void gpio_spi_set_mosi(void *opaque, int n, int level)
{
    GpioSpiState *s = opaque;

    s->mosi = level;
}

static void gpio_spi_set_cs(void *opaque, int n, int level)
{
    GpioSpiState *s = opaque;
    DeviceState *dev;

    if (s->cs[n] == !!level) {
        return;
    }
    s->cs[n] = level;
    trace_gpio_spi_cs(n, level);
    dev = ssi_get_cs(s->bus, n);
    if (dev) {
        gpio_spi_send_cs(s, dev);
    }
}

static void gpio_spi_reset_exit(Object *obj, ResetType type)
{
    GpioSpiState *s = GPIO_SPI(obj);
    BusChild *kid;

    QTAILQ_FOREACH(kid, &BUS(s->bus)->children, sibling) {
        gpio_spi_send_cs(s, kid->child);
    }
}

static void gpio_spi_realize(DeviceState *dev, Error **errp)
{
    GpioSpiState *s = GPIO_SPI(dev);

    if (s->num_cs < 1 || s->num_cs > GPIO_SPI_MAX_CS) {
        error_setg(errp, "gpio-spi: num-cs must be 1-%d", GPIO_SPI_MAX_CS);
        return;
    }
    s->sclk = s->cpol;
    s->mosi = false;
    s->miso = false;
    for (int i = 0; i < GPIO_SPI_MAX_CS; i++) {
        s->cs[i] = true;
    }
    qdev_init_gpio_in_named(dev, gpio_spi_set_sclk, "sclk", 1);
    qdev_init_gpio_in_named(dev, gpio_spi_set_mosi, "mosi", 1);
    qdev_init_gpio_in_named(dev, gpio_spi_set_cs, "cs", s->num_cs);
    qdev_init_gpio_out_named(dev, &s->miso_out, "miso", 1);
    /* NULL: the bus is "<id>.0" */
    s->bus = ssi_create_bus(dev, s->bus_name);
}

static const VMStateDescription vmstate_gpio_spi = {
    .name = TYPE_GPIO_SPI,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(sclk, GpioSpiState),
        VMSTATE_BOOL(mosi, GpioSpiState),
        VMSTATE_BOOL_ARRAY(cs, GpioSpiState, GPIO_SPI_MAX_CS),
        VMSTATE_BOOL(miso, GpioSpiState),
        VMSTATE_END_OF_LIST()
    }
};

static const Property gpio_spi_props[] = {
    DEFINE_PROP_STRING("bus-name", GpioSpiState, bus_name),
    DEFINE_PROP_UINT8("num-cs", GpioSpiState, num_cs, 1),
    DEFINE_PROP_BOOL("cpol", GpioSpiState, cpol, false),
    DEFINE_PROP_BOOL("cpha", GpioSpiState, cpha, false),
};

static void gpio_spi_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->desc = "SPI master bit-banged on GPIO lines (an SSI bus)";
    dc->realize = gpio_spi_realize;
    dc->vmsd = &vmstate_gpio_spi;
    /* a board part made by -device (sysbus devices default to false) */
    dc->user_creatable = true;
    rc->phases.exit = gpio_spi_reset_exit;
    set_bit(DEVICE_CATEGORY_MISC, dc->categories);
    device_class_set_props(dc, gpio_spi_props);
}

static const TypeInfo gpio_spi_info = {
    .name = TYPE_GPIO_SPI,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(GpioSpiState),
    .class_init = gpio_spi_class_init,
};

static void gpio_spi_register_types(void)
{
    type_register_static(&gpio_spi_info);
}

type_init(gpio_spi_register_types)
