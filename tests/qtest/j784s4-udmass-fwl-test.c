/*
 * QTest: the three DMSC-side firewalls of the NAVSS0 UDMASS whose
 * configuration registers are:
 * 4224 (channelized, NAVSS0_RINGACC_0: region 0 = 1024 ring real-time
 * pages of 4 KB at 0x3C000000, region 1 = 32 ring monitor pages at
 * 0x32000000), 4288 (region based, 4 regions over the ring accelerator)
 * and 4320 (channelized, the UDMASS INTA's VINT pages).
 *
 * TI's text: TRM SPRUJ52E 3.2.4.2.1 (region firewalls: CONTROL ENABLE
 * 0xA, LOCK, BACKGROUND, CACHE_MODE; foreground over background; 4 KB
 * crossing), 3.2.4.2.2.1 (channelized firewalls: one CONTROL and
 * PERMISSION set a channel, the channel from the offset in the region,
 * an address in no channelized region passes, a burst touching two
 * channels is blocked), Table 3-1 (Priv-ID 0xC3 everyone, 0xC5 block),
 * Table 3-2 (exception codes, logger words); the register workbook
 * J784S4_Registers_Public_20250808 sheet 163_NAVSS0, region
 * NAVSS_UDMASS_DMSC_FW (CH_i_CONTROL bits 8:5 reserved, REGION_i_CONTROL
 * BACKGROUND 8, CACHE_MODE 9, LOCK 4 R/W1TS, PERMISSION PRIV_ID 23:16 and
 * 16 permission bits, START/END_ADDRESS_L bits 11:0, _H bits 15:0, every
 * register reset by vd2gclk_mod_g_rst_n). Violations are logged in
 * NAVSS0_UDMASS_DMSC_GLB (TRM Table 2-1, 0x45B0B000).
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

#define GLB             0x45b0b000ULL   /* NAVSS0_UDMASS_DMSC_GLB */
#define HEADER0 0x24
#define HEADER1 0x28
#define DATA0   0x2c
#define DATA1   0x30
#define DATA2   0x34
#define DATA3   0x38

#define RING_RT(r)      (0x3c000000ULL + 0x1000ULL * (r))  /* 4224 ch r */
#define RING_MON(m)     (0x32000000ULL + 0x1000ULL * (m))  /* 4224 ch 1024+m */
#define RING_CFG        0x31080000ULL                      /* 4288 region 0 */

#define CTL_EN          0xa
#define CTL_LOCK        0x10
#define CTL_BG          0x100
#define CTL_CACHE_MODE  0x200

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

/* the logged violation: HEADER0, HEADER1 CODE, DATA0; reading DATA3 clears */
static void expect_log(QTestState *qts, int id, int code, uint32_t addr,
                       uint32_t data2, uint32_t bytecnt)
{
    g_assert_cmphex(qtest_readl(qts, GLB + HEADER0), ==,
                    1u << 24 | (uint32_t)id << 8);
    g_assert_cmphex(qtest_readl(qts, GLB + HEADER1), ==, (uint32_t)code << 16);
    g_assert_cmphex(qtest_readl(qts, GLB + DATA0), ==, addr);
    g_assert_cmphex(qtest_readl(qts, GLB + DATA1), ==, 0);
    if (data2) {
        g_assert_cmphex(qtest_readl(qts, GLB + DATA2), ==, data2);
    }
    g_assert_cmphex(qtest_readl(qts, GLB + DATA3), ==, bytecnt);
}

static void set_chan(QTestState *qts, int id, int ch, uint32_t ctl,
                     uint32_t p0, uint32_t p1, uint32_t p2)
{
    qtest_writel(qts, REG(id, ch, PERM0), p0);
    qtest_writel(qts, REG(id, ch, PERM1), p1);
    qtest_writel(qts, REG(id, ch, PERM2), p2);
    qtest_writel(qts, REG(id, ch, CONTROL), ctl);
}

