/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * QTest: firewalls of the J784S4 that no other qtest reads:
 *  - the region based firewalls of the main NAVSS's UDMASS configuration
 *    space, 4352 (UDMASS_INTA0, 8 regions), 4384 (UDMAP0, 6), 4392
 *    (BCDMA0, 7), 4393 (UDMASS_ECCAGGR0), 4394 (PSILCFG0), 4395 (PSILSS0),
 *    and the first channels of 4368 / 4388 (register workbook
 *    J784S4_Registers_Public_20250808 sheet 163_NAVSS0);
 *  - the VIRTSS ones, 5128 / 5129 (PVU0 / PVU1, 2 regions), 5137 (VIRTSS
 *    ECC aggregator), 5148 / 5149 (AC_SLV1 / AC_SLV2, 16), 5150 / 5151
 *    (PVU0 SRC_TOG / CFG_TOG) (sheet 214);
 *  - 2880, the 8 regions over MAIN R5FSS0's 512 KB MSRAM at
 *    4Fh:02000000 (sheet 226, pulsar0_mem_cbass_FW at 0x452D0000);
 *  - the last ring FIFO page of 4128;
 *  - 2465 (DEBUGSS_WRAP0) and 2468 (DEBUGSS0 SYS), logging in
 *    CBASS_DATADEBUG0_GLB (0x45B20800);
 *  - the exception loggers NAVSS0_UDMASS_DMSC_GLB (0x45B0B000),
 *    NAVSS0_VIRTSS_DMSC_GLB (0x45B0B800) and AM_PULSAR0_MEM_CBASS0_GLB
 *    (0x45B23000);
 *  - DMPAC0's, 5984 (its ECC aggregator), 5985 (the DMPAC top registers
 *    at 0x0F400000) and 6016 (the SL2, 4 regions), with their logger
 *    DMPAC0_CFG_DMSC_GLB (0x45B0D000) (sheet 84);
 *  - TISCI FWL_SET / FWL_GET / FWL_CHANGE_OWNER on a 4128 channel and on
 *    6253 (MCU NAVSS INTR0), which TI's U-Boot R5 SPL removes.
 *
 * The companion of j784s4-udmass-fwl-test.c (4224, 4288, 4320),
 * j784s4-modss-fwl-test.c (6146-6288, 4128, 4160, 4161) and
 * j784s4-modss-fwl2-test.c (4608-4736), in their shape.
 *
 * TI's text: TRM SPRUJ52E 3.2.4.2.1 (region firewalls: CONTROL ENABLE
 * 0xA, permission slots, an address in no enabled region), 3.2.4.2.2.1
 * (channelized firewalls), Table 3-2 (exception codes, logger words); the
 * workbook (offsets, region counts, resets); the TRM appendix 20250628
 * sheets 005 and 006; TISCI 12.02.03 J784S4 "Firewall Descriptions"
 * (system firmware's boot configuration), BOARDCFG_RM (the resource
 * manager's grants "at DMSC init") and security/firewall_api.
 *
 * The machine starts with system firmware's boot configuration applied
 * over the workbook's resets, so a reset value is read only where the
 * boot configuration leaves the register alone.
 *
 * qtest's own accesses are checked (check-other) as the master who()
 * names, by default TIFS (Priv-ID 202, secure, privileged), who alone
 * may write the CBASS_FW registers (firewall 639 region 0).
 *
 * Copyright (c) 2026 Vectorfield
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"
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

#define GLB_UDMASS      0x45b0b000ULL   /* NAVSS0_UDMASS_DMSC_GLB */
#define GLB_VIRTSS      0x45b0b800ULL   /* NAVSS0_VIRTSS_DMSC_GLB */
#define GLB_PULSAR0     0x45b23000ULL   /* AM_PULSAR0_MEM_CBASS0_GLB */
#define GLB_DATADEBUG   0x45b20800ULL   /* CBASS_DATADEBUG0_GLB */
#define GLB_DMPAC_CFG   0x45b0d000ULL   /* DMPAC0_CFG_DMSC_GLB */
#define GLB_DMPAC_SL2   0x45b0d400ULL   /* DMPAC0_SL2_DMSC_GLB */
#define GLB_PID         0x00
#define HEADER0         0x24
#define HEADER1         0x28
#define DATA0           0x2c
#define DATA1           0x30
#define DATA2           0x34
#define DATA3           0x38

#define CTL_EN          0xa
#define CTL_LOCK        0x10
#define CTL_CACHE_MODE  0x200

#define P_DMSC_ONLY     0x60ffff        /* Priv-ID 96, every permission */
#define P_ID1_NS_READ   0x010200        /* Priv-ID 1, non-secure priv read */
#define P_TIFS          0xcaffff        /* TISCI's "tifs,rwcd" */
#define P_DMSC_RW       0x600f0f        /* the DMSC's slot of a TIFS region */
#define P_LINUX_GRANT   0x010b00        /* the RM's grant to host 12 */
#define P_R5_GRANT      0xd4bb00        /* the RM's grant to host 35 */

/* DATA2 of Priv-ID 1, non-secure, privileged: a read, a write */
#define D2_READ         0x1201
#define D2_WRITE        0x2201

#define PG              0x1000ULL
#define MSRAM           0x4f02000000ULL /* MSRAM_512K0, 2880's */
#define RING_FIFO(n)    (0x38000000ULL + (n) * PG)      /* 4128 channel n */

typedef struct Fw {
    int id;
    int n;              /* regions */
} Fw;

/* the workbook and appendix sheet 005: the region firewalls of the unit */
static const Fw fws[] = {
    { 4352, 8 },        /* UDMASS_INTA0_CFG */
    { 4384, 6 },        /* UDMAP0_CFG */
    { 4392, 7 },        /* BCDMA0_CFG */
    { 4393, 1 },        /* UDMASS_ECCAGGR0_CFG */
    { 4394, 1 },        /* PSILCFG0_CFG */
    { 4395, 1 },        /* PSILSS0_CFG */
    { 5128, 2 },        /* PVU0 config */
    { 5129, 2 },        /* PVU1 config */
    { 5137, 1 },        /* VIRTSS ECC aggregator */
    { 5148, 16 },       /* AC_SLV1 */
    { 5149, 16 },       /* AC_SLV2 */
    { 5150, 1 },        /* PVU0 SRC_TOG config */
    { 5151, 1 },        /* PVU0 CFG_TOG config */
    { 2880, 8 },        /* pulsar0_mem_cbass0 MSRAM_512K0 */
    { 5984, 1 },        /* DMPAC0_ECC_AGGR */
    { 5985, 1 },        /* DMPAC0 top registers */
    { 6016, 4 },        /* DMPAC0 SL2 */
};

static void who(QTestState *qts, int privid, bool secure, bool user)
{
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", true);
    qobject_unref(qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                            "{ 'path': '/machine/soc/fwl', 'property': "
                            "'other-privid', 'value': %d } }", privid));
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-secure", secure);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-user", user);
}

static void tifs(QTestState *qts)
{
    who(qts, 202, true, false);
}

/* Priv-ID 1, non-secure, privileged (the A72's Linux) */
static void linux_ns(QTestState *qts)
{
    who(qts, 1, false, false);
}

