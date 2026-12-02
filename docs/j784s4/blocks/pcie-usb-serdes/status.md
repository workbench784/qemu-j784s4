<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->
# pcie-usb-serdes: status

How far the model covers this block, measured against TI's J784S4 TRM (SPRUJ52), and the readings still to be made on real hardware. The terms used here (captured, documented behaviour, open reading, a reading's id, `-`) are explained under "Reading `status.md`" in [the blocks overview](../README.md).

## Register coverage

TRM sections: 12.2, 12.2.3, 12.2.4, 12.2.5

| Registers | Not applicable | In scope | Modelled | Partly modelled | Stub | Missing | Captured |
|---|---|---|---|---|---|---|---|
| 1357 | 943 | 414 | 232 | 67 | 115 | 0 | 72.2 % |

Captured = modelled fully or partly, of the registers in scope.

## Open real-hardware readings (39)

Places where the model rests on a value the TRM does not state outright; each waits for a reading on a real J784S4 (areas: serdes). Read: the addresses and registers to read. Model: the names and values the model uses.

- `serdes-36e673e1`: read `0x02900000`, `0x02910000`, `0x02920000`, `0x02930000`, `TDA4VP88`; model `TDA4VP88`, `PCIE0`, `TDA4VH88`
- `serdes-9f571b9b`: read `0x02900000`, `0x02910000`, `0x02920000`, `0x02930000`, `TDA4VP88`; model `TDA4VP88`, `PCIE0`, `TDA4VH88`
- `serdes-ddeaeafc`: read `0x050605FC`, `0x12345678`, `0x00400B00`, `0x00400120`, `SERDES0`, `DIAG_TEST`, `PSC0`, `MDCTL64`; model `LPSC_SERDES`
- `serdes-380aad82`: read `0x0C000314`, `0x00104044`, `ENET1_CTRL`, `PORT_MODE_SEL`, `CTRL_MMR`; model `QSGMII_SUB`, `PORT_MODE_SEL`
- `serdes-16ee5be3`: read `SERDES_10G0`; model `PHY_STATE_CHG_TIMEOUT`
- `serdes-7ad858a8`: read `0x0506E000`, `PHY_PMA_CMN_CTRL1`; model `SERDES0`
- `serdes-f66e6494`: read `0x0506E000`, `0x0506E002`, `SERDES0`, `PLL0`; model `PHY_PMA_CMN_CTRL1`, `PHY_PMA_CMN_CTRL2`
- `serdes-610dda01`: read `0x05060480`, `0x80000000`, `0x0506D016`, `SERDES0`, `PHY_RESET_N`, `LANECTL0`, `PHY_PCS_ISO_LINK_CTRL`; model `P_ENABLE`, `P_FORCE_ENABLE`
- `serdes-7d93e2da`: read `0x00104088`, `0x0010408C`, `0x05060410`, `0x80000000`, `0x0506050C`, `0x0506054C`, `SERDES0`, `CTRLMMR_SERDES0_LN2_CTRL`; model `LN23_SWAP = 1`
- `serdes-d7504475`: read `0x050641CA`, `0x0008`, `0x0506C01C`, `0x0506F006`, `0x05060480`, `SERDES0`, `XCVR_DIAG_PLLDRC_CTRL`, `PLL1`; model `STANDARD_MODE`
- `serdes-0eac6b7d`: read `0x0506E01E`, `0x9001`, `0x0506F002`, `0x0506F01C`, `0x000A5A5A`, `0x0506F006`, `0x0080`, `0x0506F016`; model -
- `serdes-92f03f4c`: read `0x0506F002`, `0x0506F000`, `0x05068000`, `0x091C`, `0x0506F006`, `0x091D`, `RX_PSC_A0`; model `TX_PSC_A`, `RX_PSC_A`
- `serdes-b0bafc8a`: read `0x0506F002`, `0x0506F000`, `0x0506C00A`, `SERDES0`; model `PHY_PIPE_LANE_DSBL`, `PHY_PIPE_ISO_TX_CTRL`
- `serdes-5b6f2a5a`: read `0x0506E01E`, `0x8001`, `0x0506D016`, `0x0001`, `0x0506F002`, `0x0506D00C`, `0x12345678`, `0x0506D01C`; model `PHY_PCS_ISO_RX_DATA`, `PHY_PCS_ISO_TX_DATA`, `PHY_PCS_ISO_RX_CTRL`, `TX_CTRL`
- `serdes-4ec1218c`: read `0x0506E01E`, `0x9001`, `0x0506F006`, `0x0080`, `0x0506F016`, `0x0001`, `0x0101`, `0x0506F002`; model `PHY_PMA_ISO_DATA`
- `serdes-9b1c572e`: read `0x0506048C`, `0x050604CC`, `0x00104080`, `0x00104084`, `SERDES0`, `CTRLMMR_SERDES0_LN0_CTRL`, `LN1_CTRL`; model -
- `serdes-9ebf2a02`: read `0x0C000114`, `0x05020500`, `P_ENABLE`, `SERDES2`, `LANECTL2`; model `CPSW9G`, `P_ENABLE`, `PLL0`, `PLL1`
- `serdes-a79f6a3b`: read `0x0506C028`, `0x0300`, `0x0506C020`, `0x01F5`, `0x0100`, `SERDES0`; model -
- `serdes-f49b5e82`: read `0x0506E01E`, `0x9001`, `0x0506F006`, `0x0080`, `0x05064246`, `0xFFFF`, `0x0280`, `SERDES0`; model `TX_RCVDET_ST_TMR`, `SERDES_TOP_CTRL`, `PMA_CMN_REFCLK_DIG_DIV`, `ST_TMR`
- `serdes-e61b86fc`: read `0x05020500`, `0x05020508`, `0x0502F402`, `SERDES2`; model `ALIGN_RX_DETECT`, `P_ALIGN`
- `serdes-8c664c95`: read `0x05060404`, `0x80000000`, `0x0506C01C`, `SERDES0`, `PHY_PLL_CFG`, `SERDES_CTRL`; model `SERDES_CTRL`, `POR_EN`
- `serdes-cf4d9990`: read `0x05060440`, `0x0506D024`, `0x05060444`, `SERDES0`, `ESM0`; model `PHY_INTERRUPT_STS`, `PHY_PWR_TIMEOUT`, `ESM0`
- `serdes-7691a3c4`: read `IRQSTATUS_RAW_SYS`; model `ESM0`
- `serdes-07200183`: read `0x90100000`, `DDRSS0`, `SDRAM_IDX`; model `V2A_AERR_LOG2`
- `serdes-a4b206ca`: read -; model `DDRSS_PLL_FHS_CNT = 5`
- `serdes-79b6e137`: read `DDRSS0`, `INT_STATUS_0`; model `INT_MASK`, `INT_STATUS`
- `serdes-85d2eefa`: read `DDRSS0`; model `INT_STATUS_1[12]`, `INT_STATUS`
- `serdes-d6c0844b`: read `DDRSS0`; model `INT_STATUS`, `MR2`, `MR5`
- `serdes-f2adf43a`: read `DDRSS0`; model `LP_CMD`, `LP_DONE`, `LP_STATE_CS0`
- `serdes-fa984f0c`: read `DDRSS0`; model `ERROR = 0`, `REQ = 1`
- `serdes-644dd78f`: read `ESM0`; model `ESM0`
- `serdes-64fde79b`: read `PSC0`, `MDCTL14`; model `DDRSS0_RST`, `LPSC_EMIF_CFG_0`, `LPSC_EMIF_DATA_0`, `PSC0`
- `serdes-7f78db9c`: read -; model `POR_EN = 1`, `POR_EN = 0`
- `serdes-560fe364`: read `SERDES0`; model `PHY_RESET_N = 1`, `PHY_RESET_N = 0`
- `serdes-732638ba`: read -; model `PLL_RAW_CTRL[0] = 1`, `PLL_RAW_CTRL[0] = 0`
- `serdes-b0748db1`: read `SERDES0`, `LANE_FUNC_SEL`; model -
- `serdes-06e8fd2c`: read -; model -
- `serdes-97edf641`: read -; model -
- `serdes-e5949227`: read `PSC0`, `MDCTL64`; model `LPSC_SERDES_0`, `WIZ_CONFIG`, `SERDES0`
