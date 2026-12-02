<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: uart

8 test files, 161 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## j784s4-uart-behav-test

Source: `tests/qtest/j784s4-uart-behav-test.c`

Covers: TI J784S4 UARTs by behaviour.

Cases (21):

- `j784s4-uart-behav/frame-time`
- `j784s4-uart-behav/tx-trigger-fcr-levels`
- `j784s4-uart-behav/disabled-mode-irqs`
- `j784s4-uart-behav/rts-pin`
- `j784s4-uart-behav/rts-halt-delay`
- `j784s4-uart-behav/dtr-pin`
- `j784s4-uart-behav/rs485-guard`
- `j784s4-uart-behav/swflow-tx-off-and-word`
- `j784s4-uart-behav/dma-sequences`
- `j784s4-uart-behav/autobaud-lcr-unused`
- `j784s4-uart-behav/loopback-break`
- `j784s4-uart-behav/break-receiver-off`
- `j784s4-uart-behav/lsr-errors-per-char`
- `j784s4-uart-behav/mode-select-op`
- `j784s4-uart-behav/fcr-divisor-stopped`
- `j784s4-uart-behav/xon-any-flow-char`
- `j784s4-uart-behav/flow-xon2-xoff2`
- `j784s4-uart-behav/polled-mode`
- `j784s4-uart-behav/ecr-sides`
- `j784s4-uart-behav/xoff-no-irq`
- `j784s4-uart-behav/rx-timeout-restart`

## j784s4-uart-doc-behav-test

Source: `tests/qtest/j784s4-uart-doc-behav-test.c`

Covers: TI J784S4 UARTs, behaviours of TRM section 12.1.6.1-12.1.6.3 that no other case shows.

Cases (5):

- `j784s4-uart-doc-behav/xoff-after-char`
- `j784s4-uart-doc-behav/autobaud-irq-after-at`
- `j784s4-uart-doc-behav/autobaud-restart`
- `j784s4-uart-doc-behav/wakeup-cts-dsr`
- `j784s4-uart-doc-behav/timeout-uart-only`

## j784s4-uart-func-test

Source: `tests/qtest/j784s4-uart-func-test.c`

Covers: The J784S4 UARTs' functions beyond the 16550 core.

Cases (24):

- `/j784s4-uart-func/mdr1-disable`
- `/j784s4-uart-func/ecr`
- `/j784s4-uart-func/rx-timeout`
- `/j784s4-uart-func/autobaud`
- `/j784s4-uart-func/seq-flow`
- `/j784s4-uart-func/special-char`
- `/j784s4-uart-func/modem-irq`
- `/j784s4-uart-func/wakeup`
- `/j784s4-uart-func/ier2`
- `/j784s4-uart-func/dma`
- `/j784s4-uart-func/dma-edges`
- `/j784s4-uart-func/dma-hold`
- `/j784s4-uart-func/line`
- `/j784s4-uart-func/rs485`
- `/j784s4-uart-func/ir-stub`
- `/j784s4-uart-func/fcr-tx-trig`
- `/j784s4-uart-func/tx-pacing`
- `/j784s4-uart-func/tx-pacing-off`
- `/j784s4-uart-func/modem-inputs`
- `/j784s4-uart-func/rx-overrun`
- `/j784s4-uart-func/loop-clear`
- `/j784s4-uart-func/loop-late`
- `/j784s4-uart-func/snapshot-tx/loadvm`
- `/j784s4-uart-func/snapshot-tx/migrate-file`

## j784s4-uart-irda-test

Source: `tests/qtest/j784s4-uart-irda-test.c`

Covers: The J784S4 UARTs' IrDA and CIR registers.

Cases (12):

- `/j784s4-uart-irda/sflsr-sfregl`
- `/j784s4-uart-irda/sfregh-txflh`
- `/j784s4-uart-irda/rxfll`
- `/j784s4-uart-irda/rxflh`
- `/j784s4-uart-irda/txfll`
- `/j784s4-uart-irda/resume`
- `/j784s4-uart-irda/mdr2`
- `/j784s4-uart-irda/lsr-irda`
- `/j784s4-uart-irda/lsr-cir`
- `/j784s4-uart-irda/acreg`
- `/j784s4-uart-irda/eblr`
- `/j784s4-uart-irda/line-sts`

## j784s4-uart-regs-test

Source: `tests/qtest/j784s4-uart-regs-test.c`

Covers: The J784S4 UARTs' registers.

Cases (7):

- `/j784s4-uart-regs/reset`
- `/j784s4-uart-regs/access`
- `/j784s4-uart-regs/enhanced-en`
- `/j784s4-uart-regs/softreset`
- `/j784s4-uart-regs/fw-console`
- `/j784s4-uart-regs/board-cts`
- `/j784s4-uart-regs/wer-tx-wakeup`

## j784s4-uart-t4-test

