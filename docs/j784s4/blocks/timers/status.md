<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->
# timers: status

How far the model covers this block, measured against TI's J784S4 TRM (SPRUJ52), and the readings still to be made on real hardware. The terms used here (captured, documented behaviour, open reading, a reading's id, `-`) are explained under "Reading `status.md`" in [the blocks overview](../README.md).

## Register coverage

TRM sections: 12.9, 12.9.1, 12.9.2, 12.9.3

| Registers | Not applicable | In scope | Modelled | Partly modelled | Stub | Missing | Captured |
|---|---|---|---|---|---|---|---|
| 73 | 0 | 73 | 68 | 5 | 0 | 0 | 100.0 % |

Captured = modelled fully or partly, of the registers in scope.

## Open real-hardware readings (93)

Places where the model rests on a value the TRM does not state outright; each waits for a reading on a real J784S4 (areas: dmtimer). Read: the addresses and registers to read. Model: the names and values the model uses.

- `dmtimer-49d09a51`: read `0x03000000`, `EPWM0`; model -
- `dmtimer-bb20273f`: read -; model -
- `dmtimer-193491d3`: read -; model -
- `dmtimer-02b047ca`: read -; model -
- `dmtimer-26e9795b`: read `EPWM0`; model `EPWM0`, `EPWM2`, `CTRL_MMR`, `EPWM3_CTRL`, `ECAP0`
- `dmtimer-1f4d148d`: read -; model -
- `dmtimer-ada6e3d5`: read -; model -
- `dmtimer-573ff537`: read -; model -
- `dmtimer-ff67f37d`: read -; model -
- `dmtimer-62a86236`: read -; model `CHPEN = 1`
- `dmtimer-ee3a8937`: read -; model -
- `dmtimer-ec5a5c3d`: read -; model -
- `dmtimer-bb1b6228`: read `TZ0`; model -
- `dmtimer-da5b5ef7`: read -; model -
- `dmtimer-dd90e97c`: read -; model -
- `dmtimer-c4cd0223`: read -; model -
- `dmtimer-b629b105`: read -; model `SOEN = 1`
- `dmtimer-5fecfc19`: read `PCRI_FLG`; model `PCRI_FLG`
- `dmtimer-169a6860`: read -; model -
- `dmtimer-68fbdca7`: read -; model -
- `dmtimer-c529830e`: read `FREE_SOFT`; model `FREE_SOFT = 2`
- `dmtimer-e63e045a`: read `CTRL_MMR`; model -
- `dmtimer-c87e2a35`: read `0xFFFF`; model -
- `dmtimer-f946f9be`: read `EPWM0`; model `HRPWM_HRCTL`
- `dmtimer-cf2d8877`: read `EPWM0`; model -
- `dmtimer-dff642d4`: read -; model -
- `dmtimer-3fdbcdfa`: read -; model -
- `dmtimer-e9c17c35`: read -; model -
- `dmtimer-eb7f649a`: read `0xFFFF`; model -
- `dmtimer-917d2f9e`: read -; model `CTRL_MMR`
- `dmtimer-f2a1ead0`: read -; model `IEI = 2`
- `dmtimer-53027950`: read -; model `XCR = 0`
- `dmtimer-082b5216`: read -; model -
- `dmtimer-5c5f4c1d`: read -; model `FREE_SOFT`
- `dmtimer-84692593`: read `0x03000032`, `0xffff`, `0x03000034`, `0xff0f`, `0x3303`, `EPWM0`; model -
- `dmtimer-9c781363`: read `0x0b00`, `0x0300`; model -
- `dmtimer-053862fe`: read -; model -
- `dmtimer-744254f4`: read `EPWM0`; model -
- `dmtimer-ee04e427`: read `ECAP0`, `ECAP0_IN`, `CAP3`, `CAP4`; model `CEVT4`
- `dmtimer-d99a289b`: read `EPWM0`; model `EPWM_ETSEL`
- `dmtimer-62aceae5`: read `EPWM0`; model -
- `dmtimer-8ced9e1b`: read -; model `EPWM_ETCLR`, `EPWM_ETFRC`
- `dmtimer-920b55dd`: read -; model `EPWM_TZCLR`, `EPWM_TZFRC`
- `dmtimer-c0dc3df4`: read -; model -
- `dmtimer-4f22e81d`: read -; model `ECAP_ECCTL`
- `dmtimer-c11cd1e8`: read `OUT_SEL`, `TIMER_IO0`; model `OUT_SEL`
- `dmtimer-08cdde5d`: read `CAP_SEL`, `MCU_TIMER_IO`, `TCAR_IT_FLAG`; model `MCU_TIMER`, `CAP_SEL`
- `dmtimer-0929b80a`: read `TIMER14`, `TIMESYNC_INTRTR0`; model `TIMESYNC_INTRTR0`
- `dmtimer-1be00d2f`: read `0x1000`, `ECAP1`, `SYNCI_EN`, `ECAP0`, `SYNCO_SEL`; model `ECAP0`, `ECAP1`, `ECAP2`
- `dmtimer-69bb98cd`: read `EPWM0`, `EPWM0SYNCO`; model `EPWM0SYNCO`, `EPWM3SYNCO`
- `dmtimer-7697fab9`: read `0x40420040`, `0x42000A54`, `0x42000120`, `MCU_TIMER2`, `WKUP_PSC0`, `MDCTL_21`, `PD_MCU_P`; model `MCU_TIMER2`, `WKUP_PSC0`
- `dmtimer-408f08a7`: read `0x00104140`, `0x03000008`, `EPWM0_CTRL`; model `CTRL_MMR0`
- `dmtimer-cb5e4fd4`: read `TIMER_IO`; model -
- `dmtimer-b5b45de2`: read -; model -
- `dmtimer-6a1f8ce9`: read -; model -
- `dmtimer-e864ef80`: read `0xFFFFFFE0`; model -
- `dmtimer-d06dc3de`: read `0xFFFFFFFF`, `IRQSTATUS_RAW`; model -
- `dmtimer-4d96b9ba`: read -; model -
- `dmtimer-b8efd22b`: read `IRQSTATUS_RAW`; model -
- `dmtimer-e77cfb07`: read `TIMER0`, `CASCADE_EN`, `TIMER1`; model -
- `dmtimer-863e6781`: read `TIMER_IO`, `IRQSTATUS_RAW`, `TCAR1`; model -
- `dmtimer-bfcf0a9c`: read -; model `W_PEND`
- `dmtimer-2c36fe49`: read `TIMER0`, `MCU_TIMER0`; model -
- `dmtimer-68e486e9`: read -; model -
- `dmtimer-ddd134ea`: read `0x02420000`, `0x02420010`, `0x02420054`, `TIMER2`, `TIOCP_CFG`; model -
- `dmtimer-71bf8201`: read `0x02480040`, `0x00400A2C`, `0x00400120`, `TIMER8`, `PSC0`, `MDCTL_11`; model `TIOCP_CFG`
- `dmtimer-325503ed`: read `0x02420000`, `0x02420040`, `0x1234`, `0x02420042`, `0x5678`, `0x56781234`, `0x0242003c`, `0x0242003e`; model `MSB16`, `TCAR1`, `TCAR2`, `LSB16`
- `dmtimer-92fb8c20`: read -; model -
- `dmtimer-408e21bd`: read -; model `TIOCP_CFG`
- `dmtimer-0666d750`: read `0x02420038`, `0x0242003C`, `0x00109008`, `0x0010900c`, `0x00108108`, `TIMER2`, `CTRL_MMR0`; model `SET_CLOCK_PARENT`, `SET_FREQ`
- `dmtimer-5bf0708a`: read `ECAP0`, `ECAP0_IN`, `CAP3`, `CAP4`; model `CEVT4`
- `dmtimer-d07cda6a`: read `ECAP0`, `CAP1POL`, `ECAP0_IN`, `CEVT1`, `CEVT2`, `CAP2POL`; model -
- `dmtimer-d8fb7206`: read `0x00130100`, `ECAP0`, `ECAP0_IN`, `REARM_RESET`; model -
- `dmtimer-6b30beb9`: read `0x00160000`, `0x03100000`, `ECAP0`; model `ECAP_FICLK`
- `dmtimer-9c75bc55`: read `0x03200034`, `0x00040000`, `0x001041A0`, `0x00000004`, `EQEP0`, `QINT_CLR_FRC`, `QPEI_FRC`, `CTRL_MMR0`; model `CTRL_MMR0`, `EQEP_STAT`, `PHASE_ERR`, `QPEI_FLG`, `QINT_CLR_FRC`, `QPEI_FRC`, `QPEI_CLR`, `QPEI_EN`
- `dmtimer-e3e3fb44`: read `0x03000000`, `0xffff`, `0xff0f`, `0x3303`, `EPWM0`; model -
- `dmtimer-e0573738`: read `0x03000000`, `EPWM0`; model `INTEN = 1`, `INTEN = 0`
- `dmtimer-570ea644`: read `EPWM0`; model -
- `dmtimer-f09a174c`: read `EPWM0`, `EPWM0_A`; model -
- `dmtimer-ef5ee2f1`: read `EPWM0`, `EPWM0_A`; model -
- `dmtimer-1d1e8986`: read `EPWM0`, `EPWM0_A`; model -
- `dmtimer-290233b6`: read `EPWM0`, `TB_CLKEN`, `EPWM0_A`; model `TBCNT = 0`
- `dmtimer-590a4e60`: read `EPWM0`, `EPWM0_A`; model -
- `dmtimer-78fd8d3f`: read `0x03010006`, `0x1234`, `0x03010000`, `0x000f`, `0x00104144`, `0x03000000`, `0x004b`, `0x03010008`; model `TB_CLKEN = 0`, `CTRMODE = 3`, `PHSEN = 1`
- `dmtimer-812168ec`: read `0x03000002`, `EPWM0`, `TB_CLKEN`; model -
- `dmtimer-fde73746`: read `0x00104140`, `0x03000024`, `0x0101`, `TB_CLKEN`, `EPWM0`; model `EALLOW = 0`
- `dmtimer-4d6486f2`: read `0x03000010`, `0x1200`, `EPWM0`; model -
- `dmtimer-e06530a2`: read `EPWM0`; model `INTEN = 1`, `INT = 0`
- `dmtimer-7240e081`: read `0x0b00`, `0x0300`, `EPWM0`; model -
- `dmtimer-1de4ac60`: read `0x0300000A`, `0x1234`, `0x0300000B`, `0x5634`, `EPWM0`; model -
- `dmtimer-f79b51cd`: read `0xFFFF`, `EPWM0`, `TB_CLKEN`; model `EPWM_FICLK`
- `dmtimer-9d862244`: read `TIMER6`, `CLK_SEL`, `HFOSC0`; model `CLK_12M_RC`
- `dmtimer-2b18e277`: read `0x02420000`, `0x00109008`, `0x0010900c`, `0x00108108`, `0x02420038`, `0x0242003C`, `TIMER2`, `CTRL_MMR0`; model `CLK_12M_RC`, `MCU_TIMER`
