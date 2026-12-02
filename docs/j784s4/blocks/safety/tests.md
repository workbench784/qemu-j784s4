<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: safety

21 test files, 231 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## eccaggr-indep-test

Source: `tests/qtest/indep/eccaggr-indep-test.c`

Covers: Independent qtests for the J784S4 ECC aggregator instances that safety-indep-test does not reach.

Cases (1):

- `/eccaggr-indep/virtss-alias`

## j784s4-bist-doc-behav-test

Source: `tests/qtest/j784s4-bist-doc-behav-test.c`

Covers: The TRM 12.10.4 behaviours.

No case with a literal name.

## j784s4-cc-ecc-aggr-test

Source: `tests/qtest/j784s4-cc-ecc-aggr-test.c`

Cases (3):

- `/j784s4/cc-ecc-aggr/regs`
- `/j784s4/cc-ecc-aggr/esm`
- `/j784s4/cc-ecc-aggr/aw-or`

## j784s4-cc-pbist-test

Source: `tests/qtest/j784s4-cc-pbist-test.c`

Covers: The J784S4 compute cluster's 13 PBISTs with TI's test data of TRM 5.5.27.1.1 for each instance.

Cases (6):

- `/j784s4/cc-pbist/rom`
- `/j784s4/cc-pbist/negative`
- `/j784s4/cc-pbist/done-line`
- `/j784s4/cc-pbist/pact-gate`
- `/j784s4/cc-pbist/program-regs`
- `/j784s4/cc-pbist/positive-select`

## j784s4-dcc-doc-behav-test

Source: `tests/qtest/j784s4-dcc-doc-behav-test.c`

Covers: The TRM section 12.10.1 Dual Clock Comparator behaviours that the other DCC cases do not show.

Cases (9):

- `/j784s4-dcc-doc-behav/seed-load`
- `/j784s4-dcc-doc-behav/error-moment`
- `/j784s4-dcc-doc-behav/single-shot-end`
- `/j784s4-dcc-doc-behav/disable-stops`
- `/j784s4-dcc-doc-behav/singleshot-values`
- `/j784s4-dcc-doc-behav/single-shot-error`
- `/j784s4-dcc-doc-behav/levels`
- `/j784s4-dcc-doc-behav/error-trace`
- `/j784s4-dcc-doc-behav/fifo-non-full`

## j784s4-diag-doc-behav-test

Source: `tests/qtest/j784s4-diag-doc-behav-test.c`

Covers: TI's documented behaviours of TRM 12.10.

No case with a literal name.

## j784s4-eccaggr-inj-test

Source: `tests/qtest/j784s4-eccaggr-inj-test.c`

Covers: J784S4 ECC aggregator injection behaviours of TRM section 12.10.6.

Cases (3):

- `/j784s4-eccaggr-inj/inject-only-ip`
- `/j784s4-eccaggr-inj/ecc-enable`
- `/j784s4-eccaggr-inj/write-through`

## j784s4-eccaggr-t2-behav-test

Source: `tests/qtest/j784s4-eccaggr-t2-behav-test.c`

Covers: J784S4 ECC aggregator behaviours of TRM section 12.10.6.

Cases (8):

- `/j784s4-eccaggr-t2/endpoint-kinds`
- `/j784s4-eccaggr-t2/endpoint-ids`
- `/j784s4-eccaggr-t2/reserved`
- `/j784s4-eccaggr-t2/serial-access`
- `/j784s4-eccaggr-t2/status-info`
- `/j784s4-eccaggr-t2/ded-causes`
- `/j784s4-eccaggr-t2/cbass-inject`
- `/j784s4-eccaggr-t2/esm-setup`

## j784s4-esm-ecc-doc-behav-test

Source: `tests/qtest/j784s4-esm-ecc-doc-behav-test.c`

Covers: J784S4 ESM and ECC aggregator behaviours as TI documents them in TRM 12.10.2 and TRM 12.10.6.

Cases (15):

