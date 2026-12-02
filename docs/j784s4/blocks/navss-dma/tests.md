<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: navss-dma

35 test files, 415 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## dma-indep-test

Source: `tests/qtest/indep/dma-indep-test.c`

Covers: Independent DMA tests.

Cases (78):

- `/dma-indep/main/ring/events`
- `/dma-indep/main/ring/bus-error`
- `/dma-indep/main/ring/mon-threshold`
- `/dma-indep/main/ring/isc-lock`
- `/dma-indep/main/proxy/error-event`
- `/dma-indep/main/udma/bcopy-tr15-dims`
- `/dma-indep/main/udma/bcopy-two-trs`
- `/dma-indep/main/udma/tr-icnt0`
- `/dma-indep/main/udma/tr-unsupported`
- `/dma-indep/main/udma/tr-pause-on-err`
- `/dma-indep/main/udma/split-rx-trigger`
- `/dma-indep/main/udma/pkt-sg-unlimited`
- `/dma-indep/main/udma/split-tr-type4`
- `/dma-indep/main/udma/tr-error-flush-one`
- `/dma-indep/main/udma/tx-teardown-forced`
- `/dma-indep/main/udma/counters`
- `/dma-indep/main/udma/tr-event`
- `/dma-indep/main/udma/tr-error-event`
- `/dma-indep/main/udma/tr-indirect`
- `/dma-indep/main/udma/tr-reload`
- `/dma-indep/main/udma/tr-swtrig`
- `/dma-indep/main/udma/trig/chain`
- `/dma-indep/main/udma/trig/chain-global1`
- `/dma-indep/main/udma/trig/both`
- `/dma-indep/main/udma/trig/type-icnt1`
- `/dma-indep/main/udma/trig/type-icnt2`
- `/dma-indep/main/udma/trig/type-icnt3`
- `/dma-indep/main/udma/trig/type-all`
- `/dma-indep/main/udma/trig/none`
- `/dma-indep/main/udma/trig/early`
- `/dma-indep/main/udma/trig/counted`
- `/dma-indep/main/udma/trig/cross-tr`
- `/dma-indep/main/udma/trig/inta-mcast`
- `/dma-indep/main/udma/trig/event-size-chain`
- `/dma-indep/main/udma/trig/ftdown`
- `/dma-indep/mcu/udma/trig/chain`
- `/dma-indep/main/udma/trig/main-to-mcu`
- `/dma-indep/main/udma/pkt-host-multibuf`
- `/dma-indep/main/udma/pkt-sop-offset-tags`
- `/dma-indep/main/udma/pkt-mono-tx`
- `/dma-indep/main/udma/pkt-starve-drop`
- `/dma-indep/main/udma/pkt-starve-retry`
- `/dma-indep/main/udma/pkt-truncate`
- `/dma-indep/main/udma/pkt-order`
- `/dma-indep/main/udma/pkt-starve-return`
- `/dma-indep/main/udma/pkt-starve-timeout`
- `/dma-indep/main/udma/pkt-teardown-stays`
- `/dma-indep/main/udma/pkt-flow-firewall`
- `/dma-indep/main/udma/pkt-teardown-propagates`
- `/dma-indep/main/udma/pkt-thread-disabled`
- `/dma-indep/main/psil/proxy-rw`
- `/dma-indep/main/psil/proxy-timeout`
- `/dma-indep/main/psil/pdma-capabilities`
- `/dma-indep/main/psil/pdma-enable`
- `/dma-indep/main/psil/pdma-static-tr`
- `/dma-indep/main/psil/udma-peer-rt`
- `/dma-indep/bcdma/ring-doorbells`
- `/dma-indep/bcdma/tx-teardown`
- `/dma-indep/pdma/ecc-enable`
- `/dma-indep/main/udma/tr-event-size`
- `/dma-indep/main/udma/tr-bus-error`
- `/dma-indep/main/udma/psil-timeout`
- `/dma-indep/main/udma/pkt-return-policy`
- `/dma-indep/main/udma/pkt-size-thresh`
- `/dma-indep/main/udma/pkt-mono-rx`
- `/dma-indep/main/udma/split-tr`
- `/dma-indep/main/udma/split-rx-err-pause`
- `/dma-indep/main/psil/tisci-pair`
- `/dma-indep/bcdma/pause`
- `/dma-indep/bcdma/tx-teardown-forced`
- `/dma-indep/bcdma/rx-teardown`
- `/dma-indep/main/udma/pkt-hpd-fields`
- `/dma-indep/main/udma/pkt-psw-limit`
- `/dma-indep/main/udma/pkt-hbd-layout`
- `/dma-indep/main/udma/pkt-mono-fields`
- `/dma-indep/main/udma/bcopy-bad-desc`
- `/dma-indep/main/udma/tr-record-size`
- `/dma-indep/main/udma/tr-negative-dims`

