/*
 * TI J784S4 (TDA4VH) SoC model: the A72 side, for a direct Linux boot
 *
 * See hw/arm/ti-j784s4.c for the provenance and limits of this model.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_ARM_TI_J784S4_H
#define HW_ARM_TI_J784S4_H

#include "hw/core/sysbus.h"
#include "hw/intc/arm_gicv3.h"
#include "hw/intc/arm_gicv3_its_common.h"
#include "hw/char/ti-am64-uart.h"
#include "hw/misc/ti-sec-proxy.h"
#include "hw/misc/ti-dmsc.h"
#include "hw/arm/ti-j784s4-fwl.h"
#include "hw/misc/ti-k3-ctrlmmr.h"
#include "hw/misc/ti-k3-gtc.h"
#include "hw/misc/ti-j784s4-gpu.h"
#include "hw/misc/ti-j7-msmc.h"
#include "hw/misc/ti-j7-nbss.h"
#include "hw/misc/ti-j7-cc-boot.h"
#include "hw/misc/ti-j7-cc-privid.h"
#include "hw/intc/ti-k3-intr.h"
#include "hw/gpio/ti-k3-gpio.h"
#include "hw/misc/ti-mailbox.h"
#include "hw/misc/ti-k3-hwspinlock.h"
#include "hw/timer/ti-k3-timermgr.h"
#include "hw/misc/ti-k3-ctset2.h"
#include "hw/misc/ti-k3-bwlim.h"
#include "hw/misc/ti-k3-dmpac-intd.h"
#include "hw/misc/ti-k3-dmpac-dof.h"
#include "hw/misc/ti-k3-dmpac-sde.h"
#include "hw/audio/ti-mcasp.h"
#include "hw/misc/ti-k3-pll.h"
#include "hw/misc/ti-k3-pllctrl.h"
#include "hw/misc/ti-k3-psc.h"
#include "hw/misc/ti-k3-clec.h"
#include "hw/misc/ti-k3-esm.h"
#include "hw/misc/ti-k3-ccmr5.h"
#include "hw/misc/ti-k3-cc-cfg.h"
#include "hw/misc/ti-rat.h"
#include "hw/intc/ti-k3-vim.h"
#include "hw/misc/ti-j7-ddrss.h"
#include "hw/dma/ti-k3-udmap.h"
#include "hw/dma/ti-k3-dru.h"
#include "hw/net/can/ti-mcanss.h"
#include "cpu.h"
#include "hw/cpu/cluster.h"
#include "hw/arm/ti-j784s4-unmodelled.h"
#include "hw/misc/ti-j784s4-c7x.h"
#include "qom/object.h"

#define TYPE_TI_J784S4 "ti-j784s4"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4State, TI_J784S4)

/* Two clusters of four Cortex-A72. */
#define TI_J784S4_A72_PER_CLUSTER   4
#define TI_J784S4_A72_NUM           8
/*
 * The eight Cortex-R5F cores (split mode): MCU R5FSS0 cores
 * 0-1, MAIN R5FSS0-2 cores 0-1, in the DMSC's R5 table order. When the
 * board asks for them they are CPUs 8-15, after the A72s, each in its own
 * cluster. The vCPU budget (max_cpus, and so MTTCG's TCG context count)
 * counts all eight.
 */
#define TI_J784S4_R5F_NUM           8
#define TI_J784S4_CPU_NUM           (TI_J784S4_A72_NUM + TI_J784S4_R5F_NUM)
/* Each core's tightly coupled memories, in its own view (r5_mpu.c) */
#define TI_J784S4_R5F_ATCM_BASE     0x00000000
#define TI_J784S4_R5F_BTCM_BASE     0x41010000
#define TI_J784S4_R5F_TCM_SIZE      (32 * KiB)
/* Core 0's TCM RAM, sized for its lockstep (64 KiB each, TRM 1.2.2) */
#define TI_J784S4_R5F_TCM0_RAM      (64 * KiB)

/* One R5 core: its cluster, CPU, private view, RAT and VIM. */
typedef struct TIJ784S4R5Core {
    CPUClusterState cluster;
    ARMCPU cpu;
    MemoryRegion view, sysmem, ratview, atcm, btcm, bootvec;
    MemoryRegion nonrat[4];     /* NON_RAT_SOC_REGIONs: past the RAT */
    /*
     * The core's masters past the RAT (RMST/WMST, the VBUSM peripheral
     * port): the SoC map, and over it the QoS gate while one of the
     * core's CBASS QoS maps gives ATYPE 1 (ti-j784s4.c j784s4_r5_gate_rw).
     */
    MemoryRegion bus, bussys, gate;
    struct TIK3CbassQos *qos_mem, *qos_pbdg;
    void *soc;
    int index;
    bool gated;
    TIRATState rat;
    TIK3VimState vim;
} TIJ784S4R5Core;

/* GIC-500: 960 SPIs (the interrupt routers reach INTID 976). */
#define TI_J784S4_GIC_NUM_SPI       960
#define TI_J784S4_MAIN_UART_NUM     10
#define TI_J784S4_SERDES_NUM        4
#define TI_J784S4_PCIE_NUM          4
/* MCAN: main_mcan0-17, then mcu_mcan0-1 */
#define TI_J784S4_MCAN_MAIN_NUM     18
#define TI_J784S4_MCAN_NUM          20

/* DDR: 2 GiB low bank, the rest in the high bank (TI's EVM layout). */
#define TI_J784S4_DDR_LO_BASE       0x80000000ULL
#define TI_J784S4_DDR_LO_MAX        0x80000000ULL
#define TI_J784S4_DDR_HI_BASE       0x880000000ULL
#define TI_J784S4_DDR_MAX           (32ULL * 1024 * 1024 * 1024)

/* Main domain UART8: the EVM's console (ttyS2), QEMU's first serial port. */
#define TI_J784S4_CONSOLE_UART      8

#define TI_J784S4_I2C_NUM 10
/* main_spi0-7, mcu_spi0-2 */
#define TI_J784S4_ADC_NUM 2
#define TI_J784S4_EPWM_NUM 6
#define TI_J784S4_ECAP_NUM 3        /* ECAP0-2, EQEP0-2 */
#define TI_J784S4_MCSPI_NUM 11
/* main_timer0-19 and mcu_timer0-9; RTI watchdog0-18, mcu_watchdog0-1 */
#define TI_J784S4_TIMER_NUM 30
#define TI_J784S4_RTI_NUM 21
/* ospi0, ospi1: Cadence OSPI (xlnx.versal-ospi), SSI bus "spi0" */
#define TI_J784S4_OSPI_NUM 2
/* main_sdhci0 (eMMC), main_sdhci1 (SD slot) */
#define TI_J784S4_SDHCI_NUM 2
#define TI_J784S4_CPSW9G_PORTS 8
#define TI_J784S4_CPSW_MCU     0   /* MCU_CPSW0 (CPSW2G) */
#define TI_J784S4_CPSW_MAIN1   1   /* main CPSW1 (CPSW2G) */
#define TI_J784S4_CPSW_9G      2   /* main_cpsw0 (CPSW9G) */
#define TI_J784S4_CPSW_NUM     3

