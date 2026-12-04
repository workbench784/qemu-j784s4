/*
 * Behaviour cases of TRM 12.2.2 (TRM SPRUJ52E
 * 12.2.2, CPSW0 = CPSW_9G) whose rows were "todo: qtest (modelled)":
 * the ALE's multicast overlap, mirroring and trunk rules and the
 * transmit statistics of a port whose MAC is off, shown on CPSW9G
 * (0x0C000000) with frames through socket netdevs on its ports, with
 * the switching harness of tests/qtest/indep/cpsw-indep-sw.h.
 *
 *   mcast-overlap   C115 (12.2.2.3.6.1.10.1)
 *   mirror-once     C149 (12.2.2.3.6.1.14)
 *   mirror-vlan     C150 (12.2.2.3.6.1.14)
 *   trunk-members   C159, C160 (12.2.2.3.6.1.15)
 *   tx-mac-off      C560 (12.2.2.3.6.19.9)
 *   ttl-check       C46 (12.2.2.3.6.1.7.1)
 *   ipv6-pair       C108, C109 (12.2.2.3.6.1.9.13)
 *
 * Unlike the indep tests these cases assert: a disagreement fails.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "indep/cpsw-indep-sw.h"

#define PORTCTL_TRUNKEN     (1u << 10)  /* sheet 71 ALE PORTCTL */
#define PORTCTL_TRUNKNUM(n) ((n) << 8)
#define ALECTL_MIRROR_SEN   (1u << 10)  /* sheet 71 ALE_CONTROL */
#define ALECTL_MIRROR_TOP(p) ((uint32_t)(p) << 16)
#define CTRL2_TRK_BASE(n)   ((n) << 16) /* sheet 71 ALE_CTRL2 */
#define EGRESS_TTL_CHECK    (1u << 20)  /* sheet 71 ALE_EGRESSOP */
#define POL_PORT_MEN        (1u << 31)  /* sheet 71 POLICECFG0 */
#define POL_PORT_NUM(p)     ((uint32_t)(p) << 25)
#define POL_IPSRC_MEN       (1u << 15)  /* sheet 71 POLICECFG3 */
#define POL_WRITE_ENABLE    (1u << 31)  /* sheet 71 POLICETBLCTL */
#define HSTAT_HIT           (1u << 31)  /* sheet 71 POLICEHSTAT */
#define ET_VLAN_TYPE        (2u << 28)  /* Table 12-150 ENTRY_TYPE 61:60 */
#define ET_IPV6_HI          (1u << 30)  /* bit 62: the IPv6 high entry */

static int count(Sw *sw, int slot)
{
    uint8_t b[2048];
    int n = 0;

    while (sw_recv(sw, slot, b, sizeof(b)) >= 0) {
        n++;
    }
    return n;
}

/*
 * C115, TRM 12.2.2.3.6.1.10.1: where multicast entries or ranges
 * overlap, the higher ALE index is used.  A range entry (IGNMBITS, Table
 * 12-150 bit 64: stored 01:00:5E:00:00:01 ignores address bits 1:0, so
 * :00-:03) to port 2 and an exact entry for 01:00:5E:00:00:02 to port 3:
 * DA :02 goes where the entry at the higher index sends it, both ways
 * round.
 */
static void test_mcast_overlap(void)
{
    Sw sw;
    uint8_t f[128], a1[6];
    uint8_t rng[6] = { 0x01, 0x00, 0x5e, 0, 0, 0x01 };
    uint8_t one[6] = { 0x01, 0x00, 0x5e, 0, 0, 0x02 };
    uint32_t wr_[3], wo[3];

    sw_start(&sw, CPSW9G_BASE, 0x7 << SLOT_9G(1), NULL);
    sw_setup(&sw, 3, 0);
    ale_mcast(wr_, rng, 0x4, false, 3);
    wr_[2] |= 1;                        /* IGNMBITS */
    ale_mcast(wo, one, 0x8, false, 3);
    mac(a1, 0x02, 1);
    frame(f, one, a1, -1, 0, 0x0800, 60);

    ale_write(&sw, 3, wr_);             /* range low, exact high */
    ale_write(&sw, 9, wo);
    sw_send(&sw, SLOT_9G(1), f, 60);
    g_assert_cmpint(count(&sw, SLOT_9G(2)), ==, 0);
    g_assert_cmpint(count(&sw, SLOT_9G(3)), ==, 1);

    ale_write(&sw, 3, wo);              /* exact low, range high */
    ale_write(&sw, 9, wr_);
    sw_send(&sw, SLOT_9G(1), f, 60);
    g_assert_cmpint(count(&sw, SLOT_9G(2)), ==, 1);
    g_assert_cmpint(count(&sw, SLOT_9G(3)), ==, 0);
    sw_end(&sw);
}

