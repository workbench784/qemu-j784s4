<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->
# r5f: status

How far the model covers this block, measured against TI's J784S4 TRM (SPRUJ52), and the readings still to be made on real hardware. The terms used here (captured, documented behaviour, open reading, a reading's id, `-`) are explained under "Reading `status.md`" in [the blocks overview](../README.md).

## Register coverage

TRM sections: 6.3, 6.3.3, 6.3.4

| Registers | Not applicable | In scope | Modelled | Partly modelled | Stub | Missing | Captured |
|---|---|---|---|---|---|---|---|
| 102 | 0 | 102 | 94 | 8 | 0 | 0 | 100.0 % |

Captured = modelled fully or partly, of the registers in scope.

## Open real-hardware readings (57)

Places where the model rests on a value the TRM does not state outright; each waits for a reading on a real J784S4 (areas: r5f). Read: the addresses and registers to read. Model: the names and values the model uses.

- `r5f-69fb10b8`: read -; model `NON_RAT_SOC_REGION0`, `VIC_CFG`, `NON_RAT`
- `r5f-49e628e9`: read -; model -
- `r5f-289af948`: read `PEND_CLEAR`; model -
- `r5f-f727e775`: read `0x45A40130`; model -
- `r5f-cd11a930`: read `0x41000000`; model `LOCZRAMA = 1`
- `r5f-def551a7`: read `0x00400B74`, `PSC0`, `MDCTL_93`; model `SET_DEVICE_RESETS`, `PSC0`, `CORE_HALT`
- `r5f-6c5b85db`: read `0x0FF90824`, `EXCEPTION_LOGGING_HEADER0`, `SRC_ID`; model `HEADER0`, `SRC_ID`
- `r5f-342c19d1`: read `0xC400`, `TISCI_MSG_PROC_GET_STATUS`, `LOCKSTEP_PERMITTED`; model `LOCKSTEP_PERMITTED`
- `r5f-45c9204d`: read -; model -
- `r5f-fc842edb`: read `0x0FF90000`, `0x66801100`, `0x0FF80000`, `MAIN_R5FSS1`, `MAIN_R5FSS2`; model -
- `r5f-dc011a94`: read `0x40A00000`, `0x80003000`, `0x40F90034`, `0x40F90038`, `0x40F9003C`, `0x40F90030`, `0x8000000C`, `0x40A0001C`; model `NON_RAT_SOC_REGION`, `VIC_CFG`, `RAT_CFG`
- `r5f-86799df5`: read -; model `CP15`
- `r5f-00e0717f`: read `0x41008000`, `0x12345678`, `0x41000000`, `0x4072F000`; model `EVNT_BUS`, `DISABLE_CR`, `COMBINE_TCM_LOCKSTEP_MODE`
- `r5f-e9d42462`: read `0xA0000000`, `ATCM_EN`, `BTCM_EN`; model -
- `r5f-8ed10e4f`: read `0x40f90024`, `0x40f90028`, `0x40f9002c`, `0x40f90020`, `0x8000000c`; model -
- `r5f-33d40c7a`: read `0x40080000`, `0x40080008`, `0x40080014`, `0x4072F004`, `0x4072F00C`, `ECC_VECTOR`, `FORCE_DED`, `ECC_CTRL`; model `FORCE_DED`, `EVNT_BUS0`, `EVNT_BUS1`
- `r5f-126aaa51`: read `0x40080000`, `0x40080008`, `0x40080014`, `0x4072F004`, `ECC_VECTOR`, `FORCE_SEC`, `ECC_CTRL`, `CPU0_SB_ERR_CNT_STATUS`; model `EVNT_BUS4`, `EVNT_BUS7`, `EVNT_BUS1`
- `r5f-a6a03912`: read `0x40F80030`, `0x40F82028`, `0x40080000`, `0x40080008`, `0x40080018`, `0x40080014`, `0x40F80400`, `0x40F80408`; model `ECC_ERR_CTRL1`, `FORCE_SEC`, `FORCE_DED`
- `r5f-e11d66a6`: read `0x0FF81000`, `0x40F81000`, `0x0000000F`, `PRI_INT_0`; model `PRI_INT`
- `r5f-434b042b`: read `GET_STATUS`, `SET_CTRL`; model `GET_STATUS`, `CORE_HALT`
- `r5f-a73fe05f`: read `0x4000`, `SET_CONFIG`, `GET_STATUS`; model `MEM_INIT_DIS`, `SET_CONFIG`, `CLSTR_CFG`
- `r5f-6a498560`: read `0x45944000`, `SET_CONFIG`; model `DBG_EN`, `DBG_NIDEN`, `DBG_CFG`
- `r5f-819493b0`: read `0x8000`, `SET_CONFIG`, `GET_STATUS`; model `SET_CONFIG`, `SINGLE_CORE`, `GET_STATUS`
- `r5f-a26a0e34`: read `0x45944000`; model `DBG_CFG`
- `r5f-dd4f08c1`: read `RTI29`, `MDCTL_94`, `SET_CONFIG`, `PROC_GET_STATUS`; model `PSC0`, `RTI29`
- `r5f-744cfe02`: read `0x45A40130`; model -
- `r5f-403e1f96`: read `0x00400B74`, `0x00400120`, `MCU2_0`, `MCU4_1`, `PSC0`, `MDCTL_93`; model `CORE_HALT`, `PSC0`
- `r5f-1a3af630`: read `0x00400B74`, `PSC0`, `MDCTL_93`; model `SET_DEVICE_RESETS`, `PSC0`, `CORE_HALT`
- `r5f-5175d526`: read `GET_STATUS`; model `CLK_GATED`
- `r5f-8b2d51e5`: read `GET_STATUS`; model `DBG_NO_CLKSTOP`, `CLK_GATED`
- `r5f-ace8f1a8`: read `SET_CTRL`, `GET_DEVICE`; model `SET_CTRL`, `R5_LPSC`, `R5_RESET`
- `r5f-746cd15c`: read `SET_CTRL`; model `R5_LPSC`, `R5_RESET`
- `r5f-5afccee2`: read `SET_CTRL`, `GET_STATUS`; model `R5_RESET`, `GET_STATUS`
- `r5f-432354a1`: read `0x400F0004`, `MCU_R5FSS0`, `MCU_ESM0`; model `CCM_COMPARE_STAT`, `CCMR5`
- `r5f-55576efc`: read `0x400F0004`, `0x400F0018`, `0x400F0000`, `0x40800460`, `0x40800464`, `0x10000`, `MCU_R5FSS0`, `MCU_ESM0`; model `POL_INV`, `CMPE1`, `COMPARE_ERR`, `MCU_ESM0`
- `r5f-9d36ded7`: read `0x400F0004`, `0x400F0000`, `CCMKEYR1`, `CCMSR1`; model `CCMR5`
- `r5f-4a532ad4`: read `0x400F0004`, `0x40800460`, `0x40800464`, `0x10000`, `0x400F0000`, `MCU_ESM0`, `CCMKEYR1`, `CCMSR1`; model `CCMR5`, `MCU_ESM0`
- `r5f-d4f5f76b`: read `0x4072F018`, `0x4072F01C`, `0x4072F014`; model `ESM_SET`, `ESM_CLR`
- `r5f-6c8cc64f`: read `0x4072F020`, `0x4072F018`, `0x4072F014`, `0x40800420`, `0x4072F01C`, `0x4072F024`, `MASK_ESM_SET`, `ESM_SET`; model `EVNT_BUS`, `MASK_ESM_SET`, `ESM_STATUS`, `MASK_ESM_CLR`
- `r5f-eaaf12e0`: read `0x4072F01C`, `0x4072F018`; model `EVNT_BUS`, `ESM_CLR`
- `r5f-19bfdd3e`: read `0x4072F000`, `0x4072F018`, `0x4072F014`, `0x4072F01C`, `MCU_R5FSS0`, `EVNT_BUS`, `MCU_ESM0`, `ESM_SET`; model `EVNT_BUS`, `ESM_SET`, `ESM_CLR`, `CPU0`
- `r5f-399bf104`: read `0x40f90820`, `0x40f90840`, `0x40f90834`, `EXCEPTION_PEND_SET`, `DATA2`; model `EXCEPTION_LOGGING_CONTROL`, `DISABLE_INTR`, `PRIV_ID`, `DATA2`
- `r5f-ea2ce967`: read `0x40f90024`, `0x40f90028`, `0x40f9002c`, `0x40f90020`, `0x80000002`, `0x40f90838`, `EXCEPTION_LOGGING_DATA3`; model -
- `r5f-d9dbd41d`: read `0x45945000`, `0x0000`, `0x8000`, `0x00038000`, `0x00008000`, `0x00030000`, `SEC_MMR0`, `CORE0_DBG_CFG`; model -
- `r5f-550abd13`: read `0x41C00000`, `0x41800000`, `0x41FFFFFF`; model -
- `r5f-6ae563f6`: read `0x41C00000`, `0x00000020`; model -
- `r5f-c245e368`: read -; model `NMFI_EN`
- `r5f-e01b5423`: read `0x40800464`, `0x400F0004`, `0x40800460`, `MCU_ESM0`, `CCMKEYR1`; model `CCMR5`, `R5FSS_CCM_COMPARE_STAT_PULSE_INTR`, `MCU_ESM0`, `ESM0`
- `r5f-4ac2f288`: read `ATCM_EN`; model -
- `r5f-27758317`: read `0xC100`, `TISCI_MSG_PROC_SET_CONFIG`; model `NMFI_EN`
- `r5f-d1f6a404`: read `0xC400`, `TISCI_MSG_PROC_GET_STATUS`; model `DBG_NO_CLKSTOP = 0`
- `r5f-a3176076`: read `0xC101`, `0x0201`, `TISCI_MSG_PROC_SET_CONTROL`, `R5_LPSC`, `TISCI_MSG_GET_DEVICE`, `MCU_R5FSS0_CORE0`; model `R5_LPSC`, `R5_RESET`, `PROC_SET_CONTROL`
- `r5f-a91e0cc7`: read `0x45A40130`; model -
- `r5f-6602e6cb`: read `0x45944000`; model `DBG_CFG`
- `r5f-d934a6a4`: read `0x00400940`, `0x00400974`, `PSC0`, `MDSTAT_80`, `MDSTAT_93`; model `PSC0`
- `r5f-a467690e`: read `0x42000850`, `MDSTAT_20`; model `WKUP_PSC0`, `MCU_R5FSS0`, `MCU_RTI1`
- `r5f-c7dbc72d`: read `0x42000810`, `0x42000814`, `MDSTAT4`; model `WKUP_PSC0`