/* Priv-ID 96, secure, privileged (the DMSC) */
static void dmsc(QTestState *qts)
{
    who(qts, 96, true, false);
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    tifs(qts);
    return qts;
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
 * The violation logged in @glb, a 4-byte access, read as TIFS (who stays
 * the master afterwards); reading DATA3 clears it.
 */
static void expect_log(QTestState *qts, uint64_t glb, int id, int code,
                       uint64_t addr, uint32_t data2)
{
    tifs(qts);
    g_assert_cmphex(qtest_readl(qts, glb + HEADER0), ==,
                    1u << 24 | (uint32_t)id << 8);
    g_assert_cmphex(qtest_readl(qts, glb + HEADER1), ==, (uint32_t)code << 16);
    g_assert_cmphex(qtest_readl(qts, glb + DATA0), ==, (uint32_t)addr);
    g_assert_cmphex(qtest_readl(qts, glb + DATA1), ==, (uint32_t)(addr >> 32));
    g_assert_cmphex(qtest_readl(qts, glb + DATA2), ==, data2);
    g_assert_cmphex(qtest_readl(qts, glb + DATA3), ==, 4);
}

/* one 4-byte read as the Linux master: blocked or not */
static void linux_read(QTestState *qts, uint64_t a, bool expect_blocked)
{
    uint64_t b;

    linux_ns(qts);
    b = blocked(qts);
    qtest_readl(qts, a);
    g_assert_cmpuint(blocked(qts), ==, b + expect_blocked);
}

static void linux_write(QTestState *qts, uint64_t a, uint32_t v,
                        bool expect_blocked)
{
    uint64_t b;

    linux_ns(qts);
    b = blocked(qts);
    qtest_writel(qts, a, v);
    g_assert_cmpuint(blocked(qts), ==, b + expect_blocked);
}

static void set_perms(QTestState *qts, int id, int r, uint32_t p0,
                      uint32_t p1, uint32_t p2)
{
    qtest_writel(qts, REG(id, r, PERM0), p0);
    qtest_writel(qts, REG(id, r, PERM1), p1);
    qtest_writel(qts, REG(id, r, PERM2), p2);
}

static void expect_words(QTestState *qts, int id, int r, int n,
                         const uint32_t *w)
{
    for (int k = 0; k < n; k++) {
        uint32_t v = qtest_readl(qts, REG(id, r, k));

        if (v != w[k]) {
            g_test_message("firewall %d region/channel %d word %d", id, r, k);
        }
        g_assert_cmphex(v, ==, w[k]);
    }
}

/*
 * The register view: a firewall's block is
 * at 0x45000000 + 0x400 x ID, one 0x20 stride a region with CONTROL,
 * PERMISSION_0-2, START_ADDRESS_L/H and END_ADDRESS_L/H; the sheet's
 * count of regions: the last one holds a write, the one after it is not
 * there. 4394's only region is locked by the boot configuration and
 * takes no write.
 */
static void test_view(void)
{
    QTestState *qts = start();

    g_assert_cmphex(FW(4352), ==, 0x45440000ULL);   /* UDMASS FW + 0x40000 */
    g_assert_cmphex(FW(4395), ==, 0x4544ac00ULL);
    g_assert_cmphex(FW(2880), ==, 0x452d0000ULL);   /* pulsar0_mem_cbass_FW */
    g_assert_cmphex(REG(2880, 7, 0), ==, 0x452d00e0ULL);

    for (int i = 0; i < ARRAY_SIZE(fws); i++) {
        const int id = fws[i].id, last = fws[i].n - 1;
        uint32_t save[8];

        g_test_message("firewall %d", id);
        for (int k = 0; k < 8; k++) {
            save[k] = qtest_readl(qts, REG(id, last, k));
        }
        /* a region's END_L always reads FFFh in 11:0 */
        g_assert_cmphex(save[END_L] & 0xfff, ==, 0xfff);
        /* no register after the last region */
        qtest_writel(qts, REG(id, last + 1, PERM0), 0xffffff);
        g_assert_cmphex(qtest_readl(qts, REG(id, last + 1, PERM0)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, REG(id, last + 1, CONTROL)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, REG(id, last + 1, END_L)), ==, 0);

        if (save[CONTROL] & CTL_LOCK) {
            g_assert_cmpint(id, ==, 4394);
            qtest_writel(qts, REG(id, last, PERM2), 0x5a1234);
            expect_words(qts, id, last, 8, save);
            continue;
        }
        qtest_writel(qts, REG(id, last, PERM2), 0xff5a1234);
        g_assert_cmphex(qtest_readl(qts, REG(id, last, PERM2)), ==, 0x5a1234);
        qtest_writel(qts, REG(id, last, START_L), 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, REG(id, last, START_L)), ==,
                        0xfffff000);
        qtest_writel(qts, REG(id, last, END_L), 0);
        g_assert_cmphex(qtest_readl(qts, REG(id, last, END_L)), ==, 0xfff);
        qtest_writel(qts, REG(id, last, START_H), 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, REG(id, last, START_H)), ==, 0xffff);
        qtest_writel(qts, REG(id, last, END_H), 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, REG(id, last, END_H)), ==, 0xffff);
        for (int k = 7; k >= 1; k--) {
            qtest_writel(qts, REG(id, last, k), save[k]);
        }
        expect_words(qts, id, last, 8, save);
    }
    qtest_quit(qts);
}

/*
 * The workbook's resets where system firmware's boot configuration sets
 * nothing: CONTROL and PERMISSION_0-2 are
 * 0 (disabled, no permission) and START/END the block the firewall
 * guards; 2880's region 0 starts above 4 GB (START/END_ADDRESS_H 4Fh).
 * The regions the workbook gives no range (2880's 1-7, 5148's and
 * 5149's) reset to 0 with END_L FFFh.
 */
static void test_resets(void)
{
    static const struct { int id, r; uint32_t lo, hi, h; } rg[] = {
        { 4393, 0, 0x31001000, 0x31001fff, 0 },    /* UDMASS_ECCAGGR0 */
        { 4395, 0, 0x31170000, 0x31170fff, 0 },    /* PSILSS0 */
        { 5128, 0, 0x30f80000, 0x30f80fff, 0 },    /* PVU0 MMRs */
        { 5128, 1, 0x36000000, 0x3603ffff, 0 },    /* PVU0 TLBs */
        { 5129, 0, 0x30f81000, 0x30f81fff, 0 },    /* PVU1 MMRs */
        { 5129, 1, 0x36040000, 0x3607ffff, 0 },    /* PVU1 TLBs */
        { 5137, 0, 0x31002000, 0x31002fff, 0 },    /* VIRTSS ECC aggregator */
        { 5150, 0, 0x30f90000, 0x30f90fff, 0 },    /* PVU0 SRC_TOG */
        { 5151, 0, 0x30f91000, 0x30f91fff, 0 },    /* PVU0 CFG_TOG */
        { 2880, 0, 0x02000000, 0x0207ffff, 0x4f }, /* MSRAM_512K0 */
        { 6016, 0, 0x00000000, 0x0001ffff, 0 },    /* DMPAC0 SL2 */
    };
    static const uint32_t none[8] = { 0, 0, 0, 0, 0, 0, 0xfff, 0 };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(rg); i++) {
        const uint32_t w[8] = {
            0, 0, 0, 0, rg[i].lo, rg[i].h, rg[i].hi, rg[i].h,
        };

        expect_words(qts, rg[i].id, rg[i].r, 8, w);
    }
    for (int r = 1; r < 8; r++) {
        expect_words(qts, 2880, r, 8, none);
    }
    expect_words(qts, 5984, 0, 8, none);
    expect_words(qts, 5985, 0, 8, none);
    for (int r = 1; r < 4; r++) {
        expect_words(qts, 6016, r, 8, none);
    }
    for (int r = 0; r < 16; r++) {
        expect_words(qts, 5148, r, 8, none);
        expect_words(qts, 5149, r, 8, none);
    }
    qtest_quit(qts);
}

/*
 * System firmware's boot configuration (TISCI 12.02.03
 * J784S4 Firewall Descriptions): every region of 4352, 4384, 4392 and
 * 4394 is TIFS's ("tifs,rwcd", the DMSC's slot, then everyone read, or
 * everyone "rwcd" over the real-time pages the channelized firewalls
 * 4320, 4368 and 4388 split up), each over one interface of the module;
 * END_L 11:0 reads FFFh whatever TISCI's end address. 4394 is locked.
 */
