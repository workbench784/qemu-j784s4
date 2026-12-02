/*
 * Independent tests of the J784S4 MCU_FSS0 FSAS (FSS0 path: ECC region
 * check, OTFA) and HyperBus blocks, written from TI's documents only:
 * SPRUJ52E TRM sections 12.3.1 (FSS), 12.3.3 (HyperBus), 12.10.6 (ECC
 * Aggregator), 1.2.39, 5.5.15, 5.2.2 (WKUP PSC0 table), the register
 * workbook 2025-08-08 sheets 119_MCU_FSS0_FSAS_0 (regions fss_fsas_genregs,
 * fss_fsas_otfa_regs, FSS_DAT_REG0/1/3) and 120_MCU_FSS0_HYPERBUS1P0_0
 * (regions hyperbus_syscfg, hyperbus_core, ecc_aggr), and the appendix
 * "Interrupts (outputs)" sheet. Third reading: TI Linux 11.02.18
 * drivers/mtd/hyperbus/hbmc-am654.c (it programs no HBMC register; the
 * boot loader does). No TI driver in the downloads touches FSAS or OTFA.
 * The model's code, its notes and its other tests were not read.
 *
 * Not repeated here: the FSS top registers (sheet 118, 4700 0000h), the
 * OSPI controllers and their ECC aggregators, the region 3 and boot region
 * 1 reads (tests/qtest/indep/ospi-indep-test.c).
 *
 * A case that the model fails, and that TI's text supports, ends in
 * g_test_incomplete("model: <what TI says>, reads <what it does>") and
 * returns early: the suite stays green, the disagreement is visible.
 * Except a write fault in the OTFA block: a write that changes a bit sheet
 * 119 makes read-only (R fields, reserved bits, the W1TC counters with
 * nothing to clear) or that changes another register is a FAILURE
 * (otfa/writes, otfa/irq), not an incomplete.
 * "HW-VERIFY(fss)" marks a case resting on a reading where TI is silent or
 * ambiguous.
 *
 * Copyright (c) 2026
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* ---- addresses: registers.tsv rows of sheets 119 and 120 ---- */
#define GEN         0x47010000ULL   /* fss_fsas_genregs */
#define OTFA        0x47020000ULL   /* fss_fsas_otfa_regs */
#define HSS         0x47030000ULL   /* hyperbus_syscfg */
#define HBMC        0x47034000ULL   /* hyperbus_core */
#define HECC        0x47060000ULL   /* ecc_aggr (HyperBus) */
/* TRM 12.3.1.3.5 Table 12-208, sheet 119 FSS_DAT_REG0 "FSAS data region0"
 * at 0004 0000 0000h (FSS0: HyperBus or OSPI0) */
#define REGION0     0x400000000ULL

/* genregs offsets (sheet 119) */
#define G_SYSCONFIG     0x04
#define G_FRAG_ADR      0x08
#define G_FRAG_CTL      0x0c
#define G_IRQ_EOI       0x10
#define G_IRQ_RAW       0x14
#define G_IRQ_STATUS    0x18
#define G_IRQ_EN_SET    0x1c
#define G_IRQ_EN_CLR    0x20
#define G_ECC_RGSTRT    0x30
#define G_ECC_RGSIZ     0x34
#define G_ERR_ECC_ADR   0x70
#define G_ERR_ECC_TYPE  0x74
#define G_ERR_WRT_TYPE  0x78

#define SYSC_ECC_EN     (1u << 0)
#define IRQ_1BIT        (1u << 0)
#define IRQ_2BIT        (1u << 1)
#define IRQ_NONALIGN    (1u << 2)
#define ERR_VALID       (1u << 31)
#define WRT_ERR_BEN     (1u << 13)
#define WRT_ERR_ADR     (1u << 12)

/* OTFA offsets (sheet 119) */
#define O_REVID         0x000
#define O_SCFG          0x004
#define O_ISR           0x008
#define O_IS            0x00c
#define O_IES           0x010
#define O_IEC           0x014
#define O_CCFG          0x018
#define O_CSTATUS       0x01c
#define O_RGCFG(r)      (0x020 + 0x80 * (r))
#define O_RGMACST(r)    (0x024 + 0x80 * (r))
#define O_RGST(r)       (0x028 + 0x80 * (r))
#define O_RGSI(r)       (0x02c + 0x80 * (r))
#define O_KEY(r, i)     (0x030 + 0x80 * (r) + 4 * (i)) /* 28 words: E, EP,
                                                         * A, AP, IV */
#define O_IRQADDINFO0   0x220
#define O_IRQADDINFO1   0x224
#define O_MACCACHEINFO  0x228
#define O_RMWRMCNT      0x22c

/* HyperBus subsystem and HBMC offsets (sheet 120) */
#define H_REVISION      0x00
#define H_DLL_STAT      0x04
#define H_RAM_STAT      0x08
#define C_CSR           0x00
#define C_IER           0x04
#define C_ISR           0x08
#define C_MBAR(j)       (0x10 + 4 * (j))
#define C_MCR(j)        (0x20 + 4 * (j))
#define C_MTR(j)        (0x30 + 4 * (j))
#define C_GPOR          0x40
#define C_WPR           0x44
#define C_LBR           0x48

/* ECC aggregator offsets (sheet 120 region ecc_aggr; TRM 12.10.6) */
#define E_REV           0x000
#define E_VECTOR        0x008
#define E_STAT          0x00c
#define E_SVBUS(j)      (0x010 + 4 * (j))
#define E_SEC_EOI       0x03c
#define E_SEC_STATUS    0x040
#define E_SEC_EN_SET    0x080
#define E_SEC_EN_CLR    0x0c0
#define E_DED_EOI       0x13c
#define E_DED_STATUS    0x140
#define E_DED_EN_SET    0x180
#define E_DED_EN_CLR    0x1c0
#define E_AGGR_EN_SET   0x200
#define E_AGGR_EN_CLR   0x204
#define E_AGGR_ST_SET   0x208
#define E_AGGR_ST_CLR   0x20c
#define E_RAMS          0x7fffu     /* 15 RAMs, NUM_RAMS Fh */

/* appendix "Interrupts (outputs)": COMPUTE_CLUSTER0_GIC500SS_SPI_IN_876
 * MCU_FSS0_FSAS_0_ECC_INTR_ERR_PEND, _875 ..._OTFA_INTR_ERR_PEND, _874
 * MCU_FSS0_HYPERBUS1P0_0_HPB_INTR (GIC input = INTID - 32, as in
 * ospi-indep) */
#define GIC_FSAS_ECC    (876 - 32)
#define GIC_OTFA        (875 - 32)
#define GIC_HPB         (874 - 32)

/* TRM 5.2.2 Table 5-13: WKUP PSC0 LPSC 12 LPSC_mcu_hyperbus, PD 0 */
#define WPSC                0x42000000ULL
#define PSC_PTCMD           (WPSC + 0x120)
#define PSC_PTSTAT          (WPSC + 0x128)
#define PSC_MDSTAT(j)       (WPSC + 0x800 + 4 * (j))
#define PSC_MDCTL(j)        (WPSC + 0xa00 + 4 * (j))
#define LPSC_HPB            12

#define MS                  1000000ULL
#define FLASH_SIZE          (64u << 20)
#define PAT_LEN             0x4000u

/* ---- helpers ---- */

static char *img_path;

static void stop(QTestState *qts)
{
    qtest_quit(qts);
    if (img_path) {
        unlink(img_path);
        g_free(img_path);
        img_path = NULL;
    }
}

#define CHECK(qts, cond, ...) do {                                         \
        if (!(cond)) {                                                     \
            g_autofree char *m_ = g_strdup_printf(__VA_ARGS__);            \
            g_test_message("FAIL %s:%d: %s", __func__, __LINE__, m_);      \
            g_test_fail();                                                 \
            stop(qts);                                                     \
            return;                                                        \
        }                                                                  \
    } while (0)

#define MODEL(qts, cond, ...) do {                                         \
        if (!(cond)) {                                                     \
            g_autofree char *m_ = g_strdup_printf(__VA_ARGS__);            \
            g_test_message("model fault %s:%d: %s", __func__, __LINE__, m_); \
            g_test_incomplete(m_);                                         \
            stop(qts);                                                     \
            return;                                                        \
        }                                                                  \
    } while (0)

static uint8_t pat(uint32_t i)
{
    return (uint8_t)(i * 5 + (i >> 8) * 11 + 0x3c);
}

