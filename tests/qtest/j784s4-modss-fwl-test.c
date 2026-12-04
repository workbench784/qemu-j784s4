/*
 * QTest: the DMSC-side firewalls of the MCU NAVSS (register workbook
 * J784S4_Registers_Public_20250808 sheet 184_MCU_NAVSS0, region
 * NAVSS_MODSS_MODSS_DMSC_FW at 0x45600000: Firewall IDs 6146-6288) and
 * the main NAVSS ring accelerator's source FIFO and MSRAM firewalls
 * (sheet 163_NAVSS0: 4128, 4160, 4161), which no other qtest reads:
 *
 * TI's text: TRM SPRUJ52E 3.2.4.2.1 (region firewalls: CONTROL ENABLE
 * 0xA, LOCK, permission slots, an address in no enabled region),
 * 3.2.4.2.2.1 (channelized firewalls: CONTROL and PERMISSION_0-2 a
 * channel, the channel fixed by the address, an address in no channel
 * passes "as a region based firewall already protects it"), Table 3-2
 * (exception codes); the workbook (offsets, resets, field masks: as the
 * head of j784s4-udmass-fwl-test.c lists them); the TRM appendix
 * 20250628 sheets 005 and 006 (Firewall ID, protected ranges, channel
 * counts); TISCI 12.02.03 J784S4 "Firewall Descriptions" (system
 * firmware's boot configuration). Violations of the MCU ones are logged
 * in MCU_NAVSS0_MODSS_DMSC_GLB (0x45B04000), of 4128/4160/4161 in
 * NAVSS0_UDMASS_DMSC_GLB (0x45B0B000).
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
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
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

#define GLB_MCU         0x45b04000ULL   /* MCU_NAVSS0_MODSS_DMSC_GLB */
#define GLB_MAIN        0x45b0b000ULL   /* NAVSS0_UDMASS_DMSC_GLB */
#define HEADER0 0x24
#define HEADER1 0x28
#define DATA0   0x2c
#define DATA1   0x30
#define DATA2   0x34
#define DATA3   0x38

#define CTL_EN          0xa
#define CTL_LOCK        0x10
#define CTL_BG          0x100
#define CTL_CACHE_MODE  0x200

#define P_DMSC_ONLY     0x60ffff        /* Priv-ID 96, every permission */
#define P_ANY           0xc3ffff        /* everyone, every permission */
#define P_ID1_NS_READ   0x010200        /* Priv-ID 1, non-secure priv read */

/* DATA2 of Priv-ID 1, non-secure, privileged: a read, a write */
#define D2_READ         0x1201
#define D2_WRITE        0x2201

#define PG              0x1000ULL

typedef struct Fw {
    int id;
    int n;              /* regions or channels */
    bool chan;
} Fw;

