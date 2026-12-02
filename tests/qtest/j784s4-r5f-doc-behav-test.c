/*
 * QTest: J784S4 R5FSS behaviours of TRM SPRUJ52E 6.3.2 that no other case
 * shows (TRM 6.3.2), written
 * from TI's text.
 *
 * 6.3.2.5.2.7 and Table 6-22: the inactivity monitor block of each
 * cluster's CCMR5 (key register R5FSS_CCMKEYR3 at +14h, status
 * R5FSS_CCMSR3 at +10h; register sheet 230 COMPARE_CFG) in self test
 * error forcing mode (key 1111) forces an error on the self test error
 * signal, which the CPU compare and inactivity monitor blocks share
 * (6.3.2.5.2.2 note); the key reads the lockstep key 0000 again after one
 * cycle; Table 6-22 has STC3, STET3 and STE3 disabled in that mode. The
 * self test error signal is the cluster's CCM self-test ESM event (TI's
 * appendix: MCU_ESM0 96; ESM0 644, 654, 676 for R5FSS0-2).
 *
 * 6.3.2.5.1.3, Table 6-18, 6.3.2.5.3: during the CPU compare
 * block's self test (CCMKEYR1 0110) the compare error output is inactive
 * whatever the compare result, CMPE1 is disabled: a CPU1 polarity
 * inversion (R5FSS_CCMPOLCNTRL POL_INV, "will cause a CPU compare error
 * generation") raises nothing until the block is switched back to
 * functional compare mode (key 0000); then CMPE1 and the compare error
 * signal (ESM: MCU_ESM0 97; ESM0 645, 655, 677) come.
 *
 * 6.3.2.5.1.7, Table 6-18: in self test error forcing (CCMKEYR1
 * 1111) the self test error signal is forced and "the compare unit is
 * still running in lockstep mode": compare error signal and CMPE1 are
 * enabled, so the inverted CPU1 signal also gives the compare error;
 * STC1, STET1, STE1 stay clear and the key reads 0000.
 *
 * 6.3.2.2, Table 2-1: in lock mode CPU1's TCMs are stacked on
 * CPU0's and "are accessible only by CPU0 and CPU0 TCM interface": core
 * 0's ATCM and BTCM slave windows are 64 KB (Table 2-1: CORE0_ATCM 64 KB,
 * CORE1_ATCM 32 KB), their upper 32 KB hold data of their own, and core
 * 1's windows do not reach that storage.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define ESM_RAW(esm, ev)    ((esm) + 0x400 + ((ev) / 32) * 0x20)
#define ESM_BIT(ev)         (1u << ((ev) % 32))
#define CCMSR1              0x00
#define CCMKEYR1            0x04
#define CCMSR3              0x10
#define CCMKEYR3            0x14
#define CCMPOLCNTRL         0x18
#define SR_CMPE             (1u << 16)
#define SR_STC              (1u << 8)
#define SR_ST_FLAGS         0x103u      /* STC, STET, STE */

static const struct {
    const char *name;
    uint64_t ccm, esm;
    int ev_selftest, ev_compare;
} ccm[] = {
    { "MCU_R5FSS0", 0x400f0000, 0x40800000, 96, 97 },
    { "R5FSS0", 0x05b00000, 0x00700000, 644, 645 },
    { "R5FSS1", 0x05b20000, 0x00700000, 654, 655 },
    { "R5FSS2", 0x05b40000, 0x00700000, 676, 677 },
};

static bool esm_raw(QTestState *qts, uint64_t esm, int ev)
{
    return qtest_readl(qts, ESM_RAW(esm, ev)) & ESM_BIT(ev);
}

static void test_inactivity_st_err_force(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,r5f=all,"
                                 "r5-lockstep=all -m 4G");

    for (int i = 0; i < ARRAY_SIZE(ccm); i++) {
        uint64_t raw = ESM_RAW(ccm[i].esm, ccm[i].ev_selftest);
        uint32_t bit = ESM_BIT(ccm[i].ev_selftest);

        g_test_message("%s", ccm[i].name);
        g_assert_cmphex(qtest_readl(qts, raw) & bit, ==, 0);
        qtest_writel(qts, ccm[i].ccm + CCMKEYR3, 0xf);
        g_assert_cmphex(qtest_readl(qts, raw) & bit, ==, bit);
        g_assert_cmphex(qtest_readl(qts, ccm[i].ccm + CCMKEYR3), ==, 0);
        g_assert_cmphex(qtest_readl(qts, ccm[i].ccm + CCMSR3) & 0x103, ==, 0);
    }
    qtest_quit(qts);
}

/* Self test (key 0110) until STC1, as TI says software polls CCMSR1. */
static void selftest_cpu_compare(QTestState *qts, uint64_t base)
{
    int k;

    qtest_writel(qts, base + CCMKEYR1, 0x6);
    for (k = 0; k < 1000; k++) {
        if (qtest_readl(qts, base + CCMSR1) & SR_STC) {
            break;
        }
        g_usleep(1000);
    }
    g_assert_cmphex(qtest_readl(qts, base + CCMSR1) & SR_ST_FLAGS, ==,
                    SR_STC);
    g_assert_cmphex(qtest_readl(qts, base + CCMKEYR1), ==, 0x6);
}

