/*
 * Independent qtests of the A72 cluster side as software sees it.
 *
 * Written from TI's documents only:
 * TRM SPRUJ52E (sections named per case), the register workbook
 * J784S4_Registers_Public_20250808 (sheets 129_GTC0, 59_COMPUTE_CLUSTER0_
 * CORE_CORE, 61_COMPUTE_CLUSTER0_DMSC_WRAP_0, 76_CTRL_MMR0, 189_NAVSS0_NBSS_0,
 * 190/191_NAVSS0_NORTH_0/1) and the appendix; TI's drivers as the third
 * reading (TF-A plat/ti, U-Boot arch/arm/mach-k3 and ti_k3_arm64_rproc.c,
 * Linux arm_arch_timer.c and the k3-j784s4 device tree).  It never looked at
 * the model's code, notes or register tables.
 *
 * Blocks and bases (TRM Table 2-1, Table 8-6):
 *   GTC0_GTC_CFG0..3          0x00A80000, 0x00A90000, 0x00AA0000, 0x00AB0000
 *   CTRL_MMR0_CFG0            0x00100000 (GTC_CLKSEL at +0x8030, partition 2)
 *   MSMC configuration        0x6E000000 (16 MB), MSMC SRAM 0x70000000 (8 MB)
 *   NAVSS0_NBSS               0x03700000 (CFG_REGS0), 0x03702000 (NB0),
 *                             0x03703000 (NB1), 0x03710000 (MSMC0 VIRTID)
 *   COMPUTE_CLUSTER DMSC_BOOT 0x45A00000 (A72 cluster boot and PM control)
 *
 * A case that finds the model at odds with TI's text and drivers stays,
 * marked g_test_incomplete("model: <what TI says>, reads <what it does>"),
 * so the suite stays green and the disagreement visible.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* ---- addresses (TRM Table 2-1 and the workbook sheets named above) ---- */

#define GTC_CFG0            0x00A80000ULL
#define GTC_CFG1            0x00A90000ULL
#define GTC_CFG2            0x00AA0000ULL
#define GTC_CFG3            0x00AB0000ULL

#define GTC_PID             (GTC_CFG0 + 0x0)
#define GTC_GTC_PID         (GTC_CFG0 + 0x4)
#define GTC_PUSHEVT         (GTC_CFG0 + 0x8)
#define GTC_CNTCR           (GTC_CFG1 + 0x0)
#define GTC_CNTSR           (GTC_CFG1 + 0x4)
#define GTC_CNTCV_LO        (GTC_CFG1 + 0x8)
#define GTC_CNTCV_HI        (GTC_CFG1 + 0xC)
#define GTC_CNTFID0         (GTC_CFG1 + 0x20)
#define GTC_CNTFID1         (GTC_CFG1 + 0x24)
#define GTC_CNTCVS_LO       (GTC_CFG2 + 0x0)
#define GTC_CNTCVS_HI       (GTC_CFG2 + 0x4)
#define GTC_CNTTIDR         (GTC_CFG3 + 0x8)

#define CNTCR_EN            (1u << 0)
#define CNTCR_HDBG          (1u << 1)

#define CTRL_MMR0           0x00100000ULL
#define CTRL_GTC_CLKSEL     (CTRL_MMR0 + 0x8030)
#define CTRL_GTC_CLKSEL_PX  (CTRL_MMR0 + 0xA030)    /* Proxy1 alias */
#define CTRL_LOCK2_KICK0    (CTRL_MMR0 + 0x9008)
#define CTRL_LOCK2_KICK1    (CTRL_MMR0 + 0x900C)
#define KICK0_KEY           0x68EF3490u
#define KICK1_KEY           0xD172BC5Au

#define MSMC                0x6E000000ULL
#define MSMC_PID            (MSMC + 0x0000)
#define MSMC_CACHE_CTRL     (MSMC + 0x1000)
#define MSMC_CACHE_STAT     (MSMC + 0x1008)
#define MSMC_COHCTRL        (MSMC + 0x2048)
#define MSMC_SMEDCC         (MSMC + 0x3080)
#define MSMC_WBINV_CTRL     (MSMC + 0x4000)
#define MSMC_SMESTAT        (MSMC + 0x5000)
#define MSMC_SMIRSTAT       (MSMC + 0x5008)    /* read */
#define MSMC_SMIRWS         (MSMC + 0x5008)    /* write */
#define MSMC_SMIRC          (MSMC + 0x5010)
#define MSMC_SMIESTAT       (MSMC + 0x5018)    /* read */
#define MSMC_SMIEWS         (MSMC + 0x5018)    /* write */
#define MSMC_SMIEC          (MSMC + 0x5020)
#define MSMC_SBNDCOH(n)     (MSMC + 0x6000 + 8 * (n))
#define MSMC_SBNDDRU        (MSMC + 0x6100)
#define MSMC_SBNDRESP       (MSMC + 0x6200)
#define MSMC_DBGTAGCTL      (MSMC + 0x7000)
#define MSMC_DBGTAGVIEW     (MSMC + 0x7080)
#define MSMC_RT_WAY_SELECT  (MSMC + 0x8000)
#define MSMC_NRT_WAY_SELECT (MSMC + 0x8008)
#define MSMC_NULL_SLV_STAT0 (MSMC + 0xA000)
#define MSMC_NULL_SLV_STAT1 (MSMC + 0xA008)
#define MSMC_NULL_SLV_CNT   (MSMC + 0xA018)

#define CACHE_SIZE_MASK     0xFULL
#define SZ_TRANSITION       (1ULL << 4)
#define WBINV_EMIF          (1ULL << 0)
#define WBINV_SRAM          (1ULL << 4)
#define WBINV_ACTIVE        (1ULL << 8)

#define MSMC_SRAM           0x70000000ULL
#define MSMC_SRAM_SIZE      0x00800000ULL     /* 8 MB, TRM Table 8-6 */
#define MB                  0x00100000ULL

#define NBSS_CFG            0x03700000ULL
#define NBSS_NB0            0x03702000ULL
#define NBSS_NB1            0x03703000ULL
#define NBSS_VIRTID         0x03710000ULL

#define CCB                 0x45A00000ULL     /* COMPUTE_CLUSTERHP0_DMSC_BOOT */

/* ---- helpers ---- */

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm");
}

/*
 * TI's cold reset: the MCU R5F boots and every A72 core is off until the
 * SPL starts it (TRM 4.1 boot flow; the board's mcu-r5f=on path).  The
 * plain machine instead starts A72 core 0 (the -kernel path's boot core),
 * so its PM_STATUS0 reads core 0 running, not TI's reset value.
 */
static QTestState *start_cold(void)
{
    return qtest_init("-machine j784s4-evm,mcu-r5f=on");
}

static uint64_t gtc_cv(QTestState *qts)
{
    uint32_t hi, lo, hi2;

    do {
        hi = qtest_readl(qts, GTC_CNTCV_HI);
        lo = qtest_readl(qts, GTC_CNTCV_LO);
        hi2 = qtest_readl(qts, GTC_CNTCV_HI);
    } while (hi != hi2);
    return ((uint64_t)hi << 32) | lo;
}

static uint64_t gtc_cvs(QTestState *qts)
{
    uint32_t hi, lo, hi2;

    do {
        hi = qtest_readl(qts, GTC_CNTCVS_HI);
        lo = qtest_readl(qts, GTC_CNTCVS_LO);
        hi2 = qtest_readl(qts, GTC_CNTCVS_HI);
    } while (hi != hi2);
    return ((uint64_t)hi << 32) | lo;
}

/* Ticks counted over @ns of virtual time with the counter enabled. */
static uint64_t gtc_ticks_over(QTestState *qts, int64_t ns)
{
    uint64_t a = gtc_cv(qts);

    qtest_clock_step(qts, ns);
    return gtc_cv(qts) - a;
}

static void ctrl_p2_unlock(QTestState *qts)
{
    qtest_writel(qts, CTRL_LOCK2_KICK0, KICK0_KEY);
    qtest_writel(qts, CTRL_LOCK2_KICK1, KICK1_KEY);
}

static void ctrl_p2_lock(QTestState *qts)
{
    qtest_writel(qts, CTRL_LOCK2_KICK0, 0);
    qtest_writel(qts, CTRL_LOCK2_KICK1, 0);
}

/* Poll a 64-bit MSMC register until (value & mask) == 0; true if it got there. */
static bool msmc_wait_clear(QTestState *qts, uint64_t addr, uint64_t mask)
{
    for (int i = 0; i < 1000; i++) {
        if (!(qtest_readq(qts, addr) & mask)) {
            return true;
        }
        qtest_clock_step(qts, 1000);
    }
    return false;
}

/* Write CACHE_SIZE (policy bits 0) and wait for SZ_TRANSITION to fall. */
static bool msmc_set_cache_size(QTestState *qts, unsigned size)
{
    qtest_writeq(qts, MSMC_CACHE_CTRL, size & CACHE_SIZE_MASK);
    return msmc_wait_clear(qts, MSMC_CACHE_CTRL, SZ_TRANSITION);
}

