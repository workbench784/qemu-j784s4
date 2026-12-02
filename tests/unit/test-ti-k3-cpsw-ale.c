/*
 * Unit test of the TI K3 CPSW ALE core (hw/net/ti-k3-cpsw-ale.c): table
 * access through TBLCTL, CLEAR, and the forwarding decisions TI's Linux
 * 6.12.57 relies on in mac-only mode (CPSW2G: 64 entries, 2 ports)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The entries are built the way Linux's cpsw_ale.c (TI 11.02.18) builds
 * them: type 61:60, VLAN 59:48, address 47:0 (first byte at 47:40), port
 * mask or port number from bit 66, blocked 65; NU VLAN entries with the
 * member list at 0 and the multicast masks as MSK_MUX indices at 22:20
 * (unregistered) and 46:44 (registered).
 */

#include "qemu/osdep.h"
#include "hw/net/ti-k3-cpsw-ale.h"

#define HOST    1u
#define P1      2u

static const uint8_t mac_host[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
static const uint8_t mac_other[6] = { 0x02, 0x99, 0x88, 0x77, 0x66, 0x55 };
static const uint8_t mac_bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static const uint8_t mac_mcast[6] = { 0x01, 0x00, 0x5e, 0x00, 0x00, 0x01 };
/* the source of test frames (SA = DA would be dropped) */
static const uint8_t mac_src[6] = { 0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0xee };

static void ale_new(TIK3CpswAle *ale)
{
    ti_k3_cpsw_ale_init(ale, 64, 2, true, 0x00293904, 0x140);
}

static void wr(TIK3CpswAle *ale, uint32_t off, uint32_t val)
{
    g_assert_true(ti_k3_cpsw_ale_write(ale, off, val));
}

static uint32_t rd(TIK3CpswAle *ale, uint32_t off)
{
    uint32_t v;

    g_assert_true(ti_k3_cpsw_ale_read(ale, off, &v));
    return v;
}

/* Write @e (e[0] = TBLW0) at @idx through the registers, as Linux does. */
static void table_write(TIK3CpswAle *ale, unsigned idx, const uint32_t *e)
{
    wr(ale, TI_K3_ALE_TBLW0, e[0]);
    wr(ale, TI_K3_ALE_TBLW1, e[1]);
    wr(ale, TI_K3_ALE_TBLW2, e[2]);
    wr(ale, TI_K3_ALE_TBLCTL, TI_K3_ALE_TBLCTL_WRITE | idx);
}

static void table_read(TIK3CpswAle *ale, unsigned idx, uint32_t *e)
{
    wr(ale, TI_K3_ALE_TBLCTL, idx);
    e[0] = rd(ale, TI_K3_ALE_TBLW0);
    e[1] = rd(ale, TI_K3_ALE_TBLW1);
    e[2] = rd(ale, TI_K3_ALE_TBLW2);
}

static void set_addr(uint32_t *e, const uint8_t *mac)
{
    for (int i = 0; i < 6; i++) {
        ti_k3_cpsw_ale_set_field(e, 40 - 8 * i, 8, mac[i]);
    }
}

static void ucast_entry(uint32_t *e, const uint8_t *mac, int vid,
                        unsigned port, bool blocked)
{
    memset(e, 0, 12);
    ti_k3_cpsw_ale_set_field(e, 60, 2, vid < 0 ? TI_K3_ALE_TYPE_ADDR
                                              : TI_K3_ALE_TYPE_VLAN_ADDR);
    if (vid >= 0) {
        ti_k3_cpsw_ale_set_field(e, 48, 12, vid);
    }
    set_addr(e, mac);
    /* secure, or blocked: both set make a supervisory entry (TRM) */
    ti_k3_cpsw_ale_set_field(e, 64, 1, !blocked);
    ti_k3_cpsw_ale_set_field(e, 65, 1, blocked);
    ti_k3_cpsw_ale_set_field(e, 66, 1, port);       /* port_num, 1 bit */
}

static void mcast_entry(uint32_t *e, const uint8_t *mac, int vid,
                        uint32_t mask)
{
    memset(e, 0, 12);
    ti_k3_cpsw_ale_set_field(e, 60, 2, vid < 0 ? TI_K3_ALE_TYPE_ADDR
                                              : TI_K3_ALE_TYPE_VLAN_ADDR);
    if (vid >= 0) {
        ti_k3_cpsw_ale_set_field(e, 48, 12, vid);
    }
    set_addr(e, mac);
    ti_k3_cpsw_ale_set_field(e, 62, 2, 3);          /* forwarding state */
    ti_k3_cpsw_ale_set_field(e, 66, 2, mask);
}

static void vlan_entry(uint32_t *e, unsigned vid, uint32_t member,
                       unsigned unreg_idx, unsigned reg_idx)
{
    memset(e, 0, 12);
    ti_k3_cpsw_ale_set_field(e, 60, 2, TI_K3_ALE_TYPE_VLAN);
    ti_k3_cpsw_ale_set_field(e, 48, 12, vid);
    ti_k3_cpsw_ale_set_field(e, 0, 2, member);
    ti_k3_cpsw_ale_set_field(e, 20, 3, unreg_idx);
    ti_k3_cpsw_ale_set_field(e, 44, 3, reg_idx);
}

static size_t frame(uint8_t *buf, const uint8_t *dst, int vid)
{
    memset(buf, 0, 64);
    memcpy(buf, dst, 6);
    memcpy(buf + 6, mac_src, 6);
    if (vid >= 0) {
        buf[12] = 0x81;
        buf[13] = 0x00;
        buf[14] = vid >> 8;
        buf[15] = vid;
        buf[16] = 0x08;
    } else {
        buf[12] = 0x08;
    }
    return 64;
}

/* The state Linux's am65_cpsw_nuss_common_open + mac-only port set up. */
static void linux_open(TIK3CpswAle *ale)
{
    uint32_t e[3];

    wr(ale, TI_K3_ALE_CONTROL, TI_K3_ALE_CTL_ENABLE | TI_K3_ALE_CTL_CLEAR);
    wr(ale, TI_K3_ALE_CONTROL, rd(ale, TI_K3_ALE_CONTROL) |
                               TI_K3_ALE_CTL_VLAN_AWARE);
    wr(ale, TI_K3_ALE_THREADMAPDEF, TI_K3_ALE_THREAD_DEF_EN | 0);
    wr(ale, TI_K3_ALE_PORTCTL0, TI_K3_ALE_PORT_STATE_FWD);
    wr(ale, TI_K3_ALE_PORTCTL0 + 4, TI_K3_ALE_PORT_STATE_FWD |
                                    TI_K3_ALE_PORT_MACONLY | (1 << 4));
    /* VLAN 0, members host + port 1, unregistered mask in MSK_MUX1 */
    vlan_entry(e, 0, HOST | P1, 1, 0);
    table_write(ale, 0, e);
    wr(ale, TI_K3_ALE_MSK_MUX0 + 4, HOST | P1);
    ucast_entry(e, mac_host, 0, 0, false);
    table_write(ale, 1, e);
    mcast_entry(e, mac_bcast, 0, HOST | P1);
    table_write(ale, 2, e);
}

static void test_resets(void)
{
    TIK3CpswAle ale;
    uint32_t v;

    ale_new(&ale);
    g_assert_cmphex(rd(&ale, TI_K3_ALE_MOD_VER), ==, 0x00293904);
    g_assert_cmphex(rd(&ale, TI_K3_ALE_STATUS), ==, 0x140);
    g_assert_cmphex(rd(&ale, TI_K3_ALE_CONTROL), ==, 0);
    g_assert_cmphex(rd(&ale, TI_K3_ALE_MSK_MUX0), ==, 3);
    g_assert_cmphex(rd(&ale, TI_K3_ALE_PORTCTL0 + 4), ==, 0);
    /* read-only */
    wr(&ale, TI_K3_ALE_STATUS, 0);
    g_assert_cmphex(rd(&ale, TI_K3_ALE_STATUS), ==, 0x140);
    /* the policers (8 from STATUS 15:8 = 1) are the core's now */
    g_assert_true(ti_k3_cpsw_ale_read(&ale, 0x100, &v));
    g_assert_true(ti_k3_cpsw_ale_write(&ale, 0x120, 1));
    g_assert_false(ti_k3_cpsw_ale_read(&ale, 0x130, &v));
    /* PORTCTL beyond the ports */
    g_assert_false(ti_k3_cpsw_ale_read(&ale, TI_K3_ALE_PORTCTL0 + 8, &v));
}

static void test_table(void)
{
    TIK3CpswAle ale;
    uint32_t e[3] = { 0x11111111, 0x22222222, 0x00000033 }, r[3];

    ale_new(&ale);
    table_write(&ale, 63, e);
    /* the registers are overwritten by a read of another entry */
    table_read(&ale, 5, r);
    g_assert_cmphex(r[0] | r[1] | r[2], ==, 0);
    table_read(&ale, 63, r);
    g_assert_cmphex(r[0], ==, e[0]);
    g_assert_cmphex(r[1], ==, e[1]);
    g_assert_cmphex(r[2], ==, e[2]);
    g_assert_cmphex(rd(&ale, TI_K3_ALE_TBLCTL), ==, 63);
    /*
     * TABLEIDX is 6 bits on a 64-entry ALE (sheet 69 ALE_TBLCTL 5:0): the
     * bits above it are dropped, so 64 reads entry 0 and 3FFh, TI's CSL's
     * table-size probe, reads back 63 (64 entries)
     */
    wr(&ale, TI_K3_ALE_TBLCTL, 64);
    g_assert_cmphex(rd(&ale, TI_K3_ALE_TBLCTL), ==, 0);
    wr(&ale, TI_K3_ALE_TBLCTL, 0x3ff);
    g_assert_cmphex(rd(&ale, TI_K3_ALE_TBLCTL), ==, 63);
    g_assert_cmphex(rd(&ale, TI_K3_ALE_TBLW0), ==, e[0]);

    /* CLEAR_TABLE empties it and self-clears; ENABLE stays */
    wr(&ale, TI_K3_ALE_CONTROL, TI_K3_ALE_CTL_ENABLE | TI_K3_ALE_CTL_CLEAR |
                                TI_K3_ALE_CTL_AGE_OUT_NOW);
    g_assert_cmphex(rd(&ale, TI_K3_ALE_CONTROL), ==, TI_K3_ALE_CTL_ENABLE);
    table_read(&ale, 63, r);
    g_assert_cmphex(r[0] | r[1] | r[2], ==, 0);
}

static void test_fields(void)
{
    uint32_t e[3] = { 0 };

    /* a field across words: Linux's port mask at 66 lies in word 2 */
    ti_k3_cpsw_ale_set_field(e, 30, 4, 0xf);
    g_assert_cmphex(e[0], ==, 0xc0000000);
    g_assert_cmphex(e[1], ==, 0x3);
    g_assert_cmphex(ti_k3_cpsw_ale_get_field(e, 30, 4), ==, 0xf);
    set_addr(e, mac_host);
    g_assert_cmphex(e[0], ==, 0x22334455);
    g_assert_cmphex(e[1] & 0xffff, ==, 0x0211);
}

static void test_unicast(void)
{
    TIK3CpswAle ale;
    TIK3CpswAleReason why;
    uint8_t f[64];
    size_t len;

    ale_new(&ale);
    linux_open(&ale);

    /* to the host's MAC: host */
    len = frame(f, mac_host, -1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, &why), ==,
                    HOST);
    g_assert_cmpint(why, ==, TI_K3_ALE_FWD);
    /* tagged with VLAN 0 too */
    len = frame(f, mac_host, 0);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, NULL), ==,
                    HOST);
    /* an unknown unicast: not to the host without P0_UNI_FLOOD */
    len = frame(f, mac_other, -1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, &why), ==, 0);
    g_assert_cmpint(why, ==, TI_K3_ALE_DROP_NO_PORT);
    /* ... with it, or with MACONLY_CAF (promiscuous), it is */
    wr(&ale, TI_K3_ALE_CONTROL, rd(&ale, TI_K3_ALE_CONTROL) |
                                TI_K3_ALE_CTL_P0_UNI_FLOOD);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, NULL), ==,
                    HOST);
    wr(&ale, TI_K3_ALE_CONTROL, rd(&ale, TI_K3_ALE_CONTROL) &
                                ~TI_K3_ALE_CTL_P0_UNI_FLOOD);
    wr(&ale, TI_K3_ALE_PORTCTL0 + 4, rd(&ale, TI_K3_ALE_PORTCTL0 + 4) |
                                     TI_K3_ALE_PORT_MACONLY_CAF);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, NULL), ==,
                    HOST);
}

