/*
 * QTest for the j742s2-evm machine (TI J742S2 EVM, the SoC's J742S2
 * variant, docs/j784s4/boards/j742s2-evm.md) against the j784s4-evm:
 * - WKUP_CTRL_MMR0 JTAGID (0x43000014) 0x0bb8002f on both (TRM SPRUJ52E
 *   Table 1-2: PARTNO 0xBB80 for J784S4 and J742S2) and JTAG_USER_ID
 *   (0x43000018) read-only: 0x2b250007 on J742S2 (DEVICE_ID 0x2B25, the
 *   superset XJ742S2, SPRSPB4C Table 4-1 note 10; PKG 7), 0x2bc00005 on
 *   the EVM (TDA4VH88 0x2BC0, PKG 5), and the jtag-user-id property;
 * - four A72 vCPUs (one cluster) on J742S2, eight on the EVM, with
 *   r5f=all the R5Fs after them (12 and 16 CPUs);
 * - DDRSS0-1 only: DDRSS1's DENALI_CTL_0 (0x029b0000) keeps a write,
 *   DDRSS2's (0x029d0000) reads 0 (the catch-all map), both keep it on
 *   the EVM;
 * - no SERDES2 (/machine/soc/serdes2) and no C71_3 (c7x[3]) on J742S2;
 * - part= (SPRSPB4C Table 4-1 and Table 8-1): xj742s2 the default (the
 *   superset, as no part=); tda4vpe6, tda4ape6, tda4vpe4, tda4ape4 read
 *   JTAG_USER_ID 0x2bea0007, 0x2beb0007, 0x2be80007, 0x2be90007 and the
 *   superset's DEVICE_FEATURE0-7 with the enable bits of what they lack
 *   clear (inferred, HW-VERIFYs in hw/arm/ti-j784s4.c): every part
 *   DEVICE_FEATURE0 7:4 (A72 cluster 1), DEVICE_FEATURE1 bit 19
 *   (C71_CORE3), DEVICE_FEATURE3 bits 31:30 (EMIF3/2) and 10 (SERDES2);
 *   the A parts DEVICE_FEATURE1 bit 12 (GPU); the xPE4 parts
 *   DEVICE_FEATURE3 bit 8 (SERDES0), DEVICE_FEATURE4 bits 19 (VPAC1) and
 *   27 (VID_CODEC1); every other bit as on the superset;
 * - the blocks: the GPU wrapper only on the V parts (CORE_ID at
 *   0x4e20000020 reads 0 on the A parts), SERDES0, VPAC1 (and its SL2 at
 *   0x4f00400000) and CODEC1 (product code at 0x04221044) only on the
 *   xPE6 parts, the catch-all map's 0 on the xPE4 parts; SERDES2, C71_3
 *   and A72 cluster 1 on none;
 * - part= takes only the board's die's parts: j784s4-evm refuses
 *   tda4vpe6, j742s2-evm refuses tda4vh88 and tda4vp88 (-dump-vmstate:
 *   exit 0 once the machine is made).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "qobject/qlist.h"

#define WKUP_JTAGID         0x43000014ULL
#define WKUP_JTAG_USER_ID   0x43000018ULL
#define DDRSS_CFG(i)        (0x02990000ULL + (i) * 0x20000ULL)
#define WKUP_DEVICE_FEATURE(n) (0x43000060ULL + 4 * (n))
#define J742S2              "-machine j742s2-evm,offscope-alarm=off"
#define GPU_CORE_ID         0x4e20000020ULL
#define SERDES0_WIZ         0x05060000ULL
#define VPAC1_CFG           0x03c00000ULL
#define VPAC1_SL2           0x4f00400000ULL
#define VPAC0_SL2           0x4f00000000ULL
#define CODEC0_VPU          0x04210000ULL
#define CODEC1_VPU          0x04220000ULL

static void test_jtag(void)
{
    QTestState *qts = qtest_init("-machine j742s2-evm");

    g_assert_cmphex(qtest_readl(qts, WKUP_JTAGID), ==, 0x0bb8002f);
    g_assert_cmphex(qtest_readl(qts, WKUP_JTAG_USER_ID), ==, 0x2b250007);
    /* read-only */
    qtest_writel(qts, WKUP_JTAG_USER_ID, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP_JTAG_USER_ID), ==, 0x2b250007);
    qtest_quit(qts);

    qts = qtest_init("-machine j784s4-evm");
    g_assert_cmphex(qtest_readl(qts, WKUP_JTAGID), ==, 0x0bb8002f);
    g_assert_cmphex(qtest_readl(qts, WKUP_JTAG_USER_ID), ==, 0x2bc00005);
    qtest_quit(qts);

    /* a production part: TDA4VPE6 0x2BEA (SPRSPB4C Table 4-1), PKG 7 */
    qts = qtest_init("-machine j742s2-evm "
                     "-global ti-j784s4.jtag-user-id=0x2bea0007");
    g_assert_cmphex(qtest_readl(qts, WKUP_JTAG_USER_ID), ==, 0x2bea0007);
    qtest_quit(qts);
}

