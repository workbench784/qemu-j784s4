<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: clocks-reset-power

30 test files, 366 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## clk-indep-test

Source: `tests/qtest/indep/clk-indep-test.c`

Covers: Independent qtest of the J784S4 model.

Cases (45):

- `/indep/clk/pll/pid-cfg`
- `/indep/clk/pll/kick`
- `/indep/clk/pll/kick-order`
- `/indep/clk/pll/kick-per-instance`
- `/indep/clk/pll/rw-fields`
- `/indep/clk/pll/hsdiv-absent`
- `/indep/clk/pll/lock-enable`
- `/indep/clk/pll/lock-frac`
- `/indep/clk/pll/table-5-55-sequence`
- `/indep/clk/pll/cal-bypass`
- `/indep/clk/pll/cal-integer`
- `/indep/clk/pll/sysfw-defaults-19m2`
- `/indep/clk/pll/sysfw-defaults-25m`
- `/indep/clk/pll/start-locked`
- `/indep/clk/psc/globals`
- `/indep/clk/psc/rail`
- `/indep/clk/psc/mdcfg-pwrdom`
- `/indep/clk/psc/ctl-rw`
- `/indep/clk/psc/md-enable`
- `/indep/clk/psc/md-swrstdisable`
- `/indep/clk/psc/md-disable`
- `/indep/clk/psc/md-syncrst`
- `/indep/clk/psc/md-reserved-next`
- `/indep/clk/psc/pd-states`
- `/indep/clk/psc/local-reset`
- `/indep/clk/psc/start-alwayson`
- `/indep/clk/mmr/p2-reset`
- `/indep/clk/mmr/p2-locked-at-reset`
- `/indep/clk/mmr/p2-unlock`
- `/indep/clk/mmr/p2-relock`
- `/indep/clk/mmr/p2-rw`
- `/indep/clk/mmr/p2-proxy1`
- `/indep/clk/mmr/p2-wrtlock`
- `/indep/clk/mmr/p2-claim`
- `/indep/clk/tisci/num-parents`
- `/indep/clk/tisci/get-parent-is-reg`
- `/indep/clk/tisci/set-parent-writes-reg`
- `/indep/clk/tisci/freq-is-regs`
- `/indep/clk/tisci/freq-follows-pll`
- `/indep/clk/tisci/mux-freq`
- `/indep/clk/tisci/set-freq-regs`
- `/indep/clk/tisci/device-psc`
- `/indep/clk/tisci/device-reads-psc`
- `/indep/clk/tisci/device-resets`
- `/indep/clk/tisci/clock-state`

## ctrl-indep-test

Source: `tests/qtest/indep/ctrl-indep-test.c`

Covers: Independent tests of the J784S4 control modules CTRL_MMR0, MCU_CTRL_MMR0 and WKUP_CTRL_MMR0, written from TI's documents only.

Cases (39):

- `ctrl-indep/lock/at-reset`
- `ctrl-indep/lock/kick-sequence`
- `ctrl-indep/lock/ipc-not-locked`
- `ctrl-indep/lock/lock-err`
- `ctrl-indep/lock/lock-err-ro-proxy1`
- `ctrl-indep/intr/fault-capture`
- `ctrl-indep/intr/regs`
- `ctrl-indep/intr/gic`
- `ctrl-indep/intr/mcu-vim`
- `ctrl-indep/intr/main-vim`
- `ctrl-indep/intr/addr-err`
- `ctrl-indep/proxy/proxy1-write`
- `ctrl-indep/proxy/claim`
- `ctrl-indep/id/mmr-cfg-pid`
- `ctrl-indep/ipc/main`
- `ctrl-indep/ipc/mcu`
- `ctrl-indep/id/jtag`
- `ctrl-indep/id/die-id`
- `ctrl-indep/id/pci-usb`
- `ctrl-indep/boot/devstat-pins`
- `ctrl-indep/boot/devstat-rw`
- `ctrl-indep/boot/bootmode-names`
- `ctrl-indep/reset/sw-mcu-warm`
- `ctrl-indep/reset/sw-main-warm`
- `ctrl-indep/reset/sw-main-por`
- `ctrl-indep/reset/warm-iso-hold`
- `ctrl-indep/reset/por-iso-timeout`
- `ctrl-indep/mac/id`
- `ctrl-indep/mac/write-once`
- `ctrl-indep/pad/lock`
- `ctrl-indep/pm/pmctrl-sys-we`
- `ctrl-indep/pm/fw-ctrl-out`
- `ctrl-indep/pm/wake-magic`
- `ctrl-indep/pm/pok-iso-clr`
- `ctrl-indep/pm/por-stat`
- `ctrl-indep/pm/main-pwr-ctrl`
- `ctrl-indep/pm/pok-ctrl`
- `ctrl-indep/ddr/cfg-load`
- `ctrl-indep/clk/wrtlock`

