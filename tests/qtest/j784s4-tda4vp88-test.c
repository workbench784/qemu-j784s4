/*
 * QTest for the j784s4-evm's part=: part=tda4vp88 (the SoC to emulate)
 * against the default (tda4vh88), from TI's data sheet SPRSP79D Table
 * 4-1 (TDA4VH88 and TDA4VP88 columns) and TRM SPRUJ52E Table 1-2:
 * - WKUP JTAG_USER_ID (0x43000018): 0x2bd00005 (DEVICE_ID 0x2BD0, PKG 5)
 *   on tda4vp88, 0x2bc00005 by default, 0x2b210005 on xj784s4 (note 10);
 *   -global ti-j784s4.jtag-user-id= and efuse=JTAG_USER_ID= win;
 * - DEVICE_FEATURE1/3/4 (0x43000064/6c/70): C71_CORE3 (bit 19), EMIF3
 *   (bit 31) and VID_CODEC1 (bit 27) clear on tda4vp88 (inferred, a
 *   HW-VERIFY in hw/arm/ti-j784s4.c), set by default; efuse= wins;
 * - C7x "Tri Core": c7x[0-2] and not c7x[3]; C71SS3's L2 (0x67800000)
 *   keeps no write (the catch-all map) on tda4vp88, C71SS2's does;
 * - DDRSS3 "No": DDRSS0-2's DENALI_CTL_0 keep a write, DDRSS3's
 *   (0x029f0000) reads 0 on tda4vp88, all four keep it by default;
 * - one video codec: CODEC0's host interface (ti-k3-wave521, product
 *   code at +0x1044) on both, CODEC1's (0x04220000) on tda4vh88 only,
 *   on tda4vp88 not even the "vpu1" block of the unmodelled map;
 * - eight A72 on both;
 * - the parts without the GPU (Table 4-1 GPU "No"): part=tda4ah88
 *   (JTAG_USER_ID 0x2bc80005) and part=tda4ap88 (0x2bd80005) read as
 *   tda4vh88 and tda4vp88 but for DEVICE_FEATURE1 bit 12 GPU clear
 *   (inferred, a HW-VERIFY in hw/arm/ti-j784s4.c) and no GPU wrapper:
 *   no /machine/soc/gpu, its CORE_ID (0x4e20000020) reads 0 (the
 *   catch-all map); tda4vh88 and tda4vp88 have it (CORE_ID
 *   0x002400350068031c, as in j784s4-gpu-test);
 * - CPSW9G "4 port" on TDA4xP (Table 4-1 note 7: a cap on the ports a
 *   board uses, any four of the eight): tda4vp88 and tda4ap88 show the
 *   8 ports of tda4vh88: main_cpsw0 num-ports 8, SUBSYSTEM_CONFIG
 *   (0x0c000020) 0x002f0209, DEVICE_FEATURE6 bit 4 CPSW5 set, and each
 *   port's ETH_MAC block (RX_PRI_MAP 0x76543210, PORT_VLAN keeps a write);
 * - am69-sk and aquila-am69*: the AM69 parts (test_am69_parts());
 * - part=tda4vh88 reads as no part=; part= is offered on j784s4-evm,
 *   j742s2-evm (j742s2-evm-test) and the AM69 machines, each with its
 *   own set of parts; a bad value or another set's part stops QEMU
 *   (-dump-vmstate: exit 0 once the machine is made).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "qobject/qlist.h"

#define VP88                "-machine j784s4-evm,offscope-alarm=off," \
                            "part=tda4vp88"
#define VH88                "-machine j784s4-evm,offscope-alarm=off"
#define WKUP_JTAG_USER_ID   0x43000018ULL
#define WKUP_DEVICE_FEATURE(n) (0x43000060ULL + 4 * (n))
#define DDRSS_CFG(i)        (0x02990000ULL + (i) * 0x20000ULL)
#define C7X_L2(k)           (0x64800000ULL + (k) * 0x1000000ULL)
#define CODEC0_VPU          0x04210000ULL
#define CODEC1_VPU          0x04220000ULL
#define AH88                "-machine j784s4-evm,offscope-alarm=off," \
                            "part=tda4ah88"
#define AP88                "-machine j784s4-evm,offscope-alarm=off," \
                            "part=tda4ap88"
#define GPU_CORE_ID         0x4e20000020ULL
#define GPU_CORE_ID_VALUE   0x002400350068031cULL
#define DF1_GPU             (1u << 12)
#define CPSW9G              0x0c000000ULL
#define CPSW9G_SS_CONFIG    (CPSW9G + 0x20)
/* port n's CPSW_NU ETH_MAC block (sheet 70 0x22000 + 0x1000 (n - 1)) */
#define CPSW9G_PN(n, off)   (CPSW9G + 0x22000 + 0x1000 * ((n) - 1) + (off))
#define PN_PORT_VLAN        0x014
#define PN_RX_PRI_MAP       0x020
#define DF6_CPSW5           (1u << 4)
#define AM69SK              "-machine am69-sk,offscope-alarm=off"
#define UFS0_HC             0x04e84000ULL
#define VPAC_BASE(i)        (0x03800000ULL + (i) * 0x400000ULL)