/* One CPSW port's PHY, as the ti-k3-cpsw phy-* properties take it. */
typedef struct TIJ784S4PhyConf {
    uint32_t addr;          /* MDIO address, >= 32: no PHY */
    uint32_t type;          /* TI_K3_CPSW_PHY_* */
    uint32_t id;            /* generic PHYs: 0 the default */
    uint32_t pma_id;
    uint32_t pcs_id;
    uint32_t an_id;
    uint32_t speed;         /* Mb/s, 0 the variant's default */
    uint32_t half_duplex;
    uint32_t master;
    uint32_t mode;          /* TI_K3_CPSW_MODE_*, the port's phy-mode */
} TIJ784S4PhyConf;

/*
 * Interrupt routers, indices of TIJ784S4State.intr: main_gpio_intr
 * (TISCI dev 10, 180 inputs), wkup_gpio_intr (177, 120 inputs),
 * main_navss_intr (283, 490 inputs; mailbox users at 392..487, see
 * ti-j784s4.c), MAIN2MCU_LVL_INTRTR0 (173), MAIN2MCU_PLS_INTRTR0 (174),
 * CMPEVENT_INTRTR0 (11), TIMESYNC_INTRTR0 (176), MCU_NAVSS0_INTR_ROUTER_0
 * (324).
 */
enum {
    TI_J784S4_INTR_MAIN_GPIO,
    TI_J784S4_INTR_WKUP_GPIO,
    TI_J784S4_INTR_NAVSS,
    TI_J784S4_INTR_MAIN2MCU_LVL,
    TI_J784S4_INTR_MAIN2MCU_PLS,
    TI_J784S4_INTR_CMPEVENT,
    TI_J784S4_INTR_TIMESYNC,
    TI_J784S4_INTR_MCU_NAVSS,
    TI_J784S4_INTR_NUM
};

/* GPIO modules, indices of TIJ784S4State.gpio */
enum {
    TI_J784S4_GPIO_MAIN0,
    TI_J784S4_GPIO_MAIN2,
    TI_J784S4_GPIO_MAIN4,
    TI_J784S4_GPIO_MAIN6,
    TI_J784S4_GPIO_WKUP0,
    TI_J784S4_GPIO_WKUP1,
    TI_J784S4_GPIO_NUM
};
/* PADCONFIGn of WKUP_CTRL_MMR0 (0-100; CTRL_MMR0 has fewer, 0-71) */
#define TI_J784S4_PAD_WKUP_NUM  101

/* NAVSS0_MAILBOX_0 and NAVSS0_MAILBOX1_0: 12 clusters each. */
#define TI_J784S4_MBOX_CLUSTERS 12

enum { TI_J784S4_ESM_WKUP, TI_J784S4_ESM_MCU, TI_J784S4_ESM_MAIN };
/* Named GPIO outs of the SoC: the error pins (ERR_O of ESM0, WKUP_ESM0) */
#define TI_J784S4_SOC_SAFETY_ERRORN "soc-safety-errorn"
#define TI_J784S4_MCU_SAFETY_ERRORN "mcu-safety-errorn"
/*
 * Reset status output pins, active low (TRM SPRUJ52E Table 5-30): line
 * TI_J784S4_MCU_RESETSTATZ MCU_RESETSTATz (WKUP/MCU internal reset
 * released, with the start of WKUP_DMSC0's ROM), TI_J784S4_RESETSTATZ_MAIN
 * RESETSTATz (MAIN internal reset released).
 */
#define TI_J784S4_RESETSTATZ        "resetstatz"
#define TI_J784S4_MCU_RESETSTATZ    0
#define TI_J784S4_RESETSTATZ_MAIN   1
/*
 * PMIC_POWER_EN1 (data sheet: power enable output for the MAIN domain
 * supplies; TRM SPRUJ52E Figure 5-8, default on): WKUP_CTRL_MMR0
 * PMCTRL_SYS PMIC_EN drives it, active high.
 */
#define TI_J784S4_PMIC_POWER_EN1    "pmic-power-en1"

#define TI_J784S4_C7X_NUM 4
/* cluster CTSET, AN_4-7 CTSET, AN_4-7 CPAC0 CTSET (ti-j784s4-ccdebug.c) */
#define TI_J784S4_CC_CTSET_NUM (1 + 2 * TI_J784S4_C7X_NUM)
/* DBG/AET/TRC_OWN of each C71x CPAC0, AGGREGATOR_OWN of 6 CPT2 aggregators */
#define TI_J784S4_CC_OWN_NUM (3 * TI_J784S4_C7X_NUM + 2 + TI_J784S4_C7X_NUM)

#define TYPE_TI_J784S4_DBG_OWN "ti-j784s4-dbg-own"
OBJECT_DECLARE_SIMPLE_TYPE(TIJ784S4DbgOwnState, TI_J784S4_DBG_OWN)

/* One TI debug-unit ownership word (CLAIM 0, OWN 2:1); ti-j784s4-ccdebug.c */
struct TIJ784S4DbgOwnState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;
    uint32_t rsvd_mask;     /* property: reserved bits TI gives as R/W */
    uint32_t value;         /* the word as read */
};

#define TI_J784S4_MCASP_NUM 5

/* TIJ784S4State.sec_fuse[], named ti_j784s4_sec_fuse_names[] (DMSC props) */
#define TI_J784S4_SEC_FUSE_NUM  5
extern const char *const ti_j784s4_sec_fuse_names[TI_J784S4_SEC_FUSE_NUM];

/*
 * The SoC variant (j742s2-evm): TI_J784S4_VARIANT_J784S4 the
 * full die (the model's default, the TDA4VH/AM69A of the EVM), or
 * TI_J784S4_VARIANT_J742S2 the reduced die of TI's J742S2 (TDA4VPE/APE,
 * data sheet SPRSPB4C Table 4-1): one A72 cluster (cores 0-3), DDRSS0-1
 * only, no SERDES2, no C71_3, JTAG_USER_ID PKG 7 (TRM SPRUJ52E Table 1-2).
 */
#define TI_J784S4_VARIANT_J784S4    0
#define TI_J784S4_VARIANT_J742S2    1
#define TI_J742S2_A72_NUM           4
#define TI_J742S2_DDRSS_NUM         2
#define TI_J742S2_C7X_NUM           3
/*
 * TI_J784S4_VARIANT_TDA4XP: the full die in the same ALY package with
 * TDA4VP88's cuts (the SoC this machine emulates; data sheet SPRSP79D Table 4-1, TDA4VP88/TDA4AP88 columns):
 * C7x and MMA "Tri Core" (no C71_3), DDRSS3 "No", one video codec
 * ("Enc/Dec 480 MP/s", no CODEC1); eight A72, eight R5F, SERDES0/1/2/4
 * as the J784S4. The machine's part=tda4vp88 sets it.
 */
