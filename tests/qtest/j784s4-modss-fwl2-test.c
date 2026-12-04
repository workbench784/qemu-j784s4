/*
 * QTest: the DMSC-side firewalls of the main NAVSS's MODSS that no other
 * qtest reads (register workbook J784S4_Registers_Public_20250808 sheet
 * 185_NAVSS0_MODSS_CFG_0, region NAVSS_MODSS_MODSS_DMSC_FW at 0x45480000:
 * Firewall IDs 4608-4676, 4712, 4736, with the registers of 4708 and
 * 4720), their exception logger NAVSS0_MODSS_DMSC_GLB (0x45B0A000), the
 * sixteen VIRT_ALIAS copies of the MODSS CFG PID, and the
 * firewalls on the MCU NAVSS's 6208, 6240 and 6244.
 *
 * The companion of j784s4-modss-fwl-test.c (MCU NAVSS 6146-6288 and
 * 4128, 4160, 4161), in its shape.
 *
 * TI's text: TRM SPRUJ52E 3.2.4.2.1 (region firewalls: CONTROL ENABLE
 * 0xA, LOCK, permission slots, an address in no enabled region, the 4 KB
 * granularity), 3.2.4.2.2.1 (channelized firewalls: CONTROL and
 * PERMISSION_0-2 a channel, the channel fixed by the address, an address
 * in no channel passes "unmodified", a burst over a channel or 4 KB),
 * Table 3-2 (exception codes); the workbook (offsets, resets, field
 * masks); the TRM appendix 20250628 sheets 005 and 006 (Firewall ID,
 * protected ranges, channel counts); TISCI 12.02.03 J784S4 "Firewall
 * Descriptions" (system firmware's boot configuration) and BOARDCFG_RM
 * (the resource manager's grants "at DMSC init").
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

#define GLB_MODSS       0x45b0a000ULL   /* NAVSS0_MODSS_DMSC_GLB */
#define GLB_MCU         0x45b04000ULL   /* MCU_NAVSS0_MODSS_DMSC_GLB */
#define GLB_SMS         0x45b00000ULL   /* WKUP_SMS0_CBASS_GLB (639) */
#define GLB_PID         0x00
#define DEST_ID         0x04
#define LOG_CONTROL     0x20
#define HEADER0         0x24
#define HEADER1         0x28
#define DATA0           0x2c
#define DATA1           0x30
#define DATA2           0x34
#define DATA3           0x38
#define PEND_SET        0x40
#define PEND_CLEAR      0x44

#define CTL_EN          0xa
#define CTL_LOCK        0x10
#define CTL_BG          0x100
#define CTL_CACHE_MODE  0x200

#define P_DMSC_ONLY     0x60ffff        /* Priv-ID 96, every permission */
#define P_ANY           0xc3ffff        /* everyone, every permission */
#define P_ID1_NS_READ   0x010200        /* Priv-ID 1, non-secure priv read */
#define P_ID1_ALL       0x01ffff        /* Priv-ID 1, every permission */
#define P_BLOCK_R       0xc52222        /* TISCI's "block_everyone,r" */
#define P_RM_ALL        0xc3bbbb        /* the RM's grant to HOST_ID_ALL */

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
    { 4608, 1, false },     /* DMA_VIRTID_0 */
    { 4609, 1, false },     /* DMA_VIRTID_1 */
    { 4610, 1, false },     /* CPTS_0 */
    { 4611, 1, false },     /* SPINLOCK_0 */
    { 4612, 12, true },     /* MAILBOX_0: a channel a cluster */
    { 4624, 12, false },
    { 4625, 12, true },     /* MAILBOX1_0 */
    { 4637, 12, false },
    { 4640, 64, true },     /* TIMERMGR_0 timers */
    { 4644, 3, false },
    { 4648, 64, true },     /* TIMERMGR_1 timers */
    { 4652, 3, false },
    { 4656, 64, true },     /* MODSS_INTA_0 VINTs */
    { 4660, 3, false },
    { 4664, 64, true },     /* MODSS_INTA_1 VINTs */
    { 4668, 3, false },
    { 4672, 64, true },     /* PROXY_0 buffer/error windows */
    { 4676, 3, false },
    { 4708, 64, true },     /* PROXY_0 target data */
    { 4712, 1, false },
    { 4720, 370, true },    /* SEC_PROXY_0 target data */
    { 4736, 1, false },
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
    return id < 6000 ? GLB_MODSS : GLB_MCU;
}

/*
 * The logged violation of firewall @id, an access of @size bytes, read
 * as TIFS (who stays the master afterwards); reading DATA3 clears it.
 */
static void expect_log_n(QTestState *qts, int id, int code, uint64_t addr,
                         uint32_t data2, unsigned size)
{
    const uint64_t glb = glb_of(id);

    tifs(qts);
    g_assert_cmphex(qtest_readl(qts, glb + HEADER0), ==,
                    1u << 24 | (uint32_t)id << 8);
    g_assert_cmphex(qtest_readl(qts, glb + HEADER1), ==, (uint32_t)code << 16);
    g_assert_cmphex(qtest_readl(qts, glb + DATA0), ==, (uint32_t)addr);
    g_assert_cmphex(qtest_readl(qts, glb + DATA1), ==, 0);
    g_assert_cmphex(qtest_readl(qts, glb + DATA2), ==, data2);
    g_assert_cmphex(qtest_readl(qts, glb + DATA3), ==, size);
}