static char *qom_get_str(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': {"
                         " 'path': %s, 'property': %s } }", path, prop);
    char *s = g_strdup(qdict_get_str(r, "return"));

    qobject_unref(r);
    return s;
}

static bool has_object(QTestState *qts, const char *path)
{
    QDict *resp = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                            "{ 'path': %s, 'property': 'type' } }", path);
    bool ok = qdict_haskey(resp, "return");

    qobject_unref(resp);
    return ok;
}

static void test_identity(void)
{
    QTestState *qts = qtest_init(VP88);
    g_autofree char *p = qom_get_str(qts, "/machine", "part");

    g_assert_cmpstr(p, ==, "tda4vp88");
    g_assert_cmphex(qtest_readl(qts, WKUP_JTAG_USER_ID), ==, 0x2bd00005);
    qtest_quit(qts);

    qts = qtest_init(VH88);
    g_free(p);
    p = qom_get_str(qts, "/machine", "part");
    g_assert_cmpstr(p, ==, "tda4vh88");
    g_assert_cmphex(qtest_readl(qts, WKUP_JTAG_USER_ID), ==, 0x2bc00005);
    qtest_quit(qts);

    qts = qtest_init("-machine j784s4-evm,offscope-alarm=off,part=xj784s4");
    g_assert_cmphex(qtest_readl(qts, WKUP_JTAG_USER_ID), ==, 0x2b210005);
    g_assert_true(has_object(qts, "/machine/soc/c7x[3]"));
    qtest_quit(qts);

    /* an explicit -global or efuse= wins over the part's */
    qts = qtest_init(VP88 " -global ti-j784s4.jtag-user-id=0x2bd80005");
    g_assert_cmphex(qtest_readl(qts, WKUP_JTAG_USER_ID), ==, 0x2bd80005);
    qtest_quit(qts);
    qts = qtest_init(VP88 ",efuse=JTAG_USER_ID=0x2b210005");
    g_assert_cmphex(qtest_readl(qts, WKUP_JTAG_USER_ID), ==, 0x2b210005);
    qtest_quit(qts);
}

static void test_device_feature(void)
{
    static const uint32_t vh88[8] = {
        0x000000ff, 0x000f103f, 0x000017fb, 0xf0381731,
        0x0c0f137d, 0x0003ffff, 0x000003b9, 0x003fc000,
    };
    QTestState *qts = qtest_init(VP88);

    for (int n = 0; n < 8; n++) {
        uint32_t want = vh88[n];

        if (n == 1) {
            want &= ~(1u << 19);    /* C71_CORE3 */
        } else if (n == 3) {
            want &= ~(1u << 31);    /* EMIF3 */
        } else if (n == 4) {
            want &= ~(1u << 27);    /* VID_CODEC1 */
        }
        g_assert_cmphex(qtest_readl(qts, WKUP_DEVICE_FEATURE(n)), ==, want);
    }
    g_assert_cmphex(qtest_readl(qts, WKUP_DEVICE_FEATURE(1)), ==, 0x0007103f);
    g_assert_cmphex(qtest_readl(qts, WKUP_DEVICE_FEATURE(3)), ==, 0x70381731);
    g_assert_cmphex(qtest_readl(qts, WKUP_DEVICE_FEATURE(4)), ==, 0x040f137d);
    qtest_quit(qts);

    qts = qtest_init(VH88);
    for (int n = 0; n < 8; n++) {
        g_assert_cmphex(qtest_readl(qts, WKUP_DEVICE_FEATURE(n)), ==,
                        vh88[n]);
    }
    qtest_quit(qts);

    /* a board's own fuses (efuse=) win over the part's */
    qts = qtest_init(VP88 ",efuse=DEVICE_FEATURE1=0x000f103f");
    g_assert_cmphex(qtest_readl(qts, WKUP_DEVICE_FEATURE(1)), ==, 0x000f103f);
    g_assert_cmphex(qtest_readl(qts, WKUP_DEVICE_FEATURE(3)), ==, 0x70381731);
    qtest_quit(qts);
}

