<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Audio: McASP and ATL

The Multichannel Audio Serial Ports (McASP0-4) move PCM audio between memory and codecs over I2S/TDM serial lines;
software sees a configuration port (CFG) and a data port fed by DMA. The Audio Tracking Logic (ATL0) generates
audio clocks (ATCLK) and nudges them by parts per million to follow another clock domain. TI's J784S4 TRM
(SPRUJ52), sections 12.5.1 (ATL) and 12.5.2 (McASP).

## What the model does

**McASP** (`ti-mcasp`, `hw/audio/ti-mcasp.c`):
- Five instances `mcasp0`-`mcasp4`, CFG port 8 KiB at 0x02B00000 + 0x10000 n; GIC SPI 544 + 2 n (transmit) and
  545 + 2 n (receive), level.
- Every register of TI's workbook at its reset value, with its access type (R/W, read-only, write-1-to-clear); PID
  0x44307B02.
- GBLCTL with its RGBLCTL/XGBLCTL aliases; serializer transmit readiness (XRDY) from XSRCLR, SRMOD and XBUF writes;
  XBUF and RBUF as one buffer; XSTAT/RSTAT write-1-to-clear; the transmit and receive interrupt lines from the
  enabled flags.
- Pins used as GPIO (PFUNC, PDIR, PDOUT, PDSET, PDCLR, PDIN), with qdev lines `pin-in` and `pin-out` for board
  wiring.
- The PDMA channels of each McASP read and write its DATA port on the McASP's DMA events; a stopped destination
  channel holds its data until the host flushes it, so a driver's teardown completes.
- Reset with the machine's system reset. TI's Linux `davinci-mcasp` driver probes.

**ATL** (`ti-j784s4-atl`, `hw/misc/ti-j784s4-atl.c`):
- One module with four instances at 0x200 + 0x80 i (PPMR, BBSR, ATLCR, SWEN, BWSMUX, AWSMUX, PCLKMUX); REVISION
  0x0A072100.
- Clock output `atclk<i>`: with SWEN set, the core clock / (INT_DIV + 1), adjusted by PPM_SET / 2^20 (up or down by
  PPM_SD); stopped with SWEN clear. The model gives the average frequency, not the stolen-pulse pattern.
- The measuring circuit (BBSR) counts between the selected AWS and BWS word-select inputs.

## Not modelled

Serial clocks, frame sync, TDM slot sequencing and data shifting (no underrun or overrun), the format units, DIT,
loopback, AMUTE, clock-failure detection, the McASP AFIFO (status reads 0), the idle handshake; no audio codec on
the board's I2C. Writes to these registers are logged under `-d unimp`. Audio is outside the model's main scope: the
out-of-scope alarm names it when a guest uses it.

## How to use and test it

- Created by the SoC (`hw/arm/ti-j784s4.c`). Wire a McASP pin with `-global` or a board configuration file to
  `pin-in`/`pin-out`.
- Tests: [tests.md](tests.md) (`j784s4-mcasp-test`, `j784s4-atl-test`, a behaviour case file). Registers:
  [registers.md](registers.md). Coverage and open readings: [status.md](status.md).

## Known limits

GBLCTL bits latch at once although no serial clock runs; XTDMSLOT/RTDMSLOT read 0; PDCLR reads 0; the GPIO
registers carry AXR bits 3:0 only; ATCLK stops while SWEN is clear and its PPM adjustment is exact on average. Each
is a reading still to check on a board: [status.md](status.md).
