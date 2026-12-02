<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: cpsw

21 test files, 252 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## cpsw-indep-ale-test

Source: `tests/qtest/indep/cpsw-indep-ale-test.c`

Covers: Independent tests for Ethernet, part 3.

Cases (26):

- `/cpsw-indep/9g/ale/entry-types`
- `/cpsw-indep/9g/switch/touch`
- `/cpsw-indep/9g/switch/upd-static`
- `/cpsw-indep/9g/switch/no-sa-update`
- `/cpsw-indep/9g/switch/unknown-vlan`
- `/cpsw-indep/9g/switch/oui`
- `/cpsw-indep/9g/switch/rate-limit`
- `/cpsw-indep/9g/switch/supervisory`
- `/cpsw-indep/9g/switch/vlan-entries`
- `/cpsw-indep/9g/switch/trunk`
- `/cpsw-indep/9g/switch/intervlan`
- `/cpsw-indep/9g/switch/mcast-range`
- `/cpsw-indep/9g/switch/sec-src-mcast`
- `/cpsw-indep/9g/switch/sec-badlen`
- `/cpsw-indep/9g/switch/sec-ip`
- `/cpsw-indep/9g/switch/sec-dual-vlan`
- `/cpsw-indep/9g/ale/policing`
- `/cpsw-indep/9g/ale/classify-fields`
- `/cpsw-indep/9g/switch/dscp`
- `/cpsw-indep/9g/switch/priority-tagged`
- `/cpsw-indep/9g/stats/tx-pri`
- `/cpsw-indep/9g/switch/maconly`
- `/cpsw-indep/9g/switch/mirror-dest-match`
- `/cpsw-indep/9g/mac/rgmii-forced`
- `/cpsw-indep/9g/cpts/rx-annex-de`
- `/cpsw-indep/9g/cpts/hw-push`

## cpsw-indep-host-test

Source: `tests/qtest/indep/cpsw-indep-host-test.c`

Covers: Independent tests for Ethernet, part 3.

Cases (18):

- `/cpsw-indep/host/udma-regs`
- `/cpsw-indep/host/ring-doorbell`
- `/cpsw-indep/host/psil-proxy`
- `/cpsw-indep/host/psil-register-pairing`
- `/cpsw-indep/host/tx-directed`
- `/cpsw-indep/host/tx-switched`
- `/cpsw-indep/host/rx`
- `/cpsw-indep/host/rx-default-flow`
- `/cpsw-indep/host/rx-threadmap`
- `/cpsw-indep/host/rx-csum`
- `/cpsw-indep/host/tx-csum`
- `/cpsw-indep/host/rx-crc`
- `/cpsw-indep/host/rx-classifier-flow`
- `/cpsw-indep/host/egress-op-swap`
- `/cpsw-indep/host/maconly`
- `/cpsw-indep/host/cpts-host-event`
- `/cpsw-indep/host/cpts-tx-event`
- `/cpsw-indep/host/psilss-link`

## cpsw-indep-switch-test

Source: `tests/qtest/indep/cpsw-indep-switch-test.c`

Covers: Independent Ethernet tests, part 2.

Cases (28):

- `/cpsw-indep/9g/ale/table`
- `/cpsw-indep/mcu/ale/table`
- `/cpsw-indep/cpsw1/ale/table`
- `/cpsw-indep/9g/switch/flood-learn`
- `/cpsw-indep/9g/switch/known-unicast-move`
- `/cpsw-indep/9g/switch/port-states`
- `/cpsw-indep/9g/switch/block-secure`
- `/cpsw-indep/9g/switch/da-eq-sa`
- `/cpsw-indep/9g/switch/bcast-mcast`
- `/cpsw-indep/9g/switch/ale-disabled`
- `/cpsw-indep/9g/switch/ale-bypass`
- `/cpsw-indep/9g/switch/auth-mode`
- `/cpsw-indep/9g/switch/no-learn`
- `/cpsw-indep/9g/ale/age-out-now`
- `/cpsw-indep/9g/ale/auto-age`
- `/cpsw-indep/9g/switch/vlan-aware`
- `/cpsw-indep/9g/switch/vlan-ingress`
- `/cpsw-indep/9g/stats/counting`
- `/cpsw-indep/9g/switch/rx-maxlen`
- `/cpsw-indep/9g/switch/cmd-idle-soft-idle`
- `/cpsw-indep/9g/cpts/rx-event`
- `/cpsw-indep/9g/switch/mirror-source`
- `/cpsw-indep/9g/switch/oam-loopback`
- `/cpsw-indep/9g/ale/policer-hit`
- `/cpsw-indep/9g/ale/threadmap`
- `/cpsw-indep/9g/ale/stat-diag`
- `/cpsw-indep/mcu/stats/rx`
- `/cpsw-indep/cpsw1/stats/rx`

