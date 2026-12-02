<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->
# mcspi: status

How far the model covers this block, measured against TI's J784S4 TRM (SPRUJ52), and the readings still to be made on real hardware. The terms used here (captured, documented behaviour, open reading, a reading's id, `-`) are explained under "Reading `status.md`" in [the blocks overview](../README.md).

## Register coverage

TRM sections: 12.1, 12.1.5

| Registers | Not applicable | In scope | Modelled | Partly modelled | Stub | Missing | Captured |
|---|---|---|---|---|---|---|---|
| 34 | 0 | 34 | 27 | 7 | 0 | 0 | 100.0 % |

Captured = modelled fully or partly, of the registers in scope.

## Open real-hardware readings (35)

Places where the model rests on a value the TRM does not state outright; each waits for a reading on a real J784S4 (areas: mcspi). Read: the addresses and registers to read. Model: the names and values the model uses.

- `mcspi-27f0c4ec`: read `0x40320000`, `0xf204`, `MCU_MCSPI2`, `CH0CONF`, `MCU_SPI2_D0`; model `MCU_MCSPI2`, `MCU_PDMA_MISC_G1`
- `mcspi-fe09e20d`: read `MCSPI4`, `TX0`, `CH0STAT`; model `MS = 0`
- `mcspi-dd2baa67`: read -; model -
- `mcspi-fc629a9a`: read `0x02100110`, `0x0210011C`, `0x00400AA4`, `0x00400120`, `0x00400128`, `0x02100118`, `0xffffffff`, `0x004008A4`; model -
- `mcspi-098e8779`: read `0x02100110`, `0x02100010`, `0x00400AA4`, `0x00400120`, `0x00400128`, `0x004008A4`, `MCSPI0`, `HL_SYSCONFIG`; model `HL_SYSCONFIG`
- `mcspi-3134f5fb`: read `0x02100000`, `0x8000`, `MCSPI0`, `CH0CONF`, `PDMA_SPI_G0`, `SPI0_D0`, `TX0`; model -
- `mcspi-6641500d`: read `MCSPI0`, `PDMA_SPI_G0`; model `TX0`, `RX0`
- `mcspi-444d1e9f`: read -; model -
- `mcspi-99378f68`: read `0x02100118`, `MCSPI0`, `TX0_EMPTY`; model -
- `mcspi-ceb6a5a0`: read `0xc600`, `MCSPI0`, `CH0CONF`, `PDMA_SPI_G0`, `CH0CTRL`, `TX0`, `DEBUG_2`; model `MCSPI_XFERLEVEL`
- `mcspi-e20bcd31`: read -; model -
- `mcspi-b2a5cf9a`: read -; model -
- `mcspi-0fc681ea`: read `DPE0`, `SPIDAT0`; model `DPE1 = 1`
- `mcspi-52aeec79`: read `0x02100000`, `0x02100128`, `0x0210017C`, `0x0210012C`, `0x100E1390`, `0x02100134`, `0x02100138`, `0x10061390`; model `MCSPI_CH`, `MCSPI_RX`
- `mcspi-7acce7bd`: read -; model -
- `mcspi-274f7dd9`: read `0x02100000`, `0x02100128`, `0x0210012C`, `0x000603C0`, `0x02100134`, `0x02100138`, `0x02100130`, `MCSPI0`; model `MCSPI_TX`
- `mcspi-71aebd15`: read `MCSPI0`, `CH0CONF`, `SPIEN0`; model -
- `mcspi-c5a18dd9`: read `TX0_UNDERFLOW`; model -
- `mcspi-6a5c39a3`: read `CH0STAT`, `RX0`; model `RX0`
- `mcspi-c7eec961`: read `MCU_MCSPI1`; model -
- `mcspi-77e4ddb1`: read -; model -
- `mcspi-06f941e0`: read -; model -
- `mcspi-6b650e8a`: read -; model -
- `mcspi-9da51c1a`: read `0x02100000`, `0x02100110`, `0x02100114`, `MCSPI0`; model `MCSPI_SYSSTATUS`, `HL_SYSCONFIG`
- `mcspi-0ff76b7a`: read `0x02100000`, `0x02100128`, `0x0210017C`, `0x0210012C`, `0x100613C0`, `0x02100134`, `0x02100138`, `0x02100130`; model `MCSPI_CH`
- `mcspi-06d9fae0`: read `0x02100000`, `0x02100128`, `0x0210012C`, `0x000603C0`, `0x02100134`, `0x02100138`, `0x02100130`, `MCSPI0`; model `MCSPI_CH`, `MCSPI_RX`
- `mcspi-bbbbff7f`: read `HL_SYSCONFIG`; model `HL_SYSCONFIG`
- `mcspi-09a6b9bb`: read `0x02100000`, `0x02100128`, `0x0210012C`, `0x000603C0`, `0x02100134`, `0x02100118`, `MCSPI0`, `CH0CONF`; model `MCSPI_IRQSTATUS`
- `mcspi-d1f72313`: read -; model -
- `mcspi-0602ddce`: read `SYSTEM_TEST`; model `SYSTEM_TEST`
- `mcspi-1a04bea1`: read `MCSPI0`, `CH1CTRL`; model `EN = 1`
- `mcspi-0585036c`: read `0x02100000`, `0x0210017C`, `0x00020000`, `0x0210012C`, `0x180603C0`, `0x02100134`, `0x02100138`, `0x02100130`; model `MCSPI_XFERLEVEL`
- `mcspi-86a3ecf1`: read `0x02140000`, `0x00060380`, `MCSPI4`, `CHCONF0`, `CHCTRL0`, `TX0`, `CHSTAT0`; model `MCSPI4`
- `mcspi-4bd0e058`: read `MCSPI0`, `CHCONF0`, `TX0`, `CHSTAT0`; model -
- `mcspi-d8c715a7`: read `MCSPI0`, `CH0CONF`, `SPIEN0`; model -
