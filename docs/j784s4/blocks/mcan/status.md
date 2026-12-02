<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->
# mcan: status

How far the model covers this block, measured against TI's J784S4 TRM (SPRUJ52), and the readings still to be made on real hardware. The terms used here (captured, documented behaviour, open reading, a reading's id, `-`) are explained under "Reading `status.md`" in [the blocks overview](../README.md).

## Register coverage

TRM sections: 12.4, 12.4.4

| Registers | Not applicable | In scope | Modelled | Partly modelled | Stub | Missing | Captured |
|---|---|---|---|---|---|---|---|
| 93 | 18 | 75 | 73 | 2 | 0 | 0 | 100.0 % |

Captured = modelled fully or partly, of the registers in scope.

## Open real-hardware readings (36)

Places where the model rests on a value the TRM does not state outright; each waits for a reading on a real J784S4 (areas: mcan). Read: the addresses and registers to read. Model: the names and values the model uses.

- `mcan-501130fe`: read `0x027010D0`, `0x027010CC`, `MCAN0`, `ECC_VECTOR`, `ECC_CTRL`; model -
- `mcan-05e5967b`: read `MCAN0`, `ECC_VECTOR`, `ECC_CTRL`, `RXF0S`; model -
- `mcan-bfc4facf`: read `0x7105`, `MCU_MCAN0`, `SFID2`, `FE1`, `MCU_PDMA0`; model `DEBUG_2`, `RT_ENABLE`
- `mcan-496ac951`: read `RXF0C`, `MCAN_IR`; model -
- `mcan-3350240c`: read `0x40520000`, `0x40528000`, `0x40528018`, `0x40528020`, `0x40528050`, `0x00010000`, `0x40520024`, `0x40520004`; model `TSS = 2`
- `mcan-3151f575`: read -; model -
- `mcan-b4ee58b4`: read `PDMA_MCAN`; model -
- `mcan-70be727f`: read `NDAT1`, `RXF0S`, `RXF1S`; model `EFEC = 7`
- `mcan-8837f25f`: read -; model `FDOE = 0`, `LEC = 2`
- `mcan-88052d3d`: read -; model `TX = 2`, `LEC = 1`, `RP = 1`, `EP = 1`
- `mcan-fd643b48`: read `0x02A78014`, `0x02A78008`, `MCAN0`, `ECC_CTRL`, `FORCE_DED`, `FORCE_N_ROW`, `ERROR_ONCE`, `ECC_VECTOR`; model -
- `mcan-812289c5`: read `PDMA_MCAN`; model `SFID2`, `EFID2`
- `mcan-48e500a0`: read `RXF0S`; model `LBCK = 1`, `MON = 0`
- `mcan-499a03f0`: read `RXF0C`, `RXF0S`, `RF0L`; model -
- `mcan-05a95657`: read `0x02A78008`, `0x02A78014`, `0x027010D0`, `0x02701050`, `0x027010CC`, `MCAN0`, `ECC_VECTOR`, `ECC_CTRL`; model `MCAN_TXBRP`
- `mcan-fc747e95`: read -; model `TDC = 1`
- `mcan-be6caa35`: read -; model `LEC = 4`
- `mcan-f9e2e10f`: read `0x8000`, `PDMA_MCAN`; model -
- `mcan-a1eb214c`: read `0x40528000`, `0x40528018`, `MCU_MCAN0`, `SET_DEVICE`; model `INIT = 0`
- `mcan-fecab343`: read `0x40520000`, `0x40528000`, `0x40528018`, `0x405280D0`, `0x405280CC`, `0x405280D8`, `MCU_MCAN0`; model `ASM = 1`
- `mcan-7d7b0301`: read `0x40520000`, `0x40528000`, `0x405280D0`, `0x405280D8`, `MCU_MCAN0`, `MCU_MCAN0_TX`; model `MCAN_TXBRP`
- `mcan-ee4165ef`: read `0x40528044`, `0x40528018`, `0x405280CC`, `MCU_MCAN0`; model `BO = 0`, `BO = 1`, `REC = 0`
- `mcan-fe49d5f6`: read `MCAN_TEST`; model `TEST = 0`, `TEST = 1`
- `mcan-d87cff85`: read -; model -
- `mcan-ab60ba92`: read -; model `CCE = 1`
- `mcan-f5902e1e`: read `0x02701000`, `0x02708000`, `0x02A78000`, `0x02A78008`, `0x02A78014`, `0x02701050`, `0x02A78140`, `MCAN0`; model -
- `mcan-fbca3383`: read `0x40520004`, `0x40528018`, `MCU_MCAN0`; model `DBGSUSP_FREE = 0`
- `mcan-b409d338`: read `0x40520004`, `0x40528018`, `MCU_MCAN0`; model `MCANSS_CTRL`
- `mcan-13a2e163`: read `0x40520004`, `MCU_MCAN0`; model -
- `mcan-0b7d8b4b`: read `0x40520000`, `0x40528000`, `0x40528018`, `0x40528020`, `0x40520024`, `0x00FFFFFF`, `0x40520004`, `0x40528024`; model `MCANSS_EXT_TS_PRESCALER`
- `mcan-15cc3f0b`: read `0x40520008`, `0x02700008`, `MCU_MCAN0`, `MCAN0`; model `MCANSS_STAT`, `MEM_INIT_DONE`, `ENABLE_FDOE`
- `mcan-81c1728a`: read `0x40520000`, `0x40528000`, `0x40520024`, `0x40520004`, `0x00FFFFFF`, `0x40520028`, `0x4052000C`, `0x40520010`; model `MCANSS_EOI`, `MCANSS_EXT_TS_UNSERVICED_INTR_CNTR`, `MCANSS_IRS`
- `mcan-1c2ac6a2`: read `MCAN0`, `MCAN_RWD`; model `MCAN_RWD`
- `mcan-597eede8`: read `MCAN0`, `MCAN_TEST`; model `TEST = 0`
- `mcan-b42a3fd5`: read -; model `TX = 2`
- `mcan-7f5056b5`: read `0x40700000`, `0x40700040`, `0x40700140`, `0x40700008`, `0x00208000`, `0x40700020`, `MCU_MCAN0`, `ECC_SEC_STATUS_REG0`; model `ECC_SEC_STATUS_REG0`, `ECC_DED_STATUS_REG0`, `ECC_ERR_STAT1`, `ECC_SEC`, `ECC_DED`
