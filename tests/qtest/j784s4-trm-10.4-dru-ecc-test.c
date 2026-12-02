/*
 * QTest: J784S4 behaviour cases (TRM SPRUJ52E
 * 10.1.1, 10.2.10, 10.4.1/10.4.2) that j784s4-dru-test,
 * j784s4-dru-nb-behav-test and eccaggr-indep-test do not show.
 *
 * D10 (TRM 10.4.1): the DRU protects incoming data and each TR queue entry
 * with SEC/DED and its buffers and address paths with parity. On the
 * J784S4 these checkers are endpoints of the COMPUTE_CLUSTER0 MSMC ECC
 * aggregator 0 (0x4D20000000; appendix J784S4_Appendix_Public_20250628
 * sheet 9, aggregator ..._MSMC_EN_DRU_MSMC_EN_8MB_..._ECC_AGGR0): RAM IDs
 * 10 DRU0_PSI_EDC (31 checker groups: 0-19 parity, 20-26 redundant,
 * 27-30 error detect and correct), 11 DRU0_0_EDC, 12 DRU0_1_EDC,
 * 13 DRU0_ENG_EDC (55 parity groups), 14 DRU0_QUEUE_EDC (4 EDC groups)
 * and 15 DRU0_RD_BUF_EDC (2 EDC groups). Software sees the checkers only
 * through injection and the aggregator's reporting (TRM 12.10.6.2.5-.2.7);
 * that is what these cases drive, per DRU0 endpoint and checker type:
 *  - an EDC group corrects a single-bit error (SEC status, INJ_COR_PEND 1,
 *    ERR_GRP, ERR_BIT = the injected bit; 12.10.6.2.7.1, 12.10.6.3.13) and
 *    detects a double-bit one (DED status, INJ_UNC_PEND 1);
 *  - a parity group only detects (single bit -> DED status, INJ_UNC_PEND),
 *    and a 2-bit injection on parity goes unseen (12.10.6.2.7.3).
 * A real bit error inside a DRU transfer is not something QEMU has.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE         "-machine j784s4-evm"
#define AGGR            0x4d20000000ULL     /* MSMC ECC_AGGR0 */

/* aggregator registers (TRM 12.10.6.3) */
#define EA_VECTOR       0x008
#define EA_SEC_EOI      0x03c
#define EA_SEC_STATUS(k)  (0x040 + 4 * (k))
#define EA_SEC_EN_SET(k)  (0x080 + 4 * (k))
#define EA_DED_EOI      0x13c
#define EA_DED_STATUS(k)  (0x140 + 4 * (k))
#define EA_DED_EN_SET(k)  (0x180 + 4 * (k))
#define VEC_RD          (1u << 15)
#define VEC_DONE        (1u << 24)

/* interconnect endpoint registers, through the serial bus */
#define EP_CTRL         0x14
#define EP_ERR_CTRL1    0x18
#define EP_ERR_CTRL2    0x1c
#define EP_ERR_STAT1    0x20
#define EP_ERR_STAT2    0x24
#define CB_ECC_CHECK    (1u << 1)
#define CB_FORCE_SE     (1u << 3)
#define CB_FORCE_DE     (1u << 4)

/* DRU0's endpoints of the aggregator (appendix sheet 9) */
#define EP_DRU0_PSI     10
#define EP_DRU0_ENG     13
#define EP_DRU0_QUEUE   14
#define EP_DRU0_RD_BUF  15

static uint32_t ep_read(QTestState *qts, unsigned ep, uint32_t off)
{
    qtest_writel(qts, AGGR + EA_VECTOR, ep | (off << 16) | VEC_RD);
    for (int i = 0; i < 100; i++) {
        if (qtest_readl(qts, AGGR + EA_VECTOR) & VEC_DONE) {
            return qtest_readl(qts, AGGR + off);
        }
        qtest_clock_step(qts, 1000);
    }
    g_assert_not_reached();
    return 0;
}

static void ep_write(QTestState *qts, unsigned ep, uint32_t off,
                     uint32_t val)
{
    qtest_writel(qts, AGGR + EA_VECTOR, ep);
    qtest_writel(qts, AGGR + off, val);
}

static bool sec_st(QTestState *qts, unsigned ep)
{
    return qtest_readl(qts, AGGR + EA_SEC_STATUS(ep / 32)) &
           (1u << (ep % 32));
}

static bool ded_st(QTestState *qts, unsigned ep)
{
    return qtest_readl(qts, AGGR + EA_DED_STATUS(ep / 32)) &
           (1u << (ep % 32));
}

static void inject(QTestState *qts, unsigned ep, unsigned grp,
                   unsigned bit1, unsigned bit2, bool de)
{
    ep_write(qts, ep, EP_CTRL, CB_ECC_CHECK);
    ep_write(qts, ep, EP_ERR_CTRL1, (bit1 << 16) | grp);
    ep_write(qts, ep, EP_ERR_CTRL2, bit2);
    ep_write(qts, ep, EP_CTRL,
             CB_ECC_CHECK | (de ? CB_FORCE_DE : CB_FORCE_SE));
    qtest_clock_step(qts, 100 * 1000);
}

