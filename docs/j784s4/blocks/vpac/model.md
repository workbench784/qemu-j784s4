<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# VPAC (Vision Pre-processing Accelerator)

The VPAC is the SoC's imaging pipeline: a hardware thread scheduler (HTS) chains a set of fixed-function
accelerators, the VISS image signal processor, the LDC lens-distortion corrector, the MSC multi-scaler and the NF
noise filter, around a shared SL2 memory, with an interrupt distributor (INTD) and a trace block (CTSET2).
J784S4 has two instances. See TI's J784S4 TRM (SPRUJ52), section 6.7 (6.7.2 subsystem, 6.7.3 VISS, 6.7.4 LDC,
6.7.5 MSC, 6.7.6 NF).

## What the model does

The model's scope is "the registers satisfy the software": TI's drivers can program every block, start a
pipeline and see it finish with the events, counts and status they check. No pixel is read, computed or written.

- **Instances:** VPAC0 at `0x03800000` and VPAC1 at `0x03C00000`, a 2 MiB window each, holding the VPAC top
  registers, CTSET2, INTD, HTS, LDC0 (with its LSE, LUTs and mesh, Y and CbCr windows), MSC, NF and VISS0, each
  with its load/store engine (LSE).
- **Registers:** every register of the window with TI's reset value and per-field access (read/write stored,
  write-1-to-set, write-1-to-clear, write-only reading 0, read-only kept). The identification registers read TI's
  values, so the driver checks before a submit pass. An offset with no register reads 0, drops writes and logs a
  guest error. VISS0's GLBCE window answers only while `VISS_CNTL.GLBCE_EN` is set.
- **INTD:** six outputs, each with a level set and a pulse set of eight event groups; enable and status registers
  with their set and clear views; an output is the OR of status AND enable. Events come from VISS, GLBCE, LDC,
  MSC, NF, the HTS pipelines (`PIPE_DONE_0..6`), the HWA task-done counters and the HTS watchdogs.
- **Interrupt lines:** GIC SPI 168-173 (VPAC0) and 622-627 (VPAC1), the MAIN-to-MCU level router and the MAIN
  R5F cores' VIMs, where those cores are modelled. The C7x copies are not wired.
- **HTS:** setting `PIPE_EN` in a pipeline control register starts that pipeline. Its schedulers read STATE 1,
  enabled producers load `COUNT_PRELOAD`, LDC reads BUSY. After `frame-ns` of virtual time the pipeline
  finishes: `COUNT_POSTLOAD`, the head of pipe's thread count in `TDONE_COUNT`, the accelerators' frame-done and
  task-done events, `PIPE_DONE`, `PIPE_EN` back to 0. Clearing `PIPE_EN` while it runs stops it.
- **Holds and watchdog:** a pipeline using a gated accelerator (VPAC ENABLE bit, `LDC_EN`, `MSC_ENABLE`) or a
  paused scheduler holds. The HWA's watchdog fires after 64K or 128K cycles of the 720 MHz VPAC clock. Releasing
  the hold lets the pipeline finish `frame-ns` later.
- **UTC task done:** a UTC channel's local event counts as task done for the DMA schedulers of a running pipeline
  that name that channel (`TDONE_COUNT`, producer counts up to the buffer depth).
- **LDC:** at frame end every output block is mapped back through the affine, perspective and mesh transforms to
  find the input block it needs; size, bound and memory-overflow errors set `ERR_STATUS` and INTD group 1. The
  first and last bytes of each input block are fetched, so a read from a hole gives the bus read error.
  Ping/pong bank selection for the mesh and LUT memories.
- **MSC:** threads 0 and 1 run only with an enabled input buffer and a mapped, enabled output channel; LSE idle
  status while running; frame-done events; SL2 error capture from a GPIO input.
- **NF:** LSE idle status, frame done, invalid settings logged as guest errors at frame start, SL2 error capture,
  and the clock-stop handshake with its PSC module (a request during a frame is acknowledged at the frame's end).
- **VISS:** free-running clock state, the GLBCE warm-up events, the NSF4V raw-histogram bank switch.
- **Reset and power:** MAIN PSC0 modules 106 (VPAC0) and 112 (VPAC1), TISCI devices 399 and 400; system reset.
  TISCI `CONFIGURE_ISC_IDS` is acknowledged for VPAC0, VPAC1 and DMPAC.
- **Firewalls:** the VPACs' DMSC-side firewalls and SL2 ISC registers are in the DMSC model with their resets;
  they hold no owner after boot.
- **Migration:** registers, running and held pipelines and the timers.

**QEMU property:** `frame-ns` (default 100 us of virtual time), the time a released pipeline takes.

**Not modelled:** pixel processing of any accelerator (output memory is untouched), real frame timing, on-the-fly
and streaming modes fed from CSI, CTSET trace packets and duration mode, the SoC debug cross-trigger (the HTS
ports exist as GPIOs, unconnected), the HTS trigger towards the UTC channels and the TR flow over PSI-L, consumer
decrements and threshold pends, the SL2 memory and its ECC except the LDC and VISS LUT RAMs, enforcement of the
VPAC-internal firewalls, PSA signatures and debug counters (read 0).

## How to use and test it

- Created by the J784S4 SoC (`hw/arm/ti-j784s4.c`); device type `ti-j784s4-vpac`.
- Sources: `hw/misc/ti-j784s4-vpac.c` (top, INTD, HTS), `hw/misc/ti-j784s4-vpac-top.c.inc`,
  `hw/misc/ti-j784s4-vpac-ldc.c`, `hw/misc/ti-j784s4-vpac-msc.c.inc`, `hw/misc/ti-j784s4-vpac-nf.c.inc`, the
  generated register table `hw/misc/ti-j784s4-vpac-regs.c.inc`.
- Qtests: `j784s4-vpac-test`, `j784s4-vpac-regs-test`, `j784s4-vpac-ldc-test`, `j784s4-vpac-msc-test`,
  `j784s4-vpac-nf-test`, `j784s4-vpac0-regcap-test` and others: the full list is in [tests.md](tests.md).
- Registers and their status: [registers.md](registers.md). Coverage: [status.md](status.md).

## Known limits and open readings

- A done pipeline proves the programming was accepted, not that an image would be right.
- Several readings rest on the model's interpretation where TI is silent: whether events latch in the level set
  as well as the pulse set, how the HTS treats a gated accelerator, the scheduler STATE encoding, which
  `TDONE_COUNT` a non-head scheduler gets, the watchdog's clock and whether it repeats, how gaps in the window
  answer, and the LDC block geometry details. Each is marked in the source with a check to run on a board;
  [status.md](status.md) keeps the open list.