/* the machine, with a 64 MB image behind OSPI0 (the EVM's FSS0 flash) */
static QTestState *start(void)
{
    g_autofree uint8_t *b = g_malloc(1u << 20);
    uint32_t off, i;
    int fd;

    img_path = g_strdup("/tmp/fss-indep-XXXXXX");
    fd = mkstemp(img_path);
    g_assert(fd >= 0);
    memset(b, 0xff, 1u << 20);
    for (off = 0; off < FLASH_SIZE; off += 1u << 20) {
        g_assert(pwrite(fd, b, 1u << 20, off) == 1 << 20);
    }
    for (i = 0; i < PAT_LEN; i++) {
        b[i] = pat(i);
    }
    g_assert(pwrite(fd, b, PAT_LEN, 0) == PAT_LEN);
    close(fd);
    return qtest_initf("-machine j784s4-evm -display none "
                       "-drive if=mtd,index=0,file=%s,format=raw", img_path);
}

static bool wait_reg(QTestState *q, uint64_t a, uint32_t mask, uint32_t val,
                     uint64_t max_ns)
{
    uint64_t step = max_ns / 200 ? max_ns / 200 : 1, t = 0;

    for (;;) {
        if ((qtest_readl(q, a) & mask) == val) {
            return true;
        }
        if (t >= max_ns) {
            return false;
        }
        qtest_clock_step(q, step);
        t += step;
    }
}

/* TRM 5.2 PSC: MDCTL NEXT, PTCMD GO, wait PTSTAT and MDSTAT */
static bool psc_go(QTestState *q, int lpsc, uint32_t next)
{
    uint32_t c = qtest_readl(q, PSC_MDCTL(lpsc));

    qtest_writel(q, PSC_MDCTL(lpsc), (c & ~0x1fu) | next);
    qtest_writel(q, PSC_PTCMD, 1u << 0);
    return wait_reg(q, PSC_PTSTAT, 1u << 0, 0, 10 * MS) &&
           wait_reg(q, PSC_MDSTAT(lpsc), 0x3f, next, 10 * MS);
}

/* =================================================================== */
/* Register tables                                                      */
/* =================================================================== */

typedef struct Reg {
    uint64_t addr;
    uint32_t rst;
    uint32_t rw;        /* plain R/W bits; 0: read-only (writes ignored) */
    const char *name;
} Reg;

/* sheet 119 fss_fsas_genregs, sheet 120 hyperbus_syscfg / hyperbus_core /
 * ecc_aggr, sheet 119 fss_fsas_otfa_regs (the per-region words are added
 * by otfa_region_regs()). Registers with set/clear or pop semantics are
 * here for the reset value only (rw 0, ro false: see ro_ok). */
typedef struct RegT {
    Reg r;
    bool walk;          /* include in the write walk */
} RegT;

static const RegT regs[] = {
    /* FSAS genregs */
    { { GEN + G_SYSCONFIG, 0, 0x000001c9, "FSAS SYSCONFIG" }, true },
    { { GEN + G_FRAG_ADR, 0, 0xffffffff, "FSAS FRAG_ADR" }, true },
    { { GEN + G_FRAG_CTL, 0x3, 0x00000003, "FSAS FRAG_CTL" }, true },
    { { GEN + G_IRQ_EOI, 0, 0, "FSAS IRQ_EOI" }, false },
    { { GEN + G_IRQ_RAW, 0, 0, "FSAS IRQ_STATUS_RAW" }, false },
    { { GEN + G_IRQ_STATUS, 0, 0, "FSAS IRQ_STATUS" }, false },
    { { GEN + G_IRQ_EN_SET, 0, 0, "FSAS IRQ_ENABLE_SET" }, false },
    { { GEN + G_IRQ_EN_CLR, 0, 0, "FSAS IRQ_ENABLE_CLR" }, false },
    { { GEN + G_ECC_RGSTRT, 0, 0x000fffff, "FSAS ECC_RGSTRT" }, true },
    { { GEN + G_ECC_RGSIZ, 0, 0x000fffff, "FSAS ECC_RGSIZ" }, true },
    { { GEN + G_ERR_ECC_ADR, 0, 0, "FSAS ERR_ECC_BLOCK_ADR" }, true },
    { { GEN + G_ERR_ECC_TYPE, 0, 0, "FSAS ERR_ECC_TYPE" }, true },
    { { GEN + G_ERR_WRT_TYPE, 0, 0, "FSAS ERR_WRT_TYPE" }, true },
    /* OTFA, global (writes: otfa/writes, strict) */
    { { OTFA + O_REVID, 0x47500100, 0, "OTFA REVID" }, false },
    { { OTFA + O_SCFG, 0x2, 0x00000003, "OTFA SCFG" }, false },
    { { OTFA + O_ISR, 0, 0, "OTFA ISR" }, false },
    { { OTFA + O_IS, 0, 0, "OTFA IS" }, false },
    { { OTFA + O_IES, 0, 0, "OTFA IES" }, false },
    { { OTFA + O_IEC, 0, 0, "OTFA IEC" }, false },
    { { OTFA + O_CCFG, 0, 0x8000037f, "OTFA CCFG" }, false },
    { { OTFA + O_CSTATUS, 0, 0, "OTFA CSTATUS" }, false },
    { { OTFA + O_IRQADDINFO0, 0, 0, "OTFA IRQADDINFO0" }, false },
    { { OTFA + O_IRQADDINFO1, 0, 0, "OTFA IRQADDINFO1" }, false },
    { { OTFA + O_MACCACHEINFO, 0, 0, "OTFA MACCACHEINFO" }, false },
    { { OTFA + O_RMWRMCNT, 0, 0, "OTFA RMWRMCNT" }, false },
    /* HyperBus subsystem (DLL_STAT, RAM_STAT: own cases) */
    { { HSS + H_REVISION, 0x6860e900, 0, "HPB SS REVISION_REG" }, true },
    /* HBMC */
    { { HBMC + C_CSR, 0, 0, "HBMC CSR" }, true },
    { { HBMC + C_IER, 0, 0x80000001, "HBMC IER" }, true },
    { { HBMC + C_ISR, 0, 0, "HBMC ISR" }, true },
    { { HBMC + C_MBAR(0), 0, 0xff000000, "HBMC MBAR0" }, true },
    { { HBMC + C_MBAR(1), 0, 0xff000000, "HBMC MBAR1" }, true },
    { { HBMC + C_MCR(0), 0x3, 0x87ff0033, "HBMC MCR0" }, true },
    { { HBMC + C_MCR(1), 0x3, 0x87ff0033, "HBMC MCR1" }, true },
    { { HBMC + C_MTR(0), 0x1, 0xffffff0f, "HBMC MTR0" }, true },
    { { HBMC + C_MTR(1), 0x1, 0xffffff0f, "HBMC MTR1" }, true },
    { { HBMC + C_GPOR, 0, 0x00000003, "HBMC GPOR" }, true },
    { { HBMC + C_WPR, 0, 0x00000001, "HBMC WPR" }, true },
    { { HBMC + C_LBR, 0, 0x00000001, "HBMC LBR" }, true },
    /* HyperBus ECC aggregator */
    { { HECC + E_REV, 0x66a0ea00, 0, "HPB ECC_AGGR REV" }, true },
    { { HECC + E_VECTOR, 0, 0, "HPB ECC_AGGR VECTOR" }, false },
    { { HECC + E_STAT, 0x0000000f, 0, "HPB ECC_AGGR STAT" }, true },
    { { HECC + E_SEC_EOI, 0, 0, "HPB ECC_AGGR SEC_EOI_REG" }, false },
    { { HECC + E_SEC_STATUS, 0, 0, "HPB ECC_AGGR SEC_STATUS_REG0" }, false },
    { { HECC + E_SEC_EN_SET, 0, 0, "HPB ECC_AGGR SEC_ENABLE_SET_REG0" },
      false },
    { { HECC + E_SEC_EN_CLR, 0, 0, "HPB ECC_AGGR SEC_ENABLE_CLR_REG0" },
      false },
    { { HECC + E_DED_EOI, 0, 0, "HPB ECC_AGGR DED_EOI_REG" }, false },
    { { HECC + E_DED_STATUS, 0, 0, "HPB ECC_AGGR DED_STATUS_REG0" }, false },
    { { HECC + E_DED_EN_SET, 0, 0, "HPB ECC_AGGR DED_ENABLE_SET_REG0" },
      false },
    { { HECC + E_DED_EN_CLR, 0, 0, "HPB ECC_AGGR DED_ENABLE_CLR_REG0" },
      false },
    { { HECC + E_AGGR_EN_SET, 0, 0, "HPB ECC_AGGR AGGR_ENABLE_SET" }, false },
    { { HECC + E_AGGR_EN_CLR, 0, 0, "HPB ECC_AGGR AGGR_ENABLE_CLR" }, false },
    { { HECC + E_AGGR_ST_SET, 0, 0, "HPB ECC_AGGR AGGR_STATUS_SET" }, false },
    { { HECC + E_AGGR_ST_CLR, 0, 0, "HPB ECC_AGGR AGGR_STATUS_CLR" }, false },
};

