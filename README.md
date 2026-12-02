<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# QEMU model of TI's J784S4 family

This is QEMU with a machine model of TI's J784S4 SoC, the Jacinto 7 chip sold as the TDA4VH88, TDA4AH88, TDA4VP88
and TDA4AP88 automotive parts, as the AM69 industrial parts, and in a smaller die as the J742S2 (TDA4VPE/TDA4APE).
The model lets you run TI's own, unmodified software for these chips without a board: the boot images, U-Boot,
TF-A, OP-TEE and Linux, and TI's RTOS test programs on the R5F cores.

The model follows TI's public documents: TI's J784S4 TRM (SPRUJ52), the register workbook that goes with it, and
the data sheets of the parts (SPRSP79 for TDA4VH/AH/VP/AP, SPRSP92 for AM69, SPRSPB4 for J742S2). Each behaviour
the model claims is shown by a qtest. Where the documents leave a question open, the source marks the guess with a
`HW-VERIFY` comment so a reading on real hardware can settle it.

## What runs on it

- **TI's Linux** from the Processor SDK for the J784S4, with TI's own device trees: all eight A72 cores, storage on
  eMMC, SD and OSPI flash, Ethernet on the MCU and MAIN switches, CAN, GPIO, I2C devices, and a nested Linux under KVM.
- **TI's boot chain** from the MCU R5F's `tiboot3.bin` through TI's system firmware interfaces, `tispl.bin` (TF-A,
  OP-TEE, the A72 U-Boot SPL) and U-Boot to Linux; plain, with the MCU R5Fs in lockstep, and on HS-FS parts with
  image authentication.
- **Mainline** U-Boot, TF-A and Linux for the J784S4 EVM.
- **TI's RTOS programs** (PDK and SDL test applications) on the R5F and A72 cores, judged by their own pass/fail
  output.

What the model does not do: it runs no C7x DSP code (the DSPs are stand-ins that A72 software can start and talk
to), and the GPU, video codec, display, PCIe and USB data paths are register-level only. The full picture per block:
[status.md](docs/j784s4/status.md).

## Machines and parts

| Machine | Board |
|---|---|
| `j784s4-evm` | TI's J784S4 EVM, the reference machine |
| `am69-sk` | TI's SK-AM69 starter kit |
| `aquila-am69-dev`, `aquila-am69-clover` | Toradex Aquila AM69 module on its two carriers |
| `j742s2-evm` | TI's J742S2 EVM, the smaller die |

`-machine <machine>,part=<part>` picks the part the board carries: `tda4vh88` (the default), `tda4ah88`, `tda4vp88`,
`tda4ap88` or `xj784s4` on `j784s4-evm`; `tda4vh88` (the default) or an AM69 part on the AM69 machines; the J742S2 parts on `j742s2-evm`. A
part sets the chip's identity registers and leaves out the blocks that part lacks. The table of parts and their cuts:
[soc/overview.md](docs/j784s4/soc/overview.md).

Any other board is one of these machines plus a configuration file for `-readconfig`: the devices on the board,
the GPIO lines between them, and the machine's settings. Three made-up example boards show how:
[boards/README.md](docs/j784s4/boards/README.md).

## Quick start

