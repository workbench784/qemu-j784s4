/*
 * QTest: J784S4 module integration (TRM SPRUJ52E 5.5), rows of
 * TRM 5.5: s5b-13, MCU_I3C0/1
 * resets (TRM 5.5.20.2 points to 5.3.2): WKUP_PSC0 LPSC 13 / 14
 * (LPSC_MCU_I3C_0 / _1, TRM 5.2.2 Table 5-13, PD 0 GP_CORE_CTL_wkup) in
 * SwRstDisable resets the controller's interrupt block; Disable does not.
 * The GPU's module reset (s5b-7) is /j784s4-gpu/module-reset.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Register offsets from workbook J784S4_Registers_Public_20250808 sheet
 * 132 (MCU_I3C0 core 0x40B88000, MCU_I3C1 0x40B98000; MST_IER 0x20 write 1
 * enables, MST_IDR 0x24 write 1 disables, MST_IMR 0x28 reads the enables;
 * SLV_IER/IDR/IMR at 0x40/0x44/0x48).
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define WKUP_PSC        0x42000000ULL
#define PSC_PTCMD       (WKUP_PSC + 0x120)
#define PSC_MDSTAT(m)   (WKUP_PSC + 0x800 + 4 * (m))
#define PSC_MDCTL(m)    (WKUP_PSC + 0xa00 + 4 * (m))

#define ST_SWRSTDISABLE 0
#define ST_DISABLE      2
#define ST_ENABLE       3

#define MST_IER         0x20
#define MST_IDR         0x24
#define MST_IMR         0x28
#define SLV_IER         0x40
#define SLV_IDR         0x44
#define SLV_IMR         0x48

static const struct {
    uint64_t core;
    int lpsc;
} i3c[] = {
    { 0x40b88000ULL, 13 },
    { 0x40b98000ULL, 14 },
};

static void lpsc_set(QTestState *qts, int lpsc, uint32_t next)
{
    uint32_t v = qtest_readl(qts, PSC_MDCTL(lpsc));

    qtest_writel(qts, PSC_MDCTL(lpsc), (v & ~0x1fu) | next);
    qtest_writel(qts, PSC_PTCMD, 1);                    /* GO0 */
    g_assert_cmphex(qtest_readl(qts, PSC_MDSTAT(lpsc)) & 0x1f, ==, next);
}

static void i3c_arm(QTestState *qts, int n, uint32_t mst, uint32_t slv)
{
    qtest_writel(qts, i3c[n].core + MST_IER, mst);
    qtest_writel(qts, i3c[n].core + SLV_IER, slv);
    g_assert_cmphex(qtest_readl(qts, i3c[n].core + MST_IMR), ==, mst);
    g_assert_cmphex(qtest_readl(qts, i3c[n].core + SLV_IMR), ==, slv);
}

/*
 * /j784s4-trm-5.5-integration-b/i3c-module-reset: each LPSC resets its own I3C's
 * enables; the other instance keeps its own.
 */
static void test_i3c_module_reset(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int n = 0; n < 2; n++) {
        int other = !n;

        lpsc_set(qts, i3c[0].lpsc, ST_ENABLE);
        lpsc_set(qts, i3c[1].lpsc, ST_ENABLE);
        i3c_arm(qts, n, 0x00000021, 0x00000003);
        i3c_arm(qts, other, 0x00004000, 0x00200000);
        lpsc_set(qts, i3c[n].lpsc, ST_DISABLE);         /* no reset */
        g_assert_cmphex(qtest_readl(qts, i3c[n].core + MST_IMR), ==, 0x21);
        lpsc_set(qts, i3c[n].lpsc, ST_SWRSTDISABLE);    /* module reset */
        g_assert_cmphex(qtest_readl(qts, i3c[n].core + MST_IMR), ==, 0);
        g_assert_cmphex(qtest_readl(qts, i3c[n].core + SLV_IMR), ==, 0);
        g_assert_cmphex(qtest_readl(qts, i3c[other].core + MST_IMR), ==,
                        0x4000);
        g_assert_cmphex(qtest_readl(qts, i3c[other].core + SLV_IMR), ==,
                        0x200000);
        lpsc_set(qts, i3c[n].lpsc, ST_ENABLE);
        i3c_arm(qts, n, 0x00000001, 0);                 /* works again */
        /* clear both for the next round */
        qtest_writel(qts, i3c[n].core + MST_IDR, 0xffffffff);
        qtest_writel(qts, i3c[other].core + MST_IDR, 0xffffffff);
        qtest_writel(qts, i3c[other].core + SLV_IDR, 0xffffffff);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-trm-5.5-integration-b/i3c-module-reset",
                   test_i3c_module_reset);
    return g_test_run();
}
