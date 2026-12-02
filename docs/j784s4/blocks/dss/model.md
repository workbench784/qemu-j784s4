<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Display subsystem (DSS)

The display subsystem fetches frames from memory, blends them in overlays and sends them out on video ports to
panels or bridges: a MIPI DSI transmitter with its D-PHY, and an embedded DisplayPort (eDP) transmitter. TI's
J784S4 TRM (SPRUJ52), section 12.6 (DISPC 12.6.3, DSI 12.6.4, eDP 12.6.5) and section 12.8 (DPHY_TX).

## What the model does

Register level and frame timing; no pixels leave the model.

- **DISPC, DSS0 at 0x04A00000.** Every register with TI's reset and field access. SYSCONFIG soft and warm reset.
  An enabled video port sends frames on a virtual-clock timer, each frame as long as its programmed timing
  (active plus sync and porches, odd fields in interlaced mode); each frame end raises VSYNC, a disable ends with
  FRAMEDONE, and the GO bits (port and pipes) clear at the next frame end with VPSYNC. The programmed line event,
  VIDENDWINDOW, thread size and buffer size status follow the same frame ends.
- **Interrupts.** Every event sets its per-host status; each host has its RAW/enabled status, its functional line
  and its safety line, routed to the GIC and to the R5F VIMs as TI's interrupt tables list them.
- **Safety checks of the video ports.** The eight check regions per port compute the MISR signature of the
  frame's pixels and raise their event in data check or freeze frame mode, for frames that are the overlay's
  background colour alone (the only frames whose pixels the model knows).
- **DSI TX, DSS_DSI0/1 at 0x04800000 / 0x04900000** (wrappers 0x04710000 / 0x04720000) and **DPHY_TX0/1 at
  0x04480000 / 0x04481000.** Every register with TI's reset and access. The D-PHY PLL locks and the lanes become
  ready at once when the driver's power-on sequence is done; the DSI's lock and lane-ready status follow the linked
  D-PHY. Status flags on rising or falling edges with the FUNC interrupt; direct write and trigger commands
  complete as soon as data lane 1 is ready. The ASF error registers drive the ESM inputs. The D-PHY module resets
  (PSC LPSC 57 / 117) return it to reset.
- **eDP TX, DSS_EDP0 at 0x0A000000** (Cadence MHDP8546). Every register of the APB space; the embedded
  microcontroller is a stand-in for its firmware: released after its IRAM was written it boots, counts KEEP_ALIVE
  and answers the mailbox messages TI's driver sends (firmware state, register read and write, hot-plug state and
  events, AUX requests answered as failed: no sink). Interrupt GIC SPI 614.
- **eDP wrapper** (INTG_CFG_VP 0x04F40000, secure APB 0x04F48000, ASF and DSC banks from 0x0A030A40): the
  register blocks around the MHDP with their interrupt lines (SPI 615-617 and the ASF outputs); test registers set
  the ASF and DSC status bits.

**Not modelled:** pixels and DMA (no underflow, sync-lost or FBDC events), the write-back pipeline, overlay
cascade, the secure bits and secure interrupt lines; no DSI packet or panel (reads, TE and BTA never answered,
video and command modes, DSC, ULPS); no DP sink, so no hot plug, AUX, link training or video; no HDCP; no DSC
encoding; no real fault source behind the ASF registers. The DSI LPSCs are not wired.

## How to use and test it

- QOM types: `ti-k3-dss` (child `dss0`), `ti-j784s4-dsi`, `ti-j784s4-dphy-tx`, `cdns-mhdp8546`, `ti-j784s4-edp`;
  all made by the `ti-j784s4` SoC, no options needed.
- Sources in the QEMU tree: `hw/display/ti-k3-dss.c`, `hw/display/ti-j784s4-dsi.c`,
  `hw/display/cdns-mhdp8546.c`, `hw/display/ti-j784s4-edp.c`, each with its generated `*-regs.c.inc` register table;
  wiring in `hw/arm/ti-j784s4.c`.
- Tests: [tests.md](tests.md) (`j784s4-dss-test`, `j784s4-dsi-test`, `j784s4-mhdp-test`, `j784s4-edp-test`).
  Registers: [registers.md](registers.md). Coverage and readings: [status.md](status.md).
- TI's Linux display drivers (tidss, cdns-dsi, cdns-mhdp8546) probe and suspend/resume on the model; nothing is
  shown on a screen.

## Known limits and open readings

- Frame timing is exact to the programmed timing but carries no pixels; a guest waiting for vsync or frame done
  works, one checking image content does not.
- The MHDP firmware is not TI's: its tick rate, mailbox depths and replies with no sink are the model's choices,
  each marked for a hardware check in the source.
- DSI D-PHY lock and lane timing are instant; whether the chip has the second DSI and D-PHY that TI's register
  workbook lists is one of the readings to make on hardware.
- The list of readings still open is in [status.md](status.md).
