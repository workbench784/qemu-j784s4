<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# OSPI flash parts: MT25QU512A and MT35XU01G

Two Micron serial NOR flashes, added to QEMU's `m25p80` flash model for the J784S4's OSPI controllers.

- **MT25QU512A**: 512 Mbit (64 MiB) 1.8 V quad-SPI NOR, 64 KiB sectors with 4 KiB and 32 KiB erase. TI's J784S4 EVM
  carries one on OSPI1. Micron's data sheet: MT25QU512ABB.
- **MT35XU01G**: 1 Gbit (128 MiB) 1.8 V octal xSPI NOR, with octal DTR transfers. Micron's data sheet: MT35XU01G
  (the MT35X family).

## QEMU types

- `mt25qu512a`: JEDEC ID 20 BB 20 10 44 00, SFDP tables (Linux gives the part no size and reads them).
- `mt35xu01g`: JEDEC ID 2C 5B 1B 10 41 00 (all six bytes, which TI's U-Boot matches), two stacked dies, SFDP
  tables.
- Both are m25p80 devices, so the usual m25p80 properties apply. Property `micron-xspi` gives the MT35X parts their
  dummy cycles from the volatile configuration register and their commands (extended SPI and octal DTR modes).
- GPIO in `RESET#` (active low): the J784S4 machines wire each OSPI controller's reset output to it.
- Source: `hw/block/m25p80.c`, `hw/block/m25p80_sfdp.c`, `hw/block/m25p80_sfdp.h`.

## What is modelled

Everything m25p80 does for these parts: read, fast read, page program, the erase sizes, status and flag registers,
4-byte addressing, SFDP. For the MT35XU01G also the octal modes TI's U-Boot and Linux switch it into. On the J784S4
machines the flash clears its write-enable latch when a page program or an erase ends.

## Not modelled

Real erase and program timing on the array (it is written at once), OTP and protection beyond m25p80's, the
XIP and data-strobe details below the controller.

## How a board adds it

Each OSPI controller has one flash on chip select 0, picked with the machine properties `ospi0-flash` (default
`s28hs512t`) and `ospi1-flash` (default `mt25qu512a`). Contents come from `-drive if=mtd,index=0` (ospi0) and
`index=1` (ospi1), a raw image exactly the flash's size; without one the flash is blank (0xff) and nothing is
kept.

```
[machine]
  type = "j742s2-evm"
  ospi0-flash = "mt35xu01g"
```

```
qemu-system-aarch64 -M j784s4-evm,ospi1-flash=mt25qu512a \
    -drive if=mtd,index=1,format=raw,file=ospi1.img ...
```

Create a blank image with `truncate -s 64M ospi1.img` (128M for the MT35XU01G); the image's size must match.

## Tests

- qtest `j784s4-ospi-test` (`/j784s4-ospi/mt35xu01g` and the controller cases), `j784s4-ospi-behav-test`,
  `j784s4-bootrom-behav-test` (booting from the octal flash), `j784s4-fss-mmcsd-behav-test`.
- The Kowalski board qtest and functional test (MT25QU512A), the EVM functional test.

## See also

- The OSPI controller: [../blocks/ospi-fss/model.md](../blocks/ospi-fss/model.md).
- Example boards: [Kowalski](../boards/kowalski.md) (MT25QU512A on OSPI1), [Rico](../boards/rico.md) (MT35XU01G on
  OSPI0); the [EVM](../boards/evm.md).
