<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: mmc

12 test files, 114 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## j784s4-emmc-test

Source: `tests/qtest/j784s4-emmc-test.c`

Covers: An eMMC 5.0 configured by -global emmc.<prop> on main_sdhci0 of the j784s4-evm machine.

Cases (4):

- `/j784s4-emmc/cid-ext-csd`
- `/j784s4-emmc/full-size`
- `/j784s4-emmc/cd-test-level`
- `/j784s4-emmc/sleep-awake`

## j784s4-fss-mmcsd-behav-test

Source: `tests/qtest/j784s4-fss-mmcsd-behav-test.c`

Covers: J784S4 flash and SD/eMMC subsystem behaviours.

Cases (15):

- `/j784s4-fss-mmcsd-behav/host-resets`
- `/j784s4-fss-mmcsd-behav/ss-drives-host`
- `/j784s4-fss-mmcsd-behav/preset-enable`
- `/j784s4-fss-mmcsd-behav/calio`
- `/j784s4-fss-mmcsd-behav/dll-lock`
- `/j784s4-fss-mmcsd-behav/bist`
- `/j784s4-fss-mmcsd-behav/cmdidle`
- `/j784s4-fss-mmcsd-behav/emmc-hw-reset`
- `/j784s4-fss-mmcsd-behav/tuning-count`
- `/j784s4-fss-mmcsd-behav/ospi-dll`
- `/j784s4-fss-mmcsd-behav/cq-capabilities`
- `/j784s4-fss-mmcsd-behav/ospi-poll-wp`
- `/j784s4-fss-mmcsd-behav/ospi-mode-xip`
- `/j784s4-fss-mmcsd-behav/ospi-stig-sram`
- `/j784s4-fss-mmcsd-behav/hpb-status-reset`

## j784s4-fss-mmcsd-reset-test

Source: `tests/qtest/j784s4-fss-mmcsd-reset-test.c`

Covers: Register reset tests.

Cases (3):

- `/j784s4-fss-mmcsd-reset/resets`
- `/j784s4-fss-mmcsd-reset/stub-access`
- `/j784s4-fss-mmcsd-reset/special`

## j784s4-memif-close-test

Source: `tests/qtest/j784s4-memif-close-test.c`

Covers: J784S4 MMCSD0/1 registers of TRM section 12.3.6 that the SDHCI model leaves to its register stubs.

Cases (4):

- `/j784s4-memif/mmcsd/uhs2-regs`
- `/j784s4-memif/mmcsd/uhs2-software-reset`
- `/j784s4-memif/mmcsd/uhs2-force-error`
- `/j784s4-memif/mmcsd/ctl-stat-debug`

## j784s4-mmc-behav-test

Source: `tests/qtest/j784s4-mmc-behav-test.c`

Covers: J784S4 MMCSD behaviour.

Cases (20):

- `/j784s4-mmc-behav/cq/data-tasks`
- `/j784s4-mmc-behav/cq/doorbell-zero-bits`
- `/j784s4-mmc-behav/cq/halt-clear`
- `/j784s4-mmc-behav/cq/coalescing`
- `/j784s4-mmc-behav/cq/errors`
- `/j784s4-mmc-behav/card-queue`
- `/j784s4-mmc-behav/adma3`
- `/j784s4-mmc-behav/inject-error`
- `/j784s4-mmc-behav/block-gap-write`
- `/j784s4-mmc-behav/phy-time`
- `/j784s4-mmc-behav/iomux-gating`
- `/j784s4-mmc-behav/module-reset`
- `/j784s4-mmc-behav/emmc/hs400`
- `/j784s4-mmc-behav/emmc/hs400-narrow`
- `/j784s4-mmc-behav/emmc/ddr52`
- `/j784s4-mmc-behav/emmc/switch-errors`
- `/j784s4-mmc-behav/err-sts-rw1c`
- `/j784s4-mmc-behav/swrst-cmd-errors`
- `/j784s4-mmc-behav/bus-power-cycle`
- `/j784s4-mmc-behav/emmc/tuning-resp-errors`

## j784s4-mmcsd-doc-behav-test

Source: `tests/qtest/j784s4-mmcsd-doc-behav-test.c`

Cases (30):