## j784s4-bcdma-regcap-test

Source: `tests/qtest/j784s4-bcdma-regcap-test.c`

Cases (2):

- `j784s4-bcdma-regcap/reset`
- `j784s4-bcdma-regcap/access`

## j784s4-bcdma-regs-test

Source: `tests/qtest/j784s4-bcdma-regs-test.c`

Covers: The J784S4 BCDMA CSI registers.

Cases (15):

- `/j784s4-bcdma-regs/resets`
- `/j784s4-bcdma-regs/masks`
- `/j784s4-bcdma-regs/alias64k`
- `/j784s4-bcdma-regs/ring`
- `/j784s4-bcdma-regs/counters`
- `/j784s4-bcdma-regs/tdown-counters`
- `/j784s4-bcdma-regs/ctl`
- `/j784s4-bcdma-regs/peer`
- `/j784s4-bcdma-regs/tx-peer`
- `/j784s4-bcdma-regs/tx-run`
- `/j784s4-bcdma-regs/tx-reload`
- `/j784s4-bcdma-regs/tx-copies`
- `/j784s4-bcdma-regs/tx-pause-tdown`
- `/j784s4-bcdma-regs/tx-sched`
- `/j784s4-bcdma-regs/tx-stdata`

## j784s4-dma-arch-behav-test

Source: `tests/qtest/j784s4-dma-arch-behav-test.c`

Covers: Behaviours of TRM section 10.1 on the J784S4's main NAVSS UDMA-P, the behaviours no other case showed.

Cases (18):

- `/j784s4-dma-arch/buf-anywhere`
- `/j784s4-dma-arch/host-swdata`
- `/j784s4-dma-arch/pkt-len-truncate`
- `/j784s4-dma-arch/pkt-len-all`
- `/j784s4-dma-arch/pkt-len-zero`
- `/j784s4-dma-arch/retpolicy1-order`
- `/j784s4-dma-arch/mixed-desc-types`
- `/j784s4-dma-arch/tr-record-128`
- `/j784s4-dma-arch/tr-wait`
- `/j784s4-dma-arch/zero-counts`
- `/j784s4-dma-arch/tr-unsupported-flush`
- `/j784s4-dma-arch/split-tr-types`
- `/j784s4-dma-arch/split-tdown-flush`
- `/j784s4-dma-arch/split-rx-forced-tdown`
- `/j784s4-dma-arch/tr-bus-error-resp`
- `/j784s4-dma-arch/rx-pause`
- `/j784s4-dma-arch/split-csf-eop`
- `/j784s4-dma-arch/split-long-final-tr`

## j784s4-dma-op-rx-doc-behav-test

Source: `tests/qtest/j784s4-dma-op-rx-doc-behav-test.c`

Covers: J784S4 DMA receive behaviours of TRM section 10.1.3.11 onward.

No case with a literal name.

## j784s4-dma-op-test

Source: `tests/qtest/j784s4-dma-op-test.c`

Covers: Behaviours of TRM section 10.1.3 that the UDMA-P model does and no other case checks.

Cases (5):

- `/j784s4-dma-op/tx-teardown-no-prefetch`
- `/j784s4-dma-op/tx-teardown-forced-reset`
- `/j784s4-dma-op/rx-teardown-forced`
- `/j784s4-dma-op/tr-error-flush`
- `/j784s4-dma-op/pbv-order`

## j784s4-dma-op-todo-test

Source: `tests/qtest/j784s4-dma-op-todo-test.c`

