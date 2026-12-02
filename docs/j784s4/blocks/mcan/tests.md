<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: mcan

14 test files, 147 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## j784s4-mcan-behav-test

Source: `tests/qtest/j784s4-mcan-behav-test.c`

Covers: J784S4 MCAN behaviours that no other MCAN test shows.

Cases (17):

- `/j784s4-mcan-behav/pins`
- `/j784s4-mcan-behav/busoff-recovery`
- `/j784s4-mcan-behav/esi-passive`
- `/j784s4-mcan-behav/ram-limits`
- `/j784s4-mcan-behav/asm-counters`
- `/j784s4-mcan-behav/brs-timing`
- `/j784s4-mcan-behav/init-counters`
- `/j784s4-mcan-behav/cce-idle`
- `/j784s4-mcan-behav/remote-no-answer`
- `/j784s4-mcan-behav/classic-with-fdoe`
- `/j784s4-mcan-behav/asm-no-error-frame`
- `/j784s4-mcan-behav/loopback-rx-off`
- `/j784s4-mcan-behav/timeout-tcp`
- `/j784s4-mcan-behav/fifo-cancel-other`
- `/j784s4-mcan-behav/queue-same-id`
- `/j784s4-mcan-behav/queue-put-index`
- `/j784s4-mcan-behav/rxbuf-exact`

## j784s4-mcan-dma-test

Source: `tests/qtest/j784s4-mcan-dma-test.c`

Covers: The J784S4 MCAN DMA requests.

Cases (5):

- `/j784s4-mcan-dma/fe-ping-pong`
- `/j784s4-mcan-dma/fe-codes`
- `/j784s4-mcan-dma/tx-dma`
- `/j784s4-mcan-dma/pdma-main`
- `/j784s4-mcan-dma/pdma-mcu`

## j784s4-mcan-ecc-test

Source: `tests/qtest/j784s4-mcan-ecc-test.c`

Covers: The J784S4 MCAN message RAM ECC aggregators and of the MCAN interrupt lines to the R5 cores' VIMs.

Cases (6):

- `/j784s4-mcan-ecc/inject`
- `/j784s4-mcan-ecc/vim-main`
- `/j784s4-mcan-ecc/vim-mcu`
- `/j784s4-mcan-ecc/svbus`
- `/j784s4-mcan-ecc/regs`
- `/j784s4-mcan-ecc/esm`

## j784s4-mcan-fdts-test

Source: `tests/qtest/j784s4-mcan-fdts-test.c`

Covers: The J784S4 MCAN.

Cases (2):

- `/j784s4-mcan-fdts/fd-ext`
- `/j784s4-mcan-fdts/fd-internal`

## j784s4-mcan-func-test

Source: `tests/qtest/j784s4-mcan-func-test.c`

Covers: The J784S4 MCAN functions beyond ti-mcan-test.

Cases (27):

- `/j784s4-mcan-func/psr`
- `/j784s4-mcan-func/fd-at-classic`
- `/j784s4-mcan-func/ack-errors`
- `/j784s4-mcan-func/tsw`
- `/j784s4-mcan-func/timeout`
- `/j784s4-mcan-func/txp`
- `/j784s4-mcan-func/tx-event`
- `/j784s4-mcan-func/clock-stop`
- `/j784s4-mcan-func/tdc`
- `/j784s4-mcan-func/rxbuf-ndat`
- `/j784s4-mcan-func/ara-mraf`
- `/j784s4-mcan-func/fifo-cancel`
- `/j784s4-mcan-func/cancel-failed`
- `/j784s4-mcan-func/tx-mraf`
- `/j784s4-mcan-func/act`
- `/j784s4-mcan-func/rwd`
- `/j784s4-mcan-func/fifo-size0`
- `/j784s4-mcan-func/classic-dlc`
- `/j784s4-mcan-func/modes-ack`
- `/j784s4-mcan-func/ext-tsw`
- `/j784s4-mcan-func/tx-dominant`
- `/j784s4-mcan-func/tx-dominant-init`
- `/j784s4-mcan-func/backpressure`
- `/j784s4-mcan-func/rx-hold-off`
- `/j784s4-mcan-func/backpressure-overwrite`
- `/j784s4-mcan-func/backpressure-cases`
- `/j784s4-mcan-func/backpressure-limits`

## j784s4-mcan-mraf-test

Source: `tests/qtest/j784s4-mcan-mraf-test.c`

Covers: J784S4 MCAN behaviour.

Cases (1):

- `/j784s4-mcan-mraf/tx-mraf-asm`

## j784s4-mcan-pwr-test

Source: `tests/qtest/j784s4-mcan-pwr-test.c`

Covers: The J784S4 MCAN power down handshakes.

Cases (5):

- `/j784s4-mcan-pwr/psc-handshake`
- `/j784s4-mcan-pwr/autowakeup`
- `/j784s4-mcan-pwr/wakeup-req`
- `/j784s4-mcan-pwr/dbg-suspend`
- `/j784s4-mcan-pwr/tx-pin-clkstop`

## j784s4-mcan-regs-test

Source: `tests/qtest/j784s4-mcan-regs-test.c`

Covers: The J784S4 MCAN registers.

