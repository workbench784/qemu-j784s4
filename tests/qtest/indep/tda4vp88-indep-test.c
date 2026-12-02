/*
 * Independent qtests, task VP-8: the TDA4VP88 part of the J784S4 family.
 * Written from TI's documents only (the test writer reads TI's manual,
 * not the model), never from the model.
 *
 * Sources:
 *  - SPRSP79D, TDA4VH-Q1/TDA4AH-Q1/TDA4VP-Q1/TDA4AP-Q1 data sheet (Rev. D):
 *    section 1 Features (package), Table 4-1 Device Comparison and its
 *    notes (4), (5), (6), (10); Table 6-1 note (3) (1x VENCDEC);
 *  - SPRUJ52E, J784S4 TRM: 1.3 Table 1-2 Device Identification Mapping,
 *    5.1.2.13 Feature Registers, 2.1 Table 2-1 (WIZ16B8M4CT3_2 region);
 *  - register workbook J784S4_Registers_Public_20250808: sheets
 *    76_CTRL_MMR0 (JTAGID, JTAG_USER_ID, DEVICE_FEATURE0..7),
 *    31_COMPUTE_CLUSTER0_C71SS0 (DRU_dru_pid), 79_DDRSS0 (SS_ID_REV_REG),
 *    70_cpsw_9xuss_j7am0 (CPSW_ID_VER_REG), 250_wiz16b8m4ct3_0 (MOD_VER).
 *
 * How "absent" is observed: by TRM 5.1.2.13 the DEVICE_FEATUREx registers
 * report, per module or feature of the device, whether it is enabled.  That is the only observable TI
 * documents.  TI says nothing about what a disabled module's register
 * window does (no error, no read-as-zero statement), so no case reads the
 * C71SS3, DDRSS3 or CODEC1 windows.  The DEVICE_FEATUREx field values are
 * "X" (efuse) on sheet 76 for every part, so the per-part bits below are
 * inferences from Table 4-1 and are skipped until a board read (VP-7).
 *
 * Machine: "-machine j784s4-evm," PART_OPT.  The property name is a
 * proposal (one #define).  When the machine has no such property every
 * TDA4VP88 case skips with SKIP_NO_PART; the default-machine control cases
 * always run.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"
#include "qobject/qdict.h"
#include "qobject/qlist.h"

#define MACHINE             "j784s4-evm"
#define PART_PROP           "part"
#define PART_OPT            PART_PROP "=tda4vp88"
#define SKIP_NO_PART        "model lacks part=tda4vp88 (fixer VP-1..6 pending)"
#define SKIP_FEATURES       "DEVICE_FEATURE values not published by TI; " \
                            "awaiting a board read (VP-7)"
/* set to 1 once VP-7 has read DEVICE_FEATUREx on a TDA4VP88 board */
#define DEVICE_FEATURE_PUBLISHED 0

/* TRM Table 1-2 / sheet 76 CTRL_MMR_CFG0_JTAGID, WKUP_CTRL_MMR0 + 14h */
#define JTAGID              0x43000014u
/* TRM Table 1-2 / sheet 76 CTRL_MMR_CFG0_JTAG_USER_ID, WKUP_CTRL_MMR0 + 18h */
#define JTAG_USER_ID        0x43000018u
/* sheet 76 CTRL_MMR_CFG0_DEVICE_FEATURE0, WKUP_CTRL_MMR0 + 60h; n at + 4n */
#define DEVICE_FEATURE(n)   (0x43000060u + 4u * (n))

/*
 * TRM Table 1-2: VARIANT [31:28] 0x0, PARTNO [27:12] 0xBB80, MFG [11:1]
 * 0x17, LSB [0] 1; sheet 76 JTAGID reset BB8002Fh.
 */
#define JTAGID_VALUE        0x0bb8002fu
/* SPRSP79D Table 4-1, JTAG_USER_ID[31:16] DEVICE_ID, column TDA4VP88 */
#define DEVICE_ID_TDA4VP88  0x2bd0u
/* SPRSP79D Table 4-1 note (10): XJ784S4 superset DEVICE_ID */
#define DEVICE_ID_SUPERSET  0x2b21u
/* SPRSP79D Table 4-1, DEVICE_ID column TDA4VH88 (every feature present) */
#define DEVICE_ID_TDA4VH88  0x2bc0u
/* TRM Table 1-2, JTAG_USER_ID [2:0] PKG: 0x5 = J784S4 in ALY 31 mm */
#define PKG_ALY             0x5u