## cpsw-indep-test

Source: `tests/qtest/indep/cpsw-indep-test.c`

Covers: Independent tests for Ethernet, part 1.

Cases (9):

- `/cpsw-indep/psilss/regs`
- `/cpsw-indep/main-cpts/regs`
- `/cpsw-indep/main-cpts/push`
- `/cpsw-indep/9g/mdio/clause45`
- `/cpsw-indep/mcu/mdio/clause45`
- `/cpsw-indep/9g/cpts/fifo-depth`
- `/cpsw-indep/mcu/cpts/fifo-depth`
- `/cpsw-indep/cpsw1/cpts/fifo-depth`
- `/cpsw-indep/9g/sgmii/an`

## j784s4-cpsw-doc-behav-test

Source: `tests/qtest/j784s4-cpsw-doc-behav-test.c`

Covers: The behaviours TRM section 12.2.1 states in 12.2.1.1-12.2.1.2.6 that had no case.

Cases (28):

- `/j784s4-cpsw-doc-behav/pause-stats`
- `/j784s4-cpsw-doc-behav/pause-while-paused`
- `/j784s4-cpsw-doc-behav/rx-flow-off`
- `/j784s4-cpsw-doc-behav/rx-cmf`
- `/j784s4-cpsw-doc-behav/pause-len`
- `/j784s4-cpsw-doc-behav/host-dscp-v6`
- `/j784s4-cpsw-doc-behav/prio-tag-untag`
- `/j784s4-cpsw-doc-behav/host-uni-flood`
- `/j784s4-cpsw-doc-behav/rate-host-eir`
- `/j784s4-cpsw-doc-behav/oam-loopback`
- `/j784s4-cpsw-doc-behav/fwd-state`
- `/j784s4-cpsw-doc-behav/block-secure`
- `/j784s4-cpsw-doc-behav/oui`
- `/j784s4-cpsw-doc-behav/thread-map`
- `/j784s4-cpsw-doc-behav/ttl`
- `/j784s4-cpsw-doc-behav/est-ts`
- `/j784s4-cpsw-doc-behav/est-host-ts`
- `/j784s4-cpsw-doc-behav/iet-forced`
- `/j784s4-cpsw-doc-behav/directed-untag`
- `/j784s4-cpsw-doc-behav/rx-frag`
- `/j784s4-cpsw-doc-behav/ptp-rx-tags`
- `/j784s4-cpsw-doc-behav/ptp-rx-dest`
- `/j784s4-cpsw-doc-behav/ptp-tx-annex-d`
- `/j784s4-cpsw-doc-behav/ptp-tx-annex-e`
- `/j784s4-cpsw-doc-behav/ptp-tx-annex-f`
- `/j784s4-cpsw-doc-behav/mdio-turnaround`
- `/j784s4-cpsw-doc-behav/tx-purged`
- `/j784s4-cpsw-doc-behav/cpts-pend-reread`

## j784s4-cpsw0-avb-test

Source: `tests/qtest/j784s4-cpsw0-avb-test.c`

Cases (1):

- `/j784s4-cpsw0-avb/host-pcp`

## j784s4-cpsw0-host-test

Source: `tests/qtest/j784s4-cpsw0-host-test.c`

Cases (6):

