<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: audio

3 test files, 30 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## j784s4-atl-test

Source: `tests/qtest/j784s4-atl-test.c`

Covers: TI J784S4 ATL0, the Audio Tracking Logic.

Cases (9):

- `/j784s4-atl/resets-masks`
- `/j784s4-atl/atclk`
- `/j784s4-atl/bbsr`
- `/j784s4-atl/lpsc-reset`
- `/j784s4-atl/system-reset`
- `/j784s4-atl/ws-regs`
- `/j784s4-atl/ws-sources`
- `/j784s4-atl/ws-mcasp`
- `/j784s4-atl/ws-reset`

## j784s4-mcasp-test

Source: `tests/qtest/j784s4-mcasp-test.c`

Covers: The J784S4 McASP CFG port model.

Cases (18):

- `/j784s4-mcasp/reset`
- `/j784s4-mcasp/regs`
- `/j784s4-mcasp/gblctl`
- `/j784s4-mcasp/xdata`
- `/j784s4-mcasp/stat`
- `/j784s4-mcasp/irq`
- `/j784s4-mcasp/gpio`
- `/j784s4-mcasp/pin-lines`
- `/j784s4-mcasp/widths`
- `/j784s4-mcasp/system-reset`
- `/j784s4-mcasp/lpsc-reset`
- `/j784s4-mcasp/router`
- `/j784s4-mcasp/dataport`
- `/j784s4-mcasp/format`
- `/j784s4-mcasp/wfifo`
- `/j784s4-mcasp/rfifo`
- `/j784s4-mcasp/dma-events`
- `/j784s4-mcasp/clkchk`

## j784s4-trm-12.5.2.4-mcasp-test

Source: `tests/qtest/j784s4-trm-12.5.2.4-mcasp-test.c`

Covers: J784S4 behaviour cases, the overall controls.

Cases (3):

- `/j784s4-trm-12.5.2.4-mcasp/p1-p2-release`
- `/j784s4-trm-12.5.2.4-mcasp/p3-stat-ff`
- `/j784s4-trm-12.5.2.4-mcasp/p7-last`

