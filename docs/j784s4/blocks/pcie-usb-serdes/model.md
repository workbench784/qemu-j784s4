<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# PCIe, USB and SERDES

The J784S4's high-speed serial interfaces: four PCIe controllers (PCIE0-3), the USB0 dual-role controller and the
10G SERDES lanes they (and Ethernet and DisplayPort) share. The SERDES is a Cadence Torrent PHY behind TI's WIZ
wrapper; lane functions are picked in CTRL_MMR0. TI's J784S4 TRM (SPRUJ52), sections 12.2.3 (PCIe), 12.2.4 (USB)
and 12.2.5 (SERDES).

## What the model does

### SERDES (`ti-j7-serdes10g`)
- Instances: SERDES0 0x05060000, SERDES1 0x05070000, SERDES2 0x05020000, SERDES4 0x05050000 (64 KiB each).
  SERDES4 also maps the DisplayPort PHY window at 0x0A030A00.
- Every WIZ and Torrent register with its reset value and access; Torrent's 16-bit registers sit at a 2-byte
  stride, a 32-bit access covers two.
- POR_EN holds the PHY in reset (reads 0, writes ignored); PHY_RESET_N and the isolation controls release it.
  PLL0 always, PLL1 when PHY_PLL_CFG enables it; lock and ready come at once on release.
- Lanes run on WIZ LANECTLn P_ENABLE or P_FORCE_ENABLE; LANESTSn shows the CTRL_MMR0 lane selection and MASTER for
  a link's base lane. Lane swap (SERDES_TYPEC) exchanges the peripheral side of a lane pair.
- Write protection of SERDES_RST's clock selects while PHY_RESET_N is 1; the state change monitor
  (PHY_STATE_CHG_TIMEOUT) and the PHY_INTERRUPT_STS events raise the WIZ PHY_PWR_TIMEOUT interrupt to ESM0.
- Reference clock detection and PMA receiver detect timed in virtual time (`ext-refclk-hz`, default 100 MHz, 0 =
  no clock). Near-end loopback data path in PHY macro and PMA isolation, gated by lane power state.
- A lane selected as an Ethernet Q/SGMII lane drives that CPSW9G port's SGMII lock while the lane runs and a PLL
  is locked. The PSC0 LPSC_SERDES module reset resets the whole SERDES.
- Not modelled (stored only): PLL rates and dividers, spread spectrum, calibration, equalisation, BIST, line coding
  and any data path outside the isolation loopback.

### PCIe (`ti-j7-pcie`)
- Per instance n: INTD_CFG 0x02900000 + 0x10000 n, USER_CFG 0x02907000 + 0x10000 n, controller window
  0x0D000000 + 0x800000 n.
- Link training with no device present: the LTSSM cycles Detect.Quiet / Detect.Active and the link stays down, as
  TI's Linux expects for an empty slot.
- SERDES gate: controller accesses before a SERDES lane selecting that PCIe instance has a locked PLL end in a bus
  error (`-global ti-j7-pcie.serdes-gate=off` lifts it).
- CP_INTD interrupt aggregation (enable set/clear, status latches, pulse outputs) to GIC INTIDs 344 + 12 n + 0..10
  and 666 + n; the LINK_CAP width and speed follow CTRL_MMR0 PCIEn_CTRL straps.
- Not modelled: a link partner and link up, a PCI bus behind the outbound ATU, config TLPs, MSI, INTx, endpoint
  mode, hot reset, power states, PTM.

### USB0 (`ti-k3-usbss` plus QEMU's `sysbus-xhci`)
- Host role only. The xHC at 0x06010000 is QEMU's xHCI with TI's layout (CAPLENGTH 80h, 64 slots, 8 interrupters,
  two root ports: port 1 USB2, port 2 USB3); `-device usb-kbd,port=1` and the like attach.
- The wrapper (USBSS_CMN), OTG block (OTGCMD, OTGSTS, OTGSTATE), ASF and RAM ECC injection registers behave as a
  driver waits on: host mode via HOST_BUS_REQ sets XHC_READY and clears the xHC's CNR.
- Interrupts: interrupters to GIC SPI 96-103, OTG to SPI 120, ASF fatal/non-fatal to ESM0 125/124. MAIN PSC0
  LPSC 20's module reset and PWRUP_RST_N reset the controller and the xHC.
- Not modelled: the device controller (0x06020000), the USB2 PHY, USB2 LPM, OTG protocols (SRP, HNP, ADP); a few
  xHC capability values are QEMU's, not TI's.

## How to use and test it

- Sources in the QEMU tree: `hw/misc/ti-j7-serdes10g.c`, `hw/pci-host/ti-j7-pcie.c`, `hw/misc/ti-k3-usbss.c`,
  `hw/usb/hcd-xhci-sysbus.c`; wiring in `hw/arm/ti-j784s4.c`.
- Properties: `ti-j7-serdes10g.ext-refclk-hz`, `ti-j7-pcie.serdes-gate`.
- qtests: `ti-j7-serdes10g-test`, `ti-j7-pcie-test`, `j784s4-usb-test`; the list is in [tests.md](tests.md).
- Registers and their state: [registers.md](registers.md). Coverage and open readings: [status.md](status.md).

## Known limits and open readings

- No PCIe endpoint ever trains; no serial data leaves a SERDES lane.
- Readings waiting for hardware: PLL lock and ready timing, the APB clock behind the state change timeout, which
  lane reports MASTER, lane swap semantics, LPSC reset reach, the PCIe CP_INTD pulse rule and the LTSSM detect
  times, the USB OTG handshake timing. The full list is in [status.md](status.md).