/* appendix sheets 005/006 and the workbook: every firewall of the unit */
static const Fw fws[] = {
    { 6146, 64, true },     /* PROXY0 buffer/error windows */
    { 6148, 3, false },
    { 6152, 90, true },     /* SEC_PROXY0 threads */
    { 6156, 3, false },
    { 6160, 318, true },    /* RINGACC0 CFG_RT 286 + CFG_MON 32 */
    { 6176, 4, false },
    { 6208, 512, true },    /* UDMASS_INTA0 INTR 256 + GCNTRTI 256 */
    { 6240, 7, false },
    { 6244, 96, true },     /* UDMAP0 TCHANRT 48 + RCHANRT 48 */
    { 6248, 6, false },
    { 6249, 1, false },     /* UDMASS_ECCAGGR0 */
    { 6250, 1, false },     /* PSILCFG0 */
    { 6251, 1, false },     /* PSILSS0 */
    { 6252, 1, false },     /* ECCAGGR0 */
    { 6253, 1, false },     /* INTR0 */
    { 6254, 1, false },     /* MCRC0 */
    { 6256, 64, true },     /* PROXY0 target data */
    { 6260, 1, false },
    { 6264, 90, true },     /* SEC_PROXY0 target data */
    { 6268, 1, false },
    { 6269, 1, false },     /* MSRAM0 */
    { 6270, 1, false },     /* MSRAM1 */
    { 6272, 286, true },    /* RINGACC0 FIFOs */
    { 6288, 1, false },
    { 4128, 1024, true },   /* NAVSS0 RINGACC0 source FIFOs */
    { 4160, 1, false },
    { 4161, 1, false },     /* NAVSS0 MSRAM0 */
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

static uint64_t glb_of(int id)
{
    return id < 6000 ? GLB_MAIN : GLB_MCU;
}

/*
 * The logged violation of firewall @id, read as TIFS (who stays the
 * master afterwards); reading DATA3 clears it.
 */
static void expect_log(QTestState *qts, int id, int code, uint64_t addr,
                       uint32_t data2)
{
    const uint64_t glb = glb_of(id);

    tifs(qts);
    g_assert_cmphex(qtest_readl(qts, glb + HEADER0), ==,
                    1u << 24 | (uint32_t)id << 8);
    g_assert_cmphex(qtest_readl(qts, glb + HEADER1), ==, (uint32_t)code << 16);
    g_assert_cmphex(qtest_readl(qts, glb + DATA0), ==, (uint32_t)addr);
    g_assert_cmphex(qtest_readl(qts, glb + DATA1), ==, 0);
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

static void dmsc_read_passes(QTestState *qts, uint64_t a)
{
    uint64_t b;

    dmsc(qts);
    b = blocked(qts);
    qtest_readl(qts, a);
    g_assert_cmpuint(blocked(qts), ==, b);
}

/* a write the firewall must stop: it never reaches the target */
static void linux_write_blocked(QTestState *qts, uint64_t a)
{
    uint64_t b;

    linux_ns(qts);
    b = blocked(qts);
    qtest_writel(qts, a, 0);
    g_assert_cmpuint(blocked(qts), ==, b + 1);
}

static void set_perms(QTestState *qts, int id, int r, uint32_t p0,
                      uint32_t p1, uint32_t p2)
{
    qtest_writel(qts, REG(id, r, PERM0), p0);
    qtest_writel(qts, REG(id, r, PERM1), p1);
    qtest_writel(qts, REG(id, r, PERM2), p2);
}

static void set_chan(QTestState *qts, int id, int ch, uint32_t ctl,
                     uint32_t p0)
{
    set_perms(qts, id, ch, p0, 0, 0);
    qtest_writel(qts, REG(id, ch, CONTROL), ctl);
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

/* the enabled region of @id whose START..END holds @a */
static int region_of(QTestState *qts, int id, int n, uint64_t a)
{
    for (int r = 0; r < n; r++) {
        if ((qtest_readl(qts, REG(id, r, CONTROL)) & 0xf) == CTL_EN &&
            qtest_readl(qts, REG(id, r, START_L)) <= a &&
            qtest_readl(qts, REG(id, r, END_L)) >= a) {
            return r;
        }
    }
    g_test_message("firewall %d: no enabled region holds 0x%" PRIx64, id, a);
    g_assert_not_reached();
}

/*
 * The register view: a firewall's block is at 0x45000000 + 0x400 x ID
 * (0x45600000 + the sheet's offset), one 0x20 stride a region or
 * channel; a region has CONTROL, PERMISSION_0-2, START_ADDRESS_L/H,
 * END_ADDRESS_L/H, a channel CONTROL and PERMISSION_0-2 and no address
 * words; the sheet's count of regions or channels (the last one is
 * there, the one after it is not). Field masks on the last one of every
 * firewall: CONTROL ENABLE 3:0, LOCK 4, BACKGROUND 8 (regions only),
 * CACHE_MODE 9; PERMISSION 23:0; START_L 31:12; END_L 31:12 with 11:0
 * read FFFh; the _H words 15:0. Two are locked by the boot
 * configuration (6152's channels, 6250): they take no write.
 */
static void test_view(void)
{
    QTestState *qts = start();

    /* the sheet's offsets from 0x45600000, and NAVSS0's from 0x45400000 */
    g_assert_cmphex(FW(6146), ==, 0x45600800ULL);           /* PROXY0 */
    g_assert_cmphex(FW(6152), ==, 0x45602000ULL);           /* SEC_PROXY0 */
    g_assert_cmphex(FW(6160), ==, 0x45604000ULL);           /* RINGACC0 */
    g_assert_cmphex(REG(6160, 286, 0), ==, 0x456063c0ULL);  /* group 2 */
    g_assert_cmphex(FW(6176), ==, 0x45608000ULL);
    g_assert_cmphex(FW(6208), ==, 0x45610000ULL);           /* INTA0 */
    g_assert_cmphex(REG(6208, 256, 0), ==, 0x45612000ULL);  /* GCNTRTI */
    g_assert_cmphex(FW(6240), ==, 0x45618000ULL);
    g_assert_cmphex(FW(6244), ==, 0x45619000ULL);           /* UDMAP0 */
    g_assert_cmphex(REG(6244, 48, 0), ==, 0x45619600ULL);   /* RCHANRT */
    g_assert_cmphex(FW(6248), ==, 0x4561a000ULL);
    g_assert_cmphex(FW(6249), ==, 0x4561a400ULL);
    g_assert_cmphex(FW(6250), ==, 0x4561a800ULL);
    g_assert_cmphex(FW(6251), ==, 0x4561ac00ULL);
    g_assert_cmphex(FW(6252), ==, 0x4561b000ULL);
    g_assert_cmphex(FW(6272), ==, 0x45620000ULL);
    g_assert_cmphex(FW(4128), ==, 0x45408000ULL);
    g_assert_cmphex(FW(4160), ==, 0x45410000ULL);
    g_assert_cmphex(FW(4161), ==, 0x45410400ULL);

    for (int i = 0; i < ARRAY_SIZE(fws); i++) {
        const int id = fws[i].id, last = fws[i].n - 1;
        const int nw = fws[i].chan ? 4 : 8;
        uint32_t save[8];

        g_test_message("firewall %d", id);
        for (int k = 0; k < nw; k++) {
            save[k] = qtest_readl(qts, REG(id, last, k));
        }
        /* no register after the last one (unless the next ID starts there) */
        if (fws[i].n * 0x20 % 0x400) {
            qtest_writel(qts, REG(id, last + 1, PERM0), 0xffffff);
            g_assert_cmphex(qtest_readl(qts, REG(id, last + 1, PERM0)), ==, 0);
            g_assert_cmphex(qtest_readl(qts, REG(id, last + 1, END_L)), ==, 0);
        }
        if (save[CONTROL] & CTL_LOCK) {
            g_assert_true(id == 6152 || id == 6250);
            qtest_writel(qts, REG(id, last, PERM2), 0xffffff);
            qtest_writel(qts, REG(id, last, CONTROL), 0);
            expect_words(qts, id, last, nw, save);
            continue;
        }

        qtest_writel(qts, REG(id, last, CONTROL), 0xffffffef);
        g_assert_cmphex(qtest_readl(qts, REG(id, last, CONTROL)), ==,
                        fws[i].chan ? 0x20f : 0x30f);
        for (int k = PERM0; k <= PERM2; k++) {
            qtest_writel(qts, REG(id, last, k), 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, REG(id, last, k)), ==, 0xffffff);
        }
        if (fws[i].chan) {
            for (int k = START_L; k <= END_H; k++) {
                qtest_writel(qts, REG(id, last, k), 0xffffffff);
                g_assert_cmphex(qtest_readl(qts, REG(id, last, k)), ==, 0);
            }
        } else {
            qtest_writel(qts, REG(id, last, START_L), 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, REG(id, last, START_L)), ==,
                            0xfffff000);
            qtest_writel(qts, REG(id, last, END_L), 0);
            g_assert_cmphex(qtest_readl(qts, REG(id, last, END_L)), ==, 0xfff);
            qtest_writel(qts, REG(id, last, START_H), 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, REG(id, last, START_H)), ==,
                            0xffff);
            qtest_writel(qts, REG(id, last, END_H), 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, REG(id, last, END_H)), ==,
                            0xffff);
        }
        for (int k = nw - 1; k >= 0; k--) {
            qtest_writel(qts, REG(id, last, k), save[k]);
        }
        expect_words(qts, id, last, nw, save);
    }
    qtest_quit(qts);
}

/*
 * The workbook's resets, where system firmware's boot configuration
 * sets nothing: a region's CONTROL and PERMISSION_0-2 are 0 (disabled,
 * no permission) and START/END the protected block's range (H words 0,
 * END_L 11:0 FFFh); every register of a channel is 0.
 */