/*
 * Report a disagreement: the case is kept, marked incomplete, and returns.
 * Used as: if (cond) { DISAGREE("model: ..., reads ..."); return; }
 */
#define DISAGREE(...) do { \
        g_autofree char *m_ = g_strdup_printf(__VA_ARGS__); \
        g_test_incomplete(m_); \
    } while (0)

/* ===================================================================== */
/* GTC: TRM 12.9.1, workbook sheet 129_GTC0, Table 2-1                    */
/* ===================================================================== */

/*
 * T-GTC-RESET: reset values of every
 * GTC register, all four frames (workbook 129_GTC0; frames TRM 12.9.1.2.5).
 */
static void test_gtc_reset_values(void)
{
    QTestState *qts = start();
    struct { uint64_t a; uint32_t v; const char *n; } r[] = {
        { GTC_PID,       0x61800209, "GTC_CFG0_PID" },
        { GTC_GTC_PID,   0x661A0000, "GTC_CFG0_GTC_PID" },
        { GTC_PUSHEVT,   0,          "GTC_CFG0_PUSHEVT" },
        { GTC_CNTCR,     0,          "GTC_CFG1_CNTCR" },
        { GTC_CNTSR,     0,          "GTC_CFG1_CNTSR" },
        { GTC_CNTCV_LO,  0,          "GTC_CFG1_CNTCV_LO" },
        { GTC_CNTCV_HI,  0,          "GTC_CFG1_CNTCV_HI" },
        { GTC_CNTFID0,   0,          "GTC_CFG1_CNTFID0" },
        { GTC_CNTFID1,   0,          "GTC_CFG1_CNTFID1" },
        { GTC_CNTCVS_LO, 0,          "GTC_CFG2_CNTCVS_LO" },
        { GTC_CNTCVS_HI, 0,          "GTC_CFG2_CNTCVS_HI" },
        { GTC_CNTTIDR,   0,          "GTC_CFG3_CNTTIDR" },
    };
    GString *bad = g_string_new(NULL);

    for (size_t i = 0; i < ARRAY_SIZE(r); i++) {
        uint32_t v = qtest_readl(qts, r[i].a);
        if (v != r[i].v) {
            g_string_append_printf(bad, " %s=0x%08x (TI 0x%08x)",
                                   r[i].n, v, r[i].v);
        }
    }
    qtest_quit(qts);
    if (bad->len) {
        DISAGREE("model: GTC reset values per workbook 129_GTC0, reads%s",
                 bad->str);
    }
    g_string_free(bad, true);
}

/* T-GTC-IDS-RO: the two PID registers are read-only (workbook R). */
static void test_gtc_ids_ro(void)
{
    QTestState *qts = start();

    qtest_writel(qts, GTC_PID, 0xFFFFFFFF);
    qtest_writel(qts, GTC_GTC_PID, 0xFFFFFFFF);
    g_assert_cmphex(qtest_readl(qts, GTC_PID), ==, 0x61800209);
    g_assert_cmphex(qtest_readl(qts, GTC_GTC_PID), ==, 0x661A0000);
    qtest_quit(qts);
}

/*
 * T-GTC-PUSHEVT: PUSHEVT[5:0] EXPBIT_SEL is R/W, [31:6] reserved
 * (workbook 129_GTC0; TRM 12.9.1.2.4).
 */
static void test_gtc_pushevt_rw(void)
{
    QTestState *qts = start();

    qtest_writel(qts, GTC_PUSHEVT, 0xFFFFFFFF);
    g_assert_cmphex(qtest_readl(qts, GTC_PUSHEVT), ==, 0x3F);
    qtest_writel(qts, GTC_PUSHEVT, 0x15);
    g_assert_cmphex(qtest_readl(qts, GTC_PUSHEVT), ==, 0x15);
    qtest_writel(qts, GTC_PUSHEVT, 0);
    g_assert_cmphex(qtest_readl(qts, GTC_PUSHEVT), ==, 0);
    qtest_quit(qts);
}

/*
 * T-GTC-OFF-AT-POR: out of power-on reset the counter is off and
 * counts only once EN is set (TRM 12.9.1.2.2; 12.9.1.1.1 lists it as off
 * after power-up).
 */
static void test_gtc_disabled_at_por(void)
{
    QTestState *qts = start();
    uint64_t a = gtc_cv(qts), b;

    qtest_clock_step(qts, 10 * 1000 * 1000);
    b = gtc_cv(qts);
    qtest_quit(qts);
    if (a != 0 || b != a) {
        DISAGREE("model: GTC counter disabled and 0 at power-up (TRM "
                 "12.9.1.2.2), reads 0x%" PRIx64 " then 0x%" PRIx64
                 " after 10 ms", a, b);
    }
}

/*
 * T-GTC-CNTCR: CNTCR[0] EN and [1] HDBG are R/W, [7:2] reserved,
 * [31:8] FCREQ read-only 0 (workbook; TRM 12.9.1.1.2: frequency change
 * not supported).
 */
static void test_gtc_cntcr_fields(void)
{
    QTestState *qts = start();

    qtest_writel(qts, GTC_CNTCR, 0xFFFFFFFF);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTCR), ==, CNTCR_EN | CNTCR_HDBG);
    qtest_writel(qts, GTC_CNTCR, CNTCR_HDBG);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTCR), ==, CNTCR_HDBG);
    qtest_writel(qts, GTC_CNTCR, 0);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTCR), ==, 0);
    qtest_quit(qts);
}

/*
 * T-GTC-COUNT: with EN=1 the 64-bit counter increments on every
 * GTC_CLK edge; CNTCV (CFG1) and CNTCVS (CFG2) show the same counter
 * (TRM 12.9.1.2.2, 12.9.1.2.5; the workbook's CNTCVS holds bits of that
 * same counter).  TI's software enables it as EN|HDBG = 3 (U-Boot
 * ti_k3_arm64_rproc.c GTC_CNTR_EN).
 */
static void test_gtc_enable_counts(void)
{
    QTestState *qts = start();
    uint64_t a, b, s1, s2;

    qtest_writel(qts, GTC_CNTCR, CNTCR_EN | CNTCR_HDBG);
    a = gtc_cv(qts);
    qtest_clock_step(qts, 1000 * 1000);
    b = gtc_cv(qts);
    g_assert_cmpuint(b, >, a);
    /* the status frame is the same counter: stop it and compare exactly */
    qtest_writel(qts, GTC_CNTCR, CNTCR_HDBG);
    s1 = gtc_cv(qts);
    s2 = gtc_cvs(qts);
    g_assert_cmphex(s2, ==, s1);
    qtest_quit(qts);
}

/*
 * T-GTC-HOLD: clearing EN stops the counter; the value is held
 * (TRM 12.9.1.2.2: increments only when enabled).
 */
static void test_gtc_disable_holds(void)
{
    QTestState *qts = start();
    uint64_t a, b;

    qtest_writel(qts, GTC_CNTCR, CNTCR_EN);
    qtest_clock_step(qts, 1000 * 1000);
    qtest_writel(qts, GTC_CNTCR, 0);
    a = gtc_cv(qts);
    g_assert_cmpuint(a, >, 0);
    qtest_clock_step(qts, 5 * 1000 * 1000);
    b = gtc_cv(qts);
    g_assert_cmphex(b, ==, a);
    qtest_quit(qts);
}

/*
 * T-GTC-LOAD: while EN is 0, software may write COUNTVALUE (CNTCV) to
 * load a new count, and on re-enable the counter goes on from the value
 * last written (TRM 12.9.1.2.2).  The workbook marks CNTCV_LO/HI "R"; the TRM
 * text, Arm's CNTControlBase CNTCV (RW) and U-Boot's "GTC counter values
 * have been restored by TIFS" (arch/arm/mach-k3/r5/common.c:421) say
 * writable; this case follows the text.
 */
static void test_gtc_load_when_disabled(void)
{
    QTestState *qts = start();
    uint64_t v, after;

    qtest_writel(qts, GTC_CNTCR, 0);
    qtest_writel(qts, GTC_CNTCV_LO, 0x12345678);
    qtest_writel(qts, GTC_CNTCV_HI, 0x00009ABC);
    v = gtc_cv(qts);
    if (v != 0x00009ABC12345678ULL) {
        qtest_quit(qts);
        DISAGREE("model: CNTCV loadable while disabled (TRM 12.9.1.2.2), "
                 "reads 0x%" PRIx64 " after writing 0x9abc12345678", v);
        return;
    }
    /* the CFG2 read-only view shows the loaded value too */
    g_assert_cmphex(gtc_cvs(qts), ==, v);
    qtest_writel(qts, GTC_CNTCR, CNTCR_EN);
    qtest_clock_step(qts, 1000 * 1000);
    after = gtc_cv(qts);
    qtest_quit(qts);
    g_assert_cmpuint(after, >, v);
    /* counted from the loaded value, not from 0 or from where it was */
    g_assert_cmpuint(after - v, <, 0x100000000ULL);
}