/* SPRSP79D Table 4-1, "Arm Cortex-A72 ... Octal Core" (all four parts) */
#define N_A72               8

/* sheet 31 DRU_dru_pid, offset 0, reset 662C0902h (63:32 reserved 0) */
#define DRU_PID_VALUE       0x662c0902ull
/* sheet 79 emif_ew_sscfg_SS_ID_REV_REG, offset 0, MOD_ID [31:16] 6804h */
#define DDRSS_MOD_ID        0x6804u
/* sheet 70 CPSW_NU_CPSW_ID_VER_REG at 0x20000, IDENT [31:16] 6BA8h */
#define CPSW9G_BASE         0x0c000000ull
#define CPSW_ID_VER         0x20000u
#define CPSW_IDENT          0x6ba8u
/*
 * sheet 250 WIZ_CONFIG_MOD_VER at 400h: SCHEME [31:30] 1, BU [29:28] 2,
 * MODULE_ID [27:16] 98Ah; instance wiz16b8m4ct3_2 at 0502 0400h, region
 * WIZ16B8M4CT3_2 0x0005020000 in TRM Table 2-1.
 */
#define SERDES2_BASE        0x05020000ull
#define WIZ_MOD_VER         0x400u

/* sheet 31 instances: C71SSn DRU at 68A0 0000h + n * 0100 0000h */
static const uint64_t c71_dru[] = { 0x68a00000, 0x69a00000, 0x6aa00000 };
/* sheet 79 instances: DDRSS0/1/2 at 0298/029A/029C 0000h */
static const uint64_t ddrss[] = { 0x02980000, 0x029a0000, 0x029c0000 };

/* ---------------------------------------------------------------- start */

static int part_known = -1;     /* -1 unknown, 0 no property, 1 present */

/*
 * Black-box probe: does the machine have a PART_PROP property?  qom-list on
 * /machine of a default instance lists its properties.
 */
static bool part_supported(void)
{
    if (part_known < 0) {
        QTestState *qts = qtest_init("-machine " MACHINE);
        QDict *rsp = qtest_qmp(qts, "{ 'execute': 'qom-list', 'arguments': "
                               "{ 'path': '/machine' } }");
        QList *l = qdict_get_qlist(rsp, "return");
        QListEntry *e;

        part_known = 0;
        g_assert(l);
        QLIST_FOREACH_ENTRY(l, e) {
            QDict *p = qobject_to(QDict, qlist_entry_obj(e));

            if (!strcmp(qdict_get_str(p, "name"), PART_PROP)) {
                part_known = 1;
            }
        }
        qobject_unref(rsp);
        qtest_quit(qts);
    }
    return part_known == 1;
}

/* the TDA4VP88 machine, or NULL after g_test_skip */
static QTestState *start_vp88(void)
{
    if (!part_supported()) {
        g_test_skip(SKIP_NO_PART);
        return NULL;
    }
    return qtest_init("-machine " MACHINE "," PART_OPT);
}

/* opaque of the shared cases: false = default machine, true = TDA4VP88 */
static QTestState *start_for(const void *opaque)
{
    return opaque ? start_vp88() : qtest_init("-machine " MACHINE);
}

/* ------------------------------------------------------------- identity */

/* TRM Table 1-2 JTAGID: the same value for J784S4 and J742S2 */
static void test_jtagid(const void *opaque)
{
    QTestState *qts = start_for(opaque);

    if (!qts) {
        return;
    }
    /* TRM Table 1-2 + sheet 76 JTAGID reset BB8002Fh */
    g_assert_cmphex(qtest_readl(qts, JTAGID), ==, JTAGID_VALUE);
    qtest_quit(qts);
}

/* JTAG_USER_ID[31:16] DEVICE_ID of TDA4VP88 */
static void test_vp88_device_id(void)
{
    QTestState *qts = start_vp88();

    if (!qts) {
        return;
    }
    /* SPRSP79D Table 4-1: TDA4VP88 DEVICE_ID 0x2BD0 */
    g_assert_cmphex(qtest_readl(qts, JTAG_USER_ID) >> 16, ==,
                    DEVICE_ID_TDA4VP88);
    qtest_quit(qts);
}

