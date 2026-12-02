/*
 * QTest: J784S4 firewalls as a TISCI host sees them, on the j784s4-evm
 * machine: TISCI_MSG_SET_FWL_REGION on a locked region and on regions of
 * another owner (NAVSS0 UDMASS firewalls 4160, 4161, 4224), their boot
 * owners and CHANGE_FWL_OWNER (4128, 4160, 4161, 4224), the RM-owned
 * channels of the MCU NAVSS firewalls 6208 (INTA0) and 6244 (UDMAP0) with
 * the RM board configuration's grants, and the MCU NAVSS DMSC_ISC window
 * under firewall 639.
 *
 * TI's text: TRM SPRUJ52E 3.2.3.1 (ISC), 3.2.4.2.1 (LOCK: "the region
 * configuration cannot be changed at all"), 3.2.4.2.2.1; TISCI 12.02.03
 * security/firewall_api ("Only a owner of a firewall can" configure, query
 * or transfer it), J784S4 Firewall Descriptions (the boot table: 639
 * "tifs,rwcd", 6208 and 6244 "managed by the resource manager based on the
 * RM boardcfg") and BOARDCFG_RM ("At DMSC init, firewalls are configured to
 * allow host IDs access to all resource ranges they've been assigned");
 * the hosts of each channel are those of TI's rm-cfg for the J784S4 EVM
 * (hw/misc/ti-dmsc-j784s4-rm.c).
 *
 * The TISCI messages go over the main secure proxy as in
 * indep/firewall-indep-test.c (host 12 A72_2 on threads 13/11, host 10
 * A72_0 secure on 3/1); qtest's own bus accesses are unchecked until who()
 * turns check-other on, as in j784s4-fwl-test.c.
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
#define END_L   6

#define CTRL_ENABLE_ON  0xau
#define CTRL_LOCK       0x10u

#define GLB_SMS         0x45b00000ULL   /* WKUP_SMS0_CBASS_GLB: 639 */
#define HEADER0 0x24
#define HEADER1 0x28
#define DATA0   0x2c
#define DATA2   0x34
#define DATA3   0x38
#define PEND_SET 0x40

#define SP_RT               0x32400000ULL
#define SP_DATA             0x32c00000ULL
#define SP_THR(t)           (0x1000ULL * (t))
#define MSG_SET_FWL_REGION  0x9000
#define MSG_GET_FWL_REGION  0x9001
#define MSG_CHANGE_FWL_OWNER 0x9002
#define TISCI_AOP           (1u << 1)
#define TISCI_ACK           (1u << 1)

typedef struct {
    int tx, rx;
    uint8_t host;
    bool secure;
} Chan;
static const Chan ch_linux = { 13, 11, 12, false };   /* A72_2, NS */
static const Chan ch_tfa = { 3, 1, 10, true };        /* A72_0, secure */

static uint8_t seqno = 0x40;

static void p16(uint8_t *b, int o, uint16_t v)
{
    b[o] = v;
    b[o + 1] = v >> 8;
}

static void p32(uint8_t *b, int o, uint32_t v)
{
    p16(b, o, v);
    p16(b, o + 2, v >> 16);
}

static void p64(uint8_t *b, int o, uint64_t v)
{
    p32(b, o, v);
    p32(b, o + 4, v >> 32);
}

static uint16_t g16(const uint8_t *b, int o)
{
    return b[o] | b[o + 1] << 8;
}

static uint32_t g32(const uint8_t *b, int o)
{
    return g16(b, o) | (uint32_t)g16(b, o + 2) << 16;
}

static uint64_t g64(const uint8_t *b, int o)
{
    return g32(b, o) | (uint64_t)g32(b, o + 4) << 32;
}

/*
 * One request with AOP; resp gets the response from the TISCI header on
 * (payload at resp + 8). Returns ACK.
 */
