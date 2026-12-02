/*
 * QTest: J784S4 UFS0 host controller (cdns-ufshc) and its subsystem
 * wrapper (ti-j721e-ufs-ss), no UFS device on the link
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Reset values from TI's register workbook J784S4_Registers_Public_20250808
 * sheet 244_UFS0; sequences from TRM SPRUJ52E 12.3.7.4.1.2 and TI's Linux
 * 11.02.18 drivers/ufs (ti-j721e-ufs.c, cdns-pltfrm.c, ufshcd.c).
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "qobject/qlist.h"

#define MACHINE_ARGS "-machine j784s4-evm,offscope-alarm=off"

#define SS          0x04e80000ULL
#define HC          0x04e84000ULL
#define SS_PID      (SS + 0x00)
#define SS_CTRL     (SS + 0x04)

#define CAP         (HC + 0x000)
#define VER         (HC + 0x008)
#define IS          (HC + 0x020)
#define IE          (HC + 0x024)
#define HCS         (HC + 0x030)
#define HCE         (HC + 0x034)
#define UTRIACR     (HC + 0x04c)
#define UTRLBA      (HC + 0x050)
#define UTRLDBR     (HC + 0x058)
#define UTRLCLR     (HC + 0x05c)
#define UTRLRSR     (HC + 0x060)
#define UTRLCNR     (HC + 0x064)
#define UTMRLDBR    (HC + 0x078)
#define UTMRLCLR    (HC + 0x07c)
#define UTMRLRSR    (HC + 0x080)
#define UICCMD      (HC + 0x090)
#define ARG1        (HC + 0x094)
#define ARG2        (HC + 0x098)
#define ARG3        (HC + 0x09c)
#define SYSTHRTL    (HC + 0x0a0)
#define XCNF        (HC + 0x0c8)
#define XASB        (HC + 0x0e8)
#define LBMCFG      (HC + 0x0f0)
#define HCLKDIV     (HC + 0x0fc)
#define CCAP        (HC + 0x100)
#define CRYPTOCAP   (HC + 0x104)
#define CRYPTOCFG(n) (HC + 0x500 + 4 * (n))
#define ASF_STATUS  (HC + 0x1000)
#define ASF_RAW     (HC + 0x1004)
#define ASF_MASK    (HC + 0x1008)
#define ASF_TEST    (HC + 0x100c)
#define ASF_FATAL   (HC + 0x1010)
#define ASF_TO_MASK (HC + 0x1034)
#define ASF_PR_MASK (HC + 0x1040)
#define MAG_NUM     (HC + 0x1100)
#define MPHY_DBGOUT (HC + 0x1128)
#define XCFGD1      (HC + 0x113c)
#define MMIO_A      (HC + 0x1138)
#define MPHY_MISC   (HC + 0x1184)
#define VCONTROL    (HC + 0x1188)
#define BIST_CTRLPIN (HC + 0x118c)
#define SF_WD       (HC + 0x1190)

#define IS_UCCS     (1u << 10)
#define HCS_DP      (1u << 0)
#define HCS_UCRDY   (1u << 3)

#define UFS_SPI     17          /* GIC_SPI 17 in TI's dtb, SPI_IN_49 */
#define ESM0        0x00700000ULL
#define ESM_NONFATAL 94         /* UFS0_UFS_INTR_NONFATAL_OUT_0 */
#define ESM_FATAL    95         /* UFS0_UFS_INTR_FATAL_OUT_0 */
/* CLEC SOC_EVENTS_IN_49 (= GIC500SS_SPI_IN_49): EFR_1 bit 17, ECR_49 */
#define CLEC_EFR1   0x7800a004ULL
#define CLEC_ECR49  (0x78004000ULL + 0x10000ULL * 49)
#define CLEC_EV49   (1u << 17)

static QTestState *start(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    return qts;
}

static bool esm_raw(QTestState *q, int ev)
{
    return qtest_readl(q, ESM0 + 0x400 + (ev / 32) * 0x20) & (1u << (ev % 32));
}

/* ufshcd_hba_execute_hce(): HCE 1, poll until it reads 1 */
static void hce_enable(QTestState *q)
{
    qtest_writel(q, HCE, 1);
    g_assert_cmphex(qtest_readl(q, HCE) & 1, ==, 0);
    qtest_clock_step(q, 20000);
    g_assert_cmphex(qtest_readl(q, HCE) & 1, ==, 1);
}