/* JTAG_USER_ID[2:0] PKG of TDA4VP88 (shared case for the default too) */
static void test_pkg(const void *opaque)
{
    QTestState *qts = start_for(opaque);

    if (!qts) {
        return;
    }
    /*
     * TRM Table 1-2: PKG 0x5 = ALY 31 mm; SPRSP79D section 1 Features: the
     * part's only package is the 31 mm x 31 mm ALY FCBGA.
     */
    g_assert_cmphex(qtest_readl(qts, JTAG_USER_ID) & 7, ==, PKG_ALY);
    qtest_quit(qts);
}

/*
 * HW-VERIFY(tda4vp88): JTAG_USER_ID[15:3] read 0, so the word is 2BD00005h;
 * TI: sheet 76 gives [15:0] RESERVED reset "X", Table 1-2 defines only
 * [31:16] and [2:0]; check: on a TDA4VP88 board read 0x43000018 (devmem2
 * 0x43000018 w) and compare with 0x2BD00005.
 */
static void test_vp88_user_id_word(void)
{
    QTestState *qts = start_vp88();

    if (!qts) {
        return;
    }
    /* SPRSP79D Table 4-1 0x2BD0 << 16 | TRM Table 1-2 PKG 0x5 */
    g_assert_cmphex(qtest_readl(qts, JTAG_USER_ID), ==,
                    (DEVICE_ID_TDA4VP88 << 16) | PKG_ALY);
    qtest_quit(qts);
}

/*
 * Control: without the part option the identity is that of a part with
 * every Table 4-1 feature, and not TDA4VP88's.
 * HW-VERIFY(tda4vp88): the default machine is the XJ784S4 superset (0x2B21)
 * or TDA4VH88 (0x2BC0, whose Table 4-1 column has every feature: quad C7,
 * DDRSS0-3, GPU, 960 MP/s, 8-port CPSW9G); TI: SPRSP79D Table 4-1 and note
 * (10), TRM Table 1-2 "Various"; which one the J784S4 EVM carries is not
 * in these documents; check: on the J784S4 EVM read 0x43000018 bits 31:16.
 */
static void test_default_device_id(void)
{
    QTestState *qts = qtest_init("-machine " MACHINE);
    uint32_t id = qtest_readl(qts, JTAG_USER_ID) >> 16;

    g_test_message("default DEVICE_ID 0x%04x", id);
    /* SPRSP79D Table 4-1 note (10) 0x2B21, or Table 4-1 TDA4VH88 0x2BC0 */
    g_assert_true(id == DEVICE_ID_SUPERSET || id == DEVICE_ID_TDA4VH88);
    /* SPRSP79D Table 4-1: not TDA4VP88's 0x2BD0 */
    g_assert_cmphex(id, !=, DEVICE_ID_TDA4VP88);
    qtest_quit(qts);
}

/* ---------------------------------------------------------- present */

/* number of CPUs whose QOM type names the Cortex-A72 */
static int count_a72(QTestState *qts)
{
    QDict *rsp = qtest_qmp(qts, "{ 'execute': 'query-cpus-fast' }");
    QList *l = qdict_get_qlist(rsp, "return");
    QListEntry *e;
    int n = 0;

    g_assert(l);
    QLIST_FOREACH_ENTRY(l, e) {
        QDict *c = qobject_to(QDict, qlist_entry_obj(e));
        QDict *t = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                             "{ 'path': %s, 'property': 'type' } }",
                             qdict_get_str(c, "qom-path"));

        if (strstr(qdict_get_try_str(t, "return") ?: "", "cortex-a72")) {
            n++;
        }
        qobject_unref(t);
    }
    qobject_unref(rsp);
    return n;
}

static void test_a72_cores(const void *opaque)
{
    QTestState *qts = start_for(opaque);

    if (!qts) {
        return;
    }
    /* SPRSP79D Table 4-1: Arm Cortex-A72 "Octal Core" in every column */
    g_assert_cmpint(count_a72(qts), ==, N_A72);
    qtest_quit(qts);
}

/* C71SS0..2: TDA4VP88 is "Tri Core" C7 DSP (Table 4-1) */
static void test_c71_present(const void *opaque)
{
    QTestState *qts = start_for(opaque);

    if (!qts) {
        return;
    }
    for (int i = 0; i < ARRAY_SIZE(c71_dru); i++) {
        /* sheet 31 DRU_dru_pid reset 662C0902h at C71SSi */
        g_assert_cmphex(qtest_readq(qts, c71_dru[i]), ==, DRU_PID_VALUE);
    }
    qtest_quit(qts);
}

