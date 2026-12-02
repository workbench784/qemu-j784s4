<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Generic IEEE 802.3 PHY

Not one maker's part: a PHY with only the registers IEEE 802.3 defines (clause 22, and clause 45 MMDs reached
through clause 22 registers 13 and 14). It stands in for board PHYs that have no model of their own. The guest
binds a generic driver to it (Linux's "Generic PHY" or "Generic Clause 45 PHY") because it does not know the PHY ID,
so only the standard registers matter.

## QEMU type

- `generic-phy`, embedded in a CPSW port like the DP83867. Properties: `variant`, `phy-id`, `pma-id`, `pcs-id`,
  `an-id` (MMD IDs default to `phy-id`), `speed` (Mb/s), `half-duplex`, `master`.
- Source: `hw/net/generic-phy-core.c` (register file), `hw/net/generic-phy.c` (QOM type),
  `include/hw/net/generic-phy.h`.

## Variants

| Variant | What it is |
|---|---|
| `base-t` | Clause 22 10/100/1000BASE-T; `speed` limits the abilities it offers. |
| `base-t1` | 100/1000BASE-T1 (IEEE 802.3bw/bp): PMA/PMD and PCS MMDs with the BASE-T1 control, master/slave role and link bits, BASE-T1 autonegotiation registers. Link forced, autonegotiation off at reset. |
| `c45-multigig` | A 2.5GBASE-T class PHY (IEEE 802.3bz) in clause 45, which also answers clause 22 as a 1000BASE-T PHY. |
| `none` | No PHY on MDIO (reads 0xffff): the port's link follows the NIC at the set speed and duplex, as a fixed link. |

## What is modelled

- Clause 22 registers, and MMDs through registers 13/14 with both post-increment modes.
- For `base-t1`, a clause 22 view with exactly one link mode (forced 1000 or 100 full duplex), so a clause 22
  driver finds one mode to validate.
- The link follows the NIC (QEMU's `set_link`). EEE words read 0; vendor registers read 0 and are logged once as
  unimplemented.
- Clause 45 MDIO frames from the CPSW's MDIO controller reach the generic PHY's MMDs directly; the DP83867 and
  VSC8514 do not answer them.

## Not modelled

Next pages, EEE, loopback, cable tests, OAM, interrupts, 5G and 10G speeds.

## How a board adds it

Through the machine's `<cpsw>-port<n>-*` properties (`phy` = the variant). A `-readconfig` stanza:

```
[machine]
  type = "j784s4-evm"
  cpsw9g-port1-phy = "base-t1"
  cpsw9g-port1-phy-addr = "1"
  cpsw9g-port1-phy-id = "0x0abcd101"
  cpsw9g-port1-speed = "1000"
  cpsw9g-port1-master = "on"
  cpsw9g-port1-mode = "sgmii"
  cpsw9g-port2-phy = "c45-multigig"
  cpsw9g-port2-phy-addr = "2"
  cpsw9g-port2-mode = "usxgmii"
```

Pick a PHY ID no vendor driver claims, so the guest uses its generic driver. For `none`, set `speed` and `duplex`
and describe the port as a fixed link in the device tree. Linux with TI's CPSW driver brings a `c45-multigig` port
up at 1 Gb/s (the driver offers no 2.5G mode).

## Tests

- Unit test `tests/unit/test-generic-phy.c`: each variant, MMD post-increment.
- qtest `ti-k3-cpsw-test` (CPSW9G ports with `c45-multigig`, `base-t`, `none` and `base-t1` side by side with the
  VSC8514).

## See also

- The CPSW block: [../blocks/cpsw/model.md](../blocks/cpsw/model.md).
- Used by the example board [Kowalski](../boards/kowalski.md).
- Other PHYs: [dp83867.md](dp83867.md), [vsc8514.md](vsc8514.md).
