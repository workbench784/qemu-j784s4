/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * TI J7 (J721S2 / J784S4) LPDDR4 DDRSS controllers
 *
 * The J784S4 has four DDR subsystems, "ti,j721s2-ddrss" in TI's U-Boot
 * device tree (k3-j784s4-j742s2-ddr.dtsi, TI U-Boot 11.02.18): controller
 * i has its Cadence DENALI CTL registers at cfg 0x02990000 + 0x20000 * i,
 * PI at cfg + 0x2000 and PHY at cfg + 0x4000 (TRM SPRUJ52E Table 2-1:
 * CTLCFG 32 KB), its V2A bridge and inline ECC registers at ss_cfg
 * 0x02980000 + 0x20000 * i (SSCFG 512 B), and three ECC aggregators (CTL,
 * VBUS, CFG, 1 KB each) at 0x4d200b0000 + 0xc00 * i; all four share the
 * frequency handshake registers of ctrl_mmr_lp4 at 0x00114000 (a part of
 * CTRL_MMR0): CHNG_DDR4_FSP_REQ/ACK at 0x10 * i, FSP_CLKCHNG_REQ at
 * 0x80 + 0x10 * i, FSP_CLKCHNG_ACK at 0xc0 + 0x10 * i.
 *
 * Registers: every register of TI's register sheet 79 (DDRSS0, the same
 * for DDRSS0-3) with its reset and access (ti-j7-ddrss-regs.c.inc,
 * generated): R/W stored, R/W1TS sets,
 * R/W1TC clears, W triggers and isn't stored (reads 0), R holds the
 * reset or the model's status. CTL/PI/PHY words the public sheet leaves
 * out (TI's U-Boot writes all 459 CTL, 300 PI and 1423 PHY words) are
 * plain storage; unlisted ss_cfg and ECC aggregator words are reserved.
 *
 * Behaviour (sheet 79 field texts; TI U-Boot drivers/ram/k3-ddrss/
 * k3-ddrss.c, lpddr4.c, lpddr4_j721e.c, j721e/lpddr4_j721e_if.h for the
 * INT_STATUS bit numbers):
 * - START (CTL_0 bit 0, 0 to 1) starts the controller's init: for LPDDR4
 *   (DRAM_CLASS 0xb) it raises "fhs-cnt" (one rank in PI_CS_MAP: 3,
 *   ddrss_fhs_total()) frequency change requests one
 *   after the other (FSP_CLKCHNG_REQ bit 7 with the set in 1:0; ACK = 1
 *   drops it, ACK = 0 completes it), then PI_INT_STATUS bit 0 (PI init
 *   done), INT_STATUS_0 bit 9 (MC_INIT_DONE) and MEM_RST_VALID; any other
 *   class finishes at once. Training always succeeds.
 * - INT_ACK_0/1 and PI_INT_ACK clear status bits; INT_MASK_0/1 mask the
 *   CONTROLLER interrupt (status & ~mask, GIC SPI 248/252/276/566).
 * - LP_CMD (CTL_132 30:24): exit (bit 0) or entry (bit 1, state 4:2,
 *   clock gating 6:5) completes at once: LP_STATE_CS0/CS1 valid (bit 6)
 *   with the state, INT_STATUS_0 bit 10 LP_DONE.
 * - BIST_GO (CTL_194 bit 0): INT_STATUS_0 bit 11 BIST_DONE and
 *   BIST_RESULT pass for the enabled data/address checks; in the
 *   retention test modes (BIST_TEST_MODE 2, 3) after BIST_RET_STATE_EXIT
 *   ends the wait BIST_RET_STATE shows (ddrss_bist()).
 * - WRITE_MODEREG bit 25 / READ_MODEREG bit 24 (the field's trigger
 *   bits): MR_WRITE_DONE (INT_STATUS_1 bit 2) / MR_READ_DONE (bit 27) with
 *   PERIPHERAL_MRR_DATA_0 = chip and data; the trigger reads back 0.
 * - The memory's mode registers (TRM 8.2.3.6.10.1.1/2), with their two
 *   frequency set point copies: written at the end of the init from
 *   MR13_DATA and the MRx_DATA_Fn of DFIBUS_FREQ_INIT, by an FSP write
 *   (WRITE_MODEREG bit 26: MR13 with FSP_WR/OP_CURRENT, then the copy
 *   MRW_DFS_UPDATE_FRC), by a single write (bit 23, MRSINGLE_DATA) and
 *   by a hardware DFS (8.2.3.6.10.1.3, the copy changed to into the new
 *   set point); READ_MODEREG returns them (ddrss_dram_init(),
 *   ddrss_write_modereg(), ddrss_dram_dfs()). With PI_DRAM_INIT_EN (TI's
 *   EVM setting) the PI writes them instead, from its PI_MRx_DATA words,
 *   at power-up and at each of the init's frequency handshakes
 *   (TRM 8.2.3.8.1, ddrss_pi_dram_init()); FSP_OP/WR_CURRENT (CTL_192)
 *   then report the memory's set points.
 * - V2A interrupt (raw W1TS, status = raw & enable W1TC, enable set and
 *   clear): V2A_OTHER_ERR (OERR/AERR/TOERR) to the GIC, DRAM_ECC_CORR
 *   (ECC1BERR) and _UNCORR (ECC2BERR, ECCM1BERR) to ESM0. The EDC/ECC
 *   1-bit counters clear on a write of 0x1; ECC_1B/2B_ERR_ADR_LOG pop or
 *   clear (with their mask word) on a write of 0x1, other values do
 *   nothing.
 * - ECC aggregators: VECTOR's serial bus read completes at once; the
 *   EDC interconnect endpoints of TI's appendix sheet 9 behind it
 *   (ti-j7-ddrss-ecc-ep.c.inc, generated; CTL 6, VBUS 1,
 *   CFG 6, all bus checkers): ECC_CBASS_CTRL/ERR_CTRL1/2/ERR_STAT1/2,
 *   error injection (FORCE_SE/FORCE_DE on a checker group, FORCE_N_BIT,
 *   ERR_GRP/ERR_BIT captured; parity and redundant checkers give an
 *   uncorrected error), the saturating pending counts with their set and
 *   clear fields; pending status = the endpoints' counts or W1TS, enable
 *   set/clear pairs; AGGR_ENABLE/AGGR_STATUS (parity, serial bus
 *   timeout) set/clear; corrected (status_reg0 0x40 & 0x80) and
 *   uncorrected (0x140 & 0x180, or an enabled AGGR_STATUS count) levels
 *   to ESM0. No serial bus timeout or register parity error happens.
 * - V2A_LEAKY_THRESH/V2A_DRAIN_THRESH: a field written below its minimum
 *   becomes 0xFF / 0x3FF (sheet 79 68h/6Ch); the values have no effect.
 * - PI_153: PI_DLL_LOCK and PI_FREQ_NUMBER_STATUS after the init.
 * - The PHY observation words TI U-Boot's lpddr4_getdebuginitinfo()
 *   checks (PLL ready, IO calibration, CA training, RX calibration) read
 *   "no error" after the init, 0 from START until then
 *   (ddrss_train_obs_bits).
 * - Software leveling requests (CTL_328/339/359, PI_25/26/34/53/68):
 *   done at once, INT_STATUS_0 bit 25 LEVELING_DONE / PI_INT_STATUS bit
 *   14 LVL_DONE.
 * - PLL_FREQ_CHANGE_REQ (to the GIC) is high while FSP_CLKCHNG_REQ bit 7
 *   is. The processor initiated FSP change (TRM 8.2.3.5): CHNG_DDR4_FSP_REQ
 *   bit 8 gives CHNG_DDR4_FSP_ACK bit 7 at once with ERROR clear.
 * - At every frequency change (the init's handshakes, a processor
 *   initiated change): CURRENT_REG_COPY (CTL_153 1:0) and, with
 *   DFS_PHY_REG_WRITE_EN, the PHY register write of CTL_154-158
 *   (ddrss_freq_change()).
 * - DQS interval oscillator (TRM 8.2.3.6.10.5): with DQS_OSC_ENABLE,
 *   OSC_BASE_VALUE_x_CSy set at the end of the init and after a processor
 *   initiated change (INT_STATUS_0 bit 31); DQS_OSC_REQUEST compares
 *   (bit 30, or INT_STATUS_1 bit 1 out of variance) (ddrss_dqs_osc()); the
 *   periodic timer (DQS_OSC_NORM/HIGH_THRESHOLD, DQS_OSC_TIMEOUT in long
 *   counts, LONG_COUNT_MASK) compares too (ddrss_osc_timer_update()).
 *
 * - PHY fields of TRM Tables 8-17/8-18 have a copy per frequency set
 *   (and chip select), INT_STATUS_1 bit 12 is the OR of the other status
 *   bits, ECC_RID_VAL is one of 128 ECC cache lines: see the code.
 * - The MSMC2DDR bridge in the SDRAM path (address alias prevention,
 *   inline ECC checks, performance counters, AXI timeout) and which DDRSS
 *   serves an address: see "The MSMC2DDR bridge" below.
 * - DDRSSn_RST (the SoC wires the LPSCs' module reset to
 *   ti_j7_ddrss_reset_inst()): bridge, controller, PI, PHY and aggregator
 *   registers of that DDRSS back to reset.
 * - Test inputs (QOM, for what no register of TI's can cause):
 *   "test-axi-hang" (bit n: DDRSSn's AXI interface hangs), "test-opcode-
 *   err", "test-edc-err" (one bad VBUSM.C command, see the setters),
 *   "test-global-err" (bits 4 n + 0/1/2: DDRSSn's HS_PHY_GLOBAL_ERROR,
 *   CONTROLLER_GLOBAL_ERROR_FATAL, _NONFATAL lines), "test-dram-temp"
 *   (bits 4 n + 2:0: the refresh rate DDRSSn's memory gives in MR4, the
 *   temperature; 3 = 1x, normal, at power-up: see ddrss_tempchk()).
 *
 * Not found in TI's documents: the order of the requested frequency sets
 * (1, 2, 0, 1, 2 here); the LP_STATE codes after an entry (taken as the
 * command's state and gating bits); MR data (MR4 reads 0x03, normal
 * temperature, unless "test-dram-temp" changes it; the others 0); a
 * Route ID where the master carries none (logged as 0: a CPU access, a
 * qtest). Not modelled (-d unimp once per controller and kind):
 * training, timing, refresh, low power savings, BIST memory patterns
 * (memory isn't written), class of service and thresholds of the
 * bridge, performance counter selections other than write, read, RMW
 * read, MRR, MRW, auto refresh and ZQ long / short commands.
 *
 * Limits of the bridge model: the performance counters count from the
 * first time software reads one or writes PERF_CNT_SEL (counting every
 * SDRAM access of a running guest from reset would cost the RAM fast
 * path), one count per CPU access. Inline ECC stores no ECC bytes: an ECC
 * error exists only for a quantum written while its range was taken away
 * under ECC_EN (TI U-Boot's injection, at most 64 quanta tracked); memory
 * never written with ECC on reads without error (hardware gives errors
 * there: "pre-load the ECC protected region"); the system addresses do
 * not move when ECC_EN changes the 8/9 packing.
 *
 * TI's documents on the rest: TRM SPRUJ52E 8.2.3.6.5 "BIST Engine is not
 * supported" and 8.2.3.6.6 "The ECC Engine block of the DDR controller is
 * not supported" on this SoC, so the BIST registers (CTL_194-205,
 * 302-311) only give BIST_DONE and a pass, and no memory is filled. Byte
 * lane swapping (8.2.3.6.10.4) "is invisible to the user" but for MR
 * reads, which the model answers unswapped (the agent's reading: as if no
 * swap is wired).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/bitops.h"
#include "qemu/units.h"
#include "qemu/host-utils.h"
#include "qapi/visitor.h"
#include "qapi/qapi-builtin-type-infos.h"
#include "system/address-spaces.h"
#include "qapi/error.h"
#include "migration/vmstate.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/misc/ti-j7-ddrss.h"
#include "hw/misc/ti-k3-routeid.h"
#include "trace.h"

#define DDRSS_CTL_0             0x0000
#define DDRSS_CTL_0_START       (1u << 0)
#define DDRSS_CTL_0_CLASS(v)    (((v) >> 8) & 0xf)
#define DDRSS_CLASS_LPDDR4      0xb
#define DDRSS_CTL_132           0x0210      /* LP_CMD 30:24 (W) */
#define DDRSS_LP_CMD(v)         (((v) >> 24) & 0x7f)
#define DDRSS_CTL_141           0x0234      /* LP_STATE_CS1 14:8, CS0 6:0 */
#define DDRSS_LP_STATE_MASK     0x7f7fu
#define DDRSS_LP_STATE_VALID    0x40u
#define DDRSS_CTL_19            0x004c      /* NO_MRW_INIT 16 */
#define DDRSS_NO_MRW_INIT       (1u << 16)
#define DDRSS_CTL_20            0x0050      /* DFIBUS_FREQ_INIT 25:24 */
#define DDRSS_CTL_88            0x0160      /* PWRUP_SREFRESH_EXIT 0 */
#define DDRSS_PWRUP_SREFRESH_EXIT (1u << 0)
#define DDRSS_CTL_159           0x027c      /* WRITE_MODEREG 26:0 */
#define DDRSS_WRITE_MODEREG_GO  (1u << 25)
#define DDRSS_WRITE_MODEREG_FSP (1u << 26)
#define DDRSS_WRITE_MODEREG_ALL (1u << 24)
#define DDRSS_WRITE_MODEREG_ONE (1u << 23)  /* single MR, number 7:0 */
#define DDRSS_WRITE_MODEREG_SETS 0x7f0000u  /* MR groups, bits 22:16 */
#define DDRSS_CTL_164           0x0290      /* MRW_DFS_UPDATE_FRC 1:0 */
#define DDRSS_CTL_190           0x02f8      /* MR23_DATA 7:0 */
#define DDRSS_CTL_191           0x02fc      /* FSP_PHY_UPDATE_MRW 24 */
#define DDRSS_FSP_PHY_UPDATE_MRW (1u << 24)
#define DDRSS_CTL_192           0x0300      /* FSP_WR_ 24, _OP_CURRENT 16 */
#define DDRSS_FSP_WR_CURRENT    (1u << 24)
#define DDRSS_FSP_OP_CURRENT    (1u << 16)
#define DDRSS_CTL_160           0x0280      /* READ_MODEREG 24:8 */
#define DDRSS_READ_MODEREG_GO   (1u << 24)
#define DDRSS_CTL_161           0x0284      /* PERIPHERAL_MRR_DATA_0 */
#define DDRSS_CTL_194           0x0308
#define DDRSS_BIST_GO           (1u << 0)
#define DDRSS_BIST_RESULT_SHIFT 8
#define DDRSS_BIST_DATA_CHECK   (1u << 24)
#define DDRSS_CTL_195           0x030c
#define DDRSS_BIST_ADDR_CHECK   (1u << 0)
#define DDRSS_CTL_200           0x0320      /* BIST_TEST_MODE 2:0 */
#define DDRSS_BIST_TEST_MODE    0x7u
#define DDRSS_CTL_205           0x0334      /* BIST_RET_STATE 8 (R), */
#define DDRSS_BIST_RET_STATE    (1u << 8)   /* _RET_STATE_EXIT 0 (W) */
#define DDRSS_BIST_RET_EXIT     (1u << 0)
#define DDRSS_BIST_ERR_COUNT    0xfffu      /* CTL_206 11:0 (R) */
#define DDRSS_INT_STATUS_0      0x0494      /* DENALI_CTL_293 */
#define DDRSS_INT_STATUS_1      0x0498
#define DDRSS_INT_ACK_0         0x049c      /* DENALI_CTL_295 */
#define DDRSS_INT_ACK_1         0x04a0
#define DDRSS_INT_MASK_0        0x04a4
#define DDRSS_INT_MASK_1        0x04a8
#define DDRSS_CTL_385           0x0604
#define DDRSS_MEM_RST_VALID     (1u << 24)
/* HW-VERIFY(boot): the DDR controller's interrupt status bits are those of TI U-Boot's j721e/lpddr4_j721e_if.h: MC_INIT_DONE 9, LP_DONE 10, BIST_DONE 11, MR_READ_DONE 27 in INT_STATUS_0 (DENALI_CTL_293, cfg + 494h), MR_WRITE_DONE 34 (INT_STATUS_1 bit 2, cfg + 498h), and PI initialisation done is PI_INT_STATUS bit 0 (DENALI_PI_79, cfg + 213Ch); TI: sheet 79 gives INT_STATUS_0/1 as whole fields without the meaning of each bit (the numbers are the driver's); check: under JTAG in the R5 SPL, break in lpddr4_pollandackirq() before it acknowledges: 0x02990494 has bit 9 set and 0x0299213C bit 0 at the end of the init; bit 27 of 0x02990494 after a mode register read, bit 10 after an LP_CMD */
/* INT_STATUS bits (lpddr4_intr_ctlinterrupt, U-Boot lpddr4_j721e_if.h) */
#define DDRSS_MC_INIT_DONE      (1u << 9)
#define DDRSS_LP_DONE           (1u << 10)
#define DDRSS_BIST_DONE         (1u << 11)
#define DDRSS_MR_READ_DONE      (1u << 27)
#define DDRSS_MR_WRITE_DONE_1   (1u << (34 - 32))
#define DDRSS_PI_INT_STATUS     0x213c      /* DENALI_PI_79 */
#define DDRSS_PI_INT_ACK        0x2140      /* DENALI_PI_80 */
#define DDRSS_PI_INIT_DONE      (1u << 0)
#define DDRSS_PI_153            0x2264      /* DLL_LOCK 0, FREQ_NUMBER 12:8 */
#define DDRSS_PI_DLL_LOCK       (1u << 0)
#define DDRSS_PI_153_STATUS     0x1f01u     /* the two R fields */
#define DDRSS_PI_LVL_DONE       (1u << 14)  /* PI_INT_STATUS */
#define DDRSS_LEVELING_DONE     (1u << 25)  /* INT_STATUS_0 */
#define DDRSS_CTL_328           0x0520      /* WRLVL_REQ 24 (W) */
#define DDRSS_CTL_339           0x054c      /* RDLVL_GATE_REQ 24, _REQ 16 */
#define DDRSS_CTL_359           0x059c      /* CALVL_REQ 0 (W) */
#define DDRSS_PI_25             0x2064      /* PI_SEQUENTIAL_LVL_REQ 16 */
#define DDRSS_PI_26             0x2068      /* PI_WRLVL_REQ 24 */
#define DDRSS_PI_34             0x2088      /* PI_RDLVL_GATE_REQ 8, _REQ 0 */
#define DDRSS_PI_53             0x20d4      /* PI_CALVL_REQ 16 */
#define DDRSS_PI_68             0x2110      /* PI_WDQLVL_REQ 0 */
#define DDRSS_PHY(n)            (0x4000 + 4 * (n))
#define DDRSS_PHY_FREQ_SEL_CTRL DDRSS_PHY(1281) /* INDEX 17:16 */
#define DDRSS_PHY_FREQ_SEL_MULTICAST (1u << 8)
#define DDRSS_CTL_26            0x0068      /* DQS_OSC_ENABLE 16 */
#define DDRSS_DQS_OSC_ENABLE    (1u << 16)
#define DDRSS_CTL_28            0x0070      /* DQS_OSC_HIGH 31:24, NORM 23:16 */
#define DDRSS_CTL_29            0x0074      /* OSC_VARIANCE_LIMIT 31:16 */
#define DDRSS_DQS_OSC_TIMEOUT   0xffu       /* CTL_29 */
#define DDRSS_CTL_227           0x038c      /* LONG_COUNT_MASK 12:8 */
#define DDRSS_CTL_30            0x0078      /* DQS_OSC_REQUEST 0 (W) */
#define DDRSS_DQS_OSC_REQUEST   (1u << 0)
#define DDRSS_SW_DQS_COMPLETE   (1u << 30)  /* INT_STATUS_0 */
#define DDRSS_DQS_OSC_BV_UPDATED (1u << 31) /* INT_STATUS_0 */
#define DDRSS_DQS_OSC_VAR_OUT_1 (1u << (33 - 32))
#define DDRSS_CTL_153           0x0264      /* CURRENT_REG_COPY 1:0 (R) */
#define DDRSS_DFS_PHY_REG_WRITE_EN (1u << 8)
#define DDRSS_CURRENT_REG_COPY  0x3u
#define DDRSS_CTL_154           0x0268      /* DFS_PHY_REG_WRITE_ADDR */
#define DDRSS_CTL_155           0x026c      /* ..._DATA_F0, F1, F2 */
#define DDRSS_CTL_158           0x0278      /* ..._MASK 3:0 */
#define DDRSS_CTL_278           0x0458      /* REDUC 24, CS_MAP 17:16 */
#define DDRSS_CTL_124           0x01f0      /* MRR_TEMPCHK_NORM_THRESHOLD_F0 */
#define DDRSS_CTL_125           0x01f4      /* ..._NORM_THRESHOLD_F1 31:16 */
#define DDRSS_CTL_127           0x01fc      /* ..._NORM_THRESHOLD_F2 15:0 */
#define DDRSS_CTL_162           0x0288      /* AUTO_TEMPCHK_VAL_0 23:8 (R) */
#define DDRSS_CTL_163           0x028c      /* AUTO_TEMPCHK_VAL_1 15:0 (R) */
#define DDRSS_TEMP_CHANGE       (1u << 28)  /* INT_STATUS_0 */
#define DDRSS_REDUC             (1u << 24)
#define DDRSS_CTL_59            0x00ec      /* AREFRESH 0 (W) */
#define DDRSS_CTL_206           0x0338      /* ECC_ENABLE 17:16 */
#define DDRSS_CTL_221           0x0374      /* ECC_SCRUB_START 24 (W) */
#define DDRSS_ECC_SCRUB_DONE    (1u << 6)   /* INT_STATUS_0 */
#define DDRSS_CTL_264           0x0420      /* ZQ_REQ 19:16 (W) */
#define DDRSS_INHIBIT_DRAM_CMD  (3u << 8)   /* CTL_278 */
#define DDRSS_INHIBIT_DRAM_DONE_1 (1u << (35 - 32))
#define DDRSS_CTL_289           0x0484      /* CTRLUPD_REQ 16 (W) */
#define DDRSS_CTL_326           0x0518      /* SWLVL_START 24, _LOAD 16 */
#define DDRSS_SW_LEVELING_MODE  (7u << 8)
#define DDRSS_CTL_327           0x051c      /* SWLVL_OP_DONE 8, _EXIT 0 */
#define DDRSS_SWLVL_OP_DONE     (1u << 8)
#define DDRSS_PI_17             0x2044      /* PI_SWLVL_OP_DONE 16, LOAD 8 */
#define DDRSS_PI_SWLVL_OP_DONE  (1u << 16)
#define DDRSS_PI_DATA_RETENTION (1u << 0)
#define DDRSS_PI_20             0x2050      /* PI_SWLVL_EXIT 16, START 8 */
#define DDRSS_PI_24             0x2060
#define DDRSS_PI_94             0x2178      /* PI_BIST_GO 0, DATA_CHECK 24 */
#define DDRSS_PI_95             0x217c      /* PI_BIST_ADDR_CHECK 0 */
#define DDRSS_PI_BIST_DONE      (1u << 15)  /* PI_INT_STATUS */
#define DDRSS_PI_135            0x221c      /* PI_SREF_ENTRY_REQ 0 (W) */
#define DDRSS_CTL_149           0x0254      /* DFS_ENABLE 24 */
#define DDRSS_DFS_ENABLE        (1u << 24)
#define DDRSS_CTL_192           0x0300      /* FSP_WR_ 24, _OP_CURRENT 16 */
#define DDRSS_FSP_WR_CURRENT    (1u << 24)
#define DDRSS_FSP_OP_CURRENT    (1u << 16)
#define DDRSS_FSP_STATUS        (1u << 8)
#define DDRSS_DFS_DONE_1        (1u << (39 - 32))

/* ss_cfg (sheet 79 emif_ew_sscfg) */
#define SS_ID_REV               0x000
#define SS_V2A_CTL              0x020
#define SS_V2A_CTL_SDRAM_3QT    (1u << 10)
#define SS_V2A_LEAKY_THRESH     0x068
#define SS_V2A_DRAIN_THRESH     0x06c
#define SS_V2A_AERR_LOG1        0x070
#define SS_V2A_AERR_LOG2        0x074
#define SS_V2A_OERR_LOG         0x078
#define SS_V2A_1B_ERR_CNT       0x080
#define SS_V2A_1B_ERR_LOG1      0x084
#define SS_V2A_1B_ERR_LOG2      0x088
#define SS_V2A_2B_ERR_LOG1      0x08c
#define SS_V2A_2B_ERR_LOG2      0x090
#define SS_V2A_BUS_TO           0x09c
#define SS_V2A_INT_RAW          0x0a0
#define SS_V2A_INT_STAT         0x0a4
#define SS_V2A_INT_SET          0x0a8
#define SS_V2A_INT_CLR          0x0ac
#define SS_V2A_EOI              0x0b0
#define SS_V2A_INT_MASK         0x3fu
#define SS_V2A_OTHER_ERR        0x07u       /* OERR, AERR, TOERR */
#define SS_V2A_OERR             (1u << 0)
#define SS_V2A_AERR             (1u << 1)
#define SS_V2A_TOERR            (1u << 2)
#define SS_V2A_ECC1BERR         (1u << 3)
#define SS_V2A_ECC2BERR         (1u << 4)
#define SS_V2A_ECCM1BERR        (1u << 5)
#define SS_V2A_ECC_UNCORR       (3u << 4)   /* ECC2BERR, ECCM1BERR */
#define SS_PERF_CNT_SEL         0x100
#define SS_PERF_CNT1            0x104
#define SS_PERF_CNT4            0x110
#define SS_ECC_CTRL             0x120
#define SS_ECC_EN               (1u << 0)
#define SS_ECC_RMW_EN           (1u << 1)
#define SS_ECC_CK               (1u << 2)
#define SS_ECC_RID_INDX         0x124
#define SS_ECC_RID_VAL          0x128
#define SS_ECC_R0_STR           0x130       /* R0-R2 start, end: 6 words */
#define SS_ECC_R2_END           0x144
#define SS_ECC_1B_ERR_THRSH     0x154
#define SS_ECC_1B_ERR_CNT       0x150
#define SS_ECC_1B_ERR_ADR_LOG   0x158
#define SS_ECC_1B_ERR_MSK_LOG   0x15c
#define SS_ECC_2B_ERR_ADR_LOG   0x160
#define SS_ECC_2B_ERR_MSK_LOG   0x164

/* ECC aggregator words (within each 1 KB block) */
#define ECC_VECTOR              0x008
#define ECC_VECTOR_RW           0x00ff07ffu /* RD_SVBUS_ADDRESS, ECC_VECTOR */
#define ECC_RD_SVBUS            (1u << 15)
#define ECC_RD_SVBUS_DONE       (1u << 24)
#define ECC_SEC_EOI             0x03c
#define ECC_SEC_STATUS          0x040
#define ECC_SEC_EN_SET          0x080
#define ECC_SEC_EN_CLR          0x0c0
#define ECC_DED_EOI             0x13c
#define ECC_DED_STATUS          0x140
#define ECC_DED_EN_SET          0x180
#define ECC_DED_EN_CLR          0x1c0
/* the CTL aggregator's V2A_EDC_CTRL endpoint (sheet 79 ecc_aggr 40h) */
#define ECC_CTL_V2A_EDC_EP      4

/* log_valid: the first error of a kind is held until software clears it */
enum { LOG_AERR = 1, LOG_OERR = 2, LOG_EDC1B = 4, LOG_EDC2B = 8 };

#define LP4_REQ(i)              (0x80 + 0x10 * (i))
#define LP4_ACK(i)              (0xc0 + 0x10 * (i))
#define LP4_REQ_PENDING         (1u << 7)
/*
 * Processor initiated frequency change (TRM SPRUJ52E 8.2.3.5; sheet 76
 * CTRL_MMR0 l.26440-26475): CHNG_DDR4_FSP_REQn (0x10 n) REQ bit 8 and
 * REQ_TYPE 1:0, R/W; CHNG_DDR4_FSP_ACKn (0x04 + 0x10 n) ACK bit 7 and
 * ERROR bit 0, read only. FSP_CLKCHNG_ACKn has one R/W bit (ACK, 0).
 */
#define LP4_CHNG_REQ(i)         (0x10 * (i))
#define LP4_CHNG_ACK(i)         (0x04 + 0x10 * (i))
#define LP4_CHNG_REQ_REQ        (1u << 8)
#define LP4_CHNG_REQ_MASK       0x103u
#define LP4_CHNG_ACK_ACK        (1u << 7)
#define LP4_CLKCHNG_ACK_MASK    0x1u

enum { REG_CTL, REG_SS, REG_ECC, REG_KINDS };

typedef struct {
    uint8_t region;
    uint16_t offset;
    uint32_t reset, rw, w1ts, w1tc, wo;
} DdrssReg;

static const DdrssReg ddrss_regs[] = {
#include "ti-j7-ddrss-regs.c.inc"
};

static const uint32_t ddrss_size[REG_KINDS] = {
    TI_J7_DDRSS_CFG_SIZE, TI_J7_DDRSS_SS_SIZE, TI_J7_DDRSS_ECC_SIZE,
};

/* index + 1 into ddrss_regs per word of each region, 0 if not listed */
static uint16_t ddrss_idx_ctl[TI_J7_DDRSS_CFG_SIZE / 4];
static uint16_t ddrss_idx_ss[TI_J7_DDRSS_SS_SIZE / 4];
static uint16_t ddrss_idx_ecc[TI_J7_DDRSS_ECC_SIZE / 4];
static uint16_t *const ddrss_idx[REG_KINDS] = {
    ddrss_idx_ctl, ddrss_idx_ss, ddrss_idx_ecc,
};

static const DdrssReg *ddrss_reg(unsigned region, hwaddr addr)
{
    unsigned i = ddrss_idx[region][addr / 4];

    return i ? &ddrss_regs[i - 1] : NULL;
}

/* -d unimp, once per controller and kind of unmodelled function */
enum {
    UNIMP_LP, UNIMP_BIST, UNIMP_MRW, UNIMP_V2A,
    UNIMP_FSP, UNIMP_TRIGGER, UNIMP_ECC_AGGR, UNIMP_KINDS
};

static void ddrss_unimp(TIJ7DdrssState *s, unsigned i, unsigned kind,
                        const char *what)
{
    if (s->unimp_logged[i] & (1u << kind)) {
        return;
    }
    s->unimp_logged[i] |= 1u << kind;
    qemu_log_mask(LOG_UNIMP, "ti-j7-ddrss: DDRSS%u %s\n", i, what);
}

static void ddrss_update_irq(TIJ7DdrssState *s, unsigned i)
{
    uint32_t *c = s->cfg[i], *ss = s->ss[i], *e = s->ecc[i];
    uint32_t v2a = ss[SS_V2A_INT_RAW / 4] & ss[SS_V2A_INT_SET / 4];
    qemu_irq *q = &s->irq[i * TI_J7_DDRSS_IRQS];

    qemu_set_irq(q[TI_J7_DDRSS_IRQ_CONTROLLER],
                 (c[DDRSS_INT_STATUS_0 / 4] & ~c[DDRSS_INT_MASK_0 / 4]) ||
                 (c[DDRSS_INT_STATUS_1 / 4] & ~c[DDRSS_INT_MASK_1 / 4] &
                  0xfff));
    qemu_set_irq(q[TI_J7_DDRSS_IRQ_V2A_OTHER_ERR], v2a & SS_V2A_OTHER_ERR);
    qemu_set_irq(q[TI_J7_DDRSS_IRQ_PLL_FREQ_CHANGE_REQ],
                 s->lp4[LP4_REQ(i) / 4] & LP4_REQ_PENDING);
    qemu_set_irq(q[TI_J7_DDRSS_IRQ_HS_PHY_GLOBAL_ERROR],
                 (s->test_global_err >> (4 * i)) & 1);
    qemu_set_irq(q[TI_J7_DDRSS_IRQ_GLOBAL_ERROR_FATAL],
                 (s->test_global_err >> (4 * i)) & 2);
    qemu_set_irq(q[TI_J7_DDRSS_IRQ_GLOBAL_ERROR_NONFATAL],
                 (s->test_global_err >> (4 * i)) & 4);
    qemu_set_irq(q[TI_J7_DDRSS_IRQ_DRAM_ECC_CORR], v2a & SS_V2A_ECC1BERR);
    qemu_set_irq(q[TI_J7_DDRSS_IRQ_DRAM_ECC_UNCORR], v2a & SS_V2A_ECC_UNCORR);
    for (int a = 0; a < 3; a++) {
        uint32_t *b = e + a * 0x100;
        /* the aggregator's own parity / timeout errors: see the writes */
        uint32_t aggr = b[0x208 / 4], aggr_en = b[0x200 / 4];

        qemu_set_irq(q[TI_J7_DDRSS_IRQ_CTL_ECC_CORR + 2 * a],
                     b[ECC_SEC_STATUS / 4] & b[ECC_SEC_EN_SET / 4]);

        qemu_set_irq(q[TI_J7_DDRSS_IRQ_CTL_ECC_CORR + 2 * a + 1],
                     (b[ECC_DED_STATUS / 4] & b[ECC_DED_EN_SET / 4]) ||
                     ((aggr & 3) && (aggr_en & 1)) ||
                     ((aggr & 0xc) && (aggr_en & 2)));
    }
}

/* HW-VERIFY(boot): during LPDDR4 initialisation each DDRSS controller asks for five frequency changes through DDRSSn FSP_CLKCHNG_REQ (0x00114080 + 10h n: REQ bit 7, frequency set in bits 1:0) in the order F1, F2, F0, F1, F2, each ended by software's ACK 1 then 0, before MC_INIT_DONE; TI: silent on the order: TRM 8.2.3.5 gives the handshake registers, TI's dtsi only the count (ti,ddr-fhs-cnt = 5), and U-Boot's k3_lpddr4_freq_update() serves whatever set is asked; check: in TI's R5 SPL print the requested set in k3_lpddr4_freq_update() (drivers/ram/k3-ddrss/k3-ddrss.c) or break there with JTAG on MCU R5F core 0 and read 0x00114080 at each of the five handshakes: 81h, 82h, 80h, 81h, 82h means the model is right */
static const uint8_t ddrss_fhs_type[] = { 1, 2, 0, 1, 2 };

/*
 * How many frequency change requests an LPDDR4 init makes: "fhs-cnt" (5)
 * with both ranks in PI_CS_MAP (DENALI_PI_14 3:0 = 0xf, TI U-Boot
 * j721e/lpddr4_pi_macros.h), 3 with one rank (0x5: rank 0 of both
 * channels). Inferred from every table of this DDRSS in U-Boot v2026.10:
 * ti,ddr-fhs-cnt 5 with PI_14 0x0800000F (k3-j784s4-ddr-evm-lp4-4266,
 * k3-j742s2-ddr-evm, k3-am69-ddr-sk, k3-j721s2-ddr-evm, k3-am68-ddr-sk,
 * k3-j7200-ddr-evm, Toradex's aquila_ddrs_16GB_rank_2.c), 3 with
 * 0x08000005 (k3-am68-ddr-phycore-som-lp4-4266-4gb, Toradex's
 * board/toradex/aquila-am69/aquila_ddrs_8GB.c and aquila_ddrs_16GB.c);
 * the driver (k3-ddrss.c k3_lpddr4_freq_update()) serves exactly that
 * many and then waits for the init to end. TI's documents don't give
 * the rule (sheet 79 has no PI field text).
 * HW-VERIFY(ddrss): an LPDDR4 init makes 3 frequency change requests with one rank in PI_CS_MAP (0x5) and 5 with two (0xf), types 1, 2, 0, 1, 2; TI: silent (sheet 79 lists DENALI_PI_14 without field text; TRM 8.2.3 gives no count); check: on a one-rank board (Aquila AM69 8 GiB) and the EVM, count the 0 to 1 edges of bit 7 of MAIN CTRL_MMR DDR4_FSP_CLKCHNG_REQ (0x00114080 + 0x10 * n) and log bits 1:0 at each, from CTL_0 START until PI_INT_STATUS (cfg + 0x213c) bit 0 sets
 */
#define DDRSS_PI_14             0x2038
#define DDRSS_PI_CS_MAP_RANK1   0xa
#define DDRSS_FHS_ONE_RANK      3

static uint32_t ddrss_fhs_total(TIJ7DdrssState *s, unsigned i)
{
    uint32_t map = s->cfg[i][DDRSS_PI_14 / 4] & 0xf;

    if (map && !(map & DDRSS_PI_CS_MAP_RANK1)) {
        return MIN(s->fhs_cnt, DDRSS_FHS_ONE_RANK);
    }
    return s->fhs_cnt;
}

/*
 * PHY observation words that TI U-Boot's lpddr4_getdebuginitinfo()
 * (lpddr4_seterrors(), lpddr4_setrxoffseterror(), lpddr4_checklvlerrors();
 * masks and values in lpddr4.h) reads after the init, with the bits that
 * mean "no error"; register numbers from sheet 79's field names. The
 * other observation fields (leveling error and status words) read 0, which
 * the same functions take as no error.
 * HW-VERIFY(ddrss): at the end of the init (and not before: START clears them) PHY_PLL_OBS_0/1 (PHY_1312/1315) bits 1:0 read 3, PHY_CAL_RESULT_OBS_0 and PHY_CAL_RESULT2_OBS_0 (PHY_1333/1334) bit 23 read 1, PHY_CAL_RESULT3_OBS_0 (PHY_1341) 31:28 read 0xB, PHY_ADR_CALVL_OBS1_0 (PHY_1043) 5:4 read 3 with 3:0 = 0, PHY_RX_CAL_LOCK_OBS_s (PHY_74 + 256 s, field 24:16) field bit 4 reads 1 with 3:0 = 0, every other bit 0; TI: sheet 79 gives the fields as R reset 0 without the meaning of their bits, the values are those TI U-Boot lpddr4.c/lpddr4_j721e.c accept as no error (PLL_READY, IO_CALIB_DONE, IO_CALIB_STATE, CA_TRAIN_RL, RX_CAL_DONE), their value before START and the other bits silent; check: U-Boot on the EVM after DDR init: md.l 0x02995480 1, md.l 0x0299548C 1, md.l 0x029954D4 2, md.l 0x029954F4 1, md.l 0x0299504C 1, md.l 0x02994128 1: the bits above set (other bits may hold trained values the model leaves 0)
 */
static const struct {
    uint16_t phy;
    uint32_t bits;
} ddrss_train_obs_bits[] = {
    { 1312, 0x3 },              /* PHY_PLL_OBS_0: PLL_READY */
    { 1315, 0x3 },              /* PHY_PLL_OBS_1 */
    { 1333, 1u << 23 },         /* PHY_CAL_RESULT_OBS_0: IO_CALIB_DONE */
    { 1334, 1u << 23 },         /* PHY_CAL_RESULT2_OBS_0: IO_CALIB_DONE */
    { 1341, 0xbu << 28 },       /* PHY_CAL_RESULT3_OBS_0: IO_CALIB_STATE */
    { 1043, 3u << 4 },          /* PHY_ADR_CALVL_OBS1_0: CA_TRAIN_RL */
    { 74, 1u << 20 },           /* PHY_RX_CAL_LOCK_OBS_0: RX_CAL_DONE */
    { 330, 1u << 20 },          /* PHY_RX_CAL_LOCK_OBS_1 */
    { 586, 1u << 20 },          /* PHY_RX_CAL_LOCK_OBS_2 */
    { 842, 1u << 20 },          /* PHY_RX_CAL_LOCK_OBS_3 */
};

/*
 * I/O pad calibration (TRM SPRUJ52E 8.2.3.7.11; sheet 79 PHY_1330): it
 * "runs at initialization time by default", not with PHY_CAL_MODE_0 bit 0
 * ("disables pad calibration upon initialization"); PHY_CAL_START_0 starts
 * it by hand, PHY_CAL_CLEAR_0 clears "the pad calibration state machine
 * and results". Its results here are the IO_CALIB_DONE / IO_CALIB_STATE
 * bits of ddrss_train_obs_bits (PHY_1333, 1334, 1341); a run is done at
 * once, the PVT codes are not modelled. The periodic mode (PHY_CAL_MODE_0
 * bit 1, PHY_CAL_INTERVAL_COUNT_0) runs nothing.
 * HW-VERIFY(ddrss): with PHY_CAL_MODE_0 bit 0 set the init leaves PHY_CAL_RESULT_OBS_0/RESULT2_OBS_0 bit 23 and PHY_CAL_RESULT3_OBS_0 31:28 at 0; PHY_CAL_CLEAR_0 (PHY_1330 bit 16) clears them and PHY_CAL_START_0 (bit 24) sets them again at once, both in one write clearing first; TI: TRM 8.2.3.7.11 and sheet 79 PHY_1330 give the controls, which observation bits a run sets or clears and the time silent (the bits are those TI U-Boot lpddr4.c checks as IO_CALIB_DONE/IO_CALIB_STATE); check: U-Boot on the EVM after DDR init: md.l 0x029954D4 2 (bit 23 set), mw.l 0x029954C8 0x00010074, md.l 0x029954D4 2 (bit 23 clear), mw.l 0x029954C8 0x01000074, md.l 0x029954D4 2 (bit 23 set)
 */
#define DDRSS_PHY_1330          DDRSS_PHY(1330)
#define DDRSS_PHY_CAL_START     (1u << 24)
#define DDRSS_PHY_CAL_CLEAR     (1u << 16)
#define DDRSS_PHY_CAL_NO_INIT   (1u << 0)   /* PHY_CAL_MODE_0 bit 0 */

static bool ddrss_obs_is_io_cal(unsigned phy)
{
    return phy == 1333 || phy == 1334 || phy == 1341;
}

static void ddrss_io_cal(TIJ7DdrssState *s, unsigned i, bool done)
{
    for (unsigned k = 0; k < ARRAY_SIZE(ddrss_train_obs_bits); k++) {
        unsigned phy = ddrss_train_obs_bits[k].phy;
        uint32_t *w = &s->cfg[i][DDRSS_PHY(phy) / 4];

        if (ddrss_obs_is_io_cal(phy)) {
            *w = done ? *w | ddrss_train_obs_bits[k].bits :
                        *w & ~ddrss_train_obs_bits[k].bits;
        }
    }
}

static void ddrss_train_obs(TIJ7DdrssState *s, unsigned i, bool done)
{
    bool io_cal = !(s->cfg[i][DDRSS_PHY_1330 / 4] & DDRSS_PHY_CAL_NO_INIT);

    for (unsigned k = 0; k < ARRAY_SIZE(ddrss_train_obs_bits); k++) {
        unsigned phy = ddrss_train_obs_bits[k].phy;
        uint32_t *w = &s->cfg[i][DDRSS_PHY(phy) / 4];

        if (done && !io_cal && ddrss_obs_is_io_cal(phy)) {
            continue;
        }
        *w = done ? *w | ddrss_train_obs_bits[k].bits :
                    *w & ~ddrss_train_obs_bits[k].bits;
    }
}

/*
 * SC_PHY_RX_CAL_START_s (PHY_(66 + 256 s) bit 16, "Manual RX Calibration
 * start for slice s"): the slice's RX calibration, done at once: RX_CAL_DONE
 * (field bit 4) of PHY_RX_CAL_LOCK_OBS_s (PHY_(74 + 256 s) 24:16) set.
 * HW-VERIFY(ddrss): a write of 1 to SC_PHY_RX_CAL_START_s sets bit 20 of PHY_RX_CAL_LOCK_OBS_s (PHY_74 + 256 s) at once, before the init too, and changes no other observation bit; TI: sheet 79 PHY_66 gives the trigger, its result and time silent (bit 20 is what TI U-Boot lpddr4.c reads as RX_CAL_DONE); check: U-Boot on the EVM after DDR init: mw.l 0x02994108 0x00010104 (slice 0, keeping TI's 104h), md.l 0x02994128 1: bit 20 set
 */
#define DDRSS_SC_PHY_RX_CAL_START (1u << 16)
#define DDRSS_RX_CAL_DONE       (1u << 20)

/*
 * DQS interval oscillator (TRM SPRUJ52E 8.2.3.6.10.5 and 8.2.3.6.10.5.1;
 * sheet 79 CTL_26-34): with DQS_OSC_ENABLE, a run at the end of the
 * initialisation and after a frequency change loads the measured counts
 * into OSC_BASE_VALUE_<device>_CS<chip> and sets INT_STATUS_0 bit 31; a
 * software request (DQS_OSC_REQUEST) compares the counts with the base
 * values: all within OSC_VARIANCE_LIMIT sets INT_STATUS_0 bit 30, else
 * INT_STATUS_1 bit 1 (interrupt 33) and the counts out of variance
 * replace their base values. A periodic run (ddrss_osc_timer_update())
 * compares like a request but sets no bit 30. The wait times are not
 * modelled; a count of FFFFh (overflow, INT_STATUS_1 bit 0) never happens.
 * HW-VERIFY(ddrss): a DQS oscillator run is done at once and every device of every chip select in CS_MAP (CTL_278 17:16) returns the count 0100h, devices 0-3 (0-1 with REDUC, CTL_278 bit 24), so a software request after the init's run is always within the variance limit; a request that finds a count out of variance sets interrupt 33 alone (not bit 30 as well); TI: TRM 8.2.3.6.10.5.1 gives the flow, the fields and the interrupt bits, the count is the memory's (MR18/MR19) and the device numbering, the time and bit 30 for a request out of variance are silent; check: U-Boot on the EVM after DDR init: mw.l 0x02990068 0x00010000 (DQS_OSC_ENABLE), mw.l 0x029904A4 0xffffffff, mw.l 0x02990078 1, then md.l 0x02990078 5 and md.l 0x02990494 2: the base values a real LPDDR4 gives (non-zero, devices that differ) and bit 33 (first run after enabling) against the model's 0100h
 */
#define DDRSS_DQS_OSC_COUNT     0x0100u

enum { DQS_OSC_BASE, DQS_OSC_SW, DQS_OSC_PERIODIC };

static void ddrss_osc_timer_update(TIJ7DdrssState *s, unsigned i);

/* OSC_BASE_VALUE_<dev>_CS<cs> at index cs * 4 + dev: cfg word, shift */
static const struct {
    uint16_t addr;
    uint8_t shift;
} ddrss_osc_base[8] = {
    { 0x078, 8 }, { 0x07c, 0 }, { 0x07c, 16 }, { 0x080, 0 },
    { 0x080, 16 }, { 0x084, 0 }, { 0x084, 16 }, { 0x088, 0 },
};

static void ddrss_dqs_osc(TIJ7DdrssState *s, unsigned i, int why)
{
    uint32_t *c = s->cfg[i];
    uint32_t cs_map = (c[DDRSS_CTL_278 / 4] >> 16) & 3;
    unsigned devs = (c[DDRSS_CTL_278 / 4] & DDRSS_REDUC) ? 2 : 4;
    uint32_t limit = c[DDRSS_CTL_29 / 4] >> 16;
    bool out = false;

    if (!(c[DDRSS_CTL_26 / 4] & DDRSS_DQS_OSC_ENABLE)) {
        return;
    }
    for (unsigned cs = 0; cs < 2; cs++) {
        if (!(cs_map & (1u << cs))) {
            continue;
        }
        for (unsigned dev = 0; dev < devs; dev++) {
            uint32_t *w = &c[ddrss_osc_base[cs * 4 + dev].addr / 4];
            unsigned sh = ddrss_osc_base[cs * 4 + dev].shift;
            uint32_t base = (*w >> sh) & 0xffff;
            uint32_t diff = base > DDRSS_DQS_OSC_COUNT ?
                            base - DDRSS_DQS_OSC_COUNT :
                            DDRSS_DQS_OSC_COUNT - base;

            if (why != DQS_OSC_BASE) {
                if (diff <= limit) {
                    continue;
                }
                out = true;
            }
            *w = (*w & ~(0xffffu << sh)) | (DDRSS_DQS_OSC_COUNT << sh);
        }
    }
    if (why == DQS_OSC_BASE) {
        c[DDRSS_INT_STATUS_0 / 4] |= DDRSS_DQS_OSC_BV_UPDATED;
    } else if (out) {
        c[DDRSS_INT_STATUS_1 / 4] |= DDRSS_DQS_OSC_VAR_OUT_1;
    } else if (why == DQS_OSC_SW) {
        c[DDRSS_INT_STATUS_0 / 4] |= DDRSS_SW_DQS_COMPLETE;
    }
    trace_ti_j7_ddrss_dqs_osc(i, why, out);
    ddrss_osc_timer_update(s, i);
}

/*
 * The periodic timer (TRM SPRUJ52E 8.2.3.6.10.5.1 step 1; sheet 79
 * CTL_28/29 "Number of long counts until the normal priority request /
 * the high priority request / the timeout is asserted", CTL_227
 * LONG_COUNT_MASK "Reduces the length of the long counter from 1024
 * cycles"). Every count the model measures is DDRSS_DQS_OSC_COUNT, so a
 * periodic run can only show when a base value is out of variance (base
 * values 0 when the oscillator was enabled after the init, or a chip
 * select added to CS_MAP since): the timer runs only then.
 * HW-VERIFY(ddrss): with DQS_OSC_ENABLE, the controller initialised (PI_DLL_LOCK) and a base value out of variance, a periodic run comes after the first non-zero of DQS_OSC_NORM_THRESHOLD, DQS_OSC_HIGH_THRESHOLD, DQS_OSC_TIMEOUT long counts (all 0: no periodic run), counted from when the run became due, one long count 1024 >> popcount(LONG_COUNT_MASK) controller cycles at 1066 MHz (the EVM's LPDDR4-4266 F2 clock, whatever set is in use); the run compares as a software request does but sets no bit 30; TI: TRM 8.2.3.6.10.5.1 names the three fields as the periodic timer, sheet 79 says long counts, the controller clock, the free-running phase, a 0 field and how the three thresholds combine are silent; check: U-Boot on the EVM after DDR init with DQS_OSC_ENABLE clear in TI's config: mw.l 0x02990070 0x00010000 (NORM_THRESHOLD 1), mw.l 0x02990068 0x00010000 (DQS_OSC_ENABLE), then md.l 0x02990498 1 (INT_STATUS_1) at once and again after 1 ms: bit 1 set within about 1 us and OSC_BASE_VALUE (md.l 0x02990078 5) non-zero mean the model is right
 */
#define DDRSS_CTL_CLK_HZ        1066000000ull

static void ddrss_osc_timer_update(TIJ7DdrssState *s, unsigned i)
{
    uint32_t *c = s->cfg[i];
    uint32_t cs_map = (c[DDRSS_CTL_278 / 4] >> 16) & 3;
    unsigned devs = (c[DDRSS_CTL_278 / 4] & DDRSS_REDUC) ? 2 : 4;
    uint32_t limit = c[DDRSS_CTL_29 / 4] >> 16;
    uint32_t thr[3] = {
        (c[DDRSS_CTL_28 / 4] >> 16) & 0xff,
        c[DDRSS_CTL_28 / 4] >> 24,
        c[DDRSS_CTL_29 / 4] & DDRSS_DQS_OSC_TIMEOUT,
    };
    uint32_t n = thr[0] ? thr[0] : thr[1] ? thr[1] : thr[2];
    bool due = false;

    if (!s->osc_timer[i]) {
        return;
    }
    if (n && (c[DDRSS_CTL_26 / 4] & DDRSS_DQS_OSC_ENABLE) &&
        (c[DDRSS_PI_153 / 4] & DDRSS_PI_DLL_LOCK)) {
        for (unsigned k = 0; k < 8 && !due; k++) {
            unsigned cs = k / 4, dev = k % 4;
            uint32_t base;

            if (!(cs_map & (1u << cs)) || dev >= devs) {
                continue;
            }
            base = (c[ddrss_osc_base[k].addr / 4] >>
                    ddrss_osc_base[k].shift) & 0xffff;
            due = (base > DDRSS_DQS_OSC_COUNT ? base - DDRSS_DQS_OSC_COUNT :
                   DDRSS_DQS_OSC_COUNT - base) > limit;
        }
    }
    if (!due) {
        timer_del(s->osc_timer[i]);
    } else if (!timer_pending(s->osc_timer[i])) {
        unsigned sh = ctpop32((c[DDRSS_CTL_227 / 4] >> 8) & 0x1f);
        uint64_t cycles = (uint64_t)n * (1024u >> sh);

        timer_mod(s->osc_timer[i], qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  muldiv64(cycles, NANOSECONDS_PER_SECOND, DDRSS_CTL_CLK_HZ));
    }
}

static void ddrss_osc_timer_cb(void *opaque)
{
    MemoryRegion *mr = opaque;
    TIJ7DdrssState *s = TI_J7_DDRSS(mr->owner);
    unsigned i = mr - s->cfg_mr;

    ddrss_dqs_osc(s, i, DQS_OSC_PERIODIC);
    ddrss_update_irq(s, i);
}

/*
 * The bridge's AXI bus timeout counter (TRM SPRUJ52E 8.2.3.1.8; sheet 79
 * ss V2A_BUS_TO 9Ch BUS_TIMER 23:0, "Number of DDR clock cycles"): it
 * counts only while a command is pending and cannot go to the controller,
 * here from the first access to a hung interface ("test-axi-hang"), and
 * expires BUS_TIMER x 16 DDR clocks later: the timeout mode, TOERR. The
 * interface working again first lets the pending command go: no timeout.
 * HW-VERIFY(ddrss): the timeout comes BUS_TIMER x 16 cycles of a 1066 MHz clock (the EVM's LPDDR4-4266 F2 controller clock) after the first command that cannot go, so the reset value FFFFFFh gives about 252 ms, and an access made while the counter runs is answered at once with an error response (the model cannot hold a bus access) instead of stalling until the expiry; TI: TRM 8.2.3.1.8 gives the counter, its pending-command condition and the expiry's TOERR and error responses, sheet 79 says DDR clock cycles, the x 16, which clock and the master's view before the expiry silent; check: a board's controller port does not hang in normal use; closest, under JTAG before DDR init (DDRSS0 powered, its controller not started, CTL_0 START clear): BUS_TIMER (DDRSS0 ss + 9Ch) = 1000h, a read of 0x80000000 from an R5F core, then V2A_INT_RAW (ss + A0h) bit 2: set about 62 us after the read means the clock and the x 16 are right
 */
#define DDRSS_BUS_TO_CYCLES     16u

static void ddrss_to_cb(void *opaque)
{
    MemoryRegion *mr = opaque;
    TIJ7DdrssState *s = TI_J7_DDRSS(mr->owner);
    unsigned i = mr - s->cfg_mr;

    s->to_due[i] = 0;
    if ((s->test_axi_hang & (1u << i)) &&
        (s->ss[i][SS_V2A_BUS_TO / 4] & 0xffffff)) {
        s->to_mode[i] = 1;
        s->ss[i][SS_V2A_INT_RAW / 4] |= SS_V2A_TOERR;
        ddrss_update_irq(s, i);
    }
}

static void ddrss_to_stop(TIJ7DdrssState *s, unsigned i)
{
    s->to_due[i] = 0;
    if (s->to_timer[i]) {
        timer_del(s->to_timer[i]);
    }
}

static void ddrss_to_start(TIJ7DdrssState *s, unsigned i)
{
    uint64_t cycles = (uint64_t)(s->ss[i][SS_V2A_BUS_TO / 4] & 0xffffff) *
                      DDRSS_BUS_TO_CYCLES;

    if (s->to_due[i] || !cycles || !s->to_timer[i]) {
        return;
    }
    s->to_due[i] = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                   muldiv64(cycles, NANOSECONDS_PER_SECOND, DDRSS_CTL_CLK_HZ);
    timer_mod(s->to_timer[i], s->to_due[i]);
}

static void ddrss_dram_init(TIJ7DdrssState *s, unsigned i);
static void ddrss_fsp_report(TIJ7DdrssState *s, unsigned i);
static void ddrss_tempchk(TIJ7DdrssState *s, unsigned i);

/* HW-VERIFY(ddrss): at the end of the controller's initialisation PI_153 (cfg + 2264h) reads PI_DLL_LOCK (bit 0) = 1 and PI_FREQ_NUMBER_STATUS (12:8) = the frequency set of the last frequency handshake (2 after TI's five, 0 after three, 0 for a class without handshakes), and START drops PI_DLL_LOCK until the next init is done; TI: sheet 79 PI_153 "PI_DLL_LOCK: Monitor dfi_init_complete from PHY", "PI_FREQ_NUMBER_STATUS: Monitor active freq number in PI", both R reset 0, their values after init and their timing silent; check: U-Boot on the EVM after DDR init: md.l 0x02992264 1: 00000201h means the model is right */
static void ddrss_init_done(TIJ7DdrssState *s, unsigned i)
{
    uint32_t n = s->fhs_done[i], fs = 0;

    if (DDRSS_CTL_0_CLASS(s->cfg[i][DDRSS_CTL_0 / 4]) == DDRSS_CLASS_LPDDR4 &&
        n) {
        fs = n <= ARRAY_SIZE(ddrss_fhs_type) ? ddrss_fhs_type[n - 1] : 2;
    }
    s->cfg[i][DDRSS_PI_153 / 4] = (s->cfg[i][DDRSS_PI_153 / 4] &
                                   ~DDRSS_PI_153_STATUS) |
                                  fs << 8 | DDRSS_PI_DLL_LOCK;
    ddrss_train_obs(s, i, true);
    if (DDRSS_CTL_0_CLASS(s->cfg[i][DDRSS_CTL_0 / 4]) == DDRSS_CLASS_LPDDR4) {
        ddrss_dram_init(s, i);
        ddrss_fsp_report(s, i);
    }
    s->cfg[i][DDRSS_PI_INT_STATUS / 4] |= DDRSS_PI_INIT_DONE;
    s->cfg[i][DDRSS_INT_STATUS_0 / 4] |= DDRSS_MC_INIT_DONE;
    s->cfg[i][DDRSS_CTL_385 / 4] |= DDRSS_MEM_RST_VALID;
    /* TRM 8.2.3.6.10.5: the base values are set once initialised */
    ddrss_dqs_osc(s, i, DQS_OSC_BASE);
    ddrss_tempchk(s, i);
    trace_ti_j7_ddrss_init_done(i);
}

/* Raise request n of controller i, or finish after the last. */
static void ddrss_fhs_next(TIJ7DdrssState *s, unsigned i)
{
    uint32_t n = s->fhs_done[i];
    uint32_t type;

    if (n >= ddrss_fhs_total(s, i)) {
        s->lp4[LP4_REQ(i) / 4] = 0;
        ddrss_init_done(s, i);
        return;
    }
    type = n < ARRAY_SIZE(ddrss_fhs_type) ? ddrss_fhs_type[n] : 2;
    s->lp4[LP4_REQ(i) / 4] = LP4_REQ_PENDING | type;
    trace_ti_j7_ddrss_fhs_req(i, n, type);
}

/* HW-VERIFY(boot): START (DENALI_CTL_0 bit 0) completes the whole LPDDR4 initialisation and training in zero time: PI init done, MC_INIT_DONE and MEM_RST_VALID are set at the last frequency handshake's ACK, training always passes, and the PI/PHY words that hold training results read back what the driver wrote; TI: silent on the times and on the trained values (sheet 79 has the registers; the Cadence controller's internals are not in the TRM); check: no direct check for the zero time; closest: the R5 SPL's time to "Initialized 4 DRAM controllers" on a board against the model, and a dump of the PHY words after training (md.l 0x02994000 100 under JTAG), which on a board differ from the values of TI's dtsi */
static void ddrss_start(TIJ7DdrssState *s, unsigned i)
{
    uint32_t class = DDRSS_CTL_0_CLASS(s->cfg[i][DDRSS_CTL_0 / 4]);

    trace_ti_j7_ddrss_start(i, class);
    s->cfg[i][DDRSS_PI_153 / 4] &= ~DDRSS_PI_DLL_LOCK;
    s->cfg[i][DDRSS_PI_17 / 4] &= ~DDRSS_PI_DATA_RETENTION;
    ddrss_train_obs(s, i, false);
    s->fhs_done[i] = 0;
    s->acked[i] = 0;
    if (class == DDRSS_CLASS_LPDDR4) {
        ddrss_fhs_next(s, i);
    } else {
        ddrss_init_done(s, i);
    }
}

/* HW-VERIFY(boot): an LP_CMD write (DENALI_CTL_132 bits 30:24) is done at once: LP_DONE (INT_STATUS_0 bit 10) is set and LP_STATE_CS0/CS1 (DENALI_CTL_141 bits 6:0 and 14:8) read 40h after an exit command and 40h | command bits 6:2 after an entry command; TI: sheet 79 gives the fields; the state codes after an entry and the time a transition takes are not given (U-Boot's k3_ddrss_lpddr4_exit_low_power() only needs 4040h after its command 02h); check: under JTAG in the R5 SPL (code in MCU SRAM, DDR not in use) after DDR init: write 02000000 to 0x02990210, read 0x02990234 & 7F7Fh (4040h) and 0x02990494 bit 10; then an entry command (e.g. 0A000000) and read 0x02990234 again: 4242h means the model is right; side effect: the DDR leaves normal operation */
/* LP_CMD: exit (bit 0) or entry (bit 1) of a low power state, at once. */
static void ddrss_lp_cmd(TIJ7DdrssState *s, unsigned i, uint32_t cmd)
{
    uint32_t state;

    if (cmd & 1) {
        state = 0;
    } else if (cmd & 2) {
        state = (cmd >> 2) & 0x1f;
    } else {
        return;
    }
    state |= DDRSS_LP_STATE_VALID;
    s->cfg[i][DDRSS_CTL_141 / 4] = (s->cfg[i][DDRSS_CTL_141 / 4] &
                                    ~DDRSS_LP_STATE_MASK) |
                                   state | (state << 8);
    s->cfg[i][DDRSS_INT_STATUS_0 / 4] |= DDRSS_LP_DONE;
    ddrss_unimp(s, i, UNIMP_LP, "LP_CMD: the low power state changes at "
                "once (no self-refresh, power-down or clock gating)");
}

/* the end of a BIST run: the result of the enabled checks, BIST_DONE */
static void ddrss_bist_done(TIJ7DdrssState *s, unsigned i)
{
    uint32_t *c = s->cfg[i];
    uint32_t res = (c[DDRSS_CTL_194 / 4] & DDRSS_BIST_DATA_CHECK ? 1 : 0) |
                   (c[DDRSS_CTL_195 / 4] & DDRSS_BIST_ADDR_CHECK ? 2 : 0);

    c[DDRSS_CTL_194 / 4] = (c[DDRSS_CTL_194 / 4] &
                            ~(3u << DDRSS_BIST_RESULT_SHIFT)) |
                           (res << DDRSS_BIST_RESULT_SHIFT);
    c[DDRSS_INT_STATUS_0 / 4] |= DDRSS_BIST_DONE;
}

/*
 * BIST_GO. BIST_ERR_COUNT (CTL_206 11:0) restarts at 0 and stays 0 (the
 * run passes). BIST_TEST_MODE (CTL_200 2:0) 2 (self-refresh retention)
 * and 3 (idle retention): sheet 79 CTL_205: BIST_RET_STATE shows BIST
 * waiting in retention (BIST_TEST_MODE 2 or 3), and writing 1 to
 * BIST_RET_STATE_EXIT leaves the self-refresh or idle retention: the run
 * waits with BIST_RET_STATE set until software writes BIST_RET_STATE_EXIT
 * and only then ends (ddrss_bist_exit()).
 * HW-VERIFY(ddrss): a BIST_GO with BIST_TEST_MODE 2 or 3 reaches the retention wait at once (BIST_RET_STATE 1, no BIST_DONE yet) and BIST_RET_STATE_EXIT ends the run at once with BIST_RET_STATE 0, BIST_RESULT and BIST_DONE (INT_STATUS_0 bit 11); a BIST_RET_STATE_EXIT outside the wait does nothing; LP_STATE does not show the self-refresh of mode 2; TI: sheet 79 CTL_200, CTL_205 give the modes, the wait flag and the exit trigger, the times, what the wait does to LP_STATE and an exit outside the wait silent; check: U-Boot on the EVM after DDR init with the code in on-chip SRAM: mw.l 0x02990320 2 (BIST_TEST_MODE 2), mw.l 0x029904A4 0xfffff7ff, mw.l 0x02990308 0x01000001 (BIST_DATA_CHECK, BIST_GO), md.l 0x02990334 1 (bit 8 set) and md.l 0x02990494 1 (bit 11 clear), mw.l 0x02990334 1, md.l 0x02990334 1 (bit 8 clear) and md.l 0x02990494 1 (bit 11 set)
 */
static void ddrss_bist(TIJ7DdrssState *s, unsigned i)
{
    uint32_t *c = s->cfg[i];
    uint32_t mode = c[DDRSS_CTL_200 / 4] & DDRSS_BIST_TEST_MODE;

    c[DDRSS_CTL_206 / 4] &= ~DDRSS_BIST_ERR_COUNT;
    ddrss_unimp(s, i, UNIMP_BIST, "BIST_GO: done at once and passing; no "
                "pattern is written to or checked in memory");
    if (mode == 2 || mode == 3) {
        c[DDRSS_CTL_205 / 4] |= DDRSS_BIST_RET_STATE;
        return;
    }
    ddrss_bist_done(s, i);
}

/* BIST_RET_STATE_EXIT (CTL_205 bit 0, W): the retention wait ends */
static void ddrss_bist_exit(TIJ7DdrssState *s, unsigned i)
{
    uint32_t *c = s->cfg[i];

    if (c[DDRSS_CTL_205 / 4] & DDRSS_BIST_RET_STATE) {
        c[DDRSS_CTL_205 / 4] &= ~DDRSS_BIST_RET_STATE;
        ddrss_bist_done(s, i);
    }
}

static void ddrss_perf(TIJ7DdrssState *s, unsigned i, unsigned what);

/*
 * The memory's LPDDR4 mode registers (TRM SPRUJ52E 8.2.3.6.10.1.1 and
 * 8.2.3.6.10.1.2; sheet 79 CTL_159-164, CTL_175-192). The memory keeps two
 * copies (frequency set points) of MR1, MR2, MR3, MR11, MR12, MR14 and
 * MR22; MR13 bit 6 (FSP-WR) picks the copy a write reaches, bit 7 (FSP-OP)
 * the one in use. The controller holds, per chip select, the values for
 * each of its three frequency copies (MRx_DATA_Fn_c) and writes them:
 * - at the end of the init, unless NO_MRW_INIT (CTL_19 bit 16) or
 *   PWRUP_SREFRESH_EXIT (CTL_88 bit 0): MR13 = MR13_DATA_c first, then the
 *   copy DFIBUS_FREQ_INIT (CTL_20 25:24) names of MR1/2/3/11/22 (and
 *   MR12/14 with FSP_PHY_UPDATE_MRW clear), MR16, MR17 and MR23, to every
 *   chip select in CS_MAP (CTL_278 17:16);
 * - WRITE_MODEREG (CTL_159) with bit 25: to the chip select of 15:8, or to
 *   all with bit 24; bit 26 is the FSP write (MR13 = MR13_DATA_c with bit 6
 *   FSP_WR_CURRENT and bit 7 FSP_OP_CURRENT of CTL_192, then MR1/2/3/11/22,
 *   MR12/14 with FSP_PHY_UPDATE_MRW clear, of copy MRW_DFS_UPDATE_FRC), bit
 *   23 writes MRSINGLE_DATA_c to the MR of 7:0.
 * READ_MODEREG returns the memory's value.
 * HW-VERIFY(ddrss): the init's mode register writes come after its training and end with MR13 = MR13_DATA_c and the copy DFIBUS_FREQ_INIT names (copy 3: none of the frequency set point registers) in the set point MR13_DATA_c bit 6 selects, MR16/17/23 too, and an init without PWRUP_SREFRESH_EXIT first returns every mode register to 0 (memory reset); the memory's values are not changed by the init's frequency handshakes or by the PI's PI_MRx_DATA fields; TI: TRM 8.2.3.6.10.1.1 "programs the mode registers in the memory devices with these values using the FSP-OP and FSP-WR values from MR13_DATA_0", the copy, the order against the training and the PI's part silent; check: U-Boot on the EVM after DDR init: write 01000100 (MR1, chip 0) to 0x02990280, wait for 0x02990494 bit 27, read 0x02990284 bits 7:0 against MR1_DATA_F<n>_0 (0x029902BC/C0) of TI's dtsi, for each copy n
 * HW-VERIFY(ddrss): a read of a frequency set point register returns the copy MR13 bit 6 (FSP-WR) selects; the writable registers are MR1, 2, 3, 11, 12, 13, 14, 15, 16, 17, 20, 22, 23, 32 and 40, a write to any other (MR10's ZQ command included) changes nothing; the memory's other registers read 0 but MR4 (03h); WRITE_MODEREG with neither bit 23 nor 26 (the MR groups of bits 22:16) writes nothing (the group of each bit is silent) and an FSP write with MRW_DFS_UPDATE_FRC 3 writes MR13 alone; TI: TRM 8.2.3.6.10.1.2 and sheet 79 CTL_159 give the bits, the memory's registers are JEDEC LPDDR4's (JESD209-4), the groups silent; check: U-Boot on the EVM after DDR init, with MR13 read first (write 01000D00 to 0x02990280): put MR13 with bit 6 flipped in MRSINGLE_DATA_0 (0x029902C0 bits 23:16) and write 0280000D (single write of MR13, chip 0) to 0x0299027C, then MRSINGLE_DATA_0 = 5Ah and 02800001 (MR1); MR1 read (01000100) gives 5Ah; MR13 written back with its old bit 6, MR1 reads its old value again
 */
#define MRB(w, sh)              ((w) * 32 + (sh))

/* MRx_DATA_F<copy>_<chip> as CTL bit positions; MR12, MR14 last */
static const struct {
    uint8_t mr;
    uint16_t pos[2][3];
} ddrss_mr_fsp[] = {
    { 1, { { MRB(175, 0), MRB(175, 16), MRB(176, 0) },
           { MRB(182, 16), MRB(183, 0), MRB(183, 16) } } },
    { 2, { { MRB(175, 8), MRB(175, 24), MRB(176, 8) },
           { MRB(182, 24), MRB(183, 8), MRB(183, 24) } } },
    { 3, { { MRB(176, 24), MRB(177, 0), MRB(177, 8) },
           { MRB(184, 8), MRB(184, 16), MRB(184, 24) } } },
    { 11, { { MRB(178, 16), MRB(178, 24), MRB(179, 0) },
            { MRB(186, 0), MRB(186, 8), MRB(186, 16) } } },
    { 22, { { MRB(181, 24), MRB(182, 0), MRB(182, 8) },
            { MRB(189, 8), MRB(189, 16), MRB(189, 24) } } },
    { 12, { { MRB(179, 8), MRB(179, 16), MRB(179, 24) },
            { MRB(186, 24), MRB(187, 0), MRB(187, 8) } } },
    { 14, { { MRB(180, 8), MRB(180, 16), MRB(180, 24) },
            { MRB(187, 24), MRB(188, 0), MRB(188, 8) } } },
};
/* the entries the controller writes whatever FSP_PHY_UPDATE_MRW says */
#define DDRSS_MR_FSP_CTL        5

/* MR13_DATA_c, MR16_DATA_c, MR17_DATA_c, MRSINGLE_DATA_c */
static const uint16_t ddrss_mr13_pos[2] = { MRB(180, 0), MRB(187, 16) };
static const uint16_t ddrss_mr16_pos[2] = { MRB(181, 0), MRB(188, 16) };
static const uint16_t ddrss_mr17_pos[2] = { MRB(181, 8), MRB(188, 24) };
static const uint16_t ddrss_mrsingle_pos[2] = { MRB(176, 16), MRB(184, 0) };
#undef MRB

#define DDRSS_MR_FSP_REGS       ((1ull << 1) | (1ull << 2) | (1ull << 3) | \
                                 (1ull << 11) | (1ull << 12) | \
                                 (1ull << 14) | (1ull << 22))
#define DDRSS_MR_WRITABLE       (DDRSS_MR_FSP_REGS | (1ull << 13) | \
                                 (1ull << 15) | (1ull << 16) | \
                                 (1ull << 17) | (1ull << 20) | \
                                 (1ull << 23) | (1ull << 32) | (1ull << 40))
#define DDRSS_MR13_FSP_WR       (1u << 6)
#define DDRSS_MR13_FSP_OP       (1u << 7)
#define DDRSS_MR13_VRCG         (1u << 3)

static uint8_t ddrss_ctl_byte(TIJ7DdrssState *s, unsigned i, uint16_t pos)
{
    return s->cfg[i][pos / 32] >> (pos % 32);
}

/* The index of chip @cs's MR @mr in dram_mr[], the copy FSP-WR selects */
static unsigned ddrss_dram_mr_idx(TIJ7DdrssState *s, unsigned i,
                                  unsigned cs, unsigned mr)
{
    unsigned fsp = 0;

    if (DDRSS_MR_FSP_REGS & (1ull << mr)) {
        fsp = s->dram_mr[i][cs * 128 + 13] & DDRSS_MR13_FSP_WR ? 1 : 0;
    }
    return (cs * 2 + fsp) * 64 + mr;
}

/* An MRW command to chip @cs (0 or 1) */
static void ddrss_dram_mrw(TIJ7DdrssState *s, unsigned i, unsigned cs,
                           unsigned mr, uint8_t val)
{
    if (cs > 1 || mr > 63 || !(DDRSS_MR_WRITABLE & (1ull << mr))) {
        return;
    }
    s->dram_mr[i][ddrss_dram_mr_idx(s, i, cs, mr)] = val;
    trace_ti_j7_ddrss_mrw(i, cs, mr, val);
}

/* An MRR command to chip @cs */
static uint8_t ddrss_dram_mrr(TIJ7DdrssState *s, unsigned i, unsigned cs,
                              unsigned mr)
{
    if (mr == 4) {
        /* OP[2:0] the refresh rate; OP7 TUF, cleared by the read */
        uint8_t v = (s->test_dram_temp >> (4 * i)) & 7;

        if (cs < 2 && (s->dram_tuf[i] & (1u << cs))) {
            s->dram_tuf[i] &= ~(1u << cs);
            v |= 0x80;
        }
        return v;
    }
    if (cs > 1 || mr > 63 || !(DDRSS_MR_WRITABLE & (1ull << mr))) {
        return 0;
    }
    return s->dram_mr[i][ddrss_dram_mr_idx(s, i, cs, mr)];
}

/*
 * The automatic temperature check: with the MRR temperature check on (an
 * MRR_TEMPCHK_NORM_THRESHOLD of the frequency copy in use not 0, sheet 79
 * CTL_124-128: the count of long counts before the normal-priority MRR
 * temperature request) the controller reads MR4 of every chip in CS_MAP;
 * AUTO_TEMPCHK_VAL_c (CTL_162 23:8, CTL_163 15:0) holds what those
 * automatic MRRs returned for chip c, 4 bits a device: [3:0] for the
 * lower byte's device, [7:4] for the second byte's and so on, each the
 * MR4 bits OP7, OP2, OP1 and OP0. A TUF (OP7, the
 * memory's refresh rate changed since MR4 was last read: JEDEC LPDDR4)
 * in the data sets INT_STATUS_0 bit 28, the bit TI's Linux driver
 * (drivers/memory/k3-ddr.c, "ti,j7-ddrss": J7_INT_STAT bit 28 TUF, the
 * fields J7_TEMP_REG0 10:8, 18:16 and J7_TEMP_REG1 2:0, 10:8) serves.
 * The model runs the check at once: at the end of the init, when software
 * turns the check on, and when the memory's temperature changes.
 * HW-VERIFY(ddrss): the controller's automatic MR4 reads run only while the MRR_TEMPCHK_NORM_THRESHOLD of the frequency copy in use (CTL_124 15:0, CTL_125 31:16, CTL_127 15:0) is not 0 (TI's EVM writes 0: AUTO_TEMPCHK_VAL_0/1 stay 0), each device's nibble holds OP7/OP2:0 of the same MR4 (4 devices per chip, 2 with REDUC), a TUF sets INT_STATUS_0 bit 28 and the MR4 read clears it, at once rather than after the thresholds' long counts; TI: sheet 79 gives the thresholds and the AUTO_TEMPCHK_VAL fields, TI Linux k3-ddr.c bit 28 and the fields it reads; what 0 thresholds do, the time of the first check and which bit reports a TUF silent; check: U-Boot on the EVM after DDR init: md.l 0x02990288 2 (CTL_162/163) reads 0 with TI's settings; then mw.l 0x029901f0 0x00100010 (NORM/HIGH_THRESHOLD_F0), mw.l 0x029901f4 0x00100100, mw.l 0x029901fc 0x00100010, wait 1 ms, md.l 0x02990288 2: 00333300h / 00003333h at room temperature; warm the board above 85 C: INT_STATUS_0 (0x02990494) bit 28 sets
 */
static void ddrss_tempchk(TIJ7DdrssState *s, unsigned i)
{
    uint32_t *c = s->cfg[i];
    uint32_t cs_map = (c[DDRSS_CTL_278 / 4] >> 16) & 3;
    unsigned devs = (c[DDRSS_CTL_278 / 4] & DDRSS_REDUC) ? 2 : 4;
    uint32_t th, tuf = 0;

    switch (c[DDRSS_CTL_153 / 4] & DDRSS_CURRENT_REG_COPY) {
    case 0:
        th = c[DDRSS_CTL_124 / 4] & 0xffff;
        break;
    case 1:
        th = c[DDRSS_CTL_125 / 4] >> 16;
        break;
    default:
        th = c[DDRSS_CTL_127 / 4] & 0xffff;
        break;
    }
    if (!th || !(c[DDRSS_PI_153 / 4] & DDRSS_PI_DLL_LOCK) ||
        DDRSS_CTL_0_CLASS(c[DDRSS_CTL_0 / 4]) != DDRSS_CLASS_LPDDR4) {
        return;
    }
    for (unsigned cs = 0; cs < 2; cs++) {
        uint32_t v = 0;

        if (cs_map & (1u << cs)) {
            uint8_t mr4 = ddrss_dram_mrr(s, i, cs, 4);
            uint32_t nib = (mr4 & 7) | (mr4 & 0x80 ? 8 : 0);

            for (unsigned d = 0; d < devs; d++) {
                v |= nib << (4 * d);
            }
            tuf |= nib & 8;
        }
        if (cs) {
            c[DDRSS_CTL_163 / 4] = (c[DDRSS_CTL_163 / 4] & ~0xffffu) | v;
        } else {
            c[DDRSS_CTL_162 / 4] = (c[DDRSS_CTL_162 / 4] & ~0xffff00u) |
                                   v << 8;
        }
    }
    if (tuf) {
        c[DDRSS_INT_STATUS_0 / 4] |= DDRSS_TEMP_CHANGE;
    }
    trace_ti_j7_ddrss_tempchk(i, c[DDRSS_CTL_162 / 4], c[DDRSS_CTL_163 / 4]);
}

/* MR1/2/3/11/22 (MR12/14 too with @all) of frequency copy @copy */
static void ddrss_dram_mrw_copy(TIJ7DdrssState *s, unsigned i, unsigned cs,
                                unsigned copy, bool all)
{
    unsigned n = all ? ARRAY_SIZE(ddrss_mr_fsp) : DDRSS_MR_FSP_CTL;

    if (copy > 2) {
        return;
    }
    for (unsigned k = 0; k < n; k++) {
        ddrss_dram_mrw(s, i, cs, ddrss_mr_fsp[k].mr,
                       ddrss_ctl_byte(s, i, ddrss_mr_fsp[k].pos[cs][copy]));
    }
}

/*
 * The PI's initialisation of the memory (TRM SPRUJ52E 8.2.3.8.1: with
 * PI_DRAM_INIT_EN, PI_139 bit 8, "the PI starts the power-up sequence
 * which includes the SDRAM initialization timing, the SDRAM mode register
 * programming and training", in place of the controller; TI's EVM sets
 * PI_DRAM_INIT_EN and the controller's NO_MRW_INIT). The data are the
 * PI's own words (sheet 79 PI_259-266, PI_275-298: "Data to program into
 * memory mode register x for chip select c for frequency set f"), for the
 * chip selects of PI_CS_MAP (PI_14 3:0). At power-up (none with
 * PI_PWRUP_SREFRESH_EXIT, PI_134 bit 16; the memory's reset values with
 * PI_NO_MRW_INIT, PI_135 bit 16): MR13 = PI_MR13_DATA_c, the boot copy
 * (DFIBUS_BOOT_FREQ, CTL_21 1:0) of MR1/2/3/11/12/14/22/23 into the set
 * point its FSP-WR selects, MR15/16/17/20/32/40. Then, at each of the
 * init's frequency handshakes, as a DFS does (8.2.3.6.10.1.3): MR13 with
 * FSP-WR the set point not in use, the copy changed to into it, FSP-OP
 * switched to it; after the last, MR13 = PI_MR13_DATA_c with FSP-OP and
 * FSP-WR both the set point in use.
 * HW-VERIFY(ddrss): with PI_DRAM_INIT_EN the PI writes the memory's mode registers from its PI_MRx_DATA words (not the controller's MRx_DATA), the boot copy (DFIBUS_BOOT_FREQ) at power-up into the set point PI_MR13_DATA_c bit 6 selects, then the copy of each frequency handshake into the set point not in use, so that after TI's five handshakes (copies 1, 2, 0, 1, 2) set point 1 holds copy 2, set point 0 copy 1, MR13 bits 7:6 = 11b, and FSP_OP_CURRENT/FSP_WR_CURRENT (CTL_192 bits 16/24) read 1; PI chip selects 0 and 1 are ranks 0 and 1 of the first channel (2 and 3 the second channel's, whose devices the model does not keep); TI: TRM 8.2.3.8.1 says the PI does the mode register programming, sheet 79 gives the PI_MRx_DATA fields per chip select and frequency set and CTL_192 "Reports which FSP set the memory is currently using", the order, the set points and the chip select numbering silent; check: U-Boot on the EVM after DDR init: md.l 0x02990300 1 (01010001h expected), then MRR MR13, MR1 of chip 0 (write 01000D00 / 01000100 to 0x02990280, wait for 0x02990494 bit 27, read 0x02990284): MR13 C8h, MR1 F4h (TI's PI_MR1_DATA_F2_0); MR13 single-written with bit 6 clear, MR1 again: F4h (copy 1)
 */
#define DDRSS_CTL_21            0x0054      /* DFIBUS_BOOT_FREQ 1:0 */
#define DDRSS_PI_134            0x2218      /* PI_PWRUP_SREFRESH_EXIT 16 */
#define DDRSS_PI_PWRUP_SREFRESH_EXIT (1u << 16)
#define DDRSS_PI_NO_MRW_INIT    (1u << 16)  /* PI_135 */
#define DDRSS_PI_139            0x222c      /* PI_DRAM_INIT_EN 8 */
#define DDRSS_PI_DRAM_INIT_EN   (1u << 8)
/*
 * PI_MR13/15/16/17/20/32/40_DATA_c: seven bytes per chip select in a row
 * from PI_259 bits 31:24; PI_MRx_DATA_F<f>_<c>: MR1/2/3/11 in the bytes of
 * PI_(275 + 6 c + 2 f), MR12/14/22/23 in the next word (sheet 79)
 */
#define DDRSS_PI_WORD(n)        (0x800 + (n))
#define DDRSS_PI_MR_ONE_BYTE    (DDRSS_PI_WORD(259) * 4 + 3)
static const uint8_t ddrss_pi_mr_one[] = { 13, 15, 16, 17, 20, 32, 40 };
static const uint8_t ddrss_pi_mr_fsp[] = { 1, 2, 3, 11, 12, 14, 22, 23 };

/* byte @b of controller @i's cfg space (CTL, PI, PHY) */
static uint8_t ddrss_cfg_byte(TIJ7DdrssState *s, unsigned i, unsigned b)
{
    return s->cfg[i][b / 4] >> (8 * (b % 4));
}

static uint8_t ddrss_pi_mr_one_val(TIJ7DdrssState *s, unsigned i,
                                   unsigned cs, unsigned k)
{
    return ddrss_cfg_byte(s, i, DDRSS_PI_MR_ONE_BYTE +
                                cs * ARRAY_SIZE(ddrss_pi_mr_one) + k);
}

/* PI_MRx_DATA_F<copy>_<cs> of MR1/2/3/11/12/14/22/23 into the memory */
static void ddrss_pi_mr_copy(TIJ7DdrssState *s, unsigned i, unsigned cs,
                             unsigned copy)
{
    if (copy > 2) {
        return;
    }
    for (unsigned k = 0; k < ARRAY_SIZE(ddrss_pi_mr_fsp); k++) {
        unsigned w = DDRSS_PI_WORD(275 + 6 * cs + 2 * copy + k / 4);

        ddrss_dram_mrw(s, i, cs, ddrss_pi_mr_fsp[k],
                       ddrss_cfg_byte(s, i, w * 4 + k % 4));
    }
}

static void ddrss_pi_dram_init(TIJ7DdrssState *s, unsigned i)
{
    uint32_t *c = s->cfg[i];
    uint32_t cs_map = c[DDRSS_PI_14 / 4] & 0xf;
    unsigned n = s->fhs_done[i];

    if (c[DDRSS_PI_134 / 4] & DDRSS_PI_PWRUP_SREFRESH_EXIT) {
        return;
    }
    memset(s->dram_mr[i], 0, sizeof(s->dram_mr[i]));
    s->dram_tuf[i] = 0;
    if (c[DDRSS_PI_135 / 4] & DDRSS_PI_NO_MRW_INIT) {
        return;
    }
    for (unsigned cs = 0; cs < 2; cs++) {
        uint8_t mr13 = ddrss_pi_mr_one_val(s, i, cs, 0);
        bool op = mr13 & DDRSS_MR13_FSP_OP;

        if (!(cs_map & (1u << cs))) {
            continue;
        }
        ddrss_dram_mrw(s, i, cs, 13, mr13);
        ddrss_pi_mr_copy(s, i, cs, c[DDRSS_CTL_21 / 4] & 3);
        for (unsigned k = 1; k < ARRAY_SIZE(ddrss_pi_mr_one); k++) {
            ddrss_dram_mrw(s, i, cs, ddrss_pi_mr_one[k],
                           ddrss_pi_mr_one_val(s, i, cs, k));
        }
        mr13 &= ~(DDRSS_MR13_FSP_WR | DDRSS_MR13_FSP_OP);
        for (unsigned h = 0; h < n; h++) {
            ddrss_dram_mrw(s, i, cs, 13, mr13 | (op ? DDRSS_MR13_FSP_OP :
                                                      DDRSS_MR13_FSP_WR));
            ddrss_pi_mr_copy(s, i, cs, h < ARRAY_SIZE(ddrss_fhs_type) ?
                                       ddrss_fhs_type[h] : 2);
            op = !op;
        }
        if (n) {
            ddrss_dram_mrw(s, i, cs, 13, mr13 | (op ? DDRSS_MR13_FSP_WR |
                                                      DDRSS_MR13_FSP_OP : 0));
        }
    }
}

/*
 * FSP_OP_CURRENT / FSP_WR_CURRENT (CTL_192 16/24: "Reports which FSP set
 * the memory is currently using" / "will target with write commands")
 * from MR13 of the first chip select of CS_MAP, at the end of the init
 */
static void ddrss_fsp_report(TIJ7DdrssState *s, unsigned i)
{
    uint32_t *c = s->cfg[i];
    unsigned cs = ((c[DDRSS_CTL_278 / 4] >> 16) & 3) == 2 ? 1 : 0;
    uint8_t mr13 = s->dram_mr[i][cs * 128 + 13];

    c[DDRSS_CTL_192 / 4] &= ~(DDRSS_FSP_OP_CURRENT | DDRSS_FSP_WR_CURRENT);
    c[DDRSS_CTL_192 / 4] |= (mr13 & DDRSS_MR13_FSP_OP ?
                             DDRSS_FSP_OP_CURRENT : 0) |
                            (mr13 & DDRSS_MR13_FSP_WR ?
                             DDRSS_FSP_WR_CURRENT : 0);
}

/* The init's mode register writes (see above), at its end */
static void ddrss_dram_init(TIJ7DdrssState *s, unsigned i)
{
    uint32_t *c = s->cfg[i];
    uint32_t cs_map = (c[DDRSS_CTL_278 / 4] >> 16) & 3;
    unsigned copy = (c[DDRSS_CTL_20 / 4] >> 24) & 3;
    bool all = !(c[DDRSS_CTL_191 / 4] & DDRSS_FSP_PHY_UPDATE_MRW);

    if (c[DDRSS_PI_139 / 4] & DDRSS_PI_DRAM_INIT_EN) {
        ddrss_pi_dram_init(s, i);
        return;
    }
    if (c[DDRSS_CTL_88 / 4] & DDRSS_PWRUP_SREFRESH_EXIT) {
        return;
    }
    memset(s->dram_mr[i], 0, sizeof(s->dram_mr[i]));
    s->dram_tuf[i] = 0;
    if (c[DDRSS_CTL_19 / 4] & DDRSS_NO_MRW_INIT) {
        return;
    }
    for (unsigned cs = 0; cs < 2; cs++) {
        if (!(cs_map & (1u << cs))) {
            continue;
        }
        ddrss_dram_mrw(s, i, cs, 13, ddrss_ctl_byte(s, i, ddrss_mr13_pos[cs]));
        ddrss_dram_mrw_copy(s, i, cs, copy, all);
        ddrss_dram_mrw(s, i, cs, 16, ddrss_ctl_byte(s, i, ddrss_mr16_pos[cs]));
        ddrss_dram_mrw(s, i, cs, 17, ddrss_ctl_byte(s, i, ddrss_mr17_pos[cs]));
        ddrss_dram_mrw(s, i, cs, 23, c[DDRSS_CTL_190 / 4] & 0xff);
    }
}

/*
 * WRITE_MODEREG with its trigger bit 25 (see above); returns MRW_STATUS
 * (CTL_160 7:0, sheet 79: "Bit [0] set indicates a WRITE_MODEREG parameter
 * programming error"): bit 0 for a chip select (15:8, bit 24 clear) the
 * controller does not have, nothing written.
 * HW-VERIFY(ddrss): MRW_STATUS is the outcome of the last WRITE_MODEREG, 0 after one that wrote, bit 0 alone after one with bit 24 clear and a chip select above 1 in bits 15:8 (the controller has chip selects 0 and 1, CS_MAP 17:16), which writes no mode register, counts no Mode Register Write command (PERF_CNT_SEL 7h) and still sets MR_WRITE_DONE (INT_STATUS_1 bit 2); a chip select of 0 or 1 outside CS_MAP is no error; bits 1 (PASR), 3 (self-refresh / deep power-down) and 4 (MR3/MR11 during tZQCAL) never set (no PASR, no self-refresh entry and no tZQCAL in the model); TI: sheet 79 CTL_160 gives the bit meanings, what a programming error is, when the bits clear and whether the done bit sets silent; check: U-Boot on the EVM after DDR init: mw.l 0x0299027C 0x02800201 (single write of MR1 to chip select 2), md.l 0x02990280 1 (bits 7:0 = 01h), md.l 0x02990498 1 (bit 2); then mw.l 0x0299027C 0x02800001 with MRSINGLE_DATA_0 as MR1 reads and md.l 0x02990280 1 (bits 7:0 = 00h)
 */
#define DDRSS_MRW_STATUS_PROG   (1u << 0)
static uint32_t ddrss_write_modereg(TIJ7DdrssState *s, unsigned i, uint32_t v)
{
    uint32_t *c = s->cfg[i];
    unsigned chips = v & DDRSS_WRITE_MODEREG_ALL ?
                     (c[DDRSS_CTL_278 / 4] >> 16) & 3 :
                     ((v >> 8) & 0xff) < 2 ? 1u << ((v >> 8) & 0xff) : 0;
    uint32_t fsp = c[DDRSS_CTL_192 / 4];

    if (!(v & DDRSS_WRITE_MODEREG_ALL) && ((v >> 8) & 0xff) > 1) {
        return DDRSS_MRW_STATUS_PROG;
    }
    for (unsigned cs = 0; cs < 2; cs++) {
        if (!(chips & (1u << cs))) {
            continue;
        }
        if (v & DDRSS_WRITE_MODEREG_FSP) {
            uint8_t mr13 = ddrss_ctl_byte(s, i, ddrss_mr13_pos[cs]) &
                           ~(DDRSS_MR13_FSP_WR | DDRSS_MR13_FSP_OP);

            mr13 |= fsp & DDRSS_FSP_WR_CURRENT ? DDRSS_MR13_FSP_WR : 0;
            mr13 |= fsp & DDRSS_FSP_OP_CURRENT ? DDRSS_MR13_FSP_OP : 0;
            ddrss_dram_mrw(s, i, cs, 13, mr13);
            ddrss_dram_mrw_copy(s, i, cs, c[DDRSS_CTL_164 / 4] & 3,
                                !(c[DDRSS_CTL_191 / 4] &
                                  DDRSS_FSP_PHY_UPDATE_MRW));
        } else if (v & DDRSS_WRITE_MODEREG_ONE) {
            ddrss_dram_mrw(s, i, cs, v & 0xff,
                           ddrss_ctl_byte(s, i, ddrss_mrsingle_pos[cs]));
        }
    }
    if (!(v & (DDRSS_WRITE_MODEREG_FSP | DDRSS_WRITE_MODEREG_ONE)) &&
        (v & DDRSS_WRITE_MODEREG_SETS)) {
        ddrss_unimp(s, i, UNIMP_MRW, "WRITE_MODEREG: the mode register "
                    "groups of bits 22:16 are done without writing a value");
    }
    return 0;
}

/*
 * The memory's side of a hardware DFS (TRM SPRUJ52E 8.2.3.6.10.1.3), set
 * point @op being the new FSP_OP_CURRENT and @copy the frequency copy
 * changed to: MR13 = MR13_DATA_c with FSP-WR the new set point (the
 * opposite of the old FSP-OP), the copy's MR1/2/3/11/22 (MR12/14 with
 * FSP_PHY_UPDATE_MRW clear) into it, then MR13 with FSP-OP toggled and
 * VRCG (bit 3) set, and a last MR13 with VRCG clear.
 * HW-VERIFY(ddrss): the frequency set point registers a DFS writes are those of the frequency copy changed to (CURRENT_REG_COPY), MR12/14 only with FSP_PHY_UPDATE_MRW clear, to every chip select in CS_MAP, and MR13 ends as MR13_DATA_c with bits 7 and 6 both the new set point and bit 3 (VRCG) clear; TI: TRM 8.2.3.6.10.1.3 gives the three MR13 writes and "mode register writes to all the other FSP mode registers", the copy and the chip selects silent; check: U-Boot on the EVM after DDR init with DFS_ENABLE (0x02990254 bit 24): a processor initiated change to copy 1 (see ddrss_fsp_switch()), then MR13 and MR1 reads (01000D00 / 01000100 to 0x02990280, data at 0x02990284): MR13 bits 7:6 equal, MR1 = MR1_DATA_F1_0
 */
static void ddrss_dram_dfs(TIJ7DdrssState *s, unsigned i, bool op,
                           unsigned copy)
{
    uint32_t *c = s->cfg[i];
    uint32_t cs_map = (c[DDRSS_CTL_278 / 4] >> 16) & 3;
    bool all = !(c[DDRSS_CTL_191 / 4] & DDRSS_FSP_PHY_UPDATE_MRW);

    for (unsigned cs = 0; cs < 2; cs++) {
        uint8_t mr13 = ddrss_ctl_byte(s, i, ddrss_mr13_pos[cs]) &
                       ~(DDRSS_MR13_FSP_WR | DDRSS_MR13_FSP_OP |
                         DDRSS_MR13_VRCG);

        if (!(cs_map & (1u << cs))) {
            continue;
        }
        ddrss_dram_mrw(s, i, cs, 13, mr13 | (op ? DDRSS_MR13_FSP_WR : 0) |
                                     (op ? 0 : DDRSS_MR13_FSP_OP));
        ddrss_dram_mrw_copy(s, i, cs, copy, all);
        ddrss_dram_mrw(s, i, cs, 13, mr13 | DDRSS_MR13_VRCG |
                       (op ? DDRSS_MR13_FSP_WR | DDRSS_MR13_FSP_OP : 0));
        ddrss_dram_mrw(s, i, cs, 13, mr13 |
                       (op ? DDRSS_MR13_FSP_WR | DDRSS_MR13_FSP_OP : 0));
    }
}

/* Mode register write/read triggers (WRITE_MODEREG, READ_MODEREG). */
static void ddrss_moderegs(TIJ7DdrssState *s, unsigned i, hwaddr addr)
{
    uint32_t *c = s->cfg[i];

    if (addr == DDRSS_CTL_159 && (c[addr / 4] & DDRSS_WRITE_MODEREG_GO)) {
        uint32_t st;

        c[addr / 4] &= ~DDRSS_WRITE_MODEREG_GO;
        st = ddrss_write_modereg(s, i, c[addr / 4]);
        c[DDRSS_CTL_160 / 4] = (c[DDRSS_CTL_160 / 4] & ~0xffu) | st;
        c[DDRSS_INT_STATUS_1 / 4] |= DDRSS_MR_WRITE_DONE_1;
        if (!st) {
            ddrss_perf(s, i, 7);    /* PERF_MRW */
        }
    } else if (addr == DDRSS_CTL_160 &&
               (c[addr / 4] & DDRSS_READ_MODEREG_GO)) {
        uint32_t mr = (c[addr / 4] >> 8) & 0xff;
        uint32_t cs = (c[addr / 4] >> 16) & 0xff;

        c[addr / 4] &= ~DDRSS_READ_MODEREG_GO;
        /* HW-VERIFY(boot): a mode register read through READ_MODEREG (DENALI_CTL_160 bit 24) answers at once (MR_READ_DONE, INT_STATUS_0 bit 27) with PERIPHERAL_MRR_DATA_0 (DENALI_CTL_161) = chip select << 8 | data, the data being the memory's value (ddrss_dram_mrr(): 03h for MR4, the last value written for a writable register, 00h for the others), as if no byte lanes were swapped; TI: sheet 79 gives the fields; the data are the memory device's (JEDEC LPDDR4 mode registers) and TRM 8.2.3.6.10.4 says a byte lane swap shows in mode register reads; check: under JTAG in the R5 SPL after DDR init: write 01000500 (MR5, chip 0) to 0x02990280, wait for 0x02990494 bit 27, read 0x02990284: a real LPDDR4 returns its manufacturer ID (FFh for Micron), not 00h; MR4 (write 01000400): 03h at normal temperature means the model's MR4 choice is right */
        c[DDRSS_CTL_161 / 4] = (cs << 8) | ddrss_dram_mrr(s, i, cs, mr);
        c[DDRSS_INT_STATUS_0 / 4] |= DDRSS_MR_READ_DONE;
        ddrss_perf(s, i, 6);    /* PERF_MRR */
    }
}

/*
 * Software leveling requests (W fields of sheet 79; returns the request
 * bits of the register at @addr): the controller's give
 * LEVELING_DONE (INT_STATUS_0 bit 25), the PI's LVL_DONE (PI_INT_STATUS
 * bit 14); bit numbers from TI U-Boot j721e/lpddr4_j721e_if.h
 * (LPDDR4_INTR_LEVELING_DONE, LPDDR4_INTR_PHY_INDEP_LVL_DONE_BIT).
 * HW-VERIFY(ddrss): a write of 1 to WRLVL_REQ (CTL_328 bit 24), RDLVL_GATE_REQ/RDLVL_REQ (CTL_339 bits 24/16) or CALVL_REQ (CTL_359 bit 0) completes that leveling at once and sets INT_STATUS_0 bit 25 (LEVELING_DONE), and one to PI_SEQUENTIAL_LVL_REQ (PI_25 bit 16), PI_WRLVL_REQ (PI_26 bit 24), PI_RDLVL_GATE_REQ/PI_RDLVL_REQ (PI_34 bits 8/0), PI_CALVL_REQ (PI_53 bit 16) or PI_WDQLVL_REQ (PI_68 bit 0) sets PI_INT_STATUS bit 14 (LVL_DONE), whether or not the init is done, always passing (no error bit, the PHY observation words unchanged), and the request bits read 0; TI: sheet 79 gives the request fields as W without their effect, the done bits are TI U-Boot's enum names (j721e/lpddr4_j721e_if.h), the time, the state the controller must be in and the CS selection (CALVL_CS, PI_RDLVL_CS ...) silent; check: U-Boot on the EVM after DDR init (code and data in on-chip SRAM): mw.l 0x029904A4 0xffffffff, mw.l 0x0299049C 0x02000000, mw.l 0x02990520 0x01000000, then md.l 0x02990494 1: bit 25 set; PI: mw.l 0x02992140 0x4000, mw.l 0x02992068 0x01000000 (keeping its R/W fields), md.l 0x0299213C 1: bit 14 set
 */
static uint32_t ddrss_lvl_req(TIJ7DdrssState *s, unsigned i, hwaddr addr,
                              uint32_t val)
{
    uint32_t *c = s->cfg[i];
    uint32_t ctl = 0, pi = 0;

    switch (addr) {
    case DDRSS_CTL_328:
        ctl = 1u << 24;
        break;
    case DDRSS_CTL_339:
        ctl = (1u << 24) | (1u << 16);
        break;
    case DDRSS_CTL_359:
        ctl = 1u << 0;
        break;
    case DDRSS_PI_25:
    case DDRSS_PI_53:
        pi = 1u << 16;
        break;
    case DDRSS_PI_26:
        pi = 1u << 24;
        break;
    case DDRSS_PI_34:
        pi = (1u << 8) | (1u << 0);
        break;
    case DDRSS_PI_68:
        pi = 1u << 0;
        break;
    }
    if (val & ctl) {
        c[DDRSS_INT_STATUS_0 / 4] |= DDRSS_LEVELING_DONE;
    }
    if (val & pi) {
        c[DDRSS_PI_INT_STATUS / 4] |= DDRSS_PI_LVL_DONE;
    }
    if (val & (ctl | pi)) {
        trace_ti_j7_ddrss_lvl_req(i, addr, val & (ctl | pi));
    }
    return ctl | pi;
}

/*
 * Requests of the controller and the PI that end at once (sheet 79 field
 * texts; INT_STATUS and PI_INT_STATUS bit numbers from TI U-Boot
 * j721e/lpddr4_j721e_if.h): returns the bits of the register at @addr
 * that are requests, @old being its value before the write.
 * - CTL_59 AREFRESH, CTL_289 CTRLUPD_REQ: accepted; AREF_STATUS and
 *   CONTROLLER_BUSY read 0 (no refresh violation, no command pending);
 *   an AREFRESH counts one Auto Refresh command (PERF_CNT_SEL 9h).
 * - CTL_264 ZQ_REQ (1-5, 8): the ZQ command runs at once, ZQ_REQ_PENDING
 *   reads 0, ZQ_STATUS_LOG stays 0 (none terminated); ZQ Long (2) and ZQ
 *   Short (1) count one ZQ Calib Long / Short command (PERF_CNT_SEL Ah /
 *   Bh).
 * HW-VERIFY(ddrss): a software AREFRESH adds 1 to a performance counter selecting 9h (Auto Refresh) whatever CS_MAP holds, a ZQ_REQ of 2 adds 1 to one selecting Ah (ZQ Calib Long) and of 1 to one selecting Bh (ZQ Calib Short), ZQ Start, Latch, Init and Reset (3, 4, 5, 8) count under neither, and the controller's own periodic refreshes and ZQ calibrations, which the model does not make, add nothing; TI: sheet 79 PERF_CNT_SEL_REG (100h) names the statistics, CTL_59 AREFRESH "Initiate auto-refresh", CTL_264 ZQ_REQ 1 ZQCS, 2 ZQCL; one count per chip select or per request, and which LPDDR4 ZQ commands are "Long" and "Short", silent; check: U-Boot on the EVM after DDR init: mw.l 0x02980100 0x0b0a0909 (PERF_CNT_SEL: counters 1-2 Auto Refresh, 3 ZQCL, 4 ZQCS), md.l 0x02980104 4, mw.l 0x029900EC 1 (AREFRESH), md.l 0x02980104 4 again: counter 1 up by about the periodic refreshes plus 1 (2 with two ranks would mean one count per chip select); mw.l 0x02990420 (md value | 0x20000) (ZQ_REQ 2): counter 3 up by 1
 * - CTL_221 ECC_SCRUB_START: with ECC_ENABLE (CTL_206 17:16) not 0 the
 *   scrub is done, INT_STATUS_0 bit 6 ECC_SCRUB_DONE; ECC_SCRUB_IN_PROGRESS
 *   (CTL_222 bit 0) reads 0.
 * - CTL_278 INHIBIT_DRAM_CMD written to a new value other than 0: the
 *   queue holds no command of the inhibited types, INT_STATUS_1 bit 3
 *   (interrupt 35 INHIBIT_DRAM_DONE).
 * - Software leveling, controller (CTL_326/327) and PI (PI_17, PI_20-25):
 *   SWLVL_START / SWLVL_LOAD (with SW_LEVELING_MODE not 0 for the
 *   controller) and the PI's slice and SM2 commands set SWLVL_OP_DONE;
 *   SWLVL_EXIT clears it and sets LEVELING_DONE (INT_STATUS_0 bit 25) or
 *   the PI's LVL_DONE (PI_INT_STATUS bit 14); the responses read 0.
 * - PI_94 PI_BIST_GO (R/W) set: PI_BIST_RESULT passes for the checks
 *   PI_BIST_DATA_CHECK (PI_94 bit 24) and PI_BIST_ADDR_CHECK (PI_95 bit 0)
 *   enable, PI_INT_STATUS bit 15 BIST_DONE; memory not touched.
 * - PI_135 PI_SREF_ENTRY_REQ: PI_DATA_RETENTION (PI_17 bit 0) reads 1
 *   until the next START.
 * - PHY SC_PHY_SNAP_OBS_REGS_0-3, SC_PHY_ADR_SNAP_OBS_REGS_0,
 *   PHY_ADRCTL_SNAP_OBS_REGS, SC_PHY_PLL_SPO_CAL_SNAP_OBS: accepted; the
 *   observation words already hold what a snapshot shows (see
 *   ddrss_train_obs_bits), as TI U-Boot lpddr4.c lpddr4_getdebuginitinfo()
 *   expects after its snapshot request.
 * HW-VERIFY(ddrss): these requests end at once and always pass: ZQ_REQ_PENDING and ECC_SCRUB_IN_PROGRESS never read 1, a ZQ request of another value than 1-5 or 8 does nothing, ECC_SCRUB_START with ECC_ENABLE 0 does nothing, a software leveling step sets SWLVL_OP_DONE at once with every response 0 and SWLVL_EXIT raises the leveling done bit (25 / PI 14), PI_BIST_GO acts on its 0 to 1 edge and stays 1 until written 0, PI_DATA_RETENTION stays 1 from PI_SREF_ENTRY_REQ until START, INHIBIT_DRAM_DONE is raised by each write that changes INHIBIT_DRAM_CMD to a value other than 0; TI: sheet 79 gives the fields and their one-line meaning, TI U-Boot lpddr4_j721e_if.h the interrupt numbers 6, 25, 35 and PI 14, 15; the times, the response values, the conditions and when the R bits clear are silent; check: U-Boot on the EVM after DDR init (code in on-chip SRAM): mw.l 0x0299049C 0xffffffff, mw.l 0x029904A0 0xfff, then mw.l 0x02990458 (md value | 0x100), md.l 0x02990498 1 (bit 3); mw.l 0x02990420 (md value | 0x10000), md.l 0x02990420 1 (bit 24 0); mw.l 0x0299221C 1, md.l 0x02992044 1 (bit 0); mw.l 0x02992184 1, mw.l 0x02992178 (md value | 0x01000001), md.l 0x02992178 1 (bits 9:8 = 3) and md.l 0x0299213C 1 (bit 15)
 */
static uint32_t ddrss_trigger(TIJ7DdrssState *s, unsigned i, hwaddr addr,
                              uint32_t old, uint32_t val)
{
    uint32_t *c = s->cfg[i];
    uint32_t req = 0, zq;

    switch (addr) {
    case DDRSS_CTL_59:
        req = 1u << 0;
        if (val & req) {
            ddrss_perf(s, i, 9);    /* PERF_AREF */
        }
        break;
    case DDRSS_CTL_289:
        req = 1u << 16;
        break;
    case DDRSS_CTL_264:
        req = 0xfu << 16;
        zq = (val >> 16) & 0xf;
        if (!(zq == 8 || (zq >= 1 && zq <= 5))) {
            val &= ~req;
        } else if (zq <= 2) {
            ddrss_perf(s, i, zq == 2 ? 0xa : 0xb);  /* ZQCL, ZQCS */
        }
        break;
    case DDRSS_CTL_221:
        req = 1u << 24;
        if ((val & req) && (c[DDRSS_CTL_206 / 4] & (3u << 16))) {
            c[DDRSS_INT_STATUS_0 / 4] |= DDRSS_ECC_SCRUB_DONE;
        }
        break;
    case DDRSS_CTL_278:
        if ((c[addr / 4] & DDRSS_INHIBIT_DRAM_CMD) &&
            ((c[addr / 4] ^ old) & DDRSS_INHIBIT_DRAM_CMD)) {
            c[DDRSS_INT_STATUS_1 / 4] |= DDRSS_INHIBIT_DRAM_DONE_1;
            trace_ti_j7_ddrss_trigger(i, addr, c[addr / 4] &
                                      DDRSS_INHIBIT_DRAM_CMD);
        }
        return 0;
    case DDRSS_CTL_326:
        req = (1u << 24) | (1u << 16);
        if ((val & req) && (c[addr / 4] & DDRSS_SW_LEVELING_MODE)) {
            c[DDRSS_CTL_327 / 4] |= DDRSS_SWLVL_OP_DONE;
        }
        break;
    case DDRSS_CTL_327:
        req = 1u << 0;
        if (val & req) {
            c[addr / 4] &= ~DDRSS_SWLVL_OP_DONE;
            c[DDRSS_INT_STATUS_0 / 4] |= DDRSS_LEVELING_DONE;
        }
        break;
    case DDRSS_PI_17:
        req = 1u << 8;              /* PI_SWLVL_LOAD */
        if (val & req) {
            c[addr / 4] |= DDRSS_PI_SWLVL_OP_DONE;
        }
        break;
    case DDRSS_PI_20:
        req = (1u << 24) | (1u << 16) | (1u << 8);
        if (val & (1u << 16)) {     /* PI_SWLVL_EXIT */
            c[DDRSS_PI_17 / 4] &= ~DDRSS_PI_SWLVL_OP_DONE;
            c[DDRSS_PI_INT_STATUS / 4] |= DDRSS_PI_LVL_DONE;
        } else if (val & req) {     /* PI_SWLVL_START, _WR_SLICE_0 */
            c[DDRSS_PI_17 / 4] |= DDRSS_PI_SWLVL_OP_DONE;
        }
        break;
    case DDRSS_PI_20 + 4 ... DDRSS_PI_24:
        /* _WR_SLICE_n 24, _VREF_UPDATE_SLICE_n 8, _RD_SLICE_n 0, SM2 */
        req = (1u << 24) | (1u << 8) | (1u << 0);
        if (val & req) {
            c[DDRSS_PI_17 / 4] |= DDRSS_PI_SWLVL_OP_DONE;
        }
        break;
    case DDRSS_PI_25:
        req = (1u << 8) | (1u << 0); /* PI_SWLVL_SM2_RD, _SM2_WR */
        if (val & req) {
            c[DDRSS_PI_17 / 4] |= DDRSS_PI_SWLVL_OP_DONE;
        }
        break;
    case DDRSS_PI_94:
        if (c[addr / 4] & ~old & 1) {
            uint32_t res = (c[addr / 4] & (1u << 24) ? 1 : 0) |
                           (c[DDRSS_PI_95 / 4] & 1 ? 2 : 0);

            c[addr / 4] = (c[addr / 4] & ~(3u << 8)) | res << 8;
            c[DDRSS_PI_INT_STATUS / 4] |= DDRSS_PI_BIST_DONE;
            trace_ti_j7_ddrss_trigger(i, addr, 1);
        }
        return 0;
    case DDRSS_PI_135:
        req = 1u << 0;
        if (val & req) {
            c[DDRSS_PI_17 / 4] |= DDRSS_PI_DATA_RETENTION;
        }
        break;
    case DDRSS_PHY(13):
    case DDRSS_PHY(269):
    case DDRSS_PHY(525):
    case DDRSS_PHY(781):
        req = 1u << 24;             /* SC_PHY_SNAP_OBS_REGS_s */
        break;
    case DDRSS_PHY(1028):
        req = 1u << 16;             /* SC_PHY_ADR_SNAP_OBS_REGS_0 */
        break;
    case DDRSS_PHY(1294):
        req = 1u << 8;              /* PHY_ADRCTL_SNAP_OBS_REGS */
        break;
    case DDRSS_PHY(1310):
        req = 3u << 24;             /* SC_PHY_PLL_SPO_CAL_SNAP_OBS */
        break;
    case DDRSS_PHY_1330:
        req = DDRSS_PHY_CAL_START | DDRSS_PHY_CAL_CLEAR;
        if (val & DDRSS_PHY_CAL_CLEAR) {
            ddrss_io_cal(s, i, false);
        }
        if (val & DDRSS_PHY_CAL_START) {
            ddrss_io_cal(s, i, true);
        }
        break;
    case DDRSS_PHY(66):
    case DDRSS_PHY(322):
    case DDRSS_PHY(578):
    case DDRSS_PHY(834):
        req = DDRSS_SC_PHY_RX_CAL_START;
        if (val & req) {
            c[(addr + DDRSS_PHY(74) - DDRSS_PHY(66)) / 4] |= DDRSS_RX_CAL_DONE;
        }
        break;
    default:
        return 0;
    }
    if (val & req) {
        trace_ti_j7_ddrss_trigger(i, addr, val & req);
    }
    return req;
}

/* The sheet's access: R/W stored, W1TS sets, W1TC clears, others kept. */
static uint32_t ddrss_apply(const DdrssReg *r, uint32_t old, uint32_t val)
{
    if (!r) {
        return val;
    }
    return (((old & ~r->rw) | (val & r->rw)) | (val & r->w1ts)) &
           ~(val & r->w1tc);
}

/*
 * Frequency set and chip select copies of PHY fields (TRM SPRUJ52E
 * 8.2.3.7.6, 8.2.3.7.7, Tables 8-17 and 8-18; ti-j7-ddrss-freq.c.inc):
 * a read returns the copy PHY_FREQ_SEL_INDEX (PHY_1281 17:16) and, for
 * the fields of Table 8-18, PHY_PER_CS_TRAINING_INDEX_s (PHY_(6 + 256 s)
 * bit 0) select; a write goes to that copy, or to all frequency sets with
 * PHY_FREQ_SEL_MULTICAST_EN (PHY_1281 bit 8) and to both chip selects
 * with PHY_PER_CS_TRAINING_MULTICAST_EN_s (PHY_(5 + 256 s) bit 24).
 * HW-VERIFY(ddrss): PHY_FREQ_SEL_INDEX = 3 selects a fourth copy of its own (the model keeps four); TI: TRM 8.2.3.7.6 and sheet 79 PHY_1281 give a 2-bit index and three frequency sets (F0-F2), index 3 silent; check: U-Boot on the EVM after DDR init, on a field training does not use: mw.l 0x0299540C 0x00030000 (PHY_1281: index 3, multicast off), write and read back PHY_1410 (0x02995608), then index 0-2 and read it again: a value seen only at index 3 means a fourth copy
 */
typedef struct {
    uint16_t phy;
    uint32_t freq, cs;
} DdrssFsReg;

static const DdrssFsReg ddrss_fs_regs[] = {
#include "ti-j7-ddrss-freq.c.inc"
};
QEMU_BUILD_BUG_ON(ARRAY_SIZE(ddrss_fs_regs) > TI_J7_DDRSS_FS_REGS);

/* index + 1 into ddrss_fs_regs per word of the cfg region */
static uint16_t ddrss_fs_idx[TI_J7_DDRSS_CFG_SIZE / 4];

static unsigned ddrss_fs_sel(const uint32_t *c)
{
    return (c[DDRSS_PHY_FREQ_SEL_CTRL / 4] >> 16) & 3;
}

/* the chip select index of the data slice PHY register @phy is in */
static unsigned ddrss_cs_sel(const uint32_t *c, unsigned phy)
{
    return phy < 1024 ? c[DDRSS_PHY(6 + (phy & ~255u)) / 4] & 1 : 0;
}

static uint32_t ddrss_cfg_view(TIJ7DdrssState *s, unsigned i, hwaddr addr)
{
    const uint32_t *c = s->cfg[i];
    uint32_t v = c[addr / 4];
    unsigned k = ddrss_fs_idx[addr / 4];

    if (k) {
        const DdrssFsReg *f = &ddrss_fs_regs[k - 1];
        unsigned copy = ddrss_fs_sel(c) * 2 + ddrss_cs_sel(c, f->phy);

        v = (v & ~f->freq) |
            (s->phy_fs[i][(k - 1) * TI_J7_DDRSS_FS_COPIES + copy] & f->freq);
    }
    if (addr == DDRSS_INT_STATUS_1) {
        /*
         * INT_STATUS bit 44, the logical OR of the others: sheet 79 gives
         * INT_STATUS_1 and INT_MASK_1 13 bits and INT_ACK_1 12; TI U-Boot
         * lpddr4_j721e_if.h names interrupt 44 LPDDR4_INTR_LOR_BITS.
         * HW-VERIFY(ddrss): INT_STATUS_1 bit 12 reads 1 while any other INT_STATUS bit is set and does not by itself drive the CONTROLLER interrupt (the line is the OR of the other bits that INT_MASK leaves unmasked); TI: sheet 79 CTL_294 INT_STATUS_1 12:0, CTL_296 INT_ACK_1 11:0, CTL_298 INT_MASK_1 12:0, the meaning of bit 12 and of its mask bit silent (TI U-Boot's enum calls it LPDDR4_INTR_LOR_BITS; the EVM's dtsi leaves mask bit 12 clear and every other set); check: U-Boot on the EVM after DDR init: md.l 0x02990494 2 (INT_STATUS_0/1: bit 12 of the second word set while the first is non-zero), then md.l 0x029904A4 2 (INT_MASK) and whether GIC SPI 248 is pending (GICD_ISPENDR7 0x0180021C bit 24): pending with only mask bit 12 clear means the OR bit drives the line, against the model
         */
        v &= 0xfff;
        if (c[DDRSS_INT_STATUS_0 / 4] || v) {
            v |= 1u << 12;
        }
    }
    return v;
}

/* Store the frequency set fields of a written PHY word in their copies */
static void ddrss_fs_store(TIJ7DdrssState *s, unsigned i, hwaddr addr,
                           uint32_t val)
{
    const uint32_t *c = s->cfg[i];
    unsigned k = ddrss_fs_idx[addr / 4];
    const DdrssFsReg *f;
    unsigned fsel, cs;
    bool fmc, csmc;
    uint32_t *copies;

    if (!k) {
        return;
    }
    f = &ddrss_fs_regs[k - 1];
    copies = &s->phy_fs[i][(k - 1) * TI_J7_DDRSS_FS_COPIES];
    fsel = ddrss_fs_sel(c);
    fmc = c[DDRSS_PHY_FREQ_SEL_CTRL / 4] & DDRSS_PHY_FREQ_SEL_MULTICAST;
    cs = ddrss_cs_sel(c, f->phy);
    csmc = f->phy < 1024 &&
           (c[DDRSS_PHY(5 + (f->phy & ~255u)) / 4] & (1u << 24));
    for (unsigned fs = 0; fs < 4; fs++) {
        if (!fmc && fs != fsel) {
            continue;
        }
        for (unsigned n = 0; n < 2; n++) {
            /* fields of Table 8-17 only have one copy per frequency set */
            uint32_t m = f->freq & ~f->cs;

            if (csmc || n == cs) {
                m |= f->cs;
            }
            copies[fs * 2 + n] = (copies[fs * 2 + n] & ~m) | (val & m);
        }
    }
}

/* A write to cfg word @addr with the sheet's access, as from the bus */
static void ddrss_cfg_store(TIJ7DdrssState *s, unsigned i, hwaddr addr,
                            uint32_t val)
{
    uint32_t *c = s->cfg[i];

    c[addr / 4] = ddrss_apply(ddrss_reg(REG_CTL, addr),
                              ddrss_cfg_view(s, i, addr), val);
    ddrss_fs_store(s, i, addr, c[addr / 4]);
}

/*
 * A processor initiated frequency change with DFS_ENABLE (CTL_149 bit 24)
 * on LPDDR4 is a hardware DFS (TRM SPRUJ52E 8.2.3.6.10.1.3): the memory
 * changes to the other frequency set point, so FSP_OP_CURRENT (CTL_192
 * bit 16) toggles and FSP_WR_CURRENT (bit 24) is its opposite, and
 * "the DFS operation will update the FSP mode registers and the
 * FSP_STATUS bit once it is complete" (bit 8); INT_STATUS_1 bit 7
 * (interrupt 39, LPDDR4_INTR_DFS_DONE in TI U-Boot lpddr4_j721e_if.h).
 * HW-VERIFY(ddrss): every processor initiated change with DFS_ENABLE on an LPDDR4 controller toggles FSP_OP_CURRENT, sets FSP_WR_CURRENT to the other set point and sets FSP_STATUS (which stays until software writes it 0) and INT_STATUS_1 bit 7, whatever the frequency copy asked, MR_FSP_DATA_VALID_Fn and DFS_ALWAYS_WRITE_FSP; the init's own handshakes change none of them; TI: TRM 8.2.3.6.10.1.3 gives the MR13 FSP-OP toggle and the FSP_STATUS update, the change to the copy already in use, the init's handshakes and the interrupt number (U-Boot's enum) silent; check: U-Boot on the EVM after DDR init: md.l 0x02990300 1, mw.l 0x029904A0 0xfff, then a processor initiated change to type 1 (mw.l 0x00114000 0x1, mw.l 0x00114000 0x101, wait for bit 7 of 0x00114004, mw.l 0x00114000 0x1) and md.l 0x02990300 1 (bit 16 toggled, bit 24 its opposite, bit 8 set) and md.l 0x02990498 1 (bit 7)
 */
static void ddrss_fsp_switch(TIJ7DdrssState *s, unsigned i)
{
    uint32_t *c = s->cfg[i];
    uint32_t fsp = c[DDRSS_CTL_192 / 4];

    if (DDRSS_CTL_0_CLASS(c[DDRSS_CTL_0 / 4]) != DDRSS_CLASS_LPDDR4 ||
        !(c[DDRSS_CTL_149 / 4] & DDRSS_DFS_ENABLE)) {
        return;
    }
    fsp ^= DDRSS_FSP_OP_CURRENT;
    fsp &= ~DDRSS_FSP_WR_CURRENT;
    if (!(fsp & DDRSS_FSP_OP_CURRENT)) {
        fsp |= DDRSS_FSP_WR_CURRENT;
    }
    ddrss_dram_dfs(s, i, fsp & DDRSS_FSP_OP_CURRENT,
                   c[DDRSS_CTL_153 / 4] & DDRSS_CURRENT_REG_COPY);
    c[DDRSS_CTL_192 / 4] = fsp | DDRSS_FSP_STATUS;
    c[DDRSS_INT_STATUS_1 / 4] |= DDRSS_DFS_DONE_1;
}

/*
 * The controller has changed to frequency copy @copy (sheet 79 CTL_153-158):
 * with DFS_PHY_REG_WRITE_EN it writes DFS_PHY_REG_WRITE_DATA_F<copy> to the
 * PHY register DFS_PHY_REG_WRITE_ADDR names, the bytes DFS_PHY_REG_WRITE_MASK
 * masks kept; CURRENT_REG_COPY then reads @copy. After the init (@dfs) the
 * DQS oscillator base values are updated (TRM 8.2.3.6.10.5).
 * DFS_PHY_REG_WRITE_WAIT has no effect (no time).
 * HW-VERIFY(ddrss): DFS_PHY_REG_WRITE_ADDR counts 32-bit words from the start of the controller's cfg space (TI's EVM value 1500h is PHY_1280, PHY_FREQ_SEL, written with DATA_F0-F2 = 0, 1, 2), a set DFS_PHY_REG_WRITE_MASK bit keeps byte n of the register (TI's 0Eh writes byte 0 alone), an address outside the PHY (below cfg + 4000h) is not written, and the write happens at every frequency change, the init's handshakes and a processor initiated change included, the frequency copy being the request type (TI's FREQ_CHANGE_TYPE_F0-F2 are 0, 1, 2); CURRENT_REG_COPY reads the copy of the last change (2 after TI's five handshakes) and keeps its value over START; TI: sheet 79 CTL_153-158 give the fields ("Register address", "Register mask"), the address unit, the mask polarity, the timing and the value of CURRENT_REG_COPY before any change silent; check: U-Boot on the EVM after DDR init: md.l 0x02990264 1 reads 2 in bits 1:0; then mw.l 0x02990264 0x100, a processor initiated change to type 1 (mw.l 0x00114000 0x1, mw.l 0x00114000 0x101, wait for bit 7 of 0x00114004, mw.l 0x00114000 0x1) and md.l 0x02995400 1: 1 in bits 1:0
 */
static void ddrss_freq_change(TIJ7DdrssState *s, unsigned i, unsigned copy,
                              bool dfs)
{
    uint32_t *c = s->cfg[i];

    trace_ti_j7_ddrss_freq_change(i, copy);
    if ((c[DDRSS_CTL_153 / 4] & DDRSS_DFS_PHY_REG_WRITE_EN) && copy < 3) {
        uint64_t addr = (uint64_t)c[DDRSS_CTL_154 / 4] * 4;
        uint32_t mask = c[DDRSS_CTL_158 / 4] & 0xf, keep = 0;

        if (addr >= DDRSS_PHY(0) && addr < TI_J7_DDRSS_CFG_SIZE) {
            for (unsigned b = 0; b < 4; b++) {
                if (mask & (1u << b)) {
                    keep |= 0xffu << (8 * b);
                }
            }
            ddrss_cfg_store(s, i, addr,
                            (ddrss_cfg_view(s, i, addr) & keep) |
                            (c[DDRSS_CTL_155 / 4 + copy] & ~keep));
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-ddrss: DDRSS%u "
                          "DFS_PHY_REG_WRITE_ADDR 0x%x is not a PHY "
                          "register: not written\n", i,
                          c[DDRSS_CTL_154 / 4]);
        }
    }
    c[DDRSS_CTL_153 / 4] = (c[DDRSS_CTL_153 / 4] & ~DDRSS_CURRENT_REG_COPY) |
                           (copy & DDRSS_CURRENT_REG_COPY);
    if (dfs) {
        ddrss_fsp_switch(s, i);
        ddrss_dqs_osc(s, i, DQS_OSC_BASE);
    }
}

/*
 * The MSMC2DDR bridge in the SDRAM path (TRM SPRUJ52E 8.2.3.1). The
 * SDRAM is the machine's RAM, mapped by the board; the model puts an I/O
 * region over the parts of it where the bridge has something to do, so
 * that the rest stays plain RAM:
 * - beyond the connected SDRAM size (address alias prevention, 8.2.3.1.6:
 *   V2A_CTL_REG REGION_IDX > SDRAM_IDX, 3/4 of it with SDRAM_3QT, 8/9
 *   with inline ECC enabled): AERR, the address logged, "A write access
 *   outside the programmed range is discarded", a read "will contain all
 *   zeroes", both with an error status (a bus error for the CPU);
 * - everything, while software watches the performance counters, while
 *   an ECC range is taken away under ECC_EN (TI U-Boot's `ddr ecc_err`
 *   way to inject an error, cmd/ti/ddr4.c: data written then has no
 *   matching ECC), while the AXI interface hangs or timed out (8.2.3.1.8);
 * - the pages with a quantum whose ECC does not match its data.
 *
 * Which DDRSS serves an address, and at which address of its own: one
 * EMIF active (reset: MULTI_DDR_CFG1 EMIFS_ACTIVE = 1): that one, at the
 * DDR space offset (the low region from 0, the high region continuing at
 * 2 GB: TRM Table 8-16 "The first 2 GB of this region are inaccessible").
 * Several (TRM 8.1.2.14.6, Tables 8-8 to 8-11; sheet 76 14100h, 14104h),
 * once DDR_CFG_LOAD latched them: stripes of the interleave granule, in
 * turn over the interleaved EMIFs, inside the interleave window; TI
 * U-Boot k3-ddrss.c k3_msmc_calculate_r0_regions() has the same stripes.
 * HW-VERIFY(ddrss): above the interleave window (hybrid modes, MULTI_DDR_CFG1 HYBRID_SELECT not 0) the separated EMIF serves every address, continuing after its share of the window when it interleaves too; TI: TRM Table 8-11 and sheet 76 14104h name the separated and interleaved EMIFs per code, the address split silent; check: on a board with two or more DDRSS and a hybrid setting: write distinct words below and above the window, then read PERF_CNT1/2 (DDRSSn 0x104/0x108) of each DDRSS before and after to see which one counts
 * HW-VERIFY(ddrss): interleave granule code 6 is 512 MB; TI: TRM Table 8-9 and sheet 76 14100h say 512 MB, TI U-Boot k3-ddrss.c gran_bytes[6] is 0x80000 (512 KB, enum GRAN_512KB); check: two DDRSS active with granule 6 latched: write through 0x80000000-0x800FFFFF and compare PERF_CNT1 of both: both counting means 512 KB stripes
 */
static const uint64_t ddrss_msmc_gran[] = {
    128, 512, 2 * KiB, 4 * KiB, 16 * KiB, 32 * KiB, 512 * MiB, 1 * GiB,
    1536 * MiB, 2 * GiB, 3 * GiB, 4 * GiB, 6 * GiB, 8 * GiB, 16 * GiB,
};

static const uint64_t ddrss_msmc_win[] = {
    0, 128 * MiB, 256 * MiB, 512 * MiB, 1 * GiB, 2 * GiB, 3 * GiB, 4 * GiB,
    6 * GiB, 8 * GiB, 12 * GiB, 16 * GiB, 32 * GiB,
};

typedef struct {
    unsigned n, ni;             /* active, interleaved EMIFs */
    unsigned il[TI_J7_DDRSS_MAX_INST];
    unsigned sep;               /* the EMIF above the window */
    bool sep_il;                /* it interleaves too */
    uint64_t gran, win;
} DdrssRoute;

static void ddrss_route_cfg(TIJ7DdrssState *s, DdrssRoute *r)
{
    uint32_t active = s->msmc_cfg1 & 0xf, hyb = (s->msmc_cfg1 >> 8) & 0x1f;
    unsigned gi = (s->msmc_cfg0 >> 24) & 0x3f;
    unsigned wi = (s->msmc_cfg0 >> 16) & 0x3f;

    memset(r, 0, sizeof(*r));
    r->gran = ddrss_msmc_gran[gi < ARRAY_SIZE(ddrss_msmc_gran) ? gi : 0];
    r->win = wi < ARRAY_SIZE(ddrss_msmc_win) ? ddrss_msmc_win[wi] : 0;
    r->sep = (hyb & 0xf) ? ctz32(hyb & 0xf) : TI_J7_DDRSS_MAX_INST;
    r->sep_il = hyb & 0x10;
    for (unsigned i = 0; i < s->num_inst; i++) {
        if (!(active & (1u << i))) {
            continue;
        }
        if (!r->n++) {
            r->il[0] = i;       /* one EMIF: kept here */
        }
        if (!(hyb & 0xf) || r->sep_il || i != r->sep) {
            r->il[r->ni++] = i;
        }
    }
    if (!(hyb & 0xf)) {
        r->win = UINT64_MAX;    /* "Entire space interleaved" */
    }
    if (r->sep >= s->num_inst || !(active & (1u << r->sep))) {
        r->sep = r->il[0];
    }
}

static void ddrss_route(const DdrssRoute *r, uint64_t off, unsigned *inst,
                        uint64_t *ba)
{
    if (r->n <= 1 || !r->ni) {
        *inst = r->il[0];
        *ba = off;
    } else if (off < r->win) {
        uint64_t stripe = off / r->gran;

        *inst = r->il[stripe % r->ni];
        *ba = (stripe / r->ni) * r->gran + off % r->gran;
    } else {
        *inst = r->sep;
        *ba = off - r->win + (r->sep_il ? r->win / r->ni : 0);
    }
}

/* The connected SDRAM size the bridge checks against, or all ones */
static uint64_t ddrss_sdram_limit(TIJ7DdrssState *s, unsigned i)
{
    uint32_t ctl = s->ss[i][SS_V2A_CTL / 4];
    unsigned region = ctl & 0x1f, sdram = (ctl >> 5) & 0x1f;
    bool ecc = s->ss[i][SS_ECC_CTRL / 4] & SS_ECC_EN;
    uint64_t size = 1ull << (sdram + 16);

    if (ctl & SS_V2A_CTL_SDRAM_3QT) {
        size = size / 4 * 3;
    }
    if (ecc) {
        /* "reduced by 1/9th of the size programmed in the SDRAM_IDX" */
        return size * 8 / 9;
    }
    /* Table 8-14: an error only with REGION_IDX > SDRAM_IDX */
    return region > sdram ? size : UINT64_MAX;
}

static bool ddrss_ecc_in(const uint32_t *range, uint64_t ba)
{
    uint32_t a = ba >> 16;

    for (int n = 0; n < 3; n++) {
        if ((range[2 * n] & 0x7ffff) <= a && a <= (range[2 * n + 1] & 0x7ffff)) {
            return true;
        }
    }
    return false;
}

static const uint32_t *ddrss_ecc_ranges(TIJ7DdrssState *s, unsigned i)
{
    return &s->ss[i][SS_ECC_R0_STR / 4];
}

static uint64_t ddrss_ram_ldq(TIJ7DdrssState *s, uint64_t off)
{
    uint64_t v = 0;

    address_space_read(&s->ddr_as, off, MEMTXATTRS_UNSPECIFIED, &v, 8);
    return le64_to_cpu(v);
}

static int ddrss_stale_find(TIJ7DdrssState *s, uint64_t q)
{
    for (unsigned k = 0; k < s->stale_n; k++) {
        if (s->stale_off[k] == q) {
            return k;
        }
    }
    return -1;
}

static void ddrss_stale_drop(TIJ7DdrssState *s, int k)
{
    if (k >= 0) {
        s->stale_n--;
        s->stale_off[k] = s->stale_off[s->stale_n];
        s->stale_good[k] = s->stale_good[s->stale_n];
    }
}

/* Quantum @q was written without its ECC: @old before, the RAM's data now */
static void ddrss_stale_note(TIJ7DdrssState *s, uint64_t q, uint64_t old)
{
    int k = ddrss_stale_find(s, q);
    uint64_t good = k >= 0 ? s->stale_good[k] : old;

    if (ddrss_ram_ldq(s, q) == good) {
        ddrss_stale_drop(s, k);
    } else if (k < 0) {
        if (s->stale_n == TI_J7_DDRSS_STALE) {
            if (!s->stale_full_logged) {
                s->stale_full_logged = 1;
                qemu_log_mask(LOG_UNIMP, "ti-j7-ddrss: more than %d quanta "
                              "written without their ECC: the rest will "
                              "read without an ECC error\n",
                              TI_J7_DDRSS_STALE);
            }
            return;
        }
        s->stale_off[s->stale_n] = q;
        s->stale_good[s->stale_n++] = good;
    }
}

static bool ddrss_need_all(TIJ7DdrssState *s)
{
    for (unsigned i = 0; i < s->num_inst; i++) {
        if (s->perf_armed[i] || s->ecc_hole[i] || s->to_mode[i] ||
            (s->test_axi_hang & (1u << i))) {
            return true;
        }
    }
    return false;
}

/* Put the overlays where the bridge has work: see the comment above */
static void ddrss_bridge_update(TIJ7DdrssState *s)
{
    uint64_t lo[2] = { UINT64_MAX, UINT64_MAX }, hi[2] = { UINT64_MAX, 0 };
    DdrssRoute r;

    ddrss_route_cfg(s, &r);
    for (unsigned k = 0; k < MAX(r.ni, 1); k++) {
        unsigned i = r.il[k];
        uint64_t lim = ddrss_sdram_limit(s, i);

        if (lim == UINT64_MAX) {
            continue;
        }
        if (r.n <= 1) {
            lo[0] = lim;
        } else {
            /*
             * stripes below this are inside every checked SDRAM: an
             * interleaved EMIF's address passes lim at stripe lim / gran
             * of its own, the ni-th stripe of the window
             */
            lo[0] = MIN(lo[0], MIN(lim / r.gran * r.gran * r.ni, r.win));
        }
    }
    if (r.n > 1 && r.win != UINT64_MAX) {
        /*
         * Above the window the separated EMIF serves the address at
         * off - win (+ its share of the window when it interleaves too,
         * see ddrss_route()): it passes its SDRAM size there. Only the
         * addresses the bridge may refuse get the overlay: under it a DMA
         * master's "memory only" access (MemTxAttrs.memory, e.g. the
         * MMCSD's ADMA data) is refused as not RAM even where the bridge
         * would pass it (J742S2's hybrid setting, EMIF1 separated, put
         * the overlay over all of DDR and TI's R5 SPL could not load
         * tispl.bin from eMMC).
         */
        uint64_t lim = ddrss_sdram_limit(s, r.sep);
        uint64_t share = r.sep_il && r.ni ? r.win / r.ni : 0;

        if (lim != UINT64_MAX) {
            lo[0] = MIN(lo[0], lim > share ? r.win + (lim - share) : r.win);
        }
    }
    lo[0] &= ~0xfffull;
    if (ddrss_need_all(s)) {
        lo[1] = 0;
        hi[1] = UINT64_MAX;
    } else {
        for (unsigned k = 0; k < s->stale_n; k++) {
            lo[1] = MIN(lo[1], s->stale_off[k] & ~0xfffull);
            hi[1] = MAX(hi[1], (s->stale_off[k] | 0xfff) + 1);
        }
    }
    memory_region_transaction_begin();
    for (unsigned b = 0; b < s->num_banks; b++) {
        TIJ7DdrssBank *bank = &s->bank[b];

        for (int k = 0; k < 2; k++) {
            TIJ7DdrssOverlay *o = &bank->ov[k];
            uint64_t a = MAX(lo[k], bank->off);
            uint64_t e = MIN(hi[k], bank->off + bank->size);

            if (a < e) {
                o->off = a;
                memory_region_set_size(&o->mr, e - a);
                memory_region_set_address(&o->mr, bank->base + a - bank->off);
            }
            memory_region_set_enabled(&o->mr, a < e);
        }
    }
    memory_region_transaction_commit();
}

/* PERF_CNT_SEL: 0 write, 1 read, 2 read of a RMW, 6 MRR, 7 MRW commands;
 * 9h, Ah, Bh (AREFRESH, ZQ_REQ) in ddrss_trigger() */
enum { PERF_WRITE = 0, PERF_READ = 1, PERF_RMW = 2, PERF_MRR = 6,
       PERF_MRW = 7 };

static void ddrss_perf(TIJ7DdrssState *s, unsigned i, unsigned what)
{
    uint32_t sel = s->ss[i][SS_PERF_CNT_SEL / 4];

    for (int k = 0; k < 4; k++) {
        if (((sel >> (8 * k)) & 0x3f) == what) {
            s->perf[i][k]++;
        }
    }
}

static void ddrss_ecc1b_sync(TIJ7DdrssState *s, unsigned i)
{
    s->ss[i][SS_ECC_1B_ERR_ADR_LOG / 4] = s->ecc1b_n[i] ? s->ecc1b_adr[i][0]
                                                        : 0;
    s->ss[i][SS_ECC_1B_ERR_MSK_LOG / 4] = s->ecc1b_n[i] ? s->ecc1b_msk[i][0]
                                                        : 0;
}

/*
 * A read of ECC protected SDRAM with ECC_CK (TRM 8.2.3.1.4, 8.2.3.1.4.2):
 * the 64-byte line the access is in is taken as the SDRAM burst. Returns
 * false for an uncorrectable error (2-bit, or 1-bit errors in more data
 * words of the burst than COR_ECC_THRESH allows): the initiator gets an
 * error response and zeroes as data.
 * HW-VERIFY(ddrss): ECC_1B_ERR_ADR / ECC_2B_ERR_ADR hold the DDRSS's own address of the 64-byte line shifted right by 6, and the mask bit k the quantum at that address + 8 k; TI: sheet 79 158h: the 64-byte aligned address of the 1-bit ECC error; 15Ch: a mask over the 128-byte block from that address, one bit per 8-byte ECC quantum; units of the address field and the burst the hardware checks silent (TI U-Boot cmd/ti/ddr4.c shifts by 5 for AM62A/P and by 4 for AM64/AM62); check: a board built with CONFIG_K3_INLINE_ECC: U-Boot `ddr ecc_err 0x90000040 0x1 0`, then md.l 0x02980158 2: 158h = 0x00400001 (0x10000040 >> 6) and 15Ch = 0x1 mean the model is right
 * HW-VERIFY(ddrss): 1-bit errors in more than max(COR_ECC_THRESH, 1) quanta of one 64-byte line set ECCM1BERR and the read fails like a 2-bit error (zeroes, error status), with the count and address logged in the 1-bit registers; TI: TRM 8.2.3.1.4.2: 1-bit errors in several data words of one SDRAM burst count as a 2-bit error, while DDRSS_ECC_1B_ERR_CNT_REG and DDRSS_ECC_1B_ERR_ADR_LOG_REG still log them, the burst length and the data returned silent; check: with inline ECC on, U-Boot `ddr ecc_err` twice on two quanta of one line (0x90000040 and 0x90000048) with the ECC range taken away once around both writes, then md.q 0x90000040 1: a synchronous abort and V2A_INT_RAW (0x029800A0) bit 5 set mean the model is right
 */
static bool ddrss_ecc_check_line(TIJ7DdrssState *s, unsigned i, uint64_t line,
                                 uint64_t ba_line)
{
    uint32_t *ss = s->ss[i];
    unsigned thr = (ss[SS_ECC_CTRL / 4] >> 8) & 0x1f;
    unsigned n1 = 0, n2 = 0, m1 = 0, m2 = 0;

    for (int k = 0; k < 8; k++) {
        int e = ddrss_stale_find(s, line + 8 * k);
        unsigned d;

        if (e < 0) {
            continue;
        }
        d = ctpop64(ddrss_ram_ldq(s, line + 8 * k) ^ s->stale_good[e]);
        if (!d) {
            ddrss_stale_drop(s, e);
        } else if (d == 1) {
            n1++;
            m1 |= 1u << k;
        } else {
            n2++;
            m2 |= 1u << k;
        }
    }
    if (n1) {
        uint32_t cnt = ss[SS_ECC_1B_ERR_CNT / 4] & 0xffff;
        uint32_t lim = ss[SS_ECC_1B_ERR_THRSH / 4] & 0xffff;
        uint32_t now = MIN(cnt + n1, 0xffff);

        ss[SS_ECC_1B_ERR_CNT / 4] = now;
        if (s->ecc1b_n[i] < 2) {
            s->ecc1b_adr[i][s->ecc1b_n[i]] = (ba_line >> 6) & 0x1fffffff;
            s->ecc1b_msk[i][s->ecc1b_n[i]++] = m1;
            ddrss_ecc1b_sync(s, i);
        }
        /* at the threshold or above it; no more until the count is cleared */
        if (lim && cnt < lim && now >= lim) {
            ss[SS_V2A_INT_RAW / 4] |= SS_V2A_ECC1BERR;
        }
        if (thr < 16 && n1 > MAX(thr, 1)) {
            ss[SS_V2A_INT_RAW / 4] |= SS_V2A_ECCM1BERR;
            n2 += n1;
        }
    }
    if (m2) {
        ss[SS_V2A_INT_RAW / 4] |= SS_V2A_ECC2BERR;
        if (!ss[SS_ECC_2B_ERR_ADR_LOG / 4] && !ss[SS_ECC_2B_ERR_MSK_LOG / 4]) {
            ss[SS_ECC_2B_ERR_ADR_LOG / 4] = (ba_line >> 6) & 0x1fffffff;
            ss[SS_ECC_2B_ERR_MSK_LOG / 4] = m2;
        }
    }
    return !n2;
}

static MemTxResult ddrss_bridge_rw(TIJ7DdrssOverlay *o, hwaddr addr,
                                   uint64_t *data, unsigned size, bool wr,
                                   MemTxAttrs attrs)
{
    TIJ7DdrssState *s = o->s;
    uint64_t off = o->off + addr, ba;
    uint64_t q0 = off & ~7ull, q1 = (off + size - 1) & ~7ull;
    unsigned stale_before = s->stale_n;
    MemTxResult res = MEMTX_OK;
    DdrssRoute r;
    unsigned i;
    uint32_t *ss;
    uint8_t buf[8];
    bool ecc, prot;

    ddrss_route_cfg(s, &r);
    ddrss_route(&r, off, &i, &ba);
    ss = s->ss[i];
    /*
     * 8.2.3.1.8: "no AXI transaction can be sent to the DDR controller
     * ... for a programmed time interval": the command pending when the
     * interface hangs starts the counter, which expires BUS_TIMER x 16
     * DDR clocks later (ddrss_to_cb()): TOERR; then "the bridge
     * terminates any new commands received and returns error response"
     * until BUS_TIMER is written 0 or the DDRSS is reset.
     */
    if (s->to_mode[i] || (s->test_axi_hang & (1u << i))) {
        if (!s->to_mode[i]) {
            ddrss_to_start(s, i);
        }
        res = MEMTX_ERROR;
    } else if (ba >= ddrss_sdram_limit(s, i)) {
        uint16_t rid = 0;

        /*
         * V2A_AERR_LOG1 (sheet 79 70h): AERR_ADDR_LSB 31:16, AERR_ROUTE_ID
         * 11:0, the master's Route ID (TRM 8.2.3.1.6: the address and the
         * Route ID go to LOG1/LOG2); 0 for a master that carries none here.
         */
        ti_k3_routeid_get(attrs, &rid);
        if (!(s->log_valid[i] & LOG_AERR)) {
            s->log_valid[i] |= LOG_AERR;
            ss[SS_V2A_AERR_LOG1 / 4] = (ba & 0xffff) << 16 | rid;
            ss[SS_V2A_AERR_LOG2 / 4] = ba >> 16;
        }
        ss[SS_V2A_INT_RAW / 4] |= SS_V2A_AERR;
        ddrss_update_irq(s, i);
        res = MEMTX_ERROR;
    }
    if (res != MEMTX_OK) {
        if (!wr) {
            *data = 0;
        }
        return res;
    }
    if (s->perf_armed[i]) {
        ddrss_perf(s, i, wr ? PERF_WRITE : PERF_READ);
    }
    ecc = ss[SS_ECC_CTRL / 4] & SS_ECC_EN;
    prot = ecc && ddrss_ecc_in(ddrss_ecc_ranges(s, i), ba);
    if (wr) {
        stn_le_p(buf, size, *data);
        if (ecc && !prot && s->ecc_hole[i] &&
            ddrss_ecc_in(s->ecc_snap[i], ba)) {
            /* data of a range that had ECC, written without its ECC */
            uint64_t old0 = ddrss_ram_ldq(s, q0), old1 = ddrss_ram_ldq(s, q1);

            address_space_write(&s->ddr_as, off, MEMTXATTRS_UNSPECIFIED, buf,
                                size);
            ddrss_stale_note(s, q0, old0);
            if (q1 != q0) {
                ddrss_stale_note(s, q1, old1);
            }
        } else {
            if (prot) {
                /* the quantum gets a new ECC (whole, or read-modify-write) */
                if (size < 8 || q1 != q0) {
                    if (ss[SS_ECC_CTRL / 4] & SS_ECC_RMW_EN) {
                        ddrss_perf(s, i, PERF_RMW);
                    }
                }
                ddrss_stale_drop(s, ddrss_stale_find(s, q0));
                ddrss_stale_drop(s, ddrss_stale_find(s, q1));
            }
            address_space_write(&s->ddr_as, off, MEMTXATTRS_UNSPECIFIED, buf,
                                size);
        }
    } else {
        address_space_read(&s->ddr_as, off, MEMTXATTRS_UNSPECIFIED, buf, size);
        if (prot && (ss[SS_ECC_CTRL / 4] & SS_ECC_CK) && s->stale_n) {
            uint64_t l0 = off & ~63ull, l1 = (off + size - 1) & ~63ull;
            bool ok = ddrss_ecc_check_line(s, i, l0, ba & ~63ull);

            if (l1 != l0) {
                ok &= ddrss_ecc_check_line(s, i, l1, (ba & ~63ull) + 64);
            }
            ddrss_update_irq(s, i);
            if (!ok) {
                memset(buf, 0, sizeof(buf));
                res = MEMTX_ERROR;
            } else {
                /* 1-bit errors: "corrects the data and returns it" */
                for (uint64_t q = q0; q <= q1; q += 8) {
                    int e = ddrss_stale_find(s, q);
                    uint8_t good[8];

                    if (e < 0) {
                        continue;
                    }
                    stq_le_p(good, s->stale_good[e]);
                    for (unsigned b = 0; b < size; b++) {
                        if (((off + b) & ~7ull) == q) {
                            buf[b] = good[(off + b) & 7];
                        }
                    }
                }
            }
        }
        *data = ldn_le_p(buf, size);
    }
    if (s->stale_n != stale_before) {
        ddrss_bridge_update(s);
    }
    return res;
}

static MemTxResult ddrss_bridge_read(void *opaque, hwaddr addr,
                                     uint64_t *data, unsigned size,
                                     MemTxAttrs attrs)
{
    return ddrss_bridge_rw(opaque, addr, data, size, false, attrs);
}

static MemTxResult ddrss_bridge_write(void *opaque, hwaddr addr,
                                      uint64_t data, unsigned size,
                                      MemTxAttrs attrs)
{
    return ddrss_bridge_rw(opaque, addr, &data, size, true, attrs);
}

static const MemoryRegionOps ddrss_bridge_ops = {
    .read_with_attrs = ddrss_bridge_read,
    .write_with_attrs = ddrss_bridge_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8,
               .unaligned = true },
    .impl = { .min_access_size = 1, .max_access_size = 8,
              .unaligned = true },
};