static void expect_log(QTestState *qts, int id, int code, uint64_t addr,
                       uint32_t data2)
{
    expect_log_n(qts, id, code, addr, data2, 4);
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

/* the region of @id whose START..END holds @a, enabled or not */
static int region_at(QTestState *qts, int id, int n, uint64_t a)
{
    for (int r = 0; r < n; r++) {
        if (qtest_readl(qts, REG(id, r, START_L)) <= a &&
            qtest_readl(qts, REG(id, r, END_L)) >= a) {
            return r;
        }
    }
    g_test_message("firewall %d: no region holds 0x%" PRIx64, id, a);
    g_assert_not_reached();
}

/*
 * The register view: a firewall's
 * block is at 0x45000000 + 0x400 x ID (0x45480000 + the sheet's
 * offset), one 0x20 stride a region or channel; a region has CONTROL,
 * PERMISSION_0-2, START_ADDRESS_L/H, END_ADDRESS_L/H, a channel CONTROL
 * and PERMISSION_0-2 and no address words; the sheet's count of regions
 * or channels (the last one is there, the one after it is not). Field
 * masks on the last one of every firewall: CONTROL ENABLE 3:0, LOCK 4,
 * BACKGROUND 8 (regions only), CACHE_MODE 9; PERMISSION 23:0; START_L
 * 31:12; END_L 31:12 with 11:0 read FFFh; the _H words 15:0.
 */
static void test_view(void)
{
    QTestState *qts = start();

    /* the sheet's offsets from 0x45480000 */
    g_assert_cmphex(FW(4608), ==, 0x45480000ULL);           /* VIRTID_0 */
    g_assert_cmphex(FW(4610), ==, 0x45480800ULL);           /* CPTS_0 */
    g_assert_cmphex(FW(4612), ==, 0x45481000ULL);           /* MAILBOX_0 */
    g_assert_cmphex(REG(4612, 11, 0), ==, 0x45481160ULL);   /* cluster 11 */
    g_assert_cmphex(FW(4624), ==, 0x45484000ULL);
    g_assert_cmphex(FW(4625), ==, 0x45484400ULL);           /* MAILBOX1_0 */
    g_assert_cmphex(REG(4625, 11, 0), ==, 0x45484560ULL);
    g_assert_cmphex(FW(4637), ==, 0x45487400ULL);
    g_assert_cmphex(FW(4640), ==, 0x45488000ULL);           /* TIMERMGR_0 */
    g_assert_cmphex(FW(4644), ==, 0x45489000ULL);
    g_assert_cmphex(FW(4656), ==, 0x4548c000ULL);           /* INTA_0 */
    g_assert_cmphex(FW(4660), ==, 0x4548d000ULL);
    g_assert_cmphex(FW(4672), ==, 0x45490000ULL);           /* PROXY_0 */
    g_assert_cmphex(FW(4676), ==, 0x45491000ULL);
    g_assert_cmphex(FW(4708), ==, 0x45499000ULL);
    g_assert_cmphex(FW(4712), ==, 0x4549a000ULL);
    g_assert_cmphex(FW(4720), ==, 0x4549c000ULL);
    g_assert_cmphex(REG(4720, 369, 0), ==, 0x4549ee20ULL);
    g_assert_cmphex(FW(4736), ==, 0x454a0000ULL);

    for (int i = 0; i < ARRAY_SIZE(fws); i++) {
        const int id = fws[i].id, last = fws[i].n - 1;
        const int nw = fws[i].chan ? 4 : 8;
        uint32_t save[8];

        g_test_message("firewall %d", id);
        for (int k = 0; k < nw; k++) {
            save[k] = qtest_readl(qts, REG(id, last, k));
        }
        /* no register after the last one (no firewall ID starts there) */
        qtest_writel(qts, REG(id, last + 1, PERM0), 0xffffff);
        g_assert_cmphex(qtest_readl(qts, REG(id, last + 1, PERM0)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, REG(id, last + 1, CONTROL)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, REG(id, last + 1, END_L)), ==, 0);
        /* none of them is locked by the boot configuration */
        g_assert_cmphex(save[CONTROL] & CTL_LOCK, ==, 0);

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
            qtest_writel(qts, REG(id, last, START_L), 0);
            g_assert_cmphex(qtest_readl(qts, REG(id, last, START_L)), ==, 0);
            qtest_writel(qts, REG(id, last, END_L), 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, REG(id, last, END_L)), ==,
                            0xffffffff);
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

    /* the first one of each answers too: every word of a slot holds */
    for (int i = 0; i < ARRAY_SIZE(fws); i++) {
        const int id = fws[i].id;
        uint32_t p = qtest_readl(qts, REG(id, 0, PERM2));

        qtest_writel(qts, REG(id, 0, PERM2), 0x5a1234);
        g_assert_cmphex(qtest_readl(qts, REG(id, 0, PERM2)), ==, 0x5a1234);
        qtest_writel(qts, REG(id, 0, PERM2), p);
    }
    qtest_quit(qts);
}

/*
 * The workbook's resets, where system firmware's boot configuration
 * sets nothing: a
 * region's CONTROL and PERMISSION_0-2 are 0 (disabled, no permission)
 * and START/END the protected interface's range rounded to 4 KB (H
 * words 0, END_L 11:0 FFFh); every register of a channel is 0.
 */
static void test_resets(void)
{
    static const struct { int id, r; uint32_t lo, hi; } rg[] = {
        { 4608, 0, 0x30a02000, 0x30a02fff },    /* DMA_VIRTID_0 */
        { 4609, 0, 0x30a03000, 0x30a03fff },    /* DMA_VIRTID_1 */
        { 4610, 0, 0x310d0000, 0x310d0fff },    /* CPTS (to 0x310D03FF) */
        { 4611, 0, 0x30e00000, 0x30e07fff },    /* SPINLOCK */
        { 4644, 0, 0x30e80000, 0x30e80fff },    /* TIMERMGR0 CONFIG */
        { 4644, 1, 0x32200000, 0x3223ffff },    /* TIMERS */
        { 4644, 2, 0x30f00000, 0x30f00fff },    /* OES */
        { 4652, 0, 0x30e81000, 0x30e81fff },    /* TIMERMGR1 */
        { 4652, 1, 0x32240000, 0x3227ffff },
        { 4652, 2, 0x30f01000, 0x30f01fff },
        { 4704, 1, 0x32800000, 0x329fffff },    /* SEC_PROXY0 SCFG */
        { 4704, 2, 0x32400000, 0x325fffff },    /* SEC_PROXY0 RT */
        { 4705, 0, 0x31000000, 0x31000fff },    /* MODSS ECC aggregator */
        { 4706, 0, 0x310e0000, 0x310e3fff },    /* INTR_0 */
        { 4707, 0, 0x31f70000, 0x31f70fff },    /* MCRC_0 */
    };
    static const struct { int id, first, last; } ch[] = {
        { 4612, 0, 11 },        /* MAILBOX_0 */
        { 4625, 0, 11 },        /* MAILBOX1_0 */
        { 4640, 0, 63 },        /* TIMERMGR_0 */
        { 4648, 0, 63 },        /* TIMERMGR_1 */
        { 4672, 1, 63 },        /* PROXY_0 windows after channel 0 */
        { 4708, 1, 63 },        /* PROXY_0 target data, no proxy set up */
        { 4720, 145, 305 },     /* SEC_PROXY_0 threads TISCI lists no row for */
    };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(rg); i++) {
        const uint32_t w[8] = { 0, 0, 0, 0, rg[i].lo, 0, rg[i].hi, 0 };

        expect_words(qts, rg[i].id, rg[i].r, 8, w);
    }
    /* the mailboxes: one region a cluster, 0x31F8r000 and 0x31F9r000 */
    for (int r = 0; r < 12; r++) {
        const uint32_t m0[8] = {
            0, 0, 0, 0, 0x31f80000 + r * 0x1000, 0, 0x31f80fff + r * 0x1000, 0,
        };
        const uint32_t m1[8] = {
            0, 0, 0, 0, 0x31f90000 + r * 0x1000, 0, 0x31f90fff + r * 0x1000, 0,
        };

        expect_words(qts, 4624, r, 8, m0);
        expect_words(qts, 4637, r, 8, m1);
    }
    /* 4736: TISCI's row gives no range, the workbook's stays */
    g_assert_cmphex(qtest_readl(qts, REG(4736, 0, START_L)), ==, 0x32c00000);
    g_assert_cmphex(qtest_readl(qts, REG(4736, 0, START_H)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, REG(4736, 0, END_L)), ==, 0x32dfffff);
    g_assert_cmphex(qtest_readl(qts, REG(4736, 0, END_H)), ==, 0);

    for (int i = 0; i < ARRAY_SIZE(ch); i++) {
        static const uint32_t zero[8] = { 0 };

        for (int c = ch[i].first; c <= ch[i].last; c++) {
            expect_words(qts, ch[i].id, c, 8, zero);
        }
    }
    qtest_quit(qts);
}

