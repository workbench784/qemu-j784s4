<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Memory map

What the model places where, in the A72's view of the 48-bit address space. TI's J784S4 TRM (SPRUJ52), section 2.1
(MAIN domain map, Table 2-1), 2.2 (MCU domain map, Table 2-2), 2.4-2.5 (the R5F views and RAT regions) and 8.2 (the
MSMC). The full list of TI's regions is generated into the model from the TRM's tables; every region the model has no
device for reads 0 and is logged under `-d unimp`. Per-block addresses are on each block's `model.md`.

## Memories

| Block | Base | Size | Note |
|---|---|---|---|
| PSRAM2KECC0 | 0x0 | 2 KB | zero at reset |
| PSRAMECC0 | 0x200000 | 1 KB | |
| MSMC SRAM | 0x70000000 | 8 MB | the L3-cache carve-out is not modelled |
| MCU MSRAM | 0x41C00000 | 1 MB | the ROM's boot data at 0x41CFDB00 |
| MSRAM_512K0-2 | 0x4F02000000 | 1.5 MB | mapped as an unimplemented region |
| C7x L2/L1D windows | 0x64800000 and up | per core | see the c7x block |
| DDR bank 0 | 0x80000000 | up to 2 GB | `-m` sets the total |
| DDR bank 1 | 0x880000000 | the rest, up to 32 GB in all | |
| R5F ATCM / BTCM | 0x0 / 0x41010000 | per core | in that core's own view only |

## Main devices

| Block | Base |
|---|---|
| CTRL_MMR0 (pad configuration at 0x0011C000) | 0x00100000 |
| MAIN PSC, MAIN PLLs | 0x00400000, 0x00680000 |
| MAIN GPIO 0, 2, 4, 6 | 0x00600000, 0x00610000, 0x00620000, 0x00630000 |
| GPIOMUX_INTRTR0 | 0x00A00000 |
| GIC-500 distributor / redistributors | 0x01800000 / 0x01900000 |
| MAIN I2C0-6, McSPI0-7 | 0x02000000, 0x02100000 + 0x10000 n |
| RTI0-18 watchdogs, MAIN timers 0-19 | 0x02200000, 0x02400000 + 0x10000 n |
| MAIN UART0-9 | 0x02800000 + 0x10000 n |
| McASP0-4 | 0x02B00000 + 0x10000 n |
| SDHCI0 (eMMC) / SDHCI1 (SD) | 0x04F80000 / 0x04FB0000 |
| Video codecs 0/1 | 0x04210000 / 0x04220000 |
| CPSW9G / CPSW1 / MCU CPSW2G | 0x0C000000 / 0x0C200000 / 0x46000000 |
| Hardware spinlock | 0x30E00000 |
| NAVSS0_INTR_0 | 0x310E0000 |
| Mailbox0 / mailbox1 clusters 0-11 | 0x31F80000 / 0x31F90000 + 0x1000 k |
| MAIN secure proxy (data / rt / scfg) | 0x32C00000 / 0x32400000 / 0x32800000 |
| Compute cluster event controller (CLEC) | 0x78000000 |
| GPU wrapper | 0x4E20000000 |

## MCU and WKUP devices

| Block | Base |
|---|---|
| MCU timers 0-9 | 0x40400000 + 0x10000 n |
| MCU I2C0-1, MCU McSPI0-2 | 0x40B00000, 0x40300000 + 0x10000 n |
| MCU SA2UL (RNG at 0x40910000) | 0x40900000 |
| MCU PLLs, MCU CTRL_MMR0 | 0x40D00000, 0x40F00000 |
| WKUP PSC | 0x42000000 |
| WKUP GPIO0 / GPIO1, WKUP I2C0 | 0x42110000 / 0x42100000, 0x42120000 |
| WKUP_GPIOMUX_INTRTR0 | 0x42200000 |
| WKUP CTRL_MMR0 (JTAGID at 0x43000014) | 0x43000000 |
| OSPI0 / OSPI1 control (data at 0x500000000 / 0x700000000) | 0x47040000 / 0x47050000 |

## Aliases

Several NAVSS blocks are reachable at more than one address: the mailboxes and spinlock at their ALIAS64K and
VIRT_ALIAS views (0x4A........, 0x4B........), the INTA and PVU TLB windows at their ALIAS64K views. The model maps
these as views of the same device, so a write through one shows through every other.

## The R5F views

Each R5F core sees a 32-bit map: its TCMs at 0x0 and 0x41010000 (MCU) and its VIM and RAT registers at 0x40F80000
/ 0x40F90000 (MCU cores) or 0x0FF80000 / 0x0FF90000 (MAIN cores), above the SoC map. RAT regions redirect the rest
to 48-bit addresses; the NON_RAT ranges always go straight to the SoC map. See
[../blocks/rat-pvu/model.md](../blocks/rat-pvu/model.md) and [../blocks/r5f/model.md](../blocks/r5f/model.md).

## Known limits

Firewalls and isolation contexts on the bus are modelled only where a block's page says so; elsewhere every master
reaches every address. Bus timing and QoS do not affect where an access goes.