/* ECC_EN, the ranges or the routing changed: is a range taken away? */
static void ddrss_ecc_update(TIJ7DdrssState *s, unsigned i, bool was_en)
{
    bool en = s->ss[i][SS_ECC_CTRL / 4] & SS_ECC_EN;

    if (en && !was_en) {
        memcpy(s->ecc_snap[i], ddrss_ecc_ranges(s, i),
               sizeof(s->ecc_snap[i]));
    }
    s->ecc_hole[i] = en && memcmp(s->ecc_snap[i], ddrss_ecc_ranges(s, i),
                                  sizeof(s->ecc_snap[i]));
}

static uint64_t ddrss_cfg_read(void *opaque, hwaddr addr, unsigned size)
{
    MemoryRegion *mr = opaque;
    TIJ7DdrssState *s = TI_J7_DDRSS(mr->owner);

    return ddrss_cfg_view(s, mr - s->cfg_mr, addr);
}

static void ddrss_cfg_write(void *opaque, hwaddr addr, uint64_t val,
                            unsigned size)
{
    MemoryRegion *mr = opaque;
    TIJ7DdrssState *s = TI_J7_DDRSS(mr->owner);
    unsigned i = mr - s->cfg_mr;
    const DdrssReg *r = ddrss_reg(REG_CTL, addr);
    uint32_t *c = s->cfg[i];
    uint32_t old = addr == DDRSS_INT_STATUS_1 ? c[addr / 4] :
                   ddrss_cfg_view(s, i, addr);

    c[addr / 4] = ddrss_apply(r, old, val);
    ddrss_fs_store(s, i, addr, c[addr / 4]);
    switch (addr) {
    case DDRSS_CTL_0:
        if (c[addr / 4] & ~old & DDRSS_CTL_0_START) {
            ddrss_start(s, i);
        }
        break;
    case DDRSS_CTL_132:
        ddrss_lp_cmd(s, i, DDRSS_LP_CMD(val));
        break;
    case DDRSS_CTL_194:
        if (val & DDRSS_BIST_GO) {
            ddrss_bist(s, i);
        }
        break;
    case DDRSS_CTL_205:
        if (val & DDRSS_BIST_RET_EXIT) {
            ddrss_bist_exit(s, i);
        }
        break;
    case DDRSS_CTL_159:
    case DDRSS_CTL_160:
        ddrss_moderegs(s, i, addr);
        break;
    case DDRSS_CTL_30:
        if (val & DDRSS_DQS_OSC_REQUEST) {
            ddrss_dqs_osc(s, i, DQS_OSC_SW);
        }
        break;
    case DDRSS_CTL_124:
    case DDRSS_CTL_125:
    case DDRSS_CTL_127:
        ddrss_tempchk(s, i);
        break;
    case DDRSS_INT_ACK_0:
        c[DDRSS_INT_STATUS_0 / 4] &= ~val;
        break;
    case DDRSS_INT_ACK_1:
        c[DDRSS_INT_STATUS_1 / 4] &= ~val;
        break;
    case DDRSS_PI_INT_ACK:
        c[DDRSS_PI_INT_STATUS / 4] &= ~val;
        break;
    default: {
        uint32_t lvl = ddrss_lvl_req(s, i, addr, val) |
                       ddrss_trigger(s, i, addr, old, val);

        if (r && (val & r->wo & ~lvl)) {
            ddrss_unimp(s, i, UNIMP_TRIGGER, "a write-only trigger of the "
                        "controller, PI or PHY (training, update or "
                        "refresh request) is not modelled");
        }
        break;
    }
    }
    ddrss_osc_timer_update(s, i);
    ddrss_update_irq(s, i);
}

