/*
 * QTest: J784S4 behaviour cases (TRM SPRUJ52E 8.3,
 * NAVSS0 PVU0) in the j784s4-evm machine.
 *
 * TRM 8.3.2.12, 8.3.2.20: the logging and fault status of a
 * chained lookup belong to the chain's first TLB, not to the last TLB
 * searched: a fault lost while one is held sets CHAIN.FAULT of the first
 * TLB only, and only the first TLB's CHAIN.LOG_DIS stops the log.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MACHINE_ARGS    "-machine j784s4-evm,offscope-alarm=off"

#define PVU0_PATH       "/machine/soc/pvu0"
#define PVU0_MMRS       0x30f80000ULL
#define PVU0_TLB        0x36000000ULL       /* TLB j at j x 1000h */

#define ENABLE          0x010
#define HEADER0         0x124
#define HEADER1         0x128
#define DATA0           0x12c
#define PEND_SET        0x140
#define PEND_CLEAR      0x144

/* VIRT_CHAIN_j: EN bit 31, LOG_DIS bit 30, FAULT bit 29, CHAIN 11:0 */
#define CHAIN_EN        0x80000000u
#define CHAIN_LOG_DIS   0x40000000u
#define CHAIN_FAULT     0x20000000u

#define CHAIN(j)        (PVU0_TLB + 0x1000ULL * (j))

static char *probe(QTestState *qts, const char *txn)
{
    QDict *rsp;
    char *res;

    qtest_qmp_assert_success(qts, "{ 'execute': 'qom-set', 'arguments': "
                             "{ 'path': %s, 'property': 'translate', "
                             "'value': %s } }", PVU0_PATH, txn);
    rsp = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                    "{ 'path': %s, 'property': 'probe-result' } }",
                    PVU0_PATH);
    res = g_strdup(qdict_get_str(rsp, "return"));
    qobject_unref(rsp);
    return res;
}

/* a miss through TLB 0 -> TLB 3 (virtID 0 selects TLB 0 at reset) */
#define MISS_TXN        "addr=0x50000000,virtid=0"
#define MISS_LOGGED     "faulted addr=0x50000000 atype=0 secure=0 tlb=3 " \
                        "entry=-1 code=0 logged=1"
#define MISS_UNLOGGED   "faulted addr=0x50000000 atype=0 secure=0 tlb=3 " \
                        "entry=-1 code=0 logged=0"

static void test_b24_chain_first_tlb(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    uint64_t m = PVU0_MMRS;
    g_autofree char *r1 = NULL, *r2 = NULL, *r3 = NULL, *r4 = NULL;
    g_autofree char *r5 = NULL;

    /* PVU on; TLB 0 (no entries) chains to TLB 3 (no entries) */
    qtest_writel(qts, m + ENABLE, 1);
    qtest_writel(qts, CHAIN(0), CHAIN_EN | 3);
    qtest_writel(qts, CHAIN(3), CHAIN_EN);

    /* a miss in the last TLB searched (3) is logged */
    r1 = probe(qts, MISS_TXN);
    g_assert_cmpstr(r1, ==, MISS_LOGGED);
    g_assert_cmphex(qtest_readl(qts, m + PEND_SET), ==, 1);
    g_assert_cmphex(qtest_readl(qts, m + HEADER1), ==, 0);
    g_assert_cmphex(qtest_readl(qts, m + DATA0), ==, 0x50000000);
    g_assert_cmphex(qtest_readl(qts, CHAIN(0)), ==, CHAIN_EN | 3);
    g_assert_cmphex(qtest_readl(qts, CHAIN(3)), ==, CHAIN_EN);

    /* a second miss while one is held: lost; FAULT in CHAIN_0 only */
    r2 = probe(qts, MISS_TXN);
    g_assert_cmpstr(r2, ==, MISS_UNLOGGED);
    g_assert_cmphex(qtest_readl(qts, CHAIN(0)), ==,
                    CHAIN_EN | CHAIN_FAULT | 3);
    g_assert_cmphex(qtest_readl(qts, CHAIN(3)), ==, CHAIN_EN);

    /* software clears FAULT and the pending fault */
    qtest_writel(qts, CHAIN(0), CHAIN_EN | 3);
    qtest_writel(qts, m + PEND_CLEAR, 1);
    g_assert_cmphex(qtest_readl(qts, m + PEND_SET), ==, 0);
    g_assert_cmphex(qtest_readl(qts, m + HEADER0), ==, 0);

    /* LOG_DIS of the last TLB (3) does not stop the log */
    qtest_writel(qts, CHAIN(3), CHAIN_EN | CHAIN_LOG_DIS);
    r3 = probe(qts, MISS_TXN);
    g_assert_cmpstr(r3, ==, MISS_LOGGED);
    g_assert_cmphex(qtest_readl(qts, m + PEND_SET), ==, 1);
    qtest_writel(qts, m + PEND_CLEAR, 1);

    /* LOG_DIS of the first TLB (0) does */
    qtest_writel(qts, CHAIN(3), CHAIN_EN);
    qtest_writel(qts, CHAIN(0), CHAIN_EN | CHAIN_LOG_DIS | 3);
    r4 = probe(qts, MISS_TXN);
    g_assert_cmpstr(r4, ==, MISS_UNLOGGED);
    g_assert_cmphex(qtest_readl(qts, m + PEND_SET), ==, 0);
    g_assert_cmphex(qtest_readl(qts, m + HEADER0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, CHAIN(0)), ==,
                    CHAIN_EN | CHAIN_LOG_DIS | 3);

    /* LOG_DIS back off: the next miss is logged again */
    qtest_writel(qts, CHAIN(0), CHAIN_EN | 3);
    r5 = probe(qts, MISS_TXN);
    g_assert_cmpstr(r5, ==, MISS_LOGGED);
    g_assert_cmphex(qtest_readl(qts, m + PEND_SET), ==, 1);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-trm-8.3-pvu-chain/b24-chain-first-tlb",
                   test_b24_chain_first_tlb);
    return g_test_run();
}
