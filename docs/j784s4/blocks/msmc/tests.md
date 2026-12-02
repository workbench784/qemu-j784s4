<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: msmc

2 test files, 13 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## j784s4-msmc-busy-test

Source: `tests/qtest/j784s4-msmc-busy-test.c`

Cases (6):

- `/j784s4-msmc-busy/resize-window`
- `/j784s4-msmc-busy/resize-ignores`
- `/j784s4-msmc-busy/resize-carve`
- `/j784s4-msmc-busy/wbinv-window`
- `/j784s4-msmc-busy/wbinv-ignores`
- `/j784s4-msmc-busy/reset-in-window`

## j784s4-msmc-tog-doc-behav-test

Source: `tests/qtest/j784s4-msmc-tog-doc-behav-test.c`

Covers: Behaviours of TRM section 8.1.2 that the MSMC tests do not show.

Cases (7):

- `/j784s4-msmc-tog-doc-behav/fw-fail`
- `/j784s4-msmc-tog-doc-behav/prot-over-addr`
- `/j784s4-msmc-tog-doc-behav/ddr-hole`
- `/j784s4-msmc-tog-doc-behav/a72-no-dru`
- `/j784s4-msmc-tog-doc-behav/a72-no-clec`
- `/j784s4-msmc-tog-doc-behav/sram-window`
- `/j784s4-msmc-tog-doc-behav/null-capture`

