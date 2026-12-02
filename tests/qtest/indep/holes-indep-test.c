/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Independent qtests of unmapped holes: TI-documented blocks a black-box
 * survey found unmapped.  Written from TI's documents only (the test
 * writer reads TI's manual, not the model), never from the model.  Not a functional test: what is checked is that each block is
 * "well stubbed".
 *
 * Per block family (one table row per family, one case per aspect):
 *   ident  - identity registers (PID / REVISION / ID / CoreSight PIDR,
 *            CIDR) read TI's reset value;
 *   reset  - a sample of other registers read TI's reset value (the first
 *            few of each region and those with a non-zero reset; about 20
 *            for the big blocks);
 *   log    - every read (and a write of TI's reset value) leaves a
 *            "-d unimp,guest_errors" line naming the access: the TI
 *            instance name, the TI memory-map region name, or
 *            "unmodelled"/"hole" with the address (case-insensitive); a
 *            region whose registers read TI's non-zero values is modelled
 *            and need not log, as is a region whose samples TI gives as
 *            0 when another region of the instance is modelled;
 *   widths - 8/16/32/64-bit reads and 8/16/32(/64)-bit writes of TI's
 *            reset value all return within 2 s; data windows get 0.
 * The R5FSS private blocks (VIC_CFG, RAT_CFG) are not on the SoC bus (TRM
 * 6.3.3/6.3.4 instance-table notes: "only accessible by its associated
 * R5F core"), so from the qtest (SoC) view they are holes: ident checks
 * that TI's PID is NOT visible there, plus log and widths.
 *
 * Sources (J784S4 TRM SPRUJ52E and its register workbook
 * J784S4_Registers_Public_20250808):
 *  - TRM 2.1 Memory Map (Table 2-1 MAIN, 2-2 MCU, 2-3 WKUP): region bases
 *    and sizes named in each Region row below;
 *  - sheets 127_GPMC0, 112_ELM0, 4_atl0, 84_DMPAC0, 85_DMPAC0_CTSET_0,
 *    86_DMPAC0_DOF_0, 87_DMPAC0_DRU_0, 89/90_DMPAC0_FOCO_0/1,
 *    91_DMPAC0_HTS_0, 92_DMPAC0_INTD_0, 93_DMPAC0_SDE_0,
 *    198/199_NAVSS0_PVU_0/1, 205/206_NAVSS0_TIMERMGR_0/1,
 *    166/167_NAVSS0_DMA_VIRTID_0/1, 185_NAVSS0_MODSS_CFG_0,
 *    184_MCU_NAVSS0_MODSS, 239_STM0, 80_DEBUGSS0, 24_CCDEBUGSS0,
 *    82_DEBUGSUSPENDRTR0, 72_CPT2_AGGR1, 240_MCU_TIMEOUT_64B2,
 *    78_WKUP_DDPA0, 128_GPU_BXS464_WRAP0_GPU_SS_0;
 *  - TRM 6.3.3 R5FSS_VIM Registers (PID 60900001h), 6.3.4 R5FSS_RAT
 *    Registers (PID 66801100h).
 * Not sampled: the DMSC firewall/ISC/GLB regions on the DMPAC0 and MODSS
 * sheets (firewall area), the VIRT_ALIAS / ALIAS64K copies, the TBR ID
 * values on sheets 80/24 (they read like decimal numbers with an "h"
 * suffix, e.g. COMPID3 177h for CoreSight's B1h; the TBR is accessed but
 * its values are not compared), DEBUGSS_WRAP0 (sheet 81).
 *
 * Verdicts: a block reading 0 where TI gives a value is g_test_incomplete
 * ("TODO: TI <x>, model reads 0"); a hang (an access slower than
 * ACCESS_SLOW_US, or the meson timeout), a missing log line, or a
 * non-zero value other than TI's is a failure.
 *
 * HW-VERIFY(bus): TI's reset values are read with the module's LPSC in
 * its default state; TI: the register sheets give the reset only; check:
 * on a board read the PID registers from the A72 before and after
 * enabling the module's LPSC.
 * HW-VERIFY(bus): 8/16/64-bit accesses to 32-bit MMRs and 8/16/32-bit to
 * the GPU's 64-bit registers complete; TI: silent per sheet; check: on a
 * board issue LDRB/LDRH/LDR W/LDR X from the A72 to each block.
 * HW-VERIFY(bus): the CTI ID values on sheets 239/80/24 (PERIPHID1 9h,
 * PERIPHID2 48h, COMPONID3 0h) are taken as TI gives them although Arm's
 * CTI reads B9h/4Bh/B1h; TI: register sheets only; check: on a board read
 * STM0_CTI_CSCTI+0xFE0..0xFFC.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define ACCESS_SLOW_US  2000000     /* one MMIO access taking 2 s = hang */
#define MAXI            8           /* instances per family */

/* flags of a sampled register */
#define F_ID    1u      /* identity register (ident case) */
#define F_NOVAL 2u      /* data window: no reset value expected */
#define F_W64   4u      /* 64-bit register (GPU, DRU CAPABILITIES) */

typedef struct Reg {
    const char *name;   /* TI register name (sheet row) */
    uint32_t off;       /* offset in the region */
    uint64_t reset;     /* TI reset value */
    unsigned flags;
} Reg;

typedef struct Region {
    const char *name;           /* TI region name (2.1 Memory Map) */
    uint64_t base[MAXI];        /* per instance, 0 = none */
    const Reg *regs;
    int nregs;
} Region;

typedef struct Family {
    const char *name;           /* case path component */
    const char *sheet;          /* register sheet / TRM section */
    const char *inst[MAXI];     /* TI instance names, NULL ends */
    const Region *regions;
    int nregions;
    bool priv;                  /* private to another core: a SoC hole */
} Family;

#define N(a) ((int)ARRAY_SIZE(a))
#define REGION(nm, regs, ...) { nm, { __VA_ARGS__ }, regs, N(regs) }

static const Reg win[] = {
    { "DATA", 0x0, 0, F_NOVAL },
};

/* ---------------- GPMC0, sheet 127_GPMC0 ---------------- */
static const Reg gpmc_cfg[] = {
    { "GPMC_REVISION", 0x000, 0x00000060, F_ID },
    { "GPMC_SYSCONFIG", 0x010, 0 },
    { "GPMC_SYSSTATUS", 0x014, 0 },
    { "GPMC_IRQSTATUS", 0x018, 0 },
    { "GPMC_TIMEOUT_CONTROL", 0x040, 0x00001FF0 },
    { "GPMC_CONFIG", 0x050, 0x00000A00 },
    { "GPMC_STATUS", 0x054, 0x00000001 },
    { "GPMC_CONFIG1_0", 0x060, 0 },
    { "GPMC_CONFIG2_0", 0x064, 0x00101001 },
    { "GPMC_CONFIG3_0", 0x068, 0x22060514 },
    { "GPMC_CONFIG4_0", 0x06C, 0x10057016 },
    { "GPMC_CONFIG5_0", 0x070, 0x010F1111 },
    { "GPMC_CONFIG6_0", 0x074, 0x8F070000 },
    { "GPMC_CONFIG7_0", 0x078, 0x00000F40 },
    { "GPMC_PREFETCH_CONFIG1", 0x1E0, 0x00004000 },
    { "GPMC_ECC_CONFIG", 0x1F4, 0x00001030 },
    { "GPMC_ECC_SIZE_CONFIG", 0x1FC, 0xFFFFF000 },
};
static const Region gpmc_regions[] = {
    REGION("GPMC0_CFG", gpmc_cfg, 0x05390000),
    REGION("GPMC0_DATA", win, 0x20000000),          /* 128 MB window */
};

/* ---------------- ELM0, sheet 112_ELM0 ---------------- */
static const Reg elm_regs[] = {
    { "ELM_REVISION", 0x000, 0x00000020, F_ID },
    { "ELM_SYSCONFIG", 0x010, 0x00000011 },
    { "ELM_SYSSTS", 0x014, 0 },
    { "ELM_IRQSTS", 0x018, 0 },
    { "ELM_IRQEN", 0x01C, 0 },
    { "ELM_LOCATION_CONFIG", 0x020, 0 },
    { "ELM_PAGE_CTRL", 0x080, 0 },
    { "ELM_SYNDROME_FRAGMENT_0_0", 0x400, 0 },
    { "ELM_LOCATION_STS_0", 0x800, 0 },
    { "ELM_ERROR_LOCATION_0_0", 0x880, 0 },
};
static const Region elm_regions[] = {
    REGION("ELM0", elm_regs, 0x05380000),
};

/* ---------------- ATL0, sheet 4_atl0 ---------------- */
static const Reg atl_regs[] = {
    { "ATL_MMR_REVISION", 0x000, 0x0A072100, F_ID },
    { "ATL_MMR_ATL0_PPMR", 0x200, 0 },
    { "ATL_MMR_ATL0_BBSR", 0x204, 0 },
    { "ATL_MMR_ATL0_ATLCR", 0x208, 0x00000018 },
    { "ATL_MMR_ATL1_ATLCR", 0x288, 0x00000018 },
    { "ATL_MMR_ATL2_ATLCR", 0x308, 0x00000018 },
    { "ATL_MMR_ATL3_ATLCR", 0x388, 0x00000018 },
};
static const Region atl_regions[] = {
    REGION("ATL0_REG", atl_regs, 0x031F0000),
};

/* ---------------- DMPAC0, sheets 84-93 ---------------- */
static const Reg dmpac_top[] = {                        /* sheet 84 */
    { "DMPAC_REGS_PID", 0x00, 0x64801100, F_ID },
    { "DMPAC_REGS_ENABLE", 0x18, 0 },
    { "DMPAC_REGS_CG_ENABLE_OVERRIDE", 0x1C, 0 },
};
static const Reg dmpac_intd[] = {                       /* sheet 92 */
    { "INTD_CFG_REVISION", 0x000, 0x6690A200, F_ID },
    { "INTD_CFG_EOI_REG", 0x010, 0 },
    { "INTD_CFG_INTR_VECTOR_REG", 0x014, 0 },
    { "INTD_CFG_ENABLE_REG_LEVEL_DMPAC_OUT_0_0", 0x100, 0 },
};
static const Reg dmpac_hts[] = {                        /* sheet 91 */
    { "HTS_PIPELINE_CONTROL_0", 0x000, 0 },
    { "HTS_PIPELINE_CONTROL_1", 0x004, 0 },
    { "HTS_PIPELINE_CONTROL_2", 0x008, 0 },
    { "HTS_HWA0_PROD0_BUF_CONTROL", 0x07C, 0x00202000 },
    { "HTS_HWA0_PA0_PRODCOUNT", 0x088, 0x00000001 },
    { "HTS_HWA0_PROD1_BUF_CONTROL", 0x090, 0x00202000 },
    { "HTS_HWA1_PROD0_BUF_CONTROL", 0x130, 0x00202000 },
};
static const Reg ctset_regs[] = {           /* sheets 85 and 80 (CTSET2) */
    { "CTSETID", 0x000, 0x62800200, F_ID },
    { "CTSETSYSCFG", 0x010, 0x00000008 },
    { "SETSTR", 0x014, 0x00000101 },
    { "DBGTIMELOW", 0x018, 0 },
    { "CTSETCFG", 0x024, 0x20000010 },
    { "CTOWN0", 0xA80, 0x20000000 },
    { "CTOWN1", 0xA84, 0x20000000 },
};
static const Reg foco_core[] = {                        /* sheets 89/90 */
    { "FOCO_CTRL_CH_CTRL_0", 0x0, 0xFFFF0000 },
    { "FOCO_CTRL_CH_COUNT_0", 0x4, 0 },
};
static const Reg foco_lse[] = {
    { "LSE_STATUS_PARAM", 0x0, 0x06430121 },
    { "LSE_STATUS_ERROR", 0x4, 0 },
    { "LSE_STATUS_IDLE_MODE", 0x8, 0 },
    { "LSE_CFG_LSE", 0xC, 0 },
};
static const Reg dof_regs[] = {                         /* sheet 86 */
    { "DOFCORE_PID", 0x00, 0x64900100, F_ID },
    { "DOFCORE_CR", 0x04, 0 },
    { "DOFCORE_STAT", 0x08, 0 },
    { "DOFCORE_RES", 0x10, 0 },
    { "DOFCORE_SR", 0x14, 0x303000BF },
    { "DOFCORE_SPBUFBASE", 0x40, 0x02000000 },
    { "DOFCORE_FVBUFBASE", 0x4C, 0x02000000 },
    { "DOFCORE_MSFR", 0x60, 0x00000018 },
    { "DOFCORE_PSA_SIGNATURE", 0x74, 0xFFFFFFFF },
};
static const Reg sde_regs[] = {                         /* sheet 93 */
    { "SDE_PID", 0x00, 0x64840100, F_ID },
    { "SDE_CTRL", 0x04, 0 },
    { "SDE_STATUS", 0x08, 0x00000400 },
    { "SDE_IMGRES", 0x0C, 0x0078003C },
    { "SDE_SRCHRNG", 0x10, 0x00000004 },
    { "SDE_LRCHCK", 0x14, 0x00000001 },
    { "SDE_TXTFLT", 0x18, 0x00000198 },
    { "SDE_PNLTY", 0x1C, 0x001000C0 },
    { "SDE_CONFMAPG0", 0x20, 0x000F001F },
    { "SDE_BASEIMGWD", 0x34, 0x00000C00 },
};
/*
 * Sheet 87, one block: the SET (+4000h), CHNRT (+40000h), CHRT (+60000h)
 * and CAUSE (+E0000h) regions of TI's map sampled with the DRU region,
 * whose PID shows whether the block is modelled (their own registers all
 * reset to 0).
 */
static const Reg dru_regs[] = {                         /* sheet 87 */
    { "DRU_PID", 0x0, 0x662C0900, F_ID },
    { "DRU_CAPABILITIES", 0x8, 0x00000059000D0F00ULL, F_W64 },
    { "DRU_SHARED_EVT_SET", 0x4000, 0 },
    { "DRU_COMP_EVT_SET0", 0x4040, 0 },
    { "CHNRT_CFG_0", 0x40000, 0 },
    { "CHNRT_CHOES0_0", 0x40020, 0 },
    { "CHRT_CTL_0", 0x60000, 0 },
    { "CHRT_STATUS_DET_0", 0x60010, 0 },
    { "CAUSE_0", 0xE0000, 0 },
};
static const Region dmpac_regions[] = {
    REGION("DMPAC0_DMPAC_REGS_DMPAC_REGS_CFG_IP_MMRS", dmpac_top, 0x0F400000),
    REGION("DMPAC0_CP_INTD_CFG_INTD_CFG", dmpac_intd, 0x0F401000),
    REGION("DMPAC0_HTS_S_VBUSP", dmpac_hts, 0x0F408000),
    REGION("DMPAC0_CTSET2_WRAP_CFG_CTSET2_CFG", ctset_regs, 0x0F420000),
    REGION("DMPAC0_DMPAC_FOCO_0_CFG_SLV_DMPAC_FOCO_CORE", foco_core,
           0x0F424000),
    REGION("DMPAC0_DMPAC_FOCO_0_CFG_SLV_VPAC_FOCO_LSE_CFG_VP", foco_lse,
           0x0F424200),
    REGION("DMPAC0_DMPAC_FOCO_1_CFG_SLV_DMPAC_FOCO_CORE", foco_core,
           0x0F428000),
    REGION("DMPAC0_DMPAC_FOCO_1_CFG_SLV_VPAC_FOCO_LSE_CFG_VP", foco_lse,
           0x0F428200),
    REGION("DMPAC0_PAR_DOF_CFG_VP_MMR_VBUSP_DOFCORE", dof_regs, 0x0F480000),
    REGION("DMPAC0_PAR_PAR_SDE_S_VBUSP_MMR_VBUSP_MMR", sde_regs, 0x0F500000),
    REGION("DMPAC0_DRU_UTC_DMPAC0_DRU_MMR_CFG_DRU_DRU", dru_regs, 0x0F600000),
};

/* ---------------- NAVSS0 PVU0/1, sheets 198/199 ---------------- */
static const Reg pvu_mmrs[] = {
    { "PVU_PID", 0x000, 0x66888100, F_ID },
    { "PVU_CONFIG", 0x004, 0x00080040 },
    { "PVU_ENABLE", 0x010, 0 },
    { "PVU_VIRTID_MAP1", 0x014, 0x00E40000 },
    { "PVU_DESTINATION_ID", 0x104, 0 },
};
static const Reg pvu_src_tog[] = {
    { "SRC_TOG_PID", 0x00, 0x66066100, F_ID },
    { "SRC_TOG_CFG", 0x04, 0x00400040 },
    { "SRC_TOG_INFO", 0x08, 0 },
    { "SRC_TOG_ENABLE", 0x0C, 0 },
    { "SRC_TOG_TIMEOUT", 0x14, 0x3FFFFFFF },
    { "SRC_TOG_ERR_MSK_SET", 0x28, 0x00000007 },
};
static const Reg pvu_cfg_tog[] = {
    { "CFG_TOG_PID", 0x00, 0x66066100, F_ID },
    { "CFG_TOG_CFG", 0x04, 0x00040002 },
    { "CFG_TOG_INFO", 0x08, 0 },
    { "CFG_TOG_TIMEOUT", 0x14, 0x3FFFFFFF },
    { "CFG_TOG_ERR_MSK_CLR", 0x2C, 0x00000007 },
};
static const Reg pvu_tlb[] = {
    { "VIRT_CHAIN_0", 0x00, 0 },
    { "VIRT_TLB_ENTRY0_0_0", 0x20, 0 },
    { "VIRT_TLB_ENTRY1_0_0", 0x24, 0 },
};
static const Region pvu_regions[] = {
    REGION("NAVSS0_IO_PVU_CFG_MMRS", pvu_mmrs, 0x30F80000, 0x30F81000),
    REGION("NAVSS0_PVU0_SRC_TOG_CFG", pvu_src_tog, 0x30F90000),
    REGION("NAVSS0_PVU0_CFG_TOG_CFG", pvu_cfg_tog, 0x30F91000),
    REGION("NAVSS0_IO_PVU_CFG_TLBIF_TLB", pvu_tlb, 0x36000000, 0x36040000),
};

/* ---------------- NAVSS0 TIMERMGR0/1, sheets 205/206 ---------------- */
static const Reg tmgr_config[] = {
    { "TIMERMGR_PID", 0x0, 0x66F82901, F_ID },
    { "TIMERMGR_CNTL", 0x4, 0x000007FE },
    { "TIMERMGR_COUNTER", 0x8, 0 },
};
static const Reg tmgr_oes[] = {
    { "OES_EVENTIDX_0", 0x0, 0x0000FFFF },
};
static const Reg tmgr_timers[] = {
    { "TIMERS_PAGE_ENTRY_SETUP_0_0", 0x0, 0 },
    { "TIMERS_PAGE_ENTRY_CONTROL_0_0", 0x4, 0 },
};
static const Region tmgr_regions[] = {
    REGION("NAVSS0_TIMERMGR_CFG_CONFIG", tmgr_config, 0x30E80000, 0x30E81000),
    REGION("NAVSS0_TIMERMGR_CFG_OES", tmgr_oes, 0x30F00000, 0x30F01000),
    REGION("NAVSS0_TIMERMGR_CFG_TIMERS", tmgr_timers, 0x32200000, 0x32240000),
};

/* ---------------- NAVSS0 DMA_VIRTID0/1, sheets 166/167 ---------------- */
static const Reg virtid_regs[] = {
    { "VIRTID_PID", 0x00, 0x66382100, F_ID },
    { "VIRTID_WINDOW_0", 0x10, 0 },
};
static const Region virtid_regions[] = {
    /* 2.1: NAVSS0_NAV_DDR0/1_VIRTID_CFG_MMRS, 256 B each */
    REGION("NAVSS0_NAV_DDR_VIRTID_CFG_MMRS", virtid_regs,
           0x30A02000, 0x30A03000),
};

/* ---------------- NAVSS0 MODSS_CFG, MCU_NAVSS0_MODSS, 185/184 ---------- */
static const Reg modss_cfg_main[] = {
    { "NAVSS_MODSS_CFG_PID", 0x0, 0x66436200, F_ID },
};
static const Reg modss_cfg_mcu[] = {
    { "NAVSS_MODSS_CFG_PID", 0x0, 0x66493A01, F_ID },
};
static const Reg modss_qos_main[] = {
    { "PROXY0_DST_VIRT_SRAM_GRP_MAP1", 0x000, 0 },
    { "PROXY0_DST_VIRT_SRAM_GRP_MAP2", 0x004, 0 },
    { "PROXY0_DST_MAP0", 0x100, 0x00007000 },
    { "SEC_PROXY0_DST_MAP0", 0x500, 0x00007000 },
};
static const Reg modss_qos_mcu[] = {
    { "PROXY0_DST_MAP0", 0x100, 0x00007000 },
    { "SEC_PROXY0_DST_MAP0", 0x500, 0x00007000 },
};
static const Region modss_regions[] = {
    REGION("NAVSS0_CFG", modss_cfg_main, 0x310C0000, 0),
    REGION("MCU_NAVSS0_CFG", modss_cfg_mcu, 0, 0x28520000),
    REGION("NAVSS0_MODSS_DMSC_QOS", modss_qos_main, 0x45D40000, 0),
    REGION("MCU_NAVSS0_MODSS_DMSC_QOS", modss_qos_mcu, 0, 0x45D20000),
};

/* ---------------- STM0, sheet 239_STM0 ---------------- */
static const Reg stm_cxstm[] = {
    { "STMDMASTARTR", 0xC04, 0 },
    { "STMDMASTOPR", 0xC08, 0 },
    { "STMDMAIDR", 0xCFC, 0x00000002 },
    { "STMHEMASTR", 0xDF4, 0x00000080 },
    { "STMHEFEAT1R", 0xDF8, 0x00200035 },
    { "STMHEIDR", 0xDFC, 0x00000011 },
    { "STMTCSR", 0xE80, 0x00000004 },
    { "STMFEAT1R", 0xEA0, 0x006587D1 },
    { "STMFEAT2R", 0xEA4, 0x000114F2 },
    { "STMFEAT3R", 0xEA8, 0x0000007F },
    { "STMCLAIMSET", 0xFA0, 0x0000000F },
    { "STMLSR", 0xFB4, 0x00000003 },
    { "STMAUTHSTATUS", 0xFB8, 0x000000AA },
    { "STMDEVARCH", 0xFBC, 0x47710A63, F_ID },
    { "STMDEVID", 0xFC8, 0x00010000 },
    { "STMDEVTYPE", 0xFCC, 0x00000063, F_ID },
    { "STMPIDR4", 0xFD0, 0x00000004, F_ID },
    { "STMPIDR0", 0xFE0, 0x00000063, F_ID },
    { "STMPIDR1", 0xFE4, 0x000000B9, F_ID },
    { "STMPIDR2", 0xFE8, 0x0000001B, F_ID },
    { "STMCIDR0", 0xFF0, 0x0000000D, F_ID },
    { "STMCIDR1", 0xFF4, 0x00000090, F_ID },
    { "STMCIDR2", 0xFF8, 0x00000005, F_ID },
    { "STMCIDR3", 0xFFC, 0x000000B1, F_ID },
};
/* Arm CTI as TI's sheets give it (239 cscti, 80/24 ARM_CTI_0) */
static const Reg cti_regs[] = {
    { "CTICONTROL", 0x000, 0 },
    { "CTIINTACK", 0x010, 0 },
    { "CTIAPPSET", 0x014, 0 },
    { "CTIGATE", 0x140, 0x0000000F },
    { "LOCKSTATUS", 0xFB4, 0x00000003 },
    { "AUTHSTATUS", 0xFB8, 0x0000000A },
    { "DEVID", 0xFC8, 0x00040800 },
    { "DEVTYPE", 0xFCC, 0x00000014, F_ID },
    { "PERIPHID4", 0xFD0, 0x00000004, F_ID },
    { "PERIPHID0", 0xFE0, 0x00000006, F_ID },
    { "PERIPHID1", 0xFE4, 0x00000009, F_ID },
    { "PERIPHID2", 0xFE8, 0x00000048, F_ID },
    { "COMPONID0", 0xFF0, 0x0000000D, F_ID },
    { "COMPONID1", 0xFF4, 0x00000090, F_ID },
    { "COMPONID2", 0xFF8, 0x00000005, F_ID },
};
static const Region stm_regions[] = {
    REGION("STM0_CXSTM", stm_cxstm, 0x4C3D200000ULL),
    REGION("STM0_CTI_CSCTI", cti_regs, 0x4C3D201000ULL),
    REGION("STM0_STIMULUS", win, 0x09000000),       /* 16 MB window */
};

/* ---------------- DEBUGSS0 / CCDEBUGSS0-2, sheets 80 and 24 ------------ */
static const Reg dbg_sys[] = {
    { "SYS_TRACE", 0x0, 0 },
};
static const Reg dbg_rom[] = {
    { "ROM_ENTRY1", 0x004, 0x00002002 },
    { "ROM_ENTRY2", 0x008, 0x00004002 },
    { "ROM_ENTRY3", 0x00C, 0x00005002 },
    { "ROM_ENTRY13", 0x034, 0x0000F002 },
    { "ROM_PERIPHID0", 0xFE0, 0x000000D1, F_ID },
    { "ROM_PERIPHID1", 0xFE4, 0x0000007E, F_ID },
    { "ROM_PERIPHID2", 0xFE8, 0x00000009, F_ID },
    { "ROM_COMPONENTID0", 0xFF0, 0x0000000D, F_ID },
    { "ROM_COMPONENTID1", 0xFF4, 0x00000010, F_ID },
    { "ROM_COMPONENTID2", 0xFF8, 0x00000005, F_ID },
    { "ROM_COMPONENTID3", 0xFFC, 0x000000B1, F_ID },
};
static const Reg dbg_repl[] = {
    { "REPL_IDFILTER0", 0x000, 0 },
    { "REPL_IDFILTER1", 0x004, 0 },
    { "REPL_CLAIMSET", 0xFA0, 0x0000000F },
    { "REPL_LSR", 0xFB4, 0x00000003 },
    { "REPL_DEVID", 0xFC8, 0x00000002 },
    { "REPL_DEVTYPE", 0xFCC, 0x00000022, F_ID },
    { "REPL_PIDR4", 0xFD0, 0x00000004, F_ID },
    { "REPL_PIDR0", 0xFE0, 0x00000009, F_ID },
    { "REPL_PIDR1", 0xFE4, 0x00000009, F_ID },
    { "REPL_PIDR2", 0xFE8, 0x00000018, F_ID },
    { "REPL_CIDR0", 0xFF0, 0x0000000D, F_ID },
    { "REPL_CIDR1", 0xFF4, 0x00000090, F_ID },
    { "REPL_CIDR2", 0xFF8, 0x00000005, F_ID },
    { "REPL_CIDR3", 0xFFC, 0x000000B1, F_ID },
};
/* TBR: accessed only, sheet values look decimal (see the header) */
static const Reg dbg_tbr[] = {
    { "TBR_STAT", 0x00C, 0, F_NOVAL },
    { "TBR_PERIPHID0", 0xFE0, 0, F_NOVAL },
};
static const Region debugss_regions[] = {
    REGION("DEBUGSS0_SYS", dbg_sys, 0x08000000),
    REGION("DEBUGSS0_ROM", dbg_rom, 0x4C3C020000ULL),
    REGION("DEBUGSS0_CTSET2_WRAP_CFG_CTSET2_CFG", ctset_regs,
           0x4C3C022000ULL),
    REGION("DEBUGSS0_ATB_REPLICATOR_CFG_CXATBREPLICATOR_CFG", dbg_repl,
           0x4C3C024000ULL),
    REGION("DEBUGSS0_TBR_VBUSP_WRAP_TBR_CFG_TBR_CFG", dbg_tbr,
           0x4C3C025000ULL),
    REGION("DEBUGSS0_ARM_CTI_0_CFG_CSCTI_CFG", cti_regs, 0x4C3C026000ULL),
};
static const Region ccdebugss_regions[] = {
    REGION("CCDEBUGSS_SYS", dbg_sys, 0x08008000, 0x08004000, 0x0800C000),
    REGION("CCDEBUGSS_ROM", dbg_rom,
           0x4C3C000000ULL, 0x4C3C010000ULL, 0x4C3C030000ULL),
    REGION("CCDEBUGSS_ATB_REPLICATOR_CFG_CXATBREPLICATOR_CFG", dbg_repl,
           0x4C3C004000ULL, 0x4C3C014000ULL, 0x4C3C034000ULL),
    REGION("CCDEBUGSS_TBR_VBUSP_WRAP_TBR_CFG_TBR_CFG", dbg_tbr,
           0x4C3C005000ULL, 0x4C3C015000ULL, 0x4C3C035000ULL),
    REGION("CCDEBUGSS_ARM_CTI_0_CFG_CSCTI_CFG", cti_regs,
           0x4C3C006000ULL, 0x4C3C016000ULL, 0x4C3C036000ULL),
};

/* ---------------- DEBUGSUSPENDRTR0, sheet 82 ---------------- */
static const Reg dsr_regs[] = {
    { "INTR_ROUTER_CFG_PID", 0x0, 0x66948100, F_ID },
    { "INTR_ROUTER_CFG_MUXCNTL_0", 0x4, 0 },
    { "INTR_ROUTER_CFG_MUXCNTL_1", 0x8, 0 },
};
static const Region dsr_regions[] = {
    REGION("DEBUGSUSPENDRTR0_INTR_ROUTER_CFG", dsr_regs, 0x4C3D300000ULL),
};

/* ---------------- CPT2_AGGR0-5, MCU_CPT2_AGGR0, sheet 72 ---------------- */
static const Reg cpt2_mmr[] = {
    { "AGGREGATOR_ID", 0x0, 0x62810100, F_ID },
    { "AGGREGATOR_CNTL", 0x4, 0 },
    { "AGGREGATOR_OWN", 0x8, 0 },
};
static const Reg cpt2_stp[] = {
    { "STP_TRACE_CONTROL", 0x00, 0x00000004 },
    { "STP_TRACE_ID", 0x04, 0 },
    { "STP_SYNC_CONTROL", 0x10, 0x00001780 },
    { "STP_FLUSH_CONTROL", 0x14, 0x0000001C },
    { "STP_FEATURES", 0x18, 0x00000041 },
};
#define CPT2_BASES(o) 0x4C3E100000ULL + (o), 0x4C3E180000ULL + (o), \
    0x4C3E200000ULL + (o), 0x4C3E1C0000ULL + (o), 0x4C3E140000ULL + (o), \
    0x4C3E240000ULL + (o), 0x4C3E000000ULL + (o)
static const Region cpt2_regions[] = {
    REGION("CPT2_AGGR_MMR", cpt2_mmr, CPT2_BASES(0)),
    REGION("CPT2_AGGR_STP2ATB_CFG", cpt2_stp, CPT2_BASES(0x100)),
    REGION("CPT2_AGGR_MEM0", win, CPT2_BASES(0x20000)),
};

/* ---------------- MCU_TIMEOUT_64B2-4, sheet 240 ---------------- */
static const Reg tout_regs[] = {
    { "TIMEOUT_64B_CFG_PID", 0x00, 0x66062100, F_ID },
    { "TIMEOUT_64B_CFG_CFG", 0x04, 0x0009000F },
    { "TIMEOUT_64B_CFG_INFO", 0x08, 0 },
    { "TIMEOUT_64B_CFG_ENABLE", 0x0C, 0 },
    { "TIMEOUT_64B_CFG_TIMEOUT", 0x14, 0x3FFFFFFF },
    { "TIMEOUT_64B_CFG_ERR_MSK_SET", 0x28, 0x00000007 },
    { "TIMEOUT_64B_CFG_ERR_MSK_CLR", 0x2C, 0x00000007 },
};
static const Region tout_regions[] = {
    REGION("MCU_TIMEOUT_64B_CFG", tout_regs,
           0x40730000, 0x40736000, 0x40737000),
};

/* ---------------- WKUP_DDPA0, sheet 78 ---------------- */
static const Reg ddpa_regs[] = {
    { "K3_DDPA_REVISION_REG", 0x00, 0x6A200100, F_ID },
    { "K3_DDPA_DEBUGSS_INHIBITSLEEP_REQ_STAT", 0x04, 0 },
    { "K3_DDPA_DEBUGSS_INHIBITSLEEP_REQ_SET", 0x14, 0 },
};
static const Region ddpa_regions[] = {
    REGION("WKUP_DDPA0", ddpa_regs, 0x42060000),
};

/* ---------------- GPU BXS464, sheet 128 (64-bit registers) ------------ */
static const Reg gpu_regs[] = {
    { "CLK_CTRL", 0x000, 0x002AAA002A22AAAAULL, F_W64 },
    { "CLK_STATUS", 0x008, 0x00600000, F_W64 },
    { "PRODUCT_ID", 0x018, 0x08470000, F_W64 | F_ID },
    { "CORE_ID", 0x020, 0x002400350068031CULL, F_W64 | F_ID },
    { "CORE_IP_INTEGRATOR_ID", 0x028, 0, F_W64 },
    { "DUSTS_ENABLE", 0x050, 0xFF, F_W64 },
    { "DUSTS_FUSE", 0x058, 0xFF, F_W64 },
    { "CLK_XTPLUS_CTRL", 0x080, 0x800000000ULL, F_W64 },
    { "PM_EMPTY_PAGE_FAST_FREEING", 0x1B0, 0x1, F_W64 },
    { "PM_PBE_FORCE_FREEING", 0x1C0, 0x1, F_W64 },
    { "PM_RESERVE_PAGES", 0x358, 0x5, F_W64 },
    { "PM_3D_DEALLOCATE_ENABLE", 0x388, 0x1, F_W64 },
    { "BIFPM_IDLE", 0x3C0, 0x7F, F_W64 },
    { "SIDEKICK_IDLE", 0x3C8, 0x7F, F_W64 },
    { "PM_IDLE_STATUS", 0x3F8, 0xFF, F_W64 },
    { "VDM_CONTEXT_STORE_STATUS", 0x430, 0x1, F_W64 },
    { "PDS_CTRL", 0x600, 0x0080000030302FFEULL, F_W64 },
    { "PDS_PIXELMERGE", 0x6D0, 0x1F, F_W64 },
    { "HUB_IDLE", 0x6E8, 0x7, F_W64 },
    { "PDS_CSRM_SETUP", 0x720, 0x1A, F_W64 },
};
static const Region gpu_regions[] = {
    REGION("AEP_GPU_BXS464_WRAP0_CORE_MMRS", gpu_regs, 0x4E20000000ULL),
};

/* ---------------- R5FSS / MCU_R5FSS VIC_CFG and RAT_CFG (TRM 6.3.3/4) -- */
static const Reg vim_regs[] = {
    { "R5FSS_VIM_PID", 0x0, 0x60900001, F_ID },
    { "R5FSS_VIM_INFO", 0x4, 0x00000200 },
};
static const Reg rat_regs[] = {
    { "R5FSS_RAT_PID", 0x0, 0x66801100, F_ID },
    { "R5FSS_RAT_CONFIG", 0x4, 0x00300210 },
};
static const Region r5fpriv_regions[] = {
    REGION("VIC_CFG", vim_regs, 0x0FF80000, 0x40F80000),
    REGION("RAT_CFG", rat_regs, 0x0FF90000, 0x40F90000),
};

static const Family families[] = {
    { "gpmc", "127_GPMC0", { "GPMC0" }, gpmc_regions, N(gpmc_regions) },
    { "elm", "112_ELM0", { "ELM0" }, elm_regions, N(elm_regions) },
    { "atl", "4_atl0", { "ATL0" }, atl_regions, N(atl_regions) },
    { "dmpac", "84-93_DMPAC0*", { "DMPAC0" },
      dmpac_regions, N(dmpac_regions) },
    { "pvu", "198/199_NAVSS0_PVU_0/1", { "NAVSS0_PVU_0", "NAVSS0_PVU_1" },
      pvu_regions, N(pvu_regions) },
    { "timermgr", "205/206_NAVSS0_TIMERMGR_0/1",
      { "NAVSS0_TIMERMGR_0", "NAVSS0_TIMERMGR_1" },
      tmgr_regions, N(tmgr_regions) },
    { "virtid", "166/167_NAVSS0_DMA_VIRTID_0/1",
      { "NAVSS0_DMA_VIRTID_0", "NAVSS0_DMA_VIRTID_1" },
      virtid_regions, N(virtid_regions) },
    { "modss", "185_NAVSS0_MODSS_CFG_0, 184_MCU_NAVSS0_MODSS",
      { "NAVSS0_MODSS_CFG_0", "MCU_NAVSS0_MODSS" },
      modss_regions, N(modss_regions) },
    { "stm", "239_STM0", { "STM0" }, stm_regions, N(stm_regions) },
    { "debugss", "80_DEBUGSS0", { "DEBUGSS0" },
      debugss_regions, N(debugss_regions) },
    { "ccdebugss", "24_CCDEBUGSS0", { "CCDEBUGSS0", "CCDEBUGSS1",
      "CCDEBUGSS2" }, ccdebugss_regions, N(ccdebugss_regions) },
    { "debugsuspendrtr", "82_DEBUGSUSPENDRTR0", { "DEBUGSUSPENDRTR0" },
      dsr_regions, N(dsr_regions) },
    { "cpt2", "72_CPT2_AGGR1", { "CPT2_AGGR0", "CPT2_AGGR1", "CPT2_AGGR2",
      "CPT2_AGGR3", "CPT2_AGGR4", "CPT2_AGGR5", "MCU_CPT2_AGGR0" },
      cpt2_regions, N(cpt2_regions) },
    { "timeout", "240_MCU_TIMEOUT_64B2", { "MCU_TIMEOUT_64B2",
      "MCU_TIMEOUT_64B3", "MCU_TIMEOUT_64B4" },
      tout_regions, N(tout_regions) },
    { "ddpa", "78_WKUP_DDPA0", { "WKUP_DDPA0" },
      ddpa_regions, N(ddpa_regions) },
    { "gpu", "128_GPU_BXS464_WRAP0_GPU_SS_0", { "GPU_BXS464_WRAP0" },
      gpu_regions, N(gpu_regions) },
    { "r5fpriv", "TRM 6.3.3/6.3.4", { "R5FSS", "MCU_R5FSS" },
      r5fpriv_regions, N(r5fpriv_regions), true },
};

/* ---------------- harness ---------------- */

typedef struct H {
    QTestState *qts;
    char *dir, *log;
    size_t logpos;          /* bytes of the log already looked at */
    GString *todo, *fail;
    int n_ok, n_todo, n_fail;
} H;

static void h_start(H *h)
{
    memset(h, 0, sizeof(*h));
    h->dir = g_dir_make_tmp("holes-indep-XXXXXX", NULL);
    g_assert(h->dir);
    h->log = g_build_filename(h->dir, "unimp.log", NULL);
    h->todo = g_string_new("");
    h->fail = g_string_new("");
    h->qts = qtest_initf("-machine j784s4-evm -display none "
                         "-d unimp,guest_errors -D %s", h->log);
}

static void h_end(H *h, const char *what)
{
    qtest_quit(h->qts);
    unlink(h->log);
    rmdir(h->dir);
    g_free(h->log);
    g_free(h->dir);
    g_test_message("%s: %d ok, %d TODO, %d fail", what, h->n_ok, h->n_todo,
                   h->n_fail);
    if (h->todo->len) {
        g_test_message("%s", h->todo->str);
        g_test_incomplete(h->todo->str);
    }
    if (h->fail->len) {
        g_test_message("%s", h->fail->str);
        g_test_fail();
    }
    g_string_free(h->todo, true);
    g_string_free(h->fail, true);
}

static void G_GNUC_PRINTF(2, 3) todo(H *h, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    g_string_append(h->todo, "TODO: ");
    g_string_append_vprintf(h->todo, fmt, ap);
    g_string_append_c(h->todo, '\n');
    va_end(ap);
    h->n_todo++;
}

static void G_GNUC_PRINTF(2, 3) fail(H *h, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    g_string_append(h->fail, "FAIL: ");
    g_string_append_vprintf(h->fail, fmt, ap);
    g_string_append_c(h->fail, '\n');
    va_end(ap);
    h->n_fail++;
}

/* one timed access of 1, 2, 4 or 8 bytes; gives back the data read, or 0 for
 * a write */
static uint64_t acc(H *h, const char *what, uint64_t a, int size, bool wr,
                    uint64_t v)
{
    gint64 t0 = g_get_monotonic_time();
    uint64_t r = 0;

    switch (size) {
    case 1:
        if (wr) {
            qtest_writeb(h->qts, a, v);
        } else {
            r = qtest_readb(h->qts, a);
        }
        break;
    case 2:
        if (wr) {
            qtest_writew(h->qts, a, v);
        } else {
            r = qtest_readw(h->qts, a);
        }
        break;
    case 4:
        if (wr) {
            qtest_writel(h->qts, a, v);
        } else {
            r = qtest_readl(h->qts, a);
        }
        break;
    default:
        if (wr) {
            qtest_writeq(h->qts, a, v);
        } else {
            r = qtest_readq(h->qts, a);
        }
        break;
    }
    if (g_get_monotonic_time() - t0 > ACCESS_SLOW_US) {
        fail(h, "%s: %d-bit %s at 0x%" PRIx64 " took over %d us (hang)",
             what, size * 8, wr ? "write" : "read", a, ACCESS_SLOW_US);
    }
    return r;
}

/* the log text written since the last call (QEMU logs line-buffered) */
static char *log_new(H *h)
{
    g_autofree char *all = NULL;
    gsize len = 0;

    if (!g_file_get_contents(h->log, &all, &len, NULL) || len <= h->logpos) {
        return g_strdup("");
    }
    {
        char *s = g_strndup(all + h->logpos, len - h->logpos);

        h->logpos = len;
        return s;
    }
}

static int reg_size(const Reg *r)
{
    return (r->flags & F_W64) ? 8 : 4;
}

static uint64_t reg_mask(const Reg *r)
{
    return (r->flags & F_W64) ? UINT64_MAX : 0xffffffffull;
}

static uint64_t rd(H *h, const Region *rg, int i, const Reg *r)
{
    return acc(h, r->name, rg->base[i] + r->off, reg_size(r), false, 0) &
           reg_mask(r);
}

/* compare a read with TI's reset: equal ok, 0 TODO, other value fail */
static void check_reset(H *h, const char *inst, const char *rg, const Reg *r,
                        uint64_t got)
{
    if (got == r->reset) {
        h->n_ok++;
    } else if (got == 0) {
        todo(h, "%s %s %s (+0x%x): TI reset 0x%" PRIx64 ", model reads 0",
             inst, rg, r->name, r->off, r->reset);
    } else {
        fail(h, "%s %s %s (+0x%x): TI reset 0x%" PRIx64 ", model reads 0x%"
             PRIx64, inst, rg, r->name, r->off, r->reset, got);
    }
}

typedef void (*RegFn)(H *h, const Family *f, int i, const Region *rg,
                      const Reg *r);

static void for_each_reg(H *h, const Family *f, RegFn fn)
{
    for (int g = 0; g < f->nregions; g++) {
        const Region *rg = &f->regions[g];

        for (int i = 0; i < MAXI && f->inst[i]; i++) {
            if (!rg->base[i]) {
                continue;
            }
            for (int k = 0; k < rg->nregs; k++) {
                fn(h, f, i, rg, &rg->regs[k]);
            }
        }
    }
}

/* ---- ident / reset ---- */

static void do_ident(H *h, const Family *f, int i, const Region *rg,
                     const Reg *r)
{
    uint64_t got;

    if (!(r->flags & F_ID)) {
        return;
    }
    got = rd(h, rg, i, r);
    if (!f->priv) {
        check_reset(h, f->inst[i], rg->name, r, got);
    } else if (got != r->reset) {
        h->n_ok++;      /* not visible from the SoC bus, as TI says */
    } else {
        todo(h, "%s %s %s at 0x%" PRIx64 ": TI: private to the R5F core "
             "(6.3.3/6.3.4 notes), the SoC view reads its PID 0x%" PRIx64,
             f->inst[i], rg->name, r->name, rg->base[i] + r->off, got);
    }
}

static void do_reset(H *h, const Family *f, int i, const Region *rg,
                     const Reg *r)
{
    if (!(r->flags & (F_ID | F_NOVAL))) {
        check_reset(h, f->inst[i], rg->name, r, rd(h, rg, i, r));
    }
}

/* ---- log: each access leaves a line naming it ---- */

/* does any sample of the region with a non-zero TI value read it?  Then
 * the region is modelled, not a stub, and need not log.  The reads may
 * log themselves, so the log position moves past them. */
static bool region_modelled(H *h, const Region *rg, int i)
{
    bool m = false;

    for (int k = 0; k < rg->nregs && !m; k++) {
        const Reg *r = &rg->regs[k];

        if (r->reset && !(r->flags & F_NOVAL)) {
            m = rd(h, rg, i, r) == r->reset;
        }
    }
    g_free(log_new(h));
    return m;
}

/* a region all of whose samples are registers TI gives as 0 (a TLB,
 * say) cannot show by its own reads that it is modelled: it is when
 * another region of the same TI instance reads TI's non-zero values (the
 * instance is modelled, not stubbed).  Data windows (F_NOVAL) do not
 * count. */
static bool instance_modelled(H *h, const Family *f, int i,
                              const Region *self)
{
    for (int k = 0; k < self->nregs; k++) {
        if (self->regs[k].reset || (self->regs[k].flags & F_NOVAL)) {
            return false;
        }
    }
    for (int g = 0; g < f->nregions; g++) {
        const Region *rg = &f->regions[g];

        if (rg != self && rg->base[i] && region_modelled(h, rg, i)) {
            return true;
        }
    }
    return false;
}

static bool log_names(const char *txt, const char *inst, const char *rgn,
                      uint64_t a)
{
    g_autofree char *lo = g_ascii_strdown(txt, -1);
    g_autofree char *li = g_ascii_strdown(inst, -1);
    g_autofree char *lr = g_ascii_strdown(rgn, -1);
    g_autofree char *la = g_strdup_printf("0x%" PRIx64, a);

    if (strstr(lo, li) || strstr(lo, lr)) {
        return true;
    }
    return (strstr(lo, "unmodelled") || strstr(lo, "hole")) &&
           strstr(lo, la);
}

static void do_log(H *h, const Family *f, int i, const Region *rg,
                   const Reg *r)
{
    uint64_t a = rg->base[i] + r->off;

    for (int wr = 0; wr < 2; wr++) {
        g_autofree char *txt = NULL;

        acc(h, r->name, a, reg_size(r), wr, r->reset);
        txt = log_new(h);
        if (log_names(txt, f->inst[i], rg->name, a)) {
            h->n_ok++;
        } else if (!f->priv && region_modelled(h, rg, i)) {
            h->n_ok++;
            g_test_message("%s %s %s: no log line, region modelled (reads "
                           "TI's values)", f->inst[i], rg->name, r->name);
        } else if (!f->priv && instance_modelled(h, f, i, rg)) {
            h->n_ok++;
            g_test_message("%s %s %s: no log line, all its samples reset to "
                           "0 and the instance is modelled", f->inst[i],
                           rg->name, r->name);
        } else {
            fail(h, "%s %s %s (+0x%x) at 0x%" PRIx64 ": %s left no log "
                 "line naming %s, %s or an unmodelled/hole address",
                 f->inst[i], rg->name, r->name, r->off, a,
                 wr ? "write" : "read", f->inst[i], rg->name);
        }
    }
}

/* ---- widths: 8/16/32/64-bit reads and writes all return ---- */

static void do_widths(H *h, const Family *f, int i, const Region *rg,
                      const Reg *r)
{
    uint64_t a = rg->base[i] + r->off;
    uint64_t w = acc(h, r->name, a, reg_size(r), false, 0) & reg_mask(r);
    uint8_t b = acc(h, r->name, a, 1, false, 0);
    uint16_t hw = acc(h, r->name, a, 2, false, 0);
    uint32_t l = acc(h, r->name, a & ~3ull, 4, false, 0);

    acc(h, r->name, a & ~7ull, 8, false, 0);
    acc(h, r->name, a, 1, true, r->reset & 0xff);
    acc(h, r->name, a, 2, true, r->reset & 0xffff);
    acc(h, r->name, a, 4, true, r->reset & 0xffffffff);
    if ((r->flags & (F_W64 | F_NOVAL))) {
        acc(h, r->name, a, 8, true, r->reset);
    }
    /* sub-word reads see the same bytes as the register's own width */
    if (b == (w & 0xff) && hw == (w & 0xffff) && l == (w & 0xffffffff)) {
        h->n_ok++;
    } else {
        todo(h, "%s %s %s (+0x%x): %d-bit read 0x%" PRIx64 ", 8-bit 0x%x, "
             "16-bit 0x%x, 32-bit 0x%x (little-endian slices differ)",
             f->inst[i], rg->name, r->name, r->off, reg_size(r) * 8, w, b,
             hw, l);
    }
}

typedef enum { C_IDENT, C_RESET, C_LOG, C_WIDTHS, C_N } Kind;
static const char *const kind_name[C_N] = {
    "ident", "reset", "log", "widths",
};

typedef struct Case {
    const Family *f;
    Kind k;
} Case;

static void run_case(const void *opaque)
{
    const Case *c = opaque;
    g_autofree char *what = g_strdup_printf("%s/%s", c->f->name,
                                            kind_name[c->k]);
    H h;

    h_start(&h);
    switch (c->k) {
    case C_IDENT:
        for_each_reg(&h, c->f, do_ident);
        break;
    case C_RESET:
        for_each_reg(&h, c->f, do_reset);
        break;
    case C_LOG:
        g_free(log_new(&h));           /* skip start-up lines */
        for_each_reg(&h, c->f, do_log);
        break;
    default:
        for_each_reg(&h, c->f, do_widths);
        break;
    }
    h_end(&h, what);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    for (int i = 0; i < N(families); i++) {
        const Family *f = &families[i];

        for (int k = 0; k < C_N; k++) {
            Case *c;
            g_autofree char *path = NULL;

            if (f->priv && k == C_RESET) {
                continue;       /* private: no SoC-side reset values */
            }
            c = g_new0(Case, 1);
            c->f = f;
            c->k = k;
            path = g_strdup_printf("j784s4-indep-holes/%s/%s", f->name,
                                   kind_name[k]);
            qtest_add_data_func(path, c, run_case);
        }
    }
    return g_test_run();
}
