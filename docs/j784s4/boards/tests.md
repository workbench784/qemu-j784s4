<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Board tests

28 test files, 158 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## am69-private-test

Source: `tests/qtest/am69-private-test.c`

Covers: The Private example board, docs/config/j7/private.cfg, a made-up board given to am69-sk as configuration only.

Cases (7):

- `/am69-private/parts`
- `/am69-private/rtc`
- `/am69-private/reset-line`
- `/am69-private/led`
- `/am69-private/power`
- `/am69-private/rtc-int`
- `/am69-private/part`

## am69-sk-test

Source: `tests/qtest/am69-sk-test.c`

Covers: The am69-sk machine.

Cases (5):

- `/am69-sk/board-eeprom`
- `/am69-sk/pmic`
- `/am69-sk/exp1-tca6416`
- `/am69-sk/exp2-tca6408`
- `/am69-sk/cam-mux`

## aquila-am69-test

Source: `tests/qtest/aquila-am69-test.c`

Covers: The aquila-am69-dev and aquila-am69-clover machines.

Cases (6):

- `/aquila-am69/hw-cfg`
- `/aquila-am69/adc1-ctrl`
- `/aquila-am69/pmic`
- `/aquila-am69/som-i2c`
- `/aquila-am69/dev-carrier`
- `/aquila-am69/clover-carrier`

## board-indep-exp-test

Source: `tests/qtest/indep/board-indep-exp-test.c`

Covers: Independent tests for the board devices, part 1.

Cases (5):

- `/board-indep/exp/address`
- `/board-indep/exp/tca6416/pair`
- `/board-indep/exp/tca6424/auto-increment`
- `/board-indep/exp/tca6424/no-increment`
- `/board-indep/exp/dts-hogs`

## board-indep-exp8-test

Source: `tests/qtest/indep/board-indep-exp8-test.c`

Covers: Independent tests for the board devices, part 6.

Cases (1):

- `/board-indep/eeprom/address-and-store`

## board-indep-phy-test

Source: `tests/qtest/indep/board-indep-phy-test.c`

Covers: Independent tests for the board devices, part 2.

Cases (1):

- `/board-indep/phy/two-phys-independent`

## board-indep-pmic-pfsm-test

Source: `tests/qtest/indep/board-indep-pmic-pfsm-test.c`

Covers: Independent tests for the board devices, part 5.

No case with a literal name.

## board-indep-pmic-test

Source: `tests/qtest/indep/board-indep-pmic-test.c`

Covers: Independent tests for the board devices, part 3.

No case with a literal name.

## board-indep-pmic-wd-test

Source: `tests/qtest/indep/board-indep-pmic-wd-test.c`

Covers: Independent tests for the board devices, part 4.

No case with a literal name.

## can-host-chardev-test

Source: `tests/qtest/can-host-chardev-test.c`

Covers: can-host-chardev, the CAN bus bridge over a chardev.

Cases (3):

- `/can-host-chardev/bridge`
- `/can-host-chardev/local`
- `/can-host-chardev/limits`

## j742s2-evm-test

Source: `tests/qtest/j742s2-evm-test.c`

Covers: The j742s2-evm machine against the j784s4-evm.

Cases (8):

- `/j742s2-evm/jtag`
- `/j742s2-evm/cpus`
- `/j742s2-evm/ddrss`
- `/j742s2-evm/blocks`
- `/j742s2-evm/part-default`
- `/j742s2-evm/parts`
- `/j742s2-evm/part-jtag-override`
- `/j742s2-evm/part-refused`

## j742s2-rico-test

Source: `tests/qtest/j742s2-rico-test.c`

Covers: The Rico example board, docs/config/j7/rico.cfg, a made-up camera board given to j742s2-evm as configuration only.

Cases (7):

- `/j742s2-rico/mux`
- `/j742s2-rico/power`
- `/j742s2-rico/fan`
- `/j742s2-rico/rtc`
- `/j742s2-rico/spi`
- `/j742s2-rico/ospi0`
- `/j742s2-rico/part`

## j784s4-board-eeprom-test

Source: `tests/qtest/j784s4-board-eeprom-test.c`

