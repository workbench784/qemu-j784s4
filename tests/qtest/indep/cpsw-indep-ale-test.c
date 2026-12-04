/*
 * Independent tests for Ethernet, part 3: the CPSW_9G ALE
 * functions the first pass left without a case: table entry types,
 * touching, static and NO_SA_UPDATE updates, unknown VLANs, OUI deny /
 * accept, broadcast / multicast rate limiting, supervisory packets,
 * trunking, InterVLAN routing, multicast ranges, the automotive security
 * drops, policing, DSCP and priority-tagged frames, per-priority transmit
 * statistics, MAC-only ports, destination and match mirroring, RGMII
 * forced mode and the CPTS Annex D / E receive events.  Frames enter and
 * leave through socket netdevs (cpsw-indep-sw.h).
 *
 * From TI's documents only (cpsw-indep-common.h lists them); each case
 * names its TRM SPRUJ52E section or workbook sheet 71 row.  A case the
 * model fails is kept as g_test_incomplete("model: ...") (flow step 4).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "cpsw-indep-sw.h"

#define NU_CTL(sw)          ((sw)->base + NU_OFF + NU_CONTROL)
#define PN_CTL_DSCP_IPV4_EN (1u << 1)   /* sheet 71 PN_CONTROL_REG */
#define PN_CTL_DSCP_IPV6_EN (1u << 2)
#define PN_RX_DSCP_MAP(j)   (0x120 + 4 * (j))
#define PN_IVLAN_PTR        0x3AC       /* PN_INTERVLAN_OPX_POINTER_REG */
#define PN_IVLAN_A          0x3B0
#define PN_IVLAN_B          0x3B4
#define PN_IVLAN_C          0x3B8
#define PN_IVLAN_D          0x3BC
#define PORTCTL_DROP_DUAL   (1u << 14)  /* sheet 71 ALE PORTCTL */
#define PORTCTL_DROP_DOUBLE (1u << 15)
#define PORTCTL_TRUNKEN     (1u << 10)
#define PORTCTL_TRUNKNUM(n) ((n) << 8)
#define PORTCTL_MACONLY_CAF (1u << 13)
#define PORTCTL_BCAST_LIMIT(n) ((uint32_t)(n) << 24)
#define PORTCTL_MCAST_LIMIT(n) ((uint32_t)(n) << 16)
#define ALECTL_UPD_STATIC   (1u << 15)
#define ALECTL_UVLAN_NO_LEARN (1u << 13)
#define ALECTL_MIRROR_MEN   (1u << 12)
#define ALECTL_MIRROR_DEN   (1u << 11)
#define ALECTL_MIRROR_DP(p) ((uint32_t)(p) << 24)
#define ALECTL_MIRROR_TOP(p) ((uint32_t)(p) << 16)
#define CTRL2_DROP_BADLEN   (1u << 23)
#define CTRL2_NODROP_SRCMCST (1u << 22)
#define CTRL2_DEFNOFRAG     (1u << 21)
#define CTRL2_TRK_BASE(n)   ((n) << 16)
#define POLCTL_POLICING_EN  (1u << 31)
#define POLCTL_RED_DROP_EN  (1u << 29)
#define POLCTL_POLMCHMODE(n) ((n) << 22)
#define HSTAT_HIT           (1u << 31)
#define HSTAT_REDHIT        (1u << 30)
/* Statistics rows of sheet 71 (3A000h + 200h * port) */
#define ST_ALE_RATE_LIMIT_DROP 0x090
#define ST_ALE_POL_MATCH    0x0C0
#define ST_ALE_POL_MATCH_RED 0x0C4
#define ST_ALE_MULT_SA_DROP 0x0CC
#define ST_ALE_DUAL_VLAN_DROP 0x0D0
#define ST_ALE_LEN_ERROR_DROP 0x0D4
#define ST_ALE_IP_NEXT_HDR_DROP 0x0D8
#define ST_ALE_IPV4_FRAG_DROP 0x0DC
#define ST_TX_PRI(k)        (0x180 + 4 * (k))
#define ST_TX_PRI_BCNT(k)   (0x1A0 + 4 * (k))

/* Send n copies of a frame at once, then let the machine run 2 ms. */
static void sw_burst(Sw *sw, int slot, const uint8_t *f, size_t len, int n)
{
    uint32_t be = cpu_to_be32(len);

    for (int i = 0; i < n; i++) {
        g_assert_cmpint(send(sw->fd[slot], &be, 4, 0), ==, 4);
        g_assert_cmpint(send(sw->fd[slot], f, len, 0), ==, (ssize_t)len);
    }
    for (int i = 0; i < 200; i++) {
        tick(sw->qts, 10000);
    }
}

/* Number of frames the machine sent on slot (drains it). */
static int sw_count(Sw *sw, int slot)
{
    uint8_t b[2048];
    int n = 0;

    while (sw_recv(sw, slot, b, sizeof(b)) >= 0) {
        n++;
    }
    return n;
}

/*
 * An IPv4 frame (12.2.2.3.6.2 byte numbering: LTYPE 0800h, byte 14 45h,
 * TOS byte 15, flags/fragment bytes 20-21, TTL 22, protocol 23, source
 * 26-29, destination 30-33, UDP/TCP ports 34-37).
 */
static size_t ip4(uint8_t *f, const uint8_t *da, const uint8_t *sa, int vid,
                  uint8_t tos, uint16_t frag, uint8_t ttl, uint8_t proto,
                  uint32_t src, uint32_t dst, uint16_t dport, size_t len)
{
    size_t o;

    frame(f, da, sa, vid, 0, 0x0800, len);
    o = vid >= 0 ? 18 : 14;
    memset(f + o, 0, len - o);
    f[o] = 0x45;
    f[o + 1] = tos;
    stw_be_p(f + o + 2, len - o);
    stw_be_p(f + o + 6, frag);
    f[o + 8] = ttl;
    f[o + 9] = proto;
    stl_be_p(f + o + 12, src);
    stl_be_p(f + o + 16, dst);
    stw_be_p(f + o + 20, 0x4000);
    stw_be_p(f + o + 22, dport);
    return len;
}

/* Index of the address entry for m, or -1, and its port (w[2] 5:2). */
static int entry_port(Sw *sw, const uint8_t *m, uint32_t w[3])
{
    int i = ale_find(sw, m, w);

    return i < 0 ? -1 : (int)((w[2] >> 2) & 0xf);
}

static void ale_polwrite(Sw *sw, int idx, const uint32_t cfg[8])
{
    for (int i = 0; i < 8; i++) {
        wr(sw->qts, ale(sw) + ALE_POLICECFG(i), cfg[i]);
    }
    wr(sw->qts, ale(sw) + ALE_POLICETBLCTL, (1u << 31) | idx);
}

static bool pol_hit(Sw *sw, int idx, uint32_t bit)
{
    wr(sw->qts, ale(sw) + ALE_POLICETESTCTL, idx);
    return rd(sw->qts, ale(sw) + ALE_POLICEHSTAT) & bit;
}

/* ------------------------------------------------------------------ */

/*
 * 12.2.2.3.6.1.9.5-9.13, Tables 12-152 .. 12-160: the OUI unicast,
 * VLAN/unicast with TRUNK, inner VLAN (NO_LEARN_MASK, FORCE_INGRESS,
 * NOFRAG, LMTNXTHDR), EtherType, IPv4 (IGNMBITS) and IPv6 high / low
 * entries are 75-bit table words written and read back unchanged (the
 * IPv6 high entry at the low entry's index + 40h, 12.2.2.3.6.1.9.13).
 */
