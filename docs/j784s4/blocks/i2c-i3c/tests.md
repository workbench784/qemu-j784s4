<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: i2c-i3c

8 test files, 110 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## i2c-indep-test

Source: `tests/qtest/indep/i2c-indep-test.c`

Covers: Independent qtests for the J784S4 I2C controllers.

Cases (43):

- `/i2c-indep/reg/reset-values`
- `/i2c-indep/reg/rw-masks`
- `/i2c-indep/reg/read-only`
- `/i2c-indep/reg/irqenable`
- `/i2c-indep/reg/dma-enable`
- `/i2c-indep/reg/access-16bit`
- `/i2c-indep/reg/systest`
- `/i2c-indep/reg/32/reset-values`
- `/i2c-indep/reg/32/rw-masks`
- `/i2c-indep/reg/32/read-only`
- `/i2c-indep/reg/32/irqenable`
- `/i2c-indep/reg/32/systest`
- `/i2c-indep/beh/systest-io`
- `/i2c-indep/beh/ssb-sets-status`
- `/i2c-indep/beh/ssb-needs-st-en`
- `/i2c-indep/beh/raw-w1c`
- `/i2c-indep/beh/irqstatus-masked`
- `/i2c-indep/beh/irq-line`
- `/i2c-indep/beh/eoi`
- `/i2c-indep/beh/soft-reset`
- `/i2c-indep/beh/rdone-needs-en`
- `/i2c-indep/beh/system-reset`
- `/i2c-indep/beh/lpsc-reset`
- `/i2c-indep/beh/fifodepth`
- `/i2c-indep/beh/aerr-rx-empty`
- `/i2c-indep/beh/aerr-tx-full`
- `/i2c-indep/beh/en-holds-reset`
- `/i2c-indep/xfer/uboot`
- `/i2c-indep/xfer/32/uboot`
- `/i2c-indep/xfer/linux-fifo`
- `/i2c-indep/xfer/nack`
- `/i2c-indep/xfer/bb-con`
- `/i2c-indep/xfer/bus-time`
- `/i2c-indep/xfer/rx-level`
- `/i2c-indep/xfer/rx-drain`
- `/i2c-indep/xfer/tx-drain`
- `/i2c-indep/xfer/rovr`
- `/i2c-indep/xfer/xudf`
- `/i2c-indep/xfer/fifo-clear`
- `/i2c-indep/xfer/irq`
- `/i2c-indep/xfer/own-bus`
- `/i2c-indep/xfer/repeated-start`
- `/i2c-indep/xfer/loopback`

## j784s4-i2c-al-test

Source: `tests/qtest/j784s4-i2c-al-test.c`

Covers: The J784S4 I2C controllers' arbitration loss and the receive draining of target receive mode.

Cases (4):

- `/j784s4-i2c/al/address`
- `/j784s4-i2c/al/data`
- `/j784s4-i2c/al/receive-keeps`
- `/j784s4-i2c/al/target-rdr`

## j784s4-i2c-behav-test

Source: `tests/qtest/j784s4-i2c-behav-test.c`

Covers: J784S4 I2C controller behaviours that the other I2C tests do not assert hard on every instance.

Cases (16):

- `/j784s4-i2c-behav/irq-gic`
- `/j784s4-i2c-behav/irq-main-r5`
- `/j784s4-i2c-behav/irq-mcu-r5`
- `/j784s4-i2c-behav/ssb-sticky`
- `/j784s4-i2c-behav/doc-start-controller-only`
- `/j784s4-i2c-behav/doc-nack-ardy-irq`
- `/j784s4-i2c-behav/doc-con-one-write`
- `/j784s4-i2c-behav/doc-two-phase-stop`
- `/j784s4-i2c-behav/doc-nack-txfifo-clr`
- `/j784s4-i2c-behav/doc-loopback-irq`
- `/j784s4-i2c-behav/doc-rrdy-again`
- `/j784s4-i2c-behav/doc-xrdy-ie-clr`
- `/j784s4-i2c-behav/doc-bf-irq`
- `/j784s4-i2c-behav/doc-bb-no-enable`
- `/j784s4-i2c-behav/doc-one-byte-per-request`
- `/j784s4-i2c-behav/doc-rdr-read-rxstat`