/*
 * 4224 decodes the channel from the offset in its region:
 * ring 700's page (region 0, channel 700) and ring monitor 5's page
 * (region 1, register set 1029: channels numbered on across the regions)
 * each check their own CONTROL/PERMISSION; the neighbouring channels do
 * not. An address in no channelized region (RINGACC0_CFG, 4288's alone)
 * is not checked by 4224. Each violation is logged with SRC_ID 4224.
 */
static void test_chan_decode(void)
{
    QTestState *qts = start();
    uint32_t cfg = qtest_readl(qts, RING_CFG + 0x40);
    uint64_t b;

    /* channel 700: Priv-ID 96 only; 699 and 701 disabled */
    set_chan(qts, 4224, 700, CTL_EN, 0x60ffff, 0, 0);
    set_chan(qts, 4224, 699, 0, 0, 0, 0);
    set_chan(qts, 4224, 701, 0, 0, 0, 0);
    /* region 1, monitor 5 (register set 1029): Priv-ID 96 only */
    set_chan(qts, 4224, 1029, CTL_EN, 0x60ffff, 0, 0);
    /* monitor 4 (1028): everyone may read, as the boot configuration */
    set_chan(qts, 4224, 1028, CTL_EN | CTL_CACHE_MODE, 0xc32222, 0, 0);
    /* region 0's register set 700 is 0x45420000 + 0x20 x 700 */
    g_assert_cmphex(REG(4224, 700, CONTROL), ==, 0x45425780ULL);
    g_assert_cmphex(qtest_readl(qts, 0x45425780), ==, CTL_EN);
    /* region 1 at +0x8000 (the workbook: NAVSS0 0x45400000 + 0x28000) */
    g_assert_cmphex(qtest_readl(qts, 0x45428000 + 5 * 0x20 + 4), ==,
                    0x60ffff);

    who(qts, 1, false, false);
    b = blocked(qts);
    qtest_readl(qts, RING_RT(699) + 0x18);
    qtest_readl(qts, RING_RT(701) + 0x18);
    g_assert_cmpuint(blocked(qts), ==, b);
    g_assert_cmphex(qtest_readl(qts, RING_RT(700) + 0x18), ==, 0);
    g_assert_cmpuint(blocked(qts), ==, b + 1);
    /* PRIV_ID 1, non-secure, PRIV, READ */
    expect_log(qts, 4224, 3, (uint32_t)RING_RT(700) + 0x18, 0x1201, 4);

    qtest_readl(qts, RING_MON(4));
    g_assert_cmpuint(blocked(qts), ==, b + 1);
    qtest_readl(qts, RING_MON(5) + 0x8);
    g_assert_cmpuint(blocked(qts), ==, b + 2);
    expect_log(qts, 4224, 3, (uint32_t)RING_MON(5) + 0x8, 0x1201, 4);

    /* outside every 4224 channel: 4288 region 0 (everyone r) decides */
    g_assert_cmphex(qtest_readl(qts, RING_CFG + 0x40), ==, cfg);
    g_assert_cmpuint(blocked(qts), ==, b + 2);
    qtest_quit(qts);
}

/*
 * A channel's PERMISSION words are checked like a region's: the
 * Priv-ID (0xC3 any, 0xC5 none), then one of 16 bits by the master's
 * world (secure/non-secure), level (supervisor/user) and direction
 * (read/write). Bits 31:24 of a PERMISSION word are reserved.
 */
