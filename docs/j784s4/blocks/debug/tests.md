<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: debug

4 test files, 18 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## j784s4-ccdebug-test

Source: `tests/qtest/j784s4-ccdebug-test.c`

Covers: The J784S4 compute cluster debug wrapper's C71x core debug words and CPT2 aggregators.

Cases (1):

- `/j784s4-ccdebug/cpac0-agr`

## j784s4-coresight-test

Source: `tests/qtest/j784s4-coresight-test.c`

Covers: The J784S4's CoreSight debug components.

Cases (3):

- `/j784s4-coresight/rom-walk`
- `/j784s4-coresight/lock-claim`
- `/j784s4-coresight/cti`

## j784s4-debugss-wrap-test

Source: `tests/qtest/j784s4-debugss-wrap-test.c`

Covers: The J784S4's DEBUGSS_WRAP0.

Cases (5):

- `/j784s4-debugss-wrap/resets`
- `/j784s4-debugss-wrap/constants`
- `/j784s4-debugss-wrap/claim-lock`
- `/j784s4-debugss-wrap/cti`
- `/j784s4-debugss-wrap/power-ap`

## j784s4-stm-test

Source: `tests/qtest/j784s4-stm-test.c`

Covers: TI J784S4 STM0.

Cases (9):

- `/j784s4-stm/reset`
- `/j784s4-stm/lock-claim`
- `/j784s4-stm/ports`
- `/j784s4-stm/packets`
- `/j784s4-stm/sync`
- `/j784s4-stm/triggers`
- `/j784s4-stm/atb-trigger`
- `/j784s4-stm/dma-he`
- `/j784s4-stm/integration`

