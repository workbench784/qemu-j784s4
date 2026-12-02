<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Safety and diagnostics

The J784S4's functional-safety blocks watch the SoC and report faults: the error signaling modules (ESM) collect
error events and drive the error pins, ECC aggregators gather memory and interconnect ECC errors, PBIST and LBIST
self-test memories and logic, the DCC compares two clocks, the MCRC computes CRC signatures, timeout gaskets end
transactions to a hung target, and the power-OK monitors watch the supplies. See TI's J784S4 TRM (SPRUJ52),
sections 12.10 (12.10.1 DCC, 12.10.2 ESM, 12.10.3 MCRC, 12.10.5 PBIST, 12.10.6 ECC aggregator), 3.2.7 (timeout
gaskets), 5.5.14.3 (error chain) and 13.3.7 (debug power-AP bridge).

## What the model does

The aim: boot code and safety libraries that run TI's diagnostics on the R5F and A72 cores see the results TI
documents and do not hang; faults can be injected so error paths can be exercised.

- **ESM:** WKUP_ESM0, MCU_ESM0 and ESM0, one input per event (level groups follow the line, pulse groups latch an
  edge), priorities, enables, raw and masked status, the error-pin state machine with its minimum time interval
  counted on the ESM clock (167 MHz for WKUP and MCU, 125 MHz for MAIN), forced error by the pin key, soft reset,
  warm reset keeping the pin logic. The chain ESM0 -> MCU_ESM0 event 95 -> WKUP_ESM0 event 63 -> MCU and SoC
  safety error pins, which the EVM connects to the PMIC's error inputs. Outputs to the GIC (INTID 32-34) and to
  the R5F VIMs. PWM pin mode is stored only.
- **ECC aggregators:** every instance in TI's register workbook (R5F cores, MSRAM, NAVSS, MSMC, C7x, compute
  cluster wraps, CSI RX and others), with their endpoints as TI lists them: ECC wrapper or interconnect checker,
  inject-only or with error capture. Status and enable registers, interrupt outputs to the ESMs, EOI re-pulse.
  Injection through `ECC_CTRL` / the interconnect force bits sets the endpoint's counts and status; on the MCU
  MSRAM the next read of the targeted row reports the error and, for a double-bit error, returns flipped data.
  The R5F aggregators hand injections to the core's VIM and event bus.
- **PBIST:** 17 workbook instances plus the compute-cluster ones above 4 GiB. With `PACT` clear nothing gets
  through. The positive ROM test passes; TI's ROM programs give TI's MISR; TI's failure-insertion program fails
  with TI's expected result. Done interrupt to the MCU R5F VIMs. The run ends at once.
- **LBIST:** the MCU instance and the 20 MAIN ones in CTRL_MMR0. A run with all `BIST_RUN` bits set lasts
  `lbist-run-ns` (10 us), then sets `BIST_DONE` and reads the instance's TRM-expected MISR. POST status in the
  WKUP CTRL_MMR reports MCU LBIST and PBIST done and passed, as boot code checks.
- **DCC:** DCC0-9 and MCU_DCC0-2 count both clocks in virtual time on the sources the clock-select registers pick
  (PLL outputs and system clocks read from the PLL model, the oscillators); single shot and continuous modes,
  errors, error count, the capture FIFOs; done and error interrupts to the GIC, the R5F VIMs and the ESMs.
- **MCRC64:** NAVSS0 and MCU_NAVSS0 instances; CRC64 signatures in full-CPU, semi-CPU and AUTO modes, pattern and
  sector counters, compare with `CRC_REG`, underrun and overrun, timeout counters, interrupts and DMA request
  pulses.
- **Timeout gaskets (STOG / MCU_TIMEOUT_64B):** 13 gaskets and 3 VBUSP source safety gaskets at TI's addresses,
  each guarding the target window TI's table names: enable, flush, timeout, error capture and service counts,
  error events to the ESMs.
- **Power-OK monitors:** registers in the WKUP CTRL_MMR; a supply fault set by the SoC property
  `pok-<supply>=uv|ov` raises the POK's WKUP_ESM0 event when enabled.
- **WKUP_DDPA0:** the debug power-AP request bridge, its request, acknowledge and interrupt registers.
- **Registers:** every register of the safety sheets with TI's reset and per-field access; reserved offsets read
  0 and log a guest error; unmodelled functions are logged once under `-d unimp`.

**QEMU properties:** `clock-hz` (ESM and MCRC functional clock), `inject-event` on each ESM (raise an event from
QMP: `qom-set /machine/soc/esm0 inject-event <n>`), `lbist-run-ns`, `pok-<supply>` on the SoC.

**Not modelled:** real memory or logic testing (no PBIST instruction runs; PBIST and LBIST results are TI's
documented ones), DCC synchroniser delays and jitter, MCRC data trace, ESM PWM mode, power-OK voltages and
thresholds (a state per supply), ECC on RAMs other than the MCU MSRAM and the LUTs that own a hook, routes to
blocks the model lacks (C7x CLEC event inputs, the UDMASS INTAs' level inputs, the TIFS/HSM interrupt controller),
the debug power-AP itself (no DAP in QEMU).

## How to use and test it

- Created by the J784S4 SoC (`hw/arm/ti-j784s4.c`: `ti_j784s4_realize_safety()`, `ti_j784s4_realize_esm()`,
  `ti_j784s4_realize_stog()`, `ti_j784s4_realize_ddpa()`).
- Device types and sources: `ti-k3-pbist`, `ti-k3-lbist`, `ti-k3-dcc`, `ti-k3-mcrc`, `ti-k3-ecc-aggr` in
  `hw/misc/ti-k3-safety.c` (tables `hw/misc/ti-k3-safety-regs.c.inc`, `hw/misc/ti-k3-ecc-endpoints.c.inc`,
  `hw/misc/ti-k3-pbist-rom.c.inc`); the ESM in `hw/misc/ti-k3-esm.c`; the gaskets in `hw/misc/ti-k3-stog.c`;
  the bridge in `hw/misc/ti-k3-ddpa.c`; the interrupt wiring in `hw/arm/ti-j784s4-safety-irqs.c.inc` and the DCC
  clock sources in `hw/arm/ti-j784s4-dcc-clk.c.inc`.
- Qtests: `j784s4-safety-test`, `j784s4-esm-test`, `j784s4-pbist-test`, `j784s4-eccaggr-inj-test`,
  `j784s4-stog-test` and more: [tests.md](tests.md). Registers: [registers.md](registers.md). Coverage and the
  open readings: [status.md](status.md).

## Known limits and open readings

- PBIST and LBIST only report the outcomes TI documents; a program TI gives no result for passes.
- The MCRC bit order of the compression is the model's reading; TI gives no test vector.
- An error reaching the SoC safety pin resets the whole machine, as the model has no MAIN-only reset.
- Many details rest on the model's reading where TI is silent (ECC endpoint counts on status writes, the LBIST
  run time, pulse versus level of done outputs, MCU-domain placement of one aggregator). They are listed with
  the register reads that would settle them in [status.md](status.md).