static int cpu_count(QTestState *qts)
{
    QDict *resp = qtest_qmp(qts, "{ 'execute': 'query-cpus-fast' }");
    QList *l = qdict_get_qlist(resp, "return");
    int n = qlist_size(l);

    qobject_unref(resp);
    return n;
}

static void test_cpus(void)
{
    QTestState *qts = qtest_init("-machine j742s2-evm");

    g_assert_cmpint(cpu_count(qts), ==, 4);
    qtest_quit(qts);
    qts = qtest_init("-machine j742s2-evm,r5f=all");
    g_assert_cmpint(cpu_count(qts), ==, 12);
    qtest_quit(qts);
    qts = qtest_init("-machine j784s4-evm,r5f=all");
    g_assert_cmpint(cpu_count(qts), ==, 16);
    qtest_quit(qts);
}

static void test_ddrss(void)
{
    QTestState *qts = qtest_init("-machine j742s2-evm");

    for (int i = 0; i < 4; i++) {
        qtest_writel(qts, DDRSS_CFG(i), 0xb00);
    }
    /* DENALI_CTL_0: the controller's ID in 31:16 (j784s4-r5spl-test) */
    g_assert_cmphex(qtest_readl(qts, DDRSS_CFG(0)), ==, 0x10460b00);
    g_assert_cmphex(qtest_readl(qts, DDRSS_CFG(1)), ==, 0x10460b00);
    g_assert_cmphex(qtest_readl(qts, DDRSS_CFG(2)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, DDRSS_CFG(3)), ==, 0);
    qtest_quit(qts);

    qts = qtest_init("-machine j784s4-evm");
    for (int i = 0; i < 4; i++) {
        qtest_writel(qts, DDRSS_CFG(i), 0xb00);
        g_assert_cmphex(qtest_readl(qts, DDRSS_CFG(i)), ==, 0x10460b00);
    }
    qtest_quit(qts);
}

static bool has_object(QTestState *qts, const char *path)
{
    QDict *resp = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                            "{ 'path': %s, 'property': 'type' } }", path);
    bool ok = qdict_haskey(resp, "return");

    qobject_unref(resp);
    return ok;
}

static void test_blocks(void)
{
    QTestState *qts = qtest_init("-machine j742s2-evm");

    g_assert_true(has_object(qts, "/machine/soc/serdes0"));
    g_assert_true(has_object(qts, "/machine/soc/serdes1"));
    g_assert_false(has_object(qts, "/machine/soc/serdes2"));
    g_assert_true(has_object(qts, "/machine/soc/serdes4"));
    g_assert_true(has_object(qts, "/machine/soc/c7x[2]"));
    g_assert_false(has_object(qts, "/machine/soc/c7x[3]"));
    g_assert_true(has_object(qts, "/machine/soc/a72[3]"));
    g_assert_false(has_object(qts, "/machine/soc/a72[4]"));
    qtest_quit(qts);

    qts = qtest_init("-machine j784s4-evm");
    g_assert_true(has_object(qts, "/machine/soc/serdes2"));
    g_assert_true(has_object(qts, "/machine/soc/c7x[3]"));
    g_assert_true(has_object(qts, "/machine/soc/a72[7]"));
    qtest_quit(qts);
}

static char *qom_get_str(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': {"
                         " 'path': %s, 'property': %s } }", path, prop);
    char *s = g_strdup(qdict_get_str(r, "return"));

    qobject_unref(r);
    return s;
}

