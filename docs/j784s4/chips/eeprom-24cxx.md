<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# 24Cxx: I2C serial EEPROM

The 24Cxx family (24C02, 24C256 and their kin from several makers, for example onsemi's CAV24C256) are I2C
EEPROMs of 128 bytes to 64 KiB. A write gives a word address (one byte for the small parts, two for the large
ones) and then data; a read continues from the current address. Boards use them for IDs, MAC addresses and
calibration data.

## QEMU type

`at24c-eeprom`, QEMU's own model (`hw/nvram/eeprom_at24c.c`, `include/hw/nvram/eeprom_at24c.h`), an I2C target.

| Property | Default | Meaning |
|---|---|---|
| `rom-size` | | size in bytes (256 for a 24C02, 32768 for a 24C256) |
| `address-size` | 0 | word address bytes; 0 picks 1 up to 256 bytes, else 2 |
| `writable` | on | off makes writes ignored |
| `drive` | | a block device holding the contents; without it the contents start blank and writes are lost at exit |

## Changed in this tree

- A new helper, `at24c_eeprom_new_rom()`, makes the device with initial contents but leaves it unrealized, so a
  machine can name it and a `-drive` can still back it; `at24c_eeprom_init_rom()` now uses it.
- The `j784s4-evm` machine (and those built on it) puts a 32 KiB board ID EEPROM on wkup_i2c0 at 0x50 as
  `/machine/board-eeprom`, filled in TI's K3 board ID format with the records TI's EVM user's guide (SPRUJ62)
  lists for the J784S4 EVM: a header with magic 0xEE3355AA, a board-info record ("J784S4X-EVM", revisions,
  serial), four DDR records, a MAC record whose first address is the machine's own, and the end marker. The
  machine property `board-serial` (four printable characters, default `0001`) sets the serial. Values TI leaves
  blank per board (build week and year, MAC addresses) are filled in by the model.
- A real board's 32768-byte dump replaces it:
  `-drive if=none,id=ee,format=raw,file=dump.bin -global at24c-eeprom.drive=ee` (writes then go to the file).

Readers on the EVM: U-Boot's `i2c`/`eeprom` commands, Linux's `at24` driver (a module in TI's SDK) and TI's
board library and I2C tests.

Not modelled: page-write boundaries and write time, the write-protect pin.

## On the boards

[Kowalski](../boards/kowalski.md) adds a blank 24C02 on wkup_i2c0 (`i2c-bus.9`) at 0x51; the EVM's board ID
EEPROM stays at 0x50:

```
[device "eeprom"]
  driver = "at24c-eeprom"
  bus = "i2c-bus.9"
  address = "0x51"
  rom-size = "256"
```

The `am69-sk` machine has its board ID EEPROM on wkup_i2c0 too ([boards/am69-sk.md](../boards/am69-sk.md)).

## Tests

- qtest `j784s4-board-eeprom-test`: the records, `board-serial`, the MAC record, write and read-back, a `-drive`
  backing, no answer at 0x51.
- qtests `board-indep-exp8-test` and `am69-sk-test` (the EEPROM's address and store), `j784s4-kowalski-test`
  (the 24C02).

See also [the I2C block](../blocks/i2c-i3c/model.md), [boards/evm.md](../boards/evm.md) and [all chips](README.md).
