<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Changelog

All notable changes to the J784S4 QEMU model are listed here, newest first. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/); releases are named by version, and each release's git
bundle and tarball carry the same name (see [howto/offline.md](howto/offline.md)).

## How entries are written

- Each release has the sections **Breaking**, **Added**, **Changed**, **Fixed**, **Removed** and **Deprecated**, as
  needed.
- **Breaking changes** go in the entry's own **Breaking** section, before every other section. A
  change is breaking when a command line, board configuration file or guest that worked on the previous release
  needs editing: a renamed or removed machine, `part=` value, QEMU type or device property, a moved I2C/SPI address
  or GPIO line on an example board, or a changed default (console, RAM size, boot path).
- Each breaking line says what to change in your own board configuration or command line.
- Something to be removed is first listed under **Deprecated** for at least one release, with its replacement.
- The stable extension points (board configuration files, `part=`, device properties) and how to keep a branch on
  our releases: [howto/sync.md](howto/sync.md).
- Coverage numbers are not repeated here; they are in [status.md](status.md) and each block's `status.md`.

## 0.1.3

### Added

- **Backup boot in the ROM stand-in** (`tiboot3=medium`; TRM 4.3-4.4): when the boot image at the medium's read
  address 0 is missing, fails to parse or is refused (GP checks, HS-FS/HS-SE authentication), the stand-in tries
  read address 1 from the boot parameter table (OSPI/QSPI/xSPI 0x400000, SPI 0x4000, MMC/SD raw 0x400000), then
  the backup boot mode the BOOTMODE pins select. The boot index at 0x41CFDBFC says where it booted from (0 for
  the primary mode's read address 0, 1 otherwise), and the active table's read index is written. MMC/SD raw mode
  is now read (port 0 eMMC user area, port 1 SD card).
- qtests for each medium type and failure kind, including OSPI with offset 0 erased and the image at 0x400000.

### Changed

- With `tiboot3=medium` a bad image no longer stops QEMU: the stand-in warns and tries the next boot source;
  `rom-fail=exit` exits only once no source is left. `tiboot3=<file>` still exits on a bad image.

## 0.1.1

The first public release of the model.

### Added

- **The SoC model** of TI's J784S4 family (TRM: TI's J784S4 TRM, SPRUJ52): the WKUP, MCU and MAIN domains with the
  Cortex-A72 clusters, the MCU and MAIN Cortex-R5F cores running real code, the C7x DSPs as stand-ins, the GIC-500
  and every interrupt router and aggregator, the system controller's TISCI services, PLLs, power and reset control,
  eFuses. Overview: [soc/overview.md](soc/overview.md); memory map, boot and interrupts in [soc/](soc/).
- **The blocks**, each with its own page, register list, tests and status: cores and compute (A72, R5F, C7x, MSMC,
  interconnect, DDR subsystems); system control, security and safety (DMSC, clocks/reset/power, interrupts, safety
  monitors, debug, timesync, timers, RAT/PVU, mailboxes and spinlock); data movement (NAVSS UDMA, rings, PSI-L,
  DRU); peripherals (UART, I2C/I3C, McSPI, MCAN, GPIO, ADC, ePWM/eCAP/eQEP, eMMC/SD, OSPI, UFS, CPSW Ethernet
  switches, PCIe/USB/SERDES, McASP); vision, display and media (VPAC, DMPAC, CSI-2 camera, display, GPU and video
  codecs). Blocks outside the main scope have their registers and probe-level handshakes, and say so when a guest
  uses them. List: [blocks/README.md](blocks/README.md).
- **Machines:** `j784s4-evm` (TI's J784S4 EVM, the reference machine), `am69-sk` (TI's SK-AM69),
  `aquila-am69-dev` and `aquila-am69-clover` (Toradex's Aquila AM69 on its two carriers), `j742s2-evm` (TI's J742S2
  EVM, the smaller die).
- **Parts** by `-machine <m>,part=<p>`, each setting the device identity and leaving out what it cuts:
  - J784S4 die: `tda4vh88` (default), `tda4ah88`, `tda4vp88`, `tda4ap88`, `xj784s4`.
  - AM69: `am69a98`, `am69a78`, `am6958`.
  - J742S2 die: `xj742s2`, `tda4vpe6`, `tda4ape6`, `tda4vpe4`, `tda4ape4`.
- **Boot paths:** Linux directly (`-kernel` with TI's device tree), TI's firmware chain from `tispl=` or
  `tiboot3=`; eMMC, SD card and OSPI flash drives. See [soc/boot.md](soc/boot.md).
- **Example boards**, each a board configuration file (`-readconfig`) and device-tree overlay in the QEMU tree
  (`docs/config/j7/<board>.cfg` and `.dts`), with a qtest and a functional test:
  - [Kowalski](boards/kowalski.md): a networked board on `j784s4-evm`.
  - [Rico](boards/rico.md): a camera board on `j742s2-evm`.
  - [Private](boards/private.md): a small, plain board on `am69-sk`.
  - Pages for TI's and Toradex's boards: [evm](boards/evm.md), [am69-sk](boards/am69-sk.md),
    [aquila-am69](boards/aquila-am69.md), [j742s2-evm](boards/j742s2-evm.md).
- **Board chips** a configuration file can add, each on its own page under [chips/](chips/README.md):
  - Ethernet PHYs: [DP83867](chips/dp83867.md), [VSC8514](chips/vsc8514.md), a
    [generic PHY](chips/generic-phy.md) (BASE-T1 and multi-gigabit Clause 45 variants).
  - CAN transceiver: [TJA1043](chips/tja1043.md).
  - Power: the [TPS6594](chips/tps6594.md) PMIC, [TPS62872/TPS62873](chips/tps6287x.md) regulators, the
    [TPS389006](chips/tps389006.md) voltage supervisor.
  - Sensors and clocks: [TMP1075](chips/tmp1075.md) temperature sensor; [RX6110](chips/rx6110.md),
    [RX8130](chips/rx8130.md) and [RA8000CE](chips/ra8000ce.md) real-time clocks.
  - I/O: [TCA6424](chips/tca6424.md), [TCA6416 and TCA6408](chips/tca6416.md) expanders, the
    [PCA9543](chips/pca9543.md) I2C mux, [gpio-fan](chips/gpio-fan.md), [gpio-wire](chips/gpio-wire.md).
  - Camera: the [OV5640](chips/ov5640.md) image sensor.
  - Storage: [OSPI flash](chips/ospi-flash.md) parts mt25qu512a and mt35xu01g, the
    [24Cxx EEPROM](chips/eeprom-24cxx.md).
  - Test aid: [spi-logger](chips/spi-logger.md), an SPI target that stands in for a part with no register model and logs every transfer.
- **Tests:** a qtest for each modelled behaviour, listed per block (`blocks/<block>/tests.md`), for the SoC
  ([soc/tests.md](soc/tests.md)) and the boards ([boards/tests.md](boards/tests.md)).
- **Guides:** [howto/own-board.md](howto/own-board.md), [howto/extending.md](howto/extending.md),
  [howto/debugging.md](howto/debugging.md), [howto/merge-partial-model.md](howto/merge-partial-model.md),
  [howto/sync.md](howto/sync.md), [howto/offline.md](howto/offline.md).

### Known limits

- Coverage per block and the readings still to make on real hardware: [status.md](status.md).