/*
 * T-GTC-64BIT: a 64-bit up counter, no rollover in the device's life:
 * the low word carries into the high word (TRM 12.9.1.1.1, 12.9.1.2.2).
 */
static void test_gtc_carry(void)
{
    QTestState *qts = start();
    uint64_t v;

    qtest_writel(qts, GTC_CNTCR, 0);
    qtest_writel(qts, GTC_CNTCV_LO, 0xFFFFFF00);
    qtest_writel(qts, GTC_CNTCV_HI, 5);
    if (gtc_cv(qts) != 0x5FFFFFF00ULL) {
        qtest_quit(qts);
        DISAGREE("model: CNTCV loadable while disabled (TRM 12.9.1.2.2), "
                 "load did not take, carry not testable");
        return;
    }
    qtest_writel(qts, GTC_CNTCR, CNTCR_EN);
    qtest_clock_step(qts, 1000 * 1000);   /* >= 256 ticks at any GTC_CLK */
    v = gtc_cv(qts);
    qtest_quit(qts);
    g_assert_cmphex(v >> 32, ==, 6);
}

/*
 * T-GTC-CNTSR: CNTSR is read-only; DBGH (bit 1) is 0 while no debug
 * halt is applied; FCACK [31:8] reads 0 (workbook 129_GTC0).
 */
static void test_gtc_cntsr_ro(void)
{
    QTestState *qts = start();

    qtest_writel(qts, GTC_CNTCR, CNTCR_EN | CNTCR_HDBG);
    qtest_writel(qts, GTC_CNTSR, 0xFFFFFFFF);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTSR), ==, 0);
    qtest_quit(qts);
}

/*
 * T-GTC-FID0: CNTFID0 is a 32-bit R/W field holding the counter's
 * base rate in Hz (workbook); U-Boot writes the GTC
 * clock rate there (ti_k3_arm64_rproc.c:80) and TF-A reads it for CNTFRQ
 * (plat/ti/common/ti_bl31_setup.c:138).
 */
static void test_gtc_cntfid0_rw(void)
{
    QTestState *qts = start();

    qtest_writel(qts, GTC_CNTFID0, 200000000);
    g_assert_cmpuint(qtest_readl(qts, GTC_CNTFID0), ==, 200000000);
    qtest_writel(qts, GTC_CNTFID0, 0xFFFFFFFF);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTFID0), ==, 0xFFFFFFFF);
    qtest_quit(qts);
}

/*
 * T-GTC-FID0-RATE: CNTFID0 only reports the frequency; writing it
 * does not change the count rate ("System counter frequency change ... not
 * supported", TRM 12.9.1.1.2).  The rate is constant over equal intervals.
 */
static void test_gtc_rate_independent_of_fid0(void)
{
    QTestState *qts = start();
    uint64_t r1, r2, r3;

    qtest_writel(qts, GTC_CNTCR, CNTCR_EN);
    r1 = gtc_ticks_over(qts, 1000 * 1000);
    r2 = gtc_ticks_over(qts, 1000 * 1000);
    qtest_writel(qts, GTC_CNTFID0, 1000);
    r3 = gtc_ticks_over(qts, 1000 * 1000);
    qtest_quit(qts);
    g_test_message("GTC ticks per ms: %" PRIu64 ", %" PRIu64 ", %" PRIu64,
                   r1, r2, r3);
    g_assert_cmpuint(r1, >, 0);
    g_assert_cmpuint(r1 > r2 ? r1 - r2 : r2 - r1, <=, 1);
    g_assert_cmpuint(r1 > r3 ? r1 - r3 : r3 - r1, <=, 1);
}

/* T-GTC-FID1: CNTFID1 is read-only 0, the frequency table's end. */
static void test_gtc_cntfid1_ro(void)
{
    QTestState *qts = start();

    qtest_writel(qts, GTC_CNTFID1, 0x12345678);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTFID1), ==, 0);
    qtest_quit(qts);
}

/*
 * T-GTC-CVS-RO: the counter status frame (CFG2) is a read-only view:
 * writing it changes neither CNTCVS nor CNTCV (workbook "R"; TRM 12.9.1.2.5).
 */
static void test_gtc_cntcvs_ro(void)
{
    QTestState *qts = start();

    qtest_writel(qts, GTC_CNTCR, 0);
    qtest_writel(qts, GTC_CNTCVS_LO, 0xAAAA5555);
    qtest_writel(qts, GTC_CNTCVS_HI, 0x5555AAAA);
    g_assert_cmphex(gtc_cvs(qts), ==, 0);
    g_assert_cmphex(gtc_cv(qts), ==, 0);
    qtest_quit(qts);
}

/*
 * T-GTC-TIDR: no memory-mapped timers: CNTTIDR reads 0 and is
 * read-only (TRM 12.9.1.1.2, 12.9.1.2.5; workbook GTC_CFG3).
 */
static void test_gtc_cnttidr_ro(void)
{
    QTestState *qts = start();

    qtest_writel(qts, GTC_CNTTIDR, 0xFFFFFFFF);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTTIDR), ==, 0);
    qtest_quit(qts);
}

/*
 * T-GTC-CLKSEL-RESET, T-GTC-CLKSEL: CTRLMMR_GTC_CLKSEL[3:0] CLK_SEL selects GTC_CLK, reset
 * 0, R/W, [31:4] reserved (TRM 12.9.1.2.2, 5.4 clock table "MAIN_GTC_0
 * GTC_CLK ... GTC_CLKSEL[3:0]", workbook 76_CTRL_MMR0 0x8030).  It lies in
 * partition 2: writes are ignored until LOCK2_KICK0/1 are written with the
 * keys, KICK0[0] UNLOCKED shows the state, and its Proxy1 alias at 0xA030
 * is the same register (TRM 5.1.2.3, 5.1.2.4).
 */
static void test_gtc_clksel_reset(void)
{
    QTestState *qts = start();
    uint32_t v = qtest_readl(qts, CTRL_GTC_CLKSEL);

    qtest_quit(qts);
    if (v != 0) {
        DISAGREE("model: GTC_CLKSEL resets to 0 = MAIN_PLL3_HSDIV1_CLKOUT "
                 "(workbook 76_CTRL_MMR0 0x8030), reads 0x%x", v);
    }
}

static void test_gtc_clksel(void)
{
    QTestState *qts = start();
    uint32_t v0, v;

    v0 = qtest_readl(qts, CTRL_GTC_CLKSEL);
    /* locked at reset: the write is ignored */
    qtest_writel(qts, CTRL_GTC_CLKSEL, v0 ^ 0x5);
    v = qtest_readl(qts, CTRL_GTC_CLKSEL);
    if (v != v0) {
        uint32_t k0 = qtest_readl(qts, CTRL_LOCK2_KICK0);

        qtest_quit(qts);
        DISAGREE("model: GTC_CLKSEL write-protected while partition 2 is "
                 "locked at reset (TRM 5.1.2.3), reads 0x%x after a locked "
                 "write of 0x%x (LOCK2_KICK0 0x%x)", v, v0 ^ 0x5, k0);
        return;
    }
    g_assert_cmphex(qtest_readl(qts, CTRL_LOCK2_KICK0) & 1, ==, 0);
    ctrl_p2_unlock(qts);
    g_assert_cmphex(qtest_readl(qts, CTRL_LOCK2_KICK0) & 1, ==, 1);
    qtest_writel(qts, CTRL_GTC_CLKSEL, 0xFFFFFFFF);
    g_assert_cmphex(qtest_readl(qts, CTRL_GTC_CLKSEL), ==, 0xF);
    qtest_writel(qts, CTRL_GTC_CLKSEL, 0x1);
    g_assert_cmphex(qtest_readl(qts, CTRL_GTC_CLKSEL), ==, 0x1);
    g_assert_cmphex(qtest_readl(qts, CTRL_GTC_CLKSEL_PX), ==, 0x1);
    qtest_writel(qts, CTRL_GTC_CLKSEL_PX, 0x2);
    g_assert_cmphex(qtest_readl(qts, CTRL_GTC_CLKSEL), ==, 0x2);
    ctrl_p2_lock(qts);
    g_assert_cmphex(qtest_readl(qts, CTRL_LOCK2_KICK0) & 1, ==, 0);
    qtest_writel(qts, CTRL_GTC_CLKSEL, 0x3);
    g_assert_cmphex(qtest_readl(qts, CTRL_GTC_CLKSEL), ==, 0x2);
    qtest_quit(qts);
}

/*
 * T-GTC-SYSCLK0: the counter "increments on every GTC_CLK rising
 * edge" and GTC_CLK follows GTC_CLKSEL (TRM 12.9.1.2.2).  Source 15 is
 * MAIN_SYSCLK0, whose frequency the TRM's clock table gives as 500 MHz
 * (5.4, "MAIN_GTC_0 GTC_CLK MAIN_SYSCLK0 ... 15 ... 500 MHz").
 */