#define TI_J784S4_VARIANT_TDA4XP    2
#define TI_TDA4XP_DDRSS_NUM         3
#define TI_TDA4XP_C7X_NUM           3
/*
 * The GPU cut (SPRSP79D Table 4-1, Graphics Accelerator IMG BXS-4-64:
 * TDA4AH88 and TDA4AP88 "No", TDA4VH88 and TDA4VP88 "Yes"; nothing else
 * in the table sets the A parts apart): not a variant of its own but the
 * SoC property has-gpu (default on), off for the machine's part=tda4ah88
 * (variant J784S4) and part=tda4ap88 (variant TDA4XP).
 *
 * The J742S2 production parts (SPRSPB4C Table 4-1, the j742s2-evm's
 * part=), the J742S2 variant with SoC properties: fused-cuts on (the
 * DEVICE_FEATURE enable bits of what the reduced die lacks clear: A72
 * cluster 1, C71_CORE3, EMIF2/3, SERDES2; off, the default, the superset
 * XJ742S2 with every bit set); has-gpu off on TDA4APE6/TDA4APE4 (GPU
 * "No"); has-serdes0, has-vpac1 and has-codec1 off on TDA4VPE4/TDA4APE4
 * (note 6: no SERDES0 lanes; VPAC "1" against "2"; VENC/VDEC "Enc/Dec
 * 480MP/s" against 960, one codec).
 */
/*
 * WKUP_CTRL_MMR0 JTAG_USER_ID (0x43000018; TRM SPRUJ52E Table 1-2): DEVICE_ID
 * 31:16 from the data sheet's device comparison, PKG 2:0. J784S4: the EVM's
 * TDA4VH88 0x2BC0 (SPRSP79D Table 4-1) and PKG 5 (ALY, 31 mm), the value the
 * eFuse work (branch j784s4-w3-efuse) gives; J742S2: the superset part
 * XJ742S2 of TI's J742S2 EVM, 0x2B25 (SPRSPB4C Table 4-1 footnote 10), PKG
 * 7 (AND, 27 mm). TDA4xP: TDA4VP88 0x2BD0 (SPRSP79D Table 4-1), PKG 5;
 * the parts without the GPU, TDA4AH88 0x2BC8 and TDA4AP88 0x2BD8, PKG 5;
 * XJ784S4, the J784S4 superset: 0x2B21 (Table 4-1 note 10), PKG 5.
 * The J742S2 production parts (SPRSPB4C Table 4-1), PKG 7: TDA4VPE6
 * 0x2BEA, TDA4APE6 0x2BEB, TDA4VPE4 0x2BE8, TDA4APE4 0x2BE9.
 * The AM69 parts (SPRSP92F Table 4-1), PKG 5 (ALY, their one package):
 * AM69A98 0x2BE0, AM69A78 0x2BE2, AM6958 0x2BE3.
 */
#define TI_J784S4_JTAG_USER_ID      0x2bc00005
#define TI_J742S2_JTAG_USER_ID      0x2b250007
#define TI_TDA4VP88_JTAG_USER_ID    0x2bd00005
#define TI_TDA4AH88_JTAG_USER_ID    0x2bc80005
#define TI_TDA4AP88_JTAG_USER_ID    0x2bd80005
#define TI_XJ784S4_JTAG_USER_ID     0x2b210005
#define TI_TDA4VPE6_JTAG_USER_ID    0x2bea0007
#define TI_TDA4APE6_JTAG_USER_ID    0x2beb0007
#define TI_TDA4VPE4_JTAG_USER_ID    0x2be80007
#define TI_TDA4APE4_JTAG_USER_ID    0x2be90007
#define TI_AM69A98_JTAG_USER_ID     0x2be00005
#define TI_AM69A78_JTAG_USER_ID     0x2be20005
#define TI_AM6958_JTAG_USER_ID      0x2be30005

/* Machine property psc-gate (ti-j784s4-psc-gate.c) */
typedef enum J784S4PscGateMode {
    J784S4_PSC_GATE_OFF,
    J784S4_PSC_GATE_LOG,
    J784S4_PSC_GATE_ON,
} J784S4PscGateMode;

typedef struct J784S4PscGate J784S4PscGate;

struct TIJ784S4State {
    SysBusDevice parent_obj;

    /*
     * soc-variant (TI_J784S4_VARIANT_*), set by the board; a72_num, the
     * A72s that exist (8, or 4 on J742S2: a72[4..7] are unparented at
     * realize); jtag_user_id the WKUP JTAG_USER_ID (property jtag-user-id,
     * 0: the variant's).
     */
    uint8_t variant;
    /* property has-gpu: the part has the GPU (false: TDA4AH88/TDA4AP88) */
    bool has_gpu;
    /*
     * properties has-serdes0, has-vpac1, has-codec1: the part has the
     * block (false: TDA4VPE4/TDA4APE4); fused-cuts: DEVICE_FEATURE shows
     * the reduced die's absent blocks as off (the J742S2 production parts)
     */
    bool has_serdes0;
    bool has_vpac1;
    bool has_codec1;
    bool fused_cuts;
    /*
     * properties has-ufs, has-c7x, has-vpac0, has-dmpac: the part has the
     * block (has-ufs false: the AM69 parts; the others false: AM6958;
     * SPRSP92F Table 4-1). has-c7x off: no C71SS at all; has-dmpac off
     * clears only the DMPAC fuses (hw/arm/ti-j784s4.c says why)
     */
    bool has_ufs;
    bool has_c7x;
    bool has_vpac0;
    bool has_dmpac;
    uint32_t a72_num;
    uint32_t jtag_user_id;
    /* WKUP IO_VOLTAGE_STAT, the board's I/O groups (io-voltage-stat) */
    uint32_t io_voltage_stat;
    ARMCPU a72[TI_J784S4_A72_NUM];
    GICv3State gic;
    GICv3ITSState its;

    MemoryRegion msmc_sram;
    TIJ7MsmcState msmc_cfg;     /* MSMC_CFGS0 0x6e000000 */
    TIJ7MsmcState msmc2_cfg;    /* MSMC2_CFGS0 0x6c800000 */
    TIJ7NbssState nbss;         /* NAVSS0 north bridge 0x03700000 */
    TIJ7CcBootState cc_boot;    /* COMPUTE_CLUSTERHP0_DMSC_BOOT 0x45a00000 */
    TIJ7CcPrividState cc_privid; /* DMSC_PRIVID 0x45830000, DBG 0x45900000 */
    MemoryRegion mcu_sram;
    MemoryRegion psram2k;
    MemoryRegion psram1k;
    MemoryRegion msram512k[3];  /* MSRAM_512K0-2_RAM 0x4f02000000 */
    MemoryRegion vpac_sl2[2];   /* VPAC0/1 SL2 0x4f00000000 (+0x400000) */
    MemoryRegion navss_msram;   /* NAVSS0_MSRAM0_SLV_RAM 0x30000000 */
    /* MCU_NAVSS0_UDMASS_MSRAM0/1 and the MCU ring accelerator's DST view */
    MemoryRegion mcu_navss_msram[2];
    MemoryRegion mcu_ringacc_dst;
    MemoryRegion mcu_ringacc_dst_sys;
    MemoryRegion mcu_psram0;
    MemoryRegion hsm_sram;      /* WKUP_SMS0_HSM_SRAM0_0..SRAM1 0x43c00000 */

