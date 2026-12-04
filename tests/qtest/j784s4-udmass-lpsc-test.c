/*
 * QTest: MAIN NAVSS0's UDMASS is reset by its LPSC
 *
 * TRM SPRUJ52E 5.3.2 Table 5-28: MAIN PSC0 LPSC 0 (LPSC_main_alwayson,
 * Table 5-11) gives the module reset of MAIN NAVSS, its UDMASS (the main
 * UDMA, the ring accelerator, the INTA) among them. A GO into Disable
 * (module reset released) keeps their registers; a GO into SwRstDisable
 * (module reset asserted) returns them to their reset values.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define PSC0                0x00400000
#define PSC_PTCMD           (PSC0 + 0x120)
#define PSC_MDSTAT0         (PSC0 + 0x800)
#define PSC_MDCTL0          (PSC0 + 0xa00)
#define RA_CFG              0x31080000      /* NAVSS0 RINGACC0 CFG */
#define RING_BA_LO(n)       (RA_CFG + 0x100 * (n) + 0x40)
#define UDMA_GCFG           0x31150000      /* NAVSS0 UDMAP0 GCFG */
#define UDMA_UTC_CTRL       (UDMA_GCFG + 0x1c)

static void lpsc0_go(QTestState *qts, uint32_t next)
{
    qtest_writel(qts, PSC_MDCTL0, next);
    qtest_writel(qts, PSC_PTCMD, 1);        /* GO, power domain 0 */
    g_assert_cmphex(qtest_readl(qts, PSC_MDSTAT0) & 0x1f, ==, next);
}

static void test_lpsc_off_resets(void)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off "
                                 "-machine j784s4-evm,ctrlmmr-lock=off");

    g_assert_cmphex(qtest_readl(qts, PSC_MDSTAT0) & 0x1f, ==, 3);
    qtest_writel(qts, RING_BA_LO(10), 0x80001000);
    qtest_writel(qts, UDMA_UTC_CTRL, 0xc800);
    g_assert_cmphex(qtest_readl(qts, RING_BA_LO(10)), ==, 0x80001000);
    g_assert_cmphex(qtest_readl(qts, UDMA_UTC_CTRL), ==, 0xc800);

    /* Disable: clock off, module reset released: the registers stay */
    lpsc0_go(qts, 2);
    g_assert_cmphex(qtest_readl(qts, RING_BA_LO(10)), ==, 0x80001000);
    g_assert_cmphex(qtest_readl(qts, UDMA_UTC_CTRL), ==, 0xc800);

    /* SwRstDisable, then Enable: the module reset cleared both */
    lpsc0_go(qts, 0);
    lpsc0_go(qts, 3);
    g_assert_cmphex(qtest_readl(qts, RING_BA_LO(10)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, UDMA_UTC_CTRL), ==, 0);

    /* the blocks take writes again after the reset */
    qtest_writel(qts, RING_BA_LO(10), 0x80002000);
    g_assert_cmphex(qtest_readl(qts, RING_BA_LO(10)), ==, 0x80002000);
    qtest_quit(qts);
}

/* A GO that leaves LPSC 0 in Enable is no module reset */
static void test_lpsc_enable_go_keeps(void)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off "
                                 "-machine j784s4-evm,ctrlmmr-lock=off");

    qtest_writel(qts, RING_BA_LO(10), 0x80001000);
    lpsc0_go(qts, 3);
    g_assert_cmphex(qtest_readl(qts, RING_BA_LO(10)), ==, 0x80001000);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-udmass-lpsc/off-resets", test_lpsc_off_resets);
    qtest_add_func("/j784s4-udmass-lpsc/enable-go-keeps",
                   test_lpsc_enable_go_keeps);
    return g_test_run();
}