## j784s4-bolt-psc-test

Source: `tests/qtest/j784s4-bolt-psc-test.c`

Covers: The J784S4 BOLTON_PSC0.

Cases (7):

- `/j784s4-bolt-psc/reset`
- `/j784s4-bolt-psc/access`
- `/j784s4-bolt-psc/transitions`
- `/j784s4-bolt-psc/interrupts`
- `/j784s4-bolt-psc/others`
- `/j784s4-bolt-psc/gblstat`
- `/j784s4-bolt-psc/aon`

## j784s4-clk-efuse-behav-test

Source: `tests/qtest/j784s4-clk-efuse-behav-test.c`

Covers: J784S4 PLL output behaviours and the eFuse-trimmed oscillator registers, as TI describes them.

Cases (6):

- `/j784s4-clk-efuse-behav/pll/postdiv-en`
- `/j784s4-clk-efuse-behav/pll/integer-mode`
- `/j784s4-clk-efuse-behav/pll/intl-bypass`
- `/j784s4-clk-efuse-behav/pll/hsdiv-gate`
- `/j784s4-clk-efuse-behav/efuse/osc-trims`
- `/j784s4-clk-efuse-behav/clk/fixed-sources`

## j784s4-clk-test

Source: `tests/qtest/j784s4-clk-test.c`

Covers: The j784s4-evm timers' and RTIs' clocks follow TISCI and the CTRL_MMR timer and RTI clock selects, and the selects read back a TISCI parent change.

Cases (18):

- `/j784s4-clk/tisci-parent`
- `/j784s4-clk/ctrlmmr-clksel`
- `/j784s4-clk/engine`
- `/j784s4-clk/pll-bypass`
- `/j784s4-clk/clk-reg-stubs`
- `/j784s4-clk/engine-vmstate`
- `/j784s4-clk/usart-clk-div-ld`
- `/j784s4-clk/gtc-tisci`
- `/j784s4-clk/mcu-timer-sysclk4`
- `/j784s4-clk/pllctrl-sysclk`
- `/j784s4-clk/mux-selects`
- `/j784s4-clk/clksel-links`
- `/j784s4-clk/pllctrl-main-reset`
- `/j784s4-clk/hsdiv-links`
- `/j784s4-clk/set-freq-hsdiv`
- `/j784s4-clk/set-freq-pll`
- `/j784s4-clk/board-clock`
- `/j784s4-clk/pll4-xref`

## j784s4-clkloss-test

Source: `tests/qtest/j784s4-clkloss-test.c`

Covers: J784S4 HFOSC0 clock loss, PLL lock loss and the PLLs over a warm reset.

Cases (6):

- `/j784s4-clkloss/switch-enable`
- `/j784s4-clkloss/loss-switched`
- `/j784s4-clkloss/loss-unswitched`
- `/j784s4-clkloss/wkup-esm-event`
- `/j784s4-clkloss/warm-bypass-bits`
- `/j784s4-clkloss/warm-reset`

