/*
 * QTest: the J784S4 VPACs' SL2 firewalls (SCRMFW) and SL2 master ISCs
 * (SCRMISC), held by the DMSC: the CBASS_FW registers as the DMSC's
 * (TIFS's) view shows them, TISCI FWL_SET/GET/CHANGE_OWNER on their IDs,
 * the ISC registers.
 *
 * TI's text: TRM SPRUJ52E 6.7.2.12 and Figure 6-49 (the VPAC FW/ISC
 * summary: Firewall IDs 6080-6083 (SCRM), region counts, block offsets);
 * register workbook 20250808 sheet 248_VPAC0, regions
 * VPAC_DMSC_VPAC_SCRMFW and _SCRMISC (VPAC0
 * and VPAC1 instance addresses, resets, field access); TRM 3.2.4.2.1
 * (region registers: ENABLE, LOCK, BACKGROUND, CACHE_MODE, 4 KB address
 * granularity) and 3.2.3.1 (ISC fields); TISCI 12.02.03 security/
 * firewall_api (TISCI_MSG_SET_FWL_REGION 0x9000, GET 0x9001,
 * CHANGE_FWL_OWNER 0x9002: "Only a owner of a firewall can Configure ...
 * Query ... Transfer") and J784S4 Firewall Descriptions (no boot entry for
 * these IDs). (SCRPFW, Firewall IDs 6048-6076: j784s4-vpac-scrp-test.)
 * The sender of the TISCI calls is MAIN_0_R5_0 (host 35, main
 * secure proxy threads 87/86), the core TI's vision_apps run the VPAC0
 * remote service on (SDK 11.02.02.05 app_hwa_firewall.h:
 * appVpacFirewallEnable() with the R5's Priv-ID 212), and Linux's host 12.
 * VPAC1's Firewall IDs (6084-6087) are the model's reading of
 * the 0x45000000 + 0x400 x ID rule (Figure 6-49 shows one VPAC); its
 * register addresses are the workbook's.
 *
 * qtest's own accesses to 0x45000000-0x458FFFFF stand for TIFS's (on
 * silicon firewall 639 regions 5 and 6 keep them TIFS's).
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "j784s4-tisci.h"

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
    { 6080, 8 },    /* SCRMFW_MSRAM0_FW (SL2 bank 0) */
    { 6081, 8 },    /* SCRMFW_MSRAM1_FW */
    { 6082, 8 },    /* SCRMFW_MSRAM2_FW */
    { 6083, 8 },    /* SCRMFW_MSRAM3_FW */
};

/*
 * Sheet 248's START/END_ADDRESS resets other than 0 / FFFh (VPAC-local or
 * bank-local addresses; the same for VPAC1's instance)
 */
static const struct {
    uint16_t id;
    uint8_t region;
    uint32_t start, end;
} vpac0_reset[] = {
    { 6080, 0, 0, 0x1ffff },
    { 6081, 0, 0, 0x1ffff },
    { 6082, 0, 0, 0x1ffff },
    { 6083, 0, 0, 0x1ffff },
};

/*
 * VPAC1's block of a VPAC0 firewall: the workbook's VPAC1 addresses are
 * VPAC0's + 0x1000 (SCRMFW 0x455F1000).
 */
