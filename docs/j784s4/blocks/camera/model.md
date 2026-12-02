<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Camera interfaces (CSI-2 RX and TX)

The camera interfaces take MIPI CSI-2 streams from image sensors and hand their frames to memory through a
dedicated block-copy DMA (BCDMA), and send CSI-2 streams out. CSI_RX_IF0-2 each sit behind a D-PHY receiver
(DPHY_RX0-2); CSI_TX_IF0-1 transmit. TI's J784S4 TRM (SPRUJ52), section 12.7 (CSI_RX_IF 12.7.1, DPHY_RX 12.7.2,
CSI_TX_IF 12.7.3).

## What the model does

- **CSI_RX_IF0-2** at 0x04500000 + n x 0x10000 (shim, Cadence CSI-2 receiver at +0x4000, interrupt distributor
  at +0x8000) and **DPHY_RX0-2**, each receiver linked to its D-PHY. Every register with TI's reset and access.
  Stream start and stop with their status bits, the shim's write lock, lane stop state once a lane is enabled and
  out of reset, the stream monitors, frame counters and monitor timer, the INTD set/clear views. Interrupts per
  instance: CSI_IRQ (GIC SPI 152 + 4n), CSI_ERR_IRQ (153 + 4n), CSI_LEVEL (154 + 4n); ASF errors to ESM0.
- **DPHY_RX**: lanes become ready when the driver's power-on sequence is done; the lane-ready and ULPS bits, the
  low-power override and the default-pattern HS self-test (BIST) procedures of 12.7.2.3.1 complete at once.
- **Frame source.** TI defines none; the model's own: while a stream runs and the clock lane and data lane 0 are
  up, a sensor sends one frame every 1/30 s of virtual time on virtual channel 0 (frame start, 480 lines of
  YUV422 8-bit at 1280 bytes, frame end), numbered 1-0xFFFF. `-global ti-j784s4-csi2rx.test-pattern=off` sends
  none; `-global ti-j784s4-csi2rx.error-inject=<bits>` adds CRC, header ECC, data type or lane errors.
- **BCDMA for CSI** (GCFG at 0x311A0000, channel and ring regions from 0x35840000): a register model of the
  channels and rings with the receive side of the frame source, so received frames land in memory through the
  rings and transfer descriptors TI's driver sets up. Teardown completes at once; receive starvation when a frame
  meets an empty ring.
- **An OV5640 sensor** on I2C answers TI's camera overlay, so TI's Linux captures frames with `v4l2-ctl`.
- **CSI_TX_IF0-1** at 0x04400000 / 0x04410000: configuration mode and soft reset, the colour bar generator with
  its frame timing, the frame and HS status bits, ULPS entry and exit per lane, debug FSM state, interrupts (GIC
  SPI 180-183) and RAM ECC errors into its ASF. A loopback path takes each frame of a CSI_RX_IF's stream 1.
- **Module resets** through the PSC (LPSC 53-55 receivers, 58-60 D-PHYs, 56 / 116 transmitters) return the
  instance to reset. The ECC aggregators of each instance are the safety area's aggregator model.

**Not modelled:** link timing (a frame arrives at one instant), routing by the DMA contexts' VC/DT fields, the
sensor's real image, analog receivers and bit errors other than injected ones, non-default BIST patterns, and the
transmitter's wire (no D-PHY TX packets, frame numbers, scrambler) and its stream 0 DMA source.

## How to use and test it

- QOM types: `ti-j784s4-csi2rx` (property `instance`, `test-pattern`, `error-inject`), `ti-j784s4-dphy-rx`,
  `ti-j784s4-bcdma-csi`, `ti-j784s4-csi2tx`, `ov5640`; made by the `ti-j784s4` SoC except the sensor, added with
  `-device ov5640,bus=i2c-bus.5,address=0x3c` (plus TI's camera overlay through `-machine dtbo=`).
- Sources in the QEMU tree: `hw/misc/ti-j784s4-csi2.c` (receiver and D-PHY), `hw/misc/ti-j784s4-bcdma-csi.c`,
  `hw/misc/ti-j784s4-csi2tx.c`, `hw/misc/ov5640.c`, each with its generated register table.
- Tests: [tests.md](tests.md) (register reset and access for every instance, stream and D-PHY behaviour, the
  frame source, the transmitter, and an independent test written from TI's documents alone).
  Registers: [registers.md](registers.md). Coverage and readings: [status.md](status.md).

## Known limits and open readings

- The frame source, its rate and format are the model's choice; a guest expecting another sensor or format sees
  only the YUV422 1280 x 480 stream.
- Lane ready, stop state and BIST results are instant and always pass.
- Many register behaviours rest on readings TI's documents leave open; [status.md](status.md) lists each with
  the addresses to read on a board.