- `/j784s4-cpsw0-host/rx-status`
- `/j784s4-cpsw0-host/rx-fragment`
- `/j784s4-cpsw0-host/tx-csum-inv`
- `/j784s4-cpsw0-host/pushback`
- `/j784s4-cpsw0-host/oui-super`
- `/j784s4-cpsw0-host/mdio-bitbang`

## j784s4-cpsw0-ptp-test

Source: `tests/qtest/j784s4-cpsw0-ptp-test.c`

Covers: The time sync message detection of the CPSW9G.

Cases (7):

- `/j784s4-cpsw0-ptp/rx-annex-d-tags`
- `/j784s4-cpsw0-ptp/rx-annex-e-tags`
- `/j784s4-cpsw0-ptp/rx-annex-f-ltype2-tags`
- `/j784s4-cpsw0-ptp/host-rx-tstamp`
- `/j784s4-cpsw0-ptp/tx-annex-d`
- `/j784s4-cpsw0-ptp/tx-annex-e`
- `/j784s4-cpsw0-ptp/tx-annex-f-ltype2`

## j784s4-cpsw2g-behav-test

Source: `tests/qtest/j784s4-cpsw2g-behav-test.c`

Covers: The MCU_CPSW0 behaviours of TI's TRM SPRUJ52 section 12.2.1, through its two ports.

Cases (19):

- `/j784s4-cpsw2g/two-port`
- `/j784s4-cpsw2g/stats-rollover`
- `/j784s4-cpsw2g/ale-size`
- `/j784s4-cpsw2g/ale-enable`
- `/j784s4-cpsw2g/bypass`
- `/j784s4-cpsw2g/host-uni-flood`
- `/j784s4-cpsw2g/port-states`
- `/j784s4-cpsw2g/learn`
- `/j784s4-cpsw2g/unicast-entry`
- `/j784s4-cpsw2g/multicast-entry`
- `/j784s4-cpsw2g/oui`
- `/j784s4-cpsw2g/oam-loopback`
- `/j784s4-cpsw2g/idle`
- `/j784s4-cpsw2g/cpts-fifo`
- `/j784s4-cpsw2g/mdio-state-change`
- `/j784s4-cpsw2g/crc-remove`
- `/j784s4-cpsw2g/cpts-compare64`
- `/j784s4-cpsw2g/host-flow`
- `/j784s4-cpsw2g/size-buckets`

## j784s4-cpsw2g-rows-test

Source: `tests/qtest/j784s4-cpsw2g-rows-test.c`

Cases (1):

- `/j784s4-cpsw2g-rows/write-32bit`

## j784s4-cpsw9g-behav-test

Source: `tests/qtest/j784s4-cpsw9g-behav-test.c`

Covers: CPSW9G behaviours of TI's TRM section 12.2.2 that a TDA4VP88 board's Ethernet uses and that no other case shows.

Cases (8):

- `/j784s4-cpsw9g/cpts-genf`
- `/j784s4-cpsw9g/cpts-sync`
- `/j784s4-cpsw9g/cpts-comp`
- `/j784s4-cpsw9g/main-cpts-comp`
- `/j784s4-cpsw9g/main-cpts-genf`
- `/j784s4-cpsw9g/gtc-push`
- `/j784s4-cpsw9g/link-status`
- `/j784s4-cpsw9g/oui`

## j784s4-trm-12.2.2-cpsw0-test

Source: `tests/qtest/j784s4-trm-12.2.2-cpsw0-test.c`

Cases (5):

- `/j784s4-trm-12.2.2-cpsw0/mcast-overlap`
- `/j784s4-trm-12.2.2-cpsw0/mirror-once`
- `/j784s4-trm-12.2.2-cpsw0/mirror-vlan`
- `/j784s4-trm-12.2.2-cpsw0/trunk-members`
- `/j784s4-trm-12.2.2-cpsw0/tx-mac-off`

## ti-k3-cpsw-host-test

Source: `tests/qtest/ti-k3-cpsw-host-test.c`

