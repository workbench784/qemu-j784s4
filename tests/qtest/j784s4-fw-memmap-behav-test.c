/*
 * QTest: J784S4 interconnect firewalls and memory maps, the behaviours
 * of TRM SPRUJ52E chapter 2, 2.4 (processor views), NAVSS_UDMASS_DMSC_FW,
 * the NAVSS0 MODSS DMSC firewalls and the R5F clusters' CBASS
 * firewalls and loggers, the VBUSP source safety gaskets, PLL_CFG).
 *
 * Expectations from TI's documents: TRM SPRUJ52E 2.1-2.5 (Tables 2-1 to
 * 2-12), 3.2.4.2.1 (region based firewall), 3.2.4.2.2.1 (channelized
 * firewall) and Table 3-2 (violation codes, logged fields); the register
 * workbook J784S4_Registers_Public_20250808 (sheets 163_NAVSS0, 185_NAVSS0_
 * MODSS_CFG_0, 227_pulsar0_slv_cbass0, 228_pulsar1_mem_cbass0, 229_pulsar1_
 * periph_switch_cbass, 219_MCU_PLL0, 220_PLL0) for resets and field
 * access; TISCI 12.02.03 J784S4 Firewall Descriptions for system
 * firmware's boot values.
 *
 * The firewall cases make qtest's own accesses checked (property
 * check-other of /machine/soc/fwl) as the master other-privid / -secure /
 * -user: TIFS (Priv-ID 202, secure, privileged) programs the CBASS_FW
 * registers, other Priv-IDs are checked. Each case programs the regions
 * and channels it uses itself (CONTROL first written 0), so it does not
 * depend on how system firmware left them, apart from the boot values
 * the TISCI page gives.
 *
 * The R5F view case runs code on four R5F cores (TCG, as
 * j784s4-r5cores-test does): each reads its VIM and RAT at its view's
 * VIC_CFG / RAT_CFG, its TCMs, the SoC through a RAT_REGION, and programs
 * RAT regions over a RAT_REGION and over a NON_RAT_SOC_REGION.
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"
#include "qobject/qdict.h"

/* CBASS_FW registers: 0x45000000 + 0x400 x Firewall ID, 0x20 a region */
#define FW(id)          (0x45000000ULL + (id) * 0x400ULL)
#define REG(id, r, w)   (FW(id) + (r) * 0x20ULL + (w) * 4)
#define CONTROL 0
#define PERM0   1
#define PERM1   2
#define PERM2   3
#define START_L 4
#define START_H 5
#define END_L   6
#define END_H   7

/* _GLB exception loggers (TRM 3.2.4.2.1, Table 3-2) */
#define GLB_PID         0x00
#define GLB_DEST_ID     0x04
#define GLB_CONTROL     0x20
#define HEADER0         0x24
#define HEADER1         0x28
#define DATA0           0x2c
#define DATA1           0x30
#define DATA2           0x34
#define DATA3           0x38
#define PEND_SET        0x40
#define PEND_CLR        0x44

#define GLB_SMS         0x45b00000ULL   /* WKUP_SMS0_CBASS_GLB (639) */
#define GLB_MODSS       0x45b0a000ULL   /* NAVSS0_MODSS_DMSC_GLB */
#define GLB_UDMASS      0x45b0b000ULL   /* NAVSS0_UDMASS_DMSC_GLB */
#define GLB_P0SLV       0x45b23400ULL   /* AM_PULSAR0_SLV_CBASS0_GLB */
#define GLB_P1MEM       0x45b23800ULL   /* AM_PULSAR1_MEM_CBASS0_GLB */
#define GLB_P1PSW       0x45b23c00ULL   /* AM_PULSAR1_PERIPH_SWITCH_.._GLB */

/* what the NAVSS0 firewalls protect (TRM Table 2-1) */
#define RING_RT(n)      (0x3c000000ULL + (n) * 0x1000ULL)
#define RING_MON(n)     (0x32000000ULL + (n) * 0x1000ULL)
#define RING_CFG        0x31080000ULL
#define RING_GCFG       0x31160000ULL
#define INTA_INTR(n)    (0x33d00000ULL + (n) * 0x1000ULL)
#define INTA_GCNT(n)    (0x33800000ULL + (n) * 0x1000ULL)
#define PROXY_DATA(n)   (0x33000000ULL + (n) * 0x1000ULL)
#define MODSS_ECC       0x31000000ULL
#define NAVSS_INTR      0x310e0000ULL
#define NAVSS_MCRC      0x31f70000ULL
#define MSRAM1          0x4f02080000ULL     /* MSRAM_512K1_RAM */
#define R5FSS0_C0_ATCM  0x05c00000ULL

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

static uint64_t qom_u64(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", path, prop);
    uint64_t v = qdict_get_uint(r, "return");

    qobject_unref(r);
    return v;
}

static uint64_t blocked(QTestState *qts)
{
    return qom_u64(qts, "/machine/soc/fwl", "blocked");
}

static QTestState *start_fwl(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    tifs(qts);
    return qts;
}

/* a channel (or a region's CONTROL and slots), programmed by TIFS */
static void set_ch(QTestState *qts, int id, int ch, uint32_t ctl,
                   uint32_t p0, uint32_t p1, uint32_t p2)
{
    tifs(qts);
    qtest_writel(qts, REG(id, ch, CONTROL), 0);
    qtest_writel(qts, REG(id, ch, PERM0), p0);
    qtest_writel(qts, REG(id, ch, PERM1), p1);
    qtest_writel(qts, REG(id, ch, PERM2), p2);
    qtest_writel(qts, REG(id, ch, CONTROL), ctl);
}

static void set_rgn(QTestState *qts, int id, int r, uint32_t ctl,
                    uint32_t p0, uint32_t p1, uint64_t lo, uint64_t hi)
{
    tifs(qts);
    qtest_writel(qts, REG(id, r, CONTROL), 0);
    qtest_writel(qts, REG(id, r, START_L), (uint32_t)lo);
    qtest_writel(qts, REG(id, r, START_H), lo >> 32);
    qtest_writel(qts, REG(id, r, END_L), (uint32_t)hi);
    qtest_writel(qts, REG(id, r, END_H), hi >> 32);
    set_ch(qts, id, r, ctl, p0, p1, 0);
}

/*
 * The violation the logger at @glb holds: firewall @id, code @code at
 * @addr; then DATA3 is read, which releases it (Table 3-2).
 */
static void logged(QTestState *qts, uint64_t glb, int id, int code,
                   uint64_t addr)
{
    g_assert_cmphex(qtest_readl(qts, glb + HEADER0), ==,
                    1u << 24 | (uint32_t)id << 8);
    g_assert_cmphex(qtest_readl(qts, glb + HEADER1), ==, (uint32_t)code << 16);
    g_assert_cmphex(qtest_readl(qts, glb + DATA0), ==, (uint32_t)addr);
    g_assert_cmphex(qtest_readl(qts, glb + DATA1), ==, addr >> 32);
    g_assert_cmphex(qtest_readl(qts, glb + PEND_SET), ==, 1);
    qtest_readl(qts, glb + DATA3);
    g_assert_cmphex(qtest_readl(qts, glb + PEND_SET), ==, 0);
}

/* @n more blocked accesses than @b */
#define BLOCKED(qts, b, n)  g_assert_cmpuint(blocked(qts), ==, (b) + (n))

/*
 * NAVSS_UDMASS_DMSC_FW, the channelized firewalls (TRM
 * 3.2.4.2.2.1): 4224 (ring
 * accelerator, region 0 the rings' RT pages, region 1 the monitors'
 * pages from channel 1024) and 4320 (INTA, region 0 the VINTs' pages,
 * region 1 from channel 256). Each 4 KB page is a channel with its own
 * CONTROL and three Priv-ID slots, picked by the offset in its region.
 */