static void test_boot(void)
{
    static const struct { int id, r; uint32_t ctl, p2, lo, hi; } b[] = {
        { 4352, 0, 0x00a, 0xc32222, 0x30802000, 0x30802fff },   /* CFG */
        { 4352, 1, 0x00a, 0xc32222, 0x30880000, 0x3088ffff },   /* UNMAP */
        { 4352, 2, 0x00a, 0xc32222, 0x30940000, 0x3094ffff },   /* IMAP */
        { 4352, 3, 0x00a, 0xc32222, 0x31040000, 0x31043fff },   /* GCNTCFG */
        { 4352, 4, 0x00a, 0xc3ffff, 0x31100000, 0x31101fff },   /* L2G */
        { 4352, 5, 0x00a, 0xc32222, 0x31110000, 0x31113fff },   /* MCAST */
        { 4352, 6, 0x00a, 0xc3ffff, 0x33800000, 0x339fffff },   /* GCNTRTI */
        { 4352, 7, 0x00a, 0xc3ffff, 0x33d00000, 0x33dfffff },   /* INTR */
        { 4384, 0, 0x00a, 0xc32222, 0x30b00000, 0x30b1ffff },   /* TCHAN */
        { 4384, 1, 0x00a, 0xc32222, 0x30c00000, 0x30c07fff },   /* RCHAN */
        { 4384, 2, 0x00a, 0xc32222, 0x30d00000, 0x30d03fff },   /* RFLOW */
        { 4384, 3, 0x00a, 0xc32222, 0x31150000, 0x31150fff },   /* CFG */
        { 4384, 4, 0x00a, 0xc3ffff, 0x34000000, 0x3407ffff },   /* RCHANRT */
        { 4384, 5, 0x00a, 0xc3ffff, 0x35000000, 0x351fffff },   /* TCHANRT */
        { 4392, 0, 0x00a, 0xc32222, 0x311a0000, 0x311a0fff },   /* GCFG */
        { 4392, 1, 0x00a, 0xc32222, 0x35840000, 0x35840fff },   /* TCHAN */
        { 4392, 2, 0x00a, 0xc32222, 0x35880000, 0x35881fff },   /* RCHAN */
        { 4392, 3, 0x00a, 0xc32222, 0x35900000, 0x35903fff },   /* RING */
        { 4392, 4, 0x00a, 0xc3ffff, 0x35c00000, 0x35c0ffff },   /* TCHANRT */
        { 4392, 5, 0x00a, 0xc3ffff, 0x35d00000, 0x35d1ffff },   /* RCHANRT */
        { 4392, 6, 0x00a, 0xc3ffff, 0x35e00000, 0x35e7ffff },   /* RINGRT */
        { 4394, 0, 0x01a, 0xc32222, 0x31f78000, 0x31f78fff },   /* locked */
    };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(b); i++) {
        const uint32_t w[8] = {
            b[i].ctl, P_TIFS, P_DMSC_RW, b[i].p2, b[i].lo, 0, b[i].hi, 0,
        };

        expect_words(qts, b[i].id, b[i].r, 8, w);
    }
    /* as booted: Linux reads UDMAP0's TCHAN configuration, may not write */
    linux_read(qts, 0x30b00000, false);
    linux_write(qts, 0x30b00000, 0, true);
    expect_log(qts, GLB_UDMASS, 4384, 7, 0x30b00000, D2_WRITE);
    /* ... and BCDMA0's GCFG */
    linux_read(qts, 0x311a0000, false);
    linux_write(qts, 0x311a0000, 0, true);
    expect_log(qts, GLB_UDMASS, 4392, 7, 0x311a0000, D2_WRITE);
    qtest_quit(qts);
}

/*
 * The first channel of each channel group. TISCI's boot
 * table gives 4320 channels 0 and 256, 4368 channels 0 and 341 and 4388
 * channels 0 and 16 "block_everyone,r" (C52222h). The machine reads that
 * on 4320 channel 256 only: the other five are resources of the RM board
 * configuration (VINT 0; UDMAP0 tchan 0 and rchan 0, host 12's; BCDMA0
 * tchan 0 and rchan 0, hosts 12 and 35), and the model's grant "at DMSC
 * init" replaces the boot entry: CONTROL Ah and one slot a host (Linux:
 * Priv-ID 1, non-secure supervisor read, write, debug; the main R5F core
 * 0: Priv-ID 212, both worlds' supervisor). The model's reading (its
 * HW-VERIFY mark in hw/misc/ti-dmsc.c says TI's PDK dump keeps a granted
 * channel at the boot entry); /j784s4-fwl/after-boot shows 4320 channel
 * 0 the same way.
 */
static void test_first_channels(void)
{
    static const struct { int id, ch; uint32_t w[4]; } c[] = {
        { 4320, 256, { 0x00a, 0xc52222, 0, 0 } },       /* GCNTRTI page 0 */
        { 4368, 0, { 0x00a, P_LINUX_GRANT, 0, 0 } },    /* tchan 0 */
        { 4368, 341, { 0x00a, P_LINUX_GRANT, 0, 0 } },  /* rchan 0 */
        { 4388, 0, { 0x00a, P_LINUX_GRANT, P_R5_GRANT, 0 } },
        { 4388, 16, { 0x00a, P_LINUX_GRANT, P_R5_GRANT, 0 } },
    };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        expect_words(qts, c[i].id, c[i].ch, 4, c[i].w);
        /* a channel has no address words */
        g_assert_cmphex(qtest_readl(qts, REG(c[i].id, c[i].ch, END_L)), ==, 0);
    }
    /* the channel counts: 423 (341 tchan + 82 rchan) and 48 (16 + 32) */
    g_assert_cmphex(qtest_readl(qts, REG(4368, 422, CONTROL)), ==, CTL_EN);
    g_assert_cmphex(qtest_readl(qts, REG(4368, 423, CONTROL)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, REG(4388, 47, CONTROL)), ==, CTL_EN);
    g_assert_cmphex(qtest_readl(qts, REG(4388, 48, CONTROL)), ==, 0);
    qtest_quit(qts);
}

/*
 * The exception loggers: PID 6600C901h at
 * 0x45B0B000 (NAVSS0 UDMASS) and 0x45B0B800 (NAVSS0 VIRTSS), 6600D101h
 * at 0x45B23000 (pulsar0_mem_cbass0); nothing logged at reset.
 */
static void test_pids(void)
{
    static const struct { uint64_t glb; uint32_t pid; } l[] = {
        { GLB_UDMASS, 0x6600c901 },
        { GLB_VIRTSS, 0x6600c901 },
        { GLB_PULSAR0, 0x6600d101 },
    };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(l); i++) {
        g_assert_cmphex(qtest_readl(qts, l[i].glb + GLB_PID), ==, l[i].pid);
        /* the PID is read-only */
        qtest_writel(qts, l[i].glb + GLB_PID, 0);
        g_assert_cmphex(qtest_readl(qts, l[i].glb + GLB_PID), ==, l[i].pid);
        g_assert_cmphex(qtest_readl(qts, l[i].glb + HEADER0), ==, 0);
        g_assert_cmphex(qtest_readl(qts, l[i].glb + HEADER1), ==, 0);
        g_assert_cmphex(qtest_readl(qts, l[i].glb + DATA0), ==, 0);
    }
    qtest_quit(qts);
}

/*
 * 2880 over the 512 KB MSRAM at 4Fh:02000000: with
 * every region disabled (the reset state) the RAM is open; region 0
 * enabled for the DMSC alone refuses Linux (code 3) and the write does
 * not reach the RAM; the violation is captured in pulsar0_mem_cbass_GLB
 * at 0x45B23000 with Firewall ID 2880 and the 40-bit address (DATA1
 * 4Fh). The last region, 7, is a region like the first: read-only for
 * Linux over one page (write: code 7); an address of the RAM in no
 * enabled region is code 2.
 */
