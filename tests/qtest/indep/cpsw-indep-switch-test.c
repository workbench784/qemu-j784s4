/*
 * Independent Ethernet tests, part 2: the ALE table, packet
 * switching between CPSW_9G Ethernet ports, VLANs, port states, address
 * learning and ageing, statistics, CPTS receive events, mirroring, OAM
 * loopback, policer hit status, and the 2-port switches' receive
 * statistics.  Frames enter and leave through socket netdevs on the
 * ports (-nic order: MCU_CPSW0, CPSW1, then CPSW9G ports 1-8).
 *
 * From TI's documents only (cpsw-indep-common.h lists them); each case
 * names its TRM SPRUJ52E section.  Disagreements TI's drivers confirm
 * are kept as g_test_incomplete("model: ...").
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "cpsw-indep-sw.h"

/* ------------------------------------------------------------------ */

/*
 * 12.2.2.3.6.1.9: table entries written through TBLW0-2 and TBLCTL
 * (TABLEWR, TABLEIDX) read back; CLEAR_TABLE writes all entries to zero
 * and self-clears; ALE_STATUS gives the size (KLUENTRIES 1 = 1024 on
 * the 9G, sheet 71; 64 entries on the 2-port switch, 12.2.1.1.1).
 */
static void ale_table_case(uint64_t base, int entries, uint32_t w2mask)
{
    Sw sw;
    uint32_t w[3], r[3];

    sw_start(&sw, base, 0, NULL);
    for (int i = 0; i < entries; i += entries / 8) {
        /* VLAN/unicast address entries (type 3, VLAN_ID = i): no
         * reserved bit set (12.2.2.3.6.1.9 "reserved bits written 0"). */
        w[0] = 0x9abcdef0 ^ i;
        w[1] = 0x30000000 | ((i & 0xfff) << 16) | 0x1234;
        w[2] = 0x5 & w2mask;
        ale_write(&sw, i, w);
    }
    for (int i = 0; i < entries; i += entries / 8) {
        ale_read(&sw, i, r);
        EXPECT(&sw, r[0] == (0x9abcdef0 ^ i) &&
               r[1] == (0x30000000 | ((i & 0xfff) << 16) | 0x1234) &&
               r[2] == (0x5 & w2mask),
               "model: 12.2.2.3.6.1.9 entry %d reads %08x %08x %08x", i,
               r[0], r[1], r[2]);
    }
    w[0] = 1; w[1] = 0x10000002; w[2] = 0;
    ale_write(&sw, entries - 1, w);
    ale_read(&sw, entries - 1, r);
    EXPECT(&sw, r[0] == 1 && r[1] == 0x10000002,
           "model: last ALE entry %d does not hold a write", entries - 1);
    wr(sw.qts, ale(&sw) + ALE_CONTROL, ALE_CLEAR_TABLE);
    tick(sw.qts, 100000);
    EXPECT(&sw, !(rd(sw.qts, ale(&sw) + ALE_CONTROL) & ALE_CLEAR_TABLE),
           "model: CLEAR_TABLE does not self-clear");
    for (int i = 0; i < entries; i += entries / 8) {
        ale_read(&sw, i, r);
        EXPECT(&sw, !r[0] && !r[1] && !r[2],
               "model: CLEAR_TABLE leaves entry %d", i);
    }
    sw_end(&sw);
}

static void test_ale_table_9g(void)
{
    ale_table_case(CPSW9G_BASE, 1024, 0x7ff);
}

static void test_ale_table_mcu(void)
{
    ale_table_case(MCU_CPSW0_BASE, 64, 0x7f);
}

static void test_ale_table_cpsw1(void)
{
    ale_table_case(CPSW1_BASE, 64, 0x7f);
}

/*
 * 12.2.2.3.6.1.17 (VLAN unaware, simple switch rules): a frame with an
 * unknown unicast DA from port 1 goes to every other forwarding port and
 * not back to port 1; 12.2.2.3.6.1.9 / Table 12-147: its SA is learned
 * as an address entry on port 1, AGEABLE 1, TOUCH 1, BLOCK 0, SECURE 0;
 * 12.2.2.3.6.19: RXGOOD on port 1, TXGOOD on the others.
 */
static void test_flood_learn(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6], a9[6];
    uint32_t w[3];
    int idx;

    sw_start(&sw, CPSW9G_BASE, 0xf << SLOT_9G(1), NULL);
    sw_setup(&sw, 4, 0);
    mac(a1, 0x02, 1);
    mac(a9, 0x02, 9);
    frame(f, a9, a1, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    for (int p = 2; p <= 4; p++) {
        int n = sw_recv(&sw, SLOT_9G(p), b, sizeof(b));
        EXPECT(&sw, n >= 60, "model: 12.2.2.3.6.1.17 unknown unicast floods "
               "to port %d, nothing arrives", p);
        g_assert_cmpmem(b, 60, f, 60);
    }
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(1), b, sizeof(b)) < 0,
           "model: egress process clears the receive port, frame echoed");
    EXPECT(&sw, pstat(&sw, 1, ST_RXGOOD) == 1 && pstat(&sw, 2, ST_TXGOOD) == 1,
           "model: 12.2.2.3.6.19 RXGOOD p1 %u TXGOOD p2 %u, want 1 1",
           pstat(&sw, 1, ST_RXGOOD), pstat(&sw, 2, ST_TXGOOD));
    idx = ale_find(&sw, a1, w);
    EXPECT(&sw, idx >= 0, "model: Table 12-147 SA of a received frame is "
           "learned, not in the table");
    EXPECT(&sw, ((w[2] >> 2) & 0xf) == 1 && (w[1] >> 30) == 3 &&
           !(w[2] & 3), "model: Table 12-147 learned entry port 1 ageable "
           "touched, reads %08x %08x %08x", w[0], w[1], w[2]);
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.1.17.2/17.3: a known unicast DA goes only to its port;
 * 12.2.2.3.6.1.17.4: a learned SA seen on another port is updated to it.
 */