static void test_udmass_channels(void)
{
    QTestState *qts = start_fwl();
    uint32_t snap[4][4];
    static const int chs[4] = { 10, 11, 12, 1027 };
    uint64_t b;

    for (int i = 0; i < 4; i++) {
        for (int w = 0; w < 4; w++) {
            snap[i][w] = qtest_readl(qts, REG(4224, chs[i], w));
        }
    }

    /* The registers are TIFS's: an A72 is blocked by firewall 639 */
    who(qts, 1, false, false);
    b = blocked(qts);
    g_assert_cmphex(qtest_readl(qts, REG(4224, 10, PERM0)), ==, 0);
    BLOCKED(qts, b, 1);
    logged(qts, GLB_SMS, 639, 3, REG(4224, 10, PERM0));

    /* No BACKGROUND (bits 8:5 reserved) in a channel's CONTROL */
    set_ch(qts, 4224, 10, 0x3ea, 0, 0, 0);
    g_assert_cmphex(qtest_readl(qts, REG(4224, 10, CONTROL)), ==, 0x20a);
    /* PERMISSION bits 31:24 reserved */
    qtest_writel(qts, REG(4224, 10, PERM2), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, REG(4224, 10, PERM2)), ==, 0xffffff);

    /*
     * Ring 10's page Priv-ID 96 only (any group); ring 11's
     * Priv-ID 1 non-secure supervisor read only
     */
    set_ch(qts, 4224, 10, 0x00a, 0x60ffff, 0, 0);
    set_ch(qts, 4224, 11, 0x00a, 0, 0x010200, 0);
    who(qts, 1, false, false);
    b = blocked(qts);
    qtest_readl(qts, RING_RT(10) + 0x18);
    BLOCKED(qts, b, 1);
    g_assert_cmphex(qtest_readl(qts, GLB_UDMASS + DATA2), ==, 0x1201);
    logged(qts, GLB_UDMASS, 4224, 3, RING_RT(10) + 0x18);
    qtest_readl(qts, RING_RT(11) + 0x18);
    BLOCKED(qts, b, 1);
    qtest_writel(qts, RING_RT(11) + 0x10, 0);
    BLOCKED(qts, b, 2);
    g_assert_cmphex(qtest_readl(qts, GLB_UDMASS + DATA2), ==, 0x2201);
    logged(qts, GLB_UDMASS, 4224, 7, RING_RT(11) + 0x10);
    who(qts, 1, false, true);
    qtest_readl(qts, RING_RT(11) + 0x18);
    BLOCKED(qts, b, 3);
    logged(qts, GLB_UDMASS, 4224, 6, RING_RT(11) + 0x18);
    who(qts, 96, true, false);
    qtest_readl(qts, RING_RT(10) + 0x18);
    qtest_writel(qts, RING_RT(10) + 0x10, 0);
    BLOCKED(qts, b, 3);

    /* One access over channels 10 and 11 (and a 4 KB line): 8 */
    who(qts, 96, true, false);
    qtest_readq(qts, RING_RT(11) - 4);
    BLOCKED(qts, b, 4);
    g_assert_cmphex(qtest_readl(qts, GLB_UDMASS + DATA3), ==, 8);
    g_assert_cmphex(qtest_readl(qts, GLB_UDMASS + DATA0), ==,
                    (uint32_t)RING_RT(11) - 4);
    g_assert_cmphex(qtest_readl(qts, GLB_UDMASS + HEADER1), ==, 8u << 16);
    g_assert_cmphex(qtest_readl(qts, GLB_UDMASS + PEND_SET), ==, 0);

    /* ENABLE other than Ah disables the channel: it passes */
    set_ch(qts, 4224, 10, 0x005, 0x60ffff, 0, 0);
    who(qts, 1, false, false);
    qtest_readl(qts, RING_RT(10) + 0x18);
    BLOCKED(qts, b, 4);

    /* An address of no channelized region: 4224 does not check it */
    qtest_readl(qts, RING_CFG);
    BLOCKED(qts, b, 4);

    /* Channel 1027 is the monitors' page 3 (region 1 from 1024) */
    set_ch(qts, 4224, 1027, 0x00a, 0, 0, 0x010200);
    set_ch(qts, 4224, 1028, 0, 0, 0, 0);
    who(qts, 1, false, false);
    qtest_readl(qts, RING_MON(3));
    BLOCKED(qts, b, 4);
    who(qts, 5, false, false);
    qtest_readl(qts, RING_MON(3));
    BLOCKED(qts, b, 5);
    logged(qts, GLB_UDMASS, 4224, 3, RING_MON(3));
    qtest_readl(qts, RING_MON(4));
    BLOCKED(qts, b, 5);

    /* 4320: VINT page 5, and channel 260 = global counter page 4 */
    set_ch(qts, 4320, 5, 0x00a, 0x60ffff, 0, 0);
    set_ch(qts, 4320, 260, 0x00a, 0x60ffff, 0, 0);
    set_ch(qts, 4320, 6, 0, 0, 0, 0);
    who(qts, 1, false, false);
    qtest_readl(qts, INTA_INTR(5));
    BLOCKED(qts, b, 6);
    logged(qts, GLB_UDMASS, 4320, 3, INTA_INTR(5));
    qtest_readl(qts, INTA_INTR(6));
    BLOCKED(qts, b, 6);
    qtest_readl(qts, INTA_GCNT(4) + 8);
    BLOCKED(qts, b, 7);
    logged(qts, GLB_UDMASS, 4320, 3, INTA_GCNT(4) + 8);

    /* LOCK (W1TS) freezes a channel until reset */
    set_ch(qts, 4224, 12, 0x01a, 0x60ffff, 0, 0);
    qtest_writel(qts, REG(4224, 12, PERM0), 0x010200);
    qtest_writel(qts, REG(4224, 12, CONTROL), 0);
    g_assert_cmphex(qtest_readl(qts, REG(4224, 12, CONTROL)), ==, 0x01a);
    g_assert_cmphex(qtest_readl(qts, REG(4224, 12, PERM0)), ==, 0x60ffff);

    /* A reset brings back what reset and boot gave */
    qtest_system_reset(qts);
    tifs(qts);
    for (int i = 0; i < 4; i++) {
        for (int w = 0; w < 4; w++) {
            g_assert_cmphex(qtest_readl(qts, REG(4224, chs[i], w)), ==,
                            snap[i][w]);
        }
    }
    qtest_quit(qts);
}

/*
 * NAVSS_UDMASS_DMSC_FW, the region based firewall 4288 over the ring
 * accelerator's configuration (
 * TRM 3.2.4.2.1): a background region with a foreground region over one
 * of its pages, CACHE_MODE, the address registers' granularity, LOCK.
 */
static void test_udmass_regions(void)
{
    QTestState *qts = start_fwl();
    uint64_t b;

    /* START_ADDRESS_L 11:0 read 0, END_ADDRESS_L 11:0 FFFh, _H 15:0 */
    set_rgn(qts, 4288, 2, 0, 0, 0, 0, 0);
    qtest_writel(qts, REG(4288, 2, START_L), 0x31080abc);
    qtest_writel(qts, REG(4288, 2, END_L), 0x310bf001);
    qtest_writel(qts, REG(4288, 2, START_H), 0xabcd1234);
    qtest_writel(qts, REG(4288, 2, END_H), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, REG(4288, 2, START_L)), ==, 0x31080000);
    g_assert_cmphex(qtest_readl(qts, REG(4288, 2, END_L)), ==, 0x310bffff);
    g_assert_cmphex(qtest_readl(qts, REG(4288, 2, START_H)), ==, 0x1234);
    g_assert_cmphex(qtest_readl(qts, REG(4288, 2, END_H)), ==, 0xffff);
    /* LOCK on region 3 (disabled): its values stay */
    set_rgn(qts, 4288, 3, 0, 0, 0, RING_GCFG, RING_GCFG);
    qtest_writel(qts, REG(4288, 3, CONTROL), 0x10);
    qtest_writel(qts, REG(4288, 3, START_L), 0x32000000);
    qtest_writel(qts, REG(4288, 3, CONTROL), 0x00a);
    g_assert_cmphex(qtest_readl(qts, REG(4288, 3, CONTROL)), ==, 0x10);
    g_assert_cmphex(qtest_readl(qts, REG(4288, 3, START_L)), ==, RING_GCFG);
    set_rgn(qts, 4288, 2, 0, 0, 0, 0, 0);

    /*
     * Region 0 background over the 256 KB of ring configuration,
     * Priv-ID 1 non-secure supervisor read, and Priv-ID 2 with only the
     * non-secure supervisor C bit; region 1 foreground over its second
     * page, Priv-ID 96 secure supervisor read only
     */
    set_rgn(qts, 4288, 0, 0x10a, 0x010200, 0x020400,
            RING_CFG, RING_CFG + 0x3ffff);
    set_rgn(qts, 4288, 1, 0x00a, 0x600002, 0,
            RING_CFG + 0x1000, RING_CFG + 0x1fff);
    who(qts, 1, false, false);
    b = blocked(qts);
    qtest_readl(qts, RING_CFG + 0x10);
    qtest_readl(qts, RING_CFG + 0x2010);
    BLOCKED(qts, b, 0);
    qtest_readl(qts, RING_CFG + 0x1010);
    BLOCKED(qts, b, 1);
    logged(qts, GLB_UDMASS, 4288, 3, RING_CFG + 0x1010);
    qtest_writel(qts, RING_CFG + 0x10, 0);
    BLOCKED(qts, b, 2);
    logged(qts, GLB_UDMASS, 4288, 7, RING_CFG + 0x10);
    who(qts, 96, true, false);
    qtest_readl(qts, RING_CFG + 0x1010);
    BLOCKED(qts, b, 2);
    qtest_readl(qts, RING_CFG + 0x10);
    BLOCKED(qts, b, 3);
    logged(qts, GLB_UDMASS, 4288, 3, RING_CFG + 0x10);
    /* an address in the firewall's range in no enabled region: code 2 */
    qtest_readl(qts, RING_GCFG);
    BLOCKED(qts, b, 4);
    logged(qts, GLB_UDMASS, 4288, 2, RING_GCFG);

    /* A transaction crossing 4 KB: code 8 */
    who(qts, 1, false, false);
    qtest_readq(qts, RING_CFG + 0x2ffc);
    BLOCKED(qts, b, 5);
    g_assert_cmphex(qtest_readl(qts, GLB_UDMASS + DATA3), ==, 8);
    g_assert_cmphex(qtest_readl(qts, GLB_UDMASS + HEADER1), ==, 8u << 16);

    /*
     * TRM 3.2.4.2.1: CACHE_MODE 0, the C bit opens the read and
     * write checks; CACHE_MODE 1 ignores it: the read is a read error
     */
    who(qts, 2, false, false);
    qtest_readl(qts, RING_CFG + 0x20);
    BLOCKED(qts, b, 5);
    tifs(qts);
    qtest_writel(qts, REG(4288, 0, CONTROL), 0x30a);
    who(qts, 2, false, false);
    qtest_readl(qts, RING_CFG + 0x20);
    BLOCKED(qts, b, 6);
    logged(qts, GLB_UDMASS, 4288, 6, RING_CFG + 0x20);

    /* Region 1 ENABLE 5: disabled, its page falls to the background */
    tifs(qts);
    qtest_writel(qts, REG(4288, 1, CONTROL), 0x005);
    who(qts, 1, false, false);
    qtest_readl(qts, RING_CFG + 0x1010);
    BLOCKED(qts, b, 6);

    /*
     * TRM 3.2.4.1 "improper overlap", 3.2.4.2.1 Note: two enabled
     * foreground regions over an access block it with code 2, though each
     * would pass it; so do two background regions with no foreground
     */
    set_rgn(qts, 4288, 1, 0x00a, 0x01ffff, 0,
            RING_CFG + 0x1000, RING_CFG + 0x1fff);
    set_rgn(qts, 4288, 2, 0x00a, 0x01ffff, 0,
            RING_CFG + 0x1000, RING_CFG + 0x1fff);
    who(qts, 1, false, false);
    qtest_readl(qts, RING_CFG + 0x1010);
    BLOCKED(qts, b, 7);
    logged(qts, GLB_UDMASS, 4288, 2, RING_CFG + 0x1010);
    tifs(qts);
    qtest_writel(qts, REG(4288, 2, CONTROL), 0);
    who(qts, 1, false, false);
    qtest_readl(qts, RING_CFG + 0x1010);
    BLOCKED(qts, b, 7);
    set_rgn(qts, 4288, 2, 0x10a, 0x01ffff, 0,
            RING_CFG + 0x3000, RING_CFG + 0x3fff);
    who(qts, 1, false, false);
    qtest_readl(qts, RING_CFG + 0x3010);
    BLOCKED(qts, b, 8);
    logged(qts, GLB_UDMASS, 4288, 2, RING_CFG + 0x3010);
    qtest_quit(qts);
}

