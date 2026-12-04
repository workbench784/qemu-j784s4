/*
 * QTest: the J784S4 VPACs' own firewalls on the slaves of their
 * configuration interconnect (SCRPFW), held by the DMSC: the CBASS_FW
 * registers as the DMSC's (TIFS's) view shows them, TISCI
 * FWL_SET/GET/CHANGE_OWNER on their IDs, and their enforcement over the
 * VPAC windows (fw-enforce). (SCRMFW and SCRMISC: elsewhere.)
 *
 * TI's text: TRM SPRUJ52E 6.7.2.12 and Figure 6-49 (the VPAC FW/ISC
 * summary: Firewall IDs 6048-6053, 6055, 6057-6060 (SCRP), region
 * counts, block offsets); register workbook 20250808 sheet
 * 248_VPAC0, region VPAC_DMSC_VPAC_SCRPFW (VPAC0
 * and VPAC1 instance addresses, resets, field access); TRM 3.2.4.2.1
 * (region registers: ENABLE, LOCK, BACKGROUND, CACHE_MODE, 4 KB address
 * granularity); TISCI 12.02.03 security/
 * firewall_api (TISCI_MSG_SET_FWL_REGION 0x9000, GET 0x9001,
 * CHANGE_FWL_OWNER 0x9002: "Only a owner of a firewall can Configure ...
 * Query ... Transfer") and J784S4 Firewall Descriptions (no boot entry for
 * these IDs). The sender of the TISCI calls is MAIN_0_R5_0 (host 35, main
 * secure proxy threads 87/86), the core TI's vision_apps run the VPAC0
 * remote service on (SDK 11.02.02.05 app_hwa_firewall.h:
 * appVpacFirewallEnable() with the R5's Priv-ID 212), and Linux's host 12.
 * VPAC1's Firewall IDs (6064-6076) are the model's reading of
 * the 0x45000000 + 0x400 x ID rule (Figure 6-49 shows one VPAC); its
 * register addresses are the workbook's.
 *
 * qtest's own accesses to 0x45000000-0x458FFFFF stand for TIFS's (on
 * silicon firewall 639 regions 5 and 6 keep them TIFS's). fw-enforce
 * checks qtest's VPAC reads as another master's (the firewall model's
 * check-other, other-privid) and reads the VPACs' SCRPGLB loggers
 * (TRM Table 2-1: VPAC0_DMSC_VPAC_SCRPGLB 0x45B0DC00, VPAC1 0x45B0E400;
 * HEADER0 0x24, TRM 3.2.4.2.2) unchecked.
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "j784s4-tisci.h"
#include "qobject/qdict.h"

#define FW(id)          (0x45000000ULL + (id) * 0x400ULL)
#define REG(id, r, w)   (FW(id) + (r) * 0x20 + (w) * 4)
#define CONTROL 0
#define PERM0   1
#define PERM1   2
#define PERM2   3
#define START_L 4
#define START_H 5
#define END_L   6
#define END_H   7

#define FWL_SET          0x9000
#define FWL_GET          0x9001
#define FWL_CHANGE_OWNER 0x9002
#define ACK              (1U << 1)

/* VPAC0's firewalls (Figure 6-49) and their region counts (sheet 248) */
static const struct {
    uint16_t id;
    uint8_t regions;
} vpac0_fw[] = {
    { 6048, 2 },    /* SCRPFW_ECC_AGGR_CFG_FW */
    { 6049, 1 },    /* SCRPFW_VPAC_REGS_CFG_FW */
    { 6050, 8 },    /* SCRPFW_INTD_CFG_FW */
    { 6051, 8 },    /* SCRPFW_HTS_CFG_FW */
    { 6052, 1 },    /* SCRPFW_CTSET_CFG_FW */
    { 6053, 4 },    /* SCRPFW_VISS0_CFG_FW */
    { 6055, 4 },    /* SCRPFW_LDC0_CFG_FW */
    { 6057, 2 },    /* SCRPFW_MSC_CFG_FW */
    { 6058, 1 },    /* SCRPFW_NF_CFG_FW */
    { 6059, 8 },    /* SCRPFW_UTC0_SLV_CFG_FW */
    { 6060, 8 },    /* SCRPFW_UTC1_SLV_CFG_FW */
};

