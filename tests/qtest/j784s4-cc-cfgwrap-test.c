/*
 * QTest for COMPUTE_CLUSTER0_CFG_WRAP_0 (TI register workbook
 * J784S4_Registers_Public_20250808, sheet 57: 13 PBISTs, 15 ECC
 * aggregators, the CC block):
 * - every register instance of the sheet reads its reset
 *   (j784s4-cc-cfgwrap-regs.h, generated from the sheet; the PBISTs read
 *   with PACT 1, PACT itself before);
 * - the AW4-7 MSMC1 ECC aggregators (ECC0 +1400h, ECC1 +1800h of each
 *   C71SS window) reach ESM0 through the CLEC: TRM Table 9-2
 *   AW4-7_MSMC_ECCAGGR0/1 uncorrected / corrected on ESM_EVENTS_OUT_LEVEL
 *   9/10, 19/20, 21/22, 23/24 = ESM0 level inputs 57/58, 67/68, 134/135,
 *   136/137 (appendix sheet 2).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "j784s4-cc-cfgwrap-regs.h"

#define ESM0            0x00700000ULL
#define EA_SEC_STATUS0  0x040
#define EA_SEC_EN_SET0  0x080
#define EA_DED_STATUS0  0x140
#define EA_DED_EN_SET0  0x180

static bool esm_raw(QTestState *q, int ev)
{
    return qtest_readl(q, ESM0 + 0x400 + (ev / 32) * 0x20) &
           (1u << (ev % 32));
}

static bool is_pact(int i)
{
    return g_str_has_suffix(cc_cfgwrap_regs[i].name, "_PACT");
}

static void test_resets(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    int n = 0;

    /* PACT first: while it is 0 no other PBIST access goes through */
    for (int i = 0; i < ARRAY_SIZE(cc_cfgwrap_regs); i++) {
        if (is_pact(i)) {
            g_assert_cmphex(qtest_readl(q, cc_cfgwrap_regs[i].addr), ==,
                            cc_cfgwrap_regs[i].reset);
            qtest_writel(q, cc_cfgwrap_regs[i].addr, 1);
            n++;
        }
    }
    g_assert_cmpint(n, ==, 13);
    for (int i = 0; i < ARRAY_SIZE(cc_cfgwrap_regs); i++) {
        uint64_t a = cc_cfgwrap_regs[i].addr;
        uint64_t v;

        if (is_pact(i)) {
            continue;
        }
        v = cc_cfgwrap_regs[i].bytes == 8 ? qtest_readq(q, a) :
                                            qtest_readl(q, a);
        if (v != cc_cfgwrap_regs[i].reset) {
            g_test_message("%s @0x%" PRIx64 ": 0x%" PRIx64 ", sheet 0x%"
                           PRIx64, cc_cfgwrap_regs[i].name, a, v,
                           cc_cfgwrap_regs[i].reset);
        }
        g_assert_cmphex(v, ==, cc_cfgwrap_regs[i].reset);
    }
    qtest_quit(q);
}

static void test_msmc1_ecc_esm(void)
{
    static const struct {
        uint64_t ecc0;          /* ECC1 is ecc0 + 400h */
        int uncorr, corr;       /* ESM0 level inputs */
    } aw[] = {
        { 0x4d20051400ULL, 57, 58 },
        { 0x4d20061400ULL, 67, 68 },
        { 0x4d20071400ULL, 134, 135 },
        { 0x4d20081400ULL, 136, 137 },
    };
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(aw); i++) {
        uint64_t e0 = aw[i].ecc0, e1 = aw[i].ecc0 + 0x400;

        g_test_message("AW%d MSMC1 ECC0/1 -> ESM0 %d / %d", i + 4,
                       aw[i].uncorr, aw[i].corr);
        /* ECC0: a pending DED reaches the uncorrected line once enabled */
        g_assert_false(esm_raw(q, aw[i].uncorr));
        qtest_writel(q, e0 + EA_DED_STATUS0, 1);
        g_assert_false(esm_raw(q, aw[i].uncorr));
        qtest_writel(q, e0 + EA_DED_EN_SET0, 1);
        g_assert_true(esm_raw(q, aw[i].uncorr));
        g_assert_false(esm_raw(q, aw[i].corr));
        /* ECC1: a pending SEC on the shared corrected line */
        qtest_writel(q, e1 + EA_SEC_STATUS0, 1);
        g_assert_false(esm_raw(q, aw[i].corr));
        qtest_writel(q, e1 + EA_SEC_EN_SET0, 1);
        g_assert_true(esm_raw(q, aw[i].corr));
        g_assert_cmphex(qtest_readl(q, e1 + EA_SEC_STATUS0), ==, 1);
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/cc-cfgwrap/resets", test_resets);
    qtest_add_func("/j784s4/cc-cfgwrap/msmc1-ecc-esm", test_msmc1_ecc_esm);
    return g_test_run();
}
