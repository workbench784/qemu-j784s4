<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: gpu-codec

3 test files, 37 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## j784s4-bwlim-test

Source: `tests/qtest/j784s4-bwlim-test.c`

Covers: J784S4 CODEC0/CODEC1 VBUSM write and read bandwidth limiters.

Cases (6):

- `/j784s4/bwlim/resets`
- `/j784s4/bwlim/rw-bits`
- `/j784s4/bwlim/windows`
- `/j784s4/bwlim/txn-threshold`
- `/j784s4/bwlim/overflow`
- `/j784s4/bwlim/system-reset`

## j784s4-codec-test

Source: `tests/qtest/j784s4-codec-test.c`

Covers: The J784S4 video codecs' host interface.

Cases (9):

- `/j784s4-codec/resets`
- `/j784s4-codec/linux-probe`
- `/j784s4-codec/not-running`
- `/j784s4-codec/no-codec`
- `/j784s4-codec/interrupt`
- `/j784s4-codec/interrupt-routes`
- `/j784s4-codec/fio`
- `/j784s4-codec/host-regs`
- `/j784s4-codec/tda4vp88`

## j784s4-gpu-test

Source: `tests/qtest/j784s4-gpu-test.c`

Covers: The J784S4 GPU wrapper registers.

Cases (22):

- `/j784s4-gpu/reset`
- `/j784s4-gpu/readback`
- `/j784s4-gpu/widths`
- `/j784s4-gpu/ident-scratch`
- `/j784s4-gpu/event-clear`
- `/j784s4-gpu/safety`
- `/j784s4-gpu/clk-status`
- `/j784s4-gpu/gpio-out`
- `/j784s4-gpu/gpio-in`
- `/j784s4-gpu/power`
- `/j784s4-gpu/host-irq`
- `/j784s4-gpu/event-irq`
- `/j784s4-gpu/ecc-init`
- `/j784s4-gpu/operations`
- `/j784s4-gpu/mtime`
- `/j784s4-gpu/timer`
- `/j784s4-gpu/soc-timer`
- `/j784s4-gpu/system-reset`
- `/j784s4-gpu/main-reset`
- `/j784s4-gpu/module-reset`
- `/j784s4-gpu/bw-limiters`
- `/j784s4-gpu/power-islands`

