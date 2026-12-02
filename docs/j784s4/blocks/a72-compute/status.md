<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->
# a72-compute: status

How far the model covers this block, measured against TI's J784S4 TRM (SPRUJ52), and the readings still to be made on real hardware. The terms used here (captured, documented behaviour, open reading, a reading's id, `-`) are explained under "Reading `status.md`" in [the blocks overview](../README.md).

## Register coverage

TRM sections: 6.1, 6.2

| Registers | Not applicable | In scope | Modelled | Partly modelled | Stub | Missing | Captured |
|---|---|---|---|---|---|---|---|
| 1475 | 33 | 1442 | 781 | 657 | 4 | 0 | 99.7 % |

Captured = modelled fully or partly, of the registers in scope.

## Open real-hardware readings (54)

Places where the model rests on a value the TRM does not state outright; each waits for a reading on a real J784S4 (areas: a72). Read: the addresses and registers to read. Model: the names and values the model uses.

- `a72-c642181d`: read `0x4C00002300`, `0x4C0000237C`, `DEBUGSS_WRAP0`; model `PRESENT = 1`
- `a72-d0eeb2b3`: read -; model `DEBUG_POWER`, `CORE_PRECREG`
- `a72-f16cfc53`: read `SYS_PRECREG`; model `SYS_PRECREG`, `DEV_TYPE`, `SYSTEM_STAT`
- `a72-01c97707`: read `0x4C20004000`; model -
- `a72-ec444e38`: read `ID_REGISTER`; model -
- `a72-317783c0`: read -; model `DEBUGSS_WRAP0`, `DRM_CFG`, `SUSPEND_REG`, `DEBUGSUSPENDRTR0`, `DBGSUSP_RTR`
- `a72-cabcf061`: read `0x4C30102000`; model `CTI0`
- `a72-ff4c9c9b`: read -; model -
- `a72-9f7ac0a2`: read `0x4C30004000`, `0x4C30004040`, `0x4C30005000`, `0x4C30005040`; model -
- `a72-42e0aced`: read `0x4C30000000`, `0x4C3000004C`; model `PRESENT = 0`
- `a72-c741053b`: read -; model -
- `a72-46b6474c`: read `0x4C30109FB8`; model -
- `a72-3b854ed9`: read `0x4C30100800`; model -
- `a72-eb8a730a`: read `0x4C31400014`, `AN_4`, `CPAC0`, `DBG_STAT`; model `AN_4`, `AN_7`
- `a72-024accdc`: read `0x4C33040008`, `AN_4`, `AGR0`, `AGGREGATOR_OWN`; model `CPT2`, `DBG_OWN`, `AET_OWN`, `TRC_OWN`, `AGGREGATOR_OWN`
- `a72-14e442d7`: read -; model -
- `a72-4445dceb`: read `CTI1`, `CTIOUTEN0`, `BPROBE0`, `CPT2`; model `CTI0`, `CTI1`, `CTI2`, `CTI3`, `CTI4`, `CTI5`, `CTI7`, `CTI8`
- `a72-646d3a70`: read -; model `CTI0`, `CPAC0`
- `a72-e29c07ee`: read `0x4C30004000`, `0x4C30007040`, `ENTRY0`; model `AN_4`
- `a72-279d5022`: read `0x4C33040008`, `0x4C31400018`, `DBG_OWN`; model `DBG_OWN`, `AET_OWN`, `TRC_OWN`, `AGGREGATOR_OWN`, `CPT2`
- `a72-c8d77b1b`: read `0x1234`, `0x4C31408840`, `0x4C33000840`; model `CPAC0`
- `a72-5243a5c5`: read `0x4C20004FB4`, `0x4C20004FC8`, `0x4C20004FFC`, `0x4C20005FF0`, `0x4C20001FF0`, `0x4C20004FA0`, `0x4C20004FA4`, `0x4C20004FB0`; model `DEBUGSS_WRAP0`
- `a72-4315cc1b`: read `0x4C00000000`, `0x4C000003FC`, `0x4C20000000`, `0x4C2000007C`; model `ROM_ENTRY2`, `ROM_MANUAL_ENTRY0`, `COMPID0`, `COMPID1`, `DEBUG_CELL11`, `EXTCSCOMP0`
- `a72-cca17563`: read `0x4C000023F0`; model `SYS_PRECREG`, `CORE_PRECREG0`
- `a72-bac57386`: read `0x09000018`, `STM0`; model -
- `a72-9c4b40c5`: read `STM0`; model -
- `a72-6489cf68`: read `0x4C3D200D64`, `0x4C3D200D68`; model `HEERR = 1`, `HEEXTMUXSIZE = 0`
- `a72-acd5aba3`: read -; model `STMITATBCTR2`
- `a72-97239d08`: read `0x4C30102FA0`, `0x4C30102FA4`; model `DEBUGSS0`, `CCDEBUGSS0`
- `a72-25a4e04d`: read `0x4C30102FB0`, `CTI0`, `CTIOUTEN0`; model `GLBEN = 1`
- `a72-9fb35473`: read `0x4C30000000`, `0x4C3000004C`; model `ENTRY0`
- `a72-42a54cc7`: read `0x00108030`, `0x00A90020`, `0x0BEBC200`, `0x00AA0000`, `0x00AA0004`, `CTRLMMR_GTC_CLKSEL`, `CNTFID0`; model `CNTFRQ_EL0 = 200000000`
- `a72-c29a79cf`: read `CSSELR_EL1`, `CCSIDR_EL1`; model `CSSELR_EL1 = 2`
- `a72-3d1188bb`: read `0x00a90000`, `0x00a90008`, `0x43019008`, `0x68ef3490`, `0x4301900c`, `0xd172bc5a`, `0x4301817c`, `0x00060000`; model `MCU_RESET`, `SW_MCU_WARMRST`, `SYS_RESET`, `CNTFID0`
- `a72-3ac81f12`: read `MPU1_1`, `MPU2_3`, `SET_CONFIG`, `RTI1`, `SET_DEVICE`; model `SET_CONFIG`, `PSC0`, `RTI0`
- `a72-fa6b0246`: read `0x00A90000`, `0x00A90020`, `CNTFID0`; model `CNTCR = 3`, `CNTFID0 = 200000000`
- `a72-2b56eefd`: read `0x45A00008`, `0xF000`, `CP0_CPU_ACTIVE`; model `GIC_CONFIG`, `CP0`, `CP1_CPU_ACTIVE`, `GIC_SECURE`
- `a72-16f8dda9`: read -; model `MISC_CONFIG`, `NOGATE_MSMC_DMSC`, `NOGATE_MSMC_CFG`, `DIS_NRT_ESCALATION`, `DIS_EN_RDDATA_FWD`, `RESERVED_BIT1`
- `a72-033b5b10`: read `0x45A01034`, `ESM0`; model `PM_FFI_DRU0`, `PM_FFI_CONFIG`, `CPU_ENABLE_TIMEOUT_DETECT`, `CPU_FORCE_TIMEOUT`, `CPU_TIMEOUT_VAL`
- `a72-6ee61b9a`: read `0x45A01004`, `0x0420000D`, `PROC_BOOT`; model `CP_CONFIG`, `CP15DISABLE`, `L2PIPELINE_LAT`, `L2ACCESS_LAT`
- `a72-1e675efe`: read -; model `MISC_CORE_CONFIG0`, `MISC_CORE_CONFIG4`
- `a72-f70ac244`: read `0x45A05008`, `0x45A0500C`, `SET_CONFIG`; model `RST_VEC_LO`, `HI_CP`
- `a72-551b839c`: read `0x45A01004`; model `CP_CONFIG`, `AARCH32`, `SET_CONFIG`, `GET_STATUS`
- `a72-7d7f3e5e`: read `0x45A01034`, `0x007004E0`, `ESM0`; model `PM_FFI_CONFIG`, `PM_FFI_DRU`, `CPU_FORCE_TIMEOUT`, `CPU_ENABLE_TIMEOUT_DETECT`, `ESM0`, `DRU0`, `DRU4`, `ENABLE_TIMEOUT_DETECT`
- `a72-ac475984`: read `0x45A0102C`, `0x0000000e`, `0x0000200f`; model `DMSC_BOOT`, `PM_STATUS`, `STANDBY_WFI_L2`
- `a72-3387ac37`: read `0x45A01010`, `0x45A01014`, `0x70000000`, `SET_CONFIG`; model `RST_VEC_LO`, `HI_CP`, `SET_CONFIG`
- `a72-50b0205d`: read `0x45900010`, `0x5555`, `DBGAUTHSTATUS_EL1`; model `DBG_CFG`, `DBGAUTHSTATUS_EL1`
- `a72-d2515aee`: read `0x00A80008`, `0x00A40064`, `0x10001`, `0x00A4008C`, `TIMESYNC_INTRTR0`, `IN_1`, `MCU_CPSW0`, `HW3`; model `GTC_GTC_PUSH_EVENT_0`, `TIMESYNC_INTRTR0`, `IN_1`, `GTC_CLK`
- `a72-22aebe8a`: read `0x00A90000`, `0x00A90008`, `0x00080000`, `IN_1`, `MCU_CPSW0`, `HW3`, `HW3_TS_PUSH_EN`, `CNTCV_LO`; model `TIMESYNC_INTRTR0`
- `a72-538f1a1f`: read `0x00A90008`, `0x00A9000C`, `0x00001234`, `0x1234`, `CNTCV_HI`, `CNTCV_LO`; model `EN = 1`
- `a72-7e1f30c2`: read `0x00A90008`, `0x41C00000`, `0x00A90000`, `CNTCV_LO`; model `CNTFID0`
- `a72-18f885b9`: read `0x6E001000`, `0x6E004000`, `EL3`, `CACHE_SIZE`, `MSMC_CACHE_CTRL`, `SZ_TRANSITION`, `MSMC_WBINV_CTRL`, `WBINV_ACTIVE`; model `MSMC_CACHE_CTRL`, `CACHE_SIZE`, `SZ_TRANSITION`, `WBINV_ACTIVE`
- `a72-9a8ad182`: read `0x6E001000`, `0x0020`, `0x800000`, `0x100000`, `MSMC_CACHE_CTRL`, `CACHE_SIZE`, `TISCI_MSG_QUERY_MSMC`; model `CACHE_SIZE`
- `a72-39c33942`: read `0x70801000`, `0x6E00A000`, `0x6E005008`, `MSMC_NULL_SLV_STAT0`; model `NULL_SLV`, `MSMC_NULL_SLV_STAT0`
