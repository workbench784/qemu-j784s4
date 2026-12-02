<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# DDR subsystem (DDRSS)

The DDR subsystems connect the SoC to LPDDR4 memory: each has a memory controller, a PHY independent (PI)
training engine, the PHY, and the bridge from the MSMC side to the controller (with inline ECC and its error
reporting). The J784S4 has four (DDRSS0-3). TI's J784S4 TRM (SPRUJ52), section 8.2 (8.2.3 DDRSS), memory map in
Table 2-1.

## What the model does

The SDRAM is the machine's RAM; the DDRSS model is the controller's register and status view around it, so TI's
boot firmware initialises the DDR and finds it trained.

- **Instances:** controller i at 0x02990000 + 0x20000 i (CTL, PI at +0x2000, PHY at +0x4000), its subsystem
  registers at 0x02980000 + 0x20000 i, ECC aggregators from 0x4D200B0000; the shared frequency handshake window at
  0x00114000 (Proxy1 copy 0x00116000), with the control module's lock and claim rules.
- **Registers:** every register of TI's register workbook with its reset and access.
- **Init and training:** START runs the frequency handshakes (`fhs-cnt`, default 5), then PI init done, DLL
  lock, controller init done; the PHY observation words TI's U-Boot checks read "no error". Software leveling
  requests complete with LEVELING_DONE. Frequency set and chip-select copies of the PHY registers follow the
  selected index.
- **Low power, mode registers, BIST:** low-power entry and exit states, mode register writes and reads (with
  data from the memory), BIST pass for the enabled checks, including the retention test modes.
- **Interrupts:** the controller status with its masks and acknowledges, the bridge's error interrupt
  (raw/status/enable/EOI), ECC counters and address logs; per controller the CONTROLLER, V2A error, PHY global
  error and frequency-change request outputs to the GIC (DDR0 SPI 248-251, DDR1 252-255, DDR2 276-279, DDR3
  566-569), the MAIN R5F VIMs and ESM0.
- **The bridge in the SDRAM path:** accesses beyond the configured SDRAM size give an address error and a bus
  error, with the address logged; performance counters count CPU accesses once software uses them; inline ECC
  ranges and corrupted quanta are checked. Memory nobody watches stays plain RAM, at full speed.
- **ECC aggregators** with the interconnect ECC endpoints TI lists, their inject and status registers.
- **part=** sets the number of controllers: four on J784S4, two on J742S2, three on TDA4VP88/TDA4AP88; the other
  windows stay unmodelled.

**Not modelled:** real DRAM timing and training (results always pass), refresh, the PHY's analog side, DRAM
errors other than those software injects or the ECC checks make, and memory content changes from low power or
retention modes.

## How to use and test it

- QOM type `ti-j7-ddrss` (child `ddrss` of the SoC; properties `num-inst`, `fhs-cnt`).
- Sources in the QEMU tree: `hw/misc/ti-j7-ddrss.c` with its generated tables `ti-j7-ddrss-regs.c.inc`,
  `ti-j7-ddrss-freq.c.inc`, `ti-j7-ddrss-ecc-ep.c.inc`; wiring in `hw/arm/ti-j784s4.c`.
- Tests: [tests.md](tests.md) (init, training, mode registers, BIST, DFS, bridge, requests, register capture,
  and an independent test from TI's documents alone). Registers: [registers.md](registers.md).
  Coverage: [status.md](status.md).

## Known limits and open readings

- Every training and calibration result is a pass at once; a guest relying on measured delays sees fixed values.
- Low-power state codes and mode register values the TRM leaves open are the model's choices, marked for a
  hardware check in the source.
- Open readings, if any: [status.md](status.md).
