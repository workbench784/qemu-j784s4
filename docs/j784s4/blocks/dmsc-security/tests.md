<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: dmsc-security

19 test files, 254 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## efuse-indep-test

Source: `tests/qtest/indep/efuse-indep-test.c`

No case with a literal name.

## j784s4-boot-test

Source: `tests/qtest/j784s4-boot-test.c`

Covers: The j784s4-evm firmware boot path.

Cases (16):

- `/j784s4-boot/tispl-load`
- `/j784s4-boot/tispl-raw-0x30`
- `/j784s4-boot/tispl-outside-ram`
- `/j784s4-boot/tispl-console`
- `/j784s4-boot/bootmode`
- `/j784s4-boot/devstat-default`
- `/j784s4-boot/gtc`
- `/j784s4-boot/gtc-enable`
- `/j784s4-boot/gtc-subword`
- `/j784s4-boot/gtc-frames`
- `/j784s4-boot/gtc-reset-off`
- `/j784s4-boot/msmc-cfg`
- `/j784s4-boot/nbss`
- `/j784s4-boot/msmc-null-slave`
- `/j784s4-boot/cc-boot`
- `/j784s4-boot/trng`

## j784s4-bootrom-behav-test

Source: `tests/qtest/j784s4-bootrom-behav-test.c`

Covers: The J784S4 boot ROM's behaviour as software after the ROM sees it, through the j784s4-evm's ROM stand-in.

Cases (29):

- `/j784s4-bootrom/ospi-bist-pins`
- `/j784s4-bootrom/boot-modes`
- `/j784s4-bootrom/config-pins`
- `/j784s4-bootrom/medium`
- `/j784s4-bootrom/medium-ports`
- `/j784s4-bootrom/i2c-boot`
- `/j784s4-bootrom/ospi-protocol`
- `/j784s4-bootrom/uart-boot`
- `/j784s4-bootrom/uart-ping`
- `/j784s4-bootrom/uart-errors`
- `/j784s4-bootrom/image`
- `/j784s4-bootrom/gp-integrity`
- `/j784s4-bootrom/degenerate-key`
- `/j784s4-bootrom/image-integrity`
- `/j784s4-bootrom/boot-image-range`
- `/j784s4-bootrom/boot-info`
- `/j784s4-bootrom/msram`
- `/j784s4-bootrom/core-opts-split`
- `/j784s4-bootrom/dev-boot-split`
- `/j784s4-bootrom/dev-boot-thumb`
- `/j784s4-bootrom/comp-rules`
- `/j784s4-bootrom/comp-order`
- `/j784s4-bootrom/load-overlap`
- `/j784s4-bootrom/both-formats`
- `/j784s4-bootrom/r5-start`
- `/j784s4-bootrom/r5-thumb`
- `/j784s4-bootrom/warm-reset`
- `/j784s4-bootrom/medium-run`
- `/j784s4-bootrom/uart-r5`

## j784s4-dmsc-cores-test

Source: `tests/qtest/j784s4-dmsc-cores-test.c`

Covers: The j784s4-evm DMSC starts and stops an A72 for TF-A.

Cases (13):

- `/j784s4-evm/dmsc/cpu-on-off`
- `/j784s4-evm/dmsc/wfe-status`
- `/j784s4-evm/dmsc/owner`
- `/j784s4-evm/dmsc/r5-status`
- `/j784s4-evm/dmsc/proc-acl`
- `/j784s4-evm/gic/1-of-n`
- `/j784s4-evm/gic/miscstatusr`
- `/j784s4-evm/cc-boot/follows-cores`
- `/j784s4-evm/cc-boot/tisci`
- `/j784s4-evm/cc-boot/rvbar-latch`
- `/j784s4-evm/cc/privid`
- `/j784s4-evm/cc-boot/sheet61`
- `/j784s4-evm/cc-boot/pm-status-reset`

## j784s4-dmsc-psc-test

Source: `tests/qtest/j784s4-dmsc-psc-test.c`

Cases (15):

