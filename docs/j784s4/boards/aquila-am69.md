<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Toradex Aquila AM69 (`aquila-am69-dev`, `aquila-am69-clover`)

Toradex's Aquila AM69 is a system on module with an AM69 (J784S4 die). Two machines model it on its carriers:
`aquila-am69-dev` on the Aquila Development Board and `aquila-am69-clover` on the Clover carrier. Both are child
types of the abstract `aquila-am69` (the module; not selectable), itself a child of [`j784s4-evm`](evm.md), so all
EVM properties and boot paths work. The parts follow Toradex's device trees in mainline Linux
(`k3-am69-aquila.dtsi`, `-dev.dts`, `-clover.dts`).

## Machine and parts

- `-M aquila-am69-dev` or `-M aquila-am69-clover`: eight Cortex-A72 cores, RAM 8 GiB by default (the smallest
  module). 16 or 32 GiB need `-m` with a memory backend that does not reserve its size:
  `-object memory-backend-ram,id=ram,size=32G,reserve=off -machine aquila-am69-dev,memory-backend=ram`.
- `part=`: the AM69 set, `tda4vh88` (default), `am69a98`, `am69a78`, `am6958`
  ([the SoC overview](../soc/overview.md#machines-and-parts)).
- `hw-cfg=<0..0x1f>|auto` (default `auto`): the module's hardware-configuration straps, pull-ups on wkup_gpio0
  lines 82-86 that Toradex's U-Boot reads to size the DDR. `auto` follows `-m`: 8 GiB 0x02, 16 GiB 0x03, otherwise
  0x00 (32 GiB). The strap pins become inputs once MCU_ADC1_CTRL (0x40F0_40B4) bit 16 is set, as U-Boot does.

## What the module carries (both machines)

| Where | Part | Chip page |
|---|---|---|
| wkup_i2c0 0x48, nINT to main_gpio0 line 0 | TPS6594 PMIC-A, with the V1.1 module's rail settings (BUCK5 3.3 V, LDO2 2.5 V) | [tps6594](../chips/tps6594.md) |
| wkup_i2c0 0x40, 0x43 | TPS62873 step-down converters | [tps6287x](../chips/tps6287x.md) |
| wkup_i2c0 0x50 (`/machine/board-eeprom`) | 24C02 EEPROM, 256 bytes, blank (Toradex keeps its config block in the eMMC) | [eeprom-24cxx](../chips/eeprom-24cxx.md) |
| wkup_i2c0 0x21 (`/machine/som-gpio`) | TCA6408 GPIO expander | [tca6416](../chips/tca6416.md) |
| wkup_i2c0 0x32 (`/machine/som-rtc`) | Epson RX8130 RTC | [rx8130](../chips/rx8130.md) |
| wkup_i2c0 0x4f (`/machine/som-temp`) | TMP1075 temperature sensor | [tmp1075](../chips/tmp1075.md) |
| MCU CPSW2G port 1, MDIO 0 (eth0) | DP83867 Ethernet PHY | [dp83867](../chips/dp83867.md) |
| CPSW9G port 8, SGMII, MDIO 4 (eth1) | A generic 10/100/1000BASE-T PHY (Toradex's tree names no part; `cpsw9g-port8-phy=` changes it) | [generic-phy](../chips/generic-phy.md) |
| OSPI0 CS0 | NOR flash, the EVM's S28HS512T (part not named by Toradex) | [ospi-flash](../chips/ospi-flash.md) |
| main_sdhci0, main_sdhci1 | eMMC (`-drive if=sd,index=0`), SD (`-drive if=sd,index=1`) | [mmc block](../blocks/mmc/model.md) |

## The carriers

| Where | Part | Dev | Clover | Chip page |
|---|---|---|---|---|
| mcu_i2c0 0x57 (`/machine/carrier-eeprom`) | 24C02 EEPROM, blank | yes | yes | [eeprom-24cxx](../chips/eeprom-24cxx.md) |
| mcu_i2c0 0x4f (`/machine/carrier-temp`) | TMP1075 | yes | yes | [tmp1075](../chips/tmp1075.md) |
| main_i2c0 0x70 (`/machine/dsi-mux`) | PCA9543 I2C mux | yes | no | [pca9543](../chips/pca9543.md) |

Not created: the EVM's GPIO expanders and OSPI1 flash, PHYs on CPSW9G ports 1-7 and on main CPSW1. Ethernet
`-nic` order is the EVM's: the first is MCU CPSW2G, the tenth CPSW9G port 8.

## Boot and run

Toradex's BSP (the Reference Minimal Image) runs unmodified: the module's tiboot3 on the MCU R5F through TI's
system firmware, Toradex's U-Boot, `bootflow scan` and the boot script from the eMMC to the systemd login. The
eMMC image holds tiboot3, tispl and U-Boot in its first boot partition as Toradex's update scripts write them, the
rest of the BSP in the user area, and a module config block, as a factory module has. The functional tests below
build such an image and show the full command line. Direct kernel boot (`-kernel`, `-dtb` with
`k3-am69-aquila-dev.dtb`) works as on the EVM ([boot](../soc/boot.md)). On the Clover carrier U-Boot needs
`fdt_board=clover` set at its prompt, since the carrier has no config block.

## Tests

- qtest `aquila-am69-test`: the straps (`hw-cfg`), MCU_ADC1_CTRL, the PMIC, the module's I2C parts and each
  carrier's ([board tests](tests.md#aquila-am69-test)); the chips' own tests `rx8130-test`, `tmp1075-test`.
- Functional tests `tests/functional/aarch64/test_aquila_am69.py` (Dev) and `test_aquila_am69_clover.py`
  (Clover): Toradex's BSP from tiboot3 to a root login, the device tree's compatible, PHYs and MAC addresses.

## Limits

- The straps read the same whether MCU_ADC1_CTRL bit 16 is set or not: TI's documents give no pin level while the
  input path is off.
- The RTC's and temperature sensors' interrupt outputs are not connected (Toradex's trees wire none).
- Not modelled, silent on their bus: the fan controller, audio codec, current monitor and USB-C controller on the
  carriers, Clover's SPI TPM, the module's TPM; PCIe (USB bridge, Wi-Fi), DisplayPort, the CAN transceivers.

## Source

`hw/arm/j784s4-aquila-am69.c` (module), `hw/arm/j784s4-aquila-am69-dev.c` (Development Board and the carriers'
EEPROM), `hw/arm/j784s4-aquila-am69-clover.c` (Clover); the base in `hw/arm/j784s4-evm.c`.