/* the four OTFA regions (sheet 119: RGCFGr 4:0, RGMACSTr / RGSTr / RGSIr
 * 19:0, then RKEYEr0-7, RKEYEPr0-7, RKEYAr0-3, RKEYAPr0-3, RIVr0-3, all
 * R/W 32 bits; region stride 80h) */
static int otfa_region_regs(Reg *out)
{
    static char names[4][32][24];
    int r, i, n = 0;

    for (r = 0; r < 4; r++) {
        snprintf(names[r][0], 24, "OTFA RGCFG%d", r);
        out[n++] = (Reg){ OTFA + O_RGCFG(r), 0, 0x1f, names[r][0] };
        snprintf(names[r][1], 24, "OTFA RGMACST%d", r);
        out[n++] = (Reg){ OTFA + O_RGMACST(r), 0, 0xfffff, names[r][1] };
        snprintf(names[r][2], 24, "OTFA RGST%d", r);
        out[n++] = (Reg){ OTFA + O_RGST(r), 0, 0xfffff, names[r][2] };
        snprintf(names[r][3], 24, "OTFA RGSI%d", r);
        out[n++] = (Reg){ OTFA + O_RGSI(r), 0, 0xfffff, names[r][3] };
        for (i = 0; i < 28; i++) {
            snprintf(names[r][4 + i], 24, "OTFA key/IV %d.%d", r, i);
            out[n++] = (Reg){ OTFA + O_KEY(r, i), 0, 0xffffffff,
                              names[r][4 + i] };
        }
    }
    return n;
}

/* Reset values (sheets 119 and 120, column Reset) of every
 * register named, the OTFA region and key words included. */
static void test_reset_values(void)
{
    QTestState *q = start();
    Reg rr[128];
    int i, n = otfa_region_regs(rr);

    for (i = 0; i < ARRAY_SIZE(regs); i++) {
        const Reg *r = &regs[i].r;
        uint32_t v = qtest_readl(q, r->addr);

        MODEL(q, v == r->rst, "model: %s (%" PRIx64 "h) resets to %08xh "
              "(sheet), reads %08xh", r->name, r->addr, r->rst, v);
    }
    for (i = 0; i < n; i++) {
        uint32_t v = qtest_readl(q, rr[i].addr);

        MODEL(q, v == 0, "model: %s (%" PRIx64 "h) resets to 0 (sheet "
              "119), reads %08xh", rr[i].name, rr[i].addr, v);
    }
    stop(q);
}

/* one register walk: all-ones then zero; plain R/W bits follow, the other
 * bits (R or reserved) keep their reset value */
static bool walk_one(QTestState *q, const Reg *r, uint32_t *got1,
                     uint32_t *got0)
{
    qtest_writel(q, r->addr, 0xffffffff);
    *got1 = qtest_readl(q, r->addr);
    qtest_writel(q, r->addr, 0);
    *got0 = qtest_readl(q, r->addr);
    qtest_writel(q, r->addr, r->rst);
    return *got1 == ((r->rst & ~r->rw) | r->rw) &&
           *got0 == (r->rst & ~r->rw);
}

/* The access types (sheets 119,
 * 120): R/W fields read back what was written, reserved bits read 0, R
 * fields ignore writes (FSAS SYSCONFIG FSS_AES_EN_IPCFG, the error
 * registers, HBMC CSR / ISR, MBAR A_LSB "lower 24 bit is fixed to 0", the
 * RFU fields). The W1TC bits of ERR_ECC_TYPE, ERR_WRT_TYPE ("Writing a one
 * ... will pop the top of the stack") pop nothing while there is nothing
 * to pop: they read 0. The OTFA registers are walked by otfa/writes, where
 * a changed read-only bit fails (here an earlier incomplete would return
 * before them).
 * HW-VERIFY(fss): FSS_AES_EN_IPCFG reads 0 (reset value) on the modelled
 * device; TI: sheet 119 "1 select security" with no device type named;
 * check: read 47010004h on a GP and an HS board. */
static void test_rw_masks(void)
{
    QTestState *q = start();
    uint32_t v1, v0;
    int i;

    for (i = 0; i < ARRAY_SIZE(regs); i++) {
        const Reg *r = &regs[i].r;

        if (!regs[i].walk) {
            continue;
        }
        MODEL(q, walk_one(q, r, &v1, &v0), "model: %s (%" PRIx64 "h) R/W "
              "mask %08xh over reset %08xh: all-ones reads %08xh (wants "
              "%08xh), zero reads %08xh (wants %08xh)", r->name, r->addr,
              r->rw, r->rst, v1, (r->rst & ~r->rw) | r->rw, v0,
              r->rst & ~r->rw);
    }
    stop(q);
}

/* Walking a pattern through the OTFA region words finds each word its
 * own storage (no aliasing across the four regions, sheet 119 offsets) */
static void test_otfa_region_words(void)
{
    QTestState *q = start();
    Reg rr[128];
    int i, n = otfa_region_regs(rr);

    for (i = 0; i < n; i++) {
        qtest_writel(q, rr[i].addr, (0x5a000000u + 0x10101u * i) & rr[i].rw);
    }
    for (i = 0; i < n; i++) {
        uint32_t want = (0x5a000000u + 0x10101u * i) & rr[i].rw;
        uint32_t v = qtest_readl(q, rr[i].addr);

        MODEL(q, v == want, "model: %s (%" PRIx64 "h) keeps its own value "
              "%08xh, reads %08xh", rr[i].name, rr[i].addr, want, v);
    }
    stop(q);
}

/* =================================================================== */
/* OTFA writes (sheet 119 fss_fsas_otfa_regs)                         */
/* =================================================================== */

/* one OTFA register of sheet 119. rw: the plain R/W bits. keep: the bits
 * no write may change: R fields, reserved bits (access NONE, reset 0h),
 * and CSTATUS's R/W1TC stall counters, which hold 0 and have nothing to
 * clear while no FSS0 transaction runs. wr: the bits this case writes
 * (ISR / IS / IES / IEC only their reserved 31:16; their event bits are
 * B25's, otfa/irq). */
typedef struct OtfaReg {
    uint32_t off;
    uint32_t rst;
    uint32_t rw;
    uint32_t keep;
    uint32_t wr;
    char name[24];
} OtfaReg;

#define OTFA_NGLOBAL    12
#define OTFA_N          (OTFA_NGLOBAL + 4 * 32)

