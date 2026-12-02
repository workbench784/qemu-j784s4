<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->
# mmc: status

How far the model covers this block, measured against TI's J784S4 TRM (SPRUJ52), and the readings still to be made on real hardware. The terms used here (captured, documented behaviour, open reading, a reading's id, `-`) are explained under "Reading `status.md`" in [the blocks overview](../README.md).

## Register coverage

TRM sections: 12.3, 12.3.6

| Registers | Not applicable | In scope | Modelled | Partly modelled | Stub | Missing | Captured |
|---|---|---|---|---|---|---|---|
| 286 | 46 | 240 | 182 | 58 | 0 | 0 | 100.0 % |

Captured = modelled fully or partly, of the registers in scope.

## Open real-hardware readings (132)

Places where the model rests on a value the TRM does not state outright; each waits for a reading on a real J784S4 (areas: mmc). Read: the addresses and registers to read. Model: the names and values the model uses.

- `mmc-1adf6d69`: read -; model -
- `mmc-49de741d`: read `MCU_ESM0`; model `FSAS_0`, `MCU_FSS_ECC_ERR_INT`
- `mmc-88b1551e`: read `IRQ_EOI`; model -
- `mmc-b9772c28`: read `ECC_EN`, `IRQ_STATUS_RAW`, `ERR_WRT_TYPE`, `ECC_RGSIZ`, `WRT_ERR_ADR`, `WRT_ERR_BEN`, `ECC_WRITE_NONALIGN`; model `ECC_EN`
- `mmc-70d1d6b5`: read -; model -
- `mmc-6ec41de7`: read `FSS_DAT_REG0`; model -
- `mmc-eeb40adf`: read -; model -
- `mmc-3c9905a8`: read `GICD_ISPENDR`, `MCU_FSS0_FSAS_0_OTFA_INTR_ERR_PEND`; model -
- `mmc-0faf2d30`: read `MASTER_EN_RD`, `R_SIZE`; model -
- `mmc-c3a15a3b`: read `INIT_DONE`; model `INIT_DONE`
- `mmc-c59183c7`: read `MDLL_LOCK`, `SDL_LOCK`, `MDLL_CODE`; model `MDLL_LOCK`, `SDL_LOCK`
- `mmc-a1f4800c`: read `GICD_ISPENDR`; model -
- `mmc-d7541a14`: read `AGGR_STATUS_SET`; model `AGGR_STATUS_SET`
- `mmc-16b27438`: read `ECC_WRAP_REV`, `ECC_VECTOR`; model -
- `mmc-6c0985ab`: read `MMCSD0`, `POWER_CONTROL`; model `SD_BUS_POWER`
- `mmc-32449d3c`: read `HOST_CONTROL2[7:6]`, `CTL_CFG_1`; model `CMD21`
- `mmc-f2926301`: read `ENB_SPI_FLD`; model `ENB_SPI`
- `mmc-f997f296`: read `ENB_DIR_ACC_CTLR`; model -
- `mmc-76d0166a`: read `MMCSD0`, `CMD7`, `CMD5`, `CMD13`, `CURRENT_STATE`, `CMD0`, `CMD1`; model `CMD19`, `CMD14`, `CMD5`, `CMD0`
- `mmc-b786ebe3`: read `0x04e84034`, `UFS0`; model -
- `mmc-3a3796bf`: read `0x04e84094`, `0x15600000`, `0x04e84090`, `0x04e84098`; model `DME_PEER_GET`
- `mmc-21884bd1`: read `0x04e84090`, `0x04e84098`, `0x04e84030`, `0x04e84020`, `SS_CTRL`; model `DME_LINKSTARTUP`
- `mmc-06fa9db1`: read `0x04e84058`; model -
- `mmc-87374666`: read `0x04f8810c`, `HS200`, `PHY_CTRL_4`; model `MMCSD0`, `HS200`, `PHY_CTRL_4`
- `mmc-5244831f`: read `0x02A24080`, `0x00400A64`, `0x00400120`, `SEC_ENABLE_SET_REG0`; model `MMCSD0`, `PSC0`, `MMCSD1`
- `mmc-75d58eee`: read `0x47040000`, `0x47044000`, `0x42000a28`, `0x42000120`, `0x47000004`, `DEV_DELAY`; model -
- `mmc-abb34246`: read `0x47034010`, `0x40000000`, `0x47060080`, `0x47010008`, `0x1234`, `0x42000a30`, `0x42000120`, `MBAR0`; model `PSC0`
- `mmc-a772285d`: read `OSPI0`; model `OSPI0`
- `mmc-8728a071`: read -; model `MT25QU512A`
- `mmc-aadc53e9`: read -; model `MT35XU01G`
- `mmc-04697bff`: read `0x47040090`, `0x47040094`, `0x470400A0`, `FLASH_CMD_CTRL`, `FLASH_CMD_ADDR`, `NUM_DUMMY_CYCLES`; model `MT35XU01G`
- `mmc-120b9abd`: read -; model `MT35XU01G`
- `mmc-bfd0c422`: read `0x800005`, `0x000005`, `CFR4V`, `CFR4N`; model `CFR1N`, `CFR5N`, `CFR1V`, `CFR5V`
- `mmc-4c445275`: read -; model `MT35XU01G`
- `mmc-338703e9`: read `0x000002`, `0x000006`, `0x47040094`, `0x47040090`, `0x470400A0`, `FLASH_CMD_ADDR`, `FLASH_CMD_CTRL`, `FLASH_RD_DATA_LOWER`; model `CFR1N`, `CFR2N`, `CFR3N`, `CFR4N`, `CFR5N`
- `mmc-1fee201d`: read -; model `OSPI1`, `MT25QU512A`, `JESD216B`
- `mmc-85584d28`: read `OSPI0`; model -
- `mmc-756f53f9`: read `ECC_BCH_LEVEL`, `ECC_SIZE`, `LOCATION_STS_1`, `ERROR_LOCATION_0`; model `ERROR_LOCATION`
- `mmc-7f81812a`: read `ECC_SIZE`, `LOCATION_STS_0`; model `ECC_SIZE`, `ECC_CORRECTABLE`, `ECC_NB_ERRORS`
- `mmc-f2a09baa`: read `BCH16`, `LOCATION_STS_0`; model `ECC_BCH_LEVEL`
- `mmc-3390e196`: read `0x05380014`; model -
- `mmc-9304fb6e`: read `0x05380080`; model -
- `mmc-292fd3e9`: read `0x47000074`, `ERR_ECC_TYPE`; model `ERR_ECC_BLOCK_ADR`, `ERR_ECC_TYPE`, `ERR_WRT_TYPE`
- `mmc-96cddd2c`: read `0x400000000`, `0x500000000`; model `FSS0`, `FSS1`
- `mmc-3f608414`: read `0x54000000`, `0x40F040A0`, `CTRLMMR_MCU_FSS_CTRL`; model `MCU_FSS_CTRL`
- `mmc-2678e032`: read `0x47000014`, `0x47000010`, `ECC_ERROR_1BIT`, `IRQ_STATUS_RAW`, `MCU_ESM0`; model `IRQ_EOI`
- `mmc-887121ca`: read `0x01800CD8`, `0x47010014`, `0x4701001C`, `0x018002EC`, `0x47010010`, `0x0180026C`, `GICD_ICFGR54`, `GICD_ICPENDR27`; model `IRQ_EOI`, `MCU_FSS0_FSAS_0_ECC_INTR_ERR_PEND`
- `mmc-3701ae73`: read `0x0180026C`, `GICD_ISPENDR27`; model -
- `mmc-417a32d9`: read `RGST0`, `RGSI0`, `RGCFG0`, `WRT_PROTECT0`, `MASTER_EN_RD`; model `MASTER_EN_RD`, `FSS0`, `R_SIZE`, `WRT_PROTECT`, `WRT_ERR`, `IRQADDINFO0`
- `mmc-7237e435`: read -; model `MASTER_EN_RD`, `R_SIZE`, `AES_MODE`, `MAC_MODE`
- `mmc-4d132a5c`: read -; model `OTFA_WAIT`
- `mmc-14c9d900`: read `0x47010004`, `0x47010034`, `0x47010078`; model `FSS0`, `WRT_ERR_ADR`, `WRT_ERR_BEN`
- `mmc-46099cff`: read `0x47034008`; model -
- `mmc-9745de81`: read `0x80000000`, `0x47034004`, `0x01800200`, `GICD_ISPENDR27`; model `HPB_INTR_OUT_0`
- `mmc-ad9bab6a`: read `0x04000000`, `0x01000000`, `0x47034000`, `CS0`, `MBAR0`, `MBAR1`, `HB_OSPI`; model `CS0`
- `mmc-2f4f6e3c`: read `0x47000004`, `0x47034000`, `HB_OSPI`; model -
- `mmc-aac955e8`: read `0x47034020`, `CS0`, `MCR0`, `ID0`, `CR0`; model `ID0`, `ID1`, `CR0`, `CR1`
- `mmc-06671053`: read `CS0`; model -
- `mmc-659c7821`: read `0x47034048`, `0x11223344`, `CS0`; model -
- `mmc-becec28d`: read `0x1000`, `0x1002`, `MCR0`, `MBAR0`; model `CS0`, `ID0`, `ID1`, `CR0`, `CR1`
- `mmc-0e8b47f6`: read `0x04F800C0`, `0x04F80028`, `HOST_CONTROL1`; model -
- `mmc-9dadc4da`: read `0x04F800C8`, `0x04F80120`, `0x04F800C4`, `0x04F80030`; model `UHS2_ERR_INTR_STS`, `UHS2_ERR_INTR_STS_ENA`, `ERROR_INT_STAT`
- `mmc-b54ab59c`: read `0x47044008`, `PSC0`; model `OSPI_CFG_STAT`, `MEM_INIT_DONE`
- `mmc-40c77450`: read `0x42000a30`, `0x42000120`, `0x47030008`, `PSC0`; model `RAM_STAT`, `INIT_DONE`, `PSC0`
- `mmc-576b991c`: read `0x47030004`, `PSC0`; model `DLL_STAT`, `MDLL_LOCK`, `SDL_LOCK`, `INIT_DONE`, `MDLL_CODE`
- `mmc-cf7c87d3`: read `0x04fb8100`, `0x80000000`; model `MMCSD1`, `PHY_CTRL_1`, `IOMUX_ENABLE`
- `mmc-32ca6c67`: read `HS200`; model `MMCSD0`, `PHY_STAT_1`
- `mmc-f4984491`: read `0x04f88130`, `0x04f88100`, `0x04f88110`, `HS200`, `PHY_CTRL_5`; model `MMCSD0`, `PHY_STAT_1`, `PHY_CTRL_1`, `PHY_CTRL_5`
- `mmc-f6252d88`: read `0x04f88114`, `0x87000000`, `0x90000000`; model `MMCSD0`, `PHY_CTRL_6`
- `mmc-5ec11bf7`: read `0x04f80040`; model `MMCSD0`, `CTL_CFG_2`
- `mmc-96efabb8`: read -; model `MMCSD0`, `PHY_STAT_1`
- `mmc-c879c797`: read `MMCSD0`, `CMD7`, `CMD5`, `CMD13`, `CURRENT_STATE`, `CMD0`, `CMD1`; model `CMD19`, `CMD14`, `CMD5`
- `mmc-1f1dc309`: read `CMD6`, `HS_TIMING`; model `CMD6`, `HS_TIMING`, `BUS_WIDTH`, `SWITCH_ERROR`, `CMD13`
- `mmc-aa0e3aa4`: read -; model `CQ_RESP_ERR_MASK`, `RESP_ERR_DET`
- `mmc-16b6d18a`: read `0x04F8810C`; model `CQ_TASK_DOOR_BELL`, `CQ_TASK_COMP_NOTIF`
- `mmc-015faa62`: read `0x04f80208`; model `CQ_CONFIG`, `TASK_DESC_SIZE`, `CQ_ENABLE`
- `mmc-6d33b0cb`: read `0x04f80214`, `0x04f80208`, `0x04f8020c`; model `HALT_BIT`, `HALT_COMPLETE`, `CQ_ENABLE`
- `mmc-197ea4ba`: read `0x04f8021c`, `0x00001f7f`, `0x00009fff`; model `CQ_INTR_COALESCING`, `CTR_THRESHOLD`, `TIMEOUT_VAL`
- `mmc-60857ac4`: read `SDHCI_INT_STATUS`; model `MMCSD0`, `CQ_INTR_STS`, `CQ_INTR_SIG_ENA`
- `mmc-75a90859`: read `0x04f80028`, `0x90000000`, `0x04f80032`, `HS400`; model `MMCSD0`, `HS400`, `ERROR_INTR_STS`
- `mmc-d069bbc7`: read `0x04f80050`, `0x04f8003c`, `0x04f80008`, `0x10000`, `0x04f8000c`, `0x0d1a0000`, `0x04f80032`, `MMCSD0`; model `CMD12`, `AUTOCMD_ERR_STS`
- `mmc-4f6a166b`: read `0x04f80008`, `0x10000`, `0x04f8000c`, `0x0d1a0100`, `0x04f80030`, `MMCSD0`, `CMD13`, `RESP_INTR_DIS`; model `TRANSFER_MODE`, `RESP_INTR_DIS`
- `mmc-4ebf2e58`: read `0x04f8003e`, `0x1400`, `ADMA2_LEN_MODE`, `ADMA2`; model `ADMA2`
- `mmc-ff506399`: read `0x04f8003e`, `0x1000`, `0x04f80028`, `0x04f80078`, `0x04f80030`, `CMD17`; model `ADMA3`, `ADMA2`
- `mmc-56a1c00c`: read `0x04f80060`, `0x04f8003e`, `0x8000`, `0x04f8002c`, `MMCSD0`; model -
- `mmc-f0804643`: read `0x04f80052`, `0x0b1f`, `0x04f80032`, `0x04f8002f`, `0xffff`, `FORCE_EVNT`, `ERR_INT_STS`; model `ERROR_INTR_STS`
- `mmc-2d7aae9b`: read `0x04f80029`, `0x90000000`; model `SD_BUS_POWER`, `MMCSD0`
- `mmc-2968623a`: read `0x04f80024`, `0x04f80029`; model `MMCSD0`, `CTL_CFG_2`
- `mmc-d90f55f4`: read `0x47040000`, `0x47040040`, `ENB_LEGACY_IP_MODE`, `IRQ_MASK`, `IRQ_STATUS`, `TX_FIFO_FULL`; model -
- `mmc-50bd9690`: read -; model `NUM_BURST_REQ_BYTES`
- `mmc-4d43b104`: read `0x47040040`, `POLL_REP_DELAY`, `POLLING_POLARITY`, `ENABLE_POLLING_EXP`, `NO_OF_POLLS_BEF_EXP`, `IRQ_STATUS`; model `D_NSS`, `POLL_REP_DELAY`, `NO_OF_POLLS_BEF_EXP`
- `mmc-dad5a937`: read `0x470400B0`; model `POLLING_FLASH_STATUS`, `DEVICE_STATUS_VALID`, `INDIRECT_OP_DONE`
- `mmc-41e3cf4c`: read `FLASH_CMD_CTRL`, `IRQ_STATUS`; model `CMD_EXEC_STATUS`, `STIG_REQ_INT`
- `mmc-484e9e51`: read `POLLING_POLARITY`, `NO_OF_POLLS_BEF_EXP`; model `POLL_EXP_INT`
- `mmc-6731f9cf`: read `MCU_OSPI0_RESET_OUT0`; model `RESET_PIN`, `RESET_CFG`, `HOLD_PIN`
- `mmc-f50834b5`: read `0x47040060`; model `IND_OPS_DONE_STATUS`, `NUM_IND_OPS_DONE`
- `mmc-83e9270c`: read `0x470400b4`, `PHY_CONFIGURATION`, `PHY_MASTER_CONTROL`, `DLL_OBSERVABLE_LOWER`, `LOCK_VALUE`, `INITIAL_DELAY`; model `PHY_MASTER_CONTROL`, `BYPASS_MODE`, `PHY_CONFIGURATION`, `DLL_OBSERVABLE_LOWER`, `OSPI0`, `DLL_LOCK`, `LOOPBACK_LOCK`, `LOCK_VALUE`
- `mmc-fff4a24f`: read `0x500000000`, `0x82000000`; model `IND_AHB_ADDR_TRIGGER`, `INDIRECT_TRIGGER_ADDR_RANGE`, `OSPI0`
- `mmc-b777f81a`: read `0x04e84034`, `UFS0`; model `DME_RESET`, `DME_ENABLE`
- `mmc-907e5bb4`: read `0x04e84094`, `0x15600000`, `0x04e84090`, `0x04e84098`; model `DME_PEER_GET`, `PEER_COMMUNICATION_FAILURE`
- `mmc-1b156c3b`: read `0x04e84090`, `0x04e84098`, `0x04e84030`, `0x04e84020`, `SS_CTRL`; model `DME_LINKSTARTUP`
- `mmc-cf56f0c4`: read `0x04e84058`; model -
- `mmc-988515ea`: read `0x04e8500c`; model `ASF_INT_TEST`
- `mmc-d6fa5d3e`: read -; model `FSS_AES_EN_IPCFG`
- `mmc-0e598e1c`: read -; model `CRYPTO_BUSY`, `FSS0`
- `mmc-11a0de54`: read -; model `IRQ_STATUS`
- `mmc-7472dbba`: read `IRQ_STATUS_RAW`; model `FSAS_0`, `MISC_0`
- `mmc-e9c6bb6d`: read `IRQ_STATUS`; model -
- `mmc-1dc07364`: read -; model -
- `mmc-00cf7775`: read `ECC_EN`; model `ECC_EN`, `FSS0`, `WRT_ERR_ADR`, `WRT_ERR_BEN`
- `mmc-230d010e`: read -; model -
- `mmc-cd67ac2a`: read -; model -
- `mmc-3b70508c`: read -; model -
- `mmc-73893961`: read -; model -
- `mmc-dbe1757b`: read -; model -
- `mmc-c294aef1`: read -; model `WRAP_REV`
- `mmc-3b954272`: read `MMCSD0`; model `TIMEOUT_CLK_FREQ = 1`
- `mmc-d5614aad`: read `CTL_CFG_7`, `PRESET_VALUE1`; model `SDCLK_FRQSEL`
- `mmc-9462ebb0`: read `CTL_CFG_4`, `MAX_CURRENT_CAP`; model -
- `mmc-19a02f9b`: read `PHY_CTRL_4`, `SWRST_FOR_ALL`, `SDHCI_RESET_ALL`; model -
- `mmc-21200af2`: read `MMCSD0`, `POWER_CONTROL`; model `SD_BUS_POWER`
- `mmc-2ddaf476`: read -; model `CMD21`
- `mmc-3c6a1a10`: read -; model `TASK_DESC_SIZE`, `CQ_ENABLE`
- `mmc-1069df27`: read `IOMUX_ENABLE`, `CMD0`, `CMD8`; model `IOMUX_ENABLE`
- `mmc-27877482`: read -; model `CQ_INTR_COALESCING`, `CTR_THRESHOLD`, `TIMEOUT_VAL`
- `mmc-926d90a1`: read -; model `NB_OF_STIG_READ_BYTES`
- `mmc-0252bf37`: read `ENB_SPI_FLD`; model `ENB_SPI`
- `mmc-c43fa734`: read `ENB_DIR_ACC_CTLR`; model -
- `mmc-6eb0a8f9`: read -; model -
- `mmc-a1b0b2f4`: read `0x80000000`, `0x47034004`, `0x0180026C`; model `HPB_INTR_OUT_0`
- `mmc-2f144897`: read -; model -
- `mmc-9c0f7cc0`: read -; model `ID0`, `ID1`, `CR0`, `CR1`
