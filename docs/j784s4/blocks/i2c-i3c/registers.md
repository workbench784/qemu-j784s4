<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->

# i2c-i3c: registers

The registers of this block that the model holds, from TI's J784S4 TRM (SPRUJ52): 34 rows.
Offsets are from the instance base; resets and access as TI gives them.

| Register | Offset | Reset | Fields |
|---|---|---|---|
| I2C_REVNB_LO | 0x00 | 80Ch | 10:8 MAJOR R 0h; 7:6 CUSTOM R 0h; 5:0 MINOR R Ch |
| I2C_REVNB_HI | 0x04 | 5040h | 15:14 SCHEME R 1h; 11:0 FUNC R 40h |
| I2C_SYSC | 0x10 | 1h | 9:8 CLKACTIVITY R/W 0h; 4:3 IDLEMODE R/W 0h; 2 ENAWAKEUP R/W 0h; 1 SRST R/W 0h; 0 AUTOIDLE R/W 1h |
| I2C_EOI | 0x20 | 0h | 0 LINE_NUMBER W 0h |
| I2C_IRQSTATUS_RAW | 0x24 | 0h | 14 XDR R/W 0h; 12 BB R 0h; 10 XUDF R/W 0h; 9 AAS R/W 0h; 8 BF R/W 0h; 7 AERR R/W 0h; 6 STC R/W 0h; 5 GC R/W1C 0h; 4 XRDY R/W1C 0h; 2 ARDY R/W1C 0h; 1 NACK R/W1C 0h; 0 AL R/W 0h |
| I2C_IRQSTATUS | 0x28 | 0h | 14 XDR R/W 0h; 12 BB R 0h; 10 XUDF R/W 0h; 9 AAS R/W 0h; 8 BF R/W 0h; 7 AERR R/W 0h; 6 STC R/W 0h; 5 GC R/W 0h; 4 XRDY R/W 0h; 2 ARDY R/W 0h; 1 NACK R/W 0h; 0 AL R/W 0h |
| I2C_IRQENABLE_SET | 0x2C | 0h | 14 XDR_IE R/W 0h; 13 RDR_IE R/W 0h; 10 XUDF R/W 0h; 9 ASS_IE R/W 0h; 8 BF_IE R/W 0h; 7 AERR_IE R/W 0h; 6 STC_IE R/W 0h; 5 GC_IE R/W 0h; 4 XRDY_IE R/W 0h; 3 RRDY_IE R/W 0h; 2 ARDY_IE R/W 0h; 1 NACK_IE R/W 0h; 0 AL_IE R/W 0h |
| I2C_IRQENABLE_CLR | 0x30 | 0h | 14 XDR_IE R/W 0h; 13 RDR_IE R/W 0h; 10 XUDF R/W 0h; 9 ASS_IE R/W 0h; 8 BF_IE R/W 0h; 7 AERR_IE R/W 0h; 6 STC_IE R/W 0h; 5 GC_IE R/W 0h; 4 XRDY_IE R/W 0h; 3 RRDY_IE R/W 0h; 2 ARDY_IE R/W 0h; 1 NACK_IE R/W 0h; 0 AL_IE R/W 0h |
| I2C_WE | 0x34 | 0h | 14 XDR R/W 0h; 10 XUDF R/W 0h; 9 AAS R/W 0h; 8 BF R/W 0h; 6 STC R/W 0h; 5 GC R/W 0h; 3 DRDY R/W 0h; 2 ARDY R/W 0h; 1 NACK R/W 0h; 0 AL R/W 0h |
| I2C_DMARXENABLE_SET | 0x38 | 0h | 0 DMARX_ENABLE_SET R/W 0h |
| I2C_DMATXENABLE_SET | 0x3C | 0h | 0 DMATX_ENABLE_SET R/W 0h |
| I2C_DMARXENABLE_CLR | 0x40 | 0h | 0 DMARX_ENABLE_CLEAR R/W1C 0h |
| I2C_DMATXENABLE_CLR | 0x44 | 0h | 0 DMATX_ENABLE_CLEAR R/W1C 0h |
| I2C_DMARXWAKE_EN | 0x48 | 0h | 14 XDR R/W 0h; 10 XUDF R/W 0h; 9 AAS R/W 0h; 8 BF R/W 0h; 6 STC R/W 0h; 5 GC R/W 0h; 3 DRDY R/W 0h; 2 ARDY R/W 0h; 1 NACK R/W 0h; 0 AL R/W 0h |
| I2C_DMATXWAKE_EN | 0x4C | 0h | 14 XDR R/W 0h; 10 XUDF R/W 0h; 9 AAS R/W 0h; 8 BF R/W 0h; 6 STC R/W 0h; 5 GC R/W 0h; 3 DRDY R/W 0h; 2 ARDY R/W 0h; 1 NACK R/W 0h; 0 AL R/W 0h |
| I2C_IE | 0x84 | 0h | 14 XDR_IE R/W 0h; 13 RDR_IE R/W 0h; 10 XUDF R/W 0h; 9 ASS_IE R/W 0h; 8 BF_IE R/W 0h; 7 AERR_IE R/W 0h; 6 STC_IE R/W 0h; 5 GC_IE R/W 0h; 4 XRDY_IE R/W 0h; 3 RRDY_IE R/W 0h; 2 ARDY_IE R/W 0h; 1 NACK_IE R/W 0h; 0 AL_IE R/W 0h |
| I2C_STAT | 0x88 | 0h | 14 XDR R/W 0h; 12 BB R 0h; 10 XUDF R/W 0h; 9 AAS R/W 0h; 8 BF R/W 0h; 7 AERR R/W 0h; 6 STC R/W 0h; 5 GC R/W 0h; 4 XRDY R/W 0h; 2 ARDY R/W 0h; 1 NACK R/W 0h; 0 AL R/W 0h |
| I2C_SYSS | 0x90 | 0h |  |
| I2C_BUF | 0x94 | 0h | 15 RDMA_EN R/W 0h; 14 RXFIFO_CLR R/W 0h; 7 XDMA_EN R/W 0h; 6 TXFIFO_CLR R/W 0h; 5:0 TXTRSH R/W 0h |
| I2C_CNT | 0x98 | 0h | 15:0 DCOUNT R/W 0h |
| I2C_DATA | 0x9C | 0h | 7:0 DATA R/W 0h |
| I2C_CON | 0xA4 | 0h | 15 I2C_EN R/W 0h; 13:12 OPMODE R/W 0h; 11 STB R/W 0h; 10 MST R/W 0h; 9 TRX R/W 0h; 8 XSA R/W 0h; 7 XOA0 R/W 0h; 6 XOA1 R/W 0h; 5 XOA2 R/W 0h; 4 XOA3 R/W 0h; 1 STP R/W 0h; 0 STT R/W 0h |
| I2C_OA | 0xA8 | 0h | 15:13 MCODE R/W 0h; 9:0 OA R/W 0h |
| I2C_SA | 0xAC | 3FFh | 9:0 SA R/W 3FFh |
| I2C_PSC | 0xB0 | 0h | 7:0 PSC R/W 0h |
| I2C_SCLL | 0xB4 | 0h | 15:8 HSSCLL R/W 0h; 7:0 SCLL R/W 0h |
| I2C_SCLH | 0xB8 | 0h | 15:8 HSSCLH R/W 0h; 7:0 SCLH R/W 0h |
| I2C_SYSTEST | 0xBC | 1E0h | 15 ST_EN R/W 0h; 14 FREE R/W 0h; 13:12 TMODE R/W 0h; 11 SSB R/W 0h; 8 SCL_I_FUNC R 1h; 7 SCL_O_FUNC R 1h; 6 SDA_I_FUNC R 1h; 5 SDA_O_FUNC R 1h; 4 SCCB_E_O R/W 0h; 3 SCL_I R 0h; 2 SCL_O R/W 0h; 1 SDA_I R 0h; 0 SDA_O R/W 0h |
| I2C_BUFSTAT | 0xC0 | 8000h | 15:14 FIFODEPTH R 2h; 5:0 TXSTAT R 0h |
| I2C_OA1 | 0xC4 | 0h | 9:0 OA1 R/W 0h |
| I2C_OA2 | 0xC8 | 0h | 9:0 OA2 R/W 0h |
| I2C_OA3 | 0xCC | 0h | 9:0 OA3 R/W 0h |
| I2C_ACTOA | 0xD0 | 0h | 3 OA3_ACT R 0h; 2 OA2_ACT R 0h; 1 OA1_ACT R 0h; 0 OA0_ACT R 0h |
| I2C_SBLOCK | 0xD4 | 0h | 3 OA3_EN R/W 0h; 2 OA2_EN R/W 0h; 1 OA1_EN R/W 0h; 0 OA0_EN R/W 0h |
