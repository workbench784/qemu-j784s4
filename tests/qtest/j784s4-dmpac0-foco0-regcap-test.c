/*
 * QTest j784s4-dmpac0-foco0-regcap-test, generated
 * from TI's register workbook J784S4_Registers_Public_20250808,
 * module 89_DMPAC0_FOCO_0, instance DMPAC0_FOCO_0: register capture layer 1.
 * Per register: /reset reads the workbook reset (field
 * resets; X resets left out); /access writes all ones, then zeros, and reads
 * R/NONE fields kept, R/W fields stored, W fields 0, W1TS fields set, W1TC
 * fields cleared. 11 registers with function of their own (their own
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
    { 0x000f424000ULL, 0xffff0000, 0xffffffff, 0xfffff1f1, 0x00000000, 0x00000000, 0x00000000, 0xfffff1f1, false, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_DMPAC_FOCO_CORE_FOCO_REGS_CFG_IP_MMRS_FOCO_CTRL_CH_CTRL_j" },
    { 0x000f424004ULL, 0x00000000, 0xffffffff, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_DMPAC_FOCO_CORE_FOCO_REGS_CFG_IP_MMRS_FOCO_CTRL_CH_COUNT_j" },
    { 0x000f424200ULL, 0x06430121, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_VPAC_FOCO_LSE_CFG_VP_STATUS_PARAM" },
    { 0x000f424204ULL, 0x00000000, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0x00007f1f, 0xffffffff, false, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_VPAC_FOCO_LSE_CFG_VP_STATUS_ERROR" },
    { 0x000f424208ULL, 0x00000000, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_VPAC_FOCO_LSE_CFG_VP_STATUS_IDLE_MODE" },
    { 0x000f42420cULL, 0x00000000, 0xffffffff, 0x00000110, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_VPAC_FOCO_LSE_CFG_VP_CFG_LSE" },
    { 0x000f424210ULL, 0x00000000, 0xffffffff, 0x0000009f, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_VPAC_FOCO_LSE_CFG_VP_SRC_CFG" },
    { 0x000f424218ULL, 0x00000000, 0xffffffff, 0x1fff1fff, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_VPAC_FOCO_LSE_CFG_VP_SRC_FRAME_SIZE" },
    { 0x000f42421cULL, 0x00000000, 0xffffffff, 0x01ffffc0, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_VPAC_FOCO_LSE_CFG_VP_SRC_BUF_ATTR" },
    { 0x000f424220ULL, 0x00000000, 0xffffffff, 0x80ffffc0, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_VPAC_FOCO_LSE_CFG_VP_SRC_BUF_BA_j" },
    { 0x000f424250ULL, 0x00000000, 0xffffffff, 0x3000001f, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_VPAC_FOCO_LSE_CFG_VP_DST_BUF_CFG_j" },
    { 0x000f424254ULL, 0x00000000, 0xffffffff, 0x01ffffc0, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_VPAC_FOCO_LSE_CFG_VP_DST_BUF_ATTR0_j" },
    { 0x000f42425cULL, 0x00000000, 0xffffffff, 0x80ffffc0, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, false, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_VPAC_FOCO_LSE_CFG_VP_DST_BUF_BA_j" },
    { 0x000f424390ULL, 0x00000000, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_VPAC_FOCO_LSE_CFG_VP_PSA_SIGNATURE_0" },
    { 0x000f424394ULL, 0x00000000, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_VPAC_FOCO_LSE_CFG_VP_PSA_SIGNATURE_1" },
    { 0x000f424398ULL, 0x00000000, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_VPAC_FOCO_LSE_CFG_VP_PSA_SIGNATURE_2" },
    { 0x000f42439cULL, 0x00000000, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_VPAC_FOCO_LSE_CFG_VP_PSA_SIGNATURE_3" },
    { 0x000f424430ULL, 0x00000000, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_VPAC_FOCO_LSE_CFG_VP_DBG_0" },
    { 0x000f424434ULL, 0x00000000, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_VPAC_FOCO_LSE_CFG_VP_DBG_1" },
    { 0x000f424438ULL, 0x00000000, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_VPAC_FOCO_LSE_CFG_VP_DBG_2" },
    { 0x000f42443cULL, 0x00000000, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_VPAC_FOCO_LSE_CFG_VP_DBG_3" },
    { 0x000f424440ULL, 0x00000000, 0xffffffff, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0xffffffff, true, "DMPAC_FOCO_0_DMPAC_FOCO_0_CFG_SLV_VPAC_FOCO_LSE_CFG_VP_DBG_4" },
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
    qtest_add_func("j784s4-dmpac0-foco0-regcap/reset", test_reset);
    qtest_add_func("j784s4-dmpac0-foco0-regcap/access", test_access);
    return g_test_run();
}