static uint64_t ddrss_ss_read(void *opaque, hwaddr addr, unsigned size)
{
    MemoryRegion *mr = opaque;
    TIJ7DdrssState *s = TI_J7_DDRSS(mr->owner);
    unsigned i = mr - s->ss_mr;
    uint32_t *ss = s->ss[i];

    switch (addr) {
    case SS_V2A_INT_STAT:
        return ss[SS_V2A_INT_RAW / 4] & ss[SS_V2A_INT_SET / 4];
    case SS_V2A_INT_CLR:
        return ss[SS_V2A_INT_SET / 4];
    case SS_ECC_RID_VAL:
        return s->ecc_rid[i][ss[SS_ECC_RID_INDX / 4] & 0x7f];
    case SS_PERF_CNT1 ... SS_PERF_CNT4:
        /* software watches the counters: count the SDRAM commands */
        if (!s->perf_armed[i]) {
            s->perf_armed[i] = 1;
            ddrss_bridge_update(s);
        }
        return s->perf[i][(addr - SS_PERF_CNT1) / 4];
    }
    return ss[addr / 4];
}

static void ddrss_ss_write(void *opaque, hwaddr addr, uint64_t val,
                           unsigned size)
{
    MemoryRegion *mr = opaque;
    TIJ7DdrssState *s = TI_J7_DDRSS(mr->owner);
    unsigned i = mr - s->ss_mr;
    const DdrssReg *r = ddrss_reg(REG_SS, addr);
    uint32_t *ss = s->ss[i];
    bool ecc_en = ss[SS_ECC_CTRL / 4] & SS_ECC_EN;

    if (!r) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-ddrss: DDRSS%u write 0x%"
                      PRIx64 " to reserved ss_cfg 0x%" HWADDR_PRIx
                      " ignored\n", i, val, addr);
        return;
    }
    switch (addr) {
    case SS_V2A_INT_STAT:       /* W1TC: clears the raw status */
        ss[SS_V2A_INT_RAW / 4] &= ~(val & SS_V2A_INT_MASK);
        break;
    case SS_V2A_INT_CLR:        /* W1TC: clears the enable */
        ss[SS_V2A_INT_SET / 4] &= ~(val & SS_V2A_INT_MASK);
        break;
    case SS_V2A_EOI:            /* write only: levels re-evaluated */
        break;
    case SS_V2A_1B_ERR_CNT:
    case SS_ECC_1B_ERR_CNT:
        /* "Writing a 0x1 will clear this count", other values nothing */
        if ((val & 0xffff) == 1) {
            ss[addr / 4] &= ~0xffffu;
        }
        break;
    case SS_ECC_1B_ERR_ADR_LOG:
        /*
         * Sheet 79: a write of 0x1 pops the FIFO's top entry, any other
         * value does nothing; the mask pops with it.
         */
        if ((val & 0x1fffffff) == 1 && s->ecc1b_n[i]) {
            s->ecc1b_n[i]--;
            s->ecc1b_adr[i][0] = s->ecc1b_adr[i][1];
            s->ecc1b_msk[i][0] = s->ecc1b_msk[i][1];
            ddrss_ecc1b_sync(s, i);
        }
        break;
    case SS_ECC_2B_ERR_ADR_LOG:
        /* clears this field and ecc_2b_err_msk too (sheet 79) */
        if ((val & 0x1fffffff) == 1) {
            ss[addr / 4] = 0;
            ss[addr / 4 + 1] = 0;   /* the _MSK_LOG word after it */
        }
        break;
    case SS_V2A_AERR_LOG1:
    case SS_V2A_OERR_LOG:
    case SS_V2A_1B_ERR_LOG1:
    case SS_V2A_2B_ERR_LOG1:
        /*
         * A write of 0x1 clears every field and LOG2 with them, any other
         * value does nothing; the log then takes the next first error.
         */
        if (val == 1) {
            ss[addr / 4] = 0;
            if (addr != SS_V2A_OERR_LOG) {
                ss[addr / 4 + 1] = 0;
            }
            s->log_valid[i] &= ~(addr == SS_V2A_AERR_LOG1 ? LOG_AERR :
                                 addr == SS_V2A_OERR_LOG ? LOG_OERR :
                                 addr == SS_V2A_1B_ERR_LOG1 ? LOG_EDC1B :
                                 LOG_EDC2B);
        }
        break;
    case SS_ECC_RID_VAL:
        /*
         * TRM 8.2.3.1.4.1: the Route ID of the ECC cache line
         * ECC_RID_INDX selects; with every cache line allocated by
         * software, the bridge frees line 127 itself. The cache itself has
         * no visible effect.
         */
        s->ecc_rid[i][ss[SS_ECC_RID_INDX / 4] & 0x7f] = val & r->rw;
        {
            unsigned n = 0;

            for (int k = 0; k < TI_J7_DDRSS_RID_LINES; k++) {
                n += !!(s->ecc_rid[i][k] & 0x8000);
            }
            if (n == TI_J7_DDRSS_RID_LINES) {
                s->ecc_rid[i][TI_J7_DDRSS_RID_LINES - 1] &= ~0x8000;
            }
        }
        break;
    default:
        ss[addr / 4] = ddrss_apply(r, ss[addr / 4], val);
        if (addr == SS_V2A_LEAKY_THRESH) {
            /*
             * Below 0x4 (SYS_LEAKY_THRESH) or 0x2 (MFLAG_LEAKY_THRESH) the
             * field is set back to 0xFF (sheet 79 68h)
             */
            if ((ss[addr / 4] & 0xff) < 0x4) {
                ss[addr / 4] |= 0xff;
            }
            if (((ss[addr / 4] >> 16) & 0xff) < 0x2) {
                ss[addr / 4] |= 0xffu << 16;
            }
        } else if (addr == SS_V2A_DRAIN_THRESH) {
            /*
             * Below 0x020 (SYS_DRAIN_THRESH) or 0x010 (MFLAG_DRAIN_THRESH)
             * the field is set back to 0x3FF (sheet 79 6Ch)
             */
            if ((ss[addr / 4] & 0x3ff) < 0x20) {
                ss[addr / 4] |= 0x3ff;
            }
            if (((ss[addr / 4] >> 16) & 0x3ff) < 0x10) {
                ss[addr / 4] |= 0x3ffu << 16;
            }
        }
        if (addr == SS_V2A_CTL) {
            /*
             * SDRAM_IDX, REGION_IDX: above 0x13 the field is set back to
             * 0x13 (sheet 79).
             */
            if ((ss[addr / 4] & 0x1f) > 0x13) {
                ss[addr / 4] = (ss[addr / 4] & ~0x1fu) | 0x13;
            }
            if (((ss[addr / 4] >> 5) & 0x1f) > 0x13) {
                ss[addr / 4] = (ss[addr / 4] & ~(0x1fu << 5)) | (0x13 << 5);
            }
        } else if (addr == SS_V2A_BUS_TO && !(ss[addr / 4] & 0xffffff)) {
            /* "Writing a value of 0x0 ... exits the timeout mode" */
            s->to_mode[i] = 0;
            ddrss_to_stop(s, i);
        } else if (addr == SS_PERF_CNT_SEL) {
            s->perf_armed[i] = 1;
        } else if (addr != SS_ID_REV && addr < SS_V2A_INT_RAW &&
                   addr != SS_V2A_CTL) {
            /* SS_ID_REV_REG is read only: a write is no unmodelled setting */
            ddrss_unimp(s, i, UNIMP_V2A, "V2A bridge class of service, "
                        "priority maps and thresholds stored (no effect)");
        }
        if (addr == SS_ECC_CTRL ||
            (addr >= SS_ECC_R0_STR && addr <= SS_ECC_R2_END)) {
            ddrss_ecc_update(s, i, ecc_en);
        }
        ddrss_bridge_update(s);
        break;
    }
    ddrss_update_irq(s, i);
}