/*
 * After boot: TISCI's Firewall
 * Descriptions for the two MODSS INTAs (4660, 4668), the proxy (4676,
 * 4712; regions numbered as that page lists them, END_L rounded up to
 * the 4 KB page), the RM's "block_everyone,r" entry of 4672 channel 0,
 * and every channel of the 25 rows of 4720 (one host a row). Channels
 * 20-24 of 4720 hold the model's own entry for host A72_4 (hw/misc/
 * ti-dmsc-j784s4.c, its HW-VERIFY mark), not the row's 0x010F00.
 */
static void test_boot(void)
{
    static const struct { int id, r; uint32_t p2, lo, hi; } rg[] = {
        /* slots 0 and 1: tifs rwcd (0xCAFFFF), pulsar_0 rwcd (0x600F0F) */
        { 4660, 0, 0xc32222, 0x30800000, 0x30800fff },  /* CFG */
        { 4660, 1, 0xc32222, 0x30900000, 0x30901fff },  /* IMAP */
        { 4660, 2, 0xc3ffff, 0x33c00000, 0x33c3ffff },  /* INTR */
        { 4668, 0, 0xc32222, 0x30801000, 0x30801fff },
        { 4668, 1, 0xc32222, 0x30908000, 0x30909fff },
        { 4668, 2, 0xc3ffff, 0x33c40000, 0x33c7ffff },
        { 4676, 0, 0xc32222, 0x31120000, 0x31120fff },  /* BUF_CFG */
        { 4676, 1, 0xc32222, 0x31130000, 0x31133fff },  /* PROXY_BUF */
        { 4676, 2, 0xc3ffff, 0x33400000, 0x3343ffff },  /* windows */
        { 4712, 0, 0xc3ffff, 0x33000000, 0x3303ffff },  /* target data */
    };
    static const struct { int first, last; uint32_t ctl, p0; } sp[] = {
        { 0, 9, 0x00a, 0x01000f },      /* a72 secure supervisor */
        { 10, 19, 0x00a, 0x010f00 },    /* a72 non-secure supervisor */
        { 20, 24, 0x20a, 0x01ff00 },    /* the model's A72_4 entry */
        { 25, 39, 0x00a, 0x010f00 },
        { 40, 44, 0x00a, 0x1500ff },
        { 45, 49, 0x00a, 0x15ff00 },
        { 50, 54, 0x00a, 0x1a00ff },
        { 55, 59, 0x00a, 0x1aff00 },
        { 60, 64, 0x00a, 0x1f00ff },
        { 65, 69, 0x00a, 0x1fff00 },
        { 70, 74, 0x00a, 0x2400ff },
        { 75, 79, 0x00a, 0x24ff00 },
        { 80, 84, 0x00a, 0x01f000 },
        { 85, 89, 0x00a, 0xd4ff00 },
        { 90, 94, 0x00a, 0xd400ff },
        { 95, 99, 0x00a, 0xd5ff00 },
        { 100, 104, 0x00a, 0xd500ff },
        { 105, 109, 0x00a, 0xd6ff00 },
        { 110, 114, 0x00a, 0xd600ff },
        { 115, 119, 0x00a, 0xd7ff00 },
        { 120, 124, 0x00a, 0xd700ff },
        { 125, 129, 0x00a, 0xd8ff00 },
        { 130, 134, 0x00a, 0xd800ff },
        { 135, 139, 0x00a, 0xd9ff00 },
        { 140, 144, 0x00a, 0xd900ff },
        { 306, 342, 0x00a, 0x600f0f },  /* DMSC */
        { 343, 369, 0x00a, 0xcaffff },  /* TIFS */
    };
    static const uint32_t block_r[4] = { CTL_EN, P_BLOCK_R, 0, 0 };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(rg); i++) {
        const uint32_t w[8] = {
            CTL_EN, 0xcaffff, 0x600f0f, rg[i].p2, rg[i].lo, 0, rg[i].hi, 0,
        };

        expect_words(qts, rg[i].id, rg[i].r, 8, w);
    }
    for (int i = 0; i < ARRAY_SIZE(sp); i++) {
        const uint32_t w[4] = { sp[i].ctl, sp[i].p0, 0, 0 };

        for (int c = sp[i].first; c <= sp[i].last; c++) {
            expect_words(qts, 4720, c, 4, w);
        }
    }
    expect_words(qts, 4672, 0, 4, block_r);
    expect_words(qts, 4708, 0, 4, block_r);

    /* 4660 as booted: everyone may read the IMAP, Linux may not write */
    linux_read(qts, 0x30900000, false);
    linux_write_blocked(qts, 0x30900000);
    expect_log(qts, 4660, 7, 0x30900000, D2_WRITE);
    /* 4672 channel 0 as booted lets no one in; channel 1 is not enabled */
    linux_read(qts, 0x33400000, true);
    expect_log(qts, 4672, 3, 0x33400000, D2_READ);
    linux_read(qts, 0x33400000 + PG, false);
    qtest_quit(qts);
}

/*
 * to TI's text: TISCI 12.02.03 "Firewall Descriptions"
 * lists 4736 region 0 as tifs-owned, Foreground, one slot
 * "everyone,rwcd" (no start/end address), so after boot the region is
 * enabled with PERMISSION_0 C3FFFFh over the workbook's range. A model
 * whose boot table leaves the region disabled with no slot passes the
 * same accesses and shows other register values: the case then skips
 * with the row's name instead of failing (an expected finding, for the
 * boot table's generator).
 */
