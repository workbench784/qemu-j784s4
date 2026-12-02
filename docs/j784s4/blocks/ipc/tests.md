<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: ipc

4 test files, 36 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## ipc-indep-test

Source: `tests/qtest/indep/ipc-indep-test.c`

Cases (17):

- `/ipc-indep/mbox/reset`
- `/ipc-indep/mbox/fifo`
- `/ipc-indep/mbox/overflow`
- `/ipc-indep/mbox/partial-write`
- `/ipc-indep/mbox/irq-raw`
- `/ipc-indep/mbox/irq-enable`
- `/ipc-indep/mbox/irq-status-clr`
- `/ipc-indep/mbox/irq-notfull`
- `/ipc-indep/mbox/soft-reset`
- `/ipc-indep/mbox/clusters`
- `/ipc-indep/mbox/eoi`
- `/ipc-indep/mbox/alias`
- `/ipc-indep/spinlock/reset`
- `/ipc-indep/spinlock/take-release`
- `/ipc-indep/spinlock/in-use`
- `/ipc-indep/spinlock/soft-reset`
- `/ipc-indep/spinlock/virt-alias`

## j784s4-ipc-intr-behav-test

Source: `tests/qtest/j784s4-ipc-intr-behav-test.c`

Covers: Behaviours of the J784S4 mailboxes, spinlock and interrupt routers as TI's documents state them.

Cases (9):

- `/j784s4-ipc-intr-behav/mbox/layout`
- `/j784s4-ipc-intr-behav/mbox/user-lines`
- `/j784s4-ipc-intr-behav/mbox/any-queue-any-user`
- `/j784s4-ipc-intr-behav/mbox/program-guide`
- `/j784s4-ipc-intr-behav/mbox/ack-refire`
- `/j784s4-ipc-intr-behav/mbox/main-reset`
- `/j784s4-ipc-intr-behav/spinlock/all-locks`
- `/j784s4-ipc-intr-behav/spinlock/recovery`
- `/j784s4-ipc-intr-behav/intr/program-sequence`

## j784s4-ipc-test

Source: `tests/qtest/j784s4-ipc-test.c`

Covers: The J784S4 mailboxes and hardware spinlock.

Cases (8):

- `/j784s4-ipc/mailbox-revision`
- `/j784s4-ipc/mailbox-fifo`
- `/j784s4-ipc/mailbox-irq`
- `/j784s4-ipc/mailbox-bounds`
- `/j784s4-ipc/mailbox-eoi`
- `/j784s4-ipc/mailbox-partial`
- `/j784s4-ipc/hwspinlock`
- `/j784s4-ipc/hwspinlock-virt-alias`

## j784s4-spinlock-lpsc-test

Source: `tests/qtest/j784s4-spinlock-lpsc-test.c`

Covers: NAVSS0_SPINLOCK_0 loses its locks when its LPSC is powered off.

Cases (2):

- `/j784s4-spinlock-lpsc/off-frees`
- `/j784s4-spinlock-lpsc/enable-go-keeps`