/*
 * The ECC aggregators (TRM 12.10.6; sheet 79 ecc_aggr; the endpoints of
 * TI's appendix sheet 9 in ti-j7-ddrss-ecc-ep.c.inc). Every endpoint of a
 * DDRSS aggregator is an EDC interconnect endpoint with error capture
 * (bus checkers, no RAM), reached through the serial bus: VECTOR selects
 * it, the window 10h-3Bh holds its registers ECC_CBASS_REV (10h), _CTRL
 * (14h), _ERR_CTRL1 (18h), _ERR_CTRL2 (1Ch), _ERR_STAT1 (20h) and
 * _ERR_STAT2 (24h) (TRM 12.10.6.3.8-13). The readings are those of the
 * generic aggregator, hw/misc/ti-k3-safety.c, whose HW-VERIFY(safety)
 * marks cover them; the DDRSS-only ones are marked here.
 */
#define ECC_WIN                 0x010
#define ECC_WIN_END             0x03c
#define ECC_EP_CTRL             0x014
#define ECC_EP_ERR_CTRL1        0x018
#define ECC_EP_ERR_STAT1        0x020
#define ECC_EP_ERR_STAT2        0x024
#define ECC_EP_CHECK            0x02u
#define ECC_EP_FORCE_SE         0x08u
#define ECC_EP_FORCE_DE         0x10u
#define ECC_EP_N_BIT            0x20u
#define ECC_AGGR_EN_SET         0x200
#define ECC_AGGR_EN_CLR         0x204
#define ECC_AGGR_ST_SET         0x208
#define ECC_AGGR_ST_CLR         0x20c
enum { EP_COR, EP_UNC, EP_INJ_COR, EP_INJ_UNC };