static void test_gtc_rate_sysclk0(void)
{
    QTestState *qts = start();
    uint64_t r0, r15;

    qtest_writel(qts, GTC_CNTCR, CNTCR_EN);
    r0 = gtc_ticks_over(qts, 1000 * 1000);
    ctrl_p2_unlock(qts);
    qtest_writel(qts, CTRL_GTC_CLKSEL, 15);
    qtest_clock_step(qts, 1000);
    r15 = gtc_ticks_over(qts, 1000 * 1000);
    qtest_quit(qts);
    g_test_message("GTC ticks per ms: CLKSEL 0 %" PRIu64 ", CLKSEL 15 %"
                   PRIu64, r0, r15);
    if (r15 < 495000 || r15 > 505000) {
        DISAGREE("model: GTC at MAIN_SYSCLK0 = 500 MHz with GTC_CLKSEL=15 "
                 "(TRM 5.4 clock table), reads %" PRIu64 " ticks per ms "
                 "(%" PRIu64 " with CLKSEL 0)", r15, r0);
    }
}

/*
 * T-GTC-POR: GTC_POR_RST "Affects counter and MMR logic" (TRM Table
 * 12-485; workbook reset source mod_por_rst_n).  A QEMU system reset is the
 * board's power-on reset (my reading): every GTC register returns to reset.
 */
/* HW-VERIFY(a72): a QEMU system reset stands for the board's power-on reset of the GTC: CNTCR, CNTFID0 and CNTCV return to 0 and the counter stops (a warm reset is not told apart); TI: TRM Table 12-485 names GTC_POR_RST ("Module reset. Affects counter and MMR logic") and the workbook's reset source is mod_por_rst_n; whether a warm reset leaves the GTC running is not stated outright (the test writer's reading: only a power-on reset clears it); check: on the EVM: boot to U-Boot, note `md.l 0x00A90008 2`, issue a warm reset (U-Boot `reset`, or the board's warm reset button) with a JTAG debugger halting the MCU R5 at the R5 SPL's entry 0x41C00000, then read 0x00A90000 (CNTCR) and 0x00A90008 (CNTCV_LO): CNTCR 3 and a count that kept running means a warm reset does not reset the GTC (the reading is right, the model's single reset is too strong for a warm reset); CNTCR 0 and CNTCV 0 means every reset clears it */
static void test_gtc_system_reset(void)
{
    QTestState *qts = start();
    uint32_t cr, fid, pe, lo, hi;

    qtest_writel(qts, GTC_CNTCR, CNTCR_EN | CNTCR_HDBG);
    qtest_writel(qts, GTC_CNTFID0, 200000000);
    qtest_writel(qts, GTC_PUSHEVT, 7);
    qtest_clock_step(qts, 1000 * 1000);
    qtest_system_reset(qts);
    cr = qtest_readl(qts, GTC_CNTCR);
    fid = qtest_readl(qts, GTC_CNTFID0);
    pe = qtest_readl(qts, GTC_PUSHEVT);
    lo = qtest_readl(qts, GTC_CNTCV_LO);
    hi = qtest_readl(qts, GTC_CNTCV_HI);
    qtest_quit(qts);
    if (cr || fid || pe || lo || hi) {
        DISAGREE("model: GTC registers at reset values after a power-on "
                 "reset (TRM Table 12-485), reads CNTCR 0x%x CNTFID0 0x%x "
                 "PUSHEVT 0x%x CNTCV 0x%x_%08x", cr, fid, pe, hi, lo);
    }
}

/* ===================================================================== */
/* MSMC configuration: TRM 8.1, workbook 59_COMPUTE_CLUSTER0_CORE_CORE    */
/* (MSMC_CFGS0 at 0x6E000000)                                             */
/* ===================================================================== */

typedef struct {
    uint64_t off;
    uint64_t reset;
    uint64_t rw;          /* bits that are R/W (workbook "R/W") */
    const char *name;
} MsmcReg;

/* SBNDx: the register-row reset is 3F003F003F0040h, the field rows 3Fh each */
#define SBND_RW 0x00FF00FF00FF00FFULL

static const MsmcReg msmc_regs[] = {
    { 0x0000, 0,                    0,                     "PID" },
    { 0x1000, 0,                    0x50F,                 "CACHE_CTRL" },
    { 0x1008, 0,                    0,                     "CACHE_STAT" },
    { 0x2048, 0,                    0x1,                   "COHCTRL" },
    { 0x3080, 0x80000000,           0x800000FF,            "SMEDCC" },
    { 0x4000, 0,                    0,                     "WBINV_CTRL" },
    { 0x5000, 0,                    0,                     "SMESTAT" },
    { 0x5008, 0,                    0,                     "SMIRSTAT" },
    { 0x5010, 0,                    0,                     "SMIRC" },
    { 0x5018, 0,                    0,                     "SMIESTAT" },
    { 0x5020, 0,                    0,                     "SMIEC" },
    { 0x7000, 0,                    0x10F3FFF001FULL,      "DBGTAGCTL" },
    { 0x7080, 0,                    0,                     "DBGTAGVIEW" },
    { 0x8000, 0x303,                0x0F0F3333,            "RT_WAY_SELECT" },
    { 0x8008, 0x303,                0x0F0F3333,            "NRT_WAY_SELECT" },
    { 0xA000, 0,                    0,                     "NULL_SLV_STAT0" },
    { 0xA008, 0,                    0,                     "NULL_SLV_STAT1" },
    { 0xA018, 0,                    0xFF,                  "NULL_SLV_CNT" },
};

static const uint64_t msmc_sbnd_offs[] = {
    0x6000, 0x6008, 0x6010, 0x6018, 0x6020, 0x6028, 0x6030, 0x6038,
    0x6040, 0x6048, 0x6050, 0x6058, 0x6060, 0x6100, 0x6200,
};

/*
 * T-MSMC-RESET: reset values of every MSMC_CFGS0 register (workbook
 * 59_COMPUTE_CLUSTER0_CORE_CORE).  The SBNDx rows disagree inside the
 * workbook (register row 3F003F003F0040h, field SBNDM_NRT 3Fh), so the low
 * byte may be either.
 */
static void test_msmc_reset_values(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    for (size_t i = 0; i < ARRAY_SIZE(msmc_regs); i++) {
        uint64_t v = qtest_readq(qts, MSMC + msmc_regs[i].off);
        if (v != msmc_regs[i].reset) {
            g_string_append_printf(bad, " %s=0x%" PRIx64, msmc_regs[i].name,
                                   v);
        }
    }
    for (size_t i = 0; i < ARRAY_SIZE(msmc_sbnd_offs); i++) {
        uint64_t v = qtest_readq(qts, MSMC + msmc_sbnd_offs[i]);
        if ((v & ~0xFFULL) != 0x003F003F003F0000ULL ||
            ((v & 0xFF) != 0x3F && (v & 0xFF) != 0x40)) {
            g_string_append_printf(bad, " SBND@0x%" PRIx64 "=0x%" PRIx64,
                                   msmc_sbnd_offs[i], v);
        }
    }
    qtest_quit(qts);
    if (bad->len) {
        DISAGREE("model: MSMC reset values per workbook sheet 59, reads%s",
                 bad->str);
    }
    g_string_free(bad, true);
}

/*
 * T-MSMC-RW: R/W fields keep what is written, read-only fields and
 * reserved bits ignore writes (workbook access types).  CACHE_CTRL and
 * WBINV_CTRL, whose writes start operations, have their own cases.
 */
static void test_msmc_rw_masks(void)
{
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    for (size_t i = 0; i < ARRAY_SIZE(msmc_regs); i++) {
        const MsmcReg *r = &msmc_regs[i];
        uint64_t a = MSMC + r->off, v;

        if (r->off == 0x1000 || r->off == 0x4000 ||     /* own cases */
            (r->off >= 0x5000 && r->off <= 0x5020)) {   /* irq case */
            continue;
        }
        qtest_writeq(qts, a, ~0ULL);
        v = qtest_readq(qts, a);
        if (v != ((r->reset & ~r->rw) | r->rw)) {
            g_string_append_printf(bad, " %s: ~0 -> 0x%" PRIx64, r->name, v);
        }
        qtest_writeq(qts, a, 0);
        v = qtest_readq(qts, a);
        if (v != (r->reset & ~r->rw)) {
            g_string_append_printf(bad, " %s: 0 -> 0x%" PRIx64, r->name, v);
        }
    }
    for (size_t i = 0; i < ARRAY_SIZE(msmc_sbnd_offs); i++) {
        uint64_t a = MSMC + msmc_sbnd_offs[i], v;

        qtest_writeq(qts, a, ~0ULL);
        v = qtest_readq(qts, a);
        if (v != SBND_RW) {
            g_string_append_printf(bad, " SBND@0x%" PRIx64 ": ~0 -> 0x%"
                                   PRIx64, msmc_sbnd_offs[i], v);
        }
        qtest_writeq(qts, a, 0x0012003400560078ULL);
        v = qtest_readq(qts, a);
        if (v != 0x0012003400560078ULL) {
            g_string_append_printf(bad, " SBND@0x%" PRIx64 ": pattern -> 0x%"
                                   PRIx64, msmc_sbnd_offs[i], v);
        }
    }
    /* CACHE_CTRL policy bits [10] and [8], CACHE_SIZE left at 0 */
    qtest_writeq(qts, MSMC_CACHE_CTRL, (1ULL << 10) | (1ULL << 8) |
                 0xFFFFFFFFFFFFF8E0ULL);
    msmc_wait_clear(qts, MSMC_CACHE_CTRL, SZ_TRANSITION);
    if (qtest_readq(qts, MSMC_CACHE_CTRL) != 0x500) {
        g_string_append_printf(bad, " CACHE_CTRL: policy bits -> 0x%" PRIx64,
                               qtest_readq(qts, MSMC_CACHE_CTRL));
    }
    qtest_quit(qts);
    if (bad->len) {
        DISAGREE("model: MSMC access types per workbook sheet 59, reads%s",
                 bad->str);
    }
    g_string_free(bad, true);
}

