/*
 * QTest: the J784S4's module instances (TRM SPRUJ52E chapter 1)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * TRM 1.1.3 Table 1-1 gives each module's instance count per domain
 * (WKUP / MCU / MAIN) and Tables 2-1, 2-2, 2-3 give each instance's
 * base. /j784s4-ch1/instances reads the first word of every instance of
 * the modules in scope at its TRM base and checks that a model answers
 * there: the SoC's "unmodelled-counts" (hw/arm/ti-j784s4-unmodelled.c)
 * must not change, so no read fell to the unmodelled map. The few
 * instances answered only by register stubs with TI's resets (stub_only[],
 * served by the unmodelled map, which counts them) must instead read
 * their TI identification value. Where the first word is an
 * identification register whose value is TI's (register workbook
 * J784S4_Registers_Public_20250808) the value is checked too. The
 * function of each block is its own test's.
 *
 * Counts as Table 1-1 except RTI: the 21 RTIs of Tables 2-1/2-2 (MCU 2,
 * MAIN 19), where Table 1-1 says MCU 2 / MAIN 9 (TRM-internal
 * disagreement, a HW-VERIFY). Out of scope
 * (GPU, PCIe, USB, display, debug/trace, vision) and
 * the DDRSS (its own tests) are not probed.
 *
 * /j784s4-ch1/cpus: TRM 1.1.1 and Table 1-1, eight Cortex-A72 (two quad
 * A72SS, with EL2 and EL3) and eight Cortex-R5F (MCU R5FSS0 and MAIN
 * R5FSS0-2, two cores each) with -machine r5f=all.
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "qobject/qlist.h"

static const struct {
    const char *name;           /* TRM Tables 2-1/2-2/2-3 region */
    uint64_t base;
} inst[] = {
    /* MAILBOX */
    { "NAVSS0_MAILBOX_REGS0", 0x031f80000ULL },
    { "NAVSS0_MAILBOX_REGS1", 0x031f81000ULL },
    { "NAVSS0_MAILBOX_REGS2", 0x031f82000ULL },
    { "NAVSS0_MAILBOX_REGS3", 0x031f83000ULL },
    { "NAVSS0_MAILBOX_REGS4", 0x031f84000ULL },
    { "NAVSS0_MAILBOX_REGS5", 0x031f85000ULL },
    { "NAVSS0_MAILBOX_REGS6", 0x031f86000ULL },
    { "NAVSS0_MAILBOX_REGS7", 0x031f87000ULL },
    { "NAVSS0_MAILBOX_REGS8", 0x031f88000ULL },
    { "NAVSS0_MAILBOX_REGS9", 0x031f89000ULL },
    { "NAVSS0_MAILBOX_REGS10", 0x031f8a000ULL },
    { "NAVSS0_MAILBOX_REGS11", 0x031f8b000ULL },
    { "NAVSS0_MAILBOX1_REGS0", 0x031f90000ULL },
    { "NAVSS0_MAILBOX1_REGS1", 0x031f91000ULL },
    { "NAVSS0_MAILBOX1_REGS2", 0x031f92000ULL },
    { "NAVSS0_MAILBOX1_REGS3", 0x031f93000ULL },
    { "NAVSS0_MAILBOX1_REGS4", 0x031f94000ULL },
    { "NAVSS0_MAILBOX1_REGS5", 0x031f95000ULL },
    { "NAVSS0_MAILBOX1_REGS6", 0x031f96000ULL },
    { "NAVSS0_MAILBOX1_REGS7", 0x031f97000ULL },
    { "NAVSS0_MAILBOX1_REGS8", 0x031f98000ULL },
    { "NAVSS0_MAILBOX1_REGS9", 0x031f99000ULL },
    { "NAVSS0_MAILBOX1_REGS10", 0x031f9a000ULL },
    { "NAVSS0_MAILBOX1_REGS11", 0x031f9b000ULL },
    /* SPINLOCK */
    { "NAVSS0_SPINLOCK", 0x030e00000ULL },
    /* PVU */
    { "NAVSS0_IO_PVU0_CFG_MMRS", 0x030f80000ULL },
    { "NAVSS0_IO_PVU1_CFG_MMRS", 0x030f81000ULL },
    /* UDMA */
    { "NAVSS0_UDMASS_UDMAP0_CFG", 0x031150000ULL },
    { "MCU_NAVSS0_UDMASS_UDMAP0_CFG_GCFG", 0x0285c0000ULL },
    /* RINGACC */
    { "NAVSS0_UDMASS_RINGACC0_GCFG", 0x031160000ULL },
    { "MCU_NAVSS0_UDMASS_RINGACC0_CFG_GCFG", 0x0285d0000ULL },
    /* PROXY */
    { "NAVSS0_PROXY0_CFG_BUF_CFG", 0x031120000ULL },
    { "MCU_NAVSS0_PROXY_CFG_GCFG", 0x028590000ULL },
    /* SEC_PROXY */
    { "NAVSS0_SEC_PROXY0_CFG_MMRS", 0x031140000ULL },
    { "MCU_NAVSS0_SEC_PROXY0_CFG", 0x0285b0000ULL },
    /* INTR_AGGR */
    { "NAVSS0_MODSS_INTA0_CFG", 0x030800000ULL },
    { "NAVSS0_MODSS_INTA1_CFG", 0x030801000ULL },
    { "NAVSS0_UDMASS_INTA0_CFG", 0x030802000ULL },
    { "MCU_NAVSS0_UDMASS_INTA0_CFG", 0x0283c0000ULL },
    /* CPTS */
    { "NAVSS0_CPTS", 0x0310d0000ULL },
    /* TIMER_MGR */
    { "NAVSS0_TIMERMGR0_CFG_CONFIG", 0x030e80000ULL },
    { "NAVSS0_TIMERMGR1_CFG_CONFIG", 0x030e81000ULL },
    /* ADC */
    { "MCU_ADC12FCC0_ADC", 0x040200000ULL },
    { "MCU_ADC12FCC1_ADC", 0x040210000ULL },
    /* GPIO */
    { "WKUP_GPIO0", 0x042110000ULL },
    { "WKUP_GPIO1", 0x042100000ULL },
    { "GPIO0", 0x000600000ULL },
    { "GPIO2", 0x000610000ULL },
    { "GPIO4", 0x000620000ULL },
    { "GPIO6", 0x000630000ULL },
    /* I2C */
    { "WKUP_I2C0_CFG", 0x042120000ULL },
    { "MCU_I2C0_CFG", 0x040b00000ULL },
    { "MCU_I2C1_CFG", 0x040b10000ULL },
    { "I2C0_CFG", 0x002000000ULL },
    { "I2C1_CFG", 0x002010000ULL },
    { "I2C2_CFG", 0x002020000ULL },
    { "I2C3_CFG", 0x002030000ULL },
    { "I2C4_CFG", 0x002040000ULL },
    { "I2C5_CFG", 0x002050000ULL },
    { "I2C6_CFG", 0x002060000ULL },
    /* I3C */
    { "MCU_I3C0_MMR_MMRVBP", 0x040b80000ULL },
    /* MCSPI */
    { "MCU_MCSPI0_CFG", 0x040300000ULL },
    { "MCU_MCSPI1_CFG", 0x040310000ULL },
    { "MCU_MCSPI2_CFG", 0x040320000ULL },
    { "MCSPI0_CFG", 0x002100000ULL },
    { "MCSPI1_CFG", 0x002110000ULL },
    { "MCSPI2_CFG", 0x002120000ULL },
    { "MCSPI3_CFG", 0x002130000ULL },
    { "MCSPI4_CFG", 0x002140000ULL },
    { "MCSPI5_CFG", 0x002150000ULL },
    { "MCSPI6_CFG", 0x002160000ULL },
    { "MCSPI7_CFG", 0x002170000ULL },
    /* UART */
    { "WKUP_UART0", 0x042300000ULL },
    { "MCU_UART0", 0x040a00000ULL },
    { "UART0", 0x002800000ULL },
    { "UART1", 0x002810000ULL },
    { "UART2", 0x002820000ULL },
    { "UART3", 0x002830000ULL },
    { "UART4", 0x002840000ULL },
    { "UART5", 0x002850000ULL },
    { "UART6", 0x002860000ULL },
    { "UART7", 0x002870000ULL },
    { "UART8", 0x002880000ULL },
    { "UART9", 0x002890000ULL },
    /* CPSW2G */
    { "MCU_CPSW0_NUSS", 0x046000000ULL },
    { "CPSW1_NUSS", 0x00c200000ULL },
    /* CPSW9G */
    { "CPSW_9XUSSM0_CPSW_NUSS_VBUSP", 0x00c000000ULL },
    /* SERDES */
    { "WIZ16B8M4CT3_0_WIZ16B8M4CT3", 0x005060000ULL },
    { "WIZ16B8M4CT3_1_WIZ16B8M4CT3", 0x005070000ULL },
    { "WIZ16B8M4CT3_2_WIZ16B8M4CT3", 0x005020000ULL },
    { "WIZ16B8M4CT3_4_WIZ16B8M4CT3", 0x005050000ULL },
    /* FSS */
    { "MCU_FSS0_CFG", 0x047000000ULL },
    /* OSPI */
    { "MCU_FSS0_OSPI0_CTRL", 0x047040000ULL },
    { "MCU_FSS0_OSPI1_CTRL", 0x047050000ULL },
    /* HPB */
    { "MCU_FSS0_HPB_CTRL", 0x047034000ULL },
    /* GPMC */
    { "GPMC0_CFG", 0x005390000ULL },
    /* ELM */
    { "ELM0", 0x005380000ULL },
    /* MMCSD */
    { "MMCSD0_CTL_CFG", 0x004f80000ULL },
    { "MMCSD1_CTL_CFG", 0x004fb0000ULL },
    /* ECAP */
    { "ECAP0_CTL_STS", 0x003100000ULL },
    { "ECAP1_CTL_STS", 0x003110000ULL },
    { "ECAP2_CTL_STS", 0x003120000ULL },
    /* EPWM */
    { "EPWM0_EPWM", 0x003000000ULL },
    { "EPWM1_EPWM", 0x003010000ULL },
    { "EPWM2_EPWM", 0x003020000ULL },
    { "EPWM3_EPWM", 0x003030000ULL },
    { "EPWM4_EPWM", 0x003040000ULL },
    { "EPWM5_EPWM", 0x003050000ULL },
    /* EQEP */
    { "EQEP0_REG", 0x003200000ULL },
    { "EQEP1_REG", 0x003210000ULL },
    { "EQEP2_REG", 0x003220000ULL },
    /* MCAN */
    { "MCU_MCAN0_SS", 0x040520000ULL },
    { "MCU_MCAN1_SS", 0x040560000ULL },
    { "MCAN0_SS", 0x002700000ULL },
    { "MCAN1_SS", 0x002710000ULL },
    { "MCAN2_SS", 0x002720000ULL },
    { "MCAN3_SS", 0x002730000ULL },
    { "MCAN4_SS", 0x002740000ULL },
    { "MCAN5_SS", 0x002750000ULL },
    { "MCAN6_SS", 0x002760000ULL },
    { "MCAN7_SS", 0x002770000ULL },
    { "MCAN8_SS", 0x002780000ULL },
    { "MCAN9_SS", 0x002790000ULL },
    { "MCAN10_SS", 0x0027a0000ULL },
    { "MCAN11_SS", 0x0027b0000ULL },
    { "MCAN12_SS", 0x0027c0000ULL },
    { "MCAN13_SS", 0x0027d0000ULL },
    { "MCAN14_SS", 0x002680000ULL },
    { "MCAN15_SS", 0x002690000ULL },
    { "MCAN16_SS", 0x0026a0000ULL },
    { "MCAN17_SS", 0x0026b0000ULL },
    /* ATL */
    { "ATL0_REG", 0x0031f0000ULL },
    /* MCASP */
    { "MCASP0_CFG", 0x002b00000ULL },
    { "MCASP1_CFG", 0x002b10000ULL },
    { "MCASP2_CFG", 0x002b20000ULL },
    { "MCASP3_CFG", 0x002b30000ULL },
    { "MCASP4_CFG", 0x002b40000ULL },
    /* CSI_RX_IF */
    { "CSI_RX_IF0_RX_SHIM_VBUSP_MMR_CSI2RXIF", 0x004500000ULL },
    { "CSI_RX_IF1_RX_SHIM_VBUSP_MMR_CSI2RXIF", 0x004510000ULL },
    { "CSI_RX_IF2_RX_SHIM_VBUSP_MMR_CSI2RXIF", 0x004520000ULL },
    /* CSI_TX_IF */
    { "CSI_TX_IF_V2_0_TX_SHIM_VBUSP_MMR_CSI2TXIF_V2", 0x004400000ULL },
    { "CSI_TX_IF_V2_1_TX_SHIM_VBUSP_MMR_CSI2TXIF_V2", 0x004410000ULL },
    /* DPHY_TX */
    { "DPHY_TX0", 0x004480000ULL },
    { "DPHY_TX1", 0x004481000ULL },
    /* UFS */
    { "UFS0_SYSCFG_SS_CFG", 0x004e80000ULL },
    /* GTC */
    { "GTC0_GTC_CFG0", 0x000a80000ULL },
    /* RTI */
    { "MCU_RTI0_CFG", 0x040600000ULL },
    { "MCU_RTI1_CFG", 0x040610000ULL },
    { "RTI0_CFG", 0x002200000ULL },
    { "RTI1_CFG", 0x002210000ULL },
    { "RTI2_CFG", 0x002220000ULL },
    { "RTI3_CFG", 0x002230000ULL },
    { "RTI4_CFG", 0x002240000ULL },
    { "RTI5_CFG", 0x002250000ULL },
    { "RTI6_CFG", 0x002260000ULL },
    { "RTI7_CFG", 0x002270000ULL },
    { "RTI15_CFG", 0x0022f0000ULL },
    { "RTI16_CFG", 0x002300000ULL },
    { "RTI17_CFG", 0x002310000ULL },
    { "RTI18_CFG", 0x002320000ULL },
    { "RTI19_CFG", 0x002330000ULL },
    { "RTI28_CFG", 0x0023c0000ULL },
    { "RTI29_CFG", 0x0023d0000ULL },
    { "RTI30_CFG", 0x0023e0000ULL },
    { "RTI31_CFG", 0x0023f0000ULL },
    { "RTI32_CFG", 0x002540000ULL },
    { "RTI33_CFG", 0x002550000ULL },
    /* TIMER */
    { "MCU_TIMER0_CFG", 0x040400000ULL },
    { "MCU_TIMER1_CFG", 0x040410000ULL },
    { "MCU_TIMER2_CFG", 0x040420000ULL },
    { "MCU_TIMER3_CFG", 0x040430000ULL },
    { "MCU_TIMER4_CFG", 0x040440000ULL },
    { "MCU_TIMER5_CFG", 0x040450000ULL },
    { "MCU_TIMER6_CFG", 0x040460000ULL },
    { "MCU_TIMER7_CFG", 0x040470000ULL },
    { "MCU_TIMER8_CFG", 0x040480000ULL },
    { "MCU_TIMER9_CFG", 0x040490000ULL },
    { "TIMER0_CFG", 0x002400000ULL },
    { "TIMER1_CFG", 0x002410000ULL },
    { "TIMER2_CFG", 0x002420000ULL },
    { "TIMER3_CFG", 0x002430000ULL },
    { "TIMER4_CFG", 0x002440000ULL },
    { "TIMER5_CFG", 0x002450000ULL },
    { "TIMER6_CFG", 0x002460000ULL },
    { "TIMER7_CFG", 0x002470000ULL },
    { "TIMER8_CFG", 0x002480000ULL },
    { "TIMER9_CFG", 0x002490000ULL },
    { "TIMER10_CFG", 0x0024a0000ULL },
    { "TIMER11_CFG", 0x0024b0000ULL },
    { "TIMER12_CFG", 0x0024c0000ULL },
    { "TIMER13_CFG", 0x0024d0000ULL },
    { "TIMER14_CFG", 0x0024e0000ULL },
    { "TIMER15_CFG", 0x0024f0000ULL },
    { "TIMER16_CFG", 0x002500000ULL },
    { "TIMER17_CFG", 0x002510000ULL },
    { "TIMER18_CFG", 0x002520000ULL },
    { "TIMER19_CFG", 0x002530000ULL },
    /* DCC */
    { "MCU_DCC0", 0x040100000ULL },
    { "MCU_DCC1", 0x040110000ULL },
    { "MCU_DCC2", 0x040120000ULL },
    { "DCC0", 0x000800000ULL },
    { "DCC1", 0x000804000ULL },
    { "DCC2", 0x000808000ULL },
    { "DCC3", 0x00080c000ULL },
    { "DCC4", 0x000810000ULL },
    { "DCC5", 0x000814000ULL },
    { "DCC6", 0x000818000ULL },
    { "DCC7", 0x00081c000ULL },
    { "DCC8", 0x000820000ULL },
    { "DCC9", 0x000824000ULL },
    /* ESM */
    { "WKUP_ESM0_CFG", 0x042080000ULL },
    { "MCU_ESM0_CFG", 0x040800000ULL },
    { "ESM0_CFG", 0x000700000ULL },
    /* MCRC */
    { "MCU_NAVSS0_MCRC", 0x02a264000ULL },
    { "NAVSS0_MCRC", 0x031f70000ULL },
    /* CODEC */
    { "CODEC0_VPU", 0x004210000ULL },
    { "CODEC1_VPU", 0x004220000ULL },
};