static void test_msram_2880(void)
{
    QTestState *qts = start();
    const uint64_t a = MSRAM + 0x100, a7 = MSRAM + 0x5000 + 0x10;
    const uint64_t out = MSRAM + 0x7f000;

    /* reset: all disabled, the RAM is everyone's */
    linux_write(qts, a, 0x11223344, false);
    linux_read(qts, a, false);
    g_assert_cmphex(qtest_readl(qts, a), ==, 0x11223344);
    linux_write(qts, a7, 0x55667788, false);

    /* region 0 (the whole RAM, its reset range): the DMSC's alone */
    tifs(qts);
    set_perms(qts, 2880, 0, P_DMSC_ONLY, 0, 0);
    qtest_writel(qts, REG(2880, 0, CONTROL), CTL_EN);
    linux_read(qts, a, true);
    expect_log(qts, GLB_PULSAR0, 2880, 3, a, D2_READ);
    linux_write(qts, a, 0xdeadbeef, true);
    expect_log(qts, GLB_PULSAR0, 2880, 3, a, D2_WRITE);
    dmsc(qts);
    g_assert_cmphex(qtest_readl(qts, a), ==, 0x11223344);
    /* nothing of it in the NAVSS loggers */
    tifs(qts);
    g_assert_cmphex(qtest_readl(qts, GLB_VIRTSS + HEADER0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GLB_UDMASS + HEADER0), ==, 0);

    /* region 0 shrunk to the first page; region 7 a page Linux may read */
    qtest_writel(qts, REG(2880, 0, END_L), 0x02000fff);
    g_assert_cmphex(qtest_readl(qts, REG(2880, 0, END_H)), ==, 0x4f);
    set_perms(qts, 2880, 7, P_ID1_NS_READ, 0, 0);
    qtest_writel(qts, REG(2880, 7, START_L), 0x02005000);
    qtest_writel(qts, REG(2880, 7, START_H), 0x4f);
    qtest_writel(qts, REG(2880, 7, END_L), 0x02005fff);
    qtest_writel(qts, REG(2880, 7, END_H), 0x4f);
    qtest_writel(qts, REG(2880, 7, CONTROL), CTL_EN | CTL_CACHE_MODE);
    linux_read(qts, a7, false);
    g_assert_cmphex(qtest_readl(qts, a7), ==, 0x55667788);
    linux_write(qts, a7, 0, true);
    expect_log(qts, GLB_PULSAR0, 2880, 7, a7, D2_WRITE);
    /* the same low word below 4 GB is not region 7's */
    g_assert_cmphex(qtest_readl(qts, REG(2880, 7, START_H)), ==, 0x4f);
    /* in no enabled region */
    linux_read(qts, out, true);
    expect_log(qts, GLB_PULSAR0, 2880, 2, out, D2_READ);

    /* all disabled again: open */
    qtest_writel(qts, REG(2880, 0, CONTROL), 0);
    qtest_writel(qts, REG(2880, 7, CONTROL), 0);
    linux_read(qts, a, false);
    linux_read(qts, out, false);
    linux_write(qts, a7, 0x99aabbcc, false);
    g_assert_cmphex(qtest_readl(qts, a7), ==, 0x99aabbcc);
    qtest_quit(qts);
}

/*
 * DMPAC0's configuration firewalls (TRM 3.2.4.2.1, sheet 84
 * DMPAC0_CFG_DMSC_FW at 0x455D8000): their region 0 resets to
 * 0x0-0xFFF, so enabled as it is, the DMPAC top registers at 0x0F400000
 * are in no enabled region (code 2); set over 0x0F400000 and the DMSC's
 * alone, Linux is refused (code 3) and the DMSC passes; each logs in
 * DMPAC0_CFG_DMSC_GLB (PID 66003101h), none in DMPAC0_SL2_DMSC_GLB.
 * 5984 guards DMPAC0_ECC_AGGR at 0x02A6A000 the same way.
 */
static void test_dmpac(void)
{
    static const struct { int id; uint64_t a; } g[] = {
        { 5985, 0x0f400000 },       /* DMPAC top: REVISION */
        { 5984, 0x02a6a000 },       /* DMPAC0_ECC_AGGR */
    };
    QTestState *qts = start();
    uint64_t b;

    tifs(qts);
    g_assert_cmphex(qtest_readl(qts, GLB_DMPAC_CFG + GLB_PID), ==,
                    0x66003101);
    g_assert_cmphex(qtest_readl(qts, GLB_DMPAC_SL2 + GLB_PID), ==,
                    0x66003101);
    g_assert_cmphex(FW(5985), ==, 0x455d8400ULL);
    for (int i = 0; i < ARRAY_SIZE(g); i++) {
        const int id = g[i].id;
        const uint64_t a = g[i].a;

        g_test_message("firewall %d", id);
        linux_read(qts, a, false);
        /* the reset range, enabled: the registers are in no region */
        tifs(qts);
        set_perms(qts, id, 0, P_DMSC_ONLY, 0, 0);
        qtest_writel(qts, REG(id, 0, CONTROL), CTL_EN);
        linux_read(qts, a, true);
        expect_log(qts, GLB_DMPAC_CFG, id, 2, a, D2_READ);
        /* over the registers: the DMSC's alone */
        qtest_writel(qts, REG(id, 0, START_L), (uint32_t)a);
        qtest_writel(qts, REG(id, 0, END_L), (uint32_t)a + 0x3ff);
        g_assert_cmphex(qtest_readl(qts, REG(id, 0, START_L)), ==, a);
        g_assert_cmphex(qtest_readl(qts, REG(id, 0, END_L)), ==,
                        (uint32_t)a | 0xfff);
        linux_read(qts, a, true);
        expect_log(qts, GLB_DMPAC_CFG, id, 3, a, D2_READ);
        linux_write(qts, a + 0x18, 0x7, true);
        expect_log(qts, GLB_DMPAC_CFG, id, 3, a + 0x18, D2_WRITE);
        dmsc(qts);
        b = blocked(qts);
        qtest_readl(qts, a);
        g_assert_cmpuint(blocked(qts), ==, b);
        tifs(qts);
        g_assert_cmphex(qtest_readl(qts, GLB_DMPAC_SL2 + HEADER0), ==, 0);
        /* disabled again: open */
        qtest_writel(qts, REG(id, 0, CONTROL), 0);
        set_perms(qts, id, 0, 0, 0, 0);
        linux_read(qts, a, false);
    }
    qtest_quit(qts);
}

/*
 * The firewalls with no boot entry guard what their reset range names
 * once a region is enabled: one
 * region each, the DMSC's alone: Linux is refused (code 3), the DMSC
 * passes; disabled again, Linux passes. The UDMASS ones log in
 * NAVSS0_UDMASS_DMSC_GLB, the VIRTSS ones in NAVSS0_VIRTSS_DMSC_GLB.
 * 5128 has two regions, the PVU's registers and its TLBs: with region 1
 * enabled alone, the registers are in no enabled region (code 2).
 */
static void test_guards(void)
{
    static const struct { int id; uint64_t a, glb; } g[] = {
        { 4393, 0x31001000, GLB_UDMASS },       /* UDMASS ECC aggregator */
        { 4395, 0x31170000, GLB_UDMASS },       /* PSILSS0 */
        { 5128, 0x30f80000, GLB_VIRTSS },       /* PVU0 MMRs */
        { 5129, 0x30f81000, GLB_VIRTSS },       /* PVU1 MMRs */
        { 5137, 0x31002000, GLB_VIRTSS },       /* VIRTSS ECC aggregator */
        { 5150, 0x30f90000, GLB_VIRTSS },       /* PVU0 SRC_TOG */
        { 5151, 0x30f91000, GLB_VIRTSS },       /* PVU0 CFG_TOG */
    };
    QTestState *qts = start();
    uint64_t b;

    for (int i = 0; i < ARRAY_SIZE(g); i++) {
        g_test_message("firewall %d", g[i].id);
        linux_read(qts, g[i].a, false);
        tifs(qts);
        set_perms(qts, g[i].id, 0, P_DMSC_ONLY, 0, 0);
        qtest_writel(qts, REG(g[i].id, 0, CONTROL), CTL_EN);
        linux_read(qts, g[i].a, true);
        expect_log(qts, g[i].glb, g[i].id, 3, g[i].a, D2_READ);
        dmsc(qts);
        b = blocked(qts);
        qtest_readl(qts, g[i].a);
        g_assert_cmpuint(blocked(qts), ==, b);
        tifs(qts);
        qtest_writel(qts, REG(g[i].id, 0, CONTROL), 0);
        set_perms(qts, g[i].id, 0, 0, 0, 0);
        linux_read(qts, g[i].a, false);
    }

    /* 5128 region 1 (the TLBs, 0x36000000-0x3603FFFF) enabled alone */
    tifs(qts);
    set_perms(qts, 5128, 1, P_DMSC_ONLY, 0, 0);
    qtest_writel(qts, REG(5128, 1, CONTROL), CTL_EN);
    linux_read(qts, 0x36000000, true);
    expect_log(qts, GLB_VIRTSS, 5128, 3, 0x36000000, D2_READ);
    linux_read(qts, 0x3603f000, true);
    expect_log(qts, GLB_VIRTSS, 5128, 3, 0x3603f000, D2_READ);
    linux_read(qts, 0x30f80000, true);
    expect_log(qts, GLB_VIRTSS, 5128, 2, 0x30f80000, D2_READ);
    /* PVU1's TLBs are 5129's, not 5128's */
    linux_read(qts, 0x36040000, false);
    qtest_quit(qts);
}

