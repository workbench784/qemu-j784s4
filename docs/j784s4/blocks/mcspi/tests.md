<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# Tests: mcspi

14 test files, 204 named test cases.

Run them all from the QEMU build directory with `make check-qtest-aarch64`, or one file with `pyvenv/bin/meson test qtest-aarch64/<name>`. An independent test (in `tests/qtest/indep/`, written from TI's documents alone) also has a strict run, `pyvenv/bin/meson test qtest-aarch64/<name>-strict`, where a disagreement with TI's documents fails the case. The cases listed are those registered under a literal name; a file may add more at run time. TRM sections are those of TI's J784S4 TRM (SPRUJ52).

## j784s4-mcspi-behav-test

Source: `tests/qtest/j784s4-mcspi-behav-test.c`

Covers: J784S4 McSPI behaviours of TRM section 12.1.5 not covered by the other McSPI tests.

Cases (16):

- `/j784s4-mcspi-behav/chconf-spienslv`
- `/j784s4-mcspi-behav/periph-tx-only`
- `/j784s4-mcspi-behav/periph-rx-only`
- `/j784s4-mcspi-behav/periph-fifo-afl`
- `/j784s4-mcspi-behav/ctrl-rx-only-end`
- `/j784s4-mcspi-behav/ctrl-switch-channel`
- `/j784s4-mcspi-behav/ctrl-tx-only-no-dma-read`
- `/j784s4-mcspi-behav/ctrl-rx-only-one-dma-write`
- `/j784s4-mcspi-behav/ctrl-force-over-reenable`
- `/j784s4-mcspi-behav/ctrl-fifo-read-after-disable`
- `/j784s4-mcspi-behav/periph-fifo-overflow`
- `/j784s4-mcspi-behav/periph-controller-clock`
- `/j784s4-mcspi-behav/ctrl-turbo-two-channels`
- `/j784s4-mcspi-behav/ctrl-sbpol-between-words`
- `/j784s4-mcspi-behav/ctrl-wcnt-reload`
- `/j784s4-mcspi-behav/periph-wcnt-reload`

## j784s4-mcspi-dma-test

Source: `tests/qtest/j784s4-mcspi-dma-test.c`

Covers: The J784S4 McSPI's DMA request lines, against TI TRM section 12.1.5.3.8 and 12.1.5.3.6.1-2.

Cases (10):

- `/j784s4-mcspi/dma/tx-plain`
- `/j784s4-mcspi/dma/rx-plain`
- `/j784s4-mcspi/dma/masked`
- `/j784s4-mcspi/dma/tx-fifo`
- `/j784s4-mcspi/dma/tx-fifo-wcnt`
- `/j784s4-mcspi/dma/rx-fifo`
- `/j784s4-mcspi/dma/irqstatus-fifo`
- `/j784s4-mcspi/dma/plain-timing`
- `/j784s4-mcspi/dma/fifo-timing`
- `/j784s4-mcspi/dma/daf-systest-reset`

## j784s4-mcspi-doc-behav-test

Source: `tests/qtest/j784s4-mcspi-doc-behav-test.c`

Covers: J784S4 McSPI behaviours of TRM section 12.1.5.1-12.1.5.3 listed in TRM 12.1.5.3 that no other McSPI test shows.

Cases (25):

- `/j784s4-mcspi-doc-behav/periph-data-lines`
- `/j784s4-mcspi-doc-behav/ctrl-own-config`
- `/j784s4-mcspi-doc-behav/ctrl-tx-only-waits`
- `/j784s4-mcspi-doc-behav/ctrl-pin34-fifo-start`
- `/j784s4-mcspi-doc-behav/ctrl-force-levels`
- `/j784s4-mcspi-doc-behav/periph-no-start-bit`
- `/j784s4-mcspi-doc-behav/periph-dma-write`
- `/j784s4-mcspi-doc-behav/periph-dma-read`
- `/j784s4-mcspi-doc-behav/periph-tx-only-rx-state`
- `/j784s4-mcspi-doc-behav/fifo-round-robin`
- `/j784s4-mcspi-doc-behav/levels-need-fifo`
- `/j784s4-mcspi-doc-behav/moa-limits`
- `/j784s4-mcspi-doc-behav/ctrl-underflow-fifo`
- `/j784s4-mcspi-doc-behav/ctrl-rx-fifo-afl`
- `/j784s4-mcspi-doc-behav/eow-fifo-only`
- `/j784s4-mcspi-doc-behav/periph-tx0-empty-per-word`
- `/j784s4-mcspi-doc-behav/periph-fifo-ael`
- `/j784s4-mcspi-doc-behav/periph-no-underflow-first`
- `/j784s4-mcspi-doc-behav/periph-wcnt0`
- `/j784s4-mcspi-doc-behav/no-source-events`
- `/j784s4-mcspi-doc-behav/clear-masked-line`
- `/j784s4-mcspi-doc-behav/ctrl-rx-full-kept`
- `/j784s4-mcspi-doc-behav/periph-tx0-empty-kept`
- `/j784s4-mcspi-doc-behav/periph-rx0-full-kept`
- `/j784s4-mcspi-doc-behav/ctrl-underflow-ch123`

## j784s4-mcspi-func-test

Source: `tests/qtest/j784s4-mcspi-func-test.c`

Covers: J784S4 McSPI functions as the initiator, against TI TRM section 12.1.5.

Cases (14):

- `/j784s4-mcspi/func/word-lengths`
- `/j784s4-mcspi/func/data-lines`
- `/j784s4-mcspi/func/start-bit`
- `/j784s4-mcspi/func/selects`
- `/j784s4-mcspi/func/scheduling`
- `/j784s4-mcspi/func/fifo-both`
- `/j784s4-mcspi/func/fifo-tx`
- `/j784s4-mcspi/func/moa`
- `/j784s4-mcspi/func/fdaa`
- `/j784s4-mcspi/func/fifo-two-channels`
- `/j784s4-mcspi/func/dma-tx`
- `/j784s4-mcspi/func/dma-rx`
- `/j784s4-mcspi/func/systest`
- `/j784s4-mcspi/func/r5-vim`

## j784s4-mcspi-mcan-clkstop-test

Source: `tests/qtest/j784s4-mcspi-mcan-clkstop-test.c`

Covers: The J784S4 clock stop handshake between MAIN PSC0 and the modules of its PD_mcanss LPSCs.

Cases (7):

- `/j784s4-mcspi-mcan-clkstop/spi/force-idle`
- `/j784s4-mcspi-mcan-clkstop/spi/force-idle-dma`
- `/j784s4-mcspi-mcan-clkstop/spi/no-idle`
- `/j784s4-mcspi-mcan-clkstop/spi/smart-idle`
- `/j784s4-mcspi-mcan-clkstop/spi/hl-idlemode`
- `/j784s4-mcspi-mcan-clkstop/spi/clockactivity`
- `/j784s4-mcspi-mcan-clkstop/mcan/psc-graceful`

## j784s4-mcspi-prog-doc-behav-test

Source: `tests/qtest/j784s4-mcspi-prog-doc-behav-test.c`

Covers: J784S4 McSPI, TRM section 12.1.5.4.

Cases (21):

- `/j784s4-mcspi-prog/init-modes`
- `/j784s4-mcspi-prog/common-sequence`
- `/j784s4-mcspi-prog/multichannel`
- `/j784s4-mcspi-prog/txrx-irq`
- `/j784s4-mcspi-prog/txrx-dma`
- `/j784s4-mcspi-prog/tx-only-irq`
- `/j784s4-mcspi-prog/tx-only-dma`
- `/j784s4-mcspi-prog/rx-only-irq`
- `/j784s4-mcspi-prog/rx-only-dma`
- `/j784s4-mcspi-prog/turbo-rx-only-irq`
- `/j784s4-mcspi-prog/turbo-rx-only-dma`
- `/j784s4-mcspi-prog/periph-rx-only`
- `/j784s4-mcspi-prog/fifo-one-direction`
- `/j784s4-mcspi-prog/fifo-txrx-wcnt`
- `/j784s4-mcspi-prog/fifo-txrx-nowcnt`
- `/j784s4-mcspi-prog/fifo-tx-only`
- `/j784s4-mcspi-prog/fifo-rx-only-wcnt`
- `/j784s4-mcspi-prog/fifo-rx-only-nowcnt`
- `/j784s4-mcspi-prog/rx-only-poll`
- `/j784s4-mcspi-prog/rx-only-irq-method`
- `/j784s4-mcspi-prog/txrx-poll`

## j784s4-mcspi-regs-test

Source: `tests/qtest/j784s4-mcspi-regs-test.c`

Covers: J784S4 McSPI registers, every instance.

Cases (5):

- `/j784s4-mcspi/regs/reset-values`
- `/j784s4-mcspi/regs/access`
- `/j784s4-mcspi/regs/irqstatus-ssb`
- `/j784s4-mcspi/regs/subword`
- `/j784s4-mcspi/regs/reserved`

## j784s4-mcspi-t2-test

Source: `tests/qtest/j784s4-mcspi-t2-test.c`

Covers: J784S4 McSPI behaviours of TRM section 12.1.5 listed in TRM 12.1.5 that the other McSPI tests do not show.

Cases (5):

- `/j784s4-mcspi-t2/force-levels`
- `/j784s4-mcspi-t2/single-no-auto-select`
- `/j784s4-mcspi-t2/force-rx-full-per-word`
- `/j784s4-mcspi-t2/autoidle`
- `/j784s4-mcspi-t2/tx-only-poll`

## j784s4-mcspi-t3-test

Source: `tests/qtest/j784s4-mcspi-t3-test.c`

Covers: J784S4 McSPI behaviours of TRM section 12.1.5 listed in TRM 12.1.5 that no other McSPI test shows.

Cases (18):

- `/j784s4-mcspi-t3/ctrl-no-tx-line`
- `/j784s4-mcspi-t3/ctrl-initiates`
- `/j784s4-mcspi-t3/ctrl-tx-only-fifo-no-rx-full`
- `/j784s4-mcspi-t3/ctrl-tx-only-fifo-no-dma-read`
- `/j784s4-mcspi-t3/ctrl-rx-only-rx-full-per-word`
- `/j784s4-mcspi-t3/ctrl-force-any-channel`
- `/j784s4-mcspi-t3/periph-tx-only-fifo-rx-full`
- `/j784s4-mcspi-t3/periph-tx-only-fifo-dma-read`
- `/j784s4-mcspi-t3/periph-rx-only-tx-empty`
- `/j784s4-mcspi-t3/periph-rx-only-dma-write`
- `/j784s4-mcspi-t3/ctrl-fifo-enable-tx-empty-ael`
- `/j784s4-mcspi-t3/ctrl-rx-only-fifo-no-tx-empty`
- `/j784s4-mcspi-t3/ctrl-no-underflow-disabled`
- `/j784s4-mcspi-t3/periph-underflow-each-word`
- `/j784s4-mcspi-t3/periph-rx-only-overflow`
- `/j784s4-mcspi-t3/periph-eow-line`
- `/j784s4-mcspi-t3/irqstatus-read-keeps`
- `/j784s4-mcspi-t3/ctrl-disable-stops-fifo`

## j784s4-mcspi-target-pdma-test

Source: `tests/qtest/j784s4-mcspi-target-pdma-test.c`

Covers: J784S4 behaviours of the McSPI target modes and the PDMA that no other qtest showed.

Cases (5):

- `/j784s4-mcspi-target-pdma/pdma/channel-counts`
- `/j784s4-mcspi-target-pdma/pdma/idle`
- `/j784s4-mcspi-target-pdma/pdma/byte-count`
- `/j784s4-mcspi-target-pdma/mcspi/target-tx-only`
- `/j784s4-mcspi-target-pdma/mcspi/target-rx-only`

## j784s4-mcspi-target-test

Source: `tests/qtest/j784s4-mcspi-target-test.c`

Covers: J784S4 McSPI target mode over the SoC's internal links.

Cases (9):

- `/j784s4-mcspi/target/basic`
- `/j784s4-mcspi/target/word-lengths`
- `/j784s4-mcspi/target/fifo`
- `/j784s4-mcspi/target/pin34`
- `/j784s4-mcspi/target/mcspi4`
- `/j784s4-mcspi/target/systest`
- `/j784s4-mcspi/target/linkdis`
- `/j784s4-mcspi/target/periph-ch123-enable`
- `/j784s4-mcspi/target/periph-fifo-underflow`

## j784s4-mcspi-timing-test

Source: `tests/qtest/j784s4-mcspi-timing-test.c`

Cases (14):

- `/j784s4-mcspi/timing/clkd`
- `/j784s4-mcspi/timing/clkg`
- `/j784s4-mcspi/timing/start-bit`
- `/j784s4-mcspi/timing/tcs`
- `/j784s4-mcspi/timing/initdly`
- `/j784s4-mcspi/timing/round-robin`
- `/j784s4-mcspi/timing/underflow`
- `/j784s4-mcspi/timing/eot`
- `/j784s4-mcspi/timing/disable-under-way`
- `/j784s4-mcspi/timing/softreset-under-way`
- `/j784s4-mcspi/timing/lpsc-reset`
- `/j784s4-mcspi/timing/ssb`
- `/j784s4-mcspi/timing/off`
- `/j784s4-mcspi/timing/vmstate`

## mcspi-indep-test

Source: `tests/qtest/indep/mcspi-indep-test.c`

Covers: Independent tests of the J784S4 McSPI modules, written from TI's documents only.

Cases (52):

- `/mcspi-indep/regs/reset-values`
- `/mcspi-indep/regs/read-only`
- `/mcspi-indep/regs/rw-masks`
- `/mcspi-indep/regs/chn-spienslv`
- `/mcspi-indep/regs/tx-readback`
- `/mcspi-indep/regs/daf-null`
- `/mcspi-indep/reset/softreset`
- `/mcspi-indep/reset/hl-softreset`
- `/mcspi-indep/reset/system-reset`
- `/mcspi-indep/reset/lpsc`
- `/mcspi-indep/irq/enable-txempty`
- `/mcspi-indep/irq/w1c`
- `/mcspi-indep/irq/line`
- `/mcspi-indep/irq/router`
- `/mcspi-indep/irq/syst-ssb`
- `/mcspi-indep/syst/lines`
- `/mcspi-indep/ctrl/txrx-poll`
- `/mcspi-indep/ctrl/pin34-force`
- `/mcspi-indep/ctrl/wordlen`
- `/mcspi-indep/ctrl/word-time`
- `/mcspi-indep/ctrl/clkg`
- `/mcspi-indep/ctrl/initdly`
- `/mcspi-indep/ctrl/tx-only`
- `/mcspi-indep/ctrl/rx-only`
- `/mcspi-indep/ctrl/rule3`
- `/mcspi-indep/ctrl/turbo`
- `/mcspi-indep/ctrl/multichannel`
- `/mcspi-indep/ctrl/no-underflow`
- `/mcspi-indep/ctrl/underflow`
- `/mcspi-indep/fifo/tx`
- `/mcspi-indep/fifo/reset-on-enable`
- `/mcspi-indep/fifo/rx-reset-on-enable`
- `/mcspi-indep/fifo/split`
- `/mcspi-indep/fifo/two-channels`
- `/mcspi-indep/fifo/eow`
- `/mcspi-indep/fifo/rx`
- `/mcspi-indep/fifo/rx-full`
- `/mcspi-indep/fifo/bytes-per-word`
- `/mcspi-indep/fifo/moa`
- `/mcspi-indep/fifo/fdaa`
- `/mcspi-indep/periph/ch123`
- `/mcspi-indep/periph/enable`
- `/mcspi-indep/link/mcu2-spi4`
- `/mcspi-indep/link/spi3-mcu1`
- `/mcspi-indep/link/overflow`
- `/mcspi-indep/link/underflow`
- `/mcspi-indep/link/spienslv`
- `/mcspi-indep/link/eow`
- `/mcspi-indep/ctrl/force-held`
- `/mcspi-indep/ctrl/force-release`
- `/mcspi-indep/ctrl/turbo-force-held`
- `/mcspi-indep/ctrl/multi-no-hold`

## ti-mcspi-test

Source: `tests/qtest/ti-mcspi-test.c`

Covers: TI McSPI on the j784s4-evm machine, driven in PIO mode as Linux's spi-omap2-mcspi does, with spi-logger targets.

Cases (5):

- `/ti-mcspi/pio-spi-logger`
- `/ti-mcspi/turbo-rx-only`
- `/ti-mcspi/rxfifo-mode-change`
- `/ti-mcspi/irq`
- `/ti-mcspi/vmstate`