static void test_chan_perm(void)
{
    static const struct { bool secure, user; unsigned shift; } m[] = {
        { true, false, 0 }, { true, true, 4 },
        { false, false, 8 }, { false, true, 12 },
    };
    QTestState *qts = start();
    const uint64_t a = RING_RT(700) + 0x18;
    uint64_t b;

    qtest_writel(qts, REG(4224, 700, PERM0), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, REG(4224, 700, PERM0)), ==, 0xffffff);
    set_chan(qts, 4224, 701, 0, 0, 0, 0);

    for (unsigned bit = 0; bit < 16; bit++) {
        if (bit % 4 > 1) {
            continue;       /* cacheable: cache-mode; debug: chan-debug */
        }
        tifs(qts);
        set_chan(qts, 4224, 700, CTL_EN | CTL_CACHE_MODE,
                 0x010000 | 1u << bit, 0, 0);
        for (int k = 0; k < ARRAY_SIZE(m); k++) {
            for (int w = 0; w < 2; w++) {
                bool ok = bit == m[k].shift + (w ? 0 : 1);

                who(qts, 1, m[k].secure, m[k].user);
                b = blocked(qts);
                if (w) {
                    qtest_writel(qts, a, 0);
                } else {
                    qtest_readl(qts, a);
                }
                g_assert_cmpuint(blocked(qts), ==, b + !ok);
            }
        }
    }
    tifs(qts);
    qtest_readl(qts, GLB + DATA3);

    /* Priv-ID: another one blocks (code 3), 0xC3 passes, 0xC5 blocks */
    set_chan(qts, 4224, 700, CTL_EN | CTL_CACHE_MODE, 0x02ffff, 0, 0);
    who(qts, 1, false, false);
    qtest_readl(qts, a);
    expect_log(qts, 4224, 3, (uint32_t)a, 0x1201, 4);
    tifs(qts);
    set_chan(qts, 4224, 700, CTL_EN | CTL_CACHE_MODE, 0xc5ffff, 0xc3ffff, 0);
    who(qts, 1, false, false);
    b = blocked(qts);
    qtest_readl(qts, a);
    g_assert_cmpuint(blocked(qts), ==, b);
    tifs(qts);
    set_chan(qts, 4224, 700, CTL_EN | CTL_CACHE_MODE, 0xc5ffff, 0, 0);
    who(qts, 1, false, false);
    qtest_readl(qts, a);
    expect_log(qts, 4224, 3, (uint32_t)a, 0x1201, 4);
    /* a slot with the Priv-ID but not the bit: read error (6), write (7) */
    tifs(qts);
    set_chan(qts, 4224, 700, CTL_EN | CTL_CACHE_MODE, 0x010200, 0, 0);
    who(qts, 1, false, false);
    b = blocked(qts);
    qtest_readl(qts, a);
    g_assert_cmpuint(blocked(qts), ==, b);
    qtest_writel(qts, a, 0);
    expect_log(qts, 4224, 7, (uint32_t)a, 0x2201, 4);
    who(qts, 1, false, true);
    qtest_readl(qts, a);
    expect_log(qts, 4224, 6, (uint32_t)a, 0x1001, 4);
    qtest_quit(qts);
}


/*
 * Debug transactions on a channel (TRM 3.2.4.2.1, 3.2.4.2.2.1; Table
 * 3-2): 4224 channel 700 with one permission bit at a time; a debug
 * access (other-debug) of each world and level passes only on that
 * group's DEBUG bit, read and write alike, whatever its READ, WRITE and
 * CACHEABLE bits; without it the slot's Priv-ID gives a debug error
 * (code 5, DATA2 DEBUG bit 11), another Priv-ID code 3.
 */