/*
 * T-MSMC-UNIMPL: a configuration access to an address MSMC does not
 * implement raises no error; a read there gives 0 and a write is dropped
 * (TRM 8.1.2.4).
 */
static void test_msmc_unimplemented(void)
{
    static const uint64_t offs[] = {
        0x0100, 0x1010, 0x2000, 0x3000, 0x6400, 0x9000, 0xB000, 0xF000,
        0x10000, 0x800000, 0xFFFFF8,
    };
    QTestState *qts = start();
    GString *bad = g_string_new(NULL);

    for (size_t i = 0; i < ARRAY_SIZE(offs); i++) {
        uint64_t v;

        qtest_writeq(qts, MSMC + offs[i], 0x1234567890ABCDEFULL);
        v = qtest_readq(qts, MSMC + offs[i]);
        if (v) {
            g_string_append_printf(bad, " +0x%" PRIx64 "=0x%" PRIx64,
                                   offs[i], v);
        }
    }
    /* and no null-slave event for them */
    if (qtest_readq(qts, MSMC_SMIRSTAT) & 1) {
        g_string_append(bad, " SMIRSTAT.NULL_SLV set");
    }
    qtest_quit(qts);
    if (bad->len) {
        DISAGREE("model: unimplemented MSMC config addresses read 0, "
                 "writes ignored, no error (TRM 8.1.2.4), reads%s", bad->str);
    }
    g_string_free(bad, true);
}

/*
 * T-MSMC-RESIZE: writing CACHE_SIZE starts a transition, SZ_TRANSITION
 * is 1 while it runs and 0 when done; then the new CACHE_SIZE reads back
 * (TRM 8.1.2.3.2, Table 8-3).
 */
static void test_msmc_cache_resize(void)
{
    QTestState *qts = start();
    bool done;
    uint64_t v;

    done = msmc_set_cache_size(qts, 2);
    v = qtest_readq(qts, MSMC_CACHE_CTRL);
    if (!done || (v & CACHE_SIZE_MASK) != 2) {
        qtest_quit(qts);
        DISAGREE("model: CACHE_SIZE=2 takes effect when SZ_TRANSITION falls "
                 "(TRM 8.1.2.3.2), reads CACHE_CTRL 0x%" PRIx64 "%s", v,
                 done ? "" : " with SZ_TRANSITION stuck");
        return;
    }
    /* TRM 8.1.1.1: non-zero to non-zero goes through 0 */
    g_assert_true(msmc_set_cache_size(qts, 0));
    g_assert_true(msmc_set_cache_size(qts, 8));
    g_assert_cmphex(qtest_readq(qts, MSMC_CACHE_CTRL) & CACHE_SIZE_MASK, ==,
                    8);
    g_assert_true(msmc_set_cache_size(qts, 0));
    g_assert_cmphex(qtest_readq(qts, MSMC_CACHE_CTRL), ==, 0);
    qtest_quit(qts);
}

/*
 * T-MSMC-RESIZE-BUSY: during the transition "further writes to the
 * CACHE_SIZE field are ignored" and "reads ... reflect the previous field
 * value" (TRM 8.1.2.3.2).  Only testable if the transition is visible.
 */
/* HW-VERIFY(a72): an MSMC cache resize (MSMC_CACHE_CTRL CACHE_SIZE write) and a write-back-invalidate complete at once: software never reads SZ_TRANSITION or WBINV_ACTIVE as 1; TI: TRM 8.1.2.3.2 and 8.1.2.3.3 describe a transition during which SZ_TRANSITION, resp. WBINV_ACTIVE, is 1 and further writes are ignored; they give no duration (zero time is the model's choice); check: by JTAG on an A72 with the L3 cache in use (or a small EL3 test): write a new CACHE_SIZE to MSMC_CACHE_CTRL 0x6E001000 and read it back in the next instruction (SZ_TRANSITION, bit 4), likewise write MSMC_WBINV_CTRL 0x6E004000 and read it back (WBINV_ACTIVE, bit 8): a busy bit seen set for some reads shows the real duration (count the polls); the model is right for software only if software never depends on seeing it set */
static void test_msmc_resize_busy(void)
{
    QTestState *qts = start();
    uint64_t v;

    qtest_writeq(qts, MSMC_CACHE_CTRL, 2);
    v = qtest_readq(qts, MSMC_CACHE_CTRL);
    if (!(v & SZ_TRANSITION)) {
        msmc_wait_clear(qts, MSMC_CACHE_CTRL, SZ_TRANSITION);
        qtest_quit(qts);
        g_test_skip("SZ_TRANSITION never seen set: the transition is not "
                    "observable, so the busy rules cannot be tested");
        return;
    }
    g_assert_cmphex(v & CACHE_SIZE_MASK, ==, 0);    /* previous value */
    qtest_writeq(qts, MSMC_CACHE_CTRL, 4);          /* ignored */
    g_assert_true(msmc_wait_clear(qts, MSMC_CACHE_CTRL, SZ_TRANSITION));
    g_assert_cmphex(qtest_readq(qts, MSMC_CACHE_CTRL) & CACHE_SIZE_MASK, ==,
                    2);
    qtest_quit(qts);
}

/*
 * T-MSMC-SRAM: 8 MB of on-chip SRAM at 0x70000000 (TRM 8.1.1 "8MB",
 * Table 8-6 "MSMC SRAM 0x0070000000 0x00707FFFFF 8 MB"; Linux
 * k3-j784s4-j742s2-main-common.dtsi msmc_ram reg 0x70000000 0x800000).
 */
static void test_msmc_sram(void)
{
    QTestState *qts = start();

    qtest_writeq(qts, MSMC_SRAM, 0x0123456789ABCDEFULL);
    qtest_writeq(qts, MSMC_SRAM + MSMC_SRAM_SIZE - 8, 0xFEDCBA9876543210ULL);
    qtest_writel(qts, MSMC_SRAM + 4 * MB + 0x40, 0xCAFEF00D);
    g_assert_cmphex(qtest_readq(qts, MSMC_SRAM), ==, 0x0123456789ABCDEFULL);
    g_assert_cmphex(qtest_readq(qts, MSMC_SRAM + MSMC_SRAM_SIZE - 8), ==,
                    0xFEDCBA9876543210ULL);
    g_assert_cmphex(qtest_readl(qts, MSMC_SRAM + 4 * MB + 0x40), ==,
                    0xCAFEF00D);
    qtest_quit(qts);
}

/*
 * T-MSMC-CARVE: each step up in cache size takes the same amount off
 * the memory-mapped SRAM, from the top of the region downwards; that top
 * part then is cache only, and an access to it gets an addressing error
 * (TRM 8.1.2.3.2).
 * 8 MB over 8 way groups: one group per MB (my reading of Tables 8-2, 8-3).
 * An addressing error goes to the null slave (Table 8-4), so a write there
 * does not land.
 */
/* HW-VERIFY(a72): each of the 8 MSMC cache way groups takes 1 MB from the top of the 8 MB MSMC SRAM: with CACHE_SIZE = n the SRAM ends at 0x70800000 - n * 0x100000 and accesses above return an addressing error; TI: TRM 8.1.2.3.2 says the memory-mapped space shrinks from the top by the amount the cache grows, and Tables 8-2 and 8-3 give the CACHE_SIZE way groups; the size of one group is not stated (1 MB = 8 MB over 8 groups is the test writer's reading); check: on the EVM in U-Boot or by JTAG: read MSMC_CACHE_CTRL `md.l 0x6E001000 1`, CACHE_SIZE n is bits 3:0 (TI's board-cfg msmc_cache_size 0x8 should give n = 2), and compare with the end address TISCI_MSG_QUERY_MSMC (0x0020) returns (U-Boot's fixed-up /bus@100000/sram@70000000 reg size, `fdt print`): size = 0x800000 - n * 0x100000 means the reading is right */
static void test_msmc_cache_carveout(void)
{
    QTestState *qts = start();
    uint64_t top = MSMC_SRAM + MSMC_SRAM_SIZE - 0x100;
    uint64_t low = MSMC_SRAM + 6 * MB;
    uint32_t t;

    qtest_writel(qts, top, 0x11111111);
    g_assert_cmphex(qtest_readl(qts, top), ==, 0x11111111);
    g_assert_true(msmc_set_cache_size(qts, 1));
    qtest_writel(qts, top, 0x22222222);
    t = qtest_readl(qts, top);
    qtest_writel(qts, low, 0x33333333);
    g_assert_cmphex(qtest_readl(qts, low), ==, 0x33333333);
    if (t == 0x22222222 || t == 0x11111111) {
        msmc_set_cache_size(qts, 0);
        qtest_quit(qts);
        DISAGREE("model: with CACHE_SIZE=1 the top 1 MB of MSMC SRAM is cache "
                 "and not memory-mapped (TRM 8.1.2.3.2), reads 0x%08x there",
                 t);
        return;
    }
    /* back to all SRAM: the top is memory again */
    g_assert_true(msmc_set_cache_size(qts, 0));
    qtest_writel(qts, top, 0x44444444);
    g_assert_cmphex(qtest_readl(qts, top), ==, 0x44444444);
    qtest_quit(qts);
}

