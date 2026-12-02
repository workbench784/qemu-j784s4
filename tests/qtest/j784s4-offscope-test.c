/*
 * QTest for the J784S4 out-of-scope alarm (hw/arm/ti-j784s4-offscope.c,
 * docs/j784s4/soc/model-structure.md): per area, a functional access alarms
 * (counted
 * in qom-get /machine/soc offscope-alarms with the block and TI's register
 * name) and the shut-off path (TISCI device off, a PSC disable, the
 * block's own reset and power controls; for the PVU, read-back and
 * disabling; for debug, the CoreSight lock registers) stays quiet.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "j784s4-tisci.h"

static char *alarms(QTestState *qts)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': {"
                         " 'path': '/machine/soc',"
                         " 'property': 'offscope-alarms' } }");
    char *s = g_strdup(qdict_get_str(r, "return"));

    qobject_unref(r);
    return s;
}

static void expect(QTestState *qts, const char *needle, bool present)
{
    g_autofree char *text = alarms(qts);

    if (!strstr(text, needle) != !present) {
        g_printerr("%s \"%s\" in:\n%s\n", present ? "missing" : "unexpected",
                   needle, text);
    }
    g_assert(!strstr(text, needle) == !present);
}

typedef struct OffscopeCase {
    const char *name;       /* the test path: the area, or area-block */
    uint32_t tisci_dev;
    uint64_t quiet[3];      /* the block's reset/power registers: r + w */
    uint32_t quiet_val;
    uint64_t use;           /* a functional register: read */
    const char *quiet_line; /* "BLOCK area alarms 0 quiet " */
    const char *use_line;   /* "BLOCK area alarms 2 quiet " */
    const char *reg;        /* TI's register name in the record */
} OffscopeCase;

static const OffscopeCase cases[] = {
    { "gpu", 181, { 0x4e20000100ULL, 0x4e20000000ULL }, 0,
      0x4e20000018ULL, "GPU_BXS464_WRAP0 gpu alarms 0 quiet 4",
      "GPU_BXS464_WRAP0 gpu alarms 2 quiet 4", "_RGX_CR_PRODUCT_ID" },
    { "pcie", 332, { 0x02907008ULL }, 0, 0x02907004ULL,
      "PCIE0 pcie alarms 0 quiet 2", "PCIE0 pcie alarms 2 quiet 2",
      "USER_CFG_CMD_STATUS PCIE0_CORE_USER_CFG_USER_CFG+0x4" },
    { "usb", 398, { 0x04104004ULL }, 0, 0x04104000ULL,
      "USB0 usb alarms 0 quiet 2", "USB0 usb alarms 2 quiet 2",
      "USBSS_CMN_PID" },
    { "ufs", 387, { 0x04e80004ULL }, 0, 0x04e84000ULL,
      "UFS0 ufs alarms 0 quiet 2", "UFS0 ufs alarms 2 quiet 2",
      "UFSHCI_CAP" },
    { "display", 218, { 0x04a00008ULL, 0x04a00020ULL }, 0, 0x04a0009cULL,
      "DSS0 display alarms 0 quiet 4", "DSS0 display alarms 2 quiet 4",
      "DISPC_GLOBAL_OUTPUT_ENABLE" },
    { "audio", 265, { 0x02b00004ULL }, 0, 0x02b00000ULL,
      "MCASP0 audio alarms 0 quiet 2", "MCASP0 audio alarms 2 quiet 2",
      "MCASP_PID" },
    { "i3c", 170, { 0 }, 0, 0x40b88000ULL, NULL,
      "MCU_I3C0 i3c alarms 2 quiet 0", "CDNSI3C_REG_DEV_ID" },
    { "debug", 91, { 0x4c3c026fb0ULL, 0x4c3c026fb4ULL }, 0xc5acce55,
      0x4c3c026000ULL, "DEBUGSS0 debug alarms 0 quiet 4",
      "DEBUGSS0 debug alarms 2 quiet 4", "CSCTI_CFG_CTICONTROL" },
    /* video codec: VPU_RESET_REQ, VPU_RESET_STATUS, VPU_CLK_MASK quiet */
    { "codec", 241, { 0x04210050ULL, 0x04210054ULL, 0x0421005cULL }, 0,
      0x04210004ULL, "CODEC0 codec alarms 0 quiet 6",
      "CODEC0 codec alarms 2 quiet 6", "CODEC_VPU_VCPU_CUR_PC" },
    /* C7x: TISCI (device 30) is its shut-off; the MSMC1 configuration */
    { "c7x", 30, { 0 }, 0, 0x68801000ULL, NULL,
      "C71SS0 c7x alarms 2 quiet 0", "MSMC1_CFGS0_cache_ctrl" },
    /*
     * its DRU4: the ti-k3-dru child's region, outside the system memory,
     * mapped by two aliases (registers, channels): seen at their address
     */
    { "c7x-dru", 30, { 0 }, 0, 0x68a00000ULL, NULL,
      "C71SS0 c7x alarms 2 quiet 0", "DRU_DRU_PID" },
    { "c7x-dru-chan", 30, { 0 }, 0, 0x68a40000ULL, NULL,
      "C71SS0 c7x alarms 2 quiet 0",
      "DRU_CHNRT_CHNRT_CFG_j COMPUTE_CLUSTERHP0_" },
    /* GPMC/ELM: SYSCONFIG and SYSSTATUS/SYSSTS quiet */
    { "gpmc", 169, { 0x05390010ULL, 0x05390014ULL }, 0, 0x05390000ULL,
      "GPMC0 gpmc alarms 0 quiet 4", "GPMC0 gpmc alarms 2 quiet 4",
      "GPMC_REVISION" },
    { "gpmc-elm", 130, { 0x05380010ULL, 0x05380014ULL }, 0, 0x05380000ULL,
      "ELM0 gpmc alarms 0 quiet 4", "ELM0 gpmc alarms 2 quiet 4",
      "ELM_REVISION" },
    { "eqep", 142, { 0 }, 0, 0x03200000ULL, NULL,
      "EQEP0 eqep alarms 2 quiet 0", "EQEP_REG_QPOSCNT" },
};