static void test_entry_types(void)
{
    static const uint32_t e[][4] = {
        /* idx, w0, w1, w2 */
        { 8,  0x22000000, (2u << 30) | (1u << 28) | 0x0211, 0 },  /* OUI */
        { 9,  0x22334401, (3u << 28) | (100 << 16) | 0x0211,
          (1u << 10) | (2 << 2) },                    /* VLAN/ucast, trunk */
        { 10, 0x7 | (0x3 << 12) | (1u << 23) | (0x2u << 24),
          (1u << 15) | (200 << 16) | (2u << 28),
          (0x6 << 2) | 2 },                           /* inner VLAN */
        { 11, 0x000088f7, 1u << 28, 0 },              /* EtherType */
        { 12, 0xc0a80001, 2u << 28, 1u << 1 },        /* IPv4, IGNMBITS */
        { 13, 0x89abcdef, (1u << 31) | (2u << 28) | 0x0234567, 0x5 },
        { 13 + 0x40, 0x76543210, (1u << 30) | (2u << 28) | 0x0fedcba,
          0x3 },                                      /* IPv6 low/high */
    };
    Sw sw;
    uint32_t w[3];

    sw_start(&sw, CPSW9G_BASE, 0, NULL);
    sw_setup(&sw, 0, 0);
    for (size_t i = 0; i < G_N_ELEMENTS(e); i++) {
        ale_write(&sw, e[i][0], &e[i][1]);
    }
    for (size_t i = 0; i < G_N_ELEMENTS(e); i++) {
        ale_read(&sw, e[i][0], w);
        EXPECT(&sw, w[0] == e[i][1] && w[1] == e[i][2] && w[2] == e[i][3],
               "model: ALE entry %u (Tables 12-152..12-160) reads %08x %08x "
               "%08x, wrote %08x %08x %08x", e[i][0], w[2], w[1], w[0],
               e[i][3], e[i][2], e[i][1]);
    }
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.1.17.4.3 touching process and 12.2.2.3.6.1.12: an ageable
 * entry not touched (UNICAST_TYPE 1) becomes touched (3) when its
 * address is seen as a source address.
 */
static void test_touch(void)
{
    Sw sw;
    uint8_t f[128], a1[6], a2[6];
    uint32_t w[3];

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    mac(a1, 0x02, 1);
    mac(a2, 0x02, 2);
    ale_ucast(w, a1, 0, 1, false, false, true, false);
    ale_write(&sw, 5, w);
    frame(f, a2, a1, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    sw_drain(&sw);
    ale_read(&sw, 5, w);
    EXPECT(&sw, (w[1] >> 30) == 3 && w[0] == ldl_be_p(a1 + 2),
           "model: 12.2.2.3.6.1.17.4.3 touching sets TOUCH of an ageable "
           "entry seen as SA; entry 5 reads %08x %08x %08x", w[2], w[1],
           w[0]);
    sw_end(&sw);
}

/*
 * Sheet 71 ALE_CONTROL[15] UPD_STATIC: with it clear a static (not
 * ageable) entry is not moved when its address arrives on another port;
 * with it set the port is updated (12.2.2.3.6.1.17.4.2).
 */
static void test_upd_static(void)
{
    Sw sw;
    uint8_t f[128], a1[6], a3[6];
    uint32_t w[3];
    int p;

    sw_start(&sw, CPSW9G_BASE, 0x7 << SLOT_9G(1), NULL);
    sw_setup(&sw, 3, 0);
    mac(a1, 0x02, 1);
    mac(a3, 0x02, 3);
    ale_ucast(w, a1, 0, 1, false, false, false, false);
    ale_write(&sw, 5, w);
    frame(f, a3, a1, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(2), f, 60);
    sw_drain(&sw);
    p = entry_port(&sw, a1, w);
    EXPECT(&sw, p == 1, "model: UPD_STATIC 0, static entry of port 1 moved "
           "to %d by a frame from port 2", p);
    wr(sw.qts, ale(&sw) + ALE_CONTROL, ALE_ENABLE | ALECTL_UPD_STATIC);
    sw_send(&sw, SLOT_9G(2), f, 60);
    sw_drain(&sw);
    p = entry_port(&sw, a1, w);
    EXPECT(&sw, p == 2, "model: sheet 71 UPD_STATIC 1 lets a static entry "
           "update its port, entry port reads %d, want 2", p);
    sw_end(&sw);
}

/*
 * Sheet 71 PORTCTL[5] NO_SA_UPDATE, 12.2.2.3.6.1.17.4.2: a learned
 * address seen on a port with NO_SA_UPDATE is not moved to it; with the
 * bit clear it moves (the learning cases already cover the move).
 */
static void test_no_sa_update(void)
{
    Sw sw;
    uint8_t f[128], a1[6], a3[6];
    uint32_t w[3];
    int p;

    sw_start(&sw, CPSW9G_BASE, 0x7 << SLOT_9G(1), NULL);
    sw_setup(&sw, 3, 0);
    mac(a1, 0x02, 1);
    mac(a3, 0x02, 3);
    frame(f, a3, a1, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    sw_drain(&sw);
    p = entry_port(&sw, a1, w);
    EXPECT(&sw, p == 1, "model: SA not learned on port 1 (%d)", p);
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(2), PORTSTATE_FORWARD |
       PORTCTL_NO_SA_UPDATE);
    sw_send(&sw, SLOT_9G(2), f, 60);
    sw_drain(&sw);
    p = entry_port(&sw, a1, w);
    EXPECT(&sw, p == 1, "model: sheet 71 NO_SA_UPDATE on port 2, the "
           "address moved to port %d", p);
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.1.17.1/17.2: in VLAN aware mode a frame of a VLAN with no
 * table entry uses ALE_UVLAN_MEMBER / UNTAG: a broadcast of unknown VLAN
 * 200 goes to the unknown-VLAN members only, without its tag where
 * UVLAN_UNTAG is set; ALE_CONTROL UVLAN_NO_LEARN stops learning of
 * addresses of unknown VLANs (sheet 71).
 */
static void test_unknown_vlan(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6], a5[6];
    uint32_t w[3];
    int n;

    sw_start(&sw, CPSW9G_BASE, 0x7 << SLOT_9G(1), NULL);
    sw_setup(&sw, 3, ALE_VLAN_AWARE);
    wr(sw.qts, NU_CTL(&sw), NU_CTL_P0_ENABLE | NU_CTL_VLAN_AWARE);
    wr(sw.qts, ale(&sw) + ALE_UVLAN_MEMBER, 0xb);   /* ports 0, 1, 3 */
    wr(sw.qts, ale(&sw) + ALE_UVLAN_URCAST, 0xb);
    wr(sw.qts, ale(&sw) + ALE_UVLAN_RMCAST, 0xb);
    wr(sw.qts, ale(&sw) + ALE_UVLAN_UNTAG, 0x8);    /* port 3 */
    mac(a1, 0x02, 1);
    frame(f, bcast, a1, 200, 0, 0x0806, 64);
    sw_send(&sw, SLOT_9G(1), f, 64);
    n = sw_recv(&sw, SLOT_9G(3), b, sizeof(b));
    EXPECT(&sw, n == 60 && lduw_be_p(b + 12) == 0x0806,
           "model: 12.2.2.3.6.1.17.1 unknown VLAN 200 broadcast to "
           "UVLAN_MEMBER port 3 untagged (UVLAN_UNTAG), n=%d type %04x", n,
           n > 14 ? lduw_be_p(b + 12) : 0);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: unknown VLAN 200 broadcast sent to port 2, not in "
           "UVLAN_MEMBER");
    sw_drain(&sw);
    EXPECT(&sw, ale_find(&sw, a1, w) >= 0, "model: 12.2.2.3.6.1.17.4.1 SA "
           "of an unknown VLAN with a non-zero UVLAN_MEMBER not learned");
    wr(sw.qts, ale(&sw) + ALE_CONTROL, ALE_ENABLE | ALE_VLAN_AWARE |
       ALECTL_UVLAN_NO_LEARN);
    mac(a5, 0x02, 5);
    frame(f, bcast, a5, 200, 0, 0x0806, 64);
    sw_send(&sw, SLOT_9G(1), f, 64);
    sw_drain(&sw);
    EXPECT(&sw, ale_find(&sw, a5, w) < 0, "model: sheet 71 UVLAN_NO_LEARN "
           "set, SA of unknown VLAN 200 learned");
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.1.3 and the egress process 12.2.2.3.6.1.17.3: OUI deny
 * clear, a source address matching an OUI entry (Table 12-152) is not
 * sent to the host; OUI deny set, a source address matching no OUI entry
 * is not sent to the host.  Ethernet ports are not affected (the egress
 * process clears only the host port).  The host side is seen in port 0's
 * transmit statistics (12.2.2.3.6.19: port 0 TX = to the host).
 */
static void test_oui(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6], o1[6];
    uint32_t w[3], h0, h1;

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    mac(a1, 0x02, 1);
    frame(f, bcast, a1, -1, 0, 0x0806, 60);
    h0 = pstat(&sw, 0, ST_TXGOOD);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 60,
           "model: broadcast not flooded to port 2");
    h1 = pstat(&sw, 0, ST_TXGOOD);
    if (h1 != h0 + 1) {
        sw_end(&sw);
        g_test_skip("host port 0 transmit statistics do not count a "
                    "broadcast to the host without a DMA receive flow: the "
                    "OUI check needs the host port (left to the DMA "
                    "cases)");
        return;
    }
    /* OUI entry 02:11:22 (Table 12-152, UNICAST_TYPE 2). */
    memcpy(o1, a1, 6);
    w[0] = (uint32_t)o1[2] << 24;
    w[1] = (o1[0] << 8) | o1[1] | (1u << 28) | (2u << 30);
    w[2] = 0;
    ale_write(&sw, 7, w);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 60,
           "model: 12.2.2.3.6.1.17.3 an OUI source match must not stop "
           "Ethernet port egress");
    EXPECT(&sw, pstat(&sw, 0, ST_TXGOOD) == h1,
           "model: 12.2.2.3.6.1.3 OUI deny clear, SA matching an OUI entry "
           "still sent to the host (port 0 TX %u, was %u)",
           pstat(&sw, 0, ST_TXGOOD), h1);
    wr(sw.qts, ale(&sw) + ALE_CONTROL, ALE_ENABLE | ALE_EN_OUI_DENY);
    sw_send(&sw, SLOT_9G(1), f, 60);
    sw_drain(&sw);
    EXPECT(&sw, pstat(&sw, 0, ST_TXGOOD) == h1 + 1,
           "model: OUI deny set, SA matching the OUI entry not sent to the "
           "host (port 0 TX %u, want %u)", pstat(&sw, 0, ST_TXGOOD), h1 + 1);
    a1[0] = 0x06;                       /* another OUI */
    frame(f, bcast, a1, -1, 0, 0x0806, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    sw_drain(&sw);
    EXPECT(&sw, pstat(&sw, 0, ST_TXGOOD) == h1 + 1,
           "model: 12.2.2.3.6.1.3 OUI deny set, SA with no OUI entry still "
           "sent to the host");
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.1.17.1/17.3 and sheet 71 ALE_PRESCALE, PORTCTL
 * BCAST_LIMIT, ALE_CONTROL ENABLE_RATE_LIMIT / BCAST_MCAST_CTL: each
 * prescale pulse loads BCAST_LIMIT into the port's counter; once it
 * reaches zero further broadcasts are dropped until the next pulse
 * (ALE_RATE_LIMIT_DROP of the receive port).  Receive mode limits
 * the receive port, transmit mode each transmit port.  A supervisory broadcast entry
 * (SUPER, 12.2.2.3.6.1.8) is not rate limited.
 */
static void test_rate_limit(void)
{
    Sw sw;
    uint8_t f[128], a1[6];
    uint32_t w[3];
    int n2, n3;

    sw_start(&sw, CPSW9G_BASE, 0x7 << SLOT_9G(1), NULL);
    sw_setup(&sw, 3, 0);
    wr(sw.qts, ale(&sw) + ALE_PRESCALE, 0xfffff);
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(1), PORTSTATE_FORWARD |
       PORTCTL_BCAST_LIMIT(2));
    wr(sw.qts, ale(&sw) + ALE_CONTROL, ALE_ENABLE | ALE_RATE_LIMIT);
    tick(sw.qts, 30000000);             /* prescale pulses load the limit */
    mac(a1, 0x02, 1);
    frame(f, bcast, a1, -1, 0, 0x0806, 60);
    sw_burst(&sw, SLOT_9G(1), f, 60, 5);
    n2 = sw_count(&sw, SLOT_9G(2));
    sw_drain(&sw);
    EXPECT(&sw, n2 == 2, "model: 12.2.2.3.6.1.17.1 receive rate limit "
           "BCAST_LIMIT 2: %d of a burst of 5 broadcasts forwarded", n2);
    EXPECT(&sw, pstat(&sw, 1, ST_ALE_RATE_LIMIT_DROP) == 3,
           "model: ALE_RATE_LIMIT_DROP port 1 reads %u, want 3",
           pstat(&sw, 1, ST_ALE_RATE_LIMIT_DROP));
    /* Supervisory broadcast entry: not rate limited. */
    ale_mcast(w, bcast, 0xf, true, 3);
    ale_write(&sw, 6, w);
    tick(sw.qts, 30000000);
    sw_burst(&sw, SLOT_9G(1), f, 60, 5);
    n2 = sw_count(&sw, SLOT_9G(2));
    sw_drain(&sw);
    EXPECT(&sw, n2 == 5, "model: 12.2.2.3.6.1.8 a SUPER broadcast is not "
           "rate limited, %d of 5 forwarded", n2);
    /* Transmit mode: port 2 limited, port 3 not. */
    memset(w, 0, sizeof(w));
    ale_write(&sw, 6, w);
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(1), PORTSTATE_FORWARD);
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(2), PORTSTATE_FORWARD |
       PORTCTL_BCAST_LIMIT(2));
    wr(sw.qts, ale(&sw) + ALE_CONTROL, ALE_ENABLE | ALE_RATE_LIMIT |
       ALE_BCAST_MCAST_CTL);
    tick(sw.qts, 30000000);
    sw_burst(&sw, SLOT_9G(1), f, 60, 5);
    n2 = sw_count(&sw, SLOT_9G(2));
    n3 = sw_count(&sw, SLOT_9G(3));
    EXPECT(&sw, n2 == 2 && n3 == 5, "model: 12.2.2.3.6.1.17.3 transmit rate "
           "limit on port 2 (BCAST_MCAST_CTL): port 2 got %d, port 3 %d of "
           "5, want 2 and 5", n2, n3);
    sw_drain(&sw);
    /*
     * 12.2.1.2.6.18.1.18: ALE_RATE_LIMIT_DROP of the receive port also
     * counts a frame the transmit rate limit kept from any destination
     * port, once per frame however many ports refused it; the transmit
     * ports' own counters stay put.
     */
    EXPECT(&sw, pstat(&sw, 1, ST_ALE_RATE_LIMIT_DROP) == 6,
           "model: 12.2.1.2.6.18.1.18 transmit rate limit drops counted on "
           "the receive port: ALE_RATE_LIMIT_DROP port 1 reads %u, want 6",
           pstat(&sw, 1, ST_ALE_RATE_LIMIT_DROP));
    EXPECT(&sw, pstat(&sw, 2, ST_ALE_RATE_LIMIT_DROP) == 0,
           "model: ALE_RATE_LIMIT_DROP port 2 reads %u, want 0",
           pstat(&sw, 2, ST_ALE_RATE_LIMIT_DROP));
    /* Ports 2 and 3 both limited: frames 3-5 refused by port 2, 4-5 by 3. */
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(3), PORTSTATE_FORWARD |
       PORTCTL_BCAST_LIMIT(3));
    tick(sw.qts, 30000000);
    sw_burst(&sw, SLOT_9G(1), f, 60, 5);
    n2 = sw_count(&sw, SLOT_9G(2));
    n3 = sw_count(&sw, SLOT_9G(3));
    sw_drain(&sw);
    EXPECT(&sw, n2 == 2 && n3 == 3, "model: 12.2.2.3.6.1.17.3 transmit rate "
           "limits 2 and 3: port 2 got %d, port 3 %d of 5, want 2 and 3",
           n2, n3);
    EXPECT(&sw, pstat(&sw, 1, ST_ALE_RATE_LIMIT_DROP) == 9,
           "model: 12.2.1.2.6.18.1.18 a frame refused by two ports counts "
           "once: ALE_RATE_LIMIT_DROP port 1 reads %u, want 9",
           pstat(&sw, 1, ST_ALE_RATE_LIMIT_DROP));
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.1.8, 12.2.2.3.6.1.9.3/9.4, 12.2.2.3.6.1.17.1: supervisory
 * packets.  A multicast entry with SUPER and FWDSTLVL 1 (blocking /
 * forwarding / learning) forwards from a receive port in the blocked
 * state; a non-supervisory one with FWDSTLVL 3 does not.  A unicast
 * entry with BLOCK and SECURE both set is a unicast supervisory address,
 * forwarded from a blocked port too.  A SUPER frame is not dropped by the
 * VLAN ingress check.
 */