Covers: The TI K3 CPSW CPPI host port 0 registers of the CPSW9G and main CPSW1, both on the main NAVSS UDMA.

Cases (1):

- `/ti-k3-cpsw-host/cpsw9g/est-ts-host`

## ti-k3-cpsw-ports-test

Source: `tests/qtest/ti-k3-cpsw-ports-test.c`

Covers: The TI K3 CPSW MAC port registers, every port.

Cases (6):

- `/ti-k3-cpsw-ports/cpsw9g`
- `/ti-k3-cpsw-ports/cpsw9g-iet-verify`
- `/ti-k3-cpsw-ports/main-cpsw1`
- `/ti-k3-cpsw-ports/mcu-cpsw0`
- `/ti-k3-cpsw-ports/main-cpsw1-regs`
- `/ti-k3-cpsw-ports/mcu-cpsw0-regs`

## ti-k3-cpsw-regs-test

Source: `tests/qtest/ti-k3-cpsw-regs-test.c`

Covers: The TI K3 CPSW registers that only keep their value in the model, on every instance.

Cases (3):

- `/ti-k3-cpsw-regs/cpsw2g`
- `/ti-k3-cpsw-regs/cpsw9g`
- `/ti-k3-cpsw-regs/sgmii-resets`

## ti-k3-cpsw-test

Source: `tests/qtest/ti-k3-cpsw-test.c`

Covers: The TI K3 CPSW NUSS and its DP83867 PHY on the j784s4-evm machine.

Cases (35):

- `/ti-k3-cpsw/resets`
- `/ti-k3-cpsw/iet-est`
- `/ti-k3-cpsw/regs-masks`
- `/ti-k3-cpsw/mdio`
- `/ti-k3-cpsw/link`
- `/ti-k3-cpsw/mac`
- `/ti-k3-cpsw/stats`
- `/ti-k3-cpsw/cpts`
- `/ti-k3-cpsw/rx-maxlen`
- `/ti-k3-cpsw/cpsw9g`
- `/ti-k3-cpsw/ale-lld-size`
- `/ti-k3-cpsw/cpsw9g-generic`
- `/ti-k3-cpsw/cpsw9g-t1-phys`
- `/ti-k3-cpsw/t1-board-mdio-scan`
- `/ti-k3-cpsw/t1-board-link-irq`
- `/ti-k3-cpsw/switch`
- `/ti-k3-cpsw/est-gate`
- `/ti-k3-cpsw/tx-queue-order`
- `/ti-k3-cpsw/est-fill`
- `/ti-k3-cpsw/ptp-rx`
- `/ti-k3-cpsw/ptp-rx-tags`
- `/ti-k3-cpsw/estf-cycle`
- `/ti-k3-cpsw/est-ts`
- `/ti-k3-cpsw/est-onebuf`
- `/ti-k3-cpsw/mdio-manual`
- `/ti-k3-cpsw/stat-pend-diag`
- `/ti-k3-cpsw/stub-groups`
- `/ti-k3-cpsw/policer-stats`
- `/ti-k3-cpsw/dscp-classify`
- `/ti-k3-cpsw/sgmii`
- `/ti-k3-cpsw/port-mode`
- `/ti-k3-cpsw/port-mode-bad`
- `/ti-k3-cpsw/hub-loop`
- `/ti-k3-cpsw/no-backend`
- `/ti-k3-cpsw/line-rate`

## ti-k3-cpsw2g-cases-test

Source: `tests/qtest/ti-k3-cpsw2g-cases-test.c`

Covers: Behaviours of TRM section 12.2.1 that had a case on the 9-port switch or on main_cpts only.

Cases (9):

- `/ti-k3-cpsw2g-cases/clocks`
- `/ti-k3-cpsw2g-cases/intervlan`
- `/ti-k3-cpsw2g-cases/classify`
- `/ti-k3-cpsw2g-cases/est-fetch`
- `/ti-k3-cpsw2g-cases/estf`
- `/ti-k3-cpsw2g-cases/cpts-push`
- `/ti-k3-cpsw2g-cases/cpts-sync`
- `/ti-k3-cpsw2g-cases/cpts-genf`
- `/ti-k3-cpsw2g-cases/host-tx-event`

