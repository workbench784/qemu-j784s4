/*
 * Toradex Aquila AM69 SoM on the Aquila Development Board: aquila-am69-dev
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Board page: docs/j784s4/boards/aquila-am69.md.
 * - The carrier: mainline Linux v7.3 arch/arm64/boot/dts/ti/
 *   k3-am69-aquila-dev.dts (the BSP 7.8.0 b17's k3-am69-aquila-dev.dtb):
 *   main_uart8 the console; main_i2c0: an "nxp,pca9543" mux at 0x70 (the
 *   two DSI connectors' I2C); mcu_i2c0: AMC6821 fan 0x18, WM8904 codec
 *   0x1a, INA226 0x41, TMP1075 0x4f, PTN5110 TCPC 0x52, carrier_eeprom
 *   "st,24c02" at 0x57; main_cpsw0 port 8 to ethernet-phy@4 (interrupt
 *   main_gpio0 44), serdes2 and serdes4 enabled; ospi0 a 4-bit
 *   "jedec,spi-nor".
 * - Toradex's U-Boot (aquila-am69 env): fdt_board=dev, fdtfile
 *   k3-am69-aquila${variant}-${fdt_board}.dtb.
 *
 * What it does
 * ------------
 * The aquila-am69 SoM (hw/arm/j784s4-aquila-am69.c) plus the carrier's
 * modelled parts: the PCA9543 at main_i2c0 0x70 (/machine/dsi-mux), a
 * blank (0xff) 256-byte 24C02 at mcu_i2c0 0x57 (/machine/carrier-eeprom;
 * Toradex's carrier config block is not made, U-Boot prints "MISSING
 * TORADEX CARRIER CONFIG BLOCKS") and the TMP1075 temperature sensor at
 * mcu_i2c0 0x4f (/machine/carrier-temp, hw/sensor/tmp1075.c; its ALERT
 * output is left unconnected: temperature-sensor@4f has no interrupts
 * property in either carrier's dts or BSP dtb). The fan, codec, power
 * monitor and TCPC are not modelled (NACK).
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "hw/i2c/i2c.h"
#include "hw/i2c/i2c_mux_pca954x.h"
#include "hw/nvram/eeprom_at24c.h"
#include "hw/sensor/tmp1075.h"
#include "hw/i2c/ti_k3_i2c.h"
#include "j784s4-evm.h"

/* The carrier EEPROM at mcu_i2c0 0x57, blank (both carriers) */
void j784s4_aquila_carrier_eeprom(J784S4EvmMachineState *s, Error **errp)
{
    static uint8_t blank[256];
    I2CBus *mcu_i2c0 = ti_k3_i2c_bus(s->soc.i2c[7]);
    I2CSlave *ee;

    memset(blank, 0xff, sizeof(blank));     /* erased, as delivered */
    ee = at24c_eeprom_new_rom(0x57, sizeof(blank), blank, sizeof(blank));

    object_property_add_child(OBJECT(s), "carrier-eeprom", OBJECT(ee));
    i2c_slave_realize_and_unref(ee, mcu_i2c0, errp);
}

/* The carrier TMP1075 at mcu_i2c0 0x4f, ALERT not connected (both) */
void j784s4_aquila_carrier_temp(J784S4EvmMachineState *s, Error **errp)
{
    I2CSlave *temp = i2c_slave_new(TYPE_TMP1075, 0x4f);

    object_property_add_child(OBJECT(s), "carrier-temp", OBJECT(temp));
    i2c_slave_realize_and_unref(temp, ti_k3_i2c_bus(s->soc.i2c[7]), errp);
}

static void aquila_am69_dev_init(J784S4EvmMachineState *s, Error **errp)
{
    I2CSlave *mux = i2c_slave_new(TYPE_PCA9543, 0x70);

    j784s4_aquila_som_init(s, errp);
    if (*errp) {
        return;
    }
    object_property_add_child(OBJECT(s), "dsi-mux", OBJECT(mux));
    if (!i2c_slave_realize_and_unref(mux, ti_k3_i2c_bus(s->soc.i2c[0]),
                                     errp)) {
        return;
    }
    j784s4_aquila_carrier_eeprom(s, errp);
    if (*errp) {
        return;
    }
    j784s4_aquila_carrier_temp(s, errp);
}

static void aquila_am69_dev_class_init(ObjectClass *oc, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->desc = "Toradex Aquila AM69 on the Aquila Development Board "
               "(AM69A = J784S4, 8 Cortex-A72)";
}

static void aquila_am69_dev_instance_init(Object *obj)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    s->aquila_carrier = 0;
    s->board_init = aquila_am69_dev_init;
}

static const TypeInfo aquila_am69_dev_machine_types[] = {
    {
        .name = TYPE_AQUILA_AM69_DEV_MACHINE,
        .parent = TYPE_AQUILA_AM69_MACHINE,
        .instance_init = aquila_am69_dev_instance_init,
        .class_init = aquila_am69_dev_class_init,
    },
};

DEFINE_TYPES(aquila_am69_dev_machine_types)
