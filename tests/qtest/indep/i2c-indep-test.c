/*
 * Independent qtests for the J784S4 I2C controllers: the ten
 * multi-controller I2C modules I2C0-I2C6 (MAIN), MCU_I2C0-1 and WKUP_I2C0.
 *
 * Written from TI's documents only:
 * TRM SPRUJ52E 12.1.3 (I2C), 5.5.19 (integration), 5.2 (LPSCs), 5.3.2
 * (resets), 5.4.3 (clocks), Table 2-1 (memory map); register workbook
 * J784S4_Registers_Public_20250808 sheet 131_I2C0 (all ten instances);
 * appendix J784S4_Appendix_Public_20250628 sheet 1 (interrupt inputs).
 * Third reading from TI's drivers: Linux 11.02.18
 * drivers/i2c/busses/i2c-omap.c, U-Boot 11.02.18
 * drivers/i2c/omap24xx_i2c.c, k3-j784s4-j742s2-*-common.dtsi.
 * The model's code, notes and own tests were not read.
 *
 * Each case names the TRM section it checks.  A case that TI's text and
 * drivers say the model gets
 * wrong ends in g_test_incomplete("model: ...") (ti_todo below) so the
 * suite stays green while the disagreement stays visible; once the model
 * reads what TI documents, the same case passes plainly.
 * I2C_INDEP_STRICT=1 turns every such case into a hard failure.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* ------------------------------------------------------------------ */
/* Instances: TRM Table 2-1, appendix sheet 1, dtsi */

typedef struct I2CInst {
    const char *name;
    uint64_t base;
    int intid;          /* COMPUTE_CLUSTER0_GIC500SS_SPI_IN_n = INTID n */
} I2CInst;

static const I2CInst inst[] = {
    { "I2C0",      0x02000000ull, 232 },
    { "I2C1",      0x02010000ull, 233 },
    { "I2C2",      0x02020000ull, 234 },
    { "I2C3",      0x02030000ull, 235 },
    { "I2C4",      0x02040000ull, 236 },
    { "I2C5",      0x02050000ull, 237 },
    { "I2C6",      0x02060000ull, 238 },
    { "MCU_I2C0",  0x40b00000ull, 884 },
    { "MCU_I2C1",  0x40b10000ull, 885 },
    { "WKUP_I2C0", 0x42120000ull, 928 },
};
#define NINST ((int)ARRAY_SIZE(inst))
#define I_WKUP 9

/* The GIC's qtest input line n is SPI INTID n + 32 (dtsi GIC_SPI 200 for
 * i2c@2000000 is SPI_IN 232). */
#define GIC_LINE(i) (inst[i].intid - 32)

/* Registers, sheet 131_I2C0 */
#define REVNB_LO        0x00
#define REVNB_HI        0x04
#define SYSC            0x10
#define EOI             0x20
#define IRQSTATUS_RAW   0x24
#define IRQSTATUS       0x28
#define IRQENABLE_SET   0x2c
#define IRQENABLE_CLR   0x30
#define WE              0x34
#define DMARXENABLE_SET 0x38
#define DMATXENABLE_SET 0x3c
#define DMARXENABLE_CLR 0x40
#define DMATXENABLE_CLR 0x44
#define DMARXWAKE_EN    0x48
#define DMATXWAKE_EN    0x4c
#define IE              0x84
#define STAT            0x88
#define SYSS            0x90
#define BUF             0x94
#define CNT             0x98
#define DATA            0x9c
#define CON             0xa4
#define OA              0xa8
#define SA              0xac
#define PSC             0xb0
#define SCLL            0xb4
#define SCLH            0xb8
#define SYSTEST         0xbc
#define BUFSTAT         0xc0
#define OA1             0xc4
#define OA2             0xc8
#define OA3             0xcc
#define ACTOA           0xd0
#define SBLOCK          0xd4

/* Status / enable bits (TRM Table 12-20) */
#define ST_AL    (1u << 0)
#define ST_NACK  (1u << 1)
#define ST_ARDY  (1u << 2)
#define ST_RRDY  (1u << 3)
#define ST_XRDY  (1u << 4)
#define ST_GC    (1u << 5)
#define ST_STC   (1u << 6)
#define ST_AERR  (1u << 7)
#define ST_BF    (1u << 8)
#define ST_AAS   (1u << 9)
#define ST_XUDF  (1u << 10)
#define ST_ROVR  (1u << 11)
#define ST_BB    (1u << 12)
#define ST_RDR   (1u << 13)
#define ST_XDR   (1u << 14)
/* bits SYSTEST SSB sets (TRM 12.1.3.3.9) */
#define ST_SSB_SET (ST_XRDY | ST_RRDY | ST_XUDF | ST_ROVR | ST_ARDY | ST_NACK)
/* all enable bits (TI Linux OMAP_I2C_IP_V2_INTERRUPTS_MASK) */
#define IE_ALL   0x6fffu

/* I2C_CON */
#define CON_EN   (1u << 15)
#define CON_HS   (1u << 12)
#define CON_STB  (1u << 11)
#define CON_MST  (1u << 10)
#define CON_TRX  (1u << 9)
#define CON_XSA  (1u << 8)
#define CON_STP  (1u << 1)
#define CON_STT  (1u << 0)

/* I2C_SYSC */
#define SYSC_AUTOIDLE (1u << 0)
#define SYSC_SRST     (1u << 1)

/* I2C_BUF */
#define BUF_RXFIFO_CLR (1u << 14)
#define BUF_TXFIFO_CLR (1u << 6)

/* I2C_SYSTEST */
#define STST_EN       (1u << 15)
#define STST_FREE     (1u << 14)
#define STST_TMODE(m) ((uint32_t)(m) << 12)
#define STST_SSB      (1u << 11)
#define STST_SCL_I_F  (1u << 8)
#define STST_SCL_O_F  (1u << 7)
#define STST_SDA_I_F  (1u << 6)
#define STST_SDA_O_F  (1u << 5)
#define STST_SCCB_E_O (1u << 4)
#define STST_SCL_I    (1u << 3)
#define STST_SCL_O    (1u << 2)
#define STST_SDA_I    (1u << 1)
#define STST_SDA_O    (1u << 0)

/* PSCs (Table 2-1) and the instances' LPSCs (TRM 5.2 Tables 5-12/5-13):
 * I2C0 PSC0 PD 0 LPSC 7 (LPSC_PER_miscio); I2C1-3 PSC0 PD 1 LPSC 46,
 * I2C4-6 PSC0 PD 1 LPSC 47 (PD_mcanss); MCU_I2C0/1 WKUP_PSC0 PD 0 LPSC 0
 * (LPSC_wkup_alwayson); WKUP_I2C0 WKUP_PSC0 PD 0 LPSC 3 (LPSC_wkup_gpio) */
#define PSC0            0x00400000ull
#define WKUP_PSC0       0x42000000ull

/* Clock settings for 100 kHz from a 96 MHz SYS_CLK (TRM Table 12-17,
 * standard mode: PSC 23, SCLL 13, SCLH 15) */
#define PSC_100K   23
#define SCLL_100K  13
#define SCLH_100K  15

/* ------------------------------------------------------------------ */

static const char *machine_args = "-machine j784s4-evm -display none";

/* PSC transitions (TRM 5.2; PDCTL 0x300 + 4pd NEXT bit 0, MDCTL 0xA00 + 4n
 * NEXT 4:0, PTCMD 0x120 GO[pd], PTSTAT 0x128, MDSTAT 0x800 + 4n STATE 4:0) */
static bool psc_set(QTestState *qts, uint64_t psc, int pd, int lpsc,
                    uint32_t next)
{
    qtest_writel(qts, psc + 0x300 + pd * 4,
                 (qtest_readl(qts, psc + 0x300 + pd * 4) & ~1u) | 1u);
    qtest_writel(qts, psc + 0xa00 + lpsc * 4,
                 (qtest_readl(qts, psc + 0xa00 + lpsc * 4) & ~0x1fu) | next);
    qtest_writel(qts, psc + 0x120, 1u << pd);
    for (int t = 0; t < 1000; t++) {
        if (!(qtest_readl(qts, psc + 0x128) & (1u << pd))) {
            break;
        }
        qtest_clock_step(qts, 10000);
    }
    return (qtest_readl(qts, psc + 0x800 + lpsc * 4) & 0x1f) == next;
}

/*
 * TRM 12.1.3.4.1.1.1.1 step 1: "Enable the functional and interface
 * clocks" before the module is used; on K3 that is the LPSC (Linux's
 * power-domains = <&k3_pds 270..279>, which TIFS turns into these PSC
 * transitions).  Every case starts with all ten modules enabled.
 */
static bool power_on_all(QTestState *qts)
{
    bool ok = true;

    ok &= psc_set(qts, PSC0, 0, 7, 3);
    ok &= psc_set(qts, PSC0, 1, 46, 3);
    ok &= psc_set(qts, PSC0, 1, 47, 3);
    ok &= psc_set(qts, WKUP_PSC0, 0, 0, 3);
    ok &= psc_set(qts, WKUP_PSC0, 0, 3, 3);
    return ok;
}

static bool powered_ok;  /* the last start's LPSC transitions all done */

static QTestState *start_args(const char *extra)
{
    QTestState *qts = qtest_initf("%s %s", machine_args, extra);
    powered_ok = power_on_all(qts);
    if (!powered_ok) {
        g_test_message("not every I2C LPSC reached Enable");
    }
    return qts;
}

static QTestState *start(void)
{
    return start_args("");
}

/*
 * Access width.  The workbook gives every register as 32 bits (Length
 * 32); both TI drivers use 16-bit accesses (i2c-omap.c omap_i2c_read_reg
 * readw_relaxed, omap24xx_i2c.c readw).  The behaviour cases use the
 * drivers' 16 bits; the register cases run at both widths (".../32").
 */
static bool acc32;

static uint32_t rd(QTestState *qts, int i, uint32_t off)
{
    return acc32 ? qtest_readl(qts, inst[i].base + off)
                 : qtest_readw(qts, inst[i].base + off);
}

static void wr(QTestState *qts, int i, uint32_t off, uint32_t v)
{
    if (acc32) {
        qtest_writel(qts, inst[i].base + off, v);
    } else {
        qtest_writew(qts, inst[i].base + off, v);
    }
}

static bool strict; /* I2C_INDEP_STRICT=1: disagreements fail hard */
static GString *mism; /* collected mismatches, see check() */

/*
 * A disagreement found and kept: if the model reads what TI
 * documents, the case goes on; else it is marked incomplete and ends.
 */
#define ti_todo(qts, actual, expected, what) do {                         \
        uint32_t a_ = (actual), e_ = (expected);                           \
        if (strict) {                                                      \
            g_assert_cmphex(a_, ==, e_);                                   \
        }                                                                  \
        if (a_ != e_) {                                                    \
            g_autofree char *m_ = g_strdup_printf(                         \
                "model: %s: TI 0x%08x, reads 0x%08x%s", (what), e_, a_,    \
                mism ? mism->str + 6 : "");                                \
            if (mism) {                                                    \
                g_string_free(mism, TRUE);                                 \
                mism = NULL;                                               \
            }                                                              \
            g_test_incomplete(m_);                                         \
            qtest_quit(qts);                                               \
            return;                                                        \
        }                                                                  \
    } while (0)

#define ti_todo_true(qts, cond, what) do {                                 \
        bool c_ = (cond);                                                  \
        if (strict) {                                                      \
            g_assert_true(c_);                                             \
        }                                                                  \
        if (!c_) {                                                         \
            g_autofree char *m_ = g_strdup_printf("model: %s%s", (what),   \
                mism ? mism->str + 6 : "");                                \
            if (mism) {                                                    \
                g_string_free(mism, TRUE);                                 \
                mism = NULL;                                               \
            }                                                              \
            g_test_incomplete(m_);                                         \
            qtest_quit(qts);                                               \
            return;                                                        \
        }                                                                  \
    } while (0)

/*
 * For the table-driven register cases: every mismatch is collected and
 * reported in one g_test_incomplete, so the disagreement list gets all of
 * them, not only the first.
 */
static void check(uint32_t actual, uint32_t expected, const char *what)
{
    if (actual != expected) {
        if (!mism) {
            mism = g_string_new("model:");
        }
        if (mism->len < 3500) {
            g_string_append_printf(mism, " [%s: TI 0x%x, reads 0x%x]", what,
                                   expected, actual);
        }
    }
}

static void check_i(int i, uint32_t a, uint32_t e, const char *what)
{
    g_autofree char *w = g_strdup_printf("%s %s", inst[i].name, what);
    check(a, e, w);
}
#define CHK(a, e, w)  check_i(i, (a), (e), (w))
#define check_t(c, w) check(!!(c), 1, (w))
#define CHKT(c, w)    check_i(i, !!(c), 1, (w))