/*
 * MACONLY_CAF on a MAC-only port: every frame to the host, also one
 * tagged with a VLAN no entry knows (a Linux bridge over a multi-MAC
 * port, which is promiscuous), with the tag as it came; without CAF that
 * frame is dropped (unknown VLAN, UVLAN_MEMBER 0).  Register sheets
 * 70/71, ALE_PORTCTL0 bit 13: "transfer all received good frames".
 */
static void test_maconly_caf(void)
{
    TIK3CpswAle ale;
    TIK3CpswAleRoute r;
    uint8_t f[64];
    size_t len;

    ale_new(&ale);
    linux_open(&ale);
    len = frame(f, mac_bcast, 10);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, NULL), ==, 0);
    len = frame(f, mac_other, 10);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, NULL), ==, 0);
    wr(&ale, TI_K3_ALE_PORTCTL0 + 4, rd(&ale, TI_K3_ALE_PORTCTL0 + 4) |
                                     TI_K3_ALE_PORT_MACONLY_CAF);
    for (int vid = -1; vid <= 10; vid += 11) {
        len = frame(f, mac_bcast, vid);
        ti_k3_cpsw_ale_lookup(&ale, 1, f, len, 0, &r);
        g_assert_cmphex(r.mask, ==, HOST);
        g_assert_cmpint(r.reason, ==, TI_K3_ALE_FWD);
        len = frame(f, mac_other, vid);
        g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, NULL), ==,
                        HOST);
    }
    /* CAF without MACONLY: a normal lookup, the unknown VLAN dropped */
    wr(&ale, TI_K3_ALE_PORTCTL0 + 4, rd(&ale, TI_K3_ALE_PORTCTL0 + 4) &
                                     ~TI_K3_ALE_PORT_MACONLY);
    len = frame(f, mac_bcast, 10);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, NULL), ==, 0);
}