static void test_chan_debug(void)
{
    static const struct { bool secure, user; unsigned shift; } m[] = {
        { true, false, 0 }, { true, true, 4 },
        { false, false, 8 }, { false, true, 12 },
    };
    QTestState *qts = start();
    const uint64_t a = RING_RT(700) + 0x18;
    uint64_t b;

    /* 4288's regions over the ring pages open to everyone */
    for (int r = 0; r < 4; r++) {
        qtest_writel(qts, REG(4288, r, PERM2), 0xc3ffff);
    }
    set_chan(qts, 4224, 701, 0, 0, 0, 0);
    for (unsigned bit = 0; bit < 16; bit++) {
        tifs(qts);
        set_chan(qts, 4224, 700, CTL_EN | CTL_CACHE_MODE,
                 0x010000 | 1u << bit, 0, 0);
        for (int k = 0; k < ARRAY_SIZE(m); k++) {
            for (int w = 0; w < 2; w++) {
                bool ok = bit == m[k].shift + 3;

                who(qts, 1, m[k].secure, m[k].user);
                b = blocked(qts);
                qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-debug",
                                   true);
                if (w) {
                    qtest_writel(qts, a, 0);
                } else {
                    qtest_readl(qts, a);
                }
                qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-debug",
                                   false);
                g_assert_cmpuint(blocked(qts), ==, b + !ok);
            }
        }
    }
    tifs(qts);
    qtest_readl(qts, GLB + DATA3);

    /* read permission, no DEBUG bit: code 5 */
    set_chan(qts, 4224, 700, CTL_EN | CTL_CACHE_MODE, 0x010200, 0, 0);
    who(qts, 1, false, false);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-debug", true);
    qtest_readl(qts, a);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-debug", false);
    expect_log(qts, 4224, 5, (uint32_t)a, 0x1201 | 0x800, 4);
    /* the DEBUG bit in another Priv-ID's slot: code 3 */
    tifs(qts);
    set_chan(qts, 4224, 700, CTL_EN | CTL_CACHE_MODE, 0x02ffff, 0, 0);
    who(qts, 1, false, false);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-debug", true);
    qtest_writel(qts, a, 0);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-debug", false);
    expect_log(qts, 4224, 3, (uint32_t)a, 0x2201 | 0x800, 4);
    qtest_quit(qts);
}

/*
 * The TRM's reading: with CACHE_MODE 0 a slot's cacheable bit of
 * the master's world opens the region to it (read and write checks
 * ignored); CACHE_MODE 1 ignores the cacheable permission, and the read
 * and write bits decide.
 */
static void test_cache_mode(void)
{
    QTestState *qts = start();
    const uint64_t a = RING_RT(700) + 0x18;
    uint64_t b;

    /* Priv-ID 1, non-secure supervisor cacheable only */
    set_chan(qts, 4224, 700, CTL_EN, 0x010400, 0, 0);
    set_chan(qts, 4224, 701, 0, 0, 0, 0);
    who(qts, 1, false, false);
    b = blocked(qts);
    qtest_readl(qts, a);
    qtest_writel(qts, a, 0);
    g_assert_cmpuint(blocked(qts), ==, b);
    tifs(qts);
    qtest_writel(qts, REG(4224, 700, CONTROL), CTL_EN | CTL_CACHE_MODE);
    who(qts, 1, false, false);
    qtest_writel(qts, a, 0);
    expect_log(qts, 4224, 7, (uint32_t)a, 0x2201, 4);
    qtest_readl(qts, a);
    expect_log(qts, 4224, 6, (uint32_t)a, 0x1201, 4);
    g_assert_cmpuint(blocked(qts), ==, b + 2);
    qtest_quit(qts);
}

/*
 * An access that crosses a 4 KB boundary is an error, code 8 in
 * a region (4288 region 0) and in a channel (4224, where it also touches
 * a second channel), whoever makes it; logged with its byte count. 4288
 * covers 4224's pages too and is checked first: for the channel case its
 * regions are all disabled (a region firewall with every ENABLE 0 passes).
 */