static void test_known_unicast_move(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6], a2[6];
    uint32_t w[3];

    sw_start(&sw, CPSW9G_BASE, 0xf << SLOT_9G(1), NULL);
    sw_setup(&sw, 4, 0);
    mac(a1, 0x02, 1);
    mac(a2, 0x02, 2);
    frame(f, a2, a1, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);            /* learns a1 on port 1 */
    sw_drain(&sw);
    frame(f, a1, a2, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(2), f, 60);            /* to a1: port 1 only */
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(1), b, sizeof(b)) == 60,
           "model: known unicast DA forwarded to its port, nothing on 1");
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(3), b, sizeof(b)) < 0 &&
           sw_recv(&sw, SLOT_9G(4), b, sizeof(b)) < 0,
           "model: 12.2.2.3.6.1.17.2 known unicast goes to one port only");
    /* a1 now sends from port 3: entry moves to port 3. */
    frame(f, a2, a1, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(3), f, 60);
    sw_drain(&sw);
    EXPECT(&sw, ale_find(&sw, a1, w) >= 0 && ((w[2] >> 2) & 0xf) == 3,
           "model: 12.2.2.3.6.1.17.4.1 address seen on another port is "
           "updated, port reads %u", (w[2] >> 2) & 0xf);
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.1.17.1-17.4: port states.  Blocked: received frames are not
 * forwarded nor learned, nothing is sent to it; learning: SA learned, no
 * forwarding; disabled: discarded.
 */
static void test_port_states(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a2[6], a9[6];
    uint32_t w[3];

    sw_start(&sw, CPSW9G_BASE, 0x7 << SLOT_9G(1), NULL);
    sw_setup(&sw, 3, 0);
    mac(a2, 0x02, 2);
    mac(a9, 0x02, 9);
    frame(f, a9, a2, -1, 0, 0x0800, 60);
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(2), PORTSTATE_BLOCKED);
    sw_send(&sw, SLOT_9G(2), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(1), b, sizeof(b)) < 0,
           "model: blocked port's frame forwarded");
    EXPECT(&sw, ale_find(&sw, a2, w) < 0, "model: blocked port learned");
    frame(f, a9, a9 /* any */, -1, 0, 0x0800, 60);
    f[6] = 0x02; f[11] = 0x01;
    sw_send(&sw, SLOT_9G(1), f, 60);            /* flood: not to port 2 */
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: frame sent to a blocked port");
    sw_drain(&sw);
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(2), PORTSTATE_LEARN);
    frame(f, a9, a2, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(2), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(1), b, sizeof(b)) < 0,
           "model: learning-state port's frame forwarded");
    EXPECT(&sw, ale_find(&sw, a2, w) >= 0,
           "model: 12.2.2.3.6.1.17.4.1 learning state learns, not found");
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(2), PORTSTATE_DISABLED);
    sw_send(&sw, SLOT_9G(2), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(1), b, sizeof(b)) < 0 &&
           sw_recv(&sw, SLOT_9G(3), b, sizeof(b)) < 0,
           "model: disabled port's frame forwarded");
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.1.9.4: BLOCK drops frames with a matching SA or DA;
 * SECURE drops a frame whose SA is locked to another port (and the
 * statistics ALE_BLOCK_DROP / ALE_SECURE_DROP count them, 12.2.2.3.6.1.4).
 */
static void test_block_secure(void)
{
    Sw sw;
    uint8_t f[128], b[2048], ax[6], ay[6], a9[6], az[6], aw[6];
    uint32_t w[3];

    sw_start(&sw, CPSW9G_BASE, 0x7 << SLOT_9G(1), NULL);
    sw_setup(&sw, 3, 0);
    mac(ax, 0x02, 0x0a);
    mac(ay, 0x02, 0x0b);
    mac(a9, 0x02, 9);
    mac(az, 0x02, 0x0c);
    mac(aw, 0x02, 0x0d);
    ale_ucast(w, ax, 0, 2, true, false, false, false);
    ale_write(&sw, 10, w);
    frame(f, a9, ax, -1, 0, 0x0800, 60);         /* SA blocked */
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: 12.2.2.3.6.1.9.4 blocked SA forwarded");
    frame(f, ax, a9, -1, 0, 0x0800, 60);         /* DA blocked */
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: 12.2.2.3.6.1.9.4 blocked DA forwarded");
    EXPECT(&sw, pstat(&sw, 1, ST_ALE_BLOCK_DROP) == 2,
           "model: ALE_BLOCK_DROP p1 reads %u, want 2",
           pstat(&sw, 1, ST_ALE_BLOCK_DROP));
    sw_drain(&sw);
    /*
     * The frame above (DA blocked, SA a9, from port 1) is discarded by the
     * ingress process, but its source is learned all the same, so a9 is a
     * known unicast on port 1 from here on.  12.2.2.3.6.1.17.4.1 lists
     * when a source is not learned (directed, port not Learning or
     * Forwarding, ENABLE_AUTH_MODE, packet error, NO_LEARN, the VLAN
     * cases): a discard by BLOCK is not among them, and 12.2.2.3.6.1.9
     * has the DA = SA frame "learned ... dropped"; "aborted" in
     * 12.2.2.3.6.1.17 is the Ethernet port's abort of an error packet.
     * The frames below therefore go to an address not seen before (az):
     * with DA a9 they were never to reach port 3.
     *
     * HW-VERIFY(cpsw): a frame the ALE discards for a BLOCK destination
     * still has its source address learned; TI: 12.2.2.3.6.1.17.4 "applied
     * to each receive packet that is not aborted", with no sentence that
     * says whether an ALE discard is an abort (the reading here: it is
     * not); check: CPSW9G with link partners on ports 1 and 2, a BLOCK
     * unicast entry for X, send DA X / SA Y into port 1, then dump the
     * ALE table (ALE_TBLCTL 0x0C03E020, TBLW2-0 0x0C03E034-3C): an entry
     * for Y on port 1 = learned.
     */
    frame(f, a9, aw, -1, 0, 0x0800, 60);         /* to a9, from port 2 */
    sw_send(&sw, SLOT_9G(2), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(1), b, sizeof(b)) == 60 &&
           sw_recv(&sw, SLOT_9G(3), b, sizeof(b)) < 0,
           "model: 12.2.2.3.6.1.17.4.1 the source of a frame discarded for "
           "a BLOCK destination is not learned (a frame to it is flooded "
           "or lost instead of going to its port alone)");
    sw_drain(&sw);
    ale_ucast(w, ay, 0, 1, false, true, false, false);
    ale_write(&sw, 11, w);
    frame(f, az, ay, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(2), f, 60);             /* SA ay from port 2 */
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(3), b, sizeof(b)) < 0,
           "model: 12.2.2.3.6.1.9.4 secure SA from another port forwarded");
    EXPECT(&sw, pstat(&sw, 2, ST_ALE_SECURE_DROP) == 1,
           "model: ALE_SECURE_DROP p2 reads %u, want 1",
           pstat(&sw, 2, ST_ALE_SECURE_DROP));
    /* HW-VERIFY(cpsw): a frame the ALE drops (destination BLOCK entry, SECURE source violation, DA = SA, empty port mask) still has its source address learned, updated or touched; TI: TRM 12.2.2.3.6.1.17.4 says the learning, updating and touching processes apply to each receive packet that is not aborted and run concurrently with forwarding, and for DA = SA says the address is learned and the packet dropped, without saying whether an ALE drop counts as aborted (the last check of the independent case 9g/switch/block-secure reads it the other way); check: on the EVM's CPSW9G with two link partners and no bridge on it: write a unicast entry for address X with BLOCK through ALE_TBLW2/1/0 (0x0C03E034, 0x0C03E038, 0x0C03E03C) and ALE_TBLCTL (0x0C03E020, bit 31 = write), send a frame with DA X and a new SA Y into port 1, then read the table back (TBLCTL = index, read TBLW0-2) for all 1024 indices: an entry for Y on port 1 means dropped frames learn */
    sw_send(&sw, SLOT_9G(1), f, 60);             /* from its own port */
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(3), b, sizeof(b)) == 60,
           "model: secure SA from its own port dropped");
    sw_end(&sw);
}