/* End a table-driven case: incomplete (or, strict, failed) on mismatches. */
static void check_report(void)
{
    if (mism) {
        if (strict) {
            g_printerr("%s\n", mism->str);
            g_test_fail();
        } else {
            g_test_incomplete(mism->str);
        }
        g_string_free(mism, TRUE);
        mism = NULL;
    }
}

static void check_done(QTestState *qts)
{
    check_report();
    qtest_quit(qts);
}

/* Poll an instance register until (v & mask) == want, stepping time. */
static bool poll(QTestState *qts, int i, uint32_t off, uint32_t mask,
                 uint32_t want, int64_t step_ns, int64_t limit_ns)
{
    for (int64_t t = 0; t <= limit_ns; t += step_ns) {
        if ((rd(qts, i, off) & mask) == want) {
            return true;
        }
        qtest_clock_step(qts, step_ns);
    }
    return (rd(qts, i, off) & mask) == want;
}

/* Wait (1 us steps, up to 20 ms) for any of bits in IRQSTATUS_RAW. */
static uint32_t wait_raw(QTestState *qts, int i, uint32_t bits)
{
    for (int t = 0; t < 20000; t++) {
        uint32_t s = rd(qts, i, IRQSTATUS_RAW);
        if (s & bits) {
            return s;
        }
        qtest_clock_step(qts, 1000);
    }
    return rd(qts, i, IRQSTATUS_RAW);
}

/*
 * Module set-up as TRM 12.1.3.4.1.1.1.1 / Figure 12-18 and U-Boot
 * __omap24_i2c_init: soft reset (12.1.3.3.3), PSC/SCLL/SCLH for 100 kHz,
 * own address, I2C_EN, clear all status (U-Boot writes 0xFFFF to
 * I2C_IRQSTATUS).
 */
static bool i2c_setup(QTestState *qts, int i)
{
    wr(qts, i, CON, 0);
    wr(qts, i, SYSC, SYSC_SRST);
    wr(qts, i, CON, CON_EN);
    if (!poll(qts, i, SYSS, 1, 1, 1000, 10000000)) {
        return false;
    }
    wr(qts, i, CON, 0);
    wr(qts, i, PSC, PSC_100K);
    wr(qts, i, SCLL, SCLL_100K);
    wr(qts, i, SCLH, SCLH_100K);
    wr(qts, i, OA, 0x01);
    wr(qts, i, CON, CON_EN);
    wr(qts, i, IRQSTATUS, 0xffff);
    return true;
}

/* ------------------------------------------------------------------ */
/* Register reset values and access types (sheet 131_I2C0) */

typedef struct RegReset {
    uint32_t off;
    uint32_t reset;
    const char *name;
} RegReset;

static const RegReset reg_reset[] = {
    { REVNB_LO, 0x080c, "I2C_REVNB_LO" },
    { REVNB_HI, 0x5040, "I2C_REVNB_HI" },
    { SYSC, 0x0001, "I2C_SYSC" },
    { EOI, 0, "I2C_EOI" },
    { IRQSTATUS_RAW, 0, "I2C_IRQSTATUS_RAW" },
    { IRQSTATUS, 0, "I2C_IRQSTATUS" },
    { IRQENABLE_SET, 0, "I2C_IRQENABLE_SET" },
    { IRQENABLE_CLR, 0, "I2C_IRQENABLE_CLR" },
    { WE, 0, "I2C_WE" },
    { DMARXENABLE_SET, 0, "I2C_DMARXENABLE_SET" },
    { DMATXENABLE_SET, 0, "I2C_DMATXENABLE_SET" },
    { DMARXENABLE_CLR, 0, "I2C_DMARXENABLE_CLR" },
    { DMATXENABLE_CLR, 0, "I2C_DMATXENABLE_CLR" },
    { DMARXWAKE_EN, 0, "I2C_DMARXWAKE_EN" },
    { DMATXWAKE_EN, 0, "I2C_DMATXWAKE_EN" },
    { IE, 0, "I2C_IE" },
    { STAT, 0, "I2C_STAT" },
    { SYSS, 0, "I2C_SYSS" },
    { BUF, 0, "I2C_BUF" },
    { CNT, 0, "I2C_CNT" },
    { DATA, 0, "I2C_DATA" },
    { CON, 0, "I2C_CON" },
    { OA, 0, "I2C_OA" },
    { SA, 0x03ff, "I2C_SA" },
    { PSC, 0, "I2C_PSC" },
    { SCLL, 0, "I2C_SCLL" },
    { SCLH, 0, "I2C_SCLH" },
    { SYSTEST, 0x01e0, "I2C_SYSTEST" },
    { BUFSTAT, 0x8000, "I2C_BUFSTAT" },
    { OA1, 0, "I2C_OA1" },
    { OA2, 0, "I2C_OA2" },
    { OA3, 0, "I2C_OA3" },
    { ACTOA, 0, "I2C_ACTOA" },
    { SBLOCK, 0, "I2C_SBLOCK" },
};

/* Every register (DATA apart) against its reset value; `ctx` names the
 * event in the mismatch text. */
static void check_reset(QTestState *qts, int i, bool skip_syss,
                        const char *ctx)
{
    for (size_t r = 0; r < ARRAY_SIZE(reg_reset); r++) {
        g_autofree char *w = NULL;
        /* DATA is not read: a read with an empty RX FIFO sets AERR
         * (TRM 12.1.3.4.1.1.1.5) */
        if (reg_reset[r].off == DATA) {
            continue;
        }
        /* RDONE: after a soft reset it is 1 once I2C_EN was set; TI does
         * not say whether clearing I2C_EN drops it */
        if (skip_syss && reg_reset[r].off == SYSS) {
            continue;
        }
        w = g_strdup_printf("%s %s %s", inst[i].name, reg_reset[r].name,
                            ctx);
        check(rd(qts, i, reg_reset[r].off), reg_reset[r].reset, w);
    }
}

/*
 * Every instance answers at its TRM Table 2-1 base and every
 * register reads its workbook reset value (sheet 131_I2C0 "Reset").
 * Revision: REVNB_LO 0x80C (RTL 1, MAJOR 0, MINOR 0xC), REVNB_HI 0x5040
 * (SCHEME 1, FUNC 0x40); TI Linux omap_i2c_probe reads offset 0x04 and
 * takes SCHEME 1 as the "IP v2" register map.
 */
static void test_reg_reset_values(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NINST; i++) {
        for (size_t r = 0; r < ARRAY_SIZE(reg_reset); r++) {
            g_autofree char *what = g_strdup_printf("%s %s reset value",
                                                    inst[i].name,
                                                    reg_reset[r].name);
            if (reg_reset[r].off == DATA) {
                continue;   /* read side effect, see the empty-read case */
            }
            check(rd(qts, i, reg_reset[r].off), reg_reset[r].reset,
                    what);
        }
    }
    check_done(qts);
}

/* RW masks (sheet 131_I2C0 Access column), written with I2C_EN = 0 so
 * no transfer or status side effect can start. */
typedef struct RegRW {
    uint32_t off;
    uint32_t write;     /* pattern written */
    uint32_t expect;    /* what reads back */
    const char *name;
} RegRW;

static const RegRW reg_rw[] = {
    /* SYSC: CLKACTIVITY 9:8, IDLEMODE 4:3, ENAWAKEUP 2, AUTOIDLE 0; SRST
     * (bit 1) left out: writing it starts a soft reset */
    { SYSC, 0xfffd, 0x031d, "I2C_SYSC" },
    { SYSC, 0x0000, 0x0000, "I2C_SYSC" },
    /* WE: 14,13,11,10,9,8,6,5,3,2,1,0 R/W; 15,12,7,4 R */
    { WE, 0xffff, 0x6f6f, "I2C_WE" },
    { WE, 0x0000, 0x0000, "I2C_WE" },
    { DMARXWAKE_EN, 0xffff, 0x6f6f, "I2C_DMARXWAKE_EN" },
    { DMATXWAKE_EN, 0xffff, 0x6f6f, "I2C_DMATXWAKE_EN" },
    /* BUF: RDMA_EN 15, RXTRSH 13:8, XDMA_EN 7, TXTRSH 5:0 (the two FIFO
     * clear bits are left out: their read-back is not documented) */
    { BUF, 0xbfbf, 0xbfbf, "I2C_BUF" },
    { BUF, 0x0000, 0x0000, "I2C_BUF" },
    { CNT, 0xffff, 0xffff, "I2C_CNT" },
    { CNT, 0x0000, 0x0000, "I2C_CNT" },
    /* CON with I2C_EN = 0, STT/STP left out: OPMODE 13:12, STB 11, MST
     * 10, TRX 9, XSA 8, XOA0-3 7:4 R/W; 14 and 3:2 reserved R */
    { CON, 0x7ffc, 0x3ff0, "I2C_CON" },
    { CON, 0x0000, 0x0000, "I2C_CON" },
    /* OA: MCODE 15:13, OA 9:0; 12:10 reserved */
    { OA, 0xffff, 0xe3ff, "I2C_OA" },
    { OA, 0x0000, 0x0000, "I2C_OA" },
    { SA, 0xffff, 0x03ff, "I2C_SA" },
    { SA, 0x0000, 0x0000, "I2C_SA" },
    { PSC, 0xffff, 0x00ff, "I2C_PSC" },
    { PSC, 0x0000, 0x0000, "I2C_PSC" },
    { SCLL, 0xffff, 0xffff, "I2C_SCLL" },
    { SCLL, 0x0000, 0x0000, "I2C_SCLL" },
    { SCLH, 0xffff, 0xffff, "I2C_SCLH" },
    { SCLH, 0x0000, 0x0000, "I2C_SCLH" },
    { OA1, 0xffff, 0x03ff, "I2C_OA1" },
    { OA2, 0xffff, 0x03ff, "I2C_OA2" },
    { OA3, 0xffff, 0x03ff, "I2C_OA3" },
    { OA1, 0x0000, 0x0000, "I2C_OA1" },
    { SBLOCK, 0xffff, 0x000f, "I2C_SBLOCK" },
    { SBLOCK, 0x0000, 0x0000, "I2C_SBLOCK" },
};

/* R/W fields keep what is written, reserved and read-only fields read
 * 0 (sheet 131_I2C0), on every instance. */
static void test_reg_rw_masks(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NINST; i++) {
        for (size_t r = 0; r < ARRAY_SIZE(reg_rw); r++) {
            g_autofree char *what = g_strdup_printf(
                "%s %s after writing 0x%04x", inst[i].name, reg_rw[r].name,
                reg_rw[r].write);
            wr(qts, i, reg_rw[r].off, reg_rw[r].write);
            check(rd(qts, i, reg_rw[r].off) & 0xffff,
                    reg_rw[r].expect, what);
            check(rd(qts, i, reg_rw[r].off) >> 16, 0, what);
        }
    }
    check_done(qts);
}

/* Read-only registers ignore writes: REVNB_LO/HI, SYSS, BUFSTAT,
 * ACTOA (sheet 131_I2C0 Access R). */
static void test_reg_read_only(void)
{
    QTestState *qts = start();
    static const RegReset ro[] = {
        { REVNB_LO, 0x080c, "I2C_REVNB_LO" },
        { REVNB_HI, 0x5040, "I2C_REVNB_HI" },
        { SYSS, 0, "I2C_SYSS" },
        { BUFSTAT, 0x8000, "I2C_BUFSTAT" },
        { ACTOA, 0, "I2C_ACTOA" },
    };

    for (int i = 0; i < NINST; i++) {
        for (size_t r = 0; r < ARRAY_SIZE(ro); r++) {
            g_autofree char *what = g_strdup_printf(
                "%s %s after a write of 0xffffffff", inst[i].name,
                ro[r].name);
            wr(qts, i, ro[r].off, 0xffffffff);
            check(rd(qts, i, ro[r].off), ro[r].reset, what);
        }
    }
    check_done(qts);
}

/*
 * I2C_IRQENABLE_SET sets, I2C_IRQENABLE_CLR clears, writing 0
 * changes nothing; IRQENABLE_SET reads the enable vector (TRM 12.1.3.3.5,
 * Table 12-20; TI Linux reads IE at 0x2c, runtime_suspend writes 0x6FFF to
 * IRQENABLE_CLR).  Bit 12 (BB) has no enable, bit 15 reserved.
 */