/* First words that are TI's identification values (workbook resets) */
static const struct {
    uint64_t addr;
    uint32_t val;
    const char *what;
} ids[] = {
    { 0x030e80000ULL, 0x66f82901, "NAVSS0_TIMERMGR0 PID" },
    { 0x030e81000ULL, 0x66f82901, "NAVSS0_TIMERMGR1 PID" },
    { 0x030f80000ULL, 0x66888100, "NAVSS0_IO_PVU0 PID" },
    { 0x030f81000ULL, 0x66888100, "NAVSS0_IO_PVU1 PID" },
    { 0x040b80000ULL, 0x68a06100, "MCU_I3C0 MMR PID" },
    { 0x005390000ULL, 0x00000060, "GPMC0 GPMC_REVISION" },
    { 0x005380000ULL, 0x00000020, "ELM0 ELM_REVISION" },
    { 0x004e80000ULL, 0x68556100, "UFS0 SS PID" },
    { 0x002b00000ULL, 0x44307b02, "MCASP0 PID" },
    { 0x002b10000ULL, 0x44307b02, "MCASP1 PID" },
    { 0x002b20000ULL, 0x44307b02, "MCASP2 PID" },
    { 0x002b30000ULL, 0x44307b02, "MCASP3 PID" },
    { 0x002b40000ULL, 0x44307b02, "MCASP4 PID" },
    { 0x003000000ULL, 0x00000083, "EPWM0 TBCTL" },
    { 0x003010000ULL, 0x00000083, "EPWM1 TBCTL" },
    { 0x003020000ULL, 0x00000083, "EPWM2 TBCTL" },
    { 0x003030000ULL, 0x00000083, "EPWM3 TBCTL" },
    { 0x003040000ULL, 0x00000083, "EPWM4 TBCTL" },
    { 0x003050000ULL, 0x00000083, "EPWM5 TBCTL" },
};

