<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->
# safety: status

How far the model covers this block, measured against TI's J784S4 TRM (SPRUJ52), and the readings still to be made on real hardware. The terms used here (captured, documented behaviour, open reading, a reading's id, `-`) are explained under "Reading `status.md`" in [the blocks overview](../README.md).

## Register coverage

TRM sections: 12.10, 12.10.1, 12.10.2, 12.10.3, 12.10.5, 12.10.6, 12.10.6.3

| Registers | Not applicable | In scope | Modelled | Partly modelled | Stub | Missing | Captured |
|---|---|---|---|---|---|---|---|
| 1012 | 0 | 1012 | 814 | 177 | 21 | 0 | 97.9 % |

Captured = modelled fully or partly, of the registers in scope.

## Open real-hardware readings (108)

Places where the model rests on a value the TRM does not state outright; each waits for a reading on a real J784S4 (areas: safety). Read: the addresses and registers to read. Model: the names and values the model uses.

- `safety-a73f8cf0`: read `SEC_STATUS_REG0`, `CORE0`, `ESM0`, `DED_STATUS`, `MCU_I3C0_S`, `MCU_ESM0`; model `CORE2`, `CORE0`, `ESM0`, `MCU_I3C`
- `safety-d851ae83`: read `ECC_CTRL`; model `ECC_ENABLE`
- `safety-bf8be97c`: read `EDP0`, `DED_STATUS_REG0`; model -
- `safety-aaa9283a`: read `SEC_STATUS_REG0`; model -
- `safety-710ce08d`: read `0x02A6000C`, `NUM_RAMS`, `ESM0`, `VPAC1`; model `VPAC0`, `PAC_BASE`
- `safety-a79e33fd`: read `0x31002000`, `NAVSS0_VIRTSS_ECC_AGGR_0`, `ECC_CBASS_CTRL`, `ECC_CBASS_ERR_CTRL1`, `ECC_CBASS_ERR_STAT1`, `INJ_UNC_PEND`; model `FORCE_DE`, `INJ_UNC_PEND`, `ERR_BIT`
- `safety-5dcbf433`: read `0x40700000`, `0x40700002`, `0x40700001`, `MCU_MCAN0`, `ECC_REV`; model -
- `safety-895bd5b0`: read `0x31F70000`, `0x31F70031`, `NAVSS0_MCRC`; model `CRC_INT_OFFSET_REG`
- `safety-2820ae9a`: read `0x42080400`, `WKUP_OSC0_XI`, `HFOSC0`, `WKUP_ESM0`, `MCU_ESM0`; model `HFOSC0`, `WKUP_ESM0`
- `safety-c8e3072f`: read `0x47200080`, `0x43019008`, `0x4301900C`, `0x43018174`, `ECC_SEC_ENABLE_SET_REG0`, `MAIN_WARM_RST_CTRL`; model `MCUM_MCU_ECC_AGGR0`, `SW_MAIN_WARMRST`, `SW_MAIN_POR`
- `safety-c62c7aa7`: read `0x007006a0`, `0x43019008`, `0x4301900C`, `0x43018174`, `0x00700044`, `0x00700004`, `ESM0`, `RTI0`; model `SW_MCU_WARMRST`, `MCU_RESET`, `ESM_RST`, `ESM_POR_RST`, `SW_MAIN_WARMRST`, `RESET_REQ`, `ESM0`
- `safety-d2ed0dfb`: read `0x4D10010000`, `0x4D100C0000`, `0x40F80520`, `AW7`, `MSMC1_PBIST7`, `MCU_R5FSS0_VIM`; model `MSMC_PBIST_CPU_INTR_OUT_0`, `MCU_R5FSS0`, `INTR_IN`, `AW4`, `MSMC1`
- `safety-c7b7fd11`: read `0x4D10010000`, `0x00700420`, `ESM0`, `RAW1`; model -
- `safety-19c62d6e`: read `0x40800458`, `0x42080438`, `0x00700040`, `0x40800440`, `0x40800040`, `0x42080420`, `ESM0`, `MCU_ESM0`; model `ESM0`, `MCU_ESM0`, `WKUP_ESM0`
- `safety-3ad920cf`: read `0x007006a0`, `0x00010000`, `SOC_SAFETY_ERROR`, `MCU_SAFETY_ERROR`, `RTI0`, `ESM0`; model `ESM0`, `MCU_SAFETY_ERROR`, `MCU_ESM0`, `WKUP_ESM0`, `ESM_MCU_DELAY1`
- `safety-80d4e94e`: read `0x0010C040`, `0x0010C058`, `0x0010C05C`, `0x0010D008`, `0x0010D00C`, `CTRL_MMR0`, `BIST_RUN`, `BIST_DONE`; model `BIST_RUN`, `BIST_DONE`, `BIST_RUNNING`
- `safety-c254d54d`: read `0x02A24000`, `0x02A25000`, `ECC_AGGR_REV`; model -
- `safety-bc545bbc`: read `0x02AC0000`, `ECC_CTRL`, `FORCE_DED`, `ESM0`; model `DSS_EDP0`, `ESM0`
- `safety-40db37f1`: read `0x4D200C000C`, `0x4D200C0040`, `SEC_STATUS_REG0`; model `COMPUTE_CLUSTER0_CFG_WRAP_0`, `GIC500SS`
- `safety-a90bfb45`: read `0x02A21080`, `0x02A21008`, `0x02A21014`, `0x02A21040`, `0x00700520`, `CPSW9G`, `SEC_ENABLE_SET_REG0`, `ECC_VECTOR`; model `FORCE_SEC`, `FORCE_DED`
- `safety-081de5c7`: read `0x31000000`, `0x31001000`, `0x03701000`, `0x28380000`; model `ECC_REV`, `NAVSS0`, `NAVSS0_VIRTSS_ECC_AGGR_0`, `ECC_AGGR10`, `NAVSS512J7AM`, `MCU_NAVSS0`, `MCU_NAVSS0_UDMASS_ECC_AGGR0`
- `safety-2dd212e5`: read `0x3100000C`, `0x3100100C`, `0x0370100C`, `0x2838000C`; model `ECC_AGGR_STAT`, `NUM_RAMS`, `NAVSS0`, `MCU_NAVSS0`
- `safety-c80fc4e8`: read `0x4D10000180`, `0x4D10000170`, `0x4D10000174`, `EL3`, `MSMC_PBIST0`; model `FEDCBA98_76543210`
- `safety-dc4c2d22`: read `0x02A24000`, `MMCSD0`, `ECC_CTRL`, `FORCE_SEC`, `ESM0`; model `CSI_TX`
- `safety-081ad0dc`: read `0x00700420`, `0x4D20010000`, `ESM0`, `ECC_VECTOR`, `ECC_CTRL`, `FORCE_DED`, `FORCE_N_ROW`, `ERROR_ONCE`; model `ESM0`
- `safety-3dcbd0af`: read `0x02A23000`, `0x02A2300C`, `0x4070C000`, `0x4070C00C`, `0x02A23080`, `0x02A23008`, `0x02A23014`, `0x02A23040`; model `SA2_UL0`, `MCU_SA3_SS0`, `SA_UL`, `ECC_REV`, `ECC_AGGR_STAT`, `NUM_RAMS`
- `safety-f45b5f34`: read `0x40f0c000`, `0x4300c2c0`, `MCU_BOOTMODE[9:8]`, `POST_STAT`; model `BIST_DONE = 0`
- `safety-0ad2b5d3`: read `0x4BF1F70140`, `0x31F70140`, `MCRC_BUS_SEL`; model `NAVSS0_MCRC_0`, `VIRT_ALIAS`, `ALIAS64K`
- `safety-5d02b626`: read `0x4B01002080`, `0x31002080`, `0x4BF1002080`, `0x310020C0`, `SEC_ENABLE_SET_REG0`; model `NAVSS0_VIRT_ALIAS`, `NAVSS0_VIRTSS_ECC_AGGR_0`
- `safety-80651dfe`: read `0x00700004`, `0x40800004`, `0x42080004`, `ESM_INFO`, `ESM_PLS_EVENT_IN`, `PULSE_GROUPS`; model `ESM0`, `MCU_ESM0`, `WKUP_ESM0`
- `safety-58e43046`: read `0x42080000`, `WKUP_ESM0`, `PWMH_PRE`, `PWML_PRE`, `PIN_CTRL`, `PIN_STS`; model -
- `safety-c507790b`: read `0x42080438`, `0x40800008`, `0x40800414`, `0x40800400`, `0x40800044`, `0x40800404`, `0x40800418`, `0x40800040`; model `ESM_EN = 0`
- `safety-be6d34a7`: read `0x40800410`, `0x4080004c`, `0x4080000c`, `0x4080004C`, `0x4080000C`, `0x40800000`, `MCU_ESM0`, `INT_PRIO_0`; model `ESM_SFT_RST`, `ESM_EN`, `PIN_CTRL`, `PIN_CNTR_PRE`, `SFT_RST`
- `safety-c28a891d`: read `0x40800000`, `0x40800408`, `0x40800414`, `0x40800400`, `0x40800404`, `MCU_ESM0`, `INTR_EN`, `PIN_EN`; model `ESM_STS`, `ESM_ERR_STS`, `ESM_RAW`
- `safety-7c0f06db`: read `0x42080044`, `0x40800044`, `0x00700044`; model `ESM_PIN_STS`
- `safety-01686e98`: read `0x00700008`, `0x00700040`, `ESM0`, `ESM_SOC`, `SOC_SAFETY_ERROR`; model `PWM_EN`, `ESM_PIN_CTRL`, `ESM0`, `WKUP_ESM0`, `MCU_ESM0`, `ESM_EN`
- `safety-00d2825b`: read `0x42080004`, `SYS_RESET`, `SW_MCU_WARMRST`; model `ESM_INFO`, `LAST_RESET`
- `safety-c6f60090`: read `0x31002000`, `NAVSS0_VIRTSS_ECC_AGGR_0`, `ECC_AGGR_ENABLE_SET`, `ECC_AGGR_STATUS_SET`, `ESM0`, `ECC_AGGR_STATUS_CLR`; model `ECC_AGGR_STATUS`, `ECC_AGGR_STATUS_SET`, `ECC_DED_INT`, `ECC_AGGR_ENABLE`
- `safety-7e27658a`: read `0x02A24200`, `0x02A24208`, `0x007004A0`, `MMCSD0`, `AGGR_ENABLE_SET`, `AGGR_STATUS_SET`, `ESM0`; model `AGGR_STATUS`
- `safety-4738fd3a`: read `MCU_MSRAM_1MB0`, `ECC_VECTOR`, `ECC_ERR_STAT1`, `CTR_REG_ERR`, `DED_STATUS_REG0`, `CLR_CTRL_REG_ERR`, `ECC_ERR_STAT3`; model `CTR_REG_ERR`, `SVBUS_TIMEOUT_ERR`, `ECC_DED_INT`, `CLR_CTRL_REG_ERR`, `CLR_SVBUS_TIMEOUT_ERR`
- `safety-5f3a1ea0`: read `0x4070B000`, `0x41C00100`, `ECC_VECTOR`, `ECC_CTRL`, `DED_ENABLE_SET_REG0`, `DED_STATUS_REG0`; model `ECC_CHECK`, `ECC_ENABLE`, `ECC_DED`, `ECC_ERR_STAT2`
- `safety-65f83dcb`: read `0x4070B000`, `0x41C00100`, `ECC_ERR_CTRL1`, `ECC_CTRL`, `FORCE_SEC`, `ERROR_ONCE`, `SEC_ENABLE_SET_REG0`, `SEC_STATUS_REG0`; model `FORCE_N_ROW`, `ECC_SEC`, `ECC_BIT1`, `ECC_DED`, `ECC_ERR_STAT2`, `ERROR_ONCE`
- `safety-76e92e21`: read `MSMC0`, `ECC_CBASS_CTRL`, `ECC_CBASS_ERR_CTRL1`, `ECC_CBASS_ERR_STAT1`, `INJ_UNC_PEND`; model `FORCE_DE`, `INJ_UNC_PEND`, `ERR_BIT`
- `safety-65a3cd90`: read `0x31002000`, `NAVSS0_VIRTSS_ECC_AGGR_0`, `FORCE_SE`, `ECC_CBASS_CTRL`, `ERR_CTRL1`, `ERR_GRP`, `ERR_BIT`, `INJ_COR_PEND`; model `ECC_CBASS_ERR_STAT1`, `ERR_GRP`, `ECC_CBASS_ERR_STAT2`, `ERR_BIT`
- `safety-580d1fdb`: read `ECC_CBASS_CTRL`, `ECC_CBASS_ERR_CTRL1`, `FORCE_DE`, `ERR_BIT`; model `ECC_CBASS_ERR_STAT2`, `ERR_BIT`, `ECC_BIT1`, `FORCE_SE`, `FORCE_DE`
- `safety-a59dc3f4`: read `0x02AE0000`, `FORCE_SE`, `ECC_CBASS_CTRL`, `ERR_CTRL1`, `ECC_CBASS_ERR_STAT1`, `INJ_COR_PEND`, `ERR_BIT`; model `ECC_CBASS_CTRL`, `ECC_PATTERN`, `ERR_GRP`, `ERR_BIT`
- `safety-e5eb6954`: read `0x02A30000`, `CSI_RX_IF0`, `ECC_VECTOR`; model `ECC_CTRL`, `ECC_ENABLE`, `ECC_CHECK`, `ENABLE_RMW`
- `safety-f028819d`: read `0x02A30000`, `CSI_RX_IF0`, `DED_ENABLE_SET_REG0`, `ECC_VECTOR`, `SEC_STATUS_REG0`, `DED_STATUS_REG0`; model `ECC_SEC`, `ECC_DED`, `ECC_OTHER`, `ECC_ERR_STAT1`, `PARITY_ERR`, `CTR_REG_ERR`, `CLR_ECC_SEC`, `CLR_ECC_DED`
- `safety-f528c0d4`: read `0x4070B000`, `MCU_MSRAM_1MB0`; model `RD_SVBUS`
- `safety-695efcae`: read `0x40700000`, `0x40700040`, `0x40700140`, `0x40700008`, `0x00208000`, `0x40700020`, `MCU_MCAN0`, `ECC_VECTOR`; model `ECC_SEC_STATUS_REG`, `ECC_DED_STATUS_REG`, `ECC_ERR_STAT1`
- `safety-eafb3dc1`: read `0x40100000`, `MCU_DCC0`, `CLKSRC1`; model -
- `safety-0929df3a`: read `MCU_DCC0`, `CLK_12M_RC`, `MCU_SYSCLK0`, `COUNT0`, `VALID0`, `COUNT1`, `GCTRL2`; model `FIFO_NONERR`, `COUNT0`, `VALID0`, `COUNT1`
- `safety-82e6eddf`: read `MCU_DCC0`, `COUNT1`; model -
- `safety-95afe7ab`: read `0x40100000`, `MCU_DCC0`, `CLKSRC0`, `CLKSRC1`, `CNTSEED0`, `VALIDSEED0`, `CNTSEED1`, `GCTRL2`; model -
- `safety-24ae97f0`: read `0x40100000`, `MCU_DCC0`, `CLKSRC0`, `CLKSRC1`, `CNTSEED0`, `VALIDSEED0`, `CNTSEED1`; model -
- `safety-6ae9f972`: read `0x31F70000`, `NAVSS0_MCRC`, `TIME_OUT`; model -
- `safety-1045717f`: read `0x31F70000`, `NAVSS0_MCRC`, `PCOUNT1`, `SCOUNT1`, `CRC_REGL1`, `CTRL2`, `PSA_SIGREGL1`; model `CRC_REG`
- `safety-5f2dc4e2`: read `NAVSS0_MCRC`, `CRC_REG`; model -
- `safety-5c9f598a`: read `0x31F70000`, `NAVSS0_MCRC`, `PCOUNT1`, `SCOUNT1`, `CRC_REGL1`, `PSA_SIGREGL1`; model `CRC_REG`
- `safety-7d5d13a3`: read `0x31F70000`, `NAVSS0_MCRC`, `PCOUNT1`, `SCOUNT1`, `CRC_REGL1`, `PSA_SIGREGL1`, `CURSEC1`, `CRC_FAIL`; model -
- `safety-1b7166f1`: read `NAVSS0_MCRC`, `CRC_FAIL`, `TIME_OUT`, `INT_OFFSET`; model -
- `safety-9ed1ae7c`: read `0x31F70000`, `0x31F70010`, `0x31F70060`, `0x31F70064`, `NAVSS0_MCRC_0`, `MCRC_CTRL2`, `PSA_SWRE1`, `PSA_SIGREGL1`; model -
- `safety-cc04ab73`: read `0x31F70010`, `0x1234`, `0x31F70060`, `0x31F70078`, `NAVSS0_MCRC`; model `RAW_DATAREG`, `PSA_SIGREG`, `PSA_SWRE`
- `safety-bf1317ab`: read `0x31F70010`, `0x31F70000`, `0x31F70060`, `NAVSS0_MCRC`; model `PSA_SWRE`, `PSA_SIGREG`
- `safety-5f4a1796`: read `0x11223344`, `0x31F70060`, `0x31F70061`, `NAVSS0_MCRC`; model -
- `safety-bfab9f11`: read `NAVSS0_MCRC`; model `PSA_SECSIGREG`
- `safety-49eaf216`: read `0x033C0000`, `PBIST14`; model `PBIST_WRENZ`, `PBIST_PAGE_PGS`
- `safety-b7446b54`: read `0x033C0000`, `PBIST14`, `MARGIN_MODE`, `FSRF0`, `FSRDL0`; model `MARGIN_MODE`
- `safety-f9b0d8ad`: read `0x033C0000`, `PBIST14`, `FSRF0`; model `PBIST_ROM`
- `safety-d8d3614d`: read `PBIST14`; model -
- `safety-23c82830`: read -; model `FSRF0`, `FSRF1`, `FSRDL0`
- `safety-28445fed`: read `0x033C0000`, `PBIST14`, `FSRF0`, `FSRDL0`; model `RF0L`, `RF4U`
- `safety-af02c9fa`: read `0x033C0000`, `PBIST14`, `FSRF0`, `FSRDL0`, `CL1`; model `CA0`, `CL0`
- `safety-55eccb0c`: read `PBIST14`, `RF5L`, `FSRF0`; model `RF0L`, `RF10U`
- `safety-ee7d8817`: read `PBIST14`; model -
- `safety-cc80f88a`: read `0x033C0000`, `PBIST14`, `PBIST_L0`; model `PBIST_CMS`
- `safety-b47c22a5`: read `0x31F70030`, `0x31F70028`, `NAVSS0_MCRC`; model -
- `safety-e7db5bd1`: read `0x0010C000`, `CTRL_MMR0`, `BIST_DONE`, `LBIST_CTRL`, `LBIST_STAT`; model `BIST_DONE`
- `safety-ab93ca39`: read `0x31F70000`, `0x31F70031`, `NAVSS0_MCRC`; model `CRC_INT_OFFSET_REG`
- `safety-f13cf282`: read `0x31F70000`, `NAVSS0_MCRC`, `PCOUNT1`; model -
- `safety-4298f38e`: read `0x40700000`, `0x40700002`, `0x40700001`, `MCU_MCAN0`, `ECC_REV`; model -
- `safety-e4851286`: read `0x02200090`, `0x022000a0`, `RTI0`; model -
- `safety-1abed2ec`: read `0x007006b8`, `0x022000a4`, `0x02200094`, `0x02200090`, `0x0180029c`, `0x0180021c`, `0x02200098`, `ESM0`; model `RTI_INTR_WWD_0`, `RTI0`, `RTI28`, `MCU_RTI0`, `RTI16`
- `safety-23714e07`: read `0x007006b8`, `0x022000A4`, `0x02200094`, `0x02200090`, `0x007006A0`, `RTI0`, `ESM0`, `RAW_21`; model `RTI_INTR_WWD`, `ESM0`, `MCU_ESM0`
- `safety-b696cedc`: read `0x02200000`, `RTI0`, `ESM0`; model `RTI_INTR_WWD`
- `safety-ec12c250`: read `0x02210000`, `0x02210094`, `0x02210090`, `0x022100a0`, `0x00400B44`, `0x00400120`, `RTI1`, `PSC0`; model -
- `safety-cae7f9cf`: read `0x022000A0`, `0x007006a4`, `0x007006A0`, `0x02200098`, `ESM0`, `RAW_21`; model -
- `safety-f5d0469e`: read `RTI0`; model -
- `safety-7e47e5b8`: read `0x022000a8`, `0x02200090`, `0x022000a0`, `0x0220009c`, `0x02200098`, `ESM0`; model -
- `safety-4809e59a`: read `0x02200000`, `0x02200018`, `0x02200014`, `0x02200010`, `RTI0`, `FRC0`, `UC0`; model -
- `safety-bc867b85`: read `0x02200000`, `0x02200018`, `0x02200050`, `0x02200054`, `0x022000b0`, `0x022000ac`, `0x02200088`, `RTI0`; model -
- `safety-43dbb0b3`: read `0x02200010`, `0x02200000`, `0x02200088`, `RTI0`; model -
- `safety-c5d13015`: read `0x02200018`, `0x02200070`, `0x02200074`, `0x02200004`, `0x02200000`, `0x02200088`, `0x02200010`, `RTI0`; model `FRC0`, `UC0`
- `safety-867d83bf`: read `0x02200020`, `RTI0`; model -
- `safety-c3ec1eb2`: read `0x02200014`, `RTI0`; model -
- `safety-fca7c2aa`: read `0x007006b8`, `0x02200094`, `0x022000a8`, `0x02200090`, `0x0220009c`, `0x02200098`, `ESM0`; model -
- `safety-f7e12872`: read `0x022000A0`, `0x00109008`, `0x0010900c`, `0x00108380`, `RTI0`, `CTRL_MMR0`, `WWD0_CLKSEL`; model `MCU_RTI`, `SET_CLOCK_PARENT`
- `safety-41878651`: read `0x022000A0`, `RTI0`, `RTI_CLK`, `SET_CLOCK`; model `RTI_FCLK`
- `safety-54687feb`: read `SEC_STATUS_REG0`, `CORE0`, `ESM0`; model `CORE2`, `CORE0`, `ESM0`
- `safety-9ae645cf`: read `DED_STATUS_REG0`, `MCU_I3C0_S`, `MCU_ESM0`; model `MCU_I3C`, `PCLK_ECC_UNCORR`, `MCU_ESM0`, `SCLK_ECC_UNCORR`
- `safety-378df13f`: read `ECC_CTRL`; model `ECC_ENABLE`
- `safety-aa07a3d8`: read `EDP0`, `DED_STATUS_REG0`; model -
- `safety-84d9ebea`: read `SEC_STATUS_REG0`, `SEC_ENABLE_SET_REG0`, `ESM0`; model -
- `safety-d29335cc`: read `0x31002008`, `0x4B01002008`; model -
- `safety-3bbb439b`: read `0x007006b8`, `0x02200094`, `0x02200090`, `0x02200098`, `ESM0`, `RTI0`; model -
- `safety-99fc31cb`: read `0x31F70000`, `0x31F70010`, `0x31F70060`, `0x31F70064`, `NAVSS0_MCRC_0`, `MCRC_CTRL2`, `PSA_SWRE1`, `PSA_SIGREGL1`; model -
- `safety-a9169d91`: read `0x033C0000`, `0x033C0180`, `0x033C0170`, `PBIST14`, `PBIST_PACT`; model `PBIST_SCR`, `FEDCBA98_76543210`, `SCR0`
- `safety-c6b8b0d3`: read `0x40F80520`, `0x40F80524`, `PBIST14`; model `DFT_PBIST_CPU`