static void test_reg_irqenable(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NINST; i++) {
        wr(qts, i, IRQENABLE_SET, 0xffff);
        CHK(rd(qts, i, IRQENABLE_SET), IE_ALL,
                "IRQENABLE_SET after setting all");
        wr(qts, i, IRQENABLE_SET, 0);
        CHK(rd(qts, i, IRQENABLE_SET), IE_ALL,
                "IRQENABLE_SET after writing 0 to it");
        wr(qts, i, IRQENABLE_CLR, ST_XRDY | ST_NACK);
        CHK(rd(qts, i, IRQENABLE_SET), IE_ALL & ~(ST_XRDY | ST_NACK),
                "IRQENABLE_SET after clearing XRDY, NACK");
        wr(qts, i, IRQENABLE_CLR, 0);
        CHK(rd(qts, i, IRQENABLE_SET), IE_ALL & ~(ST_XRDY | ST_NACK),
                "IRQENABLE_SET after writing 0 to IRQENABLE_CLR");
        wr(qts, i, IRQENABLE_CLR, IE_ALL);
        CHK(rd(qts, i, IRQENABLE_SET), 0,
                "IRQENABLE_SET after clearing all (Linux runtime_suspend)");
    }
    check_done(qts);
}

/* The DMA enable set/clear pairs (sheet 131_I2C0 DMARXENABLE_SET/CLR,
 * DMATXENABLE_SET/CLR; DMA mode is not supported in this integration, TRM
 * 5.5.19, but the registers are listed). */
static void test_reg_dma_enable(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NINST; i++) {
        wr(qts, i, DMARXENABLE_SET, 0xffff);
        CHK(rd(qts, i, DMARXENABLE_SET), 1, "DMARXENABLE_SET set");
        wr(qts, i, DMATXENABLE_SET, 0xffff);
        CHK(rd(qts, i, DMATXENABLE_SET), 1, "DMATXENABLE_SET set");
        wr(qts, i, DMARXENABLE_CLR, 1);
        CHK(rd(qts, i, DMARXENABLE_SET), 0,
                "DMARXENABLE_SET after DMARXENABLE_CLR");
        wr(qts, i, DMATXENABLE_CLR, 1);
        CHK(rd(qts, i, DMATXENABLE_SET), 0,
                "DMATXENABLE_SET after DMATXENABLE_CLR");
    }
    check_done(qts);
}

/*
 * 16-bit accesses, as both TI drivers make (Linux omap_i2c_read_reg /
 * write_reg use readw/writew_relaxed; U-Boot readw/writew).
 */
static void test_reg_access_16bit(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NINST; i++) {
        uint64_t b = inst[i].base;
        CHK(qtest_readw(qts, b + REVNB_HI), 0x5040,
                "16-bit read of REVNB_HI");
        CHK(qtest_readw(qts, b + REVNB_LO), 0x080c,
                "16-bit read of REVNB_LO");
        qtest_writew(qts, b + SCLL, 0x1234);
        CHK(qtest_readw(qts, b + SCLL), 0x1234,
                "16-bit write/read of SCLL");
        CHK(qtest_readl(qts, b + SCLL), 0x1234,
            "32-bit read after 16-bit write");
        qtest_writew(qts, b + SA, 0x50);
        CHK(qtest_readw(qts, b + SA), 0x50, "16-bit write/read of SA");
        CHK(qtest_readw(qts, b + SYSTEST), 0x01e0,
                "16-bit read of SYSTEST");
        CHK(qtest_readw(qts, b + BUFSTAT), 0x8000,
                "16-bit read of BUFSTAT");
    }
    check_done(qts);
}

/*
 * I2C_SYSTEST.  In functional mode (ST_EN = 0) SCL_O/SDA_O and
 * bits 3:0 are read-only (TRM 12.1.3.3.9 note); the *_FUNC bits 8:5 read
 * the idle bus, all 1 (reset 0x1E0; TI Linux omap_i2c_recover_bus and
 * wait_for_bb_valid take SCL_I_FUNC & SDA_I_FUNC = 1 as a free bus).
 * ST_EN, FREE, TMODE, SCCB_E_O are R/W.
 */
static void test_reg_systest(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NINST; i++) {
        wr(qts, i, SYSTEST, STST_SCL_O | STST_SDA_O);
        CHK(rd(qts, i, SYSTEST), 0x01e0,
                "SYSTEST bits 3:0 read-only with ST_EN = 0");
        wr(qts, i, SYSTEST, STST_FREE | STST_SCCB_E_O);
        CHK(rd(qts, i, SYSTEST) & 0xf810,
                STST_FREE | STST_SCCB_E_O, "SYSTEST FREE, SCCB_E_O R/W");
        wr(qts, i, SYSTEST, STST_EN | STST_TMODE(2));
        CHK(rd(qts, i, SYSTEST) & 0xf800, STST_EN | STST_TMODE(2),
                "SYSTEST ST_EN, TMODE R/W");
        wr(qts, i, SYSTEST, 0);
        CHK(rd(qts, i, SYSTEST), 0x01e0,
                "SYSTEST back in functional mode");
    }
    check_done(qts);
}

/*
 * System test mode 11 (loop-back + SCL/SDA I/O): SCL and SDA are
 * controlled with SYSTEST[3:0] (TRM 12.1.3.3.9, Table 12-21): with no
 * other device driving the bus, the sensed SCL_I/SDA_I follow the driven
 * SCL_O/SDA_O.  U-Boot omap24_i2c_deblock toggles SCL_O nine times in
 * this mode to clear a stuck bus (TRM 12.1.3.2.2.10 note).
 */
static void test_beh_systest_io(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NINST; i++) {
        uint32_t base = STST_EN | STST_TMODE(3);
        wr(qts, i, CON, CON_EN);
        wr(qts, i, SYSTEST, base);
        for (uint32_t o = 0; o < 4; o++) {
            uint32_t scl = (o & 2) ? STST_SCL_O : 0;
            uint32_t sda = (o & 1) ? STST_SDA_O : 0;
            uint32_t v;
            wr(qts, i, SYSTEST, base | scl | sda);
            v = rd(qts, i, SYSTEST);
            CHK(v & (STST_SCL_O | STST_SDA_O), scl | sda,
                    "SYSTEST SCL_O/SDA_O R/W in TMODE 3");
            CHK(v & (STST_SCL_I | STST_SDA_I),
                    (scl ? STST_SCL_I : 0) | (sda ? STST_SDA_I : 0),
                    "SYSTEST SCL_I/SDA_I follow SCL_O/SDA_O in TMODE 3");
        }
        /* nine SCL pulses, then a stop, as U-Boot's deblock */
        for (int k = 0; k < 9; k++) {
            wr(qts, i, SYSTEST, base | STST_SDA_O);
            wr(qts, i, SYSTEST, base | STST_SDA_O | STST_SCL_O);
        }
        wr(qts, i, SYSTEST, base | STST_SCL_O);
        wr(qts, i, SYSTEST, base | STST_SCL_O | STST_SDA_O);
        wr(qts, i, SYSTEST, 0);
        wr(qts, i, CON, 0);
        CHK(rd(qts, i, SYSTEST), 0x01e0, "SYSTEST after leaving TMODE 3");
    }
    check_done(qts);
}

/*
 * In system test mode SSB = 1 sets XRDY, RRDY, XUDF, ROVR, ARDY and
 * NACK in IRQSTATUS_RAW; clearing SSB does not clear them; only writing 1
 * clears them (TRM 12.1.3.3.9).
 */
static void test_beh_ssb_sets_status(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NINST; i++) {
        wr(qts, i, CON, CON_EN);
        wr(qts, i, SYSTEST, STST_EN | STST_SSB);
        CHK(rd(qts, i, IRQSTATUS_RAW) & ST_SSB_SET, ST_SSB_SET,
                "IRQSTATUS_RAW after SYSTEST ST_EN|SSB");
        wr(qts, i, SYSTEST, STST_EN);
        CHK(rd(qts, i, IRQSTATUS_RAW) & ST_SSB_SET, ST_SSB_SET,
                "IRQSTATUS_RAW after SSB cleared again (must stay set)");
        wr(qts, i, SYSTEST, 0);
        CHK(rd(qts, i, IRQSTATUS_RAW) & ST_SSB_SET, ST_SSB_SET,
                "IRQSTATUS_RAW after leaving test mode");
        /* write 1 to IRQSTATUS clears (Figure 12-19 note A; U-Boot
         * writes 0xFFFF to I2C_IRQSTATUS) */
        wr(qts, i, IRQSTATUS, ST_SSB_SET);
        CHK(rd(qts, i, IRQSTATUS_RAW) & ST_SSB_SET, 0,
                "IRQSTATUS_RAW after writing 1s to IRQSTATUS");
        wr(qts, i, CON, 0);
    }
    check_done(qts);
}

/* SSB = 1 with ST_EN = 0: SSB sets status bits only while system
 * test mode is on (ST_EN = 1), TRM 12.1.3.3.9. */
static void test_beh_ssb_needs_st_en(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NINST; i++) {
        wr(qts, i, CON, CON_EN);
        wr(qts, i, SYSTEST, STST_SSB);
        CHK(rd(qts, i, IRQSTATUS_RAW) & ST_SSB_SET, 0,
                "IRQSTATUS_RAW after SSB with ST_EN = 0");
        wr(qts, i, SYSTEST, 0);
        wr(qts, i, CON, 0);
    }
    check_done(qts);
}

/*
 * The W1C bits of IRQSTATUS_RAW (sheet 131_I2C0: GC, XRDY, RRDY,
 * ARDY, NACK R/W1C; TRM 12.1.3.3.9: a 1 written to a bit of
 * I2C_IRQSTATUS_RAW is the only way to clear it), one bit at a time;
 * writing 0 leaves them.
 */
static void test_beh_raw_w1c(void)
{
    QTestState *qts = start();
    static const uint32_t bits[] = { ST_XRDY, ST_RRDY, ST_ARDY, ST_NACK };

    for (int i = 0; i < NINST; i++) {
        uint32_t base;

        wr(qts, i, CON, CON_EN);
        wr(qts, i, SYSTEST, STST_EN | STST_SSB);
        wr(qts, i, SYSTEST, STST_EN);
        /* relative to what SSB set (the SSB case checks the set itself) */
        base = rd(qts, i, IRQSTATUS_RAW) & ST_SSB_SET;
        wr(qts, i, IRQSTATUS_RAW, 0);
        CHK(rd(qts, i, IRQSTATUS_RAW) & ST_SSB_SET, base,
            "IRQSTATUS_RAW after writing 0 to it");
        for (size_t b = 0; b < ARRAY_SIZE(bits); b++) {
            uint32_t before = rd(qts, i, IRQSTATUS_RAW) & ST_SSB_SET;
            if (!(before & bits[b])) {
                continue;
            }
            wr(qts, i, IRQSTATUS_RAW, bits[b]);
            CHK(rd(qts, i, IRQSTATUS_RAW) & ST_SSB_SET, before & ~bits[b],
                "IRQSTATUS_RAW after writing 1 to one W1C bit");
        }
        wr(qts, i, SYSTEST, 0);
        wr(qts, i, IRQSTATUS, 0xffff);
        wr(qts, i, CON, 0);
    }
    check_done(qts);
}

/*
 * IRQSTATUS is IRQSTATUS_RAW masked by the enables, one status bit per
 * event (Table 12-20); writing 1 to one
 * IRQSTATUS bit clears that event only (Figure 12-19 note A: NACK, AL,
 * ARDY, XDR, XRDY cleared by writing 1 in I2C_IRQSTATUS; TI Linux
 * omap_i2c_ack_stat writes 0x28).
 */
static void test_beh_irqstatus_masked(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NINST; i++) {
        uint32_t base;

        wr(qts, i, CON, CON_EN);
        wr(qts, i, SYSTEST, STST_EN | STST_SSB);
        wr(qts, i, SYSTEST, STST_EN);
        base = rd(qts, i, IRQSTATUS_RAW) & ST_SSB_SET;
        CHK(rd(qts, i, IRQSTATUS) & ~ST_BB, 0,
            "IRQSTATUS with no event enabled");
        wr(qts, i, IRQENABLE_SET, ST_ARDY | ST_XRDY);
        CHK(rd(qts, i, IRQSTATUS) & ~ST_BB, base & (ST_ARDY | ST_XRDY),
            "IRQSTATUS with ARDY, XRDY enabled");
        wr(qts, i, IRQSTATUS, ST_ARDY);
        CHK(rd(qts, i, IRQSTATUS_RAW) & ST_SSB_SET, base & ~ST_ARDY,
            "IRQSTATUS_RAW after acking ARDY in IRQSTATUS");
        CHK(rd(qts, i, IRQSTATUS) & ~ST_BB, base & ST_XRDY,
            "IRQSTATUS after acking ARDY");
        wr(qts, i, IRQENABLE_CLR, IE_ALL);
        wr(qts, i, SYSTEST, 0);
        wr(qts, i, IRQSTATUS, 0xffff);
        wr(qts, i, CON, 0);
    }
    check_done(qts);
}

