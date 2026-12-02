<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Time sync

The SoC's time-keeping and time-event fabric: the NAVSS common platform time stamp module (CPTS) and the CPTS
blocks of the Ethernet switches, the NAVSS timer managers, and the time sync and compare event routers that carry
time events between them. TI's J784S4 TRM (SPRUJ52), sections 11.1 (CPTS), 11.2 (timer manager) and 11.3 (time
sync and compare events).

## What the model does

**CPTS** (one device type for NAVSS main_cpts at 0x310D0000 with its VIRT_ALIAS copies, and the CPTS of
MCU_CPSW0, CPSW1 and CPSW9G):
- the counter in virtual time at the reference clock chosen by CTRL_MMR's CPTS_CLKSEL selects; 32- and 64-bit
  modes, add value, load, PPM adjust both ways, nudge;
- the event FIFO with every event type: software push, rollover and half rollover, hardware push 1-8, Ethernet
  receive and transmit, compare, host transmit and EST time stamps;
- TS_COMP, TS_SYNC, the GENF and ESTF generators (start, length, nudge, PPM, polarity); ESTFn drives the EST cycle
  of switch port n + 1;
- Ethernet time stamps on the switches' MAC ports for PTP over Layer 2, IPv4/UDP and IPv6/UDP as the port's
  registers select, and on host transmit and receive descriptors.

**Timer managers** (NAVSS0_TIMERMGR_0/1, TISCI devices 317 and 318): 1024 timers each, counting a 200 MHz tick
(property `tick-hz`); setup, re-arm, expiry with status bits and the expiry-order quick-read slots, auto-reset,
MAX_TIMER and mass enable, the OES event index sending each expiry to the instance's MODSS INTA, and the alias
views.

**Routers**: TIMESYNC_INTRTR0 (0x00A40000, 48 outputs; its inputs include the GTC push event, timer PWM outputs, CPTS GENF and SYNC lines,
PCIe and switch events) drives the hardware push inputs of the CPTS blocks; CMPEVENT_INTRTR0 carries the CPTS
compare events. Each output has its enable and mux select.

The GTC that drives the push event is described with the [A72 compute cluster](../a72-compute/model.md); the
switches with [CPSW](../cpsw/model.md).

## How to use and test it

- Sources: `hw/timer/ti-k3-cpts.c`, `hw/timer/ti-k3-timermgr.c`, the routers in `hw/intc/ti-k3-intr.c`; the
  Ethernet side in `hw/net/ti-k3-cpsw.c`; wiring in `hw/arm/ti-j784s4.c`.
- TI's Linux runs PTP on the model's CPTS; `ptp4l` in hardware mode is limited by TI's driver, not the model.
- The qtests: [tests.md](tests.md); registers: [registers.md](registers.md); coverage and open readings:
  [status.md](status.md).

## Known limits

- CPTS: SEQUENCE_EN and RFTCLK_SEL are stored only; the few-tick compare and sync delays and preempted frames are
  not modelled.
- Timer manager: no scan latency, bus wait states or event FIFO latency; no ECC on the timer RAMs; the alias views
  are not isolated by firewalls.
- A GTC push-event bit faster than 1 us per level is not driven.