/*
 * Sheet 248's START/END_ADDRESS resets other than 0 / FFFh (VPAC-local
 * addresses; the same for VPAC1's instance)
 */
static const struct {
    uint16_t id;
    uint8_t region;
    uint32_t start, end;
} vpac0_reset[] = {
    { 6050, 0, 0x4000, 0x4fff },
    { 6051, 0, 0x10000, 0x1ffff },
    { 6052, 0, 0x2000, 0x3fff },
    { 6053, 0, 0x1000, 0x1fff },
    { 6053, 1, 0x100000, 0x100fff },
    { 6053, 2, 0x100000, 0x100fff },
    { 6053, 3, 0x103000, 0x103fff },
    { 6055, 0, 0x3000, 0x3fff },
    { 6055, 1, 0x20000, 0x20fff },
    { 6055, 2, 0x20000, 0x20fff },
    { 6055, 3, 0x20000, 0x20fff },
    { 6057, 0, 0xc0000, 0xc0fff },
    { 6057, 1, 0xc0000, 0xc0fff },
    { 6058, 0, 0xc2000, 0xc2fff },
    { 6059, 0, 0x200000, 0x203fff },
    { 6059, 1, 0x208000, 0x20ffff },
    { 6059, 2, 0x204000, 0x207fff },
    { 6059, 3, 0x240000, 0x25ffff },
    { 6059, 4, 0x260000, 0x27ffff },
    { 6059, 5, 0x280000, 0x29ffff },
    { 6059, 6, 0x2e0000, 0x2fffff },
    { 6060, 0, 0x300000, 0x303fff },
    { 6060, 1, 0x308000, 0x30ffff },
    { 6060, 2, 0x304000, 0x307fff },
    { 6060, 3, 0x340000, 0x35ffff },
    { 6060, 4, 0x360000, 0x37ffff },
    { 6060, 5, 0x380000, 0x39ffff },
    { 6060, 6, 0x3e0000, 0x3fffff },
};

/*
 * VPAC1's block of a VPAC0 firewall: the workbook's VPAC1 addresses are
 * VPAC0's + 0x4000 (SCRPFW 0x455EC000).
 */
static uint16_t vpac1_id(uint16_t id)
{
    return id + 16;
}

static uint32_t rd(QTestState *qts, uint64_t a)
{
    return qtest_readl(qts, a);
}

/* The resets of every region of @id (VPAC0's numbering @id0). */
static void check_fw_resets(QTestState *qts, uint16_t id, uint16_t id0,
                            int regions)
{
    for (int r = 0; r < regions; r++) {
        uint32_t start = 0, end = 0xfff;

        for (int k = 0; k < ARRAY_SIZE(vpac0_reset); k++) {
            if (vpac0_reset[k].id == id0 && vpac0_reset[k].region == r) {
                start = vpac0_reset[k].start;
                end = vpac0_reset[k].end;
            }
        }
        g_assert_cmphex(rd(qts, REG(id, r, CONTROL)), ==, 0);
        g_assert_cmphex(rd(qts, REG(id, r, PERM0)), ==, 0);
        g_assert_cmphex(rd(qts, REG(id, r, PERM1)), ==, 0);
        g_assert_cmphex(rd(qts, REG(id, r, PERM2)), ==, 0);
        g_assert_cmphex(rd(qts, REG(id, r, START_L)), ==, start);
        g_assert_cmphex(rd(qts, REG(id, r, START_H)), ==, 0);
        g_assert_cmphex(rd(qts, REG(id, r, END_L)), ==, end);
        g_assert_cmphex(rd(qts, REG(id, r, END_H)), ==, 0);
    }
}