Covers: J784S4 DMA behaviours of TRM section 10.1.3 and 10.2.3 that the model does and no case showed after j784s4-dma-op-tx-doc-behav-test.c and j784s4-dma-op-rx-doc-behav-test.c.

No case with a literal name.

## j784s4-dma-op-tx-doc-behav-test

Source: `tests/qtest/j784s4-dma-op-tx-doc-behav-test.c`

Covers: TI J784S4 UDMA-P transmit operation by behaviour.

Cases (19):

- `/j784s4-dma-op-tx/host-mono-mixed`
- `/j784s4-dma-op-tx/teardown-graceful-no-prefetch`
- `/j784s4-dma-op-tx/teardown-graceful-fetched`
- `/j784s4-dma-op-tx/teardown-forced-counters`
- `/j784s4-dma-op-tx/host-pkt-type`
- `/j784s4-dma-op-tx/host-ps-flags`
- `/j784s4-dma-op-tx/host-retpol1-walk`
- `/j784s4-dma-op-tx/mono-tx-epib-psw`
- `/j784s4-dma-op-tx/mono-tx-return`
- `/j784s4-dma-op-tx/mono-tx-return-to-fdq`
- `/j784s4-dma-op-tx/tr-pkt-id`
- `/j784s4-dma-op-tx/direct-tr-order`
- `/j784s4-dma-op-tx/tr-icnt0-next-runs`
- `/j784s4-dma-op-tx/tr-unsupported-error-flag`
- `/j784s4-dma-op-tx/tr-unsupported-next-runs`
- `/j784s4-dma-op-tx/tr-bus-error-event`
- `/j784s4-dma-op-tx/tr-bus-error-pause`
- `/j784s4-dma-op-tx/tr-icnt0-no-event`
- `/j784s4-dma-op-tx/tr-unsupported-no-event`

## j784s4-dru-fmt-test

Source: `tests/qtest/j784s4-dru-fmt-test.c`

Covers: The TR formats the J784S4's COMPUTE_CLUSTER0 DRU0 offers in DRU_CAPABILITIES.

Cases (6):

- `/j784s4-dru-fmt/eltype-sizes`
- `/j784s4-dru-fmt/eltype-repack`
- `/j784s4-dru-fmt/const-copy`
- `/j784s4-dru-fmt/left-out`
- `/j784s4-dru-fmt/sectr-interleave`
- `/j784s4-dru-fmt/sectr-left-out`

## j784s4-dru-nb-behav-test

Source: `tests/qtest/j784s4-dru-nb-behav-test.c`

Covers: Behaviours of TRM section 10.1.1 and 10.4 that j784s4-dru-test and ti-k3-navss-test do not show.

Cases (8):

- `/j784s4-dru-nb-behav/circular-src`
- `/j784s4-dru-nb-behav/circular-dst-level1`
- `/j784s4-dru-nb-behav/circular-reserved`
- `/j784s4-dru-nb-behav/addr48`
- `/j784s4-dru-nb-behav/ra-proxy-burst`
- `/j784s4-dru-nb-behav/ra-proxy-threads`
- `/j784s4-dru-nb-behav/ra-elsize`
- `/j784s4-dru-nb-behav/inta-mcast`

## j784s4-dru-pdma-behav-test

Source: `tests/qtest/j784s4-dru-pdma-behav-test.c`

Covers: Behaviours of TRM section 10.3 and 10.4.3 that ti-k3-pdma-test, ti-k3-navss-test and j784s4-dru-test do not show.

Cases (9):

- `/j784s4-dru-pdma-behav/pdma-x-codes`
- `/j784s4-dru-pdma-behav/pdma-tx-disabled`
- `/j784s4-dru-pdma-behav/pdma-tx-flush-pause`
- `/j784s4-dru-pdma-behav/pdma-rx-teardown`
- `/j784s4-dru-pdma-behav/pdma-rx-disable`
- `/j784s4-dru-pdma-behav/pdma-chan-reset`
- `/j784s4-dru-pdma-behav/pdma-mcan-y-clamp`
- `/j784s4-dru-pdma-behav/dru-teardown-reuse`
- `/j784s4-dru-pdma-behav/dru-channels-independent`