## j784s4-ctrlmmr-hi-test

Source: `tests/qtest/j784s4-ctrlmmr-hi-test.c`

Cases (3):

- `/j784s4-ctrlmmr-hi/fsp-regs`
- `/j784s4-ctrlmmr-hi/kick-proxies`
- `/j784s4-ctrlmmr-hi/wake-latches`

## j784s4-ctrlmmr-ifctl-test

Source: `tests/qtest/j784s4-ctrlmmr-ifctl-test.c`

Covers: The j784s4-evm's CTRL_MMR interface controls and power/status registers, one test per family.

Cases (6):

- `/j784s4-ctrlmmr-ifctl/eqep-stat`
- `/j784s4-ctrlmmr-ifctl/mcasp-ctrl`
- `/j784s4-ctrlmmr-ifctl/cba-err-stat`
- `/j784s4-ctrlmmr-ifctl/cba-err-segments`
- `/j784s4-ctrlmmr-ifctl/power-status`
- `/j784s4-ctrlmmr-ifctl/stored-controls`

## j784s4-ctrlmmr-left-test

Source: `tests/qtest/j784s4-ctrlmmr-left-test.c`

Covers: J784S4 WKUP_CTRL_MMR0 MAIN_PWR_CTRL / MCU_PWR_CTRL.

Cases (3):

- `/j784s4-ctrlmmr-left/pwr-ctrl-resets`
- `/j784s4-ctrlmmr-left/wake-en`
- `/j784s4-ctrlmmr-left/pwr-en`

## j784s4-ctrlmmr-pads-test

Source: `tests/qtest/j784s4-ctrlmmr-pads-test.c`

Covers: J784S4 CTRL_MMR PADCONFIGn, the wake-up fields of every pad with a GPIO ball, at the register's Proxy0 address and at its Proxy1 copy.

Cases (5):

- `/j784s4-ctrlmmr-pads/wake-edge`
- `/j784s4-ctrlmmr-pads/wake-level`
- `/j784s4-ctrlmmr-pads/global-wuen`
- `/j784s4-ctrlmmr-pads/lock`
- `/j784s4-ctrlmmr-pads/adc-pads`

## j784s4-ctrlmmr-t2a-test

Source: `tests/qtest/j784s4-ctrlmmr-t2a-test.c`

Cases (3):

- `/j784s4-ctrlmmr-t2a/resets`
- `/j784s4-ctrlmmr-t2a/rw-masks`
- `/j784s4-ctrlmmr-t2a/read-only`

## j784s4-ctrlmmr-test

Source: `tests/qtest/j784s4-ctrlmmr-test.c`

Cases (27):

- `/j784s4-ctrlmmr/padconfig`
- `/j784s4-ctrlmmr/timerio-pcie`
- `/j784s4-ctrlmmr/kick-stored`
- `/j784s4-ctrlmmr/kick-enforced`
- `/j784s4-ctrlmmr/kick-auto`
- `/j784s4-ctrlmmr/pins-primary`
- `/j784s4-ctrlmmr/pins-backup`
- `/j784s4-ctrlmmr/pins-config`
- `/j784s4-ctrlmmr/pins-mcu`
- `/j784s4-ctrlmmr/pins-bootmode`
- `/j784s4-ctrlmmr/pins-rw`
- `/j784s4-ctrlmmr/reset-causes`
- `/j784s4-ctrlmmr/reset-pins`
- `/j784s4-ctrlmmr/all-resets`
- `/j784s4-ctrlmmr/stub-groups`
- `/j784s4-ctrlmmr/claims`
- `/j784s4-ctrlmmr/ipc-pairs`
- `/j784s4-ctrlmmr/gldtc`
- `/j784s4-ctrlmmr/mtog`
- `/j784s4-ctrlmmr/ddr-cfg`
- `/j784s4-ctrlmmr/sleep-regs`
- `/j784s4-ctrlmmr/ipc-ppi-pm-keep`
- `/j784s4-ctrlmmr/ipc-targets`
- `/j784s4-ctrlmmr/clec-routing`
- `/j784s4-ctrlmmr/clec-locks-inputs`
- `/j784s4-ctrlmmr/access-err-spi`
- `/j784s4-ctrlmmr/psci-system-reset`