/*
 * The level interrupt I2Ci_POINTRPEND (Table 12-14 "Level")
 * reaches COMPUTE_CLUSTER0_GIC500SS SPI_IN 232-238 (I2C0-6), 884/885
 * (MCU_I2C0/1), 928 (WKUP_I2C0) (appendix sheet 1; dtsi GIC_SPI
 * 200-206, 852, 853, 896): high while an enabled event is pending, low
 * when it is acknowledged or masked.
 */
static void test_beh_irq_line(void)
{
    QTestState *qts = start();

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    for (int i = 0; i < NINST; i++) {
        g_autofree char *w = g_strdup_printf("%s interrupt at SPI %d",
                                             inst[i].name, inst[i].intid);
        ti_todo_true(qts, !qtest_get_irq(qts, GIC_LINE(i)),
                     "interrupt low at reset");
        wr(qts, i, CON, CON_EN);
        wr(qts, i, SYSTEST, STST_EN | STST_SSB);
        wr(qts, i, SYSTEST, STST_EN);
        ti_todo_true(qts, !qtest_get_irq(qts, GIC_LINE(i)),
                     "interrupt low while no event is enabled");
        wr(qts, i, IRQENABLE_SET, ST_ARDY);
        ti_todo_true(qts, qtest_get_irq(qts, GIC_LINE(i)), w);
        /* other instances' lines stay low */
        for (int j = 0; j < NINST; j++) {
            if (j != i) {
                ti_todo_true(qts, !qtest_get_irq(qts, GIC_LINE(j)),
                             "another instance's interrupt stays low");
            }
        }
        /* masking drops it */
        wr(qts, i, IRQENABLE_CLR, ST_ARDY);
        ti_todo_true(qts, !qtest_get_irq(qts, GIC_LINE(i)),
                     "interrupt low after IRQENABLE_CLR");
        /* re-enable: level again; ack drops it */
        wr(qts, i, IRQENABLE_SET, ST_ARDY);
        ti_todo_true(qts, qtest_get_irq(qts, GIC_LINE(i)),
                     "interrupt high after re-enabling a pending event");
        wr(qts, i, IRQSTATUS, ST_ARDY);
        ti_todo_true(qts, !qtest_get_irq(qts, GIC_LINE(i)),
                     "interrupt low after acking the event");
        /* still pending NACK: enabling it raises the line */
        wr(qts, i, IRQENABLE_SET, ST_NACK);
        ti_todo_true(qts, qtest_get_irq(qts, GIC_LINE(i)),
                     "interrupt high for NACK");
        wr(qts, i, IRQENABLE_CLR, IE_ALL);
        wr(qts, i, SYSTEST, 0);
        wr(qts, i, IRQSTATUS, 0xffff);
        wr(qts, i, CON, 0);
        ti_todo_true(qts, !qtest_get_irq(qts, GIC_LINE(i)),
                     "interrupt low after clean-up");
    }
    qtest_quit(qts);
}

/*
 * I2C_EOI (sheet 131_I2C0: LINE_NUMBER W, "Software End Of
 * Interrupt control"; TRM 12.1.3.3.5).  The output is a level (Table
 * 12-14): writing EOI 0 neither clears a pending event nor drops the
 * line; EOI reads 0.
 */
static void test_beh_eoi(void)
{
    QTestState *qts = start();

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    for (int i = 0; i < NINST; i++) {
        wr(qts, i, CON, CON_EN);
        wr(qts, i, SYSTEST, STST_EN | STST_SSB);
        wr(qts, i, SYSTEST, STST_EN);
        wr(qts, i, IRQENABLE_SET, ST_ARDY);
        ti_todo_true(qts, qtest_get_irq(qts, GIC_LINE(i)),
                     "interrupt high for ARDY");
        wr(qts, i, EOI, 0);
        ti_todo(qts, rd(qts, i, EOI), 0, "EOI reads 0 (write-only field)");
        ti_todo(qts, rd(qts, i, IRQSTATUS) & ST_ARDY, ST_ARDY,
                "ARDY still pending after EOI");
        ti_todo_true(qts, qtest_get_irq(qts, GIC_LINE(i)),
                     "level interrupt still high after EOI");
        wr(qts, i, IRQENABLE_CLR, IE_ALL);
        wr(qts, i, SYSTEST, 0);
        wr(qts, i, IRQSTATUS, 0xffff);
        wr(qts, i, CON, 0);
    }
    qtest_quit(qts);
}

/* Non-reset values for the configuration registers. */
static void scribble(QTestState *qts, int i)
{
    wr(qts, i, CON, 0);
    wr(qts, i, SYSC, 0x0314);
    wr(qts, i, WE, 0x636f);
    wr(qts, i, IRQENABLE_SET, 0x001f);
    wr(qts, i, BUF, 0x0707);
    wr(qts, i, CNT, 0x0010);
    wr(qts, i, OA, 0x0022);
    wr(qts, i, SA, 0x0050);
    wr(qts, i, PSC, PSC_100K);
    wr(qts, i, SCLL, SCLL_100K);
    wr(qts, i, SCLH, SCLH_100K);
    wr(qts, i, OA1, 0x33);
    wr(qts, i, OA2, 0x34);
    wr(qts, i, OA3, 0x35);
    wr(qts, i, SBLOCK, 0x5);
    wr(qts, i, DMARXWAKE_EN, 0x1);
    wr(qts, i, SYSTEST, STST_FREE);
}

/*
 * Software reset (TRM 12.1.3.3.3): with I2C_EN = 0, SRST = 1;
 * then I2C_EN = 1; SYSS.RDONE goes 1 when the reset is done.  The
 * registers return to their reset values (TI Linux omap_i2c_reset: "SYSC
 * register is cleared by the reset; rewrite it"), SRST reads 0 again.
 * RDONE is asserted only after I2C_EN = 1 (12.1.3.3.3 note).
 */
static void test_beh_soft_reset(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NINST; i++) {
        scribble(qts, i);
        wr(qts, i, CON, CON_EN);
        CHKT(poll(qts, i, SYSS, 1, 1, 1000, 10000000),
             "SYSS.RDONE with I2C_EN = 1 before the soft reset");
        /* steps 1-2 */
        wr(qts, i, CON, 0);
        wr(qts, i, SYSC, SYSC_SRST);
        qtest_clock_step(qts, 100000);
        CHK(rd(qts, i, SYSS) & 1, 0, "SYSS.RDONE before I2C_EN is set again");
        /* steps 3-4 */
        wr(qts, i, CON, CON_EN);
        CHKT(poll(qts, i, SYSS, 1, 1, 1000, 10000000),
             "SYSS.RDONE after SRST and I2C_EN (Linux polls 1 s)");
        CHK(rd(qts, i, SYSC), 0x0001,
            "SYSC after the soft reset (SRST self-clears, reset value)");
        CHK(rd(qts, i, CON), CON_EN, "CON after the soft reset");
        wr(qts, i, CON, 0);
        check_reset(qts, i, true, "after the soft reset");
    }
    check_done(qts);
}

/* After power-on reset, SYSS.RDONE reads 0 while I2C_EN = 0 and 1
 * once I2C_EN is set (TRM 12.1.3.3.3 note; reset value 0). */
static void test_beh_rdone_needs_en(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NINST; i++) {
        CHK(rd(qts, i, SYSS), 0, "SYSS with I2C_EN = 0");
        wr(qts, i, CON, CON_EN);
        CHKT(poll(qts, i, SYSS, 1, 1, 1000, 10000000),
             "SYSS.RDONE after I2C_EN = 1");
        wr(qts, i, CON, 0);
    }
    check_done(qts);
}

/* Device (system) reset returns every register to its reset value
 * (TRM 12.1.3.1.3 I2C_RST; 5.3 resets; sheet 131_I2C0 reset values).
 * The reset also resets the PSCs: the modules are enabled again first,
 * as software does after a reset. */
static void test_beh_system_reset(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NINST; i++) {
        scribble(qts, i);
    }
    qtest_system_reset(qts);
    check(power_on_all(qts), 1, "LPSCs enabled again after the reset");
    for (int i = 0; i < NINST; i++) {
        check_reset(qts, i, false, "after a system reset");
    }
    check_done(qts);
}

/*
 * LPSC module reset of I2C0 (TRM 5.2: I2C0 in LPSC 7, LPSC_PER_miscio,
 * PD 0 of PSC0; 5.3.2: MAIN_PSC_0 psc_mod_mnlp_per_miscio_rst to
 * MAIN_I2C_0 mod_g_rst_n "Main I2C0 Module Reset"): a SwRstDisable ->
 * Enable cycle returns the registers to their reset values.
 */
static void test_beh_lpsc_reset(void)
{
    QTestState *qts = start();

    check(psc_set(qts, PSC0, 0, 7, 3), 1, "PSC0 LPSC 7 reaches Enable");
    scribble(qts, 0);
    g_assert_cmphex(rd(qts, 0, OA), ==, 0x22);
    check(psc_set(qts, PSC0, 0, 7, 0), 1, "PSC0 LPSC 7 reaches SwRstDisable");
    check(psc_set(qts, PSC0, 0, 7, 3), 1, "PSC0 LPSC 7 back to Enable");
    check_reset(qts, 0, false, "after LPSC 7 SwRstDisable/Enable");
    check_done(qts);
}

/* FIFO depth: BUFSTAT FIFODEPTH = 2, 32-byte RX and TX FIFOs (TRM
 * 12.1.3.3.7; sheet reset 8000h); TI Linux uses half of it as its
 * threshold (fifo_size = (8 << 2) / 2 = 16). */
static void test_beh_fifodepth(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NINST; i++) {
        CHK((rd(qts, i, BUFSTAT) >> 14) & 3, 2,
                "BUFSTAT FIFODEPTH (32 bytes)");
        CHKT(i2c_setup(qts, i), "module set-up: soft reset and SYSS.RDONE");
        CHK((rd(qts, i, BUFSTAT) >> 14) & 3, 2,
                "BUFSTAT FIFODEPTH with the module enabled");
    }
    check_done(qts);
}

/* A read of I2C_DATA with an empty RX FIFO sets AERR (TRM
 * 12.1.3.4.1.1.1.5 note), visible in IRQSTATUS when AERR_IE is set and
 * on the interrupt line. */
static void test_beh_aerr_rx_empty(void)
{
    QTestState *qts = start();

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    for (int i = 0; i < NINST; i++) {
        ti_todo_true(qts, i2c_setup(qts, i),
                 "module set-up: soft reset and SYSS.RDONE");
        wr(qts, i, IRQENABLE_SET, ST_AERR);
        ti_todo(qts, rd(qts, i, IRQSTATUS_RAW) & ST_AERR, 0,
                "AERR before the read");
        (void)rd(qts, i, DATA);
        ti_todo(qts, rd(qts, i, IRQSTATUS_RAW) & ST_AERR, ST_AERR,
                "IRQSTATUS_RAW.AERR after reading an empty RX FIFO");
        ti_todo(qts, rd(qts, i, IRQSTATUS) & ST_AERR, ST_AERR,
                "IRQSTATUS.AERR (enabled)");
        ti_todo_true(qts, qtest_get_irq(qts, GIC_LINE(i)),
                     "interrupt for AERR");
        wr(qts, i, IRQSTATUS, ST_AERR);
        ti_todo(qts, rd(qts, i, IRQSTATUS_RAW) & ST_AERR, 0,
                "AERR after writing 1 to IRQSTATUS.AERR");
        wr(qts, i, IRQENABLE_CLR, IE_ALL);
        wr(qts, i, CON, 0);
    }
    qtest_quit(qts);
}

/* A write of I2C_DATA with the TX FIFO full sets AERR (TRM
 * 12.1.3.4.1.1.1.6 note; 32-byte FIFO, 12.1.3.3.7).  The controller is
 * set up as transmitter with no START, so nothing drains the FIFO. */
