<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# R5F subsystems

Four dual-core Arm Cortex-R5F clusters: MCU_R5FSS0 in the MCU (safety) island and R5FSS0-2 in the MAIN domain.
Each pair runs split (two independent cores) or in lockstep (the second core checks the first), with tightly
coupled memories (ATCM, BTCM), a vectored interrupt manager (VIM) and a region address translator (RAT) per core.
TI's J784S4 TRM (SPRUJ52), section 6.3 (6.3.2 the subsystem, 6.3.3 the VIM, 6.3.4 the RAT).

## Instances

| Cluster | TISCI processors | TCM windows (core 0, core 1) | MPIDR Aff1 |
|---|---|---|---|
| MCU_R5FSS0 | 0x01, 0x02 | 0x41000000, 0x41400000 | 0 |
| R5FSS0 | 0x06, 0x07 | 0x05C00000, 0x05D00000 | 1 |
| R5FSS1 | 0x08, 0x09 | 0x05E00000, 0x05F00000 | 2 |
| R5FSS2 | 0x0A, 0x0B | 0x05900000, 0x05A00000 | 3 |

## What the model does

- **Cores.** QEMU Cortex-R5F CPUs; the machine property `r5f=` chooses which run as CPUs (none, the MCU cluster,
  or all eight). A core left out still answers TISCI and keeps its TCMs reachable from the SoC.
- **Boot.** Out of reset a core is halted (CPUn_HALT, TISCI CORE_HALT) until released. The boot vector resets to
  0x41800000 (MCU) or 0x200 (MAIN); TE_INIT and NMFI_EN reach the core. TISCI SET_CONFIG sets the TCM bootstraps:
  ATCM and BTCM enable and LOCZRAMA (ATCM at 0 and BTCM at 0x41010000, or swapped).
- **TCMs.** Split: 32 KB ATCM + 32 KB BTCM per core; lockstep: core 1's TCMs stack on core 0's (64 KB + 64 KB),
  unless COMBINE_TCM_LOCKSTEP_MODE keeps them separate. A TCM not enabled is gone from the core's view but still
  reachable through the SoC window. TCMs are zeroed at reset unless MEM_INIT_DIS is set.
- **Lockstep.** Chosen at boot through SEC_MMR CLSTR_CFG and the TISCI LOCKSTEP flag where the cluster permits it;
  in lockstep core 1 is held, not run as a checker.
- **VIM** (512 inputs per core, private to its core): IRQ/FIQ mapping, priorities 0-15, enable and status
  registers, software-set raw bits, vector reads with nesting (VIC port and register modes).
- **RAT**: 16 regions over the core's 4 GB view, private to the core.
- **CCMR5** compare blocks (MCU 0x400F0000; MAIN 0x05B00000, 0x05B20000, 0x05B40000): keys, self test (passes at
  once), error forcing, with the compare-error and self-test outputs to the ESMs. No real comparison runs.
- **EVNT_BUS** (R5FSS0-2 at 0x02A2D000, 0x02A2E000, 0x02A33000; MCU at 0x4072F000): the single- and multi-bit
  error counters (saturating at 3), ESM_SET/ESM_CLR and the mask. Its events come from errors injected through the
  cores' ECC aggregators; QEMU makes no soft errors of its own.
- **ESM chain**: ESM0 -> MCU_ESM0 -> WKUP_ESM0 -> MCU_SAFETY_ERRORn, as the safety pages describe.

## How to use and test it

- `-M j784s4-evm,r5f=...`; SoC wiring in `hw/arm/ti-j784s4.c`.
- VIM `hw/intc/ti-k3-vim.c`, RAT `hw/misc/ti-rat.c`, CCMR5 `hw/misc/ti-k3-ccmr5.c`, event bus
  `hw/misc/ti-k3-r5fss-evntbus.c`; processor control in the system firmware model (`hw/misc/ti-dmsc-proc.c`).
- Many cases run a small R5F program from ATCM, since the VIM and RAT are visible only to their own core.
- The qtests: [tests.md](tests.md); registers: [registers.md](registers.md); coverage and open readings:
  [status.md](status.md).

## Known limits

- No R5F cache RAMs: the ICACHE/DCACHE test windows of the memory map have nothing behind them.
- No lockstep comparison, so no compare error comes from execution; CCMR5 self test always passes.
- The MCU R5 core/interface clock ratio is a register only; core speed has no effect.
- The R5FSS1/2 VIM and RAT addresses are taken to match R5FSS0's (TI gives no table for them).
- Debug enables are stored and read back only.
