<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: epwm-ecap-eqep

5 test files, 84 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## j784s4-epwm-ecap-behav-test

Source: `tests/qtest/j784s4-epwm-ecap-behav-test.c`

Covers: J784S4 EPWM0-5 and ECAP0-2 behaviours, the behaviours that tests/qtest/j784s4-epwm-ecap-test.c does not show.

Cases (31):

- `j784s4-epwm-behav/regs`
- `j784s4-epwm-behav/instances`
- `j784s4-epwm-behav/mode-change`
- `j784s4-epwm-behav/tbclk-align`
- `j784s4-epwm-behav/sync-modes`
- `j784s4-epwm-behav/sync-chain`
- `j784s4-epwm-behav/cmp-events`
- `j784s4-epwm-behav/cmp-once`
- `j784s4-epwm-behav/cmp-load-modes`
- `j784s4-epwm-behav/aq-actions`
- `j784s4-epwm-behav/aq-priority`
- `j784s4-epwm-behav/aq-cmp-above`
- `j784s4-epwm-behav/aq-duty-limits`
- `j784s4-epwm-behav/aq-examples`
- `j784s4-epwm-behav/sync-skip`
- `j784s4-epwm-behav/csf-reload`
- `j784s4-epwm-behav/db-modes`
- `j784s4-epwm-behav/chopper-bypass`
- `j784s4-epwm-behav/tz-shared`
- `j784s4-epwm-behav/tz-int`
- `j784s4-epwm-behav/eallow`
- `j784s4-epwm-behav/et-prescale`
- `j784s4-epwm-behav/init-order`
- `j784s4-ecap-behav/instances`
- `j784s4-ecap-behav/tscnt`
- `j784s4-ecap-behav/sync`
- `j784s4-ecap-behav/polarity-mod4`
- `j784s4-ecap-behav/prescale-range`
- `j784s4-ecap-behav/apwm-modes`
- `j784s4-ecap-behav/apwm-duty`
- `j784s4-ecap-behav/int-force`

## j784s4-epwm-ecap-behav2-test

Source: `tests/qtest/j784s4-epwm-ecap-behav2-test.c`

Covers: J784S4 EPWM0-5 and ECAP0-2 behaviours, second part.

Cases (11):

- `j784s4-epwm-behav2/lpsc-reset`
- `j784s4-epwm-behav2/synco-pins`
- `j784s4-epwm-behav2/tz-hiz`
- `j784s4-epwm-behav2/cmpahr-shadow`
- `j784s4-epwm-behav2/intprd-write`
- `j784s4-ecap-behav2/oneshot-capld`
- `j784s4-ecap-behav2/uc-abs-rising`
- `j784s4-ecap-behav2/uc-abs-both`
- `j784s4-ecap-behav2/uc-delta-rising`
- `j784s4-ecap-behav2/uc-delta-both`
- `j784s4-ecap-behav2/uc-apwm-sync`

## j784s4-epwm-ecap-doc-behav-test

Source: `tests/qtest/j784s4-epwm-ecap-doc-behav-test.c`

Cases (5):

- `j784s4-epwm-doc-behav/aq-up-active-low`
- `j784s4-epwm-doc-behav/aq-asym-active-high`
- `j784s4-epwm-doc-behav/aq-asym-50-0`
- `j784s4-epwm-doc-behav/tz-example`
- `j784s4-ecap-doc-behav/delta-overflow`

## j784s4-epwm-ecap-test

Source: `tests/qtest/j784s4-epwm-ecap-test.c`

Covers: J784S4 EPWM0-5, ECAP0-2, EQEP0-2.

Cases (30):

- `j784s4-epwm/reset-values`
- `j784s4-epwm/tbclk-gate`
- `j784s4-epwm/tbclk-div`
- `j784s4-epwm/count-modes`
- `j784s4-epwm/ctrmax`
- `j784s4-epwm/tbprd-shadow`
- `j784s4-epwm/aq-up`
- `j784s4-epwm/aq-updown`
- `j784s4-epwm/aq-priority`
- `j784s4-epwm/cmp-shadow`
- `j784s4-epwm/sw-force`
- `j784s4-epwm/etint`
- `j784s4-epwm/etfrc`
- `j784s4-epwm/soc-enable`
- `j784s4-epwm/soc-events`
- `j784s4-epwm/trip-zone`
- `j784s4-epwm/dead-band`
- `j784s4-epwm/sync`
- `j784s4-epwm/hrpwm-regs`
- `j784s4-epwm/reset`
- `j784s4-ecap/capture`
- `j784s4-ecap/oneshot`
- `j784s4-ecap/delta`
- `j784s4-ecap/prescale`
- `j784s4-ecap/apwm`
- `j784s4-ecap/swsync`
- `j784s4-ecap/overflow`
- `j784s4-eqep/regs`
- `j784s4-ecap/sync-chain`
- `j784s4-motor/lpsc-reset`

## j784s4-eqep-test

Source: `tests/qtest/j784s4-eqep-test.c`

Covers: The J784S4 EQEP0-2 model.

Cases (7):

- `/j784s4-eqep/reset`
- `/j784s4-eqep/quadrature`
- `/j784s4-eqep/wrap`
- `/j784s4-eqep/index-strobe`
- `/j784s4-eqep/compare`
- `/j784s4-eqep/timers`
- `/j784s4-eqep/force`