/* 12.2.2.3.6.1.9: DA == SA: learned, and the frame dropped (des stat). */
static void test_da_eq_sa(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6];
    uint32_t w[3];

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    mac(a1, 0x02, 1);
    frame(f, a1, a1, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: 12.2.2.3.6.1.9 DA == SA frame forwarded");
    EXPECT(&sw, ale_find(&sw, a1, w) >= 0,
           "model: 12.2.2.3.6.1.9 DA == SA address is learned, not found");
    EXPECT(&sw, pstat(&sw, 1, ST_ALE_DA_EQ_SA_DROP) == 1,
           "model: ALE_DA_EQ_SA_DROP reads %u, want 1",
           pstat(&sw, 1, ST_ALE_DA_EQ_SA_DROP));
    sw_end(&sw);
}

/*
 * Broadcast (12.2.2.3.6.1.17.2): to all other ports, counted in
 * RXBCAST / TXBCAST; a multicast entry's PORT_MASK selects the ports
 * (12.2.2.3.6.1.9.3); an unregistered multicast floods (unaware mode).
 */
static void test_bcast_mcast(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6], mc[6] = { 0x01, 0x00, 0x5e, 1, 2, 3 };
    uint8_t mc2[6] = { 0x01, 0x00, 0x5e, 9, 9, 9 };
    uint32_t w[3];

    sw_start(&sw, CPSW9G_BASE, 0x7 << SLOT_9G(1), NULL);
    sw_setup(&sw, 3, 0);
    mac(a1, 0x02, 1);
    frame(f, bcast, a1, -1, 0, 0x0806, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 60 &&
           sw_recv(&sw, SLOT_9G(3), b, sizeof(b)) == 60,
           "model: broadcast not sent to every other port");
    EXPECT(&sw, pstat(&sw, 1, ST_RXBCAST) == 1 && pstat(&sw, 2, ST_TXBCAST) == 1,
           "model: RXBCAST p1 %u TXBCAST p2 %u, want 1 1",
           pstat(&sw, 1, ST_RXBCAST), pstat(&sw, 2, ST_TXBCAST));
    ale_mcast(w, mc, 1u << 3, false, 3);
    ale_write(&sw, 20, w);
    frame(f, mc, a1, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(3), b, sizeof(b)) == 60,
           "model: 12.2.2.3.6.1.9.3 multicast to its PORT_MASK, none on 3");
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: multicast sent outside its PORT_MASK");
    EXPECT(&sw, pstat(&sw, 1, ST_RXMCAST) == 1 && pstat(&sw, 3, ST_TXMCAST) == 1,
           "model: RXMCAST p1 %u TXMCAST p3 %u", pstat(&sw, 1, ST_RXMCAST),
           pstat(&sw, 3, ST_TXMCAST));
    frame(f, mc2, a1, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 60 &&
           sw_recv(&sw, SLOT_9G(3), b, sizeof(b)) == 60,
           "model: unregistered multicast (unaware) not flooded");
    sw_end(&sw);
}

/* 12.2.2.3.6.1: ENABLE_ALE = 0 drops all packets. */
static void test_ale_disabled(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6];

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    wr(sw.qts, ale(&sw) + ALE_CONTROL, 0);
    mac(a1, 0x02, 1);
    frame(f, bcast, a1, -1, 0, 0x0806, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: 12.2.2.3.6.1 ALE disabled forwards a frame");
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.1.2: bypass sends every Ethernet-port frame to the host
 * only (none to port 2).
 */
static void test_ale_bypass(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6];

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, ALE_BYPASS);
    mac(a1, 0x02, 1);
    frame(f, bcast, a1, -1, 0, 0x0806, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: 12.2.2.3.6.1.2 bypass mode switched a frame to port 2");
    sw_end(&sw);
}

/*
 * ALE_CONTROL ENABLE_AUTH_MODE (sheet 71): no learning, a frame whose SA
 * is not in the table is dropped (ALE_AUTH_DROP); with the SA entered it
 * is forwarded.
 */
static void test_auth_mode(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6];
    uint32_t w[3];

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, ALE_AUTH_MODE);
    mac(a1, 0x02, 1);
    frame(f, bcast, a1, -1, 0, 0x0806, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: auth mode forwards a frame with an unknown SA");
    EXPECT(&sw, ale_find(&sw, a1, w) < 0, "model: auth mode learned an SA");
    EXPECT(&sw, pstat(&sw, 1, ST_ALE_AUTH_DROP) == 1,
           "model: ALE_AUTH_DROP reads %u, want 1",
           pstat(&sw, 1, ST_ALE_AUTH_DROP));
    ale_ucast(w, a1, 0, 1, false, false, false, false);
    ale_write(&sw, 5, w);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 60,
           "model: auth mode drops a frame whose SA is in the table");
    sw_end(&sw);
}

