<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# CPSW Ethernet switches

The Common Platform Ethernet Switch (CPSW) is TI's gigabit Ethernet switch: a host port (port 0) that moves packets
to and from memory over the packet DMA (PSI-L), one or more MAC ports, an Address Lookup Engine (ALE) that learns,
forwards, filters and polices, statistics, a time-sync module (CPTS) and an MDIO controller for the PHYs. The
J784S4 has two two-port switches (CPSW2G) and one nine-port switch (CPSW9G). TI's J784S4 TRM (SPRUJ52), sections
12.2.1 (MCU_CPSW0, CPSW2G) and 12.2.2 (CPSW0, CPSW9G).

## What the model does

- **Instances:** MCU_CPSW0 at 0x46000000 on the MCU packet DMA (GIC SPIs 856-858), main CPSW1 at 0x0C200000 on
  the main packet DMA (SPIs 19-21), each with one MAC port; CPSW9G (CPSW0) at 0x0C000000 with eight MAC ports.
  One type serves all three; the port count and IDs are properties.
- **Registers:** the resets of TI's register tables, kept registers with TI's write masks, reserved bits read 0.
- **Data path:** frames from QEMU network backends enter a port, pass the RX_MAXLEN check, the ALE and the
  priority maps, and leave through another port or the host port as PSI-L packets with TI's descriptor fields
  (source tag, packet type, flow). Host transmit follows the directed or ALE-looked-up path. Teardown is answered
  at once.
- **ALE:** lookup, learning and ageing (by a virtual-clock timer), port states, VLAN membership and egress
  tagging, secure and blocked addresses, supervisory entries, MAC-only ports (including MACONLY_CAF), the
  classifiers and policers, broadcast and multicast rate limits, and per-priority maximum lengths.
- **Ports:** priorities from VLAN/priority tags or DSCP through the RX, header and TX priority maps; per-priority
  transmit statistics and drops; transmit and receive flow control (pause frames and PFC); EEE; IET and EST;
  SOFT_IDLE holds frames between the FIFOs until cleared.
- **Statistics:** counted on ports with STAT_PORT_EN, write-to-decrement, STAT_PEND while a counter is at or above
  0x80000000.
- **MDIO:** user access completes at once with ACK; ALIVE and LINK only for addresses POLL_EN selects; the link
  interrupt and its mask.
- **PHYs:** a TI DP83867 per port by default; the VSC8514 quad PHY on CPSW9G ports 5-8; generic clause 22 or
  clause 45 PHYs, or none, by the `phy-types` property and its per-port ID, speed and duplex arrays.
- **SerDes ports:** per-port interface mode (rgmii, rmii; on CPSW9G also sgmii, qsgmii, usxgmii). In a SerDes
  mode CPSGMII STATUS LINK and LOCK need the SerDes lane's lock as well as the PHY's link; MR_LP_ADV_ABILITY shows
  the PHY's SGMII word after auto-negotiation.
- **CPTS:** a child device with its own registers, time stamps and events.
- **Migration:** all state, including the ALE age timer, is saved.

**Not modelled:** FIFO fill levels (frames are delivered whole, so receive flow control triggers only on a full
host port and there are no FIFO overruns), MAC loopback, and the header ECC beyond its registers.

`part=tda4vp88` keeps all eight CPSW9G MAC ports: TI's data sheet limits how many a design may use, not which.

## How to use and test it

- QOM types `ti-k3-cpsw`, `ti-dp83867`, `vsc8514`; properties include `num-ports`, `ale-entries`,
  `ale-clock-hz` (default 200 MHz), `phy-types`, `phy-addrs`, `port-modes`, `iet-partner`.
- Machine options: `-nic` follows the device tree aliases (the first is MCU_CPSW0's port, the second CPSW1's);
  `<cpsw>-port<n>-mode` sets a port's interface mode.
- Sources: `hw/net/ti-k3-cpsw.c` (switch, ports, MDIO, statistics, PSI-L), `hw/net/ti-k3-cpsw-ale.c` (the ALE),
  `hw/timer/ti-k3-cpts.c`, `hw/net/ti-dp83867.c`, `hw/net/vsc8514.c`, `hw/net/generic-phy.c`; headers in
  `include/hw/net/`.
- The test cases: [tests.md](tests.md). The register list: [registers.md](registers.md). Coverage and open
  readings: [status.md](status.md).

## Known limits and open readings

- MDIO and SerDes link behaviour follow TI's field names where the TRM gives no sequence; LINK reads 0 until the
  SerDes lane locks.
- The ALE's default clock (200 MHz) for ageing is the model's choice.
- Where the CPSW9G register table and TI's text disagree on resets, the table is followed.
- The full list of readings to make on a board is in [status.md](status.md).