/*
 * C149, TRM 12.2.2.3.6.1.14: a frame that already goes to the mirror
 * port, or comes from it, is not duplicated there.  Source mirroring of
 * ports 1 and 3 (MIRROR_SEN, PORTCTL MIRROR_SP) with MIRROR_TOP port 3:
 * a broadcast from port 1 reaches port 3 once; a broadcast from port 3
 * does not come back to it.
 */
static void test_mirror_once(void)
{
    Sw sw;
    uint8_t f[128], a1[6], a3[6];

    sw_start(&sw, CPSW9G_BASE, 0x7 << SLOT_9G(1), NULL);
    sw_setup(&sw, 3, 0);
    wr(sw.qts, ale(&sw) + ALE_CONTROL, ALE_ENABLE | ALECTL_MIRROR_SEN |
       ALECTL_MIRROR_TOP(3));
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(1), PORTSTATE_FORWARD |
       PORTCTL_MIRROR_SP);
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(3), PORTSTATE_FORWARD |
       PORTCTL_MIRROR_SP);
    mac(a1, 0x02, 1);
    mac(a3, 0x02, 3);

    frame(f, bcast, a1, -1, 0, 0x0806, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    g_assert_cmpint(count(&sw, SLOT_9G(2)), ==, 1);
    g_assert_cmpint(count(&sw, SLOT_9G(3)), ==, 1);

    frame(f, bcast, a3, -1, 0, 0x0806, 60);
    sw_send(&sw, SLOT_9G(3), f, 60);
    g_assert_cmpint(count(&sw, SLOT_9G(1)), ==, 1);
    g_assert_cmpint(count(&sw, SLOT_9G(2)), ==, 1);
    g_assert_cmpint(count(&sw, SLOT_9G(3)), ==, 0);
    sw_end(&sw);
}

/*
 * C150, TRM 12.2.2.3.6.1.14: the mirrored copy may carry the VLAN egress
 * changes of the mirror port.  VLAN aware (CPSW_CONTROL and ALE_CONTROL
 * VLAN_AWARE), VLAN 100 with members 0-2 and FORCE_UNTAGGED_EGRESS for
 * port 3 only (Table 12-155); port 1 source-mirrored to port 3.  A
 * 68-byte frame tagged VID 100 from port 1 leaves port 2 tagged (68
 * bytes) and its copy leaves port 3 untagged (64 bytes).
 */
static void test_mirror_vlan(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6];
    uint32_t w[3];
    int n;

    sw_start(&sw, CPSW9G_BASE, 0x7 << SLOT_9G(1), NULL);
    sw_setup(&sw, 3, ALE_VLAN_AWARE);
    wr(sw.qts, sw.base + NU_OFF + NU_CONTROL, NU_CTL_P0_ENABLE |
       NU_CTL_P0_RX_PAD |
       NU_CTL_VLAN_AWARE);
    ale_vlan(w, 100, 0x7, 0x8, 0x7, 0x7, false);
    ale_write(&sw, 1, w);
    wr(sw.qts, ale(&sw) + ALE_CONTROL, ALE_ENABLE | ALE_VLAN_AWARE |
       ALECTL_MIRROR_SEN | ALECTL_MIRROR_TOP(3));
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(1), PORTSTATE_FORWARD |
       PORTCTL_MIRROR_SP);
    mac(a1, 0x02, 1);
    frame(f, bcast, a1, 100, 0, 0x0806, 68);
    sw_send(&sw, SLOT_9G(1), f, 68);

    n = sw_recv(&sw, SLOT_9G(2), b, sizeof(b));
    g_assert_cmpint(n, ==, 68);
    g_assert_cmphex(lduw_be_p(b + 12), ==, 0x8100);
    g_assert_cmphex(lduw_be_p(b + 14) & 0xfff, ==, 100);

    n = sw_recv(&sw, SLOT_9G(3), b, sizeof(b));
    g_assert_cmpint(n, ==, 64);
    g_assert_cmphex(lduw_be_p(b + 12), ==, 0x0806);
    g_assert_cmpint(count(&sw, SLOT_9G(3)), ==, 0);
    sw_end(&sw);
}