/*
 * NAVSS0 MODSS DMSC firewalls: the boot
 * values of 4688 / 4704 (TISCI J784S4 Firewall Descriptions: "tifs,rwcd"
 * and "everyone,r"), 370 channels of 4688, the three slots of a region
 * (4705), CACHE_MODE (4706), LOCK (4707, 4708), the channels of 4708.
 */
static void test_modss_fw(void)
{
    QTestState *qts = start_fwl();
    uint64_t b;

    /* Slots 0 and 1 after boot; channel 369 the last */
    g_assert_cmphex(qtest_readl(qts, REG(4688, 0, PERM0)), ==, 0xcaffff);
    g_assert_cmphex(qtest_readl(qts, REG(4688, 0, PERM1)), ==, 0xc32222);
    g_assert_cmphex(qtest_readl(qts, REG(4688, 369, PERM0)), ==, 0xcaffff);
    g_assert_cmphex(qtest_readl(qts, REG(4688, 369, PERM1)), ==, 0xc32222);
    g_assert_cmphex(qtest_readl(qts, REG(4688, 369, PERM2)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, REG(4704, 0, PERM0)), ==, 0xcaffff);
    g_assert_cmphex(qtest_readl(qts, REG(4704, 0, PERM1)), ==, 0xc32222);
    g_assert_cmphex(qtest_readl(qts, REG(4704, 0, START_L)), ==, 0x31140000);
    g_assert_cmphex(qtest_readl(qts, REG(4704, 0, END_L)), ==, 0x329fffff);
    qtest_writel(qts, REG(4688, 370, PERM1), 0x123456);
    g_assert_cmphex(qtest_readl(qts, REG(4688, 370, PERM1)), ==, 0);
    /*
     * RM's entry, 4708 channel 0 (TISCI J784S4 Firewall Descriptions
     * "block_everyone,r"), applied at DMSC init as TIFS's are
     */
    g_assert_cmphex(qtest_readl(qts, REG(4708, 0, CONTROL)) & 0xf, ==, 0xa);
    g_assert_cmphex(qtest_readl(qts, REG(4708, 0, PERM0)), ==, 0xc52222);
    g_assert_cmphex(qtest_readl(qts, REG(4708, 0, PERM1)), ==, 0);
    /* The firewalls no boot entry names keep their reset 0h */
    for (int w = CONTROL; w <= PERM2; w++) {
        g_assert_cmphex(qtest_readl(qts, REG(4705, 0, w)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, REG(4706, 0, w)), ==, 0);
    }

    /*
     * 4705 (MODSS ECC aggregator) region 0, one Priv-ID per slot:
     * PERMISSION_0 96 secure supervisor read, PERMISSION_1 1 non-secure
     * supervisor read, PERMISSION_2 212 non-secure supervisor read/write
     */
    set_rgn(qts, 4705, 0, 0x00a, 0x600002, 0x010200,
            MODSS_ECC, MODSS_ECC + 0xfff);
    qtest_writel(qts, REG(4705, 0, PERM2), 0xd40300);
    who(qts, 1, false, false);
    b = blocked(qts);
    qtest_readl(qts, MODSS_ECC);
    BLOCKED(qts, b, 0);
    qtest_writel(qts, MODSS_ECC, 0);
    BLOCKED(qts, b, 1);
    logged(qts, GLB_MODSS, 4705, 7, MODSS_ECC);
    who(qts, 212, false, false);
    qtest_writel(qts, MODSS_ECC, 0);
    qtest_readl(qts, MODSS_ECC);
    BLOCKED(qts, b, 1);
    who(qts, 96, true, false);
    qtest_readl(qts, MODSS_ECC);
    BLOCKED(qts, b, 1);
    who(qts, 96, false, false);
    qtest_readl(qts, MODSS_ECC);
    BLOCKED(qts, b, 2);
    logged(qts, GLB_MODSS, 4705, 6, MODSS_ECC);
    who(qts, 7, false, false);
    qtest_readl(qts, MODSS_ECC);
    BLOCKED(qts, b, 3);
    logged(qts, GLB_MODSS, 4705, 3, MODSS_ECC);

    /* 4706 (INTR router), Priv-ID 1 with only the NS supervisor C bit */
    set_rgn(qts, 4706, 0, 0x00a, 0x010400, 0,
            NAVSS_INTR, NAVSS_INTR + 0x3fff);
    who(qts, 1, false, false);
    qtest_readl(qts, NAVSS_INTR + 4);
    BLOCKED(qts, b, 3);
    tifs(qts);
    qtest_writel(qts, REG(4706, 0, CONTROL), 0x20a);
    who(qts, 1, false, false);
    qtest_readl(qts, NAVSS_INTR + 4);
    BLOCKED(qts, b, 4);
    logged(qts, GLB_MODSS, 4706, 6, NAVSS_INTR + 4);

    /* 4707 (MCRC) locked: no change, and still enforced */
    set_rgn(qts, 4707, 0, 0x01a, 0x010200, 0,
            NAVSS_MCRC, NAVSS_MCRC + 0xfff);
    qtest_writel(qts, REG(4707, 0, PERM1), 0x123456);
    qtest_writel(qts, REG(4707, 0, CONTROL), 0);
    g_assert_cmphex(qtest_readl(qts, REG(4707, 0, PERM1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, REG(4707, 0, CONTROL)), ==, 0x01a);
    who(qts, 1, false, false);
    qtest_readl(qts, NAVSS_MCRC);
    BLOCKED(qts, b, 4);
    qtest_writel(qts, NAVSS_MCRC + 0x10, 0);
    BLOCKED(qts, b, 5);
    logged(qts, GLB_MODSS, 4707, 7, NAVSS_MCRC + 0x10);

    /*
     * 4708 (proxy target data), channel by page: 7 Priv-ID 96 only,
     * 8 Priv-ID 97 only; lock and enable on channels 9 and 10
     */
    set_ch(qts, 4708, 7, 0x00a, 0x60ffff, 0, 0);
    set_ch(qts, 4708, 8, 0x00a, 0, 0x61ffff, 0);
    who(qts, 97, true, false);
    qtest_readl(qts, PROXY_DATA(7) + 4);
    BLOCKED(qts, b, 6);
    logged(qts, GLB_MODSS, 4708, 3, PROXY_DATA(7) + 4);
    who(qts, 96, true, false);
    qtest_readl(qts, PROXY_DATA(8) + 4);
    BLOCKED(qts, b, 7);
    logged(qts, GLB_MODSS, 4708, 3, PROXY_DATA(8) + 4);
    set_ch(qts, 4708, 9, 0x010, 0x60ffff, 0, 0);
    qtest_writel(qts, REG(4708, 9, PERM0), 0);
    qtest_writel(qts, REG(4708, 9, CONTROL), 0x00a);
    g_assert_cmphex(qtest_readl(qts, REG(4708, 9, PERM0)), ==, 0x60ffff);
    g_assert_cmphex(qtest_readl(qts, REG(4708, 9, CONTROL)), ==, 0x010);
    qtest_writel(qts, REG(4708, 10, PERM2), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, REG(4708, 10, PERM2)), ==, 0xffffff);
    qtest_quit(qts);
}