static void test_area(const void *data)
{
    const OffscopeCase *c = data;
    QTestState *qts = qtest_init("-machine j784s4-evm");

    /* the shut-off path: TISCI device off, the block's own controls */
    tisci_set_device(qts, c->tisci_dev, 0);
    for (int i = 0; i < ARRAY_SIZE(c->quiet) && c->quiet[i]; i++) {
        qtest_readl(qts, c->quiet[i]);
        qtest_writel(qts, c->quiet[i], c->quiet_val);
    }
    expect(qts, "total 0\n", true);
    if (c->quiet_line) {
        expect(qts, c->quiet_line, true);
    }
    /* use: one functional read alarms, named; a second only counts */
    qtest_readl(qts, c->use);
    qtest_readl(qts, c->use);
    expect(qts, "total 2\n", true);
    expect(qts, c->use_line, true);
    expect(qts, c->reg, true);
    expect(qts, "reads 2 writes 0", true);
    expect(qts, " by qtest", true);
    qtest_quit(qts);
}

/* a PSC disable of the GPU's LPSC (PSC0 MDCTL 86, PD 20) is quiet */
static void test_psc_quiet(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_writel(qts, 0x00400000 + 0xa00 + 4 * 86, 2);  /* MDCTL: Disable */
    qtest_writel(qts, 0x00400000 + 0x120, 1u << 20);    /* PTCMD: GO */
    qtest_readl(qts, 0x00400000 + 0x800 + 4 * 86);      /* MDSTAT */
    expect(qts, "total 0\n", true);
    qtest_quit(qts);
}

/*
 * Vision: once per block (the record counts every access, "lines 1"), and
 * the registers read the same with the alarm off.
 */
static void test_vision(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    QTestState *off = qtest_init("-machine j784s4-evm,offscope-alarm=off");
    static const uint64_t regs[] = { 0x03800000ULL, 0x03800004ULL };

    for (int i = 0; i < ARRAY_SIZE(regs); i++) {
        g_assert_cmphex(qtest_readl(qts, regs[i]), ==,
                        qtest_readl(off, regs[i]));
    }
    expect(qts, "VPAC0 vision alarms 2 quiet 0 registers 2 lines 1\n", true);
    expect(qts, "  first read ", true);
    expect(off, "off\n", true);
    qtest_quit(off);
    qtest_quit(qts);
}

/* PVU: read-back and disabling are quiet; enabling and programming not */
static void test_pvu(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_readl(qts, 0x30f80004ULL);                /* CONFIG */
    qtest_writel(qts, 0x30f80010ULL, 0);            /* ENABLE: EN 0 */
    qtest_readl(qts, 0x30f80010ULL);
    qtest_writel(qts, 0x36000020ULL, 0);            /* a TLB entry: 0 */
    qtest_readl(qts, 0x36000020ULL);
    expect(qts, "NAVSS0_PVU_0 pvu alarms 0 quiet 5", true);
    qtest_writel(qts, 0x36000020ULL, 0x10000);      /* program an entry */
    qtest_writel(qts, 0x30f80014ULL, 0x00e40000);   /* VIRTID_MAP1 */
    qtest_writel(qts, 0x30f80010ULL, 1);            /* ENABLE: EN 1 */
    expect(qts, "NAVSS0_PVU_0 pvu alarms 3 quiet 5 registers 3 lines 3", true);
    expect(qts, "IO_PVU0_CFG_MMRS_ENABLE", true);
    expect(qts, "VIRT_TLB_ENTRY0_j_k", true);
    qtest_quit(qts);
}

/* offscope-alarm=off, either way: nothing counted */
static void test_off(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm -global "
                                 "ti-j784s4.offscope-alarm=off");

    qtest_readl(qts, 0x02907004ULL);
    expect(qts, "off\n", true);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    for (int i = 0; i < ARRAY_SIZE(cases); i++) {
        g_autofree char *path = g_strdup_printf("/j784s4-offscope/%s",
                                                cases[i].name);

        qtest_add_data_func(path, &cases[i], test_area);
    }
    qtest_add_func("/j784s4-offscope/psc-quiet", test_psc_quiet);
    qtest_add_func("/j784s4-offscope/vision", test_vision);
    qtest_add_func("/j784s4-offscope/pvu", test_pvu);
    qtest_add_func("/j784s4-offscope/off", test_off);
    return g_test_run();
}
