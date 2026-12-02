<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# SoC-wide tests

31 test files, 165 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## holes-indep-test

Source: `tests/qtest/indep/holes-indep-test.c`

Covers: Independent qtests of unmapped holes.

No case with a literal name.

## j784s4-capture-test

Source: `tests/qtest/j784s4-capture-test.c`

Covers: The J784S4's MMIO capture.

Cases (3):

- `/j784s4-capture/default-set`
- `/j784s4-capture/qmp-bin`
- `/j784s4-capture/alias`

## j784s4-ch1-test

Source: `tests/qtest/j784s4-ch1-test.c`

Covers: The J784S4's module instances.

Cases (3):

- `/j784s4-ch1/instances`
- `/j784s4-ch1/cpus`
- `/j784s4-ch1/navss-counts`

## j784s4-errata-test

Source: `tests/qtest/j784s4-errata-test.c`

Covers: From the J784S4's silicon errata and the K3 drivers' hardware expectations.

Cases (9):

- `/j784s4-errata/uart-i2310`
- `/j784s4-errata/r5-lockstep-config`
- `/j784s4-errata/r5-split-core-order`
- `/j784s4-errata/udma-i2234`
- `/j784s4-errata/udma-i2146`
- `/j784s4-errata/udma-i2320`
- `/j784s4-errata/msmc-i2378`
- `/j784s4-errata/mcan-same-id`
- `/j784s4-errata/mcan-mraf-level`

## j784s4-esm-timer-psil-test

Source: `tests/qtest/j784s4-esm-timer-psil-test.c`

Covers: Single J784S4 cases on the j784s4-evm machine.

Cases (3):

- `/j784s4-esm-timer-psil/esm0-pwm-pmic`
- `/j784s4-esm-timer-psil/timer-main2mcu`
- `/j784s4-esm-timer-psil/psil-pair-cross-navss`

## j784s4-evm-test

Source: `tests/qtest/j784s4-evm-test.c`

Covers: The TI J784S4 EVM machine.

Cases (31):

- `/j784s4-evm/cpus-mpidr`
- `/j784s4-evm/a72-features`
- `/j784s4-evm/gic`
- `/j784s4-evm/uart8-idle`
- `/j784s4-evm/jtagid`
- `/j784s4-evm/padconf-rw`
- `/j784s4-evm/ctrlmmr-enet`
- `/j784s4-evm/sram-rw`
- `/j784s4-evm/sec-mgr-gp`
- `/j784s4-evm/ddr-two-banks`
- `/j784s4-evm/gic-its`
- `/j784s4-evm/gic500-redist-reset`
- `/j784s4-evm/gic-translater-wide-devid`
- `/j784s4-evm/gic500-lpi-track`
- `/j784s4-evm/ddr-layout`
- `/j784s4-evm/ddr-layout-invalid`
- `/j784s4-evm/psram`
- `/j784s4-evm/navss-msram`
- `/j784s4-evm/unimplemented-reads-zero`
- `/j784s4-evm/sec-proxy-direction`
- `/j784s4-evm/sec-proxy/mmrs`
- `/j784s4-evm/sec-proxy/threads`
- `/j784s4-evm/i2c/revnb`
- `/j784s4-evm/tisci-version`
- `/j784s4-evm/tisci-fw-caps`
- `/j784s4-evm/tisci-zero-ack-unimp`
- `/j784s4-evm/sdhci0-host`
- `/j784s4-evm/sdhci0-emmc`
- `/j784s4-evm/sdhci0-emmc-boot-config`
- `/j784s4-evm/sdhci1-host`
- `/j784s4-evm/sdhci1-sd`

## j784s4-fidelity-test

Source: `tests/qtest/j784s4-fidelity-test.c`

Covers: Fidelity qtests for the j784s4-evm models.

Cases (4):

- `/j784s4-fidelity/reent/bcopy-desc-mmio`
- `/j784s4-fidelity/access/ring-fifo-64bit`
- `/j784s4-fidelity/reset/loop`
- `/j784s4-fidelity/long/adma-read`

## j784s4-integ-behav-test

Source: `tests/qtest/j784s4-integ-behav-test.c`

Covers: J784S4 module integration behaviours of TRM section 5.5 that no other test shows.

Cases (5):

- `/j784s4-integ/epwm-sync-chain`
- `/j784s4-integ/epwm-tz-common`
- `/j784s4-integ/ecap-pins`
- `/j784s4-integ/lbist-done-irqs`
- `/j784s4-integ/epwm-soc-adc`

## j784s4-integ55-behav-test

Source: `tests/qtest/j784s4-integ55-behav-test.c`

Covers: J784S4 module integration.

Cases (7):

- `/j784s4-integ/dcc-instances`
- `/j784s4-integ/sync-chain`
- `/j784s4-integ/tz-pins`
- `/j784s4-integ/cpts-lines`
- `/j784s4-integ/lpsc-gate`
- `/j784s4-integ/epwm-ecap-irq`
- `/j784s4-integ/cpsw-irq`

## j784s4-integ55-fix-test

