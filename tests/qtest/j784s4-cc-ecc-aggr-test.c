/*
 * QTest: the compute cluster ECC aggregators of TRM SPRUJ52E 6.1.2 Table
 * 6-2 that TI's register workbook has no sheet for, and the CLEC -> ESM0
 * route of their level outputs (TRM 6.1
 * rows E4 and E5):
 * - MSMC_DDR_0-3_ECC_AGGR (TRM Table 2-1 MSMC_ECC2-5, 0x4D20000800 +
 *   400h n) and MSMC2_ECC_AGGR0/1 (0x4D20002000/2400): REV, NUM_RAMS of
 *   appendix sheet 9 (3, 3, 3, 3, 14, 7), a pending DED / SEC raises
 *   Table 6-2's msmc_eccaggr2 (out 4/5), msmc_ddr1-3 (47-52) and
 *   msmc2_eccaggr0/1 (57-60) uncorrected / corrected line, which the
 *   appendix's sheet 2 takes to ESM0 52/53, 81-86, 100/101, 102/87, and no
 *   other ESM0 input;
 * - the AW4-7 MSMC1 aggregators ECC0/ECC1 share one line pair per AW
 *   (out 9/10, 19/20, 21/22, 23/24): the line stays high while either
 *   aggregator has an enabled pending error;
 * - MSMC_ECC_AGGR0/1 (0x4D20000000/0400), the MSMC's own aggregators that
 *   TRM 8.1.2.7 names as where the MSMC reports its parity and EDC faults:
 *   Table 9-2's MSMC_ECCAGGR0/1 uncorrected / corrected (out 0/1, 2/3),
 *   which the appendix's sheet 2 takes to ESM0 48/49, 50/51, and no other
 *   ESM0 input.
 * An ESM0 level input latches in RAW until a W1C of ESM_STS while low
 * (TRM 12.10.2.3.1.2.1).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define ESM0            0x00700000ULL
#define ESM_RAW(g)      (ESM0 + 0x400 + 0x20 * (g))
#define ESM_STS(g)      (ESM0 + 0x404 + 0x20 * (g))
#define ESM0_GROUPS     22

#define EA_REV          0x000
#define EA_STAT         0x00c
#define EA_SEC_STATUS0  0x040
#define EA_SEC_EN_SET0  0x080
#define EA_SEC_EN_CLR0  0x0c0
#define EA_DED_STATUS0  0x140
#define EA_DED_EN_SET0  0x180
#define EA_DED_EN_CLR0  0x1c0

static const struct {
    const char *name;
    uint64_t addr;
    uint32_t num_rams;
    int uncorr, corr;           /* ESM0 level inputs */
} cc_aggr[] = {
    { "MSMC_ECCAGGR2 (MSMC_DDR_0)", 0x4d20000800ULL, 3, 52, 53 },
    { "MSMC_DDR1", 0x4d20000c00ULL, 3, 81, 82 },
    { "MSMC_DDR2", 0x4d20001000ULL, 3, 83, 84 },
    { "MSMC_DDR3", 0x4d20001400ULL, 3, 85, 86 },
    { "MSMC2_ECCAGGR0", 0x4d20002000ULL, 14, 100, 101 },
    { "MSMC2_ECCAGGR1", 0x4d20002400ULL, 7, 102, 87 },
};

static bool esm_raw(QTestState *q, int ev)
{
    return (qtest_readl(q, ESM_RAW(ev / 32)) >> (ev % 32)) & 1;
}

static void esm_clear(QTestState *q, int ev)
{
    qtest_writel(q, ESM_STS(ev / 32), 1u << (ev % 32));
}

static void esm_snapshot(QTestState *q, uint32_t raw[ESM0_GROUPS])
{
    for (int g = 0; g < ESM0_GROUPS; g++) {
        raw[g] = qtest_readl(q, ESM_RAW(g));
    }
}

