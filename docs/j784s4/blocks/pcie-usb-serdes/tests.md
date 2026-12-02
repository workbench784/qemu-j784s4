<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: pcie-usb-serdes

4 test files, 63 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## j784s4-usb-test

Source: `tests/qtest/j784s4-usb-test.c`

Covers: The j784s4-evm's USB0.

Cases (17):

- `/j784s4-usb/resets`
- `/j784s4-usb/host-on`
- `/j784s4-usb/otgcmd`
- `/j784s4-usb/strap-and-reset`
- `/j784s4-usb/xhci-caps`
- `/j784s4-usb/xhci-regs`
- `/j784s4-usb/xhci-port-event`
- `/j784s4-usb/xhci-enumerate`
- `/j784s4-usb/xhci-resets`
- `/j784s4-usb/cmn-regs`
- `/j784s4-usb/otg-regs`
- `/j784s4-usb/otg-events`
- `/j784s4-usb/otg-timer`
- `/j784s4-usb/asf`
- `/j784s4-usb/rams-inj`
- `/j784s4-usb/xecp`
- `/j784s4-usb/lpsc-reset`

## serdes-indep-test

Source: `tests/qtest/indep/serdes-indep-test.c`

Covers: Independent tests of the J784S4 SERDES instances and of the lane function / reference clock selection in CTRL_MMR0.

Cases (21):

- `/serdes-indep/reset-values`
- `/serdes-indep/mod-ver`
- `/serdes-indep/rw-sweep`
- `/serdes-indep/ro-registers`
- `/serdes-indep/diag-test`
- `/serdes-indep/por-en`
- `/serdes-indep/rst-write-protect`
- `/serdes-indep/cmn-ready`
- `/serdes-indep/force-enable`
- `/serdes-indep/pll-raw-ctrl`
- `/serdes-indep/pipe-phy-status`
- `/serdes-indep/irq`
- `/serdes-indep/lane-func-sel`
- `/serdes-indep/ctrl-mmr-regs`
- `/serdes-indep/lane-blocks`
- `/serdes-indep/phy-interrupt-sts`
- `/serdes-indep/16bit-access`
- `/serdes-indep/typec`
- `/serdes-indep/independent-instances`
- `/serdes-indep/lpsc-reset`
- `/serdes-indep/psc-gate`

## ti-j7-pcie-test

Source: `tests/qtest/ti-j7-pcie-test.c`

Covers: The J784S4 PCIe subsystem step 1.

Cases (8):

- `/ti-j7-pcie/serdes-gate`
- `/ti-j7-pcie/link-cap-straps`
- `/ti-j7-pcie/link-down`
- `/ti-j7-pcie/intd-enable`
- `/ti-j7-pcie/intd-pulses`
- `/ti-j7-pcie/cpts`
- `/ti-j7-pcie/cpts-lines`
- `/ti-j7-pcie/rc-header`

## ti-j7-serdes10g-test

Source: `tests/qtest/ti-j7-serdes10g-test.c`

Covers: The J784S4's SERDES2 and the CTRL_MMR0 SERDES lane function selects.

Cases (17):

- `/ti-j7-serdes10g/wiz`
- `/ti-j7-serdes10g/torrent`
- `/ti-j7-serdes10g/lane-mux`
- `/ti-j7-serdes10g/sheet`
- `/ti-j7-serdes10g/sheet-kept`
- `/ti-j7-serdes10g/behaviour`
- `/ti-j7-serdes10g/iso-loopback`
- `/ti-j7-serdes10g/psc`
- `/ti-j7-serdes10g/pwr-timeout`
- `/ti-j7-serdes10g/lane-swap`
- `/ti-j7-serdes10g/cpsgmii-lock`
- `/ti-j7-serdes10g/board4-lanes`
- `/ti-j7-serdes10g/refclk-det`
- `/ti-j7-serdes10g/rcvdet`
- `/ti-j7-serdes10g/plldrc`
- `/ti-j7-serdes10g/lanalign`
- `/ti-j7-serdes10g/lpsc-gate`

