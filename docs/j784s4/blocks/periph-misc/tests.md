<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: periph-misc

2 test files, 22 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## j784s4-periph-t2-behav-test

Source: `tests/qtest/j784s4-periph-t2-behav-test.c`

Covers: TRM section 12.1.2 GPIO and 12.10.1 DCC behaviours that the other GPIO and DCC cases do not show.

Cases (8):

- `/j784s4-periph-t2/gpio/dir-per-pin`
- `/j784s4-periph-t2/gpio/edge-per-pin`
- `/j784s4-periph-t2/gpio/dir-switch-drives`
- `/j784s4-periph-t2/gpio/no-change-no-edge`
- `/j784s4-periph-t2/gpio/back-to-input`
- `/j784s4-periph-t2/dcc/cont-on-err-values`
- `/j784s4-periph-t2/dcc/fifo-nonerr-values`
- `/j784s4-periph-t2/dcc/live-counts`

## j784s4-periph-t3-behav-test

Source: `tests/qtest/j784s4-periph-t3-behav-test.c`

Covers: J784S4 behaviours of TRM section 12.1.2, 12.3.6, 12.10.1, 12.10.4 and 12.10.5 listed in TRM 12 that no other case shows as TI writes them.

Cases (14):

- `/j784s4-periph-t3/gpio/pin-and-bank`
- `/j784s4-periph-t3/gpio/both-edges`
- `/j784s4-periph-t3/gpio/dma-event`
- `/j784s4-periph-t3/gpio/instances`
- `/j784s4-periph-t3/gpio/isr-clear`
- `/j784s4-periph-t3/mmc/err-signal`
- `/j784s4-periph-t3/mmc/cmd-reset-clears`
- `/j784s4-periph-t3/mmc/err-status-enable`
- `/j784s4-periph-t3/dcc/clksrc-key`
- `/j784s4-periph-t3/dcc/clock-change`
- `/j784s4-periph-t3/lbist/independent`
- `/j784s4-periph-t3/lbist/exit-order`
- `/j784s4-periph-t3/pbist/exit-pact-first`
- `/j784s4-periph-t3/pbist/default-pact-off`