static void test_resets(void)
{
    static const struct { int id, r; uint32_t lo, hi; } rg[] = {
        { 6156, 0, 0x285b0000, 0x285b0fff },    /* SEC_PROXY0 r0 */
        { 6156, 2, 0x2a380000, 0x2a3fffff },    /* SEC_PROXY0 r2 */
        { 6249, 0, 0x28381000, 0x28381fff },    /* UDMASS_ECCAGGR0 */
        { 6251, 0, 0x285e0000, 0x285e0fff },    /* PSILSS0 */
        { 6252, 0, 0x28380000, 0x28380fff },    /* ECCAGGR0 */
        { 6253, 0, 0x28540000, 0x28540fff },    /* INTR0 */
        { 6254, 0, 0x2a264000, 0x2a264fff },    /* MCRC0 */
        { 6269, 0, 0x28000000, 0x28007fff },    /* MSRAM0 */
        { 6270, 0, 0x28010000, 0x28017fff },    /* MSRAM1 */
        { 4161, 0, 0x30000000, 0x3000ffff },    /* NAVSS0 MSRAM0 */
    };
    static const struct { int id, first, last; } ch[] = {
        { 6146, 1, 63 },        /* PROXY0 */
        { 6160, 256, 285 },     /* RINGACC0 channel region 0's end */
        { 6256, 1, 63 },        /* PROXY0 target data */
        { 6264, 30, 71 },       /* SEC_PROXY0 target data */
    };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(rg); i++) {
        const uint32_t w[8] = { 0, 0, 0, 0, rg[i].lo, 0, rg[i].hi, 0 };

        expect_words(qts, rg[i].id, rg[i].r, 8, w);
    }
    for (int i = 0; i < ARRAY_SIZE(ch); i++) {
        static const uint32_t zero[4] = { 0 };

        for (int c = ch[i].first; c <= ch[i].last; c++) {
            expect_words(qts, ch[i].id, c, 4, zero);
        }
    }
    qtest_quit(qts);
}

/*
 * After boot: TISCI's Firewall Descriptions for the MCU NAVSS (regions
 * numbered as that page lists them, END_L rounded up to the 4 KB page),
 * its entries for 4128 and 4320 channel 256, and TI's PDK dump of 4160
 * (4161, not configured, is in the resets case).
 */
static void test_boot(void)
{
    static const struct { int id, r; uint32_t ctl, p2, lo, hi; } rg[] = {
        /* slots 0 and 1: tifs rwcd (0xCAFFFF), DMSC rwcd (0x600F0F) */
        { 6148, 0, 0x00a, 0xc32222, 0x28590000, 0x28590fff },
        { 6148, 1, 0x00a, 0xc32222, 0x285a0000, 0x285a3fff },
        { 6148, 2, 0x00a, 0xc3ffff, 0x2a580000, 0x2a5bffff },
        { 6176, 0, 0x00a, 0xc32222, 0x28440000, 0x2847ffff },   /* CFG */
        { 6176, 1, 0x00a, 0xc32222, 0x285d0000, 0x285d0fff },   /* GCFG */
        { 6176, 2, 0x00a, 0xc3ffff, 0x2a280000, 0x2a29ffff },   /* MON */
        { 6176, 3, 0x00a, 0xc3ffff, 0x2b800000, 0x2bbfffff },   /* RT */
        { 6240, 0, 0x00a, 0xc32222, 0x283c0000, 0x283c0fff },   /* CFG */
        { 6240, 1, 0x00a, 0xc32222, 0x28480000, 0x28481fff },   /* GCNT */
        { 6240, 2, 0x00a, 0xc32222, 0x28560000, 0x28563fff },   /* IMAP */
        { 6240, 3, 0x00a, 0xc3ffff, 0x28570000, 0x28570fff },   /* I2G */
        { 6240, 4, 0x00a, 0xc32222, 0x28580000, 0x28580fff },   /* MCAST */
        { 6240, 5, 0x00a, 0xc3ffff, 0x2a600000, 0x2a6fffff },   /* GCNTRTI */
        { 6240, 6, 0x00a, 0xc3ffff, 0x2a700000, 0x2a7fffff },   /* INTR */
        { 6248, 0, 0x00a, 0xc32222, 0x28400000, 0x28401fff },
        { 6248, 1, 0x00a, 0xc32222, 0x284a0000, 0x284a3fff },
        { 6248, 2, 0x00a, 0xc32222, 0x284c0000, 0x284c3fff },
        { 6248, 3, 0x00a, 0xc32222, 0x285c0000, 0x285c0fff },
        { 6248, 4, 0x00a, 0xc3ffff, 0x2a800000, 0x2a83ffff },   /* RCHANRT */
        { 6248, 5, 0x00a, 0xc3ffff, 0x2aa00000, 0x2aa3ffff },   /* TCHANRT */
        { 6250, 0, 0x01a, 0xc32222, 0x2a268000, 0x2a268fff },   /* locked */
        { 6260, 0, 0x00a, 0xc3ffff, 0x2a500000, 0x2a53ffff },
        { 6288, 0, 0x00a, 0xc3ffff, 0x2b000000, 0x2b3fffff },
        { 4160, 0, 0x00a, 0xc3ffff, 0x38000000, 0x383fffff },
    };
    static const struct { int id, first, last; uint32_t w[4]; } ch[] = {
        { 6146, 0, 0, { 0x00a, 0xc52222, 0, 0 } },      /* block everyone */
        { 6152, 0, 4, { 0x01a, 0xcaffff, 0xc32222, 0 } },
        { 6152, 5, 5, { 0x01a, 0xc32222, 0xcaffff, 0 } },
        { 6152, 6, 89, { 0x01a, 0xcaffff, 0xc32222, 0 } },
        { 6160, 286, 317, { 0x20a, 0xc32222, 0, 0 } },  /* monitors */
        { 6208, 256, 511, { 0x00a, 0xcaffff, 0, 0 } },  /* GCNTRTI */
        { 6256, 0, 0, { 0x00a, 0xc52222, 0, 0 } },
        { 6264, 0, 9, { 0x00a, 0x600f0f, 0, 0 } },
        { 6264, 10, 19, { 0x00a, 0x610f0f, 0, 0 } },
        { 6264, 20, 24, { 0x00a, 0x600f0f, 0, 0 } },
        { 6264, 25, 29, { 0x00a, 0xcaffff, 0, 0 } },
        { 6264, 72, 80, { 0x00a, 0x600f0f, 0, 0 } },
        { 6264, 81, 89, { 0x00a, 0xcaffff, 0, 0 } },
        { 6272, 256, 285, { 0x20a, 0x0bffff, 0, 0 } },
        /* NAVSS0: the secure proxy's rings 768-877; GCNTRTI channel 0 */
        { 4128, 768, 877, { 0x20a, 0x0bffff, 0, 0 } },
        { 4320, 256, 256, { 0x00a, 0xc52222, 0, 0 } },
    };
    static const uint32_t r6156[8] = {
        0x21a, 0xcaffff, 0xc32222, 0xc32222, 0x285b0000, 0, 0x2a47ffff, 0,
    };
    static const uint32_t r6268[8] = {
        0x00a, 0xc3ffff, 0xc3ffff, 0xc3ffff, 0x2a480000, 0, 0x2a4fffff, 0,
    };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(rg); i++) {
        const uint32_t w[8] = {
            rg[i].ctl, 0xcaffff, 0x600f0f, rg[i].p2, rg[i].lo, 0, rg[i].hi, 0,
        };

        expect_words(qts, rg[i].id, rg[i].r, 8, w);
    }
    expect_words(qts, 6156, 1, 8, r6156);
    expect_words(qts, 6268, 0, 8, r6268);
    for (int i = 0; i < ARRAY_SIZE(ch); i++) {
        for (int c = ch[i].first; c <= ch[i].last; c++) {
            expect_words(qts, ch[i].id, c, 4, ch[i].w);
        }
    }
    /* UDMAP0's channel 0 of each channel region is enabled either way */
    g_assert_cmphex(qtest_readl(qts, REG(6244, 0, CONTROL)), ==, CTL_EN);
    g_assert_cmphex(qtest_readl(qts, REG(6244, 48, CONTROL)), ==, CTL_EN);

    /* 6250 as booted: everyone may read PSILCFG0, Linux may not write */
    linux_read(qts, 0x2a268000, false);
    linux_write_blocked(qts, 0x2a268000);
    expect_log(qts, 6250, 7, 0x2a268000, D2_WRITE);
    qtest_quit(qts);
}


