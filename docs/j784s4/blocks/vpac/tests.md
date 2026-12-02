<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: vpac

23 test files, 156 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## j784s4-trm-6.7.2-vpac-ss-test

Source: `tests/qtest/j784s4-trm-6.7.2-vpac-ss-test.c`

Covers: Behaviour cases of TRM 6.7.2 that the area's own qtests leave out.

Cases (1):

- `/j784s4-trm-6.7.2-vpac-ss/utc-intd-lines`

## j784s4-trm-6.7.3.1-viss-hist-test

Source: `tests/qtest/j784s4-trm-6.7.3.1-viss-hist-test.c`

Covers: Behaviour cases of TRM section 6.7.3.1 on the J784S4 VPAC VISS model.

Cases (3):

- `/j784s4-trm-6.7.3.1-viss-hist/hist-ctrl`
- `/j784s4-trm-6.7.3.1-viss-hist/rawhist-lut-no-nsf4v`
- `/j784s4-trm-6.7.3.1-viss-hist/rawhist-read-no-nsf4v`

## j784s4-trm-6.7.3.3-viss-cac-test

Source: `tests/qtest/j784s4-trm-6.7.3.3-viss-cac-test.c`

Covers: Cases for J784S4 behaviour.

Cases (3):

- `/j784s4-trm-6.7.3.3-viss-cac/cac-sof`
- `/j784s4-trm-6.7.3.3-viss-cac/cac-sof-dbg-off`
- `/j784s4-trm-6.7.3.3-viss-cac/cac-sof-cac-off`

## j784s4-trm-6.7.4-ldc-nf-test

Source: `tests/qtest/j784s4-trm-6.7.4-ldc-nf-test.c`

Covers: Behaviours of TRM section 6.7.4 and 6.7.6 that firmware sees through the HTS and that the VPAC model already does.

Cases (5):

- `/j784s4-trm-6.7.4-ldc-nf/nf-init-eop`
- `/j784s4-trm-6.7.4-ldc-nf/nf-dbg-halt`
- `/j784s4-trm-6.7.4-ldc-nf/nf-pause`
- `/j784s4-trm-6.7.4-ldc-nf/nf-gated-wdt`
- `/j784s4-trm-6.7.4-ldc-nf/ldc-gate-eop`

## j784s4-vpac-ecc-test

Source: `tests/qtest/j784s4-vpac-ecc-test.c`

Covers: The J784S4 VPAC VISS and LDC ECC aggregators' own registers.

Cases (4):

- `/j784s4-vpac-ecc/lut-inject`
- `/j784s4-vpac-ecc/nowindow-inject`
- `/j784s4-vpac-ecc/vector`
- `/j784s4-vpac-ecc/aggr`

## j784s4-vpac-intd-test

Source: `tests/qtest/j784s4-vpac-intd-test.c`

Covers: The J784S4 VPAC INTD.

Cases (6):

- `/j784s4-vpac-intd/reset`
- `/j784s4-vpac-intd/enable-views`
- `/j784s4-vpac-intd/status-sw`
- `/j784s4-vpac-intd/events`
- `/j784s4-vpac-intd/sets-and-lines`
- `/j784s4-vpac-intd/eoi`

## j784s4-vpac-ldc-behav-test

Source: `tests/qtest/j784s4-vpac-ldc-behav-test.c`

Cases (3):

- `/j784s4-vpac-ldc-behav/en-before-init`
- `/j784s4-vpac-ldc-behav/error-each-frame`
- `/j784s4-vpac-ldc-behav/regions-2x2`

## j784s4-vpac-ldc-rd-test

Source: `tests/qtest/j784s4-vpac-ldc-rd-test.c`

Covers: The J784S4 VPAC LDC0 read interface addressing.

Cases (5):

- `/j784s4-vpac-ldc-rd/rd-base-h`
- `/j784s4-vpac-ldc-rd/mesh-base-h`
- `/j784s4-vpac-ldc-rd/rd-ofst`
- `/j784s4-vpac-ldc-rd/ch-rd-ofst`
- `/j784s4-vpac-ldc-rd/ibuf-pix-start`

## j784s4-vpac-ldc-rows2-test

Source: `tests/qtest/j784s4-vpac-ldc-rows2-test.c`

Cases (3):

- `/j784s4-vpac-ldc-rows2/l5-hts-ldc-nf-dma`
- `/j784s4-vpac-ldc-rows2/l15-interior-pixel`
- `/j784s4-vpac-ldc-rows2/l41-mesh-iblk-side`

## j784s4-vpac-ldc-rows3-test

Source: `tests/qtest/j784s4-vpac-ldc-rows3-test.c`

Covers: The address steps of TRM section 6.7.4.3.

Cases (5):

