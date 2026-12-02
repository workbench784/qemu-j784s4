<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: ufs

1 test file, 10 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## j784s4-ufs-test

Source: `tests/qtest/j784s4-ufs-test.c`

Covers: J784S4 UFS0 host controller and its subsystem wrapper, no UFS device on the link.

Cases (10):

- `/j784s4-ufs/resets`
- `/j784s4-ufs/ss-ctrl`
- `/j784s4-ufs/hce`
- `/j784s4-ufs/uic`
- `/j784s4-ufs/lists`
- `/j784s4-ufs/crypto`
- `/j784s4-ufs/asf`
- `/j784s4-ufs/clec`
- `/j784s4-ufs/mphy`
- `/j784s4-ufs/vmstate-dme-bound`

