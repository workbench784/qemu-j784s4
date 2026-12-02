<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->
# c7x: status

How far the model covers this block, measured against TI's J784S4 TRM (SPRUJ52), and the readings still to be made on real hardware. The terms used here (captured, documented behaviour, open reading, a reading's id, `-`) are explained under "Reading `status.md`" in [the blocks overview](../README.md).

## Register coverage

TRM sections: 6.4

| Registers | Not applicable | In scope | Modelled | Partly modelled | Stub | Missing | Captured |
|---|---|---|---|---|---|---|---|
| 371 | 0 | 371 | 201 | 170 | 0 | 0 | 100.0 % |

Captured = modelled fully or partly, of the registers in scope.

## Open real-hardware readings (81)

Places where the model rests on a value the TRM does not state outright; each waits for a reading on a real J784S4 (areas: c7x). Read: the addresses and registers to read. Model: the names and values the model uses.

- `c7x-a03e91cd`: read `0x78001000`, `0x10000`; model `CLEC_MRR_REG`
- `c7x-33ed09ce`: read -; model `ECR_FLAG = 1`
- `c7x-fd993eeb`: read `0x7800B000`; model `EXT_EVTNUM`
- `c7x-60fcf783`: read `EXT_EVTNUM`, `EFR_16`; model `SOC_EVENTS_OUT_LEVEL`, `SOC_EVENTS_IN`
- `c7x-6ea08608`: read `0x700420`, `DED_STATUS`; model `ESM0`, `ERR_GRP_RAW`, `ECCAGGR0_CORRECTED_ERR_LEVEL`
- `c7x-2d7a965f`: read `0x78011000`; model -
- `c7x-4be8816b`: read `0x7800D000`; model -
- `c7x-475bdcaf`: read `EXT_EVTNUM`; model -
- `c7x-e4de183b`: read `TIMER0`, `EXT_EVTNUM`, `IS_LVL`, `EFR_8`; model `IS_LVL`
- `c7x-8d693a15`: read `EXT_EVTNUM`, `IS_LVL`; model -
- `c7x-67ad7f20`: read `DED_STATUS`, `ESM0`; model `ENABLE_CLR`
- `c7x-29836117`: read `0x6E004000`; model `WBINV_CTRL`, `SRAM_SF_WBINV`, `EMIF_SF_WBINV`, `WBINV_ACTIVE`, `MSMC_CFGS0`, `MSMC2_CFGS0`, `MSMC1_CFGS0`
- `c7x-a4ffa4ae`: read `0x6E001000`, `EL3`, `CACHE_CTRL`; model `CACHE_CTRL`, `SZ_TRANSITION`
- `c7x-152b0922`: read `0x03702010`, `0x03703010`; model `NB_THREADMAP`, `NB1`, `NB0`
- `c7x-1794825a`: read `0x43000064`, `TDA4VP88`; model `TDA4VP88`, `DEVICE_FEATURE1`, `C71_CORE3`
- `c7x-132c43c3`: read `0x4102C100`, `0x7A001000`, `MRR_512`; model `MRR_512`
- `c7x-695cca94`: read `0x02400024`, `0x0240002C`, `0x7800A000`, `0x7800A0FC`, `TIMER0`, `EFR_0`, `EFR_8`, `EFR_39`; model `SOC_EVENTS_IN_IN`, `GIC500SS_SPI_IN`
- `c7x-f697d4a7`: read `0x4D20010980`, `0x4D20010940`, `0x00700420`, `CORE1`, `ECC_AGGR`, `DED_ENABLE_SET_REG0`, `DED_STATUS_REG0`, `ESM0`; model `ESM_EVENTS_OUT_LEVEL_7`
- `c7x-c746e911`: read `0x4D20000180`, `0x4D20000140`, `0x00700420`, `DED_ENABLE_SET0`, `DED_STATUS0`, `MSMC_ECC_AGGR0`, `ESM0`, `RAW1`; model `MSMC_ECCAGGR0`, `ESM0`, `COMPUTE_CLUSTER0`, `MSMC_ECC_AGGR0`
- `c7x-46fb8f74`: read `0x00100104`, `0x7800a000`, `0x00100184`, `0x78024000`, `IPC_SET1`, `EFR_0`, `ECR_2`; model `SOC_EVENTS_IN_IN`, `CTRL_MMR0`, `IPC_SET`
- `c7x-4188b7ff`: read `PROC_REQUEST`, `SET_CONFIG`, `GET_STATUS`; model `SET_CONFIG`, `L2_PIPELINE_LATENCY`, `L2_ACCESS_LATENCY`
- `c7x-070ce4c7`: read `0x45A05008`, `0x45A0500C`, `SET_CONFIG`; model `DMSC_BOOT`, `RST_VEC_LO`, `HI_CP`, `SET_CONFIG`, `GET_STATUS`
- `c7x-2376d8df`: read `0x45A05004`, `GET_STATUS`; model `CP_CONFIG`, `L2PIPELINE_LAT`, `L2ACCESS_LAT`, `SET_CONFIG`, `L2_PIPELINE_LATENCY`, `L2_ACCESS_LATENCY`, `GET_STATUS`
- `c7x-c7d1f648`: read `0x6E006000`, `0x6e006000`, `0x68806000`, `SBNDCOH0`; model `SBNDCOH0`, `SBNDM_NRT`, `MSMC_CFGS0`, `MSMC2_CFGS0`, `MSMC1_CFGS0`
- `c7x-cc4888e8`: read `0x6E001000`, `0x707FFFF0`, `EL3`, `CACHE_CTRL`; model `CACHE_CTRL`, `CACHE_SIZE`, `MSMC_CFGS0`, `MSMC2_CFGS0`, `SZ_TRANSITION`
- `c7x-3c9e39c4`: read `0x6E004000`, `CACHE_SIZE`; model `WBINV_CTRL`, `SRAM_SF_WBINV`, `EMIF_SF_WBINV`, `MSMC_CFGS0`, `MSMC2_CFGS0`, `WBINV_ACTIVE`
- `c7x-d67c8c03`: read `0x68A0A100`, `0x0000000080001230`, `0x68A0A580`, `SCR_GS`, `SCR_S`; model `DRU_MMU_TDAR`, `TDAR_GS`, `TDAR_S`, `S1_EN`, `SCR_GS`, `SCR_S`, `S2_EN`, `DRU_MMU_TDRR`
- `c7x-1ce845af`: read `0x68804000`; model `WBINV_CTRL`, `SRAM_SF_WBINV`, `EMIF_SF_WBINV`, `WBINV_ACTIVE`, `MSMC1_CFGS0`, `MSMC_CFGS0`, `MSMC2_CFGS0`
- `c7x-b4c2eb01`: read `0x68A0A280`, `0x68A0A200`; model `DRU_MMU_TLB_INV`, `DRU_MMU_TLB_INVC`
- `c7x-31cc729a`: read `0x10000`, `0x68A0A2C0`, `0x68A0A300`, `0x68A0A340`; model `DRU_MMU_TLB_DBG`, `TLB_DBG_DATA0`, `DATA0`
- `c7x-c611ea8c`: read -; model -
- `c7x-f1f805da`: read -; model -
- `c7x-8dc01104`: read `0x31F84044`, `0x31F840C4`, `MSGSTATUS_1`; model -
- `c7x-0b7421d0`: read `0xc400`, `GET_STATUS`; model `GET_STATUS`
- `c7x-dce18392`: read `0xFFFFFF03`, `ECHO_REPLY`; model `RP_MBOX_SHUTDOWN`, `RP_MBOX_SHUTDOWN_ACK`, `RP_MBOX_SUSPEND_SYSTEM`, `RP_MBOX_SUSPEND_ACK`, `ECHO_REQUEST`
- `c7x-cbd9cae9`: read `HANDSHAKE_RESPONSE`; model `HANDSHAKE_RESPONSE`, `RPMESSAGE_ANY`, `MPU1`, `MCU2_0`
- `c7x-bc51e9aa`: read `0x78001000`, `0x78011000`, `0x78013000`, `0x7800A000`, `MRR_0`, `IS_LVL`, `EFR_0`; model `CLEC_EVT_CFG_MRR`
- `c7x-135025c6`: read `0x7a001000`; model `CLEC_EVT_CFG_MRR`, `EXT_EVTNUM`
- `c7x-a28339f5`: read `0x78051000`, `0x78053000`, `0x7800B000`, `0x78054000`, `ESR_5`, `EDR_0`, `ECR_5`; model `EXT_EVTNUM`, `CSL_CLEC_RTMAP_SYS`, `SOC_EVENTS_OUT_LEVEL`, `CSL_CLEC_RTMAP_DISABLE`
- `c7x-d9f6e051`: read `0x78051000`, `0x78053000`, `0x01800240`, `0x018002C0`, `0x78054000`, `ESR_5`, `GICD_ISPENDR16`, `GICD_ICPENDR16`; model `SOC_EVENTS_OUT_LEVEL`, `ECR_FLAG`
- `c7x-ad501f2f`: read `0x78001000`, `0x10000`; model `EXT_EVTNUM`, `C7X_COREPAC`, `C7X_EVTNUM`
- `c7x-1efe934e`: read `0x78051000`, `0x78053000`, `0x7800B000`, `0x7800A000`, `0x78054000`, `ESR_5`, `ECR_5`; model `ECR_FLAG`
- `c7x-c6dafe3b`: read `0x78011000`, `0x78000004`, `EL2`, `MRR_1`, `ESR_EL2`, `EL3`, `ESR_EL3`; model -
- `c7x-5c2b64dd`: read `0x41020D00`, `0x7A081000`, `0x7800D000`, `0x41020E00`, `0xC1020E00`, `0x7A091000`, `MRR_520`, `MRR_521`; model -
- `c7x-8ad48468`: read `0x79001000`, `0x79004000`, `0x7800A020`, `TIMER0`, `MRR_256`, `IS_LVL`, `ECR_256`, `EFR_8`; model `IS_LVL`
- `c7x-d96d7626`: read `0x7800C000`, `0x7800c000`, `EL2`; model -
- `c7x-0462da44`: read `0x78021000`, `0x78023000`, `0x7800a000`, `0x78024000`, `MRR_2`, `ESR_2`, `EFR_0`, `ECR_2`; model `CLEC_EVT_CFG_ESR`
- `c7x-4bc87684`: read `0x78001000`, `0x78003000`, `0x78004000`, `0x7800a000`, `0x00100100`, `0x00100180`, `MRR_0`, `ESR_0`; model `ECR_FLAG`, `IS_LVL`
- `c7x-0f4e519f`: read `0x7800A068`, `MCU_TIMER0`, `SPI_IN`, `CTRLMMR_WKUP`, `MAIN_WARM_RST_CTRL`, `EFR_26`; model `IS_LVL`
- `c7x-b2d08aa4`: read `0xC000`, `0xC100`, `0xC400`, `PROC_REQUEST`, `PROC_SET_CONFIG`, `PROC_GET_STATUS`; model `PROC_SET_CONFIG`, `L2_PIPELINE_LATENCY_VALUE`, `L2_ACCESS_LATENCY_VALUE`
- `c7x-16ddf9c8`: read `SET_DEVICE`; model `SET_DEVICE`, `GET_DEVICE`, `CORE0`
- `c7x-2f1db1f5`: read `0x31F8B000`, `NAVSS0_MAILBOX0`, `IRQ_ENABLE_SET_0`, `MESSAGE_0`, `IRQ_STATUS_CLR_0`; model `IRQ_STATUS_CLR`
- `c7x-9ac2dfb6`: read `0x31F8B000`, `IRQ_ENABLE_SET_0`, `IRQ_STATUS_RAW_0`; model `IRQ_STATUS_RAW`, `IRQ_STATUS_CLR`
- `c7x-c18b192f`: read `0x4A1F840000`, `0x66FCA100`, `VIRT_ALIAS`, `MESSAGE_15`, `MSGSTATUS_15`; model `NAVSS0_ALIAS64K_MAILBOX0_CFG_REGS4`, `NAVSS0_VIRT_ALIAS`
- `c7x-44038af6`: read `0x78001000`, `0x10000`; model `CLEC_MRR_REG`
- `c7x-64d5c55f`: read -; model `EXT_EVTNUM`
- `c7x-3bf1adcc`: read `0x78003000`; model -
- `c7x-1592ad00`: read `0x78000004`, `0x78010000`; model -
- `c7x-e8bc4afe`: read `0x7800A004`; model -
- `c7x-941c4a91`: read -; model `ECR_FLAG`
- `c7x-86a36c33`: read `EXT_EVTNUM`, `GICD_ISPENDR`; model `EXT_EVTNUM`, `SOC_EVENTS_OUT_LEVEL`
- `c7x-5b4d2c14`: read -; model `EXT_EVTNUM`
- `c7x-fee86421`: read `TIMER0`, `EFR_0`; model `SOC_EVENTS_IN`
- `c7x-2f079cee`: read `EXT_EVTNUM`, `EFR_16`; model `SOC_EVENTS_IN`
- `c7x-c696a279`: read `0x700420`, `DED_STATUS`; model `ESM0`, `ERR_GRP_RAW`, `ECCAGGR0_CORRECTED_ERR_LEVEL`
- `c7x-657e573c`: read `0x7800D000`; model -
- `c7x-cab741f9`: read `EXT_EVTNUM`, `GICD_ISPENDR`, `GIC500`; model `EXT_EVTNUM`
- `c7x-a98bb728`: read `TIMER0`, `EXT_EVTNUM`, `IS_LVL`, `EFR_8`; model `IS_LVL`
- `c7x-505fa24b`: read `EXT_EVTNUM`, `IS_LVL`; model -
- `c7x-9778fdff`: read `DED_STATUS`, `ESM0`; model `ENABLE_CLR`
- `c7x-d268b8fb`: read `ESM0`; model `SEC_STATUS_REG0`, `DED_STATUS_REG0`
- `c7x-4bc2fc7f`: read `0x78011000`, `EL2`; model -
- `c7x-ce9e8819`: read -; model -
- `c7x-2f051c1e`: read -; model -
- `c7x-0b4700e0`: read -; model `SHUTDOWN_ACK`
- `c7x-aa21c4c2`: read -; model -
- `c7x-a0657d0a`: read `REMOTE_SERVICE_TEST`; model -
- `c7x-9f6b0346`: read -; model -
- `c7x-0b55e293`: read -; model `ECHO_REQUEST`
- `c7x-b5a83eec`: read -; model -
- `c7x-fefe00b2`: read -; model -