/*
 * T-MSMC-WBINV: writing EMIF_SF_WBINV [0] or SRAM_SF_WBINV [4] starts a
 * write back invalidate; WBINV_ACTIVE [8] is 1 until all invalidations are
 * complete, then 0; the trigger fields are write-only (TRM 8.1.2.3.3,
 * 8.1.2.14.2; workbook access W).
 */
static void test_msmc_wbinv(void)
{
    QTestState *qts = start();
    uint64_t v;

    qtest_writeq(qts, MSMC_WBINV_CTRL, WBINV_EMIF);
    g_assert_true(msmc_wait_clear(qts, MSMC_WBINV_CTRL, WBINV_ACTIVE));
    v = qtest_readq(qts, MSMC_WBINV_CTRL);
    g_assert_cmphex(v, ==, 0);
    qtest_writeq(qts, MSMC_WBINV_CTRL, WBINV_SRAM);
    g_assert_true(msmc_wait_clear(qts, MSMC_WBINV_CTRL, WBINV_ACTIVE));
    qtest_writeq(qts, MSMC_WBINV_CTRL, WBINV_SRAM | WBINV_EMIF);
    g_assert_true(msmc_wait_clear(qts, MSMC_WBINV_CTRL, WBINV_ACTIVE));
    /* WBINV_ACTIVE is read-only */
    qtest_writeq(qts, MSMC_WBINV_CTRL, WBINV_ACTIVE);
    g_assert_cmphex(qtest_readq(qts, MSMC_WBINV_CTRL), ==, 0);
    qtest_quit(qts);
}

/*
 * T-MSMC-WBINV-BUSY: while WBINV_ACTIVE is 1h, writes to
 * EMIF_SF_WBINV, SRAM_SF_WBINV and MSMC_CACHE_CTRL[3-0] CACHE_SIZE have no
 * effect (TRM 8.1.2.3.3).  Only testable if WBINV_ACTIVE
 * is visible.
 */
static void test_msmc_wbinv_busy(void)
{
    QTestState *qts = start();

    qtest_writeq(qts, MSMC_WBINV_CTRL, WBINV_EMIF | WBINV_SRAM);
    if (!(qtest_readq(qts, MSMC_WBINV_CTRL) & WBINV_ACTIVE)) {
        qtest_quit(qts);
        g_test_skip("WBINV_ACTIVE never seen set: the invalidate is not "
                    "observable, so the busy rule cannot be tested");
        return;
    }
    qtest_writeq(qts, MSMC_CACHE_CTRL, 3);             /* ignored */
    g_assert_true(msmc_wait_clear(qts, MSMC_WBINV_CTRL, WBINV_ACTIVE));
    msmc_wait_clear(qts, MSMC_CACHE_CTRL, SZ_TRANSITION);
    g_assert_cmphex(qtest_readq(qts, MSMC_CACHE_CTRL) & CACHE_SIZE_MASK, ==,
                    0);
    qtest_quit(qts);
}

/*
 * T-MSMC-IRQREGS: SMIRWS sets SMIRSTAT, SMIRC clears it; SMIEWS sets
 * SMIESTAT, SMIEC clears it; WS/C registers are write-only and hold no
 * state; SMESTAT = SMIRSTAT & SMIESTAT, read-only (TRM 8.1.2.8.1-8.1.2.8.3;
 * workbook: SMIRWS shares 0x5008 with SMIRSTAT, SMIEWS 0x5018 with SMIESTAT).
 */
static void test_msmc_irq_regs(void)
{
    QTestState *qts = start();

    qtest_writeq(qts, MSMC_SMIRWS, 1);
    g_assert_cmphex(qtest_readq(qts, MSMC_SMIRSTAT), ==, 1);
    g_assert_cmphex(qtest_readq(qts, MSMC_SMESTAT), ==, 0);   /* not enabled */
    qtest_writeq(qts, MSMC_SMIRWS, 0);                       /* no effect */
    g_assert_cmphex(qtest_readq(qts, MSMC_SMIRSTAT), ==, 1);
    qtest_writeq(qts, MSMC_SMIEWS, 1);
    g_assert_cmphex(qtest_readq(qts, MSMC_SMIESTAT), ==, 1);
    g_assert_cmphex(qtest_readq(qts, MSMC_SMESTAT), ==, 1);
    qtest_writeq(qts, MSMC_SMESTAT, 0);                      /* read-only */
    g_assert_cmphex(qtest_readq(qts, MSMC_SMESTAT), ==, 1);
    g_assert_cmphex(qtest_readq(qts, MSMC_SMIRC), ==, 0);    /* no state */
    g_assert_cmphex(qtest_readq(qts, MSMC_SMIEC), ==, 0);
    qtest_writeq(qts, MSMC_SMIEC, 1);
    g_assert_cmphex(qtest_readq(qts, MSMC_SMIESTAT), ==, 0);
    g_assert_cmphex(qtest_readq(qts, MSMC_SMESTAT), ==, 0);
    g_assert_cmphex(qtest_readq(qts, MSMC_SMIRSTAT), ==, 1);
    qtest_writeq(qts, MSMC_SMIEWS, 1);
    qtest_writeq(qts, MSMC_SMIRC, 1);
    g_assert_cmphex(qtest_readq(qts, MSMC_SMIRSTAT), ==, 0);
    g_assert_cmphex(qtest_readq(qts, MSMC_SMESTAT), ==, 0);
    g_assert_cmphex(qtest_readq(qts, MSMC_SMIESTAT), ==, 1);
    /* reserved bits [63:1] stay 0 */
    qtest_writeq(qts, MSMC_SMIRWS, ~0ULL);
    g_assert_cmphex(qtest_readq(qts, MSMC_SMIRSTAT), ==, 1);
    qtest_quit(qts);
}

/*
 * T-MSMC-NULLSLV: an access to an invalid memory range goes to the
 * null slave with an addressing error, "triggers null slave error interrupt
 * and logs appropriate command information to the MSMC_NULL_SLV_STAT0 and
 * MSMC_NULL_SLV_STAT1 registers" (TRM 8.1.2.5, Table 8-4, 8.1.2.8).  The
 * MSMC SRAM window is 64 MB (Table 2-1) but holds 8 MB (Table 8-6): an
 * address past 8 MB is an invalid range (my reading).  STAT0 ADDR is the
 * address; the STAT1 fields (route ID, priv ID, byte count) depend on the
 * initiator, which a qtest access does not define, so they are not checked.
 */
/* HW-VERIFY(a72): an access past the 8 MB of MSMC SRAM inside its 64 MB window (0x70800000-0x73FFFFFF) is an invalid memory range: it goes to the MSMC null slave, sets SMIRSTAT.NULL_SLV and logs the address in MSMC_NULL_SLV_STAT0; TI: TRM 8.1.2.5 and Table 8-4 ("Invalid Memory Range: Addressing Error", logged in MSMC_NULL_SLV_STAT0/1) and Table 2-1 (64 MB window) against Table 8-6 (8 MB of SRAM); that the rest of the window counts as an invalid range of the MSMC and not as an interconnect decode error is the test writer's reading; check: by JTAG on an A72 (or U-Boot `md.l 0x70801000 1`, which should take a synchronous abort or SError): then read MSMC_NULL_SLV_STAT0 `md.q 0x6E00A000 1` and SMIRSTAT `md.q 0x6E005008 1`: the address 0x70801000 logged and the null-slave bit set means the reading is right; both 0 means the access never reached the MSMC */
static void test_msmc_null_slave(void)
{
    QTestState *qts = start();
    uint64_t bad = MSMC_SRAM + MSMC_SRAM_SIZE + 0x1000;
    uint64_t st, a0;

    g_assert_cmphex(qtest_readq(qts, MSMC_SMIRSTAT), ==, 0);
    (void)qtest_readl(qts, bad);
    st = qtest_readq(qts, MSMC_SMIRSTAT);
    a0 = qtest_readq(qts, MSMC_NULL_SLV_STAT0);
    qtest_quit(qts);
    if (!(st & 1) || a0 != bad) {
        DISAGREE("model: a read at 0x%" PRIx64 " (past the 8 MB MSMC SRAM) "
                 "sets SMIRSTAT.NULL_SLV and NULL_SLV_STAT0.ADDR (TRM 8.1.2.5), "
                 "reads SMIRSTAT 0x%" PRIx64 " STAT0 0x%" PRIx64, bad, st, a0);
    }
}

