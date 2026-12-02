<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: camera

10 test files, 158 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## csi-indep-test

Source: `tests/qtest/indep/csi-indep-test.c`

Covers: Independent qtests for the J784S4 camera inputs.

Cases (47):

- `/csi-indep/reg/shim-reset`
- `/csi-indep/reg/shim-rw`
- `/csi-indep/reg/shim-vp-lock`
- `/csi-indep/reg/core-reset`
- `/csi-indep/reg/core-rw`
- `/csi-indep/reg/core-ro`
- `/csi-indep/reg/core-w1c`
- `/csi-indep/reg/core-pulse`
- `/csi-indep/reg/intd-reset`
- `/csi-indep/reg/intd-set-clr`
- `/csi-indep/reg/ecc-reset`
- `/csi-indep/reg/ecc-rw`
- `/csi-indep/reg/psilss`
- `/csi-indep/reg/dphy-reset`
- `/csi-indep/reg/dphy-rw`
- `/csi-indep/reg/ctrl-routing`
- `/csi-indep/beh/device-config`
- `/csi-indep/beh/stream-start`
- `/csi-indep/beh/stream-stop`
- `/csi-indep/beh/stream-abort`
- `/csi-indep/beh/shim-stream-idle`
- `/csi-indep/beh/dphy-status`
- `/csi-indep/beh/stream-soft-reset`
- `/csi-indep/beh/stream-independent`
- `/csi-indep/beh/stream-restart`
- `/csi-indep/beh/info-irq-line`
- `/csi-indep/beh/error-irq-line`
- `/csi-indep/beh/asf-test-mask`
- `/csi-indep/beh/asf-esm`
- `/csi-indep/beh/intd-level-line`
- `/csi-indep/beh/ecc-esm`
- `/csi-indep/beh/ecc-svbus`
- `/csi-indep/beh/soft-reset-keeps-cfg`
- `/csi-indep/beh/system-reset`
- `/csi-indep/beh/lpsc-reset`
- `/csi-indep/beh/dphy-cmn-ready`
- `/csi-indep/beh/dphy-pso`
- `/csi-indep/beh/dphy-lane-ready`
- `/csi-indep/frame/packets`
- `/csi-indep/frame/integration-debug`
- `/csi-indep/frame/fcc`
- `/csi-indep/frame/monitor-frame`
- `/csi-indep/frame/timer-irq`
- `/csi-indep/frame/lb-irq`
- `/csi-indep/frame/truncated`
- `/csi-indep/frame/monitor-line`
- `/csi-indep/frame/fifo-fill`

## j784s4-csi-rx-behav-test

Source: `tests/qtest/j784s4-csi-rx-behav-test.c`

Covers: Behaviour qtests for the J784S4 camera inputs CSI_RX_IF0-2 and DPHY_RX0-2.

Cases (23):

- `/j784s4-csi-rx-behav/stream-stop-irq`
- `/j784s4-csi-rx-behav/stream-abort-irq`
- `/j784s4-csi-rx-behav/info-irq-line`
- `/j784s4-csi-rx-behav/error-irq-line`
- `/j784s4-csi-rx-behav/asf-test-mask`
- `/j784s4-csi-rx-behav/asf-esm`
- `/j784s4-csi-rx-behav/ecc-esm`
- `/j784s4-csi-rx-behav/ecc-svbus`
- `/j784s4-csi-rx-behav/lpsc-reset`
- `/j784s4-csi-rx-behav/dphy-cmn-ready`
- `/j784s4-csi-rx-behav/vp-lock`
- `/j784s4-csi-rx-behav/packets`
- `/j784s4-csi-rx-behav/fcc`
- `/j784s4-csi-rx-behav/monitor-frame`
- `/j784s4-csi-rx-behav/timer-irq`
- `/j784s4-csi-rx-behav/lb-irq`
- `/j784s4-csi-rx-behav/truncated`
- `/j784s4-csi-rx-behav/monitor-line`
- `/j784s4-csi-rx-behav/fifo-fill`
- `/j784s4-csi-rx-behav/line-routes`
- `/j784s4-csi-rx-behav/power-on-config`
- `/j784s4-csi-rx-behav/fcc-stop-idle`
- `/j784s4-csi-rx-behav/fcc-free-run`

## j784s4-csi-rx-regcap-test

Source: `tests/qtest/j784s4-csi-rx-regcap-test.c`

Cases (2):

- `j784s4-csi-rx-regcap/reset`
- `j784s4-csi-rx-regcap/access`

## j784s4-csi-tx-regcap-test

Source: `tests/qtest/j784s4-csi-tx-regcap-test.c`

Cases (2):

- `j784s4-csi-tx-regcap/reset`
- `j784s4-csi-tx-regcap/access`

## j784s4-csi2-test

Source: `tests/qtest/j784s4-csi2-test.c`

Covers: The J784S4 CSI_RX_IF and DPHY_RX models.

Cases (45):