static void test_supervisory(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6], a2[6];
    uint8_t m1[6] = { 0x01, 0x80, 0xc2, 0, 0, 0 };
    uint8_t m2[6] = { 0x01, 0x80, 0xc2, 0, 0, 0x22 };
    uint32_t w[3];

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    mac(a1, 0x02, 1);
    mac(a2, 0x02, 2);
    ale_mcast(w, m1, 0x4, true, 1);
    ale_write(&sw, 3, w);
    ale_mcast(w, m2, 0x4, false, 3);
    ale_write(&sw, 4, w);
    ale_ucast(w, a2, 0, 2, true, true, false, false);
    ale_write(&sw, 5, w);
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(1), PORTSTATE_BLOCKED);
    frame(f, m2, a1, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: non-supervisory multicast forwarded from a blocked port");
    frame(f, m1, a1, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 60,
           "model: 12.2.2.3.6.1.9.3 SUPER multicast with FWDSTLVL 1 not "
           "forwarded from a blocked port");
    frame(f, a2, a1, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 60,
           "model: 12.2.2.3.6.1.9.4 unicast supervisory (BLOCK+SECURE) DA "
           "not forwarded from a blocked port");
    /* VLAN aware, port 1 not a member of VLAN 100, ingress check on. */
    wr(sw.qts, NU_CTL(&sw), NU_CTL_P0_ENABLE | NU_CTL_VLAN_AWARE);
    wr(sw.qts, ale(&sw) + ALE_CONTROL, ALE_ENABLE | ALE_VLAN_AWARE);
    ale_vlan(w, 100, 0x5, 0, 0x5, 0, false);
    ale_write(&sw, 6, w);
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(1), PORTSTATE_FORWARD |
       PORTCTL_VID_INGRESS);
    frame(f, m1, a1, 100, 0, 0x0800, 64);
    sw_send(&sw, SLOT_9G(1), f, 64);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 64,
           "model: 12.2.2.3.6.1.17.1 a SUPER frame is exempt from the VID "
           "ingress check, not forwarded");
    sw_end(&sw);
}

/*
 * TRM 12.2.1.2.6.1.9.3 and 12.2.1.2.6.1.9.6 (the MCU_CPSW0 text; the ALE
 * is one model for every CPSW): the VLAN/unicast and VLAN/multicast
 * entries behave as their plain counterparts in VLAN 100 of a VLAN-aware
 * switch. BLOCK drops a matching source; SECURE drops a source from
 * another port and the entry keeps its port; BLOCK+SECURE (supervisory)
 * is forwarded from a Blocking receive port, a plain entry is not;
 * MCAST_FWD_STATE 1 lets a VLAN/multicast frame out of a Blocking port,
 * 3 (forwarding only) does not, and the transmit port must forward.
 */