/*
 * C159 / C160, TRM 12.2.2.3.6.1.15: removing a port from a trunk group
 * spreads the traffic over the ports left, and a trunk may have one
 * port.  Trunk 0 = ports 2 and 3, hashes off, TRK_BASE 1 (ALE_CTRL2):
 * a broadcast from port 1 takes the second link (port 3) only.  With
 * port 3 out of the trunk (TRUNKEN clear) trunk 0 is port 2 alone and
 * carries the broadcast, and port 3, now a port of its own, gets its
 * flooded copy too.
 */
static void test_trunk_members(void)
{
    Sw sw;
    uint8_t f[128], a1[6];

    sw_start(&sw, CPSW9G_BASE, 0x7 << SLOT_9G(1), NULL);
    sw_setup(&sw, 3, 0);
    for (int p = 2; p <= 3; p++) {
        wr(sw.qts, ale(&sw) + ALE_PORTCTL(p), PORTSTATE_FORWARD |
           PORTCTL_TRUNKEN | PORTCTL_TRUNKNUM(0));
    }
    wr(sw.qts, ale(&sw) + ALE_CTRL2, CTRL2_TRK_BASE(1));
    mac(a1, 0x02, 1);
    frame(f, bcast, a1, -1, 0, 0x0806, 60);

    sw_send(&sw, SLOT_9G(1), f, 60);
    g_assert_cmpint(count(&sw, SLOT_9G(2)), ==, 0);
    g_assert_cmpint(count(&sw, SLOT_9G(3)), ==, 1);

    wr(sw.qts, ale(&sw) + ALE_PORTCTL(3), PORTSTATE_FORWARD);
    sw_send(&sw, SLOT_9G(1), f, 60);
    g_assert_cmpint(count(&sw, SLOT_9G(2)), ==, 1);
    g_assert_cmpint(count(&sw, SLOT_9G(3)), ==, 1);
    sw_end(&sw);
}

/*
 * C560, TRM 12.2.2.3.6.19.9: frames purged because the MAC is disabled
 * are not counted in the transmit statistics.  Port 2's MAC off
 * (MAC_CONTROL GMII_EN clear): a broadcast from port 1 leaves port 3
 * and is counted there (TXGOOD, TXBCAST); port 2 sends nothing and its
 * transmit counts stay 0.
 */
static void test_tx_mac_off(void)
{
    Sw sw;
    uint8_t f[128], a1[6];

    sw_start(&sw, CPSW9G_BASE, 0x7 << SLOT_9G(1), NULL);
    sw_setup(&sw, 3, 0);
    wr(sw.qts, sw.base + PN_OFF(2) + PN_MAC_CONTROL,
       MACCTL_FULLDUPLEX | MACCTL_GIG);
    mac(a1, 0x02, 1);
    frame(f, bcast, a1, -1, 0, 0x0806, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);

    g_assert_cmpint(count(&sw, SLOT_9G(3)), ==, 1);
    g_assert_cmpuint(pstat(&sw, 3, ST_TXGOOD), ==, 1);
    g_assert_cmpuint(pstat(&sw, 3, ST_TXBCAST), ==, 1);
    g_assert_cmpint(count(&sw, SLOT_9G(2)), ==, 0);
    g_assert_cmpuint(pstat(&sw, 2, ST_TXGOOD), ==, 0);
    g_assert_cmpuint(pstat(&sw, 2, ST_TXBCAST), ==, 0);
    g_assert_cmpuint(pstat(&sw, 2, ST_TXOCTETS), ==, 0);
    sw_end(&sw);
}