- `/j784s4-esm-ecc-doc-behav/esm-response`
- `/j784s4-esm-ecc-doc-behav/esm-cfg-service`
- `/j784s4-esm-ecc-doc-behav/esm-any-event`
- `/j784s4-esm-ecc-doc-behav/esm-pulse-eoi`
- `/j784s4-esm-ecc-doc-behav/esm-pulse-new`
- `/j784s4-esm-ecc-doc-behav/esm-pin-pending`
- `/j784s4-esm-ecc-doc-behav/esm-interval-no-restart`
- `/j784s4-esm-ecc-doc-behav/esm-interval-clock`
- `/j784s4-esm-ecc-doc-behav/ecc-serial-write`
- `/j784s4-esm-ecc-doc-behav/ecc-cbass-capture`
- `/j784s4-esm-ecc-doc-behav/ecc-stat3-clear`
- `/j784s4-esm-ecc-doc-behav/ecc-sec-inline`
- `/j784s4-esm-ecc-doc-behav/ecc-error-once-ded`
- `/j784s4-esm-ecc-doc-behav/ecc-handling-order`
- `/j784s4-esm-ecc-doc-behav/ecc-cbass-check`

## j784s4-esm-split-doc-behav-test

Source: `tests/qtest/j784s4-esm-split-doc-behav-test.c`

Cases (2):

- `/j784s4-esm-split/hi-clear-optional`
- `/j784s4-esm-split/soft-reset-pin-idle`

## j784s4-esm-t2-doc-behav-test

Source: `tests/qtest/j784s4-esm-t2-doc-behav-test.c`

Covers: J784S4 ESM behaviours of TRM 12.10.2.

Cases (16):

- `/j784s4-esm-t2/per-input`
- `/j784s4-esm-t2/irq-conditions`
- `/j784s4-esm-t2/pri-none`
- `/j784s4-esm-t2/pri-both-fields`
- `/j784s4-esm-t2/group-walk`
- `/j784s4-esm-t2/cfg-service`
- `/j784s4-esm-t2/eoi-more`
- `/j784s4-esm-t2/pulse-latched`
- `/j784s4-esm-t2/pin-flows`
- `/j784s4-esm-t2/clear-kinds`
- `/j784s4-esm-t2/groups`
- `/j784s4-esm-t2/pulse-absorbed`
- `/j784s4-esm-t2/three-conditions`
- `/j784s4-esm-t2/min-time-many-clears`
- `/j784s4-esm-t2/wait-no-reload`
- `/j784s4-esm-t2/periodic-checks`

## j784s4-esm-t3-doc-behav-test

Source: `tests/qtest/j784s4-esm-t3-doc-behav-test.c`

Covers: J784S4 ESM behaviours.

Cases (16):

- `/j784s4-esm-t3-doc-behav/outputs`
- `/j784s4-esm-t3-doc-behav/cfg-keeps-events`
- `/j784s4-esm-t3-doc-behav/low-level-source`
- `/j784s4-esm-t3-doc-behav/high-level-source`
- `/j784s4-esm-t3-doc-behav/per-bit-level`
- `/j784s4-esm-t3-doc-behav/per-bit-pulse-high`
- `/j784s4-esm-t3-doc-behav/capture-late-enable`
- `/j784s4-esm-t3-doc-behav/reads-no-ack`
- `/j784s4-esm-t3-doc-behav/remap`
- `/j784s4-esm-t3-doc-behav/pin-en-clr`
- `/j784s4-esm-t3-doc-behav/interval-reload`
- `/j784s4-esm-t3-doc-behav/force-no-interval`
- `/j784s4-esm-t3-doc-behav/event-in-force`
- `/j784s4-esm-t3-doc-behav/warm-reset-idle`
- `/j784s4-esm-t3-doc-behav/level-default`
- `/j784s4-esm-t3-doc-behav/pwm-error-held`

## j784s4-esm-test

Source: `tests/qtest/j784s4-esm-test.c`

Covers: The J784S4 ESMs and MCU_R5FSS0's CCMR5 on the j784s4-evm machine.

Cases (14):

- `/j784s4-esm/regs`
- `/j784s4-esm/event-irq`
- `/j784s4-esm/ccmr5`
- `/j784s4-esm/ccmr5-polarity`
- `/j784s4-esm/r5-ecc-aggr`
- `/j784s4-esm/inject-chain`
- `/j784s4-esm/rti-pmic-reset`
- `/j784s4-esm/min-interval`
- `/j784s4-esm/pulse-relatch`
- `/j784s4-esm/mcu-no-pwm`
- `/j784s4-esm/nerr-mcu`
- `/j784s4-esm/last-reset`
- `/j784s4-esm/pwm`
- `/j784s4-esm/wkup-pwm`

