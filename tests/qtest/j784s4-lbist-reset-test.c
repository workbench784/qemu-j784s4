/*
 * QTest for LBIST_CTRL bist_reset (TRM SPRUJ52E 12.10.4.2.4.2 steps 3a-3d;
 * register workbook sheet 76 *_LBIST_CTRL BIST_RESET "Reset LBIST macro"):
 * TRM 12. A macro
 * held in reset (bist_reset 0) runs nothing: bist_run Fh gives no
 * BIST_DONE and no done interrupt until bist_reset is 1. What TI leaves
 * open follows the model's HW-VERIFY(safety) at the LBIST write in
 * hw/misc/ti-k3-safety.c.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE         "-machine j784s4-evm,ctrlmmr-lock=off,mcu-r5f=on"
#define VIM_PATH        "/machine/soc/mcu-r5f0-vim"
#define STEP_US(q, us)  qtest_clock_step((q), (int64_t)(us) * 1000)

#define LB_C7X0         0x0010c080u             /* CTRL_MMR0 + C080h */
#define LB_CTRL         0x00
#define LB_PATCOUNT     0x04
#define LB_SEED0        0x08
#define LB_SEED1        0x0c
#define LB_SPARE0       0x10
#define LB_STAT         0x18
#define LB_MISR         0x1c
#define LB_DONE         0x80000000u
#define LB_RESET        0x80000000u
#define LB_RUN          0x0f000000u
#define LB_MODE         0x0000f000u
#define VIM_C7X0_LBIST  295                     /* appendix: C7X0 done */
#define C7X0_MISR       0x57b0478fu             /* TRM 5.5.21.1.1 */

/* DC_DEF 3, LOAD_DIV, divide ratio 2 (TRM 5.5.21.1.1) */
#define LB_BASE         ((3u << 8) | (1u << 7) | 2)

/* TRM 12.10.4.2.4.2 steps 1-2 and 3a-3b: the macro stays in reset */
static void lbist_prep(QTestState *q, uint32_t b)
{
    qtest_writel(q, b + LB_CTRL, (3u << 8) | 2);
    qtest_writel(q, b + LB_CTRL, LB_BASE);
    qtest_writel(q, b + LB_PATCOUNT, (0x3fc0u << 16) | (0xfu << 4) | 4);
    qtest_writel(q, b + LB_SEED0, 0xffffffff);
    qtest_writel(q, b + LB_SEED1, 0x1fffff);
    qtest_writel(q, b + LB_SPARE0, 1);           /* isolation */
    qtest_writel(q, b + LB_CTRL, LB_BASE);       /* 3a: bist_reset 0 */
    qtest_writel(q, b + LB_CTRL, LB_BASE | LB_MODE);     /* 3b */
}

static void assert_idle(QTestState *q, uint32_t b)
{
    g_assert_cmphex(qtest_readl(q, b + LB_STAT) & LB_DONE, ==, 0);
    g_assert_false(qtest_get_irq(q, VIM_C7X0_LBIST));
}

static void assert_done(QTestState *q, uint32_t b)
{
    g_assert_cmphex(qtest_readl(q, b + LB_STAT) & LB_DONE, ==, LB_DONE);
    g_assert_true(qtest_get_irq(q, VIM_C7X0_LBIST));
}

/*
 * T3-L3: steps 3c skipped: bist_run Fh with bist_reset still 0 is stored
 * but starts no run; releasing bist_reset (step 3c, bist_run still Fh)
 * starts it and the run reads TI's MISR.
 */
static void test_run_held_in_reset(void)
{
    QTestState *q = qtest_init(MACHINE);
    uint32_t b = LB_C7X0;

    qtest_irq_intercept_in(q, VIM_PATH);
    lbist_prep(q, b);
    qtest_writel(q, b + LB_CTRL, LB_BASE | LB_MODE | LB_RUN);
    STEP_US(q, 1000);
    g_assert_cmphex(qtest_readl(q, b + LB_CTRL), ==,
                    LB_BASE | LB_MODE | LB_RUN);
    assert_idle(q, b);
    qtest_writel(q, b + LB_CTRL, LB_BASE | LB_MODE | LB_RUN | LB_RESET);
    STEP_US(q, 1000);
    assert_done(q, b);
    qtest_writel(q, b + LB_STAT, 2u << 8);       /* compacted MISR */
    (void)qtest_readl(q, b + LB_STAT);
    g_assert_cmphex(qtest_readl(q, b + LB_MISR), ==, C7X0_MISR);
    qtest_quit(q);
}

/*
 * T3-L3: TI's order 3a-3d runs; after the exit (bist_run 0, bist_reset
 * 0) a new bist_run Fh without the release of 3c runs nothing again.
 */
static void test_reset_after_exit(void)
{
    QTestState *q = qtest_init(MACHINE);
    uint32_t b = LB_C7X0;

    qtest_irq_intercept_in(q, VIM_PATH);
    lbist_prep(q, b);
    qtest_writel(q, b + LB_CTRL, LB_BASE | LB_MODE | LB_RESET);  /* 3c */
    assert_idle(q, b);
    qtest_writel(q, b + LB_CTRL, LB_BASE | LB_MODE | LB_RESET | LB_RUN);
    STEP_US(q, 1000);
    assert_done(q, b);
    qtest_writel(q, b + LB_CTRL, LB_BASE | LB_MODE | LB_RESET);  /* exit 1a */
    qtest_writel(q, b + LB_CTRL, LB_BASE | LB_MODE);             /* exit 1b */
    assert_idle(q, b);
    qtest_writel(q, b + LB_CTRL, LB_BASE | LB_MODE | LB_RUN);
    STEP_US(q, 1000);
    assert_idle(q, b);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-lbist-reset/run-held-in-reset",
                   test_run_held_in_reset);
    qtest_add_func("/j784s4-lbist-reset/reset-after-exit",
                   test_reset_after_exit);
    return g_test_run();
}
