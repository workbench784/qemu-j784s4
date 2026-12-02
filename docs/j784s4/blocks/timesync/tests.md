<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: timesync

8 test files, 78 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## j784s4-cpts-comp-test

Source: `tests/qtest/j784s4-cpts-comp-test.c`

Covers: The CPTS compare output in toggle mode.

Cases (2):

- `/j784s4-cpts-comp/nudge-one-rclk`
- `/j784s4-cpts-comp/toggle-polarity0`

## j784s4-cpts-timesync-delay-test

Source: `tests/qtest/j784s4-cpts-timesync-delay-test.c`

Covers: TRM SPRUJ52 chapter 11.

Cases (4):

- `/j784s4-cpts-timesync-delay/cpts/comp-delay`
- `/j784s4-cpts-timesync-delay/cpts/sync-lag`
- `/j784s4-cpts-timesync-delay/cpts/sync-lag-push`
- `/j784s4-cpts-timesync-delay/cpts/add-val-32`

## j784s4-timermgr-doc-behav-test

Source: `tests/qtest/j784s4-timermgr-doc-behav-test.c`

Covers: TI J784S4 NAVSS Timer Manager by behaviour.

Cases (8):

- `/j784s4-timermgr-doc-behav/init-sequence`
- `/j784s4-timermgr-doc-behav/oes-invalid`
- `/j784s4-timermgr-doc-behav/rollover-epoch`
- `/j784s4-timermgr-doc-behav/touch`
- `/j784s4-timermgr-doc-behav/disable-enable`
- `/j784s4-timermgr-doc-behav/power-down`
- `/j784s4-timermgr-doc-behav/touch-keeps-enable`
- `/j784s4-timermgr-doc-behav/enable-needs-set`

## j784s4-timermgr-misc-t3-test

Source: `tests/qtest/j784s4-timermgr-misc-t3-test.c`

Cases (9):

- `/j784s4-timermgr-misc-t3/max-inclusive`
- `/j784s4-timermgr-misc-t3/oes-rewrite`
- `/j784s4-timermgr-misc-t3/no-setup`
- `/j784s4-timermgr-misc-t3/mass-enable-reads-0`
- `/j784s4-timermgr-misc-t3/one-timer-only`
- `/j784s4-timermgr-misc-t3/disable-status`
- `/j784s4-timermgr-misc-t3/counter-resumes`
- `/j784s4-timermgr-misc-t3/expired-kept`
- `/j784s4-timermgr-misc-t3/reset-while-off`

## j784s4-trm-11-cpts-rclk-test

Source: `tests/qtest/j784s4-trm-11-cpts-rclk-test.c`

Covers: J784S4 behaviours that no other case shows.

Cases (1):

- `/j784s4-trm-11-cpts-rclk/rclk-select`

## ti-k3-cpts-test

Source: `tests/qtest/ti-k3-cpts-test.c`

Covers: The TI K3 CPTS model.

Cases (19):

- `/ti-k3-cpts/regs-rate`
- `/ti-k3-cpts/fifo-int-test`
- `/ti-k3-cpts/comp`
- `/ti-k3-cpts/genf`
- `/ti-k3-cpts/ppm-nudge`
- `/ti-k3-cpts/hw-push-roll`
- `/ti-k3-cpts/wiring`
- `/ti-k3-cpts/alias-64bit`
- `/ti-k3-cpts/rftclk-sel`
- `/ti-k3-cpts/mode32`
- `/ti-k3-cpts/nudge-one`
- `/ti-k3-cpts/comp32`
- `/ti-k3-cpts/comp-toggle`
- `/ti-k3-cpts/ts-sync`
- `/ti-k3-cpts/genf-adjust`
- `/ti-k3-cpts/evnt-pend`
- `/ti-k3-cpts/ts-sync-lag`
- `/ti-k3-cpts/comp-delay-pol`
- `/ti-k3-cpts/mode32-add-val`

## ti-k3-timermgr-test

Source: `tests/qtest/ti-k3-timermgr-test.c`

Covers: The TI K3 NAVSS Timer Manager on the j784s4-evm machine.

Cases (5):

- `/ti-k3-timermgr/resets`
- `/ti-k3-timermgr/counter`
- `/ti-k3-timermgr/expiry-status`
- `/ti-k3-timermgr/max-timer`
- `/ti-k3-timermgr/rollover`

## timesync-indep-test

Source: `tests/qtest/indep/timesync-indep-test.c`

Cases (30):

- `/timesync-indep/router/reset`
- `/timesync-indep/router/rw`
- `/timesync-indep/router/gtc-push`
- `/timesync-indep/router/gtc-stopped`
- `/timesync-indep/router/enable-gates`
- `/timesync-indep/router/outputs-hw1-8`
- `/timesync-indep/router/genf-loop`
- `/timesync-indep/router/ts-sync`
- `/timesync-indep/router/timer14-pwm`
- `/timesync-indep/router/mcu-cpsw0-hw3`
- `/timesync-indep/cpts/reset`
- `/timesync-indep/cpts/rw`
- `/timesync-indep/cpts/wo-config`
- `/timesync-indep/cpts/push-event`
- `/timesync-indep/cpts/enable-resets`
- `/timesync-indep/cpts/load64`
- `/timesync-indep/cpts/rollover32`
- `/timesync-indep/cpts/no-rollover64`
- `/timesync-indep/cpts/add-val`
- `/timesync-indep/cpts/nudge`
- `/timesync-indep/cpts/ppm`
- `/timesync-indep/cpts/fifo`
- `/timesync-indep/cpts/irq`
- `/timesync-indep/cpts/int-test`
- `/timesync-indep/cpts/hw-push-enable`
- `/timesync-indep/cpts/comp-event`
- `/timesync-indep/cpts/comp-64`
- `/timesync-indep/genf/no-events`
- `/timesync-indep/genf/nudge-stop`
- `/timesync-indep/genf/ppm`

