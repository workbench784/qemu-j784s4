<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# How to describe your own board

A board built on a J784S4-family SoC is given to QEMU as configuration, not as C code: a base machine, its
properties, `-device` lines for the parts on the board, `gpio-wire` lines for the pins between them, all in one
file for `-readconfig`, plus a device-tree overlay so that Linux finds the same parts. Three made-up example boards
in the QEMU tree show the whole pattern; copy the one closest to yours.

| Example | Base machine | Part | What it shows | Page |
|---|---|---|---|---|
| Kowalski | `j784s4-evm` | `tda4vh88` | Ethernet PHYs per port, CAN transceivers, I2C sensors, OSPI flash | [../boards/kowalski.md](../boards/kowalski.md) |
| Rico | `j742s2-evm` | `tda4ape6` | a camera behind an I2C switch, an I/O expander driving pins, a fan, an SPI target, octal flash | [../boards/rico.md](../boards/rico.md) |
| Private | `am69-sk` | `am6958` | two expanders, one resetting the other, two RTCs, a buck converter, an LED | [../boards/private.md](../boards/private.md) |

Each has four files in the QEMU tree: `docs/config/j7/<board>.cfg` (the `-readconfig` file),
`docs/config/j7/<board>.dts` (the overlay), `tests/qtest/<prefix>-<board>-test.c` (each part answers where the
file puts it) and `tests/functional/aarch64/test_<prefix>_<board>.py` (Linux on the board); the prefix is the die
or family, not always the machine: `j784s4-kowalski-test.c`, `j742s2-rico-test.c`, `am69-private-test.c` (machine
`am69-sk`).

## 1. Pick the base machine and part