    AM64Uart main_uart[TI_J784S4_MAIN_UART_NUM];
    AM64Uart mcu_uart0;
    AM64Uart wkup_uart0;

    TISecProxyState sec_proxy;
    /*
     * The MCU NAVSS secure proxy (TI's R5 SPL, host 4, sends on 8 and reads
     * on 6) and the SA3 one (thread 5: TIFS's boot notification to it).
     */
    TISecProxyState sec_proxy_mcu;
    TISecProxyState sec_proxy_sa3;
    /*
     * The R5 boot path (tiboot3=): the DMSC, as TIFS, sends the R5 SPL its
     * boot notification on the SA3 proxy's thread 5 at reset.
     */
    bool r5_boot_notify;
    /*
     * Set by the board before realize when it boots A72 code with no R5
     * SPL in front (-kernel, tispl=): each reset then leaves the GTC and
     * its clock as TI's R5 SPL would (CNTCR 3, CNTFID0 200 MHz,
     * GTC_CLKSEL 1). Clear (tiboot3=, or nothing to boot) they keep TI's
     * reset values: the GTC off at MAIN_PLL3 HSDIV1. Set, serial_hd(0)'s
     * UART also starts as that SPL's ns16550_init leaves it ("fw-console":
     * 16x mode, 115200 8N1), as for -kernel.
     */
    bool spl_standin;
    /*
     * Secure boot, set by the board before realize:
     * TI_DMSC_DEV_TYPE_* (SEC_MGR SYS_STATUS and the DMSC's checks) and
     * the OTP stand-ins the DMSC checks (smpkh: 128 hex digits or NULL).
     */
    uint8_t device_type;
    char *smpkh;
    /*
     * eFuse values: "NAME=value,..." with TI's sheet 76 register
     * names (CTRL_MMR_CFG0_ left out, "MAIN."/"MCU."/"WKUP." before a
     * name two instances share), each a fuse-loaded CTRL_MMR register's
     * power-on value; parsed into efuse_ovr ("inst:offset" -> value).
     */
    char *efuse;
    GHashTable *efuse_ovr;
    /*
     * The DMSC's OTP (ti-dmsc-otp.c): extended OTP MMRs (hex, MMR 0
     * first, or NULL), the software revisions SBL (the ROM's tiboot3
     * check also uses it), SYSFW, SEC_BRDCFG, the key count and revision
     * (UINT32_MAX: the DMSC's default for the device type).
     */
    char *ext_otp;
    uint32_t swrev_sbl;
    uint32_t swrev_brdcfg;
    uint32_t keycnt;
    uint32_t keyrev;
    bool smpkh_spki;
    uint32_t swrev_sysfw;
    bool auth_strict;
    /*
     * More DMSC fuses as hex strings or NULL (TI_J784S4_SEC_FUSE_*: bmpkh,
     * smek, bmek, kek, soc-uid; ti-dmsc.h), and whether QEMU stands in
     * for the boot chain that brings the security board configuration
     * (no tiboot3=, but -kernel or tispl=): TI's defaults from reset.
     */
    char *sec_fuse[TI_J784S4_SEC_FUSE_NUM];
    bool sec_bcfg_standin;
    TIDmscState dmsc;
    TIK3CtrlMmrState wkup_ctrlmmr;
    /*
     * CTRL_MMR0 (0x00100000) and MCU CTRL_MMR0 (0x40f00000): the Ethernet
     * port mode registers and the MCU MAC_ID efuse copy.
     */
    DeviceState *main_ctrlmmr;
    DeviceState *mcu_ctrlmmr;

    /* main_i2c0-6, mcu_i2c0-1, wkup_i2c0: OMAP-I2C V2 controllers */
    DeviceState *i2c[TI_J784S4_I2C_NUM];

    /* McSPI controllers; their SSI buses are named as the dtb aliases */
    DeviceState *mcspi[TI_J784S4_MCSPI_NUM];
    DeviceState *adc[TI_J784S4_ADC_NUM];
    /*
     * MCU_ADC_EXT_TRIGGER0/1 to each ADC through the debounce of that ADC's
     * AIN0 pad (j784s4_adc_ext_trigger()): bit 2 i + n of adc_trig_out is
     * the level ADC i sees of pin n; adc_trig_pend: a change held back
     * until adc_trig_deadline (its timer)
     */
    uint8_t adc_trig_out;
    uint8_t adc_trig_pend;
    int64_t adc_trig_deadline[TI_J784S4_ADC_NUM * 2];
    QEMUTimer *adc_trig_db[TI_J784S4_ADC_NUM * 2];
    DeviceState *epwm[TI_J784S4_EPWM_NUM];    /* main_ehrpwm0-5 */
    DeviceState *ecap[TI_J784S4_ECAP_NUM];
    DeviceState *eqep[TI_J784S4_ECAP_NUM];
    DeviceState *mcu_pdma_adc;