static void test_c7x(void)
{
    QTestState *qts = qtest_init(VP88);

    g_assert_true(has_object(qts, "/machine/soc/c7x[0]"));
    g_assert_true(has_object(qts, "/machine/soc/c7x[2]"));
    g_assert_false(has_object(qts, "/machine/soc/c7x[3]"));
    qtest_writel(qts, C7X_L2(2), 0x12345678);
    g_assert_cmphex(qtest_readl(qts, C7X_L2(2)), ==, 0x12345678);
    qtest_writel(qts, C7X_L2(3), 0x12345678);
    g_assert_cmphex(qtest_readl(qts, C7X_L2(3)), ==, 0);
    qtest_quit(qts);

    qts = qtest_init(VH88);
    g_assert_true(has_object(qts, "/machine/soc/c7x[3]"));
    qtest_writel(qts, C7X_L2(3), 0x12345678);
    g_assert_cmphex(qtest_readl(qts, C7X_L2(3)), ==, 0x12345678);
    qtest_quit(qts);
}

static void test_ddrss(void)
{
    QTestState *qts = qtest_init(VP88);

    for (int i = 0; i < 4; i++) {
        qtest_writel(qts, DDRSS_CFG(i), 0xb00);
    }
    /* DENALI_CTL_0: the controller's ID in 31:16 (j784s4-r5spl-test) */
    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(qtest_readl(qts, DDRSS_CFG(i)), ==, 0x10460b00);
    }
    g_assert_cmphex(qtest_readl(qts, DDRSS_CFG(3)), ==, 0);
    qtest_quit(qts);

    qts = qtest_init(VH88);
    for (int i = 0; i < 4; i++) {
        qtest_writel(qts, DDRSS_CFG(i), 0xb00);
        g_assert_cmphex(qtest_readl(qts, DDRSS_CFG(i)), ==, 0x10460b00);
    }
    qtest_quit(qts);
}

static void test_codec(void)
{
    QTestState *qts = qtest_init(VP88);
    g_autofree char *c = NULL;

    /*
     * CODEC0's host interface is the ti-k3-wave521 model (product code
     * at +0x1044); CODEC1's window is not named: the catch-all map.
     */
    g_assert_cmphex(qtest_readl(qts, CODEC0_VPU + 0x1044), ==, 0x521c);
    g_assert_cmphex(qtest_readl(qts, CODEC1_VPU + 0x1044), ==, 0);
    qtest_readl(qts, CODEC1_VPU);
    c = qom_get_str(qts, "/machine/soc", "unmodelled-counts");
    if (strstr(c, "vpu1")) {
        g_printerr("%s\n", c);
    }
    g_assert_null(strstr(c, "vpu1"));
    qtest_quit(qts);

    qts = qtest_init(VH88);
    g_assert_cmphex(qtest_readl(qts, CODEC0_VPU + 0x1044), ==, 0x521c);
    g_assert_cmphex(qtest_readl(qts, CODEC1_VPU + 0x1044), ==, 0x521c);
    qtest_quit(qts);
}

/*
 * part=@cut (no GPU) against part=@full: the identity, every
 * DEVICE_FEATURE word the same but DEVICE_FEATURE1's GPU bit, the GPU
 * wrapper only on @full, the rest of @full's cuts (C71SS3) kept.
 */
