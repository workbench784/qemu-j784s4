<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Debug and trace

The debug and trace blocks let a debugger reach every core and record what the software does: the Debug
Subsystem (DEBUGSS) with its debug access port and access ports, CoreSight cross-trigger interfaces (CTI), trace
funnels and the trace port, the System Trace Macrocell (STM) for software messages, and the compute cluster's
debug wrapper with its counter/timer sets. TI's J784S4 TRM (SPRUJ52), section 13 (SoC level debug 13.3, STM
13.3.5, Power-AP 13.3.7, compute cluster debug 13.4).

## What the model does

- **DEBUGSS_WRAP0** at 0x4C00000000 and 0x4C20000000 (second copies at 0x4C40000000 and 0x4C60000000): the ROM
  tables, access ports, CTI, DRM, trace port and funnel as register blocks with TI's resets. The trace port, funnel
  and CTI answer the CoreSight claim tag and the CTI application channels; LAR/LSR show no software lock, as TI's
  resets give. Power-AP: SYS_PRECREG DBGCON takes a write only with its write enable set; the reset-occurred and
  power-loss sticky bits are write-1-to-clear.
- **Compute cluster debug wrapper** (ROM table at 0x4C30000000): the cluster and C71x ROM tables walk as a
  debugger walks them; the CTIs show lock, claim tag and application channels. Nine counter/timer sets (the
  cluster's and one per C71x, plus each C71x core's set) as full models. The ownership words (DBG_OWN, AET_OWN,
  TRC_OWN, AGGREGATOR_OWN) follow the claim protocol TI's debug tools use: free, debugger (a debug access) or
  application. A system reset frees every unit.
- **STM0**: registers at 0x4C3D200000, stimulus ports at 0x09000000 (16 MB, 64 masters). A write to an enabled
  port makes one STP packet (data, flag or trigger, with its marks and timestamp), counted, kept as text in the
  QOM properties `msg-count` and `last-msg` and traced (`ti_j784s4_stm_packet`). Trigger matches pulse the GPIO
  output `trigout` and can make the ATB trigger.
- Everything else in the debug address space reads TI's resets and stores R/W bits.

**Not modelled:** the access ports' bus transfers, the Power-AP's effects on power, reset and run control, trace
capture (TPIU, funnel and trace buffer: STM packets go nowhere else), JTAG-AP and SEC-AP mailboxes, CTI triggers
between cores (no cross-trigger matrix), the debug suspend lines, STM hardware event inputs and DMA request, and
the counter/timer sets' interrupt aggregation. No C71x events reach the counters.

## How to use and test it

- QOM types: `ti-k3-ctset2`, `ti-j784s4-dbg-own` and the STM device, all made by the `ti-j784s4` SoC.
  `-trace ti_j784s4_stm_packet` prints each STM packet.
- Sources in the QEMU tree: `hw/arm/ti-j784s4-stm.c`, `hw/arm/ti-j784s4-ccdebug.c`,
  `hw/arm/ti-j784s4-debugss-wrap.c.inc` (included by `hw/arm/ti-j784s4-unmodelled.c`), `hw/misc/ti-k3-ctset2.c`.
- Tests: [tests.md](tests.md) (`j784s4-coresight-test`, `j784s4-debugss-wrap-test`, `j784s4-ccdebug-test`,
  `j784s4-stm-test`). Registers: [registers.md](registers.md). Coverage: [status.md](status.md).

## Known limits and open readings

- TI's sheets give the trace port, funnel and CTI no component ID, so a CoreSight scan by ID does not find them;
  the model lists them instead. ROM table entries read PRESENT = 0 as TI's resets give.
- The ownership word encoding comes from TI's debug tools, not the TRM; marked for a hardware check.
- No trace leaves the model: a tool that reads a trace buffer sees nothing.
- The open readings, if any, are in [status.md](status.md).
