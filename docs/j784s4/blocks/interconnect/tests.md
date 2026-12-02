<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: interconnect

35 test files, 211 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## cbass-indep-test

Source: `tests/qtest/indep/cbass-indep-test.c`

Cases (16):

- `/cbass-indep/regs/pid`
- `/cbass-indep/regs/reset`
- `/cbass-indep/regs/dest-id`
- `/cbass-indep/regs/log-ro`
- `/cbass-indep/regs/enable`
- `/cbass-indep/regs/status`
- `/cbass-indep/regs/eoi`
- `/cbass-indep/irq/route`
- `/cbass-indep/null/abort`
- `/cbass-indep/null/capture`
- `/cbass-indep/null/write`
- `/cbass-indep/null/holes`
- `/cbass-indep/null/world-level`
- `/cbass-indep/null/single`
- `/cbass-indep/null/clear`
- `/cbass-indep/null/none`

## firewall-indep-test

Source: `tests/qtest/indep/firewall-indep-test.c`

Cases (23):

- `/firewall-indep/regs/reset`
- `/firewall-indep/regs/boot-config`
- `/firewall-indep/regs/fields`
- `/firewall-indep/regs/lock`
- `/firewall-indep/glb/regs`
- `/firewall-indep/fw/allow`
- `/firewall-indep/fw/write-blocked`
- `/firewall-indep/fw/read-blocked`
- `/firewall-indep/fw/world-level`
- `/firewall-indep/fw/priv-id`
- `/firewall-indep/fw/disabled`
- `/firewall-indep/fw/no-hit`
- `/firewall-indep/fw/foreground`
- `/firewall-indep/log/fields`
- `/firewall-indep/log/disable`
- `/firewall-indep/log/pend`
- `/firewall-indep/cache/c-bit`
- `/firewall-indep/cache/access`
- `/firewall-indep/chfw/regs`
- `/firewall-indep/chfw/check`
- `/firewall-indep/tisci/set-get`
- `/firewall-indep/tisci/44-bit`
- `/firewall-indep/tisci/change-owner`

## j784s4-cbass-ac-qos-ldc-test

Source: `tests/qtest/j784s4-cbass-ac-qos-ldc-test.c`

Covers: CBASS_AC_NONSAFE0's QoS maps of the VPAC LDCs' read master acting on the LDC's reads.

Cases (4):

- `/j784s4-cbass-ac-qos-ldc/translate`
- `/j784s4-cbass-ac-qos-ldc/virtid`
- `/j784s4-cbass-ac-qos-ldc/channel`
- `/j784s4-cbass-ac-qos-ldc/orderid`

## j784s4-cbass-ac-qos-regcap-test

Source: `tests/qtest/j784s4-cbass-ac-qos-regcap-test.c`

Cases (2):

- `j784s4-cbass-ac-qos-regcap/reset`
- `j784s4-cbass-ac-qos-regcap/access`

## j784s4-cbass-err-cacheable-test

Source: `tests/qtest/j784s4-cbass-err-cacheable-test.c`

Cases (1):

- `/j784s4-cbass-err-cacheable/a72`

## j784s4-cbass-hc2-regcap-test

Source: `tests/qtest/j784s4-cbass-hc2-regcap-test.c`

Cases (2):

- `j784s4-cbass-hc2-regcap/reset`
- `j784s4-cbass-hc2-regcap/access`

## j784s4-cbass-hc2-test

Source: `tests/qtest/j784s4-cbass-hc2-test.c`

Cases (7):

- `/j784s4-cbass-hc2/err`
- `/j784s4-cbass-hc2/isc`
- `/j784s4-cbass-hc2/fw2551`
- `/j784s4-cbass-hc2/fw2551-enforce`
- `/j784s4-cbass-hc2/usb0-isc-rd`
- `/j784s4-cbass-hc2/usb0-isc-wr`
- `/j784s4-cbass-hc2/usb0-isc-fw`

## j784s4-cbass-isc-test

Source: `tests/qtest/j784s4-cbass-isc-test.c`

Cases (12):

- `/j784s4-cbass-isc/reset`
- `/j784s4-cbass-isc/qos`
- `/j784s4-cbass-isc/err-hc2`
- `/j784s4-cbass-isc/firewall`
- `/j784s4-cbass-isc/err-ac-ldc0`
- `/j784s4-cbass-isc/err-ac-data-mst`
- `/j784s4-cbass-isc/ac-isc-regs`
- `/j784s4-cbass-isc/ac-qos`
- `/j784s4-cbass-isc/ac-isc-routes`
- `/j784s4-cbass-isc/ac-firewall`
- `/j784s4-cbass-isc/ac-ldc-err`
- `/j784s4-cbass-isc/ac-ldc-firewall`