/*
 * Instances with no device model, only register stubs with TI's resets
 * (ti-j784s4-stub-regs.c.inc): the stub words are served by the
 * unmodelled map, whose "unmodelled-counts" counts every access to its
 * entries, stubbed words included. A read there is taken as answered
 * when it returns TI's identification value (ids[]), and the counts are
 * taken again after it.
 */
static const uint64_t stub_only[] = {
    0x040b80000ULL,     /* MCU_I3C0_MMR_MMRVBP: I3C_MMR_MMRVBP_PID stub */
    0x005390000ULL,     /* GPMC0_CFG: GPMC_REVISION stub */
};

static bool is_stub_only(uint64_t addr)
{
    for (size_t i = 0; i < ARRAY_SIZE(stub_only); i++) {
        if (stub_only[i] == addr) {
            return true;
        }
    }
    return false;
}

static uint32_t ti_id(uint64_t addr)
{
    for (size_t i = 0; i < ARRAY_SIZE(ids); i++) {
        if (ids[i].addr == addr) {
            return ids[i].val;
        }
    }
    g_assert_not_reached();
}

static char *unmodelled_counts(QTestState *qts)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': {"
                         " 'path': '/machine/soc',"
                         " 'property': 'unmodelled-counts' } }");
    char *s = g_strdup(qdict_get_str(r, "return"));

    qobject_unref(r);
    return s;
}

