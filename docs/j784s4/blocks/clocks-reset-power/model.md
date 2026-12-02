<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Clocks, reset and power

The J784S4's device-management infrastructure: the PLLs and PLL controllers that make the SoC clocks, the
power/sleep controllers (PSCs) that switch power domains and modules on and off, the control modules (CTRL_MMR0,
MCU_CTRL_MMR0, WKUP_CTRL_MMR0) with their clock selects, reset controls, POR/POK monitors and boot pin state, and
the voltage and thermal monitor (VTM). TI's J784S4 TRM (SPRUJ52), sections 5.1 to 5.5 (5.1 control module, 5.2
power, 5.3 reset, 5.4 clocking, 5.4.8 PLLs).

## What the model does

**PLLs** (`ti-k3-pll`): MCU PLL0-2 at 0x40d00000 and the MAIN PLLs at 0x00680000 (PLL0-9, 12, 14, 16, 17, 19,
25-28), one 4 KiB slot each with its PID and read-only CFG. KICK0/KICK1 unlock a slot; writes while locked are
dropped and logged. CTRL, the dividers, HSDIV outputs and lock status behave as the software polls them; the PLLs
used at boot reset to the values TI's system firmware leaves for the chosen HFOSC0 frequency. Bypass, HSDIV gates,
HFOSC0 clock loss (switch to the 12 MHz RC clock when enabled) and PLL lock loss act on the clock rates the
model reports.

**PLL controllers** (`ti-k3-pllctrl`): WKUP_PLLCTRL0 (0x42010000) and PLLCTRL0 (0x00410000), 512 B each: PLLEN,
GOSET/GOSTAT and the SYSCLK divider.

**PSCs** (`ti-k3-psc`): WKUP_PSC0 at 0x42000000 (2 domains, 22 LPSCs), PSC0 at 0x00400000 (43 domains, 128
LPSCs) and BOLTON_PSC0 at 0x00420000 (8 domains, 27 LPSCs). PDCTL/MDCTL are stored and a PTCMD GO completes at
once (PTSTAT never stays busy). Each LPSC drives a named GPIO output `lpsc-on` that is high in Enable; the SoC
uses these to start and stop the A72 cores and the R5F cores, and to pulse module resets (SERDES, DDRSS). The A72
cores' LPSCs follow their cores, so a core started by PSCI reads Enable. A direct boot (`-kernel`, or `tispl=`
without `tiboot3=`) starts with the LPSCs TI's R5 SPL would have turned on.

**Clock tree:** the system firmware model (DMSC) holds the SoC clock tree and answers TISCI clock and device
requests from the PLL, HSDIV and CTRL_MMR mux registers, so a rate set by registers and a rate read by TISCI
agree. The timer and RTI clock selects (TIMERn_CLKSEL, MCU_TIMERn_CLKSEL, WWDn_CLKSEL) change the clock the
timers and watchdogs count. Other clocks do not slow or stop QEMU devices.

**CTRL_MMRs** (`ti-k3-ctrlmmr`): CTRL_MMR0 at 0x00100000, MCU_CTRL_MMR0 at 0x40f00000, WKUP_CTRL_MMR0 at
0x43000000. The kick lock per partition (KICK0 0x68ef3490, KICK1 0xd172bc5a) with lock-error interrupts; the
Proxy0/Proxy1 views of each 16 KiB partition; JTAGID (J784S4 SR1.0); DEVSTAT from the boot pins (`bootmode=`, or
the image the machine was given); pad configuration with its reset values and wake bits; Ethernet port mode,
SERDES lane selects and clock selects and dividers as stored registers with the sheet's resets; eFuse-loaded
registers from the `efuse=` property; MTOG control registers (see the interconnect page); the POR module and
the POK voltage monitors, with their interrupts to the ESMs.

