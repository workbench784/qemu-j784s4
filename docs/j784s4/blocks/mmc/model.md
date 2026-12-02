<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# MMC/SD (MMCSD0, MMCSD1)

The J784S4 has two MMC/SD host controllers: MMCSD0 for an 8-bit eMMC 5.1 device at 1.8 V, and MMCSD1 for a 4-bit
SD card slot. Each pairs an SD Host Controller (version 4.10, with a command queueing engine) with a TI subsystem
window that configures the host and drives the pad PHY (calibration, DLL, tap delays). TI's J784S4 TRM (SPRUJ52),
section 12.3.6.

## What the model does

| Instance | Host | SS/PHY window | GIC SPI | Card on `j784s4-evm` |
|---|---|---|---|---|
| MMCSD0 (`main_sdhci0`) | 0x04F80000 | 0x04F88000 (0x400) | 3 | `-drive if=sd,index=0` becomes an eMMC 5.1 |
| MMCSD1 (`main_sdhci1`) | 0x04FB0000 | 0x04FB8000 (0x400) | 4 | `-drive if=sd,index=1` becomes an SD card |

Host:
- QEMU's SDHCI with the TI extensions switched on (property `ti-k3`): version register 1004h, SDMA and ADMA2 with
  64-bit addressing, and Host Version 4 mode (64-bit addressing, 128-bit ADMA2 descriptors, the 26-bit length mode,
  ADMA3). TI's Linux and U-Boot never enable version 4 mode and run the host as a 3.00 host; both paths work.
- Capabilities and Maximum Current are not fixed values: they follow the subsystem's CTL_CFG registers at reset, on
  every write and after migration, as on the chip. The base clock is 200 MHz.
- Auto CMD23 for multi-block transfers; Auto CMD12; block gap stop and continue; tuning (CMD19/CMD21) with Buffer
  Read Ready per tuning block; Read Data Timeout from the host's internal 1 ms timer; the error interrupt status
  bits keep their value across commands (write 1 to clear) and the command software reset clears the response
  errors.
- Command queueing (CQHCI registers at host offset 0x200): the full engine (task descriptor list, doorbells,
  CMD44/45/46/47, queue status polling, completion notification, interrupt coalescing, halt and clear). The eMMC
  advertises a queue only with the card property `cmdq-depth` (default none, so Linux leaves the CQE off).
- Error injection for tests: QOM property `inject-error` sets the error status bits the next command meets.

Subsystem and PHY window:
- Every register with TI's reset and access. IO calibration completes 2 us after power-up or retrim (CALDONE);
  the DLL reports locked 20 us after it is enabled, and only while the SD clock lies in the selected frequency
  range (DLLRDY). Both times are properties (`calib-ns`, `dll-lock-ns`), in virtual time.
- HS200 tuning: a window of receive taps (property `itap-fail-mask`, default taps 20-27 on MMCSD0) returns data CRC
  errors, so TI's driver finds a passing and a failing window and picks a tap, as it must on hardware.
- MMCSD1's IOMUX_ENABLE (reset 1) keeps the pads away from the controller: commands get no response until software
  clears it, as TI's drivers do (property `iomux-gating`). PHY BIST mode likewise takes the bus from the host.

Cards:
- MMCSD0: an eMMC 5.1 (EXT_CSD revision 8, card type 57h: HS52, DDR52, HS200 and HS400 at 1.8 V) with two 4 MiB
  boot partitions and no RPMB. The image file is laid out as boot0, boot1, then the user area; writes go to the file,
  so data persists across runs. TI's Linux reaches "HS400 MMC card"; HS400 and DDR52 move data as SDR does.
  `-global emmc.*` properties (`ext-csd-rev`, `card-type`, `cmdq-depth`, ...) change the card.
- MMCSD1: QEMU's SD card (high speed, 3.3 V). With no card, bus power falls back off, so TI's driver reports the
  empty slot as on hardware.
- Booting: TI's SPL and U-Boot boot from the eMMC boot partition and from the SD card's FAT partition into Linux.

Clocks, resets, safety:
- MAIN PSC0 LPSC 25 (MMCSD0) and 23 (MMCSD1) module resets reset the host, the subsystem window and the RX/TX
  memory ECC aggregators; the card on the bus is not reset. The ECC aggregators' outputs reach ESM0.
- Interrupts also reach the interrupt routers and the R5F VIMs at TI's input numbers.

Not modelled: the eMMC boot operation (BOOT_ENABLE, boot acknowledge), the 1.8 V switch sequence (CMD11), SDIO card
interrupts and read wait, the response error check of version 4.10 (stored only), the 32-bit block count above
65535, UHS-II (not on this chip), RPMB and write protection, timing effects of the PHY delay lines and drive
strengths, and HS400 strobe sampling.

## How to use and test it

- QEMU types: `generic-sdhci` (with `ti-k3=on`), `ti-k3-sdhci-phy`, cards `emmc` and `sd-card`.
- Source files: `hw/sd/sdhci.c`, `hw/sd/sdhci-cqe.c.inc`, `hw/sd/sd.c`, `hw/misc/ti-k3-sdhci-phy.c`; wiring in
  `hw/arm/ti-j784s4.c` and the board files `hw/arm/j784s4-evm.c`, `hw/arm/j784s4-am69-sk.c`.
- Example: `-M j784s4-evm -drive if=sd,index=0,file=emmc.img,format=raw` (the image a power of 2 up to 2 GiB).
- Changes other machines see are behind properties that default to QEMU's own behaviour (`ti-k3`, the eMMC
  properties, `dual-voltage`, `vdd-window-check`).
- The tests: [tests.md](tests.md). The registers: [registers.md](registers.md). Coverage and open readings:
  [status.md](status.md).

## Known limits and open hardware readings

- The EVM's real eMMC part is not named in TI's material; the card's sizes, CID and EXT_CSD are the model's choice.
- Times the TRM does not give (calibration 2 us, DLL lock 20 us) and the HS200 failing tap window are chosen so
  TI's drivers see a plausible chip; they await a board measurement.
- TI's register workbook gives MMCSD0's Capabilities reset with a 196 MHz base clock while its field rows and the
  subsystem give 200 MHz; the model follows the fields.
- Where the CQ interrupt shows in the host status, whether the CQE goes on after a response error, and some ADMA3
  and 26-bit descriptor layouts are readings to check. The full list: [status.md](status.md).
