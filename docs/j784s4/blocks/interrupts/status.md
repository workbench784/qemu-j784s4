<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Generated; do not edit. -->
# interrupts: status

How far the model covers this block, measured against TI's J784S4 TRM (SPRUJ52), and the readings still to be made on real hardware. The terms used here (captured, documented behaviour, open reading, a reading's id, `-`) are explained under "Reading `status.md`" in [the blocks overview](../README.md).

## Register coverage

TRM sections: 9.1, 9.2, 9.2.1, 9.2.2, 9.3, 9.4

| Registers | Not applicable | In scope | Modelled | Partly modelled | Stub | Missing | Captured |
|---|---|---|---|---|---|---|---|
| 3240 | 0 | 3240 | 3110 | 130 | 0 | 0 | 100.0 % |

Captured = modelled fully or partly, of the registers in scope.

## Open real-hardware readings (21)

Places where the model rests on a value the TRM does not state outright; each waits for a reading on a real J784S4 (areas: gic). Read: the addresses and registers to read. Model: the names and values the model uses.

- `gic-ebe0bc1e`: read `0x01000000`; model `GIC_TRANSLATER`, `GITS_TRANSLATER`
- `gic-674734a8`: read `0x01800008`, `0x01900004`, `0x01820004`, `0x0001143B`, `GICD_IIDR`, `GICR0_IIDR`, `GITS_IIDR`; model `GICD_IIDR`, `GICR_IIDR`, `GITS_IIDR`
- `gic-c7dfb431`: read `0x00A10004`, `0x00A20004`, `MUXCNTL_0`, `MAIN2MCU_LVL_INTRTR0`, `MUX_CNTL`; model `MAIN2MCU_LVL_INTRTR0`, `MAIN2MCU_PLS_INTRTR0`, `CMPEVENT_INTRTR0`, `TIMESYNC_INTRTR0`, `MCU_NAVSS0_INTR_ROUTER_0`, `MUX_CNTL`
- `gic-5d048200`: read `0x4D200C0180`, `0x4D200C0140`, `0x00700440`, `0x00700444`, `DED_ENABLE_SET_REG0`, `DED_STATUS_REG0`, `ESM0`; model `ESM_EVENTS_OUT_LEVEL_62`, `ESM0`
- `gic-248c0ff4`: read `0x80000000`, `0x01820084`, `0x00001000`, `0x01820080`, `0x1000`, `0x01820000`, `0x01820088`, `0x00700440`; model `ESM_EVENTS_OUT_LEVEL_61`, `GIC500SS_VBUSM_TO_GASKET`, `ESM0`, `GIC_AXIM_ERR`
- `gic-6ecdb667`: read `0x01900000`, `RES1`; model `GICR_CTLR`
- `gic-b0c65786`: read `0x01820008`, `0x09028F31`, `0x09028F71`; model `GITS_TYPER`
- `gic-26083b7d`: read `GITS_TRKICR`; model `GITS_TRKICR`
- `gic-8f273e2e`: read `GITS_TRKCTLR`, `GITS_TRKR`; model `GITS_TRANSLATER`, `GITS_TRKPIDR`, `GITS_TRKTGTR`
- `gic-89498aa6`: read `GITS_TRKICR`; model `GITS_TRANSLATER`
- `gic-d8353e72`: read `0x0182C008`, `GITS_TRKDIDR`; model `GITS_TRKCTLR`, `GITS_TRKR`, `GITS_TRKICR`
- `gic-b1ee27a5`: read `0x0182C000`; model `GITS_TRKCTLR`
- `gic-9a1d9b29`: read `0x0191C000`, `0x20000`; model `GICR_MISCSTATUSR`, `GICR_WAKER`
- `gic-e923d913`: read `0x80000007`, `0x0191C000`, `EL3`, `ICC_IGRPEN0`; model `GICR_MISCSTATUSR`
- `gic-ad02901e`: read `0x01900014`, `0x20000`, `0x80000000`, `0x01806320`, `0x0180010C`, `0x0180020C`, `EL3`, `GICR_WAKER`; model `IRM = 1`
- `gic-51b44804`: read `0x1000`, `RM_IRQ_SET`, `GPIOMUX_INTRTR0`, `GICD_ICFGR`; model `GPIOMUX_INTRTR0`, `WKUP_GPIOMUX_INTRTR0`, `MAIN2MCU_PLS_INTRTR0`
- `gic-6bad930d`: read `0x00A00004`; model `GPIOMUX_INTRTR0`, `NAVSS0_INTR_0`
- `gic-92344bde`: read `GITS_TRKCTLR`, `GITS_TRANSLATER`, `GITS_TRKICR`; model -
- `gic-5d3f7c13`: read `0x0180FFE8`, `0x0180FFE0`, `0x0190FFE0`, `0x0182FFE0`, `0x0180FFF0`, `GICD_PIDR2`; model `PIDR0`, `PIDR1`, `PIDR2`, `PIDR4`, `CIDR0`
- `gic-3017f19a`: read `0x01800F00`, `0x00010001`, `0x01910200`, `EL2`, `GICR0`, `GICR_ISPENDR0`; model `GICD_SGIR`
- `gic-35f5fa73`: read `0x30802010`, `0x30802000`, `0x00840200`, `0x00840210`, `NAVSS0_UDMASS_INTA_0`; model `NAVSS0_UDMASS_INTA_0`, `GEVI_CNT`