static bool tisci(QTestState *qts, const Chan *c, uint16_t type,
                  const uint8_t *pl, int plen, uint8_t *resp)
{
    uint8_t m[60] = { 0 }, r[60];
    int o = c->secure ? 4 : 0;
    uint8_t seq = seqno++;
    int i;

    p16(m, o, type);
    m[o + 2] = c->host;
    m[o + 3] = seq;
    p32(m, o + 4, TISCI_AOP);
    g_assert(o + 8 + plen <= 60);
    memcpy(m + o + 8, pl, plen);
    for (i = 0; i < 15; i++) {      /* last word: completion (TRM 10.2.6) */
        qtest_writel(qts, SP_DATA + SP_THR(c->tx) + 4 + 4 * i, g32(m, 4 * i));
    }
    for (i = 0; i < 50 && !(qtest_readl(qts, SP_RT + SP_THR(c->rx)) & 0xff);
         i++) {
        qtest_clock_step(qts, 100000);
    }
    g_assert_cmpint(i, <, 50);
    for (i = 0; i < 15; i++) {
        p32(r, 4 * i, qtest_readl(qts, SP_DATA + SP_THR(c->rx) + 4 + 4 * i));
    }
    memmove(r, r + o, 60 - o);
    g_assert_cmphex(r[3], ==, seq);
    g_assert_cmphex(g16(r, 0), ==, type);
    if (resp) {
        memcpy(resp, r, 60);
    }
    return g32(r, 4) & TISCI_ACK;
}

static bool fwl_set(QTestState *qts, const Chan *c, uint16_t id,
                    uint16_t region, uint32_t control, const uint32_t *perm,
                    uint64_t start, uint64_t end)
{
    uint8_t pl[40] = { 0 };

    p16(pl, 0, id);
    p16(pl, 2, region);
    p32(pl, 4, 3);
    p32(pl, 8, control);
    for (int i = 0; i < 3; i++) {
        p32(pl, 12 + 4 * i, perm[i]);
    }
    p64(pl, 24, start);
    p64(pl, 32, end);
    return tisci(qts, c, MSG_SET_FWL_REGION, pl, sizeof(pl), NULL);
}

static bool fwl_get(QTestState *qts, const Chan *c, uint16_t id,
                    uint16_t region, uint8_t *resp)
{
    uint8_t pl[8];

    p16(pl, 0, id);
    p16(pl, 2, region);
    p32(pl, 4, 3);
    return tisci(qts, c, MSG_GET_FWL_REGION, pl, sizeof(pl), resp);
}

static bool fwl_owner(QTestState *qts, const Chan *c, uint16_t id,
                      uint16_t region, uint8_t owner, uint8_t *resp)
{
    uint8_t pl[5];

    p16(pl, 0, id);
    p16(pl, 2, region);
    pl[4] = owner;
    return tisci(qts, c, MSG_CHANGE_FWL_OWNER, pl, sizeof(pl), resp);
}

/* qtest's bus accesses checked as this master's (j784s4-fwl-test.c) */
static void who(QTestState *qts, int privid, bool secure, bool user)
{
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "check-other", true);
    qobject_unref(qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                            "{ 'path': '/machine/soc/fwl', 'property': "
                            "'other-privid', 'value': %d } }", privid));
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-secure", secure);
    qtest_qom_set_bool(qts, "/machine/soc/fwl", "other-user", user);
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
 * SET_FWL_REGION on the NAVSS0 UDMASS firewalls. 4161 (MSRAM0, one region,
 * no owner and not configured at boot): any host may set it; a SET with
 * LOCK sticks, and after it a SET of the same host is NAKed and changes
 * nothing while a GET still answers the locked values. 4160 (TIFS's at
 * boot) and 4224 channel 1024 (a ring monitor's, the RM's): SET and GET of
 * a host that does not own them are NAKed and change nothing.
 */