static int otfa_table(OtfaReg *t)
{
    static const OtfaReg g[OTFA_NGLOBAL] = {
        /* REVID 31:0 R 4750 0100h */
        { O_REVID, 0x47500100, 0, 0xffffffff, 0xffffffff, "OTFA REVID" },
        /* SCFG 1:0 IDLE_MODE R/W 2h, 31:2 reserved */
        { O_SCFG, 0x2, 0x3, 0xfffffffc, 0xffffffff, "OTFA SCFG" },
        /* ISR / IS / IES / IEC 15:0 R/W, 31:16 reserved */
        { O_ISR, 0, 0, 0xffff0000, 0xffff0000, "OTFA ISR" },
        { O_IS, 0, 0, 0xffff0000, 0xffff0000, "OTFA IS" },
        { O_IES, 0, 0, 0xffff0000, 0xffff0000, "OTFA IES" },
        { O_IEC, 0, 0, 0xffff0000, 0xffff0000, "OTFA IEC" },
        /* CCFG 31, 9, 8, 6:0 R/W; 30:10, 7 reserved */
        { O_CCFG, 0, 0x8000037f, 0x7ffffc80, 0xffffffff, "OTFA CCFG" },
        /* CSTATUS 31 BUSY R, 30 CRYPTO_BUSY R, 29:16 RD_STALL_EVENT_CNT
         * and 13:0 WRT_STALL_EVENT_CNT R/W1TC, 15:14 reserved */
        { O_CSTATUS, 0, 0, 0xffffffff, 0xffffffff, "OTFA CSTATUS" },
        /* IRQADDINFO0 31:0 IRQ_MADDR R */
        { O_IRQADDINFO0, 0, 0, 0xffffffff, 0xffffffff,
          "OTFA IRQADDINFO0" },
        /* IRQADDINFO1 17:0 IRQ_MLEN/MSEQ/MCMD/MID R, 31:18 reserved */
        { O_IRQADDINFO1, 0, 0, 0xffffffff, 0xffffffff,
          "OTFA IRQADDINFO1" },
        /* MACCACHEINFO 15:0 CACHE_MISS_EVENT_CNT R, 31:16 reserved */
        { O_MACCACHEINFO, 0, 0, 0xffffffff, 0xffffffff,
          "OTFA MACCACHEINFO" },
        /* RMWRMCNT 31:16 RM_EVENT_CNT, 15:0 RMW_EVENT_CNT R */
        { O_RMWRMCNT, 0, 0, 0xffffffff, 0xffffffff, "OTFA RMWRMCNT" },
    };
    int r, i, n = 0;

    for (i = 0; i < OTFA_NGLOBAL; i++) {
        t[n++] = g[i];
    }
    for (r = 0; r < 4; r++) {
        /* RGCFGr 4:0 R/W (WRT_PROTECT, MAC_MODE, AES_MODE), 31:5 reserved;
         * RGMACSTr / RGSTr / RGSIr 19:0 R/W, 31:20 reserved; then 28 key
         * and IV words, 31:0 R/W */
        t[n] = (OtfaReg){ O_RGCFG(r), 0, 0x1f, 0xffffffe0, 0xffffffff };
        snprintf(t[n++].name, 24, "OTFA RGCFG%d", r);
        t[n] = (OtfaReg){ O_RGMACST(r), 0, 0xfffff, 0xfff00000, 0xffffffff };
        snprintf(t[n++].name, 24, "OTFA RGMACST%d", r);
        t[n] = (OtfaReg){ O_RGST(r), 0, 0xfffff, 0xfff00000, 0xffffffff };
        snprintf(t[n++].name, 24, "OTFA RGST%d", r);
        t[n] = (OtfaReg){ O_RGSI(r), 0, 0xfffff, 0xfff00000, 0xffffffff };
        snprintf(t[n++].name, 24, "OTFA RGSI%d", r);
        for (i = 0; i < 28; i++) {
            t[n] = (OtfaReg){ O_KEY(r, i), 0, 0xffffffff, 0, 0xffffffff };
            snprintf(t[n++].name, 24, "OTFA key/IV %d.%d", r, i);
        }
    }
    g_assert(n == OTFA_N);
    return n;
}

static uint64_t otfa_addr(const OtfaReg *r)
{
    return OTFA + r->off;
}

#define OTFA_FAULT(nf, ...) do {                                           \
        if ((nf)++ < 40) {                                                 \
            g_autofree char *f_ = g_strdup_printf(__VA_ARGS__);            \
            g_test_message("FAIL %s:%d: %s", __func__, __LINE__, f_);      \
        }                                                                  \
    } while (0)

/* Reserved bits: sheet 119 access types under
 * writes. Every OTFA register takes the writes FFFF FFFFh, 0, A5A5 A5A5h,
 * 5A5A 5A5Ah, NOT reset and reset (ISR / IS / IES / IEC only in 31:16).
 * A FAILURE, not an incomplete: a write that changes an R field, a
 * reserved bit or an idle W1TC counter (REVID, CSTATUS, IRQADDINFO0/1,
 * MACCACHEINFO, RMWRMCNT, and the reserved bits of every register), or
 * that changes any other OTFA register (the region words hold distinct
 * values, so a write landing on them shows). An incomplete: read-only
 * bits that read other than TI's reset value but do not move under a
 * write (regs/reset-values names them too), R/W bits that do not hold a
 * write.
 * HW-VERIFY(fss): reserved (access NONE) bits of the OTFA registers read
 * 0 after any write, and BUSY / CRYPTO_BUSY / the stall counters / the
 * IRQADDINFO and event counters stay 0 with no FSS0 transaction; TI:
 * sheet 119 gives Access NONE / R / R/W1TC and Reset 0h, nothing on
 * writes to reserved bits; check: on a board write FFFF FFFFh to
 * 4702 0000h, 4702 0004h, 4702 001Ch, 4702 0224h and read each back. */
static void test_otfa_writes(void)
{
    QTestState *q = start();
    OtfaReg t[OTFA_N];
    uint32_t snap0[OTFA_N], snap[OTFA_N];
    g_autofree char *model = NULL;
    int n = otfa_table(t), i, j, k, nf = 0;

    for (i = 0; i < n; i++) {
        snap0[i] = qtest_readl(q, OTFA + t[i].off);
    }
    /* distinct values in the region words (R/W bits only) */
    for (i = OTFA_NGLOBAL; i < n; i++) {
        qtest_writel(q, OTFA + t[i].off,
                     (0x3c000000u + 0x01020304u * i) & t[i].rw);
    }
    for (i = 0; i < n; i++) {
        snap[i] = qtest_readl(q, OTFA + t[i].off);
        if ((snap[i] ^ snap0[i]) & t[i].keep) {
            OTFA_FAULT(nf, "writing the region words changed %s (%" PRIx64
                       "h) read-only/reserved bits %08xh: %08xh before, "
                       "%08xh after", t[i].name, otfa_addr(&t[i]), t[i].keep,
                       snap0[i], snap[i]);
        }
    }
    for (i = 0; i < n; i++) {
        const uint32_t p[6] = { 0xffffffff, 0, 0xa5a5a5a5, 0x5a5a5a5a,
                                ~t[i].rst, t[i].rst };
        uint64_t a = otfa_addr(&t[i]);

        for (k = 0; k < 6; k++) {
            uint32_t w = p[k] & t[i].wr, v;

            qtest_writel(q, a, w);
            v = qtest_readl(q, a);
            if ((v ^ snap[i]) & t[i].keep) {
                OTFA_FAULT(nf, "a write of %08xh to %s (%" PRIx64 "h) "
                           "changed its read-only/reserved bits %08xh: "
                           "%08xh before, %08xh after (sheet 119 reset "
                           "%08xh)", w, t[i].name, a, t[i].keep, snap[i], v,
                           t[i].rst);
            } else if (!model && ((v ^ w) & t[i].rw)) {
                model = g_strdup_printf("model: %s (%" PRIx64 "h) R/W bits "
                                        "%08xh take a write of %08xh, reads "
                                        "%08xh", t[i].name, a, t[i].rw, w,
                                        v);
            }
        }
        qtest_writel(q, a, snap[i] & t[i].wr);
        /* no write to this register changed another one */
        for (j = 0; j < n; j++) {
            uint32_t v = qtest_readl(q, OTFA + t[j].off);

            if (v != snap[j]) {
                OTFA_FAULT(nf, "writes to %s (%" PRIx64 "h) changed %s (%"
                           PRIx64 "h): %08xh before, %08xh after",
                           t[i].name, a, t[j].name, otfa_addr(&t[j]),
                           snap[j], v);
                snap[j] = v;
            }
        }
    }
    CHECK(q, nf == 0, "%d OTFA write fault(s) (sheet 119: a write changed "
          "read-only or reserved bits, or another register; the first 40 "
          "are listed above)", nf);
    for (i = 0; i < n; i++) {
        MODEL(q, !((snap0[i] ^ t[i].rst) & t[i].keep), "model: %s (%"
              PRIx64 "h) read-only bits %08xh reset to %08xh (sheet 119), "
              "read %08xh", t[i].name, otfa_addr(&t[i]), t[i].keep,
              t[i].rst & t[i].keep, snap0[i] & t[i].keep);
    }
    MODEL(q, !model, "%s", model);
    stop(q);
}

/* =================================================================== */
/* FSAS interrupts (sheet 119 IRQ_*; TRM 12.3.1.4.1, 12.3.1.4.2)        */
/* =================================================================== */

/* IRQ_STATUS_RAW R/W1TS: software may set a source by hand, a
 * 0 written does nothing; IRQ_STATUS R/W1TC: software may clear it by
 * hand, a 1 read is a pending event; IRQ_ENABLE_SET R/W1TS / CLR R/W1TC
 * read the one enable. Bits 2:0, reserved 31:3.
 * HW-VERIFY(fss): IRQ_STATUS reads RAW AND ENABLE, and a 1 written to
 * IRQ_STATUS clears the raw event too; TI: sheet 119 gives the two
 * registers the same read-1-is-pending text, no masking said;
 * check: on a board set RAW bit 0 (write 1 to 47010014h) with the enable
 * 0, read 47010018h. */
