/*
 * J784S4 NAVSS0_MODSS_CFG_0 behaviours (register
 * workbook J784S4_Registers_Public_20250808, sheet 185_NAVSS0_MODSS_CFG_0,
 * region MODSS_DMSC_QOS), the QoS half. Every field of the sheet's
 * MODSS_DMSC_QOS region
 * has reset source vd2gclk_mod_g_rst_n (workbook "Reset Source"), so a
 * system reset brings the eight QoS registers at NAVSS0_MODSS_DMSC_QOS
 * (0x45D40000) back to their workbook resets: the six group maps
 * PROXY0_DST_{VIRT_SRAM,NAV_MST,VIRT_DDR}_GRP_MAP1/2 (+0x0..+0x14, reset
 * 0, ORDERID0..7 4-bit fields, all R/W), PROXY0_DST_MAP0 (+0x100, reset
 * 7000h, ATYPE 29:28, EPRIORITY 14:12, ASEL 11:8, ORDERID 7:4, QOS 2:0)
 * and SEC_PROXY0_DST_MAP0 (+0x500, reset 7000h, the same without
 * ORDERID).
 *
 * The FW, GLB and ISC halves of B13 are other cases
 * (/j784s4-modss-fwl2/lock-reset, /j784s4/modss-isc/fields).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define QOS_MODSS 0x45d40000ULL

typedef struct QosReg {
    const char *name;
    uint32_t off, reset, rw;
} QosReg;

/* Workbook sheet 185, region MODSS_DMSC_QOS: offset, reset, R/W bits */
static const QosReg qos_regs[] = {
    { "PROXY0_DST_VIRT_SRAM_GRP_MAP1", 0x000, 0x00000000, 0xffffffff },
    { "PROXY0_DST_VIRT_SRAM_GRP_MAP2", 0x004, 0x00000000, 0xffffffff },
    { "PROXY0_DST_NAV_MST_GRP_MAP1",   0x008, 0x00000000, 0xffffffff },
    { "PROXY0_DST_NAV_MST_GRP_MAP2",   0x00c, 0x00000000, 0xffffffff },
    { "PROXY0_DST_VIRT_DDR_GRP_MAP1",  0x010, 0x00000000, 0xffffffff },
    { "PROXY0_DST_VIRT_DDR_GRP_MAP2",  0x014, 0x00000000, 0xffffffff },
    { "PROXY0_DST_MAP0",               0x100, 0x00007000, 0x30007ff7 },
    { "SEC_PROXY0_DST_MAP0",           0x500, 0x00007000, 0x30007f07 },
};

static void expect_resets(QTestState *qts, const char *when)
{
    for (size_t i = 0; i < G_N_ELEMENTS(qos_regs); i++) {
        const QosReg *r = &qos_regs[i];
        uint32_t v = qtest_readl(qts, QOS_MODSS + r->off);

        if (v != r->reset) {
            g_test_message("%s: %s reads 0x%08x, reset 0x%08x", when,
                           r->name, v, r->reset);
        }
        g_assert_cmphex(v, ==, r->reset);
    }
}

/*
 * QoS: write every QoS register of the region to a value that is
 * not its reset (all ones: the R/W bits read back, reserved bits 0), then
 * a system reset: each reads its workbook reset again.
 */
static void test_qos_reset(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    expect_resets(qts, "power-on");
    for (size_t i = 0; i < G_N_ELEMENTS(qos_regs); i++) {
        const QosReg *r = &qos_regs[i];

        qtest_writel(qts, QOS_MODSS + r->off, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, QOS_MODSS + r->off), ==, r->rw);
    }
    qtest_system_reset(qts);
    expect_resets(qts, "after system reset");
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-navss0-modss-qos/qos-reset", test_qos_reset);
    return g_test_run();
}