Source: `tests/qtest/j784s4-integ55-fix-test.c`

Cases (4):

- `/j784s4-integ55-fix/lpsc-gate`
- `/j784s4-integ55-fix/module-reset`
- `/j784s4-integ55-fix/pcie-irq`
- `/j784s4-integ55-fix/usb-irq`

## j784s4-intro-behav-test

Source: `tests/qtest/j784s4-intro-behav-test.c`

Covers: TI J784S4 TRM chapter 1 feature lines by behaviour, those modelled that had no case.

Cases (4):

- `/j784s4-intro-behav/device-id`
- `/j784s4-intro-behav/timer`
- `/j784s4-intro-behav/i2c`
- `/j784s4-intro-behav/uart`

## j784s4-memmap-behav-test

Source: `tests/qtest/j784s4-memmap-behav-test.c`

Covers: TRM chapter 2 as the model's catch-all shows it.

Cases (4):

- `/j784s4-memmap-behav/trm-tables`
- `/j784s4-memmap-behav/overlap-external`
- `/j784s4-memmap-behav/holes`
- `/j784s4-memmap-behav/msmc-window`

## j784s4-misc-blocks-behav-test

Source: `tests/qtest/j784s4-misc-blocks-behav-test.c`

Covers: TI J784S4, cases for modelled behaviours of several blocks.

Cases (7):

- `/j784s4-misc-blocks-behav/vpac-ecc-svbus`
- `/j784s4-misc-blocks-behav/vpac-ecc-aggr-status`
- `/j784s4-misc-blocks-behav/a72-debug-monitor`
- `/j784s4-misc-blocks-behav/ospi-cfg-32bit-only`
- `/j784s4-misc-blocks-behav/ospi-indirect-any-master`
- `/j784s4-misc-blocks-behav/uart-modem-mcu-wkup`
- `/j784s4-misc-blocks-behav/ddrss-lp-no-timeout`

## j784s4-misc-doc-behav-test

Source: `tests/qtest/j784s4-misc-doc-behav-test.c`

Covers: J784S4 behaviours of several small blocks that had no case yet.

Cases (5):

- `/j784s4-misc-doc-behav/c71ss/ecc-aggr-ram-ids`
- `/j784s4-misc-doc-behav/c71ss/fw-regions`
- `/j784s4-misc-doc-behav/c71ss/fw-glb-pend`
- `/j784s4-misc-doc-behav/c71ss/fw-glb-pid`
- `/j784s4-misc-doc-behav/spinlock/one-command-at-a-time`

## j784s4-offscope-test

Source: `tests/qtest/j784s4-offscope-test.c`

Covers: The J784S4 out-of-scope alarm.

Cases (4):

- `/j784s4-offscope/psc-quiet`
- `/j784s4-offscope/vision`
- `/j784s4-offscope/pvu`
- `/j784s4-offscope/off`

## j784s4-secproxy-holes-strict-test

Source: `tests/qtest/j784s4-secproxy-holes-strict-test.c`

Covers: TI J784S4, strict re-runs of secure proxy and memory-map hole behaviours from TI's documentation.

Cases (6):

- `/j784s4-secproxy-holes-strict/secproxy/ctl`
- `/j784s4-secproxy-holes-strict/secproxy/evt-dst-thr`
- `/j784s4-secproxy-holes-strict/secproxy/scfg-hi`
- `/j784s4-secproxy-holes-strict/secproxy/errors-main`
- `/j784s4-secproxy-holes-strict/secproxy/errors-mcu`
- `/j784s4-secproxy-holes-strict/holes/gpmc-resets`

## j784s4-single-cases-test

Source: `tests/qtest/j784s4-single-cases-test.c`

Covers: Single cases of TI's documented J784S4 behaviour.

Cases (8):

- `/j784s4-single-cases/dcc-all-instances`
- `/j784s4-single-cases/pvu-chain-first`
- `/j784s4-single-cases/qos-no-infra`
- `/j784s4-single-cases/region-counts`
- `/j784s4-single-cases/cpts-add-val-32bit`
- `/j784s4-single-cases/r5-ecc-every-ram`
- `/j784s4-single-cases/udma-rx-ignore-short`
- `/j784s4-single-cases/udma-rx-ignore-long`

## j784s4-small-regs-test

Source: `tests/qtest/j784s4-small-regs-test.c`

Covers: J784S4 small register gaps.

Cases (6):

- `/j784s4-small-regs/ddpa-req-stat`
- `/j784s4-small-regs/ddpa-psc-stat`
- `/j784s4-small-regs/ddpa-bypass`
- `/j784s4-small-regs/mcu-rom`
- `/j784s4-small-regs/i3c-status`
- `/j784s4-small-regs/pcie-rstcmd`

## j784s4-tda4vp88-test

Source: `tests/qtest/j784s4-tda4vp88-test.c`

Covers: The j784s4-evm's part=.

Cases (11):