/* one 4-byte debug access (other-debug) as the Linux master: blocked or not */
static void debug_access(QTestState *qts, uint64_t a, bool write,
                         bool expect_blocked)
{
    uint64_t b;

    linux_ns(qts);
    b = blocked(qts);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-debug", true);
    if (write) {
        qtest_writel(qts, a, 0);
    } else {
        qtest_readl(qts, a);
    }
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-debug", false);
    g_assert_cmpuint(blocked(qts), ==, b + expect_blocked);
}

/*
 * A channelized firewall checks an access against the channel its
 * address falls in (one channel a 4 KB page of the protected interface,
 * channels numbered on over the firewall's channel regions): a channel
 * open to Priv-ID 96 alone blocks Linux (code 3, logged with the
 * firewall's ID) and lets Priv-ID 96 pass; with read permission for
 * Linux its read passes and its write is blocked (code 7). The same
 * page is under the interface's region based firewall too: with the
 * channel open to all, that firewall's region blocks.
 */
static void test_channels(void)
{
    static const struct { int id, ch; uint64_t a; int pair, pair_n; } c[] = {
        { 6146, 20, 0x2a580000 + 20 * PG, 6148, 3 },
        { 6160, 270, 0x2b800000 + 270 * PG + 0x18, 6176, 4 },   /* CFG_RT */
        { 6160, 290, 0x2a280000 + 4 * PG, 6176, 4 },            /* CFG_MON */
        { 6208, 200, 0x2a700000 + 200 * PG, 6240, 7 },          /* INTR */
        { 6208, 300, 0x2a600000 + 44 * PG, 6240, 7 },           /* GCNTRTI */
        { 6244, 40, 0x2aa00000 + 40 * PG, 6248, 6 },            /* TCHANRT */
        { 6244, 90, 0x2a800000 + 42 * PG, 6248, 6 },            /* RCHANRT */
        { 6256, 30, 0x2a500000 + 30 * PG, 6260, 1 },
        { 6264, 40, 0x2a480000 + 40 * PG, 6268, 1 },
        { 6272, 270, 0x2b000000 + 270 * PG + 0x400, 6288, 1 },
        { 4128, 900, 0x38000000 + 900 * PG + 0x400, 4160, 1 },
        /* NAVSS0's INTA0: 4320 under 4352 (INTR, GCNTRTI) */
        { 4320, 100, 0x33d00000 + 100 * PG, 4352, 8 },
        { 4320, 300, 0x33800000 + 44 * PG, 4352, 8 },
        /* NAVSS0's RINGACC0: 4224 under 4288 (CFG_RT, CFG_MON) */
        { 4224, 700, 0x3c000000 + 700 * PG + 0x18, 4288, 4 },
        { 4224, 1030, 0x32000000 + 6 * PG, 4288, 4 },
    };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        const int id = c[i].id, ch = c[i].ch, pair = c[i].pair;
        const uint64_t a = c[i].a;
        uint32_t p[3];
        int r;

        g_test_message("firewall %d channel %d", id, ch);
        r = region_of(qts, pair, c[i].pair_n, a);
        for (int k = 0; k < 3; k++) {
            p[k] = qtest_readl(qts, REG(pair, r, PERM0 + k));
        }
        /* the region based firewall open; the neighbours off */
        set_perms(qts, pair, r, P_ANY, 0, 0);
        set_chan(qts, id, ch - 1, 0, 0);
        set_chan(qts, id, ch + 1, 0, 0);

        set_chan(qts, id, ch, CTL_EN | CTL_CACHE_MODE, P_DMSC_ONLY);
        linux_read(qts, a, true);
        expect_log(qts, id, 3, a, D2_READ);
        linux_read(qts, a - PG, false);
        linux_read(qts, a + PG, false);
        dmsc_read_passes(qts, a);

        tifs(qts);
        set_chan(qts, id, ch, CTL_EN | CTL_CACHE_MODE, P_ID1_NS_READ);
        linux_read(qts, a, false);
        linux_write_blocked(qts, a);
        expect_log(qts, id, 7, a, D2_WRITE);

        /*
         * A debug access: the slot without a DEBUG bit gives a debug
         * error (code 5, DATA2 DEBUG bit 11) though it allows the read;
         * NONSEC_SUPV_DEBUG alone lets the debug read and write through,
         * not the plain write.
         */
        debug_access(qts, a, false, true);
        expect_log(qts, id, 5, a, D2_READ | 0x800);
        set_chan(qts, id, ch, CTL_EN | CTL_CACHE_MODE, 0x010800);
        debug_access(qts, a, true, false);
        debug_access(qts, a, false, false);
        linux_write_blocked(qts, a);
        expect_log(qts, id, 7, a, D2_WRITE);

        /* a channel that is not enabled passes */
        set_chan(qts, id, ch, 0, P_DMSC_ONLY);
        linux_read(qts, a, false);

        /* the channel open to all: the region based firewall decides */
        tifs(qts);
        set_chan(qts, id, ch, CTL_EN | CTL_CACHE_MODE, P_ANY);
        linux_read(qts, a, false);
        tifs(qts);
        set_perms(qts, pair, r, P_DMSC_ONLY, 0, 0);
        linux_read(qts, a, true);
        expect_log(qts, pair, 3, a, D2_READ);
        dmsc_read_passes(qts, a);

        tifs(qts);
        set_perms(qts, pair, r, p[0], p[1], p[2]);
        set_chan(qts, id, ch, 0, 0);
    }
    qtest_quit(qts);
}