/*
 * 4128, the ring FIFO window: 1024 channels of 4 KB, the
 * page of ring n checked by channel n. The last one, 1023 (a ring no
 * host has in the RM board configuration: every word 0 at reset), set
 * for the DMSC alone refuses Linux on page 1023, first and last word,
 * and not on page 1022; channel 0 the same on page 0. 4160, the region
 * based firewall over the window, is open to everyone as booted.
 */
static void test_ring_fifo(void)
{
    static const uint32_t zero[4] = { 0, 0, 0, 0 };
    QTestState *qts = start();
    uint32_t save[4];

    g_assert_cmphex(REG(4128, 1023, 0), ==, 0x4540ffe0ULL);
    expect_words(qts, 4128, 1023, 4, zero);
    expect_words(qts, 4128, 1022, 4, zero);
    linux_read(qts, RING_FIFO(1023) + 0x400, false);

    tifs(qts);
    set_perms(qts, 4128, 1023, P_DMSC_ONLY, 0, 0);
    qtest_writel(qts, REG(4128, 1023, CONTROL), CTL_EN);
    linux_read(qts, RING_FIFO(1023), true);
    expect_log(qts, GLB_UDMASS, 4128, 3, RING_FIFO(1023), D2_READ);
    linux_read(qts, RING_FIFO(1023) + 0xffc, true);
    expect_log(qts, GLB_UDMASS, 4128, 3, RING_FIFO(1023) + 0xffc, D2_READ);
    linux_read(qts, RING_FIFO(1022) + 0x400, false);
    tifs(qts);
    qtest_writel(qts, REG(4128, 1023, CONTROL), 0);
    linux_read(qts, RING_FIFO(1023) + 0x400, false);

    /* channel 0: page 0 */
    tifs(qts);
    for (int k = 0; k < 4; k++) {
        save[k] = qtest_readl(qts, REG(4128, 0, k));
    }
    set_perms(qts, 4128, 0, P_DMSC_ONLY, 0, 0);
    qtest_writel(qts, REG(4128, 0, CONTROL), CTL_EN);
    linux_read(qts, RING_FIFO(0) + 0x400, true);
    expect_log(qts, GLB_UDMASS, 4128, 3, RING_FIFO(0) + 0x400, D2_READ);
    /* page 1023 is not channel 0's */
    linux_read(qts, RING_FIFO(1023) + 0x400, false);
    tifs(qts);
    for (int k = 3; k >= 0; k--) {
        qtest_writel(qts, REG(4128, 0, k), save[k]);
    }
    expect_words(qts, 4128, 0, 4, save);
    qtest_quit(qts);
}

/*
 * TISCI through the DMSC model alone (as /ti-dmsc-j784s4/firewall):
 * am64-virt with the J784S4's SoC data, host A72_2 (12) on secure proxy
 * threads 13 (tx) and 12 (rx).
 */
#define SP_TARGET(thread) (0x4D000000ULL + (thread) * 0x1000)
#define SP_RT(thread)     (0x4A600000ULL + (thread) * 0x1000)
#define TX_THREAD 13
#define RX_THREAD 12
#define MSG_BYTES 60
#define AOP (1U << 1)
#define ACK (1U << 1)

#define FWL_SET          0x9000
#define FWL_GET          0x9001
#define FWL_CHANGE_OWNER 0x9002

typedef struct Msg {
    uint8_t b[MSG_BYTES];
} Msg;

static QTestState *start_tisci(void)
{
    return qtest_init("-machine am64-virt -global ti-dmsc.soc=j784s4");
}

static Msg msg(uint16_t type)
{
    static uint8_t seq;
    Msg m = { { 0 } };

    stw_le_p(&m.b[0], type);
    m.b[2] = 12; /* host A72_2 */
    m.b[3] = ++seq;
    stl_le_p(&m.b[4], AOP);
    return m;
}

/* Send a request (the last word commits) and read the response. */
static Msg xfer(QTestState *qts, const Msg *req)
{
    Msg resp;

    for (int i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_TARGET(TX_THREAD) + 4 + 4 * i,
                     ldl_le_p(&req->b[4 * i]));
    }
    for (int i = 0; i < 100; i++) {
        if (qtest_readl(qts, SP_RT(RX_THREAD)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(RX_THREAD)) & 0xff, >, 0);
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&resp.b[4 * i],
                 qtest_readl(qts, SP_TARGET(RX_THREAD) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&resp.b[0]), ==, lduw_le_p(&req->b[0]));
    g_assert_cmpuint(resp.b[3], ==, req->b[3]);
    return resp;
}

static bool acked(const Msg *resp)
{
    return ldl_le_p(&resp->b[4]) & ACK;
}

static Msg fwl_set(QTestState *qts, uint16_t id, uint16_t region,
                   uint32_t control, uint32_t perm0, uint32_t perm1,
                   uint32_t perm2, uint64_t start, uint64_t end)
{
    Msg req = msg(FWL_SET);

    stw_le_p(&req.b[8], id);
    stw_le_p(&req.b[10], region);
    stl_le_p(&req.b[12], 3);
    stl_le_p(&req.b[16], control);
    stl_le_p(&req.b[20], perm0);
    stl_le_p(&req.b[24], perm1);
    stl_le_p(&req.b[28], perm2);
    stq_le_p(&req.b[32], start);
    stq_le_p(&req.b[40], end);
    return xfer(qts, &req);
}

static Msg fwl_get(QTestState *qts, uint16_t id, uint16_t region)
{
    Msg req = msg(FWL_GET);

    stw_le_p(&req.b[8], id);
    stw_le_p(&req.b[10], region);
    stl_le_p(&req.b[12], 3);
    return xfer(qts, &req);
}

static Msg fwl_owner(QTestState *qts, uint16_t id, uint16_t region,
                     uint8_t host)
{
    Msg req = msg(FWL_CHANGE_OWNER);

    stw_le_p(&req.b[8], id);
    stw_le_p(&req.b[10], region);
    req.b[12] = host;
    return xfer(qts, &req);
}

/*
 * TISCI on 4128's channels (security/firewall_api: "Only a
 * owner of a firewall can Configure ... Query ... Transfer"): channels
 * 768-877 are TIFS's by the boot configuration: a host's GET and SET are
 * refused. Channel 1023 has no owner: GET answers its reset words, three
 * permission slots and no addresses; SET stores CONTROL and the three
 * PERMISSION words, reserved bits dropped, the addresses of the request
 * ignored; CHANGE_OWNER hands it to host 13, after which host 12 may
 * neither query, set nor hand it on. No channel 1024.
 */
