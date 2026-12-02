<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->
# uart: status

How far the model covers this block, measured against TI's J784S4 TRM (SPRUJ52), and the readings still to be made on real hardware. The terms used here (captured, documented behaviour, open reading, a reading's id, `-`) are explained under "Reading `status.md`" in [the blocks overview](../README.md).

## Register coverage

TRM sections: 12.1, 12.1.6

| Registers | Not applicable | In scope | Modelled | Partly modelled | Stub | Missing | Captured |
|---|---|---|---|---|---|---|---|
| 67 | 8 | 59 | 47 | 10 | 2 | 0 | 96.6 % |

Captured = modelled fully or partly, of the registers in scope.

## Open real-hardware readings (57)

Places where the model rests on a value the TRM does not state outright; each waits for a reading on a real J784S4 (areas: uart). Read: the addresses and registers to read. Model: the names and values the model uses.

- `uart-2eaea514`: read `0x02800000`, `0x02800018`, `UART0`; model `RI_STS`
- `uart-93429d2e`: read `UART5`, `MDR1`, `RXFIFO_LVL`; model `MDR1`, `MODE_SELECT`
- `uart-1910d6bd`: read `UART5`, `RXFIFO_LVL`; model `FIFO_EN`, `DMA_MODE`
- `uart-f359335e`: read `DIR_EN`, `DIR_POL`; model `MDR3`, `DIR_EN`, `TX_SR_E`
- `uart-21f2da35`: read `0x02800010`, `UART0`; model `MCR[4] = 1`
- `uart-c591c264`: read `0x42300018`, `0x02880018`, `0x40a00018`, `AM69`; model `MSR[4] = 1`
- `uart-2db8df6a`: read `0x02880018`, `0x40a00018`, `0x42300018`; model `MSR[4] = 1`
- `uart-4b06add8`: read `WKUP_UART0`; model `MCU_UART0`, `WKUP_UART0`
- `uart-41544ad2`: read `0x02880020`, `0x0288000C`, `0x02880010`, `MDR1`; model `MDR1`
- `uart-f881fae4`: read -; model `TCR_TLR`
- `uart-9fd37bf4`: read `0x02850000`, `0x0285000C`, `0x02850008`, `0x02850010`, `0x0285001C`, `0x02850040`, `0x02850020`, `0x02850004`; model `RX_TRIG_GRANU1`, `TX_TRIG_GRANU1`
- `uart-75d50299`: read `MDR1`; model `IER_IRDA`, `LINE_STS`, `TX_STATUS`, `STS_FIFO_TRIG`, `IER_CIR`, `ENHANCED_EN`
- `uart-74b264d7`: read -; model -
- `uart-947c7012`: read `0x02820000`, `0x02820054`, `0x02820010`, `0x02820020`, `0x00400AB0`, `0x00400120`, `0x00400128`, `0x004008B0`; model `TX_SR_E`
- `uart-28ed9870`: read `ISR2`; model `ISR2`
- `uart-7f658fbc`: read -; model -
- `uart-3fde130f`: read -; model -
- `uart-0188827a`: read -; model -
- `uart-c74e0284`: read `0x02800010`, `UART0`; model `MCR[4] = 1`
- `uart-bf3d67d0`: read `UART5`, `MDR3`, `DIR_EN`, `DIR_POL`; model `TX_SR_E`
- `uart-76a737aa`: read -; model -
- `uart-95721d96`: read `0x02850000`, `0x02850020`, `0x02850074`, `0x02850080`, `UART5`, `MDR1`, `FREQ_SEL`, `MDR3`; model `MDR3`, `NONDEFAULT_FREQ`, `FREQ_SEL`
- `uart-b8e2aeba`: read `MDR1`; model `DLL = 0`
- `uart-658fb8e1`: read -; model `SCR[3] = 1`
- `uart-905fb428`: read `0x02850000`, `0x02850008`, `0x0285000C`, `0x0285001C`, `0x02850014`, `0x02850018`, `UART5`, `XOFF2`; model `EFR[3:2] = 1`, `EFR[3:2] = 2`
- `uart-517d5840`: read `0x02850000`, `0x02850008`, `0x0285000C`, `0x02850010`, `0x02850014`, `0x02850018`, `0x0285001C`, `UART5`; model `EFR[3:2] = 3`
- `uart-e01ea2e2`: read `0x02850000`, `UART5`, `XOFF1`; model -
- `uart-5c117592`: read `0x02850000`, `0x02850010`, `0x02850008`, `0x02850020`, `0x02850014`, `UART5`, `MDR1`; model `UART_RESUME`
- `uart-09eabd0f`: read `0x02850000`, `0x02850010`, `0x02850008`, `0x02850020`, `0x0285000C`, `0x02850014`, `0x02850064`, `UART5`; model `BREAK_EN`
- `uart-c6aacd3c`: read `MDR1`; model `MDR1 = 7`, `RX_EN = 0`
- `uart-de7b70d2`: read `0x02850000`, `0x02850064`, `UART5`, `XON1`, `XOFF1`, `RXFIFO_LVL`; model `XOFF1`, `XOFF2`, `XON1`, `XON2`
- `uart-a37024bf`: read `0x02850000`, `0x02850010`, `0x02850008`, `0x02850020`, `0x02850014`, `0x02850064`, `UART5`, `MDR1`; model -
- `uart-852bb517`: read -; model `TX_SR_E`
- `uart-6afe7797`: read `0x02850000`, `0x02850010`, `0x02850008`, `0x02850020`, `0x02850064`, `UART5`, `MDR1`, `RXFIFO_LVL`; model `TIOCM_LOOP`
- `uart-89490d25`: read -; model -
- `uart-50aa93d3`: read `EFR2`; model `EFR2`
- `uart-6a67ad8a`: read -; model `UART_RXFLL`
- `uart-17ad3a3f`: read -; model -
- `uart-fa052418`: read -; model -
- `uart-0230674c`: read `RXFIFO_LVL`; model `RXFLL = 0`
- `uart-97a784bc`: read `MDR1`; model `SCT = 1`
- `uart-b68e3493`: read `MDR2`; model `MDR1[7] = 0`, `TXFLL = 0`
- `uart-d4a725dc`: read -; model `UART_RESUME`, `MDR2`
- `uart-f2838a1d`: read -; model `EFR2`
- `uart-746c4ac0`: read -; model `SEND_SIP`
- `uart-474fd5de`: read `0x02850000`, `0x02850010`, `0x02850008`, `0x0285000C`, `0x02850020`, `0x02850064`, `UART5`, `MDR1`; model `LCR[7] = 1`
- `uart-5cee36f2`: read -; model `LSR_IRDA[5]`, `RX_LAST_BYTE`
- `uart-41182d22`: read `MDR1`; model `RX_FIFO_E`
- `uart-a7f5009a`: read `0x02850000`, `0x0285000C`, `0x02850020`, `0x02850010`, `0x02850008`, `0x02850064`, `UART5`, `MDR1`; model `MDR1 = 6`
- `uart-c3546e82`: read `0x02850000`, `0x0285000C`, `0x02850020`, `0x02850008`, `0x02850004`, `UART5`, `MDR1`; model `UART_IIR`
- `uart-88baef11`: read -; model `IIR_IRDA`, `IIR_CIR`
- `uart-f3eec2a0`: read `0x02850000`, `0x02850058`, `0x02850054`, `UART5`; model `RESETDONE = 1`
- `uart-79148948`: read `0x02850000`, `0x0285000C`, `0x02850020`, `0x02850010`, `0x02850008`, `0x02850064`, `UART5`, `MDR1`; model `FCR[0] = 0`
- `uart-35ac0bf8`: read `TX_EN`; model -
- `uart-9eecd370`: read `0x02850000`, `0x02850020`, `0x02850010`, `0x02850008`, `0x02850064`, `UART5`, `MDR1`, `RXFIFO_LVL`; model `FIFO_EN`, `DMA_MODE`
- `uart-3ad1137a`: read -; model `SCR[2:1] = 2`
- `uart-9241adb1`: read -; model `TO_H`, `TO_L`, `EFR2`, `TIMEOUT_BEHAVE`
