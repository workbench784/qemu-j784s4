<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Sources

What the model is built from. The model follows TI's public documents; open-source software is read to check how
TI's own code drives the hardware, and is run as guest software in the tests. No code of TI's or of other projects is
copied into the model except where a file says so under its licence.

## TI's documents (public)

- **TI's J784S4 TRM (SPRUJ52)**, revision E: the technical reference manual, with its register workbook
  (J784S4_Registers_Public) and its appendix of interrupt, DMA event and memory map tables. Sections are cited by
  number in the block pages.
- **Data sheets:** SPRSP79 (TDA4VH, TDA4AH, TDA4VP, TDA4AP), SPRSPB4 (TDA4VPE, TDA4APE), SPRSP92 (AM69, AM69A):
  part numbers, device identity and which blocks each part carries.
- **TISCI documentation** for the J784S4 (TI's system firmware interface): device, clock, processor and resource IDs
  and message formats.
- **Board documents** of TI's J784S4 EVM and SK-AM69: board ID EEPROM layout, I/O expanders, PHYs.

## Guest and reference software (open source)

- **TI's Processor SDK Linux for J784S4**, version 11.02: Linux 6.12 with TI's patches, U-Boot, TF-A, OP-TEE,
  the boot images (tiboot3.bin, tispl.bin) and the device tree the model is tested with.
- **TI's Linux and U-Boot trees** (11.02 release): read for the drivers' register sequences (mailbox, McASP, wave5
  codec, SDHCI, CPSW, K3 remoteproc and others).
- **Mainline Linux** device trees for the J784S4 (`arch/arm64/boot/dts/ti/k3-j784s4*`): addresses and interrupt
  numbers, checked against TI's SDK device tree.
- **TF-A** and **OP-TEE OS**: the K3 platform code, run on the firmware boot path.
- **TI's MCU+ / PDK sources**: RAT, IPC and SCI client code, read for the R5F side.

## Other references

- **QEMU** upstream: the base the model is built on, including its GICv3, SDHCI, SD card, flash and CAN models.
- **The AM64x QEMU series** posted to the qemu-devel list: the mailbox and RAT models were taken from it and
  generalised.
- **Arm documentation:** Cortex-A72 and Cortex-R5 technical reference manuals, the GICv3 architecture.
- **Standards:** SD and eMMC (JEDEC), UFS host controller interface, IEEE 802.3 for the PHYs, CAN FD, RFC 8017 and RFC 5280 for the boot certificates.

## Where the model is unsure

Where TI's documents are silent or disagree, the model chooses a reading and marks it in the source file as
`HW-VERIFY`, with the check that would settle it on a board. Each block's `status.md` lists them.