static void test_blocked_and_vlan(void)
{
    TIK3CpswAle ale;
    TIK3CpswAleReason why;
    uint32_t e[3];
    uint8_t f[64];
    size_t len;

    ale_new(&ale);
    linux_open(&ale);

    /* a blocked destination */
    ucast_entry(e, mac_other, -1, 0, true);
    table_write(&ale, 3, e);
    len = frame(f, mac_other, -1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, &why), ==, 0);
    g_assert_cmpint(why, ==, TI_K3_ALE_DROP_BLOCKED);

    /* VLAN 5 is unknown: the unknown-VLAN registers decide */
    len = frame(f, mac_bcast, 5);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, NULL), ==, 0);
    wr(&ale, TI_K3_ALE_UVLAN_MEMBER, HOST | P1);
    wr(&ale, TI_K3_ALE_UVLAN_URCAST, HOST | P1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, NULL), ==,
                    HOST);
    /* the host's VLAN_ADDR entry is VLAN 0's only */
    len = frame(f, mac_host, 5);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, NULL), ==, 0);
    /* untagged frames take the ingress PORT_VLAN */
    len = frame(f, mac_host, -1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 5, NULL), ==, 0);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, NULL), ==,
                    HOST);
}

static void test_multicast(void)
{
    TIK3CpswAle ale;
    uint32_t e[3];
    uint8_t f[64];
    size_t len;

    ale_new(&ale);
    linux_open(&ale);

    /* broadcast: the registered entry, masked by MSK_MUX0 (3) */
    len = frame(f, mac_bcast, -1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, NULL), ==,
                    HOST);
    /* MSK_MUX0 is read-only (sheet 70 l.3E0C0h: access R, reset 3) */
    wr(&ale, TI_K3_ALE_MSK_MUX0, P1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, NULL), ==,
                    HOST);

    /* unregistered multicast: VLAN 0's unregistered mask, MSK_MUX1 */
    len = frame(f, mac_mcast, -1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, NULL), ==,
                    HOST);
    wr(&ale, TI_K3_ALE_MSK_MUX0 + 4, P1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, NULL), ==, 0);
    /* registered (as Linux's ndo_set_rx_mode adds it): its entry */
    mcast_entry(e, mac_mcast, 0, HOST | P1);
    table_write(&ale, 4, e);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, NULL), ==,
                    HOST);

    /*
     * from the host (dst tag 0): the lookup sends nothing to a MACONLY
     * port with NO_LEARN (sheets 70/71 PORTCTL MACONLY; TI's drivers
     * direct their packets), without NO_LEARN the host's broadcast goes
     * out on port 1
     */
    len = frame(f, mac_bcast, -1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 0, f, len, 0, NULL), ==, 0);
    wr(&ale, TI_K3_ALE_PORTCTL0 + 4, TI_K3_ALE_PORT_STATE_FWD |
                                     TI_K3_ALE_PORT_MACONLY);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 0, f, len, 0, NULL), ==, P1);
}