## j784s4-dru-test

Source: `tests/qtest/j784s4-dru-test.c`

Covers: The J784S4's COMPUTE_CLUSTER0 DRU0 as TI's PDK UDMA driver drives it.

Cases (15):

- `/j784s4-dru/regs`
- `/j784s4-dru/direct-memcpy`
- `/j784s4-dru/patterns`
- `/j784s4-dru/trigger-events`
- `/j784s4-dru/fifo`
- `/j784s4-dru/refused`
- `/j784s4-dru/teardown`
- `/j784s4-dru/pause`
- `/j784s4-dru/static`
- `/j784s4-dru/errors`
- `/j784s4-dru/set-regs`
- `/j784s4-dru/submit-word0`
- `/j784s4-dru/tr-rules`
- `/j784s4-dru/mmu-regs`
- `/j784s4-dru/unsupported-order`

## j784s4-inta-doc-behav-test

Source: `tests/qtest/j784s4-inta-doc-behav-test.c`

Covers: J784S4 interrupt aggregators, the main NAVSS's interrupt flow and the DMA overview's ring accelerator and proxy statements.

Cases (25):

- `/j784s4-inta-doc-behav/caps/vintr`
- `/j784s4-inta-doc-behav/caps/sevi`
- `/j784s4-inta-doc-behav/caps/gevi`
- `/j784s4-inta-doc-behav/caps/levi`
- `/j784s4-inta-doc-behav/caps/mevi`
- `/j784s4-inta-doc-behav/gevi/map-disabled`
- `/j784s4-inta-doc-behav/gevi/ack`
- `/j784s4-inta-doc-behav/gevi/per-index`
- `/j784s4-inta-doc-behav/mcu/mcast-count`
- `/j784s4-inta-doc-behav/levi/independent`
- `/j784s4-inta-doc-behav/levi/sources`
- `/j784s4-inta-doc-behav/status/one-bit`
- `/j784s4-inta-doc-behav/status/up-only`
- `/j784s4-inta-doc-behav/status/vint-out`
- `/j784s4-inta-doc-behav/event/number`
- `/j784s4-inta-doc-behav/event/offset`
- `/j784s4-inta-doc-behav/navss/app-example`
- `/j784s4-inta-doc-behav/navss/blocks`
- `/j784s4-inta-doc-behav/ra/burst`
- `/j784s4-inta-doc-behav/proxy/read-any`
- `/j784s4-inta-doc-behav/proxy/two-threads`
- `/j784s4-inta-doc-behav/vint/hosts`
- `/j784s4-inta-doc-behav/status/standard-regs`
- `/j784s4-inta-doc-behav/vint/level`
- `/j784s4-inta-doc-behav/levi/edge-count`

## j784s4-integ-navss-test

Source: `tests/qtest/j784s4-integ-navss-test.c`

Covers: J784S4 module integration behaviours of TRM section 5.5.26 and 5.5.33 that no other test showed.

Cases (8):

- `/j784s4-integ-navss/event-map`
- `/j784s4-integ-navss/main-ringacc`
- `/j784s4-integ-navss/mcu-ringacc`
- `/j784s4-integ-navss/mcu-proxy`
- `/j784s4-integ-navss/route-ids`
- `/j784s4-integ-navss/navss-intr-mux`
- `/j784s4-integ-navss/uart-irq-lines`
- `/j784s4-integ-navss/uart-no-sync-iso`

## j784s4-mcu-ring-msram-test

Source: `tests/qtest/j784s4-mcu-ring-msram-test.c`

Covers: J784S4 MCU NAVSS ring accelerator.

Cases (3):

- `/j784s4-mcu-ring-msram/mcu-msram/ring`
- `/j784s4-mcu-ring-msram/mcu-msram/dst-only`
- `/j784s4-mcu-ring-msram/mcu-msram/msram0-end`

## j784s4-navss-alias-test

Source: `tests/qtest/j784s4-navss-alias-test.c`

Covers: The J784S4 main NAVSS's UDMAP, ring accelerator, PSILCFG, MCRC and DMA_VIRTID alias windows, hw/arm/ti-j784s4-navss-alias.c and ti_j784s4_navss_virt_alias.