## j784s4-ctrlmmr0-regcap-test

Source: `tests/qtest/j784s4-ctrlmmr0-regcap-test.c`

Cases (2):

- `j784s4-ctrlmmr0-regcap/reset`
- `j784s4-ctrlmmr0-regcap/access`

## j784s4-lpm-test

Source: `tests/qtest/j784s4-lpm-test.c`

Covers: The J784S4's low-power modes on j784s4-evm.

Cases (6):

- `/j784s4-lpm/caps-and-mode`
- `/j784s4-lpm/soc-off`
- `/j784s4-lpm/io-ddr-pad-wake`
- `/j784s4-lpm/io-ddr-gpio-pad-wake`
- `/j784s4-lpm/io-ddr-main-pad-wake`
- `/j784s4-lpm/a72-off-resume`

## j784s4-mainrst-test

Source: `tests/qtest/j784s4-mainrst-test.c`

Covers: The J784S4's MAIN-domain reset.

Cases (13):

- `/j784s4-mainrst/sw-main-por`
- `/j784s4-mainrst/no-boot-line`
- `/j784s4-mainrst/every-device`
- `/j784s4-mainrst/hwspinlock`
- `/j784s4-mainrst/ringacc`
- `/j784s4-mainrst/pdma`
- `/j784s4-mainrst/pdma-mcu-udmap`
- `/j784s4-mainrst/pmic-path`
- `/j784s4-mainrst/pmic-esm-pins-off`
- `/j784s4-mainrst/iso-hold`
- `/j784s4-mainrst/held-machine-reset`
- `/j784s4-mainrst/kernel-halt`
- `/j784s4-mainrst/kernel-restart`

## j784s4-mcu-ctrlmmr0-regcap-test

Source: `tests/qtest/j784s4-mcu-ctrlmmr0-regcap-test.c`

Cases (2):

- `j784s4-mcu-ctrlmmr0-regcap/reset`
- `j784s4-mcu-ctrlmmr0-regcap/access`

## j784s4-offscope-pcr-behav-test

Source: `tests/qtest/j784s4-offscope-pcr-behav-test.c`

Covers: Power, clock and reset of out-of-scope J784S4 blocks through TI's PSC sequence.

Cases (4):

- `/j784s4-offscope-pcr/motor-lpsc-reset`
- `/j784s4-offscope-pcr/dphy-tx-lpsc-reset`
- `/j784s4-offscope-pcr/debug-lpsc`
- `/j784s4-offscope-pcr/psc-emu`

## j784s4-pll-lockloss-test

Source: `tests/qtest/j784s4-pll-lockloss-test.c`

Cases (3):

- `/j784s4-pll-lockloss/ref-loss-fref-relock`
- `/j784s4-pll-lockloss/ref-loss-no-bypass-bit`
- `/j784s4-pll-lockloss/before-lock-fref`

## j784s4-pll-ss-test

Source: `tests/qtest/j784s4-pll-ss-test.c`

Covers: The J784S4 PLLs' spread spectrum modulation.

Cases (3):

- `/j784s4-pll-ss/downspread-every-pll`
- `/j784s4-pll-ss/conditions`
- `/j784s4-pll-ss/sysclk`

## j784s4-pok-test

Source: `tests/qtest/j784s4-pok-test.c`

Covers: The j784s4-evm's POR and POK registers in WKUP_CTRL_MMR0 partition 6.

Cases (22):