/*
 * A channelized firewall's last channel ends before the interface's
 * range does: UDMAP0's 6244 has 48 TCHANRT channels (0x2AA00000-
 * 0x2AA2FFFF) where 6248's region covers 0x2AA00000-0x2AA3FFFF, and
 * RINGACC0's 6160 has 286 CFG_RT channels (to 0x2B91DFFF) under 6176's
 * 0x2B800000-0x2BBFFFFF. The page after the last channel is in no
 * channel (it does not meet the next channel region's first channel)
 * and only the region based firewall checks it.
 */
static void test_chan_end(void)
{
    static const struct { int id, last; uint64_t a; int pair, pair_n; } c[] = {
        { 6244, 47, 0x2aa00000 + 47 * PG, 6248, 6 },
        { 6160, 285, 0x2b800000 + 285 * PG + 0x18, 6176, 4 },
    };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        const int id = c[i].id, pair = c[i].pair;
        const uint64_t a = c[i].a;
        int r = region_of(qts, pair, c[i].pair_n, a);

        g_assert_cmpint(r, ==, region_of(qts, pair, c[i].pair_n, a + PG));
        set_perms(qts, pair, r, P_ANY, 0, 0);
        /* the last channel and the next channel region's first: closed */
        set_chan(qts, id, c[i].last, CTL_EN | CTL_CACHE_MODE, P_DMSC_ONLY);
        set_chan(qts, id, c[i].last + 1, CTL_EN | CTL_CACHE_MODE,
                 P_DMSC_ONLY);
        linux_read(qts, a, true);
        expect_log(qts, id, 3, a, D2_READ);
        linux_read(qts, a + PG, false);

        tifs(qts);
        set_perms(qts, pair, r, P_DMSC_ONLY, 0, 0);
        linux_read(qts, a + PG, true);
        expect_log(qts, pair, 3, a + PG, D2_READ);
    }
    qtest_quit(qts);
}

/*
 * The one-region firewalls: a region whose CONTROL.ENABLE is 0 (the
 * reset value) passes every access; enabled for Priv-ID 96 alone it
 * blocks Linux (code 3) and lets Priv-ID 96 pass; with read permission
 * for Linux its read passes and its write is blocked (code 7).
 */
static void test_regions(void)
{
    static const struct { int id; uint64_t a; int chan, ch; } c[] = {
        { 6249, 0x28381000, 0, 0 },             /* UDMASS_ECCAGGR0 */
        { 6251, 0x285e0000, 0, 0 },             /* PSILSS0 */
        { 6252, 0x28380000, 0, 0 },             /* ECCAGGR0 */
        { 6253, 0x28540000, 0, 0 },             /* INTR0 */
        { 6254, 0x2a264000, 0, 0 },             /* MCRC0 */
        { 6260, 0x2a500000 + 30 * PG, 6256, 30 },
        { 6268, 0x2a4e0000, 0, 0 },             /* past 6264's channels */
        { 6269, 0x28000000, 0, 0 },             /* MSRAM0 */
        { 6270, 0x28010000, 0, 0 },             /* MSRAM1 */
        { 6288, 0x2b200000, 0, 0 },             /* past 6272's channels */
        { 4160, 0x38000000 + 900 * PG + 0x400, 4128, 900 },
        { 4161, 0x30000000, 0, 0 },             /* NAVSS0 MSRAM0 */
    };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        const int id = c[i].id;
        const uint64_t a = c[i].a;
        uint32_t save[4];

        g_test_message("firewall %d", id);
        for (int k = 0; k < 4; k++) {
            save[k] = qtest_readl(qts, REG(id, 0, k));
        }
        if (c[i].chan) {
            set_chan(qts, c[i].chan, c[i].ch, 0, 0);
        }
        qtest_writel(qts, REG(id, 0, CONTROL), 0);
        linux_read(qts, a, false);

        tifs(qts);
        set_perms(qts, id, 0, P_DMSC_ONLY, 0, 0);
        qtest_writel(qts, REG(id, 0, CONTROL), CTL_EN);
        linux_read(qts, a, true);
        expect_log(qts, id, 3, a, D2_READ);
        dmsc_read_passes(qts, a);

        tifs(qts);
        set_perms(qts, id, 0, 0, P_ID1_NS_READ, 0);
        linux_read(qts, a, false);
        linux_write_blocked(qts, a);
        expect_log(qts, id, 7, a, D2_WRITE);

        qtest_writel(qts, REG(id, 0, CONTROL), 0);
        linux_read(qts, a, false);
        tifs(qts);
        set_perms(qts, id, 0, save[1], save[2], save[3]);
        qtest_writel(qts, REG(id, 0, CONTROL), save[0]);
    }
    qtest_quit(qts);
}

/*
 * The firewalls of several regions (PROXY0 6148, RINGACC0 6176, INTA0
 * 6240, UDMAP0 6248), each region over one interface of the module:
 * every region checks its own range (closed to all but Priv-ID 96 it
 * blocks Linux there, code 3); with that region disabled and the others
 * still enabled its range is in no region (code 2).
 */