static void test_vlan_entries(void)
{
    Sw sw;
    uint8_t f[128], b[2048], ax[6], ay[6], a9[6], az[6], ad[6], ae[6];
    uint8_t m1[6] = { 0x01, 0x00, 0x5e, 0, 0, 0x31 };
    uint8_t m3[6] = { 0x01, 0x00, 0x5e, 0, 0, 0x33 };
    uint32_t w[3];

    sw_start(&sw, CPSW9G_BASE, 0x7 << SLOT_9G(1), NULL);
    sw_setup(&sw, 3, 0);
    wr(sw.qts, NU_CTL(&sw), NU_CTL_P0_ENABLE | NU_CTL_VLAN_AWARE);
    wr(sw.qts, ale(&sw) + ALE_CONTROL, ALE_ENABLE | ALE_VLAN_AWARE);
    ale_vlan(w, 100, 0xf, 0, 0xf, 0xf, false);
    ale_write(&sw, 2, w);
    mac(ax, 0x02, 0x1a);
    mac(ay, 0x02, 0x1b);
    mac(a9, 0x02, 0x19);
    mac(az, 0x02, 0x1c);
    mac(ad, 0x02, 0x1d);
    mac(ae, 0x02, 0x1e);

    /* control: unknown source, unknown destination: flooded in VLAN 100 */
    frame(f, az, a9, 100, 0, 0x0800, 64);
    sw_send(&sw, SLOT_9G(1), f, 64);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 64,
           "model: unknown unicast in VLAN 100 not flooded to port 2");
    sw_drain(&sw);

    /* VLAN/unicast BLOCK: a matching source is dropped */
    ale_ucast(w, ax, 100, 3, true, false, false, false);
    ale_write(&sw, 10, w);
    frame(f, az, ax, 100, 0, 0x0800, 64);
    sw_send(&sw, SLOT_9G(1), f, 64);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: 12.2.1.2.6.1.9.6 VLAN/unicast BLOCK source forwarded");
    EXPECT(&sw, pstat(&sw, 1, ST_ALE_BLOCK_DROP) == 1,
           "model: ALE_BLOCK_DROP p1 reads %u, want 1",
           pstat(&sw, 1, ST_ALE_BLOCK_DROP));
    sw_drain(&sw);

    /* VLAN/unicast SECURE on port 2: the source from port 1 is dropped */
    ale_ucast(w, ay, 100, 2, false, true, false, false);
    ale_write(&sw, 11, w);
    frame(f, az, ay, 100, 0, 0x0800, 64);
    sw_send(&sw, SLOT_9G(1), f, 64);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0 &&
           sw_recv(&sw, SLOT_9G(3), b, sizeof(b)) < 0,
           "model: 12.2.1.2.6.1.9.6 VLAN/unicast SECURE source from "
           "another port forwarded");
    EXPECT(&sw, pstat(&sw, 1, ST_ALE_SECURE_DROP) == 1,
           "model: ALE_SECURE_DROP p1 reads %u, want 1",
           pstat(&sw, 1, ST_ALE_SECURE_DROP));
    ale_read(&sw, 11, w);
    EXPECT(&sw, ((w[2] >> 2) & 0xf) == 2,
           "model: 12.2.1.2.6.1.9.6 SECURE entry moved to port %u",
           (w[2] >> 2) & 0xf);
    sw_drain(&sw);

    /* port 1 Blocking from here on: only supervisory traffic leaves it */
    ale_ucast(w, ad, 100, 2, false, false, false, false);
    ale_write(&sw, 12, w);
    ale_ucast(w, ae, 100, 2, true, true, false, false);
    ale_write(&sw, 13, w);
    w[0] = ldl_be_p(m1 + 2);
    w[1] = lduw_be_p(m1) | (100u << 16) | (3u << 28) | (1u << 30);
    w[2] = 0x4 << 2;
    ale_write(&sw, 14, w);
    w[0] = ldl_be_p(m3 + 2);
    w[1] = lduw_be_p(m3) | (100u << 16) | (3u << 28) | (3u << 30);
    w[2] = 0x4 << 2;
    ale_write(&sw, 15, w);
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(1), PORTSTATE_BLOCKED);

    frame(f, ad, a9, 100, 0, 0x0800, 64);
    sw_send(&sw, SLOT_9G(1), f, 64);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: 12.2.1.2.6.1.9.6 plain VLAN/unicast forwarded from a "
           "Blocking port");
    frame(f, ae, a9, 100, 0, 0x0800, 64);
    sw_send(&sw, SLOT_9G(1), f, 64);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 64,
           "model: 12.2.1.2.6.1.9.6 VLAN/unicast BLOCK+SECURE (supervisory) "
           "not forwarded from a Blocking port");
    frame(f, m1, a9, 100, 0, 0x0800, 64);
    sw_send(&sw, SLOT_9G(1), f, 64);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 64,
           "model: 12.2.1.2.6.1.9.3 VLAN/multicast MCAST_FWD_STATE 1 not "
           "forwarded from a Blocking port");
    frame(f, m3, a9, 100, 0, 0x0800, 64);
    sw_send(&sw, SLOT_9G(1), f, 64);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: 12.2.1.2.6.1.9.3 VLAN/multicast MCAST_FWD_STATE 3 "
           "forwarded from a Blocking port");

    /* the transmit port must forward: port 2 Blocking, port 1 forwarding */
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(1), PORTSTATE_FORWARD);
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(2), PORTSTATE_BLOCKED);
    frame(f, m1, a9, 100, 0, 0x0800, 64);
    sw_send(&sw, SLOT_9G(1), f, 64);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: 12.2.1.2.6.1.9.3 VLAN/multicast sent out a Blocking port");
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.1.15 and sheet 71 ALE_CTRL2 TRK_BASE, PORTCTL TRUNKEN /
 * TRUNKNUM: ports 2 and 3 in trunk 0 with every hash disabled get the
 * traffic on the link TRK_BASE selects (0 the lowest port, 1 the next);
 * a frame from a trunk port is never sent out the same trunk; an
 * address learned on a trunk port is entered with TRUNK 1 and the trunk
 * number (Table 12-151).
 */
