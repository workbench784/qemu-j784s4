/*
 * Toradex Aquila AM69 SoM (AM69A, the J784S4 die, 8 Cortex-A72): the
 * abstract machine aquila-am69 under aquila-am69-dev and
 * aquila-am69-clover (hw/arm/j784s4-aquila-am69-{dev,clover}.c)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Board page: docs/j784s4/boards/aquila-am69.md.
 * - The SoM: mainline Linux v7.3 arch/arm64/boot/dts/ti/k3-am69-aquila.dtsi
 *   (Toradex's; the BSP 7.8.0 b17 dtbs k3-am69-aquila-{dev,clover}.dtb
 *   carry the same nodes): memory@80000000 32 GiB in two banks
 *   (0x8000_0000 2 GiB, 0x8_8000_0000 30 GiB; U-Boot rewrites it from the
 *   straps below); stdout serial2 = main_uart8 (enabled by the carrier);
 *   eMMC on main_sdhci0, SD on main_sdhci1 (carrier); wkup_i2c0:
 *   som_gpio_expander "ti,tca6408" at 0x21, rtc "epson,rx8130" at 0x32,
 *   two "ti,tps62873" at 0x40/0x43, pmic@48 "ti,tps6594-q1" with its
 *   interrupt on main_gpio0 line 0, temperature-sensor "ti,tmp1075" at
 *   0x4f, som_eeprom "st,24c02" at 0x50; MCU CPSW2G port 1 rgmii-id to
 *   mcu_phy0 at MDIO 0 (ti,* DP83867 properties, its interrupt on
 *   wkup_gpio0 79); main_cpsw0 port 8 "sgmii" over serdes2's SGMII link
 *   (lane 3), its PHY on main_cpsw0's MDIO (the carrier: ethernet-phy@4,
 *   no compatible).
 * - Toradex's U-Boot board code, mainline U-Boot v2026.10
 *   board/toradex/aquila-am69/aquila-am69.c (Toradex's BSP 7.8.0 b17 runs
 *   their 2024.04 build of it: "U-Boot SPL 2024.04-ti-g3eafd228d8e0",
 *   "HW CFG: 0x%02x" in its tiboot3): the R5 SPL's do_board_detect() sets
 *   CTRL_MMR_CFG0_MCU_ADC1_CTRL (0x40F040B4) bit 16, then reads HW_CFG
 *   from "gpio@42110000_82".."_86" (wkup_gpio0 lines 82-86; bit n = line
 *   82 + n): bits 1:0 0x00 32 GiB, 0x01 16 GiB two ranks, 0x02 8 GiB,
 *   0x03 16 GiB; the R5 SPL patches the DDR timings and the A72 SPL the
 *   memory node from it.
 * - The pins: TDA4VH data sheet SPRSP79D Table 5-1 (downloads/
 *   ti-ds-tda4vh): WKUP_GPIO0_82-86 are mux mode 7 of MCU_ADC1_AIN3-7
 *   (balls W37, AA37, W33, U33, Y36; WKUP_PADCONFIG_88-92). TI's register
 *   workbook sheet 76 l.46672: MCU_ADC1_CTRL bit 16 GPI_MODE_EN "Enables
 *   MCU_ADC1 data pins to be used as general purpose inputs" (R/W, the
 *   model's CTRL_MMR stores it, ti-j784s4-ctrlmmr-stubs.c.inc).
 *
 * What it does
 * ------------
 * A child type of j784s4-evm with all its properties and boot paths
 * (tiboot3=, tispl=, -kernel). Instead of the EVM's parts:
 * - hw-cfg=<0..31>|auto (default auto): the straps, as board pull-ups on
 *   wkup_gpio0 lines 82-86 (the SoC's wkup-gpio0-pull-up-hi bits 18-22);
 *   auto picks the RAM straps of -m: 8 GiB 0x02, 16 GiB 0x03, else 0x00.
 *   GPI_MODE_EN is stored but does not gate the pins: the straps read
 *   the same with it clear (a limit, docs/j784s4/boards/aquila-am69.md).
 * - default RAM 8 GiB (the smallest Aquila AM69 SoM, so that auto gives
 *   a consistent 8 GiB chain); -m 16G or 32G for the others.
 * - wkup_i2c0: PMIC-A TPS6594 at 0x48 as on the EVM but its nINT on
 *   main_gpio0 line 0; a blank (0xff) 256-byte 24C02 at 0x50 (Toradex
 *   keeps its config block in the eMMC's boot0, not here; nothing of
 *   TI's board ID format); a TCA6408 at 0x21 (/machine/som-gpio); the
 *   Epson RX8130 RTC at 0x32 (/machine/som-rtc, hw/rtc/rx8130.c) and a
 *   TMP1075 temperature sensor at 0x4f (/machine/som-temp,
 *   hw/sensor/tmp1075.c). Their /IRQ and ALERT outputs are left
 *   unconnected: rtc@32 and temperature-sensor@4f have no interrupts
 *   property in k3-am69-aquila.dtsi nor in the BSP's dtbs (decompiled
 *   2026-11-29). The dtsi does define a pin group "RTC_IRQ#"
 *   (pinctrl_rtc_irq, WKUP_GPIO0_34, ball E35) that no node uses: the
 *   net exists on the SoM, but Linux does not use it, and it is not
 *   wired here. The two TPS62873 regulators (0x40, 0x43) answer: the
 *   EVM's PMIC setup this board shares creates them (hw/misc/tps6287x.c).
 * - Ethernet: MCU CPSW2G port 1 with the EVM's DP83867 at MDIO 0;
 *   CPSW9G port 8 in SGMII mode with a PHY at main_cpsw0 MDIO address 4,
 *   a generic 10/100/1000BASE-T PHY (the part is not in Toradex's dts;
 *   chosen for him, cpsw9g-port8-phy= changes it); no PHY on CPSW9G
 *   ports 1-7 or on main CPSW1. -nic order as on the EVM: the first
 *   MCU_CPSW0, the tenth CPSW9G port 8.
 * - no TCA6424 at main_i2c0 0x22, no flash on OSPI1; OSPI0 keeps the
 *   EVM's s28hs512t (the carriers' part is "jedec,spi-nor").
 * The carrier types add their parts in their own files.
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "hw/i2c/i2c.h"
#include "hw/i2c/ti_k3_i2c.h"
#include "hw/gpio/tca6416.h"
#include "hw/rtc/rx8130.h"
#include "hw/sensor/tmp1075.h"
#include "hw/net/ti-k3-cpsw.h"
#include "j784s4-evm.h"

#define AQUILA_SOM_EEPROM_SIZE  256         /* 24C02 */
#define AQUILA_ETH2_PHY_ADDR    4