static void test_multi_regions(void)
{
    static const struct { int id, ch; } off[] = {
        { 6146, 0 }, { 6160, 0 }, { 6160, 286 }, { 6208, 0 }, { 6208, 256 },
        { 6244, 0 }, { 6244, 48 },
    };
    static const Fw fw[] = {
        { 6148, 3, false }, { 6176, 4, false }, { 6240, 7, false },
        { 6248, 6, false },
    };
    QTestState *qts = start();

    /* the first channel of each channelized firewall over them: off */
    for (int i = 0; i < ARRAY_SIZE(off); i++) {
        set_chan(qts, off[i].id, off[i].ch, 0, 0);
    }
    for (int i = 0; i < ARRAY_SIZE(fw); i++) {
        const int id = fw[i].id;

        for (int r = 0; r < fw[i].n; r++) {
            uint32_t save[4];
            uint64_t a;

            g_test_message("firewall %d region %d", id, r);
            tifs(qts);
            for (int k = 0; k < 4; k++) {
                save[k] = qtest_readl(qts, REG(id, r, k));
            }
            g_assert_cmphex(save[CONTROL], ==, CTL_EN);
            a = qtest_readl(qts, REG(id, r, START_L));

            set_perms(qts, id, r, P_DMSC_ONLY, 0, 0);
            linux_read(qts, a, true);
            expect_log(qts, id, 3, a, D2_READ);
            dmsc_read_passes(qts, a);

            tifs(qts);
            qtest_writel(qts, REG(id, r, CONTROL), 0);
            linux_read(qts, a, true);
            expect_log(qts, id, 2, a, D2_READ);

            set_perms(qts, id, r, save[1], save[2], save[3]);
            qtest_writel(qts, REG(id, r, CONTROL), save[0]);
        }
    }
    qtest_quit(qts);
}

/*
 * LOCK (CONTROL bit 4) is write-1-to-set: a locked channel or region
 * takes no further write and is still enforced; a machine reset (the
 * only reset the model gives these registers) puts back the workbook's
 * resets and system firmware's boot configuration.
 */
static void test_lock_reset(void)
{
    static const uint32_t mon[4] = { 0x20a, 0xc32222, 0, 0 };
    static const uint32_t cfg[8] = {
        0x00a, 0xcaffff, 0x600f0f, 0xc32222, 0x28440000, 0, 0x2847ffff, 0,
    };
    static const uint32_t ecc[8] = {
        0, 0, 0, 0, 0x28381000, 0, 0x28381fff, 0,
    };
    static const uint32_t locked[4] = {
        CTL_EN | CTL_LOCK | CTL_CACHE_MODE, P_DMSC_ONLY, 0, 0,
    };
    const uint64_t a = 0x2a280000 + 14 * PG;    /* 6160 channel 300 */
    QTestState *qts = start();

    expect_words(qts, 6160, 300, 4, mon);
    expect_words(qts, 6176, 0, 8, cfg);
    expect_words(qts, 6249, 0, 8, ecc);

    set_chan(qts, 6160, 300, CTL_EN | CTL_LOCK | CTL_CACHE_MODE, P_DMSC_ONLY);
    expect_words(qts, 6160, 300, 4, locked);
    qtest_writel(qts, REG(6160, 300, CONTROL), 0);
    set_perms(qts, 6160, 300, P_ANY, P_ANY, P_ANY);
    expect_words(qts, 6160, 300, 4, locked);
    linux_read(qts, a, true);
    expect_log(qts, 6160, 3, a, D2_READ);

    qtest_writel(qts, REG(6176, 0, START_L), 0x28450000);
    qtest_writel(qts, REG(6176, 0, CONTROL), CTL_EN | CTL_LOCK);
    qtest_writel(qts, REG(6176, 0, START_L), 0x28440000);
    qtest_writel(qts, REG(6176, 0, PERM2), 0);
    qtest_writel(qts, REG(6176, 0, CONTROL), 0);
    g_assert_cmphex(qtest_readl(qts, REG(6176, 0, CONTROL)), ==,
                    CTL_EN | CTL_LOCK);
    g_assert_cmphex(qtest_readl(qts, REG(6176, 0, START_L)), ==, 0x28450000);
    g_assert_cmphex(qtest_readl(qts, REG(6176, 0, PERM2)), ==, 0xc32222);

    set_perms(qts, 6249, 0, P_DMSC_ONLY, 0, 0);
    qtest_writel(qts, REG(6249, 0, END_L), 0x283813ff);
    qtest_writel(qts, REG(6249, 0, CONTROL), CTL_EN);
    linux_read(qts, 0x28381000, true);          /* left pending */

    qtest_system_reset(qts);
    tifs(qts);
    expect_words(qts, 6160, 300, 4, mon);
    expect_words(qts, 6176, 0, 8, cfg);
    expect_words(qts, 6249, 0, 8, ecc);
    g_assert_cmphex(qtest_readl(qts, GLB_MCU + HEADER0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GLB_MCU + DATA0), ==, 0);
    linux_read(qts, a, false);
    linux_read(qts, 0x28381000, false);
    qtest_quit(qts);
}

/*
 * The MCU NAVSS module reset (TRM 5.3.2 Table 5-28: WKUP_PSC_0
 * psc_mod_wklp_wkup_alwayson_rs drives MCU_NAVSS_0 modss_rst_mod_g_rst_n;
 * sheet 184: every row resets on vd2gclk_mod_g_rst_n). WKUP_PSC0 LPSC 0
 * into SwRstDisable (and SyncReset) puts firewalls 6146-6288 back at the
 * workbook's resets, system firmware's boot configuration and a LOCK
 * gone, and clears MCU_NAVSS0_MODSS_DMSC_GLB; a main NAVSS firewall
 * (4161) keeps its value. Disable (no module reset) keeps them.
 */
#define WKUP_PSC        0x42000000ULL
#define MDCTL0          (WKUP_PSC + 0xa00)
#define PTCMD           (WKUP_PSC + 0x120)

static void wkup_lpsc0(QTestState *qts, uint32_t next)
{
    tifs(qts);
    qtest_writel(qts, MDCTL0, next);
    qtest_writel(qts, PTCMD, 1);
    g_assert_cmphex(qtest_readl(qts, WKUP_PSC + 0x800) & 0x1f, ==, next);
}

