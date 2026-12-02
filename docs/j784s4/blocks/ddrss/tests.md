<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: ddrss

9 test files, 77 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## ddrss-indep-test

Source: `tests/qtest/indep/ddrss-indep-test.c`

Covers: Independent tests of the four J784S4 DDR subsystems and of their CTRL_MMR0 registers.

Cases (24):

- `/ddrss-indep/ss/reset-values`
- `/ddrss-indep/ctl/reset-values`
- `/ddrss-indep/ids`
- `/ddrss-indep/ss/rw-sweep`
- `/ddrss-indep/ss/v2a-idx`
- `/ddrss-indep/ctl/rw-sweep`
- `/ddrss-indep/ss/irq`
- `/ddrss-indep/ss/address-error`
- `/ddrss-indep/ss/ecc-reduced-size`
- `/ddrss-indep/ss/ecc-rid-table`
- `/ddrss-indep/ss/w1c-counters`
- `/ddrss-indep/ss/perf-counters`
- `/ddrss-indep/ss/misc`
- `/ddrss-indep/ctl/init-flow`
- `/ddrss-indep/ctl/config-readback`
- `/ddrss-indep/ctl/controller-irq`
- `/ddrss-indep/ctl/int-status-lor`
- `/ddrss-indep/ctl/mode-registers`
- `/ddrss-indep/ctl/low-power-cmd`
- `/ddrss-indep/phy/freq-sets`
- `/ddrss-indep/fsp-change`
- `/ddrss-indep/multi-ddr-cfg`
- `/ddrss-indep/ecc-aggr`
- `/ddrss-indep/lpsc-reset`

## j784s4-ddrss-behav-test

Source: `tests/qtest/j784s4-ddrss-behav-test.c`

Covers: Behaviours of the J784S4 DDRSS that TRM section 8.2.3 states and no other DDRSS qtest showed.

Cases (2):

- `/j784s4-ddrss-behav/ecc1b-rearm`
- `/j784s4-ddrss-behav/lp-no-timeout`

## j784s4-ddrss-bist-test

Source: `tests/qtest/j784s4-ddrss-bist-test.c`

Cases (1):

- `/j784s4-ddrss-bist/ctl-bist-go`

## j784s4-ddrss-bridge-test

Source: `tests/qtest/j784s4-ddrss-bridge-test.c`

Covers: The J784S4 DDRSS model's MSMC2DDR bridge.

Cases (16):

- `/j784s4-ddrss-bridge/ecc`
- `/j784s4-ddrss-bridge/opcode`
- `/j784s4-ddrss-bridge/edc`
- `/j784s4-ddrss-bridge/axi-timeout`
- `/j784s4-ddrss-bridge/global-err`
- `/j784s4-ddrss-bridge/multi-ddr`
- `/j784s4-ddrss-bridge/hybrid-sep`
- `/j784s4-ddrss-bridge/perf-sel`
- `/j784s4-ddrss-bridge/v2a-ctl`
- `/j784s4-ddrss-bridge/lpsc`
- `/j784s4-ddrss-bridge/aggr-edc`
- `/j784s4-ddrss-bridge/aggr-status`
- `/j784s4-ddrss-bridge/thresh`
- `/j784s4-ddrss-bridge/pi-dll-lock`
- `/j784s4-ddrss-bridge/aerr-route`
- `/j784s4-ddrss-bridge/lp-no-timeout`

## j784s4-ddrss-dfs-test

Source: `tests/qtest/j784s4-ddrss-dfs-test.c`

Covers: The J784S4 DDRSS model's frequency change work and DQS interval oscillator.

Cases (6):

- `/j784s4-ddrss-dfs/ids`
- `/j784s4-ddrss-dfs/osc-init`
- `/j784s4-ddrss-dfs/osc-request`
- `/j784s4-ddrss-dfs/osc-periodic`
- `/j784s4-ddrss-dfs/dfs-init`
- `/j784s4-ddrss-dfs/dfs-processor`

## j784s4-ddrss-mr-test

Source: `tests/qtest/j784s4-ddrss-mr-test.c`

Covers: The J784S4 DDRSS model's LPDDR4 mode registers.

Cases (8):

- `/j784s4-ddrss-mr/access`
- `/j784s4-ddrss-mr/init`
- `/j784s4-ddrss-mr/init-options`
- `/j784s4-ddrss-mr/fsp-write`
- `/j784s4-ddrss-mr/dfs`
- `/j784s4-ddrss-mr/pi-init`
- `/j784s4-ddrss-mr/pi-init-options`
- `/j784s4-ddrss-mr/temp-check`

## j784s4-ddrss-req-test

Source: `tests/qtest/j784s4-ddrss-req-test.c`

Covers: The J784S4 DDRSS model's requests that end at once.

Cases (11):

- `/j784s4-ddrss-req/ctl-plain`
- `/j784s4-ddrss-req/ecc-scrub`
- `/j784s4-ddrss-req/inhibit`
- `/j784s4-ddrss-req/swlvl-ctl`
- `/j784s4-ddrss-req/swlvl-pi`
- `/j784s4-ddrss-req/pi-bist`
- `/j784s4-ddrss-req/pi-sref`
- `/j784s4-ddrss-req/phy-snap`
- `/j784s4-ddrss-req/fsp-dfs`
- `/j784s4-ddrss-req/bist-ret`
- `/j784s4-ddrss-req/id-regs`

## j784s4-ddrss-train-test

Source: `tests/qtest/j784s4-ddrss-train-test.c`

Covers: The J784S4 DDRSS model's training status.

Cases (7):

- `/j784s4-ddrss-train/obs`
- `/j784s4-ddrss-train/obs-lpddr4`
- `/j784s4-ddrss-train/lvl-ctl`
- `/j784s4-ddrss-train/lvl-pi`
- `/j784s4-ddrss-train/io-cal`
- `/j784s4-ddrss-train/rx-cal`
- `/j784s4-ddrss-train/lvl-before-init`

## j784s4-ddrss0-regcap-test

Source: `tests/qtest/j784s4-ddrss0-regcap-test.c`

Cases (2):

- `j784s4-ddrss0-regcap/reset`
- `j784s4-ddrss0-regcap/access`

