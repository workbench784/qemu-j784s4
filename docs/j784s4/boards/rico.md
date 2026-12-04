<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Rico: a camera example board

Rico is a made-up board, not a real one. It shows how a J742S2 board other than TI's EVM is given to QEMU as
configuration only: machine properties, `-device` lines, the pins between them and a device-tree overlay for Linux,
with no C code for the board. [Kowalski](kowalski.md) and [Private](private.md) are the other two examples; together
the three use every chip in [chips/](../chips/README.md). How to make your own: [howto/own-board.md](../howto/own-board.md).

- **Machine:** `j742s2-evm` (TI's J742S2 EVM, [j742s2-evm.md](j742s2-evm.md)).
- **Part:** `part=tda4ape6`, the J742S2 die without the GPU (JTAG_USER_ID 0x2BEB0007). Other `part=` values the
  J742S2 EVM machine takes are on its page; the board's parts do not depend on it.

## What the board carries

| Where | Part | How it is given |
|---|---|---|
| main_i2c5 0x70 | NXP [PCA9543](../chips/pca9543.md) two-channel I2C switch | `-device pca9543` |
| main_i2c5 0x70, channel 0, 0x3c | OmniVision [OV5640](../chips/ov5640.md) camera sensor | `-device ov5640,bus=i2c-bus.5/camux/i2c.0` |
| main_i2c5 0x22 | TI [TCA6424](../chips/tca6424.md) 24-bit I/O expander | `-device tca6424` |
| main_i2c5 0x41 | TI TPS62873 buck converter, the camera supply ([TPS6287x](../chips/tps6287x.md)) | `-device tps62873`, [gpio-wire](../chips/gpio-wire.md) pins |
| main_i2c4 0x32 | Epson [RX6110](../chips/rx6110.md) real-time clock | `-device rx6110` |
| no bus | a fan, 3600 rpm, tachometer 2 pulses a turn ([gpio-fan](../chips/gpio-fan.md)) | `-device gpio-fan`, `gpio-wire` pins |
| main_spi0 CS 0 | an SPI target answering the pattern "RICO" ([spi-logger](../chips/spi-logger.md)) | `-device spi-logger` |
| main_spi0 CS 1 | NXP [MC33978](../chips/mc33978.md) switch detector, the camera module's contacts | `-device mc33978`, `gpio-wire` INT_B |
| OSPI0 | Micron MT35XU01G octal NOR, 128 MiB ([OSPI flash](../chips/ospi-flash.md)) | `ospi0-flash=mt35xu01g` |

The EVM's own parts stay: the TCA6408 expanders at main_i2c4 0x20 and main_i2c5 0x20, the PMIC, buck converters and
board ID EEPROM on wkup_i2c0. The SoC blocks involved: [I2C](../blocks/i2c-i3c/model.md),
[GPIO](../blocks/gpio/model.md), [McSPI](../blocks/mcspi/model.md), [OSPI](../blocks/ospi-fss/model.md),
[camera (CSI-2)](../blocks/camera/model.md).

## Pins (made up for the example)

Expander pins carry the data sheet's names: P10 is port 1, bit 0 (GPIO line 8).

| From | To |
|---|---|
| TCA6424 P00 | OV5640 PWDN (high: powered down) |
| TCA6424 P01 | OV5640 RESETB (low: in reset) |
| TCA6424 P10 | fan supply (high: on) |
| TCA6424 P11 | TPS62873 EN |
| TPS62873 PG | TCA6424 P20 |
| fan tachometer | main_gpio0 30 |
| MC33978 INT_B | main_gpio0 31 |

The OV5640 model has no pins: PWDN and RESETB are in the overlay for Linux's driver, which drives them. Linux's
gpio-fan driver reads no tachometer; the qtest reads it on main_gpio0 30.

## Files (in the QEMU tree)

- `docs/config/j7/rico.cfg`: the `-readconfig` file, commented. Every value chosen for the example (a bus, an
  address, a pin) is marked `# made-up:`.
- `docs/config/j7/rico.dts`: the device-tree overlay for TI's SDK Linux on `k3-j742s2-evm.dtb`: the PCA9543 and its
  two channels, the OV5640 (`ovti,ov5640`) on channel 0 with a 24 MHz clock and its link to the CSI-2 receiver's
  port 0, the TCA6424 (`ti,tca6424`) with line names, the fan (`gpio-fan`, off or 3600 rpm), main_spi0 with a spidev
  child, and a partition `rico.data` on OSPI0's flash. The TPS62873 and the RX6110 have no node: TI's SDK kernel has
  no driver for them, so only the qtest reaches them.
- `tests/qtest/j742s2-rico-test.c` and `tests/functional/aarch64/test_j742s2_rico.py` (below).

## Run it

Build the overlay (dtc 1.6 or later):

    dtc -@ -I dts -O dtb -o rico.dtbo docs/config/j7/rico.dts

Boot TI's J742S2 SDK kernel and EVM dtb (from the SDK root file system's `boot/`) with an initramfs of your own:

    qemu-system-aarch64 -readconfig docs/config/j7/rico.cfg \
        -machine dtbo=rico.dtbo \
        -kernel Image -dtb k3-j742s2-evm.dtb -initrd initramfs.cpio \
        -append "console=ttyS2,115200n8 rdinit=/init" -nographic

