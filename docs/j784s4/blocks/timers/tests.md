<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: timers

8 test files, 111 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## dmtimer-indep-test

Source: `tests/qtest/indep/dmtimer-indep-test.c`

Covers: Independent DMTimer tests for the J784S4, machine j784s4-evm.

Cases (40):

- `dmtimer-indep/map_tidr`
- `dmtimer-indep/reset_values`
- `dmtimer-indep/tidr_ro`
- `dmtimer-indep/tiocp_cfg_rw`
- `dmtimer-indep/softreset`
- `dmtimer-indep/tsicr_sft`
- `dmtimer-indep/tsicr_rw`
- `dmtimer-indep/irq_raw_w1s`
- `dmtimer-indep/irq_enabled_status`
- `dmtimer-indep/irq_status_w1c`
- `dmtimer-indep/irq_enable_set_clr`
- `dmtimer-indep/irq_lines_all`
- `dmtimer-indep/irq_eoi_rw`
- `dmtimer-indep/irqwakeen_rw`
- `dmtimer-indep/tclr_rw`
- `dmtimer-indep/data_regs_rw`
- `dmtimer-indep/tcar_ro`
- `dmtimer-indep/twps`
- `dmtimer-indep/ttgr_reload`
- `dmtimer-indep/count_basic`
- `dmtimer-indep/count_all`
- `dmtimer-indep/overflow_autoreload`
- `dmtimer-indep/oneshot`
- `dmtimer-indep/compare`
- `dmtimer-indep/prescaler_ratio`
- `dmtimer-indep/prescaler_reset`
- `dmtimer-indep/overflow_rate`
- `dmtimer-indep/towr_filter`
- `dmtimer-indep/1ms_tick`
- `dmtimer-indep/1ms_tick_off`
- `dmtimer-indep/tcm_clears_tcar`
- `dmtimer-indep/capture_idle`
- `dmtimer-indep/cascade`
- `dmtimer-indep/no_cascade`
- `dmtimer-indep/ctrl_regs`
- `dmtimer-indep/ctrl_kick`
- `dmtimer-indep/ctrl_proxy`
- `dmtimer-indep/clksel_rate`
- `dmtimer-indep/system_reset`
- `dmtimer-indep/stop_no_overflow`

## j784s4-dmtimer-func-test

Source: `tests/qtest/j784s4-dmtimer-func-test.c`

Covers: The J784S4 DM timers' functions.

Cases (9):

- `/j784s4-dmtimer/func/overflow-timing`
- `/j784s4-dmtimer/func/1ms-tick`
- `/j784s4-dmtimer/func/overflow-filter`
- `/j784s4-dmtimer/func/capture`
- `/j784s4-dmtimer/func/pwm-toggle`
- `/j784s4-dmtimer/func/pwm-trg-stop`
- `/j784s4-dmtimer/func/mcu-out-sel`
- `/j784s4-dmtimer/func/cascade`
- `/j784s4-dmtimer/func/mcu-esm`

## j784s4-dmtimer-gaps-test

Source: `tests/qtest/j784s4-dmtimer-gaps-test.c`

Covers: Two J784S4 DM timer behaviours.

Cases (5):

- `/j784s4-dmtimer-gaps/16bit-halves`
- `/j784s4-dmtimer-gaps/16bit-tcrr-capture`
- `/j784s4-dmtimer-gaps/16bit-tcar-capture`
- `/j784s4-dmtimer-gaps/lpsc-reset`
- `/j784s4-dmtimer-gaps/genf-clock`

## j784s4-dmtimer-regs-test

Source: `tests/qtest/j784s4-dmtimer-regs-test.c`

Covers: The J784S4 DM timers' registers.

Cases (6):

- `/j784s4-dmtimer/regs/reset`
- `/j784s4-dmtimer/regs/access`
- `/j784s4-dmtimer/regs/irq`
- `/j784s4-dmtimer/regs/posted`
- `/j784s4-dmtimer/regs/posted-discard`
- `/j784s4-dmtimer/regs/soft-resets`

## j784s4-rti-dmtimer-doc-behav-test

Source: `tests/qtest/j784s4-rti-dmtimer-doc-behav-test.c`

Cases (17):