Cases (6):

- `/j784s4/navss-alias/resets`
- `/j784s4/navss-alias/write-through`
- `/j784s4/navss-alias/rchanrt-mapped`
- `/j784s4/navss-alias/mcrc`
- `/j784s4/navss-alias/proxy`
- `/j784s4/navss-alias/dma-virtid`

## j784s4-navss-doc-behav-test

Source: `tests/qtest/j784s4-navss-doc-behav-test.c`

Covers: J784S4 NAVSS behaviours of TRM section 10.2.4, 10.2.5, 10.2.6 and 10.2.7 that the earlier lists had no case for.

Cases (32):

- `/j784s4-navss-doc-behav/ring/reset`
- `/j784s4-navss-doc-behav/ring/ring-mode-one-side`
- `/j784s4-navss-doc-behav/ring/msg-doorbell-ignored`
- `/j784s4-navss-doc-behav/ring/credentials-word`
- `/j784s4-navss-doc-behav/ring/subword-refused`
- `/j784s4-navss-doc-behav/ring/bus-error-hold`
- `/j784s4-navss-doc-behav/ring/overflow-lost`
- `/j784s4-navss-doc-behav/ring/debug-read`
- `/j784s4-navss-doc-behav/ring/ring-mode-no-peek`
- `/j784s4-navss-doc-behav/ring/indx-either-direction`
- `/j784s4-navss-doc-behav/ring/msg-occupancies`
- `/j784s4-navss-doc-behav/ring/mon-watermark-load`
- `/j784s4-navss-doc-behav/proxy/illegal-target/main`
- `/j784s4-navss-doc-behav/proxy/illegal-target/mcu`
- `/j784s4-navss-doc-behav/proxy/reset`
- `/j784s4-navss-doc-behav/proxy/overwrite`
- `/j784s4-navss-doc-behav/proxy/byte-enables`
- `/j784s4-navss-doc-behav/proxy/reserved`
- `/j784s4-navss-doc-behav/proxy/debug-read`
- `/j784s4-navss-doc-behav/proxy/status-per-proxy`
- `/j784s4-navss-doc-behav/proxy/debug-read-no-error`
- `/j784s4-navss-doc-behav/proxy/ctl-change-error`
- `/j784s4-navss-doc-behav/secproxy/private-word-ignored`
- `/j784s4-navss-doc-behav/secproxy/overwrite`
- `/j784s4-navss-doc-behav/secproxy/ext-buffer-write`
- `/j784s4-navss-doc-behav/secproxy/ext-buffer-read`
- `/j784s4-navss-doc-behav/secproxy/thr-outbound`
- `/j784s4-navss-doc-behav/secproxy/credit-to-source`
- `/j784s4-navss-doc-behav/inta/half-access`
- `/j784s4-navss-doc-behav/inta/byte-enables`
- `/j784s4-navss-doc-behav/inta/no-count`
- `/j784s4-navss-doc-behav/inta/gevi-down-ignored`

## j784s4-navss-t2-behav-test

Source: `tests/qtest/j784s4-navss-t2-behav-test.c`

Cases (2):

- `/j784s4-navss-t2-behav/ring/msg-order-masters`
- `/j784s4-navss-t2-behav/proxy/small-accesses`

## j784s4-navss-t3-behav-test

Source: `tests/qtest/j784s4-navss-t3-behav-test.c`

Covers: J784S4 NAVSS behaviours of TRM section 10.2.4, 10.2.5 and 10.2.6 that the earlier lists state only in general.

Cases (6):

- `/j784s4-navss-t3-behav/ring/illegal-no-bus-error`
- `/j784s4-navss-t3-behav/ring/cred-unwritten-zero`
- `/j784s4-navss-t3-behav/proxy/idle-after-error`
- `/j784s4-navss-t3-behav/proxy/read-any-offset`
- `/j784s4-navss-t3-behav/secproxy/thr-inbound`
- `/j784s4-navss-t3-behav/secproxy/empty-read`

## j784s4-navss-virtid-test

Source: `tests/qtest/j784s4-navss-virtid-test.c`

Cases (3):

- `/j784s4/navss-virtid/resets`
- `/j784s4/navss-virtid/fields`
- `/j784s4/navss-virtid/subword`

