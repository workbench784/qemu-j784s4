<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# NAVSS and DMA

The Navigator Subsystem (NAVSS) is the J784S4's packet and data-movement fabric. It holds the unified DMA engine
(UDMA-P), the ring accelerator that carries descriptors between software and the DMA, the queue proxies and secure
proxies used for messaging, the interrupt aggregator that turns DMA and ring events into interrupts, and the PSI-L
links that join the DMA to the peripheral DMAs (PDMA) and to streaming peripherals. There are two instances: the
main NAVSS (NAVSS0) and the MCU NAVSS (MCU_NAVSS0). Also covered here: the block-copy DMA for the camera path
(BCDMA) and the DRU, the DMA engine next to MSMC and the C7x.
TI's J784S4 TRM (SPRUJ52), chapter 10: section 10.1 (DMA architecture), 10.2.3 (UDMA-P), 10.2.4 (ring accelerator),
10.2.5 (proxy), 10.2.6 (secure proxy), 10.2.7 (interrupt aggregator), 10.2.8 and 10.2.9 (PSI-L, PSILSS),
10.2.10 (northbridge), 10.2.11 (BCDMA), 10.3 (PDMA), 10.4 (DRU).

## What the model does

**Instances and bases** (main / MCU):

- UDMA-P: global config at 0x31150000 / 0x285C0000; Rx channel realtime 0x34000000 / 0x2A800000, Tx channel
  realtime 0x35000000 / 0x2AA00000; Tx channel config at 0x30B00000. Main: 170 Tx and 164 Rx channels
  (CAP2 reset 014A0055h).
- Ring accelerator: realtime 0x3C000000 / 0x2B800000, FIFOs 0x38000000 / 0x2B000000, global config 0x31160000 /
  0x285D0000, monitors 0x32000000 / 0x2A280000, the ring ISC registers at 0x45870000 / 0x45820000. The MCU one has
  286 rings; its ring memory may sit in the two MCU NAVSS MSRAMs (0x28000000, 0x28010000), reachable only by the
  ring accelerator.
- Queue proxy: buffer at 0x31130000 / 0x285A0000 and its event registers.
- Interrupt aggregators: main UDMASS INTA (status at 0x33D00000), MCU INTA (0x2A700000), each with its event map;
  the VINT outputs drive the NAVSS interrupt routers.
- Secure proxies: main (target data 0x32C00000, realtime 0x32400000, config 0x32800000), MCU (0x2A480000 /
  0x2A380000 / 0x2A400000) and the SA3 proxy that carries the boot notification and the TISCI threads, plus the
  64 KB alias views.
- PSI-L: the PSILCFG proxy at 0x31F78000 (thread register reads and writes, pairing, timeout) and seven PSILSS link
  monitors (NAVSS0, MCU, USART, CPSW, debug, CSI, DMPAC/VPAC).
- PDMAs: debug (0x4300-0x4305), McASP (0x4400, 5 channels), SPI G0/G1 (0x4600, 0x4620), USART G0-G2 (0x4700-0x4709),
  MCAN (0x470A, 54 channels), MCU misc G0-G2 (0x7100, 0x7200, 0x7300) and the MCU ADC PDMA; the ECC aggregators of
  PDMA5/6/7 at 0x027E0000-0x027E2000.
- BCDMA (camera): global config 0x311A0000, Tx/Rx/ring realtime at 0x35C00000 / 0x35D00000 / 0x35E00000, credentials
  at 0x458E8000.
- DRU0 (32 channels, PSI-L threads 0x4800 / 0xC800) and the DMPAC and C7x DRUs.

**Behaviours a guest relies on:**

- Rings in ring, message and credentials mode: push and pop through the realtime doorbells, the FIFO window and the
  proxy; occupancy, overflow to the overflow ring, bus errors in the error log, monitors (statistics, thresholds,
  watermark, starvation) and their events.
- UDMA-P host packet and TR descriptors: Tx and Rx channels, block copy, all TR types the guests use, TR responses,
  flows (default flow, flow ranges, firewall event), teardown (graceful and forced; FORCED_TEARDOWN does not read
  back, following the erratum), pause, the byte and packet counters, global and SWTRIG triggers, PSI-L peer access.