- `/j784s4-mmcsd-doc/bist/modes`
- `/j784s4-mmcsd-doc/bist/hs200`
- `/j784s4-mmcsd-doc/bist/start`
- `/j784s4-mmcsd-doc/bist/rx-tap`
- `/j784s4-mmcsd-doc/bist/dll-lock`
- `/j784s4-mmcsd-doc/bist/host-off`
- `/j784s4-mmcsd-doc/reset/ecc-aggr`
- `/j784s4-mmcsd-doc/emmc/hs-sdr`
- `/j784s4-mmcsd-doc/sd/high-speed`
- `/j784s4-mmcsd-doc/sd/num-wr-blocks`
- `/j784s4-mmcsd-doc/sd/acmd41-window`
- `/j784s4-mmcsd-doc/clock/presets`
- `/j784s4-mmcsd-doc/clock/pll-sdclk`
- `/j784s4-mmcsd-doc/clock/clkgen-sel`
- `/j784s4-mmcsd-doc/cmd/upper-byte`
- `/j784s4-mmcsd-doc/cmd/infinite-abort`
- `/j784s4-mmcsd-doc/xfer/auto-cmd12-response`
- `/j784s4-mmcsd-doc/xfer/sdma-v4`
- `/j784s4-mmcsd-doc/xfer/adma2-v4-64`
- `/j784s4-mmcsd-doc/xfer/adma-length`
- `/j784s4-mmcsd-doc/gap/read`
- `/j784s4-mmcsd-doc/gap/last-block`
- `/j784s4-mmcsd-doc/lines/levels`
- `/j784s4-mmcsd-doc/wakeup/insert-remove`
- `/j784s4-mmcsd-doc/sd/init`
- `/j784s4-mmcsd-doc/sd/bus-width`
- `/j784s4-mmcsd-doc/sd/lock`
- `/j784s4-mmcsd-doc/sd/ccs0`
- `/j784s4-mmcsd-doc/sd/error-next-r1`
- `/j784s4-mmcsd-doc/xfer/sdma-end-on-boundary`

## j784s4-mmcsd-powercycle-test

Source: `tests/qtest/j784s4-mmcsd-powercycle-test.c`

Cases (2):

- `/j784s4-mmcsd-powercycle/sd/power-cycle`
- `/j784s4-mmcsd-powercycle/sd/power-kept`

## j784s4-mmcsd-prog-behav-test

Source: `tests/qtest/j784s4-mmcsd-prog-behav-test.c`

Cases (18):

- `/j784s4-mmcsd-prog/cd/events`
- `/j784s4-mmcsd-prog/xfer/inhibit-dat`
- `/j784s4-mmcsd-prog/cmd/xfer-complete`
- `/j784s4-mmcsd-prog/xfer/single-block`
- `/j784s4-mmcsd-prog/irq/status-not-enable`
- `/j784s4-mmcsd-prog/timeout/dat-read`
- `/j784s4-mmcsd-prog/init/emmc-not-sd`
- `/j784s4-mmcsd-prog/abort/cmd12-in-tran`
- `/j784s4-mmcsd-prog/gap/driver-bits`
- `/j784s4-mmcsd-prog/tuning/block`
- `/j784s4-mmcsd-prog/tuning/limit`
- `/j784s4-mmcsd-prog/cq/device-enable`
- `/j784s4-mmcsd-prog/cmd/response-check`
- `/j784s4-mmcsd-prog/recovery/acmd12-not-exec`
- `/j784s4-mmcsd-prog/irq/latched`
- `/j784s4-mmcsd-prog/recovery/save-errors`
- `/j784s4-mmcsd-prog/cmd/during-data`
- `/j784s4-mmcsd-prog/recovery/adma-abort`

## j784s4-mmcsd-regs-test

Source: `tests/qtest/j784s4-mmcsd-regs-test.c`

Covers: MMCSD0/1 registers the other MMC tests do not measure.

Cases (7):

- `/j784s4-mmcsd-regs/ptr`
- `/j784s4-mmcsd-regs/ecc-reset`
- `/j784s4-mmcsd-regs/ecc-vector`
- `/j784s4-mmcsd-regs/ecc-status-enable-esm`
- `/j784s4-mmcsd-regs/ecc-eoi-pulse`
- `/j784s4-mmcsd-regs/ecc-inject`
- `/j784s4-mmcsd-regs/ecc-aggr`

## j784s4-mmcsd-t2a-behav-test

Source: `tests/qtest/j784s4-mmcsd-t2a-behav-test.c`

Cases (6):

- `/j784s4-mmcsd-t2a/emmc/legacy-sdr`
- `/j784s4-mmcsd-t2a/emmc/hs-sdr-widths`
- `/j784s4-mmcsd-t2a/emmc/ddr-4bit`
- `/j784s4-mmcsd-t2a/emmc/hs200-4bit`
- `/j784s4-mmcsd-t2a/lines/clk-gate`
- `/j784s4-mmcsd-t2a/sd/default-speed-scr`

## j784s4-mmcsd-t4-test

Source: `tests/qtest/j784s4-mmcsd-t4-test.c`

Cases (5):

- `/j784s4-mmcsd-t4/cd/status-enables-off`
- `/j784s4-mmcsd-t4/clock/preset-off`
- `/j784s4-mmcsd-t4/sd/locked-switch`
- `/j784s4-mmcsd-t4/xfer/adma-response-check`
- `/j784s4-mmcsd-t4/recovery/acmd-err-kept`

## mmc-indep-test

Source: `tests/qtest/indep/mmc-indep-test.c`

Covers: Independent tests of the J784S4 MMCSD0 and MMCSD1 modules, written from TI's documents only.

No case with a literal name.