## j784s4-cbass-mcu-wbfw-test

Source: `tests/qtest/j784s4-cbass-mcu-wbfw-test.c`

Cases (3):

- `/j784s4-cbass-mcu-wbfw/resets`
- `/j784s4-cbass-mcu-wbfw/fields`
- `/j784s4-cbass-mcu-wbfw/lock`

## j784s4-cbass-rc-qos-mmcsd1-test

Source: `tests/qtest/j784s4-cbass-rc-qos-mmcsd1-test.c`

Covers: CBASS_RC0's QoS maps of MMCSD1 acting on its DMA. A card read writes the block to memory through EMMCSDSS_WR_MAP0 and fetches its descriptor through EMMCSDSS_RD_MAP0.

Cases (4):

- `/j784s4-cbass-rc-qos-mmcsd1/translate`
- `/j784s4-cbass-rc-qos-mmcsd1/virtid`
- `/j784s4-cbass-rc-qos-mmcsd1/read`
- `/j784s4-cbass-rc-qos-mmcsd1/orderid`

## j784s4-cbass-stubs-test

Source: `tests/qtest/j784s4-cbass-stubs-test.c`

Covers: The J784S4 CBASS _ERR blocks other than MAIN/MCU/WKUP_CBASS0 and the CBASS QoS registers.

Cases (5):

- `/j784s4-cbass-stubs/err-760`
- `/j784s4-cbass-stubs/err-761`
- `/j784s4-cbass-stubs/err-889`
- `/j784s4-cbass-stubs/err-921`
- `/j784s4-cbass-stubs/qos`

## j784s4-cbass-sub-err-test

Source: `tests/qtest/j784s4-cbass-sub-err-test.c`

Covers: Null errors of holes inside a sub-CBASS, captured in that CBASS's _ERR block, and the interrupt routes of the sub-CBASS _ERR blocks.

Cases (5):

- `/j784s4-cbass-sub-err/capture`
- `/j784s4-cbass-sub-err/held`
- `/j784s4-cbass-sub-err/routes`
- `/j784s4-cbass-sub-err/pulsar1-window`
- `/j784s4-cbass-sub-err/hc2-ac-nonsafe`

## j784s4-cbass-sysic-test

Source: `tests/qtest/j784s4-cbass-sysic-test.c`

Covers: The J784S4 CBASS initiator-side security controls and QoS maps of MCU_CBASS0, WKUP_CBASS0, CBASS_IPPHY_SAFE0, CBASS_RC0, CBASS_DATADEBUG0 and pulsar0_mem_cbass0.

Cases (4):

- `/j784s4-cbass-sysic/isc-resets`
- `/j784s4-cbass-sysic/isc-access`
- `/j784s4-cbass-sysic/qos`
- `/j784s4-cbass-sysic/qos-subword`

## j784s4-cbass-wbfw-main-test

Source: `tests/qtest/j784s4-cbass-wbfw-main-test.c`

Cases (4):

- `/j784s4-cbass-wbfw-main/resets`
- `/j784s4-cbass-wbfw-main/fields`
- `/j784s4-cbass-wbfw-main/lock`
- `/j784s4-cbass-wbfw-main/enforce`

## j784s4-cbass-wbfw-test

Source: `tests/qtest/j784s4-cbass-wbfw-test.c`

Cases (4):

- `/j784s4-cbass-wbfw/resets`
- `/j784s4-cbass-wbfw/fields`
- `/j784s4-cbass-wbfw/lock`
- `/j784s4-cbass-wbfw/enforce`

## j784s4-cc-dmsc-glb-test

Source: `tests/qtest/j784s4-cc-dmsc-glb-test.c`

Cases (2):

- `/j784s4/cc-dmsc-glb/regs`
- `/j784s4/cc-dmsc-glb/dru-mmr-log`

## j784s4-cpts-cbass-fw-test

Source: `tests/qtest/j784s4-cpts-cbass-fw-test.c`

Covers: TRM behaviours of MCU_CPSW0 CPTS and of the R5F-cluster CBASS firewalls and exception loggers on j784s4-evm.

Cases (3):

- `/j784s4-cpts-cbass-fw/cpts/ts-sync`
- `/j784s4-cpts-cbass-fw/fw/pulsar-regions`
- `/j784s4-cpts-cbass-fw/glb/pulsar`

## j784s4-fw-memmap-behav-test

Source: `tests/qtest/j784s4-fw-memmap-behav-test.c`

Covers: J784S4 interconnect firewalls and memory maps, the behaviours of TRM SPRUJ52 chapter 2, 2.4, NAVSS_UDMASS_DMSC_FW, the NAVSS0 MODSS DMSC firewalls and the R5F clusters' CBASS firewalls and loggers, ....

Cases (10):

