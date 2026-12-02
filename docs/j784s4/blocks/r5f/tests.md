<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: r5f

6 test files, 132 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## j784s4-r5cores-test

Source: `tests/qtest/j784s4-r5cores-test.c`

Covers: The j784s4-evm R5F cores as CPUs, released over TISCI.

Cases (27):

- `/j784s4-evm/r5/start-memory`
- `/j784s4-evm/r5/lockstep-split-nak`
- `/j784s4-evm/r5/privid`
- `/j784s4-evm/r5/tcm-alias`
- `/j784s4-evm/r5/rat-srcid`
- `/j784s4-evm/r5/tcm-bootstraps`
- `/j784s4-evm/r5/common0`
- `/j784s4-evm/r5/ecc-aggr`
- `/j784s4-evm/r5/periph-port-regs`
- `/j784s4-evm/r5/vbusp-port-gate`
- `/j784s4-evm/r5/start-stop`
- `/j784s4-evm/r5/psc-register-power`
- `/j784s4-evm/r5/bootvec-remap`
- `/j784s4-evm/r5/secmmr-teinit-noclkstop`
- `/j784s4-evm/r5/secmmr-dbg-pmstat`
- `/j784s4-evm/r5/secmmr-dbg-pmstat-mcu`
- `/j784s4-evm/r5/lockstep`
- `/j784s4-evm/r5/lockstep-main`
- `/j784s4-evm/r5/system-reset`
- `/j784s4-evm/r5/timer-vim`
- `/j784s4-evm/r5/vic-port`
- `/j784s4-evm/r5/irq-set-main-r5`
- `/j784s4-evm/r5/irq-set-mcu-r5`
- `/j784s4-evm/r5/periph-vim-raw`
- `/j784s4-evm/r5/cpsw-vim-raw`
- `/j784s4-evm/r5/tisci-main-r5-host`
- `/j784s4-evm/r5/tisci-main-r5-secure`

## j784s4-r5f-doc-behav-test

Source: `tests/qtest/j784s4-r5f-doc-behav-test.c`

Covers: J784S4 R5FSS behaviours of TRM section 6.3.2 that no other case shows, written from TI's text.

Cases (4):

- `/j784s4-r5f-doc-behav/ccm/inactivity-st-err-force`
- `/j784s4-r5f-doc-behav/ccm/selftest-no-compare-error`
- `/j784s4-r5f-doc-behav/ccm/st-err-force-compares`
- `/j784s4-r5f-doc-behav/tcm/lockstep-cpu0-only`

## j784s4-r5f-vim-doc-behav-test

Source: `tests/qtest/j784s4-r5f-vim-doc-behav-test.c`

Covers: J784S4 R5FSS behaviours of TRM section 6.3.2.6 to 6.3.2.12 that no other case shows, written from TI's text.

Cases (9):

- `/j784s4-r5f-vim-doc-behav/vec-ram-map`
- `/j784s4-r5f-vim-doc-behav/ecc-sec`
- `/j784s4-r5f-vim-doc-behav/ecc-ded-fiqvec`
- `/j784s4-r5f-vim-doc-behav/pulse-again`
- `/j784s4-r5f-vim-doc-behav/irqvec-mask`
- `/j784s4-r5f-vim-doc-behav/fiqvec-mask`
- `/j784s4-r5f-vim-doc-behav/fiq-no-mask`
- `/j784s4-r5f-vim-doc-behav/fiq-before-irq`
- `/j784s4-r5f-vim-doc-behav/rat-bypass`

## j784s4-r5fss-t2c-doc-test

Source: `tests/qtest/j784s4-r5fss-t2c-doc-test.c`

Covers: J784S4 R5FSS behaviours of TRM section 6.3.2.2, 6.3.2.7, 6.3.2.8 and 6.3.2.12 that no other case shows, written from TI's text.

Cases (4):

- `/j784s4-r5fss-t2c-doc/tcm-shared`
- `/j784s4-r5fss-t2c-doc/rat-sizes`
- `/j784s4-r5fss-t2c-doc/ecc-event-map`
- `/j784s4-r5fss-t2c-doc/ecc-decrement-race`

## j784s4-r5spl-test

Source: `tests/qtest/j784s4-r5spl-test.c`

Covers: The J784S4 machine's R5 boot path.

Cases (35):

