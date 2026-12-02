<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Interrupts (GIC-500, interrupt routers, CLEC, R5F VIM)

The J784S4 carries interrupts from its peripherals to the cores in three layers: the A72 clusters' GIC-500
interrupt controller; interrupt routers that pick which peripheral lines reach a limited set of controller inputs;
and per-core controllers on the other cores, the C7x clusters' event controller (CLEC) and each R5F core's vectored
interrupt manager (VIM). TI's J784S4 TRM (SPRUJ52), chapter 9 (9.1 architecture, 9.2 GIC-500 and CLEC, 9.3
routers) and section 6.3 for the R5F VIM. The NAVSS event aggregators (INTA) are on the navss-dma page.

## What the model does

GIC-500 (QEMU's GICv3 with two J784S4 properties, off for other machines):
- `iidr` reports TI's implementer ID (0x0001143B) in the distributor, redistributors and ITS.
- `gic500-impdef` gives TI's GICD_TYPER (0x007B04FE, message-based SPIs supported), the SPI and PPI level status
  registers, the error and tracking registers, TI's ITS type and table base values, and redistributor reset values.
- Message-based SPIs: the set and clear registers of the distributor and the frame at 0x01810000 raise and lower
  SPIs. The translater window at 0x01000000 turns a device's MSI write into an ITS translation with that DeviceID,
  as TI's Linux expects of this SoC.
- Every peripheral with a model drives its GIC SPI at TI's number.

Interrupt routers (one model, eight instances: WKUP_GPIOMUX, GPIOMUX, MAIN2MCU level and pulse, CMPEVENT, TIMESYNC,
the main NAVSS router and the MCU NAVSS router):
- PID and one MUXCNTL register per output (enable bit 16, a mux field as wide as the inputs need). An enabled output
  carries the selected input's level; a mux past the inputs keeps the output low and is logged.
- Outputs reach the GIC, the R5F VIMs, ESM and other routers at the numbers of TI's interrupt appendix; inputs are
  wired from every source that has a model (MCAN, MMCSD, I2C, UART, McSPI, timers, GPIO, CPSW and more). Outputs whose
  only destination is an R5F core not present as a CPU are logged.
- Linux never writes the routers: the system firmware model programs them when the guest asks for an interrupt
  route through TISCI. The NAVSS router's virtualisation aliases are mapped.

CLEC (0x78000000, 128 MiB, 2048 events, one 64 KiB page per event):
- Each event's map and route register (with TI's reset and writable mask), send and clear registers, the pending
  and dropped event flags, and the secure and non-secure lock registers. Privilege and address errors as the TRM
  describes, so an A72 takes a synchronous external abort.
- An event is a rising input or a send register write. Routing sends it to a C7x core, to one of the 64 SoC event
  outputs (which return to the GIC at TI's SPI numbers), or drops it. The ESM outputs follow TI's fixed map.
- Every GIC SPI input line is also a CLEC input, as on the chip; the IPC set registers of the control module and the
  access error lines are wired.

R5F VIM (each modelled R5F core, at 0x40F80000 for the MCU cores and 0x0FF80000 for the MAIN cores, in the core's own
view):
- 512 inputs, IRQ and FIQ outputs. Raw, status, enable, IRQ/FIQ map and level/pulse type per group of 32; 4-bit
  priority and vector address per input; the prioritised pending and active registers, with a nesting stack when
  software reads the vector.
- The R5F cores' MPIDR affinity follows the TRM, so TI's firmware finds its VIM.

Not modelled: pulse-type router outputs (levels are forwarded; QEMU's GIC catches the rising edge); firewalls;
1-of-N SPI distribution; the CLEC's DRU and A72 event destinations, external event numbers 64-127, its internal
error events and routing table ECC; VIM lockstep and bus compare; GIC PIDR/CIDR stay QEMU's (TI's Linux needs them).

## How to use and test it

- QEMU types: `arm-gicv3` with properties `iidr` and `gic500-impdef`; `ti-k3-intr` (routers); `ti-k3-clec`;
  `ti-k3-vim`.
- Source files: `hw/intc/arm_gicv3*.c`, `hw/intc/arm_gicv3_its.c`, `hw/intc/ti-k3-intr.c`, `hw/misc/ti-k3-clec.c`,
  `hw/intc/ti-k3-vim.c`; wiring in `hw/arm/ti-j784s4.c`.
- To follow an interrupt in a guest, `-d guest_errors,unimp` logs router outputs to absent cores and unwired inputs.
- The tests: [tests.md](tests.md). The registers: [registers.md](registers.md). Coverage and open readings:
  [status.md](status.md).

## Known limits and open hardware readings

- A few hundred router input rows have no source yet, because their block has no model (for example USB, PCIe,
  VPAC); each stays low.
- The router input counts are the highest input of TI's appendix plus one; the CLEC external event number is taken
  as bits 15:8 as the TRM text and TI's U-Boot use, against the register workbook's narrower field.
- The CLEC page formula comes from TI's U-Boot, which runs on silicon; TI's workbook does not state it. The full
  list: [status.md](status.md).