/* DDRSS0..2: 32-b w/ inline ECC on TDA4VP88 (Table 4-1) */
static void test_ddrss_present(const void *opaque)
{
    QTestState *qts = start_for(opaque);

    if (!qts) {
        return;
    }
    for (int i = 0; i < ARRAY_SIZE(ddrss); i++) {
        /* sheet 79 SS_ID_REV_REG MOD_ID [31:16] 6804h at DDRSSi */
        g_assert_cmphex(qtest_readl(qts, ddrss[i]) >> 16, ==, DDRSS_MOD_ID);
    }
    qtest_quit(qts);
}

/* CPSW9G: "4 port SERDES" on TDA4VP88 (Table 4-1, note (7)) */
static void test_cpsw9g_present(const void *opaque)
{
    QTestState *qts = start_for(opaque);

    if (!qts) {
        return;
    }
    /* sheet 70 CPSW_NU_CPSW_ID_VER_REG (0x20000) IDENT [31:16] 6BA8h */
    g_assert_cmphex(qtest_readl(qts, CPSW9G_BASE + CPSW_ID_VER) >> 16, ==,
                    CPSW_IDENT);
    qtest_quit(qts);
}

/*
 * SERDES2: Table 4-1 note (6) removes SERDES2 only from the 27 mm package;
 * TDA4VP-Q1 comes in the 31 mm ALY package only (section 1 Features).
 */
static void test_serdes2_present(const void *opaque)
{
    QTestState *qts = start_for(opaque);
    uint32_t v;

    if (!qts) {
        return;
    }
    v = qtest_readl(qts, SERDES2_BASE + WIZ_MOD_VER);
    g_assert_cmphex(v >> 30, ==, 1);                /* sheet 250 SCHEME 1h */
    g_assert_cmphex((v >> 28) & 3, ==, 2);          /* sheet 250 BU 2h */
    g_assert_cmphex((v >> 16) & 0xfff, ==, 0x98a);  /* sheet 250 MODULE_ID */
    qtest_quit(qts);
}

/* ---------------------------------------------- DEVICE_FEATURE (skipped) */

/*
 * TRM 5.1.2.13: DEVICE_FEATUREx say which modules are enabled.  Sheet 76
 * gives every field reset "X" (efuse); the expected bits below are the test
 * writer's reading of SPRSP79D Table 4-1, not TI's published values.
 */
static QTestState *start_features(void)
{
    if (!DEVICE_FEATURE_PUBLISHED) {
        /* TODO(VP-7): remove when a TDA4VP88 board read confirms the bits */
        g_test_skip(SKIP_FEATURES);
        return NULL;
    }
    return start_vp88();
}

/* A72: "Octal Core" -> MPU_CLUSTER0/1_CORE0..3 all set */
static void test_feat_a72(void)
{
    QTestState *qts = start_features();

    if (!qts) {
        return;
    }
    /* sheet 76 DEVICE_FEATURE0 [7:0] MPU_CLUSTERc_COREn; Table 4-1 Octal */
    g_assert_cmphex(qtest_readl(qts, DEVICE_FEATURE(0)) & 0xff, ==, 0xff);
    qtest_quit(qts);
}

/*
 * C7x: "Tri Core" -> C71_CORE0..2 set, C71_CORE3 clear.
 * HW-VERIFY(tda4vp88): the disabled C7x is C71SS3 (core 3); TI: Table 4-1
 * gives a count ("Tri Core") only; check: read 0x43000064 bits 19:16 on a
 * TDA4VP88 board, expect 7h.
 */
static void test_feat_c71(void)
{
    QTestState *qts = start_features();

    if (!qts) {
        return;
    }
    /* sheet 76 DEVICE_FEATURE1 [19:16] C71_CORE3..0; Table 4-1 Tri Core */
    g_assert_cmphex((qtest_readl(qts, DEVICE_FEATURE(1)) >> 16) & 0xf, ==,
                    0x7);
    qtest_quit(qts);
}

/*
 * DDR: DDRSS0..2 yes, DDRSS3 "No" -> EMIF0..2 set, EMIF3 clear.
 * HW-VERIFY(tda4vp88): DEVICE_FEATURE3 EMIFn stands for DDRSSn; TI: sheet
 * 76 names EMIF0..3, Table 4-1 names DDRSS0..3; check: read 0x4300006C
 * bits 31:28 on a TDA4VP88 board, expect 7h.
 */