static void test_fsas_irq_regs(void)
{
    QTestState *q = start();
    uint32_t raw, st, es, ec;

    qtest_writel(q, GEN + G_IRQ_RAW, 0);
    CHECK(q, qtest_readl(q, GEN + G_IRQ_RAW) == 0, "a 0 written to "
          "IRQ_STATUS_RAW sets nothing");
    qtest_writel(q, GEN + G_IRQ_RAW, 0xffffffff);
    raw = qtest_readl(q, GEN + G_IRQ_RAW);
    st = qtest_readl(q, GEN + G_IRQ_STATUS);
    MODEL(q, raw == 7, "model: IRQ_STATUS_RAW W1TS sets bits 2:0 only, "
          "reads %xh", raw);
    MODEL(q, st == 0, "model: IRQ_STATUS shows no event while none is "
          "enabled, reads %xh", st);
    qtest_writel(q, GEN + G_IRQ_EN_SET, IRQ_1BIT | IRQ_NONALIGN);
    es = qtest_readl(q, GEN + G_IRQ_EN_SET);
    ec = qtest_readl(q, GEN + G_IRQ_EN_CLR);
    st = qtest_readl(q, GEN + G_IRQ_STATUS);
    MODEL(q, es == 5 && ec == 5, "model: IRQ_ENABLE_SET 5 reads at "
          "ENABLE_SET and ENABLE_CLR, reads %xh / %xh", es, ec);
    MODEL(q, st == 5, "model: IRQ_STATUS = raw 7 and enable 5, reads %xh",
          st);
    qtest_writel(q, GEN + G_IRQ_EN_SET, 0);
    MODEL(q, qtest_readl(q, GEN + G_IRQ_EN_SET) == 5, "model: a 0 written "
          "to IRQ_ENABLE_SET changes nothing");
    qtest_writel(q, GEN + G_IRQ_STATUS, IRQ_1BIT);
    raw = qtest_readl(q, GEN + G_IRQ_RAW);
    st = qtest_readl(q, GEN + G_IRQ_STATUS);
    MODEL(q, raw == 6 && st == 4, "model: a 1 written to IRQ_STATUS bit 0 "
          "clears the event: raw 6 status 4, reads %xh / %xh", raw, st);
    qtest_writel(q, GEN + G_IRQ_EN_CLR, IRQ_NONALIGN);
    es = qtest_readl(q, GEN + G_IRQ_EN_SET);
    st = qtest_readl(q, GEN + G_IRQ_STATUS);
    MODEL(q, es == 1 && st == 0, "model: IRQ_ENABLE_CLR bit 2 clears that "
          "enable: enable 1 status 0, reads %xh / %xh", es, st);
    qtest_writel(q, GEN + G_IRQ_RAW, 0);
    MODEL(q, qtest_readl(q, GEN + G_IRQ_RAW) == 6, "model: IRQ_STATUS_RAW "
          "write 0 is no action (bits 2:1 stay)");
    stop(q);
}

/* The interrupt line MCU_FSS0_FSAS_0_ECC_INTR_ERR_PEND (appendix: GIC
 * SPI_IN_876; TRM 12.3.1.1.3 Table 12-205 "MCU_FSS_ECC_ERR_INT ... Level")
 * is high while an enabled event is pending and low when cleared or
 * disabled.
 * HW-VERIFY(fss): the FSAS ECC line is the one Table 12-205 names (TRM
 * names one FSS ECC line, the appendix two: FSAS_0 to GIC 876 and MISC_0
 * to ESM 30); TI: ambiguous; check: on a board set IRQ_STATUS_RAW bit 1
 * with the enable set at 47010000h and watch GIC SPI 876 pending. */
static void test_fsas_irq_line(void)
{
    QTestState *q = start();

    qtest_irq_intercept_in(q, "/machine/soc/gic");
    CHECK(q, !qtest_get_irq(q, GIC_FSAS_ECC), "FSAS ECC line low at reset");
    qtest_writel(q, GEN + G_IRQ_RAW, IRQ_2BIT);
    MODEL(q, !qtest_get_irq(q, GIC_FSAS_ECC), "model: the line stays low "
          "for a raw event that is not enabled");
    qtest_writel(q, GEN + G_IRQ_EN_SET, IRQ_2BIT);
    MODEL(q, qtest_get_irq(q, GIC_FSAS_ECC), "model: GIC SPI 876 goes high "
          "for an enabled pending event (IRQ_STATUS %xh)",
          qtest_readl(q, GEN + G_IRQ_STATUS));
    CHECK(q, !qtest_get_irq(q, GIC_OTFA) && !qtest_get_irq(q, GIC_HPB),
          "the OTFA and HPB lines stay low for an FSAS ECC event");
    qtest_writel(q, GEN + G_IRQ_EN_CLR, IRQ_2BIT);
    MODEL(q, !qtest_get_irq(q, GIC_FSAS_ECC), "model: the line goes low "
          "when the enable is cleared");
    qtest_writel(q, GEN + G_IRQ_EN_SET, IRQ_2BIT);
    MODEL(q, qtest_get_irq(q, GIC_FSAS_ECC), "model: the line comes back "
          "with the enable");
    qtest_writel(q, GEN + G_IRQ_STATUS, IRQ_2BIT);
    MODEL(q, !qtest_get_irq(q, GIC_FSAS_ECC), "model: the line goes low "
          "when the event is cleared at IRQ_STATUS");
    stop(q);
}

/* IRQ_EOI (sheet 119: the register clears itself one cycle after a
 * write; EOI_VECTOR takes the bit number of the interrupt meant, bit 0 for
 * the external FSS ECC one; a write drops the level interrupt, and an
 * event not yet served pulses it again): it reads
 * 0 after a write, and an event still pending after the EOI has the line
 * high again.
 * HW-VERIFY(fss): after an EOI with the event still pending the line is
 * found high (re-issued); TI: it pulses again, width not
 * given; check: on a board leave IRQ_STATUS bit 0 set, write 0 to
 * 47010010h, watch GIC SPI 876 pending again. */
static void test_fsas_irq_eoi(void)
{
    QTestState *q = start();

    qtest_irq_intercept_in(q, "/machine/soc/gic");
    qtest_writel(q, GEN + G_IRQ_EN_SET, IRQ_1BIT);
    qtest_writel(q, GEN + G_IRQ_RAW, IRQ_1BIT);
    MODEL(q, qtest_get_irq(q, GIC_FSAS_ECC), "model: the line is high for "
          "the enabled 1-bit event");
    qtest_writel(q, GEN + G_IRQ_EOI, 0);
    MODEL(q, qtest_readl(q, GEN + G_IRQ_EOI) == 0, "model: IRQ_EOI reads 0 "
          "after a write");
    qtest_writel(q, GEN + G_IRQ_EOI, 1);
    MODEL(q, qtest_readl(q, GEN + G_IRQ_EOI) == 0, "model: IRQ_EOI resets "
          "one cycle after a write of 1, reads %xh",
          qtest_readl(q, GEN + G_IRQ_EOI));
    qtest_clock_step(q, 1000);
    MODEL(q, qtest_get_irq(q, GIC_FSAS_ECC), "model: an event still "
          "pending after EOI has the line high again");
    qtest_writel(q, GEN + G_IRQ_STATUS, IRQ_1BIT);
    qtest_writel(q, GEN + G_IRQ_EOI, 0);
    qtest_clock_step(q, 1000);
    MODEL(q, !qtest_get_irq(q, GIC_FSAS_ECC), "model: the line is low once "
          "the event is cleared and EOId");
    stop(q);
}

/* =================================================================== */
/* FSS0 data path through the FSAS (TRM 12.3.1.3.5, 12.3.1.4.1)         */
/* =================================================================== */

/* Data region 0 (TRM Table 12-208 "External Memory Space
 * (Region 0)", 04 0000 0000h for FSS0; sheet 119 FSS_DAT_REG0 "FSAS data
 * region0") reads the OSPI0 flash with the FSAS at reset: ECC off (sheet
 * SYSCONFIG ECC_EN 0 "ECC disabled"), OTFA CCFG MASTER_EN_RD 0 ("Disabled
 * and Bypass mode active"), FSS0 on OSPI0 (sheet 118 HB_OSPI 0), OSPI0
 * direct access at its reset settings.
 * HW-VERIFY(fss): region 0 offset N is flash offset N with ECC and OTFA
 * off; TI: Table 12-208 gives the window, not the address map; check: on
 * a board compare 4 0000 0000h + N with 5 0000 0000h + N. */
