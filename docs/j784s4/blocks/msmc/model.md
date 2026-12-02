<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
# MSMC

The Multicore Shared Memory Controller joins the A72 clusters, the C7x cores and DMA masters to 8 MB of on-chip
SRAM and to the DDR controllers, with an L3 cache carved from the top of that SRAM, snoop filters for coherence and
a "null slave" that answers addresses nothing decodes. Beside it sits the NAVSS north bridge (NBSS), the path from
the DMA subsystem into the MSMC. TI's J784S4 TRM (SPRUJ52), section 8.1 (MSMC) and section 10.2.10 (north bridge).

## What the model does

- **Instances:** MSMC_CFGS0 at 0x6E000000 and MSMC2_CFGS0 at 0x6C800000 (64 KiB of each 16 MB configuration
  window; the rest of the window stays unmapped). The 8 MB SRAM at 0x70000000 is plain RAM.
- **Registers:** every register with TI's reset value and access; the registers are 64 bits wide and a 32-bit
  access acts on one half.
- **Cache size:** CACHE_CTRL.CACHE_SIZE n lays an error region over the top n MB of the SRAM (values 9-15 act as 8).
  Accesses there answer a decode error; the RAM underneath keeps its contents. A new size starts a transition:
  SZ_TRANSITION reads 1 and CACHE_SIZE keeps its old value for 10 us of guest time, further size writes are ignored,
  then the new value and the new SRAM window take effect together. Writing the size already held starts nothing.
- **Writeback-invalidate:** a 1 in WBINV_CTRL EMIF_SF_WBINV or SRAM_SF_WBINV sets WBINV_ACTIVE for 10 us per snoop
  filter (20 us for both). While it is set the triggers and CACHE_SIZE ignore writes. A reset inside a window ends
  it with nothing done.
- **Null slave:** the carved-out cache region, the rest of the 64 MB SRAM window past the 8 MB, and an A72's access
  to DRU0's configuration answer a decode error. The model sets SMIRSTAT.NULL_SLV, counts NULL_SLV_CNT (stopping
  at FFh) and, while the flag is clear, captures the address, byte count, Route ID, Priv ID, debug, secure and
  privilege bits of the access in NULL_SLV_STAT0/1. OPCODE and MEMTYPE read 0.
- **Error flags:** SMIRSTAT (set by SMIRWS, cleared by SMIRC), the enable SMIESTAT (SMIEWS, SMIEC) and
  SMESTAT = flag AND enable.
- **Stored only:** the starvation bounds SBNDCOH0-12, SBNDDRU, SBNDRESP, COHCTRL, MSMC2's PRIO_ARB_CTRL and
  AW_NC_OVERRIDE. They shape arbitration and coherence traffic, which the model does not have.
- **NBSS:** four 256-byte frames: NBSS_CFG_REGS0, NB0 and NB1 (THREADMAP read/write; NB1 keeps bit 2, which TI's
  U-Boot writes), and MSMC0_SLV_VIRTID (WINDOW_0-15 VIRTID stored; accesses are not tagged).
- **Compute cluster boot page** (COMPUTE_CLUSTERHP0_DMSC_BOOT, 64 KB at 0x45A00000): the common page and the pages
  of the A72 and C7x ports with TI's resets. PM_CONFIG's L2 flush and clear-monitor requests are acknowledged at
  once in PM_STATUS.

**Not modelled:** the L3 cache itself (allocation policies, RT/NRT_WAY_SELECT, the tag view; DBGTAGVIEW reads 0),
the scrub engine, firewall flushes and the other null-slave causes, and the error interrupt (no line is wired).
The DMSC does not set CACHE_SIZE from the board configuration's cache size; it only reports it to QUERY_MSMC. The
boot page's reset vectors and CP_CONFIG do not reach the A72 cores; PM_STATUS's WFI/WFE bits keep their reset.

## How to use and test it

- QOM types `ti-j7-msmc-cfg` (property `msmc2` selects the MSMC2 layout; `sram-base`, `sram-size`, `window-size`,
  `sram-groups`), `ti-j7-nbss` and `ti-j7-cc-boot`, wired by the J784S4 SoC.
- Sources: `hw/misc/ti-j7-msmc.c`, `hw/misc/ti-j7-nbss.c`, `hw/misc/ti-j7-cc-boot.c` and their headers in
  `include/hw/misc/`; wiring in `hw/arm/ti-j784s4.c`. The C7x's own MSMC1_CFGS0 lives in `hw/misc/ti-j784s4-c7x.c`
  and completes its windows at once.
- Under qtest the virtual clock stands still, so a busy window ends only after a `clock_step`.
- The test cases: [tests.md](tests.md). The register list: [registers.md](registers.md). Coverage and open
  readings: [status.md](status.md).

## Known limits and open readings

- The 10 us length of the busy windows is the model's choice; TI gives no duration. An ignored write is dropped,
  not done later.
- The SBNDCOH reset follows TI's register line (low byte 40h) where its field row says 3Fh.
- PRIV is encoded 01b for a privileged access; TI gives no encoding for PRIV, OPCODE or MEMTYPE.
- The full list of readings to make on a board is in [status.md](status.md).