static void test_set_locked(void)
{
    static const uint32_t p_a[3] = { 0x010b00, 0x600b0b, 0xc32222 };
    static const uint32_t p_b[3] = { 0xc3ffff, 0xc3ffff, 0xc3ffff };
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint8_t r[60];

    /* 4161 before: the workbook's range, disabled */
    g_assert_cmphex(qtest_readl(qts, REG(4161, 0, CONTROL)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, REG(4161, 0, START_L)), ==, 0x30000000);
    g_assert_cmphex(qtest_readl(qts, REG(4161, 0, END_L)), ==, 0x3000ffff);

    g_assert_true(fwl_set(qts, &ch_linux, 4161, 0,
                          CTRL_ENABLE_ON | CTRL_LOCK, p_a,
                          0x30000000, 0x30007fff));
    g_assert_cmphex(qtest_readl(qts, REG(4161, 0, CONTROL)), ==,
                    CTRL_ENABLE_ON | CTRL_LOCK);
    g_assert_cmphex(qtest_readl(qts, REG(4161, 0, PERM0)), ==, p_a[0]);
    g_assert_cmphex(qtest_readl(qts, REG(4161, 0, END_L)), ==, 0x30007fff);

    /* locked: neither the values nor the lock itself change */
    g_assert_false(fwl_set(qts, &ch_linux, 4161, 0, CTRL_ENABLE_ON, p_b,
                           0x30000000, 0x3000ffff));
    g_assert_false(fwl_set(qts, &ch_linux, 4161, 0, 0, p_b,
                           0x30000000, 0x3000ffff));
    g_assert_cmphex(qtest_readl(qts, REG(4161, 0, CONTROL)), ==,
                    CTRL_ENABLE_ON | CTRL_LOCK);
    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(qtest_readl(qts, REG(4161, 0, PERM0 + i)), ==,
                        p_a[i]);
    }
    g_assert_cmphex(qtest_readl(qts, REG(4161, 0, END_L)), ==, 0x30007fff);
    /* GET answers the locked region */
    g_assert_true(fwl_get(qts, &ch_linux, 4161, 0, r));
    g_assert_cmphex(g16(r, 8), ==, 4161);
    g_assert_cmphex(g16(r, 10), ==, 0);
    g_assert_cmphex(g32(r, 12), ==, 3);
    g_assert_cmphex(g32(r, 16), ==, CTRL_ENABLE_ON | CTRL_LOCK);
    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(g32(r, 20 + 4 * i), ==, p_a[i]);
    }
    g_assert_cmphex(g64(r, 32), ==, 0x30000000);
    g_assert_cmphex(g64(r, 40), ==, 0x30007fff);

    /* 4160: TIFS's region; 4224 channel 1024: the RM's */
    g_assert_cmphex(qtest_readl(qts, REG(4160, 0, CONTROL)), ==, 0xa);
    g_assert_false(fwl_set(qts, &ch_linux, 4160, 0, 0, p_b,
                           0x38000000, 0x383fffff));
    g_assert_false(fwl_get(qts, &ch_linux, 4160, 0, NULL));
    g_assert_false(fwl_set(qts, &ch_tfa, 4160, 0, 0, p_b,
                           0x38000000, 0x383fffff));
    g_assert_cmphex(qtest_readl(qts, REG(4160, 0, CONTROL)), ==, 0xa);
    g_assert_cmphex(qtest_readl(qts, REG(4160, 0, PERM0)), ==, 0xcaffff);
    g_assert_cmphex(qtest_readl(qts, REG(4160, 0, PERM2)), ==, 0xc3ffff);
    g_assert_cmphex(qtest_readl(qts, REG(4224, 1024, PERM0)), ==, 0xc32222);
    g_assert_false(fwl_set(qts, &ch_linux, 4224, 1024, CTRL_ENABLE_ON, p_b,
                           0, 0));
    g_assert_cmphex(qtest_readl(qts, REG(4224, 1024, PERM0)), ==, 0xc32222);
    qtest_quit(qts);
}

static void check_words(QTestState *qts, int id, int ch, uint32_t ctl,
                        uint32_t p0, uint32_t p1, uint32_t p2)
{
    g_test_message("firewall %d channel %d", id, ch);
    g_assert_cmphex(qtest_readl(qts, REG(id, ch, CONTROL)), ==, ctl);
    g_assert_cmphex(qtest_readl(qts, REG(id, ch, PERM0)), ==, p0);
    g_assert_cmphex(qtest_readl(qts, REG(id, ch, PERM1)), ==, p1);
    g_assert_cmphex(qtest_readl(qts, REG(id, ch, PERM2)), ==, p2);
}