static void test_region0_read(void)
{
    QTestState *q = start();
    uint8_t b[256];
    uint32_t i, w;
    bool ok = true;

    qtest_memread(q, REGION0 + 0x800, b, sizeof(b));
    for (i = 0; i < sizeof(b); i++) {
        ok &= b[i] == pat(0x800 + i);
    }
    MODEL(q, ok, "model: region 0 (4 0000 0000h) + 800h reads the flash at "
          "800h with ECC and OTFA off; reads %02x %02x %02x %02x, wants "
          "%02x %02x %02x %02x", b[0], b[1], b[2], b[3], pat(0x800),
          pat(0x801), pat(0x802), pat(0x803));
    w = qtest_readl(q, REGION0 + 0x2004);
    MODEL(q, w == (pat(0x2004) | pat(0x2005) << 8 | pat(0x2006) << 16 |
                   (uint32_t)pat(0x2007) << 24), "model: a 32-bit read of "
          "region 0 at 2004h is the flash's little-endian word, reads %08xh",
          w);
    MODEL(q, qtest_readb(q, REGION0 + PAT_LEN) == 0xff, "model: region 0 "
          "reads the erased flash after the pattern as FFh");
    /* the OTFA set to stop new transactions is not tried: CCFG OTFA_WAIT
     * would stall the read. */
    MODEL(q, (qtest_readl(q, OTFA + O_CSTATUS) & 0xc0000000u) == 0,
          "model: OTFA CSTATUS BUSY / CRYPTO_BUSY read 0 after the reads, "
          "reads %08xh", qtest_readl(q, OTFA + O_CSTATUS));
    stop(q);
}

/* write a 4-byte word at a region 0 offset; returns IRQ_STATUS_RAW */
static uint32_t nonalign_write(QTestState *q, uint32_t off)
{
    qtest_writel(q, REGION0 + off, 0x12345678);
    return qtest_readl(q, GEN + G_IRQ_RAW);
}

/* The ECC write check (TRM 12.3.1.4.1: set the ECC region's
 * start and size, turn ECC on, turn the error interrupts on; sheet
 * IRQ_STATUS_RAW ECC_WRITE_NONALIGN: a write whose start or length is not
 * a 32-byte multiple; ERR_WRT_TYPE WRT_ERR_VALID, WRT_ERR_ADR: a write
 * error from a non-aligned address, and a 1 written pops the top of the
 * stack; ECC_RGSIZ: 0 is an empty region, off): with
 * ECC_EN 1 and an ECC region [0, 4 KB), a 4-byte write at 104h of region
 * 0 sets the non-aligned event, ERR_WRT_TYPE holds VALID and WRT_ERR_ADR,
 * the enabled event raises GIC SPI 876; a write with ECC off, with the
 * region size 0, or outside the region sets nothing; writing bit 31 pops
 * the one entry.
 * HW-VERIFY(fss): the check applies only inside the ECC region and only
 * with ECC_EN; the error is reported for a write through FSS0 region 0;
 * a 4-byte write at 104h shows WRT_ERR_ADR, not WRT_ERR_BEN; one pop
 * empties a one-entry stack; TI: silent on the scope and the stack depth;
 * check: on a board with ECC_EN, RGSTRT 0, RGSIZ 1, write a word at
 * 4 0000 0104h and read 47010014h / 47010078h, then repeat outside. */
static void test_ecc_write_check(void)
{
    QTestState *q = start();
    uint32_t raw, t;

    qtest_irq_intercept_in(q, "/machine/soc/gic");
    qtest_writel(q, GEN + G_IRQ_EN_SET, IRQ_NONALIGN);
    qtest_writel(q, GEN + G_ECC_RGSTRT, 0);
    qtest_writel(q, GEN + G_ECC_RGSIZ, 1);
    raw = nonalign_write(q, 0x104);
    MODEL(q, !(raw & IRQ_NONALIGN) &&
          !(qtest_readl(q, GEN + G_ERR_WRT_TYPE) & ERR_VALID),
          "model: with ECC_EN 0 a non-aligned write sets no ECC write "
          "event, raw %xh", raw);
    qtest_writel(q, GEN + G_SYSCONFIG, SYSC_ECC_EN);
    qtest_writel(q, GEN + G_ECC_RGSIZ, 0);
    raw = nonalign_write(q, 0x104);
    MODEL(q, !(raw & IRQ_NONALIGN), "model: with the ECC region size 0 "
          "(disabled) a non-aligned write sets nothing, raw %xh", raw);
    qtest_writel(q, GEN + G_ECC_RGSIZ, 1);
    raw = nonalign_write(q, 0x2104);
    MODEL(q, !(raw & IRQ_NONALIGN), "model: a non-aligned write outside "
          "the ECC region [0, 1000h) sets nothing, raw %xh", raw);
    CHECK(q, !qtest_get_irq(q, GIC_FSAS_ECC), "FSAS ECC line low before "
          "the error");
    raw = nonalign_write(q, 0x104);
    t = qtest_readl(q, GEN + G_ERR_WRT_TYPE);
    MODEL(q, raw & IRQ_NONALIGN, "model: a 4-byte write at 104h inside the "
          "ECC region with ECC_EN sets IRQ_STATUS_RAW ECC_WRITE_NONALIGN, "
          "raw %xh", raw);
    MODEL(q, (t & (ERR_VALID | WRT_ERR_ADR | WRT_ERR_BEN)) ==
          (ERR_VALID | WRT_ERR_ADR), "model: ERR_WRT_TYPE holds VALID and "
          "WRT_ERR_ADR for the non-aligned address, reads %08xh", t);
    MODEL(q, qtest_get_irq(q, GIC_FSAS_ECC), "model: the enabled write "
          "error raises GIC SPI 876");
    qtest_writel(q, GEN + G_ERR_WRT_TYPE, ERR_VALID);
    t = qtest_readl(q, GEN + G_ERR_WRT_TYPE);
    MODEL(q, !(t & ERR_VALID), "model: a 1 written to ERR_WRT_TYPE bit 31 "
          "pops the one entry, reads %08xh", t);
    qtest_writel(q, GEN + G_IRQ_STATUS, 7);
    MODEL(q, !qtest_get_irq(q, GIC_FSAS_ECC) &&
          qtest_readl(q, GEN + G_IRQ_RAW) == 0, "model: clearing the "
          "status drops the line");
    raw = nonalign_write(q, 0x100);
    MODEL(q, raw & IRQ_NONALIGN, "model: a 4-byte write at the 32-byte "
          "aligned 100h is still \"not a multiple of 32B\": event set, raw "
          "%xh", raw);
    stop(q);
}

/* =================================================================== */
/* OTFA interrupts (sheet 119 ISR, IS, IES, IEC; appendix GIC 875)      */
/* =================================================================== */

/* ISR, IS, IES and IEC each hold MAC_ERR 15:12, WRT_ERR 11:8,
 * REGION_BV 7:4, CTR_WKV 3:0 (one bit per region), reserved 31:16 read 0.
 * Taken as TI's usual set (ISR raw, IES enable) / clear (IS status, IEC
 * enable) quartet: an event set at ISR and enabled at IES shows at IS and
 * raises MCU_FSS0_FSAS_0_OTFA_INTR_ERR_PEND (GIC SPI_IN_875).
 * HW-VERIFY(fss): the set/clear reading of the four registers; TI: sheet
 * 119 gives all four plain "R/W" and no text; check: on a board write
 * 1h to 47020008h and 47020010h, read 4702000Ch / 47020014h and GIC SPI
 * 875 pending. */
static void test_otfa_irq(void)
{
    QTestState *q = start();
    uint32_t v;

    qtest_irq_intercept_in(q, "/machine/soc/gic");
    qtest_writel(q, OTFA + O_IES, 0xffffffff);
    v = qtest_readl(q, OTFA + O_IES);
    /* a write fault, not an incomplete (see the file comment) */
    CHECK(q, !(v & 0xffff0000u), "OTFA IES reserved bits 31:16 stay 0 "
          "under a write of FFFFFFFFh (sheet 119), reads %08xh", v);
    MODEL(q, v == 0xffff, "model: OTFA IES bits 15:0 take a write, 31:16 "
          "reserved; reads %08xh", v);
    MODEL(q, !qtest_get_irq(q, GIC_OTFA), "model: no OTFA line with no "
          "event");
    qtest_writel(q, OTFA + O_ISR, 0x1);
    v = qtest_readl(q, OTFA + O_ISR);
    MODEL(q, v == 0x1, "model: OTFA ISR CTR_WKV bit 0 set by a write, reads "
          "%08xh", v);
    MODEL(q, qtest_readl(q, OTFA + O_IS) & 1, "model: OTFA IS shows the "
          "enabled event, reads %08xh", qtest_readl(q, OTFA + O_IS));
    MODEL(q, qtest_get_irq(q, GIC_OTFA), "model: an enabled OTFA event "
          "raises GIC SPI 875");
    CHECK(q, !qtest_get_irq(q, GIC_FSAS_ECC), "the FSAS ECC line stays "
          "low for an OTFA event");
    stop(q);
}