static void test_feat_ddr(void)
{
    QTestState *qts = start_features();

    if (!qts) {
        return;
    }
    /* sheet 76 DEVICE_FEATURE3 [31:28] EMIF3..0; Table 4-1 DDRSS3 "No" */
    g_assert_cmphex(qtest_readl(qts, DEVICE_FEATURE(3)) >> 28, ==, 0x7);
    qtest_quit(qts);
}

/* SERDES2 enabled (ALY package, Table 4-1 note (6)) */
static void test_feat_serdes2(void)
{
    QTestState *qts = start_features();

    if (!qts) {
        return;
    }
    /* sheet 76 DEVICE_FEATURE3 [10] SERDES2 */
    g_assert_cmphex(qtest_readl(qts, DEVICE_FEATURE(3)) & BIT(10), ==,
                    BIT(10));
    qtest_quit(qts);
}

/*
 * Codec: 480 MP/s = "1x VENCDEC module" (Table 6-1 note (3)) -> CODEC0 set,
 * CODEC1 clear.
 * HW-VERIFY(tda4vp88): the disabled codec is CODEC1; TI: Table 4-1 and
 * Table 6-1 note (3) give a throughput and a count only; check: read
 * 0x43000070 bits 27:26 on a TDA4VP88 board, expect 1h.
 */
static void test_feat_codec(void)
{
    QTestState *qts = start_features();

    if (!qts) {
        return;
    }
    /* sheet 76 DEVICE_FEATURE4 [27] VID_CODEC1, [26] VID_CODEC0 */
    g_assert_cmphex((qtest_readl(qts, DEVICE_FEATURE(4)) >> 26) & 3, ==, 1);
    qtest_quit(qts);
}

/* CPSW9G present ("4 port SERDES", Table 4-1) */
static void test_feat_cpsw9g(void)
{
    QTestState *qts = start_features();

    if (!qts) {
        return;
    }
    /* sheet 76 DEVICE_FEATURE6 [4] CPSW5 "8 Channel Q/SGMII Ethernet switch" */
    g_assert_cmphex(qtest_readl(qts, DEVICE_FEATURE(6)) & BIT(4), ==, BIT(4));
    qtest_quit(qts);
}

/* ------------------------------------------------------------------ main */

static void add_both(const char *name, GTestDataFunc fn)
{
    g_autofree char *d = g_strdup_printf("tda4vp88-indep/default/%s", name);
    g_autofree char *v = g_strdup_printf("tda4vp88-indep/vp88/%s", name);

    qtest_add_data_func(d, NULL, fn);
    qtest_add_data_func(v, (void *)1, fn);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    if (!qtest_has_machine(MACHINE)) {
        g_test_skip("machine " MACHINE " not built");
        return g_test_run();
    }

    add_both("ident/jtagid", test_jtagid);
    add_both("ident/pkg", test_pkg);
    qtest_add_func("tda4vp88-indep/default/ident/device-id",
                   test_default_device_id);
    qtest_add_func("tda4vp88-indep/vp88/ident/device-id",
                   test_vp88_device_id);
    qtest_add_func("tda4vp88-indep/vp88/ident/user-id-word",
                   test_vp88_user_id_word);

    add_both("present/a72x8", test_a72_cores);
    add_both("present/c71ss0-2", test_c71_present);
    add_both("present/ddrss0-2", test_ddrss_present);
    add_both("present/cpsw9g", test_cpsw9g_present);
    add_both("present/serdes2", test_serdes2_present);

    qtest_add_func("tda4vp88-indep/vp88/feature/a72", test_feat_a72);
    qtest_add_func("tda4vp88-indep/vp88/feature/c71ss3-off", test_feat_c71);
    qtest_add_func("tda4vp88-indep/vp88/feature/ddrss3-off", test_feat_ddr);
    qtest_add_func("tda4vp88-indep/vp88/feature/codec1-off", test_feat_codec);
    qtest_add_func("tda4vp88-indep/vp88/feature/serdes2", test_feat_serdes2);
    qtest_add_func("tda4vp88-indep/vp88/feature/cpsw9g", test_feat_cpsw9g);

    return g_test_run();
}