## j784s4-navss0-msram-ecc-test

Source: `tests/qtest/j784s4-navss0-msram-ecc-test.c`

Covers: J784S4 ECC behaviour cases, their ECC in the NAVSS0 UDMASS ECC aggregator, whose levels are ESM0 events 162 and 163.

Cases (4):

- `/j784s4-navss0-msram-ecc/ecc-msram`
- `/j784s4-navss0-msram-ecc/ecc-msram-edc`
- `/j784s4-navss0-msram-ecc/ecc-fw-table`
- `/j784s4-navss0-msram-ecc/ecc-edc-ctrl`

## j784s4-pdma-doc-behav-test

Source: `tests/qtest/j784s4-pdma-doc-behav-test.c`

Covers: TRM section 10.3.1 behaviours of TRM 10.3.1 that no case showed.

Cases (24):

- `j784s4-pdma-doc-behav/rx-arbitration`
- `j784s4-pdma-doc-behav/tx-paired-only`
- `j784s4-pdma-doc-behav/tx-enable-gate`
- `j784s4-pdma-doc-behav/tx-element-waits`
- `j784s4-pdma-doc-behav/burst-64bit`
- `j784s4-pdma-doc-behav/mcan-tx-y-max`
- `j784s4-pdma-doc-behav/mcan-rx-y-max`
- `j784s4-pdma-doc-behav/tx-disable`
- `j784s4-pdma-doc-behav/tx-teardown-idle`
- `j784s4-pdma-doc-behav/tx-chan-reset`
- `j784s4-pdma-doc-behav/rx-teardown-boundary`
- `j784s4-pdma-doc-behav/usart-g0-uart0`
- `j784s4-pdma-doc-behav/usart-g1-uart2`
- `j784s4-pdma-doc-behav/usart-g2-uart4`
- `j784s4-pdma-doc-behav/usart-g2-uart9`
- `j784s4-pdma-doc-behav/mcu-pdma2-uart`
- `j784s4-pdma-doc-behav/spi-g0-mcspi0`
- `j784s4-pdma-doc-behav/spi-g1-mcspi5`
- `j784s4-pdma-doc-behav/mcu-pdma0-mcspi0`
- `j784s4-pdma-doc-behav/mcu-pdma1-mcspi1`
- `j784s4-pdma-doc-behav/mcu-pdma1-mcspi2`
- `j784s4-pdma-doc-behav/mcu-mcan`
- `j784s4-pdma-doc-behav/mcu-pdma3-adc-burst`
- `j784s4-pdma-doc-behav/mcasp-burst`

## j784s4-pdma-inst-test

Source: `tests/qtest/j784s4-pdma-inst-test.c`

Covers: Data through each J784S4 PDMA instance that has a peripheral model behind it.

No case with a literal name.

## j784s4-proxy-alias-test

Source: `tests/qtest/j784s4-proxy-alias-test.c`

Covers: The J784S4 main secure proxy through every copy of its registers.

Cases (5):

- `/j784s4/proxy-alias/resets`
- `/j784s4/proxy-alias/same-register`
- `/j784s4/proxy-alias/firewall`
- `/j784s4/proxy-alias/alias64k-ends`
- `/j784s4/proxy-alias/error`

## j784s4-proxy-doc-behav-test

Source: `tests/qtest/j784s4-proxy-doc-behav-test.c`

Covers: J784S4 NAVSS proxy and secure proxy behaviours of TRM section 10.2.5 and 10.2.6 that no earlier list had.

Cases (7):

- `/j784s4-proxy-doc-behav/proxy/peek-write-ignored`
- `/j784s4-proxy-doc-behav/proxy/perm-inherit`
- `/j784s4-proxy-doc-behav/secproxy/error-clear-idle`
- `/j784s4-proxy-doc-behav/secproxy/error-per-thread`
- `/j784s4-proxy-doc-behav/secproxy/no-credit-resend`
- `/j784s4-proxy-doc-behav/secproxy/read-from-buffer`
- `/j784s4-proxy-doc-behav/secproxy/byte-enables`

## j784s4-psil-doc-behav-test

