<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Start here: working on the J784S4 model

The start page for a coding agent (or a person) about to change the J784S4 model in this QEMU tree. It takes a few
minutes to read: what the model is, where its code is, how to build, run and test it, and how to add to it. The
short rules are in [AGENTS.md](AGENTS.md); the user's view is in [README.md](README.md).

## What the model is

A QEMU model of TI's J784S4 SoC (Jacinto 7: TDA4VH88, TDA4AH88, TDA4VP88, TDA4AP88, the AM69 parts, and the smaller
J742S2 die). It is TI's K3 family: eight Cortex-A72 cores in two clusters, eight Cortex-R5F cores (MCU and MAIN
domains), four C7x DSPs, and many peripherals in three domains (WKUP, MCU, MAIN). The SoC in one page:
[soc/overview.md](soc/overview.md).

The goal: TI's own, unmodified software (boot images, system firmware's interfaces, U-Boot, TF-A, OP-TEE, Linux,
TI's RTOS programs) runs on the model as on a board, and the model does what TI's documents say for every block that
software uses, each behaviour shown by a qtest. "Works" means "works for the software we ran"; every block has open
points, listed in its `status.md` ([status.md](status.md) for all of them).

## Layout

| Path | What |
|---|---|
| `hw/arm/ti-j784s4.c`, `include/hw/arm/ti-j784s4.h` | The SoC: its blocks, addresses, interrupts, parts and their cuts |
| `hw/arm/ti-j784s4-*.c`, `*.c.inc` | SoC helpers (firewalls, pads, power gating, unmodelled regions) and generated tables |
| `hw/arm/j784s4-evm.c`, `.h` | The `j784s4-evm` machine: board devices, boot paths, machine options |
| `hw/arm/j784s4-am69-sk.c`, `j784s4-aquila-am69*.c`, `j784s4-j742s2-evm.c` | The other machines, built on `j784s4-evm` |
| `hw/<area>/ti-k3-*.c` | Blocks shared across TI's K3 family (UART, I2C, McSPI, MCAN, CPSW, UDMA, ...) |
| `hw/<area>/ti-j784s4-*.c` | Blocks the J784S4 alone has |
| `hw/misc/ti-dmsc*.c` | The system controller stand-in: answers TI's TISCI messages |
| `docs/config/j7/` | Example boards: `-readconfig` files and device-tree overlays |
| `tests/qtest/j784s4-*-test.c`, `ti-k3-*-test.c` | The model's qtests |
| `tests/qtest/indep/` | Independent qtests, written from TI's documents alone |
| `tests/functional/aarch64/` | Guest tests: boot TI's images and check what they print |

How the pieces fit: [soc/model-structure.md](soc/model-structure.md). Per block: [blocks/README.md](blocks/README.md);
each block's `model.md` names its files, `registers.md` its registers, `tests.md` its test cases.

## Build

QEMU's usual build dependencies, then:

```sh
mkdir build && cd build
../configure --target-list=aarch64-softmmu --enable-slirp
make -j"$(nproc)"
```

- Only the aarch64 system target is needed; `--disable-docs` saves time if you do not need QEMU's manual.
- While iterating, build just what you use: `ninja qemu-system-aarch64 tests/qtest/j784s4-<name>-test`.
- ccache helps a lot on rebuilds: `../configure --cc='ccache gcc' --cxx='ccache g++' ...`.
- A memory-tight machine links faster and smaller with lld: add `-Dc_link_args=-fuse-ld=lld
  -Dcpp_link_args=-fuse-ld=lld`.

## Run a machine

`./qemu-system-aarch64 -machine help` lists the machines; `-machine j784s4-evm,help` lists a machine's options with
their descriptions. The ones you meet first:

| Option | What it does |
|---|---|
| `part=` | The part the board carries (`tda4vh88` default, `tda4vp88`, ...; table in [soc/overview.md](soc/overview.md)) |
| `tiboot3=`, `tispl=` | Boot TI's chain from `tiboot3.bin` (MCU R5F first) or from `tispl.bin` (A72 first) |
| `bootmode=` | The boot mode pins: `emmc`, `sd`, `ospi` |
| `device-type=`, `efuse=`, `smpkh=` | GP, HS-FS or HS-SE, and the fuse words of a secure part |
| `mcu-r5f=on`, `r5f=all`, `r5-lockstep=` | Which R5F clusters run code, and lockstep (`r5f=all` needs several GB of host memory) |
| `ospi0-flash=`, `ospi1-flash=` | The flash part on each OSPI controller |
| `dtbo=` | Device-tree overlays the machine applies to the guest's tree, colon-separated |
| `console-uart=` | Which MAIN UART is the console |
| `psc-gate=`, `ctrlmmr-lock=` | How strict the model is about power domains and locked control registers |
| `offscope-alarm=off` | Silences the warning when a guest uses a block that is modelled at register level only |

