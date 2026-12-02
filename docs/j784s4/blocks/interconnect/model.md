<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# Interconnect

The J784S4's system interconnect: the CBASS switches that connect initiators to targets, with their QoS maps, the
initiator-side security controls (ISC) that attach a Priv-ID and security attributes to every transaction, the
firewalls in front of the targets, the null-error loggers for addresses no target answers, and the timeout
gaskets. TI's J784S4 TRM (SPRUJ52), sections 3.1 and 3.2 (3.2.1 QoS, 3.2.3 ISC, 3.2.4 firewalls, 3.2.5 null
error reporting, 3.2.6 connections, 3.2.7 timeout gaskets).

## What the model does

**Address map and holes:** every TRM region is mapped; an address with no target goes to a catch-all that logs
it (`hole: ...` under `-d guest_errors`) and, by the SoC's `hole-policy` (alias
`unmodelled-policy`), answers or faults. A hole access is
charged to the CBASS that would see it.

**Null-error loggers** (`ti-k3-cbass-err`): MAIN_CBASS0_ERR (0x00B00000), MCU_CBASS0_ERR and WKUP_CBASS0_ERR. A
hole access is captured once (HEADER0/1, DATA0-3: address, Route ID, read/write, privilege, secure, Priv-ID,
cacheable, byte count) and raises the CBASS's error interrupt (GIC SPI 759 MAIN, 888 MCU, 920 WKUP; the R5F VIMs
and MAIN2MCU router too). Further errors are not captured until software clears ENABLED_STAT. DMA masters (UDMA,
SDHCI) report their Route IDs. Property `null-err` (default on) turns capture off.

**QoS** (`ti-k3-cbass-qos`): all 12 `_QOS` blocks (820 registers) with their resets and R/W fields; ORDERID and
EPRIORITY are stored and read back. They have no effect, as QEMU has no bus timing, except the VPAC LDC read
master's and the R5F cores' maps, whose order IDs are carried on those reads.

**ISC** (`ti-k3-cbass-isc`): 74 endpoints (MCU_CBASS0, CBASS_AC_NONSAFE0, CBASS_DATADEBUG0, CBASS_HC2_0,
CBASS_IPPHY_SAFE0, CBASS_RC0, the pulsar CBASSes and the VPAC SL2 masters), 400 regions. Each endpoint's PRIV_ID
resets to its initiator's default Priv-ID. Address regions (4 KiB), the default region, PASS/SEC/NONSEC/
PRIV/NOPRIV and LOCK rewrite what the firewalls and loggers see for masters that have a Route ID (MMCSD, R5F
cores, the AC_NONSAFE masters). A special Priv-ID (C0h-C7h) in a region is stored and logged.

**Firewalls:** every region and channelized firewall of TI's appendix, with CONTROL, PERMISSION and START/END
registers and the `_GLB` exception loggers. Accesses are checked against the regions (foreground/background,
Priv-ID slots, secure/non-secure, read/write, cacheable); a refused access is dropped, answered with a bus
error, logged with the firewall ID and violation code, and notified to the DMSC. The configuration space
(firewalls and ISC) is reachable by the security firmware only; QoS and the loggers are open to all, as TI's
system firmware leaves them. The A72 master-side firewalls check A72 accesses. TISCI firewall services are on
the [dmsc-security](../dmsc-security/model.md) page.

**Timeout gaskets** (`ti-k3-stog`): 13 target gaskets (STOG) and 3 source safety gaskets with their 18 registers
each. Enabled and timed out (or put in flush mode), a gasket answers its target window's accesses with a bus
error, counts and logs the event and raises its ESM event (ESM0 400-410, MCU_ESM0). The initiator gaskets' MTOG
controls in CTRL_MMR0 and MCU_CTRL_MMR0 read idle and can force a timeout event. All are off from reset.

**Connections:** one connectivity-matrix gap is modelled: an A72 access to the central DRU configuration is an
addressing error.

## Not modelled

- Bus timing, parallel paths, arbitration and ordering: QEMU completes each access before the next, so QoS
  settings and ordering rules have nothing to act on.
- ISC channel-mode regions (no modelled master carries a channel number); the C7x and DRU master-side
  firewalls.
- MTOG flush of pending transactions and snoop-only gaskets (nothing is ever pending).
- A firewall with every region disabled blocks nothing (TI's software leaves firewalls in that state).

## Source and tests

QEMU tree: `hw/misc/ti-k3-cbass-err.c`, `hw/misc/ti-k3-cbass-qos.c`, `hw/misc/ti-k3-cbass-isc.c`,
`hw/misc/ti-k3-stog.c`, `hw/arm/ti-j784s4-fwl.c`, `hw/arm/ti-j784s4-unmodelled.c` (holes and the choice of
CBASS), `hw/arm/ti-j784s4-cbass-targets.c.inc`, and the instances in `hw/arm/ti-j784s4.c`. The register tables
are generated from TI's register workbook and appendix.

- [tests.md](tests.md): the qtests (null errors, QoS, ISC, firewalls, timeout gaskets).
- [registers.md](registers.md): every register and its model status.
- [status.md](status.md): coverage and the open real-hardware readings.

## Known limits and open readings

The TRM gives each CBASS's connections but not its own address map, so which CBASS logs a hole is a reading
(neighbouring regions and the sub-CBASS target lists decide). Other readings: capture only while the raw
status is clear and the log kept after a clear; the A72s' Route ID 0 and Priv-ID 1; the STOGs' reset as
disabled where the TRM text says enabled; lowest-matching ISC region first. Each is listed with the registers
to read in [status.md](status.md).