static const struct {
    const char *name;
    uint32_t jtag;
    bool gpu, pe4;
    uint32_t df[8];     /* DEVICE_FEATURE0-7 */
} parts[] = {
    { "tda4vpe6", 0x2bea0007, true, false,
      { 0x0000000f, 0x0007103f, 0x000017fb, 0x30381331,
        0x0c0f137d, 0x0003ffff, 0x000003b9, 0x003fc000 } },
    { "tda4ape6", 0x2beb0007, false, false,
      { 0x0000000f, 0x0007003f, 0x000017fb, 0x30381331,
        0x0c0f137d, 0x0003ffff, 0x000003b9, 0x003fc000 } },
    { "tda4vpe4", 0x2be80007, true, true,
      { 0x0000000f, 0x0007103f, 0x000017fb, 0x30381231,
        0x0407137d, 0x0003ffff, 0x000003b9, 0x003fc000 } },
    { "tda4ape4", 0x2be90007, false, true,
      { 0x0000000f, 0x0007003f, 0x000017fb, 0x30381231,
        0x0407137d, 0x0003ffff, 0x000003b9, 0x003fc000 } },
};

/* the superset (no part=, part=xj742s2): every enable bit set, as before */
static const uint32_t superset_df[8] = {
    0x000000ff, 0x000f103f, 0x000017fb, 0xf0381731,
    0x0c0f137d, 0x0003ffff, 0x000003b9, 0x003fc000,
};

static void test_part_default(void)
{
    QTestState *a = qtest_init(J742S2);
    QTestState *b = qtest_init(J742S2 ",part=xj742s2");
    g_autofree char *pa = qom_get_str(a, "/machine", "part");
    g_autofree char *pb = qom_get_str(b, "/machine", "part");

    g_assert_cmpstr(pa, ==, "xj742s2");
    g_assert_cmpstr(pb, ==, "xj742s2");
    g_assert_cmphex(qtest_readl(a, WKUP_JTAG_USER_ID), ==, 0x2b250007);
    g_assert_cmphex(qtest_readl(b, WKUP_JTAG_USER_ID), ==, 0x2b250007);
    for (int n = 0; n < 8; n++) {
        g_assert_cmphex(qtest_readl(a, WKUP_DEVICE_FEATURE(n)), ==,
                        superset_df[n]);
        g_assert_cmphex(qtest_readl(b, WKUP_DEVICE_FEATURE(n)), ==,
                        superset_df[n]);
    }
    g_assert_true(has_object(a, "/machine/soc/gpu"));
    g_assert_true(has_object(a, "/machine/soc/serdes0"));
    g_assert_true(has_object(a, "/machine/soc/vpac1"));
    g_assert_true(has_object(a, "/machine/soc/codec1"));
    qtest_quit(b);
    qtest_quit(a);
}

static void test_parts(void)
{
    for (int i = 0; i < ARRAY_SIZE(parts); i++) {
        g_autofree char *args = g_strdup_printf(J742S2 ",part=%s",
                                                parts[i].name);
        QTestState *qts = qtest_init(args);
        g_autofree char *p = qom_get_str(qts, "/machine", "part");
        bool pe6 = !parts[i].pe4;
        uint32_t cut[8] = { 0xf0, 1u << 19, 0, (3u << 30) | (1u << 10) };

        if (!parts[i].gpu) {
            cut[1] |= 1u << 12;             /* GPU */
        }
        if (parts[i].pe4) {
            cut[3] |= 1u << 8;              /* SERDES0 */
            cut[4] |= (1u << 19) | (1u << 27);  /* VPAC1, VID_CODEC1 */
        }

        g_assert_cmpstr(p, ==, parts[i].name);
        g_assert_cmphex(qtest_readl(qts, WKUP_JTAG_USER_ID), ==,
                        parts[i].jtag);
        for (int n = 0; n < 8; n++) {
            uint32_t v = qtest_readl(qts, WKUP_DEVICE_FEATURE(n));

            g_assert_cmphex(v, ==, parts[i].df[n]);
            g_assert_cmphex(v, ==, superset_df[n] & ~cut[n]);
        }

        /* the die's cuts, on every part */
        g_assert_false(has_object(qts, "/machine/soc/serdes2"));
        g_assert_false(has_object(qts, "/machine/soc/c7x[3]"));
        g_assert_false(has_object(qts, "/machine/soc/a72[4]"));
        g_assert_true(has_object(qts, "/machine/soc/a72[3]"));
        g_assert_true(has_object(qts, "/machine/soc/serdes1"));
        g_assert_true(has_object(qts, "/machine/soc/serdes4"));

        /* the GPU: V parts only */
        g_assert_cmpint(has_object(qts, "/machine/soc/gpu"), ==,
                        parts[i].gpu);
        if (!parts[i].gpu) {
            g_assert_cmphex(qtest_readl(qts, GPU_CORE_ID), ==, 0);
        }

        /* SERDES0, VPAC1, CODEC1: xPE6 only */
        g_assert_cmpint(has_object(qts, "/machine/soc/serdes0"), ==, pe6);
        g_assert_true(has_object(qts, "/machine/soc/vpac0"));
        g_assert_cmpint(has_object(qts, "/machine/soc/vpac1"), ==, pe6);
        g_assert_true(has_object(qts, "/machine/soc/codec0"));
        g_assert_cmpint(has_object(qts, "/machine/soc/codec1"), ==, pe6);
        g_assert_cmphex(qtest_readl(qts, CODEC0_VPU + 0x1044), ==, 0x521c);
        g_assert_cmphex(qtest_readl(qts, CODEC1_VPU + 0x1044), ==,
                        pe6 ? 0x521c : 0);
        qtest_writel(qts, VPAC0_SL2, 0x12345678);
        g_assert_cmphex(qtest_readl(qts, VPAC0_SL2), ==, 0x12345678);
        qtest_writel(qts, VPAC1_SL2, 0x9abcdef0);
        g_assert_cmphex(qtest_readl(qts, VPAC1_SL2), ==,
                        pe6 ? 0x9abcdef0 : 0);
        if (!pe6) {
            g_assert_cmphex(qtest_readl(qts, SERDES0_WIZ), ==, 0);
            g_assert_cmphex(qtest_readl(qts, VPAC1_CFG), ==, 0);
        }
        qtest_quit(qts);
    }
}