static void test_tisci_4128(void)
{
    QTestState *qts = start_tisci();
    Msg r;

    r = fwl_get(qts, 4128, 768);
    g_assert_false(acked(&r));
    r = fwl_get(qts, 4128, 877);
    g_assert_false(acked(&r));
    r = fwl_set(qts, 4128, 800, CTL_EN, 0xc3ffff, 0, 0, 0, 0);
    g_assert_false(acked(&r));
    r = fwl_owner(qts, 4128, 800, 12);
    g_assert_false(acked(&r));

    r = fwl_get(qts, 4128, 1023);
    g_assert_true(acked(&r));
    g_assert_cmpuint(lduw_le_p(&r.b[8]), ==, 4128);
    g_assert_cmpuint(lduw_le_p(&r.b[10]), ==, 1023);
    g_assert_cmpuint(ldl_le_p(&r.b[12]), ==, 3);
    g_assert_cmphex(ldl_le_p(&r.b[16]), ==, 0);
    g_assert_cmphex(ldl_le_p(&r.b[20]), ==, 0);
    g_assert_cmphex(ldl_le_p(&r.b[24]), ==, 0);
    g_assert_cmphex(ldl_le_p(&r.b[28]), ==, 0);
    g_assert_cmphex(ldq_le_p(&r.b[32]), ==, 0);
    g_assert_cmphex(ldq_le_p(&r.b[40]), ==, 0);

    r = fwl_set(qts, 4128, 1023, 0xfffffc0a | CTL_CACHE_MODE, 0xff010b00,
                0xd4bb00, 0xc52222, 0x38000000, 0x383fffff);
    g_assert_true(acked(&r));
    r = fwl_get(qts, 4128, 1023);
    g_assert_true(acked(&r));
    g_assert_cmphex(ldl_le_p(&r.b[16]), ==, CTL_EN | CTL_CACHE_MODE);
    g_assert_cmphex(ldl_le_p(&r.b[20]), ==, 0x010b00);
    g_assert_cmphex(ldl_le_p(&r.b[24]), ==, 0xd4bb00);
    g_assert_cmphex(ldl_le_p(&r.b[28]), ==, 0xc52222);
    g_assert_cmphex(ldq_le_p(&r.b[32]), ==, 0);
    g_assert_cmphex(ldq_le_p(&r.b[40]), ==, 0);
    /* the neighbour is untouched */
    r = fwl_get(qts, 4128, 1022);
    g_assert_true(acked(&r));
    g_assert_cmphex(ldl_le_p(&r.b[16]), ==, 0);
    g_assert_cmphex(ldl_le_p(&r.b[20]), ==, 0);

    r = fwl_get(qts, 4128, 1024);
    g_assert_false(acked(&r));
    r = fwl_set(qts, 4128, 1024, 0, 0, 0, 0, 0, 0);
    g_assert_false(acked(&r));

    r = fwl_owner(qts, 4128, 1023, 13);
    g_assert_true(acked(&r));
    g_assert_cmpuint(lduw_le_p(&r.b[8]), ==, 4128);
    g_assert_cmpuint(lduw_le_p(&r.b[10]), ==, 1023);
    g_assert_cmpuint(r.b[12], ==, 13);
    g_assert_cmpuint(r.b[13], ==, 0);
    g_assert_cmpuint(lduw_le_p(&r.b[14]), ==, 0);
    r = fwl_get(qts, 4128, 1023);
    g_assert_false(acked(&r));
    r = fwl_set(qts, 4128, 1023, 0, 0, 0, 0, 0, 0);
    g_assert_false(acked(&r));
    r = fwl_owner(qts, 4128, 1023, 12);
    g_assert_false(acked(&r));
    /* 1022 is still anyone's */
    r = fwl_set(qts, 4128, 1022, CTL_EN, 0xc3ffff, 0, 0, 0, 0);
    g_assert_true(acked(&r));
    qtest_quit(qts);
}

/*
 * TI's U-Boot R5 SPL removes firewall 6253 ("NACSS_VIRT0", one region)
 * by TISCI (remove_fwl_configs() in arch/arm/mach-k3: get
 * the region, and if it is enabled set it again with CONTROL 0): GET
 * answers the reset range 0x28540000-0x28540FFF with CONTROL 0; a region
 * enabled over it reads back; the removal keeps permissions and range
 * and clears CONTROL. 6253 has one region.
 */
static void test_tisci_6253(void)
{
    QTestState *qts = start_tisci();
    Msg r;

    r = fwl_get(qts, 6253, 0);
    g_assert_true(acked(&r));
    g_assert_cmpuint(lduw_le_p(&r.b[8]), ==, 6253);
    g_assert_cmpuint(lduw_le_p(&r.b[10]), ==, 0);
    g_assert_cmpuint(ldl_le_p(&r.b[12]), ==, 3);
    g_assert_cmphex(ldl_le_p(&r.b[16]), ==, 0);
    g_assert_cmphex(ldl_le_p(&r.b[20]), ==, 0);
    g_assert_cmphex(ldq_le_p(&r.b[32]), ==, 0x28540000);
    g_assert_cmphex(ldq_le_p(&r.b[40]), ==, 0x28540fff);

    /* some earlier stage enabled it: everyone read, the DMSC all */
    r = fwl_set(qts, 6253, 0, CTL_EN, 0xc32222, P_DMSC_ONLY, 0,
                0x28540000, 0x28540fff);
    g_assert_true(acked(&r));
    r = fwl_get(qts, 6253, 0);
    g_assert_true(acked(&r));
    g_assert_cmphex(ldl_le_p(&r.b[16]), ==, CTL_EN);

    /* remove_fwl_configs(): what GET gave, with control 0 */
    r = fwl_set(qts, 6253, 0, 0, ldl_le_p(&r.b[20]), ldl_le_p(&r.b[24]),
                ldl_le_p(&r.b[28]), ldq_le_p(&r.b[32]), ldq_le_p(&r.b[40]));
    g_assert_true(acked(&r));
    r = fwl_get(qts, 6253, 0);
    g_assert_true(acked(&r));
    g_assert_cmphex(ldl_le_p(&r.b[16]), ==, 0);
    g_assert_cmphex(ldl_le_p(&r.b[20]), ==, 0xc32222);
    g_assert_cmphex(ldl_le_p(&r.b[24]), ==, P_DMSC_ONLY);
    g_assert_cmphex(ldl_le_p(&r.b[28]), ==, 0);
    g_assert_cmphex(ldq_le_p(&r.b[32]), ==, 0x28540000);
    g_assert_cmphex(ldq_le_p(&r.b[40]), ==, 0x28540fff);

    r = fwl_get(qts, 6253, 1);
    g_assert_false(acked(&r));
    qtest_quit(qts);
}

/*
 * The workbook's resets of NAVSS0's UDMASS firewalls 4128-4395
 * (sheet 163_NAVSS0 region
 * NAVSS_UDMASS_DMSC_FW, every CONTROL and PERMISSION 0h): with system
 * firmware's boot configuration left out (ti-dmsc fwl-boot off, the state
 * the boot ROM leaves), every region and channel is disabled with no
 * permission, each region's START/END is the block it guards (END_L 11:0
 * FFFh), a channel has no address words, and nothing follows the last
 * region or channel.
 */