/*
 * The firewalls of pulsar0_slv_cbass0 (26: 2768-2773, 2777-2796) and
 * pulsar1_mem_cbass0 (5: 2944-2948): every region's START/END reset from
 * the register workbook (sheets 227, 228: all 69), CONTROL and the slots
 * 0; the region count (a region past it reads 0, END_ADDRESS_L too).
 */
static const struct {
    uint16_t id;
    uint8_t r;
    uint32_t sl, sh, el, eh;
} pulsar_fw[] = {
    { 2768, 0, 0x05c00000, 0x0000, 0x05c0ffff, 0x0000 },
    { 2768, 1, 0x05c10000, 0x0000, 0x05c1ffff, 0x0000 },
    { 2768, 2, 0x00000000, 0x004e, 0x007fffff, 0x004e },
    { 2768, 3, 0x00800000, 0x004e, 0x00ffffff, 0x004e },
    { 2769, 0, 0x05d00000, 0x0000, 0x05d07fff, 0x0000 },
    { 2769, 1, 0x05d10000, 0x0000, 0x05d17fff, 0x0000 },
    { 2769, 2, 0x01000000, 0x004e, 0x017fffff, 0x004e },
    { 2769, 3, 0x01800000, 0x004e, 0x01ffffff, 0x004e },
    { 2770, 0, 0x02a91000, 0x0000, 0x02a91fff, 0x0000 },
    { 2771, 0, 0x02a90000, 0x0000, 0x02a90fff, 0x0000 },
    { 2772, 0, 0x02a68000, 0x0000, 0x02a68fff, 0x0000 },
    { 2772, 1, 0x05b00000, 0x0000, 0x05b00fff, 0x0000 },
    { 2772, 2, 0x02a2d000, 0x0000, 0x02a2dfff, 0x0000 },
    { 2773, 0, 0x05b10000, 0x0000, 0x05b10fff, 0x0000 },
    { 2777, 0, 0x03380000, 0x0000, 0x03380fff, 0x0000 },
    { 2778, 0, 0x02af0000, 0x0000, 0x02af0fff, 0x0000 },
    { 2779, 0, 0x02af1000, 0x0000, 0x02af1fff, 0x0000 },
    { 2780, 0, 0x02a2f000, 0x0000, 0x02a2ffff, 0x0000 },
    { 2781, 0, 0x05e00000, 0x0000, 0x05e0ffff, 0x0000 },
    { 2781, 1, 0x05e10000, 0x0000, 0x05e1ffff, 0x0000 },
    { 2781, 2, 0x10000000, 0x004e, 0x107fffff, 0x004e },
    { 2781, 3, 0x10800000, 0x004e, 0x10ffffff, 0x004e },
    { 2782, 0, 0x05f00000, 0x0000, 0x05f07fff, 0x0000 },
    { 2782, 1, 0x05f10000, 0x0000, 0x05f17fff, 0x0000 },
    { 2782, 2, 0x11000000, 0x004e, 0x117fffff, 0x004e },
    { 2782, 3, 0x11800000, 0x004e, 0x11ffffff, 0x004e },
    { 2783, 0, 0x02a69000, 0x0000, 0x02a69fff, 0x0000 },
    { 2783, 1, 0x05b20000, 0x0000, 0x05b20fff, 0x0000 },
    { 2783, 2, 0x02a2e000, 0x0000, 0x02a2efff, 0x0000 },
    { 2784, 0, 0x05b30000, 0x0000, 0x05b30fff, 0x0000 },
    { 2785, 0, 0x03390000, 0x0000, 0x03390fff, 0x0000 },
    { 2786, 0, 0x02af2000, 0x0000, 0x02af2fff, 0x0000 },
    { 2787, 0, 0x02af3000, 0x0000, 0x02af3fff, 0x0000 },
    { 2788, 0, 0x02afc000, 0x0000, 0x02afcfff, 0x0000 },
    { 2789, 0, 0x05900000, 0x0000, 0x0590ffff, 0x0000 },
    { 2789, 1, 0x05910000, 0x0000, 0x0591ffff, 0x0000 },
    { 2789, 2, 0x30000000, 0x004e, 0x307fffff, 0x004e },
    { 2789, 3, 0x30800000, 0x004e, 0x30ffffff, 0x004e },
    { 2790, 0, 0x05a00000, 0x0000, 0x05a07fff, 0x0000 },
    { 2790, 1, 0x05a10000, 0x0000, 0x05a17fff, 0x0000 },
    { 2790, 2, 0x31000000, 0x004e, 0x317fffff, 0x004e },
    { 2790, 3, 0x31800000, 0x004e, 0x31ffffff, 0x004e },
    { 2791, 0, 0x02a6b000, 0x0000, 0x02a6bfff, 0x0000 },
    { 2791, 1, 0x05b40000, 0x0000, 0x05b40fff, 0x0000 },
    { 2791, 2, 0x02a33000, 0x0000, 0x02a33fff, 0x0000 },
    { 2792, 0, 0x05b50000, 0x0000, 0x05b50fff, 0x0000 },
    { 2793, 0, 0x02aff000, 0x0000, 0x02afffff, 0x0000 },
    { 2794, 0, 0x033c0000, 0x0000, 0x033c0fff, 0x0000 },
    { 2795, 0, 0x02ae0000, 0x0000, 0x02ae0fff, 0x0000 },
    { 2796, 0, 0x02ae1000, 0x0000, 0x02ae1fff, 0x0000 },
    { 2944, 0, 0x02300000, 0x004f, 0x0237ffff, 0x004f },
    { 2944, 1, 0x00000000, 0x0000, 0x00000fff, 0x0000 },
    { 2944, 2, 0x00000000, 0x0000, 0x00000fff, 0x0000 },
    { 2944, 3, 0x00000000, 0x0000, 0x00000fff, 0x0000 },
    { 2944, 4, 0x00000000, 0x0000, 0x00000fff, 0x0000 },
    { 2944, 5, 0x00000000, 0x0000, 0x00000fff, 0x0000 },
    { 2944, 6, 0x00000000, 0x0000, 0x00000fff, 0x0000 },
    { 2944, 7, 0x00000000, 0x0000, 0x00000fff, 0x0000 },
    { 2945, 0, 0x02a95000, 0x0000, 0x02a95fff, 0x0000 },
    { 2946, 0, 0x02a92000, 0x0000, 0x02a92fff, 0x0000 },
    { 2947, 0, 0x0341c000, 0x0000, 0x0341cfff, 0x0000 },
    { 2948, 0, 0x02100000, 0x004f, 0x0217ffff, 0x004f },
    { 2948, 1, 0x00000000, 0x0000, 0x00000fff, 0x0000 },
    { 2948, 2, 0x00000000, 0x0000, 0x00000fff, 0x0000 },
    { 2948, 3, 0x00000000, 0x0000, 0x00000fff, 0x0000 },
    { 2948, 4, 0x00000000, 0x0000, 0x00000fff, 0x0000 },
    { 2948, 5, 0x00000000, 0x0000, 0x00000fff, 0x0000 },
    { 2948, 6, 0x00000000, 0x0000, 0x00000fff, 0x0000 },
    { 2948, 7, 0x00000000, 0x0000, 0x00000fff, 0x0000 },
};