static uint32_t uic(QTestState *q, uint32_t op, uint32_t a1, uint32_t a2,
                    uint32_t a3)
{
    qtest_writel(q, ARG1, a1);
    qtest_writel(q, ARG2, a2);
    qtest_writel(q, ARG3, a3);
    qtest_writel(q, UICCMD, op);
    return qtest_readl(q, ARG2) & 0xff;
}

static void test_resets(void)
{
    static const struct {
        uint64_t addr;
        uint32_t val;
    } r[] = {
        { SS_PID, 0x68556100 }, { SS_CTRL, 0 },
        { CAP, 0x1587031f }, { VER, 0x210 }, { IS, 0 }, { IE, 0 },
        { HCS, 0 }, { HCE, 0 }, { SYSTHRTL, 0x181200 }, { XCNF, 4 },
        { XASB, 0x302 }, { LBMCFG, 0x800 }, { HCLKDIV, 0x190 },
        { CCAP, 0x5000101 }, { CRYPTOCAP, 0x10802 },
        { ASF_STATUS, 0 }, { ASF_RAW, 0 }, { ASF_MASK, 0x73 },
        { ASF_FATAL, 0x73 }, { ASF_TO_MASK, 7 }, { ASF_PR_MASK, 0xfff },
        { MAG_NUM, 0x5040a }, { MPHY_DBGOUT, 0x60 }, { XCFGD1, 0 },
    };
    QTestState *q = start();

    for (size_t i = 0; i < ARRAY_SIZE(r); i++) {
        g_assert_cmphex(qtest_readl(q, r[i].addr), ==, r[i].val);
    }
    /* read-only: CAP and the wrapper's PID ignore writes */
    qtest_writel(q, CAP, 0);
    qtest_writel(q, SS_PID, 0);
    g_assert_cmphex(qtest_readl(q, CAP), ==, 0x1587031f);
    g_assert_cmphex(qtest_readl(q, SS_PID), ==, 0x68556100);
    qtest_quit(q);
}

/* ti_j721e_ufs_probe(): SS_CTRL = RST_N_PCS | CLK_26MHZ (bits 5:0 R/W) */
static void test_ss_ctrl(void)
{
    QTestState *q = start();

    qtest_writel(q, SS_CTRL, 0x11);
    g_assert_cmphex(qtest_readl(q, SS_CTRL), ==, 0x11);
    qtest_writel(q, SS_CTRL, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, SS_CTRL), ==, 0x3f);
    qtest_quit(q);
}

/* TRM 12.3.7.4.1.2 steps 3-6, cdns-pltfrm.c phy init and hclkdiv */
static void test_hce(void)
{
    QTestState *q = start();

    qtest_writel(q, XCFGD1, qtest_readl(q, XCFGD1) | (1u << 24));
    g_assert_cmphex(qtest_readl(q, XCFGD1), ==, 1u << 24);
    qtest_writel(q, HCLKDIV, 250);
    g_assert_cmphex(qtest_readl(q, HCLKDIV), ==, 250);
    /* no UIC command before the controller is up */
    qtest_writel(q, UICCMD, 0x16);
    g_assert_cmphex(qtest_readl(q, IS), ==, 0);
    hce_enable(q);
    g_assert_cmphex(qtest_readl(q, HCS) & HCS_UCRDY, ==, HCS_UCRDY);
    g_assert_cmphex(qtest_readl(q, HCLKDIV), ==, 250);
    /* HCE 0: disabled at once, run state cleared, configuration kept */
    qtest_writel(q, IS, 0);
    qtest_writel(q, HCE, 0);
    g_assert_cmphex(qtest_readl(q, HCE), ==, 0);
    g_assert_cmphex(qtest_readl(q, HCS), ==, 0);
    g_assert_cmphex(qtest_readl(q, HCLKDIV), ==, 250);
    /* CGE stores beside HCE */
    qtest_writel(q, HCE, 3);
    g_assert_cmphex(qtest_readl(q, HCE), ==, 2);
    qtest_clock_step(q, 20000);
    g_assert_cmphex(qtest_readl(q, HCE), ==, 3);
    qtest_quit(q);
}

