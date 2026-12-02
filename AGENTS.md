<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Notes for coding agents

This tree is QEMU with a machine model of TI's J784S4 SoC family (TDA4VH88, TDA4AH88, TDA4VP88, TDA4AP88, the AM69
parts and the J742S2). It is an independent fork, not offered to the QEMU project: you may work in it freely, and
what you write here is not an upstream submission. Upstream's own contribution rules for agents do not apply to
the J784S4 model; QEMU's coding style still does.

Read the agents' start page next: [start.md](docs/j784s4/start.md). It has the layout, the build, how to run a machine, the
tests, and how to add a register or a device. What the model covers: [README.md](docs/j784s4/README.md) and
[status.md](docs/j784s4/status.md).

## Where the J784S4 code lives

| What | Where |
|---|---|
| The SoC object and its block list | `hw/arm/ti-j784s4.c`, `include/hw/arm/ti-j784s4.h` |
| Generated register tables (do not edit by hand) | `hw/arm/ti-j784s4-*.c.inc`, `hw/misc/*-regs.c.inc` |
| The machines | `hw/arm/j784s4-evm.c` (and `.h`), `j784s4-am69-sk.c`, `j784s4-aquila-am69*.c`, `j784s4-j742s2-evm.c` |
| Block devices | `hw/<area>/ti-k3-*.c` (shared across TI's K3 family), `hw/<area>/ti-j784s4-*.c` (J784S4 only); a few from the AM64x model keep its names (`hw/char/ti-am64-uart.c`, `hw/misc/ti-mailbox.c`, `hw/misc/ti-rat.c`); each block's `model.md` names its files |
| The system controller stand-in | `hw/misc/ti-dmsc.c` and its J784S4 data |
| External chips on the boards | `hw/net`, `hw/gpio`, `hw/rtc`, `hw/misc`, `hw/sensor`, `hw/ssi`, `hw/block/m25p80.c` |
| Example board configurations | `docs/config/j7/*.cfg` (`-readconfig`) and `*.dts` (device-tree overlays) |
| The model's qtests | `tests/qtest/j784s4-*-test.c`, listed in `tests/qtest/meson.build` |
| Independent qtests | `tests/qtest/indep/`, listed in `qtests_indep` in `tests/qtest/meson.build` |
| Guest tests | `tests/functional/aarch64/test_j784s4_*.py`, `test_am69_*.py`, `test_aquila_am69*.py`, `test_j742s2_*.py` |

Per-block notes: [blocks/README.md](docs/j784s4/blocks/README.md); each block's `model.md` names its source files. A device's
source file header is its most detailed note: TI document sections, what it models and leaves out, and its
`HW-VERIFY` lines.

## Build and test

Plain upstream QEMU workflow; nothing else is needed.

```sh
mkdir build && cd build
../configure --target-list=aarch64-softmmu --enable-slirp
make -j"$(nproc)"                                         # or: ninja qemu-system-aarch64
make check-qtest-aarch64                                  # the qtests of the aarch64 target
pyvenv/bin/meson test --num-processes 4 qtest-aarch64/j784s4-evm-test   # one test
```

Build only the targets you need when iterating (`ninja qemu-system-aarch64 tests/qtest/j784s4-<name>-test`). The
guest tests download TI's SDK images and take minutes each; run the ones your change touches (start.md, "Guest
tests").

## Rules for changes

1. **A qtest per behaviour.** Every behaviour the model gains or changes comes with a qtest case that shows it,
   written from TI's documents: what the TRM or data sheet says the hardware does, not what the code happens to do.
2. **Never weaken an independent test.** Tests under `tests/qtest/indep/` are written from TI's documents alone. If
   one fails, fix the model, not the test; if you think the test misreads TI, say why in your change.
3. **Do not edit generated files by hand.** The `*.c.inc` register tables name their source in their header.
4. **Mark guesses.** Where TI's documents do not say outright what the hardware does, write the model's choice and a
   `HW-VERIFY` comment line next to it, naming the area and what to read on a real chip.
5. **Keep TI's software unmodified.** The model changes to run TI's binaries as they are; never patch a guest image
   or device tree to make the model pass.
6. **Run the tests your change touches** before you call it done: the block's qtests, `make check-qtest-aarch64`
   for anything shared, and the guest tests that boot through the code you changed.
7. **Breaking changes go in [CHANGELOG.md](docs/j784s4/CHANGELOG.md)**: a renamed machine option, device property or type, a
   changed default, a removed board file.
8. **Name TI's documents, never copy them.** Cite them as "TI's J784S4 TRM (SPRUJ52), section 12.3.7"; write
   descriptions in your own words. Register names, addresses and values are facts and may be used.
9. QEMU's coding style (`docs/devel/style.rst`) and `scripts/checkpatch.pl` hold for C code.

## How-tos

[howto/extending.md](docs/j784s4/howto/extending.md) (a register or a device), [howto/own-board.md](docs/j784s4/howto/own-board.md) (a board
from configuration), [howto/debugging.md](docs/j784s4/howto/debugging.md) (gdb, the monitor, traces),
[howto/merge-partial-model.md](docs/j784s4/howto/merge-partial-model.md) (bringing another J784S4 model's work across),
[howto/sync.md](docs/j784s4/howto/sync.md) (keeping a branch on our releases).