static uint16_t vpac1_id(uint16_t id)
{
    return id + 4;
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
 * All 8 firewalls (256 registers each VPAC) through the DMSC's register view at 0x45000000 + 0x400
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
    g_assert_cmphex(FW(vpac1_id(6080)), ==, 0x455f1000);
    g_assert_cmphex(rd(qts, 0x455f1018), ==, 0x1ffff);    /* MSRAM0 r0 END_L */
    g_assert_cmphex(rd(qts, 0x455f1cf8), ==, 0xfff);      /* MSRAM3 r7 END_L */

    /* field access */
    qtest_writel(qts, REG(6085, 7, CONTROL), 0xffffffef);
    g_assert_cmphex(rd(qts, REG(6085, 7, CONTROL)), ==, 0x30f);
    qtest_writel(qts, REG(6085, 7, PERM2), 0xffffffff);
    g_assert_cmphex(rd(qts, REG(6085, 7, PERM2)), ==, 0xffffff);
    qtest_writel(qts, REG(6085, 7, START_L), 0x12345678);
    g_assert_cmphex(rd(qts, REG(6085, 7, START_L)), ==, 0x12345000);
    qtest_writel(qts, REG(6085, 7, START_H), 0xffffffff);
    g_assert_cmphex(rd(qts, REG(6085, 7, START_H)), ==, 0xffff);
    qtest_writel(qts, REG(6085, 7, END_L), 0x87654000);
    g_assert_cmphex(rd(qts, REG(6085, 7, END_L)), ==, 0x87654fff);
    qtest_writel(qts, REG(6086, 3, END_H), 0x12345);
    g_assert_cmphex(rd(qts, REG(6086, 3, END_H)), ==, 0x2345);

    /* LOCK: the region's values cannot be changed any more */
    qtest_writel(qts, REG(6082, 1, CONTROL), 0x1a);
    qtest_writel(qts, REG(6082, 1, CONTROL), 0);
    qtest_writel(qts, REG(6082, 1, END_L), 0x5000);
    g_assert_cmphex(rd(qts, REG(6082, 1, CONTROL)), ==, 0x1a);
    g_assert_cmphex(rd(qts, REG(6082, 1, END_L)), ==, 0xfff);

    /* a reset: the workbook's values again */
    qtest_system_reset(qts);
    check_fw_resets(qts, 6085, 6081, 8);
    check_fw_resets(qts, 6082, 6082, 8);
    check_fw_resets(qts, 6086, 6082, 8);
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
 * boot entry), a vision_apps-like SL2 bank region set from MAIN_0_R5_0
 * (16 KB of bank 0 for the R5's Priv-ID 212 and the LDC's 215, as
 * appVpacFirewallEnable() takes them) reads back through GET and the
 * register view and the other way round; NAKs for a region past the
 * count and for IDs Figure 6-49 does not give (6079, 6088); CHANGE_OWNER
 * keeps a region to its owner; VPAC1's 6087 from Linux; a reset.
 */