static void test_crossing(void)
{
    QTestState *qts = start();
    const uint64_t rc = RING_CFG + 0xffc, ch = RING_RT(700) + 0xffc;
    uint64_t b;

    /* region 0 lets Priv-ID 1 read 4 bytes, not 8 across 0x31081000 */
    who(qts, 1, false, false);
    b = blocked(qts);
    qtest_readl(qts, rc);
    qtest_readl(qts, rc + 4);
    g_assert_cmpuint(blocked(qts), ==, b);
    qtest_readq(qts, rc);
    expect_log(qts, 4288, 8, (uint32_t)rc, 0x1201, 8);
    /* TIFS, all permissions in slot 0: still code 8 */
    tifs(qts);
    qtest_readq(qts, rc);
    expect_log(qts, 4288, 8, (uint32_t)rc, 0x13ca, 8);

    /* channels 700 and 701 enabled and open to Priv-ID 1 */
    for (int r = 0; r < 4; r++) {
        qtest_writel(qts, REG(4288, r, CONTROL), 0);
    }
    set_chan(qts, 4224, 700, CTL_EN | CTL_CACHE_MODE, 0x01ffff, 0, 0);
    set_chan(qts, 4224, 701, CTL_EN | CTL_CACHE_MODE, 0x01ffff, 0, 0);
    who(qts, 1, false, false);
    b = blocked(qts);
    qtest_readl(qts, ch);
    qtest_readl(qts, ch + 4);
    g_assert_cmpuint(blocked(qts), ==, b);
    qtest_readq(qts, ch);
    g_assert_cmpuint(blocked(qts), ==, b + 1);
    expect_log(qts, 4224, 8, (uint32_t)ch, 0x1201, 8);
    qtest_quit(qts);
}

/*
 * CONTROL.ENABLE 0xA enables a channel or region, any other
 * value disables it (a channel then passes; a region no longer holds the
 * address: code 2 while another region is enabled). A channel's CONTROL
 * has no BACKGROUND: bits 8:5 read 0; a region's keeps BACKGROUND and
 * CACHE_MODE, bits 7:5 reserved.
 */
static void test_enable(void)
{
    static const uint32_t off[] = { 0x0, 0x5, 0xf, 0xb };
    QTestState *qts = start();
    const uint64_t a = RING_RT(700) + 0x18;

    set_chan(qts, 4224, 701, 0, 0, 0, 0);
    for (int i = 0; i < ARRAY_SIZE(off); i++) {
        uint64_t b;

        tifs(qts);
        set_chan(qts, 4224, 700, off[i], 0x60ffff, 0, 0);
        who(qts, 1, false, false);
        b = blocked(qts);
        qtest_readl(qts, a);
        g_assert_cmpuint(blocked(qts), ==, b);
    }
    tifs(qts);
    qtest_writel(qts, REG(4224, 700, CONTROL), CTL_EN);
    who(qts, 1, false, false);
    qtest_readl(qts, a);
    expect_log(qts, 4224, 3, (uint32_t)a, 0x1201, 4);

    /* 4288 region 0: TIFS's slot only, then ENABLE 5 */
    tifs(qts);
    qtest_writel(qts, REG(4288, 0, PERM1), 0);
    qtest_writel(qts, REG(4288, 0, PERM2), 0);
    who(qts, 1, false, false);
    qtest_readl(qts, RING_CFG + 0x40);
    expect_log(qts, 4288, 3, (uint32_t)RING_CFG + 0x40, 0x1201, 4);
    tifs(qts);
    qtest_writel(qts, REG(4288, 0, CONTROL), 0x5);
    g_assert_cmphex(qtest_readl(qts, REG(4288, 0, CONTROL)), ==, 0x5);
    who(qts, 1, false, false);
    qtest_readl(qts, RING_CFG + 0x40);
    expect_log(qts, 4288, 2, (uint32_t)RING_CFG + 0x40, 0x1201, 4);

    /* reserved CONTROL bits */
    tifs(qts);
    qtest_writel(qts, REG(4224, 702, CONTROL), 0x3ea);
    g_assert_cmphex(qtest_readl(qts, REG(4224, 702, CONTROL)), ==, 0x20a);
    qtest_writel(qts, REG(4320, 100, CONTROL), 0x1ea);
    g_assert_cmphex(qtest_readl(qts, REG(4320, 100, CONTROL)), ==, 0x00a);
    qtest_writel(qts, REG(4288, 3, CONTROL), 0x3ea);
    g_assert_cmphex(qtest_readl(qts, REG(4288, 3, CONTROL)), ==, 0x30a);
    /* a channel has no address words */
    qtest_writel(qts, REG(4320, 100, START_L), 0x12345000);
    g_assert_cmphex(qtest_readl(qts, REG(4320, 100, START_L)), ==, 0);
    qtest_quit(qts);
}