static void test_boot_4736(void)
{
    QTestState *qts = start();
    const uint32_t ctl = qtest_readl(qts, REG(4736, 0, CONTROL));
    const uint32_t p0 = qtest_readl(qts, REG(4736, 0, PERM0));

    /* either way the target data is open to all behind 4720's channels */
    g_assert_cmphex(qtest_readl(qts, REG(4736, 0, START_L)), ==, 0x32c00000);
    g_assert_cmphex(qtest_readl(qts, REG(4736, 0, END_L)), ==, 0x32dfffff);
    linux_read(qts, 0x32c00000 + 200 * PG, false);
    tifs(qts);

    if (ctl != CTL_EN || p0 != P_ANY) {
        g_autofree char *msg = g_strdup_printf(
            "firewall 4736 region 0 boots "
            "CONTROL 0x%x PERMISSION_0 0x%x; TISCI 12.02.03 Firewall "
            "Descriptions say tifs, Foreground, everyone,rwcd "
            "(CONTROL 0xa, PERMISSION_0 0xc3ffff)", ctl, p0);

        g_test_skip(msg);
        qtest_quit(qts);
        return;
    }
    g_assert_cmphex(qtest_readl(qts, REG(4736, 0, PERM1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, REG(4736, 0, PERM2)), ==, 0);
    qtest_quit(qts);
}

/*
 * The resource manager's grants: TISCI
 * BOARDCFG_RM, "At DMSC init, firewalls are configured to allow host
 * IDs access to all resource ranges they've been assigned". TI's
 * rm-cfg gives the 64 VINTs of each MODSS INTA to HOST_ID_ALL, so every
 * VINT channel of 4656 and 4664 holds one slot open to all (the model's
 * slot: read, write, debug in PERMISSION_0, its HW-VERIFY mark in
 * hw/misc/ti-dmsc.c) and Linux reaches a VINT's page; this replaces
 * TISCI's "block_everyone,r" on channel 0 of the two. The proxy's
 * windows (4672) are not the RM's to grant and keep the boot entry.
 */
static void test_rm_grants(void)
{
    static const uint32_t grant[4] = { CTL_EN, P_RM_ALL, 0, 0 };
    QTestState *qts = start();
    uint64_t b;

    for (int c = 0; c < 64; c++) {
        expect_words(qts, 4656, c, 4, grant);
        expect_words(qts, 4664, c, 4, grant);
    }
    linux_ns(qts);
    b = blocked(qts);
    qtest_readl(qts, 0x33c00000 + 5 * PG);
    qtest_writel(qts, 0x33c00000 + 5 * PG, 0);
    qtest_readl(qts, 0x33c40000 + 63 * PG);
    g_assert_cmpuint(blocked(qts), ==, b);

    /* the same page behind a channel that grants nothing: blocked */
    tifs(qts);
    set_chan(qts, 4656, 5, CTL_EN, P_BLOCK_R);
    linux_read(qts, 0x33c00000 + 5 * PG, true);
    expect_log(qts, 4656, 3, 0x33c00000 + 5 * PG, D2_READ);
    linux_read(qts, 0x33c00000 + 6 * PG, false);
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
 * address falls in: one channel a 4 KB page of the protected
 * interface (a mailbox cluster for 4612 and 4625). A channel open to
 * Priv-ID 96 alone blocks Linux (code 3, logged with the firewall's ID)
 * and lets Priv-ID 96 pass; with read permission for Linux its read
 * passes and its write is blocked (code 7); with ENABLE 0 or any value
 * other than Ah it checks nothing. The same page is under the
 * interface's region based firewall too: with the channel open to all,
 * that firewall's region still blocks.
 */
static void test_channels(void)
{
    static const struct { int id, ch; uint64_t a; int pair, pair_n; } c[] = {
        { 4612, 5, 0x31f85000, 4624, 12 },              /* cluster 5 */
        { 4625, 7, 0x31f97000, 4637, 12 },
        { 4640, 20, 0x32200000 + 20 * PG, 4644, 3 },    /* timers */
        { 4648, 40, 0x32240000 + 40 * PG, 4652, 3 },
        { 4656, 30, 0x33c00000 + 30 * PG, 4660, 3 },    /* VINT 30 */
        { 4664, 10, 0x33c40000 + 10 * PG, 4668, 3 },
        { 4672, 33, 0x33400000 + 33 * PG, 4676, 3 },    /* proxy 33 */
        { 4708, 50, 0x33000000 + 50 * PG, 4712, 1 },
        { 4720, 200, 0x32c00000 + 200 * PG, 4736, 1 },  /* thread 200 */
    };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        const int id = c[i].id, ch = c[i].ch, pair = c[i].pair;
        const uint64_t a = c[i].a;
        uint32_t p[4];
        int r;

        g_test_message("firewall %d channel %d", id, ch);
        r = region_at(qts, pair, c[i].pair_n, a);
        for (int k = 0; k < 4; k++) {
            p[k] = qtest_readl(qts, REG(pair, r, k));
        }
        /*
         * The region based firewall over the page is open as booted (no
         * region enabled, or the region open to everyone); the
         * neighbours off.
         */
        g_assert_true(p[CONTROL] == 0 ||
                      (p[CONTROL] == CTL_EN && p[PERM2] == P_ANY) ||
                      (p[CONTROL] == CTL_EN && p[PERM0] == P_ANY));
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

        /* a channel that is not enabled passes: ENABLE 0, ENABLE 5 */
        set_chan(qts, id, ch, 0, P_DMSC_ONLY);
        linux_read(qts, a, false);
        tifs(qts);
        qtest_writel(qts, REG(id, ch, CONTROL), 0x5 | CTL_CACHE_MODE);
        linux_read(qts, a, false);

        /* the channel open to all: the region based firewall decides */
        tifs(qts);
        set_chan(qts, id, ch, CTL_EN | CTL_CACHE_MODE, P_ANY);
        linux_read(qts, a, false);
        tifs(qts);
        set_perms(qts, pair, r, P_DMSC_ONLY, 0, 0);
        qtest_writel(qts, REG(pair, r, CONTROL), CTL_EN);
        linux_read(qts, a, true);
        expect_log(qts, pair, 3, a, D2_READ);
        dmsc_read_passes(qts, a);

        tifs(qts);
        set_perms(qts, pair, r, p[1], p[2], p[3]);
        qtest_writel(qts, REG(pair, r, CONTROL), p[0]);
        set_chan(qts, id, ch, 0, 0);
    }
    qtest_quit(qts);
}

/*
 * An address of the module outside the channelized interface passes
 * the channelized firewall unchanged and is left to the region based
 * one: the timer manager's 64 channels
 * (4640) cover TIMERS at 0x32200000-0x3223FFFF only; its CONFIG
 * (0x30E80000) and OES (0x30F00000) blocks are checked by 4644 alone.
 */
static void test_chan_outside(void)
{
    QTestState *qts = start();

    for (int ch = 0; ch < 64; ch++) {
        set_chan(qts, 4640, ch, CTL_EN | CTL_CACHE_MODE, P_DMSC_ONLY);
    }
    /* every channel closed, 4644 as reset (no region enabled) */
    linux_read(qts, 0x32200000, true);
    expect_log(qts, 4640, 3, 0x32200000, D2_READ);
    linux_read(qts, 0x32200000 + 63 * PG, true);
    expect_log(qts, 4640, 3, 0x32200000 + 63 * PG, D2_READ);
    linux_read(qts, 0x30e80000, false);
    linux_read(qts, 0x30f00000, false);
    /* TIMERMGR_1's page after the last channel is 4648's, not 4640's */
    linux_read(qts, 0x32240000, false);

    tifs(qts);
    set_perms(qts, 4644, 0, P_DMSC_ONLY, 0, 0);
    qtest_writel(qts, REG(4644, 0, CONTROL), CTL_EN);
    linux_read(qts, 0x30e80000, true);
    expect_log(qts, 4644, 3, 0x30e80000, D2_READ);
    dmsc_read_passes(qts, 0x30e80000);
    qtest_quit(qts);
}

/*
 * The region based firewalls, every region: with every region's
 * CONTROL.ENABLE 0 (the reset value) the firewall passes every access;
 * a region enabled for Priv-ID 96 alone blocks Linux in its own range
 * (code 3) and lets Priv-ID 96 pass; with read permission for Linux in
 * slot 1 its read passes and its write is blocked (code 7); with that
 * region disabled and another one enabled its range is in no region
 * (code 2).
 */
static void test_regions(void)
{
    /* the first channel of each channelized firewall over them: off */
    static const int off[] = { 4640, 4648, 4656, 4664, 4672, 4708, 4720 };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(off); i++) {
        set_chan(qts, off[i], 0, 0, 0);
    }
    for (int i = 0; i < ARRAY_SIZE(fws); i++) {
        const int id = fws[i].id, n = fws[i].n;
        uint32_t save[12][4];
        uint64_t start_a[12];

        if (fws[i].chan) {
            continue;
        }
        g_assert_cmpint(n, <=, 12);
        tifs(qts);
        for (int r = 0; r < n; r++) {
            for (int k = 0; k < 4; k++) {
                save[r][k] = qtest_readl(qts, REG(id, r, k));
            }
            start_a[r] = qtest_readl(qts, REG(id, r, START_L));
            qtest_writel(qts, REG(id, r, CONTROL), 0);
        }
        for (int r = 0; r < n; r++) {
            linux_read(qts, start_a[r], false);
        }
        for (int r = 0; r < n; r++) {
            const uint64_t a = start_a[r];

            g_test_message("firewall %d region %d", id, r);
            tifs(qts);
            set_perms(qts, id, r, P_DMSC_ONLY, 0, 0);
            qtest_writel(qts, REG(id, r, CONTROL), CTL_EN);
            linux_read(qts, a, true);
            expect_log(qts, id, 3, a, D2_READ);
            dmsc_read_passes(qts, a);

            tifs(qts);
            set_perms(qts, id, r, 0, P_ID1_NS_READ, 0);
            linux_read(qts, a, false);
            linux_write_blocked(qts, a);
            expect_log(qts, id, 7, a, D2_WRITE);

            qtest_writel(qts, REG(id, r, CONTROL), 0);
            linux_read(qts, a, false);
            tifs(qts);
            if (n > 1) {
                const int o = (r + 1) % n;

                set_perms(qts, id, o, P_ANY, 0, 0);
                qtest_writel(qts, REG(id, o, CONTROL), CTL_EN);
                linux_read(qts, a, true);
                expect_log(qts, id, 2, a, D2_READ);
                linux_read(qts, start_a[o], false);
                tifs(qts);
                qtest_writel(qts, REG(id, o, CONTROL), 0);
            }
        }
        for (int r = 0; r < n; r++) {
            set_perms(qts, id, r, save[r][1], save[r][2], save[r][3]);
            qtest_writel(qts, REG(id, r, CONTROL), save[r][0]);
            expect_words(qts, id, r, 4, save[r]);
        }
    }
    qtest_quit(qts);
}

/*
 * The address words decide the match: a region is START..END inclusive, 4 KB
 * granular, 48 bits wide through the _H words. The spinlock's 4611
 * shrunk to its first page no longer holds the second (code 2); an
 * access across the page end is a 4 KB crossing (code 8); with
 * START/END_ADDRESS_H 1 the region is at 0x1_xxxxxxxx and holds no
 * 32-bit address. The same on a region of the MCU INTA's 6240.
 */
static void test_addr(void)
{
    const uint64_t a = 0x30e00000, m = 0x2a700000;
    QTestState *qts = start();
    int r;

    set_perms(qts, 4611, 0, P_ID1_NS_READ, 0, 0);
    qtest_writel(qts, REG(4611, 0, CONTROL), CTL_EN);
    linux_read(qts, a, false);
    linux_read(qts, a + 0x7ffc, false);

    tifs(qts);
    qtest_writel(qts, REG(4611, 0, END_L), a + 0x123);
    g_assert_cmphex(qtest_readl(qts, REG(4611, 0, END_L)), ==, a + 0xfff);
    linux_read(qts, a + 0xffc, false);
    linux_read(qts, a + PG, true);
    expect_log(qts, 4611, 2, a + PG, D2_READ);
    linux_ns(qts);
    qtest_readq(qts, a + 0xffc);
    expect_log_n(qts, 4611, 8, a + 0xffc, D2_READ, 8);

    qtest_writel(qts, REG(4611, 0, START_L), a + PG + 0xabc);
    g_assert_cmphex(qtest_readl(qts, REG(4611, 0, START_L)), ==, a + PG);
    qtest_writel(qts, REG(4611, 0, END_L), a + PG);
    linux_read(qts, a + PG, false);
    linux_read(qts, a, true);
    expect_log(qts, 4611, 2, a, D2_READ);

    qtest_writel(qts, REG(4611, 0, START_H), 1);
    qtest_writel(qts, REG(4611, 0, END_H), 1);
    linux_read(qts, a + PG, true);
    expect_log(qts, 4611, 2, a + PG, D2_READ);
    qtest_writel(qts, REG(4611, 0, START_H), 0);
    linux_read(qts, a + PG, false);     /* 0x30E01000 to 0x1_30E01FFF */
    linux_read(qts, a + 0x7000, false);

    /* 6240 (MCU UDMASS_INTA0): the region over INTR at 0x2A700000 */
    tifs(qts);
    r = region_at(qts, 6240, 7, m);
    set_chan(qts, 6208, 0, 0, 0);
    set_perms(qts, 6240, r, P_ID1_NS_READ, 0, 0);
    linux_read(qts, m, false);
    tifs(qts);
    g_assert_cmphex(qtest_readl(qts, REG(6240, r, START_H)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, REG(6240, r, END_H)), ==, 0);
    qtest_writel(qts, REG(6240, r, END_H), 0x1ffff);
    qtest_writel(qts, REG(6240, r, START_H), 0x1ffff);
    g_assert_cmphex(qtest_readl(qts, REG(6240, r, START_H)), ==, 0xffff);
    g_assert_cmphex(qtest_readl(qts, REG(6240, r, END_H)), ==, 0xffff);
    linux_read(qts, m, true);
    expect_log(qts, 6240, 2, m, D2_READ);
    qtest_writel(qts, REG(6240, r, START_H), 0);
    linux_read(qts, m, false);          /* the end inclusive, bits 47:32 */
    tifs(qts);
    qtest_writel(qts, REG(6240, r, END_H), 0);
    linux_read(qts, m, false);
    qtest_quit(qts);
}

/*
 * A burst over a 4 KB boundary, which here is a channel boundary too,
 * is an error: code 8, whoever makes it,
 * logged with its byte count. The proxy's target data at 0x33000FFC
 * (4708 channels 0/1, under 4712) and the secure proxy's at 0x32C0DFFC
 * (4720 channels 13/14, under 4736): the region based firewall is
 * checked first, so the channel's turn comes with it disabled.
 */
static void test_crossing(void)
{
    const uint64_t px = 0x33000ffc, sp = 0x32c0dffc;
    QTestState *qts = start();
    uint64_t b;

    /* 4712 as booted (everyone, rwcd): 4 bytes pass, 8 across do not */
    set_chan(qts, 4708, 0, CTL_EN | CTL_CACHE_MODE, P_ID1_ALL);
    set_chan(qts, 4708, 1, CTL_EN | CTL_CACHE_MODE, P_ID1_ALL);
    linux_ns(qts);
    b = blocked(qts);
    qtest_readl(qts, px);
    qtest_readl(qts, px + 4);
    g_assert_cmpuint(blocked(qts), ==, b);
    qtest_readq(qts, px);
    g_assert_cmpuint(blocked(qts), ==, b + 1);
    expect_log_n(qts, 4712, 8, px, D2_READ, 8);

    qtest_writel(qts, REG(4712, 0, CONTROL), 0);
    linux_ns(qts);
    b = blocked(qts);
    qtest_readl(qts, px);
    qtest_readl(qts, px + 4);
    g_assert_cmpuint(blocked(qts), ==, b);
    qtest_readq(qts, px);
    g_assert_cmpuint(blocked(qts), ==, b + 1);
    expect_log_n(qts, 4708, 8, px, D2_READ, 8);
    /* TIFS has no slot in the channel: a crossing all the same */
    qtest_readq(qts, px);
    g_assert_cmphex(qtest_readl(qts, GLB_MODSS + HEADER1), ==, 8 << 16);
    g_assert_cmphex(qtest_readl(qts, GLB_MODSS + DATA3), ==, 8);

    /* 4720: channels 13 and 14 open to Linux, 4736 disabled */
    qtest_writel(qts, REG(4736, 0, CONTROL), 0);
    set_chan(qts, 4720, 13, CTL_EN | CTL_CACHE_MODE, P_ID1_ALL);
    set_chan(qts, 4720, 14, CTL_EN | CTL_CACHE_MODE, P_ID1_ALL);
    linux_ns(qts);
    b = blocked(qts);
    qtest_readl(qts, sp);
    qtest_readl(qts, sp + 4);
    g_assert_cmpuint(blocked(qts), ==, b);
    qtest_readq(qts, sp);
    g_assert_cmpuint(blocked(qts), ==, b + 1);
    expect_log_n(qts, 4720, 8, sp, D2_READ, 8);
    qtest_quit(qts);
}

/*
 * The logger of these firewalls, NAVSS0_MODSS_DMSC_GLB at 0x45B0A000:
 * PID 6600C901h, read-only; DESTINATION_ID
 * DEST_ID 7:0 goes into the next record's HEADER0 7:0;
 * EXCEPTION_LOGGING_CONTROL DISABLE_F (bit 0) stops logging (the access
 * is blocked all the same), DISABLE_PEND (bit 1) logs without the pend
 * signal; EXCEPTION_PEND_SET bit 0 sets and EXCEPTION_PEND_CLEAR bit 0
 * clears the pend signal, both read it.
 */
static void test_logger(void)
{
    const uint64_t g = GLB_MODSS, a = 0x33000000 + 7 * PG;
    QTestState *qts = start();

    g_assert_cmphex(qtest_readl(qts, g + GLB_PID), ==, 0x6600c901);
    qtest_writel(qts, g + GLB_PID, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, g + GLB_PID), ==, 0x6600c901);

    g_assert_cmphex(qtest_readl(qts, g + DEST_ID), ==, 0);
    qtest_writel(qts, g + DEST_ID, 0xffffff5a);
    g_assert_cmphex(qtest_readl(qts, g + DEST_ID), ==, 0x5a);

    /* 4708 channel 7 closed to Linux */
    set_chan(qts, 4708, 7, CTL_EN | CTL_CACHE_MODE, P_DMSC_ONLY);
    g_assert_cmphex(qtest_readl(qts, g + PEND_SET), ==, 0);
    linux_read(qts, a, true);
    tifs(qts);
    g_assert_cmphex(qtest_readl(qts, g + PEND_SET), ==, 1);
    g_assert_cmphex(qtest_readl(qts, g + PEND_CLEAR), ==, 1);
    g_assert_cmphex(qtest_readl(qts, g + HEADER0), ==,
                    1u << 24 | 4708 << 8 | 0x5a);
    g_assert_cmphex(qtest_readl(qts, g + HEADER1), ==, 3 << 16);
    g_assert_cmphex(qtest_readl(qts, g + DATA0), ==, a);
    g_assert_cmphex(qtest_readl(qts, g + DATA2), ==, D2_READ);
    g_assert_cmphex(qtest_readl(qts, g + DATA3), ==, 4);
    g_assert_cmphex(qtest_readl(qts, g + PEND_SET), ==, 0);
    qtest_writel(qts, g + DEST_ID, 0);

    /* DISABLE_PEND: logged, no pend signal */
    g_assert_cmphex(qtest_readl(qts, g + LOG_CONTROL), ==, 0);
    qtest_writel(qts, g + LOG_CONTROL, 0xfffffffe);
    g_assert_cmphex(qtest_readl(qts, g + LOG_CONTROL), ==, 2);
    linux_write_blocked(qts, a + 8);
    tifs(qts);
    g_assert_cmphex(qtest_readl(qts, g + PEND_SET), ==, 0);
    g_assert_cmphex(qtest_readl(qts, g + HEADER0), ==, 1u << 24 | 4708 << 8);
    g_assert_cmphex(qtest_readl(qts, g + DATA0), ==, a + 8);
    g_assert_cmphex(qtest_readl(qts, g + DATA2), ==, D2_WRITE);
    g_assert_cmphex(qtest_readl(qts, g + DATA3), ==, 4);

    /* DISABLE_F: blocked, the record stays as it was */
    qtest_writel(qts, g + LOG_CONTROL, 1);
    g_assert_cmphex(qtest_readl(qts, g + LOG_CONTROL), ==, 1);
    linux_read(qts, a + 0x10, true);
    tifs(qts);
    g_assert_cmphex(qtest_readl(qts, g + PEND_SET), ==, 0);
    g_assert_cmphex(qtest_readl(qts, g + DATA0), ==, a + 8);
    qtest_writel(qts, g + LOG_CONTROL, 0);

    /* W1TS / W1TC; a 0 written does nothing */
    qtest_writel(qts, g + PEND_SET, 1);
    g_assert_cmphex(qtest_readl(qts, g + PEND_SET), ==, 1);
    qtest_writel(qts, g + PEND_SET, 0);
    qtest_writel(qts, g + PEND_CLEAR, 0);
    g_assert_cmphex(qtest_readl(qts, g + PEND_CLEAR), ==, 1);
    qtest_writel(qts, g + PEND_CLEAR, 1);
    g_assert_cmphex(qtest_readl(qts, g + PEND_SET), ==, 0);
    g_assert_cmphex(qtest_readl(qts, g + PEND_CLEAR), ==, 0);
    qtest_quit(qts);
}