- `/j784s4-pok/reset-values`
- `/j784s4-pok/write-masks`
- `/j784s4-pok/por-stat`
- `/j784s4-pok/device-reset`
- `/j784s4-pok/proxy`
- `/j784s4-pok/healthy`
- `/j784s4-pok/vdd-core-uv`
- `/j784s4-pok/vddr-mcu-ov`
- `/j784s4-pok/pingpong-por`
- `/j784s4-pok/disabled`
- `/j784s4-pok/event-reset`
- `/j784s4-pok/core-uv-threshold`
- `/j784s4-pok/core-ov-threshold`
- `/j784s4-pok/1p8-3p3-threshold`
- `/j784s4-pok/por-sa`
- `/j784s4-pok/deglitch`
- `/j784s4-pok/glitch-filtered`
- `/j784s4-pok/event-repeats`
- `/j784s4-pok/pingpong-lines`
- `/j784s4-pok/iso-action`
- `/j784s4-pok/steady-fault`
- `/j784s4-pok/migrate`

## j784s4-power-behav-test

Source: `tests/qtest/j784s4-power-behav-test.c`

Covers: J784S4 power behaviours of TRM section 5.2 and 5.3 not shown elsewhere.

Cases (8):

- `/j784s4-power/pgd-each`
- `/j784s4-power/pgd-enables`
- `/j784s4-power/pgd-drift`
- `/j784s4-power/pgd-thresholds`
- `/j784s4-power/pgd-filter`
- `/j784s4-power/pgd-warm-reset`
- `/j784s4-power/pmic-power-en1`
- `/j784s4-power/vtm-ref2-clk`

## j784s4-power-reset-cpsw-stats-test

Source: `tests/qtest/j784s4-power-reset-cpsw-stats-test.c`

Covers: J784S4 TRM section 5.2 Power, 5.3 Reset behaviours that no other qtest shows.

Cases (4):

- `/j784s4-power-reset-cpsw-stats/pok-threshold-settle`
- `/j784s4-power-reset-cpsw-stats/mcu-warm-reaches-main`
- `/j784s4-power-reset-cpsw-stats/porz-main-plls`
- `/j784s4-power-reset-cpsw-stats/cpsw-size-buckets`

## j784s4-psc-reset-behav-test

Source: `tests/qtest/j784s4-psc-reset-behav-test.c`

Covers: J784S4 power and reset behaviours of TRM section 5.2 and 5.3 not shown elsewhere.

Cases (10):

- `/j784s4-psc-reset/porz-latched`
- `/j784s4-psc-reset/resetz-latched`
- `/j784s4-psc-reset/plls-by-reset`
- `/j784s4-psc-reset/thermal-plls`
- `/j784s4-psc-reset/mcu-resetz-main`
- `/j784s4-psc-reset/psc-main-reset`
- `/j784s4-psc-reset/mcu-porz`
- `/j784s4-psc-reset/resetstat`
- `/j784s4-psc-reset/warm-keeps`
- `/j784s4-psc-reset/gtc-main-warm`

## j784s4-trm-5.3-reset-test

Source: `tests/qtest/j784s4-trm-5.3-reset-test.c`

Covers: J784S4 behaviour cases of TRM section 5.1 Control Module, 5.2 Power, 5.3 Reset that the other tests do not show.

Cases (6):

- `/j784s4-trm-5.3-reset/t101/gtc-sw-mcu-warm`
- `/j784s4-trm-5.3-reset/t101/gtc-mcu-resetz`
- `/j784s4-trm-5.3-reset/t101/gtc-mcu-porz`
- `/j784s4-trm-5.3-reset/t101/serdes-sw-mcu-warm`
- `/j784s4-trm-5.3-reset/t101/serdes-mcu-resetz`
- `/j784s4-trm-5.3-reset/t101/serdes-mcu-porz`

## j784s4-uart-i2c-mcan-clkstop-test

Source: `tests/qtest/j784s4-uart-i2c-mcan-clkstop-test.c`

Covers: The J784S4 clock stop handshake between MAIN PSC0 and the UART and I2C modules of its PD_mcanss LPSCs, and the MCAN's wakeup paths with the request driven by the PSC.