### Linux directly

The kernel `Image` and `k3-j784s4-evm.dtb` come from the root file system tarball of TI's Processor SDK Linux for
the J784S4 (`boot/`); QEMU starts the kernel at EL2 with its own PSCI. The initramfs is your own, e.g. a static
aarch64 BusyBox with an `/init` that mounts `/proc` and `/sys` and runs `sh`, packed with
`find . | cpio -o -H newc | gzip > initramfs.cpio.gz`.

```sh
./qemu-system-aarch64 -machine j784s4-evm -nographic \
    -kernel Image -dtb k3-j784s4-evm.dtb -initrd initramfs.cpio.gz \
    -append "console=ttyS2,115200n8 rdinit=/init" \
    -nic user -nic user
```

- `-nic` options bind in a fixed order: MCU CPSW2G, MAIN CPSW2G, then the CPSW9G ports 1-8.
- eMMC: `-drive if=sd,index=0,file=emmc.img,format=raw`; SD card: `index=1`; OSPI flashes: `-drive if=mtd,index=0`
  and `index=1`.

### TI's boot chain

```sh
./qemu-system-aarch64 -machine j784s4-evm,tiboot3=tiboot3.bin,bootmode=sd -nographic \
    -drive if=sd,index=1,file=sd.img,format=raw
```

The ROM stand-in places `tiboot3.bin` as the chip's ROM would; the R5 SPL then loads TI's system firmware and
`tispl.bin` from the boot medium. Secure parts: `device-type=hs-fs` with the matching images. Details:
[soc/boot.md](soc/boot.md).

### A board from configuration

A board other than TI's EVM needs no C code: a file for `-readconfig` adds its devices, the wires between them and
the machine's settings. The example boards are in `docs/config/j7/`:

```sh
./qemu-system-aarch64 -readconfig ../docs/config/j7/kowalski.cfg \
    -machine dtbo=k3-j784s4-evm-quad-port-eth-exp1.dtbo:kowalski.dtbo \
    -kernel Image -dtb k3-j784s4-evm.dtb -initrd initramfs.cpio.gz \
    -append "console=ttyS2,115200n8 rdinit=/init" -nographic
```

