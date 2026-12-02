<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# OSPI, FSS and the flash memory subsystem

The flash subsystem (FSS) in the MCU domain connects external flash and HyperBus memory: two Octal SPI (OSPI)
controllers, a HyperBus memory controller, the FSAS with its on-the-fly AES (OTFA) and ECC stage on the FSS0 path,
and the boot-region mapping. This page also covers the GPMC's error location module (ELM). See TI's J784S4 TRM
(SPRUJ52), sections 12.3.1 (FSS), 12.3.2 (OSPI), 12.3.3 (HyperBus), 12.3.4 (GPMC) and 12.3.5 (ELM).

## What the model does

- **OSPI0** at `0x47040000` (data window `0x5_0000_0000`, GIC SPI 840) and **OSPI1** at `0x47050000` (data
  window `0x7_0000_0000`, SPI 841). Both use QEMU's Cadence OSPI model (the same IP as on Xilinx Versal) with TI's
  options: direct access on from reset, 4 GiB direct window with 1-, 2-, 4- and 8-byte accesses, indirect reads
  and writes through the trigger range, STIG commands, dummy cycles, dual-opcode octal DTR.
- **Controller behaviour:** auto hardware polling in virtual time on the reference clock (from the MCU PLL via
  the clock select), poll expiry, indirect read and write queues with watermarks and SRAM partitions, legacy SPI
  mode with its small FIFOs and device delays, reset, hold and per-device reset outputs, DMA request outputs (not
  connected on this SoC), the PHY DLL lock status, module reset from the MCU PSC.
- **Flashes:** OSPI0 an S28HS512T (64 MiB, 1S-1S-1S for Linux, 8D-8D-8D for TI's U-Boot, SFDP with the SCCR map
  and xSPI profile, its configuration registers by read/write-any-register), OSPI1 an MT25QU512A with SFDP.
  Program and erase are written back to the image.
- **FSS / FSAS:** FSS registers with the ECC error line to MCU_ESM0; boot space at `0x50000000` / `0x58000000` and
  region 0 at `0x4_0000_0000` / `0x6_0000_0000` forwarded to the controllers, the boot block following
  `MCU_FSS_CTRL`; the FSAS general registers with the ECC write-alignment check and error-capture stacks; the
  OTFA registers, its error interrupt quartet and region write protection.
- **HyperBus:** subsystem status (init done, DLL locks shortly after reset), the HyperBus controller registers
  and interrupt, module reset of the whole subsystem from its PSC module.
- **ELM0:** eight contexts compute BCH4/8/16 error locations from the syndromes the GPMC produces (Berlekamp-Massey
  and Chien search), with the location status, page mode, interrupt (GIC SPI 41 and others) and soft reset.

**QEMU properties and options:** `-drive if=mtd,index=0` backs OSPI0's flash, `index=1` OSPI1's; each a raw image
of exactly 64 MiB. Make it erased (all 0xff), e.g.
`tr '\0' '\377' < /dev/zero | head -c 64M > ospi0.img`; a zero-filled image reads as programmed zeros. Machine
properties `ospi0-flash` / `ospi1-flash` choose other flash models. The FSS takes `inject-ecc-error`,
`inject-write-error` and `inject-fsas-ecc-error` for tests.

**Not modelled:** the OTFA's AES and MAC (data passes in bypass; an encrypted image reads as ciphertext), the FSS
ECC codes on the flash (TI's document does not give the layout), PHY delay timing (every delay reads right), XIP,
CRC on the SPI lines, underflow and illegal-access detection, the EVM's SPI-NAND alternative. DAC, INDAC and STIG
transfers take no virtual time.

## How to use and test it

- Created by the J784S4 SoC (`hw/arm/ti-j784s4.c`: `ti_j784s4_realize_ospi()`, `ti_j784s4_realize_elm_gpmc()`);
  the flashes by the EVM board (`hw/arm/j784s4-evm.c`).
- Sources: `hw/ssi/xlnx-versal-ospi.c` (controller), `hw/block/m25p80.c` and `hw/block/m25p80_sfdp.c`
  (flashes), `hw/misc/ti-k3-fss.c` (FSS, FSAS, OTFA), `hw/misc/ti-k3-elm.c`, `hw/misc/ti-k3-gpmc.c`.
- Qtests: `j784s4-ospi-test`, `j784s4-ospi-behav-test`, `j784s4-fsas-test`, `j784s4-hbmc-test`,
  `j784s4-elm-gpmc-test` and more: [tests.md](tests.md). Registers: [registers.md](registers.md). Coverage:
  [status.md](status.md).
- A guest boots TI's U-Boot from an OSPI image (`bootmode=ospi`); Linux finds TI's partitions on both flashes.

## Known limits and open readings

- The flashes' SFDP tables and ID bytes past the first three are written for the model, not read from a part.
- Flash writes reach the image file on a clean exit, a VM stop or savevm; a killed QEMU may lose the last ones.
- Readings where TI is silent and the model chose (reset-output selection, indirect trigger-range rule, legacy
  FIFO depth, DMA request rules, polling timing) are marked in the source with a board check.