static void test_module_reset(void)
{
    static const uint32_t mon[4] = { 0x20a, 0xc32222, 0, 0 };
    static const uint32_t cfg[8] = {
        0x00a, 0xcaffff, 0x600f0f, 0xc32222, 0x28440000, 0, 0x2847ffff, 0,
    };
    static const uint32_t cfg_reset[8] = {
        0, 0, 0, 0, 0x285d0000, 0, 0x285d0fff, 0,
    };
    static const uint32_t ecc[8] = {
        0, 0, 0, 0, 0x28381000, 0, 0x28381fff, 0,
    };
    static const uint32_t zero[4] = { 0 };
    const uint64_t a = 0x2a280000 + 14 * PG;    /* 6160 channel 300 */
    QTestState *qts = start();

    expect_words(qts, 6160, 300, 4, mon);
    expect_words(qts, 6176, 0, 8, cfg);
    for (int k = 0; k < 2; k++) {
        tifs(qts);
        set_chan(qts, 6160, 300, CTL_EN | CTL_LOCK | CTL_CACHE_MODE,
                 P_DMSC_ONLY);
        set_perms(qts, 6249, 0, P_DMSC_ONLY, 0, 0);
        qtest_writel(qts, REG(6249, 0, END_L), 0x283813ff);
        qtest_writel(qts, REG(6249, 0, CONTROL), CTL_EN);
        qtest_writel(qts, REG(4161, 0, PERM0), P_ANY);
        linux_read(qts, a, true);
        expect_log(qts, 6160, 3, a, D2_READ);   /* read out: cleared */
        linux_read(qts, a, true);               /* left pending */

        /* Disable: clock off, the module reset released: all kept */
        wkup_lpsc0(qts, 2);
        wkup_lpsc0(qts, 3);
        g_assert_cmphex(qtest_readl(qts, REG(6160, 300, CONTROL)), ==,
                        CTL_EN | CTL_LOCK | CTL_CACHE_MODE);
        g_assert_cmphex(qtest_readl(qts, GLB_MCU + HEADER0), !=, 0);
        g_assert_cmphex(qtest_readl(qts, REG(6176, 0, CONTROL)), ==,
                        k ? 0 : 0xa);       /* boot config until reset */

        /* SwRstDisable (k 0) or SyncReset (k 1), then Enable */
        wkup_lpsc0(qts, k ? 1 : 0);
        wkup_lpsc0(qts, 3);
        expect_words(qts, 6160, 300, 4, zero);
        expect_words(qts, 6176, 0, 8, cfg_reset);
        expect_words(qts, 6249, 0, 8, ecc);
        g_assert_cmphex(qtest_readl(qts, GLB_MCU + HEADER0), ==, 0);
        g_assert_cmphex(qtest_readl(qts, GLB_MCU + DATA0), ==, 0);
        g_assert_cmphex(qtest_readl(qts, REG(4161, 0, PERM0)), ==, P_ANY);
        /* the cleared channel no longer blocks; 6176 is off */
        linux_read(qts, a, false);
        linux_read(qts, 0x28381000, false);
        tifs(qts);
        g_assert_cmphex(qtest_readl(qts, GLB_MCU + HEADER0), ==, 0);
    }
    qtest_quit(qts);
}

/*
 * 6240 (UDMASS_INTA0, regions 0-6) matches on 48 bits (sheet 184
 * REGION_r_START/END_ADDRESS_H[15:0] = address bits 47:32, the end
 * inclusive).  Region 0 (CFG 283C0000h-283C0FFFh as booted) moved to
 * 1_283C0000h-1_283C0FFFh no longer covers its 32-bit range: an access
 * there is in no region (code 2).  With only END_H = 1 the region runs
 * from 283C0000h to 1_283C0FFFh and so covers I2G (region 3, disabled
 * here): closed to all but Priv-ID 96 it blocks Linux there (code 3).
 */
static void test_h_words(void)
{
    static const struct { int id, ch; } off[] = {
        { 6208, 0 }, { 6208, 256 }, { 6244, 0 }, { 6244, 48 },
    };
    const uint64_t cfg = 0x283c0000, i2g = 0x28570000;
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(off); i++) {
        set_chan(qts, off[i].id, off[i].ch, 0, 0);
    }
    g_assert_cmphex(qtest_readl(qts, REG(6240, 0, START_L)), ==, cfg);
    g_assert_cmphex(qtest_readl(qts, REG(6240, 3, START_L)), ==, i2g);
    linux_read(qts, cfg, false);

    tifs(qts);
    qtest_writel(qts, REG(6240, 0, START_H), 0xffff0001);
    qtest_writel(qts, REG(6240, 0, END_H), 0xffff0001);
    g_assert_cmphex(qtest_readl(qts, REG(6240, 0, START_H)), ==, 1);
    g_assert_cmphex(qtest_readl(qts, REG(6240, 0, END_H)), ==, 1);
    linux_read(qts, cfg, true);
    expect_log(qts, 6240, 2, cfg, D2_READ);

    qtest_writel(qts, REG(6240, 0, START_H), 0);
    set_perms(qts, 6240, 0, P_DMSC_ONLY, 0, 0);
    qtest_writel(qts, REG(6240, 3, CONTROL), 0);
    linux_read(qts, i2g, true);
    expect_log(qts, 6240, 3, i2g, D2_READ);
    dmsc_read_passes(qts, i2g);

    tifs(qts);
    qtest_writel(qts, REG(6240, 0, END_H), 0);
    linux_read(qts, i2g, true);
    expect_log(qts, 6240, 2, i2g, D2_READ);
    qtest_quit(qts);
}

/*
 * The workbook's resets with system firmware's boot configuration left
 * out (ti-dmsc fwl-boot off, the state the boot ROM leaves): every
 * region and channel of the unit's firewalls is disabled with no
 * permission (CONTROL ENABLE 0, BACKGROUND 0, PERMISSION_0-2 0), and the
 * regions the boot configuration renumbers come out of reset in the
 * register sheet's order: 6176 (MCU RINGACC0 configuration) r0 GCFG
 * 285D0000h, r1 CFG 28440000h, r2 RT 2B800000h, r3 MON 2A280000h; 6288
 * (MCU RINGACC0 FIFOs) r0 2B000000h-2B3FFFFFh; H words 0, END_L 11:0
 * FFFh.
 */
