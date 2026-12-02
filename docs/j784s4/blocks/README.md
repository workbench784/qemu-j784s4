<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Blocks of the J784S4 model

One folder per block of TI's J784S4 / TDA4VP88 family as the QEMU model groups them. Each folder holds:

- `model.md`: what the hardware is, what the model does and does not do, how to use and test it (hand-written).
- `registers.md`: every register of TI's register workbook for the block, with its modelling status (generated).
- `tests.md`: the qtests that show the block's behaviour, by file and case (generated).
- `status.md`: register coverage against TI's J784S4 TRM (SPRUJ52) and the readings still to make on real hardware
  (generated).

**Reading `status.md`.** Captured: a register modelled fully or partly. A documented behaviour is one thing TI's TRM says
the block does; covered: a qtest shows it. An open reading is a place where the model rests on a value TI does not
state outright, marked in the source by a `HW-VERIFY` comment: the area in brackets after the word, then
`: <what the model assumes>; TI: <what TI says, or that it is silent>; check: <how to read it on a board>`.
Its id is the area and the first 8 hex digits of the SHA-1 of the assumption: find it with
`git grep -F 'HW-VERIFY'` and the area and names listed. In each reading, "read" names the addresses and registers to
read on a board, "model" the names and values the model uses; `-` means none are named.

For the SoC as a whole (structure, memory map, boot, interrupts, sources) see [../soc/overview.md](../soc/overview.md).

## Cores and compute

| Block | What it covers |
|---|---|
| [a72-compute](a72-compute/model.md) | The eight Cortex-A72 cores in two clusters, their EL3/EL2 setup and PMU |
| [r5f](r5f/model.md) | The MCU and MAIN Cortex-R5F clusters, their TCMs, VIMs and boot |
| [c7x](c7x/model.md) | The four C7x DSPs as the A72s see them: memories, boot and messaging stand-ins |
| [msmc](msmc/model.md) | The Multicore Shared Memory Controller: on-chip SRAM and its configuration |
| [interconnect](interconnect/model.md) | The CBASS bus fabric: error reporting, QoS, firewalls and address windows |
| [ddrss](ddrss/model.md) | The four LPDDR4 DDR subsystems and their controllers |

## System control, security and safety

| Block | What it covers |
|---|---|
| [dmsc-security](dmsc-security/model.md) | The system controller's TISCI services, secure proxies, boot certificates, crypto accelerators |
| [clocks-reset-power](clocks-reset-power/model.md) | PLLs, power/sleep controllers (PSC/LPSC), reset sources, control MMRs |
| [interrupts](interrupts/model.md) | GIC-500, interrupt routers, aggregators and the compute cluster event controller |
| [safety](safety/model.md) | ESMs, watchdogs, clock comparators, self-tests, ECC aggregators, voltage and temperature monitors |
| [debug](debug/model.md) | Debug and trace subsystem registers |
| [timesync](timesync/model.md) | The global timebase counter and the time-sync routing |
| [timers](timers/model.md) | The general-purpose DM timers of the MAIN and MCU domains |
| [rat-pvu](rat-pvu/model.md) | Address translation: each R5F's RAT and the NAVSS PVUs |
| [ipc](ipc/model.md) | The mailboxes and the hardware spinlock |

## Data movement

| Block | What it covers |
|---|---|
| [navss-dma](navss-dma/model.md) | The MAIN and MCU NAVSS: UDMA, ring accelerators, PSI-L, packet DMA, DRU |

## Peripherals

| Block | What it covers |
|---|---|
| [uart](uart/model.md) | The UARTs of the WKUP, MCU and MAIN domains |
| [i2c-i3c](i2c-i3c/model.md) | The I2C controllers and the I3C controller |
| [mcspi](mcspi/model.md) | The eleven McSPI controllers |
| [mcan](mcan/model.md) | The twenty MCAN (CAN FD) controllers |
| [gpio](gpio/model.md) | The GPIO modules and their interrupt routing |
| [adc](adc/model.md) | The two MCU ADCs and their DMA path |
| [epwm-ecap-eqep](epwm-ecap-eqep/model.md) | PWM generators, capture and quadrature encoder modules |
| [mmc](mmc/model.md) | The eMMC and SD host controllers |
| [ospi-fss](ospi-fss/model.md) | The two OSPI controllers, their flash subsystem and flashes |
| [ufs](ufs/model.md) | The UFS host controller |
| [cpsw](cpsw/model.md) | The Ethernet switches: MCU CPSW2G, MAIN CPSW and CPSW9G |
| [pcie-usb-serdes](pcie-usb-serdes/model.md) | PCIe, USB and the SERDES lanes they share |
| [audio](audio/model.md) | McASP serial audio ports and the audio tracking logic |
| [periph-misc](periph-misc/model.md) | Behaviours that span blocks: GPIO events, SD error recovery, clock comparators, self-tests |

## Vision, display and media

| Block | What it covers |
|---|---|
| [vpac](vpac/model.md) | The vision pre-processing accelerators VPAC0 and VPAC1 |
| [dmpac](dmpac/model.md) | The depth and motion accelerator (optical flow, stereo) |
| [camera](camera/model.md) | CSI-2 receivers and transmitters, the D-PHYs, capture |
| [dss](dss/model.md) | The display subsystem, DSI and DisplayPort transmitters |
| [gpu-codec](gpu-codec/model.md) | The GPU wrapper and the two video codecs |
