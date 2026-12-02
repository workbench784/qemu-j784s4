<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: dss

4 test files, 42 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## j784s4-dsi-test

Source: `tests/qtest/j784s4-dsi-test.c`

Covers: The J784S4 DSS_DSI0/1 and DPHY_TX0/1 register models.

Cases (13):

- `/j784s4-dsi/reset`
- `/j784s4-dsi/access`
- `/j784s4-dsi/dphy`
- `/j784s4-dsi/dphy-timing`
- `/j784s4-dsi/dphy-dividers`
- `/j784s4-dsi/dphy-psm`
- `/j784s4-dsi/dphy-store`
- `/j784s4-dsi/dphy-lane-tm`
- `/j784s4-dsi/link`
- `/j784s4-dsi/flags-irq`
- `/j784s4-dsi/direct-cmd`
- `/j784s4-dsi/func-routes`
- `/j784s4-dsi/asf`

## j784s4-dss-test

Source: `tests/qtest/j784s4-dss-test.c`

Covers: The J784S4 DSS0 DISPC registers.

Cases (15):

- `/j784s4-dss/reset-values`
- `/j784s4-dss/write-readback`
- `/j784s4-dss/irq-first-level`
- `/j784s4-dss/vp-framedone`
- `/j784s4-dss/frames`
- `/j784s4-dss/fields`
- `/j784s4-dss/go`
- `/j784s4-dss/line`
- `/j784s4-dss/pipes`
- `/j784s4-dss/irq-routes`
- `/j784s4-dss/threadsize`
- `/j784s4-dss/buffer-size`
- `/j784s4-dss/resets`
- `/j784s4-dss/safety`
- `/j784s4-dss/log`

## j784s4-edp-test

Source: `tests/qtest/j784s4-edp-test.c`

Covers: TI's parts of the J784S4 DSS_EDP0 around the MHDP8546.

Cases (9):

- `/j784s4-edp/reset-values`
- `/j784s4-edp/masks`
- `/j784s4-edp/vif-security`
- `/j784s4-edp/secure-block`
- `/j784s4-edp/sapb-mailbox`
- `/j784s4-edp/sapb-keep-alive`
- `/j784s4-edp/asf`
- `/j784s4-edp/dsc`
- `/j784s4-edp/dsc-esm`

## j784s4-mhdp-test

Source: `tests/qtest/j784s4-mhdp-test.c`

Covers: The J784S4 DSS_EDP0 MHDP8546 DisplayPort TX.

Cases (5):

- `/j784s4-mhdp/reset-values`
- `/j784s4-mhdp/fw-boot`
- `/j784s4-mhdp/mailbox`
- `/j784s4-mhdp/suspend-resume`
- `/j784s4-mhdp/device-reset`