/*
 * All 22 SCRP firewalls through the DMSC's register view at 0x45000000 + 0x400
 * x ID: every region at the workbook's resets; the workbook's field access
 * (CONTROL ENABLE 3:0, LOCK 4, BACKGROUND 8, CACHE_MODE 9; PERMISSION
 * PRIV_ID 23:16 and 15:0; START_ADDRESS_L 31:12, END_ADDRESS_L 31:12 with
 * 11:0 read FFFh; the _H words 15:0); a reset.
 */
static void test_fw_view(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(vpac0_fw); i++) {
        check_fw_resets(qts, vpac0_fw[i].id, vpac0_fw[i].id,
                        vpac0_fw[i].regions);
        check_fw_resets(qts, vpac1_id(vpac0_fw[i].id), vpac0_fw[i].id,
                        vpac0_fw[i].regions);
    }
    /* VPAC1's blocks at the workbook's addresses */
    g_assert_cmphex(FW(vpac1_id(6048)), ==, 0x455ec000);
    g_assert_cmphex(rd(qts, 0x455ec818), ==, 0x4fff);     /* INTD r0 END_L */
    g_assert_cmphex(rd(qts, 0x455ef0d8), ==, 0x3fffff);   /* UTC1 r6 END_L */

    /* field access */
    qtest_writel(qts, REG(6059, 7, CONTROL), 0xffffffef);
    g_assert_cmphex(rd(qts, REG(6059, 7, CONTROL)), ==, 0x30f);
    qtest_writel(qts, REG(6059, 7, PERM2), 0xffffffff);
    g_assert_cmphex(rd(qts, REG(6059, 7, PERM2)), ==, 0xffffff);
    qtest_writel(qts, REG(6059, 7, START_L), 0x12345678);
    g_assert_cmphex(rd(qts, REG(6059, 7, START_L)), ==, 0x12345000);
    qtest_writel(qts, REG(6059, 7, START_H), 0xffffffff);
    g_assert_cmphex(rd(qts, REG(6059, 7, START_H)), ==, 0xffff);
    qtest_writel(qts, REG(6059, 7, END_L), 0x87654000);
    g_assert_cmphex(rd(qts, REG(6059, 7, END_L)), ==, 0x87654fff);
    qtest_writel(qts, REG(6076, 3, END_H), 0x12345);
    g_assert_cmphex(rd(qts, REG(6076, 3, END_H)), ==, 0x2345);

    /* LOCK: the region's values cannot be changed any more */
    qtest_writel(qts, REG(6051, 1, CONTROL), 0x1a);
    qtest_writel(qts, REG(6051, 1, CONTROL), 0);
    qtest_writel(qts, REG(6051, 1, END_L), 0x5000);
    g_assert_cmphex(rd(qts, REG(6051, 1, CONTROL)), ==, 0x1a);
    g_assert_cmphex(rd(qts, REG(6051, 1, END_L)), ==, 0xfff);

    /* a reset: the workbook's values again */
    qtest_system_reset(qts);
    check_fw_resets(qts, 6059, 6059, 8);
    check_fw_resets(qts, 6051, 6051, 8);
    check_fw_resets(qts, 6076, 6060, 8);
    qtest_quit(qts);
}