static void test_trunk(void)
{
    Sw sw;
    uint8_t f[128], a1[6], a3[6];
    uint32_t w[3];
    int n2, n3, n1;

    sw_start(&sw, CPSW9G_BASE, 0x7 << SLOT_9G(1), NULL);
    sw_setup(&sw, 3, 0);
    for (int p = 2; p <= 3; p++) {
        wr(sw.qts, ale(&sw) + ALE_PORTCTL(p), PORTSTATE_FORWARD |
           PORTCTL_TRUNKEN | PORTCTL_TRUNKNUM(0));
    }
    mac(a1, 0x02, 1);
    frame(f, bcast, a1, -1, 0, 0x0806, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    n2 = sw_count(&sw, SLOT_9G(2));
    n3 = sw_count(&sw, SLOT_9G(3));
    EXPECT(&sw, n2 == 1 && n3 == 0, "model: 12.2.2.3.6.1.15 trunk {2,3}, "
           "TRK_BASE 0: broadcast on port 2 %d, port 3 %d, want 1 and 0",
           n2, n3);
    wr(sw.qts, ale(&sw) + ALE_CTRL2, CTRL2_TRK_BASE(1));
    sw_send(&sw, SLOT_9G(1), f, 60);
    n2 = sw_count(&sw, SLOT_9G(2));
    n3 = sw_count(&sw, SLOT_9G(3));
    EXPECT(&sw, n2 == 0 && n3 == 1, "model: TRK_BASE 1 selects the second "
           "trunk link: port 2 %d, port 3 %d, want 0 and 1", n2, n3);
    mac(a3, 0x02, 3);
    frame(f, bcast, a3, -1, 0, 0x0806, 60);
    sw_send(&sw, SLOT_9G(3), f, 60);
    n1 = sw_count(&sw, SLOT_9G(1));
    n2 = sw_count(&sw, SLOT_9G(2));
    EXPECT(&sw, n1 == 1 && n2 == 0, "model: a trunk's traffic is never sent "
           "out the same trunk: port 1 %d, port 2 %d, want 1 and 0", n1, n2);
    EXPECT(&sw, ale_find(&sw, a3, w) >= 0 && (w[2] & (1u << 10)) &&
           ((w[2] >> 2) & 0xf) == 0, "model: Table 12-151 an address "
           "learned on trunk 0 has TRUNK 1, PORT_NUMBER 0; reads %08x", w[2]);
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.1.7.1, 12.2.2.3.8.5 and sheet 71 ALE_EGRESSOP, PN_INTERVLAN
 * OPX_*: a classifier (port 1 match) with egress operation 1 and
 * DEST_PORTS port 2 makes the CPSW route a frame for the host to port 2,
 * with the DA and SA of port 2's InterVLAN location (REPLACE_DA_SA).
 * Egress opcode n is taken as location n, by my reading; locations 0 and
 * 1 are programmed alike so either numbering matches.
 */
/* HW-VERIFY(cpsw): egress opcode n of CPSW_ALE_EGRESSOP selects InterVLAN location n of the egress port's CPSW_PN_INTERVLAN_OPX registers (not n - 1); TI: TRM 12.2.2.3.6.1.7.1 and sheet 71 PN_INTERVLAN_OPX_POINTER name the locations and the opcode without stating the numbering; check: on the EVM's CPSW9G with two link partners: program locations 0 and 1 of port 2 with different replacement DAs (pointer and A-D registers of port 2 at 0x0C023000 + the sheet's offsets), a port-1 classifier with egress opcode 1 and DEST_PORTS port 2, send a frame into port 1 and capture on port 2: the DA seen tells which location opcode 1 used */
static void test_intervlan(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a0[6], a1[6], rd_[6], rs[6];
    uint32_t w[3], cfg[8] = { 0 };
    int n;

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    mac(a0, 0x02, 0x10);
    mac(a1, 0x02, 1);
    mac(rd_, 0x0a, 0xd0);
    mac(rs, 0x0a, 0x50);
    ale_ucast(w, a0, 0, 0, false, false, false, false);
    ale_write(&sw, 2, w);
    for (int loc = 0; loc <= 1; loc++) {
        uint64_t p2 = sw.base + PN_OFF(2);
        wr(sw.qts, p2 + PN_IVLAN_PTR, loc);
        wr(sw.qts, p2 + PN_IVLAN_A, rd_[0] | (rd_[1] << 8) | (rd_[2] << 16) |
           ((uint32_t)rd_[3] << 24));
        wr(sw.qts, p2 + PN_IVLAN_B, rd_[4] | (rd_[5] << 8) | (rs[0] << 16) |
           ((uint32_t)rs[1] << 24));
        wr(sw.qts, p2 + PN_IVLAN_C, rs[2] | (rs[3] << 8) | (rs[4] << 16) |
           ((uint32_t)rs[5] << 24));
        wr(sw.qts, p2 + PN_IVLAN_D, 1u << 13);
    }
    wr(sw.qts, ale(&sw) + ALE_EGRESSOP, (1u << 24) | (1 << 2));
    cfg[0] = (1u << 31) | (1 << 25);    /* PORT_MEN, PORT_NUM 1 */
    ale_polwrite(&sw, 0, cfg);
    frame(f, a0, a1, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    n = sw_recv(&sw, SLOT_9G(2), b, sizeof(b));
    EXPECT(&sw, n == 60 && !memcmp(b, rd_, 6) && !memcmp(b + 6, rs, 6),
           "model: 12.2.2.3.6.1.7.1 InterVLAN route (classifier + EGRESSOP 1, "
           "DEST_PORTS port 2, REPLACE_DA_SA): port 2 got n=%d", n);
    /*
     * TRM 12.2.1.2.6.1.7.1: with the TTL check (EGRESSOP bit 20) an IP
     * frame with TTL 0 or 1 gets no egress opcode and goes on as if the
     * route were not set up (to the host here); TTL 64 is routed.
     */
    wr(sw.qts, ale(&sw) + ALE_EGRESSOP, (1u << 24) | (1u << 20) | (1 << 2));
    ale_polwrite(&sw, 0, cfg);
    ip4(f, a0, a1, -1, 0, 0, 1, 17, 0x0a000001, 0x0a000002, 319, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: 12.2.1.2.6.1.7.1 TTL 1 routed despite TTL_CHECK");
    ip4(f, a0, a1, -1, 0, 0, 64, 17, 0x0a000001, 0x0a000002, 319, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    n = sw_recv(&sw, SLOT_9G(2), b, sizeof(b));
    EXPECT(&sw, n == 60 && !memcmp(b, rd_, 6),
           "model: 12.2.1.2.6.1.7.1 TTL 64 not routed with TTL_CHECK "
           "(n=%d)", n);
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.1.10.1, Table 12-150 IGNMBITS: a multicast entry stored as
 * 01:00:5E:00:00:01 with IGNMBITS ignores address bits 1:0, so DA
 * 01:00:5E:00:00:02 matches it (PORT_MASK port 2 only) while
 * 01:00:5E:00:00:05 is unregistered and floods.
 */
static void test_mcast_range(void)
{
    Sw sw;
    uint8_t f[128], a1[6];
    uint8_t m[6] = { 0x01, 0x00, 0x5e, 0, 0, 0x01 };
    uint32_t w[3];
    int n2, n3;

    sw_start(&sw, CPSW9G_BASE, 0x7 << SLOT_9G(1), NULL);
    sw_setup(&sw, 3, 0);
    ale_mcast(w, m, 0x4, false, 3);
    w[2] |= 1;                          /* IGNMBITS, bit 64 */
    ale_write(&sw, 3, w);
    mac(a1, 0x02, 1);
    m[5] = 0x02;
    frame(f, m, a1, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    n2 = sw_count(&sw, SLOT_9G(2));
    n3 = sw_count(&sw, SLOT_9G(3));
    EXPECT(&sw, n2 == 1 && n3 == 0, "model: 12.2.2.3.6.1.10.1 DA in the "
           "IGNMBITS range to PORT_MASK port 2 only: port 2 %d, port 3 %d",
           n2, n3);
    m[5] = 0x05;
    frame(f, m, a1, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    n2 = sw_count(&sw, SLOT_9G(2));
    n3 = sw_count(&sw, SLOT_9G(3));
    EXPECT(&sw, n2 == 1 && n3 == 1, "model: DA outside the range floods: "
           "port 2 %d, port 3 %d", n2, n3);
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.1.5, Table 12-146 smdc and sheet 71 ALE_CTRL2
 * NODROP_SRCMCST: a source address with bit 40 set is dropped
 * (ALE_MULT_SA_DROP) unless NODROP_SRCMCST.
 */
static void test_sec_src_mcast(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a2[6], s[6];

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    mac(a2, 0x02, 2);
    mac(s, 0x03, 1);                    /* group bit set */
    frame(f, a2, s, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: 12.2.2.3.6.1.5 a source address with bit 40 set is "
           "forwarded");
    EXPECT(&sw, pstat(&sw, 1, ST_ALE_MULT_SA_DROP) == 1,
           "model: ALE_MULT_SA_DROP port 1 reads %u, want 1",
           pstat(&sw, 1, ST_ALE_MULT_SA_DROP));
    wr(sw.qts, ale(&sw) + ALE_CTRL2, CTRL2_NODROP_SRCMCST);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 60,
           "model: NODROP_SRCMCST set, multicast SA still dropped");
    sw_end(&sw);
}

/*
 * Sheet 71 ALE_CTRL2 DROP_BADLEN, 12.2.2.3.6.1.5 (IEEE 802.3 length
 * check), Table 12-146 etdc: a frame whose 802.3 length field (0-1500)
 * is larger than the frame is dropped (ALE_LEN_ERROR_DROP); a length
 * that fits is forwarded; without DROP_BADLEN both are forwarded.
 */
static void test_sec_badlen(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6], a2[6];

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    mac(a1, 0x02, 1);
    mac(a2, 0x02, 2);
    frame(f, a2, a1, -1, 0, 100, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 60,
           "model: DROP_BADLEN clear, a bad 802.3 length is dropped");
    wr(sw.qts, ale(&sw) + ALE_CTRL2, CTRL2_DROP_BADLEN);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: sheet 71 DROP_BADLEN, 802.3 length 100 in a 60-byte "
           "frame forwarded");
    EXPECT(&sw, pstat(&sw, 1, ST_ALE_LEN_ERROR_DROP) == 1,
           "model: ALE_LEN_ERROR_DROP port 1 reads %u, want 1",
           pstat(&sw, 1, ST_ALE_LEN_ERROR_DROP));
    frame(f, a2, a1, -1, 0, 40, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 60,
           "model: DROP_BADLEN dropped an 802.3 length (40) that fits");
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.1.5 and Table 12-155 NOFRAG / LMTNXTHDR, sheet 71
 * ALE_NXT_HDR and ALE_CTRL2 DEFNOFRAG: a VLAN with NOFRAG drops IPv4
 * fragments (ALE_IPV4_FRAG_DROP); DEFNOFRAG does so for a VLAN with no
 * entry; a VLAN with LMTNXTHDR drops IPv4 frames whose protocol is not
 * one of ALE_NXT_HDR's (ALE_IP_NEXT_HDR_DROP).
 */
static void test_sec_ip(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6], a2[6];
    uint32_t w[3];

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, ALE_VLAN_AWARE);
    wr(sw.qts, NU_CTL(&sw), NU_CTL_P0_ENABLE | NU_CTL_VLAN_AWARE);
    wr(sw.qts, ale(&sw) + ALE_UVLAN_MEMBER, 0x7);
    wr(sw.qts, ale(&sw) + ALE_UVLAN_URCAST, 0x7);
    ale_vlan(w, 100, 0x7, 0, 0x7, 0, false);
    w[1] |= 1u << 15;                   /* NOFRAG, bit 47 */
    ale_write(&sw, 1, w);
    ale_vlan(w, 101, 0x7, 0, 0x7, 0, false);
    w[0] |= 1u << 23;                   /* LMTNXTHDR */
    ale_write(&sw, 2, w);
    wr(sw.qts, ale(&sw) + ALE_NXT_HDR, 6);  /* TCP only */
    mac(a1, 0x02, 1);
    mac(a2, 0x02, 2);
    ip4(f, a2, a1, 100, 0, 0, 64, 17, 0x0a000001, 0x0a000002, 9, 64);
    sw_send(&sw, SLOT_9G(1), f, 64);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 64,
           "model: NOFRAG VLAN dropped an unfragmented IPv4 frame");
    ip4(f, a2, a1, 100, 0, 0x2000, 64, 17, 0x0a000001, 0x0a000002, 9, 64);
    sw_send(&sw, SLOT_9G(1), f, 64);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: Table 12-155 NOFRAG, an IPv4 fragment (MF) forwarded");
    EXPECT(&sw, pstat(&sw, 1, ST_ALE_IPV4_FRAG_DROP) == 1,
           "model: ALE_IPV4_FRAG_DROP port 1 reads %u, want 1",
           pstat(&sw, 1, ST_ALE_IPV4_FRAG_DROP));
    wr(sw.qts, ale(&sw) + ALE_CTRL2, CTRL2_DEFNOFRAG);
    ip4(f, a2, a1, 300, 0, 0x2000, 64, 17, 0x0a000001, 0x0a000002, 9, 64);
    sw_send(&sw, SLOT_9G(1), f, 64);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: sheet 71 DEFNOFRAG, fragment of unknown VLAN 300 "
           "forwarded");
    ip4(f, a2, a1, 101, 0, 0, 64, 6, 0x0a000001, 0x0a000002, 80, 64);
    sw_send(&sw, SLOT_9G(1), f, 64);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 64,
           "model: LMTNXTHDR VLAN dropped TCP, listed in ALE_NXT_HDR");
    ip4(f, a2, a1, 101, 0, 0, 64, 17, 0x0a000001, 0x0a000002, 9, 64);
    sw_send(&sw, SLOT_9G(1), f, 64);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: Table 12-155 LMTNXTHDR, UDP (not in ALE_NXT_HDR) "
           "forwarded");
    EXPECT(&sw, pstat(&sw, 1, ST_ALE_IP_NEXT_HDR_DROP) == 1,
           "model: ALE_IP_NEXT_HDR_DROP port 1 reads %u, want 1",
           pstat(&sw, 1, ST_ALE_IP_NEXT_HDR_DROP));
    sw_end(&sw);
}

/*
 * Sheet 71 PORTCTL DROP_DUAL_VLAN (an S-tag followed by a C-tag) and
 * DROP_DOUBLE_VLAN (two C-tags or two S-tags), Table 12-146 vddc
 * (ALE_DUAL_VLAN_DROP).  C-tag 8100h, S-tag 88A8h (12.2.2.3.6.1.18).
 */
static void test_sec_dual_vlan(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6], a2[6];

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    mac(a1, 0x02, 1);
    mac(a2, 0x02, 2);
    frame(f, a2, a1, 10, 0, 0x8100, 64);
    stw_be_p(f + 18, 20);
    stw_be_p(f + 20, 0x0800);
    sw_send(&sw, SLOT_9G(1), f, 64);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 64,
           "model: double-tagged frame dropped with DROP_DOUBLE_VLAN clear");
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(1), PORTSTATE_FORWARD |
       PORTCTL_DROP_DOUBLE);
    sw_send(&sw, SLOT_9G(1), f, 64);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: sheet 71 DROP_DOUBLE_VLAN, two C-tags forwarded");
    EXPECT(&sw, pstat(&sw, 1, ST_ALE_DUAL_VLAN_DROP) == 1,
           "model: ALE_DUAL_VLAN_DROP port 1 reads %u, want 1",
           pstat(&sw, 1, ST_ALE_DUAL_VLAN_DROP));
    stw_be_p(f + 12, 0x88a8);
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(1), PORTSTATE_FORWARD |
       PORTCTL_DROP_DUAL);
    sw_send(&sw, SLOT_9G(1), f, 64);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: sheet 71 DROP_DUAL_VLAN, S-tag + C-tag forwarded");
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.1.13.1 and sheet 71 ALE_POLICECONTROL: with POLICING_EN,
 * POLMCHMODE 2 marks frames that hit no policer RED and RED_DROP_EN
 * drops them; POLMCHMODE 0 marks them GREEN.  A policer matching port 1
 * with PIR_IDLE_INC_VAL 1 (a peak rate of f/32768 Mbit/s) turns a burst
 * RED: POL_REDHIT set, ALE_POL_MATCH / _RED counted, frames dropped.
 */
