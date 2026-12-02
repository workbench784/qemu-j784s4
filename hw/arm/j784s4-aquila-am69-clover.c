/*
 * Toradex Aquila AM69 SoM on the Clover carrier: aquila-am69-clover
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Board page: docs/j784s4/boards/aquila-am69.md.
 * - The carrier: mainline Linux v7.3 arch/arm64/boot/dts/ti/
 *   k3-am69-aquila-clover.dts (the BSP 7.8.0 b17's
 *   k3-am69-aquila-clover.dtb): main_uart8 the console; mcu_i2c0:
 *   AMC6821 fan, TMP1075 0x4f, PTN5110 TCPC, carrier_eeprom "st,24c02"
 *   at 0x57 (alias eeprom1); main_cpsw0 port 8 to ethernet-phy@4
 *   (interrupt main_gpio0 44); an "infineon,slb9670" TPM on main_spi2
 *   chip select 1; ospi0 a 4-bit "jedec,spi-nor". No PCA9543 on
 *   main_i2c0 (the Development Board's DSI mux).
 * - Toradex's U-Boot reads the carrier from its carrier config block
 *   (EEPROM 0x57); blank, its default fdt_board is dev, so a Clover boot
 *   sets fdt_board=clover at the U-Boot prompt (the functional test).
 *
 * What it does
 * ------------
 * The aquila-am69 SoM (hw/arm/j784s4-aquila-am69.c) plus a blank (0xff)
 * 256-byte 24C02 at mcu_i2c0 0x57 (/machine/carrier-eeprom) and the
 * TMP1075 temperature sensor at mcu_i2c0 0x4f (/machine/carrier-temp,
 * hw/sensor/tmp1075.c; ALERT not connected: no interrupts property in
 * the dts or the BSP dtb). The fan, TCPC and the TPM are not modelled
 * (NACK; no chip select 1 device on main_spi2).
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "j784s4-evm.h"

static void aquila_am69_clover_init(J784S4EvmMachineState *s, Error **errp)
{
    j784s4_aquila_som_init(s, errp);
    if (*errp) {
        return;
    }
    j784s4_aquila_carrier_eeprom(s, errp);
    if (*errp) {
        return;
    }
    j784s4_aquila_carrier_temp(s, errp);
}

static void aquila_am69_clover_class_init(ObjectClass *oc, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->desc = "Toradex Aquila AM69 on the Clover carrier "
               "(AM69A = J784S4, 8 Cortex-A72)";
}

static void aquila_am69_clover_instance_init(Object *obj)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    s->aquila_carrier = 1;
    s->board_init = aquila_am69_clover_init;
}

static const TypeInfo aquila_am69_clover_machine_types[] = {
    {
        .name = TYPE_AQUILA_AM69_CLOVER_MACHINE,
        .parent = TYPE_AQUILA_AM69_MACHINE,
        .instance_init = aquila_am69_clover_instance_init,
        .class_init = aquila_am69_clover_class_init,
    },
};

DEFINE_TYPES(aquila_am69_clover_machine_types)