static void test_fw_tisci(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    const uint32_t perm[3] = { 0xd43333, 0xd73333, 0 };
    const uint32_t none[3] = { 0 };
    uint8_t r[TISCI_MSG_BYTES];

    /* resets as GET answers them */
    g_assert_true(fwl_get(qts, R5_0, 6080, 0, r));
    g_assert_cmpuint(lduw_le_p(&r[8]), ==, 6080);
    g_assert_cmpuint(lduw_le_p(&r[10]), ==, 0);
    g_assert_cmpuint(ldl_le_p(&r[12]), ==, 3);      /* Priv-ID slots */
    g_assert_cmphex(ldl_le_p(&r[16]), ==, 0);
    g_assert_cmphex(ldq_le_p(&r[32]), ==, 0);
    g_assert_cmphex(ldq_le_p(&r[40]), ==, 0x1ffff);
    g_assert_true(fwl_get(qts, LINUX, 6083, 7, r));
    g_assert_cmphex(ldq_le_p(&r[32]), ==, 0);
    g_assert_cmphex(ldq_le_p(&r[40]), ==, 0xfff);

    /* SET from the R5, read back through GET and the view */
    g_assert_true(fwl_set(qts, R5_0, 6080, 0, 0xa, perm, 0, 0x3fff));
    g_assert_true(fwl_get(qts, R5_0, 6080, 0, r));
    g_assert_cmphex(ldl_le_p(&r[16]), ==, 0xa);
    g_assert_cmphex(ldl_le_p(&r[20]), ==, 0xd43333);
    g_assert_cmphex(ldl_le_p(&r[24]), ==, 0xd73333);
    g_assert_cmphex(ldl_le_p(&r[28]), ==, 0);
    g_assert_cmphex(ldq_le_p(&r[32]), ==, 0);
    g_assert_cmphex(ldq_le_p(&r[40]), ==, 0x3fff);
    g_assert_cmphex(rd(qts, 0x455f0000), ==, 0xa);
    g_assert_cmphex(rd(qts, 0x455f0004), ==, 0xd43333);
    g_assert_cmphex(rd(qts, 0x455f0008), ==, 0xd73333);
    g_assert_cmphex(rd(qts, 0x455f0010), ==, 0);
    g_assert_cmphex(rd(qts, 0x455f0018), ==, 0x3fff);
    /* the view's write (TIFS's), seen by GET */
    qtest_writel(qts, 0x455f0000, 0x10a);
    qtest_writel(qts, 0x455f0018, 0x7000);
    g_assert_true(fwl_get(qts, R5_0, 6080, 0, r));
    g_assert_cmphex(ldl_le_p(&r[16]), ==, 0x10a);
    g_assert_cmphex(ldq_le_p(&r[40]), ==, 0x7fff);
    /* another bank's region: addresses at 4 KB, reserved bits dropped */
    g_assert_true(fwl_set(qts, R5_0, 6081, 3, 0xffffffea, perm, 0x4123,
                          0x4000));
    g_assert_cmphex(rd(qts, REG(6081, 3, CONTROL)), ==, 0x30a);
    g_assert_cmphex(rd(qts, REG(6081, 3, START_L)), ==, 0x4000);
    g_assert_cmphex(rd(qts, REG(6081, 3, END_L)), ==, 0x4fff);

    /* NAKs: region past the count, IDs not in Figure 6-49 */
    g_assert_false(fwl_set(qts, R5_0, 6080, 8, 0, none, 0, 0));
    g_assert_false(fwl_get(qts, R5_0, 6087, 8, r));
    g_assert_false(fwl_get(qts, R5_0, 6079, 0, r));
    g_assert_false(fwl_get(qts, R5_0, 6088, 0, r));

    /* CHANGE_OWNER: the region stays the R5's */
    g_assert_true(fwl_owner(qts, R5_0, 6080, 0, R5_0));
    g_assert_false(fwl_get(qts, LINUX, 6080, 0, r));
    g_assert_false(fwl_set(qts, LINUX, 6080, 0, 0, none, 0, 0));
    g_assert_true(fwl_get(qts, R5_0, 6080, 0, r));
    g_assert_cmphex(ldl_le_p(&r[16]), ==, 0x10a);
    g_assert_true(fwl_get(qts, LINUX, 6080, 1, r));

    /* VPAC1: SL2 bank 3's last region from Linux, read in the view */
    g_assert_true(fwl_get(qts, LINUX, 6087, 0, r));
    g_assert_cmphex(ldq_le_p(&r[40]), ==, 0x1ffff);
    g_assert_true(fwl_set(qts, LINUX, 6087, 7, 0x20a, perm, 0x1c000,
                          0x1ffff));
    g_assert_cmphex(rd(qts, 0x455f1c00 + 7 * 0x20), ==, 0x20a);
    g_assert_cmphex(rd(qts, 0x455f1c00 + 7 * 0x20 + 0x10), ==, 0x1c000);
    g_assert_cmphex(rd(qts, 0x455f1c00 + 7 * 0x20 + 0x18), ==, 0x1ffff);
    g_assert_true(fwl_get(qts, LINUX, 6084, 1, r));
    g_assert_cmphex(ldq_le_p(&r[40]), ==, 0xfff);

    /* a reset: workbook values, no owner */
    qtest_system_reset(qts);
    g_assert_true(fwl_get(qts, LINUX, 6080, 0, r));
    g_assert_cmphex(ldl_le_p(&r[16]), ==, 0);
    g_assert_cmphex(ldq_le_p(&r[40]), ==, 0x1ffff);
    g_assert_cmphex(rd(qts, 0x455f1c00 + 7 * 0x20), ==, 0);
    qtest_quit(qts);
}

/* The SCRMISC endpoints (sheet 248): base, regions, reset Priv-ID */
static const struct {
    uint64_t base;
    int regions;
    uint32_t privid;
} isc[] = {
    { 0x45860000, 2, 0xd5 },    /* VPAC0 VISS0_MST */
    { 0x45860800, 2, 0xd7 },    /* VPAC0 LDC0_MST */
    { 0x45861000, 4, 0xd9 },    /* VPAC0 MSC_MST */
    { 0x45861400, 2, 0xda },    /* VPAC0 NF_MST */
    { 0x45862000, 2, 0xd5 },    /* VPAC1 VISS0_MST */
    { 0x45862800, 2, 0xd7 },    /* VPAC1 LDC0_MST */
    { 0x45863000, 4, 0xd9 },    /* VPAC1 MSC_MST */
    { 0x45863400, 2, 0xda },    /* VPAC1 NF_MST */
};

#define ISC_CTL     0x00
#define ISC_START_L 0x10
#define ISC_START_H 0x14
#define ISC_END_L   0x18
#define ISC_END_H   0x1c