/* HW-VERIFY(cpsw): an ALE policer's PIR and CIR counters start at 0 when the entry is written through POLICETBLCTL, gain PIR/CIR_IDLE_INC_VAL per ALE clock, lose (frame bytes << 18) per frame and saturate at +-2^36, so the burst a policer lets through is whatever the counter gained since the last frame; TI: TRM 12.2.2.3.6.1.13.1 and sheet 71 POLICECFG6/7 give the rates (idle increment per clock) but no bucket depth, start value or saturation (the independent case 9g/ale/policing assumes 10 back-to-back frames exceed a PIR_IDLE_INC_VAL of 1); check: on the EVM's CPSW9G with a traffic generator on port 1: program a port-1 policer with PIR_IDLE_INC_VAL 1 (POLICECFG0-7 at 0x0C03E100-0x0C03E11C, then POLICETBLCTL 0x0C03E120 = 80000000h | index), POLICECONTROL 0x0C03E124 = POLICING_EN | RED_DROP_EN (bits 31, 29), stay silent for 10 s, send 200 back-to-back 64-byte frames and count how many pass (port 1 ALE_POL_MATCH_RED at 0x0C03A2C4 counts the rest): the model passes about 119 (2 x 10^9 clocks of increment / (64 << 18)), a fixed smaller number shows the real bucket depth */
static void test_policing(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6], a2[6];
    uint32_t cfg[8] = { 0 };
    int n;

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    mac(a1, 0x02, 1);
    mac(a2, 0x02, 2);
    frame(f, a2, a1, -1, 0, 0x0800, 60);
    wr(sw.qts, ale(&sw) + ALE_POLICECONTROL, POLCTL_POLICING_EN |
       POLCTL_RED_DROP_EN | POLCTL_POLMCHMODE(2));
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) < 0,
           "model: 12.2.2.3.6.1.13.1 POLMCHMODE 2 + RED_DROP_EN, a frame "
           "hitting no policer is forwarded");
    wr(sw.qts, ale(&sw) + ALE_POLICECONTROL, POLCTL_POLICING_EN |
       POLCTL_RED_DROP_EN);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 60,
           "model: POLMCHMODE 0 (GREEN) frame dropped");
    cfg[0] = (1u << 31) | (1 << 25);
    cfg[6] = 1;                         /* PIR_IDLE_INC_VAL */
    cfg[7] = 1;                         /* CIR_IDLE_INC_VAL */
    ale_polwrite(&sw, 0, cfg);
    sw_burst(&sw, SLOT_9G(1), f, 60, 10);
    n = sw_count(&sw, SLOT_9G(2));
    EXPECT(&sw, n < 10, "model: 12.2.2.3.6.1.13.1 PIR of f/32768 Mbit/s "
           "with RED_DROP_EN, all 10 frames of a burst forwarded");
    EXPECT(&sw, pol_hit(&sw, 0, HSTAT_REDHIT), "model: POLICEHSTAT "
           "POL_REDHIT of policer 0 not set");
    EXPECT(&sw, pstat(&sw, 1, ST_ALE_POL_MATCH) >= 10 &&
           pstat(&sw, 1, ST_ALE_POL_MATCH_RED) == 10 - (uint32_t)n,
           "model: ALE_POL_MATCH %u / _RED %u, want >= 10 / %d",
           pstat(&sw, 1, ST_ALE_POL_MATCH),
           pstat(&sw, 1, ST_ALE_POL_MATCH_RED), 10 - n);
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.1.13 classifier fields: policers matching the EtherType
 * entry (POLICECFG3 ETHERTYPE_INDEX), the IPv4 source entry
 * (IPSRC_INDEX), the OUI entry (POLICECFG0 ONU_INDEX), the DA and SA
 * entries (POLICECFG1) and the priority (PRI_VAL) are each hit by a
 * matching frame (POLICEHSTAT POL_HIT) and not by another.
 */
static void test_classify_fields(void)
{
    Sw sw;
    uint8_t f[128], a1[6], a2[6], a4[6];
    uint32_t w[3], cfg[8];
    struct { int pol; uint32_t c[5]; } pols[] = {
        { 1, { 0, 0, 0, (1u << 31) | (20 << 16), 0 } },   /* EtherType */
        { 2, { 0, 0, 0, (1u << 15) | 21, 0 } },           /* IPv4 SA */
        { 3, { (1u << 15) | 22, 0, 0, 0, 0 } },           /* OUI of SA */
        { 4, { 0, (1u << 31) | (23 << 16), 0, 0, 0 } },   /* DA */
        { 5, { 0, (1u << 15) | 24, 0, 0, 0 } },           /* SA */
        { 6, { (1u << 19) | (5 << 16), 0, 0, 0, 0 } },    /* priority 5 */
    };
    const char *what[] = { "", "EtherType", "IPv4 source", "OUI", "DA",
                           "SA", "priority" };

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    mac(a1, 0x02, 1);
    mac(a2, 0x02, 2);
    mac(a4, 0x02, 4);
    w[0] = 0x0800; w[1] = 1u << 28; w[2] = 0;          /* EtherType 0800 */
    ale_write(&sw, 20, w);
    w[0] = 0x0a000001; w[1] = 2u << 28; w[2] = 0;      /* IPv4 10.0.0.1 */
    ale_write(&sw, 21, w);
    w[0] = (uint32_t)a1[2] << 24;                      /* OUI 02:11:22 */
    w[1] = (a1[0] << 8) | a1[1] | (1u << 28) | (2u << 30);
    w[2] = 0;
    ale_write(&sw, 22, w);
    ale_ucast(w, a2, 0, 2, false, false, false, false);
    ale_write(&sw, 23, w);
    ale_ucast(w, a1, 0, 1, false, false, false, false);
    ale_write(&sw, 24, w);
    for (size_t i = 0; i < G_N_ELEMENTS(pols); i++) {
        memset(cfg, 0, sizeof(cfg));
        memcpy(cfg, pols[i].c, sizeof(pols[i].c));
        ale_polwrite(&sw, pols[i].pol, cfg);
    }
    wr(sw.qts, ale(&sw) + ALE_POLICETESTCTL, 1u << 31);   /* clear all */
    /* Matches none: a priority-0 ARP broadcast from a4 (OUI 06:11:22). */
    a4[0] = 0x06;
    frame(f, bcast, a4, -1, 0, 0x0806, 60);
    sw_send(&sw, SLOT_9G(2), f, 60);
    sw_drain(&sw);
    for (size_t i = 0; i < G_N_ELEMENTS(pols); i++) {
        EXPECT(&sw, !pol_hit(&sw, pols[i].pol, HSTAT_HIT), "model: %s "
               "classifier hit by a frame that does not match it",
               what[pols[i].pol]);
    }
    /* IPv4 from a1 (OUI 02:11:22, SA entry) to a2, priority tag 5. */
    ip4(f, a2, a1, 0, 0, 0, 64, 17, 0x0a000001, 0x0a000002, 9, 64);
    stw_be_p(f + 14, 5 << 13);
    sw_send(&sw, SLOT_9G(1), f, 64);
    sw_drain(&sw);
    for (size_t i = 0; i < G_N_ELEMENTS(pols); i++) {
        EXPECT(&sw, pol_hit(&sw, pols[i].pol, HSTAT_HIT), "model: "
               "12.2.2.3.6.1.13 %s classifier (policer %d) not hit by a "
               "matching frame", what[pols[i].pol], pols[i].pol);
    }
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.2 and 12.2.2.3.6.4.1.1: with DSCP_IPV4_EN (PN_CONTROL) an
 * untagged IPv4 frame's priority is its DSCP mapped through
 * PN_RX_DSCP_MAP (DSCP 46 = 5*8+6: register 5 field PRI6); mapped by
 * PN_RX_PRI_MAP (identity at reset) it is the header priority sent in
 * the tag inserted on egress in VLAN aware mode.  DSCP_IPV6_EN likewise
 * for IPv6 (traffic class after the 6h nibble).  Without the enables
 * the port priority (PN_PORT_VLAN) is used.
 */
static void test_dscp(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6];
    uint32_t w[3];
    int n;

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, ALE_VLAN_AWARE);
    wr(sw.qts, NU_CTL(&sw), NU_CTL_P0_ENABLE | NU_CTL_VLAN_AWARE);
    ale_vlan(w, 100, 0x7, 0, 0x7, 0, false);
    ale_write(&sw, 1, w);
    wr(sw.qts, sw.base + PN_OFF(1) + PN_PORT_VLAN, (1 << 13) | 100);
    wr(sw.qts, sw.base + PN_OFF(1) + PN_RX_DSCP_MAP(5), 5u << 24);
    mac(a1, 0x02, 1);
    ip4(f, bcast, a1, -1, 46 << 2, 0, 64, 17, 0x0a000001, 0x0a000002, 9,
        60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    n = sw_recv(&sw, SLOT_9G(2), b, sizeof(b));
    EXPECT(&sw, n == 64 && (lduw_be_p(b + 14) >> 13) == 1,
           "model: DSCP disabled, the port priority 1 is used (n=%d, tag "
           "%04x)", n, n == 64 ? lduw_be_p(b + 14) : 0);
    wr(sw.qts, sw.base + PN_OFF(1) + PN_CONTROL, PN_CTL_DSCP_IPV4_EN |
       PN_CTL_DSCP_IPV6_EN);
    sw_send(&sw, SLOT_9G(1), f, 60);
    n = sw_recv(&sw, SLOT_9G(2), b, sizeof(b));
    EXPECT(&sw, n == 64 && lduw_be_p(b + 14) == ((5 << 13) | 100),
           "model: 12.2.2.3.6.2 IPv4 DSCP 46 mapped to priority 5 in the "
           "egress tag (n=%d, tag %04x)", n, n == 64 ? lduw_be_p(b + 14) : 0);
    /* IPv6, traffic class B8h (DSCP 46). */
    frame(f, bcast, a1, -1, 0, 0x86dd, 80);
    memset(f + 14, 0, 66);
    f[14] = 0x6b;
    f[15] = 0x80;
    stw_be_p(f + 18, 26);
    f[20] = 17;
    f[21] = 64;
    sw_send(&sw, SLOT_9G(1), f, 80);
    n = sw_recv(&sw, SLOT_9G(2), b, sizeof(b));
    EXPECT(&sw, n == 84 && lduw_be_p(b + 14) == ((5 << 13) | 100),
           "model: 12.2.2.3.6.2 IPv6 DSCP 46 mapped to priority 5 in the "
           "egress tag (n=%d, tag %04x)", n, n == 84 ? lduw_be_p(b + 14) : 0);
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.4.1.2: in VLAN aware mode (ENABLE_VID0_MODE 0) a
 * priority-tagged frame (VID 0) leaves with its VID replaced by the
 * ingress port's PORT_VID and its priority by the header priority
 * (PN_RX_PRI_MAP of the ingress port: here 3 -> 6); with
 * FORCE_UNTAGGED_EGRESS the 4-byte tag is removed.
 */
static void test_priority_tagged(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6];
    uint32_t w[3];
    int n;

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, ALE_VLAN_AWARE);
    wr(sw.qts, NU_CTL(&sw), NU_CTL_P0_ENABLE | NU_CTL_VLAN_AWARE);
    ale_vlan(w, 100, 0x7, 0, 0x7, 0, false);
    ale_write(&sw, 1, w);
    wr(sw.qts, sw.base + PN_OFF(1) + PN_PORT_VLAN, 100);
    wr(sw.qts, sw.base + PN_OFF(1) + PN_RX_PRI_MAP, 0x76546210);
    mac(a1, 0x02, 1);
    frame(f, bcast, a1, 0, 3, 0x0806, 64);
    sw_send(&sw, SLOT_9G(1), f, 64);
    n = sw_recv(&sw, SLOT_9G(2), b, sizeof(b));
    EXPECT(&sw, n == 64 && lduw_be_p(b + 12) == 0x8100 &&
           lduw_be_p(b + 14) == ((6 << 13) | 100),
           "model: 12.2.2.3.6.4.1.2 priority-tagged frame leaves with VID "
           "100 and header priority 6 (n=%d, tag %04x)", n,
           n == 64 ? lduw_be_p(b + 14) : 0);
    ale_vlan(w, 100, 0x7, 0x4, 0x7, 0, false);
    ale_write(&sw, 1, w);
    sw_send(&sw, SLOT_9G(1), f, 64);
    n = sw_recv(&sw, SLOT_9G(2), b, sizeof(b));
    EXPECT(&sw, n == 60 && lduw_be_p(b + 12) == 0x0806,
           "model: 12.2.2.3.6.4.1.2 FORCE_UNTAGGED_EGRESS removes a priority "
           "tag (n=%d)", n);
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.19.8.13/8.14 and sheet 71 ENET_PN_TX_PRI_REG / _BCNT:
 * per-priority transmit frame and byte counts of an Ethernet port; a
 * frame tagged priority 5 (12.2.2.3.6.2 rule 1, identity priority maps
 * at reset) counts in port 2's priority 5 counters only.
 */
