<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: gpio

6 test files, 44 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## gpio-indep-test

Source: `tests/qtest/indep/gpio-indep-test.c`

Covers: Independent tests of the J784S4 GPIO modules, their bank interrupts through the GPIO interrupt routers to the A72 GIC, and the pad side of GPIO.

Cases (7):

- `j784s4-indep-gpio/pad/reset`
- `j784s4-indep-gpio/pad/access`
- `j784s4-indep-gpio/pad/proxy`
- `j784s4-indep-gpio/pad/lock`
- `j784s4-indep-gpio/wake/regs`
- `j784s4-indep-gpio/wake/lock`
- `j784s4-indep-gpio/wake/pmio-ack`

## j784s4-gpio-behav-test

Source: `tests/qtest/j784s4-gpio-behav-test.c`

Covers: J784S4 GPIO behaviours of TRM section 12.1.2 not covered by the other GPIO tests.

Cases (4):

- `/j784s4-gpio-behav/unpinned-bits`
- `/j784s4-gpio-behav/lpsc-reset`
- `/j784s4-gpio-behav/lpsc-disable-keeps`
- `/j784s4-gpio-behav/router-outputs`

## j784s4-gpio-doc-behav-test

Source: `tests/qtest/j784s4-gpio-doc-behav-test.c`

Covers: J784S4 GPIO behaviours of TRM section 12.1.2 that no other case shows as TI writes them.

Cases (6):

- `/j784s4-gpio-doc-behav/bank-layout`
- `/j784s4-gpio-doc-behav/setclr-no-lock`
- `/j784s4-gpio-doc-behav/wired-logic`
- `/j784s4-gpio-doc-behav/gp8-example`
- `/j784s4-gpio-doc-behav/gpio0-19-bank1`
- `/j784s4-gpio-doc-behav/wkup-pin-irq-84`

## j784s4-gpio-gate-test

Source: `tests/qtest/j784s4-gpio-gate-test.c`

Covers: J784S4 GPIO, what gates a module from its pins and its bus.

Cases (5):

- `/j784s4-gpio-gate/mux-output`
- `/j784s4-gpio-gate/mux-input`
- `/j784s4-gpio-gate/mux-electrical-off`
- `/j784s4-gpio-gate/clkstop-wake`
- `/j784s4-gpio-gate/clkstop`

## j784s4-gpio-test

Source: `tests/qtest/j784s4-gpio-test.c`

Covers: The J784S4 GPIO modules and their pads, by register group.

Cases (13):

- `/j784s4-gpio/registers`
- `/j784s4-gpio/pin-irq`
- `/j784s4-gpio/lvl-irq`
- `/j784s4-gpio/router-r5`
- `/j784s4-gpio/router-esm`
- `/j784s4-gpio/router-clec`
- `/j784s4-gpio/pad-wake`
- `/j784s4-gpio/shared-pads`
- `/j784s4-gpio/pad-driver`
- `/j784s4-gpio/pad-chain`
- `/j784s4-gpio/pad-unimp-log`
- `/j784s4-gpio/pad-deep-sleep`
- `/j784s4-gpio/debounce`

## ti-k3-gpio-test

Source: `tests/qtest/ti-k3-gpio-test.c`

Covers: The J784S4 GPIO modules on the j784s4-evm machine.

Cases (9):

- `/ti-k3-gpio/reset`
- `/ti-k3-gpio/output`
- `/ti-k3-gpio/input`
- `/ti-k3-gpio/edges`
- `/ti-k3-gpio/bank-irq`
- `/ti-k3-gpio/to-gic`
- `/ti-k3-gpio/pmic-nint`
- `/ti-k3-gpio/board-pin`
- `/ti-k3-gpio/pull-up`