    TIK3IntrState intr[TI_J784S4_INTR_NUM];
    /* GIC_MESSAGE_BASED_SPIS (0x01810000) and GIC_TRANSLATER (0x01000000) */
    MemoryRegion gic_mbspi;
    MemoryRegion gic_translater;
    /*
     * The GIC's AXI4 master: its "sysmem" link, passing the ITS's and the
     * redistributors' accesses to the system memory; a failed access
     * pulses gic_axim_err[] (GIC_AXIM_ERR to ESM0 660, the CLEC's
     * GIC500SS_VBUSM_TO_GASKET source of ESM out 61)
     */
    MemoryRegion gic_axim;
    qemu_irq gic_axim_err[2];
    /*
     * main_gpio0/2/4/6 and wkup_gpio0/1 (ti-k3-gpio), as children
     * main-gpio0 ... wkup-gpio1, in that order (TI_J784S4_GPIO_*).
     */
    TIK3GpioState gpio[TI_J784S4_GPIO_NUM];
    /* ti-j784s4-pads.c: bits of the -d unimp lines logged (once each) */
    uint32_t pad_logged;
    /*
     * ti-j784s4-pads.c: per MAIN (0) and WKUP (1) pad, its deep-sleep
     * state: in deep sleep since, driving and its level at entry (the
     * "previous state" a DS_EN 0 pad keeps)
     */
    uint8_t pad_ds[2][TI_J784S4_PAD_WKUP_NUM];
    /* mailbox0_cluster0-11 and mailbox1_cluster0-11 */
    TIMailboxState mailbox0[TI_J784S4_MBOX_CLUSTERS];
    TIMailboxState mailbox1[TI_J784S4_MBOX_CLUSTERS];
    /* C71SS0-3 as the A72s see them; no C7x code runs (c7x.md) */
    TIJ784S4C7xState c7x[TI_J784S4_C7X_NUM];
    TIK3HwSpinlockState hwspinlock;
    /* NAVSS0_TIMERMGR_0/1 (TISCI 317, 318) */
    TIK3TimermgrState timermgr[2];
    TIK3Ctset2State dmpac_ctset;
    /* CODEC0/1 VBUSM limiters: [0..1] write, [2..3] read */
    TIK3BwlimState codec_bwlim[4];
    TIK3Ctset2State cc_ctset[TI_J784S4_CC_CTSET_NUM];
    TIJ784S4DbgOwnState cc_own[TI_J784S4_CC_OWN_NUM];
    /* DMPAC0_INTD_0: the DMPAC sub-modules raise their events here */
    TIK3DmpacIntdState dmpac_intd;
    TIK3DmpacDofState dmpac_dof;
    TIK3DmpacSdeState dmpac_sde;
    /* DMPAC0_DRU_0: the DMPAC's UTC (hw/dma/ti-k3-dru.c) */
    TIK3DruState dmpac_dru;
    /* McASP0-4, CFG port (hw/audio/ti-mcasp.c) */
    TIMcaspState mcasp[TI_J784S4_MCASP_NUM];
    /*
     * MCAN (MCANSS wrapper + Bosch M_CAN core): main_mcan0-17, mcu_mcan0-1;
     * mcan_bus[i], set by the board before realize, is its can-bus.
     */
    TIMcanssState mcan[TI_J784S4_MCAN_NUM];
    CanBusState *mcan_bus[TI_J784S4_MCAN_NUM];
    TIK3PllState mcu_pll;
    TIK3PllState main_pll;
    TIK3PllCtrlState pllctrl[2];    /* WKUP_PLLCTRL0, PLLCTRL0 */
    TIK3PscState wkup_psc;
    TIK3PscState main_psc;
    TIK3PscState main_psc1;
    TIK3ClecState clec;
    /* the GIC SPI inputs' handler under the CLEC's tap (clec_links) */
    qemu_irq_handler gic_spi_handler;
    void *gic_spi_opaque;
    TIK3CcCfgState cc_cfg;
    TIJ7DdrssState ddrss;
    /* main NAVSS INTA (ti-k3-inta) and ring accelerator (ti-k3-ringacc) */
    /*
     * Error Signaling Modules (ti-k3-esm): WKUP_ESM0, MCU_ESM0, ESM0 in
     * that order (TI_J784S4_ESM_*), and MCU_R5FSS0's CCMR5 (ti-k3-ccmr5).
     */
    DeviceState *esm[3];
    /*
     * POK supervision (hw/arm/ti-j784s4-pok.c): per supply its forced
     * state (ok/uv/ov, the SoC's pok-<supply> properties) and its voltage
     * in mV (pok-<supply>-mv); per PRG output line its comparator config
     * last seen, settle and fail-sample counters, filtered output; per
     * PRG its ping-pong position and whether its cycle under way began
     * on (or took in) a change; the 1.25 us sample clock, which runs only
     * while a sample can differ from the last. The last supply,
     * vddr-cpu, has no POK: the glitch detectors' (below) only.
     */
#define TI_J784S4_POK_SUPPLIES 14
#define TI_J784S4_POK_LINES 25
#define TI_J784S4_POK_PRGS 3
    uint8_t pok_supply[TI_J784S4_POK_SUPPLIES];
    uint32_t pok_mv[TI_J784S4_POK_SUPPLIES];
    uint32_t pok_cfg[TI_J784S4_POK_LINES];
    uint8_t pok_settle[TI_J784S4_POK_LINES];
    uint8_t pok_fails[TI_J784S4_POK_LINES];
    bool pok_active[TI_J784S4_POK_LINES];
    bool pok_out[TI_J784S4_POK_LINES];
    uint8_t pok_phase[TI_J784S4_POK_PRGS];
    bool pok_dirty[TI_J784S4_POK_PRGS];
    QEMUTimer *pok_timer;
    /*
     * Power glitch detectors (WKUP_CTRL_MMR0 *_GLDTC_CTRL/STAT): the
     * comparator outputs of the "gldtc-glitch" gpio-in lines, bit 2i the
     * low and bit 2i + 1 the high comparator of detector i; ORed with
     * the comparators on the supplies (hw/arm/ti-j784s4-pok.c): per
     * detector its low-pass filter's output in uV at time pgd_t (ns), the
     * input and GLDTC_CTRL it has had since, and a timer for the settle.
     */
    /*
     * USARTn_CLK_CTRL (sheet 76): the UART functional clock divider in
     * use, loaded from CLK_DIV by a 0 -> 1 write of CLK_DIV_LD (bit 16),
     * and the CLK_DIV_LD value last written (bit n for USARTn).
     */
    uint8_t usart_div[TI_J784S4_MAIN_UART_NUM];
    uint32_t usart_div_ld;
    /*
     * MCU_OBSCLK_CTRL (sheet 76, WKUP_CTRL_MMR0 8000h): the output divider
     * in use (CLK_DIV, bits 11:8, loaded by a 0 -> 1 write of CLK_DIV_LD,
     * bit 16) and the CLK_DIV_LD value last written.
     */
    uint8_t mcu_obsclk_div;
    bool mcu_obsclk_ld;
#define TI_J784S4_GLDTC_NUM 7
    uint32_t gldtc_cmp;
    int64_t pgd_avg[TI_J784S4_GLDTC_NUM];
    int64_t pgd_t[TI_J784S4_GLDTC_NUM];
    int64_t pgd_in[TI_J784S4_GLDTC_NUM];
    uint32_t pgd_ctrl[TI_J784S4_GLDTC_NUM];
    QEMUTimer *pgd_timer;
    DeviceState *mcu_ccmr5;
    /* The SoC's error pins, active low (named GPIO outs, see below) */
    qemu_irq soc_safety_errorn;
    qemu_irq mcu_safety_errorn;
    /* MCU_RESETSTATz, RESETSTATz (TI_J784S4_RESETSTATZ outs) */
    qemu_irq resetstatz[2];
    qemu_irq pmic_power_en1;
    DeviceState *inta;
    /*
     * The INTAs on the global event fabric (ti_j784s4_event_fabric()):
     * main UDMASS, MCU UDMASS, MODSS 0, MODSS 1.
     */
    DeviceState *etl_inta[4];
    DeviceState *ringacc;
    TIK3UdmapState main_udmap;
    /* COMPUTE_CLUSTER0 DRU0 (0x6D000000): ti_j784s4_realize_dru() */
    TIK3DruState dru0;
    /*
     * MCU NAVSS: ring accelerator (TISCI 328, ti-k3-ringacc) and UDMAP
     * (329, ti-k3-udmap; the MCU CPSW's PSI-L peer), built by
     * ti_j784s4_realize_mcu_navss().
     */
    DeviceState *mcu_ringacc;
    TIK3UdmapState *mcu_udmap;
    /* DM timers (v2 layout) and RTI watchdogs */
    DeviceState *timer[TI_J784S4_TIMER_NUM];
    /*
     * The timer pins (TRM 5.5.8.3): TIMERIO0-7 (MAIN) and MCU_TIMERIO0-9,
     * named GPIO ins "timer-io" / "mcu-timer-io" (capture inputs through
     * CTRL_MMR TIMERn_CTRL CAP_SEL) and outs "timer-io-out" /
     * "mcu-timer-io-out" (driven through TIMERIOn_CTRL OUT_SEL); each
     * timer's PWM level and the pins' input levels.
     */
#define TI_J784S4_TIMERIO_NUM 8
#define TI_J784S4_MCU_TIMERIO_NUM 10
    qemu_irq timerio_out[TI_J784S4_TIMERIO_NUM + TI_J784S4_MCU_TIMERIO_NUM];
    bool timerio_in[TI_J784S4_TIMERIO_NUM + TI_J784S4_MCU_TIMERIO_NUM];
    bool timer_pwm[TI_J784S4_TIMER_NUM];
    /* each timer's TCLR GPO_CFG (timer_gpocfg): 1 = its pad is an input */
    bool timer_gpocfg[TI_J784S4_TIMER_NUM];
    /*
     * The CPTS GENF lines a timer's CLK_SEL can pick as its clock (main
     * TIMERn_CLKSEL 12-15, MCU_TIMERn_CLKSEL 6), their levels, and each
     * timer's edge clock now (0 none, 1 the previous timer's PWM, 2 + g
     * GENF line g): hw/arm/ti-j784s4.c j784s4_timer_edge_update().
     */
#define TI_J784S4_TIMER_GENF_NUM 5
    bool timer_genf[TI_J784S4_TIMER_GENF_NUM];
    uint8_t timer_edge_src[TI_J784S4_TIMER_NUM];
    DeviceState *rti[TI_J784S4_RTI_NUM];
    DeviceState *ospi[TI_J784S4_OSPI_NUM];
    /*
     * main_sdhci0 (eMMC) and main_sdhci1 (SD slot): QEMU's SDHCI and its
     * SS/PHY window stub
     */
    DeviceState *sdhci[TI_J784S4_SDHCI_NUM];
    DeviceState *sdhci_phy[TI_J784S4_SDHCI_NUM];
    /* MCU_CPSW0 and main CPSW1 (CPSW2G), CPSW9G (main_cpsw0): ti-k3-cpsw */
    DeviceState *mcu_cpsw;
    DeviceState *main_cpsw1;
    DeviceState *main_cpsw0;
    DeviceState *main_cpts;     /* NAVSS0_CPTS_0, ti-k3-cpts */
    DeviceState *pvu[2];        /* NAVSS0_PVU_0/1, ti-k3-pvu */
    DeviceState *cbass_qos_ac;  /* CBASS_AC_NONSAFE0's QoS (LDC reads) */
    DeviceState *cbass_qos_rc;  /* CBASS_RC0's QoS (MMCSD1's DMA) */
    DeviceState *cbass_qos_hc2; /* CBASS_HC2_0's QoS (MMCSD0's DMA) */
    /*
     * MMCSD0's and MMCSD1's DMA views: their CBASS_HC2_0 / CBASS_RC0 QoS
     * maps (ATYPE 1 via a PVU)
     */
    IOMMUMemoryRegion mmcsd_dma[TI_J784S4_SDHCI_NUM];
    /*
     * Port n's PHY of CPSW c (TI_J784S4_CPSW_MCU, _MAIN1, _9G) in
     * cpsw_phy[c][n - 1]: set by instance_init to the EVM's (MCU_CPSW0
     * and CPSW1: DP83867 at 0; CPSW9G ports 1-4 none, ports 5-8 VSC8514
     * at 0x11, 0x12, 0x10, 0x13, TI's quad-port overlay); a board may
     * change it before realize. Becomes the CPSW's phy-* properties.
     */
    TIJ784S4PhyConf cpsw_phy[TI_J784S4_CPSW_NUM][TI_J784S4_CPSW9G_PORTS];
    /*
     * CPSW9G port n's peer in cpsw9g_peer[n - 1], set by a board before
     * realize (e.g. a switch's uplink, cpsw9g-switch-port): that port takes
     * it instead of the next -nic.
     */
    NetClientState *cpsw9g_peer[TI_J784S4_CPSW9G_PORTS];
    /* SERDES0, 1, 2, 4 in that order. */
    DeviceState *serdes[TI_J784S4_SERDES_NUM];
    DeviceState *pcie[TI_J784S4_PCIE_NUM];
    TIK3GtcState gtc;
    TIJ784S4GpuState gpu;       /* GPU wrapper 0x4e20000000 */
    Notifier gtc_listener;  /* the A72s recompute their timers */