#include "ti-j7-ddrss-ecc-ep.c.inc"

static uint32_t *ddrss_ep(TIJ7DdrssState *s, unsigned i, unsigned a,
                          unsigned ram)
{
    return &s->ecc_ep[i][(a * TI_J7_DDRSS_ECC_EPS + ram) *
                         TI_J7_DDRSS_ECC_EP_REGS];
}

static uint8_t *ddrss_ep_cnt(TIJ7DdrssState *s, unsigned i, unsigned a,
                             unsigned ram)
{
    return &s->ecc_cnt[i][(a * TI_J7_DDRSS_ECC_EPS + ram) * 4];
}

/* endpoint register word of a window offset 14h-24h, or -1 */
static int ddrss_ep_word(hwaddr w)
{
    return w >= ECC_EP_CTRL && w <= ECC_EP_ERR_STAT2 ?
           (int)(w - ECC_EP_CTRL) / 4 : -1;
}

static void ddrss_cnt_add(uint8_t *c, uint32_t n)
{
    *c = MIN(*c + n, 3);
}

static void ddrss_cnt_sub(uint8_t *c, uint32_t n)
{
    *c = *c > n ? *c - n : 0;
}

/*
 * The SEC and DED status words of aggregator a: an endpoint's bit is set
 * while it has a pending count of that kind (corrected: COR, INJ_COR;
 * uncorrected: UNC, INJ_UNC) or software set it (W1TS) and has not yet
 * cleared the endpoint's pending count.
 */
