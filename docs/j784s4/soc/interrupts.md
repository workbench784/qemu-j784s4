<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Interrupts

How interrupts travel in the model, from a block's output to a core. TI's J784S4 TRM (SPRUJ52), chapter 9
(interrupt architecture: GIC-500, interrupt routers and aggregators), section 6.3.3 (the R5F VIM), and TI's
interrupt appendix of the TRM for the per-line wiring. Block pages name their own lines; this page gives the
shape.

## The A72 side: GIC-500

- QEMU's GICv3 as the GIC-500: distributor at 0x01800000, eight redistributors at 0x01900000, 960 SPIs (INTID 32-991).
- PPIs as TI's device tree says: the generic timers, GIC maintenance, PMU.
- Many blocks drive an SPI directly (UARTs, I2C, McSPI, timers, watchdogs, SDHCI, OSPI, CPSW). SPI numbers follow
  TI's device tree (INTID = SPI + 32).

## Routers

Interrupt routers (`ti-k3-intr`) are crossbars: each output picks one input. The guest programs them through the
system firmware's RM_IRQ_SET message, which the model's DMSC stand-in carries out with TI's resource ranges.

| Router | Base | Inputs / outputs | Outputs that reach the GIC |
|---|---|---|---|
| GPIOMUX_INTRTR0 (MAIN GPIO) | 0x00A00000 | 180 / 64 | 8-63 to SPI 392-447 |
| WKUP_GPIOMUX_INTRTR0 | 0x42200000 | 120 / 32 | 16-31 to SPI 960-975 |
| NAVSS0_INTR_0 | 0x310E0000 | 490 / 512 | 0-63 to SPI 64-127, 64-127 to 448-511, 128-191 to 672-735 |

The other outputs go to the R5F VIMs, the C7x, the CLEC or other routers, as TI's appendix lists.

## Aggregators

The NAVSS interrupt aggregators (`ti-k3-inta`) turn DMA and ring events (global events) into virtual interrupts
(VINTs). The MAIN INTA's 256 VINTs feed NAVSS0_INTR_0's inputs 0-255. The event-to-VINT map is set by RM_IRQ_SET's
event form. The mailboxes and GPIO events also enter the INTA as level inputs.

## The R5F side: VIM

Each R5F core has a Vectored Interrupt Manager (`ti-k3-vim`) with 512 inputs, giving IRQ or FIQ to the core, with
TI's per-line priority, mask, level/pulse type and vector registers. Timers, ESMs, mailboxes, RAT exceptions and
router outputs reach it as TI's appendix lists.

## The C7x and the CLEC

The compute cluster event controller (CLEC) maps SoC events into the C7x cores' event inputs. The GIC's SPI inputs
are tapped so the CLEC sees the same lines.

## Errors: ESM

The error signalling modules (ESM0, MCU_ESM0, WKUP_ESM0) collect error events (ECC, watchdogs, RAT, clock
comparators) and raise their high, low and config interrupts to the GIC and VIMs. See
[../blocks/safety/model.md](../blocks/safety/model.md).

## Tests and pages

Router, aggregator and GIC wiring: [../blocks/interrupts/model.md](../blocks/interrupts/model.md) and its
`tests.md`. SoC-wide test list: [tests.md](tests.md).
