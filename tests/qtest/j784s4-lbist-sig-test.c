/*
 * QTest for the expected LBIST signatures (TRM SPRUJ52E 12.10.4.2; register
 * workbook sheet 76 *_LBIST_SIG): the 20 MAIN *_LBIST_SIG registers hold
 * each instance's expected MISR (TRM 5.5.21.1.1) as their eFuse value,
 * read-only, so software comparing a run's LBIST_MISR with them sees it
 * pass. What TI leaves open follows the HW-VERIFY(safety) note at the
 * *_LBIST_SIG fuses in hw/arm/ti-j784s4.c.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE         "-machine j784s4-evm,ctrlmmr-lock=off"
#define STEP_US(q, us)  qtest_clock_step((q), (int64_t)(us) * 1000)

#define CTRL_MMR0       0x00100000u
#define LB_DMPAC        (CTRL_MMR0 + 0xc040)
#define LB_CTRL         0x00
#define LB_PATCOUNT     0x04
#define LB_SEED0        0x08
#define LB_SEED1        0x0c
#define LB_SPARE0       0x10
#define LB_STAT         0x18
#define LB_MISR         0x1c
#define LB_DONE         0x80000000u
#define DMPAC_MISR      0x53e1ef7bu             /* TRM 5.5.21.1.1 */
#define LB_BASE         ((3u << 8) | (1u << 7) | 2)

/* TI's run (12.10.4.2.4.2 steps 1-5) on DMPAC, static pattern count 3FC0h */
static void lbist_run(QTestState *q, uint32_t b)
{
    uint32_t st = 0;

    qtest_writel(q, b + LB_CTRL, (3u << 8) | 2);
    qtest_writel(q, b + LB_CTRL, LB_BASE);
    qtest_writel(q, b + LB_PATCOUNT, (0x3fc0u << 16) | (0xfu << 4) | 4);
    qtest_writel(q, b + LB_SEED0, 0xffffffff);
    qtest_writel(q, b + LB_SEED1, 0x1fffff);
    qtest_writel(q, b + LB_SPARE0, 1);
    qtest_writel(q, b + LB_CTRL, LB_BASE | (0xfu << 12));
    qtest_writel(q, b + LB_CTRL, LB_BASE | (0xfu << 12) | (1u << 31));
    qtest_writel(q, b + LB_CTRL,
                 LB_BASE | (0xfu << 12) | (1u << 31) | (0xfu << 24));
    for (int i = 0; i < 100 && !(st & LB_DONE); i++) {
        STEP_US(q, 100);
        st = qtest_readl(q, b + LB_STAT);
    }
    g_assert_cmphex(st & LB_DONE, ==, LB_DONE);
}

/*
 * 12.10.4.2: software checks a run by comparing the MISR with the
 * expected signature the device holds in the *_LBIST_SIG registers
 * (read-only, eFuse): each holds its instance's expected MISR, the
 * compacted MISR of TI's run equals DMPAC's, writes leave them, a reset
 * reloads them, and a machine's efuse= value replaces one.
 */
static const struct {
    uint32_t sig, misr;
} sigs[] = {
    { 0xc280, 0x71d66f87 }, { 0xc284, 0x71d66f87 }, { 0xc288, 0x53e1ef7b },
    { 0xc28c, 0x5c43b468 }, { 0xc290, 0x57b0478f }, { 0xc294, 0x57b0478f },
    { 0xc298, 0x57b0478f }, { 0xc29c, 0x57b0478f }, { 0xc2a0, 0x14df0200 },
    { 0xc2a4, 0x14df0200 }, { 0xc2b0, 0xec6abe22 }, { 0xc2c0, 0x71d66f87 },
    { 0xc600, 0x87da5a92 }, { 0xc620, 0x87da5a92 }, { 0xc640, 0x87da5a92 },
    { 0xc660, 0x87da5a92 }, { 0xc680, 0x87da5a92 }, { 0xc6a0, 0x87da5a92 },
    { 0xc6c0, 0x87da5a92 }, { 0xc6e0, 0x87da5a92 },
};

static void test_sig(void)
{
    QTestState *q = qtest_init(MACHINE);
    uint32_t b = LB_DMPAC;

    for (size_t i = 0; i < ARRAY_SIZE(sigs); i++) {
        g_assert_cmphex(qtest_readl(q, CTRL_MMR0 + sigs[i].sig), ==,
                        sigs[i].misr);
    }
    lbist_run(q, b);
    qtest_writel(q, b + LB_STAT, 2u << 8);
    g_assert_cmphex(qtest_readl(q, b + LB_MISR), ==,
                    qtest_readl(q, CTRL_MMR0 + 0xc288));
    qtest_writel(q, CTRL_MMR0 + 0xc288, 0);
    g_assert_cmphex(qtest_readl(q, CTRL_MMR0 + 0xc288), ==, DMPAC_MISR);
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, CTRL_MMR0 + 0xc288), ==, DMPAC_MISR);
    qtest_quit(q);

    q = qtest_init(MACHINE ",efuse=DMPAC_LBIST_SIG=0x12345678");
    g_assert_cmphex(qtest_readl(q, CTRL_MMR0 + 0xc288), ==, 0x12345678);
    g_assert_cmphex(qtest_readl(q, CTRL_MMR0 + 0xc28c), ==, 0x5c43b468);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-lbist-sig/sig", test_sig);
    return g_test_run();
}