/* Classifier @idx with POLICECFG0-7 @cfg and EGRESSOP @eop. */
static void pol_write(Sw *sw, int idx, const uint32_t cfg[8], uint32_t eop)
{
    for (int i = 0; i < 8; i++) {
        wr(sw->qts, ale(sw) + ALE_POLICECFG(i), cfg[i]);
    }
    wr(sw->qts, ale(sw) + ALE_EGRESSOP, eop);
    wr(sw->qts, ale(sw) + ALE_POLICETBLCTL, POL_WRITE_ENABLE | idx);
}

static bool pol_hit(Sw *sw, int idx)
{
    wr(sw->qts, ale(sw) + ALE_POLICETESTCTL, idx);
    return rd(sw->qts, ale(sw) + ALE_POLICEHSTAT) & HSTAT_HIT;
}

/* A @len-byte IPv4/UDP frame with time to live @ttl. */
static void ip4f(uint8_t *f, const uint8_t *da, const uint8_t *sa,
                 unsigned ttl, size_t len)
{
    frame(f, da, sa, -1, 0, 0x0800, len);
    memset(f + 14, 0, len - 14);
    f[14] = 0x45;
    stw_be_p(f + 16, len - 14);
    f[22] = ttl;
    f[23] = 17;
    stl_be_p(f + 26, 0x0a000001);
    stl_be_p(f + 30, 0x0a000002);
}

/* A @len-byte IPv6/UDP frame from @src (16 bytes) with hop limit @hl. */
static void ip6f(uint8_t *f, const uint8_t *da, const uint8_t *sa,
                 const uint8_t *src, unsigned hl, size_t len)
{
    frame(f, da, sa, -1, 0, 0x86dd, len);
    memset(f + 14, 0, len - 14);
    f[14] = 0x60;
    stw_be_p(f + 18, len - 54);
    f[20] = 17;
    f[21] = hl;
    memcpy(f + 22, src, 16);
    f[38] = 0x20; f[39] = 0x01; f[53] = 2;      /* dst 2001::2 */
}

/*
 * C46, TRM 12.2.2.3.6.1.7.1: with an egress operation's TTL check on, a
 * frame whose time to live is 0 or 1 gets no egress opcode and goes on
 * as if the route were not set up.  Classifier 0 matches port 1
 * (POLICECFG0 PORT_MEN, PORT_NUM 1); its EGRESSOP has TTL_CHECK,
 * DEST_PORTS port 3 and EGRESS_OP FFh (SA and DA swapped).  An unknown-unicast IPv4 frame from port
 * 1 with TTL 2 is routed to port 3 only; with TTL 1 or 0 it is flooded
 * to ports 2 and 3 as without the classifier; an IPv6 frame with hop
 * limit 1 likewise, with 64 routed.
 */
static void test_ttl_check(void)
{
    Sw sw;
    uint8_t f[128], a1[6], x[6], s6[16] = { 0x20, 0x01, [15] = 1 };
    uint32_t cfg[8] = { POL_PORT_MEN | POL_PORT_NUM(1) };

    sw_start(&sw, CPSW9G_BASE, 0x7 << SLOT_9G(1), NULL);
    sw_setup(&sw, 3, 0);
    pol_write(&sw, 0, cfg, (0xffu << 24) | EGRESS_TTL_CHECK | (1u << 3));
    mac(a1, 0x02, 1);
    mac(x, 0x02, 0x41);

    ip4f(f, x, a1, 2, 64);
    sw_send(&sw, SLOT_9G(1), f, 64);
    g_assert_cmpint(count(&sw, SLOT_9G(2)), ==, 0);
    g_assert_cmpint(count(&sw, SLOT_9G(3)), ==, 1);
    for (unsigned ttl = 0; ttl < 2; ttl++) {
        ip4f(f, x, a1, ttl, 64);
        sw_send(&sw, SLOT_9G(1), f, 64);
        g_assert_cmpint(count(&sw, SLOT_9G(2)), ==, 1);
        g_assert_cmpint(count(&sw, SLOT_9G(3)), ==, 1);
    }
    ip6f(f, x, a1, s6, 64, 80);
    sw_send(&sw, SLOT_9G(1), f, 80);
    g_assert_cmpint(count(&sw, SLOT_9G(2)), ==, 0);
    g_assert_cmpint(count(&sw, SLOT_9G(3)), ==, 1);
    ip6f(f, x, a1, s6, 1, 80);
    sw_send(&sw, SLOT_9G(1), f, 80);
    g_assert_cmpint(count(&sw, SLOT_9G(2)), ==, 1);
    g_assert_cmpint(count(&sw, SLOT_9G(3)), ==, 1);
    sw_end(&sw);
}

