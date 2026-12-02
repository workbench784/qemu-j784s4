<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Kowalski: a networked example board

Kowalski is a made-up board, not a real one. It shows how a J784S4 board other than TI's EVM is given to QEMU as
configuration only: machine properties, `-device` lines, the pins between them and a device-tree overlay for Linux,
with no C code for the board. [Rico](rico.md) and [Private](private.md) are the other two examples; together the
three use every chip in [chips/](../chips/README.md). How to make your own: [howto/own-board.md](../howto/own-board.md).

- **Machine:** `j784s4-evm` (TI's J784S4 EVM, [evm.md](evm.md)).
- **Part:** `part=tda4vh88`, also the machine's default. Any other `part=` the EVM machine takes works the same way;
  the board's parts do not depend on it.

## What the board carries

| Where | Part | How it is given |
|---|---|---|
| MCU_CPSW0, main CPSW1 | TI [DP83867](../chips/dp83867.md) at MDIO 0 | the EVM's default |
| CPSW9G port 1 | [generic PHY](../chips/generic-phy.md), 1000BASE-T1, MDIO 1, SGMII, master | `cpsw9g-port1-*` |
| CPSW9G port 2 | [generic PHY](../chips/generic-phy.md), 2.5G clause 45, MDIO 2, USXGMII | `cpsw9g-port2-*` |
| CPSW9G ports 5-8 | Microchip [VSC8514](../chips/vsc8514.md) quad PHY, QSGMII, MDIO 0x10-0x13 | `cpsw9g-port5..8-*` |
| mcu_mcan0, mcu_mcan1 | NXP [TJA1043](../chips/tja1043.md) CAN transceiver each, one shared CAN bus | `mcan-mcu<n>-trcv`, `-bus`, [gpio-wire](../chips/gpio-wire.md) pins |
| wkup_i2c0 0x48 | TI [TPS6594](../chips/tps6594.md) PMIC | the EVM's default |
| wkup_i2c0 0x4f | TI [TMP1075](../chips/tmp1075.md) temperature sensor, reading 41.5 C | `-device tmp1075` |
| wkup_i2c0 0x30 | TI [TPS389006](../chips/tps389006.md) voltage supervisor, NIRQ to the PMIC's GPIO8 | `-device tps389006`, `gpio-wire` |
| wkup_i2c0 0x51 | [24C02 EEPROM](../chips/eeprom-24cxx.md), 256 bytes | `-device at24c-eeprom,rom-size=256` |
| OSPI1 | Micron MT25QU512A QSPI NOR, 64 MiB ([OSPI flash](../chips/ospi-flash.md)) | `ospi1-flash=mt25qu512a` |

The board ID EEPROM at wkup_i2c0 0x50 stays as on the EVM. The SoC blocks involved:
[CPSW](../blocks/cpsw/model.md), [MCAN](../blocks/mcan/model.md), [I2C](../blocks/i2c-i3c/model.md),
[OSPI](../blocks/ospi-fss/model.md), [GPIO](../blocks/gpio/model.md).

## Pins (made up for the example)

| Transceiver | STB_N | EN | ERR_N |
|---|---|---|---|
| mcu_mcan0 | wkup_gpio0 69 | wkup_gpio0 70 | wkup_gpio0 66 |
| mcu_mcan1 | wkup_gpio0 2 | wkup_gpio0 3 | wkup_gpio0 4 |

69 and 2 are the standby GPIOs TI's EVM device tree gives its CAN transceivers. INH and WAKE are not connected.

## Files (in the QEMU tree)

- `docs/config/j7/kowalski.cfg`: the `-readconfig` file, commented. Every value chosen for the example (a bus, an
  address, a pin) is marked `# made-up:`.
- `docs/config/j7/kowalski.dts`: the device-tree overlay for TI's SDK Linux, applied after TI's
  `k3-j784s4-evm-quad-port-eth-exp1.dtbo`: the two board PHYs and their ports, the transceivers as `ti,tcan1043`
  (STB_N active low, EN), the TMP1075 (`ti,tmp1075`) and the 24C02 (`atmel,24c02`). The TPS389006 has no node:
  TI's SDK kernel has no driver for it, so only the qtest reaches it. OSPI1's flash node is TI's (`jedec,spi-nor`).
- `tests/qtest/j784s4-kowalski-test.c` and `tests/functional/aarch64/test_j784s4_kowalski.py` (below).

## Run it

Build the overlay (dtc 1.6 or later):

    dtc -@ -I dts -O dtb -o kowalski.dtbo docs/config/j7/kowalski.dts

Boot TI's SDK kernel and EVM dtb (from the SDK root file system's `boot/`) with an initramfs of your own:

    qemu-system-aarch64 -readconfig docs/config/j7/kowalski.cfg \
        -machine dtbo=k3-j784s4-evm-quad-port-eth-exp1.dtbo:kowalski.dtbo \
        -kernel Image -dtb k3-j784s4-evm.dtb -initrd initramfs.cpio \
        -append "console=ttyS2,115200n8 rdinit=/init" \
        -nic user -nic user,net=10.0.3.0/24 \
        -nic user,net=10.0.11.0/24 -nic user,net=10.0.12.0/24 \
        -nic user -nic user -nic user -nic user -nic user -nic user

