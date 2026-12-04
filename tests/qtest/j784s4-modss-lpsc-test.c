/*
 * QTest: MAIN NAVSS0's MODSS, VirtSS and NBSS are reset by their LPSC
 *
 * TRM SPRUJ52E 5.3.2 Table 5-28: MAIN PSC0 LPSC 0 (LPSC_main_alwayson,
 * Table 5-11) gives the module reset of MAIN NAVSS: its MODSS (the timer
 * managers, the CPTS, the MODSS INTAs), its VirtSS (the PVUs) and its NBSS
 * (10.2.1.1). A GO into Disable (module reset released) keeps their
 * registers; a GO into SwRstDisable (module reset asserted) returns them
 * to their reset values.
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

static const struct {
    const char *what;
    uint32_t addr;
    uint32_t val;
} regs[] = {
    { "TIMERMGR0 SETUP_0_0",        0x32200000, 100 },
    { "TIMERMGR1 SETUP_0_0",        0x32240000, 200 },
    { "CPTS0 INT_ENABLE",           0x310d0028, 1 },
    { "MODSS_INTA0 VINT0 ENABLE",   0x33c00000, 1 },
    { "MODSS_INTA1 VINT0 ENABLE",   0x33c40000, 1 },
    { "PVU0 DESTINATION_ID",        0x30f80104, 0x5a },
    { "PVU1 DESTINATION_ID",        0x30f81104, 0x5a },
    { "NB1 THREADMAP",              0x03703010, 3 },
};

static void lpsc0_go(QTestState *qts, uint32_t next)
{
    qtest_writel(qts, PSC_MDCTL0, next);
    qtest_writel(qts, PSC_PTCMD, 1);        /* GO, power domain 0 */
    g_assert_cmphex(qtest_readl(qts, PSC_MDSTAT0) & 0x1f, ==, next);
}

static QTestState *setup(void)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off "
                                 "-machine j784s4-evm,ctrlmmr-lock=off");

    for (size_t i = 0; i < ARRAY_SIZE(regs); i++) {
        g_test_message("%s", regs[i].what);
        g_assert_cmphex(qtest_readl(qts, regs[i].addr), ==, 0);
        qtest_writel(qts, regs[i].addr, regs[i].val);
        g_assert_cmphex(qtest_readl(qts, regs[i].addr), ==, regs[i].val);
    }
    return qts;
}

static void check_all(QTestState *qts, bool kept)
{
    for (size_t i = 0; i < ARRAY_SIZE(regs); i++) {
        g_test_message("%s", regs[i].what);
        g_assert_cmphex(qtest_readl(qts, regs[i].addr), ==,
                        kept ? regs[i].val : 0);
    }
}

static void test_lpsc_off_resets(void)
{
    QTestState *qts = setup();

    g_assert_cmphex(qtest_readl(qts, PSC_MDSTAT0) & 0x1f, ==, 3);
    /* Disable: clock off, module reset released: the registers stay */
    lpsc0_go(qts, 2);
    check_all(qts, true);

    /* SwRstDisable, then Enable: the module reset cleared them */
    lpsc0_go(qts, 0);
    lpsc0_go(qts, 3);
    check_all(qts, false);

    /* the blocks take writes again after the reset */
    qtest_writel(qts, regs[0].addr, regs[0].val);
    g_assert_cmphex(qtest_readl(qts, regs[0].addr), ==, regs[0].val);
    qtest_quit(qts);
}

/* A GO that leaves LPSC 0 in Enable is no module reset */
static void test_lpsc_enable_go_keeps(void)
{
    QTestState *qts = setup();

    lpsc0_go(qts, 3);
    check_all(qts, true);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-modss-lpsc/off-resets", test_lpsc_off_resets);
    qtest_add_func("/j784s4-modss-lpsc/enable-go-keeps",
                   test_lpsc_enable_go_keeps);
    return g_test_run();
}
