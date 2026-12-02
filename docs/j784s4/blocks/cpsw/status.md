<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->
# cpsw: status

How far the model covers this block, measured against TI's J784S4 TRM (SPRUJ52), and the readings still to be made on real hardware. The terms used here (captured, documented behaviour, open reading, a reading's id, `-`) are explained under "Reading `status.md`" in [the blocks overview](../README.md).

## Register coverage

TRM sections: 12.2, 12.2.1, 12.2.2

| Registers | Not applicable | In scope | Modelled | Partly modelled | Stub | Missing | Captured |
|---|---|---|---|---|---|---|---|
| 1078 | 0 | 1078 | 327 | 638 | 113 | 0 | 89.5 % |

Captured = modelled fully or partly, of the registers in scope.

## Open real-hardware readings (89)

Places where the model rests on a value the TRM does not state outright; each waits for a reading on a real J784S4 (areas: cpsw). Read: the addresses and registers to read. Model: the names and values the model uses.

- `cpsw-8013b8b0`: read `0x03404020`; model `CPSW_PSILSS0`
- `cpsw-b769e091`: read `INT_TEST`, `INTSTAT_RAW`; model `INT_TEST`, `TS_PEND_RAW`
- `cpsw-ee8f9f13`: read `TDA4VP88`, `CPSW9G`, `CPSW_PN`; model `TDA4VP88`, `CPSW9G`
- `cpsw-8a52b151`: read `0x0C03E124`, `0x0C03E12C`, `0x0C03E128`, `CPSW9G`, `PIR_IDLE_INC_VAL`, `POLICING_EN`, `RED_DROP_EN`, `POL_REDHIT`; model -
- `cpsw-46cbaffe`: read `0x0C03E12C`, `0x0C03E128`, `CPSW9G`, `ONU_MEN`, `ONU_INDEX`, `POL_HIT`, `POL_TEST_IDX`; model `POLICECFG0`, `ONU_MEN`, `ONU_INDEX`
- `cpsw-9072d36a`: read `0x4603D008`, `CPSW2G`, `RFTCLK_SEL`; model `CPSW_CPTS_RFTCLK_SEL_REG`, `CPSW9G`, `MCU_CPSW0`, `CTRL_MMR`, `CPSW_CLKSEL`, `MCU_ENET_CLKSEL`, `CPTS_CLKSEL`, `RFTCLK_SEL`
- `cpsw-c86aafa4`: read `0x01000000`, `0x46022380`, `MCU_CPSW0`, `TX_FLOW_EN`, `PRI_CTL`; model `PRI_CTL`, `TX_FLOW_PRI`
- `cpsw-339589f5`: read `0xFFFF`, `0x46022370`, `MCU_CPSW0`, `TX_FLOW_EN`, `GMII_EN`; model `MAC_TX_PAUSETIMER`, `TXN_PAUSETIMER`, `TX_FLOW_EN`
- `cpsw-5f85c96d`: read `0x1280`, `0x4A00`, `0x4640`, `TISCI_MSG_RM_PSIL_PAIR`, `NAVSS0`, `CPSW9G`, `CPSW1`; model `CPSW9G`, `CPSW1`, `MCU_CPSW0`
- `cpsw-08aa4536`: read `0x000003FF`, `0x4603E020`, `0x0C03E020`, `MCU_CPSW0`, `ALE_TBLCTL`, `CPSW9G`; model `ALE_TBLCTL`
- `cpsw-65095907`: read `0x4603E020`, `0x4603E03C`, `0x4603E038`, `0x4603E034`, `MCU_CPSW0`, `ALE_TBLCTL`, `ALE_TBLW0`; model -
- `cpsw-301be43b`: read `0x0C03E000`, `0x8015`, `0x80000002`, `CPSW0`, `TBLW0`, `TBLW1`, `POLICECFG3`; model -
- `cpsw-21c14985`: read `0x8016`, `POLICECFG0`; model -
- `cpsw-91c8a1a4`: read `0x0C03E100`, `0x0C03E11C`, `0x0C03E120`, `0x0C03E124`, `0x0C03A2C4`, `CPSW9G`, `PIR_IDLE_INC_VAL`, `POLICECFG0`; model `CIR_IDLE_INC_VAL`
- `cpsw-bcfa2c00`: read `0x0C03A2C4`, `CPSW9G`, `PIR_IDLE_INC_VAL`, `RED_DROP_EN`, `ALE_POL_MATCH_RED`; model -
- `cpsw-58f8adee`: read `0x0C03E010`, `0x0C03E044`, `0x0C03A290`, `PORTCTL1`, `BCAST_LIMIT`, `ALE_CONTROL`, `STAT_1`, `ALE_RATE_LIMIT_DROP`; model `ALE_PRESCALE`
- `cpsw-c74303db`: read `0x0C03E034`, `0x0C03E038`, `0x0C03E03C`, `0x0C03E020`, `CPSW9G`, `ALE_TBLW2`, `ALE_TBLCTL`, `TBLW0`; model -
- `cpsw-d8faafcb`: read `0x4603E034`, `0x4603E038`, `0x20640000`, `0x4603E03C`, `0x4603E020`, `0x80000000`, `0x4603E008`, `MCU_CPSW0`; model `CPSW2G`, `NO_LEARN_MASK`, `CPSW9G`
- `cpsw-352dc217`: read `0x0C03A0CC`, `VID_INGRESS_CHECK`, `ALE_MULT_SA_DROP`, `ALE_VID_INGRESS_DROP`; model `CPSW_VLAN_LTYPE`
- `cpsw-b6767005`: read `0x01000004`, `0x80000000`; model `POLICECFG0`, `DEST_PORTS`
- `cpsw-305af6f2`: read `0x0C03E00C`, `CTRL2`, `TRK_EN_DST`; model `TRK_BASE`
- `cpsw-5ee9b336`: read `0x0C03E044`, `0x0C03A234`, `PORTCTL1`, `STAT_1`; model `NO_LEARN`
- `cpsw-bc9bf75f`: read `MIRROR_SEN`, `MIRROR_SP`, `MIRROR_TOP`; model `MIRROR_TOP`
- `cpsw-30b028a7`: read `0x0C000F00`, `CPSW0`, `USER_PHY_SEL_0`, `LINKINT_ENABLE`, `LINK_INT_MASK_CLEAR`, `LINK_INT_RAW`, `LINK_INT_MASKED`; model `LINK_INT_MASK_SET`, `MDIO_PEND`
- `cpsw-67fb4e6a`: read `0x46000F04`, `0x80400000`, `0x46000F80`, `MCU_CPSW0`; model `CPSW_MDIO_USER_ACCESS_REG`
- `cpsw-1e9b8e62`: read `0x46000F34`, `0x80000000`, `0x46000F80`, `0x80400000`, `MCU_CPSW0`; model `CPSW_MDIO_POLL_REG`, `CPSW_MDIO_USER_ACCESS_REG`, `MANUAL_IF`, `CPSW_MDIO_ALIVE_REG`, `CPSW_MDIO_LINK_REG`
- `cpsw-5e90c944`: read `0x46000F80`, `0x805F0000`, `MCU_CPSW0`; model `CPSW_MDIO_USER_ACCESS_REG`
- `cpsw-bbe90164`: read `0x46000F34`, `0x80000000`, `0x46000F30`; model `CPSW_MDIO_MANUAL_IF_REG`, `MDIO_PIN`, `MDIO_OE`
- `cpsw-a951be54`: read `0x46000F84`, `0x46000F10`, `MCU_CPSW0`, `USER_PHY_SEL_0`, `LINKINT_ENABLE`, `PHYADR_MON`; model `CPSW_MDIO_LINK_INT_RAW_REG`, `CPSW_MDIO_LINK_INT_MASKED_REG`
- `cpsw-14aaf833`: read `0x0C0223A0`, `0x0C03A200`, `0x0C020010`, `0x0C03A434`, `CPSW0`, `STAT_1`; model `SOFT = 1`, `FREE = 0`
- `cpsw-a7da7570`: read `0x0C02001C`, `0x0C03A434`, `CPSW0`, `SOFT_IDLE`, `STAT_2`; model `SOFT_IDLE`
- `cpsw-3ab15a7e`: read `0x0C020014`, `0x80000001`, `0x0C03A200`, `0x0C03D028`, `CPSW0`, `STAT_PORT_EN`, `STAT_1`, `INT_ENABLE`; model `STAT_PEND`, `STAT_PORT_EN`
- `cpsw-85c8efb4`: read `0x0C020004`, `0x0C03E008`, `0x0C022014`, `CPSW9G`, `CPSW_CONTROL`, `ALE_CONTROL`, `PORT_VLAN`; model `CPSW_CONTROL`, `VLAN_AWARE`, `ALE_CONTROL`
- `cpsw-5cacf1e5`: read `0x02A21000`, `0x0C021004`, `0x0C020004`, `0x0C03A37C`, `0x0C03A17C`, `CPSW0`, `ECC_VECTOR`, `ECC_ERR_CTRL1`; model `FORCE_SEC`, `FORCE_DED`, `ECC_CRC_MODE`, `RX_ECC_ERR_EN`, `TX_ECC_ERR_EN`, `ECC_ERR_STAT2`, `ECC_ROW`, `ECC_ERR_STAT1`
- `cpsw-3256ee50`: read -; model `MAC_CONTROL`
- `cpsw-0deef069`: read `0x0C022000`, `0x0C032000`, `0x0C022060`, `CPSW0`, `EST_CONTROL`; model `EST_FILL_EN`, `EST_FILL_MARGIN`
- `cpsw-0ae3bdc4`: read `0x46020004`, `0x46022004`, `0x46032000`, `MCU_CPSW0`, `CPSW_CONTROL`, `EST_ENABLE`, `EST_PORT_EN`; model `EST_ENABLE`, `EST_PORT_EN`
- `cpsw-f3841e70`: read `0x4602002C`, `0x46022030`, `0x100000`, `0x46022034`, `0x1000`, `0x4600000C`, `0x46022038`, `MCU_CPSW0`; model `IDLE2LPI`, `LPI2WAKE`, `EEE_PRESCALE`, `CPPI_ICLK`, `EEE_EN`, `EEE_STATUS`, `WAIT_IDLE2LPI`, `TX_LPI`
- `cpsw-0c2eeab2`: read `0x46022140`, `0x4603A3C0`, `MCU_CPSW0`, `CPPI_ICLK`, `ENET_PN_TX_PRI_DROP`; model `PRI_CIR_REG`, `CPPI_ICLK`
- `cpsw-ce8c5b8f`: read `0x0C022008`, `0x0C022140`, `0x0C03A000`, `CPSW0`, `MAX_BLKS`, `PRI_CIR_0`, `CPPI_ICLK`; model `PN_MAX_BLKS`, `TX_MAX_BLKS`, `PN_PRI_CTL`, `TX_HOST_BLKS_REM`
- `cpsw-94242c28`: read `0x46022050`, `0x46022040`, `MCU_CPSW0`; model `CPSW_PN_FIFO_STATUS_REG`, `TX_E_MAC_ALLOW`, `CPSW_PN_IET_CONTROL_REG`, `MAC_PREMPT`, `CPSW_CONTROL`, `IET_ENABLE`, `IET_PORT_EN`
- `cpsw-e8f10f08`: read `0x46022044`, `MCU_CPSW0`; model `CPSW_PN_IET_STATUS_REG`, `MAC_VERIFIED`, `MAC_LINKFAIL`, `MAC_VERIFY_FAIL`, `MAC_VERIFY_CNT`
- `cpsw-ad63a7e1`: read `0x0C022000`, `0x0C03D034`, `CPSW0`, `ESTF1`, `EST_CONTROL`, `EST_TS_EN`, `EST_TS_FIRST`; model `EST_TS_FIRST`
- `cpsw-ab629eec`: read `0x22310`, `CPSW0`, `TS_CTL`, `TX_ANNEX_F_EN`, `MSG_TYPE_EN`; model `TX_PRI`
- `cpsw-b1f7d802`: read -; model -
- `cpsw-c64a6809`: read -; model -
- `cpsw-dccdcdc4`: read `0x0C0233AC`, `0x01000004`, `CPSW0`; model -
- `cpsw-490aab7b`: read `0x0C03E134`, `0x0C021008`, `FLOW_ID_OFFSET`; model `DEFTHREAD_EN`, `FLOW_ID_OFFSET`
- `cpsw-4ad98b47`: read `0xffff`, `0x46022340`, `MCU_CPSW0`; model `MAC_CONTROL`, `RX_FLOW_EN`, `SA_H`, `SA_L`, `MAC_RX_PAUSETIMER`
- `cpsw-fd96d0b8`: read `0x0C02201C`, `0x00019000`, `0x0101`, `0x0001`, `0xffff`, `CPSW9G`, `RX_FLOW_PRI`, `MAC_CONTROL`; model `CPSW_PN_PRI_CTL_REG`, `RX_FLOW_PRI`, `RX_PRI_MAP`, `MAC_RXN_PAUSETIMER_REG`
- `cpsw-e619f26f`: read `0x01000000`, `0x0001`, `0xFFFF`, `0x46022380`, `MCU_CPSW0`, `MAC_CONTROL`, `TX_FLOW_EN`, `GMII_EN`; model `CPSW_PN_PRI_CTL_REG`, `TX_FLOW_PRI`, `MAC_TXN_PAUSETIMER_REG`
- `cpsw-b09be140`: read `CPSW9G`; model `PORT_VLAN`, `FORCE_UNTAGGED_EGRESS`, `UVLAN_UNTAG`
- `cpsw-3ce5b3a7`: read `0x46022330`, `0x46020004`, `MCU_CPSW0`, `RX_CEF_EN`, `RX_MAXLEN`, `P0_TX_CRC_REMOVE`; model `RX_CEF_EN`, `RX_MAXLEN`, `CPSW_CONTROL_REG`, `P0_TX_CRC_REMOVE`
- `cpsw-ba2ab577`: read `CPSW9G`; model `CPSW_CONTROL_REG`, `P0_TX_CRC_REMOVE`
- `cpsw-4b2774ec`: read `0x46021004`, `MCU_CPSW0`, `P0_CONTROL`; model `IPV4_VALID`, `IPV6_VALID`, `TCP_UDP_N`, `CHECKSUM_ERROR`, `CHECKSUM_ADD`, `CPSW_P0_CONTROL_REG`, `RX_CHECKSUM_EN`
- `cpsw-dc7a2a01`: read `0x0C000110`, `0x0C000120`, `CPSW0`, `MR_LP_ADV_ABILITY`; model `MR_LP_ADV_ABILITY`
- `cpsw-01c73ed1`: read `0x0C000518`, `0x1234`, `0x0C00051C`, `0x5678`, `0x0C000510`, `0x0C000514`, `0x0C000520`, `0x0C000524`; model `MR_AN_COMPLETE`, `MR_AN_ENABLE`, `MR_LP_ADV_ABILITY`, `MR_ADV_ABILITY`, `MR_LP_NP_RX`, `MR_NP_TX`, `MR_NP_LOADED`
- `cpsw-8a9c59fc`: read `0x0C000514`, `0x0C000520`, `CPSW9G`; model `MR_AN_COMPLETE`, `MR_AN_ENABLE`, `MR_LP_ADV_ABILITY`
- `cpsw-db028922`: read `0x0C000114`; model `MR_AN_COMPLETE`
- `cpsw-9108b8a9`: read `0x0C000064`, `SERDES2`; model `CPSW9G`, `QSGMII_STATUS_REG`, `Q0_RX_SYNC`, `Q1_RX_SYNC`
- `cpsw-b9f8d5a5`: read `0x46001100`, `0x46000F28`, `0x46000F80`, `0x80400000`, `0x46001014`, `0x46000F20`, `0x46001300`, `MCU_CPSW0`; model `INTR_VECTOR_REG`, `INTR_VECTOR_REG_OUT_PULSE`
- `cpsw-81495936`: read `0x46021050`, `MCU_CPSW0`, `RX_ERROR_HANDLING`; model `CPSW_P0_FIFO_STATUS_REG`, `TX_PRI_ACTIVE`, `TX_PRI_MAP`
- `cpsw-3a5f2e0e`: read `0xFFFF`, `0x46022370`, `MCU_CPSW0`, `MAC_CONTROL`, `TX_FLOW_EN`, `GMII_EN`; model `CPSW_PN_MAC_TX_PAUSETIMER_REG`, `TXN_PAUSETIMER_REG`, `TX_FLOW_EN`
- `cpsw-189f5226`: read `0x0C03E014`, `CPSW0`, `ALE_AGING_CTRL`; model `CPPI_ICLK`, `ALE_AGING_TIMER`, `ALE_PRESCALE`, `CPSW1`, `CPSW9G`, `MCU_CPSW0`
- `cpsw-8486455f`: read `0x0C03D000`, `CPSW0`, `TS_PUSH`, `EVENT_POP`, `INTSTAT_RAW`, `EVENT_0`; model `TS_CONFIG`, `EVNT_FIFO_DEPTH`, `CPSW9G`, `CPSW2G`
- `cpsw-d701ac75`: read `0x0C03D000`, `CPSW0`, `TS_ADD_VAL`, `TS_COMP_HIGH_VAL`, `TS_COMP_VAL`, `TS_COMP_LEN`, `EVENT_1`; model `TS_COMP`, `TS_ADD_VAL`
- `cpsw-ea65c6e5`: read `0x310D0000`, `GENF0`, `COMP_LOW`, `COMP_HIGH`, `SYNC0_OUT`, `TIMESYNC_INTRTR0`; model -
- `cpsw-9f5370e2`: read `0x310D0000`, `GENF0`, `SYNC0_OUT`, `TIMESYNC_INTRTR0`; model `LENGTH = 0`
- `cpsw-5609a45a`: read `0x0C03D000`, `CPSW0`, `INT_ENABLE`, `INTSTAT_RAW`, `EVNT_PEND`; model `INT_TEST`, `INTSTAT_RAW`, `TS_PEND_RAW`
- `cpsw-8a65b5e4`: read `0x0C03D000`, `CPSW0`, `TS_PUSH`, `EVENT_0`; model `SEQUENCE_EN`
- `cpsw-fabf17fa`: read `0x310D0008`; model `NAVSS0_CPTS_0`, `CPTS_RFTCLK_SEL_REG`, `CTRL_MMR`, `NAVSS_CLKSEL`, `CPTS_CLKSEL`, `RFTCLK_SEL`, `REFCLK_SEL`
- `cpsw-573410a0`: read `0x4603D008`, `CPSW2G`, `RFTCLK_SEL`; model `CPSW_CPTS_RFTCLK_SEL_REG`, `CPSW9G`, `MCU_CPSW0`, `CTRL_MMR`, `CPSW_CLKSEL`, `MCU_ENET_CLKSEL`, `CPTS_CLKSEL`, `RFTCLK_SEL`
- `cpsw-3948d340`: read `0x0C023000`, `CPSW9G`, `DEST_PORTS`; model `CPSW_ALE_EGRESSOP`, `CPSW_PN_INTERVLAN_OPX`
- `cpsw-1b3450a7`: read `0x0C03E134`, `CPSW9G`, `ALE_THREADMAPDEF`; model `ALE_THREADMAPDEF`, `DEFTHREAD_EN`, `CPSW_P0_FLOW_ID_OFFSET`
- `cpsw-3dd50b89`: read `0x0C03E0FC`, `0x0C03E100`, `0x0C03E11C`, `0x0C03E120`, `CPSW9G`, `ALE_EGRESSOP`, `POLICECFG0`; model `CPSW_ALE_EGRESSOP`
- `cpsw-b3eb1034`: read `0x03404020`, `0x03404040`; model `CPSW_PSILSS0`
- `cpsw-b2c9c9ef`: read `0x0C03E020`, `0x0C03E034`, `CPSW9G`, `ALE_TBLCTL`, `TBLW2`; model -
- `cpsw-dbedea74`: read `0x0C03E00C`, `0xFFFFFFFF`, `CPSW9G`, `ALE_CTRL2`; model `ALE_CTRL2`, `ALE_PRESCALE`, `ALE_AGING_CTRL`, `ALE_TBLW2`, `ALE_PORTCTL`
- `cpsw-8747d3fe`: read `0x0C03D004`, `0x0C03D00C`, `0x0C03D030`, `0x0C03D020`, `0x0C03D034`, `CPSW9G`, `CPTS_EN`, `TS_PUSH`; model -
- `cpsw-5593f988`: read `0x46022330`, `0x46022334`, `MCU_CPSW0`; model `MAC_CONTROL`, `EXT_EN`, `CPSW_PN_MAC_STATUS_REG`, `EXT_GIG`, `EXT_FULLDUPLEX`
- `cpsw-f4bd4c81`: read `0x46020014`, `0x4603A200`, `0x80000000`, `0x0180026C`, `0x4603D028`, `MCU_CPSW0`, `GICD_ISPENDR27`, `INT_ENABLE`; model `STAT_PEND`, `CPSW_STAT_PORT_EN_REG`, `STAT_PORT_EN`, `TS_PEND_EN`
- `cpsw-f116b12f`: read `GENF0`, `HW1`, `COMP_LOW`; model -
- `cpsw-5cd89787`: read `PPM_LOW`; model -
- `cpsw-34d160b3`: read `HW1`, `TS_SYNC_SEL`; model `TS_SYNC_SEL`
- `cpsw-0ef1082a`: read `TIMER14`, `HW1`; model `GPO_CFG`
- `cpsw-4e1ba2ed`: read -; model -
- `cpsw-6fe3cc1d`: read `INT_TEST`, `INTSTAT_RAW`; model `INT_TEST`, `TS_PEND_RAW`
- `cpsw-c08e12b0`: read `EVENT_0`, `COMP_VAL`; model `TS_COMP`
- `cpsw-cc76043e`: read `0x0C03D000`, `0x00A4006C`, `0x1000E`, `0x0C03D0E0`, `0x0C03D0EC`, `CPSW0`, `HW1`, `TIMESYNC_INTRTR0`; model `CPSW9G`, `POLARITY_INV`, `CPTS_CONTROL`, `TS_COMP_POLARITY`, `TS_COMP_NUDGE`
