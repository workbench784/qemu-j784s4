<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: interrupts

7 test files, 116 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## clec-indep-test

Source: `tests/qtest/indep/clec-indep-test.c`

Cases (30):

- `/clec-indep/regs/reset`
- `/clec-indep/regs/ro`
- `/clec-indep/regs/mrr-fields`
- `/clec-indep/regs/mrr-per-event`
- `/clec-indep/regs/wo`
- `/clec-indep/regs/lock`
- `/clec-indep/regs/hole`
- `/clec-indep/send/ese`
- `/clec-indep/send/ecr`
- `/clec-indep/send/soc-out`
- `/clec-indep/send/lock`
- `/clec-indep/send/drop`
- `/clec-indep/in/timer0`
- `/clec-indep/in/uart0`
- `/clec-indep/in/adc0`
- `/clec-indep/in/loopback`
- `/clec-indep/esm/route`
- `/clec-indep/lock/gelrs-ns-event`
- `/clec-indep/lock/gelrns`
- `/clec-indep/send/mrr-rewrite`
- `/clec-indep/in/pulse-held`
- `/clec-indep/in/loopback-latch`
- `/clec-indep/esm/or`
- `/clec-indep/esm/outs`
- `/clec-indep/err/ns-read`
- `/clec-indep/err/ns-write`
- `/clec-indep/err/ns-esr`
- `/clec-indep/err/ns-own`
- `/clec-indep/err/priv`
- `/clec-indep/err/addr`

## gic-indep-test

Source: `tests/qtest/indep/gic-indep-test.c`

Covers: Independent tests of the J784S4 GIC-500 integration, the interrupt routers and the interrupt aggregators, written from TI's documents only, with Arm's GIC-500 TRM for the GIC's own ID values and TI's ....

Cases (35):

- `j784s4-indep-gic/gic/iidr`
- `j784s4-indep-gic/gic/pidr`
- `j784s4-indep-gic/gic/typer`
- `j784s4-indep-gic/gic/ctlr-are`
- `j784s4-indep-gic/gic/no-sgir`
- `j784s4-indep-gic/gic/spi-range`
- `j784s4-indep-gic/gic/redist`
- `j784s4-indep-gic/gic/tfa-probe`
- `j784s4-indep-gic/gic/waker`
- `j784s4-indep-gic/gic/spi-state`
- `j784s4-indep-gic/gic/priority`
- `j784s4-indep-gic/gic/groups`
- `j784s4-indep-gic/gic/icfgr`
- `j784s4-indep-gic/gic/irouter`
- `j784s4-indep-gic/gic/mbi`
- `j784s4-indep-gic/gic/sgi-ppi-banked`
- `j784s4-indep-gic/gic/impdef`
- `j784s4-indep-gic/gic/reset`
- `j784s4-indep-gic/its/regs`
- `j784s4-indep-gic/its/cmdq`
- `j784s4-indep-gic/its/lpi`
- `j784s4-indep-gic/map/timer`
- `j784s4-indep-gic/rtr/reset`
- `j784s4-indep-gic/rtr/navss-alias`
- `j784s4-indep-gic/e2e/navss-mailbox`
- `j784s4-indep-gic/e2e/inta-navss`
- `j784s4-indep-gic/e2e/gpiomux`
- `j784s4-indep-gic/e2e/wkup-gpiomux`
- `j784s4-indep-gic/e2e/cmpevent`
- `j784s4-indep-gic/e2e/levi-to-gic`
- `j784s4-indep-gic/inta/alias`
- `j784s4-indep-gic/inta/reset`
- `j784s4-indep-gic/inta/gevi-count`
- `j784s4-indep-gic/inta/gevi-irqmode`
- `j784s4-indep-gic/inta/mcast`

## j784s4-clec-ipc-behav-test

Source: `tests/qtest/j784s4-clec-ipc-behav-test.c`

Covers: The J784S4 CLEC's C7x messaging path.