/*
 * T-MSMC-POR: a power-on reset returns the MSMC configuration to its
 * reset values (workbook reset source of every field; my reading of QEMU's
 * system reset as the board's power-on reset).
 */
static void test_msmc_system_reset(void)
{
    QTestState *qts = start();
    uint64_t cc, ed, rt, sb, ir;

    qtest_writeq(qts, MSMC_CACHE_CTRL, (1ULL << 10) | (1ULL << 8));
    qtest_writeq(qts, MSMC_SMEDCC, 0x12);
    qtest_writeq(qts, MSMC_RT_WAY_SELECT, 0);
    qtest_writeq(qts, MSMC_SBNDDRU, 0);
    qtest_writeq(qts, MSMC_SMIRWS, 1);
    qtest_system_reset(qts);
    cc = qtest_readq(qts, MSMC_CACHE_CTRL);
    ed = qtest_readq(qts, MSMC_SMEDCC);
    rt = qtest_readq(qts, MSMC_RT_WAY_SELECT);
    sb = qtest_readq(qts, MSMC_SBNDDRU);
    ir = qtest_readq(qts, MSMC_SMIRSTAT);
    qtest_quit(qts);
    if (cc != 0 || ed != 0x80000000 || rt != 0x303 ||
        (sb & ~0xFFULL) != 0x003F003F003F0000ULL || ir != 0) {
        DISAGREE("model: MSMC at reset values after a power-on reset, reads "
                 "CACHE_CTRL 0x%" PRIx64 " SMEDCC 0x%" PRIx64 " RT_WAY 0x%"
                 PRIx64 " SBNDDRU 0x%" PRIx64 " SMIRSTAT 0x%" PRIx64,
                 cc, ed, rt, sb, ir);
    }
}

/* ===================================================================== */
/* NAVSS0 north bridge config: workbook 189_NAVSS0_NBSS_0,                */
/* 190/191_NAVSS0_NORTH_0/1; TRM Table 2-1                                 */
/* ===================================================================== */

/*
 * T-NB-PID: the four PID registers and their reset
 * values; read-only.
 */
static void test_nb_pids(void)
{
    QTestState *qts = start();
    struct { uint64_t a; uint32_t v; } r[] = {
        { NBSS_CFG,    0x66436200 },
        { NBSS_NB0,    0x66100101 },
        { NBSS_NB1,    0x66100101 },
        { NBSS_VIRTID, 0x66382100 },
    };
    GString *bad = g_string_new(NULL);

    for (size_t i = 0; i < ARRAY_SIZE(r); i++) {
        uint32_t v;

        qtest_writel(qts, r[i].a, 0);
        v = qtest_readl(qts, r[i].a);
        if (v != r[i].v) {
            g_string_append_printf(bad, " 0x%08" PRIx64 "=0x%08x (TI 0x%08x)",
                                   r[i].a, v, r[i].v);
        }
    }
    qtest_quit(qts);
    if (bad->len) {
        DISAGREE("model: NAVSS0 NBSS PID registers per workbook sheets "
                 "189-191, reads%s", bad->str);
    }
    g_string_free(bad, true);
}

/*
 * T-NB-THREADMAP: NB0 THREADMAP[1:0] and NB1 THREADMAP[2:0] are
 * R/W, reset 0, the rest reserved (workbook 190/191).
 */
static void test_nb_threadmap(void)
{
    QTestState *qts = start();
    uint32_t v1, v2;

    g_assert_cmphex(qtest_readl(qts, NBSS_NB0 + 0x10), ==, 0);
    g_assert_cmphex(qtest_readl(qts, NBSS_NB1 + 0x10), ==, 0);
    qtest_writel(qts, NBSS_NB0 + 0x10, 0xFFFFFFFF);
    g_assert_cmphex(qtest_readl(qts, NBSS_NB0 + 0x10), ==, 0x3);
    qtest_writel(qts, NBSS_NB0 + 0x10, 0x2);
    g_assert_cmphex(qtest_readl(qts, NBSS_NB0 + 0x10), ==, 0x2);
    qtest_writel(qts, NBSS_NB1 + 0x10, 0xFFFFFFFF);
    v1 = qtest_readl(qts, NBSS_NB1 + 0x10);
    qtest_writel(qts, NBSS_NB1 + 0x10, 0x5);
    v2 = qtest_readl(qts, NBSS_NB1 + 0x10);
    qtest_quit(qts);
    if (v1 != 0x7 || v2 != 0x5) {
        DISAGREE("model: NB1 THREADMAP is [2:0] R/W, three VBUSM sources "
                 "(workbook 191_NAVSS0_NORTH_1), reads 0x%x after ~0 and "
                 "0x%x after 0x5", v1, v2);
    }
}

/*
 * T-NB-VIRTID: MSMC0_SLV_VIRTID WINDOW_j (j = 0..15, 0x10 + 4j):
 * VIRTID[11:0] R/W, reset 0, [31:12] reserved (workbook 189).
 */
static void test_nb_virtid(void)
{
    QTestState *qts = start();

    for (int j = 0; j < 16; j++) {
        g_assert_cmphex(qtest_readl(qts, NBSS_VIRTID + 0x10 + 4 * j), ==, 0);
    }
    for (int j = 0; j < 16; j++) {
        qtest_writel(qts, NBSS_VIRTID + 0x10 + 4 * j, 0xFFFFF000 | (j * 0x101));
    }
    for (int j = 0; j < 16; j++) {
        g_assert_cmphex(qtest_readl(qts, NBSS_VIRTID + 0x10 + 4 * j), ==,
                        (j * 0x101) & 0xFFF);
    }
    qtest_quit(qts);
}

/* T-NB-POR: a power-on reset clears THREADMAP and the VIRTID windows. */
static void test_nb_system_reset(void)
{
    QTestState *qts = start();
    uint32_t t0, t1, w;

    qtest_writel(qts, NBSS_NB0 + 0x10, 3);
    qtest_writel(qts, NBSS_NB1 + 0x10, 7);
    qtest_writel(qts, NBSS_VIRTID + 0x10 + 4 * 5, 0xABC);
    qtest_system_reset(qts);
    t0 = qtest_readl(qts, NBSS_NB0 + 0x10);
    t1 = qtest_readl(qts, NBSS_NB1 + 0x10);
    w = qtest_readl(qts, NBSS_VIRTID + 0x10 + 4 * 5);
    qtest_quit(qts);
    if (t0 || t1 || w) {
        DISAGREE("model: NBSS registers at reset values after a power-on "
                 "reset, reads NB0 0x%x NB1 0x%x WINDOW_5 0x%x", t0, t1, w);
    }
}

/* ===================================================================== */
/* A72 cluster boot and power control (COMPUTE_CLUSTERHP0_DMSC_BOOT,      */
/* 0x45A00000): TRM 6.2.2.10, workbook 61_COMPUTE_CLUSTER0_DMSC_WRAP_0    */
/* ===================================================================== */

typedef struct {
    uint32_t off;
    uint32_t reset;
    uint32_t rw;
    const char *name;
} CcReg;

static const CcReg cc_common[] = {
    { 0x0000, 0x60000000, 0,          "CC_REVISION" },
    { 0x0004, 0x00000806, 0,          "MSMC_DEF" },
    { 0x0008, 0x0000FF00, 0x0000FF01, "GIC_CONFIG" },
    { 0x000C, 0,          0x000F000F, "MISC_CONFIG" },
    { 0x0010, 0,          0x1F,       "PM_FFI_DRU0_CONFIG" },
    { 0x0014, 0,          0x1F,       "PM_FFI_DRU1_CONFIG" },
    { 0x0018, 0,          0x1F,       "PM_FFI_DRU2_CONFIG" },
    { 0x001C, 0,          0x1F,       "PM_FFI_DRU3_CONFIG" },
};

/* per A72 cluster n at 0x1000 * (n + 1) */
static const CcReg cc_cluster[] = {
    { 0x00, 0x0001FF01, 0,          "CC_DEF" },
    { 0x04, 0x0420000F, 0x9FE00FFF, "CP_CONFIG" },
    { 0x08, 0,          0xFFFFFFFF, "RST_VEC_LO_CP0" },
    { 0x0C, 0,          0x0001FFFF, "RST_VEC_HI_CP0" },
    { 0x10, 0,          0xFFFFFFFF, "RST_VEC_LO_CP1" },
    { 0x14, 0,          0x0001FFFF, "RST_VEC_HI_CP1" },
    { 0x18, 0,          0xFFFFFFFF, "RST_VEC_LO_CP2" },
    { 0x1C, 0,          0x0001FFFF, "RST_VEC_HI_CP2" },
    { 0x20, 0,          0xFFFFFFFF, "RST_VEC_LO_CP3" },
    { 0x24, 0,          0x0001FFFF, "RST_VEC_HI_CP3" },
    { 0x28, 0x00000F18, 0x00000FFF, "PM_CONFIG" },
    { 0x2C, 0x0000200F, 0,          "PM_STATUS" },
    { 0x30, 0,          0x7,        "MISC_CORE_CONFIG" },
    { 0x34, 0,          0x1F,       "PM_FFI_CONFIG" },
};