Building the overlay and the `-nic` lines: [boards/kowalski.md](boards/kowalski.md#run-it); the board pages give
paths from the source root, this page from `build/`. Each `.cfg` starts with the full command line it expects
(overlays, `-nic` order). The boards:
[boards/README.md](boards/README.md); the chips they use: [chips/README.md](chips/README.md); making your own:
[howto/own-board.md](howto/own-board.md).

### Seeing what the guest does

- `-d unimp,guest_errors -D qemu.log`: accesses to registers the model does not implement, and guest mistakes. The
  first thing to read when a guest stalls.
- `-trace 'ti_k3_*'`, `-trace 'ti_j784s4_*'`: the model's trace events (listed in each `hw/<area>/trace-events`).
- `-gdb tcp:127.0.0.1:1234 -S` and `gdb-multiarch` (`target remote :1234`): stop at reset and step the guest.
- `-monitor stdio` or a QMP socket: `info mtree` shows the memory map as the model built it, `info qtree` the
  devices.

More: [howto/debugging.md](howto/debugging.md).

## Test

### qtests

qtests start QEMU with no guest code and drive registers from the test program. They are quick and need no images.

```sh
make check-qtest-aarch64                                   # the whole aarch64 qtest suite
pyvenv/bin/meson test --list | grep -E 'j784s4|j742s2|am69|aquila|ti-k3|indep|tca6424'   # the model's tests
pyvenv/bin/meson test --num-processes 4 qtest-aarch64/j784s4-evm-test
```

One case of one test, run directly from the build folder:

```sh
QTEST_QEMU_BINARY=./qemu-system-aarch64 tests/qtest/j784s4-evm-test -l          # list case paths
QTEST_QEMU_BINARY=./qemu-system-aarch64 tests/qtest/j784s4-evm-test -p /aarch64/<case>
```

meson keeps the full output in a test log in the build folder. That log records each test's environment: do not paste it whole into
a bug report or a commit.

### Independent tests

`tests/qtest/indep/` holds tests written from TI's documents alone, without reading the model, and listed in
`qtests_indep` in `tests/qtest/meson.build`. They catch the model agreeing with itself rather than with TI. When one
fails, fix the model. Never weaken one to pass.

### Guest tests

The functional tests boot TI's images (Linux, U-Boot, the firmware chain) and check what they print. They download
TI's Processor SDK tarball once into QEMU's functional-test cache, and are marked as needing large storage:

```sh
export QEMU_TEST_ALLOW_LARGE_STORAGE=1
make check-functional-aarch64                              # all aarch64 functional tests: long
```

One test:

```sh
export QEMU_TEST_QEMU_BINARY=$PWD/qemu-system-aarch64
export PYTHONPATH=../python:../tests/functional
pyvenv/bin/python3 ../tests/functional/aarch64/test_j784s4_kowalski.py
```

QEMU's guide to the functional tests is `docs/devel/testing/functional.rst`. Each test file's header says what it
boots and checks. They take minutes each; run the ones that boot through your change.

## Change the model

### Before you start

- Find the block: [blocks/README.md](blocks/README.md), then its `model.md`, `registers.md` (each register's
  status) and `tests.md`. The source file's header is the most detailed note.
- Read TI's document for the behaviour: TI's J784S4 TRM (SPRUJ52) section, the register workbook row, the data
  sheet. Check that the model does not do it already (a qtest may show it under another name).

### Add or finish a register

1. Find the register's region: most blocks are a QEMU device with `MemoryRegionOps` read and write callbacks;
   registers the model keeps at their reset value come from the generated tables.
2. Implement the behaviour TI documents: reset value, read-only and write-1-to-clear bits, side effects
   (interrupts, DMA, state changes). Keep it in the device's state struct and its `VMStateDescription`.
3. Add a qtest case that shows the behaviour from the guest's side: write, read back, check the effect. Name the TI
   section in a comment.
4. Where TI's documents leave the behaviour open, choose, and write a `HW-VERIFY` comment naming the area and what to read on a chip
   next to the choice.
5. Build, run the block's tests, then `make check-qtest-aarch64` if you touched shared code.

### Add a device to the SoC

1. Write the device under `hw/<area>/` (`ti-k3-<name>.c` if other K3 chips have it, `ti-j784s4-<name>.c` if not),
   with its `Kconfig` entry and `meson.build` line.
2. Instantiate it in `hw/arm/ti-j784s4.c`: the base address and interrupts from TI's memory map and interrupt
   tables ([soc/memory-map.md](soc/memory-map.md), [soc/interrupts.md](soc/interrupts.md)). The region then leaves
   the unimplemented catch-all.
3. If a part lacks the block, leave it out for that part the way the existing cuts do.
4. Add `tests/qtest/j784s4-<name>-test.c` and list it in `tests/qtest/meson.build`, in one of the `qtests_aarch64`
   lists guarded by `CONFIG_J784S4_EVM`.
5. If TI's Linux or U-Boot drives the block, run the guest test that boots through it.

### Add an external chip

PHYs, PMICs, RTCs, I/O expanders and sensors are ordinary QEMU devices on an I2C, SPI or MDIO bus. Give each its
own properties and GPIO lines so a board file can add it with `-device`; never tie it to one board. The existing
ones: [chips/README.md](chips/README.md).

Step by step, with worked examples: [howto/extending.md](howto/extending.md).

## Your change is done when

- Each new or changed behaviour has a qtest case, and the block's tests and `make check-qtest-aarch64` pass.
- The guest tests that go through your code pass.
- No independent test was weakened.
- Guesses carry `HW-VERIFY` lines.
- A change that can break someone's board file or command line (a renamed option, property or type, a changed
  default) has its line in [CHANGELOG.md](CHANGELOG.md).

## How-tos

| How-to | For |
|---|---|
| [howto/extending.md](howto/extending.md) | Adding registers, devices and chips, in detail |
| [howto/own-board.md](howto/own-board.md) | A board of your own as a configuration file, around the three example boards |
| [howto/debugging.md](howto/debugging.md) | A guest that hangs or a test that fails: gdb, the monitor, traces, logs |
| [howto/merge-partial-model.md](howto/merge-partial-model.md) | Bringing your own partial J784S4 model's blocks and tests across |
| [howto/sync.md](howto/sync.md) | Keeping your branch on our releases; the stable extension points |
| [howto/offline.md](howto/offline.md) | Building from a release bundle with no network |

## Words you will meet

- **K3**: TI's SoC family (AM64x, AM62x, J721E, J784S4, ...); many devices here are shared across it.
- **DMSC, TISCI**: the system controller and its message protocol; Linux and U-Boot ask it for clocks, power and
  resources. The model answers in C (`hw/misc/ti-dmsc.c`).
- **Secure proxy**: the mailbox hardware that carries TISCI messages.
- **NAVSS, UDMA, ring accelerator, PSI-L**: TI's DMA system, used by Ethernet, UART DMA and memcpy.
- **CTRL_MMR**: the control registers (pad mux, MAC addresses, boot mode, locks).
- **tiboot3.bin, tispl.bin**: TI's boot images; the first runs on the MCU R5F and loads the system firmware and the
  second (TF-A, OP-TEE, the A72 U-Boot SPL).
- **Part**: one of TI's orderable base part numbers on a die; `part=` sets its identity and cuts.
- **HW-VERIFY**: a comment marking a modelling choice TI's documents do not settle, to read on a real chip.