static void test_states(void)
{
    TIK3CpswAle ale;
    TIK3CpswAleReason why;
    uint8_t f[64];
    size_t len;

    ale_new(&ale);
    linux_open(&ale);
    len = frame(f, mac_host, -1);

    /* ingress port blocked/learning/disabled: dropped */
    for (uint32_t st = 0; st < 3; st++) {
        wr(&ale, TI_K3_ALE_PORTCTL0 + 4, TI_K3_ALE_PORT_MACONLY | st);
        g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, &why), ==,
                        0);
        g_assert_cmpint(why, ==, TI_K3_ALE_DROP_PORT_STATE);
    }
    wr(&ale, TI_K3_ALE_PORTCTL0 + 4, TI_K3_ALE_PORT_MACONLY |
                                     TI_K3_ALE_PORT_STATE_FWD);
    /* the host port not forwarding: nothing reaches it */
    wr(&ale, TI_K3_ALE_PORTCTL0, 0);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, &why), ==, 0);
    g_assert_cmpint(why, ==, TI_K3_ALE_DROP_NO_PORT);
    /* BYPASS: everything to the host, whatever the states */
    wr(&ale, TI_K3_ALE_CONTROL, rd(&ale, TI_K3_ALE_CONTROL) |
                                TI_K3_ALE_CTL_BYPASS);
    wr(&ale, TI_K3_ALE_PORTCTL0 + 4, 0);
    len = frame(f, mac_other, -1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, NULL), ==,
                    HOST);
    /* ALE disabled: dropped */
    wr(&ale, TI_K3_ALE_CONTROL, 0);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 0, &why), ==, 0);
    g_assert_cmpint(why, ==, TI_K3_ALE_DROP_DISABLED);
}

/*
 * Policing (sheet 69 POLICECFG1/6, POLICECONTROL, POLICETESTCTL,
 * POLICEHSTAT, THREADMAPCTL/VAL): entry 0 matches the DA entry 1 (the
 * host's address), PIR 1 per clock at 1 GHz, so a 68-byte frame (64 +
 * FCS) costs 68 << 18 clocks; RED_DROP_EN drops the second frame.
 */
static void test_policing(void)
{
    TIK3CpswAle ale;
    TIK3CpswAleRoute r;
    uint8_t f[64];
    size_t len;

    ale_new(&ale);
    linux_open(&ale);
    ale.clock_hz = 1000000000;
    ale.now_ns = 1000;
    wr(&ale, 0x104, (1u << 31) | (1u << 16));      /* DST_MEN, DST_INDEX 1 */
    wr(&ale, 0x118, 1);                            /* PIR_IDLE_INC_VAL */
    wr(&ale, 0x120, (1u << 31) | 0);               /* write entry 0 */
    wr(&ale, TI_K3_ALE_THREADMAPCTL, 0);
    wr(&ale, TI_K3_ALE_THREADMAPVAL, 0x8007);
    g_assert_cmphex(rd(&ale, TI_K3_ALE_THREADMAPVAL), ==, 0x8007);
    len = frame(f, mac_host, -1);
    /* classification only: a hit and the thread, no colour, no drop */
    ti_k3_cpsw_ale_lookup(&ale, 1, f, len, 0, &r);
    g_assert_true(r.pol_match);
    g_assert_cmpint(r.thread, ==, 7);
    g_assert_cmphex(rd(&ale, 0x12c), ==, 1u << 31);
    /* policing: green, then red and dropped, green after the refill */
    wr(&ale, 0x120, (1u << 31) | 0);               /* counters restart */
    wr(&ale, 0x124, (1u << 31) | (1u << 29));      /* POLICING, RED_DROP */
    ti_k3_cpsw_ale_lookup(&ale, 1, f, len, 0, &r);
    g_assert_cmpuint(r.color, ==, TI_K3_ALE_GREEN);
    g_assert_cmpuint(r.reason, ==, TI_K3_ALE_FWD);
    ti_k3_cpsw_ale_lookup(&ale, 1, f, len, 0, &r);
    g_assert_cmpuint(r.color, ==, TI_K3_ALE_RED);
    g_assert_cmpuint(r.reason, ==, TI_K3_ALE_DROP_POLICE);
    g_assert_cmphex(rd(&ale, 0x12c), ==, (1u << 31) | (1u << 30));
    ale.now_ns += (68LL << 18) - 1;
    ti_k3_cpsw_ale_lookup(&ale, 1, f, len, 0, &r);
    g_assert_cmpuint(r.color, ==, TI_K3_ALE_RED);
    ale.now_ns += 1;
    ti_k3_cpsw_ale_lookup(&ale, 1, f, len, 0, &r);
    g_assert_cmpuint(r.color, ==, TI_K3_ALE_GREEN);
    /* POL_CLRALL_REDHIT, then POL_CLRSEL_ALL of entry 0 */
    wr(&ale, 0x128, 1u << 30);
    g_assert_cmphex(rd(&ale, 0x12c), ==, 1u << 31);
    g_assert_cmphex(rd(&ale, 0x128), ==, 0);
    wr(&ale, 0x128, 1u << 28);
    g_assert_cmphex(rd(&ale, 0x12c), ==, 0);
    /* no match (another DA): POLMCHMODE 1 marks it yellow */
    wr(&ale, 0x124, (1u << 31) | (1u << 22));
    len = frame(f, mac_bcast, -1);
    ti_k3_cpsw_ale_lookup(&ale, 1, f, len, 0, &r);
    g_assert_false(r.pol_match);
    g_assert_cmpuint(r.color, ==, TI_K3_ALE_YELLOW);
    g_assert_cmpint(r.thread, ==, -1);
}