/* UIC commands, the UCCS interrupt on GIC SPI 17, link startup, no device */
static void test_uic(void)
{
    QTestState *q = start();

    hce_enable(q);
    qtest_writel(q, IE, IS_UCCS);
    g_assert_false(qtest_get_irq(q, UFS_SPI));
    /* ufshcd_disable_host_tx_lcc(): DME_SET PA_Local_TX_LCC_Enable 0 */
    g_assert_cmphex(uic(q, 0x02, 0x155e0000, 0, 0), ==, 0);
    g_assert_cmphex(qtest_readl(q, IS), ==, IS_UCCS);
    g_assert_true(qtest_get_irq(q, UFS_SPI));
    qtest_writel(q, IS, IS_UCCS);
    g_assert_cmphex(qtest_readl(q, IS), ==, 0);
    g_assert_false(qtest_get_irq(q, UFS_SPI));
    /* DME_SET then DME_GET of a local attribute; AttrSetType kept */
    g_assert_cmphex(uic(q, 0x02, 0x15600000, 0x00010000, 5), ==, 0);
    g_assert_cmphex(qtest_readl(q, ARG2), ==, 0x00010000);
    g_assert_cmphex(uic(q, 0x01, 0x15600000, 0, 0xdead), ==, 0);
    g_assert_cmphex(qtest_readl(q, ARG3), ==, 5);
    /* no device: link startup fails, DP stays 0; the peer does not answer */
    qtest_writel(q, IS, IS_UCCS);
    g_assert_cmphex(uic(q, 0x16, 0, 0, 0), ==, 1);
    g_assert_cmphex(qtest_readl(q, IS) & IS_UCCS, ==, IS_UCCS);
    g_assert_cmphex(qtest_readl(q, HCS) & HCS_DP, ==, 0);
    g_assert_true(qtest_get_irq(q, UFS_SPI));
    g_assert_cmphex(uic(q, 0x03, 0x15600000, 0, 0), ==, 8);
    /* DME_ENABLE is not permitted; DME_RESET forgets the attributes */
    g_assert_cmphex(uic(q, 0x12, 0, 0, 0), ==, 1);
    g_assert_cmphex(uic(q, 0x14, 0, 0, 0), ==, 0);
    g_assert_cmphex(uic(q, 0x01, 0x15600000, 0, 0xdead), ==, 0);
    g_assert_cmphex(qtest_readl(q, ARG3), ==, 0);
    /* IE 0 drops the line with IS still set */
    qtest_writel(q, IE, 0);
    g_assert_false(qtest_get_irq(q, UFS_SPI));
    qtest_quit(q);
}

/*
 * The UFS line reaches the CLEC once: GIC SPI 17 is SPI_IN_49, which the
 * SoC's GIC SPI tap also gives the CLEC as SOC_EVENTS_IN_49 (appendix
 * sheet 2 names UFS0_UFS_INTR_OUT_0 once per destination). No second
 * sink drives CLEC input 49 beside the tap (the split it would need,
 * "ufs0-clec-sink-split", is not in the SoC), and event 49 follows the
 * line: flagged while IS & IE, cleared by ECR_49 once the line is low,
 * flagged again while it is high (a level event, MRR reset).
 */