static void test_udmass_resets(void)
{
    static const struct { int id, r; uint32_t lo, hi; } rg[] = {
        { 4160, 0, 0x38000000, 0x383fffff },    /* RINGACC0 SRC FIFOs */
        { 4161, 0, 0x30000000, 0x3000ffff },    /* MSRAM0 */
        { 4288, 0, 0x31160000, 0x31160fff },    /* RINGACC0 CFG */
        { 4288, 1, 0x31080000, 0x310bffff },
        { 4288, 2, 0x3c000000, 0x3c3fffff },
        { 4288, 3, 0x32000000, 0x3201ffff },
        { 4352, 0, 0x30802000, 0x30802fff },    /* UDMASS_INTA0 CFG */
        { 4352, 1, 0x30940000, 0x3094ffff },
        { 4352, 2, 0x33d00000, 0x33dfffff },
        { 4352, 3, 0x31100000, 0x31101fff },
        { 4352, 4, 0x31110000, 0x31113fff },
        { 4352, 5, 0x31040000, 0x31043fff },
        { 4352, 6, 0x33800000, 0x339fffff },
        { 4352, 7, 0x30880000, 0x3088ffff },
        { 4384, 0, 0x31150000, 0x31150fff },    /* UDMAP0 CFG */
        { 4384, 1, 0x30d00000, 0x30d03fff },
        { 4384, 2, 0x30b00000, 0x30b1ffff },
        { 4384, 3, 0x30c00000, 0x30c07fff },
        { 4384, 4, 0x35000000, 0x351fffff },
        { 4384, 5, 0x34000000, 0x3407ffff },
        { 4392, 0, 0x311a0000, 0x311a0fff },    /* BCDMA0 CFG */
        { 4392, 1, 0x35840000, 0x35840fff },
        { 4392, 2, 0x35880000, 0x35881fff },
        { 4392, 3, 0x35c00000, 0x35c0ffff },
        { 4392, 4, 0x35d00000, 0x35d1ffff },
        { 4392, 5, 0x35e00000, 0x35e7ffff },
        { 4392, 6, 0x35900000, 0x35903fff },
        { 4393, 0, 0x31001000, 0x31001fff },    /* UDMASS_ECCAGGR0 */
        { 4394, 0, 0x31f78000, 0x31f78fff },    /* PSILCFG0 */
        { 4395, 0, 0x31170000, 0x31170fff },    /* PSILSS0 */
    };
    /* the channelized ones: channels in all (workbook CH_i counts) */
    static const struct { int id, n; } ch[] = {
        { 4128, 1024 },         /* RINGACC0 SRC FIFOs */
        { 4224, 1056 },         /* RINGACC0 CFG_RT 1024 + CFG_MON 32 */
        { 4320, 768 },          /* INTA0 INTR 256 + GCNTRTI 512 */
        { 4368, 423 },          /* UDMAP0 TCHANRT 341 + RCHANRT 82 */
        { 4388, 48 },           /* BCDMA0 TCHANRT 16 + RCHANRT 32 */
    };
    static const int nregions[][2] = {
        { 4160, 1 }, { 4161, 1 }, { 4288, 4 }, { 4352, 8 }, { 4384, 6 },
        { 4392, 7 }, { 4393, 1 }, { 4394, 1 }, { 4395, 1 },
    };
    static const uint32_t none[8] = { 0 };
    QTestState *qts = qtest_init("-machine j784s4-evm "
                                 "-global ti-dmsc.fwl-boot=off");

    tifs(qts);
    for (int i = 0; i < ARRAY_SIZE(rg); i++) {
        const uint32_t w[8] = { 0, 0, 0, 0, rg[i].lo, 0, rg[i].hi, 0 };

        expect_words(qts, rg[i].id, rg[i].r, 8, w);
    }
    for (int i = 0; i < ARRAY_SIZE(nregions); i++) {
        expect_words(qts, nregions[i][0], nregions[i][1], 8, none);
    }
    for (int i = 0; i < ARRAY_SIZE(ch); i++) {
        for (int c = 0; c < ch[i].n; c++) {
            expect_words(qts, ch[i].id, c, 8, none);
        }
        /* one past the last channel: no register (4128's ends at 4160) */
        if (ch[i].id == 4128) {
            continue;
        }
        qtest_writel(qts, REG(ch[i].id, ch[i].n, PERM0), 0xffffff);
        g_assert_cmphex(qtest_readl(qts, REG(ch[i].id, ch[i].n, PERM0)), ==,
                        0);
    }
    /* 4368's second group starts at channel 341, offset 0x2AA0 */
    qtest_writel(qts, FW(4368) + 0x2aa0 + 4, P_LINUX_GRANT);
    g_assert_cmphex(qtest_readl(qts, REG(4368, 341, PERM0)), ==,
                    P_LINUX_GRANT);
    /* the same words take writes as booted: the resets are not fixed */
    qtest_writel(qts, REG(4394, 0, CONTROL), CTL_EN);
    g_assert_cmphex(qtest_readl(qts, REG(4394, 0, CONTROL)), ==, CTL_EN);
    qtest_quit(qts);
}

static void set_debug(QTestState *qts, bool on)
{
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-debug", on);
}

/* one 4-byte debug access as the Linux master's Priv-ID: blocked or not */
static void debug_access(QTestState *qts, uint64_t a, bool write,
                         bool expect_blocked)
{
    uint64_t b;

    linux_ns(qts);
    b = blocked(qts);
    set_debug(qts, true);
    if (write) {
        qtest_writel(qts, a, 0);
    } else {
        qtest_readl(qts, a);
    }
    set_debug(qts, false);
    g_assert_cmpuint(blocked(qts), ==, b + expect_blocked);
}

/*
 * Debug transactions (TRM 3.2.4.2.1; Table 3-2): the slot's
 * DEBUG bit of the master's world and level lets a debug access through
 * whatever its read and write bits ("the firewall ignores the read and
 * write checks for any debug transactions"); without it the access is a
 * "Debug error", code 5, even where the slot allows the read, with DATA2
 * bit 11 DEBUG set; a DEBUG bit of another world, or a CACHEABLE bit, does
 * not stand in for it; a slot of another Priv-ID: code 3. The same on a
 * channel of the channelized 4388 (BCDMA0 TCHANRT, channel 5).
 */
static void test_debug(void)
{
    const uint64_t ecc = 0x31001000;            /* 4393's block */
    const uint64_t tch5 = 0x35c05000;           /* 4388 channel 5 */
    QTestState *qts = start();

    tifs(qts);
    set_perms(qts, 4393, 0, P_ID1_NS_READ, 0, 0);
    qtest_writel(qts, REG(4393, 0, CONTROL), CTL_EN);

    /* read-only slot, no DEBUG bit: both debug accesses are code 5 */
    debug_access(qts, ecc, false, true);
    expect_log(qts, GLB_UDMASS, 4393, 5, ecc, D2_READ | 0x800);
    debug_access(qts, ecc, true, true);
    expect_log(qts, GLB_UDMASS, 4393, 5, ecc, D2_WRITE | 0x800);
    /* the plain accesses: read passes, write is code 7 */
    linux_read(qts, ecc, false);
    linux_write(qts, ecc, 0, true);
    expect_log(qts, GLB_UDMASS, 4393, 7, ecc, D2_WRITE);

    /* NONSEC_SUPV_DEBUG (bit 11): the debug write passes, read too */
    tifs(qts);
    set_perms(qts, 4393, 0, P_ID1_NS_READ | 0x800, 0, 0);
    debug_access(qts, ecc, true, false);
    debug_access(qts, ecc, false, false);
    /* ... the plain write still does not */
    linux_write(qts, ecc, 0, true);
    expect_log(qts, GLB_UDMASS, 4393, 7, ecc, D2_WRITE);

    /* SEC_SUPV_DEBUG (bit 3) only: not the non-secure master's */
    tifs(qts);
    set_perms(qts, 4393, 0, P_ID1_NS_READ | 0x8, 0, 0);
    debug_access(qts, ecc, false, true);
    expect_log(qts, GLB_UDMASS, 4393, 5, ecc, D2_READ | 0x800);

    /* NONSEC_SUPV_CACHEABLE (bit 10), CACHE_MODE 0: no debug pass */
    tifs(qts);
    set_perms(qts, 4393, 0, P_ID1_NS_READ | 0x400, 0, 0);
    debug_access(qts, ecc, false, true);
    expect_log(qts, GLB_UDMASS, 4393, 5, ecc, D2_READ | 0x800);
    linux_write(qts, ecc, 0, false);        /* C bit: r/w unchecked */

    /* the DEBUG bit in a slot of another Priv-ID: code 3 */
    tifs(qts);
    set_perms(qts, 4393, 0, 0x600f0f, 0, 0);
    debug_access(qts, ecc, false, true);
    expect_log(qts, GLB_UDMASS, 4393, 3, ecc, D2_READ | 0x800);

    /* the DEBUG bit in the second slot: passes */
    tifs(qts);
    set_perms(qts, 4393, 0, 0x600f0f, 0x010800, 0);
    debug_access(qts, ecc, true, false);
    tifs(qts);
    qtest_writel(qts, REG(4393, 0, CONTROL), 0);
    set_perms(qts, 4393, 0, 0, 0, 0);

    /* a channel: 4388 channel 5, read/write and no DEBUG bit */
    tifs(qts);
    set_perms(qts, 4388, 5, 0x010300, 0, 0);
    qtest_writel(qts, REG(4388, 5, CONTROL), CTL_EN);
    linux_read(qts, tch5, false);
    debug_access(qts, tch5, false, true);
    expect_log(qts, GLB_UDMASS, 4388, 5, tch5, D2_READ | 0x800);
    /* DEBUG alone: the debug write passes, the plain write does not */
    tifs(qts);
    set_perms(qts, 4388, 5, 0x010800, 0, 0);
    debug_access(qts, tch5, true, false);
    linux_write(qts, tch5, 0, true);
    expect_log(qts, GLB_UDMASS, 4388, 7, tch5, D2_WRITE);
    qtest_quit(qts);
}