- `/j784s4-fw-memmap/udmass-channels`
- `/j784s4-fw-memmap/udmass-regions`
- `/j784s4-fw-memmap/modss-fw`
- `/j784s4-fw-memmap/pulsar-fw-resets`
- `/j784s4-fw-memmap/pulsar-fw-rules`
- `/j784s4-fw-memmap/pll-cfg-slots`
- `/j784s4-fw-memmap/src-safeg`
- `/j784s4-fw-memmap/trm-map`
- `/j784s4-fw-memmap/msmc-window`
- `/j784s4-fw-memmap/r5-views`

## j784s4-fwl-rest-test

Source: `tests/qtest/j784s4-fwl-rest-test.c`

Covers: Firewalls of the J784S4 that no other qtest reads.

Cases (12):

- `/j784s4-fwl-rest/view`
- `/j784s4-fwl-rest/resets`
- `/j784s4-fwl-rest/boot`
- `/j784s4-fwl-rest/first-channels`
- `/j784s4-fwl-rest/pids`
- `/j784s4-fwl-rest/msram-2880`
- `/j784s4-fwl-rest/guards`
- `/j784s4-fwl-rest/ring-fifo`
- `/j784s4-fwl-rest/tisci-4128`
- `/j784s4-fwl-rest/tisci-6253`
- `/j784s4-fwl-rest/udmass-resets`
- `/j784s4-fwl-rest/debug`

## j784s4-fwl-test

Source: `tests/qtest/j784s4-fwl-test.c`

Covers: J784S4 firewalls on the j784s4-evm machine.

Cases (17):

- `/j784s4-fwl/boot-config`
- `/j784s4-fwl/block-and-log`
- `/j784s4-fwl/region-rules`
- `/j784s4-fwl/all-disabled`
- `/j784s4-fwl/enforce-off`
- `/j784s4-fwl/glb-pids`
- `/j784s4-fwl/after-boot`
- `/j784s4-fwl/workbook-only`
- `/j784s4-fwl/overlap`
- `/j784s4-fwl/one-slot`
- `/j784s4-fwl/dru-atomic`
- `/j784s4-fwl/dru-chan-regs`
- `/j784s4-fwl/navss-msram`
- `/j784s4-fwl/secproxy-host`
- `/j784s4-fwl/k3conf-host14`
- `/j784s4-fwl/a72-abort`
- `/j784s4-fwl/msmc-fw-fail`

## j784s4-fwl-tisci-test

Source: `tests/qtest/j784s4-fwl-tisci-test.c`

Covers: J784S4 firewalls as a TISCI host sees them, on the j784s4-evm machine.

Cases (4):

- `/j784s4-fwl-tisci/set-locked`
- `/j784s4-fwl-tisci/rm-owned`
- `/j784s4-fwl-tisci/owners`
- `/j784s4-fwl-tisci/isc-window`

## j784s4-interconnect-doc-behav-test

Source: `tests/qtest/j784s4-interconnect-doc-behav-test.c`

Covers: Behaviours of TRM section 3.1 and 3.2.7 that no other case shows.

Cases (2):

- `/j784s4-interconnect-doc-behav/domains`
- `/j784s4-interconnect-doc-behav/stog-flush-not-forwarded`

## j784s4-modss-fwl-test

Source: `tests/qtest/j784s4-modss-fwl-test.c`

Covers: The DMSC-side firewalls of the MCU NAVSS and the main NAVSS ring accelerator's source FIFO and MSRAM firewalls, which no other qtest reads.

Cases (9):

- `/j784s4-modss-fwl/h-words`
- `/j784s4-modss-fwl/view`
- `/j784s4-modss-fwl/resets`
- `/j784s4-modss-fwl/boot`
- `/j784s4-modss-fwl/channels`
- `/j784s4-modss-fwl/chan-end`
- `/j784s4-modss-fwl/regions`
- `/j784s4-modss-fwl/multi-regions`
- `/j784s4-modss-fwl/lock-reset`

## j784s4-modss-fwl2-test

Source: `tests/qtest/j784s4-modss-fwl2-test.c`

Covers: The DMSC-side firewalls of the main NAVSS's MODSS that no other qtest reads, their exception logger NAVSS0_MODSS_DMSC_GLB, the sixteen VIRT_ALIAS copies of the MODSS CFG PID, and the firewalls on the ....

Cases (15):

- `/j784s4-modss-fwl2/view`
- `/j784s4-modss-fwl2/resets`
- `/j784s4-modss-fwl2/boot`
- `/j784s4-modss-fwl2/boot-4736`
- `/j784s4-modss-fwl2/rm-grants`
- `/j784s4-modss-fwl2/channels`
- `/j784s4-modss-fwl2/chan-outside`
- `/j784s4-modss-fwl2/regions`
- `/j784s4-modss-fwl2/addr`
- `/j784s4-modss-fwl2/crossing`
- `/j784s4-modss-fwl2/logger`
- `/j784s4-modss-fwl2/cfg-port`
- `/j784s4-modss-fwl2/lock-reset`
- `/j784s4-modss-fwl2/mcu-inta-channels`
- `/j784s4-modss-fwl2/alias-pids`