static void test_pulsar_fw_resets(void)
{
    QTestState *qts = start_fwl();

    for (int i = 0; i < ARRAY_SIZE(pulsar_fw); i++) {
        int id = pulsar_fw[i].id, r = pulsar_fw[i].r;

        g_test_message("firewall %d region %d", id, r);
        g_assert_cmphex(qtest_readl(qts, REG(id, r, START_L)), ==,
                        pulsar_fw[i].sl);
        g_assert_cmphex(qtest_readl(qts, REG(id, r, START_H)), ==,
                        pulsar_fw[i].sh);
        g_assert_cmphex(qtest_readl(qts, REG(id, r, END_L)), ==,
                        pulsar_fw[i].el);
        g_assert_cmphex(qtest_readl(qts, REG(id, r, END_H)), ==,
                        pulsar_fw[i].eh);
        for (int w = CONTROL; w <= PERM2; w++) {
            g_assert_cmphex(qtest_readl(qts, REG(id, r, w)), ==, 0);
        }
        if (i + 1 == ARRAY_SIZE(pulsar_fw) || pulsar_fw[i + 1].id != id) {
            /* past the last region: no register */
            g_assert_cmphex(qtest_readl(qts, REG(id, r + 1, END_L)), ==, 0);
            g_assert_cmphex(qtest_readl(qts, REG(id, r + 1, START_H)), ==, 0);
        }
    }
    qtest_quit(qts);
}

/*
 * The R5F clusters' firewalls at work and their loggers:
 * 2944 over MSRAM_512K1 (a 40-bit address) with a background and
 * a foreground region, logged in AM_PULSAR1_MEM_CBASS0_GLB; 2768 over
 * R5FSS0 core 0's ATCM window, logged in AM_PULSAR0_SLV_CBASS0_GLB; the
 * loggers' DISABLE_F, DISABLE_PEND, PEND_SET/CLEAR, DEST_ID; the
 * pulsar1_periph_switch logger the same.
 */
static void test_pulsar_fw_rules(void)
{
    QTestState *qts = start_fwl();
    uint64_t b;
    uint32_t v;

    /* the loggers' PIDs (workbook: 6600D101h, all three) */
    g_assert_cmphex(qtest_readl(qts, GLB_P0SLV + GLB_PID), ==, 0x6600d101);
    g_assert_cmphex(qtest_readl(qts, GLB_P1MEM + GLB_PID), ==, 0x6600d101);
    g_assert_cmphex(qtest_readl(qts, GLB_P1PSW + GLB_PID), ==, 0x6600d101);

    /* 2944: region 1 background everyone read, region 2 foreground 96 */
    set_rgn(qts, 2944, 1, 0x10a, 0xc32222, 0, MSRAM1, MSRAM1 + 0x7ffff);
    set_rgn(qts, 2944, 2, 0x00a, 0x60ffff, 0,
            MSRAM1 + 0x1000, MSRAM1 + 0x1fff);
    who(qts, 96, true, false);
    qtest_writel(qts, MSRAM1 + 0x1010, 0x5eed2944);
    who(qts, 1, false, false);
    b = blocked(qts);
    qtest_readl(qts, MSRAM1 + 0x10);
    BLOCKED(qts, b, 0);
    qtest_writel(qts, MSRAM1 + 0x10, 1);
    BLOCKED(qts, b, 1);
    logged(qts, GLB_P1MEM, 2944, 7, MSRAM1 + 0x10);
    g_assert_cmphex(qtest_readl(qts, MSRAM1 + 0x1010), ==, 0);
    BLOCKED(qts, b, 2);
    g_assert_cmphex(qtest_readl(qts, GLB_P1MEM + DATA1), ==, 0x4f);
    logged(qts, GLB_P1MEM, 2944, 3, MSRAM1 + 0x1010);
    who(qts, 96, true, false);
    g_assert_cmphex(qtest_readl(qts, MSRAM1 + 0x1010), ==, 0x5eed2944);
    /* ENABLE 3 on region 2: the page is the background's again */
    tifs(qts);
    qtest_writel(qts, REG(2944, 2, CONTROL), 0x003);
    who(qts, 1, false, false);
    g_assert_cmphex(qtest_readl(qts, MSRAM1 + 0x1010), ==, 0x5eed2944);
    BLOCKED(qts, b, 2);
    /*
     * TRM 3.2.4.1 "improper overlap": two enabled foreground regions
     * (2, 4) over a page block an access with code 2, though each would
     * pass it; so do two background regions (1, 2) and no foreground
     */
    set_rgn(qts, 2944, 2, 0x00a, 0x01ffff, 0,
            MSRAM1 + 0x1000, MSRAM1 + 0x1fff);
    set_rgn(qts, 2944, 4, 0x00a, 0x01ffff, 0,
            MSRAM1 + 0x1000, MSRAM1 + 0x1fff);
    who(qts, 1, false, false);
    g_assert_cmphex(qtest_readl(qts, MSRAM1 + 0x1010), ==, 0);
    BLOCKED(qts, b, 3);
    logged(qts, GLB_P1MEM, 2944, 2, MSRAM1 + 0x1010);
    tifs(qts);
    qtest_writel(qts, REG(2944, 4, CONTROL), 0);
    who(qts, 1, false, false);
    g_assert_cmphex(qtest_readl(qts, MSRAM1 + 0x1010), ==, 0x5eed2944);
    BLOCKED(qts, b, 3);
    tifs(qts);
    qtest_writel(qts, REG(2944, 2, CONTROL), 0x10a);
    who(qts, 1, false, false);
    g_assert_cmphex(qtest_readl(qts, MSRAM1 + 0x1010), ==, 0);
    BLOCKED(qts, b, 4);
    logged(qts, GLB_P1MEM, 2944, 2, MSRAM1 + 0x1010);
    tifs(qts);
    qtest_writel(qts, REG(2944, 2, CONTROL), 0);
    b += 2;             /* the two code 2 blocks above */
    /* LOCK on region 3 */
    set_rgn(qts, 2944, 3, 0x010, 0, 0, MSRAM1, MSRAM1);
    qtest_writel(qts, REG(2944, 3, START_L), 0);
    qtest_writel(qts, REG(2944, 3, CONTROL), 0x00a);
    g_assert_cmphex(qtest_readl(qts, REG(2944, 3, START_L)), ==,
                    (uint32_t)MSRAM1);
    g_assert_cmphex(qtest_readl(qts, REG(2944, 3, CONTROL)), ==, 0x010);

    /* 2768 region 0 (its reset range, the ATCM window): Priv-ID 96 only */
    tifs(qts);
    v = qtest_readl(qts, R5FSS0_C0_ATCM + 0x10);
    set_ch(qts, 2768, 0, 0x00a, 0x60ffff, 0, 0);
    who(qts, 1, false, false);
    g_assert_cmphex(qtest_readl(qts, R5FSS0_C0_ATCM + 0x10), ==, 0);
    BLOCKED(qts, b, 3);
    logged(qts, GLB_P0SLV, 2768, 3, R5FSS0_C0_ATCM + 0x10);
    who(qts, 96, true, false);
    g_assert_cmphex(qtest_readl(qts, R5FSS0_C0_ATCM + 0x10), ==, v);

    /* DISABLE_F (CONTROL bit 0): not logged, nothing pending */
    tifs(qts);
    qtest_writel(qts, GLB_P0SLV + GLB_CONTROL, 1);
    who(qts, 1, false, false);
    qtest_readl(qts, R5FSS0_C0_ATCM + 0x20);
    BLOCKED(qts, b, 4);
    g_assert_cmphex(qtest_readl(qts, GLB_P0SLV + PEND_SET), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GLB_P0SLV + DATA0), ==,
                    (uint32_t)R5FSS0_C0_ATCM + 0x10);
    /* DISABLE_PEND (bit 1): logged, the notification held back */
    tifs(qts);
    qtest_writel(qts, GLB_P0SLV + GLB_CONTROL, 2);
    who(qts, 1, false, false);
    qtest_readl(qts, R5FSS0_C0_ATCM + 0x30);
    BLOCKED(qts, b, 5);
    g_assert_cmphex(qtest_readl(qts, GLB_P0SLV + PEND_SET), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GLB_P0SLV + DATA0), ==,
                    (uint32_t)R5FSS0_C0_ATCM + 0x30);
    tifs(qts);
    qtest_writel(qts, GLB_P0SLV + GLB_CONTROL, 0);
    g_assert_cmphex(qtest_readl(qts, GLB_P0SLV + PEND_SET), ==, 1);
    qtest_writel(qts, GLB_P0SLV + PEND_CLR, 1);
    g_assert_cmphex(qtest_readl(qts, GLB_P0SLV + PEND_SET), ==, 0);
    /* DEST_ID goes into HEADER0 */
    qtest_writel(qts, GLB_P0SLV + GLB_DEST_ID, 0x3c);
    who(qts, 1, false, false);
    qtest_readl(qts, R5FSS0_C0_ATCM + 0x40);
    g_assert_cmphex(qtest_readl(qts, GLB_P0SLV + HEADER0), ==,
                    1u << 24 | 2768u << 8 | 0x3c);
    qtest_readl(qts, GLB_P0SLV + DATA3);

    /* the pulsar1_periph_switch logger: the same registers */
    tifs(qts);
    qtest_writel(qts, GLB_P1PSW + GLB_DEST_ID, 0x5a);
    g_assert_cmphex(qtest_readl(qts, GLB_P1PSW + GLB_DEST_ID), ==, 0x5a);
    qtest_writel(qts, GLB_P1PSW + GLB_CONTROL, 3);
    g_assert_cmphex(qtest_readl(qts, GLB_P1PSW + GLB_CONTROL), ==, 3);
    qtest_writel(qts, GLB_P1PSW + GLB_CONTROL, 0);
    g_assert_cmphex(qtest_readl(qts, GLB_P1PSW + HEADER0), ==, 0);
    qtest_writel(qts, GLB_P1PSW + PEND_SET, 1);
    g_assert_cmphex(qtest_readl(qts, GLB_P1PSW + PEND_SET), ==, 1);
    g_assert_cmphex(qtest_readl(qts, GLB_P1PSW + PEND_CLR), ==, 1);
    qtest_writel(qts, GLB_P1PSW + PEND_CLR, 1);
    g_assert_cmphex(qtest_readl(qts, GLB_P1PSW + PEND_SET), ==, 0);
    qtest_quit(qts);
}