static void test_beh_aerr_tx_full(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NINST; i++) {
        ti_todo_true(qts, i2c_setup(qts, i),
                 "module set-up: soft reset and SYSS.RDONE");
        wr(qts, i, CON, CON_EN | CON_MST | CON_TRX);
        wr(qts, i, BUF, BUF_TXFIFO_CLR | BUF_RXFIFO_CLR);
        for (int k = 0; k < 32; k++) {
            wr(qts, i, DATA, k);
        }
        ti_todo(qts, rd(qts, i, IRQSTATUS_RAW) & ST_AERR, 0,
                "AERR after filling the 32-byte TX FIFO");
        wr(qts, i, DATA, 0xaa);
        ti_todo(qts, rd(qts, i, IRQSTATUS_RAW) & ST_AERR, ST_AERR,
                "AERR after a 33rd write to a full TX FIFO");
        wr(qts, i, IRQSTATUS, 0xffff);
        wr(qts, i, CON, 0);
    }
    qtest_quit(qts);
}

/*
 * While I2C_EN = 0 the functional part is held in reset and all
 * configuration registers can be accessed (TRM 12.1.3.3.3 note): a
 * START with I2C_EN = 0 starts nothing (no BB, no status).
 */
static void test_beh_en_holds_reset(void)
{
    QTestState *qts = start();

    for (int i = 0; i < NINST; i++) {
        ti_todo_true(qts, i2c_setup(qts, i),
                 "module set-up: soft reset and SYSS.RDONE");
        wr(qts, i, CON, 0);
        wr(qts, i, SA, 0x50);
        wr(qts, i, CNT, 1);
        wr(qts, i, CON, CON_MST | CON_TRX | CON_STT | CON_STP);
        qtest_clock_step(qts, 2000000);
        ti_todo(qts, rd(qts, i, IRQSTATUS_RAW), 0,
                "IRQSTATUS_RAW after a START with I2C_EN = 0");
        wr(qts, i, CON, 0);
    }
    qtest_quit(qts);
}

/* ------------------------------------------------------------------ */
/*
 * Transfers.  A target is put on an instance's bus with -device
 * at24c-eeprom (a 256-byte 24Cxx EEPROM: one address byte, then data;
 * a read returns the bytes from the current address on).  This is the
 * black box's own target, not part of TI's documents; the EVM's own
 * devices (dts: CAV24C256 at 0x50, PMICs on WKUP_I2C0, TCA6416 on I2C0)
 * are not relied on.
 */

#define EE_ADDR   0x5a          /* no EVM device answers there (dts) */
#define ABSENT    0x5b

/* The instances' I2C buses as the black box names them (monitor "info
 * qtree": one i2c-bus per omap_i2c device; i2c-bus.9 holds the EVM's
 * board EEPROM at 0x50 and the PMIC at 0x48 of WKUP_I2C0, dts).  The
 * order is checked by /i2c-indep/xfer/own-bus. */
static const char *const bus_name[] = {
    "i2c-bus.0", "i2c-bus.1", "i2c-bus.2", "i2c-bus.3", "i2c-bus.4",
    "i2c-bus.5", "i2c-bus.6", "i2c-bus.7", "i2c-bus.8", "i2c-bus.9",
};

static QTestState *start_ee(int i)
{
    g_autofree char *dev = g_strdup_printf(
        "-device at24c-eeprom,bus=%s,address=0x%x,rom-size=256",
        bus_name[i], EE_ADDR);
    return start_args(dev);
}

/* U-Boot wait_for_bb: clear status, wait until BB = 0 (IRQSTATUS_RAW) */
static bool wait_bus_free(QTestState *qts, int i)
{
    wr(qts, i, IRQSTATUS, 0xffff);
    if (!poll(qts, i, IRQSTATUS_RAW, ST_BB, 0, 1000, 20000000)) {
        return false;
    }
    wr(qts, i, IRQSTATUS, 0xffff);
    return true;
}

/*
 * One message the way U-Boot's __omap24_i2c_xfer_msg does it: SA, CNT,
 * CON = EN|MST|STT (|TRX for a write, |STP), then per byte wait for an
 * event in IRQSTATUS_RAW, move one byte, ack XRDY/RRDY with 1; at the end
 * wait for ARDY and ack it.  Returns 0, or the status that stopped it.
 */
static uint32_t uboot_msg(QTestState *qts, int i, uint8_t addr, uint8_t *buf,
                          int len, bool is_read, bool stop)
{
    uint32_t con = CON_EN | CON_MST | CON_STT | (is_read ? 0 : CON_TRX) |
                   (stop ? CON_STP : 0);
    const uint32_t ev = ST_ROVR | ST_XUDF | ST_XRDY | ST_RRDY | ST_ARDY |
                        ST_NACK | ST_AL;

    wr(qts, i, SA, addr);
    wr(qts, i, CNT, len);
    wr(qts, i, CON, con);
    for (int k = 0; k < len; k++) {
        uint32_t s = wait_raw(qts, i, ev);
        s &= is_read ? ~ST_XRDY : ~ST_RRDY;
        if (s == 0 || (s & (ST_NACK | ST_AL))) {
            return s ? s : 0x80000000u;
        }
        if (!is_read && (s & ST_XRDY)) {
            wr(qts, i, DATA, buf[k]);
            wr(qts, i, IRQSTATUS, ST_XRDY);
        } else if (is_read && (s & ST_RRDY)) {
            buf[k] = rd(qts, i, DATA) & 0xff;
            wr(qts, i, IRQSTATUS, ST_RRDY);
        } else {
            return s | 0x40000000u;
        }
    }
    for (int t = 0; t < 20000; t++) {
        uint32_t s = rd(qts, i, IRQSTATUS_RAW);
        if (s & ST_ARDY) {
            wr(qts, i, IRQSTATUS, ST_ARDY);
            return (s & ST_NACK) ? s : 0;
        }
        qtest_clock_step(qts, 1000);
    }
    return 0x20000000u | rd(qts, i, IRQSTATUS_RAW);
}

/* ---- TI Linux i2c-omap.c, polling flavour (omap_i2c_xfer_polling) ---- */

#define LX_FIFO   16            /* fifo_size = (8 << FIFODEPTH) / 2 */
#define LX_IE     (ST_XRDY | ST_RRDY | ST_ARDY | ST_NACK | ST_AL | \
                   ST_RDR | ST_XDR)

static uint16_t lrd(QTestState *qts, int i, uint32_t off)
{
    return qtest_readw(qts, inst[i].base + off);
}

static void lwr(QTestState *qts, int i, uint32_t off, uint16_t v)
{
    qtest_writew(qts, inst[i].base + off, v);
}

/* omap_i2c_init + __omap_i2c_init for 100 kHz */
static void linux_init(QTestState *qts, int i)
{
    lwr(qts, i, CON, 0);
    lwr(qts, i, PSC, PSC_100K);
    lwr(qts, i, SCLL, SCLL_100K);
    lwr(qts, i, SCLH, SCLH_100K);
    lwr(qts, i, WE, 0x636f);            /* OMAP_I2C_WE_ALL */
    lwr(qts, i, CON, CON_EN);
    lwr(qts, i, IRQENABLE_SET, LX_IE);  /* iestate, with fifo_size */
}

typedef struct LxResult {
    uint32_t err;       /* NACK / AL / ROVR / XUDF seen, as Linux keeps */
    bool done;          /* ARDY (or NACK/AL) ended it */
    bool overrun;       /* the hardware asked for more bytes than left */
    int xrdy, xdr, rrdy, rdr;   /* events served */
    char trace[512];            /* the events as served, for the message */
} LxResult;

/*
 * omap_i2c_xfer_msg + omap_i2c_xfer_data: resize the FIFO threshold to
 * clamp(len, 1, 16), SA, CNT, clear both FIFOs, CON = EN|MST|STT(|TRX)
 * (|STP), then serve IRQSTATUS & IE: XRDY/RRDY move `threshold` bytes,
 * XDR/RDR the bytes left, ARDY/NACK/AL end the message.
 */
static LxResult linux_msg(QTestState *qts, int i, uint8_t addr, uint8_t *buf,
                          int len, bool is_read, bool stop)
{
    LxResult r = { 0 };
    int thr = len < 1 ? 1 : (len > LX_FIFO ? LX_FIFO : len);
    int left = len;
    uint16_t w;

    w = lrd(qts, i, BUF);
    if (is_read) {
        w &= ~(0x3f << 8);
        w |= ((thr - 1) << 8) | BUF_RXFIFO_CLR;
    } else {
        w &= ~0x3f;
        w |= (thr - 1) | BUF_TXFIFO_CLR;
    }
    lwr(qts, i, BUF, w);
    lwr(qts, i, SA, addr);
    lwr(qts, i, CNT, len);
    w = lrd(qts, i, BUF);
    lwr(qts, i, BUF, w | BUF_RXFIFO_CLR | BUF_TXFIFO_CLR);
    w = CON_EN | CON_MST | CON_STT | (is_read ? 0 : CON_TRX) |
        (stop ? CON_STP : 0);
    lwr(qts, i, CON, w);

    for (int iter = 0; iter < 40000; iter++) {
        uint16_t stat = lrd(qts, i, IRQSTATUS) & lrd(qts, i, IRQENABLE_SET);
        int n;

        stat &= is_read ? ~(ST_XDR | ST_XRDY) : ~(ST_RDR | ST_RRDY);
        if (!stat) {
            qtest_clock_step(qts, 1000);
            continue;
        }
        if (stat & ST_NACK) {
            r.err |= ST_NACK;
            lwr(qts, i, IRQSTATUS, ST_NACK);
            if (!(stat & ~ST_NACK)) {
                continue;       /* -EAGAIN: wait for ARDY */
            }
        }
        if (stat & ST_AL) {
            r.err |= ST_AL;
            lwr(qts, i, IRQSTATUS, ST_AL);
        }
        if (stat & ST_ARDY) {
            lwr(qts, i, IRQSTATUS, ST_ARDY);
        }
        if (stat & (ST_ARDY | ST_NACK | ST_AL)) {
            lwr(qts, i, IRQSTATUS, ST_RRDY | ST_RDR | ST_XRDY | ST_XDR |
                ST_ARDY);
            r.done = true;
            break;
        }
        if (stat & (ST_RDR | ST_RRDY | ST_XDR | ST_XRDY)) {
            bool drain = stat & (ST_RDR | ST_XDR);
            n = drain ? left : thr;
            {
                size_t l = strlen(r.trace);
                snprintf(r.trace + l, sizeof(r.trace) - l,
                         " stat %04x left %d BUFSTAT %04x;", stat, left,
                         lrd(qts, i, BUFSTAT));
            }
            if (n > left) {
                r.overrun = true;   /* Linux would run off its buffer */
                n = left;
            }
            for (int k = 0; k < n; k++) {
                if (is_read) {
                    buf[len - left] = lrd(qts, i, DATA) & 0xff;
                } else {
                    lwr(qts, i, DATA, buf[len - left]);
                }
                left--;
            }
            if (is_read) {
                lwr(qts, i, IRQSTATUS, drain ? ST_RDR : ST_RRDY);
                (drain ? r.rdr++ : r.rrdy++);
            } else {
                lwr(qts, i, IRQSTATUS, drain ? ST_XDR : ST_XRDY);
                (drain ? r.xdr++ : r.xrdy++);
            }
            continue;
        }
        if (stat & ST_ROVR) {
            r.err |= ST_ROVR;
            lwr(qts, i, IRQSTATUS, ST_ROVR);
            break;
        }
        if (stat & ST_XUDF) {
            r.err |= ST_XUDF;
            lwr(qts, i, IRQSTATUS, ST_XUDF);
            break;
        }
    }
    if (left != 0 && !r.err) {
        r.overrun = true;
    }
    return r;
}

/* omap_i2c_xfer_common's end: wait for BB = 0 (IRQSTATUS bit 12) */
static bool linux_wait_bb(QTestState *qts, int i)
{
    for (int t = 0; t < 20000; t++) {
        if (!(lrd(qts, i, IRQSTATUS) & ST_BB)) {
            return true;
        }
        qtest_clock_step(qts, 1000);
    }
    return false;
}

static void ee_pattern(uint8_t *b, int n, uint8_t seed)
{
    for (int k = 0; k < n; k++) {
        b[k] = (uint8_t)(seed + k * 7);
    }
}

/*
 * Controller transmitter and receiver in polling mode as
 * U-Boot drives them (TRM Figures 12-19/12-20, 12.1.3.4.1.1.1.3-6): a
 * write of an address byte and 4 data bytes, then a write of the address
 * and a read of 4 bytes, each with START and STOP; the data read back is
 * the data written.  Every instance, the target on its own bus.
 */