Cases (2):

- `/j784s4-mcan-regs/reset`
- `/j784s4-mcan-regs/access`

## j784s4-mcan-rxtx-test

Source: `tests/qtest/j784s4-mcan-rxtx-test.c`

Covers: J784S4 MCAN Rx/Tx handling as TI documents it in TRM 12.4.4, TRM section 12.4.4.3.7-12.4.4.3.10, expectations as TI states them.

Cases (4):

- `/j784s4-mcan-rxtx/fifo1`
- `/j784s4-mcan-rxtx/overwrite-ack`
- `/j784s4-mcan-rxtx/element-sizes`
- `/j784s4-mcan-rxtx/tx-element`

## j784s4-mcan-testtx-test

Source: `tests/qtest/j784s4-mcan-testtx-test.c`

Covers: The J784S4 MCAN.

Cases (5):

- `/j784s4/mcan-testtx/recessive`
- `/j784s4/mcan-testtx/recessive-busoff`
- `/j784s4/mcan-testtx/dominant`
- `/j784s4/mcan-testtx/loopback`
- `/j784s4/mcan-testtx/hpm-line`

## j784s4-mcan-todo-test

Source: `tests/qtest/j784s4-mcan-todo-test.c`

Cases (4):

- `/j784s4-mcan-todo/rxbuf-63`
- `/j784s4-mcan-todo/dual-same-id`
- `/j784s4-mcan-todo/txp-other-node`
- `/j784s4-mcan-todo/ram-order`

## j784s4-model-trm-mcan-test

Source: `tests/qtest/j784s4-model-trm-mcan-test.c`

Covers: The J784S4 MCANs' module reset from MAIN PSC0 and of the wakeup request dropping on that reset with the clock stop request still applied.

Cases (3):

- `/j784s4-model-trm-mcan/lpsc-reset`
- `/j784s4-model-trm-mcan/lpsc-reset-shared`
- `/j784s4-model-trm-mcan/wakeup-module-reset`

## mcan-indep-test

Source: `tests/qtest/indep/mcan-indep-test.c`

Covers: Independent tests of the J784S4 MCAN modules.

Cases (52):

- `mcan-indep/map/ids`
- `mcan-indep/map/reset-values`
- `mcan-indep/map/msgram`
- `mcan-indep/regs/readonly`
- `mcan-indep/regs/rw-masks`
- `mcan-indep/regs/reserved`
- `mcan-indep/cccr/init-cce`
- `mcan-indep/cccr/protection`
- `mcan-indep/cccr/mode-bits`
- `mcan-indep/cccr/test-register`
- `mcan-indep/cccr/cce-resets-status`
- `mcan-indep/frame/basic`
- `mcan-indep/frame/ext-remote`
- `mcan-indep/frame/fd`
- `mcan-indep/frame/fd-to-classic`
- `mcan-indep/frame/esi`
- `mcan-indep/filter/std`
- `mcan-indep/filter/ext`
- `mcan-indep/filter/hpm`
- `mcan-indep/filter/hpm-line`
- `mcan-indep/rx/buffers`
- `mcan-indep/rx/fifo-blocking`
- `mcan-indep/rx/fifo-overwrite`
- `mcan-indep/rx/rxesc`
- `mcan-indep/tx/priority`
- `mcan-indep/tx/fifo`
- `mcan-indep/tx/queue`
- `mcan-indep/tx/mixed-fifo`
- `mcan-indep/tx/mixed-queue`
- `mcan-indep/tx/txbar-protection`
- `mcan-indep/tx/cancel`
- `mcan-indep/tx/events`
- `mcan-indep/tx/txesc`
- `mcan-indep/err/ack`
- `mcan-indep/err/dar`
- `mcan-indep/mode/bus-monitoring`
- `mcan-indep/mode/restricted`
- `mcan-indep/mode/loopback`
- `mcan-indep/mode/tx-pin-dominant`
- `mcan-indep/irq/lines`
- `mcan-indep/irq/map`
- `mcan-indep/counter/timestamp`
- `mcan-indep/counter/timeout`
- `mcan-indep/mcanss/ext-timestamp`
- `mcan-indep/mcanss/ext-ts-tsw`
- `mcan-indep/power/clock-stop`
- `mcan-indep/ecc/regs`
- `mcan-indep/ecc/esm`
- `mcan-indep/ecc/inject`
- `mcan-indep/reset/system`
- `mcan-indep/map/independent`
- `mcan-indep/frame/ts-capture-txp`

## ti-mcan-test

Source: `tests/qtest/ti-mcan-test.c`

Covers: The J784S4 MCAN on the j784s4-evm machine.

Cases (14):

- `/ti-mcan/reset`
- `/ti-mcan/init-cce`
- `/ti-mcan/classic`
- `/ti-mcan/fd`
- `/ti-mcan/filters`
- `/ti-mcan/fifo-full`
- `/ti-mcan/cancel`
- `/ti-mcan/loopback`
- `/ti-mcan/ext-ts`
- `/ti-mcan/bus-monitoring`
- `/ti-mcan/bitrate`
- `/ti-mcan/irq-lines`
- `/ti-mcan/router-lines`
- `/ti-mcan/no-ack-retry`