/*
 * PLL_CFG slots (workbook sheets 219_MCU_PLL0, 220_PLL0):
 * PID 61801001h in every slot, CFG per slot (type, HSDIV_PRSNT).
 */
static void test_pll_cfg_slots(void)
{
    static const struct {
        uint64_t base;
        uint32_t cfg;
    } slot[] = {
        { 0x40d00000, 0x00030801 }, { 0x40d01000, 0x001f0801 },
        { 0x40d02000, 0x001f0801 },
        { 0x00680000, 0x01ff0801 }, { 0x00681000, 0x01ff0801 },
        { 0x00682000, 0x00ff0801 }, { 0x00683000, 0x001f0801 },
        { 0x00684000, 0x00070801 }, { 0x00685000, 0x00030801 },
        { 0x00686000, 0x00010801 }, { 0x00687000, 0x00010801 },
        { 0x00688000, 0x00010801 }, { 0x00689000, 0x00010801 },
        { 0x0068c000, 0x00010801 }, { 0x0068e000, 0x00070801 },
        { 0x00690000, 0x00030801 }, { 0x00691000, 0x00030801 },
        { 0x00693000, 0x00030801 }, { 0x00699000, 0x00030801 },
        { 0x0069a000, 0x00010801 }, { 0x0069b000, 0x00010801 },
        { 0x0069c000, 0x00010801 },
    };
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(slot); i++) {
        g_test_message("PLL_CFG slot at 0x%" PRIx64, slot[i].base);
        g_assert_cmphex(qtest_readl(qts, slot[i].base), ==, 0x61801001);
        g_assert_cmphex(qtest_readl(qts, slot[i].base + 8), ==, slot[i].cfg);
    }
    qtest_quit(qts);
}

/*
 * TRM Tables 2-1 to 2-3 as the catch-all names them:
 * qtest's accesses go through the
 * system memory, the A72s' view. With -d unimp each access no model takes
 * is logged with the TRM's name: the last MAIN region (40-bit), past it
 * a hole; an MCU-table region far above the MCU range; a WKUP-table hole
 * logged in WKUP_CBASS0_ERR and a MAIN one in MAIN_CBASS0_ERR (holes
 * fault); two TRM names on one range: the first in table order; a small
 * region inside a large one: the small one; a window that leaves the SoC
 * (DDR past -m) is "external".
 */
static const char *line_of(const char *text, const char *at)
{
    const char *p = strstr(text, at);

    if (!p) {
        g_printerr("no line with \"%s\" in:\n%s\n", at, text);
    }
    g_assert_nonnull(p);
    while (p > text && p[-1] != '\n') {
        p--;
    }
    return p;
}

static void expect_line(const char *text, const char *at, const char *want,
                        const char *not)
{
    const char *l = line_of(text, at);
    const char *e = strchr(l, '\n');
    g_autofree char *line = e ? g_strndup(l, e - l) : g_strdup(l);

    g_test_message("%s", line);
    g_assert_nonnull(strstr(line, want));
    if (not) {
        g_assert_null(strstr(line, not));
    }
}

static void test_trm_map(void)
{
    g_autofree char *log = NULL, *text = NULL;
    QTestState *qts;
    int fd = g_file_open_tmp("j784s4-fwmm-XXXXXX.log", &log, NULL);

    g_assert_cmpint(fd, >=, 0);
    close(fd);
    qts = qtest_initf("-machine j784s4-evm -m 2G -d unimp -D %s", log);
    /* the holes first: each CBASS _ERR captures one null error at a time */
    qtest_readl(qts, 0x800);
    qtest_readl(qts, 0x42020000);
    g_assert_cmphex(qtest_readl(qts, 0x5800000010ULL), ==, 0);
    qtest_readl(qts, 0x5900000000ULL);
    qtest_readl(qts, 0x43702000);
    qtest_readl(qts, 0x4c3e000100ULL);
    g_assert_cmphex(qtest_readl(qts, 0xf00000010ULL), ==, 0);
    qtest_quit(qts);

    g_assert_true(g_file_get_contents(log, &text, NULL, NULL));
    unlink(log);
    /* row 1: VUSR_DUAL0_VUSR_PORTAL, 0x58_0000_0000 + 4 GB, the last */
    expect_line(text, "at 0x5800000010", "VUSR_DUAL0_VUSR_PORTAL", NULL);
    expect_line(text, "address 0x5900000000)",
                "between VUSR_DUAL0_VUSR_PORTAL and end", NULL);
    /* rows 3, 9: holes fault; WKUP neighbours: WKUP_CBASS0_ERR */
    expect_line(text, "address 0x42020000)",
                "between WKUP_PLLCTRL0 and WKUP_VTM0_MMR_VBUSP_CFG1 [fault, "
                "null-err WKUP_CBASS0_ERR]", NULL);
    expect_line(text, "address 0x800)", "[fault, null-err MAIN_CBASS0_ERR]",
                NULL);
    /* row 5: MCU_SA3_SS0_ECCAGGR_CFG = WKUP_SMS0_TIFS_DMSS_HSM_ECC */
    expect_line(text, "at 0x43702000", "MCU_SA3_SS0_ECCAGGR_CFG",
                "WKUP_SMS0_TIFS_DMSS_HSM_ECC");
    /*
     * rows 2, 5: Table 2-2's MCU_CPT2_AGGR0 at 0x4C_3E00_0000, inside
     * DEBUGSS_WRAP0_EXT_APB0: the smaller region wins
     */
    expect_line(text, "at 0x4c3e000100", "MCU_CPT2_AGGR0_STP2ATB_CFG",
                "DEBUGSS_WRAP0_EXT_APB0");
    /* row 7: NAVSS0_DDR0_MEM1 past -m: external */
    expect_line(text, "at 0xf00000010", "unmodelled external", NULL);
    expect_line(text, "at 0xf00000010", "NAVSS0_DDR0_MEM1",
                "NAVSS0_DDR1_MEM1");
}

/*
 * COMPUTE_CLUSTERHP0_MSMC_SRAM: 8 MB of SRAM at
 * 0x7000_0000 (Table 8-6) in the TRM's 64 MB window.
 */
static void test_msmc_window(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_writel(qts, 0x70000000, 0x5eed0000);
    qtest_writel(qts, 0x70010000, 0x5eed0001);
    g_assert_cmphex(qtest_readl(qts, 0x70000000), ==, 0x5eed0000);
    g_assert_cmphex(qtest_readl(qts, 0x70010000), ==, 0x5eed0001);
    qtest_writel(qts, 0x70800000, 0x5eed0002);
    g_assert_cmphex(qtest_readl(qts, 0x70800000), ==, 0);
    qtest_writel(qts, 0x73fffffc, 0x5eed0003);
    g_assert_cmphex(qtest_readl(qts, 0x73fffffc), ==, 0);
    qtest_quit(qts);
}

/*
 * The R5F views (TRM 2.4.4 Table 2-7, 2.4.6-2.4.8 Tables 2-9 to 2-11, 2.5): MCU
 * R5FSS0 core 0 and core 0 of R5FSS0, R5FSS1, R5FSS2 run a script from
 * their ATCM (at 0): reads of VIC_CFG and RAT_CFG (the VIM and RAT PIDs),
 * of their ATCM's last word and BTCM (0x4101_0000), of 0x4100_7F00 (a
 * RAT_REGION: untranslated, the SoC's MCU core 0 ATCM window), then a RAT
 * region over a RAT_REGION address onto MSRAM_512K0 (0x4F_0200_0000) and
 * one over a NON_RAT_SOC_REGION address (a UART's SPR) onto DDR: the first
 * translates, the second does not.
 */
