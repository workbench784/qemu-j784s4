<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# MCAN (CAN FD)

The J784S4's CAN FD controllers: each is Bosch's M_CAN core (release 3.2.3) inside TI's MCANSS wrapper, with a
message RAM guarded by ECC, an external timestamp counter and DMA event pins. TI's J784S4 TRM (SPRUJ52), section
12.4.4.

## What the model does

- Instances: 18 MAIN (main_mcan0-17) and 2 MCU (mcu_mcan0/1). MAIN wrappers at 0x02700000 + 0x10000 n (0-7),
  0x02780000 + 0x10000 (n-8) (8-13), 0x02680000 + 0x10000 (n-14) (14-17); core at wrapper + 0x1000, message RAM at
  + 0x8000. mcu_mcan0: RAM 0x40500000, wrapper 0x40520000, core 0x40528000; mcu_mcan1: 0x40540000, 0x40560000,
  0x40568000. Message RAM 17408 bytes; core clock 80 MHz.
- Interrupts: int0, int1 and the timestamp rollover per instance, to the GIC (main_mcan0 int0 at INTID 156, as
  TI's device tree) and to the R5F cores' VIMs; ECC corrected/uncorrected events to ESM0 / MCU_ESM0.
- The core: every register with INIT/CCE write protection; standard and extended filters (range, dual, classic,
  to FIFO0/FIFO1/RX buffer, reject, priority), GFC and XIDAM; RX FIFOs in blocking and overwrite mode with
  watermark and lost-message bits; dedicated RX buffers; TX buffers, TX FIFO and TX queue, cancellation, TX event
  FIFO; FD frames with BRS and ESI; classic receivers ignore FD frames.
- Test modes: internal and external loopback, bus monitoring, restricted operation, DAR. TEST.TX 2 and 3
  (pin held dominant or recessive) keep frames off the bus with the matching sender-side errors.
- Errors: a frame nobody acknowledges ends in an ACK error (TEC climbs, error passive); Bus_Off and its recovery.
- Timestamps: TSCV in bit times or from the wrapper's 16-bit external counter through its prescaler; the
  wrapper's rollover interrupt with EOI re-pulse.
- DMA: the filter-event and TX DMA pulses (TX channels 0-2) reach the PDMAs; the PDMA's MCAN-mode copying is not
  modelled.
- Power: the wrapper's clock-stop handshake, AUTOWAKEUP, wake-up request and debug-suspend bits behave as TI
  describes, but nothing in the SoC drives those lines.
- Message RAM ECC: the aggregator's registers and error injection reach the ESM.

## QEMU properties

- Machine: `mcan-main0-bus` .. `mcan-main17-bus`, `mcan-mcu0-bus`, `mcan-mcu1-bus` connect an instance to a
  `-object can-bus,id=...`. With none, internal loopback still works.
- Core (`-global m_can.<prop>=`): `timing` (`bitrate`, the default, paces each sender at its bus rate; `instant`
  delivers at once), `force-ack`, `no-ack-error`, `rx-hold` (QEMU-only back-pressure for a slow guest reader,
  default off) and `rx-hold-max-ms`.
- Host bridge `can-host-chardev`: connects a can-bus to a host program over a local chardev with a small framed
  protocol (frames, errors, virtual time). It refuses chardevs reachable from outside the PC.

## How to use and test it

- Sources: `hw/net/can/m_can.c` (the core, SoC-neutral), `hw/net/can/ti-mcanss.c` (TI's wrapper),
  `net/can/can_host_chardev.c`; wiring in `hw/arm/ti-j784s4.c`, machine properties in `hw/arm/j784s4-evm.c`.
- TI's Linux on the EVM device tree registers the four enabled MCANs and exchanges classic and FD frames between
  them over a QEMU can-bus.
- qtests: `ti-mcan-test`, `j784s4-mcan-*-test` (regs, func, rxtx, dma, ecc, pwr, testtx and more),
  `can-host-chardev-test`; see [tests.md](tests.md). Registers: [registers.md](registers.md). Coverage:
  [status.md](status.md).

## Known limits and open readings

- No bit-level timing or arbitration: QEMU's can-bus is synchronous, frames go in TXBAR order. Pacing is per
  sender, so several senders together can exceed the bus rate; frames from the host bridge are not paced.
- No error frames beyond ACK errors and FD-at-classic; TEST.TX = 1 (sample point) is a logged stub.
- Readings waiting for hardware (ECC vector behaviour, DMA event pins, timestamp source and others) are listed in
  [status.md](status.md).
