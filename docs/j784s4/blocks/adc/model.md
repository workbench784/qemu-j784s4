<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# MCU ADC

Two 12-bit successive-approximation ADCs in the MCU domain (MCU_ADC0 and MCU_ADC1), eight analogue inputs each, a
16-step sequencer, two 256-word FIFOs with DMA requests, one-shot and continuous steps and hardware triggers.
TI's J784S4 TRM (SPRUJ52), section 12.1.1; the trigger and GPI selects in CTRL_MMR are section 5.5.1.3.

## What the model does

- **Instances**: `mcu-adc0` (registers at 0x40200000) and `mcu-adc1`; interrupt MCU_ADCn_GEN_LEVEL_OUT_0 on GIC SPI
  860/861, MCU R5 VIM 6/7 and the MAIN R5F VIMs 444/445.
- **Sequencer** in virtual time at a 60 MHz sample clock (property `smpl-clk-hz`): steps walked from the lowest
  enabled one, open delay, sample delay, 2 acquisition and 13 conversion cycles per sample, averaging 1-16,
  END_OF_SEQUENCE per walk, one-shot steps clearing their enable bit.
- **Inputs**: single-ended or differential, REFN, REFP and mid-scale. Hardware steps start on a rising edge of the
  trigger chosen by CTRL_MMR MCU_ADCn_CTRL TRIG_SEL (the ADC's pin, timers, the EPWM SOCA/SOCB events), with
  preemption of a software walk.
- **FIFOs**: thresholds, overflow (the FIFO stops taking words until the ADC is disabled), underflow (reads 0),
  range check per step, the FIFO_DMA_DATA windows that pop the same FIFOs.
- **DMA**: each FIFO's request line is high while enabled and holding DMAREQLEVEL + 1 words and goes to MCU_PDMA3,
  which moves the words through UDMA (see [navss-dma](../navss-dma/model.md)).
- **Reset**: SEQUENCER_STAT shows memory init (0x20) for 512 sample clocks after reset, then MEM_INIT_DONE; an
  earlier enable waits for it. Power-down steps give no word.
- **GPI mode** (MCU_ADCn_CTRL bit 16): the eight pins read as digital inputs on WKUP_GPIO0.
- **Lazy simulation**: the sequencer catches up on each access or input change; a timer only for the next
  interrupt or DMA request, so a steady state costs nothing.

## Inputs from the command line or a board

- Per ADC: `adc-ch0`..`adc-ch7` (raw 12-bit codes) or `ain0-mv`..`ain7-mv` (millivolts against `vref-mv`, default
  1800), settable at any time: `-global ti-k3-adc.ain3-mv=900`, or `qom-set` while the guest samples.
- Board-side devices (`hw/adc/ti-k3-adc-input.c`): `ti-k3-adc-input` (a fixed voltage, `mv`) and `ti-k3-adc-ntc`
  (an NTC divider: `temp-mc`, `beta`, `r25-ohm`, `pullup-ohm`, `supply-mv`, `ntc-high`), each naming `adc` and
  `channel`:

      -device ti-k3-adc-input,id=vbat,adc=mcu-adc0,channel=0,mv=1650
      -device ti-k3-adc-ntc,id=t0,adc=mcu-adc1,channel=0,temp-mc=25000

## How to use and test it

- Source: `hw/adc/ti-k3-adc.c`, `hw/adc/ti-k3-adc-input.c`; wiring in `hw/arm/ti-j784s4.c`.
- TI's Linux drivers (ti_am335x_tscadc, ti_am335x_adc) read the inputs through IIO, with DMA.
- The qtests: [tests.md](tests.md); registers: [registers.md](registers.md); coverage and open readings:
  [status.md](status.md).

## Known limits

- No analogue side: no bias, settling, source impedance, offset or gain error; the code is exact.
- Wakeup is stored only; the ECC aggregators of the FIFO RAMs are register-level.
- The 60 MHz sample clock is fixed, not taken from the clock tree.
- Readings to confirm on hardware (averaging codes 5-7, overflow recovery, the GPI threshold, TRIG_SEL gaps):
  [status.md](status.md).