/*
 * LOCK (bit 4) is write-1-to-set: the region's or channel's
 * registers then keep their values until a reset; a system reset brings
 * every register of the three firewalls back (to the workbook's resets
 * and then system firmware's boot configuration) and empties the log.
 */
static void test_lock_reset(void)
{
    QTestState *qts = start();
    uint32_t ch[4], rg[8], vint[4];

    for (int w = 0; w < 4; w++) {
        ch[w] = qtest_readl(qts, REG(4224, 701, w));
        vint[w] = qtest_readl(qts, REG(4320, 100, w));
    }
    for (int w = 0; w < 8; w++) {
        rg[w] = qtest_readl(qts, REG(4288, 1, w));
    }

    set_chan(qts, 4224, 701, CTL_EN | CTL_LOCK, 0x60ffff, 0, 0);
    g_assert_cmphex(qtest_readl(qts, REG(4224, 701, CONTROL)), ==,
                    CTL_EN | CTL_LOCK);
    qtest_writel(qts, REG(4224, 701, CONTROL), 0);
    qtest_writel(qts, REG(4224, 701, PERM0), 0xc3ffff);
    g_assert_cmphex(qtest_readl(qts, REG(4224, 701, CONTROL)), ==,
                    CTL_EN | CTL_LOCK);
    g_assert_cmphex(qtest_readl(qts, REG(4224, 701, PERM0)), ==, 0x60ffff);
    /* still enforced as locked */
    who(qts, 1, false, false);
    qtest_readl(qts, RING_RT(701) + 0x18);
    expect_log(qts, 4224, 3, (uint32_t)RING_RT(701) + 0x18, 0x1201, 4);
    qtest_readl(qts, RING_RT(701) + 0x18);       /* left pending */
    tifs(qts);

    qtest_writel(qts, REG(4288, 1, START_L), 0x31170000);
    qtest_writel(qts, REG(4288, 1, CONTROL), CTL_EN | CTL_LOCK);
    qtest_writel(qts, REG(4288, 1, START_L), 0x31160000);
    qtest_writel(qts, REG(4288, 1, CONTROL), 0);
    g_assert_cmphex(qtest_readl(qts, REG(4288, 1, START_L)), ==, 0x31170000);
    g_assert_cmphex(qtest_readl(qts, REG(4288, 1, CONTROL)), ==,
                    CTL_EN | CTL_LOCK);
    set_chan(qts, 4320, 100, CTL_EN, 0x0bffff, 0x0bffff, 0x0bffff);

    qtest_system_reset(qts);
    tifs(qts);
    for (int w = 0; w < 4; w++) {
        g_assert_cmphex(qtest_readl(qts, REG(4224, 701, w)), ==, ch[w]);
        g_assert_cmphex(qtest_readl(qts, REG(4320, 100, w)), ==, vint[w]);
    }
    for (int w = 0; w < 8; w++) {
        g_assert_cmphex(qtest_readl(qts, REG(4288, 1, w)), ==, rg[w]);
    }
    g_assert_cmphex(qtest_readl(qts, GLB + HEADER0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GLB + DATA0), ==, 0);
    qtest_quit(qts);
}

/*
 * One background region with a foreground one over part of it: the
 * foreground decides there, the background elsewhere; two foreground
 * regions over one address, or two background ones and no foreground,
 * are blocked (TRM: a software mistake; the model's code 2).
 */