/* PORTCTL NO_LEARN (sheet 71): this port's SAs are not learned. */
static void test_no_learn(void)
{
    Sw sw;
    uint8_t f[128], a1[6], a9[6];
    uint32_t w[3];

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(1), PORTSTATE_FORWARD |
       PORTCTL_NO_LEARN);
    mac(a1, 0x02, 1);
    mac(a9, 0x02, 9);
    frame(f, a9, a1, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    sw_drain(&sw);
    EXPECT(&sw, ale_find(&sw, a1, w) < 0, "model: NO_LEARN port learned");
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.1.12: AGE_OUT_NOW runs the touch check on ageable address
 * entries: a touched entry loses TOUCH, an untouched one is freed; the
 * bit self-clears.  Non-ageable entries stay.
 */
static void test_age_out(void)
{
    Sw sw;
    uint32_t w[3], r[3];
    uint8_t m1[6], m2[6];

    sw_start(&sw, CPSW9G_BASE, 0, NULL);
    sw_setup(&sw, 0, 0);
    mac(m1, 0x02, 0x31);
    mac(m2, 0x02, 0x32);
    ale_ucast(w, m1, 0, 1, false, false, true, true);
    ale_write(&sw, 3, w);
    ale_ucast(w, m2, 0, 1, false, false, false, false);
    ale_write(&sw, 4, w);
    wr(sw.qts, ale(&sw) + ALE_CONTROL, ALE_ENABLE | ALE_AGE_OUT_NOW);
    for (int i = 0; i < 100 && (rd(sw.qts, ale(&sw) + ALE_CONTROL) &
                                ALE_AGE_OUT_NOW); i++) {
        tick(sw.qts, 10000);
    }
    EXPECT(&sw, !(rd(sw.qts, ale(&sw) + ALE_CONTROL) & ALE_AGE_OUT_NOW),
           "model: AGE_OUT_NOW does not clear when done");
    ale_read(&sw, 3, r);
    EXPECT(&sw, addr_type(r) == 1 && (r[1] >> 30) == 1,
           "model: 12.2.2.3.6.1.12 aged touched entry keeps, TOUCH cleared: "
           "reads %08x %08x", r[1], r[2]);
    wr(sw.qts, ale(&sw) + ALE_CONTROL, ALE_ENABLE | ALE_AGE_OUT_NOW);
    tick(sw.qts, 1000000);
    ale_read(&sw, 3, r);
    EXPECT(&sw, addr_type(r) == 0, "model: 12.2.2.3.6.1.12 untouched ageable "
           "entry freed by ageing, type reads %d", addr_type(r));
    ale_read(&sw, 4, r);
    EXPECT(&sw, addr_type(r) == 1, "model: non-ageable entry aged out");
    sw_end(&sw);
}

/*
 * ALE_AGING_CTRL (sheet 71): ALE_AGING_TIMER * 1,000,000 clocks between
 * automatic ageing passes; both prescale disables divide by 1,000,000, so
 * a timer of 1000 ages every 1000 ALE clocks (microseconds at the 320 MHz
 * CPPI_ICLK of Table 12-142).  Two passes free an untouched entry.
 */
static void test_auto_age(void)
{
    Sw sw;
    uint32_t w[3], r[3];
    uint8_t m1[6];

    sw_start(&sw, CPSW9G_BASE, 0, NULL);
    sw_setup(&sw, 0, 0);
    mac(m1, 0x02, 0x41);
    ale_ucast(w, m1, 0, 1, false, false, true, true);
    ale_write(&sw, 7, w);
    wr(sw.qts, ale(&sw) + ALE_AGING_CTRL, (3u << 30) | 1000);
    tick(sw.qts, 10000000);
    ale_read(&sw, 7, r);
    EXPECT(&sw, addr_type(r) == 0, "model: ALE_AGING_TIMER automatic ageing "
           "does not free an ageable entry in 10 ms (type %d)", addr_type(r));
    sw_end(&sw);
}

/*
 * VLAN aware mode (12.2.2.3.6.1.18, 12.2.2.3.6.4.1): with VLAN_AWARE in
 * CPSW_CONTROL and ALE_VLAN_AWARE, a frame of VLAN 100 goes only to the
 * VLAN's members; an untagged frame gets the ingress port's VLAN
 * (PN_PORT_VLAN) inserted on egress, unless FORCE_UNTAGGED_EGRESS for the
 * egress port, which also removes a tag.
 */
static void test_vlan_aware(void)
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
    ale_vlan(w, 100, 0x7, 0, 0x7, 0x7, false);   /* ports 0,1,2 */
    ale_write(&sw, 1, w);
    mac(a1, 0x02, 1);
    frame(f, bcast, a1, 100, 0, 0x0806, 64);
    sw_send(&sw, SLOT_9G(1), f, 64);
    n = sw_recv(&sw, SLOT_9G(2), b, sizeof(b));
    EXPECT(&sw, n == 64 && lduw_be_p(b + 12) == 0x8100 &&
           (lduw_be_p(b + 14) & 0xfff) == 100,
           "model: 12.2.2.3.6.1.17.2 VLAN 100 frame to member port 2 (n=%d)",
           n);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(3), b, sizeof(b)) < 0,
           "model: VLAN 100 frame sent to non-member port 3");
    /* Untagged from port 1, port VLAN 100: tag inserted (12.2.2.3.6.4.1.1) */
    wr(sw.qts, sw.base + PN_OFF(1) + PN_PORT_VLAN, (3 << 13) | 100);
    frame(f, bcast, a1, -1, 0, 0x0806, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    n = sw_recv(&sw, SLOT_9G(2), b, sizeof(b));
    EXPECT(&sw, n == 64 && lduw_be_p(b + 12) == 0x8100 &&
           lduw_be_p(b + 14) == ((3 << 13) | 100) &&
           lduw_be_p(b + 16) == 0x0806,
           "model: 12.2.2.3.6.4.1.1 untagged frame gets the port VLAN "
           "(pri 3, VID 100) on egress (n=%d, %04x %04x)", n,
           lduw_be_p(b + 12), lduw_be_p(b + 14));
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(3), b, sizeof(b)) < 0,
           "model: port-VLAN frame sent to non-member port 3");
    /* Force untagged egress on port 2: tag removed. */
    ale_vlan(w, 100, 0x7, 0x4, 0x7, 0x7, false);
    ale_write(&sw, 1, w);
    frame(f, bcast, a1, 100, 0, 0x0806, 64);
    sw_send(&sw, SLOT_9G(1), f, 64);
    n = sw_recv(&sw, SLOT_9G(2), b, sizeof(b));
    EXPECT(&sw, n == 60 && lduw_be_p(b + 12) == 0x0806,
           "model: 12.2.2.3.6.4.1.3 FORCE_UNTAGGED_EGRESS removes the tag "
           "(n=%d, type %04x)", n, n > 14 ? lduw_be_p(b + 12) : 0);
    sw_end(&sw);
}

