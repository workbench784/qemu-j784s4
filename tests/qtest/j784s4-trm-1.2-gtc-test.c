/*
 * QTest: TI J784S4 TRM chapter 1 (Introduction) behaviours that no
 * other case showed in full.
 *
 * TRM SPRUJ52E 1.2.34, GTC: a 64-bit up counter, the Armv8 system
 * counter, with a selectable push-event bit.  Sources: TRM 12.9.1.1.1
 * (features: 64-bit counter, push event from one selectable count bit),
 * 12.9.1.2.1 (64-bit up counter, 64-bit multiplexer), 12.9.1.2.2 (a value
 * is loaded while the counter is disabled; CNTCR.EN starts it),
 * 12.9.1.2.4 (push event: one counter bit through a 64:1 mux); register
 * workbook J784S4_Registers_Public_20250808 sheet 129 (GTC0: GTC_CFG0
 * 00A8 0000h PUSHEVT 5:0 reset 0; GTC_CFG1 00A9 0000h CNTCR, CNTCV_LO/HI
 * at 8h/Ch; GTC_CFG2 00AA 0000h CNTCVS_LO/HI, the read-only view).
 * The Gray-coded timer bus (12.9.1.2.3) is internal to the SoC: QEMU
 * gives each A72 the binary count, which is what software reads.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define GTC_CFG0            0x00A80000ULL
#define GTC_CFG1            0x00A90000ULL
#define GTC_CFG2            0x00AA0000ULL

#define GTC_PUSHEVT         (GTC_CFG0 + 0x08)
#define GTC_CNTCR           (GTC_CFG1 + 0x00)
#define GTC_CNTCV_LO        (GTC_CFG1 + 0x08)
#define GTC_CNTCV_HI        (GTC_CFG1 + 0x0C)
#define GTC_CNTCVS_LO       (GTC_CFG2 + 0x00)
#define GTC_CNTCVS_HI       (GTC_CFG2 + 0x04)

#define US                  1000LL

static uint64_t rd64(QTestState *qts, uint64_t lo, uint64_t hi)
{
    uint32_t h, l, h2;

    /* high, low, high again: no carry between the halves */
    do {
        h = qtest_readl(qts, hi);
        l = qtest_readl(qts, lo);
        h2 = qtest_readl(qts, hi);
    } while (h != h2);
    return ((uint64_t)h << 32) | l;
}

static uint64_t cntcv(QTestState *qts)
{
    return rd64(qts, GTC_CNTCV_LO, GTC_CNTCV_HI);
}

static uint64_t cntcvs(QTestState *qts)
{
    return rd64(qts, GTC_CNTCVS_LO, GTC_CNTCVS_HI);
}

/* 64-bit count carried across bit 32, up only, held while stopped */
static void test_gtc_64bit(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint64_t prev, now;
    int i;

    /* stop, then load 0x7_FFFF_FF00 (TRM 12.9.1.2.2: load while disabled) */
    qtest_writel(qts, GTC_CNTCR, 0);
    qtest_writel(qts, GTC_CNTCV_LO, 0xFFFFFF00u);
    qtest_writel(qts, GTC_CNTCV_HI, 0x7);
    g_assert_cmphex(cntcv(qts), ==, 0x7FFFFFF00ULL);
    g_assert_cmphex(cntcvs(qts), ==, 0x7FFFFFF00ULL);

    /* disabled: the count holds */
    qtest_clock_step(qts, 100 * US);
    g_assert_cmphex(cntcv(qts), ==, 0x7FFFFFF00ULL);

    /* CNTCVS is the read-only view: a write there changes nothing */
    qtest_writel(qts, GTC_CNTCVS_LO, 0);
    qtest_writel(qts, GTC_CNTCVS_HI, 0);
    g_assert_cmphex(cntcvs(qts), ==, 0x7FFFFFF00ULL);

    /* enable: the count goes up through bit 32 into the high word */
    qtest_writel(qts, GTC_CNTCR, 1);
    prev = cntcv(qts);
    for (i = 0; i < 1000 && (prev >> 32) == 0x7; i++) {
        qtest_clock_step(qts, 10 * US);
        now = cntcv(qts);
        g_assert_cmphex(now, >, prev);
        g_assert_cmphex(cntcvs(qts), ==, now);
        prev = now;
    }
    g_assert_cmphex(prev >> 32, ==, 0x8);
    g_assert_cmphex(prev, >, 0x800000000ULL - 1);
    /* not far past the carry: it went through, not around */
    g_assert_cmphex(prev, <, 0x800000000ULL + 0x10000000ULL);

    /* stop: held where it stopped, both views */
    qtest_writel(qts, GTC_CNTCR, 0);
    prev = cntcv(qts);
    qtest_clock_step(qts, 100 * US);
    g_assert_cmphex(cntcv(qts), ==, prev);
    g_assert_cmphex(cntcvs(qts), ==, prev);

    qtest_quit(qts);
}

/* PUSHEVT selects one of the 64 count bits (6-bit field, reset 0) */
static void test_gtc_pushevt(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(qtest_readl(qts, GTC_PUSHEVT), ==, 0);
    qtest_writel(qts, GTC_PUSHEVT, 63);
    g_assert_cmphex(qtest_readl(qts, GTC_PUSHEVT), ==, 63);
    qtest_writel(qts, GTC_PUSHEVT, 19);
    g_assert_cmphex(qtest_readl(qts, GTC_PUSHEVT), ==, 19);
    /* bits 31:6 are reserved: only the bit select is kept */
    qtest_writel(qts, GTC_PUSHEVT, 0xFFFFFFC5u);
    g_assert_cmphex(qtest_readl(qts, GTC_PUSHEVT), ==, 5);

    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-trm-1.2-gtc/gtc-64bit", test_gtc_64bit);
    qtest_add_func("/j784s4-trm-1.2-gtc/gtc-pushevt", test_gtc_pushevt);
    return g_test_run();
}