Covers: The j784s4-evm board ID EEPROM, an at24c-eeprom at wkup_i2c0 0x50, reached through the OMAP I2C registers as tps6594-test does.

Cases (6):

- `/j784s4-board-eeprom/records`
- `/j784s4-board-eeprom/board-serial`
- `/j784s4-board-eeprom/mac`
- `/j784s4-board-eeprom/write-read`
- `/j784s4-board-eeprom/drive`
- `/j784s4-board-eeprom/absent`

## j784s4-can-trcv-test

Source: `tests/qtest/j784s4-can-trcv-test.c`

Covers: A CAN transceiver and a wake-up pad, wired by gpio-wire.

Cases (6):

- `/j784s4-can-trcv/modes`
- `/j784s4-can-trcv/frames`
- `/j784s4-can-trcv/wake-pin`
- `/j784s4-can-trcv/wake-pad`
- `/j784s4-can-trcv/shared-err`
- `/j784s4-can-trcv/wired-and-bare`

## j784s4-gpio-fan-test

Source: `tests/qtest/j784s4-gpio-fan-test.c`

Covers: A fan with its supply on a SoC GPIO output and its tachometer on a SoC GPIO input, wired by gpio-wire.

Cases (5):

- `/j784s4-gpio-fan/power-off`
- `/j784s4-gpio-fan/count`
- `/j784s4-gpio-fan/pulses-per-rev`
- `/j784s4-gpio-fan/rpm-change`
- `/j784s4-gpio-fan/reset`

## j784s4-io-behav-test

Source: `tests/qtest/j784s4-io-behav-test.c`

Covers: J784S4 I/O behaviours from TI's documentation.

Cases (1):

- `/j784s4-io-behav/mcspi/tx-empty-latch`

## j784s4-kowalski-test

Source: `tests/qtest/j784s4-kowalski-test.c`

Covers: The Kowalski example board, docs/config/j7/kowalski.cfg, a made-up networked board given to j784s4-evm as configuration only.

Cases (5):

- `/j784s4-kowalski/part`
- `/j784s4-kowalski/mdio`
- `/j784s4-kowalski/i2c`
- `/j784s4-kowalski/can`
- `/j784s4-kowalski/ospi1`

## j784s4-pmic-behav-test

Source: `tests/qtest/j784s4-pmic-behav-test.c`

Covers: J784S4 EVM board.

Cases (5):

- `/j784s4-pmic/warm-reset-active`
- `/j784s4-pmic/warm-reset-mcu-only`
- `/j784s4-pmic/esm-soc-error-pulse`
- `/j784s4-pmic/to-standby-timing`
- `/j784s4-pmic/recov-cnt-threshold`

## ra8000ce-test

Source: `tests/qtest/ra8000ce-test.c`

Covers: The Epson RA8000CE RTC, reached through the OMAP I2C registers.

Cases (11):

- `/ra8000ce/reset-running`
- `/ra8000ce/power-on`
- `/ra8000ce/set-time`
- `/ra8000ce/bin`
- `/ra8000ce/address-mirrors`
- `/ra8000ce/sram-reset`
- `/ra8000ce/update-irq`
- `/ra8000ce/alarm`
- `/ra8000ce/wakeup-timer`
- `/ra8000ce/wakeup-clocks`
- `/ra8000ce/wakeup-control`

## rx6110-test

Source: `tests/qtest/rx6110-test.c`

Covers: The Epson RX6110 RTC, reached through the OMAP I2C registers.

Cases (4):

- `/rx6110/running`
- `/rx6110/linux-set-time`
- `/rx6110/battery-off`
- `/rx6110/ram-reset`

## rx8130-test

Source: `tests/qtest/rx8130-test.c`

Covers: The Epson RX8130CE RTC as the Toradex Aquila AM69 SoM has it.

Cases (10):

- `/rx8130/reset-running`
- `/rx8130/battery-off`
- `/rx8130/battery-ok-flags`
- `/rx8130/access`
- `/rx8130/set-time`
- `/rx8130/alarm`
- `/rx8130/update`
- `/rx8130/timer`
- `/rx8130/software-reset`
- `/rx8130/system-reset`