/*
 * The NAVSS0 UDMASS firewalls as
 * system firmware leaves them (TISCI 12.02.03 J784S4 Firewall
 * Descriptions): 4224 channels 768-877 (the secure proxy's rings) TIFS's,
 * CACHE_MODE and enabled, slot 0 sproxy_private rwcd (0x0BFFFF); channels
 * 1024-1055 (the CFG_MON group) the RM's, everyone r (0xC32222); a ring
 * channel of channels 0-99 that the page leaves out and TI's rm-cfg
 * assigns to no host (RA_UDMAP_TX rings 10-13, 52-60) at the workbook's
 * resets (0). Owners (TISCI firewall_api: "Only a owner of a firewall can
 * Configure ... Query ... Transfer the firewall ownership"): host 12's
 * GET of TIFS's 4128/4224 channel 800 and of the RM's 4224 channel 1024
 * is NAKed, of the unowned 4224 channel 10 answered (3 slots, all 0);
 * CHANGE_OWNER of 4160 region 0 and 4224 channel 800 (TIFS's) from host
 * 12 is NAKed. 4161 region 0 (no owner): host 12 hands it to host 10
 * (the reply echoes the IDs and owner_index, owner_privid and
 * owner_permission_bits 0: "currently initialized to zero by DMSC");
 * then host 12's GET, SET and CHANGE_OWNER are NAKed and host 10's
 * served. Host 10 locks it; its CHANGE_OWNER back to host 12 is still
 * served (the model's reading: HW-VERIFY at the CHANGE_OWNER handler in
 * hw/misc/ti-dmsc.c), and host 12, owner again, may GET but not SET the
 * locked region.
 */
static void test_owners(void)
{
    static const uint32_t p_a[3] = { 0x010b00, 0x600b0b, 0xc32222 };
    static const uint32_t p_b[3] = { 0xc3ffff, 0xc3ffff, 0xc3ffff };
    static const int none[] = { 10, 11, 12, 13, 52, 56, 60 };
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint8_t r[60];

    /* 4224's boot words */
    for (int c = 768; c <= 877; c += 109) {
        check_words(qts, 4224, c, 0x20a, 0x0bffff, 0, 0);
        check_words(qts, 4128, c, 0x20a, 0x0bffff, 0, 0);
    }
    check_words(qts, 4224, 800, 0x20a, 0x0bffff, 0, 0);
    check_words(qts, 4224, 1024, 0x20a, 0xc32222, 0, 0);
    check_words(qts, 4224, 1055, 0x20a, 0xc32222, 0, 0);
    for (int i = 0; i < ARRAY_SIZE(none); i++) {
        check_words(qts, 4224, none[i], 0, 0, 0, 0);
    }

    /* owners: TIFS's and the RM's NAKed, an unowned channel answered */
    g_assert_false(fwl_get(qts, &ch_linux, 4224, 800, NULL));
    g_assert_false(fwl_get(qts, &ch_linux, 4128, 800, NULL));
    g_assert_false(fwl_get(qts, &ch_linux, 4224, 1024, NULL));
    g_assert_true(fwl_get(qts, &ch_linux, 4224, 10, r));
    g_assert_cmphex(g16(r, 8), ==, 4224);
    g_assert_cmphex(g16(r, 10), ==, 10);
    g_assert_cmphex(g32(r, 12), ==, 3);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(g32(r, 16 + 4 * i), ==, 0);
    }

    /* CHANGE_OWNER of TIFS's regions from host 12 */
    g_assert_false(fwl_owner(qts, &ch_linux, 4160, 0, 12, NULL));
    g_assert_false(fwl_owner(qts, &ch_linux, 4224, 800, 12, NULL));
    g_assert_false(fwl_owner(qts, &ch_tfa, 4160, 0, 10, NULL));
    g_assert_false(fwl_get(qts, &ch_linux, 4160, 0, NULL));

    /* 4161: no owner, host 12 hands it to host 10 */
    g_assert_true(fwl_owner(qts, &ch_linux, 4161, 0, 10, r));
    g_assert_cmphex(g16(r, 8), ==, 4161);
    g_assert_cmphex(g16(r, 10), ==, 0);
    g_assert_cmphex(r[12], ==, 10);
    g_assert_cmphex(r[13], ==, 0);
    g_assert_cmphex(g16(r, 14), ==, 0);
    g_assert_false(fwl_get(qts, &ch_linux, 4161, 0, NULL));
    g_assert_false(fwl_set(qts, &ch_linux, 4161, 0, CTRL_ENABLE_ON, p_b,
                           0x30000000, 0x3000ffff));
    g_assert_false(fwl_owner(qts, &ch_linux, 4161, 0, 12, NULL));
    g_assert_cmphex(qtest_readl(qts, REG(4161, 0, CONTROL)), ==, 0);
    g_assert_true(fwl_get(qts, &ch_tfa, 4161, 0, r));
    g_assert_cmphex(g32(r, 16), ==, 0);
    g_assert_cmphex(g64(r, 32), ==, 0x30000000);
    g_assert_cmphex(g64(r, 40), ==, 0x3000ffff);
    g_assert_true(fwl_set(qts, &ch_tfa, 4161, 0, CTRL_ENABLE_ON | CTRL_LOCK,
                          p_a, 0x30000000, 0x3000ffff));
    g_assert_cmphex(qtest_readl(qts, REG(4161, 0, CONTROL)), ==,
                    CTRL_ENABLE_ON | CTRL_LOCK);

    /* locked: ownership still moves, the region still does not */
    g_assert_true(fwl_owner(qts, &ch_tfa, 4161, 0, 12, NULL));
    g_assert_false(fwl_get(qts, &ch_tfa, 4161, 0, NULL));
    g_assert_true(fwl_get(qts, &ch_linux, 4161, 0, r));
    g_assert_cmphex(g32(r, 16), ==, CTRL_ENABLE_ON | CTRL_LOCK);
    g_assert_cmphex(g32(r, 20), ==, p_a[0]);
    g_assert_false(fwl_set(qts, &ch_linux, 4161, 0, 0, p_b,
                           0x30000000, 0x3000ffff));
    g_assert_cmphex(qtest_readl(qts, REG(4161, 0, CONTROL)), ==,
                    CTRL_ENABLE_ON | CTRL_LOCK);
    g_assert_cmphex(qtest_readl(qts, REG(4161, 0, PERM0)), ==, p_a[0]);
    qtest_quit(qts);
}

