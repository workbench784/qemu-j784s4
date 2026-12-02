<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# TI J784S4 EVM (`j784s4-evm`)

The `j784s4-evm` machine models TI's J784S4 evaluation module (J784S4XEVM): the J784S4 SoC, its DDR and the parts
TI's board device tree places on the board. It is the base of every other machine here: `am69-sk`, the two Aquila
carriers and `j742s2-evm` are child types of it and inherit its properties and boot paths, and the example boards
([Kowalski](kowalski.md), [Rico](rico.md), [Private](private.md)) are this machine family plus a configuration file.

## Machine and parts

- `-M j784s4-evm`: eight Cortex-A72 cores (MPIDR 0x000-0x003 and 0x100-0x103), RAM 2 GiB by default, up to 32 GiB.
  The first 2 GiB sit at 0x8000_0000, the rest at 0x8_8000_0000; `ddr-layout=BASE:SIZE[+BASE:SIZE...]` sets other
  banks inside the SoC's DDR windows.
- `part=` picks the J784S4-die part the board carries: `tda4vh88` (default, the full part), `tda4ah88`, `tda4vp88`,
  `tda4ap88`, `xj784s4`. A part sets the device identity (JTAG_USER_ID) and removes the blocks it lacks; the table
  is in [the SoC overview](../soc/overview.md#machines-and-parts). An unknown name stops QEMU with the list.

## What the board carries

| Where | Part | Chip page |
|---|---|---|
| wkup_i2c0 0x48 (pages at 0x49-0x4b), nINT to wkup_gpio0 line 39 | TPS6594 PMIC-A; its watchdog page on mcu_i2c0 0x12 | [tps6594](../chips/tps6594.md) |
| wkup_i2c0 0x40, 0x43 | TPS62873 step-down converters (VDD_CPU_AVS, VDD_CORE_0V8) | [tps6287x](../chips/tps6287x.md) |
| wkup_i2c0 0x50 | Board ID EEPROM (32 KiB) holding TI's K3 board ID records | [eeprom-24cxx](../chips/eeprom-24cxx.md) |
| main_i2c0 0x20 (`exp1`), 0x22 (`exp2`) | TCA6416 and TCA6424 GPIO expanders | [tca6416](../chips/tca6416.md), [tca6424](../chips/tca6424.md) |
| main_i2c3, main_i2c4, main_i2c5 0x20 (`exp3`-`exp5`) | TCA6408 GPIO expanders | [tca6416](../chips/tca6416.md) |
| OSPI0 CS0, OSPI1 CS0 | S28HS512T and MT25QU512A NOR flash (64 MiB each) | [ospi-flash](../chips/ospi-flash.md) |
| MCU CPSW2G and main CPSW1, MDIO address 0 | DP83867 Ethernet PHYs | [dp83867](../chips/dp83867.md) |
| CPSW9G ports 5-8, MDIO 0x11, 0x12, 0x10, 0x13 | VSC8514 quad PHY (QSGMII) | [vsc8514](../chips/vsc8514.md) |
| main_sdhci0, main_sdhci1 | eMMC (`-drive if=sd,index=0`), micro SD slot (`-drive if=sd,index=1`) | [mmc block](../blocks/mmc/model.md) |

The console is main_uart8 (Linux `ttyS2`), the first serial port. Further serial ports follow in the order
mcu_uart0, wkup_uart0, main_uart0-7, main_uart9 ([uart block](../blocks/uart/model.md)).

## Boot and run

Two ways in, both described in [the boot page](../soc/boot.md):

- **Direct kernel boot.** QEMU's loader starts Linux at EL2 on CPU 0 with TI's own device tree, unmodified; there
  is no built-in tree, so `-kernel` needs `-dtb`. With TI's Processor SDK Linux for the J784S4:

  ```
  qemu-system-aarch64 -M j784s4-evm -m 2G -nographic \
      -kernel Image -dtb k3-j784s4-evm.dtb -initrd rootfs.cpio.gz \
      -append "console=ttyS2,115200n8 earlycon" \
      -drive if=sd,index=0,file=emmc.img,format=raw
  ```

  `dtbo=<file>[:<file>...]` applies TI's device-tree overlays before boot (e.g. the quad-port Ethernet expansion).
- **Firmware boot.** `tiboot3=<tiboot3.bin>` runs TI's boot chain from the first stage on the MCU R5F through
  TI's system firmware, TF-A, OP-TEE and U-Boot; `tispl=<tispl.bin>` starts at TF-A instead. `device-type=` selects
  GP or HS-FS, `bootmode=` the boot pins (eMMC by default with these paths, or `sd`).

## Board properties

Machine properties keep the EVM's behaviour by default; a different board sets them, usually in a `-readconfig`
file ([own-board how-to](../howto/own-board.md)):

- `console-uart=<0-9>`: the main UART on the first serial port.
- `ospi0-flash=`, `ospi1-flash=`: another `m25p80` flash model, or `none`.
- `cpsw*-port*-phy=` and related: the PHY per Ethernet port (`dp83867`, `vsc8514`, the generic PHY variants
  `base-t`, `base-t1`, `c45-multigig`, or `none`; [generic-phy](../chips/generic-phy.md)).
- `mcan-main<n>-trcv=tja1043`, `mcan-mcu<n>-trcv=tja1043`: a CAN transceiver between an MCAN and its bus
  ([tja1043](../chips/tja1043.md)).
- `bare-kernel=on`: `-kernel` without `-dtb`, for a hypervisor image.
- `board-serial=`, `ddr-layout=`, `uboot-ram-size=`, `bootmode=`, `mcu-bootmode=`, `main-bootmode=`.
- Other parts by `-device` on an I2C bus (`i2c-bus.<n>`, wkup_i2c0 is 9) or a McSPI bus (`main_spi<n>`), pins by
  `gpio-wire` ([gpio-wire](../chips/gpio-wire.md)), pin pull-ups by `-global ti-j784s4.<gpio>-pull-up-lo/-hi`.

## Tests

- qtests: `j784s4-evm-test` (the machine and SoC), `j784s4-board-eeprom-test`, the independent board tests
  `board-indep-exp-test`, `board-indep-exp8-test`, `board-indep-phy-test`, `board-indep-pmic-test`,
  `board-indep-pmic-pfsm-test`, `board-indep-pmic-wd-test`, and the chips' own tests. Cases: [board tests](tests.md),
  [SoC tests](../soc/tests.md).
- Functional tests (`tests/functional/aarch64/`): `test_j784s4_evm_shell.py` (TI's Linux to a shell, CPUs, watchdog
  reset), `_emmc`, `_sd`, `_ospi` (storage written and read back across boots), `_net`, `_cpsw9g`, `_ptp`
  (Ethernet), `_tiboot3`, `_tiboot3_hsfs`, `_tiboot3_lockstep`, `_uboot`, `_uboot_ospi` (the firmware path),
  `_efuse`, `_el2irq`, `_kvm`, `_mainrst`, `_mainrst_kernel`.

## Limits

- The eMMC is QEMU's generic part: two 4 MiB boot partitions, no RPMB, QEMU's default CID; `-global emmc.<prop>`
  changes it. The flash parts and the board EEPROM's record values follow TI's documents where they speak and are
  marked for checking on a board where they do not.
- Board parts with no model do not answer on their bus (I2C NACK). Block-level limits: [status](../status.md).

## Source

`hw/arm/j784s4-evm.c`, `hw/arm/j784s4-evm.h` (machine), `hw/arm/ti-j784s4.c` (SoC).