static void test_thread(void)
{
    TIK3CpswAle ale;

    ale_new(&ale);
    g_assert_cmpuint(ti_k3_cpsw_ale_default_thread(&ale), ==, 0);
    wr(&ale, TI_K3_ALE_THREADMAPDEF, 5);
    g_assert_cmpuint(ti_k3_cpsw_ale_default_thread(&ale), ==, 0);
    wr(&ale, TI_K3_ALE_THREADMAPDEF, TI_K3_ALE_THREAD_DEF_EN | 5);
    g_assert_cmpuint(ti_k3_cpsw_ale_default_thread(&ale), ==, 5);
}

/* CPSW9G: 9 ports, cpswxg VLAN layout, 512 entries, 96 policers */
#define PN(n)   (1u << (n))
static const uint8_t mac_a[6] = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x0a };
static const uint8_t mac_b[6] = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x0b };
static const uint8_t mac_stp[6] = { 0x01, 0x80, 0xc2, 0x00, 0x00, 0x00 };

static size_t sw_frame(uint8_t *buf, const uint8_t *dst, const uint8_t *src,
                       int vid)
{
    size_t len = frame(buf, dst, vid);

    memcpy(buf + 6, src, 6);
    return len;
}

/*
 * What Linux's switch mode leaves (am65-cpsw-nuss.c l.3466-3558): VLAN 1
 * on host + ports 1-3 (untagged on 1-3), ports forwarding and learning,
 * P0_UNI_FLOOD, the STP super entry to the host.
 */
static void sw_open(TIK3CpswAle *ale)
{
    uint32_t e[3] = { 0 };
    uint32_t m = HOST | PN(1) | PN(2) | PN(3);

    ti_k3_cpsw_ale_init(ale, 512, 9, false, 0x00293904, 0x80000C01);
    wr(ale, TI_K3_ALE_CONTROL, TI_K3_ALE_CTL_ENABLE | TI_K3_ALE_CTL_CLEAR |
       TI_K3_ALE_CTL_VLAN_AWARE | TI_K3_ALE_CTL_P0_UNI_FLOOD);
    for (unsigned p = 0; p < 9; p++) {
        wr(ale, TI_K3_ALE_PORTCTL0 + 4 * p, TI_K3_ALE_PORT_STATE_FWD);
    }
    ti_k3_cpsw_ale_set_field(e, 60, 2, TI_K3_ALE_TYPE_VLAN);
    ti_k3_cpsw_ale_set_field(e, 48, 12, 1);
    ti_k3_cpsw_ale_set_field(e, 0, 9, m);
    ti_k3_cpsw_ale_set_field(e, 12, 9, m);          /* unregistered */
    ti_k3_cpsw_ale_set_field(e, 24, 9, m & ~HOST);  /* force untagged */
    ti_k3_cpsw_ale_set_field(e, 36, 9, m);          /* registered */
    table_write(ale, 0, e);
    memset(e, 0, sizeof(e));
    ti_k3_cpsw_ale_set_field(e, 60, 2, TI_K3_ALE_TYPE_ADDR);
    set_addr(e, mac_stp);
    ti_k3_cpsw_ale_set_field(e, 62, 2, 1);          /* BLOCK_LEARN_FWD */
    ti_k3_cpsw_ale_set_field(e, 65, 1, 1);          /* super */
    ti_k3_cpsw_ale_set_field(e, 66, 9, HOST);
    table_write(ale, 1, e);
}