void j784s4_aquila_som_init(J784S4EvmMachineState *s, Error **errp)
{
    I2CBus *wkup_i2c0 = ti_k3_i2c_bus(s->soc.i2c[9]);
    I2CSlave *gpio = i2c_slave_new(TYPE_TCA6408, 0x21);
    I2CSlave *rtc = i2c_slave_new(TYPE_RX8130, RX8130_I2C_ADDR);
    I2CSlave *temp = i2c_slave_new(TYPE_TMP1075, 0x4f);

    object_property_add_child(OBJECT(s), "som-gpio", OBJECT(gpio));
    if (!i2c_slave_realize_and_unref(gpio, wkup_i2c0, errp)) {
        return;
    }
    /* /IRQ and ALERT: no interrupt in the device tree, not connected */
    object_property_add_child(OBJECT(s), "som-rtc", OBJECT(rtc));
    if (!i2c_slave_realize_and_unref(rtc, wkup_i2c0, errp)) {
        return;
    }
    object_property_add_child(OBJECT(s), "som-temp", OBJECT(temp));
    i2c_slave_realize_and_unref(temp, wkup_i2c0, errp);
}

/* The SoM's PHYs, before the user's cpsw*-port*-* properties */
/*
 * HW-VERIFY(aquila-am69): the ETH_2 PHY at main_cpsw0 MDIO address 4 is a generic 10/100/1000BASE-T PHY (ID of the model's base-t type); TI: not TI's part, Toradex's dts gives ethernet-phy@4 without a compatible and Toradex's public documents held name no part; check: on an Aquila Development Board read MDIO address 4 registers 2 and 3 (U-Boot: mdio read ethernet@c000000 4 2; 3) and set cpsw9g-port8-phy/-phy-id to the part read
 * HW-VERIFY(aquila-am69): no PHY answers on main_cpsw0 MDIO addresses other than 4 and none on main CPSW1's; TI: silent (board detail, the dts enables only port 8); check: U-Boot "mdio list" on the board
 */
static void aquila_am69_soc_defaults(J784S4EvmMachineState *s)
{
    TIJ784S4PhyConf *p9 = s->soc.cpsw_phy[TI_J784S4_CPSW_9G];

    for (int n = 0; n < TI_J784S4_CPSW9G_PORTS - 1; n++) {
        p9[n].addr = 0xff;                  /* no PHY on the MDIO bus */
    }
    p9[7].type = TI_K3_CPSW_PHY_BASE_T;
    p9[7].addr = AQUILA_ETH2_PHY_ADDR;
    p9[7].mode = TI_K3_CPSW_MODE_SGMII;
    s->soc.cpsw_phy[TI_J784S4_CPSW_MAIN1][0].addr = 0xff;
}

static char *aquila_am69_get_hw_cfg(Object *obj, Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    return s->aquila_hw_cfg < 0 ? g_strdup("auto") :
           g_strdup_printf("0x%02x", s->aquila_hw_cfg);
}

static void aquila_am69_set_hw_cfg(Object *obj, const char *str,
                                   Error **errp)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);
    char *end;
    long val;

    if (!strcmp(str, "auto")) {
        s->aquila_hw_cfg = J784S4_EVM_HW_CFG_AUTO;
        return;
    }
    val = strtol(str, &end, 0);
    if (!*str || *end || val < 0 || val > 0x1f) {
        error_setg(errp, "hw-cfg must be auto or 0..0x1f (the straps on "
                   "wkup_gpio0 82-86; bits 1:0: 0 32 GiB, 1 16 GiB two "
                   "ranks, 2 8 GiB, 3 16 GiB)");
        return;
    }
    s->aquila_hw_cfg = val;
}

