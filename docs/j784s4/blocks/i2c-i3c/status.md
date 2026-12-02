<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->
# i2c-i3c: status

How far the model covers this block, measured against TI's J784S4 TRM (SPRUJ52), and the readings still to be made on real hardware. The terms used here (captured, documented behaviour, open reading, a reading's id, `-`) are explained under "Reading `status.md`" in [the blocks overview](../README.md).

## Register coverage

TRM sections: 12.1, 12.1.3, 12.1.4

| Registers | Not applicable | In scope | Modelled | Partly modelled | Stub | Missing | Captured |
|---|---|---|---|---|---|---|---|
| 163 | 97 | 66 | 51 | 14 | 1 | 0 | 98.5 % |

Captured = modelled fully or partly, of the registers in scope.

## Open real-hardware readings (51)

Places where the model rests on a value the TRM does not state outright; each waits for a reading on a real J784S4 (areas: i2c). Read: the addresses and registers to read. Model: the names and values the model uses.

- `i2c-5a0605f3`: read `0x40B880C0`, `0x40B88080`, `MCU_I3C0`, `DEV_ID0_RR0`, `RX_FIFO`; model `DEV_ID`
- `i2c-5b90d02b`: read `0x40B881A0`, `0x40B88200`, `CONF_STATUS0`, `GPI_NUM`; model `GPIR_WORD0`
- `i2c-b115dd5a`: read `0x40B88034`; model `MST_STATUS0`, `DAA_COMP`
- `i2c-9893ae92`: read `0x40B88030`, `TX_RX_THR_CTRL`, `RX_THR`; model `MST_ISR[7]`, `RX_THR`
- `i2c-da2065d2`: read `CMD1_FIFO`, `CMD0_FIFO`; model `CMD1_FIFO[7:0]`
- `i2c-eb3f0453`: read `MST_INIT`; model -
- `i2c-b8da9e42`: read `0x40B98000`, `MCU_I3C1`, `DEV_ID`; model -
- `i2c-fad0db9d`: read -; model -
- `i2c-60842f73`: read `0x40B880C0`, `0x40B88080`, `DEV_ADDR`, `IS_I3C`, `RX_FIFO`; model `DEV_ID0_RR0`, `DEV_ID11_RR2`, `DEV_ID_RR0`
- `i2c-87c18330`: read `0x40B881A0`, `0x40B88200`; model `GPIR_WORD0`
- `i2c-525f3e83`: read `0x42120000`, `0x42120028`, `0xffff`, `0x421200ac`, `0x42120098`, `0x421200a4`, `0x8603`, `0x42120024`; model `I2C_IRQSTATUS_RAW`, `I2C_CON`
- `i2c-4e9f8fc9`: read `0x42120098`, `0x421200a4`, `0x8603`, `0x42120024`, `WKUP_I2C0`; model `I2C_IRQSTATUS_RAW`, `I2C_CON`
- `i2c-660382a6`: read `0x42120000`, `0x42120024`, `0x421200a4`, `0x8602`, `WKUP_I2C0`; model `BB = 1`
- `i2c-115aeb2b`: read `0x421200a4`, `0x42120090`, `0x8000`, `WKUP_I2C0`, `I2C_CON`, `I2C_EN`, `I2C_SYSS`; model `I2C_SYSS`, `I2C_CON`, `I2C_EN`
- `i2c-5f6f6383`: read -; model -
- `i2c-33a41bdf`: read `IRQSTATUS_RAW`; model -
- `i2c-552da912`: read `XRDY_IE`; model -
- `i2c-b82903ab`: read `0x2000`, `IRQSTATUS_RAW`, `IRQENABLE_SET`; model `RDR_IE`, `XDR_IE`, `I2C_IRQSTATUS_RAW`
- `i2c-640a8c84`: read `IRQSTATUS_RAW`; model -
- `i2c-f31e7656`: read `IRQSTATUS_RAW`; model -
- `i2c-cd62d2a9`: read `0x02010000`, `0x02010010`, `0x020100B0`, `0x020100B4`, `0x020100AC`, `0x02010098`, `0x020100A4`, `0x8603`; model -
- `i2c-24597f4d`: read -; model -
- `i2c-f3709aa0`: read `I2C_CON`; model -
- `i2c-46bcdb51`: read `IRQSTATUS_RAW`; model -
- `i2c-4a027cb9`: read `IRQSTATUS_RAW`; model -
- `i2c-f766b624`: read `ARDY_IE`; model -
- `i2c-554acfca`: read `0x8603`, `0x8601`, `IRQSTATUS_RAW`; model -
- `i2c-67e93f78`: read `0x42120000`, `0x42120028`, `0xffff`, `0x421200ac`, `0x42120098`, `0x421200a4`, `0x8601`, `0x42120024`; model `ENET1`
- `i2c-023912c3`: read `IRQSTATUS_RAW`; model -
- `i2c-123fb061`: read `IRQSTATUS_RAW`; model `I2C_IRQSTATUS_RAW`, `I2C_IRQSTATUS`
- `i2c-b865875f`: read `IRQSTATUS_RAW`; model -
- `i2c-793a04a2`: read `0x8603`; model -
- `i2c-1a3933d1`: read -; model -
- `i2c-8d49be1e`: read `0x8E03`; model `I2C_CON`
- `i2c-8b6125e5`: read `IRQSTATUS_RAW`; model -
- `i2c-6d50af5a`: read -; model -
- `i2c-dc39fe87`: read `IRQSTATUS_RAW`; model -
- `i2c-df804913`: read -; model -
- `i2c-8e43d002`: read `0x0800`, `IRQSTATUS_RAW`; model `ST_EN`
- `i2c-80e369a5`: read `SCL_O`, `SDA_O`; model `SCL_I`, `SDA_I`, `SCL_O`, `SDA_O`
- `i2c-b66ad32b`: read -; model `SCL_I`, `SCL_I_FUNC`, `SCL_O_FUNC`
- `i2c-e99bf4ce`: read -; model -
- `i2c-0cf9e8a3`: read `0x4040`; model `RXFIFO_CLR`, `TXFIFO_CLR`
- `i2c-92485bf4`: read -; model -
- `i2c-4c50850e`: read -; model -
- `i2c-8a4bc128`: read `I2C_EN`; model `I2C_EN`
- `i2c-50708002`: read `REVNB_LO`; model -
- `i2c-9dbf1624`: read `I2C_DATA`; model `I2C_DATA`
- `i2c-e4a1941f`: read -; model -
- `i2c-c164ed42`: read `0x40B88020`, `0x40B88030`, `0x40B8802C`, `MST_IER`, `CMDD_EMP`, `MST_ISR`, `MST_ICR`; model `MST_ISR`, `SLV_ISR`, `MST_ICR`, `SLV_ICR`
- `i2c-b5869d8c`: read `IRQSTATUS_RAW`; model -