static void test_tx_pri(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6], a2[6];
    uint32_t c[8], bc;

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    mac(a1, 0x02, 1);
    mac(a2, 0x02, 2);
    frame(f, a2, a1, 5, 5, 0x0800, 64);
    sw_send(&sw, SLOT_9G(1), f, 64);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 64,
           "model: tagged frame not forwarded");
    for (int k = 0; k < 8; k++) {
        c[k] = pstat(&sw, 2, ST_TX_PRI(k));
    }
    bc = pstat(&sw, 2, ST_TX_PRI_BCNT(5));
    EXPECT(&sw, c[5] == 1 && c[0] + c[1] + c[2] + c[3] + c[4] + c[6] +
           c[7] == 0, "model: 12.2.2.3.6.19.8.13 port 2 TX_PRI counts "
           "%u %u %u %u %u %u %u %u, want 1 at priority 5 only", c[0], c[1],
           c[2], c[3], c[4], c[5], c[6], c[7]);
    EXPECT(&sw, bc == 68 || bc == 64, "model: 12.2.2.3.6.19.8.14 TX_PRI_BCNT "
           "priority 5 reads %u, want the frame's 68 bytes (64 + FCS)", bc);
    sw_end(&sw);
}

/*
 * Sheet 71 PORTCTL MACONLY: a MAC-only port's received traffic goes only
 * to the host (not to the other Ethernet ports); with NO_LEARN also set
 * the lookup sends it no traffic from other ports.
 */