static void check_ch(QTestState *qts, int id, int ch, uint32_t p0,
                     uint32_t p1, uint32_t p2)
{
    g_test_message("firewall %d channel %d", id, ch);
    g_assert_cmphex(qtest_readl(qts, REG(id, ch, CONTROL)), ==, 0xa);
    g_assert_cmphex(qtest_readl(qts, REG(id, ch, PERM0)), ==, p0);
    g_assert_cmphex(qtest_readl(qts, REG(id, ch, PERM1)), ==, p1);
    g_assert_cmphex(qtest_readl(qts, REG(id, ch, PERM2)), ==, p2);
}

/*
 * The MCU NAVSS channels the resource manager owns. 6244 (UDMAP0: tchan i
 * channel i, rchan i channel 48 + i) and 6208 (INTA0: VINT i channel i,
 * the GCNTRTI group channels 256-511) after boot: a channel a host is
 * assigned in the RM board configuration holds that host's Priv-ID with
 * read, write and debug in the host's contexts, one no host is assigned
 * the TISCI boot table's entry (6244 "tifs,r"; an unassigned VINT TIFS's
 * slot alone). No TISCI host owns them: SET and GET are NAKed. An A72 at
 * EL1 non-secure reaches the TCHANRT page of its tchan 2, not tchan 5's.
 */
