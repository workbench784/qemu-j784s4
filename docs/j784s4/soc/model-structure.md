<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# How the model is built

The model is a QEMU SoC object, a set of machines that add a board around it, and one QEMU device per hardware
block. This page says where each part lives in the QEMU tree and how they fit together.

## The SoC object

- `hw/arm/ti-j784s4.c`, `include/hw/arm/ti-j784s4.h`: the SoC. It creates the CPUs, the GIC, the RAMs and every
  device, wires interrupts and DMA, and maps each device at TI's address.
- Address windows TI maps but the model has no device for are covered by catch-all regions at lower priority:
  reads return 0, writes are dropped, and each access is logged under `-d unimp` with the block's name
  (`hw/misc/unimp.c`). A device always wins over the catch-all at the same address.
- Each R5F core has its own address view: its TCMs, VIM and RAT at the core's private addresses above the SoC map.
- Power gating: `hw/arm/ti-j784s4-psc-gate.c` makes a block whose power domain (LPSC) is off answer as TI documents.
- The out-of-scope alarm: `hw/arm/ti-j784s4-offscope.c` warns once when a guest drives a block the model only stubs.
- SoC properties: `soc-variant` (J784S4, J742S2, TDA4xP) and the cut switches (`has-gpu`, `has-serdes0`,
  `has-vpac0`, `has-vpac1`, `has-codec1`, `has-ufs`, `has-c7x`, `has-dmpac`, `fused-cuts`), which a machine's
  `part=` sets.

## The machines

- `hw/arm/j784s4-evm.c`: `j784s4-evm`, TI's EVM. It adds the board: the PMIC, the board ID EEPROM, PHYs, I/O
  expanders, the boot path. Its children `am69-sk` (`hw/arm/j784s4-am69-sk.c`), `j742s2-evm` and
  `aquila-am69-dev`, `aquila-am69-clover` (`hw/arm/j784s4-aquila-am69*.c`, under the abstract `aquila-am69`) reuse it.
- Machine properties choose the boot path (`tispl=`, `tiboot3=`, `bootmode=`), the console UART, which R5F clusters
  run code (`r5f=`), the part, and the PHY on each Ethernet port.
- A board other than TI's needs no C code: a `-readconfig` file adds its devices (`-device`), wires (GPIO lines
  between devices, `gpio-wire`) and settings (`-global`).

## Generated tables

Register reset values, the pad map, PLL defaults and the TRM memory map are generated from TI's public register
workbook and data sheets into `hw/arm/ti-j784s4-*.c.inc` and `hw/misc/*-regs.c.inc`. Each file names its generator
in its header; they are not edited by hand.

## Devices

One QEMU device per block, under `hw/<area>/`: `ti-k3-*` for blocks shared across TI's K3 family, `ti-j784s4-*` for
J784S4-only ones; a few come from the AM64x model and keep its names (`ti-am64-uart`, `ti-mailbox`, `ti-rat`). The device's source file header is
its most detailed note: sources, what it models, what it leaves out, and every reading still to check on hardware
(marked `HW-VERIFY`). The public note per block is `../blocks/<block>/model.md`.

## Stand-ins for firmware

Where TI's firmware runs on a core the model does not execute, a C model answers in its place:

- The system controller (DMSC): `hw/misc/ti-dmsc.c` and its J784S4 data answer TISCI messages (devices, clocks,
  resources, processors, security) over the secure proxies.
- The boot ROM: QEMU places the first boot image as the ROM would and leaves the boot data where TI's code reads it.
- The C7x DSPs: memories, mailboxes and a message-service stand-in, so A72 software that starts them sees them run.

## Tests

- qtests in `tests/qtest/j784s4-*-test.c`: one or more per block; `tests/qtest/indep/` holds tests written from TI's
  documents alone, independently of the model's code. Each block's `tests.md` lists its cases; the SoC-wide list is
  [tests.md](tests.md).
- Functional tests boot TI's images (Linux, the firmware chain) on the machines.

## A visual

[diagram.html](diagram.html) is a block diagram of the SoC coloured by how far each block is modelled.
