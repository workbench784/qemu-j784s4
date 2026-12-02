<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: rat-pvu

2 test files, 12 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## j784s4-pvu-test

Source: `tests/qtest/j784s4-pvu-test.c`

Covers: The J784S4's NAVSS0 PVU0 and PVU1 in the j784s4-evm machine.

Cases (11):

- `/j784s4-pvu/resets`
- `/j784s4-pvu/views`
- `/j784s4-pvu/translate`
- `/j784s4-pvu/fault-irq`
- `/j784s4-pvu/select`
- `/j784s4-pvu/aliases`
- `/j784s4-pvu/flush`
- `/j784s4-pvu/gasket-esm`
- `/j784s4-pvu/chain-pages`
- `/j784s4-pvu/perm-fault`
- `/j784s4-pvu/tog-selftest`

## j784s4-trm-8.3-pvu-chain-test

Source: `tests/qtest/j784s4-trm-8.3-pvu-chain-test.c`

Covers: J784S4 behaviour cases in the j784s4-evm machine.

Cases (1):

- `/j784s4-trm-8.3-pvu-chain/b24-chain-first-tlb`

