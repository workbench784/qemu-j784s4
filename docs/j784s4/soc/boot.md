<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Boot

How a J784S4 starts, and the three ways the model can start it. TI's J784S4 TRM (SPRUJ52), chapter 4
(initialization): 4.2 (the boot process), 4.3 (boot mode pins), 4.5 (image format and X.509 certificates) and 4.6
(boot media).

## The chain on the chip

1. **ROM.** The security subsystem's ROM starts first, sets up the MCU PLL, default firewalls and the MCU secure
   proxy, and releases MCU R5F core 0. The MCU ROM reads the boot mode pins, loads the first image from the boot
   device, and the security ROM checks its X.509 certificate.
2. **tiboot3.bin.** One certificate wrapping the R5 SPL (loaded to MCU MSRAM at 0x41C00000), TI's security firmware
   (TIFS) and the board configuration blobs. On HS-FS and HS-SE devices TIFS has its own inner, encrypted image.
3. **R5 SPL** (TI's U-Boot on MCU R5F core 0): reads the ROM's boot data at 0x41CFDB00, waits for TIFS, sends it the
   board configuration over the secure proxy, sets up PLLs, power domains, firewalls, DDR, the PMIC and ESM, then
   loads **tispl.bin** and starts A72 core 0 through TISCI processor messages.
4. **tispl.bin** (a FIT image): TF-A (BL31), OP-TEE (BL32), the A72 U-Boot SPL, the device manager firmware and
   device trees, each behind its own certificate.
5. **TF-A, OP-TEE, A72 SPL, U-Boot, Linux.** The device manager firmware keeps running on MCU R5F core 0 and serves
   TISCI requests from the A72 side.

## Boot media

The boot mode pins appear in WKUP_DEVSTAT and MAIN_DEVSTAT. The machine property `bootmode=` (`emmc`, `sd`, `ospi`)
sets them. Modelled media: eMMC boot partition 0, an SD card's FAT partition, OSPI flash (tispl.bin at 0x80000). Not
modelled: UART, USB, PCIe, Ethernet, I2C and SPI boot.

## The three paths in the model

| Path | How | What QEMU stands in for |
|---|---|---|
| Direct Linux | `-kernel <Image> -dtb <TI's dtb>` | the ROM, all firmware: QEMU's loader starts Linux at EL2, QEMU's own PSCI, the C DMSC stand-in answers TISCI |
| Firmware | `-machine j784s4-evm,tispl=<tispl.bin>` | the ROM and the R5 SPL: QEMU loads TF-A, OP-TEE and the A72 SPL from TI's FIT; real TF-A, OP-TEE, U-Boot and Linux run |
| Full | `-machine j784s4-evm,tiboot3=<tiboot3.bin>` plus a boot medium | the ROM only: QEMU places the R5 SPL and the boot data; TI's R5 SPL runs on the modelled MCU R5F core 0 and carries the chain to Linux; TIFS is replaced by the C DMSC stand-in |

The direct path is the quickest; the full path runs the most of TI's code. With `tispl=` given, a tispl.bin on the
medium is not read.

## Secure boot

`device-type=` (`gp`, `hs-fs`, `hs-se`) sets the device type the ROM and TIFS report. On HS devices the ROM stand-in
parses each certificate (TI's ext_boot_info and related extensions), checks the image hashes and the RSA signature
(PKCS#1 v1.5 or PSS, SHA-256/384/512), and on HS-SE checks the signing key's hash against the one given with
`smpkh=`. TISCI's PROC_AUTH_BOOT does the same for later images. Files: `hw/misc/ti-k3-cert.c` (certificate parser),
`hw/misc/ti-k3-rsa.c` (public-key RSA only). Image decryption keys and real fuse keys are not part of the model.

## The R5F side

The MCU R5F cores run real code under QEMU's TCG; the MAIN R5F clusters run code when selected with `r5f=`. Their
TCMs, VIMs, RATs and resets follow TI's boot description (split or lock-step mode, core halts released by TISCI).
See [../blocks/r5f/model.md](../blocks/r5f/model.md).

## Tests

Functional tests boot each path to a Linux shell and through a reboot. The boot-related qtests (ROM data, boot
pins, certificate checks) are listed in [tests.md](tests.md) and in the dmsc-security and r5f blocks' `tests.md`.

## Known limits

- TIFS itself does not run: its services come from the C stand-in, so a security behaviour TI does not document is
  not there.
- The MCU-only boot and the boot parameter tables of TRM section 4.4 are modelled only as far as TI's SPL reads them.
