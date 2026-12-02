<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Private: an I/O example board

Private is a made-up board, not a real one. It shows how an AM69 board other than TI's SK-AM69 is given to QEMU as
configuration only: machine properties, `-device` lines, the pins between them and a device-tree overlay for Linux,
with no C code for the board. [Kowalski](kowalski.md) and [Rico](rico.md) are the other two examples; together the
three use every chip in [chips/](../chips/README.md). How to make your own: [howto/own-board.md](../howto/own-board.md).

- **Machine:** `am69-sk` (TI's SK-AM69, [am69-sk.md](am69-sk.md)).
- **Part:** `part=am6958`, the plain AM69: the J784S4 die without C7x/MMA, DMPAC and VPAC (JTAG_USER_ID 0x2BE30005).
  Other `part=` values the SK machine takes are on its page; the board's parts do not depend on it.

## What the board carries

| Where | Part | How it is given |
|---|---|---|
| mcu_i2c0 0x20 | TI [TCA6416](../chips/tca6416.md) 16-bit I/O expander | `-device tca6416` |
| mcu_i2c0 0x32 | Epson [RX8130](../chips/rx8130.md) real-time clock | `-device rx8130` |
| mcu_i2c1 0x20 | TI TCA6408 8-bit I/O expander ([TCA6416 page](../chips/tca6416.md)), its reset on the TCA6416 | `-device tca6408`, [gpio-wire](../chips/gpio-wire.md) pin |
| mcu_i2c1 0x32 | Epson [RA8000CE](../chips/ra8000ce.md) real-time clock | `-device ra8000ce`, `gpio-wire` pin |
| mcu_i2c1 0x41 | TI TPS62872 buck converter ([TPS6287x](../chips/tps6287x.md)) | `-device tps62872`, `gpio-wire` pins |
| no bus | a green status LED (QEMU's `led` device) | `-device led`, `gpio-wire` pin |

The SK's own parts stay: the TCA6416 at main_i2c0 0x21, the TCA6408 and the PCA9543 camera switch on main_i2c1,
the board ID EEPROM, PMIC and buck converters on wkup_i2c0. TI's SK device tree has mcu_i2c0 and mcu_i2c1 enabled
with nothing on them, so the board's parts go there. The SoC blocks involved: [I2C](../blocks/i2c-i3c/model.md),
[GPIO](../blocks/gpio/model.md).

## Pins (made up for the example)

Expander pins carry the data sheet's names: P10 is port 1, bit 0 (GPIO line 8).

| From | To |
|---|---|
| TCA6416 P00 | TCA6408 RESET (low: in reset) |
| TCA6416 P01 | status LED (high: on) |
| TCA6408 P0 | TPS62872 EN |
| TPS62872 PG | TCA6408 P1 |
| RA8000CE INT | TCA6408 P2 |

Expander pins are inputs after reset and an undriven input reads high, so the TCA6408 is out of reset and the buck
on from power-on. Linux's pca953x driver then drives the reset line itself, and the overlay's hog drives EN high.

## Files (in the QEMU tree)

- `docs/config/j7/private.cfg`: the `-readconfig` file, commented. Every value chosen for the example (a bus, an
  address, a pin, the part) is marked `# made-up:`.
- `docs/config/j7/private.dts`: the device-tree overlay for TI's SDK Linux on `k3-am69-sk.dtb`: both expanders
  (`ti,tca6416`, `ti,tca6408`) with line names, the TCA6408's `reset-gpios` on the TCA6416, a gpio-hog holding the
  buck's enable high, the RX8130 (`epson,rx8130`) and the LED (`gpio-leds`, label `private:green:status`). The
  RA8000CE and the TPS62872 have no node: TI's SDK kernel has no driver for either, so a node would bind nothing;
  the qtest reaches them over I2C.
- `tests/qtest/am69-private-test.c` and `tests/functional/aarch64/test_am69_private.py` (below).

## Run it

Build the overlay (dtc 1.6 or later):

    dtc -@ -I dts -O dtb -o private.dtbo docs/config/j7/private.dts

Boot TI's SDK kernel and SK-AM69 dtb (from the SDK root file system's `boot/`) with an initramfs of your own:

    qemu-system-aarch64 -readconfig docs/config/j7/private.cfg \
        -machine dtbo=private.dtbo \
        -kernel Image -dtb k3-am69-sk.dtb -initrd initramfs.cpio \
        -append "console=ttyS2,115200n8 rdinit=/init" -nographic

The RTC driver is a module in TI's kernel (`rtc-ds1307`, no dependencies): load it from the SDK's `lib/modules`
(the functional test packs it into its initramfs). The expander (`pca953x`) and LED (`leds-gpio`) drivers are
built in.

## What Linux shows

With TI's SDK 11.02.02.05 kernel (6.12.57-ti), as the functional test checks it:

- JTAG_USER_ID (`devmem2 0x43000018`) reads 0x2BE30005, the AM6958.
- Both expanders at 0x20 bound to pca953x: the TCA6416 a 16-line gpiochip, the TCA6408 an 8-line one, each with
  the overlay's line names (debugfs `gpio`). Linux numbers buses in probe order: find them by address and name.
- The TCA6408's reset line (TCA6416 P00) held by pca953x as "reset", output high: out of reset.
- The hog `private-pwr-en` on TCA6408 P0, output high: the buck enabled.
- The RX8130 at 0x32 bound to rtc-ds1307 (`epson,rx8130`): at boot its time is QEMU's RTC time; `hwclock -w` sets
  it and the sysfs date reads the new one back.
- The LED in `/sys/class/leds/private:green:status` (max brightness 1): brightness 1 drives TCA6416 P01 high, 0
  drives it low.

## Tests

- qtest `qtest-aarch64/am69-private-test` ([board tests](tests.md)): `parts` (each part at its bus and address),
  `rtc`, `reset-line`, `led`, `power` (the TPS62872's registers; EN low gives PG low on P1), `rtc-int` (the
  RA8000CE's INT on TCA6408 P2), `part`.

      pyvenv/bin/meson test qtest-aarch64/am69-private-test

- Functional `am69_private`: TI's Linux as above. It reads TI's SDK root file system (a large download) and needs
  `dtc`; it is skipped unless large downloads are allowed:

      QEMU_TEST_ALLOW_LARGE_STORAGE=1 pyvenv/bin/meson test --suite thorough func-aarch64-am69_private

## Limits

- The RA8000CE and the TPS62872 have no driver in TI's kernel and no node in the overlay; Linux does not see them.
- What each chip leaves out is on its chip page; each SoC block's limits are in its block's status page.