static void check_gpu_cut(const char *cut, const char *full,
                          const char *name, uint32_t jtag, uint32_t df1)
{
    QTestState *a = qtest_init(cut);
    QTestState *b = qtest_init(full);
    g_autofree char *p = qom_get_str(a, "/machine", "part");

    g_assert_cmpstr(p, ==, name);
    g_assert_cmphex(qtest_readl(a, WKUP_JTAG_USER_ID), ==, jtag);
    g_assert_cmphex(qtest_readl(a, WKUP_DEVICE_FEATURE(1)), ==, df1);
    g_assert_cmphex(qtest_readl(b, WKUP_DEVICE_FEATURE(1)), ==,
                    df1 | DF1_GPU);
    for (int n = 0; n < 8; n++) {
        uint32_t want = qtest_readl(b, WKUP_DEVICE_FEATURE(n));

        g_assert_cmphex(qtest_readl(a, WKUP_DEVICE_FEATURE(n)), ==,
                        n == 1 ? want & ~DF1_GPU : want);
    }

    g_assert_false(has_object(a, "/machine/soc/gpu"));
    g_assert_cmphex(qtest_readl(a, GPU_CORE_ID), ==, 0);
    g_assert_cmphex(qtest_readl(a, GPU_CORE_ID + 4), ==, 0);
    g_assert_true(has_object(b, "/machine/soc/gpu"));
    g_assert_cmphex(qtest_readq(b, GPU_CORE_ID), ==, GPU_CORE_ID_VALUE);

    g_assert_cmpint(has_object(a, "/machine/soc/c7x[3]"), ==,
                    has_object(b, "/machine/soc/c7x[3]"));
    g_assert_true(has_object(a, "/machine/soc/codec0"));
    qtest_quit(b);
    qtest_quit(a);
}

static void test_gpu_cut(void)
{
    check_gpu_cut(AH88, VH88, "tda4ah88", 0x2bc80005, 0x000f003f);
    check_gpu_cut(AP88, VP88, "tda4ap88", 0x2bd80005, 0x0007003f);
}

/*
 * CPSW9G on part=@name shows the same 8 ports as on tda4vh88: TDA4xP's
 * "4 port" limits a board's use, no register differs (SPRSP79D Table
 * 4-1 note 7; a HW-VERIFY in hw/arm/ti-j784s4.c).
 */
static void check_cpsw_ports(const char *args, const char *name)
{
    QTestState *a = qtest_init(args);
    QTestState *b = qtest_init(VH88);
    g_autofree char *p = qom_get_str(a, "/machine", "part");
    QDict *r;

    g_assert_cmpstr(p, ==, name);
    r = qtest_qmp(a, "{ 'execute': 'qom-get', 'arguments': {"
                  " 'path': '/machine/soc/main_cpsw0',"
                  " 'property': 'num-ports' } }");
    g_assert_cmpint(qdict_get_int(r, "return"), ==, 8);
    qobject_unref(r);

    g_assert_cmphex(qtest_readl(a, CPSW9G_SS_CONFIG), ==, 0x002f0209);
    g_assert_cmphex(qtest_readl(b, CPSW9G_SS_CONFIG), ==, 0x002f0209);
    g_assert_cmphex(qtest_readl(a, WKUP_DEVICE_FEATURE(6)) & DF6_CPSW5, ==,
                    DF6_CPSW5);
    g_assert_cmphex(qtest_readl(a, WKUP_DEVICE_FEATURE(6)), ==,
                    qtest_readl(b, WKUP_DEVICE_FEATURE(6)));
    for (int n = 1; n <= 8; n++) {
        g_assert_cmphex(qtest_readl(a, CPSW9G_PN(n, PN_RX_PRI_MAP)), ==,
                        0x76543210);
        g_assert_cmphex(qtest_readl(b, CPSW9G_PN(n, PN_RX_PRI_MAP)), ==,
                        0x76543210);
        qtest_writel(a, CPSW9G_PN(n, PN_PORT_VLAN), 0x100 + n);
        qtest_writel(b, CPSW9G_PN(n, PN_PORT_VLAN), 0x100 + n);
        g_assert_cmphex(qtest_readl(a, CPSW9G_PN(n, PN_PORT_VLAN)), ==,
                        0x100 + n);
        g_assert_cmphex(qtest_readl(a, CPSW9G_PN(n, PN_PORT_VLAN)), ==,
                        qtest_readl(b, CPSW9G_PN(n, PN_PORT_VLAN)));
    }
    qtest_quit(b);
    qtest_quit(a);
}

static void test_cpsw_ports(void)
{
    check_cpsw_ports(VP88, "tda4vp88");
    check_cpsw_ports(AP88, "tda4ap88");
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
    QTestState *qts = qtest_init(VP88);

    g_assert_cmpint(cpu_count(qts), ==, 8);
    g_assert_true(has_object(qts, "/machine/soc/a72[7]"));
    g_assert_true(has_object(qts, "/machine/soc/serdes2"));
    qtest_quit(qts);
}