The `-nic` options bind in a fixed order: MCU_CPSW0, main CPSW1, then CPSW9G ports 1-8. Ports 3 and 4 are off in
the board's device tree but still take their place. The CAN drivers, `lm75` and `at24` are modules in TI's kernel:
load them from the SDK's `lib/modules` (the functional test packs them into its initramfs).

## What Linux shows

With TI's SDK 11.02.02.05 kernel (6.12.57-ti), as the functional test checks it:

- Every PHY bound with its link up: TI DP83867 on `46000f00.mdio:00` and `c200f00.mdio:00`, Linux's Generic PHY on
  `c000f00.mdio:01` and `:02` at 1000 Mb/s, the VSC8514 driver on `c000f00.mdio:10`-`13`. A DHCP lease and ping on
  ports 1 and 2.
- `0-004f` bound to lm75, `temp1_input` 41500; `0-0051` bound to at24, 256 bytes; the board ID EEPROM at `0-0050`
  with its magic `aa 55 33 ee`; the TPS6594 bound at `0-0048`.
- mcu_mcan0 and mcu_mcan1 at 500 kbit/s with both TJA1043s in Normal, a frame each way, each transceiver back in
  Standby once its link is down.
- OSPI1's MT25QU512A found by spi-nor, JEDEC ID `20bb20104400`, SFDP read.

## Tests

- qtest `qtest-aarch64/j784s4-kowalski-test` ([board tests](tests.md)): `part` (JTAG_USER_ID 0x2bc00005), `mdio`
  (the DP83867s, both generic PHYs with their IDs and roles, the VSC8514s, nothing else on CPSW9G's MDIO), `i2c`
  (PMIC DEV_REV, board ID magic, TMP1075 device ID and 41.5 C after the first conversion, TPS389006 address register
  and NIRQ, the 24C02 blank, written, wrapping at 256), `can` (Standby at power-on, Normal by the pins, ERR_N on its
  pin, a frame each way, none through a transceiver in Standby), `ospi1` (JEDEC ID and SFDP signature).

      pyvenv/bin/meson test qtest-aarch64/j784s4-kowalski-test

- Functional `j784s4_kowalski`: TI's Linux as above. It reads TI's SDK root file system (a large download) and needs
  `dtc`; it is skipped unless large downloads are allowed:

      QEMU_TEST_ALLOW_LARGE_STORAGE=1 pyvenv/bin/meson test --suite thorough func-aarch64-j784s4_kowalski

## Limits

- The TPS389006 has no Linux driver in TI's SDK, so Linux does not see it; the qtest covers it.
- The PHYs give a link and pass traffic through QEMU's user networking; no line-level signalling is modelled.
- What each chip leaves out is on its chip page; each SoC block's limits are in its block's status page.