/*
 * The debug subsystems behind CBASS_DATADEBUG0 (TRM 13.3.12: only
 * trusted threads reach DEBUGSS, by the firewalls; 3.2.4.2.1). As booted,
 * 2468 (DEBUGSS0 SYS, 0x08000000) has no enabled region and 2465
 * (DEBUGSS_WRAP0, 0x4C00000000) one open to every Priv-ID (system
 * firmware's boot configuration), so Linux reaches both. With a region of
 * either enabled for the DMSC alone, a Linux access is dropped and logged
 * in CBASS_DATADEBUG0_GLB with code 3 and the firewall's ID, the DMSC's
 * passes; the other debug firewall's space stays open.
 */
static void test_debugss(void)
{
    const uint64_t sys = 0x08000000, wrap = 0x4c00000000ULL;
    QTestState *qts = start();

    /* as booted: both open */
    g_assert_cmphex(qtest_readl(qts, REG(2465, 0, CONTROL)) & 0xf, ==,
                    CTL_EN);
    g_assert_cmphex(qtest_readl(qts, REG(2465, 0, PERM0)), ==, 0xc3ffff);
    g_assert_cmphex(qtest_readl(qts, REG(2468, 0, CONTROL)) & 0xf, ==, 0);
    linux_read(qts, sys, false);
    linux_read(qts, wrap, false);
    tifs(qts);
    g_assert_cmphex(qtest_readl(qts, GLB_DATADEBUG + HEADER0), ==, 0);

    /* 2468 region 0 (its reset range, the 4 KB at 0x08000000): DMSC's */
    set_perms(qts, 2468, 0, P_DMSC_ONLY, 0, 0);
    qtest_writel(qts, REG(2468, 0, CONTROL), CTL_EN);
    linux_read(qts, sys, true);
    expect_log(qts, GLB_DATADEBUG, 2468, 3, sys, D2_READ);
    linux_write(qts, sys + 0xffc, 0, true);
    expect_log(qts, GLB_DATADEBUG, 2468, 3, sys + 0xffc, D2_WRITE);
    dmsc(qts);
    {
        uint64_t b = blocked(qts);

        qtest_readl(qts, sys);
        g_assert_cmpuint(blocked(qts), ==, b);
    }
    /* the next firewall's 4 KB (2466, CCDEBUGSS1) and 2465 stay open */
    linux_read(qts, sys + 0x4000, false);
    linux_read(qts, wrap, false);

    /* 2465's boot region narrowed to the DMSC */
    tifs(qts);
    set_perms(qts, 2465, 0, P_DMSC_ONLY, P_DMSC_ONLY, P_DMSC_ONLY);
    linux_read(qts, wrap, true);
    expect_log(qts, GLB_DATADEBUG, 2465, 3, wrap, D2_READ);
    dmsc(qts);
    {
        uint64_t b = blocked(qts);

        qtest_readl(qts, wrap);
        g_assert_cmpuint(blocked(qts), ==, b);
    }

    /* both disabled: open again */
    tifs(qts);
    qtest_writel(qts, REG(2468, 0, CONTROL), 0);
    qtest_writel(qts, REG(2465, 0, CONTROL), 0);
    linux_read(qts, sys, false);
    linux_read(qts, wrap, false);
    qtest_quit(qts);
}

/*
 * Debug transactions on the ring accelerator and MSRAM firewalls of the
 * main NAVSS (TRM 3.2.4.2.1, 3.2.4.2.2.1 "just like for a region based
 * firewall"; Table 3-2 code 5): on a channel of the ring FIFO window
 * 4128 (channels 100 and 900, under 4160's boot region, whose everyone
 * slot holds every DEBUG bit), of the ring configuration 4224 (RT
 * channels 50, 600, 700, under 4288's boot region over CFG_RT, everyone
 * rwcd) and on 4161's region over NAVSS0 MSRAM0 (no boot configuration):
 * a slot of the master's Priv-ID with read rights and no DEBUG bit lets
 * the plain read through and gives the debug read code 5 with DATA2 bit
 * 11; its NONSEC_SUPV_DEBUG bit alone lets the debug write through, the
 * plain write still code 7. 4288's boot region over RINGACC0_CFG, whose
 * everyone slot holds only the read bits (system firmware's "everyone,r"),
 * gives a debug read code 5 at boot, as does 4224's CFG_MON channel 1024
 * (its boot channel slot: everyone, read bits only).
 */
static void test_debug_navss(void)
{
    static const struct {
        int id, ch;
        uint64_t a;
    } c[] = {
        { 4128, 100, 0x38000000 + 100 * PG + 0x400 },
        { 4128, 900, 0x38000000 + 900 * PG + 0x400 },
        { 4224, 50, 0x3c000000 + 50 * PG + 0x18 },
        { 4224, 600, 0x3c000000 + 600 * PG + 0x18 },
        { 4224, 700, 0x3c000000 + 700 * PG + 0x18 },
        { 4161, 0, 0x30000000 + 0x100 },
    };
    const uint64_t cfg = 0x31080000;            /* 4288 boot region 0 */
    const uint64_t mon = 0x32000000;            /* 4224 channel 1024 */
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        const int id = c[i].id, ch = c[i].ch;
        const uint64_t a = c[i].a;

        tifs(qts);
        set_perms(qts, id, ch, P_ID1_NS_READ, 0, 0);
        qtest_writel(qts, REG(id, ch, CONTROL), CTL_EN);
        linux_read(qts, a, false);
        debug_access(qts, a, false, true);
        expect_log(qts, GLB_UDMASS, id, 5, a, D2_READ | 0x800);

        tifs(qts);
        set_perms(qts, id, ch, 0x010800, 0, 0);
        debug_access(qts, a, true, false);
        linux_write(qts, a, 0, true);
        expect_log(qts, GLB_UDMASS, id, 7, a, D2_WRITE);

        tifs(qts);
        qtest_writel(qts, REG(id, ch, CONTROL), 0);
        set_perms(qts, id, ch, 0, 0, 0);
    }

    /* 4288 region 0 at boot: everyone read only, so a debug read is 5 */
    tifs(qts);
    g_assert_cmphex(qtest_readl(qts, REG(4288, 0, PERM2)), ==, 0xc32222);
    linux_read(qts, cfg, false);
    debug_access(qts, cfg, false, true);
    expect_log(qts, GLB_UDMASS, 4288, 5, cfg, D2_READ | 0x800);
    g_assert_cmphex(qtest_readl(qts, REG(4224, 1024, PERM0)), ==, 0xc32222);
    linux_read(qts, mon, false);
    debug_access(qts, mon, false, true);
    expect_log(qts, GLB_UDMASS, 4224, 5, mon, D2_READ | 0x800);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-fwl-rest/view", test_view);
    qtest_add_func("/j784s4-fwl-rest/resets", test_resets);
    qtest_add_func("/j784s4-fwl-rest/boot", test_boot);
    qtest_add_func("/j784s4-fwl-rest/first-channels", test_first_channels);
    qtest_add_func("/j784s4-fwl-rest/pids", test_pids);
    qtest_add_func("/j784s4-fwl-rest/msram-2880", test_msram_2880);
    qtest_add_func("/j784s4-fwl-rest/guards", test_guards);
    qtest_add_func("/j784s4-fwl-rest/dmpac", test_dmpac);
    qtest_add_func("/j784s4-fwl-rest/ring-fifo", test_ring_fifo);
    qtest_add_func("/j784s4-fwl-rest/tisci-4128", test_tisci_4128);
    qtest_add_func("/j784s4-fwl-rest/tisci-6253", test_tisci_6253);
    qtest_add_func("/j784s4-fwl-rest/udmass-resets", test_udmass_resets);
    qtest_add_func("/j784s4-fwl-rest/debug", test_debug);
    qtest_add_func("/j784s4-fwl-rest/debugss", test_debugss);
    qtest_add_func("/j784s4-fwl-rest/debug-navss", test_debug_navss);
    return g_test_run();
}