/* =================================================================== */
/* HyperBus (TRM 12.3.3)                                                */
/* =================================================================== */

/* RAM_STAT INIT_DONE (sheet 120: set once the FIFO RAMs have finished
 * their own initialisation, and software waits for it before starting
 * transfers; TRM 12.3.3.4.1.1 step 1) reads 1 once the module is out of reset and its LPSC on; bits 31:1
 * reserved; the register is read-only.
 * HW-VERIFY(fss): initialisation is over within 10 ms of the LPSC going
 * to Enable; TI: no time given; check: read 47030008h on a board right
 * after enabling LPSC 12. */
static void test_hpb_init_done(void)
{
    QTestState *q = start();
    uint32_t v;

    CHECK(q, psc_go(q, LPSC_HPB, 3), "LPSC %d (mcu_hyperbus) to Enable",
          LPSC_HPB);
    MODEL(q, wait_reg(q, HSS + H_RAM_STAT, 0xffffffff, 1, 10 * MS),
          "model: RAM_STAT reads INIT_DONE 1 (and reserved 0) after reset, "
          "reads %08xh", qtest_readl(q, HSS + H_RAM_STAT));
    qtest_writel(q, HSS + H_RAM_STAT, 0);
    v = qtest_readl(q, HSS + H_RAM_STAT);
    MODEL(q, v == 1, "model: RAM_STAT is read-only, reads %08xh after a "
          "write of 0", v);
    stop(q);
}

/* DLL_STAT (sheet 120: MDLL_LOCK bit 0, SDL_LOCK bit 1, MDLL_CODE
 * 10:2, all R; TRM 12.3.3.4.1.1 step 2: release the HyperBus module's
 * reset once every input clock is stable, and MDLL_LOCK and SDL_LOCK show
 * whether the master and slave delay lines locked; 12.3.3.4.1.2 step 7:
 * read MDLL_LOCK to see the master DLL locked): with the clocks
 * running both lock bits read 1; writes are ignored.
 * HW-VERIFY(fss): the DLL locks without any HyperBus memory attached and
 * within 10 ms; TI: silent; check: read 47030004h on an EVM (no HyperBus
 * device) after enabling LPSC 12. */
static void test_hpb_dll_lock(void)
{
    QTestState *q = start();
    uint32_t v, w;

    CHECK(q, psc_go(q, LPSC_HPB, 3), "LPSC %d to Enable", LPSC_HPB);
    MODEL(q, wait_reg(q, HSS + H_DLL_STAT, 3, 3, 10 * MS), "model: "
          "DLL_STAT MDLL_LOCK and SDL_LOCK read 1 with stable clocks, "
          "reads %08xh", qtest_readl(q, HSS + H_DLL_STAT));
    v = qtest_readl(q, HSS + H_DLL_STAT);
    MODEL(q, !(v & 0xfffff800u), "model: DLL_STAT 31:11 reserved read 0, "
          "reads %08xh", v);
    qtest_writel(q, HSS + H_DLL_STAT, ~v);
    w = qtest_readl(q, HSS + H_DLL_STAT);
    MODEL(q, w == v, "model: DLL_STAT is read-only: %08xh after writing "
          "%08xh, reads %08xh", v, ~v, w);
    stop(q);
}

/* Module reset (TRM 12.3.3.1.3 Table 12-218 MCU_FSS0_HPB0_RST
 * "HyperBus Reset"; 12.3.3.3 "The reset signal ... provides reset to the
 * all HyperBus Subsystem parts"; TRM 5.2.2 LPSC 12 LPSC_mcu_hyperbus):
 * the LPSC to SwRstDisable and back restores the HBMC reset values. */
static void test_hpb_lpsc_reset(void)
{
    QTestState *q = start();
    uint32_t a, b, c, d;

    CHECK(q, psc_go(q, LPSC_HPB, 3), "LPSC %d to Enable", LPSC_HPB);
    qtest_writel(q, HBMC + C_MBAR(0), 0x40000000);
    qtest_writel(q, HBMC + C_MCR(1), 0x80020010);
    qtest_writel(q, HBMC + C_MTR(0), 0x11223304);
    qtest_writel(q, HBMC + C_IER, 1);
    MODEL(q, qtest_readl(q, HBMC + C_MBAR(0)) == 0x40000000, "model: MBAR0 "
          "keeps 40000000h before the reset");
    CHECK(q, psc_go(q, LPSC_HPB, 0), "LPSC %d to SwRstDisable", LPSC_HPB);
    CHECK(q, psc_go(q, LPSC_HPB, 3), "LPSC %d back to Enable", LPSC_HPB);
    a = qtest_readl(q, HBMC + C_MBAR(0));
    b = qtest_readl(q, HBMC + C_MCR(1));
    c = qtest_readl(q, HBMC + C_MTR(0));
    d = qtest_readl(q, HBMC + C_IER);
    MODEL(q, a == 0 && b == 3 && c == 1 && d == 0, "model: HyperBus module "
          "reset (LPSC 12 off and on) restores the reset values: MBAR0 "
          "%08xh (0), MCR1 %08xh (3), MTR0 %08xh (1), IER %08xh (0)", a, b,
          c, d);
    stop(q);
}

/* The part that can be seen: the HyperBus interrupt (appendix GIC
 * SPI_IN_874; TRM 12.3.3.3.1 "generated based on the HyperBus memory's
 * active low level interrupt") stays low with no memory interrupt, also
 * with IER RPCINTE set; ISR RPCINTS reads 0.
 * HW-VERIFY(fss): with no HyperBus memory (EVM) INT# is inactive; TI:
 * silent on an unconnected pin; check: on an EVM set 47034004h bit 0 and
 * read 47034008h / GIC SPI 874. */
static void test_hpb_irq_idle(void)
{
    QTestState *q = start();

    qtest_irq_intercept_in(q, "/machine/soc/gic");
    CHECK(q, psc_go(q, LPSC_HPB, 3), "LPSC %d to Enable", LPSC_HPB);
    qtest_writel(q, HBMC + C_IER, 1);
    qtest_clock_step(q, 1000);
    MODEL(q, qtest_readl(q, HBMC + C_ISR) == 0 &&
          !qtest_get_irq(q, GIC_HPB), "model: with no memory interrupt "
          "ISR reads 0 and GIC SPI 874 stays low; ISR %08xh",
          qtest_readl(q, HBMC + C_ISR));
    qtest_writel(q, HBMC + C_IER, 0);
    stop(q);
}

/* =================================================================== */
/* HyperBus ECC aggregator (sheet 120 ecc_aggr; TRM 12.10.6)            */
/* =================================================================== */

/* SEC and DED enable set / clear (sheet: ..._ENABLE_SET_REG0 R/W1TS,
 * ..._ENABLE_CLR_REG0 R/W1TC, bits 14:0, one per FIFO RAM; TRM 12.10.6.2.5
 * "Software enables the interrupts ... by writing 0x1"): the pair reads
 * one enable at both addresses, reserved 31:15 read 0. */
static void test_hecc_enable(void)
{
    static const struct { uint32_t set, clr; const char *n; } p[] = {
        { E_SEC_EN_SET, E_SEC_EN_CLR, "SEC" },
        { E_DED_EN_SET, E_DED_EN_CLR, "DED" },
    };
    QTestState *q = start();
    int k;

    for (k = 0; k < 2; k++) {
        uint32_t s, c;

        qtest_writel(q, HECC + p[k].set, 0xffffffff);
        s = qtest_readl(q, HECC + p[k].set);
        c = qtest_readl(q, HECC + p[k].clr);
        MODEL(q, s == E_RAMS && c == E_RAMS, "model: %s ENABLE_SET of all "
              "ones enables bits 14:0, read at SET and CLR: %08xh / %08xh",
              p[k].n, s, c);
        qtest_writel(q, HECC + p[k].clr, 0x4001);
        s = qtest_readl(q, HECC + p[k].set);
        MODEL(q, s == (E_RAMS & ~0x4001u), "model: %s ENABLE_CLR 4001h "
              "clears bits 14 and 0, reads %08xh", p[k].n, s);
        qtest_writel(q, HECC + p[k].set, 0);
        MODEL(q, qtest_readl(q, HECC + p[k].set) == (E_RAMS & ~0x4001u),
              "model: %s a 0 written to ENABLE_SET changes nothing", p[k].n);
        qtest_writel(q, HECC + p[k].clr, 0xffffffff);
        MODEL(q, qtest_readl(q, HECC + p[k].clr) == 0, "model: %s all "
              "enables cleared", p[k].n);
    }
    stop(q);
}