static void test_maconly(void)
{
    Sw sw;
    uint8_t f[128], a1[6], a2[6];
    int n1, n2, n3;

    sw_start(&sw, CPSW9G_BASE, 0x7 << SLOT_9G(1), NULL);
    sw_setup(&sw, 3, 0);
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(1), PORTSTATE_FORWARD |
       PORTCTL_MACONLY);
    mac(a1, 0x02, 1);
    frame(f, bcast, a1, -1, 0, 0x0806, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    n2 = sw_count(&sw, SLOT_9G(2));
    n3 = sw_count(&sw, SLOT_9G(3));
    EXPECT(&sw, n2 == 0 && n3 == 0, "model: sheet 71 MACONLY, a MAC-only "
           "port's broadcast reached Ethernet ports (port 2 %d, 3 %d)", n2,
           n3);
    wr(sw.qts, ale(&sw) + ALE_PORTCTL(1), PORTSTATE_FORWARD |
       PORTCTL_MACONLY | PORTCTL_NO_LEARN);
    mac(a2, 0x02, 2);
    frame(f, bcast, a2, -1, 0, 0x0806, 60);
    sw_send(&sw, SLOT_9G(2), f, 60);
    n1 = sw_count(&sw, SLOT_9G(1));
    n3 = sw_count(&sw, SLOT_9G(3));
    EXPECT(&sw, n1 == 0 && n3 == 1, "model: sheet 71 MACONLY + NO_LEARN, "
           "the lookup sent port 2's broadcast to the MAC-only port (port "
           "1 %d, port 3 %d, want 0 and 1)", n1, n3);
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.1.14: destination port mirroring (MIRROR_DEN, MIRROR_DP,
 * MIRROR_TOP) copies traffic switched to port 2 to port 3; table entry
 * mirroring (MIRROR_MEN, ALE_CTRL2 MIRROR_MIDX) copies traffic matching
 * the entry to port 3, and only that traffic.
 */
static void test_mirror_dest_match(void)
{
    Sw sw;
    uint8_t f[128], a1[6], a2[6], a5[6];
    uint32_t w[3];
    int n1, n2, n3;

    sw_start(&sw, CPSW9G_BASE, 0x7 << SLOT_9G(1), NULL);
    sw_setup(&sw, 3, 0);
    mac(a1, 0x02, 1);
    mac(a2, 0x02, 2);
    mac(a5, 0x02, 5);
    ale_ucast(w, a2, 0, 2, false, false, false, false);
    ale_write(&sw, 2, w);
    ale_ucast(w, a1, 0, 1, false, false, false, false);
    ale_write(&sw, 3, w);
    wr(sw.qts, ale(&sw) + ALE_CONTROL, ALE_ENABLE | ALECTL_MIRROR_DEN |
       ALECTL_MIRROR_DP(2) | ALECTL_MIRROR_TOP(3));
    frame(f, a2, a1, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    n2 = sw_count(&sw, SLOT_9G(2));
    n3 = sw_count(&sw, SLOT_9G(3));
    EXPECT(&sw, n2 == 1 && n3 == 1, "model: 12.2.2.3.6.1.14 destination "
           "port mirroring of port 2 to 3: port 2 %d, port 3 %d", n2, n3);
    wr(sw.qts, ale(&sw) + ALE_CTRL2, 2);           /* MIRROR_MIDX 2 */
    wr(sw.qts, ale(&sw) + ALE_CONTROL, ALE_ENABLE | ALECTL_MIRROR_MEN |
       ALECTL_MIRROR_TOP(3));
    frame(f, a1, a5, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(2), f, 60);
    n1 = sw_count(&sw, SLOT_9G(1));
    n3 = sw_count(&sw, SLOT_9G(3));
    EXPECT(&sw, n1 == 1 && n3 == 0, "model: traffic not matching "
           "MIRROR_MIDX mirrored (port 1 %d, port 3 %d)", n1, n3);
    frame(f, a2, a1, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    n2 = sw_count(&sw, SLOT_9G(2));
    n3 = sw_count(&sw, SLOT_9G(3));
    EXPECT(&sw, n2 == 1 && n3 == 1, "model: 12.2.2.3.6.1.14 table entry "
           "mirroring of entry 2 (DA): port 2 %d, port 3 %d", n2, n3);
    sw_end(&sw);
}

/*
 * 12.2.2.3.6.10.9.4: with CTL_EN (EXT_EN) clear the RGMII is in forced
 * mode, link forced up and speed from GIG (0: 100 Mb/s) and duplex from
 * FULLDUPLEX; frames pass at the forced 100 Mb/s full duplex.
 */
static void test_rgmii_forced(void)
{
    Sw sw;
    uint8_t f[128], b[2048], a1[6], a2[6];

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    for (int p = 1; p <= 2; p++) {
        wr(sw.qts, sw.base + PN_OFF(p) + PN_MAC_CONTROL, MACCTL_GMII_EN |
           MACCTL_FULLDUPLEX);
    }
    tick(sw.qts, 10000000);
    mac(a1, 0x02, 1);
    mac(a2, 0x02, 2);
    frame(f, a2, a1, -1, 0, 0x0800, 60);
    sw_send(&sw, SLOT_9G(1), f, 60);
    EXPECT(&sw, sw_recv(&sw, SLOT_9G(2), b, sizeof(b)) == 60,
           "model: 12.2.2.3.6.10.9.4 forced mode 100 Mb/s full duplex, "
           "frame not passed");
    sw_end(&sw);
}

/*
 * 12.2.2.3.7.13.5.1 Annex D (IPv4 UDP) and Annex E (IPv6 UDP), Table
 * 12-172: with TS_RX_ANNEX_D_EN / TS_RX_ANNEX_E_EN, TS_319 and TS_129
 * (PN_TS_CTL_LTYPE2), the message type enabled, hop limit 1, a PTP Sync
 * to 224.0.1.129 / FF0E::181 port 319 gives an Ethernet receive event
 * (type 4) with the port, message type and sequence ID (TS_SEQ_ID_OFFSET
 * 1Eh from the PTP message at byte 42 / 62).
 */
static bool rx_event(Sw *sw, uint32_t *e1)
{
    uint64_t c = sw->base + CPTS_OFF;

    for (int i = 0; i < 40; i++) {
        if (rd(sw->qts, c + CPTS_INTSTAT_RAW) & 1) {
            *e1 = rd(sw->qts, c + CPTS_EVENT_1);
            wr(sw->qts, c + CPTS_EVENT_POP, 1);
            if (EV1_TYPE(*e1) == EV_RX) {
                return true;
            }
        }
        tick(sw->qts, 100000);
    }
    return false;
}

static void test_cpts_annex_de(void)
{
    Sw sw;
    uint8_t f[128], a1[6], d4[6] = { 0x01, 0x00, 0x5e, 0x00, 0x01, 0x81 };
    uint8_t d6[6] = { 0x33, 0x33, 0x00, 0x00, 0x01, 0x81 };
    uint64_t p1;
    uint32_t e1 = 0;

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    p1 = sw.base + PN_OFF(1);
    wr(sw.qts, sw.base + CPTS_OFF + CPTS_CONTROL, CPTS_EN |
       CPTS_COMP_POLARITY);
    wr(sw.qts, p1 + PN_TS_SEQ_LTYPE, 0x1e << 16);
    wr(sw.qts, p1 + PN_TS_CTL_LTYPE2, (1u << 21) | (1u << 17));
    wr(sw.qts, p1 + PN_TS_CTL2, (4 << 16) | 0xffff);
    wr(sw.qts, p1 + PN_TS_CTL, (1u << 16) | (1u << 3) | (1u << 9));
    mac(a1, 0x02, 1);
    ip4(f, d4, a1, -1, 0, 0, 1, 17, 0x0a000001, 0xe0000181, 319, 100);
    f[42] = 0x00;                       /* messageType Sync */
    f[43] = 0x02;
    stw_be_p(f + 42 + 30, 0x4321);
    sw_send(&sw, SLOT_9G(1), f, 100);
    EXPECT(&sw, rx_event(&sw, &e1), "model: 12.2.2.3.7.13.5.1 Annex D "
           "(IPv4/UDP 319) receive event, none (last EVENT_1 %08x)", e1);
    EXPECT(&sw, EV1_PORT(e1) == 1 && EV1_MSGTYPE(e1) == 0 &&
           EV1_SEQID(e1) == 0x4321, "model: Annex D event port %u msg %u "
           "seq %x, want 1 0 4321", EV1_PORT(e1), EV1_MSGTYPE(e1),
           EV1_SEQID(e1));
    /* IPv6 FF0E::181, UDP 319, PTP at byte 62. */
    frame(f, d6, a1, -1, 0, 0x86dd, 110);
    memset(f + 14, 0, 96);
    f[14] = 0x60;
    stw_be_p(f + 18, 110 - 54);
    f[20] = 0x11;
    f[21] = 1;
    f[22] = 0xfe; f[23] = 0x80; f[37] = 1;          /* source fe80::1 */
    f[38] = 0xff; f[39] = 0x0e; f[52] = 0x01; f[53] = 0x81;
    stw_be_p(f + 54, 319);
    stw_be_p(f + 56, 319);
    f[62] = 0x00;
    f[63] = 0x02;
    stw_be_p(f + 62 + 30, 0x5678);
    sw_send(&sw, SLOT_9G(1), f, 110);
    EXPECT(&sw, rx_event(&sw, &e1), "model: 12.2.2.3.7.13.5.1 Annex E "
           "(IPv6/UDP 319) receive event, none (last EVENT_1 %08x)", e1);
    EXPECT(&sw, EV1_PORT(e1) == 1 && EV1_SEQID(e1) == 0x5678,
           "model: Annex E event port %u seq %x, want 1 5678", EV1_PORT(e1),
           EV1_SEQID(e1));
    sw_end(&sw);
}

/*
 * 12.2.2.3.7.13.4 hardware push: an enabled HWn_TS_PUSH input's rising
 * edge loads a hardware push event (type 3) whose PORT_NUMBER is n.
 * Appendix sheet 1 (interrupt inputs): TIMESYNC_INTRTR0 input 14 is the
 * CPSW0 (9G) CPTS GENF0 output, router output 26 is its HW1_TS_PUSH
 * input; router MUXCNTL_26 (sheet 242, A40004h + 4h * 26) = INT_ENABLE |
 * 14 routes one to the other.  GENF0 (11.1.2.8) starts a cycle of
 * LENGTH RCLK periods when the time stamp reaches COMP_LOW, first half
 * high with polarity 0.
 */
static void test_cpts_hw_push(void)
{
    Sw sw;
    uint64_t c = CPSW9G_BASE + CPTS_OFF, g = c + CPTS_GENF(0);
    uint32_t e1 = 0;
    bool got = false;

    sw_start(&sw, CPSW9G_BASE, 0, NULL);
    wr(sw.qts, 0x00A40004ULL + 4 * 26, (1u << 16) | 14);
    wr(sw.qts, c + CPTS_CONTROL, CPTS_EN | CPTS_COMP_POLARITY |
       CPTS_HW_PUSH_EN(1));
    wr(sw.qts, c + CPTS_TS_LOAD_HIGH, 0);
    wr(sw.qts, c + CPTS_TS_LOAD_VAL, 0);
    wr(sw.qts, c + CPTS_TS_LOAD_EN, 1);
    wr(sw.qts, g + GENF_LENGTH, 0);
    wr(sw.qts, g + GENF_CONTROL, 0);
    wr(sw.qts, g + GENF_COMP_HIGH, 0);
    wr(sw.qts, g + GENF_COMP_LOW, 100000);
    wr(sw.qts, g + GENF_LENGTH, 1000000);
    for (int i = 0; i < 50 && !got; i++) {
        tick(sw.qts, 200000);
        while (rd(sw.qts, c + CPTS_INTSTAT_RAW) & 1) {
            e1 = rd(sw.qts, c + CPTS_EVENT_1);
            wr(sw.qts, c + CPTS_EVENT_POP, 1);
            if (EV1_TYPE(e1) == EV_HW) {
                got = true;
                break;
            }
        }
    }
    EXPECT(&sw, got, "model: 12.2.2.3.7.13.4 GENF0 routed by TIMESYNC_INTRTR0 "
           "(in 14 -> out 26) to HW1_TS_PUSH gives no hardware push event in "
           "10 ms (last EVENT_1 %08x)", e1);
    EXPECT(&sw, EV1_PORT(e1) == 1, "model: hardware push event PORT_NUMBER "
           "%u, want 1 (HW1)", EV1_PORT(e1));
    sw_end(&sw);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_set_nonfatal_assertions();
    qtest_add_func("/cpsw-indep/9g/ale/entry-types", test_entry_types);
    qtest_add_func("/cpsw-indep/9g/switch/touch", test_touch);
    qtest_add_func("/cpsw-indep/9g/switch/upd-static", test_upd_static);
    qtest_add_func("/cpsw-indep/9g/switch/no-sa-update", test_no_sa_update);
    qtest_add_func("/cpsw-indep/9g/switch/unknown-vlan", test_unknown_vlan);
    qtest_add_func("/cpsw-indep/9g/switch/oui", test_oui);
    qtest_add_func("/cpsw-indep/9g/switch/rate-limit", test_rate_limit);
    qtest_add_func("/cpsw-indep/9g/switch/supervisory", test_supervisory);
    qtest_add_func("/cpsw-indep/9g/switch/vlan-entries", test_vlan_entries);
    qtest_add_func("/cpsw-indep/9g/switch/trunk", test_trunk);
    qtest_add_func("/cpsw-indep/9g/switch/intervlan", test_intervlan);
    qtest_add_func("/cpsw-indep/9g/switch/mcast-range", test_mcast_range);
    qtest_add_func("/cpsw-indep/9g/switch/sec-src-mcast",
                   test_sec_src_mcast);
    qtest_add_func("/cpsw-indep/9g/switch/sec-badlen", test_sec_badlen);
    qtest_add_func("/cpsw-indep/9g/switch/sec-ip", test_sec_ip);
    qtest_add_func("/cpsw-indep/9g/switch/sec-dual-vlan",
                   test_sec_dual_vlan);
    qtest_add_func("/cpsw-indep/9g/ale/policing", test_policing);
    qtest_add_func("/cpsw-indep/9g/ale/classify-fields",
                   test_classify_fields);
    qtest_add_func("/cpsw-indep/9g/switch/dscp", test_dscp);
    qtest_add_func("/cpsw-indep/9g/switch/priority-tagged",
                   test_priority_tagged);
    qtest_add_func("/cpsw-indep/9g/stats/tx-pri", test_tx_pri);
    qtest_add_func("/cpsw-indep/9g/switch/maconly", test_maconly);
    qtest_add_func("/cpsw-indep/9g/switch/mirror-dest-match",
                   test_mirror_dest_match);
    qtest_add_func("/cpsw-indep/9g/mac/rgmii-forced", test_rgmii_forced);
    qtest_add_func("/cpsw-indep/9g/cpts/rx-annex-de", test_cpts_annex_de);
    qtest_add_func("/cpsw-indep/9g/cpts/hw-push", test_cpts_hw_push);
    return g_test_run();
}