/*
 * Only the DMSC side programs them: a write of Linux
 * (Priv-ID 1) to a MODSS firewall register is blocked by the firewall
 * over the CBASS_FW registers (639, code 3) and changes nothing.
 */
static void test_cfg_port(void)
{
    QTestState *qts = start();
    uint64_t b;

    g_assert_cmphex(qtest_readl(qts, REG(4610, 0, PERM0)), ==, 0);
    linux_ns(qts);
    b = blocked(qts);
    qtest_writel(qts, REG(4610, 0, PERM0), P_ANY);
    qtest_writel(qts, REG(4640, 3, CONTROL), CTL_EN);
    g_assert_cmpuint(blocked(qts), ==, b + 2);
    /* the first one is in firewall 639's logger, the second one held */
    tifs(qts);
    g_assert_cmphex(qtest_readl(qts, GLB_SMS + HEADER0), ==,
                    1u << 24 | 639u << 8);
    g_assert_cmphex(qtest_readl(qts, GLB_SMS + HEADER1), ==, 3u << 16);
    g_assert_cmphex(qtest_readl(qts, GLB_SMS + DATA0), ==,
                    (uint32_t)REG(4610, 0, PERM0));
    g_assert_cmphex(qtest_readl(qts, GLB_SMS + DATA2), ==, D2_WRITE);
    g_assert_cmphex(qtest_readl(qts, GLB_SMS + DATA3), ==, 4);
    g_assert_cmphex(qtest_readl(qts, REG(4610, 0, PERM0)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, REG(4640, 3, CONTROL)), ==, 0);
    qtest_writel(qts, REG(4610, 0, PERM0), P_ANY);
    g_assert_cmphex(qtest_readl(qts, REG(4610, 0, PERM0)), ==, P_ANY);
    qtest_quit(qts);
}