/* ESM0 RAW now differs from base by input ev only (ev < 0: by none) */
static void esm_only(QTestState *q, const uint32_t base[ESM0_GROUPS], int ev)
{
    for (int g = 0; g < ESM0_GROUPS; g++) {
        uint32_t want = base[g];

        if (ev >= 0 && g == ev / 32) {
            want |= 1u << (ev % 32);
        }

        g_assert_cmphex(qtest_readl(q, ESM_RAW(g)), ==, want);
    }
}

static void test_regs(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(cc_aggr); i++) {
        uint32_t all = (1u << cc_aggr[i].num_rams) - 1;

        g_test_message("%s @0x%" PRIx64, cc_aggr[i].name, cc_aggr[i].addr);
        g_assert_cmphex(qtest_readl(q, cc_aggr[i].addr + EA_REV), ==,
                        0x66a03a01);
        g_assert_cmpuint(qtest_readl(q, cc_aggr[i].addr + EA_STAT), ==,
                         cc_aggr[i].num_rams);
        /* one status / enable bit per RAM, nothing pending at reset */
        g_assert_cmphex(qtest_readl(q, cc_aggr[i].addr + EA_SEC_STATUS0),
                        ==, 0);
        g_assert_cmphex(qtest_readl(q, cc_aggr[i].addr + EA_DED_STATUS0),
                        ==, 0);
        qtest_writel(q, cc_aggr[i].addr + EA_SEC_EN_SET0, 0xffffffff);
        g_assert_cmphex(qtest_readl(q, cc_aggr[i].addr + EA_SEC_EN_SET0),
                        ==, all);
        qtest_writel(q, cc_aggr[i].addr + EA_SEC_EN_CLR0, 0xffffffff);
        g_assert_cmphex(qtest_readl(q, cc_aggr[i].addr + EA_SEC_EN_SET0),
                        ==, 0);
    }
    qtest_quit(q);
}

static void test_esm(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(cc_aggr); i++) {
        uint64_t a = cc_aggr[i].addr;
        uint32_t last = 1u << (cc_aggr[i].num_rams - 1);
        uint32_t base[ESM0_GROUPS];

        g_test_message("%s -> ESM0 %d / %d", cc_aggr[i].name,
                       cc_aggr[i].uncorr, cc_aggr[i].corr);
        esm_snapshot(q, base);
        g_assert_false(esm_raw(q, cc_aggr[i].uncorr));
        g_assert_false(esm_raw(q, cc_aggr[i].corr));

        /* DED of the last RAM: the uncorrected line once enabled */
        qtest_writel(q, a + EA_DED_STATUS0, last);
        esm_only(q, base, -1);
        qtest_writel(q, a + EA_DED_EN_SET0, last);
        esm_only(q, base, cc_aggr[i].uncorr);
        qtest_writel(q, a + EA_DED_EN_CLR0, last);
        esm_clear(q, cc_aggr[i].uncorr);
        esm_only(q, base, -1);

        /* SEC of RAM 0: the corrected line */
        qtest_writel(q, a + EA_SEC_STATUS0, 1);
        qtest_writel(q, a + EA_SEC_EN_SET0, 1);
        esm_only(q, base, cc_aggr[i].corr);
        esm_clear(q, cc_aggr[i].corr);
        g_assert_true(esm_raw(q, cc_aggr[i].corr));     /* still high */
        qtest_writel(q, a + EA_SEC_EN_CLR0, 1);
        esm_clear(q, cc_aggr[i].corr);
        esm_only(q, base, -1);
    }
    qtest_quit(q);
}

