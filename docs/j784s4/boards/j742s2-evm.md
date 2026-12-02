<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# TI J742S2 EVM (`j742s2-evm`)

The `j742s2-evm` machine models TI's J742S2 evaluation module, which carries the J742S2: the reduced J784S4 die
sold as TDA4VPE and TDA4APE. TI's J742S2 EVM shares the J784S4 EVM's board device tree, so this machine is a child
type of [`j784s4-evm`](evm.md) with the same board parts and boot paths; what changes is the die. The example
board [Rico](rico.md) is this machine plus a configuration file.

## Machine and parts

- `-M j742s2-evm`: the SoC built as its J742S2 variant (SoC property `soc-variant=1`). Compared with the J784S4 die:
  - four Cortex-A72 cores (cluster 1 is not created); the R5F cores follow from CPU 4;
  - two DDR controllers (DDRSS0/1), RAM up to 16 GiB (2 GiB at 0x8000_0000, 14 GiB at 0x8_8000_0000);
  - no SERDES2, no fourth C7x core (C71SS3): their addresses read as unmapped space.
- vCPUs: `-smp` 4 to 12, default 12. RAM 2 GiB by default; TI's firmware boot wants `-m 16G` with a memory
  backend that does not reserve its size
  (`-object memory-backend-ram,id=ram,size=16G,reserve=off -machine j742s2-evm,memory-backend=ram`).
- `part=`: `xj742s2` (default, the preproduction superset TI's EVM carries), `tda4vpe6`, `tda4ape6`, `tda4vpe4`,
  `tda4ape4`. The production parts mark the die's missing blocks in their feature fuses, and the smaller ones drop
  the GPU, SERDES0, VPAC1 or the second video codec; the table is in
  [the SoC overview](../soc/overview.md#machines-and-parts).
- WKUP JTAG_USER_ID (0x4300_0018) reads 0x2B25_0007 by default: device ID 0x2B25, package code 7 (the 27 mm
  package). TI's U-Boot names the SoC J742S2 from that package code.

## What the board carries

The J784S4 EVM's parts, at the same buses and addresses: PMIC, step-down converters, board ID EEPROM, GPIO
expanders, OSPI flashes, Ethernet PHYs, eMMC and SD slot; see [the EVM page](evm.md#what-the-board-carries). The
board ID EEPROM's name field reads `J742S2XH01EVM`. Console main_uart8 (`ttyS2`).

## Boot and run

- **Direct kernel boot,** with TI's kernel and the SDK's `k3-j742s2-evm.dtb`:

  ```
  qemu-system-aarch64 -M j742s2-evm -m 2G -nographic \
      -kernel Image -dtb k3-j742s2-evm.dtb -initrd rootfs.cpio.gz \
      -append "console=ttyS2,115200n8 earlycon"
  ```

- **Firmware boot,** TI's Processor SDK for the J742S2 (HS-FS images; TI ships no GP tiboot3 for it):
  `-M j742s2-evm,tiboot3=tiboot3-j742s2-hs-fs-evm.bin,device-type=hs-fs -m 16G` with an eMMC image whose first
  boot partition holds the SDK's `tispl.bin` and `u-boot.img`. The chain runs TI's R5 SPL (two DDR controllers),
  TF-A, OP-TEE, the A72 SPL and U-Boot, which reports "J742S2 SR1.0 HS-FS", then boots Linux on four CPUs.
  Details: [boot](../soc/boot.md).

## Tests

- qtest `j742s2-evm-test`: JTAG_USER_ID, the CPU count, the DDR controllers, the absent blocks, the parts and the
  refusal of a part from another set ([board tests](tests.md#j742s2-evm-test)).
- Functional tests `tests/functional/aarch64/test_j742s2_evm.py` (TI's kernel to the shell, four CPUs online,
  JTAG_USER_ID read from Linux) and `test_j742s2_evm_tiboot3.py` (the full HS-FS chain to the Linux shell).

## Limits

- CPSW9G keeps eight MAC ports; the data sheet's limit of four is a pin-mux matter for the board, and nothing gives
  the unused ports' register behaviour.
- PCIe2/3, RTI watchdogs 4-7 and the C7x core 3 self-test block stay as on the J784S4: TI's documents do not say
  what their addresses do on the reduced die.
- The system controller keeps the J784S4 device and clock tables (TI's U-Boot uses the same for the J742S2); a
  request to start a core of the missing A72 cluster is accepted and starts nothing.
- The 27 mm package's smaller ball set is not modelled: pad configuration is the J784S4's.

## Source

`hw/arm/j784s4-j742s2-evm.c` (machine); the variant in `hw/arm/ti-j784s4.c` (`soc-variant`); the base in
`hw/arm/j784s4-evm.c`.
