<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# I2C and I3C (I2C0-6, MCU_I2C0-1, WKUP_I2C0; MCU_I3C0-1)

The J784S4 has ten I2C controllers (seven in the main domain, two in the MCU domain, one in the wake-up domain),
each able to act as bus controller or target with 32-byte receive and transmit FIFOs, and two Cadence I3C
controllers in the MCU domain. TI's J784S4 TRM (SPRUJ52), sections 12.1.3 (I2C) and 12.1.4 (I3C).

## What the model does

I2C (`ti-k3-i2c`), every instance at TI's address:

| Instances | Base |
|---|---|
| I2C0-6 | 0x02000000 + 0x10000 n |
| MCU_I2C0, MCU_I2C1 | 0x40B00000, 0x40B10000 |
| WKUP_I2C0 | 0x42120000 |

- Every register and field with TI's reset and access; 8-, 16- and 32-bit accesses (bits 31:16 reserved; the data
  register moves one byte per access). The revision registers make TI's Linux pick the right register map.
- Controller mode complete: START, address phase (7- and 10-bit), byte-by-byte transfer through the FIFOs with
  DCOUNT, STOP or a held bus without STP, repeated start, NACK handling (a STOP follows by itself, so TI's SBL can
  read on after an absent device), the START byte, and HS mode on the instances that support it.
- FIFOs: thresholds, RRDY/XRDY at threshold, draining (RDR/XDR) when its enables are set, overflow and underflow
  (ROVR, XUDF), access errors (AERR), FIFO clear, BUFSTAT. FIFO depth is a property (`fifo-depth`, default 32).
- Interrupts: raw status, masked status, the legacy STAT/IE view, EOI. The line goes to the GIC, the MAIN2MCU
  router and the R5F VIMs at TI's numbers.
- Bus timing: each SCL period follows the prescaler and SCLL/SCLH formula of the TRM against a 96 MHz functional clock
  (property `sys-clk-hz`), so a transfer takes the time it would take on the bus.
- Target mode: a `ti-k3-i2c-target` device plugged onto another bus answers for the controller at its own addresses
  and the general call; the controller then receives or transmits through its FIFOs.
- Arbitration loss: a GPIO input `arbitration` stands for another controller on the bus; the controller loses and
  raises AL as the TRM describes.
- Idle and wake: the SYSC idle modes answer the PSC's clock stop request; a START while stopped wakes the module.
- SYSTEST: functional line readback, loop-back mode, SCL clock test mode, and direct SCL/SDA control used by the
  Linux and U-Boot bus recovery.
- Module reset: the PSC's LPSC module resets reset the controllers of that LPSC (not the targets on their bus);
  software reset (SRST) likewise.
- Board devices on the buses (EEPROMs, I/O expanders, the PMIC, the RTC) are separate models attached by the board.

I3C (`ti-k3-i3c`), stubbed: core at 0x40B88000 / 0x40B98000, MMR at 0x40B80000 / 0x40B90000. Every register reads
TI's reset and keeps its read/write fields; the interrupt enable, mask and status registers work as one state per
side; the interrupt outputs go to the GIC, CLEC, R5F VIMs and MCU ESM at TI's numbers, held low. Only power, clock
and reset are in scope.

Not modelled: I2C DMA, SCCB, debug suspend and local clock activity control (not on this chip; stored and logged);
clock stretching by a target, bus-busy detection of another controller's traffic, 10-bit own addresses in target
mode, the noise filter. I3C: the bus and its targets, the command/data/IBI FIFOs (a queued command never completes),
DAA, IBI, hot-join, the target role, the ASF safety block. No TI device tree enables I3C on J784S4.

## How to use and test it

- QEMU types: `ti-k3-i2c`, `ti-k3-i2c-target`, `ti-k3-i3c`. Boards attach targets through `ti_k3_i2c_bus()`.
- Source files: `hw/i2c/ti_k3_i2c.c`, `include/hw/i2c/ti_k3_i2c.h`, `hw/misc/ti-k3-i3c.c`; wiring in
  `hw/arm/ti-j784s4.c`; module resets in `hw/misc/ti-k3-psc.c`; board targets in `hw/arm/j784s4-evm.c` and
  `hw/arm/j784s4-am69-sk.c`.
- TI's Linux `i2c-omap` and U-Boot drivers run unchanged; the AM64x and OMAP machines keep QEMU's `omap_i2c`.
- The tests: [tests.md](tests.md). The registers: [registers.md](registers.md). Coverage and open readings:
  [status.md](status.md).

## Known limits and open hardware readings

- The functional clock is a property, not taken from the clock tree.
- TI's two reset tables disagree on which LPSC resets I2C1-6; the model follows one and marks it for a board check.
- Readings TI's text leaves open (ARDY after a read, a 16- or 32-bit data access, ignored own-address bits, the I3C
  retaining-register and GPIR offsets) are listed in [status.md](status.md).