static void test_instances(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    g_autofree char *before = unmodelled_counts(qts);
    g_autofree char *after = NULL;
    size_t i;

    for (i = 0; i < ARRAY_SIZE(inst); i++) {
        g_autofree char *c = NULL;
        uint32_t v = qtest_readl(qts, inst[i].base);

        c = unmodelled_counts(qts);
        if (is_stub_only(inst[i].base)) {
            g_assert_cmphex(v, ==, ti_id(inst[i].base));
            g_free(before);
            before = g_steal_pointer(&c);
            continue;
        }
        if (strcmp(c, before)) {
            g_printerr("%s at 0x%" PRIx64 " is not modelled:\n%s\n",
                       inst[i].name, inst[i].base, c);
        }
        g_assert_cmpstr(c, ==, before);
    }
    for (i = 0; i < ARRAY_SIZE(ids); i++) {
        uint32_t v = qtest_readl(qts, ids[i].addr);

        if (v != ids[i].val) {
            g_printerr("%s: 0x%08x, TI 0x%08x\n", ids[i].what, v,
                       ids[i].val);
        }
        g_assert_cmphex(v, ==, ids[i].val);
        after = unmodelled_counts(qts);
        if (is_stub_only(ids[i].addr)) {
            g_free(before);
            before = g_steal_pointer(&after);
        } else {
            g_assert_cmpstr(after, ==, before);
            g_clear_pointer(&after, g_free);
        }
    }
    after = unmodelled_counts(qts);
    g_assert_cmpstr(after, ==, before);
    qtest_quit(qts);
}