## j784s4-i2c-regs-test

Source: `tests/qtest/j784s4-i2c-regs-test.c`

Covers: The J784S4 I2C controllers' registers.

Cases (10):

- `/j784s4-i2c/regs/reset`
- `/j784s4-i2c/regs/access`
- `/j784s4-i2c/regs/access32`
- `/j784s4-i2c/regs/irq`
- `/j784s4-i2c/regs/soft-reset`
- `/j784s4-i2c/regs/dma`
- `/j784s4-i2c/regs/systest`
- `/j784s4-i2c/regs/hs-capable`
- `/j784s4-i2c/regs/lpsc-reset`
- `/j784s4-i2c/regs/lpsc-gate`

## j784s4-i2c-target-test

Source: `tests/qtest/j784s4-i2c-target-test.c`

Covers: The J784S4 I2C controllers' target mode.

Cases (11):

- `/j784s4-i2c/target/receive`
- `/j784s4-i2c/target/receive-overrun`
- `/j784s4-i2c/target/transmit`
- `/j784s4-i2c/target/transmit-leftover`
- `/j784s4-i2c/target/repeated-start`
- `/j784s4-i2c/target/sblock`
- `/j784s4-i2c/target/general-call`
- `/j784s4-i2c/target/not-addressed`
- `/j784s4-i2c/target/reset-releases`
- `/j784s4-i2c/target/after-stop`
- `/j784s4-i2c/target/no-clock`

## j784s4-i2c-wake-test

Source: `tests/qtest/j784s4-i2c-wake-test.c`

Covers: The J784S4 I2C controllers' idle wake-up.

Cases (4):

- `/j784s4-i2c-wake/wakeup`
- `/j784s4-i2c-wake/enables`
- `/j784s4-i2c-wake/stc`
- `/j784s4-i2c-wake/mcu-none`

## j784s4-i2c-xfer-test

Source: `tests/qtest/j784s4-i2c-xfer-test.c`

Covers: The J784S4 I2C controllers' transfer functions, on the j784s4-evm's wkup_i2c0 with its board ID EEPROM and PMIC-A.

Cases (20):

- `/j784s4-i2c/xfer/bufstat`
- `/j784s4-i2c/xfer/rx-fifo`
- `/j784s4-i2c/xfer/tx-fifo`
- `/j784s4-i2c/xfer/drain-disabled`
- `/j784s4-i2c/xfer/nack`
- `/j784s4-i2c/xfer/repeated-start-other`
- `/j784s4-i2c/xfer/disable`
- `/j784s4-i2c/xfer/ten-bit`
- `/j784s4-i2c/xfer/loopback`
- `/j784s4-i2c/xfer/linux-fifo`
- `/j784s4-i2c/xfer/uboot-probe`
- `/j784s4-i2c/xfer/access32`
- `/j784s4-i2c/xfer/sbl-nack`
- `/j784s4-i2c/xfer/srst-keeps-targets`
- `/j784s4-i2c/xfer/timing-write`
- `/j784s4-i2c/xfer/timing-read`
- `/j784s4-i2c/xfer/timing-nack`
- `/j784s4-i2c/xfer/timing-hs`
- `/j784s4-i2c/xfer/timing-scl-clock`
- `/j784s4-i2c/xfer/timing-migrate`

## j784s4-trm-12.1.3-i2c-target-test

Source: `tests/qtest/j784s4-trm-12.1.3-i2c-target-test.c`

Covers: J784S4 behaviours that no other case shows.

Cases (2):

- `/j784s4-trm-12.1.3-i2c-target/i43c/target-receive`
- `/j784s4-trm-12.1.3-i2c-target/i43c/target-transmit`