/*
 * PORTCTL VID_INGRESS_CHECK (12.2.2.3.6.1.17.1): a frame from a port not
 * a member of its VLAN is dropped (ALE_VID_INGRESS_DROP); DROP_UN_TAGGED
 * drops untagged frames.
 */
static void test_vlan_ingress(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a3[6];
    uint32_t w[3];

    sw_start(&sw, CPSW9G_BASE, 0x7 << SLOT_9G(1), NULL);
    sw_setup(&sw, 3, ALE_VLAN_AWARE);
    wr(sw.qts, sw.base + NU_OFF + NU_CONTROL, NU_CTL_P0_ENABLE |
       NU_CTL_P0_RX_PAD |
       NU_CTL_VLAN_AWARE);
    ale_vlan(w, 100, 0x7, 0, 0x7, 0x7, false);
    ale_write(&sw, 1, w);
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(3), PORTSTATE_FORWARD |
       PORTCTL_VID_INGRESS);
    mac(a3, 0x02, 3);
    frame(f, bcast, a3, 100, 0, 0x0806, 64);
    sw_send(&sw, SLOT_9G(3), f, 64);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(1), b, sizeof(b)) < 0,
           "model: VID ingress check lets a non-member's frame in");
    EXPECT(&sw, pstat(&sw, 3, ST_ALE_VID_INGRESS_DROP) == 1,
           "model: ALE_VID_INGRESS_DROP p3 reads %u, want 1",
           pstat(&sw, 3, ST_ALE_VID_INGRESS_DROP));
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(1), PORTSTATE_FORWARD |
       PORTCTL_DROP_UNTAGGED);
    frame(f, bcast, a3, -1, 0, 0x0806, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: DROP_UN_TAGGED forwards an untagged frame");
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.19: with any STAT_PORT_EN bit set statistics are write-to-
 * decrement (saturating at 0); with all clear, direct; counters roll over
 * from FFFFFFFFh to 0; frame size buckets and octet counts (a 60-byte
 * frame without FCS is 64 octets on the wire).
 */
static void test_stats_counting(void)
{
    Sw sw;
    uint8_t f[256], a1[6];

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    mac(a1, 0x02, 1);
    wr(sw.qts, sw.base + NU_OFF + NU_STAT_PORT_EN, 0);
    wr(sw.qts, sw.base + STAT_OFF(1) + ST_RXGOOD, 0xffffffff);
    EXPECT(&sw, pstat(&sw, 1, ST_RXGOOD) == 0xffffffff,
           "model: direct write with STAT_PORT_EN 0 not stored");
    wr(sw.qts, sw.base + NU_OFF + NU_STAT_PORT_EN, 0x1ff);
    frame(f, bcast, a1, -1, 0, 0x0806, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, pstat(&sw, 1, ST_RXGOOD) == 0,
           "model: RXGOOD rolls over FFFFFFFFh -> 0, reads %x",
           pstat(&sw, 1, ST_RXGOOD));
    EXPECT(&sw, pstat(&sw, 1, ST_OCT64) == 1 && pstat(&sw, 2, ST_OCT64) == 1,
           "model: 64-octet bucket p1 %u p2 %u, want 1 1 (shared rx+tx)",
           pstat(&sw, 1, ST_OCT64), pstat(&sw, 2, ST_OCT64));
    EXPECT(&sw, pstat(&sw, 1, ST_RXOCTETS) == 64,
           "model: RXOCTETS reads %u for a 64-octet frame",
           pstat(&sw, 1, ST_RXOCTETS));
    frame(f, bcast, a1, -1, 0, 0x0806, 100);
    sw_send(&sw, SLOT_9G(1), f, 100);
    EXPECT(&sw, pstat(&sw, 1, ST_OCT65_127) == 1,
           "model: 65-127 bucket reads %u", pstat(&sw, 1, ST_OCT65_127));
    wr(sw.qts, sw.base + STAT_OFF(1) + ST_RXOCTETS, 4);
    EXPECT(&sw, pstat(&sw, 1, ST_RXOCTETS) == 64 + 104 - 4,
           "model: write-to-decrement, reads %u",
           pstat(&sw, 1, ST_RXOCTETS));
    sw_end(&sw);
}

/*
 * PN_RX_MAXLEN (sheet 71) and 12.2.2.3.6.19.1.7: a frame longer than
 * RX_MAXLEN is an oversize frame: counted in RXOVERSIZE, not forwarded.
 */
static void test_rx_maxlen(void)
{
    Sw sw;
    uint8_t f[256], b[2048], a1[6];

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    wr(sw.qts, sw.base + PN_OFF(1) + PN_RX_MAXLEN, 100);
    mac(a1, 0x02, 1);
    frame(f, bcast, a1, -1, 0, 0x0806, 200);
    sw_send(&sw, SLOT_9G(1), f, 200);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: frame over RX_MAXLEN forwarded");
    EXPECT(&sw, pstat(&sw, 1, ST_RXOVERSIZE) == 1,
           "model: RXOVERSIZE reads %u, want 1", pstat(&sw, 1, ST_RXOVERSIZE));
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.18: CMD_IDLE stops the MAC at a frame boundary; frames that
 * arrive after are ignored with no statistics.  12.2.2.3.4: SOFT_IDLE
 * stops FIFO-to-FIFO transfers inside the switch; clearing it resumes.
 */
static void test_cmd_idle_soft_idle(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6];

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    mac(a1, 0x02, 1);
    frame(f, bcast, a1, -1, 0, 0x0806, 60);
    wr(sw.qts, sw.base + PN_OFF(1) + PN_MAC_CONTROL, MACCTL_GMII_EN |
       MACCTL_FULLDUPLEX | MACCTL_GIG | MACCTL_CMD_IDLE);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0 &&
           pstat(&sw, 1, ST_RXGOOD) == 0,
           "model: 12.2.2.3.6.18 CMD_IDLE MAC received a frame (RXGOOD %u)",
           pstat(&sw, 1, ST_RXGOOD));
    wr(sw.qts, sw.base + PN_OFF(1) + PN_MAC_CONTROL, MACCTL_GMII_EN |
       MACCTL_FULLDUPLEX | MACCTL_GIG);
    wr(sw.qts, sw.base + NU_OFF + NU_SOFT_IDLE, 1);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: 12.2.2.3.4 SOFT_IDLE switch transferred a frame");
    wr(sw.qts, sw.base + NU_OFF + NU_SOFT_IDLE, 0);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 60,
           "model: no forwarding after SOFT_IDLE cleared");
    sw_end(&sw);
}