- `/j784s4-dmsc-psc/set-device-lpsc`
- `/j784s4-dmsc-psc/register-path`
- `/j784s4-dmsc-psc/hosts-exclusive`
- `/j784s4-dmsc-psc/resets`
- `/j784s4-dmsc-psc/clock-state`
- `/j784s4-dmsc-psc/pd1-reset`
- `/j784s4-dmsc-psc/direct-boot-start`
- `/j784s4-dmsc-psc/rti-core-lpsc`
- `/j784s4-dmsc-psc/core-follow`
- `/j784s4-dmsc-psc/boot-hold`
- `/j784s4-dmsc-psc/core-on-during-put`
- `/j784s4-dmsc-psc/a72-register-edge`
- `/j784s4-dmsc-psc/on-put-before-start`
- `/j784s4-dmsc-psc/cpu-off-no-put`
- `/j784s4-dmsc-psc/config-on-before-start`

## j784s4-dmsc-queue-test

Source: `tests/qtest/j784s4-dmsc-queue-test.c`

Covers: The j784s4-evm DMSC queues TISCI requests sent back to back.

Cases (6):

- `/j784s4-evm/dmsc/cpu-off-burst`
- `/j784s4-evm/dmsc/overflow`
- `/j784s4-evm/sec-proxy/read-queue`
- `/j784s4-evm/sec-proxy/read-overflow`
- `/j784s4-evm/dmsc/a72-write-threads`
- `/j784s4-evm/sec-proxy/a72-read-threads`

## j784s4-efuse-test

Source: `tests/qtest/j784s4-efuse-test.c`

Covers: The J784S4 eFuses.

Cases (11):

- `/j784s4-efuse/otp/gp`
- `/j784s4-efuse/otp/ext-otp`
- `/j784s4-efuse/otp/revisions`
- `/j784s4-efuse/otp/dkek`
- `/j784s4-efuse/warm-reset`
- `/j784s4-efuse/rom-bcfg`
- `/j784s4-efuse/defaults`
- `/j784s4-efuse/ctrlmmr`
- `/j784s4-efuse/crc-err`
- `/j784s4-efuse/errors`
- `/j784s4-efuse/file`

## j784s4-sa2ul-test

Source: `tests/qtest/j784s4-sa2ul-test.c`

Covers: The J784S4's security accelerators as registers.

Cases (9):

- `/j784s4-sa2ul/regs/reset`
- `/j784s4-sa2ul/regs/enable`
- `/j784s4-sa2ul/regs/unmodelled`
- `/j784s4-sa2ul/boot/optee-start`
- `/j784s4-sa2ul/linux/probe`
- `/j784s4-sa2ul/trng/independent`
- `/j784s4-sa2ul/ecc`
- `/j784s4-sa2ul/psc-gate`
- `/j784s4-sa2ul/lpsc-reset`

## j784s4-secproxy-cases-test

Source: `tests/qtest/j784s4-secproxy-cases-test.c`

Covers: The J784S4 main secure proxy.

Cases (2):

- `/j784s4-secproxy-cases/two-producers`
- `/j784s4-secproxy-cases/ctl-rewrite-in-flight`

## j784s4-secproxy-regs-test

Source: `tests/qtest/j784s4-secproxy-regs-test.c`

Covers: The J784S4 main secure proxy's register views.

Cases (9):

- `/j784s4-secproxy-regs/virt-mmrs`
- `/j784s4-secproxy-regs/scfg-views`
- `/j784s4-secproxy-regs/rt-views`
- `/j784s4-secproxy-regs/views-firewalled`
- `/j784s4-secproxy-regs/tisci-via-views`
- `/j784s4-secproxy-regs/completion-byte`
- `/j784s4-secproxy-regs/debug-read`
- `/j784s4-secproxy-regs/queue-route`
- `/j784s4-secproxy-regs/queue-route-fw-thread`

## j784s4-secproxy-target-test

Source: `tests/qtest/j784s4-secproxy-target-test.c`

Covers: 64-bit accesses to a thread's data in the J784S4 main secure proxy's target data window.

Cases (1):

- `/j784s4-secproxy-target/completion-64bit`

## j784s4-secproxy-tisci-gaps-test

Source: `tests/qtest/j784s4-secproxy-tisci-gaps-test.c`

Covers: J784S4 secure proxy and TISCI behaviours that had no case.

Cases (3):

- `/j784s4-secproxy-tisci-gaps/error-loses-buffer`
- `/j784s4-secproxy-tisci-gaps/rm-before-boardcfg`
- `/j784s4-secproxy-tisci-gaps/sec-handover`