static bool qom_bool(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", path, prop);
    bool b;

    g_assert(qdict_haskey(r, "return"));
    b = qdict_get_bool(r, "return");
    qobject_unref(r);
    return b;
}

static void test_cpus(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,r5f=all");
    QDict *resp = qtest_qmp(qts, "{ 'execute': 'query-cpus-fast' }");
    QList *cpus = qdict_get_qlist(resp, "return");
    QListEntry *e;
    int a72 = 0, r5f = 0;

    QLIST_FOREACH_ENTRY(cpus, e) {
        QDict *cpu = qobject_to(QDict, qlist_entry_obj(e));
        const char *path = qdict_get_str(cpu, "qom-path");
        QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                             "{ 'path': %s, 'property': 'type' } }", path);
        const char *type = qdict_get_str(r, "return");

        if (!strcmp(type, "cortex-a72-arm-cpu")) {
            a72++;
            g_assert_true(qom_bool(qts, path, "has_el2"));
            g_assert_true(qom_bool(qts, path, "has_el3"));
        } else if (!strcmp(type, "cortex-r5f-arm-cpu")) {
            r5f++;
        } else {
            g_printerr("unexpected CPU %s: %s\n", path, type);
            g_assert_not_reached();
        }
        qobject_unref(r);
    }
    g_assert_cmpint(a72, ==, 8);
    g_assert_cmpint(r5f, ==, 8);
    qobject_unref(resp);
    qtest_quit(qts);
}