static void test_rm_owned(void)
{
    static const uint32_t p_b[3] = { 0xc3ffff, 0xc3ffff, 0xc3ffff };
    QTestState *qts = qtest_init("-machine j784s4-evm");

    /* 6244 tchans: MCU R5F (hosts 3, 5), A72_2 (12), main R5F (35), all */
    check_ch(qts, 6244, 0, 0x600b0b, 0, 0);
    check_ch(qts, 6244, 1, 0x600b0b, 0, 0);
    check_ch(qts, 6244, 2, 0x010b00, 0, 0);
    check_ch(qts, 6244, 4, 0x010b00, 0, 0);
    check_ch(qts, 6244, 5, 0xca2222, 0, 0);
    check_ch(qts, 6244, 9, 0xd4bb00, 0, 0);
    check_ch(qts, 6244, 15, 0x600b0b, 0, 0);
    check_ch(qts, 6244, 17, 0x010b00, 0, 0);
    check_ch(qts, 6244, 43, 0x610b0b, 0, 0);
    check_ch(qts, 6244, 45, 0xc3bbbb, 0, 0);
    check_ch(qts, 6244, 47, 0xca2222, 0, 0);
    /* 6244 rchans */
    check_ch(qts, 6244, 48, 0x600b0b, 0, 0);
    check_ch(qts, 6244, 50, 0x010b00, 0, 0);
    check_ch(qts, 6244, 53, 0xca2222, 0, 0);
    check_ch(qts, 6244, 57, 0xd4bb00, 0, 0);
    check_ch(qts, 6244, 95, 0xca2222, 0, 0);
    /* channels have no address words */
    g_assert_cmphex(qtest_readl(qts, REG(6244, 2, END_L)), ==, 0);

    /* 6208 VINTs: none, A72_2 (22-53), MCU R5F (54-121), all (122-255) */
    check_ch(qts, 6208, 0, 0xcabbbb, 0xc30000, 0xc30000);
    check_ch(qts, 6208, 21, 0xcabbbb, 0xc30000, 0xc30000);
    check_ch(qts, 6208, 22, 0x010b00, 0, 0);
    check_ch(qts, 6208, 53, 0x010b00, 0, 0);
    check_ch(qts, 6208, 54, 0x600b0b, 0, 0);
    check_ch(qts, 6208, 118, 0x610b0b, 0, 0);
    check_ch(qts, 6208, 122, 0xc3bbbb, 0, 0);
    check_ch(qts, 6208, 255, 0xc3bbbb, 0, 0);
    /* 6208 GCNTRTI group: TISCI's "tifs,rwcd" */
    check_ch(qts, 6208, 256, 0xcaffff, 0, 0);
    check_ch(qts, 6208, 511, 0xcaffff, 0, 0);

    /* the RM's, no host's: also not of the host the channel is granted to */
    g_assert_false(fwl_get(qts, &ch_linux, 6244, 2, NULL));
    g_assert_false(fwl_set(qts, &ch_linux, 6244, 2, CTRL_ENABLE_ON, p_b,
                           0, 0));
    g_assert_false(fwl_set(qts, &ch_tfa, 6244, 5, CTRL_ENABLE_ON, p_b, 0, 0));
    g_assert_false(fwl_get(qts, &ch_linux, 6208, 22, NULL));
    g_assert_false(fwl_set(qts, &ch_linux, 6208, 22, 0, p_b, 0, 0));
    g_assert_false(fwl_set(qts, &ch_linux, 6208, 300, 0, p_b, 0, 0));
    check_ch(qts, 6244, 2, 0x010b00, 0, 0);
    check_ch(qts, 6244, 5, 0xca2222, 0, 0);
    check_ch(qts, 6208, 22, 0x010b00, 0, 0);
    check_ch(qts, 6208, 300, 0xcaffff, 0, 0);

    /* MCU UDMAP0 TCHANRT 0x2AA00000: Linux's tchan 2, TIFS's tchan 5 */
    who(qts, 1, false, false);
    qtest_readl(qts, 0x2aa00000ULL + 2 * 0x1000);
    g_assert_cmpuint(blocked(qts), ==, 0);
    qtest_readl(qts, 0x2aa00000ULL + 5 * 0x1000);
    g_assert_cmpuint(blocked(qts), ==, 1);
    qtest_quit(qts);
}

