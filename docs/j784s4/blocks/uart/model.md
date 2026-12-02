<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# UART

The J784S4's twelve UARTs are 16C750-compatible serial ports with 64-byte FIFOs, hardware and software flow
control, autobaud, DMA requests and IrDA/CIR modes. TI's J784S4 TRM (SPRUJ52), section 12.1.6.

## What the model does

- Instances: main_uart0-9 at 0x02800000 + 0x10000 n, mcu_uart0 at 0x40A00000, wkup_uart0 at 0x42300000, 512 bytes
  each, one register layout for all twelve. Main UARTs at GIC SPIs 192-199, 248, 249 (as TI's device tree); every
  UART's line also goes to the R5F cores' VIMs.
- Functional clock 48 MHz for main_uart0-9, 96 MHz for mcu_uart0 and wkup_uart0.
- Every register view (operational, configuration A and B, the MSR_SPR / TCR_TLR / XOFF submodes) with TI's
  reset values; EFR[4] gating of the enhanced bits.
- Interrupts with TI's priorities, including XOFF / special character, the modem-line transitions and the
  FIFO-empty latches (IER2 / ISR2).
- 64-byte FIFOs with FCR / TLR / SCR trigger levels; RX timeout from TIMEOUTH:L or the default character count.
- Transmit pacing: a character takes its start, data, parity and stop bits at the programmed line rate.
- Modes: 16x, 13x, autobaud (detects "AT" / "at"; reports 115.2 kbaud 8N1), disabled (MDR1 = 7, the reset value).
- Software flow control (all EFR[3:0] options, XON-any, special character) and hardware flow control (auto-RTS,
  auto-CTS against the CTS* input).
- Receive errors per character: break indication travels with its character through the RX FIFO.
- Modem inputs CTS*, DSR*, RI*, DCD* as QOM bools (`cts`, `dsr`, `ri`, `dcd`, all inactive at start) or a host
  serial chardev's lines; loopback via MCR[4].
- DMA request lines `dma-req[0..1]`, one rising edge per burst, wired to the PDMA UART channels.
- SYSC SOFTRESET resets the whole module; ECR TX/RX enable and FIFO resets.
- Functions TI lists as not on this device (synchronous, ISO7816, multi-drop, 9-bit) are kept per the register
  access and logged.
- Stubs: IrDA and CIR (no IR encoder; bytes leave the FIFO and go nowhere), the idle modes and wake-up (WER).

## QEMU properties

- `tx-pacing` (default on): characters take their line time. Off: they leave at once.
- `rx-overrun` (default off): the chardev waits for the receiver, nothing typed is lost. On: a full FIFO overruns.
- `fw-console`: set by the SoC on the console UART for a `-kernel` boot. The UART comes out of reset as TF-A and
  U-Boot would leave it (16x, 115200 8N1), so earlycon prints without a firmware.
- `ti-regs`: TI's register bank on top of QEMU's 16550 core.

## How to use and test it

- Sources: `hw/char/ti-am64-uart.c` (based on the AM64x UART RFC series), the shared 16550 core `hw/char/serial.c`
  with its `SerialHooks` (unchanged for every other 8250 in QEMU); wiring in `hw/arm/ti-j784s4.c`.
- QEMU's `-serial` ports map to UARTs in the order given at the top of `hw/arm/ti-j784s4.c`.
- qtests: `j784s4-uart-regs-test`, `j784s4-uart-func-test`, `ti-k3-uart-test`, `j784s4-uart-behav-test` and more;
  see [tests.md](tests.md). Registers: [registers.md](registers.md). Coverage: [status.md](status.md).

## Known limits and open readings

- A QEMU chardev carries bytes, not bit times: no parity or framing errors arrive, and autobaud always finds one
  speed.
- An XON/XOFF the UART sends itself goes out at once and is not looped back.
- No PRCM idle handshake, so idle and wake-up stay stubs; RS-485's guard time is not added.
- Readings waiting for hardware (modem-line resets, FIFO-empty latch timing, loopback effect on the interrupt
  line, DMA request levels and more) are listed in [status.md](status.md).