/*
 * /j784s4-ch1/navss-counts: the counts TRM 1.2.8 gives for the NAVSS
 * mailbox and ring accelerator, shown at their last element.
 * Mailbox (1.2.8, register workbook sheets NAVSS0_MAILBOX_k / MAILBOX1_k):
 * two instances of 12 clusters (0x31F80000 / 0x31F90000 + 0x1000 k), 16
 * message queues each, 32-bit messages; a message written to queue 15 of
 * every cluster shows in MSG_STATUS_15 and reads back once, the queue
 * then empty. Ring accelerator (1.2.8 "1024 rings"; sheets 200/201
 * RINGACC0_CFG at 0x31080000 + 0x100 r, RT at 0x3C000000 + 0x1000 r,
 * FIFOs at 0x38000000 + 0x1000 r): ring 1023 configured by its CFG
 * registers (BA_LO 40h, BA_HI 44h, SIZE 48h: mode 1 message, element size
 * 1 = 8 bytes, 4 elements) takes a tail push and gives it back from the
 * head, OCC (RT 18h) following; the MCU ring accelerator's last ring, 285
 * (286 rings, its 16 KB region: sheet 192 at 0x28440000, RT 0x2B800000,
 * FIFOs 0x2B000000), likewise.
 */
#define CH1_MBOX(i, k)      \
    (0x31f80000ULL + 0x10000ULL * (i) + 0x1000ULL * (k))