/*
 * C108, C109, TRM 12.2.2.3.6.1.9.13 (Tables 12-159, 12-160): an IPv6
 * address takes two entries, the low one at an index with bit 6 clear
 * and the high one at that index + 40h (bit 6 set, entry bit 62 set).
 * Source 2001:db8::1: the low entry at 105h holds address bits 59:0 in
 * its 59:0 (67:60, zero here, in 70:63), the high entry at 145h bits
 * 127:68 in its 59:0.  Classifier 1 (POLICECFG3 IPSRC_MEN, index 105h)
 * is hit by an IPv6 frame from 2001:db8::1, not by one from
 * 2001:db8::2; not with the high entry's bit 62 clear, nor with the
 * high half at 125h instead of 145h.
 */
static void test_ipv6_pair(void)
{
    Sw sw;
    uint8_t f[128], a1[6], x[6];
    uint8_t s1[16] = { 0x20, 0x01, 0x0d, 0xb8, [15] = 1 };
    uint8_t s2[16] = { 0x20, 0x01, 0x0d, 0xb8, [15] = 2 };
    uint32_t lo[3] = { 1, ET_VLAN_TYPE, 0 };
    uint32_t hi[3] = { 0x80000000, ET_VLAN_TYPE | ET_IPV6_HI | 0x020010db, 0 };
    uint32_t hi_nb[3] = { hi[0], hi[1] & ~ET_IPV6_HI, 0 };
    uint32_t none[3] = { 0, 0, 0 };
    uint32_t cfg[8] = { 0, 0, 0, POL_IPSRC_MEN | 0x105 };

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    ale_write(&sw, 0x105, lo);
    ale_write(&sw, 0x145, hi);
    pol_write(&sw, 1, cfg, 0);
    mac(a1, 0x02, 1);
    mac(x, 0x02, 0x41);

    wr(sw.qts, ale(&sw) + ALE_POLICETESTCTL, 1u << 31);   /* clear all */
    ip6f(f, x, a1, s2, 64, 80);
    sw_send(&sw, SLOT_9G(1), f, 80);
    sw_drain(&sw);
    g_assert_false(pol_hit(&sw, 1));
    ip6f(f, x, a1, s1, 64, 80);
    sw_send(&sw, SLOT_9G(1), f, 80);
    sw_drain(&sw);
    g_assert_true(pol_hit(&sw, 1));

    ale_write(&sw, 0x145, hi_nb);                         /* bit 62 clear */
    wr(sw.qts, ale(&sw) + ALE_POLICETESTCTL, 1u << 31);
    sw_send(&sw, SLOT_9G(1), f, 80);
    sw_drain(&sw);
    g_assert_false(pol_hit(&sw, 1));

    ale_write(&sw, 0x145, none);                          /* high at 125h */
    ale_write(&sw, 0x125, hi);
    wr(sw.qts, ale(&sw) + ALE_POLICETESTCTL, 1u << 31);
    sw_send(&sw, SLOT_9G(1), f, 80);
    sw_drain(&sw);
    g_assert_false(pol_hit(&sw, 1));
    sw_end(&sw);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-trm-12.2.2-cpsw0/mcast-overlap",
                   test_mcast_overlap);
    qtest_add_func("/j784s4-trm-12.2.2-cpsw0/mirror-once",
                   test_mirror_once);
    qtest_add_func("/j784s4-trm-12.2.2-cpsw0/mirror-vlan",
                   test_mirror_vlan);
    qtest_add_func("/j784s4-trm-12.2.2-cpsw0/trunk-members",
                   test_trunk_members);
    qtest_add_func("/j784s4-trm-12.2.2-cpsw0/tx-mac-off",
                   test_tx_mac_off);
    qtest_add_func("/j784s4-trm-12.2.2-cpsw0/ttl-check", test_ttl_check);
    qtest_add_func("/j784s4-trm-12.2.2-cpsw0/ipv6-pair", test_ipv6_pair);
    return g_test_run();
}