static void test_selftest_no_compare_error(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,r5f=all,"
                                 "r5-lockstep=all -m 4G");

    for (int i = 0; i < ARRAY_SIZE(ccm); i++) {
        uint64_t b = ccm[i].ccm;

        g_test_message("%s", ccm[i].name);
        g_assert_false(esm_raw(qts, ccm[i].esm, ccm[i].ev_compare));
        selftest_cpu_compare(qts, b);
        /* 6.3.2.5.3: invert one CPU1 output signal (bit 0) */
        qtest_writel(qts, b + CCMPOLCNTRL, 0x1);
        g_assert_cmphex(qtest_readl(qts, b + CCMPOLCNTRL), ==, 0x1);
        /* 6.3.2.5.1.3, Table 6-18: compare error inactive in self test */
        g_assert_cmphex(qtest_readl(qts, b + CCMSR1) & SR_CMPE, ==, 0);
        g_assert_false(esm_raw(qts, ccm[i].esm, ccm[i].ev_compare));
        g_assert_cmphex(qtest_readl(qts, b + CCMKEYR1), ==, 0x6);
        /* 6.3.2.5.3: back in functional compare mode the error comes */
        qtest_writel(qts, b + CCMKEYR1, 0x0);
        g_assert_cmphex(qtest_readl(qts, b + CCMSR1) & SR_CMPE, ==, SR_CMPE);
        g_assert_true(esm_raw(qts, ccm[i].esm, ccm[i].ev_compare));
        g_assert_false(esm_raw(qts, ccm[i].esm, ccm[i].ev_selftest));
        qtest_writel(qts, b + CCMPOLCNTRL, 0x0);
        qtest_writel(qts, b + CCMSR1, SR_CMPE);
        g_assert_cmphex(qtest_readl(qts, b + CCMSR1), ==, 0);
    }
    qtest_quit(qts);
}

static void test_st_err_force_compares(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,r5f=all,"
                                 "r5-lockstep=all -m 4G");

    for (int i = 0; i < ARRAY_SIZE(ccm); i++) {
        uint64_t b = ccm[i].ccm;

        g_test_message("%s", ccm[i].name);
        g_assert_false(esm_raw(qts, ccm[i].esm, ccm[i].ev_selftest));
        g_assert_false(esm_raw(qts, ccm[i].esm, ccm[i].ev_compare));
        selftest_cpu_compare(qts, b);
        qtest_writel(qts, b + CCMPOLCNTRL, 0x1);
        g_assert_false(esm_raw(qts, ccm[i].esm, ccm[i].ev_compare));
        /* 6.3.2.5.1.7: self test error forcing */
        qtest_writel(qts, b + CCMKEYR1, 0xf);
        g_assert_true(esm_raw(qts, ccm[i].esm, ccm[i].ev_selftest));
        g_assert_cmphex(qtest_readl(qts, b + CCMKEYR1), ==, 0);
        /* Table 6-18, 1111: compare error signal and CMPE1 enabled */
        g_assert_true(esm_raw(qts, ccm[i].esm, ccm[i].ev_compare));
        g_assert_cmphex(qtest_readl(qts, b + CCMSR1) & SR_CMPE, ==, SR_CMPE);
        /* Table 6-18, 1111: STC1, STET1, STE1 disabled */
        g_assert_cmphex(qtest_readl(qts, b + CCMSR1) & SR_ST_FLAGS, ==, 0);
        qtest_writel(qts, b + CCMPOLCNTRL, 0x0);
        qtest_writel(qts, b + CCMSR1, SR_CMPE);
    }
    qtest_quit(qts);
}

/* TRM Table 2-1: each core's ATCM window; its BTCM window at +10000h */
static const struct {
    const char *name;
    uint64_t core0, core1;
} tcm[] = {
    { "MCU_R5FSS0", 0x41000000, 0x41400000 },
    { "R5FSS0", 0x05c00000, 0x05d00000 },
    { "R5FSS1", 0x05e00000, 0x05f00000 },
    { "R5FSS2", 0x05900000, 0x05a00000 },
};

static void test_lockstep_tcm_cpu0_only(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,r5-lockstep=all "
                                 "-m 4G");

    for (int i = 0; i < ARRAY_SIZE(tcm); i++) {
        for (int t = 0; t < 2; t++) {
            uint64_t c0 = tcm[i].core0 + t * 0x10000;
            uint64_t c1 = tcm[i].core1 + t * 0x10000;
            uint32_t m0 = 0x5c0a0000 | (i << 4) | t;
            uint32_t m1 = 0x5c1b0000 | (i << 4) | t;

            g_test_message("%s %cTCM", tcm[i].name, t ? 'B' : 'A');
            /* CPU0's TCM interface reaches the stacked half, 64 KB */
            qtest_writel(qts, c0 + 0x8000, m0);
            qtest_writel(qts, c0 + 0xfffc, ~m0);
            g_assert_cmphex(qtest_readl(qts, c0 + 0x8000), ==, m0);
            g_assert_cmphex(qtest_readl(qts, c0 + 0xfffc), ==, ~m0);
            /* ... and CPU1's TCM interface does not */
            g_assert_cmphex(qtest_readl(qts, c1), !=, m0);
            g_assert_cmphex(qtest_readl(qts, c1 + 0x7ffc), !=, ~m0);
            qtest_writel(qts, c1, m1);
            qtest_writel(qts, c1 + 0x7ffc, ~m1);
            g_assert_cmphex(qtest_readl(qts, c0 + 0x8000), ==, m0);
            g_assert_cmphex(qtest_readl(qts, c0 + 0xfffc), ==, ~m0);
        }
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-r5f-doc-behav/ccm/inactivity-st-err-force",
                   test_inactivity_st_err_force);
    qtest_add_func("/j784s4-r5f-doc-behav/ccm/selftest-no-compare-error",
                   test_selftest_no_compare_error);
    qtest_add_func("/j784s4-r5f-doc-behav/ccm/st-err-force-compares",
                   test_st_err_force_compares);
    qtest_add_func("/j784s4-r5f-doc-behav/tcm/lockstep-cpu0-only",
                   test_lockstep_tcm_cpu0_only);
    return g_test_run();
}
