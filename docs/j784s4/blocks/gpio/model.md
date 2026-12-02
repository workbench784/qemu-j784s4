<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# GPIO (GPIO0/2/4/6, WKUP_GPIO0/1)

The J784S4's GPIO modules drive and read general-purpose pins in banks of 16, detect rising and falling edges per
pin, and raise a bank interrupt and a per-pin event. Several modules in one domain share the same pads; the pad's
configuration picks which module owns it. TI's J784S4 TRM (SPRUJ52), section 12.1.2, with the pad and wake
functions of section 5.5.16.3 and debounce of 5.1.2.15.

## What the model does

| Instance | Base | Pins with a pad | Router inputs (bank b) |
|---|---|---|---|
| GPIO0, GPIO2, GPIO4, GPIO6 | 0x00600000 + 0x10000 n | 0-65 | GPIOMUX_INTRTR0 145, 154, 163, 172 + b |
| WKUP_GPIO0, WKUP_GPIO1 | 0x42110000, 0x42100000 | 0-88 | WKUP_GPIOMUX_INTRTR0 103, 112 + b |

- Registers: PID, PCR, BINTEN and the five register sets per bank pair: DIR (reset: all inputs), OUT_DATA,
  SET/CLR_DATA, IN_DATA (the pad level), SET/CLR rising and falling trigger enables, INTSTAT (write 1 to clear).
  Pins without a pad keep their register bits as TI's register workbook gives them; they reach no pad.
- Pad level: an output pin reads what it drives; an input pin reads what outside drives it, else its pull (a
  floating pad reads 0). The pad's driver disable and pulls (TX_DIS, PULLUDEN, PULLTYPESEL) act; machine property
  `pad-electrical` turns that off where QEMU stands in for the boot loader that would program them.
- Edges: an enabled edge sets INTSTAT; the bank interrupt pulses while BINTEN enables the bank; each pin also gives
  its own pulse to its domain's GPIOMUX router (and from there to the R5F VIMs, ESM and the NAVSS event
  aggregators at TI's numbers). A level output is high while any INTSTAT bit is set (the wake event).
- Shared pads: each pad's VGPIO_SEL picks the module that drives it; every module reads the pad. A pad whose mux mode
  is not GPIO is driven by no module and reads 0 in all of them.
- Debounce: each pin filters by its pad's DEBOUNCE_SEL and the wake-up control module's debounce period settings.
- Pad wake-up: the pad configuration's wake enable, level and polarity latch a wake event, gated by the domain's
  global wake enable; such an event wakes the SoC from the I/O-only low-power mode.
- Deep sleep: with the pad forced into deep-sleep mode, it drives its off-mode value or keeps its last state, and the
  GPIO output no longer reaches it.
- Clock stop: while the WKUP GPIO LPSC is disabled, accesses to WKUP_GPIO0/1 read 0 and writes are dropped.
- Board wiring on `j784s4-evm`: WKUP_GPIO0 pin 39 is the PMIC's interrupt line; other board devices listen to
  output lines. Each pin is also a QOM property `pin<N>` (qom-get reads the pad, qom-set drives it from outside), so
  test software can drive inputs and read outputs over QMP.
- Migration of every register, the driven pads and the pad state.

Not modelled: register access gating by the module's own power and clock (the main modules answer while off); the
WKUP GPIO deep-sleep clock switch (stored); pad isolation by the I/O power control (stored, logged); outputs to the
C7x CLEC; the wake level's destination in the security cores (no such cores modelled).

## How to use and test it

- QEMU type: `ti-k3-gpio`; SoC objects `/machine/soc/main-gpio0`, `main-gpio2`, `main-gpio4`, `main-gpio6`,
  `wkup-gpio0`, `wkup-gpio1`.
- Source files: `hw/gpio/ti-k3-gpio.c`, `include/hw/gpio/ti-k3-gpio.h`; pads, sharing, debounce and wake in
  `hw/arm/ti-j784s4-pads.c`; wiring in `hw/arm/ti-j784s4.c`; low-power wake in `hw/arm/ti-j784s4-lpm.c`.
- Example over QMP: `qom-set /machine/soc/wkup-gpio0 pin2 true`, then read the line in the guest with `gpioget`.
- TI's Linux `gpio-davinci` driver and libgpiod tools run unchanged (lines, outputs, inputs, edge events).
- The tests: [tests.md](tests.md). The registers: [registers.md](registers.md). Coverage and open readings:
  [status.md](status.md).

## Known limits and open hardware readings

- No QMP event when an output changes: software polls `pin<N>`.
- TI's documents disagree on the bits of pins without a ball (read/write in the workbook, reserved in the TRM); the
  model stores them.
- Readings the TRM leaves open: whether INTSTAT latches with the bank disabled, the wake level not gated by BINTEN,
  what a GPIO reads through a pad in another mux mode, and the answer of a clock-stopped module. The full list:
  [status.md](status.md).