static void test_background(void)
{
    QTestState *qts = start();
    const uint64_t fg = RING_CFG + 0x1000;
    uint64_t b;

    /* region 0 (0x31080000-0x310BFFFF, everyone r) as background */
    qtest_writel(qts, REG(4288, 0, CONTROL), CTL_EN | CTL_BG);
    /* region 1 over one page of it, Priv-ID 96 only, foreground */
    qtest_writel(qts, REG(4288, 1, START_L), (uint32_t)fg);
    qtest_writel(qts, REG(4288, 1, END_L), (uint32_t)fg);
    qtest_writel(qts, REG(4288, 1, PERM0), 0x60ffff);
    qtest_writel(qts, REG(4288, 1, PERM1), 0);
    qtest_writel(qts, REG(4288, 1, PERM2), 0);
    qtest_writel(qts, REG(4288, 1, CONTROL), CTL_EN);

    who(qts, 1, false, false);
    b = blocked(qts);
    qtest_readl(qts, RING_CFG + 0x40);
    qtest_readl(qts, fg + 0x1000);
    g_assert_cmpuint(blocked(qts), ==, b);
    qtest_readl(qts, fg + 0x40);
    expect_log(qts, 4288, 3, (uint32_t)fg + 0x40, 0x1201, 4);
    who(qts, 96, true, false);
    qtest_readl(qts, fg + 0x40);
    g_assert_cmpuint(blocked(qts), ==, b + 1);

    /* region 0 foreground too: two foreground regions over fg */
    tifs(qts);
    qtest_writel(qts, REG(4288, 0, CONTROL), CTL_EN);
    who(qts, 96, true, false);
    qtest_readl(qts, fg + 0x40);
    expect_log(qts, 4288, 2, (uint32_t)fg + 0x40, 0x1360, 4);
    /* both background, no foreground */
    tifs(qts);
    qtest_writel(qts, REG(4288, 0, CONTROL), CTL_EN | CTL_BG);
    qtest_writel(qts, REG(4288, 1, CONTROL), CTL_EN | CTL_BG);
    who(qts, 96, true, false);
    qtest_readl(qts, fg + 0x40);
    expect_log(qts, 4288, 2, (uint32_t)fg + 0x40, 0x1360, 4);
    /* the background alone where it is the only one */
    who(qts, 1, false, false);
    qtest_readl(qts, RING_CFG + 0x40);
    g_assert_cmpuint(blocked(qts), ==, b + 3);
    qtest_quit(qts);
}

/*
 * START_ADDRESS_L bits 11:0 read 0, END_ADDRESS_L bits 11:0 read
 * FFFh (4 KB granularity); the _H words hold address bits 47:32 (15:0).
 */
static void test_address_words(void)
{
    QTestState *qts = start();

    qtest_writel(qts, REG(4288, 1, START_L), 0x31160abc);
    qtest_writel(qts, REG(4288, 1, END_L), 0x31160123);
    g_assert_cmphex(qtest_readl(qts, REG(4288, 1, START_L)), ==, 0x31160000);
    g_assert_cmphex(qtest_readl(qts, REG(4288, 1, END_L)), ==, 0x31160fff);
    qtest_writel(qts, REG(4288, 1, START_H), 0xffffffff);
    qtest_writel(qts, REG(4288, 1, END_H), 0x12345);
    g_assert_cmphex(qtest_readl(qts, REG(4288, 1, START_H)), ==, 0xffff);
    g_assert_cmphex(qtest_readl(qts, REG(4288, 1, END_H)), ==, 0x2345);
    qtest_quit(qts);
}

/*
 * The main NAVSS module reset (TRM 5.3.2 Table 5-28: MAIN_PSC_0
 * psc_mod_mnlp_main_alwayson_rs drives MAIN_NAVSS_0 udmass and modss
 * mod_g_rst_n; the workbook: every firewall row resets on
 * vd2gclk_mod_g_rst_n). MAIN PSC0 LPSC 0 into SwRstDisable or SyncReset
 * puts the UDMASS (4224, 4288) and MODSS (4708) firewalls back at the
 * workbook's resets, a LOCK gone, and clears NAVSS0_UDMASS_DMSC_GLB; an
 * MCU NAVSS firewall (6160) keeps its value. Disable keeps them all.
 */
#define MAIN_PSC        0x00400000ULL
#define MDCTL0          (MAIN_PSC + 0xa00)
#define PTCMD           (MAIN_PSC + 0x120)
#define MDSTAT0         (MAIN_PSC + 0x800)

