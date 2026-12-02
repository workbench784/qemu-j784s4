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
    return g_test_run();
}