static void aquila_am69_class_init(ObjectClass *oc, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->default_ram_size = 8 * GiB;
    object_class_property_add_str(oc, "hw-cfg", aquila_am69_get_hw_cfg,
                                  aquila_am69_set_hw_cfg);
    object_class_property_set_description(oc, "hw-cfg",
        "the SoM's HW_CFG straps on wkup_gpio0 lines 82-86, 0..0x1f, or "
        "auto (default: the RAM straps of -m, 8G 0x02, 16G 0x03, else 0)");
}

/*
 * HW-VERIFY(aquila-am69): the SoM's 24C02 at wkup_i2c0 0x50 is blank (all 0xff) as delivered; TI: not TI's part, Toradex's U-Boot keeps the module config block in the eMMC (TDX_CFG_BLOCK_DEV/PART/OFFSET) and nothing public says what the EEPROM holds; check: U-Boot "i2c dev 0; i2c md 0x50 0 0x100" on a new SoM
 * HW-VERIFY(aquila-am69): the HW_CFG straps read the same on wkup_gpio0 82-86 whether MCU_ADC1_CTRL (0x40F040B4) GPI_MODE_EN is set or clear, and bits 4:2 of HW_CFG are 0; TI: workbook sheet 76 l.46672 says only that bit 16 lets the MCU_ADC1 data pins serve as plain inputs; check
: read WKUP_GPIO0 IN_DATA45 (0x42110070, bits 18-22: lines 82-86) before and after setting 0x40F040B4 bit 16, on each SoM size
 * HW-VERIFY(aquila-am69): the OSPI0 flash on the carriers is modelled as the EVM's s28hs512t; TI: not TI's part, Toradex's dts says "jedec,spi-nor" with 4-bit bus width; check: U-Boot "sf probe" on the board prints the part
 */
static void aquila_am69_instance_init(Object *obj)
{
    J784S4EvmMachineState *s = J784S4_EVM_MACHINE(obj);

    s->skip_evm_exp2 = true;
    s->skip_evm_ospi1 = true;
    s->board_eeprom_ti = false;
    s->board_eeprom_addr = 0x50;
    s->board_eeprom_size = AQUILA_SOM_EEPROM_SIZE;
    s->pmic_nint_gpio = TI_J784S4_GPIO_MAIN0;
    s->pmic_nint_line = 0;
    s->aquila_hw_cfg = J784S4_EVM_HW_CFG_AUTO;
    /*
     * The V1.1 SoM's PMIC rails that differ from the EVM's TPS6594133A
     * (k3-am69-aquila.dtsi: buck5 "+V3.3_VIO" 3.3 V, ldo2 "+V2.5_ETH" 2.5
     * V; the EVM part: 0.85 V and 3.3 V): BUCK5_VOUT_1/2 (0x16/0x17) 0xfd
     * (SLVSEA7 BUCKn_VSET: 0xab-0xff are 1.66 V + 20 mV steps), LDO2_VOUT
     * (0x24) 0x2a << 1 (0.6 V + 50 mV * (code - 4)). Toradex's U-Boot
     * 2024.04 (board/toradex/aquila-am69/aquila-am69.c
     * detect_board_variant(), branch toradex_ti-u-boot-2024.04) reads
     * BUCK5_VOUT_1: 0x41 (0.85 V) is the V1.0 SoM, whose dtb
     * (k3-am69-aquila-v1.0-*.dtb) it then loads; anything else the
     * current one.
     * HW-VERIFY(aquila-am69): the V1.1 SoM's PMIC NVM is the EVM part's (TPS6594133A, SLVUCI2A) except BUCK5_VOUT_1/2 = 0xfd (3.3 V) and LDO2_VOUT = 0x54 (2.5 V); TI: not TI's board, Toradex's dtsi gives the rail voltages only and its U-Boot only that BUCK5_VOUT_1 != 0x41; check: on a V1.1 SoM dump the PMIC, U-Boot "i2c dev 0; i2c md 0x48 0 0x100", and compare with tps6594_nvm[] (NVM_CODE_1/2 at 0x02/0x03 name the orderable)
     */
    s->pmic_nvm = "0x16=0xfd,0x17=0xfd,0x24=0x54";
    s->board_soc_defaults = aquila_am69_soc_defaults;
    /*
     * The tispl= path's warning threshold: Toradex's A72 SPL describes
     * the RAM of the straps, and auto makes those match -m; 8 GiB is the
     * smallest SoM.
     */
    s->uboot_ram_size = 8 * GiB;
}

static const TypeInfo aquila_am69_machine_types[] = {
    {
        .name = TYPE_AQUILA_AM69_MACHINE,
        .parent = TYPE_J784S4_EVM_MACHINE,
        .abstract = true,
        .instance_init = aquila_am69_instance_init,
        .class_init = aquila_am69_class_init,
    },
};

DEFINE_TYPES(aquila_am69_machine_types)