static void check_isc_resets(QTestState *qts, int i)
{
    for (int r = 0; r < isc[i].regions; r++) {
        uint64_t a = isc[i].base + 0x20 * r;

        g_assert_cmphex(rd(qts, a + ISC_CTL), ==, isc[i].privid << 8);
        g_assert_cmphex(rd(qts, a + ISC_START_L), ==, 0);
        g_assert_cmphex(rd(qts, a + ISC_START_H), ==, 0);
        g_assert_cmphex(rd(qts, a + ISC_END_L), ==, 0xfff);
        g_assert_cmphex(rd(qts, a + ISC_END_H), ==, 0);
    }
    /* DEF_CONTROL after the numbered regions: DEF 1, ENABLE Ah */
    g_assert_cmphex(rd(qts, isc[i].base + 0x20 * isc[i].regions), ==,
                    isc[i].privid << 8 | 0x4a);
}

/*
 * The SCRMISC ISCs: resets of all 54 registers of each VPAC; field access
 * (CONTROL: NOPRIV 27:26, PRIV 25:24, PASS 21, NONSEC 20, SEC 19:16,
 * PRIV_ID 15:8, CH_MODE 5, ENABLE 3:0 R/W, DEF 6 R; DEF_CONTROL with DEF,
 * CH_MODE and ENABLE read-only; END_ADDRESS_L 11:0 R FFFh; _H 15:0);
 * LOCK (R/W1TS; once it is set the region's values stay fixed); a reset.
 */
static void test_isc(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    const uint64_t msc = 0x45861000, nf1 = 0x45863400;

    for (int i = 0; i < ARRAY_SIZE(isc); i++) {
        check_isc_resets(qts, i);
    }

    qtest_writel(qts, msc + 3 * 0x20 + ISC_CTL, 0xffffffef);
    g_assert_cmphex(rd(qts, msc + 3 * 0x20 + ISC_CTL), ==, 0x0f3fff2f);
    qtest_writel(qts, msc + 3 * 0x20 + ISC_START_L, 0x12345678);
    g_assert_cmphex(rd(qts, msc + 3 * 0x20 + ISC_START_L), ==, 0x12345678);
    qtest_writel(qts, msc + 3 * 0x20 + ISC_START_H, 0xffffffff);
    g_assert_cmphex(rd(qts, msc + 3 * 0x20 + ISC_START_H), ==, 0xffff);
    qtest_writel(qts, msc + 3 * 0x20 + ISC_END_L, 0x87654000);
    g_assert_cmphex(rd(qts, msc + 3 * 0x20 + ISC_END_L), ==, 0x87654fff);
    qtest_writel(qts, msc + 3 * 0x20 + ISC_END_H, 0xffffffff);
    g_assert_cmphex(rd(qts, msc + 3 * 0x20 + ISC_END_H), ==, 0xffff);
    qtest_writel(qts, msc + 0x80, 0xffffffef);
    g_assert_cmphex(rd(qts, msc + 0x80), ==, 0x0f3fff4a);
    /* the other VPAC's endpoint is apart */
    g_assert_cmphex(rd(qts, 0x45863000 + 3 * 0x20 + ISC_CTL), ==, 0xd900);
    g_assert_cmphex(rd(qts, 0x45863000 + 0x80), ==, 0xd94a);

    /* LOCK on VPAC1 NF region 1 and its DEF_CONTROL */
    qtest_writel(qts, nf1 + 0x20 + ISC_CTL, 0x0000e01a);
    qtest_writel(qts, nf1 + 0x20 + ISC_CTL, 0x0000da00);
    qtest_writel(qts, nf1 + 0x20 + ISC_START_L, 0x1000);
    g_assert_cmphex(rd(qts, nf1 + 0x20 + ISC_CTL), ==, 0x0000e01a);
    g_assert_cmphex(rd(qts, nf1 + 0x20 + ISC_START_L), ==, 0);
    qtest_writel(qts, nf1 + 0x40, 0x0000e110);
    qtest_writel(qts, nf1 + 0x40, 0);
    g_assert_cmphex(rd(qts, nf1 + 0x40), ==, 0xe15a);
    g_assert_cmphex(rd(qts, nf1 + ISC_CTL), ==, 0xda00);

    qtest_system_reset(qts);
    for (int i = 0; i < ARRAY_SIZE(isc); i++) {
        check_isc_resets(qts, i);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-vpac-scrm/fw-view", test_fw_view);
    qtest_add_func("/j784s4-vpac-scrm/fw-tisci", test_fw_tisci);
    qtest_add_func("/j784s4-vpac-scrm/isc", test_isc);
    return g_test_run();
}
