<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# TI SK-AM69 starter kit (`am69-sk`)

The `am69-sk` machine models TI's SK-AM69 starter kit, an AM69 (J784S4 die) board. It is a child type of
[`j784s4-evm`](evm.md): every EVM property and boot path works the same; the differences below follow TI's
`k3-am69-sk.dts`. The example board [Private](private.md) is this machine plus a configuration file.

## Machine and parts

- `-M am69-sk`: eight Cortex-A72 cores, RAM 4 GiB by default in the device tree's two banks (0x8000_0000 and
  0x8_8000_0000). The board's full 32 GiB needs `-m 32G` with a memory backend that does not reserve its size:

  ```
  -object memory-backend-ram,id=ram,size=32G,reserve=off -machine am69-sk,memory-backend=ram
  ```

- `part=`: the AM69 set, `tda4vh88` (default), `am69a98`, `am69a78`, `am6958`. The AM69 parts drop UFS0, and the
  smaller ones the GPU, C7x cores and VPACs; the table is in [the SoC overview](../soc/overview.md#machines-and-parts).

## What the board carries

| Where | Part | Chip page |
|---|---|---|
| wkup_i2c0 0x48, nINT to wkup_gpio0 line 83 | TPS6594 PMIC-A | [tps6594](../chips/tps6594.md) |
| wkup_i2c0 0x40, 0x43 | TPS62873 step-down converters | [tps6287x](../chips/tps6287x.md) |
| wkup_i2c0 0x51 | Board ID EEPROM, 64 KiB (AT24C512C), TI's K3 records, name `AM69-SK`; nothing at 0x50 | [eeprom-24cxx](../chips/eeprom-24cxx.md) |
| main_i2c0 0x21 (`/machine/exp1`) | TCA6416 GPIO expander; line 2 powers the SD slot | [tca6416](../chips/tca6416.md) |
| main_i2c1 0x21 (`/machine/exp2`) | TCA6408 GPIO expander | [tca6416](../chips/tca6416.md) |
| main_i2c1 0x70 (`/machine/cam-mux`) | PCA9543 two-channel I2C mux for the camera connectors | [pca9543](../chips/pca9543.md) |
| OSPI0 CS0 | NOR flash, the EVM's S28HS512T (TI's tree names no part; `ospi0-flash=` changes it) | [ospi-flash](../chips/ospi-flash.md) |
| MCU CPSW2G port 1, MDIO 0 | DP83867 Ethernet PHY | [dp83867](../chips/dp83867.md) |
| main_sdhci0, main_sdhci1 | eMMC (`-drive if=sd,index=0`), micro SD (`-drive if=sd,index=1`) | [mmc block](../blocks/mmc/model.md) |

Not on this board, so not created: the EVM's TCA6424 at main_i2c0 0x22, its TCA6408s on main_i2c3-5 and the
OSPI1 flash. The console is main_uart8 (`ttyS2`), as on the EVM.

## Boot and run

TI's Linux with the SK's own device tree, from TI's Processor SDK Linux for the J784S4 (its root file system
carries `k3-am69-sk.dtb`):

```
qemu-system-aarch64 -M am69-sk -m 4G -nographic \
    -kernel Image -dtb k3-am69-sk.dtb -initrd rootfs.cpio.gz \
    -append "console=ttyS2,115200n8 earlycon" \
    -drive if=sd,index=0,file=emmc.img,format=raw \
    -drive if=sd,index=1,file=sd.img,format=raw \
    -nic user
```

Linux binds the EEPROM (`at24`), both expanders (`pca953x`) and the mux (`pca954x`), finds the eMMC and SD card,
and brings up eth0 on the MCU port. The firmware path (`tiboot3=`, `tispl=`) is the EVM's ([boot](../soc/boot.md));
TI's U-Boot for the SK has not been run on the model.

## Tests

- qtest `am69-sk-test`: the EEPROM's records and size at 0x51 (0x50 silent), the PMIC, TCA6416 reset values and
  register pairs, TCA6408, PCA9543 control ([board tests](tests.md#am69-sk-test)). The parts are covered by the
  SoC's `j784s4-tda4vp88-test` (`am69-parts`).
- Functional test `tests/functional/aarch64/test_am69_sk.py`: TI's kernel to the shell with the drivers above bound,
  an ext4 file system on the SD card mounted and read, DHCP and ping on eth0.

## Limits

- Left over from the EVM and harmless (the SK's tree enables neither MAC): the PHYs of main CPSW1 and CPSW9G.
- Not modelled: PCIe, USB, DisplayPort, the MCANs' transceivers, the parts on mcu_i2c0/1, the expanders' INT pins.
- The OSPI0 flash part and the EEPROM's record values are the EVM's; TI's documents do not give the SK's.

## Source

`hw/arm/j784s4-am69-sk.c`; the base in `hw/arm/j784s4-evm.c`.