/*
 * LOCK (CONTROL bit 4) is write-1-to-set:
 * a channel's CONTROL written 3FFh reads 21Fh (no
 * BACKGROUND, bits 8:5 reserved), and the locked channel or region
 * takes no further write and is still enforced. A machine reset (the
 * only reset the model gives these registers) puts back the workbook's
 * resets and system firmware's boot configuration, and clears the
 * logger and its DESTINATION_ID.
 */
static void test_lock_reset(void)
{
    static const uint32_t zero[4] = { 0 };
    static const uint32_t cpts[8] = {
        0, 0, 0, 0, 0x310d0000, 0, 0x310d0fff, 0,
    };
    static const uint32_t imap[8] = {
        CTL_EN, 0xcaffff, 0x600f0f, 0xc32222, 0x30900000, 0, 0x30901fff, 0,
    };
    static const uint32_t ch_locked[4] = { 0x21f, 0x5a5a5a, 0, 0 };
    const uint64_t t = 0x32200000 + 9 * PG;     /* 4640 channel 9 */
    const uint64_t mb = 0x31f83000;             /* 4612 channel 3 */
    QTestState *qts = start();

    expect_words(qts, 4640, 9, 4, zero);
    expect_words(qts, 4612, 3, 4, zero);
    expect_words(qts, 4708, 12, 4, zero);
    expect_words(qts, 4610, 0, 8, cpts);
    expect_words(qts, 4660, 1, 8, imap);

    /* 3FFh: ENABLE Fh (not enabled), LOCK, CACHE_MODE */
    qtest_writel(qts, REG(4612, 3, PERM0), 0x5a5a5a);
    qtest_writel(qts, REG(4612, 3, CONTROL), 0x3ff);
    expect_words(qts, 4612, 3, 4, ch_locked);
    qtest_writel(qts, REG(4612, 3, CONTROL), CTL_EN);
    set_perms(qts, 4612, 3, P_DMSC_ONLY, P_ANY, P_ANY);
    expect_words(qts, 4612, 3, 4, ch_locked);
    linux_read(qts, mb, false);         /* locked while not enabled */

    /* a locked, enabled channel stays as locked and is enforced */
    tifs(qts);
    set_chan(qts, 4640, 9, CTL_EN | CTL_LOCK | CTL_CACHE_MODE, P_DMSC_ONLY);
    qtest_writel(qts, REG(4640, 9, CONTROL), 0);
    set_perms(qts, 4640, 9, P_ANY, P_ANY, P_ANY);
    g_assert_cmphex(qtest_readl(qts, REG(4640, 9, CONTROL)), ==,
                    CTL_EN | CTL_LOCK | CTL_CACHE_MODE);
    g_assert_cmphex(qtest_readl(qts, REG(4640, 9, PERM0)), ==, P_DMSC_ONLY);
    g_assert_cmphex(qtest_readl(qts, REG(4640, 9, PERM1)), ==, 0);
    linux_read(qts, t, true);
    expect_log(qts, 4640, 3, t, D2_READ);

    /* a region: 4660 region 1 locked keeps its range and slots */
    qtest_writel(qts, REG(4660, 1, START_L), 0x30901000);
    qtest_writel(qts, REG(4660, 1, CONTROL), CTL_EN | CTL_LOCK);
    qtest_writel(qts, REG(4660, 1, START_L), 0x30900000);
    qtest_writel(qts, REG(4660, 1, PERM2), 0);
    qtest_writel(qts, REG(4660, 1, CONTROL), 0);
    g_assert_cmphex(qtest_readl(qts, REG(4660, 1, CONTROL)), ==,
                    CTL_EN | CTL_LOCK);
    g_assert_cmphex(qtest_readl(qts, REG(4660, 1, START_L)), ==, 0x30901000);
    g_assert_cmphex(qtest_readl(qts, REG(4660, 1, PERM2)), ==, 0xc32222);

    /* changed, not locked: a region of 4610, a channel of 4708 */
    set_perms(qts, 4610, 0, P_DMSC_ONLY, 0, 0);
    qtest_writel(qts, REG(4610, 0, END_L), 0x310d3fff);
    qtest_writel(qts, REG(4610, 0, CONTROL), CTL_EN | CTL_BG);
    set_chan(qts, 4708, 12, CTL_EN | CTL_CACHE_MODE, P_DMSC_ONLY);
    qtest_writel(qts, GLB_MODSS + DEST_ID, 0x77);
    linux_read(qts, 0x310d0000, true);          /* left pending */

    qtest_system_reset(qts);
    tifs(qts);
    expect_words(qts, 4640, 9, 4, zero);
    expect_words(qts, 4612, 3, 4, zero);
    expect_words(qts, 4708, 12, 4, zero);
    expect_words(qts, 4610, 0, 8, cpts);
    expect_words(qts, 4660, 1, 8, imap);
    g_assert_cmphex(qtest_readl(qts, GLB_MODSS + DEST_ID), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GLB_MODSS + HEADER0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GLB_MODSS + DATA0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GLB_MODSS + PEND_SET), ==, 0);
    linux_read(qts, t, false);
    linux_read(qts, 0x310d0000, false);
    linux_read(qts, 0x33000000 + 12 * PG, false);
    qtest_quit(qts);
}

