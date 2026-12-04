/*
 * TI J784S4 (TDA4VH) SoC model: the A72 side, for a direct Linux boot
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Addresses, sizes and GIC SPIs: TI's device tree in mainline Linux v7.3
 *   (c03c1a14507d), arch/arm64/boot/dts/ti/k3-j784s4.dtsi,
 *   k3-j784s4-j742s2-common.dtsi (the cbass_main and cbass_mcu_wakeup
 *   bus ranges), k3-j784s4-j742s2-main-common.dtsi, k3-j784s4-main.dtsi,
 *   k3-j784s4-j742s2-mcu-wakeup-common.dtsi and k3-j784s4-evm.dts
 *   (GPL-2.0-only OR MIT; read as a reference, nothing copied).
 * - Checked against the dtb the guest really uses: TI's Processor SDK Linux
 *   J784S4 11.02.02.05 (ti-linux 6.12.57), boot/dtb/ti/k3-j784s4-evm.dtb,
 *   SHA-256 c148833a...0500, by a map check script:
 *   every enabled node's reg lands on a model or a named unimplemented
 *   region. TI's dtb has one block mainline lacks, mux-controller@a40000.
 * - Secure proxy threads of the A72 hosts: TI's TISCI documentation,
 *   J784S4 "sec_proxy.html" and "hosts.html" (TISCI 12.02.x, the
 *   "latest" pages read 2026-11-27): A72_k owns threads 5k..5k+4 (read
 *   notify, read response, write high priority, write low priority, write
 *   notify_resp). Linux's ti_sci (host 12, A72_2) receives on 11 and sends
 *   on 13.
 * - System counter: TF-A plat/ti/common/include/ti_platform_defs.h
 *   (K3_GTC_BASE 0x00a90000, fallback 200 MHz) and U-Boot's
 *   k3-j784s4-r5.dtsi (GTC clock assigned 200 MHz).
 * - The memory map page, docs/j784s4/soc/memory-map.md.
 * - Pattern (not code) taken from hw/arm/ti-am64x.c of the AM64x series.
 *
 * What is modelled
 * ----------------
 * - 8 Cortex-A72, MPIDR 0x000-0x003 and 0x100-0x103 (two clusters of four),
 *   EL3 and EL2, PMU. CPUs 1-7 start powered off and come up through
 *   QEMU's PSCI (SMC conduit, set by the machine's arm_load_kernel()).
 *   No QEMU CPU_CLUSTER objects: all eight are identical and share one
 *   address space; the cluster split lives in MPIDR only.
 * - GIC-500 as QEMU's GICv3: GICD 0x01800000, GICR 0x01900000 (8 x 128 KiB),
 *   992 interrupt lines (960 SPIs), security extensions on. Timer PPIs 13
 *   (secure phys), 14 (NS phys), 11 (virt), 10 (hyp), maintenance PPI 9 and
 *   PMU PPI 7 wired as in hw/arm/virt.c. LPIs on, QEMU's TCG ITS
 *   (arm-gicv3-its) at 0x01820000 as TI's dtb's gic_its node.
 * - MSMC SRAM 8 MiB at 0x70000000 and MCU SRAM 1 MiB at 0x41c00000, as RAM.
 *   DDR is mapped by the machine.
 * - UARTs: the series' ti-am64-uart (16550 core, regshift 2) for main_uart0-9,
 *   mcu_uart0 and wkup_uart0. QEMU serial ports, in this order:
 *     serial_hd(0) = the console UART, property console-uart (default 8:
 *                    main_uart8, the EVM console, ttyS2; a board may
 *                    set another, e.g. 4 for main_uart4)
 *     serial_hd(1) = mcu_uart0, serial_hd(2) = wkup_uart0,
 *     serial_hd(3..11) = the other main UARTs in index order (for the
 *                    EVM: main_uart0..7, then main_uart9).
 *   A UART without a serial port has no chardev (output discarded).
 * - Secure proxy secure_proxy_main (target data 0x32c00000, rt 0x32400000,
 *   scfg 0x32800000, SPI 37), with 256 threads, 1 MiB regions and the
 *   A72 hosts' firmware-to-host threads {5k, 5k+1 : k = 0..7} as SoC data.
 *   Its MMRS register block (sysbus region 0) has no known J784S4 address
 *   and is left unmapped.
 * - The DMSC (TISCI) with soc = "j784s4", receiving on thread 13 and
 *   answering on 11, no secure threads, no AM64x CPU ids.
 * - WKUP CTRL_MMR0 at 0x43000000 (ti-k3-ctrlmmr, AM64x registers off):
 *   JTAGID at 0x43000014 = 0x0bb8002f. The pads (PADCONFIGn, partition 7)
 *   of CTRL_MMR0 (0x0011c000) and WKUP CTRL_MMR0 (0x4301c000), the timer
 *   pin selects, PCIEn_CTRL and ACSPCIEn_CTRL are stored registers with
 *   sheet 76's resets and R/W bits (j784s4_ctrlmmr_regs); every partition
 *   has its LOCKn_KICK0/1, enforced with ctrlmmr-lock.
 *   Every other sheet-76 register of the three CTRL_MMRs, except the
 *   clock selects and controls and the ENETn_CTRL port modes, is a stub
 *   (j784s4_ctrlmmr_stubs: reset, per-field access, SET/CLR pairs, logged
 *   once under -d unimp); all partitions with *_PROXY copies serve them
 *   at + 0x2000. MCU_WARM_RST_CTRL 0110 is a warm reset (SW_MCU_WARMRST).
 * - CTRL_MMR0 (0x00100000) and MCU CTRL_MMR0 (0x40f00000), ti-k3-ctrlmmr:
 *   the Ethernet port mode registers stored (MCU_ENET_CTRL,
 *   CPSW2_ENET1_CTRL, ENET1-8_CTRL), MCU MAC_ID0/1 read-only from the MCU
 *   CPSW's -nic MAC (sheet 76_CTRL_MMR0, measured; see the
 *   J784S4_MCU_MAC_ID0 comment).
 *
 * - I2C: main_i2c0-6, mcu_i2c0-1, wkup_i2c0 (ti-k3-i2c: TRM 12.1.3,
 *   workbook sheet 131), to the GIC, the R5 VIMs and MAIN2MCU_LVL; the
 *   machines attach the board's targets (see j784s4_i2c[]).
 * - Interrupt routers main_gpio_intr, wkup_gpio_intr and main_navss_intr
 *   (ti-k3-intr), programmed by the DMSC on RM_IRQ_SET; see
 *   j784s4_intr[] for their sources.
 * - GPIO: main_gpio0/2/4/6 and wkup_gpio0/1 (ti-k3-gpio), 66 and 89 pins,
 *   bank interrupts into the GPIOMUX routers; see j784s4_gpio[]. Board
 *   pull-ups per instance: -global ti-j784s4.<name>-pull-up-lo/-hi=<mask>
 *   (aliases of the instance's pull-up-lo/-hi).
 * - Main NAVSS INTA (ti-k3-inta) and ring accelerator (ti-k3-ringacc),
 *   configured by the DMSC (RM_IRQ_SET event maps, RM_RING_CFG); see
 *   ti_j784s4_realize_navss().
 * - main_udmap (ti-k3-udmap): GCFG and the channel RT regions, the
 *   block-copy engine over the main ring accelerator, configured by the
 *   DMSC (RM_UDMAP_*, RM_PSIL_*); see ti_j784s4_realize_udma().
 * - dru0 (ti-k3-dru): COMPUTE_CLUSTER0 DRU0 at 0x6D000000, direct TR
 *   submission, its channel events into the INTAs; see
 *   ti_j784s4_realize_dru().
 * - MCU NAVSS: a second ring accelerator (TISCI 328, 286 rings) and UDMAP
 *   (329) at TI's dtb addresses, their events into the main INTA (321,
 *   the dtb's msi-parent), configured by the same DMSC handlers; see
 *   ti_j784s4_realize_mcu_navss() for the resets (register spreadsheet
 *   sheets 200, 192 and 208).
 * - MCU_CPSW0 (0x46000000, once the SoC has the MCU UDMAP) and main
 *   CPSW1 (0x0c200000), the two CPSW2G, as ti-k3-cpsw with a DP83867 PHY
 *   each, and CPSW9G (main_cpsw0, 0x0c000000), the same type with 8
 *   ports, PHYs per port by machine property (defaults: DP83867 stand-ins
 *   on ports 1-4, VSC8514 on ports 5-8, as TI's quad-port board);
 *   packets over PSI-L, the -nic
 *   options in a fixed order (MCU, CPSW1, CPSW9G ports 1-8); see
 *   ti_j784s4_realize_cpsw().
 * - Security accelerators: the engine enable registers of the MCU SA3UL
 *   (0x40900000) and the main SA2UL (0x04e00000) as ti-sa2ul, the main
 *   one also with its AES, 3DES, SHA and authenc engines as TI's Linux
 *   sa2ul.c drives them over PSI-L on the main UDMAP; their EIP-76 TRNGs
 *   (0x40910000, 0x04e10000) as ti-sa2ul-trng, their ECC aggregators
 *   (secure boot's hashing and signature checks are the DMSC's, in C);
 *   see ti_j784s4_realize_sa2ul().
 * - Mailboxes: mailbox0_cluster0-11 (0x31f80000 + 0x1000 k) and
 *   mailbox1_cluster0-11 (0x31f90000 + 0x1000 k), 0x200 each, as the
 *   series' ti-mailbox with REVISION 0x66FCA100, 4 users, 16 FIFOs of
 *   depth 4 (SPRUJ52E Table 7-1, sheet NAVSS0_MAILBOX_0). Their user
 *   interrupts belong on NAVSS0_INTR_0 inputs 436 - 4k + u (mailbox0)
 *   and 484 - 4k + u (mailbox1) (TISCI 12.02.03 interrupt_cfg, dev 283;
 *   research note 2026-11-27-milestone2 2.2), wired there.
 * - Hardware spinlock hwspinlock (0x30e00000, 256 locks): ti-k3-hwspinlock
 *   (sheet NAVSS0_SPINLOCK_0; node hwlock@30e00000 in
 *   k3-j784s4-j742s2-main-common.dtsi); MAIN PSC0 LPSC 0's module reset
 *   frees its locks and resets the mailboxes
 *   (ti_j784s4_connect_spinlock_lpsc()).
 * - GPMC0 (0x05390000, 1 KB, and its data window 0x20000000, 128 MB):
 *   ti-k3-gpmc (sheet 127_GPMC0; TRM 12.3.4), next to ELM0's ti-k3-elm,
 *   ti_j784s4_realize_elm_gpmc().
 * - DMPAC0_CTSET_0 (0x0F420000, 8 KB): ti-k3-ctset2 (register workbook
 *   sheet 85_DMPAC0_CTSET_0; TRM 6.8, 13.3.6), over the TRM map's
 *   DMPAC0_CTSET2_WRAP_CFG_CTSET2_CFG; its interrupt goes to the DMPAC
 *   INTD's input 193 (CTSET_PULSE).
 * - DMPAC0_INTD_0 (0x0F401000, 4 KB): ti-k3-dmpac-intd (sheet
 *   92_DMPAC0_INTD_0; TRM 6.7.2.4 for the block), see
 *   ti_j784s4_realize_dmpac_intd().
 * - DMPAC0_DOF_0 (DOFCORE MMRs 0x0F480000, 4 KB; engine memories
 *   0x0F4C0000, 256 KB): ti-k3-dmpac-dof (sheet 86_DMPAC0_DOF_0; TRM
 *   6.8): registers and the HTS start, no flow engine; its INTD
 *   outputs go to DMPAC0_INTD_0 inputs 0-4, its start input is not
 *   connected.
 * - DMPAC0_DRU_0 (0x0F600000, 1 MB): ti-k3-dru as the DMPAC's UTC (sheet
 *   87_DMPAC0_DRU_0): 32 channels' configuration, enable and teardown,
 *   events into DMPAC0_INTD_0 inputs 96-192; TRs from the main UDMA's
 *   external channels over PSI-L (threads C8E0h-C8FFh).
 * - CODEC0/CODEC1 VBUSM write bandwidth limiters (0x48001000, 0x4800F000,
 *   4 KB each): ti-k3-bwlim (register workbook sheets
 *   26/27_cnm_wave521cl_main_0/1_pri_m_v), over the TRM map's
 *   IAM_CNM_WAVE521CL_MAIN_0/1_PRI_M_VBUSM_W_BW_LIMITER0_REGS.
 *   HW-VERIFY(bwlim): CODEC1's limiter answers on TDA4VP88 too (the codec itself is left out there); TI: silent; check: on a TDA4VP88 read 0x4800F000 = 0x66602100.
 * - CODEC0/CODEC1 VBUSM read bandwidth limiters (0x48000000, 0x4800E000,
 *   4 KB each): ti-k3-bwlim with "read" set, over the TRM map's
 *   IAM_CNM_WAVE521CL_MAIN_0/1_PRI_M_VBUSM_R_BW_LIMITER0_REGS.
 *   HW-VERIFY(bwlim): the codecs' read limiters have the layout of the GPU's read limiter (sheet 133_Igpu_main_0_m0_vbusm_r_asyn: RD_* at 0x100/0x300, the fields of sheets 26/27); TI: the workbook has no sheet for them, only the TRM map's regions; check: on the EVM read 0x48000000 = 0x66602100, 0x48000120 = 0x04000000, 0x48000300 = 0x40.
 * - Compute cluster debug wrapper CTSETs (cluster 0x4C30100000, C71x
 *   AN_4-7 0x4C33000000 + n x 1 MB, AN_4-7 CPAC0 + 0x8000): nine more
 *   ti-k3-ctset2 (sheet 061), see ti-j784s4-ccdebug.c.
 * - DM timers main_timer0-19, mcu_timer0-9 (ti-k3-dmtimer-v2) and RTI
 *   watchdogs watchdog0-18, mcu_watchdog0-1 (ti-k3-rti): see
 *   ti_j784s4_realize_timers().
 * - OSPI: ospi0 (0x47040000, data 0x5_0000_0000, SPI 840) and ospi1
 *   (0x47050000, data 0x7_0000_0000, SPI 841), QEMU's Versal Cadence OSPI
 *   with TI's properties; see ti_j784s4_realize_ospi(). The flashes are
 *   the machine's.
 * - main_sdhci0 (eMMC) and main_sdhci1 (SD slot): QEMU's SDHCI with its
 *   TI extensions ("ti-k3": spec 4.10, presets, vendor register) and the
 *   series' ti-k3-sdhci-phy for their SS windows, whose CTL_CFG registers
 *   give the hosts' capabilities and presets; the machine puts an eMMC and
 *   an SD card on them: see ti_j784s4_realize_sdhci().
 * - DSS_EDP0's DisplayPort TX mhdp (0x0a000000, 0x30a00, SPI 614):
 *   cdns-mhdp8546, its APB registers and a stand-in for the uCPU firmware,
 *   no DP sink; see ti_j784s4_realize_mhdp().
 * - DSS0's DISPC registers dss0 (0x04a00000, 0x120000, SPI 602-605 and
 *   610-613): ti-k3-dss, frame timing, interrupts and the VP safety
 *   checks, no pixels; see ti_j784s4_realize_dss().
 * - VPAC0 / VPAC1 (0x03800000 / 0x03c00000, 2 MiB each, SPI 168-173 /
 *   622-627): every register of the workbook sheet 248 with its reset,
 *   the INTD, HTS pipelines run to done with no pixels, LDC BUSY, the
 *   GLBCE warm-up; see ti_j784s4_realize_vpac() and
 * docs/j784s4/blocks/vpac/model.md.
 *   Their UTC DRUs (ti-k3-dru: UTC0 0x03A00000 / 0x03E00000, UTC1
 *   0x03B00000 / 0x03F00000) with their events into the VPAC INTD and
 *   their TRs from the main UDMA's external channels over PSI-L
 *   (threads C820h-C8DFh); see ti_j784s4_realize_vpac_utc().
 *
 * What is unimplemented
 * ---------------------
 * Every other block TI's device tree describes is an unimplemented-device
 * region named by its DT label (or by TI's bus window), so accesses are
 * logged with -d unimp, read as zero and never abort. Two layers: TI's bus
 * windows (priority -2000) and, above them, the single blocks (-1000). Real
 * devices sit above both. Included: the GIC-500's
 * GICC/GICH/GICV (0x6f000000), the GTC (0x00a90000), the TISCI debug
 * region (0x44083000, sms "debug_messages": unimplemented, so a debugfs
 * read shows up in the log), the GPIO bus window around the main GPIO
 * modules, SPI, the rest of main_sdhci0 and
 * main_sdhci1 beyond their 0x100 standard registers, the FSS
 * around OSPI, ESMs, NAVSS (but the main INTA, ring accelerator and
 * main_udmap's GCFG and RT regions, and the MCU NAVSS's ring
 * accelerator and UDMAP GCFG and RT regions), the MCU NAVSS's other
 * blocks (its INTA, proxies, secure proxy), PCIe,
 * USB, display, R5F/C7x windows, the FSS data windows other than the
 * two OSPI ones.
 * Not modelled at all: the C7x and the non-A72 cores other than MCU
 * R5FSS0 core 0 (with its TCMs and RAT, for TI's R5 SPL), clocks and
 * power beyond what TISCI reports.
 *
 * Values from TI's TRM (SPRUJ52E and its register spreadsheet)
 * ------------------------------------------------------------
 * - MSMC SRAM 8 MiB at 0x70000000-0x707fffff (Table 8-6) in a 64 MiB
 *   window (Table 2-1). MSMC_CACHE_CTRL CACHE_SIZE carves 1 MiB a way
 *   group from its top, which then answers addressing errors (TRM
 *   8.1.2.3.2), as does the window past 8 MiB (the null slave, 8.1.2.5).
 *   The DMSC model does not set CACHE_SIZE from the board config's
 *   msmc_cache_size (U-Boot's 0x8, 1 MiB): it only reports it in
 *   QUERY_MSMC. TI's dtb gives a 4 MiB bus window, which neither source
 *   explains.
 * - GIC-500 with 960 SPIs, INTID 32-991 (sections 6.2.2.4.1, 9.2.1.1.1);
 *   GICD_TYPER resets to 0x007b04fe, ITLinesNumber 0x1e (sheet
 *   124_COMPUTE_CLUSTER0_GIC500SS), as QEMU's GICv3 gives with num-irq 992.
 *   The highest INTID any source uses is 975 (interrupt appendix).
 * - ITS (section 9.2.1.1.1; sheet 124_COMPUTE_CLUSTER0_GIC500SS):
 *   GITS_TYPER resets to 0x09028f31 (Physical, ITT entry 4 bytes, 16
 *   EventID bits, 21 DeviceID bits, HCC 9, no Virtual: a GIC-500 is GICv3,
 *   no vLPIs), GITS_IIDR 0x0001143b, BASER0 01070000_00000000h only:
 *   QEMU's ITS takes these under gic500-impdef (arm_gicv3_its.c: hardware
 *   collections 0-8, 4-byte ITT entries of the model's own layout). With
 *   IIDR 0x0001143b Linux applies its Synquacer pre-ITS quirk (the dtb's
 *   socionext,synquacer-pre-its): MSIs through GIC_TRANSLATER below.
 *
 * UART functional clocks (documented): main_uart0-9 48 MHz, baudbase
 * 3000000 (TRM SPRUJ52E 12.1.6: "The 48 MHz functional clock is default
 * option", Figure 12-65; 5.4: MAIN_UART FCLK from MAIN_PLL1 HSDIV0 via
 * the USART divider, TI U-Boot r5/j784s4/clk-data.c 48 MHz); mcu_uart0
 * and wkup_uart0 96 MHz, baudbase 6000000 (5.4: MCU_PLL1 HSDIV3 at
 * WKUP_PER_CLKSEL / MCU_USART_CLKSEL 0, 96 MHz in clk-data.c), as the
 * DMSC's clock table (ti-dmsc-j784s4.c) reports them to Linux.
 *
 * Inferred values (no J784S4 board measured)
 * ------------------------------------------
 * - cntfrq 200 MHz (TF-A's GTC fallback; U-Boot's assigned rate; a
 *   third-party EVM boot log shows 200.00MHz). The TRM's reset mux picks
 *   MAIN_PLL3 HSDIV1 (GTC_CLKSEL 0) with CNTFID0 0, the counter off; the
 *   boot loader sets the rate: TI's R5 SPL (k3-j784s4-r5.dtsi) the GTC
 *   clock's parent MAIN_PLL0 HSDIV6 (GTC_CLKSEL 1) at 200 MHz, HSDIV6 / 5.
 *   When the board boots A72 code without it (-kernel, tispl=), the DMSC
 *   does the same at reset exit ("spl-clocks") and the GTC resets on.
 *   The counter follows GTC_CLK (the select and the PLLs); CNTFID0 only
 *   tells software, and a value other than GTC_CLK's rate warns.
 * - UART functional clocks as the DMSC's clock table (ti-dmsc-j784s4.c)
 *   reports them to Linux: main_uart0-9 48 MHz (TF-A's K3_USART_CLK_SPEED;
 *   TI forum), baudbase 3000000; mcu_uart0 and wkup_uart0 96 MHz (MCU PLL1
 *   HSDIV3 at their mux's index 0), baudbase 6000000.
 * - JTAGID 0x0bb8002f: variant 0 (SR1.0), part 0xbb80, MFG 0x17, LSB 1:
 *   TRM SPRUJ52E Table 1-2 (WKUP_CTRL_MMR_CFG0_JTAGID, VARIANT 0x0) and TI's
 *   register workbook 20250808 sheet 76 (VARIANT reset 0); the layout is
 *   also Linux's k3-socinfo driver's. A later silicon revision would
 *   change VARIANT (not modelled).
 * - JTAG_USER_ID (0x43000018): fused (ti-j784s4-efuse.c.inc), default
 *   0x2bc00005: DEVICE_ID [31:16] 0x2bc0 (a production TDA4VH88), PKG [2:0]
 *   0x5, "J784S4 device in ALY 31mm package" (TRM SPRUJ52E Table 1-2; the
 *   register workbook's sheet 76 gives the field as X, efuse, and bits
 *   15:0 as reserved). The XJ784S4 superset part reads DEVICE_ID 0x2b21
 *   (TDA4VH-Q1 data sheet SPRSP79D, Table 4-1 note 10; the ti-drivers
 *   survey's reading is that the EVM carries it): -M
 *   j784s4-evm,efuse=JTAG_USER_ID=0x2b210005. TI's k3conf reads PKG to
 *   tell the J784S4 from the J742S2 (0x7) and gave up on 0 ("Can't detect
 *   J784s4 vs J742S2": ltp-ddt K3CONF_SOC_REV_KERNEL_CRASH).
 */

#include "qemu/osdep.h"
#include "crypto/hash.h"
#include "qemu/cutils.h"
#include "qapi/error.h"
#include "qapi/visitor.h"
#include "qemu/units.h"
#include "qemu/error-report.h"
#include "qobject/qlist.h"
#include "qobject/qnum.h"
#include "migration/vmstate.h"
#include "target/arm/cpu-features.h"
#include "hw/misc/ti-j784s4-navss-virtid.h"
#include "hw/misc/ti-j784s4-modss-isc.h"
#include "hw/arm/ti-j784s4.h"
#include "hw/arm/ti-j784s4-stm.h"
#include "hw/arm/ti-j784s4-navss-alias.h"
#include "hw/misc/ti-k3-r5fss-evntbus.h"
#include "hw/misc/ti-sa2ul-trng.h"
#include "hw/misc/ti-sa2ul.h"
#include "hw/misc/ti-k3-stog.h"
#include "hw/arm/bsa.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-clock.h"
#include "hw/core/boards.h"
#include "hw/misc/ti-dmsc-proc.h"
#include "hw/core/irq.h"
#include "hw/i2c/ti_k3_i2c.h"
#include "hw/timer/ti-k3-dmtimer-v2.h"
#include "hw/timer/ti-k3-eqep.h"
#include "hw/timer/ti-k3-cpts.h"
#include "hw/timer/ti-k3-epwm.h"
#include "hw/core/split-irq.h"
#include "hw/dma/ti-k3-psilss.h"
#include "hw/watchdog/ti-k3-rti.h"
#include "hw/ssi/xlnx-versal-ospi.h"
#include "hw/misc/ti-k3-fss.h"
#include "hw/misc/ti-k3-hbmc.h"
#include "hw/ssi/ti-mcspi.h"
#include "hw/sd/sdhci.h"
#include "hw/misc/ti-k3-sdhci-phy.h"
#include "hw/misc/ti-k3-usbss.h"
#include "hw/misc/ti-k3-wave521.h"
#include "hw/usb/xhci.h"
#include "hw/misc/ti-k3-pvu.h"
#include "hw/ufs/cdns-ufshc.h"
#include "hw/misc/ti-k3-regstub.h"
#include "hw/misc/ti-k3-i3c.h"
#include "hw/misc/ti-k3-ddpa.h"
#include "hw/misc/ti-j784s4-dmpac-foco.h"
#include "hw/misc/ti-j784s4-dmpac-hts.h"
#include "hw/misc/ti-j784s4-dmpac-isc.h"
#include "hw/misc/ti-j784s4-dmpac-top.h"
#include "hw/misc/ti-k3-routeid.h"
#include "hw/misc/ti-k3-cbass-qos.h"
#include "hw/misc/ti-k3-cbass-isc.h"
#include "hw/core/or-irq.h"
#include "hw/misc/ti-k3-vtm.h"
#include "hw/misc/ti-j784s4-csi2.h"
#include "hw/display/ti-k3-dss.h"
#include "hw/display/ti-j784s4-dsi.h"
#include "hw/misc/ti-j784s4-csi2tx.h"
#include "hw/misc/ti-j784s4-atl.h"
#include "hw/misc/ti-j784s4-vpac.h"
#include "hw/misc/ti-j784s4-bcdma-csi.h"
#include "hw/misc/ti-k3-safety.h"
#include "hw/misc/ti-k3-elm.h"
#include "hw/misc/ti-k3-gpmc.h"
#include "hw/misc/ti-j7-serdes10g.h"
#include "hw/pci-host/ti-j7-pcie.h"
#include "hw/net/ti-k3-cpsw.h"
#include "hw/adc/ti-k3-adc.h"
#include "hw/display/cdns-mhdp8546.h"
#include "hw/display/ti-j784s4-edp.h"
#include "hw/dma/ti-k3-pdma.h"
#include "hw/dma/ti-k3-ringacc.h"
#include "net/net.h"
#include "system/address-spaces.h"
#include "system/dma.h"
#include "system/system.h"
#include "system/cpus.h"
#include "target/arm/internals.h"
#include "target/arm/arm-powerctl.h"
#include "system/runstate.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "qemu/main-loop.h"
#include "net/net.h"

/* GIC-500 */
#define J784S4_GICD_BASE            0x01800000ULL
#define J784S4_GICR_BASE            0x01900000ULL
#define J784S4_GITS_BASE            0x01820000ULL

/* SRAM */
#define J784S4_MSMC_SRAM_BASE       0x70000000ULL
#define J784S4_MSMC_SRAM_SIZE       (8 * MiB)
#define J784S4_MSMC_SRAM_WINDOW     (64 * MiB)  /* TRM Table 2-1 */
#define J784S4_MSMC_CFG_BASE       0x6e000000ULL  /* MSMC_CFGS0 */
#define J784S4_MSMC2_CFG_BASE      0x6c800000ULL  /* MSMC2_CFGS0 */
#define J784S4_CC_DMSC_BOOT_BASE   0x45a00000ULL  /* TRM Table 2-1 */
#define J784S4_CC_PRIVID_BASE      0x45830000ULL  /* TRM Table 2-1 */
#define J784S4_CC_DBG_CFG_BASE     0x45900000ULL  /* TRM Table 2-1 */
#define J784S4_MCU_SRAM_BASE        0x41c00000ULL
#define J784S4_MCU_SRAM_SIZE        (1 * MiB)
/*
 * Two small ECC RAMs at the bottom of the MAIN map (TRM SPRUJ52E Table 2-1:
 * PSRAM2KECC0_RAM 0x0, 2 KB; PSRAMECC0_RAM 0x200000, 1 KB). TI's U-Boot SPL
 * reads address 0x18 through a NULL rflow in udma_alloc_rchan_sci_req() of a
 * memcpy channel (ti-u-boot 11.02.18 drivers/dma/ti/k3-udma.c l.165); on the
 * board that is a read of this RAM, not a bus error. TI's U-Boot 2025.01
 * proper writes gd->bd->bi_dram[] through a NULL gd->bd before relocation
 * (dram_init() -> k3_mem_map_init() -> k3_setup_extra_mem_banks() ->
 * fdtdec_setup_memory_banksize(), before board_init_f's reserve_board()):
 * 8-byte stores at 0x78-0x98, into PSRAM2KECC0, read back. Nothing else is
 * mapped below 0x100000 (no unimplemented window: a stray access there is
 * a bus error, as on the board).
 */
/* HW-VERIFY(boot): the two ECC RAMs at the bottom of the MAIN map, PSRAM2KECC0 (0x0, 2 KB) and PSRAMECC0 (0x200000, 1 KB), are plain read/write memory for the A72s and read 0 after reset; the gaps 0x800-0xFFFFF and 0x200400-0x5FFFFF give a bus error; TI: TRM Table 2-1 lists both RAMs with their sizes; their contents at reset, their firewalling and what the gaps return are not stated (inferred from TI's U-Boot, which reads 0x18 and stores at 0x78-0x98 through NULL pointers and runs on the board); check: at the A72 U-Boot prompt on the EVM: `md.l 0x200000 4` (zero if nothing wrote it), `mw.l 0x200000 0x12345678; md.l 0x200000 1` (reads back), `md.q 0x78 4` (U-Boot's own bi_dram stores), then `md.l 0x800 1` and `md.l 0x200400 1`: a "Synchronous Abort" on the last two means the model is right there (the board resets after the abort) */
#define J784S4_PSRAM2K_BASE         0x00000000ULL
#define J784S4_PSRAM2K_SIZE         0x800
#define J784S4_PSRAM1K_BASE         0x00200000ULL
#define J784S4_PSRAM1K_SIZE         0x400
#define J784S4_MSRAM512K_BASE       0x4f02000000ULL
#define J784S4_MSRAM512K_SIZE       0x80000
#define J784S4_NAVSS_MSRAM_BASE     0x30000000ULL
#define J784S4_NAVSS_MSRAM_SIZE     0x10000

/* UARTs */
#define J784S4_MAIN_UART_BASE       0x02800000ULL
#define J784S4_MAIN_UART_STRIDE     0x10000ULL
#define J784S4_MCU_UART0_BASE       0x40a00000ULL
#define J784S4_MCU_UART0_SPI        846
#define J784S4_WKUP_UART0_BASE      0x42300000ULL
#define J784S4_WKUP_UART0_SPI       897
/*
 * Functional clock / 16, the clocks the DMSC table gives for TISCI devices
 * 146 and 388-396 (main_uart0-9, 48 MHz) and 149, 397 (mcu_uart0 and
 * wkup_uart0, 96 MHz), clock 0 each (TRM 12.1.6 and 5.4, see the header).
 */
#define J784S4_UART_BAUDBASE        3000000
/* HW-VERIFY(uart): MCU_UART0 and WKUP_UART0 run from a 96 MHz functional clock at their reset clock selection (baud rate = 6 000 000 / divisor), twice the 48 MHz of the MAIN UARTs; TI: TRM SPRUJ52E 12.1.6 says 'The 48 MHz functional clock is default option' and 5.4 gives MCU_PLL1 HSDIV3 at MCU_USART_CLKSEL / WKUP_PER_CLKSEL 0 without the rate; the 96 MHz is from TI U-Boot 11.02.18 r5/j784s4/clk-data.c; check: on the EVM under Linux run `k3conf dump clock 149` (mcu_uart0) and `k3conf dump clock 397` (wkup_uart0): the model is right if clock 0 of each reports 96000000; or scope the WKUP_UART0 TX pin while a known divisor is programmed and measure the bit time */
#define J784S4_MCU_UART_BAUDBASE    6000000

/*
 * secure_proxy_main: NAVSS0_SEC_PROXY0_CFG_RT, _CFG_SCFG and
 * _SRC_TARGET_DATA, 2 MB each (TRM SPRUJ52E Table 2-1 memory map,
 * 03-2-memory-maps.md l.947-949), room for its 370 thread windows.
 */
#define J784S4_SEC_PROXY_TARGET     0x32c00000ULL
#define J784S4_SEC_PROXY_RT         0x32400000ULL
#define J784S4_SEC_PROXY_SCFG       0x32800000ULL
#define J784S4_SEC_PROXY_REGION     0x200000ULL
/*
 * NAVSS0_SEC_PROXY_0 SEC_PROXY0_CFG_MMRS, 0x31140000-0x311400ff (TRM
 * SPRUJ52E appendix, J784S4_Appendix_Public_20250628.xlsx, sheet 5 row
 * 1058). Reset values from TI's register workbook
 * J784S4_Registers_Public_20250808.xlsx sheet 204 rows 2 and 10: pid
 * 0x66367100, config 0x00400172 (64-byte messages, 370 threads: THREADS
 * 15:0, workbook sheet 203 (NAVSS0_SEC_PROXY_0)). Nothing reads it yet
 * (Linux's ti-msgmgr and TF-A take the message size from their own
 * tables). The model has the 370 threads.
 */
#define J784S4_SEC_PROXY_MMRS       0x31140000ULL
#define J784S4_SEC_PROXY_PID        0x66367100U
#define J784S4_SEC_PROXY_CONFIG     0x00400172U
#define J784S4_SEC_PROXY_THREADS    370
#define J784S4_SEC_PROXY_SPI        37
/*
 * Its alias windows (TRM SPRUJ52E Table 2-1, NAVSS0_ALIAS64K_SEC_PROXY0_*
 * and NAVSS0_VIRT_ALIAS_n_SEC_PROXY0_*; register workbook 20250808 sheet
 * 204, the ALIAS64K and VIRT_ALIAS_0-15 rows, the same registers and
 * resets): ALIAS64K RT, SCFG and SRC_TARGET_DATA, 32 MB each; VIRT_ALIAS
 * n at 0x4B00000000 + 0x10000000 n + (address - 0x30000000).
 */
#define J784S4_SEC_PROXY_A64K_RT     0x4a24000000ULL
#define J784S4_SEC_PROXY_A64K_SCFG   0x4a28000000ULL
#define J784S4_SEC_PROXY_A64K_TARGET 0x4a2c000000ULL
#define J784S4_SEC_PROXY_A64K_REGION 0x2000000ULL
#define J784S4_SEC_PROXY_MMRS_SIZE   0x100ULL
#define J784S4_MCASP_BASE           0x02b00000ULL
#define J784S4_MCASP_SPI            544
/*
 * Which host uses which thread, and how many messages each holds: TI's
 * allocation table (ti_j784s4_sp_threads(), ti_j784s4_tisci_clients()
 * below). TI's clients, as they use it: Linux, A72_2 (host 12), sends on
 * 13 and reads 11 (k3-j784s4-j742s2-mcu-wakeup-common.dtsi); TF-A, A72_0
 * (host 10), on 3 (v2.16.0 drivers/ti/ti_sci/ti_sci_transport.h l.21-22,
 * "use low priority thread in secure proxy"; e0c4d3903b on 2) and reads
 * 1; OP-TEE 4.7.0, A72_1 (host 11), on 7, reads 6 (plat-k3/
 * platform_config.h:44-56); TF-A and OP-TEE put the secure header word
 * before the TISCI header and expect no BOOT_NOTIFICATION. TI's PDK
 * Sciclient on the MAIN R5s, MAIN_m_R5_h (hosts 35-48), writes on the
 * high priority thread and reads the response thread (sciclient.c
 * Sciclient_serviceGetThreadIds(); measured: TI's ipc_echo_test sends
 * from host 35 on 87 and waits on 86).
 */
/*
 * The MCU NAVSS secure proxy and the SA3 one (Linux k3-j784s4-j742s2-mcu-
 * wakeup-common.dtsi: target data, rt, scfg). TI's R5 SPL (TI U-Boot
 * 11.02.18 k3-j784s4-r5.dtsi l.57-78) is host 4, MCU_0_R5_1 (secure): its
 * TISCI goes to TIFS on 8 (low priority write) and the answers come on 6;
 * its system controller waits for TIFS's boot notification on SA3 thread
 * 5 (k3_system_controller.c k3_sysctrler_start()).
 */
#define J784S4_MCU_SEC_PROXY_TARGET 0x2a480000ULL
#define J784S4_MCU_SEC_PROXY_RT     0x2a380000ULL
#define J784S4_MCU_SEC_PROXY_SCFG   0x2a400000ULL
#define J784S4_MCU_SEC_PROXY_REGION 0x80000ULL
/*
 * SEC_PROXY0_CFG_MMRS, 0x285b0000-0x285b00ff (TRM SPRUJ52E appendix,
 * J784S4_Appendix_Public_20250628.xlsx, sheet 5 row 1105). TI's PDK
 * Sciclient (the DM firmware) reads its config register for the message
 * size; unmapped, it read 0 and wrote past the 64-byte window.
 */
#define J784S4_MCU_SEC_PROXY_MMRS   0x285b0000ULL
/*
 * Its reset values, TI's register workbook
 * J784S4_Registers_Public_20250808.xlsx sheet 203 rows 2 and 10: pid
 * 0x66366900, config 0x0040005a (64-byte messages, 90 threads: THREADS
 * 15:0, workbook sheet 202 (MCU_NAVSS0_SEC_PROXY0)); the model has the 90
 * threads (MCU_NAVSS0_SEC_PROXY0's 512 KB regions, TRM SPRUJ52E
 * 03-2-memory-maps.md l.3476-3478, hold 128 windows).
 */
#define J784S4_MCU_SEC_PROXY_PID    0x66366900U
#define J784S4_MCU_SEC_PROXY_CONFIG 0x0040005aU
#define J784S4_MCU_SEC_PROXY_THREADS 90
#define J784S4_SA3_SEC_PROXY_TARGET 0x43600000ULL
#define J784S4_SA3_SEC_PROXY_RT     0x44880000ULL
#define J784S4_SA3_SEC_PROXY_SCFG   0x44860000ULL
#define J784S4_SA3_SEC_PROXY_REGION 0x10000ULL
#define J784S4_SA3_SEC_PROXY_THREADS 16
/* HW-VERIFY(tisci): thread 5 of the SA3 secure proxy (MCU_SA3_SS0_SEC_PROXY_0, target data 0x43600000, rt 0x44880000, scfg 0x44860000) is an inbound thread on which TIFS delivers BOOT_NOTIFICATION (0x000A) to the R5 SPL, although TI's runtime thread table does not list it; TI: TISCI 5_soc_doc/j784s4/sec_proxy lists SA3 threads 0, 1, 14, 15 only; thread 5 as rx "boot_notify" is TI U-Boot 11.02.18 k3-j784s4-r5.dtsi l.65-68; check: with JTAG on the MCU R5F at the start of TI's R5 SPL (after the ROM loaded TIFS) read the SA3 proxy's thread 5 RT status at 0x44885000 (count 1 expected) and its scfg THREAD_CTL at 0x44866000 (bit 31 set: inbound); TI's SPL printing its banner already shows the notification arrived there */
#define J784S4_SA3_BOOT_NOTIFY_THREAD 5
/* The MCU SA2UL's TRNG, OP-TEE's entropy (ti-sa2ul-trng.c) */
#define J784S4_SA2UL_TRNG           0x40910000ULL
/* SA2UL / SA3UL engine enables, the main TRNG (ti_j784s4_realize_sa2ul()) */
#define J784S4_MCU_SA3UL            0x40900000ULL   /* MCU_SA3_SS0_REGS */
#define J784S4_MAIN_SA2UL           0x04e00000ULL   /* SA2_UL0 */
#define J784S4_MAIN_SA2UL_TRNG      0x04e10000ULL   /* SA2_UL0_EIP_76 */
#define J784S4_SA2UL_LPSC           32              /* PSC0 LPSC_SAUL */

/* Control MMRs */
#define J784S4_CTRL_MMR0_PADCFG     0x0011c000ULL
#define J784S4_WKUP_CTRL_MMR0       0x43000000ULL
#define J784S4_SEC_MGR              0x44234000ULL
#define J784S4_SEC_MGR_SYS_STATUS   0x100
#define J784S4_SEC_MGR_DEV_TYPE_GP  0x3
/*
 * HS: dev type 0xa, sub type (11:8) 0xa HS-FS. HS-SE's sub type: not found
 * in TI's documents we hold (searched: TRM SPRUJ52E, register workbook
 * 20250808, TI U-Boot 11.02.18, TI SDK 11.02.02.05 boot files, TISCI
 * docs, OP-TEE 4.7.0); 0 chosen.
 */
#define J784S4_SEC_MGR_DEV_TYPE_HS_FS 0xa0a
/* HW-VERIFY(boot): the security manager's SYS_STATUS (0x44234100) reads 0000000Ah on an HS-SE device: device type Ah in bits 3:0 and sub type 0 in bits 11:8 (GP reads 3h, HS-FS A0Ah); TI: silent in what the repo holds (TRM SPRUJ52E, register workbook 20250808, TISCI docs searched: no SYS_STATUS sub type table); TI U-Boot arch/arm/mach-k3/common.c l.335-360 reads sub type Ah as HS-FS and any other value as HS-SE; 0 is a stand-in; check: on an HS-SE J784S4 board in U-Boot: `md.l 0x44234100 1`; bits 11:8 are the real HS-SE sub type (the model's 0x00a is right only if they read 0); on a GP EVM the same read gives 00000003 and on HS-FS 00000a0a, which checks the other two values */
#define J784S4_SEC_MGR_DEV_TYPE_HS_SE 0x00a
#define J784S4_WKUP_CTRL_MMR0_PADCFG 0x4301c000ULL
#define J784S4_PADCFG_SIZE          0x4000ULL
#define J784S4_CTRLMMR_JTAGID       0x14
/*
 * WKUP JTAG_USER_ID (sheet 76 l.51813-51815: DEVICE_ID 31:16 R "X", "See
 * TRM Ch 1.3"; TRM SPRUJ52E 1.3 Table 1-2: DEVICE_ID 31:16 from the data
 * sheet's device comparison, PKG 2:0 5 J784S4 (ALY 31 mm), 7 J742S2 (AND
 * 27 mm)); fused (ti-j784s4-efuse.c.inc), the fuse default
 * TI_J784S4_JTAG_USER_ID, TI_J742S2_JTAG_USER_ID on the J742S2 variant,
 * TI_TDA4VP88_JTAG_USER_ID on TDA4xP, or the jtag-user-id property (the
 * machine's part= sets it unless -global gave one; j784s4_efuse_seed();
 * an efuse= JTAG_USER_ID pair wins over all of them). TI U-Boot 11.02.18
 * soc_ti_k3.c reads PKG (CTRLMMR_WKUP_JTAG_DEVICE_ID) to name "J742S2".
 */
/* HW-VERIFY(efuse): WKUP JTAG_USER_ID reads 0x2BC00005 on the EVM: DEVICE_ID (31:16) 2BC0h, the production TDA4VH88, and PKG (2:0) 5; the other reading is 0x2B210005, DEVICE_ID 2B21h of the preproduction superset part XJ784S4 (machine option efuse=JTAG_USER_ID=0x2b210005); TI: TRM SPRUJ52E 1.3 Table 1-2 gives PKG 5 for the J784S4 in the ALY package; data sheet SPRSP79D Table 4-1 gives DEVICE_ID 2BC0h for TDA4VH88 and, in note 10, 2B21h for XJ784S4, "the base part number for the superset device" (section 11: X is a prototype, "preproduction superset device"); no document held says which part an EVM carries, and no TI software held decodes DEVICE_ID (U-Boot soc_ti_k3.c and Linux k3-socinfo.c read JTAGID and, U-Boot and k3conf, PKG; TI's EVM boot log prints "SoC:   J784S4 SR1.0 GP" for either); the default is the production part, a choice; check: U-Boot md.l 0x43000018 1 or Linux devmem2 0x43000018 w on the EVM: 2bc00005 means the default is right, 2b210005 that the board carries the superset part (then make that the default) */
#define J784S4_WKUP_JTAG_USER_ID    0x18

/*
 * The C71SS and DDRSS instances of the SoC variant: the J784S4 has four
 * of each; the J742S2 (SPRSPB4C Table 4-1) C71SS0-2 and DDRSS0-1; TDA4xP
 * (SPRSP79D Table 4-1, TDA4VP88: C7x "Tri Core", DDRSS3 "No") C71SS0-2
 * and DDRSS0-2. The missing ones' windows stay with the catch-all map.
 * HW-VERIFY(bus): on a TDA4VP88 the addresses of the blocks it lacks (C71SS3's L2 0x67800000, DDRSS3's DENALI_CTL_0 0x029f0000, CODEC1's VPU 0x04220000) behave as unmapped space (the catch-all policy: logged, reads 0, writes dropped), not as present blocks; TI: SPRSP79D Table 4-1 gives TDA4VP88 C7x "Tri Core", DDRSS3 "No" and one codec, the TRM (one for the family) gives no behaviour for a block a part lacks (5.1.2.13 says that DEVICE_FEATUREx and FEATURE_STATx show whether a module is enabled; that nothing else marks a fused-off module is our inference); check: on a TDA4VP88 board in U-Boot md.l 0x029f0000 1, md.l 0x04220000 1 and md.l 0x67800000 1: note value or abort
 * HW-VERIFY(tisci): on TDA4VP88 a TISCI request for C71SS3, DDRSS3 or CODEC1 (device or processor) is answered as on TDA4VH88 (ACK; the DMSC keeps the J784S4 tables, as on j742s2-evm); TI: silent, TI points all four parts at one SDK (SPRSP79D section 4, PROCESSOR-SDK-J784S4); check: on a TDA4VP88 send TISCI SET_DEVICE for C71SS3's device ID and note ACK or NAK
 */
static int ti_j784s4_c7x_num(const TIJ784S4State *s)
{
    /*
     * AM6958 (has-c7x off; SPRSP92F Table 4-1 "C7 DSP + MMA" "No"): no
     * C71SS; their windows stay with the catch-all map, their PBIST,
     * LBIST and LPSCs stay, as C71SS3's on TDA4xP.
     * HW-VERIFY(c7x): on AM6958 no C71SS0-3 exists: DEVICE_FEATURE1 (0x43000064) bits 19:16 read 0 and the C7x L2 windows (0x64800000, 0x65800000, 0x66800000, 0x67800000) behave as unmapped space; TI: SPRSP92F Table 4-1 gives AM6958 C7x/MMA "No" (AM69A98/AM69A78 "Quad Core"), workbook sheet 76 gives the fields reset X (efuse), no part's value, and the TRM gives no behaviour for a block a part lacks; check: on an AM6958 board U-Boot md.l 0x43000064 1 (bits 19:16) and md.l 0x64800000 1: note value or abort
     */
    if (!s->has_c7x) {
        return 0;
    }
    switch (s->variant) {
    case TI_J784S4_VARIANT_J742S2:
        return TI_J742S2_C7X_NUM;
    case TI_J784S4_VARIANT_TDA4XP:
        return TI_TDA4XP_C7X_NUM;
    default:
        return TI_J784S4_C7X_NUM;
    }
}

static int ti_j784s4_ddrss_num(const TIJ784S4State *s)
{
    switch (s->variant) {
    case TI_J784S4_VARIANT_J742S2:
        return TI_J742S2_DDRSS_NUM;
    case TI_J784S4_VARIANT_TDA4XP:
        return TI_TDA4XP_DDRSS_NUM;
    default:
        return TI_J7_DDRSS_MAX_INST;
    }
}

/*
 * WKUP_CTRL_MMR0 POST (sheet 76 l.51834-51854, 53126-53139; TRM SPRUJ52E
 * Table 4-5). POST_SEL_STAT (efuse, "X") 0: the MCU_BOOTMODE POST pins
 * 9:8 choose ("Production devices do not support eFuse override"). POST_OPT
 * (efuse, "X") is inferred from Table 4-5's sequences: option 1 SMS
 * (DMSC) LBIST, MCU LBIST, PBIST, serial (bits 3:1); option 2 the same in
 * parallel (11:8); option 3 SMS LBIST only (17). POST_STAT is what the
 * chosen option did, all passed: DONE bits (SMS LBIST 0, MCU LBIST 1, MCU
 * PBIST 8), no timeout, no fail; bypass (pins 11) did nothing, 0.
 * TI U-Boot's k3_bist.c reads MCU PBIST/LBIST DONE (bits 8, 1).
 */
#define J784S4_WKUP_POST_SEL_STAT   0x38
#define J784S4_WKUP_POST_OPT        0x3c
/* HW-VERIFY(efuse): POST_OPT reads 0x00020F0E: option 1 runs SMS LBIST, MCU LBIST and MCU PBIST in series (bits 3:1), option 2 the same in parallel (bits 11:8), option 3 SMS LBIST only (bit 17); POST_SEL_STAT reads 0 (the MCU_BOOTMODE POST pins choose); TI: workbook sheet 76 l.51834-51854 gives both registers reset X (efuse); TRM SPRUJ52E Table 4-5 lists the option sequences and says production devices do not support eFuse override; the fused value itself is not given; check: U-Boot: md.l 0x43000038 2 (POST_SEL_STAT, POST_OPT): the model is right at 0x00000000 0x00020f0e */
#define J784S4_WKUP_POST_OPT_INFERRED 0x20f0e
#define J784S4_WKUP_POST_STAT       0xc2c0

/*
 * POST_STAT from the option the POST pins choose (00 option 1, 01 option
 * 2, 10 option 3, 11 bypass) and its POST_OPT enables (bits 3:0, 11:8,
 * 19:16: PARALLEL_EN, SMS_LBIST_EN, MCU_LBIST_EN, MCU_PBIST_EN, sheet 76
 * l.51837-51852): each enabled test DONE, none failed or timed out.
 */
/* HW-VERIFY(ctrl): WKUP POST_STAT shows the POST option chosen by MCU_BOOTMODE[9:8] as run and passed: the DONE bits of the tests that option enables in POST_OPT (SMS LBIST bit 0, MCU LBIST bit 1, MCU PBIST bit 8), no fail or timeout bit, and 0 with POST bypassed; TI: TRM SPRUJ52E Table 4-5 lists the POST options and workbook sheet 76 l.53126-53139 the status bits; the value after a good boot is not given; check: U-Boot: md.l 0x43000030 1 (WKUP_DEVSTAT, bits 9:8 the POST pins) and md.l 0x4300c2c0 1: the model is right at 0x00000000 for pins 11b (bypass), 0x00000103 for 00b or 01b, 0x00000001 for 10b */
static uint32_t j784s4_post_stat(uint32_t mcu_bootmode, uint32_t post_opt)
{
    unsigned opt = (mcu_bootmode >> 8) & 3;
    uint32_t en, st = 0;

    if (opt == 3) {
        return 0;
    }
    en = (post_opt >> (8 * opt)) & 0xf;
    st |= (en & 0x2) ? 0x001 : 0;   /* SMS LBIST DONE */
    st |= (en & 0x4) ? 0x002 : 0;   /* MCU LBIST DONE */
    st |= (en & 0x8) ? 0x100 : 0;   /* MCU PBIST DONE */
    return st;
}

/* CTRL_MMR0 TIMER0-19_CLKSEL, MCU CTRL_MMR0 MCU_TIMER0-9_CLKSEL (sheet 76) */
#define J784S4_TIMER_CLKSEL         0x8100
#define J784S4_TIMER_CLKSEL_NUM     20
#define J784S4_MCU_TIMER_CLKSEL_NUM 10
/*
 * CTRL_MMR0 WWDn_CLKSEL (0x8380 + 4n, WWD32-33 at 0x8600 + 4(n - 32)) and
 * MCU CTRL_MMR0 MCU_RTI0-1_CLKSEL (0x8180 + 4n), CLK_SEL bits 2:0 (sheet
 * 77) and WRTLOCK bit 31: "when set, locks further writes until the next
 * module reset" (ctrl-mmr "rw-wrtlock", J784S4_CLKSEL_WRTLOCK).
 */
#define J784S4_CLKSEL_WRTLOCK       0x80000000u
#define J784S4_WWD_CLKSEL           0x8380
#define J784S4_WWD32_CLKSEL         0x8600
#define J784S4_MCU_RTI_CLKSEL       0x8180
#define J784S4_RTI_CLKSEL_NUM       21
#define J784S4_MCU_RTI_CLKSEL_NUM   2
#define J784S4_JTAGID_SR1_0         0x0bb8002f
/*
 * CTRL_MMR_CFG0_WKUP_DEVSTAT / _BOOTCFG and _MAIN_DEVSTAT / _BOOTCFG
 * (sheet 76 l.51824-51833, l.12-17): DEVSTAT R/W (WKUP 23:16 MAIN
 * BOOTMODE, 9:0 MCU BOOTMODE; MAIN 7:0), BOOTCFG read-only, the pins
 * "as latched at PORz"; reset from the boot pins.
 */
#define J784S4_CTRLMMR_DEVSTAT      0x30
#define J784S4_CTRLMMR_BOOTCFG      0x34
#define J784S4_WKUP_DEVSTAT_MASK    0x00ff03ff
#define J784S4_MAIN_DEVSTAT_MASK    0xff
#define J784S4_GTC_BASE             0x00a90000ULL
/*
 * CTRL_MMR0 and MCU CTRL_MMR0 (register spreadsheet sheet 76_CTRL_MMR0,
 * measured): MCU MAC_ID0 0x200 (MAC bytes 2-5, byte 2 in 31:24), MAC_ID1
 * 0x204 (bytes 0-1 in 15:0), as TI 11.02.18 am65-cpsw-nuss.c's
 * am65_cpsw_am654_get_efuse_macid() reads them through the dtb's
 * ethernet-mac-syscon@200 (ti,syscon-efuse = <&... 0>); MCU_ENET_CTRL
 * 0x4040 (reset 1, RGMII_ID_MODE 4, MODE_SEL 1:0), CTRL_MMR0's
 * CPSW2_ENET1_CTRL 0x4034 (main CPSW1 port 1, reset 2, bits 4, 1:0) and
 * ENET1-8_CTRL 0x4044-0x4060 (CPSW9G, reset 2, bits 4, 2:0), written by
 * phy-gmii-sel (dtb phy@4040, phy@4034, phy@4044).
 */
#define J784S4_CTRL_MMR0            0x00100000ULL
#define J784S4_MCU_CTRL_MMR0        0x40f00000ULL
/* MCU_CTRL_MMR0 MCU_ADC0_CTRL (sheet 76), MCU_ADC1_CTRL at + 4 */
#define J784S4_MCU_ADC0_CTRL        0x40b0
#define J784S4_WKUP_DIE_ID0         0x20
/*
 * WKUP DEVICE_FEATURE1/3/4 (sheet 76 l.51883, 51913, 51931; reset X,
 * efuse) and the enable bits of the blocks TDA4xP lacks (SPRSP79D Table
 * 4-1): DEVICE_FEATURE1_C71_CORE3 (19), DEVICE_FEATURE3_EMIF3 (31),
 * DEVICE_FEATURE4_VID_CODEC1 (27); and those of the blocks the J742S2
 * production parts lack (SPRSPB4C Table 4-1): DEVICE_FEATURE0_MPU_
 * CLUSTER1_CORE0-3 (7:4), DEVICE_FEATURE3_EMIF2 (30), _SERDES2 (10),
 * _SERDES0 (8), DEVICE_FEATURE4_VPAC1 (19).
 */
#define J784S4_WKUP_DEVICE_FEATURE0 0x60
#define J784S4_WKUP_DEVICE_FEATURE1 0x64
#define J784S4_WKUP_DEVICE_FEATURE3 0x6c
#define J784S4_WKUP_DEVICE_FEATURE4 0x70
#define J784S4_DF1_C71_CORE3        BIT(19)
#define J784S4_DF1_GPU              BIT(12)
#define J784S4_DF3_EMIF3            BIT(31)
#define J784S4_DF4_VID_CODEC1       BIT(27)
#define J784S4_DF0_MPU_CLUSTER1     0xf0
#define J784S4_DF3_EMIF2            BIT(30)
#define J784S4_DF3_SERDES2          BIT(10)
#define J784S4_DF3_SERDES0          BIT(8)
#define J784S4_DF4_VPAC1            BIT(19)
#define J784S4_WKUP_DEVICE_FEATURE6 0x78
#define J784S4_DF1_C71_CORES        0x000f0000
#define J784S4_DF4_VPAC0            BIT(18)
#define J784S4_DF4_DMPAC_SDE        (BIT(17) | BIT(16))
#define J784S4_DF6_UFS0             BIT(0)
#define J784S4_MCU_MAC_ID0          0x200
#define J784S4_MCU_MAC_ID1          0x204
#define J784S4_MCU_MAC_ID_COUNT     0x208
#define J784S4_MCU_ENET_CTRL        0x4040
#define J784S4_CPSW2_ENET1_CTRL     0x4034
#define J784S4_ENET1_CTRL           0x4044
/*
 * SERDESn_LNm_CTRL lane function selects (2 bits, reset 0; sheet
 * CTRL_MMR0, measured): SERDES0-2 lanes 0-3 at 0x4080-0x40ac, SERDES4 at
 * 0x40c0-0x40cc, as the dtb's serdes_ln_ctrl reg-mux masks list them.
 */
#define J784S4_SERDES_LN_CTRL       0x4080
#define J784S4_SERDES4_LN_CTRL      0x40c0
/*
 * SERDES0/1/2/4 (WIZ + Torrent), 64 KiB each (TI 11.02.18
 * k3-j784s4-main.dtsi, k3-j784s4-j742s2-main-common.dtsi; the sheet's
 * WIZ16B8M4CT3 base columns): SERDES2 carries the CPSW9G's QSGMII/USXGMII
 * lanes, SERDES1/4 SGMII lanes where a board wires them, SERDES0 PCIe1
 * and USB0, SERDES4 also DP with the DPTX PHY registers at 0x0a030a00.
 */
#define J784S4_SERDES0_BASE         0x05060000ULL
#define J784S4_SERDES1_BASE         0x05070000ULL
#define J784S4_SERDES2_BASE         0x05020000ULL
#define J784S4_SERDES4_BASE         0x05050000ULL
#define J784S4_SERDES4_DPTX_BASE    0x0a030a00ULL
#define J784S4_ENET_CTRL_NUM        8

/*
 * The port mode select values phy-gmii-sel writes for a port mode (bits
 * 2:0; TI 11.02.18 phy-gmii-sel.c l.21-29, 82-126): RMII 1, RGMII 2, SGMII
 * 3, QSGMII 4 (main port) or 6 (sub port), USXGMII 5; as the CTRL_MMR's
 * rw-allowed bitmask of values, 0 for no check.
 */
static uint32_t j784s4_enet_allowed(const TIJ784S4PhyConf *c)
{
    switch (c->mode) {
    case TI_K3_CPSW_MODE_RGMII:
        return BIT(2);
    case TI_K3_CPSW_MODE_RMII:
        return BIT(1);
    case TI_K3_CPSW_MODE_SGMII:
        return BIT(3);
    case TI_K3_CPSW_MODE_QSGMII:
        return BIT(4) | BIT(6);
    case TI_K3_CPSW_MODE_USXGMII:
        return BIT(5);
    default:
        return 0;
    }
}
/*
 * The NIC whose MAC the MCU MAC_ID registers report: the first -nic
 * without a model, or with this one (the MCU CPSW's QOM type).
 */
#define J784S4_MCU_NIC_MODEL        "ti-k3-cpsw"

/* HW-VERIFY(a72): the GTC and with it the A72s' generic timers count at a fixed 200 MHz (CNTFRQ_EL0 = 200000000) whatever CTRLMMR_GTC_CLKSEL and the PLLs say; TI: TRM 12.9.1.2.2 says GTC_CLK is chosen by CTRLMMR_GTC_CLKSEL and workbook sheet 76 resets it to 0 (MAIN_PLL3_HSDIV1_CLKOUT); 200 MHz is what TI's R5 SPL sets (U-Boot k3-j784s4-r5.dtsi assigned-clock-parents <&k3_clks 61 2>, MAIN_PLL0_HSDIV6, select 1) and TF-A's fallback, not a TRM value; check: on the EVM under Linux: `dmesg | grep arch_timer` shows 200.00MHz, `devmem2 0x00108030 w` (CTRLMMR_GTC_CLKSEL) reads 1, `devmem2 0x00A90020 w` (GTC CNTFID0) reads 0x0BEBC200; then read CNTCVS at 0x00AA0000 twice 10 s apart (`devmem2 0x00AA0000 w` and 0x00AA0004): a difference of about 2000000000 ticks means 200 MHz is right */
#define J784S4_CNTFRQ               200000000

/* MIDR_EL1 of an r1p0 Cortex-A72 (TRM 6.2.2.2 Table 6-3 note) */
#define J784S4_A72_MIDR             0x411fd080ULL

/* Priorities of the two unimplemented layers. */
#define UNIMP_PRIO_BUS              (-2000)
#define UNIMP_PRIO_BLOCK            (-1000)

typedef struct J784S4Region {
    const char *name;
    hwaddr base;
    uint64_t size;
} J784S4Region;

/*
 * TI's bus windows (cbass_main and cbass_mcu_wakeup ranges in
 * k3-j784s4-j742s2-common.dtsi), named after TI's comments.
 */
static const J784S4Region j784s4_bus_windows[] = {
    { "MAIN_GPIO",                0x00600000ULL, 0x00031100ULL },
    { "MAIN_ESM",                 0x00700000ULL, 0x00001000ULL },
    /*
     * In TI's SDK 11.02 dtb (ti-linux 6.12) but not in mainline v7.3:
     * cbass_main maps 0x00a40000 (0x800) for mux-controller@a40000, a
     * reg-mux whose probe reads offset 0x68. Found by
     * tools/dt-map-check.py; named after the DT node.
     */
    { "mux-controller@a40000",    0x00a40000ULL, 0x00000800ULL },
    { "CBASS_MAIN_PERIPHERALS",   0x01000000ULL, 0x0d000000ULL },
    { "PCIE0_CORE",               0x0d000000ULL, 0x00800000ULL },
    { "PCIE1_CORE",               0x0d800000ULL, 0x00800000ULL },
    { "PCIE2_CORE",               0x0e000000ULL, 0x00800000ULL },
    { "PCIE3_CORE",               0x0e800000ULL, 0x00800000ULL },
    { "PCIE0_DAT0",               0x10000000ULL, 0x08000000ULL },
    { "PCIE1_DAT0",               0x18000000ULL, 0x08000000ULL },
    { "MCU_NAVSS",                0x28380000ULL, 0x03880000ULL },
    { "MAIN_NAVSS",               0x30000000ULL, 0x0c400000ULL },
    { "MCU_PERIPHERALS",          0x40200000ULL, 0x00998400ULL },
    { "MCU_R5FSS0_CORE0",         0x41000000ULL, 0x00020000ULL },
    { "MCU_R5FSS0_CORE1",         0x41400000ULL, 0x00020000ULL },
    { "WKUP_PERIPHERALS",         0x42040000ULL, 0x03ac2400ULL },
    { "MCU_MMRS_NAVSS",           0x45100000ULL, 0x00c24000ULL },
    { "MCU_CPSW",                 0x46000000ULL, 0x00200000ULL },
    { "OSPI_REGS",                0x47000000ULL, 0x00068400ULL },
    { "FSS_DATA_REGION1",         0x50000000ULL, 0x10000000ULL },
    { "C71_1",                    0x64800000ULL, 0x0070c000ULL },
    { "C71_2",                    0x65800000ULL, 0x0070c000ULL },
    { "C71_3",                    0x66800000ULL, 0x0070c000ULL },
    { "C71_4",                    0x67800000ULL, 0x0070c000ULL },
    /*
     * Not in TI's dtb, reachable from the A72s by the TRM (SPRUJ52E Table
     * 2-1): the C7x clusters' local SRAM windows COMPUTE_CLUSTERHP0_AW4-7
     * (0x68000000-0x6c7fffff). Mapped so that an access is logged instead
     * of aborting.
     */
    { "C7X_AW4_7_SRAM",           0x68000000ULL, 0x04800000ULL },
    { "A72_PERIPHBASE",           0x6f000000ULL, 0x00310000ULL },
    { "FSS_DATA_REGION0_3",       0x400000000ULL, 0x400000000ULL },
    { "PCIE0_DAT1",               0x4000000000ULL, 0x100000000ULL },
    { "PCIE1_DAT1",               0x4100000000ULL, 0x100000000ULL },
    { "PCIE2_DAT1",               0x4200000000ULL, 0x100000000ULL },
    { "PCIE3_DAT1",               0x4300000000ULL, 0x100000000ULL },
    { "PCIE2_DAT0",               0x4400000000ULL, 0x08000000ULL },
    { "PCIE3_DAT0",               0x4410000000ULL, 0x08000000ULL },
    /* MSRAM_512K0-2 (0x4f02000000) are RAM: ti_j784s4_realize() */
};

/* Single blocks, named by TI's DT labels. */
static const J784S4Region j784s4_blocks[] = {
    /* MAIN domain: control, GPIO, ESM, routers, GTC */
    { "scm_conf",                 0x00100000ULL, 0x1c000 },
    { "gtc0",                     0x00a90000ULL, 0x10000 },
    /* GIC-500 parts QEMU's GICv3 doesn't provide here */
    { "gic500_gicc",              0x6f000000ULL, 0x2000 },
    { "gic500_gich",              0x6f010000ULL, 0x1000 },
    { "gic500_gicv",              0x6f020000ULL, 0x2000 },
    /* MAIN domain peripherals */
    { "bist_main14",              0x033c0000ULL, 0x400 },
    { "usbss0",                   0x04104000ULL, 0x100 },
    { "vpu0",                     0x04210000ULL, 0x10000 },
    { "vpu1",                     0x04220000ULL, 0x10000 },
    { "dphy_tx0",                 0x04480000ULL, 0x1000 },
    { "ti_csi2rx0",               0x04500000ULL, 0x10000 },
    { "ti_csi2rx1",               0x04510000ULL, 0x10000 },
    { "ti_csi2rx2",               0x04520000ULL, 0x10000 },
    { "dphy0",                    0x04580000ULL, 0x1100 },
    { "dphy1",                    0x04590000ULL, 0x1100 },
    { "dphy2",                    0x045a0000ULL, 0x1100 },
    { "dsi0_wrapper",             0x04710000ULL, 0x100 },
    { "dsi0",                     0x04800000ULL, 0x100000 },
    /* DSS0 (0x04a00000, 0x120000) is the DISPC register model's (dss0) */
    { "main_crypto",              0x04e00000ULL, 0x1200 },
    { "main_crypto_rng",          0x04e10000ULL, 0x100 },
    /* ufs_wrapper 0x04e80000 and ufs 0x04e84000: ti_j784s4_realize_ufs() */
    /* "mhdp_j721e_intg" 0x04f40000: ti-j784s4-edp (ti_j784s4_realize_mhdp()) */
    /* under the SDHCIs' 0x100: the tails (CQHCI at 0x200) stay logged */
    { "main_sdhci0",              0x04f80000ULL, 0x1000 },
    { "main_sdhci1",              0x04fb0000ULL, 0x1000 },
    { "main_r5fss2_core0",        0x05900000ULL, 0x20000 },
    { "main_r5fss2_core1",        0x05a00000ULL, 0x20000 },
    { "main_r5fss0_core0",        0x05c00000ULL, 0x20000 },
    { "main_r5fss0_core1",        0x05d00000ULL, 0x20000 },
    { "main_r5fss1_core0",        0x05e00000ULL, 0x20000 },
    { "main_r5fss1_core1",        0x05f00000ULL, 0x20000 },
    { "usb0",                     0x06000000ULL, 0x30000 },
    /* "mhdp" 0x0a000000: cdns-mhdp8546 (ti_j784s4_realize_mhdp()) */
    /* MAIN NAVSS */
    { "main_bcdma_csi_gcfg",      0x311a0000ULL, 0x100 },
    { "bcdma_csi_tchanrt",        0x35c00000ULL, 0x10000 },
    { "bcdma_csi_rchanrt",        0x35d00000ULL, 0x20000 },
    { "bcdma_csi_ringrt",         0x35e00000ULL, 0x80000 },
    /*
     * MCU NAVSS. The ring accelerator (ti_j784s4_realize_mcu_navss())
     * covers its rt, fifos and cfg windows up to its 286 rings only:
     * these three stay beneath it and catch the rest.
     */
    { "mcu_ringacc_cfg",          0x28440000ULL, 0x40000 },
    { "mcu_ringacc_fifos",        0x2b000000ULL, 0x400000 },
    { "mcu_ringacc_rt",           0x2b800000ULL, 0x400000 },
    /* MCU domain */
    { "mcu_i2c0",                 0x40b00000ULL, 0x100 },
    { "mcu_i2c1",                 0x40b10000ULL, 0x100 },
    { "mcu_conf",                 0x40f00000ULL, 0x20000 },
    /* WKUP domain */
    { "wkup_vtm0",                0x42040000ULL, 0x1000 },
    { "wkup_vtm0_mmr",            0x42050000ULL, 0x1000 },
    { "wkup_i2c0",                0x42120000ULL, 0x100 },
    /* "hsm" 0x43c00000 (256 KB): RAM (j784s4.hsm-sram) */
    { "sms_debug_messages",       0x44083000ULL, 0x1000 },
    /*
     * The DSS QoS registers TI's R5 SPL writes (setup_qos(), 0x45dc2000,
     * 0x45dc2400) are in CBASS_AC_NONSAFE0's QoS block, modelled
     * by ti-k3-cbass-qos.
     */
    /*
     * The SA3 secure proxy's model covers the first 64 KiB (16 threads,
     * as its target data window); these catch the rest.
     */
    { "secure_proxy_sa3_scfg",    0x44860000ULL, 0x20000 },
    { "secure_proxy_sa3_rt",      0x44880000ULL, 0x20000 },
};

/* Arrays of identical blocks: name%u, base + n * stride. */
typedef struct J784S4RegionArray {
    const char *fmt;
    hwaddr base;
    hwaddr stride;
    uint64_t size;
    unsigned first;
    unsigned count;
} J784S4RegionArray;

static const J784S4RegionArray j784s4_block_arrays[] = {
    { "main_i2c%u",          0x02000000ULL, 0x10000, 0x100,   0, 7 },
    { "pcie%u_rc",           0x02900000ULL, 0x10000, 0x10000, 0, 4 },
    { "mcasp%u",             0x02b00000ULL, 0x10000, 0x10000, 0, 5 },
    { "main_ehrpwm%u",       0x03000000ULL, 0x10000, 0x100,   0, 6 },
};

/* GIC SPIs of main_uart0..9 (k3-j784s4-j742s2-main-common.dtsi). */
static const int j784s4_main_uart_spi[TI_J784S4_MAIN_UART_NUM] = {
    192, 193, 194, 195, 196, 197, 198, 199, 248, 249,
};

static void j784s4_unimp(TIJ784S4State *s, MemoryRegion *sysmem,
                         const char *name, hwaddr base, uint64_t size,
                         int priority)
{
    ti_j784s4_unmodelled_add(&s->unmodelled, sysmem, name, base, size,
                             TI_J784S4_UNMOD_BLOCK, priority);
}

static void j784s4_create_unimplemented(TIJ784S4State *s,
                                       MemoryRegion *sysmem)
{
    for (int i = 0; i < ARRAY_SIZE(j784s4_bus_windows); i++) {
        const J784S4Region *r = &j784s4_bus_windows[i];

        j784s4_unimp(s, sysmem, r->name, r->base, r->size, UNIMP_PRIO_BUS);
    }
    for (int i = 0; i < ARRAY_SIZE(j784s4_blocks); i++) {
        const J784S4Region *r = &j784s4_blocks[i];

        /*
         * TDA4xP: one video codec (SPRSP79D Table 4-1 VENC/VDEC "Enc/Dec
         * 480 MP/s", TDA4VH88 960), and TDA4VPE4/TDA4APE4 (has-codec1
         * off; SPRSPB4C Table 4-1 "Enc/Dec 480MP/s", xPE6 960): CODEC1's
         * VPU is not named, its window stays with the catch-all map.
         * HW-VERIFY(bus): on TDA4VPE4 and TDA4APE4 the video codec that is missing is CODEC1 (vpu1, 0x04220000; DEVICE_FEATURE4 bit 27 VID_CODEC1 clear), CODEC0 present; TI: SPRSPB4C Table 4-1 gives TDA4xPE4 "Enc/Dec 480MP/s" against 960 on TDA4xPE6, without naming the instance; check: on a TDA4VPE4 board U-Boot md.l 0x43000070 1: bits 27:26 read 01b if CODEC1 is the one off
         * HW-VERIFY(bus): on TDA4VP88 the video codec that is missing is CODEC1 (vpu1, 0x04220000; DEVICE_FEATURE4 bit 27 VID_CODEC1 clear), CODEC0 (vpu0, 0x04210000) present; TI: SPRSP79D Table 4-1 gives "Enc/Dec 480 MP/s" and Table 6-1 note 3 one codec module ("1x VENCDEC") without naming the instance (TRM 5.1.2.13 says that DEVICE_FEATUREx and FEATURE_STATx show whether a module is enabled; that they are its only mark is our inference); check: on a TDA4VP88 board U-Boot md.l 0x43000070 1: bits 27:26 read 01b if CODEC1 is the one off
         */
        if ((s->variant == TI_J784S4_VARIANT_TDA4XP || !s->has_codec1) &&
            !strcmp(r->name, "vpu1")) {
            continue;
        }
        j784s4_unimp(s, sysmem, r->name, r->base, r->size, UNIMP_PRIO_BLOCK);
    }
    for (int i = 0; i < ARRAY_SIZE(j784s4_block_arrays); i++) {
        const J784S4RegionArray *a = &j784s4_block_arrays[i];

        for (unsigned n = 0; n < a->count; n++) {
            g_autofree char *name = g_strdup_printf(a->fmt, a->first + n);

            j784s4_unimp(s, sysmem, name, a->base + n * a->stride, a->size,
                         UNIMP_PRIO_BLOCK);
        }
    }
    ti_j784s4_unmodelled_add_trm_map(&s->unmodelled, sysmem);
}

/*
 * GPIO modules (ti-k3-gpio). Base: TI's dtb and the register
 * spreadsheet's sheet 126; TISCI device ids: devices.html; bank b goes
 * to router input first + b (TISCI 12.02.03 interrupt_cfg.html, TI's
 * appendix); banks: the inputs TISCI routes; pins wired: TRM SPRUJ52E
 * §5.5.16.3 (main 0-65, wkup 0-88; the dtb's ti,ngpio agrees). The
 * bank interrupts are levels; the routers forward them to the GIC once
 * the DMSC has programmed them on RM_IRQ_SET.
 */
static const struct {
    const char *name;
    hwaddr base;
    uint16_t dev_id;
    int router;
    unsigned first_input;
    unsigned banks;
    unsigned pins;
} j784s4_gpio[TI_J784S4_GPIO_NUM] = {
    [TI_J784S4_GPIO_MAIN0] = { "main-gpio0", 0x00600000ULL, 163,
                               TI_J784S4_INTR_MAIN_GPIO, 145, 8, 66 },
    [TI_J784S4_GPIO_MAIN2] = { "main-gpio2", 0x00610000ULL, 164,
                               TI_J784S4_INTR_MAIN_GPIO, 154, 8, 66 },
    [TI_J784S4_GPIO_MAIN4] = { "main-gpio4", 0x00620000ULL, 165,
                               TI_J784S4_INTR_MAIN_GPIO, 163, 8, 66 },
    [TI_J784S4_GPIO_MAIN6] = { "main-gpio6", 0x00630000ULL, 166,
                               TI_J784S4_INTR_MAIN_GPIO, 172, 8, 66 },
    [TI_J784S4_GPIO_WKUP0] = { "wkup-gpio0", 0x42110000ULL, 167,
                               TI_J784S4_INTR_WKUP_GPIO, 103, 6, 89 },
    [TI_J784S4_GPIO_WKUP1] = { "wkup-gpio1", 0x42100000ULL, 168,
                               TI_J784S4_INTR_WKUP_GPIO, 112, 6, 89 },
};

/*
 * The CBASS null-error loggers the catch-all feeds (ti-k3-cbass-err; TRM
 * SPRUJ52E 3.2.5, the register workbook's _ERR sheets 152-151 and 008-7,
 * bases TRM Tables 2-1 to 2-3). Their DEFAULT_ERR_INTR_OUT_0 (the
 * appendix's interrupt inputs sheet): GIC500SS_SPI_IN_791 / 920 / 952,
 * which is QEMU GIC input 759 / 888 / 920 (a reading: the sheet's SPI_IN
 * number less 32, as the machine's other pairs, e.g. OSPI0 872 -> 840);
 * the MAIN R5FSSn cores' VIM inputs 363 / 481 / 485; the MCU R5FSS0
 * cores' VIM 148 (MCU) and 151 (WKUP). MAIN_CBASS0 reaches the MCU R5s
 * only through MAIN2MCU_LVL_INTRTR0 input 167 (not modelled: not wired);
 * the C7x CLEC inputs are left out (no C7x). The MMIO lies in its domain
 * (MAIN, or MCU/WKUP), so the reset-domain scan files it there.
 */
static const struct {
    const char *name;
    hwaddr base;
    int spi;
    int main_r5;
    int mcu_r5;
} j784s4_cbass_err[TI_J784S4_UNMOD_CBASS_NUM] = {
    /* HW-VERIFY(bus): the appendix's GIC500SS_SPI_IN_n is interrupt ID n (QEMU GIC SPI n - 32, the dts number): the MAIN, MCU and WKUP CBASS0 DEFAULT_ERR_INTR on 791, 920 and 952 are INTIDs 791, 920 and 952; TI: the appendix interrupt inputs sheet (001-interrupts-inputs.csv l.1685, 1745, 1753) gives the SPI_IN numbers; whether SPI_IN counts from INTID 0 or from 32 is not said (taken from the machine's other pairs: OSPI0 SPI_IN 872 is dts SPI 840); check: Linux on the EVM: devmem2 0x00b00058 w 1 (ERR_INTR_ENABLE_SET), devmem2 0x800 (bus error), devmem2 0x01800260 (GICD_ISPENDR24): the model is right if bit 23 (INTID 791) is set; then devmem2 0x00b00054 w 1 and devmem2 0x00b0005c w 1 */
    { "main-cbass0-err", 0x00b00000, 759, 363, -1 },
    { "mcu-cbass0-err",  0x47100000, 888, 481, 148 },
    { "wkup-cbass0-err", 0x42400000, 920, 485, 151 },
};

static void j784s4_cba_err(void *opaque, int n, int level);

static bool ti_j784s4_realize_cbass_err(TIJ784S4State *s, Error **errp)
{
    for (int i = 0; i < TI_J784S4_UNMOD_CBASS_NUM; i++) {
        SysBusDevice *sbd = SYS_BUS_DEVICE(&s->cbass_err[i]);
        g_autofree char *name =
            g_strdup_printf("%s-irq-split", j784s4_cbass_err[i].name);
        DeviceState *split;
        int vim[TI_J784S4_R5F_NUM];
        int n = 1, k = 0;

        if (!sysbus_realize(sbd, errp)) {
            return false;
        }
        memory_region_add_subregion(get_system_memory(),
                                    j784s4_cbass_err[i].base,
                                    sysbus_mmio_get_region(sbd, 0));
        for (int c = 0; c < s->r5f_num; c++) {
            /* Cores 0 and 1 are the MCU R5FSS0's (j784s4_r5_info[]). */
            vim[c] = c < 2 ? j784s4_cbass_err[i].mcu_r5
                           : j784s4_cbass_err[i].main_r5;
            n += vim[c] >= 0;
        }
        split = qdev_new(TYPE_SPLIT_IRQ);
        object_property_add_child(OBJECT(s), name, OBJECT(split));
        qdev_prop_set_uint16(split, "num-lines", n);
        if (!qdev_realize_and_unref(split, NULL, errp)) {
            return false;
        }
        sysbus_connect_irq(sbd, 0, qdev_get_gpio_in(split, 0));
        qdev_connect_gpio_out(split, k++,
                              qdev_get_gpio_in(DEVICE(&s->gic),
                                               j784s4_cbass_err[i].spi));
        qdev_connect_gpio_out_named(DEVICE(sbd), TI_K3_CBASS_ERR_OUT, 0,
                                    qemu_allocate_irq(j784s4_cba_err, s, i));
        for (int c = 0; c < s->r5f_num; c++) {
            if (vim[c] >= 0) {
                qdev_connect_gpio_out(split, k++,
                                      qdev_get_gpio_in(DEVICE(&s->r5[c].vim),
                                                       vim[c]));
            }
        }
    }
    return true;
}

/*
 * WKUP_CTRL_MMR0's CBA error status registers (sheet 76, all bits R,
 * reset X): which bus segment's null-error logger holds an error.
 * J784S4_CBA_NONE: a logger with no bit (PULSAR1_PERIPH_SWITCH,
 * AC_MERGER, MCU_CBASS_DEBUG). Indices into TIJ784S4State.cba_err_stat.
 */
enum {
    J784S4_CBA_DBG,     /* DBG_CBA_ERR_STAT 200h */
    J784S4_CBA_FW,      /* FW_CBA_ERR_STAT 204h */
    J784S4_CBA_NONFW,   /* NONFW_CBA_ERR_STAT 208h (its own bits) */
    J784S4_CBA_MAIN,    /* MAIN_CBA_ERR_STAT 210h */
    J784S4_CBA_NONE,
};

static void j784s4_cba_seg_err(void *opaque, int n, int level);

/*
 * The other 22 CBASS _ERR blocks (TRM Table 2-1 to 2-3, 03-2-memory-maps.md:
 * every "*CBASS*_ERR" entry; register workbook sheets 003, 011-024, 124,
 * 227-230, the layout of MAIN_CBASS_ERR, PID 6600D101h but CBASS_HC2's
 * 66000902h, workbook sheet 17): ti-k3-cbass-err. A hole between
 * two targets of one sub-CBASS (appendix target firewall sheets, column
 * IP; hw/arm/ti-j784s4-cbass-targets.c.inc, 15 of these CBASSes) is
 * captured in that CBASS's block (hole_sub_cbass() in
 * ti-j784s4-unmodelled.c, docs/j784s4/blocks/interconnect/model.md); a DMA
 * master whose
 * ISC sits in a sub-CBASS (eMMC0: CBASS_HC2_0, eMMC1: CBASS_RC0) has its
 * hole accesses captured there (ti_k3_cbass_isc_entry_err()); software
 * can set RAW_STAT, enable and clear in all of them. Interrupts:
 * <CBASS>_DEFAULT_ERR_INTR_OUT_0 of TI's appendix
 * 001-interrupts-inputs.csv, GIC500SS_SPI_IN 792, 793, 921, 953 (less 32,
 * as above); several blocks share one input, so an OR gate per input,
 * which also drives the R5 VIMs and the MAIN2MCU router
 * (j784s4_cbass_err_or[]).
 */
static const struct {
    const char *name;
    hwaddr base;
    uint32_t pid;
    int spi;
    int stat;           /* J784S4_CBA_*: the WKUP_CTRL_MMR0 status register */
    int bit;            /* its segment bit */
} j784s4_cbass_err_x[] = {
    { "cbass-infra-non-safe0-err",      0x00b04000, 0x6600d101, 760,
      J784S4_CBA_NONFW, 5 },
    { "cbass-fw0-err",                  0x00b08000, 0x6600d101, 921,
      J784S4_CBA_FW, 2 },
    { "cbass-debug0-err",               0x02a80000, 0x6600d101, 889,
      J784S4_CBA_DBG, 1 },
    { "cbass-hc2-0-err",                0x02a83000, 0x66000902, 761,
      J784S4_CBA_MAIN, 6 },
    { "cbass-ac-cfg0-err",              0x02a84000, 0x6600d101, 761,
      J784S4_CBA_MAIN, 1 },
    { "cbass-ac-nonsafe0-err",          0x02a85000, 0x6600d101, 761,
      J784S4_CBA_MAIN, 0 },
    { "cbass-datadebug0-err",           0x02a86000, 0x6600d101, 761,
      J784S4_CBA_MAIN, 7 },
    { "cbass-csi0-err",                 0x02a88000, 0x6600d101, 761,
      J784S4_CBA_MAIN, 9 },
    { "cbass-hc-cfg0-err",              0x02a89000, 0x6600d101, 761,
      J784S4_CBA_MAIN, 5 },
    { "cbass-rc0-err",                  0x02a8c000, 0x6600d101, 761,
      J784S4_CBA_MAIN, 2 },
    { "cbass-rc-cfg0-err",              0x02a8d000, 0x6600d101, 761,
      J784S4_CBA_MAIN, 3 },
    { "cbass-ipphy0-err",               0x02a8f000, 0x6600d101, 761,
      J784S4_CBA_MAIN, 10 },
    { "pulsar0-mem-cbass0-err",         0x02a90000, 0x6600d101, 761,
      J784S4_CBA_MAIN, 16 },
    { "pulsar0-slv-cbass0-err",         0x02a91000, 0x6600d101, 761,
      J784S4_CBA_MAIN, 17 },
    { "pulsar1-mem-cbass0-err",         0x02a92000, 0x6600d101, 761,
      J784S4_CBA_MAIN, 18 },
    { "cbass-ipphy-safe0-err",          0x02a94000, 0x6600d101, 761,
      J784S4_CBA_MAIN, 13 },
    { "pulsar1-periph-switch-cbass0-err", 0x02a95000, 0x6600d101, 761,
      J784S4_CBA_NONE, 0 },
    { "cbass-ac-cfg-nonsafe0-err",      0x02a97000, 0x6600d101, 761,
      J784S4_CBA_MAIN, 4 },
    { "ac-merger-cbass0-err",           0x02a98000, 0x6600d101, 761,
      J784S4_CBA_NONE, 0 },
    { "mcu-cbass-debug0-err",           0x47104000, 0x6600d101, 889,
      J784S4_CBA_NONE, 0 },
    { "mcu-cbass-fw0-err",              0x47108000, 0x6600d101, 921,
      J784S4_CBA_FW, 1 },
    { "wkup-fw-cbass0-err",             0x42404000, 0x6600d101, 921,
      J784S4_CBA_FW, 0 },
};

/*
 * Where each OR gate's line goes besides the GIC (appendix
 * 001-interrupts-inputs.csv, the <CBASS>_DEFAULT_ERR_INTR_OUT_0 rows):
 * GIC500SS_SPI_IN 792 / 793 / 921 / 953; the MAIN R5FSSn cores'
 * INTR_IN 364 / 362 / 482 / 483; MAIN2MCU_LVL_INTRTR0 IN 168 / 156 (to
 * the MCU R5s through the router) for the first two, the MCU R5FSS0
 * cores' INTR_IN 149 / 150 for the other two. The C7x CLEC copies come
 * with the GIC lines: ti_j784s4_gic_spi_tap() gives every GIC SPI input
 * to the CLEC input of the same number.
 */
static const struct {
    int spi;
    int main_r5;
    int mcu_r5;         /* -1: reaches the MCU R5s through the router */
    int lvl;            /* MAIN2MCU_LVL_INTRTR0 input, -1: none */
} j784s4_cbass_err_or[] = {
    { 760, 364, -1, 168 },
    { 761, 362, -1, 156 },
    { 889, 482, 149, -1 },
    { 921, 483, 150, -1 },
};

static void j784s4_r5_qos_connect(TIJ784S4State *s, TIK3CbassQos *qos,
                                  const char *inst);

static bool ti_j784s4_realize_cbass_stubs(TIJ784S4State *s, Error **errp)
{
    DeviceState *gate[ARRAY_SIZE(j784s4_cbass_err_or)];
    int used[ARRAY_SIZE(j784s4_cbass_err_or)] = { 0 };

    for (int g = 0; g < ARRAY_SIZE(j784s4_cbass_err_or); g++) {
        int spi = j784s4_cbass_err_or[g].spi;
        int n = 0, k = 0, nout = 1;
        int vim[TI_J784S4_R5F_NUM];
        DeviceState *split;

        for (int i = 0; i < ARRAY_SIZE(j784s4_cbass_err_x); i++) {
            n += j784s4_cbass_err_x[i].spi == spi;
        }
        g_autofree char *name = g_strdup_printf("cbass-err-or-%d", spi);
        g_autofree char *sname = g_strdup_printf("cbass-err-or-%d-split",
                                                 spi);

        gate[g] = qdev_new(TYPE_OR_IRQ);
        object_property_add_child(OBJECT(s), name, OBJECT(gate[g]));
        qdev_prop_set_uint16(gate[g], "num-lines", n);
        if (!qdev_realize_and_unref(gate[g], NULL, errp)) {
            return false;
        }
        for (int c = 0; c < s->r5f_num; c++) {
            /* Cores 0 and 1 are the MCU R5FSS0's (j784s4_r5_info[]). */
            vim[c] = c < 2 ? j784s4_cbass_err_or[g].mcu_r5
                           : j784s4_cbass_err_or[g].main_r5;
            nout += vim[c] >= 0;
        }
        nout += j784s4_cbass_err_or[g].lvl >= 0;
        split = qdev_new(TYPE_SPLIT_IRQ);
        object_property_add_child(OBJECT(s), sname, OBJECT(split));
        qdev_prop_set_uint16(split, "num-lines", nout);
        if (!qdev_realize_and_unref(split, NULL, errp)) {
            return false;
        }
        qdev_connect_gpio_out(gate[g], 0, qdev_get_gpio_in(split, 0));
        qdev_connect_gpio_out(split, k++,
                              qdev_get_gpio_in(DEVICE(&s->gic), spi));
        for (int c = 0; c < s->r5f_num; c++) {
            if (vim[c] >= 0) {
                qdev_connect_gpio_out(split, k++,
                                      qdev_get_gpio_in(DEVICE(&s->r5[c].vim),
                                                       vim[c]));
            }
        }
        if (j784s4_cbass_err_or[g].lvl >= 0) {
            qdev_connect_gpio_out(split, k++, qdev_get_gpio_in(
                DEVICE(&s->intr[TI_J784S4_INTR_MAIN2MCU_LVL]),
                j784s4_cbass_err_or[g].lvl));
        }
    }
    for (int i = 0; i < ARRAY_SIZE(j784s4_cbass_err_x); i++) {
        DeviceState *dev = qdev_new(TYPE_TI_K3_CBASS_ERR);
        int g = 0;

        object_property_add_child(OBJECT(s), j784s4_cbass_err_x[i].name,
                                  OBJECT(dev));
        qdev_prop_set_uint32(dev, "pid", j784s4_cbass_err_x[i].pid);
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), errp)) {
            return false;
        }
        memory_region_add_subregion(get_system_memory(),
                                    j784s4_cbass_err_x[i].base,
                                    sysbus_mmio_get_region(
                                        SYS_BUS_DEVICE(dev), 0));
        while (j784s4_cbass_err_or[g].spi != j784s4_cbass_err_x[i].spi) {
            g++;
        }
        sysbus_connect_irq(SYS_BUS_DEVICE(dev), 0,
                           qdev_get_gpio_in(gate[g], used[g]++));
        if (j784s4_cbass_err_x[i].stat != J784S4_CBA_NONE) {
            qdev_connect_gpio_out_named(dev, TI_K3_CBASS_ERR_OUT, 0,
                                        qemu_allocate_irq(j784s4_cba_seg_err,
                                                          s, i));
        }
    }
    /* the loggers that take a hole between their CBASS's own targets */
    for (size_t i = 0; i < ti_j784s4_unmodelled_num_sub_err(); i++) {
        Object *o = object_resolve_path_component(OBJECT(s),
                        ti_j784s4_unmodelled_sub_err_dev(i));

        g_assert(o);
        ti_j784s4_unmodelled_set_sub_err(i, TI_K3_CBASS_ERR(o));
    }
    /*
     * The CBASS initiator-side security controls (hw/misc/ti-k3-cbass-isc.c,
     * 74 endpoints over the catch-all's *_ISC and VPACn_DMSC_VPAC_SCRMISC
     * windows), each sheet's CBASS null-error logger linked for the DMA
     * masters whose decode errors their own CBASS captures; the catch-all
     * and the firewalls take the masters' attributes through them. One
     * device for all 74, in the MCU/WKUP windows (0x45810000-0x458d9fff):
     * kept by a MAIN reset. Not modelled: the workbook gives the VPACs'
     * SCRMISC fields (sheet 248) the reset source main_srst_mod_g_rst_n,
     * so a MAIN reset should take those 8 endpoints back to their resets.
     */
    /* HW-VERIFY(bus): every CBASS ISC register block keeps its values through a MAIN-domain reset (SW_MAIN_POR, SW_MAIN_WARMRST, PORz), the eight of MAIN CBASSes (CBASS_RC0, _HC2_0, _DATADEBUG0, _AC_NONSAFE0, _IPPHY_SAFE0, AM_PULSAR0_MEM, AM_PULSAR1_MEM, AM_PULSAR1_PERIPH_SWITCH) as well as MCU_CBASS0_ISC; TI: MCU_CBASS0_ISC is in TRM SPRUJ52E Table 2-2 (MCU), the other eight in Table 2-1 (MAIN), all in the DMSC's configuration space at 0x458xxxxx next to the firewall (0x45000000) and QoS (0x45d00000) MMRs; no reset domain is given for any of them (Table 5-29 and 3.2.3.1 silent); check: on the EVM from TIFS-privileged code (or JTAG with the ISC region's firewall open) write 0x00001000 to 0x4589B410 (MMCSD0 EMMCSS_WR region 0 START_ADDRESS_L, CBASS_HC2_0), unlock WKUP partition 6 (0x43019008 = 0x68ef3490, 0x4301900c = 0xd172bc5a), write 0x43018174 = 0x00060000 (SW_MAIN_WARMRST), wait for 0x43018178 bit 0, read 0x4589B410: the model is right if it still reads 0x00001000 (0 means the MAIN ISCs are MAIN-domain: give them their own device, reset by the MAIN reset) */
    {
        static const char *const err_link[][2] = {
            { "err-ac-nonsafe0", "cbass-ac-nonsafe0-err" },
            { "err-datadebug0", "cbass-datadebug0-err" },
            { "err-hc2-0", "cbass-hc2-0-err" },
            { "err-ipphy-safe0", "cbass-ipphy-safe0-err" },
            { "err-rc0", "cbass-rc0-err" },
            { "err-pulsar0-mem", "pulsar0-mem-cbass0-err" },
            { "err-pulsar1-mem", "pulsar1-mem-cbass0-err" },
            { "err-pulsar1-periph", "pulsar1-periph-switch-cbass0-err" },
        };
        DeviceState *isc = qdev_new(TYPE_TI_K3_CBASS_ISC);

        object_property_add_child(OBJECT(s), "cbass-isc", OBJECT(isc));
        object_property_set_link(OBJECT(isc), "err-mcu-cbass0",
                                 OBJECT(&s->cbass_err[
                                     TI_J784S4_UNMOD_CBASS_MCU]),
                                 &error_abort);
        for (int i = 0; i < ARRAY_SIZE(err_link); i++) {
            object_property_set_link(OBJECT(isc), err_link[i][0],
                                     object_resolve_path_component(
                                         OBJECT(s), err_link[i][1]),
                                     &error_abort);
        }
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(isc), errp)) {
            return false;
        }
        for (int i = 0; i < ti_k3_cbass_isc_num_endpoints; i++) {
            memory_region_add_subregion(get_system_memory(),
                                        ti_k3_cbass_isc_endpoints[i].base,
                                        &TI_K3_CBASS_ISC(isc)->iomem[i]);
        }
        ti_j784s4_unmodelled_set_isc(TI_K3_CBASS_ISC(isc));
    }
    /*
     * Firewalls: the enforcement overlays over the system address space,
     * the CBASS_FW registers (0x45000000) and _GLB loggers (0x45b00000)
     * above the TI dtb's MCU_MMRS_NAVSS window, their exception lines to
     * the DMSC ("notifies WKUP_DMSC0", TRM 3.2.4.2.1).
     */
    object_property_set_link(OBJECT(&s->fwl), "dmsc", OBJECT(&s->dmsc),
                             &error_abort);
    object_property_set_link(OBJECT(&s->fwl), "memory",
                             OBJECT(get_system_memory()), &error_abort);
    if (!sysbus_realize(SYS_BUS_DEVICE(&s->fwl), errp)) {
        return false;
    }
    memory_region_add_subregion_overlap(get_system_memory(), 0x45000000,
                                        sysbus_mmio_get_region(
                                            SYS_BUS_DEVICE(&s->fwl), 0),
                                        -100);
    memory_region_add_subregion_overlap(get_system_memory(), 0x45b00000,
                                        sysbus_mmio_get_region(
                                            SYS_BUS_DEVICE(&s->fwl), 1),
                                        -100);
    for (uint32_t i = 0; i < s->fwl.num_glb && i < TI_DMSC_FWL_EXC_LINES;
         i++) {
        qdev_connect_gpio_out_named(DEVICE(&s->fwl), "exception", i,
                                    qdev_get_gpio_in_named(DEVICE(&s->dmsc),
                                                           "fwl-exception",
                                                           i));
    }
    s->dmsc.fwl_notify = ti_j784s4_fwl_notify;
    s->dmsc.fwl_notify_opaque = &s->fwl;
    ti_j784s4_fwl_notify(&s->fwl, -1);

    /* The CBASS QoS registers (hw/misc/ti-k3-cbass-qos.c), any master. */
    for (int i = 0; i < ti_k3_cbass_qos_num_blocks; i++) {
        DeviceState *dev = qdev_new(TYPE_TI_K3_CBASS_QOS);
        g_autofree char *name = g_strdup_printf("cbass-qos-%s",
                                    ti_k3_cbass_qos_blocks[i].inst);

        object_property_add_child(OBJECT(s), name, OBJECT(dev));
        qdev_prop_set_uint32(dev, "block", i);
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), errp)) {
            return false;
        }
        /* its LDC0_M_MST maps steer the VPAC LDCs' reads */
        if (!strcmp(ti_k3_cbass_qos_blocks[i].inst, "CBASS_AC_NONSAFE0")) {
            s->cbass_qos_ac = dev;
        }
        /* the R5F cores' maps steer the cores' accesses */
        j784s4_r5_qos_connect(s, TI_K3_CBASS_QOS(dev),
                              ti_k3_cbass_qos_blocks[i].inst);
        /*
         * its EMMCSD4SS maps steer MMCSD1's DMA, CBASS_HC2_0's EMMC8SS
         * maps MMCSD0's (j784s4_mmcsd_translate)
         */
        if (!strcmp(ti_k3_cbass_qos_blocks[i].inst, "CBASS_RC0")) {
            s->cbass_qos_rc = dev;
        }
        if (!strcmp(ti_k3_cbass_qos_blocks[i].inst, "CBASS_HC2_0")) {
            s->cbass_qos_hc2 = dev;
        }
        memory_region_add_subregion(get_system_memory(),
                                    ti_k3_cbass_qos_blocks[i].base,
                                    sysbus_mmio_get_region(
                                        SYS_BUS_DEVICE(dev), 0));
    }
    return true;
}

static void ti_j784s4_init(Object *obj)
{
    TIJ784S4State *s = TI_J784S4(obj);
    static const uint32_t cpsw9g_phy_addr[TI_J784S4_CPSW9G_PORTS] = {
        0xff, 0xff, 0xff, 0xff, 0x11, 0x12, 0x10, 0x13,
    };

    ti_j784s4_pok_instance_init(s);
    /* USARTn_CLK_CTRL's reset divider (/4) in use before the first reset */
    memset(s->usart_div, 3, sizeof(s->usart_div));
    memset(s->cpsw_phy, 0, sizeof(s->cpsw_phy));
    for (int n = 0; n < TI_J784S4_CPSW9G_PORTS; n++) {
        s->cpsw_phy[TI_J784S4_CPSW_9G][n].addr = cpsw9g_phy_addr[n];
        s->cpsw_phy[TI_J784S4_CPSW_9G][n].type = n < 4 ?
            TI_K3_CPSW_PHY_DP83867 : TI_K3_CPSW_PHY_VSC8514;
        /* TI's quad-port overlay: ports 5-8 QSGMII to the VSC8514 */
        s->cpsw_phy[TI_J784S4_CPSW_9G][n].mode = n < 4 ?
            TI_K3_CPSW_MODE_RGMII : TI_K3_CPSW_MODE_QSGMII;
    }
    s->cpsw_phy[TI_J784S4_CPSW_MCU][0].mode = TI_K3_CPSW_MODE_RGMII;
    s->cpsw_phy[TI_J784S4_CPSW_MAIN1][0].mode = TI_K3_CPSW_MODE_RGMII;

    s->a72_num = TI_J784S4_A72_NUM;     /* until realize reads the variant */
    for (int i = 0; i < TI_J784S4_A72_NUM; i++) {
        object_initialize_child(obj, "a72[*]", &s->a72[i],
                                ARM_CPU_TYPE_NAME("cortex-a72"));
    }
    object_initialize_child(obj, "gic", &s->gic, TYPE_ARM_GICV3);
    object_initialize_child(obj, "its", &s->its, TYPE_ARM_GICV3_ITS);
    for (int i = 0; i < TI_J784S4_MAIN_UART_NUM; i++) {
        object_initialize_child(obj, "main-uart[*]", &s->main_uart[i],
                                TYPE_AM64_UART);
    }
    object_initialize_child(obj, "mcu-uart0", &s->mcu_uart0, TYPE_AM64_UART);
    object_initialize_child(obj, "wkup-uart0", &s->wkup_uart0, TYPE_AM64_UART);
    object_initialize_child(obj, "sec-proxy", &s->sec_proxy,
                            TYPE_TI_SEC_PROXY);
    object_initialize_child(obj, "sec-proxy-mcu", &s->sec_proxy_mcu,
                            TYPE_TI_SEC_PROXY);
    object_initialize_child(obj, "sec-proxy-sa3", &s->sec_proxy_sa3,
                            TYPE_TI_SEC_PROXY);
    object_initialize_child(obj, "dmsc", &s->dmsc, TYPE_TI_DMSC);
    object_initialize_child(obj, "wkup-ctrlmmr", &s->wkup_ctrlmmr,
                            TYPE_TI_K3_CTRLMMR);
    object_initialize_child(obj, "gtc", &s->gtc, TYPE_TI_K3_GTC);
    object_initialize_child(obj, "gpu", &s->gpu, TYPE_TI_J784S4_GPU);
    object_initialize_child(obj, "msmc-cfg", &s->msmc_cfg, TYPE_TI_J7_MSMC);
    object_initialize_child(obj, "msmc2-cfg", &s->msmc2_cfg, TYPE_TI_J7_MSMC);
    object_initialize_child(obj, "navss0-nbss", &s->nbss, TYPE_TI_J7_NBSS);
    object_initialize_child(obj, "dmsc-boot", &s->cc_boot,
                            TYPE_TI_J7_CC_BOOT);
    object_initialize_child(obj, "cc-privid", &s->cc_privid,
                            TYPE_TI_J7_CC_PRIVID);
    object_initialize_child(obj, "main-gpio-intr",
                            &s->intr[TI_J784S4_INTR_MAIN_GPIO],
                            TYPE_TI_K3_INTR);
    object_initialize_child(obj, "wkup-gpio-intr",
                            &s->intr[TI_J784S4_INTR_WKUP_GPIO],
                            TYPE_TI_K3_INTR);
    object_initialize_child(obj, "main-navss-intr",
                            &s->intr[TI_J784S4_INTR_NAVSS], TYPE_TI_K3_INTR);
    object_initialize_child(obj, "main2mcu-lvl-intr",
                            &s->intr[TI_J784S4_INTR_MAIN2MCU_LVL],
                            TYPE_TI_K3_INTR);
    object_initialize_child(obj, "main2mcu-pls-intr",
                            &s->intr[TI_J784S4_INTR_MAIN2MCU_PLS],
                            TYPE_TI_K3_INTR);
    object_initialize_child(obj, "cmpevent-intr",
                            &s->intr[TI_J784S4_INTR_CMPEVENT],
                            TYPE_TI_K3_INTR);
    object_initialize_child(obj, "timesync-intr",
                            &s->intr[TI_J784S4_INTR_TIMESYNC],
                            TYPE_TI_K3_INTR);
    object_initialize_child(obj, "mcu-navss-intr",
                            &s->intr[TI_J784S4_INTR_MCU_NAVSS],
                            TYPE_TI_K3_INTR);
    for (int i = 0; i < TI_J784S4_GPIO_NUM; i++) {
        object_initialize_child(obj, j784s4_gpio[i].name, &s->gpio[i],
                                TYPE_TI_K3_GPIO);
        /* -global ti-j784s4.<name>-pull-up-lo=<mask> sets one instance */
        for (int h = 0; h < 2; h++) {
            const char *p = h ? "pull-up-hi" : "pull-up-lo";
            g_autofree char *alias = g_strdup_printf("%s-%s",
                                                     j784s4_gpio[i].name, p);

            object_property_add_alias(obj, alias, OBJECT(&s->gpio[i]), p);
        }
    }
    for (int k = 0; k < TI_J784S4_MBOX_CLUSTERS; k++) {
        object_initialize_child(obj, "mailbox0[*]", &s->mailbox0[k],
                                TYPE_TI_MAILBOX);
        object_initialize_child(obj, "mailbox1[*]", &s->mailbox1[k],
                                TYPE_TI_MAILBOX);
    }
    for (int k = 0; k < TI_J784S4_C7X_NUM; k++) {
        object_initialize_child(obj, "c7x[*]", &s->c7x[k],
                                TYPE_TI_J784S4_C7X);
    }
    for (int i = 0; i < TI_J784S4_MCAN_NUM; i++) {
        g_autofree char *name = i < TI_J784S4_MCAN_MAIN_NUM ?
            g_strdup_printf("main-mcan%d", i) :
            g_strdup_printf("mcu-mcan%d", i - TI_J784S4_MCAN_MAIN_NUM);

        object_initialize_child(obj, name, &s->mcan[i], TYPE_TI_MCANSS);
    }
    object_initialize_child(obj, "hwspinlock", &s->hwspinlock,
                            TYPE_TI_K3_HWSPINLOCK);
    object_initialize_child(obj, "timermgr0", &s->timermgr[0],
                            TYPE_TI_K3_TIMERMGR);
    object_initialize_child(obj, "timermgr1", &s->timermgr[1],
                            TYPE_TI_K3_TIMERMGR);
    object_initialize_child(obj, "dmpac-ctset", &s->dmpac_ctset,
                            TYPE_TI_K3_CTSET2);
    for (int i = 0; i < ARRAY_SIZE(s->codec_bwlim); i++) {
        g_autofree char *name = g_strdup_printf("codec%d-%c-bwlim", i % 2,
                                                i < 2 ? 'w' : 'r');

        object_initialize_child(obj, name, &s->codec_bwlim[i],
                                TYPE_TI_K3_BWLIM);
    }
    ti_j784s4_ccdebug_init(s);
    object_initialize_child(obj, "dmpac-intd", &s->dmpac_intd,
                            TYPE_TI_K3_DMPAC_INTD);
    object_initialize_child(obj, "dmpac-dof", &s->dmpac_dof,
                            TYPE_TI_K3_DMPAC_DOF);
    object_initialize_child(obj, "dmpac-sde", &s->dmpac_sde,
                            TYPE_TI_K3_DMPAC_SDE);
    object_initialize_child(obj, "dmpac-dru", &s->dmpac_dru, TYPE_TI_K3_DRU);
    for (int i = 0; i < TI_J784S4_MCASP_NUM; i++) {
        g_autofree char *name = g_strdup_printf("mcasp%d", i);

        object_initialize_child(obj, name, &s->mcasp[i], TYPE_TI_MCASP);
    }
    object_initialize_child(obj, "mcu-pll", &s->mcu_pll, TYPE_TI_K3_PLL);
    object_initialize_child(obj, "main-pll", &s->main_pll, TYPE_TI_K3_PLL);
    object_initialize_child(obj, "wkup-pllctrl", &s->pllctrl[0],
                            TYPE_TI_K3_PLLCTRL);
    object_initialize_child(obj, "main-pllctrl", &s->pllctrl[1],
                            TYPE_TI_K3_PLLCTRL);
    object_initialize_child(obj, "wkup-psc", &s->wkup_psc, TYPE_TI_K3_PSC);
    object_initialize_child(obj, "main-psc", &s->main_psc, TYPE_TI_K3_PSC);
    object_initialize_child(obj, "main-psc1", &s->main_psc1, TYPE_TI_K3_PSC);
    object_initialize_child(obj, "clec", &s->clec, TYPE_TI_K3_CLEC);
    object_initialize_child(obj, "cc-cfg", &s->cc_cfg, TYPE_TI_K3_CC_CFG);
    object_initialize_child(obj, "ddrss", &s->ddrss, TYPE_TI_J7_DDRSS);
    object_initialize_child(obj, "main-udmap", &s->main_udmap,
                            TYPE_TI_K3_UDMAP);
    object_initialize_child(obj, "dru0", &s->dru0, TYPE_TI_K3_DRU);
    /*
     * -global ti-j784s4.unmodelled-policy=log|fault|stop,
     * .hole-policy=, .unmodelled-override=NAME=POLICY[,...],
     * .unmodelled-map=FILE; qom-get .unmodelled-counts.
     */
    object_initialize_child(obj, "unmodelled", &s->unmodelled,
                            TYPE_TI_J784S4_UNMODELLED);
    /*
     * Firewalls (hw/arm/ti-j784s4-fwl.c): -global ti-j784s4-fwl.enforce=off
     * stops the checks; qom-get .../fwl checked, blocked, held.
     */
    object_initialize_child(obj, "fwl", &s->fwl, TYPE_TI_J784S4_FWL);
    object_property_add_alias(obj, "unmodelled-policy",
                              OBJECT(&s->unmodelled), "policy");
    object_property_add_alias(obj, "hole-policy", OBJECT(&s->unmodelled),
                              "hole-policy");
    object_property_add_alias(obj, "unmodelled-override",
                              OBJECT(&s->unmodelled), "override");
    object_property_add_alias(obj, "unmodelled-map", OBJECT(&s->unmodelled),
                              "map-file");
    object_property_add_alias(obj, "unmodelled-counts",
                              OBJECT(&s->unmodelled), "counts");
    /* -global ti-j784s4.null-err=off: holes log no CBASS null error */
    object_property_add_alias(obj, "null-err", OBJECT(&s->unmodelled),
                              "null-err");
    /* The MMIO capture (docs/j784s4/soc/model-structure.md) */
    object_property_add_alias(obj, "capture-file", OBJECT(&s->unmodelled),
                              "capture-file");
    object_property_add_alias(obj, "capture-format", OBJECT(&s->unmodelled),
                              "capture-format");
    object_property_add_alias(obj, "capture-blocks", OBJECT(&s->unmodelled),
                              "capture-blocks");
    object_property_add_alias(obj, "capture-ranges", OBJECT(&s->unmodelled),
                              "capture-ranges");
    object_property_add_alias(obj, "capture-start", OBJECT(&s->unmodelled),
                              "capture-start");
    /*
     * The out-of-scope alarm (docs/j784s4/soc/model-structure.md): -machine
     * offscope-alarm=off or -global ti-j784s4.offscope-alarm=off silences
     * it; qom-get .offscope-alarms.
     */
    object_property_add_alias(obj, "offscope-alarm", OBJECT(&s->unmodelled),
                              "offscope-alarm");
    object_property_add_alias(obj, "offscope-alarms", OBJECT(&s->unmodelled),
                              "offscope-alarms");
    for (int i = 0; i < TI_J784S4_UNMOD_CBASS_NUM; i++) {
        object_initialize_child(obj, j784s4_cbass_err[i].name,
                                &s->cbass_err[i], TYPE_TI_K3_CBASS_ERR);
    }
}

/*
 * The eight R5F cores (split mode, MCU R5FSS0 core 0 among
 * them). Each is a cortex-r5f in its own cpu-cluster (ids 1-8) with
 * its own 4 GiB view: each core has a private ATCM at 0, BTCM at
 * 0x41010000 (TI's U-Boot r5_mpu.c, the R5 SPL's linker map; Linux's
 * ti,loczrama = 1), RAT and VIM at the same addresses as its sibling, and a
 * cluster's CPUs must share one view (hw/cpu/cluster.h). The view: the SoC
 * map below 4 GiB (priority 0), the RAT's regions (1), the NON_RAT_SOC
 * regions (the SoC map untranslated, j784s4_r5_nonrat[]), RAT registers and
 * VIM (2), the TCMs (3). The SoC map past the RAT is the core's bus, where
 * its CBASS QoS maps act (j784s4_r5_gate_rw()). Realized after the A72s:
 * they stay CPUs 0-7 (the GIC's CPU interfaces and PSCI's ids), the R5s
 * are CPUs 8-15.
 *
 * RAT (TRM SPRUJ52E 6.3.2.7: 16 regions, any size-aligned region of the
 * 32-bit space translated to 48 bits; PID 0x66801100, CONFIG 0x00300210):
 * a ti-rat over the whole 4 GiB, a transparent container where no region
 * is enabled. TI's R5 SPL uses region 0 to reach CC_CNTRL at 0x4d21000200
 * (errata i2437). VIM (TRM 6.3.2.6, 6.3.3) drives the core's IRQ and FIQ;
 * its inputs are wired by each source's realize (TI appendix sheet 2).
 * Bases: MCU 0x40f80000 (VIM) and 0x40f90000 (RAT), TRM Table 6-16; MAIN
 * 0x0ff80000 and 0x0ff90000,
 * Table 6-17 (R5FSS0; R5FSS1/2 have no table, the same assumed).
 *
 * MPIDR: cluster affinity group ID << 8 | core. MCU_R5FSS0 0 (Table 6-16),
 * R5FSS0 1 (Table 6-17), R5FSS1/2 2 and 3 (inferred: the TRM has no table
 * for them). TI's PDK startup takes the VIM base from MPIDR[15:8]:
 * 0x40f80000 for 0, else 0x0ff80000. The A72s have the same affinities
 * 0x000-0x003 and 0x100-0x103; they are realized first, so
 * arm_get_cpu_by_id() (PSCI, the DMSC's A72 control) still finds them; the
 * DMSC finds the R5s by CPU index.
 *
 * TCMs: 32 KiB each (split mode; Linux halves the dts's 64 KiB in split
 * mode, ti_k3_r5_remoteproc.c); core 0's RAM is 64 KiB so its lockstep can
 * map it whole later, 32 KiB are mapped now. Their RAM is always there,
 * with or without the R5 CPUs, and aliased into the system memory at the
 * core's SoC address (ATCM at the window base, BTCM at +0x10000: TI Linux
 * 11.02.18 dts reg; TRM 6.3.2.2.2: the TCMs can be accessed by an external
 * source over the TCM VBUSM slave interface), so the A72s (U-Boot rproc,
 * Linux remoteproc) write the RAM the R5 fetches from. The rest of each
 * core's 0x20000 SoC window stays an unimplemented bus window.
 */
#define J784S4_R5F_RAT_PID          0x66801100
#define J784S4_R5F_RAT_CONFIG       0x00300210

typedef struct J784S4R5Info {
    const char *name;           /* QOM and memory region prefix */
    hwaddr soc_base;            /* ATCM's SoC address; BTCM at +0x10000 */
    hwaddr vim, rat;            /* in the core's view */
    uint64_t mpidr;
    uint16_t rat_src_id;        /* RAT HEADER0 SRC_ID: TRM 5.5.30.2.1 */
} J784S4R5Info;

/* DMSC R5 table order (ti-dmsc-soc.c): processors 0x01-0x02, 0x06-0x0b. */
static const J784S4R5Info j784s4_r5_info[TI_J784S4_R5F_NUM] = {
    { "mcu-r5f0",   0x41000000, 0x40f80000, 0x40f90000, 0x000, 2 },
    { "mcu-r5f1",   0x41400000, 0x40f80000, 0x40f90000, 0x001, 3 },
    { "main-r5f0-0", 0x05c00000, 0x0ff80000, 0x0ff90000, 0x100, 4 },
    { "main-r5f0-1", 0x05d00000, 0x0ff80000, 0x0ff90000, 0x101, 5 },
    /* HW-VERIFY(r5f): the MAIN R5FSS1 and R5FSS2 cores read MPIDR affinity 0x200/0x201 and 0x300/0x301 (cluster affinity group IDs 2 and 3); TI: TRM Table 6-16 gives MCU_R5FSS0 group ID 0 and Table 6-17 R5FSS0 group ID 1; there is no table for R5FSS1 and R5FSS2 (inferred by continuing the series); check: JTAG on R5FSS1 core 0 and R5FSS2 core 0, or a small firmware loaded by Linux remoteproc that prints it: read MPIDR (MRC p15, 0, r0, c0, c0, 5): bits 15:8 = 2 and 3 mean the model is right */
    /* HW-VERIFY(r5f): the MAIN R5FSS1 and R5FSS2 cores see their own VIM at 0x0FF80000 and their own RAT at 0x0FF90000, the addresses TRM Table 6-17 gives for R5FSS0; TI: TRM SPRUJ52E Table 6-16 (MCU_R5FSS0: 0x40F80000 and 0x40F90000) and Table 6-17 (R5FSS0); there is no table for R5FSS1 and R5FSS2 (the same assumed; TI's PDK startup uses 0x0FF80000 for every cluster but the MCU's); check: JTAG (CCS) on MAIN_R5FSS1 core 0 and on MAIN_R5FSS2 core 0, each released from reset: a memory read of 0x0FF90000 that gives the RAT's PID 0x66801100 and a read of 0x0FF80000 that gives the VIM's PID without a bus error mean the model is right; TI's ipc_echo firmware taking its FreeRTOS tick interrupt on those cores shows the same for the VIM */
    { "main-r5f1-0", 0x05e00000, 0x0ff80000, 0x0ff90000, 0x200, 6 },
    { "main-r5f1-1", 0x05f00000, 0x0ff80000, 0x0ff90000, 0x201, 7 },
    { "main-r5f2-0", 0x05900000, 0x0ff80000, 0x0ff90000, 0x300, 80 },
    { "main-r5f2-1", 0x05a00000, 0x0ff80000, 0x0ff90000, 0x301, 81 },
};
#define J784S4_R5F_BTCM_SOC_OFF     0x10000

/*
 * The NON_RAT_SOC_REGIONs of the R5 views: TRM SPRUJ52E 2.4.4 Table 2-7
 * (MCU_R5FSS0) and 2.4.6-2.4.8 Tables 2-9 to 2-11 (R5FSS0-2, identical).
 * 2.5: "The "RAT_REGION" regions ... are dedicated to RAT remapping", so an
 * access in a NON_RAT range reaches that SoC address untranslated, also
 * under an enabled RAT region. Each is an alias of the SoC map in the
 * core's view above the RAT, mapped before the VIM and RAT registers,
 * which win where they meet (the VIM model's 64 KiB block covers
 * NON_RAT_SOC_REGION1 / 2 after VIC_CFG's 16 KB). Table 2-7 (and TI's PDK
 * cslr_mcu_r5fss0_baseaddress.h) gives NON_RAT_SOC_REGION0 to 0x40F87FFF,
 * over VIC_CFG and NON_RAT_SOC_REGION1: it ends at 0x40F7FFFF here.
 * HW-VERIFY(r5f): an enabled RAT region whose input range covers a NON_RAT_SOC_REGION address does not translate it, the access goes to the SoC address (MCU R5: 0x40008000-0x40FFFFFF but VIC_CFG/RAT_CFG; MAIN R5: 0x02000000-0x03FFFFFF, 0x0F000000-0x0FFFFFFF but VIC_CFG/RAT_CFG); TI: TRM 2.5 "dedicated to RAT remapping" and Tables 2-7, 2-9 to 2-11 name the ranges, silent on a region programmed over one; check: JTAG on MCU R5FSS0 core 0: RAT region 1 IN 0x40A00000 OUT 0x80003000 4 KB (0x40F90034 = 0x40A00000, 0x40F90038 = 0x80003000, 0x40F9003C = 0, 0x40F90030 = 0x8000000C), store 0x5A to 0x40A0001C (MCU_UART0 SPR) from the R5, read 0x40A0001C and 0x8000301C from the A72: the model is right if the UART's SPR reads 0x5A and DDR does not hold it
 */
static const struct {
    hwaddr base, size;
} j784s4_r5_nonrat[2][4] = {
    {   /* MCU_R5FSS0: Table 2-7 */
        { 0x40008000, 0x00f78000 }, { 0x40f84000, 0x0000c000 },
        { 0x40f91000, 0x0006f000 },
    },
    {   /* R5FSS0-2: Tables 2-9 to 2-11 */
        { 0x02000000, 0x02000000 }, { 0x0f000000, 0x00f80000 },
        { 0x0ff84000, 0x0000c000 }, { 0x0ff91000, 0x0006f000 },
    },
};

/* The TCMs' RAM and their SoC aliases, for all eight cores. */
/*
 * The DMSC's "r5-tcm-init" line @n: the R5's device went ON with
 * MEM_INIT_DIS clear; both TCMs are zeroed as the hardware's ECC
 * auto-initialisation does. Through the SoC windows, so that TCG drops
 * code translated from the old contents.
 */
static void ti_j784s4_r5_tcm_init(void *opaque, int n, int level)
{
    hwaddr base = j784s4_r5_info[n].soc_base;

    if (!level) {
        return;
    }
    TIJ784S4State *s = opaque;
    uint64_t size = memory_region_size(&s->r5_atcm_soc[n]);

    address_space_set(&address_space_memory, base, 0, size,
                      MEMTXATTRS_UNSPECIFIED);
    address_space_set(&address_space_memory, base + J784S4_R5F_BTCM_SOC_OFF,
                      0, size, MEMTXATTRS_UNSPECIFIED);
}

/*
 * The DMSC's "r5-lockstep" line @c: cluster c's mode in effect. In
 * lockstep core 0's ATCM and BTCM are 64 KiB (CPU1's TCMs stacked on
 * CPU0's, TRM SPRUJ52E 6.3.2.2: "accessible only by CPU0"), in its own
 * view and at its SoC windows (TI Linux loads a lockstep core 0 through
 * 0x41000000 and 0x41010000, 64 KiB each, k3_r5_adjust_tcm_sizes). Core
 * 1's windows stay as they are, on core 1's own RAM: on silicon "The CPU1
 * interfaces are not used" in lock mode (TRM SPRUJ52E 6.3.1), and here core
 * 1 never runs in lockstep, so nothing uses them. The CP15 TCM region
 * registers' size field follows (Arm's Cortex-R5 TRM, ARM DDI 0460D
 * Tables 4-43/4-44: b00110 32KB, b00111 64KB).
 */
#define J784S4_R5F_TCM_REGION_32K   (0x6 << 2)
/* HW-VERIFY(r5f): in lockstep with the TCMs combined, core 0's CP15 ATCM and BTCM region registers report a size of 64 KB (bits 6:2 = b00111); in split mode 32 KB (b00110); TI: TRM 6.3.2.2 says CPU1's TCMs are stacked on CPU0's in lockstep and 6.3.2.3 says each TCM is 32 KB; what the region registers' size field reads in lockstep is not stated (the encoding is Arm DDI 0460D Tables 4-43 and 4-44); check: on a part whose MCU R5FSS0 runs in lockstep, JTAG on core 0 (or code in the R5 SPL): read the BTCM and ATCM region registers (MRC p15, 0, r0, c9, c1, 0 and c9, c1, 1): bits 6:2 = 7 mean the model is right, 6 means the size field stays at 32 KB */
#define J784S4_R5F_TCM_REGION_64K   (0x7 << 2)
static void ti_j784s4_r5_tcm_region(ARMCPU *cpu, void *opaque);

/*
 * Core 0's TCM size of cluster @c: combined (64 KiB each) when the
 * cluster runs in lockstep and its EVNT_BUS DISABLE_CR
 * COMBINE_TCM_LOCKSTEP_MODE is 0 (sheet 231 l.4-6: "this bit disables the
 * CR logic to combine TCM in lockstep mode", reset 0), else 32 KiB.
 */
static void ti_j784s4_r5_tcm_size(TIJ784S4State *s, int c)
{
    bool comb = (s->r5_lockstep_on & BIT(c)) &&
                !(s->r5_tcm_combine_dis & BIT(c));
    uint64_t size = comb ? TI_J784S4_R5F_TCM0_RAM : TI_J784S4_R5F_TCM_SIZE;
    int i = 2 * c;

    memory_region_transaction_begin();
    memory_region_set_size(&s->r5_atcm_soc[i], size);
    memory_region_set_size(&s->r5_btcm_soc[i], size);
    if (i < (int)s->r5f_num) {
        memory_region_set_size(&s->r5[i].atcm, size);
        memory_region_set_size(&s->r5[i].btcm, size);
        s->r5[i].cpu.tcm_region_size[0] = comb ? J784S4_R5F_TCM_REGION_64K
                                               : J784S4_R5F_TCM_REGION_32K;
        s->r5[i].cpu.tcm_region_size[1] = s->r5[i].cpu.tcm_region_size[0];
        ti_j784s4_r5_tcm_region(&s->r5[i].cpu, &s->r5[i]);
    }
    memory_region_transaction_commit();
}

static void ti_j784s4_r5_lockstep(void *opaque, int c, int level)
{
    TIJ784S4State *s = opaque;

    s->r5_lockstep_on = (s->r5_lockstep_on & ~BIT(c)) | (level ? BIT(c) : 0);
    ti_j784s4_r5_tcm_size(s, c);
}

/* EVNT_BUS "combine-tcm-disable" @c: COMBINE_TCM_LOCKSTEP_MODE of cluster c */
static void ti_j784s4_r5_combine_dis(void *opaque, int c, int level)
{
    TIJ784S4State *s = opaque;

    /* HW-VERIFY(r5f): a write to EVNT_BUS DISABLE_CR COMBINE_TCM_LOCKSTEP_MODE takes effect at once: with 1, a lockstep core 0's TCMs are 32 KB each, with 0 they are 64 KB, also while the core runs; TI: workbook sheet 231 (R5FSSn_COMMON0 EVNT_BUS_VBUSP_MMRS DISABLE_CR): the bit turns off the CR logic that joins the TCMs in lockstep mode, reset 0; when the bit is sampled is not stated (a reading; the independent case cluster/lockstep-tcm-nocombine reads it the same way); check: on a lockstep MCU R5FSS0 with the core halted by JTAG: from the A72 `devmem2 0x41008000 w 0x12345678` and read it back (upper half of the 64 KB ATCM window at 0x41000000: memory while combined); then `devmem2 0x4072F000 w 1` and read 0x41008000 again: a bus error or a changed answer at once means the model is right; no change until the cluster is reset means the bit is sampled at reset */
    s->r5_tcm_combine_dis = (s->r5_tcm_combine_dis & ~BIT(c)) |
                            (level ? BIT(c) : 0);
    ti_j784s4_r5_tcm_size(s, c);
}

static bool ti_j784s4_realize_tcms(TIJ784S4State *s, Error **errp)
{
    Object *o = OBJECT(s);

    for (int i = 0; i < TI_J784S4_R5F_NUM; i++) {
        const J784S4R5Info *in = &j784s4_r5_info[i];
        uint64_t ram = (i % 2) ? TI_J784S4_R5F_TCM_SIZE
                               : TI_J784S4_R5F_TCM0_RAM;
        g_autofree char *an = g_strdup_printf("j784s4.%s-atcm", in->name);
        g_autofree char *bn = g_strdup_printf("j784s4.%s-btcm", in->name);
        g_autofree char *asn = g_strdup_printf("j784s4.%s-atcm-soc",
                                               in->name);
        g_autofree char *bsn = g_strdup_printf("j784s4.%s-btcm-soc",
                                               in->name);

        if (!memory_region_init_ram(&s->r5_atcm_ram[i], o, an, ram, errp) ||
            !memory_region_init_ram(&s->r5_btcm_ram[i], o, bn, ram, errp)) {
            return false;
        }
        memory_region_init_alias(&s->r5_atcm_soc[i], o, asn,
                                 &s->r5_atcm_ram[i], 0,
                                 TI_J784S4_R5F_TCM_SIZE);
        memory_region_init_alias(&s->r5_btcm_soc[i], o, bsn,
                                 &s->r5_btcm_ram[i], 0,
                                 TI_J784S4_R5F_TCM_SIZE);
        memory_region_add_subregion(get_system_memory(), in->soc_base,
                                    &s->r5_atcm_soc[i]);
        memory_region_add_subregion(get_system_memory(),
                                    in->soc_base + J784S4_R5F_BTCM_SOC_OFF,
                                    &s->r5_btcm_soc[i]);
    }
    return true;
}

/*
 * The R5's TCM region registers (CP15 c9, c1, 0 BTCM and c9, c1, 1 ATCM)
 * place its TCMs in its own view. TRM SPRUJ52E 6.3.2.3 (6.3 l.414-430):
 * ENABLE resets from CPUn_INITRAMA / CPUn_INITRAMB; a disabled TCM is
 * missing from the R5F's own view but still reachable from outside; with
 * CPUn_LOCZRAMA high ATCM starts at 0 and BTCM at 0x41010000; the ATCM
 * and BTCM region registers can move either TCM's base; the SoC windows
 * stay (only the R5F's own view changes). The bootstraps as the model runs them
 * (dmsc.md: TCM_RSTBASE, ATCM_EN, BTCM_EN): INITRAMA = INITRAMB =
 * LOCZRAMA = 1. Size 32 KB (l.418), b00110 in [6:2]; 64 KB (b00111) on a
 * lockstep core 0 (ti_j784s4_r5_lockstep()).
 */
static void ti_j784s4_r5_tcm_region(ARMCPU *cpu, void *opaque)
{
    TIJ784S4R5Core *c = opaque;
    MemoryRegion *mr[2] = { &c->btcm, &c->atcm };

    memory_region_transaction_begin();
    /*
     * Arm DDI 0460D Tables 4-43/4-44: the base must be a multiple of the
     * TCM's size, and bits [(log2(RAMSize)-1):12] do not count: held as
     * written, placed aligned.
     */
    for (int t = 0; t < 2; t++) {
        uint64_t size = memory_region_size(mr[t]);

        memory_region_set_enabled(mr[t], cpu->tcm_region[t] & 1);
        memory_region_set_address(mr[t], cpu->tcm_region[t] & 0xfffff000 &
                                         ~(uint32_t)(size - 1));
    }
    memory_region_transaction_commit();
}

/*
 * The core's VBUSP peripheral port (CP15 c15, c0, 3, the Cortex-R5's AHB
 * port: base [31:12], size [5:1] = log2(bytes) - 9, enable [0]) carries
 * its VIM and RAT registers: TRM SPRUJ52E 6.3.2.9 "the VBUSP peripheral
 * interface must be enabled in order to use RAT and VIM", their bases
 * "located within the VBUSP peripheral interface address space". With the
 * port off, or its window moved off them, the core's accesses to those
 * addresses take the main memory interface instead (the RAT's window and
 * the SoC map); the RAT's translation and the VIM's VIC port go on.
 */
/* HW-VERIFY(r5f): an R5F core's own VIM and RAT registers are reachable only while its VBUSP (AHB) peripheral port is enabled and its window (base, size) covers them; with the enable bit of CP15 c15, c0, 3 cleared, or the window moved elsewhere, a load from the VIM or RAT base goes out on the main memory interface (a hole: data abort or 0) and the VIM's VIC port and the RAT's translation keep working; TI: TRM 6.3.2.9 says the VBUSP interface "must be enabled in order to use RAT and VIM" and that both bases lie in its address space, silent on what such an access returns and on the VIC port and translation; check: on MAIN R5FSS0 core 0 (Linux remoteproc firmware, VBUSP reset 0x0F80001D): read 0x0FF80000 (VIM PID 0x60900001), clear bit 0 with MCR p15, 0, r, c15, c0, 3 and ISB, read 0x0FF80000 again: the model is right if the second read does not give 0x60900001, and a read after setting bit 0 again does */
static void ti_j784s4_r5_ppr(ARMCPU *cpu, void *opaque)
{
    TIJ784S4R5Core *c = opaque;
    uint32_t r = cpu->r5_ppr[2];
    uint64_t size = 1ULL << (extract32(r, 1, 5) + 9);
    uint64_t base = (r & 0xfffff000) & ~(size - 1);
    MemoryRegion *mr[2] = {
        sysbus_mmio_get_region(SYS_BUS_DEVICE(&c->vim), 0),
        sysbus_mmio_get_region(SYS_BUS_DEVICE(&c->rat), 0),
    };

    memory_region_transaction_begin();
    for (int k = 0; k < 2; k++) {
        uint64_t a = mr[k]->addr;

        memory_region_set_enabled(mr[k], (r & 1) && a >= base &&
                                  a + memory_region_size(mr[k]) <=
                                  base + size);
    }
    memory_region_transaction_commit();
}

/*
 * The exception vector bootstrap (TRM SPRUJ52E 6.3.2.9: the R5F always
 * sees its 32-byte exception table, boot vector included, at 0x00000000;
 * without a TCM boot it is fetched over the main memory interface, and
 * software can point those 32 bytes at any other place in the SoC map;
 * 6.3.2.11: on leaving reset the core takes its boot vector from
 * there): an alias of the 32 bytes at the core's boot vector
 * (BOOTVECT_LO/HI in SEC_MMR, TISCI SET_CONFIG; the DMSC's hook), at 0 in
 * the core's view, below the TCMs (a TCM enabled at 0 hides it) and above
 * the RAT's regions and the SoC map. Loads and stores see it as fetches
 * do (the remap is of the address, a reading).
 * HW-VERIFY(r5f): with no TCM at 0, data loads and stores at R5F addresses 0x0-0x1F reach the 32 bytes at the boot vector, as instruction fetches do, and the RAT does not translate them; TI: TRM 6.3.2.9 "these 32 bytes at address 0x00000000 to be remapped", silent on data accesses and the RAT; check: boot r5fss0_core0 with ATCM_EN and BTCM_EN clear and boot vector 0xA0000000, firmware reads the word at 0x0 and compares with the word at 0xA0000000
 */
#define J784S4_R5F_VECTORS_SIZE     0x20

static void ti_j784s4_r5_bootvec(void *opaque, int i, uint64_t bootvector)
{
    TIJ784S4State *s = opaque;

    if (i < (int)s->r5f_num && memory_region_size(&s->r5[i].bootvec)) {
        memory_region_set_alias_offset(&s->r5[i].bootvec, bootvector);
    }
}

/*
 * The R5F cores' CBASS QoS maps (TRM SPRUJ52E 3.2.1; workbook sheets 6
 * MCU_CBASS0, 21 CBASS_IPPHY_SAFE0, 226 pulsar0_mem_cbass0, 228
 * pulsar1_mem_cbass0, 229 pulsar1_periph_switch_cbass0, region _QOS):
 * per core a read (RMST) and a write (WMST) map of its main memory port,
 * and on the MAIN cores a pair (PBDG_RMSTc / PBDG_WMSTc) of its VBUSM
 * peripheral port (TRM 6.3.2.3.1 PRMST / PWMST; 6.3.2.2.3: the MAIN
 * cores' VBUSM peripheral port is 0x02000000-0x03FFFFFF). The map gives
 * the core's transactions ATYPE 29:28, VIRTID 27:16 and ORDERID 7:4. An
 * ATYPE 1 (intermediate) transaction goes through a NAVSS0 PVU (8.3.2.11,
 * 8.3.2.17: the interconnect routes atype 1 to the PVU), PVU0 for order
 * ID 10-15 and PVU1 for 0-9 (Table 5-85; these blocks have no group map,
 * so the initial order ID is the final one), with the map's VIRTID and
 * chanID class 0: translated, or faulted (a bus error to the core, an
 * abort). ATYPE 0, 2 and 3 are physical. The PVU logs the port's Route
 * ID (appendix 008-route-id) and the core's default Priv ID (appendix
 * 003: MCU 96 / 97, R5FSSk core c 212 + 2k + c).
 *
 * The model: each core's accesses past its RAT (the view's SoC alias, the
 * NON_RAT_SOC regions and the RAT's target) go to its bus, the SoC map;
 * while one of its maps gives ATYPE 1 an I/O gate covers the bus and
 * steers each access by its map (j784s4_r5_qos_changed() switches it, so
 * a core with physical maps runs at full speed). The MCU cores' PMST maps
 * (VBUSP, 0x40000000-0x40FFFFFF) have no ATYPE: those addresses stay
 * physical, as do the MAIN cores' VBUSP port (0x0F800000-0x0FFFFFFF, no
 * map). Not acted on: EPRIORITY (no arbitration in QEMU), ASEL (no PCIe
 * or ACP path), and the PVU's execute permission (a fetch through the
 * gate is checked as a read: QEMU's I/O access carries no fetch flag).
 * The TCMs, VIM and RAT registers are the core's own and never pass the
 * maps.
 *
 * HW-VERIFY(cbass-qos): PBDG_RMST0/WMST0 are the maps of core 0's VBUSM peripheral port and RMST1/WMST1 core 1's; TI: sheets 21 and 229 name them per R5FSS without a core, appendix 008-route-id lists them as RMST0, WMST0, RMST1, WMST1 at +0x000/0x400/0x800/0xC00 as the CPU0/CPU1 maps of the memory CBASS; check: on an EVM give R5FSS1's PBDG_RMST1_MAP0 (0x45DCA900) ATYPE 1 with PVU1 enabled and no TLB entry, read 0x02800014 (UART0 LSR) from R5FSS1 core 1: an abort and a fault in PVU1's EXCEPTION_LOGGING_HEADER0 (0x30F81124) mean core 1's, none from core 0 the same read
 * HW-VERIFY(cbass-qos): an R5F core's intermediate-address (ATYPE 1) transaction reaches PVU0 for ORDERID 10-15 and PVU1 for 0-9 straight from its map; TI: Table 5-85 gives each PVU an OrderID range, sheets 6, 21, 226, 228, 229 have no GRP_MAP for these masters, the path to the PVUs is silent; check: on an EVM, both PVUs enabled with no TLB entries, R5FSS1 core 0 RMST_MAP0 (0x45DA8100) ATYPE 1 ORDERID Ah: a DDR read faults in PVU0's HEADER0 (0x30F80124), with ORDERID 0 in PVU1's
 * An ATYPE 1 access reaches the PVU as it leaves the core's ISC (TRM
 * 3.2.3: the ISC sits where the initiator enters the interconnect; the
 * port's Route ID picks it, hw/misc/ti-k3-cbass-isc.c): Priv-ID, secure
 * and priv after its region for the address, the secure bit entering it
 * the one the firewalls, null-error loggers and the CLEC take
 * (ti_j784s4_who_issued_secure(): MCU R5F cores secure, MAIN ones
 * non-secure). The PVU matches it against an entry's PSECURE (8.3.2.13,
 * sheet 198 VIRT_TLB_ENTRY2 bit 21) and logs it in DATA2 bit 8.
 * HW-VERIFY(cbass-qos): the R5F's ATYPE 1 access reaches the PVU with the core's own priv bit (supervisor 1, user 0), the secure bit of ti_j784s4_who_issued_secure() (MCU R5F 1, MAIN R5F 0) and its default Priv ID, each as the port's ISC region leaves it; TI: 3.2.3 places the ISC at the initiator, 8.3.2.13 checks priv and secure, the R5FSS chapter (6.3) is silent on the secure bit a core drives; check: on an EVM, a PVU1 TLB entry with supervisor read only (PPERM SR): R5FSS1 core 0's read in SVC mode passes, in USR mode faults with code 3 and DATA2 bit 9 clear; from the MCU R5F (CCS at TI's R5 SPL prompt) MCU_CBASS0 CPU0_RMST MAP0 (0x45D10100) ATYPE 1 ORDERID 0, PVU1 enabled with one PSECURE 0 entry for the page: the read faults with code 0 and DATA2 bit 8 set; with PSECURE 1 it translates
 */
typedef struct J784S4R5Qos {
    const char *mem, *pbdg;         /* QoS blocks (instances); pbdg NULL */
    uint32_t mem_r, mem_w, pbdg_r, pbdg_w;  /* map offsets */
    uint16_t route_mem_r, route_mem_w, route_pbdg_r, route_pbdg_w;
    uint8_t priv_id;
} J784S4R5Qos;

#define J784S4_R5_PBDG_BASE     0x02000000ULL
#define J784S4_R5_PBDG_END      0x04000000ULL
/* the VBUSP port (no ATYPE): MCU 0x40000000 16 MB, MAIN 0x0F800000 8 MB */
#define J784S4_R5_VBUSP(mcu)    ((mcu) ? 0x40000000ULL : 0x0f800000ULL)
#define J784S4_R5_VBUSP_SIZE(mcu) ((mcu) ? 16 * MiB : 8 * MiB)

/* j784s4_r5_info[] order; Route IDs: appendix 008-route-id */
static const J784S4R5Qos j784s4_r5_qos[TI_J784S4_R5F_NUM] = {
    { "MCU_CBASS0", NULL, 0x100, 0x500, 0, 0, 4077, 4076, 0, 0, 96 },
    { "MCU_CBASS0", NULL, 0x1100, 0x1500, 0, 0, 4073, 4072, 0, 0, 97 },
    { "pulsar0_mem_cbass0", "CBASS_IPPHY_SAFE0", 0x100, 0x500, 0x100, 0x500,
      2688, 2689, 522, 523, 212 },
    { "pulsar0_mem_cbass0", "CBASS_IPPHY_SAFE0", 0x900, 0xd00, 0x900, 0xd00,
      2690, 2691, 530, 531, 213 },
    { "pulsar1_mem_cbass0", "pulsar1_periph_switch_cbass0", 0x100, 0x500,
      0x100, 0x500, 2692, 2693, 538, 539, 214 },
    { "pulsar1_mem_cbass0", "pulsar1_periph_switch_cbass0", 0x900, 0xd00,
      0x900, 0xd00, 2694, 2695, 546, 547, 215 },
    { "pulsar1_mem_cbass0", "pulsar1_periph_switch_cbass0", 0x1100, 0x1500,
      0x1100, 0x1500, 2696, 2697, 554, 555, 216 },
    { "pulsar1_mem_cbass0", "pulsar1_periph_switch_cbass0", 0x1900, 0x1d00,
      0x1900, 0x1d00, 2698, 2699, 556, 557, 217 },
};

#define J784S4_QOS_ATYPE(m)     extract32(m, 28, 2)

static MemTxResult j784s4_r5_gate_rw(TIJ784S4R5Core *c, hwaddr addr,
                                     void *buf, unsigned len,
                                     MemTxAttrs attrs, bool write)
{
    TIJ784S4State *s = c->soc;
    const J784S4R5Qos *q = &j784s4_r5_qos[c->index];
    bool pbdg = q->pbdg && addr >= J784S4_R5_PBDG_BASE &&
                addr < J784S4_R5_PBDG_END;
    TIK3CbassQos *blk = pbdg ? c->qos_pbdg : c->qos_mem;
    uint32_t map = 0;
    unsigned oid;
    bool mcu = !q->pbdg;
    TIK3PvuTxn t;
    TIJ784S4Who w;
    TIK3CbassIscAttrs ia;
    uint16_t route;

    if (blk && (addr < J784S4_R5_VBUSP(mcu) ||
                addr - J784S4_R5_VBUSP(mcu) >= J784S4_R5_VBUSP_SIZE(mcu))) {
        map = ti_k3_cbass_qos_reg(blk, pbdg ? (write ? q->pbdg_w : q->pbdg_r)
                                             : (write ? q->mem_w : q->mem_r));
    }
    if (J784S4_QOS_ATYPE(map) != 1 || !s->pvu[0] || !s->pvu[1]) {
        return address_space_rw(&address_space_memory, addr, attrs, buf, len,
                                write);
    }
    oid = extract32(map, 4, 4);
    route = pbdg ? (write ? q->route_pbdg_w : q->route_pbdg_r)
                 : (write ? q->route_mem_w : q->route_mem_r);
    ti_j784s4_who(attrs, write, &w);
    ia = (TIK3CbassIscAttrs) {
        .privid = q->priv_id,
        .secure = ti_j784s4_who_issued_secure(&w, attrs),
        .priv = !attrs.user,
    };
    ti_k3_cbass_isc_apply(ti_j784s4_unmodelled_isc(), route, addr, &ia);
    t = (TIK3PvuTxn) {
        .addr = addr,
        .len = len,
        .virtid = extract32(map, 16, 12),
        .chan_class = 0,
        .atype = 1,
        .write = write,
        .priv = ia.priv,
        .secure = ia.secure,
        .priv_id = ia.privid,
        .route_id = route,
    };
    return ti_k3_pvu_dma_rw(TI_K3_PVU(s->pvu[oid >= 10 ? 0 : 1]), &t, buf,
                            attrs);
}

static MemTxResult j784s4_r5_gate_read(void *opaque, hwaddr addr,
                                       uint64_t *data, unsigned size,
                                       MemTxAttrs attrs)
{
    uint8_t buf[8] = { 0 };
    MemTxResult r = j784s4_r5_gate_rw(opaque, addr, buf, size, attrs, false);

    *data = ldn_le_p(buf, size);
    return r;
}

static MemTxResult j784s4_r5_gate_write(void *opaque, hwaddr addr,
                                        uint64_t data, unsigned size,
                                        MemTxAttrs attrs)
{
    uint8_t buf[8];

    stn_le_p(buf, size, data);
    return j784s4_r5_gate_rw(opaque, addr, buf, size, attrs, true);
}

static const MemoryRegionOps j784s4_r5_gate_ops = {
    .read_with_attrs = j784s4_r5_gate_read,
    .write_with_attrs = j784s4_r5_gate_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .valid.unaligned = true,
    .impl.min_access_size = 1,
    .impl.max_access_size = 8,
    .impl.unaligned = true,
};

static bool j784s4_r5_map_virtual(TIK3CbassQos *blk, uint32_t r, uint32_t w)
{
    return blk && (J784S4_QOS_ATYPE(ti_k3_cbass_qos_reg(blk, r)) == 1 ||
                   J784S4_QOS_ATYPE(ti_k3_cbass_qos_reg(blk, w)) == 1);
}

/* A QoS block changed: each core's gate on while one of its maps is ATYPE 1 */
static void j784s4_r5_qos_changed(void *opaque)
{
    TIJ784S4State *s = opaque;

    for (int i = 0; i < (int)s->r5f_num; i++) {
        TIJ784S4R5Core *c = &s->r5[i];
        const J784S4R5Qos *q = &j784s4_r5_qos[i];
        bool on = j784s4_r5_map_virtual(c->qos_mem, q->mem_r, q->mem_w) ||
                  j784s4_r5_map_virtual(c->qos_pbdg, q->pbdg_r, q->pbdg_w);

        if (on != c->gated) {
            c->gated = on;
            memory_region_set_enabled(&c->gate, on);
        }
    }
}

/* QoS block @inst of the SoC: the cores whose maps it holds, its hook */
static void j784s4_r5_qos_connect(TIJ784S4State *s, TIK3CbassQos *qos,
                                  const char *inst)
{
    for (int k = 0; k < (int)s->r5f_num; k++) {
        const J784S4R5Qos *q = &j784s4_r5_qos[k];

        if (!strcmp(inst, q->mem)) {
            s->r5[k].qos_mem = qos;
        }
        if (q->pbdg && !strcmp(inst, q->pbdg)) {
            s->r5[k].qos_pbdg = qos;
        }
    }
    qos->changed = j784s4_r5_qos_changed;
    qos->changed_opaque = s;
}

static bool ti_j784s4_realize_r5f(TIJ784S4State *s, int i, Error **errp)
{
    const J784S4R5Info *in = &j784s4_r5_info[i];
    TIJ784S4R5Core *c = &s->r5[i];
    Object *o = OBJECT(s);
    g_autofree char *cl = g_strdup_printf("%s-cluster", in->name);
    g_autofree char *vn = g_strdup_printf("j784s4.%s-view", in->name);
    g_autofree char *sn = g_strdup_printf("j784s4.%s-sys", in->name);
    g_autofree char *rv = g_strdup_printf("j784s4.%s-rat-view", in->name);
    g_autofree char *an = g_strdup_printf("j784s4.%s-atcm-view", in->name);
    g_autofree char *bn = g_strdup_printf("j784s4.%s-btcm-view", in->name);
    g_autofree char *rn = g_strdup_printf("%s-rat", in->name);
    g_autofree char *vimn = g_strdup_printf("%s-vim", in->name);

    /* MCU core 0 keeps its original names: "mcu-r5fss0", "core0". */
    object_initialize_child(o, i ? cl : "mcu-r5fss0", &c->cluster,
                            TYPE_CPU_CLUSTER);
    qdev_prop_set_uint32(DEVICE(&c->cluster), "cluster-id", 1 + i);
    object_initialize_child(OBJECT(&c->cluster), "core0", &c->cpu,
                            ARM_CPU_TYPE_NAME("cortex-r5f"));
    /*
     * TRM 13.5.1: each R5F core has eight hardware breakpoints and six
     * watchpoints. QEMU's cortex-r5 leaves DBGDIDR 0 (one of each, the
     * register absent); give it the counts: WRPs 5 (31:28), BRPs 7
     * (27:24), Version 3 (v7 Debug, 19:16), so DBGBVR/DBGBCR0-7 and
     * DBGWVR/DBGWCR0-5 exist and match.
     */
    /* HW-VERIFY(debug): R5F DBGDIDR reads 0x57030000 apart from variant/revision; TI: TRM 13.5.1 gives eight breakpoints and six watchpoints only (not the context-matching count, the debug version or the PCSR/security bits); check: on a board, MRC p14, 0, r0, c0, c0, 0 on an R5F core: WRPs (31:28) 5 and BRPs (27:24) 7 confirm the counts; CONTEXT (23:20), Version (19:16) and bits 15:12 give the rest */
    c->cpu.isar.dbgdidr = 0x57030000;
    memory_region_init(&c->view, o, vn, 4 * GiB);
    {
        g_autofree char *busn = g_strdup_printf("j784s4.%s-bus", in->name);
        g_autofree char *bsn = g_strdup_printf("j784s4.%s-bus-soc",
                                               in->name);
        g_autofree char *gn = g_strdup_printf("j784s4.%s-qos-gate",
                                              in->name);

        /* past the RAT: the SoC map, the QoS gate over it (off) */
        c->soc = s;
        c->index = i;
        memory_region_init(&c->bus, o, busn, UINT64_MAX);
        memory_region_init_alias(&c->bussys, o, bsn, get_system_memory(), 0,
                                 UINT64_MAX);
        memory_region_add_subregion_overlap(&c->bus, 0, &c->bussys, 0);
        memory_region_init_io(&c->gate, o, &j784s4_r5_gate_ops, c, gn,
                              UINT64_MAX);
        /* its accesses reach the SoC's own regions: not a re-entry */
        c->gate.disable_reentrancy_guard = true;
        memory_region_set_enabled(&c->gate, false);
        memory_region_add_subregion_overlap(&c->bus, 0, &c->gate, 1);
    }
    memory_region_init_alias(&c->sysmem, o, sn, &c->bus, 0, 4 * GiB);
    memory_region_add_subregion_overlap(&c->view, 0, &c->sysmem, 0);
    memory_region_init_alias(&c->atcm, o, an, &s->r5_atcm_ram[i], 0,
                             TI_J784S4_R5F_TCM_SIZE);
    memory_region_init_alias(&c->btcm, o, bn, &s->r5_btcm_ram[i], 0,
                             TI_J784S4_R5F_TCM_SIZE);
    memory_region_add_subregion_overlap(&c->view, TI_J784S4_R5F_ATCM_BASE,
                                        &c->atcm, 3);
    memory_region_add_subregion_overlap(&c->view, TI_J784S4_R5F_BTCM_BASE,
                                        &c->btcm, 3);
    {
        g_autofree char *bvn = g_strdup_printf("j784s4.%s-bootvec", in->name);

        memory_region_init_alias(&c->bootvec, o, bvn, get_system_memory(),
                                 i < 2 ? 0x41800000 : 0x200,
                                 J784S4_R5F_VECTORS_SIZE);
        memory_region_add_subregion_overlap(&c->view, 0, &c->bootvec, 2);
    }
    memory_region_init(&c->ratview, o, rv, 4 * GiB);
    /* HW-VERIFY(r5f): accesses to an R5F's own TCM addresses are served by the core and never pass through its RAT, even when an enabled RAT region covers them; TI: not established in this pass (docs/j784s4/blocks/rat-pvu/model.md: inferred from the TRM calling the TCMs private to the core); check: MCU R5FSS0 core 0 with the ATCM at 0: program a RAT region over 0x0-0xfff onto a DDR target (0x40f90024 = 0, 0x40f90028/0x40f9002c = the target, 0x40f90020 = 0x8000000c), store a word at 0x100, read the DDR target + 0x100 from the A72: the model is right if DDR is unchanged and the word reads back from the TCM */
    memory_region_add_subregion_overlap(&c->view, 0, &c->ratview, 1);
    for (int k = 0; k < ARRAY_SIZE(c->nonrat); k++) {
        hwaddr nb = j784s4_r5_nonrat[i >= 2][k].base;
        uint64_t ns = j784s4_r5_nonrat[i >= 2][k].size;
        g_autofree char *nn = g_strdup_printf("j784s4.%s-non-rat%d",
                                              in->name, k);

        if (!ns) {
            continue;
        }
        memory_region_init_alias(&c->nonrat[k], o, nn, &c->bus, nb, ns);
        memory_region_add_subregion_overlap(&c->view, nb, &c->nonrat[k], 2);
    }
    object_initialize_child(o, rn, &c->rat, TYPE_TI_RAT);
    qdev_prop_set_uint64(DEVICE(&c->rat), "window-base", 0);
    qdev_prop_set_uint64(DEVICE(&c->rat), "window-size", 4 * GiB);
    qdev_prop_set_uint32(DEVICE(&c->rat), "pid", J784S4_R5F_RAT_PID);
    qdev_prop_set_uint32(DEVICE(&c->rat), "config", J784S4_R5F_RAT_CONFIG);
    /*
     * HEADER0 SRC_ID: the "RAT accesses ID" bootstrap, one per core, TRM
     * SPRUJ52E 5.5.30.2.1 (the RAT Source ID table, p.457: MCU 2, 3;
     * R5FSS0 4, 5; R5FSS1 6, 7; R5FSS2 80, 81). Regions from 1 byte,
     * crossings logged.
     */
    qdev_prop_set_uint32(DEVICE(&c->rat), "src-id", in->rat_src_id);
    qdev_prop_set_bit(DEVICE(&c->rat), "small-regions", true);
    if (!object_property_set_link(OBJECT(&c->rat), "window-root",
                                  OBJECT(&c->ratview), errp) ||
        !object_property_set_link(OBJECT(&c->rat), "target-root",
                                  OBJECT(&c->bus), errp) ||
        !sysbus_realize(SYS_BUS_DEVICE(&c->rat), errp)) {
        return false;
    }
    memory_region_add_subregion_overlap(&c->view, in->rat,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(&c->rat), 0), 2);
    object_initialize_child(o, vimn, &c->vim, TYPE_TI_K3_VIM);
    /* The core's VIC port (TI's PDK FreeRTOS sets SCTLR.VE). */
    if (!object_property_set_link(OBJECT(&c->vim), "cpu", OBJECT(&c->cpu),
                                  errp) ||
        !sysbus_realize(SYS_BUS_DEVICE(&c->vim), errp)) {
        return false;
    }
    memory_region_add_subregion_overlap(&c->view, in->vim,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(&c->vim), 0), 2);
    if (!object_property_set_int(OBJECT(&c->cpu), "mp-affinity", in->mpidr,
                                 errp)) {
        return false;
    }
    /* Off until TISCI releases it, unless MCU core 0 boots itself. */
    qdev_prop_set_bit(DEVICE(&c->cpu), "start-powered-off",
                      !(i == 0 && s->mcu_r5f));
    qdev_prop_set_bit(DEVICE(&c->cpu), "tcm-region-regs", true);
    /*
     * The bootstraps until the DMSC starts the core with its SET_CONFIG
     * flags (ti_dmsc_r5_update()): all three high, as the ROM leaves the
     * self-booting MCU core 0 (TCMs on, ATCM at 0). TRM 6.3 l.426-427:
     * the other base is 20'h41010.
     */
    /* HW-VERIFY(boot): the ROM starts MCU R5FSS0 core 0 with both TCMs enabled, ATCM at 0 and BTCM at 0x41010000 (INITRAMA = INITRAMB = LOCZRAMA = 1), and the model gives every R5F core these bootstraps until TISCI SET_CONFIG changes them; TI: TRM 6.3.2.3 explains the CPUn_INITRAMA, CPUn_INITRAMB and CPUn_LOCZRAMA bootstraps; Table 6-16 and workbook sheet 238 (CLSTR0_CORE0_CFG reset 880h) give the reset defaults ATCM_EN 0, BTCM_EN 1, TCM_RSTBASE 1; what the ROM (not public) sets before the SPL runs is not stated; check: JTAG on MCU R5 core 0 halted at the R5 SPL's entry 0x41C00000 after power-on: read the CP15 BTCM and ATCM region registers (MRC p15, 0, r0, c9, c1, 0 and ..., c9, c1, 1): ATCM 0x00000019 (base 0, 32 KB, enabled) and BTCM 0x41010019 mean the model is right; or from U-Boot TISCI_MSG_PROC_GET_STATUS (0xC400) for processor 0x01: config flags ATCM_EN (bit 13), BTCM_EN (bit 12), TCM_RSTBASE (bit 11) all set */
    qdev_prop_set_bit(DEVICE(&c->cpu), "tcm-initrama", true);
    qdev_prop_set_bit(DEVICE(&c->cpu), "tcm-initramb", true);
    qdev_prop_set_bit(DEVICE(&c->cpu), "tcm-loczrama", true);
    qdev_prop_set_uint32(DEVICE(&c->cpu), "tcm-init-base",
                         TI_J784S4_R5F_BTCM_BASE);
    /*
     * Peripheral port pins (TRM SPRUJ52E Tables 6-16, 6-17; 5.5.29.1,
     * 5.5.29.4): MCU R5FSS0 has no VBUSM port (normal and virtual 0) and
     * its VBUSP port at 0x40000000, 16 MB, on; the MAIN cores' VBUSM
     * normal port at 0x02000000, 32 MB, on, the virtual port over the same
     * range and off; VBUSP at 0x0F800000, 8 MB, on. Size log2(bytes) - 9.
     */
    qdev_prop_set_uint32(DEVICE(&c->cpu), "ppx-normal",
                         i < 2 ? 0 : 0x02000000 | (16 << 1) | 1);
    qdev_prop_set_uint32(DEVICE(&c->cpu), "ppx-virtual",
                         i < 2 ? 0 : 0x02000000 | (16 << 1));
    qdev_prop_set_uint32(DEVICE(&c->cpu), "ppx-ahb",
                         i < 2 ? 0x40000000 | (15 << 1) | 1
                               : 0x0f800000 | (14 << 1) | 1);
    c->cpu.tcm_region_size[0] = J784S4_R5F_TCM_REGION_32K;
    c->cpu.tcm_region_size[1] = J784S4_R5F_TCM_REGION_32K;
    c->cpu.tcm_region_hook = ti_j784s4_r5_tcm_region;
    c->cpu.tcm_region_hook_opaque = c;
    c->cpu.r5_ppr_hook = ti_j784s4_r5_ppr;
    c->cpu.r5_ppr_hook_opaque = c;
    if (!object_property_set_link(OBJECT(&c->cpu), "memory",
                                  OBJECT(&c->view), errp) ||
        !qdev_realize(DEVICE(&c->cpu), NULL, errp)) {
        return false;
    }
    sysbus_connect_irq(SYS_BUS_DEVICE(&c->vim), 0,
                       qdev_get_gpio_in(DEVICE(&c->cpu), ARM_CPU_IRQ));
    sysbus_connect_irq(SYS_BUS_DEVICE(&c->vim), 1,
                       qdev_get_gpio_in(DEVICE(&c->cpu), ARM_CPU_FIQ));
    return qdev_realize(DEVICE(&c->cluster), NULL, errp);
}

static bool ti_j784s4_realize_cpus(TIJ784S4State *s, Error **errp)
{
    for (int i = 0; i < s->a72_num; i++) {
        Object *cpuobj = OBJECT(&s->a72[i]);
        uint64_t mpidr = ((i / TI_J784S4_A72_PER_CLUSTER) << ARM_AFF1_SHIFT) |
                         (i % TI_J784S4_A72_PER_CLUSTER);

        if (!object_property_set_int(cpuobj, "mp-affinity", mpidr, errp)) {
            return false;
        }
        /* CPUs 1-7 wait for PSCI CPU_ON; all of them for the R5's boot. */
        qdev_prop_set_bit(DEVICE(cpuobj), "start-powered-off",
                          i > 0 || s->mcu_r5f);
        qdev_prop_set_bit(DEVICE(cpuobj), "has_el3", s->a72_has_el3);
        qdev_prop_set_bit(DEVICE(cpuobj), "has_el2", true);
        /* 0 unless the board boots firmware (TF-A's entry, EL3). */
        if (!object_property_set_uint(cpuobj, "rvbar", s->a72_rvbar, errp)) {
            return false;
        }
        /*
         * TRM SPRUJ52E 6.2.2.2 Table 6-3 note: the A72 cores are revision
         * r1p0, so MIDR_EL1 reads 411FD080h (Arm 41h, variant 1, part D08h,
         * revision 0); QEMU's cortex-a72 is r0p3 (410FD083h).
         */
        if (!object_property_set_uint(cpuobj, "midr", J784S4_A72_MIDR,
                                      errp)) {
            return false;
        }
        /* The GTC runs at 200 MHz; QEMU's A72 default is 62.5 MHz. */
        if (!object_property_set_int(cpuobj, "cntfrq", J784S4_CNTFRQ, errp)) {
            return false;
        }
        /*
         * The cache geometry in CCSIDR_EL1 (CSSELR_EL1 0: L1 data, 2: L2).
         * TRM SPRUJ52E 6.2.1.2: 32 KB L1 data per core, 2 MB shared L2 per
         * cluster; TI's k3-j784s4-evm.dtb cpu nodes: d-cache-line-size 40h,
         * d-cache-sets 100h (so 2 ways). QEMU's cortex-a72 gives the L1
         * data cache 4 ways of 128 sets and the L2 1 MB. The L1
         * instruction cache (48 KB, 3 ways of 256 sets) is already TI's.
         * HW-VERIFY(a72): CCSIDR_EL1 with CSSELR_EL1 = 2 reads 70FFE07Ah (2048 sets of 16 ways of 64 bytes, QEMU's ways and line); TI: TRM 6.2.1.2 gives 2 MB only; TI's k3-j784s4-evm.dtb l2-cache0/1 give cache-size 200000h, cache-line-size 40h and cache-sets 400h (1024 sets, which with 2 MB and 64-byte lines means 32 ways); the L2's ways are silent elsewhere; check: CCS on the EVM, A72 core 0 halted in U-Boot: write CSSELR_EL1 = 2 in the register view, read CCSIDR_EL1: 70FFE07Ah means the model is right, 707FE0FAh (1024 sets of 32 ways) the DT's sets
         */
        SET_IDREG_DEMUX(&s->a72[i].isar, CCSIDR_EL1, 0,
                        make_ccsidr(CCSIDR_FORMAT_LEGACY, 2, 64, 32 * KiB, 7));
        SET_IDREG_DEMUX(&s->a72[i].isar, CCSIDR_EL1, 2,
                        make_ccsidr(CCSIDR_FORMAT_LEGACY, 16, 64, 2 * MiB, 7));
        if (!qdev_realize(DEVICE(cpuobj), NULL, errp)) {
            return false;
        }
    }
    if (!ti_j784s4_realize_tcms(s, errp)) {
        return false;
    }
    for (int i = 0; i < s->r5f_num; i++) {
        if (!ti_j784s4_realize_r5f(s, i, errp)) {
            return false;
        }
    }
    return true;
}

/*
 * COMPUTE_CLUSTERHP0_GIC_MESSAGE_BASED_SPIS, 0x01810000, 64 KB (TRM
 * SPRUJ52E Table 2-1; register workbook sheet
 * 124 l.8541-8552): GICD_SETSPI_NSR
 * 0x40, GICD_CLRSPI_NSR 0x48, GICD_SETSPI_SR 0x50, GICD_CLRSPI_SR 0x58,
 * write-only, INTID 9:0; the GIC-500's second page of the same registers,
 * so writes go to the distributor's (arm_gicv3_dist.c,
 * gicd_write_msg_spi()). The rest of the page is reserved: RAZ/WI, logged.
 */
static uint64_t j784s4_gic_mbspi_read(void *opaque, hwaddr addr,
                                      unsigned size)
{
    qemu_log_mask(LOG_GUEST_ERROR, "j784s4: GIC message-based SPI frame: "
                  "read of 0x%" HWADDR_PRIx " (write-only or reserved)\n",
                  addr);
    return 0;
}

static MemTxResult j784s4_gic_mbspi_write(void *opaque, hwaddr addr,
                                          uint64_t val, unsigned size,
                                          MemTxAttrs attrs)
{
    TIJ784S4State *s = opaque;

    if (addr != 0x40 && addr != 0x48 && addr != 0x50 && addr != 0x58) {
        qemu_log_mask(LOG_GUEST_ERROR, "j784s4: GIC message-based SPI "
                      "frame: write of 0x%" HWADDR_PRIx " (reserved)\n",
                      addr);
        return MEMTX_OK;
    }
    return memory_region_dispatch_write(&s->gic.iomem_dist, addr, val,
                                        size_memop(size), attrs);
}

static const MemoryRegionOps j784s4_gic_mbspi_ops = {
    .read = j784s4_gic_mbspi_read,
    .write_with_attrs = j784s4_gic_mbspi_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 2,
    .valid.max_access_size = 4,
    .impl.min_access_size = 2,
    .impl.max_access_size = 4,
};

/*
 * COMPUTE_CLUSTERHP0_GIC_TRANSLATER, 0x01000000, 4 MB (TRM Table 2-1,
 * 03-2-memory-maps.md l.111; sheet 124 l.2-3 lists one 32-bit
 * GITS_TRANSLATER at +40h, R/W, reset 0). How software uses it: TI's dtb
 * gives the ITS socionext,synquacer-pre-its = <0x1000000 0x400000>, and
 * Linux (irq-gic-v3-its.c its_irq_get_msi_base_pre_its(), applied for
 * GITS_IIDR 0x0001143b, which the model reports) writes device D's MSIs
 * to 0x01000000 + 4 * D: the window turns the address into the DeviceID
 * of a GITS_TRANSLATER write. Modelled so: a 32-bit write at offset o is
 * a GITS_TRANSLATER write of the value with DeviceID o >> 2 (sheet's
 * +40h: DeviceID 16, my reading). DeviceIDs above 0xffff (offsets from
 * 40000h on; TI's GITS_TYPER says 21 DeviceID bits) do not fit
 * MemTxAttrs.requester_id's 16 bits: the window hands them to the ITS
 * directly (gicv3_its_gic500_translate). Reads give 0.
 */
static uint64_t j784s4_gic_translater_read(void *opaque, hwaddr addr,
                                           unsigned size)
{
    return 0;
}

static MemTxResult j784s4_gic_translater_write(void *opaque, hwaddr addr,
                                               uint64_t val, unsigned size,
                                               MemTxAttrs attrs)
{
    TIJ784S4State *s = opaque;
    /* HW-VERIFY(gic): a 32-bit write at offset o of the 4 MB GIC_TRANSLATER window at 0x01000000 is a GITS_TRANSLATER write of the value with DeviceID o >> 2; TI: silent on the encoding (TRM Table 2-1 lists the 4 MB COMPUTE_CLUSTERHP0_GIC_TRANSLATER window, sheet 124 one GITS_TRANSLATER register at +40h; the address-to-DeviceID rule is from TI's dtb property socionext,synquacer-pre-its = <0x1000000 0x400000> and Linux its_irq_get_msi_base_pre_its(), which writes device D's MSIs to 0x01000000 + 4 * D); check: on an EVM with a PCIe card using MSI under Linux: read the card's MSI address from its capability (`lspci -vv`, Address field) and check it is 0x01000000 + 4 * its DeviceID (requester ID); or with the ITS programmed for DeviceID D and EventID E, `devmem2 $((0x01000000 + 4*D)) w E` must raise that LPI (count in /proc/interrupts goes up by one) */
    uint32_t devid = addr >> 2;

    if (devid > 0xffff) {
        gicv3_its_gic500_translate(&s->its, devid, val);
        return MEMTX_OK;
    }
    attrs.requester_id = devid;
    return memory_region_dispatch_write(&s->its.iomem_its_translation, 0x40,
                                        val, MO_32, attrs);
}

static const MemoryRegionOps j784s4_gic_translater_ops = {
    .read = j784s4_gic_translater_read,
    .write_with_attrs = j784s4_gic_translater_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

/*
 * The GIC's AXI4 master (TRM SPRUJ52E 9.2.1.2.3, 9.2.1.2.6): the ITS and
 * the redistributors read and write the ITS command queue and their tables
 * through the AXI2VBUSM bridge into the SoC. QEMU's GIC does so through
 * its "sysmem" link; the SoC links it to s->gic_axim, which passes each
 * access on to the system memory as it comes (same attributes) and, when
 * the SoC answers with an error (a hole of the map: decode error; a block
 * whose policy faults), pulses GIC_AXIM_ERR (Table 9-1: on "an error on a
 * bus transaction, such as a decode or protection error", "a pulse-high
 * interrupt") to ESM0's pulse input 660 (appendix sheet 2,
 * COMPUTE_CLUSTER0_GIC500SS_GIC_AXIM_ERR_OUT_0 to ESM0_ESM_PLS_EVENT0-2
 * _IN_660), and the CLEC's GIC500SS_VBUSM_TO_GASKET source (Table 9-2,
 * ESM_EVENTS_OUT_LEVEL_61: ESM0 level input 88). The error goes back to
 * the GIC as before, and QEMU's ITS and redistributors treat it as they
 * did (a command read through address_space_map() sees zeros). The GIC's
 * own reaction ("might lose interrupts and must be reset") is not
 * modelled. GIC_ECC_FATAL (ESM0 661) has no source: no ITS cache RAM.
 */
static void j784s4_gic_axim_err(TIJ784S4State *s, hwaddr addr, bool write,
                                MemTxResult r)
{
    qemu_log_mask(LOG_GUEST_ERROR, "j784s4: GIC master %s at 0x%" HWADDR_PRIx
                  ": %s, GIC_AXIM_ERR\n", write ? "write" : "read", addr,
                  r == MEMTX_DECODE_ERROR ? "decode error" : "bus error");
    for (int i = 0; i < ARRAY_SIZE(s->gic_axim_err); i++) {
        qemu_irq_pulse(s->gic_axim_err[i]);
    }
}

static MemTxResult j784s4_gic_axim_read(void *opaque, hwaddr addr,
                                        uint64_t *data, unsigned size,
                                        MemTxAttrs attrs)
{
    TIJ784S4State *s = opaque;
    uint8_t buf[8];
    MemTxResult r = address_space_read(&address_space_memory, addr, attrs,
                                       buf, size);

    if (r != MEMTX_OK) {
        j784s4_gic_axim_err(s, addr, false, r);
        *data = 0;
        return r;
    }
    *data = ldn_le_p(buf, size);
    return MEMTX_OK;
}

static MemTxResult j784s4_gic_axim_write(void *opaque, hwaddr addr,
                                         uint64_t data, unsigned size,
                                         MemTxAttrs attrs)
{
    TIJ784S4State *s = opaque;
    uint8_t buf[8];
    MemTxResult r;

    stn_le_p(buf, size, data);
    r = address_space_write(&address_space_memory, addr, attrs, buf, size);
    if (r != MEMTX_OK) {
        j784s4_gic_axim_err(s, addr, true, r);
    }
    return r;
}

static const MemoryRegionOps j784s4_gic_axim_ops = {
    .read_with_attrs = j784s4_gic_axim_read,
    .write_with_attrs = j784s4_gic_axim_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8,
               .unaligned = true },
    .impl = { .min_access_size = 1, .max_access_size = 8,
              .unaligned = true },
};

static bool ti_j784s4_realize_gic(TIJ784S4State *s, Error **errp)
{
    DeviceState *gicdev = DEVICE(&s->gic);
    SysBusDevice *gicsbd = SYS_BUS_DEVICE(&s->gic);
    const int ncpu = s->a72_num;
    QList *redist_region_count;

    qdev_prop_set_uint32(gicdev, "revision", 3);
    qdev_prop_set_uint32(gicdev, "num-cpu", ncpu);
    qdev_prop_set_uint32(gicdev, "num-irq",
                         TI_J784S4_GIC_NUM_SPI + GIC_INTERNAL);
    /*
     * The GIC's security extensions follow EL3, as hw/arm/virt.c does with
     * secure=off: without EL3 (a72-has-el3 off, bare-kernel=on) the A72s
     * run Non-secure only, and a GIC with two security states would keep
     * every interrupt in Group 0, out of their reach. QEMU's boot.c makes
     * them Group 1 only on its Linux path, never for an ELF.
     */
    qdev_prop_set_bit(gicdev, "has-security-extensions", s->a72_has_el3);
    redist_region_count = qlist_new();
    qlist_append_int(redist_region_count, ncpu);
    qdev_prop_set_array(gicdev, "redist-region-count", redist_region_count);
    /*
     * LPIs and the ITS, as hw/arm/virt.c does it for TCG: the
     * redistributors read their LPI tables, the ITS its command queue and
     * tables, from the system memory (TRM 9.2.1.2.3: the GIC's AXI4 master
     * reaches main memory).
     */
    qdev_prop_set_bit(gicdev, "has-lpi", true);
    /*
     * The GIC-500 r1p1's identity (register workbook sheet 124,
     * COMPUTE_CLUSTER0_GIC500SS: GICD_IIDR l.26, GITS_IIDR
     * l.8559 0001143Bh; GICD_TYPER l.14 007B04FEh) and its IMPDEF
     * registers (l.8452-8640).
     */
    /* HW-VERIFY(gic): GICD_IIDR, every GICR_IIDR and GITS_IIDR read 0001143Bh (GIC-500 r1p1); TI: register workbook sheet 124 gives 0001143Bh; the register tables of Arm DDI 0516E give 0001043Bh while its Table 3-4 text says Revision 1 for rXp1: the documents disagree, TI's value is used (Linux applies its pre-ITS quirk only for GITS_IIDR 0x0001143b); check: from Linux `devmem2 0x01800008 w` (GICD_IIDR), `devmem2 0x01900004 w` (GICR0_IIDR) and `devmem2 0x01820004 w` (GITS_IIDR): 0x0001143B each means the model is right */
    qdev_prop_set_uint32(gicdev, "iidr", 0x0001143b);
    qdev_prop_set_bit(gicdev, "gic500-impdef", true);
    /*
     * 32 priority levels, five bits per interrupt (TRM SPRUJ52E 9.2.1.1.1;
     * Arm DDI 0516E 1.3 Features): IPRIORITYR bits [2:0] RAZ/WI.
     */
    qdev_prop_set_uint32(gicdev, "num-priority-bits", 5);
    /*
     * The master's accesses pass through gic_axim (j784s4_gic_axim_ops).
     * Its owner is the SoC, whose own MMIO (the translater window) drives
     * the ITS into table reads: no re-entrancy guard on it.
     */
    memory_region_init_io(&s->gic_axim, OBJECT(s), &j784s4_gic_axim_ops, s,
                          "gic-axi-master", UINT64_MAX);
    s->gic_axim.disable_reentrancy_guard = true;
    if (!object_property_set_link(OBJECT(gicdev), "sysmem",
                                  OBJECT(&s->gic_axim), errp) ||
        !sysbus_realize(gicsbd, errp)) {
        return false;
    }
    sysbus_mmio_map(gicsbd, 0, J784S4_GICD_BASE);
    sysbus_mmio_map(gicsbd, 1, J784S4_GICR_BASE);
    /*
     * QEMU's ITS is 128 KiB: the control frame at 0x01820000 (TRM: GIC_ITS,
     * 64 KB) and GITS_TRANSLATER's frame behind it at 0x01830000, a hole in
     * the TRM's map. The SoC's own translater window and the message-based
     * SPI frame: j784s4_gic_translater_ops, j784s4_gic_mbspi_ops.
     */
    if (!object_property_set_link(OBJECT(&s->its), "parent-gicv3",
                                  OBJECT(gicdev), errp) ||
        !sysbus_realize(SYS_BUS_DEVICE(&s->its), errp)) {
        return false;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(&s->its), 0, J784S4_GITS_BASE);
    memory_region_init_io(&s->gic_mbspi, OBJECT(s), &j784s4_gic_mbspi_ops, s,
                          "gic-message-based-spis", 0x10000);
    memory_region_add_subregion(get_system_memory(), J784S4_GICD_BASE +
                                0x10000, &s->gic_mbspi);
    memory_region_init_io(&s->gic_translater, OBJECT(s),
                          &j784s4_gic_translater_ops, s, "gic-translater",
                          4 * MiB);
    memory_region_add_subregion(get_system_memory(), 0x01000000,
                                &s->gic_translater);

    for (int i = 0; i < ncpu; i++) {
        DeviceState *cpudev = DEVICE(&s->a72[i]);
        int intidbase = TI_J784S4_GIC_NUM_SPI + i * GIC_INTERNAL;
        const int timer_irq[] = {
            [GTIMER_PHYS] = ARCH_TIMER_NS_EL1_IRQ,  /* PPI 14 */
            [GTIMER_VIRT] = ARCH_TIMER_VIRT_IRQ,    /* PPI 11 */
            [GTIMER_HYP]  = ARCH_TIMER_NS_EL2_IRQ,  /* PPI 10 */
            [GTIMER_SEC]  = ARCH_TIMER_S_EL1_IRQ,   /* PPI 13 */
        };

        for (int j = 0; j < ARRAY_SIZE(timer_irq); j++) {
            qdev_connect_gpio_out(cpudev, j,
                                  qdev_get_gpio_in(gicdev,
                                                   intidbase + timer_irq[j]));
        }
        qdev_connect_gpio_out_named(cpudev, "gicv3-maintenance-interrupt", 0,
                                    qdev_get_gpio_in(gicdev, intidbase +
                                                     ARCH_GIC_MAINT_IRQ));
        qdev_connect_gpio_out_named(cpudev, "pmu-interrupt", 0,
                                    qdev_get_gpio_in(gicdev, intidbase +
                                                     VIRTUAL_PMU_IRQ));

        sysbus_connect_irq(gicsbd, i, qdev_get_gpio_in(cpudev, ARM_CPU_IRQ));
        sysbus_connect_irq(gicsbd, i + ncpu,
                           qdev_get_gpio_in(cpudev, ARM_CPU_FIQ));
        sysbus_connect_irq(gicsbd, i + 2 * ncpu,
                           qdev_get_gpio_in(cpudev, ARM_CPU_VIRQ));
        sysbus_connect_irq(gicsbd, i + 3 * ncpu,
                           qdev_get_gpio_in(cpudev, ARM_CPU_VFIQ));
    }
    return true;
}

/*
 * Add the R5 VIMs to GPIO output @n (named @gpio) of @dev, beside what it
 * already drives: VIM input @mcu of each MCU R5FSS0 core and @main of
 * each MAIN R5FSS0-2 core that is a CPU (-1: no input on those cores).
 * One split carries the old sink (if any) and every VIM input.
 */
static bool ti_j784s4_r5_vim_sinks(TIJ784S4State *s, DeviceState *dev,
                                   const char *gpio, int n, int mcu, int main,
                                   const char *what, Error **errp)
{
    qemu_irq old = qdev_get_gpio_out_connector(dev, gpio, n);
    g_autofree char *name = g_strdup_printf("%s-vim-split", what);
    DeviceState *split;
    int lines = !!old, k = 0;

    for (int c = 0; c < s->r5f_num; c++) {
        /* Cores 0 and 1 are the MCU R5FSS0's (j784s4_r5_info[]). */
        lines += (c < 2 ? mcu : main) >= 0;
    }
    if (lines == !!old) {
        return true;
    }
    split = qdev_new(TYPE_SPLIT_IRQ);
    object_property_add_child(OBJECT(s), name, OBJECT(split));
    qdev_prop_set_uint16(split, "num-lines", lines);
    if (!qdev_realize_and_unref(split, NULL, errp)) {
        return false;
    }
    qdev_connect_gpio_out_named(dev, gpio, n, qdev_get_gpio_in(split, 0));
    if (old) {
        qdev_connect_gpio_out(split, k++, old);
    }
    for (int c = 0; c < s->r5f_num; c++) {
        int in = c < 2 ? mcu : main;

        if (in >= 0) {
            qdev_connect_gpio_out(split, k++,
                                  qdev_get_gpio_in(DEVICE(&s->r5[c].vim), in));
        }
    }
    return true;
}

/*
 * The UARTs' USART_IRQ_OUT_0 to the R5 VIMs (TI appendix
 * J784S4_Appendix_Public_20250628.xlsx sheet 2, 002-interrupts-outputs.csv;
 * the same input on all six MAIN cores and on both MCU cores):
 * UARTn -> R5FSSx_COREy_INTR_IN_158-160 (n 0-2), 261-267 (n 3-9);
 * MCU_UART0 -> MCU_R5FSS0_COREy_INTR_IN_30 and R5FSSx_COREy_INTR_IN_467;
 * WKUP_UART0 -> MCU_R5FSS0_COREy_INTR_IN_97 and R5FSSx_COREy_INTR_IN_487.
 * TI PDK cslr_intr_mcu_r5fss0_core0.h gives MCU_UART0 as interrupt 30.
 * The main UARTs reach the MCU R5s only through MAIN2MCU_LVL_INTRTR0
 * (IN_96-105, ti_j784s4_router_inputs()).
 */
static const int16_t j784s4_main_uart_vim[TI_J784S4_MAIN_UART_NUM] = {
    158, 159, 160, 261, 262, 263, 264, 265, 266, 267,
};

static bool ti_j784s4_uart_r5_irqs(TIJ784S4State *s, Error **errp)
{
    char what[32];

    for (int i = 0; i < TI_J784S4_MAIN_UART_NUM; i++) {
        snprintf(what, sizeof(what), "main-uart%d", i);
        if (!ti_j784s4_r5_vim_sinks(s, DEVICE(&s->main_uart[i]),
                                    SYSBUS_DEVICE_GPIO_IRQ, 0, -1,
                                    j784s4_main_uart_vim[i], what, errp)) {
            return false;
        }
    }
    return ti_j784s4_r5_vim_sinks(s, DEVICE(&s->mcu_uart0),
                                  SYSBUS_DEVICE_GPIO_IRQ, 0, 30, 467,
                                  "mcu-uart0", errp) &&
           ti_j784s4_r5_vim_sinks(s, DEVICE(&s->wkup_uart0),
                                  SYSBUS_DEVICE_GPIO_IRQ, 0, 97, 487,
                                  "wkup-uart0", errp);
}

static bool ti_j784s4_realize_uart(TIJ784S4State *s, AM64Uart *uart,
                                   hwaddr base, int spi, int serial_index,
                                   Error **errp)
{
    DeviceState *dev = DEVICE(uart);

    qdev_prop_set_uint8(dev, "regshift", 2);
    qdev_prop_set_bit(dev, "ti-regs", true);
    qdev_prop_set_uint32(dev, "baudbase",
                         uart == &s->mcu_uart0 || uart == &s->wkup_uart0 ?
                         J784S4_MCU_UART_BAUDBASE : J784S4_UART_BAUDBASE);
    qdev_prop_set_chr(dev, "chardev", serial_hd(serial_index));
    /*
     * TRM 5.5.33.1: full modem handshaking is not supported "except for
     * Main Domain UART0"; the data sheet's signal list gives UART0_DCDn,
     * UART0_DSRn, UART0_DTRn and UART0_RIn and only CTSn/RTSn on UART1-9,
     * MCU_UART0 and WKUP_UART0. So the extended modem signals (DCD, RI,
     * DTR, DSR) exist on main_uart0 alone.
     */
    /* HW-VERIFY(uart): DSR*, DCD*, RI* read inactive in MSR and DTR* has no pin on main_uart1-9; TI: 5.5.33.1 and the data sheet pin list name them for MAIN UART0 only, 12.1.6.1.1 says "only module instance in MAIN domain"; check: on an EVM, MCR loopback off, read MSR[7:5] of main_uart2 with nothing attached (expect 0) */
    qdev_prop_set_bit(dev, "modem-full", uart == &s->main_uart[0]);
    /*
     * -kernel skips TI's boot firmware (TF-A, U-Boot), which leaves the
     * console UART in 16x mode at 115200 8N1; the UART resets to MDR1 = 7
     * (disabled), so earlycon would print nothing
     * (docs/j784s4/blocks/uart/model.md).
     * tispl= skips TI's R5 SPL, which on a board has run U-Boot's
     * ns16550_init on this UART (the same state) before the A72s start:
     * firmware that only prints there and never writes MDR1 (OP-TEE's
     * serial8250 driver, mainline TF-A built without K3_USART=0x8) would
     * print nothing either.
     */
    /* HW-VERIFY(uart): with tispl= the console UART (main_uart8 on the EVM) starts as TI's R5 SPL leaves it when the A72s start: MDR1 0, LCR 03h, MCR 03h, divisor 26 (115200 8N1 from 48 MHz); TI: silent (TRM 12.1.6 gives MDR1 7 at reset; the state is from U-Boot v2026.10 drivers/serial/ns16550.c ns16550_init l.217-269 and the R5 dts's stdout-path serial2 = main_uart8); check: on an EVM booted from TI's SDK tiboot3.bin, halt the A72 at its reset vector (JTAG) and read 0x02880020 (MDR1) = 0, 0x0288000C (LCR) = 03h, 0x02880010 (MCR) = 03h */
    qdev_prop_set_bit(dev, "fw-console", serial_index == 0 &&
                      (MACHINE(qdev_get_machine())->kernel_filename ||
                       s->spl_standin));
    if (!sysbus_realize(SYS_BUS_DEVICE(uart), errp)) {
        return false;
    }
    memory_region_add_subregion(get_system_memory(), base,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(uart),
                                                       0));
    sysbus_connect_irq(SYS_BUS_DEVICE(uart), 0,
                       qdev_get_gpio_in(DEVICE(&s->gic), spi));
    return true;
}

static bool ti_j784s4_realize_uarts(TIJ784S4State *s, Error **errp)
{
    /*
     * serial_hd(0) = main_uart<console_uart>, 1 = mcu_uart0, 2 = wkup_uart0,
     * then the other main UARTs in index order from 3.
     */
    int main_uart_serial[TI_J784S4_MAIN_UART_NUM];

    if (s->console_uart >= TI_J784S4_MAIN_UART_NUM) {
        error_setg(errp, "console-uart %u: the main UARTs are 0-%d",
                   s->console_uart, TI_J784S4_MAIN_UART_NUM - 1);
        return false;
    }
    for (int i = 0, next = 3; i < TI_J784S4_MAIN_UART_NUM; i++) {
        main_uart_serial[i] = i == s->console_uart ? 0 : next++;
    }

    for (int i = 0; i < TI_J784S4_MAIN_UART_NUM; i++) {
        if (!ti_j784s4_realize_uart(s, &s->main_uart[i],
                                    J784S4_MAIN_UART_BASE +
                                    i * J784S4_MAIN_UART_STRIDE,
                                    j784s4_main_uart_spi[i],
                                    main_uart_serial[i], errp)) {
            return false;
        }
    }
    return ti_j784s4_realize_uart(s, &s->mcu_uart0, J784S4_MCU_UART0_BASE,
                                  J784S4_MCU_UART0_SPI, 1, errp) &&
           ti_j784s4_realize_uart(s, &s->wkup_uart0, J784S4_WKUP_UART0_BASE,
                                  J784S4_WKUP_UART0_SPI, 2, errp) &&
           ti_j784s4_uart_r5_irqs(s, errp);
}

/*
 * Interrupt routers. Base, size: TI's dtb (reg). Inputs and outputs:
 * TISCI 12.02.03 J784S4 interrupt_cfg.html. GIC: the outputs whose
 * destination is COMPUTE_CLUSTER0_GIC500SS "spi" n there, INTID n, QEMU
 * SPI n - 32; the dtb's ti,interrupt-ranges agree (NAVSS outputs 0..15
 * and 174..191 are "reserved by system firmware" but still wired). The
 * other outputs go to R5F, C7x, CLEC or other routers, not modelled:
 * unconnected.
 * Inputs, through ti_j784s4_intr_input(): the mailboxes, by
 * ti_j784s4_realize_ipc(): cluster k user u to NAVSS input 436 - 4k + u
 * (mailbox0) and 484 - 4k + u (mailbox1); the GPIO bank interrupts, by
 * ti_j784s4_realize_gpio() (wkup 103..108 and 112..117, main 145..152,
 * 154..161, 163..170, 172..179); main_cpts (NAVSS 391, TISCI 12.02.03
 * interrupt_cfg dev 282), by j784s4_realize_main_cpts(); and the main INTA's VINTs (NAVSS 0..255), wired by
 * ti_j784s4_realize_navss().
 */
static const struct {
    hwaddr base;
    uint64_t size;
    uint16_t dev_id;
    uint32_t inputs;
    uint32_t outputs;
    struct {
        uint32_t out;
        uint32_t intid;
        uint32_t n;
    } gic[3];
} j784s4_intr[TI_J784S4_INTR_NUM] = {
    [TI_J784S4_INTR_MAIN_GPIO] = {
        /* main_gpio_intr */
        0x00a00000ULL, 0x800, 10, 180, 64,
        { { 8, 392, 56 } },
    },
    [TI_J784S4_INTR_WKUP_GPIO] = {
        /* wkup_gpio_intr */
        0x42200000ULL, 0x400, 177, 120, 32,
        { { 16, 960, 16 } },
    },
    [TI_J784S4_INTR_NAVSS] = {
        /* main_navss_intr */
        0x310e0000ULL, 0x4000, 283, 490, 512,
        { { 0, 64, 64 }, { 64, 448, 64 }, { 128, 672, 64 } },
    },
    /*
     * The other five routers: bases and sizes TRM SPRUJ52E Tables 2-1/2-2
     * (03-2-memory-maps.md l.95, 96, 3452, 3453, 3463); TISCI device IDs
     * TISCI 12.02.03 interrupt_cfg.html; inputs the highest
     * <router>_IN_n of the appendix's sheet 1 (001-interrupts-inputs.csv)
     * plus one, outputs the sheet's MUXCNTL_j range (register workbook
     * sheets 149, 150, 25, 242, 169). Outputs: sheet 2
     * (002-interrupts-outputs.csv): CMPEVENT 0-3 to GIC500SS_SPI_IN
     * 544-547; MAIN2MCU and MCU NAVSS outputs to the MCU R5 VIMs
     * (ti_j784s4_mcu_r5_router_irqs(); to an absent core: logged,
     * ti_j784s4_r5_absent()); TIMESYNC's to the CPTS push inputs and the
     * NAVSS0 INTA, the rest logged (ti_j784s4_event_fabric()).
     */
    /* HW-VERIFY(gic): the input counts of the five routers without a TISCI count are the highest <router>_IN_n of the appendix plus one: MAIN2MCU_LVL_INTRTR0 317, MAIN2MCU_PLS_INTRTR0 99, CMPEVENT_INTRTR0 12, TIMESYNC_INTRTR0 48, MCU_NAVSS0_INTR_ROUTER_0 261; a MUX_CNTL value at or above the count keeps the output low; TI: appendix J784S4_Appendix_Public_20250628 sheet 1 (interrupt inputs) lists the inputs by name, no count is stated; workbook sheets 149, 150, 25, 242, 169 give only the MUX_CNTL field widths; check: no direct check of the count; closest: write FFFFFFFFh to MUXCNTL_0 of MAIN2MCU_LVL_INTRTR0 at 0x00A10004 (by JTAG if SYSFW firewalls it) and read it back: the MUX_CNTL bits that stick give the field width (9 bits expected for 317 inputs, 7 for the PLS router at 0x00A20004); then restore the old value */
    [TI_J784S4_INTR_MAIN2MCU_LVL] = {
        0x00a10000ULL, 0x800, 173, 317, 64,
    },
    [TI_J784S4_INTR_MAIN2MCU_PLS] = {
        0x00a20000ULL, 0x800, 174, 99, 48,
    },
    [TI_J784S4_INTR_CMPEVENT] = {
        0x00a30000ULL, 0x200, 11, 12, 16,
        { { 0, 544, 4 } },
    },
    [TI_J784S4_INTR_TIMESYNC] = {
        0x00a40000ULL, 0x800, 176, 48, 48,
    },
    [TI_J784S4_INTR_MCU_NAVSS] = {
        0x28540000ULL, 0x800, 324, 261, 64,
    },
};

qemu_irq ti_j784s4_intr_input(TIJ784S4State *s, int router, unsigned input)
{
    assert(router >= 0 && router < TI_J784S4_INTR_NUM &&
           input < j784s4_intr[router].inputs);
    return qdev_get_gpio_in(DEVICE(&s->intr[router]), input);
}

static bool ti_j784s4_realize_gpio(TIJ784S4State *s, Error **errp)
{
    for (int i = 0; i < TI_J784S4_GPIO_NUM; i++) {
        DeviceState *dev = DEVICE(&s->gpio[i]);
        SysBusDevice *sbd = SYS_BUS_DEVICE(dev);

        qdev_prop_set_uint32(dev, "num-pins", j784s4_gpio[i].pins);
        qdev_prop_set_uint32(dev, "num-bank-irqs", j784s4_gpio[i].banks);
        qdev_prop_set_uint16(dev, "tisci-dev-id", j784s4_gpio[i].dev_id);
        if (!sysbus_realize(sbd, errp)) {
            return false;
        }
        memory_region_add_subregion(get_system_memory(), j784s4_gpio[i].base,
                                    sysbus_mmio_get_region(sbd, 0));
        for (unsigned b = 0; b < j784s4_gpio[i].banks; b++) {
            qdev_connect_gpio_out_named(dev, "bank-irq", b,
                ti_j784s4_intr_input(s, j784s4_gpio[i].router,
                                     j784s4_gpio[i].first_input + b));
        }
    }
    return true;
}

/*
 * Router outputs whose only destination is an R5 core that is not a CPU
 * here (r5f= fewer than 8; review F2's MAIN2MCU remark): a rising edge
 * is logged under -d unimp, so a route set up for an absent core is seen.
 * Input n of the SoC's "r5-absent": 0-63 MAIN2MCU_LVL_INTRTR0 out n,
 * 64-111 MAIN2MCU_PLS_INTRTR0 out n - 64, 112-167 MCU_NAVSS0_INTR_ROUTER_0
 * out n - 112, 168-383 NAVSS0_INTR_ROUTER_0 out n - 168 + 192.
 */
#define TI_J784S4_R5_ABSENT_PLS     64
#define TI_J784S4_R5_ABSENT_MCUNAV  112
#define TI_J784S4_R5_ABSENT_NAVSS   168
#define TI_J784S4_R5_ABSENT_NUM     384

static void ti_j784s4_r5_absent(void *opaque, int n, int level)
{
    static const char *const name[] = {
        "MAIN2MCU_LVL_INTRTR0", "MAIN2MCU_PLS_INTRTR0",
        "MCU_NAVSS0_INTR_ROUTER_0", "NAVSS0_INTR_ROUTER_0",
    };
    int r, out;

    if (!level) {
        return;
    }
    if (n < TI_J784S4_R5_ABSENT_PLS) {
        r = 0, out = n;
    } else if (n < TI_J784S4_R5_ABSENT_MCUNAV) {
        r = 1, out = n - TI_J784S4_R5_ABSENT_PLS;
    } else if (n < TI_J784S4_R5_ABSENT_NAVSS) {
        r = 2, out = n - TI_J784S4_R5_ABSENT_MCUNAV;
    } else {
        r = 3, out = n - TI_J784S4_R5_ABSENT_NAVSS + 192;
    }
    qemu_log_mask(LOG_UNIMP, "j784s4: %s out %d raised: its R5 core is "
                  "not a CPU here (machine property r5f=)\n", name[r], out);
}

static qemu_irq ti_j784s4_r5_absent_irq(TIJ784S4State *s, int n)
{
    return qdev_get_gpio_in_named(DEVICE(s), "r5-absent", n);
}

/*
 * Main NAVSS router outputs to the R5 cores' VIMs (TI appendix
 * J784S4_Appendix_Public_20250628.xlsx sheet 2, NAVSS0_INTR_0_OUTL_INTR_OUT_n;
 * the same in TI PDK's sciclient_irq_rm.c, soc/V6, NAVSS0_INTR_0_outl_intr_*):
 * outputs 192 + 32k .. +31 are VIM inputs 224-255 of MAIN R5 core k
 * (R5FSS0 core 0 .. R5FSS2 core 1), outputs 400-407 VIM inputs 376-383 of
 * both MCU R5FSS0 cores, fanned out by a split when both are CPUs.
 * PDK's IPC takes the last six of the host's IR_OUTPUT range for its
 * mailbox interrupts (ipc_soc.c, IPC_INTERRUPT_OFFSET).
 */
static bool ti_j784s4_navss_r5_irqs(TIJ784S4State *s, Error **errp)
{
    DeviceState *ir = DEVICE(&s->intr[TI_J784S4_INTR_NAVSS]);

    qdev_init_gpio_in_named(DEVICE(s), ti_j784s4_r5_absent, "r5-absent",
                            TI_J784S4_R5_ABSENT_NUM);
    /* Cores 0 and 1 are the MCU R5FSS0's (j784s4_r5_info[]). */
    for (int c = 2; c < 8; c++) {
        for (int k = 0; k < 32; k++) {
            int out = 192 + 32 * (c - 2) + k;

            qdev_connect_gpio_out(ir, out, c < s->r5f_num ?
                qdev_get_gpio_in(DEVICE(&s->r5[c].vim), 224 + k) :
                ti_j784s4_r5_absent_irq(s, TI_J784S4_R5_ABSENT_NAVSS +
                                        out - 192));
        }
    }
    for (int k = 0; k < 8 && s->r5f_num == 0; k++) {
        qdev_connect_gpio_out(ir, 400 + k,
            ti_j784s4_r5_absent_irq(s, TI_J784S4_R5_ABSENT_NAVSS + 208 + k));
    }
    for (int k = 0; k < 8 && s->r5f_num >= 1; k++) {
        g_autofree char *name = g_strdup_printf("navss-out%d-split", 400 + k);
        DeviceState *split;
        int n = MIN(s->r5f_num, 2);

        if (n == 1) {
            qdev_connect_gpio_out(ir, 400 + k,
                qdev_get_gpio_in(DEVICE(&s->r5[0].vim), 376 + k));
            continue;
        }
        split = qdev_new(TYPE_SPLIT_IRQ);
        object_property_add_child(OBJECT(s), name, OBJECT(split));
        qdev_prop_set_uint16(split, "num-lines", n);
        if (!qdev_realize_and_unref(split, NULL, errp)) {
            return false;
        }
        qdev_connect_gpio_out(ir, 400 + k, qdev_get_gpio_in(split, 0));
        for (int c = 0; c < n; c++) {
            qdev_connect_gpio_out(split, c,
                qdev_get_gpio_in(DEVICE(&s->r5[c].vim), 376 + k));
        }
    }
    return true;
}

/*
 * Router output @out of @router to VIM input @vim_in of the MCU R5FSS0
 * cores in @cores (bit c: core c), through a split when both are CPUs.
 */
static bool ti_j784s4_mcu_r5_route(TIJ784S4State *s, int router,
                                   unsigned out, unsigned cores,
                                   unsigned vim_in, Error **errp)
{
    DeviceState *ir = DEVICE(&s->intr[router]);
    unsigned n = 0, list[2];
    DeviceState *split;
    g_autofree char *name = NULL;

    for (unsigned c = 0; c < 2 && c < s->r5f_num; c++) {
        if (cores & (1u << c)) {
            list[n++] = c;
        }
    }
    if (n == 0) {
        int base = router == TI_J784S4_INTR_MAIN2MCU_LVL ? 0 :
                   router == TI_J784S4_INTR_MAIN2MCU_PLS ?
                   TI_J784S4_R5_ABSENT_PLS : TI_J784S4_R5_ABSENT_MCUNAV;

        qdev_connect_gpio_out(ir, out, ti_j784s4_r5_absent_irq(s, base + out));
        return true;
    }
    if (n == 1) {
        qdev_connect_gpio_out(ir, out,
            qdev_get_gpio_in(DEVICE(&s->r5[list[0]].vim), vim_in));
        return true;
    }
    name = g_strdup_printf("intr%d-out%u-split", router, out);
    split = qdev_new(TYPE_SPLIT_IRQ);
    object_property_add_child(OBJECT(s), name, OBJECT(split));
    qdev_prop_set_uint16(split, "num-lines", n);
    if (!qdev_realize_and_unref(split, NULL, errp)) {
        return false;
    }
    qdev_connect_gpio_out(ir, out, qdev_get_gpio_in(split, 0));
    for (unsigned i = 0; i < n; i++) {
        qdev_connect_gpio_out(split, i,
            qdev_get_gpio_in(DEVICE(&s->r5[list[i]].vim), vim_in));
    }
    return true;
}

/*
 * MAIN2MCU and MCU NAVSS router outputs to the MCU R5FSS0 cores' VIMs
 * (appendix sheet 2, 002-interrupts-outputs.csv):
 * MAIN2MCU_LVL_INTRTR0_OUTL_OUT_j -> MCU_R5FSS0_CORE0/1_INTR_IN_160+j
 * (j 0-63), MAIN2MCU_PLS_INTRTR0_OUTP_OUT_j -> both cores' 224+j (j 0-47),
 * MCU_NAVSS0_INTR_ROUTER_0_OUTL_INTR_OUT_j -> core 0's 64+j (j 0-23) and
 * core 1's 64+j-32 (j 32-55). The outputs to WKUP_HSM0/TIFS0 are not
 * wired (no such core here).
 */
static bool ti_j784s4_mcu_r5_router_irqs(TIJ784S4State *s, Error **errp)
{
    for (unsigned j = 0; j < 64; j++) {
        if (!ti_j784s4_mcu_r5_route(s, TI_J784S4_INTR_MAIN2MCU_LVL, j, 3,
                                    160 + j, errp)) {
            return false;
        }
    }
    for (unsigned j = 0; j < 48; j++) {
        if (!ti_j784s4_mcu_r5_route(s, TI_J784S4_INTR_MAIN2MCU_PLS, j, 3,
                                    224 + j, errp)) {
            return false;
        }
    }
    for (unsigned j = 0; j < 24; j++) {
        if (!ti_j784s4_mcu_r5_route(s, TI_J784S4_INTR_MCU_NAVSS, j, 1,
                                    64 + j, errp) ||
            !ti_j784s4_mcu_r5_route(s, TI_J784S4_INTR_MCU_NAVSS, 32 + j, 2,
                                    64 + j, errp)) {
            return false;
        }
    }
    return true;
}

/*
 * Add @sink to GPIO output @n (named @gpio) of @dev, beside what it
 * already drives (through a two-line split if it drives something).
 */
static bool ti_j784s4_irq_add_sink(TIJ784S4State *s, DeviceState *dev,
                                   const char *gpio, int n, qemu_irq sink,
                                   const char *what, Error **errp)
{
    qemu_irq old = qdev_get_gpio_out_connector(dev, gpio, n);
    g_autofree char *name = g_strdup_printf("%s-sink-split", what);
    DeviceState *split;

    if (!old) {
        qdev_connect_gpio_out_named(dev, gpio, n, sink);
        return true;
    }
    split = qdev_new(TYPE_SPLIT_IRQ);
    object_property_add_child(OBJECT(s), name, OBJECT(split));
    qdev_prop_set_uint16(split, "num-lines", 2);
    if (!qdev_realize_and_unref(split, NULL, errp)) {
        return false;
    }
    qdev_connect_gpio_out_named(dev, gpio, n, qdev_get_gpio_in(split, 0));
    qdev_connect_gpio_out(split, 0, old);
    qdev_connect_gpio_out(split, 1, sink);
    return true;
}

/*
 * Inputs of the MAIN2MCU and TIMESYNC routers from modelled sources (TI
 * appendix J784S4_Appendix_Public_20250628.xlsx sheet 1,
 * 001-interrupts-inputs.csv): MAIN2MCU_LVL_INTRTR0 IN_48-55 MCSPI0-7
 * (l.2905-2912), IN_56-62 I2C0-6 (l.2913-2919), IN_96-105 UART0-9
 * (l.2947-2956), IN_108-127 TIMER0-19 (l.2957-2976), IN_167 MAIN_CBASS0
 * DEFAULT_ERR_INTR_OUT_0 (l.3013); MAIN2MCU_PLS_INTRTR0 IN_63-94
 * GPIOMUX_INTRTR0_OUTP_OUT_0-31 (l.3167-3198), IN_95-98
 * CMPEVENT_INTRTR0_OUTP_OUT_4-7 (l.3199-3202); TIMESYNC_INTRTR0 IN_2-3
 * TIMER14-15 (l.3240-3241), IN_40-43 TIMER16-19 (l.3270-3273), their
 * TIMER_PWM_OUT (the PWM / event line, not the interrupt). Each also
 * keeps its GIC (and VIM) line. TIMESYNC_INTRTR0 IN_1, the GTC's push
 * event (no GIC line), is wired where the GTC is realized. The sheet's
 * PLS "IN_BIT0_IN_n" rows name
 * the same GPIOMUX/CMPEVENT outputs again: not separate inputs (reading).
 * MCAN0-17 and MMCSD0-1 below. Not wired (no model with that output):
 * the rest, listed in docs/j784s4/blocks/interrupts/model.md.
 */
static bool ti_j784s4_router_inputs(TIJ784S4State *s, Error **errp)
{
    DeviceState *lvl = DEVICE(&s->intr[TI_J784S4_INTR_MAIN2MCU_LVL]);
    DeviceState *pls = DEVICE(&s->intr[TI_J784S4_INTR_MAIN2MCU_PLS]);
    DeviceState *ts = DEVICE(&s->intr[TI_J784S4_INTR_TIMESYNC]);
    static const int8_t ts_in[20] = {
        [14] = 2, [15] = 3, [16] = 40, [17] = 41, [18] = 42, [19] = 43,
    };
    char what[48];
    bool ok = true;

    for (int i = 0; ok && i < 8; i++) {
        snprintf(what, sizeof(what), "main-spi%d-lvl", i);
        ok = ti_j784s4_irq_add_sink(s, s->mcspi[i], SYSBUS_DEVICE_GPIO_IRQ, 0,
                                    qdev_get_gpio_in(lvl, 48 + i), what, errp);
    }
    for (int i = 0; ok && i < 7; i++) {
        snprintf(what, sizeof(what), "main-i2c%d-lvl", i);
        ok = ti_j784s4_irq_add_sink(s, s->i2c[i], SYSBUS_DEVICE_GPIO_IRQ, 0,
                                    qdev_get_gpio_in(lvl, 56 + i), what, errp);
    }
    for (int i = 0; ok && i < TI_J784S4_MAIN_UART_NUM; i++) {
        snprintf(what, sizeof(what), "main-uart%d-lvl", i);
        ok = ti_j784s4_irq_add_sink(s, DEVICE(&s->main_uart[i]),
                                    SYSBUS_DEVICE_GPIO_IRQ, 0,
                                    qdev_get_gpio_in(lvl, 96 + i), what, errp);
    }
    for (int i = 0; ok && i < 20; i++) {    /* main_timer0-19 */
        snprintf(what, sizeof(what), "main-timer%d-lvl", i);
        ok = ti_j784s4_irq_add_sink(s, s->timer[i], SYSBUS_DEVICE_GPIO_IRQ, 0,
                                    qdev_get_gpio_in(lvl, 108 + i), what,
                                    errp);
        if (ok && ts_in[i]) {
            snprintf(what, sizeof(what), "main-timer%d-timesync", i);
            /* TIMERn_TIMER_PWM_OUT_0 (appendix l.3240-3241, 3270-3273) */
            ok = ti_j784s4_irq_add_sink(s, s->timer[i],
                                        TI_K3_DMTIMER_V2_PWM, 0,
                                        qdev_get_gpio_in(ts, ts_in[i]), what,
                                        errp);
        }
    }
    /*
     * MCAN0-17 and MMCSD0-1 (appendix l.2885-2898, 3007-3012, 3015-3020,
     * 3078-3107: MCANn
     * MCAN_LVL_INT_OUT_0, _1, EXT_TS_ROLLOVER_LVL_INT_OUT_0 = the model's
     * sysbus IRQs 0-2): MCAN0-3 IN_16 + 3n, MCAN4-13 IN_278 + 3(n - 4),
     * MCAN14-15 IN_160 + 3(n - 14), MCAN16-17 IN_170 + 3(n - 16); MMCSD0/1
     * EMMCSS/EMMCSDSS INTR_OUT_0 IN_28/29. The MCANs:
     * ti_j784s4_mcan_router_inputs(), after they are realized.
     */
    for (int i = 0; ok && i < 2; i++) {
        snprintf(what, sizeof(what), "main-mmcsd%d-lvl", i);
        ok = ti_j784s4_irq_add_sink(s, s->sdhci[i], SYSBUS_DEVICE_GPIO_IRQ, 0,
                                    qdev_get_gpio_in(lvl, 28 + i), what, errp);
    }
    /*
     * McASP0-4 XMIT/REC_INTR_PEND_OUT_0 (sysbus IRQs 0/1; appendix
     * 002-interrupts-outputs mcasp0-4): MAIN2MCU_LVL IN_176 + 2n /
     * 177 + 2n, and the MAIN R5FSS0-2 cores' INTR_IN 132/133 (McASP0),
     * 134/135 (1), 276/277 (2), 154/155 (3), 156/157 (4); no MCU R5F line.
     */
    for (int i = 0; ok && i < TI_J784S4_MCASP_NUM; i++) {
        static const int vim[TI_J784S4_MCASP_NUM] = { 132, 134, 276, 154,
                                                       156 };

        for (int k = 0; ok && k < 2; k++) {
            snprintf(what, sizeof(what), "mcasp%d-%s-lvl", i, k ? "rx" : "tx");
            ok = ti_j784s4_irq_add_sink(s, DEVICE(&s->mcasp[i]),
                                        SYSBUS_DEVICE_GPIO_IRQ, k,
                                        qdev_get_gpio_in(lvl, 176 + 2 * i + k),
                                        what, errp) &&
                 ti_j784s4_r5_vim_sinks(s, DEVICE(&s->mcasp[i]),
                                        SYSBUS_DEVICE_GPIO_IRQ, k, -1,
                                        vim[i] + k, what, errp);
        }
    }
    ok = ok && ti_j784s4_irq_add_sink(s, DEVICE(&s->cbass_err[0]),
                                      SYSBUS_DEVICE_GPIO_IRQ, 0,
                                      qdev_get_gpio_in(lvl, 167),
                                      "main-cbass0-err-lvl", errp);
    for (int j = 0; ok && j < 32; j++) {
        snprintf(what, sizeof(what), "main-gpio-intr-out%d-pls", j);
        ok = ti_j784s4_irq_add_sink(s,
                                    DEVICE(&s->intr[TI_J784S4_INTR_MAIN_GPIO]),
                                    NULL, j, qdev_get_gpio_in(pls, 63 + j),
                                    what, errp);
    }
    for (int j = 4; ok && j < 8; j++) {
        snprintf(what, sizeof(what), "cmpevent-intr-out%d-pls", j);
        ok = ti_j784s4_irq_add_sink(s, DEVICE(&s->intr[TI_J784S4_INTR_CMPEVENT]),
                                    NULL, j, qdev_get_gpio_in(pls, 95 + j - 4),
                                    what, errp);
    }
    return ok;
}

/*
 * The global event fabric (TI's "external event switch fabric", TRM
 * SPRUJ52E 10.2.7.2.1.3-5, 10.2.7.2.2.6-8): an INTA's egress message goes
 * to the INTA whose SEVT, MEVT or GEVT range holds its index (TISCI
 * 12.02.03 J784S4 "Global Events": main SEVT 0-4607, MEVT 32768-33279,
 * GEVT 36864-37375; MCU SEVT 16384-17919, MEVT 34816-34943, GEVT
 * 39936-40191; MODSS 0/1 SEVT 20480-21503, 22528-23551). The UDMAPs'
 * trigger ranges (NAVSS0_UDMAP_0 TRIGGER 49152-50175, MCU_NAVSS0_UDMAP_0
 * TRIGGER 56320-56575) are the channels' global triggers (TRM
 * 10.2.3.2.2.9.2, Table 10-114: ti_k3_udmap_trigger_event(); an up
 * message is one trigger, its count and a down message are not used: my
 * reading, a trigger is a pulse). The BCDMA's (TRIGGER 50176-50271)
 * are its channels' global triggers the same way
 * (ti_bcdma_csi_trigger_event()).
 */
static void ti_j784s4_etl(void *opaque, uint32_t gevt, bool up, uint32_t cnt,
                          unsigned hops)
{
    TIJ784S4State *s = opaque;

    for (int i = 0; i < ARRAY_SIZE(s->etl_inta); i++) {
        if (ti_k3_inta_etl_event(TI_K3_INTA(s->etl_inta[i]), gevt, up, cnt,
                                 hops)) {
            return;
        }
    }
    if ((gevt >= 49152 && gevt <= 50175) || (gevt >= 56320 && gevt <= 56575)) {
        bool mcu = gevt >= 56320;

        if (up && (!mcu || s->mcu_udmap)) {
            ti_k3_udmap_trigger_event(mcu ? s->mcu_udmap : &s->main_udmap,
                                      gevt - (mcu ? 56320 : 49152));
        }
        return;
    }
    if (gevt >= 50176 && gevt <= 50271) {
        Object *b = object_resolve_path_component(OBJECT(s), "bcdma-csi");

        if (up && b) {
            ti_bcdma_csi_trigger_event(TI_J784S4_BCDMA_CSI(b), gevt - 50176);
        }
        return;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "j784s4: global event %u (up %d) has no "
                  "destination (TISCI J784S4 Global Events)\n", gevt, up);
}

/*
 * The INTA whose source event (SEVT) range holds global event @gevt
 * (event-base, num-events: main 0-4607, MCU 16384-17919, MODSS 0/1
 * 20480-21503, 22528-23551), or NULL.
 */
static TIK3IntaState *ti_j784s4_sevt_inta(TIJ784S4State *s, uint32_t gevt)
{
    for (int i = 0; i < ARRAY_SIZE(s->etl_inta); i++) {
        Object *o = OBJECT(s->etl_inta[i]);
        uint64_t base, n;

        if (!o) {
            continue;
        }
        base = object_property_get_uint(o, "event-base", &error_abort);
        n = object_property_get_uint(o, "num-events", &error_abort);
        if (gevt >= base && gevt - base < n) {
            return TI_K3_INTA(o);
        }
    }
    return NULL;
}

/*
 * A ring event (up or down, a level) of either ring accelerator: to the
 * INTA whose SEVT range holds the ring's event number. TI's PDK maps the
 * rings of both ring accelerators to MCU_NAVSS0_UDMASS_INTA_0 (331) when
 * it runs on the MCU R5F cluster 0 and to NAVSS0_UDMASS_INTA_0 (321) on
 * the other cores (drv/udma/soc/j784s4/udma_soc.c Udma_initDrvHandle(),
 * devIdIa); TI Linux maps both to 321 (the dtb's msi-parent).
 * HW-VERIFY(dma): a ring of either ring accelerator (main 315, MCU 328) signals the INTA whose global event range holds its RING_EVENT number (main INTA 321 for 0-4607, MCU INTA 331 for 16384-17919), so each ring accelerator reaches both INTAs; TI: TRM 10.2.4.2.3 the ring sends its event to the global event number in RING_EVENT, the fabric's routing is not given; TI's PDK maps MCU and main rings to 331 on MCU1_0 (udma_soc.c devIdIa) and Linux to 321; check: on MCU1_0 run PDK's udma_memcpy_testapp (it maps MCU ring events to 331) and read MCU INTA VINT v STATUS_SET at 0x2A700010 + v*0x1000 while a ring is non-empty: its bit set means the model is right
 */
static void ti_j784s4_ring_route(void *opaque, uint32_t gevt, bool up)
{
    TIK3IntaState *ia = ti_j784s4_sevt_inta(opaque, gevt);

    if (!ia) {
        qemu_log_mask(LOG_GUEST_ERROR, "j784s4: ring event %u (up %d) is in "
                      "no INTA's source event range\n", gevt, up);
        return;
    }
    ti_k3_inta_event(ia, gevt, up);
}

/*
 * A UDMAP channel's outbound event (TOES, TEOES, ROES, REOES, RFLOWFWOES;
 * TRM 10.2.3.2.2.9.3). A source event (SEVT, below 32768) goes to the
 * INTA whose SEVT range holds it, as a ring's (ti_j784s4_ring_route());
 * one in no range stays with the UDMAP's own INTA link; a multicast,
 * counted or trigger event (32768 and up) goes through the fabric.
 */
static bool ti_j784s4_udmap_etl(void *opaque, uint32_t gevt)
{
    if (gevt < 32768) {
        TIK3IntaState *ia = ti_j784s4_sevt_inta(opaque, gevt);

        if (!ia) {
            return false;
        }
        ti_k3_inta_event(ia, gevt, true);
        return true;
    }
    ti_j784s4_etl(opaque, gevt, true, 1, 0);
    return true;
}

/*
 * A DRU channel's PSI-L global event (CHOES0_j EVT_NUM, TRM 10.4.3.4):
 * over the event transport lane like a UDMAP channel's outbound event, so
 * the same route (ti_j784s4_udmap_etl(): a source event to the INTA whose
 * SEVT range holds it, a higher number through the fabric). TI's PDK maps
 * it as an INTA event of the dummy source NAVSS0_TIMERMGR_0 (317; PDK
 * udma_event.c Udma_eventConfig, udma_soc.c devIdDummyEvtSrc) and writes
 * the global event it got into CHOES0 (CSL_druChSetEvent).
 */
static void ti_j784s4_dru_event(void *opaque, uint32_t gevt)
{
    if (!ti_j784s4_udmap_etl(opaque, gevt)) {
        qemu_log_mask(LOG_GUEST_ERROR, "j784s4: DRU global event %u is in "
                      "no INTA's source event range\n", gevt);
    }
}

/*
 * The master of a command the MSMC null slave takes, for NULL_SLV_STAT1
 * (TRM SPRUJ52E 8.1.2.5: ROUTEID, PRIVID, EMU, SEC, PRIV captured): the
 * Route ID, Priv ID, security, privilege and debug status the CBASS null
 * error loggers and the firewalls see (ti_j784s4_unmod_who(), after the
 * master's ISC where the model knows it). An A72 core: ROUTEID 0, PRIVID
 * its CC CPU_PRIVID; a DMA master: its appendix Route ID and Priv ID.
 */
static void ti_j784s4_msmc_who(void *opaque, hwaddr addr, MemTxAttrs attrs,
                               bool write, TIJ7MsmcCmdInfo *ci)
{
    TIK3CbassErrInfo e = { .addr = addr };

    ti_j784s4_unmod_who(NULL, attrs, write, &e);
    ci->routeid = e.routeid;
    ci->privid = e.privid;
    ci->secure = e.secure;
    ci->priv = e.priv;
    ci->emu = e.debug;
}

/*
 * DRU0's configuration as the initiators reach it. TRM SPRUJ52E Table 3-3
 * (Compute Cluster Connectivity Matrix) gives A72 CorePac 0 and 1 no
 * connection to the Central DRU MMR, and 8.1.2.14.5 says ARM to DRU CFG
 * accesses are restricted: the ARMs cannot program DRU TRs or use the DRU
 * (a build-time choice of this MSMC). DRU0's configuration lies in the
 * MSMC's internal memory-mapped window (Table 8-6, 0x6D000000-0x6D0FFFFF),
 * so an A72 access there is one the MSMC cannot send to its destination,
 * which its null slave answers (8.1.2.5): an addressing error, the
 * NULL_SLV event and capture (ti_j7_msmc_null_access()). The firewalls
 * in front (ti-j784s4-fwl.c overlays) still decide first, so their
 * protection error wins (8.1.2.5). Every other master reaches the DRU:
 * the R5F cores, the DMSC, DMA masters and qtest (Table 3-3's system
 * initiators and C7x columns, Y). Not modelled: Table 3-3's N for the
 * Central DRU itself (DRU0's own transfers carry no Route ID that names
 * it). TI's Linux, U-Boot and TF-A have no DRU0 user on the A72s.
 * HW-VERIFY(bus): an A72 access to DRU0's configuration (0x6D000000-0x6D0FFFFF) is answered by the MSMC null slave with an addressing error (the A72 takes a synchronous external abort and nothing reaches the DRU), sets MSMC SMIRSTAT bit 0 and is captured in NULL_SLV_STAT0/1; TI: TRM Table 3-3 gives the A72 CorePacs no connection to the Central DRU MMR and 8.1.2.14.5 restricts ARM to DRU CFG accesses, 8.1.2.5 sends commands that cannot reach their destination to the null slave, but the response an A72 gets and whether the null slave logs it are not stated; check: Linux on the EVM: devmem2 0x6d000000 (DRU_PID; a bus error, SIGBUS, means the restriction holds), then devmem2 0x6e005008 (SMIRSTAT: 1) and devmem2 0x6e00a000 (NULL_SLV_STAT0 low word: 0x6d000000); the same PID read from the MCU R5F (CCS memory window) returns the DRU's PID
 */
#define J784S4_DRU0_BASE    ((hwaddr)0x6D000000)

/*
 * A compute cluster target the A72s have no path to (Table 3-3 N, MSMC
 * 8.1.2.14.5): DRU0's configuration and the CLEC. The gate passes every
 * other master's access to the target; an A72's is the MSMC null slave's.
 */
typedef struct TIJ784S4DruGate {
    MemoryRegion mr;
    MemoryRegion *dru;      /* the target's own region */
    TIJ784S4State *s;
    hwaddr base;            /* its SoC address */
    const char *what;       /* for the log line */
} TIJ784S4DruGate;

static bool ti_j784s4_dru_gate_refuse(TIJ784S4DruGate *g, hwaddr addr,
                                      unsigned size, bool write,
                                      MemTxAttrs attrs)
{
    TIJ784S4Who w;

    ti_j784s4_who(attrs, write, &w);
    if (w.kind != TI_J784S4_WHO_CPU || !g_str_has_prefix(w.name, "a72")) {
        return false;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "j784s4: %s %s of %s 0x%" HWADDR_PRIx
                  ": no A72 path to it (TRM Table 3-3, 8.1.2.14.5), MSMC "
                  "null slave\n", w.name, write ? "write" : "read", g->what,
                  g->base + addr);
    ti_j7_msmc_null_access(&g->s->msmc_cfg, g->base + addr, size, write,
                           attrs);
    return true;
}

static MemTxResult ti_j784s4_dru_gate_read(void *opaque, hwaddr addr,
                                           uint64_t *data, unsigned size,
                                           MemTxAttrs attrs)
{
    TIJ784S4DruGate *g = opaque;

    *data = 0;
    if (ti_j784s4_dru_gate_refuse(g, addr, size, false, attrs)) {
        return MEMTX_DECODE_ERROR;
    }
    return memory_region_dispatch_read(g->dru, addr, data,
                                       size_memop(size) | MO_LE, attrs);
}

static MemTxResult ti_j784s4_dru_gate_write(void *opaque, hwaddr addr,
                                            uint64_t data, unsigned size,
                                            MemTxAttrs attrs)
{
    TIJ784S4DruGate *g = opaque;

    if (ti_j784s4_dru_gate_refuse(g, addr, size, true, attrs)) {
        return MEMTX_DECODE_ERROR;
    }
    return memory_region_dispatch_write(g->dru, addr, data,
                                        size_memop(size) | MO_LE, attrs);
}

/* The DRU's access sizes (ti-k3-dru.c): 4 or 8 bytes, aligned */
static const MemoryRegionOps ti_j784s4_dru_gate_ops = {
    .read_with_attrs = ti_j784s4_dru_gate_read,
    .write_with_attrs = ti_j784s4_dru_gate_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 8 },
    .impl = { .min_access_size = 4, .max_access_size = 8 },
};

/* The CLEC's access size (ti-k3-clec.c): 4 bytes */
static const MemoryRegionOps ti_j784s4_clec_gate_ops = {
    .read_with_attrs = ti_j784s4_dru_gate_read,
    .write_with_attrs = ti_j784s4_dru_gate_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

/*
 * COMPUTE_CLUSTER0 DRU0 (TRM SPRUJ52E 10.4; register workbook sheet 063,
 * 0x6D000000-0x6D0FFFFF: TI's PDK csl soc j784s4 cslr_soc_baseaddress.h
 * CSL_COMPUTE_CLUSTER0_MMR_DRU0_MMR_CFG_DRU_BASE and its regions to
 * CAUSE at 0x6D0E0000 + 0x20000). The C71SS DRUs (DRU4-7, 0x68A00000 +
 * 16 MB k) are the same ti-k3-dru model, each a child of its
 * ti-j784s4-c7x (TI's PDK lets only the C7x cores use them, udma_soc.c:
 * UDMA_UTC_ID_INVALID off the C7x; here any initiator can).
 * HW-VERIFY(dma): DRU0 has 32 channels (0-31); TI: TRM Figure 10-52 draws channels 0-31 and the workbook's COMPLETE/ERROR/LOCALOUT events are [31:0], the PSI-L map gives DRU0 32 threads (csl_psilcfg_thread_map.h MSMC0 0x4800/0xC800, 32), the register sheet's channel arrays give no count; check: write 0x80000 (OWNER) to CHNRT CFG of channel 32 (0x6D042000) and see whether the write faults
 */
static bool ti_j784s4_realize_dru(TIJ784S4State *s, Error **errp)
{
    SysBusDevice *sbd = SYS_BUS_DEVICE(&s->dru0);
    TIJ784S4DruGate *g = g_new0(TIJ784S4DruGate, 1);

    qdev_prop_set_string(DEVICE(&s->dru0), "name", "dru0");
    /* its data accesses cross its initiator firewall 284 (ti-j784s4-fwl.c) */
    qdev_prop_set_uint16(DEVICE(&s->dru0), "initiator-tag",
                         TI_K3_INITIATOR_DRU0);
    /*
     * The main UDMAP's external channels reach DRU0's channels over PSI-L
     * (TRM Table 5-71: MSMC 0x4800-0x481F, destination 0xC800 + n)
     */
    object_property_set_link(OBJECT(&s->dru0), "udmap",
                             OBJECT(&s->main_udmap), &error_abort);
    qdev_prop_set_uint32(DEVICE(&s->dru0), "psil-thread", 0xc800);
    if (!sysbus_realize(sbd, errp)) {
        g_free(g);
        return false;
    }
    g->s = s;
    g->dru = sysbus_mmio_get_region(sbd, 0);
    g->base = J784S4_DRU0_BASE;
    g->what = "DRU0 configuration";
    memory_region_init_io(&g->mr, OBJECT(s), &ti_j784s4_dru_gate_ops, g,
                          "dru0-gate", memory_region_size(g->dru));
    /* a pass-through: the DRU's own region keeps its re-entrancy guard */
    g->mr.disable_reentrancy_guard = true;
    memory_region_add_subregion(get_system_memory(), J784S4_DRU0_BASE,
                                &g->mr);
    ti_k3_dru_set_event_route(&s->dru0, ti_j784s4_dru_event, s);
    return true;
}

/*
 * TIMESYNC_INTRTR0 outputs whose destination has no model (appendix
 * sheet 2, 002-interrupts-outputs.csv): the SYNC0-3_OUT pins (34-37). A
 * rising edge is logged under -d unimp. (20-23, the PCIE0-3 CPTS HW2
 * push, are wired by ti_j784s4_realize_pcie().)
 */
static void ti_j784s4_timesync_unmodelled(void *opaque, int n, int level)
{
    if (!level) {
        return;
    }
    qemu_log_mask(LOG_UNIMP, "j784s4: TIMESYNC_INTRTR0 out %d -> SYNC%d_OUT "
                  "pin: not modelled\n", n, n - 34);
}

/*
 * The INTA local event inputs and the TIMESYNC router's outputs (TI
 * appendix J784S4_Appendix_Public_20250628.xlsx, sheet 1
 * 001-interrupts-inputs.csv l.3826-3957 and sheet 2): NAVSS0_UDMASS_INTA_0
 * LEVI_PEND_IN 4-51 = NAVSS0_MAILBOX1_0-11 PEND_INTR_OUT_0-3, 52-99 =
 * NAVSS0_MAILBOX_0-11 PEND_INTR_OUT_0-3, 100-107 = TIMESYNC_INTRTR0 out
 * 40-47, 108-111 = CMPEVENT_INTRTR0 out 12-15, 116-131 = GPIOMUX_INTRTR0
 * out 16-31 (TRM Table 10-138); MCU_NAVSS0_UDMASS_INTA_0 LEVI 4-11 =
 * WKUP_GPIOMUX_INTRTR0 out 12-19. LEVI 0-3 of both (NAVSS0/MCU_NAVSS0
 * MCRC DMA events): ti_j784s4_safety_irqs() (J784S4_SAFETY_DST_INTA).
 * TIMESYNC_INTRTR0 out 0-7 = NAVSS0 CPTS0 (main_cpts) HW1-8 push, 24-25 =
 * MCU_CPSW0 CPTS HW3-4, 26-33 = CPSW9G (main CPSW0) CPTS HW1-8, 38-39 =
 * CPSW1 CPTS HW3-4: wired by ti_j784s4_cpts_wiring(); 20-23 = PCIE0-3
 * CPTS HW2: wired by ti_j784s4_realize_pcie(); 34-37 logged
 * (ti_j784s4_timesync_unmodelled()); 8-19 have no destination in the
 * appendix.
 */
static bool ti_j784s4_event_fabric(TIJ784S4State *s, Error **errp)
{
    DeviceState *gpiomux = DEVICE(&s->intr[TI_J784S4_INTR_MAIN_GPIO]);
    DeviceState *wkup = DEVICE(&s->intr[TI_J784S4_INTR_WKUP_GPIO]);
    DeviceState *cmpevt = DEVICE(&s->intr[TI_J784S4_INTR_CMPEVENT]);
    DeviceState *ts = DEVICE(&s->intr[TI_J784S4_INTR_TIMESYNC]);
    DeviceState *mcu_inta = s->etl_inta[1];
    char what[48];
    bool ok = true;

    s->etl_inta[0] = s->inta;
    for (int i = 0; i < ARRAY_SIZE(s->etl_inta); i++) {
        ti_k3_inta_set_fabric(TI_K3_INTA(s->etl_inta[i]), ti_j784s4_etl, s);
    }
    ti_k3_udmap_set_etl(&s->main_udmap, ti_j784s4_udmap_etl, s);
    ti_k3_ringacc_set_route(TI_K3_RINGACC(s->ringacc), ti_j784s4_ring_route,
                            s);
    /*
     * TRM 10.2.5.2.7: a proxy's target burst carries the host's attributes
     * and is firewalled at the queue's FIFO window (NAVSS0 0x38000000:
     * 4128/4160; MCU NAVSS0 0x2B000000: 6272/6288).
     */
    ti_k3_ringacc_set_target_check(TI_K3_RINGACC(s->ringacc),
                                   ti_j784s4_fwl_access, &s->fwl,
                                   0x38000000);
    /* ring memory accesses keep the pusher's credentials (10.2.4.2.2.4) */
    ti_k3_ringacc_set_creds(TI_K3_RINGACC(s->ringacc), ti_j784s4_fwl_creds,
                            &s->fwl);
    if (s->mcu_ringacc) {
        ti_k3_ringacc_set_route(TI_K3_RINGACC(s->mcu_ringacc),
                                ti_j784s4_ring_route, s);
        ti_k3_ringacc_set_target_check(TI_K3_RINGACC(s->mcu_ringacc),
                                       ti_j784s4_fwl_access, &s->fwl,
                                       0x2b000000);
        ti_k3_ringacc_set_creds(TI_K3_RINGACC(s->mcu_ringacc),
                                ti_j784s4_fwl_creds, &s->fwl);
    }
    if (s->mcu_udmap) {
        ti_k3_udmap_set_etl(s->mcu_udmap, ti_j784s4_udmap_etl, s);
        /* one PSI-L configuration network (TRM 5.5.26.2.2) */
        ti_k3_udmap_set_psil_other(&s->main_udmap, s->mcu_udmap);
        ti_k3_udmap_set_psil_other(s->mcu_udmap, &s->main_udmap);
    }
    for (int k = 0; ok && k < TI_J784S4_MBOX_CLUSTERS; k++) {
        for (int u = 0; ok && u < 4; u++) {   /* the clusters' 4 users */
            snprintf(what, sizeof(what), "mailbox1-%d-u%d-levi", k, u);
            ok = ti_j784s4_irq_add_sink(s, DEVICE(&s->mailbox1[k]),
                                        SYSBUS_DEVICE_GPIO_IRQ, u,
                                        qdev_get_gpio_in_named(s->inta, "levi",
                                                               4 + 4 * k + u),
                                        what, errp);
            snprintf(what, sizeof(what), "mailbox0-%d-u%d-levi", k, u);
            ok = ok && ti_j784s4_irq_add_sink(s, DEVICE(&s->mailbox0[k]),
                                        SYSBUS_DEVICE_GPIO_IRQ, u,
                                        qdev_get_gpio_in_named(s->inta, "levi",
                                                               52 + 4 * k + u),
                                        what, errp);
        }
    }
    for (int j = 0; ok && j < 8; j++) {
        snprintf(what, sizeof(what), "timesync-intr-out%d-levi", 40 + j);
        ok = ti_j784s4_irq_add_sink(s, ts, NULL, 40 + j,
                                    qdev_get_gpio_in_named(s->inta, "levi",
                                                           100 + j),
                                    what, errp);
    }
    for (int j = 0; ok && j < 4; j++) {
        snprintf(what, sizeof(what), "cmpevent-intr-out%d-levi", 12 + j);
        ok = ti_j784s4_irq_add_sink(s, cmpevt, NULL, 12 + j,
                                    qdev_get_gpio_in_named(s->inta, "levi",
                                                           108 + j),
                                    what, errp);
    }
    for (int j = 0; ok && j < 16; j++) {
        snprintf(what, sizeof(what), "main-gpio-intr-out%d-levi", 16 + j);
        ok = ti_j784s4_irq_add_sink(s, gpiomux, NULL, 16 + j,
                                    qdev_get_gpio_in_named(s->inta, "levi",
                                                           116 + j),
                                    what, errp);
    }
    for (int j = 0; ok && j < 8; j++) {
        snprintf(what, sizeof(what), "wkup-gpio-intr-out%d-levi", 12 + j);
        ok = ti_j784s4_irq_add_sink(s, wkup, NULL, 12 + j,
                                    qdev_get_gpio_in_named(mcu_inta, "levi",
                                                           4 + j),
                                    what, errp);
    }
    if (!ok) {
        return false;
    }
    /* TIMESYNC outputs 0-7, 24-33, 38-39: ti_j784s4_cpts_wiring() */
    qdev_init_gpio_in_named(DEVICE(s), ti_j784s4_timesync_unmodelled,
                            "timesync-unmodelled", 40);
    for (int j = 34; j < 38; j++) {
        qdev_connect_gpio_out(ts, j, qdev_get_gpio_in_named(DEVICE(s),
                              "timesync-unmodelled", j));
    }
    return true;
}

/* MCAN0-17 to MAIN2MCU_LVL_INTRTR0: see ti_j784s4_router_inputs(). */
static bool ti_j784s4_mcan_router_inputs(TIJ784S4State *s, Error **errp)
{
    DeviceState *lvl = DEVICE(&s->intr[TI_J784S4_INTR_MAIN2MCU_LVL]);
    char what[48];
    bool ok = true;

    for (int i = 0; ok && i < TI_J784S4_MCAN_MAIN_NUM; i++) {
        int in = i < 4 ? 16 + 3 * i : i < 14 ? 278 + 3 * (i - 4) :
                 i < 16 ? 160 + 3 * (i - 14) : 170 + 3 * (i - 16);

        for (int k = 0; ok && k < 3; k++) {
            snprintf(what, sizeof(what), "main-mcan%d-int%d-lvl", i, k);
            ok = ti_j784s4_irq_add_sink(s, DEVICE(&s->mcan[i]),
                                        SYSBUS_DEVICE_GPIO_IRQ, k,
                                        qdev_get_gpio_in(lvl, in + k), what,
                                        errp);
        }
    }
    return ok;
}

/*
 * The main CPSWs into MAIN2MCU_LVL_INTRTR0 (appendix
 * 001-interrupts-inputs.csv l.2927-2929, 3040-3042): CPSW1 STAT_PEND,
 * MDIO_PEND, EVNT_PEND IN_70-72, CPSW_9XUSS_J7AM0 IN_221-223 = the
 * ti-k3-cpsw IRQs 0-2 (stat, mdio, cpts); each keeps its GIC line. MCU_CPSW0
 * reaches no router (its lines go to the MCU R5 VIM and the GIC directly).
 */
static bool ti_j784s4_cpsw_router_inputs(TIJ784S4State *s, Error **errp)
{
    DeviceState *lvl = DEVICE(&s->intr[TI_J784S4_INTR_MAIN2MCU_LVL]);
    DeviceState *cpsw[2] = { s->main_cpsw1, s->main_cpsw0 };
    static const int in[2] = { 70, 221 };
    char what[48];
    bool ok = true;

    for (int i = 0; ok && i < 2; i++) {
        for (int k = 0; ok && cpsw[i] && k < 3; k++) {
            snprintf(what, sizeof(what), "main-cpsw%d-irq%d-lvl", 1 - i, k);
            ok = ti_j784s4_irq_add_sink(s, cpsw[i], SYSBUS_DEVICE_GPIO_IRQ, k,
                                        qdev_get_gpio_in(lvl, in[i] + k),
                                        what, errp);
        }
    }
    return ok;
}

/*
 * The four CPTS units' time sync lines (TI appendix
 * J784S4_Appendix_Public_20250628.xlsx sheet 2, 002-interrupts-outputs.csv):
 * into TIMESYNC_INTRTR0, GENF0/1 and SYNC of CPSW_9XUSS_J7AM0 (IN_14/15,
 * IN_37; l.914-916), MCU_CPSW0 (IN_16/17, IN_38; l.878-880), CPSW1
 * (IN_18/19, IN_39; l.845-847), NAVSS0_CPTS0 GENF0-5 (IN_4-9) and SYNC
 * (IN_36; l.5240-5246: six GENF are routed, the register sheet gives
 * main_cpts seven: GENF6 drives nothing); COMP into CMPEVENT_INTRTR0
 * (IN_9, IN_10, IN_11, IN_8; l.913, 877, 844, 5239). TIMESYNC_INTRTR0's
 * outputs to the HW push inputs (l.2294-2321): OUT_0-7 NAVSS0_CPTS0
 * HW1-8, OUT_24/25 MCU_CPSW0 HW3/4, OUT_26-33 CPSW_9XUSS_J7AM0 HW1-8,
 * OUT_38/39 CPSW1 HW3/4. IN_1, the GTC's push event, is wired where the
 * GTC is realized. Not wired (no model): MCU_CPSW0's and CPSW1's HW1/2
 * (pins).
 * The PCIe CPTS lines: ti_j784s4_realize_pcie(). OUT_34-37 (SYNC0-3_OUT
 * pins) are logged, OUT_40-47
 * go to NAVSS0_UDMASS_INTA_0 LEVI_PEND_IN_100-107: ti_j784s4_event_fabric().
 * ESTFn goes to the CPSW's own EST (no appendix row; inside
 * hw/net/ti-k3-cpsw.c).
 */
static bool ti_j784s4_cpts_wiring(TIJ784S4State *s, Error **errp)
{
    DeviceState *ts = DEVICE(&s->intr[TI_J784S4_INTR_TIMESYNC]);
    DeviceState *cmp = DEVICE(&s->intr[TI_J784S4_INTR_CMPEVENT]);
    static const struct {
        const char *name;
        int genf_in, ngenf, sync_in, comp_in, out, hw, nhw;
    } w[4] = {
        { "main-cpts", 4, 6, 36, 8, 0, 0, 8 },
        { "mcu-cpsw0-cpts", 16, 2, 38, 10, 24, 2, 2 },
        { "main-cpsw1-cpts", 18, 2, 39, 11, 38, 2, 2 },
        { "main-cpsw0-cpts", 14, 2, 37, 9, 26, 0, 8 },
    };
    DeviceState *dev[4] = { s->main_cpts, s->mcu_cpsw, s->main_cpsw1,
                            s->main_cpsw0 };
    char what[64];
    bool ok = true;

    for (int i = 0; ok && i < 4; i++) {
        if (!dev[i]) {
            continue;
        }
        for (int g = 0; ok && g < w[i].ngenf; g++) {
            snprintf(what, sizeof(what), "%s-genf%d-timesync", w[i].name, g);
            ok = ti_j784s4_irq_add_sink(s, dev[i], "genf", g,
                                        qdev_get_gpio_in(ts,
                                                         w[i].genf_in + g),
                                        what, errp);
        }
        snprintf(what, sizeof(what), "%s-sync-timesync", w[i].name);
        ok = ok && ti_j784s4_irq_add_sink(s, dev[i], "ts-sync", 0,
                                          qdev_get_gpio_in(ts, w[i].sync_in),
                                          what, errp);
        snprintf(what, sizeof(what), "%s-comp-cmpevent", w[i].name);
        ok = ok && ti_j784s4_irq_add_sink(s, dev[i], "ts-comp", 0,
                                          qdev_get_gpio_in(cmp,
                                                           w[i].comp_in),
                                          what, errp);
        for (int h = 0; ok && h < w[i].nhw; h++) {
            snprintf(what, sizeof(what), "timesync-out%d-%s-hw%d",
                     w[i].out + h, w[i].name, w[i].hw + h + 1);
            ok = ti_j784s4_irq_add_sink(s, ts, NULL, w[i].out + h,
                                        qdev_get_gpio_in_named(
                                            dev[i], "hw-ts-push",
                                            w[i].hw + h),
                                        what, errp);
        }
    }
    /* GENF lines a timer CLK_SEL can pick (j784s4_timer_genf_of()) */
    {
        static const struct { int dev, genf; } tg[TI_J784S4_TIMER_GENF_NUM] = {
            { 0, 2 }, { 0, 3 }, { 2, 0 }, { 3, 0 }, { 1, 0 },
        };

        for (int k = 0; ok && k < TI_J784S4_TIMER_GENF_NUM; k++) {
            if (!dev[tg[k].dev]) {
                continue;
            }
            snprintf(what, sizeof(what), "%s-genf%d-timer-clk",
                     w[tg[k].dev].name, tg[k].genf);
            ok = ti_j784s4_irq_add_sink(s, dev[tg[k].dev], "genf",
                                        tg[k].genf,
                                        qdev_get_gpio_in_named(DEVICE(s),
                                                               "timer-genf",
                                                               k),
                                        what, errp);
        }
    }
    return ok;
}

/*
 * The GPIO routers' outputs to the R5 VIMs (TI appendix sheet 2,
 * 002-interrupts-outputs.csv; the same input on all six MAIN cores and on
 * both MCU cores): GPIOMUX_INTRTR0_OUTP_OUT_j -> R5FSSx_COREy_INTR_IN_396+j
 * (j 0-15) and 176+j-16 (j 16-31); WKUP_GPIOMUX_INTRTR0_OUTP_OUT_j ->
 * MCU_R5FSS0_COREy_INTR_IN_124+j (j 0-15) and R5FSSx_COREy_INTR_IN_488+j-16
 * (j 16-31). GPIOMUX outputs 0-31 also reach the MCU R5s through
 * MAIN2MCU_PLS_INTRTR0 IN_63-94 (ti_j784s4_router_inputs()).
 */
static bool ti_j784s4_gpiomux_r5_irqs(TIJ784S4State *s, Error **errp)
{
    DeviceState *mux = DEVICE(&s->intr[TI_J784S4_INTR_MAIN_GPIO]);
    DeviceState *wkup = DEVICE(&s->intr[TI_J784S4_INTR_WKUP_GPIO]);
    char what[40];
    bool ok = true;

    for (int j = 0; ok && j < 32; j++) {
        snprintf(what, sizeof(what), "main-gpio-intr-out%d", j);
        ok = ti_j784s4_r5_vim_sinks(s, mux, NULL, j, -1,
                                    j < 16 ? 396 + j : 176 + j - 16, what,
                                    errp);
        snprintf(what, sizeof(what), "wkup-gpio-intr-out%d", j);
        ok = ok && ti_j784s4_r5_vim_sinks(s, wkup, NULL, j,
                                          j < 16 ? 124 + j : -1,
                                          j < 16 ? -1 : 488 + j - 16, what,
                                          errp);
    }
    return ok;
}

/*
 * The CPSWs' STAT_PEND, MDIO_PEND and EVNT_PEND (CPTS) lines to the R5
 * VIMs (TI appendix J784S4_Appendix_Public_20250628.xlsx sheet 2,
 * 002-interrupts-outputs.csv), the ti-k3-cpsw IRQs 0-2, each beside its
 * GIC line and router input: CPSW_9XUSS_J7AM0 -> R5FSSx_COREy_INTR_IN_96,
 * 97, 98 (l.922-945; PDK enet_soc.c takes the CPTS on 98 for ETHFW),
 * CPSW1 -> IN_100, 101, 102 (l.853-876), MCU_CPSW0 -> IN_446, 447, 448
 * on the six MAIN cores and MCU_R5FSS0_COREy_INTR_IN_32, 35, 34 on both
 * MCU cores (l.885-912; MDIO 35 and EVNT 34 as the sheet has them).
 */
static bool ti_j784s4_cpsw_r5_irqs(TIJ784S4State *s, Error **errp)
{
    static const struct {
        const char *name;
        int mcu[3], main[3];
    } w[3] = {
        { "mcu-cpsw0", { 32, 35, 34 }, { 446, 447, 448 } },
        { "main-cpsw1", { -1, -1, -1 }, { 100, 101, 102 } },
        { "main-cpsw0", { -1, -1, -1 }, { 96, 97, 98 } },
    };
    DeviceState *dev[3] = { s->mcu_cpsw, s->main_cpsw1, s->main_cpsw0 };
    char what[48];
    bool ok = true;

    for (int i = 0; ok && i < 3; i++) {
        for (int k = 0; ok && dev[i] && k < 3; k++) {
            snprintf(what, sizeof(what), "%s-irq%d-r5", w[i].name, k);
            ok = ti_j784s4_r5_vim_sinks(s, dev[i], SYSBUS_DEVICE_GPIO_IRQ, k,
                                        w[i].mcu[k], w[i].main[k], what,
                                        errp);
        }
    }
    return ok;
}

static bool ti_j784s4_realize_intr(TIJ784S4State *s, Error **errp)
{
    for (int i = 0; i < TI_J784S4_INTR_NUM; i++) {
        DeviceState *dev = DEVICE(&s->intr[i]);
        SysBusDevice *sbd = SYS_BUS_DEVICE(dev);

        qdev_prop_set_uint32(dev, "num-inputs", j784s4_intr[i].inputs);
        qdev_prop_set_uint32(dev, "num-outputs", j784s4_intr[i].outputs);
        qdev_prop_set_uint64(dev, "mmio-size", j784s4_intr[i].size);
        qdev_prop_set_uint16(dev, "tisci-dev-id", j784s4_intr[i].dev_id);
        if (!sysbus_realize(sbd, errp)) {
            return false;
        }
        memory_region_add_subregion(get_system_memory(), j784s4_intr[i].base,
                                    sysbus_mmio_get_region(sbd, 0));
        for (int r = 0; r < ARRAY_SIZE(j784s4_intr[i].gic); r++) {
            for (uint32_t k = 0; k < j784s4_intr[i].gic[r].n; k++) {
                qdev_connect_gpio_out(dev, j784s4_intr[i].gic[r].out + k,
                    qdev_get_gpio_in(DEVICE(&s->gic),
                                     j784s4_intr[i].gic[r].intid + k -
                                     GIC_INTERNAL));
            }
        }
    }
    return ti_j784s4_navss_r5_irqs(s, errp) &&
           ti_j784s4_mcu_r5_router_irqs(s, errp) &&
           ti_j784s4_gpiomux_r5_irqs(s, errp);
}

/*
 * Main NAVSS INTA (TISCI 321) and ring accelerator (315), at TI's dtb
 * addresses (msi-controller@33d00000, ringacc@3c000000 reg-names order)
 * and the TRM's RINGACC0_GCFG; VINT v drives NAVSS router input v
 * (appendix, VINTR_PEND_OUT_0..255). The DMSC programs both.
 */
static bool ti_j784s4_realize_navss(TIJ784S4State *s, Error **errp)
{
    static const hwaddr ra_base[] = {
        0x3c000000, 0x38000000, 0x31120000, 0x33000000, 0x31080000, 0x31160000,
        0x31130000,     /* proxy buffer, sheet 193 NAVSS_PROXY_0_PROXY_BUF */
        0x32000000,     /* monitors, TRM memory map RINGACC0_CFG_MON */
        0x33400000,     /* PROXY_EVT_REG_j, NAVSS0_PROXY0_BUF_CFG */
        0x45870000,     /* ISC, TRM memory map NAVSS0_UDMASS_RINGACC0_ISC */
    };
    SysBusDevice *ia = SYS_BUS_DEVICE(qdev_new(TYPE_TI_K3_INTA));
    SysBusDevice *ra = SYS_BUS_DEVICE(qdev_new(TYPE_TI_K3_RINGACC));

    s->inta = DEVICE(ia);
    s->ringacc = DEVICE(ra);
    /* the main proxy's target bursts reach its FIFOS (TRM 10.2.6.2.1.1) */
    ti_sec_proxy_set_target_ring(&s->sec_proxy, TI_K3_RINGACC(ra),
                                 0x38000000);
    /*
     * The path /machine/soc/main-ringacc reaches its properties; the
     * device itself is the SoC child "navss-ringacc" (added below), in
     * the MAIN-reset domain scan: its ISC at 0x45870000 is cut out of the
     * MCU/WKUP window.
     */
    object_property_add_const_link(OBJECT(s), "main-ringacc", OBJECT(ra));
    qdev_prop_set_uint16(s->inta, "tisci-dev-id", 321);
    object_property_add_child(OBJECT(s), "navss-inta", OBJECT(ia));
    if (!sysbus_realize_and_unref(ia, errp)) {
        return false;
    }
    sysbus_mmio_map(ia, 0, 0x33d00000);
    /*
     * NAVSS0_SEC_PROXY_0's threshold and error events into this INTA
     * (TRM 10.2.6.2.10-11; the proxy is in the main NAVSS with it).
     * MCU_NAVSS0_SEC_PROXY0 takes the MCU INTA (331) the same way, in
     * ti_j784s4_realize_intas().
     */
    ti_sec_proxy_set_inta(&s->sec_proxy, TI_K3_INTA(ia));
    /*
     * CFG, IMAP, UNMAP, GCNTCFG, L2G, MCAST, GCNTRTI at the TRM memory
     * map's NAVSS0_UDMASS_INTA0_* (sheet 213), over the NAVSS window.
     */
    {
        static const hwaddr inta_cfg[] = {
            0x30802000, 0x30940000, 0x30880000, 0x31040000, 0x31100000,
            0x31110000, 0x33800000,
        };

        for (int i = 0; i < ARRAY_SIZE(inta_cfg); i++) {
            sysbus_mmio_map_overlap(ia, i + 1, inta_cfg[i], 1);
        }
        /*
         * NAVSS0_ALIAS64K_UDMASS_INTA0_CFG_INTR 0x4A3D000000 (16 MB) and
         * _GCNTRTI 0x4A38000000 (32 MB), 03-2-memory-maps.md l.1351, 1348
         */
        sysbus_mmio_map_overlap(ia, 8, 0x4a3d000000ULL, 1);
        sysbus_mmio_map_overlap(ia, 9, 0x4a38000000ULL, 1);
    }
    for (int v = 0; v < 256; v++) {
        qdev_connect_gpio_out(s->inta, v,
                              ti_j784s4_intr_input(s, TI_J784S4_INTR_NAVSS, v));
    }
    qdev_prop_set_uint16(s->ringacc, "tisci-dev-id", 315);
    /* RINGACC0.DST, TRM SPRUJ52E Table 5-72 */
    qdev_prop_set_uint16(s->ringacc, "route-id", 200);
    qdev_prop_set_string(s->ringacc, "route-name",
                         "NAVSS0_RINGACC_0 RINGACC0.DST");
    object_property_set_link(OBJECT(ra), "inta", OBJECT(ia), &error_abort);
    /* a SoC child like the INTA: the MAIN reset scans the SoC's children */
    object_property_add_child(OBJECT(s), "navss-ringacc", OBJECT(ra));
    if (!sysbus_realize_and_unref(ra, errp)) {
        return false;
    }
    for (int i = 0; i < ARRAY_SIZE(ra_base); i++) {
        sysbus_mmio_map(ra, i, ra_base[i]);
    }
    object_property_set_link(OBJECT(&s->dmsc), "inta0", OBJECT(ia),
                             &error_abort);
    object_property_set_link(OBJECT(&s->dmsc), "ringacc0", OBJECT(ra),
                             &error_abort);
    return true;
}

/*
 * The other INTAs (TISCI interrupt_cfg / devices: 331, 310, 311), the
 * main INTA's model with their register workbook values:
 * - MCU_NAVSS0_UDMASS_INTA_0 (331, sheet 212):
 *   REVISION 66969900h, INTCAP
 *   01000600h (256 VINTs, 1536 events), AUXCAP 80000C0100h (MEVI 80h,
 *   LEVI Ch, GEVI 100h, UNMAP 0); CFG 0x283C0000, GCNT 0x28480000
 *   (GEVI_MAP 15:0, no IRQMODE), I2G 0x28570000, MCAST 0x28580000
 *   (GEVIDX1/0, no IRQMODE), GCNTRTI 0x2A600000, INTR 0x2A700000. Its
 *   sheet has no IMAP or UNMAP region, but the TRM memory map has
 *   MCU_NAVSS0_UDMASS_INTA0_IMAP at 0x28560000, 16 KB (03-2-memory-maps.md
 *   l.3464), and TI's PDK reads its IMAP there (sciclient_soc_V6
 *   gRmIaInstances: imap 0x28560000, sevt_offset 16384, n_sevt 1536):
 *   mapped; no UNMAP (MMIO 3 unmapped).
 * - NAVSS0_MODSS_INTA_0/1 (310, 311; sheets 186, 187):
 *   REVISION
 *   66961101h, INTCAP 00400400h (64 VINTs, 1024 events), AUXCAP 0; CFG
 *   0x30800000/0x30801000, IMAP 0x30900000/0x30908000, INTR
 *   0x33C00000/0x33C40000; no map or counter regions.
 * Event bases and counts: TI's PDK gRmIaInstances (sevt_offset 16384,
 * 20480, 22528; the main INTA 0), matching the TISCI RM ranges. VINT outputs (appendix
 * 001-interrupts-inputs.csv l.3594-3721 and the MCU router rows): MCU
 * INTA v -> MCU_NAVSS0_INTR_ROUTER_0 input v; MODSS_INTA_1 v -> NAVSS0
 * router input 256 + v, MODSS_INTA_0 v -> 320 + v. No event source of
 * theirs is modelled (the MCU rings go to 321, the dtb's msi-parent).
 * The 64K aliases (MMIO 8): MODSS 0x4A3C000000 and 0x4A3C400000 (l.1349,
 * 1350); the VIRT_ALIAS copies: ti_j784s4_navss_virt_alias().
 */
/*
 * NAVSS0_VIRT_ALIAS_0 .. _15 (TRM memory map, 03-2-memory-maps.md
 * l.1364-2921: e.g. NAVSS0_VIRT_ALIAS_0_UDMASS_INTA0_CFG_IMAP 0x4B00940000,
 * _1_ 0x4B10940000, ... _15_MODSS_INTA0_CFG 0x4BF0800000; sheets 186,
 * 187, 213 and 168 VIRT_ALIAS_n rows with the same registers and resets):
 * 16 copies of main NAVSS regions (the INTAs and router; the CPTS, the
 * mailbox clusters and the spinlock use it too) at 0x4B00000000 +
 * 0x10000000 n + (address - 0x30000000). The same registers (aliases of
 * the device's regions); the isolation a hypervisor would get from them
 * (TI's NAVSS PVU/firewalls) is not modelled.
 */
static void ti_j784s4_navss_virt_alias(TIJ784S4State *s, MemoryRegion *mr,
                                       hwaddr base, const char *name)
{
    for (int n = 0; n < 16; n++) {
        MemoryRegion *a = g_new0(MemoryRegion, 1);
        g_autofree char *an = g_strdup_printf("%s-virt-alias%d", name, n);

        memory_region_init_alias(a, OBJECT(s), an, mr, 0,
                                 memory_region_size(mr));
        memory_region_add_subregion_overlap(get_system_memory(),
                                            0x4b00000000ULL +
                                            0x10000000ULL * n +
                                            (base - 0x30000000), a, 1);
    }
}

/*
 * MAIN NAVSS0's MODSS (the two timer managers, the CPTS, the two MODSS
 * INTAs), VirtSS (PVU0/1) and NBSS are on MAIN PSC0 LPSC 0,
 * LPSC_main_alwayson, whose module reset is that of all of MAIN NAVSS
 * (TRM SPRUJ52E 5.3.2 Table 5-28, psc_mod_mnlp_main_alwayson_rst:
 * MAIN_NAVSS_0 modss_rst / nbss_rst / virtss_rst mod_g_rst_n; 10.2.1.1
 * lists the members of each subsystem). The PSC's "lpsc-rst" pulse of
 * LPSC 0 (a GO into SwRstDisable or SyncReset) resets these blocks as the
 * SoC reset does. The proxies and the interrupt router are not reset by
 * it (not modelled).
 */
/* HW-VERIFY(power): a GO that takes MAIN PSC0 LPSC 0 (LPSC_main_alwayson) to SwRstDisable resets NAVSS0's timer managers, CPTS, MODSS INTAs, PVUs and north bridges; TI: TRM SPRUJ52E Table 5-28 (LPSC 0 drives MAIN_NAVSS_0 modss, nbss and virtss mod_g_rst_n), 10.2.1.1 (the members of MODSS, VirtSS, NBSS), silent on which registers each reset reaches; check: with JTAG on an MCU R5F only, write SETUP_0_0 (0x32200000) = 100, CPTS INT_ENABLE (0x310D0028) = 1, PVU0 DESTINATION_ID (0x30F80104) = 0x5A, then MDCTL_0 0x00400A00 = 0, PTCMD 0x00400120 = 1, MDCTL_0 = 3, PTCMD = 1: all three reading 0 again means the model is right */
#define J784S4_NAVSS_MODSS_LPSC 0

static void ti_j784s4_modss_lpsc_rst(void *opaque, int line, int level)
{
    TIJ784S4State *s = opaque;

    if (!level) {
        return;
    }
    for (int i = 0; i < 2; i++) {
        device_cold_reset(DEVICE(&s->timermgr[i]));
        if (s->pvu[i]) {
            device_cold_reset(s->pvu[i]);
        }
        if (s->etl_inta[2 + i]) {
            device_cold_reset(s->etl_inta[2 + i]);
        }
    }
    if (s->main_cpts) {
        device_cold_reset(s->main_cpts);
    }
    device_cold_reset(DEVICE(&s->nbss));
}

static bool ti_j784s4_connect_modss_lpsc(TIJ784S4State *s, Error **errp)
{
    return ti_j784s4_irq_add_sink(s, DEVICE(&s->main_psc), "lpsc-rst",
                                  J784S4_NAVSS_MODSS_LPSC,
                                  qemu_allocate_irq(ti_j784s4_modss_lpsc_rst,
                                                    s, 0),
                                  "modss-lpsc", errp);
}

/*
 * NAVSS0_TIMERMGR_0/1 (TISCI 317, 318; hw/timer/ti-k3-timermgr.c). TRM
 * memory map: CFG_CONFIG 0x30E80000/0x30E81000 (512 B), CFG_OES
 * 0x30F00000/0x30F01000 (4 KB), CFG_TIMERS 0x32200000/0x32240000 (256
 * KB), ALIAS64K_TIMERMGRn_CFG_TIMERS 0x4A22000000/0x4A22400000 (4 MB) and
 * the VIRT_ALIAS_0-15 copies of the first three. Events: TIMER_MGR0 ->
 * MODSS_INTA0, TIMER_MGR1 -> MODSS_INTA1 (TRM 10.2.7.1.3 Table 10-138).
 */
static bool ti_j784s4_realize_timermgr(TIJ784S4State *s, Error **errp)
{
    static const hwaddr base[2][3] = {
        { 0x30e80000, 0x30f00000, 0x32200000 },
        { 0x30e81000, 0x30f01000, 0x32240000 },
    };
    static const hwaddr alias64k[2] = { 0x4a22000000ULL, 0x4a22400000ULL };

    for (int i = 0; i < 2; i++) {
        DeviceState *dev = DEVICE(&s->timermgr[i]);
        MemoryRegion *timers;

        qdev_prop_set_uint16(dev, "tisci-dev-id", 317 + i);
        object_property_set_link(OBJECT(dev), "inta",
                                 OBJECT(s->etl_inta[2 + i]), &error_abort);
        if (!sysbus_realize(SYS_BUS_DEVICE(dev), errp)) {
            return false;
        }
        for (int r = 0; r < 3; r++) {
            g_autofree char *n = g_strdup_printf("timermgr%d-mmio%d", i, r);

            sysbus_mmio_map_overlap(SYS_BUS_DEVICE(dev), r, base[i][r], 1);
            ti_j784s4_navss_virt_alias(s, sysbus_mmio_get_region(
                                           SYS_BUS_DEVICE(dev), r),
                                       base[i][r], n);
        }
        /* HW-VERIFY(timermgr): ALIAS64K_TIMERMGRn_CFG_TIMERS (4 MB) shows timer page p (4 KB, timers 16p-16p+15) at alias base + p * 64 KB (the rest of each 64 KB is left to the unmodelled-region layer); TI: the workbook lists the ALIAS64K SETUP/CONTROL_j_k rows at 0x4A22000000 + "formula" and the TRM map gives the 4 MB region, the stride is the model's reading (4 MB / 64 pages); check: on an EVM write SETUP_1_0 at 0x32201000 = 0x1234 and read 0x4A22010000: 0x1234 means the model is right */
        timers = sysbus_mmio_get_region(SYS_BUS_DEVICE(dev), 2);
        for (int p = 0; p < TI_K3_TIMERMGR_TIMERS_SIZE /
                            TI_K3_TIMERMGR_PAGE_SIZE; p++) {
            MemoryRegion *a = g_new0(MemoryRegion, 1);
            g_autofree char *n = g_strdup_printf("timermgr%d-alias64k-%d",
                                                 i, p);

            memory_region_init_alias(a, OBJECT(s), n, timers,
                                     p * TI_K3_TIMERMGR_PAGE_SIZE,
                                     TI_K3_TIMERMGR_PAGE_SIZE);
            memory_region_add_subregion_overlap(get_system_memory(),
                                                alias64k[i] + p * 0x10000ULL,
                                                a, 1);
        }
    }
    return true;
}

static bool ti_j784s4_realize_intas(TIJ784S4State *s, Error **errp)
{
    static const struct {
        const char *name;
        uint16_t dev_id;
        uint32_t revision, vints, events, base;
        uint32_t gevi, levi, mevi;
        int router;
        unsigned first_input;
        hwaddr mmio[10];        /* 0: not mapped */
    } ia[] = {
        { "mcu-inta", 331, 0x66969900, 256, 1536, 16384, 0x100, 0xc, 0x80,
          TI_J784S4_INTR_MCU_NAVSS, 0,
          { 0x2a700000, 0x283c0000, 0x28560000, 0, 0x28480000, 0x28570000,
            0x28580000, 0x2a600000 } },
        { "modss-inta0", 310, 0x66961101, 64, 1024, 20480, 0, 0, 0,
          TI_J784S4_INTR_NAVSS, 320,
          { 0x33c00000, 0x30800000, 0x30900000,
            [8] = 0x4a3c000000ULL } },
        { "modss-inta1", 311, 0x66961101, 64, 1024, 22528, 0, 0, 0,
          TI_J784S4_INTR_NAVSS, 256,
          { 0x33c40000, 0x30801000, 0x30908000,
            [8] = 0x4a3c400000ULL } },
    };

    for (int i = 0; i < ARRAY_SIZE(ia); i++) {
        DeviceState *dev = qdev_new(TYPE_TI_K3_INTA);
        g_autofree char *link = g_strdup_printf("inta%d", i + 1);

        object_property_add_child(OBJECT(s), ia[i].name, OBJECT(dev));
        qdev_prop_set_uint16(dev, "tisci-dev-id", ia[i].dev_id);
        qdev_prop_set_uint32(dev, "revision", ia[i].revision);
        qdev_prop_set_uint32(dev, "num-vints", ia[i].vints);
        qdev_prop_set_uint32(dev, "num-events", ia[i].events);
        qdev_prop_set_uint32(dev, "event-base", ia[i].base);
        qdev_prop_set_uint32(dev, "num-gevi", ia[i].gevi);
        qdev_prop_set_uint32(dev, "num-levi", ia[i].levi);
        qdev_prop_set_uint32(dev, "num-mevi", ia[i].mevi);
        qdev_prop_set_uint32(dev, "num-unmap", 0);
        qdev_prop_set_bit(dev, "map-irqmode", false);
        if (ia[i].dev_id == 331) {
            /* TISCI 12.02.03 J784S4 Global Events: MCU MEVT, GEVT */
            qdev_prop_set_uint32(dev, "mevt-base", 34816);
            qdev_prop_set_uint32(dev, "gevt-base", 39936);
        }
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), errp)) {
            return false;
        }
        s->etl_inta[i + 1] = dev;
        for (int r = 0; r < ARRAY_SIZE(ia[i].mmio); r++) {
            if (ia[i].mmio[r]) {
                sysbus_mmio_map_overlap(SYS_BUS_DEVICE(dev), r,
                                        ia[i].mmio[r], 1);
            }
        }
        for (int v = 0; v < ia[i].vints; v++) {
            qdev_connect_gpio_out(dev, v,
                                  ti_j784s4_intr_input(s, ia[i].router,
                                                       ia[i].first_input + v));
        }
        object_property_set_link(OBJECT(&s->dmsc), link, OBJECT(dev),
                                 &error_abort);
        if (ia[i].dev_id == 331) {
            /* MCU_NAVSS0_SEC_PROXY0's threshold and error events */
            ti_sec_proxy_set_inta(&s->sec_proxy_mcu, TI_K3_INTA(dev));
        }
        if (ia[i].dev_id != 331) {
            for (int r = 0; r < 3; r++) {
                g_autofree char *n = g_strdup_printf("%s-mmio%d", ia[i].name,
                                                     r);

                ti_j784s4_navss_virt_alias(s, sysbus_mmio_get_region(
                                               SYS_BUS_DEVICE(dev), r),
                                           ia[i].mmio[r], n);
            }
        }
    }
    /* the main INTA and the NAVSS router: their VIRT_ALIAS copies too */
    {
        static const hwaddr main_inta[8] = {
            0x33d00000, 0x30802000, 0x30940000, 0x30880000, 0x31040000,
            0x31100000, 0x31110000, 0x33800000,
        };

        for (int r = 0; r < 8; r++) {
            g_autofree char *n = g_strdup_printf("main-inta-mmio%d", r);

            ti_j784s4_navss_virt_alias(s, sysbus_mmio_get_region(
                                           SYS_BUS_DEVICE(s->inta), r),
                                       main_inta[r], n);
        }
        ti_j784s4_navss_virt_alias(s, sysbus_mmio_get_region(
                                       SYS_BUS_DEVICE(
                                           &s->intr[TI_J784S4_INTR_NAVSS]), 0),
                                   j784s4_intr[TI_J784S4_INTR_NAVSS].base,
                                   "navss-intr");
    }
    return true;
}

/*
 * The MCU NAVSS (bus@28380000, TISCI 323): its ring accelerator (TISCI
 * 328) and UDMAP (329), second instances of the main NAVSS's models.
 * Addresses: TI's dtb (k3-j784s4-evm.dtb, SDK 11.02.02.05),
 * ringacc@2b800000 (rt, fifos, proxy_gcfg, proxy_target, cfg, 286 rings)
 * and dma-controller@285c0000 (gcfg, rchanrt, tchanrt, 0x40000 each; the
 * tchan, rchan and rflow regions are firmware-only and stay
 * unimplemented); the ring accelerator's GCFG at 0x285d0000 from the
 * register spreadsheet (sheet 200_MCU_NAVSS0_RINGACC0). Resets, measured
 * in J784S4_Registers_Public_20250808.xlsx: ring accelerator REVISION
 * 0x663CF100 (sheet 200), proxy PID 0x66349100 and CONFIG 0x40 (sheet
 * 192_MCU_NAVSS0_PROXY0, the model's defaults); UDMAP REVISION
 * 0x4E5A4A02, CAP0 0xB800F, CAP1 0, CAP2 0x00C00030 (48 tchans, 48
 * rchans), CAP3 0x8060 (96 rflows), PERF_CTRL 0x40, PSIL_TO 0x400,
 * RFLOWFWOES 0xFFFF (sheet 208_MCU_NAVSS0_UDMAP_0). Both have the main
 * NAVSS INTA (321) as msi-parent in the dtb, so the MCU rings' events go
 * to it (inferred: no MCU INTA 331 in the path; Linux's ti_sci_inta_msi
 * allocates from 321's ranges). PSI-L thread base 0x6000: TI 11.02.18
 * k3-udma.c, j721e_mcu_data.psil_base (measured in the source). Runs
 * after ti_j784s4_realize_navss(): it needs the main INTA.
 */
static bool ti_j784s4_realize_mcu_navss(TIJ784S4State *s, Error **errp)
{
    static const hwaddr ra_base[] = {
        0x2b800000, 0x2b000000, 0x28590000, 0x2a500000, 0x28440000, 0x285d0000,
        0x285a0000,     /* proxy buffer, sheet 192 NAVSS_PROXY0_PROXY_CFG_BUF */
        0x2a280000,     /* monitors, MCU_NAVSS0_UDMASS_RINGACC0_CFG_MON */
        0x2a580000,     /* PROXY_EVT_REG_j, sheet 192 PROXY0_BUF_CFG */
        0x45820000,     /* ISC, MCU_NAVSS0_UDMASS_RINGACC0_ISC */
    };
    static const hwaddr udmap_base[] = { 0x285c0000, 0x2a800000, 0x2aa00000,
                                         0x284a0000, 0x284c0000, 0x28400000 };
    DeviceState *ra = qdev_new(TYPE_TI_K3_RINGACC);
    DeviceState *ud = qdev_new(TYPE_TI_K3_UDMAP);

    object_property_add_child(OBJECT(s), "mcu-ringacc", OBJECT(ra));
    qdev_prop_set_uint32(ra, "num-rings", 286);
    qdev_prop_set_uint16(ra, "tisci-dev-id", 328);
    /* RINGACC0.DST, TRM Table 5-75 and the appendix's Route ID sheet */
    qdev_prop_set_uint16(ra, "route-id", 3624);
    qdev_prop_set_string(ra, "route-name", "MCU_NAVSS0_RINGACC0 RINGACC0_DST");
    qdev_prop_set_uint32(ra, "revision", 0x663cf100);
    /*
     * The "inta" link is the fallback only: the SoC's ring event route
     * (ti_j784s4_ring_route(), set in ti_j784s4_event_fabric()) gives each
     * event to the INTA whose range holds it.
     */
    /* HW-VERIFY(dma): the ring events of the MCU NAVSS ring accelerator (and the MCU UDMAP's events) with event numbers of the main INTA's range (Linux's) are delivered to the main NAVSS0_UDMASS_INTA_0 (TISCI 321, status at 0x33D00000), not to MCU_NAVSS0_UDMASS_INTA_0 (331, status at 0x2A700000); TI: not established in this pass for the TRM; TI's Linux dtsi gives mcu_ringacc and mcu_udmap msi-parent = main_udmass_inta and ti_sci_inta_msi allocates their events from 321's ranges; check: boot TI Linux with the MCU CPSW2G up (it runs on mcu_udmap), find its ring interrupts' VINT v in /proc/interrupts and the INTA debug output, and under traffic read STATUS_SET at 0x33D00010 + v*0x1000: bits toggling there, and all of 0x2A700010 + n*0x1000 staying 0, means the model is right */
    object_property_set_link(OBJECT(ra), "inta", OBJECT(s->inta),
                             &error_abort);
    /*
     * MCU_NAVSS0_UDMASS_MSRAM0/1 (TRM SPRUJ52E 10.2.4.1.3, Table 10-118:
     * depth 3594 and 4096 words of 64 bits at 0x28000000 and 0x28010000,
     * "accessible only from the ring accelerator (DST port)"): RAM in the
     * MCU ring accelerator's own view of the bus (its "dst-memory": system
     * memory with the two MSRAMs above it), not in the system address
     * space, so a CPU or another DMA finds the hole Table 2-1 leaves there
     * (it lists no MCU MSRAM). The main NAVSS0_MSRAM0 stays on the bus
     * (above: Table 2-1 lists it and TI's Linux uses it).
     */
    /* HW-VERIFY(dma): MCU_NAVSS0_UDMASS_MSRAM0 (0x28000000, 7050h bytes) and MSRAM1 (0x28010000, 8000h bytes) are reached only by the MCU ring accelerator's ring memory accesses, and a CPU access there is a hole; TI: TRM Table 10-118 depth 3594 and 4096 x 64 bits, "accessible only from the ring accelerator (DST port)", while the appendix firewall sheet gives MCU_NAVSS0_MSRAM_0 MSRAM0_SLV_RAM 0x28000000-0x28007FFF (firewall 6269) and MSRAM_1 0x28010000-0x28017FFF (6270) and Table 2-1 lists neither; check: from U-Boot on the EVM md.l 0x28000000 1 and md.l 0x28010000 1 (an abort or MCU_CBASS0_ERR log means the model is right, data means the MSRAMs are on the bus), then an MCU ring (TISCI RM_RING_CFG, base 0x28000000, message mode, 4-byte elements), mw.l 0x2B0003FC + r*0x1000 0x11223344 and md.l 0x2B0001FC + r*0x1000 1 (0x11223344 back), and the same with base 0x28007050 (0 back if MSRAM0 ends at 7050h) */
    memory_region_init(&s->mcu_ringacc_dst, OBJECT(s),
                       "j784s4.mcu-ringacc-dst", UINT64_MAX);
    memory_region_init_alias(&s->mcu_ringacc_dst_sys, OBJECT(s),
                             "j784s4.mcu-ringacc-dst-sys", get_system_memory(),
                             0, UINT64_MAX);
    memory_region_add_subregion_overlap(&s->mcu_ringacc_dst, 0,
                                        &s->mcu_ringacc_dst_sys, 0);
    for (int i = 0; i < 2; i++) {
        static const struct {
            const char *name;
            hwaddr base;
            uint64_t size;
        } msram[2] = {
            { "j784s4.mcu-navss-msram0", 0x28000000, 3594 * 8 },
            { "j784s4.mcu-navss-msram1", 0x28010000, 4096 * 8 },
        };

        if (!memory_region_init_ram(&s->mcu_navss_msram[i], OBJECT(s),
                                    msram[i].name, msram[i].size, errp)) {
            return false;
        }
        memory_region_add_subregion_overlap(&s->mcu_ringacc_dst,
                                            msram[i].base,
                                            &s->mcu_navss_msram[i], 1);
    }
    object_property_set_link(OBJECT(ra), "dst-memory",
                             OBJECT(&s->mcu_ringacc_dst), &error_abort);
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(ra), errp)) {
        return false;
    }
    for (int i = 0; i < ARRAY_SIZE(ra_base); i++) {
        sysbus_mmio_map(SYS_BUS_DEVICE(ra), i, ra_base[i]);
    }
    s->mcu_ringacc = ra;
    /* the MCU proxy's target bursts reach its FIFOS (TRM 10.2.6.2.1.1) */
    ti_sec_proxy_set_target_ring(&s->sec_proxy_mcu, TI_K3_RINGACC(ra),
                                 0x2b000000);

    object_property_add_child(OBJECT(s), "mcu-udmap", OBJECT(ud));
    qdev_prop_set_uint32(ud, "tisci-dev-id", 329);
    qdev_prop_set_uint32(ud, "navss-dev-id", 323);
    qdev_prop_set_uint32(ud, "ringacc-dev-id", 328);
    qdev_prop_set_uint32(ud, "psil-base", 0x6000);
    /* UDMA0.UMEMR / UMEMW, TRM Table 5-75 (the port choice: udmap.c) */
    qdev_prop_set_uint16(ud, "route-id-rd", 3587);
    qdev_prop_set_uint16(ud, "route-id-wr", 3586);
    qdev_prop_set_string(ud, "route-name", "MCU_NAVSS0_UDMAP_0");
    qdev_prop_set_uint32(ud, "revision", 0x4e5a4a02);
    qdev_prop_set_uint32(ud, "cap0", 0x000b800f);
    qdev_prop_set_uint32(ud, "cap1", 0);
    qdev_prop_set_uint32(ud, "cap2", 0x00c00030);
    qdev_prop_set_uint32(ud, "cap3", 0x00008060);
    qdev_prop_set_uint32(ud, "rchanrt-size", 0x40000);
    qdev_prop_set_uint32(ud, "tchanrt-size", 0x40000);
    /* tchan, rchan, rflow windows (dtb); TFIFO_DEPTH_j 400h (sheet 208) */
    qdev_prop_set_uint32(ud, "tchan-size", 0x4000);
    qdev_prop_set_uint32(ud, "rchan-size", 0x4000);
    qdev_prop_set_uint32(ud, "rflow-size", 0x2000);
    qdev_prop_set_uint32(ud, "tfifo-depth", 0x400);
    object_property_set_link(OBJECT(ud), "ringacc", OBJECT(ra), &error_abort);
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(ud), errp)) {
        return false;
    }
    for (int i = 0; i < ARRAY_SIZE(udmap_base); i++) {
        sysbus_mmio_map(SYS_BUS_DEVICE(ud), i, udmap_base[i]);
    }
    s->mcu_udmap = TI_K3_UDMAP(ud);

    object_property_set_link(OBJECT(&s->dmsc), "ringacc1", OBJECT(ra),
                             &error_abort);
    object_property_set_link(OBJECT(&s->dmsc), "udmap1", OBJECT(ud),
                             &error_abort);
    return true;
}

/* One secure proxy of the MCU domain, its regions at the given bases. */
/*
 * The three secure proxies' thread allocation and the TISCI hosts, as TI's
 * TISCI 12.02.03 J784S4 pages give them (sec_proxy.html, "Thread Allocation
 * per Secure Proxy"; hosts.html): generated by
 * scripts/ti-j784s4-gen-secproxy.py. Proxy 0 NAVSS0_SEC_PROXY_0, 1
 * MCU_NAVSS0_SEC_PROXY0, 2 MCU_SA3_SS0_SEC_PROXY_0.
 */
typedef struct J784S4SecProxyThread {
    uint8_t proxy;
    uint16_t thread;
    bool read;          /* "read": firmware to host */
    uint8_t msgs;       /* "Number of Messages" */
    const char *host;
    const char *func;   /* "Host Function" */
} J784S4SecProxyThread;

typedef struct J784S4TisciHost {
    uint8_t id;
    const char *name;
    bool secure;        /* "Security Status" Secure */
} J784S4TisciHost;

#include "ti-j784s4-secproxy.c.inc"

static const J784S4SecProxyThread *ti_j784s4_sp_thread(int proxy,
                                                       const char *host,
                                                       const char *func)
{
    for (size_t i = 0; i < ARRAY_SIZE(j784s4_sp_threads); i++) {
        const J784S4SecProxyThread *t = &j784s4_sp_threads[i];

        if (t->proxy == proxy && !strcmp(t->host, host) &&
            !strcmp(t->func, func)) {
            return t;
        }
    }
    return NULL;
}

static const J784S4TisciHost *ti_j784s4_tisci_host(const char *name)
{
    for (size_t i = 0; i < ARRAY_SIZE(j784s4_tisci_hosts); i++) {
        if (!strcmp(j784s4_tisci_hosts[i].name, name)) {
            return &j784s4_tisci_hosts[i];
        }
    }
    return NULL;
}

/*
 * Set proxy @proxy's "read-thread-depths", "read-thread-sources",
 * "write-threads" and "write-thread-credits" on @dev from TI's table and
 * return its read threads, for "read-threads". @extra_read >= 0: one more
 * read thread outside TI's runtime table (the SA3 proxy's thread 5, TI
 * U-Boot 11.02.18 k3-j784s4-r5.dtsi "boot_notify", which TIFS uses at
 * boot), SEC_PROXY_READ_DEPTH_DEFAULT deep. A host's notify and response
 * threads carry, as source thread, the DM's write thread the table names
 * "nonsec_<host>_notify_tx" / "_response_tx" on the same proxy; the
 * secure hosts' (TIFS's) have no such row: 0.
 */
static QList *ti_j784s4_sp_threads(DeviceState *dev, int proxy,
                                   int extra_read)
{
    QList *rd = qlist_new(), *dp = qlist_new(), *src = qlist_new();
    QList *wr = qlist_new(), *cr = qlist_new();

    for (size_t i = 0; i < ARRAY_SIZE(j784s4_sp_threads); i++) {
        const J784S4SecProxyThread *t = &j784s4_sp_threads[i];

        if (t->proxy != proxy) {
            continue;
        }
        if (t->read) {
            g_autofree char *f = g_strdup_printf("nonsec_%s_%s_tx", t->host,
                                                 t->func);
            const J784S4SecProxyThread *s = ti_j784s4_sp_thread(proxy, "DM",
                                                                f);

            qlist_append_int(rd, t->thread);
            qlist_append_int(dp, t->msgs);
            qlist_append_int(src, s ? s->thread : 0);
        } else {
            qlist_append_int(wr, t->thread);
            qlist_append_int(cr, t->msgs);
        }
    }
    if (extra_read >= 0) {
        qlist_append_int(rd, extra_read);
        qlist_append_int(dp, SEC_PROXY_READ_DEPTH_DEFAULT);
        qlist_append_int(src, 0);
    }
    qdev_prop_set_array(dev, "read-thread-depths", dp);
    qdev_prop_set_array(dev, "read-thread-sources", src);
    qdev_prop_set_array(dev, "write-threads", wr);
    qdev_prop_set_array(dev, "write-thread-credits", cr);
    return rd;
}

/*
 * The DMSC's clients, one per host write thread the firmware serves:
 * every host's high_priority and low_priority write threads on the main
 * and MCU NAVSS proxies, answered on that host's response thread (TI PDK
 * Sciclient and Linux ti_sci.c: a request on either, its answer on the
 * response thread), queue depth its Number of Messages, the host checked
 * against the header. DM, TIFS2DM (the DM's own threads: the model is the
 * DM) are left out; DM2TIFS (the DM's requests to TIFS) is served,
 * and its notify_resp thread (24), on which TI's PDK DM forwards a
 * request with the requester's host in the header (TISCI_SEC_PROXY_
 * DM2TIFS_WRITE_NOTIFY_RESP_THREAD_ID; PDK sciclient.c l.612-640), as a
 * client of any host, answered on DM2TIFS's response thread (21). A
 * Secure host (hosts.html) frames with the secure header word (TF-A,
 * OP-TEE, TI's R5 SPL; measured: without it TF-A read type 0 and timed
 * out). Only MCU_0_R5_1, the boot host (TI's R5 SPL, U-Boot
 * k3_sysctrler_start()), gets the BOOT_NOTIFICATION, on the SA3 proxy.
 */
static void ti_j784s4_tisci_clients(TIJ784S4State *s)
{
    QList *rx = qlist_new(), *tx = qlist_new(), *proxies = qlist_new();
    QList *hosts = qlist_new(), *flags = qlist_new(), *depths = qlist_new();

    for (size_t i = 0; i < ARRAY_SIZE(j784s4_sp_threads); i++) {
        const J784S4SecProxyThread *t = &j784s4_sp_threads[i];
        const J784S4SecProxyThread *resp;
        const J784S4TisciHost *h;

        bool forward;

        forward = !strcmp(t->host, "DM2TIFS") &&
                  !strcmp(t->func, "notify_resp");
        if (t->proxy > 1 || t->read ||
            (strcmp(t->func, "high_priority") &&
             strcmp(t->func, "low_priority") && !forward) ||
            !strcmp(t->host, "DM") || !strcmp(t->host, "TIFS2DM")) {
            continue;
        }
        resp = ti_j784s4_sp_thread(t->proxy, t->host, "response");
        h = ti_j784s4_tisci_host(t->host);
        assert(resp && h && t->msgs <= TI_DMSC_QUEUE_MAX);
        qlist_append_int(rx, t->thread);
        qlist_append_int(tx, resp->thread);
        qlist_append_int(proxies, t->proxy);
        /* HW-VERIFY(tisci): a request the DM forwards on DM2TIFS's notify_resp thread (MCU proxy thread 24) is served for the host its header names (the DM's own MCU_0_R5_0/1 or the client the DM's sciserver serves), with no check of that host against DM2TIFS (250), secure framing, answered on DM2TIFS's response thread 21; TI: silent in the TISCI pages held (sec_proxy.html lists the thread only); TI PDK 11.02.02.10 sciclient.c Sciclient_serviceGetThreadIds() l.612-640 and Sciclient_servicePrepareHeader() l.714-721 ("If the message is to be forwarded, do not override the host id already present in the header"), sciclient_direct.c l.540-547 ("to retain the host id information"); check: on an EVM run a PDK UDMA example on mcu1_0 as the DM (udma_memcpy_testapp_freertos_mcu1_0): it passes past Udma_init only if TIFS answers on thread 21 */
        qlist_append_int(hosts, forward ? 0 : h->id);
        qlist_append_int(flags, (h->secure ? TI_DMSC_RX_SECURE : 0) |
                         (forward ? TI_DMSC_RX_FORWARD : 0) |
                         (t->proxy == 1 && !strcmp(t->host, "MCU_0_R5_1") ?
                          0 : TI_DMSC_RX_QUIET));
        qlist_append_int(depths, t->msgs);
    }
    qdev_prop_set_array(DEVICE(&s->dmsc), "rx-threads", rx);
    qdev_prop_set_array(DEVICE(&s->dmsc), "tx-threads", tx);
    qdev_prop_set_array(DEVICE(&s->dmsc), "rx-thread-proxies", proxies);
    qdev_prop_set_array(DEVICE(&s->dmsc), "rx-thread-hosts", hosts);
    qdev_prop_set_array(DEVICE(&s->dmsc), "rx-thread-flags", flags);
    qdev_prop_set_array(DEVICE(&s->dmsc), "rx-thread-depths", depths);
}

static bool ti_j784s4_realize_sec_proxy(TISecProxyState *sp, uint32_t threads,
                                        uint64_t region, QList *read_threads,
                                        hwaddr scfg, hwaddr rt, hwaddr target,
                                        Error **errp)
{
    DeviceState *dev = DEVICE(sp);
    SysBusDevice *sbd = SYS_BUS_DEVICE(sp);
    MemoryRegion *sysmem = get_system_memory();

    qdev_prop_set_uint32(dev, "num-threads", threads);
    qdev_prop_set_uint64(dev, "region-size", region);
    qdev_prop_set_array(dev, "read-threads", read_threads);
    if (!sysbus_realize(sbd, errp)) {
        return false;
    }
    /*
     * Their interrupts go to the MCU R5F's VIM (sec_proxy.html), not
     * modelled: unconnected; U-Boot polls. The MCU proxy's MMRS is mapped
     * by the caller; the SA3 proxy's is unmapped.
     */
    memory_region_add_subregion(sysmem, scfg, sysbus_mmio_get_region(sbd, 1));
    memory_region_add_subregion(sysmem, rt, sysbus_mmio_get_region(sbd, 2));
    memory_region_add_subregion(sysmem, target,
                                sysbus_mmio_get_region(sbd, 3));
    return true;
}

/*
 * The MCU NAVSS and SA3 secure proxies, in the SoC map (so in both the
 * A72s' and the R5's view), and their links to the DMSC. The boot
 * notification only on the R5 boot path: the A72 paths are unchanged.
 */
static bool ti_j784s4_realize_mcu_sec_proxies(TIJ784S4State *s, Error **errp)
{
    QList *mcu_read = ti_j784s4_sp_threads(DEVICE(&s->sec_proxy_mcu), 1, -1);
    QList *sa3_read = ti_j784s4_sp_threads(DEVICE(&s->sec_proxy_sa3), 2,
                                           J784S4_SA3_BOOT_NOTIFY_THREAD);

    qdev_prop_set_uint32(DEVICE(&s->sec_proxy_mcu), "mmrs-pid",
                         J784S4_MCU_SEC_PROXY_PID);
    qdev_prop_set_uint32(DEVICE(&s->sec_proxy_mcu), "mmrs-config",
                         J784S4_MCU_SEC_PROXY_CONFIG);
    /* SCFG TARGET_L reset, workbook sheet 203 l.65-66 */
    qdev_prop_set_uint32(DEVICE(&s->sec_proxy_mcu), "scfg-target-l",
                         0x2b100000);
    if (!ti_j784s4_realize_sec_proxy(&s->sec_proxy_mcu,
                                     J784S4_MCU_SEC_PROXY_THREADS,
                                     J784S4_MCU_SEC_PROXY_REGION, mcu_read,
                                     J784S4_MCU_SEC_PROXY_SCFG,
                                     J784S4_MCU_SEC_PROXY_RT,
                                     J784S4_MCU_SEC_PROXY_TARGET, errp) ||
        !ti_j784s4_realize_sec_proxy(&s->sec_proxy_sa3,
                                     J784S4_SA3_SEC_PROXY_THREADS,
                                     J784S4_SA3_SEC_PROXY_REGION, sa3_read,
                                     J784S4_SA3_SEC_PROXY_SCFG,
                                     J784S4_SA3_SEC_PROXY_RT,
                                     J784S4_SA3_SEC_PROXY_TARGET, errp)) {
        return false;
    }
    memory_region_add_subregion(get_system_memory(),
                                J784S4_MCU_SEC_PROXY_MMRS,
                                sysbus_mmio_get_region(
                                    SYS_BUS_DEVICE(&s->sec_proxy_mcu), 0));
    object_property_set_link(OBJECT(&s->dmsc), "sec-proxy-mcu",
                             OBJECT(&s->sec_proxy_mcu), &error_abort);
    if (s->r5_boot_notify) {
        object_property_set_link(OBJECT(&s->dmsc), "sec-proxy-boot",
                                 OBJECT(&s->sec_proxy_sa3), &error_abort);
        qdev_prop_set_uint16(DEVICE(&s->dmsc), "boot-notify-thread",
                             J784S4_SA3_BOOT_NOTIFY_THREAD);
    }
    return true;
}

/*
 * BCDMA CSI (TISCI 281), a register stub (docs/j784s4/blocks/camera/model.md):
 * its
 * regions over the unimplemented "main_bcdma_csi_gcfg", "bcdma_csi_*"
 * blocks; addresses from TRM SPRUJ52E 2.1.  Built before the DMSC, which
 * links it as "bcdma0" for its TISCI side (RM ranges, channel and ring
 * cfg, PSI-L, the unmapped events; hw/misc/ti-dmsc-navss.c).
 */
static bool ti_j784s4_realize_bcdma_csi(TIJ784S4State *s, Error **errp)
{
    static const hwaddr bc_base[TI_BCDMA_NUM_REGIONS] = {
        0x311a0000ULL, 0x35840000ULL, 0x35880000ULL, 0x35900000ULL,
        0x35c00000ULL, 0x35d00000ULL, 0x35e00000ULL,
    };
    DeviceState *b = qdev_new(TYPE_TI_J784S4_BCDMA_CSI);

    object_property_add_child(OBJECT(s), "bcdma-csi", OBJECT(b));
    /* its events: unmapped events into the main INTA (dtb msi-parent) */
    object_property_set_link(OBJECT(b), "inta", OBJECT(s->inta),
                             &error_abort);
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(b), errp)) {
        return false;
    }
    for (int i = 0; i < TI_BCDMA_NUM_REGIONS; i++) {
        sysbus_mmio_map(SYS_BUS_DEVICE(b), i, bc_base[i]);
        /* VIRT_ALIAS_0-15 (TRM 2.1 l.1407-; sheet 165 VIRT_ALIAS_n rows) */
        ti_j784s4_navss_virt_alias(s, sysbus_mmio_get_region(
                                       SYS_BUS_DEVICE(b), i),
                                   bc_base[i], "bcdma-csi");
    }
    /* NAVSS0_CRED (TRM 2.1 l.1053): the BCDMA's CRED rows of sheet 165 */
    sysbus_mmio_map(SYS_BUS_DEVICE(b), TI_BCDMA_CRED, 0x458e8000ULL);
    /* NAVSS0_ALIAS64K_BCDMA0_CFG_TCHAN .. _RINGRT (TRM 2.1 l.1354-1359) */
    for (int i = TI_BCDMA_A64K_FIRST; i < TI_BCDMA_NUM_MMIO; i++) {
        sysbus_mmio_map_overlap(SYS_BUS_DEVICE(b), i, 0x4a00000000ULL + 16 *
                                (bc_base[i - TI_BCDMA_A64K_FIRST + 1] -
                                 0x30000000), 1);
    }
    object_property_set_link(OBJECT(&s->dmsc), "bcdma0", OBJECT(b),
                             &error_abort);
    return true;
}

/*
 * NAVSS0_SEC_PROXY_0's ALIAS64K and VIRT_ALIAS_0-15 windows (the defines
 * above): views of the same proxy, forwarded by address
 * (ti_j784s4_navss_fwd()), so that the proxy's firewalls (4688, 4704:
 * TIFS writes RT and SCFG, everyone reads; hw/arm/ti-j784s4-fwl.c) hold
 * through every view. ALIAS64K puts thread j's 4 KB of RT, SCFG and
 * target data in 64 KB page j of each window, the SCFG's global
 * registers in page 0 below thread 0's (workbook: THREAD_CTL_j at
 * 1000h + formula, as in the base window). MCU_NAVSS0_SEC_PROXY0 has no
 * alias windows (workbook sheet 203, TRM Table 2-2).
 * HW-VERIFY(tisci): in NAVSS0_ALIAS64K_SEC_PROXY0_CFG_RT and _SRC_TARGET_DATA thread j's 4 KB window is at 64 KB * j, in _CFG_SCFG the global registers at 0 and thread j's THREAD_CTL/EVT_MAP/DST at 64 KB * j + 4 KB, and the rest of each 64 KB page reads 0; TI: the memory map gives the 32 MB windows (16x the 2 MB base ones) and the workbook only the offsets of thread 0 ("+ formula"; THREAD_CTL_j at 1000h); check: on the EVM from U-Boot md.l 0x3240B000 1 and md.l 0x4A240B0000 1 (A72_2's response thread 11 RT STATUS, same value), md.l 0x3280C000 1 and md.l 0x4A280B1000 1 (its THREAD_CTL, DIR set), md.l 0x4A28000008 1 (SCFG TARGET_L, 38300000h), md.l 0x4A240B1000 1 (0 expected)
 * HW-VERIFY(tisci): the ALIAS64K and VIRT_ALIAS_n views of the secure proxy are behind the same TIFS boot firewalls as the base windows (a host write to RT or SCFG through a view changes nothing); TI: TISCI 12.02.03 J784S4 Firewall Descriptions give firewalls 4688/4704 for the base addresses only, the alias windows have no firewall row; check: from U-Boot on the EVM mw.l 0x4A24C80004 5 (thread 200 THREAD_THR through ALIAS64K), then md.l 0x324C8004 1 (0 expected) and md.l 0x45B0A024 5 (a NAVSS0_MODSS_DMSC_GLB violation logged for 0x324C8004 or 0x4A24C80004)
 */
static void ti_j784s4_sec_proxy_aliases(TIJ784S4State *s)
{
    static const struct {
        const char *name;
        hwaddr base, a64k;
        uint64_t size;
        TIJ784S4NavssFwdLayout layout;
    } w[] = {
        { "sec-proxy-mmrs", J784S4_SEC_PROXY_MMRS, 0,
          J784S4_SEC_PROXY_MMRS_SIZE, TI_J784S4_NAVSS_FWD_FLAT },
        { "sec-proxy-rt", J784S4_SEC_PROXY_RT, J784S4_SEC_PROXY_A64K_RT,
          J784S4_SEC_PROXY_REGION, TI_J784S4_NAVSS_FWD_64K },
        { "sec-proxy-scfg", J784S4_SEC_PROXY_SCFG, J784S4_SEC_PROXY_A64K_SCFG,
          J784S4_SEC_PROXY_REGION, TI_J784S4_NAVSS_FWD_64K_SCFG },
        { "sec-proxy-target", J784S4_SEC_PROXY_TARGET,
          J784S4_SEC_PROXY_A64K_TARGET, J784S4_SEC_PROXY_REGION,
          TI_J784S4_NAVSS_FWD_64K },
    };
    MemoryRegion *sysmem = get_system_memory();

    for (int i = 0; i < ARRAY_SIZE(w); i++) {
        if (w[i].a64k) {
            g_autofree char *n = g_strdup_printf("%s-alias64k", w[i].name);

            ti_j784s4_navss_fwd(OBJECT(s), sysmem, w[i].a64k,
                                J784S4_SEC_PROXY_A64K_REGION, w[i].base,
                                w[i].size, w[i].layout, n);
        }
        for (int v = 0; v < 16; v++) {
            g_autofree char *n = g_strdup_printf("%s-virt-alias%d",
                                                 w[i].name, v);

            ti_j784s4_navss_fwd(OBJECT(s), sysmem,
                                0x4b00000000ULL + 0x10000000ULL * v +
                                (w[i].base - 0x30000000), w[i].size,
                                w[i].base, w[i].size,
                                TI_J784S4_NAVSS_FWD_FLAT, n);
        }
    }
}

static uint32_t ti_j784s4_hfosc0_hz(uint32_t mcu_bootmode);
static void j784s4_pll_pm_bcfg(void *opaque);

static bool ti_j784s4_realize_tisci(TIJ784S4State *s, Error **errp)
{
    DeviceState *spdev = DEVICE(&s->sec_proxy);
    SysBusDevice *spsbd = SYS_BUS_DEVICE(&s->sec_proxy);
    MemoryRegion *sysmem = get_system_memory();
    QList *read_threads;

    /* TI's thread allocation (TISCI sec_proxy.html, generated table) */
    read_threads = ti_j784s4_sp_threads(spdev, 0, -1);
    qdev_prop_set_uint32(spdev, "num-threads", J784S4_SEC_PROXY_THREADS);
    qdev_prop_set_uint64(spdev, "region-size", J784S4_SEC_PROXY_REGION);
    qdev_prop_set_array(spdev, "read-threads", read_threads);
    qdev_prop_set_uint32(spdev, "mmrs-pid", J784S4_SEC_PROXY_PID);
    qdev_prop_set_uint32(spdev, "mmrs-config", J784S4_SEC_PROXY_CONFIG);
    /* SCFG TARGET_L reset, workbook sheet 204 l.65 */
    qdev_prop_set_uint32(spdev, "scfg-target-l", 0x38300000);
    if (!sysbus_realize(spsbd, errp)) {
        return false;
    }
    sysbus_connect_irq(spsbd, 0, qdev_get_gpio_in(DEVICE(&s->gic),
                                                  J784S4_SEC_PROXY_SPI));
    memory_region_add_subregion(sysmem, J784S4_SEC_PROXY_MMRS,
                                sysbus_mmio_get_region(spsbd, 0));
    memory_region_add_subregion(sysmem, J784S4_SEC_PROXY_SCFG,
                                sysbus_mmio_get_region(spsbd, 1));
    memory_region_add_subregion(sysmem, J784S4_SEC_PROXY_RT,
                                sysbus_mmio_get_region(spsbd, 2));
    memory_region_add_subregion(sysmem, J784S4_SEC_PROXY_TARGET,
                                sysbus_mmio_get_region(spsbd, 3));
    /* NAVSS0_SEC_PROXY_0's alias windows */

    ti_j784s4_sec_proxy_aliases(s);

    object_property_set_link(OBJECT(&s->dmsc), "sec-proxy",
                             OBJECT(&s->sec_proxy), &error_abort);
    if (!ti_j784s4_realize_mcu_sec_proxies(s, errp)) {
        return false;
    }
    for (int i = 0; i < TI_J784S4_INTR_NUM; i++) {
        g_autofree char *name = g_strdup_printf("intr-router%d", i);

        object_property_set_link(OBJECT(&s->dmsc), name, OBJECT(&s->intr[i]),
                                 &error_abort);
    }
    qdev_prop_set_string(DEVICE(&s->dmsc), "soc", "j784s4");
    /* MCU R5FSS0 core 0 is CPU 8: its processor stays without effect. */
    qdev_prop_set_bit(DEVICE(&s->dmsc), "mcu-r5f0-cpu", s->mcu_r5f);
    /* booting A72 code with no R5 SPL: the DMSC sets the SPL's clocks */
    qdev_prop_set_bit(DEVICE(&s->dmsc), "spl-clocks", s->spl_standin);
    /* the PLLs' reference, the crystal the boot pins give (see above) */
    qdev_prop_set_uint32(DEVICE(&s->dmsc), "hfosc0-hz",
                         ti_j784s4_hfosc0_hz(s->mcu_bootmode));
    /* The R5 CPUs, in the DMSC's R5 table order: CPUs 8 to 8 + r5f_num. */
    /* the R5 vCPUs follow the A72s that exist (4 on J742S2) */
    qdev_prop_set_uint32(DEVICE(&s->dmsc), "r5-cpu-first", s->a72_num);
    qdev_prop_set_uint32(DEVICE(&s->dmsc), "r5-cpus", s->r5f_num);
    qdev_prop_set_uint32(DEVICE(&s->dmsc), "r5-lockstep-en",
                         s->r5_lockstep_en);
    /* the security board configuration: TI's ROM brings it from tiboot3
     * (the machine, ti_dmsc_set_rom_sec_bcfg()), a stand-in where QEMU
     * stands in for the boot chain, nothing on a bare machine */
    qdev_prop_set_bit(DEVICE(&s->dmsc), "sec-bcfg-standin",
                      s->sec_bcfg_standin);
    if (s->sec_fuse[4]) {
        qdev_prop_set_string(DEVICE(&s->dmsc), "soc-uid", s->sec_fuse[4]);
    }
    if (s->device_type != TI_DMSC_DEV_TYPE_GP) {
        qdev_prop_set_uint8(DEVICE(&s->dmsc), "device-type", s->device_type);
        if (s->smpkh) {
            qdev_prop_set_string(DEVICE(&s->dmsc), "smpkh", s->smpkh);
        }
        qdev_prop_set_bit(DEVICE(&s->dmsc), "smpkh-spki", s->smpkh_spki);
        qdev_prop_set_uint32(DEVICE(&s->dmsc), "swrev-sysfw", s->swrev_sysfw);
        qdev_prop_set_bit(DEVICE(&s->dmsc), "auth-strict", s->auth_strict);
        /* the OTP (GP: the DMSC registers no OTP service) */
        if (s->ext_otp) {
            qdev_prop_set_string(DEVICE(&s->dmsc), "ext-otp", s->ext_otp);
        }
        qdev_prop_set_uint32(DEVICE(&s->dmsc), "swrev-sbl", s->swrev_sbl);
        qdev_prop_set_uint32(DEVICE(&s->dmsc), "swrev-brdcfg",
                             s->swrev_brdcfg);
        if (s->keycnt != UINT32_MAX) {
            qdev_prop_set_int32(DEVICE(&s->dmsc), "keycnt", s->keycnt);
        }
        if (s->keyrev != UINT32_MAX) {
            qdev_prop_set_int32(DEVICE(&s->dmsc), "keyrev", s->keyrev);
        }
        for (int i = 0; i < TI_J784S4_SEC_FUSE_NUM; i++) {
            if (s->sec_fuse[i] && strcmp(ti_j784s4_sec_fuse_names[i],
                                         "soc-uid")) {
                qdev_prop_set_string(DEVICE(&s->dmsc),
                                     ti_j784s4_sec_fuse_names[i],
                                     s->sec_fuse[i]);
            }
        }
        if (s->mcu_r5f) {
            object_property_set_link(OBJECT(&s->dmsc), "auth-memory-mcu",
                                     OBJECT(&s->r5[0].view), &error_abort);
        }
    }
    ti_j784s4_tisci_clients(s);
    if (!qdev_realize(DEVICE(&s->dmsc), NULL, errp)) {
        return false;
    }
    /* The R5s' TCM auto-initialisation at power-on (ti-dmsc-proc.c). */
    qdev_init_gpio_in_named(DEVICE(s), ti_j784s4_r5_tcm_init, "r5-tcm-init",
                            TI_J784S4_R5F_NUM);
    for (int i = 0; i < s->r5f_num; i++) {
        qdev_connect_gpio_out_named(DEVICE(&s->dmsc), "r5-tcm-init", i,
                                    qdev_get_gpio_in_named(DEVICE(s),
                                                           "r5-tcm-init", i));
    }
    /* Lockstep per cluster: core 0's TCM sizes; CLSTR0_CFG in SEC_MMR. */
    qdev_init_gpio_in_named(DEVICE(s), ti_j784s4_r5_combine_dis,
                            "r5-combine-tcm-disable", 4);
    qdev_init_gpio_in_named(DEVICE(s), ti_j784s4_r5_lockstep, "r5-lockstep",
                            TI_DMSC_R5_CLUSTERS);
    for (int c = 0; c < TI_DMSC_R5_CLUSTERS; c++) {
        qdev_connect_gpio_out_named(DEVICE(&s->dmsc), "r5-lockstep", c,
                                    qdev_get_gpio_in_named(DEVICE(s),
                                                           "r5-lockstep", c));
    }
    memory_region_add_subregion(get_system_memory(), TI_DMSC_R5_SECMMR_BASE,
                                &s->dmsc.r5_secmmr);
    memory_region_add_subregion(get_system_memory(),
                                TI_DMSC_R5_SECMMR_DBG_BASE,
                                &s->dmsc.r5_secmmr_dbg);
    /* The exception vector bootstrap: the R5s' 32 bytes at 0. */
    ti_dmsc_set_r5_bootvec_hook(&s->dmsc, ti_j784s4_r5_bootvec, s);
    /*
     * No state field: nothing else refers to the TRNG. A SoC child, so
     * the domain scan lists it (MCU_SA3_SS0_EIP_76, TRM Table 2-2: kept
     * by the MAIN reset).
     */
    {
        DeviceState *trng = qdev_new(TYPE_TI_SA2UL_TRNG);

        object_property_add_child(OBJECT(s), "mcu-sa2ul-trng", OBJECT(trng));
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(trng), errp)) {
            return false;
        }
        sysbus_mmio_map(SYS_BUS_DEVICE(trng), 0, J784S4_SA2UL_TRNG);
    }
    return true;
}

/*
 * The timer and RTI clock selects are TISCI muxes too: a guest's write
 * switches the DMSC model's mux and the clock, and a TISCI parent change
 * sets the register. Index (the DMSC's TIDmscClkMap sels): main timers
 * 0-19, MCU timers 20-29, RTIs 30-50 in TISCI device order (RTI0-7, 16-19,
 * 15, 28-33, MCU_RTI0-1).
 */
static const uint8_t j784s4_wwd_of_rti[J784S4_RTI_CLKSEL_NUM -
                                       J784S4_MCU_RTI_CLKSEL_NUM] = {
    0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 15, 28, 29, 30, 31, 32, 33,
};

#define J784S4_CLKSEL_NUM (J784S4_TIMER_CLKSEL_NUM + \
                           J784S4_MCU_TIMER_CLKSEL_NUM + J784S4_RTI_CLKSEL_NUM)

/* Select @n's register: its offset, and whether in the MCU CTRL_MMR0. */
static hwaddr j784s4_clksel_reg(unsigned int n, bool *mcu)
{
    unsigned int wwd;

    *mcu = false;
    if (n < J784S4_TIMER_CLKSEL_NUM) {
        return J784S4_TIMER_CLKSEL + 4 * n;
    }
    n -= J784S4_TIMER_CLKSEL_NUM;
    if (n < J784S4_MCU_TIMER_CLKSEL_NUM) {
        *mcu = true;
        return J784S4_TIMER_CLKSEL + 4 * n;
    }
    n -= J784S4_MCU_TIMER_CLKSEL_NUM;
    if (n >= ARRAY_SIZE(j784s4_wwd_of_rti)) {
        *mcu = true;
        return J784S4_MCU_RTI_CLKSEL + 4 * (n - ARRAY_SIZE(j784s4_wwd_of_rti));
    }
    wwd = j784s4_wwd_of_rti[n];
    return wwd < 32 ? J784S4_WWD_CLKSEL + 4 * wwd :
                      J784S4_WWD32_CLKSEL + 4 * (wwd - 32);
}

static void j784s4_timer_edge_update(TIJ784S4State *s, int i);

static void j784s4_clksel_notify(TIJ784S4State *s, bool mcu, hwaddr offset,
                                 uint32_t value)
{
    for (unsigned int n = 0; n < J784S4_CLKSEL_NUM; n++) {
        bool m;

        if (j784s4_clksel_reg(n, &m) == offset && m == mcu) {
            ti_dmsc_clksel_write(&s->dmsc, n, value);
            if (n < TI_J784S4_TIMER_NUM) {
                j784s4_timer_edge_update(s, n);
            }
            return;
        }
    }
}

static void j784s4_clk_changed(void *opaque);

/*
 * DDR_CFG_LOAD (sheet 76 l.26966-26969): DDR_CFG_LOAD 0110 "latches the
 * ddr configuration bits into ComputeCluster", DDR_LOAD_STAT (bit 0)
 * "indicating that DDR config load is complete": set at once, kept until
 * reset ("ignores further transitions"). The DDRSS model takes the latched
 * MULTI_DDR_CFG0/1 (14100h, 14104h) for its address routing.
 */
#define J784S4_DDR_CFG_LOAD         0x14110

/*
 * The timer pin muxes and the cascade (TRM SPRUJ52E 5.5.8.3; sheet 76
 * CTRL_MMR_CFG0_TIMERn_CTRL 0x4200 + 4n: CAP_SEL 2:0 (MCU 3:0) picks the
 * TIMERIO pin of timer n's capture input, CASCADE_EN 8 (odd n) cascades
 * timer n to timer n - 1; TIMERIOn_CTRL 0x4280 + 4n: OUT_SEL 4:0 (MCU
 * 3:0) picks the timer driving pin n, MCU values 0xA-0xF drive low (even)
 * or high (odd), reset 0xF; MAIN values above 19 are reserved: low,
 * chosen). The registers are the CTRL_MMR's stored ones; their writes
 * reach j784s4_timerio_ctrl_write(). Timer index: main_timer0-19 are
 * s->timer[0-19], mcu_timer0-9 s->timer[20-29]; pin index: TIMERIO0-7
 * 0-7, MCU_TIMERIO0-9 8-17.
 *
 * The selected timer drives the pin only while its TCLR GPO_CFG is 0
 * (timer_gpocfg, the pad direction: TRM 12.9.3.4.1.3.2 Table 12-500
 * GPO_CFG 1 "capture input at device pins", 12.9.3.4.1.4.1 Table 12-502
 * GPO_CFG 0 for PWM); with GPO_CFG 1 the pin is an input, the capture
 * path still sees it, and timer-io-out reads low.
 *
 * HW-VERIFY(dmtimer): a pin whose timer has GPO_CFG 1 is not driven (timer-io-out low); TI: Tables 12-500/12-502 give GPO_CFG as the capture/PWM pin choice and sheet 241 says it "drives directly the timer_gpocfg port", the pad's level then silent; check: TIMER2 on TIMER_IO0 with SCPWM 1 stopped, set GPO_CFG, measure the pin (pull or float).
 * HW-VERIFY(dmtimer): MAIN TIMERIOn_CTRL OUT_SEL values 20-31 drive the pin low; TI: sheet 76 TIMERIOn_CTRL OUT_SEL lists 0-19, the rest reserved (the MCU sheet gives 0xA-0xF as low/high); check: OUT_SEL 20 with the pad muxed to TIMER_IO0, measure the pin.
 * HW-VERIFY(dmtimer): MCU_TIMERn_CTRL CAP_SEL values 10-15 give the capture input a low level; TI: sheet 76 MCU_TIMERn_CTRL CAP_SEL lists 0-9, the rest reserved; check: CAP_SEL 10, TCM 3, toggle every MCU_TIMER_IO pin, read TCAR_IT_FLAG.
 * HW-VERIFY(dmtimer): the cascade input and the TIMESYNC_INTRTR0 inputs take the timer's PWM line as a level (TRG, PT and SCPWM as programmed); TI: 5.5.8.3 and appendix sheet 1 (TIMER14-19_TIMER_PWM_OUT_0), Table 12-490 "TIMER_TIMER_PWM_0 ... Level"; a pulse's width at the router silent; check: route TIMER14's PWM through TIMESYNC_INTRTR0 to a CPTS hardware push input and compare the timestamps with the timer's period.
 */
#define J784S4_TIMER_CTRL           0x4200
#define J784S4_TIMERIO_CTRL         0x4280
#define J784S4_TIMER_CTRL_CASCADE_EN (1u << 8)
/* TIMER16-19_CLKSEL AFS_SRC_EN (sheet 76): a McASP frame sync instead */
#define J784S4_TIMER_CLKSEL_AFS_SRC_EN (1u << 23)

static uint32_t j784s4_timer_cmmr(TIJ784S4State *s, bool mcu, hwaddr off)
{
    DeviceState *d = mcu ? s->mcu_ctrlmmr : s->main_ctrlmmr;
    uint32_t v = 0;

    if (d) {
        ti_k3_ctrlmmr_rw_get(TI_K3_CTRLMMR(d), off, &v);
    }
    return v;
}

static void j784s4_timerio_update(TIJ784S4State *s, bool mcu)
{
    int npins = mcu ? TI_J784S4_MCU_TIMERIO_NUM : TI_J784S4_TIMERIO_NUM;
    int pbase = mcu ? TI_J784S4_TIMERIO_NUM : 0;
    int tbase = mcu ? 20 : 0, ntimers = mcu ? 10 : 20;

    for (int p = 0; p < npins; p++) {
        uint32_t sel = j784s4_timer_cmmr(s, mcu, J784S4_TIMERIO_CTRL + 4 * p) &
                       (mcu ? 0xf : 0x1f);
        bool level = sel < ntimers ?
                     (s->timer_pwm[tbase + sel] &&
                      !s->timer_gpocfg[tbase + sel]) :
                     mcu ? (sel & 1) : false;

        qemu_set_irq(s->timerio_out[pbase + p], level);
    }
}

/* Timer @i's capture input: the level of the pin its CAP_SEL picks. */
static void j784s4_timer_capture_update(TIJ784S4State *s, int i)
{
    bool mcu = i >= 20;
    int local = mcu ? i - 20 : i;
    uint32_t sel = j784s4_timer_cmmr(s, mcu, J784S4_TIMER_CTRL + 4 * local) &
                   (mcu ? 0xf : 0x7);
    bool level = mcu && sel >= TI_J784S4_MCU_TIMERIO_NUM ? false :
                 s->timerio_in[(mcu ? TI_J784S4_TIMERIO_NUM : 0) + sel];

    if (s->timer[i]) {
        qemu_set_irq(qdev_get_gpio_in_named(s->timer[i],
                                            TI_K3_DMTIMER_V2_CAPTURE, 0),
                     level);
    }
}

/*
 * The CPTS GENF lines as timer clocks (sheet 76 CTRL_MMR_CFG0_TIMERn_CLKSEL
 * CLK_SEL 4'b1100 CPTS_GENF2, 4'b1101 CPTS_GENF3, 4'b1110
 * CPSW2G_CPTS_GENF0, 4'b1111 CPSW9G_CPTS_GENF0; MCU_TIMERn_CLKSEL 3'b110
 * CPSW_GENF0; TRM Table 5-35 MAIN_TIMER_n / MCU_TIMER_n FCLK, the TISCI
 * parents NAVSS512J7AM_MAIN_0_CPTS0_GENF2/3, CPSW_2GUSS_MAIN_0_CPTS_GENF0,
 * CPSW_9XUSS_J7AM_MAIN_0_CPTS_GENF0, CPSW_2GUSS_MCU_0_CPTS_GENF0). The
 * clock engine gives those parents no rate (0 Hz): the timer counts the
 * line's rising edges instead, through its prescaler, by the same edge
 * input as the cascade ("cascade-clk" / "cascade-en"). GENF index g: 0
 * main_cpts GENF2, 1 main_cpts GENF3, 2 CPSW1 (CPSW2G) GENF0, 3 CPSW9G
 * GENF0, 4 MCU_CPSW0 GENF0. A cascaded odd timer (TIMERn_CTRL CASCADE_EN)
 * counts the even timer's PWM whatever its CLK_SEL (5.5.8.3, as before).
 *
 * HW-VERIFY(dmtimer): a timer on a CPTS GENF source counts the GENF output's rising edges (one per GENF period); TI: sheet 76 TIMERn_CLKSEL names CPTS_GENF2/3, CPSW2G_CPTS_GENF0, CPSW9G_CPTS_GENF0 (MCU: CPSW_GENF0) as the functional clock, 12.9.3.3.10 counts "timer functional clock" periods, 11.1.2.8 gives GENF as a waveform of period LENGTH; which edge silent; check: main_cpts 0x310D0000 GENF2 (0x120 COMP_LOW, 0x12C LENGTH) at 1 kHz, TIMER2_CLKSEL 0x00108108 = 0xC, TIMER2 TCLR 0x02420038 = 3, read TCRR 0x0242003C a second apart: about 1000 more.
 * HW-VERIFY(dmtimer): with a GENF clock, TWPS W_PEND still times on the clock engine's rate for the select (none: 1 Hz floor, so it stays set for 3 s); TI: 12.9.3.3.10 CAUTION, 2.5-3.5 functional clock cycles; check: POSTED 1 on a GENF-clocked timer, write TLDR, poll TWPS against 3 GENF periods.
 */
static int j784s4_timer_genf_of(TIJ784S4State *s, int i)
{
    bool mcu = i >= 20;
    int local = mcu ? i - 20 : i;
    uint32_t v = j784s4_timer_cmmr(s, mcu, J784S4_TIMER_CLKSEL + 4 * local);

    if (mcu) {
        return (v & 0x7) == 6 ? 4 : -1;
    }
    if (local >= 16 && (v & J784S4_TIMER_CLKSEL_AFS_SRC_EN)) {
        return -1;      /* a McASP frame sync: j784s4_timer_afs_of() */
    }
    return (v & 0xf) >= 12 ? (int)(v & 0xf) - 12 : -1;
}

/*
 * TIMER16-19_CLKSEL AFS_SRC_EN (sheet 76): the timer counts the rising
 * edges of the McASP frame sync pin AFS_SRC_SEL picks (19:16: 2m
 * McASPm_AFSR, 2m + 1 McASPm_AFSX, 10-15 "0"), through its prescaler,
 * by the cascade's edge input; CASCADE_EN of TIMER17/19 overrides it
 * (the sheet's note). Returns the AFS_SRC_SEL value, or -1 when off.
 *
 * HW-VERIFY(dmtimer): with AFS_SRC_EN the timer counts the frame sync pin's rising edges, the level being the pad's (the McASP's GPIO drive or a level from outside), and a McASP frame sync generated in McASP function is not seen (the model's frame sync generator drives no pin level); TI: sheet 76 TIMERn_CLKSEL "Use AFS input selected by afs_src_sel value" as the timer clock, which edge silent; check: McASP1 AFSX as GPIO output (PFUNC 0x02B10010 bit 28, PDIR 0x02B10014 bit 28), TIMER16_CLKSEL 0x00108140 = 0x00830000, TIMER16 TCLR 0x02500038 = 3, set and clear PDOUT 0x02B10018 bit 28 ten times: TCRR 0x0250003C = 10 (rising edges only).
 */
static bool j784s4_mcasp_fs(TIJ784S4State *s, unsigned src);

static int j784s4_timer_afs_of(TIJ784S4State *s, int i)
{
    uint32_t v;

    if (i < 16 || i >= 20) {
        return -1;
    }
    v = j784s4_timer_cmmr(s, false, J784S4_TIMER_CLKSEL + 4 * i);
    return v & J784S4_TIMER_CLKSEL_AFS_SRC_EN ? (int)extract32(v, 16, 4) :
           -1;
}

/* edge source 2 + 5 (after the five GENF lines): a McASP frame sync */
#define J784S4_TIMER_EDGE_AFS       (2 + TI_J784S4_TIMER_GENF_NUM)

/*
 * Timer @i's edge clock: the cascade, else a McASP frame sync, else a
 * GENF CLK_SEL, else none.
 */
static void j784s4_timer_edge_update(TIJ784S4State *s, int i)
{
    bool mcu = i >= 20;
    int local = mcu ? i - 20 : i;
    uint32_t v = j784s4_timer_cmmr(s, mcu, J784S4_TIMER_CTRL + 4 * local);
    int g = j784s4_timer_genf_of(s, i);
    int afs = j784s4_timer_afs_of(s, i);
    uint8_t src = (local & 1) && (v & J784S4_TIMER_CTRL_CASCADE_EN) ? 1 :
                  afs >= 0 ? J784S4_TIMER_EDGE_AFS :
                  g >= 0 ? 2 + g : 0;
    bool level = src == 1 ? s->timer_pwm[i - 1] :
                 src == J784S4_TIMER_EDGE_AFS ? j784s4_mcasp_fs(s, afs) :
                 src >= 2 ? s->timer_genf[src - 2] : false;
    qemu_irq clk, en;

    if (!s->timer[i]) {
        return;
    }
    clk = qdev_get_gpio_in_named(s->timer[i], TI_K3_DMTIMER_V2_CASCADE_CLK, 0);
    en = qdev_get_gpio_in_named(s->timer[i], TI_K3_DMTIMER_V2_CASCADE_EN, 0);
    if (src != s->timer_edge_src[i]) {
        /* a new source: take its level without an edge */
        qemu_set_irq(en, 0);
        qemu_set_irq(clk, level);
        s->timer_edge_src[i] = src;
        qemu_set_irq(en, src != 0);
        return;
    }
    qemu_set_irq(clk, level);
}

static void j784s4_timer_genf(void *opaque, int g, int level)
{
    TIJ784S4State *s = opaque;
    int first = g == 4 ? 20 : 0, last = g == 4 ? 30 : 20;

    s->timer_genf[g] = level;
    for (int i = first; i < last; i++) {
        if (s->timer_edge_src[i] == 2 + g) {
            j784s4_timer_edge_update(s, i);
        }
    }
}

static void j784s4_timerio_ctrl_write(TIJ784S4State *s, bool mcu,
                                      hwaddr offset)
{
    int ntimers = mcu ? 10 : 20;
    int npins = mcu ? TI_J784S4_MCU_TIMERIO_NUM : TI_J784S4_TIMERIO_NUM;

    if (offset >= J784S4_TIMER_CTRL &&
        offset < J784S4_TIMER_CTRL + 4 * ntimers) {
        int i = (offset - J784S4_TIMER_CTRL) / 4 + (mcu ? 20 : 0);

        j784s4_timer_capture_update(s, i);
        j784s4_timer_edge_update(s, i);
    } else if (offset >= J784S4_TIMERIO_CTRL &&
               offset < J784S4_TIMERIO_CTRL + 4 * npins) {
        j784s4_timerio_update(s, mcu);
    }
}

static void j784s4_adc_timer_trigger(TIJ784S4State *s, int i, int level);

/* A timer's PWM output: the pins, the next (odd) timer's cascade, the ADCs. */
static void j784s4_timer_pwm(void *opaque, int i, int level)
{
    TIJ784S4State *s = opaque;
    int local = i >= 20 ? i - 20 : i;

    s->timer_pwm[i] = level;
    j784s4_timerio_update(s, i >= 20);
    j784s4_adc_timer_trigger(s, i, level);
    if (!(local & 1) && s->timer_edge_src[i + 1] == 1) {
        j784s4_timer_edge_update(s, i + 1);
    }
}

/* A timer's timer_gpocfg (TCLR GPO_CFG): the direction of its pad. */
static void j784s4_timer_gpocfg(void *opaque, int i, int level)
{
    TIJ784S4State *s = opaque;

    s->timer_gpocfg[i] = level;
    j784s4_timerio_update(s, i >= 20);
}

static void j784s4_timerio_in(TIJ784S4State *s, bool mcu, int pin, int level)
{
    s->timerio_in[(mcu ? TI_J784S4_TIMERIO_NUM : 0) + pin] = level;
    for (int i = mcu ? 20 : 0; i < (mcu ? 30 : 20); i++) {
        j784s4_timer_capture_update(s, i);
    }
}

/*
 * After a reset of the timers and the CTRL_MMRs: the pins, the capture
 * inputs and the edge clocks (cascade, GENF) again as the (reset) muxes
 * say. The MCU pins come up high: MCU_TIMERIOn_CTRL OUT_SEL resets to
 * 0xF, "driven high" (sheet 76).
 */
static void j784s4_timerio_resync(TIJ784S4State *s)
{
    j784s4_timerio_update(s, false);
    j784s4_timerio_update(s, true);
    for (int i = 0; i < TI_J784S4_TIMER_NUM; i++) {
        j784s4_timer_capture_update(s, i);
        /* the timer's reset cleared its edge input: apply it again */
        s->timer_edge_src[i] = UINT8_MAX;
        j784s4_timer_edge_update(s, i);
    }
}

static void j784s4_main_timerio_in(void *opaque, int n, int level)
{
    j784s4_timerio_in(opaque, false, n, level);
}

static void j784s4_mcu_timerio_in(void *opaque, int n, int level)
{
    j784s4_timerio_in(opaque, true, n, level);
}

/*
 * The target timeout gaskets (ti-k3-stog; TRM SPRUJ52E 3.2.7.3,
 * docs/j784s4/blocks/interconnect/model.md): the ten MAIN STOGs and the three
 * MCU_TIMEOUT_64B
 * gaskets. Bases: TRM Tables 2-1/2-2; PID and CFG resets: the register
 * workbook's sheets (1, 130, 135, 136, 152, 207, 233, 234, 240); the
 * TRANS_ERR_LVL_OUT_0 ESM events: the appendix's interrupt outputs sheet
 * and TI SDL's sdlr_intr_esm0.h / sdlr_intr_mcu_esm0.h; the target
 * window: the TRM map region holding the gasket's self-test target
 * address (TRM 5.5.32.1 Table 5-197; TI SDL tog_test_cfg.c reads the
 * same addresses).
 */
static const struct {
    const char *name;
    hwaddr base;
    uint32_t pid;
    uint32_t cfg;
    int esm;            /* TI_J784S4_ESM_MAIN or _MCU */
    int event;
    hwaddr win;
    uint64_t win_size;
    bool mcu_view;      /* the window only in the MCU R5F cores' views */
    bool src_safeg;     /* a VBUSP source safety gasket: ERR_MSK reset 0 */
} j784s4_stog[] = {
    { "main-infra-stog0", 0x00780000, 0x66066100, 0x00040004,
      TI_J784S4_ESM_MAIN, 400, 0x00a30000, 0x200, false },
    { "ipphy-stog1", 0x0260a000, 0x66066100, 0x00200004,
      TI_J784S4_ESM_MAIN, 401, 0x02200000, 0x100, false },
    { "rc-to-rc-cfg-stog3", 0x02608000, 0x66066100, 0x00200004,
      TI_J784S4_ESM_MAIN, 402, 0x05380000, 0x1000, false },
    { "hc2-to-hc-cfg-stog5", 0x02604000, 0x66066100, 0x00200004,
      TI_J784S4_ESM_MAIN, 403, 0x04104000, 0x100, false },
    /* HW-VERIFY(bus): navss_to_ac_non_safe_stog4's self-test target is VPAC0's MSRAM at 0x4F00000000 (the window: its 512 KiB region); TI: TRM Table 5-197 prints 0x4F000000 (a 32-bit address in no region of Table 2-1), TI SDL's tog test reads 0x4F00000000 through an R5F RAT region; check: SDL tog test on the EVM for instance 0 (NAVSS_TO_AC) passes; then the same with the RAT translating to 0x4F000000 */
    { "navss-to-ac-stog4", 0x02610000, 0x66066100, 0x00200020,
      TI_J784S4_ESM_MAIN, 404, 0x4f00000000ULL, 0x80000, false },
    /* HW-VERIFY(bus): the gasket at 0x02612000 (ac_cfg_to_ac_cfg_non_safe_stog2, self-test target 0x0F400000 DMPAC0) raises ESM0 event 410 and the one at 0x02614000 (stog9, target 0x04210000 CODEC0) event 405; TI: the appendix's interrupt outputs sheet gives stog2 -> ESM0 IN_405 and stog9 -> IN_410, TI SDL's tog test (tog_test_cfg.c, entries 1 and 2) programs SDL instance STOG2 (0x2612000) with endpoint 0x0F400000 and waits for SDLR_ESM0_ESM_LVL_EVENT_..._STOG9_TRANS_ERR_LVL_0 (410), STOG9 with 0x04210000 and 405 (the model follows SDL); check: on the EVM set 0x02612014 = 1 (TIMEOUT), 0x02612010 = 0xF, 0x0261200C = 0xF, read 0x0F400000 with aborts handled, then read ESM0's raw status of events 405 and 410 (0x00700000 + 0x400 + 0x20 * (event / 32): 0x00700580 bits 21 and 26) */
    { "ac-cfg-stog2", 0x02612000, 0x66066100, 0x00200004,
      TI_J784S4_ESM_MAIN, 410, 0x0f400000, 0x400, false },
    { "ac-cfg-stog9", 0x02614000, 0x66066100, 0x00200004,
      TI_J784S4_ESM_MAIN, 405, 0x04210000, 0x10000, false },
    { "rc-to-hc2-stog7", 0x02606000, 0x66066900, 0x00800080,
      TI_J784S4_ESM_MAIN, 406, 0x18000000, 0x8000000, false },
    { "rc-to-hc2-stog6", 0x0260c000, 0x66066900, 0x00800080,
      TI_J784S4_ESM_MAIN, 407, 0x18000000, 0x8000000, false },
    { "ipphy-to-rti-gpu-stog8", 0x02616000, 0x66066100, 0x00200004,
      TI_J784S4_ESM_MAIN, 411, 0x022f0000, 0x100, false },
    /* HW-VERIFY(bus): MCU_TIMEOUT_64B2 ("MCU to RC MAIN") ends only the MCU R5F cores' accesses, and of those only the ones to its self-test target region TIMER0_CFG (0x02400000); TI: TRM Table 5-197 names the gasket "MCU to RC MAIN" and its self-test target 0x02400000, not the rest of the MAIN space it guards; TI SDL's tog test injects by writing MSMC (gTestMSMCLocation), which the model does not end (it would take the program's own MSMC code and data with it); check: SDL tog test for instance 13 (TIMEOUT_64B2) on the EVM, then the same with the 256 writes replaced by one read of 0x02400000 */
    { "mcu-timeout-64b2", 0x40730000, 0x66062100, 0x0009000f,
      TI_J784S4_ESM_MCU, 76, 0x02400000, 0x400, true },
    { "mcu-timeout-64b3", 0x40736000, 0x66062100, 0x0009000f,
      TI_J784S4_ESM_MCU, 48, 0x50000000, 0x8000000, false },
    { "mcu-timeout-64b4", 0x40737000, 0x66062100, 0x0009000f,
      TI_J784S4_ESM_MCU, 49, 0x58000000, 0x8000000, false },
    /*
     * The VBUSP source safety gaskets (workbook sheets 246
     * MCU/WKUP_vdc_infra_vbusp_32b_src_safeg0 and 247
     * MCU_vdc_soc_fw_vbusp_32b_src_safeg1: the STOG's 18 registers, PID
     * 66060002h, CFG 20002h, ERR_MSK_SET/CLR reset 0h), their
     * TRANS_ERR_LVL_OUT_0 (appendix interrupt outputs: MCU_ESM0 77, 78,
     * WKUP_ESM0 16) and the self-test targets of TRM Table 5-197 ("MCU To
     * MAIN INFRA" 0x00A90000, GTC0_GTC_CFG1; "WKUP to MAIN" 0x00410000,
     * PLLCTRL0; "MCU To MAIN FW": "Security Restricted", no window).
     * HW-VERIFY(bus): the source safety gaskets MCU_vdc_infra_vbusp_32b_src_safeg0 and WKUP_vdc_infra_vbusp_32b_src_safeg0 end the MCU R5F cores' accesses to their Table 5-197 self-test targets (GTC0 0x00A90000 and PLLCTRL0 0x00410000) when timing out or flushing, and no other initiator's (the A72s' and DMA's MAIN accesses do not pass them); TI: Table 5-197 names them "MCU To MAIN INFRA" and "WKUP to MAIN" with those targets, the appendix wires them to MCU_ESM0 77 and WKUP_ESM0 16; which initiators a source gasket sits behind is not stated (TI SDL's tog test runs on the MCU R5F); check: from the MCU R5F on the EVM, 0x40731014 = 1 (TIMEOUT), 0x4073100C = 0xF, read 0x00A90000 with aborts handled, then read 0x40731020 (ERR_RAW bit 0) and MCU_ESM0 raw 0x40800440 bit 13; the same for 0x42900000 with a read of 0x00410000 and WKUP_ESM0 raw 0x42080400 bit 16; then the A72 reads 0x00A90000 with the gasket still set: no abort means the model is right
     */
    { "mcu-infra-src-safeg0", 0x40731000, 0x66060002, 0x00020002,
      TI_J784S4_ESM_MCU, 77, 0x00a90000, 0x4000, true, true },
    { "wkup-infra-src-safeg0", 0x42900000, 0x66060002, 0x00020002,
      TI_J784S4_ESM_WKUP, 16, 0x00410000, 0x200, true, true },
    { "mcu-soc-fw-src-safeg1", 0x40732000, 0x66060002, 0x00020002,
      TI_J784S4_ESM_MCU, 78, 0, 0, false, true },
};

static bool ti_j784s4_realize_stog(TIJ784S4State *s, Error **errp)
{
    for (int i = 0; i < ARRAY_SIZE(j784s4_stog); i++) {
        DeviceState *dev = qdev_new(TYPE_TI_K3_STOG);
        SysBusDevice *sbd = SYS_BUS_DEVICE(dev);
        MemoryRegion *win;

        object_property_add_child(OBJECT(s), j784s4_stog[i].name,
                                  OBJECT(dev));
        qdev_prop_set_uint32(dev, "pid", j784s4_stog[i].pid);
        qdev_prop_set_uint32(dev, "cfg", j784s4_stog[i].cfg);
        qdev_prop_set_uint64(dev, "window-base", j784s4_stog[i].win);
        qdev_prop_set_uint64(dev, "window-size", j784s4_stog[i].win_size);
        if (j784s4_stog[i].src_safeg) {
            qdev_prop_set_uint32(dev, "err-mask-reset", 0);
        }
        if (!sysbus_realize_and_unref(sbd, errp)) {
            return false;
        }
        ti_k3_stog_set_ids(TI_K3_STOG(dev), ti_j784s4_access_ids);
        memory_region_add_subregion(get_system_memory(), j784s4_stog[i].base,
                                    sysbus_mmio_get_region(sbd, 0));
        /* no self-test target (window-size 0): nothing to end */
        win = j784s4_stog[i].win_size ? sysbus_mmio_get_region(sbd, 1) : NULL;
        if (!win) {
            /* only the registers and the error output */
        } else if (!j784s4_stog[i].mcu_view) {
            /* above the targets' models; enabled only while ending */
            memory_region_add_subregion_overlap(get_system_memory(),
                                                j784s4_stog[i].win, win, 100);
        } else {
            for (int c = 0; c < s->r5f_num && c < 2; c++) {
                g_autofree char *an = g_strdup_printf("%s-r5-%d",
                                                      j784s4_stog[i].name, c);
                MemoryRegion *alias = g_new0(MemoryRegion, 1);

                memory_region_init_alias(alias, OBJECT(dev), an, win, 0,
                                         j784s4_stog[i].win_size);
                memory_region_add_subregion_overlap(&s->r5[c].view,
                                                    j784s4_stog[i].win,
                                                    alias, 100);
            }
        }
        sysbus_connect_irq(sbd, 0,
                           qdev_get_gpio_in(s->esm[j784s4_stog[i].esm],
                                            j784s4_stog[i].event));
    }
    return true;
}

/*
 * The gaskets' flush inputs from the unprotected side's reset (TRM SPRUJ52E
 * 3.2.7.3: the flush input is shared with the reset of the unprotected
 * side). Where a gasket's one self-test target (Table 5-197) sits on an
 * LPSC of MAIN PSC0 (Table 5-11), that LPSC's module reset level
 * ("lpsc-mrst") drives the gasket's "ext-flush", beside the module's own
 * sink (through a split). Run after every other "lpsc-mrst" connection
 * (ti_j784s4_realize_dmpac_foco() connects LPSC 103 directly). The other
 * gaskets guard CBASS segments or ranges of several modules: their inputs
 * stay unwired.
 */
        /* HW-VERIFY(bus): ipphy_to_rti_gpu_stog8's flush input is RTI15's module reset (MAIN PSC0 LPSC 86 in SwRstDisable or SyncReset entered from Disable or Enable), so while that LPSC holds RTI15 in reset the gasket is in hardware flush (FLUSH.EXT_FL 1, accesses to RTI15 end in a bus error); out of a machine reset the input is low (FLUSH reads 0, the sheet's reset) although the LPSC starts in SwRstDisable; TI: TRM 3.2.7.3 "the flush input [is shared] with the reset of the unprotected side", Table 5-11 puts RTI15 on LPSC_gpucom, the gasket's name and its Table 5-197 self-test target (RTI15_CFG 0x022F0000) give RTI15 as its target; silent on which reset line reaches each gasket and on EXT_FL out of PORz; check: on the EVM with PSC0 power domain 20 on, set MDCTL86 (0x00400B58) = 3 and PTCMD (0x00400120) = 1 << 20, then MDCTL86 = 0 and GO again, read 0x02616010: the model is right if it reads 0x80000000, and a read of 0x022F0000 aborts */
/* HW-VERIFY(bus): ac_cfg_to_ac_cfg_non_safe_stog2's flush input is DMPAC0's module reset (MAIN PSC0 LPSC 103, LPSC_DMPAC, PD 28) and stog9's is CODEC0's (LPSC 114, PD 35), so while that LPSC holds its module in reset (SwRstDisable, SyncReset) the gasket is in hardware flush (FLUSH.EXT_FL 1, accesses to DMPAC0's 0x0F400000 window or CODEC0's 0x04210000 window end in a bus error); out of a machine reset the input is low; TI: TRM 3.2.7.3 shares the flush input with the unprotected side's reset, Table 5-197 and TI SDL's tog test give 0x0F400000 (DMPAC0) and 0x04210000 (CODEC0) as their self-test targets, Table 5-11 puts DMPAC0 on LPSC_DMPAC and CODEC0 on LPSC 114; silent on which reset line reaches each gasket; check: on the EVM with PSC0 power domain 28 on, MDCTL103 (0x00400B9C) = 3 and PTCMD (0x00400120) = 1 << 28, then MDCTL103 = 0 and GO again, read 0x02612010: 0x80000000 and an aborting read of 0x0F400000 mean the model is right; the same for CODEC0 with MDCTL114 (0x00400BC8), PD 35 (PTCMD_H 0x00400124 bit 3) and 0x02614010 */
static bool ti_j784s4_stog_ext_flush(TIJ784S4State *s, Error **errp)
{
    static const struct {
        const char *gasket;
        unsigned lpsc;
    } w[] = {
        { "ipphy-to-rti-gpu-stog8", 86 },   /* RTI15, LPSC_gpucom */
        { "ac-cfg-stog2", 103 },            /* DMPAC0, LPSC_DMPAC */
        { "ac-cfg-stog9", 114 },            /* CODEC0 */
    };

    for (int i = 0; i < ARRAY_SIZE(w); i++) {
        DeviceState *g = DEVICE(object_resolve_path_component(OBJECT(s),
                                                              w[i].gasket));
        g_autofree char *what = g_strdup_printf("%s-ext-flush", w[i].gasket);

        if (!ti_j784s4_irq_add_sink(s, DEVICE(&s->main_psc), "lpsc-mrst",
                                    w[i].lpsc,
                                    qdev_get_gpio_in_named(g, "ext-flush", 0),
                                    what, errp)) {
            return false;
        }
    }
    return true;
}

/*
 * The initiator timeout gaskets' (MTOG) self-test: MAIN_MTOGn_CTRL /
 * MCU_MTOG0_CTRL (the CTRL_MMRs' stored registers, sheet 76) with
 * TIMEOUT_EN 1 and FORCE_TIMEOUT 0x95 force a gasket timeout, whose
 * MASTER_SAFETY_GASKETn_TIMED_OUT event goes to its ESM until
 * TIMEOUT_EN is written 0 (sheet 76: "8'h95 - Force a gasket timeout",
 * "the force_timeout and timeout_en bitfields must be cleared to clear
 * the timeout", TIMEOUT_EN "1'b0 - ... Clear the interrupt"; TRM
 * 3.2.7.2.1.2; TI SDL SDL_MTOG_forceTimeout() writes 0x95 only with
 * TIMEOUT_EN 1). Events: TI SDL sdlr_intr_esm0.h / sdlr_intr_mcu_esm0.h
 * (the MAIN R5FSS MTOGs 16-23 and 40-43 report to MCU_ESM0). Not
 * modelled: a real timeout (TIMEOUT_VAL), the flush of the initiator's
 * transactions; IDLE_STAT reads 1 (j784s4_ctrlmmr_stub_reset()).
 */
/* HW-VERIFY(bus): an initiator's module reset (e.g. MAIN R5FSS0 core 0, PSC0 LPSC 93) completes at its GO with the initiator's MTOGs idle (IDLE_STAT 1) and their CTRL untouched; TI: TRM 3.2.7 "the IP cannot be brought down or reset until its MTOG is idle", 3.2.7.2 the MTOG isolates its initiator through reset, silent on what the PSC does while an MTOG is not idle and on which MTOGs 16-23 belong to which R5FSS0/1 port; check: on the EVM with R5FSS0 core 0 streaming reads, put LPSC 93 into SyncReset and read MAIN_MTOG16-19_CTRL IDLE_STAT and PSC0 PTSTAT */
static const struct {
    uint8_t n;          /* MAIN_MTOGn; 0xff: MCU_MTOG0 */
    uint8_t esm;
    uint16_t event;
} j784s4_mtog[] = {
    { 0, TI_J784S4_ESM_MAIN, 382 }, { 1, TI_J784S4_ESM_MAIN, 383 },
    { 4, TI_J784S4_ESM_MAIN, 380 }, { 5, TI_J784S4_ESM_MAIN, 381 },
    /* HW-VERIFY(bus): MAIN_MTOG14 (NavSS PVU to VIRTSS) reports as ESM0 event 391, NAVSS0_VIRTSS_FFI_PVU0_DST_TIMED_OUT; TI: SDL's mtog test (mtog_test_cfg.c, the MTOG14 entry) waits for that event; the appendix interrupt outputs sheet has no MASTER_SAFETY_GASKET14 row (it lists NAVSS0_VIRTSS_FFI_PVU0_DST_TIMED_OUT_OUT_0 on ESM0 391, the PVU-to-VIRTSS gasket, taken as MTOG14); check: on the EVM write 0x00104638 = 0x8000 then 0x00958000, read ESM0 raw 0x00700580 bit 7 */
    { 14, TI_J784S4_ESM_MAIN, 391 },
    { 16, TI_J784S4_ESM_MCU, 44 }, { 17, TI_J784S4_ESM_MCU, 45 },
    { 18, TI_J784S4_ESM_MCU, 46 }, { 19, TI_J784S4_ESM_MCU, 47 },
    { 20, TI_J784S4_ESM_MCU, 84 }, { 21, TI_J784S4_ESM_MCU, 85 },
    { 22, TI_J784S4_ESM_MCU, 89 }, { 23, TI_J784S4_ESM_MCU, 90 },
    { 24, TI_J784S4_ESM_MAIN, 384 }, { 25, TI_J784S4_ESM_MAIN, 385 },
    { 32, TI_J784S4_ESM_MAIN, 386 }, { 33, TI_J784S4_ESM_MAIN, 387 },
    { 34, TI_J784S4_ESM_MAIN, 388 }, { 35, TI_J784S4_ESM_MAIN, 389 },
    { 36, TI_J784S4_ESM_MAIN, 412 }, { 37, TI_J784S4_ESM_MAIN, 413 },
    { 38, TI_J784S4_ESM_MAIN, 414 }, { 39, TI_J784S4_ESM_MAIN, 415 },
    { 40, TI_J784S4_ESM_MCU, 91 }, { 41, TI_J784S4_ESM_MCU, 92 },
    { 42, TI_J784S4_ESM_MCU, 93 }, { 43, TI_J784S4_ESM_MCU, 94 },
    { 0xff, TI_J784S4_ESM_MCU, 39 },
};

#define J784S4_MAIN_MTOG_CTRL(n)    (0x4600 + 4 * (n))
#define J784S4_MCU_MTOG0_CTRL       0x4300
#define J784S4_MTOG_EN              (1u << 15)
#define J784S4_MTOG_FORCE_KEY       0x95

static void j784s4_mtog_write(TIJ784S4State *s, bool mcu, hwaddr offset,
                              uint32_t value)
{
    for (int i = 0; i < ARRAY_SIZE(j784s4_mtog); i++) {
        bool is_mcu = j784s4_mtog[i].n == 0xff;
        hwaddr off = is_mcu ? J784S4_MCU_MTOG0_CTRL
                            : J784S4_MAIN_MTOG_CTRL(j784s4_mtog[i].n);

        if (is_mcu != mcu || (offset != off && offset != off + 0x2000)) {
            continue;
        }
        if (!(value & J784S4_MTOG_EN)) {
            s->mtog_timed_out &= ~(1ull << i);
        } else if (extract32(value, 16, 8) == J784S4_MTOG_FORCE_KEY) {
            s->mtog_timed_out |= 1ull << i;
        }
        qemu_set_irq(qdev_get_gpio_in(s->esm[j784s4_mtog[i].esm],
                                      j784s4_mtog[i].event),
                     (s->mtog_timed_out >> i) & 1);
        return;
    }
}

/*
 * A reset of the CTRL_MMR holding the MTOG registers brings TIMEOUT_EN
 * back to 0 (sheet 76), which ends a forced timeout: CTRL_MMR0's MAIN
 * MTOGs on a MAIN-domain reset, MCU_CTRL_MMR0's MCU_MTOG0 too (mcu) on
 * the machine's reset.
 */
static void j784s4_mtog_reset(TIJ784S4State *s, bool mcu)
{
    for (int i = 0; i < ARRAY_SIZE(j784s4_mtog); i++) {
        if (j784s4_mtog[i].n == 0xff && !mcu) {
            continue;
        }
        s->mtog_timed_out &= ~(1ull << i);
        qemu_set_irq(qdev_get_gpio_in(s->esm[j784s4_mtog[i].esm],
                                      j784s4_mtog[i].event), 0);
    }
}

/*
 * CTRL_MMR interface controls and status (sheet 76, TRM SPRUJ52E 5.1.2.8,
 * 5.1.2.10, 5.1.2.14) that a modelled block drives or reads:
 * - CTRL_MMR0 EQEP_STAT PHASE_ERR0-2 (R): EQEPn's phase error output
 *   (ti-k3-eqep "phase-err", the QPEI_FLG level), TRM 12.4.3.1.1;
 * - CTRL_MMR0 MCASP1-4_CTRL (R/W): AXR14 (EN bit 7, SRC 3:0) and AXR15 (EN
 *   bit 23, SRC 19:16), the receive data inputs of McASPn's serializers 14
 *   and 15: EN 0 drives the input 0, EN 1 the frame sync pin SRC names
 *   (2m McASPm_AFSR, 2m + 1 McASPm_AFSX, 10-15 "0"), as the McASP drives
 *   it (ti-mcasp "pin-out" 31 / 28, or'ed with the pad's outside level,
 *   SoC inputs "mcasp-afsr" / "mcasp-afsx" as for the ATL muxes; "pin-in"
 *   14 / 15 of McASPn);
 * - WKUP_CTRL_MMR0 NONFW_CBA_ERR_STAT (R) MAIN_CBA_ERR (bit 0), MCU_CBA_ERR
 *   (bit 2), WKUP_CBA_ERR (bit 3): the MAIN, MCU and WKUP CBASS0 null-error
 *   loggers' held error (ti-k3-cbass-err "err", ERR_INTR_RAW_STAT);
 *   MAIN_INFRA_NS (bit 5) and the aggregates MAIN_CBA_ERR (bit 0, also any
 *   MAIN_CBA_ERR_STAT bit) and DBG_CBA_ERR (bit 4, DBG_CBA_ERR_STAT);
 * - WKUP_CTRL_MMR0 DBG_CBA_ERR_STAT, FW_CBA_ERR_STAT, MAIN_CBA_ERR_STAT (R):
 *   the per-segment loggers of j784s4_cbass_err_x[] (their "stat"/"bit").
 */
#define J784S4_EQEP_STAT                0x41a0
#define J784S4_MCASP_CTRL(n)            (0x4580 + 4 * (n))      /* n 1-4 */
#define J784S4_WKUP_BOOT_PROGRESS       0x00044
#define J784S4_WKUP_DBG_CBA_ERR_STAT    0x00200
#define J784S4_WKUP_FW_CBA_ERR_STAT     0x00204
#define J784S4_WKUP_NONFW_CBA_ERR_STAT  0x00208
#define J784S4_WKUP_MAIN_CBA_ERR_STAT   0x00210
#define J784S4_WKUP_PM_PERMISSION       0x14300
#define J784S4_WKUP_SMS_WFI_STATUS      0x14400
#define J784S4_WKUP_IO_VOLTAGE_STAT     0x180b0
/* McASP pin numbers (PFUNC/PDIR/PDOUT/PDIN bits, sheet 156_MCASP0) */
#define J784S4_MCASP_PIN_AFSX           28
#define J784S4_MCASP_PIN_AFSR           31
/* atl_ws_pins / atl_ws_drv bits: McASPn's AFSX, AFSR, AUDIO_EXT_REFCLKn */
#define J784S4_ATL_WS_AFSX              0
#define J784S4_ATL_WS_AFSR              8
#define J784S4_ATL_WS_REFCLK            16

static void j784s4_eqep_phase_err(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;

    if (s->main_ctrlmmr) {
        ti_k3_ctrlmmr_rw_force(TI_K3_CTRLMMR(s->main_ctrlmmr),
                               J784S4_EQEP_STAT, level ? 1u << n : 0,
                               1u << n);
    }
}

/* HW-VERIFY(bus): NONFW_CBA_ERR_STAT MAIN_CBA_ERR, MCU_CBA_ERR and WKUP_CBA_ERR (bits 0, 2, 3) read 1 while the MAIN, MCU and WKUP CBASS0 null-error loggers (0x00B00000, 0x47100000, 0x42400000) hold an error (ERR_INTR_RAW_STAT bit 0), whether its interrupt is enabled or not, and clear with it; the segment loggers' bits are in j784s4_cba_seg_err()'s mark; TI: sheet 76 "Indicates addressing errors on Non-Firewall CBA bus segments", MAIN_CBA_ERR "MAIN Data bus aggregated error. See MAIN_CBA_ERR_STAT", reset X, nothing on the source or how a bit clears; check: Linux on the EVM: devmem2 0x800 (a hole: bus error); devmem2 0x43000208 and devmem2 0x43000210 (the model: bit 0 set, 0); devmem2 0x00b00054 w 1 (clears the MAIN logger); devmem2 0x43000208 (model 0) */
/* the four status registers from the loggers' levels */
static void j784s4_cba_stat_sync(TIJ784S4State *s)
{
    static const hwaddr off[] = {
        [J784S4_CBA_DBG] = J784S4_WKUP_DBG_CBA_ERR_STAT,
        [J784S4_CBA_FW] = J784S4_WKUP_FW_CBA_ERR_STAT,
        [J784S4_CBA_NONFW] = J784S4_WKUP_NONFW_CBA_ERR_STAT,
        [J784S4_CBA_MAIN] = J784S4_WKUP_MAIN_CBA_ERR_STAT,
    };
    static const uint32_t mask[] = {
        [J784S4_CBA_DBG] = 0x00000002,
        [J784S4_CBA_FW] = 0x00000007,
        [J784S4_CBA_NONFW] = 0x0000003f,
        [J784S4_CBA_MAIN] = 0x000726ff,
    };
    uint32_t v[ARRAY_SIZE(off)];

    QEMU_BUILD_BUG_ON(sizeof(v) != sizeof(s->cba_err_stat));
    memcpy(v, s->cba_err_stat, sizeof(v));
    /* the aggregated bits: MAIN_CBA_ERR (0) and DBG_CBA_ERR (4) */
    v[J784S4_CBA_NONFW] |= (v[J784S4_CBA_MAIN] ? 1u << 0 : 0) |
                           (v[J784S4_CBA_DBG] ? 1u << 4 : 0);
    for (int i = 0; i < ARRAY_SIZE(off); i++) {
        ti_k3_ctrlmmr_rw_force(&s->wkup_ctrlmmr, off[i], v[i], mask[i]);
    }
}

static void j784s4_cba_err(void *opaque, int n, int level)
{
    static const uint8_t bit[TI_J784S4_UNMOD_CBASS_NUM] = { 0, 2, 3 };
    TIJ784S4State *s = opaque;
    uint32_t *st = &s->cba_err_stat[J784S4_CBA_NONFW];

    *st = level ? *st | 1u << bit[n] : *st & ~(1u << bit[n]);
    j784s4_cba_stat_sync(s);
}

/* HW-VERIFY(bus): DBG_CBA_ERR_STAT, FW_CBA_ERR_STAT, MAIN_CBA_ERR_STAT and NONFW_CBA_ERR_STAT MAIN_INFRA_NS (bit 5) read 1 while the segment's CBASS null-error logger holds an error (ERR_INTR_RAW_STAT bit 0, interrupt enabled or not) and clear with it: MAIN_DBG_ERR = CBASS_DEBUG0 (0x02A80000); FW MAIN/MCU/WKUP = CBASS_FW0 (0x00B08000), MCU_CBASS_FW0 (0x47108000), WKUP_FW_CBASS0 (0x42404000); MAIN segments AC = CBASS_AC_NONSAFE0, AC_CFG = CBASS_AC_CFG0, RC, RC_CFG, AC_CFG_NS = CBASS_AC_CFG_NONSAFE0, HC_CFG, HC2, DEBUG = CBASS_DATADEBUG0, CSI, IPPHY = CBASS_IPPHY0, IPPHY_SAFE, PULSAR0_MEM, PULSAR0_SLV, PULSAR1_MEM (the AM_PULSARn CBASSes); NONFW MAIN_CBA_ERR (bit 0) is also set while any MAIN_CBA_ERR_STAT bit is, and DBG_CBA_ERR (bit 4) while DBG_CBA_ERR_STAT's is ("aggregated"); MCU_CBASS_DEBUG0, PULSAR1_PERIPH_SWITCH and AC_MERGER have no bit, and NONFW MAIN_INFRA (bit 1) reads 0 (no safe INFRA logger in the model); TI: sheet 76 gives the bit names ("MAIN Debug bus segment error", "MAIN AC Data bus segment error", ...), reset X, nothing on the source logger, whether AC is the non-safe data CBASS, or how a bit clears; check: Linux on the EVM: devmem2 0x02a90050 w 1 (set PULSAR0_MEM's ERR_INTR_RAW_STAT), devmem2 0x43000210 (model 00010000h) and 0x43000208 (model 1); devmem2 0x02a90054 w 1; both read 0 */
static void j784s4_cba_seg_err(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;
    uint32_t *st = &s->cba_err_stat[j784s4_cbass_err_x[n].stat];
    uint32_t b = 1u << j784s4_cbass_err_x[n].bit;

    *st = level ? *st | b : *st & ~b;
    j784s4_cba_stat_sync(s);
}

/* McASPm's AFSR (@src even) or AFSX (odd) pin as the McASP drives it */
static bool j784s4_mcasp_fs(TIJ784S4State *s, unsigned src)
{
    TIMcaspState *m;
    int pin = src & 1 ? J784S4_MCASP_PIN_AFSX : J784S4_MCASP_PIN_AFSR;

    if (src >= 2 * TI_J784S4_MCASP_NUM) {
        return false;                   /* 4'b1010-4'b1111: "0" */
    }
    m = &s->mcasp[src / 2];
    /* the pad: the McASP's own GPIO drive, or'ed with the outside level */
    return ((m->pdout & m->pfunc & m->pdir) >> pin & 1) ||
           extract32(s->atl_ws_pins,
                     (src & 1 ? J784S4_ATL_WS_AFSX : J784S4_ATL_WS_AFSR) +
                     src / 2, 1);
}

/*
 * HW-VERIFY(audio): McASP1-4 AXR14/AXR15 receive only what MCASPn_CTRL selects (no ball feeds them) and the frame sync pin level they get is the pad's: the source McASP's GPIO drive or'ed with a level from outside (SoC inputs mcasp-afsr/mcasp-afsx, the ATL muxes' pad inputs); the model's McASP drives AFSR/AFSX only as GPIO outputs (PFUNC 1, PDIR 1: PDOUT), its frame sync generator has no pin level, so a frame sync in McASP function reaches AXR14/15 as 0; TI: sheet 76 MCASPn_CTRL "0 - AXR15 input driven 1'b0, 1 - AXR15 input driven by AFSR/X input selected by axr15_src", silent on a ball; check: MCASP1 PFUNC 0x02B10010 bit 28 = 1, PDIR 0x02B10014 bit 28 = 1, PDOUT 0x02B10018 bit 28 = 1 (AFSX high), CTRL_MMR0 MCASP2_CTRL 0x00104588 = 0x00830000 (AXR15 from McASP1_AFSX), McASP2 with serializer 15 a receiver (SRCTL15 0x02B201BC = 2) and its receive section running: RBUF15 0x02B202BC after a slot (model FFFFFFFFh; 0 with MCASP2_CTRL 0)
 */
static void j784s4_mcasp_axr_update(TIJ784S4State *s)
{
    if (!s->main_ctrlmmr) {
        return;
    }
    /* TIMER16-19 clocked by a frame sync pin (AFS_SRC_EN) */
    for (int i = 16; i < 20; i++) {
        if (s->timer_edge_src[i] == J784S4_TIMER_EDGE_AFS) {
            j784s4_timer_edge_update(s, i);
        }
    }
    for (int n = 1; n < TI_J784S4_MCASP_NUM; n++) {
        uint32_t v = 0;

        ti_k3_ctrlmmr_rw_get(TI_K3_CTRLMMR(s->main_ctrlmmr),
                             J784S4_MCASP_CTRL(n), &v);
        qemu_set_irq(qdev_get_gpio_in_named(DEVICE(&s->mcasp[n]),
                                            "pin-in", 14),
                     (v & BIT(7)) && j784s4_mcasp_fs(s, extract32(v, 0, 4)));
        qemu_set_irq(qdev_get_gpio_in_named(DEVICE(&s->mcasp[n]),
                                            "pin-in", 15),
                     (v & BIT(23)) &&
                     j784s4_mcasp_fs(s, extract32(v, 16, 4)));
    }
}

static void j784s4_epwm_ctrl_written(TIJ784S4State *s, hwaddr offset,
                                     uint32_t value);
static void j784s4_atl_ws_written(TIJ784S4State *s, hwaddr offset);
static void j784s4_dphy_tx_ctrl_written(TIJ784S4State *s, hwaddr offset);
static void j784s4_atl_ws_update(TIJ784S4State *s);
static bool j784s4_fanout(TIJ784S4State *s, const char *name,
                          DeviceState *src, const char *gpio, int idx,
                          qemu_irq *d, int n, Error **errp);

/*
 * USARTn_CLK_CTRL (sheet 76, CTRL_MMR0 81C0h + 4n): CLK_DIV (bits 1:0,
 * divide by CLK_DIV + 1): a new divider takes effect only once clk_div_ld
 * has been cleared and then set to 1; CLK_DIV_LD (bit 16): a 1 written
 * there pulses the load of the USARTn clock divider. The UART's functional clock (TISCI clocks
 * 146/0, 388-396/0: MAIN PLL1 HSDIV0 / (divider + 1)) follows the loaded
 * divider, s->usart_div[n], not the register: a CLK_DIV write alone
 * changes nothing, the next 0 -> 1 write of CLK_DIV_LD loads it.
 */
/* HW-VERIFY(clk): a single write that changes CLK_DIV and sets CLK_DIV_LD (0 -> 1) loads the CLK_DIV value of that write; writing CLK_DIV_LD 1 while it already reads 1 loads nothing; TI: sheet 76 USARTn_CLK_CTRL forbids setting CLK_DIV_LD in the very write that changes clk_div, while clearing it there is allowed (outcome not given) and that the bit must be cleared and then set; check: EVM U-Boot on UART8 (main console): note md.l 0x001081e0 1 (3h or 10003h), unlock CTRL_MMR0 partition 2 (mw.l 0x00109008 0x68ef3490; mw.l 0x0010900c 0xd172bc5a), then over JTAG write 0x001081e0 = 1 (CLK_DIV /2, LD 0): the console keeps its baud rate; write 0x001081e0 = 0x10001: the baud rate doubles (console garbled at 115200, clean at 230400); write 0x001081e0 = 0x10003 with LD already 1: still doubled */
#define J784S4_USART_CLK_CTRL(n)    (0x81c0 + 4 * (n))
#define J784S4_USART_CLK_DIV_LD     BIT(16)

static int j784s4_usart_clk_ctrl_n(hwaddr offset)
{
    if (offset < J784S4_USART_CLK_CTRL(0) ||
        offset > J784S4_USART_CLK_CTRL(TI_J784S4_MAIN_UART_NUM - 1) ||
        (offset & 3)) {
        return -1;
    }
    return (offset - J784S4_USART_CLK_CTRL(0)) / 4;
}

/* A write of USARTn_CLK_CTRL (@value: the register after it). */
static void j784s4_usart_clk_written(TIJ784S4State *s, hwaddr offset,
                                     uint32_t value)
{
    int n = j784s4_usart_clk_ctrl_n(offset);
    bool ld = value & J784S4_USART_CLK_DIV_LD;

    if (n < 0) {
        return;
    }
    if (ld && !(s->usart_div_ld & BIT(n))) {
        s->usart_div[n] = value & 3;
    }
    s->usart_div_ld = deposit32(s->usart_div_ld, n, 1, ld);
}

/*
 * After a reset: a register back at its reset value (CLK_DIV 3, LD 0)
 * has its divider back at /4; a register the reset kept keeps its
 * loaded divider.
 */
static void j784s4_usart_div_resync(TIJ784S4State *s, bool all)
{
    for (int n = 0; n < TI_J784S4_MAIN_UART_NUM; n++) {
        uint32_t v = 3;

        if (!all) {
            ti_k3_ctrlmmr_rw_get(TI_K3_CTRLMMR(s->main_ctrlmmr),
                                 J784S4_USART_CLK_CTRL(n), &v);
        }
        if ((v & (J784S4_USART_CLK_DIV_LD | 3)) == 3) {
            s->usart_div[n] = 3;
            s->usart_div_ld &= ~BIT(n);
        }
    }
}

/*
 * MCU_OBSCLK_CTRL (sheet 76, WKUP_CTRL_MMR0 8000h, proxy A000h): the
 * MCU_OBSCLK output divider divides by CLK_DIV (bits 11:8) + 1, a value
 * loaded by the pulse a 1 written to CLK_DIV_LD (bit 16) makes, as for
 * USARTn_CLK_CTRL: a CLK_DIV write alone changes nothing. The divider's
 * output is TISCI's MCU_OBSCLK_DIV_OUT0 (157/192), parent 0 of the
 * MCU_OBSCLK0 pin mux (OUT_MUX_SEL 0).
 */
/* HW-VERIFY(clk): MCU_OBSCLK_CTRL CLK_DIV takes effect only on a 0 -> 1 write of CLK_DIV_LD (a 1 written while it reads 1 loads nothing), as the model does for USARTn_CLK_CTRL; TI: sheet 76 says writing 1 "will generate a load pulse to load the OBSCLK divider value" and that the bit must not be set in the write that changes clk_div, silent on a 1 written over a 1; check: MCU_OBSCLK_CTRL 0x43008000 = 0x00000203 (MCU_PLLCTL_OBSCLK, /3, LD 0) then 0x00010203, scope the MCU_OBSCLK0 pin (pinmux it first): a third of the source; write 0x00010003: unchanged; 0x00000003 then 0x00010003: the whole source */
#define J784S4_MCU_OBSCLK_CTRL      0x8000
#define J784S4_MCU_OBSCLK_PROXY     0xa000
#define J784S4_MCU_OBSCLK_DIV_SHIFT 8
#define J784S4_MCU_OBSCLK_DIV_MASK  (0xfu << J784S4_MCU_OBSCLK_DIV_SHIFT)

/* A write of MCU_OBSCLK_CTRL or its proxy: load on CLK_DIV_LD 0 -> 1. */
static void j784s4_mcu_obsclk_written(TIJ784S4State *s, hwaddr offset)
{
    uint32_t v = 0;
    bool ld;

    if (offset != J784S4_MCU_OBSCLK_CTRL &&
        offset != J784S4_MCU_OBSCLK_PROXY) {
        return;
    }
    ti_k3_ctrlmmr_rw_get(&s->wkup_ctrlmmr, J784S4_MCU_OBSCLK_CTRL, &v);
    ld = v & J784S4_USART_CLK_DIV_LD;
    if (ld && !s->mcu_obsclk_ld) {
        s->mcu_obsclk_div = extract32(v, J784S4_MCU_OBSCLK_DIV_SHIFT, 4);
    }
    s->mcu_obsclk_ld = ld;
    ti_dmsc_clk_regs_changed(&s->dmsc);
}

static void j784s4_main_clksel(void *opaque, hwaddr offset, uint32_t value)
{
    TIJ784S4State *s = opaque;

    j784s4_usart_clk_written(s, offset, value);   /* USARTn_CLK_CTRL */
    ti_j784s4_pad_written(s, false, offset, value);     /* PADCONFIGn */
    j784s4_epwm_ctrl_written(s, offset, value);         /* EPWMn_CTRL */
    if (offset >= J784S4_MCASP_CTRL(1) && offset <= J784S4_MCASP_CTRL(4)) {
        j784s4_mcasp_axr_update(s);                     /* MCASPn_CTRL */
    }
    j784s4_atl_ws_written(s, offset);   /* ATL_xWSn_SEL, AUDIO_REFCLKn */
    j784s4_dphy_tx_ctrl_written(s, offset);     /* DPHY_TXn_CTRL */
    if (offset == J784S4_DDR_CFG_LOAD && (value >> 28) == 0x6) {
        uint32_t cfg0 = 4, cfg1 = 1;

        ti_k3_ctrlmmr_rw_force(TI_K3_CTRLMMR(s->main_ctrlmmr),
                               J784S4_DDR_CFG_LOAD, 1, 1);
        /* MULTI_DDR_CFG0/1 as they are now: which DDRSS serves what */
        ti_k3_ctrlmmr_rw_get(TI_K3_CTRLMMR(s->main_ctrlmmr),
                             J784S4_DDR_CFG_LOAD - 0x10, &cfg0);
        ti_k3_ctrlmmr_rw_get(TI_K3_CTRLMMR(s->main_ctrlmmr),
                             J784S4_DDR_CFG_LOAD - 0xc, &cfg1);
        ti_j7_ddrss_load_msmc_cfg(&s->ddrss, cfg0, cfg1);
    }
    if (s->has_gpu) {
        ti_j784s4_gpu_ctrlmmr_written(&s->gpu, offset); /* GPU0_* */
    }
    j784s4_timerio_ctrl_write(opaque, false, offset);
    j784s4_mtog_write(s, false, offset, value);
    j784s4_clksel_notify(opaque, false, offset, value);
    j784s4_clk_changed(opaque);
}

/* MCU_SPI1_CTRL (sheet 76): SPI1_LINKDIS, bit 0, the MCSPI3 link */
#define J784S4_MCU_SPI1_CTRL        0x4060

static void j784s4_mcu_clksel(void *opaque, hwaddr offset, uint32_t value)
{
    TIJ784S4State *s = opaque;

    if (offset == J784S4_MCU_SPI1_CTRL && s->mcspi[3]) {
        ti_mcspi_link_changed(TI_MCSPI(s->mcspi[3]));
    }
    /* MCU_ADC0/1_CTRL: TRIG_SEL to the ADC (ti_j784s4_realize_adc()) */
    if (offset == J784S4_MCU_ADC0_CTRL || offset == J784S4_MCU_ADC0_CTRL + 4) {
        ti_k3_adc_set_trig_sel(TI_K3_ADC(s->adc[(offset & 4) >> 2]),
                               extract32(value, 0, 5));
        ti_k3_adc_set_gpi_mode(TI_K3_ADC(s->adc[(offset & 4) >> 2]),
                               extract32(value, 16, 1));
    }
    j784s4_timerio_ctrl_write(s, true, offset);
    j784s4_mtog_write(s, true, offset, value);
    j784s4_clksel_notify(opaque, true, offset, value);
    j784s4_clk_changed(opaque);
}

/*
 * The DMSC clock engine's selects and dividers (workbook
 * J784S4_Registers_Public_20250808 sheet 77, offsets, fields and resets):
 * offset, reset, mask.
 */
static const uint32_t j784s4_main_clk_regs[][3] = {
    { 0x8030, 0, 0xf },          /* GTC_CLKSEL */
    { 0x8090, 0, 0xf },          /* CPSW_CLKSEL (CPSW9G CPTS) */
    { 0x8094, 0, 0xf },          /* CPSW2_CLKSEL */
    { 0x80b0, 0, 0x3 },          /* EMMC0_CLKSEL */
    { 0x80b4, 1, 0x10003 },      /* EMMC1_CLKSEL, LB_CLKSEL bit 16 */
#define USART(n) { 0x81c0 + 4 * (n), 3, 0x10003 }  /* CLK_DIV_LD bit 16 */
    USART(0), USART(1), USART(2), USART(3), USART(4), USART(5), USART(6),
    USART(7), USART(8), USART(9),
#undef USART
#define MCAN(n) { 0x8480 + 4 * (n), 0, 0x3 }
    MCAN(0), MCAN(1), MCAN(2), MCAN(3), MCAN(4), MCAN(5), MCAN(6), MCAN(7),
    MCAN(8), MCAN(9), MCAN(10), MCAN(11), MCAN(12), MCAN(13), MCAN(14),
    MCAN(15), MCAN(16), MCAN(17),
#undef MCAN
};

static const uint32_t j784s4_mcu_clk_regs[][3] = {
    { 0x8020, 0, 0x3 },          /* MCU_MCAN0_CLKSEL */
    { 0x8024, 0, 0x3 },          /* MCU_MCAN1_CLKSEL */
    { 0x8030, 0, 0x11 },         /* MCU_OSPI0_CLKSEL, LOOPCLK_SEL bit 4 */
    { 0x8034, 0, 0x11 },         /* MCU_OSPI1_CLKSEL */
    /*
     * MCU_ENET_CLKSEL: CPTS_CLKSEL bits 11:8 (reset Fh, MCU_SYSCLK0 / 2,
     * TISCI 63/3 parent 19) and RMII_CLK_SEL bit 0 (sheet 76 l.50358).
     */
    { 0x8050, 0xf00, 0xf01 },
};

/*
 * Clock selects outside the clock partition that TRM Table 5-35 names as a
 * TISCI mux's Mux Select (sheet 76 offsets, fields, resets 0; the clock
 * engine links them, tools/clk/j784s4-mux-links.py): USB0_CTRL SERDES_SEL
 * (bit 27, the USB0 PIPE clocks' SERDES0/SERDES4 select) and MCU_SPI1_CTRL
 * SPI1_LINKDIS (bit 0: MCSPI3's and MCU_MCSPI1's CLKSPII select), added
 * before the sheet-76 stubs so that they are stored, not stubs.
 * TIMERn_CTRL / MCU_TIMERn_CTRL (CASCADE_EN bit 8, CAP_SEL) are stored by
 * ti-j784s4-ctrlmmr-regs.c.inc with the same masks.
 */
static const uint32_t j784s4_main_ctrl_sel_regs[][3] = {
    { 0x4000, 0, 0x08000000 },
};

static const uint32_t j784s4_mcu_ctrl_sel_regs[][3] = {
    { 0x4060, 0, 0x1 },
};

/*
 * The other CTRL_MMR clock selects, dividers and gates. Those a clock
 * engine link names (hw/misc/ti-dmsc-j784s4-clk.c: OBSCLK0_CTRL,
 * MCU_OBSCLK_CTRL OUT_MUX_SEL, AUDIO_REFCLKn_CTRL, MCASPn_AHCLKSEL,
 * UFS0_CLKSEL, VPAC_CLKSEL, DSS_DISPC0_CLKSEL1-3, ...) move TISCI's mux;
 * the rest are stored only (j784s4_clk_reg_stub(): LOG_UNIMP once), their
 * clocks reaching nothing QEMU models: the pins (OBSCLK1, CLKOUT, PCIe
 * REFCLK out, DPI0 external clock and edges), the eFuse controller, the
 * MCSPI master loopback, eDP's warm-reset switch, the WKUP_UART0 and
 * WKUP_GPIO functional clocks, the SYSCLK gates and the NOGATE overrides.
 */
/* HW-VERIFY(clk): OBSCLK1_CTRL CLK_SEL (C7x / A72 cluster observation clocks), CLKOUT_CTRL, PCIE_REFCLKn_CLKSEL (ACSPCIE pad mux, OUT_CLK_EN), DPI0_CLK_CTRL (EXT_CLKSEL, data/sync edges), EDP0_CLK_CTRL, EFUSE_CLKSEL and MCU_EFUSE_CLKSEL, SPI3_CLKSEL and MCU_SPI1_CLKSEL MSTR_LB_CLKSEL only store their R/W fields: no modelled device reads them, and TISCI's BOARD0 OBSCLK1_IN (157/280) lists OBSCLK0's 32 sources, not OBSCLK1_CTRL's four, so it is left unlinked; TI: sheet 76 per register (field lists), TISCI clocks.html (157/280 parents 281-312); check: none needed for software (pins and controllers QEMU has no model of); for OBSCLK1, SET_CLOCK_PARENT 157/280 to parent 282 and read 0x00108004 and 0x00108000 */
/* HW-VERIFY(clk): WKUP_USART_CLKSEL (WKUP_UART0 FCLK before WKUP_PER_CLKSEL: MCU PLL1 HSDIV3 or MAIN PLL1 HSDIV5) and WKUP_GPIO_CLKSEL (MCU_SYSCLK0 / 8, CLK_32K, CLK_12M_RC) are stored only: TISCI gives WKUP_UART0 parent 1 WKUP_USART_CLKSEL_OUT0 a fixed 96 MHz and WKUP_GPIO0/1 no mux, and the UART and GPIO models take no rate from them; TI: sheet 76 WKUP_USART_CLKSEL, WKUP_GPIO_CLKSEL; TRM SPRUJ52E Table 5-35 (WKUP_UART_0 FCLK, WKUP_GPIO_0 VBUS_CLK); check: write WKUP_USART_CLKSEL 0x43008064 = 1 and GET_FREQ (0x010e) 397/1: 96000000 unchanged means TISCI does not follow it either */
/* HW-VERIFY(clk): MAIN_SYSCLK_CTRL SYSCLK0_GATE / SYSCLK1_GATE, and the six *_CLKGATE_CTRL NOGATE overrides only store: a gated MAIN_SYSCLK0 would stop every MAIN bus (no model of a hung SoC), and auto clock gating is invisible to software; the NOGATE resets are the sheet's (fields marked "X, efuse" read as the sheet's whole-register reset); TI: sheet 76 MAIN_SYSCLK_CTRL, WKUP/MCU/MAIN_CLKGATE_CTRLn; check: on an EVM read 0x43018280-0x43018294 after power-on and compare with 33h, 3h, 1A0010A0h, 8h, 0, 0 */
#include "ti-j784s4-clk-regs.c.inc"

/*
 * WKUP_CTRL_MMR0 partition 6: the POR module and the POKs (power-OK
 * voltage monitors), as plain stored registers { offset, reset, mask }.
 * Offsets, resets and R/W fields from TI's register workbook
 * J784S4_Registers_Public_20250808.xlsx, sheet 76 "CTRL_MMR0" (the rows
 * with the WKUP_CTRL_MMR0 column filled; names there CTRL_MMR_CFG0_*),
 * measured; TRM SPRUJ52E 5.2.3.1 agrees on the fields.
 * Each POK *_UV/OV_CTRL and POR_POK*_CTRL: HYST_EN (31, reset 1),
 * OVER_VOLT_DET (7) and POK_TRIM (6:0); the sheet gives bits 7:0 reset
 * "X" (efuse): a real chip's trim is unknown, the model keeps 0.
 * POR_STAT (read only) reads a healthy chip: BGOK (8) 1, SOC_POR (4) 0,
 * functional mode (the sheet's resets are "X"; inferred). POK_ISO_ACTION
 * STAT reads 0 (no POK event isolates anything), POK_ISO_ACTION_CLR is
 * write-1-to-clear and reads 0: both mask 0, writes ignored.
 * TI's SDL (POK IP V1, SDL_POK_verifyConfig) reads its writes back, so
 * writable bits must store. Every register is also at its Proxy1 address,
 * offset + 0x2000 (sheet 76 lists them all again as *_PROXY at
 * 0x1a000-0x1a38c, same resets; TRM 5.1.2.4: the same register), via the
 * ctrl-mmr's "proxy-partitions" bit 6. The supervision effect (each POK
 * compares its supply with its POK_TRIM threshold, the PRG samples and
 * deglitches it, a failure pulses a WKUP_ESM0 event) is
 * hw/arm/ti-j784s4-pok.c, also the POK isolation status (POK_ISO_*:
 * ACTION_STAT set by a selected VDD_CORE event, ACTION_CLR clears it).
 * Not modelled: POR_CTRL's overrides and TRIM_SEL, POR_BANDGAP_CTRL (the
 * bandgap trims), the isolation's effect on the bus.
 */
static const uint32_t j784s4_wkup_pok_regs[][3] = {
    { 0x18000, 0x10, 0x3f3f0090 },       /* POR_CTRL */
    /* HW-VERIFY(ctrl): POR_STAT reads 0x00000100 on a running chip: BGOK (bit 8) 1, SOC_POR (bit 4) 0, every other bit 0; TI: workbook sheet 76 gives the POR_STAT fields reset X and TRM SPRUJ52E 5.2.3.1.3 describes the bandgap-OK flag; no running value is given; check: U-Boot md.l 0x43018004 1 or Linux devmem2 0x43018004 w: the model is right at 0x00000100 */
    { 0x18004, 0x100, 0 },               /* POR_STAT: BGOK, functional */
    { 0x18010, 0x80000000, 0x80000001 }, /* POK_VDDA_PMIC_IN_CTRL */
    { 0x18014, 0x80000000, 0x800000ff }, /* POK_VDDSHV_WKUP_GEN_UV_CTRL */
    { 0x18018, 0x80000000, 0x800000ff }, /* POK_VDDR_MCU_UV_CTRL */
    { 0x1801c, 0x80000000, 0x800000ff }, /* POK_VMON_CAP_MCU_GEN_UV_CTRL */
    { 0x18020, 0x80000000, 0x800000ff }, /* POK_VDD_MCU_OV_CTRL */
    { 0x18024, 0x80000000, 0x800000ff }, /* POK_VDDSHV_WKUP_GEN_OV_CTRL */
    { 0x18028, 0x80000000, 0x800000ff }, /* POK_VDDR_MCU_OV_CTRL */
    { 0x1802c, 0x80000000, 0x800000ff }, /* POK_VMON_CAP_MCU_GEN_OV_CTRL */
    { 0x18080, 0x80000000, 0x800000ff }, /* POR_POKHV_UV_CTRL */
    { 0x18084, 0x80000000, 0x800000ff }, /* POR_POKLVB_UV_CTRL */
    { 0x18088, 0x80000000, 0x800000ff }, /* POR_POKLVA_OV_CTRL */
    { 0x1808c, 0, 0xfffff },             /* POR_BANDGAP_CTRL */
    { 0x18110, 0x80000000, 0x800000ff }, /* POK_VDD_CORE_UV_CTRL */
    { 0x18114, 0x80000000, 0x800000ff }, /* POK_VDD_CPU_UV_CTRL */
    { 0x18118, 0x80000000, 0x800000ff }, /* POK_VMON_EXT_UV_CTRL */
    { 0x1811c, 0x80000000, 0x800000ff }, /* POK_VDDR_CORE_UV_CTRL */
    { 0x18120, 0x80000000, 0x800000ff }, /* POK_VDD_CORE_OV_CTRL */
    { 0x18124, 0x80000000, 0x800000ff }, /* POK_VDD_CPU_OV_CTRL */
    { 0x18128, 0x80000000, 0x800000ff }, /* POK_VMON_EXT_OV_CTRL */
    { 0x1812c, 0x80000000, 0x800000ff }, /* POK_VDDR_CORE_OV_CTRL */
    { 0x18130, 0x80000000, 0x800000ff }, /* POK_VMON_EXT_MAIN1P8_UV_CTRL */
    { 0x18134, 0x80000000, 0x800000ff }, /* POK_VMON_EXT_MAIN1P8_OV_CTRL */
    { 0x18138, 0x80000000, 0x800000ff }, /* POK_VMON_EXT_MAIN3P3_UV_CTRL */
    { 0x1813c, 0x80000000, 0x800000ff }, /* POK_VMON_EXT_MAIN3P3_OV_CTRL */
    { 0x18140, 0x80000000, 0x800000ff }, /* POK_VDD_CPU1_UV_CTRL */
    { 0x18144, 0x80000000, 0x800000ff }, /* POK_VDD_CPU1_OV_CTRL */
    /*
     * PRG_PP_*_CTRL: POK_PP_EN (19, not POR), DEGLITCH_SEL (17:16, reset
     * 2 = 15 us), POK_EN_SEL (15), OV_SEL (MCU 10:8, MAIN 14:8) and the
     * detection enables (reset 1). The sheet's non-zero "resets" of the
     * reserved top fields are ignored: the register resets are these.
     */
    /* HW-VERIFY(ctrl): for the 67 sheet-76 registers whose reserved-field resets do not add up to the register's Reset (MMR_CFG1, POR_RST_CTRL, MAIN_WARM_RST_CTRL, MCU_WARM_RST_CTRL, PRG_PP_MCU/POR/MAIN_CTRL, PMCTRL_SYS, MAIN_PLLn_CLKSEL, USB0_PHY_CTRL and others) the register-level Reset is the reset value and the reserved bits read 0; TI: workbook J784S4_Registers_Public_20250808 sheet 76_CTRL_MMR0 contradicts itself there (POR_RST_CTRL reserved 15:13 reset Bh, PRG_PP_MAIN_CTRL reserved 31:20 reset 1B207h, against register Resets with those bits 0); check: U-Boot, as early as possible after power-on: md.l 0x43018170 1 (POR_RST_CTRL) reads 0x000f0000, md.l 0x43018210 1 (PRG_PP_MAIN_CTRL) 0x0002007f, md.l 0x43018200 1 (PRG_PP_MCU_CTRL) 0x00020007 if the model is right and no boot software wrote them (bits 15:13 or 31:20 set would mean the field resets are real) */
    { 0x18200, 0x20007, 0xb8707 },       /* PRG_PP_MCU_CTRL */
    { 0x18208, 0x2001f, 0x3801f },       /* PRG_PP_POR_CTRL */
    { 0x18210, 0x2007f, 0xbff7f },       /* PRG_PP_MAIN_CTRL */
    { 0x18380, 0, 0x3 },                 /* POK_ISO_EVENT_SEL */
    { 0x18384, 0, 0x1f0100 },            /* POK_ISO_ACTION_EN */
    { 0x18388, 0, 0 },                   /* POK_ISO_ACTION_STAT (R) */
    /* ACTION_CLR: stored for ti_j784s4_pok_write(), which zeroes it */
    { 0x1838c, 0, 0x6 },                 /* POK_ISO_ACTION_CLR */
};

/* POK supervision, the registers' effect: hw/arm/ti-j784s4-pok.c */

static void j784s4_clk_regs_add(QList *offs, QList *resets, QList *masks,
                                QList *allowed, const uint32_t (*r)[3],
                                unsigned n)
{
    for (unsigned i = 0; i < n; i++) {
        qlist_append_int(offs, r[i][0]);
        qlist_append_int(resets, r[i][1]);
        qlist_append_int(masks, r[i][2]);
        qlist_append_int(allowed, 0);
    }
}

static uint32_t j784s4_clk_reg_read(void *opaque, unsigned int dom,
                                    unsigned int slot, hwaddr offset)
{
    TIJ784S4State *s = opaque;
    uint32_t v = 0;

    switch (dom) {
    case TI_DMSC_REG_MAIN_MMR:
    case TI_DMSC_REG_MCU_MMR:
        ti_k3_ctrlmmr_rw_get(TI_K3_CTRLMMR(dom == TI_DMSC_REG_MCU_MMR ?
                                           s->mcu_ctrlmmr : s->main_ctrlmmr),
                             offset, &v);
        if (dom == TI_DMSC_REG_MAIN_MMR &&
            j784s4_usart_clk_ctrl_n(offset) >= 0) {
            /* the UART clock runs on the loaded divider */
            v = (v & ~3) | s->usart_div[j784s4_usart_clk_ctrl_n(offset)];
        }
        return v;
    case TI_DMSC_REG_WKUP_MMR:
        ti_k3_ctrlmmr_rw_get(&s->wkup_ctrlmmr, offset, &v);
        if (offset == J784S4_MCU_OBSCLK_CTRL) {
            /* MCU_OBSCLK_DIV_OUT0 runs on the loaded divider */
            v = deposit32(v, J784S4_MCU_OBSCLK_DIV_SHIFT, 4,
                          s->mcu_obsclk_div);
        }
        return v;
    case TI_DMSC_REG_MAIN_PLL:
        return ti_k3_pll_get_reg(&s->main_pll, slot, offset);
    case TI_DMSC_REG_MCU_PLL:
        return ti_k3_pll_get_reg(&s->mcu_pll, slot, offset);
    default: {
        /* PLLCTRL0 is pllctrl[1], WKUP_PLLCTRL0 pllctrl[0] */
        TIK3PllCtrlState *c =
            &s->pllctrl[dom == TI_DMSC_REG_MAIN_PLLCTRL ? 1 : 0];

        if (offset == TI_DMSC_PLLCTRL_SYSCLKOUT) {
            return ti_k3_pllctrl_pll_selected(c);
        }
        return ti_k3_pllctrl_div(c, offset == TI_DMSC_PLLCTRL_DIV(2));
    }
    }
}

static void j784s4_clk_reg_write(void *opaque, unsigned int dom,
                                 hwaddr offset, uint32_t value, uint32_t mask)
{
    TIJ784S4State *s = opaque;

    switch (dom) {
    case TI_DMSC_REG_MAIN_PLL:
        ti_k3_pll_set_reg(&s->main_pll, offset / TI_K3_PLL_STRIDE,
                          offset % TI_K3_PLL_STRIDE, value, mask);
        return;
    case TI_DMSC_REG_MCU_PLL:
        ti_k3_pll_set_reg(&s->mcu_pll, offset / TI_K3_PLL_STRIDE,
                          offset % TI_K3_PLL_STRIDE, value, mask);
        return;
    }
    if (dom == TI_DMSC_REG_WKUP_MMR) {
        ti_k3_ctrlmmr_rw_set(&s->wkup_ctrlmmr, offset, value, mask);
        if (offset == J784S4_MCU_OBSCLK_CTRL &&
            (mask & J784S4_MCU_OBSCLK_DIV_MASK)) {
            /* TISCI SET_FREQ of 157/192: the divider loaded, LD reads 1 */
            ti_k3_ctrlmmr_rw_get(&s->wkup_ctrlmmr, offset, &value);
            s->mcu_obsclk_div = extract32(value,
                                          J784S4_MCU_OBSCLK_DIV_SHIFT, 4);
            s->mcu_obsclk_ld = true;
            ti_k3_ctrlmmr_rw_set(&s->wkup_ctrlmmr, offset,
                                 J784S4_USART_CLK_DIV_LD,
                                 J784S4_USART_CLK_DIV_LD);
        }
        return;
    }
    ti_k3_ctrlmmr_rw_set(TI_K3_CTRLMMR(dom == TI_DMSC_REG_MCU_MMR ?
                                       s->mcu_ctrlmmr : s->main_ctrlmmr),
                         offset, value, mask);
    if (dom == TI_DMSC_REG_MAIN_MMR && j784s4_usart_clk_ctrl_n(offset) >= 0) {
        /*
         * TISCI SET_FREQ of a UART clock: the firmware loads the new
         * divider as sheet 76 says, CLK_DIV_LD cleared and then set
         * (the register reads CLK_DIV_LD 1 after it).
         */
        int n = j784s4_usart_clk_ctrl_n(offset);

        ti_k3_ctrlmmr_rw_set(TI_K3_CTRLMMR(s->main_ctrlmmr), offset,
                             J784S4_USART_CLK_DIV_LD,
                             J784S4_USART_CLK_DIV_LD);
        ti_k3_ctrlmmr_rw_get(TI_K3_CTRLMMR(s->main_ctrlmmr), offset, &value);
        s->usart_div[n] = value & 3;
        s->usart_div_ld |= BIT(n);
    }
}

/*
 * The PLLs' lock against their reference (TRM SPRUJ52E 5.4.7.2, 5.4.8.4.1.2.2):
 * a PLL whose reference is HFOSC0 (MAIN_PLLn_CLKSEL CLK_SEL 0; the MCU
 * PLLs unless the loss switch has moved them to CLK_12M_RC) cannot lock
 * while HFOSC0 has stopped; its lock-loss line goes to its ESM.
 */
static void j784s4_pll_lock_update(TIJ784S4State *s)
{
    for (int d = 0; d < 2; d++) {
        TIK3PllState *p = d ? &s->main_pll : &s->mcu_pll;

        if (!DEVICE(p)->realized) {
            continue;   /* a select written before the PLLs exist */
        }
        for (unsigned n = 0; n < p->num_cfg && n < TI_K3_PLL_MAX; n++) {
            if (p->cfg[n]) {
                qemu_set_irq(qdev_get_gpio_in_named(DEVICE(p), "ref-stopped",
                                                    n),
                             ti_dmsc_clk_pll_ref_stopped(&s->dmsc,
                                 d ? TI_DMSC_REG_MAIN_PLL : TI_DMSC_REG_MCU_PLL,
                                 n));
            }
        }
    }
}

static void j784s4_clk_changed(void *opaque)
{
    TIJ784S4State *s = opaque;

    j784s4_pll_lock_update(s);
    ti_dmsc_clk_regs_changed(&s->dmsc);
}

/*
 * "hfosc0-stopped" (bool, settable at run time): the board's HFOSC0
 * (WKUP_OSC0 crystal or clock) stops toggling, or runs again. TRM
 * SPRUJ52E 5.4.7.2: with MCU_PLL_CLKSEL[8] CLKLOSS_SWTCH_EN set the MCU
 * PLLs (and WKUP_PLLCTRL0's bypass) move to CLK_12M_RC, lose lock and
 * relock on it ("The PLL will relock to a new frequency based on 12.5
 * MHz"): their lock-loss lines (MCU_ESM0 events 0-2) pulse. Without the
 * switch they, and every MAIN PLL on HFOSC0, lose their reference: no
 * lock, lock-loss lines high (ESM0 events n, MCU_ESM0 0-2), outputs 0 Hz.
 * The loss is also "reported as an error to WKUP_ESM0 regardless of"
 * the switch: WKUP_HFOSC0_CLKLOSS is a level on WKUP_ESM0 event
 * J784S4_WKUP_ESM_HFOSC0_CLKLOSS, high while HFOSC0 is stopped (taken
 * again after a reset that cleared the ESM). TI names no input for it
 * (HW-VERIFY below): event 0, the lowest WKUP_ESM0 level input the
 * appendix leaves unnamed. From there WKUP_ESM0 interrupts the MCU R5FSS
 * (and WKUP_DMSC0) where software enables it, and drives
 * MCU_SAFETY_ERRORn low where software routes the event to the pin, as
 * 5.4.7.2 asks; the PLL lock-loss events (MCU_ESM0 ERR_O is WKUP_ESM0
 * event 63) still follow as well. Nothing else that runs on HFOSC0
 * itself (timers, MCAN clock selects, OBSCLK) is stopped: only the PLLs,
 * the PLL controllers' bypass and the DCCs' HFOSC0 source
 * (ti_dmsc_hfosc0_rate()).
 */
/* HW-VERIFY(clk): once HFOSC0 stops with CLKLOSS_SWTCH_EN set, the MCU PLLs stay on CLK_12M_RC only while HFOSC0 is stopped and go back to HFOSC0 when it toggles again (the detector's output is a level, not latched until a reset), and the relock on the RC oscillator is a single lock-loss pulse per PLL (MCU_ESM0 events 0-2 set once, LOCK reads 1 again after the lock window of 128 FPFD cycles, ti-k3-pll.c ti_k3_pll_relock()); TI: TRM SPRUJ52E 5.4.7.2 gives the switch, the lock loss and the relock, not what happens when HFOSC0 returns or how long the relock takes; check: not safely testable on an EVM (it needs the crystal stopped: a board with HFOSC0 fed from a signal generator on WKUP_OSC0_XI, MCU_PLL_CLKSEL 0x43008050 bit 8 set after unlocking WKUP partition 2, then switch the generator off and on while reading MCU_ESM0 RAW 0x40800400 and MCU PLL0 STAT 0x40d00024 over JTAG) */
/* HW-VERIFY(safety): the HFOSC0 loss is WKUP_ESM0 level event 0 in the model, high while HFOSC0 is stopped, whatever CLKLOSS_SWTCH_EN says; TI: TRM SPRUJ52E 5.4.7.2 and Figure 5-14 send WKUP_HFOSC0_CLKLOSS to WKUP_ESM0 "regardless of" the switch but neither the TRM nor the appendix interrupt sheet gives its event number (WKUP_ESM0 inputs 0-7, 13, 18 and 19 are unlisted; 0 is the model's choice) nor says whether it is a level or a pulse; check: with a signal generator on WKUP_OSC0_XI (as for the mark above) stop HFOSC0 and read WKUP_ESM0 RAW 0x42080400 over JTAG: the bit that sets, outside 17 (PORz timeout) and the MCU_ESM0 chain 63, is the event to wire; write it 1 (clear) with HFOSC0 still stopped: set again at once means a level */
#define J784S4_WKUP_ESM_HFOSC0_CLKLOSS  0

/* WKUP_HFOSC0_CLKLOSS to WKUP_ESM0: high while HFOSC0 is stopped. */
static void j784s4_hfosc0_clkloss_event(TIJ784S4State *s)
{
    if (s->esm[TI_J784S4_ESM_WKUP]) {
        qemu_set_irq(qdev_get_gpio_in(s->esm[TI_J784S4_ESM_WKUP],
                                      J784S4_WKUP_ESM_HFOSC0_CLKLOSS),
                     s->dmsc.hfosc0_stopped);
    }
}

/*
 * "hfosc1-hz" (uint32, settable at run time): the crystal or clock the
 * board puts on OSC1_XI/XO, 0 (the default) for none. TRM SPRUJ52E Table
 * 5-36 and 5.4.1: 19.2, 20, 24, 25, 26 or 27 MHz, or 22.5792 / 24.576 MHz
 * for audio; any other rate is refused. It runs only while HFOSC1_CTRL
 * says so (ti_dmsc_hfosc1_rate()) and feeds the MAIN PLLs whose CLKSEL
 * picks it and the DCCs' HFOSC1 input.
 */
static const uint32_t j784s4_hfosc1_rates[] = {
    19200000, 20000000, 24000000, 25000000, 26000000, 27000000,
    22579200, 24576000,
};

static void j784s4_get_hfosc1_hz(Object *obj, Visitor *v, const char *name,
                                 void *opaque, Error **errp)
{
    uint32_t hz = TI_J784S4(obj)->dmsc.hfosc1_hz;

    visit_type_uint32(v, name, &hz, errp);
}

static void j784s4_set_hfosc1_hz(Object *obj, Visitor *v, const char *name,
                                 void *opaque, Error **errp)
{
    TIJ784S4State *s = TI_J784S4(obj);
    uint32_t hz;
    bool ok = false;

    if (!visit_type_uint32(v, name, &hz, errp)) {
        return;
    }
    for (size_t i = 0; i < ARRAY_SIZE(j784s4_hfosc1_rates); i++) {
        ok |= hz == j784s4_hfosc1_rates[i];
    }
    if (hz && !ok) {
        error_setg(errp, "hfosc1-hz %u: not an HFOSC1 rate of TRM Table "
                   "5-36 (19.2, 20, 24, 25, 26, 27, 22.5792 or 24.576 MHz)",
                   hz);
        return;
    }
    s->dmsc.hfosc1_hz = hz;
    if (DEVICE(s)->realized) {
        j784s4_clk_changed(s);
    }
}

static bool j784s4_get_hfosc0_stopped(Object *obj, Error **errp)
{
    return TI_J784S4(obj)->dmsc.hfosc0_stopped;
}

static void j784s4_set_hfosc0_stopped(Object *obj, bool value, Error **errp)
{
    TIJ784S4State *s = TI_J784S4(obj);
    bool was = s->dmsc.hfosc0_stopped;

    ti_dmsc_set_hfosc0_stopped(&s->dmsc, value);
    if (!DEVICE(s)->realized || value == was) {
        return;
    }
    j784s4_hfosc0_clkloss_event(s);
    if (value) {
        /* every MCU PLL loses lock; the switch relocks it on the RC */
        for (unsigned n = 0; n < s->mcu_pll.num_cfg; n++) {
            qemu_set_irq(qdev_get_gpio_in_named(DEVICE(&s->mcu_pll),
                                                "ref-stopped", n), 1);
        }
    }
    j784s4_clk_changed(s);
}

/* From the DMSC: a TISCI parent change sets the select's register. */
static void j784s4_clksel_reflect(void *opaque, unsigned int n,
                                  uint32_t value, uint32_t mask)
{
    TIJ784S4State *s = opaque;
    bool mcu;
    hwaddr offset;

    if (n >= J784S4_CLKSEL_NUM) {
        return;
    }
    offset = j784s4_clksel_reg(n, &mcu);
    ti_k3_ctrlmmr_rw_set(TI_K3_CTRLMMR(mcu ? s->mcu_ctrlmmr :
                                       s->main_ctrlmmr),
                         offset, value, mask);
    if (n < TI_J784S4_TIMER_NUM) {
        j784s4_timer_edge_update(s, n);    /* a GENF parent, or none */
    }
}

/*
 * MAIN-domain reset.
 *
 * Domains: a SoC device whose first MMIO region is mapped in system
 * memory inside one of the windows below is MCU or WKUP, any other mapped
 * one MAIN. The windows are TRM SPRUJ52E Tables 2-2 (MCU Memory Map) and
 * 2-3 (WKUP Memory Map): 242 regions, merged where a gap holds no MAIN region of Table 2-1
 * (checked: the DMSC's firewall, ISC and QoS MMRs at 0x45000000,
 * 0x45800000 and 0x45d00000, WKUP side, carry MAIN names there; so do
 * the ISCs of MAIN blocks at 0x45840000-0x458DFFFF, Table 2-1 only: the
 * CBASS and NAVSS MODSS ISC devices among them stay in the window, kept,
 * see their HW-VERIFY lines; the main ring accelerator's
 * NAVSS0_UDMASS_RINGACC0_ISC, 0x45870000 32 KB, is cut out of the window,
 * MAIN, with the rest of the ring accelerator; NAVSS0_CRED, a modelled
 * MAIN block in that gap, is cut out below too). Devices
 * not mapped in system memory (the R5s' local views, unmapped ones) and
 * devices without MMIO are kept, except the MAIN R5s' VIMs and RATs,
 * reset by name.
 */
static const struct {
    uint64_t start, end;
} j784s4_mcu_wkup_windows[] = {
    /* HW-VERIFY(ctrl): a MAIN-domain reset (PORz pin, SW_MAIN_POR, SW_MAIN_WARMRST, RESET_REQz) resets exactly the blocks whose addresses are outside TRM Tables 2-2 (MCU) and 2-3 (WKUP): CTRL_MMR0 returns to its reset values while WKUP_CTRL_MMR0, MCU_CTRL_MMR0, MAIN2MCU_LVL_INTRTR0 (0x00a10000) and MAIN2MCU_PLS_INTRTR0 keep theirs; TI: TRM SPRUJ52E Table 5-29 says PORz resets the MAIN domain only; no list of blocks per reset domain is given (the memory map tables are taken as that list); check: JTAG on the MCU R5 with CTRL_MMR0 partition 1 (0x00105008 = 0x68ef3490, 0x0010500c = 0xd172bc5a) and WKUP partition 6 (0x43019008, 0x4301900c, same keys) unlocked: write 0x00104200 = 1 (TIMER0_CTRL), write a mux value to 0x00a10004 and note it, write 0x43018170 = 0x00060000 (SW_MAIN_POR: the A72 side dies), read both: the model is right if 0x00104200 reads 0 and 0x00a10004 kept its value */
    { 0x00a10000ULL, 0x00a10800ULL },    /* MAIN2MCU_LVL_INTRTR0 */
    { 0x00a20000ULL, 0x00a20800ULL },    /* MAIN2MCU_PLS_INTRTR0 */
    { 0x28380000ULL, 0x2bc00000ULL },    /* MCU_NAVSS0 */
    /* HW-VERIFY(dma): a MAIN-domain reset (PORz pin, SW_MAIN_POR, SW_MAIN_WARMRST, RESET_REQz) resets the main NAVSS ring accelerator's ISC registers (NAVSS0_UDMASS_RINGACC0_ISC, 0x45870000) with the rest of the ring accelerator, although they sit in the DMSC's ISC block; TI: TRM SPRUJ52E Table 2-1 lists them and Tables 2-2/2-3 do not (the memory map tables are this model's reset-domain list), no reset domain stated per ISC; check: JTAG on the MCU R5 with WKUP partition 6 unlocked (0x43019008 = 0x68ef3490, 0x4301900c = 0xd172bc5a): write 0x45870004 = 0x00010000 (RING_CONTROL2 of ring 0, VIRTID 1) and read it back, write 0x43018170 = 0x00060000 (SW_MAIN_POR), wait for 0x43018178 bit 0, read 0x45870004 again: 0 means the model is right, 0x00010000 that the ISC is kept (WKUP side) */
    { 0x40000000ULL, 0x45870000ULL },    /* MCU, WKUP, DMSC, MCU_FSS0 */
    { 0x45878000ULL, 0x458e8000ULL },    /* (RINGACC0_ISC: MAIN) */
    /*
     * NAVSS0_CRED (TRM Table 2-1 l.1053, 1 KB at 0x458e8000): a MAIN
     * Memory Map row inside the DMSC's ISC range, the BCDMA's credential
     * registers (sheet 165 CRED rows): MAIN, cut out of the window so the
     * BCDMA (all its other ranges MAIN) is one MAIN unit.
     */
    /* HW-VERIFY(dma): a MAIN-domain reset (SW_MAIN_POR, SW_MAIN_WARMRST, PORz) returns NAVSS0_CRED (0x458e8000, the BCDMA's CRED_j / CRED_VIRT_j) to its reset values like the rest of NAVSS0, although it lies among the DMSC's ISC registers; TI: Table 2-1 lists it in the MAIN map, no reset domain per region is given; check: JTAG on the MCU R5 with WKUP partition 6 unlocked (0x43019008 = 0x68ef3490, 0x4301900c = 0xd172bc5a): write a nonzero value to 0x458e8000 and read it back, write 0x43018170 = 0x00060000 (SW_MAIN_POR), read 0x458e8000 again: the model is right if it reads the reset value */
    { 0x458e8400ULL, 0x47200000ULL },
    /*
     * MCUM_MCU_ECC_AGGR0 (TRM Table 2-1 l.1124, 1 KB): the MCU domain's
     * interconnect ECC aggregator, its events go to MCU_ESM0 70/71
     * (appendix); taken as MCU domain (a reading).
     */
    /* HW-VERIFY(safety): MCUM_MCU_ECC_AGGR0 at 0x47200000 is in the MCU domain's reset: a MAIN-domain reset (SW_MAIN_WARMRST, SW_MAIN_POR) leaves its registers as they are; TI: TRM Table 2-1 lists it at an address inside the MAIN map and the appendix sends its events to MCU_ESM0 70/71; no document names its reset domain; check: from the MCU R5F (JTAG on core 0, or DM): write 1 to its ECC_SEC_ENABLE_SET_REG0 (0x47200080), do a MAIN warm reset (unlock 0x43019008 = 68EF3490, 0x4301900C = D172BC5A, then 6h to bits 19:16 of MAIN_WARM_RST_CTRL 0x43018174) and read 0x47200080 again: still 1 means the model is right */
    { 0x47200000ULL, 0x47200400ULL },
    { 0x50000000ULL, 0x60000000ULL },    /* MCU_FSS0 data */
    { 0x400000000ULL, 0x800000000ULL },  /* MCU_FSS0 data */
    { 0x4c3e000000ULL, 0x4c3e040000ULL }, /* MCU_CPT2_AGGR0 */
    { 0x5400000000ULL, 0x5402000000ULL }, /* MCU R5 caches */
};

#define J784S4_WKUP_RESET_SRC_STAT   0x50
/* MCU_PLL_CLKSEL / MAIN_PLLn_CLKSEL BYP_WARM_RST (sheet 76) */
#define J784S4_PLL_BYP_WARM_RST      (1u << 23)
#define J784S4_WKUP_MAIN_POR_TO_CTRL 0x18104
#define J784S4_WKUP_POR_RST_CTRL     0x18170
#define J784S4_WKUP_MAIN_WARM_RST    0x18174
#define J784S4_WKUP_MCU_WARM_RST  0x1817c  /* MCU_WARM_RST_CTRL, l.53673 */
/* PADCONFIGn of CTRL_MMR0 and WKUP_CTRL_MMR0 (sheet 76) */
#define J784S4_PADCONFIG_FIRST  0x1c000
#define J784S4_PADCONFIG_END    0x1d000
#define J784S4_WKUP_RST_STAT         0x18178
#define J784S4_SW_RST_FIELD          0x000f0000 /* SW_MAIN_POR, SW_WARMRST */
#define J784S4_SW_RST_GO             0x00060000 /* 4'b0110 */
#define J784S4_ISO_DONE_Z            0x1
#define J784S4_MCU_VIM_MAIN_PORZ_LATCHED 120 /* MCU_R5FSS0_COREn_INTR_IN_120 */
/* WKUP_RESETZ_SYNC0 MAIN_RESETZ_LATCHED: MCU_R5FSS0_COREn_INTR_IN_122 */
#define J784S4_MCU_VIM_MAIN_RESETZ_LATCHED 122
#define J784S4_WKUP_ESM_PORZ_TIMEOUT     17  /* WKUP_ESM0_ESM_LVL_EVENT_IN_17 */

static void j784s4_main_rst_latched(TIJ784S4State *s, int line, int level);
static void j784s4_resetstatz(TIJ784S4State *s, bool mcu, int level);

static bool j784s4_addr_is_main(uint64_t a)
{
    for (size_t i = 0; i < ARRAY_SIZE(j784s4_mcu_wkup_windows); i++) {
        if (a >= j784s4_mcu_wkup_windows[i].start &&
            a < j784s4_mcu_wkup_windows[i].end) {
            return false;
        }
    }
    return true;
}

/*
 * The reset unit of a memory region's owner: its ancestor right below
 * the SoC (the SoC's own child that holds it, e.g. main_mcan0 for its
 * m_can core), or the SoC itself for the regions it serves.
 */
static Object *j784s4_reset_unit(TIJ784S4State *s, Object *o)
{
    while (o && o->parent && o != OBJECT(s)) {
        if (o->parent == OBJECT(s)) {
            return o;
        }
        o = o->parent;
    }
    return o == OBJECT(s) ? o : NULL;
}

typedef struct J784S4DomainScan {
    TIJ784S4State *s;
    GHashTable *kept;   /* units with a range in an MCU/WKUP window */
    GHashTable *main;   /* units with a range outside them */
    GString *soc_regions; /* if set: the SoC's own MAIN ranges, listed */
    GHashTable *first;  /* unit -> its lowest address in the A72's view */
} J784S4DomainScan;

static bool j784s4_domain_range(Int128 start, Int128 len,
                                const MemoryRegion *mr, hwaddr off,
                                void *opaque)
{
    J784S4DomainScan *d = opaque;
    Object *unit = j784s4_reset_unit(d->s, mr->owner);

    bool main = j784s4_addr_is_main(int128_get64(start));

    /*
     * The unmodelled catch-all lies under the whole map, both domains:
     * no device of either, kept by the MAIN reset (its counts are the
     * run's), listed "soc-wide" with no address.
     */
    if (unit == OBJECT(&d->s->unmodelled)) {
        return false;
    }
    if (unit) {
        g_hash_table_add(main ? d->main : d->kept, unit);
        if (!g_hash_table_contains(d->first, unit)) {
            uint64_t *a = g_new(uint64_t, 1);

            *a = int128_get64(start);
            g_hash_table_insert(d->first, unit, a);
        }
    }
    if (unit == OBJECT(d->s) && main && d->soc_regions) {
        g_string_append_printf(d->soc_regions, "soc-region %s 0x%" PRIx64
                               " main-kept\n", memory_region_name(mr),
                               int128_get64(start));
    }
    return false;
}

/*
 * A PDMA has no range in the A72's view (its registers are PSI-L thread
 * registers, reached through a PSILCFG proxy): it is in the domain of the
 * NAVSS its threads belong to, TRM SPRUJ52E Table 5-71 (0x4300-0x47FF
 * NAVSS0: MAIN; 0x6000-0x7FFF MCU_NAVSS0, with MCU_PDMA0-2 and
 * MCU_PDMA_ADC at 0x7100-0x74FF: MCU), as Table 5-28 has the modules
 * (MAIN_PDMA_DEBUG_G0, MCAN_0, MCASP_0, UART_G0-G2 on MAIN_PSC_0;
 * MCU_PDMA_ADC_0, G0-G2 on WKUP_PSC_0).
 * HW-VERIFY(dma): PDMA_SPI_G0/G1 (PDMA9/10, threads 0x4600-0x463F) and both debug PDMAs (threads 0x4300-0x4305) are MAIN-domain modules that every MAIN-domain reset (PORz, RESET_REQz, SW_MAIN_POR, SW_MAIN_WARMRST) resets, the warm ones included, like the other PDMAs of NAVSS0; TI: Table 5-71 puts their threads in NAVSS0 (PDMA_MAIN_MISC, PDMA_MAIN_DEBUG); Table 5-28 has MAIN_PDMA_DEBUG_G0 on MAIN_PSC_0's debug LPSC (psc_mod_mnlp_main_debug_rst) and the MCAN, McASP and UART PDMAs on its always-on LPSC, no row for the SPI PDMAs or a second debug PDMA, and 5.3.7.5 step 3 lets a reset-isolated LPSC keep out of RESET_REQz without naming one; check: JTAG on the MCU R5 with WKUP partition 6 unlocked (0x43019008 = 0x68ef3490, 0x4301900c = 0xd172bc5a): through the PSILCFG proxy write word 0x400 (STATIC_TR) of threads 0x4600 and 0x4304 (CMDB 0x31F78104 = F0000400h, WDATA 0x31F78108 = 01000001h, CMDA 0x31F78100 = 80004600h, then the same with 80004304h), write 0x43018174 = 0x00060000 (SW_MAIN_WARMRST), wait until 0x43018178 bit 0 (MAIN_RST_DONE) reads 1, then read each word back (CMDB = F0000400h, CMDA = C0004600h / C0004304h; wait for CMDA bit 31 to clear and require bit 29 PROXY_TOUT 0; RDATA 0x31F78140): the model is right if both read 0
 */
static int j784s4_domain_pdma(Object *child, void *opaque)
{
    J784S4DomainScan *d = opaque;
    TIK3PdmaState *p = (TIK3PdmaState *)object_dynamic_cast(child,
                                                            TYPE_TI_K3_PDMA);
    uint32_t t;

    if (p) {
        t = (p->src_count ? p->src_first : p->dst_first) &
            ~TI_K3_PSIL_DST_THREAD;
        g_hash_table_add(t >= 0x6000 ? d->kept : d->main, child);
    }
    return 0;
}

/*
 * Which SoC children the MAIN reset takes (a rule of the model): a child
 * of the SoC is MAIN when the A72's view (system memory, the TRM's
 * map: aliases resolved to the region's owner) holds a range of it
 * outside the MCU/WKUP windows and none inside; MCU/WKUP when every range
 * is inside. A child with ranges on both sides (none today, see the
 * domain-map property) is kept. Children not in the A72's view: the
 * PDMAs (placed by their PSI-L threads, j784s4_domain_pdma()), the
 * A72s and the MAIN R5s (taken by hand below), split-irqs (no state).
 * The DMSC (WKUP) does its own MAIN part, ti_dmsc_main_reset().
 */
static void j784s4_domain_scan(TIJ784S4State *s, J784S4DomainScan *d)
{
    d->s = s;
    d->soc_regions = NULL;
    d->kept = g_hash_table_new(NULL, NULL);
    d->main = g_hash_table_new(NULL, NULL);
    d->first = g_hash_table_new_full(NULL, NULL, NULL, g_free);
    object_child_foreach(OBJECT(s), j784s4_domain_pdma, d);
    /*
     * The firewall overlays (hw/arm/ti-j784s4-fwl.c) lie over the
     * devices they guard and would hide them: out of the map for the
     * scan (a choice; for that moment the firewalls pass everything).
     */
    ti_j784s4_fwl_set_bypass(&s->fwl, true);
    WITH_RCU_READ_LOCK_GUARD() {
        flatview_for_each_range(
            address_space_to_flatview(&address_space_memory),
            j784s4_domain_range, d);
    }
    ti_j784s4_fwl_set_bypass(&s->fwl, false);
}

static void j784s4_domain_free(J784S4DomainScan *d)
{
    g_hash_table_destroy(d->kept);
    g_hash_table_destroy(d->main);
    g_hash_table_destroy(d->first);
}

static bool j784s4_unit_is_main(J784S4DomainScan *d, Object *unit)
{
    return unit != OBJECT(d->s) && unit != OBJECT(&d->s->dmsc) &&
           g_hash_table_contains(d->main, unit) &&
           !g_hash_table_contains(d->kept, unit);
}

static int j784s4_collect_dev(Object *o, void *opaque)
{
    if (object_dynamic_cast(o, TYPE_DEVICE) && DEVICE(o)->realized) {
        g_ptr_array_add(opaque, o);
    }
    return 0;
}

static int j784s4_collect_main(Object *child, void *opaque)
{
    J784S4DomainScan *d = ((void **)opaque)[0];
    GPtrArray *devs = ((void **)opaque)[1];

    if (j784s4_unit_is_main(d, child)) {
        j784s4_collect_dev(child, devs);
        object_child_foreach_recursive(child, j784s4_collect_dev, devs);
    }
    return 0;
}

/*
 * Reset the MAIN units and every device they are made of (their QOM
 * children: the 16550 core of a UART, the m_can core of an MCANSS),
 * each by itself: not through its buses, so off-chip devices on a MAIN
 * I2C/SPI/SD bus (the EVM's TCA6424, cards) are kept (a choice: their
 * board reset wiring is not in the documents we hold).
 * The three phases as resettable_reset() runs them, over the whole set.
 */
/* HW-VERIFY(ctrl): DDR and MSMC SRAM contents survive a MAIN-domain reset (PORz pin, SW_MAIN_POR, the MAIN warm resets) and the MCU R5 can go on running from DDR through it; TI: silent (TRM SPRUJ52E 5.3.7.4 gives the PORz sequence without a word on DDR retention; DDRSS and MSMC are MAIN-domain blocks); check: JTAG on the MCU R5 with WKUP partition 6 unlocked: write a pattern to 0x90000000 (DDR) and 0x70000000 (MSMC SRAM), write 0x43018170 = 0x00060000 (SW_MAIN_POR), read both back: the model is right if the patterns are intact and the reads do not abort (an abort or garbage means the DDR controller lost its setup) */
/* HW-VERIFY(board): a MAIN-domain reset does not reset the off-chip devices on MAIN buses (the EVM's TCA6424 I/O expander at main_i2c0 0x22, the SD and eMMC cards): they keep their state; TI: not established in this pass (mainrst.md: the EVM's board reset wiring is not in the documents held; the schematic shows which devices H_SOC_PORz reaches); check: EVM, U-Boot: i2c dev 0; i2c md 0x22 0x04 1 (TCA6424 output port 0, note it); change one unused output bit with i2c mw 0x22 0x04; trigger a MAIN reset from the MCU side (SW_MAIN_POR 0x43018170 = 0x00060000 by JTAG on the MCU R5, or an ESM_SOC error to the PMIC); when U-Boot is up again i2c md 0x22 0x04 1: the model is right if the changed value is still there */
static bool j784s4_rti_reset_isolated(TIJ784S4State *s, int i);

/*
 * @warm: a MAIN warm reset (RESET_REQz, SW_MAIN_WARMRST) gives the
 * modules MOD_G_RST only. MAIN_GTC_0 has no MOD_G_RST: TRM SPRUJ52E
 * Table 5-28 gives it MAIN_PLL_CTRL_0's rstctl_por_boot_cfg_rst_n and
 * MAIN_PSC_0's mod_por_rst_n, both POR resets, so it keeps counting
 * through a MAIN warm reset (5.3.7.3 step 1i lists it among the blocks a
 * warm reset leaves alone too). An RTI whose R5FSS is reset-isolated is
 * kept out of a warm reset too (j784s4_rti_reset_isolated()).
 */
/* HW-VERIFY(ctrl): a MAIN warm reset (RESET_REQz pin, SW_MAIN_WARMRST) does not reset the GTC: CNTCR, CNTFID0 and the count go on as before, while PORz and SW_MAIN_POR reset it; TI: TRM SPRUJ52E Table 5-28 lists only POR resets for MAIN_GTC_0 (por_boot_cfg_rst_n from MAIN_PLL_CTRL_0, mod_por_rst_n from MAIN_PSC_0) and 5.3.7.3 step 1i keeps the GTC over MCU_RESETz; 5.3.7.5 does not name the GTC; check: JTAG on the MCU R5 with WKUP partition 6 unlocked (0x43019008 = 0x68ef3490, 0x4301900c = 0xd172bc5a): read 0x00a90008/0x00a9000c (CNTCV) and 0x00a90000 (CNTCR, 3 under Linux), write 0x43018174 = 0x00060000 (SW_MAIN_WARMRST), wait for 0x43018178 bit 0, read them again: the model is right if CNTCR still reads 3 and the count is larger than before */
static void j784s4_main_reset_devices(TIJ784S4State *s, bool warm)
{
    J784S4DomainScan d;
    g_autoptr(GPtrArray) devs = g_ptr_array_new();
    void *op[2] = { &d, devs };

    j784s4_domain_scan(s, &d);
    object_child_foreach(OBJECT(s), j784s4_collect_main, op);
    j784s4_domain_free(&d);
    if (warm) {
        g_ptr_array_remove(devs, &s->gtc);
    }
    for (int i = 0; warm && i < TI_J784S4_RTI_NUM; i++) {
        if (s->rti[i] && j784s4_rti_reset_isolated(s, i)) {
            g_ptr_array_remove(devs, s->rti[i]);
        }
    }
    for (int ph = 0; ph < 3; ph++) {
        for (guint i = devs->len; i-- > 0;) {
            ResettableClass *rc = RESETTABLE_GET_CLASS(devs->pdata[i]);
            ResettablePhases *p = &rc->phases;

            if (ph == 0 && p->enter) {
                p->enter(devs->pdata[i], RESET_TYPE_COLD);
            } else if (ph == 1 && p->hold) {
                p->hold(devs->pdata[i], RESET_TYPE_COLD);
            } else if (ph == 2 && p->exit) {
                p->exit(devs->pdata[i], RESET_TYPE_COLD);
            }
        }
    }
    /* the stubbed blocks with TI's reset values (PCIE, USB, MCASP, ...) */
    ti_j784s4_unmodelled_reset_stubs(&s->unmodelled);
    /*
     * MAIN-reset blocks the scan keeps (their window is MCU-side): the
     * DMPAC SL2 ISCs (sheet 84: reset source main_srst_mod_g_rst_n)
     */
    {
        Object *isc = object_resolve_path_component(OBJECT(s),
                                                    "dmpac0-sl2-isc");

        if (isc) {
            device_cold_reset(DEVICE(isc));
        }
    }
}

static int j784s4_domain_line(Object *child, void *opaque)
{
    J784S4DomainScan *d = ((void **)opaque)[0];
    GString *out = ((void **)opaque)[1];
    bool m = g_hash_table_contains(d->main, child);
    bool k = g_hash_table_contains(d->kept, child);
    uint64_t *a = g_hash_table_lookup(d->first, child);

    if (!object_dynamic_cast(child, TYPE_DEVICE)) {
        return 0;
    }
    g_string_append_printf(out, "%s %s 0x%" PRIx64 " %s\n",
                           object_get_canonical_path_component(child),
                           object_get_typename(child), a ? *a : 0,
                           child == OBJECT(&d->s->unmodelled) ? "soc-wide" :
                           j784s4_unit_is_main(d, child) ? "main" :
                           m && k ? "mixed-kept" : k ? "mcu-wkup" :
                           "unmapped");
    return 0;
}

/*
 * "domain-map": one line per SoC child, "<name> <type> <lowest address
 * in the A72's view, 0 if none> <domain>", then
 * the SoC's own ranges outside the MCU/WKUP windows (kept by the MAIN
 * reset: their state is the SoC's, reset with the machine).
 */
static char *j784s4_get_domain_map(Object *obj, Error **errp)
{
    TIJ784S4State *s = TI_J784S4(obj);
    J784S4DomainScan d;
    GString *out = g_string_new(NULL);
    void *op[2] = { &d, out };

    j784s4_domain_scan(s, &d);
    object_child_foreach(obj, j784s4_domain_line, op);
    d.soc_regions = out;
    {
        RCU_READ_LOCK_GUARD();
        flatview_for_each_range(
            address_space_to_flatview(&address_space_memory),
            j784s4_domain_range, &d);
    }
    j784s4_domain_free(&d);
    return g_string_free(out, false);
}

static void j784s4_cpu_hold(ARMCPU *cpu)
{
    cpu_reset(CPU(cpu));
    arm_set_cpu_power_state(cpu, PSCI_OFF);
    CPU(cpu)->halted = 1;
}

/*
 * The PLLs over a warm reset (TRM SPRUJ52E 5.3.8, Tables 5-32 and 5-33;
 * sheet 76 MCU_PLL_CLKSEL / MAIN_PLLn_CLKSEL): no PLL is reset; MCU
 * PLL0-2 and MAIN PLL0, 4-9, 12, 14, 25-28 are bypassed while the reset
 * lasts (nothing to see in QEMU, where it takes no time) and the reset
 * sets their BYP_WARM_RST (bit 23), which with BYPASS_SW_OVRD (bit 31)
 * keeps them in bypass until software clears it (the clock engine,
 * TIDmscClkMap warm_byp_bits); in MAIN PLL1-3, 16, 17 and 19 ("reset
 * isolated") a MAIN warm reset clears it. The selects themselves are in
 * WKUP_CTRL_MMR0 and survive (MCU_PORz only resets them). @mcu: an MCU
 * warm reset (MCU_RESETz class: MCU_PLL_CLKSEL too, "set when an MCU warm
 * reset occurs"); @next: WKUP_CTRL_MMR0 is reset by it (the values are
 * taken at that reset), else they are written now.
 */
/* HW-VERIFY(clk): a MAIN-only warm reset (SW_MAIN_WARMRST, RESET_REQz) sets BYP_WARM_RST in the MAIN PLLs' selects only and leaves MCU_PLL_CLKSEL[23] and the MCU PLLs alone, while the device warm resets (MCU_RESETz, SW_MCU_WARMRST, WKUP_DMSC0's, the thermal reset) set it in MCU_PLL_CLKSEL as well; TI: sheet 76 MCU_PLL_CLKSEL ties bit 23 to "an MCU warm reset" and bit 31 to mcu_reset_z, while TRM SPRUJ52E Table 5-32 puts "MCU_RESETz or RESET_REQz" in one row with all MCU PLL outputs bypassed; check: in U-Boot unlock WKUP partition 2 (mw.l 0x43009008 0x68ef3490; mw.l 0x4300900c 0xd172bc5a) and clear MCU_PLL_CLKSEL bit 23 (mw.l 0x43008050 0x00000000), then a MAIN warm reset (unlock partition 6: mw.l 0x43019008 0x68ef3490; mw.l 0x4301900c 0xd172bc5a; mw.l 0x43018174 0x00060000) and read 0x43008050 over JTAG: bit 23 still 0 means the model is right */
/* HW-VERIFY(clk): MCU_PLL_CLKSEL and MAIN_PLLn_CLKSEL keep every field over a device warm reset (BYPASS_SW_OVRD, CLK_SEL, XREF_SEL, CLKLOSS_SWTCH_EN), BYP_WARM_RST then set (bypassed group) or cleared (MAIN PLL1-3, 16, 17, 19); only MCU_PORz resets them; TI: TRM SPRUJ52E 5.3.8 needs BYPASS_SW_OVRD to survive ("This setting (with BYPASS_SW_OVRD = 1) maintains the bypass state after the warm reset is released"), sheet 76 says the warm reset sets or clears bit 23; silent on the other fields; check: EVM U-Boot: unlock WKUP_CTRL_MMR0 partition 2 (mw.l 0x43009008 0x68ef3490; mw.l 0x4300900c 0xd172bc5a), mw.l 0x43008094 0x00000000 then mw.l 0x43008094 0x80000000 (MAIN PLL5: bit 23 cleared, then OVRD set), unlock partition 6 (mw.l 0x43019008 0x68ef3490; mw.l 0x4301900c 0xd172bc5a), mw.l 0x4301817c 0x00060000 (SW_MCU_WARMRST), stop in U-Boot and md.l 0x43008094 1: 0x80800000 means the model is right (0x00800000: the register was reset) */
static void j784s4_pll_warm_reset(TIJ784S4State *s, bool mcu, bool next)
{
    TIK3CtrlMmrState *w = &s->wkup_ctrlmmr;
    const TIDmscClkMap *m = s->dmsc.clk_map;

    for (int n = -1; m && n < (int)s->main_pll.num_cfg && n < 32; n++) {
        hwaddr off = n < 0 ? m->mcu_ref_reg : m->main_ref_reg + 4 * n;
        bool byp = n < 0 || (m->warm_byp_main & (1u << n));
        uint32_t v;

        if ((n < 0 && !mcu) || (n >= 0 && !s->main_pll.cfg[n]) ||
            !ti_k3_ctrlmmr_rw_get(w, off, &v)) {
            continue;
        }
        v = byp ? v | J784S4_PLL_BYP_WARM_RST : v & ~J784S4_PLL_BYP_WARM_RST;
        if (next) {
            ti_k3_ctrlmmr_rw_next_reset(w, off, v);
        } else {
            ti_k3_ctrlmmr_rw_set(w, off, v, J784S4_PLL_BYP_WARM_RST);
        }
    }
    if (mcu) {
        ti_k3_pll_keep_on_reset(&s->mcu_pll);
    }
    ti_k3_pll_keep_on_reset(&s->main_pll);
    if (!next) {
        j784s4_clk_changed(s);      /* the bypasses take effect now */
    }
}

/*
 * A MAIN R5F core (entry @i, 2-7: R5FSS0-2 cores 0 and 1) whose LPSC
 * (PSC0 93/94, 96/97, 122/123, TRM SPRUJ52E Table 5-11) has MDCTL.RESETISO
 * set: a MAIN warm reset leaves it running, with its VIM and RAT (TRM
 * SPRUJ52E 5.3.7.5 step 3 and its Note: with LPSC 93 and 94 isolated
 * "resets and clocks are not affected by the RESET_REQz signal"); the PSC
 * keeps the LPSC (ti_k3_psc_next_reset_warm()), the DMSC the core's state
 * (ti_dmsc_r5_main_reset()). A MAIN power-on reset takes it as before.
 */
/* HW-VERIFY(r5f): a MAIN R5F core whose PSC0 LPSC has MDCTL.RESETISO set runs on through a MAIN warm reset (RESET_REQz, SW_MAIN_WARMRST) without losing its registers, its VIM or its RAT, and its TISCI device stays ON; TI: TRM SPRUJ52E 5.3.7.5 step 3 and its Note (isolated LPSCs 93 and 94: "resets and clocks are not affected"), 12.9.2.2.4 ("the R5FSS and the RTI are not reset"); whether the core's cluster-level logic (its SEC_MMR CLSTR config, the interconnect it fetches through in the MAIN domain) also stays up is not said; check: on the EVM, TI's SDK with MAIN R5FSS0 core 0 running a firmware that toggles a GPIO or counts in its TCM, with its device requested with MSG_FLAG_DEVICE_RESET_ISO (MDCTL_93 0x00400B74 bit 12 set), trigger SW_MAIN_WARMRST from the MCU R5 (unlock WKUP partition 6: 0x43019008 = 0x68ef3490, 0x4301900c = 0xd172bc5a; 0x43018174 = 0x00060000): the model is right if the core's counter keeps rising across the reset */
static bool j784s4_main_r5_reset_isolated(TIJ784S4State *s, int i)
{
    static const uint8_t lpsc[] = { 93, 94, 96, 97, 122, 123 };

    return i >= 2 && (size_t)(i - 2) < ARRAY_SIZE(lpsc) &&
           ti_k3_psc_module_reset_iso(&s->main_psc, lpsc[i - 2]);
}

static void j784s4_main_reset_bh(void *opaque)
{
    TIJ784S4State *s = opaque;
    TIK3CtrlMmrState *w = &s->wkup_ctrlmmr;
    bool running = runstate_is_running();
    uint32_t src = s->main_rst_src;
    bool warm;

    s->main_rst_pending = false;
    s->main_rst_src = 0;
    s->main_por_latched = false;
    s->main_warm_latched = false;
    timer_del(s->main_por_timer);
    /* PORz / RESET_REQz propagated: the latches and the timeout fall */
    j784s4_main_rst_latched(s, J784S4_MCU_VIM_MAIN_PORZ_LATCHED, 0);
    j784s4_main_rst_latched(s, J784S4_MCU_VIM_MAIN_RESETZ_LATCHED, 0);
    qemu_set_irq(qdev_get_gpio_in(s->esm[TI_J784S4_ESM_WKUP],
                                  J784S4_WKUP_ESM_PORZ_TIMEOUT), 0);
    if (running) {
        pause_all_vcpus();
    }
    /* HW-VERIFY(tisci): after a MAIN-domain reset (PORz pin, SW_MAIN_POR, SW_MAIN_WARMRST, RESET_REQz) the A72 cores stay off until a host sends TISCI SET_DEVICE ON for their devices (202-209): TI's DM firmware on the MCU R5F, which runs on through the reset, does not start the A72 boot chain again by itself; TI: silent in what the repo holds (the TRM's reset chapter gives the domains and their isolation, not what the DM does after a MAIN reset); the model's reading; check: on an EVM booted with TI's SDK, JTAG on the MCU R5F, unlock WKUP_CTRL_MMR0 partition 6 (0x43019008 = 0x68ef3490, 0x4301900c = 0xd172bc5a) and write 0x43018174 = 0x00060000 (SW_MAIN_WARMRST; the MAIN domain resets, Linux dies): the model is right if no new TF-A, U-Boot or Linux output comes on the main UART and the A72 cores read as held in reset in the debugger */
    for (int i = 0; i < s->a72_num; i++) {
        j784s4_cpu_hold(&s->a72[i]);
    }
    warm = (src & (TI_J784S4_RST_SRC_SW_MAIN_WARMRST |
                   TI_J784S4_RST_SRC_RESET_REQZ_PIN)) &&
           !(src & (TI_J784S4_RST_SRC_PORZ_PIN |
                    TI_J784S4_RST_SRC_SW_MAIN_POR));
    for (int i = 2; i < TI_J784S4_R5F_NUM; i++) {
        if (object_dynamic_cast(OBJECT(&s->r5[i].cpu), TYPE_ARM_CPU) &&
            DEVICE(&s->r5[i].cpu)->realized &&
            !(warm && j784s4_main_r5_reset_isolated(s, i))) {
            j784s4_cpu_hold(&s->r5[i].cpu);
            device_cold_reset(DEVICE(&s->r5[i].vim));
            device_cold_reset(DEVICE(&s->r5[i].rat));
        }
    }
    if (warm) {
        /* a MAIN warm reset: ESM0 sees ESM_RST (INFO.LAST_RESET 1) */
        ti_k3_esm_next_reset_warm(TI_K3_ESM(s->esm[TI_J784S4_ESM_MAIN]));
        j784s4_pll_warm_reset(s, false, false);
        /* reset-isolated LPSCs and their domains are spared */
        ti_k3_psc_next_reset_warm(&s->main_psc);
    }
    j784s4_main_reset_devices(s, warm);
    j784s4_usart_div_resync(s, false);
    s->main_psc.warm_next = false;
    j784s4_mtog_reset(s, false);
    j784s4_timerio_resync(s);
    j784s4_mcasp_axr_update(s);     /* MCASPn_CTRL back to 0 */
    j784s4_atl_ws_update(s);
    ti_dmsc_main_reset(&s->dmsc);
    /* a MAIN domain reset sets these bits back to 4'b1111 (sheet 76) */
    ti_k3_ctrlmmr_rw_set(w, J784S4_WKUP_POR_RST_CTRL, J784S4_SW_RST_FIELD,
                         J784S4_SW_RST_FIELD);
    ti_k3_ctrlmmr_rw_set(w, J784S4_WKUP_MAIN_WARM_RST, J784S4_SW_RST_FIELD,
                         J784S4_SW_RST_FIELD);
    ti_k3_ctrlmmr_rw_set(w, J784S4_WKUP_RESET_SRC_STAT, src, src);
    /* bit 0: the MAIN domain warm reset has finished (sheet 76 l.53672) */
    ti_k3_ctrlmmr_rw_force(w, J784S4_WKUP_RST_STAT, 1, 1);
    j784s4_resetstatz(s, false, 1);
    s->main_resets++;
    s->main_last_rst_src = src;
    qemu_log_mask(CPU_LOG_RESET, "ti-j784s4: MAIN-domain reset %u, "
                  "RESET_SRC_STAT bits 0x%x\n", s->main_resets, src);
    if (s->main_reset_notify) {
        s->main_reset_notify(s->main_reset_opaque);
    }
    if (running) {
        resume_all_vcpus();
    }
}

void ti_j784s4_set_main_reset_notify(TIJ784S4State *s,
                                     void (*notify)(void *opaque),
                                     void *opaque)
{
    s->main_reset_notify = notify;
    s->main_reset_opaque = opaque;
}

/*
 * TRM SPRUJ52E 5.3.7.4: with POR_RST_ISO_DONE_Z clear (its reset value)
 * PORz propagates to the MAIN domain at once; set, it waits until
 * software clears it (after isolating WKUP/MCU) or MAIN_POR_TO_CTRL's
 * timeout (0 immediate, n * 100 us) runs out. Either way only MAIN is
 * reset (Table 5-29).
 *
 * WKUP_PORZ_SYNC0's outputs (appendix J784S4_Appendix_Public_20250628,
 * 002-interrupts-outputs.csv l.2282-2286, 001-interrupts-inputs.csv
 * l.2639, 7413, 7697): MAIN_PORZ_LATCHED to MCU_R5FSS0 CORE0 and CORE1
 * INTR_IN_120 (their VIMs, when the R5s are modelled; WKUP_TIFS0/HSM0
 * NVIC 176 have no CPU here), PORZ_TIMEOUT to WKUP_ESM0 level event 17.
 * TRM 5.3.7.4 step 1: the WKUP/MCU domain hardware sees the PORz,
 * interrupts WKUP_DMSC0 and the MCU, and holds the PORz low level in a
 * latch. No register clears it in the workbook
 * (sheet 76 searched for PORZ, LATCH): modelled as a level from the PORz
 * until it propagates to MAIN (the MAIN reset), and PORZ_TIMEOUT as a
 * level from the timeout until then (choices of the model).
 */
/* HW-VERIFY(ctrl): MAIN_PORZ_LATCHED (MCU_R5FSS0 VIM input 120) is a level that rises at the PORz pin event and falls by itself when the reset reaches the MAIN domain; PORZ_TIMEOUT (WKUP_ESM0 level event 17) rises when MAIN_POR_TO_CTRL's timeout runs out and falls at that same moment; TI: TRM SPRUJ52E 5.3.7.4 step 1 says the reset hardware latches the PORz low level and interrupts WKUP_DMSC0 and the MCU, and the appendix names the two lines; no clear register or release rule is given (sheet 76 searched for PORZ and LATCH); check: JTAG on MCU R5FSS0 core 0 with 0x43018170 = 0x000f0001 (POR_RST_ISO_DONE_Z) and 0x43018104 = 5: pulse PORz low; after the MAIN reset is over write 0x01000000 to 0x40f80464 (the core's VIM status of inputs 96-127, write 1 to clear bit 24) and 0x00020000 to 0x42080404 (WKUP_ESM0 status of events 0-31), then read the raw status words 0x40f80460 and 0x42080400: the model is right if bit 24 and bit 17 stay 0 (a line still high sets them again) */
static void j784s4_main_rst_latched(TIJ784S4State *s, int line, int level)
{
    for (int c = 0; c < MIN((int)s->r5f_num, 2); c++) {
        qemu_set_irq(qdev_get_gpio_in(DEVICE(&s->r5[c].vim), line), level);
    }
}

/*
 * A MAIN reset whose bottom half had not run when the state was saved
 * (main_rst_pending, migrated) runs once the VM does: not from post_load,
 * where the bottom half could run before the sections after the SoC's
 * (the board's) are loaded.
 */
static void j784s4_main_rst_vm_state(void *opaque, bool running,
                                     RunState state)
{
    TIJ784S4State *s = opaque;

    if (running && s->main_rst_pending) {
        qemu_bh_schedule(s->main_rst_bh);
    }
}

/* The MAIN reset propagates: MAIN_RST_DONE falls until the bottom half. */
static void j784s4_main_reset_start(TIJ784S4State *s)
{
    ti_k3_ctrlmmr_rw_force(&s->wkup_ctrlmmr, J784S4_WKUP_RST_STAT, 0, 1);
    j784s4_resetstatz(s, false, 0);
    s->main_rst_pending = true;
    qemu_bh_schedule(s->main_rst_bh);
}

/* HW-VERIFY(ctrl): POR_RST_ISO_DONE_Z = 1 holds SW_MAIN_POR back from the MAIN domain as it holds a PORz pin reset (until it is cleared or MAIN_POR_TO_CTRL times out), and SOC_WARMRST_ISO_DONE_Z = 1 holds SW_MAIN_WARMRST as it holds RESET_REQz (until it is cleared, no timeout); TI: TRM SPRUJ52E Table 5-29 calls SW_MAIN_POR equivalent to the PORz pin and SW_MAIN_WARMRST to RESET_REQz and points to 5.3.7.4 and 5.3.7.5, which give the hold for the pins; the workbook's POR_RST_ISO_DONE_Z and SOC_WARMRST_ISO_DONE_Z (sheet 76) say a POR or warm reset is blocked from MAIN without naming its source; whether the software requests go through the same hold is not said; check: JTAG on the MCU R5 with WKUP partitions 0 and 6 unlocked (0x43001008 = 0x68ef3490, 0x4300100c = 0xd172bc5a; 0x43019008 = 0x68ef3490, 0x4301900c = 0xd172bc5a): write 0x43000050 = 0x00000002 (clear SW_MAIN_WARMRST), 0x43018174 = 0x000f0001 (SOC_WARMRST_ISO_DONE_Z set), then 0x00060001 (SW_MAIN_WARMRST), wait 1 ms and read 0x43000050: the model is right if bit 1 is still 0 and the A72s still run, and bit 1 sets (the MAIN domain resets) only once 0x43018174 = 0x000f0000 is written */
/* HW-VERIFY(ctrl): MAIN_POR_TO_CTRL TIMEOUT_PER n holds a PORz for n x 100 us, 0 passes it at once, and 6 and 7 act as 5 (500 us); TI: TRM SPRUJ52E 5.3.5 and 5.3.7.4 and the workbook give 0 to 500 us in 100 us steps; the encoding of 6 and 7 is not given; check: scope on the EVM: from the MCU R5 with WKUP partition 6 unlocked write 0x43018104 = 7 and 0x43018170 = 0x000f0001 (POR_RST_ISO_DONE_Z), pull PORz low (H_SOC_PORz, the PMIC's nRSTOUT_SOC) and measure the delay until the MAIN domain's reset output pin falls: the model is right at about 500 us; side effect: resets the MAIN domain */
void ti_j784s4_main_reset_request(TIJ784S4State *s, uint32_t src)
{
    uint32_t ctrl = 0, to = 0;

    s->main_rst_src |= src;
    ti_k3_ctrlmmr_rw_get(&s->wkup_ctrlmmr, J784S4_WKUP_POR_RST_CTRL, &ctrl);
    if (src & TI_J784S4_RST_SRC_PORZ_PIN) {
        j784s4_main_rst_latched(s, J784S4_MCU_VIM_MAIN_PORZ_LATCHED, 1);
    }
    /*
     * TRM SPRUJ52E 5.3.7.5 step 1: the WKUP/MCU domain hardware sees the
     * RESET_REQz, interrupts WKUP_DMSC0 and MCU_R5FSS0, and holds the
     * RESET_REQz low level in a latch.
     * WKUP_RESETZ_SYNC0 MAIN_RESETZ_LATCHED (appendix 002-interrupts-
     * outputs, WKUP_RESETZ_SYNC0) to MCU_R5FSS0 CORE0/CORE1 INTR_IN_122
     * (WKUP_TIFS0/HSM0 NVIC 178: no CPU here), the same kind of level as
     * MAIN_PORZ_LATCHED: from the pin's fall until the reset reaches MAIN.
     */
    /* HW-VERIFY(ctrl): MAIN_RESETZ_LATCHED (MCU_R5FSS0 VIM input 122) rises at a RESET_REQz pin fall (not at SW_MAIN_WARMRST) and falls by itself when the warm reset reaches the MAIN domain, like MAIN_PORZ_LATCHED for PORz; TI: TRM SPRUJ52E 5.3.7.5 step 1 says the reset hardware latches the RESET_REQz low level and interrupts WKUP_DMSC0 and MCU_R5FSS0, the appendix names the line (WKUP_RESETZ_SYNC0_MAIN_RESETZ_LATCHED_OUT_0); no clear register or release rule is given; check: JTAG on MCU R5FSS0 core 0 with WKUP partition 6 unlocked (0x43019008 = 0x68ef3490, 0x4301900c = 0xd172bc5a) and 0x43018174 = 0x000f0001 (SOC_WARMRST_ISO_DONE_Z): pulse RESET_REQz low (the EVM's reset-request button or the PMIC line to it) and read the VIM raw status of inputs 96-127 (0x40f80460): bit 26 set; write 0x43018174 = 0x000f0000, wait for 0x43018178 bit 0, write 0x04000000 to 0x40f80464 and read 0x40f80460 again: the model is right if bit 26 stays 0 */
    if (src & TI_J784S4_RST_SRC_RESET_REQZ_PIN) {
        j784s4_main_rst_latched(s, J784S4_MCU_VIM_MAIN_RESETZ_LATCHED, 1);
    }
    /*
     * SW_MAIN_POR is "equivalent to PORz pin" (Table 5-29): held the same
     * way (5.3.7.4). SW_MAIN_WARMRST and RESET_REQz (5.3.7.5) wait for
     * MAIN_WARM_RST_CTRL SOC_WARMRST_ISO_DONE_Z to clear, no timeout.
     */
    if (src & (TI_J784S4_RST_SRC_SW_MAIN_WARMRST |
               TI_J784S4_RST_SRC_RESET_REQZ_PIN)) {
        uint32_t warm = 0;

        ti_k3_ctrlmmr_rw_get(&s->wkup_ctrlmmr, J784S4_WKUP_MAIN_WARM_RST,
                             &warm);
        if (warm & J784S4_ISO_DONE_Z) {
            s->main_warm_latched = true;
            return;
        }
    }
    if ((src & (TI_J784S4_RST_SRC_PORZ_PIN | TI_J784S4_RST_SRC_SW_MAIN_POR)) &&
        (ctrl & J784S4_ISO_DONE_Z)) {
        if (s->main_por_latched) {
            return;         /* a PORz already waits: this one joins it */
        }
        ti_k3_ctrlmmr_rw_get(&s->wkup_ctrlmmr, J784S4_WKUP_MAIN_POR_TO_CTRL,
                             &to);
        to &= 7;
        if (to) {
            s->main_por_latched = true;
            timer_mod(s->main_por_timer,
                      qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                      MIN(to, 5) * 100 * SCALE_US);
            return;
        }
    }
    j784s4_main_reset_start(s);
}

/*
 * TISCI SYS_RESET: WKUP_DMSC0's warm reset, "equivalent to MCU_RESETz"
 * (TRM SPRUJ52E Table 5-29), recorded as RESET_SRC_STAT WARM_OUT_RST
 * ("a SMS Warm reset occurred", sheet 76 l.51862; SMS read as WKUP_DMSC0,
 * the agent's reading).
 */
/* HW-VERIFY(ctrl): TISCI SYS_RESET is recorded as RESET_SRC_STAT bit 16 WARM_OUT_RST (the sheet's SMS warm reset read as WKUP_DMSC0's warm reset), never as bit 19 COLD_OUT_RST; TI: TRM SPRUJ52E Table 5-29 lists WKUP_DMSC0 warm and cold resets as equivalent to MCU_RESETz and workbook sheet 76 l.51862 says a SMS Warm reset occurred; neither ties the TISCI SYS_RESET message (0x0005) to one of the two bits; check: EVM: in U-Boot clear the causes (unlock WKUP partition 0: mw.l 0x43001008 0x68ef3490; mw.l 0x4300100c 0xd172bc5a; mw.l 0x43000050 0x01190b0b), boot Linux, reboot, stop in U-Boot, md.l 0x43000050 1: the model is right at 0x00010000 (0x00080000 would be the cold bit) */
void ti_j784s4_sys_reset(void *opaque)
{
    ti_j784s4_warm_reset_request(opaque, TI_J784S4_RST_SRC_WARM_OUT_RST);
}

/* HW-VERIFY(ctrl): a warm reset (SW_MCU_WARMRST, TISCI SYS_RESET, MCU_RESETz, thermal) keeps the RESET_SRC_STAT cause bits already set and adds its own; only MCU_PORz clears the register; TI: silent (TRM SPRUJ52E 5.3 Tables 5-29/5-30 and workbook sheet 76 l.51855-51872 list the write-1-to-clear cause bits, not which reset clears them); check: EVM: reboot once from Linux (TISCI SYS_RESET), stop in U-Boot and md.l 0x43000050 1 (expect bit 16; if it reads 0 TI's boot software clears the register and the check needs JTAG before the R5 SPL runs); do not clear it; unlock WKUP partition 6 (mw.l 0x43019008 0x68ef3490; mw.l 0x4301900c 0xd172bc5a); mw.l 0x4301817c 0x00060000 (SW_MCU_WARMRST: the board reboots); stop in U-Boot again, md.l 0x43000050 1: the model is right at 0x00010001, a chip that clears on warm reset reads 0x00000001 */
void ti_j784s4_warm_reset_request(TIJ784S4State *s, uint32_t src)
{
    uint32_t v = 0;

    /* a warm reset keeps the W1C cause bits (cleared only by MCU_PORz) */
    ti_k3_ctrlmmr_rw_get(&s->wkup_ctrlmmr, J784S4_WKUP_RESET_SRC_STAT, &v);
    ti_k3_ctrlmmr_rw_next_reset(&s->wkup_ctrlmmr, J784S4_WKUP_RESET_SRC_STAT,
                                v | src);
    qemu_log_mask(CPU_LOG_RESET, "ti-j784s4: warm reset, RESET_SRC_STAT "
                  "0x%x after it\n", v | src);
    /* HW-VERIFY(safety): the device warm resets (SW_MCU_WARMRST, MCU_RESETz, the thermal reset, the DMSC's warm reset) drive ESM_RST and not ESM_POR_RST on all three ESMs, and a MAIN-only warm reset (SW_MAIN_WARMRST, RESET_REQz) on ESM0: the registers reset, a pin asserted by an event stays asserted until a CLEAR, a forced pin (KEY Ah) is released; TI: TRM 12.10.2.3.3 "the error pin logic is only reset by a POR", Table 12-505 (ESM_RST and ESM_POR_RST) and Table 12-508; which device reset drives which of the two is not in one place; check: with the PMIC's ESM not started (or its nERR pins masked), raise a pin-enabled ESM0 event (see the RTI0 event 688 write below: mw.l 0x007006a0 00010000), then from the MCU R5F (JTAG, core 0) do a MAIN warm reset: unlock WKUP_CTRL_MMR0 partition 6 (0x43019008 = 68EF3490, 0x4301900C = D172BC5A) and write 6h to SW_WARMRST, bits 19:16 of MAIN_WARM_RST_CTRL (0x43018174); afterwards ESM0 PIN_STS (0x00700044) bit 0 = 0 and INFO (0x00700004) bit 31 = 1 mean the model is right */
    /* the ESMs see ESM_RST, not ESM_POR_RST: INFO.LAST_RESET, pin kept */
    for (int i = 0; i < 3; i++) {
        ti_k3_esm_next_reset_warm(TI_K3_ESM(s->esm[i]));
    }
    /*
     * TRM SPRUJ52E 5.3.7.3 1d: an MCU_RESETz-class warm reset (all the
     * callers: SW_MCU_WARMRST, WKUP_DMSC0 warm reset, the MCU_RESETz pin,
     * the VTM thermal reset, Table 5-29) leaves the I/O pad configuration
     * registers; the boot mode latches (1j) are read-only already.
     */
    ti_k3_ctrlmmr_keep_on_reset(&s->wkup_ctrlmmr, J784S4_PADCONFIG_FIRST,
                                J784S4_PADCONFIG_END);
    ti_k3_ctrlmmr_keep_on_reset(TI_K3_CTRLMMR(s->main_ctrlmmr),
                                J784S4_PADCONFIG_FIRST, J784S4_PADCONFIG_END);
    /*
     * 5.3.7.3 1c: nor the "power monitoring circuitry (Bandgap, POR, POK,
     * PGD, PRG)": WKUP_CTRL_MMR0 POR_CTRL to POK_*_OV_CTRL, POR_POK*_CTRL
     * and POR_BANDGAP_CTRL, the MAIN POKs, the glitch detectors'
     * *_GLDTC_CTRL/STAT and PRG_PP_*_CTRL keep their values.
     * HW-VERIFY(ctrl): the registers kept over an MCU_RESETz-class warm reset are WKUP_CTRL_MMR0 0x18000-0x1802C, 0x18080-0x1808C, 0x18110-0x18144, 0x18180-0x181D4 and 0x18200-0x18210 (not MAIN_VDOM_CTRL, TEMP_DIODE_TRIM, POK_ISO_*); TI: 5.3.7.3 1c names the circuitry not reset, silent on which registers; check: write POK_VDD_CORE_UV_CTRL (0x43018110) POK_TRIM to a non-reset value, write SW_WARMRST = 0110 in MCU_WARM_RST_CTRL (0x4301817C), read 0x43018110 after the reset (expected: the written value)
     */
    {
        static const hwaddr pm[][2] = {
            { 0x18000, 0x18030 }, { 0x18080, 0x18090 }, { 0x18110, 0x18148 },
            { 0x18180, 0x181d8 }, { 0x18200, 0x18214 },
        };

        for (int i = 0; i < ARRAY_SIZE(pm); i++) {
            ti_k3_ctrlmmr_keep_on_reset(&s->wkup_ctrlmmr, pm[i][0], pm[i][1]);
        }
    }
    /*
     * What the fuses and boot pins loaded stays (TRM SPRUJ52E 5.3.7.3,
     * "Blocks that are not reset: ... f. efuse Controller/storage ... j.
     * Boot Mode Latches"): the DMSC keeps the extended OTP MMRs' power-on
     * copy, and WKUP_DEVSTAT / MAIN_DEVSTAT keep what they hold, a value
     * software wrote included (sheet 76: their default is taken "when the
     * por_boot_cfg_srst_n input is de-asserted", a power-on reset). The
     * fuse-loaded CTRL_MMR registers are reset with their module and read
     * the unchanged fuse values again, so MCU MAC_ID0/1 return to the
     * fused address and take one write again (one write allowed per
     * module reset).
     * HW-VERIFY(efuse): a warm reset (MCU_RESETz, SW_MCU_WARMRST) leaves WKUP_DEVSTAT and MAIN_DEVSTAT as they were, a value software wrote included, and puts MCU MAC_ID0/1 back to the fused address with the one write allowed again; TI: TRM SPRUJ52E 5.3.7.3 lists the boot mode latches and the eFuse storage among the blocks MCU_RESETz does not reset, sheet 76 ties DEVSTAT's default to por_boot_cfg_srst_n and allows MAC_ID0/1 a single write per module reset; which reset the "module reset" of MCU_CTRL_MMR0 is, and whether DEVSTAT's register (not only the latch) survives, is not stated; check: U-Boot: mw.l 0x43000030 <value other than the pins'>; mw.l 0x40f00200 0x12345678 (after unlocking partition 0 of both); write 6h to MCU_WARM_RST_CTRL[3:0] (0x4301817c); after the reboot md.l 0x43000030 1 shows the written value and md.l 0x40f00200 1 the fused MAC if the model is right
     */
    ti_dmsc_next_reset_warm(&s->dmsc);
    if (ti_k3_ctrlmmr_rw_get(&s->wkup_ctrlmmr, J784S4_CTRLMMR_DEVSTAT, &v)) {
        ti_k3_ctrlmmr_rw_next_reset(&s->wkup_ctrlmmr, J784S4_CTRLMMR_DEVSTAT,
                                    v);
    }
    if (s->main_ctrlmmr &&
        ti_k3_ctrlmmr_rw_get(TI_K3_CTRLMMR(s->main_ctrlmmr),
                             J784S4_CTRLMMR_DEVSTAT, &v)) {
        ti_k3_ctrlmmr_rw_next_reset(TI_K3_CTRLMMR(s->main_ctrlmmr),
                                    J784S4_CTRLMMR_DEVSTAT, v);
    }
    /* the VTM sees its module reset, not its POR reset (sheet 249) */
    ti_k3_vtm_next_reset_warm(TI_K3_VTM(
        object_resolve_path_component(OBJECT(s), "wkup_vtm0")));
    /* the PLLs run on, their selects kept, BYP_WARM_RST set (5.3.8) */
    j784s4_pll_warm_reset(s, true, true);
    /*
     * 5.3.7.3 1i: nor the Global Timebase Counter: CNTCR, CNTFID0,
     * PUSHEVT and the count stay, the A72s' system counter runs on.
     * HW-VERIFY(a72): an MCU_RESETz-class warm reset (SW_MCU_WARMRST, TISCI SYS_RESET, the MCU_RESETz pin, the VTM thermal reset) leaves the GTC counting with CNTCR, CNTFID0 and PUSHEVT as software left them; TI: TRM SPRUJ52E 5.3.7.3 step 1i lists the GTC among the blocks MCU_RESETz does not reset, Table 12-485 names only GTC_POR_RST; check: EVM, U-Boot on the A72: md.l 0x00a90000 1 (CNTCR, 3 expected) and md.l 0x00a90008 2 (CNTCV), unlock WKUP partition 6 (mw.l 0x43019008 0x68ef3490; mw.l 0x4301900c 0xd172bc5a), mw.l 0x4301817c 0x00060000 (SW_MCU_WARMRST), stop in U-Boot again and read both: the model is right if CNTCR still reads 3 and CNTCV is larger than before by about the time the reboot took at 200 MHz
     */
    ti_k3_gtc_next_reset_warm(&s->gtc);
    /*
     * 5.3.7.3 1e: nor the SERDES: every WIZ and Torrent register, the lanes
     * and the PLL lock stay. CTRL_MMR0's SERDESn_LNm_CTRL lane selects are
     * the CTRL_MMR's and reset with it.
     * HW-VERIFY(serdes): an MCU_RESETz-class warm reset (SW_MCU_WARMRST, TISCI SYS_RESET, the MCU_RESETz pin, the VTM thermal reset) leaves every WIZ and Torrent register of SERDES0/1/2/4 as software left them (POR_EN, PHY_RESET_N, LANECTLn, the PHY's PLL lock), while MAIN_CTRL_MMR0's SERDESn_LNm_CTRL lane selects return to their reset; TI: TRM SPRUJ52E 5.3.7.3 step 1e lists the SERDES among the blocks MCU_RESETz does not reset, which of the SERDES's registers (the WIZ wrapper's too) and whether the CTRL_MMR lane selects count as "SERDES" silent; check: EVM, U-Boot on the A72 after Linux brought up PCIe on SERDES0 (or after mw.l 0x050605FC 0x12345678, SERDES0 DIAG_TEST): md.l 0x050605FC 1 and md.l 0x0506040C 1 (SERDES_RST), unlock WKUP partition 6 (mw.l 0x43019008 0x68ef3490; mw.l 0x4301900c 0xd172bc5a), mw.l 0x4301817c 0x00060000 (SW_MCU_WARMRST), stop in U-Boot again before any SERDES init and read both: the model is right if they still read as before
     */
    for (int i = 0; i < TI_J784S4_SERDES_NUM; i++) {
        if (s->serdes[i]) {
            ti_j7_serdes10g_next_reset_warm(TI_J7_SERDES10G(s->serdes[i]));
        }
    }
    qemu_system_reset_request(SHUTDOWN_CAUSE_GUEST_RESET);
}

/*
 * A power-on (MCU_PORz) requested while a warm reset is still pending: the
 * reset to come is the power-on, so the ESMs see ESM_POR_RST, the VTM its
 * POR reset and the DMSC loads the extended OTP MMRs again (TRM SPRUJ52E
 * Table 5-29: MCU_PORz resets all domains; 5.3.7.3 lists what only the
 * warm reset leaves). The CTRL_MMR values the warm request kept drop
 * too: RESET_SRC_STAT reads its POR value (the request's cause bit not
 * set, the earlier ones cleared: only MCU_PORz clears the register), and
 * the pad configuration, DEVSTAT (the boot pins again), the POR/POK
 * controls and the PLL bypass selects take their reset values; the PLLs
 * are reset (5.3.8 Table 5-32: MCU_PORz resets the MCU PLLs, PORz, which
 * MCU_PORz drives, the MAIN PLLs).
 */
void ti_j784s4_next_reset_cold(TIJ784S4State *s)
{
    ti_k3_ctrlmmr_next_reset_cold(&s->wkup_ctrlmmr);
    if (s->main_ctrlmmr) {
        ti_k3_ctrlmmr_next_reset_cold(TI_K3_CTRLMMR(s->main_ctrlmmr));
    }
    ti_k3_pll_next_reset_cold(&s->mcu_pll);
    ti_k3_pll_next_reset_cold(&s->main_pll);
    for (int i = 0; i < 3; i++) {
        ti_k3_esm_next_reset_cold(TI_K3_ESM(s->esm[i]));
    }
    ti_k3_vtm_next_reset_cold(TI_K3_VTM(
        object_resolve_path_component(OBJECT(s), "wkup_vtm0")));
    ti_dmsc_next_reset_cold(&s->dmsc);
    ti_k3_gtc_next_reset_cold(&s->gtc);
    for (int i = 0; i < TI_J784S4_SERDES_NUM; i++) {
        if (s->serdes[i]) {
            ti_j7_serdes10g_next_reset_cold(TI_J7_SERDES10G(s->serdes[i]));
        }
    }
}

static void j784s4_main_por_timeout(void *opaque)
{
    TIJ784S4State *s = opaque;

    if (s->main_por_latched) {
        qemu_set_irq(qdev_get_gpio_in(s->esm[TI_J784S4_ESM_WKUP],
                                      J784S4_WKUP_ESM_PORZ_TIMEOUT), 1);
        j784s4_main_reset_start(s);
    }
}

/*
 * HYPERNET_WAKE_CTRL (MCU_GEN_WAKE_CTRL: the sleep area below; sheet 76 l.58776-58779,
 * 58786-58789; HYPERNET's STATs l.58780-58785): MW_LOAD_EN (bit 0) going
 * 1 "loads and locks the mw field": STAT0 (+8) shows the latched MW and
 * load bit, STAT1 (+0xc) IO_MODE is 1 if MW (31:1) is the magic word
 * 2AAAAAAAh; while loaded MW cannot change; MW_LOAD_EN 0 unlocks (STAT0's
 * load bit 0, IO_MODE 0; U-Boot's AM62 wkup_ctrl_remove_can_io_isolation()
 * waits for IO_MODE to fall after
 * clearing it). The isolation itself has no effect in the model.
 */
#define J784S4_WKUP_HYPERNET_WAKE_CTRL 0x18300
#define J784S4_WAKE_MAGIC_WORD         0x2aaaaaaau

static void j784s4_wake_ctrl_write(TIJ784S4State *s, hwaddr ctrl,
                                   uint32_t value)
{
    TIK3CtrlMmrState *w = &s->wkup_ctrlmmr;
    uint32_t st0 = 0;

    ti_k3_ctrlmmr_rw_get(w, ctrl + 8, &st0);
    if ((value & 1) && (st0 & 1)) {
        /* loaded: MW stays */
        ti_k3_ctrlmmr_rw_force(w, ctrl, st0, 0xffffffff);
    } else if (value & 1) {
        ti_k3_ctrlmmr_rw_force(w, ctrl + 8, value, 0xffffffff);
        ti_k3_ctrlmmr_rw_force(w, ctrl + 0xc,
                               (value >> 1) == J784S4_WAKE_MAGIC_WORD, 1);
    } else {
        ti_k3_ctrlmmr_rw_force(w, ctrl + 8, 0, 1);
        ti_k3_ctrlmmr_rw_force(w, ctrl + 0xc, 0, 1);
    }
}

/*
 * The WKUP_CTRL_MMR0 power-management registers of the sleep area (sheet
 * 76 l.53276-53328, l.58786-58795;
 * docs/j784s4/blocks/clocks-reset-power/registers.md). PMCTRL_IO_0/1
 * (the safety-island and the VD_CORE IO daisy chains): the pad ring's
 * acknowledges follow their controls at once, IO_ISO_STATUS = IO_ISO_CTRL
 * (io_isoack), WUCLK_STATUS = WUCLK_CTRL (io_wuclkack), ISOCLK_STATUS =
 * ISOCLK_OVRD (io_isoclkack; ISOCLKIN is not otherwise driven: no
 * low-power entry), IO_ON_STATUS = 1 if none of the four is set (the
 * sheet's io_on_status equation). The pads themselves are not frozen
 * (logged). MCU_GEN_WAKE_CTRL: a 0 to 1 write of MW_LOAD_EN latches MW
 * and locks it (STAT0), the MCU_GENERAL IO mode (STAT1) is on while the
 * latched MW is 0x2AAAAAAA and MW_LOAD_EN stays 1; MW_LOAD_EN 0 releases
 * it (TI U-Boot 11.02.18 board/ti/j784s4/evm.c clear_isolation() writes
 * 0x55555554, 0x55555555, 0x55555554 and waits for STAT1 to clear).
 * HYPERNET_WAKE_CTRL (the MAIN HYPERNET pins) works the same way.
 * FW_CTRL_OUT0 reads the IO_PM_CTRL bits its SET/CLR pair stores; the
 * pads' deep-sleep values it would apply are not modelled (logged).
 */
#define J784S4_WKUP_FW_CTRL_OUT0        0x14040
#define J784S4_WKUP_FW_CTRL_OUT0_SET    0x14044
#define J784S4_WKUP_FW_CTRL_OUT0_CLR    0x14048
#define J784S4_WKUP_PMCTRL_IO_0         0x14084
#define J784S4_WKUP_PMCTRL_IO_1         0x14088
#define J784S4_WKUP_DEEPSLEEP_CTRL      0x18160
#define J784S4_PMCTRL_IO_ISO_STATUS     (1u << 25)
#define J784S4_PMCTRL_IO_ISO_CTRL       (1u << 24)
#define J784S4_PMCTRL_WUCLK_STATUS      (1u << 9)
#define J784S4_PMCTRL_WUCLK_CTRL        (1u << 8)
#define J784S4_PMCTRL_IO_ON_STATUS      (1u << 5)
#define J784S4_PMCTRL_ISOCLK_STATUS     (1u << 1)
#define J784S4_PMCTRL_ISOCLK_OVRD       (1u << 0)
#define J784S4_PMCTRL_IO_STATUS_BITS    (J784S4_PMCTRL_IO_ISO_STATUS | \
                                         J784S4_PMCTRL_WUCLK_STATUS | \
                                         J784S4_PMCTRL_IO_ON_STATUS | \
                                         J784S4_PMCTRL_ISOCLK_STATUS)
#define J784S4_WKUP_MCU_GEN_WAKE_CTRL   0x18310
#define J784S4_WKUP_MCU_GEN_WAKE_STAT0  0x18318
#define J784S4_WKUP_MCU_GEN_WAKE_STAT1  0x1831c
#define J784S4_MCU_GEN_WAKE_MAGIC       0x2aaaaaaau
#define J784S4_WKUP_HYPERNET_WAKE_CTRL  0x18300
#define J784S4_WKUP_HYPERNET_WAKE_STAT0 0x18308
#define J784S4_WKUP_HYPERNET_WAKE_STAT1 0x1830c

/* HW-VERIFY(sleep): the PMCTRL_IO_0/1 status bits follow their controls within the same write: IO_ISO_STATUS (bit 25) = IO_ISO_CTRL (24), WUCLK_STATUS (9) = WUCLK_CTRL (8), ISOCLK_STATUS (1) = ISOCLK_OVRD (0), and IO_ON_STATUS (5) is 1 while neither IO_ISO_CTRL nor ISOCLK_OVRD is set; TI: workbook sheet 76 l.53276-53328 describes the status bits as the pad ring's acknowledges (io_isoack, io_wuclkack, io_isoclkack) and gives an io_on_status equation; no delay is given; check: U-Boot with WKUP partition 5 unlocked (mw.l 0x43015008 0x68ef3490; mw.l 0x4301500c 0xd172bc5a): md.l 0x43014084 1 (bit 5 set at rest); write the value back with bit 8 (WUCLK_CTRL) set; md.l 0x43014084 1: the model is right if bit 9 already reads 1 on this first read; clear bit 8 again; do not set bit 24 here (it freezes the MCU/WKUP pads) */
static uint32_t j784s4_pmctrl_io_status(uint32_t ctrl)
{
    uint32_t st = 0;

    st |= ctrl & J784S4_PMCTRL_IO_ISO_CTRL ? J784S4_PMCTRL_IO_ISO_STATUS : 0;
    st |= ctrl & J784S4_PMCTRL_WUCLK_CTRL ? J784S4_PMCTRL_WUCLK_STATUS : 0;
    st |= ctrl & J784S4_PMCTRL_ISOCLK_OVRD ? J784S4_PMCTRL_ISOCLK_STATUS : 0;
    if (!(ctrl & (J784S4_PMCTRL_IO_ISO_CTRL | J784S4_PMCTRL_ISOCLK_OVRD))) {
        st |= J784S4_PMCTRL_IO_ON_STATUS;
    }
    return st;
}

bool ti_j784s4_wkup_pm_write(TIJ784S4State *s, hwaddr offset,
                             uint32_t value)
{
    TIK3CtrlMmrState *c = &s->wkup_ctrlmmr;
    static bool iso_logged, ds_logged;
    uint32_t v = 0;

    switch (offset) {
    case J784S4_WKUP_PMCTRL_IO_0:
    case J784S4_WKUP_PMCTRL_IO_1:
        ti_k3_ctrlmmr_rw_force(c, offset, j784s4_pmctrl_io_status(value),
                               J784S4_PMCTRL_IO_STATUS_BITS);
        if ((value & (J784S4_PMCTRL_IO_ISO_CTRL | 0x50)) && !iso_logged) {
            iso_logged = true;
            qemu_log_mask(LOG_UNIMP, "j784s4: PMCTRL_IO_%u IO isolation: "
                          "status follows, the pads are not frozen\n",
                          offset == J784S4_WKUP_PMCTRL_IO_1);
        }
        ti_j784s4_pad_wuen_written(s, offset == J784S4_WKUP_PMCTRL_IO_0);
        ti_j784s4_lpm_pmic_wake_update(s);
        return true;
    case 0x04004:   /* MAIN_PWR_CTRL: WAKE_EN forces PMIC_WAKE0 */
    case 0x04008:   /* MCU_PWR_CTRL: WAKE_EN forces PMIC_WAKE1 */
        ti_j784s4_lpm_pmic_wake_update(s);
        return false;
    case J784S4_WKUP_FW_CTRL_OUT0_SET:
    case J784S4_WKUP_FW_CTRL_OUT0_CLR:
        ti_k3_ctrlmmr_rw_get(c, J784S4_WKUP_FW_CTRL_OUT0_SET, &v);
        ti_k3_ctrlmmr_rw_force(c, J784S4_WKUP_FW_CTRL_OUT0, v & 3, 3);
        if ((v & 3) && !ds_logged) {
            ds_logged = true;
            qemu_log_mask(LOG_UNIMP, "j784s4: FW_CTRL_OUT0 IO_PM_CTRL 0x%x: "
                          "the pads' deep-sleep values are not applied\n",
                          v & 3);
        }
        return true;
    /* HW-VERIFY(sleep): MCU_GEN_WAKE_CTRL: a 0 to 1 write of MW_LOAD_EN (bit 0) latches MW (bits 31:1) into MCU_GEN_WAKE_STAT0 and sets MCU_GEN_WAKE_STAT1 bit 0 (IO mode) if MW is 2AAAAAAAh; writes with MW_LOAD_EN still 1 change nothing; writing MW_LOAD_EN = 0 clears STAT0 bit 0 and STAT1 bit 0 at once; TI: workbook sheet 76 l.58786-58795 gives the magic word and the load enable; the release by MW_LOAD_EN = 0 and its timing are TI U-Boot 11.02.18's expectation (board/ti/j784s4/evm.c clear_isolation() writes 0x55555554, 0x55555555, 0x55555554 and waits for STAT1 to clear); check: U-Boot with WKUP partition 6 unlocked (mw.l 0x43019008 0x68ef3490; mw.l 0x4301900c 0xd172bc5a): mw.l 0x43018310 0x55555554; mw.l 0x43018310 0x55555555; md.l 0x43018318 2: the model is right at 0x55555555 0x00000001; mw.l 0x43018310 0x55555554; md.l 0x43018318 2: 0x55555554 0x00000000; side effect: the MCU_GENERAL pads are latched in between */
    case J784S4_WKUP_MCU_GEN_WAKE_CTRL:
        ti_k3_ctrlmmr_rw_get(c, offset + 8, &v);
        if (!(value & 1)) {
            ti_k3_ctrlmmr_rw_force(c, offset + 8, 0, 1);
            ti_k3_ctrlmmr_rw_force(c, offset + 0xc, 0, 1);
        } else if (!(v & 1)) {
            ti_k3_ctrlmmr_rw_force(c, offset + 8, value, 0xffffffffu);
            ti_k3_ctrlmmr_rw_force(c, offset + 0xc,
                                   value >> 1 == J784S4_MCU_GEN_WAKE_MAGIC,
                                   1);
        } else {
            /* loaded: the load latches MW and locks it, so MW stays */

            ti_k3_ctrlmmr_rw_force(c, offset, v, 0xffffffffu);
        }
        return true;
    /*
     * HYPERNET_WAKE_CTRL (the MAIN HYPERNET pins): sheet 76 l.58776-58785
     * gives it the fields and wording of MCU_GEN_WAKE_CTRL (MW, MW_LOAD_EN;
     * STAT0 "the latched value of the mw field / mw_load_en bit", STAT1
     * bit 0 "HYPERNET IO mode enabled"): the same latch.
     */
    /* HW-VERIFY(sleep): HYPERNET_WAKE_CTRL latches as MCU_GEN_WAKE_CTRL does: a 0 to 1 write of MW_LOAD_EN (bit 0) latches MW into HYPERNET_WAKE_STAT0 and sets HYPERNET_WAKE_STAT1 bit 0 if MW is 2AAAAAAAh, MW is locked while MW_LOAD_EN is 1, MW_LOAD_EN = 0 clears STAT0 bit 0 and STAT1 bit 0; TI: workbook sheet 76 l.58776-58785 has the same field text as MCU_GEN_WAKE_*; the release is not described and no TI driver uses the group; check: U-Boot with WKUP partition 6 unlocked (mw.l 0x43019008 0x68ef3490; mw.l 0x4301900c 0xd172bc5a): mw.l 0x43018300 0x55555554; mw.l 0x43018300 0x55555555; md.l 0x43018308 2 reads 55555555 00000001 if the model is right; mw.l 0x43018300 0x55555554; md.l 0x43018308 2 reads 55555554 00000000 (the HYPERNET pads are latched in between) */
    case J784S4_WKUP_HYPERNET_WAKE_CTRL:
        ti_k3_ctrlmmr_rw_get(c, J784S4_WKUP_HYPERNET_WAKE_STAT0, &v);
        if (!(value & 1)) {
            ti_k3_ctrlmmr_rw_force(c, J784S4_WKUP_HYPERNET_WAKE_STAT0, 0, 1);
            ti_k3_ctrlmmr_rw_force(c, J784S4_WKUP_HYPERNET_WAKE_STAT1, 0, 1);
        } else if (!(v & 1)) {
            ti_k3_ctrlmmr_rw_force(c, J784S4_WKUP_HYPERNET_WAKE_STAT0, value,
                                   0xffffffffu);
            ti_k3_ctrlmmr_rw_force(c, J784S4_WKUP_HYPERNET_WAKE_STAT1,
                                   value >> 1 == J784S4_MCU_GEN_WAKE_MAGIC,
                                   1);
        }
        return true;
    }
    return false;
}

/*
 * Power glitch detectors (PGD; TRM SPRUJ52E 5.2.3.2.3, Figure 5-6, Table
 * 5-21; sheet 76 *_GLDTC_CTRL/STAT): per monitored supply a high and a
 * low comparator, each latched into its STAT flag (THRESH_HI_FLAG bit 8,
 * THRESH_LOW_FLAG bit 0, R) while CTRL PWDB (bit 31, "0 - Disable all
 * functions") and RSTB (bit 30) are both 1; the AND of the two is the
 * latches' reset, so clearing either clears the flags (the Note: "cleared
 * by clearing the RSTB bit") and holds them at 0. A flag drives its
 * WKUP_ESM0 level event (appendix: interrupt inputs of WKUP_ESM0, events
 * 20-31). A comparator's output is the OR of the SoC's "gldtc-glitch"
 * gpio-in line 2i (low) / 2i + 1 (high) of detector i in the order of
 * j784s4_gldtc[] and of the comparator on the supply
 * (ti_j784s4_pgd_cmp(), hw/arm/ti-j784s4-pok.c: the supply against its
 * low-pass filtered self at THRESH_LO_SEL / THRESH_HI_SEL, LP_FILTER_SEL
 * the filter). The registers keep their values over a warm reset
 * (ti_j784s4_warm_reset_request(): 5.3.7.3 1c).
 * HW-VERIFY(ctrl): VDD_CPU1_GLDTC_STAT's flags drive no WKUP_ESM0 event; TI: the appendix lists WKUP_ESM0 events 20-31 for the VDD_MCU, VDDR_MCU, VDD_CORE, VDDR_CORE, VDD_CPU and VDDR_CPU detectors only, and Table 5-21 gives IPGD_VDD_CPU1_CORE (monitoring VDD_CORE) no event; check: with WKUP_ESM0 events 0-31 enabled, enable VDD_CPU1_GLDTC_CTRL (0x43018184 PWDB and RSTB set) with THRESH_LO_SEL at its tightest setting so that the flag sets (read 0x430181A4) and read WKUP_ESM0 RAW 0x42080400: no new bit means the model is right
 * HW-VERIFY(ctrl): a comparator already high when PWDB and RSTB become 1 sets its flag at once (the latch is a level latch held in reset by NOT(PWDB AND RSTB)); TI: Figure 5-6 draws the comparator, the AND of the two enables into the latch's reset and the latch, without timing; check: set THRESH_HI_SEL of VDD_CORE_GLDTC_CTRL (0x43018190) to a threshold below the running voltage, then write PWDB and RSTB set in one write and read VDD_CORE_GLDTC_STAT (0x430181B0): bit 8 set at once means the model is right
 */
static const struct {
    uint32_t ctrl, stat;
    int esm_low;            /* WKUP_ESM0 event of the low flag, high + 1 */
} j784s4_gldtc[TI_J784S4_GLDTC_NUM] = {
    { 0x18180, 0x181a0, 28 },   /* VDD_CPU */
    { 0x18184, 0x181a4, -1 },   /* VDD_CPU1 */
    { 0x18190, 0x181b0, 24 },   /* VDD_CORE */
    { 0x18194, 0x181b4, 30 },   /* VDDR_CPU */
    { 0x18198, 0x181b8, 26 },   /* VDDR_CORE */
    { 0x181c0, 0x181d0, 20 },   /* VDD_MCU */
    { 0x181c4, 0x181d4, 22 },   /* VDDR_MCU */
};
#define J784S4_GLDTC_PWDB       0x80000000u
#define J784S4_GLDTC_RSTB       0x40000000u
#define J784S4_GLDTC_HI_FLAG    0x100u
#define J784S4_GLDTC_LOW_FLAG   0x1u

static void j784s4_gldtc_update(TIJ784S4State *s, int i)
{
    TIK3CtrlMmrState *c = &s->wkup_ctrlmmr;
    uint32_t ctrl = 0, stat = 0, cmp;
    const uint32_t en = J784S4_GLDTC_PWDB | J784S4_GLDTC_RSTB;

    /* bit 0 the low, bit 1 the high comparator: the gpio-in OR the supply */
    cmp = ((s->gldtc_cmp >> (2 * i)) & 3) | ti_j784s4_pgd_cmp(s, i);
    ti_k3_ctrlmmr_rw_get(c, j784s4_gldtc[i].ctrl, &ctrl);
    ti_k3_ctrlmmr_rw_get(c, j784s4_gldtc[i].stat, &stat);
    if ((ctrl & en) != en) {
        stat = 0;
    } else {
        stat |= (cmp & 1 ? J784S4_GLDTC_LOW_FLAG : 0) |
                (cmp & 2 ? J784S4_GLDTC_HI_FLAG : 0);
    }
    ti_k3_ctrlmmr_rw_force(c, j784s4_gldtc[i].stat, stat,
                           J784S4_GLDTC_HI_FLAG | J784S4_GLDTC_LOW_FLAG);
    if (j784s4_gldtc[i].esm_low >= 0) {
        DeviceState *esm = s->esm[TI_J784S4_ESM_WKUP];

        qemu_set_irq(qdev_get_gpio_in(esm, j784s4_gldtc[i].esm_low),
                     !!(stat & J784S4_GLDTC_LOW_FLAG));
        qemu_set_irq(qdev_get_gpio_in(esm, j784s4_gldtc[i].esm_low + 1),
                     !!(stat & J784S4_GLDTC_HI_FLAG));
    }
}

static void j784s4_gldtc_glitch(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;

    if (n < 0 || n >= 2 * TI_J784S4_GLDTC_NUM) {
        return;
    }
    s->gldtc_cmp = deposit32(s->gldtc_cmp, n, 1, !!level);
    j784s4_gldtc_update(s, n / 2);
}

/* The supplies' comparators may have changed: every detector again */
void ti_j784s4_gldtc_changed(TIJ784S4State *s)
{
    for (int i = 0; i < TI_J784S4_GLDTC_NUM; i++) {
        j784s4_gldtc_update(s, i);
    }
}

/*
 * WKUP_CTRL_MMR0 PMCTRL_SYS (0x14080) PMIC_EN (bit 4, reset 1): "Drives
 * PMIC_EN output port" (sheet 76 l.53289-53292), the PMIC_POWER_EN1 pin
 * (data sheet: power enable output for the MAIN domain supplies; TRM
 * SPRUJ52E Figure 5-8: "Main Power Enable - Default is ON"), the SoC's
 * named GPIO out TI_J784S4_PMIC_POWER_EN1. MAIN_PWR_CTRL (0x04004)
 * PWR_EN (bit 0, reset 1) "drives the PMIC_PWR_EN1 output to turn on the
 * MAIN voltage domain" (sheet 76 l.52404-52408) too: the pin is high
 * while both are 1. Not modelled: its pad
 * (WKUP_PADCONFIG_68, mux mode 0; the pads route no function), the
 * debug/security power-off inhibit (no debugger). TI's power design for
 * the EVM (SLVUCI2A) does not use the pin: the boards leave it open.
 */
#define J784S4_WKUP_PMCTRL_SYS  0x14080
#define J784S4_PMCTRL_SYS_PMIC_EN   0x10u
#define J784S4_WKUP_MAIN_PWR_CTRL   0x04004
#define J784S4_WKUP_MCU_PWR_CTRL    0x04008
#define J784S4_MAIN_PWR_CTRL_PWR_EN 0x1u

/* HW-VERIFY(power): PMIC_POWER_EN1 is high only while both PMCTRL_SYS PMIC_EN (bit 4) and MAIN_PWR_CTRL PWR_EN (bit 0) are 1, clearing either drives it low; TI: workbook sheet 76 says of each bit that it drives the pin (PMCTRL_SYS l.53289-53292 "Drives PMIC_EN output port", MAIN_PWR_CTRL l.52404-52408 "drives the PMIC_PWR_EN1 output to turn on the MAIN voltage domain") and gives no rule for the two together; check: on a board whose PMIC_POWER_EN1 ball is reachable (the EVM leaves it open: probe the ball's pad), U-Boot with WKUP partition 1 unlocked (mw.l 0x43005008 0x68ef3490; mw.l 0x4300500c 0xd172bc5a): mw.l 0x43004004 0 and probe: the model is right if the pin falls while PMCTRL_SYS still reads 0x10; mw.l 0x43004004 1 restores it (on a board that powers MAIN from the pin this powers the MAIN domain off) */
static void j784s4_pmic_power_en1(TIJ784S4State *s)
{
    uint32_t v = 0, p = 0;

    ti_k3_ctrlmmr_rw_get(&s->wkup_ctrlmmr, J784S4_WKUP_PMCTRL_SYS, &v);
    ti_k3_ctrlmmr_rw_get(&s->wkup_ctrlmmr, J784S4_WKUP_MAIN_PWR_CTRL, &p);
    qemu_set_irq(s->pmic_power_en1, (v & J784S4_PMCTRL_SYS_PMIC_EN) &&
                 (p & J784S4_MAIN_PWR_CTRL_PWR_EN));
}

static void j784s4_wkup_ctrlmmr_write(void *opaque, hwaddr offset,
                                      uint32_t value)
{
    TIJ784S4State *s = opaque;

    ti_j784s4_pad_written(s, true, offset, value);      /* PADCONFIGn */
    j784s4_mcu_obsclk_written(s, offset);               /* MCU_OBSCLK_CTRL */
    if (offset == J784S4_WKUP_DEEPSLEEP_CTRL) {
        ti_j784s4_pad_ds_sync(s, false);    /* FORCE_DS_MAIN / _WKUP */
    }
    for (int i = 0; i < TI_J784S4_GLDTC_NUM; i++) {
        if (offset == j784s4_gldtc[i].ctrl) {
            j784s4_gldtc_update(s, i);
        }
    }
    if (offset == J784S4_WKUP_PMCTRL_SYS ||
        offset == J784S4_WKUP_MAIN_PWR_CTRL) {
        j784s4_pmic_power_en1(s);
    }
    if (offset == J784S4_WKUP_HYPERNET_WAKE_CTRL) {
        j784s4_wake_ctrl_write(s, offset, value);
    } else if (offset == J784S4_WKUP_POR_RST_CTRL) {
        if ((value & J784S4_SW_RST_FIELD) == J784S4_SW_RST_GO) {
            ti_j784s4_main_reset_request(s, TI_J784S4_RST_SRC_SW_MAIN_POR);
        } else if (s->main_por_latched && !(value & J784S4_ISO_DONE_Z)) {
            j784s4_main_reset_start(s);
        }
    } else if (offset == J784S4_WKUP_MAIN_WARM_RST &&
               (value & J784S4_SW_RST_FIELD) != J784S4_SW_RST_GO &&
               s->main_warm_latched && !(value & J784S4_ISO_DONE_Z)) {
        /* 5.3.7.5 step 2: isolation done, the held request propagates */
        j784s4_main_reset_start(s);
    } else if (offset == J784S4_WKUP_MAIN_WARM_RST &&
               (value & J784S4_SW_RST_FIELD) == J784S4_SW_RST_GO) {
        /*
         * Warm reset as the same MAIN reset: TRM SPRUJ52E Table 5-29,
         * SW_MAIN_WARMRST "equivalent to RESET_REQz pin" (5.3.7.5); the
         * PLLs run on, BYP_WARM_RST set (Table 5-33,
         * j784s4_pll_warm_reset()). Reset isolation is modelled only
         * for the RTIs of reset-isolated R5FSS cores
         * (j784s4_rti_reset_isolated()).
         */
        ti_j784s4_main_reset_request(s, TI_J784S4_RST_SRC_SW_MAIN_WARMRST);
    } else if (offset == J784S4_WKUP_MCU_WARM_RST &&
               (value & J784S4_SW_RST_FIELD) == J784S4_SW_RST_GO) {
        /*
         * MCU_WARM_RST_CTRL SW_WARMRST 0110: a warm reset of the whole
         * device, every voltage domain (sheet 76 l.53675), recorded
         * as RESET_SRC_STAT SW_MCU_WARMRST (bit 0, l.51872); the field
         * returns to 1111 with the reset (the register's reset value).
         */
        ti_j784s4_warm_reset_request(s, TI_J784S4_RST_SRC_SW_MCU_WARMRST);
    } else if (offset >= 0x8080 && offset <= 0x80f0 && (value & 1)) {
        /* MAIN_PLLn_CLKSEL CLK_SEL 1: HFOSC1, off or not fitted: 0 Hz */
        if (!ti_dmsc_hfosc1_rate(&s->dmsc)) {
            qemu_log_mask(LOG_GUEST_ERROR, "j784s4: MAIN_PLL%u_CLKSEL "
                          "selects HFOSC1, which is not running (no "
                          "board crystal, hfosc1-hz, or HFOSC1_CTRL PD_C "
                          "set): the PLL's outputs read 0 Hz\n",
                          (unsigned)(offset - 0x8080) / 4);
        }
    } else if (offset >= 0x1c000 && offset < 0x1c000 + 4 * 101) {
        /*
         * WKUP PADCONFIGn: a WKUP_EVT kept over the power-on out of
         * IO_ONLY_PLUS_DDR (ti-j784s4-lpm.c) goes with WKUP_EN = 0, as
         * the ti-k3-pad-wake latch does.
         */
        if (!(value & (1u << 29))) {
            ti_k3_ctrlmmr_rw_force(&s->wkup_ctrlmmr, offset, 0, 1u << 30);
        }
    } else if (!ti_j784s4_wkup_pm_write(s, offset, value)) {
        ti_j784s4_pok_write(s, offset, value);
    }
    /* WKUP clock selects (j784s4_wkup_clkctl_regs) feed the engine */
    j784s4_clk_changed(s);
}

/*
 * Registers stored from sheet 76 (ti-j784s4-ctrlmmr-regs.c.inc): the pads
 * (PADCONFIGn: WKUP_EVT 30 read-only, LOCK 31 "locked from further
 * writes" until reset), the timer capture/output pin selects Linux's
 * pinctrl-single writes (dtb main/mcu_timerio_input @0x4200,
 * _output @0x4280), PCIEn_CTRL (Linux pci-j721e's syscon) and
 * ACSPCIEn_CTRL.
 */
enum { J784S4_CMMR_MAIN, J784S4_CMMR_MCU, J784S4_CMMR_WKUP };

static const struct {
    uint8_t inst;
    uint32_t offset, reset, mask;
} j784s4_ctrlmmr_regs[] = {
#include "ti-j784s4-ctrlmmr-regs.c.inc"
};

/*
 * Every other register of sheet 76 (ti-j784s4-ctrlmmr-stubs.c.inc): a
 * stub with its reset and per-field access (R/W, R/W1TC, R/W1TS; R and
 * reserved bits keep their reset; SET/CLR pairs one value), its function
 * not modelled (logged once per register under -d unimp); rows whose
 * offset the model already serves are skipped. J784S4_<inst>_PROXY_PARTS
 * from the same script.
 */
typedef struct {
    uint8_t inst;
    uint32_t offset, reset, mask, w1c, w1s, share, andwith;
    const char *name;
} J784S4CtrlMmrStub;
#include "ti-j784s4-ctrlmmr-stubs.c.inc"

/*
 * eFuse values (docs/j784s4/blocks/clocks-reset-power/registers.md). The
 * eFuse-loaded CTRL_MMR
 * registers (ti-j784s4-efuse.c.inc: every sheet 76 register with a field
 * of Reset Value Type "efuse", JTAG_USER_ID, the CRC status registers)
 * take their fuse fields at power-on from the fuses: TRM SPRUJ52E 5.3
 * "The release of MCU_PORz begins a read of fuse values to register
 * files" (02-5-3-reset.md l.951-954, 1073). The fuses: the table's
 * default (the EVM part, the model's choice), then the machine's values
 * (j784s4_efuse_seed(): the -nic MAC, the inferred POST_OPT), then the
 * "efuse" property's NAME=value pairs in order (a later pair wins: a
 * machine may put its part's values first, the user's after). NAME is
 * TI's sheet 76 name (CTRL_MMR_CFG0_ optional; "MAIN.", "MCU." or
 * "WKUP." when two instances share it); the value may set only the
 * register's fuse bits. A register's reset is its sheet reset with the
 * fuse bits replaced; a device reset reloads them (cold and warm alike:
 * the fuses do not change). Access per field is unchanged (R/W trims
 * stay writable).
 */
typedef struct {
    uint8_t inst;
    uint32_t offset, fuse, reset, rw;
    uint8_t value;
    const char *name;
} J784S4Efuse;

const char *const ti_j784s4_sec_fuse_names[TI_J784S4_SEC_FUSE_NUM] = {
    "bmpkh", "smek", "bmek", "kek", "soc-uid",
};
/* HW-VERIFY(efuse): DEVICE_FEATURE0-7 read every feature-enabled bit as 1, MAIN_FEATURE_STAT1 every _EN bit 1 (0x000db000), MAIN_FEATURE_STAT0 every _DIS bit 0, and MCU MSMC_CFG MEM_SIZE 0110b (8 MB, register 0x00000600); TI: workbook sheet 76 gives these fields reset X (efuse); the fused values of a real TDA4VH part are not listed; check: U-Boot: md.l 0x43000060 8 (DEVICE_FEATURE0-7), md.l 0x00100040 2 (MAIN_FEATURE_STAT0/1), md.l 0x40f04030 1 (MSMC_CFG): compare with the model's defaults (qtest /j784s4-efuse/defaults; DEVICE_FEATURE0 0x000000ff, 0x00000000 0x000db000, 0x00000600) and put the board's values into the machine's efuse= file */
/* HW-VERIFY(efuse): every other fuse-loaded field reads 0: the POK trims (POK_TRIM and OVER_VOLT_DET, bits 7:0 of the POK control registers) and the other trims, the UFS PHY calibration values, FUSE_CRC_STAT and WKUP_FUSE_CRC_STAT (no CRC error), MAIN_POR_TO_CTRL TIMEOUT_PER; TI: workbook sheet 76 marks these fields reset X (efuse); no value is given; check: U-Boot before anything writes them: md.l 0x43018110 0xe (POK controls, bits 7:0), md.l 0x0010c320 1 and md.l 0x4300c320 1 (CRC status), md.l 0x43018104 1: a real chip shows its own trims (record them for efuse=); the model is right for the CRC status if both read 0 */
#include "ti-j784s4-efuse.c.inc"

#define J784S4_EFUSE_KEY(inst, off) \
    GUINT_TO_POINTER((guint)(inst) << 24 | (off))

/*
 * The VTM's fuses (docs/j784s4/blocks/dmsc-security/model.md; sheet 249
 * WKUP_VTM0: these
 * reset values come from the eFuses): VTM_CFG1_VD_DEVINFO_j
 AVS0_SUP (efuse_vd[j]_
 * avs_sup), VTM_CFG1_VD_OPPVID_j OPP_0-3 (efuse_vd[j]_opp_n), VTM_CFG2_
 * CLK_CTRL TSENS_CLK_DIV (efuse_tsens_clk_src_div), VTM_CFG2_SAMPLE_CTRL
 * SAMPLE_PER_CNT (efuse_sample_clk_cnt), VTM_CFG2_TMPSENS_TRIM_j TRIMO /
 * TRIMG (efuse_tmpsens[j]_trimo/g). efuse= names: the sheet's register
 * name with j as a number (VTM_CFG1_VD_OPPVID_2=0x3700). Kept in efuse_ovr
 * under the pseudo instance J784S4_EFUSE_VTM, CFG2 offsets + 0x10000.
 *
 * Defaults, the EVM part (the model's choice, no measured chip):
 * VDD_CPU_AVS (VD 2) supports AVS class 0 with OPP_1 = 37h, 0.8 V by TRM
 * Table 5-24 (TI U-Boot k3_avs.c am6_efuse_xlate(): 600 mV + 5 mV * (VID -
 * 15)); TSENS_CLK_DIV 15 (HFOSC0 19.2 MHz / 16 = 1.2 MHz, the one divider
 * that meets TRM 5.2.3.2.4.2's 1.15-1.25 MHz sensor clock); the rest 0.
 * HW-VERIFY(vtm): VD_DEVINFO_2[12] AVS0_SUP reads 1 and VD_OPPVID_2 reads 0x00003700 (OPP_1 = 37h = 0.8 V, OPP_0, OPP_2, OPP_3 not fused) on the EVM's part; VD_DEVINFO_0/1 AVS0_SUP and VD_OPPVID_0/1 read 0; TI: sheet 249 takes the reset value from the eFuses, TRM 5.2.4.1 names VDD_CPU_AVS as the one AVS class 0 supply and 5.2.3.2.4.2 OPP_1 as its field, no value given (per-device); check: U-Boot md.l 0x42040100 2; md.l 0x42040120 2; md.l 0x42040140 2 (the R5 SPL's k3_avs programs the voltage it finds: read TPS62873 at wkup_i2c0 0x40 register 0)
 * HW-VERIFY(vtm): CLK_CTRL resets to 0000000Fh (TSENS_CLK_DIV 15, divide by 16) and SAMPLE_CTRL to 0; the TMPSENS_TRIM_j reset to 0; TI: sheet 249 loads the reset value from the eFuses at POR, efuse_tsens_clk_src_div / efuse_sample_clk_cnt / efuse_tmpsens[j]_trimo/g with reset column 0h; TRM 5.2.3.2.4.2 asks 1.15-1.25 MHz from HFOSC0; check: U-Boot md.l 0x42050008 1; md.l 0x42050020 1; md.l 0x42050304 1 (and + 0x20 per sensor) before anything writes them
 */
#define J784S4_EFUSE_VTM        3
#define J784S4_VTM_FUSE_CFG2    0x10000

static const struct {
    const char *name;       /* %d: j */
    uint32_t offset, step, count, mask, def[3];
} j784s4_vtm_fuses[] = {
    { "VTM_CFG1_VD_DEVINFO_%d", 0x100, 0x20, 3, 0x00001000,
      { 0, 0, 0x1000 } },
    { "VTM_CFG1_VD_OPPVID_%d", 0x104, 0x20, 3, 0xffffffff,
      { 0, 0, 0x3700 } },
    { "VTM_CFG2_CLK_CTRL", J784S4_VTM_FUSE_CFG2 | 0x08, 0, 1, 0x0000001f,
      { 15 } },
    { "VTM_CFG2_SAMPLE_CTRL", J784S4_VTM_FUSE_CFG2 | 0x20, 0, 1, 0x0000ffff },
    { "VTM_CFG2_TMPSENS_TRIM_%d", J784S4_VTM_FUSE_CFG2 | 0x304, 0x20, 7,
      0x00003f1f },
};

/* VTM fuse @name (any case): its efuse_ovr key and mask, or false */
static bool j784s4_vtm_fuse_find(const char *name, uint32_t *offset,
                                 uint32_t *mask)
{
    for (size_t i = 0; i < ARRAY_SIZE(j784s4_vtm_fuses); i++) {
        for (uint32_t j = 0; j < j784s4_vtm_fuses[i].count; j++) {
            g_autofree char *n = g_strdup_printf(j784s4_vtm_fuses[i].name, j);

            if (!g_ascii_strcasecmp(n, name)) {
                *offset = j784s4_vtm_fuses[i].offset +
                          j * j784s4_vtm_fuses[i].step;
                *mask = j784s4_vtm_fuses[i].mask;
                return true;
            }
        }
    }
    return false;
}

/* The value of the VTM fuse at @offset (a j784s4_vtm_fuses key) */
static uint32_t j784s4_vtm_fuse(TIJ784S4State *s, uint32_t offset)
{
    gpointer v;

    if (s->efuse_ovr && g_hash_table_lookup_extended(s->efuse_ovr,
                J784S4_EFUSE_KEY(J784S4_EFUSE_VTM, offset), NULL, &v)) {
        return GPOINTER_TO_UINT(v);
    }
    for (size_t i = 0; i < ARRAY_SIZE(j784s4_vtm_fuses); i++) {
        for (uint32_t j = 0; j < j784s4_vtm_fuses[i].count; j++) {
            if (offset == j784s4_vtm_fuses[i].offset +
                          j * j784s4_vtm_fuses[i].step) {
                return j < 3 ? j784s4_vtm_fuses[i].def[j] : 0;
            }
        }
    }
    return 0;
}

static const J784S4Efuse *j784s4_efuse_find(int inst, uint32_t offset)
{
    for (size_t i = 0; i < ARRAY_SIZE(j784s4_efuses); i++) {
        if (j784s4_efuses[i].inst == inst &&
            j784s4_efuses[i].offset == offset) {
            return &j784s4_efuses[i];
        }
    }
    return NULL;
}

/* The fuse bits' value of eFuse register @offset of @inst */
static uint32_t j784s4_efuse_get(TIJ784S4State *s, int inst, uint32_t offset)
{
    const J784S4Efuse *e = j784s4_efuse_find(inst, offset);
    gpointer v;

    assert(e);
    if (s->efuse_ovr && g_hash_table_lookup_extended(s->efuse_ovr,
                            J784S4_EFUSE_KEY(inst, offset), NULL, &v)) {
        return GPOINTER_TO_UINT(v) & e->fuse;
    }
    return e->reset & e->fuse;
}

void ti_j784s4_efuse_mac(TIJ784S4State *s, uint8_t mac[6])
{
    stw_be_p(mac, j784s4_efuse_get(s, J784S4_CMMR_MCU, J784S4_MCU_MAC_ID1));
    stl_be_p(mac + 2, j784s4_efuse_get(s, J784S4_CMMR_MCU,
                                       J784S4_MCU_MAC_ID0));
}

/* @reset with the fuse bits of register @offset of @inst from the fuses */
static uint32_t j784s4_efuse_reset(TIJ784S4State *s, int inst,
                                   uint32_t offset, uint32_t reset)
{
    const J784S4Efuse *e = j784s4_efuse_find(inst, offset);

    if (!e) {
        return reset;
    }
    return (reset & ~e->fuse) | j784s4_efuse_get(s, inst, offset);
}

static void j784s4_efuse_set(TIJ784S4State *s, int inst, uint32_t offset,
                             uint32_t val)
{
    g_hash_table_insert(s->efuse_ovr, J784S4_EFUSE_KEY(inst, offset),
                        GUINT_TO_POINTER(val));
}

/* MAIN LBIST instances in CTRL_MMR0 (0x00100000 + sheet 76 offset) */
/*
 * The 20 MAIN *_LBIST_* register blocks (CTRL_MMR0 offsets C000h-C1BFh
 * and C500h-C5FFh) are CTRL_MMR0 partition 3 registers like any other:
 * writes need partition 3's LOCK3_KICK0/1 unlock (TRM SPRUJ52E 5.1.2.3)
 * and each register has a Proxy1 copy at +2000h (5.1.2.4; sheet 76 lists
 * them, e.g. DMPAC_LBIST_SEED0_PROXY at E048h). The model serves them
 * through the CTRL_MMR (j784s4_lbist_one(), ti_k3_ctrlmmr_add_overlay()),
 * so the lock, the proxy addresses, claims and fault capture apply.
 */
/* HW-VERIFY(safety): an LBIST run (BIST_RUN, *_LBIST_CTRL bits 27:24, written Fh: sheet 76 starts LBIST only "if all bits are 1", so 1h-Eh start nothing) runs for the ti-k3-lbist "lbist-run-ns" (10 us, hw/misc/ti-k3-safety.c lbist_ctrl_written) with *_LBIST_STAT BIST_RUNNING (bit 15) 1, then BIST_DONE (bit 31) 1, and *_LBIST_MISR reads the TRM's expected MISR of the instance whatever pattern counts and seeds were programmed; TI: TRM 5.5.21.1.1.3-22 give the expected MISR per instance for TI's programming, 12.10.4.2.4.2 the sequence; no run time, and nothing on the MISR of another programming (U-Boot k3_bist.c polls BIST_DONE); check: run TI's LBIST (U-Boot k3_bist or the SDL LBIST example) on a block that is off, e.g. DMPAC (CTRL_MMR0 0x0010C040: STAT 0x0010C058, MISR 0x0010C05C; partition 3 unlocked by 0x0010D008 = 68EF3490, 0x0010D00C = D172BC5A): the time from BIST_RUN to BIST_DONE is the run time the model takes as 10 us, and MISR = 53E1EF7B; repeat with one pattern count changed: a different MISR shows the limit of the model */
static const struct {
    const char *name;
    hwaddr off;
    uint32_t misr;
    hwaddr sig;     /* its *_LBIST_SIG (sheet 76), the expected MISR */
} j784s4_lbist[] = {
    { "main_r5fss0_lbist", 0xc000, 0x71d66f87, 0xc280 },
    { "main_r5fss1_lbist", 0xc020, 0x71d66f87, 0xc284 },
    { "dmpac_lbist", 0xc040, 0x53e1ef7b, 0xc288 },
    { "vpac0_lbist", 0xc060, 0x5c43b468, 0xc28c },
    { "c7x0_lbist", 0xc080, 0x57b0478f, 0xc290 },
    { "c7x1_lbist", 0xc0a0, 0x57b0478f, 0xc294 },
    { "c7x2_lbist", 0xc0c0, 0x57b0478f, 0xc298 },
    { "c7x3_lbist", 0xc0e0, 0x57b0478f, 0xc29c },
    { "a72ss0_lbist", 0xc100, 0x14df0200, 0xc2a0 },
    { "a72ss1_lbist", 0xc120, 0x14df0200, 0xc2a4 },
    { "vpac1_lbist", 0xc180, 0xec6abe22, 0xc2b0 },
    { "main_r5fss2_lbist", 0xc1a0, 0x71d66f87, 0xc2c0 },
    { "a72ss0_core0_lbist", 0xc500, 0x87da5a92, 0xc600 },
    { "a72ss0_core1_lbist", 0xc520, 0x87da5a92, 0xc620 },
    { "a72ss0_core2_lbist", 0xc540, 0x87da5a92, 0xc640 },
    { "a72ss0_core3_lbist", 0xc560, 0x87da5a92, 0xc660 },
    { "a72ss1_core0_lbist", 0xc580, 0x87da5a92, 0xc680 },
    { "a72ss1_core1_lbist", 0xc5a0, 0x87da5a92, 0xc6a0 },
    { "a72ss1_core2_lbist", 0xc5c0, 0x87da5a92, 0xc6c0 },
    { "a72ss1_core3_lbist", 0xc5e0, 0x87da5a92, 0xc6e0 },
};

/*
 * The machine's fuse values: MCU MAC_ID0/1 from the MCU CPSW's NIC (its
 * -nic MAC; without -nic QEMU's default NIC, 52:54:00:12:34:56; none with
 * -nic none or -nodefaults: 0, and Linux picks a random MAC), MAC_ID_COUNT
 * 1 with a MAC (the model's choice: the MCU CPSW's one port; TI's drivers
 * do not read it); POST_OPT inferred (J784S4_WKUP_POST_OPT_INFERRED).
 * Looked up before the MCU CPSW's realize instantiates the NIC:
 * qemu_find_nic_info() skips instantiated ones.
 */
/* HW-VERIFY(efuse): MCU MAC_ID_COUNT reads 1 when a MAC address is fused (one address, the MCU CPSW port's), and MAC_ID0/1 hold a unicast address that is not all zero; TI: workbook sheet 76 l.46203 gives MAC_ID_COUNT reset X and TRM SPRUJ52E 5.1.2.12 Table 5-9 says MAC_ID0/1 hold the device's unique MAC address; the count on a real part is not given and TI's drivers do not read it; check: U-Boot: md.l 0x40f00200 3 (MAC_ID0, MAC_ID1, MAC_ID_COUNT): the model is right if the third word reads 1 and bit 8 of MAC_ID1 (the group bit of the first octet) is 0 */
static void j784s4_efuse_seed(TIJ784S4State *s)
{
    NICInfo *nd = qemu_find_nic_info(J784S4_MCU_NIC_MODEL, true, NULL);

    if (nd) {
        const uint8_t *a = nd->macaddr.a;

        j784s4_efuse_set(s, J784S4_CMMR_MCU, J784S4_MCU_MAC_ID0,
                         ldl_be_p(&a[2]));
        j784s4_efuse_set(s, J784S4_CMMR_MCU, J784S4_MCU_MAC_ID1,
                         lduw_be_p(&a[0]));
        j784s4_efuse_set(s, J784S4_CMMR_MCU, J784S4_MCU_MAC_ID_COUNT, 1);
    }
    j784s4_efuse_set(s, J784S4_CMMR_WKUP, J784S4_WKUP_POST_OPT,
                     J784S4_WKUP_POST_OPT_INFERRED);
    /*
     * DIE_ID0-3 (WKUP 20h-2Ch, sheet 76: "Contains information to
     * identify this particular die", reset X, efuse; no layout, no value
     * for any part): a stand-in that is visibly not a real die, the 16
     * ASCII bytes "QEMU-J784S4-EVM0" in memory order. efuse=DIE_ID0=...
     * gives a board's own.
     * HW-VERIFY(efuse): DIE_ID0-3 read 554D4551h, 38374A2Dh, 2D345334h, 304D5645h (a stand-in, "QEMU-J784S4-EVM0"); TI: workbook sheet 76 WKUP_CTRL_MMR0 20h-2Ch DIEID, R, reset X (efuse), "Contains information to identify this particular die", no layout or value; check: U-Boot md.l 0x43000020 4 on the EVM: a real die shows its own 128 bits (record them for the machine's efuse= file); the model is right only in that they are not all zero
     */
    for (int i = 0; i < 4; i++) {
        j784s4_efuse_set(s, J784S4_CMMR_WKUP, J784S4_WKUP_DIE_ID0 + 4 * i,
                         ldl_le_p("QEMU-J784S4-EVM0" + 4 * i));
    }
    /* the SoC variant's part (J742S2: PKG 7), or the jtag-user-id property */
    /*
     * The MAIN *_LBIST_SIG registers (sheet 76: "Contains expected MISR
     * output value", MISR_SIG reset X, efuse): each instance's expected
     * MISR, the value its *_LBIST_MISR gives after TI's run (TRM
     * 5.5.21.1.1.3-22, j784s4_lbist[]), so software comparing the two
     * (TRM 12.10.4.2: the system processor checks the MISR against the
     * expected signature) sees a passing run.
     * HW-VERIFY(safety): the 20 MAIN *_LBIST_SIG registers (CTRL_MMR0 C280h-C2C0h, C600h-C6E0h) read the expected MISR of TRM 5.5.21.1.1 for their instance (DMPAC_LBIST_SIG 0x0010C288 = 53E1EF7Bh), MCU_LBIST_SIG and SMS_LBIST_SIG read 0; TI: sheet 76 gives MISR_SIG reset X (efuse), "Contains expected MISR output value", no value; the TRM's expected MISRs are for TI's programming of 5.5.21.1.1; check: U-Boot md.l 0x0010c280 18 and md.l 0x0010c600 8 (every 20h) on the EVM and compare with 5.5.21.1.1's values
     */
    for (int i = 0; i < ARRAY_SIZE(j784s4_lbist); i++) {
        j784s4_efuse_set(s, J784S4_CMMR_MAIN, j784s4_lbist[i].sig,
                         j784s4_lbist[i].misr);
    }
    j784s4_efuse_set(s, J784S4_CMMR_WKUP, J784S4_WKUP_JTAG_USER_ID,
                     s->jtag_user_id);
    if (s->variant == TI_J784S4_VARIANT_TDA4XP) {
        /*
         * TDA4xP (SPRSP79D Table 4-1, TDA4VP88): the enable bits of the
         * blocks it lacks clear, every other bit as on the superset;
         * inferred from sheet 76's field names, TI gives no part's value.
         * CPSW9G is not cut: DEVICE_FEATURE6_CPSW5 (bit 4) stays set and
         * main_cpsw0 keeps 8 ports (hw/arm/j784s4-evm.c, part=).
         * HW-VERIFY(cpsw): on TDA4VP88 the CPSW9G (main_cpsw0, 0x0c000000) has all 8 MAC ports, SUBSYSTEM_CONFIG (0x0c000020) reads 0x002f0209 (NUM_PORTS 9 with the host port) and DEVICE_FEATURE6 (0x43000078) bit 4 CPSW5 is set, as on TDA4VH88; only a board's use is held to four ports; TI: SPRSP79D Table 4-1 gives CPSW9G "4 port" for TDA4xP and note 7 lets the designer pick any of the ports up to four in all, TRM SPRUJ52E 1.1.1 says up to 4 external ports and one QSGMII, workbook sheet 70 gives SUBSYSTEM_CONFIG a fixed reset (not efuse) and sheet 76 one enable bit for the whole switch, silent on a fifth port on TDA4xP; check: on a TDA4VP88 board U-Boot md.l 0x0c000020 1 and md.l 0x43000078 1, then with the CPSW9G LPSC on read port 8's RX_PRI_MAP md.l 0x0c029020 1 (0x76543210 if present)
         */
        static const struct {
            uint32_t off, clear;
        } cut[] = {
            /* HW-VERIFY(efuse): on TDA4VP88 DEVICE_FEATURE1 (0x43000064) bit 19 C71_CORE3 reads 0 (no C71SS3/MMA3), the register 0x0007103f; TI: SPRSP79D Table 4-1 gives TDA4VP88 C7x and MMA "Tri Core", workbook sheet 76 l.51883 gives the field reset X (efuse), no part's value; check: U-Boot md.l 0x43000060 8 on a TDA4VP88 board, the second word */
            { J784S4_WKUP_DEVICE_FEATURE1, J784S4_DF1_C71_CORE3 },
            /* HW-VERIFY(efuse): on TDA4VP88 DEVICE_FEATURE3 (0x4300006c) bit 31 EMIF3 reads 0 (no DDRSS3), the register 0x70381731; TI: SPRSP79D Table 4-1 gives TDA4VP88 DDRSS3 "No", workbook sheet 76 l.51913 gives the field reset X (efuse), no part's value; check: U-Boot md.l 0x43000060 8 on a TDA4VP88 board, the fourth word */
            { J784S4_WKUP_DEVICE_FEATURE3, J784S4_DF3_EMIF3 },
            /* HW-VERIFY(efuse): on TDA4VP88 DEVICE_FEATURE4 (0x43000070) bit 27 VID_CODEC1 reads 0 (one codec), the register 0x040f137d; TI: SPRSP79D Table 4-1 gives TDA4VP88 VENC/VDEC "Enc/Dec 480 MP/s" (TDA4VH88 960, two codecs), workbook sheet 76 l.51931 gives the field reset X (efuse), no part's value; check: U-Boot md.l 0x43000060 8 on a TDA4VP88 board, the fifth word */
            { J784S4_WKUP_DEVICE_FEATURE4, J784S4_DF4_VID_CODEC1 },
        };

        for (int i = 0; i < ARRAY_SIZE(cut); i++) {
            j784s4_efuse_set(s, J784S4_CMMR_WKUP, cut[i].off,
                             j784s4_efuse_get(s, J784S4_CMMR_WKUP,
                                              cut[i].off) & ~cut[i].clear);
        }
    }
    if (s->variant == TI_J784S4_VARIANT_J742S2 && s->fused_cuts) {
        /*
         * The J742S2 production parts (fused-cuts; SPRSPB4C Table 4-1,
         * TDA4VPE6/APE6/VPE4/APE4): the enable bits of what the reduced
         * die lacks clear: A72 "Quad Core" (note 13: one cluster,
         * A72SS0), C7x "Tri Core", DDRSS2/3 "No", SERDES2 (note 6); every
         * other bit as on the superset. Off (the default, the superset
         * XJ742S2, note 10): every bit set, as before.
         * HW-VERIFY(efuse): on the J742S2 production parts DEVICE_FEATURE0 (0x43000060) reads 0x0000000f (MPU cluster 1 cores off), DEVICE_FEATURE1 (0x43000064) bit 19 C71_CORE3 0, DEVICE_FEATURE3 (0x4300006c) bits 31:30 EMIF3/EMIF2 and bit 10 SERDES2 0 (0x30381331 on TDA4VPE6/APE6, 0x30381231 on TDA4VPE4/APE4 with SERDES0 off); TI: SPRSPB4C Table 4-1 gives the parts A72 "Quad Core", C7x "Tri Core", DDRSS2/3 "No" and note 6 no SERDES2 lanes, workbook sheet 76 gives the fields reset X (efuse), no part's value; check: U-Boot md.l 0x43000060 8 on a TDA4VPE6 or TDA4VPE4 board
         */
        static const struct {
            uint32_t off, clear;
        } cut[] = {
            { J784S4_WKUP_DEVICE_FEATURE0, J784S4_DF0_MPU_CLUSTER1 },
            { J784S4_WKUP_DEVICE_FEATURE1, J784S4_DF1_C71_CORE3 },
            { J784S4_WKUP_DEVICE_FEATURE3, J784S4_DF3_EMIF3 |
                                           J784S4_DF3_EMIF2 |
                                           J784S4_DF3_SERDES2 },
        };

        for (int i = 0; i < ARRAY_SIZE(cut); i++) {
            j784s4_efuse_set(s, J784S4_CMMR_WKUP, cut[i].off,
                             j784s4_efuse_get(s, J784S4_CMMR_WKUP,
                                              cut[i].off) & ~cut[i].clear);
        }
    }
    {
        /*
         * TDA4VPE4/TDA4APE4 (has-serdes0, has-vpac1, has-codec1 off;
         * SPRSPB4C Table 4-1): DEVICE_FEATURE3 bit 8 SERDES0, DEVICE_
         * FEATURE4 bit 19 VPAC1 and bit 27 VID_CODEC1 clear (sheet 76:
         * "enabled when set").
         * HW-VERIFY(efuse): on TDA4VPE4 and TDA4APE4 DEVICE_FEATURE4 (0x43000070) bits 19 VPAC1 and 27 VID_CODEC1 read 0, the register 0x0407137d; TI: SPRSPB4C Table 4-1 gives the parts VPAC "1" and "Enc/Dec 480MP/s" (TDA4xPE6: 2 and 960), workbook sheet 76 gives the fields reset X (efuse), no part's value; check: U-Boot md.l 0x43000060 8 on a TDA4VPE4 board, the fifth word
         * Not cut: MSMC "4MB" on TDA4xPE4 (TDA4xPE6 8MB): MCU MSMC_CFG
         * MEM_SIZE (sheet 76, efuse) has no 4 MB code, so the SRAM and the
         * field stay as on the superset.
         * HW-VERIFY(msmc): on TDA4VPE4 and TDA4APE4 the MSMC SRAM at 0x70000000 is 8 MiB and MCU MSMC_CFG (0x40f04030) MEM_SIZE reads 0110b (8 MB), as on the superset; TI: SPRSPB4C Table 4-1 gives TDA4xPE4 MSMC "4MB (On-Chip SRAM with ECC)" against 8MB, while workbook sheet 76 MSMC_CFG_MEM_SIZE lists 0.5 MB + 1.25 MB steps (0011b 4.25 MB, 0110b 8 MB) with no 4 MB code; check: on a TDA4VPE4 board U-Boot md.l 0x40f04030 1 (bits 11:8), then mw.l 0x70400000 0x12345678; md.l 0x70400000 1 (a write kept above 4 MiB means more than 4 MB)
         */
        const struct {
            uint32_t off, clear;
            bool has;
        } cut[] = {
            { J784S4_WKUP_DEVICE_FEATURE3, J784S4_DF3_SERDES0,
              s->has_serdes0 },
            { J784S4_WKUP_DEVICE_FEATURE4, J784S4_DF4_VPAC1, s->has_vpac1 },
            { J784S4_WKUP_DEVICE_FEATURE4, J784S4_DF4_VID_CODEC1,
              s->has_codec1 },
            /*
             * The AM69 parts (SPRSP92F Table 4-1): DEVICE_FEATURE6 bit 0
             * UFS0 on all (UFS "No"); AM6958 also DEVICE_FEATURE1 bits
             * 19:16 C71_CORE0-3 (C7x "No"), DEVICE_FEATURE4 bit 18 VPAC0
             * (with VPAC1 above; VPAC "No"), bits 17:16 SDE and DMPAC
             * (DMPAC "No").
             * HW-VERIFY(efuse): on the AM69 parts DEVICE_FEATURE6 (0x43000078) bit 0 UFS0 reads 0 (0x000003b8); on AM6958 DEVICE_FEATURE1 (0x43000064) bits 19:16 read 0 (0x0000103f) and DEVICE_FEATURE4 (0x43000070) bits 19:16 read 0 (0x0c00137d); on AM69A78 DEVICE_FEATURE1 bit 12 GPU 0 (0x000f003f); TI: SPRSP92F Table 4-1 gives UFS "No" on all, C7x/MMA, DMPAC and VPAC "No" on AM6958 and GPU "No" on AM69A78, workbook sheet 76 gives the fields reset X (efuse), no part's value; check: U-Boot md.l 0x43000060 8 on an SK-AM69 or Aquila AM69 board
             * The DMPAC blocks stay (has-dmpac clears the fuses only):
             * they are wired into the HTS, FOCO, PSI-L and the DMPAC INTD
             * at several places.
             * HW-VERIFY(dmpac): on AM6958 the DMPAC (DMPAC0 0x0f400000-0x0f6fffff: CTSET, INTD, DOF, SDE, DRU) behaves as unmapped space, while the model keeps every DMPAC block answering as on the AM69A parts and clears only DEVICE_FEATURE4 bits 17:16; TI: SPRSP92F Table 4-1 gives AM6958 DMPAC "No", the TRM gives no behaviour for a block a part lacks; check: on an AM6958 board U-Boot md.l 0x0f401000 1 (DMPAC0_INTD_0 revision): note value or abort
             */
            { J784S4_WKUP_DEVICE_FEATURE6, J784S4_DF6_UFS0, s->has_ufs },
            { J784S4_WKUP_DEVICE_FEATURE1, J784S4_DF1_C71_CORES,
              s->has_c7x },
            { J784S4_WKUP_DEVICE_FEATURE4, J784S4_DF4_VPAC0, s->has_vpac0 },
            { J784S4_WKUP_DEVICE_FEATURE4, J784S4_DF4_DMPAC_SDE,
              s->has_dmpac },
        };

        for (int i = 0; i < ARRAY_SIZE(cut); i++) {
            if (cut[i].has) {
                continue;
            }
            j784s4_efuse_set(s, J784S4_CMMR_WKUP, cut[i].off,
                             j784s4_efuse_get(s, J784S4_CMMR_WKUP,
                                              cut[i].off) & ~cut[i].clear);
        }
    }
    if (!s->has_gpu) {
        /*
         * TDA4AH88/TDA4AP88 (SPRSP79D Table 4-1: no GPU), and TDA4APE6/
         * TDA4APE4 (SPRSPB4C Table 4-1: no GPU): DEVICE_FEATURE1 bit 12
         * GPU clear (sheet 76: "GPU is enabled when set").
         * HW-VERIFY(efuse): on TDA4AH88 and TDA4AP88 DEVICE_FEATURE1 (0x43000064) bit 12 GPU reads 0, the register 0x000f003f (TDA4AH88) and 0x0007003f (TDA4AP88); TI: SPRSP79D Table 4-1 gives both parts GPU "No", workbook sheet 76 gives the field reset X (efuse), no part's value; check: U-Boot md.l 0x43000060 8 on a TDA4AH88 or TDA4AP88 board, the second word
         * HW-VERIFY(efuse): on TDA4APE6 and TDA4APE4 DEVICE_FEATURE1 (0x43000064) bit 12 GPU reads 0, the register 0x0007003f with the J742S2 parts' C71_CORE3 cut; TI: SPRSPB4C Table 4-1 gives both parts GPU "No", workbook sheet 76 gives the field reset X (efuse), no part's value; check: U-Boot md.l 0x43000060 8 on a TDA4APE6 or TDA4APE4 board, the second word
         */
        j784s4_efuse_set(s, J784S4_CMMR_WKUP, J784S4_WKUP_DEVICE_FEATURE1,
                         j784s4_efuse_get(s, J784S4_CMMR_WKUP,
                                          J784S4_WKUP_DEVICE_FEATURE1) &
                         ~J784S4_DF1_GPU);
    }
}

/*
 * The SoC UID TISCI GET_SOC_UID returns when the machine gives none
 * (soc-uid=): the SHA-256 of the 16 DIE_ID bytes, so a part with its own
 * DIE_ID fuses has its own UID.
 * HW-VERIFY(efuse): the 256-bit SoC UID is the SHA-256 of DIE_ID0-3 (little-endian words, DIE_ID0 first); with the stand-in DIE_ID it is not all zero; TI: TISCI security/runtime_debug "Unique identifier for the SoC (SoC UID) ... calculated on the device by the BOOT ROM", Secure Debug guide: 64 hex digits (sample c89491b8...), all zero is a debug certificate's wildcard; what the ROM calculates it from is not stated; check: on the EVM send TISCI_MSG_GET_SOC_UID (0x9021) or read the last 32 bytes the ROM prints in UART boot mode, and md.l 0x43000020 4: put both into the machine's soc-uid= and efuse= (the model's derivation is right only if sha256 of the 16 DIE_ID bytes equals the UID)
 */
static void j784s4_soc_uid_default(TIJ784S4State *s)
{
    uint8_t die[16], *uid = NULL;
    size_t len = 0;

    if (s->sec_fuse[4]) {
        return;
    }
    for (int i = 0; i < 4; i++) {
        stl_le_p(die + 4 * i, j784s4_efuse_get(s, J784S4_CMMR_WKUP,
                                               J784S4_WKUP_DIE_ID0 + 4 * i));
    }
    qcrypto_hash_bytes(QCRYPTO_HASH_ALGO_SHA256, (const char *)die,
                       sizeof(die), &uid, &len, &error_abort);
    ti_dmsc_set_soc_uid(&s->dmsc, uid);
    g_free(uid);
}

static bool j784s4_efuse_parse(TIJ784S4State *s, Error **errp)
{
    static const char *const inst_names[] = {
        [J784S4_CMMR_MAIN] = "MAIN", [J784S4_CMMR_MCU] = "MCU",
        [J784S4_CMMR_WKUP] = "WKUP",
    };
    g_auto(GStrv) pairs = NULL;

    s->efuse_ovr = g_hash_table_new(g_direct_hash, g_direct_equal);
    j784s4_efuse_seed(s);
    if (!s->efuse || !*s->efuse) {
        return true;
    }
    pairs = g_strsplit_set(s->efuse, ",;", -1);
    for (int i = 0; pairs[i]; i++) {
        char *eq = strchr(pairs[i], '='), *name = pairs[i], *dot;
        const J784S4Efuse *hit = NULL;
        int want = -1, hits = 0;
        uint64_t val;

        if (!*g_strstrip(pairs[i])) {
            continue;
        }
        if (!eq) {
            error_setg(errp, "efuse: '%s' is not NAME=value", pairs[i]);
            return false;
        }
        *eq = 0;
        g_strstrip(name);
        if (qemu_strtou64(g_strstrip(eq + 1), NULL, 0, &val) < 0 ||
            val > UINT32_MAX) {
            error_setg(errp, "efuse: %s: not a 32-bit value", name);
            return false;
        }
        if (!g_ascii_strncasecmp(name, "CTRL_MMR_CFG0_", 14)) {
            name += 14;
        }
        {
            uint32_t off, mask;

            if (j784s4_vtm_fuse_find(name, &off, &mask)) {
                if (val & ~mask) {
                    error_setg(errp, "efuse: %s=0x%" PRIx64 " sets bits "
                               "outside its fuse fields 0x%08x", name, val,
                               mask);
                    return false;
                }
                g_hash_table_insert(s->efuse_ovr,
                                    J784S4_EFUSE_KEY(J784S4_EFUSE_VTM, off),
                                    GUINT_TO_POINTER((guint)val));
                continue;
            }
        }
        dot = strchr(name, '.');
        if (dot) {
            *dot = 0;
            for (int k = 0; k < ARRAY_SIZE(inst_names); k++) {
                if (!g_ascii_strcasecmp(name, inst_names[k])) {
                    want = k;
                }
            }
            if (want < 0) {
                error_setg(errp, "efuse: no CTRL_MMR instance '%s'", name);
                return false;
            }
            name = dot + 1;
        }
        for (size_t k = 0; k < ARRAY_SIZE(j784s4_efuses); k++) {
            const J784S4Efuse *t = &j784s4_efuses[k];

            if (!g_ascii_strcasecmp(t->name, name) &&
                (want < 0 || t->inst == want)) {
                hit = t;
                hits++;
            }
        }
        if (!hits) {
            error_setg(errp, "efuse: %s is not an eFuse-loaded CTRL_MMR "
                       "register or VTM fuse", name);
            return false;
        }
        if (hits > 1) {
            error_setg(errp, "efuse: %s is in more than one CTRL_MMR: give "
                       "MAIN., MCU. or WKUP.", name);
            return false;
        }
        if (val & ~hit->fuse) {
            error_setg(errp, "efuse: %s=0x%" PRIx64 " sets bits outside "
                       "its fuse fields 0x%08x", name, val, hit->fuse);
            return false;
        }
        j784s4_efuse_set(s, hit->inst, hit->offset, val);
    }
    return true;
}

/*
 * The fuse bits of the eFuse registers among stored registers @lo (resets
 * @lr, same order), in place.
 */
static void j784s4_efuse_map(TIJ784S4State *s, int inst, QList *lo,
                             QList *lr)
{
    g_autoptr(GArray) r = g_array_new(false, false, sizeof(uint32_t));
    const QListEntry *e;
    QObject *o;
    size_t i = 0;

    while ((o = qlist_pop(lr))) {
        uint32_t v = qnum_get_int(qobject_to(QNum, o));

        g_array_append_val(r, v);
        qobject_unref(o);
    }
    QLIST_FOREACH_ENTRY(lo, e) {
        uint32_t off = qnum_get_int(qobject_to(QNum, e->value));

        qlist_append_int(lr, j784s4_efuse_reset(s, inst, off,
                                                g_array_index(r, uint32_t,
                                                              i++)));
    }
}

#define J784S4_PADCONFIG_LOCK   0x80000000u
#define J784S4_CLKSEL_WRTLOCK   0x80000000u
#define J784S4_PCI_DEVICE_ID    0x210
#define J784S4_ACSPCIE_CTRL(n)  (0x18090 + 4 * (n))
#define J784S4_ACSPCIE_BANDGAP_OK BIT(24)
#define J784S4_USB_DEVICE_ID    0x220
/*
 * WKUP PMCTRL_SYS (l.53289-53292): a write to PMIC_EN (bit 4) counts
 * only with a 1 to the pmic_en_we field in that same access; the sheet lists no such field (31:5 reserved), so bit 5,
 * next to PMIC_EN, is our choice.
 */
#define J784S4_PMCTRL_SYS_PMIC_EN_WE 0x20u
/* LOCKn_KICK0/1 partitions, sheet 76 l.191-71322 (LOCKn_KICK0 rows) */
#define J784S4_MAIN_KICK_PARTS  0xaf    /* 0, 1, 2, 3, 5, 7 */
#define J784S4_MCU_KICK_PARTS   0x0f
#define J784S4_WKUP_KICK_PARTS  0xff

/*
 * WWDn_CLKSEL and MCU_RTIn_CLKSEL bit 31 WRTLOCK (sheet 76 l.16682-17664,
 * 50899, 50925, R/W): "when set, locks <reg> from further writes until
 * the next module reset".
 */
static uint32_t j784s4_ctrlmmr_wrtlock(int inst, uint32_t offset)
{
    if (inst == J784S4_CMMR_MAIN) {
        for (unsigned i = 0; i < ARRAY_SIZE(j784s4_wwd_of_rti); i++) {
            bool mcu;

            if (j784s4_clksel_reg(J784S4_TIMER_CLKSEL_NUM +
                                  J784S4_MCU_TIMER_CLKSEL_NUM + i, &mcu) ==
                offset && !mcu) {
                return J784S4_CLKSEL_WRTLOCK;
            }
        }
    } else if (inst == J784S4_CMMR_MCU &&
               offset >= J784S4_MCU_RTI_CLKSEL &&
               offset < J784S4_MCU_RTI_CLKSEL + 4 * J784S4_MCU_RTI_CLKSEL_NUM) {
        return J784S4_CLKSEL_WRTLOCK;
    }
    if (offset >= J784S4_PADCONFIG_FIRST && offset < J784S4_PADCONFIG_END) {
        return J784S4_PADCONFIG_LOCK;
    }
    return 0;
}

/*
 * The initiator timeout gaskets' controls (TRM SPRUJ52E 3.2.7.2 and Table
 * 5-196; sheet 76 l.4229-5529, l.48253): CTRL_MMR0 MAIN_MTOGn_CTRL
 * (4600h-46ACh, 27 gaskets) and MCU_CTRL_MMR0 MCU_MTOG0_CTRL (4300h).
 * IDLE_STAT (bit 31, R, reset X) "When high, indicates MTOGn is idle"
 * reads 1: a QEMU initiator's transaction is over when its access
 * returns, so no gasket holds one when software reads the register.
 * TIMEOUT_EN (15), FORCE_TIMEOUT (23:16, 95h "Force a gasket timeout") and
 * TIMEOUT_VAL (2:0) are stored with their R/W bits: no transaction can
 * time out, and a forced timeout raises the gasket's ESM event
 * (j784s4_mtog_write()) but flushes nothing.
 * HW-VERIFY(ctrl): every MTOG's IDLE_STAT reads 1 whenever software reads it (no transaction of the gasket's initiator outstanding), also after a forced timeout (FORCE_TIMEOUT 95h with TIMEOUT_EN) and after the force is cleared; TI: sheet 76 gives IDLE_STAT reset X and "When high, indicates MTOGn is idle", silent on its value during and after a forced timeout; check: U-Boot on the EVM with CTRL_MMR0 partition 1 unlocked (mw.l 0x00105008 0x68ef3490; mw.l 0x0010500c 0xd172bc5a): md.l 0x00104600 1 (MAIN_MTOG0_CTRL) reads 0x80000000; mw.l 0x00104610 0x00958000 (MTOG4, eMMC1 reads, with no eMMC1 traffic) and md.l 0x00104610 1: 0x80958000 means the model is right; mw.l 0x00104610 0 afterwards
 */
#define J784S4_MTOG_IDLE_STAT       0x80000000u

static bool j784s4_ctrlmmr_stub_mtog(const J784S4CtrlMmrStub *t)
{
    return strstr(t->name, "_MTOG") != NULL;    /* MAIN_MTOGn, MCU_MTOG0 */
}

/*
 * Stub values the generator leaves at 0 (efuse "X" resets) where sheet 76's
 * field text gives the value: CTRL_MMR0 PCI_DEVICE_ID DEVICE_ID "Product ID
 * defaults to 16'hB012", USB_DEVICE_ID "defaults to 16'h6167" (l.185-190;
 * a reading that "defaults to" is the value read after reset); the MTOG
 * controls' IDLE_STAT (j784s4_ctrlmmr_stub_mtog()).
 */
static uint32_t j784s4_ctrlmmr_stub_reset(TIJ784S4State *s,
                                          const J784S4CtrlMmrStub *t)
{
    if (j784s4_ctrlmmr_stub_mtog(t)) {
        return t->reset | J784S4_MTOG_IDLE_STAT;
    }
    if (t->inst == J784S4_CMMR_MAIN && t->offset == J784S4_PCI_DEVICE_ID) {
        return t->reset | 0xb0120000u;
    }
    if (t->inst == J784S4_CMMR_MAIN && t->offset == J784S4_USB_DEVICE_ID) {
        return t->reset | 0x61670000u;
    }
    if (t->inst == J784S4_CMMR_WKUP &&
        t->offset == J784S4_WKUP_SMS_WFI_STATUS) {
        return t->reset | 1;
    }
    if (t->inst == J784S4_CMMR_WKUP &&
        t->offset == J784S4_WKUP_IO_VOLTAGE_STAT) {
        return t->reset | (s->io_voltage_stat & 0x00010707u);
    }
    return t->reset;
}

/*
 * Rows of the stub table whose function ti-k3-ctrlmmr performs itself, so
 * they are no stubs and log no -d unimp line: the claim registers
 * CLAIMREG_Pp_Ry (Proxy1, R/W) and CLAIMREG_Pp_Ry_READONLY (Proxy0, the
 * same value; TRM SPRUJ52E 5.1.2.4: a set bit makes its register read-
 * only at its Proxy0 address, PROXY_ERR), the IPC_SETx/IPC_CLRx pairs of
 * CTRL_MMR0 and MCU_CTRL_MMR0 ("ipc", 5.1.2.6) and partition 0's
 * interrupt and fault registers ("err-regs", 5.1.2.5, which ti-k3-ctrlmmr
 * serves before these rows).
 * HW-VERIFY(ctrl): a write to CLAIMREG_Pp_Ry_READONLY at its Proxy0 address (p * 4000h + 1100h + 4y) changes nothing and raises no CTRL_MMR error, and the claim registers of a partition with no Proxy1 copies (CTRL_MMR0 and MCU_CTRL_MMR0 partition 4) store their value but claim nothing; TI: TRM SPRUJ52E 5.1.2.4: the Proxy registers can be read at their Proxy0 address at any time, but written only at their Proxy1 address, silent on what a Proxy0 write does; sheet 76 gives _READONLY R and lists no Proxy1 copies in those partitions; check: U-Boot with WKUP partition 0 unlocked (mw.l 0x43001008 0x68ef3490; mw.l 0x4300100c 0xd172bc5a): mw.l 0x43001014 0xf (clear the raw errors); mw.l 0x43001100 0xffffffff; md.l 0x43001100 1 reads 0 and md.l 0x43001010 1 reads 0 if the model is right
 */
static bool j784s4_ctrlmmr_stub_own(const J784S4CtrlMmrStub *t)
{
    return g_str_has_prefix(t->name, "CLAIMREG_P") ||
           (t->inst != J784S4_CMMR_WKUP &&
            (g_str_has_prefix(t->name, "IPC_SET") ||
             g_str_has_prefix(t->name, "IPC_CLR"))) ||
           (t->offset >= 0x1010 && t->offset <= 0x1030);
}

/*
 * True for a clock select, divider or gate of the generated tables
 * (ti-j784s4-clk-regs.c.inc, sheet 77) at @off of CTRL_MMR instance @inst
 * that nothing acts on: no clock-engine link names its register and it is
 * no PLL reference select. Those are stubs, stored with TI's reset and
 * R/W fields; the first access logs LOG_UNIMP (rw-unimp): their clocks
 * (observation and board outputs, PCIe, UFS, DSS, audio, DCC and the
 * like) feed nothing QEMU models
 * (docs/j784s4/blocks/clocks-reset-power/registers.md).
 */
static bool j784s4_clk_reg_stub(int inst, uint32_t off)
{
    const TIDmscClkMap *m = &ti_dmsc_j784s4_clk;
    const uint32_t (*t)[3];
    size_t n;
    uint8_t dom;
    bool found = false;

    switch (inst) {
    case J784S4_CMMR_MAIN:
        t = j784s4_main_clkctl_regs;
        n = ARRAY_SIZE(j784s4_main_clkctl_regs);
        dom = TI_DMSC_REG_MAIN_MMR;
        break;
    case J784S4_CMMR_MCU:
        t = j784s4_mcu_clkctl_regs;
        n = ARRAY_SIZE(j784s4_mcu_clkctl_regs);
        dom = TI_DMSC_REG_MCU_MMR;
        break;
    case J784S4_CMMR_WKUP:
        t = j784s4_wkup_clkctl_regs;
        n = ARRAY_SIZE(j784s4_wkup_clkctl_regs);
        dom = TI_DMSC_REG_WKUP_MMR;
        if (m->ref_dom == dom &&
            (off == m->mcu_ref_reg ||
             (off >= m->main_ref_reg && off < m->main_ref_reg + 4 * 32))) {
            return false;
        }
        break;
    default:
        return false;
    }
    for (size_t i = 0; i < n && !found; i++) {
        found = t[i][0] == off;
    }
    if (!found) {
        return false;
    }
    for (size_t i = 0; i < m->num_links; i++) {
        if (m->links[i].kind != TI_DMSC_LINK_RATE &&
            m->links[i].reg_dom == dom && m->links[i].reg == off) {
            return false;
        }
    }
    return true;
}

/*
 * Read-only status the model gives a value (sheet 76 reset X;
 * j784s4_ctrlmmr_stub_reset()):
 * - WKUP SMS_WFI_STATUS TIFS_M4_WFI (bit 0) 1: the DMSC model answers each
 *   message within the access that sends it, so software never sees TIFS
 *   busy; HSM_M4_WFI 0 (no HSM firmware runs);
 * - WKUP PM_PERMISSION DEBUG_ACTIVE 0: no debugger attaches (debug/trace
 *   is access/lock read-back only, docs scope 2026-12-01);
 * - WKUP IO_VOLTAGE_STAT: the board's I/O supply levels, property
 *   "io-voltage-stat" of the SoC.
 * HW-VERIFY(ctrl): SMS_WFI_STATUS reads 00000001h (TIFS M4 in WFI between messages, HSM M4 not in WFI) whenever software reads it; TI: sheet 76 l.53333 "Indicates WFI status of the TIFS/HSM M4 processor in SMS", reset X; check: U-Boot md.l 0x43014400 1 a few times after boot
 * HW-VERIFY(ctrl): PM_PERMISSION reads 0 without a debugger; TI: sheet 76 l.53329 DEBUG_ACTIVE "Debug mode activated", reset X; check: U-Boot md.l 0x43014300 1 with no JTAG attached (model 0), then with CCS attached (1)
 * HW-VERIFY(ctrl): IO_VOLTAGE_STAT on the J784S4 EVM reads 00000206h: MCU_FLASH (bit 1), MCU_RGMII (bit 2) and MAIN_MMC0 (bit 9) at 1.8 V, MCU_GEN, MAIN_GEN, MAIN_MMC1 and HYPERNET at 3.3 V (the model's default of property io-voltage-stat); TI: sheet 76 l.53533 "Indicates the I/O voltage of each LVCMOS dual I/O group", reset X, the levels are the board's; check: U-Boot md.l 0x430180b0 1 on the EVM, put the value into -global ti-j784s4.io-voltage-stat=
 */

/*
 * Stubs of sheet 76 whose function the model has (not logged under -d
 * unimp): EQEP_STAT, MCASP1-4_CTRL, DBG/FW/NONFW/MAIN_CBA_ERR_STAT
 * (wired above);
 * BOOT_PROGRESS, "written by ROM to indicate boot progression", R/W, a
 * scratch word to the hardware; SMS_WFI_STATUS, PM_PERMISSION and
 * IO_VOLTAGE_STAT (j784s4_ctrlmmr_stub_reset()); WKUP_GPIO_CTRL WAKEN,
 * its one field (read by ti-j784s4-pads.c j784s4_wkup_gpio_clk(): with
 * WKUP_PSC0 LPSC 3 in Disable, WAKEN keeps WKUP_GPIO0/1 clocked and
 * detecting wake-up edges, TRM 5.5.16.3; qtest
 * /j784s4-gpio-gate/clkstop-wake, clkstop); and the electrical
 * controls whose only function is analog, which an emulator stores:
 * I2C0, MCU_I2C0/1 and WKUP_I2C0 _CTRL HS_MCS_EN (the SCL current-source
 * pull-up), SDIO1_CTRL DRV_STR (pad drive strength), USB0_PHY_CTRL
 * CORE_VOLTAGE (the PHY's core supply level).
 * HW-VERIFY(ctrl): BOOT_PROGRESS reads 0 when the first boot loader starts and is reset only by a cold reset (MCU_PORz) like the rest of WKUP partition 0; the model has no ROM, so nothing writes it before the guest; TI: sheet 76 l.51853: the ROM writes it to show how far boot has got, with values the ROM defines, reset 0h; check: U-Boot R5 SPL (first instruction, JTAG) or U-Boot: md.l 0x43000044 1 after a cold boot and after a warm reset (SW_MCU_WARMRST): the ROM's last value, which the model then should write at handoff
 * HW-VERIFY(ctrl): I2C0_CTRL, MCU_I2C0_CTRL, MCU_I2C1_CTRL, WKUP_I2C0_CTRL HS_MCS_EN, SDIO1_CTRL DRV_STR and USB0_PHY_CTRL CORE_VOLTAGE change only the pads' or PHY's analog behaviour (pull-up current, drive strength, core supply), nothing software can read back elsewhere; TI: sheet 76 l.3325, 46488, 46491, 52428 (turns on the SCL output's current-source pull-up), l.1562 (pad drive strength of the MMC1 SDIO pins), l.514 (picks the USB PHY's core supply voltage); check: none needed for software: write each and read it back (stored), measure SCL rise time / pad drive on a scope
 */
static bool j784s4_ctrlmmr_stub_modelled(int inst, uint32_t off)
{
    switch (inst) {
    case J784S4_CMMR_MAIN:
        return off == J784S4_EQEP_STAT ||
               (off >= J784S4_MCASP_CTRL(1) && off <= J784S4_MCASP_CTRL(4)) ||
               off == 0x42e0 ||         /* I2C0_CTRL */
               off == 0x41b4 ||         /* SDIO1_CTRL */
               off == 0x4008;           /* USB0_PHY_CTRL */
    case J784S4_CMMR_MCU:
        return off == 0x4080 || off == 0x4084;  /* MCU_I2C0/1_CTRL */
    case J784S4_CMMR_WKUP:
        return off == J784S4_WKUP_BOOT_PROGRESS ||
               off == J784S4_WKUP_DBG_CBA_ERR_STAT ||
               off == J784S4_WKUP_FW_CBA_ERR_STAT ||
               off == J784S4_WKUP_NONFW_CBA_ERR_STAT ||
               off == J784S4_WKUP_MAIN_CBA_ERR_STAT ||
               off == J784S4_WKUP_PM_PERMISSION ||
               off == J784S4_WKUP_SMS_WFI_STATUS ||
               off == J784S4_WKUP_IO_VOLTAGE_STAT ||
               off == 0x4020 ||         /* WKUP_GPIO_CTRL */
               off == 0x4030 ||         /* WKUP_I2C0_CTRL */
               off == 0x8014;           /* HFOSC1_CTRL (ti_dmsc_hfosc1_rate) */
    }
    return false;
}

/* Realized CTRL_MMR @dev of instance @inst: its modelled stubs not logged */
static void j784s4_ctrlmmr_mark_modelled(DeviceState *dev, int inst)
{
    for (size_t i = 0; i < ARRAY_SIZE(j784s4_ctrlmmr_stubs); i++) {
        if (j784s4_ctrlmmr_stubs[i].inst == inst &&
            j784s4_ctrlmmr_stub_modelled(inst,
                                         j784s4_ctrlmmr_stubs[i].offset)) {
            ti_k3_ctrlmmr_rw_set_modelled(TI_K3_CTRLMMR(dev),
                                          j784s4_ctrlmmr_stubs[i].offset);
        }
    }
}

/*
 * Interface and power controls of sheet 76 kept as stubs (TI's reset and
 * R/W fields stored, the first access logged under -d unimp), their
 * function having no modelled receiver: SERDES0/1/2/4_CTRL RET_EN (no
 * SERDES PHY), SOCA_SEL/SOCB_SEL (the EPWMs' SOCA/SOCB events are not
 * modelled), DPHY_TX0/1_CTRL (no D-PHY), VUSR_CTRL (no Hyperlink),
 * MCU_I3C0_CTRL0/1 (no I3C bus), CC_FLUSH_CTRLn (MSMC interfaces never
 * hang in the model, a flush would discard nothing), MAIN_VDOM_CTRL (no
 * MAIN power-off isolation).
 * DEEPSLEEP_CTRL is modelled (ti-j784s4-pads.c: FORCE_DS_MAIN / _WKUP put
 * the domain's pads in their deep-sleep state, as PADCONFIG FORCE_DS_EN).
 * DBG_CBA_ERR_STAT, FW_CBA_ERR_STAT and MAIN_CBA_ERR_STAT are wired (see
 * j784s4_cba_seg_err()).
 * HW-VERIFY(ctrl): MCU_I3C0_CTRL0 resets to 01020000h with bits 15:9 reading 0; TI: sheet 76 l.46477 gives the register reset 1020000h but the reserved field 15:9 reset 1h (which would read 01020200h); check: U-Boot md.l 0x40f04070 1 after a cold boot
 * HW-VERIFY(ctrl): CSI_RX_LOOPBACK resets to 00000008h with bits 31:4 reading 0; TI: sheet 76 l.3415 gives the register reset 8h but the reserved field 31:4 reset 40h; check: U-Boot md.l 0x001043f0 1 after a cold boot
 * HW-VERIFY(ctrl): CC_FLUSH_CTRLn reads back any 8-bit value written, 95h included (FLUSH is R/W, only 95h asserts the flush); TI: sheet 76 l.5579-5622 "8'h95 - Force a flush ... All others - Normal operation", silent on the read-back; check: with nothing running on C7x 0 (CC_FLUSH_CTRL4, 0x001046D0): mw.l 0x001046d0 0x95; md.l 0x001046d0 1; mw.l 0x001046d0 0
 */

/*
 * Appends instance @inst's table registers and then its stubs (those
 * whose offset is neither in @lo nor in the "reg-offsets" set before) to
 * the rw lists; sets "rw-wrtlock", "rw-w1c" (@lc: the entries for the
 * registers before, or NULL for none), "rw-w1s", "rw-share",
 * "rw-andwith", "rw-unimp", the names, "kick-partitions" and
 * "proxy-partitions".
 */
static void j784s4_ctrlmmr_regs_add(TIJ784S4State *s, DeviceState *dev,
                                    int inst, QList *lo, QList *lr,
                                    QList *lm, QList *la, QList *lc)
{
    TIK3CtrlMmrState *c = TI_K3_CTRLMMR(dev);
    QList *lw = qlist_new(), *ls = qlist_new(), *lsh = qlist_new();
    QList *lan = qlist_new(), *lu = qlist_new(), *lonce = qlist_new();
    g_autoptr(GHashTable) have = g_hash_table_new(g_direct_hash,
                                                  g_direct_equal);
    const QListEntry *e;
    const char **names;
    size_t n0 = qlist_size(lo), n, i0;

    QLIST_FOREACH_ENTRY(lo, e) {
        g_hash_table_add(have, GUINT_TO_POINTER(
                             (guint)qnum_get_int(qobject_to(QNum, e->value))));
    }
    for (uint32_t i = 0; i < c->num_reg_offsets; i++) {
        g_hash_table_add(have, GUINT_TO_POINTER(c->reg_offsets[i]));
    }
    if (!lc) {
        lc = qlist_new();
        for (size_t i = 0; i < n0; i++) {
            qlist_append_int(lc, 0);
        }
    }
    QLIST_FOREACH_ENTRY(lo, e) {
        uint32_t o = qnum_get_int(qobject_to(QNum, e->value));

        qlist_append_int(lw, j784s4_ctrlmmr_wrtlock(inst, o));
        qlist_append_int(ls, 0);
        qlist_append_int(lsh, 0);
        qlist_append_int(lan, 0);
        qlist_append_int(lu, j784s4_clk_reg_stub(inst, o));
    }
    for (size_t i = 0; i < ARRAY_SIZE(j784s4_ctrlmmr_regs); i++) {
        uint32_t o = j784s4_ctrlmmr_regs[i].offset;

        if (j784s4_ctrlmmr_regs[i].inst != inst) {
            continue;
        }
        qlist_append_int(lo, o);
        /*
         * ACSPCIE0/1_CTRL BANDGAP_OK (bit 24, R, reset X): the bandgap is
         * powered and good from reset.
         * HW-VERIFY(ctrl): ACSPCIE0_CTRL and ACSPCIE1_CTRL read 01000003h after reset (BANDGAP_OK 1 whatever PWRDN0/1 and AIPOFF say: PWRDN tristates only the PAD IO buffers); TI: sheet 76 l.27530, 27538 "Bandgap output okay", reset X; check: U-Boot md.l 0x00118090 2, then mw.l 0x00118090 0x100 (AIPOFF) and md.l again
         */
        qlist_append_int(lr, j784s4_ctrlmmr_regs[i].reset |
                         (inst == J784S4_CMMR_MAIN &&
                          (o == J784S4_ACSPCIE_CTRL(0) ||
                           o == J784S4_ACSPCIE_CTRL(1)) ?
                          J784S4_ACSPCIE_BANDGAP_OK : 0));
        qlist_append_int(lm, j784s4_ctrlmmr_regs[i].mask);
        qlist_append_int(la, 0);
        qlist_append_int(lc, 0);
        qlist_append_int(ls, 0);
        qlist_append_int(lsh, 0);
        qlist_append_int(lan, 0);
        qlist_append_int(lu, 0);
        qlist_append_int(lw, j784s4_ctrlmmr_wrtlock(inst, o));
    }
    n = qlist_size(lo);
    names = g_new0(const char *, n + ARRAY_SIZE(j784s4_ctrlmmr_stubs) + 1);
    i0 = 0;
    QLIST_FOREACH_ENTRY(lo, e) {
        if (i0 < n0 &&
            j784s4_clk_reg_stub(inst, qnum_get_int(qobject_to(QNum,
                                                              e->value)))) {
            names[i0] = "clock select/divider/gate, no modelled consumer";
        }
        i0++;
    }
    for (size_t i = 0; i < ARRAY_SIZE(j784s4_ctrlmmr_stubs); i++) {
        const J784S4CtrlMmrStub *t = &j784s4_ctrlmmr_stubs[i];

        if (t->inst != inst ||
            g_hash_table_contains(have, GUINT_TO_POINTER(t->offset))) {
            continue;
        }
        names[n++] = t->name;
        g_hash_table_add(have, GUINT_TO_POINTER(t->offset));
        qlist_append_int(lo, t->offset);
        /* PMCTRL_IO_0/1 IO_ON_STATUS: all IOs on out of reset */
        qlist_append_int(lr, j784s4_ctrlmmr_stub_reset(s, t) |
                         (inst == J784S4_CMMR_WKUP &&
                          (t->offset == J784S4_WKUP_PMCTRL_IO_0 ||
                           t->offset == J784S4_WKUP_PMCTRL_IO_1) ?
                          J784S4_PMCTRL_IO_ON_STATUS : 0));
        qlist_append_int(lm, t->mask);
        qlist_append_int(la, 0);
        qlist_append_int(lc, t->w1c);
        qlist_append_int(ls, t->w1s);
        /* HW-VERIFY(ctrl): INTR_ENABLE and INTR_ENABLE_CLEAR both read the current enable bits, and INTR_ENABLED_STATUS_CLEAR reads the raw status ANDed with the enables; TI: TRM SPRUJ52E 5.1.2.5 and workbook sheet 76 give the access types (R/W1TS, R/W1TC) only; what INTR_ENABLE_CLEAR reads back is not said; check: U-Boot: mw.l 0x43001018 0x4 (WKUP_CTRL_MMR0 INTR_ENABLE, bit 2 KICK_ERR; this enables an interrupt to MCU R5FSS0 VIM input 119 meanwhile); md.l 0x43001018 2: the model is right if both words (INTR_ENABLE at 0x43001018, INTR_ENABLE_CLEAR at 0x4300101c) read 0x00000004; mw.l 0x4300101c 0x4 clears it again */
        qlist_append_int(lsh, t->share);
        qlist_append_int(lan, t->andwith);
        {
            const J784S4Efuse *f = j784s4_efuse_find(inst, t->offset);
            /* the sleep area's registers with their function modelled */
            bool sleep = inst == J784S4_CMMR_WKUP &&
                         (t->offset == J784S4_WKUP_PMCTRL_IO_0 ||
                          t->offset == J784S4_WKUP_PMCTRL_IO_1 ||
                          t->offset == J784S4_WKUP_DEEPSLEEP_CTRL ||
                          (t->offset >= J784S4_WKUP_HYPERNET_WAKE_CTRL &&
                           t->offset <= J784S4_WKUP_MCU_GEN_WAKE_STAT1));

            /* a fused value that is the register's function: implemented */
            qlist_append_int(lu, !(sleep || j784s4_ctrlmmr_stub_own(t) ||
                                   j784s4_ctrlmmr_stub_mtog(t) ||
                                   (f && f->value)));
        }
        qlist_append_int(lw, 0);
    }
    /*
     * eFuse registers no list serves (the WKUP *_CLKGATE_CTRL nogate
     * fuses): stubs with the sheet's reset and R/W bits, fuse bits loaded.
     */
    for (size_t i = 0; i < ARRAY_SIZE(j784s4_efuses); i++) {
        const J784S4Efuse *f = &j784s4_efuses[i];

        if (f->inst != inst || f->offset == J784S4_WKUP_JTAG_USER_ID ||
            g_hash_table_contains(have, GUINT_TO_POINTER(f->offset))) {
            continue;
        }
        names[n++] = f->name;
        qlist_append_int(lo, f->offset);
        qlist_append_int(lr, f->reset);
        qlist_append_int(lm, f->rw);
        qlist_append_int(la, 0);
        qlist_append_int(lc, 0);
        qlist_append_int(ls, 0);
        qlist_append_int(lsh, 0);
        qlist_append_int(lan, 0);
        qlist_append_int(lu, !f->value);
        qlist_append_int(lw, 0);
    }
    j784s4_efuse_map(s, inst, lo, lr);
    /* MCU MAC_ID0/1: one write allowed per module reset */
    QLIST_FOREACH_ENTRY(lo, e) {
        uint32_t o = qnum_get_int(qobject_to(QNum, e->value));

        qlist_append_int(lonce, inst == J784S4_CMMR_MCU &&
                                (o == J784S4_MCU_MAC_ID0 ||
                                 o == J784S4_MCU_MAC_ID1));
    }
    ti_k3_ctrlmmr_set_rw_names(c, names);
    qdev_prop_set_array(dev, "rw-wrtlock", lw);
    qdev_prop_set_array(dev, "rw-w1c", lc);
    qdev_prop_set_array(dev, "rw-w1s", ls);
    qdev_prop_set_array(dev, "rw-share", lsh);
    qdev_prop_set_array(dev, "rw-andwith", lan);
    qdev_prop_set_array(dev, "rw-unimp", lu);
    {
        QList *lwe = qlist_new();

        QLIST_FOREACH_ENTRY(lo, e) {
            qlist_append_int(lwe, inst == J784S4_CMMR_WKUP &&
                             qnum_get_int(qobject_to(QNum, e->value)) ==
                             J784S4_WKUP_PMCTRL_SYS ?
                             J784S4_PMCTRL_SYS_PMIC_EN_WE : 0);
        }
        qdev_prop_set_array(dev, "rw-we", lwe);
    }
    qdev_prop_set_array(dev, "rw-once", lonce);
    qdev_prop_set_uint32(dev, "proxy-partitions",
                         inst == J784S4_CMMR_MAIN ? J784S4_MAIN_PROXY_PARTS :
                         inst == J784S4_CMMR_MCU ? J784S4_MCU_PROXY_PARTS :
                         J784S4_WKUP_PROXY_PARTS);
    qdev_prop_set_uint32(dev, "kick-partitions",
                         inst == J784S4_CMMR_MAIN ? J784S4_MAIN_KICK_PARTS :
                         inst == J784S4_CMMR_MCU ? J784S4_MCU_KICK_PARTS :
                         J784S4_WKUP_KICK_PARTS);
}

/*
 * The partitions TI's SPL unlocks at its start (U-Boot 11.02.18
 * arch/arm/mach-k3/j784s4/j784s4_init.c ctrl_mmr_unlock(), from
 * k3_spl_init() on the R5 and the A72): WKUP 0-4, 6, 7; MCU 0-4 (4 has
 * no kick registers in sheet 76); MAIN 0, 1, 2, 3, 5, 7.
 */
#define J784S4_WKUP_SPL_UNLOCKED    0xdf
#define J784S4_MCU_SPL_UNLOCKED     0x1f
#define J784S4_MAIN_SPL_UNLOCKED    0xaf

/*
 * Kick lock, fault capture and IPC of a CTRL_MMR instance (TRM SPRUJ52E
 * 5.1.2.3-5.1.2.6). ctrlmmr-lock=auto/on enforce the lock; with auto and
 * spl_standin (the board's spl-standin: A72 code booted with no R5 SPL in
 * front, -kernel or tispl=) the machine starts where TI's SPL would have
 * left it, these partitions open (the same stand-in as the DMSC's
 * "spl-clocks"). Without it every partition is locked out of reset, as on
 * hardware: TI's tiboot3, an R5 program or a test unlocks what it writes.
 * HW-VERIFY(ctrl): TI's boot ROM hands the R5 boot loader every CTRL_MMR partition locked, MCU_CTRL_MMR0 partition 2 among them, so the write of MCU_TIMER0_CLKSEL (0x40F08100) = 0 that TI's PDK board library makes at the top of Board_moduleClockInitMcu() with no kick before it (TI's SBL sbl_mmcsd_img_combined in Board_init(BOARD_INIT_MODULE_CLOCK), TI's pm_checkers app in its own Board_init(0x1220), the osal and rm_checkers apps logging the same refusal; none of them kicks MCU partition 2 first: SBL_SocEarlyInit kicks only the MCU PLL MMR, the PM library's handlers lock again what they found locked) is refused, harmlessly as 0 is the register's reset; TI: TRM SPRUJ52E 5.1.2.3 (a locked partition takes no write) and sheet 76 LOCK2_KICK0 reset 0h give the power-on state, chapter 4 (boot) is silent on the lock state at the ROM's hand-off; check: EVM booted from SD with TI's SBL (no U-Boot): JTAG on the MCU R5F at the SBL's main(): read 0x40F09008 (bit 0 = 0 if the model is right), then after the SBL's Board_init(BOARD_INIT_MODULE_CLOCK) read 0x40F01010 (bit 2 set: KICK_ERR in sheet 76, the TRM's LOCK_ERR) and 0x40F01024 (0x40F08100)
 */
static void j784s4_ctrlmmr_lock_props(TIJ784S4State *s, DeviceState *dev,
                                      uint32_t spl_unlocked, hwaddr base,
                                      bool ipc)
{
    qdev_prop_set_bit(dev, "lock-enforce",
                      s->ctrlmmr_lock != ON_OFF_AUTO_OFF);
    qdev_prop_set_uint32(dev, "reset-unlocked",
                         s->ctrlmmr_lock == ON_OFF_AUTO_AUTO &&
                         s->spl_standin ? spl_unlocked : 0);
    qdev_prop_set_bit(dev, "err-regs", true);
    qdev_prop_set_uint32(dev, "fault-base", base);
    qdev_prop_set_bit(dev, "ipc", ipc);
    ti_k3_ctrlmmr_set_fault_ids(TI_K3_CTRLMMR(dev), ti_j784s4_access_ids);
}

static void ti_j784s4_a72_lpsc_bh(void *opaque);

static bool ti_j784s4_realize_ctrlmmr(TIJ784S4State *s, Error **errp)
{
    DeviceState *dev = DEVICE(&s->wkup_ctrlmmr);
    MemoryRegion *sysmem = get_system_memory();
    QList *offsets = qlist_new();
    QList *values = qlist_new();
    uint32_t post_opt;

    if (!j784s4_efuse_parse(s, errp)) {
        return false;
    }
    j784s4_soc_uid_default(s);
    post_opt = j784s4_efuse_get(s, J784S4_CMMR_WKUP, J784S4_WKUP_POST_OPT);
    qdev_prop_set_bit(dev, "am64-regs", false);
    qlist_append_int(offsets, J784S4_CTRLMMR_JTAGID);
    qlist_append_int(values, J784S4_JTAGID_SR1_0);
    qlist_append_int(offsets, J784S4_WKUP_JTAG_USER_ID);
    qlist_append_int(values, j784s4_efuse_get(s, J784S4_CMMR_WKUP,
                                              J784S4_WKUP_JTAG_USER_ID));
    qlist_append_int(offsets, J784S4_WKUP_POST_STAT);
    qlist_append_int(values, j784s4_post_stat(s->mcu_bootmode, post_opt));
    qlist_append_int(offsets, J784S4_WKUP_POST_SEL_STAT);
    qlist_append_int(values, j784s4_efuse_get(s, J784S4_CMMR_WKUP,
                                              J784S4_WKUP_POST_SEL_STAT));
    qlist_append_int(offsets, J784S4_WKUP_POST_OPT);
    qlist_append_int(values, post_opt);
    qlist_append_int(offsets, J784S4_CTRLMMR_BOOTCFG);
    qlist_append_int(values, (s->mcu_bootmode & 0x3ff) |
                             (s->main_bootmode & 0xff) << 16);
    qdev_prop_set_array(dev, "reg-offsets", offsets);
    qdev_prop_set_array(dev, "reg-values", values);
    {
        /*
         * Reset control and status, sheet 76 (resets, R/W fields):
         * RESET_SRC_STAT (W1C), MAIN_POR_TO_CTRL (efuse "X": 0 chosen,
         * immediate), POR_RST_CTRL, MAIN_WARM_RST_CTRL; RST_STAT (l.53668-
         * 53672, read-only, "X": MCU_RST_DONE 16 and MAIN_RST_DONE 0 set,
         * both domains out of reset; bit 0 clears while a MAIN reset is
         * under way); DEVSTAT (R/W, reset the pins); then partition 6's
         * POR and POK registers (j784s4_wkup_pok_regs, none W1C).
         */
        const uint32_t o[] = { J784S4_WKUP_RESET_SRC_STAT,
            J784S4_WKUP_MAIN_POR_TO_CTRL, J784S4_WKUP_POR_RST_CTRL,
            J784S4_WKUP_MAIN_WARM_RST, J784S4_WKUP_RST_STAT,
            J784S4_CTRLMMR_DEVSTAT, J784S4_WKUP_MCU_WARM_RST };
        /* HW-VERIFY(ctrl): RST_STAT reads 0x00010001 while the device runs (MCU_RST_DONE bit 16, MAIN_RST_DONE bit 0); bit 0 reads 0 only during a MAIN reset, which is over at once in the model; TI: workbook sheet 76 l.53668-53672 gives the fields with reset X and TRM SPRUJ52E 5.3.4 says the DONE bits rise when the domains leave reset; no duration is given; check: U-Boot: md.l 0x43018178 1 reads 0x00010001 if the model is right; for the duration, JTAG on the MCU R5 with WKUP partition 6 unlocked: write 0x43018174 = 0x00060000 (SW_MAIN_WARMRST, resets the A72 side) and poll 0x43018178 bit 0 to time how long it stays 0 */
        const uint32_t r[] = { 0, 0, 0xf0000, 0xf0000, 0x10001,
            (s->mcu_bootmode & 0x3ff) | (s->main_bootmode & 0xff) << 16,
            0xf0000 };
        const uint32_t m[] = { 0x01190b0b, 0x7, 0x010f1001,
                               0x000f0001, 0, J784S4_WKUP_DEVSTAT_MASK,
                               0x000f0000 };
        const uint32_t c[] = { 0x01190b0b, 0, 0, 0, 0, 0, 0 };
        QList *lo = qlist_new(), *lr = qlist_new(), *lm = qlist_new();
        QList *lc = qlist_new(), *la = qlist_new();

        for (size_t i = 0; i < ARRAY_SIZE(o); i++) {
            qlist_append_int(lo, o[i]);
            qlist_append_int(lr, r[i]);
            qlist_append_int(lm, m[i]);
            qlist_append_int(lc, c[i]);
            qlist_append_int(la, 0);
        }
        j784s4_clk_regs_add(lo, lr, lm, la, j784s4_wkup_pok_regs,
                            ARRAY_SIZE(j784s4_wkup_pok_regs));
        for (size_t i = 0; i < ARRAY_SIZE(j784s4_wkup_pok_regs); i++) {
            qlist_append_int(lc, 0);
        }
        j784s4_clk_regs_add(lo, lr, lm, la, j784s4_wkup_clkctl_regs,
                            ARRAY_SIZE(j784s4_wkup_clkctl_regs));
        for (size_t i = 0; i < ARRAY_SIZE(j784s4_wkup_clkctl_regs); i++) {
            qlist_append_int(lc, 0);
        }
        j784s4_ctrlmmr_regs_add(s, dev, J784S4_CMMR_WKUP, lo, lr, lm, la,
                                lc);
        j784s4_ctrlmmr_lock_props(s, dev, J784S4_WKUP_SPL_UNLOCKED,
                                  J784S4_WKUP_CTRL_MMR0, false);
        qdev_prop_set_array(dev, "rw-offsets", lo);
        qdev_prop_set_array(dev, "rw-resets", lr);
        qdev_prop_set_array(dev, "rw-masks", lm);
        qdev_prop_set_array(dev, "rw-allowed", la);
    }
    if (!sysbus_realize(SYS_BUS_DEVICE(dev), errp)) {
        return false;
    }
    ti_k3_ctrlmmr_set_rw_notify(TI_K3_CTRLMMR(dev), j784s4_wkup_ctrlmmr_write,
                                s);
    j784s4_ctrlmmr_mark_modelled(dev, J784S4_CMMR_WKUP);
    ti_dmsc_set_sys_reset(&s->dmsc, ti_j784s4_sys_reset, s);
    ti_j784s4_lpm_realize(s);
    s->main_rst_bh = qemu_bh_new(j784s4_main_reset_bh, s);
    qemu_add_vm_change_state_handler(j784s4_main_rst_vm_state, s);
    s->main_por_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                     j784s4_main_por_timeout, s);
    s->a72_lpsc_bh = qemu_bh_new(ti_j784s4_a72_lpsc_bh, s);
    ti_j784s4_pok_realize(s);
    memory_region_add_subregion(sysmem, J784S4_WKUP_CTRL_MMR0,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(dev),
                                                       0));

    /*
     * The security manager's SYS_STATUS (0x44234100): device type GP (3),
     * the device TI's GP boot files are for (tiboot3-j784s4-gp-evm.bin);
     * with the board's device-type=hs-fs 0xa0a (HS, sub type 0xa FS), with
     * hs-se 0x00a (HS, sub type 0: the real HS-SE sub type is not in TI's
     * documents we hold, see J784S4_SEC_MGR_DEV_TYPE_HS_FS; U-Boot reads
     * anything but 0xa as HS-SE).
     * TI's U-Boot 11.02.18 reads it in get_device_type()
     * (arch/arm/mach-k3/common.c; address and field from
     * arch/arm/mach-k3/include/mach/hardware.h) and on anything but GP
     * asks the DMSC to authenticate every image it loads (AUTH_BOOT).
     * Measured: unmodelled (0, "BAD"), the A72 SPL sent TISCI 0xc120 for
     * u-boot.img and stopped at "Authentication failed!". The rest of the
     * 0x20000 window reads 0 and is logged, as the other CTRL_MMRs.
     */
    dev = qdev_new(TYPE_TI_K3_CTRLMMR);
    qdev_prop_set_bit(dev, "am64-regs", false);
    offsets = qlist_new();
    values = qlist_new();
    qlist_append_int(offsets, J784S4_SEC_MGR_SYS_STATUS);
    qlist_append_int(values,
                     s->device_type == TI_DMSC_DEV_TYPE_HS_FS
                     ? J784S4_SEC_MGR_DEV_TYPE_HS_FS
                     : s->device_type == TI_DMSC_DEV_TYPE_HS_SE
                     ? J784S4_SEC_MGR_DEV_TYPE_HS_SE
                     : J784S4_SEC_MGR_DEV_TYPE_GP);
    qdev_prop_set_array(dev, "reg-offsets", offsets);
    qdev_prop_set_array(dev, "reg-values", values);
    object_property_add_child(OBJECT(s), "sec-mgr", OBJECT(dev));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), errp)) {
        return false;
    }
    memory_region_add_subregion(sysmem, J784S4_SEC_MGR,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(dev),
                                                       0));

    /*
     * MCU CTRL_MMR0: MAC_ID0/1 (and MAC_ID_COUNT, a stub row) from the
     * fuses (j784s4_efuse_seed(): the MCU CPSW's -nic MAC), write-once
     * (rw-once, set in j784s4_ctrlmmr_regs_add()); MAC_ID1 bits 15:0.
     */
    {
        QList *rw_offsets = qlist_new();
        QList *rw_resets = qlist_new();
        QList *rw_masks = qlist_new();
        QList *rw_allowed = qlist_new();

        offsets = qlist_new();
        values = qlist_new();
        qlist_append_int(rw_offsets, J784S4_MCU_MAC_ID0);
        qlist_append_int(rw_resets, 0);
        qlist_append_int(rw_masks, 0xffffffff);
        qlist_append_int(rw_allowed, 0);
        qlist_append_int(rw_offsets, J784S4_MCU_MAC_ID1);
        qlist_append_int(rw_resets, 0);
        qlist_append_int(rw_masks, 0xffff);
        qlist_append_int(rw_allowed, 0);
        qlist_append_int(rw_offsets, J784S4_MCU_ENET_CTRL);
        qlist_append_int(rw_resets, 0x1);
        qlist_append_int(rw_masks, 0x13);
        qlist_append_int(rw_allowed,
                         j784s4_enet_allowed(&s->cpsw_phy[TI_J784S4_CPSW_MCU][0]));
        for (int i = 0; i < J784S4_MCU_TIMER_CLKSEL_NUM; i++) {
            qlist_append_int(rw_offsets, J784S4_TIMER_CLKSEL + 4 * i);
            qlist_append_int(rw_resets, 0);
            qlist_append_int(rw_masks, 0x7);
            qlist_append_int(rw_allowed, 0);
        }
        for (int i = 0; i < J784S4_MCU_RTI_CLKSEL_NUM; i++) {
            qlist_append_int(rw_offsets, J784S4_MCU_RTI_CLKSEL + 4 * i);
            qlist_append_int(rw_resets, 0);
            qlist_append_int(rw_masks, 0x7 | J784S4_CLKSEL_WRTLOCK);
            qlist_append_int(rw_allowed, 0);
        }
        dev = qdev_new(TYPE_TI_K3_CTRLMMR);
        object_property_add_child(OBJECT(s), "mcu-ctrlmmr", OBJECT(dev));
        qdev_prop_set_bit(dev, "am64-regs", false);
        qdev_prop_set_array(dev, "reg-offsets", offsets);
        qdev_prop_set_array(dev, "reg-values", values);
        j784s4_clk_regs_add(rw_offsets, rw_resets, rw_masks, rw_allowed,
                            j784s4_mcu_clk_regs, ARRAY_SIZE(j784s4_mcu_clk_regs));
        j784s4_clk_regs_add(rw_offsets, rw_resets, rw_masks, rw_allowed,
                            j784s4_mcu_clkctl_regs,
                            ARRAY_SIZE(j784s4_mcu_clkctl_regs));
        j784s4_clk_regs_add(rw_offsets, rw_resets, rw_masks, rw_allowed,
                            j784s4_mcu_ctrl_sel_regs,
                            ARRAY_SIZE(j784s4_mcu_ctrl_sel_regs));
        j784s4_ctrlmmr_regs_add(s, dev, J784S4_CMMR_MCU, rw_offsets,
                                rw_resets, rw_masks, rw_allowed, NULL);
        j784s4_ctrlmmr_lock_props(s, dev, J784S4_MCU_SPL_UNLOCKED,
                                  J784S4_MCU_CTRL_MMR0, true);
        qdev_prop_set_array(dev, "rw-offsets", rw_offsets);
        qdev_prop_set_array(dev, "rw-resets", rw_resets);
        qdev_prop_set_array(dev, "rw-masks", rw_masks);
        qdev_prop_set_array(dev, "rw-allowed", rw_allowed);
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), errp)) {
            return false;
        }
        sysbus_mmio_map(SYS_BUS_DEVICE(dev), 0, J784S4_MCU_CTRL_MMR0);
        ti_k3_ctrlmmr_set_rw_notify(TI_K3_CTRLMMR(dev), j784s4_mcu_clksel,
                                    s);
        j784s4_ctrlmmr_mark_modelled(dev, J784S4_CMMR_MCU);
        s->mcu_ctrlmmr = dev;
    }

    /* CTRL_MMR0: the main CPSW2G's and CPSW9G's port mode registers. */
    {
        QList *rw_offsets = qlist_new();
        QList *rw_resets = qlist_new();
        QList *rw_masks = qlist_new();
        QList *rw_allowed = qlist_new();

        qlist_append_int(rw_offsets, J784S4_CPSW2_ENET1_CTRL);
        qlist_append_int(rw_resets, 0x2);
        qlist_append_int(rw_masks, 0x13);
        qlist_append_int(rw_allowed,
            j784s4_enet_allowed(&s->cpsw_phy[TI_J784S4_CPSW_MAIN1][0]));
        for (int i = 0; i < J784S4_ENET_CTRL_NUM; i++) {
            qlist_append_int(rw_offsets, J784S4_ENET1_CTRL + 4 * i);
            qlist_append_int(rw_resets, 0x2);
            qlist_append_int(rw_masks, 0x17);
            qlist_append_int(rw_allowed,
                j784s4_enet_allowed(&s->cpsw_phy[TI_J784S4_CPSW_9G][i]));
        }
        for (int i = 0; i < 16; i++) {
            qlist_append_int(rw_offsets, i < 12 ?
                             J784S4_SERDES_LN_CTRL + 4 * i :
                             J784S4_SERDES4_LN_CTRL + 4 * (i - 12));
            qlist_append_int(rw_resets, 0);
            qlist_append_int(rw_masks, 0x3);
            qlist_append_int(rw_allowed, 0);
        }
        for (int i = 0; i < J784S4_TIMER_CLKSEL_NUM; i++) {
            qlist_append_int(rw_offsets, J784S4_TIMER_CLKSEL + 4 * i);
            qlist_append_int(rw_resets, 0);
            /* TIMER16-19: AFS_SRC_SEL 19:16 and AFS_SRC_EN 23 too */
            qlist_append_int(rw_masks, i < 16 ? 0xf : 0x8f000f);
            qlist_append_int(rw_allowed, 0);
        }
        for (int i = 0; i < ARRAY_SIZE(j784s4_wwd_of_rti); i++) {
            bool mcu;

            qlist_append_int(rw_offsets, j784s4_clksel_reg(
                J784S4_TIMER_CLKSEL_NUM + J784S4_MCU_TIMER_CLKSEL_NUM + i,
                &mcu));
            qlist_append_int(rw_resets, 0);
            qlist_append_int(rw_masks, 0x7 | J784S4_CLKSEL_WRTLOCK);
            qlist_append_int(rw_allowed, 0);
        }
        dev = qdev_new(TYPE_TI_K3_CTRLMMR);
        object_property_add_child(OBJECT(s), "main-ctrlmmr", OBJECT(dev));
        qdev_prop_set_bit(dev, "am64-regs", false);
        {
            /* MAIN BOOTCFG read-only; DEVSTAT R/W below (sheet l.12-17) */
            QList *ds_offsets = qlist_new();
            QList *ds_values = qlist_new();

            qlist_append_int(ds_offsets, J784S4_CTRLMMR_BOOTCFG);
            qlist_append_int(ds_values, s->main_bootmode & 0xff);
            qdev_prop_set_array(dev, "reg-offsets", ds_offsets);
            qdev_prop_set_array(dev, "reg-values", ds_values);
            qlist_append_int(rw_offsets, J784S4_CTRLMMR_DEVSTAT);
            qlist_append_int(rw_resets, s->main_bootmode & 0xff);
            qlist_append_int(rw_masks, J784S4_MAIN_DEVSTAT_MASK);
            qlist_append_int(rw_allowed, 0);
        }
        j784s4_clk_regs_add(rw_offsets, rw_resets, rw_masks, rw_allowed,
                            j784s4_main_clk_regs, ARRAY_SIZE(j784s4_main_clk_regs));
        j784s4_clk_regs_add(rw_offsets, rw_resets, rw_masks, rw_allowed,
                            j784s4_main_clkctl_regs,
                            ARRAY_SIZE(j784s4_main_clkctl_regs));
        j784s4_clk_regs_add(rw_offsets, rw_resets, rw_masks, rw_allowed,
                            j784s4_main_ctrl_sel_regs,
                            ARRAY_SIZE(j784s4_main_ctrl_sel_regs));
        j784s4_ctrlmmr_regs_add(s, dev, J784S4_CMMR_MAIN, rw_offsets,
                                rw_resets, rw_masks, rw_allowed, NULL);
        j784s4_ctrlmmr_lock_props(s, dev, J784S4_MAIN_SPL_UNLOCKED,
                                  J784S4_CTRL_MMR0, true);
        qdev_prop_set_array(dev, "rw-offsets", rw_offsets);
        qdev_prop_set_array(dev, "rw-resets", rw_resets);
        qdev_prop_set_array(dev, "rw-masks", rw_masks);
        qdev_prop_set_array(dev, "rw-allowed", rw_allowed);
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), errp)) {
            return false;
        }
        sysbus_mmio_map(SYS_BUS_DEVICE(dev), 0, J784S4_CTRL_MMR0);
        ti_k3_ctrlmmr_set_rw_notify(TI_K3_CTRLMMR(dev), j784s4_main_clksel,
                                    s);
        j784s4_ctrlmmr_mark_modelled(dev, J784S4_CMMR_MAIN);
        s->main_ctrlmmr = dev;
        /* The MCU CTRL_MMR0 is made above: both exist now. */
        ti_dmsc_set_clksel_reflect(&s->dmsc, j784s4_clksel_reflect, s);
        ti_dmsc_set_clk_regs(&s->dmsc, j784s4_clk_reg_read,
                             j784s4_clk_reg_write, s);
        ti_dmsc_set_pm_bcfg_hook(&s->dmsc, j784s4_pll_pm_bcfg, s);
    }

    return true;
}

/*
 * The I2C controllers ("ti,j721e-i2c", "ti,omap4-i2c" in TI's dtb): the
 * ti-k3-i2c model of TRM SPRUJ52E 12.1.3 and workbook sheet 131 (its
 * defaults are the J784S4's: REVNB 0x5040080C, 32-byte FIFOs). Addresses
 * from the TRM memory map (Table 2-1, 256 B each: I2C0-6_CFG,
 * MCU_I2C0-1_CFG, WKUP_I2C0_CFG). Interrupts, appendix
 * J784S4_Appendix_Public_20250628 sheet 1 (001-interrupts-inputs.csv):
 * the GIC500 SPI_IN 232-238, 884, 885, 928 (l.1230-1236, 1734, 1735,
 * 1748; GIC SPI 200-206, 852, 853, 896 as in TI's dtb); the MAIN R5FSS0-2
 * cores' INTR_IN 150, 151, 256-260, 462, 463, 486 (R5FSS0_CORE0
 * l.4611-4933, the same numbers on all six cores); the MCU R5FSS0 cores'
 * INTR_IN 23 (MCU_I2C0, l.7343), 18 (MCU_I2C1, l.7339), 96 (WKUP_I2C0,
 * l.7401); MAIN2MCU_LVL_INTRTR0 IN_56-62 in ti_j784s4_router_inputs().
 * The CLEC's SOC_EVENTS_IN 232-238, 884, 885, 928 are the GIC lines
 * (ti_j784s4_clec_links()). WKUP_I2C0 has its CLKSTOP_WAKEUP output
 * (property "clkstop-wakeup", GPIO out "clkstop-wakeup"; TRM 5.5.19.1,
 * appendix: WKUP_TIFS0/HSM0 NVIC input 181), left unconnected: TIFS is
 * firmware, not a modelled core, and no clock stop request of WKUP_I2C0's
 * LPSC (WKUP_PSC0 LPSC 3) is wired. MCU_I2C0-1's is "not supported" (5.5.19.2),
 * the MAIN I2Cs have none. The board's targets
 * are attached by the machines (ti_k3_i2c_bus()); an address without one NACKs.
 */
static const struct {
    const char *name;
    hwaddr base;
    int spi;
    int main_r5;    /* VIM input on the MAIN R5FSS0-2 cores */
    int mcu_r5;     /* VIM input on the MCU R5FSS0 cores, -1: none */
} j784s4_i2c[TI_J784S4_I2C_NUM] = {
    { "main_i2c0", 0x02000000, 200, 150, -1 },
    { "main_i2c1", 0x02010000, 201, 151, -1 },
    { "main_i2c2", 0x02020000, 202, 256, -1 },
    { "main_i2c3", 0x02030000, 203, 257, -1 },
    { "main_i2c4", 0x02040000, 204, 258, -1 },
    { "main_i2c5", 0x02050000, 205, 259, -1 },
    { "main_i2c6", 0x02060000, 206, 260, -1 },
    { "mcu_i2c0",  0x40b00000, 852, 462, 23 },
    { "mcu_i2c1",  0x40b10000, 853, 463, 18 },
    { "wkup_i2c0", 0x42120000, 896, 486, 96 },
};

static bool ti_j784s4_realize_i2c(TIJ784S4State *s, Error **errp)
{
    MemoryRegion *sysmem = get_system_memory();

    for (int i = 0; i < TI_J784S4_I2C_NUM; i++) {
        DeviceState *d = qdev_new(TYPE_TI_K3_I2C);
        SysBusDevice *sbd = SYS_BUS_DEVICE(d);
        g_autofree char *name = g_strdup_printf("%s-irq-split",
                                                j784s4_i2c[i].name);
        DeviceState *split;
        int vim[TI_J784S4_R5F_NUM];
        int n = 1, k = 0;

        /*
         * HS mode only on I2C0, MCU_I2C0 and WKUP_I2C0, the instances with
         * I2C open-drain buffers (TRM SPRUJ52E 5.5.19.2, 5.5.19.3, 5.5.19.5)
         */
        qdev_prop_set_bit(d, "hs-capable",
                          i == 0 || i == 7 || i == 9);
        qdev_prop_set_bit(d, "clkstop-wakeup", i == 9);    /* WKUP_I2C0 */
        object_property_add_child(OBJECT(s), j784s4_i2c[i].name, OBJECT(d));
        if (!sysbus_realize_and_unref(sbd, errp)) {
            return false;
        }
        memory_region_add_subregion(sysmem, j784s4_i2c[i].base,
                                    sysbus_mmio_get_region(sbd, 0));
        for (int c = 0; c < s->r5f_num; c++) {
            /* Cores 0 and 1 are the MCU R5FSS0's (j784s4_r5_info[]). */
            vim[c] = c < 2 ? j784s4_i2c[i].mcu_r5 : j784s4_i2c[i].main_r5;
            n += vim[c] >= 0;
        }
        split = qdev_new(TYPE_SPLIT_IRQ);
        object_property_add_child(OBJECT(s), name, OBJECT(split));
        qdev_prop_set_uint16(split, "num-lines", n);
        if (!qdev_realize_and_unref(split, NULL, errp)) {
            return false;
        }
        sysbus_connect_irq(sbd, 0, qdev_get_gpio_in(split, 0));
        qdev_connect_gpio_out(split, k++,
                              qdev_get_gpio_in(DEVICE(&s->gic),
                                               j784s4_i2c[i].spi));
        for (int c = 0; c < s->r5f_num; c++) {
            if (vim[c] >= 0) {
                qdev_connect_gpio_out(split, k++,
                                      qdev_get_gpio_in(DEVICE(&s->r5[c].vim),
                                                       vim[c]));
            }
        }
        s->i2c[i] = d;
    }
    return true;
}

/*
 * The McSPI controllers ("ti,am654-mcspi", "ti,omap4-mcspi"): the
 * ti-mcspi model (docs/j784s4/blocks/mcspi/model.md). Addresses (reg size
 * 0x400) and
 * GIC SPIs from TI's SDK 11.02 dtb (k3-j784s4-evm.dtb), where all eleven
 * are disabled. Each controller's SSI bus has the dtb alias as its name,
 * so SPI targets attach with -device <type>,bus=main_spi0,cs=N.
 *
 * R5 VIM inputs: the appendix's interrupt outputs sheet (j784s4-appendix
 * 20250628, 002-interrupts-outputs.csv): MCSPIn_INTR_SPI_OUT_0 to
 * R5FSS0/1/2_CORE0/1_INTR_IN_152, 153, 268-273 (n = 0-7), MCU_MCSPIn's
 * to MCU_R5FSS0_CORE0/1_INTR_IN_20 + n and R5FSS0/1/2_CORE0/1_INTR_IN_464
 * + n; MAIN2MCU_LVL_INTRTR0 IN_48 + n: ti_j784s4_router_inputs(). The
 * CLEC inputs are the GIC lines (ti_j784s4_clec_links()).
 *
 * TRM SPRUJ52E 5.5.25: MCSPI3 is the initiator of MCU_MCSPI1 as target
 * while MCU_SPI1_CTRL.SPI1_LINKDIS is 0 (the default; 1 puts both on
 * their pins: j784s4_mcspi3_link_on()), and MCU_MCSPI2 of MCSPI4, which
 * has no initiator mode (target-only). The MSTR_LB_CLKSEL clock muxes
 * are stored only: no bit timing is modelled.
 */
static const struct {
    const char *name;
    hwaddr base;
    int spi;
    int main_vim;       /* MAIN R5FSS0-2 cores */
    int mcu_vim;        /* MCU R5FSS0 cores */
} j784s4_mcspi[TI_J784S4_MCSPI_NUM] = {
    { "main_spi0", 0x02100000, 184, 152, -1 },
    { "main_spi1", 0x02110000, 185, 153, -1 },
    { "main_spi2", 0x02120000, 186, 268, -1 },
    { "main_spi3", 0x02130000, 187, 269, -1 },
    { "main_spi4", 0x02140000, 188, 270, -1 },
    { "main_spi5", 0x02150000, 189, 271, -1 },
    { "main_spi6", 0x02160000, 190, 272, -1 },
    { "main_spi7", 0x02170000, 191, 273, -1 },
    { "mcu_spi0",  0x40300000, 848, 464, 20 },
    { "mcu_spi1",  0x40310000, 849, 465, 21 },
    { "mcu_spi2",  0x40320000, 850, 466, 22 },
};

#define J784S4_MCSPI3       3
#define J784S4_MCSPI4       4
#define J784S4_MCU_MCSPI1   9
#define J784S4_MCU_MCSPI2   10

/*
 * The MCSPI3 -> MCU_MCSPI1 link is on while MCU_SPI1_CTRL.SPI1_LINKDIS is
 * 0 (TRM 5.5.25.3); j784s4_mcu_clksel() tells the McSPI of a change.
 */
static bool j784s4_mcspi3_link_on(void *opaque)
{
    TIJ784S4State *s = opaque;
    uint32_t v = 0;

    if (s->mcu_ctrlmmr) {
        ti_k3_ctrlmmr_rw_get(TI_K3_CTRLMMR(s->mcu_ctrlmmr),
                             J784S4_MCU_SPI1_CTRL, &v);
    }
    return !(v & 1);
}

/*
 * MCU_ADC0/1 (tscadc0/1 in TI's dtb) at 0x40200000/0x40210000, GIC SPI
 * 860/861 (TI's Linux 11.02.18 k3-j784s4-j742s2-mcu-wakeup-common.dtsi),
 * and their PDMA, MCU_PDMA3 "MCU_PDMA_ADC": source threads 0x7400-0x7403
 * (ADC0 FIFO0, FIFO1, ADC1 FIFO0, FIFO1; k3-psil-j784s4.c) on the main
 * UDMAP, the dtb's dmas. TRM SPRUJ52E Table 10-213 "MCU_PDMA_ADC Rx
 * Channel Allocation": PDMA channel 0 ADC12_MCU_0_RX_0, event
 * MCU_ADC0_FIFO0_PULSE_0, FIFO 0x40208100; 1 ADC0 FIFO1 (pulse)
 * 0x40208200; 2 MCU_ADC1_FIFO0_LEVEL_0 0x40218100; 3 ADC1 FIFO1 (level)
 * 0x40218200; all XY mode. Channel n is thread 0x7400 + n; the FIFO
 * addresses are the ADCs' fifo_dma windows (hw/adc/ti-k3-adc.c). The PDMA
 * threads read them on the ADCs' DMA requests (appendix: MCU_ADCn_FIFOm_
 * PULSE_OUT_0 to MCU_PDMA3 ADC12_MCU_n_RX_IN_m; the ADC's "dma-req" m to
 * the PDMA's "dma-req" 2n + m) into TR-mode rchans (hw/dma/ti-k3-pdma.c).
 *
 * MCU_ADCn_GEN_LEVEL_OUT_0 (appendix 001-interrupts-inputs.csv) goes to
 * GIC500SS_SPI_IN_892 / 893 (SPI 860 / 861, the dtb's), MCU_R5FSS0 cores'
 * INTR_IN_6 / 7 and the MAIN R5FSS0-2 cores' INTR_IN_444 / 445.
 *
 * The HW event (TRM SPRUJ52E §5.5.1.3): MCU_CTRL_MMR0 MCU_ADCn_CTRL
 * (0x40f040b0 / 0x40f040b4, sheet 76, reset 0h / 1h) TRIG_SEL 4:0 picks
 * the ADC's "trigger" input: 0 / 1 the MCU_ADC_EXT_TRIGGER0 / 1 pins, the
 * SoC's GPIO inputs "mcu-adc-ext-trigger" 0 / 1 (to both ADCs); 4-7 MCU
 * timers 0-3, 8-19 timers 0-11 and 24-29 MCU timers 4-9: those timers'
 * PWM outputs (j784s4_adc_timer_trigger()); 2 / 3 eHRPWM SOCA / SOCB:
 * the OR of the six EPWMs' SOCA / SOCB pulses (TRM 5.5.13.3 "ePWM SOC
 * Outputs", j784s4_epwm_soc()); the reserved values stay low.
 * HW-VERIFY(adc): TRIG_SEL 18h (11000b) selects MCU_TIMER4's PWM output and 14h (10100b) is reserved (tied low); TI: sheet 76 MCU_ADCn_CTRL TRIG_SEL lists 11000b twice (Reserved and MCU Timer4 PWM output, the run 11000b-11101b MCU Timer4-9 following) and omits 10100b between Timer11 (10011b) and the reserved 10101b-10111b; check: on the EVM with MCU_TIMER4 in PWM mode (TCLR CE, PT, TRG 2) and ADC0 with a HW step enabled (CONTROL HW_MAP, STEPCONFIG MODE 2), write 0x18 to 0x40F040B0 (after the MCU partition 1 kick): FIFO0WC (0x40200100) counting up with the timer means 18h is MCU Timer4
 */
#define J784S4_ADC_TRIG_WIRED       0x3f0fffffu
static const struct {
    const char *name;
    hwaddr base;
    int spi;
    unsigned mcu_vim, main_vim;
} j784s4_adc[TI_J784S4_ADC_NUM] = {
    { "mcu-adc0", 0x40200000ULL, 860, 6, 444 },
    { "mcu-adc1", 0x40210000ULL, 861, 7, 445 },
};

/* A timer's PWM output (timer-pwm @i: MAIN 0-19, MCU 20-29) to the ADCs */
static void j784s4_adc_timer_trigger(TIJ784S4State *s, int i, int level)
{
    int line = i < 12 ? 8 + i : i < 20 ? -1 : i < 24 ? i - 16 : i;

    for (int k = 0; line >= 0 && k < TI_J784S4_ADC_NUM; k++) {
        if (s->adc[k]) {
            qemu_set_irq(qdev_get_gpio_in_named(s->adc[k], "trigger", line),
                         level);
        }
    }
}

/*
 * EPWM0-5, ECAP0-2, EQEP0-2 (TRM SPRUJ52E 12.4;
 * docs/j784s4/blocks/epwm-ecap-eqep/model.md).
 * Interrupts, TI appendix J784S4_Appendix_Public_20250628 sheet 1
 * (001-interrupts-inputs): EPWMn_EPWM_ETINT_OUT_0 GIC SPI 310 + n, MAIN
 * R5FSS0-2 cores' VIM 104 + n, MAIN2MCU_PLS_INTRTR0 IN 1 + n;
 * EPWMn_EPWM_TRIPZINT_OUT_0 SPI 316 + n, VIM 110 + n, PLS IN 7 + n;
 * EQEPn_EQEP_INT_OUT_0 SPI 322 + n, VIM 116 + n, PLS IN 13 + n;
 * ECAPn_ECAP_INT_OUT_0 SPI 325 + n, VIM 354 + n, PLS IN 16 + n. The MCU
 * R5FSS0 cores see them only through MAIN2MCU_PLS_INTRTR0.
 * CTRL_MMR0 EPWMn_CTRL (sheet 76, 0x4140 + 4n): TB_CLKEN (bit 0) and
 * EALLOW (bit 4) to the EPWM's inputs (j784s4_main_clksel()); EPWM3_CTRL
 * SYNCIN_SEL (10:8): 0 the EPWM3_SYNCIN pin, 1 EPWM2's SYNCO.
 * Sync chain (TRM 12.4.2.1.1, 12.4.2.3.2.2): EPWM0 -> 1 -> 2 (-> 3) ->
 * 4 -> 5 -> ECAP0 SYNCIN.
 * HW-VERIFY(ecap): ECAP0's SYNCO feeds ECAP1's SYNCIN and ECAP1's feeds ECAP2's; TI: 12.4.1.3 Figure 12-231 shows the chain from EPWM to ECAP, the J784S4 text names EPWM5 SYNCO -> ECAP0 SYNCIN only; check: ECAP1 ECCTL SYNCI_EN = 1, CNTPHS = 0x1000, ECAP0 SWSYNC with SYNCO_SEL = 0: ECAP1 TSCNT near 0x1000
 * SoC pins (GPIO inputs of the SoC, for tests and boards): "epwm-tz"
 * 0-5 (TZn, active low, to all six EPWMs), "epwm-synci" 0 EPWM0_SYNCI,
 * 1 EPWM3_SYNCI; "ecap-in" 0-2 ECAPn_IN_APWM_OUT as input. Outputs: the
 * devices' own "out"/"out-en"/"apwm" GPIOs (/machine/soc/epwmN,
 * /machine/soc/ecapN) and the SoC's "epwm-synco" 0 EPWM0SYNCO, 1
 * EPWM3SYNCO (TRM 12.4.2.1.1 "brought out to pins for EPWM0 and EPWM3",
 * 12.4.2.2 Table 12-322): the sync pulse EPWM0 / EPWM3 gives EPWM1 /
 * EPWM4, also on the pin.
 * HW-VERIFY(epwm): the EPWM0SYNCO / EPWM3SYNCO pins carry the module's SYNCO as one pulse per sync event, the pulse width not modelled; TI: 12.4.2.1.1 and Table 12-322 name the pins, silent on width and polarity; check: EPWM0 up mode TBPRD = 999, SYNCOSEL = 1 (TBCNT = 0), scope EPWM0SYNCO: one high pulse every 1000 TBCLK
 * Module reset (TRM 5.3.2: MAIN_PSC_0 psc_mod_mnlp_per_motor_rst drives
 * MAIN_ECAP_0-2, MAIN_EPWM_0-5 and MAIN_EQEP_0-2 mod_g_rst_n; 5.2.2
 * Table 5-11 LPSC_PER_motor 6): ti_j784s4_connect_motor_lpsc() below.
 */
#define J784S4_EPWM_CTRL    0x4140

static void j784s4_epwm_tz(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;

    for (int i = 0; i < TI_J784S4_EPWM_NUM; i++) {
        qemu_set_irq(qdev_get_gpio_in_named(s->epwm[i], TI_K3_EPWM_TZ, n),
                     level);
    }
}

static uint32_t j784s4_epwm3_syncin_sel(TIJ784S4State *s)
{
    uint32_t v = 0;

    ti_k3_ctrlmmr_rw_get(TI_K3_CTRLMMR(s->main_ctrlmmr),
                         J784S4_EPWM_CTRL + 3 * 4, &v);
    return extract32(v, 8, 3);
}

static void j784s4_epwm_synci_pin(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;

    if (n == 1 && j784s4_epwm3_syncin_sel(s) != 0) {
        return;
    }
    qemu_set_irq(qdev_get_gpio_in_named(s->epwm[n ? 3 : 0],
                                        TI_K3_EPWM_SYNCI, 0), level);
}

static void j784s4_epwm2_synco(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;

    if (j784s4_epwm3_syncin_sel(s) == 1) {
        qemu_set_irq(qdev_get_gpio_in_named(s->epwm[3], TI_K3_EPWM_SYNCI, 0),
                     level);
    }
}

static void j784s4_ecap_in(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;

    qemu_set_irq(qdev_get_gpio_in_named(s->ecap[n], TI_K3_ECAP_IN, 0), level);
}

/* CTRL_MMR0 EPWMn_CTRL written: TB_CLKEN and EALLOW to EPWMn */
static void j784s4_epwm_ctrl_written(TIJ784S4State *s, hwaddr offset,
                                     uint32_t value)
{
    int n;

    if (offset < J784S4_EPWM_CTRL ||
        offset >= J784S4_EPWM_CTRL + 4 * TI_J784S4_EPWM_NUM ||
        (offset & 3) || !s->epwm[0]) {
        return;
    }
    n = (offset - J784S4_EPWM_CTRL) / 4;
    qemu_set_irq(qdev_get_gpio_in_named(s->epwm[n], TI_K3_EPWM_TBCLKEN, 0),
                 value & 1);
    qemu_set_irq(qdev_get_gpio_in_named(s->epwm[n], TI_K3_EPWM_EALLOW, 0),
                 (value >> 4) & 1);
}

/* EPWM0 / EPWM3 SYNCO: to EPWM1 / EPWM4 SYNCI and to the SoC pin */
typedef struct J784S4EpwmSynco {
    qemu_irq next;
    qemu_irq *pin;
} J784S4EpwmSynco;

static void j784s4_epwm_synco_pin(void *opaque, int n, int level)
{
    J784S4EpwmSynco *x = opaque;

    qemu_set_irq(x->next, level);
    qemu_set_irq(*x->pin, level);
}

/* GIC SPI_IN @spi, the MAIN R5 VIMs and the MAIN2MCU_PLS input of a line */
static bool j784s4_ics_irq(TIJ784S4State *s, DeviceState *d, int line,
                           const char *name, int spi, int vim, int pls,
                           Error **errp)
{
    qemu_irq sink[2 + TI_J784S4_R5F_NUM];
    int n = 0;

    /* the appendix's SPI_IN_n is INTID n: GIC input n - 32 */
    sink[n++] = qdev_get_gpio_in(DEVICE(&s->gic), spi - 32);
    sink[n++] = qdev_get_gpio_in(DEVICE(&s->intr[TI_J784S4_INTR_MAIN2MCU_PLS]),
                                 pls);
    for (int c = 2; c < MIN(s->r5f_num, TI_J784S4_R5F_NUM); c++) {
        sink[n++] = qdev_get_gpio_in(DEVICE(&s->r5[c].vim), vim);
    }
    return j784s4_fanout(s, name, d, SYSBUS_DEVICE_GPIO_IRQ, line, sink, n,
                         errp);
}

/*
 * EPWMn "soc" @n (0 SOCA, 1 SOCB) to the ADCs' "trigger" 2 / 3: all six
 * EPWMs' SOCA (SOCB) events are ORed (TRM 5.5.13.3); a pulse of any one
 * is a pulse of the OR. CTRL_MMR0 SOCA_SEL / SOCB_SEL (sheet 76, 0x4160 /
 * 0x4164: 0 the OR, 1-3 none) mux the OR with an ICSS host interrupt for
 * the SOC event pin (the register text); the ADCs take the OR itself.
 * HW-VERIFY(adc): MCU_ADCn_CTRL TRIG_SEL 2 / 3 see the OR of the EPWM SOCA / SOCB events whatever CTRL_MMR0 SOCA_SEL / SOCB_SEL hold; TI: sheet 76 SOCA_SEL: the OR is muxed with an ICSSx host interrupt so that an ICSSx or the ePWMs can drive the SOCA event pin, TRIG_SEL names the eHRPWM SOCA event, silent on whether the ADC is behind that mux; check: ADC0 HW step (CONTROL HW_MAP, STEPCONFIG MODE 2), 0x40F040B0 = 2, EPWM0 SOCAPRD 1, SOCAEN 1, write CTRL_MMR0 0x00104160 = 1, then EPWM0 ETFRC (0x0300003a) = 4: FIFO0WC (0x402000E4) counting means the ADC sees the OR
 */
static void j784s4_epwm_soc(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;

    for (int k = 0; k < TI_J784S4_ADC_NUM; k++) {
        if (s->adc[k]) {
            qemu_set_irq(qdev_get_gpio_in_named(s->adc[k], "trigger", 2 + n),
                         level);
        }
    }
}

static bool ti_j784s4_realize_epwm_ecap(TIJ784S4State *s, Error **errp)
{
    MemoryRegion *sysmem = get_system_memory();
    qemu_irq *soc = qemu_allocate_irqs(j784s4_epwm_soc, s, 2);
    qemu_irq *synco_pin;
    char name[48];

    for (int i = 0; i < TI_J784S4_EPWM_NUM; i++) {
        DeviceState *d = qdev_new(TYPE_TI_K3_EPWM);

        snprintf(name, sizeof(name), "epwm%d", i);
        object_property_add_child(OBJECT(s), name, OBJECT(d));
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
            return false;
        }
        memory_region_add_subregion(sysmem, 0x03000000ULL + 0x10000 * i,
                            sysbus_mmio_get_region(SYS_BUS_DEVICE(d), 0));
        s->epwm[i] = d;
        qdev_connect_gpio_out_named(d, TI_K3_EPWM_SOC, 0, soc[0]);
        qdev_connect_gpio_out_named(d, TI_K3_EPWM_SOC, 1, soc[1]);
        snprintf(name, sizeof(name), "epwm%d-etint-split", i);
        if (!j784s4_ics_irq(s, d, 0, name, 310 + i, 104 + i, 1 + i, errp)) {
            return false;
        }
        snprintf(name, sizeof(name), "epwm%d-tripzint-split", i);
        if (!j784s4_ics_irq(s, d, 1, name, 316 + i, 110 + i, 7 + i, errp)) {
            return false;
        }
    }
    for (int i = 0; i < TI_J784S4_ECAP_NUM; i++) {
        DeviceState *c = qdev_new(TYPE_TI_K3_ECAP);
        DeviceState *q = qdev_new(TYPE_TI_K3_EQEP);

        snprintf(name, sizeof(name), "ecap%d", i);
        object_property_add_child(OBJECT(s), name, OBJECT(c));
        snprintf(name, sizeof(name), "eqep%d", i);
        object_property_add_child(OBJECT(s), name, OBJECT(q));
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(c), errp) ||
            !sysbus_realize_and_unref(SYS_BUS_DEVICE(q), errp)) {
            return false;
        }
        memory_region_add_subregion(sysmem, 0x03100000ULL + 0x10000 * i,
                            sysbus_mmio_get_region(SYS_BUS_DEVICE(c), 0));
        memory_region_add_subregion(sysmem, 0x03200000ULL + 0x10000 * i,
                            sysbus_mmio_get_region(SYS_BUS_DEVICE(q), 0));
        s->ecap[i] = c;
        s->eqep[i] = q;
        qdev_connect_gpio_out_named(q, TI_K3_EQEP_PHASE_ERR, 0,
                                    qemu_allocate_irq(j784s4_eqep_phase_err,
                                                      s, i));
        snprintf(name, sizeof(name), "ecap%d-irq-split", i);
        if (!j784s4_ics_irq(s, c, 0, name, 325 + i, 354 + i, 16 + i, errp)) {
            return false;
        }
        snprintf(name, sizeof(name), "eqep%d-irq-split", i);
        if (!j784s4_ics_irq(s, q, 0, name, 322 + i, 116 + i, 13 + i, errp)) {
            return false;
        }
    }
    /* sync chain; EPWM0 and EPWM3 SYNCO also to the SoC's pins */
    synco_pin = g_new0(qemu_irq, 2);                    /* as the SoC */
    qdev_init_gpio_out_named(DEVICE(s), synco_pin, "epwm-synco", 2);
    for (int i = 0; i < TI_J784S4_EPWM_NUM - 1; i++) {
        qemu_irq next = qdev_get_gpio_in_named(s->epwm[i + 1],
                                               TI_K3_EPWM_SYNCI, 0);

        if (i == 0 || i == 3) {
            J784S4EpwmSynco *x = g_new0(J784S4EpwmSynco, 1);

            x->next = next;
            x->pin = &synco_pin[i == 3];
            next = qemu_allocate_irq(j784s4_epwm_synco_pin, x, 0);
        } else if (i == 2) {
            next = qemu_allocate_irq(j784s4_epwm2_synco, s, 0);
        }
        qdev_connect_gpio_out_named(s->epwm[i], TI_K3_EPWM_SYNCO, 0, next);
    }
    qdev_connect_gpio_out_named(s->epwm[5], TI_K3_EPWM_SYNCO, 0,
        qdev_get_gpio_in_named(s->ecap[0], TI_K3_ECAP_SYNCI, 0));
    for (int i = 0; i < TI_J784S4_ECAP_NUM - 1; i++) {
        qdev_connect_gpio_out_named(s->ecap[i], TI_K3_ECAP_SYNCO, 0,
            qdev_get_gpio_in_named(s->ecap[i + 1], TI_K3_ECAP_SYNCI, 0));
    }
    qdev_init_gpio_in_named(DEVICE(s), j784s4_epwm_tz, "epwm-tz",
                            TI_K3_EPWM_TZ_NUM);
    qdev_init_gpio_in_named(DEVICE(s), j784s4_epwm_synci_pin, "epwm-synci", 2);
    qdev_init_gpio_in_named(DEVICE(s), j784s4_ecap_in, "ecap-in",
                            TI_J784S4_ECAP_NUM);
    return true;
}

/*
 * MCU_ADC_EXT_TRIGGER0/1 (the SoC's "mcu-adc-ext-trigger" 0 / 1) to the
 * ADCs' "trigger" inputs 0 / 1 through a debounce per ADC: TRM SPRUJ52E
 * 5.1.2.15 Note: the ADC trigger inputs have debounce logic, switched on
 * in the central PADCONFIG registers, and the PADCONFIG of ADCx_AIN0 sets
 * the debounce time of every ADCx_AINn pad. MCU_ADCn_AIN0 is WKUP_PADCONFIG_(77 + 8 n)
 * (0x4301C134 / 0x4301C154, data sheet Table 5-1); its DEBOUNCE_SEL k
 * (1-6) and WKUP_CTRL_MMR0 DBOUNCE_CFGk give the period as for a GPIO pad
 * (ti_j784s4_pad_debounce_period_ns(), Table 5-10's GPIO case). A new
 * level reaches the ADC once it has held for the period; a change back
 * before then is filtered out (as hw/gpio/ti-k3-gpio.c does for a GPIO
 * pad). DEBOUNCE_SEL 0 or DB_CFG 0 passes the pin straight through.
 * HW-VERIFY(adc): the debounce of MCU_ADCn_AIN0's PADCONFIG (DEBOUNCE_SEL, DBOUNCE_CFGk, the GPIO case of Table 5-10) acts on the MCU_ADC_EXT_TRIGGER0/1 pins as ADCn sees them, per ADC, and not on the timer or eHRPWM triggers; TI: TRM 5.1.2.15 Note names "ADC trigger input signals" and the ADCx_AIN0 PADCONFIG, without saying which trigger sources or which debounce clock; check: ADC0 with a HW step (CONTROL HW_MAP, STEPCONFIG MODE 2), TRIG_SEL 0 (0x40F040B0 = 0), WKUP_PADCONFIG_77 (0x4301C134) DEBOUNCE_SEL 1 and DBOUNCE_CFG1 (0x43004084) = 5 (5.86 ms): a 1 ms high pulse on MCU_ADC_EXT_TRIGGER0 adds no FIFO0 word (FIFO0WC 0x402000E4), a 10 ms one adds one
 */
static void j784s4_adc_trig_deliver(TIJ784S4State *s, int i, int n,
                                    bool level)
{
    unsigned b = 2 * i + n;

    s->adc_trig_out = deposit32(s->adc_trig_out, b, 1, level);
    if (s->adc[i]) {
        qemu_set_irq(qdev_get_gpio_in_named(s->adc[i], "trigger", n), level);
    }
}

static void j784s4_adc_trig_db_expired(void *opaque)
{
    TIJ784S4State *s = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    for (int b = 0; b < TI_J784S4_ADC_NUM * 2; b++) {
        if ((s->adc_trig_pend & BIT(b)) && s->adc_trig_deadline[b] <= now) {
            s->adc_trig_pend &= ~BIT(b);
            j784s4_adc_trig_deliver(s, b / 2, b % 2,
                                    !(s->adc_trig_out & BIT(b)));
        }
    }
}

static void j784s4_adc_ext_trigger(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;

    for (int i = 0; i < TI_J784S4_ADC_NUM; i++) {
        unsigned b = 2 * i + n;
        int64_t d = ti_j784s4_pad_debounce_period_ns(s, true, 77 + 8 * i);
        QEMUTimer *t = s->adc_trig_db[b];

        if (!!level == !!(s->adc_trig_out & BIT(b))) {
            s->adc_trig_pend &= ~BIT(b);    /* a glitch, filtered */
            timer_del(t);
        } else if (d <= 0) {
            s->adc_trig_pend &= ~BIT(b);
            timer_del(t);
            j784s4_adc_trig_deliver(s, i, n, level);
        } else if (!(s->adc_trig_pend & BIT(b))) {
            s->adc_trig_pend |= BIT(b);
            s->adc_trig_deadline[b] = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                                      d;
            timer_mod(t, s->adc_trig_deadline[b]);
        }
    }
}

static bool ti_j784s4_realize_adc(TIJ784S4State *s, Error **errp)
{
    DeviceState *pdma = qdev_new(TYPE_TI_K3_PDMA);
    int r5 = MIN(s->r5f_num, TI_J784S4_R5F_NUM);
    QList *fifo;

    for (int i = 0; i < TI_J784S4_ADC_NUM; i++) {
        DeviceState *d = qdev_new(TYPE_TI_K3_ADC);
        SysBusDevice *sbd = SYS_BUS_DEVICE(d);
        DeviceState *split = qdev_new(TYPE_SPLIT_IRQ);
        g_autofree char *nm = g_strdup_printf("%s-irq-split",
                                              j784s4_adc[i].name);

        object_property_add_child(OBJECT(s), j784s4_adc[i].name, OBJECT(d));
        qdev_prop_set_uint32(d, "trig-sel-reset", i);
        qdev_prop_set_uint32(d, "trig-wired", J784S4_ADC_TRIG_WIRED);
        if (!sysbus_realize_and_unref(sbd, errp)) {
            return false;
        }
        sysbus_mmio_map(sbd, 0, j784s4_adc[i].base);
        object_property_add_child(OBJECT(s), nm, OBJECT(split));
        qdev_prop_set_uint16(split, "num-lines", 1 + r5);
        if (!qdev_realize_and_unref(split, NULL, errp)) {
            return false;
        }
        sysbus_connect_irq(sbd, 0, qdev_get_gpio_in(split, 0));
        qdev_connect_gpio_out(split, 0, qdev_get_gpio_in(DEVICE(&s->gic),
                                                         j784s4_adc[i].spi));
        for (int c = 0; c < r5; c++) {
            qdev_connect_gpio_out(split, 1 + c,
                                  qdev_get_gpio_in(DEVICE(&s->r5[c].vim),
                                                   c < 2 ?
                                                   j784s4_adc[i].mcu_vim :
                                                   j784s4_adc[i].main_vim));
        }
        /*
         * GPI mode: MCU_ADCn_AINm is WKUP_GPIO0_(71 + 8n + m), an input
         * (data sheet SPRSP79D Table 5-1 p.49-51, mode "7 (1)", footnote
         * (1): "The MUXMODE field is not used to select the multiplexed
         * signal function for this pin", and 6.6.7: digital inputs "via the
         * ADC0/1_CTRL register (gpi_mode_en = 1)").
         * HW-VERIFY(adc): with GPI_MODE_EN = 0 the WKUP_GPIO0_71-86 inputs read 0, and the pad's MUXMODE and RXACTIVE do not matter; TI: SPRSP79D Table 5-1 footnote (1) says MUXMODE does not select the function, nothing says what the GPIO reads in analogue mode (TI's k3-am69-sk.dts writes mode 7 for AIN4 as WKUP_GPIO0_83 all the same); check: with 1.8 V on MCU_ADC0_AIN0 read WKUP_GPIO0 IN_DATA45 (0x42110070) bit 7 with bit 16 of 0x40F040B0 clear, then set
         */
        for (int m = 0; m < 8; m++) {
            qdev_connect_gpio_out_named(d, "gpi", m,
                qdev_get_gpio_in(DEVICE(&s->gpio[TI_J784S4_GPIO_WKUP0]),
                                 71 + 8 * i + m));
        }
        s->adc[i] = d;
    }
    for (int b = 0; b < TI_J784S4_ADC_NUM * 2; b++) {
        s->adc_trig_db[b] = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                         j784s4_adc_trig_db_expired, s);
    }
    qdev_init_gpio_in_named(DEVICE(s), j784s4_adc_ext_trigger,
                            "mcu-adc-ext-trigger", 2);
    object_property_add_child(OBJECT(s), "mcu-pdma-adc", OBJECT(pdma));
    object_property_set_link(OBJECT(pdma), "udmap", OBJECT(&s->main_udmap),
                             &error_abort);
    if (s->mcu_udmap) {
        /* an MCU NAVSS UDMA channel pairs them too (as the other PDMAs) */
        object_property_set_link(OBJECT(pdma), "udmap2",
                                 OBJECT(s->mcu_udmap), &error_abort);
    }
    qdev_prop_set_uint32(pdma, "src-first", 0x7400);
    qdev_prop_set_uint32(pdma, "src-count", 4);
    fifo = qlist_new();
    for (int i = 0; i < 4; i++) {
        /* Table 10-213: base + 0x8100 / 0x8200 (the ADC's fifo_dma) */
        qlist_append_int(fifo, j784s4_adc[i / 2].base + 0x8100 +
                         0x100 * (i % 2));
    }
    qdev_prop_set_array(pdma, "src-fifo", fifo);
    /* the ADC's DMA port takes 32-bit accesses only (TRM 12.1.1.1.2) */
    qdev_prop_set_bit(pdma, "fifo-acc32", true);
    if (!qdev_realize_and_unref(pdma, NULL, errp)) {
        return false;
    }
    for (int i = 0; i < 4; i++) {
        qdev_connect_gpio_out_named(s->adc[i / 2], "dma-req", i % 2,
                                    qdev_get_gpio_in_named(pdma, "dma-req",
                                                           i));
    }
    s->mcu_pdma_adc = pdma;
    return true;
}

/*
 * The other PDMAs. Thread numbers: TRM Table 5-71 (the system thread map),
 * Table 10-141 and Tables 10-142 to 10-144 (the PSILSS endpoints and their
 * thread counts), TI's Linux 11.02.18 k3-psil-j784s4.c; channel counts,
 * types, trigger types and data FIFO addresses: 10.3.1.1.1 (features) and
 * the channel allocation tables of 10.3.2 (MCU_PDMA_MISC_G0 Tables
 * 10-207/10-208, G1 10-209/10-210, G2 10-211/10-212, PDMA_SPI_G0
 * 10-218/10-219, G1 10-220/10-221, PDMA_USART_G0-G2 10-222 to 10-227):
 * the X-Y channels move data (hw/dma/ti-k3-pdma.c), every one "Edge"
 * triggered; McSPI channel c of an instance at base + 0x138 + 0x14 c (TX)
 * and + 0x13c + 0x14 c (RX), a UART's TX and RX both at its base (THR and
 * RHR). The MCAN mode channels (MCU_PDMA0 channels 4-6, MCU_PDMA2 channels
 * 1-3, all of PDMA_MCAN) move data too: their MCAN buffer addresses and
 * the registers that give a buffer back (j784s4_pdma_mcan_addr()). The
 * debug PDMAs answer configuration only ("cfg-only": RM_PSIL_PAIR still
 * refuses them). PDMA_MCASP_G0 (Tables 10-216/10-217): channel n reads and
 * writes McASPn's DATA port at 0x02B08000 + 0x10000 n, on the McASP's
 * transmit and receive DMA events (hw/audio/ti-mcasp.c, wired in
 * ti_j784s4_realize_ipc()); a destination channel whose McASP stops
 * requesting holds what its tchan sends up to its FIFO (128 bytes, TRM
 * 10.3.1.1.1.6) until the host sets FLUSH or clears ENABLE (TI Linux's
 * terminate, after the McASP stopped, sets FLUSH, so its teardown
 * completes).
 *
 * The UARTs' DMA requests: USART_DMA_0 (the UART's "dma-req" 0, TX in DMA
 * mode 1) to the Tx channel, USART_DMA_1 ("dma-req" 1, RX) to the Rx
 * channel of the same number (Tables 10-211/10-212 for MCU_UART0, 10-222
 * to 10-227 for MAIN_UART0-9; WKUP_UART0 has no PDMA). The McSPIs' DMA
 * requests ("dma-rx" c, "dma-tx" c) to the SPI channels' inputs ("dma-req"
 * n, "dma-req-tx" n), in ti_j784s4_realize_pdma_cfg(). The MCAN mode
 * channels' inputs take the MCANs' pulses (ti_j784s4_mcan_pdma()), each
 * counted by its rising edge (an MCAN mode channel's own trigger type,
 * hw/dma/ti-k3-pdma.c).
 *
 * All of them are on the MAIN NAVSS's UDMAP, the MCU domain's too (Table
 * 5-71 has them in MCU_NAVSS0, and "the configuration proxy in each
 * subsystem can configure any endpoint in the map on either subsystem
 * without restriction", 5.5.26.2.2): a thread is held by one UDMAP model,
 * TI's dtb names main_udmap for the MCU ADC's (MCU_PDMA3 above), and the
 * model has no path between the two NAVSS, so the MCU NAVSS's proxy
 * (0x2a268000) does not reach them.
 * HW-VERIFY(dma): PDMA_MCASP_G0 has 5 source and 5 destination threads, 0x4400-0x4404 / 0xc400-0xc404 (McASP0-4); TI: Linux 11.02.18 k3-psil-j784s4.c "PDMA_MCASP - McASP0-4" and the dtb's dmas 0xc400-0xc404 / 0x4400-0x4404, while SPRUJ52E Tables 10-216/10-217 list 3 channels (McASP0-2) and 10.3.1.1.1.6 leaves the channel count blank; check: PSILCFG proxy 0x31F78000 read of word 0x2 of threads 0x4403, 0x4404, 0x4405 (CMDA.PROXY_TOUT, bit 29, for a thread that does not exist)
 * HW-VERIFY(dma): the debug PDMAs' threads (PDMA_DEBUG_0 0x4300-0x4302, PDMA_DEBUG_1 0x4304-0x4305, source only) have the PDMA_PSILCFG_RX register set; TI: SPRUJ52E Tables 10-141 / 10-142 give the threads (3/0 and 2/0), 10.3 does not describe these PDMAs; check: PSILCFG proxy 0x31F78000 write then read of word 0x400 of thread 0x4300 (expected C7000FFFh after FFFFFFFFh)
 */
enum { PDMA_FIFO_NONE, PDMA_FIFO_SPI, PDMA_FIFO_UART, PDMA_FIFO_MCASP };

static const struct {
    const char *name;
    uint32_t first;
    uint32_t src, dst;
    uint64_t mcan;
    bool cfg_only;
    /* X-Y channel n < nxy: peripheral n / per at base + (n / per) * stride */
    int fifo;
    hwaddr base, stride;
    uint32_t per, nxy;
} j784s4_pdma[] = {
    { "pdma-debug0",    0x4300,  3,  0, 0, true },
    { "pdma-debug1",    0x4304,  2,  0, 0, true },
    { "pdma-mcasp-g0",  0x4400,  5,  5, 0, false, PDMA_FIFO_MCASP,
      0x02b08000, 0x10000, 1, 5 },
    { "pdma-spi-g0",    0x4600, 16, 16, 0, false, PDMA_FIFO_SPI,
      0x02100000, 0x10000, 4, 16 },
    { "pdma-spi-g1",    0x4620, 16, 16, 0, false, PDMA_FIFO_SPI,
      0x02140000, 0x10000, 4, 16 },
    { "pdma-usart-g0",  0x4700,  2,  2, 0, false, PDMA_FIFO_UART,
      0x02800000, 0x10000, 1, 2 },
    { "pdma-usart-g1",  0x4702,  2,  2, 0, false, PDMA_FIFO_UART,
      0x02820000, 0x10000, 1, 2 },
    { "pdma-usart-g2",  0x4704,  6,  6, 0, false, PDMA_FIFO_UART,
      0x02840000, 0x10000, 1, 6 },
    { "pdma-mcan",      0x470a, 54, 54, (1ULL << 54) - 1, false },
    { "mcu-pdma-misc-g0", 0x7100, 7, 7, 0x70, false, PDMA_FIFO_SPI,
      0x40300000, 0x10000, 4, 4 },
    { "mcu-pdma-misc-g1", 0x7200, 8, 8, 0, false, PDMA_FIFO_SPI,
      0x40310000, 0x10000, 4, 8 },
    { "mcu-pdma-misc-g2", 0x7300, 4, 4, 0x0e, false, PDMA_FIFO_UART,
      0x40a00000, 0x10000, 1, 1 },
};

/*
 * MCAN @m (0-17 MAIN MCANn, 18-19 MCU_MCAN0/1, as s->mcan[]): its M_CAN
 * core registers and message RAM (ti_j784s4_realize_mcan() below)
 */
static void j784s4_mcan_addr(int m, hwaddr *core, hwaddr *mram)
{
    hwaddr ss;

    if (m < TI_J784S4_MCAN_MAIN_NUM) {
        ss = m < 14 ? 0x02700000ULL + m * 0x10000 :
                      0x02680000ULL + (m - 14) * 0x10000;
        *core = ss + 0x1000;
        *mram = ss + 0x8000;
    } else {
        ss = 0x40520000ULL + (m - TI_J784S4_MCAN_MAIN_NUM) * 0x40000;
        *core = ss + 0x8000;
        *mram = ss - 0x20000;
    }
}

/*
 * PDMA @i's MCAN mode channel @n: the MCAN (as above) and the channel's
 * offset k (0-2) among that MCAN's three (TRM Tables 10-207/208 MCU_MCAN0
 * at 4 + k, 10-211/212 MCU_MCAN1 at 1 + k, 10-214/215 MCANm at 3m + k)
 */
static int j784s4_pdma_mcan(int i, uint32_t n, uint32_t *k)
{
    uint32_t first = ctz64(j784s4_pdma[i].mcan);

    *k = (n - first) % 3;
    if (!strcmp(j784s4_pdma[i].name, "pdma-mcan")) {
        return (n - first) / 3;
    }
    return !strcmp(j784s4_pdma[i].name, "mcu-pdma-misc-g0") ?
           TI_J784S4_MCAN_MAIN_NUM : TI_J784S4_MCAN_MAIN_NUM + 1;
}

/*
 * The MCAN mode channels' buffer addresses ("Data FIFO Address", Tables
 * 10-207/208, 10-211/212, 10-214/215): Tx channel k at message RAM + 48h
 * k (Tx Buffer k), Rx channel k at + 900h + 90h k (two 72-byte Rx
 * buffers); and the register the PDMA writes to give a buffer back
 * (@ack): TXBAR (core + D0h) for Tx, NDAT1 (core + 98h) for Rx (TI does
 * not name it: HW-VERIFY(dma) at pdma_mcan_ack(), hw/dma/ti-k3-pdma.c).
 */
static hwaddr j784s4_pdma_mcan_addr(int i, uint32_t n, bool tx, bool ack)
{
    uint32_t k;
    hwaddr core, mram;

    j784s4_mcan_addr(j784s4_pdma_mcan(i, n, &k), &core, &mram);
    if (ack) {
        return core + (tx ? 0xd0 : 0x98);
    }
    return mram + (tx ? 0x48 * k : 0x900 + 0x90 * k);
}

static QList *j784s4_pdma_mcan_acks(int i, uint32_t count, bool tx)
{
    QList *l = qlist_new();

    for (uint32_t n = 0; n < count; n++) {
        qlist_append_int(l, (j784s4_pdma[i].mcan >> n) & 1 ?
                            j784s4_pdma_mcan_addr(i, n, tx, true) : 0);
    }
    return l;
}

static QList *j784s4_pdma_fifos(int i, uint32_t count, bool tx)
{
    QList *l = qlist_new();

    for (uint32_t n = 0; n < count; n++) {
        hwaddr a = 0;

        if ((j784s4_pdma[i].mcan >> n) & 1) {
            a = j784s4_pdma_mcan_addr(i, n, tx, false);
        } else if (n < j784s4_pdma[i].nxy) {
            a = j784s4_pdma[i].base +
                (n / j784s4_pdma[i].per) * j784s4_pdma[i].stride;
            if (j784s4_pdma[i].fifo == PDMA_FIFO_SPI) {
                a += (tx ? 0x138 : 0x13c) + 0x14 * (n % j784s4_pdma[i].per);
            }
        }
        qlist_append_int(l, a);
    }
    return l;
}

/* The UART's DMA requests to its PDMA's Tx and Rx channel @ch */
static void j784s4_pdma_wire_uart(DeviceState *uart, DeviceState *pdma,
                                  int ch)
{
    qdev_connect_gpio_out_named(uart, "dma-req", 0,
                                qdev_get_gpio_in_named(pdma, "dma-req-tx",
                                                       ch));
    qdev_connect_gpio_out_named(uart, "dma-req", 1,
                                qdev_get_gpio_in_named(pdma, "dma-req", ch));
}

static bool ti_j784s4_realize_pdma_cfg(TIJ784S4State *s, Error **errp)
{
    DeviceState *dev[ARRAY_SIZE(j784s4_pdma)];

    for (int i = 0; i < ARRAY_SIZE(j784s4_pdma); i++) {
        DeviceState *d = qdev_new(TYPE_TI_K3_PDMA);
        uint32_t ns = j784s4_pdma[i].src, nd = j784s4_pdma[i].dst;

        object_property_add_child(OBJECT(s), j784s4_pdma[i].name, OBJECT(d));
        object_property_set_link(OBJECT(d), "udmap", OBJECT(&s->main_udmap),
                                 &error_abort);
        /*
         * PSI-L is one thread space (TRM SPRUJ52E Table 5-71): an MCU
         * NAVSS UDMA channel pairs these threads too (TI's PDK on mcu1_0
         * pairs MCU UDMAP tchans with MCU_UART0's 0xf300, udma_soc.c).
         */
        if (s->mcu_udmap) {
            object_property_set_link(OBJECT(d), "udmap2",
                                     OBJECT(s->mcu_udmap), &error_abort);
        }
        qdev_prop_set_bit(d, "cfg-only", j784s4_pdma[i].cfg_only);
        qdev_prop_set_uint32(d, "src-first", j784s4_pdma[i].first);
        qdev_prop_set_uint32(d, "src-count", ns);
        qdev_prop_set_uint32(d, "dst-first",
                             j784s4_pdma[i].first | TI_K3_PSIL_DST_THREAD);
        qdev_prop_set_uint32(d, "dst-count", nd);
        qdev_prop_set_uint64(d, "mcan-mask", j784s4_pdma[i].mcan);
        if (j784s4_pdma[i].fifo != PDMA_FIFO_NONE) {
            /*
             * Edge (X-Y): each a rising edge, latched at once (a pulse
             * over before the PDMA runs is one request). The MCAN mode
             * channels ("Pulse") are edge triggered by their type, in the
             * PDMA model itself (pdma_is_edge(), hw/dma/ti-k3-pdma.c).
             * HW-VERIFY(dma): a peripheral's DMA request into a PDMA X-Y channel is one request per rising edge whatever its width, McSPI's "Pulse" events and the UART's and ADC's lines alike, a line held high is one request and a drop and re-raise is a second; TI: TRM SPRUJ52E Tables 10-207..10-221 give the PDMA event inputs "Trigger Type Edge", Table 12-32 gives MCSPI_DMA_WRITE/READ_EVENTn "Pulse", 10.3.1.2.3.2 a 2-bit counter per event input; how wide a pulse is and whether a level held over a burst re-triggers is not said; check: McSPI0 channel 0 in DMA RX mode (CHCONF DMAR 1, word length 8, FIFO off) paired to PDMA thread 0x4600 with Y = 1, PAUSE set at the rchan's PEER_RT_EN (RCHANRT + 0x220 = 0xA0000000), clock in 2 words: PSILCFG word 0x403 EVENTCNT (bits 19:16) reads 2 means one request per word as the model
             */
            qdev_prop_set_uint64(d, "src-edge-mask", (1ULL << ns) - 1);
            qdev_prop_set_uint64(d, "dst-edge-mask", (1ULL << nd) - 1);
        }
        if (j784s4_pdma[i].fifo == PDMA_FIFO_UART) {
            /*
             * A UART drops its request once a trigger's worth has moved
             * and raises it again while its FIFO condition holds (TRM
             * 12.1.6.3.6.4.2; HW-VERIFY(dma) at pdma_rearms(),
             * hw/dma/ti-k3-pdma.c), a low pulse the UART model shows
             * itself; the masks make a request already high when the
             * channel is enabled count once.
             */
            uint64_t m = (1ULL << j784s4_pdma[i].nxy) - 1;

            qdev_prop_set_uint64(d, "src-rearm-mask", m);
            qdev_prop_set_uint64(d, "dst-rearm-mask", m);
        }
        if (j784s4_pdma[i].fifo != PDMA_FIFO_NONE || j784s4_pdma[i].mcan) {
            qdev_prop_set_array(d, "src-fifo",
                                j784s4_pdma_fifos(i, ns, false));
            qdev_prop_set_array(d, "dst-fifo",
                                j784s4_pdma_fifos(i, nd, true));
        }
        if (j784s4_pdma[i].mcan) {
            qdev_prop_set_array(d, "src-mcan-ack",
                                j784s4_pdma_mcan_acks(i, ns, false));
            qdev_prop_set_array(d, "dst-mcan-ack",
                                j784s4_pdma_mcan_acks(i, nd, true));
        }
        if (!qdev_realize_and_unref(d, NULL, errp)) {
            return false;
        }
        dev[i] = d;
    }
    /* dev[5..7]: PDMA_USART_G0, G1, G2; dev[11]: MCU_PDMA_MISC_G2 */
    for (int i = 0; i < TI_J784S4_MAIN_UART_NUM; i++) {
        j784s4_pdma_wire_uart(DEVICE(&s->main_uart[i]),
                              dev[i < 2 ? 5 : i < 4 ? 6 : 7],
                              i < 2 ? i : i < 4 ? i - 2 : i - 4);
    }
    j784s4_pdma_wire_uart(DEVICE(&s->mcu_uart0), dev[11], 0);
    /*
     * The McSPIs' DMA requests (appendix 20250628 002-interrupts-outputs.csv
     * MCSPIn_DMA_READ/WRITE_EVENT_OUT_c; TRM SPRUJ52E Tables 10-218/10-219
     * PDMA_SPI_G0, 10-220/10-221 PDMA_SPI_G1, 10-207/10-208
     * MCU_PDMA_MISC_G0, 10-209/10-210 MCU_PDMA_MISC_G1): channel c of the
     * k-th McSPI on its PDMA is channel 4 k + c, its "dma-rx" c (read
     * request) to the source thread's "dma-req", its "dma-tx" c (write
     * request) to the destination thread's "dma-req-tx". dev[3]:
     * PDMA_SPI_G0 (main_spi0-3), dev[4]: PDMA_SPI_G1 (main_spi4-7),
     * dev[9]: MCU_PDMA_MISC_G0 (mcu_spi0), dev[10]: MCU_PDMA_MISC_G1
     * (mcu_spi1, mcu_spi2). Tables 10-209/10-210 name MCU_MCSPI1 in the
     * rows of channels 4-7 too, whose FIFO addresses are MCU_MCSPI2's
     * (0x40320138 + 0x14 c): MCU_MCSPI2, as the appendix has it.
     * HW-VERIFY(mcspi): MCU_MCSPI2's DMA requests are MCU_PDMA_MISC_G1 channels 4-7 (threads 0x7204-0x7207 / 0xf204-0xf207); TI: appendix 20250628 002-interrupts-outputs.csv MCU_MCSPI2_DMA_READ/WRITE_EVENT_OUT_0-3 to MCU_PDMA1_SPI_MCU_2_RX/TX_IN_0-3, while SPRUJ52E Tables 10-209/10-210 name MCU_MCSPI1 in those rows (with MCU_MCSPI2's FIFO addresses); check: MCU_MCSPI2 (0x40320000) channel 0 with CH0CONF.DMAW set and thread 0xf204 paired to a tchan of N bytes: N bytes on MCU_SPI2_D0.
     */
    for (int i = 0; i < TI_J784S4_MCSPI_NUM; i++) {
        DeviceState *pdma = dev[i < 4 ? 3 : i < 8 ? 4 : i == 8 ? 9 : 10];
        int first = 4 * (i < 8 ? i % 4 : i == 10);

        for (int c = 0; c < TI_MCSPI_NUM_CH; c++) {
            qdev_connect_gpio_out_named(s->mcspi[i], TI_MCSPI_DMA_RX, c,
                qdev_get_gpio_in_named(pdma, "dma-req", first + c));
            qdev_connect_gpio_out_named(s->mcspi[i], TI_MCSPI_DMA_TX, c,
                qdev_get_gpio_in_named(pdma, "dma-req-tx", first + c));
        }
    }
    return true;
}

static bool ti_j784s4_realize_mcspi(TIJ784S4State *s, Error **errp)
{
    MemoryRegion *sysmem = get_system_memory();

    for (int i = 0; i < TI_J784S4_MCSPI_NUM; i++) {
        s->mcspi[i] = qdev_new(TYPE_TI_MCSPI);
        qdev_prop_set_string(s->mcspi[i], "bus-name", j784s4_mcspi[i].name);
        object_property_add_child(OBJECT(s), j784s4_mcspi[i].name,
                                  OBJECT(s->mcspi[i]));
    }
    qdev_prop_set_bit(s->mcspi[J784S4_MCSPI4], "target-only", true);
    object_property_set_link(OBJECT(s->mcspi[J784S4_MCSPI3]), "link",
                             OBJECT(s->mcspi[J784S4_MCU_MCSPI1]),
                             &error_abort);
    object_property_set_link(OBJECT(s->mcspi[J784S4_MCU_MCSPI2]), "link",
                             OBJECT(s->mcspi[J784S4_MCSPI4]), &error_abort);
    ti_mcspi_set_link_gate(TI_MCSPI(s->mcspi[J784S4_MCSPI3]),
                           j784s4_mcspi3_link_on, s);

    for (int i = 0; i < TI_J784S4_MCSPI_NUM; i++) {
        DeviceState *d = s->mcspi[i];
        SysBusDevice *sbd = SYS_BUS_DEVICE(d);
        g_autofree char *name = g_strdup_printf("%s-irq-split",
                                                j784s4_mcspi[i].name);
        DeviceState *split;
        int k = 0, n = 1;

        if (!sysbus_realize(sbd, errp)) {
            return false;
        }
        object_unref(OBJECT(d));
        memory_region_add_subregion(sysmem, j784s4_mcspi[i].base,
                                    sysbus_mmio_get_region(sbd, 0));
        for (int c = 0; c < s->r5f_num; c++) {
            /* Cores 0 and 1 are the MCU R5FSS0's (j784s4_r5_info[]). */
            n += (c < 2 ? j784s4_mcspi[i].mcu_vim
                        : j784s4_mcspi[i].main_vim) >= 0;
        }
        split = qdev_new(TYPE_SPLIT_IRQ);
        object_property_add_child(OBJECT(s), name, OBJECT(split));
        qdev_prop_set_uint16(split, "num-lines", n);
        if (!qdev_realize_and_unref(split, NULL, errp)) {
            return false;
        }
        sysbus_connect_irq(sbd, 0, qdev_get_gpio_in(split, 0));
        qdev_connect_gpio_out(split, k++,
                              qdev_get_gpio_in(DEVICE(&s->gic),
                                               j784s4_mcspi[i].spi));
        for (int c = 0; c < s->r5f_num; c++) {
            int vim = c < 2 ? j784s4_mcspi[i].mcu_vim
                            : j784s4_mcspi[i].main_vim;

            if (vim >= 0) {
                qdev_connect_gpio_out(split, k++,
                                      qdev_get_gpio_in(DEVICE(&s->r5[c].vim),
                                                       vim));
            }
        }
    }
    return true;
}

/*
 * The McSPIs' module reset from the PSC (TRM SPRUJ52E 5.3 Table 5-28:
 * MAIN_PSC_0 drives mod_g_rst_n of MAIN_SPI_0-3 and of MAIN_SPI_4-7; 5.2.2:
 * LPSC 41 "MCSPI0, MCSPI1, MCSPI2, MCSPI3", LPSC 42 "MCSPI4-7"; 12.1.5.3.2
 * Table 12-31: MCSPI_RST resets the configuration registers and the state
 * machines): the PSC's "lpsc-rst" pulse of the LPSC resets its four
 * controllers. MCU_SPI_0-2 are reset from WKUP_PSC_0's always-on LPSC
 * (Table 5-28), which software cannot take into reset: nothing to wire.
 */
#define J784S4_MCSPI0_3_LPSC    41

static void ti_j784s4_mcspi_lpsc_rst(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;

    if (level) {
        for (int i = 4 * n; i < 4 * n + 4; i++) {
            device_cold_reset(s->mcspi[i]);
        }
    }
}

/* After the PSCs are realized (ti_j784s4_realize_pll_psc()). */
static bool ti_j784s4_mcspi_resets(TIJ784S4State *s, Error **errp)
{
    for (int k = 0; k < 2; k++) {
        qdev_connect_gpio_out_named(DEVICE(&s->main_psc), "lpsc-rst",
                                    J784S4_MCSPI0_3_LPSC + k,
                                    qemu_allocate_irq(ti_j784s4_mcspi_lpsc_rst,
                                                      s, k));
    }
    return true;
}

/*
 * The MAIN UARTs' module resets (TRM SPRUJ52E 5.3.2 Table 5-28: MAIN_PSC_0
 * psc_mod_mnlp_main_mcanss_9/10/11 drive MAIN_UART_0-1 / 2-3 / 4-9
 * usart_mod_g_rst_n, "Module Reset"; 5.2.2 Table 5-11: those are LPSC 43
 * UART0-1, 44 UART2-3, 45 UART4-9, PD_mcanss). The PSC's "lpsc-rst" pulse
 * (a GO into SwRstDisable or SyncReset) resets every UART of that LPSC as
 * a system reset does; a GO into Disable keeps them. WKUP_UART0 likewise
 * from WKUP_PSC0 LPSC 3 (Table 5-28: psc_mod_wklp_wkup_gpio_rst drives
 * WKUP_UART_0 usart_mod_g_rst_n; Table 5-13: LPSC_wkup_gpio 3 "WKUP_GPIO0,
 * WKUP_GPIO1, WKUP_I2C0, WKUP_UART0", beside the GPIO and I2C resets of
 * that LPSC). MCU_UART0 is on WKUP_PSC0's always-on LPSC 0, which software
 * cannot take into reset: nothing wired there.
 */
/* HW-VERIFY(uart): a GO that takes WKUP PSC0 LPSC 3 to SwRstDisable resets every register of WKUP_UART0 to its reset value; TI: TRM SPRUJ52E Table 5-28 names psc_mod_wklp_wkup_gpio_rst as WKUP_UART_0's usart_mod_g_rst_n source, silent on which registers it reaches; check: on the EVM with WKUP LPSC 3 in Enable write SCR 0x42300040 = 0x5A, then MDCTL3 0x42000A0C NEXT = 0, PTCMD 0x42000120 = 1, NEXT = 3, PTCMD = 1, read SCR: 0 means the model is right */
/* HW-VERIFY(uart): a GO that takes MAIN PSC0 LPSC 43/44/45 to SwRstDisable resets every register of UART0-1/2-3/4-9 to its reset value (MDR1 7, LCR 0, SCR 0, the divisor 0); TI: TRM SPRUJ52E Table 5-28 names psc_mod_mnlp_main_mcanss_9/10/11 as the usart_mod_g_rst_n source, Table 5-11 puts UART0-9 under LPSC 43-45, silent on which registers the module reset reaches; check: on the EVM (UART8 the console, so use UART2 at 0x02820000) with LPSC 44 in Enable write SCR 0x02820040 = 0x5A, then MDCTL44 0x00400AB0 NEXT = 0, PTCMD 0x00400120 = 2, NEXT = 3, PTCMD = 2, read SCR: 0 means the model is right */
#define J784S4_UART_LPSC_FIRST  43
#define J784S4_WKUP_UART0_LPSC  3       /* WKUP_PSC0 */

static void ti_j784s4_uart_lpsc_rst(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;
    static const uint8_t first[3] = { 0, 2, 4 }, num[3] = { 2, 2, 6 };

    if (!level) {
        return;
    }
    if (n == 3) {
        am64_uart_module_reset(&s->wkup_uart0);
        return;
    }
    for (int i = first[n]; i < first[n] + num[n] &&
                           i < TI_J784S4_MAIN_UART_NUM; i++) {
        am64_uart_module_reset(&s->main_uart[i]);
    }
}

static bool ti_j784s4_uart_lpsc(TIJ784S4State *s, Error **errp)
{
    for (int k = 0; k < 3; k++) {
        if (!ti_j784s4_irq_add_sink(s, DEVICE(&s->main_psc), "lpsc-rst",
                                    J784S4_UART_LPSC_FIRST + k,
                                    qemu_allocate_irq(ti_j784s4_uart_lpsc_rst,
                                                      s, k),
                                    "uart-lpsc-rst", errp)) {
            return false;
        }
    }
    return ti_j784s4_irq_add_sink(s, DEVICE(&s->wkup_psc), "lpsc-rst",
                                  J784S4_WKUP_UART0_LPSC,
                                  qemu_allocate_irq(ti_j784s4_uart_lpsc_rst,
                                                    s, 3),
                                  "wkup-uart-lpsc-rst", errp);
}

/*
 * The MCU ADCs' module resets (TRM SPRUJ52E 5.3.2 Table 5-28: WKUP_PSC_0
 * psc_mod_wklp_mcu_adc_0/1 drive MCU_ADC_0/1 rst_mod_g_rst_n, "ADC0/1
 * Reset"; 5.2.2 Table 5-13: LPSC_mcu_adc_0 15, LPSC_mcu_adc_1 16, PD 0).
 * The PSC's "lpsc-rst" pulse (a GO into SwRstDisable or SyncReset) resets
 * that ADC as a system reset does; a GO into Disable keeps it. TRIG_SEL
 * and GPI_MODE_EN live in MCU_CTRL_MMR0's MCU_ADCn_CTRL, which the module
 * reset does not reach: the ADC is told them again from the register.
 */
/* HW-VERIFY(adc): a GO that takes WKUP PSC0 LPSC 15/16 to SwRstDisable resets every ADC12 register of MCU_ADC0/1 (CLKDIV 0, STEPCONFIGn 40000h, IDLECONFIG 0) and leaves MCU_CTRL_MMR0 MCU_ADCn_CTRL as it was; TI: TRM SPRUJ52E Table 5-28 names psc_mod_wklp_mcu_adc_0/1 as the source of MCU_ADC_0/1 rst_mod_g_rst_n, silent on which registers it reaches; check: on the EVM with LPSC 15 in Enable write 0x4020004C (CLKDIV) = 7, then MDCTL15 0x42000A3C NEXT = 0, PTCMD 0x42000120 = 1, NEXT = 3, PTCMD = 1, read CLKDIV: 0 means the model is right */
#define J784S4_ADC_LPSC_FIRST   15

static void ti_j784s4_adc_lpsc_rst(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;
    uint32_t ctrl;

    if (!level || !s->adc[n]) {
        return;
    }
    device_cold_reset(s->adc[n]);
    ctrl = address_space_ldl_le(&address_space_memory,
                                J784S4_MCU_CTRL_MMR0 + J784S4_MCU_ADC0_CTRL +
                                4 * n, MEMTXATTRS_UNSPECIFIED, NULL);
    ti_k3_adc_set_trig_sel(TI_K3_ADC(s->adc[n]), extract32(ctrl, 0, 5));
    ti_k3_adc_set_gpi_mode(TI_K3_ADC(s->adc[n]), extract32(ctrl, 16, 1));
}

static bool ti_j784s4_adc_lpsc(TIJ784S4State *s, Error **errp)
{
    for (int n = 0; n < TI_J784S4_ADC_NUM; n++) {
        if (!ti_j784s4_irq_add_sink(s, DEVICE(&s->wkup_psc), "lpsc-rst",
                                    J784S4_ADC_LPSC_FIRST + n,
                                    qemu_allocate_irq(ti_j784s4_adc_lpsc_rst,
                                                      s, n),
                                    "adc-lpsc-rst", errp)) {
            return false;
        }
    }
    return true;
}

/*
 * The clock stop handshake of MAIN PSC0's PD_mcanss LPSCs (TRM SPRUJ52E
 * 5.2.2 Table 5-11): LPSC 34-37 MCAN0-3, 38 MCAN4-9, 39 MCAN10-17, 41
 * MCSPI0-3, 42 MCSPI4-7. A GO that cuts the clock of one of these LPSCs
 * raises the request of each of its modules and waits for all their
 * acknowledges (hw/misc/ti-k3-psc.c; the McSPI: 12.1.5.3.9.2, SIDLEMODE;
 * the MCAN: 12.4.4.3.3.8, the wrapper's "clkstop-req"/"clkstop-ack").
 * LPSC 43 UART0-1, 44 UART2-3, 45 UART4-9 (UART_SYSC.IDLEMODE), 46
 * I2C1-3 and 47 I2C4-6 (I2C_SYSC.IDLEMODE; the LPSCs of the module
 * resets, ti_j784s4_i2c_lpsc_rst()). MCU_SPI0-2, MCU_UART0 and
 * MCU_I2C0-1 are on WKUP_PSC0's always-on LPSC 0 (Table 5-13), I2C0 on
 * PSC0 LPSC 7 with other modules: no handshake wired there. MCU_MCAN0/1
 * (WKUP_PSC0 LPSC 8/9) and WKUP_UART0/WKUP_I2C0 (LPSC 3) can be switched
 * off; their handshake with WKUP_PSC0 is not modelled (the GO does not
 * wait), their module resets are (ti_j784s4_mcan_lpsc_rst(),
 * ti_j784s4_uart_lpsc_rst()). LPSC 3 MCASP0-4 (PWRIDLESYSCONFIG.IDLEMODE,
 * 12.5.2.3.9).
 */
#define J784S4_MCAN0_LPSC       34
#define J784S4_MCU_MCAN0_LPSC   8       /* WKUP_PSC0 */
#define J784S4_UART0_LPSC       43
#define J784S4_I2C1_LPSC        46
#define J784S4_MCASP_LPSC       3       /* LPSC_per_audio: MCASP0-4 */

static void ti_j784s4_clkstop_wire(TIJ784S4State *s, unsigned lpsc,
                                   DeviceState *dev)
{
    qdev_connect_gpio_out_named(dev, "clkstop-ack", 0,
        ti_k3_psc_clkstop_connect(&s->main_psc, lpsc,
                                  qdev_get_gpio_in_named(dev, "clkstop-req",
                                                         0)));
}

/*
 * The MCANs' module reset from the PSC (TRM SPRUJ52E 5.3.2 Table 5-28:
 * MAIN_PSC_0 psc_mod_mnlp_main_mcanss_0-3 drive mcanss_rst_mod_g_rst_n,
 * "Main MCANSS Instance0-3 Module Reset"; 5.2.2 Table 5-11: LPSC 34-37
 * MCAN0-3, 38 MCAN4-9, 39 MCAN10-17): the PSC's "lpsc-rst" pulse (the
 * LPSC enters SwRstDisable or SyncReset from Disable or Enable; a GO from
 * Enable first waits for the clock stop acknowledge) resets each MCANSS
 * of the LPSC, wrapper, core and ECC aggregator (ti_mcanss_module_reset()):
 * registers, message RAM, a wakeup request still raised
 * (12.4.4.3.3.8.3). MCU_MCAN0/1 likewise from WKUP_PSC0 (Table 5-28:
 * psc_mod_wklp_mcu_mcan_0/1 drive MCU_MCANSS_0/1 mcanss_rst_mod_g_rst_n;
 * Table 5-13: LPSC_mcu_mcan_0 8, LPSC_mcu_mcan_1 9, PD 0, which cannot be
 * switched off while its LPSCs can).
 * HW-VERIFY(mcan): a GO that takes WKUP PSC0 LPSC 8 to SwRstDisable resets MCU_MCAN0 as LPSC 34 resets MCAN0; TI: Table 5-28 names psc_mod_wklp_mcu_mcan_0 as the source of MCU_MCANSS_0 mcanss_rst_mod_g_rst_n, silent on what it reaches; check: with WKUP LPSC 8 in Enable write MCU_MCAN0's CCCR 0x40528018 = 0x3 and NBTP 0x4052801C = 0x02000A03, take LPSC 8 to SwRstDisable and back to Enable (MDCTL8 0x42000A20 = 0 then 3, PTCMD 0x42000120 = 0x1 each time) and read NBTP: 0x06000A03 is the model
 * HW-VERIFY(mcan): LPSC 38 resets MCAN4-9 and LPSC 39 MCAN10-17 as LPSC 34-37 reset MCAN0-3; TI: Table 5-11 puts MCAN4-9 under LPSC 38 and MCAN10-17 under LPSC 39, Table 5-28 lists module resets only for MAIN_MCANSS_0-3; check: with LPSC 38 in Enable write MCAN4's CCCR 0x02741018 = 0x3 and NBTP 0x0274101C = 0x02000A03, take LPSC 38 to SwRstDisable and back to Enable (MDCTL_38 0x00400A98 = 0 then 3, PTCMD 0x00400120 = 0x2 each time) and read NBTP: 0x06000A03 (its reset value) is the model
 */
static void ti_j784s4_mcan_lpsc_rst(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;
    int first = n < 4 ? n : n == 4 ? 4 : n == 5 ? 10 :
                TI_J784S4_MCAN_MAIN_NUM + n - 6;    /* 6, 7: MCU_MCAN0/1 */
    int last = n < 4 || n > 5 ? first : n == 4 ? 9 :
               TI_J784S4_MCAN_MAIN_NUM - 1;

    if (!level) {
        return;
    }
    for (int i = first; i <= last; i++) {
        ti_mcanss_module_reset(&s->mcan[i]);
    }
}

static bool ti_j784s4_mcan_resets(TIJ784S4State *s, Error **errp)
{
    for (int k = 0; k < 6; k++) {
        g_autofree char *what = g_strdup_printf("mcan-lpsc%d", k);

        if (!ti_j784s4_irq_add_sink(s, DEVICE(&s->main_psc), "lpsc-rst",
                                    J784S4_MCAN0_LPSC + k,
                                    qemu_allocate_irq(ti_j784s4_mcan_lpsc_rst,
                                                      s, k),
                                    what, errp)) {
            return false;
        }
    }
    for (int k = 6; k < 8; k++) {
        g_autofree char *what = g_strdup_printf("mcu-mcan-lpsc%d", k - 6);

        if (!ti_j784s4_irq_add_sink(s, DEVICE(&s->wkup_psc), "lpsc-rst",
                                    J784S4_MCU_MCAN0_LPSC + k - 6,
                                    qemu_allocate_irq(ti_j784s4_mcan_lpsc_rst,
                                                      s, k),
                                    what, errp)) {
            return false;
        }
    }
    return true;
}

static void ti_j784s4_clkstop(TIJ784S4State *s)
{
    for (int i = 0; i < TI_J784S4_MCAN_MAIN_NUM; i++) {
        unsigned lpsc = i < 4 ? J784S4_MCAN0_LPSC + i :
                        i < 10 ? J784S4_MCAN0_LPSC + 4 :
                        J784S4_MCAN0_LPSC + 5;

        ti_j784s4_clkstop_wire(s, lpsc, DEVICE(&s->mcan[i]));
    }
    for (int i = 0; i < 8; i++) {
        ti_j784s4_clkstop_wire(s, J784S4_MCSPI0_3_LPSC + i / 4,
                               s->mcspi[i]);
    }
    for (int i = 0; i < TI_J784S4_MAIN_UART_NUM; i++) {
        unsigned lpsc = J784S4_UART0_LPSC + (i < 2 ? 0 : i < 4 ? 1 : 2);

        ti_j784s4_clkstop_wire(s, lpsc, DEVICE(&s->main_uart[i]));
    }
    for (int i = 1; i <= 6; i++) {          /* s->i2c[1-6]: main_i2c1-6 */
        ti_j784s4_clkstop_wire(s, J784S4_I2C1_LPSC + (i - 1) / 3,
                               s->i2c[i]);
    }
    for (int i = 0; i < TI_J784S4_MCASP_NUM; i++) {
        ti_j784s4_clkstop_wire(s, J784S4_MCASP_LPSC, DEVICE(&s->mcasp[i]));
    }
}

/*
 * Mailbox clusters and the hardware spinlock (MAIN NAVSS). Cluster k of
 * mailbox0 is at 0x31f80000 + 0x1000 k, of mailbox1 at 0x31f90000 +
 * 0x1000 k (TI's dtb, reg size 0x200). Mailbox ids for the trace events:
 * 0-11 = mailbox0, 12-23 = mailbox1.
 */
#define J784S4_MAILBOX0_BASE        0x31f80000ULL
#define J784S4_MAILBOX1_BASE        0x31f90000ULL
#define J784S4_MAILBOX_STRIDE       0x1000ULL
#define J784S4_MAILBOX_USERS        4
#define J784S4_MAILBOX_FIFOS        16
#define J784S4_HWSPINLOCK_BASE      0x30e00000ULL
#define J784S4_DMPAC_CTSET_BASE     0x0f420000ULL
/* CODEC0, CODEC1 write limiters, then their read limiters (codec_bwlim[]) */
static const hwaddr j784s4_codec_bwlim_base[4] = {
    0x48001000ULL, 0x4800f000ULL, 0x48000000ULL, 0x4800e000ULL,
};
#define J784S4_DMPAC_DOF_MMR_BASE   0x0f480000ULL
#define J784S4_DMPAC_DOF_RAM_BASE   0x0f4c0000ULL
#define J784S4_DMPAC_SDE_BASE       0x0f500000ULL
#define J784S4_DMPAC_SDE_RAM_BASE   0x0f540000ULL
#define J784S4_DMPAC_DRU_BASE       0x0f600000ULL
/*
 * First PSI-L destination thread of the VPAC / DMPAC UTCs (TRM Table
 * 5-71: VPAC/DMPAC 4820h-48FFh; csl_psilcfg_thread_map.h
 * CSL_PSILCFG_NAVSS_MAIN_VPAC_DMPAC_PSILD_THREAD_OFFSET)
 */
#define J784S4_PSIL_VPAC_DMPAC      0xc820

static bool ti_j784s4_realize_mailbox(TIMailboxState *mb, unsigned id,
                                      hwaddr base, Error **errp)
{
    DeviceState *dev = DEVICE(mb);

    qdev_prop_set_uint32(dev, "revision", TI_MAILBOX_REVISION_J784S4);
    qdev_prop_set_uint8(dev, "num-users", J784S4_MAILBOX_USERS);
    qdev_prop_set_uint8(dev, "num-fifos", J784S4_MAILBOX_FIFOS);
    qdev_prop_set_uint8(dev, "fifo-depth", 4);
    qdev_prop_set_uint8(dev, "mailbox-id", id);
    if (!sysbus_realize(SYS_BUS_DEVICE(mb), errp)) {
        return false;
    }
    memory_region_add_subregion(get_system_memory(), base,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(mb), 0));
    return true;
}

/*
 * The aliases of a mailbox cluster at @base (register workbook, sheets
 * NAVSS0_MAILBOX_k and MAILBOX1_k: NAVSS_MAILBOX_k_ALIAS64K_MAILBOX0_CFG_REGSk
 * at 0x4A1F800000 + 0x10000 k, mailbox_ALIAS64K_MAILBOX1_CFG_REGSk at
 * 0x4A1F900000 + 0x10000 k, the VIRT_ALIAS_0-15 copies at 0x4B01F80000 /
 * 0x4B01F90000 + 0x10000000 n + 0x1000 k, each with REVISION 66FCA100h and
 * the cluster's registers): the same registers, as for the INTAs; the
 * 64K alias puts each 4 KB page of 0x30000000.. at 0x4A00000000 + 16 x
 * its offset.
 */
static void ti_j784s4_mailbox_aliases(TIJ784S4State *s, TIMailboxState *mb,
                                      hwaddr base, const char *name)
{
    MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(mb), 0);
    MemoryRegion *a = g_new0(MemoryRegion, 1);
    g_autofree char *an = g_strdup_printf("%s-alias64k", name);

    memory_region_init_alias(a, OBJECT(s), an, mr, 0, memory_region_size(mr));
    memory_region_add_subregion_overlap(get_system_memory(),
                                        0x4a00000000ULL +
                                        16 * (base - 0x30000000), a, 1);
    ti_j784s4_navss_virt_alias(s, mr, base, name);
}

/*
 * main_cpts, NAVSS0_CPTS_0 (TRM Table 2-1 0x310D0000, 1 KB; register sheet
 * 165, NAVSS0_CPTS_0): IDVER 4E8A010C, TS_CONFIG 2007h (FIFO 0x20,
 * NUM_GENF 7: the sheet is followed, TRM 11.1.1.1 and 11.1.2.8 say six
 * GENF), one ESTF, CONTROL bits 17:16. EVNT_PEND to NAVSS router input 391.
 * RCLK: TISCI device 282 clock 0 (DEV_NAVSS0_CPTS_0_RCLK), a mux whose
 * first parent is MAIN_PLL3 HSDIVOUT1 (250 MHz: TISCI pll_data
 * 2500000000 / HSDIV1 10); the engine's output when it gives a rate, else
 * rclk-hz 250 MHz.
 */
static bool j784s4_realize_main_cpts(TIJ784S4State *s, Error **errp)
{
    DeviceState *d = qdev_new(TYPE_TI_K3_CPTS);
    SysBusDevice *sbd = SYS_BUS_DEVICE(d);

    qdev_prop_set_uint32(d, "idver", 0x4e8a010c);
    qdev_prop_set_uint32(d, "ts-config", 0x2007);
    qdev_prop_set_uint32(d, "num-genf", 7);
    qdev_prop_set_uint32(d, "num-estf", 1);
    qdev_prop_set_uint32(d, "fifo-depth", 0x20);
    qdev_prop_set_bit(d, "genf-clr", true);
    qdev_prop_set_uint64(d, "rclk-hz", 250000000);
    qdev_connect_clock_in(d, "rclk",
                          qdev_get_clock_out(DEVICE(&s->dmsc),
                                             "clk-out-282-0"));
    object_property_add_child(OBJECT(s), "main_cpts", OBJECT(d));
    if (!sysbus_realize_and_unref(sbd, errp)) {
        return false;
    }
    s->main_cpts = d;
    memory_region_add_subregion(get_system_memory(), 0x310d0000ULL,
                                sysbus_mmio_get_region(sbd, 0));
    /*
     * NAVSS0_VIRT_ALIAS_0-15_CPTS0_S_VBUSP_CPTS_VBUSP at 0x4B010D0000 +
     * 0x10000000 n (TRM memory map l.1391-2857; sheet 166's VIRT_ALIAS
     * rows: the same registers and resets): the same CPTS.
     */
    ti_j784s4_navss_virt_alias(s, sysbus_mmio_get_region(sbd, 0),
                               0x310d0000ULL, "main_cpts");
    sysbus_connect_irq(sbd, 0, ti_j784s4_intr_input(s, TI_J784S4_INTR_NAVSS,
                                                    391));
    return true;
}

/*
 * NAVSS0_PVU_0 and _1 (hw/misc/ti-k3-pvu.c; TRM SPRUJ52E 8.3): the
 * configuration windows of TRM Table 2-1 (03-2-memory-maps.md
 * 2.1-memory-map.part04 l.130-133, 201-202): IO_PVUx_CFG_MMRS
 * 0x30F80000 / 0x30F81000 (4 KB), IO_PVUx_CFG_TLBIF_TLB 0x36000000 /
 * 0x36040000 (256 KB), PVU0_SRC_TOG_CFG 0x30F90000 and PVU0_CFG_TOG_CFG
 * 0x30F91000 (1 KB, PVU0 only); ALIAS64K_IO_PVUx_CFG_TLBIF_TLB
 * 0x4A60000000 / 0x4A60400000 (4 MB, sheets 198/199); and the
 * NAVSS0_VIRT_ALIAS_0-15 copies of all five windows at 0x4B00000000 +
 * 0x10000000 n + (address - 0x30000000) (memory map l.1364-2921: e.g.
 * NAVSS0_VIRT_ALIAS_5_IO_PVU0_CFG_MMRS 0x4B50F80000,
 * _5_IO_PVU1_CFG_TLBIF_TLB 0x4B56040000): the same registers. They sit
 * above the stub blocks of these windows (UNIMP_PRIO_BLOCK), which stay
 * for the capture tables. HEADER0.SRC_ID 16 / 17 (Table 5-85). EXP_INTR:
 * PVU0 -> NAVSS0_INTR_ROUTER_0 input 489, PVU1 -> 488 (appendix
 * J784S4_Appendix_Public_20250628 sheet 2). The VPAC LDCs' reads reach
 * them when their CBASS_AC_NONSAFE0 QoS map gives ATYPE 1
 * (j784s4_ldc_read()), the R5F cores' accesses when their QoS maps do
 * (j784s4_r5_gate_rw()); no other master does (ti-k3-pvu.c). The gaskets'
 * error lines go to ESM0: j784s4_pvu_esm().
 */
static bool j784s4_realize_pvu(TIJ784S4State *s, Error **errp)
{
    static const struct {
        hwaddr mmrs, tlb, tlb64k, tog[2];
        uint8_t src_id;
        unsigned irq;
    } pvu[2] = {
        { 0x30f80000ULL, 0x36000000ULL, 0x4a60000000ULL,
          { 0x30f90000ULL, 0x30f91000ULL }, 16, 489 },
        { 0x30f81000ULL, 0x36040000ULL, 0x4a60400000ULL, { 0, 0 }, 17, 488 },
    };

    for (int i = 0; i < 2; i++) {
        DeviceState *d = qdev_new(TYPE_TI_K3_PVU);
        SysBusDevice *sbd = SYS_BUS_DEVICE(d);
        g_autofree char *name = g_strdup_printf("pvu%d", i);
        bool tog = pvu[i].tog[0] != 0;

        qdev_prop_set_uint8(d, "src-id", pvu[i].src_id);
        qdev_prop_set_bit(d, "has-tog", tog);
        object_property_add_child(OBJECT(s), name, OBJECT(d));
        if (!sysbus_realize_and_unref(sbd, errp)) {
            return false;
        }
        s->pvu[i] = d;
        sysbus_mmio_map(sbd, 0, pvu[i].mmrs);
        sysbus_mmio_map(sbd, 1, pvu[i].tlb);
        sysbus_mmio_map(sbd, 2, pvu[i].tlb64k);
        for (int r = 0; r < 2; r++) {
            g_autofree char *n = g_strdup_printf("%s-mmio%d", name, r);

            ti_j784s4_navss_virt_alias(s, sysbus_mmio_get_region(sbd, r),
                                       r ? pvu[i].tlb : pvu[i].mmrs, n);
        }
        for (int t = 0; tog && t < 2; t++) {
            g_autofree char *n = g_strdup_printf("%s-mmio%d", name, 3 + t);

            sysbus_mmio_map(sbd, 3 + t, pvu[i].tog[t]);
            ti_j784s4_navss_virt_alias(s, sysbus_mmio_get_region(sbd, 3 + t),
                                       pvu[i].tog[t], n);
        }
        sysbus_connect_irq(sbd, 0,
                           ti_j784s4_intr_input(s, TI_J784S4_INTR_NAVSS,
                                                pvu[i].irq));
    }
    return true;
}

/*
 * PVU0's gasket errors (appendix J784S4_Appendix_Public_20250628 sheets
 * 1/2): NAVSS0_VIRTSS_VIRTSS_FFI_PVU0_SRC_TRANS_ERR_LVL to ESM0 level event
 * 409, ..._PVU0_CFG_TRANS_ERR_LVL to 408 (ti-k3-pvu sysbus IRQs 1 and 2).
 * ..._PVU0_DST_TIMED_OUT (ESM0 391) is not driven: nothing times out in
 * QEMU. After ti_j784s4_realize_esm().
 */
static bool j784s4_pvu_esm(TIJ784S4State *s, Error **errp)
{
    DeviceState *esm = s->esm[TI_J784S4_ESM_MAIN];

    if (!s->pvu[0] || !esm) {
        return true;
    }
    sysbus_connect_irq(SYS_BUS_DEVICE(s->pvu[0]), 1,
                       qdev_get_gpio_in(esm, 409));
    sysbus_connect_irq(SYS_BUS_DEVICE(s->pvu[0]), 2,
                       qdev_get_gpio_in(esm, 408));
    return true;
}

/*
 * A C71SS DRU channel's output event (DRU_CHOES0_j EVT_NUM, TRM 10.4.3.4:
 * a PSI-L global event): routed as a UDMAP channel's outbound event.
 */
static void ti_j784s4_c7x_dru_etl(void *opaque, uint32_t gevt)
{
    if (!ti_j784s4_udmap_etl(opaque, gevt)) {
        qemu_log_mask(LOG_GUEST_ERROR, "j784s4: C71SS DRU event %u is in no "
                      "INTA's source event range\n", gevt);
    }
}

/*
 * C71SS0-3 (docs/j784s4/blocks/c7x/model.md): L2 and L1D RAM in each
 * core's 16 MB
 * window COMPUTE_CLUSTERHP0_CPU4-7 (SPRUJ52E Table 2-1, 0x64000000 +
 * 16 MB k), over the "C71_k" bus window; the stand-in on the mailbox
 * queues of TI's DT (k3-j784s4-j742s2-evm-common.dtsi, k3-j784s4-evm.dts:
 * c71_0/1 on mailbox0_cluster4, c71_2/3 on mailbox0_cluster5, A72 reads
 * queue 0 or 2, writes queue 1 or 3). No C7x code runs.
 */
static bool ti_j784s4_realize_c7x(TIJ784S4State *s, Error **errp)
{
    /*
     * J742S2 and TDA4xP: C71SS0-2 (no C71_3: Linux k3-j742s2 dtsi,
     * SPRSPB4C and SPRSP79D Table 4-1 "Tri Core")
     * HW-VERIFY(c7x): on TDA4VP88 the C7x/MMA that is missing is C71SS3 (the fourth, 0x67000000 window; DEVICE_FEATURE1 bit 19 C71_CORE3 clear), C71SS0-2 present; TI: SPRSP79D Table 4-1 gives TDA4VP88 C7x and MMA "Tri Core" without naming the instance (TRM 5.1.2.13 says that DEVICE_FEATUREx and FEATURE_STATx show whether a module is enabled; that they are its only mark is our inference); the J742S2 data sheet and TI's k3-j742s2 dtsi drop C71_3 for its "Tri Core"; check: on a TDA4VP88 board U-Boot md.l 0x43000064 1: bits 19:16 read 0111b if C71SS3 is the one off
     */
    int n = ti_j784s4_c7x_num(s);

    for (int k = 0; k < n; k++) {
        SysBusDevice *sbd = SYS_BUS_DEVICE(&s->c7x[k]);
        hwaddr win = 0x64000000ULL + k * 0x1000000ULL;

        qdev_prop_set_uint8(DEVICE(sbd), "core", k);
        if (!sysbus_realize(sbd, errp)) {
            return false;
        }
        memory_region_add_subregion(get_system_memory(),
                                    win + TI_J784S4_C7X_L2_OFF,
                                    sysbus_mmio_get_region(sbd, 0));
        memory_region_add_subregion(get_system_memory(),
                                    win + TI_J784S4_C7X_L1D_OFF,
                                    sysbus_mmio_get_region(sbd, 1));
        /* C71SS MMR stub over the C7X_AW4_7_SRAM unimplemented window */
        memory_region_add_subregion(get_system_memory(),
                                    TI_J784S4_C71SS_MMR_BASE +
                                    k * 0x1000000ULL,
                                    sysbus_mmio_get_region(sbd, 2));
        ti_j784s4_c7x_connect(&s->c7x[k], &s->mailbox0[4 + k / 2],
                              (k % 2) * 2 + 1, (k % 2) * 2);
        ti_dmsc_set_c7x_hook(&s->dmsc, k, ti_j784s4_c7x_dev_state,
                             &s->c7x[k]);
        ti_dmsc_set_c7x_status_hook(&s->dmsc, k, ti_j784s4_c7x_status,
                                    &s->c7x[k]);
        ti_j784s4_c7x_set_dru_event(&s->c7x[k], ti_j784s4_c7x_dru_etl, s);
    }
    return true;
}

static bool ti_j784s4_realize_ipc(TIJ784S4State *s, Error **errp)
{
    for (int k = 0; k < TI_J784S4_MBOX_CLUSTERS; k++) {
        g_autofree char *n0 = g_strdup_printf("mailbox0-cluster%d", k);
        g_autofree char *n1 = g_strdup_printf("mailbox1-cluster%d", k);
        hwaddr off = J784S4_MAILBOX_STRIDE * k;

        if (!ti_j784s4_realize_mailbox(&s->mailbox0[k], k,
                                       J784S4_MAILBOX0_BASE +
                                       k * J784S4_MAILBOX_STRIDE, errp) ||
            !ti_j784s4_realize_mailbox(&s->mailbox1[k],
                                       TI_J784S4_MBOX_CLUSTERS + k,
                                       J784S4_MAILBOX1_BASE +
                                       k * J784S4_MAILBOX_STRIDE, errp)) {
            return false;
        }
        ti_j784s4_mailbox_aliases(s, &s->mailbox0[k],
                                  J784S4_MAILBOX0_BASE + off, n0);
        ti_j784s4_mailbox_aliases(s, &s->mailbox1[k],
                                  J784S4_MAILBOX1_BASE + off, n1);
    }
    /*
     * User u's interrupt is sysbus IRQ u of each cluster k, wired to
     * NAVSS0_INTR_0 input 436 - 4k + u (mailbox0) or 484 - 4k + u
     * (mailbox1): TISCI 12.02.03 interrupt_cfg, dev 283. The routers are
     * realized before this (ti_j784s4_realize_intr()).
     */
    for (int k = 0; k < TI_J784S4_MBOX_CLUSTERS; k++) {
        for (int u = 0; u < J784S4_MAILBOX_USERS; u++) {
            sysbus_connect_irq(SYS_BUS_DEVICE(&s->mailbox0[k]), u,
                               ti_j784s4_intr_input(s, TI_J784S4_INTR_NAVSS,
                                                    436 - 4 * k + u));
            sysbus_connect_irq(SYS_BUS_DEVICE(&s->mailbox1[k]), u,
                               ti_j784s4_intr_input(s, TI_J784S4_INTR_NAVSS,
                                                    484 - 4 * k + u));
        }
    }
    if (!j784s4_realize_main_cpts(s, errp)) {
        return false;
    }
    if (!j784s4_realize_pvu(s, errp)) {
        return false;
    }

    /*
     * McASP0-4 CFG ports (TRM SPRUJ52E Table 2-1 MCASPn_CFG, 8 KiB at
     * 0x02B00000 + 0x10000 n) and DATA ports (MCASPn_DMA, 4 KiB at
     * 0x02B08000 + 0x10000 n, the PDMA's data FIFO address of Tables
     * 10-216/10-217; TI's dtb reg "dat"), above the "mcasp%u" block.
     * Interrupts: tx GIC SPI 544 + 2 n, rx 545 + 2 n (TI's dtb, LEVEL_HIGH).
     * DMA requests: MCASPn_XMIT_DMA_EVENT_REQ_0 to PDMA_MCASP_G0 Tx
     * channel n ("dma-req-tx" n, thread 0xc400 + n), REC to Rx channel n
     * ("dma-req" n, 0x4400 + n), Tables 10-216/10-217 (McASP0-2; 3 and 4
     * as k3-psil-j784s4.c, HW-VERIFY at j784s4_pdma[]).
     */
    DeviceState *mcasp_pdma = DEVICE(object_resolve_path_component(
                                         OBJECT(s), "pdma-mcasp-g0"));

    for (int i = 0; i < TI_J784S4_MCASP_NUM; i++) {
        SysBusDevice *sbd = SYS_BUS_DEVICE(&s->mcasp[i]);

        qdev_prop_set_uint32(DEVICE(sbd), "id", i);
        if (!sysbus_realize(sbd, errp)) {
            return false;
        }
        memory_region_add_subregion(get_system_memory(),
                                    J784S4_MCASP_BASE + i * 0x10000ULL,
                                    sysbus_mmio_get_region(sbd, 0));
        memory_region_add_subregion(get_system_memory(),
                                    J784S4_MCASP_BASE + i * 0x10000ULL +
                                    TI_MCASP_DAT_OFFSET,
                                    sysbus_mmio_get_region(sbd, 1));
        qdev_connect_gpio_out_named(DEVICE(sbd), "dma-tx", 0,
            qdev_get_gpio_in_named(mcasp_pdma, "dma-req-tx", i));
        qdev_connect_gpio_out_named(DEVICE(sbd), "dma-rx", 0,
            qdev_get_gpio_in_named(mcasp_pdma, "dma-req", i));
        /*
         * AFSR / AFSX "pin-out" 31 / 28 go to j784s4_mcasp_fs_out() (wired
         * in ti_j784s4_realize_atl()): the ATL word select muxes and the
         * MCASPn_CTRL AXR14/15 muxes.
         */
        sysbus_connect_irq(sbd, 0, qdev_get_gpio_in(DEVICE(&s->gic),
                                                    J784S4_MCASP_SPI + 2 * i));
        sysbus_connect_irq(sbd, 1, qdev_get_gpio_in(DEVICE(&s->gic),
                                                    J784S4_MCASP_SPI + 2 * i +
                                                    1));
    }

    if (!sysbus_realize(SYS_BUS_DEVICE(&s->hwspinlock), errp)) {
        return false;
    }
    memory_region_add_subregion(get_system_memory(), J784S4_HWSPINLOCK_BASE,
                                sysbus_mmio_get_region(
                                    SYS_BUS_DEVICE(&s->hwspinlock), 0));
    /*
     * NAVSS0_SPINLOCK_0's VIRT_ALIAS_0-15 views (register workbook sheet
     * 204_NAVSS0_SPINLOCK_0: VIRT_ALIAS_n_SPINLOCK0_CFG_* at 0x4B00E00000 +
     * 0x10000000 n, REVISION 66FA6100h, SYSTATUS 8000000h, LOCK_REG_j at
     * 0x800 + 4j, the main view's registers and resets; TRM memory map
     * NAVSS0_VIRT_ALIAS_n_SPINLOCK0_CFG): aliases of the same 256 locks, as
     * the mailboxes' and INTAs' views. No ALIAS64K view in TI's map.
     * HW-VERIFY(dma): a VIRT_ALIAS_n view of NAVSS0_SPINLOCK_0 takes and frees the same locks as the main view at 0x30E00000; TI: the workbook lists the sixteen views with the same registers and resets, silent on shared state; check: on a board read LOCK_REG_7 at 0x4B00E0081C (0: taken now), then 0x30E0081C reads 1; write 0 at 0x4B30E0081C and SYSTATUS at 0x30E00014 has IN_USE0 (bit 0) clear, with no other lock 0-31 held (lock 7 free to begin with)
     */
    ti_j784s4_navss_virt_alias(s, sysbus_mmio_get_region(
                                   SYS_BUS_DEVICE(&s->hwspinlock), 0),
                               J784S4_HWSPINLOCK_BASE, "hwspinlock");

    if (!sysbus_realize(SYS_BUS_DEVICE(&s->dmpac_ctset), errp)) {
        return false;
    }
    memory_region_add_subregion(get_system_memory(), J784S4_DMPAC_CTSET_BASE,
                                sysbus_mmio_get_region(
                                    SYS_BUS_DEVICE(&s->dmpac_ctset), 0));
    for (int i = 0; i < ARRAY_SIZE(s->codec_bwlim); i++) {
        qdev_prop_set_bit(DEVICE(&s->codec_bwlim[i]), "read", i >= 2);
        if (!sysbus_realize(SYS_BUS_DEVICE(&s->codec_bwlim[i]), errp)) {
            return false;
        }
        memory_region_add_subregion(get_system_memory(),
                                    j784s4_codec_bwlim_base[i],
                                    sysbus_mmio_get_region(
                                        SYS_BUS_DEVICE(&s->codec_bwlim[i]),
                                        0));
    }

    /*
     * DMPAC0_DOF_0: its INTD outputs are wired in
     * ti_j784s4_realize_dmpac_intd(); its HTS start input is not
     * connected (the DMPAC HTS model has no start outputs).
     */
    if (!sysbus_realize(SYS_BUS_DEVICE(&s->dmpac_dof), errp)) {
        return false;
    }
    memory_region_add_subregion(get_system_memory(), J784S4_DMPAC_DOF_MMR_BASE,
                                sysbus_mmio_get_region(
                                    SYS_BUS_DEVICE(&s->dmpac_dof), 0));
    memory_region_add_subregion(get_system_memory(), J784S4_DMPAC_DOF_RAM_BASE,
                                sysbus_mmio_get_region(
                                    SYS_BUS_DEVICE(&s->dmpac_dof), 1));

    /*
     * DMPAC0_SDE_0 (ti-k3-dmpac-sde): MMR at 0x0F500000, memory view at
     * 0x0F540000 (TRM 2.1), over the register stub. Its "intr" outputs
     * (BLK_DONE, FRAME_DONE, READ_ERROR, WRITE_ERROR) go to DMPAC0_INTD_0
     * IP_INTR_IN_16..19 (wired in ti_j784s4_realize_dmpac_intd()) and
     * its "hts-init" / "hts-tstart" inputs come from the HTS through
     * the DMPAC top block (ti_j784s4_realize_dmpac_foco()).
     */
    if (!sysbus_realize(SYS_BUS_DEVICE(&s->dmpac_sde), errp)) {
        return false;
    }
    memory_region_add_subregion(get_system_memory(), J784S4_DMPAC_SDE_BASE,
                                sysbus_mmio_get_region(
                                    SYS_BUS_DEVICE(&s->dmpac_sde), 0));
    memory_region_add_subregion(get_system_memory(),
                                J784S4_DMPAC_SDE_RAM_BASE,
                                sysbus_mmio_get_region(
                                    SYS_BUS_DEVICE(&s->dmpac_sde), 1));

    /*
     * DMPAC0_DRU_0, the DMPAC's UTC (ti-k3-dru; register workbook sheet
     * 87_DMPAC0_DRU_0, TRM 2.1 DMPAC0_DRU_UTC_DMPAC0_DRU_MMR_CFG_DRU_DRU*
     * 0x0F600000-0x0F6FFFFF: DRU, SET, QUEUE, CHNRT, CHRT, CHATOMIC, CAUSE
     * at DRU0's offsets; no MMU and no CHCORE region). Its COMPLETE,
     * ERROR, LOCAL_OUT events and PROT_ERR go to DMPAC0_INTD_0 (wired in
     * ti_j784s4_realize_dmpac_intd()); a channel's CHOES0 global event
     * takes DRU0's route. Its TRs come from the main UDMA's external
     * channels over PSI-L (CHAN_TYPE_OWNER 1): its channel n is PSI-L
     * destination thread C8E0h + n (TRM Table 5-71 gives VPAC/DMPAC
     * 4820h-48FFh; TI's PDK csl_psilcfg_thread_map.h the split:
     * DMPAC_TC0_CC 48E0h, 32 threads), so echan k reaches it when GCFG
     * UTC_CTRL + k lands there.
     * HW-VERIFY(dmpac): DMPAC0_DRU_0 has no PRI_MASK0 (+40h), MMU (+A000h) or CHCORE submission sets (+A0000h): they read 0 and a write is dropped; its CHATOMIC_DEBUG ATOMIC_SUBMIT_CURR_TR words (+80000h + 100h c) read the channel's head TR and a write there is dropped too, no address error; TI: sheet 87 and the TRM map list none of the first three, sheet 87 gives the CURR_TR fields as R and Table 10-236 no atomic direct submission for the DMPAC DRU, silent on what a write there does; check: on a board read 0x0F600040 and 0x0F6A0000, then write 0x0F600040 = 1 and read it again, and write 0x0F680000 = 1 (0 read back, no fault, means the model is right)
     * HW-VERIFY(dmpac): DMPAC0_DRU_0 has 32 channels at DRU0's 0x100 stride (CHNRT 0x0F640000 + 0x100 c, CHRT 0x0F660000 + 0x100 c); TI: the register sheet gives no count or stride, the appendix gives COMPLETE/ERROR/LOCAL_OUT_EVENT_OUT_0-31 into DMPAC0_INTD_0 and the TRM map regions of DRU0's layout; check: on a board with DMPAC0's LPSC on, write 0x80000 (CHAN_TYPE_OWNER) to 0x0F641F00 (CHNRT CFG of channel 31), read it back (0x80000), and read 0x0F642000 (channel 32: 0 and the write ignored or faulting)
     */
    qdev_prop_set_string(DEVICE(&s->dmpac_dru), "name", "dmpac-dru");
    qdev_prop_set_uint64(DEVICE(&s->dmpac_dru), "pid", 0x662C0900ULL);
    qdev_prop_set_uint64(DEVICE(&s->dmpac_dru), "capabilities",
                         0x59000D0F00ULL);
    qdev_prop_set_uint32(DEVICE(&s->dmpac_dru), "num-queues", 5);
    qdev_prop_set_bit(DEVICE(&s->dmpac_dru), "cpu-submit", false);
    qdev_prop_set_bit(DEVICE(&s->dmpac_dru), "forced-teardown", false);
    object_property_set_link(OBJECT(&s->dmpac_dru), "udmap",
                             OBJECT(&s->main_udmap), &error_abort);
    qdev_prop_set_uint32(DEVICE(&s->dmpac_dru), "psil-thread",
                         J784S4_PSIL_VPAC_DMPAC + 0xc0);
    if (!sysbus_realize(SYS_BUS_DEVICE(&s->dmpac_dru), errp)) {
        return false;
    }
    memory_region_add_subregion(get_system_memory(), J784S4_DMPAC_DRU_BASE,
                                sysbus_mmio_get_region(
                                    SYS_BUS_DEVICE(&s->dmpac_dru), 0));
    ti_k3_dru_set_event_route(&s->dmpac_dru, ti_j784s4_dru_event, s);
    return true;
}

/*
 * The MCANs' DMA requests to the PDMAs' inputs, trigger type "Pulse"
 * (TRM SPRUJ52E 10.3.2; the appendix's 001/002-interrupts CSVs agree):
 * - MCANn (n 0-17) to PDMA_MCAN (PDMA5): TX_DMA_OUT_k ("tx-dma" k) to Tx
 *   channel 0x8000 + 3n + k (Table 10-214), FE_OUT_k ("fe" k) to Rx
 *   channel 3n + k (Table 10-215);
 * - MCU_MCAN0 to MCU_PDMA_MISC_G0 (MCU_PDMA0): Tx 0x8004 + k, Rx 4 + k
 *   (Tables 10-207/10-208);
 * - MCU_MCAN1 to MCU_PDMA_MISC_G2 (MCU_PDMA2): Tx 0x8001 + k, Rx 1 + k
 *   (Tables 10-211/10-212).
 * A PDMA's Rx channel c is its "dma-req" c, Tx channel 0x8000 + c its
 * "dma-req-tx" c. The PDMA counts the pulses (DEBUG_2 EVENTCNT, the Rx
 * pins' code on the channel it names, Table 10-155) and moves the MCAN
 * buffers (hw/dma/ti-k3-pdma.c, MCAN mode).
 * HW-VERIFY(mcan): an MCAN mode PDMA channel counts each MCAN pulse as one DMA event in its 2-bit event counter, shown in DEBUG_2 EVENTCNT, like an X-Y channel's request, and only while its RT_ENABLE.ENABLE is set; TI: SPRUJ52E 10.3.1.2.5.3.2 "will remain idle until a pulse is detected on the associated input DMA request event pin", 10.3.1.2.3.2 "a 2-bit counter per event input", Table 10-206 PAUSE "continues to accept and count DMA events", silent on EVENTCNT for MCAN mode channels; check: MCU_MCAN0 with a filter element SFEC 7, ID 5, SFID2[8:6] = 2 (FE1), MCU_PDMA0 Rx thread 0x7105 with word 0x2 = 80000000h and word 0x408 = A0000000h (enabled, paused) through a PSILCFG proxy, receive one frame of ID 5, read word 0x403 bits 19:16 (expected 1)
 */
static void ti_j784s4_mcan_pdma(TIJ784S4State *s)
{
    for (int i = 0; i < TI_J784S4_MCAN_NUM; i++) {
        int j = i - TI_J784S4_MCAN_MAIN_NUM;
        const char *name = j < 0 ? "pdma-mcan" :
                           j == 0 ? "mcu-pdma-misc-g0" : "mcu-pdma-misc-g2";
        int ch = j < 0 ? 3 * i : j == 0 ? 4 : 1;
        DeviceState *pdma = DEVICE(object_resolve_path_component(OBJECT(s),
                                                                 name));

        for (int k = 0; k < 3; k++) {
            qdev_connect_gpio_out_named(DEVICE(&s->mcan[i]), "fe", k,
                qdev_get_gpio_in_named(pdma, "dma-req", ch + k));
            qdev_connect_gpio_out_named(DEVICE(&s->mcan[i]), "tx-dma", k,
                qdev_get_gpio_in_named(pdma, "dma-req-tx", ch + k));
        }
    }
}

/*
 * MCAN: 20 MCANSS + M_CAN, from TI's register
 * workbook sheet 156 and the appendix interrupt map. MAIN MCANn: wrapper
 * at 0x02700000 + n * 0x10000 (n 0-13; 8-13 are 0x02780000 on), 0x02680000
 * + (n - 14) * 0x10000 (n 14-17), core at +0x1000, message RAM at +0x8000;
 * MCU MCAN0/1: message RAM 0x40500000/0x40540000, wrapper +0x20000, core
 * +0x28000. ECC aggregators 0x02A78000 + n * 0x1000 (0-7), 0x02A40000 +
 * (n - 8) * 0x1000 (8-17), 0x40700000/0x40701000. int0, int1 and the
 * timestamp rollover go straight to the GIC (no router): INTID 156 + 3n
 * (0-7), 608 + 3(n - 8) (8-15), 816 + 3(n - 16) (16-17), 864/867 (MCU),
 * GIC SPI = INTID - 32; and to the R5 VIMs (ti_j784s4_mcan_vim(), after
 * the MAIN2MCU router's inputs). ECC_CORR/UNCORR_LVL_INT_0 to ESM0
 * events 312 + 2n (0-15), 140 + 2(n - 16) (16-17), MCU_ESM0 16 + 2k (TI
 * appendix 002-interrupts-outputs.csv, e.g. l.4320-4321 MCAN0, l.4950-4951
 * MCU_MCAN0). The filter event and TX DMA outputs ("fe" k, "tx-dma" k,
 * k 0-2, single pulses) go to the PDMAs' inputs (ti_j784s4_mcan_pdma()
 * below). TI's map (appendix 001/002-interrupts CSVs, TRM Tables 10-208,
 * 10-212, 10-214, 10-215; trigger type "Pulse"): MCANn (0-17) TX_DMA_OUT_k
 * to PDMA5 MCANSS_MAIN_n_TX_IN_k, Tx channel 0x8000 + 3n + k, and FE_OUT_k
 * to PDMA5 MCANSS_MAIN_n_FE_IN_k, Rx channel 3n + k; MCU_MCAN0 to
 * MCU_PDMA0 (MISC_G0) Tx channel 0x8004 + k, Rx channel 4 + k; MCU_MCAN1
 * to MCU_PDMA2 (MISC_G2) Tx channel 0x8001 + k, Rx channel 1 + k. Data
 * FIFOs: message RAM + 0x000/0x048/0x090 (Tx), + 0x900/0x990/0xA20 (Rx).
 * The PDMA input latches the rising edge (the pin is low again when the
 * pulse returns): hw/dma/ti-k3-pdma.c pdma_req_in(), "src-edge-mask".
 * cclk 80 MHz as the DMSC model answers for CCLK (TISCI clock 1).
 */
/*
 * The MCANs' interrupts to the R5 VIMs (TI appendix sheet 2,
 * 002-interrupts-outputs.csv; the same input on all six MAIN cores and on
 * both MCU cores), in the model's sysbus IRQ order MCANSS_MCAN_LVL_INT_OUT_0,
 * _OUT_1, MCANSS_EXT_TS_ROLLOVER_LVL_INT_OUT_0: R5FSSx_COREy_INTR_IN_n and
 * MCU_R5FSS0_COREy_INTR_IN_n (-1: no input). MCAN0-17 reach the MCU R5s
 * only through MAIN2MCU_LVL_INTRTR0 (ti_j784s4_mcan_router_inputs()).
 */
static const struct {
    int16_t main[3];
    int16_t mcu[3];
} j784s4_mcan_vim[TI_J784S4_MCAN_NUM] = {
    { { 120, 121, 122 }, { -1, -1, -1 } },  /* MCAN0 */
    { { 123, 124, 125 }, { -1, -1, -1 } },
    { { 126, 127, 128 }, { -1, -1, -1 } },
    { { 129, 130, 131 }, { -1, -1, -1 } },  /* MCAN3 */
    { { 192, 193, 194 }, { -1, -1, -1 } },  /* MCAN4 */
    { { 195, 196, 197 }, { -1, -1, -1 } },
    { { 198, 199, 200 }, { -1, -1, -1 } },
    { { 201, 202, 203 }, { -1, -1, -1 } },
    { { 204, 205, 206 }, { -1, -1, -1 } },  /* MCAN8 */
    { { 207, 208, 209 }, { -1, -1, -1 } },
    { { 210, 211, 212 }, { -1, -1, -1 } },
    { { 213, 214, 215 }, { -1, -1, -1 } },
    { { 216, 217, 218 }, { -1, -1, -1 } },
    { { 219, 220, 221 }, { -1, -1, -1 } },  /* MCAN13 */
    { { 20, 21, 22 },    { -1, -1, -1 } },  /* MCAN14 */
    { { 23, 24, 25 },    { -1, -1, -1 } },
    { { 26, 27, 28 },    { -1, -1, -1 } },  /* MCAN16 */
    { { 29, 30, 31 },    { -1, -1, -1 } },  /* MCAN17 */
    { { 374, 375, 376 }, { 0, 1, 4 } },     /* MCU_MCAN0 */
    { { 377, 378, 379 }, { 2, 3, 5 } },     /* MCU_MCAN1 */
};

static bool ti_j784s4_realize_mcan(TIJ784S4State *s, Error **errp)
{
    MemoryRegion *sysmem = get_system_memory();

    for (int i = 0; i < TI_J784S4_MCAN_NUM; i++) {
        SysBusDevice *sbd = SYS_BUS_DEVICE(&s->mcan[i]);
        hwaddr ss, core, mram, ecc;
        int intid;

        if (i < 14) {
            ss = 0x02700000ULL + i * 0x10000;
        } else if (i < TI_J784S4_MCAN_MAIN_NUM) {
            ss = 0x02680000ULL + (i - 14) * 0x10000;
        } else {
            ss = 0x40520000ULL + (i - TI_J784S4_MCAN_MAIN_NUM) * 0x40000;
        }
        if (i < TI_J784S4_MCAN_MAIN_NUM) {
            core = ss + 0x1000;
            mram = ss + 0x8000;
            ecc = i < 8 ? 0x02a78000ULL + i * 0x1000 :
                          0x02a40000ULL + (i - 8) * 0x1000;
            intid = i < 8 ? 156 + 3 * i : i < 16 ? 608 + 3 * (i - 8) :
                    816 + 3 * (i - 16);
        } else {
            core = ss + 0x8000;
            mram = ss - 0x20000;
            ecc = 0x40700000ULL + (i - TI_J784S4_MCAN_MAIN_NUM) * 0x1000;
            intid = 864 + 3 * (i - TI_J784S4_MCAN_MAIN_NUM);
        }
        if (s->mcan_bus[i] &&
            !object_property_set_link(OBJECT(sbd), "canbus",
                                      OBJECT(s->mcan_bus[i]), errp)) {
            return false;
        }
        if (!sysbus_realize(sbd, errp)) {
            return false;
        }
        memory_region_add_subregion(sysmem, ss,
            sysbus_mmio_get_region(sbd, TI_MCANSS_MMIO_SS));
        memory_region_add_subregion(sysmem, core,
            sysbus_mmio_get_region(sbd, TI_MCANSS_MMIO_CORE));
        memory_region_add_subregion(sysmem, mram,
            sysbus_mmio_get_region(sbd, TI_MCANSS_MMIO_MRAM));
        memory_region_add_subregion(sysmem, ecc,
            sysbus_mmio_get_region(sbd, TI_MCANSS_MMIO_ECC));
        for (int k = 0; k < 3; k++) {
            char what[32];

            sysbus_connect_irq(sbd, k, qdev_get_gpio_in(DEVICE(&s->gic),
                                                        intid - 32 + k));
            snprintf(what, sizeof(what), "mcan%d-out%d", i, k);
            if (!ti_j784s4_r5_vim_sinks(s, DEVICE(sbd),
                                        SYSBUS_DEVICE_GPIO_IRQ, k,
                                        j784s4_mcan_vim[i].mcu[k],
                                        j784s4_mcan_vim[i].main[k], what,
                                        errp)) {
                return false;
            }
        }
        for (int k = 0; k < 2; k++) {
            int ev = i < 16 ? 312 + 2 * i + k :
                     i < TI_J784S4_MCAN_MAIN_NUM ? 140 + 2 * (i - 16) + k :
                     16 + 2 * (i - TI_J784S4_MCAN_MAIN_NUM) + k;
            DeviceState *esm = s->esm[i < TI_J784S4_MCAN_MAIN_NUM ?
                                      TI_J784S4_ESM_MAIN : TI_J784S4_ESM_MCU];

            sysbus_connect_irq(sbd, TI_MCANSS_IRQ_ECC_CORR + k,
                               qdev_get_gpio_in(esm, ev));
        }
    }
    ti_j784s4_mcan_pdma(s);
    return true;
}

/*
 * The MCANs' int0, int1 and EXT_TS rollover to the R5 cores' VIMs (TI
 * appendix 002-interrupts-outputs.csv, MCANn / MCU_MCANn rows, e.g.
 * l.4320-4354 MCAN0, l.4950-4987 MCU_MCAN0): MAIN MCANn to every MAIN
 * R5 core's inputs V, V + 1, V + 2, V = 120 + 3n (0-3), 192 + 3(n - 4)
 * (4-13), 20 + 3(n - 14) (14-17); MCU_MCANk to the MAIN R5 cores' 374 +
 * 3k + 0-2 and to both MCU R5FSS0 cores' 2k (int0), 2k + 1 (int1), 4 + k
 * (rollover). Only the cores that are CPUs (r5f=).
 */
static bool ti_j784s4_mcan_vim(TIJ784S4State *s, Error **errp)
{
    char what[48];
    bool ok = true;

    for (int i = 0; ok && i < TI_J784S4_MCAN_NUM; i++) {
        bool mcu = i >= TI_J784S4_MCAN_MAIN_NUM;
        int j = i - TI_J784S4_MCAN_MAIN_NUM;
        int v = mcu ? 374 + 3 * j : i < 4 ? 120 + 3 * i :
                i < 14 ? 192 + 3 * (i - 4) : 20 + 3 * (i - 14);

        for (int c = 0; ok && c < s->r5f_num; c++) {
            for (int k = 0; ok && k < 3; k++) {
                int in;

                if (c >= 2) {
                    in = v + k;
                } else if (mcu) {
                    in = k < 2 ? 2 * j + k : 4 + j;
                } else {
                    continue;   /* MAIN MCANs don't reach the MCU R5s */
                }
                snprintf(what, sizeof(what), "%s-mcan%d-int%d-r5-%d",
                         mcu ? "mcu" : "main", mcu ? j : i, k, c);
                ok = ti_j784s4_irq_add_sink(s, DEVICE(&s->mcan[i]),
                                            SYSBUS_DEVICE_GPIO_IRQ, k,
                                            qdev_get_gpio_in(
                                                DEVICE(&s->r5[c].vim), in),
                                            what, errp);
            }
        }
    }
    return ok;
}

/*
 * PLL_CFG blocks and PSCs, used only by TI's R5 SPL (tiboot3=): it
 * programs clocks and power itself (U-Boot clk-k3-pll.c,
 * ti-power-domain.c), the A72s go through TISCI. Each PLL slot's CFG
 * reset value is from TI's register workbook (20250808), PLL_CFG MCU and
 * MAIN sheets: PLL type FRACF and its HSDIV_PRSNT bits; 0 = no PLL.
 */
#define J784S4_MCU_PLL_BASE         0x40d00000ULL
#define J784S4_MAIN_PLL_BASE        0x00680000ULL
#define J784S4_WKUP_PSC_BASE        0x42000000ULL
#define J784S4_MAIN_PSC_BASE        0x00400000ULL
#define J784S4_MAIN_PSC1_BASE       0x00420000ULL

static const uint32_t j784s4_mcu_pll_cfg[] = {
    0x00030801, 0x001f0801, 0x001f0801,
};

static const uint32_t j784s4_main_pll_cfg[] = {
    [0] = 0x01ff0801, [1] = 0x01ff0801, [2] = 0x00ff0801,
    [3] = 0x001f0801, [4] = 0x00070801, [5] = 0x00030801,
    [6] = 0x00010801, [7] = 0x00010801, [8] = 0x00010801,
    [9] = 0x00010801, [12] = 0x00010801, [14] = 0x00070801,
    [16] = 0x00030801, [17] = 0x00030801, [19] = 0x00030801,
    [25] = 0x00030801, [26] = 0x00010801, [27] = 0x00010801,
    [28] = 0x00010801,
};

/*
 * Every PLL starts where TI's system firmware leaves it after the PM
 * board configuration, for the board's HFOSC0 (TISCI 12.02.03
 * 5_soc_doc/j784s4/pll_data.html "PLL Defaults for J784S4 Device", one
 * table per HFOSC0 frequency; generated, ti-j784s4-pll-defaults.c.inc):
 * M, fractional M, M2 and HSDIV0-9 (0: NA). A choice for him (milestone
 * 18, now all 22 PLLs and every crystal): no firmware runs before the A72
 * software, so these are what it would find; with tiboot3= TI's R5 SPL
 * reprograms what it programs on silicon. HSDIVs the page's "PLL No
 * Reinit Defaults" table marks "No Reinit" (MAIN PLL0 HSDIV6) keep what
 * TI's ROM set: TRM SPRUJ52E 4.3.18.5, MAIN PLL0 "HSDIV6 - (5-1)".
 */
typedef struct J784S4PllDefault {
    bool mcu;
    uint8_t slot;
    uint16_t m;
    uint32_t frac;
    uint8_t m2;
    uint8_t hsdiv[10];
    uint16_t no_reinit;     /* bit n: HSDIVn "No Reinit" */
} J784S4PllDefault;

#include "ti-j784s4-pll-defaults.c.inc"

/* TRM SPRUJ52E 4.3.18.5: what TI's ROM leaves in the No Reinit HSDIVs */
/* HW-VERIFY(clk): after the PM board configuration every PLL holds TISCI's "PLL Defaults" M, FRAC, M2 and HSDIVs for the HFOSC0 the boot pins give, except the "No Reinit" outputs: MAIN_PLL0 HSDIV6 keeps the ROM's / 5 and the DDR PLLs' (MAIN 12, 26, 27, 28) HSDIV0 keeps the reset 0; the M, FRAC and M2 of MAIN PLL8, 9, 12, 26-28 are taken from the table all the same; TI: TISCI 12.02.03 5_soc_doc/j784s4/pll_data "PLL Defaults" and "PLL No Reinit Defaults" (MAIN_0 HSDIV6; MAIN_8, 9, 12, 26, 27, 28 CLKOUT and HSDIV0 "excluded from reinitializing when PM board configuration is received"), TRM SPRUJ52E 4.3.18.5 (ROM: MAIN PLL0 HSDIV6 = 5-1); what the No Reinit PLLs' M/FRAC/M2 hold is not said (the independent case pll/sysfw-defaults-19m2 expects the table everywhere); check: at the U-Boot prompt read FREQ_CTRL0/1, DIV_CTRL and HSDIV_CTRLk of each PLL (MAIN PLLn at 0x00680000 + n*0x1000 + 0x30/0x34/0x38/0x80+4k, MCU PLLn at 0x40D00000 + n*0x1000): MAIN PLL0 HSDIV_CTRL6 at 0x00680098 reads 0x8004 (/ 5) in the model; compare the ARM PLLs 0x00688030 and 0x00689030 and the DDR PLLs 0x0068C030/0x0068C080 with TI's table (the DDR ones show TI's DDR driver's values on a board) */
static uint8_t j784s4_pll_rom_hsdiv(bool mcu, uint8_t slot, unsigned h)
{
    return !mcu && slot == 0 && h == 6 ? 5 : 0;
}

/*
 * HFOSC0 from WKUP_DEVSTAT MCU_BOOTMODE[2:0] (TRM SPRUJ52E 4.3.18,
 * Table 4-3, workbook sheet 76): 19.2, 20, 24, 25, 26, 27 MHz; 6 and 7
 * are reserved (taken as 19.2 MHz, a choice).
 */
static const J784S4PllDefault *j784s4_pll_default_table(uint32_t bootmode,
                                                        unsigned *n)
{
    unsigned i = bootmode & 7;

    if (i >= ARRAY_SIZE(j784s4_pll_default_tables)) {
        i = 0;
    }
    *n = j784s4_pll_default_tables[i].num;
    return j784s4_pll_default_tables[i].plls;
}

static uint32_t ti_j784s4_hfosc0_hz(uint32_t mcu_bootmode)
{
    unsigned i = mcu_bootmode & 7;

    return j784s4_pll_default_tables[i < ARRAY_SIZE(j784s4_pll_default_tables)
                                     ? i : 0].hfosc0_hz;
}

static void j784s4_pll_init_values(TIK3PllState *pll, bool mcu,
                                   uint32_t bootmode)
{
    QList *offs = qlist_new(), *vals = qlist_new();
    unsigned num;
    const J784S4PllDefault *d = j784s4_pll_default_table(bootmode, &num);

    for (unsigned i = 0; i < num; i++) {
        hwaddr b = d[i].slot * 0x1000;

        if (d[i].mcu != mcu) {
            continue;
        }
        /*
         * CTRL: the workbook's reset is 80010011h (BYPASS_EN, PLL_EN
         * clear: the PLL off, FREF out); a PLL the firmware started is
         * out of bypass and enabled. TI's DMSC firmware is not public;
         * TI's U-Boot clk-k3-pll.c programs the same PLLs this way
         * (ti_pll_clk_set_rate() l.432-455, ti_pll_clk_enable(),
         * ti_pll_clk_bypass(false)): BYP_ON_LOCKLOSS and CLK_POSTDIV_EN
         * set, INTL_BYP_EN and CLK_4PH_EN clear, and on these FRACF PLLs
         * (CFG PLL_TYPE 1) DSM_EN and DAC_EN only with a fractional M.
         * So 00018013h with FRAC, 00018010h without (a reading of it).
         */
        /* HW-VERIFY(clk): a PLL TI's firmware has started holds CTRL (offset 20h) = 00018013h with a fractional M and 00018010h without (BYPASS_EN 0, BYP_ON_LOCKLOSS 1, PLL_EN 1, CLK_POSTDIV_EN 1, DSM_EN and DAC_EN only with FRAC); TI: workbook sheets 219/220 give only the reset 80010011h; the firmware is not public, the value is read from TI U-Boot clk-k3-pll.c (ti_pll_clk_set_rate() l.432-455, ti_pll_clk_enable(), ti_pll_clk_bypass(false)); check: at the Linux prompt k3conf read (or devmem2) 0x00680020 (MAIN PLL0, fractional), 0x00681020 (MAIN PLL1, integer M 100), 0x40D00020 and 0x40D01020 (MCU PLL0, PLL1): expect 0x00018013, 0x00018010, 0x00018013, 0x00018010 */
        qlist_append_int(offs, b + 0x20);
        qlist_append_int(vals, d[i].frac ? 0x00018013 :
                                                             0x00018010);
        qlist_append_int(offs, b + 0x30);       /* FREQ_CTRL0 */
        qlist_append_int(vals, d[i].m);
        qlist_append_int(offs, b + 0x34);       /* FREQ_CTRL1 */
        qlist_append_int(vals, d[i].frac);
        qlist_append_int(offs, b + 0x38);       /* DIV_CTRL: REF_DIV 1 */
        qlist_append_int(vals, 0x01000001 |
                         (d[i].m2 << 16));
        for (unsigned h = 0; h < 10; h++) {
            uint8_t div = (d[i].no_reinit & BIT(h)) ?
                          j784s4_pll_rom_hsdiv(mcu, d[i].slot, h) :
                          d[i].hsdiv[h];

            if (div) {  /* CLKOUT_EN, div - 1 */
                qlist_append_int(offs, b + 0x80 + 4 * h);
                qlist_append_int(vals, 0x8000 | (div - 1));
            }
        }
    }
    qdev_prop_set_array(DEVICE(pll), "init-offsets", offs);
    qdev_prop_set_array(DEVICE(pll), "init-values", vals);
}

/*
 * BOARD_CONFIG_PM received (the DMSC's hook): TI's firmware sets every PLL
 * to its "PLL Defaults" for the board's HFOSC0, except what the "PLL No
 * Reinit Defaults" table excludes "from reinitializing when PM board
 * configuration is received" (TISCI 12.02.03 5_soc_doc/j784s4/pll_data):
 * MAIN_0 HSDIV6, and MAIN_8, 9, 12, 26-28 "CLKOUT and HSDIV0", taken here
 * as the whole PLL (CTRL, M, FRAC, M2) and its HSDIV0. A guest's earlier
 * change to any other output is overwritten.
 */
/* HW-VERIFY(clk): on BOARD_CONFIG_PM TI's firmware re-writes CTRL, FREQ_CTRL0/1, DIV_CTRL and HSDIV_CTRLn of every PLL in its PLL Defaults table, except MAIN PLL0 HSDIV6 and, of MAIN PLL8, 9, 12, 26, 27, 28, CTRL, FREQ_CTRL0/1, DIV_CTRL and HSDIV0 (left as they were); TI: TISCI 12.02.03 5_soc_doc/j784s4/pll_data "PLL No Reinit Defaults" lists those outputs as "excluded from reinitializing when PM board configuration is received" and says no more (whether the excluded PLLs' M/FRAC/M2 are rewritten is read from "CLKOUT" being excluded); check: from a CCS-attached MCU R5F before the SPL sends its board configuration, unlock and change MAIN PLL1 HSDIV_CTRL0 (0x00681080), MAIN PLL0 HSDIV_CTRL6 (0x00680098) and MAIN PLL8 FREQ_CTRL0 (0x00688030), run the SPL to its prompt and read them: TI's default back in 0x00681080, the changed values kept in the other two mean the model is right */
static void j784s4_pll_pm_bcfg(void *opaque)
{
    TIJ784S4State *s = opaque;
    unsigned num;
    const J784S4PllDefault *d = j784s4_pll_default_table(s->mcu_bootmode,
                                                         &num);

    for (unsigned i = 0; i < num; i++) {
        TIK3PllState *pll = d[i].mcu ? &s->mcu_pll : &s->main_pll;
        unsigned n = d[i].slot;

        if (!(d[i].no_reinit & BIT(0))) {   /* CLKOUT reinitialised */
            ti_k3_pll_set_reg(pll, n, 0x30, d[i].m, UINT32_MAX);
            ti_k3_pll_set_reg(pll, n, 0x34, d[i].frac, UINT32_MAX);
            ti_k3_pll_set_reg(pll, n, 0x38, 0x01000001 | (d[i].m2 << 16),
                              UINT32_MAX);
            ti_k3_pll_set_reg(pll, n, 0x20,
                              d[i].frac ? 0x00018013 : 0x00018010,
                              UINT32_MAX);
        }
        for (unsigned h = 0; h < 10; h++) {
            if (d[i].hsdiv[h] && !(d[i].no_reinit & BIT(h))) {
                ti_k3_pll_set_reg(pll, n, 0x80 + 4 * h,
                                  0x8000 | (d[i].hsdiv[h] - 1), UINT32_MAX);
            }
        }
    }
    ti_dmsc_clk_regs_changed(&s->dmsc);
}

/*
 * No boot (TRM SPRUJ52E 4.3.3 Table 4-12: MCU Only 0, primary B 1,
 * A 111, BOOTMODE[4] = 1): both ROMs are bypassed with minimal setup and
 * no PLL locked, so no firmware leaves its PLL values either: every PLL
 * keeps its workbook reset (CTRL 80010011h: bypassed, off, STAT.LOCK 0).
 * Dev boot (BOOTMODE[4] = 0) runs the SMS ROM as after a primary image.
 */
/* HW-VERIFY(clk): with No boot (MCU_BOOTMODE[6] 0, [5:3] 111, BOOTMODE[0] 1, BOOTMODE[4] 1) every MCU and MAIN PLL reads its workbook reset (CTRL 80010011h, FREQ_CTRL0 10h, DIV_CTRL 01020001h, HSDIV_CTRLn 0, STAT 0) when a debugger first attaches; TI: TRM SPRUJ52E 4.3.3 Table 4-12 says only "minimal setup", "no PLLs locked" and that both ROMs are bypassed; check: EVM with those pins, attach CCS to MCU R5FSS0 core 0 (or the DMSC's debug port) after power-on and read 0x40D00020, 0x40D00024, 0x00680020, 0x00680024 and 0x00680098 (MAIN PLL0 HSDIV6): 80010011h, 0, 80010011h, 0, 0 mean the model is right */
static bool j784s4_no_boot(uint32_t mcu_bootmode, uint32_t main_bootmode)
{
    return !(mcu_bootmode & BIT(6)) && ((mcu_bootmode >> 3) & 7) == 7 &&
           (main_bootmode & BIT(0)) && (main_bootmode & BIT(4));
}

static bool j784s4_pll(TIK3PllState *pll, const uint32_t *cfg, unsigned n,
                       hwaddr base, uint32_t bootmode, bool rom_ran,
                       Error **errp)
{
    QList *list = qlist_new();

    for (unsigned i = 0; i < n; i++) {
        qlist_append_int(list, cfg[i]);
    }
    qdev_prop_set_array(DEVICE(pll), "cfg", list);
    /* the reference for the lock time: HFOSC0 by the boot pins */
    qdev_prop_set_uint32(DEVICE(pll), "fref-hz",
                         ti_j784s4_hfosc0_hz(bootmode));
    if (rom_ran) {
        j784s4_pll_init_values(pll, base == J784S4_MCU_PLL_BASE, bootmode);
    }
    if (!sysbus_realize(SYS_BUS_DEVICE(pll), errp)) {
        return false;
    }
    memory_region_add_subregion(get_system_memory(), base,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(pll),
                                                       0));
    return true;
}

/*
 * The power domain of each LPSC, TRM SPRUJ52E section 5.2.2: runs of
 * { first LPSC, its domain }, a run lasting to the next one's first LPSC.
 * Table 5-13 WKUP_PSC0; Table 5-11 PSC0 (MAIN, 0x00400000); Table 5-12
 * BOLTON_PSC0 (0x00420000). TI U-Boot 11.02.18 r5/j784s4/dev-data.c
 * agrees for each LPSC it lists (psc 1 LPSC 12/13 domain 3; psc 2 LPSC
 * 0-29 domain 0, 43/45 1, 64 5, 78 14, 80 15, 81 16, 120/121 38).
 */
typedef struct J784S4LpscRun {
    uint8_t first, pd;
} J784S4LpscRun;

static const J784S4LpscRun j784s4_wkup_lpsc_pd[] = {
    { 0, 0 }, { 19, 1 },
};

static const J784S4LpscRun j784s4_main_lpsc_pd[] = {
    { 0, 0 }, { 34, 1 }, { 48, 2 }, { 61, 3 }, { 63, 4 }, { 64, 5 },
    { 65, 6 }, { 66, 7 }, { 67, 8 }, { 68, 9 }, { 69, 10 }, { 70, 11 },
    { 74, 12 }, { 76, 13 }, { 78, 14 }, { 80, 15 }, { 81, 16 }, { 82, 17 },
    { 84, 18 }, { 85, 19 }, { 86, 20 }, { 88, 21 }, { 89, 22 }, { 91, 23 },
    { 93, 24 }, { 96, 25 }, { 99, 26 }, { 101, 27 }, { 103, 28 },
    { 106, 29 }, { 108, 30 }, { 109, 31 }, { 110, 32 }, { 111, 33 },
    { 112, 34 }, { 114, 35 }, { 116, 36 }, { 119, 37 }, { 120, 38 },
    { 122, 39 }, { 125, 40 }, { 126, 41 }, { 127, 42 },
};

static const J784S4LpscRun j784s4_bolton_lpsc_pd[] = {
    { 0, 0 }, { 8, 1 }, { 10, 2 }, { 12, 3 }, { 14, 4 }, { 17, 5 },
    { 20, 6 }, { 23, 7 },
};

static bool j784s4_psc(TIK3PscState *psc, uint32_t num_pd, uint32_t num_lpsc,
                       const J784S4LpscRun *runs, unsigned num_runs,
                       hwaddr base, Error **errp)
{
    QList *lpsc_pd = qlist_new();
    unsigned r = 0;

    for (unsigned m = 0; m < num_lpsc; m++) {
        if (r + 1 < num_runs && m >= runs[r + 1].first) {
            r++;
        }
        qlist_append_int(lpsc_pd, runs[r].pd);
    }
    qdev_prop_set_uint32(DEVICE(psc), "num-pd", num_pd);
    qdev_prop_set_uint32(DEVICE(psc), "num-lpsc", num_lpsc);
    qdev_prop_set_array(DEVICE(psc), "lpsc-pd", lpsc_pd);
    /*
     * WKUP_PSC0 and PSC0: domain 0 "PD can be disabled: No" and LPSC 0
     * always on (TRM SPRUJ52E Tables 5-13, 5-11; ti-k3-psc.c "alwayson").
     * BOLTON_PSC0's (Table 5-12) are not named always-on.
     */
    qdev_prop_set_bit(DEVICE(psc), "alwayson", base != J784S4_MAIN_PSC1_BASE);
    if (!sysbus_realize(SYS_BUS_DEVICE(psc), errp)) {
        return false;
    }
    memory_region_add_subregion(get_system_memory(), base,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(psc),
                                                       0));
    return true;
}

/*
 * TI's R5 SPL starts A72 core 0 as on silicon: TISCI PROC_REQUEST and
 * SET_CONFIG (the boot vector) to the DMSC, then its own PSC driver puts
 * device 202 (A72SS0_CORE0) on, MAIN PSC LPSC 80 (domain 15) to ENABLE,
 * and PROC_RELEASE (U-Boot 11.02.18 ti_k3_arm64_rproc.c k3_arm64_start(),
 * r5/j784s4/dev-data.c). The LPSC's ENABLE is SET_DEVICE ON of the core's
 * device in the DMSC model (start at the boot vector, AArch64 EL3), its
 * leaving ENABLE AUTO_OFF. Wired only with the MCU R5F.
 *
 * The same for the seven other A72 cores (devices 203-209, LPSCs of TRM
 * SPRUJ52E Table 5-11 as ti-dmsc-j784s4-psc.c gives them): TI's PDK SBL
 * (sbl_boot_test_all_cores, PDK 11.02.02.10) carries the PM library
 * (rm_pm_hal: device_set_state, dev_list_LPSC_*), so after TISCI
 * SET_CONFIG of processors 0x21-0x27 it puts their devices on by writing
 * PSC0 itself and no TISCI SET_DEVICE reaches the DMSC.
 * HW-VERIFY(a72): an A72 core 1-3 of either cluster starts at its SET_CONFIG boot vector once its PSC0 LPSC (81, 108, 109; 84, 85, 110, 111) reaches Enable by a register write, as core 0 does with LPSC 80, also when the LPSC is enabled for its RTI (RTI0-7 share LPSCs 80, 81, 108, 109, 84, 85, 110, 111); TI: TRM 5.2.2 Table 5-11 names the LPSCs, how the core leaves reset is not said; check: TI's SBL with the multicore appimage (sbl_boot_test_all_cores) on the EVM prints MPU1_1 ... MPU2_3 running; for the RTI clause, with MPU1_1 (A72 core 1, LPSC 81) off and its boot vector set by SET_CONFIG of processor 0x21, put only RTI1's device on (TISCI SET_DEVICE, the same LPSC 81) and see in CCS whether core 1 starts at that vector (the model says it does)
 *
 * The PSC lowers the output in its reset's hold phase; a system reset
 * also resets the DMSC (core state cleared, timer stopped) and the A72s
 * (the machine's handlers: start-powered-off, so off), in an order QEMU
 * doesn't fix. A put then would only arm the DMSC's WFI wait on a core
 * being reset, so the edge is ignored while the DMSC is in reset.
 */
#define J784S4_MCU_R5FSS0_CORE0_LPSC 19 /* WKUP_PSC0, TRM Table 5-13 */
#define J784S4_WKUP_LPSC_WKUPMCU2MAIN 4 /* WKUP_PSC0, TRM Table 5-13 */
#define J784S4_WKUP_LPSC_MAIN2WKUPMCU 5
#define J784S4_A72SS0_CORE0_DEV     202

/* PSC0 LPSC of devices 202-209, A72SS0_CORE0-3 and A72SS1_CORE0-3 */
static const uint8_t j784s4_a72_core_lpsc[8] = {
    80, 81, 108, 109, 84, 85, 110, 111,
};

static void ti_j784s4_a72_lpsc(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;
    int core = ti_dmsc_core_by_dev(&s->dmsc, J784S4_A72SS0_CORE0_DEV + n);

    /*
     * The DMSC moves a core's LPSC to follow the core (ti-dmsc.c
     * ti_dmsc_psc_follow_core()): that edge is the core's own state.
     */
    if (ti_dmsc_psc_driving(&s->dmsc)) {
        return;
    }
    /*
     * A write made while the DMSC is in reset (QEMU's -device loader
     * writes PSC0 during the machine reset, tools/ti-rtos-qemu-args.txt):
     * the core starts once the reset is over, as for the same write made
     * after it. Dropping the edge left the core off, and the DMSC's first
     * PSC sync then put the LPSC back to SwRstDisable, so the RTI on it
     * (RTIn on A72 core n's LPSC, TRM SPRUJ52E Table 5-11) never counted.
     * The DMSC leaves the PSCs alone until its reset is over
     * (ti_dmsc_psc_changed()), so the LPSC stays in Enable and the PSC's
     * hold phase raises the output again (kept here, not cleared).
     */
    if (resettable_is_in_reset(OBJECT(&s->dmsc))) {
        if (level) {
            s->a72_lpsc_pending |= 1u << n;
            qemu_bh_schedule(s->a72_lpsc_bh);
        } else {
            s->a72_lpsc_pending &= ~(1u << n);
        }
        return;
    }
    if (core >= 0) {
        ti_dmsc_core_set_device(&s->dmsc, core,
                                level ? TISCI_MSG_VALUE_DEVICE_SW_STATE_ON :
                                TISCI_MSG_VALUE_DEVICE_SW_STATE_AUTO_OFF);
    }
}

/* The A72 LPSC edges held back by ti_j784s4_a72_lpsc() during a reset */
static void ti_j784s4_a72_lpsc_bh(void *opaque)
{
    TIJ784S4State *s = opaque;
    uint8_t pending = s->a72_lpsc_pending;

    s->a72_lpsc_pending = 0;
    for (int i = 0; i < ARRAY_SIZE(j784s4_a72_core_lpsc); i++) {
        int core = ti_dmsc_core_by_dev(&s->dmsc,
                                       J784S4_A72SS0_CORE0_DEV + i);

        /* a core already running (or started since) is left as it is */
        if ((pending & (1u << i)) && core >= 0 &&
            !ti_dmsc_core_running(&s->dmsc, core)) {
            ti_j784s4_a72_lpsc(s, i, 1);
        }
    }
}

/*
 * The MAIN R5F cores' LPSCs (PSC0 93/94, 96/97, 122/123 of devices 339-344,
 * TRM SPRUJ52E Table 5-11, ti-dmsc-j784s4-psc.c): a MAIN R5F is powered
 * while its LPSC is in Enable, the DM's to drive (ti-dmsc-proc.c
 * ti_dmsc_r5_dev_on()). The edge of "lpsc-on" from a register write (TI's
 * SBL with its own PM code) powers the core on or off in the DMSC model.
 */
static const struct {
    uint8_t lpsc;
    uint16_t dev;
} j784s4_main_r5_lpsc[] = {
    { 93, 339 }, { 94, 340 }, { 96, 341 }, { 97, 342 },
    { 122, 343 }, { 123, 344 },
};

static void ti_j784s4_main_r5_lpsc(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;

    ti_dmsc_r5_lpsc(&s->dmsc, j784s4_main_r5_lpsc[n].dev, level);
}

/*
 * The LPSCs whose module reset reaches a modelled device's registers (TRM
 * SPRUJ52E 5.2.2 Tables 5-11, 5-12): LPSC_SERDES_0/1/5/4 are SERDES0/1/2/4
 * (TRM Table 12-194 "SERDES_RST: Serdes LPSC reset"), LPSC_EMIF_DATA_n and
 * LPSC_EMIF_CFG_n DDRSSn (DDR3's are BOLTON_PSC0's 12 and 13). On the
 * pulse of "lpsc-rst" (the LPSC enters SwRstDisable or SyncReset
 * from Disable or Enable; register writes or TISCI SET_DEVICE) the device
 * is reset; it is not held unreachable while the LPSC stays there.
 * HW-VERIFY(serdes): the module reset of LPSC_SERDES_n resets every WIZ and Torrent register of that SERDES; TI: TRM Table 12-194 "SERDES_RST: Serdes LPSC reset", which registers it reaches silent; check: U-Boot on the EVM: mw.l 0x050605FC 0x12345678 (SERDES0 DIAG_TEST), PSC0 MDCTL64 (0x00400B00) NEXT = 0 and PTCMD (0x00400120) = 0x20, then NEXT = 3 and PTCMD = 0x20, md.l 0x050605FC 1: 0 means the reset reaches the WIZ registers
 */
static const struct {
    bool bolton;
    uint8_t lpsc;
    int8_t serdes, ddr;
} j784s4_lpsc_mrst[] = {
    { false, 64, 0, -1 }, { false, 65, 1, -1 },
    { false, 69, 2, -1 }, { false, 68, 3, -1 },     /* SERDES2, SERDES4 */
    { false, 14, -1, 0 }, { false, 15, -1, 0 },
    { false, 16, -1, 1 }, { false, 17, -1, 1 },
    { false, 120, -1, 2 }, { false, 121, -1, 2 },
    { true, 12, -1, 3 }, { true, 13, -1, 3 },
};

static void ti_j784s4_lpsc_mrst(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;

    if (!level) {
        return;
    }
    if (j784s4_lpsc_mrst[n].serdes >= 0) {
        if (s->serdes[j784s4_lpsc_mrst[n].serdes]) {
            device_cold_reset(s->serdes[j784s4_lpsc_mrst[n].serdes]);
        }
    } else {
        ti_j7_ddrss_reset_inst(&s->ddrss, j784s4_lpsc_mrst[n].ddr);
    }
}

/*
 * A bank of SDRAM the board mapped at @base: the DDRSS model's bridge is
 * told, with the bank's place in the DDR space (TRM Table 8-16: region 0
 * from 0x80000000, region 1 from 0x8_0000_0000, whose first 2 GB "are
 * inaccessible", so 0x8_8000_0000 follows the low 2 GB).
 */
void ti_j784s4_ddr_add_bank(TIJ784S4State *s, MemoryRegion *sysmem,
                            hwaddr base, MemoryRegion *ram, uint64_t size)
{
    uint64_t off = base >= TI_J784S4_DDR_HI_BASE ?
                   base - (TI_J784S4_DDR_HI_BASE - TI_J784S4_DDR_LO_MAX) :
                   base - TI_J784S4_DDR_LO_BASE;

    ti_j7_ddrss_add_bank(&s->ddrss, sysmem, base, ram, size, off);
}

/*
 * The I2C controllers' module resets (TRM SPRUJ52E 5.3.2: the PSCs'
 * psc_mod_*_rst outputs drive MAIN_I2C_n, MCU_I2C_n and WKUP_I2C_0
 * mod_g_rst_n, "Module Reset"): a PSC's "lpsc-rst" pulse, given when the
 * LPSC goes to SwRstDisable or SyncReset, resets the controllers of that
 * LPSC. The LPSCs are those of TRM 5.2.2 Tables 5-11 and 5-13 (and of the
 * TISCI device table, ti-dmsc-j784s4-psc.c): PSC0 LPSC 7 I2C0, 46 I2C1-3,
 * 47 I2C4-6; WKUP_PSC0 LPSC 0 MCU_I2C0-1, 3 WKUP_I2C0. An earlier
 * connection of the output (another module of the same LPSC) is kept and
 * driven after ours.
 *
 * HW-VERIFY(i2c): I2C1-6 are reset by LPSC 46/47; TI: 5.2.2 Table 5-11 puts I2C1-3 under LPSC_main_mcan 46 and I2C4-6 under 47, while 5.3.2 names psc_mod_mnlp_per_miscio_rst (LPSC 7) as the reset source of all of MAIN_I2C_0-6; check: on a board set a register of I2C1, cycle LPSC 46 and then LPSC 7 through SwRstDisable, and read it back each time.
 */
typedef struct J784S4I2cLpsc {
    DeviceState *dev[3];
    qemu_irq next;
} J784S4I2cLpsc;

static void ti_j784s4_i2c_lpsc_rst(void *opaque, int n, int level)
{
    J784S4I2cLpsc *x = opaque;

    if (level) {
        for (int i = 0; i < ARRAY_SIZE(x->dev) && x->dev[i]; i++) {
            ti_k3_i2c_module_reset(x->dev[i]);  /* not its bus's targets */
        }
    }
    if (x->next) {
        qemu_set_irq(x->next, level);
    }
}

static void ti_j784s4_i2c_lpsc(TIJ784S4State *s)
{
    static const struct {
        bool wkup;
        int lpsc;
        int first, num;             /* j784s4_i2c[] entries */
    } map[] = {
        { false, 7, 0, 1 }, { false, 46, 1, 3 }, { false, 47, 4, 3 },
        { true, 0, 7, 2 }, { true, 3, 9, 1 },
    };

    for (int m = 0; m < ARRAY_SIZE(map); m++) {
        J784S4I2cLpsc *x = g_new0(J784S4I2cLpsc, 1);    /* as the SoC */
        DeviceState *psc = DEVICE(map[m].wkup ? &s->wkup_psc : &s->main_psc);

        for (int i = 0; i < map[m].num; i++) {
            x->dev[i] = s->i2c[map[m].first + i];
        }
        x->next = qdev_intercept_gpio_out(psc,
                      qemu_allocate_irq(ti_j784s4_i2c_lpsc_rst, x, 0),
                      "lpsc-rst", map[m].lpsc);
    }
}

/*
 * The GPIO modules' module resets (TRM SPRUJ52E 12.1.2.1.3 Table 12-6:
 * GPIO_RST, "the module reset"; 5.3.2 Table 5-28: MAIN_PSC_0
 * psc_mod_mnlp_per_vpfe_rst drives MAIN_GPIO_2/4/6 mod_g_rst_n, WKUP_PSC_0
 * psc_mod_wklp_wkup_gpio_rst drives WKUP_GPIO_0/1 mod_g_rst_n; 5.2.2
 * Tables 5-11 and 5-13: LPSC_PER_VPFE 9 "GPIO2, GPIO4, GPIO6, ...",
 * LPSC_wkup_gpio 3 "WKUP_GPIO0, WKUP_GPIO1, WKUP_I2C0, WKUP_UART0"; the
 * TISCI device table, ti-dmsc-j784s4-psc.c, agrees): the PSC's
 * "lpsc-rst" pulse, given when the LPSC goes to SwRstDisable or
 * SyncReset, resets those GPIO modules' registers (the levels the board
 * drives stay, as at any device reset: ti-k3-gpio.c). MAIN_GPIO_0 is
 * reset from PSC0's always-on LPSC 0 (psc_mod_mnlp_main_alwayson_rs),
 * which software cannot take into reset: nothing to wire. An earlier
 * connection of the output (WKUP_I2C0 on WKUP LPSC 3) is kept and driven
 * after ours.
 *
 * HW-VERIFY(gpio): the GPIO registers keep their values over an LPSC Disable (clock off, module reset released) and are back at their reset values after SwRstDisable or SyncReset; TI: TRM 5.3.2 names the PSC's module reset as GPIO_RST's source and sheet 221 MDSTAT MRSTZ the module reset state, silent on what a Disable without reset keeps; check: U-Boot on the EVM: mw.l 0x00610010 0xfffffffe (GPIO2 DIR01), put PSC0 LPSC 9 to Disable (MDCTL9 0x00400a24 = 2, PTCMD 0x00400120 = 1) and back to Enable (= 3, GO), md.l 0x00610010 1 (expected 0xfffffffe); then SwRstDisable (= 0, GO) and Enable again: expected 0xffffffff
 */
typedef struct J784S4GpioLpsc {
    TIJ784S4State *s;
    int first, num;                 /* TIJ784S4State.gpio[] entries */
    qemu_irq next;
} J784S4GpioLpsc;

static void ti_j784s4_gpio_lpsc_rst(void *opaque, int n, int level)
{
    J784S4GpioLpsc *x = opaque;

    if (level) {
        for (int i = x->first; i < x->first + x->num; i++) {
            device_cold_reset(DEVICE(&x->s->gpio[i]));
        }
    }
    if (x->next) {
        qemu_set_irq(x->next, level);
    }
}

static void ti_j784s4_gpio_lpsc(TIJ784S4State *s)
{
    static const struct {
        bool wkup;
        int lpsc;
        int first, num;
    } map[] = {
        { false, 9, TI_J784S4_GPIO_MAIN2, 3 },  /* GPIO2, GPIO4, GPIO6 */
        { true, 3, TI_J784S4_GPIO_WKUP0, 2 },   /* WKUP_GPIO0, WKUP_GPIO1 */
    };

    for (int m = 0; m < ARRAY_SIZE(map); m++) {
        J784S4GpioLpsc *x = g_new0(J784S4GpioLpsc, 1);  /* as the SoC */
        DeviceState *psc = DEVICE(map[m].wkup ? &s->wkup_psc : &s->main_psc);

        x->s = s;
        x->first = map[m].first;
        x->num = map[m].num;
        x->next = qdev_intercept_gpio_out(psc,
                      qemu_allocate_irq(ti_j784s4_gpio_lpsc_rst, x, 0),
                      "lpsc-rst", map[m].lpsc);
    }
}

/*
 * A direct boot (spl_standin: -kernel or tispl=, no R5 SPL in front): the
 * PSCs start as TI's R5 SPL leaves them when it starts A72 core 0 (U-Boot
 * 11.02.18's tiboot3, run in this model's tiboot3= chain, j784s4_evm
 * tiboot3 functional test: the ti_k3_psc_lpsc trace before the first
 * A72 TISCI message). Its PSC driver turns on, for the devices of its DTB
 * (power-domains, TISCI ids; LPSCs from ti-dmsc-j784s4-psc.c):
 *   PSC0 45        UART8 (395), the console (stdout-path serial2)
 *   PSC0 14 16 120, BOLTON 12   EMIF_DATA_0-3_VD (131 132 133 139)
 *   PSC0 15 17 121, BOLTON 13   DDR0-3 (191-194)
 *   PSC0 9         GTC0 (61)
 *   PSC0 78 80     A72SS0, A72SS0_CORE0 (202): the core that runs
 *   WKUP 3         WKUP_GPIO0, WKUP_I2C0, WKUP_UART0 (167 279 397)
 *   WKUP 10        MCU_FSS0_OSPI_0 (161)
 * Left out: the boot medium's MMCSD (PSC0 25 for eMMC, 23 for SD: the
 * boot pins choose it; whatever boots next powers its own medium).
 */
/* HW-VERIFY(psc): when TI's R5 SPL starts A72 core 0, PSC0 LPSCs 9, 14-17, 45, 78, 80, 120, 121, BOLTON_PSC0 12, 13 and WKUP_PSC0 3, 4, 5, 10 are in Enable with their domains on and no other LPSC but the always-on ones and the boot medium's; TI: silent (no TI text lists the state at hand-over, taken from TI's R5 SPL 11.02 in the model's tiboot3 chain and its DTB's power-domains); check: halt A72 core 0 at the A72 SPL's entry (JTAG) or stop in its prompt and read PSC0 MDSTAT 0x00400800 + 4n (n 0-127), BOLTON_PSC0 0x00420800 + 4n (n 0-26), WKUP_PSC0 0x42000800 + 4n (n 0-21): STATE (bits 4:0) 3 for exactly these LPSCs plus 0 and the boot medium's */
/*
 * The list above was taken from one tiboot3 run in eMMC boot mode; the boot
 * medium's MMCSD LPSC (25 for eMMC, 23 for SD) follows the boot pins and is
 * left to whatever boots next.
 */
static void j784s4_psc_direct_boot(TIJ784S4State *s)
{
    static const uint8_t main_on[] = { 9, 14, 15, 16, 17, 45, 78, 80,
                                       120, 121 };
    static const uint8_t bolton_on[] = { 12, 13 };
    /* 4, 5: the WKUP/MCU <-> MAIN bridges TI's ROM leaves on (rom-lpscs above) */
    static const uint8_t wkup_on[] = { 3, 4, 5, 10 };
    const struct {
        TIK3PscState *psc;
        const uint8_t *lpsc;
        size_t n;
    } on[] = {
        { &s->main_psc, main_on, ARRAY_SIZE(main_on) },
        { &s->main_psc1, bolton_on, ARRAY_SIZE(bolton_on) },
        { &s->wkup_psc, wkup_on, ARRAY_SIZE(wkup_on) },
    };

    for (size_t i = 0; i < ARRAY_SIZE(on); i++) {
        QList *l = qlist_new();

        for (size_t j = 0; j < on[i].n; j++) {
            qlist_append_int(l, on[i].lpsc[j]);
        }
        qdev_prop_set_array(DEVICE(on[i].psc), "on-lpsc", l);
    }
}

/* PLLSTAT.LOCK of WKUP_PLLCTRL0 and PLLCTRL0: MCU PLL0's and PLL0's lock */
static bool j784s4_wkup_pllctrl_locked(void *opaque)
{
    TIJ784S4State *s = opaque;

    return ti_k3_pll_get_reg(&s->mcu_pll, 0, 0x24) & 1;
}

static bool j784s4_main_pllctrl_locked(void *opaque)
{
    TIJ784S4State *s = opaque;

    return ti_k3_pll_get_reg(&s->main_pll, 0, 0x24) & 1;
}

static bool ti_j784s4_realize_pll_psc(TIJ784S4State *s, Error **errp)
{
    /*
     * PSC sizes from the workbook: WKUP 2 domains and 22 LPSCs, MAIN 43
     * and 128, BOLTON_PSC0 at 0x00420000 (U-Boot's psc 1) 8 and 27 (sheet
     * 5 bolt_psc_wrap0: PDCFG_j j = 0-7, MDCFG_j j = 0-26; TRM Table 5-12).
     * With MCU R5FSS0 core 0 a CPU (TI's ROM and boot core), its LPSC 19
     * (LPSC_mcu_r5_0, PD 1, TRM Table 5-13) is on from reset, as the
     * running core needs: TISCI GET_DEVICE 346 then reads ON (ti-k3-psc.c
     * "boot-lpsc"). Without it the A72-only machine keeps it off: Linux's
     * k3_r5 remoteproc would attach to a core it finds on.
     */
    if (s->mcu_r5f) {
        qdev_prop_set_uint32(DEVICE(&s->wkup_psc), "boot-lpsc",
                             J784S4_MCU_R5FSS0_CORE0_LPSC);
    }
    /*
     * The ROM route (tiboot3=) in a normal boot (MCU_BOOTMODE bit 6, MCU
     * only, clear): the R5 SPL starts with WKUP_PSC0 LPSC 4
     * (LPSC_wkupmcu2main) and LPSC 5 (LPSC_main2wkupmcu), the bridges
     * between the WKUP/MCU and MAIN domains (TRM SPRUJ52E 5.3.7.4, both in
     * PD 0, Table 5-13), in Enable. The TRM is silent on what the ROM
     * leaves in these LPSCs (4.2.4 is about power domains, and PD 0 cannot
     * be turned off); the reading comes from TI's DM in the SBL (PDK
     * rm_pm_hal common/j784s4/mmr_lock.c mmr_unlock_all()), which reads
     * LPSC 4's MDSTAT (0x42000810) and kicks CTRL_MMR0 partition 2 open
     * for its clock muxes only when it reads Enable: with it off the SBL's
     * GTC parent write (GTC_CLKSEL, 0x00108030) met the locked partition
     * and it printed "Failed to set GTC clock parent". The loader route
     * (mcu-r5f=on: no ROM) and boot pins that bypass the ROM (No-boot,
     * reserved: rom_boot clear) keep the reset state; tools/ti-rtos-run.sh
     * puts the same two LPSCs on for the loader route.
     */
    /* HW-VERIFY(boot): after a normal (not MCU-only) boot TI's ROM hands the R5 SPL WKUP_PSC0 LPSC 4 and 5 in Enable (MDSTAT4/5 state bits 5:0 = 3, MDCTL4/5 NEXT bits 4:0 = 3); TI: TRM SPRUJ52E silent on these LPSCs' state at the SPL's entry (4.2.4 covers power domains only, 5.3.7.4 names LPSC 4/5 as the WKUP/MCU-MAIN connections); PDK (rm_pm_hal mmr_lock.c): the DM tests MDSTAT4 for Enable before it unlocks MAIN CTRL_MMR partition 2; check: on the EVM booting from SD, halt MCU R5F core 0 at tiboot3's entry (JTAG, CCS) and read 0x42000810, 0x42000814 (MDSTAT4/5: bits 5:0 = 3) and 0x42000A10, 0x42000A14 (MDCTL4/5: bits 4:0 = 3); repeat with an OSPI boot (MCU-domain media) and with MCU_BOOTMODE6=1 (MCU only), where the model leaves both in reset */
    if (s->rom_boot && !(s->mcu_bootmode & BIT(6))) {
        qdev_prop_set_uint32(DEVICE(&s->wkup_psc), "rom-lpscs",
                             BIT(J784S4_WKUP_LPSC_WKUPMCU2MAIN) |
                             BIT(J784S4_WKUP_LPSC_MAIN2WKUPMCU));
    }
    /*
     * PSC0 PD 1, PD_mcanss (LPSCs 34-47: MCAN0-17, MCSPI0-7, UART0-9,
     * I2C1-6), is on from reset: TRM SPRUJ52E 5.2.2 Table 5-11 gives it
     * "PD can be disabled: No", read as for PD 0 ("alwayson"); its
     * LPSCs stay in SwRstDisable.
     */
    /* HW-VERIFY(psc): PSC0 PD 1 (PD_mcanss) is on from reset, PDSTAT_1 = 301h, PDCTL_1.NEXT = 1, its LPSCs 34-47 in SwRstDisable; TI: TRM SPRUJ52E 5.2.2 Table 5-11 "PD can be disabled: No" for PD_mcanss, workbook psc sheet PDSTAT reset 0 (generic), when the domain powers up is silent; check: JTAG on the MCU R5F halted at tiboot3's first instruction, read 0x00400204 (PSC0 PDSTAT_1) and 0x00400304 (PDCTL_1): bit 0 set in both means on from reset */
    /* HW-VERIFY(psc): PSC0 PDs 2-11 and 36-38 are off from reset like any other domain, though Table 5-11 marks them "PD can be disabled: No" as it does PD 1; TI: TRM SPRUJ52E 5.2.2 Table 5-11, silent on their state at power-on reset; check: JTAG on the MCU R5F halted at tiboot3's first instruction, read PSC0 PDSTAT_n at 0x00400200 + 4n (n 2-11, 36-38): bit 0 set means on from reset */
    qdev_prop_set_uint64(DEVICE(&s->main_psc), "pd-on", 1ull << 1);
    /*
     * BOLTON_PSC0 PD 0 (GP_Core_CTL) and PD 3 (PD_DDR3): TRM SPRUJ52E
     * 5.2.2 Table 5-12 "PD can be disabled: No", always-on domains (TI's
     * table rather than the model's earlier off-from-reset reading): on
     * from reset, a GO to off leaves them on;
     * their LPSCs stay in SwRstDisable; PDCFG keeps the workbook's 0
     * (ti-k3-psc.c).
     */
    /* HW-VERIFY(power): BOLTON_PSC0 PDSTAT_0 and PDSTAT_3 read 301h from reset (PDCTL_0/3 NEXT 1) although workbook sheet 6 gives PDSTAT_j and PDCTL_j reset 0h; TI: TRM SPRUJ52E 5.2.2 Table 5-12 "PD can be disabled: No" (PD 0 GP_Core_CTL, PD 3 PD_DDR3) against sheet 6's generic reset; check: JTAG on the MCU R5F halted at tiboot3's first instruction, read 0x00420200 and 0x0042020C (PDSTAT_0/3) and 0x00420300, 0x0042030C (PDCTL_0/3): bit 0 set in all four means the model is right */
    qdev_prop_set_uint64(DEVICE(&s->main_psc1), "aon-pds",
                         (1ull << 0) | (1ull << 3));
    if (s->spl_standin) {
        j784s4_psc_direct_boot(s);
    }
    if (!(j784s4_pll(&s->mcu_pll, j784s4_mcu_pll_cfg,
                      ARRAY_SIZE(j784s4_mcu_pll_cfg), J784S4_MCU_PLL_BASE,
                      s->mcu_bootmode,
                      !j784s4_no_boot(s->mcu_bootmode, s->main_bootmode),
                      errp) &&
           j784s4_pll(&s->main_pll, j784s4_main_pll_cfg,
                      ARRAY_SIZE(j784s4_main_pll_cfg), J784S4_MAIN_PLL_BASE,
                      s->mcu_bootmode,
                      !j784s4_no_boot(s->mcu_bootmode, s->main_bootmode),
                      errp) &&
           j784s4_psc(&s->wkup_psc, 2, 22, j784s4_wkup_lpsc_pd,
                      ARRAY_SIZE(j784s4_wkup_lpsc_pd), J784S4_WKUP_PSC_BASE,
                      errp) &&
           j784s4_psc(&s->main_psc, 43, 128, j784s4_main_lpsc_pd,
                      ARRAY_SIZE(j784s4_main_lpsc_pd), J784S4_MAIN_PSC_BASE,
                      errp) &&
           j784s4_psc(&s->main_psc1, 8, 27, j784s4_bolton_lpsc_pd,
                      ARRAY_SIZE(j784s4_bolton_lpsc_pd),
                      J784S4_MAIN_PSC1_BASE, errp))) {
        return false;
    }
    ti_k3_pll_set_notify(&s->mcu_pll, j784s4_clk_changed, s);
    ti_k3_pll_set_notify(&s->main_pll, j784s4_clk_changed, s);
    /* WKUP_PLLCTRL0, PLLCTRL0: TRM SPRUJ52E Table 2-1 l.3672, l.75 */
    for (int i = 0; i < 2; i++) {
        static const hwaddr pllctrl_base[2] = { 0x42010000, 0x00410000 };

        if (!sysbus_realize(SYS_BUS_DEVICE(&s->pllctrl[i]), errp)) {
            return false;
        }
        memory_region_add_subregion(get_system_memory(), pllctrl_base[i],
            sysbus_mmio_get_region(SYS_BUS_DEVICE(&s->pllctrl[i]), 0));
        /* a GOSET or PLLCTL change: SYSCLK0's TISCI rates follow */
        ti_k3_pllctrl_set_notify(&s->pllctrl[i], j784s4_clk_changed, s);
        ti_k3_pllctrl_set_lock_source(&s->pllctrl[i],
                                      i ? j784s4_main_pllctrl_locked :
                                          j784s4_wkup_pllctrl_locked, s);
    }
    /*
     * TISCI SET_DEVICE and SET_DEVICE_RESETS drive the devices' LPSCs, and
     * GET_DEVICE reads them back (TRM Tables 5-11 to 5-13; U-Boot's psc
     * numbering 0 WKUP, 1 BOLTON, 2 MAIN; ti-dmsc-j784s4-psc.c)
     */
    {
        TIK3PscState *pscs[3] = { &s->wkup_psc, &s->main_psc1, &s->main_psc };

        ti_dmsc_set_pscs(&s->dmsc, pscs, ti_dmsc_j784s4_psc_devs,
                         ti_dmsc_j784s4_num_psc_devs,
                         ti_dmsc_j784s4_psc_pd_off);
    }
    /* the module resets of the SERDES and DDRSS LPSCs reset their devices */
    for (int i = 0; i < ARRAY_SIZE(j784s4_lpsc_mrst); i++) {
        qdev_connect_gpio_out_named(DEVICE(j784s4_lpsc_mrst[i].bolton ?
                                           &s->main_psc1 : &s->main_psc),
                                    "lpsc-rst", j784s4_lpsc_mrst[i].lpsc,
                                    qemu_allocate_irq(ti_j784s4_lpsc_mrst,
                                                      s, i));
    }
    if (s->mcu_r5f) {
        for (int i = 0; i < ARRAY_SIZE(j784s4_a72_core_lpsc); i++) {
            qdev_connect_gpio_out_named(DEVICE(&s->main_psc), "lpsc-on",
                                        j784s4_a72_core_lpsc[i],
                                        qemu_allocate_irq(ti_j784s4_a72_lpsc,
                                                          s, i));
        }
    }
    for (int i = 0; i < ARRAY_SIZE(j784s4_main_r5_lpsc); i++) {
        qdev_connect_gpio_out_named(DEVICE(&s->main_psc), "lpsc-on",
                                    j784s4_main_r5_lpsc[i].lpsc,
                                    qemu_allocate_irq(ti_j784s4_main_r5_lpsc,
                                                      s, i));
    }
    ti_j784s4_i2c_lpsc(s);
    ti_j784s4_gpio_lpsc(s);
    return true;
}

/*
 * The compute cluster's CLEC (TRM SPRUJ52E Table 2-1,
 * COMPUTE_CLUSTERHP0_CLEC): TI's R5 SPL programs two MRRs to route the
 * A72 clusters' events to each other (j784s4_init.c
 * program_mpu_clec_events()); in the SoC map, so both views have it.
 */
#define J784S4_CLEC_BASE            0x78000000ULL

/*
 * COMPUTE_CLUSTERHP0_CC (0x4d21000000, 64 KB): the compute cluster's
 * configuration registers; TI's R5 SPL sets CC_CNTRL's DSP clock-enable
 * overrides through its RAT (errata i2437, j784s4_init.c board_init_f()).
 */
#define J784S4_CC_CFG_BASE          0x4d21000000ULL

/*
 * The CLEC's MRR.S check (TRM 9.2.2.2.3) on a non-secure access: an R5F
 * core's access enters its ISC with the secure bit
 * ti_j784s4_who_issued_secure() gives it, the reading the firewalls and
 * null-error loggers share (its HW-VERIFY there: MCU cores secure, as TI's
 * R5 SPL needs for MRR_512/513, S = 1 at reset; MAIN cores non-secure),
 * and leaves it as the ISC region for the address says (TRM 3.2.3.1;
 * hw/misc/ti-k3-cbass-isc.c, the core's CPUn_RMST/WMST ports): its
 * default region passes it through at reset. The A72s never get here
 * (the gate below); qtest and the stand-ins are secure in the CLEC
 * itself.
 */
static bool ti_j784s4_clec_secure(MemTxAttrs attrs, hwaddr addr, bool write)
{
    TIJ784S4Who w;
    TIK3CbassIscAttrs ia;

    ti_j784s4_who(attrs, write, &w);
    if (w.kind != TI_J784S4_WHO_CPU || g_str_has_prefix(w.name, "a72")) {
        return false;
    }
    ia = (TIK3CbassIscAttrs) {
        .privid = w.privid, .secure = ti_j784s4_who_issued_secure(&w, attrs),
        .priv = !attrs.user,
    };
    addr += J784S4_CLEC_BASE;
    ti_k3_cbass_isc_apply(ti_j784s4_unmodelled_isc(),
                          ti_k3_cbass_isc_r5f_port(w.routeid, addr), addr,
                          &ia);
    return ia.secure;
}

/*
 * The A72s' N to the Central CLEC MMR: TRM SPRUJ52E Table 3-3 (Compute
 * Cluster Connectivity Matrix) gives A72 CorePac 0 and 1 no connection
 * to it, and 8.1.2.14.5 says "ARMs cannot access CLEC" (with the DRU
 * configuration, a build-time choice of this MSMC). As for DRU0's
 * configuration (ti_j784s4_realize_dru()), an A72 access is one the MSMC
 * cannot send to its destination, which its null slave answers (8.1.2.5):
 * an addressing error, the NULL_SLV event and capture. Every other master
 * reaches the CLEC: the R5F cores (TI's R5 SPL routes the A72 clusters'
 * EVENTO there), DMA masters, the DMSC and qtest (Table 3-3: the system
 * initiators and the C7x, Y). TI Linux 11.02.18 has no CLEC driver (the
 * A72 boot stages, TF-A and U-Boot, are checked by the guest boots).
 * HW-VERIFY(bus): an A72 access to the CLEC (0x78000000-0x7FFFFFFF) is answered by the MSMC null slave with an addressing error (a synchronous external abort on the A72, nothing reaches the CLEC), sets MSMC SMIRSTAT bit 0 and is captured in NULL_SLV_STAT0/1; TI: TRM Table 3-3 gives the A72 CorePacs N to the Central CLEC MMR and 8.1.2.14.5 says "ARMs cannot access CLEC", while 9.2.2.1 lists IPC between A72 and C71 among the CLEC's uses and 9.2.2.2.2 writes of ARM stage-2 granules for its 64 KB event windows; neither says what an A72 access gets or whether the null slave logs it; check: Linux on the EVM: devmem2 0x78000000 (CLEC PID; a bus error, SIGBUS, means the restriction holds), then devmem2 0x6e005008 (SMIRSTAT: 1) and devmem2 0x6e00a000 (NULL_SLV_STAT0 low word: 0x78000000); the same read from the MCU R5F (CCS memory window) returns 0x60100100
 */
static bool ti_j784s4_realize_clec(TIJ784S4State *s, Error **errp)
{
    TIJ784S4DruGate *g = g_new0(TIJ784S4DruGate, 1);

    ti_k3_clec_set_secure_fn(&s->clec, ti_j784s4_clec_secure);
    if (!sysbus_realize(SYS_BUS_DEVICE(&s->clec), errp) ||
        !sysbus_realize(SYS_BUS_DEVICE(&s->cc_cfg), errp)) {
        g_free(g);
        return false;
    }
    /*
     * The CLEC's C7x outputs to the cores present (appendix sheet 2:
     * C7X_COREPAC(4 + k)_EVENT_OUT_OUT_0..5 to C71SSk_CORE0
     * MSMC_C7X_EVT_IN_0..5); a part without C71SSk leaves them open
     */
    for (int k = 0; k < ti_j784s4_c7x_num(s); k++) {
        DeviceState *c7x = DEVICE(&s->c7x[k]);

        for (int e = 0; e < TI_J784S4_C7X_CLEC_EVTS; e++) {
            qemu_irq in = qdev_get_gpio_in_named(c7x, TI_J784S4_C7X_CLEC_EVT,
                                                 e);

            qdev_connect_gpio_out_named(DEVICE(&s->clec), TI_K3_CLEC_C7X_EVT,
                                        k * TI_K3_CLEC_C7X_EVTS + e, in);
        }
    }
    g->s = s;
    g->dru = sysbus_mmio_get_region(SYS_BUS_DEVICE(&s->clec), 0);
    g->base = J784S4_CLEC_BASE;
    g->what = "the CLEC";
    /*
     * owned by the CLEC, so the MAIN reset's scan (j784s4_domain_range())
     * still finds the CLEC at 0x78000000 and resets it
     */
    memory_region_init_io(&g->mr, OBJECT(&s->clec), &ti_j784s4_clec_gate_ops,
                          g, "clec-gate", memory_region_size(g->dru));
    /* a pass-through: the CLEC's own region keeps its re-entrancy guard */
    g->mr.disable_reentrancy_guard = true;
    memory_region_add_subregion(get_system_memory(), J784S4_CLEC_BASE,
                                &g->mr);
    memory_region_add_subregion(get_system_memory(), J784S4_CC_CFG_BASE,
                                sysbus_mmio_get_region(
                                    SYS_BUS_DEVICE(&s->cc_cfg), 0));
    return true;
}

/* A GIC SPI input (SPI n = INTID n + 32): to the GIC and the CLEC */
static void ti_j784s4_gic_spi_tap(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;

    s->gic_spi_handler(s->gic_spi_opaque, n, level);
    qemu_set_irq(qdev_get_gpio_in(DEVICE(&s->clec), n + GIC_INTERNAL), level);
}

/*
 * The CLEC's lines (appendix J784S4_Appendix_Public_20250628 sheets 1 and
 * 2; TRM SPRUJ52E 9.2.2.1 "Shares SPI input events with GIC", Table 9-2):
 * - inputs: every GIC500SS_SPI_IN_n line is also the CLEC's
 *   SOC_EVENTS_IN_IN_n (the appendix lists the same 680 sources under
 *   both; the CLEC has 0-7 more: 0, 2, 4, 6 CTRL_MMR0 IPC_SET0-3, wired
 *   in ti_j784s4_ctrlmmr_irqs(), and 1, 3, 5, 7 RTI16-19's WWD
 *   interrupts (watchdog9-12, no GIC line), wired with the RTIs). The
 *   GIC's SPI inputs are tapped (their handler is wrapped in place, so
 *   lines connected before and after this all reach both; qtest's
 *   irq_intercept_in observes them as before). Not wired: the CLEC's
 *   named inputs of sheet 1 (the A72SS0/1 ECC aggregators' pulse lines,
 *   so those outputs go nowhere, ARM_n EVENTO and PBIST, the C7x
 *   COREPAC IPC and ECC, DRU, GICNSS ECC and MSMC PBIST lines).
 * - SOC_EVENTS_OUT_LEVEL_k: GIC SPI_IN 512 + k (k 0-31) and 736 + k - 32
 *   (k 32-63), which the tap brings back as SOC_EVENTS_IN of the same
 *   number. Not wired: their copies to the R5F VIMs (INTR_IN 412-427 of
 *   the MAIN cores, 7 of the MCU cores').
 * - ESM_EVENTS_OUT_LEVEL_k to ESM0's level inputs (the appendix's map),
 *   and Table 9-2's sources that the machine has: the A72SS0/1 CORE0-3 and
 *   COMMON (COREPAC) ECC aggregators' levels (output 0 corrected, 1
 *   uncorrected), the C71SS0-3 aggregators', MSMC_ECC_AGGR0/1's and the
 *   GIC500SS's: its ECC aggregator (62 uncorrected, 63 corrected) and the
 *   VBUSM_TO_GASKET pulse (61, with GIC_AXIM_ERR: ti_j784s4_gic_links()),
 *   the AW4-7 MSMC1 aggregators (j784s4_cc_msmc1_ecc[]), MSMC_ECCAGGR2,
 *   MSMC_DDR1-3 and MSMC2_ECCAGGR0/1 (j784s4_cc_ecc_aggr[]). The PBIST
 *   sources: ti_j784s4_cc_pbist_links().
 * HW-VERIFY(c7x): the CLEC's SOC_EVENTS_IN_IN_n, the same line as GIC500SS_SPI_IN_n, is CLEC event n (MRR_n, EFR bit n), for n = 32-991; TI: the appendix gives each source the same n under both instances and TRM 9.2.2.1 says the CLEC shares the GIC's SPI inputs, no document gives CLEC event numbers; TI U-Boot (ti-u-boot-2025.01 j784s4_init.c) programs slots 512/513 as CLEC_ARM_COREPAC0/1_SLOT (the A72 clusters' EVENTO), where this reading puts SOC_EVENTS_IN 512/513 (SoC out 0/1 coming back), and a TI forum thread reports an offset of 992 added by TI's C7x IPC driver; check: from a secure master (CCS JTAG on MCU R5F core 0), MRRs at reset, raise TIMER0's interrupt (0x02400024 = 2, 0x0240002C = 2) and scan EFR_0..63 (0x7800A000-0x7800A0FC): bit 0 of EFR_8 (event 256) means the model is right, bit 0 of EFR_39 (event 1248) means SoC events sit at n + 992
 * HW-VERIFY(c7x): ESM_EVENTS_OUT_LEVEL_7/8 are the OR of the uncorrected/corrected levels of all four A72SS0 CORE ECC aggregators (14/15 the same for A72SS1), 11/12 and 16/17 the A72SS0/1 COMMON (COREPAC) aggregator's, whatever the MRRs hold; TI: TRM Table 9-2 maps ARM0_ECC_ECCAGGR0/1/2/3_UNCORRECTED/CORRECTED_ERR_LEVEL to out 7/8 (ARM1 14/15, COREPAC 11/12 and 16/17), the appendix wires into the CLEC only CORE0/2/3's uncorrected and CORE1's corrected level of A72SS0 (CORE0's named CORRECTED), A72SS1 CORE0-3 uncorrected; check: on an EVM with the ESM's pin not armed, set 0x4D20010980 (A72SS0 CORE1 ECC_AGGR DED_ENABLE_SET_REG0) bit 0 and 0x4D20010940 (DED_STATUS_REG0) bit 0, read ESM0 RAW 0x00700420 (group 1): bit 23 (event 55) set means out 7 takes CORE1's uncorrected level as the model does
 */
static bool ti_j784s4_clec_links(TIJ784S4State *s, Error **errp)
{
    /* appendix sheet 2: ESM_EVENTS_OUT_LEVEL_k -> ESM0 level input */
    static const struct { uint8_t out; uint8_t esm; } esm_map[] = {
        { 0, 48 }, { 1, 49 }, { 2, 50 }, { 3, 51 }, { 4, 52 }, { 5, 53 },
        { 6, 54 }, { 7, 55 }, { 8, 56 }, { 9, 57 }, { 10, 58 }, { 11, 59 },
        { 12, 60 }, { 13, 61 }, { 14, 62 }, { 15, 63 }, { 16, 64 },
        { 17, 65 }, { 18, 66 }, { 19, 67 }, { 20, 68 }, { 21, 134 },
        { 22, 135 }, { 23, 136 }, { 24, 137 }, { 35, 69 }, { 36, 70 },
        { 37, 71 }, { 38, 72 }, { 39, 73 }, { 40, 74 }, { 41, 75 },
        { 42, 76 }, { 43, 77 }, { 44, 78 }, { 45, 79 }, { 46, 80 },
        { 47, 81 }, { 48, 82 }, { 49, 83 }, { 50, 84 }, { 51, 85 },
        { 52, 86 }, { 53, 91 }, { 54, 92 }, { 55, 98 }, { 56, 99 },
        { 57, 100 }, { 58, 101 }, { 59, 102 }, { 60, 87 }, { 61, 88 },
        { 62, 89 }, { 63, 90 },
    };
    /* Table 9-2: aggregator, its ESM out (corrected, uncorrected), source */
    static const struct {
        const char *name;
        uint8_t out[2];
        uint8_t src;
    } esm_src[] = {
        { "compute_cluster0_a72ss0_core0_ecc_aggr", { 8, 7 }, 0 },
        { "compute_cluster0_a72ss0_core1_ecc_aggr", { 8, 7 }, 1 },
        { "compute_cluster0_a72ss0_core2_ecc_aggr", { 8, 7 }, 2 },
        { "compute_cluster0_a72ss0_core3_ecc_aggr", { 8, 7 }, 3 },
        { "compute_cluster0_a72ss0_common_ecc_aggr", { 12, 11 }, 0 },
        { "compute_cluster0_a72ss1_core0_ecc_aggr", { 15, 14 }, 0 },
        { "compute_cluster0_a72ss1_core1_ecc_aggr", { 15, 14 }, 1 },
        { "compute_cluster0_a72ss1_core2_ecc_aggr", { 15, 14 }, 2 },
        { "compute_cluster0_a72ss1_core3_ecc_aggr", { 15, 14 }, 3 },
        { "compute_cluster0_a72ss1_common_ecc_aggr", { 17, 16 }, 0 },
        /* appendix sheet 1: C71SS0-3 are C7X_4-7 */
        { "compute_cluster0_c71ss0_ecc_aggr_0", { 36, 35 }, 0 },
        { "compute_cluster0_c71ss1_ecc_aggr_0", { 39, 38 }, 0 },
        { "compute_cluster0_c71ss2_ecc_aggr_0", { 42, 41 }, 0 },
        { "compute_cluster0_c71ss3_ecc_aggr_0", { 45, 44 }, 0 },
        /* HW-VERIFY(c7x): Table 9-2's MSMC_ECCAGGR0/1 (CLEC ESM out 0/1, 2/3: ESM0 48/49, 50/51) are COMPUTE_CLUSTER0's MSMC_ECC_AGGR0/1 at 0x4D20000000/0x4D20000400, uncorrected on the even output; TI: Table 9-2 names only MSMC_ECCAGGR0/1/2, the appendix lists no MSMC aggregator line to the CLEC; check: write 1 to 0x4D20000180 (DED_ENABLE_SET0) and 0x4D20000140 (DED_STATUS0) of MSMC_ECC_AGGR0, read ESM0 RAW1 0x00700420 (expected bit 16, input 48) */
        { "compute_cluster0_msmc_ecc_aggr0", { 1, 0 }, 0 },
        { "compute_cluster0_msmc_ecc_aggr1", { 3, 2 }, 0 },
        /*
         * Table 9-2: AW4-7_MSMC_ECCAGGR0/1 (the AW4-7 MSMC1 ECC0/ECC1
         * aggregators of sheet 57, j784s4_cc_msmc1_ecc[]) share one pair of
         * outputs per AW: 9/10, 19/20, 21/22, 23/24 (uncorrected, corrected)
         */
        { "compute_cluster0_aw4_msmc1_ecc_aggr0", { 10, 9 }, 0 },
        { "compute_cluster0_aw4_msmc1_ecc_aggr1", { 10, 9 }, 1 },
        { "compute_cluster0_aw5_msmc1_ecc_aggr0", { 20, 19 }, 0 },
        { "compute_cluster0_aw5_msmc1_ecc_aggr1", { 20, 19 }, 1 },
        { "compute_cluster0_aw6_msmc1_ecc_aggr0", { 22, 21 }, 0 },
        { "compute_cluster0_aw6_msmc1_ecc_aggr1", { 22, 21 }, 1 },
        { "compute_cluster0_aw7_msmc1_ecc_aggr0", { 24, 23 }, 0 },
        { "compute_cluster0_aw7_msmc1_ecc_aggr1", { 24, 23 }, 1 },
        /*
         * Table 9-2: MSMC_ECCAGGR2 (4/5), MSMC_DDR1-3 (47/48, 49/50, 51/52),
         * MSMC2_ECCAGGR0/1 (57/58, 59/60), uncorrected first: the
         * aggregators of j784s4_cc_ecc_aggr[]
         */
        { "compute_cluster0_msmc_ecc_aggr2", { 5, 4 }, 0 },
        { "compute_cluster0_msmc_ecc_aggr3", { 48, 47 }, 0 },
        { "compute_cluster0_msmc_ecc_aggr4", { 50, 49 }, 0 },
        { "compute_cluster0_msmc_ecc_aggr5", { 52, 51 }, 0 },
        { "compute_cluster0_msmc2_ecc_aggr0", { 58, 57 }, 0 },
        { "compute_cluster0_msmc2_ecc_aggr1", { 60, 59 }, 0 },
        /*
         * TRM 9.2.1.2.5 GIC_ECC_AGGR: COMPUTE_CLUSTER0_CFG_WRAP_0's
         * aggregator at 0x4D200C0000 (TRM Table 2-1 VBUSP_GICSS_ECC_AGGR)
         */
        /* HW-VERIFY(gic): CLEC ESM_EVENTS_OUT_LEVEL_62/63 (ESM0 level inputs 89/90) follow the uncorrected/corrected level of the GIC ECC aggregator at 0x4D200C0000; TI: TRM Table 9-2 names its pulse outputs (GIC500SS_ECC_AGGR_UNCORR/CORR_PLS_INTR), Table 6-2 its level outputs (gic500ss_ecc_aggr_uncorr/corr_lvl_intr), the appendix wires all four to the CLEC; check: on an EVM write 1 to 0x4D200C0180 (DED_ENABLE_SET_REG0) and 0x4D200C0140 (DED_STATUS_REG0), read ESM0 RAW 0x00700440 bit 25 (input 89), write 1 to ESM0 STS 0x00700444 bit 25 and read RAW again: set again means a level (the model), clear means a pulse */
        { "compute_cluster0_cfg_wrap_0_ecc_aggr", { 63, 62 }, 0 },
    };
    DeviceState *clec = DEVICE(&s->clec);
    DeviceState *gic = DEVICE(&s->gic);

    for (int k = 0; k < TI_K3_CLEC_SOC_OUTS; k++) {
        int intid = k < 32 ? 512 + k : 736 + k - 32;

        qdev_connect_gpio_out_named(clec, TI_K3_CLEC_SOC_OUT, k,
                                    qdev_get_gpio_in(gic,
                                                     intid - GIC_INTERNAL));
    }
    for (int i = 0; i < ARRAY_SIZE(esm_map); i++) {
        qdev_connect_gpio_out_named(clec, TI_K3_CLEC_ESM_OUT, esm_map[i].out,
                                    qdev_get_gpio_in(s->esm[TI_J784S4_ESM_MAIN],
                                                     esm_map[i].esm));
    }
    for (int i = 0; i < ARRAY_SIZE(esm_src); i++) {
        Object *o = object_resolve_path_component(OBJECT(s), esm_src[i].name);

        if (!o) {
            error_setg(errp, "j784s4: no %s for the CLEC", esm_src[i].name);
            return false;
        }
        for (int k = 0; k < 2; k++) {
            sysbus_connect_irq(SYS_BUS_DEVICE(o), k,
                               qdev_get_gpio_in_named(clec, TI_K3_CLEC_ESM_SRC,
                                                      esm_src[i].out[k] *
                                                      TI_K3_CLEC_ESM_SRCS +
                                                      esm_src[i].src));
        }
    }
    /*
     * The tap rests on hw/core/irq.h's IRQState fields, not on an API:
     * each SPI input's handler and opaque are swapped for
     * ti_j784s4_gic_spi_tap and s, the GIC's own pair (the same for every
     * SPI, asserted) kept in s->gic_spi_handler/opaque. The qemu_irq
     * objects stay the same, so lines connected before and after reach
     * both; a change of IRQState breaks it here, at build or at the assert.
     */
    for (int i = 0; i < TI_J784S4_GIC_NUM_SPI; i++) {
        qemu_irq irq = qdev_get_gpio_in(gic, i);

        if (!i) {
            s->gic_spi_handler = irq->handler;
            s->gic_spi_opaque = irq->opaque;
        }
        assert(irq->handler == s->gic_spi_handler &&
               irq->opaque == s->gic_spi_opaque && irq->n == i);
        irq->handler = ti_j784s4_gic_spi_tap;
        irq->opaque = s;
    }
    return true;
}

/*
 * The compute cluster's 13 PBISTs (COMPUTE_CLUSTER0_CFG_WRAP_0, workbook
 * sheet 57; TRM SPRUJ52E Table 5-86; j784s4_pbist[] "msmc_pbist0" on):
 * - DFT_PBIST_CPU (output 0, the done line): the CLEC's
 *   MSMC_PBIST_CPU_INTR_OUT_0, MCU_R5FSS0 cores 0 and 1 INTR_IN 290
 *   (appendix sheet 2), as the OR of the 13 done lines.
 * - DFT_PBIST_SAFETY_ERROR (output 1): the CLEC's ESM sources of TRM
 *   Table 6-2 (ESM_EVENTS_OUT_LEVEL 6 MSMC, 13/55 A72SS0 PBIST 0/1, 18/56
 *   A72SS1 PBIST 0/1, 37/40/43/46 C7X_4-7 = C71SS0-3), which
 *   ti_j784s4_clec_links() takes to ESM0 54, 61, 98, 66, 99, 71, 74, 77,
 *   80. Table 6-2 has no line for the AW4-7 MSMC1 PBISTs: not wired. The
 *   PBIST model never raises this output (see ti-k3-safety.c).
 */
/* HW-VERIFY(safety): the CLEC's MSMC_PBIST_CPU_INTR_OUT_0 (MCU_R5FSS0 cores 0/1 INTR_IN 290) is the OR of the done lines of all 13 compute cluster PBISTs (MSMC, A72SS0/1 0/1, C71SS0-3, AW4-7 MSMC1), level, low again when each started instance has PACT written 0; TI: the appendix gives A72SS0/1 DFT_PBIST_CPU_OUT_0 into the CLEC (ARM_0/1_PBIST_CPU_INTR_IN_0) and only this one PBIST line out of it, no line for the C71SS/MSMC PBISTs, and no text on how the CLEC combines them; check: from the MCU R5F with VIM 290 unmasked, run TI's positive test (Table 5-135: ALGO 3, RINFO 00FFFC00_0FFFC000, DLR 14h) on 0x4D10010000 and then on 0x4D100C0000 (Table 5-128's vector on AW7 MSMC1_PBIST7), each followed by PACT 0: the VIM raw status of 290 (MCU_R5FSS0_VIM 0x40F80520 bit 2) set after each run means the model is right */
/* HW-VERIFY(safety): Table 6-2's msmc/arm0/arm1/c7x_4-7 dft_pbist_safety_error_intr are the safety-error outputs of the PBISTs at 0x4D10000000 (msmc), 0x4D10010000/0x4D10010400 (arm0 pbist_0/1), 0x4D10020000/0x4D10020400 (arm1 pbist_0/1), 0x4D10050000-0x4D10080000 (c7x_4-7); TI: Table 6-2 names the lines, Table 5-86 the instances, the appendix only A72SS0/1_DFT_PBIST_SAFETY_ERROR_OUT_0 (one per A72SS), and no document says when a PBIST raises it (the model never does); check: run TI's negative test (Table 5-87, DLR 10h) on 0x4D10010000 and read ESM0 RAW1 (0x00700420) bit 29 (input 61, CLEC out 13): still 0 means a failing test run does not raise it (the model), set means it does */
static bool ti_j784s4_cc_pbist_links(TIJ784S4State *s, Error **errp)
{
    static const struct {
        const char *name;
        int esm_out;        /* Table 6-2 ESM_EVENTS_OUT_LEVEL, -1: none */
    } pb[] = {
        { "msmc_pbist0", 6 },
        { "a72_0_pbist0", 13 }, { "a72_0_pbist1", 55 },
        { "a72_1_pbist0", 18 }, { "a72_1_pbist1", 56 },
        { "c7x_0_pbist", 37 }, { "c7x_1_pbist", 40 },
        { "c7x_2_pbist", 43 }, { "c7x_3_pbist", 46 },
        { "c7x_0_msmc_pbist", -1 }, { "c7x_1_msmc_pbist", -1 },
        { "c7x_2_msmc_pbist", -1 }, { "c7x_3_msmc_pbist", -1 },
    };
    enum { CC_PBIST_VIM = 290 };    /* MCU_R5FSS0_CORE0/1_INTR_IN_290 */
    DeviceState *clec = DEVICE(&s->clec);
    DeviceState *gate = qdev_new(TYPE_OR_IRQ);
    int cores = MIN((int)s->r5f_num, 2);    /* cores 0, 1: MCU R5FSS0 */

    object_property_add_child(OBJECT(s), "cc-pbist-done-or", OBJECT(gate));
    qdev_prop_set_uint16(gate, "num-lines", ARRAY_SIZE(pb));
    if (!qdev_realize_and_unref(gate, NULL, errp)) {
        return false;
    }
    for (int i = 0; i < ARRAY_SIZE(pb); i++) {
        Object *o = object_resolve_path_component(OBJECT(s), pb[i].name);

        if (!o) {
            error_setg(errp, "j784s4: no %s for the CLEC", pb[i].name);
            return false;
        }
        sysbus_connect_irq(SYS_BUS_DEVICE(o), 0, qdev_get_gpio_in(gate, i));
        if (pb[i].esm_out >= 0) {
            sysbus_connect_irq(SYS_BUS_DEVICE(o), 1,
                               qdev_get_gpio_in_named(clec, TI_K3_CLEC_ESM_SRC,
                                                      pb[i].esm_out *
                                                      TI_K3_CLEC_ESM_SRCS));
        }
    }
    if (cores) {
        DeviceState *split = qdev_new(TYPE_SPLIT_IRQ);

        object_property_add_child(OBJECT(s), "cc-pbist-done-split",
                                  OBJECT(split));
        qdev_prop_set_uint16(split, "num-lines", cores);
        if (!qdev_realize_and_unref(split, NULL, errp)) {
            return false;
        }
        qdev_connect_gpio_out(gate, 0, qdev_get_gpio_in(split, 0));
        for (int c = 0; c < cores; c++) {
            qdev_connect_gpio_out(split, c,
                                  qdev_get_gpio_in(DEVICE(&s->r5[c].vim),
                                                   CC_PBIST_VIM));
        }
    }
    return true;
}

/*
 * The GIC-500's other outputs (TRM SPRUJ52E 9.2.1.2.4 Table 9-1):
 * - GIC_AXIM_ERR (j784s4_gic_axim_ops): ESM0 pulse input 660, and the
 *   CLEC's ESM source GIC500SS_VBUSM_TO_GASKET (Table 9-2 out 61, source 0
 *   of esm-src 61).
 * - GIC_PWRm_WAKE_REQUEST_n, one per A72 (cluster m, core n: GIC CPU
 *   4m + n), the GIC's "wake-request" n (gicv3_update_wake()): to every
 *   R5F core's VIM (appendix sheet 2, COMPUTE_CLUSTER0_GIC_OUTPUT_WAKER_GIC
 *   _PWRm_WAKE_REQUEST_OUT_n): MCU_R5FSS0 cores 0/1 INTR_IN 144, 145,
 *   352-357; the MAIN R5FSS0-2 cores INTR_IN 370-373, 380-383. They reach
 *   no ESM. A core that is not a CPU here (machine property r5f=) gets
 *   none.
 * - GIC_ECC_FATAL (ESM0 661): no source (no ITS cache RAM).
 */
/* HW-VERIFY(gic): CLEC ESM_EVENTS_OUT_LEVEL_61 (GIC500SS_VBUSM_TO_GASKET, ESM0 input 88) pulses with GIC_AXIM_ERR, on an error response to the GIC's own master accesses; TI: TRM Tables 9-2 and 6-2 name only the source, no text says what raises it (the master-side AXI2VBUSM bridge assumed; the slave-side VBUSM2AXI bridge is the other reading, and QEMU's GIC never answers an access with an error); check: on an EVM with the ITS disabled write 0x80000000 to 0x01820084 and 0x00001000 to 0x01820080 (GITS_CBASER, Valid, queue at the hole 0x1000), 1 to 0x01820000 (GITS_CTLR.Enabled), 0x20 to 0x01820088 (GITS_CWRITER), read ESM0 RAW 0x00700440 bit 24 (input 88) and 0x00700680 bit 20 (input 660, GIC_AXIM_ERR) */
/* HW-VERIFY(sleep): a GIC wake request line is high while its A72's GICR_WAKER.ProcessorSleep is 1 and the redistributor holds a pending, enabled interrupt of an enabled group for it, whatever that core's ICC_PMR and running priority, and it is a level at the R5F VIM inputs (active high); TI: TRM 9.2.1.2.4 Table 9-1 "an interrupt is pending for a processor that has set the PROCESSORSLEEP bit", silent on priority masking and polarity; check: on an EVM from the MCU R5F (CCS), with A72 core 0 in WFI after GICR_WAKER (0x01900014) bit 1 set, set GICD_ISPENDR for an enabled SPI routed to core 0 and read the MCU VIM RAW of input 144 (0x40F80400 + 4 * 0x20, bit 16); clear the SPI's pending bit and read the VIM's input level again */
static bool ti_j784s4_gic_links(TIJ784S4State *s, Error **errp)
{
    static const uint16_t wake_vim[2][TI_J784S4_A72_NUM] = {
        { 144, 145, 352, 353, 354, 355, 356, 357 },     /* MCU R5FSS0 */
        { 370, 371, 372, 373, 380, 381, 382, 383 },     /* MAIN R5FSS0-2 */
    };
    DeviceState *gic = DEVICE(&s->gic);

    s->gic_axim_err[0] = qdev_get_gpio_in(s->esm[TI_J784S4_ESM_MAIN], 660);
    s->gic_axim_err[1] = qdev_get_gpio_in_named(DEVICE(&s->clec),
                                                TI_K3_CLEC_ESM_SRC,
                                                61 * TI_K3_CLEC_ESM_SRCS);
    if (!s->r5f_num) {
        return true;
    }
    for (int i = 0; i < s->a72_num; i++) {
        g_autofree char *nm = g_strdup_printf("gic-wake%d-split", i);
        DeviceState *split = qdev_new(TYPE_SPLIT_IRQ);

        object_property_add_child(OBJECT(s), nm, OBJECT(split));
        qdev_prop_set_uint16(split, "num-lines", s->r5f_num);
        if (!qdev_realize_and_unref(split, NULL, errp)) {
            return false;
        }
        qdev_connect_gpio_out_named(gic, "wake-request", i,
                                    qdev_get_gpio_in(split, 0));
        for (int c = 0; c < s->r5f_num; c++) {
            qdev_connect_gpio_out(split, c,
                                  qdev_get_gpio_in(DEVICE(&s->r5[c].vim),
                                                   wake_vim[c >= 2][i]));
        }
    }
    return true;
}

/*
 * The four LPDDR4 DDRSS controllers ("ti,j721s2-ddrss", TI U-Boot
 * 11.02.18 k3-j784s4-j742s2-ddr.dtsi): cfg 0x02990000 + 0x20000 * i,
 * ss_cfg 0x02980000 + 0x20000 * i, and the frequency handshake window
 * ctrl_mmr_lp4 at 0x00114000 they share (0x100 as the dts gives it),
 * an overlay of CTRL_MMR0 partition 5 (ti_k3_ctrlmmr_add_overlay()), so
 * that a write obeys what TRM SPRUJ52E 5.1.2.3 and 5.1.2.4 say of every
 * partition register: refused with LOCK_ERR while LOCK5_KICK0/1 hold no
 * keys, refused with PROXY_ERR at Proxy0 while CLAIMREG_P5_R0-R1 claim
 * it, and served again at its Proxy1 copy 0x00116000 (sheet 76's
 * *_PROXY rows); MULTI_DDR_CFG0/1 and DDR_CFG_LOAD above it
 * (0x114100-0x114110) are CTRL_MMR0 stubs with the sheet's resets 4, 1
 * and 0 (l.26512, 26663, 26966). For TI's R5 SPL, which initialises the
 * DDR; the A72 paths never touch them (QEMU stands in for that SPL).
 */
#define J784S4_DDRSS_CFG_BASE       0x02990000ULL
#define J784S4_DDRSS_SS_BASE        0x02980000ULL
#define J784S4_DDRSS_STRIDE         0x20000ULL
#define J784S4_DDRSS_LP4_BASE       0x00114000ULL
/* DDRSSn_ECC_AGGR_CTL/VBUS/CFG, 1 KB each (TRM Table 2-1 l.3402-3413) */
#define J784S4_DDRSS_ECC_BASE       0x4d200b0000ULL

static bool ti_j784s4_realize_ddrss(TIJ784S4State *s, Error **errp)
{
    SysBusDevice *sbd = SYS_BUS_DEVICE(&s->ddrss);
    /*
     * J742S2: DDRSS0-1 only (SPRSPB4C Table 4-1: DDRSS2/3 "No"; TI U-Boot
     * 11.02.18 j784s4_init.c MAX_DDR_CONTROLLERS 2 for J742S2); TDA4xP:
     * DDRSS0-2 (SPRSP79D Table 4-1: DDRSS3 "No" on TDA4VP88/AP88); the
     * other windows stay with the catch-all map.
     */
    int n = ti_j784s4_ddrss_num(s);

    qdev_prop_set_uint32(DEVICE(sbd), "num-inst", n);
    if (!sysbus_realize(sbd, errp)) {
        return false;
    }
    for (int i = 0; i < n; i++) {
        memory_region_add_subregion(get_system_memory(),
                                    J784S4_DDRSS_CFG_BASE +
                                    i * J784S4_DDRSS_STRIDE,
                                    sysbus_mmio_get_region(sbd, i));
        memory_region_add_subregion(get_system_memory(),
                                    J784S4_DDRSS_SS_BASE +
                                    i * J784S4_DDRSS_STRIDE,
                                    sysbus_mmio_get_region(sbd, n + i));
    }
    ti_k3_ctrlmmr_add_overlay(TI_K3_CTRLMMR(s->main_ctrlmmr),
                              J784S4_DDRSS_LP4_BASE - J784S4_CTRL_MMR0,
                              sysbus_mmio_get_region(sbd, 2 * n));
    for (int i = 0; i < n; i++) {
        memory_region_add_subregion(get_system_memory(),
                                    J784S4_DDRSS_ECC_BASE +
                                    i * TI_J7_DDRSS_ECC_SIZE,
                                    sysbus_mmio_get_region(sbd,
                                                           2 * n + 1 + i));
    }
    return true;
}

/*
 * DDR0-3 outputs (TI appendix 002-interrupts-outputs.csv): the GIC SPI,
 * the MAIN R5 cores' VIM input and the MAIN2MCU level router input of
 * CONTROLLER, V2A_OTHER_ERR, HS_PHY_GLOBAL_ERROR, PLL_FREQ_CHANGE_REQ;
 * the ESM0 level input of HS_PHY_GLOBAL_ERROR, the global errors, the
 * DRAM ECC levels and the CTL/VBUS/CFG ECC aggregators' levels. The
 * CLEC copies of the GIC SPIs come with the GIC lines
 * (ti_j784s4_clec_links()).
 */
static const struct {
    int16_t gic, r5, m2m, esm;  /* gic: INTID (SPI_IN_n), input n - 32 */
} j784s4_ddrss_irq[TI_J7_DDRSS_MAX_INST][TI_J7_DDRSS_IRQS] = {
#define DDR_IRQS(c, v, h, p, f, nf, dc, du, cc, cu, vc, vu, fc, fu) { \
        [TI_J7_DDRSS_IRQ_CONTROLLER] = c, \
        [TI_J7_DDRSS_IRQ_V2A_OTHER_ERR] = v, \
        [TI_J7_DDRSS_IRQ_HS_PHY_GLOBAL_ERROR] = h, \
        [TI_J7_DDRSS_IRQ_PLL_FREQ_CHANGE_REQ] = p, \
        [TI_J7_DDRSS_IRQ_GLOBAL_ERROR_FATAL] = { -1, -1, -1, f }, \
        [TI_J7_DDRSS_IRQ_GLOBAL_ERROR_NONFATAL] = { -1, -1, -1, nf }, \
        [TI_J7_DDRSS_IRQ_DRAM_ECC_CORR] = { -1, -1, -1, dc }, \
        [TI_J7_DDRSS_IRQ_DRAM_ECC_UNCORR] = { -1, -1, -1, du }, \
        [TI_J7_DDRSS_IRQ_CTL_ECC_CORR] = { -1, -1, -1, cc }, \
        [TI_J7_DDRSS_IRQ_CTL_ECC_UNCORR] = { -1, -1, -1, cu }, \
        [TI_J7_DDRSS_IRQ_VBUS_ECC_CORR] = { -1, -1, -1, vc }, \
        [TI_J7_DDRSS_IRQ_VBUS_ECC_UNCORR] = { -1, -1, -1, vu }, \
        [TI_J7_DDRSS_IRQ_CFG_ECC_CORR] = { -1, -1, -1, fc }, \
        [TI_J7_DDRSS_IRQ_CFG_ECC_UNCORR] = { -1, -1, -1, fu }, }
    DDR_IRQS(((typeof(j784s4_ddrss_irq[0][0])){ 248, 313, 10, -1 }),
             ((typeof(j784s4_ddrss_irq[0][0])){ 249, 314, 11, -1 }),
             ((typeof(j784s4_ddrss_irq[0][0])){ 250, 315, 12, 34 }),
             ((typeof(j784s4_ddrss_irq[0][0])){ 251, 316, 9, -1 }),
             33, 32, 298, 299, 294, 295, 296, 297, 292, 293),
    DDR_IRQS(((typeof(j784s4_ddrss_irq[0][0])){ 252, 350, 64, -1 }),
             ((typeof(j784s4_ddrss_irq[0][0])){ 253, 351, 65, -1 }),
             ((typeof(j784s4_ddrss_irq[0][0])){ 254, 352, 66, 37 }),
             ((typeof(j784s4_ddrss_irq[0][0])){ 255, 353, 63, -1 }),
             36, 35, 350, 351, 346, 347, 348, 349, 344, 345),
    DDR_IRQS(((typeof(j784s4_ddrss_irq[0][0])){ 276, 392, 201, -1 }),
             ((typeof(j784s4_ddrss_irq[0][0])){ 277, 393, 202, -1 }),
             ((typeof(j784s4_ddrss_irq[0][0])){ 278, 394, 203, 399 }),
             ((typeof(j784s4_ddrss_irq[0][0])){ 279, 395, 200, -1 }),
             398, 397, 358, 359, 354, 355, 356, 357, 352, 353),
    DDR_IRQS(((typeof(j784s4_ddrss_irq[0][0])){ 566, 388, 149, -1 }),
             ((typeof(j784s4_ddrss_irq[0][0])){ 567, 389, 150, -1 }),
             ((typeof(j784s4_ddrss_irq[0][0])){ 568, 390, 151, 290 }),
             ((typeof(j784s4_ddrss_irq[0][0])){ 569, 391, 148, -1 }),
             289, 288, 270, 271, 266, 267, 268, 269, 264, 265),
#undef DDR_IRQS
};

static bool ti_j784s4_ddrss_irqs(TIJ784S4State *s, Error **errp)
{
    DeviceState *m2m = DEVICE(&s->intr[TI_J784S4_INTR_MAIN2MCU_LVL]);
    /* J742S2: DDRSS0-1, TDA4xP: DDRSS0-2, as in ti_j784s4_realize_ddrss() */
    int inst = ti_j784s4_ddrss_num(s);

    for (int i = 0; i < inst; i++) {
        for (int k = 0; k < TI_J7_DDRSS_IRQS; k++) {
            int n = i * TI_J7_DDRSS_IRQS + k;
            g_autofree char *what = g_strdup_printf("ddr%d-out%d", i, k);
            const typeof(j784s4_ddrss_irq[0][0]) *d = &j784s4_ddrss_irq[i][k];
            bool ok = true;

            if (d->gic >= 0) {
                ok = ti_j784s4_irq_add_sink(s, DEVICE(&s->ddrss),
                                            SYSBUS_DEVICE_GPIO_IRQ, n,
                                            qdev_get_gpio_in(DEVICE(&s->gic),
                                                             d->gic -
                                                             GIC_INTERNAL),
                                            what, errp);
            }
            for (int c = 2; ok && d->r5 >= 0 && c < (int)s->r5f_num; c++) {
                g_autofree char *w = g_strdup_printf("%s-r5-%d", what, c);

                ok = ti_j784s4_irq_add_sink(s, DEVICE(&s->ddrss),
                                            SYSBUS_DEVICE_GPIO_IRQ, n,
                                            qdev_get_gpio_in(
                                                DEVICE(&s->r5[c].vim), d->r5),
                                            w, errp);
            }
            if (ok && d->m2m >= 0) {
                g_autofree char *w = g_strdup_printf("%s-m2m", what);

                ok = ti_j784s4_irq_add_sink(s, DEVICE(&s->ddrss),
                                            SYSBUS_DEVICE_GPIO_IRQ, n,
                                            qdev_get_gpio_in(m2m, d->m2m),
                                            w, errp);
            }
            if (ok && d->esm >= 0) {
                g_autofree char *w = g_strdup_printf("%s-esm", what);

                ok = ti_j784s4_irq_add_sink(s, DEVICE(&s->ddrss),
                                            SYSBUS_DEVICE_GPIO_IRQ, n,
                                            qdev_get_gpio_in(
                                                s->esm[TI_J784S4_ESM_MAIN],
                                                d->esm), w, errp);
            }
            if (!ok) {
                return false;
            }
        }
    }
    return true;
}

/*
 * The NAVSS register blocks around the UDMAPs (hw/dma/ti-k3-navss-regs.c,
 * stubs): the PSI-L configuration proxies NAVSS0_PSILCFG_0 0x31F78000 and
 * MCU_NAVSS0_PSILCFG_0 0x2A268000 (register workbook sheets 195, 194),
 * the PSI-L subsystems NAVSS0_PSILSS_0 0x31170000 (PID 66C4C900h, CONFIG
 * 1Eh) and MCU_NAVSS0_PSILSS_0 0x285E0000 (66C4B900h, 15h; sheets 197,
 * 196), the peripherals' PSI-L subsystems (MAIN_USART 0x03400000, CPSW
 * 0x03404000, DEBUG 0x03408000, CSI 0x03410000, DMPAC_VPAC 0x0341C000;
 * sheets 154, 71, 83, 73, 94: PID and CONFIG per sheet). The PDMA5-7
 * register windows (their ECC aggregators) are ti_j784s4_pdma_ecc()'s.
 * Runs after the UDMAPs.
 */
static bool ti_j784s4_realize_navss_regs(TIJ784S4State *s, Error **errp)
{
    static const struct {
        const char *type, *name;
        hwaddr base;
        uint32_t pid, config;
        bool mcu;
    } blk[] = {
        { "ti-k3-psilcfg", "main-psilcfg", 0x31f78000, 0x66c00100, 0, false },
        { "ti-k3-psilcfg", "mcu-psilcfg", 0x2a268000, 0x66c00100, 0, true },
        { "ti-k3-psilss", "main-psilss", 0x31170000, 0x66c4c900, 0x1e, false },
        { "ti-k3-psilss", "mcu-psilss", 0x285e0000, 0x66c4b900, 0x15, true },
        /* the peripherals' PSI-L subsystems (sheets 154, 71, 83, 73, 94) */
        { "ti-k3-psilss", "usart-psilss", 0x03400000, 0x66c49100, 5, false },
        { "ti-k3-psilss", "cpsw-psilss", 0x03404000, 0x66c4b900, 5, false },
        { "ti-k3-psilss", "debug-psilss", 0x03408000, 0x66c45900, 3, false },
        { "ti-k3-psilss", "csi-psilss", 0x03410000, 0x66c4c100, 6, false },
        { "ti-k3-psilss", "dmpac-psilss", 0x0341c000, 0x66c4c100, 6, false },
    };

    for (int i = 0; i < ARRAY_SIZE(blk); i++) {
        DeviceState *d = qdev_new(blk[i].type);

        object_property_add_child(OBJECT(s), blk[i].name, OBJECT(d));
        if (!strcmp(blk[i].type, "ti-k3-psilcfg")) {
            object_property_set_link(OBJECT(d), "udmap", blk[i].mcu ?
                                     OBJECT(s->mcu_udmap) :
                                     OBJECT(&s->main_udmap), &error_abort);
        } else if (!strcmp(blk[i].type, "ti-k3-psilss")) {
            qdev_prop_set_uint32(d, "pid", blk[i].pid);
            qdev_prop_set_uint32(d, "config", blk[i].config);
        }
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
            return false;
        }
        sysbus_mmio_map(SYS_BUS_DEVICE(d), 0, blk[i].base);
        if (!strcmp(blk[i].type, "ti-k3-psilss")) {
            /* the link-down event (hw/dma/ti-k3-psilss.c) */
            ti_k3_psilss_set_fabric(TI_K3_PSILSS(d), ti_j784s4_etl, s);
            if (!strcmp(blk[i].name, "main-psilss")) {
                /* NAVSS0_VIRT_ALIAS_0-15_PSILSS0_CFG_MMRS (sheet 197) */
                ti_j784s4_navss_virt_alias(s, sysbus_mmio_get_region(
                                               SYS_BUS_DEVICE(d), 0),
                                           blk[i].base, blk[i].name);
            }
        }
    }
    return true;
}

/*
 * The PSILSS endpoint links (hw/dma/ti-k3-psilss.c "link"[n]) that follow
 * an LPSC of PSC0: endpoint n of CSI_PSILSS0 and DMPAC_VPAC_PSILSS0 in the
 * row order of TRM Tables 10-146 and 10-145 (0 is the stream to NAVSS0),
 * the LPSC from TRM Table 5-11 (the DMSC's ti-dmsc-j784s4-psc.c): CSI
 * TX0 CSI_TX_IF0 56, TX1 CSI_TX_IF1 116, RX0-2 CSI_RX_IF0-2 53-55; VPAC0
 * TC0/TC1 VPAC0 106, VPAC1 TC0/TC1 VPAC1 112, DMPAC DMPAC0 103. The link
 * is up while the LPSC is in Enable ("lpsc-on"; TRM 10.2.9.2.3: an
 * endpoint's reset takes its link down). An "lpsc-on" output already
 * connected keeps its receiver (a split). Endpoint 0 of every PSILSS and
 * the endpoints of the other instances have no LPSC of their own in Table
 * 5-11 and are not driven: their LINK bits read 0.
 */
static void ti_j784s4_psilss_links(TIJ784S4State *s)
{
    static const struct {
        const char *psilss;
        uint8_t ep, lpsc;
    } map[] = {
        { "csi-psilss", 1, 56 }, { "csi-psilss", 2, 116 },
        { "csi-psilss", 3, 53 }, { "csi-psilss", 4, 54 },
        { "csi-psilss", 5, 55 },
        { "dmpac-psilss", 1, 106 }, { "dmpac-psilss", 2, 106 },
        { "dmpac-psilss", 3, 112 }, { "dmpac-psilss", 4, 112 },
        { "dmpac-psilss", 5, 103 },
    };
    static const uint8_t lpscs[] = { 53, 54, 55, 56, 103, 106, 112, 116 };
    DeviceState *psc = DEVICE(&s->main_psc);

    for (int i = 0; i < ARRAY_SIZE(lpscs); i++) {
        qemu_irq old = qdev_get_gpio_out_connector(psc, "lpsc-on", lpscs[i]);
        g_autofree char *name = g_strdup_printf("psilss-lpsc%u-split",
                                                lpscs[i]);
        DeviceState *split = qdev_new(TYPE_SPLIT_IRQ);
        int k = 0, n = old ? 1 : 0;

        for (int j = 0; j < ARRAY_SIZE(map); j++) {
            n += map[j].lpsc == lpscs[i];
        }
        object_property_add_child(OBJECT(s), name, OBJECT(split));
        qdev_prop_set_uint16(split, "num-lines", n);
        qdev_realize_and_unref(split, NULL, &error_abort);
        if (old) {
            qdev_connect_gpio_out(split, k++, old);
        }
        for (int j = 0; j < ARRAY_SIZE(map); j++) {
            if (map[j].lpsc == lpscs[i]) {
                Object *p = object_resolve_path_component(OBJECT(s),
                                                          map[j].psilss);

                qdev_connect_gpio_out(split, k++,
                                      qdev_get_gpio_in_named(DEVICE(p),
                                                             "link",
                                                             map[j].ep));
            }
        }
        qdev_connect_gpio_out_named(psc, "lpsc-on", lpscs[i],
                                    qdev_get_gpio_in(split, 0));
    }
}

/*
 * The main UDMAP's, ring accelerator's and PSILCFG proxy's alias windows
 * (register workbook sheets 209, 201, 195: their 1520, 381 and 102
 * NAVSS_*_ALIAS64K_* and NAVSS_*_VIRT_ALIAS_n_* rows, the same registers
 * and resets as the UDMASS rows; TRM SPRUJ52E memory map
 * 03-2-memory-maps.md l.1311-1363 ALIAS64K, l.1364-2921 VIRT_ALIAS_0-15),
 * and those of the ring accelerator's proxy (sheet 193):
 * - ALIAS64K (hw/arm/ti-j784s4-navss-alias.c): UDMAP RCHANRT 0x4A40000000
 *   8 MB and TCHANRT 0x4A50000000 32 MB; ring accelerator CFG_MON
 *   0x4A20000000 2 MB, SRC_FIFOS 0x4A80000000 64 MB and CFG_RT
 *   0x4AC0000000 64 MB; PSILCFG CFG_PROXY 0x4A1F780000 8 KB; proxy
 *   PROXY0_SRC_TARGET0_DATA 0x4A30000000 4 MB and PROXY0_CFG_BUF_CFG
 *   0x4A34000000 4 MB (one proxy per 64 KB).
 * - VIRT_ALIAS_0-15 (ti_j784s4_navss_virt_alias()): the UDMAP's six
 *   regions (TCHAN, RCHAN, RFLOW, GCFG, RCHANRT, TCHANRT), the ring
 *   accelerator's CFG, GCFG, CFG_MON, SRC_FIFOS and CFG_RT and its
 *   proxy's BUF_CFG_GCFG, CFG_BUFRAM_SLV_RAM, SRC_TARGET0_DATA and
 *   CFG_BUF_CFG (not its ISC, outside the NAVSS window) and the PSILCFG
 *   proxy, at 0x4B00000000 + 0x10000000 n + (base - 0x30000000).
 * The MCRC's windows: ti_j784s4_realize_safety(); the PSILSS's (sheet
 * 197): ti_j784s4_realize_navss_regs(); the secure proxy's:
 * ti_j784s4_sec_proxy_aliases().
 * HW-VERIFY(dma): a ring accelerator proxy reached through a NAVSS0 VIRT_ALIAS_n or ALIAS64K window is the same proxy (one PROXY_CTL, one buffer, one PROXY_EVT_REG) as at its base address, with no per-VirtID filtering, and the proxy's firewalls (4672, 4676, 4708, 4712) are not applied to the alias windows in the model; TI: TRM 2.1 and sheet 193 list the windows with the base registers and resets, silent on shared state and on any VirtID check; check: on a board write proxy 2's PROXY_CTL through 0x4A30020000 and read 0x33002000 (the same value)
 * Aliases of the same registers. Not modelled: the isolation a hypervisor
 * gets from them (NAVSS0_DMA_VIRTID sheets 166/167, the PVU and the
 * firewalls: ti-j784s4-fwl.c checks the base addresses only).
 */
static bool ti_j784s4_navss_dma_aliases(TIJ784S4State *s, Error **errp)
{
    static const struct {
        int mmio;
        hwaddr base, alias64k, size64k;
    } ud[] = {
        { 0, 0x31150000 }, { 1, 0x34000000, 0x4a40000000ULL, 8 * MiB },
        { 2, 0x35000000, 0x4a50000000ULL, 32 * MiB }, { 3, 0x30b00000 },
        { 4, 0x30c00000 }, { 5, 0x30d00000 },
    }, ra[] = {
        /* ti_j784s4_realize_navss()'s MMIO order: rt 0, fifos 1, proxy
         * gcfg 2, proxy target 3, cfg 4, gcfg 5, proxy buf 6, mon 7,
         * proxy evt 8 */
        { 0, 0x3c000000, 0x4ac0000000ULL, 64 * MiB },
        { 1, 0x38000000, 0x4a80000000ULL, 64 * MiB },
        { 2, 0x31120000 }, { 3, 0x33000000, 0x4a30000000ULL, 4 * MiB },
        { 4, 0x31080000 }, { 5, 0x31160000 }, { 6, 0x31130000 },
        { 7, 0x32000000, 0x4a20000000ULL, 2 * MiB },
        { 8, 0x33400000, 0x4a34000000ULL, 4 * MiB },
    };
    SysBusDevice *u = SYS_BUS_DEVICE(&s->main_udmap);
    SysBusDevice *r = SYS_BUS_DEVICE(s->ringacc);
    SysBusDevice *p = SYS_BUS_DEVICE(object_resolve_path_component(
                                         OBJECT(s), "main-psilcfg"));

    for (int i = 0; i < ARRAY_SIZE(ud) + ARRAY_SIZE(ra); i++) {
        bool is_ud = i < ARRAY_SIZE(ud);
        const typeof(ud[0]) *e = is_ud ? &ud[i] : &ra[i - ARRAY_SIZE(ud)];
        MemoryRegion *mr = sysbus_mmio_get_region(is_ud ? u : r, e->mmio);
        g_autofree char *n = g_strdup_printf("%s-mmio%d",
                                             is_ud ? "main-udmap" :
                                             "main-ringacc", e->mmio);

        ti_j784s4_navss_virt_alias(s, mr, e->base, n);
        if (e->alias64k) {
            ti_j784s4_navss_alias64k(OBJECT(s), get_system_memory(), mr,
                                     e->alias64k, e->size64k, n);
        }
    }
    ti_j784s4_navss_virt_alias(s, sysbus_mmio_get_region(p, 0), 0x31f78000,
                               "main-psilcfg");
    ti_j784s4_navss_alias64k(OBJECT(s), get_system_memory(),
                             sysbus_mmio_get_region(p, 0), 0x4a1f780000ULL,
                             8 * KiB, "main-psilcfg");
    return true;
}

/*
 * MAIN NAVSS0's UDMASS (the main UDMA, the ring accelerator and the
 * UDMASS INTA) is on MAIN PSC0 LPSC 0, LPSC_main_alwayson (TRM SPRUJ52E
 * 5.2.2 Table 5-11), whose module reset is that of all of MAIN NAVSS
 * (5.3.2 Table 5-28, psc_mod_mnlp_main_alwayson_rst, MAIN_NAVSS_0
 * udmass_rst_mod_g_rst_n). The PSC's "lpsc-rst" pulse of LPSC 0 (a GO
 * into SwRstDisable or SyncReset) resets the three blocks as the SoC
 * reset does: every ring's configuration and occupancy, the UDMA's
 * global and channel registers, the INTA's maps and status.
 */
/* HW-VERIFY(power): a GO that takes MAIN PSC0 LPSC 0 (LPSC_main_alwayson) to SwRstDisable resets the main UDMA, ring accelerator and UDMASS INTA; TI: TRM SPRUJ52E Table 5-28 (LPSC 0 drives MAIN_NAVSS_0 udmass mod_g_rst_n), Table 5-11 (PD 0 cannot be disabled, silent on LPSC 0 itself); check: with JTAG on an MCU R5F only, write RING_BA_LO of ring 10 (0x31080A40) = 0x80001000 and UTC_CTRL (0x3115001C) = 0xC800, then MDCTL_0 0x00400A00 = 0, PTCMD 0x00400120 = 1, MDCTL_0 = 3, PTCMD = 1: both reading 0 again means the model is right */
#define J784S4_UDMASS_LPSC      0

/*
 * The same module reset (Table 5-28: MAIN_NAVSS_0 udmass_rst_mod_g_rst_n
 * and modss_rst_mod_g_rst_n, both from psc_mod_mnlp_main_alwayson_rs)
 * puts main NAVSS0's firewalls back at the workbook's resets (register
 * workbook NAVSS0_UDMASS and NAVSS0_MODSS sheets: every row's "Reset
 * Source" vd2gclk_mod_g_rst_n), without system firmware's boot
 * configuration, and clears their _GLB loggers; the VIRTSS firewalls
 * are left alone (no reset row of 5.3.2 names VIRTSS).
 */
/* HW-VERIFY(firewall): a GO that takes MAIN PSC0 LPSC 0 to SwRstDisable or SyncReset resets the main NAVSS firewall registers (UDMASS IDs 4128-4395, MODSS IDs 4608-4708 at 0x45000000 + 0x400 x ID) to the workbook's resets and clears NAVSS0_UDMASS_DMSC_GLB and NAVSS0_MODSS_DMSC_GLB; TI: the workbook gives vd2gclk_mod_g_rst_n as every row's reset source and TRM 5.3.2 Table 5-28 the main NAVSS module resets from the always-on LPSC, silent on whether the DMSC-side firewall registers follow that reset; check: from TIFS's context (JTAG) set 0x454257A0 (4224 channel 701 CONTROL) to 0xA, take MDCTL_0 0x00400A00 = 0, PTCMD 0x00400120 = 1, then MDCTL_0 = 3, PTCMD = 1, and read it again: 0 means the model is right */
#define J784S4_MAIN_UDMASS_FWL_LO 4096
#define J784S4_MAIN_UDMASS_FWL_HI 4607
#define J784S4_MAIN_MODSS_FWL_LO  4608
#define J784S4_MAIN_MODSS_FWL_HI  4711

static void ti_j784s4_udmass_lpsc_rst(void *opaque, int line, int level)
{
    TIJ784S4State *s = opaque;

    if (level) {
        device_cold_reset(DEVICE(&s->main_udmap));
        device_cold_reset(s->ringacc);
        device_cold_reset(s->inta);
        ti_j784s4_fwl_module_reset(&s->fwl, "NAVSS0_UDMASS_DMSC_GLB",
                                   J784S4_MAIN_UDMASS_FWL_LO,
                                   J784S4_MAIN_UDMASS_FWL_HI);
        ti_j784s4_fwl_module_reset(&s->fwl, "NAVSS0_MODSS_DMSC_GLB",
                                   J784S4_MAIN_MODSS_FWL_LO,
                                   J784S4_MAIN_MODSS_FWL_HI);
    }
}

/*
 * MCU NAVSS0's firewalls (register workbook sheet 184 MCU_NAVSS0_MODSS:
 * the DMSC-side registers of firewalls 6146-6288, every row "Reset
 * Source" vd2gclk_mod_g_rst_n) and its _GLB logger reset with the MCU
 * NAVSS module reset, which TRM SPRUJ52E 5.3.2 Table 5-28 takes from
 * WKUP_PSC_0 psc_mod_wklp_wkup_alwayson_rs (MCU_NAVSS_0
 * modss_rst_mod_g_rst_n), the module reset of WKUP_PSC0 LPSC 0
 * (LPSC_wkup_alwayson). Its "lpsc-rst" pulse (a GO into SwRstDisable or
 * SyncReset) puts those firewalls back at the workbook's resets, without
 * system firmware's boot configuration, and clears the logger.
 */
/* HW-VERIFY(firewall): a GO that takes WKUP_PSC0 LPSC 0 (LPSC_wkup_alwayson) to SwRstDisable or SyncReset resets the MCU NAVSS firewall registers (IDs 6146-6288 at 0x45000000 + 0x400 x ID) to the workbook's resets, losing system firmware's configuration, and clears MCU_NAVSS0_MODSS_DMSC_GLB; TI: workbook sheet 184 gives vd2gclk_mod_g_rst_n as every row's reset source and TRM 5.3.2 the MCU NAVSS module reset from the always-on LPSC, silent on whether the DMSC-side firewall registers follow that reset rather than the DMSC's own; check: from TIFS's context (JTAG) read 0x45602400 (6160 channel 0 CONTROL) after setting it to 0xA, take MDCTL_0 0x42000A00 = 0, PTCMD 0x42000120 = 1, then MDCTL_0 = 3, PTCMD = 1, and read it again: 0 means the model is right */
#define J784S4_MCU_NAVSS_FWL_LO 6144
#define J784S4_MCU_NAVSS_FWL_HI 6303

static void ti_j784s4_mcu_navss_lpsc_rst(void *opaque, int line, int level)
{
    TIJ784S4State *s = opaque;

    if (level) {
        ti_j784s4_fwl_module_reset(&s->fwl, "MCU_NAVSS0_MODSS_DMSC_GLB",
                                   J784S4_MCU_NAVSS_FWL_LO,
                                   J784S4_MCU_NAVSS_FWL_HI);
    }
}

static bool ti_j784s4_connect_udmass_lpsc(TIJ784S4State *s, Error **errp)
{
    return ti_j784s4_irq_add_sink(s, DEVICE(&s->main_psc), "lpsc-rst",
                                  J784S4_UDMASS_LPSC,
                                  qemu_allocate_irq(ti_j784s4_udmass_lpsc_rst,
                                                    s, 0),
                                  "udmass-lpsc", errp);
}

/*
 * main_udmap (TISCI 319), its gcfg, rchanrt and tchanrt at TI's dtb
 * addresses (k3-j784s4-evm.dtb, SDK 11.02.02.05), and the tchan, rchan
 * and rflow configuration regions (firmware-only on the SoC) at TRM
 * Table 2-1's addresses, all mapped. Its "ringacc"
 * link is the main ring accelerator, built by ti_j784s4_realize_navss()
 * before this: at realize the UDMAP registers for its ring notifications.
 */
static bool ti_j784s4_realize_udma(TIJ784S4State *s, Error **errp)
{
    /* gcfg, rchanrt, tchanrt; the firmware's tchan, rchan, rflow (TRM) */
    static const hwaddr base[] = { 0x31150000, 0x34000000, 0x35000000,
                                   0x30b00000, 0x30c00000, 0x30d00000 };
    SysBusDevice *sbd = SYS_BUS_DEVICE(&s->main_udmap);
    QList *tcm = qlist_new();

    object_property_set_link(OBJECT(&s->main_udmap), "ringacc",
                             OBJECT(s->ringacc), &error_abort);
    /* the channels' TR events (RM_IRQ_SET src 319) into the main INTA */
    object_property_set_link(OBJECT(&s->main_udmap), "inta",
                             OBJECT(s->inta), &error_abort);
    /* The R5F TCM windows, for the erratum i2320 warning (SPRZ536C). */
    for (int i = 0; i < TI_J784S4_R5F_NUM; i++) {
        qlist_append_int(tcm, j784s4_r5_info[i].soc_base);
    }
    qdev_prop_set_array(DEVICE(&s->main_udmap), "tcm-lint", tcm);
    /* UDMA0.UMEMR / UMEMW, TRM Table 5-72 (the port choice: udmap.c) */
    qdev_prop_set_uint16(DEVICE(&s->main_udmap), "route-id-rd", 171);
    qdev_prop_set_uint16(DEVICE(&s->main_udmap), "route-id-wr", 170);
    qdev_prop_set_string(DEVICE(&s->main_udmap), "route-name",
                         "NAVSS0_UDMAP_0");
    if (!sysbus_realize(sbd, errp)) {
        return false;
    }
    for (int i = 0; i < ARRAY_SIZE(base); i++) {
        memory_region_add_subregion(get_system_memory(), base[i],
                                    sysbus_mmio_get_region(sbd, i));
    }
    object_property_set_link(OBJECT(&s->dmsc), "udmap0",
                             OBJECT(&s->main_udmap), &error_abort);
    return true;
}

/*
 * DM timers ("ti,am654-timer") and RTI watchdogs ("ti,j7-rti-wdt").
 * Addresses, GIC SPIs and TISCI device ids: TI's SDK 11.02 dtb
 * (k3-j784s4-evm.dtb; mainline's k3-j784s4-j742s2-main-common.dtsi,
 * -mcu-wakeup-common.dtsi and k3-j784s4-main.dtsi agree); the SPIs also
 * match the TRM's interrupt appendix (TIMERn INTID 256 + n, MCU_TIMERn
 * 848 + n). Timer clock-frequency: the default rate of the timer's
 * functional clock (device, clock 2: TIMER_TCLK_CLK) in the DMSC model's
 * TISCI table, hw/misc/ti-dmsc-j784s4.c, which is what Linux's GET_FREQ
 * reads: 19.2 MHz (HFOSC0) for all 30. Where the mux's first parent is a
 * CTRL_MMR clock select (MAIN/MCU_TIMER_CLKSEL_OUTn: the odd timers and
 * main_timer16-19), that select resets to 0, HFOSC0_CLKOUT (TI's register
 * spreadsheet 20250808, CTRL_MMR_CFG0_TIMERn_CLKSEL and
 * MCU_TIMERn_CLKSEL), and TIMER17 and TIMER19 follow TIMER16's and
 * TIMER18's select. Writes to those selects are not modelled.
 * RTI clock-frequency: 32 kHz, the rate Linux sets (the dtb's
 * assigned-clock-parents pick parent 4, WKUP_RCOSC_32K, 32 000 Hz in the
 * table); the table's default (parent 0, HFOSC0 19.2 MHz) would make
 * Linux's 60 s heartbeat expire in 0.1 s. Only RTI0-7 (watchdog0-7) reach
 * the A72 GIC (TRM appendix: INTID 240-247, SPI 208-215; not in the dtb);
 * the other RTIs' interrupts go to the ESMs and other cores and are left
 * unconnected.
 *
 * The timers' interrupts also reach the R5 cores' VIMs, wired straight
 * (TRM SPRUJ52E appendix J784S4_Appendix_Public_20250628.xlsx, sheet 1,
 * R5FSSn_COREm_INTR_IN_* and MCU_R5FSS0_COREm_INTR_IN_*; the same inputs
 * on all six MAIN cores and on both MCU cores): on a MAIN R5,
 * TIMER0-11 are VIM inputs 289-300, TIMER12-19 168-175, MCU_TIMER0-9
 * 452-461; on an MCU R5, MCU_TIMER0-3 are 38-41, MCU_TIMER4-9 108-113
 * (the MAIN timers reach it only through MAIN2MCU_LVL_INTRTR0 IN_108-127:
 * ti_j784s4_router_inputs()). PDK FreeRTOS on MAIN R5FSS0 core 0 (TI's
 * ipc_echo_test) ticks on main_timer4 (VIM 293) and waits in WFI for it;
 * the six MAIN cores' ticks are main_timer4-9 (mcu2_0 .. mcu4_1, VIM
 * 293-298). The
 * SET_DEVICE of device 105 (TIMER8) it sends is PDK's OS_init turning
 * on a timer by a fixed id, not its tick.
 */

static const struct {
    const char *name;
    hwaddr base;
    int spi;
    uint16_t dev;       /* TISCI device id; its clock 2 is TIMER_TCLK_CLK */
    int16_t main_r5;    /* VIM input on each MAIN R5 core */
    int16_t mcu_r5;     /* VIM input on each MCU R5 core; -1: none */
} j784s4_timer[TI_J784S4_TIMER_NUM] = {
    { "main_timer0",  0x02400000, 224, 97, 289, -1 },
    { "main_timer1",  0x02410000, 225, 98, 290, -1 },
    { "main_timer2",  0x02420000, 226, 99, 291, -1 },
    { "main_timer3",  0x02430000, 227, 100, 292, -1 },
    { "main_timer4",  0x02440000, 228, 101, 293, -1 },
    { "main_timer5",  0x02450000, 229, 102, 294, -1 },
    { "main_timer6",  0x02460000, 230, 103, 295, -1 },
    { "main_timer7",  0x02470000, 231, 104, 296, -1 },
    { "main_timer8",  0x02480000, 232, 105, 297, -1 },
    { "main_timer9",  0x02490000, 233, 106, 298, -1 },
    { "main_timer10", 0x024a0000, 234, 107, 299, -1 },
    { "main_timer11", 0x024b0000, 235, 108, 300, -1 },
    { "main_timer12", 0x024c0000, 236, 109, 168, -1 },
    { "main_timer13", 0x024d0000, 237, 110, 169, -1 },
    { "main_timer14", 0x024e0000, 238, 111, 170, -1 },
    { "main_timer15", 0x024f0000, 239, 112, 171, -1 },
    { "main_timer16", 0x02500000, 240, 113, 172, -1 },
    { "main_timer17", 0x02510000, 241, 114, 173, -1 },
    { "main_timer18", 0x02520000, 242, 115, 174, -1 },
    { "main_timer19", 0x02530000, 243, 116, 175, -1 },
    { "mcu_timer0",   0x40400000, 816, 35, 452, 38 },
    { "mcu_timer1",   0x40410000, 817, 117, 453, 39 },
    { "mcu_timer2",   0x40420000, 818, 118, 454, 40 },
    { "mcu_timer3",   0x40430000, 819, 119, 455, 41 },
    { "mcu_timer4",   0x40440000, 820, 120, 456, 108 },
    { "mcu_timer5",   0x40450000, 821, 121, 457, 109 },
    { "mcu_timer6",   0x40460000, 822, 122, 458, 110 },
    { "mcu_timer7",   0x40470000, 823, 123, 459, 111 },
    { "mcu_timer8",   0x40480000, 824, 124, 460, 112 },
    { "mcu_timer9",   0x40490000, 825, 125, 461, 113 },
};

/* TRM name and TISCI device id in the comments; spi -1: no GIC line. */
#define ESM0     TI_J784S4_ESM_MAIN
#define MCU_ESM0 TI_J784S4_ESM_MCU
static const struct {
    const char *name;
    hwaddr base;
    int spi;
    uint16_t dev;       /* TISCI device id; its clock 0 is RTI_CLK */
    int esm;            /* the ESM RTI_INTR_WWD goes to (TI_J784S4_ESM_*) */
    uint32_t esm_event; /* its pulse event (TRM appendix, interrupt inputs) */
    int r5;             /* first R5 core of the pair whose VIMs it reaches */
    int vim;            /* that VIM input (appendix; both cores of the pair) */
    int clec;           /* its CLEC SOC_EVENTS_IN (appendix sheet 1); 0 none */
} j784s4_rti[TI_J784S4_RTI_NUM] = {
    { "watchdog0",     0x02200000, 208, 348, ESM0, 688, -1, 0 }, /* RTI0 */
    { "watchdog1",     0x02210000, 209, 349, ESM0, 689, -1, 0 }, /* RTI1 */
    { "watchdog2",     0x02220000, 210, 350, ESM0, 690, -1, 0 }, /* RTI2 */
    { "watchdog3",     0x02230000, 211, 351, ESM0, 691, -1, 0 }, /* RTI3 */
    { "watchdog4",     0x02240000, 212, 352, ESM0, 692, -1, 0 }, /* RTI4 */
    { "watchdog5",     0x02250000, 213, 353, ESM0, 693, -1, 0 }, /* RTI5 */
    { "watchdog6",     0x02260000, 214, 354, ESM0, 694, -1, 0 }, /* RTI6 */
    { "watchdog7",     0x02270000, 215, 355, ESM0, 695, -1, 0 }, /* RTI7 */
    { "watchdog8",     0x022f0000, -1, 360, ESM0, 687, -1, 0 }, /* RTI15 */
    { "watchdog9",     0x02300000, -1, 356, ESM0, 700, -1, 0, 1 }, /* RTI16 */
    { "watchdog10",    0x02310000, -1, 357, ESM0, 701, -1, 0, 3 }, /* RTI17 */
    { "watchdog11",    0x02320000, -1, 358, ESM0, 702, -1, 0, 5 }, /* RTI18 */
    { "watchdog12",    0x02330000, -1, 359, ESM0, 703, -1, 0, 7 }, /* RTI19 */
    { "watchdog13",    0x023c0000, -1, 361, ESM0, 696, 2, 2 }, /* RTI28 */
    { "watchdog14",    0x023d0000, -1, 362, ESM0, 697, 2, 3 }, /* RTI29 */
    { "watchdog15",    0x023e0000, -1, 363, ESM0, 698, 4, 2 }, /* RTI30 */
    { "watchdog16",    0x023f0000, -1, 364, ESM0, 699, 4, 3 }, /* RTI31 */
    { "watchdog17",    0x02540000, -1, 365, ESM0, 685, 6, 2 }, /* RTI32 */
    { "watchdog18",    0x02550000, -1, 366, ESM0, 686, 6, 3 }, /* RTI33 */
    { "mcu_watchdog0", 0x40600000, -1, 367, MCU_ESM0, 104, 0, 42 }, /* MCU_RTI0 */
    { "mcu_watchdog1", 0x40610000, -1, 368, MCU_ESM0, 105, 0, 43 }, /* MCU_RTI1 */
};
#undef ESM0
#undef MCU_ESM0

static DeviceState *j784s4_sysbus_dev(TIJ784S4State *s, const char *type,
                                      const char *name, hwaddr base, int spi,
                                      uint16_t dev, uint16_t clk,
                                      Error **errp)
{
    DeviceState *d = qdev_new(type);
    SysBusDevice *sbd = SYS_BUS_DEVICE(d);
    g_autofree char *out = g_strdup_printf("clk-out-%u-%u", dev, clk);

    /* The DMSC model's output for the device's TISCI clock. */
    qdev_connect_clock_in(d, "clk", qdev_get_clock_out(DEVICE(&s->dmsc), out));
    object_property_add_child(OBJECT(s), name, OBJECT(d));
    if (!sysbus_realize_and_unref(sbd, errp)) {
        return NULL;
    }
    memory_region_add_subregion(get_system_memory(), base,
                                sysbus_mmio_get_region(sbd, 0));
    if (spi >= 0) {
        sysbus_connect_irq(sbd, 0, qdev_get_gpio_in(DEVICE(&s->gic), spi));
    }
    return d;
}

/*
 * Fan a timer's interrupt out to the GIC and to the VIM of every R5 core
 * that is a CPU and has an input for it (j784s4_timer[]).
 */
static bool ti_j784s4_timer_irq(TIJ784S4State *s, int i, Error **errp)
{
    g_autofree char *name = g_strdup_printf("%s-irq-split",
                                            j784s4_timer[i].name);
    DeviceState *split;
    int vim[TI_J784S4_R5F_NUM];
    int n = 0, k = 0;

    for (int c = 0; c < s->r5f_num; c++) {
        /* Cores 0 and 1 are the MCU R5FSS0's (j784s4_r5_info[]). */
        vim[c] = c < 2 ? j784s4_timer[i].mcu_r5 : j784s4_timer[i].main_r5;
        n += vim[c] >= 0;
    }
    if (!n) {
        sysbus_connect_irq(SYS_BUS_DEVICE(s->timer[i]), 0,
                           qdev_get_gpio_in(DEVICE(&s->gic),
                                            j784s4_timer[i].spi));
        return true;
    }
    split = qdev_new(TYPE_SPLIT_IRQ);
    object_property_add_child(OBJECT(s), name, OBJECT(split));
    qdev_prop_set_uint16(split, "num-lines", n + 1);
    if (!qdev_realize_and_unref(split, NULL, errp)) {
        return false;
    }
    sysbus_connect_irq(SYS_BUS_DEVICE(s->timer[i]), 0,
                       qdev_get_gpio_in(split, 0));
    qdev_connect_gpio_out(split, k++,
                          qdev_get_gpio_in(DEVICE(&s->gic),
                                           j784s4_timer[i].spi));
    for (int c = 0; c < s->r5f_num; c++) {
        if (vim[c] >= 0) {
            qdev_connect_gpio_out(split, k++,
                                  qdev_get_gpio_in(DEVICE(&s->r5[c].vim),
                                                   vim[c]));
        }
    }
    return true;
}

/*
 * An RTI's LPSC (TRM SPRUJ52E 12.9.2.2.4: it counts only while that LPSC
 * is in Enable): the LPSC of its TISCI device (ti-dmsc-j784s4-psc.c, TRM
 * Tables 5-11 and 5-13: RTI0-7 on A72 cores 0-7's, RTI28-33 on the MAIN
 * R5F cores', MCU_RTI0/1 on WKUP_PSC0's). Its "lpsc-on" edges reach the
 * RTI after whatever the line already drove (an A72 or R5F core's power).
 */
typedef struct J784S4RtiLpsc {
    qemu_irq rti;
    qemu_irq next;
} J784S4RtiLpsc;

static void ti_j784s4_rti_lpsc_on(void *opaque, int n, int level)
{
    J784S4RtiLpsc *x = opaque;

    if (x->next) {
        qemu_set_irq(x->next, level);
    }
    qemu_set_irq(x->rti, level);
}

/*
 * The module reset of an RTI's LPSC resets the RTI (TRM SPRUJ52E 5.2.2
 * Table 5-11: LPSC_A72_0/1/2/3 80/81/84/85 "A72SS0_CORE0, RTI0" ...
 * "A72SS1_CORE1, RTI5", LPSC_A72_Clstr0/1 108-111 RTI2/3/6/7, LPSC_C71x_0/1
 * 74/76 RTI16/17, LPSC_c66x_0/1 89/91 RTI18/19, LPSC_gpucom 86 RTI15,
 * LPSC_Pulsar_0/1/2 93/94, 96/97, 122/123 RTI28-33; Table 5-13: WKUP_PSC0
 * LPSC_mcu_r5_0/1 19/20 MCU_RTI0/1; the same LPSCs as the TISCI device
 * table). The PSC's "lpsc-rst" pulse (the LPSC enters SwRstDisable or
 * SyncReset from Disable or Enable) resets the RTI whole: a running
 * watchdog stops, its preload, reaction and window read their reset values.
 */
/* HW-VERIFY(rti): the module reset of an RTI's LPSC resets every RTI register (a running DWD too), not only the core's; TI: TRM 5.2.2 Tables 5-11 and 5-13 list the RTI among the modules of the LPSC, 12.9.2 silent on which reset clears RTIDWDCTRL; check: on the EVM with LPSC 80 (A72 core 0's RTI0) in Enable from a core that is not A72 core 0 (the MCU R5F): mw.l 0x02200094 0xfff (RTIDWDPRLD), mw.l 0x02200090 0xa98559da (DWD on), then MDCTL80 (0x00400B40) = 0 and PTCMD (0x00400120) = 1 << 15, MDCTL80 = 3 and GO again; md.l 0x02200090 2: the workbook reset values (DWDCTRL 0x5312aced) mean the reset reaches the RTI */
static void ti_j784s4_rti_lpsc_rst(void *opaque, int n, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

static TIK3PscState *ti_j784s4_dev_psc(TIJ784S4State *s, uint16_t dev,
                                       unsigned *lpsc)
{
    TIK3PscState *pscs[3] = { &s->wkup_psc, &s->main_psc1, &s->main_psc };

    for (size_t i = 0; i < ti_dmsc_j784s4_num_psc_devs; i++) {
        const TIDmscPscDev *e = &ti_dmsc_j784s4_psc_devs[i];

        if (e->dev == dev && e->psc < 3) {
            *lpsc = e->lpsc;
            return pscs[e->psc];
        }
    }
    return NULL;
}

/*
 * The DM timers' module resets (TRM SPRUJ52E 5.3.2: MAIN_PSC_0
 * psc_mod_mnlp_dmtimer_0-3_rst drive MAIN_TIMER_0-3 timer_mod_g_rst_n,
 * psc_mod_mnlp_main_alwayson_rst MAIN_TIMER_4-7, psc_mod_mnlp_per_spare0_rst
 * MAIN_TIMER_8-19, WKUP_PSC_0 psc_mod_wklp_wkup_alwayson_rst the
 * MCU_TIMERs). The LPSCs are those of 5.2.2 Tables 5-11 and 5-13 (and of
 * the TISCI device table, ti-dmsc-j784s4-psc.c): PSC0 LPSC 70-73
 * LPSC_Dmtimer_0-3, 0 LPSC_main_alwayson, 11 LPSC_PER_spare0; WKUP_PSC0
 * LPSC 0. A PSC's "lpsc-rst" pulse, given when the LPSC goes to
 * SwRstDisable or SyncReset, pulses the "mod-rst" input of each timer of
 * that LPSC; the timer does the reset (ti-k3-dmtimer-v2.c). CTRL_MMR's
 * TIMERn_CTRL, TIMERn_CLKSEL and TIMERIOn_CTRL are not the timer's and
 * keep their values.
 */
/* HW-VERIFY(dmtimer): MCU_TIMER2 is reset with LPSC_wkup_alwayson (WKUP_PSC0 LPSC 0) like the other MCU timers; TI: 5.2.2 Table 5-13 and the TISCI device table put MCU_TIMER2 under LPSC 0, while 5.3.2 names psc_mod_wklp_mcu_pulsar_pbist_0_rst (LPSC 21, LPSC_mcu_pulsar_pbist_0, which Table 5-13 gives MCU_PBIST2 only) as its reset source; check: set MCU_TIMER2 TLDR (0x40420040), take WKUP_PSC0 LPSC 21 to SwRstDisable and back (MDCTL_21 0x42000A54, PTCMD 0x42000120 = 2 for PD_MCU_Pulsar), read TLDR */
static const struct {
    bool wkup;
    int lpsc;
    int first, num;                 /* s->timer[] entries */
} j784s4_timer_lpsc[] = {
    { false, 70, 0, 1 }, { false, 71, 1, 1 }, { false, 72, 2, 1 },
    { false, 73, 3, 1 }, { false, 0, 4, 4 }, { false, 11, 8, 12 },
    { true, 0, 20, 10 },
};

static void ti_j784s4_timer_lpsc_rst(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;

    for (int i = 0; i < j784s4_timer_lpsc[n].num; i++) {
        qemu_set_irq(qdev_get_gpio_in_named(
                         s->timer[j784s4_timer_lpsc[n].first + i],
                         TI_K3_DMTIMER_V2_MOD_RST, 0), level);
    }
}

/* After the PSCs are realized (ti_j784s4_realize_pll_psc()). */
static bool ti_j784s4_timer_lpsc(TIJ784S4State *s, Error **errp)
{
    for (int n = 0; n < ARRAY_SIZE(j784s4_timer_lpsc); n++) {
        g_autofree char *what = g_strdup_printf("timer-lpsc%d", n);

        if (!ti_j784s4_irq_add_sink(s, DEVICE(j784s4_timer_lpsc[n].wkup ?
                                              &s->wkup_psc : &s->main_psc),
                                    "lpsc-rst", j784s4_timer_lpsc[n].lpsc,
                                    qemu_allocate_irq(ti_j784s4_timer_lpsc_rst,
                                                      s, n),
                                    what, errp)) {
            return false;
        }
    }
    return true;
}

/*
 * TRM SPRUJ52E 12.9.2.2.4: in a reset-isolated warm reset, an R5FSS in
 * reset isolation takes its RTI with it: neither is reset, but the RTI
 * stops counting and raises no interrupt until the R5FSS leaves CLKSTOP
 * for the Enable state. RTI28-33 are the MAIN R5FSS0-2
 * cores' (j784s4_rti[].r5 2-7) and sit on those cores' LPSCs (PSC0 93-94,
 * 96-97, 122-123: ti-dmsc-j784s4-psc.c): with that LPSC's MDCTL.RESETISO
 * (bit 12) set when a MAIN warm reset comes, the RTI keeps its state
 * (counters, DWD enable and preload, status); the reset takes its LPSC
 * out of Enable (the PSC is reset: "lpsc-on" falls), so the RTI holds its
 * count until software brings the LPSC to Enable again. Not modelled
 * here: the R5FSS cores themselves (held in reset by every MAIN reset,
 * j784s4_main_reset_bh()) and the PSC keeping the isolated LPSC's state.
 * MCU_RTI0/1 are outside the MAIN domain and never reset by it.
 */
/* HW-VERIFY(rti): an RTI of a MAIN R5FSS core (RTI28-33) whose LPSC has MDCTL.RESETISO set keeps its registers over a MAIN warm reset (SW_MAIN_WARMRST, RESET_REQz) and is reset by a MAIN power-on reset (PORz, SW_MAIN_POR) whatever RESETISO says; TI: TRM SPRUJ52E 12.9.2.2.4 says the RTI of a reset-isolated R5FSS is not reset by a reset-isolated warm reset and does not count until the R5FSS is brought to Enable; it names no register, the model takes the R5FSS core's LPSC MDCTL.RESETISO (sheet 221, bit 12) as the switch, and says nothing of PORz; check: on the EVM from the MCU R5 with WKUP partition 6 unlocked (0x43019008 = 0x68ef3490, 0x4301900c = 0xd172bc5a): PSC0 PDCTL_24 0x00400360 = 1, MDCTL_93 0x00400B74 = 0x1003, PTCMD 0x00400120 = 0x01000000; RTI28 RTIDWDPRLD 0x023c0094 = 0xfff, RTIDWDCTRL 0x023c0090 = 0xa98559da; then 0x43018174 = 0x00060000 (SW_MAIN_WARMRST), wait for 0x43018178 bit 0 and read 0x023c0090: the model is right if it reads 0xa98559da (0x5312aced: the RTI was reset) */
static bool j784s4_rti_reset_isolated(TIJ784S4State *s, int i)
{
    TIK3PscState *psc;
    unsigned lpsc;

    if (j784s4_rti[i].r5 < 2) {
        return false;
    }
    psc = ti_j784s4_dev_psc(s, j784s4_rti[i].dev, &lpsc);
    return psc && ti_k3_psc_module_reset_iso(psc, lpsc);
}

static bool ti_j784s4_realize_timers(TIJ784S4State *s, Error **errp)
{
    DeviceState *soc = DEVICE(s);

    qdev_init_gpio_in_named(soc, j784s4_timer_pwm, "timer-pwm",
                            TI_J784S4_TIMER_NUM);
    qdev_init_gpio_in_named(soc, j784s4_timer_gpocfg, "timer-gpocfg",
                            TI_J784S4_TIMER_NUM);
    qdev_init_gpio_in_named(soc, j784s4_timer_genf, "timer-genf",
                            TI_J784S4_TIMER_GENF_NUM);
    qdev_init_gpio_in_named(soc, j784s4_main_timerio_in, "timer-io",
                            TI_J784S4_TIMERIO_NUM);
    qdev_init_gpio_in_named(soc, j784s4_mcu_timerio_in, "mcu-timer-io",
                            TI_J784S4_MCU_TIMERIO_NUM);
    qdev_init_gpio_out_named(soc, &s->timerio_out[0], "timer-io-out",
                             TI_J784S4_TIMERIO_NUM);
    qdev_init_gpio_out_named(soc, &s->timerio_out[TI_J784S4_TIMERIO_NUM],
                             "mcu-timer-io-out", TI_J784S4_MCU_TIMERIO_NUM);
    for (int i = 0; i < TI_J784S4_TIMER_NUM; i++) {
        s->timer[i] = j784s4_sysbus_dev(s, TYPE_TI_K3_DMTIMER_V2,
                                        j784s4_timer[i].name,
                                        j784s4_timer[i].base, -1,
                                        j784s4_timer[i].dev, 2, errp);
        if (!s->timer[i] || !ti_j784s4_timer_irq(s, i, errp)) {
            return false;
        }
        /* TIMER_PWM_OUT -> the pin muxes and the cascade (5.5.8.3) */
        qdev_connect_gpio_out_named(s->timer[i], TI_K3_DMTIMER_V2_PWM, 0,
                                    qdev_get_gpio_in_named(soc, "timer-pwm",
                                                           i));
        qdev_connect_gpio_out_named(s->timer[i], TI_K3_DMTIMER_V2_GPOCFG, 0,
                                    qdev_get_gpio_in_named(soc,
                                                           "timer-gpocfg",
                                                           i));
    }
    /*
     * MCU_TIMER0-9 INTR_PEND -> MCU_ESM0 level events 54-63 (TI appendix
     * J784S4_Appendix_Public_20250628 sheet 1, 001-interrupts-inputs.csv
     * l.2819-2828).
     */
    for (int n = 0; n < 10; n++) {
        g_autofree char *what = g_strdup_printf("mcu-timer%d-esm", n);

        if (!ti_j784s4_irq_add_sink(s, s->timer[20 + n],
                                    SYSBUS_DEVICE_GPIO_IRQ, 0,
                                    qdev_get_gpio_in(s->esm[TI_J784S4_ESM_MCU],
                                                     54 + n),
                                    what, errp)) {
            return false;
        }
    }
    if (!ti_j784s4_timer_lpsc(s, errp)) {
        return false;
    }
    j784s4_timerio_update(s, false);
    j784s4_timerio_update(s, true);
    for (int i = 0; i < TI_J784S4_RTI_NUM; i++) {
        DeviceState *d = qdev_new(TYPE_TI_K3_RTI);
        SysBusDevice *sbd = SYS_BUS_DEVICE(d);
        g_autofree char *out = g_strdup_printf("clk-out-%u-0",
                                               j784s4_rti[i].dev);
        TIK3PscState *psc;
        unsigned lpsc;

        qdev_connect_clock_in(d, "clk",
                              qdev_get_clock_out(DEVICE(&s->dmsc), out));
        /* RTI_INTR_WWD -> its ESM pulse event */
        object_property_set_link(OBJECT(d), "esm",
                                 OBJECT(s->esm[j784s4_rti[i].esm]),
                                 &error_abort);
        qdev_prop_set_uint32(d, "esm-event", j784s4_rti[i].esm_event);
        psc = ti_j784s4_dev_psc(s, j784s4_rti[i].dev, &lpsc);
        if (psc) {
            object_property_set_link(OBJECT(d), "psc", OBJECT(psc),
                                     &error_abort);
            qdev_prop_set_uint32(d, "lpsc", lpsc);
        }
        object_property_add_child(OBJECT(s), j784s4_rti[i].name, OBJECT(d));
        if (!sysbus_realize_and_unref(sbd, errp)) {
            return false;
        }
        if (psc) {
            J784S4RtiLpsc *x = g_new0(J784S4RtiLpsc, 1);    /* as the SoC */

            x->rti = qdev_get_gpio_in_named(d, "lpsc-on", 0);
            x->next = qdev_intercept_gpio_out(DEVICE(psc),
                          qemu_allocate_irq(ti_j784s4_rti_lpsc_on, x, 0),
                          "lpsc-on", lpsc);
            if (!ti_j784s4_irq_add_sink(s, DEVICE(psc), "lpsc-rst", lpsc,
                                        qemu_allocate_irq(
                                            ti_j784s4_rti_lpsc_rst, d, 0),
                                        j784s4_rti[i].name, errp)) {
                return false;
            }
        }
        memory_region_add_subregion(get_system_memory(), j784s4_rti[i].base,
                                    sysbus_mmio_get_region(sbd, 0));
        if (j784s4_rti[i].r5 >= 0 && j784s4_rti[i].r5 < s->r5f_num) {
            /*
             * RTI28-33 and MCU_RTI0/1: RTI_INTR_WWD to both cores of their
             * R5F pair (TRM appendix, interrupt outputs).
             */
            g_autofree char *nm = g_strdup_printf("%s-irq-split",
                                                  j784s4_rti[i].name);
            int c0 = j784s4_rti[i].r5;
            int lines = MIN(s->r5f_num - c0, 2);
            DeviceState *split = qdev_new(TYPE_SPLIT_IRQ);

            object_property_add_child(OBJECT(s), nm, OBJECT(split));
            qdev_prop_set_uint16(split, "num-lines", lines);
            if (!qdev_realize_and_unref(split, NULL, errp)) {
                return false;
            }
            sysbus_connect_irq(sbd, 0, qdev_get_gpio_in(split, 0));
            for (int c = 0; c < lines; c++) {
                qdev_connect_gpio_out(split, c,
                    qdev_get_gpio_in(DEVICE(&s->r5[c0 + c].vim),
                                     j784s4_rti[i].vim));
            }
        } else if (j784s4_rti[i].spi >= 0) {
            sysbus_connect_irq(sbd, 0, qdev_get_gpio_in(DEVICE(&s->gic),
                                                        j784s4_rti[i].spi));
        } else if (j784s4_rti[i].clec) {
            /* RTI16-19: no GIC line; the CLEC's SOC_EVENTS_IN 1, 3, 5, 7 */
            sysbus_connect_irq(sbd, 0, qdev_get_gpio_in(DEVICE(&s->clec),
                                                        j784s4_rti[i].clec));
        }
        s->rti[i] = d;
    }
    return true;
}

/*
 * Error Signaling Modules (ti-k3-esm) and MCU_R5FSS0's CCMR5 (ti-k3-ccmr5).
 * Addresses: TI's dtb (esm@700000, esm@40800000,
 * esm@42080000) and the register spreadsheet; outputs: TI's appendix
 * (J784S4 interrupt outputs). ESM0 INT_CFG/HI/LOW -> GIC SPI INTID 32/33/34
 * and MCU R5 VIM 142/141/140; MCU_ESM0 CFG/HI/LOW -> MCU R5 VIM 53/49/48;
 * WKUP_ESM0 CFG/HI/LOW -> MCU R5 VIM 100/99/98 (both MCU cores' VIMs, when
 * they are CPUs). The error pins (named GPIO "nerror") are not wired yet:
 * the chain ESM0 -> MCU_ESM0 event 95 -> WKUP_ESM0 event 63 ->
 * MCU_SAFETY_ERRORn -> TPS6594 ESM_MCU was worked out by research.
 * CCMR5 at 0x400F0000 (COMPARE_CFG, 256 bytes): its SELFTEST_ERR /
 * COMPARE_ERR / BUS_MONITOR_ERR / VIM_COMPARE_ERR pulses are MCU_ESM0
 * pulse events 96 / 97 / 98 / 99.
 */
static const struct {
    const char *name;
    hwaddr base;
    uint32_t pid;
    uint8_t groups, pulse_groups;
    int spi[TI_K3_ESM_IRQ_NUM];     /* GIC SPI (INTID - 32), -1: none */
    int vim[TI_K3_ESM_IRQ_NUM];     /* MCU R5 VIM input */
    int main_vim[TI_K3_ESM_IRQ_NUM]; /* MAIN R5 VIM input (all six cores) */
} j784s4_esm[3] = {
    [TI_J784S4_ESM_WKUP] = { "wkup_esm0", 0x42080000, 0x6fe04900, 4, 2,
                             { -1, -1, -1 }, { 100, 99, 98 },
                             { 506, 505, 504 } },
    [TI_J784S4_ESM_MCU]  = { "mcu_esm0",  0x40800000, 0x6fe02900, 4, 1,
                             { -1, -1, -1 }, { 53, 49, 48 },
                             { 479, 478, 477 } },
    [TI_J784S4_ESM_MAIN] = { "esm0",      0x00700000, 0x6fe04900, 22, 2,
                             { 0, 1, 2 }, { 142, 141, 140 },
                             { 12, 11, 10 } },
};

/*
 * The error pins (TRM SPRUJ52E 5.5.14.3, Figure 5-25): ESM0's ERR_O
 * drives SOC_SAFETY_ERRORn and is MCU_ESM0's event 95; MCU_ESM0's ERR_O
 * is WKUP_ESM0's event 63 only; WKUP_ESM0's ERR_O drives
 * MCU_SAFETY_ERRORn. The event numbers are TI's dtb (ti,esm-pins <95>
 * and <63>, which TI's R5 SPL enables), not the appendix. ERR_O is
 * active low, an event is active high.
 */
/* HW-VERIFY(safety): ESM0's error output is MCU_ESM0 level event 95 and MCU_ESM0's error output is WKUP_ESM0 level event 63; TI: TRM 5.5.14.3 and Figure 5-25 give the chain without event numbers and the appendix does not list them; 95 and 63 are TI's device tree (ti,esm-pins of esm@40800000 and esm@42080000, U-Boot 11.02.18); check: in U-Boot, first take the two events off the pins (mw.l 0x40800458 80000000; mw.l 0x42080438 80000000), force ESM0's pin (mw.l 0x00700040 a): MCU_ESM0 RAW_2 (0x40800440) bit 31 sets; force MCU_ESM0's pin (mw.l 0x40800040 a): WKUP_ESM0 RAW_1 (0x42080420) bit 31 sets; side effect: SOC_SAFETY_ERRORn goes low (PMIC nERR_SoC) while ESM0 is forced; release with mw.l 0x00700040 0 and mw.l 0x40800040 0 */
#define J784S4_MCU_ESM_EVENT_ESM0       95
#define J784S4_WKUP_ESM_EVENT_MCU_ESM   63

/* HW-VERIFY(safety): an asserted ESM0 error pin reaches MCU_SAFETY_ERRORn with no delay inside the SoC (through MCU_ESM0 event 95 and WKUP_ESM0 event 63, both pin-enabled by TI's R5 SPL), so with TI's PMIC settings (ESM_MCU_DELAY1/2 = 0) any pin-enabled ESM0 event resets the whole SoC, the MCU island included, within about a millisecond and not only the MAIN domain; TI: TRM 5.5.14.3 / Figure 5-25 give the daisy chain, no propagation time; the PMIC side is SLVSEA7B 8.3.12.1 and 8.7.1.136-137 (delays 0 at reset, not written by TI's R5 SPL); check: on an EVM booted with TI's SDK, scope SOC_SAFETY_ERRORn, MCU_SAFETY_ERRORn and the PMIC's nRSTOUT and nRSTOUT_SOC, then raise RTI0's ESM0 event 688 from Linux (devmem2 0x007006a0 w 0x00010000): both error pins fall together and nRSTOUT (MCU) falls within about 1 ms means the model is right; side effect: resets the board */
static void ti_j784s4_esm0_nerror(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;

    qemu_set_irq(qdev_get_gpio_in(s->esm[TI_J784S4_ESM_MCU],
                                  J784S4_MCU_ESM_EVENT_ESM0), !level);
    qemu_set_irq(s->soc_safety_errorn, level);
}

static void ti_j784s4_mcu_esm_nerror(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;

    qemu_set_irq(qdev_get_gpio_in(s->esm[TI_J784S4_ESM_WKUP],
                                  J784S4_WKUP_ESM_EVENT_MCU_ESM), !level);
}

static void ti_j784s4_wkup_esm_nerror(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;

    qemu_set_irq(s->mcu_safety_errorn, level);
}

#define J784S4_MCU_CCMR5_BASE   0x400f0000
/* MCU_ESM0 event of CCMR5 output i (TI_K3_CCMR5_IRQ_*) */
static const int j784s4_ccmr5_event[TI_K3_CCMR5_IRQ_NUM] = {
    96, 97, 98, 99, 100
};

/*
 * Per R5F cluster (0 MCU_R5FSS0, 1-3 R5FSS0-2): COMMON0's COMPARE_CFG
 * (CCMR5) and EVNT_BUS_VBUSP_MMRS bases (sheet 231; TI appendix target
 * firewalls, 256 bytes each) and their ESM events (TI appendix interrupt
 * outputs of *_COMMON0): CCMR5 SELFTEST/COMPARE/BUS_MONITOR/VIM_COMPARE
 * pulses, EVNT_BUS ECC_SE_TO_ESM_0, ECC_DE_TO_ESM_0, ECC_SE_TO_ESM_1,
 * ECC_DE_TO_ESM_1 levels; MCU's go to MCU_ESM0, MAIN's to ESM0.
 */
/*
 * rat_vim, rat_event: each core's RAT exception interrupt
 * <cluster>_CORE<k>_EXP_INTR_OUT_0 (TI appendix interrupt inputs): VIM
 * input rat_vim + k of both cores of the cluster, and ESM event
 * rat_event[k] (MCU_ESM0 for MCU_R5FSS0, ESM0 for the others).
 */
static const struct {
    hwaddr ccmr5, evntbus;
    int ccmr5_event[TI_K3_CCMR5_IRQ_NUM];
    int eb_event[TI_K3_R5FSS_EVNTBUS_IRQ_NUM];
    int rat_vim;
    int rat_event[2];
} j784s4_r5fss_common[4] = {
    { J784S4_MCU_CCMR5_BASE, 0x4072f000, { 96, 97, 98, 99, 100 },
      { 50, 51, 52, 53 }, 146, { 36, 37 } },
    { 0x05b00000, 0x02a2d000, { 644, 645, 646, 647, 648 },
      { 188, 189, 190, 191 }, 16, { 392, 393 } },
    { 0x05b20000, 0x02a2e000, { 654, 655, 656, 657, 658 },
      { 300, 301, 302, 303 }, 16, { 394, 395 } },
    { 0x05b40000, 0x02a33000, { 676, 677, 678, 679, 680 },
      { 364, 365, 366, 367 }, 16, { 284, 285 } },
};

/*
 * WKUP_VTM0 (ti-k3-vtm): VTM_CFG1 at 0x42040000, VTM_CFG2 at 0x42050000
 * (TI's dtb temperature-sensor@42040000, ti,j7200-vtm; TRM memory map
 * WKUP_VTM0_MMR_VBUSP_CFG1/CFG2, 1 KiB each). 7 sensors, 3 voltage
 * domains (TRM 5.2.4). Its alerts to the ESMs are not wired.
 */
#define J784S4_WKUP_VTM0_CFG1   0x42040000
#define J784S4_WKUP_VTM0_CFG2   0x42050000

/*
 * Reset sources of TRM SPRUJ52E Table 5-29 that come from outside the
 * CTRL_MMR registers, recorded in WKUP RESET_SRC_STAT (sheet 76
 * l.51855-51872):
 * - "Thermal Over-temperature (VTM)", "equivalent to MCU_RESETz": the
 *   VTM's THERM_MAXTEMP_OUTRANGE_ALERT rising is a device warm reset with
 *   THERMAL_RST (bit 24). TRM 5.2.3.2.4.2.4.1 steps 4-7: the alert holds
 *   the SoC in warm reset until the VTM, which goes on sampling, lowers
 *   it at MAXT_OUTRG_ALERT_THR0; then the PLL controllers release the SoC
 *   from reset and boot starts over. QEMU's resets are
 *   instant, so the held reset is two: one when the alert rises, after
 *   which every CPU stays off while the alert is high
 *   (ti_j784s4_reset_end(), called by the machine after the devices'
 *   reset), and one when it falls, from which the machine boots. The PLLs'
 *   bypass during the hold is not modelled (nothing runs to see it).
 * - The MCU_RESETz pin, "Master Warm Reset input (active low) to the
 *   entire device": SoC gpio-in "mcu-resetz", a falling edge is a device
 *   warm reset with MCU_RSTZ_PIN (bit 8).
 * - The RESET_REQz pin, "Warm Reset Request input (active low) to the
 *   MAIN domain": gpio-in "reset-reqz", a falling edge resets MAIN as
 *   SW_MAIN_WARMRST does (5.3.7.5), with RESET_REQZ_PIN (bit 9).
 * The pins are sampled on edges only: held low they do not hold the
 * reset (QEMU's resets are instant). Their levels are board state, kept
 * across resets and migrated (vmstate "ti-j784s4": a fall after the
 * migration is still an edge).
 */
static void ti_j784s4_thermal_alert(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;

    /*
     * A change during a reset is the VTM's own POR lowering its output:
     * no reset request. Outside one, the rise asserts the warm reset and
     * the fall releases it.
     */
    if (!s->in_reset) {
        ti_j784s4_warm_reset_request(s, TI_J784S4_RST_SRC_THERMAL_RST);
    }
}

/* "thermal-hold" (read only): the CPUs are held off by the VTM's alert */
static bool ti_j784s4_get_thermal_hold(Object *obj, Error **errp)
{
    return TI_J784S4(obj)->thermal_hold;
}

/*
 * MCU_RESETSTATz and RESETSTATz (TRM SPRUJ52E Table 5-30): low while the
 * WKUP/MCU and the MAIN domain are held in reset. A machine reset
 * (MCU_PORz, an MCU_RESETz-class warm reset: Table 5-29, all domains)
 * drives both low at its start and high at its end (5.3.7.2 step 7,
 * 5.3.7.3 step 3: MCU_RESETSTATz with the start of WKUP_DMSC0's ROM; the
 * MAIN domain is reset with it), unless the VTM's alert holds the SoC in
 * reset (5.2.3.2.4.2.4.1): then both stay low until the alert falls.
 * A MAIN-only reset (PORz, RESET_REQz, SW_MAIN_POR, SW_MAIN_WARMRST)
 * drives RESETSTATz low from when it reaches MAIN (not while ISO_DONE_Z
 * holds it) until MAIN_RST_DONE (j784s4_main_reset_start/_bh()).
 */
/* HW-VERIFY(ctrl): RESETSTATz falls with a MAIN-only reset only once the reset reaches the MAIN domain (after ISO_DONE_Z is cleared or MAIN_POR_TO_CTRL times out), rises with RST_STAT MAIN_RST_DONE, and MCU_RESETSTATz does not move for it; both stay low while the VTM's maximum-temperature alert holds the SoC in reset; TI: TRM SPRUJ52E Table 5-30 says only that the pins indicate release of the internal reset of the WKUP/MCU domain (with WKUP_DMSC0 ROM start) and of the MAIN domain; check: scope MCU_RESETSTATz and RESETSTATz on the EVM (test points or the reset LEDs) while from the MCU R5 with WKUP partition 6 unlocked (0x43019008 = 0x68ef3490, 0x4301900c = 0xd172bc5a) 0x43018174 = 0x000f0001 then 0x00060001 (SW_MAIN_WARMRST, held): RESETSTATz must stay high; then 0x000f0000: RESETSTATz pulses low, MCU_RESETSTATz stays high */
static void j784s4_resetstatz(TIJ784S4State *s, bool mcu, int level)
{
    if (mcu) {
        qemu_set_irq(s->resetstatz[TI_J784S4_MCU_RESETSTATZ], level);
    }
    qemu_set_irq(s->resetstatz[TI_J784S4_RESETSTATZ_MAIN], level);
}

void ti_j784s4_reset_begin(TIJ784S4State *s)
{
    s->in_reset = true;
    j784s4_resetstatz(s, true, 0);
}

void ti_j784s4_reset_end(TIJ784S4State *s)
{
    TIK3VtmState *vtm = TI_K3_VTM(object_resolve_path_component(OBJECT(s),
                                                                "wkup_vtm0"));

    s->in_reset = false;
    /* the glitch flags after the reset (kept by a warm one) to the ESM */
    for (int i = 0; i < TI_J784S4_GLDTC_NUM; i++) {
        j784s4_gldtc_update(s, i);
    }
    s->thermal_hold = vtm->maxt_alert;
    if (!vtm->maxt_alert) {
        j784s4_resetstatz(s, true, 1);
        return;
    }
    /* THERM_MAXTEMP_OUTRANGE_ALERT still high: the SoC stays in reset */
    qemu_log_mask(CPU_LOG_RESET, "ti-j784s4: held in reset by the VTM's "
                  "maximum temperature alert until it falls\n");
    for (int i = 0; i < s->a72_num; i++) {
        j784s4_cpu_hold(&s->a72[i]);
    }
    for (int i = 0; i < s->r5f_num; i++) {
        j784s4_cpu_hold(&s->r5[i].cpu);
    }
}

static void ti_j784s4_reset_pin(TIJ784S4State *s, bool req, int level)
{
    bool *pin = req ? &s->reset_reqz_pin : &s->mcu_resetz_pin;
    bool fall = *pin && !level;

    *pin = level;
    if (!fall) {
        return;
    }
    if (req) {
        ti_j784s4_main_reset_request(s, TI_J784S4_RST_SRC_RESET_REQZ_PIN);
    } else {
        ti_j784s4_warm_reset_request(s, TI_J784S4_RST_SRC_MCU_RSTZ_PIN);
    }
}

static void ti_j784s4_mcu_resetz(void *opaque, int n, int level)
{
    ti_j784s4_reset_pin(opaque, false, level);
}

static void ti_j784s4_reset_reqz(void *opaque, int n, int level)
{
    ti_j784s4_reset_pin(opaque, true, level);
}

/*
 * Camera inputs (docs/j784s4/blocks/camera/model.md): CSI_RX_IF0-2 at
 * 0x04500000 +
 * n * 0x10000 and DPHY_RX0-2 at 0x04580000 + n * 0x10000 (TI's dtb, the
 * workbook sheets 075 and 099); CSI_RX_IFn's CSI_IRQ, CSI_ERR_IRQ and
 * CSI_LEVEL to GIC SPI_IN 184/185/186 + 4n (appendix
 * 002-interrupts-outputs.csv), i.e. SPI 152/153/154 + 4n (TI's dtb gives
 * 152 "irq" and 153 "error_irq").  They sit over the unimplemented
 * regions "ti_csi2rx<n>" and "dphy<n>" of j784s4_blocks.
 */
/*
 * CSI_RX_IFn and DPHY_RXn module resets: MAIN PSC0 LPSC 53-55 and 58-60
 * (TRM SPRUJ52E 5.2, power domain 2; 12.7.1.3.2: the device LPSC gives
 * CSI_RX_IF an asynchronous, active-low hardware reset; 12.7.2.1.3
 * DPHY_RX_RST). The PSC's "lpsc-rst" pulse resets the device
 * (for CSI_RX_IFn also its ECC aggregator).
 */
#define J784S4_CSI_RX_IF0_LPSC  53
#define J784S4_DPHY_RX0_LPSC    58

typedef struct J784S4CsiLpsc {
    TIJ784S4State *s;
    int n;
    bool dphy;
} J784S4CsiLpsc;

static void ti_j784s4_csi_lpsc_rst(void *opaque, int line, int level)
{
    J784S4CsiLpsc *x = opaque;
    g_autofree char *dn = g_strdup_printf(x->dphy ? "dphy-rx%d" :
                                          "csi-rx-if%d", x->n);
    g_autofree char *en = g_strdup_printf("csi_rx_if%d_ecc_aggr", x->n);
    Object *d = object_resolve_path_component(OBJECT(x->s), dn);
    Object *e = x->dphy ? NULL :
                object_resolve_path_component(OBJECT(x->s), en);

    if (!level) {
        return;
    }
    if (d) {
        device_cold_reset(DEVICE(d));
    }
    if (e) {
        device_cold_reset(DEVICE(e));
    }
}

/*
 * The CSI_RX_IFn outputs and their destinations (TI appendix
 * J784S4_Appendix_Public_20250628, 002-interrupts-outputs.csv lines
 * 946-977 for n = 0, the same pattern for 1 and 2): CSI_IRQ to GIC
 * SPI_IN 184 + 4n, R5FSS0-2 CORE0/1 INTR_IN 79 + 3n, MAIN2MCU_LVL_INTRTR0
 * IN 254 + 3n; CSI_ERR_IRQ to SPI_IN 185 + 4n, ESM0 196 + n, INTR_IN
 * 78 + 3n, IN 255 + 3n; CSI_LEVEL to SPI_IN 186 + 4n, INTR_IN 80 + 3n,
 * IN 256 + 3n; CSI_FATAL / CSI_NONFATAL to ESM0 200 + 2n / 201 + 2n. The
 * C7x CLEC's SOC_EVENTS_IN copies (184 + 4n to 186 + 4n) come through the
 * GIC SPI tap (ti_j784s4_gic_spi_tap(): every GIC SPI input is also the
 * CLEC input of the same number).
 */
static bool ti_j784s4_csi2_irqs(TIJ784S4State *s, DeviceState *d, int n,
                                Error **errp)
{
    static const struct { int line; int vim; int rtr; int esm; } o[] = {
        { TI_CSI2RX_IRQ_CSI, 79, 254, -1 },
        { TI_CSI2RX_IRQ_ERR, 78, 255, 196 },
        { TI_CSI2RX_IRQ_LEVEL, 80, 256, -1 },
        { TI_CSI2RX_IRQ_FATAL, -1, -1, 200 },
        { TI_CSI2RX_IRQ_NONFATAL, -1, -1, 201 },
    };
    DeviceState *esm = s->esm[TI_J784S4_ESM_MAIN];
    char what[48];

    for (int k = 0; k < ARRAY_SIZE(o); k++) {
        int l = o[k].line;
        bool ok = true;

        if (l <= TI_CSI2RX_IRQ_LEVEL) {
            snprintf(what, sizeof(what), "csi-rx-if%d-irq%d-gic", n, l);
            ok = ti_j784s4_irq_add_sink(s, d, SYSBUS_DEVICE_GPIO_IRQ, l,
                                        qdev_get_gpio_in(DEVICE(&s->gic),
                                                         152 + 4 * n + l),
                                        what, errp);
        }
        if (ok && o[k].esm >= 0) {
            int ev = o[k].esm + (l == TI_CSI2RX_IRQ_ERR ? n : 2 * n);

            snprintf(what, sizeof(what), "csi-rx-if%d-irq%d-esm", n, l);
            ok = ti_j784s4_irq_add_sink(s, d, SYSBUS_DEVICE_GPIO_IRQ, l,
                                        qdev_get_gpio_in(esm, ev), what,
                                        errp);
        }
        if (ok && o[k].rtr >= 0) {
            snprintf(what, sizeof(what), "csi-rx-if%d-irq%d-lvl", n, l);
            ok = ti_j784s4_irq_add_sink(s, d, SYSBUS_DEVICE_GPIO_IRQ, l,
                                        ti_j784s4_intr_input(
                                            s, TI_J784S4_INTR_MAIN2MCU_LVL,
                                            o[k].rtr + 3 * n),
                                        what, errp);
        }
        /* R5FSS0-2 CORE0/1: cores 2-7, those that are CPUs (r5f=) */
        for (int c = 2; ok && o[k].vim >= 0 && c < s->r5f_num; c++) {
            snprintf(what, sizeof(what), "csi-rx-if%d-irq%d-r5-%d", n, l, c);
            ok = ti_j784s4_irq_add_sink(s, d, SYSBUS_DEVICE_GPIO_IRQ, l,
                                        qdev_get_gpio_in(DEVICE(&s->r5[c].vim),
                                                         o[k].vim + 3 * n),
                                        what, errp);
        }
        if (!ok) {
            return false;
        }
    }
    return true;
}

/*
 * DMPAC0_INTD_0 (appendix J784S4_Appendix_Public_20250628 "Interrupts
 * (outputs)"): SYSTEM_INTR_LEVEL_OUT_n (n 0-1) to GIC500SS SPI_IN 206 + n
 * (and so the CLEC's SOC_EVENTS_IN 206 + n), MAIN2MCU_LVL_INTRTR0 input
 * 268 + n and R5FSS0-2 CORE0/1 INTR_IN 32 + n (cores 2-7, those that are
 * CPUs). Inputs wired here (PDK cslr_intr_dmpac0_intd_0.h numbers):
 * CTSET_PULSE (193) from DMPAC0_CTSET_0, DMPAC0_DOF_0's "intd" 0-4 to
 * 0-4 (ROW_DONE, FRAME_DONE, READ_ERROR, WRITE_ERROR, MP0_RD_STATUS_ERR)
 * and DMPAC0_SDE_0's "intr" 0-3 to 16-19 (BLK_DONE, FRAME_DONE,
 * READ_ERROR, WRITE_ERROR), DMPAC0_DRU_0's "error" / "complete" /
 * "local-out" c (0-31) to 96 + c / 128 + c / 160 + c and its "prot-err"
 * to 192; FOCO_0/1's "event" 0-2 to 20-25 in
 * ti_j784s4_realize_dmpac_foco(), the FOCOs being created there. The HTS
 * inputs (PIPE_DONE 32-35, TDONE 56-59, WDTIMER_ERR 64-67) are wired in
 * ti_j784s4_realize_dmpac_hts(); SPARE_DEC / SPARE_PEND have no source.
 */
#define J784S4_DMPAC_INTD_BASE      0x0f401000ULL

static bool ti_j784s4_realize_dmpac_intd(TIJ784S4State *s, Error **errp)
{
    DeviceState *d = DEVICE(&s->dmpac_intd);
    char what[48];

    if (!sysbus_realize(SYS_BUS_DEVICE(d), errp)) {
        return false;
    }
    memory_region_add_subregion(get_system_memory(), J784S4_DMPAC_INTD_BASE,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(d), 0));
    sysbus_connect_irq(SYS_BUS_DEVICE(&s->dmpac_ctset), 0,
                       qdev_get_gpio_in_named(d, "event",
                                              TI_DMPAC_INTD_CTSET_PULSE));
    for (int i = 0; i < TI_K3_DMPAC_DOF_NINTD; i++) {
        qdev_connect_gpio_out_named(DEVICE(&s->dmpac_dof), "intd", i,
                                    qdev_get_gpio_in_named(
                                        d, "event",
                                        TI_DMPAC_INTD_DOF_ROW_DONE + i));
    }
    for (int i = 0; i < TI_K3_DMPAC_SDE_NUM_INTR; i++) {
        qdev_connect_gpio_out_named(DEVICE(&s->dmpac_sde), "intr", i,
                                    qdev_get_gpio_in_named(
                                        d, "event",
                                        TI_DMPAC_INTD_SDE_BLK_DONE + i));
    }
    /* its 32 channels (TI_K3_DRU_MAX_CHANS is the VPAC UTC1's 64) */
    for (int c = 0; c < 32; c++) {
        DeviceState *dru = DEVICE(&s->dmpac_dru);

        qdev_connect_gpio_out_named(dru, "complete", c,
                                    qdev_get_gpio_in_named(
                                        d, "event",
                                        TI_DMPAC_INTD_DRU_COMPLETE(c)));
        qdev_connect_gpio_out_named(dru, "error", c,
                                    qdev_get_gpio_in_named(
                                        d, "event",
                                        TI_DMPAC_INTD_DRU_ERROR(c)));
        qdev_connect_gpio_out_named(dru, "local-out", c,
                                    qdev_get_gpio_in_named(
                                        d, "event",
                                        TI_DMPAC_INTD_DRU_LOCAL_EVENT(c)));
    }
    qdev_connect_gpio_out_named(DEVICE(&s->dmpac_dru), "prot-err", 0,
                                qdev_get_gpio_in_named(
                                    d, "event",
                                    TI_DMPAC_INTD_DRU_PROT_ERROR));
    for (int n = 0; n < TI_K3_DMPAC_INTD_LINES; n++) {
        snprintf(what, sizeof(what), "dmpac-intd-out%d-gic", n);
        if (!ti_j784s4_irq_add_sink(s, d, SYSBUS_DEVICE_GPIO_IRQ, n,
                                    qdev_get_gpio_in(DEVICE(&s->gic),
                                                     206 - 32 + n),
                                    what, errp)) {
            return false;
        }
        snprintf(what, sizeof(what), "dmpac-intd-out%d-lvl", n);
        if (!ti_j784s4_irq_add_sink(s, d, SYSBUS_DEVICE_GPIO_IRQ, n,
                                    ti_j784s4_intr_input(
                                        s, TI_J784S4_INTR_MAIN2MCU_LVL,
                                        268 + n),
                                    what, errp)) {
            return false;
        }
        for (int c = 2; c < s->r5f_num; c++) {
            snprintf(what, sizeof(what), "dmpac-intd-out%d-r5-%d", n, c);
            if (!ti_j784s4_irq_add_sink(s, d, SYSBUS_DEVICE_GPIO_IRQ, n,
                                        qdev_get_gpio_in(
                                            DEVICE(&s->r5[c].vim), 32 + n),
                                        what, errp)) {
                return false;
            }
        }
    }
    return true;
}

static bool ti_j784s4_realize_csi2(TIJ784S4State *s, Error **errp)
{
    for (int n = 0; n < 3; n++) {
        DeviceState *d = qdev_new(TYPE_TI_J784S4_CSI2RX);
        DeviceState *p = qdev_new(TYPE_TI_J784S4_DPHY_RX);
        g_autofree char *cn = g_strdup_printf("csi-rx-if%d", n);
        g_autofree char *pn = g_strdup_printf("dphy-rx%d", n);

        object_property_add_child(OBJECT(s), cn, OBJECT(d));
        object_property_add_child(OBJECT(s), pn, OBJECT(p));
        /* the frame source's PSI-L threads go to the BCDMA CSI */
        qdev_prop_set_uint32(d, "instance", n);
        object_property_set_link(OBJECT(d), "bcdma",
                                 object_resolve_path_component(OBJECT(s),
                                                               "bcdma-csi"),
                                 &error_abort);
        /* the PPI: DPHY_RXn feeds CSI_RX_IFn (TRM 12.7.2.1.3.1) */
        object_property_set_link(OBJECT(d), "dphy", OBJECT(p), &error_abort);
        object_property_set_link(OBJECT(p), "csi", OBJECT(d), &error_abort);
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp) ||
            !sysbus_realize_and_unref(SYS_BUS_DEVICE(p), errp)) {
            return false;
        }
        sysbus_mmio_map(SYS_BUS_DEVICE(d), 0, 0x04500000ULL + n * 0x10000);
        sysbus_mmio_map(SYS_BUS_DEVICE(p), 0, 0x04580000ULL + n * 0x10000);
        if (!ti_j784s4_csi2_irqs(s, d, n, errp)) {
            return false;
        }
        for (int k = 0; k < 2; k++) {
            J784S4CsiLpsc *x = g_new0(J784S4CsiLpsc, 1); /* as the SoC */

            x->s = s;
            x->n = n;
            x->dphy = k;
            qdev_connect_gpio_out_named(DEVICE(&s->main_psc), "lpsc-rst",
                                        (k ? J784S4_DPHY_RX0_LPSC :
                                         J784S4_CSI_RX_IF0_LPSC) + n,
                                        qemu_allocate_irq(
                                            ti_j784s4_csi_lpsc_rst, x, 0));
        }
    }
    return true;
}

/*
 * DPHY_TX_RST (TRM SPRUJ52E 12.8.1.2 Table 12-482): the module reset of
 * PSC0 LPSC 57 LPSC_TX_DPHY (DPHY_TX0, PD_DSS) and LPSC 117 (DPHY_TX1,
 * PD_DSI_1), TRM 5.2.2 Table 5-11. Entering SwRstDisable or SyncReset
 * resets the PHY to sheet 99's values and stops it (its PLL unlocks, as
 * at a machine reset); Disable keeps it. An earlier connection of the
 * LPSC output is kept.
 */
typedef struct J784S4DphyLpsc {
    DeviceState *dphy;
    qemu_irq next;
} J784S4DphyLpsc;

static void ti_j784s4_dphy_lpsc_rst(void *opaque, int line, int level)
{
    J784S4DphyLpsc *x = opaque;

    if (level) {
        device_cold_reset(x->dphy);
    }
    if (x->next) {
        qemu_set_irq(x->next, level);
    }
}

/*
 * DSS_DSI0/1 and DPHY_TX0/1 (docs/j784s4/blocks/dss/model.md): register models
 * with the
 * PLL lock and lane ready TI's Linux cdns-dphy.c / cdns-dsi-core.c poll.
 * Addresses from the workbook sheets 101_DSS_DSI0 (DSI 0x04800000 +
 * n * 0x100000, wrapper 0x04710000 + n * 0x10000) and 99_DPHY_TX0
 * (0x04480000 + n * 0x1000); FUNC_INTR_0 to GIC SPI_IN 632 + n (appendix
 * 002-interrupts-outputs; TI's dtb dsi0 GIC_SPI 600). DSIn's D-PHY is
 * DPHY_TXn. They sit over the unimplemented regions "dsi0",
 * "dsi0_wrapper" and "dphy_tx0" of j784s4_blocks.
 * The other outputs of DSS_DSIn (appendix J784S4_Appendix_Public_20250628,
 * 002-interrupts-outputs dss-dsi0.md / dss-dsi1.md): FUNC_INTR_OUT_0 also
 * to MAIN2MCU_LVL_INTRTR0 IN 224 + n and R5FSS0-2 CORE0/1 INTR_IN 76 + n;
 * SAFETY_ERROR_FATAL_INTR_OUT_0 to ESM0 245 / 248 and
 * SAFETY_ERROR_NONFATAL_INTR_OUT_0 to ESM0 244 / 247 (the ECC aggregator's
 * 246 / 249 are hw/arm/ti-j784s4-periph-ecc.c.inc's). The C7x CLEC copy
 * (SOC_EVENTS_IN 632 + n) is not wired, as for the other blocks; the MCU
 * R5FSS0 has no DSI input.
 * HW-VERIFY(dsi): the chip has a second DSI (DSS_DSI1 0x04900000, wrapper 0x04720000) and DPHY_TX1 (0x04481000), modelled like the first; TI: TRM 12.6.1 and 12.6.2 speak of one DSI, the workbook (sheets 101 and 99, DSS_DSI1 and DPHY_TX1 columns) and appendix 002 (dss-dsi1 FUNC -> SPI_IN 633) list two; check: read 0x049001FC (DSS_DSI1 ID_REG) and 0x04481F00 (DPHY_TX1 WIZ MOD_VER) on an AM69/J784S4 board with TISCI devices 216 and 403 powered: CADD5131h and 69923801h mean they exist
 */
static void j784s4_module_reset_connect(TIK3PscState *psc, unsigned lpsc,
                                        DeviceState **devs, unsigned n);

/* CTRL_MMR0 DPHY_TX0_CTRL / DPHY_TX1_CTRL (sheet 76, partition 1) */
#define J784S4_DPHY_TX_CTRL(n)      (0x4300 + 4 * (n))

typedef struct J784S4DphyPpi {
    TIJ784S4State *s;
    int n;
} J784S4DphyPpi;

/* LANE_FUNC_SEL of DPHY_TXn_CTRL: whose PPI drives DPHY_TXn */
static uint32_t ti_j784s4_dphy_ppi_sel(void *opaque)
{
    J784S4DphyPpi *p = opaque;
    uint32_t v = 0;

    if (p->s->main_ctrlmmr) {
        ti_k3_ctrlmmr_rw_get(TI_K3_CTRLMMR(p->s->main_ctrlmmr),
                             J784S4_DPHY_TX_CTRL(p->n), &v);
    }
    return v & 3;
}

static void j784s4_dphy_tx_ctrl_written(TIJ784S4State *s, hwaddr offset)
{
    for (int n = 0; n < 2; n++) {
        g_autofree char *pn = g_strdup_printf("dphy-tx%d", n);
        Object *o;

        if (offset != J784S4_DPHY_TX_CTRL(n)) {
            continue;
        }
        o = object_resolve_path_component(OBJECT(s), pn);
        if (o) {
            ti_j784s4_dphy_tx_ppi_changed(TI_J784S4_DPHY_TX(o));
        }
    }
}

static bool ti_j784s4_realize_dsi(TIJ784S4State *s, Error **errp)
{
    static const int esm_fatal[2] = { 245, 248 };
    static const int esm_nonfatal[2] = { 244, 247 };
    static const int dphy_lpsc[2] = { 57, 117 };
    DeviceState *esm = s->esm[TI_J784S4_ESM_MAIN];

    for (int n = 0; n < 2; n++) {
        J784S4DphyLpsc *x = g_new0(J784S4DphyLpsc, 1);  /* as the SoC */
        DeviceState *p = qdev_new(TYPE_TI_J784S4_DPHY_TX);
        DeviceState *d = qdev_new(TYPE_TI_J784S4_DSI);
        g_autofree char *pn = g_strdup_printf("dphy-tx%d", n);
        g_autofree char *dn = g_strdup_printf("dss-dsi%d", n);
        char what[48];

        object_property_add_child(OBJECT(s), pn, OBJECT(p));
        object_property_add_child(OBJECT(s), dn, OBJECT(d));
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(p), errp)) {
            return false;
        }
        object_property_set_link(OBJECT(d), "dphy", OBJECT(p), &error_abort);
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
            return false;
        }
        {
            J784S4DphyPpi *pp = g_new0(J784S4DphyPpi, 1);  /* as the SoC */

            pp->s = s;
            pp->n = n;
            TI_J784S4_DPHY_TX(p)->ppi_sel = ti_j784s4_dphy_ppi_sel;
            TI_J784S4_DPHY_TX(p)->ppi_sel_opaque = pp;
        }
        sysbus_mmio_map(SYS_BUS_DEVICE(p), 0, 0x04480000ULL + n * 0x1000);
        sysbus_mmio_map(SYS_BUS_DEVICE(d), 0, 0x04800000ULL + n * 0x100000);
        sysbus_mmio_map(SYS_BUS_DEVICE(d), 1, 0x04710000ULL + n * 0x10000);
        sysbus_connect_irq(SYS_BUS_DEVICE(d), TI_DSI_IRQ_FUNC,
                           qdev_get_gpio_in(DEVICE(&s->gic), 600 + n));
        sysbus_connect_irq(SYS_BUS_DEVICE(d), TI_DSI_IRQ_FATAL,
                           qdev_get_gpio_in(esm, esm_fatal[n]));
        sysbus_connect_irq(SYS_BUS_DEVICE(d), TI_DSI_IRQ_NONFATAL,
                           qdev_get_gpio_in(esm, esm_nonfatal[n]));
        snprintf(what, sizeof(what), "dss-dsi%d-func-lvl", n);
        if (!ti_j784s4_irq_add_sink(s, d, SYSBUS_DEVICE_GPIO_IRQ,
                                    TI_DSI_IRQ_FUNC,
                                    ti_j784s4_intr_input(
                                        s, TI_J784S4_INTR_MAIN2MCU_LVL,
                                        224 + n),
                                    what, errp)) {
            return false;
        }
        snprintf(what, sizeof(what), "dss-dsi%d-func", n);
        if (!ti_j784s4_r5_vim_sinks(s, d, SYSBUS_DEVICE_GPIO_IRQ,
                                    TI_DSI_IRQ_FUNC, -1, 76 + n, what, errp)) {
            return false;
        }
        x->dphy = p;
        x->next = qdev_intercept_gpio_out(DEVICE(&s->main_psc),
                      qemu_allocate_irq(ti_j784s4_dphy_lpsc_rst, x, 0),
                      "lpsc-rst", dphy_lpsc[n]);
        /*
         * Module reset of the DSI itself (TRM 5.2.2 Table 5-11): DSS_DSI0
         * on LPSC_DSI 50 (PD_DSS 2), DSS_DSI1 on LPSC_CSITX_1 116 (with
         * CSI_TX_IF1, PD_DSI_1 36). The LPSC entering SwRstDisable or
         * SyncReset resets the block's registers.
         */
        j784s4_module_reset_connect(&s->main_psc, n ? 116 : 50, &d, 1);
    }
    return true;
}

/*
 * Camera outputs (docs/j784s4/blocks/camera/model.md): CSI_TX_IF0/1 at
 * 0x04400000 +
 * 0x10000 n (TRM Table 2-1: TX_SHIM, CSI2TX_V2 0x4000, INTD 0x8000).
 * Outputs (TI appendix J784S4_Appendix_Public_20250628, interrupts
 * outputs, csi-tx-if0.md / csi-tx-if1.md): CSI_INTERRUPT to GIC SPI_IN
 * 180 / 182, MAIN2MCU_LVL_INTRTR0 IN 250 / 248, R5FSS0-2 CORE0/1 INTR_IN
 * 72 / 74; CSI_LEVEL to SPI_IN 181 / 183, IN 251 / 249, INTR_IN 73 / 75;
 * CSI_FATAL / CSI_NONFATAL to ESM0 212/213 / 278/279.  The C7x CLEC
 * copies are not wired (as for the other blocks).  Module resets: MAIN
 * PSC0 LPSC 56 LPSC_CSITX_0 and 116 LPSC_CSITX_1 (TRM 5.2.2; TRM
 * 12.7.3.4.2 "hardware reset is provided to CSI_TX_IF by device LPSC"),
 * also resetting the instance's two ECC aggregators; an earlier
 * connection of the LPSC output (LPSC 116 also has DSS_DSI1) is kept.
 */
typedef struct J784S4CsiTxLpsc {
    TIJ784S4State *s;
    int n;
    qemu_irq next;
} J784S4CsiTxLpsc;

static void ti_j784s4_csitx_lpsc_rst(void *opaque, int line, int level)
{
    J784S4CsiTxLpsc *x = opaque;

    if (level) {
        static const char *const fmt[] = {
            "csi-tx-if%d", "csi_tx_if%d_ecc_aggr", "csi_tx_if%d_byte_ecc_aggr",
        };

        for (int i = 0; i < ARRAY_SIZE(fmt); i++) {
            g_autofree char *nm = g_strdup_printf(fmt[i], x->n);
            Object *o = object_resolve_path_component(OBJECT(x->s), nm);

            if (o) {
                device_cold_reset(DEVICE(o));
            }
        }
    }
    if (x->next) {
        qemu_set_irq(x->next, level);
    }
}

/*
 * The CSI_RX_IF to CSI_TX_IF loopback (TRM 5.5.6.3: a CSI_TX module can
 * send out again the video stream of any one of the three CSI_RX modules,
 * and the CTRL_MMR0 CSI_RX_LOOPBACK register picks which receiver stream
 * feeds each transmitter; sheet 76
 * CSI_RX_LOOPBACK, reset 8h: CSITX0_LB_SEL 1:0 and CSITX1_LB_SEL 3:2,
 * 0-2 CSI-RX 0-2, 3 reserved): a frame of CSI_RX_IFn's Stream1 goes to
 * stream 0 of each CSI_TX_IF whose LB_SEL is n
 * (ti_j784s4_csi2tx_retransmit()). Out of reset CSI_TX_IF0 takes CSI-RX 0
 * and CSI_TX_IF1 CSI-RX 2.
 */
/* HW-VERIFY(ctrl): CSI_RX_LOOPBACK LB_SEL 3 (reserved) connects no CSI_RX_IF to that CSI_TX_IF, and one CSI_RX_IF may feed both CSI_TX_IFs at once; TI: sheet 76 l.3415 "Others are reserved" for 2'b11, silent on two selects naming one receiver; check: on an EVM stream TI's OV5640 overlay on CSI_RX_IF2 with STREAM1 started (0x04524200 = 1), CSI_TX_IF0/1 CONTROL1 (0x0440002c, 0x0441002c) = 0x10001 and TX_CONF bit 4 set: with 0x001043f0 = 0xa both CSI_TX_IFs' IRQ (0x04404008, 0x04414008) bit 0 set, with 0xb only CSI_TX_IF1's */
#define J784S4_CSI_RX_LOOPBACK      0x43f0

static void ti_j784s4_csi_loopback(void *opaque, uint32_t rx, bool whole,
                                   bool bad)
{
    TIJ784S4State *s = opaque;
    uint32_t v = 0;

    ti_k3_ctrlmmr_rw_get(TI_K3_CTRLMMR(s->main_ctrlmmr),
                         J784S4_CSI_RX_LOOPBACK, &v);
    for (int n = 0; n < 2; n++) {
        g_autofree char *tn = g_strdup_printf("csi-tx-if%d", n);

        if (((v >> (2 * n)) & 3) == rx) {
            ti_j784s4_csi2tx_retransmit(TI_J784S4_CSI2TX(
                object_resolve_path_component(OBJECT(s), tn)), whole, bad);
        }
    }
}

static bool ti_j784s4_realize_csi2tx(TIJ784S4State *s, Error **errp)
{
    static const struct {
        int line; int spi[2]; int rtr[2]; int vim[2]; int esm[2];
    } o[] = {
        { TI_CSI2TX_IRQ_INTERRUPT, { 180, 182 }, { 250, 248 }, { 72, 74 },
          { -1, -1 } },
        { TI_CSI2TX_IRQ_LEVEL, { 181, 183 }, { 251, 249 }, { 73, 75 },
          { -1, -1 } },
        { TI_CSI2TX_IRQ_FATAL, { -1, -1 }, { -1, -1 }, { -1, -1 },
          { 212, 278 } },
        { TI_CSI2TX_IRQ_NONFATAL, { -1, -1 }, { -1, -1 }, { -1, -1 },
          { 213, 279 } },
    };
    static const int lpsc[2] = { 56, 116 };
    DeviceState *esm = s->esm[TI_J784S4_ESM_MAIN];

    for (int n = 0; n < 2; n++) {
        DeviceState *d = qdev_new(TYPE_TI_J784S4_CSI2TX);
        g_autofree char *dn = g_strdup_printf("csi-tx-if%d", n);
        J784S4CsiTxLpsc *x = g_new0(J784S4CsiTxLpsc, 1); /* as the SoC */
        char what[48];

        object_property_add_child(OBJECT(s), dn, OBJECT(d));
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
            return false;
        }
        sysbus_mmio_map(SYS_BUS_DEVICE(d), 0, 0x04400000ULL + n * 0x10000);
        for (int k = 0; k < ARRAY_SIZE(o); k++) {
            int l = o[k].line;
            bool ok = true;

            if (o[k].spi[n] >= 0) {
                snprintf(what, sizeof(what), "csi-tx-if%d-irq%d-gic", n, l);
                ok = ti_j784s4_irq_add_sink(s, d, SYSBUS_DEVICE_GPIO_IRQ, l,
                                            qdev_get_gpio_in(DEVICE(&s->gic),
                                                             o[k].spi[n] - 32),
                                            what, errp);
            }
            if (ok && o[k].esm[n] >= 0) {
                snprintf(what, sizeof(what), "csi-tx-if%d-irq%d-esm", n, l);
                ok = ti_j784s4_irq_add_sink(s, d, SYSBUS_DEVICE_GPIO_IRQ, l,
                                            qdev_get_gpio_in(esm,
                                                             o[k].esm[n]),
                                            what, errp);
            }
            if (ok && o[k].rtr[n] >= 0) {
                snprintf(what, sizeof(what), "csi-tx-if%d-irq%d-lvl", n, l);
                ok = ti_j784s4_irq_add_sink(s, d, SYSBUS_DEVICE_GPIO_IRQ, l,
                                            ti_j784s4_intr_input(
                                                s, TI_J784S4_INTR_MAIN2MCU_LVL,
                                                o[k].rtr[n]),
                                            what, errp);
            }
            /* R5FSS0-2 CORE0/1: cores 2-7, those that are CPUs (r5f=) */
            for (int c = 2; ok && o[k].vim[n] >= 0 && c < s->r5f_num; c++) {
                snprintf(what, sizeof(what), "csi-tx-if%d-irq%d-r5-%d",
                         n, l, c);
                ok = ti_j784s4_irq_add_sink(s, d, SYSBUS_DEVICE_GPIO_IRQ, l,
                                            qdev_get_gpio_in(
                                                DEVICE(&s->r5[c].vim),
                                                o[k].vim[n]),
                                            what, errp);
            }
            if (!ok) {
                return false;
            }
        }
        x->s = s;
        x->n = n;
        x->next = qdev_intercept_gpio_out(DEVICE(&s->main_psc),
                      qemu_allocate_irq(ti_j784s4_csitx_lpsc_rst, x, 0),
                      "lpsc-rst", lpsc[n]);
    }
    /* the CSI_RX_IFs' loopback outputs, muxed by CSI_RX_LOOPBACK */
    for (int n = 0; n < 3; n++) {
        g_autofree char *cn = g_strdup_printf("csi-rx-if%d", n);
        TIJ784S4Csi2RxState *rx = TI_J784S4_CSI2RX(
            object_resolve_path_component(OBJECT(s), cn));

        rx->loopback = ti_j784s4_csi_loopback;
        rx->loopback_opaque = s;
    }
    ti_k3_ctrlmmr_rw_set_modelled(TI_K3_CTRLMMR(s->main_ctrlmmr),
                                  J784S4_CSI_RX_LOOPBACK);
    return true;
}

/*
 * ATL0, the Audio Tracking Logic (TRM 12.5.1;
 * docs/j784s4/blocks/audio/model.md):
 * ATL0_REG 0x031F0000 (1 KiB, TRM Table 2-1), over the stub table's
 * rows; module reset from PSC0 LPSC 4 (ti-dmsc-j784s4-psc.c, ATL0).
 */
#define J784S4_ATL0_LPSC    4

static void ti_j784s4_atl_lpsc_rst(void *opaque, int line, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

/*
 * ATL0's word select ports (TRM SPRUJ52E 5.5.2.3 and Table 5-35; sheet 76
 * ATL_BWSn_SEL 0x82A0 + 4n, ATL_AWSn_SEL 0x82B0 + 4n, n 0-3, WD_SEL 4:0,
 * reset 0, bits 31:5 reserved): a device-level mux per ATL instance picks
 * the source of one AWS and one BWS input of the module: WD_SEL 0-4 the
 * McASP0-4 AFSX (AWS) or AFSR (BWS) pad input (ASYNC mode), 12-16 the
 * McASP0-4 AFSX pad input (SYNC mode, both muxes), 24 / 25 the
 * AUDIO_EXT_REFCLK0 / 1 pad input, every other value tied 0. A pad's
 * level comes from outside, SoC GPIO inputs "mcasp-afsx" 0-4,
 * "mcasp-afsr" 0-4 (also passed to McASPn's "pin-in" 28 / 31, so that
 * PDIN shows them) and "audio-ext-refclk" 0-1, or from the McASP driving
 * the pin as a GPIO output (its "pin-out" 28 / 31; the McASP model's
 * frame sync generator drives no pin); the two are or-ed (no contention
 * model). The mux output follows its source at once, also when WD_SEL
 * changes (an edge where the old and the new source differ, as a
 * combinational mux gives).
 * Mux n feeds the module's atl_io_port_aws[n] / atl_io_port_bws[n] (the
 * reading HW-VERIFY(atl-port-map) in hw/misc/ti-j784s4-atl.c states).
 * HW-VERIFY(atl): an AUDIO_EXT_REFCLKn pad set as an output
 * (AUDIO_REFCLKn_CTRL CLKOUT_EN, bit 15) gives the mux a constant 0 (the
 * model has no clock waveform on the pad; real hardware likely feeds the
 * driven clock back through the input buffer); TI: 5.5.2.3 names the
 * source AUDIO_EXT_REFCLKn_IN, silent on the output case; check: drive
 * AUDIO_EXT_REFCLK0 from ATCLK0 (AUDIO_REFCLK0_CTRL = 0x8018), select it
 * by ATL_AWS0_SEL = 24 with a BWS source: BBSR counting means the pad
 * feeds back.
 */
#define J784S4_ATL_BWS_SEL          0x82a0
#define J784S4_ATL_AWS_SEL          0x82b0
#define J784S4_AUDIO_REFCLK_CTRL    0x82e0
#define J784S4_ATL_WS_NUM           4
#define J784S4_MCASP_NUM            TI_J784S4_MCASP_NUM

/* The level mux value @sel gives (@bws: a BWS mux) */
static bool j784s4_atl_ws_level(TIJ784S4State *s, bool bws, uint32_t sel)
{
    uint32_t ctrl = 0;
    int bit;

    if (sel < J784S4_MCASP_NUM) {
        bit = (bws ? J784S4_ATL_WS_AFSR : J784S4_ATL_WS_AFSX) + sel;
    } else if (sel >= 12 && sel < 12 + J784S4_MCASP_NUM) {
        bit = J784S4_ATL_WS_AFSX + sel - 12;
    } else if (sel == 24 || sel == 25) {
        ti_k3_ctrlmmr_rw_get(TI_K3_CTRLMMR(s->main_ctrlmmr),
                             J784S4_AUDIO_REFCLK_CTRL + 4 * (sel - 24), &ctrl);
        if (ctrl & (1u << 15)) {
            return false;       /* CLKOUT_EN: the pad is an output */
        }
        bit = J784S4_ATL_WS_REFCLK + sel - 24;
    } else {
        return false;           /* tied 1'b0 */
    }
    return extract32(s->atl_ws_pins | s->atl_ws_drv, bit, 1);
}

/* Each mux's output to ATL0's port (the ATL acts on rising edges only) */
static void j784s4_atl_ws_update(TIJ784S4State *s)
{
    if (!s->atl || !s->main_ctrlmmr) {
        return;
    }
    for (int n = 0; n < J784S4_ATL_WS_NUM; n++) {
        uint32_t a = 0, b = 0;

        ti_k3_ctrlmmr_rw_get(TI_K3_CTRLMMR(s->main_ctrlmmr),
                             J784S4_ATL_AWS_SEL + 4 * n, &a);
        ti_k3_ctrlmmr_rw_get(TI_K3_CTRLMMR(s->main_ctrlmmr),
                             J784S4_ATL_BWS_SEL + 4 * n, &b);
        qemu_set_irq(qdev_get_gpio_in_named(s->atl, "aws", n),
                     j784s4_atl_ws_level(s, false, a & 0x1f));
        qemu_set_irq(qdev_get_gpio_in_named(s->atl, "bws", n),
                     j784s4_atl_ws_level(s, true, b & 0x1f));
    }
}

/* CTRL_MMR0 written: the muxes and the AUDIO_EXT_REFCLK pad directions */
static void j784s4_atl_ws_written(TIJ784S4State *s, hwaddr offset)
{
    if ((offset >= J784S4_ATL_BWS_SEL &&
         offset < J784S4_ATL_AWS_SEL + 4 * J784S4_ATL_WS_NUM) ||
        offset == J784S4_AUDIO_REFCLK_CTRL ||
        offset == J784S4_AUDIO_REFCLK_CTRL + 4) {
        j784s4_atl_ws_update(s);
    }
}

static void j784s4_atl_ws_pin(TIJ784S4State *s, int bit, int level)
{
    s->atl_ws_pins = deposit32(s->atl_ws_pins, bit, 1, level != 0);
    j784s4_atl_ws_update(s);
}

static void j784s4_mcasp_afsx_in(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;

    qemu_set_irq(qdev_get_gpio_in_named(DEVICE(&s->mcasp[n]), "pin-in",
                                        J784S4_MCASP_PIN_AFSX), level);
    j784s4_atl_ws_pin(s, J784S4_ATL_WS_AFSX + n, level);
    j784s4_mcasp_axr_update(s);
}

static void j784s4_mcasp_afsr_in(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;

    qemu_set_irq(qdev_get_gpio_in_named(DEVICE(&s->mcasp[n]), "pin-in",
                                        J784S4_MCASP_PIN_AFSR), level);
    j784s4_atl_ws_pin(s, J784S4_ATL_WS_AFSR + n, level);
    j784s4_mcasp_axr_update(s);
}

/*
 * McASP @n drives its AFSX (line 0) or AFSR (line 1) pin as a GPIO: the
 * ATL word select muxes and the MCASPn_CTRL AXR14/15 muxes see it
 */
static void j784s4_mcasp_fs_out(void *opaque, int line, int level)
{
    TIJ784S4State *s = opaque;
    int n = line >> 1;
    int bit = (line & 1 ? J784S4_ATL_WS_AFSR : J784S4_ATL_WS_AFSX) + n;

    s->atl_ws_drv = deposit32(s->atl_ws_drv, bit, 1, level != 0);
    j784s4_atl_ws_update(s);
    j784s4_mcasp_axr_update(s);
}

static void j784s4_audio_ext_refclk_in(void *opaque, int n, int level)
{
    j784s4_atl_ws_pin(opaque, J784S4_ATL_WS_REFCLK + n, level);
}

static bool ti_j784s4_realize_atl(TIJ784S4State *s, Error **errp)
{
    DeviceState *d = qdev_new(TYPE_TI_J784S4_ATL);

    object_property_add_child(OBJECT(s), "atl0", OBJECT(d));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
        return false;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(d), 0, 0x031F0000ULL);
    qdev_connect_gpio_out_named(DEVICE(&s->main_psc), "lpsc-rst",
                                J784S4_ATL0_LPSC,
                                qemu_allocate_irq(ti_j784s4_atl_lpsc_rst,
                                                  d, 0));
    s->atl = d;
    qdev_init_gpio_in_named(DEVICE(s), j784s4_mcasp_afsx_in, "mcasp-afsx",
                            J784S4_MCASP_NUM);
    qdev_init_gpio_in_named(DEVICE(s), j784s4_mcasp_afsr_in, "mcasp-afsr",
                            J784S4_MCASP_NUM);
    qdev_init_gpio_in_named(DEVICE(s), j784s4_audio_ext_refclk_in,
                            "audio-ext-refclk", 2);
    for (int n = 0; n < J784S4_MCASP_NUM; n++) {
        qdev_connect_gpio_out_named(DEVICE(&s->mcasp[n]), "pin-out",
            J784S4_MCASP_PIN_AFSX,
            qemu_allocate_irq(j784s4_mcasp_fs_out, s, 2 * n));
        qdev_connect_gpio_out_named(DEVICE(&s->mcasp[n]), "pin-out",
            J784S4_MCASP_PIN_AFSR,
            qemu_allocate_irq(j784s4_mcasp_fs_out, s, 2 * n + 1));
    }
    for (int n = 0; n < J784S4_ATL_WS_NUM; n++) {
        ti_k3_ctrlmmr_rw_set_modelled(TI_K3_CTRLMMR(s->main_ctrlmmr),
                                      J784S4_ATL_AWS_SEL + 4 * n);
        ti_k3_ctrlmmr_rw_set_modelled(TI_K3_CTRLMMR(s->main_ctrlmmr),
                                      J784S4_ATL_BWS_SEL + 4 * n);
    }
    return true;
}

/*
 * EPWM0-5, ECAP0-2 and EQEP0-2 share one LPSC: TRM SPRUJ52E 5.2.2 Table
 * 5-11, GP_Core_CTL (PD 0) LPSC_PER_motor 6 (ti-dmsc-j784s4-psc.c: the
 * TISCI devices ECAP0-2, EPWM0-5, EQEP0-2 on LPSC 6). The PSC's
 * "lpsc-rst" pulse of LPSC 6 resets all twelve. The EPWMs' TB_CLKEN and
 * EALLOW inputs come from CTRL_MMR0 EPWMn_CTRL, which the LPSC does not
 * reset: they are given again from the register after the reset.
 * HW-VERIFY(epwm): an LPSC 6 module reset (SwRstDisable) leaves CTRL_MMR0 EPWMn_CTRL as it was and the EPWM's time base runs again on it once the LPSC is back in Enable; TI: TRM 5.2.2 Table 5-11 puts only the EPWM/ECAP/EQEP modules under LPSC 6, sheet 76 gives EPWMn_CTRL a system reset only; check: EPWM0_CTRL = 1 (0x00104140), TBCTL CTRMODE up, LPSC 6 SwRstDisable then Enable, TBCNT (0x03000008) counts again without rewriting EPWM0_CTRL
 */
#define J784S4_MOTOR_LPSC   6

static void ti_j784s4_motor_lpsc_rst(void *opaque, int line, int level)
{
    TIJ784S4State *s = opaque;

    if (!level) {
        return;
    }
    for (int i = 0; i < TI_J784S4_EPWM_NUM; i++) {
        device_cold_reset(s->epwm[i]);
    }
    for (int i = 0; i < TI_J784S4_ECAP_NUM; i++) {
        device_cold_reset(s->ecap[i]);
        device_cold_reset(s->eqep[i]);
    }
    for (int i = 0; i < TI_J784S4_EPWM_NUM; i++) {
        uint32_t v = 0;

        ti_k3_ctrlmmr_rw_get(TI_K3_CTRLMMR(s->main_ctrlmmr),
                             J784S4_EPWM_CTRL + 4 * i, &v);
        j784s4_epwm_ctrl_written(s, J784S4_EPWM_CTRL + 4 * i, v);
    }
}

static bool ti_j784s4_connect_motor_lpsc(TIJ784S4State *s, Error **errp)
{
    if (!s->epwm[0]) {
        return true;
    }
    return ti_j784s4_irq_add_sink(s, DEVICE(&s->main_psc), "lpsc-rst",
                                  J784S4_MOTOR_LPSC,
                                  qemu_allocate_irq(ti_j784s4_motor_lpsc_rst,
                                                    s, 0),
                                  "motor-lpsc", errp);
}

/*
 * McASP0-4 share LPSC_per_audio 3 (TRM SPRUJ52E 5.2.2 Table 5-11, PD 0
 * GP_Core_CTL; ti-dmsc-j784s4-psc.c: TISCI devices 265-269 on LPSC 3).
 * The PSC's "lpsc-rst" pulse of LPSC 3 resets the five McASPs (their
 * registers, FIFOs, interrupt lines and driven pins, as a system reset).
 */
#define J784S4_AUDIO_LPSC   3

static void ti_j784s4_audio_lpsc_rst(void *opaque, int line, int level)
{
    TIJ784S4State *s = opaque;

    if (level) {
        for (int i = 0; i < TI_J784S4_MCASP_NUM; i++) {
            device_cold_reset(DEVICE(&s->mcasp[i]));
        }
    }
}

static bool ti_j784s4_connect_audio_lpsc(TIJ784S4State *s, Error **errp)
{
    return ti_j784s4_irq_add_sink(s, DEVICE(&s->main_psc), "lpsc-rst",
                                  J784S4_AUDIO_LPSC,
                                  qemu_allocate_irq(ti_j784s4_audio_lpsc_rst,
                                                    s, 0),
                                  "audio-lpsc", errp);
}

/*
 * NAVSS0_SPINLOCK_0 (TISCI device 316) is on MAIN PSC0 LPSC 0,
 * LPSC_main_alwayson (TRM SPRUJ52E 5.2.2 Table 5-11; ti-dmsc-j784s4-psc.c),
 * whose module reset is that of all of MAIN NAVSS (5.3.2 Table 5-28,
 * psc_mod_mnlp_main_alwayson_rst, MAIN_NAVSS_0 *_rst_mod_g_rst_n). TRM
 * 7.2.2.2: powering the spinlock module off loses its locks. The PSC's
 * "lpsc-rst" pulse of LPSC 0 (a GO into SwRstDisable or SyncReset) frees
 * every lock, as SYSCONFIG.SOFT_RESET does. The same pulse resets the 24
 * NAVSS0 mailbox clusters (NAVSS0_MAILBOX_0 / MAILBOX1_0, TISCI devices
 * 284 on, also on LPSC 0): their message FIFOs empty and their user
 * interrupt enables and raw events clear, as at power-on (TRM 7.1.2.1
 * Table 7-3: MAILBOX0_RST is MODSS_RST, source LPSC). The other NAVSS
 * blocks on that LPSC are not reset by it (not modelled).
 */
/* HW-VERIFY(power): the module reset of LPSC 0 empties the NAVSS0 mailbox FIFOs; TI: TRM SPRUJ52E Table 5-28 gives psc_mod_mnlp_main_alwayson_rst to MAIN_NAVSS_0 (modss_rst_mod_g_rst_n, "Main NAVSS Reset"), silent on which NAVSS registers it reaches; check: with JTAG on an MCU R5F only, write 0x1234 to MESSAGE_0 0x31F80040, read MSG_STATUS_0 0x31F800C0 (1), take MDCTL_0 0x00400A00 to 0 then 3 with PTCMD 0x00400120 = 1 each time, read MSG_STATUS_0 again: 0 means the model is right */
/* HW-VERIFY(power): a GO that takes MAIN PSC0 LPSC 0 (LPSC_main_alwayson) to SwRstDisable is carried out and frees every NAVSS0_SPINLOCK_0 lock; TI: TRM SPRUJ52E 7.2.2.2 (powering the module off loses the locks), Table 5-11 (PD 0 "PD can be disabled: No", silent on whether LPSC 0 itself can be), Table 5-28 (LPSC 0 drives the MAIN NAVSS module resets); check: with JTAG on an MCU R5F only (MAIN NAVSS, MSMC and the A72 go down with it): read LOCK_REG_0 0x30E00800 (0, now taken), write MDCTL_0 0x00400A00 = 0, PTCMD 0x00400120 = 1, then MDCTL_0 = 3, PTCMD = 1, read SYSTATUS 0x30E00014: IN_USE0 (bit 0) clear and LOCK_REG_0 reading 0 again mean the model is right */
#define J784S4_SPINLOCK_LPSC    0

static void ti_j784s4_spinlock_lpsc_rst(void *opaque, int line, int level)
{
    TIJ784S4State *s = opaque;

    if (level) {
        device_cold_reset(DEVICE(&s->hwspinlock));
        for (int k = 0; k < TI_J784S4_MBOX_CLUSTERS; k++) {
            device_cold_reset(DEVICE(&s->mailbox0[k]));
            device_cold_reset(DEVICE(&s->mailbox1[k]));
        }
    }
}

static bool ti_j784s4_connect_spinlock_lpsc(TIJ784S4State *s, Error **errp)
{
    return ti_j784s4_irq_add_sink(s, DEVICE(&s->main_psc), "lpsc-rst",
                                  J784S4_SPINLOCK_LPSC,
                                  qemu_allocate_irq(ti_j784s4_spinlock_lpsc_rst,
                                                    s, 0),
                                  "spinlock-lpsc", errp);
}

/*
 * VPAC0 / VPAC1 (docs/j784s4/blocks/vpac/model.md): the configuration space of
 * the
 * vision pre-processing accelerators at 0x03800000 / 0x03C00000, 2 MiB
 * each (TRM SPRUJ52E Table 2-1; the UTC DRUs above them:
 * ti_j784s4_realize_vpac_utc()).
 * Outputs VPACn_VPAC_LEVEL_OUT_0-5 (TI appendix J784S4_Appendix_Public_
 * 20250628, 002-interrupts-outputs.csv l.8114-8167 for VPAC0, the VPAC1
 * rows the same way): GIC SPI_IN 200 + k / 654 + k (SPI 168 + k /
 * 622 + k), MAIN2MCU_LVL_INTRTR0 IN 270 + k / 40 + k, R5FSS0-2 CORE0/1
 * INTR_IN 34 + k / 330 + k, and the C7x CLEC's SOC_EVENTS_IN 200 + k /
 * 654 + k through the GIC SPI tap (ti_j784s4_gic_spi_tap(): every GIC
 * SPI input is also the CLEC input of the same number; qtest
 * /j784s4-clec-ipc-behav/c7x/vpac-level-out). Module reset: MAIN PSC0
 * LPSC 106 / 112 (TISCI devices 399 / 400, ti-dmsc-j784s4-psc.c), whose
 * "lpsc-rst" pulse resets the device. The same LPSC's clock stop request and acknowledge are the NF's
 * nf_clkstop_req / nf_clkstop_ack (6.7.6.6.5; ti-j784s4-vpac-nf.c.inc).
 * Each VPAC's SL2 (TRM Table 2-1 VPACn_VPAC_TOP_PAC_BASE_MEM_SLV_
 * CBASS_STRIPE_MSRAM_SLV, 512 KB at 0x4F00000000 / 0x4F00400000; TRM
 * 6.7.2.5: no ECC) is plain RAM, as DMPAC0's: software and the UTC place
 * the HWAs' buffers there; the accelerators do not read or write it (no
 * pixel processing).
 * HW-VERIFY(vpac): the VPAC SL2 keeps its contents over a VPAC LPSC reset and reads and writes like RAM from every initiator with any access size; TI: TRM 6.7.2.5 says only that it holds mostly pixel data without ECC, Table 2-1 gives the window; check: on an EVM with VPAC0 on write a pattern at 0x4F00000000, SwRstDisable and enable LPSC 106, read it back
 */
static void ti_j784s4_vpac_lpsc_rst(void *opaque, int line, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

/*
 * The UTC DRUs of VPAC @i (TRM SPRUJ52E 6.7.2.6: UTC0 the real-time one,
 * 32 channels; UTC1 the non-real-time one, 64 channels; 10.4.3.8 Table
 * 10-236: no cache warm, no direct TR submission, no reformatting, no
 * embedded firewall, events as a bit vector), 1 MiB each at VPAC + 2 MiB
 * (UTC0) and + 3 MiB (UTC1) (workbook sheet 248_VPAC0 regions
 * VPAC_DRU_UTC_VPAC0/1: DRU_PID 662C1102h / 662C0902h, DRU_CAPABILITIES
 * 59000D0F00h, QUEUE_CFG_j j 0-4, no MMU region, no CHCORE region).
 * Their events go to the VPAC INTD @vpac (6.7.2.4 Table 6-125: UTC0
 * COMPLETE[31:0] to group 4, UTC1 COMPLETE[63:0] to groups 5 and 6;
 * Table 6-126, group 7: bit 0 UTC0_ERR, 1 UTC1_ERR, 2 UTC0_PROT_ERR,
 * 3 UTC1_PROT_ERR). MAIN_RST, the VPAC's LPSC reset, resets them too
 * (6.7.2.3). Their TRs come only over PSI-L from the main UDMA's
 * external channels: UTC k of VPAC i has PSI-L destination threads
 * C820h + 60h i + 20h k on (TRM Table 5-71: VPAC/DMPAC 4820h-48FFh; TI's
 * PDK csl_psilcfg_thread_map.h: VPAC_TC0_CC 4820h 32, VPAC_TC1_CC 4840h
 * 64, VPAC1_TC0_CC 4880h 32, VPAC1_TC1_CC 48A0h 64, its
 * CSL_PSIL_VPAC_TC_TX_CH() the same sum).
 * HW-VERIFY(vpac): UTC0_ERR / UTC1_ERR is one pulse per channel error event of that UTC (the OR of its ERROR_EVENT[n] lines, ERR_EVT_SET0 bit n too); TI: Table 6-126 gives one "UTC0 error" event per UTC, not which DRU outputs make it; check: on the EVM enable INTD ENABLE_REG_LEVEL_VPAC_OUT_0_7 bit 0 (0x0380411C = 1), write 1 to VPAC0 UTC0 ERR_EVT_SET0 (0x03A04080) and read STATUS_REG_LEVEL_VPAC_OUT_0_7 (0x0380451C) bit 0
 * A UTC channel's LOCALOUT event (end of a TR) goes to the VPAC's HTS as
 * the task done of the DMA scheduler with that channel_number (6.7.2.6:
 * UTC0 channel n is 64 + n, UTC1 channel n is n; the HTS side is
 * vpac_utc_local_in() in ti-j784s4-vpac.c).
 * HW-VERIFY(vpac): a UTC channel's LOCALOUT event reaches no INTD bit, only the HTS DMA schedulers (see vpac_utc_local_in); TI: Tables 6-125 / 6-126 list no LOCALOUT event, 6.7.2.8 names the UTC channels as the HTS's DMA schedulers' end points; check: write 1 to VPAC0 UTC0 LOCAL_EVT_SET0 (0x03A040C0) and see that no INTD STATUS bit changes
 */
static bool ti_j784s4_realize_vpac_utc(TIJ784S4State *s, DeviceState *vpac,
                                       int i, hwaddr vpac_base, int lpsc,
                                       Error **errp)
{
    static const struct {
        uint64_t pid;
        uint32_t chans;
        int grp;            /* COMPLETE[n]: INTD group grp + n / 32 */
    } u[2] = {
        { 0x662C1102ULL, 32, 4 },
        { 0x662C0902ULL, 64, 5 },
    };
    char what[48];

    for (int k = 0; k < 2; k++) {
        DeviceState *d = qdev_new(TYPE_TI_K3_DRU);
        g_autofree char *name = g_strdup_printf("vpac%d-utc%d", i, k);

        object_property_add_child(OBJECT(s), name, OBJECT(d));
        qdev_prop_set_string(d, "name", name);
        qdev_prop_set_uint32(d, "num-chans", u[k].chans);
        qdev_prop_set_uint64(d, "pid", u[k].pid);
        qdev_prop_set_uint64(d, "capabilities", 0x59000D0F00ULL);
        qdev_prop_set_uint32(d, "num-queues", 5);
        qdev_prop_set_bit(d, "cpu-submit", false);
        qdev_prop_set_bit(d, "pri-mask0", true);
        object_property_set_link(OBJECT(d), "udmap", OBJECT(&s->main_udmap),
                                 &error_abort);
        qdev_prop_set_uint32(d, "psil-thread",
                             J784S4_PSIL_VPAC_DMPAC + 0x60 * i + 0x20 * k);
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
            return false;
        }
        sysbus_mmio_map(SYS_BUS_DEVICE(d), 0,
                        vpac_base + 0x200000 + k * 0x100000);
        for (uint32_t n = 0; n < u[k].chans; n++) {
            qdev_connect_gpio_out_named(d, "complete", n,
                                        qdev_get_gpio_in_named(
                                            vpac, TI_VPAC_INTD_EVENT,
                                            (u[k].grp + n / 32) * 32 +
                                            n % 32));
            qdev_connect_gpio_out_named(d, "error", n,
                                        qdev_get_gpio_in_named(
                                            vpac, TI_VPAC_INTD_EVENT,
                                            7 * 32 + k));
            qdev_connect_gpio_out_named(d, "local-out", n,
                                        qdev_get_gpio_in_named(
                                            vpac, TI_VPAC_UTC_LOCAL,
                                            (k ? 0 : 64) + n));
        }
        qdev_connect_gpio_out_named(d, "prot-err", 0,
                                    qdev_get_gpio_in_named(
                                        vpac, TI_VPAC_INTD_EVENT,
                                        7 * 32 + 2 + k));
        snprintf(what, sizeof(what), "vpac%d-utc%d-lpsc-rst", i, k);
        if (!ti_j784s4_irq_add_sink(s, DEVICE(&s->main_psc), "lpsc-rst",
                                    lpsc,
                                    qemu_allocate_irq(ti_j784s4_vpac_lpsc_rst,
                                                      d, 0),
                                    what, errp)) {
            return false;
        }
    }
    return true;
}

/*
 * LDC0_M_MST of VPAC0 / VPAC1 through CBASS_AC_NONSAFE0 (TRM SPRUJ52E
 * 3.2.1; workbook sheet 12 region CBASS_AC_NONSAFE_QOS): the read of
 * channel n takes the map IVPAC_TOP_MAIN_i_LDC0_M_MST_MAPn (VPAC0
 * 0x45DC1D00, VPAC1 0x45DC2900, + 4 n): ATYPE 29:28, VIRTID 27:16 and the
 * initial ORDERID 7:4; the group map SLV_LINKGRP_1_GRP_MAP1/2 (VPAC0
 * 0x45DC1C00/1C04, VPAC1 0x45DC2800/2804) holds the final order ID of
 * each initial one (ORDERIDx, 3.2.1: "take the initial order ID value
 * and result in a final order ID value"). ATYPE 1 (intermediate) goes
 * through a NAVSS0 PVU (8.3.2.17: the PVU translates only those), PVU0
 * for final order ID 10-15 and PVU1 for 0-9 (Table 5-85 "OrderID
 * range"), with the map's VIRTID and chanID class 0 (chanid[11:2] tied
 * low, 6.7.4.2.20): translated, or faulted (a bus error to the LDC,
 * VBUSMR_ERR). ATYPE 0, 2 and 3 are physical reads.
 * Not acted on: EPRIORITY (no arbitration in QEMU) and ASEL (PCIe or the
 * ACP: no such path in the model): stored only (ti-k3-cbass-qos.c).
 *
 * HW-VERIFY(cbass-qos): LDC0_M_MST_MAPn is the map of the LDC read with chanid n (0 mesh, 1 luma, 2 chroma); TI: sheet 12 "per channel" maps MAP0-2 and TRM 6.7.4.2.20 chanid[1:0] 0-2, the tie between them is silent; check: on an EVM give MAP1 (0x45DC1D04) ATYPE 1 with PVU1 enabled and no TLB entry, run a luma-only LDC frame and see PVU1's EXCEPTION_LOGGING_HEADER0 (0x30F81124) record the fault, then the same with MAP0 and see none
 * HW-VERIFY(cbass-qos): an intermediate-address read of LDC0_M_MST reaches PVU0 or PVU1 by its final order ID through SLV_LINKGRP_1_GRP_MAP1/2 (10-15 PVU0, 0-9 PVU1); TI: Table 5-85 gives each PVU an OrderID range and 3.2.1 the group maps, which group carries the path to the PVUs is silent; check: on an EVM, both PVUs enabled with no TLB entries, MAP1 ATYPE 1 ORDERID 2 and GRP_MAP1 ORDERID2 = Ah: a luma frame's fault lands in PVU0's HEADER0 (0x30F80124), with ORDERID2 = 0 in PVU1's (0x30F81124)
 * HW-VERIFY(cbass-qos): the PVU sees LDC0_M_MST's read as privileged and non-secure (priv 1, secure 0), the ISC's rewrite not applied before it; TI: 3.2.3 places the ISC at the initiator, 8.3.2.13 checks priv and secure, silent on the LDC's own bits; check: on an EVM with a PVU1 TLB entry giving supervisor read only (PPERM SR), the frame reads without a fault, and with user read only it faults with code 3
 */
#define J784S4_AC_LDC_MAP(i)    ((i) ? 0x2900 : 0x1d00)
#define J784S4_AC_LDC_GRP(i)    ((i) ? 0x2800 : 0x1c00)

static MemTxResult j784s4_ldc_read(void *opaque, int vpac, unsigned chan,
                                   uint64_t addr, void *buf, unsigned len,
                                   MemTxAttrs attrs)
{
    TIJ784S4State *s = opaque;
    TIK3CbassQos *qos = s->cbass_qos_ac ? TI_K3_CBASS_QOS(s->cbass_qos_ac) :
                        NULL;
    uint32_t map, grp;
    unsigned oid;
    TIK3PvuTxn t;

    if (!qos) {
        return dma_memory_read(&address_space_memory, addr, buf, len, attrs);
    }
    map = ti_k3_cbass_qos_reg(qos, J784S4_AC_LDC_MAP(vpac) + 4 * chan);
    if (extract32(map, 28, 2) != 1) {
        return dma_memory_read(&address_space_memory, addr, buf, len, attrs);
    }
    oid = extract32(map, 4, 4);
    grp = ti_k3_cbass_qos_reg(qos, J784S4_AC_LDC_GRP(vpac) + (oid / 8) * 4);
    oid = extract32(grp, (oid % 8) * 4, 4);
    t = (TIK3PvuTxn) {
        .addr = addr,
        .len = len,
        .virtid = extract32(map, 16, 12),
        .chan_class = 0,
        .atype = 1,
        .priv = !attrs.user,
        .secure = attrs.secure,
        .route_id = vpac ? 2570 : 2560,
    };
    return ti_k3_pvu_dma_rw(TI_K3_PVU(s->pvu[oid >= 10 ? 0 : 1]), &t, buf,
                            attrs);
}

static bool ti_j784s4_realize_vpac(TIJ784S4State *s, Error **errp)
{
    static const struct {
        hwaddr base;
        int spi_in, lvl, vim, lpsc;
    } v[2] = {
        { 0x03800000ULL, 200, 270, 34, 106 },
        { 0x03c00000ULL, 654, 40, 330, 112 },
    };
    char what[48];

    for (int i = 0; i < 2; i++) {
        DeviceState *d;
        g_autofree char *name = NULL;
        bool ok = true;

        /*
         * TDA4VPE4/TDA4APE4 (has-vpac1 off; SPRSPB4C Table 4-1 VPAC "1",
         * TDA4xPE6 "2"): no VPAC1, its window and SL2 left to the
         * catch-all map; its ECC aggregators, LBIST and LPSC 112 stay, as
         * C71SS3's PBIST does on TDA4xP.
         * HW-VERIFY(vpac): on TDA4VPE4 and TDA4APE4 the VPAC that is missing is VPAC1 (0x03c00000, SL2 0x4f00400000; DEVICE_FEATURE4 bit 19 VPAC1 clear), VPAC0 present, and VPAC1's address space behaves as unmapped (logged, reads 0); TI: SPRSPB4C Table 4-1 gives TDA4xPE4 VPAC "1" without naming the instance, the TRM gives no behaviour for a block a part lacks; check: on a TDA4VPE4 board U-Boot md.l 0x43000070 1 (bits 19:18 read 01b if VPAC1 is the one off) and md.l 0x03c00000 1: note value or abort
         * AM6958 (has-vpac0 and has-vpac1 off; SPRSP92F Table 4-1 VPAC
         * "No", AM69A98/AM69A78 "2"): neither VPAC, as VPAC1 above.
         * HW-VERIFY(vpac): on AM6958 neither VPAC exists: DEVICE_FEATURE4 (0x43000070) bits 19:18 VPAC1/VPAC0 read 0 and VPAC0's address space (0x03800000, SL2 0x4f00000000) behaves as unmapped; TI: SPRSP92F Table 4-1 gives AM6958 VPAC "No", workbook sheet 76 gives the fields reset X (efuse), no part's value, the TRM gives no behaviour for a block a part lacks; check: on an AM6958 board U-Boot md.l 0x43000070 1 and md.l 0x03800000 1: note value or abort
         */
        if (!(i ? s->has_vpac1 : s->has_vpac0)) {
            continue;
        }
        d = qdev_new(TYPE_TI_J784S4_VPAC);
        name = g_strdup_printf("vpac%d", i);

        object_property_add_child(OBJECT(s), name, OBJECT(d));
        qdev_prop_set_uint32(d, "instance", i);
        /* LDC0_M_MST: Route ID 2560 / 2570 (appendix 008) */
        qdev_prop_set_uint16(d, "ldc-requester-id",
                             ti_k3_routeid_requester(i ? 2570 : 2560));
        object_property_set_link(OBJECT(d), "ldc-fwl", OBJECT(&s->fwl),
                                 &error_abort);
        TI_J784S4_VPAC(d)->ldc_read = j784s4_ldc_read;
        TI_J784S4_VPAC(d)->ldc_read_opaque = s;
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
            return false;
        }
        sysbus_mmio_map(SYS_BUS_DEVICE(d), 0, v[i].base);
        snprintf(what, sizeof(what), "j784s4.vpac%d-sl2", i);
        if (!memory_region_init_ram(&s->vpac_sl2[i], OBJECT(s), what,
                                    0x80000, errp)) {
            return false;
        }
        memory_region_add_subregion(get_system_memory(),
                                    0x4f00000000ULL + i * 0x400000ULL,
                                    &s->vpac_sl2[i]);
        for (int k = 0; ok && k < TI_VPAC_NUM_OUT; k++) {
            snprintf(what, sizeof(what), "vpac%d-out%d-gic", i, k);
            ok = ti_j784s4_irq_add_sink(s, d, SYSBUS_DEVICE_GPIO_IRQ, k,
                                        qdev_get_gpio_in(DEVICE(&s->gic),
                                                         v[i].spi_in - 32 + k),
                                        what, errp);
            snprintf(what, sizeof(what), "vpac%d-out%d-lvl", i, k);
            ok = ok && ti_j784s4_irq_add_sink(s, d, SYSBUS_DEVICE_GPIO_IRQ, k,
                                              ti_j784s4_intr_input(
                                                  s,
                                                  TI_J784S4_INTR_MAIN2MCU_LVL,
                                                  v[i].lvl + k),
                                              what, errp);
            /* R5FSS0-2 CORE0/1: cores 2-7, those that are CPUs (r5f=) */
            for (int c = 2; ok && c < s->r5f_num; c++) {
                snprintf(what, sizeof(what), "vpac%d-out%d-r5-%d", i, k, c);
                ok = ti_j784s4_irq_add_sink(s, d, SYSBUS_DEVICE_GPIO_IRQ, k,
                                            qdev_get_gpio_in(
                                                DEVICE(&s->r5[c].vim),
                                                v[i].vim + k),
                                            what, errp);
            }
        }
        snprintf(what, sizeof(what), "vpac%d-lpsc-rst", i);
        ok = ok && ti_j784s4_irq_add_sink(s, DEVICE(&s->main_psc), "lpsc-rst",
                                          v[i].lpsc,
                                          qemu_allocate_irq(
                                              ti_j784s4_vpac_lpsc_rst, d, 0),
                                          what, errp);
        if (!ok || !ti_j784s4_realize_vpac_utc(s, d, i, v[i].base, v[i].lpsc,
                                               errp)) {
            return false;
        }
        /* the NF's clock stop handshake (TRM 6.7.6.6.5) with the LPSC */
        ti_j784s4_clkstop_wire(s, v[i].lpsc, d);
    }
    return true;
}

/*
 * DSS_EDP0's MHDP8546 DisplayPort TX (TI dtb mhdp: bridge@a000000, "mhdptx"
 * 0x30a00, GIC SPI 614): APB registers and the uCPU firmware stand-in
 * (docs/j784s4/blocks/dss/model.md), and TI's wrapper, SAPB, ASF and DSC
 * registers
 * around it (ti-j784s4-edp).
 */
static bool ti_j784s4_realize_mhdp(TIJ784S4State *s, Error **errp)
{
    DeviceState *d = qdev_new(TYPE_CDNS_MHDP8546);
    DeviceState *e;

    object_property_add_child(OBJECT(s), "mhdp", OBJECT(d));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
        return false;
    }
    memory_region_add_subregion(get_system_memory(), 0x0a000000ULL,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(d), 0));
    sysbus_connect_irq(SYS_BUS_DEVICE(d), 0,
                       qdev_get_gpio_in(DEVICE(&s->gic), 614));

    /*
     * TI's parts around it (ti-j784s4-edp): the INTG_CFG_VP wrapper, the
     * secure APB (SAPB) and the APB's ASF and DSC banks past the DPTX PHY
     * window (0x0a030a40). EDP_INTR_OUT_1-3 are GIC SPI_IN 647-649 (SPI
     * 615-617), EDP_INTR_ASF_OUT_0-3 ESM0 230-233 (appendix 002). The
     * "dpi-secure" inputs (DSS DPI MDATA[10]) and "phy-clk-valid" are not
     * wired: no DSS secure video, no PHY data clock (read 0).
     */
    e = qdev_new(TYPE_TI_J784S4_EDP);
    object_property_add_child(OBJECT(s), "edp", OBJECT(e));
    object_property_set_link(OBJECT(e), "mhdp", OBJECT(d), &error_abort);
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(e), errp)) {
        return false;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(e), 0, 0x04f40000ULL);
    sysbus_mmio_map(SYS_BUS_DEVICE(e), 1, 0x04f48000ULL);
    sysbus_mmio_map(SYS_BUS_DEVICE(e), 2, 0x0a000000ULL +
                    TI_J784S4_EDP_EXT_BASE);
    for (int i = 0; i < 3; i++) {
        sysbus_connect_irq(SYS_BUS_DEVICE(e), TI_J784S4_EDP_IRQ_SIRQ + i,
                           qdev_get_gpio_in(DEVICE(&s->gic), 615 + i));
    }
    for (int i = 0; i < 4; i++) {
        sysbus_connect_irq(SYS_BUS_DEVICE(e), TI_J784S4_EDP_IRQ_ASF0 + i,
                           qdev_get_gpio_in(s->esm[TI_J784S4_ESM_MAIN],
                                            230 + i));
    }
    return true;
}

/*
 * DSS0's DISPC registers (hw/display/ti-k3-dss.c; TI dtb dss@4a00000,
 * GIC SPI 602-605 for common_m and common_s0-s2). Each host's functional
 * line, DISPC_FUNC_IRQ_PROCh (appendix J784S4_Appendix_Public_20250628,
 * interrupt outputs of DSS0): GIC SPI 602 + h; hosts 0 and 1 also
 * MAIN2MCU_LVL_INTRTR0 IN_226/227 and the MAIN R5Fs' INTR_IN_52/53. Each
 * host's internal diagnostic line, DISPC_SAFETY_ERROR_IRQ_PROCh (the
 * video ports' safety regions): GIC SPI 610 + h (INTID 642 + h) and ESM0
 * level event 192 + h; hosts 0 and 1 also MAIN2MCU_LVL_INTRTR0 IN_230/231
 * and the MAIN R5Fs' INTR_IN_54/55. The CLEC copies are not wired (as for
 * the other blocks), nor the secure lines (no security event is
 * modelled).
 */
static bool ti_j784s4_realize_dss(TIJ784S4State *s, Error **errp)
{
    DeviceState *d = qdev_new(TYPE_TI_K3_DSS);
    DeviceState *lvl = DEVICE(&s->intr[TI_J784S4_INTR_MAIN2MCU_LVL]);
    char what[48];

    object_property_add_child(OBJECT(s), "dss0", OBJECT(d));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
        return false;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(d), 0, 0x04a00000ULL);
    for (int h = 0; h < TI_K3_DSS_NUM_HOST; h++) {
        sysbus_connect_irq(SYS_BUS_DEVICE(d), h,
                           qdev_get_gpio_in(DEVICE(&s->gic), 602 + h));
        if (h >= 2) {
            continue;
        }
        snprintf(what, sizeof(what), "dss0-func%d-main2mcu", h);
        if (!ti_j784s4_irq_add_sink(s, d, SYSBUS_DEVICE_GPIO_IRQ, h,
                                    qdev_get_gpio_in(lvl, 226 + h), what,
                                    errp)) {
            return false;
        }
        snprintf(what, sizeof(what), "dss0-func%d", h);
        if (!ti_j784s4_r5_vim_sinks(s, d, SYSBUS_DEVICE_GPIO_IRQ, h, -1,
                                    52 + h, what, errp)) {
            return false;
        }
    }
    for (int h = 0; h < TI_K3_DSS_NUM_HOST; h++) {
        int n = TI_K3_DSS_IRQ_SAFETY + h;

        sysbus_connect_irq(SYS_BUS_DEVICE(d), n,
                           qdev_get_gpio_in(DEVICE(&s->gic), 610 + h));
        snprintf(what, sizeof(what), "dss0-safety%d-esm", h);
        if (!ti_j784s4_irq_add_sink(s, d, SYSBUS_DEVICE_GPIO_IRQ, n,
                                    qdev_get_gpio_in(
                                        s->esm[TI_J784S4_ESM_MAIN], 192 + h),
                                    what, errp)) {
            return false;
        }
        if (h >= 2) {
            continue;
        }
        snprintf(what, sizeof(what), "dss0-safety%d-main2mcu", h);
        if (!ti_j784s4_irq_add_sink(s, d, SYSBUS_DEVICE_GPIO_IRQ, n,
                                    qdev_get_gpio_in(lvl, 230 + h), what,
                                    errp)) {
            return false;
        }
        snprintf(what, sizeof(what), "dss0-safety%d", h);
        if (!ti_j784s4_r5_vim_sinks(s, d, SYSBUS_DEVICE_GPIO_IRQ, n, -1,
                                    54 + h, what, errp)) {
            return false;
        }
    }
    return true;
}

static bool ti_j784s4_realize_vtm(TIJ784S4State *s, Error **errp)
{
    DeviceState *d = qdev_new(TYPE_TI_K3_VTM);

    object_property_add_child(OBJECT(s), "wkup_vtm0", OBJECT(d));
    /* its fuses (j784s4_vtm_fuses; parsed by the CTRL_MMRs' realize) */
    for (int v = 0; v < 3; v++) {
        g_autofree char *sup = g_strdup_printf("vd%d-avs0-sup", v);
        g_autofree char *opp = g_strdup_printf("vd%d-oppvid", v);

        qdev_prop_set_uint32(d, sup,
                             !!(j784s4_vtm_fuse(s, 0x100 + 0x20 * v) & 0x1000));
        qdev_prop_set_uint32(d, opp, j784s4_vtm_fuse(s, 0x104 + 0x20 * v));
    }
    qdev_prop_set_uint32(d, "efuse-clk-div",
                         j784s4_vtm_fuse(s, J784S4_VTM_FUSE_CFG2 | 0x08));
    qdev_prop_set_uint32(d, "efuse-sample-per",
                         j784s4_vtm_fuse(s, J784S4_VTM_FUSE_CFG2 | 0x20));
    for (int j = 0; j < 7; j++) {
        g_autofree char *trim = g_strdup_printf("efuse-trim%d", j);

        qdev_prop_set_uint32(d, trim,
                             j784s4_vtm_fuse(s, (J784S4_VTM_FUSE_CFG2 | 0x304) +
                                             0x20 * j));
    }
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
        return false;
    }
    memory_region_add_subregion(get_system_memory(), J784S4_WKUP_VTM0_CFG1,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(d), 0));
    memory_region_add_subregion(get_system_memory(), J784S4_WKUP_VTM0_CFG2,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(d), 1));
    qdev_init_gpio_in_named(DEVICE(s), ti_j784s4_thermal_alert,
                            "thermal-alert", 1);
    object_property_add_bool(OBJECT(s), "thermal-hold",
                             ti_j784s4_get_thermal_hold, NULL);
    qdev_connect_gpio_out_named(d, "maxt-alert", 0,
                                qdev_get_gpio_in_named(DEVICE(s),
                                                       "thermal-alert", 0));
    s->mcu_resetz_pin = s->reset_reqz_pin = true;
    qdev_init_gpio_in_named(DEVICE(s), ti_j784s4_mcu_resetz, "mcu-resetz", 1);
    qdev_init_gpio_in_named(DEVICE(s), ti_j784s4_reset_reqz, "reset-reqz", 1);
    /* the glitch detectors' comparators (j784s4_gldtc_update()) */
    qdev_init_gpio_in_named(DEVICE(s), j784s4_gldtc_glitch, "gldtc-glitch",
                            2 * TI_J784S4_GLDTC_NUM);
    for (int i = 0; i < TI_J784S4_GLDTC_NUM; i++) {
        ti_k3_ctrlmmr_rw_set_modelled(&s->wkup_ctrlmmr, j784s4_gldtc[i].ctrl);
        ti_k3_ctrlmmr_rw_set_modelled(&s->wkup_ctrlmmr, j784s4_gldtc[i].stat);
    }
    /*
     * The wake latches (ti_j784s4_wkup_pm_write()), PMCTRL_SYS and
     * MAIN_PWR_CTRL / MCU_PWR_CTRL (j784s4_pmic_power_en1(),
     * ti_j784s4_lpm_pmic_wake_update()) do their registers' whole
     * function: no "register stored, its function not modelled" line.
     */
    {
        static const hwaddr done[] = {
            J784S4_WKUP_HYPERNET_WAKE_CTRL, J784S4_WKUP_HYPERNET_WAKE_STAT0,
            J784S4_WKUP_HYPERNET_WAKE_STAT1, J784S4_WKUP_MCU_GEN_WAKE_CTRL,
            J784S4_WKUP_MCU_GEN_WAKE_STAT0, J784S4_WKUP_MCU_GEN_WAKE_STAT1,
            J784S4_WKUP_PMCTRL_SYS, J784S4_WKUP_MAIN_PWR_CTRL,
            J784S4_WKUP_MCU_PWR_CTRL,
        };

        for (int i = 0; i < ARRAY_SIZE(done); i++) {
            ti_k3_ctrlmmr_rw_set_modelled(&s->wkup_ctrlmmr, done[i]);
        }
    }
    return true;
}

/*
 * Safety blocks as done/pass stubs (ti-k3-safety; see its header).
 * Addresses: TI register spreadsheet J784S4_Registers_Public_20250808
 * (sheet 216 PBIST instance columns, 77 DCC, 182 NAVSS0_MCRC_0, 231/232
 * R5FSS CORE0/1 ECC aggregators, 161 MCU_MSRAM_1MB0) and TI U-Boot
 * 11.02.18 k3_bist_static_data.h / k3_j784s4_bist_static_data.h (MCU
 * LBIST, WKUP POST_STAT). MAIN LBIST instances: sheet 76 CTRL_MMR0
 * *_LBIST_CTRL offsets, expected MISR from TI TRM SPRUJ52E
 * 5.5.21.1.1.3-22. A72, C7x and MSMC PBISTs: TRM Table 5-86.
 */
/* the first compute cluster PBIST (MSMC_PBIST0); the 13 lie above it */
#define J784S4_CC_PBIST_BASE    0x4d10000000ull

static const struct {
    const char *name;
    hwaddr addr;
} j784s4_pbist[] = {
    { "pbist0", 0x00d00000 }, { "pbist1", 0x00d20000 },
    { "pbist2", 0x03380000 }, { "pbist3", 0x03370000 },
    { "pbist4", 0x00d30000 }, { "pbist5", 0x03340000 },
    { "pbist7", 0x03300000 }, { "pbist8", 0x03310000 },
    { "pbist10", 0x03390000 }, { "pbist11", 0x03350000 },
    { "pbist13", 0x03360000 }, { "pbist14", 0x033c0000 },
    { "pbist15", 0x033d0000 }, { "pbist_gpu", 0x033a0000 },
    { "mcu_pbist0", 0x40e00000 }, { "mcu_pbist1", 0x40e20000 },
    { "mcu_pbist2", 0x40e10000 },
    /* compute cluster, above 4 GiB (TRM Table 5-86) */
    { "msmc_pbist0", 0x4d10000000ull },
    { "a72_0_pbist0", 0x4d10010000ull }, { "a72_0_pbist1", 0x4d10010400ull },
    { "a72_1_pbist0", 0x4d10020000ull }, { "a72_1_pbist1", 0x4d10020400ull },
    { "c7x_0_pbist", 0x4d10050000ull }, { "c7x_1_pbist", 0x4d10060000ull },
    { "c7x_2_pbist", 0x4d10070000ull }, { "c7x_3_pbist", 0x4d10080000ull },
    { "c7x_0_msmc_pbist", 0x4d10090000ull },
    { "c7x_1_msmc_pbist", 0x4d100a0000ull },
    { "c7x_2_msmc_pbist", 0x4d100b0000ull },
    { "c7x_3_msmc_pbist", 0x4d100c0000ull },
};


/*
 * ev: the ESM event of the aggregator's corrected output, the uncorrected
 * one is ev + 1 (TI appendix 002-interrupts-outputs, *_ECC_AGGR rows):
 * MCU_R5FSS0_CORE0/1 and MCU_MSRAM_1MB0 ECC_CORRECTED/UNCORRECTED_LEVEL_OUT_0
 * to MCU_ESM0 level events 32/33, 34/35 and 64/65; R5FSS0-2 CORE0/1
 * ECC_CORRECTED/UNCORRECTED_PULSE_OUT_0 to ESM0 pulse events 640/641,
 * 642/643 (R5FSS0), 650-653 (R5FSS1), 672-675 (R5FSS2).
 */
static const struct {
    const char *name;
    hwaddr addr;
    uint32_t num_rams;
    int core;   /* the R5 core (j784s4_r5_info index) it covers, or -1 */
    int ev;
} j784s4_ecc_aggr[] = {
    { "mcu_r5fss0_core0_ecc_aggr", 0x40080000, 0x24, 0, 32 },
    { "mcu_r5fss0_core1_ecc_aggr", 0x400c0000, 0x23, 1, 34 },
    /*
     * R5FSS0-2 CORE0/CORE1 (sheets 232/233, the same columns as MCU's;
     * NUM_RAMS 24h/23h; RAM ID 27 is the VIM RAM, TRM Table 6-24)
     */
    { "r5fss0_core0_ecc_aggr", 0x02a68000, 0x24, 2, 640 },
    { "r5fss1_core0_ecc_aggr", 0x02a69000, 0x24, 4, 650 },
    { "r5fss2_core0_ecc_aggr", 0x02a6b000, 0x24, 6, 672 },
    { "r5fss0_core1_ecc_aggr", 0x05b10000, 0x23, 3, 642 },
    { "r5fss1_core1_ecc_aggr", 0x05b30000, 0x23, 5, 652 },
    { "r5fss2_core1_ecc_aggr", 0x05b50000, 0x23, 7, 674 },
    { "mcu_msram_1mb0_ecc_aggr", 0x4070b000, 3, -1, 64 },
};

/*
 * The ECC aggregators in TI's register workbook's peripheral sheets (area
 * 16, second pass): PCIE0-3, MMCSD0/1 (RXMEM, TXMEM), UFS0, USB0, VPAC0/1,
 * DSS_DSI0/1, DSS_EDP0, CSI_TX_IF0/1, MCU_I3C0/1, MCU_FSS0 (HyperBus,
 * OSPI0/1), MSRAM_512K0-2, PSRAMECC0, PSRAM2KECC0, the A72SS0/1 and the
 * compute cluster's CFG_WRAP_0 (GIC500SS ECC). Generated (see the .inc's
 * head): address, REV, NUM_RAMS, ESM events; endpoints by the same name in
 * hw/misc/ti-k3-ecc-endpoints.c.inc. The MCANs' aggregators are part of
 * ti-mcanss; the SoC only names their endpoint table.
 * HW-VERIFY(safety): MMCSDn's RXMEM aggregator at the TXMEM one - 0x1000 (0x02A24000 / 0x02A26000), TXMEM at the sheet's address; TI: workbook sheets 160/161 give one ecc_aggr per MMCSD (0x02A25000 / 0x02A27000), TI SDL sdlr_soc_baseaddress.h and appendix sheet 9 two (RXMEM, TXMEM); check: read 0x02A24000 and 0x02A25000 (ECC_AGGR_REV): both 66A0EA00h means two aggregators
 * HW-VERIFY(safety): DSS_EDP0's aggregators raise ESM0 234 (CORE), 235 (PHY), 236 (DSC) as uncorrected and have no corrected line; TI: appendix 002 lists only DSS_EDP0_INTR_ASF_OUT_0-6 to ESM0 230-236 without naming the aggregator, TI SDL sdl_ecc_soc.h SDL_ECC_aggrTable gives ASF_4/5/6; check: inject a DED (ECC_CTRL FORCE_DED) through 0x02AC0000 RAM 0 and read ESM0 RAW of event 234
 * HW-VERIFY(safety): COMPUTE_CLUSTER0_CFG_WRAP_0's aggregator (0x4D200C0000) has 6 RAMs, the GIC500SS ECC endpoints of appendix sheet 9; TI: workbook sheet 57 STAT NUM_RAMS 6 but its SEC/DED status fields list 131 (the MSMC aggregator's), TI SDL calls it VBUSP_GICSS_ECC_AGGR; check: read 0x4D200C000C (STAT): 6, and write all ones to SEC_STATUS_REG0 (0x4D200C0040, R/W1TS) and read back: 3Fh
 */
typedef struct J784S4PeriphEcc {
    TIK3EccAggrInfo info;   /* name, address, REV, NUM_RAMS (status bits) */
    int esm;                /* TI_J784S4_ESM_*, -1: not wired */
    int ev[2];              /* corrected, uncorrected level event, -1 none */
} J784S4PeriphEcc;
#include "ti-j784s4-periph-ecc.c.inc"
/*
 * COMPUTE_CLUSTER0_CFG_WRAP_0 (sheet 57): the AW4-7 MSMC1 ECC aggregators
 * (j784s4_cc_msmc1_ecc[], made with j784s4_periph_ecc[]'s and wired to the
 * CLEC in ti_j784s4_clec_links())
 */
#include "ti-j784s4-cc-cfgwrap.c.inc"

/*
 * The compute cluster's ECC aggregators that have no sheet in TI's register
 * workbook (TRM Table 2-1, 1 KB each, COMPUTE_CLUSTER0 VBUSP): the MSMC's
 * DDR-side ones MSMC_DDR_0-3_ECC_AGGR (MSMC_ECC2-5, 0x4D20000800 +
 * 400h n) and the MSMC2 wrap's MSMC2_ECC_AGGR0/1 (0x4D20002000/2400).
 * NUM_RAMS is the aggregator's RAM count in appendix sheet 9
 * (ti_k3_ecc_ep_tables[] by the same name: MSMC_WRAP_ECC_AGGR2-5 3 each,
 * MSMC2_WRAP_ECC_AGGR0 14, AGGR1 7), one SEC/DED status bit per RAM (TRM
 * 12.10.6.2.5). Their level outputs reach ESM0 through the CLEC (TRM
 * Table 6-2 / 9-2, ti_j784s4_clec_links()).
 * HW-VERIFY(safety): ECC_REV of the MSMC_DDR_0-3 and MSMC2 aggregators reads 66A03A01h, the MSMC_ECC_AGGR0/1 value; TI: the register workbook has no sheet for them, the TRM gives no per-instance REV; check: on an EVM read 0x4D20000800, 0x4D20000C00, 0x4D20001000, 0x4D20001400, 0x4D20002000, 0x4D20002400
 * HW-VERIFY(safety): ECC_AGGR_STAT NUM_RAMS reads the appendix sheet 9 RAM count (MSMC_DDR_0-3 3 each, MSMC2_ECC_AGGR0 14, MSMC2_ECC_AGGR1 7); TI: appendix sheet 9 lists the RAM IDs, no workbook sheet gives the STAT reset; check: read STAT (+0Ch) of each, bits 10:0
 * HW-VERIFY(safety): Table 6-2's msmc_eccaggr2 is the aggregator at 0x4D20000800 (MSMC_DDR_0_ECC_AGGR, appendix MSMC_WRAP_ECC_AGGR2) and msmc_ddr1-3 those at 0x4D20000C00/1000/1400 (MSMC_DDR_1-3, appendix ECC_AGGR3-5); TI: Table 2-1 names the windows MSMC_DDR_0-3_ECC_AGGR (MSMC_ECC2-5), Table 6-2 names the lines msmc_eccaggr2 and msmc_ddr1-3, no document ties the two; check: on an EVM set DED_ENABLE_SET_REG0 (+180h) bit 0 and DED_STATUS_REG0 (+140h) bit 0 of 0x4D20000C00 and read ESM0 RAW (0x00700440) bit 17 (input 81, CLEC out 47)
 */
static const J784S4PeriphEcc j784s4_cc_ecc_aggr[] = {
    { { "compute_cluster0_msmc_ecc_aggr2", 0x4d20000800ULL, 0x66a03a01, 3, 1,
        { 0x00000007 }, { 0x00000007 } }, -1, { -1, -1 } },
    { { "compute_cluster0_msmc_ecc_aggr3", 0x4d20000c00ULL, 0x66a03a01, 3, 1,
        { 0x00000007 }, { 0x00000007 } }, -1, { -1, -1 } },
    { { "compute_cluster0_msmc_ecc_aggr4", 0x4d20001000ULL, 0x66a03a01, 3, 1,
        { 0x00000007 }, { 0x00000007 } }, -1, { -1, -1 } },
    { { "compute_cluster0_msmc_ecc_aggr5", 0x4d20001400ULL, 0x66a03a01, 3, 1,
        { 0x00000007 }, { 0x00000007 } }, -1, { -1, -1 } },
    { { "compute_cluster0_msmc2_ecc_aggr0", 0x4d20002000ULL, 0x66a03a01, 14, 1,
        { 0x00003fff }, { 0x00003fff } }, -1, { -1, -1 } },
    { { "compute_cluster0_msmc2_ecc_aggr1", 0x4d20002400ULL, 0x66a03a01, 7, 1,
        { 0x0000007f }, { 0x0000007f } }, -1, { -1, -1 } },
};

/* j784s4_periph_ecc[], then j784s4_cc_msmc1_ecc[], then j784s4_cc_ecc_aggr[] */
static const J784S4PeriphEcc *j784s4_periph_ecc_nth(unsigned i)
{
    if (i < ARRAY_SIZE(j784s4_periph_ecc)) {
        return &j784s4_periph_ecc[i];
    }
    i -= ARRAY_SIZE(j784s4_periph_ecc);
    if (i < ARRAY_SIZE(j784s4_cc_msmc1_ecc)) {
        return &j784s4_cc_msmc1_ecc[i];
    }
    i -= ARRAY_SIZE(j784s4_cc_msmc1_ecc);
    return i < ARRAY_SIZE(j784s4_cc_ecc_aggr) ? &j784s4_cc_ecc_aggr[i] : NULL;
}

/*
 * The CPSW RAMs' ECC aggregators (workbook sheet 69 CPSW_ECC at 0x2a22000
 * and 0x40709000, sheet 70 ..._VBUSP_ECC at 0x2a21000: REV 0x66a02a01 /
 * 0x66a03a01, NUM_RAMS 0x14), endpoints by the same name in
 * hw/misc/ti-k3-ecc-endpoints.c.inc. Their ECC_SEC_PEND / ECC_DED_PEND
 * levels (ti-k3-safety outputs 0 / 1) to the ESM events of TI's appendix
 * J784S4_Appendix_Public_20250628 002-interrupts-outputs.csv (rows
 * MCU_CPSW0, CPSW1, CPSW_9XUSS_J7AM0): MCU_CPSW0 -> MCU_ESM0 14 / 15,
 * CPSW1 -> ESM0 38 / 39, CPSW_9XUSS_J7AM0 (CPSW9G) -> ESM0 306 / 307.
 * The CPSW RAMs are not memory in the model: an injection reports at once
 * (see ti_j784s4_periph_ecc()).
 * HW-VERIFY(safety): a FORCE_SEC / FORCE_DED injection into a CPSW ECC wrapper (ALE table, packet buffers, ...) raises the aggregator's SEC/DED status and its ESM event at once, with no CPSW traffic; TI: TRM 12.10.6.2.7.4.3 says the error is seen on the next access of the row, silent on who makes that access for the CPSW RAMs; check: on an EVM with the CPSW9G idle, SEC_ENABLE_SET_REG0 (0x02A21080) = 1h, ECC_VECTOR (0x02A21008) = 0, ECC_CTRL (0x02A21014) = 18Fh, then read SEC_STATUS_REG0 (0x02A21040) and ESM0 RAW (0x00700520, bit 18 = event 306): both set at once means the model is right
 */
static const struct {
    const char *name;
    hwaddr addr;
    uint32_t rev;
    int esm;        /* TI_J784S4_ESM_* */
    int ev[2];      /* SEC (corrected), DED (uncorrected) level event */
} j784s4_cpsw_ecc_aggr[] = {
    { "mcu_cpsw0_ecc_aggr", 0x40709000, 0x66a02a01,
      TI_J784S4_ESM_MCU, { 14, 15 } },
    { "main_cpsw1_ecc_aggr", 0x02a22000, 0x66a02a01,
      TI_J784S4_ESM_MAIN, { 38, 39 } },
    { "main_cpsw0_ecc_aggr", 0x02a21000, 0x66a03a01,
      TI_J784S4_ESM_MAIN, { 306, 307 } },
};

/*
 * An error injected through an R5 core's ECC aggregator (TRM SPRUJ52E
 * 6.3.2.8, Table 6-24 RAM IDs; 12.10.6.2.7.4.3). RAM 27, the VIM RAM:
 * to the core's VIM (ti_k3_vim_ecc_inject()). RAMs 0-26, the caches and
 * TCMs: the core's event bus ECC event to its cluster's EVNT_BUS (TRM
 * 6.3.2.12 Tables 6-25/6-26), if the core exports events (PMCR.X, 6.3
 * l.1462-1465) and, for a TCM, its ACTLR ECC check enable is set (6.3
 * l.416-418: ATCMPCEN/B0TCMPCEN/B1TCMPCEN). Readings (TI does not say):
 * the event is counted once, at the injection (QEMU has no caches and no
 * TCM ECC words, so the RAM's "next read" is taken to be at once); a TCM
 * error is seen by the load/store unit (SB EB7, MB EB1), not the prefetch
 * unit; an instruction cache double-bit error is corrected by a refetch,
 * so it counts as single-bit (Table 6-26 has no instruction cache row).
 */
typedef struct J784S4R5EccCtx {
    TIJ784S4State *s;
    int core;
    DeviceState *evntbus;
    TIK3SafetyState *aggr;
} J784S4R5EccCtx;

#define J784S4_R5_RAM_VIM       27
#define J784S4_R5_RAM_ATCM0     21
#define J784S4_PMCR_X           (1u << 4)   /* PMCR.X: export events */
#define J784S4_ACTLR_ATCMPCEN   25          /* +1 B0TCM, +2 B1TCM */

static void j784s4_r5_ecc_inject(void *opaque, unsigned ram, uint32_t ctrl,
                                 uint32_t row)
{
    J784S4R5EccCtx *x = opaque;
    TIJ784S4State *s = x->s;
    bool ded = ctrl & BIT(4), sec = ctrl & BIT(3);
    /* EVNT_BUS "event" lines: CPU0 SB 0-8, MB 9-15; CPU1 SB 16-24, MB 25-31 */
    int sb = (x->core & 1) ? 16 : 0, mb = sb + 9;
    int ev[2], n = 0;
    CPUARMState *env;

    if (x->core >= s->r5f_num) {
        return;     /* the core isn't there: nothing reads its RAMs */
    }
    if (ram == J784S4_R5_RAM_VIM) {
        ti_k3_vim_ecc_inject(&s->r5[x->core].vim, ctrl, row);
        return;
    }
    if (!(sec || ded) || ram > 26) {
        return;
    }
    env = &s->r5[x->core].cpu.env;
    if (ram >= J784S4_R5_RAM_ATCM0 &&
        !(env->cp15.actlr_el1 &
          BIT(J784S4_ACTLR_ATCMPCEN + (ram - J784S4_R5_RAM_ATCM0) / 2))) {
        return;
    }
    if (!(env->cp15.c9_pmcr & J784S4_PMCR_X)) {
        return;
    }
    /* HW-VERIFY(r5f): an R5F instruction cache RAM error injected as double-bit (ECC aggregator RAM IDs 0-7 with FORCE_DED) is counted as a single-bit event (SB EVNT_BUS0 for ITAG, EVNT_BUS1 for IDATA), never as a multi-bit one; TI: TRM 6.3.2.12 Table 6-26 (multi-bit events) has no instruction cache row and Table 6-25 lists the instruction cache events as single-bit; what a double-bit instruction cache error raises is not stated (a reading: corrected by a refetch); check: on the MCU R5 with the instruction cache on and PMCR.X = 1: through the core's ECC aggregator at 0x40080000 select an IDATA RAM (ECC_VECTOR 0x40080008 = RAM ID 4), set FORCE_DED (bit 4) in the wrapper's ECC_CTRL 0x40080014 and run code from the cache; then read CPU0_SB_ERR_CNT_STATUS 0x4072F004 and CPU0_MB_ERR_CNT_STATUS 0x4072F00C: a count in SB EVNT_BUS1 (bits 3:2) and none in MB means the model is right */
    if (ram < 8) {                      /* ITAG 0-3, IDATA 4-7 */
        ev[n++] = sb + (ram < 4 ? 0 : 1);
    } else if (ram < J784S4_R5_RAM_ATCM0) { /* DTAG 8-11, DDIRTY 12, DDATA */
        bool data = ram >= 13;

        ev[n++] = ded ? mb + (data ? 2 : 3) : sb + (data ? 3 : 2);
    } else {                            /* ATCM, B0TCM, B1TCM banks */
        int t = (ram - J784S4_R5_RAM_ATCM0) / 2;

        ev[n++] = (ded ? mb : sb) + 4 + t;
        /* HW-VERIFY(r5f): an injected R5F TCM ECC error is seen by the load/store unit: besides the TCM's own event (EVNT_BUS4-6) it counts SB EVNT_BUS7, resp. MB EVNT_BUS1, never the prefetch unit's event, and it is counted once at the injection (not at the RAM's next read); TI: TRM 6.3.2.12 Tables 6-25 and 6-26 list separate events for errors reported from the prefetch unit and from the load/store unit besides the per-TCM ones; which one an injected error raises and when it is counted is not stated (readings: QEMU has no TCM ECC words, the next read is taken to be at once); check: on the MCU R5 with ACTLR.ATCMPCEN = 1 and PMCR.X = 1: inject through the core's ECC aggregator at 0x40080000 (ECC_VECTOR 0x40080008 = RAM ID 21, FORCE_SEC bit 3 in ECC_CTRL 0x40080014), read CPU0_SB_ERR_CNT_STATUS 0x4072F004 before any access to the ATCM (0 expected on hardware: counted only at the read), then load a word from the ATCM and read it again, then repeat with an instruction fetch from the ATCM: which EVNT_BUS fields count (EB4 bits 9:8, EB7 bits 15:14) tells data from prefetch */
        ev[n++] = ded ? mb + 1 : sb + 7;
    }
    for (int k = 0; k < n; k++) {
        qemu_irq_pulse(qdev_get_gpio_in_named(x->evntbus, "event", ev[k]));
    }
}

/*
 * A vector load of the core's VIM met the error forced in the VIM RAM
 * (RAM ID 27): TRM 6.3.2.6.6, "Control and reporting are done by the
 * R5FSS ECC aggregator", and a double-bit error generates a DED interrupt
 * that "something external (for example, the ESM)" responds to. The
 * aggregator logs it as a full ECC wrapper does (ECC_ERR_STAT1 SEC/DED
 * count, ECC_ERR_STAT2 the row, its SEC/DED status and level or pulse to
 * the ESM) and ERROR_ONCE uses the wrapper's force up.
 * HW-VERIFY(r5f): a VIM vector load that meets a forced VIM RAM error (aggregator RAM ID 27) is logged by the core's ECC aggregator as a wrapper read of row = the interrupt number: FORCE_DED counts ECC_DED in ECC_ERR_STAT1, sets DED_STATUS_REG0 bit 27 and, enabled, the uncorrected output to the ESM (MCU core 0: MCU_ESM0 event 33); FORCE_SEC the same on the corrected side (event 32); nothing is logged at the injection itself; TI: TRM 6.3.2.6.6 says only that control and reporting are done by the R5FSS ECC aggregator and that a double-bit error makes a DED interrupt the ESM can respond to, silent on when it is logged, on the row reported and on the single-bit case; check: on the MCU R5 core 0, aggregator 0x40080000: DED_ENABLE_SET_REG0 (0x180) = 08000000h, ECC_VECTOR (0x08) = 27, ECC_ERR_CTRL1 (0x18) = 10, read DED_STATUS_REG0 (0x140) after ECC_CTRL (0x14) = 17h (0 expected), raise VIM interrupt 10 and read IRQVEC 0x40F80018, then read 0x140 (bit 27 expected), ECC_VECTOR = 27 and the wrapper's ECC_ERR_STAT1 (0x20, ECC_DED bits 3:2 = 1 expected) and ECC_ERR_STAT2 (0x24, 10 expected), and MCU_ESM0 RAW (0x40800420 bit 1, event 33)
 */
static void j784s4_r5_vim_ecc_report(void *opaque, uint32_t row)
{
    J784S4R5EccCtx *x = opaque;

    ti_k3_ecc_aggr_wrap_error(x->aggr, J784S4_R5_RAM_VIM, row, -1, true);
}

/*
 * Interrupt and ESM event outputs of the PBIST, DCC, MCRC and ECC
 * aggregator instances, as TI's appendix gives them (generated table;
 * destinations the model has no input for are listed in its comment).
 */
enum {
    J784S4_SAFETY_DST_GIC,          /* index 0, input: SPI (INTID - 32) */
    J784S4_SAFETY_DST_R5,           /* index: R5 core, input: VIM line */
    J784S4_SAFETY_DST_ESM,          /* index: TI_J784S4_ESM_*, input: event */
    J784S4_SAFETY_DST_INTR,         /* index: TI_J784S4_INTR_*, input */
    J784S4_SAFETY_DST_INTA,         /* index: 0 MAIN, 1 MCU UDMASS INTA, */
                                    /* input: LEVI_PEND_IN */
};

static const struct {
    const char *name;
    int out;
    int kind;
    int index;
    unsigned input;
} j784s4_safety_irq[] = {
#include "ti-j784s4-safety-irqs.c.inc"
};

static qemu_irq j784s4_safety_dst(TIJ784S4State *s, int i)
{
    switch (j784s4_safety_irq[i].kind) {
    case J784S4_SAFETY_DST_GIC:
        return qdev_get_gpio_in(DEVICE(&s->gic), j784s4_safety_irq[i].input);
    case J784S4_SAFETY_DST_R5:
        if (j784s4_safety_irq[i].index >= s->r5f_num) {
            return NULL;    /* that R5 core is not a CPU (r5f=) */
        }
        return qdev_get_gpio_in(DEVICE(&s->r5[j784s4_safety_irq[i].index].vim),
                                j784s4_safety_irq[i].input);
    case J784S4_SAFETY_DST_ESM:
        return qdev_get_gpio_in(s->esm[j784s4_safety_irq[i].index],
                                j784s4_safety_irq[i].input);
    case J784S4_SAFETY_DST_INTA:
        /*
         * The MCRC's DMA events, second destination (appendix 002): the
         * NAVSS's own UDMASS INTA local event input, a rising edge = one
         * global event through LEVI_MAP (TRM 10.2.7.2.2.7).
         */
        return qdev_get_gpio_in_named(j784s4_safety_irq[i].index ?
                                      s->etl_inta[1] : s->inta, "levi",
                                      j784s4_safety_irq[i].input);
    default:
        return ti_j784s4_intr_input(s, j784s4_safety_irq[i].index,
                                    j784s4_safety_irq[i].input);
    }
}

static bool ti_j784s4_safety_irqs(TIJ784S4State *s, Error **errp)
{
    int i = 0, n = ARRAY_SIZE(j784s4_safety_irq);

    while (i < n) {
        int j = i, lines = 0, k = 0;
        Object *src = object_resolve_path_component(OBJECT(s),
                                                    j784s4_safety_irq[i].name);
        g_autofree char *nm = NULL;
        DeviceState *split;

        assert(src);
        while (j < n && j784s4_safety_irq[j].out == j784s4_safety_irq[i].out &&
               !strcmp(j784s4_safety_irq[j].name, j784s4_safety_irq[i].name)) {
            lines += j784s4_safety_dst(s, j) != NULL;
            j++;
        }
        if (lines) {
            nm = g_strdup_printf("%s-irq%d-split", j784s4_safety_irq[i].name,
                                 j784s4_safety_irq[i].out);
            split = qdev_new(TYPE_SPLIT_IRQ);
            object_property_add_child(OBJECT(s), nm, OBJECT(split));
            qdev_prop_set_uint16(split, "num-lines", lines);
            if (!qdev_realize_and_unref(split, NULL, errp)) {
                return false;
            }
            sysbus_connect_irq(SYS_BUS_DEVICE(src), j784s4_safety_irq[i].out,
                               qdev_get_gpio_in(split, 0));
            for (; i < j; i++) {
                qemu_irq d = j784s4_safety_dst(s, i);

                if (d) {
                    qdev_connect_gpio_out(split, k++, d);
                }
            }
        }
        i = j;
    }
    return true;
}

/*
 * WKUP_VTM0's three interrupt outputs and the ECC aggregators of
 * the VTM (sheet 249 region ecc_aggr, 0x42810000, REV 66A02A01h, NUM_RAMS
 * 4) and of MCU_ADC0/1 (sheet 3 region adcss_ecc_aggr, 0x40707000 /
 * 0x40708000, REV 66A0EA00h, NUM_RAMS 2), which the safety tables leave
 * out (their sheets are not ECC sheets). Destinations: appendix
 * 001-interrupts-inputs.csv / 002-interrupts-outputs.csv.
 */
static const struct {
    int out, kind, index;
    unsigned input;
} j784s4_vtm_irq[] = {
    /* 0 GT_TH1, 1 GT_TH2, 2 LT_TH0 */
    { 0, J784S4_SAFETY_DST_GIC, 0, 936 - 32 },
    { 1, J784S4_SAFETY_DST_GIC, 0, 938 - 32 },
    { 2, J784S4_SAFETY_DST_GIC, 0, 937 - 32 },
    { 0, J784S4_SAFETY_DST_ESM, TI_J784S4_ESM_WKUP, 8 },
    { 1, J784S4_SAFETY_DST_ESM, TI_J784S4_ESM_WKUP, 10 },
    { 2, J784S4_SAFETY_DST_ESM, TI_J784S4_ESM_WKUP, 9 },
};

/*
 * MCU_ADCn's ECC aggregator: RAM 0 / 1 are the FIFO0 / FIFO1 RAMs, read
 * all the time at the FIFO's read pointer (TRM 12.1.1.3.4.1; see the
 * HW-VERIFY(adc) at ecc_wrap_row_read() in hw/misc/ti-k3-safety.c).
 */
static bool j784s4_adc_ecc_row(void *opaque, unsigned ram, uint32_t *row)
{
    if (ram >= 2) {
        return false;
    }
    *row = ti_k3_adc_fifo_row(TI_K3_ADC(opaque), ram);
    return true;
}

static void j784s4_adc_row_moved(void *opaque, unsigned fifo)
{
    ti_k3_ecc_aggr_row_changed(TI_K3_SAFETY(opaque), fifo);
}

static bool ti_j784s4_vtm_ecc(TIJ784S4State *s, Error **errp)
{
    static const struct {
        const char *name;
        hwaddr addr;
        uint32_t rev, rams;
        int esm;
        unsigned ev;
    } ecc[] = {
        { "wkup_vtm0_ecc_aggr", 0x42810000, 0x66a02a01, 4,
          TI_J784S4_ESM_WKUP, 11 },
        { "mcu_adc0_ecc_aggr", 0x40707000, 0x66a0ea00, 2,
          TI_J784S4_ESM_MCU, 10 },
        { "mcu_adc1_ecc_aggr", 0x40708000, 0x66a0ea00, 2,
          TI_J784S4_ESM_MCU, 12 },
    };
    Object *vtm = object_resolve_path_component(OBJECT(s), "wkup_vtm0");

    for (int g = 0; g < 3; g++) {
        int lines = 0, k = 0;
        DeviceState *split = qdev_new(TYPE_SPLIT_IRQ);
        g_autofree char *nm = g_strdup_printf("wkup_vtm0-irq%d-split", g);

        lines = 2 + MIN(s->r5f_num, TI_J784S4_R5F_NUM);
        object_property_add_child(OBJECT(s), nm, OBJECT(split));
        qdev_prop_set_uint16(split, "num-lines", lines);
        if (!qdev_realize_and_unref(split, NULL, errp)) {
            return false;
        }
        sysbus_connect_irq(SYS_BUS_DEVICE(vtm), g, qdev_get_gpio_in(split, 0));
        for (int i = 0; i < ARRAY_SIZE(j784s4_vtm_irq); i++) {
            const typeof(j784s4_vtm_irq[0]) *e = &j784s4_vtm_irq[i];

            if (e->out != g) {
                continue;
            }
            qdev_connect_gpio_out(split, k++, e->kind == J784S4_SAFETY_DST_GIC ?
                                  qdev_get_gpio_in(DEVICE(&s->gic), e->input) :
                                  qdev_get_gpio_in(s->esm[e->index],
                                                   e->input));
        }
        /* R5 VIMs: MCU cores 156 GT_TH1 / 158 GT_TH2 / 157 LT_TH0, MAIN 366+g */
        for (int c = 0; c < MIN(s->r5f_num, TI_J784S4_R5F_NUM); c++) {
            unsigned line = c < 2 ? (unsigned[]){ 156, 158, 157 }[g] : 366 + g;

            qdev_connect_gpio_out(split, k++,
                                  qdev_get_gpio_in(DEVICE(&s->r5[c].vim),
                                                   line));
        }
    }
    for (int i = 0; i < ARRAY_SIZE(ecc); i++) {
        DeviceState *d = qdev_new(TYPE_TI_K3_ECC_AGGR);

        object_property_add_child(OBJECT(s), ecc[i].name, OBJECT(d));
        qdev_prop_set_uint32(d, "rev", ecc[i].rev);
        qdev_prop_set_uint32(d, "num-rams", ecc[i].rams);
        qdev_prop_set_string(d, "ecc-endpoints", ecc[i].name);
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
            return false;
        }
        memory_region_add_subregion(get_system_memory(), ecc[i].addr,
                                    sysbus_mmio_get_region(SYS_BUS_DEVICE(d),
                                                           0));
        for (int o = 0; o < 2; o++) {   /* 0 corrected, 1 uncorrected */
            sysbus_connect_irq(SYS_BUS_DEVICE(d), o,
                               qdev_get_gpio_in(s->esm[ecc[i].esm],
                                                ecc[i].ev + o));
        }
        if (i > 0 && s->adc[i - 1]) {   /* mcu_adc0/1_ecc_aggr */
            ti_k3_ecc_aggr_set_row_fn(TI_K3_SAFETY(d), j784s4_adc_ecc_row,
                                      s->adc[i - 1]);
            ti_k3_adc_set_row_fn(TI_K3_ADC(s->adc[i - 1]),
                                 j784s4_adc_row_moved, d);
        }
    }
    return true;
}

/*
 * The DCCs' clock inputs (TRM Table 5-35, ti-j784s4-dcc-clk.c.inc): the
 * rate now of the source a DCC_CLKSRC0/1 value selects, from the PLL and
 * PLL controller registers (the DMSC model's clock engine), the board's
 * HFOSC0 and the fixed oscillators. A clock that comes from a pin or from
 * a peripheral the model does not clock (DCC_SRC_EXT) is not present
 * (HFOSC1: its rate when on, ti_dmsc_hfosc1_rate()): 0 Hz, which the
 * DCC reports as an error (TRM 12.10.1.2.1).
 */
enum {
    DCC_SRC_NONE, DCC_SRC_FIXED, DCC_SRC_HFOSC0, DCC_SRC_HFOSC1,
    DCC_SRC_MAIN_PLL, DCC_SRC_MCU_PLL, DCC_SRC_MAIN_SYS, DCC_SRC_MCU_SYS,
    DCC_SRC_EXT, DCC_SRC_MUX,
};

typedef struct J784S4DccSrc {
    uint8_t kind, pll, hsdiv, div;
    uint32_t hz;
    const char *name;
} J784S4DccSrc;

typedef struct J784S4DccClk {
    J784S4DccSrc in0[3], in1[10];
} J784S4DccClk;

#include "ti-j784s4-dcc-clk.c.inc"

typedef struct J784S4DccCtx {
    TIJ784S4State *s;
    int inst;       /* 0-9 DCC0-9, 10-12 MCU_DCC0-2 */
} J784S4DccCtx;

/*
 * The rate of DCC source @c; with @dev, *@dev the cycles it gives over
 * [@ta, @tb] beyond that rate's (a spread PLL's triangle, ti-k3-pll.c).
 */
static uint64_t j784s4_dcc_src(TIJ784S4State *s, const J784S4DccSrc *c,
                               int64_t ta, int64_t tb, double *dev)
{
    TIDmscClkNode n = { 0 };
    uint64_t hz = 0;
    double d = 0;

    switch (c->kind) {
    case DCC_SRC_FIXED:
        hz = c->hz;
        break;
    case DCC_SRC_HFOSC0:
        hz = ti_dmsc_hfosc0_rate(&s->dmsc);
        break;
    case DCC_SRC_HFOSC1:
        hz = ti_dmsc_hfosc1_rate(&s->dmsc);
        break;
    case DCC_SRC_MAIN_PLL:
    case DCC_SRC_MCU_PLL:
        n.pll_dom = c->kind == DCC_SRC_MAIN_PLL ? TI_DMSC_REG_MAIN_PLL
                                                : TI_DMSC_REG_MCU_PLL;
        n.pll = c->pll;
        n.hsdiv = c->hsdiv;
        hz = ti_dmsc_clk_node_rate(&s->dmsc, &n);
        /* the mean rate under spread spectrum (ti-k3-pll.c), its triangle */
        if (dev) {
            d = ti_k3_pll_ss_dev_cycles(c->kind == DCC_SRC_MAIN_PLL ?
                                        &s->main_pll : &s->mcu_pll,
                                        c->pll, hz, ta, tb);
        }
        hz = ti_k3_pll_ss_hz(c->kind == DCC_SRC_MAIN_PLL ? &s->main_pll
                                                          : &s->mcu_pll,
                             c->pll, hz);
        break;
    case DCC_SRC_MAIN_SYS:
    case DCC_SRC_MCU_SYS:
        /* SYSCLK0: the PLL controller's SYSCLKOUT / PLLDIV1 */
        n.pll_dom = c->kind == DCC_SRC_MAIN_SYS ? TI_DMSC_REG_MAIN_PLL
                                                : TI_DMSC_REG_MCU_PLL;
        n.ctrl_dom = c->kind == DCC_SRC_MAIN_SYS ? TI_DMSC_REG_MAIN_PLLCTRL
                                                 : TI_DMSC_REG_WKUP_PLLCTRL;
        n.ctrl_div = 1;
        hz = ti_dmsc_clk_node_rate(&s->dmsc, &n);
        /* PLL0 / MCU_PLL0 when the controller selects it, not its bypass */
        if (ti_k3_pllctrl_pll_selected(&s->pllctrl[c->kind ==
                                                   DCC_SRC_MAIN_SYS])) {
            if (dev) {
                d = ti_k3_pll_ss_dev_cycles(c->kind == DCC_SRC_MAIN_SYS ?
                                            &s->main_pll : &s->mcu_pll,
                                            0, hz, ta, tb);
            }
            hz = ti_k3_pll_ss_hz(c->kind == DCC_SRC_MAIN_SYS ? &s->main_pll
                                                              : &s->mcu_pll,
                                 0, hz);
        }
        break;
    case DCC_SRC_MUX: {
        /* MCU_DCC1 value 8: MCU_ENET_CLKSEL[11:8] (MCU CTRL_MMR0 0x8050) */
        uint32_t v = 0;

        ti_k3_ctrlmmr_rw_get(TI_K3_CTRLMMR(s->mcu_ctrlmmr), 0x8050, &v);
        return j784s4_dcc_src(s, &j784s4_mcu_dcc1_mux[(v >> 8) & 0xf],
                              ta, tb, dev);
    }
    default:
        return 0;
    }
    if (dev) {
        *dev = d / MAX(c->div, 1);
    }
    return hz / MAX(c->div, 1);
}

static uint64_t j784s4_dcc_src_hz(TIJ784S4State *s, const J784S4DccSrc *c)
{
    return j784s4_dcc_src(s, c, 0, 0, NULL);
}

static uint64_t j784s4_dcc_clk_hz(void *opaque, unsigned input, unsigned src)
{
    J784S4DccCtx *x = opaque;
    const J784S4DccClk *c = &j784s4_dcc_clk[x->inst];

    if (input == 0) {
        /* DCCCLKSRC0 (sheet 77): 0-2 Clock0[n], "Other VCLK" */
        return j784s4_dcc_src_hz(x->s, src < 3 ? &c->in0[src] : &c->in1[9]);
    }
    return j784s4_dcc_src_hz(x->s, &c->in1[MIN(src, 9)]);
}

static double j784s4_dcc_clk_dev(void *opaque, unsigned input, unsigned src,
                                 int64_t ta, int64_t tb)
{
    J784S4DccCtx *x = opaque;
    const J784S4DccClk *c = &j784s4_dcc_clk[x->inst];
    double dev = 0;

    j784s4_dcc_src(x->s, input == 0 ? (src < 3 ? &c->in0[src] : &c->in1[9])
                                    : &c->in1[MIN(src, 9)], ta, tb, &dev);
    return dev;
}

static void j784s4_dcc_clk_connect(TIJ784S4State *s, const char *name,
                                   int inst)
{
    J784S4DccCtx *x = g_new0(J784S4DccCtx, 1);  /* lives as long as the SoC */

    TIK3SafetyState *dcc = TI_K3_SAFETY(object_resolve_path_component(OBJECT(s),
                                                                      name));

    x->s = s;
    x->inst = inst;
    ti_k3_dcc_set_clk(dcc, j784s4_dcc_clk_hz, x);
    ti_k3_dcc_set_clk_dev(dcc, j784s4_dcc_clk_dev);
}

/*
 * LBIST test completion interrupts (TRM Table 5-67; appendix
 * 002-interrupts-outputs.csv, COMPUTE_CLUSTER0_*_DFT_LBIST*_BIST_DONE_OUT_0,
 * l. of AC71_4-7, ARM0/1, ARM0/1_CPU0-3): the MCU_R5FSS0_CORE0/1 VIM input.
 * The other LBIST instances have no row in the appendix (searched for
 * "LBIST" and "BIST_DONE" in 001-interrupts-inputs.csv and
 * 002-interrupts-outputs.csv).
 */
static const struct {
    const char *name;
    int vim;
} j784s4_lbist_irq[] = {
    { "c7x0_lbist", 295 }, { "c7x1_lbist", 296 }, { "c7x2_lbist", 318 },
    { "c7x3_lbist", 319 }, { "a72ss0_lbist", 291 }, { "a72ss1_lbist", 292 },
    { "a72ss0_core0_lbist", 276 }, { "a72ss0_core1_lbist", 277 },
    { "a72ss0_core2_lbist", 278 }, { "a72ss0_core3_lbist", 279 },
    { "a72ss1_core0_lbist", 280 }, { "a72ss1_core1_lbist", 281 },
    { "a72ss1_core2_lbist", 282 }, { "a72ss1_core3_lbist", 283 },
};

/* One output of a safety block to the VIMs of the MCU R5F cores present */
static bool j784s4_safety_to_mcu_vims(TIJ784S4State *s, const char *name,
                                      int out, int vim, Error **errp)
{
    int cores = MIN(s->r5f_num, 2);
    g_autofree char *nm = g_strdup_printf("%s-irq%d-split", name, out);
    DeviceState *split;

    if (!cores) {
        return true;
    }
    split = qdev_new(TYPE_SPLIT_IRQ);
    object_property_add_child(OBJECT(s), nm, OBJECT(split));
    qdev_prop_set_uint16(split, "num-lines", cores);
    if (!qdev_realize_and_unref(split, NULL, errp)) {
        return false;
    }
    sysbus_connect_irq(SYS_BUS_DEVICE(object_resolve_path_component(
                                          OBJECT(s), name)), out,
                       qdev_get_gpio_in(split, 0));
    for (int c = 0; c < cores; c++) {
        qdev_connect_gpio_out(split, c,
                              qdev_get_gpio_in(DEVICE(&s->r5[c].vim), vim));
    }
    return true;
}

/*
 * The CSI_RX_IF0-2 ECC aggregators (sheet 74 region ecc_aggr: REV
 * 66A02A01h, NUM_RAMS 8; appendix sheet 9: endpoint 0 EDC, 1, 6, 7 ECC
 * wrappers with error capture, 2-5 inject only). j784s4_safety_one() may
 * make the same three; whichever runs first wins.
 */
static const struct {
    const char *name;
    hwaddr addr;
} j784s4_csi_ecc_aggr[] = {
    { "csi_rx_if0_ecc_aggr", 0x02a30000 },
    { "csi_rx_if1_ecc_aggr", 0x02a31000 },
    { "csi_rx_if2_ecc_aggr", 0x02a32000 },
};

/*
 * The NAVSS ECC aggregators of appendix sheet 9 that have no sheet of
 * their own in TI's register workbook (so not in ti_k3_ecc_aggr_info[]):
 * NAVSS0 MODSS (NAVSS0_ECCAGGR0_REGS), NAVSS0 UDMASS
 * (NAVSS0_UDMASS_ECCAGGR0_CFG_REGS), NAVSS0 NBSS
 * (NAVSS0_NBSS_CFG_ECCAGGR0_REGS), all 1 KB in TRM Table 2-1, and
 * MCU_NAVSS0 MODSS (MCU_NAVSS0_ECCAGGR0, Table 2-2). NUM_RAMS is the
 * aggregator's RAM count in appendix sheet 9 (ti_k3_ecc_ep_tables[] by the
 * same name); one SEC/DED status bit per RAM, as TRM 12.10.6.2.5 gives
 * them. Corrected / uncorrected levels: appendix 002-interrupts-outputs
 * (NAVSS0_MODSS_ECC_AGGR_0 ESM0 160/161, NAVSS0_UDMASS_ECC_AGGR_0 162/163,
 * NAVSS0_NBSS_ECC_AGGR_0 164/165, MCU_NAVSS0_MODSS_ECC_AGGR0 MCU_ESM0
 * 40/41). The two main NAVSS windows at 0x31000000 / 0x31001000 have
 * NAVSS0_VIRT_ALIAS_n_ECCAGGR0 / _UDMASS_ECCAGGR_CFG copies (TRM 2.1).
 * HW-VERIFY(eccaggr): ECC_REV of NAVSS0 MODSS/UDMASS/NBSS reads 66A03A01h (as NAVSS0_VIRTSS_ECC_AGGR_0 and ECC_AGGR10/11, the same NAVSS512J7AM) and of MCU_NAVSS0 MODSS 66A02A01h (as MCU_NAVSS0_UDMASS_ECC_AGGR0); TI: the register workbook has no sheet for these four, the TRM gives no per-instance REV; check: on an EVM read 0x31000000, 0x31001000, 0x03701000 and 0x28380000 (md.l in U-Boot)
 * HW-VERIFY(eccaggr): ECC_AGGR_STAT NUM_RAMS reads the appendix sheet 9 RAM count (NAVSS0 MODSS 105, UDMASS 176, NBSS 48, MCU_NAVSS0 MODSS 59); TI: appendix sheet 9 lists the RAM IDs, no workbook sheet gives the STAT reset; check: on an EVM read 0x3100000C, 0x3100100C, 0x0370100C, 0x2838000C, bits 10:0
 */
static const struct {
    const char *name;
    hwaddr addr;
    uint32_t rev, num_rams;
    int esm;
    int ev[2];
    bool virt_alias;
} j784s4_navss_ecc_aggr[] = {
    { "navss0_modss_ecc_aggr_0", 0x31000000, 0x66a03a01, 105,
      TI_J784S4_ESM_MAIN, { 160, 161 }, true },
    { "navss0_udmass_ecc_aggr_0", 0x31001000, 0x66a03a01, 176,
      TI_J784S4_ESM_MAIN, { 162, 163 }, true },
    { "navss0_nbss_ecc_aggr_0", 0x03701000, 0x66a03a01, 48,
      TI_J784S4_ESM_MAIN, { 164, 165 }, false },
    { "mcu_navss0_modss_ecc_aggr0", 0x28380000, 0x66a02a01, 59,
      TI_J784S4_ESM_MCU, { 40, 41 }, false },
};

static bool j784s4_safety_one(TIJ784S4State *s, const char *type,
                              const char *name, hwaddr addr, int prio,
                              uint32_t misr, uint32_t num_rams, Error **errp)
{
    DeviceState *d = qdev_new(type);

    object_property_add_child(OBJECT(s), name, OBJECT(d));
    qdev_prop_set_uint32(d, "misr", misr);
    qdev_prop_set_uint32(d, "num-rams", num_rams);
    if (!strcmp(type, TYPE_TI_K3_ECC_AGGR) &&
        ti_k3_ecc_aggr_has_endpoints(name)) {
        qdev_prop_set_string(d, "ecc-endpoints", name);
    }
    if (!strcmp(type, TYPE_TI_K3_PBIST) && addr >= J784S4_CC_PBIST_BASE) {
        /*
         * The compute cluster's PBISTs (workbook sheet 57, CFG_WRAP_0):
         * SCR resets with its two words the other way round from sheet
         * 216's (SCR7..SCR0 76h 54h 32h 10h FEh DCh BAh 98h).
         */
        /* HW-VERIFY(safety): a compute cluster PBIST's SCR (0x170, 64 bits) resets to 76543210_FEDCBA98h (low word FEDCBA98h), the reverse word order of the other PBISTs' FEDCBA98_76543210h; TI: workbook sheet 57 (every CFG_WRAP_0 PBIST: field rows SCR7..SCR0 = 76h..98h, register row 76543210FEDCBC00h, a double-rounded copy of the same value) against sheet 216's FEh..10h; the TRM is silent (12.10.5.5.2.1 steps 9-10: SCR not used on the device); check: from the MCU R5F through a RAT window (or an A72 at EL3), write 1 to MSMC_PBIST0 PACT (0x4D10000180), read 0x4D10000170 and 0x4D10000174, write 0 to PACT: FEDCBA98h then 76543210h means the model is right */
        object_property_set_uint(OBJECT(d), "scr-reset",
                                 0x76543210fedcba98ULL, &error_abort);
    }
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
        return false;
    }
    memory_region_add_subregion_overlap(get_system_memory(), addr,
                                        sysbus_mmio_get_region(
                                            SYS_BUS_DEVICE(d), 0), prio);
    return true;
}

static bool j784s4_lbist_one(TIJ784S4State *s, const char *name,
                             TIK3CtrlMmrState *c, hwaddr off, uint32_t misr,
                             Error **errp)
{
    DeviceState *d = qdev_new(TYPE_TI_K3_LBIST);

    object_property_add_child(OBJECT(s), name, OBJECT(d));
    qdev_prop_set_uint32(d, "misr", misr);
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
        return false;
    }
    ti_k3_ctrlmmr_add_overlay(c, off,
                              sysbus_mmio_get_region(SYS_BUS_DEVICE(d), 0));
    return true;
}

/*
 * ACCESS_ERR_0 and the IPC outputs of the CTRL_MMRs (TRM SPRUJ52E 5.1.2.5,
 * 5.1.2.6 Tables 5-5 and 5-6; appendix J784S4_Appendix_Public_20250628
 * 001-interrupts-inputs.csv): CTRL_MMR0 ACCESS_ERR to GIC500SS SPI_IN_780
 * (INTID 780, the GIC's input 748; the CLEC sees it as SOC_EVENTS_IN 780
 * through the GIC tap of ti_j784s4_clec_links()), every MAIN R5F core's
 * VIM 365 and MAIN2MCU_LVL_INTRTR0 input 6; MCU_CTRL_MMR0 ACCESS_ERR to
 * SPI_IN_781 (INTID 781, CLEC 781 the same way), MAIN R5F VIM 480 and MCU
 * R5F VIM 46;
 * WKUP_CTRL_MMR0 ACCESS_ERR to MCU R5F VIM 119. CTRL_MMR0 IPC_SET16/17
 * to R5FSS0 cores 0 and 1 VIM 0/1, 18/19 R5FSS1, 28/29 R5FSS2 (both
 * cores of a cluster see both); MCU_CTRL_MMR0 IPC_SET0/1 to MCU R5F VIM
 * 44/45; CTRL_MMR0 IPC_SET8-15 to the A72 cores' GIC PPI; CTRL_MMR0
 * IPC_SET0-3 (C7x core 0-3) to the CLEC's SOC_EVENTS_IN 0, 2, 4, 6 (its
 * EFR flags; the C7x runs no code). Not wired, no input in the model: MCU
 * IPC_SET8 (WKUP_TIFS0/HSM0 NVIC 218: the DMSC is not a CPU here).
 */
/* Output @idx of @src's GPIO out @gpio to the @n inputs @d (a splitter). */
static bool j784s4_fanout(TIJ784S4State *s, const char *name,
                          DeviceState *src, const char *gpio, int idx,
                          qemu_irq *d, int n, Error **errp)
{
    DeviceState *split;

    if (n <= 1) {
        if (n) {
            qdev_connect_gpio_out_named(src, gpio, idx, d[0]);
        }
        return true;
    }
    split = qdev_new(TYPE_SPLIT_IRQ);
    object_property_add_child(OBJECT(s), name, OBJECT(split));
    qdev_prop_set_uint16(split, "num-lines", n);
    if (!qdev_realize_and_unref(split, NULL, errp)) {
        return false;
    }
    qdev_connect_gpio_out_named(src, gpio, idx, qdev_get_gpio_in(split, 0));
    for (int k = 0; k < n; k++) {
        qdev_connect_gpio_out(split, k, d[k]);
    }
    return true;
}

#define J784S4_IPC_PPI_INTID 16

static bool ti_j784s4_ctrlmmr_irqs(TIJ784S4State *s, Error **errp)
{
    static const struct {
        int gic, intr_in, vim_main, vim_mcu;    /* gic: INTID (SPI_IN_n) */
    } err[3] = {
        [J784S4_CMMR_MAIN] = { 780, 6, 365, -1 },
        [J784S4_CMMR_MCU] = { 781, -1, 480, 46 },
        [J784S4_CMMR_WKUP] = { -1, -1, -1, 119 },
    };
    static const struct {
        int inst, x, first_core, vim;
    } ipc[] = {
        { J784S4_CMMR_MAIN, 16, 2, 0 }, { J784S4_CMMR_MAIN, 17, 2, 1 },
        { J784S4_CMMR_MAIN, 18, 4, 0 }, { J784S4_CMMR_MAIN, 19, 4, 1 },
        { J784S4_CMMR_MAIN, 28, 6, 0 }, { J784S4_CMMR_MAIN, 29, 6, 1 },
        { J784S4_CMMR_MCU, 0, 0, 44 }, { J784S4_CMMR_MCU, 1, 0, 45 },
    };
    DeviceState *dev[3] = {
        [J784S4_CMMR_MAIN] = s->main_ctrlmmr,
        [J784S4_CMMR_MCU] = s->mcu_ctrlmmr,
        [J784S4_CMMR_WKUP] = DEVICE(&s->wkup_ctrlmmr),
    };
    static const char *const iname[3] = { "main", "mcu", "wkup" };
    qemu_irq d[3 + TI_J784S4_R5F_NUM];

    for (int i = 0; i < 3; i++) {
        g_autofree char *nm = g_strdup_printf("%s-ctrlmmr-access-err-split",
                                              iname[i]);
        int n = 0;

        if (err[i].gic >= 0) {
            d[n++] = qdev_get_gpio_in(DEVICE(&s->gic),
                                      err[i].gic - GIC_INTERNAL);
        }
        if (err[i].intr_in >= 0) {
            d[n++] = ti_j784s4_intr_input(s, TI_J784S4_INTR_MAIN2MCU_LVL,
                                          err[i].intr_in);
        }
        for (int c = 0; c < (int)s->r5f_num; c++) {
            int line = c < 2 ? err[i].vim_mcu : err[i].vim_main;

            if (line >= 0) {
                d[n++] = qdev_get_gpio_in(DEVICE(&s->r5[c].vim), line);
            }
        }
        if (!j784s4_fanout(s, nm, dev[i], SYSBUS_DEVICE_GPIO_IRQ, 0, d, n,
                           errp)) {
            return false;
        }
    }
    for (size_t i = 0; i < ARRAY_SIZE(ipc); i++) {
        g_autofree char *nm = g_strdup_printf("%s-ctrlmmr-ipc%d-split",
                                              iname[ipc[i].inst], ipc[i].x);
        int n = 0;

        for (int c = ipc[i].first_core;
             c < ipc[i].first_core + 2 && c < (int)s->r5f_num; c++) {
            d[n++] = qdev_get_gpio_in(DEVICE(&s->r5[c].vim), ipc[i].vim);
        }
        if (!j784s4_fanout(s, nm, dev[ipc[i].inst], "ipc", ipc[i].x, d, n,
                           errp)) {
            return false;
        }
    }
    /*
     * CTRL_MMR0 IPC_SET8-15: A72 core 0-7's GIC PPI (appendix sheet 1,
     * COMPUTE_CLUSTER0_GIC500SS_GIC_PPI0_0..3_IN_0 and PPI1_0..3_IN_0,
     * "Interrupt Id" 0; TRM Table 5-5).
     * HW-VERIFY(ctrl): the IPC PPI of an A72 core is INTID 16 (PPI input 0), level, high while IPC_CLRx[0] reads 1; TI: appendix sheet 1 gives input "GIC_PPIc_n_IN_0", Interrupt Id 0, silent on the INTID; check: on A72 core 0 enable PPIs 16-31 in GICR_ISENABLER0, write 1 to 0x00100120 (IPC_SET8), read ICC_IAR1_EL1 (expected 16), write 1 to 0x001001A0 (IPC_CLR8) to drop it
     */
    for (int i = 0; i < s->a72_num && i < 8; i++) {
        qdev_connect_gpio_out_named(dev[J784S4_CMMR_MAIN], "ipc", 8 + i,
            qdev_get_gpio_in(DEVICE(&s->gic), TI_J784S4_GIC_NUM_SPI +
                             i * GIC_INTERNAL + J784S4_IPC_PPI_INTID));
    }
    /*
     * CTRL_MMR0 IPC_SET0-3 (C71x core 0-3, workbook sheet 76) to
     * COMPUTE_CLUSTER0_CLEC_SOC_EVENTS_IN_IN_0, 2, 4, 6 (appendix sheet 2,
     * the destination names). The documents disagree on 2 and 3: TRM
     * Table 5-5 lists only IPC 0/1 (C7SS0/1; and of the A72s only 8/9)
     * and calls the others reserved; sheet 76 and the appendix list
     * IPC_SET2/3 for C71x core 2/3 (and 8-15 for the eight A72 cores):
     * the workbook and the appendix are followed.
     * HW-VERIFY(c7x): the CLEC's SOC_EVENTS_IN_IN_n is CLEC event n (MRR_n, EFR bit n), so CTRL_MMR0 IPC_SETx (x = 0-3) is CLEC event 2x; TI: the appendix names the destinations SOC_EVENTS_IN_IN_0, 2, 4, 6 and the CLEC's own SOC_EVENTS_OUT_LEVEL 0/1 coming back as SOC_EVENTS_IN 512/513, the slots TI U-Boot's R5 SPL programs (program_mpu_clec_events()), silent on the event numbering; check: from a secure master (CCS JTAG on MCU R5F core 0: MRR_j.S is 1 at reset, Non-secure accesses to the event's registers are privilege errors) write 1 to 0x00100104 (IPC_SET1) and read 0x7800a000 (CLEC EFR_0): bit 2 set means the model is right (then 1 to 0x00100184 and 1 to 0x78024000, ECR_2)
     */
    for (int x = 0; x < 4; x++) {
        qdev_connect_gpio_out_named(dev[J784S4_CMMR_MAIN], "ipc", x,
                                    qdev_get_gpio_in(DEVICE(&s->clec),
                                                     2 * x));
    }
    return true;
}

/*
 * The PDMAs' ECC aggregators (TRM SPRUJ52E 10.3.1.2.6; register workbook
 * sheet 218 PDMA5, PDMA6, PDMA7: the PDMAn_REGS windows, 1 KB at
 * 0x027E0000 + n * 0x1000; REV 66A01A01h, STAT NUM_RAMS 4, SEC/DED status
 * bits 3:0 TPCF0, TPCF1, RPCF0, RPCF1 _RAMECC). Appendix
 * J784S4_Appendix_Public_20250628 sheet 9
 * (PDMA5_PDMA_J7VC_MAIN_MCAN_ECCAGGR, PDMA6/7 ..._MAIN_SPI_G0/G1_ECCAGGR):
 * RAM IDs 0-3 the Tx channel FIFO RAMs F0/F1 (128-bit rows) and the Rx
 * ones (144-bit rows), each an ECC wrapper "Inject with error capture"
 * with no software access to the RAM: the aggregator's default endpoint
 * (no "ecc-endpoints" table: a full ECC wrapper, an injection reported at
 * once). Appendix 002-interrupts-outputs: PDMAn_ECC_SEC_PEND_OUT_0 /
 * PDMAn_ECC_DED_PEND_OUT_0 to ESM0 level events 120 / 121 (PDMA5),
 * 416 / 417 (PDMA6), 418 / 419 (PDMA7); no pulse outputs.
 * HW-VERIFY(dma): PDMA5, PDMA6 and PDMA7 have the ECC aggregators of workbook sheet 218 and appendix sheets 9 / 002; TI: TRM 10.3.1.2.6 says "only PDMA5, PDMA9 and PDMA10 include an ECC aggregator" (PDMA9/10 being the SPI PDMAs that the workbook and appendix call PDMA6/7), the model follows the workbook's addresses; check: read 0x027E1000 and 0x027E2000 (REV): 66A01A01h in both means the model is right
 * HW-VERIFY(dma): a FORCE_SEC / FORCE_DED written to a PDMA FIFO RAM's ECC_CTRL (RAM 0-3) reports at once instead of at the PDMA's next use of that FIFO row; TI: TRM 12.10.6.2.7.4.3 the error is seen on the next access of the row, silent on who makes it for a RAM software cannot reach; check: PDMA5 (0x027E0000) SEC_ENABLE_SET_REG0 = 1h, VECTOR = 0, write 0x14 (ECC_CTRL) = 18Fh with no MCAN DMA traffic and read ESM0 RAW of event 120 (ESM0 0x00700000 + 0x460 bit 24): set at once means the model is right
 */
static const struct {
    const char *name;
    hwaddr addr;
    int ev[2];          /* ESM0: SEC (corrected), DED (uncorrected) level */
} j784s4_pdma_ecc_aggr[] = {
    { "pdma5_ecc_aggr", 0x027e0000, { 120, 121 } },
    { "pdma6_ecc_aggr", 0x027e1000, { 416, 417 } },
    { "pdma7_ecc_aggr", 0x027e2000, { 418, 419 } },
};

static bool ti_j784s4_pdma_ecc(TIJ784S4State *s, Error **errp)
{
    for (int i = 0; i < ARRAY_SIZE(j784s4_pdma_ecc_aggr); i++) {
        DeviceState *d = qdev_new(TYPE_TI_K3_ECC_AGGR);

        object_property_add_child(OBJECT(s), j784s4_pdma_ecc_aggr[i].name,
                                  OBJECT(d));
        qdev_prop_set_uint32(d, "num-rams", 4);
        qdev_prop_set_uint32(d, "rev", 0x66a01a01);
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
            return false;
        }
        memory_region_add_subregion(get_system_memory(),
                                    j784s4_pdma_ecc_aggr[i].addr,
                                    sysbus_mmio_get_region(
                                        SYS_BUS_DEVICE(d), 0));
        for (int k = 0; k < 2; k++) {
            sysbus_connect_irq(SYS_BUS_DEVICE(d), k,
                               qdev_get_gpio_in(s->esm[TI_J784S4_ESM_MAIN],
                                                j784s4_pdma_ecc_aggr[i].ev[k]));
        }
    }
    return true;
}

/*
 * The peripheral sheets' ECC aggregators (j784s4_periph_ecc[]), with their
 * endpoints and ESM events; the RAMs the model has as memory (appendix
 * sheet 9 "Accessible Mem" yes) behind their ECC wrappers, so that an
 * injection is seen on the next access of the row: MSRAM_512K0-2 (RAM 0),
 * PSRAMECC0 and PSRAM2KECC0 (RAM 1). The other wrappers' RAMs (MMCSD and
 * FSS FIFOs, VPAC, PCIE, ...) are not memory in the model: an injection
 * there sets the pending bit at once (ti-k3-safety). The MCANs'
 * aggregators are ti-mcanss's own; here they only get their endpoint table
 * (when ti-mcanss makes one, TYPE_TI_K3_ECC_AGGR child "ecc-aggr").
 * HW-VERIFY(safety): an injection into an ECC wrapper whose RAM software cannot reach (MMCSD RX/TX FIFOs, OSPI/HyperBus, VPAC, PCIE, UFS, USB, CSI_TX, DSS, I3C) reports at once instead of on the IP's next use of the RAM; TI: TRM 12.10.6.2.7.4.3 says the error is seen on the next access of the row, silent on who makes that access for such RAMs; check: on an EVM with SDL's ecc_inaccessible_wrapper_app, inject a SEC into MMCSD0 RXMEM (0x02A24000, RAM 0, ECC_CTRL FORCE_SEC) with no SD traffic and read ESM0 RAW for event 176: set at once means the model is right
 */
/*
 * The A72 clusters' own ECC logic behind their inject-only ECC wrappers
 * (TRM 12.10.6.2.7.1.3: detection in the IP, "may also be routed to ESM,
 * but not to the same ESM event"). TRM 6.2.2.9.3 Table 6-10: the A72
 * protects its RAMs natively, the A72SSn CORE0-3 and CLUSTER (COMMON)
 * aggregators only inject. TRM 6.2.2.4.2 Table 6-4: nINTERRIRQ, an
 * "unrecoverable error in the cache system (L1 or L2 data RAM, L2 tag
 * RAM, or SCU L1 duplicate tag RAM)", appendix sheet 2 A72SS0
 * ARM0_INTERRIRQ to ESM0 level event 40, A72SS1 ARM1_INTERRIRQ to 42
 * (the aggregators' own levels reach ESM0 through the CLEC,
 * ti_j784s4_clec_links()). RAM IDs (TRM 6.2.2.9.4 Tables 6-11, 6-12):
 * CORE 8-15 L1 D-cache data; CLUSTER 0-3 L2 snoop tag, 4-11 L2 data,
 * 12-27 L2 tag. A single-bit error is corrected in the A72 (Tables 6-11,
 * 6-12: no exception, no interrupt). Not modelled: the A72's CPUMERRSR /
 * L2MERRSR records, the L1 D-cache's imprecise data abort (Table 6-11).
 * HW-VERIFY(eccaggr): an injected double-bit error in an A72SSn RAM that Table 6-4 names (CORE aggregator RAM 8-15, CLUSTER aggregator RAM 0-27) raises ESM0 event 40 (A72SS0) / 42 (A72SS1) at the injection as a pulse into the level input (raw status latched until software clears it, nINTERRIRQ's own clearing through L2ECTLR not modelled), and the L1 D-cache tag (CORE RAM 16-19), L2 dirty (CLUSTER 28-29) and L2 inclusion PLRU (CLUSTER 30-31) RAMs raise nothing there; TI: TRM 6.2.2.4.2 Table 6-4 lists the RAM kinds whose unrecoverable errors drive nINTERRIRQ, Table 6-11 gives an imprecise data abort for L1 D-cache tag and data double-bit errors, silent on the dirty and PLRU RAMs and on when an injected error is seen (the next cache access on hardware); check: on an EVM with the A72 caches on, ESM0 RAW 0x00700420 bit 8 clear, through 0x4D20010000 (A72SS0 CLUSTER ECC aggregator) ECC_VECTOR (0x08) = 4 (L2 data), ECC_CTRL (0x14) = 0D0h (FORCE_DED, FORCE_N_ROW, ERROR_ONCE), run code touching the L2, read ESM0 RAW 0x00700420: bit 8 (event 40) set expected; repeat with RAM 28 (L2 dirty): bit 8 clear expected by the model
 */
typedef struct J784S4A72EccCtx {
    TIJ784S4State *s;
    int esm_ev;         /* the cluster's nINTERRIRQ ESM0 event */
    bool cluster;       /* CLUSTER (COMMON) aggregator, else a CORE one */
} J784S4A72EccCtx;

static void j784s4_a72_ecc_error(void *opaque, unsigned ram, uint32_t row,
                                 bool ded)
{
    J784S4A72EccCtx *x = opaque;
    bool fatal = x->cluster ? ram <= 27 : (ram >= 8 && ram <= 15);

    if (ded && fatal) {
        qemu_irq_pulse(qdev_get_gpio_in(x->s->esm[TI_J784S4_ESM_MAIN],
                                        x->esm_ev));
    }
}

static void ti_j784s4_a72_ecc(TIJ784S4State *s)
{
    for (int n = 0; n < 2; n++) {
        for (int k = 0; k < 5; k++) {
            g_autofree char *nm = k < 4 ?
                g_strdup_printf("compute_cluster0_a72ss%d_core%d_ecc_aggr",
                                n, k) :
                g_strdup_printf("compute_cluster0_a72ss%d_common_ecc_aggr",
                                n);
            Object *o = object_resolve_path_component(OBJECT(s), nm);
            J784S4A72EccCtx *x;

            if (!o || !object_dynamic_cast(o, TYPE_TI_K3_ECC_AGGR)) {
                continue;
            }
            x = g_new0(J784S4A72EccCtx, 1);     /* lives as the SoC */
            x->s = s;
            x->esm_ev = 40 + 2 * n;
            x->cluster = k == 4;
            ti_k3_ecc_aggr_set_error_fn(TI_K3_SAFETY(o), j784s4_a72_ecc_error,
                                        x);
        }
    }
}

/*
 * The VPAC LUT RAMs (ti_vpac_set_ecc_read()): a VBUSP read of a LUT window
 * goes to the ECC wrapper of its RAM in the VPAC's LDC or VISS aggregator.
 */
typedef struct J784S4VpacEcc {
    TIK3SafetyState *aggr[2];       /* TI_VPAC_ECC_LDC, TI_VPAC_ECC_VISS */
} J784S4VpacEcc;

static uint64_t ti_j784s4_vpac_ecc_read(void *opaque, int aggr, unsigned ram,
                                        uint32_t row, uint64_t v)
{
    J784S4VpacEcc *e = opaque;

    return e->aggr[aggr] ? ti_k3_ecc_aggr_ram_read(e->aggr[aggr], ram, row, v)
                         : v;
}

static void ti_j784s4_vpac_ecc_link(TIJ784S4State *s, const char *name,
                                    TIK3SafetyState *agg)
{
    bool ldc = strstr(name, "_ldc_");
    int a = ldc ? TI_VPAC_ECC_LDC : TI_VPAC_ECC_VISS;
    g_autofree char *vn = g_strdup_printf("vpac%c", name[4]);
    Object *vo;
    TIJ784S4VpacState *vs;
    J784S4VpacEcc *e;

    if (!ldc && !strstr(name, "_viss_")) {
        return;     /* PAC_BASE: no LUT window */
    }
    vo = object_resolve_path_component(OBJECT(s), vn);
    if (!vo) {
        return;
    }
    vs = TI_J784S4_VPAC(vo);
    e = vs->ecc_opaque;
    if (!e) {
        e = g_new0(J784S4VpacEcc, 1);   /* lives as the SoC */
        ti_vpac_set_ecc_read(vs, ti_j784s4_vpac_ecc_read, e);
    }
    e->aggr[a] = agg;
    for (unsigned r = 0; r < agg->num_rams; r++) {
        if (ti_vpac_ecc_ram_has_window(a, r)) {
            ti_k3_ecc_aggr_set_ram_user(agg, r);
        }
    }
}

/*
 * The A72SS ECC aggregators while their cores sleep (TRM SPRUJ52E 6.2.2.9.1):
 * a core's CPU ECC aggregator (COMPUTE_CLUSTER0_A72SSn_COREc_ECC_AGGR) cannot
 * be reached while that core is in WFI or WFE, the cluster's L2 one
 * (A72SSn_COMMON_ECC_AGGR) while the L2 is in WFI; an access then ends in an
 * error response (reads return 0, writes are dropped). The board maps a gate
 * in front of each, asking the cores' state at each access as DMSC_BOOT
 * PM_STATUS does (ti-j7-cc-boot.c): a powered-off core counts as WFI.
 * HW-VERIFY(a72): the core aggregator answers normally while its core is powered off or held in reset, and the L2 aggregator while all four cores of the cluster are off; the L2 is in WFI while at least one core is on and every core is off or halted in WFI (a core in WFE keeps it awake, as PM_STATUS STANDBY_WFI_L2); TI: 6.2.2.9.1 says only that the CPU ECC aggregator MMRs are not accessible while the core is in WFI/WFE and the L2 one while the L2 is in WFI, and answer with an error; silent on powered-off cores and on WFE for the L2; check: from the MCU R5 (CCS) read 0x4D20010400 (A72SS0 CORE0 ECC_REV) and 0x4D20010000 (COMMON) with Linux idle on all four A72SS0 cores (expect a bus error / data abort), with cores 1-3 offline and core 0 busy (0x66A03A01 from CORE0 and COMMON), and before the A72s are started (0x66A03A01 from both)
 */
typedef struct J784S4A72EccGate {
    MemoryRegion mr;
    MemoryRegion *aggr;
    TIJ784S4State *soc;
    unsigned cluster;
    int core;               /* 0-3: a core's aggregator; -1: the L2's */
} J784S4A72EccGate;

/*
 * 0: off or not there; 1: running; 2: halted in WFI; 3: halted in WFE.
 * The A72 itself, not arm_get_cpu_by_id(): the R5 cores' MPIDRs (0x000,
 * 0x001, 0x100, 0x101) equal A72 affinities.
 */
static int j784s4_a72_core_state(TIJ784S4State *soc, unsigned cluster,
                                 unsigned core)
{
    unsigned i = cluster * TI_J784S4_A72_PER_CLUSTER + core;
    CPUState *cs = i < soc->a72_num ? CPU(&soc->a72[i]) : NULL;

    if (!cs || ARM_CPU(cs)->power_state == PSCI_OFF) {
        return 0;
    }
    if (!qatomic_read(&cs->halted)) {
        return 1;
    }
    return qatomic_read(&ARM_CPU(cs)->env.halt_reason) == HALT_WFE ? 3 : 2;
}

static bool j784s4_a72_ecc_gate_closed(J784S4A72EccGate *g)
{
    bool on = false;

    if (g->core >= 0) {
        return j784s4_a72_core_state(g->soc, g->cluster, g->core) >= 2;
    }
    for (unsigned c = 0; c < 4; c++) {
        int st = j784s4_a72_core_state(g->soc, g->cluster, c);

        if (st == 1 || st == 3) {
            return false;
        }
        on |= st == 2;
    }
    return on;
}

static MemTxResult j784s4_a72_ecc_gate_read(void *opaque, hwaddr addr,
                                            uint64_t *data, unsigned size,
                                            MemTxAttrs attrs)
{
    J784S4A72EccGate *g = opaque;

    if (j784s4_a72_ecc_gate_closed(g)) {
        *data = 0;
        return MEMTX_ERROR;
    }
    return memory_region_dispatch_read(g->aggr, addr, data,
                                       size_memop(size) | MO_LE, attrs);
}

static MemTxResult j784s4_a72_ecc_gate_write(void *opaque, hwaddr addr,
                                             uint64_t data, unsigned size,
                                             MemTxAttrs attrs)
{
    J784S4A72EccGate *g = opaque;

    if (j784s4_a72_ecc_gate_closed(g)) {
        return MEMTX_ERROR;
    }
    return memory_region_dispatch_write(g->aggr, addr, data,
                                        size_memop(size) | MO_LE, attrs);
}

static const MemoryRegionOps j784s4_a72_ecc_gate_ops = {
    .read_with_attrs = j784s4_a72_ecc_gate_read,
    .write_with_attrs = j784s4_a72_ecc_gate_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 1,
    .impl.max_access_size = 8,
};

/* the aggregator's region, behind a gate if it is an A72SS one */
static MemoryRegion *j784s4_a72_ecc_gate(TIJ784S4State *s, DeviceState *d,
                                         const char *name)
{
    MemoryRegion *aggr = sysbus_mmio_get_region(SYS_BUS_DEVICE(d), 0);
    J784S4A72EccGate *g;
    unsigned cl, c;
    char kind[8];

    if (sscanf(name, "compute_cluster0_a72ss%u_%7[a-z]", &cl, kind) != 2) {
        return aggr;
    }
    g = g_new0(J784S4A72EccGate, 1);
    g->aggr = aggr;
    g->soc = s;
    g->cluster = cl;
    if (!strcmp(kind, "common")) {
        g->core = -1;
    } else if (sscanf(name, "compute_cluster0_a72ss%*u_core%u", &c) == 1 &&
               c < 4) {
        g->core = c;
    } else {
        g_free(g);
        return aggr;
    }
    /*
     * owned by the SoC, not the aggregator: QEMU's re-entrancy guard is per
     * device, and the gate dispatches into the aggregator's own region
     */
    memory_region_init_io(&g->mr, OBJECT(s), &j784s4_a72_ecc_gate_ops, g,
                          "a72-ecc-gate", memory_region_size(aggr));
    return &g->mr;
}

static bool ti_j784s4_periph_ecc(TIJ784S4State *s, Error **errp)
{
    static const struct {
        const char *name;
        size_t ram_off;     /* offsetof the MemoryRegion in the SoC */
        unsigned ram;
    } rams[] = {
        { "msram_512k0_ecc_aggr", offsetof(TIJ784S4State, msram512k[0]), 0 },
        { "msram_512k1_ecc_aggr", offsetof(TIJ784S4State, msram512k[1]), 0 },
        { "msram_512k2_ecc_aggr", offsetof(TIJ784S4State, msram512k[2]), 0 },
        { "psramecc0_ecc_aggr", offsetof(TIJ784S4State, psram1k), 1 },
        { "psram2kecc0_ecc_aggr", offsetof(TIJ784S4State, psram2k), 1 },
    };
    const J784S4PeriphEcc *p;

    for (unsigned i = 0; (p = j784s4_periph_ecc_nth(i)); i++) {
        DeviceState *d;

        if (object_resolve_path_component(OBJECT(s), p->info.name)) {
            continue;   /* made by its area already */
        }
        d = qdev_new(TYPE_TI_K3_ECC_AGGR);
        object_property_add_child(OBJECT(s), p->info.name, OBJECT(d));
        qdev_prop_set_uint32(d, "num-rams", p->info.num_rams);
        qdev_prop_set_uint32(d, "rev", p->info.rev);
        qdev_prop_set_string(d, "ecc-endpoints", p->info.name);
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
            return false;
        }
        /* above placeholders (PCIE1_CORE_ECC_AGGR0 is inside pcie1_rc's) */
        memory_region_add_subregion_overlap(get_system_memory(), p->info.addr,
                                            j784s4_a72_ecc_gate(s, d,
                                                p->info.name), 1);
        if (g_str_has_prefix(p->info.name, "vpac")) {
            ti_j784s4_vpac_ecc_link(s, p->info.name, TI_K3_SAFETY(d));
        }
        if (g_str_has_prefix(p->info.name, "csi_tx_if")) {
            /* the RAM errors are also the ASF's SRAM faults (Table 12-478) */
            g_autofree char *tn = g_strdup_printf("csi-tx-if%c",
                                                  p->info.name[9]);
            Object *tx = object_resolve_path_component(OBJECT(s), tn);

            if (tx) {
                ti_k3_ecc_aggr_set_error_fn(TI_K3_SAFETY(d),
                    strstr(p->info.name, "_byte_") ?
                    ti_j784s4_csi2tx_byte_ecc_error :
                    ti_j784s4_csi2tx_ecc_error, tx);
            }
        }
        for (int k = 0; k < ARRAY_SIZE(rams); k++) {
            if (!strcmp(rams[k].name, p->info.name)) {
                ti_k3_ecc_aggr_set_ram(TI_K3_SAFETY(d), rams[k].ram,
                                       (MemoryRegion *)((char *)s +
                                                        rams[k].ram_off));
            }
        }
        for (int k = 0; p->esm >= 0 && k < 2; k++) {
            if (p->ev[k] >= 0) {
                sysbus_connect_irq(SYS_BUS_DEVICE(d), k,
                                   qdev_get_gpio_in(s->esm[p->esm],
                                                    p->ev[k]));
            }
        }
    }
    for (int i = 0; i < TI_J784S4_MCAN_NUM; i++) {
        Object *e = object_resolve_path_component(OBJECT(&s->mcan[i]),
                                                  "ecc-aggr");
        g_autofree char *nm = i < TI_J784S4_MCAN_MAIN_NUM ?
            g_strdup_printf("mcan%d_ecc_aggr", i) :
            g_strdup_printf("mcu_mcan%d_ecc_aggr", i - TI_J784S4_MCAN_MAIN_NUM);

        if (e && object_dynamic_cast(e, TYPE_TI_K3_ECC_AGGR) &&
            !object_property_set_str(e, "ecc-endpoints", nm, errp)) {
            return false;
        }
    }
    ti_j784s4_a72_ecc(s);
    return true;
}

/*
 * The security accelerators (docs/j784s4/blocks/dmsc-security/model.md): the
 * engine enable
 * registers of the MCU SA3UL (MCU_SA3_SS0_REGS/_MMRA, 0x40900000, TRM
 * SPRUJ52E Table 2-2), which OP-TEE sets TRNG_EN in before it uses the
 * TRNG, and of the main SA2UL (SA2_UL0/_MMRA, 0x04e00000, Table 2-1;
 * TI's dtb crypto@4e00000), both ti-sa2ul over the TRM map's and
 * j784s4_blocks' placeholders ("main_crypto", kept); the main one is
 * linked to the main UDMAP for its data path (PSI-L destination threads
 * 0xca40-0xca47, source threads 0x4a40-0x4a4f, TRM 10.2.9.2.4 Tables
 * 10-141/10-147; TI's Linux k3-psil-j784s4.c uses 0xca40-0xca41 and
 * 0x4a40-0x4a43), so
 * RM_PSIL_PAIR of them is ACKed, and fetches its security contexts with
 * Route ID 300 (SA2_UL0 CTXCACH_EXT_DMA, appendix 008-route-id.csv); the
 * MCU SA3UL's PSI-L is the SMS's own DMA (not made); the main SA2UL's
 * TRNG (SA2_UL0_EIP_76, 0x04e10000, TI's dtb rng@4e10000) as a second
 * ti-sa2ul-trng (the MCU one, OP-TEE's, is made with the DMSC). The
 * ECC aggregators of both SA_ULs: SA2_UL0_ECC_AGGR (0x02a23000) and
 * MCU_SA3_SS0_ECC_AGGR (0x4070c000), 1 KB each in Tables 2-1/2-2, 12
 * RAMs each in appendix sheet 9 (SA2_UL0_SA2_UL_SA2_UL_ECC_AGGR,
 * MCU_SA3_SS0_SA3SS_AM62_SA_UL_ECC_AGGR: packet RAMs 0-1, PKA program RAM
 * 2, encryption context banks 3-5, authentication context banks 6-11),
 * all "ECC Wrapper, Inject with error capture", so ti-k3-safety's
 * default endpoint (no ecc-endpoints table needed). No ESM line: TI's
 * appendix (001/002 interrupt sheets) lists none for either aggregator.
 * The MCU SA3_SS0's DMSS aggregator (0x43702000, the same address as
 * WKUP_SMS0_TIFS_DMSS_HSM_ECC) is the SMS's own and not made.
 * Module reset (TRM 5.3.2 Table 5-28): MAIN_PSC_0's
 * psc_mod_mnlp_saul_rst_mod_g_rst_n is MAIN_SA2_UL_0's rst_mod_g_rst_n:
 * the PSC's "lpsc-rst" pulse of LPSC 32 (LPSC_SAUL, Table 5-11) resets
 * the main SA2UL and its TRNG. MCU_SA3SS_0's module reset comes from
 * WKUP_PSC_0's always-on LPSC 0, which software cannot cycle: not wired.
 * HW-VERIFY(sa2ul): SA2_UL0's module reset (PSC0 LPSC 32 through SwRstDisable or SyncReset) also resets its EIP-76 TRNG (0x04E10000) and leaves its ECC aggregator (0x02A23000) as it was; TI: TRM 5.3.2 Table 5-28 gives one module reset, "Main SA2_UL Module Reset", to MAIN_SA2_UL_0 and does not list its sub-blocks or the aggregator (whose clock is separate in 5.4.3, MAIN_SA2_UL_ECC_AGGR_0 ECC_CLK); check: on an EVM (U-Boot), power SA2UL0 on (PSC0 0x00400A80 = 3, PTCMD 0x00400120 = 1), write 0x04E10014 = 0x400 and 0x02A23080 = 1, cycle LPSC 32 through SwRstDisable (0x00400A80 = 0, GO, then 3, GO) and read 0x04E10014 (0 expected by the model) and 0x02A23080 (1 expected by the model)
 */
static void ti_j784s4_sa2ul_lpsc_rst(void *opaque, int line, int level)
{
    if (level) {
        device_cold_reset(DEVICE(opaque));
    }
}

/*
 * HW-VERIFY(eccaggr): the SA2_UL0 (0x02A23000) and MCU_SA3_SS0 SA_UL (0x4070C000) ECC aggregators read ECC_REV 66A02A01h and ECC_AGGR_STAT NUM_RAMS 12 (0Ch), and raise no ESM event; TI: appendix sheet 9 lists RAM IDs 0-11 for each, the register workbook has no sheet for them (no REV reset) and the appendix interrupt sheets give them no ESM input; check: on an EVM with SA2UL0 powered (TISCI device 369 on), read 0x02A23000 and 0x02A2300C, and 0x4070C000 and 0x4070C00C (U-Boot md.l): REV and bits 10:0 of STAT; then SEC_ENABLE_SET_REG0 (0x02A23080) = 1h, ECC_VECTOR (0x02A23008) = 0 (RAM 0), the wrapper's ECC_CTRL (0x02A23014) = 18Fh (its reset 187h with FORCE_SEC), SEC_STATUS_REG0 (0x02A23040) bit 0 set, and no new raw event in ESM0 (0x00700000) is what the model gives
 */
static bool ti_j784s4_realize_sa2ul(TIJ784S4State *s, Error **errp)
{
    static const struct {
        const char *name;
        hwaddr addr;
    } sa2ul[] = {
        { "mcu-sa3ul", J784S4_MCU_SA3UL },
        { "main-sa2ul", J784S4_MAIN_SA2UL },
    }, ecc[] = {
        { "sa2_ul0_ecc_aggr", 0x02a23000ULL },
        { "mcu_sa3_ss0_sa_ul_ecc_aggr", 0x4070c000ULL },
    };
    DeviceState *d;

    for (int i = 0; i < ARRAY_SIZE(sa2ul); i++) {
        d = qdev_new(TYPE_TI_SA2UL);
        object_property_add_child(OBJECT(s), sa2ul[i].name, OBJECT(d));
        if (sa2ul[i].addr == J784S4_MAIN_SA2UL) {
            /* the data path: PSI-L threads 0xca40-0xca47/0x4a40-0x4a4f */
            object_property_set_link(OBJECT(d), "udmap",
                                     OBJECT(&s->main_udmap), &error_abort);
        }
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
            return false;
        }
        sysbus_mmio_map(SYS_BUS_DEVICE(d), 0, sa2ul[i].addr);
    }
    /* d: the main SA2UL, last made */
    if (!ti_j784s4_irq_add_sink(s, DEVICE(&s->main_psc), "lpsc-rst",
                                J784S4_SA2UL_LPSC,
                                qemu_allocate_irq(ti_j784s4_sa2ul_lpsc_rst,
                                                  d, 0),
                                "sa2ul-lpsc-rst", errp)) {
        return false;
    }
    /* HW-VERIFY(sa2ul): the main SA2UL's TRNG (0x04E10000) gives READY and data whenever its CONTROL.ENABLE_TRNG is set, whether or not SA2UL ENGINE_ENABLE_CONTROL.TRNG_EN (0x04E01000 bit 3) is (the model does not tie the two, nor the MCU SA3UL's TRNG to its TRNG_EN); TI: silent (no SA2UL register text; TI's Linux sa2ul.c sets TRNG_EN before it populates rng@4e10000, OP-TEE's plat-k3 sa2ul.c sets the MCU SA3UL's before its TRNG init, so neither shows the hardware's rule); check: on an EVM under TI's SDK Linux with the sa2ul driver probed, devmem2 0x4e01000 w 0xa83 (TRNG_EN clear), then devmem2 0x4e10010 a few times and head -c 16 /dev/hwrng: READY (bit 0) and data still coming means the model is right; write 0xa8b back afterwards */
    d = qdev_new(TYPE_TI_SA2UL_TRNG);
    object_property_add_child(OBJECT(s), "main-sa2ul-trng", OBJECT(d));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
        return false;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(d), 0, J784S4_MAIN_SA2UL_TRNG);
    if (!ti_j784s4_irq_add_sink(s, DEVICE(&s->main_psc), "lpsc-rst",
                                J784S4_SA2UL_LPSC,
                                qemu_allocate_irq(ti_j784s4_sa2ul_lpsc_rst,
                                                  d, 0),
                                "sa2ul-trng-lpsc-rst", errp)) {
        return false;
    }
    for (int i = 0; i < ARRAY_SIZE(ecc); i++) {
        if (!j784s4_safety_one(s, TYPE_TI_K3_ECC_AGGR, ecc[i].name,
                               ecc[i].addr, 1, 0, 12, errp)) {
            return false;
        }
    }
    return true;
}

static bool ti_j784s4_realize_safety(TIJ784S4State *s, Error **errp)
{
    char name[16];

    for (int i = 0; i < ARRAY_SIZE(j784s4_pbist); i++) {
        if (!j784s4_safety_one(s, TYPE_TI_K3_PBIST, j784s4_pbist[i].name,
                               j784s4_pbist[i].addr, 0, 0, 0, errp)) {
            return false;
        }
    }
    /* HW-VERIFY(safety): the MCU LBIST block (MCU_CTRL_MMR0 + C000h = 0x40F0C000) reads MCU_LBIST_MISR (0x40F0C01C) = 0 and MCU_LBIST_STAT (0x40F0C018) BIST_DONE = 0 after boot, also when the hardware POST ran the MCU LBIST (its result shows only in WKUP POST_STAT); TI: not established in this pass (the address and the POST use are from TI U-Boot k3_j784s4_bist_static_data.h; sheet 76 has MCU_LBIST_CTRL; the TRM gives no expected MISR for the MCU instance); check: on a board strapped for a POST with MCU LBIST (MCU_BOOTMODE[9:8]) read md.l 0x40f0c000 8 in U-Boot and WKUP POST_STAT (md.l 0x4300c2c0 1): STAT bit 31 = 0 and MISR = 0 mean the model is right; note the real values otherwise */
    /*
     * LBIST register blocks inside MCU CTRL_MMR0 and CTRL_MMR0 (partition
     * 3): served through their CTRL_MMR, so partition 3's kick lock (TRM
     * SPRUJ52E 5.1.2.3), its Proxy1 addresses and claims (5.1.2.4) and
     * the fault capture apply to them as to the CTRL_MMR's own registers.
     */
    if (!j784s4_lbist_one(s, "mcu_lbist", TI_K3_CTRLMMR(s->mcu_ctrlmmr),
                          0xc000, 0, errp)) {
        return false;
    }
    for (int i = 0; i < ARRAY_SIZE(j784s4_lbist); i++) {
        if (!j784s4_lbist_one(s, j784s4_lbist[i].name,
                              TI_K3_CTRLMMR(s->main_ctrlmmr),
                              j784s4_lbist[i].off, j784s4_lbist[i].misr,
                              errp)) {
            return false;
        }
    }
    for (int i = 0; i < 10; i++) {
        snprintf(name, sizeof(name), "dcc%d", i);
        if (!j784s4_safety_one(s, TYPE_TI_K3_DCC, name, 0x00800000 + i * 0x4000,
                               0, 0, 0, errp)) {
            return false;
        }
        j784s4_dcc_clk_connect(s, name, i);
    }
    for (int i = 0; i < 3; i++) {
        snprintf(name, sizeof(name), "mcu_dcc%d", i);
        if (!j784s4_safety_one(s, TYPE_TI_K3_DCC, name,
                               0x40100000 + i * 0x10000, 0, 0, 0, errp)) {
            return false;
        }
        j784s4_dcc_clk_connect(s, name, 10 + i);
    }
    if (!j784s4_safety_one(s, TYPE_TI_K3_MCRC, "navss0_mcrc0", 0x31f70000, 0,
                           0, 0, errp) ||
        !j784s4_safety_one(s, TYPE_TI_K3_MCRC, "mcu_navss0_mcrc0", 0x2a264000,
                           0, 0, 0, errp)) {
        return false;
    }
    /*
     * NAVSS0_MCRC_0's alias windows: NAVSS0_VIRT_ALIAS_0..15_MCRC0_S_CFG_
     * MCRC64 at 0x4B01F70000 + 0x10000000 n and NAVSS0_ALIAS64K_MCRC0_S_
     * CFG_MCRC64 at 0x4A1F700000, 64 KB (TRM 2.1 memory map; workbook
     * sheet 183, the VIRT_ALIAS_15 window, has sheet 182's offsets and
     * resets; hw/arm/ti-j784s4-navss-alias.c).
     * HW-VERIFY(safety): the NAVSS0_MCRC_0 VIRT_ALIAS_n and ALIAS64K windows are the same MCRC (one set of channels, signatures and counters) as 0x31F70000, and its firewall 4707 is not applied to the alias windows in the model; TI: TRM 2.1 and sheet 183 list the windows with sheet 182's registers and resets, silent on shared state and on which firewall covers them; check: on a board write MCRC_BUS_SEL 0x4BF1F70140 = 0 and read 0x31F70140: 0 (reset 7) means the model is right
     */
    {
        MemoryRegion *mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(
            object_resolve_path_component(OBJECT(s), "navss0_mcrc0")), 0);

        ti_j784s4_navss_virt_alias(s, mr, 0x31f70000, "navss0_mcrc0");
        ti_j784s4_navss_alias64k(OBJECT(s), get_system_memory(), mr,
                                 0x4a1f700000ULL, 64 * KiB, "navss0_mcrc0");
    }
    for (int i = 0; i < ARRAY_SIZE(j784s4_ecc_aggr); i++) {
        int core = j784s4_ecc_aggr[i].core;
        g_autofree char *ebn = NULL;
        J784S4R5EccCtx *x;
        Object *eb, *agg;

        if (!j784s4_safety_one(s, TYPE_TI_K3_ECC_AGGR, j784s4_ecc_aggr[i].name,
                               j784s4_ecc_aggr[i].addr, 0, 0,
                               j784s4_ecc_aggr[i].num_rams, errp)) {
            return false;
        }
        agg = object_resolve_path_component(OBJECT(s),
                                            j784s4_ecc_aggr[i].name);
        /*
         * Its corrected / uncorrected outputs: sysbus IRQs 0/1 are the
         * levels (MCU domain, MCU_ESM0 level events), 2/3 the pulses
         * (MAIN R5FSS0-2, ESM0 pulse events)
         */
        for (int k = 0; k < 2; k++) {
            bool mcu = core < 2;

            sysbus_connect_irq(SYS_BUS_DEVICE(agg), mcu ? k : 2 + k,
                qdev_get_gpio_in(s->esm[mcu ? TI_J784S4_ESM_MCU
                                            : TI_J784S4_ESM_MAIN],
                                 j784s4_ecc_aggr[i].ev + k));
        }
        if (core < 0) {
            /*
             * MCU_MSRAM_1MB0: endpoint 0 is the RAM's ECC wrapper
             * (appendix sheet 9, "Accessible Mem" yes)
             */
            ti_k3_ecc_aggr_set_ram(TI_K3_SAFETY(agg), 0, &s->mcu_sram);
            continue;
        }
        /* the cluster's EVNT_BUS, made by ti_j784s4_realize_esm() */
        ebn = core < 2 ? g_strdup("mcu_r5fss0_evntbus")
                       : g_strdup_printf("r5fss%d_evntbus", core / 2 - 1);
        eb = object_resolve_path_component(OBJECT(s), ebn);
        assert(eb && agg);
        x = g_new0(J784S4R5EccCtx, 1);  /* lives as long as the SoC */
        x->s = s;
        x->core = core;
        x->evntbus = DEVICE(eb);
        ti_k3_ecc_aggr_set_inject(TI_K3_SAFETY(agg), j784s4_r5_ecc_inject, x);
        x->aggr = TI_K3_SAFETY(agg);
        if (core < s->r5f_num) {
            ti_k3_vim_set_ecc_report(&s->r5[core].vim,
                                     j784s4_r5_vim_ecc_report, x);
        }
    }
    /*
     * CSI_RX_IF0-2_ECC_AGGR_CFG (TRM Table 2-1: 0x02A30000 + n * 0x1000,
     * 1 KB; workbook sheet 74 region ecc_aggr: REV 66A02A01h, STAT
     * NUM_RAMS 8, the 8 RAMs of appendix sheet 9). Its corrected and
     * uncorrected levels are the module's CSI_RX_IFn_CORR_LEVEL_OUT_0 /
     * UNCORR_LEVEL_OUT_0, to ESM0 206 + 2n / 207 + 2n (appendix
     * 002-interrupts-outputs.csv lines 946, 977 for n = 0).
     */
    for (int i = 0; i < 3; i++) {
        g_autofree char *cn = g_strdup_printf("csi_rx_if%d_ecc_aggr", i);
        Object *agg;

        if (!j784s4_safety_one(s, TYPE_TI_K3_ECC_AGGR, cn,
                               0x02a30000 + i * 0x1000, 0, 0, 8, errp)) {
            return false;
        }
        agg = object_resolve_path_component(OBJECT(s), cn);
        for (int k = 0; k < 2; k++) {
            sysbus_connect_irq(SYS_BUS_DEVICE(agg), k,
                               qdev_get_gpio_in(s->esm[TI_J784S4_ESM_MAIN],
                                                206 + 2 * i + k));
        }
    }
    /* the other ECC aggregators of TI's register workbook */
    for (unsigned i = 0; i < ti_k3_ecc_aggr_info_num; i++) {
        const TIK3EccAggrInfo *e = &ti_k3_ecc_aggr_info[i];
        DeviceState *d = qdev_new(TYPE_TI_K3_ECC_AGGR);

        object_property_add_child(OBJECT(s), e->name, OBJECT(d));
        qdev_prop_set_int32(d, "ecc-info", i);
        qdev_prop_set_string(d, "ecc-endpoints", e->name);
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
            return false;
        }
        memory_region_add_subregion(get_system_memory(), e->addr,
                                    sysbus_mmio_get_region(SYS_BUS_DEVICE(d),
                                                           0));
        /*
         * NAVSS0_VIRT_ALIAS_0..15_VIRTSS_ECCAGGR_CFG, 1 KB at 0x4B01002000
         * + 0x10000000 n (TRM 2.1 memory map; workbook sheet 215
         * NAVSS_VIRTSS_ECC_AGGR_0_VIRT_ALIAS_n_* rows, the same registers
         * and resets as the 0x31002000 window): aliases of the aggregator.
         * HW-VERIFY(safety): the 16 NAVSS0_VIRT_ALIAS_n_VIRTSS_ECCAGGR_CFG windows are the same NAVSS0_VIRTSS_ECC_AGGR_0 registers as 0x31002000 (a write through one is seen in all), with no isolation between them; TI: TRM 2.1 memory map and sheet 215 list the windows with the physical one's registers and resets, silent on whether they are one register set; check: write SEC_ENABLE_SET_REG0 0x4B01002080 = 1h, read 0x31002080 and 0x4BF1002080 (1h in both expected by the model), clear it with 0x310020C0 = 1h
         */
        if (!strcmp(e->name, "navss0_virtss_ecc_aggr_0")) {
            ti_j784s4_navss_virt_alias(s, sysbus_mmio_get_region(
                                           SYS_BUS_DEVICE(d), 0),
                                       e->addr, e->name);
        }
    }
    /* the NAVSS aggregators without a workbook sheet */
    for (int i = 0; i < ARRAY_SIZE(j784s4_navss_ecc_aggr); i++) {
        DeviceState *d = qdev_new(TYPE_TI_K3_ECC_AGGR);
        MemoryRegion *mr;

        object_property_add_child(OBJECT(s), j784s4_navss_ecc_aggr[i].name,
                                  OBJECT(d));
        qdev_prop_set_uint32(d, "num-rams", j784s4_navss_ecc_aggr[i].num_rams);
        qdev_prop_set_uint32(d, "rev", j784s4_navss_ecc_aggr[i].rev);
        qdev_prop_set_string(d, "ecc-endpoints",
                             j784s4_navss_ecc_aggr[i].name);
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
            return false;
        }
        mr = sysbus_mmio_get_region(SYS_BUS_DEVICE(d), 0);
        /* above the TRM map's placeholders */
        memory_region_add_subregion_overlap(get_system_memory(),
                                            j784s4_navss_ecc_aggr[i].addr,
                                            mr, 1);
        if (j784s4_navss_ecc_aggr[i].virt_alias) {
            ti_j784s4_navss_virt_alias(s, mr, j784s4_navss_ecc_aggr[i].addr,
                                       j784s4_navss_ecc_aggr[i].name);
        }
        for (int k = 0; k < 2; k++) {
            sysbus_connect_irq(SYS_BUS_DEVICE(d), k,
                               qdev_get_gpio_in(
                                   s->esm[j784s4_navss_ecc_aggr[i].esm],
                                   j784s4_navss_ecc_aggr[i].ev[k]));
        }
        /*
         * NAVSS0_MSRAM_0 behind its ECC wrapper: appendix sheet 9,
         * NAVSS0_NAVSS512J7AM_UDMASS_UDMASS_ECCAGGR0 RAM ID 78
         * NAVSS512J7AM_UDMASS_MSRAM0_ECC0 (ECC wrapper, inject with error
         * capture, row 128 bits, 64 KB): a forced error is seen on the
         * next access of the armed row (TRM 12.10.6.2.7.4.3), as for
         * MSRAM_512K0-2. RAM ID 79 (its EDC_CTRL_0) is an interconnect
         * endpoint injected by its own checkers.
         */
        if (!strcmp(j784s4_navss_ecc_aggr[i].name,
                    "navss0_udmass_ecc_aggr_0")) {
            ti_k3_ecc_aggr_set_ram(TI_K3_SAFETY(d), 78, &s->navss_msram);
        }
    }
    if (!ti_j784s4_periph_ecc(s, errp) || !ti_j784s4_pdma_ecc(s, errp)) {
        return false;
    }
    /* the CPSW ECC aggregators */
    for (int i = 0; i < ARRAY_SIZE(j784s4_cpsw_ecc_aggr); i++) {
        DeviceState *d = qdev_new(TYPE_TI_K3_ECC_AGGR);

        object_property_add_child(OBJECT(s), j784s4_cpsw_ecc_aggr[i].name,
                                  OBJECT(d));
        qdev_prop_set_uint32(d, "num-rams", 0x14);
        qdev_prop_set_uint32(d, "rev", j784s4_cpsw_ecc_aggr[i].rev);
        qdev_prop_set_string(d, "ecc-endpoints",
                             j784s4_cpsw_ecc_aggr[i].name);
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
            return false;
        }
        memory_region_add_subregion(get_system_memory(),
                                    j784s4_cpsw_ecc_aggr[i].addr,
                                    sysbus_mmio_get_region(
                                        SYS_BUS_DEVICE(d), 0));
        for (int k = 0; k < 2; k++) {
            sysbus_connect_irq(SYS_BUS_DEVICE(d), k,
                               qdev_get_gpio_in(
                                   s->esm[j784s4_cpsw_ecc_aggr[i].esm],
                                   j784s4_cpsw_ecc_aggr[i].ev[k]));
        }
    }
    for (int i = 0; i < ARRAY_SIZE(j784s4_csi_ecc_aggr); i++) {
        DeviceState *d;

        /* made already (the CSI area's wiring): one instance only */
        if (object_resolve_path_component(OBJECT(s),
                                          j784s4_csi_ecc_aggr[i].name)) {
            continue;
        }
        d = qdev_new(TYPE_TI_K3_ECC_AGGR);
        object_property_add_child(OBJECT(s), j784s4_csi_ecc_aggr[i].name,
                                  OBJECT(d));
        qdev_prop_set_uint32(d, "num-rams", 8);
        qdev_prop_set_uint32(d, "rev", 0x66a02a01);
        qdev_prop_set_string(d, "ecc-endpoints", j784s4_csi_ecc_aggr[i].name);
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
            return false;
        }
        memory_region_add_subregion(get_system_memory(),
                                    j784s4_csi_ecc_aggr[i].addr,
                                    sysbus_mmio_get_region(
                                        SYS_BUS_DEVICE(d), 0));
        /* appendix 002-interrupts-outputs.csv: CSI_RX_IFn ECC corrected /
         * uncorrected level -> ESM0 206 + 2n / 207 + 2n */
        for (int k = 0; k < 2; k++) {
            sysbus_connect_irq(SYS_BUS_DEVICE(d), k,
                               qdev_get_gpio_in(s->esm[TI_J784S4_ESM_MAIN],
                                                206 + 2 * i + k));
        }
    }
    for (int i = 0; i < ARRAY_SIZE(j784s4_lbist_irq); i++) {
        if (!j784s4_safety_to_mcu_vims(s, j784s4_lbist_irq[i].name, 0,
                                       j784s4_lbist_irq[i].vim, errp)) {
            return false;
        }
    }
    return ti_j784s4_vtm_ecc(s, errp) && ti_j784s4_safety_irqs(s, errp);
}

/*
 * The PLLs' lock-loss lines (appendix interrupt inputs: MCU_ESM0 level
 * events 0-2 MCU_PLLFRACF2_SSMOD_16FFT0-2_LOCKLOSS, ESM0 level event n
 * PLLFRACF2_SSMOD_16FFTn_LOCKLOSS for MAIN PLL n = 0-9, 12, 14, 16, 17,
 * 19, 25-28: the event number is the PLL's).
 */
static void j784s4_pll_esm_connect(TIJ784S4State *s)
{
    for (int d = 0; d < 2; d++) {
        TIK3PllState *p = d ? &s->main_pll : &s->mcu_pll;
        DeviceState *esm = s->esm[d ? TI_J784S4_ESM_MAIN : TI_J784S4_ESM_MCU];

        for (unsigned n = 0; n < p->num_cfg && n < TI_K3_PLL_MAX; n++) {
            if (p->cfg[n]) {
                qdev_connect_gpio_out_named(DEVICE(p), "lockloss", n,
                                            qdev_get_gpio_in(esm, n));
            }
        }
    }
    j784s4_pll_lock_update(s);
}

/*
 * The compute cluster's FFI timeout gaskets (DMSC_BOOT PM_FFI_CONFIGn,
 * PM_FFI_DRUk_CONFIG; ti-j7-cc-boot.c "ffi-timed-out") to ESM0: the
 * appendix's interrupt inputs sheet, ESM0_ESM_LVL_EVENT_IN_253/254
 * (COMPUTE_CLUSTER0_COMMON_0_GSKT_CPU0/1_IF_TIMED_OUT_OUT_0), 257-260
 * (GSKT_CPU4-7), 261 (GSKT_DRU), 360-363 (GSKT_DRU4-7). Ports 2, 3 and
 * DRU1-3, DRU8, DRU9 have no event (no such master on the J784S4).
 */
static const struct {
    uint8_t line;
    uint16_t esm;
} j784s4_cc_ffi_esm[] = {
    { 0, 253 }, { 1, 254 }, { 4, 257 }, { 5, 258 }, { 6, 259 }, { 7, 260 },
    { TI_J7_CC_BOOT_FFI_DRU0 + 0, 261 }, { TI_J7_CC_BOOT_FFI_DRU0 + 4, 360 },
    { TI_J7_CC_BOOT_FFI_DRU0 + 5, 361 }, { TI_J7_CC_BOOT_FFI_DRU0 + 6, 362 },
    { TI_J7_CC_BOOT_FFI_DRU0 + 7, 363 },
};

static void ti_j784s4_cc_ffi_links(TIJ784S4State *s)
{
    DeviceState *esm = s->esm[TI_J784S4_ESM_MAIN];

    for (size_t i = 0; i < ARRAY_SIZE(j784s4_cc_ffi_esm); i++) {
        qdev_connect_gpio_out_named(DEVICE(&s->cc_boot), "ffi-timed-out",
                                    j784s4_cc_ffi_esm[i].line,
                                    qdev_get_gpio_in(esm,
                                                     j784s4_cc_ffi_esm[i].esm));
    }
}

static bool ti_j784s4_realize_esm(TIJ784S4State *s, Error **errp)
{
    int mcu_cores = MIN(s->r5f_num, 2);

    for (int i = 0; i < 3; i++) {
        DeviceState *d = qdev_new(TYPE_TI_K3_ESM);

        qdev_prop_set_uint32(d, "pid", j784s4_esm[i].pid);
        qdev_prop_set_uint8(d, "groups", j784s4_esm[i].groups);
        qdev_prop_set_uint8(d, "pulse-groups", j784s4_esm[i].pulse_groups);
        /*
         * ESM_FICLK (TRM SPRUJ52E 5.4.3, l.251/526/1663 of the clocking
         * chapter): WKUP_ESM0, MCU_ESM0 MCU_SYSCLK0 / 6 (167 MHz), ESM0
         * MAIN_SYSCLK0 / 4 (125 MHz). MCU_ESM0 has no PWM registers and
         * no PIN_CTRL PWM_EN (sheet 116; TRM 5.5.14.1).
         */
        qdev_prop_set_uint32(d, "clock-hz", i == TI_J784S4_ESM_MAIN ?
                             125000000 : 166666667);
        qdev_prop_set_bit(d, "pwm", i != TI_J784S4_ESM_MCU);
        object_property_add_child(OBJECT(s), j784s4_esm[i].name, OBJECT(d));
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
            return false;
        }
        s->esm[i] = d;
        if (i == TI_J784S4_ESM_WKUP) {
            /* the POK PRGs resume their updates when an event is cleared */
            ti_k3_esm_set_clear_notify(TI_K3_ESM(d), ti_j784s4_pok_esm_cleared,
                                       s);
        }
        memory_region_add_subregion(get_system_memory(), j784s4_esm[i].base,
                                    sysbus_mmio_get_region(SYS_BUS_DEVICE(d),
                                                           0));
        for (int o = 0; o < TI_K3_ESM_IRQ_NUM; o++) {
            int spi = j784s4_esm[i].spi[o];
            int n = (spi >= 0) + s->r5f_num, k = 0;
            g_autofree char *sn = NULL;
            DeviceState *split;

            if (!n) {
                continue;
            }
            sn = g_strdup_printf("%s-irq%d-split", j784s4_esm[i].name, o);
            split = qdev_new(TYPE_SPLIT_IRQ);
            object_property_add_child(OBJECT(s), sn, OBJECT(split));
            qdev_prop_set_uint16(split, "num-lines", n);
            if (!qdev_realize_and_unref(split, NULL, errp)) {
                return false;
            }
            sysbus_connect_irq(SYS_BUS_DEVICE(d), o,
                               qdev_get_gpio_in(split, 0));
            if (spi >= 0) {
                qdev_connect_gpio_out(split, k++,
                                      qdev_get_gpio_in(DEVICE(&s->gic), spi));
            }
            for (int c = 0; c < s->r5f_num; c++) {
                int in = c < mcu_cores ? j784s4_esm[i].vim[o]
                                       : j784s4_esm[i].main_vim[o];

                qdev_connect_gpio_out(split, k++,
                                      qdev_get_gpio_in(DEVICE(&s->r5[c].vim),
                                                       in));
            }
        }
    }

    qdev_init_gpio_out_named(DEVICE(s), &s->soc_safety_errorn,
                             TI_J784S4_SOC_SAFETY_ERRORN, 1);
    qdev_init_gpio_out_named(DEVICE(s), &s->mcu_safety_errorn,
                             TI_J784S4_MCU_SAFETY_ERRORN, 1);
    qdev_init_gpio_out_named(DEVICE(s), s->resetstatz, TI_J784S4_RESETSTATZ,
                             ARRAY_SIZE(s->resetstatz));
    qdev_init_gpio_out_named(DEVICE(s), &s->pmic_power_en1,
                             TI_J784S4_PMIC_POWER_EN1, 1);
    qdev_connect_gpio_out_named(s->esm[TI_J784S4_ESM_MAIN], TI_K3_ESM_NERROR,
        0, qemu_allocate_irq(ti_j784s4_esm0_nerror, s, 0));
    qdev_connect_gpio_out_named(s->esm[TI_J784S4_ESM_MCU], TI_K3_ESM_NERROR,
        0, qemu_allocate_irq(ti_j784s4_mcu_esm_nerror, s, 0));
    qdev_connect_gpio_out_named(s->esm[TI_J784S4_ESM_WKUP], TI_K3_ESM_NERROR,
        0, qemu_allocate_irq(ti_j784s4_wkup_esm_nerror, s, 0));
    j784s4_pll_esm_connect(s);

    s->mcu_ccmr5 = qdev_new(TYPE_TI_K3_CCMR5);
    object_property_add_child(OBJECT(s), "mcu_r5fss0_ccmr5",
                              OBJECT(s->mcu_ccmr5));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(s->mcu_ccmr5), errp)) {
        return false;
    }
    memory_region_add_subregion(get_system_memory(), J784S4_MCU_CCMR5_BASE,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(s->mcu_ccmr5), 0));
    for (int o = 0; o < TI_K3_CCMR5_IRQ_NUM; o++) {
        sysbus_connect_irq(SYS_BUS_DEVICE(s->mcu_ccmr5), o,
                           qdev_get_gpio_in(s->esm[TI_J784S4_ESM_MCU],
                                            j784s4_ccmr5_event[o]));
    }

    for (int c = 0; c < 4; c++) {
        DeviceState *esm = s->esm[c ? TI_J784S4_ESM_MAIN : TI_J784S4_ESM_MCU];
        DeviceState *d;
        g_autofree char *name = NULL;

        if (c) {    /* R5FSS0-2's CCMR5, as MCU_R5FSS0's above */
            d = qdev_new(TYPE_TI_K3_CCMR5);
            name = g_strdup_printf("r5fss%d_ccmr5", c - 1);
            object_property_add_child(OBJECT(s), name, OBJECT(d));
            if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
                return false;
            }
            memory_region_add_subregion(get_system_memory(),
                j784s4_r5fss_common[c].ccmr5,
                sysbus_mmio_get_region(SYS_BUS_DEVICE(d), 0));
            for (int o = 0; o < TI_K3_CCMR5_IRQ_NUM; o++) {
                sysbus_connect_irq(SYS_BUS_DEVICE(d), o,
                    qdev_get_gpio_in(esm, j784s4_r5fss_common[c].ccmr5_event[o]));
            }
            g_free(name);
        }
        d = qdev_new(TYPE_TI_K3_R5FSS_EVNTBUS);
        name = c ? g_strdup_printf("r5fss%d_evntbus", c - 1)
                 : g_strdup("mcu_r5fss0_evntbus");
        object_property_add_child(OBJECT(s), name, OBJECT(d));
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
            return false;
        }
        memory_region_add_subregion(get_system_memory(),
            j784s4_r5fss_common[c].evntbus,
            sysbus_mmio_get_region(SYS_BUS_DEVICE(d), 0));
        for (int o = 0; o < TI_K3_R5FSS_EVNTBUS_IRQ_NUM; o++) {
            sysbus_connect_irq(SYS_BUS_DEVICE(d), o,
                qdev_get_gpio_in(esm, j784s4_r5fss_common[c].eb_event[o]));
        }
        qdev_connect_gpio_out_named(d, TI_K3_R5FSS_EVNTBUS_COMBINE_DIS, 0,
            qdev_get_gpio_in_named(DEVICE(s), "r5-combine-tcm-disable", c));
    }

    /* The RATs' exception interrupts, for the cores that exist. */
    for (int i = 0; i < s->r5f_num; i++) {
        int c = i / 2, k = i & 1;
        DeviceState *esm = s->esm[c ? TI_J784S4_ESM_MAIN : TI_J784S4_ESM_MCU];
        int sib = i ^ 1;
        int n = 2 + (sib < s->r5f_num);
        DeviceState *split = qdev_new(TYPE_SPLIT_IRQ);
        g_autofree char *name = g_strdup_printf("%s-rat-exp-split",
                                                j784s4_r5_info[i].name);

        object_property_add_child(OBJECT(s), name, OBJECT(split));
        qdev_prop_set_uint16(split, "num-lines", n);
        if (!qdev_realize_and_unref(split, NULL, errp)) {
            return false;
        }
        sysbus_connect_irq(SYS_BUS_DEVICE(&s->r5[i].rat), 0,
                           qdev_get_gpio_in(split, 0));
        qdev_connect_gpio_out(split, 0,
            qdev_get_gpio_in(esm, j784s4_r5fss_common[c].rat_event[k]));
        qdev_connect_gpio_out(split, 1,
            qdev_get_gpio_in(DEVICE(&s->r5[i].vim),
                             j784s4_r5fss_common[c].rat_vim + k));
        if (n == 3) {
            qdev_connect_gpio_out(split, 2,
                qdev_get_gpio_in(DEVICE(&s->r5[sib].vim),
                                 j784s4_r5fss_common[c].rat_vim + k));
        }
    }
    ti_j784s4_cc_ffi_links(s);
    return true;
}

/*
 * OSPI: ospi0 and ospi1 as QEMU's Versal Cadence OSPI model (the same
 * Cadence IP; all TRM reset values match but MODULE_ID), with TI's 4 GiB
 * data windows, direct access on from reset (TI has no Versal mux line),
 * the indirect trigger range (TI's dtb: offset 0, 16 bytes by the
 * driver's setting) taking accesses only during an indirect transfer,
 * dummy cycles sent to the flash, and MODULE_ID 0x03000300 (SPRUJ52E
 * register spreadsheet). Its SSI bus is
 * "spi0"; the machine puts the flashes on chip select 0. The FSS
 * (0x47000000) and the OSPI global control (0x47044000) stay
 * unimplemented.
 */
static const struct {
    const char *name;
    hwaddr base, data;
    int spi;
} j784s4_ospi[TI_J784S4_OSPI_NUM] = {
    { "ospi0", 0x47040000, 0x500000000ULL, 840 },
    { "ospi1", 0x47050000, 0x700000000ULL, 841 },
};

/*
 * The FSS around the two controllers (ti-k3-fss; TRM SPRUJ52E 12.3.1,
 * Table 12-208, sheets 118 and 119): fss_genregs at 0x47000000,
 * MCU_FSS0_FSAS_0's fss_fsas_genregs at 0x47010000, boot space (region 1)
 * of FSS0 at 0x50000000 and of FSS1 at 0x58000000, external memory space
 * (region 0) at 0x4_0000_0000 and 0x6_0000_0000; region 3 is each
 * controller's own data window (j784s4_ospi[].data). The interrupt
 * appendix: fss_genregs' ECC error interrupt is MCU_ESM0's level event 30
 * (MCU_FSS0_MISC_0_ECC_INTR_ERR_PEND_OUT_0); the FSAS's
 * (MCU_FSS0_FSAS_0_ECC_INTR_ERR_PEND_OUT_0) is GIC500SS_SPI_IN_876 (QEMU
 * GIC input 844, the SPI_IN number less 32 as for the CBASS errors above),
 * MCU_ESM0 level event 31, VIM input 28 of the MCU R5FSS0 cores and 474 of
 * the MAIN R5FSSn cores (the C7x CLEC input 876 is left out: no C7x).
 * The FSAS's OTFA registers (fss_fsas_otfa_regs, 0x47020000) are the same
 * device's; its MCU_FSS0_FSAS_0_OTFA_INTR_ERR_PEND_OUT_0 is GIC500SS_SPI_IN_875,
 * VIM input 27 of the MCU R5FSS0 cores and 473 of the MAIN R5FSSn cores
 * (CLEC input 875 left out, as above). The
 * boot block comes from the MCU CTRL_MMR's MCU_FSS_CTRL (0x40a0).
 * The HyperBus controller (ti-k3-hbmc, "mcu_fss0_hbmc"; TRM 12.3.3, sheet
 * 120 hyperbus_core at 0x47034000): FSS0's other path. Its data port lies
 * over OSPI0's window at 0x5_0000_0000 (region 3), enabled by the FSS
 * while SYSCONFIG HB_OSPI is 1; regions 0 and 1 reach it through the FSS.
 * TI's J784S4 EVM has no HyperBus memory (its device tree has no HBMC
 * node): the controller's "hyperram-size" stays 0 unless set (-global
 * ti-k3-hbmc.hyperram-size=8M puts a HyperRAM on CS0#).
 */
#define J784S4_MCU_ESM_EVENT_FSS_ECC    30
#define J784S4_MCU_ESM_EVENT_FSAS_ECC   31
#define J784S4_GIC_FSAS_ECC             (876 - 32)
#define J784S4_MCU_R5_VIM_FSAS_ECC      28
#define J784S4_MAIN_R5_VIM_FSAS_ECC     474
#define J784S4_GIC_FSAS_OTFA            (875 - 32)
#define J784S4_MCU_R5_VIM_FSAS_OTFA     27
#define J784S4_MAIN_R5_VIM_FSAS_OTFA    473

static bool ti_j784s4_realize_fss(TIJ784S4State *s, Error **errp)
{
    static const hwaddr boot[TI_J784S4_OSPI_NUM] = {
        0x50000000ULL, 0x58000000ULL,
    };
    static const hwaddr ext[TI_J784S4_OSPI_NUM] = {
        0x400000000ULL, 0x600000000ULL,
    };
    MemoryRegion *sysmem = get_system_memory();
    DeviceState *hbmc = qdev_new(TYPE_TI_K3_HBMC);
    DeviceState *d = qdev_new(TYPE_TI_K3_FSS);
    SysBusDevice *sbd = SYS_BUS_DEVICE(d);
    DeviceState *split;
    MemoryRegion *hb_data;
    int k = 0;

    object_property_add_child(OBJECT(s), "mcu_fss0_hbmc", OBJECT(hbmc));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(hbmc), errp)) {
        return false;
    }
    memory_region_add_subregion_overlap(sysmem, 0x47034000ULL,
                                        sysbus_mmio_get_region(
                                            SYS_BUS_DEVICE(hbmc), 0), 1);
    hb_data = sysbus_mmio_get_region(SYS_BUS_DEVICE(hbmc), 1);
    memory_region_set_enabled(hb_data, false);
    memory_region_add_subregion_overlap(sysmem, j784s4_ospi[0].data,
                                        hb_data, 1);

    object_property_set_link(OBJECT(d), "hbmc", OBJECT(hbmc), &error_abort);
    object_property_set_link(OBJECT(d), "ospi0", OBJECT(s->ospi[0]),
                             &error_abort);
    object_property_set_link(OBJECT(d), "ospi1", OBJECT(s->ospi[1]),
                             &error_abort);
    object_property_set_link(OBJECT(d), "ctrlmmr", OBJECT(s->mcu_ctrlmmr),
                             &error_abort);
    /* the data paths' power gate (TRM 12.3.1.4.3; WKUP_PSC0 Table 5-13) */
    object_property_set_link(OBJECT(d), "psc", OBJECT(&s->wkup_psc),
                             &error_abort);
    qdev_prop_set_uint8(d, "psc-gate",
                        s->psc_gate == J784S4_PSC_GATE_ON ? 2 :
                        s->psc_gate == J784S4_PSC_GATE_LOG ? 1 : 0);
    object_property_add_child(OBJECT(s), "mcu_fss0", OBJECT(d));
    if (!sysbus_realize_and_unref(sbd, errp)) {
        return false;
    }
    memory_region_add_subregion_overlap(sysmem, 0x47000000ULL,
                                        sysbus_mmio_get_region(sbd, 0), 1);
    for (int i = 0; i < TI_J784S4_OSPI_NUM; i++) {
        memory_region_add_subregion(sysmem, boot[i],
                                    sysbus_mmio_get_region(sbd, 1 + i));
        memory_region_add_subregion(sysmem, ext[i],
                                    sysbus_mmio_get_region(sbd, 3 + i));
    }
    sysbus_connect_irq(sbd, 0,
                       qdev_get_gpio_in(s->esm[TI_J784S4_ESM_MCU],
                                        J784S4_MCU_ESM_EVENT_FSS_ECC));
    /* the FSAS genregs lie over the placeholder, as fss_genregs */
    memory_region_add_subregion_overlap(sysmem, 0x47010000ULL,
                                        sysbus_mmio_get_region(sbd, 5), 1);
    split = qdev_new(TYPE_SPLIT_IRQ);
    object_property_add_child(OBJECT(s), "mcu_fss0_fsas_ecc-irq-split",
                              OBJECT(split));
    qdev_prop_set_uint16(split, "num-lines", 2 + s->r5f_num);
    if (!qdev_realize_and_unref(split, NULL, errp)) {
        return false;
    }
    sysbus_connect_irq(sbd, 1, qdev_get_gpio_in(split, 0));
    qdev_connect_gpio_out(split, k++,
                          qdev_get_gpio_in(DEVICE(&s->gic),
                                           J784S4_GIC_FSAS_ECC));
    qdev_connect_gpio_out(split, k++,
                          qdev_get_gpio_in(s->esm[TI_J784S4_ESM_MCU],
                                           J784S4_MCU_ESM_EVENT_FSAS_ECC));
    for (int c = 0; c < s->r5f_num; c++) {
        /* cores 0 and 1 are the MCU R5FSS0's (j784s4_r5_info[]) */
        qdev_connect_gpio_out(split, k++,
                              qdev_get_gpio_in(DEVICE(&s->r5[c].vim),
                                               c < 2 ?
                                               J784S4_MCU_R5_VIM_FSAS_ECC :
                                               J784S4_MAIN_R5_VIM_FSAS_ECC));
    }
    /* the OTFA registers and their error line */
    memory_region_add_subregion_overlap(sysmem, 0x47020000ULL,
                                        sysbus_mmio_get_region(sbd, 6), 1);
    split = qdev_new(TYPE_SPLIT_IRQ);
    object_property_add_child(OBJECT(s), "mcu_fss0_fsas_otfa-irq-split",
                              OBJECT(split));
    qdev_prop_set_uint16(split, "num-lines", 1 + s->r5f_num);
    if (!qdev_realize_and_unref(split, NULL, errp)) {
        return false;
    }
    sysbus_connect_irq(sbd, 2, qdev_get_gpio_in(split, 0));
    k = 0;
    qdev_connect_gpio_out(split, k++,
                          qdev_get_gpio_in(DEVICE(&s->gic),
                                           J784S4_GIC_FSAS_OTFA));
    for (int c = 0; c < s->r5f_num; c++) {
        qdev_connect_gpio_out(split, k++,
                              qdev_get_gpio_in(DEVICE(&s->r5[c].vim),
                                               c < 2 ?
                                               J784S4_MCU_R5_VIM_FSAS_OTFA :
                                               J784S4_MAIN_R5_VIM_FSAS_OTFA));
    }
    return true;
}

static bool ti_j784s4_realize_ospi(TIJ784S4State *s, Error **errp)
{
    MemoryRegion *sysmem = get_system_memory();

    for (int i = 0; i < TI_J784S4_OSPI_NUM; i++) {
        DeviceState *d = qdev_new(TYPE_XILINX_VERSAL_OSPI);
        SysBusDevice *sbd = SYS_BUS_DEVICE(d);

        qdev_prop_set_uint64(d, "dac-size", 4 * GiB);
        qdev_prop_set_bit(d, "dac-at-reset", true);
        qdev_prop_set_bit(d, "dac-with-indac", true);
        qdev_prop_set_bit(d, "indac-busy-only", true);
        qdev_prop_set_bit(d, "dummy-cycles", true);
        qdev_prop_set_bit(d, "dual-opcode", true);
        /* TI's PHY DLLs: bypassed and unlocked from reset (sheets 121/122) */
        qdev_prop_set_bit(d, "ti-dll", true);
        /* TI's controller functions (xlnx-versal-ospi.c "TI's controller") */
        qdev_prop_set_bit(d, "ti-k3", true);
        qdev_prop_set_uint32(d, "module-id", 0x03000300);
        /*
         * OSPI_RCLK (TRM 12.3.2.1.3 Table 12-209): the DMSC's
         * MCU_FSS0_OSPI_0/1 OSPI_RCLK_CLK (161/7, 162/7), which follows
         * MCU_OSPIn_CLKSEL CLK_SEL and the MCU PLLs
         */
        qdev_connect_clock_in(d, "rclk",
                              qdev_get_clock_out(DEVICE(&s->dmsc),
                                                 i ? "clk-out-162-7"
                                                   : "clk-out-161-7"));
        object_property_add_child(OBJECT(s), j784s4_ospi[i].name, OBJECT(d));
        if (!sysbus_realize_and_unref(sbd, errp)) {
            return false;
        }
        memory_region_add_subregion(sysmem, j784s4_ospi[i].base,
                                    sysbus_mmio_get_region(sbd, 0));
        memory_region_add_subregion(sysmem, j784s4_ospi[i].data,
                                    sysbus_mmio_get_region(sbd, 1));
        sysbus_connect_irq(sbd, 0, qdev_get_gpio_in(DEVICE(&s->gic),
                                                    j784s4_ospi[i].spi));
        s->ospi[i] = d;
    }
    return ti_j784s4_realize_fss(s, errp);
}

/*
 * main_sdhci0, the EVM's eMMC ("ti,j721e-sdhci-8bit" in TI's dtb: reg
 * 0x4f80000 and SS/PHY 0x4f88000, GIC SPI 3). The
 * host reads 4.10 and its capabilities come from the SS's CTL_CFG_2/3
 * at reset (ti-k3-sdhci-phy, sheet 161's field resets); capareg below
 * only sizes the host's buffer at realize. It was the TRM spreadsheet's
 * reset value 0x980004077CECC460 less
 * what QEMU's 3.00 host rejects or doesn't know: slot type "embedded"
 * (bits 31:30), 64-bit V4 (27), reserved bit 6, ADMA3 (59), VDD2 1.8 V
 * (60) and bit 63. Kept: 8-bit, ADMA2, HS, SDMA, suspend, 1.8 V only,
 * 64-bit V3, async interrupt, SDR50/SDR104/DDR50, base clock 200 MHz.
 * The base clock: the sheet's register reset value has 0xC4 (196 MHz) in
 * bits 15:8, but its own BASE_CLK_FREQ field row (MMCSD0 sheet
 * l.1749) and SS CTL_CFG_2 BASECLKFREQ (l.3561, "the frequency of the
 * xin_clk") both reset to C8h, MMCSD1's value has C8h, and the xin_clk TI's
 * clock tree gives (EMMC0_CLKSEL 0, MAIN PLL0 HSDIV2, TISCI pll_data) is
 * 200 MHz: the field rows win, 200 MHz, which Linux reads (sdhci.c takes
 * max_clk from the capabilities when non-zero).
 * The card is the machine's (-drive if=sd,index=0). "power-without-card"
 * here too: MMCSD0 is an embedded slot (SS CTL_CFG_2 SLOTTYPE resets to
 * 1) and has no SDCD# pin (the pin list has MMC1_SDCD only), so its SD
 * Bus Power never waits for a card; with QEMU's host clearing it, an
 * empty slot (no -drive) cost TI's driver four 1.5 s polls, about 6 s of
 * boot, while commands to the absent card time out at once.
 *
 * main_sdhci1, the EVM's micro SD slot ("ti,j721e-sdhci-4bit": reg
 * 0x4fb0000 and SS/PHY 0x4fb8000, GIC SPI 4, bus-width 4, no cd-gpios,
 * vmmc regulator-sd on exp2 line 2, vqmmc the TLV71033 on main_gpio0
 * line 8). The 4-bit variant has no DLL: the driver writes the SS
 * window's CTL_CFG_2/3, PHY_CTRL1 (IOMUX) and PHY_CTRL4/5 only. capareg
 * is the spreadsheet's 0x180004073DE8C820 less 64-bit V4 (27), ADMA3 (59)
 * and VDD2 1.8 V (60): removable slot, 4-bit, ADMA2, HS, SDMA, suspend,
 * 3.3 V and 1.8 V, 64-bit V3, async interrupt, SDR50/SDR104/DDR50, base
 * clock 200 MHz. QEMU's SD card offers no UHS-I (no S18A in its OCR), so
 * Linux stays at 3.3 V high speed. Card detect is the host's Present
 * State, following whether the machine put a card on the bus
 * (-drive if=sd,index=1). "power-without-card": TI's driver powers the
 * bus once at probe and polls SD Bus Power for 1.5 s; with an empty slot
 * QEMU's host would clear it ("Power on failed").
 */
#define J784S4_SDHCI0_CAPAREG       0x0000040734ECC820ULL
#define J784S4_SDHCI1_CAPAREG       0x0000040735E8C820ULL

static const struct {
    const char *name;
    hwaddr base;
    hwaddr phy_base;
    int spi;
    uint64_t capareg;
    bool power_without_card;
    uint32_t itap_fail_mask;
} ti_j784s4_sdhci[TI_J784S4_SDHCI_NUM] = {
    /*
     * main_sdhci0's DLL (HS200/HS400): receive taps 20-27 fail, so TI's
     * sdhci_am654 tuning finds a failing and a passing window and settles
     * on tap 8 (the middle of 28..19, circular). Invented: the board's
     * real eye is not known. Below 50 MHz the DLL is off and no tap fails.
     */
    /* HW-VERIFY(mmc): with MMCSD0's DLL on (HS200), reads fail at receive taps PHY_CTRL_4 ITAPDLYSEL 20-27 and pass at all others, so TI's sdhci_am654 tuning settles on tap 8; TI: silent (the failing window is a property of the board's eMMC eye; the model's window is invented so that the driver's tuning finds one failing and one passing window); check: Linux on the EVM with the eMMC in HS200: after boot read PHY_CTRL_4 with `devmem2 0x04f8810c w` (bits 4:0 = the tap the driver chose), and add a debug print of the pass/fail result per tap in sdhci_am654_platform_execute_tuning(): the model matches the board only if taps 20-27 fail; record the real window and tap for the model's itap-fail-mask */
    { "main_sdhci0", 0x04f80000ULL, 0x04f88000ULL, 3,
      J784S4_SDHCI0_CAPAREG, true, 0x0ff00000 },
    /*
     * main_sdhci1, the removable slot: SD Bus Power is cleared in the No
     * Card state (sheet 159 POWER_CONTROL[0]: "If the HC detects the No
     * Card State, this bit shall be cleared"), so TI's sdhci_am654 waits
     * its 1.5 s at probe with an empty slot ("Power on failed").
     */
    { "main_sdhci1", 0x04fb0000ULL, 0x04fb8000ULL, 4,
      J784S4_SDHCI1_CAPAREG, false, 0 },
};

/*
 * Module resets (TRM SPRUJ52E 5.2 and each module's integration table,
 * e.g. 12.3.6.1.3 Table 12-286 MMCSD_RST): an LPSC that goes to
 * SwRstDisable or SyncReset resets its module's registers (ti-k3-psc
 * "lpsc-mrst", rising edge). The card on an SDHCI's bus is not part of
 * the module: only the host's own reset runs.
 */
typedef struct J784S4ModuleReset {
    DeviceState *dev[12];
} J784S4ModuleReset;

static void j784s4_module_reset(void *opaque, int n, int level)
{
    J784S4ModuleReset *m = opaque;

    if (!level) {
        return;
    }
    for (int i = 0; i < ARRAY_SIZE(m->dev) && m->dev[i]; i++) {
        if (object_dynamic_cast(OBJECT(m->dev[i]), TYPE_SYSBUS_SDHCI)) {
            sdhci_module_reset(SYSBUS_SDHCI(m->dev[i]));
        } else if (object_dynamic_cast(OBJECT(m->dev[i]),
                                       TYPE_XILINX_VERSAL_OSPI)) {
            xlnx_versal_ospi_module_reset(m->dev[i]);
        } else {
            device_cold_reset(m->dev[i]);
        }
    }
}

static void j784s4_module_reset_connect(TIK3PscState *psc, unsigned lpsc,
                                        DeviceState **devs, unsigned n)
{
    J784S4ModuleReset *m = g_new0(J784S4ModuleReset, 1);

    assert(n <= ARRAY_SIZE(m->dev));
    memcpy(m->dev, devs, n * sizeof(devs[0]));
    qdev_connect_gpio_out_named(DEVICE(psc), "lpsc-mrst", lpsc,
                                qemu_allocate_irq(j784s4_module_reset, m, 0));
}

/*
 * MCU_I3C0/1 (TRM SPRUJ52E 12.1.4; register workbook sheet 132): the
 * Cadence I3C master's registers are stub words of the unmodelled map
 * (TI's resets, so a driver reads DEV_ID 5034h and the configuration);
 * ti-k3-i3c lies over the core's interrupt block (0x20-0x33, 0x40-0x53).
 * Its outputs (appendix J784S4_Appendix_Public_20250628 sheet 2,
 * 002-interrupts-outputs.csv, MCU_I3Cn rows): I3C INT to GIC500 SPI_IN
 * 886 / 887 (GIC SPI 854 / 855; the CLEC's SOC_EVENTS_IN 886 / 887 are
 * the GIC lines, ti_j784s4_clec_links()), R5FSS0-2 COREy INTR_IN 468 /
 * 469, MCU_R5FSS0 COREy INTR_IN 16 / 17; I3C_FATAL to MCU_ESM0 level
 * input 81 / 83, I3C_NONFATAL to 80 / 82 (low: the ASF is not modelled).
 * The ECC aggregators' lines (MCU_ESM0 20-23) are ti-k3-safety's.
 * Not modelled: the bus, its targets, the command/data FIFOs, the PSC's
 * clock stop (WKUP_PSC0 LPSC MCU_I3C_0/1).
 * HW-VERIFY(i3c): the retaining registers DEV_ID0_RR0-DEV_ID11_RR2 are at core offset 0xC0 + 0x10 n (sheet 132 and Linux i3c-master-cdns.c DEV_ID_RR0(d) 0xc0 + (d) * 0x10); TI: TRM 12.1.4.4.2 and Table 12-27 put DEV_ID0_RR0 at 0x080, where the sheet has RX_FIFO; check: on a board read 0x40B880C0 (expect 210h, DEV_ADDR 10h with IS_I3C) and 0x40B88080 (RX_FIFO, 0 with no data)
 * HW-VERIFY(i3c): GPIR_WORD0 is at core offset 0x1A0 as sheet 132 says; TI: Linux i3c-master-cdns.c GPIR_WORD(x) is 0x200 + 4x, the TRM register table follows the sheet; check: on a board read 0x40B881A0 and 0x40B88200 (GPI inputs at 0 read 0 both: compare after driving a GPI pin, if one is bonded out)
 */
/*
 * Module reset: WKUP_PSC0 LPSC 13 / 14 (LPSC_MCU_I3C_0 / _1, TRM 5.2.2
 * Table 5-13) in SwRstDisable or SyncReset resets ti-k3-i3c (the interrupt
 * enables and status); the core's stub words are the unmodelled map's and
 * keep their values.
 */
static const struct {
    const char *name;
    hwaddr core;
    int spi, main_r5, mcu_r5, esm_fatal, esm_nonfatal, lpsc;
} j784s4_i3c[] = {
    { "mcu_i3c0", 0x40b88000, 854, 468, 16, 81, 80, 13 },
    { "mcu_i3c1", 0x40b98000, 855, 469, 17, 83, 82, 14 },
};

static bool ti_j784s4_realize_i3c(TIJ784S4State *s, Error **errp)
{
    MemoryRegion *sysmem = get_system_memory();
    DeviceState *esm = s->esm[TI_J784S4_ESM_MCU];

    for (int i = 0; i < ARRAY_SIZE(j784s4_i3c); i++) {
        DeviceState *d = qdev_new(TYPE_TI_K3_I3C);
        SysBusDevice *sbd = SYS_BUS_DEVICE(d);

        object_property_add_child(OBJECT(s), j784s4_i3c[i].name, OBJECT(d));
        if (!sysbus_realize_and_unref(sbd, errp)) {
            return false;
        }
        memory_region_add_subregion(sysmem,
                                    j784s4_i3c[i].core + TI_K3_I3C_MST_OFF,
                                    sysbus_mmio_get_region(sbd, 0));
        memory_region_add_subregion(sysmem,
                                    j784s4_i3c[i].core + TI_K3_I3C_SLV_OFF,
                                    sysbus_mmio_get_region(sbd, 1));
        sysbus_connect_irq(sbd, TI_K3_I3C_IRQ_INT,
                           qdev_get_gpio_in(DEVICE(&s->gic),
                                            j784s4_i3c[i].spi));
        if (!ti_j784s4_r5_vim_sinks(s, d, SYSBUS_DEVICE_GPIO_IRQ,
                                    TI_K3_I3C_IRQ_INT, j784s4_i3c[i].mcu_r5,
                                    j784s4_i3c[i].main_r5,
                                    j784s4_i3c[i].name, errp)) {
            return false;
        }
        sysbus_connect_irq(sbd, TI_K3_I3C_IRQ_FATAL,
                           qdev_get_gpio_in(esm, j784s4_i3c[i].esm_fatal));
        sysbus_connect_irq(sbd, TI_K3_I3C_IRQ_NONFATAL,
                           qdev_get_gpio_in(esm, j784s4_i3c[i].esm_nonfatal));
        j784s4_module_reset_connect(&s->wkup_psc, j784s4_i3c[i].lpsc, &d, 1);
    }
    return true;
}

/*
 * WKUP_DDPA0 (sheet 78, 0x42060000, 1 KB): ti-k3-ddpa lies over the
 * unmodelled map's stub words of the block. Its power-AP inputs stay low
 * (QEMU has no Power-AP); its interrupt WKUP_DDPA0_DDPA_INTR_OUT_0 goes to
 * WKUP_SMS0_COMMON_0 DEBUG_FORCEACTIVE_IN_0 (appendix sheet 2), an input
 * of the DMSC, which is firmware emulation here: not connected.
 */
#define J784S4_WKUP_DDPA0       0x42060000ULL

static bool ti_j784s4_realize_ddpa(TIJ784S4State *s, Error **errp)
{
    DeviceState *d = qdev_new(TYPE_TI_K3_DDPA);

    object_property_add_child(OBJECT(s), "wkup_ddpa0", OBJECT(d));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
        return false;
    }
    sysbus_mmio_map(SYS_BUS_DEVICE(d), 0, J784S4_WKUP_DDPA0);
    return true;
}

/*
 * The register stubs (ti-k3-regstub, tables from TI's register
 * workbook, generated; tables docs/j784s4/blocks/ospi-fss/registers.md
 * and docs/j784s4/blocks/mmc/registers.md):
 * the FSS around the OSPIs (sheet 120: the HyperBus subsystem's
 * hyperbus_syscfg; hyperbus_core is ti-k3-hbmc's, fss_genregs and the FSAS
 * genregs and OTFA registers are ti-k3-fss's), the OSPI
 * wrappers' ospi_cfg
 * (121/122), and the SDHCIs' registers beyond what QEMU's SDHCI 3.00 has
 * (sheets 160/159: 0x78-0xf3 ADMA3 descriptor address, UHS-II, v4
 * pointers; 0x100-0xfff UHS-II settings and CQHCI). The SDHCI tails lie
 * over the SDHCI's 0x100 window (priority 1); the presets (0x60-0x77),
 * BOOT_TIMEOUT_CONTROL, VENDOR_REGISTER (0xf4-0xfb) and 0xfc-0xff are the
 * SDHCI's own (its "ti-k3" property).
 */
static const struct {
    const char *name, *table;
    hwaddr addr;
    uint32_t window_offset, size;
} j784s4_regstubs[] = {
    { "mcu_fss0_hbmc_cfg",  "hbsys",      0x47030000, 0, 0x100 },
    { "mcu_fss0_ospi0_cfg", "ospicfg",    0x47044000, 0, 0x100 },
    { "mcu_fss0_ospi1_cfg", "ospicfg",    0x47054000, 0, 0x100 },
    /*
     * 0x78-0x7f (ADMA3 Integrated Descriptor Address) and the CQHCI
     * registers 0x200-0x263 are the SDHCI's own (its "ti-k3" and "cqe"
     * properties; the CQ region lies over the 0x100-0xfff stub).
     */
    { "main_sdhci0_tail",   "sdhci0tail", 0x04f80080, 0x80, 0x74 },
    { "main_sdhci0_cqhci",  "sdhci0tail", 0x04f80100, 0x100, 0xf00 },
    { "main_sdhci1_tail",   "sdhci1tail", 0x04fb0080, 0x80, 0x74 },
    { "main_sdhci1_cqhci",  "sdhci1tail", 0x04fb0100, 0x100, 0xf00 },
};

/* HPB_INTR_OUT_0's lines (ti_j784s4_realize_regstubs()) */
#define J784S4_GIC_HBMC                 (874 - 32)
#define J784S4_MCU_R5_VIM_HBMC          26
#define J784S4_MAIN_R5_VIM_HBMC         472

/* MAIN PSC0 LPSC of MMCSD0 (LPSC_MMC8b_0) and MMCSD1 (LPSC_MMC4b_0), 5.2 */
static const uint8_t j784s4_sdhci_lpsc[TI_J784S4_SDHCI_NUM] = { 25, 23 };

static bool ti_j784s4_realize_regstubs(TIJ784S4State *s, Error **errp)
{
    for (int i = 0; i < ARRAY_SIZE(j784s4_regstubs); i++) {
        DeviceState *d = qdev_new(TYPE_TI_K3_REGSTUB);

        qdev_prop_set_string(d, "table", j784s4_regstubs[i].table);
        qdev_prop_set_uint32(d, "window-offset",
                             j784s4_regstubs[i].window_offset);
        qdev_prop_set_uint32(d, "size", j784s4_regstubs[i].size);
        object_property_add_child(OBJECT(s), j784s4_regstubs[i].name,
                                  OBJECT(d));
        /*
         * An SDHCI's FORCE_UHSII_ERR_INT_STS (0x120, its 0x100-0xfff stub)
         * sets UHS2_ERR_INTR_STS (0xc4, its 0x80-0xf3 stub, the row
         * before): sheets 160/159; hw/misc/ti-k3-regstub.c.
         */
        if (g_str_has_suffix(j784s4_regstubs[i].name, "_cqhci") &&
            !object_property_set_link(OBJECT(d), "uhs2-err",
                                      object_resolve_path_component(
                                          OBJECT(s),
                                          j784s4_regstubs[i - 1].name),
                                      errp)) {
            return false;
        }
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
            return false;
        }
        memory_region_add_subregion_overlap(get_system_memory(),
                                            j784s4_regstubs[i].addr,
                                            sysbus_mmio_get_region(
                                                SYS_BUS_DEVICE(d), 0), 1);
    }
    /*
     * MMCSD_RST: the host, its SS/PHY window, its register stubs and the
     * instance's two ECC aggregators (RXMEM, TXMEM; TRM 12.3.6.3.1: the
     * subsystem reset resets all of the subsystem's parts, Figure 12-173
     * draws the ECC aggregator inside it).
     * HW-VERIFY(mmc): MMCSD0's module reset (MAIN PSC0 LPSC 25 through SwRstDisable) also resets its RXMEM and TXMEM ECC aggregators (0x02A24000, 0x02A25000) and their RAM wrappers, MMCSD1's (LPSC 23) those at 0x02A26000 and 0x02A27000; TI: TRM 12.3.6.3.1 "the reset to the MMCSD Subsystem provides reset to all MMCSD Subsystem parts" with the ECC aggregator a part in Figure 12-173; the aggregators' own reset input is not named; check: on the EVM write 0x02A24080 (SEC_ENABLE_SET_REG0) = 1, put LPSC 25 to SwRstDisable and back to Enable (MDCTL 0x00400A64, PTCMD 0x00400120), read 0x02A24080: 0 if the model is right
     */
    for (int n = 0; n < TI_J784S4_SDHCI_NUM; n++) {
        g_autofree char *tail = g_strdup_printf("main_sdhci%d_tail", n);
        g_autofree char *cq = g_strdup_printf("main_sdhci%d_cqhci", n);
        g_autofree char *rx = g_strdup_printf("mmcsd%d_ecc_aggr0", n);
        g_autofree char *tx = g_strdup_printf("mmcsd%d_ecc_aggr1", n);
        DeviceState *devs[6] = {
            s->sdhci[n], s->sdhci_phy[n],
            DEVICE(object_resolve_path_component(OBJECT(s), tail)),
            DEVICE(object_resolve_path_component(OBJECT(s), cq)),
            DEVICE(object_resolve_path_component(OBJECT(s), rx)),
            DEVICE(object_resolve_path_component(OBJECT(s), tx)),
        };

        j784s4_module_reset_connect(&s->main_psc, j784s4_sdhci_lpsc[n],
                                    devs, ARRAY_SIZE(devs));
    }
    /*
     * MCU_FSS0_OSPI_RST (TRM 12.3.2.1.3 Table 12-209): WKUP PSC0 LPSC 10
     * LPSC_mcu_ospi_0 and 11 LPSC_mcu_ospi_1 (TRM 5.2, module
     * MCU_FSS0_OSPI_0 / _1) reset the controller and its ospi_cfg wrapper;
     * the FSS and the flashes are not part of the module.
     * HW-VERIFY(mmc): an OSPI LPSC in SwRstDisable or SyncReset resets the
     * instance's ospi_flash_cfg and ospi_cfg wrapper registers, not the FSS
     * (0x47000000) and not the other instance; TI: TRM 5.2 maps LPSC 10/11
     * to MCU_FSS0_OSPI_0/_1, Table 12-209 names one MCU_FSS0_OSPI_RST, silent
     * on which register blocks it covers; check: U-Boot on the EVM: write
     * 0x47040000+0x0c (DEV_DELAY) and 0x47044000+0x08, put WKUP LPSC 10 to
     * SwRstDisable and back (MDCTL 0x42000a28, PTCMD 0x42000120), read both
     * back (reset values) and the FSS's 0x47000004 (kept)
     */
    for (int n = 0; n < TI_J784S4_OSPI_NUM; n++) {
        g_autofree char *cfg = g_strdup_printf("mcu_fss0_ospi%d_cfg", n);
        DeviceState *devs[2] = {
            s->ospi[n],
            DEVICE(object_resolve_path_component(OBJECT(s), cfg)),
        };

        j784s4_module_reset_connect(&s->wkup_psc, 10 + n, devs,
                                    ARRAY_SIZE(devs));
    }
    /*
     * MCU_FSS0_HPB0_RST (TRM 12.3.3.1.3 Table 12-218): WKUP PSC0 LPSC 12
     * LPSC_mcu_hyperbus (TRM 5.2.2 Table 5-13, module
     * MCU_FSS0_HYPERBUS1P0_0). TRM 12.3.3.3: "The reset signal to the
     * Subsystem Reset block provides reset to the all HyperBus Subsystem
     * parts", which are the HBMC, the subsystem registers and the ECC
     * aggregator registers: hyperbus_syscfg, hyperbus_core and
     * MCU_FSS0_HPB_ECC_AGGR. The FSS and the FSAS are not part of it (TRM
     * 5.2.2 puts MCU_FSS0_FSAS_0 in LPSC 0, LPSC_wkup_alwayson).
     * HW-VERIFY(mmc): WKUP PSC0 LPSC 12 in SwRstDisable or SyncReset resets every register of hyperbus_syscfg, hyperbus_core and the HyperBus ECC aggregator, and nothing of the FSAS or the FSS; TI: TRM 12.3.3.3 "provides reset to the all HyperBus Subsystem parts" and lists the ECC aggregator registers as a part, Table 12-218 one MCU_FSS0_HPB0_RST, no register block named; check: on an EVM write 0x47034010 (MBAR0) = 0x40000000, 0x47060080 (HPB ECC SEC_ENABLE_SET_REG0) = 1 and 0x47010008 (FSAS FRAG_ADR) = 0x1234, set MDCTL 0x42000a30 to 0 and back to 3 with PTCMD 0x42000120 = 1 each time, read the three back: 0, 0 and 0x1234 mean the model is right
     */
    {
        static const char * const hpb[] = {
            "mcu_fss0_hbmc_cfg", "mcu_fss0_hbmc", "mcu_fss0_hbmc_ecc_aggr",
        };
        DeviceState *devs[ARRAY_SIZE(hpb)];

        for (int n = 0; n < ARRAY_SIZE(hpb); n++) {
            devs[n] = DEVICE(object_resolve_path_component(OBJECT(s),
                                                           hpb[n]));
            assert(devs[n]);
        }
        j784s4_module_reset_connect(&s->wkup_psc, 12, devs, ARRAY_SIZE(devs));
    }
    /*
     * The HyperBus controller's interrupt MCU_FSS0_HYPERBUS1P0_0_HPB_INTR_OUT_0
     * (TRM 12.3.3.3.1, an active high level; its IER / ISR in ti-k3-hbmc's
     * hbmc_update_irq()), appendix J784S4_Appendix_Public_20250628
     * 002-interrupts-outputs, MCU_FSS0_HYPERBUS1P0_0: GIC500SS_SPI_IN_874
     * (INTID 874, QEMU GIC input 842, the SPI_IN number less 32 as for the
     * CBASS errors; CLEC SOC_EVENTS_IN_874 through the GIC tap,
     * ti_j784s4_clec_links()), MCU_R5FSS0_COREy_INTR_IN_26 and
     * R5FSSx_COREy_INTR_IN_472. Not wired: WKUP_TIFS0 / WKUP_HSM0 NVIC_IN_226
     * (no model). Its source, the HyperBus memory's INT#, is the device's
     * GPIO input "hpb-int"; the HyperRAM model (ti-k3-hbmc "hyperram-size")
     * has no interrupt source, so nothing in the machine drives it.
     */
    {
        DeviceState *hbmc = DEVICE(object_resolve_path_component(
                                       OBJECT(s), "mcu_fss0_hbmc"));

        sysbus_connect_irq(SYS_BUS_DEVICE(hbmc), 0,
                           qdev_get_gpio_in(DEVICE(&s->gic),
                                            J784S4_GIC_HBMC));
        if (!ti_j784s4_r5_vim_sinks(s, hbmc, SYSBUS_DEVICE_GPIO_IRQ, 0,
                                    J784S4_MCU_R5_VIM_HBMC,
                                    J784S4_MAIN_R5_VIM_HBMC,
                                    "mcu_fss0_hbmc", errp)) {
            return false;
        }
    }
    return true;
}

/*
 * ELM0 (TRM 12.3.5; hw/misc/ti-k3-elm.c) at 0x05380000 over the TRM map's
 * stub, its level line ELM0_ELM_POROCPSINTERRUPT_LVL_OUT_0 to
 * GIC500SS_SPI_IN_41 (INTID 41, QEMU GIC input 9, as the CBASS errors'
 * HW-VERIFY(bus) mark), MAIN2MCU_LVL_INTRTR0 input 7 and R5FSSx_COREy input
 * 279 (appendix J784S4_Appendix_Public_20250628 002-interrupts-outputs,
 * ELM0; its CLEC SOC_EVENTS_IN_41 comes with the GIC line,
 * ti_j784s4_clec_links()), and its module reset from MAIN PSC LPSC 8
 * (TISCI device 130, ti-dmsc-j784s4-psc.c; Table 12-275 ELM_RST).
 * GPMC0 (TRM 12.3.4; hw/misc/ti-k3-gpmc.c): its register file at
 * 0x05390000 and its data window GPMC0_DATA at 0x20000000 (128 MB, TRM
 * Table 2-1) over the TRM map's stub, its level line
 * GPMC0_GPMC_SINTERRUPT_OUT_0 to GIC500SS_SPI_IN_40 (QEMU GIC input 8;
 * CLEC SOC_EVENTS_IN_40 with it), MAIN2MCU_LVL_INTRTR0 input 8 and
 * R5FSSx_COREy input 278 (appendix 002-interrupts-outputs, GPMC0), and
 * the same module reset (LPSC 8, TISCI device 169 shares it). Its WAIT0-3
 * inputs are left low and nWP unconnected: the EVM has no GPMC device.
 */
#define J784S4_ELM0_BASE        0x05380000ULL
#define J784S4_ELM0_SPI         (41 - 32)
#define J784S4_ELM0_M2M_IN      7
#define J784S4_ELM0_R5_IN       279
#define J784S4_GPMC_ELM_LPSC    8
#define J784S4_GPMC0_CFG        0x05390000ULL
#define J784S4_GPMC0_DATA       0x20000000ULL
#define J784S4_GPMC0_SPI        (40 - 32)
#define J784S4_GPMC0_M2M_IN     8
#define J784S4_GPMC0_R5_IN      278

static bool ti_j784s4_realize_elm_gpmc(TIJ784S4State *s, Error **errp)
{
    DeviceState *lvl = DEVICE(&s->intr[TI_J784S4_INTR_MAIN2MCU_LVL]);
    DeviceState *elm = qdev_new(TYPE_TI_K3_ELM);
    DeviceState *gpmc = qdev_new(TYPE_TI_K3_GPMC);
    DeviceState *devs[2] = { elm, gpmc };

    object_property_add_child(OBJECT(s), "elm0", OBJECT(elm));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(elm), errp)) {
        return false;
    }
    object_property_add_child(OBJECT(s), "gpmc0", OBJECT(gpmc));
    qdev_prop_set_uint64(gpmc, "data-base", J784S4_GPMC0_DATA);
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(gpmc), errp)) {
        return false;
    }
    memory_region_add_subregion(get_system_memory(), J784S4_GPMC0_CFG,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(gpmc),
                                                       0));
    memory_region_add_subregion(get_system_memory(), J784S4_GPMC0_DATA,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(gpmc),
                                                       1));
    sysbus_connect_irq(SYS_BUS_DEVICE(gpmc), 0,
                       qdev_get_gpio_in(DEVICE(&s->gic), J784S4_GPMC0_SPI));
    if (!ti_j784s4_irq_add_sink(s, gpmc, SYSBUS_DEVICE_GPIO_IRQ, 0,
                                qdev_get_gpio_in(lvl, J784S4_GPMC0_M2M_IN),
                                "gpmc0-lvl", errp) ||
        !ti_j784s4_r5_vim_sinks(s, gpmc, SYSBUS_DEVICE_GPIO_IRQ, 0, -1,
                                J784S4_GPMC0_R5_IN, "gpmc0", errp)) {
        return false;
    }
    memory_region_add_subregion(get_system_memory(), J784S4_ELM0_BASE,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(elm),
                                                       0));
    sysbus_connect_irq(SYS_BUS_DEVICE(elm), 0,
                       qdev_get_gpio_in(DEVICE(&s->gic), J784S4_ELM0_SPI));
    if (!ti_j784s4_irq_add_sink(s, elm, SYSBUS_DEVICE_GPIO_IRQ, 0,
                                qdev_get_gpio_in(lvl, J784S4_ELM0_M2M_IN),
                                "elm0-lvl", errp) ||
        !ti_j784s4_r5_vim_sinks(s, elm, SYSBUS_DEVICE_GPIO_IRQ, 0, -1,
                                J784S4_ELM0_R5_IN, "elm0", errp)) {
        return false;
    }
    j784s4_module_reset_connect(&s->main_psc, J784S4_GPMC_ELM_LPSC, devs,
                                ARRAY_SIZE(devs));
    return true;
}

/*
 * MMCSD0 (IEMMC8SS_16FFC_MAIN_0, the EVM's eMMC) through CBASS_HC2_0
 * (workbook sheet 17 region CBASS_HC2_QOS, "the initiator MMCSD0 Read /
 * Write Port"): its DMA reads take EMMCSS_RD_MAP0 (0x45D9B900), its writes
 * EMMCSS_WR_MAP0 (0x45D9B500), the link group map
 * SLV_LINKGRP_0_GRP_MAP1/2 (RD 0x45D9B800/804, WR 0x45D9B400/404; the
 * only group map of these ports), Route IDs EMMCSS_RD 257 and _WR 256;
 * otherwise as MMCSD1 below, by the same translate.
 *
 * MMCSD1 (IEMMCSD4SS_MAIN_0, the EVM's SD slot) through CBASS_RC0 (TRM
 * SPRUJ52E 3.2.1; workbook sheet 22 region CBASS_RC_QOS): its DMA reads
 * take EMMCSDSS_RD_MAP0 (0x45D82900), its writes EMMCSDSS_WR_MAP0
 * (0x45D82D00): ATYPE 29:28, VIRTID 27:16 and the initial ORDERID 7:4;
 * the link group map SLV_LINKGRP_0_GRP_MAP1/2 (RD 0x45D82808/280C, WR
 * 0x45D82C08/2C0C) gives the final order ID of each initial one (3.2.1).
 * ATYPE 1 (intermediate) goes through a NAVSS0 PVU (8.3.2.17: the PVU
 * translates only those), PVU0 for final order ID 10-15 and PVU1 for 0-9
 * (Table 5-85 "OrderID range"), with the map's VIRTID and DMA class 0:
 * translated, or faulted (logged by the PVU; the SDHCI sees a bus error,
 * an ADMA error / no data). ATYPE 0, 2 and 3 are physical. Not acted on:
 * EPRIORITY (no arbitration in QEMU), ASEL (PCIe or the ACP: no such path
 * in the model) and the slave group maps SLV_GRP_0/1 (paths inside the
 * CBASS, one in QEMU): stored only (ti-k3-cbass-qos.c). As the VPAC LDC
 * reads through CBASS_AC_NONSAFE0.

 *
 * HW-VERIFY(cbass-qos): an intermediate-address DMA of MMCSD1 reaches PVU0 or PVU1 by its final order ID through SLV_LINKGRP_0_GRP_MAP1/2 of CBASS_RC0 (10-15 PVU0, 0-9 PVU1); TI: Table 5-85 gives each PVU an OrderID range and 3.2.1 the group maps, which group (SLV_GRP_0, SLV_GRP_1 or SLV_LINKGRP_0) carries the path to the PVUs and whether MMCSD1's path passes a PVU at all is silent; check: on an EVM, both PVUs enabled with no TLB entries, EMMCSDSS_RD_MAP0 (0x45D82900) ATYPE 1 ORDERID 2 and SLV_LINKGRP_0_GRP_MAP1 (0x45D82808) ORDERID2 = Ah: an SD block read's fault lands in PVU0's HEADER0 (0x30F80124), with ORDERID2 = 0 in PVU1's (0x30F81124)
 * HW-VERIFY(cbass-qos): an intermediate-address DMA of MMCSD0 reaches a NAVSS0 PVU, PVU0 or PVU1 by its final order ID through SLV_LINKGRP_0_GRP_MAP1/2 of CBASS_HC2_0 (10-15 PVU0, 0-9 PVU1), as MMCSD1's; TI: sheet 17 gives the EMMCSS ports MAP0 with ATYPE and one link group map, Table 5-85 the PVUs' OrderID ranges, whether the HC2 path passes a PVU is silent; check: on an EVM, both PVUs enabled with no TLB entries, EMMCSS_WR_MAP0 (0x45D9B500) ATYPE 1 ORDERID 2 and SLV_LINKGRP_0_GRP_MAP1 (0x45D9B400) ORDERID2 = Ah: an eMMC block read's fault lands in PVU0's HEADER0 (0x30F80124), with ORDERID2 = 0 in PVU1's (0x30F81124)
 * HW-VERIFY(cbass-qos): the PVU sees MMCSD1's DMA with its own priv and secure bits (QEMU: privileged, non-secure) and a translated access goes out with the attributes it came with (SEC_DEM's secure output not applied); TI: 8.3.2.13 checks priv and secure, 8.3.2.15 the output attributes, silent on the SD host's own bits; check: on an EVM with a PVU1 TLB entry giving supervisor read only (PPERM SR), an SD block write (DMA read of memory) works, with user read only it faults with code 3
 */
/*
 * Each host's port maps: offsets in its QoS block (CBASS_HC2_0's at
 * 0x45D98000, CBASS_RC0's at 0x45D82000; ti-k3-cbass-qos.c.inc), Route IDs
 */
typedef struct J784S4MmcsdQos {
    uint32_t rd_map, wr_map;    /* MAP0 */
    uint32_t rd_lgrp, wr_lgrp;  /* SLV_LINKGRP_0_GRP_MAP1 */
    uint16_t route_rd, route_wr;
} J784S4MmcsdQos;

static const J784S4MmcsdQos j784s4_mmcsd_qos[TI_J784S4_SDHCI_NUM] = {
    { 0x3900, 0x3500, 0x3800, 0x3400, 257, 256 },  /* MMCSD0: HC2 EMMCSS */
    { 0x900, 0xd00, 0x808, 0xc08, 259, 258 },      /* MMCSD1: RC EMMCSDSS */
};

#define TYPE_J784S4_QOS_IOMMU    "ti-j784s4-qos-iommu-memory-region"

static IOMMUTLBEntry j784s4_mmcsd_translate(IOMMUMemoryRegion *iommu,
                                            hwaddr addr,
                                            IOMMUAccessFlags flag,
                                            int iommu_idx)
{
    TIJ784S4State *s =
        TI_J784S4(memory_region_owner(MEMORY_REGION(iommu)));
    int n = iommu == &s->mmcsd_dma[0] ? 0 : 1;
    const J784S4MmcsdQos *q = &j784s4_mmcsd_qos[n];
    DeviceState *blk = n ? s->cbass_qos_rc : s->cbass_qos_hc2;
    bool write = flag == IOMMU_WO;
    IOMMUTLBEntry e = {
        .target_as = &address_space_memory,
        .iova = addr & ~0xfffULL,
        .translated_addr = addr & ~0xfffULL,
        .addr_mask = 0xfff,
        .perm = IOMMU_RW,
    };
    TIK3CbassQos *qos;
    uint32_t map, grp;
    unsigned oid;
    TIK3PvuTxn t;
    TIK3PvuResult r;

    if (!blk || !s->pvu[0] || !s->pvu[1]) {
        return e;
    }
    qos = TI_K3_CBASS_QOS(blk);
    map = ti_k3_cbass_qos_reg(qos, write ? q->wr_map : q->rd_map);
    if (extract32(map, 28, 2) != 1) {
        return e;
    }
    oid = extract32(map, 4, 4);
    grp = ti_k3_cbass_qos_reg(qos, (write ? q->wr_lgrp : q->rd_lgrp) +
                                   (oid / 8) * 4);
    oid = extract32(grp, (oid % 8) * 4, 4);
    t = (TIK3PvuTxn) {
        .addr = addr,
        .len = 1,
        .virtid = extract32(map, 16, 12),
        .chan_class = 0,
        .atype = 1,
        .write = write,
        .priv = !(iommu_idx & 1),
        .secure = iommu_idx & 2,
        .route_id = write ? q->route_wr : q->route_rd,
    };
    ti_k3_pvu_translate(&TI_K3_PVU(s->pvu[oid >= 10 ? 0 : 1])->core, &t,
                        &r);
    if (r.outcome == TI_K3_PVU_FAULTED) {
        e.perm = IOMMU_NONE;
        return e;
    }
    e.translated_addr = r.addr & ~0xfffULL;
    return e;
}

static int j784s4_mmcsd_attrs_to_index(IOMMUMemoryRegion *iommu,
                                        MemTxAttrs attrs)
{
    return (attrs.user ? 1 : 0) | (attrs.secure ? 2 : 0);
}

static int j784s4_mmcsd_num_indexes(IOMMUMemoryRegion *iommu)
{
    return 4;
}

static void j784s4_qos_iommu_class_init(ObjectClass *klass, const void *data)
{
    IOMMUMemoryRegionClass *imrc = IOMMU_MEMORY_REGION_CLASS(klass);

    imrc->translate = j784s4_mmcsd_translate;
    imrc->attrs_to_index = j784s4_mmcsd_attrs_to_index;
    imrc->num_indexes = j784s4_mmcsd_num_indexes;
}

static bool ti_j784s4_realize_sdhci(TIJ784S4State *s, Error **errp)
{
    MemoryRegion *sysmem = get_system_memory();

    for (int i = 0; i < TI_J784S4_SDHCI_NUM; i++) {
        DeviceState *d = qdev_new(TYPE_SYSBUS_SDHCI);
        SysBusDevice *sbd = SYS_BUS_DEVICE(d);
        g_autofree char *phy_name =
            g_strdup_printf("%s_phy", ti_j784s4_sdhci[i].name);

        qdev_prop_set_uint8(d, "sd-spec-version", 3);
        qdev_prop_set_uint64(d, "capareg", ti_j784s4_sdhci[i].capareg);
        qdev_prop_set_bit(d, "power-without-card",
                          ti_j784s4_sdhci[i].power_without_card);
        /*
         * TRM 12.3.6.4.1.10: SD Bus Power off and on again brings the card
         * back to its power-on state (the non-recoverable error recovery).
         * The host resets an SD card on the 1 -> 0 write; an eMMC is kept.
         */
        /* HW-VERIFY(mmc): an SD Bus Power 1 -> 0 write (Power Control bit 0) cuts the card's supply, so the card restarts in idle with RCA 0; TI: 12.3.6.4.1.10 says a power cycle of the SD bus recovers the card by its power-on reset, but the EVM's micro SD VDD is regulator-sd (GPIO expander 2 line 2, which TI's Linux switches with the bit) and whether SD_BUS_POWER alone gates it is not given; check: U-Boot on the EVM with a card in the slot: `mmc dev 1`, then `mw.b 0x04fb0029 0; mw.b 0x04fb0029 0x0f` and send CMD13 with the old RCA (`mmc dev 1` re-inits; a raw CMD13 needs a debug build): the model is right if the card no longer answers at its old RCA */
        qdev_prop_set_bit(d, "bus-power-resets-card", true);
        /* HOST_CONTROL1 CD_SIG_SEL/CD_TEST_LEVEL (sheets 159/160) */
        qdev_prop_set_bit(d, "cd-test", true);
        /*
         * main_sdhci0: UHS-I Host Control 2, so the 1.8 V signalling and
         * HS200 mode writes stick (sdhci_start_signal_voltage_switch reads
         * VDD_180 back; without it "1.8V regulator output did not become
         * stable" and no HS200)
         */
        /*
         * main_sdhci1 too: its capabilities list SDR50/SDR104/DDR50 and
         * 1.8 V, and Host Control 2 is R/W on both (sheets 159/160); TI's
         * Linux writes UHS mode, 1.8 V signalling and driver strength.
         */
        qdev_prop_set_uint8(d, "uhs", UHS_I);
        /* As on the AM64x: ADMA2 chains without INT complete in one pass */
        qdev_prop_set_bit(d, "adma-unpaced", true);
        /*
         * TI's MMCSD: capabilities and presets from the SS CTL_CFG
         * registers (the phy device below), TI's vendor and boot
         * registers, Host Controller Version 1004h (sheets 161/160:
         * VEN_VER_NUM 10h, SPEC_VER_NUM 4, spec 4.10)
         */
        qdev_prop_set_bit(d, "ti-k3", true);
        qdev_prop_set_uint16(d, "hcver", 0x1004);
        /* the eMMC command queueing engine, CQHCI at 0x200 (sheets 160/159) */
        qdev_prop_set_bit(d, "cqe", true);
        /*
         * Route IDs, the appendix's Route ID sheet: MMCSD0 EMMCSS_RD 257,
         * _WR 256; MMCSD1 EMMCSDSS_RD 259, _WR 258
         */
        qdev_prop_set_uint16(d, "requester-id-rd",
                             ti_k3_routeid_requester(257 + 2 * i));
        qdev_prop_set_uint16(d, "requester-id-wr",
                             ti_k3_routeid_requester(256 + 2 * i));
        qdev_prop_set_string(d, "dma-master", i ? "MMCSD1 (route 258/259)" :
                             "MMCSD0 (route 256/257)");
        {
            /*
             * its DMA through its QoS maps (ATYPE 1: a PVU): MMCSD0's in
             * CBASS_HC2_0, MMCSD1's in CBASS_RC0
             */
            g_autofree char *dn = g_strdup_printf("mmcsd%d-qos-dma", i);

            memory_region_init_iommu(&s->mmcsd_dma[i],
                                     sizeof(s->mmcsd_dma[i]),
                                     TYPE_J784S4_QOS_IOMMU, OBJECT(s),
                                     dn, UINT64_MAX);
            object_property_set_link(OBJECT(d), "dma",
                                     OBJECT(&s->mmcsd_dma[i]), &error_abort);
        }
        object_property_add_child(OBJECT(s), ti_j784s4_sdhci[i].name,
                                  OBJECT(d));
        if (!sysbus_realize_and_unref(sbd, errp)) {
            return false;
        }
        memory_region_add_subregion(sysmem, ti_j784s4_sdhci[i].base,
                                    sysbus_mmio_get_region(sbd, 0));
        memory_region_add_subregion_overlap(sysmem,
                                            ti_j784s4_sdhci[i].base + 0x200,
                                            sysbus_mmio_get_region(sbd, 1), 2);
        sysbus_connect_irq(sbd, 0,
                           qdev_get_gpio_in(DEVICE(&s->gic),
                                            ti_j784s4_sdhci[i].spi));
        s->sdhci[i] = d;

        d = qdev_new(TYPE_TI_K3_SDHCI_PHY);
        qdev_prop_set_string(d, "ti-regs", i ? "j784s4-mmcsd1" :
                             "j784s4-mmcsd0");
        qdev_prop_set_uint32(d, "itap-fail-mask",
                             ti_j784s4_sdhci[i].itap_fail_mask);
        object_property_set_link(OBJECT(d), "sdhci", OBJECT(s->sdhci[i]),
                                 &error_abort);
        object_property_add_child(OBJECT(s), phy_name, OBJECT(d));
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
            return false;
        }
        qdev_connect_gpio_out_named(d, "rx-fail", 0,
                                    qdev_get_gpio_in_named(s->sdhci[i],
                                                           "data-crc-error",
                                                           0));
        memory_region_add_subregion(sysmem, ti_j784s4_sdhci[i].phy_base,
                                    sysbus_mmio_get_region(SYS_BUS_DEVICE(d),
                                                           0));
        s->sdhci_phy[i] = d;
    }
    return true;
}

/*
 * DMPAC0's hardware thread scheduler (ti-j784s4-dmpac-hts,
 * hw/misc/ti-j784s4-dmpac-hts.c): TRM Table 2-1 DMPAC0_HTS_S_VBUSP, over
 * the unmodelled map; the rest of DMPAC0 stays the register stub. The
 * module reset of DMPAC0's LPSC (MAIN PSC0 LPSC 103, TRM 5.2) resets it,
 * connected in ti_j784s4_realize_dmpac_foco() together with the FOCOs
 * (one "lpsc-mrst" line has one sink: a second connection would replace
 * the first).
 */
/* HW-VERIFY(dmpac): DMPAC0_HTS_0's soft reset (srstn, the reset source of every field of sheet 91) is the module reset of LPSC_DMPAC (MAIN PSC0 LPSC 103, PD_DMPAC 28), not LPSC_SDE (104) or LPSC_DMPAC_P (105); TI: TRM 5.2.2 lists DMPAC0, DMPAC0_CTSET_0 and DMPAC0_INTD_0 under LPSC_DMPAC and DMPAC0_HTS_0 under no LPSC; check: U-Boot on the EVM with LPSC 103 enabled: mw.l 0x0F408054 3 (HWA0_HOP), md.l 0x0F408054 1 reads 3; mw.l 0x00400B9C 0 (MDCTL103 NEXT SwRstDisable), mw.l 0x00400120 0x10000000 (PTCMD GO PD 28), wait for md.l 0x00400128 1 bit 28 clear, mw.l 0x00400B9C 3, mw.l 0x00400120 0x10000000, md.l 0x0F408054 1: 0 means the model is right, 3 means another reset (try MDCTL104 at 0x00400BA0 the same way) */
#define J784S4_DMPAC0_HTS_BASE  0x0f408000ULL
#define J784S4_LPSC_DMPAC0      103

static bool ti_j784s4_realize_dmpac_hts(TIJ784S4State *s, Error **errp)
{
    DeviceState *d = qdev_new(TYPE_TI_J784S4_DMPAC_HTS);

    object_property_add_child(OBJECT(s), "dmpac0-hts", OBJECT(d));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d), errp)) {
        return false;
    }
    memory_region_add_subregion(get_system_memory(), J784S4_DMPAC0_HTS_BASE,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(d), 0));
    /*
     * Its events into DMPAC0_INTD_0 (PDK cslr_intr_dmpac0_intd_0.h):
     * PIPE_DONE 0-3 to 32-35, TDONE and WDTIMER_ERR of HWA 0, 1, 7, 8 to
     * 56-59 and 64-67 (the INTD is realized before the HTS).
     */
    for (int i = 0; i < TI_J784S4_DMPAC_HTS_NPIPE_EV; i++) {
        qdev_connect_gpio_out_named(d, "pipe-done", i,
            qdev_get_gpio_in_named(DEVICE(&s->dmpac_intd), "event",
                                   TI_DMPAC_INTD_HTS_PIPE_DONE(i)));
    }
    for (int i = 0; i < TI_J784S4_DMPAC_HTS_NHWA_EV; i++) {
        qdev_connect_gpio_out_named(d, "tdone", i,
            qdev_get_gpio_in_named(DEVICE(&s->dmpac_intd), "event",
                                   TI_DMPAC_INTD_HTS_TDONE_0 + i));
        qdev_connect_gpio_out_named(d, "wdt-err", i,
            qdev_get_gpio_in_named(DEVICE(&s->dmpac_intd), "event",
                                   TI_DMPAC_INTD_HTS_WDTIMER_ERR_0 + i));
    }
    return true;
}

/*
 * USB0 (TRM 12.2.4): TI's USBSS_CMN wrapper (0x04104000, 32 bytes), its
 * RAMS_INJ_CFG (0x02A10000), the Cadence controller's OTG and ASF blocks
 * (0x06000000-0x06000147) and the xHC's Supported Protocol (0x06018040)
 * and USB Legacy Support (0x06018370) capabilities are ti-k3-usbss
 * (hw/misc/ti-k3-usbss.c), the last two mapped into the xHC's window;
 * OTGIRQ_OUT_0 goes to GIC SPI_IN_152 (GIC SPI 120; the GIC's tap makes it
 * the CLEC's SOC_EVENTS_IN_152), MAIN2MCU_LVL_INTRTR0 IN_152 and the MAIN
 * R5FSS0-2 cores' INTR_IN_280, ASF_INT_NONFATAL_OUT_0 / ASF_INT_FATAL_OUT_0
 * to ESM0 events 124 / 125 (appendix sheet 2, 002-interrupts-outputs
 * usb0); DEVICE_CTRL DEV_WAKEUP is ORed into USB0_IRQ_OUT_7 ("irq_intr[7]").
 * The controller's xHC (0x06010000, TI dts reg
 * "xhci") is QEMU's sysbus-xhci with TI's layout and sizes from workbook
 * sheet 245_USB0 (..._XHCI_REGISTER_BLOCK_*): HCIVERSION_CAPLENGTH
 * 1000080h (CAPLENGTH 80h), HCSPARAMS1 2000840h (64 slots, 8 interrupters,
 * 2 ports), RTSOFF 2000h, DBOFF 3000h, HCCPARAMS xECP 2000h dwords (8000h),
 * PORTSC1USB2 at 480h and PORTSC1USB3 at 490h (port 1 USB2, port 2 USB3;
 * XECP_SUPP_USB2_CAP2 30190101h: port offset 1, XECP_SUPP_USB3_CAP2
 * 10000102h: port offset 2). In the xECP list from 8000h the two Supported
 * Protocol capabilities and USB Legacy Support are ti-k3-usbss's; TI's
 * Cadence capabilities stay with the register stub, which serves TI's
 * reset values (a container's holes show the stub below), as do the
 * device controller (0x06020000) and the USB2 PHY (0x04108000).
 * Interrupts (TRM appendix, interrupt outputs, USB0): USB0_IRQ_OUT_0..7
 * to COMPUTE_CLUSTER0_GIC500SS_SPI_IN_128..135 (GIC SPI 96..103), one per
 * interrupter; HOST_SYSTEM_ERROR_OUT_0 (SPI_IN_782) never rises (no
 * system error modelled).
 * DMA: the xHC is a 64-bit bus master on the SoC's address space (TI dts:
 * dma-coherent, no IOMMU).
 * Limits (known deviations from TI's resets, not readings): HCSPARAMS2
 * (TI 4200054h: 32 scratchpad buffers, up to 32 event ring segments),
 * HCSPARAMS3 (TI 40001h), the flag bits of HCCPARAMS (TI 73C9h in bits
 * 15:0) and HCCPARAMS2 (TI 8h) read QEMU's xHCI's values (Fh, 0, 7001h,
 * 0): it keeps no scratchpad and takes one event ring segment only, so it
 * does not offer more (an ERSTSZ above 1 halts it with HSE). PORTPMSC1USB2,
 * PORTPMSC1USB3 and PORT1HLPMC read 0 and take no write (no link power
 * management); IMOD is stored with no moderation; MFINDEX counts from the
 * last reset or run also while halted; DNCTRL is stored and no device
 * notification ever comes (QEMU's USB devices send none).
 * HW-VERIFY(usb): an HCRST completes at once: USBCMD reads 0 (HCRST cleared), every operational, port and runtime register its reset (QEMU's xHCI) and USBSTS its reset with CNR as it was (0 once host mode is on); TI: sheet 245 USBCMD HCRST (the controller clears it to 0 once its reset has finished, no duration given) and USBSTS CNR (stays 0 from then until the next chip hardware reset); check: EVM, Linux up with USB0 in host mode: devmem2 0x06010080 w 0 (stop), wait for 0x06010084 bit 0, devmem2 0x06010080 w 2 and read 0x06010080 and 0x06010084 at once: 0 and 0x1 if the model is right
 * HW-VERIFY(usb): R/S written 0 sets USBSTS.HCH at once, and a Save or Restore State (CSS or CRS written 1 with HCH 1) completes at once, so SSS and RSS never read 1 (a Restore with nothing saved sets SRE, QEMU's xHCI); TI: sheet 245 USBCMD R/S ("The xHC shall halt within 16 ms after software clears the Run/Stop bit"), USBSTS HCH, SSS/RSS ("remain '1' while the xHC saves / restores its internal state"), no duration for a save or restore; check: EVM, Linux up with USB0 in host mode (xHC running): devmem2 0x06010080 w 0; devmem2 0x06010084 on one shell line: bit 0 = 1; then devmem2 0x06010080 w 0x100; devmem2 0x06010084: bit 8 = 0 if the model is right
 * HW-VERIFY(usb): PORTSC's PIC (bits 15:14) stores what software writes, keeps it across a connect or disconnect, and drives nothing (no port indicators); TI: sheet 245 PORTSC1USB2/PORTSC1USB3 give PIC R/W while HCCPARAMS (200073C9h) has PIND 0, for which the xHCI specification makes PIC RsvdP; check: EVM, U-Boot, USB0 host on, nothing on the port: mw.l 0x06010480 0x0000c200; md.l 0x06010480 1: bits 15:14 = 11 if the model is right
 * HW-VERIFY(usb): the xHC's capability registers take 8- to 32-bit reads, its operational and runtime registers 32- and 64-bit accesses, its port and doorbell registers 32-bit ones, any other access being a bus error (QEMU's xHCI); TI: sheet 245 gives 32-bit registers, silent on other access sizes; check: EVM, U-Boot, host on: md.w 0x06010084 1 (16-bit read of USBSTS) against md.l 0x06010084 1
 */
#define J784S4_USBSS0_CMN_BASE  0x04104000ULL
#define J784S4_USB0_INJ_BASE    0x02a10000ULL
#define J784S4_USB0_BASE        0x06000000ULL
#define J784S4_USB0_XHCI_OFF    0x10000
#define J784S4_USB0_XHCI_SIZE   0x10000
#define J784S4_USB0_IRQ_SPI     96
#define J784S4_USB0_IRQ_LVL     128     /* MAIN2MCU_LVL_INTRTR0 IN_128-135 */
#define J784S4_USB0_IRQ_VIM     281     /* MAIN R5FSSx_COREy_INTR_IN_281-288 */
#define J784S4_USB0_OTGIRQ_SPI  120     /* GIC500SS SPI_IN_152 */
#define J784S4_USB0_OTGIRQ_LVL  152     /* MAIN2MCU_LVL_INTRTR0 IN_152 */
#define J784S4_USB0_OTGIRQ_VIM  280     /* MAIN R5FSSx_COREy_INTR_IN_280 */
#define J784S4_USB0_ASF_ESM     124     /* ESM0 124 nonfatal, 125 fatal */
/*
 * USB0's module reset: MAIN PSC0 LPSC_USB_0 (20, TRM 5.2.2 Table 5-11),
 * psc_mod_mnlp_usb_0_rst_mod_g to USB3P0SS_0's rst_mod_g_rst_n (5.3.2);
 * TRM 12.2.4.3.2: preset_n comes from it and pwrup_rst_n "goes to the
 * default asserted state when mod_g_rst_n reset is asserted". The PSC's
 * "lpsc-mrst" pulse (SwRstDisable, SyncReset) resets ti-k3-usbss whole
 * (USBSS_CMN with PWRUP_RST_N 0, RAMS_INJ_CFG, the OTG and ASF blocks) and
 * the xHC: what software's power-off and power-on of USB0 give.
 * HW-VERIFY(usb): the module reset of MAIN PSC0 LPSC 20 (LPSC_USB_0 entering SwRstDisable or SyncReset) puts USBSS_CMN (STATIC_CONFIG, PHY_TEST, DEVICE_CTRL, USB3P0SS_W1 with PWRUP_RST_N 0), RAMS_INJ_CFG, the controller's OTG and ASF blocks and the whole xHC back to their reset, while the USB2 PHY, the device controller and the xHC's Cadence xECP registers (the register stub) keep their values; TI: TRM 12.2.4.3.2 (preset_n from mod_g_rst_n; pwrup_rst_n "goes to the default asserted state when mod_g_rst_n reset is asserted"), 5.3.2 (psc_mod_mnlp_usb_0_rst_mod_g to rst_mod_g_rst_n, the controller registers' Reset Source), RAMS_INJ_CFG's Reset Source rst_n and the PHY's usb2_sync_preset_n not tied to an LPSC; check: U-Boot on the EVM: mw.l 0x04104008 0x81; mw.l 0x04104004 0x00010201; PSC0 MDCTL20 (0x00400A50) = 0 and PTCMD (0x00400120) = 1, wait for PTSTAT (0x00400128) bit 0 clear; MDCTL20 = 3, PTCMD = 1; md.l 0x04104004 1: 0x00010000 and md.l 0x04104008 1: 0x00000080 if the model is right
 */
#define J784S4_USB0_LPSC        20

static bool ti_j784s4_realize_usbss(TIJ784S4State *s, Error **errp)
{
    MemoryRegion *sysmem = get_system_memory();
    DeviceState *d = qdev_new(TYPE_TI_K3_USBSS);
    SysBusDevice *sbd = SYS_BUS_DEVICE(d);
    DeviceState *x = qdev_new(TYPE_XHCI_SYSBUS);
    SysBusDevice *xsbd = SYS_BUS_DEVICE(x);
    DeviceState *irq7 = qdev_new(TYPE_OR_IRQ);
    MemoryRegion *xmr;
    int i;

    object_property_add_child(OBJECT(s), "usb0-xhci", OBJECT(x));
    qdev_prop_set_uint32(x, "p2", 1);
    qdev_prop_set_uint32(x, "p3", 1);
    qdev_prop_set_bit(x, "usb2-first", true);
    qdev_prop_set_uint32(x, "intrs", 8);
    qdev_prop_set_uint32(x, "slots", 64);
    qdev_prop_set_uint32(x, "cap-length", 0x80);
    qdev_prop_set_uint32(x, "rtsoff", 0x2000);
    qdev_prop_set_uint32(x, "dboff", 0x3000);
    qdev_prop_set_uint32(x, "xecp", 0x8000);
    qdev_prop_set_uint32(x, "regs-size", J784S4_USB0_XHCI_SIZE);
    /*
     * Route IDs, the appendix's Route ID sheet (008): USB0 MSTR0 304,
     * MSTW0 305; the xHC's ring, context and event DMA carries them, so
     * CBASS_HC2_0's USB0 ISCs (0x4589A000/0x4589A400) set its Priv-ID,
     * secure and priv for the firewalls and the null-error loggers
     */
    qdev_prop_set_uint16(x, "requester-id-rd", ti_k3_routeid_requester(304));
    qdev_prop_set_uint16(x, "requester-id-wr", ti_k3_routeid_requester(305));
    object_property_set_link(OBJECT(x), "dma", OBJECT(sysmem), &error_abort);
    if (!sysbus_realize_and_unref(xsbd, errp)) {
        return false;
    }
    /* USB0_IRQ_OUT_7: the xHC's interrupter 7 or DEVICE_CTRL DEV_WAKEUP */
    object_property_add_child(OBJECT(s), "usb0-irq7-or", OBJECT(irq7));
    qdev_prop_set_uint16(irq7, "num-lines", 2);
    if (!qdev_realize_and_unref(irq7, NULL, errp)) {
        return false;
    }
    qdev_connect_gpio_out(irq7, 0, qdev_get_gpio_in(DEVICE(&s->gic),
                                                   J784S4_USB0_IRQ_SPI + 7));
    for (i = 0; i < 8; i++) {
        sysbus_connect_irq(xsbd, i, i == 7 ? qdev_get_gpio_in(irq7, 0) :
                           qdev_get_gpio_in(DEVICE(&s->gic),
                                            J784S4_USB0_IRQ_SPI + i));
    }
    xmr = sysbus_mmio_get_region(xsbd, 0);
    memory_region_add_subregion(sysmem, J784S4_USB0_BASE +
                                J784S4_USB0_XHCI_OFF, xmr);

    object_property_add_child(OBJECT(s), "usbss0-ctrl", OBJECT(d));
    object_property_set_link(OBJECT(d), "xhci", OBJECT(x), &error_abort);
    qdev_connect_gpio_out_named(d, "xhci-cnr", 0,
                                qdev_get_gpio_in_named(x, "cnr", 0));
    qdev_connect_gpio_out_named(d, "dev-wakeup", 0,
                                qdev_get_gpio_in(irq7, 1));
    qdev_connect_gpio_out_named(d, "otg-irq", 0,
                                qdev_get_gpio_in(DEVICE(&s->gic),
                                                 J784S4_USB0_OTGIRQ_SPI));
    for (i = 0; i < 2; i++) {
        qdev_connect_gpio_out_named(d, "asf-int", i,
                                    qdev_get_gpio_in(s->esm[TI_J784S4_ESM_MAIN],
                                                     J784S4_USB0_ASF_ESM + i));
    }
    if (!sysbus_realize_and_unref(sbd, errp) ||
        !ti_j784s4_irq_add_sink(s, d, "otg-irq", 0,
                                ti_j784s4_intr_input(s,
                                        TI_J784S4_INTR_MAIN2MCU_LVL,
                                        J784S4_USB0_OTGIRQ_LVL),
                                "usb0-otgirq", errp) ||
        !ti_j784s4_r5_vim_sinks(s, d, "otg-irq", 0, -1,
                                J784S4_USB0_OTGIRQ_VIM, "usb0-otgirq",
                                errp)) {
        return false;
    }
    memory_region_add_subregion(sysmem, J784S4_USBSS0_CMN_BASE,
                                sysbus_mmio_get_region(sbd, 0));
    memory_region_add_subregion(sysmem, J784S4_USB0_BASE,
                                sysbus_mmio_get_region(sbd, 1));
    memory_region_add_subregion(sysmem, J784S4_USB0_INJ_BASE,
                                sysbus_mmio_get_region(sbd, 2));
    memory_region_add_subregion(xmr, TI_K3_USBSS_XECP_OFF,
                                sysbus_mmio_get_region(sbd, 3));
    memory_region_add_subregion(xmr, TI_K3_USBSS_LEG_OFF,
                                sysbus_mmio_get_region(sbd, 4));
    {
        DeviceState *mrst[] = { d, x };

        j784s4_module_reset_connect(&s->main_psc, J784S4_USB0_LPSC, mrst,
                                    ARRAY_SIZE(mrst));
    }
    /*
     * USB0_IRQ_OUT_0-7 also go to MAIN2MCU_LVL_INTRTR0 IN_128-135 and to
     * R5FSS0-2 COREy INTR_IN_281-288 (appendix sheet 2, usb0.md; not to
     * the MCU R5FSS0). Line 7 is the OR of interrupter 7 and DEV_WAKEUP.
     */
    for (i = 0; i < 8; i++) {
        DeviceState *src = i == 7 ? irq7 : x;
        const char *gpio = i == 7 ? NULL : SYSBUS_DEVICE_GPIO_IRQ;
        int n = i == 7 ? 0 : i;
        char what[32];

        snprintf(what, sizeof(what), "usb0-irq%d-lvl", i);
        if (!ti_j784s4_irq_add_sink(s, src, gpio, n,
                                    ti_j784s4_intr_input(
                                        s, TI_J784S4_INTR_MAIN2MCU_LVL,
                                        J784S4_USB0_IRQ_LVL + i),
                                    what, errp)) {
            return false;
        }
        snprintf(what, sizeof(what), "usb0-irq%d", i);
        if (!ti_j784s4_r5_vim_sinks(s, src, gpio, n, -1,
                                    J784S4_USB0_IRQ_VIM + i, what, errp)) {
            return false;
        }
    }
    return true;
}

/*
 * The video codecs' host interfaces (ti-k3-wave521,
 * hw/misc/ti-k3-wave521.c): CODEC0_VPU and CODEC1_VPU (TRM Table 2-1,
 * 64 KB each), over the "vpu0"/"vpu1" blocks of the unmodelled map.
 * CODEC0/1_VPU_WAVE521CL_INTR_OUT_0 (appendix sheet 2,
 * 002-interrupts-outputs codec0/codec1) go to GIC500SS SPI_IN_214/215
 * (TI's dtb GIC_SPI 182/183; the GIC's tap also makes them the CLEC's
 * SOC_EVENTS_IN_214/215), MAIN2MCU_LVL_INTRTR0 IN_263/264 and the MAIN
 * R5FSS0-2 cores' INTR_IN_89/90. The V-CPU's boot and query handshakes
 * only: no decode or encode. TDA4xP has CODEC0 only (see the
 * HW-VERIFY(bus) mark at j784s4_create_unimplemented()). Module reset:
 * MAIN PSC0 LPSC 114 (CODEC0, PD 35) and LPSC 99 (CODEC1, PD 26), TRM
 * 5.2.2 Table 5-11 (TISCI devices 241/242, ti-dmsc-j784s4-psc.c): the
 * LPSC entering SwRstDisable or SyncReset resets the VPU's host interface
 * (its registers, the V-CPU stopped, the interrupt line low).
 */
static bool ti_j784s4_realize_codecs(TIJ784S4State *s, Error **errp)
{
    static const struct {
        const char *name;
        hwaddr base;
        int spi;
        unsigned lvl;
        int vim;
        unsigned lpsc;
    } codec[] = {
        { "codec0", 0x04210000ULL, 182, 263, 89, 114 },
        { "codec1", 0x04220000ULL, 183, 264, 90, 99 },
    };

    for (int i = 0; i < ARRAY_SIZE(codec); i++) {
        DeviceState *d;
        SysBusDevice *sbd;

        if (i == 1 && (s->variant == TI_J784S4_VARIANT_TDA4XP ||
                       !s->has_codec1)) {
            continue;
        }
        d = qdev_new(TYPE_TI_K3_WAVE521);
        sbd = SYS_BUS_DEVICE(d);
        object_property_add_child(OBJECT(s), codec[i].name, OBJECT(d));
        if (!sysbus_realize_and_unref(sbd, errp)) {
            return false;
        }
        memory_region_add_subregion(get_system_memory(), codec[i].base,
                                    sysbus_mmio_get_region(sbd, 0));
        sysbus_connect_irq(sbd, 0,
                           qdev_get_gpio_in(DEVICE(&s->gic), codec[i].spi));
        if (!ti_j784s4_irq_add_sink(s, d, SYSBUS_DEVICE_GPIO_IRQ, 0,
                                    ti_j784s4_intr_input(s,
                                        TI_J784S4_INTR_MAIN2MCU_LVL,
                                        codec[i].lvl),
                                    codec[i].name, errp) ||
            !ti_j784s4_r5_vim_sinks(s, d, SYSBUS_DEVICE_GPIO_IRQ, 0, -1,
                                    codec[i].vim, codec[i].name, errp)) {
            return false;
        }
        {
            DeviceState *mrst[] = { d };

            j784s4_module_reset_connect(&s->main_psc, codec[i].lpsc, mrst, 1);
        }
    }
    return true;
}

/*
 * The GPU wrapper's registers (ti-j784s4-gpu, hw/misc/ti-j784s4-gpu.c):
 * TRM Table 2-1 AEP_GPU_BXS464_WRAP0_CORE_MMRS 0x4E20000000, over the
 * catch-all map. Its core clock is the DMSC's 181/1 (GPU_PLL_CLK), its
 * general purpose and power control pins are in MAIN CTRL_MMR0, its SoC
 * timer is the GTC. Interrupts (TI appendix, 002-interrupts-outputs):
 * GPU_SAFETY_IRQ_OUT_0 to ESM0 event 128; GPU_PWRCTRL_REQ_OUT_0 and
 * OS_IRQ_OUT_0-3 each to a GIC SPI_IN (60, 56-59: INTID n, QEMU GIC input
 * n - 32; the CLEC hears them there), a MAIN2MCU_LVL_INTRTR0 input (316,
 * 312-315) and the MAIN R5Fs' input (44, 40-43). Linux's gpu node takes
 * OS_IRQ_OUT_0 as GIC_SPI 24.
 */
#define J784S4_GPU_BASE             0x4e20000000ULL
#define J784S4_GPU_SAFETY_ESM       128
#define J784S4_GPU_FIRST_MAIN_R5    2   /* s->r5[]: after the MCU's two */
#define J784S4_GPU_LPSC             86  /* LPSC_gpucom, TRM Table 5-11 */

/*
 * MAIN PSC0 LPSC 86's module reset ("lpsc-mrst", rising edge): LPSC_gpucom
 * controls "GPU_BXS464_WRAP0_GPU_SS_0, RTI15" (TRM 5.2.2 Table 5-11); the
 * GPU is reset here, RTI15 by its own sink on the LPSC's "lpsc-rst" pulse
 * (ti_j784s4_realize_timers(): every RTI with its LPSC).
 */
static void ti_j784s4_gpu_mrst(void *opaque, int n, int level)
{
    TIJ784S4State *s = opaque;

    if (level) {
        ti_j784s4_gpu_module_reset(&s->gpu);
    }
}

/* GPU output @out to SPI_IN @intid, MAIN2MCU input @m2m and R5F input @vim */
static bool ti_j784s4_gpu_irq(TIJ784S4State *s, int out, unsigned intid,
                              unsigned m2m, unsigned vim, Error **errp)
{
    g_autofree char *name = g_strdup_printf("gpu-irq%d-split", out);
    DeviceState *split;
    qemu_irq dst[8];
    int n = 0;

    dst[n++] = qdev_get_gpio_in(DEVICE(&s->gic), intid - 32);
    dst[n++] = ti_j784s4_intr_input(s, TI_J784S4_INTR_MAIN2MCU_LVL, m2m);
    for (int c = J784S4_GPU_FIRST_MAIN_R5;
         c < s->r5f_num && n < ARRAY_SIZE(dst); c++) {
        dst[n++] = qdev_get_gpio_in(DEVICE(&s->r5[c].vim), vim);
    }
    split = qdev_new(TYPE_SPLIT_IRQ);
    object_property_add_child(OBJECT(s), name, OBJECT(split));
    qdev_prop_set_uint16(split, "num-lines", n);
    if (!qdev_realize_and_unref(split, NULL, errp)) {
        return false;
    }
    for (int i = 0; i < n; i++) {
        qdev_connect_gpio_out(split, i, dst[i]);
    }
    sysbus_connect_irq(SYS_BUS_DEVICE(&s->gpu), out,
                       qdev_get_gpio_in(split, 0));
    return true;
}

static bool ti_j784s4_realize_gpu(TIJ784S4State *s, Error **errp)
{
    static const uint32_t cmmr[] = {
        TI_J784S4_GPU_CMMR_GP_IN_REQ, TI_J784S4_GPU_CMMR_GP_IN_ACK,
        TI_J784S4_GPU_CMMR_GP_OUT_REQ, TI_J784S4_GPU_CMMR_GP_OUT_ACK,
        TI_J784S4_GPU_CMMR_PWR_REQ, TI_J784S4_GPU_CMMR_PWR_ACK,
    };
    DeviceState *d;
    SysBusDevice *sbd;

    /*
     * TDA4AH88/TDA4AP88 (property has-gpu off; SPRSP79D Table 4-1 GPU "No"):
     * no GPU wrapper. Its window stays with the catch-all map, as the
     * TDA4xP cuts leave C71SS3's, DDRSS3's and CODEC1's; the GPU0_* pins
     * in CTRL_MMR0 stay plain registers; LPSC 86-88 (PD_GPUCOM,
     * PD_GPUCORE, TRM 5.2.2 Table 5-11) stay as on every part: TI gives
     * no PSC behaviour for a module a part lacks. The GPU's PBIST
     * (0x033a0000), bandwidth limiters (0x48006000/0x48007000) and
     * timeout gasket (0x02616000) stay too, as C71SS3's PBIST does on
     * TDA4xP.
     * HW-VERIFY(gpu): on a TDA4AH88 or TDA4AP88 the GPU's address 0x4e20000000 behaves as unmapped space (logged, reads 0, writes dropped), while its PBIST, bandwidth limiters, timeout gasket and PSC domains PD_GPUCOM/PD_GPUCORE (LPSC 86-88) answer as on TDA4VH88; TI: SPRSP79D Table 4-1 gives the parts GPU "No", the TRM (one for the family) gives no behaviour for a block a part lacks (5.1.2.13: DEVICE_FEATUREx shows whether a module is enabled); check: on a TDA4AH88 board in U-Boot md.q 0x4e20000020 1 (CORE_ID; 002400350068031c on TDA4VH88): note value or abort, and the PSC's MDSTAT for LPSC 86 (md.l 0x00400958 1) after a request to enable it
     */
    if (!s->has_gpu) {
        return true;
    }
    d = DEVICE(&s->gpu);
    sbd = SYS_BUS_DEVICE(d);
    object_property_set_link(OBJECT(d), "ctrlmmr", OBJECT(s->main_ctrlmmr),
                             &error_abort);
    object_property_set_link(OBJECT(d), "gtc", OBJECT(&s->gtc), &error_abort);
    qdev_connect_clock_in(d, "clk", qdev_get_clock_out(DEVICE(&s->dmsc),
                                                       "clk-out-181-1"));
    if (!sysbus_realize(sbd, errp)) {
        return false;
    }
    memory_region_add_subregion(get_system_memory(), J784S4_GPU_BASE,
                                sysbus_mmio_get_region(sbd, 0));
    for (int i = 0; s->main_ctrlmmr && i < ARRAY_SIZE(cmmr); i++) {
        ti_k3_ctrlmmr_rw_set_modelled(TI_K3_CTRLMMR(s->main_ctrlmmr),
                                      cmmr[i]);
    }

    qdev_connect_gpio_out_named(DEVICE(&s->main_psc), "lpsc-mrst",
                                J784S4_GPU_LPSC,
                                qemu_allocate_irq(ti_j784s4_gpu_mrst, s, 0));
    sysbus_connect_irq(sbd, TI_J784S4_GPU_IRQ_SAFETY,
                       qdev_get_gpio_in(s->esm[TI_J784S4_ESM_MAIN],
                                        J784S4_GPU_SAFETY_ESM));
    if (!ti_j784s4_gpu_irq(s, TI_J784S4_GPU_IRQ_PWRCTRL, 60, 316, 44, errp)) {
        return false;
    }
    for (int i = 0; i < TI_J784S4_GPU_NUM_OS_IRQ; i++) {
        if (!ti_j784s4_gpu_irq(s, TI_J784S4_GPU_IRQ_OS0 + i, 56 + i,
                               312 + i, 40 + i, errp)) {
            return false;
        }
    }
    return true;
}

/*
 * UFS0 (hw/ufs/cdns-ufshc.c): TI's subsystem wrapper UFS_SYSCFG_SS_CFG at
 * 0x04e80000 (ti-j721e-ufs-ss) and the Cadence UFSHCI 2.1 host controller
 * UFS_P2A_WRAP_CFG_VBP_UFSHCI at 0x04e84000 (cdns-ufshc), as in TI's EVM
 * dtb (ufs-wrapper@4e80000, status "okay"; ufs@4e84000). No UFS device on
 * the link yet: link startup fails cleanly. UFS0_UFS_INTR_OUT_0 (appendix
 * sheet 2, 002-interrupts-outputs ufs0) goes to GIC SPI_IN_49 (dtb
 * GIC_SPI 17), the CLEC's SOC_EVENTS_IN_49 (through the GIC SPI tap,
 * ti_j784s4_gic_spi_tap(), which gives the CLEC every GIC SPI input: no
 * sink of its own), MAIN2MCU_LVL_INTRTR0 IN_218
 * and R5FSSx_COREy_INTR_IN_119; UFS0_UFS_INTR_NONFATAL_OUT_0 / _FATAL_OUT_0
 * (the ASF) to ESM0 events 94 / 95. The ECC aggregator (0x02a28000, ESM0
 * 96/97) is ti-k3-safety's (j784s4_periph_ecc[]); UFS_IPS_TCLK_ERR_INJ_CFG
 * (0x02a2a000) is not modelled.
 */
#define J784S4_UFS0_SS_BASE     0x04e80000ULL
#define J784S4_UFS0_HC_BASE     0x04e84000ULL
#define J784S4_UFS0_SPI         17

static bool ti_j784s4_realize_ufs(TIJ784S4State *s, Error **errp)
{
    MemoryRegion *sysmem = get_system_memory();
    DeviceState *ss, *hc;
    DeviceState *esm = s->esm[TI_J784S4_ESM_MAIN];

    /*
     * The AM69 parts (has-ufs off; SPRSP92F Table 4-1 "UFS 2L" "No"): no
     * UFS0, its two windows left to the catch-all map; its ECC aggregator
     * and LPSC stay, as VPAC1's do on TDA4xPE4. TI's SK-AM69 dtb leaves
     * ufs-wrapper@4e80000 disabled.
     * HW-VERIFY(ufs): on the AM69 parts UFS0 is absent: DEVICE_FEATURE6 (0x43000078) bit 0 UFS0 reads 0 and the UFS wrapper (0x04e80000) and host controller (0x04e84000) behave as unmapped; TI: SPRSP92F Table 4-1 gives every AM69 part UFS "No", workbook sheet 76 gives the field reset X (efuse), no part's value, the TRM gives no behaviour for a block a part lacks; check: on an SK-AM69 U-Boot md.l 0x43000078 1 (bit 0) and md.l 0x04e84000 1: note value or abort
     */
    if (!s->has_ufs) {
        return true;
    }
    ss = qdev_new(TYPE_TI_J721E_UFS_SS);
    hc = qdev_new(TYPE_CDNS_UFSHC);
    object_property_add_child(OBJECT(s), "ufs0-wrapper", OBJECT(ss));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(ss), errp)) {
        return false;
    }
    memory_region_add_subregion(sysmem, J784S4_UFS0_SS_BASE,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(ss), 0));
    object_property_add_child(OBJECT(s), "ufs0", OBJECT(hc));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(hc), errp)) {
        return false;
    }
    memory_region_add_subregion(sysmem, J784S4_UFS0_HC_BASE,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(hc), 0));
    qdev_connect_gpio_out_named(hc, "asf-int", 0,
                                qdev_get_gpio_in(esm, 94));
    qdev_connect_gpio_out_named(hc, "asf-int", 1,
                                qdev_get_gpio_in(esm, 95));
    return ti_j784s4_irq_add_sink(s, hc, SYSBUS_DEVICE_GPIO_IRQ, 0,
                                  qdev_get_gpio_in(DEVICE(&s->gic),
                                                   J784S4_UFS0_SPI),
                                  "ufs0-gic", errp) &&
           ti_j784s4_irq_add_sink(s, hc, SYSBUS_DEVICE_GPIO_IRQ, 0,
                                  ti_j784s4_intr_input(s,
                                      TI_J784S4_INTR_MAIN2MCU_LVL, 218),
                                  "ufs0-lvl", errp) &&
           ti_j784s4_r5_vim_sinks(s, hc, SYSBUS_DEVICE_GPIO_IRQ, 0, -1, 119,
                                  "ufs0", errp);
}

/*
 * The three CPSW (ti-k3-cpsw, hw/net/ti-k3-cpsw.c).
 *
 * The two CPSW2G of TI's dtb
 * (k3-j784s4-evm.dtb, SDK 11.02.02.05; docs/j784s4/blocks/cpsw/model.md):
 * MCU_CPSW0 at
 * 0x46000000 on the MCU NAVSS UDMAP (PSI-L TX 0xf000-0xf007, RX 0x7000)
 * and main CPSW1 at 0x0c200000 on main_udmap (0xc640-0xc647, 0x4640),
 * 2 MiB each, one MAC port with a DP83867 at MDIO address 0. GIC SPIs
 * (STAT_PEND, MDIO_PEND, CPTS EVNT_PEND): 856-858 and 19-21 (TRM
 * appendix "Interrupts (inputs)"; the dtb's cpts nodes give 858 and 21).
 * CPSW9G (main_cpsw0) at 0x0c000000 on main_udmap: 8 MAC ports, PSI-L
 * TX 0xca00-0xca07, RX 0x4a00 (TI 11.02.18 k3-psil-j784s4.c), GIC SPIs
 * 14-16, ALE 1024 entries with STATUS 0x80000C01 (96 policers), IDVERs of
 * sheet 70 (NUSS 0x6BA03102, CPSW_NU 0x6BA82902, CPTS 0x4E8A010C;
 * docs/j784s4/blocks/cpsw/model.md). TI's plain dtb leaves it disabled; TI's
 * quad-port overlay enables
 * ports 5-8 with PHYs at MDIO 0x11, 0x12, 0x10, 0x13 (the soc's
 * cpsw_phy[], settable by the board); ports 1-4 have no PHY and no
 * link. Those four are VSC8514 models (the quad-port board's PHY,
 * inferred). A board (the machine's cpsw*-port*-phy* properties) may
 * give any port another PHY: DP83867, VSC8514, a generic-phy variant
 * (base-t, base-t1, c45-multigig) or none (a fixed link).
 * -nic options in a fixed order, not the dtb's aliases (the NICs are bound
 * here, the dtb is read at reset, and TI's overlays move the aliases):
 * the first is MCU_CPSW0 port 1, the second main CPSW1 port 1, the third
 * to tenth CPSW9G ports 1-8.
 * MCU_CPSW0 needs the MCU NAVSS UDMAP (a child "mcu-udmap" of the SoC).
 * Without it MCU_CPSW0 stays an unimplemented region and the first -nic
 * is claimed and left unused (with a warning), so the alias order holds:
 * a model there with no DMA controller sends TI's kernel into an endless
 * deferred-probe loop (each attempt binds the MDIO bus and PHY, which
 * triggers the next; measured: 2231 probes in 150 s and no init), while the unimplemented
 * region fails its probe at the ALE once, as before.
 */
static const struct {
    const char *name;
    hwaddr base;
    uint32_t psil_tx;
    uint32_t psil_rx;
    int spi[3];
    uint32_t num_ports;
    uint32_t ale_entries;
    uint32_t ale_status;
    uint32_t nuss_idver;
    uint32_t nu_idver;
    uint32_t cpts_idver;
    uint64_t cppi_hz;   /* ale-clock-hz; 0: the device's default */
} j784s4_cpsw[] = {
    /* MCU_CPSW2_0 CPPI_ICLK: MCU_SYSCLK0 / 3, 333 MHz (TRM Table 5-35) */
    /* HW-VERIFY(cpsw): PSI-L threads: CPSW9G source 4A00h (destinations CA00h-CA07h), CPSW1 4640h (C640h-C647h), MCU_CPSW0 7000h (F000h-F007h), as TI Linux k3-psil-j784s4.c has them; TI: TRM Table 10-141 gives CPSW9G 4A00h and CPSW2G 4640h but Tables 10-143 and 10-147 swap them (CPSW9G_STRM 17984 = 4640h, CPSW2G_STRM 19008 = 4A40h), and no TI text gives MCU_CPSW0's threads; check: implied by TI's Linux networking on the EVM; directly: from a TISCI client send TISCI_MSG_RM_PSIL_PAIR (0x1280, nav_id 280 = NAVSS0) with src_thread 0x4A00 and a main UDMA rchan thread as dst, enable the channel and send a frame into a CPSW9G port: packets arriving on that channel confirm 4A00h; the same pairing with 0x4640 must deliver CPSW1's traffic instead */
    { "mcu_cpsw",   0x46000000, 0xf000, 0x7000, { 856, 857, 858 },
      1, 64, 0x00000140, 0x6ba02102, 0x6ba82102, 0x4e8a010b, 333333333 },
    { "main_cpsw1", 0x0c200000, 0xc640, 0x4640, { 19, 20, 21 },
      1, 64, 0x00000140, 0x6ba02102, 0x6ba82102, 0x4e8a010b, 0 },
    { "main_cpsw0", 0x0c000000, 0xca00, 0x4a00, { 14, 15, 16 },
      8, 1024, 0x80000c01, 0x6ba03102, 0x6ba82902, 0x4e8a010c, 0 },
};

/* The board's PHY per port (cpsw_phy) as the CPSW's phy-* arrays. */
static void ti_j784s4_set_cpsw_phys(DeviceState *d, const TIJ784S4PhyConf *c,
                                    unsigned num_ports)
{
#define J784S4_PHY_FIELDS(X) \
    X(addr, "phy-addrs") X(type, "phy-types") X(id, "phy-ids") \
    X(pma_id, "phy-pma-ids") X(pcs_id, "phy-pcs-ids") \
    X(an_id, "phy-an-ids") X(speed, "phy-speeds") \
    X(half_duplex, "phy-half-duplex") X(master, "phy-masters") \
    X(mode, "port-modes")
#define J784S4_PHY_ARRAY(f, name) \
    { \
        QList *l = qlist_new(); \
        for (unsigned n = 0; n < num_ports; n++) { \
            qlist_append_int(l, c[n].f); \
        } \
        qdev_prop_set_array(d, name, l); \
    }
    J784S4_PHY_FIELDS(J784S4_PHY_ARRAY)
#undef J784S4_PHY_ARRAY
#undef J784S4_PHY_FIELDS
}

static const struct {
    unsigned index;
    hwaddr base;
} j784s4_serdes[TI_J784S4_SERDES_NUM] = {
    { 0, J784S4_SERDES0_BASE },
    { 1, J784S4_SERDES1_BASE },
    { 2, J784S4_SERDES2_BASE },
    { 4, J784S4_SERDES4_BASE },
};

/*
 * The SERDESes that can drive the CPSW9G's Q/SGMII lane k (1-8), the one
 * that takes it first: CTRL_MMR0 SERDES2_LN2/LN3_CTRL (sheet 76)
 * "Programming this value to 2'b01 also selects SerDes2 to drive the CPSW
 * Lane 0 PIPE interface" (lanes 1-2 over SERDES1's IP1), SERDES4_LNm_CTRL
 * likewise for lanes 5-8 over SERDES2's IP1; lanes 3-4 SERDES1 only.
 */
static const int8_t j784s4_enet_lane_serdes[9][2] = {
    { -1, -1 }, { 2, 1 }, { 2, 1 }, { 1, -1 }, { 1, -1 },
    { 4, 2 }, { 4, 2 }, { 4, 2 }, { 4, 2 },
};

static bool j784s4_enet_lane_locked(TIJ784S4State *s, unsigned k)
{
    for (int i = 0; i < 2; i++) {
        int idx = j784s4_enet_lane_serdes[k][i];

        for (int j = 0; idx >= 0 && j < TI_J784S4_SERDES_NUM; j++) {
            bool locked;

            if (j784s4_serdes[j].index == idx && s->serdes[j] &&
                ti_j7_serdes10g_enet_lane(TI_J7_SERDES10G(s->serdes[j]), k,
                                          &locked)) {
                return locked;
            }
        }
    }
    return false;
}

/*
 * CPSW9G port n's SerDes lock (its CPSGMII STATUS LOCK): the lock of the
 * SERDES lane on its Q/SGMII lane n; a port that CTRL_MMR0 ENETn_CTRL
 * PORT_MODE_SEL makes QSGMII_SUB (6) takes its data from a QSGMII main
 * port's lane, so it has the lock of a main (4) port's lane.
 */
/* HW-VERIFY(serdes): a QSGMII_SUB port (ENETn_CTRL PORT_MODE_SEL 6) reports CPSGMII STATUS LOCK when the lane of any port selected QSGMII (4) is locked; TI: TRM 12.2.2.4.1 and sheet 76 ENETn_CTRL name the modes only, which main port feeds which sub ports silent (TI's Enet board file puts ports 1, 3, 4, 5 on SERDES2 lane 2 IP2 for ENET-EXP-1, Linux's overlay ports 5-8 on lane 2 IP1); check: on the EVM with ETHFW's QSGMII card in ENET-EXP-1 after ETHFW is up: devmem2 0x0C000314 w (port 3 STATUS) reads bit 4 set; write ENET1_CTRL (0x00104044) PORT_MODE_SEL to 3 (SGMII) after the CTRL_MMR kick and read 0x0C000314 again: bit 4 clear means the model is right */
static bool j784s4_cpsw9g_serdes_lock(void *opaque, unsigned port)
{
    TIJ784S4State *s = opaque;
    TIK3CtrlMmrState *mmr = TI_K3_CTRLMMR(s->main_ctrlmmr);
    uint32_t sel = 0;

    ti_k3_ctrlmmr_rw_get(mmr, J784S4_ENET1_CTRL + 4 * (port - 1), &sel);
    if ((sel & 7) != 6) {
        return j784s4_enet_lane_locked(s, port);
    }
    for (unsigned m = 1; m <= J784S4_ENET_CTRL_NUM; m++) {
        uint32_t v = 0;

        ti_k3_ctrlmmr_rw_get(mmr, J784S4_ENET1_CTRL + 4 * (m - 1), &v);
        if ((v & 7) == 4 && j784s4_enet_lane_locked(s, m)) {
            return true;
        }
    }
    return false;
}

/*
 * A CPSW2G's port 1 interface (TRM SPRUJ52E 12.2.1.2.2.1: "selected by
 * configuring ... MODE_SEL in the CTRLMMR_MCU_ENET_CTRL register"): RGMII
 * while MCU_CTRL_MMR0 MCU_ENET_CTRL (MCU_CPSW0, reset 1h RMII) or CTRL_MMR0
 * CPSW2_ENET1_CTRL (CPSW1, reset 2h RGMII) bits 1:0 read 2 (sheet 76: 1
 * RMII, 2 RGMII, 0 and 3 not supported).
 */
static bool j784s4_cpsw2g_rgmii_sel(TIJ784S4State *s, bool mcu)
{
    DeviceState *d = mcu ? s->mcu_ctrlmmr : s->main_ctrlmmr;
    uint32_t sel = 0;

    if (!d) {
        return true;
    }
    ti_k3_ctrlmmr_rw_get(TI_K3_CTRLMMR(d), mcu ? J784S4_MCU_ENET_CTRL :
                         J784S4_CPSW2_ENET1_CTRL, &sel);
    return (sel & 3) == 2;
}

static bool j784s4_mcu_cpsw_rgmii_sel(void *opaque, unsigned port)
{
    return j784s4_cpsw2g_rgmii_sel(opaque, true);
}

static bool j784s4_cpsw1_rgmii_sel(void *opaque, unsigned port)
{
    return j784s4_cpsw2g_rgmii_sel(opaque, false);
}

static bool ti_j784s4_realize_cpsw(TIJ784S4State *s, Error **errp)
{
    Object *mcu = object_resolve_path_component(OBJECT(s), "mcu-udmap");
    Object *udmap[] = {
        mcu ? object_dynamic_cast(mcu, TYPE_TI_K3_UDMAP) : NULL,
        OBJECT(&s->main_udmap),
        OBJECT(&s->main_udmap),
    };
    DeviceState **cpsw[] = { &s->mcu_cpsw, &s->main_cpsw1, &s->main_cpsw0 };

    for (int i = 0; i < ARRAY_SIZE(j784s4_cpsw); i++) {
        DeviceState *d;
        SysBusDevice *sbd;

        if (!udmap[i]) {
            NICInfo *nd = qemu_find_nic_info(TYPE_TI_K3_CPSW, true, NULL);

            if (nd) {
                nd->instantiated = true;
                warn_report("j784s4: %s needs the MCU UDMAP, not modelled: "
                            "the first -nic is unused", j784s4_cpsw[i].name);
            }
            j784s4_unimp(s, get_system_memory(), j784s4_cpsw[i].name,
                         j784s4_cpsw[i].base, 0x200000, UNIMP_PRIO_BLOCK);
            continue;
        }
        d = qdev_new(TYPE_TI_K3_CPSW);
        sbd = SYS_BUS_DEVICE(d);

        qdev_prop_set_uint32(d, "num-ports", j784s4_cpsw[i].num_ports);
        qdev_prop_set_uint32(d, "psil-tx-base", j784s4_cpsw[i].psil_tx);
        qdev_prop_set_uint32(d, "psil-rx-thread", j784s4_cpsw[i].psil_rx);
        qdev_prop_set_uint32(d, "ale-entries", j784s4_cpsw[i].ale_entries);
        qdev_prop_set_uint32(d, "ale-status", j784s4_cpsw[i].ale_status);
        if (j784s4_cpsw[i].num_ports > 1) {
            /* CPSW9G ALE_MOD_VER: sheet 70 row 3E000h, ALE_9g2x1ie 29h 1.5 */
            qdev_prop_set_uint32(d, "ale-mod-ver", 0x00290105);
        }
        qdev_prop_set_uint32(d, "nuss-idver", j784s4_cpsw[i].nuss_idver);
        qdev_prop_set_uint32(d, "nu-idver", j784s4_cpsw[i].nu_idver);
        qdev_prop_set_uint32(d, "cpts-idver", j784s4_cpsw[i].cpts_idver);
        if (i == TI_J784S4_CPSW_9G) {
            /*
             * CPSW9G CPTS (sheet 70): TS_CONFIG 2002h (FIFO 0x20, two
             * GENF), CONTROL bits 17:16, one ESTF per port (TRM
             * 12.2.1.2.7.12).
             */
            qdev_prop_set_uint32(d, "cpts-ts-config", 0x2002);
            qdev_prop_set_uint32(d, "cpts-fifo-depth", 0x20);
            qdev_prop_set_uint32(d, "cpts-num-genf", 2);
            qdev_prop_set_uint32(d, "cpts-num-estf", TI_J784S4_CPSW9G_PORTS);
            qdev_prop_set_bit(d, "cpts-genf-clr", true);
        } else {
            /*
             * CPSW2G CPTS: "There are 32 locations in the event FIFO"
             * (TRM SPRUJ52E 12.2.1.2.7.8; sheet 69 has no TS_CONFIG).
             */
            qdev_prop_set_uint32(d, "cpts-fifo-depth", 32);
        }
        /* CPTS_RFT_CLK from the clock engine: TISCI 63/3, 62/3, 64/3 */
        {
            static const uint16_t rft_dev[] = { 63, 62, 64 };
            g_autofree char *out = g_strdup_printf("clk-out-%u-3",
                                                   rft_dev[i]);

            qdev_connect_clock_in(d, "cpts-rclk",
                                  qdev_get_clock_out(DEVICE(&s->dmsc), out));
        }
        if (j784s4_cpsw[i].base == 0x46000000) {
            /* MCU_CPSW0: TRM 12.2.1.1.1 "Maximum frame size of 2024 bytes" */
            qdev_prop_set_uint32(d, "max-frame", 2024);
        }
        if (j784s4_cpsw[i].cppi_hz) {
            qdev_prop_set_uint64(d, "ale-clock-hz", j784s4_cpsw[i].cppi_hz);
        }
        ti_j784s4_set_cpsw_phys(d, s->cpsw_phy[i], j784s4_cpsw[i].num_ports);
        if (i == TI_J784S4_CPSW_9G) {
            ti_k3_cpsw_set_serdes_lock(d, j784s4_cpsw9g_serdes_lock, s);
        } else {
            ti_k3_cpsw_set_rgmii_sel(d, i == TI_J784S4_CPSW_MCU ?
                                     j784s4_mcu_cpsw_rgmii_sel :
                                     j784s4_cpsw1_rgmii_sel, s);
        }
        object_property_set_link(OBJECT(d), "udmap", udmap[i], &error_abort);
        /* -nic in order: MCU port 1, CPSW1 port 1, CPSW9G ports 1-8 */
        for (unsigned n = 1; n <= j784s4_cpsw[i].num_ports; n++) {
            NICInfo *nd;

            if (i == TI_J784S4_CPSW_9G && s->cpsw9g_peer[n - 1]) {
                NICInfo board = { .netdev = s->cpsw9g_peer[n - 1] };

                /* a board's peer, not a -nic: Linux's MAC or a random */
                ti_k3_cpsw_set_port_nic(d, n, &board);
                continue;
            }
            nd = qemu_find_nic_info(TYPE_TI_K3_CPSW, true, NULL);
            if (nd) {
                ti_k3_cpsw_set_port_nic(d, n, nd);
            }
        }
        object_property_add_child(OBJECT(s), j784s4_cpsw[i].name, OBJECT(d));
        if (!sysbus_realize_and_unref(sbd, errp)) {
            return false;
        }
        memory_region_add_subregion(get_system_memory(), j784s4_cpsw[i].base,
                                    sysbus_mmio_get_region(sbd, 0));
        for (int n = 0; n < 3; n++) {
            sysbus_connect_irq(sbd, n,
                               qdev_get_gpio_in(DEVICE(&s->gic),
                                                j784s4_cpsw[i].spi[n]));
        }
        {
            /* its RAMs' injections (header ECC, protect CRC) */
            Object *agg = object_resolve_path_component(
                OBJECT(s), j784s4_cpsw_ecc_aggr[i].name);

            if (agg) {
                ti_k3_cpsw_set_ecc_aggr(d, TI_K3_SAFETY(agg));
            }
        }
        *cpsw[i] = d;
    }
    return true;
}

/* SERDES0, 1, 2 and 4: SERDES3 doesn't exist on the J784S4. */
static bool ti_j784s4_realize_serdes(TIJ784S4State *s, Error **errp)
{
    for (int i = 0; i < TI_J784S4_SERDES_NUM; i++) {
        DeviceState *dev;
        g_autofree char *name = NULL;

        if (j784s4_serdes[i].index == 2 &&
            s->variant == TI_J784S4_VARIANT_J742S2) {
            /*
             * J742S2: no SERDES2 (SPRSPB4C Table 4-1 note 6, "TDA4xPE6
             * does not support SERDES2 lanes"; Linux k3-j742s2 has no
             * serdes2/serdes_wiz2): left to the catch-all map.
             */
            continue;
        }
        if (j784s4_serdes[i].index == 0 && !s->has_serdes0) {
            /*
             * TDA4VPE4/TDA4APE4 (has-serdes0 off): no SERDES0 either
             * (SPRSPB4C Table 4-1 note 6, "TDA4xPE4 does not support
             * SERDES0 and SERDES2 lanes"): left to the catch-all map.
             * HW-VERIFY(serdes): on TDA4VPE4 and TDA4APE4 SERDES0 and its WIZ (0x05060000) behave as unmapped space (logged, reads 0) and DEVICE_FEATURE3 bit 8 SERDES0 reads 0, as SERDES2 on every J742S2 part; TI: SPRSPB4C Table 4-1 note 6 says the parts do not support SERDES0 and SERDES2 lanes, silent on whether the block is there unused; check: on a TDA4VPE4 board U-Boot md.l 0x4300006c 1 (bit 8) and md.l 0x05060000 1: note value or abort
             */
            continue;
        }
        dev = qdev_new(TYPE_TI_J7_SERDES10G);
        name = g_strdup_printf("serdes%u", j784s4_serdes[i].index);

        object_property_add_child(OBJECT(s), name, OBJECT(dev));
        qdev_prop_set_uint32(dev, "index", j784s4_serdes[i].index);
        /* the lane function selects the WIZ's LANESTS IP_SEL shows */
        object_property_set_link(OBJECT(dev), "ctrl-mmr",
                                 OBJECT(s->main_ctrlmmr), &error_abort);
        qdev_prop_set_uint32(dev, "ln-ctrl", j784s4_serdes[i].index == 4 ?
                             J784S4_SERDES4_LN_CTRL : J784S4_SERDES_LN_CTRL +
                             0x10 * j784s4_serdes[i].index);
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(dev), errp)) {
            return false;
        }
        sysbus_mmio_map(SYS_BUS_DEVICE(dev), 0, j784s4_serdes[i].base);
        if (j784s4_serdes[i].index == 4) {
            sysbus_mmio_map(SYS_BUS_DEVICE(dev), 1, J784S4_SERDES4_DPTX_BASE);
        }
        /*
         * WIZ16B8M4CT3_n PHY_PWR_TIMEOUT_LVL_OUT_0 to ESM0 level inputs
         * 156-159 (n = 0, 1, 2, 4; appendix 002-interrupts-outputs.csv)
         */
        sysbus_connect_irq(SYS_BUS_DEVICE(dev), 0,
                           qdev_get_gpio_in(s->esm[TI_J784S4_ESM_MAIN], 156 +
                               (j784s4_serdes[i].index == 4 ? 3 :
                                j784s4_serdes[i].index)));
        s->serdes[i] = dev;
    }
    return true;
}

/*
 * PCIE0-3 (hw/pci-host/ti-j7-pcie.c, step 1: link state, CP_INTD, the
 * SERDES gate). INTD_CFG 0x02900000, USER_CFG 0x02907000 (+ 0x10000 n),
 * the controller 0x0D000000 + 0x800000 n (TRM Table 2-1); the registers
 * it does not model stay with TI's stub values in the unmodelled map.
 * Outputs to the GIC (appendix 002-interrupts-outputs, SPI_IN_k = INTID
 * k): PCIEn 344 + 12 n + the output number, DPA 666 + n.
 * The CPTS (CPTS_CFG 0x02906000 + 0x10000 n, the device's ti-k3-cpts
 * child; appendix sheets 1 and 2): PCIE_CPTS_PEND is output 10 above
 * (GIC 354 + 12 n); GENF0 -> TIMESYNC_INTRTR0 IN_10 + n, SYNC ->
 * TIMESYNC_INTRTR0 IN_32 + n, COMP -> CMPEVENT_INTRTR0 IN_4 + n;
 * TIMESYNC_INTRTR0 OUT_20 + n -> HW2_TS_PUSH. Not wired: HW1_TS_PUSH
 * (the PCIe core's PTM timer, not modelled) and its copy to
 * TIMESYNC_INTRTR0 IN_20 + n; ESTF (no destination in the appendix).
 */
/* HW-VERIFY(pcie): the SERDES PLL that gates PCIEn's controller registers (TRM 12.2.3.3.1.3) is the PLL0 or PLL1 of any SERDES with a lane whose CTRL_MMR0 SERDESm_LNk_CTRL selects "PCIEn lane k" (Table 12-196), and an access while no such PLL is locked is a bus error to the master (a synchronous external abort on an A72); TI: 12.2.3.3.1.3 says to set up the SERDES PLL before any access to the PCIe core and ECC_AGGR1 configuration registers, an earlier access ending with a read/write status error in CBASS_SLV2, which SERDES
 and what the CPU sees silent; check: on the EVM in U-Boot before any PCIe or SERDES init (SERDES1 POR, md.l 0x05070404 1 bit 31 set or PHY_RESET_N 0x0507040C bit 31 clear), md.l 0x0D000000 1: a "data abort" means the gate is right, 0x010017CD means the controller answers without the PLL */
static bool j784s4_pcie_serdes_ready(void *opaque, unsigned n)
{
    TIJ784S4State *s = opaque;

    for (int j = 0; j < TI_J784S4_SERDES_NUM; j++) {
        if (s->serdes[j] &&
            ti_j7_serdes10g_pcie_pll(TI_J7_SERDES10G(s->serdes[j]), n)) {
            return true;
        }
    }
    return false;
}

static MemTxResult j784s4_pcie_fallback(void *opaque, hwaddr addr,
                                        bool write, uint64_t *value,
                                        unsigned size, MemTxAttrs attrs)
{
    TIJ784S4State *s = opaque;

    return ti_j784s4_unmodelled_dispatch(&s->unmodelled, addr, write, value,
                                         size, attrs);
}

/* CTRL_MMR0 PCIEn_CTRL (sheet 76 4070h + 4n): the controller's straps */
static uint32_t j784s4_pcie_ctrl(void *opaque, unsigned n)
{
    TIJ784S4State *s = opaque;
    uint32_t v = 0;

    ti_k3_ctrlmmr_rw_get(TI_K3_CTRLMMR(s->main_ctrlmmr), 0x4070 + 4 * n, &v);
    return v;
}

/*
 * The PCIEn outputs' copies (appendix sheet 2, pcie0.md-pcie3.md), in the
 * order of TI_J7_PCIE_IRQ_* (legacy, downstream, flr, phy, local, error,
 * link-state, pwr-state, ptm, hot-reset, cpts, dpa): the pulses go to
 * MAIN2MCU_PLS_INTRTR0 IN_k (k > 0 below), the levels PHY, LOCAL and
 * CPTS_PEND to MAIN2MCU_LVL_INTRTR0 IN_k (written -k); each also goes to
 * R5FSS0-2 COREy INTR_IN_vim (not to the MCU R5FSS0). Module reset: MAIN
 * PSC0 LPSC 28 + n (LPSC_PCIE_0-3, PD 0; TISCI devices 332-335): the
 * controller's registers we model and its CPTS.
 */
static const struct {
    int rtr[TI_J7_PCIE_IRQ_NUM];
    int vim[TI_J7_PCIE_IRQ_NUM];
} j784s4_pcie_route[TI_J784S4_PCIE_NUM] = {
    { { 31, 32, 33, -67, -68, 34, 35, 36, 37, 38, -69, 19 },
      { 136, 137, 138, 139, 140, 141, 142, 143, 144, 145, 146, 147 } },
    { { 39, 40, 41, -73, -74, 42, 43, 44, 45, 46, -75, 20 },
      { 301, 302, 303, 304, 305, 306, 307, 308, 309, 310, 311, 312 } },
    { { 47, 48, 49, -76, -77, 50, 51, 52, 53, 54, -78, 21 },
      { 428, 429, 430, 431, 432, 433, 434, 435, 436, 437, 274, 275 } },
    { { 55, 56, 57, -79, -80, 58, 59, 60, 61, 62, -81, 22 },
      { 58, 59, 60, 61, 62, 63, 68, 69, 70, 71, 222, 223 } },
};

static bool ti_j784s4_realize_pcie(TIJ784S4State *s, Error **errp)
{
    DeviceState *ts = DEVICE(&s->intr[TI_J784S4_INTR_TIMESYNC]);
    DeviceState *cmp = DEVICE(&s->intr[TI_J784S4_INTR_CMPEVENT]);
    char what[48];
    bool ok;

    for (unsigned n = 0; n < TI_J784S4_PCIE_NUM; n++) {
        DeviceState *dev = qdev_new(TYPE_TI_J7_PCIE);
        TIJ7PcieState *p = TI_J7_PCIE(dev);
        SysBusDevice *sbd = SYS_BUS_DEVICE(dev);
        g_autofree char *name = g_strdup_printf("pcie%u", n);
        hwaddr intd = 0x02900000ULL + 0x10000ULL * n;
        hwaddr core = 0x0d000000ULL + 0x800000ULL * n;

        object_property_add_child(OBJECT(s), name, OBJECT(dev));
        qdev_prop_set_uint32(dev, "index", n);
        qdev_prop_set_uint64(dev, "intd-base", intd);
        qdev_prop_set_uint64(dev, "user-base", intd + 0x7000);
        qdev_prop_set_uint64(dev, "core-base", core);
        p->serdes_ready = j784s4_pcie_serdes_ready;
        p->fallback = j784s4_pcie_fallback;
        p->ctrl = j784s4_pcie_ctrl;
        p->opaque = s;
        if (!sysbus_realize_and_unref(sbd, errp)) {
            return false;
        }
        sysbus_mmio_map(sbd, 0, intd);
        sysbus_mmio_map(sbd, 1, intd + 0x7000);
        sysbus_mmio_map(sbd, 2, core);
        for (int i = 0; i < TI_J7_PCIE_IRQ_NUM; i++) {
            int intid = i == TI_J7_PCIE_IRQ_DPA ? 666 + n : 344 + 12 * n + i;

            sysbus_connect_irq(sbd, i,
                               qdev_get_gpio_in(DEVICE(&s->gic), intid - 32));
        }
        sysbus_mmio_map(sbd, 3, intd + 0x6000);
        snprintf(what, sizeof(what), "pcie%u-cpts-genf0-timesync", n);
        ok = ti_j784s4_irq_add_sink(s, dev, "genf", 0,
                                    qdev_get_gpio_in(ts, 10 + n), what, errp);
        snprintf(what, sizeof(what), "pcie%u-cpts-sync-timesync", n);
        ok = ok && ti_j784s4_irq_add_sink(s, dev, "ts-sync", 0,
                                          qdev_get_gpio_in(ts, 32 + n),
                                          what, errp);
        snprintf(what, sizeof(what), "pcie%u-cpts-comp-cmpevent", n);
        ok = ok && ti_j784s4_irq_add_sink(s, dev, "ts-comp", 0,
                                          qdev_get_gpio_in(cmp, 4 + n),
                                          what, errp);
        snprintf(what, sizeof(what), "timesync-out%u-pcie%u-cpts-hw2",
                 20 + n, n);
        ok = ok && ti_j784s4_irq_add_sink(s, ts, NULL, 20 + n,
                                          qdev_get_gpio_in_named(
                                              dev, "hw-ts-push", 1),
                                          what, errp);
        for (int i = 0; ok && i < TI_J7_PCIE_IRQ_NUM; i++) {
            int r = j784s4_pcie_route[n].rtr[i];

            snprintf(what, sizeof(what), "pcie%u-irq%d-rtr", n, i);
            ok = ti_j784s4_irq_add_sink(s, dev, SYSBUS_DEVICE_GPIO_IRQ, i,
                                        ti_j784s4_intr_input(
                                            s, r < 0 ?
                                            TI_J784S4_INTR_MAIN2MCU_LVL :
                                            TI_J784S4_INTR_MAIN2MCU_PLS,
                                            r < 0 ? -r : r),
                                        what, errp);
            snprintf(what, sizeof(what), "pcie%u-irq%d", n, i);
            ok = ok && ti_j784s4_r5_vim_sinks(s, dev, SYSBUS_DEVICE_GPIO_IRQ,
                                              i, -1,
                                              j784s4_pcie_route[n].vim[i],
                                              what, errp);
        }
        if (!ok) {
            return false;
        }
        {
            DeviceState *mrst[] = { dev, DEVICE(&p->cpts) };

            j784s4_module_reset_connect(&s->main_psc, 28 + n, mrst,
                                        ARRAY_SIZE(mrst));
        }
        s->pcie[n] = dev;
    }
    return true;
}

/* The GTC is the A72s' system counter (TRM SPRUJ52E 6.2.2.7, 12.9.1). */
static uint64_t j784s4_gtc_counter_count(void *opaque)
{
    return ti_k3_gtc_count(opaque);
}

static int64_t j784s4_gtc_counter_to_ns(void *opaque, uint64_t count)
{
    return ti_k3_gtc_count_to_ns(opaque, count);
}

static const ARMSysCounterOps j784s4_gtc_counter_ops = {
    .count = j784s4_gtc_counter_count,
    .count_to_ns = j784s4_gtc_counter_to_ns,
};

static void j784s4_gtc_count_changed(Notifier *n, void *data)
{
    TIJ784S4State *s = container_of(n, TIJ784S4State, gtc_listener);
    int i;

    for (i = 0; i < s->a72_num; i++) {
        arm_cpu_sys_counter_changed(&s->a72[i]);
    }
}

/*
 * DMPAC0's format converters FOCO_0 and FOCO_1 (ti-j784s4-dmpac-foco,
 * hw/misc/ti-j784s4-dmpac-foco.c; sheets 89/90) at 0x0F424000 and
 * 0x0F428000 (TRM Table 2-1: each FOCO's core and LSE regions in a 16 KB
 * block), and the DMPAC SL2 they read and write: TRM Table 2-1
 * DMPAC0_DMPAC_TOP_DOF_INFRA_DMPAC_BASE_MEM_SLV_CBASS_STRIPE_MSRAM_SLV,
 * 512 KB at 0x4F01000000, plain RAM. DMPAC0's LPSC (MAIN PSC0 LPSC 103,
 * SDL sdl_soc_psc.h SDL_MAIN_LPSC_DMPAC) resets both FOCOs and the HTS
 * (realized before them), in one connection. Their "event" outputs
 * 0-2 (FR_DONE, SL2_RD_ERR, SL2_WR_ERR) go to DMPAC0_INTD_0 inputs
 * 20 + 3n .. 22 + 3n; their "hts-start"/"hts-init" inputs are not wired:
 * the HTS model issues no starts.
 */
#define J784S4_DMPAC0_FOCO_BASE(n)  (0x0f424000ULL + (n) * 0x4000)
#define J784S4_DMPAC0_TOP_BASE      0x0f400000ULL

static bool ti_j784s4_realize_dmpac_foco(TIJ784S4State *s, Error **errp)
{
    DeviceState *d[9];
    MemoryRegion *sl2 = g_new(MemoryRegion, 1);

    if (!memory_region_init_ram(sl2, OBJECT(s), "j784s4.dmpac0-sl2",
                                TI_J784S4_DMPAC_SL2_SIZE, errp)) {
        return false;
    }
    memory_region_add_subregion(get_system_memory(), TI_J784S4_DMPAC_SL2_BASE,
                                sl2);
    for (int n = 0; n < 2; n++) {
        g_autofree char *nm = g_strdup_printf("dmpac0-foco%d", n);

        d[n] = qdev_new(TYPE_TI_J784S4_DMPAC_FOCO);
        object_property_add_child(OBJECT(s), nm, OBJECT(d[n]));
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d[n]), errp)) {
            return false;
        }
        memory_region_add_subregion(get_system_memory(),
                                    J784S4_DMPAC0_FOCO_BASE(n),
                                    sysbus_mmio_get_region(
                                        SYS_BUS_DEVICE(d[n]), 0));
        for (int k = 0; k < TI_J784S4_DMPAC_FOCO_NEVT; k++) {
            qdev_connect_gpio_out_named(d[n], "event", k,
                                        qdev_get_gpio_in_named(
                                            DEVICE(&s->dmpac_intd), "event",
                                            TI_DMPAC_INTD_FOCO_FR_DONE(n) + k));
        }
    }
    d[2] = DEVICE(object_resolve_path_component(OBJECT(s), "dmpac0-hts"));
    assert(d[2]);
    /*
     * The other DMPAC0 blocks share the module reset: DOF and SDE by
     * their sheets (reset source dof_s_ / sde_s_mod_g_rst_n), the DRU,
     * INTD and CTSET by assumption.
     * HW-VERIFY(dmpac): DMPAC0's LPSC module reset (MAIN PSC0 LPSC 103) also resets DMPAC0_DRU_0, DMPAC0_INTD_0 and DMPAC0_CTSET_0; TI: sheets 85, 87 and 92 name no reset source, 86 and 93 the DOF/SDE module resets; check: on a board write 1 to 0x0F401100 (INTD ENABLE_REG_LEVEL_DMPAC_OUT_0_0 bit 0), put LPSC 103 through SyncReset and back to Enable, read 0x0F401100: 0 means it is reset
     */
    d[3] = DEVICE(&s->dmpac_dru);
    d[4] = DEVICE(&s->dmpac_dof);
    d[5] = DEVICE(&s->dmpac_sde);
    d[6] = DEVICE(&s->dmpac_intd);
    d[7] = DEVICE(&s->dmpac_ctset);
    /*
     * DMPAC0's top registers (ti-j784s4-dmpac-top; sheet 84 region
     * DMPAC_REGS_CFG_IP_MMRS, 1 KB at 0x0F400000, over the register
     * stub): PID, ENABLE and CG_ENABLE_OVERRIDE, reset source
     * mod_g_rst_n, so in LPSC 103's group. ENABLE gates the DOF's and the
     * SDE's HTS lines, which pass through it ("hts" in, "engine" out),
     * driven by the HTS's "engine" outputs (DOF start, SDE init and task
     * starts).
     */
    d[8] = qdev_new(TYPE_TI_J784S4_DMPAC_TOP);
    object_property_add_child(OBJECT(s), "dmpac-top", OBJECT(d[8]));
    if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(d[8]), errp)) {
        return false;
    }
    memory_region_add_subregion(get_system_memory(), J784S4_DMPAC0_TOP_BASE,
                                sysbus_mmio_get_region(
                                    SYS_BUS_DEVICE(d[8]), 0));
    qdev_connect_gpio_out_named(d[8], "engine",
                                TI_J784S4_DMPAC_TOP_DOF_START,
                                qdev_get_gpio_in_named(d[4], "hts-start", 0));
    qdev_connect_gpio_out_named(d[8], "engine",
                                TI_J784S4_DMPAC_TOP_DOF_TSTART,
                                qdev_get_gpio_in_named(d[4], "hts-tstart", 0));
    qdev_connect_gpio_out_named(d[8], "engine",
                                TI_J784S4_DMPAC_TOP_SDE_INIT,
                                qdev_get_gpio_in_named(d[5], "hts-init", 0));
    qdev_connect_gpio_out_named(d[8], "engine",
                                TI_J784S4_DMPAC_TOP_SDE_TSTART,
                                qdev_get_gpio_in_named(d[5], "hts-tstart", 0));
    for (int k = 0; k < TI_J784S4_DMPAC_HTS_NENGINE; k++) {
        qdev_connect_gpio_out_named(d[2], "engine", k,
                                    qdev_get_gpio_in_named(d[8], "hts", k));
    }
    j784s4_module_reset_connect(&s->main_psc, J784S4_LPSC_DMPAC0, d, 9);
    /*
     * The ISCs of DMPAC0's SL2 masters (ti-j784s4-dmpac-isc; sheet 84
     * region DMPAC_SL2_DMSC_ISC, 5 endpoints from 0x45859000) over the
     * catch-all's stubbed words. In the DMSC's MCU-side window, so the
     * domain scan keeps them; their reset source main_srst_mod_g_rst_n
     * is taken by j784s4_main_reset_devices(). Not reset by LPSC 103.
     */
    {
        DeviceState *isc = qdev_new(TYPE_TI_J784S4_DMPAC_ISC);

        object_property_add_child(OBJECT(s), "dmpac0-sl2-isc", OBJECT(isc));
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(isc), errp)) {
            return false;
        }
        for (int e = 0; e < TI_J784S4_DMPAC_ISC_EPS; e++) {
            sysbus_mmio_map(SYS_BUS_DEVICE(isc), e,
                            ti_j784s4_dmpac_isc_endpoints[e].base);
        }
    }
    return true;
}

static void ti_j784s4_realize_soc(DeviceState *dev, Error **errp)
{
    TIJ784S4State *s = TI_J784S4(dev);
    MemoryRegion *sysmem = get_system_memory();

    if (s->variant > TI_J784S4_VARIANT_TDA4XP) {
        error_setg(errp, "ti-j784s4: soc-variant %u: 0 (J784S4), 1 "
                   "(J742S2) or 2 (TDA4xP)", s->variant);
        return;
    }
    /*
     * J742S2: one A72 cluster, cores 0-3 (SPRSPB4C Table 4-1 "Quad Core";
     * Linux k3-j742s2.dtsi cpu@0-3). Cluster 1's four were made in
     * instance_init, before the board set the variant: unparented here, so
     * no vCPU, GIC redistributor or counter exists for them.
     */
    s->a72_num = s->variant == TI_J784S4_VARIANT_J742S2 ? TI_J742S2_A72_NUM
                                                         : TI_J784S4_A72_NUM;
    for (int i = s->a72_num; i < TI_J784S4_A72_NUM; i++) {
        object_unparent(OBJECT(&s->a72[i]));
    }
    /* J742S2, TDA4xP: no C71SS3/MMA3 (made in instance_init as well) */
    for (int k = ti_j784s4_c7x_num(s); k < TI_J784S4_C7X_NUM; k++) {
        object_unparent(OBJECT(&s->c7x[k]));
    }
    /* TDA4AH88/TDA4AP88: no GPU wrapper (ti_j784s4_realize_gpu()) */
    if (!s->has_gpu) {
        object_unparent(OBJECT(&s->gpu));
    }
    if (!s->jtag_user_id) {
        s->jtag_user_id =
            s->variant == TI_J784S4_VARIANT_J742S2 ? TI_J742S2_JTAG_USER_ID :
            s->variant == TI_J784S4_VARIANT_TDA4XP ? TI_TDA4VP88_JTAG_USER_ID :
                                                     TI_J784S4_JTAG_USER_ID;
    }

    /* links by path: here, as the SoC has no parent in its instance_init */
    for (int i = 0; i < TI_J784S4_UNMOD_CBASS_NUM; i++) {
        static const char *const link[] = {
            "cbass-err-main", "cbass-err-mcu", "cbass-err-wkup",
        };

        object_property_set_link(OBJECT(&s->unmodelled), link[i],
                                 OBJECT(&s->cbass_err[i]), &error_abort);
    }
    if (!qdev_realize(DEVICE(&s->unmodelled), NULL, errp)) {
        return;
    }
    if (!ti_j784s4_realize_cpus(s, errp) ||
        !ti_j784s4_realize_gic(s, errp)) {
        return;
    }

    if (!memory_region_init_ram(&s->msmc_sram, OBJECT(s), "j784s4.msmc-sram",
                                J784S4_MSMC_SRAM_SIZE, errp)) {
        return;
    }
    memory_region_add_subregion(sysmem, J784S4_MSMC_SRAM_BASE, &s->msmc_sram);
    /*
     * MSMC configuration registers: TI's sheet 59 resets and
     * access, a stub (docs/j784s4/blocks/msmc/model.md). Erratum i2378
     * (SPRZ536C) has
     * software write 0x303 to RT_WAY_SELECT (0x6E008000) and
     * NRT_WAY_SELECT (0x6E008008): stored, as all R/W fields. Before,
     * a 4 KiB page of RAM stood there. MSMC2_CFGS0 at 0x6C800000.
     */
    qdev_prop_set_bit(DEVICE(&s->msmc2_cfg), "msmc2", true);
    /*
     * MSMC_CFGS0's SRAM: CACHE_SIZE carves the cache from its top (mmio
     * 2, over the RAM) and the rest of the TRM's 64 MB SRAM window (Table
     * 2-1 COMPUTE_CLUSTERHP0_MSMC_SRAM) is the null slave (mmio 1, under
     * the RAM): both answer addressing errors (TRM 8.1.2.3.2, 8.1.2.5).
     */
    qdev_prop_set_uint64(DEVICE(&s->msmc_cfg), "sram-base",
                         J784S4_MSMC_SRAM_BASE);
    qdev_prop_set_uint64(DEVICE(&s->msmc_cfg), "sram-size",
                         J784S4_MSMC_SRAM_SIZE);
    qdev_prop_set_uint64(DEVICE(&s->msmc_cfg), "window-size",
                         J784S4_MSMC_SRAM_WINDOW);
    if (!sysbus_realize(SYS_BUS_DEVICE(&s->msmc_cfg), errp) ||
        !sysbus_realize(SYS_BUS_DEVICE(&s->msmc2_cfg), errp)) {
        return;
    }
    ti_j7_msmc_set_who(&s->msmc_cfg, ti_j784s4_msmc_who, s);
    memory_region_add_subregion(sysmem, J784S4_MSMC_CFG_BASE,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(&s->msmc_cfg), 0));
    memory_region_add_subregion_overlap(sysmem, J784S4_MSMC_SRAM_BASE,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(&s->msmc_cfg), 1), -1);
    memory_region_add_subregion_overlap(sysmem, J784S4_MSMC_SRAM_BASE,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(&s->msmc_cfg), 2), 1);
    memory_region_add_subregion(sysmem, J784S4_MSMC2_CFG_BASE,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(&s->msmc2_cfg), 0));
    /*
     * The compute cluster's boot and power control registers
     * (TRM Table 2-1 COMPUTE_CLUSTERHP0_DMSC_BOOT;
     * docs/j784s4/blocks/msmc/model.md).
     */
    object_property_set_link(OBJECT(&s->cc_boot), "dmsc", OBJECT(&s->dmsc),
                             &error_abort);
    if (!sysbus_realize(SYS_BUS_DEVICE(&s->cc_boot), errp)) {
        return;
    }
    memory_region_add_subregion(sysmem, J784S4_CC_DMSC_BOOT_BASE,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(&s->cc_boot), 0));
    /*
     * The compute cluster's Priv-ID and debug configuration registers
     * (sheet 61 region CC; docs/j784s4/blocks/a72-compute/registers.md):
     * the A72
     * cores' accesses carry their CPU_PRIVID (ti_j784s4_who()), which
     * system firmware sets to 1 (TISCI's priv-id list; HW-VERIFY in the
     * device's reset).
     */
    /* HW-VERIFY(ctrl): COMPUTE_CLUSTERHP0_DMSC_PRIVID and the debug configuration block keep their values through a MAIN-domain reset (the 0x40000000-0x47200000 window, as DMSC_BOOT); TI: TRM Table 2-1 lists both in the MAIN map, their reset domain is silent; check: JTAG on the MCU R5 with WKUP partition 6 unlocked: write 0x45830008 = 2 (CC_COREPAC0_CORE1_CPU_PRIVID), write 0x43018170 = 0x00060000 (SW_MAIN_POR), read 0x45830008: 2 means the model is right, 1 means the block is MAIN */
    qdev_prop_set_uint8(DEVICE(&s->cc_privid), "a72-sysfw-privid", 1);
    for (unsigned i = 0; i < s->a72_num; i++) {
        s->cc_privid.a72_cpu[i] = CPU(&s->a72[i]);
    }
    if (!sysbus_realize(SYS_BUS_DEVICE(&s->cc_privid), errp)) {
        return;
    }
    memory_region_add_subregion(sysmem, J784S4_CC_PRIVID_BASE,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(&s->cc_privid), 0));
    memory_region_add_subregion(sysmem, J784S4_CC_DBG_CFG_BASE,
        sysbus_mmio_get_region(SYS_BUS_DEVICE(&s->cc_privid), 1));
    ti_j784s4_who_set_cc_privid(&s->cc_privid);
    /*
     * NAVSS0 north bridge configuration
     * (docs/j784s4/blocks/msmc/model.md)
     */
    if (!sysbus_realize(SYS_BUS_DEVICE(&s->nbss), errp)) {
        return;
    }
    for (unsigned i = 0; i < 4; i++) {
        static const hwaddr nbss_frame[] = {
            0x03700000, 0x03702000, 0x03703000, 0x03710000,
        };

        memory_region_add_subregion(sysmem, nbss_frame[i],
            sysbus_mmio_get_region(SYS_BUS_DEVICE(&s->nbss), i));
    }
    /* NAVSS0 DMA VirtID blocks NAV_DDR0/1 and their VIRT_ALIAS views */
    for (unsigned i = 0; i < 2; i++) {
        DeviceState *v = qdev_new(TYPE_TI_J784S4_NAVSS_VIRTID);
        g_autofree char *vn = g_strdup_printf("navss0-dma-virtid%u", i);
        hwaddr vbase = 0x30a02000 + 0x1000 * i;

        object_property_add_child(OBJECT(s), vn, OBJECT(v));
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(v), errp)) {
            return;
        }
        sysbus_mmio_map(SYS_BUS_DEVICE(v), 0, vbase);
        ti_j784s4_navss_virt_alias(s, sysbus_mmio_get_region(
                                       SYS_BUS_DEVICE(v), 0), vbase, vn);
    }
    /* NAVSS MODSS DMSC-side ISCs (proxy, secure proxy, ring accelerator) */
    {
        DeviceState *isc = qdev_new(TYPE_TI_J784S4_MODSS_ISC);

        object_property_add_child(OBJECT(s), "dmsc-isc-modss", OBJECT(isc));
        if (!sysbus_realize_and_unref(SYS_BUS_DEVICE(isc), errp)) {
            return;
        }
        for (int e = 0; e < TI_J784S4_MODSS_ISC_EPS; e++) {
            sysbus_mmio_map(SYS_BUS_DEVICE(isc), e,
                            ti_j784s4_modss_isc_endpoints[e].base);
        }
        ti_j784s4_unmodelled_set_modss_isc(TI_J784S4_MODSS_ISC(isc));
    }
    if (!memory_region_init_ram(&s->mcu_sram, OBJECT(s), "j784s4.mcu-sram",
                                J784S4_MCU_SRAM_SIZE, errp)) {
        return;
    }
    memory_region_add_subregion(sysmem, J784S4_MCU_SRAM_BASE, &s->mcu_sram);
    if (!memory_region_init_ram(&s->psram2k, OBJECT(s), "j784s4.psram2kecc0",
                                J784S4_PSRAM2K_SIZE, errp)) {
        return;
    }
    memory_region_add_subregion(sysmem, J784S4_PSRAM2K_BASE, &s->psram2k);
    if (!memory_region_init_ram(&s->psram1k, OBJECT(s), "j784s4.psramecc0",
                                J784S4_PSRAM1K_SIZE, errp)) {
        return;
    }
    memory_region_add_subregion(sysmem, J784S4_PSRAM1K_BASE, &s->psram1k);
    /*
     * NAVSS0_MSRAM_0 (workbook sheets 163 and 188, NAVSS_MSRAM0_SLV_RAM
     * RAM_REG: BYTE3-0 R/W; TRM Table 2-1 NAVSS0_MSRAM0_SLV_RAM 0x30000000,
     * 64 KB): the main NAVSS's own RAM, byte-addressable read/write memory.
     * No VIRT_ALIAS view of it in the TRM map. TI Linux 11.02.18
     * k3-j784s4-j742s2-main-common.dtsi l.1265-1271 main_navss_sram
     * (mmio-sram) for the Wave521 codecs; its ECC wrapper is RAM ID 78
     * of the NAVSS0 UDMASS ECC aggregator (ti_j784s4_realize_safety()).
     */
    /* HW-VERIFY(navss): the NAVSS0 MSRAM keeps its contents over a warm reset and reads 0 only after power-on (QEMU's RAM), though the workbook gives RAM_REG reset 0h, source rst_n, as for any register; TI: workbook sheet 188 RAM_REG, TRM silent on RAM contents at reset; check: on the EVM write a pattern at 0x30000000 (e.g. from U-Boot mw.l 0x30000000 0x12345678), warm-reset (reset command), read it back with md.l 0x30000000 1 before anything writes it: the pattern means the model is right, 0 means the reset clears it */
    if (!memory_region_init_ram(&s->navss_msram, OBJECT(s),
                                "j784s4.navss-msram",
                                J784S4_NAVSS_MSRAM_SIZE, errp)) {
        return;
    }
    memory_region_add_subregion(sysmem, J784S4_NAVSS_MSRAM_BASE,
                                &s->navss_msram);
    /*
     * MSRAM_512K0-2_RAM (TRM Table 2-1: 0x4F02000000 + n * 0x80000, 512 KB
     * each; appendix sheet 9: ECC wrapper MSRAM16KX256E, row 256 bits,
     * behind the MSRAM_512Kn aggregators)
     */
    for (int i = 0; i < ARRAY_SIZE(s->msram512k); i++) {
        g_autofree char *nm = g_strdup_printf("j784s4.msram-512k%d", i);

        if (!memory_region_init_ram(&s->msram512k[i], OBJECT(s), nm,
                                    J784S4_MSRAM512K_SIZE, errp)) {
            return;
        }
        memory_region_add_subregion(sysmem, J784S4_MSRAM512K_BASE +
                                    i * J784S4_MSRAM512K_SIZE,
                                    &s->msram512k[i]);
    }

    /*
     * MCU_PSRAM0_RAM (TRM SPRUJ52E Table 2-1: 0x40280000, 512 bytes).
     * TI U-Boot 11.02.18 keeps struct lpm_scratch_space there
     * (j784s4_hardware.h TI_SRAM_SCRATCH_LPM_START; board/ti/j784s4/evm.c
     * board_is_resuming() stores the wake source). Plain RAM, kept over
     * resets like the other small RAMs here.
     */
    if (!memory_region_init_ram(&s->mcu_psram0, OBJECT(s),
                                "j784s4.mcu-psram0", 0x200, errp)) {
        return;
    }
    memory_region_add_subregion(sysmem, 0x40280000ULL, &s->mcu_psram0);

    /*
     * WKUP_SMS0_HSM_SRAM0_0 (0x43C00000, 128 KB), HSM_SRAM0_1 (0x43C20000,
     * 64 KB), HSM_SRAM1 (0x43C30000, 64 KB): TRM SPRUJ52E 2.3 Table 2-3,
     * one contiguous 256 KB; TI's dtb node "hsm" covers the same window
     * (it was a log block that read 0 and dropped writes). Firewalls 641/642
     * guard it (ti-j784s4-fwl.c.inc) as for any other RAM here. No HSM
     * core runs, so only the other hosts' view exists.
     */
    /* HW-VERIFY(wkup): the HSM SRAM reads back what a non-HSM host (A72, R5) writes while the HSM M4 is held in reset (GP device, no HSM firmware), and keeps it over a warm reset; TI: TRM 2.3 Table 2-3 gives the three regions system addresses, the firewall sheet guards them (641/642), the TRM says nothing of which hosts may write them or of their contents at reset; check: on the EVM from U-Boot mw.l 0x43c00000 0x12345678; mw.l 0x43c3fffc 0x9abcdef0; md.l 0x43c00000 1; md.l 0x43c3fffc 1 */
    if (!memory_region_init_ram(&s->hsm_sram, OBJECT(s), "j784s4.hsm-sram",
                                0x40000, errp)) {
        return;
    }
    memory_region_add_subregion(sysmem, 0x43c00000ULL, &s->hsm_sram);

    if (!ti_j784s4_realize_uarts(s, errp) ||
        !ti_j784s4_realize_intr(s, errp) ||
        !ti_j784s4_realize_gpio(s, errp) ||
        !ti_j784s4_realize_navss(s, errp) ||
        !ti_j784s4_realize_mcu_navss(s, errp) ||
        !ti_j784s4_realize_intas(s, errp) ||
        !ti_j784s4_realize_timermgr(s, errp) ||
        !ti_j784s4_realize_udma(s, errp) ||
        !ti_j784s4_realize_navss_regs(s, errp) ||
        !ti_j784s4_navss_dma_aliases(s, errp) ||
        !ti_j784s4_realize_bcdma_csi(s, errp) ||
        !ti_j784s4_realize_tisci(s, errp) ||
        !ti_j784s4_realize_ctrlmmr(s, errp) ||
        !ti_j784s4_realize_i2c(s, errp) ||
        !ti_j784s4_realize_mcspi(s, errp) ||
        !ti_j784s4_realize_adc(s, errp) ||
        !ti_j784s4_realize_epwm_ecap(s, errp) ||
        !ti_j784s4_realize_pdma_cfg(s, errp) ||
        !ti_j784s4_realize_ipc(s, errp) ||
        !ti_j784s4_realize_c7x(s, errp) ||
        !ti_j784s4_realize_pll_psc(s, errp) ||
        !ti_j784s4_mcspi_resets(s, errp) ||
        !ti_j784s4_mcan_resets(s, errp) ||
        !ti_j784s4_realize_clec(s, errp) ||
        !ti_j784s4_realize_ddrss(s, errp) ||
        !ti_j784s4_realize_esm(s, errp) ||    /* before the RTIs' links */
        !j784s4_pvu_esm(s, errp) ||
        !ti_j784s4_ddrss_irqs(s, errp) ||
        !ti_j784s4_realize_timers(s, errp) ||
        !ti_j784s4_realize_vtm(s, errp) ||
        !ti_j784s4_realize_mhdp(s, errp) ||
        !ti_j784s4_realize_dss(s, errp) ||
        !ti_j784s4_realize_csi2(s, errp) ||
        !ti_j784s4_realize_dsi(s, errp) ||
        !ti_j784s4_realize_csi2tx(s, errp) ||
        !ti_j784s4_realize_dmpac_intd(s, errp) ||
        !ti_j784s4_realize_atl(s, errp) ||
        !ti_j784s4_connect_motor_lpsc(s, errp) ||
        !ti_j784s4_connect_audio_lpsc(s, errp) ||
        !ti_j784s4_connect_spinlock_lpsc(s, errp) ||
        !ti_j784s4_connect_udmass_lpsc(s, errp) ||
        !ti_j784s4_irq_add_sink(s, DEVICE(&s->wkup_psc), "lpsc-rst", 0,
                                qemu_allocate_irq(ti_j784s4_mcu_navss_lpsc_rst,
                                                  s, 0),
                                "mcu-navss-fwl-lpsc", errp) ||
        !ti_j784s4_uart_lpsc(s, errp) ||
        !ti_j784s4_adc_lpsc(s, errp) ||
        !ti_j784s4_realize_vpac(s, errp) ||
        !ti_j784s4_realize_safety(s, errp) ||
        !ti_j784s4_realize_sa2ul(s, errp) ||
        !ti_j784s4_connect_modss_lpsc(s, errp) ||
        !ti_j784s4_ctrlmmr_irqs(s, errp) ||
        !ti_j784s4_realize_ospi(s, errp) ||
        !ti_j784s4_realize_sdhci(s, errp) ||
        !ti_j784s4_realize_usbss(s, errp) ||
        !ti_j784s4_realize_gpu(s, errp) ||
        !ti_j784s4_realize_codecs(s, errp) ||
        !ti_j784s4_realize_ufs(s, errp) ||
        !ti_j784s4_realize_regstubs(s, errp) ||
        !ti_j784s4_realize_i3c(s, errp) ||
        !ti_j784s4_realize_ddpa(s, errp) ||
        !ti_j784s4_realize_dmpac_hts(s, errp) ||
        !ti_j784s4_realize_cbass_err(s, errp) ||
        !ti_j784s4_realize_stog(s, errp) ||
        !ti_j784s4_realize_cbass_stubs(s, errp) ||
        !ti_j784s4_realize_dmpac_foco(s, errp) ||
        !ti_j784s4_stog_ext_flush(s, errp) ||   /* after every lpsc-mrst */
        !ti_j784s4_router_inputs(s, errp) ||
        !ti_j784s4_realize_pads(s, errp) ||
        !ti_j784s4_realize_ccdebug(s, errp)) {
        return;
    }
    if (!ti_j784s4_realize_cpsw(s, errp) ||
        !ti_j784s4_cpsw_router_inputs(s, errp) ||
        !ti_j784s4_event_fabric(s, errp) ||
        !ti_j784s4_realize_dru(s, errp) ||
        !ti_j784s4_cpts_wiring(s, errp) ||
        !ti_j784s4_cpsw_r5_irqs(s, errp)) {
        return;
    }
    if (!ti_j784s4_realize_serdes(s, errp) ||
        !ti_j784s4_realize_pcie(s, errp)) {
        return;
    }
    if (!ti_j784s4_realize_mcan(s, errp) ||
        !ti_j784s4_mcan_router_inputs(s, errp) ||
        !ti_j784s4_mcan_vim(s, errp) ||
        !ti_j784s4_realize_elm_gpmc(s, errp) ||
        !ti_j784s4_clec_links(s, errp) ||   /* after the GIC, ESMs, ECCs */
        !ti_j784s4_cc_pbist_links(s, errp) ||   /* after the PBISTs, R5Fs */
        !ti_j784s4_gic_links(s, errp)) {    /* after the CLEC, ESMs, R5Fs */
        return;
    }
    ti_j784s4_clkstop(s);   /* after the PSCs, McSPIs, MCANs, UARTs, I2Cs */
    /*
     * GTC: the A72s' system counter. It resets as
     * TI's sheet 129 gives (CNTCR 0, CNTFID0 0, the counter off: TRM
     * 12.9.1.1.1 "Disabled at power-up"); TI's R5 SPL turns it on
     * (k3_arm64_rproc: CNTFID0 200 MHz, then CNTCR 3). When the board
     * boots A72 code with no R5 SPL (spl_standin: -kernel, tispl=) each
     * reset leaves it as that SPL would, so TF-A's plat_get_syscnt_freq2()
     * finds it on and Linux's timer runs. It counts GTC_CLK, the DMSC's
     * clock 61/0 (GTC_CLKSEL's mux, TRM 12.9.1.2.2). Its four frames (TRM
     * Table 2-1) over the TRM map's GTC0_GTC_CFG0-3 and the dtb's 64 KiB
     * gtc0 window; the A72s' CNTPCT is its count.
     */
    /* HW-VERIFY(a72): when the A72s start, TI's R5 SPL has left the GTC at CNTCR = 3 (EN | HDBG) and CNTFID0 = 200000000; the model resets the GTC to these values on the boot paths that have no R5 SPL (-kernel, bare-kernel=on, tispl=); TI: TRM 12.9.1.1.1 and sheet 129 give CNTCR 0 and CNTFID0 0 at power-on (the model follows them with tiboot3=); the values left by boot software are from TI U-Boot drivers/remoteproc/ti_k3_arm64_rproc.c l.76-86 and TF-A plat/ti/common/ti_bl31_setup.c l.118-153, not from the TRM; check: at the A72 U-Boot prompt of an EVM booted from TI's SDK images: `md.l 0x00A90000 1` (CNTCR) reads 00000003 and `md.l 0x00A90020 1` (CNTFID0) reads 0bebc200: the model's stand-in values are right */
    qdev_prop_set_uint32(DEVICE(&s->gtc), "cntcr",
                         s->spl_standin ? 0x3 : 0);
    qdev_prop_set_uint32(DEVICE(&s->gtc), "cntfid0",
                         s->spl_standin ? J784S4_CNTFRQ : 0);
    qdev_connect_clock_in(DEVICE(&s->gtc), "clk",
                          qdev_get_clock_out(DEVICE(&s->dmsc),
                                             "clk-out-61-0"));
    qdev_prop_set_uint32(DEVICE(&s->gtc), "counter-hz", J784S4_CNTFRQ);
    if (!sysbus_realize(SYS_BUS_DEVICE(&s->gtc), errp)) {
        return;
    }
    for (unsigned i = 0; i < 4; i++) {
        static const hwaddr gtc_frame[] = {
            J784S4_GTC_BASE,            /* mmio 0: GTC_CFG1 */
            J784S4_GTC_BASE - 0x10000,  /* mmio 1: GTC_CFG0 0x00a80000 */
            J784S4_GTC_BASE + 0x10000,  /* mmio 2: GTC_CFG2 0x00aa0000 */
            J784S4_GTC_BASE + 0x20000,  /* mmio 3: GTC_CFG3 0x00ab0000 */
        };

        memory_region_add_subregion(sysmem, gtc_frame[i],
            sysbus_mmio_get_region(SYS_BUS_DEVICE(&s->gtc), i));
    }
    for (unsigned i = 0; i < s->a72_num; i++) {
        arm_cpu_set_sys_counter(&s->a72[i], &j784s4_gtc_counter_ops,
                                &s->gtc);
    }
    s->gtc_listener.notify = j784s4_gtc_count_changed;
    ti_k3_gtc_add_listener(&s->gtc, &s->gtc_listener);
    /*
     * GTC0_GTC_PUSH_EVENT_OUT_0 is TIMESYNC_INTRTR0 IN_1 (appendix sheet
     * 1, timesync-intrtr0 rows); the router's outputs take it on to the
     * CPTS hardware push inputs (ti_j784s4_cpts_wiring()) and the INTA
     * LEVIs (ti_j784s4_event_fabric()).
     */
    qdev_connect_gpio_out_named(DEVICE(&s->gtc), TI_K3_GTC_PUSH_EVENT, 0,
                                ti_j784s4_intr_input(s,
                                                     TI_J784S4_INTR_TIMESYNC,
                                                     1));

    ti_j784s4_psilss_links(s);
    j784s4_create_unimplemented(s, sysmem);
    /* STM0 (TRM 13.3.5) over its stub rows: ti-j784s4-stm.c */
    ti_j784s4_stm_create(OBJECT(s), sysmem);
    /* last: the gates go over the windows mapped above */
    ti_j784s4_psc_gate_init(s);
}

/*
 * The SoC's realize as one memory transaction: its devices map some 820
 * regions and aliases (the NAVSS VIRT_ALIAS windows of the INTAs alone
 * 480 FlatView rebuilds), and each add outside a transaction rebuilds
 * every address space's FlatView, 1648 of them for the j784s4-evm
 * (measured); within one the
 * map is built once, at the commit. Nothing in the realize reads an
 * address space (the domain scan runs at a MAIN reset).
 */
static void ti_j784s4_realize(DeviceState *dev, Error **errp)
{
    memory_region_transaction_begin();
    ti_j784s4_realize_soc(dev, errp);
    memory_region_transaction_commit();
}

static const Property ti_j784s4_properties[] = {
    DEFINE_PROP_UINT8("console-uart", TIJ784S4State, console_uart, 8),
    /*
     * TI_J784S4_VARIANT_*: 0 J784S4 (default), 1 J742S2 (j742s2-evm),
     * 2 TDA4xP (the machine's part=tda4vp88 and tda4ap88)
     */
    DEFINE_PROP_UINT8("soc-variant", TIJ784S4State, variant, 0),
    /* WKUP JTAG_USER_ID; 0: the variant's (TI_J784S4/J742S2_JTAG_USER_ID) */
    DEFINE_PROP_UINT32("jtag-user-id", TIJ784S4State, jtag_user_id, 0),
    /* the GPU (SPRSP79D Table 4-1); off: TDA4AH88/TDA4AP88 (part=) */
    DEFINE_PROP_BOOL("has-gpu", TIJ784S4State, has_gpu, true),
    /*
     * SERDES0, VPAC1, CODEC1 (SPRSPB4C Table 4-1); off: TDA4VPE4/TDA4APE4
     * (part=); fused-cuts: DEVICE_FEATURE shows the J742S2 die's absent
     * blocks off (the J742S2 production parts)
     */
    DEFINE_PROP_BOOL("has-serdes0", TIJ784S4State, has_serdes0, true),
    DEFINE_PROP_BOOL("has-vpac1", TIJ784S4State, has_vpac1, true),
    DEFINE_PROP_BOOL("has-codec1", TIJ784S4State, has_codec1, true),
    DEFINE_PROP_BOOL("fused-cuts", TIJ784S4State, fused_cuts, false),
    /*
     * UFS0, the C7x/MMA (all four C71SS), VPAC0, DMPAC (SPRSP92F Table
     * 4-1); off: UFS on the AM69 parts, the rest on AM6958 (part=)
     */
    DEFINE_PROP_BOOL("has-ufs", TIJ784S4State, has_ufs, true),
    DEFINE_PROP_BOOL("has-c7x", TIJ784S4State, has_c7x, true),
    DEFINE_PROP_BOOL("has-vpac0", TIJ784S4State, has_vpac0, true),
    DEFINE_PROP_BOOL("has-dmpac", TIJ784S4State, has_dmpac, true),
    /*
     * WKUP IO_VOLTAGE_STAT (sheet 76): bit set = that LVCMOS dual I/O
     * group at 1.8 V; default the EVM's (MCU_FLASH, MCU_RGMII, MAIN_MMC0)
     */
    DEFINE_PROP_UINT32("io-voltage-stat", TIJ784S4State, io_voltage_stat,
                       0x00000206),
    DEFINE_PROP_BOOL("a72-has-el3", TIJ784S4State, a72_has_el3, true),
};

/*
 * Every machine reset is MCU_PORz or an MCU_RESETz-class warm reset
 * (SW_MCU_WARMRST, WKUP_DMSC0's resets, the MCU_RESETz pin, the VTM's
 * thermal reset: Table 5-29), and both reach the MAIN domain at once:
 * MCU_PORz resets the WKUP_CTRL_MMR0 bit that held PORz back (TRM
 * SPRUJ52E 5.3.7.2 step 1), MCU_RESETz "is also immediately passed to
 * the MAIN domain" (5.3.7.3). A MAIN reset still held by ISO_DONE_Z, or
 * scheduled and not yet run, is so taken by it: the hold, its timeout
 * and its causes go, and none is recorded in RESET_SRC_STAT.
 */
/* HW-VERIFY(ctrl): a machine reset (MCU_PORz, or an MCU_RESETz-class warm reset such as SW_MCU_WARMRST) drops a MAIN-domain reset held by POR_RST_ISO_DONE_Z or SOC_WARMRST_ISO_DONE_Z, with its MAIN_POR_TO_CTRL timeout, and its cause (SW_MAIN_POR, SW_MAIN_WARMRST, PORz, RESET_REQz) is not set in RESET_SRC_STAT; TI: TRM SPRUJ52E 5.3.7.2 step 1 (MCU_PORz resets WKUP_CTRL_MMR0, PORz then propagates without delay) and 5.3.7.3 (MCU_RESETz is passed to MAIN at once; the reset logic is not among the blocks it keeps) make the held reset part of the device's own; what becomes of the latch and of the held cause bit is not said; check: JTAG on the MCU R5 with WKUP partitions 0 and 6 unlocked (0x43001008 = 0x68ef3490, 0x4300100c = 0xd172bc5a; 0x43019008 = 0x68ef3490, 0x4301900c = 0xd172bc5a): write 0x43000050 = 0x01190b0b (clear the causes), 0x43018104 = 5, 0x43018170 = 0x000f0001, 0x43018170 = 0x00060001 (SW_MAIN_POR, held 500 us), then at once 0x4301817c = 0x00060000 (SW_MCU_WARMRST); stop in U-Boot after the reboot and md.l 0x43000050 1: the model is right if bit 0 is set and bit 3 is 0 */
static void ti_j784s4_reset_hold(Object *obj, ResetType type)
{
    TIJ784S4State *s = TI_J784S4(obj);

    qemu_bh_cancel(s->main_rst_bh);
    timer_del(s->main_por_timer);
    s->main_rst_pending = false;
    s->main_rst_src = 0;
    s->main_por_latched = false;
    s->main_warm_latched = false;
    /* MAIN_PORZ/RESETZ_LATCHED and PORZ_TIMEOUT fall with the latch */
    j784s4_main_rst_latched(s, J784S4_MCU_VIM_MAIN_PORZ_LATCHED, 0);
    j784s4_main_rst_latched(s, J784S4_MCU_VIM_MAIN_RESETZ_LATCHED, 0);
    qemu_set_irq(qdev_get_gpio_in(s->esm[TI_J784S4_ESM_WKUP],
                                  J784S4_WKUP_ESM_PORZ_TIMEOUT), 0);
    j784s4_mtog_reset(s, true);
    /* CTRL_MMR0 resets with the machine: every UART divider back at /4 */
    j784s4_usart_div_resync(s, true);
    /* so does WKUP_CTRL_MMR0: MCU_OBSCLK_CTRL CLK_DIV 0, LD 0 */
    s->mcu_obsclk_div = 0;
    s->mcu_obsclk_ld = false;
}

/* The machine's reset, after every unit's own (the exit phase). */
static void ti_j784s4_reset_exit(Object *obj, ResetType type)
{
    j784s4_timerio_resync(TI_J784S4(obj));
    j784s4_mcasp_axr_update(TI_J784S4(obj));
    j784s4_atl_ws_update(TI_J784S4(obj));
    ti_j784s4_psc_gate_reset(TI_J784S4(obj));
    ti_j784s4_pok_reset(TI_J784S4(obj));
    /* a stopped HFOSC0's loss level on WKUP_ESM0, which the reset cleared */
    j784s4_hfosc0_clkloss_event(TI_J784S4(obj));
    /* PMCTRL_SYS back at its reset (PMIC_EN 1): PMIC_POWER_EN1 high */
    j784s4_pmic_power_en1(TI_J784S4(obj));
    /* the pads' deep-sleep state from the PADCONFIGs and DEEPSLEEP_CTRL */
    ti_j784s4_pad_ds_sync(TI_J784S4(obj), true);
}

/*
 * The container's own runtime state (its children migrate theirs): the
 * MAIN-domain reset in flight (RESET_SRC_STAT bits of the pending and
 * the last reset, the PORz and warm-reset holds, the PORz timeout, a
 * bottom half not yet run: scheduled again when the VM runs,
 * j784s4_main_rst_vm_state()), the reset pins, the low-power mode's
 * suspend state, the timer pins' and PWM levels the timer I/O muxes
 * route, the POK supplies, the R5 clusters' lockstep and TCM combine
 * levels (the TCM sizes follow again), the MTOGs' forced timeouts.
 */
static int ti_j784s4_post_load(void *opaque, int version_id)
{
    TIJ784S4State *s = opaque;

    for (int c = 0; c < TI_J784S4_R5F_NUM / 2; c++) {
        ti_j784s4_r5_tcm_size(s, c);
    }
    return 0;
}

static bool ti_j784s4_gldtc_needed(void *opaque)
{
    return ((TIJ784S4State *)opaque)->gldtc_cmp != 0;
}

static const VMStateDescription vmstate_ti_j784s4_gldtc = {
    .name = "ti-j784s4/gldtc",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_j784s4_gldtc_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(gldtc_cmp, TIJ784S4State),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_j784s4_timer_gpocfg_needed(void *opaque)
{
    TIJ784S4State *s = opaque;

    for (int i = 0; i < TI_J784S4_TIMER_NUM; i++) {
        if (s->timer_gpocfg[i]) {
            return true;
        }
    }
    return false;
}

static const VMStateDescription vmstate_ti_j784s4_timer_gpocfg = {
    .name = "ti-j784s4/timer-gpocfg",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_j784s4_timer_gpocfg_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL_ARRAY(timer_gpocfg, TIJ784S4State, TI_J784S4_TIMER_NUM),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_j784s4_atl_ws_needed(void *opaque)
{
    TIJ784S4State *s = opaque;

    return (s->atl_ws_pins | s->atl_ws_drv) != 0;
}

static const VMStateDescription vmstate_ti_j784s4_atl_ws = {
    .name = "ti-j784s4/atl-ws",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_j784s4_atl_ws_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(atl_ws_pins, TIJ784S4State),
        VMSTATE_UINT32(atl_ws_drv, TIJ784S4State),
        VMSTATE_END_OF_LIST()
    },
};

/*
 * PMIC_WAKE1's level ("pmic-wake" 1, MCU_PWR_CTRL WAKE_EN): without it a
 * destination would see a change and send the edge again on its next
 * update; sent only while the line is high.
 */
static bool ti_j784s4_pmic_wake1_needed(void *opaque)
{
    return ((TIJ784S4State *)opaque)->lpm_pmic_wake1_level;
}

static const VMStateDescription vmstate_ti_j784s4_pmic_wake1 = {
    .name = "ti-j784s4/pmic-wake1",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_j784s4_pmic_wake1_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(lpm_pmic_wake1_level, TIJ784S4State),
        VMSTATE_END_OF_LIST()
    },
};

static bool ti_j784s4_adc_trig_needed(void *opaque)
{
    TIJ784S4State *s = opaque;

    return (s->adc_trig_out | s->adc_trig_pend) != 0;
}

static const VMStateDescription vmstate_ti_j784s4_adc_trig = {
    .name = "ti-j784s4/adc-trig",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_j784s4_adc_trig_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(adc_trig_out, TIJ784S4State),
        VMSTATE_UINT8(adc_trig_pend, TIJ784S4State),
        VMSTATE_INT64_ARRAY(adc_trig_deadline, TIJ784S4State,
                            TI_J784S4_ADC_NUM * 2),
        VMSTATE_TIMER_PTR_ARRAY(adc_trig_db, TIJ784S4State,
                                TI_J784S4_ADC_NUM * 2),
        VMSTATE_END_OF_LIST()
    },
};

/* The GENF timer clocks' levels and each timer's edge clock source. */
static bool ti_j784s4_timer_genf_needed(void *opaque)
{
    TIJ784S4State *s = opaque;

    for (int i = 0; i < TI_J784S4_TIMER_NUM; i++) {
        if (s->timer_edge_src[i]) {
            return true;
        }
    }
    for (int g = 0; g < TI_J784S4_TIMER_GENF_NUM; g++) {
        if (s->timer_genf[g]) {
            return true;
        }
    }
    return false;
}

static const VMStateDescription vmstate_ti_j784s4_timer_genf = {
    .name = "ti-j784s4/timer-genf",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_j784s4_timer_genf_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL_ARRAY(timer_genf, TIJ784S4State,
                           TI_J784S4_TIMER_GENF_NUM),
        VMSTATE_UINT8_ARRAY(timer_edge_src, TIJ784S4State,
                            TI_J784S4_TIMER_NUM),
        VMSTATE_END_OF_LIST()
    },
};

/* The loaded UART dividers, when one differs from its register's reset. */
static bool ti_j784s4_usart_div_needed(void *opaque)
{
    TIJ784S4State *s = opaque;

    for (int n = 0; n < TI_J784S4_MAIN_UART_NUM; n++) {
        if (s->usart_div[n] != 3) {
            return true;
        }
    }
    return s->usart_div_ld != 0;
}

static const VMStateDescription vmstate_ti_j784s4_usart_div = {
    .name = "ti-j784s4/usart-div",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_j784s4_usart_div_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8_ARRAY(usart_div, TIJ784S4State,
                            TI_J784S4_MAIN_UART_NUM),
        VMSTATE_UINT32(usart_div_ld, TIJ784S4State),
        VMSTATE_END_OF_LIST()
    },
};

/* The loaded MCU_OBSCLK divider, when off its reset. */
static bool ti_j784s4_mcu_obsclk_needed(void *opaque)
{
    TIJ784S4State *s = opaque;

    return s->mcu_obsclk_div || s->mcu_obsclk_ld;
}

static const VMStateDescription vmstate_ti_j784s4_mcu_obsclk = {
    .name = "ti-j784s4/mcu-obsclk-div",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = ti_j784s4_mcu_obsclk_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT8(mcu_obsclk_div, TIJ784S4State),
        VMSTATE_BOOL(mcu_obsclk_ld, TIJ784S4State),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_j784s4 = {
    .name = "ti-j784s4",
    .version_id = 1,
    .minimum_version_id = 1,
    .post_load = ti_j784s4_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(main_rst_src, TIJ784S4State),
        VMSTATE_UINT32(main_last_rst_src, TIJ784S4State),
        VMSTATE_BOOL(main_por_latched, TIJ784S4State),
        VMSTATE_BOOL(main_warm_latched, TIJ784S4State),
        VMSTATE_BOOL(main_rst_pending, TIJ784S4State),
        VMSTATE_TIMER_PTR(main_por_timer, TIJ784S4State),
        VMSTATE_UINT32(main_resets, TIJ784S4State),
        VMSTATE_BOOL(mcu_resetz_pin, TIJ784S4State),
        VMSTATE_BOOL(reset_reqz_pin, TIJ784S4State),
        VMSTATE_BOOL(in_reset, TIJ784S4State),
        VMSTATE_BOOL(thermal_hold, TIJ784S4State),
        VMSTATE_BOOL(lpm_suspended, TIJ784S4State),
        VMSTATE_UINT8(lpm_mode, TIJ784S4State),
        VMSTATE_UINT8(lpm_request, TIJ784S4State),
        VMSTATE_UINT8(lpm_wake_source, TIJ784S4State),
        VMSTATE_BOOL_ARRAY(lpm_io_wake, TIJ784S4State, 2),
        VMSTATE_BOOL_ARRAY(lpm_io_wake_seen, TIJ784S4State, 2),
        VMSTATE_BOOL(lpm_pmic_off_request, TIJ784S4State),
        VMSTATE_BOOL(lpm_pmic_wake_level, TIJ784S4State),
        VMSTATE_BOOL_ARRAY(timerio_in, TIJ784S4State,
                           TI_J784S4_TIMERIO_NUM + TI_J784S4_MCU_TIMERIO_NUM),
        VMSTATE_BOOL_ARRAY(timer_pwm, TIJ784S4State, TI_J784S4_TIMER_NUM),
        VMSTATE_UINT8_ARRAY(pok_supply, TIJ784S4State,
                            TI_J784S4_POK_SUPPLIES),
        VMSTATE_UINT32(r5_lockstep_on, TIJ784S4State),
        VMSTATE_UINT32(r5_tcm_combine_dis, TIJ784S4State),
        VMSTATE_UINT64(mtog_timed_out, TIJ784S4State),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_j784s4_pok,
        &vmstate_ti_j784s4_pgd,
        &vmstate_ti_j784s4_gldtc,
        &vmstate_ti_j784s4_timer_gpocfg,
        &vmstate_ti_j784s4_atl_ws,
        &vmstate_ti_j784s4_pmic_wake1,
        &vmstate_ti_j784s4_adc_trig,
        &vmstate_ti_j784s4_timer_genf,
        &vmstate_ti_j784s4_usart_div,
        &vmstate_ti_j784s4_mcu_obsclk,
        NULL
    },
};

static void ti_j784s4_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    rc->phases.hold = ti_j784s4_reset_hold;
    rc->phases.exit = ti_j784s4_reset_exit;

    dc->realize = ti_j784s4_realize;
    dc->vmsd = &vmstate_ti_j784s4;
    object_class_property_add_bool(oc, "hfosc0-stopped",
                                   j784s4_get_hfosc0_stopped,
                                   j784s4_set_hfosc0_stopped);
    object_class_property_add(oc, "hfosc1-hz", "uint32", NULL,
                              j784s4_get_hfosc1_hz, j784s4_set_hfosc1_hz,
                              NULL, NULL);
    device_class_set_props(dc, ti_j784s4_properties);
    object_class_property_add_str(oc, "domain-map", j784s4_get_domain_map,
                                  NULL);
    ti_j784s4_pok_class_props(oc);
    /* Fixed system-bus mapping; created by the j784s4-evm machine. */
    dc->user_creatable = false;
}

static const TypeInfo ti_j784s4_types[] = {
    {
        .name = TYPE_TI_J784S4,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(TIJ784S4State),
        .instance_init = ti_j784s4_init,
        .class_init = ti_j784s4_class_init,
    },
    {
        .name = TYPE_J784S4_QOS_IOMMU,
        .parent = TYPE_IOMMU_MEMORY_REGION,
        .class_init = j784s4_qos_iommu_class_init,
    },
};

DEFINE_TYPES(ti_j784s4_types)