#define FIT                 "tests/qtest/tispl-mini.itb"
#define SP_TARGET(t)        (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)            (0x32400000ULL + (t) * 0x1000)
#define MSG_BYTES           60
#define REQ_THREAD          13
#define ANS_THREAD          11
#define HOST_LINUX          12
#define AOP                 (1u << 1)
#define ACK                 (1u << 1)
#define SET_DEVICE          0x0200
#define SET_DEVICE_RESETS   0x0202
#define PROC_REQUEST        0xc000
#define SET_CONFIG          0xc100
#define SET_CTRL            0xc101
#define GET_STATUS          0xc400
#define DEV_ON              2
#define R5_CTRL_HALT        0x1
#define R5_CFG              0x3800  /* ATCM_EN | BTCM_EN | TCM_RSTBASE */
#define ST_LOCKSTEP_PERMITTED 0x100
#define R5_CFG_LOCKSTEP     0x100
#define CPU0_ENTRY          0x70000000ULL
#define DDR_OUT             0x80001000ULL
#define DDR_NONRAT          0x80010000ULL
#define MSRAM0              0x4f02000000ULL

typedef struct Msg {
    uint8_t b[MSG_BYTES];
} Msg;

static Msg msg(uint16_t type)
{
    static uint8_t seq;
    Msg m = { { 0 } };

    stw_le_p(&m.b[0], type);
    m.b[2] = HOST_LINUX;
    m.b[3] = ++seq;
    stl_le_p(&m.b[4], AOP);
    return m;
}

static bool sci_send(QTestState *qts, const Msg *req, Msg *ans)
{
    Msg r;
    int i;

    for (i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_TARGET(REQ_THREAD) + 4 + 4 * i,
                     ldl_le_p(&req->b[4 * i]));
    }
    for (i = 0; i < 500; i++) {
        if (qtest_readl(qts, SP_RT(ANS_THREAD)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(ANS_THREAD)) & 0xff, >, 0);
    for (i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&r.b[4 * i],
                 qtest_readl(qts, SP_TARGET(ANS_THREAD) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&r.b[0]), ==, lduw_le_p(&req->b[0]));
    g_assert_cmpuint(r.b[3], ==, req->b[3]);
    if (ans) {
        *ans = r;
    }
    return ldl_le_p(&r.b[4]) & ACK;
}

static void sci_ok(QTestState *qts, Msg *m)
{
    g_assert_true(sci_send(qts, m, NULL));
}

static uint32_t r5_status(QTestState *qts, uint8_t id)
{
    Msg m = msg(GET_STATUS);
    Msg r;

    m.b[8] = id;
    g_assert_true(sci_send(qts, &m, &r));
    return ldl_le_p(&r.b[25]);
}

/* Linux's order: request, halt and configure, device on, reset off */
static void r5_prepare(QTestState *qts, uint8_t proc, uint32_t dev,
                       bool core0)
{
    Msg m;
    uint32_t clr = core0 && (r5_status(qts, proc) & ST_LOCKSTEP_PERMITTED) ?
                   R5_CFG_LOCKSTEP : 0;

    m = msg(PROC_REQUEST);
    m.b[8] = proc;
    sci_ok(qts, &m);
    m = msg(SET_CTRL);
    m.b[8] = proc;
    stl_le_p(&m.b[9], R5_CTRL_HALT);
    sci_ok(qts, &m);
    m = msg(SET_CONFIG);
    m.b[8] = proc;
    stl_le_p(&m.b[17], R5_CFG);
    stl_le_p(&m.b[21], clr);
    sci_ok(qts, &m);
    m = msg(SET_DEVICE);
    stl_le_p(&m.b[8], dev);
    m.b[16] = DEV_ON;
    sci_ok(qts, &m);
    m = msg(SET_DEVICE_RESETS);
    stl_le_p(&m.b[8], dev);
    stl_le_p(&m.b[12], 0);
    sci_ok(qts, &m);
}

static void r5_run(QTestState *qts, uint8_t proc)
{
    Msg m = msg(SET_CTRL);

    m.b[8] = proc;
    stl_le_p(&m.b[13], R5_CTRL_HALT);
    sci_ok(qts, &m);
}

/*
 * ARM, at 0: the script at [0x38] is (op, address, value) words; op 1
 * stores the value, op 2 loads and appends the word to the output at
 * [0x3c]; op 0 ends (wfi).
 */
static const uint32_t r5_script_code[] = {
    0xe59f0030,     /* ldr r0, [pc, #0x30]  -> 0x38 */
    0xe59f3030,     /* ldr r3, [pc, #0x30]  -> 0x3c */
    0xe4904004,     /* 0x08: ldr r4, [r0], #4 */
    0xe3540000,     /* cmp r4, #0 */
    0x0a000006,     /* beq 0x30 */
    0xe4901004,     /* ldr r1, [r0], #4 */
    0xe4902004,     /* ldr r2, [r0], #4 */
    0xe3540001,     /* cmp r4, #1 */
    0x05812000,     /* streq r2, [r1] */
    0x15912000,     /* ldrne r2, [r1] */
    0x14832004,     /* strne r2, [r3], #4 */
    0xeafffff5,     /* b 0x08 */
    0xe320f003,     /* 0x30: wfi */
    0xeafffffd,     /* b 0x30 */
};

#define SCRIPT_AT   0x100
#define OP_W        1
#define OP_R        2

typedef struct R5View {
    uint8_t proc;
    uint32_t dev;
    uint64_t soc;           /* ATCM's SoC window; BTCM at + 0x10000 */
    uint32_t vic, rat;      /* VIC_CFG, RAT_CFG in the core's view */
    uint32_t nonrat_in;     /* a UART in a NON_RAT_SOC_REGION */
    uint32_t rat_in;        /* an address in RAT_REGION4 */
} R5View;

static const R5View views[] = {
    { 0x01, 346, 0x41000000, 0x40f80000, 0x40f90000, 0x40a00000,
      0xc0000000 },
    { 0x06, 339, 0x05c00000, 0x0ff80000, 0x0ff90000, 0x02800000,
      0xa0000000 },
    { 0x08, 341, 0x05e00000, 0x0ff80000, 0x0ff90000, 0x02810000,
      0xa0000000 },
    { 0x0a, 343, 0x05900000, 0x0ff80000, 0x0ff90000, 0x02820000,
      0xa0000000 },
};

static void put_script(QTestState *qts, int k)
{
    const R5View *v = &views[k];
    uint32_t out = DDR_OUT + 0x100 * k;
    uint32_t s[64];
    int n = 0;

#define W(a, x)     do { s[n++] = OP_W; s[n++] = (a); s[n++] = (x); } while (0)
#define R(a)        do { s[n++] = OP_R; s[n++] = (a); s[n++] = 0; } while (0)
    R(v->vic);                              /* out 0: VIM PID */
    R(v->rat);                              /* out 1: RAT PID */
    R(v->rat + 4);                          /* out 2: RAT CONFIG */
    R(0x7ffc);                              /* out 3: ATCM's last word */
    R(0x41010000);                          /* out 4: BTCM */
    R(0x41017ffc);                          /* out 5: BTCM's last word */
    R(0x41007f00);                          /* out 6: SoC MCU core 0 ATCM */
    /* RAT region 0: rat_in, 4 KB, onto MSRAM_512K0 + 0x1000 k */
    W(v->rat + 0x24, v->rat_in);
    W(v->rat + 0x28, (uint32_t)MSRAM0 + 0x1000 * k);
    W(v->rat + 0x2c, MSRAM0 >> 32);
    W(v->rat + 0x20, 0x8000000c);
    W(v->rat_in + 0x10, 0xc0de0000 | k);
    /* RAT region 1: the UART's page, 4 KB, onto DDR: not translated */
    W(v->rat + 0x34, v->nonrat_in);
    W(v->rat + 0x38, DDR_NONRAT + 0x1000 * k);
    W(v->rat + 0x3c, 0);
    W(v->rat + 0x30, 0x8000000c);
    W(v->nonrat_in + 0x1c, 0x5a + k);       /* the UART's SPR */
    R(v->nonrat_in + 0x1c);                 /* out 7 */
    W(out + 0xfc, 0xd0e);
    s[n++] = 0;
#undef W
#undef R
    g_assert_cmpint(n, <=, ARRAY_SIZE(s));
    for (int i = 0; i < ARRAY_SIZE(r5_script_code); i++) {
        qtest_writel(qts, v->soc + 4 * i, r5_script_code[i]);
    }
    qtest_writel(qts, v->soc + 0x38, SCRIPT_AT);
    qtest_writel(qts, v->soc + 0x3c, out);
    for (int i = 0; i < n; i++) {
        qtest_writel(qts, v->soc + SCRIPT_AT + 4 * i, s[i]);
    }
}