/* an explicit -global or efuse= wins over the part's JTAG_USER_ID */
static void test_part_jtag_override(void)
{
    QTestState *qts = qtest_init(J742S2 ",part=tda4vpe4 "
                                 "-global ti-j784s4.jtag-user-id=0x2b250007");

    g_assert_cmphex(qtest_readl(qts, WKUP_JTAG_USER_ID), ==, 0x2b250007);
    qtest_quit(qts);
    qts = qtest_init(J742S2 ",part=tda4vpe6,efuse=JTAG_USER_ID=0x2be90007");
    g_assert_cmphex(qtest_readl(qts, WKUP_JTAG_USER_ID), ==, 0x2be90007);
    qtest_quit(qts);
}

/* QEMU's exit status and stderr for -machine @m, made and left at once */
static int run_machine(const char *m, char **err)
{
    const char *argv[] = {
        qtest_qemu_binary(NULL), "-machine", m, "-accel", "qtest",
        "-display", "none", "-nodefaults", "-dump-vmstate", "/dev/null",
        NULL,
    };
    int status = -1;

    g_assert_true(g_spawn_sync(NULL, (char **)argv, NULL,
                               G_SPAWN_STDOUT_TO_DEV_NULL, NULL, NULL,
                               NULL, err, &status, NULL));
    return status;
}

/* part= takes only the board's own die's parts */
static void test_part_refused(void)
{
    g_autofree char *e0 = NULL, *e1 = NULL, *e2 = NULL, *e3 = NULL;
    g_autofree char *e4 = NULL;

    /* the control: the same command line is made and left (exit 0) */
    g_assert_cmpint(run_machine("j742s2-evm,part=tda4ape4", &e0), ==, 0);
    g_assert_cmpint(run_machine("j742s2-evm,part=tda4vh88", &e1), !=, 0);
    g_assert_nonnull(strstr(e1, "part must be xj742s2, tda4vpe6, "
                            "tda4ape6, tda4vpe4 or tda4ape4"));
    g_assert_cmpint(run_machine("j742s2-evm,part=tda4vp88", &e2), !=, 0);
    g_assert_nonnull(strstr(e2, "part must be xj742s2"));
    g_assert_cmpint(run_machine("j784s4-evm,part=tda4vpe6", &e3), !=, 0);
    g_assert_nonnull(strstr(e3, "part must be tda4vh88, tda4ah88, "
                            "tda4vp88, tda4ap88 or xj784s4"));
    g_assert_cmpint(run_machine("j784s4-evm,part=xj742s2", &e4), !=, 0);
    g_assert_nonnull(strstr(e4, "part must be tda4vh88"));
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j742s2-evm/jtag", test_jtag);
    qtest_add_func("/j742s2-evm/cpus", test_cpus);
    qtest_add_func("/j742s2-evm/ddrss", test_ddrss);
    qtest_add_func("/j742s2-evm/blocks", test_blocks);
    qtest_add_func("/j742s2-evm/part-default", test_part_default);
    qtest_add_func("/j742s2-evm/parts", test_parts);
    qtest_add_func("/j742s2-evm/part-jtag-override", test_part_jtag_override);
    qtest_add_func("/j742s2-evm/part-refused", test_part_refused);
    return g_test_run();
}
