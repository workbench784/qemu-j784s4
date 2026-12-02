<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: c7x

2 test files, 41 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## c7x-indep-test

Source: `tests/qtest/indep/c7x-indep-test.c`

Cases (19):

- `/c7x-indep/mem/l2-distinct`
- `/c7x-indep/mem/boot-ram`
- `/c7x-indep/tisci/invalid-proc-id`
- `/c7x-indep/tisci/auth-boot/gp`
- `/c7x-indep/tisci/auth-boot/hs-fs`
- `/c7x-indep/tisci/auth-boot-valid/hs-fs`
- `/c7x-indep/tisci/auth-boot-valid/gp`
- `/c7x-indep/rproc/all-four`
- `/c7x-indep/rproc/mock-echo`
- `/c7x-indep/mbox/reset-values`
- `/c7x-indep/mbox/fifo`
- `/c7x-indep/mbox/raw-status`
- `/c7x-indep/mbox/irq-enable`
- `/c7x-indep/mbox/irq-status`
- `/c7x-indep/mbox/softreset`
- `/c7x-indep/mbox/partial-write`
- `/c7x-indep/mbox/raw-eoi`
- `/c7x-indep/mbox/gic-route`
- `/c7x-indep/mbox/aliases`

## j784s4-c7x-test

Source: `tests/qtest/j784s4-c7x-test.c`

Covers: J784S4 C71SS0-3 as the A72s see them.

Cases (22):

- `/j784s4-evm/c7x/memories`
- `/j784s4-evm/c7x/mailbox`
- `/j784s4-evm/c7x/tisci`
- `/j784s4-evm/c7x/psc-power`
- `/j784s4-evm/c7x/proc-state`
- `/j784s4-evm/c7x/mmr`
- `/j784s4-evm/c7x/msmc1`
- `/j784s4-evm/c7x/cmmu`
- `/j784s4-evm/c7x/c71ss-regs`
- `/j784s4-evm/c7x/dru`
- `/j784s4-evm/c7x/dru-budget`
- `/j784s4-evm/c7x/rpmsg`
- `/j784s4-evm/c7x/rpmsg-vision`
- `/j784s4-evm/c7x/mock`
- `/j784s4-evm/c7x/mock-v2`
- `/j784s4-evm/c7x/ctrl-words`
- `/j784s4-evm/c7x/fw-none`
- `/j784s4-evm/c7x/ping-pong`
- `/j784s4-evm/c7x/remote-service`
- `/j784s4-evm/c7x/crashed`
- `/j784s4-evm/c7x/mock-crash`
- `/j784s4-evm/c7x/mock-migrate`

