<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->
# gpio: status

How far the model covers this block, measured against TI's J784S4 TRM (SPRUJ52), and the readings still to be made on real hardware. The terms used here (captured, documented behaviour, open reading, a reading's id, `-`) are explained under "Reading `status.md`" in [the blocks overview](../README.md).

## Register coverage

TRM sections: 12.1, 12.1.2

| Registers | Not applicable | In scope | Modelled | Partly modelled | Stub | Missing | Captured |
|---|---|---|---|---|---|---|---|
| 53 | 0 | 53 | 53 | 0 | 0 | 0 | 100.0 % |

Captured = modelled fully or partly, of the registers in scope.

## Open real-hardware readings (26)

Places where the model rests on a value the TRM does not state outright; each waits for a reading on a real J784S4 (areas: gpio). Read: the addresses and registers to read. Model: the names and values the model uses.

- `gpio-9845c54c`: read `VGPIO_SEL`; model `VGPIO_SEL`
- `gpio-6bdc3941`: read `GPIO2`, `SET_DEVICE`; model -
- `gpio-2ead2892`: read -; model -
- `gpio-b5360c14`: read `0x42200044`, `0x00010057`, `0x42110074`, `0x42110008`, `WKUP_GPIOMUX_INTRTR0`, `WKUP_GPIO0_87`, `SET_RIS_TRIG45`; model `WKUP_GPIO0`, `WKUP_GPIOMUX`
- `gpio-87e0b027`: read `VGPIO_SEL`; model `VGPIO_SEL`
- `gpio-cb469998`: read `IN_DATA`; model `IN_DATA`
- `gpio-e8611267`: read `DEBOUNCE_SEL`, `DBOUNCE_CFG`; model -
- `gpio-1146a9ae`: read `WKUP_EN`; model `WKUP_EN = 0`
- `gpio-e747cd2c`: read `WKUP_EN`, `GLOBAL_WUEN`, `WUCLK_CTRL`; model `WKUP_EVT`, `WUCLK_CTRL`
- `gpio-f13b989f`: read `WKUP_EN`, `GLOBAL_WUEN`; model `GLOBAL_WUEN`, `WKUP_EVT`, `PMCTRL_IO_1`, `PMCTRL_IO_0`
- `gpio-445508bd`: read `WKUP_EN`; model `WKUP_EVT`
- `gpio-6e5dfa01`: read `GPIO2`, `SET_DEVICE`; model `WKUP_GPIO0`
- `gpio-36fbf6a8`: read `0x00610010`, `0xfffffffe`, `0x00400a24`, `0x00400120`, `0xffffffff`, `GPIO2`, `DIR01`, `PSC0`; model -
- `gpio-999f5627`: read -; model -
- `gpio-c05aaeeb`: read -; model -
- `gpio-22e853ab`: read -; model -
- `gpio-43a3ae19`: read `DIR45`, `GPIO0`, `IN_DATA45`; model `IN_DATA`
- `gpio-e2ea84a9`: read `IN_DATA`, `GPIO0`, `GPIO2`, `VGPIO_SEL`; model `IN_DATA`, `VGPIO_SEL`
- `gpio-e03517ac`: read `0x0011c044`, `0x00050000`, `0x00600020`, `GPIO0_17`, `PADCONFIG17`, `IN_DATA01`; model `IN_DATA`
- `gpio-4b9c9ad5`: read `0x43004020`, `0x42000a0c`, `0x42000120`, `0x42110000`, `WKUP_GPIO_CTRL`, `WKUP_PSC0`, `MDCTL3`; model -
- `gpio-7fe03c9c`: read `IN_DATA`; model -
- `gpio-a074c385`: read `0x00A00004`, `0x01800200`, `0x01800280`, `0x00600034`, `GPIO0_17`, `GPIOMUX_INTRTR0`, `MUX_CNTL`, `GICD_ISPENDR`; model `GPIO_INTSTAT`
- `gpio-3c786f6c`: read `0x00600000`, `0x0011d008`, `0x68ef3490`, `0x0011d00c`, `0xd172bc5a`, `0x0011c044`, `0x00050007`, `0x00600008`; model `GPIO_INTSTAT`, `GPIO_BINTEN`
- `gpio-551b4c5a`: read `0x00600008`, `0x00600034`, `GPIO0_17`; model `GPIO_BINTEN`, `GPIO_INTSTAT`
- `gpio-d5f4c036`: read `0x0011D008`, `0x00020000`, `0x0011F100`, `0x0011C044`, `0x0011E044`, `0x0011C040`, `CTRL_MMR0`, `PADCONFIG17`; model `CTRL_MMR`, `PADCONFIG17`, `CLAIMREG_P7_R0`
- `gpio-d67f3844`: read `INTSTAT01`; model -