The camera, fan and SPI drivers are modules in TI's kernel (`ov5640` with `mc`, `videodev`, `v4l2-async`,
`v4l2-fwnode`; `gpio-fan`; `spi-omap2-mcspi`, `spidev`): load them from the SDK's `lib/modules` (the functional
test packs them into its initramfs). The switch, expander and OSPI flash drivers are built in.

## What Linux shows

With TI's J742S2 SDK 11.02.02.05 kernel (6.12.57-ti), as the functional test checks it:

- JTAG_USER_ID (`devmem2 0x43000018`) reads 0x2BEB0007, the TDA4APE6.
- The PCA9543 at `6-0070` bound to pca954x, its channels as two new I2C buses. Linux numbers buses in probe order:
  find them by name ("i2c-6-mux (chan_id 0)"), not number.
- The OV5640 at 0x3c behind channel 0, bound to ov5640 once the module is loaded (the driver reads its chip ID
  through the switch).
- The TCA6424 at `6-0022` bound to pca953x, a 24-line gpiochip with the overlay's line names: CAM_PWDN held by the
  OV5640 driver as "powerdown", CAM_RESETB as "reset" (active low), FAN_EN by "fan".
- The fan: hwmon device `gpio_fan` and a cooling device; `pwm1` 255 gives 3600 rpm and the fan model's supply on,
  `pwm1` 0 gives 0 rpm and the supply off (QOM property `powered` on `/machine/peripheral/fan`).
- main_spi0: spidev on `spi2.0`; four bytes read from `/dev/spidev2.0` are "RICO" (52 49 43 4f).
- OSPI0: spi-nor finds the MT35XU01G by its SFDP (JEDEC ID `2c5b1b104100`); `/proc/mtd` lists `rico.data` beside
  TI's `ospi.*` partitions.
- The CSI-2 receiver's modules load and Linux makes `/dev/media0`, the subdevices and the video nodes.

## Tests

- qtest `qtest-aarch64/j742s2-rico-test` ([board tests](tests.md)): `mux` (the switch's channels, the OV5640 behind
  channel 0), `power` (the TPS62873's registers, EN and PG), `fan`, `rtc` (the RX6110), `spi`, `ospi0`, `part`.

      pyvenv/bin/meson test qtest-aarch64/j742s2-rico-test

- Functional `j742s2_rico`: TI's Linux as above. It reads TI's J742S2 SDK root file system (a large download) and
  needs `dtc`; it is skipped unless large downloads are allowed:

      QEMU_TEST_ALLOW_LARGE_STORAGE=1 pyvenv/bin/meson test --suite thorough func-aarch64-j742s2_rico

## Limits

- No camera image: the OV5640 model answers its registers (chip ID 0x5640) but streams nothing, so no capture is
  tried.
- The RX6110 and the TPS62873 have no driver in TI's kernel and no node in the overlay; Linux does not see them.
- What each chip leaves out is on its chip page; each SoC block's limits are in its block's status page.