    /*
     * Set by the board before realize: the A72s' reset
     * vector (rvbar; 0 for the -kernel path, TF-A's entry for the
     * firmware path) and the boot pins: mcu_bootmode the MCU_BOOTMODE
     * pins 9:0, main_bootmode the BOOTMODE pins 7:0 (TRM SPRUJ52E Tables
     * 4-2, 4-7), latched into WKUP DEVSTAT/BOOTCFG (0x43000030/34: MCU in
     * 9:0, MAIN in 23:16) and MAIN DEVSTAT/BOOTCFG (0x00100030/34).
     */
    uint64_t a72_rvbar;
    /*
     * Properties, set by the board before realize.
     * console-uart: the main UART (0-9) that takes serial_hd(0); default 8,
     * the EVM's console. a72-has-el3: false
     * gives the A72s no EL3 (a hypervisor's path, -kernel
     * without -dtb: QEMU plays EL3 and answers PSCI over SMC at EL2).
     */
    uint8_t console_uart;
    bool a72_has_el3;
    /*
     * Set by the board before realize. r5f_num: how many R5 cores are
     * CPUs (0, 1 = MCU R5FSS0 core 0, or 8). mcu_r5f: MCU
     * R5FSS0 core 0 boots itself (tiboot3=, mcu-r5f=on) and all A72s stay
     * off: the R5 boots first, as on the chip. The other R5 CPUs start
     * off and run when TISCI releases them (ti-dmsc-proc.c).
     */
    uint32_t r5f_num;
    bool mcu_r5f;
    /*
     * TI's boot ROM ran (the board's tiboot3= route): the SoC starts in
     * what the ROM leaves for the R5 SPL (ti_j784s4_realize_pll_psc()).
     */
    bool rom_boot;
    /*
     * The eFuse lockstep default per R5F cluster, bit 0 MCU R5FSS0, bits
     * 1-3 MAIN R5FSS0-2 (the DMSC's "r5-lockstep-en"; set by the board).
     */
    uint32_t r5_lockstep_en;
    /* Per cluster (bit as above): lockstep in effect; TCM combine disabled */
    uint32_t r5_lockstep_on;
    uint32_t r5_tcm_combine_dis;
    TIJ784S4R5Core r5[TI_J784S4_R5F_NUM];
    /*
     * The TCMs' RAM (always there), and their aliases at the SoC
     * addresses (TRM 6.3.2.2.2: reachable over the TCM VBUSM slave port).
     */
    MemoryRegion r5_atcm_ram[TI_J784S4_R5F_NUM];
    MemoryRegion r5_btcm_ram[TI_J784S4_R5F_NUM];
    MemoryRegion r5_atcm_soc[TI_J784S4_R5F_NUM];
    MemoryRegion r5_btcm_soc[TI_J784S4_R5F_NUM];
    /*
     * CTRL_MMR kick protection (board property ctrlmmr-lock): on, every
     * partition locked at reset and writes to a locked one refused (TRM
     * SPRUJ52E 5.1.2.3); auto (default), the same, but with spl_standin
     * (A72 code booted with no R5 SPL) the partitions TI's SPL unlocks
     * start unlocked; off, the kick state is only stored.
     */
    OnOffAuto ctrlmmr_lock;
    /*
     * PADCONFIGn TX_DIS and PULLUDEN/PULLTYPESEL act on the GPIO pads
     * (board property pad-electrical; ti-j784s4-pads.c): on; auto
     * (default), the same, but not with spl_standin (A72 code booted
     * with no R5 SPL: nothing programs the board's pads); off, every pad
     * drives and no pad pulls.
     */
    OnOffAuto pad_electrical;
    uint32_t mcu_bootmode;
    uint32_t main_bootmode;
    /* MAIN-domain reset (ti_j784s4_main_reset_request()) */
    QEMUBH *main_rst_bh;
    QEMUTimer *main_por_timer;
    /*
     * A72 core LPSCs raised while the DMSC was in reset (a write the
     * machine made during its reset, QEMU's -device loader): the core
     * starts once the reset is over (ti_j784s4_a72_lpsc()).
     */
    QEMUBH *a72_lpsc_bh;
    uint8_t a72_lpsc_pending;
    uint32_t main_rst_src;      /* RESET_SRC_STAT bits of the pending reset */
    uint32_t main_last_rst_src; /* the same bits of the last one done */
    bool main_por_latched;      /* PORz held back by POR_RST_ISO_DONE_Z */
    /* a MAIN warm reset held back by SOC_WARMRST_ISO_DONE_Z */
    bool main_warm_latched;
    /* main_rst_bh scheduled and not yet run (migrated: re-armed on load) */
    bool main_rst_pending;
    /* MCU_RESETz and RESET_REQz input pins (gpio-in, active low), 1 = high */
    bool mcu_resetz_pin, reset_reqz_pin;
    /* a machine reset is running (ti_j784s4_reset_begin/end()) */
    bool in_reset;
    /* the last reset left the CPUs off: the VTM's alert was high */
    bool thermal_hold;
    uint32_t main_resets;       /* MAIN resets done, for tests and traces */
    void (*main_reset_notify)(void *opaque);
    void *main_reset_opaque;
    /*
     * The low-power modes (hw/arm/ti-j784s4-lpm.c): suspended in lpm_mode
     * (TISCI_MSG_VALUE_SLEEP_MODE_*), lpm_request ENTER_SLEEP's mode for
     * the suspend notifier (0: none), the pads' wake per IO chain, the
     * PMIC_WAKE output, the wake source of the last exit; lpm_cold_resume
     * (board, before realize): the exit goes through the power-on reset
     * and TI's R5 SPL (tiboot3=); lpm_core_resume (board): an exit starts
     * ENTER_SLEEP's core at its resume address (tispl=).
     */
    bool lpm_suspended;
    uint8_t lpm_mode;
    uint8_t lpm_request;
    uint8_t lpm_wake_source;
    bool lpm_io_wake[2];
    bool lpm_io_wake_seen[2];   /* a pad of the chain woke this suspend */
    bool lpm_pmic_off_request;  /* the PMIC took the rails down by itself */
    bool lpm_pmic_wake_level;   /* PMIC_WAKE0 ("pmic-wake" 0) */
    bool lpm_pmic_wake1_level;  /* PMIC_WAKE1 ("pmic-wake" 1); migrated */
    bool lpm_cold_resume;
    bool lpm_core_resume;
    qemu_irq lpm_pmic_wake[2];
    Notifier lpm_suspend;
    void (*lpm_board)(void *opaque, uint8_t mode, bool enter);
    void *lpm_board_opaque;
    /* Every part of the map no model answers */
    TIJ784S4Unmodelled unmodelled;
    /* MAIN_CBASS0_ERR, MCU_CBASS0_ERR, WKUP_CBASS0_ERR: null errors */
    TIK3CbassErr cbass_err[TI_J784S4_UNMOD_CBASS_NUM];
    /*
     * WKUP_CTRL_MMR0 DBG/FW/NONFW/MAIN_CBA_ERR_STAT: the bits of the
     * loggers holding an error (their "err" lines; j784s4_cba_stat_sync())
     */
    uint32_t cba_err_stat[4];
    /* MTOGs whose forced timeout is held (bit = j784s4_mtog[] index) */
    uint64_t mtog_timed_out;
    /*
     * ATL0 and the pads its word select muxes (CTRL_MMR0 ATL_AWSn_SEL /
     * ATL_BWSn_SEL) choose from: bits 0-4 McASP0-4 AFSX, 8-12 McASP0-4
     * AFSR, 16-17 AUDIO_EXT_REFCLK0-1. atl_ws_pins: the levels from
     * outside (SoC GPIO inputs "mcasp-afsx", "mcasp-afsr",
     * "audio-ext-refclk"); atl_ws_drv: the McASPs' own drive of their
     * AFSX/AFSR pins (their "pin-out" 28 / 31).
     */
    DeviceState *atl;
    uint32_t atl_ws_pins;
    uint32_t atl_ws_drv;
    /* Firewall enforcement, CBASS_FW view, _GLB loggers */
    TIJ784S4Fwl fwl;
    /*
     * Device MMIO gated on its LPSC (machine psc-gate): off (default),
     * log or on; one gate per window of the table, mapped at realize
     */
    J784S4PscGateMode psc_gate;
    J784S4PscGate *psc_gates;
};