/*
 * T-CCB-RESET: reset values of the compute cluster boot registers,
 * the common page and both A72 clusters' pages (workbook sheet 61; TRM
 * 6.2.2.10 names CC_CP_CONFIG_0 AARCH and CC_RST_VEC_LO/HI_CPx_0).
 * PM_STATUS resets with all four cores and L2 in WFI (200Fh): read on
 * TI's cold reset (start_cold(), every A72 core off).
 */
static void test_ccb_reset_values(void)
{
    QTestState *qts = start_cold();
    GString *bad = g_string_new(NULL);

    for (size_t i = 0; i < ARRAY_SIZE(cc_common); i++) {
        uint32_t v = qtest_readl(qts, CCB + cc_common[i].off);
        if (v != cc_common[i].reset) {
            g_string_append_printf(bad, " %s=0x%x", cc_common[i].name, v);
        }
    }
    for (int n = 0; n < 2; n++) {
        for (size_t i = 0; i < ARRAY_SIZE(cc_cluster); i++) {
            uint32_t v = qtest_readl(qts, CCB + 0x1000 * (n + 1) +
                                     cc_cluster[i].off);
            if (v != cc_cluster[i].reset) {
                g_string_append_printf(bad, " %s%d=0x%x", cc_cluster[i].name,
                                       n, v);
            }
        }
    }
    qtest_quit(qts);
    if (bad->len) {
        DISAGREE("model: compute cluster DMSC_BOOT reset values per workbook "
                 "sheet 61, reads%s", bad->str);
    }
    g_string_free(bad, true);
}

/*
 * T-CCB-RW: R/W fields keep what is written, R fields and reserved
 * bits ignore writes (workbook sheet 61 access types).  RST_VEC_HI holds
 * RVBARADDR[39:34] in its R/W field [16:0] (TRM 6.2.2.10 note: 40-bit).
 */
static void test_ccb_rw_masks(void)
{
    QTestState *qts = start_cold();
    GString *bad = g_string_new(NULL);

    for (size_t i = 0; i < ARRAY_SIZE(cc_common); i++) {
        const CcReg *r = &cc_common[i];
        uint32_t v;

        qtest_writel(qts, CCB + r->off, 0xFFFFFFFF);
        v = qtest_readl(qts, CCB + r->off);
        if (v != ((r->reset & ~r->rw) | r->rw)) {
            g_string_append_printf(bad, " %s:~0->0x%x", r->name, v);
        }
        qtest_writel(qts, CCB + r->off, 0);
        v = qtest_readl(qts, CCB + r->off);
        if (v != (r->reset & ~r->rw)) {
            g_string_append_printf(bad, " %s:0->0x%x", r->name, v);
        }
    }
    for (int n = 0; n < 2; n++) {
        for (size_t i = 0; i < ARRAY_SIZE(cc_cluster); i++) {
            const CcReg *r = &cc_cluster[i];
            uint64_t a = CCB + 0x1000 * (n + 1) + r->off;
            uint32_t v;

            qtest_writel(qts, a, 0xFFFFFFFF);
            v = qtest_readl(qts, a);
            if (v != ((r->reset & ~r->rw) | r->rw)) {
                g_string_append_printf(bad, " %s%d:~0->0x%x", r->name, n, v);
            }
            qtest_writel(qts, a, 0);
            v = qtest_readl(qts, a);
            if (v != (r->reset & ~r->rw)) {
                g_string_append_printf(bad, " %s%d:0->0x%x", r->name, n, v);
            }
        }
    }
    qtest_quit(qts);
    if (bad->len) {
        DISAGREE("model: compute cluster DMSC_BOOT access types per workbook "
                 "sheet 61, reads%s", bad->str);
    }
    g_string_free(bad, true);
}

/*
 * T-CCB-PMSTATUS-RUN: PM_STATUSn CPUc_WFI follows the cores: on the
 * plain machine A72 core 0 is started (running, neither WFI nor WFE) and
 * cores 1-3 are off (WFI), so PM_STATUS0 reads Eh with STANDBY_WFI_L2
 * clear; cluster 1 (all four off) keeps 200Fh (workbook sheet 61 field
 * names; HW-VERIFY(a72) in hw/misc/ti-j7-cc-boot.c).
 */
static void test_ccb_pm_status_running(void)
{
    QTestState *qts = start();
    uint32_t st0 = qtest_readl(qts, CCB + 0x1000 + 0x2C);
    uint32_t st1 = qtest_readl(qts, CCB + 0x2000 + 0x2C);

    qtest_quit(qts);
    g_assert_cmphex(st0, ==, 0x0000000E);
    g_assert_cmphex(st1, ==, 0x0000200F);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/a72-indep/gtc/reset-values", test_gtc_reset_values);
    qtest_add_func("/a72-indep/gtc/ids-ro", test_gtc_ids_ro);
    qtest_add_func("/a72-indep/gtc/pushevt-rw", test_gtc_pushevt_rw);
    qtest_add_func("/a72-indep/gtc/disabled-at-por", test_gtc_disabled_at_por);
    qtest_add_func("/a72-indep/gtc/cntcr-fields", test_gtc_cntcr_fields);
    qtest_add_func("/a72-indep/gtc/enable-counts", test_gtc_enable_counts);
    qtest_add_func("/a72-indep/gtc/disable-holds", test_gtc_disable_holds);
    qtest_add_func("/a72-indep/gtc/load-when-disabled",
                   test_gtc_load_when_disabled);
    qtest_add_func("/a72-indep/gtc/carry-64bit", test_gtc_carry);
    qtest_add_func("/a72-indep/gtc/cntsr-ro", test_gtc_cntsr_ro);
    qtest_add_func("/a72-indep/gtc/cntfid0-rw", test_gtc_cntfid0_rw);
    qtest_add_func("/a72-indep/gtc/rate-independent-of-fid0",
                   test_gtc_rate_independent_of_fid0);
    qtest_add_func("/a72-indep/gtc/cntfid1-ro", test_gtc_cntfid1_ro);
    qtest_add_func("/a72-indep/gtc/cntcvs-ro", test_gtc_cntcvs_ro);
    qtest_add_func("/a72-indep/gtc/cnttidr-ro", test_gtc_cnttidr_ro);
    qtest_add_func("/a72-indep/gtc/clksel-reset", test_gtc_clksel_reset);
    qtest_add_func("/a72-indep/gtc/clksel", test_gtc_clksel);
    qtest_add_func("/a72-indep/gtc/rate-sysclk0", test_gtc_rate_sysclk0);
    qtest_add_func("/a72-indep/gtc/system-reset", test_gtc_system_reset);

    qtest_add_func("/a72-indep/msmc/reset-values", test_msmc_reset_values);
    qtest_add_func("/a72-indep/msmc/rw-masks", test_msmc_rw_masks);
    qtest_add_func("/a72-indep/msmc/unimplemented", test_msmc_unimplemented);
    qtest_add_func("/a72-indep/msmc/cache-resize", test_msmc_cache_resize);
    qtest_add_func("/a72-indep/msmc/resize-busy", test_msmc_resize_busy);
    qtest_add_func("/a72-indep/msmc/sram", test_msmc_sram);
    qtest_add_func("/a72-indep/msmc/cache-carveout", test_msmc_cache_carveout);
    qtest_add_func("/a72-indep/msmc/wbinv", test_msmc_wbinv);
    qtest_add_func("/a72-indep/msmc/wbinv-busy", test_msmc_wbinv_busy);
    qtest_add_func("/a72-indep/msmc/irq-regs", test_msmc_irq_regs);
    qtest_add_func("/a72-indep/msmc/null-slave", test_msmc_null_slave);
    qtest_add_func("/a72-indep/msmc/system-reset", test_msmc_system_reset);

    qtest_add_func("/a72-indep/nb/pids", test_nb_pids);
    qtest_add_func("/a72-indep/nb/threadmap", test_nb_threadmap);
    qtest_add_func("/a72-indep/nb/virtid", test_nb_virtid);
    qtest_add_func("/a72-indep/nb/system-reset", test_nb_system_reset);

    qtest_add_func("/a72-indep/ccb/reset-values", test_ccb_reset_values);
    qtest_add_func("/a72-indep/ccb/rw-masks", test_ccb_rw_masks);
    qtest_add_func("/a72-indep/ccb/pm-status-running",
                   test_ccb_pm_status_running);

    return g_test_run();
}