/* 12.10.6.2.5: write the pending counts back to clear them and the status */
static void clear(QTestState *qts, unsigned ep)
{
    uint32_t v = ep_read(qts, ep, EP_ERR_STAT1);

    ep_write(qts, ep, EP_ERR_STAT1, v & 0xff00);
    qtest_writel(qts, AGGR + EA_SEC_EOI, 1);
    qtest_writel(qts, AGGR + EA_DED_EOI, 1);
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init(MACHINE);
    unsigned eps[] = { EP_DRU0_PSI, EP_DRU0_ENG, EP_DRU0_QUEUE,
                       EP_DRU0_RD_BUF };

    for (unsigned i = 0; i < ARRAY_SIZE(eps); i++) {
        qtest_writel(qts, AGGR + EA_SEC_EN_SET(0), 1u << eps[i]);
        qtest_writel(qts, AGGR + EA_DED_EN_SET(0), 1u << eps[i]);
    }
    return qts;
}

/* an EDC (SEC/DED) checker group of a DRU0 endpoint */
static void check_secded(QTestState *qts, unsigned ep, unsigned grp)
{
    uint32_t v;

    g_assert_false(sec_st(qts, ep));
    g_assert_false(ded_st(qts, ep));

    /* single bit: corrected */
    inject(qts, ep, grp, 7, 0, false);
    v = ep_read(qts, ep, EP_ERR_STAT1);
    g_assert_true(sec_st(qts, ep));
    g_assert_false(ded_st(qts, ep));
    g_assert_cmphex((v >> 4) & 3, ==, 1);       /* INJ_COR_PEND */
    g_assert_cmphex((v >> 6) & 3, ==, 0);       /* INJ_UNC_PEND */
    g_assert_cmphex(v >> 16, ==, grp);          /* ERR_GRP */
    g_assert_cmphex(ep_read(qts, ep, EP_ERR_STAT2) & 0xffff, ==, 7);
    g_assert_false(ep_read(qts, ep, EP_CTRL) & CB_FORCE_SE);
    clear(qts, ep);
    g_assert_false(sec_st(qts, ep));

    /* double bit: detected, not corrected */
    inject(qts, ep, grp, 3, 9, true);
    v = ep_read(qts, ep, EP_ERR_STAT1);
    g_assert_true(ded_st(qts, ep));
    g_assert_false(sec_st(qts, ep));
    g_assert_cmphex((v >> 6) & 3, ==, 1);
    g_assert_cmphex((v >> 4) & 3, ==, 0);
    g_assert_cmphex(v >> 16, ==, grp);
    g_assert_false(ep_read(qts, ep, EP_CTRL) & CB_FORCE_DE);
    clear(qts, ep);
    g_assert_false(ded_st(qts, ep));
}

/* D10: each TR queue entry is SEC/DED protected (DRU0_QUEUE_EDC) */
static void test_d10_queue(void)
{
    QTestState *qts = start();

    for (unsigned g = 0; g < 4; g++) {
        check_secded(qts, EP_DRU0_QUEUE, g);
    }
    qtest_quit(qts);
}

/* D10: incoming read data is SEC/DED protected (DRU0_RD_BUF_EDC) */
static void test_d10_rd_buf(void)
{
    QTestState *qts = start();

    check_secded(qts, EP_DRU0_RD_BUF, 0);
    check_secded(qts, EP_DRU0_RD_BUF, 1);
    qtest_quit(qts);
}

/*
 * D10: parity on the engine's buffers and address paths (DRU0_ENG_EDC,
 * DRU0_PSI_EDC parity groups): a single-bit error is detected, never
 * corrected; a 2-bit injection is not seen by parity (12.10.6.2.7.3).
 * The PSI endpoint's EDC groups 27-30 correct as the queue's do.
 */
static void test_d10_parity(void)
{
    QTestState *qts = start();
    unsigned eps[] = { EP_DRU0_ENG, EP_DRU0_PSI };
    uint32_t v;

    for (unsigned i = 0; i < ARRAY_SIZE(eps); i++) {
        unsigned ep = eps[i];

        inject(qts, ep, 0, 1, 0, false);
        v = ep_read(qts, ep, EP_ERR_STAT1);
        g_assert_true(ded_st(qts, ep));
        g_assert_false(sec_st(qts, ep));
        g_assert_cmphex((v >> 6) & 3, ==, 1);
        g_assert_cmphex((v >> 4) & 3, ==, 0);
        clear(qts, ep);
        g_assert_false(ded_st(qts, ep));

        inject(qts, ep, 0, 1, 2, true);
        v = ep_read(qts, ep, EP_ERR_STAT1);
        g_assert_false(ded_st(qts, ep));
        g_assert_false(sec_st(qts, ep));
        g_assert_cmphex(v & 0xff, ==, 0);
        g_assert_false(ep_read(qts, ep, EP_CTRL) & CB_FORCE_DE);
    }
    check_secded(qts, EP_DRU0_PSI, 27);
    check_secded(qts, EP_DRU0_PSI, 30);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-trm-10.4-dru-ecc/d10-queue-secded",
                   test_d10_queue);
    qtest_add_func("/j784s4-trm-10.4-dru-ecc/d10-rd-buf-secded",
                   test_d10_rd_buf);
    qtest_add_func("/j784s4-trm-10.4-dru-ecc/d10-parity", test_d10_parity);
    return g_test_run();
}
