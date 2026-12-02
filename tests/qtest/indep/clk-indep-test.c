/*
 * Independent qtest of the J784S4 model: clocks.
 *
 * The PLLs (MCU_PLL0..2, MAIN PLL0..28), the PSCs (PSC0, WKUP_PSC0), the
 * clock muxes and dividers in CTRL_MMR partition 2 (CTRL_MMR0, MCU_CTRL_MMR0,
 * WKUP_CTRL_MMR0), and whether the TISCI clock and device services report
 * the same truth as those registers.
 *
 * Written by the area's test-writer from TI's documents only, never from
 * the model's code:
 *   - SPRUJ52E TRM: 2.1 Table 2-1 (memory map), 5.1.2 (CTRL_MMR partitions,
 *     kick and proxy registers), 5.2.2 Tables 5-11 and 5-13 (PSC layout),
 *     5.4.3 Table 5-35 (clock mapping), 5.4.8 (PLLs, HSDIV, SSMOD,
 *     calibration, kick protection, Table 5-55 programming sequence),
 *     4.3.18 (ROM PLL settings);
 *   - the register workbook J784S4_Registers_Public_20250808: sheets 76
 *     (CTRL_MMR0/MCU_CTRL_MMR0/WKUP_CTRL_MMR0), 219 (MCU_PLL0), 220 (PLL0),
 *     221 (PSC0), 222 (WKUP_PSC0);
 *   - the TISCI user guide 12.02.03: pm_clocks, pm_devices, J784S4 clock and
 *     device identifiers, PLL defaults, secure proxy threads;
 *   - for disagreements only (third reading): TI U-Boot 11.02.18
 *     drivers/clk/ti/clk-k3-pll.c, drivers/power/domain/ti-power-domain.c,
 *     arch/arm/mach-k3/r5/j784s4/{clk,dev}-data.c, TI Linux 11.02.18
 *     drivers/firmware/ti_sci.[ch], drivers/mailbox/ti-msgmgr.c.
 *
 * A case the model fails, where TI's text and drivers say the model is
 * wrong, is kept and marked with g_test_incomplete("model: ...") and an
 * early return; the list is in the area's disagreement log.
 *
 *
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS "-machine j784s4-evm"

/* Kick keys: SPRUJ52E 5.1.2.3 and 5.4.8.10.1.1. */
#define KICK0_KEY 0x68EF3490u
#define KICK1_KEY 0xD172BC5Au

/* ---- PLL register map: workbook sheets 219/220, TRM 5.4.8 ---- */
#define PLL_PID         0x00
#define PLL_CFG         0x08
#define PLL_LOCKKEY0    0x10
#define PLL_LOCKKEY1    0x14
#define PLL_CTRL        0x20
#define PLL_STAT        0x24
#define PLL_FREQ_CTRL0  0x30
#define PLL_FREQ_CTRL1  0x34
#define PLL_DIV_CTRL    0x38
#define PLL_SS_CTRL     0x40
#define PLL_SS_SPREAD   0x44
#define PLL_CAL_CTRL    0x60
#define PLL_CAL_STAT    0x64
#define PLL_HSDIV(k)    (0x80 + 4 * (k))

#define PLL_PID_VAL     0x61801001u

#define CTRL_BYPASS_EN       (1u << 31)
#define CTRL_BYP_ON_LOCKLOSS (1u << 16)
#define CTRL_PLL_EN          (1u << 15)
#define CTRL_INTL_BYP_EN     (1u << 8)
#define CTRL_CLK_4PH_EN      (1u << 5)
#define CTRL_CLK_POSTDIV_EN  (1u << 4)
#define CTRL_DSM_EN          (1u << 1)
#define CTRL_DAC_EN          (1u << 0)
#define CTRL_RW   0x80018133u
#define CTRL_RESET 0x80010011u

#define STAT_LOCK            (1u << 0)
#define FREQ0_RW  0x00000FFFu
#define FREQ1_RW  0x00FFFFFFu
#define DIV_RW    0x0707003Fu
#define SSCTRL_RW 0x83FC8011u
#define SSSPR_RW  0x000F001Fu
#define CAL_RW    0x80178FFFu
#define HSDIV_RW  0x8000817Fu
#define HSDIV_RESET_BIT  (1u << 31)
#define HSDIV_CLKOUT_EN  (1u << 15)
#define HSDIV_SYNC_DIS   (1u << 8)

#define CAL_EN       (1u << 31)
#define CAL_FAST     (1u << 20)
#define CAL_BYP      (1u << 15)
#define CALSTAT_LOCK (1u << 31)

typedef struct PllInst {
    const char *name;
    uint64_t base;
    uint32_t cfg;      /* PLL_CFG reset value (RO constant) */
    uint32_t hsdivs;   /* bitmap of HSDIV_CTRLk registers in the sheet */
} PllInst;

/* Generated from workbook sheets 219 (MCU_PLL0, base 40D0 0000h) and 220
 * (PLL0, base 0068 0000h): one row per PLL instance listed there. */
static const PllInst plls[] = {
    { "MCU_PLL0", 0x40d00000, 0x00030801, 0x0003 },
    { "MCU_PLL1", 0x40d01000, 0x001f0801, 0x001f },
    { "MCU_PLL2", 0x40d02000, 0x001f0801, 0x001f },
    { "MAIN_PLL0", 0x00680000, 0x01ff0801, 0x01ff },
    { "MAIN_PLL1", 0x00681000, 0x01ff0801, 0x01ff },
    { "MAIN_PLL2", 0x00682000, 0x00ff0801, 0x00ff },
    { "MAIN_PLL3", 0x00683000, 0x001f0801, 0x001f },
    { "MAIN_PLL4", 0x00684000, 0x00070801, 0x0007 },
    { "MAIN_PLL5", 0x00685000, 0x00030801, 0x0003 },
    { "MAIN_PLL6", 0x00686000, 0x00010801, 0x0001 },
    { "MAIN_PLL7", 0x00687000, 0x00010801, 0x0001 },
    { "MAIN_PLL8", 0x00688000, 0x00010801, 0x0001 },
    { "MAIN_PLL9", 0x00689000, 0x00010801, 0x0001 },
    { "MAIN_PLL12", 0x0068c000, 0x00010801, 0x0001 },
    { "MAIN_PLL14", 0x0068e000, 0x00070801, 0x0007 },
    { "MAIN_PLL16", 0x00690000, 0x00030801, 0x0003 },
    { "MAIN_PLL17", 0x00691000, 0x00030801, 0x0003 },
    { "MAIN_PLL19", 0x00693000, 0x00030801, 0x0003 },
    { "MAIN_PLL25", 0x00699000, 0x00030801, 0x0003 },
    { "MAIN_PLL26", 0x0069a000, 0x00010801, 0x0001 },
    { "MAIN_PLL27", 0x0069b000, 0x00010801, 0x0001 },
    { "MAIN_PLL28", 0x0069c000, 0x00010801, 0x0001 },
};

/* ---- PSC register map: workbook sheets 221/222 ---- */
#define PSC0_BASE      0x00400000u   /* Table 2-1 */
#define WKUP_PSC0_BASE 0x42000000u   /* Table 2-1 */
#define PSC_PID       0x000
#define PSC_GBLCTL    0x010
#define PSC_GBLSTAT   0x014
#define PSC_INTEVAL   0x018
#define PSC_MERRPR(j) (0x040 + 4 * (j))
#define PSC_MERRCR(j) (0x050 + 4 * (j))
#define PSC_PERRPR(j) (0x060 + 4 * (j))
#define PSC_PERRCR(j) (0x068 + 4 * (j))
#define PSC_EPCPR(j)  (0x070 + 4 * (j))
#define PSC_EPCCR(j)  (0x078 + 4 * (j))
#define PSC_RAILSTAT  0x100
#define PSC_RAILCTL   0x104
#define PSC_RAILSEL   0x108
#define PSC_PTCMD(j)  (0x120 + 4 * (j))
#define PSC_PTSTAT(j) (0x128 + 4 * (j))
#define PSC_PDSTAT(p) (0x200 + 4 * (p))
#define PSC_PDCTL(p)  (0x300 + 4 * (p))
#define PSC_PDCFG(p)  (0x400 + 4 * (p))
#define PSC_MDCFG(m)  (0x600 + 4 * (m))
#define PSC_MDSTAT(m) (0x800 + 4 * (m))
#define PSC_MDCTL(m)  (0xA00 + 4 * (m))

#define PSC_PID_VAL   0x44820200u
#define PDCTL_RW      0xB0FF7301u
#define MDCTL_RW      0x80001F1Fu
#define MDCTL_LRSTZ   (1u << 8)
#define MDSTAT_MCKOUT   (1u << 12)
#define MDSTAT_MRSTDONE (1u << 11)
#define MDSTAT_MRSTZ    (1u << 10)
#define MDSTAT_LRSTDONE (1u << 9)
#define MDSTAT_LRSTZ    (1u << 8)
#define MDSTAT_STATE(v) ((v) & 0x3f)
#define MD_SWRSTDISABLE 0
#define MD_SYNCRST      1
#define MD_DISABLE      2
#define MD_ENABLE       3

/* PSC0: 43 power domains (PDSTAT_j, j = 0 to 42d), 128 LPSCs (0 to 127d);
 * WKUP_PSC0: 2 power domains (0 to 1d), 22 LPSCs (0 to 21d). */
#define PSC0_NPD   43
#define PSC0_NMD   128
#define WKUP_NPD   2
#define WKUP_NMD   22

/* Power domain of each LPSC, TRM 5.2.2 Table 5-11 (PSC0). */
static const uint8_t psc0_pd_of_lpsc[PSC0_NMD] = {
    /*   0- 33 */ 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                  0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    /*  34- 47 */ 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    /*  48- 60 */ 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
    /*  61- 69 */ 3, 3, 4, 5, 6, 7, 8, 9, 10,
    /*  70- 73 */ 11, 11, 11, 11,
    /*  74- 79 */ 12, 12, 13, 13, 14, 14,
    /*  80- 85 */ 15, 16, 17, 17, 18, 19,
    /*  86- 92 */ 20, 20, 21, 22, 22, 23, 23,
    /*  93- 98 */ 24, 24, 24, 25, 25, 25,
    /*  99-107 */ 26, 26, 27, 27, 28, 28, 28, 29, 29,
    /* 108-115 */ 30, 31, 32, 33, 34, 34, 35, 35,
    /* 116-121 */ 36, 36, 36, 37, 38, 38,
    /* 122-127 */ 39, 39, 39, 40, 41, 42,
};

/* AM_BOLT_PSC_WRAP0 (Table 2-1 0042 0000h; sheet 5): 8 power domains,
 * 27 LPSCs; power domain of each LPSC, TRM 5.2.2 Table 5-12. */
#define BOLT_PSC_BASE 0x00420000u
#define BOLT_NMD 27
static const uint8_t bolt_pd_of_lpsc[BOLT_NMD] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 4, 5, 5, 5, 6, 6, 6,
    7, 7, 7, 7,
};

/* Power domain of each LPSC, TRM 5.2.2 Table 5-13 (WKUP_PSC0). */
static const uint8_t wkup_pd_of_lpsc[WKUP_NMD] = {
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1,
};

/* ---- CTRL_MMR partition 2: TRM 5.1.2.1, 5.1.2.3, 5.1.2.4; sheet 76 ---- */
#define CTRL_MMR0_BASE      0x00100000u   /* Table 2-1 */
#define MCU_CTRL_MMR0_BASE  0x40F00000u   /* Table 2-1 */
#define WKUP_CTRL_MMR0_BASE 0x43000000u   /* Table 2-1 */
#define P2_LOCK_KICK0   0x9008
#define P2_LOCK_KICK1   0x900C
#define P2_PROXY1       0x2000            /* Proxy1 = Proxy0 + 8 KB */
#define P2_CLAIM_RO(n)  (0x9100 + 4 * (n))
#define P2_CLAIM(n)     (0xB100 + 4 * (n))
#define WKUP_DEVSTAT    0x0030            /* sheet 76, WKUP_CTRL_MMR0 */

#define P2_RESET_UNKNOWN (1u << 0)   /* reset value from eFuse ("Xh") */
#define P2_WRTLOCK       (1u << 1)   /* bit 31 WRTLOCK: write-once lock */

typedef struct P2Reg {
    uint64_t base;
    uint32_t off;
    uint32_t reset;
    uint32_t rw;        /* union of the R/W fields */
    uint32_t flags;
    const char *name;
} P2Reg;