/* A TISCI request from @host on main proxy thread @tx, answered on @rx. */
static uint32_t xfer_on(QTestState *qts, uint8_t host, int tx, int rx,
                        uint8_t *req, uint8_t *resp)
{
    static uint8_t seq = 0x40;

    req[2] = host;
    req[3] = ++seq;
    stl_le_p(&req[4], 1U << 1); /* AOP */
    for (int i = 0; i < TISCI_MSG_BYTES / 4; i++) {
        qtest_writel(qts, TISCI_SP_TARGET(tx) + 4 + 4 * i,
                     ldl_le_p(&req[4 * i]));
    }
    for (int i = 0; i < 100; i++) {
        if (qtest_readl(qts, TISCI_SP_RT(rx)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, TISCI_SP_RT(rx)) & 0xff, >, 0);
    for (int i = 0; i < TISCI_MSG_BYTES / 4; i++) {
        stl_le_p(&resp[4 * i],
                 qtest_readl(qts, TISCI_SP_TARGET(rx) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&resp[0]), ==, lduw_le_p(&req[0]));
    g_assert_cmpuint(resp[3], ==, req[3]);
    return ldl_le_p(&resp[4]);
}

#define R5_0    35      /* MAIN_0_R5_0 */
#define LINUX   12      /* A72_2 */

static uint32_t tisci(QTestState *qts, uint8_t host, uint8_t *req,
                      uint8_t *resp)
{
    return host == R5_0 ? xfer_on(qts, R5_0, 87, 86, req, resp)
                        : xfer_on(qts, LINUX, TISCI_TX, TISCI_RX, req, resp);
}

static bool fwl_set(QTestState *qts, uint8_t host, uint16_t id,
                    uint16_t region, uint32_t control, const uint32_t *perm,
                    uint64_t start, uint64_t end)
{
    uint8_t req[TISCI_MSG_BYTES] = { 0 }, resp[TISCI_MSG_BYTES];

    stw_le_p(&req[0], FWL_SET);
    stw_le_p(&req[8], id);
    stw_le_p(&req[10], region);
    stl_le_p(&req[12], 3);
    stl_le_p(&req[16], control);
    for (int k = 0; k < 3; k++) {
        stl_le_p(&req[20 + 4 * k], perm[k]);
    }
    stq_le_p(&req[32], start);
    stq_le_p(&req[40], end);
    return tisci(qts, host, req, resp) & ACK;
}

/* FWL_GET: ACK or NAK; @resp the answer */
static bool fwl_get(QTestState *qts, uint8_t host, uint16_t id,
                    uint16_t region, uint8_t *resp)
{
    uint8_t req[TISCI_MSG_BYTES] = { 0 };

    stw_le_p(&req[0], FWL_GET);
    stw_le_p(&req[8], id);
    stw_le_p(&req[10], region);
    stl_le_p(&req[12], 3);
    return tisci(qts, host, req, resp) & ACK;
}

static bool fwl_owner(QTestState *qts, uint8_t host, uint16_t id,
                      uint16_t region, uint8_t owner)
{
    uint8_t req[TISCI_MSG_BYTES] = { 0 }, resp[TISCI_MSG_BYTES];

    stw_le_p(&req[0], FWL_CHANGE_OWNER);
    stw_le_p(&req[8], id);
    stw_le_p(&req[10], region);
    req[12] = owner;
    return tisci(qts, host, req, resp) & ACK;
}

/*
 * TISCI on the VPACs' firewalls: GET answers the workbook's resets (no
 * boot entry), an INTD firewall region set from MAIN_0_R5_0
 * (16 KB for the R5's Priv-ID 212 and the LDC's 215, the Priv-IDs
 * appVpacFirewallEnable() takes) reads back through GET and the
 * register view and the other way round; NAKs for a region past the
 * count and for IDs Figure 6-49 does not give (6054, 6061); CHANGE_OWNER
 * keeps a region to its owner; VPAC1's 6076 from Linux; a reset.
 */
static void test_fw_tisci(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    const uint32_t perm[3] = { 0xd43333, 0xd73333, 0 };
    const uint32_t none[3] = { 0 };
    uint8_t r[TISCI_MSG_BYTES];

    /* resets as GET answers them */
    g_assert_true(fwl_get(qts, R5_0, 6050, 0, r));
    g_assert_cmpuint(lduw_le_p(&r[8]), ==, 6050);
    g_assert_cmpuint(lduw_le_p(&r[10]), ==, 0);
    g_assert_cmpuint(ldl_le_p(&r[12]), ==, 3);      /* Priv-ID slots */
    g_assert_cmphex(ldl_le_p(&r[16]), ==, 0);
    g_assert_cmphex(ldq_le_p(&r[32]), ==, 0x4000);
    g_assert_cmphex(ldq_le_p(&r[40]), ==, 0x4fff);
    g_assert_true(fwl_get(qts, LINUX, 6059, 6, r));
    g_assert_cmphex(ldq_le_p(&r[32]), ==, 0x2e0000);
    g_assert_cmphex(ldq_le_p(&r[40]), ==, 0x2fffff);
    g_assert_true(fwl_get(qts, LINUX, 6048, 1, r));
    g_assert_cmphex(ldq_le_p(&r[40]), ==, 0xfff);

    /* SET from the R5, read back through GET and the view */
    g_assert_true(fwl_set(qts, R5_0, 6050, 0, 0xa, perm, 0, 0x3fff));
    g_assert_true(fwl_get(qts, R5_0, 6050, 0, r));
    g_assert_cmphex(ldl_le_p(&r[16]), ==, 0xa);
    g_assert_cmphex(ldl_le_p(&r[20]), ==, 0xd43333);
    g_assert_cmphex(ldl_le_p(&r[24]), ==, 0xd73333);
    g_assert_cmphex(ldl_le_p(&r[28]), ==, 0);
    g_assert_cmphex(ldq_le_p(&r[32]), ==, 0);
    g_assert_cmphex(ldq_le_p(&r[40]), ==, 0x3fff);
    g_assert_cmphex(rd(qts, 0x455e8800), ==, 0xa);
    g_assert_cmphex(rd(qts, 0x455e8804), ==, 0xd43333);
    g_assert_cmphex(rd(qts, 0x455e8808), ==, 0xd73333);
    g_assert_cmphex(rd(qts, 0x455e8810), ==, 0);
    g_assert_cmphex(rd(qts, 0x455e8818), ==, 0x3fff);
    /* the view's write (TIFS's), seen by GET */
    qtest_writel(qts, 0x455e8800, 0x10a);
    qtest_writel(qts, 0x455e8818, 0x7000);
    g_assert_true(fwl_get(qts, R5_0, 6050, 0, r));
    g_assert_cmphex(ldl_le_p(&r[16]), ==, 0x10a);
    g_assert_cmphex(ldq_le_p(&r[40]), ==, 0x7fff);
    /* a SCRP region: addresses at 4 KB, reserved bits dropped */
    g_assert_true(fwl_set(qts, R5_0, 6055, 3, 0xffffffea, perm, 0x20123,
                          0x20000));
    g_assert_cmphex(rd(qts, REG(6055, 3, CONTROL)), ==, 0x30a);
    g_assert_cmphex(rd(qts, REG(6055, 3, START_L)), ==, 0x20000);
    g_assert_cmphex(rd(qts, REG(6055, 3, END_L)), ==, 0x20fff);

    /* NAKs: region past the count, IDs not in Figure 6-49 */
    g_assert_false(fwl_set(qts, R5_0, 6050, 8, 0, none, 0, 0));
    g_assert_false(fwl_get(qts, R5_0, 6058, 1, r));
    g_assert_false(fwl_get(qts, R5_0, 6054, 0, r));
    g_assert_false(fwl_get(qts, R5_0, 6061, 0, r));

    /* CHANGE_OWNER: the region stays the R5's */
    g_assert_true(fwl_owner(qts, R5_0, 6050, 0, R5_0));
    g_assert_false(fwl_get(qts, LINUX, 6050, 0, r));
    g_assert_false(fwl_set(qts, LINUX, 6050, 0, 0, none, 0, 0));
    g_assert_true(fwl_get(qts, R5_0, 6050, 0, r));
    g_assert_cmphex(ldl_le_p(&r[16]), ==, 0x10a);
    g_assert_true(fwl_get(qts, LINUX, 6050, 1, r));

    /* VPAC1: UTC1 firewall region 7 from Linux, read in the view */
    g_assert_true(fwl_get(qts, LINUX, 6076, 0, r));
    g_assert_cmphex(ldq_le_p(&r[40]), ==, 0x303fff);
    g_assert_true(fwl_set(qts, LINUX, 6076, 7, 0x20a, perm, 0x1c000,
                          0x1ffff));
    g_assert_cmphex(rd(qts, 0x455ef000 + 7 * 0x20), ==, 0x20a);
    g_assert_cmphex(rd(qts, 0x455ef000 + 7 * 0x20 + 0x10), ==, 0x1c000);
    g_assert_cmphex(rd(qts, 0x455ef000 + 7 * 0x20 + 0x18), ==, 0x1ffff);
    g_assert_true(fwl_get(qts, LINUX, 6064, 1, r));
    g_assert_cmphex(ldq_le_p(&r[40]), ==, 0xfff);

    /* a reset: workbook values, no owner */
    qtest_system_reset(qts);
    g_assert_true(fwl_get(qts, LINUX, 6050, 0, r));
    g_assert_cmphex(ldl_le_p(&r[16]), ==, 0);
    g_assert_cmphex(ldq_le_p(&r[40]), ==, 0x4fff);
    g_assert_cmphex(rd(qts, 0x455ef000 + 7 * 0x20), ==, 0);
    qtest_quit(qts);
}

#define VPAC0           0x03800000ULL
#define VPAC1           0x03c00000ULL
#define GLB_VPAC0       0x45b0dc00ULL
#define GLB_VPAC1       0x45b0e400ULL
#define HEADER0         0x24
#define HEADER1         0x28
#define DATA0           0x2c
#define DATA3           0x38
#define CTL_EN          0xa
#define CTL_BG          0x100
#define R5_PRIVID       212     /* vision_apps' VPAC remote service core */

/* qtest's next accesses checked as Priv-ID @privid's (non-secure, priv) */
static void as_master(QTestState *qts, int privid)
{
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", true);
    qobject_unref(qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                            "{ 'path': '/machine/soc/fwl', 'property': "
                            "'other-privid', 'value': %d } }", privid));
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-secure", false);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-user", false);
}