- `/j784s4-tda4vp88/identity`
- `/j784s4-tda4vp88/device-feature`
- `/j784s4-tda4vp88/c7x`
- `/j784s4-tda4vp88/ddrss`
- `/j784s4-tda4vp88/codec`
- `/j784s4-tda4vp88/cpus`
- `/j784s4-tda4vp88/gpu-cut`
- `/j784s4-tda4vp88/cpsw-ports`
- `/j784s4-tda4vp88/am69-parts`
- `/j784s4-tda4vp88/default-part`
- `/j784s4-tda4vp88/refused`

## j784s4-trm-1.1.3-proxy-test

Source: `tests/qtest/j784s4-trm-1.1.3-proxy-test.c`

Covers: J784S4 device-overview behaviours that no other case showed at TI's instance count.

Cases (1):

- `/j784s4-trm-1.1.3-proxy/proxy-instances`

## j784s4-trm-1.2-gtc-test

Source: `tests/qtest/j784s4-trm-1.2-gtc-test.c`

Covers: TI J784S4 TRM chapter 1 behaviours that no other case showed in full.

Cases (2):

- `/j784s4-trm-1.2-gtc/gtc-64bit`
- `/j784s4-trm-1.2-gtc/gtc-pushevt`

## j784s4-trm-2.3-hsm-sram-test

Source: `tests/qtest/j784s4-trm-2.3-hsm-sram-test.c`

Covers: Behaviour cases of TRM section 2.3.

Cases (1):

- `/j784s4-trm-2.3-hsm-sram/hsm-sram`

## j784s4-trm-5.5-integration-a-test

Source: `tests/qtest/j784s4-trm-5.5-integration-a-test.c`

Covers: Behaviour cases for TRM section 5.5 module integration, first half.

Cases (2):

- `/j784s4-trm-5.5-integration-a/csi-rx-stream0-only-monitor`
- `/j784s4-trm-5.5-integration-a/elm-line-routes`

## j784s4-trm-5.5-integration-b-test

Source: `tests/qtest/j784s4-trm-5.5-integration-b-test.c`

Cases (1):

- `/j784s4-trm-5.5-integration-b/i3c-module-reset`

## j784s4-trm-stubs-test

Source: `tests/qtest/j784s4-trm-stubs-test.c`

Covers: J784S4 register stubs closed from the TRM readers' gaps.

Cases (5):

- `/j784s4-trm-stubs/i3c`
- `/j784s4-trm-stubs/debug-wrap`
- `/j784s4-trm-stubs/debug-wrap-same-name`
- `/j784s4-trm-stubs/ddpa`
- `/j784s4-trm-stubs/mailbox-partial`

## j784s4-unmodelled-test

Source: `tests/qtest/j784s4-unmodelled-test.c`

Covers: The J784S4's unmodelled map.

Cases (4):

- `/j784s4-unmodelled/log`
- `/j784s4-unmodelled/override`
- `/j784s4-unmodelled/stop`
- `/j784s4-unmodelled/stub-values`

## j784s4-vmstate-test

Source: `tests/qtest/j784s4-vmstate-test.c`

Covers: Device state of the j784s4-evm machine survives a migration.

Cases (13):

- `/j784s4-evm/vmstate/r5-running`
- `/j784s4-evm/vmstate/migrate`
- `/j784s4-evm/vmstate/queue`
- `/j784s4-evm/vmstate/read-queue`
- `/j784s4-evm/vmstate/flow-delegate`
- `/j784s4-evm/vmstate/ale-learn`
- `/j784s4-evm/vmstate/mcan`
- `/j784s4-evm/vmstate/gtc-push`
- `/j784s4-evm/vmstate/main-reset`
- `/j784s4-evm/vmstate/warm-next`
- `/j784s4-evm/vmstate/pmic-wake1`
- `/j784s4-evm/vmstate/warm-next-poweron`
- `/j784s4-evm/vmstate/uart-tx-wake`

## j784s4-wkup-map-test

Source: `tests/qtest/j784s4-wkup-map-test.c`

Covers: The J784S4's WKUP memory map.

Cases (1):

- `/j784s4-wkup-map/regions`

## j784s4-wkup-memmap-test

Source: `tests/qtest/j784s4-wkup-memmap-test.c`

Covers: J784S4 WKUP memory map.

Cases (2):

- `/j784s4-wkup-memmap/wkup-map`
- `/j784s4-wkup-memmap/wkup-hole`

## stubs-indep-test

Source: `tests/qtest/indep/stubs-indep-test.c`

No case with a literal name.

## tda4vp88-indep-test

Source: `tests/qtest/indep/tda4vp88-indep-test.c`

Cases (9):

- `tda4vp88-indep/default/ident/device-id`
- `tda4vp88-indep/vp88/ident/device-id`
- `tda4vp88-indep/vp88/ident/user-id-word`
- `tda4vp88-indep/vp88/feature/a72`
- `tda4vp88-indep/vp88/feature/c71ss3-off`
- `tda4vp88-indep/vp88/feature/ddrss3-off`
- `tda4vp88-indep/vp88/feature/codec1-off`
- `tda4vp88-indep/vp88/feature/serdes2`
- `tda4vp88-indep/vp88/feature/cpsw9g`