Source: `tests/qtest/j784s4-psil-doc-behav-test.c`

Cases (3):

- `/j784s4-psil-doc-behav/psil/source-to-source`
- `/j784s4-psil-doc-behav/psil/enable`
- `/j784s4-psil-doc-behav/psilss/link-down-no-cleanup`

## j784s4-ringacc-doc-behav-test

Source: `tests/qtest/j784s4-ringacc-doc-behav-test.c`

No case with a literal name.

## j784s4-trm-10.1.3-dma-op-test

Source: `tests/qtest/j784s4-trm-10.1.3-dma-op-test.c`

No case with a literal name.

## j784s4-trm-10.4-dru-ecc-test

Source: `tests/qtest/j784s4-trm-10.4-dru-ecc-test.c`

Covers: J784S4 behaviour cases that j784s4-dru-test, j784s4-dru-nb-behav-test and eccaggr-indep-test do not show.

Cases (3):

- `/j784s4-trm-10.4-dru-ecc/d10-queue-secded`
- `/j784s4-trm-10.4-dru-ecc/d10-rd-buf-secded`
- `/j784s4-trm-10.4-dru-ecc/d10-parity`

## j784s4-udma-echan-test

Source: `tests/qtest/j784s4-udma-echan-test.c`

Covers: The main UDMA's external UTC channels feeding DRU0 over PSI-L.

Cases (6):

- `/j784s4-udma-echan/tr-to-dru`
- `/j784s4-udma-echan/utc-ctrl-map`
- `/j784s4-udma-echan/no-credit`
- `/j784s4-udma-echan/credit-held`
- `/j784s4-udma-echan/error-response`
- `/j784s4-udma-echan/held-until-enabled`

## j784s4-udmass-fwl-test

Source: `tests/qtest/j784s4-udmass-fwl-test.c`

Covers: The three DMSC-side firewalls of the NAVSS0 UDMASS whose configuration registers are.

Cases (8):

- `/j784s4-udmass-fwl/chan-decode`
- `/j784s4-udmass-fwl/chan-perm`
- `/j784s4-udmass-fwl/cache-mode`
- `/j784s4-udmass-fwl/crossing`
- `/j784s4-udmass-fwl/enable`
- `/j784s4-udmass-fwl/lock-reset`
- `/j784s4-udmass-fwl/background`
- `/j784s4-udmass-fwl/address-words`

## ti-k3-navss-test

Source: `tests/qtest/ti-k3-navss-test.c`

Covers: The J784S4 main NAVSS INTA and ring accelerator with the DMSC's RM_IRQ_SET event maps and RM_RING_CFG, on the j784s4-evm machine.

Cases (17):

- `/ti-k3-navss/psil-cross-navss`
- `/ti-k3-navss/inta`
- `/ti-k3-navss/event-map-naks`
- `/ti-k3-navss/oes-only`
- `/ti-k3-navss/ring-monitor-event`
- `/ti-k3-navss/event-map-ring-owner`
- `/ti-k3-navss/timermgr-event-source`
- `/ti-k3-navss/timermgr-oes-route`
- `/ti-k3-navss/ring-message`
- `/ti-k3-navss/ring-cfg-resets`
- `/ti-k3-navss/ring-doorbell`
- `/ti-k3-navss/mcu-ring`
- `/ti-k3-navss/ring-mcu-inta`
- `/ti-k3-navss/ring-regs`
- `/ti-k3-navss/ring-trace`
- `/ti-k3-navss/psil-pdma-regs`
- `/ti-k3-navss/pdma-thread-regs`

## ti-k3-pdma-test

Source: `tests/qtest/ti-k3-pdma-test.c`

Covers: The J784S4 PDMA X-Y data path, driven from the PDMA end.

Cases (39):