#define CH1_MB_MESSAGE15    (0x040 + 4 * 15)
#define CH1_MB_MSGSTATUS15  (0x0c0 + 4 * 15)
#define CH1_DDR             0x80000000ULL

static void ring_last(QTestState *qts, uint64_t cfg, uint64_t rt,
                      uint64_t fifo, uint64_t mem, uint64_t val)
{
    qtest_writel(qts, cfg + 0x40, (uint32_t)mem);
    qtest_writel(qts, cfg + 0x44, mem >> 32);
    qtest_writel(qts, cfg + 0x48, (1U << 30) | (1 << 24) | 4);
    g_assert_cmpuint(qtest_readl(qts, rt + 0x18), ==, 0);
    qtest_writeq(qts, fifo + 0x200 + 0x1f8, val);          /* tail push */
    g_assert_cmpuint(qtest_readl(qts, rt + 0x18), ==, 1);
    g_assert_cmphex(qtest_readq(qts, mem), ==, val);
    g_assert_cmphex(qtest_readq(qts, fifo + 0x1f8), ==, val); /* head pop */
    g_assert_cmpuint(qtest_readl(qts, rt + 0x18), ==, 0);
}

static void test_navss_counts(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    int i, k;

    for (i = 0; i < 2; i++) {
        for (k = 0; k < 12; k++) {
            uint64_t b = CH1_MBOX(i, k);
            uint32_t msg = 0xc1000000 | (i << 8) | k;

            g_assert_cmpuint(qtest_readl(qts, b + CH1_MB_MSGSTATUS15), ==, 0);
            qtest_writel(qts, b + CH1_MB_MESSAGE15, msg);
            g_assert_cmpuint(qtest_readl(qts, b + CH1_MB_MSGSTATUS15), ==, 1);
            g_assert_cmphex(qtest_readl(qts, b + CH1_MB_MESSAGE15), ==, msg);
            g_assert_cmpuint(qtest_readl(qts, b + CH1_MB_MSGSTATUS15), ==, 0);
        }
    }
    ring_last(qts, 0x31080000ULL + 0x100ULL * 1023,
              0x3c000000ULL + 0x1000ULL * 1023,
              0x38000000ULL + 0x1000ULL * 1023,
              CH1_DDR + 0x231000, 0x1023102310231023ULL);
    ring_last(qts, 0x28440000ULL + 0x100ULL * 285,
              0x2b800000ULL + 0x1000ULL * 285,
              0x2b000000ULL + 0x1000ULL * 285,
              CH1_DDR + 0x232000, 0x0285028502850285ULL);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-ch1/instances", test_instances);
    qtest_add_func("/j784s4-ch1/cpus", test_cpus);
    qtest_add_func("/j784s4-ch1/navss-counts", test_navss_counts);
    return g_test_run();
}