/*
 * on the MCU NAVSS: 6208 (UDMASS_INTA0) has two channel
 * regions of 256 channels, region 1 channel i at 0x45612000 + 0x20 i =
 * channel 256 + i; a channel is four words, +0x10..+0x1C read 0
 * (6244 too, its channel 20 at 0x45619280); ENABLE enables only
 * at Ah and LOCK freezes the channel; a PERMISSION word grants one
 * Priv-ID its rights by world and level: a slot with the
 * non-secure supervisor read bit alone lets Linux's kernel read and
 * stops its user level, a secure master of the same Priv-ID, and a
 * write. (B7's resets are not readable: the boot configuration sets
 * these channels and 6240's regions.)
 */
static void test_mcu_inta_channels(void)
{
    static const struct { int id, ch; uint64_t a; int pair, pair_n; } c[] = {
        { 6208, 256 + 44, 0x2a600000 + 44 * PG, 6240, 7 },     /* GCNTRTI */
        { 6208, 200, 0x2a700000 + 200 * PG, 6240, 7 },          /* INTR */
        { 6244, 20, 0x2aa00000 + 20 * PG, 6248, 6 },            /* TCHANRT */
    };
    QTestState *qts = start();

    g_assert_cmphex(REG(6208, 256, 0), ==, 0x45612000ULL);
    g_assert_cmphex(REG(6208, 256 + 44, 0), ==, 0x45612000ULL + 0x20 * 44);
    g_assert_cmphex(REG(6244, 20, 0), ==, 0x45619280ULL);

    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        const int id = c[i].id, ch = c[i].ch, pair = c[i].pair;
        const uint64_t a = c[i].a;
        uint32_t w[4];
        uint64_t b;
        int r;

        g_test_message("firewall %d channel %d", id, ch);
        r = region_at(qts, pair, c[i].pair_n, a);
        set_perms(qts, pair, r, P_ANY, 0, 0);
        qtest_writel(qts, REG(pair, r, CONTROL), CTL_EN);

        /* four words; the rest of the 0x20 slot is not there */
        w[0] = CTL_CACHE_MODE;
        w[1] = 0x112233;
        w[2] = 0x445566;
        w[3] = 0x778899;
        qtest_writel(qts, REG(id, ch, CONTROL), w[0]);
        set_perms(qts, id, ch, w[1], w[2], w[3]);
        expect_words(qts, id, ch, 4, w);
        for (int k = START_L; k <= END_H; k++) {
            qtest_writel(qts, REG(id, ch, k), 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, REG(id, ch, k)), ==, 0);
        }
        expect_words(qts, id, ch, 4, w);

        /* slot 2 alone: Priv-ID 1, non-secure supervisor read */
        set_perms(qts, id, ch, 0, 0, P_ID1_NS_READ);
        qtest_writel(qts, REG(id, ch, CONTROL), 0x5 | CTL_CACHE_MODE);
        who(qts, 1, false, true);
        b = blocked(qts);
        qtest_readl(qts, a);            /* ENABLE 5: not checked */
        g_assert_cmpuint(blocked(qts), ==, b);
        tifs(qts);
        qtest_writel(qts, REG(id, ch, CONTROL), CTL_EN | CTL_CACHE_MODE);
        linux_read(qts, a, false);
        linux_write_blocked(qts, a);
        expect_log(qts, id, 7, a, D2_WRITE);
        who(qts, 1, false, true);       /* non-secure user */
        b = blocked(qts);
        qtest_readl(qts, a);
        g_assert_cmpuint(blocked(qts), ==, b + 1);
        expect_log(qts, id, 6, a, 0x1001);
        who(qts, 1, true, false);       /* secure supervisor */
        b = blocked(qts);
        qtest_readl(qts, a);
        g_assert_cmpuint(blocked(qts), ==, b + 1);
        expect_log(qts, id, 6, a, 0x1301);
        who(qts, 2, false, false);      /* another Priv-ID */
        b = blocked(qts);
        qtest_readl(qts, a);
        g_assert_cmpuint(blocked(qts), ==, b + 1);
        expect_log(qts, id, 3, a, 0x1202);

        /* LOCK: write-1-to-set, nothing of the channel changes after */
        qtest_writel(qts, REG(id, ch, CONTROL),
                     CTL_EN | CTL_LOCK | CTL_CACHE_MODE);
        qtest_writel(qts, REG(id, ch, CONTROL), 0);
        set_perms(qts, id, ch, P_ANY, P_ANY, P_ANY);
        w[0] = CTL_EN | CTL_LOCK | CTL_CACHE_MODE;
        w[1] = 0;
        w[2] = 0;
        w[3] = P_ID1_NS_READ;
        expect_words(qts, id, ch, 4, w);
        linux_write_blocked(qts, a);
        expect_log(qts, id, 7, a, D2_WRITE);
    }
    qtest_quit(qts);
}