static void test_clec(void)
{
    QTestState *q = start();
    QDict *rsp = qtest_qmp(q, "{ 'execute': 'qom-list', 'arguments': "
                           "{ 'path': '/machine/soc' } }");
    QList *list = qdict_get_qlist(rsp, "return");
    const QListEntry *e;
    bool found_lvl = false;

    g_assert(list);
    QLIST_FOREACH_ENTRY(list, e) {
        const char *name = qdict_get_str(qobject_to(QDict, e->value),
                                         "name");

        g_assert_cmpstr(name, !=, "ufs0-clec-sink-split");
        found_lvl |= !strcmp(name, "ufs0-lvl-sink-split");
    }
    /* the MAIN2MCU router sink still joins the GIC line */
    g_assert_true(found_lvl);
    qobject_unref(rsp);

    g_assert_cmphex(qtest_readl(q, CLEC_EFR1) & CLEC_EV49, ==, 0);
    hce_enable(q);
    qtest_writel(q, IE, IS_UCCS);
    g_assert_cmphex(uic(q, 0x02, 0x155e0000, 0, 0), ==, 0);
    g_assert_true(qtest_get_irq(q, UFS_SPI));
    g_assert_cmphex(qtest_readl(q, CLEC_EFR1) & CLEC_EV49, ==, CLEC_EV49);
    /* still high: ECR flags it again */
    qtest_writel(q, CLEC_ECR49, 1);
    g_assert_cmphex(qtest_readl(q, CLEC_EFR1) & CLEC_EV49, ==, CLEC_EV49);
    /* the line falls: the flag stays until ECR, then stays clear */
    qtest_writel(q, IS, IS_UCCS);
    g_assert_false(qtest_get_irq(q, UFS_SPI));
    g_assert_cmphex(qtest_readl(q, CLEC_EFR1) & CLEC_EV49, ==, CLEC_EV49);
    qtest_writel(q, CLEC_ECR49, 1);
    g_assert_cmphex(qtest_readl(q, CLEC_EFR1) & CLEC_EV49, ==, 0);
    /* a new UCCS raises it again */
    g_assert_cmphex(uic(q, 0x01, 0x155e0000, 0, 0), ==, 0);
    g_assert_cmphex(qtest_readl(q, CLEC_EFR1) & CLEC_EV49, ==, CLEC_EV49);
    qtest_quit(q);
}

/*
 * M-PHY configuration registers (sheet 244): MMIO_A, MPHYCFG_MISC,
 * MPHYCFG_VCONTROL, MPHY_BIST_CTRLPIN and MPHY_SF_WD are R/W in all 32
 * bits, the RES fields included ("reserved and RW"); reset 0. MAG_NUM
 * and MPHY_DEBUG_OUT are read-only.
 */
static void test_mphy(void)
{
    static const uint64_t rw[] = {
        MMIO_A, MPHY_MISC, VCONTROL, BIST_CTRLPIN, SF_WD, XCFGD1,
    };
    QTestState *q = start();

    for (size_t i = 0; i < ARRAY_SIZE(rw); i++) {
        g_assert_cmphex(qtest_readl(q, rw[i]), ==, 0);
        qtest_writel(q, rw[i], 0xffffffff);
        g_assert_cmphex(qtest_readl(q, rw[i]), ==, 0xffffffff);
        qtest_writel(q, rw[i], 0xa5a5a5a4);
        g_assert_cmphex(qtest_readl(q, rw[i]), ==, 0xa5a5a5a4);
    }
    qtest_writel(q, MAG_NUM, 0);
    qtest_writel(q, MPHY_DBGOUT, 0);
    g_assert_cmphex(qtest_readl(q, MAG_NUM), ==, 0x5040a);
    g_assert_cmphex(qtest_readl(q, MPHY_DBGOUT), ==, 0x60);
    qtest_quit(q);
}

static const char *mig_status(QTestState *q)
{
    static char buf[32];
    QDict *rsp = qtest_qmp(q, "{ 'execute': 'query-migrate' }");
    QDict *ret = qdict_get_qdict(rsp, "return");

    g_assert(ret);
    g_strlcpy(buf, qdict_haskey(ret, "status") ?
              qdict_get_str(ret, "status") : "none", sizeof(buf));
    qobject_unref(rsp);
    return buf;
}

/* Wait for the migration on @q to end; its final status */
static const char *mig_wait(QTestState *q)
{
    for (int i = 0; i < 60000; i++) {
        const char *st = mig_status(q);

        if (!strcmp(st, "completed") || !strcmp(st, "failed")) {
            return st;
        }
        g_usleep(1000);
    }
    g_assert_not_reached();
}

/* Load @uri into a new destination; leaves it running for the caller */
static QTestState *mig_load(const char *uri, const char *want)
{
    QTestState *dst = qtest_init(MACHINE_ARGS " -incoming defer");

    qtest_qmp_assert_success(dst, "{ 'execute': 'migrate-incoming', "
                             "'arguments': { 'uri': %s, "
                             "'exit-on-error': false } }", uri);
    g_assert_cmpstr(mig_wait(dst), ==, want);
    return dst;
}

