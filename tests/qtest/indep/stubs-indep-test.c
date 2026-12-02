/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Independent qtests of stubs: blocks the J784S4 model names but
 * does not implement.  Written from TI's documents only (the test writer reads TI's
 * manual, not the model), never from the model.
 *
 * What a "well stubbed" block does, and what is tested per block family
 * (one table row per family, one case per family and aspect):
 *   ident  - identity registers (PID / REVISION / ID) read TI's reset value;
 *   reset  - a sample of other registers read TI's reset value;
 *   write  - writes return; a R/W register that drops the write, or a R
 *            register that takes it, is recorded as a TODO with TI's access;
 *   log    - every access leaves a "-d unimp" line naming the instance,
 *            unless the region is modelled: its identity register reads
 *            TI's value (then neither reads nor writes need log);
 *   widths - 8/16/32/64-bit reads and writes all return (none hangs);
 *   irq    - the block's GIC SPI inputs stay low after all of the above.
 *
 * Sources (J784S4 TRM SPRUJ52E and its workbooks):
 *  - registers workbook J784S4_Registers_Public_20250808, sheets 217_PCIE0
 *    (614 registers), 245_USB0 (577), 100_DSS0 (1115, sampled), 156_MCASP0
 *    (111), 113_EPWM0 (30), 103_ECAP0 (10) and 114_EQEP0 (18), these two
 *    in full;
 *  - TI's drivers (ti-linux-kernel 11.02.18) for the third reading:
 *    drivers/counter/ti-ecap-capture.c (32-bit ECAP_* registers as in the
 *    sheet), drivers/pwm/pwm-tiecap.c (16-bit ECCTL2 at 0x2A),
 *    drivers/counter/ti-eqep.c (32-bit 0x00-0x20, 16-bit 0x24-0x40);
 *  - TRM 2.1 Memory Map (region bases and sizes: PCIEn_*, USB0_*, DSS0_*,
 *    MCASPn_CFG / MCASPn_DMA, EPWMn_EPWM, ECAPn_CTL_STS, EQEPn_REG);
 *  - appendix J784S4_Appendix_Public_20250628, Interrupts (inputs),
 *    COMPUTE_CLUSTER0_GIC500SS: SPI_IN_n is INTID n, the GIC's qtest input
 *    line is INTID - 32.
 *
 * Verdicts: a stub reading 0 where TI gives a value, or not keeping a R/W
 * value, is g_test_incomplete ("TODO: TI <x>, model <y>"); a hang (an
 * access slower than ACCESS_SLOW_US, or the meson timeout), a missing
 * "-d unimp" line, a raised interrupt, or a non-zero value other than TI's
 * is a failure.
 *
 * HW-VERIFY(stubs): TI's reset values are read with the module's LPSC in
 * its default state; TI: the register sheets give the reset only; check:
 * on a board read PID registers before and after enabling the LPSC.
 * HW-VERIFY(stubs): 8/16/64-bit accesses to 32-bit MMRs (and 32/64-bit to
 * EPWM's 16-bit registers) complete; TI: silent per sheet; check: on a
 * board issue LDRB/LDRH/LDR/LDR X from the A72 to each block.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define ACCESS_SLOW_US  2000000     /* one MMIO access taking 2 s = hang */
#define MAXI            6           /* instances per family */

/* flags of a sampled register */
#define F_ID    1u      /* identity register (ident case) */
#define F_RW    2u      /* write sample: TI access R/W on the written bits */
#define F_RO    4u      /* write sample: TI access R, a write must not stick */
#define F_W16   8u      /* 16-bit register (EPWM) */
#define F_NOVAL 16u     /* no reset value expected (data window, hole) */

typedef struct Reg {
    const char *name;   /* TI register name (sheet row) */
    uint32_t off;       /* offset in the region */
    uint32_t reset;     /* TI reset value */
    unsigned flags;
    uint32_t wval;      /* value written by the write case */
    const char *acc;    /* TI access of the written field(s) */
} Reg;

typedef struct Region {
    const char *name;           /* TI region name (2.1 Memory Map) */
    uint64_t base[MAXI];        /* per instance, 0 = none */
    const Reg *regs;
    int nregs;
} Region;

typedef struct Family {
    const char *name;           /* case path component */
    const char *sheet;          /* register workbook sheet */
    const char *inst[MAXI];     /* TI instance names, NULL ends */
    const Region *regions;
    int nregions;
    const int *intid;           /* GIC INTIDs (appendix), all instances */
    int nintid;
    bool hole;                  /* no reset values expected */
} Family;

#define N(a) ((int)ARRAY_SIZE(a))
#define REGION(nm, regs, ...) { nm, { __VA_ARGS__ }, regs, N(regs) }

/* ---------------- PCIE0-3, sheet 217_PCIE0 ---------------- */
static const Reg pcie_intd[] = {
    { "INTD_CFG_REVISION", 0x000, 0x6690A200, F_ID },
    { "INTD_CFG_ENABLE_REG_SYS_0", 0x100, 0 },
    { "INTD_CFG_ENABLE_REG_SYS_1", 0x104, 0 },
    { "INTD_CFG_ENABLE_REG_SYS_2", 0x108, 0 },
};
static const Reg pcie_vmap[] = {
    { "VMAP_MMRS_DEFMAP", 0x200, 0x00100FFF, F_RW, 0x00100ABC, "R/W" },
    { "VMAP_MMRS_OB_VIRTID_MATCH", 0x400, 0 },
};
static const Reg pcie_cpts[] = {
    { "CPTS_IDVER_REG", 0x000, 0x4E8A010B, F_ID | F_RO, 0, "R" },
    { "CPTS_CONTROL_REG", 0x004, 0x00000004, F_RW, 0x30000004, "R/W" },
    { "CPTS_RFTCLK_SEL_REG", 0x008, 0 },
    { "CPTS_TS_PUSH_REG", 0x00C, 0 },
};
static const Reg pcie_user[] = {
    { "USER_CFG_REVID", 0x000, 0x68144100, F_ID | F_RO, 0, "R" },
    { "USER_CFG_CMD_STATUS", 0x004, 0 },
    { "USER_CFG_RSTCMD", 0x008, 0 },
    { "USER_CFG_INITCFG", 0x00C, 0x01C41FFD },
    { "USER_CFG_PTM_CFG", 0x0BC, 0x00000100 },
};
static const Reg pcie_ecc0[] = {
    { "ECC_AGGR0_REV", 0x000, 0x66A02A01, F_ID },
    { "ECC_AGGR0_VECTOR", 0x008, 0 },
    { "ECC_AGGR0_STAT", 0x00C, 0x00000005 },
};
static const Reg pcie_ecc1[] = {
    { "ECC_AGGR1_REV", 0x000, 0x66A02A01, F_ID },
    { "ECC_AGGR1_VECTOR", 0x008, 0 },
    { "ECC_AGGR1_STAT", 0x00C, 0x00000004 },
};
static const Reg pcie_dbn[] = {
    { "RC_PCIE_BASE_I_VENDOR_ID_DEVICE_ID", 0x000, 0x010017CD, F_ID | F_RO,
      0, "R" },
    { "RC_PCIE_BASE_I_COMMAND_STATUS", 0x004, 0x00100000 },
    { "RC_PCIE_BASE_I_REVISION_ID_CLASS_CODE", 0x008, 0 },
    { "RC_PCIE_BASE_I_BIST_HEADER_LATENCY_CACHE_LINE", 0x00C, 0x00010000 },
};
static const Reg pcie_dat[] = {
    { "PCIE_DATA_MEM_0", 0x000, 0, F_NOVAL },
};
static const Region pcie_regions[] = {
    REGION("CORE_PCIE_INTD_CFG_INTD_CFG", pcie_intd,
           0x02900000, 0x02910000, 0x02920000, 0x02930000),
    REGION("CORE_VMAP_MMRS", pcie_vmap,
           0x02904000, 0x02914000, 0x02924000, 0x02934000),
    REGION("CORE_CPTS_CFG_CPTS_VBUSP", pcie_cpts,
           0x02906000, 0x02916000, 0x02926000, 0x02936000),
    REGION("CORE_USER_CFG_USER_CFG", pcie_user,
           0x02907000, 0x02917000, 0x02927000, 0x02937000),
    /* PCIE1's ECC_AGGR0 at 0x02915000: sheet and 2.1 Memory Map agree */
    REGION("CORE_ECC_AGGR0", pcie_ecc0,
           0x02A00000, 0x02915000, 0x02A04000, 0x02A06000),
    REGION("CORE_ECC_AGGR1", pcie_ecc1,
           0x02A01000, 0x02A02000, 0x02A05000, 0x02A07000),
    REGION("CORE_DBN_CFG_PCIE_CORE", pcie_dbn,
           0x0D000000, 0x0D800000, 0x0E000000, 0x0E800000),
    REGION("DAT0", pcie_dat,
           0x10000000, 0x18000000, 0x4400000000ULL, 0x4410000000ULL),
    REGION("DAT1", pcie_dat,
           0x4000000000ULL, 0x4100000000ULL, 0x4200000000ULL,
           0x4300000000ULL),
};
static const int pcie_intid[] = {
    344, 345, 346, 347, 348, 349, 350, 351, 352, 353, 354,
    356, 357, 358, 359, 360, 361, 362, 363, 364, 365, 366,
    368, 369, 370, 371, 372, 373, 374, 375, 376, 377, 378,
    380, 381, 382, 383, 384, 385, 386, 387, 388, 389, 390,
    666, 667, 668, 669,
};

/* ---------------- USB0, sheet 245_USB0 ---------------- */
static const Reg usb_rams[] = {
    { "RAMS_INJ_CFG_PID", 0x000, 0x60000001, F_ID },
    { "RAMS_INJ_CFG_INFO", 0x004, 0x0000001E },
    { "RAMS_INJ_CFG_SFT_RST", 0x008, 0 },
    { "RAMS_INJ_CFG_BIT1", 0x010, 0, F_RW, 0x00001234, "R/W" },
};
static const Reg usb_ecc[] = {
    { "ECC_AGGR_REV", 0x000, 0x66A01A01, F_ID },
    { "ECC_AGGR_VECTOR", 0x008, 0 },
    { "ECC_AGGR_STAT", 0x00C, 0x00000001 },
};
static const Reg usb_cmn[] = {
    { "USBSS_CMN_PID", 0x000, 0x68226900, F_ID },
    { "USBSS_CMN_USB3P0SS_W1", 0x004, 0x00010000 },
    { "USBSS_CMN_STATIC_CONFIG", 0x008, 0x00000080, F_RW, 0x00000081,
      "R/W" },
    { "USBSS_CMN_PHY_TEST", 0x00C, 0 },
};
static const Reg usb_phy2[] = {
    { "PHY2_AFE_TX_REG0", 0x000, 0, F_RW, 0x00000081, "R/W" },
    { "PHY2_AFE_TX_REG1", 0x004, 0 },
    { "PHY2_AFE_TX_REG2", 0x008, 0 },
    { "PHY2_AFE_TX_REG3", 0x00C, 0 },
};
static const Reg usb_core[] = {
    { "USBDRD_CDNS_DID", 0x000, 0x0004024E, F_ID },
    { "USBDRD_CDNS_RID", 0x004, 0x00000200, F_ID },
    { "USBDRD_OTGCAPABILITY", 0x008, 0x1102002B },
    { "USBDRD_OTGCMD", 0x010, 0 },
    { "USBDRD_IDDIG_DBNC_CFG", 0x068, 0x800A000A },
};
static const Region usb_regions[] = {
    REGION("RAMS_INJ_CFG", usb_rams, 0x02A10000),
    REGION("ECC_AGGR", usb_ecc, 0x02A13000),
    REGION("MMR_MMRVBP_USBSS_CMN", usb_cmn, 0x04104000),
    REGION("PHY2", usb_phy2, 0x04108000),
    REGION("VBP2APB_WRAP_CONTROLLER_VBP_CORE_ADDR_MAP", usb_core, 0x06000000),
};
static const int usb_intid[] = {
    128, 129, 130, 131, 132, 133, 134, 135, 152, 782,
};

/* ---------------- DSS0, sheet 100_DSS0 (sample) ---------------- */
static const Reg dss_m[] = {
    { "DSS_REVISION", 0x004, 0x64003201, F_ID },
    { "DSS_SYSCONFIG", 0x008, 0x00000011 },
    { "DSS_SYSSTATUS", 0x020, 0x0000021F },
    { "DISPC_IRQSTATUS_RAW", 0x028, 0 },
    { "DISPC_IRQSTATUS", 0x02C, 0 },
    { "DISPC_GLOBAL_BUFFER", 0x0A0, 0x00004688 },
    { "DSS_CBA_CFG", 0x0A4, 0x0000000C },
    { "FBDC_REVISION_1", 0x0B8, 0 },
    { "GLOBAL_DMA_THREADSIZE", 0x0F0, 0x00000010 },
    { "GLOBAL_DMA_THREADSIZESTATUS", 0x0F4, 0x00000010 },
};
static const Reg dss_s[] = {
    { "DISPC_IRQSTATUS_RAW", 0x028, 0 },
    { "DISPC_IRQENABLE_SET", 0x030, 0 },
};
static const Reg dss_vidl[] = {
    { "ATTRIBUTES", 0x020, 0 },
    { "BUF_THRESHOLD", 0x03C, 0x0FFF0FF8 },
    { "GLOBAL_ALPHA", 0x1FC, 0x000000FF, F_RW, 0x00000080, "R/W" },
    { "PIXEL_INC", 0x210, 0x00000001 },
    { "ROW_INC", 0x21C, 0x00000001 },
    { "DMA_BUFSIZE", 0x2BC, 0x00000004 },
};
static const Reg dss_vid[] = {
    { "BUF_THRESHOLD", 0x03C, 0x0FFF0FF8 },
    { "GLOBAL_ALPHA", 0x1FC, 0x000000FF },
    { "ROW_INC", 0x21C, 0x00000001 },
};
static const Reg dss_ovr[] = {
    { "CONFIG", 0x000, 0 },
    { "DEFAULT_COLOR", 0x008, 0, F_RW, 0x00FF00FF, "R/W" },
};
static const Reg dss_vp[] = {
    { "CONFIG", 0x000, 0 },
    { "CONTROL", 0x004, 0x00000040 },
};
static const Reg dss_wb[] = {
    { "BUF_THRESHOLD", 0x03C, 0x0FFF0FF8 },
    { "ROW_INC", 0x224, 0x00000001 },
};
static const Region dss_regions[] = {
    REGION("DISPC_0_COMMON_M", dss_m, 0x04A00000),
    REGION("DISPC_0_COMMON_S0", dss_s, 0x04A10000),
    REGION("DISPC_0_COMMON_S1", dss_s, 0x04B00000),
    REGION("DISPC_0_COMMON_S2", dss_s, 0x04B10000),
    REGION("VIDL1", dss_vidl, 0x04A20000),
    REGION("VIDL2", dss_vid, 0x04A30000),
    REGION("VID1", dss_vid, 0x04A50000),
    REGION("VID2", dss_vid, 0x04A60000),
    REGION("OVR1", dss_ovr, 0x04A70000),
    REGION("OVR4", dss_ovr, 0x04AD0000),
    REGION("VP1", dss_vp, 0x04A80000),
    REGION("VP2", dss_vp, 0x04AA0000),
    REGION("VP3", dss_vp, 0x04AC0000),
    REGION("VP4", dss_vp, 0x04AE0000),
    REGION("WB", dss_wb, 0x04AF0000),
};
static const int dss_intid[] = {
    634, 635, 636, 637, 638, 639, 640, 641, 642, 643, 644, 645,
};

/* ---------------- MCASP0-4, sheet 156_MCASP0 ---------------- */
static const Reg mcasp_cfg[] = {
    { "MCASP_PID", 0x000, 0x44307B02, F_ID | F_RO, 0, "R" },
    { "MCASP_PWRIDLESYSCONFIG", 0x004, 0x00000002 },
    { "MCASP_PFUNC", 0x010, 0 },
    { "MCASP_PDIR", 0x014, 0 },
    { "MCASP_RMASK", 0x064, 0, F_RW, 0x0000FFFF, "R/W" },
    { "MCASP_ACLKRCTL", 0x070, 0x00000020 },
    { "MCASP_AHCLKRCTL", 0x074, 0x00008000 },
    { "MCASP_ACLKXCTL", 0x0B0, 0x00000060 },
    { "MCASP_AHCLKXCTL", 0x0B4, 0x00008000 },
    { "MCASP_XSLOT", 0x0C4, 0x0000017F, F_RO, 0, "R" },
    { "MCASP_WFIFOCTL", 0x1000, 0x00001004 },
    { "MCASP_RFIFOCTL", 0x1008, 0x00001004 },
};
static const Reg mcasp_dma[] = {
    { "MCASP_DMA+0", 0x000, 0, F_NOVAL },
};
static const Region mcasp_regions[] = {
    REGION("CFG", mcasp_cfg,
           0x02B00000, 0x02B10000, 0x02B20000, 0x02B30000, 0x02B40000),
    REGION("DMA", mcasp_dma,
           0x02B08000, 0x02B18000, 0x02B28000, 0x02B38000, 0x02B48000),
};
static const int mcasp_intid[] = {
    576, 577, 578, 579, 580, 581, 582, 583, 584, 585,
};

/* ---------------- EPWM0-5, sheet 113_EPWM0 (16-bit registers) ---------- */
static const Reg epwm_regs[] = {
    { "EPWM_TBCTL", 0x00, 0x0083, F_W16 },
    { "EPWM_TBSTS", 0x02, 0, F_W16 },
    { "EPWM_TBPHS", 0x06, 0, F_W16 },
    { "EPWM_TBCNT", 0x08, 0, F_W16 },
    { "EPWM_TBPRD", 0x0A, 0, F_W16 | F_RW, 0x1234, "R/W" },
    { "EPWM_CMPA", 0x12, 0, F_W16 },
    { "EPWM_PID", 0x5C, 0x44D10903, F_ID | F_RO, 0, "R" },
};
static const Region epwm_regions[] = {
    REGION("EPWM", epwm_regs, 0x03000000, 0x03010000, 0x03020000,
           0x03030000, 0x03040000, 0x03050000),
};
static const int epwm_intid[] = {
    310, 311, 312, 313, 314, 315, 316, 317, 318, 319, 320, 321,
};

/* ---------------- ECAP0-2, sheet 103_ECAP0 (all 10 registers) ---------- */
/*
 * Write samples hold only plain R/W fields and are put back to TI's reset,
 * so a modelled ECAP raises nothing: TSCNTSTP (ECCTL bit 20) stays 0
 * "Counter Stopped", ECINT_EN_FLG enables stay 0, ECINT_CLR_FRC (W1TS
 * forces) is never written.
 */
static const Reg ecap_regs[] = {
    { "ECAP_TSCNT", 0x00, 0, 0 },
    { "ECAP_CNTPHS", 0x04, 0, F_RW, 0x00ABCDEF, "R/W" },
    { "ECAP_CAP1", 0x08, 0, F_RW, 0x00001234, "R/W" },
    { "ECAP_CAP2", 0x0C, 0, 0 },
    { "ECAP_CAP3", 0x10, 0, 0 },
    { "ECAP_CAP4", 0x14, 0, 0 },
    /* CAPnPOL (bits 0, 2, 4, 6) and FREE_SOFT=3h set, STOPVALUE kept 3h */
    { "ECAP_ECCTL", 0x28, 0x00060000, F_RW, 0x0006C055,
      "R/W (CAPnPOL, FREE_SOFT, STOPVALUE)" },
    /* the same reset seen as TI's pwm-tiecap.c does: ECCTL2 = readw(0x2A),
     * i.e. ECAP_ECCTL bits 31:16, STOPVALUE 3h in bits 2:1.
     * HW-VERIFY(stubs): a 16-bit read at ECAPn+0x2A returns ECAP_ECCTL
     * bits 31:16 (0006h at reset); TI: sheet 103_ECAP0 gives ECAP_ECCTL as
     * one 32-bit register, pwm-tiecap.c reads ECCTL2 with readw at 0x2A;
     * check: on a board readw(0x0310002A) after reset reads 0006h. */
    { "ECAP_ECCTL[31:16]", 0x2A, 0x0006, F_W16 },
    { "ECAP_ECINT_EN_FLG", 0x2C, 0, 0 },
    { "ECAP_ECINT_CLR_FRC", 0x30, 0, 0 },
    { "ECAP_PID", 0x5C, 0x44D24100, F_ID | F_RO, 0, "R" },
};
static const Region ecap_regions[] = {
    REGION("CTL_STS", ecap_regs, 0x03100000, 0x03110000, 0x03120000),
};
static const int ecap_intid[] = { 325, 326, 327 };

/* ---------------- EQEP0-2, sheet 114_EQEP0 (all 18 registers) ---------- */
/*
 * Write samples as for ECAP: QPEN (QDEC_QEP_CTL bit 19) stays 0, so the
 * position counter, unit timer and watchdog never run; interrupt enables
 * stay 0; QINT_CLR_FRC is never written.
 */
static const Reg eqep_regs[] = {
    { "EQEP_REG_QPOSCNT", 0x00, 0, 0 },
    { "EQEP_REG_QPOSINIT", 0x04, 0, F_RW, 0x12345678, "R/W" },
    { "EQEP_REG_QPOSMAX", 0x08, 0, F_RW, 0x0000FFFF, "R/W" },
    { "EQEP_REG_QPOSCMP", 0x0C, 0, 0 },
    { "EQEP_REG_QPOSILAT", 0x10, 0, 0 },
    { "EQEP_REG_QPOSSLAT", 0x14, 0, 0 },
    { "EQEP_REG_QPOSLAT", 0x18, 0, F_RO, 0, "R" },
    { "EQEP_REG_QUTMR", 0x1C, 0, 0 },
    { "EQEP_REG_QUPRD", 0x20, 0, 0 },
    { "EQEP_REG_QWD_TMR_PRD", 0x24, 0, 0 },
    /* FREE_SOFT=3h (31:30), QAP (8), QBP (7); QPEN stays 0 */
    { "EQEP_REG_QDEC_QEP_CTL", 0x28, 0, F_RW, 0xC0000180,
      "R/W (FREE_SOFT, QAP, QBP)" },
    { "EQEP_REG_QCAP_QPOS_CTL", 0x2C, 0, 0 },
    { "EQEP_REG_QINT_EN_FLG", 0x30, 0, 0 },
    { "EQEP_REG_QINT_CLR_FRC", 0x34, 0, 0 },
    { "EQEP_REG_QEP_STS_CT", 0x38, 0, 0 },
    { "EQEP_REG_QC_PRD_TLAT", 0x3C, 0, 0 },
    { "EQEP_REG_QCPRDLAT", 0x40, 0, 0 },
    { "EQEP_REG_PID", 0x5C, 0x44D31903, F_ID | F_RO, 0, "R" },
};
static const Region eqep_regions[] = {
    REGION("REG", eqep_regs, 0x03200000, 0x03210000, 0x03220000),
};
static const int eqep_intid[] = { 322, 323, 324 };

static const Family families[] = {
    { "pcie", "217_PCIE0", { "PCIE0", "PCIE1", "PCIE2", "PCIE3" },
      pcie_regions, N(pcie_regions), pcie_intid, N(pcie_intid) },
    { "usb", "245_USB0", { "USB0" },
      usb_regions, N(usb_regions), usb_intid, N(usb_intid) },
    { "dss", "100_DSS0", { "DSS0" },
      dss_regions, N(dss_regions), dss_intid, N(dss_intid) },
    { "mcasp", "156_MCASP0",
      { "MCASP0", "MCASP1", "MCASP2", "MCASP3", "MCASP4" },
      mcasp_regions, N(mcasp_regions), mcasp_intid, N(mcasp_intid) },
    { "epwm", "113_EPWM0",
      { "EPWM0", "EPWM1", "EPWM2", "EPWM3", "EPWM4", "EPWM5" },
      epwm_regions, N(epwm_regions), epwm_intid, N(epwm_intid) },
    { "ecap", "103_ECAP0", { "ECAP0", "ECAP1", "ECAP2" },
      ecap_regions, N(ecap_regions), ecap_intid, N(ecap_intid) },
    { "eqep", "114_EQEP0", { "EQEP0", "EQEP1", "EQEP2" },
      eqep_regions, N(eqep_regions), eqep_intid, N(eqep_intid) },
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
    h->dir = g_dir_make_tmp("stubs-indep-XXXXXX", NULL);
    g_assert(h->dir);
    h->log = g_build_filename(h->dir, "unimp.log", NULL);
    h->todo = g_string_new("");
    h->fail = g_string_new("");
    h->qts = qtest_initf("-machine j784s4-evm -display none "
                         "-d unimp,guest_errors -D %s", h->log);
    qtest_irq_intercept_in(h->qts, "/machine/soc/gic");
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

/* one timed access of size 1, 2, 4 or 8; gives back what was read, or 0 on a write */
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
    return (r->flags & F_W16) ? 2 : 4;
}

static uint32_t reg_mask(const Reg *r)
{
    return (r->flags & F_W16) ? 0xffff : 0xffffffff;
}

/* compare a read with TI's reset: equal ok, 0 TODO, other value fail */
static void check_reset(H *h, const char *inst, const char *rg, const Reg *r,
                        uint32_t got)
{
    if (got == r->reset) {
        h->n_ok++;
    } else if (got == 0) {
        todo(h, "%s %s %s (+0x%x): TI reset 0x%08x, model reads 0", inst,
             rg, r->name, r->off, r->reset);
    } else {
        fail(h, "%s %s %s (+0x%x): TI reset 0x%08x, model reads 0x%08x",
             inst, rg, r->name, r->off, r->reset, got);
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
    if (r->flags & F_ID) {
        check_reset(h, f->inst[i], rg->name, r,
                    acc(h, r->name, rg->base[i] + r->off, reg_size(r), false,
                        0) & reg_mask(r));
    }
}

static void do_reset(H *h, const Family *f, int i, const Region *rg,
                     const Reg *r)
{
    if (!(r->flags & (F_ID | F_NOVAL))) {
        check_reset(h, f->inst[i], rg->name, r,
                    acc(h, r->name, rg->base[i] + r->off, reg_size(r), false,
                        0) & reg_mask(r));
    }
}

/* ---- write: R/W keeps, R does not ---- */

static void do_write(H *h, const Family *f, int i, const Region *rg,
                     const Reg *r)
{
    uint64_t a = rg->base[i] + r->off;
    uint32_t before, got;

    if (!(r->flags & (F_RW | F_RO))) {
        return;
    }
    before = acc(h, r->name, a, reg_size(r), false, 0) & reg_mask(r);
    if (r->flags & F_RW) {
        acc(h, r->name, a, reg_size(r), true, r->wval);
        got = acc(h, r->name, a, reg_size(r), false, 0) & reg_mask(r);
        if (got == r->wval) {
            h->n_ok++;
        } else {
            todo(h, "%s %s %s (+0x%x): TI %s, wrote 0x%x, model reads 0x%x",
                 f->inst[i], rg->name, r->name, r->off, r->acc, r->wval, got);
        }
        acc(h, r->name, a, reg_size(r), true, r->reset);   /* put back */
    } else {
        acc(h, r->name, a, reg_size(r), true, ~before & reg_mask(r));
        got = acc(h, r->name, a, reg_size(r), false, 0) & reg_mask(r);
        if (got == before) {
            h->n_ok++;
        } else {
            todo(h, "%s %s %s (+0x%x): TI %s, read 0x%x, after writing "
                 "0x%x model reads 0x%x", f->inst[i], rg->name, r->name,
                 r->off, r->acc, before, ~before & reg_mask(r), got);
        }
    }
}

/* ---- log: each access leaves a -d unimp line naming the instance ---- */

/*
 * A region that is now modelled needs no -d unimp line.  It is recognised
 * the one way TI gives: the region's first identity register (F_ID, TI's
 * non-zero reset: PID / REVISION) reads TI's value.  A region without such
 * a row, or whose identity register reads anything else (0 from a stub),
 * is still a stub and every access must log, read or write.
 *
 * does the region's first identity register read TI's (non-zero) value?
 * The read itself may log, so the log position moves past it.
 */
static bool region_modelled(H *h, const Region *rg, int i)
{
    for (int k = 0; k < rg->nregs; k++) {
        const Reg *r = &rg->regs[k];

        if ((r->flags & F_ID) && r->reset) {
            bool m = (acc(h, r->name, rg->base[i] + r->off, reg_size(r),
                          false, 0) & reg_mask(r)) == r->reset;

            g_free(log_new(h));
            return m;
        }
    }
    return false;
}

static void do_log(H *h, const Family *f, int i, const Region *rg,
                   const Reg *r)
{
    uint64_t a = rg->base[i] + r->off;
    g_autofree char *inst = g_ascii_strdown(f->inst[i], -1);

    for (int wr = 0; wr < 2; wr++) {
        g_autofree char *txt = NULL, *lo = NULL;
        if (wr && !(r->flags & (F_RW | F_NOVAL))) {
            continue;   /* writes only where harmless: samples, windows */
        }
        acc(h, r->name, a, reg_size(r), wr, (r->flags & F_RW) ? r->reset : 0);
        txt = log_new(h);
        lo = g_ascii_strdown(txt, -1);
        if (strstr(lo, inst)) {
            h->n_ok++;
        } else if (region_modelled(h, rg, i)) {
            /* the region's identity register reads TI's value: the region
             * is modelled, not a stub, and neither a read nor a write of
             * it need log */
            h->n_ok++;
            g_test_message("%s %s %s: %s left no -d unimp line, region "
                           "modelled (identity reads TI's value)",
                           f->inst[i], rg->name, r->name,
                           wr ? "write" : "read");
        } else {
            fail(h, "%s %s %s (+0x%x) at 0x%" PRIx64 ": %s left no -d unimp "
                 "line naming %s", f->inst[i], rg->name, r->name, r->off, a,
                 wr ? "write" : "read", f->inst[i]);
        }
    }
}

/* ---- widths: 8/16/32/64-bit reads (and writes on write samples) ---- */

static void do_widths(H *h, const Family *f, int i, const Region *rg,
                      const Reg *r)
{
    uint64_t a = rg->base[i] + r->off;
    uint32_t w = acc(h, r->name, a, reg_size(r), false, 0) & reg_mask(r);
    uint8_t b = acc(h, r->name, a, 1, false, 0);
    uint16_t hw = acc(h, r->name, a, 2, false, 0);

    acc(h, r->name, a & ~3ull, 4, false, 0);
    acc(h, r->name, a & ~7ull, 8, false, 0);
    if (r->flags & (F_RW | F_NOVAL)) {
        uint32_t v = (r->flags & F_RW) ? r->reset : 0;

        acc(h, r->name, a, 1, true, v & 0xff);
        acc(h, r->name, a, 2, true, v & 0xffff);
        if (!(r->flags & F_W16)) {
            acc(h, r->name, a, 4, true, v);
        }
    }
    /* sub-word reads see the same bytes as the register's own width */
    if (b == (w & 0xff) && hw == (w & 0xffff)) {
        h->n_ok++;
    } else {
        todo(h, "%s %s %s (+0x%x): %d-bit read 0x%x, 8-bit 0x%x, 16-bit "
             "0x%x (little-endian slices differ)", f->inst[i], rg->name,
             r->name, r->off, reg_size(r) * 8, w, b, hw);
    }
}

/* ---- irq: GIC SPI inputs low after every kind of access ---- */

static void do_touch(H *h, const Family *f, int i, const Region *rg,
                     const Reg *r)
{
    do_widths(h, f, i, rg, r);
}

static void case_irq(H *h, const Family *f)
{
    int ok0 = h->n_ok, todo0 = h->n_todo;

    for_each_reg(h, f, do_touch);
    for_each_reg(h, f, do_write);
    h->n_ok = ok0;      /* only the lines count in this case */
    h->n_todo = todo0;
    g_string_truncate(h->todo, 0);
    qtest_clock_step(h->qts, 1000000);  /* 1 ms of virtual time */
    for (int n = 0; n < f->nintid; n++) {
        if (qtest_get_irq(h->qts, f->intid[n] - 32)) {
            fail(h, "%s: GIC SPI_IN_%d (qtest line %d) high after the "
                 "accesses", f->sheet, f->intid[n], f->intid[n] - 32);
        } else {
            h->n_ok++;
        }
    }
}

typedef enum { C_IDENT, C_RESET, C_WRITE, C_LOG, C_WIDTHS, C_IRQ, C_N } Kind;
static const char *const kind_name[C_N] = {
    "ident", "reset", "write", "log", "widths", "irq",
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
    case C_WRITE:
        for_each_reg(&h, c->f, do_write);
        break;
    case C_LOG:
        g_free(log_new(&h));           /* skip start-up lines */
        for_each_reg(&h, c->f, do_log);
        break;
    case C_WIDTHS:
        for_each_reg(&h, c->f, do_widths);
        break;
    default:
        case_irq(&h, c->f);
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

            if (f->hole && (k == C_IDENT || k == C_RESET || k == C_WRITE)) {
                continue;       /* holes: no reset values expected */
            }
            c = g_new0(Case, 1);
            c->f = f;
            c->k = k;
            path = g_strdup_printf("j784s4-indep-stubs/%s/%s", f->name,
                                   kind_name[k]);
            qtest_add_data_func(path, c, run_case);
        }
    }
    return g_test_run();
}