static void ddrss_ecc_refresh(TIJ7DdrssState *s, unsigned i, unsigned a)
{
    uint32_t *b = s->ecc[i] + a * 0x100;
    uint32_t sec = s->ecc_sw_pend[i][2 * a];
    uint32_t ded = s->ecc_sw_pend[i][2 * a + 1];

    for (unsigned ram = 0; ram < ddrss_ecc_ep_num[a]; ram++) {
        const uint8_t *c = ddrss_ep_cnt(s, i, a, ram);

        if (c[EP_COR] || c[EP_INJ_COR]) {
            sec |= 1u << ram;
        }
        if (c[EP_UNC] || c[EP_INJ_UNC]) {
            ded |= 1u << ram;
        }
    }
    b[ECC_SEC_STATUS / 4] = sec;
    b[ECC_DED_STATUS / 4] = ded;
}

/* An injection into interconnect endpoint ram (TRM 12.10.6.2.6) */
static void ddrss_ep_inject(TIJ7DdrssState *s, unsigned i, unsigned a,
                            unsigned ram)
{
    uint32_t *w = ddrss_ep(s, i, a, ram);
    uint32_t ctrl = w[0];
    uint32_t grp = w[1] & 0xffff, bit = (w[1] >> 16) & 0x1ff;
    uint32_t first = ddrss_ecc_ep[a][ram][0], num = ddrss_ecc_ep[a][ram][1];
    bool se = ctrl & ECC_EP_FORCE_SE, de = ctrl & ECC_EP_FORCE_DE;
    uint16_t chk;
    bool cor;

    /* both force bits, checkers off or no such group: never completes */
    if (se == de || !(ctrl & ECC_EP_CHECK) || grp >= num) {
        return;
    }
    chk = ddrss_ecc_checkers[first + grp];
    /*
     * TRM 12.10.6.2.7.1: parity and redundant checkers only detect, so
     * their errors are uncorrected (the DED status); an EDC checker
     * corrects a single bit error.
     */
    cor = (chk >> 12) == 2 && se;
    ddrss_cnt_add(&ddrss_ep_cnt(s, i, a, ram)[cor ? EP_INJ_COR : EP_INJ_UNC],
                  1);
    w[3] = grp << 16;                       /* ERR_STAT1 ERR_GRP */
    /*
     * HW-VERIFY(ddrss): a single-error injection into a parity checker group of a DDRSS ECC aggregator's interconnect endpoint leaves ECC_CBASS_ERR_STAT2 ERR_BIT = 0 (one parity bit covers the group's whole signal, TRM 12.10.6.2.7.2.1, so its only segment is 0), while an EDC or redundant group captures ECC_BIT1; TI: TRM 12.10.6.3.13: ERR_BIT gives the parity segment with the error, not the bit, silent on the segment size; appendix sheet 9 gives the DDRSS parity groups' widths only; check: on the EVM, DDR0 CTL aggregator 0x4D200B0000: write 0x08 = 0 (RAM ID 0), 0x18 = 0x00020004 (ECC_BIT1 2, group 4: a parity group), 0x14 = 0x20A; then 0x08 = 0x00248000, wait for bit 24, read 0x24: 0 means the model is right, else ERR_BIT is the segment of bit 2 and the segment size follows from repeating with other ECC_BIT1 values
     */
    if (se) {
        w[4] = (chk >> 12) ? bit : 0;       /* ERR_STAT2 ERR_BIT */
    }
    ctrl &= ~(ECC_EP_FORCE_SE | ECC_EP_FORCE_DE);
    w[0] = ctrl;
    if (ctrl & ECC_EP_N_BIT) {
        if (++bit >= (chk & 0xfff)) {
            bit = 0;
            grp = (grp + 1) % num;
        }
        w[1] = bit << 16 | grp;
    }
    ddrss_ecc_refresh(s, i, a);
}