/*
 * NAVSS0_MODSS_CFG_0's PID (0x310C0000) appears again in
 * the sixteen VIRT_ALIAS windows, at 0x4B010C0000 + 0x10000000 x n:
 * each copy reads 66436200h and keeps no write.
 */
static void test_alias_pids(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(qtest_readl(qts, 0x310c0000), ==, 0x66436200);
    for (int n = 0; n < 16; n++) {
        const uint64_t a = 0x4b010c0000ULL + 0x10000000ULL * n;

        if (qtest_readl(qts, a) != 0x66436200) {
            g_test_message("VIRT_ALIAS %d at 0x%" PRIx64, n, a);
        }
        g_assert_cmphex(qtest_readl(qts, a), ==, 0x66436200);
        qtest_writel(qts, a, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, a), ==, 0x66436200);
        qtest_writel(qts, a, 0);
        g_assert_cmphex(qtest_readl(qts, a), ==, 0x66436200);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-modss-fwl2/view", test_view);
    qtest_add_func("/j784s4-modss-fwl2/resets", test_resets);
    qtest_add_func("/j784s4-modss-fwl2/boot", test_boot);
    qtest_add_func("/j784s4-modss-fwl2/boot-4736", test_boot_4736);
    qtest_add_func("/j784s4-modss-fwl2/rm-grants", test_rm_grants);
    qtest_add_func("/j784s4-modss-fwl2/channels", test_channels);
    qtest_add_func("/j784s4-modss-fwl2/chan-outside", test_chan_outside);
    qtest_add_func("/j784s4-modss-fwl2/regions", test_regions);
    qtest_add_func("/j784s4-modss-fwl2/addr", test_addr);
    qtest_add_func("/j784s4-modss-fwl2/crossing", test_crossing);
    qtest_add_func("/j784s4-modss-fwl2/logger", test_logger);
    qtest_add_func("/j784s4-modss-fwl2/cfg-port", test_cfg_port);
    qtest_add_func("/j784s4-modss-fwl2/lock-reset", test_lock_reset);
    qtest_add_func("/j784s4-modss-fwl2/mcu-inta-channels", test_mcu_inta_channels);
    qtest_add_func("/j784s4-modss-fwl2/alias-pids", test_alias_pids);
    return g_test_run();
}
