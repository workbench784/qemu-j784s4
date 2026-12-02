<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Peripheral behaviours across blocks

This page collects behaviours of several peripherals that TI describes in its peripheral and diagnostics chapters
and that the model shows with cases of their own, beside each block's main tests: GPIO events, SD/eMMC error
recovery, the Dual Clock Comparator (DCC), and the logic and memory built-in self-tests (LBIST, PBIST). TI's J784S4
TRM (SPRUJ52), sections 12.1.2 (GPIO), 12.3.6 (MMCSD), 12.10.1 (DCC), 12.10.4 (LBIST) and 12.10.5 (PBIST). It has
no registers of its own: they are counted on the owning blocks' pages.

## What the model does

- **GPIO** (`hw/gpio/ti-k3-gpio.c`): an enabled edge makes both the pin's own event and its bank's interrupt;
  with both edges selected each change is an event; a pin event can serve as a DMA trigger through GPIOMUX_INTRTR0
  into the NAVSS INTA; a pin whose status is still set makes no new bank pulse until cleared; every listed instance
  (GPIO0/2/4/6, WKUP_GPIO0/1) behaves the same. Owner page: [../gpio/model.md](../gpio/model.md).
- **MMCSD error recovery** (`hw/sd/sdhci.c` with the TI PHY): a disabled error signal still records the error but
  keeps the line low; enabling it with a status still set raises the line at once; status enables gate which errors
  are recorded; a CMD line reset clears Command Inhibit; cutting and restoring SD bus power restarts the card. Owner
  page: [../mmc/model.md](../mmc/model.md).
- **DCC**: counters on selectable clock sources (the KEY field gates a change), single-shot and continuous modes, an
  error when the watched clock stops under a running comparator.
- **LBIST**: each module's self-test is run through its own interface; TI's entry and exit sequences (macro held in
  reset, run, BIST_DONE, exit by bist_run) are followed.
- **PBIST**: the soft-reset and default-state sequences; with PACT clear the registers read 0 and take no writes.
- DCC, LBIST and PBIST belong to the safety block: [../safety/model.md](../safety/model.md).

## How to use and test it

- Nothing to configure; the blocks are created by the SoC (`hw/arm/ti-j784s4.c`).
- Tests: [tests.md](tests.md) (two behaviour case files, 22 cases). Coverage: [status.md](status.md). This block has no register page of its own.

## Known limits

- An emulation (debugger) halt cannot be shown: QEMU stops the whole machine, so "GPIO keeps running while the CPUs
  are halted" is untestable here.
- The self-tests report results without exercising any logic or memory; a self-test's own software steps (taking an
  IP offline) are the guest's.
