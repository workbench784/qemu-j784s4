/*
 * TI SK-AM69 starter kit (AM69A, the J784S4 die, 8 Cortex-A72): am69-sk
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Board page: docs/j784s4/boards/am69-sk.md.
 * - The board: TI ti-linux-kernel 11.02.18 arch/arm64/boot/dts/ti/
 *   k3-am69-sk.dts (the source of the SDK 11.02.02.05 rootfs's
 *   k3-am69-sk.dtb): memory@80000000 32 GiB as 2 GiB at 0x8000_0000 and
 *   30 GiB at 0x8_8000_0000; stdout serial2 = main_uart8; eMMC on
 *   main_sdhci0, SD on main_sdhci1 (vmmc from exp1 line 2,
 *   GPIO_uSD_PWR_EN); one OSPI0 flash (jedec,spi-nor), no OSPI1, no
 *   UFS; MCU CPSW2G port 1 only, rgmii-rxid to mcu_phy0 at MDIO 0 (a
 *   DP83867, ti,* DP83867 properties); wkup_i2c0: eeprom@51
 *   "atmel,24c512" (AT24C512C), pmic@48 "ti,tps6594-q1" with its
 *   interrupt on wkup_gpio0 line 83, tps62873 at 0x40/0x43; main_i2c0:
 *   exp1 "ti,tca6416" at 0x21; main_i2c1: exp2 "ti,tca6408" at 0x21 and
 *   an "nxp,pca9543" camera mux at 0x70.
 * - TI U-Boot 11.02.18: am69_sk_{a72,r5}_defconfig include the J784S4
 *   EVM's (the same board/ti/j784s4/evm.c, no board detection), only the
 *   dtbs and the DDR timing dtsi differ, and U-Boot's dtb describes the
 *   same 32 GiB (uboot_ram_size).
 *
 * What it does
 * ------------
 * A child type of j784s4-evm (hw/arm/j784s4-evm.c, the state in
 * j784s4-evm.h), with all its properties and boot paths. Instead of the
 * EVM's parts:
 * - board ID EEPROM at wkup_i2c0 0x51, 64 KiB, TI's K3 records with the
 *   name "AM69-SK" (invented: TI's U-Boot matches no AM69 name, the
 *   format and the other records are the EVM's of TI's SPRUJ62 Table
 *   3-6: four DDR_INFO and a MAC_INFO record, j784s4_evm_board_eeprom_fill());
 * - PMIC-A's nINT to wkup_gpio0 line 83 (EVM: 39);
 * - no exp2 TCA6424 at main_i2c0 0x22; exp1 TCA6416 at main_i2c0 0x21,
 *   exp2 TCA6408 at main_i2c1 0x21, PCA9543 at main_i2c1 0x70 (this
 *   file, /machine/exp1, /machine/exp2, /machine/cam-mux);
 * - no flash on OSPI1. OSPI0 keeps the EVM's s28hs512t (the SK's part
 *   is not in the dts; ospi0-flash= changes it).
 * Default RAM 4 GiB (2 + 2 GiB in the DT's two banks); the board's 32
 * GiB needs -m 32G with a reserve=off memory backend, as on the EVM.
 *
 * Left as on the EVM, harmless (written down in docs/j784s4/boards/am69-sk.md):
 * the main CPSW1 and CPSW9G PHYs (the SK's dtb enables neither MAC),
 * the eMMC and SD attachment (-drive if=sd,index=0/1).
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "hw/i2c/i2c.h"
#include "hw/i2c/i2c_mux_pca954x.h"
#include "hw/i2c/ti_k3_i2c.h"
#include "hw/gpio/tca6416.h"
#include "j784s4-evm.h"

#define AM69_SK_BOARD_EEPROM_SIZE   (64 * KiB)

void j784s4_am69sk_init(J784S4EvmMachineState *s, Error **errp)
{
    I2CBus *main_i2c0 = ti_k3_i2c_bus(s->soc.i2c[0]);
    I2CBus *main_i2c1 = ti_k3_i2c_bus(s->soc.i2c[1]);
    I2CSlave *exp1 = i2c_slave_new(TYPE_TCA6416, 0x21);
    I2CSlave *exp2 = i2c_slave_new(TYPE_TCA6408, 0x21);
    I2CSlave *mux = i2c_slave_new(TYPE_PCA9543, 0x70);

    object_property_add_child(OBJECT(s), "exp1", OBJECT(exp1));
    if (!i2c_slave_realize_and_unref(exp1, main_i2c0, errp)) {
        return;
    }
    object_property_add_child(OBJECT(s), "exp2", OBJECT(exp2));
    if (!i2c_slave_realize_and_unref(exp2, main_i2c1, errp)) {
        return;
    }
    object_property_add_child(OBJECT(s), "cam-mux", OBJECT(mux));
    i2c_slave_realize_and_unref(mux, main_i2c1, errp);
}

static void am69_sk_machine_class_init(ObjectClass *oc, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->desc = "TI SK-AM69 starter kit (AM69A = J784S4, 8 Cortex-A72)";
    mc->default_ram_size = 4 * GiB;
}

static void am69_sk_instance_init(Object *obj)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    s->am69sk = true;
    s->skip_evm_exp2 = true;
    /* HW-VERIFY(board): the SK-AM69's OSPI0 flash is the EVM's Cypress S28HS512T (64 MiB, JEDEC ID 34 5b 1a); TI: k3-am69-sk.dts says only jedec,spi-nor for the flash on OSPI0, and no document held names the part; check: under TI's Linux on an SK-AM69 read /sys/bus/spi/devices/spi0.0/spi-nor/jedec_id and partname; 345b1a... and s28hs512t mean the model is right, another part goes into ospi0-flash= */
    s->skip_evm_ospi1 = true;
    s->board_eeprom_addr = 0x51;
    s->board_eeprom_size = AM69_SK_BOARD_EEPROM_SIZE;
    /* HW-VERIFY(board): the SK-AM69's board ID EEPROM (AT24C512C at wkup_i2c0 0x51) holds TI's K3 board ID records in the EVM's layout and with the EVM's record values (SPRUJ62 Table 3-6: BOARD_ID length 0x10B, four DDR_INFO 0xC560, one MAC_INFO record) with the board name AM69-SK; TI: silent in the documents held (k3-am69-sk.dts gives only atmel,24c512 at 0x51, and TI U-Boot 11.02.18 matches no AM69 board name); check: in U-Boot on an SK-AM69 i2c dev 0 then i2c md 0x51 0.2 0x100: the magic aa 55 33 ee at offset 0 and the 16-byte name at offset 0x0a show the layout and the name to use */
    s->board_name = "AM69-SK";
    s->pmic_nint_line = 83;
    /*
     * CTS* and RTS* are wired on wkup_uart0 only (pads L37/L36,
     * wkup_uart0_pins_default in TI's k3-am69-sk.dts); main_uart8, the
     * console, and mcu_uart0 have RXD/TXD only.
     */
    /* HW-VERIFY(uart): on the SK-AM69 the CTS* input of wkup_uart0 reads active (MSR[4] = 1) with a terminal open on its USB serial port, and the CTS* of main_uart8 and mcu_uart0, which the board does not wire, read inactive; TI: k3-am69-sk.dts muxes WKUP_UART0_CTSn/RTSn and only RXD/TXD for UART8 and MCU_UART0, no schematic is held that shows what drives the pin; check: under TI's Linux on an SK-AM69 with a terminal open on each USB serial port, devmem2 0x42300018, 0x02880018 and 0x40a00018 (MSR; bit 4 set = active) */
    s->uart_cts = 1 << 11;
    /* TI's am69_sk U-Boot dtb: the same 32 GiB as the EVM's */
    s->uboot_ram_size = 32 * GiB;
}

static const TypeInfo am69_sk_machine_types[] = {
    {
        .name = TYPE_AM69_SK_MACHINE,
        .parent = TYPE_J784S4_EVM_MACHINE,
        .instance_init = am69_sk_instance_init,
        .class_init = am69_sk_machine_class_init,
    },
};

DEFINE_TYPES(am69_sk_machine_types)
