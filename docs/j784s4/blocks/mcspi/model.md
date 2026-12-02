<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# McSPI

The J784S4's Multichannel SPI controllers: each has four channels (chip selects), a shared 64-byte FIFO, controller
and target modes, and DMA requests per channel. TI's J784S4 TRM (SPRUJ52), section 12.1.5.

## What the model does

- Instances: main_spi0-7 at 0x02100000 + 0x10000 n (GIC SPIs 184-191), mcu_spi0-2 at 0x40300000 + 0x10000 n
  (GIC SPIs 848-850); the lines also reach the R5F cores' VIMs and MAIN2MCU_LVL_INTRTR0.
- Constants HL_REV, HL_HWINFO (FIFO of 64 bytes), REVISION; every register with TI's reset value and access.
- SYSCONFIG / HL_SYSCONFIG SOFTRESET (RESETDONE reads 1 at once); the MAIN PSC0 LPSC 41 / 42 module reset resets
  its four controllers.
- Controller mode: 4-32-bit words sent on QEMU's SSI bus, most significant byte first; transmit/receive,
  transmit-only, receive-only; FORCE and automatic chip select; turbo; TXn_EMPTY, RXn_FULL, TXn_UNDERFLOW, EOW
  interrupts.
- FIFO with XFERLEVEL AEL / AFL and WCNT (word count, EOW, channel halt).
- Word timing in virtual time from the 50 MHz functional clock, CLKD / CLKG / EXTCLK, TCS and INITDLY; a
  round-robin arbiter over the channels with one shift register.
- Target mode on the SoC's internal controller-to-controller links (SYST line bits included).
- DMA request lines to the PDMAs (88 lines). TI's device tree gives the McSPIs no DMA, so TI's Linux uses PIO
  unless an overlay adds it.
- Stubs, stored only: PHA, POL (QEMU's SSI bus has no clock line), the idle and wake-up fields, WAKD, the internal
  link clock mux.

## QEMU properties

- `bit-timing` (default on): words take their SPI clock time. Off: a word completes when loaded.
- `fclk-hz` (default 50 MHz). `bus-name`: each SSI bus is named after its controller, so
  `-device <ssi target>,bus=main_spi3,cs=N` (N 0-3) attaches a target.

## How to use and test it

- Sources: `hw/ssi/ti-mcspi.c`; creation and PSC reset in `hw/arm/ti-j784s4.c`; the PSC's reset pulse in
  `hw/misc/ti-k3-psc.c`.
- qtests: `ti-mcspi-test`, `j784s4-mcspi-regs-test`, `-func-test`, `-target-test`, `-timing-test`, `-dma-test`
  and more; see [tests.md](tests.md). Registers: [registers.md](registers.md). Coverage: [status.md](status.md).

## Known limits and open readings

- No clock line: PHA and POL change nothing; a target is clocked by its initiator's words.
- `-device` targets see "selected", not the chip-select level, so EPOL does not flip them.
- Target mode only on the internal links; no external SSI controller drives a McSPI.
- No clock-stop or idle protocol.
- Readings waiting for hardware (EOT and TXS timing, the reset reach of the LPSC, DMA request behaviour and more)
  are listed in [status.md](status.md).
