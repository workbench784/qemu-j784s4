<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# The J784S4 SoC model: overview

TI's J784S4 is the SoC of its Jacinto 7 TDA4VH / TDA4VP / AM69 family: eight Cortex-A72 cores, eight Cortex-R5F
cores, four C7x DSPs with matrix accelerators, a GPU, vision and video accelerators, four LPDDR4 controllers and a
wide set of automotive and industrial peripherals. This QEMU model runs TI's own software for the family (ROM-level
boot images, system firmware's interfaces, U-Boot, TF-A, OP-TEE, Linux) and does what TI documents for the blocks
that software uses, each behaviour shown by a qtest. TI's J784S4 TRM (SPRUJ52), chapter 1 (introduction) and
chapter 2 (memory map).

## The SoC in three domains

- **WKUP:** the system controller (DMSC; TI's firmware runs there on the chip, a C stand-in answers its TISCI
  messages in the model), WKUP UART, I2C and GPIO, eFuses, the WKUP power controller and control registers.
- **MCU:** two Cortex-R5F cores (they run the first boot stage), the MCU NAVSS for DMA, CPSW2G Ethernet, the two
  OSPI controllers, ADCs, MCAN, I2C, SPI and timers.
- **MAIN:** the eight A72 cores in two clusters, the GIC-500, MSMC SRAM, the DDR subsystems, six more R5F cores,
  the C7x DSPs, the MAIN NAVSS, CPSW9G, SD/eMMC, SERDES with PCIe and USB, display, camera, GPU and video codecs,
  and most peripherals.

## Machines and parts

| Machine | Board |
|---|---|
| `j784s4-evm` | TI's J784S4 EVM: the reference machine; other J784S4 boards are this machine with a board configuration file |
| `am69-sk` | TI's SK-AM69 starter kit, a child of `j784s4-evm` with its own I/O expanders |
| `aquila-am69-dev`, `aquila-am69-clover` | Toradex Aquila AM69 module on its two carriers, children of `j784s4-evm` through the abstract `aquila-am69` |
| `j742s2-evm` | TI's J742S2 EVM, the smaller die (one A72 cluster, two DDR subsystems) |

`-machine <m>,part=<p>` picks the part number the board carries; a part sets the device identity (JTAG_USER_ID and
the DEVICE_FEATURE registers) and leaves out the blocks it cuts, whose windows then read 0:

| Part | Die | Cut |
|---|---|---|
| `tda4vh88` (default) | J784S4 | nothing |
| `tda4ah88` | J784S4 | the GPU |
| `tda4vp88` | J784S4 | C7x core 3, DDRSS3, video codec 1 |
| `tda4ap88` | J784S4 | as `tda4vp88`, and the GPU |
| `xj784s4` | J784S4 | nothing (preproduction superset) |
| `am69a98`, `am69a78`, `am6958` | J784S4 (`am69-sk`, `aquila-am69-*`; their default stays `tda4vh88`) | UFS0; also the GPU, or the C7x and VPACs |
| `xj742s2`, `tda4vpe6`, `tda4ape6`, `tda4vpe4`, `tda4ape4` | J742S2 | fused features, the GPU, SERDES0, VPAC1, codec 1 by part |

Any other name stops QEMU with the list of valid ones.

## What runs

- **Linux directly:** `-kernel` with TI's unmodified device tree (`-dtb`); QEMU starts it at EL2 with its own PSCI.
- **TI's firmware chain:** `tispl=` (TF-A, OP-TEE, A72 U-Boot SPL from TI's `tispl.bin`) or `tiboot3=` (TI's whole
  chain from the MCU R5F). See [boot.md](boot.md).
- **Storage:** eMMC on `-drive if=sd,index=0`, SD card on `index=1`, OSPI flashes on `-drive if=mtd,index=0/1`.
- **Console:** main_uart8 by default (`console-uart=` picks another).

## What is modelled, in short

Cores: the A72s fully, the MCU and MAIN R5Fs running real code, the C7x as stand-ins. Interrupts: GIC-500, every
interrupt router and aggregator, the R5 VIMs. Data movement: UDMA, rings, PSI-L, the DRU. Storage and networking:
eMMC/SD, OSPI, the three Ethernet switches with PHYs. Control: PLLs, power controllers, resets, eFuses, the system
firmware's TISCI services. Most peripherals by TI's register workbook at reset values with the behaviour TI
documents. Blocks outside the main scope (GPU, PCIe, USB, UFS, display, audio, vision, video codec, debug and
trace) have their registers and probe-level handshakes; an out-of-scope alarm says so when a guest uses them
(`-machine offscope-alarm=off` silences it). Anything TI maps but the model has no device for reads 0 and is logged
under `-d unimp`.

Per block: [../blocks/README.md](../blocks/README.md). Coverage per block and the open hardware readings:
`../blocks/<block>/status.md` and [../status.md](../status.md). How the model is put together:
[model-structure.md](model-structure.md). Addresses: [memory-map.md](memory-map.md). Interrupts:
[interrupts.md](interrupts.md). Where the facts come from: [sources.md](sources.md).