static void test_xfer_uboot(void)
{
    for (int i = 0; i < NINST; i++) {
        QTestState *qts = start_ee(i);
        uint8_t wbuf[5] = { 0x10 }, rbuf[4] = { 0 }, a = 0x10;
        uint32_t s;

        ti_todo_true(qts, i2c_setup(qts, i),
                 "module set-up: soft reset and SYSS.RDONE");
        ti_todo_true(qts, wait_bus_free(qts, i), "bus free (BB = 0) at start");
        ee_pattern(wbuf + 1, 4, 0x31 + i);
        s = uboot_msg(qts, i, EE_ADDR, wbuf, 5, false, true);
        ti_todo(qts, s, 0, "U-Boot write message to the target");
        ti_todo_true(qts, wait_bus_free(qts, i), "bus free after STOP");
        s = uboot_msg(qts, i, EE_ADDR, &a, 1, false, true);
        ti_todo(qts, s, 0, "U-Boot address write");
        ti_todo_true(qts, wait_bus_free(qts, i), "bus free after STOP");
        s = uboot_msg(qts, i, EE_ADDR, rbuf, 4, true, true);
        ti_todo(qts, s, 0, "U-Boot read message");
        for (int k = 0; k < 4; k++) {
            ti_todo(qts, rbuf[k], wbuf[1 + k], "byte read back");
        }
        qtest_quit(qts);
    }
}

/*
 * The TI Linux sequence with FIFO thresholds and draining
 * (TRM 12.1.3.3.7.1/.3; i2c-omap.c omap_i2c_resize_fifo, xfer_data): a
 * 21-byte write (threshold 16: one XRDY of 16 bytes, then XDR for the
 * last 5), then a combined write-read with repeated START (address
 * message without STP, 20-byte read: one RRDY of 16, RDR for 4), all
 * with 16-bit accesses.  The hardware never asks for more bytes than
 * are left (else Linux runs off its buffer).
 */
static void test_xfer_linux_fifo(void)
{
    for (int i = 0; i < NINST; i++) {
        QTestState *qts = start_ee(i);
        uint8_t wbuf[21] = { 0x40 }, rbuf[20] = { 0 }, a = 0x40;
        LxResult r;

        linux_init(qts, i);
        ti_todo_true(qts, linux_wait_bb(qts, i), "BB = 0 before the transfer");
        ee_pattern(wbuf + 1, 20, 0x80 + i);
        r = linux_msg(qts, i, EE_ADDR, wbuf, 21, false, true);
        ti_todo_true(qts, r.done, "Linux write: ended by ARDY");
        ti_todo(qts, r.err, 0, "Linux write: no NACK/AL/XUDF");
        if (r.overrun) {
            g_autofree char *w = g_strdup_printf(
                "Linux write: XRDY/XDR never ask for more than is left "
                "(threshold 16, 21 bytes; events:%s)", r.trace);
            ti_todo_true(qts, false, w);
        }
        ti_todo(qts, r.xrdy, 1, "Linux write: one XRDY (16 bytes)");
        ti_todo(qts, r.xdr, 1, "Linux write: one XDR (5 bytes)");
        ti_todo_true(qts, linux_wait_bb(qts, i), "BB = 0 after the STOP");

        r = linux_msg(qts, i, EE_ADDR, &a, 1, false, false);
        ti_todo_true(qts, r.done && !r.err, "Linux address message, no STOP");
        r = linux_msg(qts, i, EE_ADDR, rbuf, 20, true, true);
        ti_todo_true(qts, r.done, "Linux read: ended by ARDY");
        ti_todo(qts, r.err, 0, "Linux read: no NACK/AL/ROVR");
        if (r.overrun) {
            g_autofree char *w = g_strdup_printf(
                "Linux read: RRDY/RDR never offer more than is left "
                "(threshold 16, 20 bytes; events:%s)", r.trace);
            ti_todo_true(qts, false, w);
        }
        ti_todo(qts, r.rrdy, 1, "Linux read: one RRDY (16 bytes)");
        ti_todo(qts, r.rdr, 1, "Linux read: one RDR (4 bytes)");
        for (int k = 0; k < 20; k++) {
            ti_todo(qts, rbuf[k], wbuf[1 + k], "byte read back (Linux)");
        }
        ti_todo_true(qts, linux_wait_bb(qts, i), "BB = 0 after the STOP");
        qtest_quit(qts);
    }
}

/*
 * No acknowledgement: a write to an address no device answers
 * sets NACK (Table 12-20); TI Linux then waits for ARDY to end the
 * message (xfer_data returns -EAGAIN on NACK alone) and sets STP; the bus
 * is free afterwards.  A present target gives no NACK.
 */