/*
 * 12.2.2.3.7.13.5.1 Annex F: a frame with the TS_LTYPE1 EtherType, a
 * message type enabled in TS_MSG_TYPE_EN and TS_RX_ANNEX_F_EN gives an
 * Ethernet receive event (type 4) with the port, message type and the
 * sequence ID found at TS_SEQ_ID_OFFSET (bytes from the message start,
 * 1Eh = the PTP sequenceId); CPTS_CONTROL TS_RX_NO_EVENT suppresses it.
 */
static void test_cpts_rx_event(void)
{
    Sw sw;
    uint8_t f[128], a1[6], d[6] = { 0x01, 0x1b, 0x19, 0, 0, 0 };
    uint64_t c = CPSW9G_BASE + CPTS_OFF;
    uint32_t e1 = 0;
    bool got = false;

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    wr(sw.qts, c + CPTS_CONTROL, CPTS_EN | CPTS_COMP_POLARITY);
    wr(sw.qts, sw.base + PN_OFF(1) + PN_TS_SEQ_LTYPE, (0x1e << 16) | 0x88f7);
    wr(sw.qts, sw.base + PN_OFF(1) + PN_TS_CTL, (1u << 16) | 1);
    mac(a1, 0x02, 1);
    frame(f, d, a1, -1, 0, 0x88f7, 90);
    f[14] = 0x00;                       /* messageType Sync (Table 12-172) */
    f[15] = 0x02;
    stw_be_p(f + 14 + 30, 0x1234);      /* sequenceId */
    sw_send(&sw, SLOT_9G(1), f, 90);
    for (int i = 0; i < 40; i++) {
        if (rd(sw.qts, c + CPTS_INTSTAT_RAW) & 1) {
            e1 = rd(sw.qts, c + CPTS_EVENT_1);
            wr(sw.qts, c + CPTS_EVENT_POP, 1);
            if (EV1_TYPE(e1) == EV_RX) {
                got = true;
                break;
            }
        }
        tick(sw.qts, 100000);
    }
    EXPECT(&sw, got, "model: 12.2.2.3.7.13.5.1 Annex F receive event, none "
           "(last EVENT_1 %08x)", e1);
    EXPECT(&sw, EV1_PORT(e1) == 1 && EV1_MSGTYPE(e1) == 0 &&
           EV1_SEQID(e1) == 0x1234, "model: receive event fields port %u "
           "msg %u seq %x, want 1 0 1234", EV1_PORT(e1), EV1_MSGTYPE(e1),
           EV1_SEQID(e1));
    wr(sw.qts, c + CPTS_CONTROL, CPTS_EN | CPTS_COMP_POLARITY | (1u << 16));
    sw_send(&sw, SLOT_9G(1), f, 90);
    EXPECT(&sw, !(rd(sw.qts, c + CPTS_INTSTAT_RAW) & 1),
           "model: TS_RX_NO_EVENT still gives a receive event");
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.1.14: source port mirroring (MIRROR_SEN, PORTCTL MIRROR_SP,
 * MIRROR_TOP) copies port 1's received traffic to the mirror port too.
 */
static void test_mirror_source(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6], a2[6];
    uint32_t w[3];

    sw_start(&sw, CPSW9G_BASE, 0x7 << SLOT_9G(1), NULL);
    sw_setup(&sw, 3, 0);
    mac(a1, 0x02, 1);
    mac(a2, 0x02, 2);
    ale_ucast(w, a2, 0, 2, false, false, false, false);
    ale_write(&sw, 2, w);
    wr(sw.qts, ale(&sw) + ALE_CONTROL, ALE_ENABLE | (1u << 10) | (3u << 16));
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(1), PORTSTATE_FORWARD |
       PORTCTL_MIRROR_SP);
    frame(f, a2, a1, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 60,
           "model: mirrored frame not at its destination");
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(3), b, sizeof(b)) == 60,
           "model: 12.2.2.3.6.1.14 source port mirroring, nothing on the "
           "mirror port");
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.1.7.2: a port in OAM loopback (ALE_OAM_LB_CTRL) echoes a
 * received frame back to that port with SA and DA swapped.
 */