/* qtest's next accesses unchecked (TIFS's) */
static void as_tifs(QTestState *qts)
{
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", false);
}

static uint64_t blocked(QTestState *qts)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': '/machine/soc/fwl', "
                         "'property': 'blocked' } }");
    uint64_t v = qdict_get_uint(r, "return");

    qobject_unref(r);
    return v;
}

/*
 * The SCRP firewalls guard the VPAC's configuration slaves: an enabled
 * region (START/END VPAC-local, the workbook's resets: 6051 HTS
 * 0x10000-0x1FFFF) is checked against accesses at the VPAC window plus
 * START..END, Priv-ID slots as for any CBASS firewall (TRM 3.2.4.2.1,
 * code 3 "Priv-ID not found"), a foreground region over a background one,
 * a violation logged in the VPAC's SCRPGLB (HEADER0: PEND, Firewall ID).
 * With CONTROL at its reset 0 nothing is checked (no boot entry).
 */
static void test_fw_enforce(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint64_t n;

    /* reset: not enabled, every master passes */
    as_master(qts, 1);
    n = blocked(qts);
    rd(qts, VPAC0 + 0x10000);
    rd(qts, VPAC1 + 0x10000);
    g_assert_cmpuint(blocked(qts), ==, n);

    /* 6051 region 0 (HTS 0x10000-0x1FFFF) for Priv-ID 212 only */
    as_tifs(qts);
    qtest_writel(qts, REG(6051, 0, PERM0), R5_PRIVID << 16 | 0xffff);
    qtest_writel(qts, REG(6051, 0, CONTROL), CTL_EN);
    as_master(qts, 1);
    rd(qts, VPAC0 + 0x10000);
    g_assert_cmpuint(blocked(qts), ==, n + 1);
    rd(qts, VPAC0 + 0x1fffc);
    g_assert_cmpuint(blocked(qts), ==, n + 2);
    /* LDC0 (6055) and VPAC1's HTS (6067) not enabled: pass */
    rd(qts, VPAC0 + 0x20000);
    rd(qts, VPAC1 + 0x10000);
    g_assert_cmpuint(blocked(qts), ==, n + 2);
    as_master(qts, R5_PRIVID);
    rd(qts, VPAC0 + 0x10000);
    g_assert_cmpuint(blocked(qts), ==, n + 2);
    as_tifs(qts);
    g_assert_cmphex(rd(qts, GLB_VPAC0 + HEADER0), ==, 1u << 24 | 6051u << 8);
    g_assert_cmphex(rd(qts, GLB_VPAC0 + HEADER1), ==, 3u << 16);
    g_assert_cmphex(rd(qts, GLB_VPAC0 + DATA0), ==, (uint32_t)VPAC0 + 0x10000);
    rd(qts, GLB_VPAC0 + DATA3);

    /*
     * 6053 (VISS0): region 0 background 0x1000-0x103FFF for Priv-ID 1,
     * region 1 foreground 0x100000-0x100FFF (its reset) for 212.
     */
    qtest_writel(qts, REG(6053, 0, END_L), 0x103fff);
    qtest_writel(qts, REG(6053, 0, PERM0), 1u << 16 | 0xffff);
    qtest_writel(qts, REG(6053, 0, CONTROL), CTL_BG | CTL_EN);
    qtest_writel(qts, REG(6053, 1, PERM0), R5_PRIVID << 16 | 0xffff);
    qtest_writel(qts, REG(6053, 1, CONTROL), CTL_EN);
    as_master(qts, 1);
    rd(qts, VPAC0 + 0x1000);
    rd(qts, VPAC0 + 0x103000);
    g_assert_cmpuint(blocked(qts), ==, n + 2);
    rd(qts, VPAC0 + 0x100000);
    g_assert_cmpuint(blocked(qts), ==, n + 3);
    as_master(qts, R5_PRIVID);
    rd(qts, VPAC0 + 0x100000);
    g_assert_cmpuint(blocked(qts), ==, n + 3);
    rd(qts, VPAC0 + 0x1000);
    g_assert_cmpuint(blocked(qts), ==, n + 4);
    as_tifs(qts);
    g_assert_cmphex(rd(qts, GLB_VPAC0 + HEADER0), ==, 1u << 24 | 6053u << 8);
    rd(qts, GLB_VPAC0 + DATA3);

    /* VPAC1: 6067 region 0, logged in VPAC1's SCRPGLB */
    qtest_writel(qts, REG(6067, 0, PERM0), R5_PRIVID << 16 | 0xffff);
    qtest_writel(qts, REG(6067, 0, CONTROL), CTL_EN);
    as_master(qts, 1);
    rd(qts, VPAC1 + 0x10000);
    g_assert_cmpuint(blocked(qts), ==, n + 5);
    as_tifs(qts);
    g_assert_cmphex(rd(qts, GLB_VPAC1 + HEADER0), ==, 1u << 24 | 6067u << 8);
    g_assert_cmphex(rd(qts, GLB_VPAC1 + DATA0), ==, (uint32_t)VPAC1 + 0x10000);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-vpac-scrp/fw-view", test_fw_view);
    qtest_add_func("/j784s4-vpac-scrp/fw-tisci", test_fw_tisci);
    qtest_add_func("/j784s4-vpac-scrp/fw-enforce", test_fw_enforce);
    return g_test_run();
}