static void test_learn_move_age(void)
{
    TIK3CpswAle ale;
    uint8_t f[64];
    size_t len;

    sw_open(&ale);
    /* unknown: flooded to the VLAN's members but the ingress port */
    len = sw_frame(f, mac_b, mac_a, -1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 1, NULL), ==,
                    HOST | PN(2) | PN(3));
    /* A was learned on port 1: B's answer goes to port 1 only */
    len = sw_frame(f, mac_a, mac_b, -1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 2, f, len, 1, NULL), ==,
                    PN(1));
    /* and B on port 2 */
    len = sw_frame(f, mac_b, mac_a, -1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 1, NULL), ==,
                    PN(2));
    /* A moves to port 3 */
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 3, f, len, 1, NULL), ==,
                    PN(2));
    len = sw_frame(f, mac_a, mac_b, -1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 2, f, len, 1, NULL), ==,
                    PN(3));
    /* one ageing pass: touched entries survive, a second frees them */
    wr(&ale, TI_K3_ALE_CONTROL, rd(&ale, TI_K3_ALE_CONTROL) |
                                TI_K3_ALE_CTL_AGE_OUT_NOW);
    g_assert_false(rd(&ale, TI_K3_ALE_CONTROL) & TI_K3_ALE_CTL_AGE_OUT_NOW);
    g_assert_cmpuint(ti_k3_cpsw_ale_age(&ale), ==, 2);
    g_assert_cmpuint(ti_k3_cpsw_ale_age(&ale), ==, 0);
    /* forgotten: flooded again; NOLEARN on port 2: B is not learned */
    wr(&ale, TI_K3_ALE_PORTCTL0 + 8, TI_K3_ALE_PORT_STATE_FWD |
                                     TI_K3_ALE_PORT_NOLEARN);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 2, f, len, 1, NULL), ==,
                    HOST | PN(1) | PN(3));
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 2, f, len, 1, NULL), ==,
                    HOST | PN(1) | PN(3));
    /* the ageing period: AGING_TIMER 200 * 30 at 200 MHz is 30 s */
    wr(&ale, TI_K3_ALE_AGING_CTRL, 200 * 30);
    g_assert_cmpuint(ti_k3_cpsw_ale_aging_period_ns(&ale, 200000000), ==,
                     30 * 1000000000ULL);
}

static void test_switch_states(void)
{
    TIK3CpswAle ale;
    TIK3CpswAleReason why;
    uint8_t f[64];
    size_t len;

    sw_open(&ale);
    /* LEARN: learns, forwards nothing */
    wr(&ale, TI_K3_ALE_PORTCTL0 + 4, TI_K3_ALE_PORT_STATE_LEARN);
    len = sw_frame(f, mac_b, mac_a, -1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 1, &why), ==, 0);
    g_assert_cmpint(why, ==, TI_K3_ALE_DROP_PORT_STATE);
    len = sw_frame(f, mac_a, mac_b, -1);
    /* learned, but port 1 does not forward: nothing goes out */
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 2, f, len, 1, &why), ==, 0);
    /* BLOCK: B from port 3 is not learned (B stays on port 2) */
    wr(&ale, TI_K3_ALE_PORTCTL0 + 4, TI_K3_ALE_PORT_STATE_FWD);
    wr(&ale, TI_K3_ALE_PORTCTL0 + 12, TI_K3_ALE_PORT_STATE_BLOCK);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 3, f, len, 1, &why), ==, 0);
    len = sw_frame(f, mac_b, mac_a, -1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 1, NULL), ==,
                    PN(2));
    /* a BLOCK port is no egress for a flood */
    len = sw_frame(f, mac_bcast, mac_a, -1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 1, NULL), ==,
                    HOST | PN(2));
    /* the STP super entry reaches the host from a BLOCK port */
    len = sw_frame(f, mac_stp, mac_b, -1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 3, f, len, 1, NULL), ==,
                    HOST);
    /* but not from a disabled one */
    wr(&ale, TI_K3_ALE_PORTCTL0 + 12, TI_K3_ALE_PORT_STATE_DISABLE);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 3, f, len, 1, &why), ==, 0);
    g_assert_cmpint(why, ==, TI_K3_ALE_DROP_PORT_STATE);
}

static void test_untag(void)
{
    TIK3CpswAle ale;
    TIK3CpswAleRoute r;
    uint8_t f[64], out[68];
    uint32_t e[3];
    size_t len, n;

    sw_open(&ale);
    /* VLAN 1 untagged on 1-3: an untagged frame stays untagged */
    len = sw_frame(f, mac_bcast, mac_a, -1);
    ti_k3_cpsw_ale_lookup(&ale, 1, f, len, 1, &r);
    g_assert_cmphex(r.mask, ==, HOST | PN(2) | PN(3));
    n = ti_k3_cpsw_ale_egress(&r, 2, f, len, out);
    g_assert_cmpuint(n, ==, len);
    g_assert_cmpmem(out, n, f, len);
    /* a tagged VLAN 1 frame loses its tag */
    len = sw_frame(f, mac_bcast, mac_a, 1);
    ti_k3_cpsw_ale_lookup(&ale, 1, f, len, 1, &r);
    n = ti_k3_cpsw_ale_egress(&r, 3, f, len, out);
    g_assert_cmpuint(n, ==, len - 4);
    g_assert_cmphex(out[12], ==, 0x08);
    /* VLAN 1 tagged on port 3: an untagged frame gets PORT_VLAN's tag */
    table_read(&ale, 0, e);
    ti_k3_cpsw_ale_set_field(e, 24, 9, PN(1) | PN(2));
    table_write(&ale, 0, e);
    len = sw_frame(f, mac_bcast, mac_a, -1);
    ti_k3_cpsw_ale_lookup(&ale, 1, f, len, 0x2001, &r);
    n = ti_k3_cpsw_ale_egress(&r, 3, f, len, out);
    g_assert_cmpuint(n, ==, len + 4);
    g_assert_cmphex(out[12], ==, 0x81);
    g_assert_cmphex(out[14], ==, 0x20);
    g_assert_cmphex(out[15], ==, 0x01);
    g_assert_cmphex(out[16], ==, 0x08);
    n = ti_k3_cpsw_ale_egress(&r, 2, f, len, out);
    g_assert_cmpuint(n, ==, len);
}

