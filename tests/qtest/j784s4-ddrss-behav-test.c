/*
 * QTest for behaviours of the J784S4 DDRSS that TRM SPRUJ52E 8.2.3 states
 * and no other DDRSS qtest showed (rows of TRM 8.2.3
 * in the docs repository):
 * - 8.2.3.1.4.2 (D32): when servicing ECC1BERR, software must clear the
 *   1-bit error count, otherwise no further interrupt comes;
 * - 8.2.3.1.4.2 (D28): an address with more than one 1-bit ECC error is
 *   logged twice in the 2-deep address FIFO;
 * - 8.2.3.1.8 (D52): the bridge does not time out in low-power modes.
 *
 * Inline ECC errors are injected the way TI U-Boot's `ddr ecc_err` does
 * (cmd/ti/ddr4.c): the ECC range taken away, the data written with a
 * flipped bit, the range put back.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define SS(n)               (0x02980000ULL + (n) * 0x20000)
#define CTL(n)              (0x02990000ULL + (n) * 0x20000)
#define DDR                 0x80000000ULL

#define V2A_BUS_TO          0x09c
#define V2A_INT_RAW         0x0a0
#define V2A_INT_STAT        0x0a4
#define V2A_INT_SET         0x0a8
#define ECC_CTRL            0x120
#define ECC_R0_STR          0x130
#define ECC_R0_END          0x134
#define ECC_1B_ERR_CNT      0x150
#define ECC_1B_ERR_THRSH    0x154
#define ECC_1B_ERR_ADR      0x158
#define ECC_1B_ERR_MSK      0x15c

#define TOERR               (1u << 2)
#define ECC1B               (1u << 3)

#define LP_CMD_REG          0x210       /* DENALI_CTL_132, LP_CMD 30:24 */
#define LP_STATE_REG        0x234       /* DENALI_CTL_141 */
#define INT_STATUS_0        0x494
#define LP_DONE             (1u << 10)

#define ESM0_RAW(ev)        (0x00700400ULL + ((ev) / 32) * 0x20)
#define ESM_BIT(ev)         (1u << ((ev) % 32))
#define ESM_DDR0_ECC_CORR   298

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    /* CTRL_MMR0 partition 5 (the DDR registers) unlocked */
    qtest_writel(qts, 0x00115008, 0x68ef3490);
    qtest_writel(qts, 0x0011500c, 0xd172bc5a);
    return qts;
}

/* ESM0 raw event bit: level events show while the line is high */
static bool esm(QTestState *qts, int ev)
{
    qtest_writel(qts, ESM0_RAW(ev) + 4, ESM_BIT(ev));
    return qtest_readl(qts, ESM0_RAW(ev)) & ESM_BIT(ev);
}

/* TI U-Boot's `ddr ecc_err`: the range off, data ^ err written, range on */
static void ecc_inject(QTestState *qts, uint64_t addr, uint64_t err)
{
    uint32_t str = qtest_readl(qts, SS(0) + ECC_R0_STR);
    uint32_t end = qtest_readl(qts, SS(0) + ECC_R0_END);

    qtest_writel(qts, SS(0) + ECC_R0_END, str);
    qtest_writel(qts, SS(0) + ECC_R0_STR, end);
    qtest_writeq(qts, addr, qtest_readq(qts, addr) ^ err);
    qtest_writel(qts, SS(0) + ECC_R0_END, end);
    qtest_writel(qts, SS(0) + ECC_R0_STR, str);
}

/*
 * 8.2.3.1.4.2: once the 1-bit error count reaches the programmed
 * threshold the bridge sets ECC1BERR; the handler must clear the count,
 * or no later interrupt comes. An address with two ECC errors appears
 * twice in the log.
 */