/*
 * The MCU NAVSS DMSC_ISC endpoints (PROXY0.DST 0x45818000, SEC_PROXY0.DST
 * +0x400, RINGACC0.DST +0x800) lie in the DMSC's private space, firewall
 * 639 region 6 (0x45800000-0x458FFFFF, "tifs,rwcd" alone): TIFS reads and
 * writes them; an A72 access, non-secure or secure, is dropped (a read
 * gives 0), logged in WKUP_SMS0_CBASS_GLB with the address and raised to
 * the DMSC, and leaves the register as TIFS wrote it.
 */
static void test_isc_window(void)
{
    static const uint64_t ep[] = { 0x45818000, 0x45818400, 0x45818800 };
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint64_t n = 0;

    who(qts, 202, true, false);
    g_assert_cmphex(qtest_readl(qts, REG(639, 6, CONTROL)), ==, 0x20a);
    g_assert_cmphex(qtest_readl(qts, REG(639, 6, PERM0)), ==, 0xcabbbb);
    g_assert_cmphex(qtest_readl(qts, REG(639, 6, PERM1)), ==, 0xcabbbb);
    g_assert_cmphex(qtest_readl(qts, REG(639, 6, START_L)), ==, 0x45800000);
    g_assert_cmphex(qtest_readl(qts, REG(639, 6, END_L)), ==, 0x458fffff);
    for (int e = 0; e < ARRAY_SIZE(ep); e++) {
        g_test_message("ISC endpoint 0x%" PRIx64, ep[e]);
        /* TIFS: CONTROL's reset (the endpoint's Priv-ID), then a value */
        who(qts, 202, true, false);
        g_assert_cmphex(qtest_readl(qts, ep[e]), ==, (0x50u + e) << 8);
        qtest_writel(qts, ep[e], 0x0a0a5a0a);
        g_assert_cmphex(qtest_readl(qts, ep[e]), ==, 0x0a0a5a0a);
        g_assert_cmpuint(blocked(qts), ==, n);

        /* the A72 at EL1 non-secure: PRIV_ID 1, PRIV, READ */
        who(qts, 1, false, false);
        g_assert_cmphex(qtest_readl(qts, ep[e]), ==, 0);
        g_assert_cmpuint(blocked(qts), ==, ++n);
        g_assert_cmphex(qtest_readl(qts, GLB_SMS + HEADER0), ==,
                        1u << 24 | 639u << 8);
        g_assert_cmphex(qtest_readl(qts, GLB_SMS + HEADER1), ==, 3u << 16);
        g_assert_cmphex(qtest_readl(qts, GLB_SMS + DATA0), ==,
                        (uint32_t)ep[e]);
        g_assert_cmphex(qtest_readl(qts, GLB_SMS + DATA2), ==, 0x1201);
        g_assert_cmphex(qtest_readl(qts, GLB_SMS + PEND_SET), ==, 1);
        qtest_readl(qts, GLB_SMS + DATA3);
        /* its write: WRITE */
        qtest_writel(qts, ep[e], 0);
        g_assert_cmpuint(blocked(qts), ==, ++n);
        g_assert_cmphex(qtest_readl(qts, GLB_SMS + DATA0), ==,
                        (uint32_t)ep[e]);
        g_assert_cmphex(qtest_readl(qts, GLB_SMS + DATA2), ==, 0x2201);
        qtest_readl(qts, GLB_SMS + DATA3);
        /* the A72 secure (TF-A, OP-TEE): not TIFS either */
        who(qts, 1, true, false);
        qtest_writel(qts, ep[e] + 0x10, 0x12345000);
        g_assert_cmpuint(blocked(qts), ==, ++n);
        qtest_readl(qts, GLB_SMS + DATA3);

        who(qts, 202, true, false);
        g_assert_cmphex(qtest_readl(qts, ep[e]), ==, 0x0a0a5a0a);
        g_assert_cmphex(qtest_readl(qts, ep[e] + 0x10), ==, 0);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-fwl-tisci/set-locked", test_set_locked);
    qtest_add_func("/j784s4-fwl-tisci/rm-owned", test_rm_owned);
    qtest_add_func("/j784s4-fwl-tisci/owners", test_owners);
    qtest_add_func("/j784s4-fwl-tisci/isc-window", test_isc_window);
    return g_test_run();
}
