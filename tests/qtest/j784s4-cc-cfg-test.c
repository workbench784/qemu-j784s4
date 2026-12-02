/*
 * QTest for the J784S4 compute cluster's control registers that have no
 * function the machine can show (TRM SPRUJ52E 6.1, 8.1):
 * - COMPUTE_CLUSTER_CFG_WRAP_0_CC (workbook sheet 57, 0x4D21000000):
 *   ARM_0/1_REV read-only 60020000h, ARM_0/1_PBIST_BISOR_CNTRL (bits 1:0,
 *   the A72 PBISTs' self-repair overrides) and CC_CNTRL (DRU ctset debug
 *   event selects 23:16 and 1:0, C71x debug clock overrides 11:8): the
 *   sheet's resets, R/W within the fields, reserved bits 0, the resets
 *   again after a system reset;
 * - the L3 cache and scrub controls of MSMC_CFGS0 (0x6E000000) and
 *   MSMC2_CFGS0 (0x6C800000) (sheet 59): SMEDCC, DBGTAGCTL, DBGTAGVIEW
 *   (read-only), RT_WAY_SELECT, NRT_WAY_SELECT, 64-bit registers: the
 *   same, and the MSMC SRAM keeps working whatever they hold (the model
 *   has no L3 cache and no scrub engine).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define CC_CFG          0x4d21000000ull
#define MSMC_CFG        0x6e000000ull
#define MSMC2_CFG       0x6c800000ull
#define MSMC_SRAM       0x70000000ull

static const struct { uint32_t off, reset, mask; } cc_regs[] = {
    { 0x000, 0x60020000, 0 },           /* CC_ARM_0_REV */
    { 0x004, 0x60020000, 0 },           /* CC_ARM_1_REV */
    { 0x100, 0, 0x3 },                  /* CC_ARM_0_PBIST_BISOR_CNTRL */
    { 0x104, 0, 0x3 },                  /* CC_ARM_1_PBIST_BISOR_CNTRL */
    { 0x200, 0, 0x00ff0f03 },           /* CC_CC_CNTRL */
};

static const struct { uint32_t off; uint64_t reset, mask; } msmc_regs[] = {
    { 0x3080, 0x80000000ull, 0x800000ffull },       /* SMEDCC */
    { 0x7000, 0, 0x10f3fff001full },                /* DBGTAGCTL */
    { 0x7080, 0, 0 },                               /* DBGTAGVIEW */
    { 0x8000, 0x303, 0x0f0f3333 },                  /* RT_WAY_SELECT */
    { 0x8008, 0x303, 0x0f0f3333 },                  /* NRT_WAY_SELECT */
};

static void cc_check(QTestState *q, int how)
{
    for (int k = 0; k < ARRAY_SIZE(cc_regs); k++) {
        uint32_t ro = cc_regs[k].reset & ~cc_regs[k].mask;
        uint32_t want = how < 0 ? cc_regs[k].reset :
                        how ? ro | cc_regs[k].mask : ro;

        g_assert_cmphex(qtest_readl(q, CC_CFG + cc_regs[k].off), ==, want);
    }
}

static void cc_fill(QTestState *q, uint32_t v)
{
    for (int k = 0; k < ARRAY_SIZE(cc_regs); k++) {
        qtest_writel(q, CC_CFG + cc_regs[k].off, v);
    }
}

static void test_cc(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    cc_check(q, -1);
    cc_fill(q, ~0u);
    cc_check(q, 1);
    cc_fill(q, 0);
    cc_check(q, 0);
    cc_fill(q, ~0u);
    /* an offset with no register: reads 0 */
    g_assert_cmphex(qtest_readl(q, CC_CFG + 0x300), ==, 0);
    qtest_system_reset(q);
    cc_check(q, -1);
    qtest_quit(q);
}

static void msmc_check(QTestState *q, uint64_t base, int how)
{
    for (int k = 0; k < ARRAY_SIZE(msmc_regs); k++) {
        uint64_t ro = msmc_regs[k].reset & ~msmc_regs[k].mask;
        uint64_t want = how < 0 ? msmc_regs[k].reset :
                        how ? ro | msmc_regs[k].mask : ro;

        g_assert_cmphex(qtest_readq(q, base + msmc_regs[k].off), ==, want);
    }
}

static void msmc_fill(QTestState *q, uint64_t base, uint64_t v)
{
    for (int k = 0; k < ARRAY_SIZE(msmc_regs); k++) {
        qtest_writeq(q, base + msmc_regs[k].off, v);
    }
}

static void test_msmc_cache_ctrls(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    const uint64_t inst[] = { MSMC_CFG, MSMC2_CFG };

    for (int i = 0; i < ARRAY_SIZE(inst); i++) {
        msmc_check(q, inst[i], -1);
        msmc_fill(q, inst[i], ~0ull);
        msmc_check(q, inst[i], 1);
        /* the SRAM with all ways deselected and the scrub engine on */
        qtest_writel(q, MSMC_SRAM + 0x100 * i, 0x5a5a0000 + i);
        g_assert_cmphex(qtest_readl(q, MSMC_SRAM + 0x100 * i), ==,
                        0x5a5a0000 + i);
        /* 32-bit accesses act on either half */
        qtest_writel(q, inst[i] + 0x8004, 0);
        g_assert_cmphex(qtest_readq(q, inst[i] + 0x8000), ==, 0x0f0f3333);
        qtest_writel(q, inst[i] + 0x8000, 0x12345678);
        g_assert_cmphex(qtest_readq(q, inst[i] + 0x8000), ==,
                        0x12345678 & 0x0f0f3333);
        msmc_fill(q, inst[i], 0);
        msmc_check(q, inst[i], 0);
        g_assert_cmphex(qtest_readl(q, MSMC_SRAM + 0x100 * i), ==,
                        0x5a5a0000 + i);
        msmc_fill(q, inst[i], ~0ull);
    }
    qtest_system_reset(q);
    for (int i = 0; i < ARRAY_SIZE(inst); i++) {
        msmc_check(q, inst[i], -1);
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/cc-cfg/cc", test_cc);
    qtest_add_func("/j784s4/cc-cfg/msmc-cache-ctrls", test_msmc_cache_ctrls);
    return g_test_run();
}