static void test_r5_views(void)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm,r5f=all,tispl=" FIT
                                  " -accel tcg -S");

    qtest_writel(qts, CPU0_ENTRY, 0xd503207f);
    qtest_writel(qts, CPU0_ENTRY + 4, 0x17ffffff);
    for (int i = 0; i < 0x100; i++) {
        qtest_writel(qts, DDR_OUT + 4 * i, 0);
    }
    for (int k = 0; k < ARRAY_SIZE(views); k++) {
        qtest_writel(qts, DDR_NONRAT + 0x1000 * k + 0x1c, 0);
        qtest_writel(qts, MSRAM0 + 0x1000 * k + 0x10, 0);
    }
    qtest_qmp_assert_success(qts, "{ 'execute': 'cont' }");
    while (qtest_readl(qts, SP_RT(ANS_THREAD)) & 0xff) {
        qtest_readl(qts, SP_TARGET(ANS_THREAD) + 0x3c);
    }
    /* powered first: power-on zeroes the TCMs (Linux's order) */
    for (int k = 0; k < ARRAY_SIZE(views); k++) {
        r5_prepare(qts, views[k].proc, views[k].dev, true);
    }
    for (int k = 0; k < ARRAY_SIZE(views); k++) {
        const R5View *v = &views[k];

        put_script(qts, k);
        qtest_writel(qts, v->soc + 0x7ffc, 0xa7c00000 | k);
        qtest_writel(qts, v->soc + 0x10000, 0xb7c00000 | k);
        qtest_writel(qts, v->soc + 0x17ffc, 0xb7cff000 | k);
    }
    /* MCU core 0's ATCM window, past its script */
    qtest_writel(qts, 0x41007f00, 0x41007f00);
    for (int k = 0; k < ARRAY_SIZE(views); k++) {
        r5_run(qts, views[k].proc);
    }
    for (int k = 0; k < ARRAY_SIZE(views); k++) {
        uint64_t out = DDR_OUT + 0x100 * k;
        int t;

        for (t = 0; t < 500 && qtest_readl(qts, out + 0xfc) != 0xd0e; t++) {
            g_usleep(10 * 1000);
        }
        g_test_message("core %d done after %d polls", k, t);
        g_assert_cmphex(qtest_readl(qts, out + 0xfc), ==, 0xd0e);
        /* VIC_CFG and RAT_CFG in the view (VIM PID, RAT PID, CONFIG) */
        g_assert_cmphex(qtest_readl(qts, out + 0x00), ==, 0x60900001);
        g_assert_cmphex(qtest_readl(qts, out + 0x04), ==, 0x66801100);
        g_assert_cmphex(qtest_readl(qts, out + 0x08), ==, 0x00300210);
        /* ATCM at 0, BTCM at 0x4101_0000, 32 KB each */
        g_assert_cmphex(qtest_readl(qts, out + 0x0c), ==, 0xa7c00000 | k);
        g_assert_cmphex(qtest_readl(qts, out + 0x10), ==, 0xb7c00000 | k);
        g_assert_cmphex(qtest_readl(qts, out + 0x14), ==, 0xb7cff000 | k);
        /* 0x4100_7F00: in the MCU core it is its ATCM window too */
        g_assert_cmphex(qtest_readl(qts, out + 0x18), ==, 0x41007f00);
        /* a RAT region in RAT_REGION4: the 40-bit MSRAM gets the word */
        g_assert_cmphex(qtest_readl(qts, MSRAM0 + 0x1000 * k + 0x10), ==,
                        0xc0de0000 | k);
        /* a RAT region over a NON_RAT_SOC_REGION: the UART, not DDR */
        g_assert_cmphex(qtest_readl(qts, out + 0x1c) & 0xff, ==, 0x5a + k);
        g_assert_cmphex(qtest_readl(qts, views[k].nonrat_in + 0x1c) & 0xff,
                        ==, 0x5a + k);
        g_assert_cmphex(qtest_readl(qts, DDR_NONRAT + 0x1000 * k + 0x1c),
                        ==, 0);
    }
    /* each BTCM is the core's own: the SoC's 0x4101_0000 is MCU core 0's */
    g_assert_cmphex(qtest_readl(qts, 0x41010000), ==, 0xb7c00000);
    qtest_quit(qts);
}

/*
 * The VBUSP source safety gaskets (workbook sheets
 * 246 MCU/WKUP_vdc_infra_vbusp_32b_src_safeg0, 247 MCU_vdc_soc_fw_vbusp_
 * 32b_src_safeg1): PID 66060002h, CFG 20002h and the other resets (ENABLE
 * 0, TIMEOUT 3FFFFFFFh, ERR_MSK 0); ERR_RAW (W1TS) reaches ERR through
 * the mask only, and ERR drives TRANS_ERR_LVL_OUT_0 to the ESM (appendix
 * interrupt outputs: MCU_ESM0 77, WKUP_ESM0 16, MCU_ESM0 78); ERR is
 * W1TC; EN and FL keep 3:0; TIMER counts while enabled, a write clears it.
 */
#define ESM_RAW(ev)     (0x400 + 0x20 * ((ev) / 32))

static void test_src_safeg(void)
{
    static const struct {
        uint64_t base, esm;
        int ev;
    } g[] = {
        { 0x40731000, 0x40800000, 77 },
        { 0x42900000, 0x42080000, 16 },
        { 0x40732000, 0x40800000, 78 },
    };
    static const uint32_t reset[19] = {
        0x66060002, 0x00020002, 0, 0, 0, 0x3fffffff, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    };
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(g); i++) {
        uint64_t b = g[i].base, raw = g[i].esm + ESM_RAW(g[i].ev);
        uint32_t bit = 1u << (g[i].ev % 32), t;

        g_test_message("safety gasket at 0x%" PRIx64, b);
        for (int r = 0; r < ARRAY_SIZE(reset); r++) {
            if (r == 7) {
                continue;               /* 0x1C: no register */
            }
            g_assert_cmphex(qtest_readl(qts, b + 4 * r), ==, reset[r]);
        }
        /* Raw set, masked; the mask lets it to ERR and the ESM */
        qtest_writel(qts, b + 0x20, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + 0x20), ==, 7);
        g_assert_cmphex(qtest_readl(qts, b + 0x24), ==, 0);
        g_assert_cmphex(qtest_readl(qts, raw) & bit, ==, 0);
        qtest_writel(qts, b + 0x28, 1);
        g_assert_cmphex(qtest_readl(qts, b + 0x2c), ==, 1);
        g_assert_cmphex(qtest_readl(qts, b + 0x24), ==, 1);
        g_assert_cmphex(qtest_readl(qts, raw) & bit, ==, bit);
        qtest_writel(qts, b + 0x24, 1);
        g_assert_cmphex(qtest_readl(qts, b + 0x20), ==, 6);
        g_assert_cmphex(qtest_readl(qts, b + 0x24), ==, 0);
        qtest_writel(qts, b + 0x2c, 1);
        qtest_writel(qts, b + 0x24, 6);
        qtest_writel(qts, raw + 4, bit);        /* the ESM's STS: W1C */
        g_assert_cmphex(qtest_readl(qts, raw) & bit, ==, 0);
        /* EN 3:0, FL 3:0 (EXT_FL 31 read-only) */
        qtest_writel(qts, b + 0x10, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + 0x10), ==, 0xf);
        qtest_writel(qts, b + 0x10, 0);
        /* TIMER counts while enabled, a write clears it */
        qtest_clock_step(qts, 1000);
        g_assert_cmphex(qtest_readl(qts, b + 0x18), ==, 0);
        qtest_writel(qts, b + 0x0c, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + 0x0c), ==, 0xf);
        qtest_clock_step(qts, 1000);
        t = qtest_readl(qts, b + 0x18);
        g_assert_cmphex(t, >, 0);
        g_assert_cmphex(t & 0x3fffffff, <, 0x3fffffff);
        qtest_writel(qts, b + 0x18, 0);
        g_assert_cmphex(qtest_readl(qts, b + 0x18), ==, 0);
        qtest_writel(qts, b + 0x0c, 0);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-fw-memmap/udmass-channels", test_udmass_channels);
    qtest_add_func("/j784s4-fw-memmap/udmass-regions", test_udmass_regions);
    qtest_add_func("/j784s4-fw-memmap/modss-fw", test_modss_fw);
    qtest_add_func("/j784s4-fw-memmap/pulsar-fw-resets",
                   test_pulsar_fw_resets);
    qtest_add_func("/j784s4-fw-memmap/pulsar-fw-rules", test_pulsar_fw_rules);
    qtest_add_func("/j784s4-fw-memmap/pll-cfg-slots", test_pll_cfg_slots);
    qtest_add_func("/j784s4-fw-memmap/src-safeg", test_src_safeg);
    qtest_add_func("/j784s4-fw-memmap/trm-map", test_trm_map);
    qtest_add_func("/j784s4-fw-memmap/msmc-window", test_msmc_window);
    if (qtest_has_accel("tcg")) {
        qtest_add_func("/j784s4-fw-memmap/r5-views", test_r5_views);
    }
    return g_test_run();
}