static void test_ecc1b_rearm(void)
{
    QTestState *qts = start();
    const uint64_t a = DDR + 0x00100040;
    const uint64_t pat = 0x0123456789abcdefULL;

    qtest_writeq(qts, a, pat);
    /* range 0 = the first 256 MB, as k3_ddrss_lpddr4_ecc_init() */
    qtest_writel(qts, SS(0) + ECC_R0_STR, 0);
    qtest_writel(qts, SS(0) + ECC_R0_END, 0x0fff);
    qtest_writel(qts, SS(0) + ECC_CTRL, 0x13);      /* EN, RMW_EN, WR_ALLOC */
    qtest_writel(qts, SS(0) + ECC_1B_ERR_CNT, 1);
    qtest_writel(qts, SS(0) + V2A_INT_SET, ECC1B);
    qtest_writel(qts, SS(0) + ECC_CTRL, 0x17);      /* ECC_CK */
    qtest_writel(qts, SS(0) + ECC_1B_ERR_THRSH, 1);
    g_assert_false(esm(qts, ESM_DDR0_ECC_CORR));

    ecc_inject(qts, a, 1ull << 9);

    /* first error: count 1 = threshold, ECC1BERR and the line */
    g_assert_cmphex(qtest_readq(qts, a), ==, pat);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_CNT), ==, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, ECC1B);
    g_assert_true(esm(qts, ESM_DDR0_ECC_CORR));

    /* serviced without clearing the count: status cleared only */
    qtest_writel(qts, SS(0) + V2A_INT_STAT, ECC1B);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);
    g_assert_false(esm(qts, ESM_DDR0_ECC_CORR));

    /* the same quantum again: counted, logged again, no new interrupt */
    g_assert_cmphex(qtest_readq(qts, a), ==, pat);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_CNT), ==, 2);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);
    g_assert_false(esm(qts, ESM_DDR0_ECC_CORR));
    g_assert_cmphex(qtest_readq(qts, a), ==, pat);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_CNT), ==, 3);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);

    /* the FIFO holds the first two errors: the same line twice */
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_ADR), ==,
                    0x00100040 >> 6);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_MSK), ==, 0x1);
    qtest_writel(qts, SS(0) + ECC_1B_ERR_ADR, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_ADR), ==,
                    0x00100040 >> 6);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_MSK), ==, 0x1);
    qtest_writel(qts, SS(0) + ECC_1B_ERR_ADR, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_ADR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_MSK), ==, 0);

    /* the count cleared: the next error triggers ECC1BERR again */
    qtest_writel(qts, SS(0) + ECC_1B_ERR_CNT, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_CNT), ==, 0);
    g_assert_cmphex(qtest_readq(qts, a), ==, pat);
    g_assert_cmphex(qtest_readl(qts, SS(0) + ECC_1B_ERR_CNT), ==, 1);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, ECC1B);
    g_assert_true(esm(qts, ESM_DDR0_ECC_CORR));
    qtest_quit(qts);
}

/*
 * 8.2.3.1.8: the timer runs only while commands wait in the bridge and
 * the AXI bus is idle, so low-power modes never time the bridge out.
 * A low-power entry with BUS_TIMER set: the
 * SDRAM still answers, no TOERR.
 */
static void test_lp_no_timeout(void)
{
    QTestState *qts = start();

    qtest_writel(qts, DDR + 0x2000, 0x5a5a0001);
    qtest_writel(qts, SS(0) + V2A_INT_SET, TOERR);
    qtest_writel(qts, SS(0) + V2A_BUS_TO, 0x10);
    /* LP_CMD 0Ah: entry (bit 1), state 2 (bits 6:2) */
    qtest_writel(qts, CTL(0) + LP_CMD_REG, 0x0a000000);
    g_assert_cmphex(qtest_readl(qts, CTL(0) + INT_STATUS_0) & LP_DONE, ==,
                    LP_DONE);
    g_assert_cmphex(qtest_readl(qts, CTL(0) + LP_STATE_REG) & 0x7f7f, ==,
                    0x4242);

    g_assert_cmphex(qtest_readl(qts, DDR + 0x2000), ==, 0x5a5a0001);
    qtest_writel(qts, DDR + 0x2000, 0x5a5a0002);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x2000), ==, 0x5a5a0002);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);

    /* exit (LP_CMD 02h): still no timeout */
    qtest_writel(qts, CTL(0) + LP_CMD_REG, 0x02000000);
    g_assert_cmphex(qtest_readl(qts, CTL(0) + LP_STATE_REG) & 0x7f7f, ==,
                    0x4040);
    g_assert_cmphex(qtest_readl(qts, DDR + 0x2000), ==, 0x5a5a0002);
    g_assert_cmphex(qtest_readl(qts, SS(0) + V2A_INT_RAW), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-ddrss-behav/ecc1b-rearm", test_ecc1b_rearm);
    qtest_add_func("/j784s4-ddrss-behav/lp-no-timeout", test_lp_no_timeout);
    return g_test_run();
}