- `/j784s4-rti-dmtimer-doc-behav/rti/capture-overwrite`
- `/j784s4-rti-dmtimer-doc-behav/rti/fclk-off-no-violation`
- `/j784s4-rti-dmtimer-doc-behav/rti/rti15-lpsc-mrst`
- `/j784s4-rti-dmtimer-doc-behav/rti/a72-lpsc-rst`
- `/j784s4-rti-dmtimer-doc-behav/rti/dsp-lpsc-rst`
- `/j784s4-rti-dmtimer-doc-behav/rti/r5-lpsc-rst`
- `/j784s4-rti-dmtimer-doc-behav/rti/mcu-lpsc-rst`
- `/j784s4-rti-dmtimer-doc-behav/rti/lpsc-disable-keeps`
- `/j784s4-rti-dmtimer-doc-behav/rti/nmi-handler`
- `/j784s4-rti-dmtimer-doc-behav/rti/config-after-enable`
- `/j784s4-rti-dmtimer-doc-behav/dmtimer/compare-reset-match`
- `/j784s4-rti-dmtimer-doc-behav/dmtimer/pwm-match-needs-ce`
- `/j784s4-rti-dmtimer-doc-behav/dmtimer/capture-interrupt`
- `/j784s4-rti-dmtimer-doc-behav/dmtimer/overflow-interrupt`
- `/j784s4-rti-dmtimer-doc-behav/dmtimer/pwm-scpwm-inverted`
- `/j784s4-rti-dmtimer-doc-behav/dmtimer/pwm-trg2-first-ovf`
- `/j784s4-rti-dmtimer-doc-behav/dmtimer/nonposted-coherent`

## j784s4-timer-behav-test

Source: `tests/qtest/j784s4-timer-behav-test.c`

Covers: TI J784S4 timer modules by behaviour.

Cases (9):

- `/j784s4-timer-behav/rti/dwwd-only-output`
- `/j784s4-timer-behav/rti/intr-pulse`
- `/j784s4-timer-behav/rti/fclk-select`
- `/j784s4-timer-behav/rti/reset-inputs`
- `/j784s4-timer-behav/rti/key-sequence-table`
- `/j784s4-timer-behav/rti/reaction`
- `/j784s4-timer-behav/rti/window-change-timing`
- `/j784s4-timer-behav/rti/warm-reset`
- `/j784s4-timer-behav/dmtimer/pwm-pulse`

## ti-k3-dmtimer-v2-test

Source: `tests/qtest/ti-k3-dmtimer-v2-test.c`

Covers: The TI K3 DM timer, v2 layout, on the j784s4-evm machine.

Cases (8):

- `/ti-k3-dmtimer-v2/reset-values`
- `/ti-k3-dmtimer-v2/count-and-stop`
- `/ti-k3-dmtimer-v2/prescaler`
- `/ti-k3-dmtimer-v2/overflow-oneshot-irq`
- `/ti-k3-dmtimer-v2/masked-status`
- `/ti-k3-dmtimer-v2/auto-reload`
- `/ti-k3-dmtimer-v2/match-irq`
- `/ti-k3-dmtimer-v2/mcu-timer-irq`

## ti-k3-rti-test

Source: `tests/qtest/ti-k3-rti-test.c`

Covers: The TI K3 RTI watchdog on the j784s4-evm machine.

Cases (17):

- `/ti-k3-rti/reset-values`
- `/ti-k3-rti/instances`
- `/ti-k3-rti/counter-regs`
- `/ti-k3-rti/counter-blocks`
- `/ti-k3-rti/compares`
- `/ti-k3-rti/timebase-supervisor`
- `/ti-k3-rti/capture`
- `/ti-k3-rti/r5-vim-lines`
- `/ti-k3-rti/preload-and-service`
- `/ti-k3-rti/expiry-interrupt-reaction`
- `/ti-k3-rti/expiry-resets`
- `/ti-k3-rti/expiry-board`
- `/ti-k3-rti/window-violation`
- `/ti-k3-rti/wrong-key`
- `/ti-k3-rti/no-gic-line`
- `/ti-k3-rti/lpsc-gates-counter`
- `/ti-k3-rti/reset-isolated-warm-reset`