- `ti-k3-pdma/psil-pair`
- `ti-k3-pdma/mcu-adc-psil-pair`
- `ti-k3-pdma/rx-xy`
- `ti-k3-pdma/rx-edge`
- `ti-k3-pdma/rx-pulse`
- `ti-k3-pdma/rx-eol`
- `ti-k3-pdma/tx-xy`
- `ti-k3-pdma/tx-pause-teardown`
- `ti-k3-pdma/aasrc-regs`
- `ti-k3-pdma/tx-teardown-flush`
- `ti-k3-pdma/mcan-frame`
- `ti-k3-pdma/mcan-rx-ping-pong`
- `ti-k3-pdma/mcspi0-xy`
- `ti-k3-pdma/mcspi0-fifo-twice`
- `ti-k3-pdma/mcspi-wiring`
- `ti-k3-pdma/mcu-psil-pair`
- `ti-k3-pdma/mcu-uart-tx-dma`
- `ti-k3-pdma/mcu-uart-tx-dma-mode-first`
- `ti-k3-pdma/rx-burst`
- `ti-k3-pdma/ecc-aggr`
- `ti-k3-pdma/mcasp-afifo`
- `ti-k3-pdma/mcasp-direct`
- `ti-k3-pdma/chan-reset`
- `ti-k3-pdma/chan-reset-pairing`
- `ti-k3-pdma/rx-teardown`
- `ti-k3-pdma/tx-disable`
- `ti-k3-pdma/channel-counts`
- `ti-k3-pdma/idle`
- `ti-k3-pdma/byte-count`
- `ti-k3-pdma/x-codes`
- `ti-k3-pdma/adc-level`
- `ti-k3-pdma/tx-disabled-drops`
- `ti-k3-pdma/flush-over-pause`
- `ti-k3-pdma/rx-pause-teardown`
- `ti-k3-pdma/rx-disable-open-packet`
- `ti-k3-pdma/mcan-y-clamp`
- `ti-k3-pdma/tx-burst`
- `ti-k3-pdma/rx-inevent`
- `ti-k3-pdma/mcan-rx-buffer`

## ti-k3-psilss-test

Source: `tests/qtest/ti-k3-psilss-test.c`

Covers: The J784S4 PSI-L subsystems' MMRs.

Cases (6):

- `/ti-k3-psilss/resets`
- `/ti-k3-psilss/access`
- `/ti-k3-psilss/link-down`
- `/ti-k3-psilss/lpsc`
- `/ti-k3-psilss/event`
- `/ti-k3-psilss/reset`

## ti-k3-udmap-test

Source: `tests/qtest/ti-k3-udmap-test.c`

Covers: The J784S4 main NAVSS UDMAP and the DMSC's UDMAP and PSI-L messages, on the j784s4-evm machine.

Cases (33):

- `/ti-k3-udmap/gcfg`
- `/ti-k3-udmap/rt`
- `/ti-k3-udmap/ring-monitor`
- `/ti-k3-udmap/ch-cfg`
- `/ti-k3-udmap/host-id-all-flows`
- `/ti-k3-udmap/flow-qnum-suppress`
- `/ti-k3-udmap/gcfg-regs`
- `/ti-k3-udmap/rt-regs`
- `/ti-k3-udmap/rt-status`
- `/ti-k3-udmap/cfg-regions`
- `/ti-k3-udmap/attr-regs`
- `/ti-k3-udmap/flow-psil`
- `/ti-k3-udmap/pdk-rm`
- `/ti-k3-udmap/pdk-unit-rm`
- `/ti-k3-udmap/multi-ch-delegate`
- `/ti-k3-udmap/sec-proxy-events`
- `/ti-k3-udmap/memcpy`
- `/ti-k3-udmap/emu-suspend`
- `/ti-k3-udmap/trigger-event`
- `/ti-k3-udmap/tx-sched`
- `/ti-k3-udmap/pkt-cfg`
- `/ti-k3-udmap/pkt-psil-pair`
- `/ti-k3-udmap/pkt-echo`
- `/ti-k3-udmap/pkt-psloc`
- `/ti-k3-udmap/cpsw-rx-tdown`
- `/ti-k3-udmap/cpsw-tx-maxlen`
- `/ti-k3-udmap/cpsw-tx-line-rate`
- `/ti-k3-udmap/cpsw-csum`
- `/ti-k3-udmap/cpsw-vlan-host`
- `/ti-k3-udmap/reject-own-ring`
- `/ti-k3-udmap/reject-cq-own-ring`
- `/ti-k3-udmap/clkstop-tx`
- `/ti-k3-udmap/clkstop-rx`

