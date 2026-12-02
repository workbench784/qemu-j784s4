<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: adc

4 test files, 57 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## adc-indep-test

Source: `tests/qtest/indep/adc-indep-test.c`

Cases (17):

- `/adc-indep/regs/reset`
- `/adc-indep/regs/rw`
- `/adc-indep/irq/regs`
- `/adc-indep/dma/enable`
- `/adc-indep/fsm/idle`
- `/adc-indep/conv/refp`
- `/adc-indep/conv/vmid`
- `/adc-indep/fsm/steps-fifos-tags`
- `/adc-indep/fifo/tag-off`
- `/adc-indep/fsm/averaging`
- `/adc-indep/fifo/continuous-thr-ovfl`
- `/adc-indep/fifo/underflow-recovery`
- `/adc-indep/fifo/disable-resets`
- `/adc-indep/irq/out-of-range`
- `/adc-indep/fsm/hw-step-waits`
- `/adc-indep/dma/port`
- `/adc-indep/power/pd`

## j784s4-adc-behav-test

Source: `tests/qtest/j784s4-adc-behav-test.c`

Covers: J784S4 MCU_ADC0/1 behaviours not asserted elsewhere.

Cases (12):

- `/j784s4-adc-behav/dma-events`
- `/j784s4-adc-behav/doc-hw-event-once`
- `/j784s4-adc-behav/doc-avg-delays`
- `/j784s4-adc-behav/doc-debug-no-start`
- `/j784s4-adc-behav/doc-continuous-restart`
- `/j784s4-adc-behav/doc-stepenable-disabled`
- `/j784s4-adc-behav/doc-diff-any-pair`
- `/j784s4-adc-behav/doc-debug-exit`
- `/j784s4-adc-behav/doc-irqstatus-enabled`
- `/j784s4-adc-behav/doc-range-global`
- `/j784s4-adc-behav/trig-debounce`
- `/j784s4-adc-behav/doc-debug-all-inputs`

## j784s4-adc-inputs-test

Source: `tests/qtest/j784s4-adc-inputs-test.c`

Covers: The J784S4 MCU ADC's board-side inputs.

Cases (5):

- `j784s4-adc-inputs/ain-mv`
- `j784s4-adc-inputs/vref`
- `j784s4-adc-inputs/input-device`
- `j784s4-adc-inputs/ntc`
- `j784s4-adc-inputs/reset`

## ti-k3-adc-test

Source: `tests/qtest/ti-k3-adc-test.c`

Covers: The J784S4 MCU ADC and its PDMA's PSI-L threads, and the main UDMAP as an RM_IRQ_SET event source, on the j784s4-evm machine.

Cases (23):

- `ti-k3-adc/psil-pair`
- `ti-k3-adc/udmap-event`
- `ti-k3-adc/resets`
- `ti-k3-adc/oneshot`
- `ti-k3-adc/timing`
- `ti-k3-adc/average`
- `ti-k3-adc/continuous`
- `ti-k3-adc/hw-trigger`
- `ti-k3-adc/timer-trigger`
- `ti-k3-adc/epwm-soc`
- `ti-k3-adc/preempt`
- `ti-k3-adc/inputs`
- `ti-k3-adc/powerdown`
- `ti-k3-adc/dma-req`
- `ti-k3-adc/dma-capture`
- `ti-k3-adc/fifo-dma`
- `ti-k3-adc/seq-stat`
- `ti-k3-adc/stepenable-latch`
- `ti-k3-adc/gpi-mode`
- `ti-k3-adc/ecc-inject`
- `ti-k3-adc/ecc-row`
- `ti-k3-adc/r5-routes`
- `ti-k3-adc/unimp-log`