static void test_blocked_secure_sa(void)
{
    TIK3CpswAle ale;
    TIK3CpswAleReason why;
    uint8_t f[64];
    uint32_t e[3];
    size_t len;

    sw_open(&ale);
    /* A blocked (not secure): frames from A are dropped */
    ucast_entry(e, mac_a, 1, 0, true);
    table_write(&ale, 2, e);
    len = sw_frame(f, mac_b, mac_a, -1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 1, &why), ==, 0);
    g_assert_cmpint(why, ==, TI_K3_ALE_DROP_BLOCKED);
    /* A secure on port 1 (9 ports: 4-bit port field) */
    ucast_entry(e, mac_a, 1, 0, false);
    ti_k3_cpsw_ale_set_field(e, 66, 4, 1);
    table_write(&ale, 2, e);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 1, NULL), ==,
                    HOST | PN(2) | PN(3));
    /* from port 2: dropped, and A does not move */
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 2, f, len, 1, &why), ==, 0);
    g_assert_cmpint(why, ==, TI_K3_ALE_DROP_SA);
    len = sw_frame(f, mac_a, mac_b, -1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 3, f, len, 1, NULL), ==,
                    PN(1));
    /* own MAC as Linux: SECURE | BLOCKED to the host = supervisory */
    ucast_entry(e, mac_host, 1, 0, true);
    ti_k3_cpsw_ale_set_field(e, 64, 1, 1);
    table_write(&ale, 3, e);
    wr(&ale, TI_K3_ALE_PORTCTL0 + 12, TI_K3_ALE_PORT_STATE_BLOCK);
    len = sw_frame(f, mac_host, mac_b, -1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 3, f, len, 1, NULL), ==,
                    HOST);
    /*
     * ... and a frame from outside with the host's MAC as its source is
     * not a secure violation: with BLOCK and SECURE both set "they no
     * longer mean block and secure" (TRM SPRUJ52E 12.2.2.3.6.1.9.4), and
     * the ingress process drops for "(secure) and (not block)" only
     */
    len = sw_frame(f, mac_b, mac_host, -1);
    g_assert_cmphex(ti_k3_cpsw_ale_route(&ale, 1, f, len, 1, &why), !=, 0);
    g_assert_cmpint(why, ==, TI_K3_ALE_FWD);
}

static void test_policers(void)
{
    TIK3CpswAle ale;

    sw_open(&ale);
    g_assert_cmpuint(ale.num_policers, ==, 96);
    for (unsigned i = 0; i < 96; i++) {
        wr(&ale, 0x100, 0x80000000 | i);
        wr(&ale, 0x11c, i * 3);
        wr(&ale, TI_K3_ALE_POL_TBLCTL, (1u << 31) | i);
    }
    wr(&ale, 0x100, 0);
    wr(&ale, TI_K3_ALE_POL_TBLCTL, 95);
    g_assert_cmphex(rd(&ale, 0x100), ==, 0x80000000 | 95);
    g_assert_cmphex(rd(&ale, 0x11c), ==, 95 * 3);
    wr(&ale, TI_K3_ALE_POL_TBLCTL, 7);
    g_assert_cmphex(rd(&ale, 0x100), ==, 0x80000007);
    wr(&ale, TI_K3_ALE_POL_CTL, 0xa0000000);
    g_assert_cmphex(rd(&ale, TI_K3_ALE_POL_CTL), ==, 0xa0000000);
}

/*
 * Sheets 69/70: POL_TBL_IDX and POL_TEST_IDX are 2:0 on CPSW2G and 6:0 on
 * CPSW9G; POLICEHSTAT is read-only; POLICETESTCTL bits 31-28 self-clear.
 */
static void test_policer_index_hstat(void)
{
    TIK3CpswAle ale, sw;

    ale_new(&ale);
    g_assert_cmpuint(ale.num_policers, ==, 8);
    wr(&ale, 0x100, 0x11);
    wr(&ale, TI_K3_ALE_POL_TBLCTL, (1u << 31) | 3);
    /* index 11 is entry 3 on CPSW2G (bits 2:0), not refused */
    wr(&ale, 0x100, 0);
    wr(&ale, TI_K3_ALE_POL_TBLCTL, 11);
    g_assert_cmphex(rd(&ale, 0x100), ==, 0x11);
    g_assert_cmphex(rd(&ale, TI_K3_ALE_POL_TBLCTL), ==, 3);
    /* TEST_CTL: the index kept at its width, the clear bits read 0 */
    wr(&ale, TI_K3_ALE_POL_TEST_CTL, 0xf000000d);
    g_assert_cmphex(rd(&ale, TI_K3_ALE_POL_TEST_CTL), ==, 5);
    /* HSTAT: read-only, 0 (nothing is classified) */
    wr(&ale, TI_K3_ALE_POL_HIT_STATUS, 0xe0000000);
    g_assert_cmphex(rd(&ale, TI_K3_ALE_POL_HIT_STATUS), ==, 0);

    ti_k3_cpsw_ale_init(&sw, 512, 9, false, 0x00293904, 0x80000c01);
    g_assert_cmpuint(sw.num_policers, ==, 96);
    wr(&sw, TI_K3_ALE_POL_TEST_CTL, 0x100000ff);
    g_assert_cmphex(rd(&sw, TI_K3_ALE_POL_TEST_CTL), ==, 0x7f);
    /* 6:0 = 127 is beyond the 96: ignored, the index stays */
    wr(&sw, TI_K3_ALE_POL_TBLCTL, 0x5);
    wr(&sw, TI_K3_ALE_POL_TBLCTL, 0xff);
    g_assert_cmphex(rd(&sw, TI_K3_ALE_POL_TBLCTL), ==, 5);
}

