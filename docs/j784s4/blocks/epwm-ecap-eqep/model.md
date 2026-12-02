<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# EPWM, ECAP and EQEP

The motor-control peripherals: six enhanced PWM generators (EPWM0-5), three enhanced capture modules (ECAP0-2) and
three quadrature encoder interfaces (EQEP0-2). TI's J784S4 TRM (SPRUJ52), sections 12.4.1 (ECAP), 12.4.2 (EPWM)
and 12.4.3 (EQEP).

## Instances

| Block | Base | QOM children | GIC SPI |
|---|---|---|---|
| EPWM0-5 | 0x03000000 + 0x10000 n | `epwm0`..`epwm5` | ETINT 310 + n, TRIPZINT 316 + n |
| ECAP0-2 | 0x03100000 + 0x10000 n | `ecap0`..`ecap2` | 325 + n |
| EQEP0-2 | 0x03200000 + 0x10000 n | `eqep0`..`eqep2` | 322 + n |

All run at a 125 MHz functional clock.

## What the model does

- **EPWM time base** in virtual time: TBCLK from the dividers, up, down and up-down counting, period shadow,
  status flags; runs while CTRL_MMR0 EPWMn_CTRL.TB_CLKEN is set.
- **Compare and action qualifier**: CMPA/CMPB shadow or immediate loads, the per-event actions with TI's priority
  order, one-time and continuous software forces.
- **Dead band**: input and output modes, polarity, rising and falling delays.
- **Trip zones**: six active-low trip inputs to all EPWMs, one-shot and cycle-by-cycle trips, TRIPZINT; the TZ and
  HRPWM control registers take writes only with EPWMn_CTRL.EALLOW.
- **Event trigger**: interrupt event select and prescale, and the SOCA/SOCB start-of-conversion events, which can
  trigger the [MCU ADC](../adc/model.md).
- **Sync chain**: EPWM0 -> 1 -> 2 -> (3, by EPWM3_CTRL.SYNCIN_SEL) -> 4 -> 5 -> ECAP0 -> 1 -> 2, with software
  sync and phase loads; EPWM0/EPWM3 SYNCI are SoC inputs.
- **ECAP**: time stamp counter, capture mode with prescaler, edge polarities, delta mode, continuous or one-shot
  (stop value, re-arm); APWM mode as a PWM output.
- **EQEP**: quadrature, direction-count, up and down counting, position counter with its reset modes, index and
  strobe latches and interrupts (the rest per [status.md](status.md)).
- **Module reset**: the motor LPSC (PSC0 LPSC 6) entering reset resets all twelve devices.
- **Pins**: each EPWM's A/B outputs and the ECAP and EQEP inputs are QEMU GPIO lines of the devices, for a board
  model or a test to connect.

## How to use and test it

- Sources: `hw/timer/ti-k3-epwm.c`, `hw/timer/ti-k3-ecap.c`, `hw/timer/ti-k3-eqep.c`; wiring in
  `hw/arm/ti-j784s4.c`.
- The qtests: [tests.md](tests.md); registers: [registers.md](registers.md); coverage and open readings:
  [status.md](status.md).

## Known limits

- High-resolution PWM edge placement, the PWM chopper and debug suspend (FREE_SOFT) are stored, not applied.
- A high-impedance trip action drives the pin low; no pinmux, the pins are GPIO lines.
- The ECAP input filter and capture input mux are not modelled.
- The 125 MHz clock, the SOCB bit positions and several corner cases are our readings of TI's text; the list to
  confirm on hardware is in [status.md](status.md).