static void test_unbooted_resets(void)
{
    static const struct { int id, r; uint32_t lo, hi; } rg[] = {
        { 6176, 0, 0x285d0000, 0x285d0fff },    /* RINGACC0 GCFG */
        { 6176, 1, 0x28440000, 0x2847ffff },    /* RINGACC0 CFG */
        { 6176, 2, 0x2b800000, 0x2bbfffff },    /* RINGACC0 RT */
        { 6176, 3, 0x2a280000, 0x2a29ffff },    /* RINGACC0 MON */
        { 6288, 0, 0x2b000000, 0x2b3fffff },    /* RINGACC0 FIFOs */
    };
    static const uint32_t zero[4] = { 0 };
    QTestState *qts = qtest_init("-machine j784s4-evm "
                                 "-global ti-dmsc.fwl-boot=off");

    tifs(qts);
    for (int i = 0; i < ARRAY_SIZE(fws); i++) {
        for (int r = 0; r < fws[i].n; r++) {
            expect_words(qts, fws[i].id, r, 4, zero);
        }
    }
    for (int i = 0; i < ARRAY_SIZE(rg); i++) {
        const uint32_t w[8] = { 0, 0, 0, 0, rg[i].lo, 0, rg[i].hi, 0 };

        expect_words(qts, rg[i].id, rg[i].r, 8, w);
    }
    qtest_quit(qts);
}

/*
 * The same for the main NAVSS's other firewalls (sheet 163_NAVSS0, the
 * ring accelerator's configuration, the interrupt aggregator, UDMAP,
 * BCDMA, ECC aggregator, PSIL), which system firmware's boot
 * configuration rewrites on a booted machine: with it left out every
 * region and channel reads CONTROL and PERMISSION_0-2 0 (channels: 4224
 * CFG_RT 1024 + CFG_MON 32, 4320 INTR 256 + GCNTRTI 512, 4368 TCHANRT
 * 341 + RCHANRT 82, 4388 TCHANRT 16 + RCHANRT 32) and every region's
 * START/END the workbook's reset range in the register sheet's order
 * (4288 r0 GCFG 31160000h, r1 CFG 31080000h, r2 RT 3C000000h, r3 MON
 * 32000000h; 4384 r0 UDMAP0 CFG 31150000h; ...), H words 0.
 */
static void test_unbooted_navss0(void)
{
    static const Fw nf[] = {
        { 4224, 1056, true }, { 4288, 4, false }, { 4320, 768, true },
        { 4352, 8, false }, { 4368, 423, true }, { 4384, 6, false },
        { 4388, 48, true }, { 4392, 7, false }, { 4393, 1, false },
        { 4394, 1, false }, { 4395, 1, false },
    };
    static const struct { int id, r; uint32_t lo, hi; } rg[] = {
        { 4288, 0, 0x31160000, 0x31160fff },
        { 4288, 1, 0x31080000, 0x310bffff },
        { 4288, 2, 0x3c000000, 0x3c3fffff },
        { 4288, 3, 0x32000000, 0x3201ffff },
        { 4352, 0, 0x30802000, 0x30802fff },
        { 4352, 1, 0x30940000, 0x3094ffff },
        { 4352, 2, 0x33d00000, 0x33dfffff },
        { 4352, 3, 0x31100000, 0x31101fff },
        { 4352, 4, 0x31110000, 0x31113fff },
        { 4352, 5, 0x31040000, 0x31043fff },
        { 4352, 6, 0x33800000, 0x339fffff },
        { 4352, 7, 0x30880000, 0x3088ffff },
        { 4384, 0, 0x31150000, 0x31150fff },
        { 4384, 1, 0x30d00000, 0x30d03fff },
        { 4384, 2, 0x30b00000, 0x30b1ffff },
        { 4384, 3, 0x30c00000, 0x30c07fff },
        { 4384, 4, 0x35000000, 0x351fffff },
        { 4384, 5, 0x34000000, 0x3407ffff },
        { 4392, 0, 0x311a0000, 0x311a0fff },
        { 4392, 1, 0x35840000, 0x35840fff },
        { 4392, 2, 0x35880000, 0x35881fff },
        { 4392, 3, 0x35c00000, 0x35c0ffff },
        { 4392, 4, 0x35d00000, 0x35d1ffff },
        { 4392, 5, 0x35e00000, 0x35e7ffff },
        { 4392, 6, 0x35900000, 0x35903fff },
        { 4393, 0, 0x31001000, 0x31001fff },
        { 4394, 0, 0x31f78000, 0x31f78fff },
        { 4395, 0, 0x31170000, 0x31170fff },
    };
    static const uint32_t zero[4] = { 0 };
    QTestState *qts = qtest_init("-machine j784s4-evm "
                                 "-global ti-dmsc.fwl-boot=off");

    tifs(qts);
    for (int i = 0; i < ARRAY_SIZE(nf); i++) {
        for (int r = 0; r < nf[i].n; r++) {
            expect_words(qts, nf[i].id, r, 4, zero);
        }
    }
    for (int i = 0; i < ARRAY_SIZE(rg); i++) {
        const uint32_t w[8] = { 0, 0, 0, 0, rg[i].lo, 0, rg[i].hi, 0 };

        expect_words(qts, rg[i].id, rg[i].r, 8, w);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-modss-fwl/h-words", test_h_words);
    qtest_add_func("/j784s4-modss-fwl/view", test_view);
    qtest_add_func("/j784s4-modss-fwl/resets", test_resets);
    qtest_add_func("/j784s4-modss-fwl/module-reset", test_module_reset);
    qtest_add_func("/j784s4-modss-fwl/boot", test_boot);
    qtest_add_func("/j784s4-modss-fwl/channels", test_channels);
    qtest_add_func("/j784s4-modss-fwl/chan-end", test_chan_end);
    qtest_add_func("/j784s4-modss-fwl/regions", test_regions);
    qtest_add_func("/j784s4-modss-fwl/multi-regions", test_multi_regions);
    qtest_add_func("/j784s4-modss-fwl/lock-reset", test_lock_reset);
    qtest_add_func("/j784s4-modss-fwl/unbooted-resets",
                   test_unbooted_resets);
    qtest_add_func("/j784s4-modss-fwl/unbooted-navss0",
                   test_unbooted_navss0);
    return g_test_run();
}
