<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Address translation: RAT and PVU

Two blocks change the address a bus transaction carries. The Region Address Translator (RAT) sits in front of each
R5F core and maps up to 16 regions of its 32-bit view onto the SoC's 48-bit address space. The Peripheral
Virtualization Unit (PVU) sits in the MAIN NAVSS and translates "virtual" (intermediate) DMA addresses through
TLBs software fills, so a guest OS under a hypervisor can program DMA with its own addresses. TI's J784S4 TRM
(SPRUJ52), sections 8.3 (PVU), 8.4 (RAT), 6.3.4 (the R5F's RAT registers) and 2.5 (RAT regions of the map).

## What the model does

**RAT** (`ti-rat`, `hw/misc/ti-rat.c`, shared with the AM64x model):
- One RAT per R5F core, its registers at 0x40F90000 (MCU cores) or 0x0FF90000 (MAIN cores) in that core's own view
  only. 16 regions, PID 0x66801100, CONFIG 0x00300210.
- A region with EN set maps its input range onto the translated base; the core's TCMs are served by the core and
  never translated; the NON_RAT ranges of each R5 view (TRM tables 2-7, 2-9 to 2-11) always reach the SoC map
  directly.
- Region sizes from 1 byte to 4 GiB. A transaction that crosses a region boundary is logged in the exception
  logging registers (HEADER0/1, DATA0-3), sets the pending bit and raises the core's exception interrupt (a level)
  to its VIM and to the ESM. Reading DATA3 releases the log.
- An 8-byte access (LDRD/STRD) is split into two 32-bit register accesses, as TI's boot code expects.

**PVU** (`ti-k3-pvu`, `hw/misc/ti-k3-pvu.c`, `hw/misc/ti-k3-pvu-core.c`):
- NAVSS0 PVU0 and PVU1, each with its configuration registers, 64 TLBs of 8 entries, the 4 KB TLB window and its
  ALIAS64K view; PVU0 also has its two timeout gaskets (TOG).
- 48-bit addresses; page sizes 4 KB, 16 KB, 64 KB, 2 MB, 32 MB, 512 MB, 1 GB and 16 GB. TLB selection by virtID and
  DMA class (PVU_VIRTID_MAP1/2), chaining, secure/non-secure entries, read/write/execute permissions.
- A miss or permission fault is logged (one at a time, further ones counted per TLB) and raises EXP_INTR; the
  faulted access returns a bus error and zeros.
- Transactions that are not intermediate (atype other than 1) pass unchanged; a disabled PVU or TLB passes them
  untranslated.
- Who sends virtual transactions: the VPAC LDC reads and the R5F cores when their CBASS QoS map sets atype 1.
  Tests and debugging can probe a translation with the QOM property `translate` and read `probe-result`.

## How to use and test it

- Both are created by the SoC (`hw/arm/ti-j784s4.c`); no option to set.
- Tests: [tests.md](tests.md) (`j784s4-pvu-test` and a behaviour case); the RAT's own cases run R5 code under TCG
  in the R5F tests. Registers: [registers.md](registers.md). Coverage and open readings: [status.md](status.md).

## Known limits

- PVU: UDMA channels do not yet carry a virtID or atype into the PVU (the NAVSS0_DMA_VIRTID registers are modelled
  but not wired to it). PPERM is read as six enables, not as TI's four disable bits. Memory attributes are stored
  only (QEMU's bus carries none). Lookup latency is not modelled.
- RAT: a crossing made by an access QEMU splits into several (LDM/STM, cache line fills) over a region smaller than
  32 bytes is not logged. Overlapping regions: the first enabled region wins.
- Open readings on a board (a crossing access carried out whole, DISABLE_INTR masking only the line, the source IDs
  of the MAIN R5F clusters, the PVU's fault address): in [status.md](status.md).