- `/j784s4-vpac-ldc-rows3/mesh-base-h`
- `/j784s4-vpac-ldc-rows3/rd-base-h`
- `/j784s4-vpac-ldc-rows3/rd-420c-base-h`
- `/j784s4-vpac-ldc-rows3/rd-base-align`
- `/j784s4-vpac-ldc-rows3/rd-ofst`

## j784s4-vpac-ldc-steps-test

Source: `tests/qtest/j784s4-vpac-ldc-steps-test.c`

Covers: The data-format, interpolation, affine and region steps of TRM section 6.7.4.3, the fields no other case sets.

Cases (5):

- `/j784s4-vpac-ldc-steps/data-mode`
- `/j784s4-vpac-ldc-steps/dfmt`
- `/j784s4-vpac-ldc-steps/yint-typ`
- `/j784s4-vpac-ldc-steps/aff-bd`
- `/j784s4-vpac-ldc-steps/region-pixpad`

## j784s4-vpac-ldc-test

Source: `tests/qtest/j784s4-vpac-ldc-test.c`

Covers: The J784S4 VPAC LDC0 behaviour.

Cases (28):

- `/j784s4-vpac-ldc/reset`
- `/j784s4-vpac-ldc/pingpong`
- `/j784s4-vpac-ldc/clean-frame`
- `/j784s4-vpac-ldc/continuous`
- `/j784s4-vpac-ldc/pix-memovf`
- `/j784s4-vpac-ldc/ifr-outofbound`
- `/j784s4-vpac-ldc/int-szovf`
- `/j784s4-vpac-ldc/regions`
- `/j784s4-vpac-ldc/aff-ef`
- `/j784s4-vpac-ldc/pwarp`
- `/j784s4-vpac-ldc/regions3`
- `/j784s4-vpac-ldc/region-widths`
- `/j784s4-vpac-ldc/region-heights`
- `/j784s4-vpac-ldc/region-frame`
- `/j784s4-vpac-ldc/region-order`
- `/j784s4-vpac-ldc/region-two-cols`
- `/j784s4-vpac-ldc/region-two-rows`
- `/j784s4-vpac-ldc/mesh-iblk-outb`
- `/j784s4-vpac-ldc/pix-memovf-side`
- `/j784s4-vpac-ldc/ch-rd-ofst`
- `/j784s4-vpac-ldc/ibuf-pix-start`
- `/j784s4-vpac-ldc/mesh-clean`
- `/j784s4-vpac-ldc/mesh-outofbound`
- `/j784s4-vpac-ldc/mesh-memovf`
- `/j784s4-vpac-ldc/vbusm-err`
- `/j784s4-vpac-ldc/lse-yuv422`
- `/j784s4-vpac-ldc/lse-idle`
- `/j784s4-vpac-ldc/lse-sl2-err`

## j784s4-vpac-msc-test

Source: `tests/qtest/j784s4-vpac-msc-test.c`

Covers: The J784S4 VPAC Multi-Scaler registers.

Cases (13):

- `/j784s4-vpac-msc/reset`
- `/j784s4-vpac-msc/access`
- `/j784s4-vpac-msc/sl2-err`
- `/j784s4-vpac-msc/frame-thread0`
- `/j784s4-vpac-msc/frame-thread1`
- `/j784s4-vpac-msc/frame-both`
- `/j784s4-vpac-msc/msc-enable-gates`
- `/j784s4-vpac-msc/top-enable-gates`
- `/j784s4-vpac-msc/channels-needed`
- `/j784s4-vpac-msc/vpac1-separate`
- `/j784s4-vpac-msc/no-param-check`
- `/j784s4-vpac-msc/lpsc-reset`
- `/j784s4-vpac-msc/vpac1-controls`

## j784s4-vpac-nf-test

Source: `tests/qtest/j784s4-vpac-nf-test.c`

Covers: The J784S4 VPAC Noise Filter sub-block.

Cases (8):

- `/j784s4-vpac-nf/reset`
- `/j784s4-vpac-nf/access`
- `/j784s4-vpac-nf/idle-mode`
- `/j784s4-vpac-nf/gated`
- `/j784s4-vpac-nf/clkstop`
- `/j784s4-vpac-nf/sl2-err`
- `/j784s4-vpac-nf/intd-lines`
- `/j784s4-vpac-nf/unmodelled-modes`

## j784s4-vpac-regs-test

Source: `tests/qtest/j784s4-vpac-regs-test.c`

Covers: The J784S4 VPAC0 / VPAC1 subsystem-level registers outside the accelerators.

Cases (6):

- `/j784s4-vpac-regs/resets`
- `/j784s4-vpac-regs/intd-views`
- `/j784s4-vpac-regs/intd-map`
- `/j784s4-vpac-regs/hts-schedulers`
- `/j784s4-vpac-regs/hts-watchdog`
- `/j784s4-vpac-regs/hts-pattern-adapter`