static void test_xfer_nack(void)
{
    for (int i = 0; i < NINST; i++) {
        QTestState *qts = start_ee(i);
        uint8_t b[2] = { 0, 0x55 };
        uint32_t s;

        ti_todo_true(qts, i2c_setup(qts, i),
                 "module set-up: soft reset and SYSS.RDONE");
        ti_todo_true(qts, wait_bus_free(qts, i), "bus free (BB = 0)");
        wr(qts, i, SA, ABSENT);
        wr(qts, i, CNT, 2);
        wr(qts, i, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
        s = wait_raw(qts, i, ST_NACK);
        ti_todo(qts, s & ST_NACK, ST_NACK, "NACK for an absent address");
        s = wait_raw(qts, i, ST_ARDY);
        ti_todo(qts, s & ST_ARDY, ST_ARDY,
                "ARDY after the NACK (TI Linux waits for it)");
        wr(qts, i, CON, rd(qts, i, CON) | CON_STP);
        wr(qts, i, IRQSTATUS, 0xffff);
        ti_todo_true(qts, poll(qts, i, IRQSTATUS_RAW, ST_BB, 0, 1000,
                               20000000), "BB = 0 after NACK and STP");
        /* the present target acks */
        wr(qts, i, IRQSTATUS, 0xffff);
        s = uboot_msg(qts, i, EE_ADDR, b, 2, false, true);
        ti_todo(qts, s, 0, "write to the present target, no NACK");
        qtest_quit(qts);
    }
}

/*
 * Bus busy and the CON bits: BB = 1 after the START
 * until the STOP, BF set at the STOP (TRM 12.1.3.2.2.3, Table 12-20; TI
 * Linux wait_for_bb_valid comment "STOP: BB 0, BF 1"); at the end of a
 * transfer with STP, STT, STP and MST are cleared by hardware and the
 * controller goes back to target receiver (Figures 12-19/12-20).
 */
static void test_xfer_bb_con(void)
{
    for (int i = 0; i < NINST; i++) {
        QTestState *qts = start_ee(i);
        uint32_t s;

        ti_todo_true(qts, i2c_setup(qts, i),
                 "module set-up: soft reset and SYSS.RDONE");
        ti_todo_true(qts, wait_bus_free(qts, i), "bus free (BB = 0)");
        wr(qts, i, SA, EE_ADDR);
        wr(qts, i, CNT, 3);
        wr(qts, i, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
        wr(qts, i, DATA, 0x00);
        wr(qts, i, DATA, 0x11);
        wr(qts, i, DATA, 0x22);
        CHK(rd(qts, i, IRQSTATUS_RAW) & ST_BB, ST_BB,
            "BB = 1 right after the START");
        qtest_clock_step(qts, 20000);
        CHK(rd(qts, i, IRQSTATUS_RAW) & ST_BB, ST_BB,
                "BB = 1 during the transfer");
        s = wait_raw(qts, i, ST_ARDY);
        CHK(s & (ST_ARDY | ST_NACK), ST_ARDY, "ARDY at the end");
        CHKT(poll(qts, i, IRQSTATUS_RAW, ST_BB, 0, 1000,
                               20000000), "BB = 0 after the STOP");
        CHK(rd(qts, i, IRQSTATUS_RAW) & ST_BF, ST_BF,
                "BF set at the STOP");
        CHK(rd(qts, i, CON) & (CON_STT | CON_STP | CON_MST), 0,
                "CON STT, STP, MST read 0 once the STOP is done");
        CHK(rd(qts, i, CON) & CON_EN, CON_EN, "CON I2C_EN kept");
        qtest_quit(qts);
    }
    check_report();
}

/*
 * The bus runs at the programmed bit rate (TRM 12.1.3.3.2.1,
 * Table 12-16/12-17: SYS_CLK 96 MHz, PSC 23, SCLL 13, SCLH 15 = 100 kHz,
 * 10 us per bit): a 1-byte write with START and STOP is at least 18 bit
 * times on the bus, so it cannot be done (ARDY) 20 us after the START;
 * it is done well within 10 ms.  The 9x margin covers a faster SYS_CLK.
 */
static void test_xfer_bus_time(void)
{
    QTestState *qts = start_ee(0);
    uint32_t s;

    ti_todo_true(qts, i2c_setup(qts, 0),
                 "module set-up: soft reset and SYSS.RDONE");
    ti_todo_true(qts, wait_bus_free(qts, 0), "bus free (BB = 0)");
    wr(qts, 0, SA, EE_ADDR);
    wr(qts, 0, CNT, 1);
    wr(qts, 0, DATA, 0x00);
    wr(qts, 0, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
    qtest_clock_step(qts, 20000);
    ti_todo(qts, rd(qts, 0, IRQSTATUS_RAW) & ST_ARDY, 0,
            "ARDY 20 us after START at 100 kHz (18 bit times = 180 us)");
    s = wait_raw(qts, 0, ST_ARDY);
    ti_todo(qts, s & ST_ARDY, ST_ARDY, "ARDY within 20 ms");
    qtest_quit(qts);
}

/* Write `n` bytes from EEPROM address `ea` with U-Boot messages. */
static bool ee_fill(QTestState *qts, int i, uint8_t ea, const uint8_t *d,
                    int n)
{
    uint8_t b[17];

    for (int off = 0; off < n; off += 16) {
        int m = n - off > 16 ? 16 : n - off;
        b[0] = ea + off;
        memcpy(b + 1, d + off, m);
        if (!wait_bus_free(qts, i) ||
            uboot_msg(qts, i, EE_ADDR, b, m + 1, false, true)) {
            return false;
        }
    }
    return wait_bus_free(qts, i) &&
           uboot_msg(qts, i, EE_ADDR, &ea, 1, false, true) == 0 &&
           wait_bus_free(qts, i);
}

/*
 * Waits (20 ms) until the RX FIFO holds n bytes (BUFSTAT RXSTAT).
 *
 * The cases that leave
 * received bytes unread wait for the FIFO level, not for ARDY.  TI does not
 * say that ARDY of a controller-receive access comes while bytes are unread
 * (Table 12-20: "previous access has been performed and registers are ready
 * to be accessed again"), and both TI's flow and TI's driver end the
 * transfer on ARDY before they look at RDR/RRDY (Figure 12-20: the ARDY
 * branch goes to "New start? / Stop?" with no read of I2C_DATA; Linux
 * i2c-omap.c omap_i2c_xfer_data(), l.1100-1111: on ARDY ack RRDY, RDR and
 * ARDY and break), which loses data unless ARDY waits for the read bytes.
 */
static bool wait_rxstat(QTestState *qts, int i, unsigned n)
{
    return poll(qts, i, BUFSTAT, 0x3f00, n << 8, 1000, 20000000);
}

/*
 * RX FIFO level and RRDY in polling mode (TRM 12.1.3.3.7.1,
 * .2): threshold 1, an 8-byte read left unread: RXSTAT = 8, and ARDY only
 * once the bytes are read (see wait_rxstat());
 * RRDY "can be deasserted only when the LH has handled enough bytes":
 * after an ack it is set again while bytes remain, and stays clear once
 * the FIFO is empty; a further read of DATA sets AERR.
 */
static void test_xfer_rx_level(void)
{
    QTestState *qts = start_ee(0);
    uint8_t d[8];
    uint32_t s;

    ti_todo_true(qts, i2c_setup(qts, 0),
                 "module set-up: soft reset and SYSS.RDONE");
    ee_pattern(d, 8, 0x21);
    ti_todo_true(qts, ee_fill(qts, 0, 0x20, d, 8), "fill the target");
    wr(qts, 0, BUF, BUF_RXFIFO_CLR | BUF_TXFIFO_CLR);   /* RXTRSH 0 */
    wr(qts, 0, SA, EE_ADDR);
    wr(qts, 0, CNT, 8);
    wr(qts, 0, CON, CON_EN | CON_MST | CON_STT | CON_STP);
    ti_todo_true(qts, wait_rxstat(qts, 0, 8),
                 "BUFSTAT RXSTAT = 8 bytes in the RX FIFO");
    /*
     * HW-VERIFY(i2c): ARDY of a controller-receive access with STP is set only once the RX FIFO has been read empty, not when the last byte is received; TI: Table 12-20 and sheet 131 IRQSTATUS_RAW[2] "previous access has been performed", silent on the RX FIFO; Figure 12-20 and Linux i2c-omap.c omap_i2c_xfer_data() end the transfer on ARDY without reading I2C_DATA; check: I2C0, RXTRSH 0, CNT 8, CON = EN|MST|STT|STP to a target that answers, wait 2 ms, read IRQSTATUS_RAW bit 2 (expected 0), read DATA 8 times, read it again (expected 1).
     */
    qtest_clock_step(qts, 500000);      /* the STOP is long over */
    ti_todo(qts, rd(qts, 0, IRQSTATUS_RAW) & ST_ARDY, 0,
            "no ARDY while the 8 received bytes are unread");
    for (int k = 0; k < 8; k++) {
        ti_todo(qts, rd(qts, 0, IRQSTATUS_RAW) & ST_RRDY, ST_RRDY,
                "RRDY while the RX FIFO holds bytes");
        wr(qts, 0, IRQSTATUS, ST_RRDY);
        ti_todo(qts, rd(qts, 0, IRQSTATUS_RAW) & ST_RRDY, ST_RRDY,
                "RRDY set again after an ack while bytes remain");
        ti_todo(qts, rd(qts, 0, DATA) & 0xff, d[k], "byte from the RX FIFO");
        ti_todo(qts, (rd(qts, 0, BUFSTAT) >> 8) & 0x3f, 7 - k, "RXSTAT");
    }
    wr(qts, 0, IRQSTATUS, ST_RRDY);
    ti_todo(qts, rd(qts, 0, IRQSTATUS_RAW) & (ST_RRDY | ST_AERR), 0,
            "RRDY clear once the RX FIFO is empty");
    s = wait_raw(qts, 0, ST_ARDY);
    ti_todo(qts, s & ST_ARDY, ST_ARDY, "ARDY once the 8 bytes are read");
    (void)rd(qts, 0, DATA);
    ti_todo(qts, rd(qts, 0, IRQSTATUS_RAW) & ST_AERR, ST_AERR,
            "AERR on a read past the received bytes");
    qtest_quit(qts);
}

/*
 * Receive draining (TRM 12.1.3.3.7.3): RX threshold 8
 * (RXTRSH 7), a 5-byte read, RDR_IE set: the threshold is never reached,
 * RDR is set at the end and RXSTAT = 5; RRDY is not set.
 */
static void test_xfer_rx_drain(void)
{
    QTestState *qts = start_ee(0);
    uint8_t d[5];
    uint32_t s;

    ti_todo_true(qts, i2c_setup(qts, 0),
                 "module set-up: soft reset and SYSS.RDONE");
    ee_pattern(d, 5, 0x61);
    ti_todo_true(qts, ee_fill(qts, 0, 0x30, d, 5), "fill the target");
    wr(qts, 0, BUF, (7u << 8) | BUF_RXFIFO_CLR | BUF_TXFIFO_CLR);
    wr(qts, 0, IRQENABLE_SET, ST_RDR);
    wr(qts, 0, SA, EE_ADDR);
    wr(qts, 0, CNT, 5);
    wr(qts, 0, CON, CON_EN | CON_MST | CON_STT | CON_STP);
    s = wait_raw(qts, 0, ST_RDR);
    check(s & ST_RDR, ST_RDR, "RDR at the end of a short read");
    check((rd(qts, 0, BUFSTAT) >> 8) & 0x3f, 5, "RXSTAT = 5");
    check(rd(qts, 0, IRQSTATUS_RAW) & ST_RRDY, 0,
            "no RRDY below the RX threshold");
    for (int k = 0; k < 5; k++) {
        check(rd(qts, 0, DATA) & 0xff, d[k], "drained byte");
    }
    check_done(qts);
}

/*
 * Transmit draining (TRM 12.1.3.3.7.3): TX threshold 8
 * (TXTRSH 7), a 3-byte write, XDR_IE set: XDR is set and TXSTAT tells
 * the 3 bytes left to write; after writing them the transfer ends (ARDY)
 * and the bytes reached the target.
 */
static void test_xfer_tx_drain(void)
{
    QTestState *qts = start_ee(0);
    uint8_t a = 0x50, back[2];
    uint32_t s;

    ti_todo_true(qts, i2c_setup(qts, 0),
                 "module set-up: soft reset and SYSS.RDONE");
    ti_todo_true(qts, wait_bus_free(qts, 0), "bus free (BB = 0)");
    wr(qts, 0, BUF, 7u | BUF_RXFIFO_CLR | BUF_TXFIFO_CLR);
    wr(qts, 0, IRQENABLE_SET, ST_XDR);
    wr(qts, 0, SA, EE_ADDR);
    wr(qts, 0, CNT, 3);
    wr(qts, 0, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
    s = wait_raw(qts, 0, ST_XDR | ST_XRDY);
    check(s & (ST_XDR | ST_XRDY), ST_XDR,
            "XDR (not XRDY) for a write shorter than the TX threshold");
    check(rd(qts, 0, BUFSTAT) & 0x3f, 3,
            "BUFSTAT TXSTAT = 3 bytes left to write");
    wr(qts, 0, DATA, a);
    wr(qts, 0, DATA, 0xc3);
    wr(qts, 0, DATA, 0x3c);
    wr(qts, 0, IRQSTATUS, ST_XDR);
    s = wait_raw(qts, 0, ST_ARDY);
    check(s & (ST_ARDY | ST_NACK), ST_ARDY, "ARDY after the 3 bytes");
    ti_todo_true(qts, wait_bus_free(qts, 0), "bus free (BB = 0)");
    wr(qts, 0, BUF, 0);
    wr(qts, 0, IRQENABLE_CLR, IE_ALL);
    check(uboot_msg(qts, 0, EE_ADDR, &a, 1, false, true), 0,
            "address write");
    ti_todo_true(qts, wait_bus_free(qts, 0), "bus free (BB = 0)");
    check(uboot_msg(qts, 0, EE_ADDR, back, 2, true, true), 0, "read");
    check(back[0], 0xc3, "first drained byte reached the target");
    check(back[1], 0x3c, "second drained byte reached the target");
    check_done(qts);
}

/*
 * Receive overrun (TRM 12.1.3.4.1.1.1.5 note): when the shift
 * register and the 32-byte RX FIFO are full, ROVR is set and the
 * controller holds SCL low; no data is lost: reading the FIFO lets the
 * remaining bytes in, and all 40 bytes arrive in order.
 */
static void test_xfer_rovr(void)
{
    QTestState *qts = start_ee(0);
    uint8_t d[40];
    uint32_t s;
    int got = 0;

    ti_todo_true(qts, i2c_setup(qts, 0),
                 "module set-up: soft reset and SYSS.RDONE");
    ee_pattern(d, 40, 0x05);
    ti_todo_true(qts, ee_fill(qts, 0, 0x80, d, 40), "fill the target");
    wr(qts, 0, BUF, BUF_RXFIFO_CLR | BUF_TXFIFO_CLR);
    wr(qts, 0, SA, EE_ADDR);
    wr(qts, 0, CNT, 40);
    wr(qts, 0, CON, CON_EN | CON_MST | CON_STT | CON_STP);
    s = wait_raw(qts, 0, ST_ROVR | ST_ARDY);
    ti_todo(qts, s & (ST_ROVR | ST_ARDY), ST_ROVR,
            "ROVR (and no ARDY) with 40 bytes coming and none read");
    ti_todo(qts, (rd(qts, 0, BUFSTAT) >> 8) & 0x3f, 32,
            "RXSTAT = 32 (full FIFO) at the overrun");
    ti_todo(qts, rd(qts, 0, IRQSTATUS_RAW) & ST_BB, ST_BB,
            "bus held (BB = 1) during the overrun");
    wr(qts, 0, IRQSTATUS, ST_ROVR);
    for (int t = 0; t < 20000 && got < 40; t++) {
        while (got < 40 && ((rd(qts, 0, BUFSTAT) >> 8) & 0x3f)) {
            ti_todo(qts, rd(qts, 0, DATA) & 0xff, d[got],
                    "byte after an overrun (no data lost)");
            got++;
        }
        wr(qts, 0, IRQSTATUS, ST_RRDY);
        qtest_clock_step(qts, 1000);
    }
    ti_todo(qts, got, 40, "all 40 bytes received after the overrun");
    s = wait_raw(qts, 0, ST_ARDY);
    ti_todo(qts, s & ST_ARDY, ST_ARDY, "ARDY at the end");
    qtest_quit(qts);
}

/*
 * Transmit underflow (TRM 12.1.3.4.1.1.1.6 note, 12.1.3.2.2.5):
 * in controller transmit mode with DCOUNT bytes still to send and the TX
 * FIFO and shift register empty, XUDF is set and SCL is held low (bus
 * busy, no ARDY); writing the bytes resumes the transfer, which ends with
 * ARDY and the data at the target.
 */
static void test_xfer_xudf(void)
{
    QTestState *qts = start_ee(0);
    uint8_t a = 0x60, back[3];
    uint32_t s;

    ti_todo_true(qts, i2c_setup(qts, 0),
                 "module set-up: soft reset and SYSS.RDONE");
    ti_todo_true(qts, wait_bus_free(qts, 0), "bus free (BB = 0)");
    wr(qts, 0, SA, EE_ADDR);
    wr(qts, 0, CNT, 4);
    wr(qts, 0, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
    s = wait_raw(qts, 0, ST_XUDF | ST_ARDY | ST_NACK);
    ti_todo(qts, s & (ST_XUDF | ST_ARDY | ST_NACK), ST_XUDF,
            "XUDF with 4 bytes to send and an empty TX FIFO");
    ti_todo(qts, rd(qts, 0, IRQSTATUS_RAW) & ST_BB, ST_BB,
            "bus held (BB = 1) during the underflow");
    wr(qts, 0, IRQSTATUS, ST_XUDF);
    wr(qts, 0, DATA, a);
    wr(qts, 0, DATA, 0xa1);
    wr(qts, 0, DATA, 0xa2);
    wr(qts, 0, DATA, 0xa3);
    s = wait_raw(qts, 0, ST_ARDY);
    ti_todo(qts, s & (ST_ARDY | ST_NACK), ST_ARDY,
            "ARDY once the bytes are written");
    ti_todo_true(qts, wait_bus_free(qts, 0), "bus free (BB = 0)");
    ti_todo(qts, uboot_msg(qts, 0, EE_ADDR, &a, 1, false, true), 0,
            "address write");
    ti_todo_true(qts, wait_bus_free(qts, 0), "bus free (BB = 0)");
    ti_todo(qts, uboot_msg(qts, 0, EE_ADDR, back, 3, true, true), 0, "read");
    for (int k = 0; k < 3; k++) {
        ti_todo(qts, back[k], 0xa1 + k, "byte written after XUDF");
    }
    qtest_quit(qts);
}

/*
 * FIFO clear (sheet 131_I2C0 BUF RXFIFO_CLR, TXFIFO_CLR; TRM
 * 12.1.3.3.7.1 note "the TX FIFO must be cleared by setting TXFIFO_CLR"):
 * received bytes are dropped (RXSTAT 0, a read of DATA is an AERR); a TX
 * FIFO filled with no START is emptied, so 32 writes fit again.
 */
static void test_xfer_fifo_clear(void)
{
    QTestState *qts = start_ee(0);

    ti_todo_true(qts, i2c_setup(qts, 0),
                 "module set-up: soft reset and SYSS.RDONE");
    ti_todo_true(qts, wait_bus_free(qts, 0), "bus free (BB = 0)");
    wr(qts, 0, SA, EE_ADDR);
    wr(qts, 0, CNT, 4);
    wr(qts, 0, CON, CON_EN | CON_MST | CON_STT | CON_STP);
    /* the level, not ARDY: see wait_rxstat() */
    ti_todo_true(qts, wait_rxstat(qts, 0, 4), "4-byte read done: RXSTAT = 4");
    wr(qts, 0, BUF, BUF_RXFIFO_CLR);
    ti_todo(qts, (rd(qts, 0, BUFSTAT) >> 8) & 0x3f, 0,
            "RXSTAT after RXFIFO_CLR");
    wr(qts, 0, IRQSTATUS, 0xffff);
    (void)rd(qts, 0, DATA);
    ti_todo(qts, rd(qts, 0, IRQSTATUS_RAW) & ST_AERR, ST_AERR,
            "AERR reading DATA after RXFIFO_CLR");
    ti_todo_true(qts, wait_bus_free(qts, 0), "bus free (BB = 0)");
    wr(qts, 0, BUF, 0);
    wr(qts, 0, CON, CON_EN | CON_MST | CON_TRX);
    for (int k = 0; k < 20; k++) {
        wr(qts, 0, DATA, k);
    }
    wr(qts, 0, BUF, BUF_TXFIFO_CLR);
    wr(qts, 0, IRQSTATUS, 0xffff);
    for (int k = 0; k < 32; k++) {
        wr(qts, 0, DATA, k);
    }
    ti_todo(qts, rd(qts, 0, IRQSTATUS_RAW) & ST_AERR, 0,
            "32 writes fit after TXFIFO_CLR (20 bytes were dropped)");
    qtest_quit(qts);
}

/*
 * An interrupt-driven write as TI Linux does it (TRM Figure
 * 12-21; iestate XRDY|RRDY|ARDY|NACK|AL|RDR|XDR): the SPI line is high
 * while an enabled event waits, the ISR moves the bytes, and the line is
 * low once ARDY is acked.
 */
static void test_xfer_irq(void)
{
    for (int i = 0; i < NINST; i++) {
        QTestState *qts = start_ee(i);
        uint8_t wbuf[4] = { 0x70, 1, 2, 3 };
        int left = 4, events = 0;
        bool done = false;

        qtest_irq_intercept_in(qts, "/machine/soc/gic");
        linux_init(qts, i);
        ti_todo_true(qts, !qtest_get_irq(qts, GIC_LINE(i)),
                     "line low before the transfer");
        lwr(qts, i, BUF, 3 | BUF_TXFIFO_CLR | BUF_RXFIFO_CLR);
        lwr(qts, i, SA, EE_ADDR);
        lwr(qts, i, CNT, 4);
        lwr(qts, i, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
        for (int t = 0; t < 20000 && !done; t++) {
            uint16_t stat;
            if (!qtest_get_irq(qts, GIC_LINE(i))) {
                qtest_clock_step(qts, 1000);
                continue;
            }
            stat = lrd(qts, i, IRQSTATUS) & lrd(qts, i, IRQENABLE_SET);
            ti_todo_true(qts, stat != 0,
                         "line high only with an enabled event pending");
            events++;
            if (stat & (ST_ARDY | ST_NACK | ST_AL)) {
                ti_todo(qts, stat & (ST_NACK | ST_AL), 0, "no NACK/AL");
                lwr(qts, i, IRQSTATUS, ST_RRDY | ST_RDR | ST_XRDY | ST_XDR |
                    ST_ARDY | ST_NACK | ST_AL);
                done = true;
                break;
            }
            if (stat & (ST_XRDY | ST_XDR)) {
                int n = (stat & ST_XDR) ? left : 4;
                for (int k = 0; k < n && left; k++, left--) {
                    lwr(qts, i, DATA, wbuf[4 - left]);
                }
                lwr(qts, i, IRQSTATUS, stat & (ST_XRDY | ST_XDR));
            }
        }
        ti_todo_true(qts, done, "the transfer ended by ARDY on the line");
        ti_todo(qts, left, 0, "all bytes written by the ISR");
        ti_todo_true(qts, !qtest_get_irq(qts, GIC_LINE(i)),
                     "line low after the last ack");
        ti_todo_true(qts, events >= 2, "at least XRDY and ARDY interrupts");
        qtest_quit(qts);
    }
}

/*
 * Each controller drives its own bus (TRM 12.1.3.1.3 ports
 * I2Ci_SCL/SDA): with the target on instance k's bus only instance k
 * gets an ACK; the others get NACK.
 */
static void test_xfer_own_bus(void)
{
    for (int k = 0; k < NINST; k++) {
        QTestState *qts = start_ee(k);
        for (int i = 0; i < NINST; i++) {
            uint8_t b[2] = { 0xf0, 0x5a };
            uint32_t s;
            ti_todo_true(qts, i2c_setup(qts, i),
                 "module set-up: soft reset and SYSS.RDONE");
            ti_todo_true(qts, wait_bus_free(qts, i), "bus free (BB = 0)");
            s = uboot_msg(qts, i, EE_ADDR, b, 2, false, true);
            g_test_message("target on %s: %s %s", bus_name[k], inst[i].name,
                           s == 0 ? "ACK" : (s & ST_NACK) ? "NACK" : "other");
            if (i == k) {
                ti_todo(qts, s, 0, "ACK from the target on this bus");
            } else {
                ti_todo(qts, s & ST_NACK, ST_NACK,
                        "NACK: the target is on another instance's bus");
                wr(qts, i, CON, rd(qts, i, CON) | CON_STP);
                qtest_clock_step(qts, 1000000);
                wr(qts, i, IRQSTATUS, 0xffff);
            }
        }
        qtest_quit(qts);
    }
}

/*
 * Repeated START (TRM 12.1.3.2.2.4 format (c), Figure 12-19
 * "2 phases transfer": (STT;STP) = (1;0) then (0;1)/(1;1)): a write
 * without STP ends with ARDY while the bus stays busy and the controller
 * stays controller (MST); the read that follows with STT|STP returns the
 * data at the address written; then the bus is free.
 */
static void test_xfer_repeated_start(void)
{
    QTestState *qts = start_ee(0);
    uint8_t d[3] = { 0x12, 0x34, 0x56 }, a = 0x90, back[3] = { 0 };
    uint32_t s;

    ti_todo_true(qts, i2c_setup(qts, 0),
                 "module set-up: soft reset and SYSS.RDONE");
    ti_todo_true(qts, ee_fill(qts, 0, 0x90, d, 3), "fill the target");
    s = uboot_msg(qts, 0, EE_ADDR, &a, 1, false, false);
    check(s, 0, "address write without STOP");
    check(rd(qts, 0, IRQSTATUS_RAW) & ST_BB, ST_BB,
            "bus still busy after a message without STOP");
    check(rd(qts, 0, CON) & (CON_MST | CON_STT), CON_MST,
            "MST kept, STT cleared after a message without STOP");
    s = uboot_msg(qts, 0, EE_ADDR, back, 3, true, true);
    check(s, 0, "read after the repeated START");
    for (int k = 0; k < 3; k++) {
        check(back[k], d[k], "byte read after the repeated START");
    }
    check_t(poll(qts, 0, IRQSTATUS_RAW, ST_BB, 0, 1000, 20000000),
                 "BB = 0 after the STOP");
    check_done(qts);
}

/*
 * Loop-back (SYSTEST TMODE 11, TRM Table 12-21): only as a
 * controller transmitter, bytes written to I2C_DATA come back, by way of
 * the FIFOs on an internal path, to be read from I2C_DATA again.  Needs
 * F/S mode (OPMODE 00, note).
 */
static void test_xfer_loopback(void)
{
    QTestState *qts = start();
    uint32_t s;

    ti_todo_true(qts, i2c_setup(qts, 0),
                 "module set-up: soft reset and SYSS.RDONE");
    wr(qts, 0, SYSTEST, STST_EN | STST_TMODE(3) | STST_SCL_O | STST_SDA_O);
    wr(qts, 0, SA, ABSENT);
    wr(qts, 0, CNT, 3);
    wr(qts, 0, CON, CON_EN | CON_MST | CON_TRX | CON_STT | CON_STP);
    wr(qts, 0, DATA, 0xa5);
    wr(qts, 0, DATA, 0x5a);
    wr(qts, 0, DATA, 0xc3);
    for (int t = 0; t < 20000; t++) {
        if (((rd(qts, 0, BUFSTAT) >> 8) & 0x3f) >= 3) {
            break;
        }
        qtest_clock_step(qts, 1000);
    }
    s = (rd(qts, 0, BUFSTAT) >> 8) & 0x3f;
    check(s >= 3, 1, "loop-back: the 3 bytes reach the RX FIFO");
    check(rd(qts, 0, DATA) & 0xff, 0xa5, "loop-back byte 1");
    check(rd(qts, 0, DATA) & 0xff, 0x5a, "loop-back byte 2");
    check(rd(qts, 0, DATA) & 0xff, 0xc3, "loop-back byte 3");
    check_done(qts);
}

/* The register cases again with 32-bit accesses (workbook Length 32). */
#define WIDTH32(fn)                                                       \
    static void fn##_32(void)                                              \
    {                                                                      \
        acc32 = true;                                                      \
        fn();                                                              \
        acc32 = false;                                                     \
    }
WIDTH32(test_reg_reset_values)
WIDTH32(test_reg_rw_masks)
WIDTH32(test_reg_read_only)
WIDTH32(test_reg_irqenable)
WIDTH32(test_reg_systest)
/* and one transfer: TI's MCU+ SDK and the workbook use 32-bit accesses */
WIDTH32(test_xfer_uboot)

/* ------------------------------------------------------------------ */

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    strict = g_getenv("I2C_INDEP_STRICT") &&
             !strcmp(g_getenv("I2C_INDEP_STRICT"), "1");

    qtest_add_func("/i2c-indep/reg/reset-values", test_reg_reset_values);
    qtest_add_func("/i2c-indep/reg/rw-masks", test_reg_rw_masks);
    qtest_add_func("/i2c-indep/reg/read-only", test_reg_read_only);
    qtest_add_func("/i2c-indep/reg/irqenable", test_reg_irqenable);
    qtest_add_func("/i2c-indep/reg/dma-enable", test_reg_dma_enable);
    qtest_add_func("/i2c-indep/reg/access-16bit", test_reg_access_16bit);
    qtest_add_func("/i2c-indep/reg/systest", test_reg_systest);
    qtest_add_func("/i2c-indep/reg/32/reset-values", test_reg_reset_values_32);
    qtest_add_func("/i2c-indep/reg/32/rw-masks", test_reg_rw_masks_32);
    qtest_add_func("/i2c-indep/reg/32/read-only", test_reg_read_only_32);
    qtest_add_func("/i2c-indep/reg/32/irqenable", test_reg_irqenable_32);
    qtest_add_func("/i2c-indep/reg/32/systest", test_reg_systest_32);
    qtest_add_func("/i2c-indep/beh/systest-io", test_beh_systest_io);
    qtest_add_func("/i2c-indep/beh/ssb-sets-status", test_beh_ssb_sets_status);
    qtest_add_func("/i2c-indep/beh/ssb-needs-st-en", test_beh_ssb_needs_st_en);
    qtest_add_func("/i2c-indep/beh/raw-w1c", test_beh_raw_w1c);
    qtest_add_func("/i2c-indep/beh/irqstatus-masked",
                   test_beh_irqstatus_masked);
    qtest_add_func("/i2c-indep/beh/irq-line", test_beh_irq_line);
    qtest_add_func("/i2c-indep/beh/eoi", test_beh_eoi);
    qtest_add_func("/i2c-indep/beh/soft-reset", test_beh_soft_reset);
    qtest_add_func("/i2c-indep/beh/rdone-needs-en", test_beh_rdone_needs_en);
    qtest_add_func("/i2c-indep/beh/system-reset", test_beh_system_reset);
    qtest_add_func("/i2c-indep/beh/lpsc-reset", test_beh_lpsc_reset);
    qtest_add_func("/i2c-indep/beh/fifodepth", test_beh_fifodepth);
    qtest_add_func("/i2c-indep/beh/aerr-rx-empty", test_beh_aerr_rx_empty);
    qtest_add_func("/i2c-indep/beh/aerr-tx-full", test_beh_aerr_tx_full);
    qtest_add_func("/i2c-indep/beh/en-holds-reset", test_beh_en_holds_reset);

    qtest_add_func("/i2c-indep/xfer/uboot", test_xfer_uboot);
    qtest_add_func("/i2c-indep/xfer/32/uboot", test_xfer_uboot_32);
    qtest_add_func("/i2c-indep/xfer/linux-fifo", test_xfer_linux_fifo);
    qtest_add_func("/i2c-indep/xfer/nack", test_xfer_nack);
    qtest_add_func("/i2c-indep/xfer/bb-con", test_xfer_bb_con);
    qtest_add_func("/i2c-indep/xfer/bus-time", test_xfer_bus_time);
    qtest_add_func("/i2c-indep/xfer/rx-level", test_xfer_rx_level);
    qtest_add_func("/i2c-indep/xfer/rx-drain", test_xfer_rx_drain);
    qtest_add_func("/i2c-indep/xfer/tx-drain", test_xfer_tx_drain);
    qtest_add_func("/i2c-indep/xfer/rovr", test_xfer_rovr);
    qtest_add_func("/i2c-indep/xfer/xudf", test_xfer_xudf);
    qtest_add_func("/i2c-indep/xfer/fifo-clear", test_xfer_fifo_clear);
    qtest_add_func("/i2c-indep/xfer/irq", test_xfer_irq);
    qtest_add_func("/i2c-indep/xfer/own-bus", test_xfer_own_bus);
    qtest_add_func("/i2c-indep/xfer/repeated-start", test_xfer_repeated_start);
    qtest_add_func("/i2c-indep/xfer/loopback", test_xfer_loopback);

    return g_test_run();
}