Cases (8):

- `/j784s4-uart-i2c-mcan-clkstop/uart/force-idle`
- `/j784s4-uart-i2c-mcan-clkstop/uart/no-idle`
- `/j784s4-uart-i2c-mcan-clkstop/uart/smart-idle`
- `/j784s4-uart-i2c-mcan-clkstop/i2c/force-idle`
- `/j784s4-uart-i2c-mcan-clkstop/i2c/no-idle`
- `/j784s4-uart-i2c-mcan-clkstop/i2c/smart-idle`
- `/j784s4-uart-i2c-mcan-clkstop/mcan/psc-autowakeup`
- `/j784s4-uart-i2c-mcan-clkstop/mcan/psc-wakeup-req`

## j784s4-vtm-test

Source: `tests/qtest/j784s4-vtm-test.c`

Covers: The J784S4 WKUP_VTM0 on the j784s4-evm machine.

Cases (12):

- `/j784s4-vtm/oppvid-per-opp`
- `/j784s4-vtm/sampling`
- `/j784s4-vtm/efuse`
- `/j784s4-vtm/reset-domains`
- `/j784s4-vtm/lt-and`
- `/j784s4-vtm/maxt`
- `/j784s4-vtm/ecc-inject`
- `/j784s4-vtm/ecc-svbus`
- `/j784s4-vtm/avs-regulator`
- `/j784s4-vtm/r5-routes`
- `/j784s4-vtm/regs`
- `/j784s4-vtm/temperature`

## j784s4-wkup-ctrlmmr0-regcap-test

Source: `tests/qtest/j784s4-wkup-ctrlmmr0-regcap-test.c`

Cases (2):

- `j784s4-wkup-ctrlmmr0-regcap/reset`
- `j784s4-wkup-ctrlmmr0-regcap/access`

## sleep-indep-test

Source: `tests/qtest/indep/sleep-indep-test.c`

Covers: Independent tests, "sleep".

Cases (52):

- `/sleep-indep/fw-caps/lpm-bits`
- `/sleep-indep/tisci/prepare-sleep/modes`
- `/sleep-indep/tisci/enter-sleep/secure-only`
- `/sleep-indep/tisci/enter-sleep/suspends`
- `/sleep-indep/tisci/unsupported-nak`
- `/sleep-indep/tisci/next-mode-and-initiator`
- `/sleep-indep/tisci/boardcfg-lpm-mode`
- `/sleep-indep/tisci/save-addr`
- `/sleep-indep/tisci/encrypt-decrypt`
- `/sleep-indep/tisci/restore-not-resuming`
- `/sleep-indep/ctrl/reset-values`
- `/sleep-indep/ctrl/kick-lock`
- `/sleep-indep/ctrl/pmctrl-io/bits`
- `/sleep-indep/ctrl/pmctrl-io/status`
- `/sleep-indep/ctrl/pmctrl-sys`
- `/sleep-indep/ctrl/deepsleep-ctrl`
- `/sleep-indep/ctrl/magic-word/mcu-gen`
- `/sleep-indep/ctrl/magic-word/hypernet`
- `/sleep-indep/ctrl/padconfig/wkup`
- `/sleep-indep/ctrl/padconfig/main`
- `/sleep-indep/cycle/soc-off`
- `/sleep-indep/cycle/soc-off-again`
- `/sleep-indep/cycle/io-only-plus-ddr`
- `/sleep-indep/wake/pad-while-running`
- `/sleep-indep/wake/reason-scratch`
- `/sleep-indep/pmic/mcu-only`
- `/sleep-indep/pmic/mcu-only-queued`
- `/sleep-indep/pmic/retention-gpio4`
- `/sleep-indep/pmic/enable-int-blocks`
- `/sleep-indep/pmic/standby-i2c0`
- `/sleep-indep/pmic/retention-rtc`
- `/sleep-indep/mcu-only/devstat`
- `/sleep-indep/psci/features`
- `/sleep-indep/psci/cpu-suspend-invalid`
- `/sleep-indep/psci/system-suspend`
- `/sleep-indep/psci/system-suspend-denied`
- `/sleep-indep/psci/cpu-suspend-standby`
- `/sleep-indep/psci/cpu-suspend-standby-secondary`
- `/sleep-indep/psci/cpu-suspend-powerdown`
- `/sleep-indep/tisci/enter-sleep/no-prepare`
- `/sleep-indep/tisci/normal-messages-any-host`
- `/sleep-indep/fw-caps/context-lost-bits`
- `/sleep-indep/cycle/io-only-plus-ddr-resume-messages`
- `/sleep-indep/cycle/soc-off-route-again`
- `/sleep-indep/ctrl/main-vdom-ctrl`
- `/sleep-indep/ctrl/padconfig/table`
- `/sleep-indep/pmic/mcu-only-main-off`
- `/sleep-indep/cycle/soc-off-rtc-alarm`
- `/sleep-indep/pmic/ddr-ret-signal`
- `/sleep-indep/gic/waker-sleep-quiescent`
- `/sleep-indep/probe/pad-pins`
- `/sleep-indep/probe/wake-registers`