static void test_aw_or(void)
{
    static const struct {
        uint64_t ecc0;          /* ECC1 is ecc0 + 400h */
        int uncorr;
    } aw[] = {
        { 0x4d20051400ULL, 57 }, { 0x4d20061400ULL, 67 },
        { 0x4d20071400ULL, 134 }, { 0x4d20081400ULL, 136 },
    };
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(aw); i++) {
        uint64_t e0 = aw[i].ecc0, e1 = aw[i].ecc0 + 0x400;

        g_test_message("AW%d MSMC1 ECC0 | ECC1 -> ESM0 %d", i + 4,
                       aw[i].uncorr);
        g_assert_cmpuint(qtest_readl(q, e0 + EA_STAT), ==, 68);
        g_assert_cmpuint(qtest_readl(q, e1 + EA_STAT), ==, 11);
        qtest_writel(q, e0 + EA_DED_STATUS0, 1);
        qtest_writel(q, e0 + EA_DED_EN_SET0, 1);
        qtest_writel(q, e1 + EA_DED_STATUS0, 1u << 10);   /* RAM 10, last */
        qtest_writel(q, e1 + EA_DED_EN_SET0, 1u << 10);
        g_assert_true(esm_raw(q, aw[i].uncorr));
        /* ECC0 off: ECC1 still holds the line */
        qtest_writel(q, e0 + EA_DED_EN_CLR0, 1);
        esm_clear(q, aw[i].uncorr);
        g_assert_true(esm_raw(q, aw[i].uncorr));
        /* ECC1 off too: the line falls, RAW clears */
        qtest_writel(q, e1 + EA_DED_EN_CLR0, 1u << 10);
        esm_clear(q, aw[i].uncorr);
        g_assert_false(esm_raw(q, aw[i].uncorr));
        /* and ECC1 alone raises it */
        qtest_writel(q, e1 + EA_DED_EN_SET0, 1u << 10);
        g_assert_true(esm_raw(q, aw[i].uncorr));
        qtest_writel(q, e1 + EA_DED_EN_CLR0, 1u << 10);
        esm_clear(q, aw[i].uncorr);
        g_assert_false(esm_raw(q, aw[i].uncorr));
    }
    qtest_quit(q);
}

/*
 * TRM 8.1.2.7: the MSMC reports parity and EDC faults through the compute
 * cluster's MSMC ECC aggregators. The fault is set by software here (the
 * model has no memory faults); what is shown is the route of each MSMC
 * aggregator's levels to its own ESM0 inputs only.
 */
static void test_msmc_esm(void)
{
    static const struct {
        const char *name;
        uint64_t addr;
        int uncorr, corr;
    } msmc[] = {
        { "MSMC_ECC_AGGR0", 0x4d20000000ULL, 48, 49 },
        { "MSMC_ECC_AGGR1", 0x4d20000400ULL, 50, 51 },
    };
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(msmc); i++) {
        uint64_t a = msmc[i].addr;
        uint32_t base[ESM0_GROUPS];

        g_test_message("%s -> ESM0 %d / %d", msmc[i].name,
                       msmc[i].uncorr, msmc[i].corr);
        esm_snapshot(q, base);
        g_assert_false(esm_raw(q, msmc[i].uncorr));
        g_assert_false(esm_raw(q, msmc[i].corr));

        /* DED of RAM 0: nothing until enabled, then the uncorrected line */
        qtest_writel(q, a + EA_DED_STATUS0, 1);
        esm_only(q, base, -1);
        qtest_writel(q, a + EA_DED_EN_SET0, 1);
        esm_only(q, base, msmc[i].uncorr);
        qtest_writel(q, a + EA_DED_EN_CLR0, 1);
        esm_clear(q, msmc[i].uncorr);
        esm_only(q, base, -1);

        /* SEC of RAM 0: the corrected line, a level while enabled */
        qtest_writel(q, a + EA_SEC_STATUS0, 1);
        qtest_writel(q, a + EA_SEC_EN_SET0, 1);
        esm_only(q, base, msmc[i].corr);
        esm_clear(q, msmc[i].corr);
        g_assert_true(esm_raw(q, msmc[i].corr));
        qtest_writel(q, a + EA_SEC_EN_CLR0, 1);
        esm_clear(q, msmc[i].corr);
        esm_only(q, base, -1);
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/cc-ecc-aggr/regs", test_regs);
    qtest_add_func("/j784s4/cc-ecc-aggr/esm", test_esm);
    qtest_add_func("/j784s4/cc-ecc-aggr/aw-or", test_aw_or);
    qtest_add_func("/j784s4/cc-ecc-aggr/msmc-esm", test_msmc_esm);
    return g_test_run();
}