static uint32_t ddrss_ep_read(TIJ7DdrssState *s, unsigned i, unsigned a,
                              unsigned ram, hwaddr w)
{
    const uint32_t *r = ddrss_ep(s, i, a, ram);
    const uint8_t *c = ddrss_ep_cnt(s, i, a, ram);

    switch (w) {
    case ECC_EP_CTRL: case ECC_EP_ERR_CTRL1: case 0x1c:
        return r[ddrss_ep_word(w)];
    case ECC_EP_ERR_STAT1:
        return (r[3] & 0xffff0000) | c[EP_COR] | c[EP_UNC] << 2 |
               c[EP_INJ_COR] << 4 | c[EP_INJ_UNC] << 6 | c[EP_COR] << 8 |
               c[EP_UNC] << 10 | c[EP_INJ_COR] << 12 | c[EP_INJ_UNC] << 14;
    case ECC_EP_ERR_STAT2:      /* ERR_BIT; ERR_TYPE "not supported" */
        return r[4] & 0xffff;
    default:                    /* ECC_CBASS_REV: "X" in the TRM */
        return 0;
    }
}

static void ddrss_ep_write(TIJ7DdrssState *s, unsigned i, unsigned a,
                           unsigned ram, hwaddr w, uint32_t v)
{
    uint32_t *r = ddrss_ep(s, i, a, ram);
    uint8_t *c = ddrss_ep_cnt(s, i, a, ram);

    switch (w) {
    case ECC_EP_CTRL:           /* ECC_PATTERN, N_BIT, FORCE_DE/SE, CHECK */
        r[0] = v & 0xf3a;
        ddrss_ep_inject(s, i, a, ram);
        break;
    case ECC_EP_ERR_CTRL1:      /* ECC_BIT1 24:16, ECC_GRP 15:0 */
        r[1] = v & 0x01ffffff;
        break;
    case 0x1c:                  /* ECC_CBASS_ERR_CTRL2: ECC_BIT2 */
        r[2] = v & 0x1ff;
        break;
    case ECC_EP_ERR_STAT1:      /* R/WI counts, R/WD clears */
        for (int k = 0; k < 4; k++) {
            ddrss_cnt_add(&c[k], (v >> (2 * k)) & 3);
            ddrss_cnt_sub(&c[k], (v >> (8 + 2 * k)) & 3);
        }
        /* the clear also drops a status bit software set (W1TS) */
        if (v & 0x3300) {
            s->ecc_sw_pend[i][2 * a] &= ~(1u << ram);
        }
        if (v & 0xcc00) {
            s->ecc_sw_pend[i][2 * a + 1] &= ~(1u << ram);
        }
        ddrss_ecc_refresh(s, i, a);
        break;
    }
}

static uint64_t ddrss_ecc_read(void *opaque, hwaddr addr, unsigned size)
{
    MemoryRegion *mr = opaque;
    TIJ7DdrssState *s = TI_J7_DDRSS(mr->owner);
    unsigned i = mr - s->ecc_mr;
    uint32_t *e = s->ecc[i];
    hwaddr blk = addr & ~0x3ffULL, w = addr & 0x3ff;
    unsigned a = blk / 0x400;

    if (w >= ECC_WIN && w < ECC_WIN_END) {
        /*
         * TRM 12.10.6.2.3: the register the last serial read (RD_SVBUS)
         * fetched, at its offset; 0 elsewhere (HW-VERIFY(safety) in
         * ti-k3-safety.c ecc_read()).
         */
        uint32_t vec = e[(blk + ECC_VECTOR) / 4];

        return (vec & ECC_RD_SVBUS_DONE) && w == ((vec >> 16) & 0xfc) ?
               s->ecc_svbus[i][a] : 0;
    }
    switch (w) {
    case ECC_SEC_EN_CLR:
        return e[(blk + ECC_SEC_EN_SET) / 4];
    case ECC_DED_EN_CLR:
        return e[(blk + ECC_DED_EN_SET) / 4];
    case ECC_AGGR_EN_CLR:
        return e[(blk + ECC_AGGR_EN_SET) / 4];
    case ECC_AGGR_ST_CLR:
        return e[(blk + ECC_AGGR_ST_SET) / 4];
    }
    return e[addr / 4];
}

static void ddrss_ecc_write(void *opaque, hwaddr addr, uint64_t val,
                            unsigned size)
{
    MemoryRegion *mr = opaque;
    TIJ7DdrssState *s = TI_J7_DDRSS(mr->owner);
    unsigned i = mr - s->ecc_mr;
    const DdrssReg *r = ddrss_reg(REG_ECC, addr);
    uint32_t *e = s->ecc[i];
    hwaddr blk = addr & ~0x3ffULL, w = addr & 0x3ff;
    unsigned a = blk / 0x400;
    uint32_t ram = e[(blk + ECC_VECTOR) / 4] & 0x7ff;

    if (w >= ECC_WIN && w < ECC_WIN_END) {
        /* a write to the selected endpoint over the serial bus */
        if (ram < ddrss_ecc_ep_num[a] && ddrss_ep_word(w) >= 0) {
            ddrss_ep_write(s, i, a, ram, w, val);
        }
        ddrss_update_irq(s, i);
        return;
    }
    if (!r) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-ddrss: DDRSS%u write 0x%"
                      PRIx64 " to reserved ECC aggregator 0x%" HWADDR_PRIx
                      " ignored\n", i, val, addr);
        return;
    }
    switch (w) {
    case ECC_VECTOR:
        /*
         * The sheet marks the fields R, its texts say they are written:
         * ECC_VECTOR and RD_SVBUS_ADDRESS select, RD_SVBUS starts a read
         * of the serial bus (done at once), any write clears the done.
         */
        e[addr / 4] = (val & ECC_VECTOR_RW) |
                      (val & ECC_RD_SVBUS ? ECC_RD_SVBUS_DONE : 0);
        if (val & ECC_RD_SVBUS) {
            hwaddr ra = (val >> 16) & 0xfc;

            ram = val & 0x7ff;
            s->ecc_svbus[i][a] = ra >= ECC_WIN && ra < ECC_WIN_END &&
                                 ram < ddrss_ecc_ep_num[a] ?
                                 ddrss_ep_read(s, i, a, ram, ra) : 0;
        }
        break;
    case ECC_SEC_STATUS:
    case ECC_DED_STATUS:
        /*
         * W1TS: the aggregator's pending bit, set by software; it stays
         * until software clears the endpoint's count (HW-VERIFY(safety)
         * in ti-k3-safety.c ecc_write()).
         */
        s->ecc_sw_pend[i][2 * a + (w == ECC_DED_STATUS)] |= val & r->w1ts;
        ddrss_ecc_refresh(s, i, a);
        break;
    case ECC_SEC_EN_CLR:
        e[(blk + ECC_SEC_EN_SET) / 4] &= ~(val & r->w1tc);
        break;
    case ECC_DED_EN_CLR:
        e[(blk + ECC_DED_EN_SET) / 4] &= ~(val & r->w1tc);
        break;
    case ECC_SEC_EOI:
    case ECC_DED_EOI:
        break;                  /* levels: nothing to re-pulse */
    /*
     * HW-VERIFY(ddrss): AGGR_ENABLE_SET/CLR (200h/204h) set and clear the aggregator's PARITY (bit 0) and TIMEOUT (bit 1) interrupt enables, AGGR_STATUS_SET/CLR (208h/20Ch) count the PARITY (1:0) and TIMEOUT (3:2) pending errors up and down by one per field written non-zero (saturating at 3, both registers read the count), and an enabled non-zero count drives the aggregator's uncorrected (DED) output to ESM0; TI: sheet 79 marks all four registers R but names them "interrupt enable set/clear" and "interrupt status set/clear", TRM 12.10.6.2.5 "Non-correctable interrupt (ECC_DED_INT) ... in cases of DED, parity check, redundancy check or timeout occurrence", 12.10.6.2.7.4.2 step 1 "To enable the timeout (bit 1) and parity (bit 0) bits, write 0x1 to the ECC_AGGR_ENABLE_SET register" (TI SDL SDL_ecc_aggrIntrEnableCtrl() and SDL_ecc_aggrIntrStatusCtrl() write them so); the counting and the line silent; check: on the EVM, write 0x4D200B0200 = 1, read it (1 expected), write 0x4D200B0208 = 1 twice, read 0x4D200B020C (2 expected) and ESM0 RAW for DDR0 CTL_ECC_AGGR_UNCORR (event 295: 0x00700520 bit 7; set expected by the model), then write 0x4D200B020C = 1 twice (0 expected)
     */
    case ECC_AGGR_EN_SET:
        e[addr / 4] |= val & 3;
        break;
    case ECC_AGGR_EN_CLR:
        e[(blk + ECC_AGGR_EN_SET) / 4] &= ~(val & 3);
        break;
    case ECC_AGGR_ST_SET:
    case ECC_AGGR_ST_CLR:
        for (int sh = 0; sh < 4; sh += 2) {
            uint32_t *st = &e[(blk + ECC_AGGR_ST_SET) / 4];
            uint32_t f = (*st >> sh) & 3;

            if ((val >> sh) & 3) {
                f = w == ECC_AGGR_ST_SET ? MIN(f + 1, 3) : (f ? f - 1 : 0);
            }
            *st = (*st & ~(3u << sh)) | f << sh;
        }
        break;
    default:
        e[addr / 4] = ddrss_apply(r, e[addr / 4], val);
        break;
    }
    ddrss_update_irq(s, i);
}

static uint64_t ddrss_lp4_read(void *opaque, hwaddr addr, unsigned size)
{
    TIJ7DdrssState *s = opaque;

    return s->lp4[addr / 4];
}

static void ddrss_lp4_write(void *opaque, hwaddr addr, uint64_t val,
                            unsigned size)
{
    TIJ7DdrssState *s = opaque;

    for (unsigned i = 0; i < s->num_inst; i++) {
        if (addr == LP4_CHNG_REQ(i)) {
            uint32_t old = s->lp4[addr / 4];

            val &= LP4_CHNG_REQ_MASK;
            s->lp4[addr / 4] = val;
            trace_ti_j7_ddrss_chng_req(i, val);
            if (val & ~old & LP4_CHNG_REQ_REQ) {
                /*
                 * The controller switches to frequency set REQ_TYPE and
                 * acknowledges without error; DDR is the machine's RAM:
                 * only the controller's own frequency change work
                 * (ddrss_freq_change()) shows.
                 */
                ddrss_unimp(s, i, UNIMP_FSP, "processor initiated FSP "
                            "change: acknowledged at once, no timing or "
                            "FSP switch modelled");
                ddrss_freq_change(s, i, val & 3, true);
                s->lp4[LP4_CHNG_ACK(i) / 4] = LP4_CHNG_ACK_ACK;
                ddrss_update_irq(s, i);
            } else if (!(val & LP4_CHNG_REQ_REQ)) {
                /* REQ dropped: the handshake ends, ACK falls. */
                s->lp4[LP4_CHNG_ACK(i) / 4] = 0;
            }
            return;
        }
        if (addr == LP4_CHNG_ACK(i)) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "ti-j7-ddrss: write 0x%" PRIx64 " to read-only "
                          "CHNG_DDR4_FSP_ACK of DDRSS%u ignored\n", val, i);
            return;
        }
        if (addr == LP4_REQ(i)) {
            /* written by the controller, read only for the CPU */
            qemu_log_mask(LOG_GUEST_ERROR,
                          "ti-j7-ddrss: write 0x%" PRIx64 " to read-only "
                          "FSP_CLKCHNG_REQ of DDRSS%u ignored\n", val, i);
            return;
        }
        if (addr == LP4_ACK(i)) {
            val &= LP4_CLKCHNG_ACK_MASK;
            s->lp4[addr / 4] = val;
            trace_ti_j7_ddrss_fhs_ack(i, val);
            if ((val & 1) &&
                (s->lp4[LP4_REQ(i) / 4] & LP4_REQ_PENDING)) {
                s->lp4[LP4_REQ(i) / 4] &= ~LP4_REQ_PENDING;
                s->acked[i] = 1;
            } else if (!(val & 1) && s->acked[i]) {
                uint32_t n = s->fhs_done[i];

                s->acked[i] = 0;
                ddrss_freq_change(s, i, n < ARRAY_SIZE(ddrss_fhs_type) ?
                                        ddrss_fhs_type[n] : 2, false);
                s->fhs_done[i]++;
                ddrss_fhs_next(s, i);
            }
            ddrss_update_irq(s, i);
            return;
        }
    }
    /* reserved in sheet 76: reads 0, writes ignored */
    qemu_log_mask(LOG_GUEST_ERROR, "ti-j7-ddrss: write 0x%" PRIx64
                  " to reserved ctrl_mmr_lp4 offset 0x%" HWADDR_PRIx
                  " ignored\n", val, addr);
}