/*
 * dme_lookup() walks dme_key[] below dme_used, so a migration stream
 * whose dme_used exceeds the 64-entry store must be refused
 * (VMSTATE_VALIDATE). The source sets three local attributes and saves
 * to a file. The cdns-ufshc section (idstr, instance 0, version 1) holds
 * hci[128], crypto[64], asf[24], mphy[37], dme_key[64], dme_val[64], then
 * dme_used, all big-endian 32-bit: dme_used reads 3. Loaded as it is,
 * the destination reads the attributes back; with dme_used patched to
 * 64 (the store full) it loads, with 65 the load fails.
 */
#define DME_USED_OFF    ((128 + 64 + 24 + 37 + 64 + 64) * 4)

static void test_vmstate_dme_bound(void)
{
    static const char id[] = "cdns-ufshc\0\0\0\0\0\0\0\1";
    g_autofree char *dir = g_dir_make_tmp("j784s4-ufs-mig-XXXXXX", NULL);
    g_autofree char *path = g_strdup_printf("%s/mig", dir);
    g_autofree char *uri = g_strdup_printf("file:%s", path);
    g_autofree char *buf = NULL;
    QTestState *src, *dst;
    gsize len;
    char *sec, *used;

    g_assert(dir);
    src = start();
    hce_enable(src);
    for (uint32_t i = 0; i < 3; i++) {
        g_assert_cmphex(uic(src, 0x02, (0x1560 + i) << 16, 0, 0x10 + i),
                        ==, 0);
    }
    qtest_qmp_assert_success(src, "{ 'execute': 'migrate', "
                             "'arguments': { 'uri': %s } }", uri);
    g_assert_cmpstr(mig_wait(src), ==, "completed");
    qtest_quit(src);

    g_assert_true(g_file_get_contents(path, &buf, &len, NULL));
    sec = memmem(buf, len, id, sizeof(id) - 1);
    g_assert_nonnull(sec);
    g_assert_null(memmem(sec + 1, len - (sec + 1 - buf), id,
                         sizeof(id) - 1));
    used = sec + sizeof(id) - 1 + DME_USED_OFF;
    g_assert_cmpint(used + 4 - buf, <=, len);
    g_assert_cmphex(ldl_be_p(used), ==, 3);

    /* as saved: the attributes come back */
    dst = mig_load(uri, "completed");
    g_assert_cmphex(uic(dst, 0x01, 0x15610000, 0, 0), ==, 0);
    g_assert_cmphex(qtest_readl(dst, ARG3), ==, 0x11);
    qtest_quit(dst);

    /* the store full: accepted */
    stl_be_p(used, 64);
    g_assert_true(g_file_set_contents(path, buf, len, NULL));
    qtest_quit(mig_load(uri, "completed"));

    /* one past the store: refused */
    stl_be_p(used, 65);
    g_assert_true(g_file_set_contents(path, buf, len, NULL));
    qtest_quit(mig_load(uri, "failed"));

    unlink(path);
    rmdir(dir);
}

/* Transfer and task lists: masks, run/stop, doorbells, clear registers */
static void test_lists(void)
{
    QTestState *q = start();

    hce_enable(q);
    qtest_writel(q, UTRLBA, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, UTRLBA), ==, 0xfffffc00);
    qtest_writel(q, UTRLDBR, 1);
    g_assert_cmphex(qtest_readl(q, UTRLDBR), ==, 0);
    qtest_writel(q, UTRLRSR, 1);
    qtest_writel(q, UTRLDBR, 0x5);
    qtest_writel(q, UTRLDBR, 0x2);
    g_assert_cmphex(qtest_readl(q, UTRLDBR), ==, 0x7);
    qtest_writel(q, UTRLCLR, ~0x4u);
    g_assert_cmphex(qtest_readl(q, UTRLDBR), ==, 0x3);
    g_assert_cmphex(qtest_readl(q, UTRLCLR), ==, 0);
    qtest_writel(q, UTRLRSR, 0);
    g_assert_cmphex(qtest_readl(q, UTRLDBR), ==, 0);
    qtest_writel(q, UTMRLRSR, 1);
    qtest_writel(q, UTMRLDBR, 0x1ff);
    g_assert_cmphex(qtest_readl(q, UTMRLDBR), ==, 0xff);
    qtest_writel(q, UTMRLCLR, 0xfe);
    g_assert_cmphex(qtest_readl(q, UTMRLDBR), ==, 0xfe);
    g_assert_cmphex(qtest_readl(q, UTRLCNR), ==, 0);
    /* UTRIACR: IACTH/IATOVAL only with IAPWEN; CTR and IASB read 0 */
    qtest_writel(q, UTRIACR, 0x81010664);
    g_assert_cmphex(qtest_readl(q, UTRIACR), ==, 0x81000664);
    qtest_writel(q, UTRIACR, 0x80000000);
    g_assert_cmphex(qtest_readl(q, UTRIACR), ==, 0x80000664);
    /* HCE 0 stops both lists */
    qtest_writel(q, HCE, 0);
    g_assert_cmphex(qtest_readl(q, UTMRLRSR), ==, 0);
    g_assert_cmphex(qtest_readl(q, UTMRLDBR), ==, 0);
    qtest_quit(q);
}