- `/j784s4-r5spl/rom-standin`
- `/j784s4-r5spl/rom-boot-pins`
- `/j784s4-r5spl/rom-bridge-lpscs`
- `/j784s4-r5spl/rom-param-tables`
- `/j784s4-r5spl/boot-pins`
- `/j784s4-r5spl/boot-notification`
- `/j784s4-r5spl/no-notification-without-tiboot3`
- `/j784s4-r5spl/board-config-mcu`
- `/j784s4-r5spl/lpm-save-addr`
- `/j784s4-r5spl/dm-high-priority`
- `/j784s4-r5spl/dm-forward`
- `/j784s4-r5spl/dm-forward-irq`
- `/j784s4-r5spl/response-depth`
- `/j784s4-r5spl/clec`
- `/j784s4-r5spl/ddrss`
- `/j784s4-r5spl/ddrss-fsp-chng`
- `/j784s4-r5spl/ddrss-behaviour`
- `/j784s4-r5spl/rat`
- `/j784s4-r5spl/mcu0-handoff`
- `/j784s4-r5spl/rom-thumb-start`
- `/j784s4-r5spl/rom-reset-reentry`
- `/j784s4-r5spl/kick-strd`
- `/j784s4-r5spl/pll-kick-strd`
- `/j784s4-r5spl/rat-regs`
- `/j784s4-r5spl/rat-exception`
- `/j784s4-r5spl/vim-dedvec`
- `/j784s4-r5spl/ecc-events`
- `/j784s4-r5spl/ecc-b1tcm-enable`
- `/j784s4-r5spl/vim-inttype`
- `/j784s4-r5spl/tcm-region`
- `/j784s4-r5spl/vim`
- `/j784s4-r5spl/ipc-vim`
- `/j784s4-r5spl/a72-lpsc`
- `/j784s4-r5spl/a72-lpsc-secondary`
- `/j784s4-r5spl/a72-lpsc-reset-write`

## r5f-indep-test

Source: `tests/qtest/indep/r5f-indep-test.c`

Cases (53):

- `/r5f-indep/ccm/regs`
- `/r5f-indep/ccm/invalid-key`
- `/r5f-indep/ccm/selftest`
- `/r5f-indep/ccm/error-forcing`
- `/r5f-indep/ccm/selftest-error-forcing`
- `/r5f-indep/ccm/error-forcing-no-selftest`
- `/r5f-indep/ccm/polarity`
- `/r5f-indep/ccm/compare-stat`
- `/r5f-indep/evb/regs`
- `/r5f-indep/evb/esm-set-clear`
- `/r5f-indep/evb/esm-mask`
- `/r5f-indep/ecc-aggr/present`
- `/r5f-indep/ctrl/mcu-r5-clksel`
- `/r5f-indep/sec-mmr/reset`
- `/r5f-indep/vim/private`
- `/r5f-indep/tcm/soc-windows`
- `/r5f-indep/tcm/autoinit`
- `/r5f-indep/tisci/ownership`
- `/r5f-indep/tisci/bad-id`
- `/r5f-indep/tisci/reset-status`
- `/r5f-indep/tisci/config-flags`
- `/r5f-indep/tisci/bootvector`
- `/r5f-indep/tisci/halt`
- `/r5f-indep/tisci/lockstep`
- `/r5f-indep/tisci/wait-status`
- `/r5f-indep/boot/vector`
- `/r5f-indep/boot/atcm`
- `/r5f-indep/boot/btcm-loczrama0`
- `/r5f-indep/tcm/disabled`
- `/r5f-indep/cluster/mpidr-nmfi`
- `/r5f-indep/cluster/lockstep-tcm`
- `/r5f-indep/cluster/lockstep-tcm-nocombine`
- `/r5f-indep/tisci/status-wfi`
- `/r5f-indep/tisci/r5-lpsc-reset`
- `/r5f-indep/vim/reset`
- `/r5f-indep/vim/access`
- `/r5f-indep/vim/status-enable`
- `/r5f-indep/vim/priority`
- `/r5f-indep/vim/irq-vector-nesting`
- `/r5f-indep/vim/fiq-vector-nesting`
- `/r5f-indep/vim/cpu-irq-fiq`
- `/r5f-indep/vim/vic-port`
- `/r5f-indep/vim/vic-port-mask`
- `/r5f-indep/vim/fiq-pulse-again`
- `/r5f-indep/vim/level-source`
- `/r5f-indep/vim/per-core`
- `/r5f-indep/vim/main-clusters`
- `/r5f-indep/rat/regs`
- `/r5f-indep/rat/translate`
- `/r5f-indep/rat/exception-regs`
- `/r5f-indep/rat/boundary-log`
- `/r5f-indep/view/tables`
- `/r5f-indep/view/rat-region4`

