<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: dmpac

17 test files, 80 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## j784s4-ctset2-test

Source: `tests/qtest/j784s4-ctset2-test.c`

Covers: The J784S4 DMPAC0_CTSET_0 at 0x0F420000.

Cases (13):

- `/j784s4-ctset2/reset-values`
- `/j784s4-ctset2/write-readback`
- `/j784s4-ctset2/self-clearing`
- `/j784s4-ctset2/ownership`
- `/j784s4-ctset2/ctcr`
- `/j784s4-ctset2/irq-views`
- `/j784s4-ctset2/widths`
- `/j784s4-ctset2/system-reset`
- `/j784s4-ctset2/cnt-occurrence`
- `/j784s4-ctset2/cnt-duration`
- `/j784s4-ctset2/cnt-interval`
- `/j784s4-ctset2/cnt-watchdog`
- `/j784s4-ctset2/cnt-chain`

## j784s4-dmpac-dof-test

Source: `tests/qtest/j784s4-dmpac-dof-test.c`

Cases (5):

- `/j784s4/dmpac-dof/reset`
- `/j784s4/dmpac-dof/rw`
- `/j784s4/dmpac-dof/ram`
- `/j784s4/dmpac-dof/start`
- `/j784s4/dmpac-dof/rows`

## j784s4-dmpac-dru-test

Source: `tests/qtest/j784s4-dmpac-dru-test.c`

Covers: J784S4 DMPAC0_DRU_0, the DMPAC's UTC.

Cases (4):

- `/j784s4/dmpac-dru/ident`
- `/j784s4/dmpac-dru/queues`
- `/j784s4/dmpac-dru/channels`
- `/j784s4/dmpac-dru/events`

## j784s4-dmpac-foco-test

Source: `tests/qtest/j784s4-dmpac-foco-test.c`

Covers: TI J784S4 DMPAC0_FOCO_0 / DMPAC0_FOCO_1.

Cases (6):

- `/j784s4/dmpac-foco/reset`
- `/j784s4/dmpac-foco/access`
- `/j784s4/dmpac-foco/convert8`
- `/j784s4/dmpac-foco/events`
- `/j784s4/dmpac-foco/convert12`
- `/j784s4/dmpac-foco/module-reset`

## j784s4-dmpac-hts-test

Source: `tests/qtest/j784s4-dmpac-hts-test.c`

Covers: The J784S4's DMPAC0 hardware thread scheduler.

Cases (13):

- `/j784s4-dmpac-hts/registers`
- `/j784s4-dmpac-hts/start-all`
- `/j784s4-dmpac-hts/start-rules`
- `/j784s4-dmpac-hts/pattern-adapter`
- `/j784s4-dmpac-hts/prod-dec`
- `/j784s4-dmpac-hts/debug`
- `/j784s4-dmpac-hts/widths`
- `/j784s4-dmpac-hts/reset`
- `/j784s4-dmpac-hts/frame-done`
- `/j784s4-dmpac-hts/frame-held`
- `/j784s4-dmpac-hts/watchdog`
- `/j784s4-dmpac-hts/bw-limiter`
- `/j784s4-dmpac-hts/sockets`

## j784s4-dmpac-intd-test

Source: `tests/qtest/j784s4-dmpac-intd-test.c`

Covers: The J784S4 DMPAC0_INTD_0 interrupt distributor.

Cases (10):

- `/j784s4/dmpac-intd/reset-values`
- `/j784s4/dmpac-intd/readonly-eoi`
- `/j784s4/dmpac-intd/enable-views`
- `/j784s4/dmpac-intd/status-views`
- `/j784s4/dmpac-intd/line`
- `/j784s4/dmpac-intd/event-latch`
- `/j784s4/dmpac-intd/level-input`
- `/j784s4/dmpac-intd/vector`
- `/j784s4/dmpac-intd/system-reset`
- `/j784s4/dmpac-intd/sde-source`

## j784s4-dmpac-isc-test

Source: `tests/qtest/j784s4-dmpac-isc-test.c`

Cases (4):

- `/j784s4/dmpac-isc/resets`
- `/j784s4/dmpac-isc/fields`
- `/j784s4/dmpac-isc/lock`
- `/j784s4/dmpac-isc/main-reset`

## j784s4-dmpac-sde-test

Source: `tests/qtest/j784s4-dmpac-sde-test.c`

Covers: The J784S4 DMPAC0_SDE_0 at 0x0F500000.

Cases (5):

- `j784s4/dmpac-sde/resets`
- `j784s4/dmpac-sde/rw-bits`
- `j784s4/dmpac-sde/frame`
- `j784s4/dmpac-sde/status-submodules`
- `j784s4/dmpac-sde/subword-reset`

## j784s4-dmpac-top-test

Source: `tests/qtest/j784s4-dmpac-top-test.c`

Covers: J784S4 DMPAC0 top registers at 0x0F400000.

Cases (4):

- `/j784s4/dmpac-top/reset`
- `/j784s4/dmpac-top/rw`
- `/j784s4/dmpac-top/gate-dof`
- `/j784s4/dmpac-top/gate-sde`

## j784s4-dmpac0-ctset-regcap-test

Source: `tests/qtest/j784s4-dmpac0-ctset-regcap-test.c`

Cases (2):

- `j784s4-dmpac0-ctset-regcap/reset`
- `j784s4-dmpac0-ctset-regcap/access`

## j784s4-dmpac0-dof-regcap-test

Source: `tests/qtest/j784s4-dmpac0-dof-regcap-test.c`

Cases (2):

- `j784s4-dmpac0-dof-regcap/reset`
- `j784s4-dmpac0-dof-regcap/access`

## j784s4-dmpac0-foco0-regcap-test

Source: `tests/qtest/j784s4-dmpac0-foco0-regcap-test.c`

Cases (2):

- `j784s4-dmpac0-foco0-regcap/reset`
- `j784s4-dmpac0-foco0-regcap/access`

## j784s4-dmpac0-foco1-regcap-test

Source: `tests/qtest/j784s4-dmpac0-foco1-regcap-test.c`

Cases (2):

- `j784s4-dmpac0-foco1-regcap/reset`
- `j784s4-dmpac0-foco1-regcap/access`

## j784s4-dmpac0-hts-regcap-test

Source: `tests/qtest/j784s4-dmpac0-hts-regcap-test.c`

Cases (2):

- `j784s4-dmpac0-hts-regcap/reset`
- `j784s4-dmpac0-hts-regcap/access`

## j784s4-dmpac0-intd-regcap-test

Source: `tests/qtest/j784s4-dmpac0-intd-regcap-test.c`

Cases (2):

- `j784s4-dmpac0-intd-regcap/reset`
- `j784s4-dmpac0-intd-regcap/access`

## j784s4-dmpac0-regcap-test

Source: `tests/qtest/j784s4-dmpac0-regcap-test.c`

Cases (2):

- `j784s4-dmpac0-regcap/reset`
- `j784s4-dmpac0-regcap/access`

## j784s4-dmpac0-sde-regcap-test

Source: `tests/qtest/j784s4-dmpac0-sde-regcap-test.c`

Cases (2):

- `j784s4-dmpac0-sde-regcap/reset`
- `j784s4-dmpac0-sde-regcap/access`