static void main_lpsc0(QTestState *qts, uint32_t next)
{
    tifs(qts);
    qtest_writel(qts, MDCTL0, next);
    qtest_writel(qts, PTCMD, 1);
    g_assert_cmphex(qtest_readl(qts, MDSTAT0) & 0x1f, ==, next);
}

static void test_module_reset(void)
{
    static const uint32_t rg_reset[8] = {
        0, 0, 0, 0, 0x31080000, 0, 0x310bffff, 0,
    };
    QTestState *qts = start();

    for (int k = 0; k < 2; k++) {
        uint32_t mcu[4];

        tifs(qts);
        set_chan(qts, 4224, 701, CTL_EN | CTL_LOCK, 0x60ffff, 0, 0);
        set_chan(qts, 4708, 9, CTL_EN, 0x60ffff, 0, 0);
        qtest_writel(qts, REG(4288, 1, START_L), 0x31090000);
        qtest_writel(qts, REG(4288, 1, PERM0), 0xc3ffff);
        qtest_writel(qts, REG(6160, 300, PERM1), 0x0bffff);
        for (int w = 0; w < 4; w++) {
            mcu[w] = qtest_readl(qts, REG(6160, 300, w));
        }
        who(qts, 1, false, false);
        qtest_readl(qts, RING_RT(701) + 0x18);      /* left pending */
        tifs(qts);
        g_assert_cmphex(qtest_readl(qts, GLB + HEADER0), !=, 0);

        /* Disable: clock off, the module reset released: all kept */
        main_lpsc0(qts, 2);
        main_lpsc0(qts, 3);
        g_assert_cmphex(qtest_readl(qts, REG(4224, 701, CONTROL)), ==,
                        CTL_EN | CTL_LOCK);
        g_assert_cmphex(qtest_readl(qts, REG(4708, 9, CONTROL)), ==, CTL_EN);
        g_assert_cmphex(qtest_readl(qts, GLB + HEADER0), !=, 0);

        /* SwRstDisable (k 0) or SyncReset (k 1), then Enable */
        main_lpsc0(qts, k ? 1 : 0);
        main_lpsc0(qts, 3);
        for (int w = 0; w < 4; w++) {
            g_assert_cmphex(qtest_readl(qts, REG(4224, 701, w)), ==, 0);
            g_assert_cmphex(qtest_readl(qts, REG(4708, 9, w)), ==, 0);
            g_assert_cmphex(qtest_readl(qts, REG(6160, 300, w)), ==, mcu[w]);
        }
        for (int w = 0; w < 8; w++) {
            g_assert_cmphex(qtest_readl(qts, REG(4288, 1, w)), ==,
                            rg_reset[w]);
        }
        g_assert_cmphex(qtest_readl(qts, GLB + HEADER0), ==, 0);
        g_assert_cmphex(qtest_readl(qts, GLB + DATA0), ==, 0);
        /* the cleared channel no longer blocks */
        who(qts, 1, false, false);
        qtest_readl(qts, RING_RT(701) + 0x18);
        tifs(qts);
        g_assert_cmphex(qtest_readl(qts, GLB + HEADER0), ==, 0);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-udmass-fwl/chan-decode", test_chan_decode);
    qtest_add_func("/j784s4-udmass-fwl/chan-perm", test_chan_perm);
    qtest_add_func("/j784s4-udmass-fwl/chan-debug", test_chan_debug);
    qtest_add_func("/j784s4-udmass-fwl/cache-mode", test_cache_mode);
    qtest_add_func("/j784s4-udmass-fwl/crossing", test_crossing);
    qtest_add_func("/j784s4-udmass-fwl/enable", test_enable);
    qtest_add_func("/j784s4-udmass-fwl/lock-reset", test_lock_reset);
    qtest_add_func("/j784s4-udmass-fwl/background", test_background);
    qtest_add_func("/j784s4-udmass-fwl/address-words", test_address_words);
    qtest_add_func("/j784s4-udmass-fwl/module-reset", test_module_reset);
    return g_test_run();
}