/*
 * Classifier ONU (OUI) match (POLICECFG0 ONU_MEN 15, ONU_INDEX; TRM Table
 * 12-152): the entry at ONU_INDEX is an OUI entry holding the source
 * address's upper 24 bits. On the CPSW9G the index is 10 bits (sheet 70
 * ONU_INDEX 9:0): an OUI entry at 100.
 */
static void oui_entry(uint32_t *e, const uint8_t *mac)
{
    memset(e, 0, 12);
    set_addr(e, mac);
    ti_k3_cpsw_ale_set_field(e, 0, 24, 0);
    ti_k3_cpsw_ale_set_field(e, 60, 2, TI_K3_ALE_TYPE_ADDR);
    ti_k3_cpsw_ale_set_field(e, 62, 2, 2);          /* UNICAST_TYPE OUI */
}

static void test_classifier_oui(void)
{
    static const uint8_t other[6] = { 0x02, 0x99, 0x99, 0, 0, 1 };
    TIK3CpswAle ale;
    TIK3CpswAleRoute r;
    uint32_t e[3];
    uint8_t f[64];
    size_t len;

    ale_new(&ale);
    linux_open(&ale);
    oui_entry(e, mac_src);
    table_write(&ale, 5, e);
    oui_entry(e, other);
    table_write(&ale, 6, e);
    wr(&ale, 0x100, (1u << 15) | 5);
    wr(&ale, 0x120, (1u << 31) | 0);
    len = frame(f, mac_host, -1);
    ti_k3_cpsw_ale_lookup(&ale, 1, f, len, 0, &r);
    g_assert_true(r.pol_match);
    wr(&ale, 0x100, (1u << 15) | 6);                /* another OUI */
    wr(&ale, 0x120, (1u << 31) | 0);
    ti_k3_cpsw_ale_lookup(&ale, 1, f, len, 0, &r);
    g_assert_false(r.pol_match);
    wr(&ale, 0x100, (1u << 15) | 7);                /* a free entry */
    wr(&ale, 0x120, (1u << 31) | 0);
    ti_k3_cpsw_ale_lookup(&ale, 1, f, len, 0, &r);
    g_assert_false(r.pol_match);

    /* the lookup's events for the statistics: DA = SA, unknown SA */
    len = frame(f, mac_src, -1);
    ti_k3_cpsw_ale_lookup(&ale, 1, f, len, 0, &r);
    g_assert_cmphex(r.mask, ==, 0);
    g_assert_cmphex(r.events & TI_K3_ALE_EV_DA_EQ_SA, ==,
                    TI_K3_ALE_EV_DA_EQ_SA);
    g_assert_cmphex(r.events & TI_K3_ALE_EV_UNKN_UNI, ==,
                    TI_K3_ALE_EV_UNKN_UNI);

    sw_open(&ale);
    oui_entry(e, mac_src);
    table_write(&ale, 100, e);
    wr(&ale, 0x100, (1u << 15) | 100);
    wr(&ale, 0x120, (1u << 31) | 0);
    len = frame(f, mac_host, 1);
    ti_k3_cpsw_ale_lookup(&ale, 1, f, len, 1, &r);
    g_assert_true(r.pol_match);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/ti-k3-cpsw-ale/resets", test_resets);
    g_test_add_func("/ti-k3-cpsw-ale/table", test_table);
    g_test_add_func("/ti-k3-cpsw-ale/fields", test_fields);
    g_test_add_func("/ti-k3-cpsw-ale/unicast", test_unicast);
    g_test_add_func("/ti-k3-cpsw-ale/maconly-caf", test_maconly_caf);
    g_test_add_func("/ti-k3-cpsw-ale/blocked-and-vlan", test_blocked_and_vlan);
    g_test_add_func("/ti-k3-cpsw-ale/multicast", test_multicast);
    g_test_add_func("/ti-k3-cpsw-ale/port-states", test_states);
    g_test_add_func("/ti-k3-cpsw-ale/default-thread", test_thread);
    g_test_add_func("/ti-k3-cpsw-ale/policing", test_policing);
    g_test_add_func("/ti-k3-cpsw-ale/learn-move-age", test_learn_move_age);
    g_test_add_func("/ti-k3-cpsw-ale/switch-states", test_switch_states);
    g_test_add_func("/ti-k3-cpsw-ale/untag", test_untag);
    g_test_add_func("/ti-k3-cpsw-ale/blocked-secure-sa",
                    test_blocked_secure_sa);
    g_test_add_func("/ti-k3-cpsw-ale/policers", test_policers);
    g_test_add_func("/ti-k3-cpsw-ale/classifier-oui", test_classifier_oui);
    g_test_add_func("/ti-k3-cpsw-ale/policer-index-hstat",
                    test_policer_index_hstat);
    return g_test_run();
}