## j784s4-lbist-reset-test

Source: `tests/qtest/j784s4-lbist-reset-test.c`

Cases (2):

- `/j784s4-lbist-reset/run-held-in-reset`
- `/j784s4-lbist-reset/reset-after-exit`

## j784s4-mcrc-t2-behav-test

Source: `tests/qtest/j784s4-mcrc-t2-behav-test.c`

Covers: The TRM section 12.10.3 MCRC behaviours that the safety and diagnostics cases do not show.

No case with a literal name.

## j784s4-navss-ecc-test

Source: `tests/qtest/j784s4-navss-ecc-test.c`

Cases (6):

- `/j784s4-navss-ecc/reset`
- `/j784s4-navss-ecc/esm`
- `/j784s4-navss-ecc/inject`
- `/j784s4-navss-ecc/aggr-err`
- `/j784s4-navss-ecc/wrap-errs`
- `/j784s4-navss-ecc/capture-lock`

## j784s4-pbist-test

Source: `tests/qtest/j784s4-pbist-test.c`

Covers: The J784S4 PBIST programs.

Cases (8):

- `/j784s4/pbist/negative-program`
- `/j784s4/pbist/rom-program`
- `/j784s4/pbist/rom-other-vectors`
- `/j784s4/pbist/fsra`
- `/j784s4/pbist/positive-select`
- `/j784s4/pbist/scr-unused`
- `/j784s4/pbist/wrenz-pgs`
- `/j784s4/pbist/program-regs`

## j784s4-periph-ecc-test

Source: `tests/qtest/j784s4-periph-ecc-test.c`

Cases (10):

- `/j784s4-periph-ecc/reset`
- `/j784s4-periph-ecc/esm`
- `/j784s4-periph-ecc/msram-ram`
- `/j784s4-periph-ecc/msram-inject`
- `/j784s4-periph-ecc/psram-inject`
- `/j784s4-periph-ecc/fifo-inject`
- `/j784s4-periph-ecc/cpsw-esm`
- `/j784s4-periph-ecc/cpsw2g-regs`
- `/j784s4-periph-ecc/cpsw9g-regs`
- `/j784s4-periph-ecc/cpsw-regs`

## j784s4-safety-behav-test

Source: `tests/qtest/j784s4-safety-behav-test.c`

Cases (12):

- `/j784s4-safety-behav/esm-main-warm-reset`
- `/j784s4-safety-behav/esm-mcu-warm-reset`
- `/j784s4-safety-behav/dcc-clock0-absent`
- `/j784s4-safety-behav/dcc-clock1-absent`
- `/j784s4-safety-behav/rams`
- `/j784s4-safety-behav/ecc-aggr`
- `/j784s4-safety-behav/eccaggr-err-bit`
- `/j784s4-safety-behav/secmmr-cluster`
- `/j784s4-safety-behav/ddpa`
- `/j784s4-safety-behav/esm-safety-pins`
- `/j784s4-safety-behav/esm-doc-events`
- `/j784s4-safety-behav/eccaggr-doc`

## j784s4-safety-test

Source: `tests/qtest/j784s4-safety-test.c`

Covers: The J784S4 safety-block stubs.

Cases (17):

- `/j784s4-safety/pbist`
- `/j784s4-safety/lbist`
- `/j784s4-safety/dcc`
- `/j784s4-safety/mcrc`
- `/j784s4-safety/mcrc-narrow`
- `/j784s4-safety/mcrc-debug`
- `/j784s4-safety/ecc`
- `/j784s4-safety/reset`
- `/j784s4-safety/pbist-sheet`
- `/j784s4-safety/dcc-sheet`
- `/j784s4-safety/mcrc-sheet`
- `/j784s4-safety/mcrc-virt-alias`
- `/j784s4-safety/mcrc-capture-cpy`
- `/j784s4-safety/mcrc-int-offset-lanes`
- `/j784s4-safety/ecc-sheet`
- `/j784s4-safety/ecc-endpoints`
- `/j784s4-safety/dcc-router`

## safety-indep-test

Source: `tests/qtest/indep/safety-indep-test.c`