- `/j784s4-csi2/reset`
- `/j784s4-csi2/access`
- `/j784s4-csi2/stream`
- `/j784s4-csi2/intd`
- `/j784s4-csi2/dphy`
- `/j784s4-csi2/dphy-tbit`
- `/j784s4-csi2/bcdma`
- `/j784s4-csi2/tisci`
- `/j784s4-csi2/frame`
- `/j784s4-csi2/frame-errors`
- `/j784s4-csi2/rx-gate`
- `/j784s4-csi2/rx-err-nopause`
- `/j784s4-csi2/rx-eol`
- `/j784s4-csi2/rx-short-packet`
- `/j784s4-csi2/rx-long-packet`
- `/j784s4-csi2/rx-tr-types`
- `/j784s4-csi2/rx-reload`
- `/j784s4-csi2/rx-tr-event`
- `/j784s4-csi2/ro-ids`
- `/j784s4-csi2/streams-all`
- `/j784s4-csi2/irq-masks`
- `/j784s4-csi2/asf`
- `/j784s4-csi2/bcdma-tx-events`
- `/j784s4-csi2/monitor-timer`
- `/j784s4-csi2/intd-pulse`
- `/j784s4-csi2/fcc-modes`
- `/j784s4-csi2/fcc-stop-frame`
- `/j784s4-csi2/data-cfg`
- `/j784s4-csi2/psil-overflow`
- `/j784s4-csi2/soft-resets`
- `/j784s4-csi2/error-bypass`
- `/j784s4-csi2/monitor-vc`
- `/j784s4-csi2/link-lanes`
- `/j784s4-csi2/mon-timer`
- `/j784s4-csi2/errors`
- `/j784s4-csi2/errors-dma`
- `/j784s4-csi2/info-events`
- `/j784s4-csi2/line-routes`
- `/j784s4-csi2/dphy-err`
- `/j784s4-csi2/intr-vector`
- `/j784s4-csi2/stored`
- `/j784s4-csi2/yuv422-order`
- `/j784s4-csi2/restart-next-frame`
- `/j784s4-csi2/front-restart`
- `/j784s4-csi2/ecc-inject`

## j784s4-csi2tx-test

Source: `tests/qtest/j784s4-csi2tx-test.c`

Covers: The J784S4 CSI_TX_IF model.

Cases (23):

- `/j784s4-csi2tx/reset`
- `/j784s4-csi2tx/access`
- `/j784s4-csi2tx/config-mode`
- `/j784s4-csi2tx/colour-bar`
- `/j784s4-csi2tx/debug-gate`
- `/j784s4-csi2tx/frame-errors`
- `/j784s4-csi2tx/data-flow-error`
- `/j784s4-csi2tx/slave-mode`
- `/j784s4-csi2tx/config-at-frame-end`
- `/j784s4-csi2tx/irq-gating`
- `/j784s4-csi2tx/ulps`
- `/j784s4-csi2tx/ulps-wakeup`
- `/j784s4-csi2tx/asf-sram`
- `/j784s4-csi2tx/force-stop`
- `/j784s4-csi2tx/asf`
- `/j784s4-csi2tx/intd`
- `/j784s4-csi2tx/stored`
- `/j784s4-csi2tx/intr-vector`
- `/j784s4-csi2tx/irq-routes`
- `/j784s4-csi2tx/line-routes`
- `/j784s4-csi2tx/lpsc-reset`
- `/j784s4-csi2tx/loopback`
- `/j784s4-csi2tx/loopback-error`

## j784s4-dphy-rx-behav-test

Source: `tests/qtest/j784s4-dphy-rx-behav-test.c`

Covers: Behaviour qtests for the J784S4 DPHY_RX0-2 test procedures.

Cases (7):

- `/j784s4-dphy-rx/ready-status`
- `/j784s4-dphy-rx/ppi`
- `/j784s4-dphy-rx/lane-ready`
- `/j784s4-dphy-rx/ulps`
- `/j784s4-dphy-rx/clk-lp`
- `/j784s4-dphy-rx/data-lp`
- `/j784s4-dphy-rx/hs-bist`

## j784s4-dphy-rx-regcap-test

Source: `tests/qtest/j784s4-dphy-rx-regcap-test.c`

Cases (2):

- `j784s4-dphy-rx-regcap/reset`
- `j784s4-dphy-rx-regcap/access`

## j784s4-dphy-tx-regcap-test

Source: `tests/qtest/j784s4-dphy-tx-regcap-test.c`

Cases (2):

- `j784s4-dphy-tx-regcap/reset`
- `j784s4-dphy-tx-regcap/access`

## j784s4-trm-12.7.1-csi-rx-test

Source: `tests/qtest/j784s4-trm-12.7.1-csi-rx-test.c`

Covers: Behaviour cases of TRM 12.7.1 that the area's tests leave open.

Cases (5):

- `/j784s4-trm-12.7.1-csi-rx/context-thread`
- `/j784s4-trm-12.7.1-csi-rx/power-up-config`
- `/j784s4-trm-12.7.1-csi-rx/frame-counter-fs`
- `/j784s4-trm-12.7.1-csi-rx/monitor-vc`
- `/j784s4-trm-12.7.1-csi-rx/source-property`