Source: `tests/qtest/j784s4-uart-t4-test.c`

Covers: TI J784S4 UARTs, behaviours of TRM 12.1.6 that no other case shows.

Cases (5):

- `j784s4-uart-t4/dma-disable-from-mode3`
- `j784s4-uart-t4/ir-regs-no-uart-effect`
- `j784s4-uart-t4/mdr1-ir-bits-no-uart-effect`
- `j784s4-uart-t4/cir-no-rhr`
- `j784s4-uart-t4/timeout-restart-on-rhr-read`

## ti-k3-uart-test

Source: `tests/qtest/ti-k3-uart-test.c`

Covers: The J784S4's UARTs.

Cases (14):

- `/ti-k3-uart/conf-b-bank`
- `/ti-k3-uart/ti-regs`
- `/ti-k3-uart/tx-flood`
- `/ti-k3-uart/tx-flood-fifo-off`
- `/ti-k3-uart/thr-irq-iir-read`
- `/ti-k3-uart/rx-trigger`
- `/ti-k3-uart/auto-rts`
- `/ti-k3-uart/auto-cts-tx-trigger`
- `/ti-k3-uart/xoff-received`
- `/ti-k3-uart/xoff-sent`
- `/ti-k3-uart/xoff-sent-pair`
- `/ti-k3-uart/efr2-periodic-timeout`
- `/ti-k3-uart/serial-order-evm`
- `/ti-k3-uart/serial-order-console-uart`

## uart-indep-test

Source: `tests/qtest/indep/uart-indep-test.c`

Covers: Independent tests of the J784S4 UARTs, written from TI's documents only.

Cases (73):

- `uart-indep/serial-instance`
- `uart-indep/reset-values`
- `uart-indep/reserved-upper-bits`
- `uart-indep/mvr`
- `uart-indep/rw-registers`
- `uart-indep/lcr-mdr1-rw`
- `uart-indep/ro-registers`
- `uart-indep/ecr-access`
- `uart-indep/blr-access`
- `uart-indep/ssr-access`
- `uart-indep/isr2-w1c`
- `uart-indep/fcr-mirror`
- `uart-indep/ier-enhanced-gate`
- `uart-indep/mcr-enhanced-gate`
- `uart-indep/softreset`
- `uart-indep/system-reset`
- `uart-indep/mode-divisor-window`
- `uart-indep/mode-b-window`
- `uart-indep/submode-tcr-tlr`
- `uart-indep/mode-independent`
- `uart-indep/mode-blr-uasr`
- `uart-indep/irq-wiring`
- `uart-indep/irq-reset-quiet`
- `uart-indep/loopback-data`
- `uart-indep/loopback-modem-lines`
- `uart-indep/msr-delta-bits`
- `uart-indep/modem-status-irq`
- `uart-indep/cts-irq`
- `uart-indep/auto-cts`
- `uart-indep/thr-irq-nofifo`
- `uart-indep/thr-irq-fifo-trigger`
- `uart-indep/thr-trigger-fcr`
- `uart-indep/thr-trigger-tlr`
- `uart-indep/thr-trigger-granu1`
- `uart-indep/thr-empty-ctl`
- `uart-indep/irq-priority`
- `uart-indep/ier2-txempty-irq`
- `uart-indep/isr2-rx-empty-event`
- `uart-indep/tx-data`
- `uart-indep/tx-data-13x`
- `uart-indep/tx-disabled-mode`
- `uart-indep/rx-data`
- `uart-indep/rx-disabled-mode`
- `uart-indep/rx-fifo-overrun`
- `uart-indep/rx-nofifo-overrun`
- `uart-indep/rx-rhr-overwrite`
- `uart-indep/rx-after-overrun`
- `uart-indep/rx-trigger-fcr`
- `uart-indep/rx-trigger-tlr`
- `uart-indep/rx-trigger-granu1`
- `uart-indep/rhr-irq-nofifo`
- `uart-indep/ier2-rhr-dis`
- `uart-indep/rx-timeout`
- `uart-indep/rx-timeout-custom`
- `uart-indep/rx-timeout-periodic`
- `uart-indep/lsi-irq-overrun`
- `uart-indep/rx-break`
- `uart-indep/rx-fifo-clear`
- `uart-indep/tx-enable`
- `uart-indep/tx-fifo-full-clear`
- `uart-indep/rx-enable`
- `uart-indep/ecr-resets`
- `uart-indep/baud-16x`
- `uart-indep/baud-13x`
- `uart-indep/timeguard`
- `uart-indep/swflow-rx`
- `uart-indep/swflow-xon-any`
- `uart-indep/special-char`
- `uart-indep/swflow-tx`
- `uart-indep/wakeup-ssr`
- `uart-indep/lsr-irda-cir-view`
- `uart-indep/iir-irda-cir-thr`
- `uart-indep/autobaud`

