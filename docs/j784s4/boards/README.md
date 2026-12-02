<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Boards

A board is a QEMU machine: the J784S4-family SoC, its DDR and the parts on the board's buses. Four machines model
real boards; three example boards show how to describe your own board as one of them plus a configuration file.

## The machines

| Page | Machine | Board | Die, parts (`part=`) |
|---|---|---|---|
| [evm](evm.md) | `j784s4-evm` | TI J784S4 EVM | J784S4: `tda4vh88` (default), `tda4ah88`, `tda4vp88`, `tda4ap88`, `xj784s4` |
| [am69-sk](am69-sk.md) | `am69-sk` | TI SK-AM69 starter kit | J784S4: `tda4vh88` (default), `am69a98`, `am69a78`, `am6958` |
| [aquila-am69](aquila-am69.md) | `aquila-am69-dev`, `aquila-am69-clover` | Toradex Aquila AM69 on the Development Board or Clover | J784S4: as am69-sk |
| [j742s2-evm](j742s2-evm.md) | `j742s2-evm` | TI J742S2 EVM | J742S2: `xj742s2` (default), `tda4vpe6`, `tda4ape6`, `tda4vpe4`, `tda4ape4` |

`j784s4-evm` is the base: the others are child types of it and inherit its properties and boot paths. What each
part removes is in [the SoC overview](../soc/overview.md#machines-and-parts).

## The example boards

Made-up boards, each a `-readconfig` file and a device-tree overlay in the QEMU tree, with a qtest and a
functional test. Together they use every published chip model ([chips](../chips/README.md)).

| Page | Base machine | What it shows |
|---|---|---|
| [Kowalski](kowalski.md) | `j784s4-evm`, `part=tda4vh88` | A networked board: Ethernet PHYs, CAN transceivers, PMIC, supervisor, sensors |
| [Rico](rico.md) | `j742s2-evm` | A camera board: an image sensor behind an I2C mux, expander, RTC, fan, SPI |
| [Private](private.md) | `am69-sk` | A small, plain board: expanders, two RTCs, a regulator, GPIO wires |

Their files: `docs/config/j7/<board>.cfg` and `docs/config/j7/<board>.dts`. To write your own:
[own-board how-to](../howto/own-board.md).

## Running a board

```
qemu-system-aarch64 -M j784s4-evm -m 2G -nographic \
    -kernel Image -dtb k3-j784s4-evm.dtb -initrd rootfs.cpio.gz \
    -append "console=ttyS2,115200n8 earlycon"
```

An example board adds its configuration and its overlay (compiled from the `.dts` with `dtc`), e.g.
`-readconfig docs/config/j7/kowalski.cfg -machine dtbo=<TI's overlays>:kowalski.dtbo`; each page gives its exact
line.
`qemu-system-aarch64 -M help` lists the machines; `-M <machine>,help` a machine's properties.

## Tests

[Board tests](tests.md) lists every board and board-part qtest with its cases. Run one from the build directory
with `pyvenv/bin/meson test qtest-aarch64/<name>`; the functional tests are in `tests/functional/aarch64/` (`test_j784s4_evm_*`,
`test_am69_sk`, `test_aquila_am69*`, `test_j742s2_evm*`, and one per example board).