static const MemoryRegionOps ddrss_cfg_ops = {
    .read = ddrss_cfg_read,
    .write = ddrss_cfg_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static const MemoryRegionOps ddrss_ss_ops = {
    .read = ddrss_ss_read,
    .write = ddrss_ss_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static const MemoryRegionOps ddrss_ecc_ops = {
    .read = ddrss_ecc_read,
    .write = ddrss_ecc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static const MemoryRegionOps ddrss_lp4_ops = {
    .read = ddrss_lp4_read,
    .write = ddrss_lp4_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

/* The registers and state of controller i, as DDRSSn_RST leaves them */
static void ddrss_inst_reset(TIJ7DdrssState *s, unsigned i)
{
    memset(s->cfg[i], 0, sizeof(s->cfg[i]));
    memset(s->ss[i], 0, sizeof(s->ss[i]));
    memset(s->ecc[i], 0, sizeof(s->ecc[i]));
    for (int k = 0; k < ARRAY_SIZE(ddrss_regs); k++) {
        const DdrssReg *r = &ddrss_regs[k];
        uint32_t *w = r->region == REG_CTL ? s->cfg[i] :
                      r->region == REG_SS ? s->ss[i] : s->ecc[i];

        w[r->offset / 4] = r->reset;
    }
    for (int k = 0; k < ARRAY_SIZE(ddrss_fs_regs); k++) {
        for (int n = 0; n < TI_J7_DDRSS_FS_COPIES; n++) {
            s->phy_fs[i][k * TI_J7_DDRSS_FS_COPIES + n] =
                s->cfg[i][DDRSS_PHY(ddrss_fs_regs[k].phy) / 4];
        }
    }
    memset(s->ecc_rid[i], 0, sizeof(s->ecc_rid[i]));
    /* endpoints: ECC_CBASS_CTRL ECC_CHECK resets to 1 (TRM 12.10.6.3.9) */
    memset(s->ecc_ep[i], 0, sizeof(s->ecc_ep[i]));
    for (int k = 0; k < TI_J7_DDRSS_ECC_AGGRS * TI_J7_DDRSS_ECC_EPS; k++) {
        s->ecc_ep[i][k * TI_J7_DDRSS_ECC_EP_REGS] = 0x2;
    }
    memset(s->ecc_cnt[i], 0, sizeof(s->ecc_cnt[i]));
    memset(s->ecc_sw_pend[i], 0, sizeof(s->ecc_sw_pend[i]));
    memset(s->ecc_svbus[i], 0, sizeof(s->ecc_svbus[i]));
    memset(s->perf[i], 0, sizeof(s->perf[i]));
    memset(s->ecc_snap[i], 0, sizeof(s->ecc_snap[i]));
    s->perf_armed[i] = 0;
    s->ecc1b_n[i] = 0;
    s->ecc_hole[i] = 0;
    s->log_valid[i] = 0;
    s->to_mode[i] = 0;
    ddrss_to_stop(s, i);
    s->fhs_done[i] = 0;
    s->acked[i] = 0;
    if (s->osc_timer[i]) {
        timer_del(s->osc_timer[i]);
    }
}

static void ti_j7_ddrss_reset_hold(Object *obj, ResetType type)
{
    TIJ7DdrssState *s = TI_J7_DDRSS(obj);

    memset(s->lp4, 0, sizeof(s->lp4));
    for (unsigned i = 0; i < TI_J7_DDRSS_MAX_INST; i++) {
        ddrss_inst_reset(s, i);
    }
    /* the memory's power-up; DDRSSn_RST leaves it (self-refresh exit) */
    /* HW-VERIFY(ddrss): a DDRSSn_RST (LPSC module reset) leaves the memory's mode registers as they were; only the power-up and an init without PWRUP_SREFRESH_EXIT (memory reset) return them to 0; TI: TRM 8.2.3.6.9 says DDRSSn_RST resets the controller's registers, the memory's side silent; check: after DDR init on the EVM read MR1 (01000100 to 0x02990280, data at 0x02990284), put DDRSS0 through a module reset at its LPSC, set PWRUP_SREFRESH_EXIT (0x02990160 bit 0) with the init settings and start again, read MR1: the same value */
    memset(s->dram_mr, 0, sizeof(s->dram_mr));
    memset(s->dram_tuf, 0, sizeof(s->dram_tuf));
    s->stale_n = 0;
    s->stale_full_logged = 0;
    /* sheet 76 resets: one EMIF (0) active, no interleaving */
    s->msmc_cfg0 = 4;
    s->msmc_cfg1 = 1;
    s->msmc_latched = 0;
}

static void ti_j7_ddrss_reset_exit(Object *obj, ResetType type)
{
    TIJ7DdrssState *s = TI_J7_DDRSS(obj);

    for (unsigned i = 0; i < s->num_inst; i++) {
        ddrss_update_irq(s, i);
    }
    ddrss_bridge_update(s);
}

/*
 * DDRSSn_RST: TRM 8.2.3.6.9 step 1 "Reset the DDRSS0 through the
 * DDRSS0_RST signal. This resets all DDR controller registers", 8.2.3.7.5
 * the same for the PHY, 8.2.3.1.8 "reset the DDRSS0, thus resetting the
 * MSMC2DDR bridge, the DDR controller, and the DDR PHY". A request the
 * controller had raised in CTRL_MMR0 goes with it; the registers software
 * writes there are CTRL_MMR0's and stay.
 * HW-VERIFY(ddrss): the DDRSSn_RST signal is the module reset of the DDRSS's LPSCs (LPSC_EMIF_DATA_n or LPSC_EMIF_CFG_n going to SwRstDisable or SyncReset: either resets) and reaches the wrapper (bridge), controller, PI and PHY registers and the three ECC aggregators; TI: TRM 8.2.3.6.9 / 8.2.3.7.5 / 8.2.3.1.8 name the signal and the bridge, controller and PHY, TRM 5.2 Table 5-11 lists the two LPSCs per DDR; which LPSC carries the reset and the aggregators silent; check: U-Boot SPL on the EVM running from MCU SRAM after DDR init: PSC0 MDCTL15 (0x00400A3C) NEXT = 0 and PTCMD (0x00400120) = 1, then NEXT = 3 and PTCMD = 1, read 0x02990000: 10460000h (START clear) means LPSC_EMIF_CFG_0 alone resets the controller; repeat with MDCTL14 (0x00400A38) alone
 */
void ti_j7_ddrss_reset_inst(TIJ7DdrssState *s, unsigned i)
{
    DdrssRoute r;

    if (i >= s->num_inst) {
        return;
    }
    /* quanta this DDRSS holds lose their ECC bookkeeping */
    ddrss_route_cfg(s, &r);
    for (int k = s->stale_n - 1; k >= 0; k--) {
        unsigned inst;
        uint64_t ba;

        ddrss_route(&r, s->stale_off[k], &inst, &ba);
        if (inst == i) {
            ddrss_stale_drop(s, k);
        }
    }
    ddrss_inst_reset(s, i);
    s->lp4[LP4_REQ(i) / 4] = 0;
    s->lp4[LP4_CHNG_ACK(i) / 4] = 0;
    ddrss_update_irq(s, i);
    ddrss_bridge_update(s);
}

/*
 * Sheet 76 14110h: DDR_CFG_LOAD 0110b makes the ComputeCluster take the
 * DDR configuration bits; after that it no longer follows its latch
 * input.
 */
void ti_j7_ddrss_load_msmc_cfg(TIJ7DdrssState *s, uint32_t cfg0,
                               uint32_t cfg1)
{
    if (s->msmc_latched) {
        return;
    }
    s->msmc_latched = 1;
    s->msmc_cfg0 = cfg0;
    s->msmc_cfg1 = cfg1;
    ddrss_bridge_update(s);
}

void ti_j7_ddrss_add_bank(TIJ7DdrssState *s, MemoryRegion *sysmem,
                          hwaddr base, MemoryRegion *ram, uint64_t size,
                          uint64_t ddr_off)
{
    TIJ7DdrssBank *b;

    assert(s->num_banks < TI_J7_DDRSS_BANKS);
    b = &s->bank[s->num_banks];
    b->base = base;
    b->off = ddr_off;
    b->size = size;
    {
        g_autofree char *name = g_strdup_printf("ti-j7-ddrss.sdram%u",
                                                s->num_banks);

        memory_region_init_alias(&b->ram, OBJECT(s), name, ram, 0, size);
        memory_region_add_subregion(&s->ddr_root, ddr_off, &b->ram);
    }
    for (int k = 0; k < 2; k++) {
        g_autofree char *name = g_strdup_printf("ti-j7-ddrss.bridge%u-%s",
                                                s->num_banks,
                                                k ? "watch" : "beyond");

        b->ov[k].s = s;
        memory_region_init_io(&b->ov[k].mr, OBJECT(s), &ddrss_bridge_ops,
                              &b->ov[k], name, size);
        memory_region_set_enabled(&b->ov[k].mr, false);
        memory_region_add_subregion_overlap(sysmem, base, &b->ov[k].mr,
                                            1 + k);
    }
    s->num_banks++;
    ddrss_bridge_update(s);
}

/* The DDR space offset DDRSS<i> serves at its own address @ba, or -1 */
static uint64_t ddrss_unroute(TIJ7DdrssState *s, unsigned i, uint64_t ba)
{
    uint64_t off = UINT64_MAX, chk;
    unsigned inst;
    DdrssRoute r;

    ddrss_route_cfg(s, &r);
    if (r.n <= 1 || !r.ni) {
        off = ba;
    } else {
        for (unsigned k = 0; k < r.ni; k++) {
            if (r.il[k] == i && (r.win == UINT64_MAX ||
                                 ba < r.win / r.ni / r.gran * r.gran)) {
                off = ((ba / r.gran) * r.ni + k) * r.gran + ba % r.gran;
            }
        }
        if (off == UINT64_MAX && i == r.sep && r.win != UINT64_MAX) {
            uint64_t share = r.sep_il ? r.win / r.ni : 0;

            off = ba >= share ? ba - share + r.win : UINT64_MAX;
        }
    }
    if (off == UINT64_MAX) {
        return off;
    }
    ddrss_route(&r, off, &inst, &chk);
    return inst == i && chk == ba ? off : UINT64_MAX;
}

/*
 * The "test-edc-err" write (TRM 8.2.3.1.7): the command's 256-bit quantum
 * at Address[34:5] goes to the SDRAM as a normal write through the bridge
 * (its address check, inline ECC, the write counters). It carries the data
 * already there: a 1-bit error "will be corrected and written to the
 * SDRAM" (unchanged), a 2-bit one "executed on the SDRAM interface as a
 * normal write and the data inside the SDRAM will be corrupted": the
 * input's bit position and the next one (of the quantum's 256 bits,
 * little endian, counted modulo 256) flipped. A quantum no DDRSS address
 * of the current routing maps to is not written.
 */
static void ddrss_edc_write(TIJ7DdrssState *s, unsigned i, uint64_t ba,
                            unsigned pos, bool dbl)
{
    TIJ7DdrssOverlay o = { .s = s, .off = 0 };
    uint64_t off;
    uint64_t q[4];
    uint8_t armed;

    /* no SDRAM behind an unrealized DDRSS (a QOM property walk sets it) */
    if (!DEVICE(s)->realized) {
        return;
    }
    off = ddrss_unroute(s, i, ba & ~31ull);
    if (off == UINT64_MAX) {
        return;
    }
    for (int k = 0; k < 4; k++) {
        q[k] = ddrss_ram_ldq(s, off + 8 * k);
    }
    if (dbl) {
        for (unsigned b = pos; b < pos + 2; b++) {
            q[(b & 0xff) / 64] ^= 1ull << (b & 63);
        }
    }
    /* one write command: the counters see the first of the four words */
    armed = s->perf_armed[i];
    for (int k = 0; k < 4; k++) {
        ddrss_bridge_rw(&o, off + 8 * k, &q[k], 8, true,
                        MEMTXATTRS_UNSPECIFIED);
        s->perf_armed[i] = 0;
    }
    s->perf_armed[i] = armed;
}

/*
 * Test inputs: what no register of TI's can cause (TRM 8.2.3.1.5 an
 * unsupported VBUSM.C opcode, 8.2.3.1.7 an EDC error on write data, the
 * controller's and PHY's global error lines).
 * "test-opcode-err" = index << 28 | opcode << 12 | Route ID: one command
 * with an unsupported opcode reaches DDRSS<index>: OERR, the first one's
 * opcode and Route ID in V2A_OERR_LOG; "it discards the command".
 * "test-edc-err" = index << 60 | double << 59 | bit position << 48 |
 * Route ID << 36 | address: one write whose data has a 1-bit (corrected,
 * counted in V2A_1B_ERR_CNT, logged in V2A_1B_ERR_LOG1/2) or 2-bit
 * (V2A_2B_ERR_LOG1/2) EDC error, each "through the ECC aggregator
 * interrupts"; the write itself: ddrss_edc_write().
 * HW-VERIFY(ddrss): an EDC error on the bridge's write data sets the V2A_EDC_CTRL pending bit (bit 4) of the DDRSSn_ECC_AGGR_CTL aggregator's SEC (1-bit) or DED (2-bit) status; TI: TRM 8.2.3.1.7 "indicates a single bit error through the ECC aggregator interrupts", sheet 79 ecc_aggr 40h/140h bit 4 V2A_EDC_CTRL_PEND in the first aggregator block, which aggregator and endpoint report it silent; check: inject an EDC error with the aggregator's own error injection (ECC_VECTOR 0x4D200B0008 = endpoint 4, its control register through the serial bus, TRM ECC Aggregator chapter), write a word to DDR, read 0x4D200B0040: bit 4 set means the model is right
 */
static void ddrss_test_set(Object *obj, Visitor *v, const char *name,
                           void *opaque, Error **errp)
{
    TIJ7DdrssState *s = TI_J7_DDRSS(obj);
    uint64_t val;
    unsigned i;

    if (!visit_type_uint64(v, name, &val, errp)) {
        return;
    }
    if (!strcmp(name, "test-axi-hang")) {
        s->test_axi_hang = val;
        for (i = 0; i < s->num_inst; i++) {
            /* the pending command goes: the counter stops, no timeout */
            if (!(val & (1u << i))) {
                ddrss_to_stop(s, i);
            }
        }
        ddrss_bridge_update(s);
    } else if (!strcmp(name, "test-global-err")) {
        s->test_global_err = val;
        for (i = 0; i < s->num_inst; i++) {
            ddrss_update_irq(s, i);
        }
    } else if (!strcmp(name, "test-dram-temp")) {
        /* a new refresh rate sets the memory's TUF (JEDEC LPDDR4 MR4) */
        uint32_t old = s->test_dram_temp;

        s->test_dram_temp = val & 0x7777;
        for (i = 0; i < s->num_inst; i++) {
            if (((old ^ s->test_dram_temp) >> (4 * i)) & 7) {
                s->dram_tuf[i] = 3;
                ddrss_tempchk(s, i);
                ddrss_update_irq(s, i);
            }
        }
    } else if (!strcmp(name, "test-opcode-err")) {
        i = (val >> 28) & 0xf;
        if (i < s->num_inst) {
            uint32_t *ss = s->ss[i];

            if (!(s->log_valid[i] & LOG_OERR)) {
                s->log_valid[i] |= LOG_OERR;
                ss[SS_V2A_OERR_LOG / 4] = val & 0x3ffff;
            }
            ss[SS_V2A_INT_RAW / 4] |= SS_V2A_OERR;
            ddrss_update_irq(s, i);
        }
    } else {
        i = val >> 60;
        if (i < s->num_inst) {
            uint32_t *ss = s->ss[i];
            uint32_t rid = (val >> 36) & 0xfff;
            uint32_t adr = (val >> 5) & 0x3fffffff;     /* Address[34:5] */
            bool dbl = val & (1ull << 59);

            if (!dbl) {
                ss[SS_V2A_1B_ERR_CNT / 4] =
                    MIN((ss[SS_V2A_1B_ERR_CNT / 4] & 0xffff) + 1, 0xffff);
            }
            if (!dbl && !(s->log_valid[i] & LOG_EDC1B)) {
                s->log_valid[i] |= LOG_EDC1B;
                ss[SS_V2A_1B_ERR_LOG1 / 4] = ((val >> 48) & 0x1ff) << 16 |
                                             rid;
                ss[SS_V2A_1B_ERR_LOG2 / 4] = adr;
            } else if (dbl && !(s->log_valid[i] & LOG_EDC2B)) {
                s->log_valid[i] |= LOG_EDC2B;
                ss[SS_V2A_2B_ERR_LOG1 / 4] = rid;
                ss[SS_V2A_2B_ERR_LOG2 / 4] = adr;
            }
            /*
             * the CTL aggregator's endpoint 4 (sheet 79 V2A_EDC_CTRL_PEND)
             * counts it: a corrected or an uncorrected pending error
             */
            ddrss_cnt_add(&ddrss_ep_cnt(s, i, 0, ECC_CTL_V2A_EDC_EP)
                          [dbl ? EP_UNC : EP_COR], 1);
            ddrss_ecc_refresh(s, i, 0);
            ddrss_update_irq(s, i);
            ddrss_edc_write(s, i, val & 0xfffffffffull, (val >> 48) & 0x1ff,
                            dbl);
        }
    }
}

static void ddrss_test_get(Object *obj, Visitor *v, const char *name,
                           void *opaque, Error **errp)
{
    TIJ7DdrssState *s = TI_J7_DDRSS(obj);
    uint64_t val = !strcmp(name, "test-axi-hang") ? s->test_axi_hang :
                   !strcmp(name, "test-global-err") ? s->test_global_err :
                   !strcmp(name, "test-dram-temp") ? s->test_dram_temp : 0;

    visit_type_uint64(v, name, &val, errp);
}

static void ti_j7_ddrss_realize(DeviceState *dev, Error **errp)
{
    TIJ7DdrssState *s = TI_J7_DDRSS(dev);
    SysBusDevice *sbd = SYS_BUS_DEVICE(dev);

    if (s->num_inst < 1 || s->num_inst > TI_J7_DDRSS_MAX_INST) {
        error_setg(errp, "ti-j7-ddrss: num-inst must be 1..%d",
                   TI_J7_DDRSS_MAX_INST);
        return;
    }
    for (unsigned i = 0; i < s->num_inst; i++) {
        g_autofree char *name = g_strdup_printf("ti-j7-ddrss%u.cfg", i);

        /* opaque is the region itself: its index is the controller's */
        memory_region_init_io(&s->cfg_mr[i], OBJECT(s), &ddrss_cfg_ops,
                              &s->cfg_mr[i], name, TI_J7_DDRSS_CFG_SIZE);
        sysbus_init_mmio(sbd, &s->cfg_mr[i]);
    }
    for (unsigned i = 0; i < s->num_inst; i++) {
        g_autofree char *name = g_strdup_printf("ti-j7-ddrss%u.ss-cfg", i);

        memory_region_init_io(&s->ss_mr[i], OBJECT(s), &ddrss_ss_ops,
                              &s->ss_mr[i], name, TI_J7_DDRSS_SS_SIZE);
        sysbus_init_mmio(sbd, &s->ss_mr[i]);
    }
    memory_region_init_io(&s->lp4_mr, OBJECT(s), &ddrss_lp4_ops, s,
                          "ti-j7-ddrss.ctrl-mmr-lp4", TI_J7_DDRSS_LP4_SIZE);
    sysbus_init_mmio(sbd, &s->lp4_mr);
    for (unsigned i = 0; i < s->num_inst; i++) {
        g_autofree char *name = g_strdup_printf("ti-j7-ddrss%u.ecc-aggr", i);

        memory_region_init_io(&s->ecc_mr[i], OBJECT(s), &ddrss_ecc_ops,
                              &s->ecc_mr[i], name, TI_J7_DDRSS_ECC_SIZE);
        sysbus_init_mmio(sbd, &s->ecc_mr[i]);
    }
    for (unsigned i = 0; i < s->num_inst * TI_J7_DDRSS_IRQS; i++) {
        sysbus_init_irq(sbd, &s->irq[i]);
    }
    for (unsigned i = 0; i < s->num_inst; i++) {
        s->osc_timer[i] = timer_new_ns(QEMU_CLOCK_VIRTUAL, ddrss_osc_timer_cb,
                                       &s->cfg_mr[i]);
        s->to_timer[i] = timer_new_ns(QEMU_CLOCK_VIRTUAL, ddrss_to_cb,
                                      &s->cfg_mr[i]);
    }
    /* the model's DDR space: the banks at their offsets (64 GiB) */
    memory_region_init(&s->ddr_root, OBJECT(s), "ti-j7-ddrss.ddr-space",
                       64 * GiB);
    address_space_init(&s->ddr_as, &s->ddr_root, "ti-j7-ddrss-sdram");
}

static void ti_j7_ddrss_init(Object *obj)
{
    static const char *const names[] = {
        "test-axi-hang", "test-global-err", "test-opcode-err", "test-edc-err",
        "test-dram-temp",
    };
    TIJ7DdrssState *s = TI_J7_DDRSS(obj);

    /* every memory at refresh rate 1x (MR4 03h), normal temperature */
    s->test_dram_temp = 0x3333;

    for (int k = 0; k < ARRAY_SIZE(names); k++) {
        object_property_add(obj, names[k], "uint64", &uint64_type_info,
                            ddrss_test_get, ddrss_test_set, NULL, NULL);
    }
}

static int ti_j7_ddrss_post_load(void *opaque, int version_id)
{
    TIJ7DdrssState *s = opaque;

    for (unsigned i = 0; i < s->num_inst; i++) {
        /* the periodic timer restarts its count (not migrated) */
        ddrss_osc_timer_update(s, i);
        if (s->to_due[i]) {
            timer_mod(s->to_timer[i], s->to_due[i]);
        }
        ddrss_update_irq(s, i);
    }
    ddrss_bridge_update(s);
    return 0;
}

static bool ti_j7_ddrss_to_needed(void *opaque)
{
    TIJ7DdrssState *s = opaque;

    for (unsigned i = 0; i < s->num_inst; i++) {
        if (s->to_due[i]) {
            return true;
        }
    }
    return false;
}

static const VMStateDescription vmstate_ti_j7_ddrss_to = {
    .name = TYPE_TI_J7_DDRSS "/bus-timeout",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_j7_ddrss_to_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_INT64_ARRAY(to_due, TIJ7DdrssState, TI_J7_DDRSS_MAX_INST),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_j7_ddrss = {
    .name = TYPE_TI_J7_DDRSS,
    .version_id = 7,
    .minimum_version_id = 7,    /* 7: MR4 TUF and temperature input */
    .post_load = ti_j7_ddrss_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_2DARRAY(cfg, TIJ7DdrssState, TI_J7_DDRSS_MAX_INST,
                               TI_J7_DDRSS_CFG_SIZE / 4),
        VMSTATE_UINT32_2DARRAY(ss, TIJ7DdrssState, TI_J7_DDRSS_MAX_INST,
                               TI_J7_DDRSS_SS_SIZE / 4),
        VMSTATE_UINT32_2DARRAY(ecc, TIJ7DdrssState, TI_J7_DDRSS_MAX_INST,
                               TI_J7_DDRSS_ECC_SIZE / 4),
        VMSTATE_UINT32_ARRAY(lp4, TIJ7DdrssState, TI_J7_DDRSS_LP4_SIZE / 4),
        VMSTATE_UINT32_ARRAY(fhs_done, TIJ7DdrssState, TI_J7_DDRSS_MAX_INST),
        VMSTATE_UINT32_ARRAY(acked, TIJ7DdrssState, TI_J7_DDRSS_MAX_INST),
        VMSTATE_UINT32_2DARRAY(phy_fs, TIJ7DdrssState, TI_J7_DDRSS_MAX_INST,
                               TI_J7_DDRSS_FS_REGS * TI_J7_DDRSS_FS_COPIES),
        VMSTATE_UINT16_2DARRAY(ecc_rid, TIJ7DdrssState, TI_J7_DDRSS_MAX_INST,
                               TI_J7_DDRSS_RID_LINES),
        VMSTATE_UINT32_2DARRAY(perf, TIJ7DdrssState, TI_J7_DDRSS_MAX_INST, 4),
        VMSTATE_UINT8_ARRAY(perf_armed, TIJ7DdrssState, TI_J7_DDRSS_MAX_INST),
        VMSTATE_UINT32_2DARRAY(ecc1b_adr, TIJ7DdrssState,
                               TI_J7_DDRSS_MAX_INST, 2),
        VMSTATE_UINT32_2DARRAY(ecc1b_msk, TIJ7DdrssState,
                               TI_J7_DDRSS_MAX_INST, 2),
        VMSTATE_UINT8_ARRAY(ecc1b_n, TIJ7DdrssState, TI_J7_DDRSS_MAX_INST),
        VMSTATE_UINT32_2DARRAY(ecc_snap, TIJ7DdrssState,
                               TI_J7_DDRSS_MAX_INST, 6),
        VMSTATE_UINT8_ARRAY(ecc_hole, TIJ7DdrssState, TI_J7_DDRSS_MAX_INST),
        VMSTATE_UINT64_ARRAY(stale_off, TIJ7DdrssState, TI_J7_DDRSS_STALE),
        VMSTATE_UINT64_ARRAY(stale_good, TIJ7DdrssState, TI_J7_DDRSS_STALE),
        VMSTATE_UINT32(stale_n, TIJ7DdrssState),
        VMSTATE_UINT8_ARRAY(log_valid, TIJ7DdrssState, TI_J7_DDRSS_MAX_INST),
        VMSTATE_UINT8_ARRAY(to_mode, TIJ7DdrssState, TI_J7_DDRSS_MAX_INST),
        VMSTATE_UINT8_2DARRAY(dram_mr, TIJ7DdrssState, TI_J7_DDRSS_MAX_INST,
                              TI_J7_DDRSS_DRAM_MRS),
        VMSTATE_UINT32_2DARRAY(ecc_ep, TIJ7DdrssState, TI_J7_DDRSS_MAX_INST,
                               TI_J7_DDRSS_ECC_EP_WORDS),
        VMSTATE_UINT8_2DARRAY(ecc_cnt, TIJ7DdrssState, TI_J7_DDRSS_MAX_INST,
                              TI_J7_DDRSS_ECC_EP_CNTS),
        VMSTATE_UINT8_2DARRAY(ecc_sw_pend, TIJ7DdrssState,
                              TI_J7_DDRSS_MAX_INST,
                              TI_J7_DDRSS_ECC_AGGRS * 2),
        VMSTATE_UINT32_2DARRAY(ecc_svbus, TIJ7DdrssState,
                               TI_J7_DDRSS_MAX_INST, TI_J7_DDRSS_ECC_AGGRS),
        VMSTATE_UINT32(msmc_cfg0, TIJ7DdrssState),
        VMSTATE_UINT32(msmc_cfg1, TIJ7DdrssState),
        VMSTATE_UINT8(msmc_latched, TIJ7DdrssState),
        VMSTATE_UINT8(test_axi_hang, TIJ7DdrssState),
        VMSTATE_UINT32(test_global_err, TIJ7DdrssState),
        VMSTATE_UINT8_ARRAY(dram_tuf, TIJ7DdrssState, TI_J7_DDRSS_MAX_INST),
        VMSTATE_UINT32(test_dram_temp, TIJ7DdrssState),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_j7_ddrss_to,
        NULL
    },
};

static const Property ti_j7_ddrss_props[] = {
    DEFINE_PROP_UINT32("num-inst", TIJ7DdrssState, num_inst, 4),
    /* ti,ddr-fhs-cnt of TI's dts (k3-j784s4-ddr-evm-lp4-4266.dtsi) */
    DEFINE_PROP_UINT32("fhs-cnt", TIJ7DdrssState, fhs_cnt, 5),
};

static void ti_j7_ddrss_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    for (int k = 0; k < ARRAY_SIZE(ddrss_regs); k++) {
        const DdrssReg *r = &ddrss_regs[k];

        assert(r->region < REG_KINDS && r->offset < ddrss_size[r->region]);
        ddrss_idx[r->region][r->offset / 4] = k + 1;
    }
    for (int k = 0; k < ARRAY_SIZE(ddrss_fs_regs); k++) {
        ddrss_fs_idx[DDRSS_PHY(ddrss_fs_regs[k].phy) / 4] = k + 1;
    }
    dc->realize = ti_j7_ddrss_realize;
    rc->phases.hold = ti_j7_ddrss_reset_hold;
    rc->phases.exit = ti_j7_ddrss_reset_exit;
    device_class_set_props(dc, ti_j7_ddrss_props);
    dc->vmsd = &vmstate_ti_j7_ddrss;
}

static const TypeInfo ti_j7_ddrss_info = {
    .name = TYPE_TI_J7_DDRSS,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIJ7DdrssState),
    .instance_init = ti_j7_ddrss_init,
    .class_init = ti_j7_ddrss_class_init,
};

static void ti_j7_ddrss_register_types(void)
{
    type_register_static(&ti_j7_ddrss_info);
}

type_init(ti_j7_ddrss_register_types)