**Reset:** MAIN-domain resets (the PORz pin through the PMIC, SW_MAIN_POR, SW_MAIN_WARMRST, RESET_REQz) reset
every MAIN block and keep the MCU and WKUP domains (MCU R5F, DMSC, MCU/WKUP devices, ESMs with their latched
faults, the PMIC). RESET_SRC_STAT records the cause; MAIN_PORZ_LATCHED and MAIN_RESETZ_LATCHED are levels to the
MCU R5F; the ISO_DONE_Z hold and timeout are modelled; RESETSTATz and MCU_RESETSTATz are GPIO outputs of the SoC.
The read-only SoC property `domain-map` lists which child is MAIN. A thermal max-temperature alert is a warm reset.

**Low-power modes:** TISCI PREPARE_SLEEP/ENTER_SLEEP and PSCI SYSTEM_SUSPEND suspend the machine; the PMIC's
retention and wake paths (RTC alarm, LP_WKUP pins), I/O isolation and WKUP pad wake events are modelled; the DMSC
property `lpm-mode` picks the mode (default 5, as TI's PM configuration).

**VTM** (`ti-k3-vtm`): WKUP_VTM0, VTM_CFG1 at 0x42040000 and VTM_CFG2 at 0x42050000; 7 sensors, 3 voltage
domains. Temperatures are QOM properties (`temperature`, `temperature0`..`temperature7`, milli-Celsius,
default 45000, settable at run time). Conversions run on the sensor clock in single or continuous mode; the
threshold alerts go to the GIC (SPI 904-906), WKUP_ESM0 and the R5F VIMs; the eFuse fields are properties. Its
ECC aggregator at 0x42810000 is the safety block's.

**COMPUTE_CLUSTERHP0_CC** (`ti-k3-cc-cfg`, 0x4d21000000): the revision registers and the stored control bits
TI's U-Boot writes for an erratum workaround.

## Machine properties that matter here

`bootmode=`, `tiboot3=`, `tispl=` (DEVSTAT and the boot start state), `efuse=`, `psc-gate=` (off by default: every
device answers whatever its LPSC; log: such accesses are traced; on: gated as on silicon), `ctrlmmr-lock=`
(on: every partition locked at reset until kicked),
`hfosc0-stopped`, `mcu-r5f=` and `r5f=` (which cores run TI's code), `pmic-rtc-running`.

## Not modelled

- No clock gates or rates reach QEMU devices other than the timers and watchdogs; a module still answers with
  its LPSC off unless `psc-gate` is on.
- PLL spread spectrum, calibration and HSDIV sync are stored only; no lock time beyond what software polls.
- The analogue side of the VTM (trims, noise, settling).
- DeepSleep fields, the isolation hardware itself, WKUP_TIFS0 and HSM interrupts.
- What the compute cluster's control bits do (debug clocks, PBIST repair).

## Source and tests

QEMU tree: `hw/misc/ti-k3-pll.c`, `hw/misc/ti-k3-pllctrl.c`, `hw/misc/ti-k3-psc.c`, `hw/misc/ti-k3-ctrlmmr.c`,
`hw/misc/ti-k3-vtm.c`, `hw/misc/ti-k3-cc-cfg.c`, `hw/misc/ti-k3-pad-wake.c`, `hw/arm/ti-j784s4-lpm.c`, the DMSC's
clock and PSC parts (`hw/misc/ti-dmsc-j784s4-clk.c`, `hw/misc/ti-dmsc-j784s4-psc.c`), the PMIC
(`hw/misc/tps6594.c`) and the wiring in `hw/arm/ti-j784s4.c`.

- [tests.md](tests.md): the qtests and what each shows (PLL/PSC, clock tree, CTRL_MMR, main reset, POK, VTM,
  sleep).
- [registers.md](registers.md): every register and its model status.
- [status.md](status.md): coverage and the open real-hardware readings.

## Known limits and open readings

The model rests on readings where the TRM is silent: which MAIN blocks a MAIN reset clears and whether DDR and
MSMC keep their contents (the model keeps them), MAIN_POR_TO_CTRL's eFuse reset (taken as 0), the latches as
levels that fall with the MAIN reset, the VTM's second reference clock (12.5 MHz) and one-sample-period
conversion, PSC GO completing at once, and WKUP pad state after an I/O-only sleep. Each is listed with the
registers to read in [status.md](status.md).