## j784s4-vpac-scrm-test

Source: `tests/qtest/j784s4-vpac-scrm-test.c`

Covers: The J784S4 VPACs' SL2 firewalls and SL2 master ISCs, held by the DMSC.

Cases (3):

- `/j784s4-vpac-scrm/fw-view`
- `/j784s4-vpac-scrm/fw-tisci`
- `/j784s4-vpac-scrm/isc`

## j784s4-vpac-scrp-test

Source: `tests/qtest/j784s4-vpac-scrp-test.c`

Covers: The J784S4 VPACs' own firewalls on the slaves of their configuration interconnect, held by the DMSC.

Cases (2):

- `/j784s4-vpac-scrp/fw-view`
- `/j784s4-vpac-scrp/fw-tisci`

## j784s4-vpac-test

Source: `tests/qtest/j784s4-vpac-test.c`

Covers: The J784S4 VPAC configuration space model.

Cases (19):

- `/j784s4-vpac/reset`
- `/j784s4-vpac/access`
- `/j784s4-vpac/intd`
- `/j784s4-vpac/ldc-frame`
- `/j784s4-vpac/nf-frame`
- `/j784s4-vpac/hold-wdt`
- `/j784s4-vpac/release-writes`
- `/j784s4-vpac/pause`
- `/j784s4-vpac/glbce`
- `/j784s4-vpac/isc-ids`
- `/j784s4-vpac/lpsc-reset`
- `/j784s4-vpac/error-suspend-access`
- `/j784s4-vpac/dbg-triggers`
- `/j784s4-vpac/spare-events`
- `/j784s4-vpac/abort`
- `/j784s4-vpac/abort-debug`
- `/j784s4-vpac/ctset-count`
- `/j784s4-vpac/halt-boundary`
- `/j784s4-vpac/sl2`

## j784s4-vpac-top-test

Source: `tests/qtest/j784s4-vpac-top-test.c`

Covers: The J784S4 VPAC subsystem-level behaviour outside the accelerators.

Cases (6):

- `/j784s4-vpac-top/ctset2`
- `/j784s4-vpac-top/intd-vector`
- `/j784s4-vpac-top/hw-enable`
- `/j784s4-vpac-top/hw-enable-all`
- `/j784s4-vpac-top/dbg-halt`
- `/j784s4-vpac-top/dbg-halt-viss`

## j784s4-vpac-utc-test

Source: `tests/qtest/j784s4-vpac-utc-test.c`

Covers: The J784S4 VPAC UTC DRUs.

Cases (5):

- `/j784s4-vpac-utc/reset-values`
- `/j784s4-vpac-utc/access`
- `/j784s4-vpac-utc/events`
- `/j784s4-vpac-utc/module-reset`
- `/j784s4-vpac-utc/hts-task-done`

## j784s4-vpac-viss-regs-test

Source: `tests/qtest/j784s4-vpac-viss-regs-test.c`

Covers: The VISS0 registers of the J784S4 VPAC model.

Cases (7):

- `/j784s4-vpac-viss-regs/reset-access`
- `/j784s4-vpac-viss-regs/constants`
- `/j784s4-vpac-viss-regs/lse-status-error`
- `/j784s4-vpac-viss-regs/glbce-luts`
- `/j784s4-vpac-viss-regs/lut-rams`
- `/j784s4-vpac-viss-regs/fcp2`
- `/j784s4-vpac-viss-regs/fcp2-debug-hist`

## j784s4-vpac-viss-test

Source: `tests/qtest/j784s4-vpac-viss-test.c`

Covers: The VISS0 sub-block of the J784S4 VPAC model.

Cases (14):

- `/j784s4-vpac-viss/constants`
- `/j784s4-vpac-viss/widths`
- `/j784s4-vpac-viss/glbce-bypass`
- `/j784s4-vpac-viss/cfg-errors`
- `/j784s4-vpac-viss/cfg-errors-all`
- `/j784s4-vpac-viss/frame`
- `/j784s4-vpac-viss/frame-gated`
- `/j784s4-vpac-viss/histograms`
- `/j784s4-vpac-viss/lse-yuv422`
- `/j784s4-vpac-viss/defaults`
- `/j784s4-vpac-viss/h3a-one-engine`
- `/j784s4-vpac-viss/h3a-advanced`
- `/j784s4-vpac-viss/hist-bank`
- `/j784s4-vpac-viss/glbce-ee-control`

## j784s4-vpac0-regcap-test

Source: `tests/qtest/j784s4-vpac0-regcap-test.c`

Cases (2):

- `j784s4-vpac0-regcap/reset`
- `j784s4-vpac0-regcap/access`

