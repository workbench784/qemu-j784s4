/*
 * QTest for the J784S4 compute cluster debug wrapper's C71x core debug
 * words and CPT2 aggregators (TI workbook sheet 061)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Table j784s4-ccdebug-regs.c.inc is generated from TI's workbook: each
 * register of a C71x CPAC0 below +0x3000 (debug controller, AET, trace)
 * and of a CPT2 aggregator, with TI's reset and R/W mask.
 * Checks, on the four CPAC0 (AN_4-7) and six aggregators (cluster AGR0,
 * AGR1, AN_4-7 AGR0): every register reads TI's reset; the identification
 * and capability words keep only their R/W bits; the ownership words
 * (DBG_OWN, AET_OWN, TRC_OWN, AGGREGATOR_OWN; hw/arm/ti-j784s4-ccdebug.c)
 * claim, refuse a second claim, release, keep reserved R/W bits, ignore a
 * write that leaves CLAIM's byte out, and free at a system reset.
 * Not testable from qtest: a debug access's claim (OWN 1).
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS "-machine j784s4-evm,offscope-alarm=off"

typedef struct CcDbgReg {
    const char *name;
    uint32_t off;
    uint32_t reset;
    uint32_t rw;
} CcDbgReg;

#include "j784s4-ccdebug-regs.c.inc"

static const uint64_t cpac0_bases[] = {
    0x4c31400000ULL, 0x4c31800000ULL, 0x4c31c00000ULL, 0x4c32000000ULL,
};
static const uint64_t agr_bases[] = {
    0x4c30140000ULL, 0x4c30180000ULL, 0x4c33040000ULL, 0x4c33140000ULL,
    0x4c33240000ULL, 0x4c33340000ULL,
};

/* read-only identification and capability words */
static const char *const id_words[] = {
    "DBG_CAP", "DBG_PID", "DBG_INDRCT_CAP0", "DBG_INDRCT_CAP1", "AET_PID",
    "TRC_ID", "AGGREGATOR_ID", "STP_FEATURES",
};

static bool is_id_word(const char *name)
{
    for (int i = 0; i < ARRAY_SIZE(id_words); i++) {
        if (!strcmp(name, id_words[i])) {
            return true;
        }
    }
    return false;
}

static void check_resets(QTestState *qts, uint64_t base,
                         const CcDbgReg *regs, int n)
{
    for (int i = 0; i < n; i++) {
        uint32_t v = qtest_readl(qts, base + regs[i].off);

        if (v != regs[i].reset) {
            g_test_message("%s at 0x%" PRIx64 ": 0x%08x, TI 0x%08x",
                           regs[i].name, base + regs[i].off, v,
                           regs[i].reset);
        }
        g_assert_cmphex(v, ==, regs[i].reset);
    }
}

static void check_id_words(QTestState *qts, uint64_t base,
                           const CcDbgReg *regs, int n)
{
    for (int i = 0; i < n; i++) {
        uint64_t a = base + regs[i].off;
        uint32_t keep = regs[i].reset & ~regs[i].rw;

        if (!is_id_word(regs[i].name)) {
            continue;
        }
        qtest_writel(qts, a, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, a), ==, keep | regs[i].rw);
        qtest_writel(qts, a, 0);
        g_assert_cmphex(qtest_readl(qts, a), ==, keep);
    }
}

/* OWN 2:1 (0 free, 1 debugger, 2 application), CLAIM 0 */
static void check_own(QTestState *qts, uint64_t a, uint32_t rsvd, bool dbg)
{
    g_assert_cmphex(qtest_readl(qts, a), ==, 0);
    qtest_writel(qts, a, 1);                /* claim: the application's */
    g_assert_cmphex(qtest_readl(qts, a), ==, 0x5);
    qtest_writel(qts, a, 1);                /* claim again: no change */
    g_assert_cmphex(qtest_readl(qts, a), ==, 0x5);
    qtest_writeb(qts, a + 1, 0xff);         /* CLAIM's byte left out */
    g_assert_cmphex(qtest_readl(qts, a), ==, 0x5 | (rsvd & 0xff00));
    qtest_writel(qts, a, 0);                /* release */
    g_assert_cmphex(qtest_readl(qts, a), ==, 0);
    /* reserved R/W bits stored; OWN not writable (DBG_OWN: R/W, ignored) */
    qtest_writel(qts, a, 0xfffffff6);
    g_assert_cmphex(qtest_readl(qts, a), ==, rsvd & 0xfffffff6);
    qtest_writel(qts, a, dbg ? 0x7 : 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, a), ==,
                    (dbg ? 0 : rsvd) | 0x5);
    qtest_writel(qts, a, 0);
    g_assert_cmphex(qtest_readl(qts, a), ==, 0);
    qtest_writel(qts, a, 1);                /* left claimed for the reset */
}

static void test_ccdebug(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    static const uint32_t cpac0_own[3] = { 0x18, 0x1004, 0x2004 };

    for (int b = 0; b < ARRAY_SIZE(cpac0_bases); b++) {
        check_resets(qts, cpac0_bases[b], cc_cpac0_regs,
                     ARRAY_SIZE(cc_cpac0_regs));
        check_id_words(qts, cpac0_bases[b], cc_cpac0_regs,
                       ARRAY_SIZE(cc_cpac0_regs));
        for (int k = 0; k < 3; k++) {
            check_own(qts, cpac0_bases[b] + cpac0_own[k], 0xfffffff8, k == 0);
        }
    }
    for (int b = 0; b < ARRAY_SIZE(agr_bases); b++) {
        check_resets(qts, agr_bases[b], cc_agr_regs, ARRAY_SIZE(cc_agr_regs));
        check_id_words(qts, agr_bases[b], cc_agr_regs,
                       ARRAY_SIZE(cc_agr_regs));
        check_own(qts, agr_bases[b] + 0x8, 0, false);
    }
    /* units are their own: AN_5's DBG_OWN claimed, AN_4's AET_OWN freed */
    qtest_writel(qts, cpac0_bases[0] + 0x1004, 0);
    g_assert_cmphex(qtest_readl(qts, cpac0_bases[0] + 0x1004), ==, 0);
    g_assert_cmphex(qtest_readl(qts, cpac0_bases[1] + 0x18), ==, 0x5);

    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    for (int b = 0; b < ARRAY_SIZE(cpac0_bases); b++) {
        check_resets(qts, cpac0_bases[b], cc_cpac0_regs,
                     ARRAY_SIZE(cc_cpac0_regs));
    }
    for (int b = 0; b < ARRAY_SIZE(agr_bases); b++) {
        check_resets(qts, agr_bases[b], cc_agr_regs, ARRAY_SIZE(cc_agr_regs));
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-ccdebug/cpac0-agr", test_ccdebug);
    return g_test_run();
}