static void test_oam_loopback(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6], a2[6];
    int n;

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    wr(sw.qts, ale(&sw) + ALE_OAM_LB_CTRL, 1u << 1);
    mac(a1, 0x02, 1);
    mac(a2, 0x02, 2);
    frame(f, a2, a1, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    n = sw_recv(&sw, SLOT_9G(1), b, sizeof(b));
    EXPECT(&sw, n == 60 && !memcmp(b, a1, 6) && !memcmp(b + 6, a2, 6),
           "model: 12.2.2.3.6.1.7.2 OAM loopback echo with SA/DA swapped "
           "(n=%d)", n);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: OAM loopback frame also switched to port 2");
    {
        /*
         * TRM 12.2.1.2.6.1.7.2: looped traffic is not learned; a
         * supervisory frame is not looped but forwarded as usual; a port
         * in OAM loopback egresses no traffic from other ports.
         */
        uint8_t ms[6] = { 0x01, 0x80, 0xc2, 0, 0, 0x02 };
        uint32_t w[3];

        EXPECT(&sw, ale_find(&sw, a1, w) < 0,
               "model: 12.2.1.2.6.1.7.2 looped-back source address learned");
        ale_mcast(w, ms, 0x4, true, 3);
        ale_write(&sw, 7, w);
        frame(f, ms, a1, -1, 0, 0x0800, 60);
        sw_send(&sw, SLOT_9G(1), f, 60);
        EXPECT(&sw, sw_recv(&sw, SLOT_9G(1), b, sizeof(b)) < 0,
               "model: 12.2.1.2.6.1.7.2 supervisory frame looped back");
        EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 60,
               "model: 12.2.1.2.6.1.7.2 supervisory frame from an OAM "
               "loopback port not forwarded");
        frame(f, bcast, a2, -1, 0, 0x0800, 60);
        sw_send(&sw, SLOT_9G(2), f, 60);
        EXPECT(&sw, sw_recv(&sw, SLOT_9G(1), b, sizeof(b)) < 0,
               "model: 12.2.1.2.6.1.7.2 OAM loopback port egressed a frame "
               "from port 2");
    }
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.1.13 and POLICETBLCTL/POLICETESTCTL/POLICEHSTAT (sheet 71):
 * POLICECFG0-7 written to an entry read back through POLICETBLCTL; a
 * frame matching the entry (port match) sets POL_HIT for it, which
 * POL_CLRALL_HIT clears (self-clearing).
 */
