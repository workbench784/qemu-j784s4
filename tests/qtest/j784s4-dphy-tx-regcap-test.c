/*
 * QTest j784s4-dphy-tx-regcap-test, generated
 * from TI's register workbook J784S4_Registers_Public_20250808,
 * module 99_DPHY_TX0, instance DPHY_TX0,DPHY_TX1: register capture layer 1.
 * Per register: /reset reads the workbook reset (field
 * resets; X resets left out); /access writes all ones, then zeros, and reads
 * R/NONE fields kept, R/W fields stored, W fields 0, W1TS fields set, W1TC
 * fields cleared. 0 registers with function of their own (their own
 * qtests show it) get the reset check only; 2 leave bits the model
 * computes (HW-VERIFY in the model) out of the reset check. Do not edit: regenerate.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

typedef struct {
    uint64_t addr;
    uint32_t reset, rmask, rw, wo, w1s, w1c, care;
    bool write;
    const char *name;
} Reg;

static const Reg regs[] = {
    { 0x0004480020ULL, 0x00000028, 0xffffffff, 0x000007ff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_CMN0_CMN_DIG_TBIT2" },
    { 0x0004480040ULL, 0x00800000, 0xffffffff, 0x0fffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_CMN0_CMN_DIG_TBIT10" },
    { 0x000448004cULL, 0x00000000, 0xffffffff, 0xfffffc00, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_CMN0_CMN_DIG_TBIT13" },
    { 0x0004480050ULL, 0x00000000, 0xffffffff, 0x00001fff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_CMN0_CMN_DIG_TBIT14" },
    { 0x0004480154ULL, 0x00000000, 0xffffffff, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_CLK0_TX_DIG_TBIT14" },
    { 0x000448026cULL, 0x00000000, 0xffffffff, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_DL0_TX_DIG_TBIT20" },
    { 0x000448036cULL, 0x00000000, 0xffffffff, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_DL1_TX_DIG_TBIT20" },
    { 0x000448046cULL, 0x00000000, 0xffffffff, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_DL2_TX_DIG_TBIT20" },
    { 0x000448056cULL, 0x00000000, 0xffffffff, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_DL3_TX_DIG_TBIT20" },
    { 0x0004480b00ULL, 0x00000000, 0xffffffff, 0x000003ff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_PCS_TX_DIG_TBIT0" },
    { 0x0004480b04ULL, 0x00000000, 0xffffffff, 0x000001ff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_PCS_TX_DIG_TBIT1" },
    { 0x0004480f00ULL, 0x69923801, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_WIZ_CONFIG_MOD_VER" },
    { 0x0004480f04ULL, 0x10ff0101, 0xffffffff, 0x73ff3f1f, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_WIZ_CONFIG_PLL_CTRL" },
    { 0x0004480f08ULL, 0x00000000, 0xfffffff9, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_WIZ_CONFIG_STATUS" },
    { 0x0004480f0cULL, 0x00000000, 0xffffffff, 0x80000000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_WIZ_CONFIG_RST_CTRL" },
    { 0x0004480f10ULL, 0x00000001, 0xffffffff, 0x000000ff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_WIZ_CONFIG_PSM_FREQ" },
    { 0x0004480f14ULL, 0x00000001, 0xffffffff, 0x80000007, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_WIZ_CONFIG_IPCONFIG" },
    { 0x0004480ff8ULL, 0x00000000, 0xffffffff, 0x000000ff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_WIZ_CONFIG_PLLRES" },
    { 0x0004480ffcULL, 0x00000000, 0xffffffff, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_WIZ_CONFIG_DIAG_TEST" },
    { 0x0004481020ULL, 0x00000028, 0xffffffff, 0x000007ff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_CMN0_CMN_DIG_TBIT2" },
    { 0x0004481040ULL, 0x00800000, 0xffffffff, 0x0fffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_CMN0_CMN_DIG_TBIT10" },
    { 0x000448104cULL, 0x00000000, 0xffffffff, 0xfffffc00, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_CMN0_CMN_DIG_TBIT13" },
    { 0x0004481050ULL, 0x00000000, 0xffffffff, 0x00001fff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_CMN0_CMN_DIG_TBIT14" },
    { 0x0004481154ULL, 0x00000000, 0xffffffff, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_CLK0_TX_DIG_TBIT14" },
    { 0x000448126cULL, 0x00000000, 0xffffffff, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_DL0_TX_DIG_TBIT20" },
    { 0x000448136cULL, 0x00000000, 0xffffffff, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_DL1_TX_DIG_TBIT20" },
    { 0x000448146cULL, 0x00000000, 0xffffffff, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_DL2_TX_DIG_TBIT20" },
    { 0x000448156cULL, 0x00000000, 0xffffffff, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_DL3_TX_DIG_TBIT20" },
    { 0x0004481b00ULL, 0x00000000, 0xffffffff, 0x000003ff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_PCS_TX_DIG_TBIT0" },
    { 0x0004481b04ULL, 0x00000000, 0xffffffff, 0x000001ff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_DPHYTX_PCS_TX_DIG_TBIT1" },
    { 0x0004481f00ULL, 0x69923801, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_WIZ_CONFIG_MOD_VER" },
    { 0x0004481f04ULL, 0x10ff0101, 0xffffffff, 0x73ff3f1f, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_WIZ_CONFIG_PLL_CTRL" },
    { 0x0004481f08ULL, 0x00000000, 0xfffffff9, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_WIZ_CONFIG_STATUS" },
    { 0x0004481f0cULL, 0x00000000, 0xffffffff, 0x80000000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_WIZ_CONFIG_RST_CTRL" },
    { 0x0004481f10ULL, 0x00000001, 0xffffffff, 0x000000ff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_WIZ_CONFIG_PSM_FREQ" },
    { 0x0004481f14ULL, 0x00000001, 0xffffffff, 0x80000007, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_WIZ_CONFIG_IPCONFIG" },
    { 0x0004481ff8ULL, 0x00000000, 0xffffffff, 0x000000ff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_WIZ_CONFIG_PLLRES" },
    { 0x0004481ffcULL, 0x00000000, 0xffffffff, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DPHY_TX_WIZ_CONFIG_DIAG_TEST" },
};

static void test_reset(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    unsigned bad = 0;

    for (size_t k = 0; k < ARRAY_SIZE(regs); k++) {
        const Reg *r = &regs[k];
        uint32_t v = qtest_readl(qts, r->addr);

        if ((v ^ r->reset) & r->rmask) {
            g_test_message("%s 0x%" PRIx64 ": 0x%08x, reset 0x%08x "
                           "(mask 0x%08x)", r->name, r->addr, v, r->reset,
                           r->rmask);
            bad++;
        }
    }
    g_assert_cmpuint(bad, ==, 0);
    qtest_quit(qts);
}

static unsigned check(QTestState *qts, const Reg *r, uint32_t val)
{
    uint32_t old = qtest_readl(qts, r->addr), exp, v;

    qtest_writel(qts, r->addr, val);
    v = qtest_readl(qts, r->addr);
    exp = ((old & ~r->rw & ~r->wo) | (val & r->rw) | (val & r->w1s)) &
          ~(val & r->w1c);
    if ((v ^ exp) & r->care) {
        g_test_message("%s 0x%" PRIx64 ": wrote 0x%08x over 0x%08x, read "
                       "0x%08x, expected 0x%08x (mask 0x%08x)", r->name,
                       r->addr, val, old, v, exp, r->care);
        return 1;
    }
    return 0;
}

static void test_access(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    unsigned bad = 0, n = 0;

    for (size_t k = 0; k < ARRAY_SIZE(regs); k++) {
        const Reg *r = &regs[k];

        if (!r->write) {
            continue;
        }
        bad += check(qts, r, 0xffffffffu);
        bad += check(qts, r, 0);
        n++;
    }
    g_test_message("%u registers written", n);
    g_assert_cmpuint(bad, ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("j784s4-dphy-tx-regcap/reset", test_reset);
    qtest_add_func("j784s4-dphy-tx-regcap/access", test_access);
    return g_test_run();
}