## j784s4-secure-boot-test

Source: `tests/qtest/j784s4-secure-boot-test.c`

Covers: j784s4-evm secure boot, the DMSC side.

Cases (16):

- `/j784s4-sb/vectors`
- `/j784s4-sb/sys-status`
- `/j784s4-sb/auth/good-hs-fs`
- `/j784s4-sb/auth/good-hs-se`
- `/j784s4-sb/auth/good-hs-se-keyrev2`
- `/j784s4-sb/auth/other-key-hs-fs`
- `/j784s4-sb/auth/replay-cert`
- `/j784s4-sb/rom/good-hs-fs`
- `/j784s4-sb/rom/good-hs-se`
- `/j784s4-sb/rom/good-hs-se-keyrev2`
- `/j784s4-sb/rom/no-inner-cert-auth-strict-off`
- `/j784s4-sb/rom/refused-hang`
- `/j784s4-sb/auth/load0-ram`
- `/j784s4-sb/auth/load1-in-place`
- `/j784s4-sb/auth/mcu-proxy`
- `/j784s4-sb/auth/nak/cert-in-mmio`

## j784s4-tisci-behav-test

Source: `tests/qtest/j784s4-tisci-behav-test.c`

Covers: DMSC/TIFS system firmware behaviours on j784s4-evm that no other qtest asserts.

Cases (4):

- `/j784s4-tisci-behav/clk/board0-input`
- `/j784s4-tisci-behav/proc/armv8-flags`
- `/j784s4-tisci-behav/rm/ring-cfg-reset`
- `/j784s4-tisci-behav/sec/init-fwl-devgrp`

## secproxy-indep-test

Source: `tests/qtest/indep/secproxy-indep-test.c`

Cases (9):

- `/secproxy-indep/free-thread-reset`
- `/secproxy-indep/ctl`
- `/secproxy-indep/evt-dst-thr`
- `/secproxy-indep/status-ro`
- `/secproxy-indep/scfg-hi`
- `/secproxy-indep/no-credit`
- `/secproxy-indep/errors-main`
- `/secproxy-indep/errors-mcu`
- `/secproxy-indep/system-reset`

## ti-dmsc-j784s4-test

Source: `tests/qtest/ti-dmsc-j784s4-test.c`

Covers: The TI DMSC model with the J784S4 SoC data.

Cases (23):

- `/ti-dmsc-j784s4/version`
- `/ti-dmsc-j784s4/lpm`
- `/ti-dmsc-j784s4/version-props`
- `/ti-dmsc-j784s4/override-kinds`
- `/ti-dmsc-j784s4/override-runtime`
- `/ti-dmsc-j784s4/rm-host-rows`
- `/ti-dmsc-j784s4/rm-default-hosts`
- `/ti-dmsc-j784s4/rm-proxy-hosts`
- `/ti-dmsc-j784s4/device-state`
- `/ti-dmsc-j784s4/board-off`
- `/ti-dmsc-j784s4/uart8-clock`
- `/ti-dmsc-j784s4/mux-probe`
- `/ti-dmsc-j784s4/parent-and-rate`
- `/ti-dmsc-j784s4/mux-trm-default`
- `/ti-dmsc-j784s4/naks`
- `/ti-dmsc-j784s4/firewall`
- `/ti-dmsc-j784s4/firewall-owners`
- `/ti-dmsc-j784s4/query-msmc`
- `/ti-dmsc-j784s4/trace-config`
- `/ti-dmsc-j784s4/dm-version`
- `/ti-dmsc-j784s4/reset-clears-responses`
- `/ti-dmsc-j784s4/trm-rates`
- `/ti-dmsc-j784s4/mcu-navss-ranges`

## ti-sa2ul-hash-test

Source: `tests/qtest/ti-sa2ul-hash-test.c`

Covers: The J784S4 main SA2UL's engines, on the j784s4-evm machine.

Cases (5):

- `/ti-sa2ul-hash/sha1`
- `/ti-sa2ul-hash/sha512`
- `/ti-sa2ul-hash/authenc-sha1`
- `/ti-sa2ul-hash/teardown`
- `/ti-sa2ul-hash/teardown-ports-off`

## ti-sa2ul-test

Source: `tests/qtest/ti-sa2ul-test.c`

Covers: The J784S4 main SA2UL's engines, on the j784s4-evm machine.