- Ring and channel events through the INTA (global event to VINT bit), multicast egress, routing between the two
  NAVSS event ranges.
- Secure proxy threads: messages between threads, credits, error and reset behaviour; the DMSC side answers TISCI
  (ring, channel, flow, PSI-L pair and IRQ set-up), which is how TI's software configures everything here.
- PDMA data transfer for UART, McSPI, McASP and MCAN: X-Y FIFO and burst modes, edge and pulse event triggers,
  teardown, pause; the request lines come from those peripheral models.
- PSILSS link state: an endpoint's LPSC going down takes its link down and latches DOWN, with its event.
- BCDMA: CSI2 receive frames into memory with type-1 TRs; the Tx TR engine with types 0-3, reload, triggers,
  teardown.
- DRU: TR submission, completion and error events, the MMU in front of it.

**Not modelled or stubbed:** timing, bandwidth, QoS and priority (stored only); trace, debug and emulation suspend
(EMU_CTRL, DBGADDR/DBGDATA stored, no effect); a PDMA source channel holds one burst, not a full FIFO; AASRC
(storage only, no J784S4 PDMA has it); BCDMA Rx TR types 0, 2, 3 and Rx TR events; the internal bus handshakes and
states that no register shows. Nothing here changes with the machine's `part=`.

**QEMU properties** (set by the SoC; a user needs none): `ti-k3-udmap` `revision`, `cap0`-`cap3`, `clock-hz`
(250 MHz), `psil-base` (0x1000 main, 0x6000 MCU), event bases; `ti-k3-ringacc` `num-rings`, `revision`; `ti-k3-pdma`
thread ranges, FIFO addresses, edge masks.

## How to use and test it

Use `-M j784s4-evm`; the blocks come up with the SoC. QOM types: `ti-k3-udmap`, `ti-k3-ringacc`, `ti-k3-inta`,
`ti-k3-pdma`, `ti-k3-psilss`, `ti-k3-dru`, `ti.sec-proxy`; SoC children such as `main-udmap`, `mcu-ringacc`,
`bcdma-csi`, `dru0`.

Sources in the QEMU tree: `hw/dma/ti-k3-udmap.c`, `hw/dma/ti-k3-udmap-engine.c`, `hw/dma/ti-k3-udmap-psil-echo.c`,
`hw/dma/ti-k3-ringacc.c`, `hw/dma/ti-k3-navss-regs.c`, `hw/dma/ti-k3-pdma.c`, `hw/dma/ti-k3-psilss.c`,
`hw/dma/ti-k3-dru.c`, `hw/intc/ti-k3-inta.c`, `hw/misc/ti-sec-proxy.c`, `hw/misc/ti-j784s4-bcdma-csi.c`, the SoC
wiring in `hw/arm/ti-j784s4.c` and `hw/arm/ti-j784s4-secproxy.c.inc`; headers under `include/hw/dma/`,
`include/hw/intc/`, `include/hw/misc/`.

- [tests.md](tests.md): the qtests (main one: `dma-indep-test`, main and MCU NAVSS) and their cases.
- [registers.md](registers.md): every register held, with offsets, resets and fields.
- [status.md](status.md): coverage against the TRM and the open hardware readings.

## Known limits and open readings

The TRM leaves a number of points open; the model picks a reading for each and marks it for checking on a real
J784S4. The main ones:

- Credentials mode: where the credentials word lands in ring memory.
- Which bus errors an undecoded address gives a ring or a UDMA transfer, and where they are logged.
- Which event a block-copy channel's TR events use, and how SWTRIG maps onto the global triggers.
- Routing of events between the main and MCU NAVSS and to the two INTAs.
- Proxy behaviour after an error, before software clears it.
- PDMA thread register details (IDLE, DEBUG registers, CAPABILITIES credit count, McASP channel count), and which
  PDMAs have an ECC aggregator.
- Reset domains of the ring ISC and credentials registers.

The full list, with the addresses to read, is in [status.md](status.md).
