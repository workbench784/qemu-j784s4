<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# A72 compute cluster

The J784S4's application processors: two quad-core Arm Cortex-A72 subsystems (A72SS0 and A72SS1) inside the
compute cluster, which also holds the C7x DSPs, the GIC-500, the CLEC event controller, the MSMC with its SRAM and
the cluster's boot and power control. TI's J784S4 TRM (SPRUJ52), sections 6.1 (compute cluster) and 6.2 (A72SS);
the global timebase counter the A72 timers read is section 12.9.1.

## What the model does

**Cores.** Eight QEMU `cortex-a72` CPUs, core m of cluster n at MPIDR affinity n.m (TI's device tree cpu@0-3,
cpu@100-103). Both execution states at every exception level, Neon and the Armv8 crypto extensions, the GICv3
system-register CPU interface and a PMUv3 are QEMU's own. The ID registers report TI's cache geometry
(48 KB L1 instruction, 32 KB L1 data, 2 MB shared L2 per cluster), but no cache is modelled: every master sees one
memory, so coherency holds by construction.

**EL2 and KVM.** The cores start Linux at EL2; a KVM host kernel runs a nested Linux guest in nVHE mode on TI's
unchanged device tree. KVM cannot offer GICv2 guests (QEMU's GICv3 CPU interface keeps ICC_SRE_EL1.SRE set).

**Boot and power control** (COMPUTE_CLUSTERHP0_DMSC_BOOT, 0x45A00000, 64 KB): a common page and one page per MSMC
port (0 and 1 the A72 clusters, 4-7 the C7x cores), every register with TI's reset value, R/W fields stored.
RST_VEC_LO/HI of each A72 core is that core's boot vector, shared with the system firmware model's TISCI
SET_CONFIG, so the core's next start (PSC or TISCI) begins there. PM_STATUS reads 200Fh (L2 and all four cores in
WFI) while a cluster is off; the L2 flush and clear-monitor requests in PM_CONFIG are acknowledged at once.

**Cluster configuration.** The revision registers read the A72 clusters' revision; the PBIST controllers' program
registers take TI's resets behind their access gate; the per-core Priv-ID registers and their LOCKs are modelled.
The CLEC's ESM outputs (TRM Table 6-2) carry the cluster's ECC aggregator, PBIST and GIC gasket errors to ESM0.
The MSMC configuration and SRAM are described with the [MSMC](../msmc/model.md) block.

**GTC** (GTC0, four 4 KB frames at 0x00A80000, 0x00A90000, 0x00AA0000, 0x00AB0000): off at power-on (CNTCR 0,
CNTFID0 0), a 64-bit count while EN is set, loadable while disabled, CNTCVS a read-only view, no memory-mapped
timers (CNTTIDR 0). Its count is the A72s' CNTPCT, so the generic timers (PPIs 13, 14, 11, 10 for secure physical,
non-secure physical, virtual and hypervisor) follow it. CTRL_MMR0 GTC_CLKSEL (0x00108030, write-protected by
partition 2's lock) picks the source; the default is MAIN_PLL3 HSDIV1 at 250 MHz. The push event (PUSHEVT
EXPBIT_SEL) drives TIMESYNC_INTRTR0 input 1 (see [timesync](../timesync/model.md)).

**Watchdogs.** Each A72 core's RTI sits in that core's power domain: an RTI held on keeps its core's LPSC enabled.

## How to use and test it

- Machine `j784s4-evm` (`-M j784s4-evm`); the SoC is `hw/arm/ti-j784s4.c`, the board `hw/arm/j784s4-evm.c`.
- Boot and power control: `hw/misc/ti-j7-cc-boot.c`; Priv-IDs: `hw/misc/ti-j7-cc-privid.c`; cluster
  configuration: `hw/misc/ti-k3-cc-cfg.c`; GTC: `hw/misc/ti-k3-gtc.c` with a counter hook in `target/arm`.
- The qtests and what each shows: [tests.md](tests.md); every register with its state:
  [registers.md](registers.md); coverage and open readings: [status.md](status.md).

## Known limits

- No caches, TLB structure, pipeline timing or core clock rate: the A72 PLL changes nothing in TCG.
- Debug and trace (CoreSight, ETM, the debug ROM, CTI, CPTracer) are out of scope beyond their overall controls.
- The PBISTs run no memory test and repair nothing; the MSMC cache tag view reads 0 and there is no scrub engine.
- A GTC push-event bit that would hold each level for under 1 us of virtual time is not driven.
- The L2 way count and the PM handshake timings are our readings; [status.md](status.md) lists what real
  hardware should confirm.