Cases (12):

- `/ti-sa2ul/aes-cbc-enc`
- `/ti-sa2ul/aes-cbc-dec`
- `/ti-sa2ul/aes-ecb`
- `/ti-sa2ul/sha256`
- `/ti-sa2ul/authenc`
- `/ti-sa2ul/authenc-ti-layout`
- `/ti-sa2ul/des3`
- `/ti-sa2ul/psil-threads`
- `/ti-sa2ul/bad-mci`
- `/ti-sa2ul/isc-hole`
- `/ti-sa2ul/isc-region`
- `/ti-sa2ul/isc-fw`

## tisci-indep-test

Source: `tests/qtest/indep/tisci-indep-test.c`

Cases (71):

- `/tisci-indep/sp/pid-config`
- `/tisci-indep/sp/glb-evt`
- `/tisci-indep/sp/scfg-regs`
- `/tisci-indep/sp/thread-dir-credits`
- `/tisci-indep/sp/sa3-threads`
- `/tisci-indep/sp/thr-reg`
- `/tisci-indep/sp/unused-thread-reset`
- `/tisci-indep/sp/completion-byte`
- `/tisci-indep/sp/completion-byte-access`
- `/tisci-indep/sp/read-completion`
- `/tisci-indep/sp/credits-queue`
- `/tisci-indep/sp/private-word`
- `/tisci-indep/sp/buffer-kept`
- `/tisci-indep/sp/interleave`
- `/tisci-indep/sp/error-read-outbound`
- `/tisci-indep/sp/error-write-inbound`
- `/tisci-indep/sp/error-beyond-message`
- `/tisci-indep/sp/rx-irq`
- `/tisci-indep/hdr/ack-echo`
- `/tisci-indep/hdr/no-aop`
- `/tisci-indep/hdr/unknown-type`
- `/tisci-indep/hdr/wrong-host`
- `/tisci-indep/hdr/secure-header`
- `/tisci-indep/hdr/secure-only`
- `/tisci-indep/hdr/all-hosts`
- `/tisci-indep/core/version`
- `/tisci-indep/core/fw-caps`
- `/tisci-indep/core/dm-version`
- `/tisci-indep/core/query-msmc`
- `/tisci-indep/core/trace-config`
- `/tisci-indep/core/sys-reset`
- `/tisci-indep/core/board-config-bad-magic`
- `/tisci-indep/dev/set-get`
- `/tisci-indep/dev/invalid`
- `/tisci-indep/dev/exclusive`
- `/tisci-indep/dev/resets`
- `/tisci-indep/dev/context-loss`
- `/tisci-indep/dev/get-multiple`
- `/tisci-indep/clk/state`
- `/tisci-indep/clk/invalid`
- `/tisci-indep/clk/index32`
- `/tisci-indep/clk/parents`
- `/tisci-indep/clk/set-parent`
- `/tisci-indep/clk/get-freq`
- `/tisci-indep/clk/get-freq-off`
- `/tisci-indep/clk/query-freq`
- `/tisci-indep/clk/set-freq`
- `/tisci-indep/clk/ssc`
- `/tisci-indep/proc/request-release`
- `/tisci-indep/proc/handover`
- `/tisci-indep/proc/set-config-status`
- `/tisci-indep/proc/get-status`
- `/tisci-indep/proc/config-no-control`
- `/tisci-indep/proc/set-control`
- `/tisci-indep/proc/invalid-id`
- `/tisci-indep/proc/wait-status`
- `/tisci-indep/lpm/prepare-sleep`
- `/tisci-indep/lpm/suspend-initiator`
- `/tisci-indep/lpm/save-addr`
- `/tisci-indep/rm/range-single`
- `/tisci-indep/rm/range-dual`
- `/tisci-indep/rm/range-secondary`
- `/tisci-indep/rm/range-unknown`
- `/tisci-indep/rm/irq-ir-mux`
- `/tisci-indep/rm/irq-refused`
- `/tisci-indep/rm/ring-cfg`
- `/tisci-indep/rm/udmap-tx-owner`
- `/tisci-indep/rm/psil-bad-nav`
- `/tisci-indep/rm/proxy-owner`
- `/tisci-indep/sec/fwl-not-owner`
- `/tisci-indep/sec/soc-uid`