/* CTRLMMR_WKUP_RESET_SRC_STAT bits (sheet 76, 0x43000050) */
#define TI_J784S4_RST_SRC_PORZ_PIN        (1U << 11)
#define TI_J784S4_RST_SRC_SW_MAIN_POR     (1U << 3)
#define TI_J784S4_RST_SRC_SW_MAIN_WARMRST (1U << 1)
#define TI_J784S4_RST_SRC_WARM_OUT_RST    (1U << 16)
#define TI_J784S4_RST_SRC_SW_MCU_WARMRST  (1U << 0)
#define TI_J784S4_RST_SRC_THERMAL_RST     (1U << 24)
#define TI_J784S4_RST_SRC_RESET_REQZ_PIN  (1U << 9)
#define TI_J784S4_RST_SRC_MCU_RSTZ_PIN    (1U << 8)

/*
 * A MAIN-domain reset with RESET_SRC_STAT cause @src: PORz (the PMIC's
 * nRSTOUT_SOC) is held back while POR_RST_ISO_DONE_Z is set, the software
 * resets are not. Done in a bottom half; @notify (the board) runs after
 * it, with the A72s off, to restart them.
 */
void ti_j784s4_main_reset_request(TIJ784S4State *s, uint32_t src);
/*
 * A whole-device warm reset with cause @src (RESET_SRC_STAT bits, e.g.
 * WARM_OUT_RST for WKUP_DMSC0's warm reset, TRM SPRUJ52E Table 5-29): a
 * QEMU system reset after which RESET_SRC_STAT keeps its bits and adds
 * @src (a power-on, any other system reset, clears it).
 */