static void test_policer_hit(void)
{
    Sw sw;
    uint8_t f[128], a1[6];

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    wr(sw.qts, ale(&sw) + ALE_POLICECFG(0), (1u << 31) | (1 << 25));
    wr(sw.qts, ale(&sw) + ALE_POLICECFG(7), 0x1234);
    wr(sw.qts, ale(&sw) + ALE_POLICETBLCTL, (1u << 31) | 5);
    wr(sw.qts, ale(&sw) + ALE_POLICECFG(0), 0);
    wr(sw.qts, ale(&sw) + ALE_POLICECFG(7), 0);
    wr(sw.qts, ale(&sw) + ALE_POLICETBLCTL, 5);
    EXPECT(&sw, rd(sw.qts, ale(&sw) + ALE_POLICECFG(0)) ==
           ((1u << 31) | (1 << 25)) &&
           rd(sw.qts, ale(&sw) + ALE_POLICECFG(7)) == 0x1234,
           "model: POLICETBLCTL read of entry 5 gives %08x %08x",
           rd(sw.qts, ale(&sw) + ALE_POLICECFG(0)),
           rd(sw.qts, ale(&sw) + ALE_POLICECFG(7)));
    mac(a1, 0x02, 1);
    frame(f, bcast, a1, -1, 0, 0x0806, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    wr(sw.qts, ale(&sw) + ALE_POLICETESTCTL, 5);
    if (!(rd(sw.qts, ale(&sw) + ALE_POLICEHSTAT) & (1u << 31))) {
        /* Classifier use needs no POLICING_EN (my reading of
         * 12.2.2.3.6.1.13.3); try with it set too before concluding. */
        wr(sw.qts, ale(&sw) + ALE_POLICECONTROL, 1u << 31);
        sw_send(&sw, SLOT_9G(1), f, 60);
        wr(sw.qts, ale(&sw) + ALE_POLICETESTCTL, 5);
    }
    EXPECT(&sw, rd(sw.qts, ale(&sw) + ALE_POLICEHSTAT) & (1u << 31),
           "model: POL_HIT of a port-1 classifier after a port-1 frame is 0 "
           "(also with POLICING_EN)");
    wr(sw.qts, ale(&sw) + ALE_POLICETESTCTL, (1u << 31) | 5);
    EXPECT(&sw, !(rd(sw.qts, ale(&sw) + ALE_POLICETESTCTL) & (1u << 31)),
           "model: POL_CLRALL_HIT does not self-clear");
    wr(sw.qts, ale(&sw) + ALE_POLICETESTCTL, 5);
    EXPECT(&sw, !(rd(sw.qts, ale(&sw) + ALE_POLICEHSTAT) & (1u << 31)),
           "model: POL_CLRALL_HIT leaves POL_HIT");
    sw_end(&sw);
}

/*
 * THREADMAPCTL/THREADMAPVAL (12.2.2.3.6.1.13.2): THREADMAPVAL writes go
 * to the classifier selected by CLASSINDEX and read back per index.
 */
static void test_threadmap(void)
{
    Sw sw;

    sw_start(&sw, CPSW9G_BASE, 0, NULL);
    for (int i = 0; i < 4; i++) {
        wr(sw.qts, ale(&sw) + ALE_THREADMAPCTL, i);
        wr(sw.qts, ale(&sw) + ALE_THREADMAPVAL, (1u << 15) | (i + 10));
    }
    for (int i = 3; i >= 0; i--) {
        wr(sw.qts, ale(&sw) + ALE_THREADMAPCTL, i);
        EXPECT(&sw, rd(sw.qts, ale(&sw) + ALE_THREADMAPVAL) ==
               ((1u << 15) | (i + 10)), "model: THREADMAPVAL of classifier "
               "%d reads %x", i, rd(sw.qts, ale(&sw) + ALE_THREADMAPVAL));
    }
    sw_end(&sw);
}

/*
 * ALE_STAT_DIAG (sheet 71): a non-zero STAT_DIAG makes the selected drop
 * statistic count on the next frame received on PORT_DIAG (1 = DA equal
 * SA drop).
 */
static void test_stat_diag(void)
{
    Sw sw;
    uint8_t f[128], a1[6];

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    wr(sw.qts, ale(&sw) + ALE_STAT_DIAG, (1 << 8) | 1);
    mac(a1, 0x02, 1);
    frame(f, bcast, a1, -1, 0, 0x0806, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, pstat(&sw, 1, ST_ALE_DA_EQ_SA_DROP) == 1,
           "model: ALE_STAT_DIAG forced count, ALE_DA_EQ_SA_DROP reads %u",
           pstat(&sw, 1, ST_ALE_DA_EQ_SA_DROP));
    sw_end(&sw);
}

/*
 * 2-port switches (12.2.1.2.6.18): port 1 receive statistics count a
 * frame received on MCU_CPSW0 / CPSW1's Ethernet port.
 */
static void rx_stats_2g(uint64_t base, int slot, const char *name)
{
    Sw sw;
    uint8_t f[128], a1[6];

    sw_start(&sw, base, 1u << slot, NULL);
    sw_setup(&sw, 1, 0);
    mac(a1, 0x02, 1);
    frame(f, bcast, a1, -1, 0, 0x0806, 60);
    sw_send(&sw, slot, f, 60);
    EXPECT(&sw, pstat(&sw, 1, ST_RXGOOD) == 1 && pstat(&sw, 1, ST_RXBCAST) == 1,
           "model: %s port 1 RXGOOD %u RXBCAST %u after one broadcast", name,
           pstat(&sw, 1, ST_RXGOOD), pstat(&sw, 1, ST_RXBCAST));
    sw_end(&sw);
}

static void test_rx_stats_mcu(void)
{
    rx_stats_2g(MCU_CPSW0_BASE, SLOT_MCU, "MCU_CPSW0");
}

/*
 * 12.2.1.1.1 / 12.2.1.1.2: MCU_CPSW0 takes frames of at most 2024 bytes
 * (9600-byte frames not supported). RX_MAXLEN below that still rules
 * (2000: a 2024-byte frame is long); at 3000 (read back as written) a
 * 2025-byte frame (2021 bytes and the FCS) is long, dropped and counted
 * in RXOVERSIZEDFRAMES, and a 2024-byte one is received. Long frames
 * first: the received one may wait at the host port.
 */
static void test_max_frame_mcu(void)
{
    Sw sw;
    static uint8_t f[2100];
    uint8_t a1[6];

    sw_start(&sw, MCU_CPSW0_BASE, 1u << SLOT_MCU, NULL);
    sw_setup(&sw, 1, 0);
    mac(a1, 0x02, 1);
    wr(sw.qts, sw.base + PN_OFF(1) + PN_RX_MAXLEN, 2000);
    frame(f, bcast, a1, -1, 0, 0x88b5, 2020);
    sw_send(&sw, SLOT_MCU, f, 2020);
    g_assert_cmpuint(pstat(&sw, 1, ST_RXOVERSIZE), ==, 1);

    wr(sw.qts, sw.base + PN_OFF(1) + PN_RX_MAXLEN, 3000);
    g_assert_cmpuint(rd(sw.qts, sw.base + PN_OFF(1) + PN_RX_MAXLEN), ==,
                     3000);
    frame(f, bcast, a1, -1, 0, 0x88b5, 2021);
    sw_send(&sw, SLOT_MCU, f, 2021);
    g_assert_cmpuint(pstat(&sw, 1, ST_RXOVERSIZE), ==, 2);
    g_assert_cmpuint(pstat(&sw, 1, ST_RXGOOD), ==, 0);

    frame(f, bcast, a1, -1, 0, 0x88b5, 2020);
    sw_send(&sw, SLOT_MCU, f, 2020);
    g_assert_cmpuint(pstat(&sw, 1, ST_RXGOOD), ==, 1);
    g_assert_cmpuint(pstat(&sw, 1, ST_RXOVERSIZE), ==, 2);
    sw_end(&sw);
}

static void test_rx_stats_cpsw1(void)
{
    rx_stats_2g(CPSW1_BASE, SLOT_CPSW1, "CPSW1");
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_set_nonfatal_assertions();
    qtest_add_func("/cpsw-indep/9g/ale/table", test_ale_table_9g);
    qtest_add_func("/cpsw-indep/mcu/ale/table", test_ale_table_mcu);
    qtest_add_func("/cpsw-indep/cpsw1/ale/table", test_ale_table_cpsw1);
    qtest_add_func("/cpsw-indep/9g/switch/flood-learn", test_flood_learn);
    qtest_add_func("/cpsw-indep/9g/switch/known-unicast-move",
                   test_known_unicast_move);
    qtest_add_func("/cpsw-indep/9g/switch/port-states", test_port_states);
    qtest_add_func("/cpsw-indep/9g/switch/block-secure", test_block_secure);
    qtest_add_func("/cpsw-indep/9g/switch/da-eq-sa", test_da_eq_sa);
    qtest_add_func("/cpsw-indep/9g/switch/bcast-mcast", test_bcast_mcast);
    qtest_add_func("/cpsw-indep/9g/switch/ale-disabled", test_ale_disabled);
    qtest_add_func("/cpsw-indep/9g/switch/ale-bypass", test_ale_bypass);
    qtest_add_func("/cpsw-indep/9g/switch/auth-mode", test_auth_mode);
    qtest_add_func("/cpsw-indep/9g/switch/no-learn", test_no_learn);
    qtest_add_func("/cpsw-indep/9g/ale/age-out-now", test_age_out);
    qtest_add_func("/cpsw-indep/9g/ale/auto-age", test_auto_age);
    qtest_add_func("/cpsw-indep/9g/switch/vlan-aware", test_vlan_aware);
    qtest_add_func("/cpsw-indep/9g/switch/vlan-ingress", test_vlan_ingress);
    qtest_add_func("/cpsw-indep/9g/stats/counting", test_stats_counting);
    qtest_add_func("/cpsw-indep/9g/switch/rx-maxlen", test_rx_maxlen);
    qtest_add_func("/cpsw-indep/9g/switch/cmd-idle-soft-idle",
                   test_cmd_idle_soft_idle);
    qtest_add_func("/cpsw-indep/9g/cpts/rx-event", test_cpts_rx_event);
    qtest_add_func("/cpsw-indep/9g/switch/mirror-source", test_mirror_source);
    qtest_add_func("/cpsw-indep/9g/switch/oam-loopback", test_oam_loopback);
    qtest_add_func("/cpsw-indep/9g/ale/policer-hit", test_policer_hit);
    qtest_add_func("/cpsw-indep/9g/ale/threadmap", test_threadmap);
    qtest_add_func("/cpsw-indep/9g/ale/stat-diag", test_stat_diag);
    qtest_add_func("/cpsw-indep/mcu/stats/rx", test_rx_stats_mcu);
    qtest_add_func("/cpsw-indep/cpsw1/stats/rx", test_rx_stats_cpsw1);
    qtest_add_func("/cpsw-indep/mcu/switch/max-frame", test_max_frame_mcu);
    return g_test_run();
}
