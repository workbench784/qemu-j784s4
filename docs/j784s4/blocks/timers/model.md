<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Timers

The J784S4's general-purpose timers (DM timers): 32-bit up-counters with prescaler, auto-reload, compare, capture,
PWM output and a 1 ms tick correction, plus the RTI windowed watchdogs. TI's J784S4 TRM (SPRUJ52), sections
12.9.3 (timers), 12.9.2 (RTI) and 5.5.8 (timer integration).

## What the model does

### DM timers
- Instances: MAIN TIMER0-19 at 0x02400000 + 0x10000 n and MCU_TIMER0-9 at 0x40400000 + 0x10000 n, one layout
  (TIDR 50003900h). There are no WKUP timers.
- TI's reset values and access for every register (TTGR reads FFFFFFFFh; TSICR's write-only fields read 0).
- Counter at fclk / prescaler; auto-reload; overflow, compare and capture events; the compare also fires when a
  write makes the counter equal TMAR.
- 1 ms tick correction (TPIR / TNIR / TCVR) and the overflow filter (TOCR / TOWR).
- Interrupts: IRQSTATUS_RAW write-1-to-set, IRQSTATUS raw AND enable, one level line. GIC SPIs 224-243 and
  816-825, the R5F cores' VIMs, MAIN2MCU_LVL_INTRTR0, and MCU_TIMER0-9 to MCU_ESM0.
- PWM: toggle and pulse modes on overflow or overflow-and-match, as TI's Linux PWM driver drives it. Capture on
  rising, falling or both edges into TCAR1 / TCAR2.
- Posted writes: TWPS pending bits for 3 functional clock cycles. TIOCP_CFG SOFTRESET and TSICR SFT resets.
- Clock: follows the TISCI clock parent and frequency and the CTRL_MMR clock selects; a change keeps the count.
- SoC level: timer IO pins through CTRL_MMR TIMERn_CTRL / TIMERIOn_CTRL (capture input select and output select),
  the odd-timer cascade (CASCADE_EN), and TIMER14-19's PWM to TIMESYNC_INTRTR0.
- Stubs: IDLEMODE, EMUFREE; IRQWAKEEN and IRQ_EOI are stored only.

### RTI watchdogs
- The digital windowed watchdog of each RTI: one-shot enable, locked preload while running, the two-key service,
  the window sizes and reaction, expiry after (PRLD + 1) x 2^13 clock cycles.
- A violation's only output is the RTI_INTR_WWD event to ESM0 / MCU_ESM0; the board resets only through the ESM
  chain. Clock selects follow CTRL_MMR WWDn_CLKSEL / MCU_RTIn_CLKSEL and TISCI.
- Each RTI is reset with the LPSC of the core it watches; reset isolation of an R5F cluster keeps its RTI.
- The RTI counter blocks are register-level stubs (reset values and access, interrupt flags).

## How to use and test it

- Sources: `hw/timer/ti-k3-dmtimer-v2.c`, `hw/watchdog/ti-k3-rti.c`; pins, cascade and interrupt routing in
  `hw/arm/ti-j784s4.c`. The timer's `clock-frequency` property is only a fallback; the SoC drives the clock input.
- qtests: `ti-k3-dmtimer-v2-test`, `j784s4-dmtimer-regs-test`, `-func-test`, `-gaps-test`, `j784s4-timer-behav-test`,
  `ti-k3-rti-test`; see [tests.md](tests.md). Registers: [registers.md](registers.md). Coverage:
  [status.md](status.md).

## Known limits and open readings

- Events closer than 1 us are taken together, so an interrupt or PWM edge can be up to 1 us late at very high
  rates; register reads are always exact.
- PWM pulse mode gives zero-width pulses (QEMU lines have no duration); a counter written to FFFFFFFFh gives no
  overflow; MAIN output selects above 19 drive the pin low; pins have no tri-state.
- Snapshots from the old ptimer-based timer are refused.
- Readings waiting for hardware (posted-write timing, PWM details, RTI window changes and reset reach, and more)
  are listed in [status.md](status.md).