## tca6424-test

Source: `tests/qtest/tca6424-test.c`

Covers: The TCA6424 I/O expander on the j784s4-evm machine, reached through main_i2c0's OMAP I2C registers as Linux does.

Cases (8):

- `/tca6424/reset-map`
- `/tca6424/evm-exp20`
- `/tca6424/int-reset`
- `/tca6424/int-6416`
- `/tca6424/auto-increment`
- `/tca6424/polarity-inputs`
- `/tca6424/output-lines`
- `/tca6424/reserved-read-logged`

## ti-dp83867-test

Source: `tests/qtest/ti-dp83867-test.c`

Covers: TI DP83867 PHY on the J784S4 EVM, through the MCU CPSW MDIO user access channel.

Cases (1):

- `/ti-dp83867/isr-latched-link`

## tmp1075-test

Source: `tests/qtest/tmp1075-test.c`

Covers: The TI TMP1075 temperature sensor as the Toradex Aquila AM69 has it.

Cases (7):

- `/tmp1075/reset`
- `/tmp1075/access`
- `/tmp1075/conversion`
- `/tmp1075/shutdown-oneshot`
- `/tmp1075/alert-comparator`
- `/tmp1075/alert-interrupt`
- `/tmp1075/resets-carrier`

## tps389006-test

Source: `tests/qtest/tps389006-test.c`

Covers: The TI TPS389006-Q1 voltage supervisor, reached through the OMAP I2C registers.

Cases (7):

- `/tps389006/reset-values`
- `/tps389006/uv-ov-nirq`
- `/tps389006/scaling`
- `/tps389006/idle-automask`
- `/tps389006/protection`
- `/tps389006/bist-force`
- `/tps389006/pec`

## tps6287x-test

Source: `tests/qtest/tps6287x-test.c`

Covers: The TI TPS62872 / TPS62873 step-down converters, by -device on j784s4-evm's wkup_i2c0 next to the EVM's own TPS62873s at 0x40/0x43, reached through the SoC's I2C controller.

Cases (7):

- `/tps6287x/reset`
- `/tps6287x/vset`
- `/tps6287x/enable`
- `/tps6287x/current-limit`
- `/tps6287x/thermal`
- `/tps6287x/power-bad`
- `/tps6287x/reset-bit`

## tps6594-device-test

Source: `tests/qtest/tps6594-device-test.c`

Covers: A TPS6594-Q1 PMIC made from the command line, as a board given by configuration has it.

Cases (4):

- `/tps6594-device/two-buses`
- `/tps6594-device/shared-registers`
- `/tps6594-device/nint`
- `/tps6594-device/wired`

## tps6594-test

Source: `tests/qtest/tps6594-test.c`

Covers: The TPS6594-Q1 PMIC at wkup_i2c0 0x48 on the j784s4-evm machine, reached through the OMAP I2C registers.

Cases (28):

- `/tps6594/id`
- `/tps6594/write-read`
- `/tps6594/nvm-defaults`
- `/tps6594/int-w1c`
- `/tps6594/int-fsm-err`
- `/tps6594/absent-pages`
- `/tps6594/linux-regmap-reads`
- `/tps6594/rxfifo-clear`
- `/tps6594/linux-fifo-read`
- `/tps6594/linux-fifo-write`
- `/tps6594/rtc-count`
- `/tps6594/rtc-alarm-regs`
- `/tps6594/rtc-running`
- `/tps6594/esm-reset-pins`
- `/tps6594/stub-access`
- `/tps6594/esm-endrv-drv-stat`
- `/tps6594/esm-reset-cause`
- `/tps6594/int-masks-live`
- `/tps6594/fault-safe-recovery`
- `/tps6594/fsm-nsleep`
- `/tps6594/fsm-standby`
- `/tps6594/wd-trigger`
- `/tps6594/wd-qa`
- `/tps6594/gpio`
- `/tps6594/rtc-alarm-irq`
- `/tps6594/esm-pwm`
- `/tps6594/register-lock`
- `/tps6594/pfsm-rtc-alarm`

