<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: ospi-fss

13 test files, 90 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## fss-indep-test

Source: `tests/qtest/indep/fss-indep-test.c`

Covers: Independent tests of the J784S4 MCU_FSS0 FSAS and HyperBus blocks, written from TI's documents only.

No case with a literal name.

## j784s4-elm-gpmc-test

Source: `tests/qtest/j784s4-elm-gpmc-test.c`

Cases (9):

- `/j784s4/elm/reset`
- `/j784s4/elm/masks`
- `/j784s4/elm/softreset`
- `/j784s4/elm/module-reset`
- `/j784s4/elm/continuous`
- `/j784s4/elm/gic-line`
- `/j784s4/elm/bch4`
- `/j784s4/elm/page`
- `/j784s4/elm/bch16-full`

## j784s4-fsas-test

Source: `tests/qtest/j784s4-fsas-test.c`

Covers: J784S4 MCU_FSS0_FSAS_0 register behaviours.

Cases (5):

- `/j784s4-fsas/otfa/readonly`
- `/j784s4-fsas/otfa/stored`
- `/j784s4-fsas/otfa/irq`
- `/j784s4-fsas/genregs/ecc-stack`
- `/j784s4-fsas/genregs/ecc-read-capture`

## j784s4-fss-doc-behav-test

Source: `tests/qtest/j784s4-fss-doc-behav-test.c`

Covers: TI J784S4 MCU_FSS0, behaviours of TRM 12.3.1 not shown by the area's other cases.

Cases (5):

- `/j784s4-fss-doc-behav/xip`
- `/j784s4-fss-doc-behav/two-paths`
- `/j784s4-fss-doc-behav/block-copy`
- `/j784s4-fss-doc-behav/interface-power`
- `/j784s4-fss-doc-behav/interface-power-off`

## j784s4-gpmc-test

Source: `tests/qtest/j784s4-gpmc-test.c`

Cases (17):

- `/j784s4/gpmc/reset`
- `/j784s4/gpmc/masks`
- `/j784s4/gpmc/decode`
- `/j784s4/gpmc/wait`
- `/j784s4/gpmc/gic-line`
- `/j784s4/gpmc/wp`
- `/j784s4/gpmc/timeout`
- `/j784s4/gpmc/hamming`
- `/j784s4/gpmc/hamming16`
- `/j784s4/gpmc/bch-ti`
- `/j784s4/gpmc/bch-encode`
- `/j784s4/gpmc/bch-elm`
- `/j784s4/gpmc/bch-swdata`
- `/j784s4/gpmc/prefetch`
- `/j784s4/gpmc/posting`
- `/j784s4/gpmc/softreset`
- `/j784s4/gpmc/module-reset`

## j784s4-hbmc-test

Source: `tests/qtest/j784s4-hbmc-test.c`

Covers: J784S4 HyperBus controller interrupt.

Cases (11):

- `/j784s4/hbmc/enable`
- `/j784s4/hbmc/polarity`
- `/j784s4/hbmc/module-reset`
- `/j784s4/hbmc/reset-values`
- `/j784s4/hbmc/access`
- `/j784s4/hbmc/memory`
- `/j784s4/hbmc/mbar-csr`
- `/j784s4/hbmc/no-memory`
- `/j784s4/hbmc/crt`
- `/j784s4/hbmc/loopback-wp`
- `/j784s4/hbmc/module-reset-core`

## j784s4-ospi-behav-test

Source: `tests/qtest/j784s4-ospi-behav-test.c`

Covers: TI J784S4 OSPI0/OSPI1 and the FSS around them, by behaviour.

Cases (26):

- `/j784s4-ospi-behav/reset`
- `/j784s4-ospi-behav/read-partition-watermark`
- `/j784s4-ospi-behav/read-queue`
- `/j784s4-ospi-behav/write-pages-queue`
- `/j784s4-ospi-behav/polling-time`
- `/j784s4-ospi-behav/dma-requests`
- `/j784s4-ospi-behav/legacy`
- `/j784s4-ospi-behav/dev-delay`
- `/j784s4-ospi-behav/reset-pin-select`
- `/j784s4-ospi-behav/range-edge-split`
- `/j784s4-ospi-behav/pins-in`
- `/j784s4-ospi-behav/reset-pin`
- `/j784s4-ospi-behav/reset-cancels-program`
- `/j784s4-ospi-behav/hold-pin`
- `/j784s4-ospi-behav/reset-dq3`
- `/j784s4-ospi-behav/polling-wel`
- `/j784s4-ospi-behav/hold-transfer`
- `/j784s4-ospi-behav/flash-ospi1`
- `/j784s4-ospi-behav/fss`
- `/j784s4-ospi-behav/fsas`
- `/j784s4-ospi-behav/polling-bit-index`
- `/j784s4-ospi-behav/baud-divisor`
- `/j784s4-ospi-behav/wp-pin`
- `/j784s4-ospi-behav/fss0-boot-block`
- `/j784s4-ospi-behav/fss-r5-routes`
- `/j784s4-ospi-behav/wrap-regs`

## j784s4-ospi-doc-behav-test

Source: `tests/qtest/j784s4-ospi-doc-behav-test.c`

No case with a literal name.

## j784s4-ospi-doc-behav2-test

Source: `tests/qtest/j784s4-ospi-doc-behav2-test.c`

No case with a literal name.

## j784s4-ospi-test

Source: `tests/qtest/j784s4-ospi-test.c`

Covers: The TI J784S4 EVM's OSPI controllers and their flashes.

Cases (12):

- `/j784s4-ospi/stig-dac-indac-persistence`
- `/j784s4-ospi/no-drive`
- `/j784s4-ospi/s28hs512t-8d-8d-8d`
- `/j784s4-ospi/s28hs512t-8d-latency`
- `/j784s4-ospi/s28hs512t-8d-reg-latency`
- `/j784s4-ospi/s28hs01gt`
- `/j784s4-ospi/mt35xu01g`
- `/j784s4-ospi/sync-stop-exit`
- `/j784s4-ospi/sync-cs-held-bulk-erases`
- `/j784s4-ospi/sync-savevm`
- `/j784s4-ospi/sync-stopped-quit`
- `/j784s4-ospi/sync-savevm-stopped`

## j784s4-otfa-behav-test

Source: `tests/qtest/j784s4-otfa-behav-test.c`

Covers: TI J784S4 MCU_FSS0_FSAS_0 OTFA, by behaviour.

Cases (5):

- `/j784s4-otfa-behav/irq`
- `/j784s4-otfa-behav/r5-routes`
- `/j784s4-otfa-behav/bypass`
- `/j784s4-otfa-behav/write-protect`
- `/j784s4-otfa-behav/status`

## j784s4-trm-12.3.2-ospi-test

Source: `tests/qtest/j784s4-trm-12.3.2-ospi-test.c`

No case with a literal name.

## ospi-indep-test

Source: `tests/qtest/indep/ospi-indep-test.c`

Covers: Independent tests of the J784S4 MCU_FSS0 OSPI0 and OSPI1 controllers with TI's FSS wrapper, written from TI's documents only.

No case with a literal name.

