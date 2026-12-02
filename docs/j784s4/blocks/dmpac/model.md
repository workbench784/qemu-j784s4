<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# DMPAC

The depth and motion perception accelerator (DMPAC0): hardware for dense optical flow (DOF) and stereo disparity
(SDE), fed through its own shared L2 by flexible connection modules (FOCO), scheduled by a hardware thread
scheduler (HTS), with a counter/timer set (CTSET), an interrupt aggregator (INTD) and initiator-side controls
(ISCs) on its memory masters. TI's J784S4 TRM (SPRUJ52), section 6.8 (overview 6.8.1); the memory map in 2.1.

## What the model does

Every sub-block has TI's registers at TI's offsets and resets, R/W fields stored, read-only fields kept. Beyond
that, the model gives software the control flow a driver waits for; no pixel is processed.

- **HTS** (DMPAC0_HTS_0): pipelines, HWA and DMA schedulers, producer sockets and pattern adapters. Enabling a
  pipeline starts a frame; its schedulers read active; the frame ends after `frame-ns` (default 50 us) or the
  programmed cycle count, held while a producer socket has no buffer depth.
- **DOF** (DMPAC0_DOF_0, registers 0x0F480000, MMR RAM 0x0F4C0000): enable and start, frame size latched and
  clamped to TI's range, one row of paxels per row-start pulse, ROW_DONE and FRAME_DONE events.
- **SDE**: frame and block events (BLK_DONE, FRAME_DONE) from the image size.
- **FOCO 0/1**: frame-done events.
- **INTD** (DMPAC0_INTD_0): DOF events on inputs 0-4, SDE 16-19, FOCO 20-25, CTSET 193, with latched status and
  the aggregated line to the GIC (SPI 206).
- **CTSET**: ownership commands, the counters' modes (occurrence, duration, watchdog, chaining) and interrupt views.
- **SL2 ISCs** (SDE, DOF read, DOF, FOCO 0, FOCO 1 at 0x45859000 + 0x400 each): region control, address range,
  default Priv-ID (D0h-D4h), lock.

## How to use and test it

- Created by the SoC (`hw/arm/ti-j784s4.c`); top level `hw/misc/ti-j784s4-dmpac-top.c`.
- Sources: `hw/misc/ti-j784s4-dmpac-hts.c`, `hw/misc/ti-k3-dmpac-dof.c`, `hw/misc/ti-k3-dmpac-sde.c`,
  `hw/misc/ti-j784s4-dmpac-foco.c`, `hw/misc/ti-k3-dmpac-intd.c`, `hw/misc/ti-k3-ctset2.c`,
  `hw/misc/ti-j784s4-dmpac-isc.c`, each with a generated register table (`*-regs.c.inc`).
- The qtests: [tests.md](tests.md); registers: [registers.md](registers.md); coverage and open readings:
  [status.md](status.md).

## Known limits

- The flow and disparity engines are TI's own algorithms and are not modelled: no flow vectors, confidence,
  histogram or disparity output; PSA signatures read their reset value.
- The HTS does not start DOF, SDE, FOCO or the DRU, so a DOF frame started by TI's driver never ends.
- On the SoC no CTSET event input is wired: its counters read 0 unless a test drives them.
- The ISCs' attribute rewrite on the bus, the error events and the SL2 data path are not modelled.