## ti-k3-cpsw2g-host-test

Source: `tests/qtest/ti-k3-cpsw2g-host-test.c`

Covers: The TI K3 CPSW2G host port.

Cases (24):

- `/ti-k3-cpsw2g-host/rx-pri`
- `/ti-k3-cpsw2g-host/tx-pri`
- `/ti-k3-cpsw2g-host/msk-mux`
- `/ti-k3-cpsw2g-host/eee`
- `/ti-k3-cpsw2g-host/rate`
- `/ti-k3-cpsw2g-host/rx-flow`
- `/ti-k3-cpsw2g-host/security`
- `/ti-k3-cpsw2g-host/supervisory`
- `/ti-k3-cpsw2g-host/vlan-entry`
- `/ti-k3-cpsw2g-host/vlan-egress`
- `/ti-k3-cpsw2g-host/csum`
- `/ti-k3-cpsw2g-host/ingress`
- `/ti-k3-cpsw2g-host/lookup`
- `/ti-k3-cpsw2g-host/remap-v6`
- `/ti-k3-cpsw2g-host/p0-fifo-status`
- `/ti-k3-cpsw2g-host/est-ts-domain`
- `/ti-k3-cpsw2g-host/rx-cef-long`
- `/ti-k3-cpsw2g-host/pfc-blocks-total`
- `/ti-k3-cpsw2g-host/pfc-outflows`
- `/ti-k3-cpsw2g-host/pfc-blocks-per-port`
- `/ti-k3-cpsw2g-host/emususp`
- `/ti-k3-cpsw2g-host/rx-rate-limit-err-exempt`
- `/ti-k3-cpsw2g-host/pass-crc`
- `/ti-k3-cpsw2g-host/crc-type`

## ti-k3-cpsw9g-fc-test

Source: `tests/qtest/ti-k3-cpsw9g-fc-test.c`

Covers: The TI K3 CPSW9G MAC sliver behaviours of TRM section 12.2.2.3.6.13, 12.2.2.3.6.15, 12.2.2.3.6.19.8.4, 12.2.2.3.6.12 and 12.2.2.3.6.17, measured on port 1 with host traffic through the main NAVSS UDMA.

Cases (8):

- `/ti-k3-cpsw9g-fc/rx-flow`
- `/ti-k3-cpsw9g-fc/rx-pfc`
- `/ti-k3-cpsw9g-fc/rx-flow-ports`
- `/ti-k3-cpsw9g-fc/eee`
- `/ti-k3-cpsw9g-fc/host-pause`
- `/ti-k3-cpsw9g-fc/ecc-header`
- `/ti-k3-cpsw9g-fc/ecc-protect`
- `/ti-k3-cpsw9g-fc/emususp`

## ti-k3-cpsw9g-pfc-rules-test

Source: `tests/qtest/ti-k3-cpsw9g-pfc-rules-test.c`

Covers: The TI K3 CPSW9G PFC trigger rules of TRM section 12.2.2.3.6.14.

Cases (4):

- `/ti-k3-cpsw9g-pfc/destination`
- `/ti-k3-cpsw9g-pfc/outflows`
- `/ti-k3-cpsw9g-pfc/blocks-per-port`
- `/ti-k3-cpsw9g-pfc/blocks-total`

## ti-k3-cpsw9g-regs-test

Source: `tests/qtest/ti-k3-cpsw9g-regs-test.c`

Covers: The TI K3 CPSW9G per-port registers on every MAC port 1-8 and the host port.

Cases (6):

- `/ti-k3-cpsw9g-regs/resets`
- `/ti-k3-cpsw9g-regs/eee`
- `/ti-k3-cpsw9g-regs/rate`
- `/ti-k3-cpsw9g-regs/emususp`
- `/ti-k3-cpsw9g-regs/sgmii`
- `/ti-k3-cpsw9g-regs/stub-regs`