## ti-k3-pll-psc-test

Source: `tests/qtest/ti-k3-pll-psc-test.c`

Covers: The TI K3 PLL_CFG and PSC models on the J784S4 machine, the sequences TI U-Boot 11.02.18's clk-k3-pll.c and ti-power-domain.c run.

Cases (9):

- `/ti-k3-pll/unlock-lock-hsdiv`
- `/ti-k3-psc/transition`
- `/ti-k3-psc/domains`
- `/ti-k3-psc/gate-log`
- `/ti-k3-psc/gate-on`
- `/ti-k3-psc/gate-cpsw`
- `/ti-k3-pll/masks`
- `/ti-k3-pllctrl/regs`
- `/j784s4-ctrlmmr/clkctl-regs`

## vtm-indep-test

Source: `tests/qtest/indep/vtm-indep-test.c`

Covers: Independent tests of the J784S4 voltage and thermal manager and of the two analogue converters.

Cases (32):

- `/vtm-indep/vtm/pid-devinfo`
- `/vtm-indep/vtm/vd-map`
- `/vtm-indep/vtm/avs-efuse`
- `/vtm-indep/vtm/vd-rw`
- `/vtm-indep/vtm/sensor-reset`
- `/vtm-indep/vtm/sensor-vd-map`
- `/vtm-indep/vtm/reg-access`
- `/vtm-indep/vtm/one-shot`
- `/vtm-indep/vtm/soc-busy`
- `/vtm-indep/vtm/continuous`
- `/vtm-indep/vtm/sensors-independent`
- `/vtm-indep/vtm/clrz`
- `/vtm-indep/vtm/alert-bits`
- `/vtm-indep/vtm/evt-sel`
- `/vtm-indep/vtm/evt-stat`
- `/vtm-indep/vtm/evt-stat-lt-and`
- `/vtm-indep/vtm/int-regs`
- `/vtm-indep/vtm/int-lines-separate`
- `/vtm-indep/vtm/int-esm`
- `/vtm-indep/vtm/int-gt-th1`
- `/vtm-indep/vtm/int-gt-th2`
- `/vtm-indep/vtm/int-lt-th0`
- `/vtm-indep/vtm/int-lt-th0-retriggers`
- `/vtm-indep/vtm/int-one-shot-none`
- `/vtm-indep/vtm/sample-period`
- `/vtm-indep/vtm/maxt-alert`
- `/vtm-indep/vtm/maxt-hysteresis`
- `/vtm-indep/vtm/maxt-reset`
- `/vtm-indep/vtm/maxt-reset-keeps-por`
- `/vtm-indep/vtm/ecc-aggr`
- `/vtm-indep/vtm/ecc-esm`
- `/vtm-indep/adc/independent`