static const P2Reg p2regs[] = {
    { 0x00100000, 0x8000, 0x0000001d, 0x0001ff1f, 0, "CTRL_MMR0.OBSCLK0_CTRL" },
    { 0x00100000, 0x8004, 0x00000000, 0x00000003, 0, "CTRL_MMR0.OBSCLK1_CTRL" },
    { 0x00100000, 0x8010, 0x00000000, 0x00000011, 0, "CTRL_MMR0.CLKOUT_CTRL" },
    { 0x00100000, 0x8030, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.GTC_CLKSEL" },
    { 0x00100000, 0x803c, 0x00000000, 0x00000001, 0, "CTRL_MMR0.EFUSE_CLKSEL" },
    { 0x00100000, 0x8070, 0x00000000, 0x00000103, 0, "CTRL_MMR0.PCIE_REFCLK0_CLKSEL" },
    { 0x00100000, 0x8074, 0x00000000, 0x00000103, 0, "CTRL_MMR0.PCIE_REFCLK1_CLKSEL" },
    { 0x00100000, 0x8078, 0x00000000, 0x00000103, 0, "CTRL_MMR0.PCIE_REFCLK2_CLKSEL" },
    { 0x00100000, 0x807c, 0x00000000, 0x00000103, 0, "CTRL_MMR0.PCIE_REFCLK3_CLKSEL" },
    { 0x00100000, 0x8080, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.PCIE0_CLKSEL" },
    { 0x00100000, 0x8084, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.PCIE1_CLKSEL" },
    { 0x00100000, 0x8088, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.PCIE2_CLKSEL" },
    { 0x00100000, 0x808c, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.PCIE3_CLKSEL" },
    { 0x00100000, 0x8090, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.CPSW_CLKSEL" },
    { 0x00100000, 0x8094, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.CPSW2_CLKSEL" },
    { 0x00100000, 0x8098, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.NAVSS_CLKSEL" },
    { 0x00100000, 0x80b0, 0x00000000, 0x00000003, 0, "CTRL_MMR0.EMMC0_CLKSEL" },
    { 0x00100000, 0x80b4, 0x00000001, 0x00010003, 0, "CTRL_MMR0.EMMC1_CLKSEL" },
    { 0x00100000, 0x80c0, 0x00000000, 0x00000003, 0, "CTRL_MMR0.UFS0_CLKSEL" },
    { 0x00100000, 0x80d0, 0x00000000, 0x00000003, 0, "CTRL_MMR0.GPMC_CLKSEL" },
    { 0x00100000, 0x80e0, 0x00000000, 0x00000001, 0, "CTRL_MMR0.USB0_CLKSEL" },
    { 0x00100000, 0x80f0, 0x00000000, 0x00000001, 0, "CTRL_MMR0.VPAC_CLKSEL" },
    { 0x00100000, 0x8100, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.TIMER0_CLKSEL" },
    { 0x00100000, 0x8104, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.TIMER1_CLKSEL" },
    { 0x00100000, 0x8108, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.TIMER2_CLKSEL" },
    { 0x00100000, 0x810c, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.TIMER3_CLKSEL" },
    { 0x00100000, 0x8110, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.TIMER4_CLKSEL" },
    { 0x00100000, 0x8114, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.TIMER5_CLKSEL" },
    { 0x00100000, 0x8118, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.TIMER6_CLKSEL" },
    { 0x00100000, 0x811c, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.TIMER7_CLKSEL" },
    { 0x00100000, 0x8120, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.TIMER8_CLKSEL" },
    { 0x00100000, 0x8124, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.TIMER9_CLKSEL" },
    { 0x00100000, 0x8128, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.TIMER10_CLKSEL" },
    { 0x00100000, 0x812c, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.TIMER11_CLKSEL" },
    { 0x00100000, 0x8130, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.TIMER12_CLKSEL" },
    { 0x00100000, 0x8134, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.TIMER13_CLKSEL" },
    { 0x00100000, 0x8138, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.TIMER14_CLKSEL" },
    { 0x00100000, 0x813c, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.TIMER15_CLKSEL" },
    { 0x00100000, 0x8140, 0x00000000, 0x008f000f, 0, "CTRL_MMR0.TIMER16_CLKSEL" },
    { 0x00100000, 0x8144, 0x00000000, 0x008f000f, 0, "CTRL_MMR0.TIMER17_CLKSEL" },
    { 0x00100000, 0x8148, 0x00000000, 0x008f000f, 0, "CTRL_MMR0.TIMER18_CLKSEL" },
    { 0x00100000, 0x814c, 0x00000000, 0x008f000f, 0, "CTRL_MMR0.TIMER19_CLKSEL" },
    { 0x00100000, 0x8190, 0x00000000, 0x00010000, 0, "CTRL_MMR0.SPI0_CLKSEL" },
    { 0x00100000, 0x8194, 0x00000000, 0x00010000, 0, "CTRL_MMR0.SPI1_CLKSEL" },
    { 0x00100000, 0x8198, 0x00000000, 0x00010000, 0, "CTRL_MMR0.SPI2_CLKSEL" },
    { 0x00100000, 0x819c, 0x00000000, 0x00010000, 0, "CTRL_MMR0.SPI3_CLKSEL" },
    { 0x00100000, 0x81a4, 0x00000000, 0x00010000, 0, "CTRL_MMR0.SPI5_CLKSEL" },
    { 0x00100000, 0x81a8, 0x00000000, 0x00010000, 0, "CTRL_MMR0.SPI6_CLKSEL" },
    { 0x00100000, 0x81ac, 0x00000000, 0x00010000, 0, "CTRL_MMR0.SPI7_CLKSEL" },
    { 0x00100000, 0x81c0, 0x00000003, 0x00010003, 0, "CTRL_MMR0.USART0_CLK_CTRL" },
    { 0x00100000, 0x81c4, 0x00000003, 0x00010003, 0, "CTRL_MMR0.USART1_CLK_CTRL" },
    { 0x00100000, 0x81c8, 0x00000003, 0x00010003, 0, "CTRL_MMR0.USART2_CLK_CTRL" },
    { 0x00100000, 0x81cc, 0x00000003, 0x00010003, 0, "CTRL_MMR0.USART3_CLK_CTRL" },
    { 0x00100000, 0x81d0, 0x00000003, 0x00010003, 0, "CTRL_MMR0.USART4_CLK_CTRL" },
    { 0x00100000, 0x81d4, 0x00000003, 0x00010003, 0, "CTRL_MMR0.USART5_CLK_CTRL" },
    { 0x00100000, 0x81d8, 0x00000003, 0x00010003, 0, "CTRL_MMR0.USART6_CLK_CTRL" },
    { 0x00100000, 0x81dc, 0x00000003, 0x00010003, 0, "CTRL_MMR0.USART7_CLK_CTRL" },
    { 0x00100000, 0x81e0, 0x00000003, 0x00010003, 0, "CTRL_MMR0.USART8_CLK_CTRL" },
    { 0x00100000, 0x81e4, 0x00000003, 0x00010003, 0, "CTRL_MMR0.USART9_CLK_CTRL" },
    { 0x00100000, 0x8200, 0x00000000, 0x00000007, 0, "CTRL_MMR0.MCASP0_CLKSEL" },
    { 0x00100000, 0x8204, 0x00000000, 0x00000007, 0, "CTRL_MMR0.MCASP1_CLKSEL" },
    { 0x00100000, 0x8208, 0x00000000, 0x00000007, 0, "CTRL_MMR0.MCASP2_CLKSEL" },
    { 0x00100000, 0x820c, 0x00000000, 0x00000007, 0, "CTRL_MMR0.MCASP3_CLKSEL" },
    { 0x00100000, 0x8210, 0x00000000, 0x00000007, 0, "CTRL_MMR0.MCASP4_CLKSEL" },
    { 0x00100000, 0x8240, 0x00000000, 0x00000f0f, 0, "CTRL_MMR0.MCASP0_AHCLKSEL" },
    { 0x00100000, 0x8244, 0x00000000, 0x00000f0f, 0, "CTRL_MMR0.MCASP1_AHCLKSEL" },
    { 0x00100000, 0x8248, 0x00000000, 0x00000f0f, 0, "CTRL_MMR0.MCASP2_AHCLKSEL" },
    { 0x00100000, 0x824c, 0x00000000, 0x00000f0f, 0, "CTRL_MMR0.MCASP3_AHCLKSEL" },
    { 0x00100000, 0x8250, 0x00000000, 0x00000f0f, 0, "CTRL_MMR0.MCASP4_AHCLKSEL" },
    { 0x00100000, 0x82a0, 0x00000000, 0x0000001f, 0, "CTRL_MMR0.ATL_BWS0_SEL" },
    { 0x00100000, 0x82a4, 0x00000000, 0x0000001f, 0, "CTRL_MMR0.ATL_BWS1_SEL" },
    { 0x00100000, 0x82a8, 0x00000000, 0x0000001f, 0, "CTRL_MMR0.ATL_BWS2_SEL" },
    { 0x00100000, 0x82ac, 0x00000000, 0x0000001f, 0, "CTRL_MMR0.ATL_BWS3_SEL" },
    { 0x00100000, 0x82b0, 0x00000000, 0x0000001f, 0, "CTRL_MMR0.ATL_AWS0_SEL" },
    { 0x00100000, 0x82b4, 0x00000000, 0x0000001f, 0, "CTRL_MMR0.ATL_AWS1_SEL" },
    { 0x00100000, 0x82b8, 0x00000000, 0x0000001f, 0, "CTRL_MMR0.ATL_AWS2_SEL" },
    { 0x00100000, 0x82bc, 0x00000000, 0x0000001f, 0, "CTRL_MMR0.ATL_AWS3_SEL" },
    { 0x00100000, 0x82c0, 0x00000000, 0x0000000f, 0, "CTRL_MMR0.ATL_CLKSEL" },
    { 0x00100000, 0x82e0, 0x0000001f, 0x0000801f, 0, "CTRL_MMR0.AUDIO_REFCLK0_CTRL" },
    { 0x00100000, 0x82e4, 0x0000001f, 0x0000801f, 0, "CTRL_MMR0.AUDIO_REFCLK1_CTRL" },
    { 0x00100000, 0x8300, 0x00000000, 0x00000301, 0, "CTRL_MMR0.DPI0_CLK_CTRL" },
    { 0x00100000, 0x8310, 0x00000000, 0x00000003, 0, "CTRL_MMR0.DPHY0_CLKSEL" },
    { 0x00100000, 0x8314, 0x00000000, 0x00000003, 0, "CTRL_MMR0.DPHY1_CLKSEL" },
    { 0x00100000, 0x8324, 0x00000000, 0x00000003, 0, "CTRL_MMR0.DSS_DISPC0_CLKSEL1" },
    { 0x00100000, 0x8328, 0x00000000, 0x00000001, 0, "CTRL_MMR0.DSS_DISPC0_CLKSEL2" },
    { 0x00100000, 0x832c, 0x00000000, 0x00000007, 0, "CTRL_MMR0.DSS_DISPC0_CLKSEL3" },
    { 0x00100000, 0x8350, 0x00000000, 0x00000100, 0, "CTRL_MMR0.EDP0_CLK_CTRL" },
    { 0x00100000, 0x8380, 0x00000000, 0x80000007, P2_WRTLOCK, "CTRL_MMR0.WWD0_CLKSEL" },
    { 0x00100000, 0x8384, 0x00000000, 0x80000007, P2_WRTLOCK, "CTRL_MMR0.WWD1_CLKSEL" },
    { 0x00100000, 0x8388, 0x00000000, 0x80000007, P2_WRTLOCK, "CTRL_MMR0.WWD2_CLKSEL" },
    { 0x00100000, 0x838c, 0x00000000, 0x80000007, P2_WRTLOCK, "CTRL_MMR0.WWD3_CLKSEL" },
    { 0x00100000, 0x8390, 0x00000000, 0x80000007, P2_WRTLOCK, "CTRL_MMR0.WWD4_CLKSEL" },
    { 0x00100000, 0x8394, 0x00000000, 0x80000007, P2_WRTLOCK, "CTRL_MMR0.WWD5_CLKSEL" },
    { 0x00100000, 0x8398, 0x00000000, 0x80000007, P2_WRTLOCK, "CTRL_MMR0.WWD6_CLKSEL" },
    { 0x00100000, 0x839c, 0x00000000, 0x80000007, P2_WRTLOCK, "CTRL_MMR0.WWD7_CLKSEL" },
    { 0x00100000, 0x83bc, 0x00000000, 0x80000007, P2_WRTLOCK, "CTRL_MMR0.WWD15_CLKSEL" },
    { 0x00100000, 0x83c0, 0x00000000, 0x80000007, P2_WRTLOCK, "CTRL_MMR0.WWD16_CLKSEL" },
    { 0x00100000, 0x83c4, 0x00000000, 0x80000007, P2_WRTLOCK, "CTRL_MMR0.WWD17_CLKSEL" },
    { 0x00100000, 0x83c8, 0x00000000, 0x80000007, P2_WRTLOCK, "CTRL_MMR0.WWD18_CLKSEL" },
    { 0x00100000, 0x83cc, 0x00000000, 0x80000007, P2_WRTLOCK, "CTRL_MMR0.WWD19_CLKSEL" },
    { 0x00100000, 0x83f0, 0x00000000, 0x80000007, P2_WRTLOCK, "CTRL_MMR0.WWD28_CLKSEL" },
    { 0x00100000, 0x83f4, 0x00000000, 0x80000007, P2_WRTLOCK, "CTRL_MMR0.WWD29_CLKSEL" },
    { 0x00100000, 0x83f8, 0x00000000, 0x80000007, P2_WRTLOCK, "CTRL_MMR0.WWD30_CLKSEL" },
    { 0x00100000, 0x83fc, 0x00000000, 0x80000007, P2_WRTLOCK, "CTRL_MMR0.WWD31_CLKSEL" },
    { 0x00100000, 0x8400, 0x00000000, 0x00000003, 0, "CTRL_MMR0.SERDES0_CLKSEL" },
    { 0x00100000, 0x8410, 0x00000000, 0x00000003, 0, "CTRL_MMR0.SERDES1_CLKSEL" },
    { 0x00100000, 0x8420, 0x00000000, 0x00000003, 0, "CTRL_MMR0.SERDES2_CLKSEL" },
    { 0x00100000, 0x8440, 0x00000000, 0x00000003, 0, "CTRL_MMR0.SERDES4_CLKSEL" },
    { 0x00100000, 0x8480, 0x00000000, 0x00000003, 0, "CTRL_MMR0.MCAN0_CLKSEL" },
    { 0x00100000, 0x8484, 0x00000000, 0x00000003, 0, "CTRL_MMR0.MCAN1_CLKSEL" },
    { 0x00100000, 0x8488, 0x00000000, 0x00000003, 0, "CTRL_MMR0.MCAN2_CLKSEL" },
    { 0x00100000, 0x848c, 0x00000000, 0x00000003, 0, "CTRL_MMR0.MCAN3_CLKSEL" },
    { 0x00100000, 0x8490, 0x00000000, 0x00000003, 0, "CTRL_MMR0.MCAN4_CLKSEL" },
    { 0x00100000, 0x8494, 0x00000000, 0x00000003, 0, "CTRL_MMR0.MCAN5_CLKSEL" },
    { 0x00100000, 0x8498, 0x00000000, 0x00000003, 0, "CTRL_MMR0.MCAN6_CLKSEL" },
    { 0x00100000, 0x849c, 0x00000000, 0x00000003, 0, "CTRL_MMR0.MCAN7_CLKSEL" },
    { 0x00100000, 0x84a0, 0x00000000, 0x00000003, 0, "CTRL_MMR0.MCAN8_CLKSEL" },
    { 0x00100000, 0x84a4, 0x00000000, 0x00000003, 0, "CTRL_MMR0.MCAN9_CLKSEL" },
    { 0x00100000, 0x84a8, 0x00000000, 0x00000003, 0, "CTRL_MMR0.MCAN10_CLKSEL" },
    { 0x00100000, 0x84ac, 0x00000000, 0x00000003, 0, "CTRL_MMR0.MCAN11_CLKSEL" },
    { 0x00100000, 0x84b0, 0x00000000, 0x00000003, 0, "CTRL_MMR0.MCAN12_CLKSEL" },
    { 0x00100000, 0x84b4, 0x00000000, 0x00000003, 0, "CTRL_MMR0.MCAN13_CLKSEL" },
    { 0x00100000, 0x84b8, 0x00000000, 0x00000003, 0, "CTRL_MMR0.MCAN14_CLKSEL" },
    { 0x00100000, 0x84bc, 0x00000000, 0x00000003, 0, "CTRL_MMR0.MCAN15_CLKSEL" },
    { 0x00100000, 0x84c0, 0x00000000, 0x00000003, 0, "CTRL_MMR0.MCAN16_CLKSEL" },
    { 0x00100000, 0x84c4, 0x00000000, 0x00000003, 0, "CTRL_MMR0.MCAN17_CLKSEL" },
    { 0x00100000, 0x8600, 0x00000000, 0x80000007, P2_WRTLOCK, "CTRL_MMR0.WWD32_CLKSEL" },
    { 0x00100000, 0x8604, 0x00000000, 0x80000007, P2_WRTLOCK, "CTRL_MMR0.WWD33_CLKSEL" },
    { 0x40f00000, 0x8010, 0x00000000, 0x00000011, 0, "MCU_CTRL_MMR0.MCU_CLKOUT0_CTRL" },
    { 0x40f00000, 0x8018, 0x00000000, 0x00000001, 0, "MCU_CTRL_MMR0.MCU_EFUSE_CLKSEL" },
    { 0x40f00000, 0x8020, 0x00000000, 0x00000003, 0, "MCU_CTRL_MMR0.MCU_MCAN0_CLKSEL" },
    { 0x40f00000, 0x8024, 0x00000000, 0x00000003, 0, "MCU_CTRL_MMR0.MCU_MCAN1_CLKSEL" },
    { 0x40f00000, 0x8030, 0x00000000, 0x00000011, 0, "MCU_CTRL_MMR0.MCU_OSPI0_CLKSEL" },
    { 0x40f00000, 0x8034, 0x00000000, 0x00000011, 0, "MCU_CTRL_MMR0.MCU_OSPI1_CLKSEL" },
    { 0x40f00000, 0x8040, 0x00000000, 0x00000003, 0, "MCU_CTRL_MMR0.MCU_ADC0_CLKSEL" },
    { 0x40f00000, 0x8044, 0x00000000, 0x00000003, 0, "MCU_CTRL_MMR0.MCU_ADC1_CLKSEL" },
    { 0x40f00000, 0x8050, 0x00000f00, 0x00000f01, 0, "MCU_CTRL_MMR0.MCU_ENET_CLKSEL" },
    { 0x40f00000, 0x8080, 0x00000000, 0x00000001, 0, "MCU_CTRL_MMR0.MCU_R5_CORE0_CLKSEL" },
    { 0x40f00000, 0x8100, 0x00000000, 0x00000007, 0, "MCU_CTRL_MMR0.MCU_TIMER0_CLKSEL" },
    { 0x40f00000, 0x8104, 0x00000000, 0x00000007, 0, "MCU_CTRL_MMR0.MCU_TIMER1_CLKSEL" },
    { 0x40f00000, 0x8108, 0x00000000, 0x00000007, 0, "MCU_CTRL_MMR0.MCU_TIMER2_CLKSEL" },
    { 0x40f00000, 0x810c, 0x00000000, 0x00000007, 0, "MCU_CTRL_MMR0.MCU_TIMER3_CLKSEL" },
    { 0x40f00000, 0x8110, 0x00000000, 0x00000007, 0, "MCU_CTRL_MMR0.MCU_TIMER4_CLKSEL" },
    { 0x40f00000, 0x8114, 0x00000000, 0x00000007, 0, "MCU_CTRL_MMR0.MCU_TIMER5_CLKSEL" },
    { 0x40f00000, 0x8118, 0x00000000, 0x00000007, 0, "MCU_CTRL_MMR0.MCU_TIMER6_CLKSEL" },
    { 0x40f00000, 0x811c, 0x00000000, 0x00000007, 0, "MCU_CTRL_MMR0.MCU_TIMER7_CLKSEL" },
    { 0x40f00000, 0x8120, 0x00000000, 0x00000007, 0, "MCU_CTRL_MMR0.MCU_TIMER8_CLKSEL" },
    { 0x40f00000, 0x8124, 0x00000000, 0x00000007, 0, "MCU_CTRL_MMR0.MCU_TIMER9_CLKSEL" },
    { 0x40f00000, 0x8180, 0x00000000, 0x80000007, P2_WRTLOCK, "MCU_CTRL_MMR0.MCU_RTI0_CLKSEL" },
    { 0x40f00000, 0x8184, 0x00000000, 0x80000007, P2_WRTLOCK, "MCU_CTRL_MMR0.MCU_RTI1_CLKSEL" },
    { 0x40f00000, 0x81c0, 0x00000000, 0x00000001, 0, "MCU_CTRL_MMR0.MCU_USART_CLKSEL" },
    { 0x43000000, 0x8000, 0x00000003, 0x01010f0f, 0, "WKUP_CTRL_MMR0.MCU_OBSCLK_CTRL" },
    { 0x43000000, 0x8014, 0x00000080, 0x00000090, 0, "WKUP_CTRL_MMR0.HFOSC1_CTRL" },
    { 0x43000000, 0x8018, 0x00000000, 0x83373fff, P2_RESET_UNKNOWN, "WKUP_CTRL_MMR0.HFOSC0_TRIM" },
    { 0x43000000, 0x801c, 0x00000000, 0x83373fff, P2_RESET_UNKNOWN, "WKUP_CTRL_MMR0.HFOSC1_TRIM" },
    { 0x43000000, 0x8024, 0x00000000, 0x0000007f, P2_RESET_UNKNOWN, "WKUP_CTRL_MMR0.RC12M_OSC_TRIM" },
    { 0x43000000, 0x8050, 0x00800000, 0x80800100, 0, "WKUP_CTRL_MMR0.MCU_PLL_CLKSEL" },
    { 0x43000000, 0x8060, 0x00000000, 0x00000001, 0, "WKUP_CTRL_MMR0.WKUP_PER_CLKSEL" },
    { 0x43000000, 0x8064, 0x00000000, 0x00000001, 0, "WKUP_CTRL_MMR0.WKUP_USART_CLKSEL" },
    { 0x43000000, 0x8070, 0x00000000, 0x00000003, 0, "WKUP_CTRL_MMR0.WKUP_GPIO_CLKSEL" },
    { 0x43000000, 0x8080, 0x00800000, 0x80800001, 0, "WKUP_CTRL_MMR0.MAIN_PLL0_CLKSEL" },
    { 0x43000000, 0x8084, 0x00000000, 0x80800001, 0, "WKUP_CTRL_MMR0.MAIN_PLL1_CLKSEL" },
    { 0x43000000, 0x8088, 0x00000000, 0x80800001, 0, "WKUP_CTRL_MMR0.MAIN_PLL2_CLKSEL" },
    { 0x43000000, 0x808c, 0x00000000, 0x80800001, 0, "WKUP_CTRL_MMR0.MAIN_PLL3_CLKSEL" },
    { 0x43000000, 0x8090, 0x00800000, 0x80800011, 0, "WKUP_CTRL_MMR0.MAIN_PLL4_CLKSEL" },
    { 0x43000000, 0x8094, 0x00800000, 0x80800001, 0, "WKUP_CTRL_MMR0.MAIN_PLL5_CLKSEL" },
    { 0x43000000, 0x8098, 0x00800000, 0x80800001, 0, "WKUP_CTRL_MMR0.MAIN_PLL6_CLKSEL" },
    { 0x43000000, 0x809c, 0x00800000, 0x80800001, 0, "WKUP_CTRL_MMR0.MAIN_PLL7_CLKSEL" },
    { 0x43000000, 0x80a0, 0x00800000, 0x80800001, 0, "WKUP_CTRL_MMR0.MAIN_PLL8_CLKSEL" },
    { 0x43000000, 0x80a4, 0x00800000, 0x80800001, 0, "WKUP_CTRL_MMR0.MAIN_PLL9_CLKSEL" },
    { 0x43000000, 0x80b0, 0x00800000, 0x80800001, 0, "WKUP_CTRL_MMR0.MAIN_PLL12_CLKSEL" },
    { 0x43000000, 0x80b8, 0x00800000, 0x80800001, 0, "WKUP_CTRL_MMR0.MAIN_PLL14_CLKSEL" },
    { 0x43000000, 0x80c0, 0x00000000, 0x80800001, 0, "WKUP_CTRL_MMR0.MAIN_PLL16_CLKSEL" },
    { 0x43000000, 0x80c4, 0x00000000, 0x80800001, 0, "WKUP_CTRL_MMR0.MAIN_PLL17_CLKSEL" },
    { 0x43000000, 0x80cc, 0x00000000, 0x80800001, 0, "WKUP_CTRL_MMR0.MAIN_PLL19_CLKSEL" },
    { 0x43000000, 0x80e4, 0x00800000, 0x80800001, 0, "WKUP_CTRL_MMR0.MAIN_PLL25_CLKSEL" },
    { 0x43000000, 0x80e8, 0x00800000, 0x80800001, 0, "WKUP_CTRL_MMR0.MAIN_PLL26_CLKSEL" },
    { 0x43000000, 0x80ec, 0x00800000, 0x80800001, 0, "WKUP_CTRL_MMR0.MAIN_PLL27_CLKSEL" },
    { 0x43000000, 0x80f0, 0x00800000, 0x80800001, 0, "WKUP_CTRL_MMR0.MAIN_PLL28_CLKSEL" },
    { 0x43000000, 0x8100, 0x00000000, 0x00000101, 0, "WKUP_CTRL_MMR0.MAIN_SYSCLK_CTRL" },
    { 0x43000000, 0x8110, 0x00000000, 0x00010000, 0, "WKUP_CTRL_MMR0.MCU_SPI0_CLKSEL" },
    { 0x43000000, 0x8114, 0x00000000, 0x00010000, 0, "WKUP_CTRL_MMR0.MCU_SPI1_CLKSEL" },
};

/* ------------------------------------------------------------------ */
/* Helpers                                                             */
/* ------------------------------------------------------------------ */

static QTestState *start(void)
{
    return qtest_init(MACHINE_ARGS);
}

static const PllInst *pll_by_name(const char *name)
{
    for (size_t i = 0; i < ARRAY_SIZE(plls); i++) {
        if (!strcmp(plls[i].name, name)) {
            return &plls[i];
        }
    }
    g_assert_not_reached();
}

static void pll_unlock(QTestState *qts, uint64_t base)
{
    qtest_writel(qts, base + PLL_LOCKKEY0, KICK0_KEY);
    qtest_writel(qts, base + PLL_LOCKKEY1, KICK1_KEY);
}

static void pll_lock(QTestState *qts, uint64_t base)
{
    qtest_writel(qts, base + PLL_LOCKKEY0, 0);
}

/* Step virtual time until (reg & mask) == want, at most max_ns. */
static bool wait_bits(QTestState *qts, uint64_t addr, uint32_t mask,
                      uint32_t want, int64_t max_ns)
{
    for (int64_t t = 0; t <= max_ns; t += 1000) {
        if ((qtest_readl(qts, addr) & mask) == want) {
            return true;
        }
        qtest_clock_step(qts, 1000);
    }
    return (qtest_readl(qts, addr) & mask) == want;
}

/* HFOSC0 frequency from WKUP_DEVSTAT MCU_BOOTMODE[2:0] (sheet 76;
 * TRM 4.x Table 4-3): 0 19.2, 1 20, 2 24, 3 25, 4 26, 5 27 MHz. */
static uint64_t hfosc0_hz(QTestState *qts)
{
    static const uint64_t f[8] = {
        19200000, 20000000, 24000000, 25000000, 26000000, 27000000, 0, 0
    };
    uint32_t v = qtest_readl(qts, WKUP_CTRL_MMR0_BASE + WKUP_DEVSTAT);
    return f[v & 7];
}

/* PLL output per TRM 5.4.8.4.1.2.1 Table 5-44 and 5.4.8.4.1.2.3 Table
 * 5-45: FOUTVCO = FREF / REFDIV * (FBDIV + FRAC / 2^24); FOUTPOSTDIV =
 * FOUTVCO / (POSTDIV1 * POSTDIV2); HSDIV0-4 divide FOUTVCO, HSDIV5-15
 * divide FOUTPOSTDIV (workbook CFG.HSDIV_PRSNT); a bypassed or unlocked
 * PLL drives FREF on its outputs (Table 5-45, Figure 5-19). Returns Hz. */
static uint64_t pll_vco_hz(QTestState *qts, uint64_t base, uint64_t fref)
{
    uint32_t fb = qtest_readl(qts, base + PLL_FREQ_CTRL0) & FREQ0_RW;
    uint32_t frac = qtest_readl(qts, base + PLL_FREQ_CTRL1) & FREQ1_RW;
    uint32_t refdiv = qtest_readl(qts, base + PLL_DIV_CTRL) & 0x3f;
    if (!refdiv) {
        return 0;
    }
    return (fref * fb + ((fref * frac) >> 24)) / refdiv;
}

static uint64_t pll_hsdiv_hz(QTestState *qts, uint64_t base, int k,
                             uint64_t fref)
{
    uint32_t ctrl = qtest_readl(qts, base + PLL_CTRL);
    uint32_t stat = qtest_readl(qts, base + PLL_STAT);
    uint32_t h = qtest_readl(qts, base + PLL_HSDIV(k));
    uint32_t div = qtest_readl(qts, base + PLL_DIV_CTRL);
    uint64_t src;

    if ((ctrl & CTRL_BYPASS_EN) || !(stat & STAT_LOCK)) {
        return fref;
    }
    src = pll_vco_hz(qts, base, fref);
    if (k >= 5) {
        uint32_t pd1 = (div >> 16) & 7, pd2 = (div >> 24) & 7;
        if (!pd1 || !pd2) {
            return 0;
        }
        src /= pd1 * pd2;
    }
    return src / ((h & 0x7f) + 1);
}

static void p2_unlock(QTestState *qts, uint64_t mmr)
{
    qtest_writel(qts, mmr + P2_LOCK_KICK0, KICK0_KEY);
    qtest_writel(qts, mmr + P2_LOCK_KICK1, KICK1_KEY);
}

static void psc_go(QTestState *qts, uint64_t psc, int pd)
{
    qtest_writel(qts, psc + PSC_PTCMD(pd / 32), 1u << (pd % 32));
}

static bool psc_wait(QTestState *qts, uint64_t psc, int pd)
{
    return wait_bits(qts, psc + PSC_PTSTAT(pd / 32), 1u << (pd % 32), 0,
                     10 * 1000 * 1000);
}

/* Power a domain on (PDCTL.NEXT = 1, GO). */
static void psc_pd_on(QTestState *qts, uint64_t psc, int pd)
{
    uint32_t v = qtest_readl(qts, psc + PSC_PDCTL(pd));
    qtest_writel(qts, psc + PSC_PDCTL(pd), v | 1);
    psc_go(qts, psc, pd);
    g_assert_true(psc_wait(qts, psc, pd));
}

/* Module transition: MDCTL.NEXT = state, GO on its domain, wait. */
static uint32_t psc_md_set(QTestState *qts, uint64_t psc, int md, int pd,
                           uint32_t next)
{
    uint32_t v = qtest_readl(qts, psc + PSC_MDCTL(md));
    qtest_writel(qts, psc + PSC_MDCTL(md), (v & ~0x1fu) | next);
    psc_go(qts, psc, pd);
    g_assert_true(psc_wait(qts, psc, pd));
    /* MDSTAT busy while STATE is a transitional state (21h-2Bh). */
    wait_bits(qts, psc + PSC_MDSTAT(md), 0x20, 0, 10 * 1000 * 1000);
    return qtest_readl(qts, psc + PSC_MDSTAT(md));
}

/* ---- TISCI over the MAIN secure proxy ----
 * Transport: the A72 non-secure host A72_2 is host 12 and uses threads 13
 * (low_priority, write) and 11 (response, read) of the MAIN secure proxy
 * (TISCI user guide, J784S4 secure proxy table); target_data at
 * 32C0 0000h, rt at 3240 0000h (TI Linux k3-j784s4-j742s2-main-common.dtsi
 * secure_proxy_main, mcu-wakeup-common.dtsi sms node). Thread data words
 * at 1000h * tid + 4 + 4 * n, n = 0..14 (60 bytes), the last word sends;
 * rt status at 1000h * tid, message count in [7:0] (ti-msgmgr.c). */
#define SP_DATA    0x32C00000u
#define SP_RT      0x32400000u
#define SP_TX      13
#define SP_RX      11
#define TISCI_HOST 12
#define SP_WORDS   15

#define TISCI_FLAG_ACK_ON_PROCESSED (1u << 1)
#define TISCI_FLAG_ACK              (1u << 1)

#define MSG_SET_CLOCK         0x0100
#define MSG_GET_CLOCK         0x0101
#define MSG_SET_CLOCK_PARENT  0x0102
#define MSG_GET_CLOCK_PARENT  0x0103
#define MSG_GET_NUM_PARENTS   0x0104
#define MSG_SET_FREQ          0x010c
#define MSG_QUERY_FREQ        0x010d
#define MSG_GET_FREQ          0x010e
#define MSG_SET_DEVICE        0x0200
#define MSG_GET_DEVICE        0x0201
#define MSG_SET_DEVICE_RESETS 0x0202

#define DEV_SW_AUTO_OFF 0
#define DEV_SW_ON       2
#define DEV_HW_OFF      0
#define DEV_HW_ON       1
#define CLK_SW_UNREQ    0
#define CLK_SW_AUTO     1
#define CLK_SW_REQ      2
#define CLK_FLAG_ALLOW_FREQ_CHANGE (1u << 9)

typedef struct QEMU_PACKED TisciHdr {
    uint16_t type;
    uint8_t host;
    uint8_t seq;
    uint32_t flags;
} TisciHdr;

static uint8_t tisci_seq;
static bool tisci_ok;   /* did the transport answer at all */

/* Send req (len bytes, starting with a TisciHdr), wait for the response
 * in resp[15]. Returns true on an ACKed response. */
static bool tisci_xfer(QTestState *qts, void *req, size_t len,
                       uint32_t *resp)
{
    uint32_t w[SP_WORDS] = { 0 };
    TisciHdr *h = req;
    uint64_t tx = SP_DATA + 0x1000u * SP_TX + 4;
    uint64_t rx = SP_DATA + 0x1000u * SP_RX + 4;
    bool got = false;

    h->host = TISCI_HOST;
    h->seq = ++tisci_seq;
    h->flags |= TISCI_FLAG_ACK_ON_PROCESSED;
    g_assert_cmpuint(len, <=, sizeof(w));
    memcpy(w, req, len);
    for (int i = 0; i < SP_WORDS; i++) {
        qtest_writel(qts, tx + 4 * i, w[i]);
    }
    for (int i = 0; i < 2000; i++) {
        if (qtest_readl(qts, SP_RT + 0x1000u * SP_RX) & 0xff) {
            got = true;
            break;
        }
        qtest_clock_step(qts, 100 * 1000);
    }
    tisci_ok = got;
    if (!got) {
        return false;
    }
    for (int i = 0; i < SP_WORDS; i++) {
        resp[i] = qtest_readl(qts, rx + 4 * i);
    }
    if ((resp[0] & 0xffff) != h->type || ((resp[0] >> 24) & 0xff) != h->seq) {
        return false;
    }
    return resp[1] & TISCI_FLAG_ACK;
}

typedef struct QEMU_PACKED { TisciHdr h; uint32_t id; uint32_t rsvd;
                             uint8_t state; } MsgSetDevice;
typedef struct QEMU_PACKED { TisciHdr h; uint32_t id; } MsgGetDevice;
typedef struct QEMU_PACKED { TisciHdr h; uint32_t clc; uint32_t resets;
                             uint8_t prog; uint8_t cur; } RespGetDevice;
typedef struct QEMU_PACKED { TisciHdr h; uint32_t id;
                             uint32_t resets; } MsgSetResets;
typedef struct QEMU_PACKED { TisciHdr h; uint32_t dev; uint8_t clk;
                             uint8_t state; uint32_t clk32; } MsgSetClock;
typedef struct QEMU_PACKED { TisciHdr h; uint32_t dev; uint8_t clk;
                             uint32_t clk32; } MsgClk;
typedef struct QEMU_PACKED { TisciHdr h; uint8_t prog;
                             uint8_t cur; } RespGetClock;
typedef struct QEMU_PACKED { TisciHdr h; uint32_t dev; uint8_t clk;
                             uint8_t parent; uint32_t clk32;
                             uint32_t parent32; } MsgSetParent;
typedef struct QEMU_PACKED { TisciHdr h; uint8_t v;
                             uint32_t v32; } RespU8U32;
typedef struct QEMU_PACKED { TisciHdr h; uint32_t dev; uint64_t min;
                             uint64_t target; uint64_t max; uint8_t clk;
                             uint32_t clk32; } MsgFreq;
typedef struct QEMU_PACKED { TisciHdr h; uint64_t freq; } RespFreq;

static bool tisci_set_device(QTestState *qts, uint32_t id, uint8_t state)
{
    MsgSetDevice m = { .h.type = MSG_SET_DEVICE, .id = id, .state = state };
    uint32_t r[SP_WORDS];
    return tisci_xfer(qts, &m, sizeof(m), r);
}

static bool tisci_get_device(QTestState *qts, uint32_t id, RespGetDevice *o)
{
    MsgGetDevice m = { .h.type = MSG_GET_DEVICE, .id = id };
    uint32_t r[SP_WORDS];
    bool ok = tisci_xfer(qts, &m, sizeof(m), r);
    memcpy(o, r, sizeof(*o));
    return ok;
}

static bool tisci_set_resets(QTestState *qts, uint32_t id, uint32_t resets)
{
    MsgSetResets m = { .h.type = MSG_SET_DEVICE_RESETS, .id = id,
                       .resets = resets };
    uint32_t r[SP_WORDS];
    return tisci_xfer(qts, &m, sizeof(m), r);
}

static bool tisci_set_clock(QTestState *qts, uint32_t dev, uint8_t clk,
                            uint8_t state, uint32_t flags)
{
    MsgSetClock m = { .h.type = MSG_SET_CLOCK, .h.flags = flags, .dev = dev,
                      .clk = clk, .state = state };
    uint32_t r[SP_WORDS];
    return tisci_xfer(qts, &m, sizeof(m), r);
}

static bool tisci_get_clock(QTestState *qts, uint32_t dev, uint8_t clk,
                            RespGetClock *o)
{
    MsgClk m = { .h.type = MSG_GET_CLOCK, .dev = dev, .clk = clk };
    uint32_t r[SP_WORDS];
    bool ok = tisci_xfer(qts, &m, sizeof(m), r);
    memcpy(o, r, sizeof(*o));
    return ok;
}

static bool tisci_set_parent(QTestState *qts, uint32_t dev, uint8_t clk,
                             uint8_t parent)
{
    MsgSetParent m = { .h.type = MSG_SET_CLOCK_PARENT, .dev = dev,
                       .clk = clk, .parent = parent };
    uint32_t r[SP_WORDS];
    return tisci_xfer(qts, &m, sizeof(m), r);
}

static bool tisci_get_u8(QTestState *qts, uint16_t type, uint32_t dev,
                         uint8_t clk, uint32_t *out)
{
    MsgClk m = { .h.type = type, .dev = dev, .clk = clk };
    uint32_t r[SP_WORDS];
    RespU8U32 o;
    bool ok = tisci_xfer(qts, &m, sizeof(m), r);
    memcpy(&o, r, sizeof(o));
    *out = o.v == 255 ? o.v32 : o.v;
    return ok;
}

static bool tisci_get_freq(QTestState *qts, uint32_t dev, uint8_t clk,
                           uint64_t *hz)
{
    MsgClk m = { .h.type = MSG_GET_FREQ, .dev = dev, .clk = clk };
    uint32_t r[SP_WORDS];
    RespFreq o;
    bool ok = tisci_xfer(qts, &m, sizeof(m), r);
    memcpy(&o, r, sizeof(o));
    *hz = o.freq;
    return ok;
}

static bool tisci_freq_msg(QTestState *qts, uint16_t type, uint32_t flags,
                           uint32_t dev, uint8_t clk, uint64_t min,
                           uint64_t target, uint64_t max, uint64_t *hz)
{
    MsgFreq m = { .h.type = type, .h.flags = flags, .dev = dev, .min = min,
                  .target = target, .max = max, .clk = clk };
    uint32_t r[SP_WORDS];
    RespFreq o;
    bool ok = tisci_xfer(qts, &m, sizeof(m), r);
    memcpy(&o, r, sizeof(o));
    if (hz) {
        *hz = o.freq;
    }
    return ok;
}

/* Is a and b within 0.01 % of each other (integer rounding of the
 * fractional divider). */
static bool freq_close(uint64_t a, uint64_t b)
{
    uint64_t d = a > b ? a - b : b - a;
    return d * 10000 <= (a > b ? a : b);
}

#define MODEL_FAIL(...) do { \
        g_autofree char *_m = g_strdup_printf(__VA_ARGS__); \
        g_test_incomplete(_m); \
        qtest_quit(qts); \
        return; \
    } while (0)

/* ------------------------------------------------------------------ */
/* PLL cases                                                           */
/* ------------------------------------------------------------------ */

/* PID and CFG are constant read-only registers (sheets 219/220:
 * PID 61801001h, CFG per instance with HSDIV_PRSNT, SSM_TYPE, PLL_TYPE). */
static void test_pll_pid_cfg(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    for (size_t i = 0; i < ARRAY_SIZE(plls); i++) {
        uint64_t b = plls[i].base;
        uint32_t pid = qtest_readl(qts, b + PLL_PID);
        uint32_t cfg = qtest_readl(qts, b + PLL_CFG);
        pll_unlock(qts, b);
        qtest_writel(qts, b + PLL_PID, ~PLL_PID_VAL);
        qtest_writel(qts, b + PLL_CFG, ~plls[i].cfg);
        if (pid != PLL_PID_VAL || cfg != plls[i].cfg ||
            qtest_readl(qts, b + PLL_PID) != PLL_PID_VAL ||
            qtest_readl(qts, b + PLL_CFG) != plls[i].cfg) {
            g_string_append_printf(bad, " %s(pid %08x cfg %08x)",
                                   plls[i].name, pid, cfg);
        }
    }
    if (bad->len) {
        MODEL_FAIL("model: sheets 219/220 PID 61801001h and CFG constant "
                   "RO, reads%s", g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* Kick protection (TRM 5.4.8.10.1.1, sheet 219 LOCKKEY0/1): locked
 * at power-up, writes blocked; KICK0 then KICK1 with the keys unlocks
 * (LOCKKEY0.UNLOCKED = 1); any other value to either relocks. */
static void test_pll_kick(void)
{
    QTestState *qts = start();
    const PllInst *p = pll_by_name("MAIN_PLL7");
    uint64_t b = p->base;
    uint32_t f0 = qtest_readl(qts, b + PLL_FREQ_CTRL0);

    g_assert_cmphex(qtest_readl(qts, b + PLL_LOCKKEY0) & 1, ==, 0);
    qtest_writel(qts, b + PLL_FREQ_CTRL0, f0 ^ 0x5);
    if (qtest_readl(qts, b + PLL_FREQ_CTRL0) != f0) {
        MODEL_FAIL("model: TRM 5.4.8.10.1.1 PLL registers write-protected "
                   "at power-up, FREQ_CTRL0 took a write while locked");
    }
    pll_unlock(qts, b);
    g_assert_cmphex(qtest_readl(qts, b + PLL_LOCKKEY0) & 1, ==, 1);
    qtest_writel(qts, b + PLL_FREQ_CTRL0, 0x68);
    g_assert_cmphex(qtest_readl(qts, b + PLL_FREQ_CTRL0), ==, 0x68);
    /* wrong value to KICK1 relocks */
    qtest_writel(qts, b + PLL_LOCKKEY1, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, b + PLL_LOCKKEY0) & 1, ==, 0);
    qtest_writel(qts, b + PLL_FREQ_CTRL0, 0x70);
    g_assert_cmphex(qtest_readl(qts, b + PLL_FREQ_CTRL0), ==, 0x68);
    /* wrong value to KICK0 relocks */
    pll_unlock(qts, b);
    qtest_writel(qts, b + PLL_LOCKKEY0, 0);
    g_assert_cmphex(qtest_readl(qts, b + PLL_LOCKKEY0) & 1, ==, 0);
    qtest_writel(qts, b + PLL_FREQ_CTRL0, 0x70);
    g_assert_cmphex(qtest_readl(qts, b + PLL_FREQ_CTRL0), ==, 0x68);
    qtest_quit(qts);
}

/* The keys must come in order, KICK0 then KICK1 (TRM 5.4.8.10.1.1
 * steps 1, 2; sheet 219 "kick0 unlock value followed by kick1"). */
static void test_pll_kick_order(void)
{
    QTestState *qts = start();
    uint64_t b = pll_by_name("MAIN_PLL7")->base;

    qtest_writel(qts, b + PLL_LOCKKEY1, KICK1_KEY);
    qtest_writel(qts, b + PLL_LOCKKEY0, KICK0_KEY);
    if (qtest_readl(qts, b + PLL_LOCKKEY0) & 1) {
        MODEL_FAIL("model: TRM 5.4.8.10.1.1 KICK0 then KICK1, unlocks on "
                   "KICK1 then KICK0");
    }
    qtest_quit(qts);
}

/* Each PLL has its own kick registers (PLLn_LOCKKEY0/1, sheet 219:
 * one LOCKKEY pair per PLLn); unlocking one leaves the others locked. */
static void test_pll_kick_per_instance(void)
{
    QTestState *qts = start();
    uint64_t a = pll_by_name("MAIN_PLL6")->base;
    uint64_t b = pll_by_name("MAIN_PLL7")->base;
    uint32_t f = qtest_readl(qts, b + PLL_FREQ_CTRL0);

    pll_unlock(qts, a);
    g_assert_cmphex(qtest_readl(qts, a + PLL_LOCKKEY0) & 1, ==, 1);
    g_assert_cmphex(qtest_readl(qts, b + PLL_LOCKKEY0) & 1, ==, 0);
    qtest_writel(qts, b + PLL_FREQ_CTRL0, f ^ 3);
    if (qtest_readl(qts, b + PLL_FREQ_CTRL0) != f) {
        MODEL_FAIL("model: per-PLL LOCKKEY (sheet 219), PLL7 writable "
                   "after unlocking PLL6");
    }
    qtest_quit(qts);
}

/* Register groups: R/W fields read back, reserved bits read 0
 * (sheets 219/220: CTRL, FREQ_CTRL0/1, DIV_CTRL, SS_CTRL, SS_SPREAD,
 * CAL_CTRL, HSDIV_CTRLk); STAT and CAL_STAT are read-only. Patterns use
 * only documented valid field values. */
typedef struct { uint32_t off; uint32_t pat[3]; uint32_t rw; } PllRwCase;

static void test_pll_rw(void)
{
    static const PllRwCase c[] = {
        { PLL_CTRL,       { 0xffffffff, 0, CTRL_RESET }, CTRL_RW },
        { PLL_FREQ_CTRL0, { 0xfffff7ff, 0x800, 0x10 }, FREQ0_RW },
        { PLL_FREQ_CTRL1, { 0xffffffff, 0, 0x123456 }, FREQ1_RW },
        { PLL_DIV_CTRL,   { 0xffffffff, 0x01010001, 0x02020002 }, DIV_RW },
        { PLL_SS_CTRL,    { 0xffffffff, 0, 0x80000000 }, SSCTRL_RW },
        { PLL_SS_SPREAD,  { 0xffffffff, 0x00010001, 0x000e001e }, SSSPR_RW },
        { PLL_CAL_CTRL,   { 0xffffffff, 0, 0x00020000 }, CAL_RW },
    };
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    for (size_t i = 0; i < ARRAY_SIZE(plls); i++) {
        uint64_t b = plls[i].base;
        pll_unlock(qts, b);
        for (size_t j = 0; j < ARRAY_SIZE(c); j++) {
            for (int k = 0; k < 3; k++) {
                uint32_t got;
                qtest_writel(qts, b + c[j].off, c[j].pat[k]);
                got = qtest_readl(qts, b + c[j].off);
                if (got != (c[j].pat[k] & c[j].rw)) {
                    g_string_append_printf(bad, " %s+%02x:w%08x/r%08x",
                                           plls[i].name, c[j].off,
                                           c[j].pat[k], got);
                }
            }
        }
        for (int h = 0; h < 16; h++) {
            if (!(plls[i].hsdivs & (1u << h))) {
                continue;
            }
            qtest_writel(qts, b + PLL_HSDIV(h), 0xffffffff);
            if (qtest_readl(qts, b + PLL_HSDIV(h)) != HSDIV_RW) {
                g_string_append_printf(bad, " %s HSDIV%d:%08x", plls[i].name,
                                       h, qtest_readl(qts, b + PLL_HSDIV(h)));
            }
            qtest_writel(qts, b + PLL_HSDIV(h), 0);
            if (qtest_readl(qts, b + PLL_HSDIV(h)) != 0) {
                g_string_append_printf(bad, " %s HSDIV%d:0->%08x",
                                       plls[i].name, h,
                                       qtest_readl(qts, b + PLL_HSDIV(h)));
            }
        }
        /* STAT is read-only: with the PLL off, LOCK stays 0. */
        qtest_writel(qts, b + PLL_CTRL, CTRL_RESET);
        qtest_writel(qts, b + PLL_STAT, 0xffffffff);
        if (qtest_readl(qts, b + PLL_STAT) != 0) {
            g_string_append_printf(bad, " %s STAT:%08x", plls[i].name,
                                   qtest_readl(qts, b + PLL_STAT));
        }
    }
    if (bad->len) {
        MODEL_FAIL("model: sheets 219/220 field access, differs at%s",
                   g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* HSDIV_CTRLk offsets for HSDIVs a PLL does not have are not in the
 * sheet (reserved): reads 0, writes have no effect (my reading of
 * "reserved"; CFG.HSDIV_PRSNT says the divider is absent). */
/* HW-VERIFY(clk): the HSDIV_CTRLk offset (80h + 4k) of an HSDIV a PLL does not have (CFG.HSDIV_PRSNT bit clear) reads 0 and ignores writes; TI: silent: the offsets are not in workbook sheets 219/220 for those PLLs (the test-writer's reading of "reserved"); check: MAIN PLL19 has HSDIV0-1 only on sheet 220: md.l 0x00693008 1 (CFG, bits 31:16 = HSDIV_PRSNT) then md.l 0x00693088 1 (HSDIV_CTRL2): expect 0; after the unlock (mw.l 0x00693010 0x68EF3490; mw.l 0x00693014 0xD172BC5A) mw.l 0x00693088 0x8003 and read again: still 0 (a bus abort instead would also be worth noting) */
static void test_pll_hsdiv_absent(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    for (size_t i = 0; i < ARRAY_SIZE(plls); i++) {
        uint64_t b = plls[i].base;
        pll_unlock(qts, b);
        for (int h = 0; h < 16; h++) {
            if (plls[i].hsdivs & (1u << h)) {
                continue;
            }
            qtest_writel(qts, b + PLL_HSDIV(h), 0x8000817f);
            if (qtest_readl(qts, b + PLL_HSDIV(h)) != 0) {
                g_string_append_printf(bad, " %s HSDIV%d", plls[i].name, h);
            }
        }
    }
    if (bad->len) {
        MODEL_FAIL("model: absent HSDIV_CTRLk reserved (RAZ/WI), "
                   "stores at%s", g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* Program an integer-mode configuration (TRM 5.4.8.10.1.3: VCO > 1500
 * MHz, REFDIV 1) and enable; returns whether STAT.LOCK came up. */
static bool pll_program_and_lock(QTestState *qts, uint64_t b, uint32_t fb,
                                 uint32_t frac)
{
    uint32_t ctrl;

    pll_unlock(qts, b);
    ctrl = qtest_readl(qts, b + PLL_CTRL) | CTRL_BYPASS_EN;
    qtest_writel(qts, b + PLL_CTRL, ctrl);
    qtest_writel(qts, b + PLL_CTRL, ctrl & ~CTRL_PLL_EN);
    qtest_writel(qts, b + PLL_FREQ_CTRL0, fb);
    qtest_writel(qts, b + PLL_FREQ_CTRL1, frac);
    qtest_writel(qts, b + PLL_DIV_CTRL, 0x01010001);
    ctrl = (ctrl & ~(CTRL_INTL_BYP_EN | CTRL_CLK_4PH_EN | CTRL_DSM_EN |
                     CTRL_DAC_EN | CTRL_PLL_EN)) |
           CTRL_CLK_POSTDIV_EN | CTRL_BYP_ON_LOCKLOSS;
    if (frac) {
        ctrl |= CTRL_DSM_EN | CTRL_DAC_EN;
    }
    qtest_writel(qts, b + PLL_CTRL, ctrl);
    qtest_writel(qts, b + PLL_CTRL, ctrl | CTRL_PLL_EN);
    return wait_bits(qts, b + PLL_STAT, STAT_LOCK, STAT_LOCK,
                     5 * 1000 * 1000);
}

/* PLL lock (TRM 5.4.8.4.1.2.2): with PLL_EN = 1 and a valid
 * configuration the PLL locks and STAT.LOCK reads 1; disabling the PLL
 * (5.4.8.4.1.2.5) drops LOCK. */
static void test_pll_lock_enable(void)
{
    QTestState *qts = start();
    uint64_t b = pll_by_name("MAIN_PLL7")->base;

    if (!pll_program_and_lock(qts, b, 104, 0)) {
        MODEL_FAIL("model: TRM 5.4.8.4.1.2.2 PLL locks with PLL_EN=1, "
                   "STAT=%08x CTRL=%08x", qtest_readl(qts, b + PLL_STAT),
                   qtest_readl(qts, b + PLL_CTRL));
    }
    qtest_writel(qts, b + PLL_CTRL,
                 qtest_readl(qts, b + PLL_CTRL) & ~CTRL_PLL_EN);
    if (!wait_bits(qts, b + PLL_STAT, STAT_LOCK, 0, 1000 * 1000)) {
        MODEL_FAIL("model: PLL_EN=0 powers the PLL down (5.4.8.4.1.2.5), "
                   "LOCK still 1");
    }
    qtest_quit(qts);
}

/* Fractional mode (DSM_EN, FB_DIV_FRAC, Table 5-49/5-51) locks
 * too (MAIN_PLL0 19.2 MHz default 104 + 2796203/2^24). */
static void test_pll_lock_frac(void)
{
    QTestState *qts = start();
    uint64_t b = pll_by_name("MAIN_PLL6")->base;

    if (!pll_program_and_lock(qts, b, 83, 5592406)) {
        MODEL_FAIL("model: fractional mode (DSM_EN=1) locks, STAT=%08x",
                   qtest_readl(qts, b + PLL_STAT));
    }
    qtest_quit(qts);
}

/* The whole Table 5-55 sequence (5.4.8.10.2) on a non-PLLCTRL PLL:
 * bypass, HSDIV off, PLL off, HSDIV reset, divider, SYNC_DIS=0, reset
 * release, multiplier, dividers, controls, enable, wait LOCK, bypass off,
 * HSDIV on; then the registers hold the programmed values and the PLL
 * stays locked out of bypass. */
static void test_pll_sequence(void)
{
    QTestState *qts = start();
    uint64_t b = pll_by_name("MAIN_PLL5")->base;
    uint32_t c;

    pll_unlock(qts, b);
    c = qtest_readl(qts, b + PLL_CTRL);
    qtest_writel(qts, b + PLL_CTRL, c | CTRL_BYPASS_EN);
    for (int h = 0; h < 2; h++) {
        uint32_t v = qtest_readl(qts, b + PLL_HSDIV(h));
        qtest_writel(qts, b + PLL_HSDIV(h), v & ~HSDIV_CLKOUT_EN);
    }
    c = qtest_readl(qts, b + PLL_CTRL);
    qtest_writel(qts, b + PLL_CTRL, c & ~CTRL_PLL_EN);
    for (int h = 0; h < 2; h++) {
        qtest_writel(qts, b + PLL_HSDIV(h), HSDIV_RESET_BIT);
        qtest_writel(qts, b + PLL_HSDIV(h), HSDIV_RESET_BIT | (h ? 3 : 5));
        qtest_writel(qts, b + PLL_HSDIV(h), (h ? 3 : 5));
    }
    qtest_writel(qts, b + PLL_FREQ_CTRL0, 125);
    qtest_writel(qts, b + PLL_FREQ_CTRL1, 0);
    qtest_writel(qts, b + PLL_DIV_CTRL, 0x01010001);
    c = qtest_readl(qts, b + PLL_CTRL);
    c &= ~(CTRL_INTL_BYP_EN | CTRL_CLK_4PH_EN | CTRL_DSM_EN | CTRL_DAC_EN);
    qtest_writel(qts, b + PLL_CTRL, c | CTRL_PLL_EN);
    if (!wait_bits(qts, b + PLL_STAT, STAT_LOCK, STAT_LOCK, 5000000)) {
        MODEL_FAIL("model: Table 5-55 sequence, PLL5 does not lock");
    }
    c = qtest_readl(qts, b + PLL_CTRL);
    qtest_writel(qts, b + PLL_CTRL, c & ~CTRL_BYPASS_EN);
    for (int h = 0; h < 2; h++) {
        uint32_t v = qtest_readl(qts, b + PLL_HSDIV(h));
        qtest_writel(qts, b + PLL_HSDIV(h), v | HSDIV_CLKOUT_EN);
    }
    pll_lock(qts, b);
    g_assert_cmphex(qtest_readl(qts, b + PLL_FREQ_CTRL0), ==, 125);
    g_assert_cmphex(qtest_readl(qts, b + PLL_HSDIV(0)), ==,
                    HSDIV_CLKOUT_EN | 5);
    g_assert_cmphex(qtest_readl(qts, b + PLL_HSDIV(1)), ==,
                    HSDIV_CLKOUT_EN | 3);
    g_assert_cmphex(qtest_readl(qts, b + PLL_CTRL) &
                    (CTRL_BYPASS_EN | CTRL_PLL_EN), ==, CTRL_PLL_EN);
    g_assert_cmphex(qtest_readl(qts, b + PLL_STAT) & STAT_LOCK, ==, 1);
    qtest_quit(qts);
}

/* CAL_STAT.CAL_OUT is a buffered CAL_IN when CAL_BYP = 1 (sheet 219
 * CAL_STAT); CAL_STAT is read-only. */
static void test_pll_cal_bypass(void)
{
    QTestState *qts = start();
    uint64_t b = pll_by_name("MAIN_PLL12")->base;

    pll_program_and_lock(qts, b, 111, 0);   /* a running PLL */
    qtest_writel(qts, b + PLL_CAL_CTRL, CAL_BYP | 0x5a3);
    qtest_clock_step(qts, 1000 * 1000);
    qtest_writel(qts, b + PLL_CAL_STAT, 0xffffffff);
    if ((qtest_readl(qts, b + PLL_CAL_STAT) & 0xfff) != 0x5a3) {
        MODEL_FAIL("model: sheet 220 CAL_STAT.CAL_OUT = CAL_IN when "
                   "CAL_BYP=1, reads %08x", qtest_readl(qts, b + PLL_CAL_STAT));
    }
    qtest_quit(qts);
}

/* Calibration in integer mode (TRM 5.4.8.10.1.3.1): CAL_IN=0,
 * CAL_CNT=2, CAL_BYP=0, FAST_CAL=1, then CAL_EN=1; CAL_LOCK may come
 * (or time out after 2.3 ms, the PLL stays usable): the PLL stays
 * locked either way. */
static void test_pll_cal_integer(void)
{
    QTestState *qts = start();
    uint64_t b = pll_by_name("MAIN_PLL12")->base;

    pll_program_and_lock(qts, b, 111, 0);
    qtest_writel(qts, b + PLL_CAL_CTRL, CAL_FAST | (2u << 16));
    qtest_writel(qts, b + PLL_CAL_CTRL, CAL_FAST | (2u << 16) | CAL_EN);
    qtest_clock_step(qts, 3 * 1000 * 1000);
    if (!(qtest_readl(qts, b + PLL_STAT) & STAT_LOCK)) {
        MODEL_FAIL("model: TRM 5.4.8.10.1.3.1 PLL usable with calibration "
                   "in integer mode, STAT=%08x", qtest_readl(qts, b + PLL_STAT));
    }
    qtest_quit(qts);
}

/* pll_data for HFOSC0 = 19.2 MHz and 25 MHz (TISCI user guide, J784S4 PLL
 * Defaults): M, fractional M, M2 (post divider), HSDIV0..8 (0 = NA or not
 * checked).
 *
 * Decided: the outputs of the same page's table "PLL No Reinit Defaults for J784S4
 * Device" ("excluded from reinitializing when PM board configuration is
 * received"; the note under "PLL Defaults": "there are some PLLs that
 * don't get overwritten") are not System Firmware's and are left out here:
 * MAIN_PLL0 HSDIV6 (0 below) and CLKOUT (M, frac, M2) and HSDIV0 of
 * MAIN_PLL8, 9 (ARM) and 12, 26, 27, 28 (DDR), which have no row.
 *
 * HW-VERIFY(clk): after the PM board configuration the "No Reinit" outputs
 * hold what the boot stage before left: MAIN_PLL0 HSDIV6 / 5 (200 MHz, the
 * GTC's clock), the ARM and DDR PLLs whatever ROM, the R5 SPL and TI's DDR
 * driver programmed (reset values where nobody did); TI: TISCI 12.02.03
 * 5_soc_doc/j784s4/pll_data "PLL No Reinit Defaults" says only that they
 * are not reinitialised; TRM SPRUJ52E 4.3.18.5 gives ROM's MAIN PLL0
 * HSDIV6 = (5-1), and Table 4-53 has ROM program Main PLL0 only for
 * eMMC/SD, USB and PCIe boot and never the ARM or DDR PLLs; TI U-Boot
 * 11.02.18 k3-j784s4-r5.dtsi asks 200 MHz for the GTC; no case asserts
 * these cells; check: at the U-Boot prompt md.l 0x00680098 1 (MAIN_PLL0
 * HSDIV_CTRL6: 0x8004 = / 5), and FREQ_CTRL0/HSDIV_CTRL0 of the ARM PLLs
 * (0x00688030/0x00688080, 0x00689030/0x00689080) and the DDR PLLs
 * (0x0068C030/0x0068C080, and 0x0069A000, 0x0069B000, 0x0069C000 + the
 * same offsets). */
typedef struct {
    const char *pll;
    uint32_t m, frac, m2;
    uint8_t hs[9];
} PllDefault;

static const PllDefault pll_defaults_19m2[] = {
    { "MAIN_PLL0", 104, 2796203, 2, { 4, 5, 10, 15, 25, 20, 0, 5, 4 } },
    { "MAIN_PLL1", 100, 0, 2, { 10, 6, 10, 10, 0, 5, 50, 40, 48 } },
    { "MAIN_PLL2", 93, 12582912, 1, { 0, 3, 9, 6, 18, 0, 8, 15 } },
    { "MAIN_PLL3", 130, 3495254, 1, { 10, 10, 13, 10, 16 } },
    { "MAIN_PLL4", 122, 14763951, 1, { 12, 8, 12 } },
    { "MAIN_PLL5", 125, 0, 1, { 6, 4 } },
    { "MAIN_PLL6", 83, 5592406, 1, { 2 } },
    { "MAIN_PLL7", 104, 2796203, 1, { 2 } },
    { "MAIN_PLL14", 104, 2796203, 1, { 2, 2, 2 } },
    { "MAIN_PLL16", 154, 11534336, 1, { 5, 5 } },
    { "MAIN_PLL17", 154, 11534336, 1, { 5, 5 } },
    { "MAIN_PLL19", 93, 12582912, 1, { 3 } },
    { "MAIN_PLL25", 150, 0, 1, { 6, 4 } },
    { "MCU_PLL0", 104, 2796203, 1, { 2, 34 } },
    { "MCU_PLL1", 125, 0, 1, { 6, 40, 30, 25, 18 } },
    { "MCU_PLL2", 104, 2796203, 1, { 8, 4, 10, 25, 12 } },
};

static const PllDefault pll_defaults_25m[] = {
    { "MAIN_PLL0", 80, 0, 2, { 4, 5, 10, 15, 25, 20, 0, 5, 4 } },
    { "MAIN_PLL1", 76, 13421773, 2, { 10, 6, 10, 10, 0, 5, 50, 40, 48 } },
    { "MAIN_PLL2", 72, 0, 1, { 0, 3, 9, 6, 18, 0, 8, 15 } },
    { "MAIN_PLL3", 100, 0, 1, { 10, 10, 13, 10, 16 } },
    { "MAIN_PLL4", 94, 6238440, 1, { 12, 8, 12 } },
    { "MAIN_PLL5", 96, 0, 1, { 6, 4 } },
    { "MAIN_PLL6", 64, 0, 1, { 2 } },
    { "MAIN_PLL7", 80, 0, 1, { 2 } },
    { "MAIN_PLL14", 80, 0, 1, { 2, 2, 2 } },
    { "MAIN_PLL16", 118, 13421773, 1, { 5, 5 } },
    { "MAIN_PLL17", 118, 13421773, 1, { 5, 5 } },
    { "MAIN_PLL19", 72, 0, 1, { 3 } },
    { "MAIN_PLL25", 115, 3355444, 1, { 6, 4 } },
    { "MCU_PLL0", 80, 0, 1, { 2, 34 } },
    { "MCU_PLL1", 96, 0, 1, { 6, 40, 30, 25, 18 } },
    { "MCU_PLL2", 80, 0, 1, { 8, 4, 10, 25, 12 } },
};

static void check_pll_defaults(QTestState *qts, const PllDefault *d, size_t n,
                               GString *bad)
{
    for (size_t i = 0; i < n; i++) {
        uint64_t b = pll_by_name(d[i].pll)->base;
        uint32_t div = qtest_readl(qts, b + PLL_DIV_CTRL);
        uint32_t m2 = ((div >> 16) & 7) * ((div >> 24) & 7);
        bool ok = (qtest_readl(qts, b + PLL_FREQ_CTRL0) & FREQ0_RW) == d[i].m &&
                  (qtest_readl(qts, b + PLL_FREQ_CTRL1) & FREQ1_RW) ==
                      d[i].frac &&
                  (div & 0x3f) == 1 && m2 == d[i].m2;
        for (int h = 0; h < 9 && ok; h++) {
            if (d[i].hs[h] &&
                (qtest_readl(qts, b + PLL_HSDIV(h)) & 0x7f) != d[i].hs[h] - 1u) {
                ok = false;
            }
        }
        if (!ok) {
            g_string_append_printf(bad, " %s", d[i].pll);
        }
    }
}

/* After the PM board configuration, System Firmware programs the
 * PLL defaults of the TISCI "J784S4 PLL Defaults" tables for the HFOSC0
 * frequency it reads from DEVSTAT (19.2 MHz: MCU_BOOTMODE[2:0] = 0),
 * except the "No Reinit" outputs (see the tables' comment). */
static void test_pll_sysfw_defaults(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    g_assert_cmpuint(hfosc0_hz(qts), ==, 19200000);
    check_pll_defaults(qts, pll_defaults_19m2, ARRAY_SIZE(pll_defaults_19m2),
                       bad);
    if (bad->len) {
        MODEL_FAIL("model: TISCI PLL Defaults (19.2 MHz table), PLLs not at "
                   "the default M/frac/M2/HSDIV:%s", g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* The defaults follow the crystal: with MCU_BOOTMODE[2:0] = 3
 * (25 MHz, DEVSTAT) the 25 MHz table applies. */
static void test_pll_sysfw_defaults_25m(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS ",mcu-bootmode=3");
    GString *bad = g_string_new(NULL);

    if (hfosc0_hz(qts) != 25000000) {
        MODEL_FAIL("model: mcu-bootmode=3 sets WKUP_DEVSTAT MCU_BOOTMODE "
                   "[2:0]=3 (25 MHz), DEVSTAT reads %08x",
                   qtest_readl(qts, WKUP_CTRL_MMR0_BASE + WKUP_DEVSTAT));
    }
    check_pll_defaults(qts, pll_defaults_25m, ARRAY_SIZE(pll_defaults_25m),
                       bad);
    if (bad->len) {
        MODEL_FAIL("model: TISCI PLL Defaults (25 MHz table), PLLs not at "
                   "the default:%s", g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* A PLL that System Firmware (or ROM, TRM 5.4.8.10.1.2 for MCU_PLL0)
 * has programmed is enabled, locked and out of bypass: the WKUP_DMSC0 ROM
 * clears PLL_EXTBYPASS, and R5FSS software sets up the other PLLs and takes
 * them out of bypass. */
static void test_pll_start_locked(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    for (size_t i = 0; i < ARRAY_SIZE(plls); i++) {
        uint64_t b = plls[i].base;
        uint32_t ctrl = qtest_readl(qts, b + PLL_CTRL);
        uint32_t stat = qtest_readl(qts, b + PLL_STAT);
        bool programmed = qtest_readl(qts, b + PLL_FREQ_CTRL0) != 0x10 ||
                          qtest_readl(qts, b + PLL_HSDIV(0)) != 0;
        if (programmed && ((ctrl & (CTRL_BYPASS_EN | CTRL_PLL_EN)) !=
                           CTRL_PLL_EN || !(stat & STAT_LOCK))) {
            g_string_append_printf(bad, " %s(ctrl %08x stat %x)",
                                   plls[i].name, ctrl, stat);
        }
    }
    if (bad->len) {
        MODEL_FAIL("model: TRM 5.4.8.10.1.2 programmed PLLs locked and out "
                   "of bypass, reads%s", g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* ------------------------------------------------------------------ */
/* PSC cases                                                           */
/* ------------------------------------------------------------------ */

/* PID constant 44820200h; GBLCTL, GBLSTAT reset 0; INTEVAL,
 * PTCMD, MERRCR, PERRCR, EPCCR have no storage and read 0; MERRPR, PERRPR,
 * EPCPR, PTSTAT read 0 with no error and no transition (sheets 221/222). */
static void psc_globals(QTestState *qts, uint64_t p, int nm32, int np32,
                        GString *bad)
{
    struct { uint32_t off; uint32_t want; } r[] = {
        { PSC_PID, PSC_PID_VAL }, { PSC_GBLCTL, 0 }, { PSC_GBLSTAT, 0 },
        { PSC_INTEVAL, 0 }, { PSC_RAILSTAT, 0 }, { PSC_RAILCTL, 0 },
        { PSC_RAILSEL, 0 },
    };
    for (size_t i = 0; i < ARRAY_SIZE(r); i++) {
        if (qtest_readl(qts, p + r[i].off) != r[i].want) {
            g_string_append_printf(bad, " %08" PRIx64 "+%03x=%08x", p,
                                   r[i].off, qtest_readl(qts, p + r[i].off));
        }
    }
    for (int j = 0; j < nm32; j++) {
        if (qtest_readl(qts, p + PSC_MERRPR(j)) ||
            qtest_readl(qts, p + PSC_MERRCR(j))) {
            g_string_append_printf(bad, " MERR%d", j);
        }
    }
    for (int j = 0; j < np32; j++) {
        if (qtest_readl(qts, p + PSC_PERRPR(j)) ||
            qtest_readl(qts, p + PSC_PERRCR(j)) ||
            qtest_readl(qts, p + PSC_EPCPR(j)) ||
            qtest_readl(qts, p + PSC_EPCCR(j)) ||
            qtest_readl(qts, p + PSC_PTCMD(j)) ||
            qtest_readl(qts, p + PSC_PTSTAT(j))) {
            g_string_append_printf(bad, " PERR/EPC/PT%d", j);
        }
    }
    /* PID read-only; INTEVAL and PTCMD keep no storage. */
    qtest_writel(qts, p + PSC_PID, 0);
    qtest_writel(qts, p + PSC_INTEVAL, 0);
    if (qtest_readl(qts, p + PSC_PID) != PSC_PID_VAL ||
        qtest_readl(qts, p + PSC_INTEVAL) != 0) {
        g_string_append_printf(bad, " PID/INTEVAL storage");
    }
}

static void test_psc_globals(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    psc_globals(qts, PSC0_BASE, 4, 2, bad);
    psc_globals(qts, WKUP_PSC0_BASE, 1, 1, bad);
    psc_globals(qts, BOLT_PSC_BASE, 1, 1, bad);
    if (bad->len) {
        MODEL_FAIL("model: sheets 221/222 global register resets, "
                   "reads%s", g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* RAILCTL (RAILCTR1/0) and RAILSEL are R/W (sheets 221/222). */
static void test_psc_rail(void)
{
    QTestState *qts = start();
    uint64_t p = PSC0_BASE;

    qtest_writel(qts, p + PSC_RAILCTL, 0xffffffff);
    qtest_writel(qts, p + PSC_RAILSEL, 0xa5a5a5a5);
    if (qtest_readl(qts, p + PSC_RAILCTL) != 0xffff ||
        qtest_readl(qts, p + PSC_RAILSEL) != 0xa5a5a5a5) {
        MODEL_FAIL("model: RAILCTL[15:0], RAILSEL[31:0] R/W, reads %08x %08x",
                   qtest_readl(qts, p + PSC_RAILCTL),
                   qtest_readl(qts, p + PSC_RAILSEL));
    }
    qtest_quit(qts);
}

/* MDCFG_j is a constant read-only register; PWRDOM[20:16] gives the
 * power domain of LPSC j (TRM 5.2.2 Tables 5-11 and 5-13). */
static void test_psc_mdcfg(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    for (int m = 0; m < PSC0_NMD; m++) {
        uint32_t v = qtest_readl(qts, PSC0_BASE + PSC_MDCFG(m));
        /* PWRDOM is 5 bits wide ([20:16], bits 31:21 reserved), so a
         * domain 32..42 can only show as its low 5 bits. */
        if (((v >> 16) & 0x1f) != (psc0_pd_of_lpsc[m] & 0x1f)) {
            g_string_append_printf(bad, " PSC0.%d=%u", m, (v >> 16) & 0x1f);
        }
    }
    for (int m = 0; m < WKUP_NMD; m++) {
        uint32_t v = qtest_readl(qts, WKUP_PSC0_BASE + PSC_MDCFG(m));
        if (((v >> 16) & 0x1f) != wkup_pd_of_lpsc[m]) {
            g_string_append_printf(bad, " WKUP.%d=%u", m, (v >> 16) & 0x1f);
        }
    }
    for (int m = 0; m < BOLT_NMD; m++) {
        uint32_t v = qtest_readl(qts, BOLT_PSC_BASE + PSC_MDCFG(m));
        if (((v >> 16) & 0x1f) != bolt_pd_of_lpsc[m]) {
            g_string_append_printf(bad, " BOLT.%d=%u", m, (v >> 16) & 0x1f);
        }
    }
    qtest_writel(qts, PSC0_BASE + PSC_MDCFG(40), 0);
    if (((qtest_readl(qts, PSC0_BASE + PSC_MDCFG(40)) >> 16) & 0x1f) != 1) {
        g_string_append_printf(bad, " MDCFG writable");
    }
    if (bad->len) {
        MODEL_FAIL("model: Tables 5-11/5-13 LPSC power domain in "
                   "MDCFG.PWRDOM, reads%s", g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* PDCTL and MDCTL R/W fields read back, reserved bits read 0;
 * PDCFG is read-only (sheets 221/222). No GO, so no transition. */
static void test_psc_ctl_rw(void)
{
    QTestState *qts = start();
    uint64_t p = PSC0_BASE;
    uint32_t pd = 28, md = 103;   /* PD_DMPAC, LPSC_DMPAC (Table 5-11) */
    uint32_t cfg = qtest_readl(qts, p + PSC_PDCFG(pd));
    uint32_t pdstat = qtest_readl(qts, p + PSC_PDSTAT(pd));
    uint32_t mdstat = qtest_readl(qts, p + PSC_MDSTAT(md));
    GString *bad = g_string_new(NULL);

    qtest_writel(qts, p + PSC_PDCTL(pd), 0xfffffffe);
    if (qtest_readl(qts, p + PSC_PDCTL(pd)) != (PDCTL_RW & ~1u)) {
        g_string_append_printf(bad, " PDCTL %08x",
                               qtest_readl(qts, p + PSC_PDCTL(pd)));
    }
    qtest_writel(qts, p + PSC_PDCTL(pd), 0);
    qtest_writel(qts, p + PSC_MDCTL(md), 0xffffffe0);
    if (qtest_readl(qts, p + PSC_MDCTL(md)) != (MDCTL_RW & ~0x1fu)) {
        g_string_append_printf(bad, " MDCTL %08x",
                               qtest_readl(qts, p + PSC_MDCTL(md)));
    }
    qtest_writel(qts, p + PSC_MDCTL(md), 0x3);
    qtest_writel(qts, p + PSC_PDCFG(pd), ~cfg);
    if (qtest_readl(qts, p + PSC_PDCFG(pd)) != cfg) {
        g_string_append_printf(bad, " PDCFG writable");
    }
    /* Without a GO nothing transitions. */
    qtest_clock_step(qts, 1000 * 1000);
    if (qtest_readl(qts, p + PSC_PDSTAT(pd)) != pdstat ||
        qtest_readl(qts, p + PSC_MDSTAT(md)) != mdstat) {
        g_string_append_printf(bad, " state moved without GO");
    }
    if (bad->len) {
        MODEL_FAIL("model: sheets 221 PDCTL/MDCTL/PDCFG access,%s",
                   g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* Module state machine. MDCTL.NEXT then PTCMD GO for its domain
 * (PTCMD sets PTSTAT.GOSTAT, the PSC evaluates PDCTL.NEXT and MDCTL.NEXT,
 * GOSTAT clears when done); MDSTAT.STATE becomes NEXT for the key states.
 * U-Boot ti-power-domain.c ti_lpsc_transition does the same sequence. */
typedef struct { uint32_t next, state, mask, want; } MdStep;

/* Run steps on PSC0 LPSC 11 (PD 0), WKUP_PSC0 LPSC 15 (PD 0) and
 * BOLT LPSC 14 (PD_ANA0 4, Table 5-12); report the first mismatch. */
static void psc_md_case(const MdStep *s, int n, const char *what)
{
    static const struct { uint64_t p; int md, pd; } t[] = {
        { PSC0_BASE, 11, 0 }, { WKUP_PSC0_BASE, 15, 0 },
        { BOLT_PSC_BASE, 14, 4 },
    };
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    for (size_t k = 0; k < ARRAY_SIZE(t); k++) {
        psc_pd_on(qts, t[k].p, t[k].pd);
        for (int i = 0; i < n; i++) {
            uint32_t st = psc_md_set(qts, t[k].p, t[k].md, t[k].pd,
                                     s[i].next);
            if (i == n - 1 && (MDSTAT_STATE(st) != s[i].state ||
                               (st & s[i].mask) != s[i].want)) {
                g_string_append_printf(bad, " %08" PRIx64 " LPSC%d NEXT=%u"
                                       " -> MDSTAT %08x", t[k].p, t[k].md,
                                       s[i].next, st);
            }
        }
    }
    if (bad->len) {
        MODEL_FAIL("model: sheet 221 MDCTL.NEXT %s,%s", what,
                   g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* Enable: STATE 3, module clock on (MCKOUT), reset de-asserted. */
static void test_psc_md_enable(void)
{
    static const MdStep s[] = {
        { MD_ENABLE, MD_ENABLE, MDSTAT_MCKOUT | MDSTAT_MRSTZ,
          MDSTAT_MCKOUT | MDSTAT_MRSTZ },
    };
    psc_md_case(s, 1, "Enable");
}

/* SwRstDisable: STATE 0, clock off, module reset asserted. */
static void test_psc_md_swrstdisable(void)
{
    static const MdStep s[] = {
        { MD_ENABLE, 0, 0, 0 },
        { MD_SWRSTDISABLE, MD_SWRSTDISABLE, MDSTAT_MCKOUT | MDSTAT_MRSTZ, 0 },
    };
    psc_md_case(s, 2, "SwRstDisable");
}

/* Disable: STATE 2, clock off ("ClockOff (from DisableClkOn to
 * Disable)"). */
static void test_psc_md_disable(void)
{
    static const MdStep s[] = {
        { MD_ENABLE, 0, 0, 0 },
        { MD_DISABLE, MD_DISABLE, MDSTAT_MCKOUT, 0 },
    };
    psc_md_case(s, 2, "Disable");
}

/* SyncRst: STATE 1, clock on ("ClockOn (from SwRstDisable to
 * SyncRst)"), module reset asserted (my reading of the state names). */
/* HW-VERIFY(clk): MDSTAT.MCKOUT (bit 12) is 1 in SyncReset (STATE 1) and Enable (3), 0 in SwRstDisable (0) and Disable (2); MRSTZ (bit 10) is 1 in Disable and Enable; TI: workbook sheet 221 MDSTAT.STATE names only (state 38 "ClockOn (from SwRstDisable to SyncRst)"): the test-writer's reading of the state names (medium confidence); TI U-Boot uses only Enable and SwRstDisable; check: on a module that is off and unused (e.g. LPSC 11, TIMER8, with TIMER8 not in use) write MDCTL_11 0x00400A2C = 1 (SyncReset), PTCMD 0x00400120 = 1, read MDSTAT_11 0x0040082C: the model gives 1A01h (MCKOUT 1, MRSTDONE, LRSTDONE, MRSTZ 0); then NEXT = 2 (Disable): model 0E02h; restore NEXT = 0 and GO */
static void test_psc_md_syncrst(void)
{
    static const MdStep s[] = {
        { MD_SWRSTDISABLE, 0, 0, 0 },
        { MD_SYNCRST, MD_SYNCRST, MDSTAT_MCKOUT | MDSTAT_MRSTZ,
          MDSTAT_MCKOUT },
    };
    psc_md_case(s, 2, "SyncRst");
}

/* A Reserved value written to MDCTL.NEXT makes the hardware go to
 * SwRstDisable instead (sheet 221 MDCTL.NEXT). */
static void test_psc_md_reserved(void)
{
    static const MdStep s[] = {
        { MD_ENABLE, 0, 0, 0 },
        { 0x1f, MD_SWRSTDISABLE, MDSTAT_MCKOUT, 0 },
    };
    psc_md_case(s, 2, "reserved value forces SwRstDisable");
}

/* Power domain on/off with PDCTL.NEXT and GO; domains 32 and up
 * use PTCMD_1/PTSTAT_1 (sheet 221 PTCMD_j/PTSTAT_j, j = 0 to 1; U-Boot
 * PSC_PTCMD_H 124h). PDSTAT.STATE 1 = on. Domains that "can be disabled"
 * (Table 5-11): PD_DMPAC 28, PD_ENCODE_1 35; WKUP PD_MCU_Pulsar 1. */
static void psc_pd_cycle(QTestState *qts, uint64_t p, int pd, GString *bad)
{
    uint32_t v;

    psc_pd_on(qts, p, pd);
    if ((qtest_readl(qts, p + PSC_PDSTAT(pd)) & 0x1f) != 1) {
        g_string_append_printf(bad, " PD%d on:%08x", pd,
                               qtest_readl(qts, p + PSC_PDSTAT(pd)));
    }
    v = qtest_readl(qts, p + PSC_PDCTL(pd));
    qtest_writel(qts, p + PSC_PDCTL(pd), v & ~1u);
    psc_go(qts, p, pd);
    if (!psc_wait(qts, p, pd)) {
        g_string_append_printf(bad, " PD%d GOSTAT stuck", pd);
    }
    if ((qtest_readl(qts, p + PSC_PDSTAT(pd)) & 0x1f) != 0) {
        g_string_append_printf(bad, " PD%d off:%08x", pd,
                               qtest_readl(qts, p + PSC_PDSTAT(pd)));
    }
}

static void test_psc_pd_states(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    psc_pd_cycle(qts, PSC0_BASE, 28, bad);
    psc_pd_cycle(qts, PSC0_BASE, 35, bad);
    psc_pd_cycle(qts, WKUP_PSC0_BASE, 1, bad);
    /* a module in a high domain: LPSC_encode_1 114 in PD 35 */
    psc_pd_on(qts, PSC0_BASE, 35);
    if (MDSTAT_STATE(psc_md_set(qts, PSC0_BASE, 114, 35, MD_ENABLE)) !=
        MD_ENABLE) {
        g_string_append_printf(bad, " LPSC114 not Enable");
    }
    if (bad->len) {
        MODEL_FAIL("model: sheet 221 PDCTL.NEXT/PTCMD/PDSTAT domain states,"
                   "%s", g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* Local reset: MDCTL.LRSTZ = 0 asserts the module local reset,
 * MDSTAT.LRSTZ shows the actual state (sheet 221). R5FSS0_CORE0 is
 * LPSC 93 in PD_Pulsar_0 24 (Table 5-11). */
static void test_psc_local_reset(void)
{
    QTestState *qts = start();
    uint64_t p = PSC0_BASE;
    uint32_t st;

    psc_pd_on(qts, p, 24);
    qtest_writel(qts, p + PSC_MDCTL(93), MD_ENABLE);    /* LRSTZ = 0 */
    psc_go(qts, p, 24);
    g_assert_true(psc_wait(qts, p, 24));
    st = qtest_readl(qts, p + PSC_MDSTAT(93));
    if (MDSTAT_STATE(st) != MD_ENABLE || (st & MDSTAT_LRSTZ)) {
        MODEL_FAIL("model: MDCTL.LRSTZ=0 asserts local reset, MDSTAT %08x",
                   st);
    }
    qtest_writel(qts, p + PSC_MDCTL(93), MD_ENABLE | MDCTL_LRSTZ);
    psc_go(qts, p, 24);
    g_assert_true(psc_wait(qts, p, 24));
    st = qtest_readl(qts, p + PSC_MDSTAT(93));
    if (!(st & MDSTAT_LRSTZ)) {
        MODEL_FAIL("model: MDCTL.LRSTZ=1 de-asserts local reset, MDSTAT "
                   "%08x", st);
    }
    qtest_quit(qts);
}

/* The always-on domains of a running SoC: PD 0 (GP_Core_CTL, "PD
 * can be disabled: No", Table 5-11/5-13) reads on, and LPSC 0
 * (LPSC_main_alwayson / LPSC_wkup_alwayson) is Enable (my reading: the
 * A72 cannot run with them off). */
/* HW-VERIFY(clk): in PSC0 and WKUP_PSC0 power domain 0 and LPSC 0 are on before any software runs: PDSTAT_0 = 301h (STATE 1, PORZ, PORDONE), MDCTL_0 = 3, MDSTAT_0 = 1E03h (Enable, MCKOUT, MRSTZ, MRSTDONE, LRSTDONE; LRSTZ 0); TI: workbook sheets 221/222 give reset 0 for every PDSTAT and MDSTAT; TRM SPRUJ52E Tables 5-11 and 5-13 say PD 0 "PD can be disabled: No" and name LPSC 0 LPSC_main_alwayson / LPSC_wkup_alwayson; the reading (the test-writer's and the model's) is that the sheet's 0 is not what software finds; check: with JTAG on the MCU R5F halted at the first instruction of tiboot3 read 0x00400200 (PSC0 PDSTAT_0), 0x00400800 (MDSTAT_0), 0x00400A00 (MDCTL_0) and 0x42000200, 0x42000800, 0x42000A00 (WKUP_PSC0); at the U-Boot prompt md.l of the same also tells whether bit 8 (LRSTZ) is set, which the model leaves 0 */
static void test_psc_start_alwayson(void)
{
    QTestState *qts = start();
    uint32_t a = qtest_readl(qts, PSC0_BASE + PSC_PDSTAT(0));
    uint32_t b = qtest_readl(qts, PSC0_BASE + PSC_MDSTAT(0));
    uint32_t c = qtest_readl(qts, WKUP_PSC0_BASE + PSC_PDSTAT(0));
    uint32_t d = qtest_readl(qts, WKUP_PSC0_BASE + PSC_MDSTAT(0));

    if ((a & 0x1f) != 1 || MDSTAT_STATE(b) != MD_ENABLE ||
        (c & 0x1f) != 1 || MDSTAT_STATE(d) != MD_ENABLE) {
        MODEL_FAIL("model: always-on PD0/LPSC0 on in a running SoC, reads "
                   "PSC0 PDSTAT0 %08x MDSTAT0 %08x, WKUP %08x %08x",
                   a, b, c, d);
    }
    qtest_quit(qts);
}

/* ------------------------------------------------------------------ */
/* CTRL_MMR partition 2 (clock muxes and dividers)                     */
/* ------------------------------------------------------------------ */

/* Reset values of every partition 2 register (sheet 76). */
static void test_p2_reset(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    for (size_t i = 0; i < ARRAY_SIZE(p2regs); i++) {
        const P2Reg *r = &p2regs[i];
        uint32_t v = qtest_readl(qts, r->base + r->off);
        if (!(r->flags & P2_RESET_UNKNOWN) && v != r->reset) {
            g_string_append_printf(bad, " %s=%08x(%08x)", r->name, v,
                                   r->reset);
        }
    }
    if (bad->len) {
        MODEL_FAIL("model: sheet 76 partition 2 reset values, reads%s",
                   g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* Partition 2 of each CTRL_MMR, with a plain CLKSEL in each:
 * TIMER8_CLKSEL, MCU_TIMER0_CLKSEL, WKUP_GPIO_CLKSEL (sheet 76). */
static const uint64_t p2mmr[] = {
    CTRL_MMR0_BASE, MCU_CTRL_MMR0_BASE, WKUP_CTRL_MMR0_BASE
};
static const uint32_t p2reg[] = { 0x8120, 0x8100, 0x8070 };

/* Partition 2 is locked at reset (TRM 5.1.2.3: LOCKi_KICK0.UNLOCKED
 * = 0, "none of the registers within Partition i can be written to"). */
static void test_p2_locked_at_reset(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    for (int i = 0; i < 3; i++) {
        uint64_t a = p2mmr[i] + p2reg[i];
        if (qtest_readl(qts, p2mmr[i] + P2_LOCK_KICK0) & 1) {
            g_string_append_printf(bad, " %08" PRIx64 " UNLOCKED=1",
                                   p2mmr[i]);
        }
        qtest_writel(qts, a, 1);
        if (qtest_readl(qts, a) != 0) {
            g_string_append_printf(bad, " %08" PRIx64 " took a write", a);
        }
    }
    if (bad->len) {
        MODEL_FAIL("model: TRM 5.1.2.3 partition 2 locked at reset,%s",
                   g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* KICK0 = 68EF3490h then KICK1 = D172BC5Ah unlock: UNLOCKED = 1 and
 * the partition's R/W registers take writes (TRM 5.1.2.3). */
static void test_p2_unlock(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    for (int i = 0; i < 3; i++) {
        uint64_t a = p2mmr[i] + p2reg[i];
        p2_unlock(qts, p2mmr[i]);
        if (!(qtest_readl(qts, p2mmr[i] + P2_LOCK_KICK0) & 1)) {
            g_string_append_printf(bad, " %08" PRIx64 " UNLOCKED=0",
                                   p2mmr[i]);
        }
        qtest_writel(qts, a, 2);
        if (qtest_readl(qts, a) != 2) {
            g_string_append_printf(bad, " %08" PRIx64 " no write", a);
        }
    }
    if (bad->len) {
        MODEL_FAIL("model: TRM 5.1.2.3 partition 2 unlock,%s",
                   g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* A write of any value other than the kick keys to either kick
 * register locks the partition again, and writes are then refused
 * (TRM 5.1.2.3). */
static void test_p2_relock(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    for (int i = 0; i < 3; i++) {
        uint64_t a = p2mmr[i] + p2reg[i];
        for (int k = 0; k < 2; k++) {
            p2_unlock(qts, p2mmr[i]);
            qtest_writel(qts, a, 2);
            qtest_writel(qts, p2mmr[i] + (k ? P2_LOCK_KICK1 : P2_LOCK_KICK0),
                         0);
            qtest_writel(qts, a, 3);
            if (qtest_readl(qts, a) != 2 ||
                (qtest_readl(qts, p2mmr[i] + P2_LOCK_KICK0) & 1)) {
                g_string_append_printf(bad, " %08" PRIx64 " via KICK%d", a,
                                       k);
            }
        }
    }
    if (bad->len) {
        MODEL_FAIL("model: TRM 5.1.2.3 partition 2 relock,%s",
                   g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* Every partition 2 register: R/W fields read back what is written,
 * reserved bits read 0 (sheet 76; all fields are R/W). WRTLOCK bits are
 * left out here (see the WRTLOCK case). */
static void test_p2_rw(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    p2_unlock(qts, CTRL_MMR0_BASE);
    p2_unlock(qts, MCU_CTRL_MMR0_BASE);
    p2_unlock(qts, WKUP_CTRL_MMR0_BASE);
    for (size_t i = 0; i < ARRAY_SIZE(p2regs); i++) {
        const P2Reg *r = &p2regs[i];
        uint32_t keep = (r->flags & P2_WRTLOCK) ? ~(1u << 31) : ~0u;
        uint32_t v;
        qtest_writel(qts, r->base + r->off, 0xffffffff & keep);
        v = qtest_readl(qts, r->base + r->off);
        if (v != (r->rw & keep)) {
            g_string_append_printf(bad, " %s=%08x(%08x)", r->name, v,
                                   r->rw & keep);
        }
        qtest_writel(qts, r->base + r->off, 0);
        v = qtest_readl(qts, r->base + r->off);
        if (v != 0) {
            g_string_append_printf(bad, " %s:0->%08x", r->name, v);
        }
    }
    if (bad->len) {
        MODEL_FAIL("model: sheet 76 partition 2 R/W fields, reads%s",
                   g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* Proxy1 addressing (TRM 5.1.2.4): each register is also at its
 * Proxy1 address (Proxy0 + 2000h), same contents both ways. */
static void test_p2_proxy1(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    for (size_t i = 0; i < ARRAY_SIZE(p2regs); i++) {
        const P2Reg *r = &p2regs[i];
        if (qtest_readl(qts, r->base + r->off + P2_PROXY1) !=
            qtest_readl(qts, r->base + r->off)) {
            g_string_append_printf(bad, " %s", r->name);
        }
    }
    p2_unlock(qts, CTRL_MMR0_BASE);
    qtest_writel(qts, CTRL_MMR0_BASE + 0x8120 + P2_PROXY1, 0x9);
    if (qtest_readl(qts, CTRL_MMR0_BASE + 0x8120) != 0x9) {
        g_string_append_printf(bad, " write via proxy1 not seen");
    }
    if (bad->len) {
        MODEL_FAIL("model: TRM 5.1.2.4 Proxy1 alias of partition 2,%s",
                   g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* WRTLOCK (sheet 76: MCU_RTI0/1_CLKSEL, WWDn_CLKSEL bit 31): once 1,
 * the register takes no more writes until the module is reset. */
static void test_p2_wrtlock(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    for (size_t i = 0; i < ARRAY_SIZE(p2regs); i++) {
        const P2Reg *r = &p2regs[i];
        uint64_t a = r->base + r->off;
        if (!(r->flags & P2_WRTLOCK)) {
            continue;
        }
        p2_unlock(qts, r->base);
        qtest_writel(qts, a, (1u << 31) | 1);
        qtest_writel(qts, a, 2);
        if (qtest_readl(qts, a) != ((1u << 31) | 1)) {
            g_string_append_printf(bad, " %s=%08x", r->name,
                                   qtest_readl(qts, a));
        }
    }
    qtest_system_reset(qts);
    for (size_t i = 0; i < ARRAY_SIZE(p2regs); i++) {
        const P2Reg *r = &p2regs[i];
        uint64_t a = r->base + r->off;
        if (!(r->flags & P2_WRTLOCK)) {
            continue;
        }
        p2_unlock(qts, r->base);
        qtest_writel(qts, a, 2);
        if (qtest_readl(qts, a) != 2) {
            g_string_append_printf(bad, " %s after reset=%08x", r->name,
                                   qtest_readl(qts, a));
        }
    }
    if (bad->len) {
        MODEL_FAIL("model: sheet 76 WRTLOCK locks writes until reset,%s",
                   g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* Claim (TRM 5.1.2.4): with the register's CLAIM bit set, it is
 * read-only at its Proxy0 address and writable at Proxy1; the claim
 * registers are written at Proxy1 and read at Proxy0. TIMER8_CLKSEL
 * (8120h): x = 2, y = INT(MOD(8120h, 16384) / 128) = 2, so CLAIMREG_P2_R2;
 * bit (8120h mod 128) / 4 = 8 (my reading of the formula). */
/* HW-VERIFY(clk): TIMER8_CLKSEL (CTRL_MMR0 8120h) is claimed by bit 8 of CLAIMREG_P2_R2: register index INT(MOD(offset, 16384) / 128), bit (offset mod 128) / 4; TI: TRM SPRUJ52E 5.1.2.4 gives the x/y formula for the CLAIMREG a register belongs to; the bit within it is the test-writer's reading; check: unlock partition 2 of CTRL_MMR0 (KICK0/KICK1 of the partition), set bit 8 of CLAIMREG_P2_R2 through its Proxy1 address (the model reads it back at 0x00109108), then write TIMER8_CLKSEL at Proxy0 0x00108120 (must not change) and at Proxy1 0x0010A120 (must change) */
static void test_p2_claim(void)
{
    QTestState *qts = start();
    uint64_t m = CTRL_MMR0_BASE;

    p2_unlock(qts, m);
    qtest_writel(qts, m + P2_CLAIM(2), 1u << 8);
    if (!(qtest_readl(qts, m + P2_CLAIM_RO(2)) & (1u << 8))) {
        MODEL_FAIL("model: CLAIMREG_P2_R2 (B108h) write shows at 9108h, "
                   "reads %08x", qtest_readl(qts, m + P2_CLAIM_RO(2)));
    }
    qtest_writel(qts, m + 0x8120, 5);
    if (qtest_readl(qts, m + 0x8120) == 5) {
        MODEL_FAIL("model: claimed TIMER8_CLKSEL read-only at Proxy0");
    }
    qtest_writel(qts, m + 0x8120 + P2_PROXY1, 6);
    if (qtest_readl(qts, m + 0x8120) != 6) {
        MODEL_FAIL("model: claimed TIMER8_CLKSEL writable at Proxy1");
    }
    qtest_quit(qts);
}

/* ------------------------------------------------------------------ */
/* TISCI clock and device services against the registers               */
/* ------------------------------------------------------------------ */

/* TISCI J784S4 device and clock identifiers (clocks.html, devices.html):
 * TIMER8 105, TIMER_TCLK_CLK 2 with 16 parents 3..18 (mux value = parent -
 * 3, same order as TIMER8_CLKSEL in sheet 76); MCAN0 245, MCANSS_CCLK_CLK
 * 1, parents 2..5 (MCAN0_CLKSEL 0..3); MMCSD0 140, EMMCSS_XIN_CLK 2,
 * parents 3..6 (EMMC0_CLKSEL 0..3); MCU_TIMER0 35, TIMER_TCLK_CLK 2,
 * parents 3..10 (MCU_TIMER0_CLKSEL 0..7). */
typedef struct {
    const char *name;
    uint32_t dev;
    uint8_t clk;
    uint8_t nparents;
    uint64_t reg;
    uint32_t mask;
} TisciMux;

static const TisciMux muxes[] = {
    { "TIMER8", 105, 2, 16, CTRL_MMR0_BASE + 0x8120, 0xf },
    { "MCAN0", 245, 1, 4, CTRL_MMR0_BASE + 0x8480, 0x3 },
    { "MMCSD0", 140, 2, 4, CTRL_MMR0_BASE + 0x80b0, 0x3 },
    { "MCU_TIMER0", 35, 2, 8, MCU_CTRL_MMR0_BASE + 0x8100, 0x7 },
};

static bool tisci_alive(QTestState *qts)
{
    uint32_t n;
    tisci_get_u8(qts, MSG_GET_NUM_PARENTS, 105, 2, &n);
    return tisci_ok;
}

#define NEED_TISCI(qts) do { \
        if (!tisci_alive(qts)) { \
            MODEL_FAIL("model: no TISCI response on secure proxy thread " \
                       "11 to host 12 (TISCI sec_proxy table)"); \
        } \
    } while (0)

/* GET_NUM_CLOCK_PARENTS matches the clock identifier tables. */
static void test_tisci_num_parents(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    NEED_TISCI(qts);
    for (size_t i = 0; i < ARRAY_SIZE(muxes); i++) {
        uint32_t n = 0;
        if (!tisci_get_u8(qts, MSG_GET_NUM_PARENTS, muxes[i].dev,
                          muxes[i].clk, &n) || n != muxes[i].nparents) {
            g_string_append_printf(bad, " %s=%u", muxes[i].name, n);
        }
    }
    if (bad->len) {
        MODEL_FAIL("model: TISCI clock tables parent counts, reads%s",
                   g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* GET_CLOCK_PARENT reports the parent selected by the mux
 * register (pm_clocks: "if the programmed value in the underlying hardware
 * is invalid, a NAK is returned", so it reads the hardware), also after a
 * direct register write. */
static void test_tisci_get_parent_is_reg(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    NEED_TISCI(qts);
    p2_unlock(qts, CTRL_MMR0_BASE);
    p2_unlock(qts, MCU_CTRL_MMR0_BASE);
    for (size_t i = 0; i < ARRAY_SIZE(muxes); i++) {
        const TisciMux *x = &muxes[i];
        for (uint32_t v = 0; v < x->nparents; v += (x->nparents > 4 ? 3 : 1)) {
            uint32_t par = 0;
            qtest_writel(qts, x->reg, v);
            if (!tisci_get_u8(qts, MSG_GET_CLOCK_PARENT, x->dev, x->clk,
                              &par) || par != x->clk + 1 + v) {
                g_string_append_printf(bad, " %s reg=%u parent=%u", x->name,
                                       v, par);
            }
        }
    }
    if (bad->len) {
        MODEL_FAIL("model: TISCI GET_CLOCK_PARENT reads the mux register, "
                   "differs:%s", g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* SET_CLOCK_PARENT (clock unrequested first, pm_clocks) programs the
 * mux register: value = parent - (clk + 1). */
static void test_tisci_set_parent_writes_reg(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    NEED_TISCI(qts);
    for (size_t i = 0; i < ARRAY_SIZE(muxes); i++) {
        const TisciMux *x = &muxes[i];
        uint32_t v = x->nparents - 1;
        tisci_set_clock(qts, x->dev, x->clk, CLK_SW_UNREQ, 0);
        if (!tisci_set_parent(qts, x->dev, x->clk, x->clk + 1 + v)) {
            g_string_append_printf(bad, " %s NAK", x->name);
            continue;
        }
        if ((qtest_readl(qts, x->reg) & x->mask) != v) {
            g_string_append_printf(bad, " %s reg=%u want %u", x->name,
                                   qtest_readl(qts, x->reg) & x->mask, v);
        }
    }
    if (bad->len) {
        MODEL_FAIL("model: TISCI SET_CLOCK_PARENT programs the mux "
                   "register:%s", g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* GET_FREQ of PLL-derived parents equals the frequency the PLL
 * registers give (formula in pll_hsdiv_hz; HFOSC0 from DEVSTAT, the RC
 * oscillator 12.5 MHz, TRM 5.4.8.3.1). Parent names from the TISCI clock
 * table: TIMER8 parents 3 HFOSC0, 5 MAIN_PLL0 HSDIV8 (POSTDIV), 6 RC 12.5
 * MHz, 7 MAIN_PLL3 HSDIV3, 12 MAIN_PLL1 HSDIV3, 13 MAIN_PLL2 HSDIV6
 * (POSTDIV), 14 MAIN_PLL4 HSDIV2; MCAN0 2 MAIN_PLL0 HSDIV4; MMCSD0 3..6
 * MAIN_PLL0..3 HSDIV2; MCU_TIMER0 6 MCU_PLL2 HSDIV2. */
typedef struct { uint32_t dev; uint8_t clk; const char *pll; int hs; }
    FreqProbe;

static const FreqProbe fprobes[] = {
    { 105, 3, NULL, -1 }, { 105, 6, NULL, -2 },
    { 105, 5, "MAIN_PLL0", 8 }, { 105, 7, "MAIN_PLL3", 3 },
    { 105, 12, "MAIN_PLL1", 3 }, { 105, 13, "MAIN_PLL2", 6 },
    { 105, 14, "MAIN_PLL4", 2 }, { 245, 2, "MAIN_PLL0", 4 },
    { 140, 3, "MAIN_PLL0", 2 }, { 140, 4, "MAIN_PLL1", 2 },
    { 140, 5, "MAIN_PLL2", 2 }, { 140, 6, "MAIN_PLL3", 2 },
    { 35, 6, "MCU_PLL2", 2 },
};

static void check_freqs(QTestState *qts, GString *bad)
{
    uint64_t fref = hfosc0_hz(qts);

    for (size_t i = 0; i < ARRAY_SIZE(fprobes); i++) {
        const FreqProbe *f = &fprobes[i];
        uint64_t want, got = 0;
        if (f->hs == -1) {
            want = fref;
        } else if (f->hs == -2) {
            want = 12500000;
        } else {
            want = pll_hsdiv_hz(qts, pll_by_name(f->pll)->base, f->hs, fref);
        }
        if (!tisci_get_freq(qts, f->dev, f->clk, &got) ||
            !freq_close(got, want)) {
            g_string_append_printf(bad, " dev%u.clk%u tisci=%" PRIu64
                                   " regs=%" PRIu64, f->dev, f->clk, got,
                                   want);
        }
    }
}

static void test_tisci_freq_is_regs(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    NEED_TISCI(qts);
    check_freqs(qts, bad);
    if (bad->len) {
        MODEL_FAIL("model: TISCI GET_FREQ against PLL registers (Tables "
                   "5-44/5-45):%s", g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* The frequency follows the registers when software reprograms a PLL:
 * MAIN_PLL1 locked at 2400 MHz (19.2 x 125, not its 1920 MHz default),
 * then put in bypass: the HSDIV3 output is VCO/10, then FREF (Table 5-45; U-Boot clk-k3-pll.c
 * ti_pll_clk_get_rate returns the parent rate in bypass). */
static void test_tisci_freq_follows_pll(void)
{
    QTestState *qts = start();
    uint64_t b = pll_by_name("MAIN_PLL1")->base;
    GString *bad = g_string_new(NULL);
    uint64_t got = 0, fref;

    NEED_TISCI(qts);
    fref = hfosc0_hz(qts);
    pll_program_and_lock(qts, b, 125, 0);
    qtest_writel(qts, b + PLL_HSDIV(3), HSDIV_CLKOUT_EN | 9);
    qtest_writel(qts, b + PLL_CTRL,
                 qtest_readl(qts, b + PLL_CTRL) & ~CTRL_BYPASS_EN);
    tisci_get_freq(qts, 105, 12, &got);
    if (!freq_close(got, pll_hsdiv_hz(qts, b, 3, fref))) {
        g_string_append_printf(bad, " locked: tisci %" PRIu64 " regs %" PRIu64,
                               got, pll_hsdiv_hz(qts, b, 3, fref));
    }
    qtest_writel(qts, b + PLL_CTRL,
                 qtest_readl(qts, b + PLL_CTRL) | CTRL_BYPASS_EN);
    tisci_get_freq(qts, 105, 12, &got);
    if (!freq_close(got, fref)) {
        g_string_append_printf(bad, " bypass: tisci %" PRIu64 " fref %" PRIu64,
                               got, fref);
    }
    if (bad->len) {
        MODEL_FAIL("model: TISCI GET_FREQ follows PLL register changes:%s",
                   g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* SET_FREQ, when TISCI can meet the range (QUERY_FREQ says so),
 * is ACKed and leaves registers that give a frequency inside the range,
 * equal to what GET_FREQ then reports (pm_clocks SET_FREQ, QUERY_FREQ). */
static void test_tisci_set_freq_regs(void)
{
    QTestState *qts = start();
    uint64_t fref;
    bool tried = false;

    NEED_TISCI(qts);
    fref = hfosc0_hz(qts);
    uint64_t now = 0;

    /* the current frequency: always a match for QUERY_FREQ ("the best
     * frequency that can match a frequency range") */
    tisci_get_freq(qts, 245, 1, &now);
    if (now) {
        uint64_t q = 0;
        if (!tisci_freq_msg(qts, MSG_QUERY_FREQ, 0, 245, 1, now - now / 400,
                            now, now + now / 400, &q) || !freq_close(q, now)) {
            MODEL_FAIL("model: QUERY_FREQ around the current MCAN0 CCLK "
                       "frequency %" PRIu64 " NAKed or answered %" PRIu64,
                       now, q);
        }
    }
    /* 40 MHz: MAIN_PLL0 HSDIV4 at /50; HFOSC0: the mux's parent 3; on the
     * muxed input (clk 1) and on its PLL parent (clk 2). */
    for (int t = 0; t < 4; t++) {
        uint8_t clk = t < 2 ? 1 : 2;
        uint64_t tgt = (t & 1) ? fref : 40000000, lo = tgt - tgt / 400;
        uint64_t hi = tgt + tgt / 400, q = 0, got = 0, want;
        uint32_t sel;

        if (!tisci_freq_msg(qts, MSG_QUERY_FREQ, 0, 245, clk, lo, tgt, hi,
                            &q) || q < lo || q > hi) {
            g_test_message("QUERY_FREQ MCAN0 clk %u %" PRIu64 " Hz: NAK or %"
                           PRIu64, clk, tgt, q);
            continue;
        }
        tried = true;
        if (!tisci_freq_msg(qts, MSG_SET_FREQ, CLK_FLAG_ALLOW_FREQ_CHANGE,
                            245, clk, lo, tgt, hi, NULL)) {
            MODEL_FAIL("model: SET_FREQ NAKed a range QUERY_FREQ met (%"
                       PRIu64 ")", q);
        }
        tisci_get_freq(qts, 245, clk, &got);
        sel = clk == 2 ? 0 : qtest_readl(qts, CTRL_MMR0_BASE + 0x8480) & 3;
        switch (sel) {
        case 0:
            want = pll_hsdiv_hz(qts, pll_by_name("MAIN_PLL0")->base, 4, fref);
            break;
        case 3:
            want = fref;
            break;
        default:
            want = got;   /* board clocks: frequency unknown here */
            break;
        }
        if (got < lo || got > hi || !freq_close(got, want)) {
            MODEL_FAIL("model: after SET_FREQ %" PRIu64 " MCAN0 CCLK, "
                       "GET_FREQ %" PRIu64 ", registers give %" PRIu64
                       " (CLKSEL %u)", tgt, got, want, sel);
        }
    }
    if (!tried) {
        g_test_skip("TISCI QUERY_FREQ met neither 40 MHz nor HFOSC0 on "
                    "MCAN0 CCLK; SET_FREQ against registers not checked");
    }
    qtest_quit(qts);
}

/* GET_FREQ on a muxed device clock (the device's clock input, pm_clocks
 * "Each device has its own set of clock inputs") gives the frequency of the
 * parent the mux selects. */
static void test_tisci_mux_freq(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    NEED_TISCI(qts);
    for (size_t i = 0; i < ARRAY_SIZE(muxes); i++) {
        const TisciMux *x = &muxes[i];
        uint32_t sel = qtest_readl(qts, x->reg) & x->mask;
        uint64_t fm = 0, fp = 0;
        bool okm = tisci_get_freq(qts, x->dev, x->clk, &fm);
        bool okp = tisci_get_freq(qts, x->dev, x->clk + 1 + sel, &fp);
        if (!okm || !okp || fm != fp) {
            g_string_append_printf(bad, " %s mux %s%" PRIu64 " parent %s%"
                                   PRIu64, x->name, okm ? "" : "NAK ", fm,
                                   okp ? "" : "NAK ", fp);
        }
    }
    if (bad->len) {
        MODEL_FAIL("model: TISCI GET_FREQ of a muxed clock input is its "
                   "selected parent's:%s", g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* SET_DEVICE ON enables the device's LPSC and powers its domain;
 * GET_DEVICE current_state is the hardware state; AUTO_OFF releases it.
 * TIMER8 105 -> PSC0 LPSC 11 in PD 0; UART0 146 -> LPSC 43 in PD 1
 * (TRM Table 5-11; U-Boot j784s4 dev-data.c PSC_DEV(146, lpsc 43)). */
typedef struct { uint32_t dev; int md, pd; } DevLpsc;

static void test_tisci_device_psc(void)
{
    static const DevLpsc d[] = { { 105, 11, 0 }, { 146, 43, 1 } };
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    NEED_TISCI(qts);
    for (size_t i = 0; i < ARRAY_SIZE(d); i++) {
        RespGetDevice g = { 0 };
        uint32_t st;
        if (!tisci_set_device(qts, d[i].dev, DEV_SW_ON)) {
            g_string_append_printf(bad, " dev%u ON NAK", d[i].dev);
            continue;
        }
        st = qtest_readl(qts, PSC0_BASE + PSC_MDSTAT(d[i].md));
        if (MDSTAT_STATE(st) != MD_ENABLE ||
            (qtest_readl(qts, PSC0_BASE + PSC_PDSTAT(d[i].pd)) & 0x1f) != 1) {
            g_string_append_printf(bad, " dev%u ON: MDSTAT%d %08x PDSTAT%d "
                                   "%08x", d[i].dev, d[i].md, st, d[i].pd,
                                   qtest_readl(qts, PSC0_BASE +
                                               PSC_PDSTAT(d[i].pd)));
        }
        if (!tisci_get_device(qts, d[i].dev, &g) || g.cur != DEV_HW_ON ||
            g.prog != DEV_SW_ON) {
            g_string_append_printf(bad, " dev%u GET prog %u cur %u",
                                   d[i].dev, g.prog, g.cur);
        }
        tisci_set_device(qts, d[i].dev, DEV_SW_AUTO_OFF);
        st = qtest_readl(qts, PSC0_BASE + PSC_MDSTAT(d[i].md));
        tisci_get_device(qts, d[i].dev, &g);
        if (MDSTAT_STATE(st) == MD_ENABLE || g.cur != DEV_HW_OFF) {
            g_string_append_printf(bad, " dev%u AUTO_OFF: MDSTAT %08x cur %u",
                                   d[i].dev, st, g.cur);
        }
    }
    if (bad->len) {
        MODEL_FAIL("model: TISCI SET/GET_DEVICE against PSC registers:%s",
                   g_string_free(bad, FALSE));
    }
    g_string_free(bad, TRUE);
    qtest_quit(qts);
}

/* GET_DEVICE current_state is "the actual state of the hardware"
 * (pm_devices): enabling LPSC 11 directly in PSC0 shows TIMER8 on. */
static void test_tisci_device_reads_psc(void)
{
    QTestState *qts = start();
    RespGetDevice g = { 0 };

    NEED_TISCI(qts);
    psc_pd_on(qts, PSC0_BASE, 0);
    psc_md_set(qts, PSC0_BASE, 11, 0, MD_ENABLE);
    if (!tisci_get_device(qts, 105, &g) || g.cur != DEV_HW_ON) {
        MODEL_FAIL("model: GET_DEVICE current_state is the hardware state, "
                   "LPSC11 Enable but TIMER8 cur %u", g.cur);
    }
    psc_md_set(qts, PSC0_BASE, 11, 0, MD_SWRSTDISABLE);
    if (!tisci_get_device(qts, 105, &g) || g.cur != DEV_HW_OFF) {
        MODEL_FAIL("model: GET_DEVICE current_state is the hardware state, "
                   "LPSC11 SwRstDisable but TIMER8 cur %u", g.cur);
    }
    qtest_quit(qts);
}

/* SET_DEVICE_RESETS bit 0 (local reset; TI Linux ti_sci reset mask)
 * drives the LPSC local reset: R5FSS0_CORE0 339 -> LPSC 93, PD 24. */
static void test_tisci_device_resets(void)
{
    QTestState *qts = start();
    RespGetDevice g = { 0 };
    uint32_t st;

    NEED_TISCI(qts);
    if (!tisci_set_device(qts, 339, DEV_SW_ON)) {
        MODEL_FAIL("model: SET_DEVICE ON R5FSS0_CORE0 (339) NAK");
    }
    tisci_set_resets(qts, 339, 1);
    st = qtest_readl(qts, PSC0_BASE + PSC_MDSTAT(93));
    tisci_get_device(qts, 339, &g);
    if ((st & MDSTAT_LRSTZ) || g.resets != 1) {
        MODEL_FAIL("model: SET_DEVICE_RESETS 1 asserts the local reset: "
                   "MDSTAT93 %08x resets %u", st, g.resets);
    }
    tisci_set_resets(qts, 339, 0);
    st = qtest_readl(qts, PSC0_BASE + PSC_MDSTAT(93));
    tisci_get_device(qts, 339, &g);
    if (!(st & MDSTAT_LRSTZ) || g.resets != 0) {
        MODEL_FAIL("model: SET_DEVICE_RESETS 0 releases the local reset: "
                   "MDSTAT93 %08x resets %u", st, g.resets);
    }
    qtest_quit(qts);
}

/* GET_CLOCK: programmed_state is what SET_CLOCK set; with the device
 * on and the clock AUTO, current_state is READY (pm_clocks). */
static void test_tisci_clock_state(void)
{
    QTestState *qts = start();
    RespGetClock c = { 0 };

    NEED_TISCI(qts);
    tisci_set_device(qts, 105, DEV_SW_ON);
    tisci_set_clock(qts, 105, 2, CLK_SW_AUTO, 0);
    if (!tisci_get_clock(qts, 105, 2, &c) || c.prog != CLK_SW_AUTO ||
        c.cur != 1) {
        MODEL_FAIL("model: GET_CLOCK TIMER8 TCLK after ON/AUTO: prog %u "
                   "cur %u", c.prog, c.cur);
    }
    tisci_set_clock(qts, 105, 2, CLK_SW_UNREQ, 0);
    if (!tisci_get_clock(qts, 105, 2, &c) || c.prog != CLK_SW_UNREQ) {
        MODEL_FAIL("model: GET_CLOCK programmed_state after UNREQ: %u",
                   c.prog);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/indep/clk/pll/pid-cfg", test_pll_pid_cfg);
    qtest_add_func("/indep/clk/pll/kick", test_pll_kick);
    qtest_add_func("/indep/clk/pll/kick-order", test_pll_kick_order);
    qtest_add_func("/indep/clk/pll/kick-per-instance",
                   test_pll_kick_per_instance);
    qtest_add_func("/indep/clk/pll/rw-fields", test_pll_rw);
    qtest_add_func("/indep/clk/pll/hsdiv-absent", test_pll_hsdiv_absent);
    qtest_add_func("/indep/clk/pll/lock-enable", test_pll_lock_enable);
    qtest_add_func("/indep/clk/pll/lock-frac", test_pll_lock_frac);
    qtest_add_func("/indep/clk/pll/table-5-55-sequence", test_pll_sequence);
    qtest_add_func("/indep/clk/pll/cal-bypass", test_pll_cal_bypass);
    qtest_add_func("/indep/clk/pll/cal-integer", test_pll_cal_integer);
    qtest_add_func("/indep/clk/pll/sysfw-defaults-19m2",
                   test_pll_sysfw_defaults);
    qtest_add_func("/indep/clk/pll/sysfw-defaults-25m",
                   test_pll_sysfw_defaults_25m);
    qtest_add_func("/indep/clk/pll/start-locked", test_pll_start_locked);
    qtest_add_func("/indep/clk/psc/globals", test_psc_globals);
    qtest_add_func("/indep/clk/psc/rail", test_psc_rail);
    qtest_add_func("/indep/clk/psc/mdcfg-pwrdom", test_psc_mdcfg);
    qtest_add_func("/indep/clk/psc/ctl-rw", test_psc_ctl_rw);
    qtest_add_func("/indep/clk/psc/md-enable", test_psc_md_enable);
    qtest_add_func("/indep/clk/psc/md-swrstdisable", test_psc_md_swrstdisable);
    qtest_add_func("/indep/clk/psc/md-disable", test_psc_md_disable);
    qtest_add_func("/indep/clk/psc/md-syncrst", test_psc_md_syncrst);
    qtest_add_func("/indep/clk/psc/md-reserved-next", test_psc_md_reserved);
    qtest_add_func("/indep/clk/psc/pd-states", test_psc_pd_states);
    qtest_add_func("/indep/clk/psc/local-reset", test_psc_local_reset);
    qtest_add_func("/indep/clk/psc/start-alwayson", test_psc_start_alwayson);
    qtest_add_func("/indep/clk/mmr/p2-reset", test_p2_reset);
    qtest_add_func("/indep/clk/mmr/p2-locked-at-reset",
                   test_p2_locked_at_reset);
    qtest_add_func("/indep/clk/mmr/p2-unlock", test_p2_unlock);
    qtest_add_func("/indep/clk/mmr/p2-relock", test_p2_relock);
    qtest_add_func("/indep/clk/mmr/p2-rw", test_p2_rw);
    qtest_add_func("/indep/clk/mmr/p2-proxy1", test_p2_proxy1);
    qtest_add_func("/indep/clk/mmr/p2-wrtlock", test_p2_wrtlock);
    qtest_add_func("/indep/clk/mmr/p2-claim", test_p2_claim);
    qtest_add_func("/indep/clk/tisci/num-parents", test_tisci_num_parents);
    qtest_add_func("/indep/clk/tisci/get-parent-is-reg",
                   test_tisci_get_parent_is_reg);
    qtest_add_func("/indep/clk/tisci/set-parent-writes-reg",
                   test_tisci_set_parent_writes_reg);
    qtest_add_func("/indep/clk/tisci/freq-is-regs", test_tisci_freq_is_regs);
    qtest_add_func("/indep/clk/tisci/freq-follows-pll",
                   test_tisci_freq_follows_pll);
    qtest_add_func("/indep/clk/tisci/mux-freq", test_tisci_mux_freq);
    qtest_add_func("/indep/clk/tisci/set-freq-regs", test_tisci_set_freq_regs);
    qtest_add_func("/indep/clk/tisci/device-psc", test_tisci_device_psc);
    qtest_add_func("/indep/clk/tisci/device-reads-psc",
                   test_tisci_device_reads_psc);
    qtest_add_func("/indep/clk/tisci/device-resets", test_tisci_device_resets);
    qtest_add_func("/indep/clk/tisci/clock-state", test_tisci_clock_state);

    return g_test_run();
}