void ti_j784s4_warm_reset_request(TIJ784S4State *s, uint32_t src);
/*
 * A power-on requested after a warm one and before the reset: the ESMs',
 * the VTM's and the DMSC's warm flags that ti_j784s4_warm_reset_request()
 * set are cleared, the reset to come is a power-on for them.
 * The GTC and the SERDES lose what a warm reset still pending would keep.
 */
void ti_j784s4_next_reset_cold(TIJ784S4State *s);
/*
 * WKUP_DMSC0's warm reset as TISCI SYS_RESET asks for it (@opaque the
 * TIJ784S4State): ti_j784s4_warm_reset_request() with WARM_OUT_RST. The
 * DMSC's SYS_RESET and, on the -kernel path, QEMU's PSCI SYSTEM_RESET
 * (TI's BL31 stand-in) both end here.
 */
void ti_j784s4_sys_reset(void *opaque);
/*
 * Around the machine's reset of its devices (MachineClass::reset): the
 * SoC ignores its reset inputs meanwhile, and after it keeps every CPU
 * off while the VTM's maximum temperature alert is still high (TRM
 * SPRUJ52E 5.2.3.2.4.2.4.1: the alert holds the SoC in warm reset).
 */
void ti_j784s4_reset_begin(TIJ784S4State *s);
void ti_j784s4_reset_end(TIJ784S4State *s);
/*
 * The low-power modes (hw/arm/ti-j784s4-lpm.c). @fn is the board's part of
 * an entry (@enter) into, or a resume from, @mode (the PMIC). The board's
 * machine wakeup hook calls ti_j784s4_lpm_wakeup() (@pmic: the PMIC woke
 * the SoC).
 */
void ti_j784s4_set_lpm_board(TIJ784S4State *s,
                             void (*fn)(void *opaque, uint8_t mode,
                                        bool enter),
                             void *opaque);
void ti_j784s4_lpm_wakeup(TIJ784S4State *s, bool pmic);
/*
 * The PMIC turned the SoC's rails off without the firmware (its NSLEEP
 * bits, an I2C trigger): the machine is suspended in TI_J784S4_LPM_PMIC_OFF
 * and the wake is the SoC's power-on (a machine reset, DDR kept).
 */
#define TI_J784S4_LPM_PMIC_OFF  0xff
void ti_j784s4_lpm_pmic_off(TIJ784S4State *s);
void ti_j784s4_lpm_realize(TIJ784S4State *s);
void ti_j784s4_lpm_pmic_wake_update(TIJ784S4State *s);
/* A WKUP_CTRL_MMR0 power-management register was written (ti-j784s4.c). */
bool ti_j784s4_wkup_pm_write(TIJ784S4State *s, hwaddr offset,
                             uint32_t value);
/* POK supervision (ti-j784s4-pok.c) */
void ti_j784s4_pok_realize(TIJ784S4State *s);
void ti_j784s4_pok_class_props(ObjectClass *oc);
void ti_j784s4_pok_instance_init(TIJ784S4State *s);
/* A WKUP_CTRL_MMR0 register was written, or the machine reset: resync. */
void ti_j784s4_pok_write(TIJ784S4State *s, hwaddr offset, uint32_t value);
void ti_j784s4_pok_reset(TIJ784S4State *s);
/* WKUP_ESM0's raw status was cleared (TIK3EsmClearNotify, opaque: s) */
void ti_j784s4_pok_esm_cleared(void *opaque);
extern const VMStateDescription vmstate_ti_j784s4_pok;
/*
 * Glitch detector @i's comparators on its supply now (ti-j784s4-pok.c;
 * @i in the order of ti-j784s4.c's j784s4_gldtc[]): bit 0 the low, bit 1
 * the high one. ti_j784s4_gldtc_changed() (ti-j784s4.c) latches what
 * every detector's comparators give now.
 */
uint32_t ti_j784s4_pgd_cmp(TIJ784S4State *s, int i);
void ti_j784s4_gldtc_changed(TIJ784S4State *s);

/*
 * The fused MAC address (MCU CTRL_MMR0 MAC_ID1 bytes 0-1, MAC_ID0 bytes
 * 2-5) into @mac, as the fuses give it (the -nic MAC, efuse=); all zero
 * when none is fused.
 */
void ti_j784s4_efuse_mac(TIJ784S4State *s, uint8_t mac[6]);
extern const VMStateDescription vmstate_ti_j784s4_pgd;

/* The board tells the DDRSS model of an SDRAM bank it mapped at @base */
void ti_j784s4_ddr_add_bank(TIJ784S4State *s, MemoryRegion *sysmem,
                            hwaddr base, MemoryRegion *ram, uint64_t size);
void ti_j784s4_set_main_reset_notify(TIJ784S4State *s,
                                     void (*notify)(void *opaque),
                                     void *opaque);

/*
 * Input @input of router @router (TI_J784S4_INTR_*), for SoC code that
 * connects an interrupt source; valid once the routers are realized.
 */
qemu_irq ti_j784s4_intr_input(TIJ784S4State *s, int router, unsigned input);

/*
 * ti-j784s4-pads.c: the GPIO pins' pads (per-pin interrupts selected by
 * PADCONFIG VGPIO_SEL, the PADCONFIG wake-up latch) and the GPIOMUX
 * routers' outputs to the R5 VIMs and the ESMs. Realize after the GPIOs,
 * the CTRL_MMRs, the routers, the R5 VIMs and the ESMs;
 * ti_j784s4_pad_written() from the MAIN and WKUP CTRL_MMR0 write
 * notifiers.
 */
bool ti_j784s4_realize_pads(TIJ784S4State *s, Error **errp);
void ti_j784s4_pad_written(TIJ784S4State *s, bool wkup, hwaddr offset,
                           uint32_t value);
/* PMCTRL_IO_0 (@wkup) or _1 written: GLOBAL_WUEN may let pads latch */
void ti_j784s4_pad_wuen_written(TIJ784S4State *s, bool wkup);
/*
 * WKUP_CTRL_MMR0 DEEPSLEEP_CTRL written (@reset false), or the machine's
 * reset done (@reset true: every pad's deep-sleep state taken afresh)
 */
void ti_j784s4_pad_ds_sync(TIJ784S4State *s, bool reset);
/* any WKUP_EVT among the pads of IO chain 0 (MCU/WKUP) or 1 (MAIN) */
bool ti_j784s4_pad_chain_evt(TIJ784S4State *s, int chain);
/*
 * The debounce period (ns, 0 bypassed) PADCONFIG @pad of the WKUP (@wkup)
 * or MAIN CTRL_MMR0 selects: DEBOUNCE_SEL and DBOUNCE_CFGk, TRM 5.1.2.15
 */
int64_t ti_j784s4_pad_debounce_period_ns(TIJ784S4State *s, bool wkup,
                                         int pad);
/* ti-j784s4-psc-gate.c: at the end of realize, and on a machine reset */
void ti_j784s4_psc_gate_init(TIJ784S4State *s);
void ti_j784s4_psc_gate_reset(TIJ784S4State *s);
/* ti-j784s4-ccdebug.c: the compute cluster debug wrapper's CTSETs */
void ti_j784s4_ccdebug_init(TIJ784S4State *s);
bool ti_j784s4_realize_ccdebug(TIJ784S4State *s, Error **errp);

#endif