## j784s4-modss-isc-test

Source: `tests/qtest/j784s4-modss-isc-test.c`

Cases (4):

- `/j784s4/modss-isc/resets`
- `/j784s4/modss-isc/fields`
- `/j784s4/modss-isc/lock`
- `/j784s4/modss-isc/rewrite`

## j784s4-navss0-modss-qos-test

Source: `tests/qtest/j784s4-navss0-modss-qos-test.c`

Covers: J784S4 NAVSS0_MODSS_CFG_0 behaviours, the QoS half.

Cases (1):

- `/j784s4-navss0-modss-qos/qos-reset`

## j784s4-pulsar1-cbass-test

Source: `tests/qtest/j784s4-pulsar1-cbass-test.c`

Covers: The J784S4 pulsar1 CBASSes.

Cases (3):

- `/j784s4-pulsar1-cbass/regs`
- `/j784s4-pulsar1-cbass/mem-isc`
- `/j784s4-pulsar1-cbass/periph-isc`

## j784s4-r5-qos-test

Source: `tests/qtest/j784s4-r5-qos-test.c`

Covers: The R5F cores' CBASS QoS maps acting on the cores' accesses.

Cases (5):

- `/j784s4-r5-qos/translate`
- `/j784s4-r5-qos/write`
- `/j784s4-r5-qos/pbdg`
- `/j784s4-r5-qos/fault`
- `/j784s4-r5-qos/orderid`

## j784s4-r5fss0-mem-cbass-test

Source: `tests/qtest/j784s4-r5fss0-mem-cbass-test.c`

Covers: Behaviour cases of the J784S4's pulsar0_mem_cbass0.

Cases (3):

- `/j784s4-r5fss0-mem-cbass/err-regs`
- `/j784s4-r5fss0-mem-cbass/isc-pass-sec`
- `/j784s4-r5fss0-mem-cbass/isc-region`

## j784s4-stog-test

Source: `tests/qtest/j784s4-stog-test.c`

Covers: The J784S4's target timeout gaskets.

Cases (10):

- `/j784s4-stog/reset`
- `/j784s4-stog/regs`
- `/j784s4-stog/esm`
- `/j784s4-stog/timeout`
- `/j784s4-stog/flush`
- `/j784s4-stog/cmd-timeout`
- `/j784s4-stog/mcu`
- `/j784s4-stog/timer`
- `/j784s4-stog/mtog`
- `/j784s4-stog/widths`

## j784s4-timeout-gasket-test

Source: `tests/qtest/j784s4-timeout-gasket-test.c`

Covers: Target timeout gasket behaviour cases.

Cases (4):

- `/j784s4-timeout-gasket/a72-idle-completes`
- `/j784s4-timeout-gasket/a72-flush-read-aborts`
- `/j784s4-timeout-gasket/a72-flush-write-aborts`
- `/j784s4-timeout-gasket/a72-timeout-read-aborts`

## j784s4-trm-3.2.1-qos-test

Source: `tests/qtest/j784s4-trm-3.2.1-qos-test.c`

Covers: J784S4 TRM section 3.2.1 behaviour case.

Cases (1):

- `/j784s4-trm-3.2.1-qos/qos-no-infra`

## j784s4-trm-3.2.3-isc-test

Source: `tests/qtest/j784s4-trm-3.2.3-isc-test.c`

Covers: J784S4 TRM section 3.2.3 behaviour cases that no other test shows.

Cases (1):

- `/j784s4-trm-3.2.3-isc/isc-dmsc-only`

## j784s4-vbusp-safeg-test

Source: `tests/qtest/j784s4-vbusp-safeg-test.c`

Covers: VBUSP source safety gasket behaviour cases.

Cases (2):

- `/j784s4-vbusp-safeg/src-safeg-timeout`
- `/j784s4-vbusp-safeg/src-safeg-flush`

## ti-k3-cbass-err-test

Source: `tests/qtest/ti-k3-cbass-err-test.c`

Covers: The J784S4's CBASS null-error registers.

Cases (7):

- `/ti-k3-cbass-err/reset`
- `/ti-k3-cbass-err/capture`
- `/ti-k3-cbass-err/domains`
- `/ti-k3-cbass-err/sdhci-dma`
- `/ti-k3-cbass-err/udmap-dma`
- `/ti-k3-cbass-err/udmap-cba4`
- `/ti-k3-cbass-err/sdhci-adma`