Start from the machine whose board is closest to yours: `j784s4-evm` (TI's J784S4 EVM), `j742s2-evm`,
`am69-sk` (TI's SK-AM69), `aquila-am69-dev` or `aquila-am69-clover` ([../boards/README.md](../boards/README.md)). Unset properties keep that
board's defaults, so you only write what differs. `part=` picks the die variant (JTAG_USER_ID and which blocks are
there); the parts each machine accepts are on its board page.

```
[machine]
  type = "am69-sk"
  part = "am6958"
```

## 2. Add the parts on I2C, SPI and flash

Each chip is a `[device]` section with its QEMU type in `driver`. I2C controllers are buses `i2c-bus.N`:
main_i2c0-6 are 0-6, mcu_i2c0-1 are 7-8, wkup_i2c0 is 9.

```
# made-up: mcu_i2c0 address 0x20 (ADDR low).
[device "pexp"]
  driver = "tca6416"
  bus = "i2c-bus.7"
  address = "0x20"
```

- The chip pages ([../chips/README.md](../chips/README.md)) give each part's type name, properties, addresses and GPIO lines.
- A part behind an I2C switch sits on the switch's channel bus: give the switch an id (`name = "camux"`), then
  `bus = "i2c-bus.5/camux/i2c.0"` for its channel 0 ([../chips/pca9543.md](../chips/pca9543.md), Rico).
- An SPI target with no model of its own: `spi-logger` on a McSPI bus and chip select, answering a fixed pattern
  and logging each transfer ([../chips/spi-logger.md](../chips/spi-logger.md)).
- OSPI flash: the machine properties `ospi0-flash` and `ospi1-flash` pick the flash part
  ([../chips/ospi-flash.md](../chips/ospi-flash.md)); `-drive if=mtd,index=N` gives it contents, else it reads blank.

Mark every value you chose rather than took from a real board with a `# made-up:` comment, as the examples do.
`-readconfig` skips comments only when they start in the first column.

## 3. Wire the pins

`gpio-wire` connects one GPIO output to one GPIO input by QOM path. Devices made with `[device "<id>"]` are at
`/machine/peripheral/<id>`. Unnamed lines are `<path>:<n>`, named ones `<path>:<name>:<n>`:

```
# made-up: the TCA6408's RESET on the TCA6416's P00 (GPIO line 0).
[device "pexp2-reset"]
  driver = "gpio-wire"
  from = "/machine/peripheral/pexp:0"
  to = "/machine/peripheral/pexp2:reset:0"

# made-up: the buck's power-good output on TCA6408 P1.
[device "pwr-pg"]
  driver = "gpio-wire"
  from = "/machine/peripheral/pwr:pg:0"
  to = "/machine/peripheral/pexp2:1"
```

Think about power-on: expander pins are inputs after reset and an undriven input reads high (the board's
pull-ups), so whatever such a pin enables is on from power-on until software drives it. The gpio-wire page is
[../chips/gpio-wire.md](../chips/gpio-wire.md); `info qom-tree` in the monitor lists every path
([debugging.md](debugging.md)).

## 4. Set the machine's board properties

Some board choices are machine properties rather than devices. On `j784s4-evm` the Ethernet ports are the main
example: `<cpsw>-port<n>-phy` (dp83867, vsc8514, base-t, base-t1, c45-multigig, none), `-phy-addr`, `-phy-id`,
`-speed`, `-duplex`, `-master` and `-mode` (rgmii, rmii, sgmii, qsgmii, usxgmii), where `<cpsw>` is `mcu-cpsw`,
`cpsw1` or `cpsw9g`. Kowalski's ports 1 and 2:

```
  cpsw9g-port1-phy = "base-t1"
  cpsw9g-port1-phy-addr = "1"
  cpsw9g-port1-master = "on"
  cpsw9g-port1-mode = "sgmii"
  cpsw9g-port2-phy = "c45-multigig"
  cpsw9g-port2-speed = "2500"
  cpsw9g-port2-mode = "usxgmii"
```

The mode must match the overlay's `phy-mode`, else QEMU logs a guest error once per port. Bad values stop QEMU
with a message. The full list is in [../blocks/cpsw/model.md](../blocks/cpsw/model.md); CAN transceivers
(`mcan-mcu<n>-trcv`) are on [../chips/tja1043.md](../chips/tja1043.md).

## 5. Write the device-tree overlay

QEMU loads TI's own board dtb with `-dtb`; your overlay adds what your board has on top. The machine's `dtbo=`
property applies a colon list of overlays to the `-dtb`, as U-Boot would. Write the parts Linux has a driver for;
a part with no driver in your kernel gets no node (your qtest reaches it instead). dtc has no preprocessor here, so
write numbers where a dts would use macros (0 for GPIO_ACTIVE_HIGH, 1 for GPIO_ACTIVE_LOW).

```
dtc -@ -I dts -O dtb -o private.dtbo docs/config/j7/private.dts
```

## 6. Run it

```
qemu-system-aarch64 -readconfig docs/config/j7/private.cfg \
    -machine dtbo=private.dtbo \
    -kernel Image -dtb k3-am69-sk.dtb -initrd initramfs.cpio \
    -append "console=ttyS2,115200n8 rdinit=/init" -nographic
```

`Image` and the board dtb come from TI's SDK root file system (`boot/`). Drivers built as modules (RTC, CAN,
camera, spidev) must be in your initramfs. On boards with Ethernet, `-nic` options bind in a fixed order
(on `j784s4-evm`: MCU_CPSW0, main CPSW1, then CPSW9G ports 1-8); a port that is off still takes its place, so give
it `-nic user` rather than leaving it out ([../boards/kowalski.md](../boards/kowalski.md)).

## 7. Test it

Copy the example's qtest and change the parts. A qtest reads the config by its path under `docs/config`, which
configure links into the build tree, starts the machine with no guest and talks to each part over its bus:

```c
#define CFG "docs/config/j7/private.cfg"
QTestState *qts = qtest_initf("-readconfig " CFG " -machine pad-electrical=off");
```

`pad-electrical=off` lets GPIO outputs drive their pads without a pinmux (a real board's boot loader programs it).
Check at least: the part's JTAG_USER_ID, each chip's ID or reset register at its address, and each wire end to end
(drive one side, read the other). List the test in `tests/qtest/meson.build` beside the others, then:

```
make -C build check-qtest
# or one test:
cd build && pyvenv/bin/meson test qtest-aarch64/am69-private-test
```

A functional test (`tests/functional/aarch64/`) boots your kernel on the board and checks what Linux binds; the
examples' tests show the pattern ([../boards/tests.md](../boards/tests.md)).

## When the configuration is not enough

A part with no QEMU model, or a machine property that does not exist yet, needs code: see
[extending.md](extending.md). Keep the board itself in configuration even then, so that it stays on the stable
extension points ([sync.md](sync.md)).