Covers: Independent qtests for the J784S4 safety blocks.

Cases (83):

- `/safety-indep/esm/reset-values`
- `/safety-indep/esm/raw-sts`
- `/safety-indep/esm/enables-prio`
- `/safety-indep/esm/esm0-low-high-irq`
- `/safety-indep/esm/esm0-global-enable`
- `/safety-indep/esm/esm0-eoi`
- `/safety-indep/esm/soft-reset`
- `/safety-indep/esm/cfg-error`
- `/safety-indep/esm/cfg-error-reserved`
- `/safety-indep/esm/esm0-cfg-irq`
- `/safety-indep/esm/mcu-wkup-irq-lines`
- `/safety-indep/esm/pin-assert`
- `/safety-indep/esm/pin-min-interval`
- `/safety-indep/esm/pin-pending`
- `/safety-indep/esm/pin-key`
- `/safety-indep/esm/pwm`
- `/safety-indep/esm/chain`
- `/safety-indep/rti/reset-values`
- `/safety-indep/rti/register-access`
- `/safety-indep/rti/enable-count`
- `/safety-indep/rti/locks`
- `/safety-indep/rti/service`
- `/safety-indep/rti/expiry-status`
- `/safety-indep/rti/expiry-esm`
- `/safety-indep/rti/status-w1c`
- `/safety-indep/rti/wrong-key`
- `/safety-indep/rti/wrong-key-esm`
- `/safety-indep/rti/window-early`
- `/safety-indep/rti/window-change-deferred`
- `/safety-indep/dcc/reset-values`
- `/safety-indep/dcc/register-access`
- `/safety-indep/dcc/count-read`
- `/safety-indep/dcc/single-shot`
- `/safety-indep/dcc/single-shot-cnt1`
- `/safety-indep/dcc/done-disabled`
- `/safety-indep/dcc/error-fast`
- `/safety-indep/dcc/error-slow`
- `/safety-indep/dcc/error-esm`
- `/safety-indep/dcc/errflg-w1c`
- `/safety-indep/dcc/error-disabled`
- `/safety-indep/dcc/continuous`
- `/safety-indep/dcc/continue-on-error`
- `/safety-indep/dcc/errcnt`
- `/safety-indep/dcc/fifo-error`
- `/safety-indep/dcc/fifo-nonerr`
- `/safety-indep/mcrc/reset-values`
- `/safety-indep/mcrc/register-access`
- `/safety-indep/mcrc/full-cpu`
- `/safety-indep/mcrc/semi-cpu`
- `/safety-indep/mcrc/semi-overrun`
- `/safety-indep/mcrc/auto`
- `/safety-indep/mcrc/auto-underrun`
- `/safety-indep/mcrc/auto-overrun`
- `/safety-indep/mcrc/timeout`
- `/safety-indep/mcrc/timeout-block`
- `/safety-indep/mcrc/int-offset`
- `/safety-indep/mcrc/interrupt`
- `/safety-indep/pbist/reset-values`
- `/safety-indep/pbist/register-access`
- `/safety-indep/pbist/negative`
- `/safety-indep/pbist/positive`
- `/safety-indep/pbist/exit`
- `/safety-indep/pbist/rom-pass`
- `/safety-indep/pbist/rom-fail`
- `/safety-indep/lbist/registers`
- `/safety-indep/lbist/run-mainr5f0`
- `/safety-indep/lbist/post-stat`
- `/safety-indep/ecc/reset-values`
- `/safety-indep/ecc/svbus-vector`
- `/safety-indep/ecc/endpoint-reset`
- `/safety-indep/ecc/svbus-write`
- `/safety-indep/ecc/interrupt-regs`
- `/safety-indep/ecc/ram-sec-inject`
- `/safety-indep/ecc/ram-sec-esm`
- `/safety-indep/ecc/ram-sec-clear`
- `/safety-indep/ecc/ram-ded`
- `/safety-indep/ecc/ram-ded-row`
- `/safety-indep/ecc/ram-ded-esm`
- `/safety-indep/ecc/cbass-inject`
- `/safety-indep/ecc/cbass-pend-clr`
- `/safety-indep/ecc/cbass-esm`
- `/safety-indep/ecc/cbass-force-n-bit`
- `/safety-indep/ecc/inject-only`