static bool has_prop(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-list', 'arguments': "
                         "{ 'path': %s } }", path);
    QList *l = qdict_get_qlist(r, "return");
    QListEntry *e;
    bool found = false;

    QLIST_FOREACH_ENTRY(l, e) {
        QDict *d = qobject_to(QDict, qlist_entry_obj(e));

        found |= !strcmp(qdict_get_str(d, "name"), prop);
    }
    qobject_unref(r);
    return found;
}

/*
 * The AM69 parts on am69-sk and aquila-am69* (data sheet SPRSP92F Table
 * 4-1, PKG 5): am69a98 (JTAG_USER_ID 0x2be00005), am69a78 (0x2be20005,
 * no GPU) and am6958 (0x2be30005, no C7x/MMA, DMPAC or VPAC), all without
 * UFS: DEVICE_FEATURE1/4/6 bits clear (inferred, a HW-VERIFY in
 * hw/arm/ti-j784s4.c), no ufs0/ufs0-wrapper, gpu, c7x[*], vpac0/1 objects
 * where cut, their windows reading 0; the default (no part=) tda4vh88 as
 * before, with UFS.
 * part=@name on @machine: its JTAG_USER_ID, all eight DEVICE_FEATURE
 * words (tda4vh88's but for @df1, @df4 and @df6), and the blocks it has.
 */
static void check_am69_part(const char *machine, const char *name,
                            uint32_t jtag, uint32_t df1, uint32_t df4,
                            uint32_t df6, bool gpu, bool vision, bool ufs)
{
    static const uint32_t vh88[8] = {
        0x000000ff, 0x000f103f, 0x000017fb, 0xf0381731,
        0x0c0f137d, 0x0003ffff, 0x000003b9, 0x003fc000,
    };
    QTestState *qts = qtest_initf("-machine %s,offscope-alarm=off%s%s",
                                  machine, name ? ",part=" : "",
                                  name ? name : "");
    g_autofree char *p = qom_get_str(qts, "/machine", "part");

    g_assert_cmpstr(p, ==, name ? name : "tda4vh88");
    g_assert_cmphex(qtest_readl(qts, WKUP_JTAG_USER_ID), ==, jtag);
    for (int n = 0; n < 8; n++) {
        uint32_t want = n == 1 ? df1 : n == 4 ? df4 : n == 6 ? df6 : vh88[n];

        g_assert_cmphex(qtest_readl(qts, WKUP_DEVICE_FEATURE(n)), ==, want);
    }
    g_assert_cmpint(has_object(qts, "/machine/soc/ufs0"), ==, ufs);
    g_assert_cmpint(has_object(qts, "/machine/soc/ufs0-wrapper"), ==, ufs);
    if (!ufs) {
        g_assert_cmphex(qtest_readl(qts, UFS0_HC), ==, 0);
    }
    g_assert_cmpint(has_object(qts, "/machine/soc/gpu"), ==, gpu);
    for (int k = 0; k < 4; k++) {
        g_autofree char *c = g_strdup_printf("/machine/soc/c7x[%d]", k);

        g_assert_cmpint(has_object(qts, c), ==, vision);
    }
    g_assert_cmpint(has_object(qts, "/machine/soc/vpac0"), ==, vision);
    g_assert_cmpint(has_object(qts, "/machine/soc/vpac1"), ==, vision);
    qtest_writel(qts, C7X_L2(0), 0x12345678);
    g_assert_cmphex(qtest_readl(qts, C7X_L2(0)), ==, vision ? 0x12345678 : 0);
    if (!vision) {
        g_assert_cmphex(qtest_readl(qts, VPAC_BASE(0)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, VPAC_BASE(1)), ==, 0);
    }
    g_assert_true(has_object(qts, "/machine/soc/codec1"));
    qtest_quit(qts);
}

static void test_am69_parts(void)
{
    /* the default, as before: tda4vh88, UFS kept */
    check_am69_part("am69-sk", NULL, 0x2bc00005, 0x000f103f, 0x0c0f137d,
                    0x000003b9, true, true, true);
    check_am69_part("am69-sk", "tda4vh88", 0x2bc00005, 0x000f103f,
                    0x0c0f137d, 0x000003b9, true, true, true);
    check_am69_part("am69-sk", "am69a98", 0x2be00005, 0x000f103f,
                    0x0c0f137d, 0x000003b8, true, true, false);
    check_am69_part("am69-sk", "am69a78", 0x2be20005, 0x000f003f,
                    0x0c0f137d, 0x000003b8, false, true, false);
    check_am69_part("am69-sk", "am6958", 0x2be30005, 0x0000103f,
                    0x0c00137d, 0x000003b8, true, false, false);
    check_am69_part("aquila-am69-dev", NULL, 0x2bc00005, 0x000f103f,
                    0x0c0f137d, 0x000003b9, true, true, true);
    check_am69_part("aquila-am69-dev", "am69a98", 0x2be00005, 0x000f103f,
                    0x0c0f137d, 0x000003b8, true, true, false);
    check_am69_part("aquila-am69-clover", "am6958", 0x2be30005, 0x0000103f,
                    0x0c00137d, 0x000003b8, true, false, false);
}

