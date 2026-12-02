/*
 * QTest j784s4-dmpac0-regcap-test, generated
 * from TI's register workbook J784S4_Registers_Public_20250808,
 * module 84_DMPAC0, instance DMPAC0: register capture layer 1.
 * Per register: /reset reads the workbook reset (field
 * resets; X resets left out); /access writes all ones, then zeros, and reads
 * R/NONE fields kept, R/W fields stored, W fields 0, W1TS fields set, W1TC
 * fields cleared. 30 registers with function of their own (their own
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
    { 0x000f400000ULL, 0x64801100, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DMPAC_DMPAC_REGS_DMPAC_REGS_CFG_IP_MMRS_PID" },
    { 0x000f400018ULL, 0x00000000, 0xffffffff, 0x00000007, 0x00000000, 0x00000000, 0x00000000, 0x00000007, true, "DMPAC_DMPAC_REGS_DMPAC_REGS_CFG_IP_MMRS_ENABLE" },
    { 0x000f40001cULL, 0x00000000, 0xffffffff, 0x00000001, 0x00000000, 0x00000000, 0x00000000, 0x00000001, true, "DMPAC_DMPAC_REGS_DMPAC_REGS_CFG_IP_MMRS_CG_ENABLE_OVERRIDE" },
    { 0x0045859000ULL, 0x0000d000, 0xffffffff, 0x0f3fff2f, 0x00000000, 0x00000010, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_SDE_MST_ISC_REGION_0_CONTROL" },
    { 0x0045859010ULL, 0x00000000, 0xffffffff, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_SDE_MST_ISC_REGION_0_START_ADDRESS_L" },
    { 0x0045859014ULL, 0x00000000, 0xffffffff, 0x0000ffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_SDE_MST_ISC_REGION_0_START_ADDRESS_H" },
    { 0x0045859018ULL, 0x00000fff, 0xffffffff, 0xfffff000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_SDE_MST_ISC_REGION_0_END_ADDRESS_L" },
    { 0x004585901cULL, 0x00000000, 0xffffffff, 0x0000ffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_SDE_MST_ISC_REGION_0_END_ADDRESS_H" },
    { 0x0045859020ULL, 0x0000d04a, 0xffffffff, 0x0f3fff00, 0x00000000, 0x00000010, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_SDE_MST_ISC_REGION_DEF_CONTROL" },
    { 0x0045859400ULL, 0x0000d100, 0xffffffff, 0x0f3fff2f, 0x00000000, 0x00000010, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_DOF_RD_MST_ISC_REGION_0_CONTROL" },
    { 0x0045859410ULL, 0x00000000, 0xffffffff, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_DOF_RD_MST_ISC_REGION_0_START_ADDRESS_L" },
    { 0x0045859414ULL, 0x00000000, 0xffffffff, 0x0000ffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_DOF_RD_MST_ISC_REGION_0_START_ADDRESS_H" },
    { 0x0045859418ULL, 0x00000fff, 0xffffffff, 0xfffff000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_DOF_RD_MST_ISC_REGION_0_END_ADDRESS_L" },
    { 0x004585941cULL, 0x00000000, 0xffffffff, 0x0000ffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_DOF_RD_MST_ISC_REGION_0_END_ADDRESS_H" },
    { 0x0045859420ULL, 0x0000d14a, 0xffffffff, 0x0f3fff00, 0x00000000, 0x00000010, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_DOF_RD_MST_ISC_REGION_DEF_CONTROL" },
    { 0x0045859800ULL, 0x0000d200, 0xffffffff, 0x0f3fff2f, 0x00000000, 0x00000010, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_DOF_MST_ISC_REGION_0_CONTROL" },
    { 0x0045859810ULL, 0x00000000, 0xffffffff, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_DOF_MST_ISC_REGION_0_START_ADDRESS_L" },
    { 0x0045859814ULL, 0x00000000, 0xffffffff, 0x0000ffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_DOF_MST_ISC_REGION_0_START_ADDRESS_H" },
    { 0x0045859818ULL, 0x00000fff, 0xffffffff, 0xfffff000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_DOF_MST_ISC_REGION_0_END_ADDRESS_L" },
    { 0x004585981cULL, 0x00000000, 0xffffffff, 0x0000ffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_DOF_MST_ISC_REGION_0_END_ADDRESS_H" },
    { 0x0045859820ULL, 0x0000d24a, 0xffffffff, 0x0f3fff00, 0x00000000, 0x00000010, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_DOF_MST_ISC_REGION_DEF_CONTROL" },
    { 0x0045859c00ULL, 0x0000d300, 0xffffffff, 0x0f3fff2f, 0x00000000, 0x00000010, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_FOCO_0_MST_ISC_REGION_0_CONTROL" },
    { 0x0045859c10ULL, 0x00000000, 0xffffffff, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_FOCO_0_MST_ISC_REGION_0_START_ADDRESS_L" },
    { 0x0045859c14ULL, 0x00000000, 0xffffffff, 0x0000ffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_FOCO_0_MST_ISC_REGION_0_START_ADDRESS_H" },
    { 0x0045859c18ULL, 0x00000fff, 0xffffffff, 0xfffff000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_FOCO_0_MST_ISC_REGION_0_END_ADDRESS_L" },
    { 0x0045859c1cULL, 0x00000000, 0xffffffff, 0x0000ffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_FOCO_0_MST_ISC_REGION_0_END_ADDRESS_H" },
    { 0x0045859c20ULL, 0x0000d34a, 0xffffffff, 0x0f3fff00, 0x00000000, 0x00000010, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_FOCO_0_MST_ISC_REGION_DEF_CONTROL" },
    { 0x004585a000ULL, 0x0000d400, 0xffffffff, 0x0f3fff2f, 0x00000000, 0x00000010, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_FOCO_1_MST_ISC_REGION_0_CONTROL" },
    { 0x004585a010ULL, 0x00000000, 0xffffffff, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_FOCO_1_MST_ISC_REGION_0_START_ADDRESS_L" },
    { 0x004585a014ULL, 0x00000000, 0xffffffff, 0x0000ffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_FOCO_1_MST_ISC_REGION_0_START_ADDRESS_H" },
    { 0x004585a018ULL, 0x00000fff, 0xffffffff, 0xfffff000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_FOCO_1_MST_ISC_REGION_0_END_ADDRESS_L" },
    { 0x004585a01cULL, 0x00000000, 0xffffffff, 0x0000ffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_FOCO_1_MST_ISC_REGION_0_END_ADDRESS_H" },
    { 0x004585a020ULL, 0x0000d44a, 0xffffffff, 0x0f3fff00, 0x00000000, 0x00000010, 0x00000000, 0xffffffff, false, "DMPAC_SL2_DMSC_ISC_FOCO_1_MST_ISC_REGION_DEF_CONTROL" },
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
    qtest_add_func("j784s4-dmpac0-regcap/reset", test_reset);
    qtest_add_func("j784s4-dmpac0-regcap/access", test_access);
    return g_test_run();
}