/* Crypto configuration: key words write-only, CRYPTOCFG16/17 masks */
static void test_crypto(void)
{
    QTestState *q = start();

    qtest_writel(q, CRYPTOCFG(0), 0x11223344);
    g_assert_cmphex(qtest_readl(q, CRYPTOCFG(0)), ==, 0);
    qtest_writel(q, CRYPTOCFG(16), 0xffffffff);
    g_assert_cmphex(qtest_readl(q, CRYPTOCFG(16)), ==, 0x8000ffff);
    qtest_writel(q, CRYPTOCFG(49), 0xffffffff);
    g_assert_cmphex(qtest_readl(q, CRYPTOCFG(49)), ==, 0xffff0000);
    qtest_quit(q);
}

/* ASF: status = raw & ~mask, test bits, fatal / nonfatal to ESM0 94/95 */
static void test_asf(void)
{
    QTestState *q = start();

    /* masked: raw only, no ESM event */
    qtest_writel(q, ASF_TEST, 0x01);
    g_assert_cmphex(qtest_readl(q, ASF_RAW), ==, 0x01);
    g_assert_cmphex(qtest_readl(q, ASF_STATUS), ==, 0);
    g_assert_false(esm_raw(q, ESM_FATAL));
    qtest_writel(q, ASF_RAW, 0x01);
    g_assert_cmphex(qtest_readl(q, ASF_RAW), ==, 0);
    /* unmasked SRAM correctable, selected fatal (reset 73h) */
    qtest_writel(q, ASF_MASK, 0x72);
    qtest_writel(q, ASF_TEST, 0x01);
    g_assert_cmphex(qtest_readl(q, ASF_STATUS), ==, 0x01);
    g_assert_true(esm_raw(q, ESM_FATAL));
    g_assert_false(esm_raw(q, ESM_NONFATAL));
    /* writing the masked status clears both */
    qtest_writel(q, ASF_STATUS, 0x01);
    g_assert_cmphex(qtest_readl(q, ASF_STATUS), ==, 0);
    g_assert_cmphex(qtest_readl(q, ASF_RAW), ==, 0);
    /* transaction timeout selected non-fatal */
    qtest_writel(q, ASF_MASK, 0x63);
    qtest_writel(q, ASF_FATAL, 0x63);
    qtest_writel(q, ASF_TEST, 0x10);
    g_assert_cmphex(qtest_readl(q, ASF_STATUS), ==, 0x10);
    g_assert_true(esm_raw(q, ESM_NONFATAL));
    g_assert_cmphex(qtest_readl(q, ASF_TEST), ==, 0);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-ufs/resets", test_resets);
    qtest_add_func("/j784s4-ufs/ss-ctrl", test_ss_ctrl);
    qtest_add_func("/j784s4-ufs/hce", test_hce);
    qtest_add_func("/j784s4-ufs/uic", test_uic);
    qtest_add_func("/j784s4-ufs/lists", test_lists);
    qtest_add_func("/j784s4-ufs/crypto", test_crypto);
    qtest_add_func("/j784s4-ufs/asf", test_asf);
    qtest_add_func("/j784s4-ufs/clec", test_clec);
    qtest_add_func("/j784s4-ufs/mphy", test_mphy);
    qtest_add_func("/j784s4-ufs/vmstate-dme-bound", test_vmstate_dme_bound);
    return g_test_run();
}
