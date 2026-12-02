<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->
# dmsc-security: status

How far the model covers this block, measured against TI's J784S4 TRM (SPRUJ52), and the readings still to be made on real hardware. The terms used here (captured, documented behaviour, open reading, a reading's id, `-`) are explained under "Reading `status.md`" in [the blocks overview](../README.md).

## Register coverage

TRM sections: none

| Registers | Not applicable | In scope | Modelled | Partly modelled | Stub | Missing | Captured |
|---|---|---|---|---|---|---|---|
| 66 | 0 | 66 | 66 | 0 | 0 | 0 | 100.0 % |

Captured = modelled fully or partly, of the registers in scope.

## Open real-hardware readings (167)

Places where the model rests on a value the TRM does not state outright; each waits for a reading on a real J784S4 (areas: efuse, sa2ul, tisci). Read: the addresses and registers to read. Model: the names and values the model uses.

- `tisci-d18e2afc`: read `GET_FWL_REGION`, `SET_FWL_REGION`; model -
- `tisci-8ae586a9`: read -; model `THREAD_EVT_MAP`, `THREAD_DST`, `THREAD_THR`
- `tisci-bb054dfc`: read -; model `THREAD_STATUS`
- `tisci-95c6e697`: read -; model `BUFFER_H`, `TARGET_H`
- `tisci-3231aa0e`: read -; model -
- `tisci-0a4a58ae`: read -; model `GET_FREQ`
- `tisci-db5880cf`: read `0x31140014`, `0x2a400010`, `0x3240e004`, `0x32c0d004`, `0x3240d000`; model `NAVSS0`, `GLB_EVT`, `THREAD_THR`, `THREAD_STATUS`
- `tisci-bf95ac7e`: read `0x0282001c`, `SYS_RESET`; model `UART2`, `UART_SPR`, `SYS_RESET`
- `tisci-af58f03e`: read `0x28540000`, `FWL_GET`; model `INTR0`, `NACSS_VIRT0`
- `tisci-886c47e8`: read `0x9001`, `FWL_GET`; model `FWL_SET`, `FWL_GET`, `FWL_CHANGE_OWNER`, `CHANGE_OWNER`
- `tisci-47adbb41`: read `0xc101`, `SET_CTRL`, `CORE_HALT`; model `CORE_HALT`
- `tisci-95c03f09`: read `0xc400`, `GET_STATUS`; model `GET_STATUS`, `LOCKSTEP_PERMITTED`, `CLK_GATED`, `SINGLECORE_ONLY`
- `tisci-10fdcc58`: read `0xc000`, `0xc400`, `A72_2`, `PROC_REQUEST`, `GET_STATUS`; model `PROC_REQUEST`, `PROC_RELEASE`, `SET_CONFIG`, `SET_CTRL`, `GET_STATUS`, `WAIT_PROC_BOOT_STATUS`, `SET_DEVICE`
- `tisci-2f64d9dc`: read -; model `LPM_GET_NEXT_SYS_MODE`, `ENTER_SLEEP`, `PREPARE_SLEEP`
- `tisci-1ece711f`: read -; model `RM_IRQ_SET`, `NAVSS0_TIMERMGR_0`
- `tisci-aa6ff365`: read `0x45B0A024`, `0x32C12004`, `NAVSS0_MODSS_DMSC_GLB`, `HEADER0`, `A72_3`, `EL0`; model `A72_4`
- `tisci-24b81b10`: read `0x324C8000`, `0x32CC8004`, `0x45B0A024`, `HEADER0`, `SRC_ID`, `DATA0`, `DATA2`, `EL2`; model `THREAD_STATUS`, `THREAD_THR`, `THREAD_CTL`, `NAVSS0_MODSS_DMSC_GLB`, `MCU_NAVSS0_MODSS_DMSC_GLB`
- `tisci-c6866a66`: read `0x44885000`, `0x44866000`, `SA3`, `THREAD_CTL`; model `SA3`, `MCU_SA3_SS0_SEC_PROXY_0`, `BOOT_NOTIFICATION`
- `tisci-ed872d89`: read `TDA4VP88`, `SET_DEVICE`; model `TDA4VP88`, `DDRSS3`, `CODEC1`, `TDA4VH88`
- `tisci-2ce0b34e`: read -; model `DM2TIFS`, `MCU_0_R5_0`
- `tisci-e4104f75`: read `0x3240B000`, `0x4A240B0000`, `0x3280C000`, `0x4A280B1000`, `0x4A28000008`, `0x4A240B1000`, `A72_2`, `THREAD_CTL`; model `NAVSS0_ALIAS64K_SEC_PROXY0_CFG_RT`, `THREAD_CTL`, `EVT_MAP`
- `tisci-aad8a389`: read `0x4A24C80004`, `0x324C8004`, `0x45B0A024`, `THREAD_THR`, `ALIAS64K`, `NAVSS0_MODSS_DMSC_GLB`; model `ALIAS64K`, `VIRT_ALIAS`
- `tisci-330d440c`: read `0x43019008`, `0x68ef3490`, `0x4301900c`, `0xd172bc5a`, `0x43018174`, `0x00060000`, `WKUP_CTRL_MMR0`, `SW_MAIN_WARMRST`; model `SW_MAIN_POR`, `SW_MAIN_WARMRST`, `RESET_REQ`, `SET_DEVICE`
- `tisci-cedda8f9`: read `0x00A00004`, `RM_IRQ_SET`, `RM_IRQ_RELEASE`, `GPIOMUX_INTRTR0`; model `RM_IRQ_RELEASE`
- `tisci-093a86d9`: read `0x45B0A024`, `0x45B0A02C`, `0x45B0A034`, `0x32C15000`, `0x32C17000`, `0x32C12004`, `NAVSS0_MODSS_DMSC_GLB`, `HEADER0`; model `A72_4`
- `tisci-966e84d4`: read `0x1205`, `0x7fff`, `0xFFFF`, `MCU_0_R5_0`, `TCHAN_TCQ`; model `RM_UDMAP_TX_CH_CFG`, `RX_CH_CFG`
- `tisci-01628cc0`: read `0x1215`, `RM_UDMAP_RX_CH_CFG`; model `HOST_ID_ALL`, `RM_UDMAP`, `RING_CFG`, `RING_MON_CFG`, `PROXY_CFG`
- `tisci-ed1083c7`: read `0x1230`, `0x3c020`, `0xffff`, `RFLOW_RFA`; model `RM_UDMAP_FLOW_CFG`, `RFLOW_RFA`
- `tisci-d80766e8`: read `0x1207`; model `RM_UDMAP_TX_MULTI_CH_CFG`
- `tisci-0c96fdc1`: read `0x1234`, `RM_UDMAP_FLOW_CFG`; model `RM_UDMAP_FLOW_DELEGATE`
- `tisci-11ed9742`: read `0x285C0080`, `MCU_0_R5_0`, `RM_IRQ_SET`, `MCU_NAVSS0_UDMAP_0`; model `RM_IRQ_SET`, `TISCI_UDMAP0_RX_FLOW_EOES_IRQ_SRC_IDX_START`, `GLOBAL_CONFIG`, `HOST_ID_ALL`
- `tisci-fdb53c5b`: read `0x9021`; model `GET_SOC_UID`
- `tisci-8777a559`: read `GET_DEVICE`; model `SET_DEVICE`, `AUTO_OFF`
- `tisci-47c524db`: read `PROC_BOOT`, `SET_CONFIG`, `PROC_REQUEST`; model `SET_CONFIG`, `SET_CTRL`, `SET_DEVICE`
- `tisci-55c6787d`: read `0xc400`, `GET_STATUS`, `CPU_OFF`; model `GET_STATUS`, `WAIT_PROC_BOOT_STATUS`
- `tisci-8930f235`: read `GET_STATUS`, `CPU_OFF`; model `GET_STATUS`, `L2F_DONE`, `STANDBYWFIL2`
- `tisci-1fbd4776`: read `PROC_REQUEST`, `SET_CONFIG`, `SET_DEVICE`, `GET_STATUS`; model `SET_DEVICE`, `CORE_RESUME`, `SET_CONFIG`, `GET_STATUS`
- `tisci-c8c7f432`: read `0x0201`, `0x00400B74`, `GET_DEVICE`, `R5FSS0_CORE0`, `MDCTL_93`; model `SET_DEVICE_RESETS`, `GET_DEVICE`, `CORE_HALT`
- `tisci-a2718003`: read `0xc101`, `SET_CTRL`, `CORE_HALT`; model `CORE_HALT`
- `tisci-2e869827`: read `SET_CONFIG`, `GET_STATUS`; model `SET_CONFIG`, `SEC_MMR`, `CLSTR0_CFG`
- `tisci-84e961d0`: read `0xc400`, `0x1000`, `0x2000`, `LOCKSTEP_PERMITTED`, `GET_STATUS`, `PROC_REQUEST`, `SET_CONFIG`; model `LOCKSTEP_PERMITTED`, `SET_CONFIG`
- `tisci-67058908`: read `PROC_REQUEST`, `SET_CONFIG`; model `SET_CONFIG`
- `tisci-800acb8f`: read `0x05C00000`, `0xA5A5A5A5`, `AUTO_OFF`; model `MEM_INIT_DIS`
- `tisci-78379fdf`: read `0xc400`, `GET_STATUS`; model `GET_STATUS`, `LOCKSTEP_PERMITTED`, `CLK_GATED`, `CLSTR_CFG`, `DBG_NO_CLKSTOP`, `SINGLECORE_ONLY`
- `tisci-91f06635`: read `0xc400`, `0x0201`, `GET_STATUS`, `GET_DEVICE`, `ATCM_EN`, `BTCM_EN`, `TCM_RSTBASE`; model `CORE_HALT`, `GET_DEVICE`, `WKUP_PSC0`, `PROC_REQUEST`, `SET_CONFIG`, `SET_DEVICE_RESETS`, `PROC_RELEASE`, `MCU1_0`
- `tisci-2fd7e4cb`: read `0x1500`, `RM_GET_RESOURCE_RANGE`; model `RM_GET_RESOURCE_RANGE`
- `tisci-83a04759`: read `0x0201`, `GET_DEVICE`, `TIMER8`; model `GET_DEVICE`, `AUTO_OFF`
- `tisci-f6e2b11e`: read `0x0002`, `A72_2`; model -
- `tisci-f83723b1`: read `0x1100`; model -
- `tisci-c7f2b7d8`: read `0x0201`, `SET_DEVICE`, `TIMER8`, `GET_DEVICE`; model `GET_DEVICE`
- `tisci-7edeb88e`: read `0x0200`, `0x0040082C`, `0x0202`, `0x00400A2C`, `SET_DEVICE`, `TIMER8`, `MDSTAT_11`, `SET_DEVICE_RESETS`; model `SET_DEVICE`, `AUTO_OFF`
- `tisci-d5bbda0b`: read `0x00400200`, `SET_DEVICE`, `AUTO_OFF`; model -
- `tisci-7c15d529`: read `0x0201`, `0x0200`, `GET_DEVICE`, `TIMER8`, `SET_DEVICE`, `AUTO_OFF`; model `GET_DEVICE`, `AUTO_OFF`
- `tisci-2f657e90`: read `0x00400800`, `0x00420800`, `0x42000800`, `PSC0`, `SET_DEVICE`; model `PSC0`
- `tisci-e874ef06`: read `0x0100`, `MCAN0`, `SET_CLOCK`, `SET_CLOCK_PARENT`; model `SET_CLOCK_PARENT`
- `tisci-77981106`: read `SET_DEVICE`, `UART0`, `GET_FREQ`; model `GET_FREQ`
- `tisci-b6dcb5fe`: read `GET_CLOCK`, `UART0`, `NOT_READY`, `SET_DEVICE`; model `GET_CLOCK`, `NOT_READY`
- `tisci-f867f562`: read -; model `SYS_RESET`
- `tisci-b096438f`: read `0x0022`; model `QUERY_FW_CAPS`, `IO_ONLY_PLUS_DDR`
- `tisci-07aa0c05`: read `0x0020`, `0x706EFFFF`; model `QUERY_MSMC`
- `tisci-ef1918a5`: read `0x0020`, `QUERY_MSMC`; model `QUERY_MSMC`
- `tisci-2257e487`: read `0x000b`; model -
- `tisci-41f83194`: read `0xc000`, `0xc401`, `PROC_REQUEST`; model `WAIT_PROC_BOOT_STATUS`
- `tisci-fc7e5fba`: read `AM69`; model `SET_DEVICE`, `AUTO_OFF`, `BOARD0`
- `tisci-bcce4dc8`: read `0x1500`; model `RM_GET_RESOURCE_RANGE`, `HOST_ID_ALL`
- `tisci-7a1f6a06`: read `0x33D00000`, `0x1000`, `ENABLE_SET`; model `RM_IRQ_SET`, `ENABLE_SET`, `RM_IRQ_RELEASE`
- `tisci-f9f5c73d`: read -; model `RM_IRQ_SET`
- `tisci-5daf48f6`: read `0x30F00014`, `RM_IRQ_SET`, `MODSS_INTA_0`, `OES_EVENTIDX_5`; model `RM_IRQ_SET`, `NAVSS0_TIMERMGR_0`, `OES_EVENTIDX`
- `tisci-7c6c1c9d`: read -; model `RM_IRQ_SET`
- `tisci-7e9030f9`: read `NAVSS0_RINGACC_0`; model `RM_IRQ_SET`, `RA_MONITORS`, `MON_CONTROL`
- `tisci-7e3f42be`: read -; model `RM_IRQ_SET`, `DM2TIFS`, `RM_IRQ_RELEASE`
- `tisci-2c76ed0c`: read `0x30F0000C`, `RM_IRQ_SET`, `MODSS_INTA_0`, `HOST_ID_ALL`, `OES_EVENTIDX_3`; model `RM_IRQ_SET`
- `tisci-e244c45e`: read -; model `RM_IRQ_SET`
- `tisci-990fba1f`: read `RM_IRQ_SET`, `IR_OUTPUT`, `RM_IRQ_RELEASE`; model `RM_IRQ_SET`, `RM_IRQ_RELEASE`
- `tisci-88701139`: read -; model `RM_IRQ_RELEASE`, `DM2TIFS`, `INT_ENABLE`
- `tisci-728cb390`: read `0x000b`; model `DM_VERSION`
- `tisci-4b6f05a3`: read `0x9001`, `FWL_GET`; model `FWL_SET`, `FWL_GET`, `FWL_CHANGE_OWNER`, `CHANGE_OWNER`
- `tisci-c5dbfb25`: read `0x030d`; model `LPM_GET_NEXT_SYS_MODE`
- `tisci-9f795860`: read `ENTER_SLEEP`, `DEEP_SLEEP`; model `ENTER_SLEEP`, `IO_ONLY_PLUS_DDR`, `SOC_OFF`, `PREPARE_SLEEP`, `DEEP_SLEEP`
- `tisci-5fedeb21`: read `0x32D2C004`, `0x32D2C03C`, `0x3252C000`, `0x3252D000`, `0x32D2D004`, `MAX_CNT`, `NAVSS0_RINGACC0`, `THREAD_DST`; model `THREAD_CTL`, `THREAD_DST`, `CUR_CNT`, `SRC_THR`
- `tisci-08b51795`: read `0x1000`, `THR_EVT`, `THREAD_EVT_MAP`, `RM_IRQ_SET`, `THR_CNT`; model `THR_CNT`
- `tisci-99f73400`: read `0x32401000`, `0x32406000`, `0x3240B000`, `CUR_CNT`; model `THREAD_CTL`, `EVT_MAP`, `THR_CNT`
- `tisci-7df097ae`: read `0x3280E000`, `0x32800000`, `0x1000`, `0x3240D000`, `THREAD_CTL`, `A72_2`; model `THREAD_CTL`, `MAX_CNT`, `THREAD_STATUS`
- `tisci-2f127d5e`: read `0x32C0B004`, `0x3240B000`, `A72_2`; model `THREAD_STATUS`
- `tisci-25a45c8a`: read `0x00030000`, `0x3292D000`, `0x3252C000`, `0x00030003`, `THREAD_CTL`; model `THREAD_CTL`, `MAX_CNT`, `THREAD_STATUS`, `CUR_CNT`
- `tisci-2911d40b`: read `0x32C0B004`, `0x32C0B03C`, `0x3240B000`, `A72_2`; model `SRC_THR`
- `tisci-c2507d27`: read -; model -
- `tisci-66c377ec`: read `0x328C9000`, `THREAD_CTL`, `NAVSS0`; model `THREAD_CTL`
- `tisci-07d19965`: read -; model `EVT_MAP`
- `tisci-d7b17aaf`: read -; model -
- `tisci-e68d5edb`: read -; model `BUFFER_H`, `TARGET_H`
- `tisci-e39afcdb`: read `0x32CC9004`, `0x32CC903C`, `NAVSS0`; model -
- `tisci-e4bd22a7`: read -; model -
- `tisci-4aebaf5c`: read -; model -
- `tisci-aadd24e3`: read `0x31140014`, `0x1234`; model `GLB_EVT`
- `tisci-b309175b`: read `0x2a400010`; model -
- `tisci-fb38de25`: read `0x3240e004`; model `THREAD_THR`
- `tisci-05c4a1b6`: read `0x32c0d004`, `0x3240d000`; model -
- `tisci-0f8fdac5`: read `0x32c0b004`, `0x1234`, `0x3240b000`; model -
- `tisci-e9f1d96a`: read `0x32c0d040`, `0x3240d000`; model -
- `tisci-28fc5858`: read `0x0282001c`, `SYS_RESET`; model `UART2`, `SYS_RESET`
- `tisci-9106fb30`: read -; model `GET_FREQ`
- `tisci-9b854c5f`: read -; model `SET_CONFIG`, `SINGLE_CORE`
- `tisci-de430457`: read `0x0200`, `TISCI_MSG_SET_DEVICE`; model `SET_DEVICE`
- `tisci-358eb85b`: read `0x32D2C004`, `0x32D2C03C`, `0x32D2D004`, `0x32D2D03C`, `0x3252D000`, `MAX_CNT`, `NAVSS0_RINGACC0`, `THREAD_DST`; model -
- `tisci-da9472fd`: read `0xc400`, `SET_CTRL`, `GET_STATUS`; model `GET_STATUS`, `L2FLUSH_DONE`
- `tisci-5e6b6938`: read `0x9046`; model `INIT_FWL_DEVGRP`, `MCU_WAKEUP`
- `tisci-6642de74`: read `GET_FWL_REGION`, `SET_FWL_REGION`, `PERMISSION_2`, `INIT_FWL_DEVGRP`; model `SET_FWL_REGION`
- `efuse-fc550517`: read `0x43000018`; model `JTAG_USER_ID = 0x2b210005`
- `efuse-809d526a`: read `0x43000038`, `0x00000000`, `0x00020f0e`, `POST_SEL_STAT`, `POST_OPT`; model `POST_OPT`, `POST_SEL_STAT`, `MCU_BOOTMODE`
- `efuse-797e56ea`: read `0x43000030`, `0x40f00200`, `0x12345678`, `0x4301817c`, `MCU_WARM_RST_CTRL[3:0]`; model `MCU_RESET`, `SW_MCU_WARMRST`, `WKUP_DEVSTAT`, `MAIN_DEVSTAT`, `MAC_ID0`
- `efuse-b34170e9`: read `0x43000060`, `0x00100040`, `0x40f04030`, `0x000000ff`, `0x00000000`, `0x000db000`, `0x00000600`, `DEVICE_FEATURE0`; model `DEVICE_FEATURE0`, `MAIN_FEATURE_STAT1`, `MAIN_FEATURE_STAT0`, `MSMC_CFG`, `MEM_SIZE`
- `efuse-f198849a`: read `0x43018110`, `0x0010c280`, `0x0010c320`, `0x4300c320`, `0x43018104`, `LBIST_SIG`; model `POK_TRIM`, `OVER_VOLT_DET`, `FUSE_CRC_STAT`, `WKUP_FUSE_CRC_STAT`, `MAIN_POR_TO_CTRL`, `TIMEOUT_PER`
- `efuse-a5049baa`: read `0x40f00200`, `MAC_ID0`, `MAC_ID1`, `MAC_ID_COUNT`; model `MAC_ID_COUNT`, `MAC_ID0`
- `efuse-6cb3157c`: read `0x43000020`; model `DIE_ID0`, `EVM0`
- `efuse-0708c458`: read `0x43000060`, `TDA4VP88`; model `TDA4VP88`, `DEVICE_FEATURE1`, `C71_CORE3`, `MMA3`
- `efuse-bbf565b6`: read `0x43000060`, `TDA4VP88`; model `TDA4VP88`, `DEVICE_FEATURE3`, `EMIF3`, `DDRSS3`
- `efuse-e723f8aa`: read `0x43000060`, `TDA4VP88`; model `TDA4VP88`, `DEVICE_FEATURE4`, `VID_CODEC1`
- `efuse-cdfa1bf3`: read `0x9021`, `0x43000020`, `TISCI_MSG_GET_SOC_UID`, `DIE_ID`; model `DIE_ID0`, `DIE_ID`
- `efuse-194e2ee8`: read `READ_OTP_MMR`, `WRITE_OTP_ROW`; model `READ_OTP_MMR`
- `efuse-36f18a37`: read `WRITE_OTP_ROW`, `READ_OTP_MMR`; model `WRITE_OTP_ROW`, `READ_OTP_MMR`
- `efuse-e03cda4f`: read `0x9024`, `LOCK_OTP_ROW`, `WRITE_OTP_ROW`, `READ_OTP_MMR`; model `WRITE_OTP_ROW`, `READ_OTP_MMR`
- `efuse-4f2d9aea`: read `READ_OTP_MMR`, `GET_OTP_ROW_LOCK_STATUS`; model `READ_OTP_MMR`, `GET_OTP_ROW_LOCK_STATUS`
- `efuse-dfb3d60c`: read `0x000D`, `TISCI_MSG_BOARD_CONFIG_SECURITY`; model -
- `efuse-d9443b83`: read -; model -
- `efuse-612bff06`: read `0x9003`, `0x9004`, `SET_DKEK`, `RELEASE_DKEK`; model `SET_DKEK`, `SA2UL`, `RELEASE_DKEK`
- `efuse-00c327e5`: read `0x00100210`, `0x00100220`, `0x0000104c`, `0x00000451`, `0xb012104c`, `0x61670451`; model `PCI_DEVICE_ID`, `USB_DEVICE_ID`
- `efuse-43a22c67`: read `0x9026`; model -
- `efuse-3c7c8e54`: read -; model `DEVICE_ID[31:16]`, `JTAG_USER_ID`
- `efuse-4097c3c1`: read -; model `DIE_ID`
- `efuse-79d9bdaf`: read -; model `SYS_STATUS`
- `efuse-230deabc`: read -; model `DEVICE_FEATURE0`, `DEVICE_FEATURE1`
- `efuse-b59b6b69`: read -; model `DEVICE_FEATURE2`, `FEATURE2`, `FEATURE3`, `FEATURE4`, `FEATURE5`, `FEATURE6`, `FEATURE7`
- `efuse-793b9dd2`: read -; model `MAIN_FEATURE_STAT0`, `MAIN_FEATURE_STAT1`
- `efuse-2da0004a`: read -; model `MAC_ID_COUNT`, `MAC_ID0`
- `efuse-e0e8094a`: read -; model `MAC_ID0`
- `efuse-7b3ff248`: read -; model -
- `efuse-f9c4a7bf`: read `0x9021`; model -
- `efuse-9baa40fa`: read `0x9022`, `0x9026`; model -
- `efuse-c3835f16`: read -; model `WRITE_OTP_ROW`
- `efuse-75b00980`: read `0x9022`; model `WRITE_OTP_ROW`, `READ_OTP_MMR`
- `efuse-2807c477`: read -; model -
- `efuse-0faaf689`: read `0x43000018`, `0x2BD00005`, `TDA4VP88`; model `JTAG_USER_ID[15:3]`
- `efuse-df9c268e`: read `0x43000018`; model `XJ784S4`, `TDA4VH88`, `DDRSS0`, `CPSW9G`
- `efuse-815aa504`: read `0x43000064`, `TDA4VP88`; model -
- `efuse-cbf1ccab`: read `0x4300006C`, `TDA4VP88`; model `DEVICE_FEATURE3`
- `efuse-1e61b780`: read `0x43000070`, `TDA4VP88`; model `CODEC1`
- `sa2ul-84b72a35`: read `0x00400A80`, `0x00400120`, `0x04E10014`, `0x02A23080`, `SA2UL0`, `PSC0`; model `SA2_UL0`, `PSC0`
- `sa2ul-75ebeae2`: read `0x4e01000`, `0x4e10010`, `TRNG_EN`; model `SA2UL`, `ENABLE_TRNG`, `ENGINE_ENABLE_CONTROL`, `TRNG_EN`, `SA3UL`
- `sa2ul-30a1d42d`: read -; model `SA2UL`, `SA3UL`, `OUTPUT_0`
- `sa2ul-8db3e870`: read `0x4e00008`, `0x00000a8b`; model `ENGINE_STATUS`, `SA2UL`, `SA3UL`, `ENGINE_ENABLE_CONTROL`
- `sa2ul-16bba98d`: read `0x40901000`, `0xffffffff`, `0x04e01000`, `0x00000a9b`, `SA2UL`, `SA2UL0`; model `ENGINE_ENABLE_CONTROL`, `SA2UL`, `CPPI_PORT_IN`, `CPPI_PORT_OUT`, `SA3UL`
- `sa2ul-72a63b45`: read `0x4e00000`, `0x4e011fc`; model `SA2UL`, `ENGINE_ENABLE_CONTROL`
- `sa2ul-5257e7df`: read `0x4e01000`; model `ENGINE_ENABLE_CONTROL`, `CPPI_PORT_IN_EN`, `CPPI_PORT_OUT_EN`, `ENCSS_EN`, `AUTHSS_EN`
- `sa2ul-d1659cbc`: read -; model `SA2_UL0`, `CTXCACH_EXT_DMA`, `SA_CTX_MAX_SZ`
- `sa2ul-7b3781af`: read -; model -
- `sa2ul-394bc612`: read -; model -
- `sa2ul-fd8d52a5`: read -; model `AUX2`
- `sa2ul-0b78cfaa`: read -; model -
- `sa2ul-db78c427`: read -; model -
- `sa2ul-56e88b41`: read -; model `MD5`
- `sa2ul-2c944b00`: read -; model -
- `sa2ul-59e527b7`: read -; model -
- `sa2ul-701f1af1`: read -; model -
- `sa2ul-6e407a36`: read -; model -
- `sa2ul-6eeed173`: read -; model `EM1`, `AM1`, `OUTPORT2`
- `sa2ul-1ec816a0`: read -; model -