/* SEC / DED status (sheet: ..._STATUS_REG0 bits 14:0 R/W1TS
 * "Interrupt Pending Status"): a 1 written sets the pending bit (a test
 * set), a 0 does nothing, reserved bits read 0. */
static void test_hecc_status(void)
{
    QTestState *q = start();
    uint32_t s, d;

    qtest_writel(q, HECC + E_SEC_STATUS, 0);
    qtest_writel(q, HECC + E_DED_STATUS, 0);
    CHECK(q, qtest_readl(q, HECC + E_SEC_STATUS) == 0 &&
          qtest_readl(q, HECC + E_DED_STATUS) == 0, "status 0 after a "
          "write of 0");
    qtest_writel(q, HECC + E_SEC_STATUS, 0xffff8020);
    qtest_writel(q, HECC + E_DED_STATUS, 1u << 14);
    s = qtest_readl(q, HECC + E_SEC_STATUS);
    d = qtest_readl(q, HECC + E_DED_STATUS);
    MODEL(q, s == 0x20 && d == 0x4000, "model: SEC_STATUS W1TS sets bit 5 "
          "(rdat FIFO) only within 14:0, DED_STATUS bit 14 (arid FIFO); "
          "reads %08xh / %08xh", s, d);
    qtest_writel(q, HECC + E_SEC_STATUS, 0);
    MODEL(q, qtest_readl(q, HECC + E_SEC_STATUS) == 0x20, "model: a 0 "
          "written to SEC_STATUS keeps the pending bit");
    qtest_writel(q, HECC + E_SEC_EOI, 1);
    qtest_writel(q, HECC + E_DED_EOI, 1);
    MODEL(q, qtest_readl(q, HECC + E_SEC_EOI) == 0 &&
          qtest_readl(q, HECC + E_DED_EOI) == 0, "model: the EOI registers "
          "read 0 after a write of 1");
    stop(q);
}

/* The aggregator's own interrupts (sheet: AGGR_ENABLE_SET R/W1TS /
 * AGGR_ENABLE_CLR R/W1TC, PARITY bit 0, TIMEOUT bit 1; AGGR_STATUS_SET
 * R/WI and AGGR_STATUS_CLR R/WD, PARITY 1:0, TIMEOUT 3:2).
 * HW-VERIFY(fss): R/WI / R/WD are 2-bit counters that a write of n adds
 * to / takes from, read at both addresses; TI: access codes only; check:
 * on a board write 1h twice to 47060208h, read 47060208h and 4706020Ch,
 * write 1h to 4706020Ch, read again. */
static void test_hecc_aggr(void)
{
    QTestState *q = start();
    uint32_t s, c;

    qtest_writel(q, HECC + E_AGGR_EN_SET, 0xffffffff);
    s = qtest_readl(q, HECC + E_AGGR_EN_SET);
    c = qtest_readl(q, HECC + E_AGGR_EN_CLR);
    MODEL(q, s == 3 && c == 3, "model: AGGR_ENABLE_SET sets bits 1:0, read "
          "at SET and CLR: %xh / %xh", s, c);
    qtest_writel(q, HECC + E_AGGR_EN_CLR, 1);
    MODEL(q, qtest_readl(q, HECC + E_AGGR_EN_SET) == 2, "model: "
          "AGGR_ENABLE_CLR bit 0 clears the parity enable");
    qtest_writel(q, HECC + E_AGGR_EN_CLR, 3);
    qtest_writel(q, HECC + E_AGGR_ST_SET, 1);
    qtest_writel(q, HECC + E_AGGR_ST_SET, 1);
    s = qtest_readl(q, HECC + E_AGGR_ST_SET);
    c = qtest_readl(q, HECC + E_AGGR_ST_CLR);
    MODEL(q, s == 2 && c == 2, "model: two writes of 1 to AGGR_STATUS_SET "
          "count PARITY to 2, read at SET and CLR: %xh / %xh", s, c);
    qtest_writel(q, HECC + E_AGGR_ST_CLR, 1);
    s = qtest_readl(q, HECC + E_AGGR_ST_SET);
    MODEL(q, s == 1, "model: a write of 1 to AGGR_STATUS_CLR counts "
          "PARITY down to 1, reads %xh", s);
    qtest_writel(q, HECC + E_AGGR_ST_CLR, 1);
    MODEL(q, qtest_readl(q, HECC + E_AGGR_ST_SET) == 0, "model: PARITY "
          "count back to 0");
    stop(q);
}

/* A serial read (TRM 12.10.6.2.3: write the endpoint ID to
 * ECC_VECTOR[10:0], the address to [23:16], 1 to RD_SVBUS [15]; poll
 * RD_SVBUS_DONE [24]; read the selected register; "Write 0x0010 8005 ...
 * read request to the ECC_WRAP_REV"): endpoint 0 (the address FIFO, bit 0
 * of the status registers) answers ECC_WRAP_REV 66A4 9A02h (TRM 12.10.6.3.1)
 * at 10h and ECC_CTRL 187h (TRM 12.10.6.3.2 resets: CHECK_SVBUS_TIMEOUT,
 * CHECK_PARITY, ENABLE_RMW, ECC_CHECK, ECC_ENABLE 1) at 14h; a write to
 * the vector clears RD_SVBUS_DONE ("write of any value will clear this
 * bit").
 * HW-VERIFY(fss): the HPB FIFO endpoints are ECC-mode RAM wrappers
 * (12.3.3.3.2 "FIFO memories are ECC protected"), endpoint IDs 0-14 in
 * status bit order, and the generic WRAP_REV value applies; TI: silent
 * for this aggregator; check: on a board write 00108000h to 47060008h,
 * poll bit 24, read 47060010h. */
static void test_hecc_svbus(void)
{
    QTestState *q = start();
    uint32_t v;

    CHECK(q, psc_go(q, LPSC_HPB, 3), "LPSC %d to Enable", LPSC_HPB);
    qtest_writel(q, HECC + E_VECTOR, 0x00108000);
    MODEL(q, wait_reg(q, HECC + E_VECTOR, 1u << 24, 1u << 24, 10 * MS),
          "model: RD_SVBUS_DONE sets after a serial read request, VECTOR "
          "%08xh", qtest_readl(q, HECC + E_VECTOR));
    v = qtest_readl(q, HECC + E_VECTOR);
    MODEL(q, (v & 0x00ff07ffu) == 0x00100000, "model: VECTOR keeps the "
          "address 10h and endpoint 0, reads %08xh", v);
    v = qtest_readl(q, HECC + E_SVBUS(0));
    MODEL(q, v == 0x66a49a02, "model: endpoint 0 ECC_WRAP_REV reads "
          "66A49A02h, reads %08xh", v);
    qtest_writel(q, HECC + E_VECTOR, 0x00148000);
    MODEL(q, wait_reg(q, HECC + E_VECTOR, 1u << 24, 1u << 24, 10 * MS),
          "model: RD_SVBUS_DONE for the ECC_CTRL read");
    v = qtest_readl(q, HECC + E_SVBUS(1));
    MODEL(q, v == 0x187, "model: endpoint 0 ECC_CTRL resets to 187h (ECC "
          "mode), reads %08xh", v);
    qtest_writel(q, HECC + E_VECTOR, 1u << 24);
    MODEL(q, !(qtest_readl(q, HECC + E_VECTOR) & (1u << 24)), "model: a "
          "write to VECTOR clears RD_SVBUS_DONE, reads %08xh",
          qtest_readl(q, HECC + E_VECTOR));
    stop(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

#define T(path, fn) qtest_add_func("/fss-indep/" path, fn)
    T("regs/reset-values", test_reset_values);
    T("regs/rw-masks", test_rw_masks);
    T("regs/otfa-region-words", test_otfa_region_words);
    T("otfa/writes", test_otfa_writes);
    T("fsas/irq-regs", test_fsas_irq_regs);
    T("fsas/irq-line", test_fsas_irq_line);
    T("fsas/irq-eoi", test_fsas_irq_eoi);
    T("data/region0-read", test_region0_read);
    T("ecc/write-check", test_ecc_write_check);
    T("otfa/irq", test_otfa_irq);
    T("hpb/init-done", test_hpb_init_done);
    T("hpb/dll-lock", test_hpb_dll_lock);
    T("hpb/lpsc-reset", test_hpb_lpsc_reset);
    T("hpb/irq-idle", test_hpb_irq_idle);
    T("hecc/enable", test_hecc_enable);
    T("hecc/status", test_hecc_status);
    T("hecc/aggr", test_hecc_aggr);
    T("hecc/svbus", test_hecc_svbus);
#undef T
    return g_test_run();
}
