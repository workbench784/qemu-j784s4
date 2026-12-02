/*
 * QTest j784s4-dphy-rx-regcap-test, generated
 * from TI's register workbook J784S4_Registers_Public_20250808,
 * module 98_DPHY_RX0, instance DPHY_RX0,DPHY_RX1,DPHY_RX2: register capture layer 1.
 * Per register: /reset reads the workbook reset (field
 * resets; X resets left out); /access writes all ones, then zeros, and reads
 * R/NONE fields kept, R/W fields stored, W fields 0, W1TS fields set, W1TC
 * fields cleared. 0 registers with function of their own (their own
 * qtests show it) get the reset check only. Do not edit: regenerate.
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
    { 0x0004580020ULL, 0x00000028, 0xffffffff, 0x000007ff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_CMN0_CMN_DIG_TBIT2" },
    { 0x0004580040ULL, 0x00800000, 0xffffffff, 0x0fffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_CMN0_CMN_DIG_TBIT10" },
    { 0x000458004cULL, 0x00000000, 0xffffffff, 0xfffffc00, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_CMN0_CMN_DIG_TBIT13" },
    { 0x0004580050ULL, 0x00000000, 0xffffffff, 0x00001fff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_CMN0_CMN_DIG_TBIT14" },
    { 0x0004580b00ULL, 0x00000000, 0xffffffff, 0x000003ff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_PCS_TX_DIG_TBIT0" },
    { 0x0004580b04ULL, 0x00000000, 0xffffffff, 0x000001ff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_PCS_TX_DIG_TBIT1" },
    { 0x0004580b08ULL, 0x22222222, 0xffffffff, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_PCS_TX_DIG_TBIT2" },
    { 0x0004580b0cULL, 0x00000222, 0xffffffff, 0x00000fff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_PCS_TX_DIG_TBIT3" },
    { 0x0004581000ULL, 0x00000000, 0xffffffff, 0x05ff0fff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_WRAP_REGS_LANE" },
    { 0x0004590020ULL, 0x00000028, 0xffffffff, 0x000007ff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_CMN0_CMN_DIG_TBIT2" },
    { 0x0004590040ULL, 0x00800000, 0xffffffff, 0x0fffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_CMN0_CMN_DIG_TBIT10" },
    { 0x000459004cULL, 0x00000000, 0xffffffff, 0xfffffc00, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_CMN0_CMN_DIG_TBIT13" },
    { 0x0004590050ULL, 0x00000000, 0xffffffff, 0x00001fff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_CMN0_CMN_DIG_TBIT14" },
    { 0x0004590b00ULL, 0x00000000, 0xffffffff, 0x000003ff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_PCS_TX_DIG_TBIT0" },
    { 0x0004590b04ULL, 0x00000000, 0xffffffff, 0x000001ff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_PCS_TX_DIG_TBIT1" },
    { 0x0004590b08ULL, 0x22222222, 0xffffffff, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_PCS_TX_DIG_TBIT2" },
    { 0x0004590b0cULL, 0x00000222, 0xffffffff, 0x00000fff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_PCS_TX_DIG_TBIT3" },
    { 0x0004591000ULL, 0x00000000, 0xffffffff, 0x05ff0fff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_WRAP_REGS_LANE" },
    { 0x00045a0020ULL, 0x00000028, 0xffffffff, 0x000007ff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_CMN0_CMN_DIG_TBIT2" },
    { 0x00045a0040ULL, 0x00800000, 0xffffffff, 0x0fffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_CMN0_CMN_DIG_TBIT10" },
    { 0x00045a004cULL, 0x00000000, 0xffffffff, 0xfffffc00, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_CMN0_CMN_DIG_TBIT13" },
    { 0x00045a0050ULL, 0x00000000, 0xffffffff, 0x00001fff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_CMN0_CMN_DIG_TBIT14" },
    { 0x00045a0b00ULL, 0x00000000, 0xffffffff, 0x000003ff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_PCS_TX_DIG_TBIT0" },
    { 0x00045a0b04ULL, 0x00000000, 0xffffffff, 0x000001ff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_PCS_TX_DIG_TBIT1" },
    { 0x00045a0b08ULL, 0x22222222, 0xffffffff, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_PCS_TX_DIG_TBIT2" },
    { 0x00045a0b0cULL, 0x00000222, 0xffffffff, 0x00000fff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_RX_PCS_TX_DIG_TBIT3" },
    { 0x00045a1000ULL, 0x00000000, 0xffffffff, 0x05ff0fff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "K3_DPHY_WRAP_REGS_LANE" },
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
    qtest_add_func("j784s4-dphy-rx-regcap/reset", test_reset);
    qtest_add_func("j784s4-dphy-rx-regcap/access", test_access);
    return g_test_run();
}
