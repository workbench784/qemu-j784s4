<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Chips

The parts outside the SoC that the model offers to a board: PHYs, CAN transceivers, power parts, sensors,
expanders, clocks, flash, EEPROMs, and a few generic helpers. Each page says what the part is, its QEMU type and
properties, what is modelled and not, its bus address and GPIO lines, how a board adds it, and its tests. The
example boards ([boards/](../boards/README.md)) use every one of them; [own-board](../howto/own-board.md) shows how
to put them on a board of your own.

| Page | Part | QEMU type | Bus |
|---|---|---|---|
| [dp83867](dp83867.md) | TI DP83867 Gigabit Ethernet PHY | `ti-dp83867` | MDIO |
| [vsc8514](vsc8514.md) | Microchip VSC8514 quad Gigabit PHY (QSGMII) | `vsc8514` | MDIO |
| [generic-phy](generic-phy.md) | generic Ethernet PHY, BASE-T1 and Clause 45 multi-gig variants | `generic-phy` | MDIO |
| [tja1043](tja1043.md) | NXP TJA1043 CAN transceiver | `tja1043` | GPIO |
| [tps6594](tps6594.md) | TI TPS6594 power management IC | `tps6594` | I2C |
| [tps6287x](tps6287x.md) | TI TPS62872 / TPS62873 step-down converters | `tps62872`, `tps62873` | I2C |
| [tps389006](tps389006.md) | TI TPS389006 voltage supervisor | `tps389006` | I2C |
| [tmp1075](tmp1075.md) | TI TMP1075 temperature sensor | `tmp1075` | I2C |
| [ospi-flash](ospi-flash.md) | Micron MT25QU512A and MT35XU01G NOR flash | `m25p80` parts | OSPI |
| [tca6424](tca6424.md) | TI TCA6424 24-bit I/O expander | `tca6424` | I2C |
| [tca6416](tca6416.md) | TI TCA6416 16-bit and TCA6408 8-bit I/O expanders | `tca6416`, `tca6408` | I2C |
| [pca9543](pca9543.md) | PCA9543 two-channel I2C switch | `pca9543` | I2C |
| [ov5640](ov5640.md) | OmniVision OV5640 camera sensor (register stub) | `ov5640` | I2C |
| [mc33978](mc33978.md) | NXP MC33978 / MC34978 22-input switch detection interface | `mc33978`, `mc34978` | SPI |
| [mc33972](mc33972.md) | NXP MC33972 22-input switch detection interface with suppressed wake-up | `mc33972` | SPI |
| [mc33975](mc33972.md#mc33975) | NXP MC33975 22-input switch detection interface, 32 mA wetting | `mc33975` | SPI |
| [mc33978](mc33978.md) | NXP CD1020 22-input switch detection interface (an MC33978 variant) | `mc33cd1020` | SPI |
| [cd1030](cd1030.md) | NXP CD1030 33-input switch detection interface | `cd1030` | SPI |
| [rx6110](rx6110.md) | Epson RX6110 real-time clock | `rx6110` | I2C |
| [rx8130](rx8130.md) | Epson RX8130 real-time clock | `rx8130` | I2C |
| [ra8000ce](ra8000ce.md) | Epson RA8000CE real-time clock | `ra8000ce` | I2C |
| [gpio-fan](gpio-fan.md) | fan with a switched supply and a tachometer | `gpio-fan` | GPIO |
| [gpio-wire](gpio-wire.md) | a board wire between GPIO lines, by configuration | `gpio-wire` | GPIO |
| [spi-logger](spi-logger.md) | SPI target stub that logs every transfer | `spi-logger` | SPI |
| [eeprom-24cxx](eeprom-24cxx.md) | 24Cxx I2C EEPROM, and the EVM's board ID EEPROM | `at24c-eeprom` | I2C |

The SoC's own blocks are in [blocks/](../blocks/README.md).