You need the usual QEMU build dependencies (a C compiler, Python 3, meson's needs, ninja, glib, pixman); QEMU's
own build documentation lists them per distribution.

```sh
git clone <this repository> qemu-j784s4
cd qemu-j784s4
mkdir build && cd build
../configure --target-list=aarch64-softmmu --enable-slirp
make -j"$(nproc)"
```

Check that the machines are there:

```sh
./qemu-system-aarch64 -machine help | grep -E 'j784s4|am69|j742s2'
./qemu-system-aarch64 -machine j784s4-evm,help
```

Boot TI's Linux on the EVM machine. The kernel `Image` and the device tree `k3-j784s4-evm.dtb` come from the root
file system tarball of TI's Processor SDK Linux for the J784S4 (`boot/` in the tarball); the initramfs is your own
(a BusyBox one is enough: a static aarch64 `busybox` and an `/init` that mounts `/proc` and `/sys` and runs `sh`,
packed with `find . | cpio -o -H newc | gzip > initramfs.cpio.gz`):

```sh
./qemu-system-aarch64 -machine j784s4-evm -nographic \
    -kernel Image -dtb k3-j784s4-evm.dtb -initrd initramfs.cpio.gz \
    -append "console=ttyS2,115200n8 rdinit=/init" \
    -nic user -nic user
```

The two `-nic` options are the MCU and MAIN two-port switches, in that order. Storage instead of an initramfs: eMMC
on `-drive if=sd,index=0`, the SD card on `index=1`, the OSPI flashes on `-drive if=mtd,index=0` and `index=1`.
TI's whole boot chain instead of `-kernel`: `-machine j784s4-evm,tiboot3=<tiboot3.bin>` (see [soc/boot.md](docs/j784s4/soc/boot.md)).

Run the model's qtests (no guest images needed; a few minutes):

```sh
make check-qtest-aarch64
```

## Where to go next

| You want to | Read |
|---|---|
| Understand the SoC and how the model is built | [soc/overview.md](docs/j784s4/soc/overview.md), [soc/model-structure.md](docs/j784s4/soc/model-structure.md) |
| Look up an address or an interrupt | [soc/memory-map.md](docs/j784s4/soc/memory-map.md), [soc/interrupts.md](docs/j784s4/soc/interrupts.md) |
| Boot TI's firmware chain | [soc/boot.md](docs/j784s4/soc/boot.md) |
| See what one block models, its registers and tests | [blocks/README.md](docs/j784s4/blocks/README.md) |
| See how much of TI's manual is covered | [status.md](docs/j784s4/status.md) |
| Model your own board without C code | [howto/own-board.md](docs/j784s4/howto/own-board.md), [boards/README.md](docs/j784s4/boards/README.md) |
| Look up an external chip (PHY, PMIC, RTC, expander...) | [chips/README.md](docs/j784s4/chips/README.md) |
| Add a register or a device | [howto/extending.md](docs/j784s4/howto/extending.md) |
| Debug a guest that hangs | [howto/debugging.md](docs/j784s4/howto/debugging.md) |
| Bring your own partial J784S4 model across | [howto/merge-partial-model.md](docs/j784s4/howto/merge-partial-model.md) |
| Keep a branch of your own on our releases | [howto/sync.md](docs/j784s4/howto/sync.md), [CHANGELOG.md](docs/j784s4/CHANGELOG.md) |
| Build from a release with no network | [howto/offline.md](docs/j784s4/howto/offline.md) |
| Work on the tree with a coding agent | [AGENTS.md](docs/j784s4/AGENTS.md), [start.md](docs/j784s4/start.md) |
| Know where the model's facts come from | [soc/sources.md](docs/j784s4/soc/sources.md) |

## Where the code is

- The SoC: `hw/arm/ti-j784s4.c` and the `hw/arm/ti-j784s4-*` files beside it.
- The machines: `hw/arm/j784s4-evm.c`, `j784s4-am69-sk.c`, `j784s4-aquila-am69*.c`, `j784s4-j742s2-evm.c`.
- The devices: one per block under `hw/<area>/`, named `ti-k3-*` when shared across TI's K3 family and
  `ti-j784s4-*` when the J784S4 alone has it (a few from the AM64x model keep their names: `ti-am64-uart`,
  `ti-mailbox`, `ti-rat`; each block's model.md names its files); external chips under `hw/net`, `hw/gpio`, `hw/rtc`, `hw/misc`,
  `hw/sensor`, `hw/ssi` and `hw/block`.
- The example boards: `docs/config/j7/*.cfg` and their device-tree overlays `docs/config/j7/*.dts`.
- The tests: `tests/qtest/j784s4-*-test.c`, the independent ones in `tests/qtest/indep/`, and the guest tests in
  `tests/functional/aarch64/`.

## Relation to upstream QEMU

This is an independent fork of QEMU, not offered upstream. It tracks upstream releases; everything outside the
J784S4 model is upstream's, under upstream's licences (GPL-2.0-or-later for the model's files). Changes to the
model, and any that could break a branch built on it, are listed in [CHANGELOG.md](docs/j784s4/CHANGELOG.md).

TI, Jacinto, Sitara and the part numbers are TI's names; TI's documents are named here, not copied. Read them on
TI's site.