Cases (5):

- `/j784s4-clec-ipc-behav/c7x/single-cast`
- `/j784s4-clec-ipc-behav/c7x/broadcast`
- `/j784s4-clec-ipc-behav/c7x/not-sent`
- `/j784s4-clec-ipc-behav/c7x/mailbox`
- `/j784s4-clec-ipc-behav/c7x/core-input`

## j784s4-gic-behav-test

Source: `tests/qtest/j784s4-gic-behav-test.c`

Covers: J784S4 GIC-500 distributor and A72 timer PPI behaviours.

Cases (18):

- `/j784s4-gic-behav/gicd/frame`
- `/j784s4-gic-behav/gicd/identity`
- `/j784s4-gic-behav/gicd/spi-range`
- `/j784s4-gic-behav/gicd/ctlr`
- `/j784s4-gic-behav/gicd/no-sgir`
- `/j784s4-gic-behav/gicd/spi-state`
- `/j784s4-gic-behav/gicd/groups`
- `/j784s4-gic-behav/gicd/icfgr`
- `/j784s4-gic-behav/gicd/nsacr`
- `/j784s4-gic-behav/gicd/itargetsr`
- `/j784s4-gic-behav/gicd/sgi-ppi-raz`
- `/j784s4-gic-behav/a72/timer-ppis`
- `/j784s4-gic-behav/a72/pmu-maint-ppis`
- `/j784s4-gic-behav/cpuif/sgi-send`
- `/j784s4-gic-behav/cpuif/fiq-ack-eoi-pmr`
- `/j784s4-gic-behav/cpuif/irq-ns`
- `/j784s4-gic-behav/cpuif/virq-vfiq`
- `/j784s4-gic-behav/its/lpi-cache-64`

## j784s4-gic-err-esm-test

Source: `tests/qtest/j784s4-gic-err-esm-test.c`

Covers: The J784S4 GIC-500's error and wake outputs.

Cases (4):

- `/j784s4-gic-err-esm/axim-err`
- `/j784s4-gic-err-esm/ecc-aggr`
- `/j784s4-gic-err-esm/wake-mcu`
- `/j784s4-gic-err-esm/wake-main`

## j784s4-gic-ppisr-test

Source: `tests/qtest/j784s4-gic-ppisr-test.c`

Covers: The J784S4 GIC-500's GICR_PPISR follows the PPI input lines.

Cases (3):

- `/j784s4-gic-ppisr/level`
- `/j784s4-gic-ppisr/per-core`
- `/j784s4-gic-ppisr/read-only`

## ti-k3-intr-test

Source: `tests/qtest/ti-k3-intr-test.c`

Covers: The J784S4 interrupt routers and the DMSC's resource management, on the j784s4-evm machine.

Cases (22):

- `/ti-k3-intr/registers`
- `/ti-k3-intr/registers-wave1`
- `/ti-k3-intr/cmpevent-to-gic`
- `/ti-k3-intr/main2mcu-inputs`
- `/ti-k3-intr/gic500-identity`
- `/ti-k3-intr/gic500-msg-spi`
- `/ti-k3-intr/rm-ranges`
- `/ti-k3-intr/irq-set-release`
- `/ti-k3-intr/irq-naks`
- `/ti-k3-intr/irq-set-wave1`
- `/ti-k3-intr/inta-cfg`
- `/ti-k3-intr/inta-others`
- `/ti-k3-intr/inta-unmapped`
- `/ti-k3-intr/cpsw-to-router`
- `/ti-k3-intr/mailbox-to-gic`
- `/ti-k3-intr/inta-levi`
- `/ti-k3-intr/timesync-cpts-push`
- `/ti-k3-intr/unrouted-logged`
- `/ti-k3-intr/gtc-push-cpts`
- `/ti-k3-intr/gtc-push-hold`
- `/ti-k3-intr/gtc-push-tisci`
- `/ti-k3-intr/reset`