/* part=tda4vh88 reads as the default; part= on j784s4-evm, j742s2-evm */
static void test_default_part(void)
{
    QTestState *a = qtest_init(VH88);
    QTestState *b = qtest_init(VH88 ",part=tda4vh88");

    g_assert_cmphex(qtest_readl(b, WKUP_JTAG_USER_ID), ==,
                    qtest_readl(a, WKUP_JTAG_USER_ID));
    for (int n = 0; n < 8; n++) {
        g_assert_cmphex(qtest_readl(b, WKUP_DEVICE_FEATURE(n)), ==,
                        qtest_readl(a, WKUP_DEVICE_FEATURE(n)));
    }
    g_assert_true(has_prop(a, "/machine", "part"));
    qtest_quit(b);
    qtest_quit(a);

    a = qtest_init("-machine j742s2-evm,offscope-alarm=off");
    g_assert_true(has_prop(a, "/machine", "part"));
    qtest_quit(a);
    a = qtest_init(AM69SK);
    g_assert_true(has_prop(a, "/machine", "part"));
    qtest_quit(a);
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

static void test_refused(void)
{
    g_autofree char *e0 = NULL, *e1 = NULL, *e2 = NULL;
    g_autofree char *e3 = NULL, *e4 = NULL, *e5 = NULL, *e6 = NULL;

    /* the control: the same command line is made and left (exit 0) */
    g_assert_cmpint(run_machine("j784s4-evm,part=tda4vp88", &e0), ==, 0);
    g_assert_cmpint(run_machine("j784s4-evm,part=tda4vp99", &e1), !=, 0);
    g_assert_nonnull(strstr(e1, "part must be tda4vh88, tda4ah88, "
                            "tda4vp88, tda4ap88 or xj784s4"));
    g_assert_cmpint(run_machine("j742s2-evm,part=tda4vp88", &e2), !=, 0);
    g_assert_nonnull(strstr(e2, "part"));
    /* the AM69 machines take only the AM69 set, j784s4-evm none of it */
    g_assert_cmpint(run_machine("am69-sk,part=am69a98", &e3), ==, 0);
    g_assert_cmpint(run_machine("am69-sk,part=tda4vp88", &e4), !=, 0);
    g_assert_nonnull(strstr(e4, "part must be tda4vh88, am69a98, am69a78 "
                            "or am6958"));
    g_assert_cmpint(run_machine("aquila-am69-dev,part=tda4ah88", &e5), !=,
                    0);
    g_assert_nonnull(strstr(e5, "part must be tda4vh88, am69a98, am69a78 "
                            "or am6958"));
    g_assert_cmpint(run_machine("j784s4-evm,part=am69a98", &e6), !=, 0);
    g_assert_nonnull(strstr(e6, "part must be tda4vh88, tda4ah88, "
                            "tda4vp88, tda4ap88 or xj784s4"));
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-tda4vp88/identity", test_identity);
    qtest_add_func("/j784s4-tda4vp88/device-feature", test_device_feature);
    qtest_add_func("/j784s4-tda4vp88/c7x", test_c7x);
    qtest_add_func("/j784s4-tda4vp88/ddrss", test_ddrss);
    qtest_add_func("/j784s4-tda4vp88/codec", test_codec);
    qtest_add_func("/j784s4-tda4vp88/cpus", test_cpus);
    qtest_add_func("/j784s4-tda4vp88/gpu-cut", test_gpu_cut);
    qtest_add_func("/j784s4-tda4vp88/cpsw-ports", test_cpsw_ports);
    qtest_add_func("/j784s4-tda4vp88/am69-parts", test_am69_parts);
    qtest_add_func("/j784s4-tda4vp88/default-part", test_default_part);
    qtest_add_func("/j784s4-tda4vp88/refused", test_refused);
    return g_test_run();
}
