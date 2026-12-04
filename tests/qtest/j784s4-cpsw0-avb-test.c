/*
 * J784S4 CPSW0 (CPSW9G, 0x0c000000): the VLAN priority of a frame that
 * leaves on host port 0
 *
 * TRM SPRUJ52E 12.2.2.3.6.2.1 (the priority figure, process (4), host
 * port 0 egress): in VLAN-aware mode the VLAN header may be added,
 * replaced or removed, and a replaced tag takes its priority from the
 * header packet priority of the Ethernet ingress (process (1): the
 * received packet priority, here the tag's PCP, through the ingress
 * port's CPSW_PN_RX_PRI_MAP_REG). Row AVB3 of
 * TRM 12.2.2.3.6.
 *
 * Shown: a VLAN 100 frame into Ethernet port 1 whose PCP the port's
 * RX_PRI_MAP remaps reaches the host with the remapped PCP, VID and the
 * rest as sent; a PCP the map leaves alone arrives as sent; with
 * CPSW_CONTROL VLAN_AWARE and ALE_CONTROL ALE_VLAN_AWARE clear the frame
 * is not modified whatever the map says. Not shown: a tag added on host
 * egress (the model adds none, row AVB2).
 *
 * The UDMA set-up (host 12 resources, Tx/Rx channel 4, flows 82-97, rings
 * 900-902, CPSW9G thread 4A00h, port 1 on a socket) is the one of
 * tests/qtest/ti-k3-cpsw9g-fc-test.c.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include <sys/socket.h>
#include "libqtest.h"

#define NSLOT           10
#define SLOT_P1         2

#define CPSW9G          0x0C000000ULL
#define NU_CONTROL      0x20004
#define   NU_CTL_VLAN_AWARE     (1u << 1)
#define   NU_CTL_P0_ENABLE      (1u << 2)
#define   NU_CTL_P0_RX_PAD      (1u << 14)
#define   NU_CTL_P0_TX_CRC_REMOVE (1u << 13)
#define NU_STAT_PORT_EN 0x20014
#define P0(off)         (0x21000 + (off))
#define P0_FLOW_ID_OFFSET 0x008
#define P1(off)         (0x22000 + (off))
#define PN_PORT_VLAN    0x014
#define PN_RX_PRI_MAP   0x020
#define PN_MAC_CONTROL  0x330
#define   MAC_UP                0xa1    /* GMII_EN | GIG | FULLDUPLEX */

#define ALE(off)        (0x3E000 + (off))
#define ALE_CONTROL     0x008
#define   ALE_ENABLE            (1u << 31)
#define   ALE_CLEAR_TABLE       (1u << 30)
#define   ALE_VLAN_AWARE        (1u << 2)
#define ALE_TBLCTL      0x020
#define   TBLCTL_WRITE          (1u << 31)
#define ALE_TBLW2       0x034
#define ALE_TBLW1       0x038
#define ALE_TBLW0       0x03c
#define ALE_PORTCTL(p)  (0x040 + 4 * (p))
#define PORTSTATE_FORWARD 3

/* Main NAVSS (TRM Table 2-1): UDMAP, ring accelerator */
#define UDMAP_TCHAN     0x30B00000ULL
#define UDMAP_RCHAN     0x30C00000ULL
#define UDMAP_RFLOW     0x30D00000ULL
#define UDMAP_TCHANRT   0x35000000ULL
#define UDMAP_RCHANRT   0x34000000ULL
#define RA_CFG          0x31080000ULL
#define RA_RT           0x3C000000ULL
#define TCHAN(c)        (UDMAP_TCHAN + 0x100 * (c))
#define RCHAN(c)        (UDMAP_RCHAN + 0x100 * (c))
#define RFLOW(f)        (UDMAP_RFLOW + 0x40 * (f))
#define TCHANRT(c)      (UDMAP_TCHANRT + 0x1000 * (c))
#define RCHANRT(c)      (UDMAP_RCHANRT + 0x1000 * (c))
#define RING_CFG(r)     (RA_CFG + 0x100 * (r))
#define RING_RT(r)      (RA_RT + 0x1000 * (r))
#define U_CFG           0x00
#define   CFG_CHAN_TYPE_PKT     (2u << 16)
#define   CFG_BURST_64          (1u << 10)
#define U_CQ            0x14
#define U_RFLOW_RNG     0xF0
#define RT_CTL          0x000
#define   RT_EN                 (1u << 31)
#define RT_PEER8        0x220
#define RFA             0x00
#define   RFA_PSINFO            (1u << 29)
#define RFB             0x04
#define RFC             0x08
#define   RFC_SRC_LO_SEL(v)     ((uint32_t)(v) << 24)
#define   RFC_DST_LO_SEL(v)     ((uint32_t)(v) << 16)
#define RFD             0x0C
#define RFE             0x10
#define RING_BA_LO      0x40
#define RING_BA_HI      0x44
#define RING_SIZE       0x48
#define   RSIZE_ELSIZE8         (1u << 24)
#define RT_DB           0x10
#define RT_OCC          0x18

/* TISCI through NAVSS0_SEC_PROXY_0: host 12 sends on 13, reads 11 */
#define SP_DATA         0x32c00000ULL
#define SP_RT           0x32400000ULL
#define SP_TX           13
#define SP_RX           11
#define TISCI_HOST      12
#define MSG_RM_PSIL_PAIR 0x1280
#define DEV_NAVSS0      280
#define UDMA_THREAD(c)  (0x1000 + (c))
#define DST(t)          ((t) | 0x8000)
#define CPSW9G_THREAD   0x4A00

#define TXCH            4
#define RXCH            4
#define FLOW0           82
#define NFLOW           16
#define R_TXC           900
#define R_FDQ           901
#define R_RX            902
#define RING_N          16
#define MEM             0x90000000ULL
#define RMEM(r)         (MEM + 0x1000 * ((r) == R_TXC ? 1 : (r) == R_FDQ ? 2 : \
                         (r) == R_RX ? 3 : 0))
#define TXDESC(i)       (MEM + 0x10000 + 0x100 * (i))
#define RXDESC(i)       (MEM + 0x20000 + 0x100 * (i))
#define TXBUF(i)        (MEM + 0x100000 + 0x800 * (i))
#define RXBUF(i)        (MEM + 0x200000 + 0x800 * (i))
#define RXBUFLEN        2048
#define PD_TYPE_HOST    (1u << 30)

typedef struct H {
    QTestState *qts;
    int fd[NSLOT];
    unsigned rxi, fdqi;
} H;

static uint32_t crd(H *h, uint32_t off)
{
    return qtest_readl(h->qts, CPSW9G + off);
}

static void cwr(H *h, uint32_t off, uint32_t v)
{
    qtest_writel(h->qts, CPSW9G + off, v);
}

static void wr(H *h, uint64_t a, uint32_t v)
{
    qtest_writel(h->qts, a, v);
}

static void run(H *h, int n)
{
    for (int i = 0; i < n; i++) {
        qtest_clock_step(h->qts, 100000);
    }
}

static void ring_setup(H *h, int r)
{
    qtest_memset(h->qts, RMEM(r), 0, 8 * RING_N);
    wr(h, RING_CFG(r) + RING_BA_LO, (uint32_t)RMEM(r));
    wr(h, RING_CFG(r) + RING_BA_HI, (uint32_t)(RMEM(r) >> 32));
    wr(h, RING_CFG(r) + RING_SIZE, RSIZE_ELSIZE8 | RING_N);
}

static uint32_t ring_occ(H *h, int r)
{
    return qtest_readl(h->qts, RING_RT(r) + RT_OCC) & 0x1fffff;
}

static bool psil_pair(H *h, uint32_t src, uint32_t dst)
{
    static uint8_t seq = 0x40;
    uint32_t m[15] = { 0 };

    m[0] = MSG_RM_PSIL_PAIR | (TISCI_HOST << 16) | ((uint32_t)++seq << 24);
    m[1] = 1u << 1;                     /* flags: AOP */
    m[2] = DEV_NAVSS0;
    m[3] = src;
    m[4] = dst;
    for (int i = 0; i < 15; i++) {
        wr(h, SP_DATA + 0x1000 * SP_TX + 4 + 4 * i, m[i]);
    }
    for (int i = 0; i < 50; i++) {
        if (qtest_readl(h->qts, SP_RT + 0x1000 * SP_RX) & 0xff) {
            uint32_t r0 = qtest_readl(h->qts, SP_DATA + 0x1000 * SP_RX + 4);
            uint32_t r1 = qtest_readl(h->qts, SP_DATA + 0x1000 * SP_RX + 8);

            for (int k = 2; k < 15; k++) {
                qtest_readl(h->qts, SP_DATA + 0x1000 * SP_RX + 4 + 4 * k);
            }
            return (r0 >> 24) == seq && (r1 & (1u << 1));
        }
        run(h, 1);
    }
    return false;
}

/* Free host descriptor @i with its buffer onto the free ring. */
static void fdq_give(H *h, int i)
{
    uint64_t d = RXDESC(i);

    qtest_memset(h->qts, d, 0, 0x100);
    qtest_writel(h->qts, d + 0, PD_TYPE_HOST);
    qtest_writel(h->qts, d + 8, R_FDQ);
    qtest_writel(h->qts, d + 36, RXBUFLEN);
    qtest_writel(h->qts, d + 40, (uint32_t)RXBUF(i));
    qtest_writel(h->qts, d + 44, (uint32_t)(RXBUF(i) >> 32));
    qtest_writeq(h->qts, RMEM(R_FDQ) + 8 * (h->fdqi++ % RING_N), d);
    wr(h, RING_RT(R_FDQ) + RT_DB, 1);
}

/*
 * The machine with CPSW9G port 1 on a socket (hub ports elsewhere), the
 * CPSW9G up for host traffic as TI's Linux brings it up (port 0 enabled,
 * CRC removed towards the host, statistics on, ALE cleared and enabled,
 * ports 0-1 forwarding, MAC 1 up), the UDMA with @nfdq free descriptors.
 */
static void h_up(H *h, int nfdq)
{
    g_autoptr(GString) cmd = g_string_new("-machine j784s4-evm"
        ",cpsw9g-port1-phy=none -m 4G -nodefaults");
    int sv[2];

    memset(h, 0, sizeof(*h));
    for (int i = 0; i < NSLOT; i++) {
        h->fd[i] = -1;
        if (i == SLOT_P1) {
            g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
            h->fd[i] = sv[0];
            g_string_append_printf(cmd, " -nic socket,id=nic%d,fd=%d", i,
                                   sv[1]);
        } else {
            g_string_append_printf(cmd, " -nic hubport,id=nic%d,hubid=%d", i,
                                   60 + i);
        }
    }
    h->qts = qtest_init(cmd->str);
    close(sv[1]);

    cwr(h, NU_CONTROL, NU_CTL_P0_ENABLE | NU_CTL_P0_RX_PAD |
        NU_CTL_P0_TX_CRC_REMOVE);
    cwr(h, NU_STAT_PORT_EN, 0x1ff);
    cwr(h, P1(PN_MAC_CONTROL), MAC_UP);
    cwr(h, ALE(ALE_CONTROL), ALE_CLEAR_TABLE);
    cwr(h, ALE(ALE_CONTROL), ALE_ENABLE);
    cwr(h, ALE(ALE_PORTCTL(0)), PORTSTATE_FORWARD);
    cwr(h, ALE(ALE_PORTCTL(1)), PORTSTATE_FORWARD);
    run(h, 10);

    ring_setup(h, TXCH);
    ring_setup(h, R_TXC);
    ring_setup(h, R_FDQ);
    ring_setup(h, R_RX);
    wr(h, TCHAN(TXCH) + U_CFG, CFG_CHAN_TYPE_PKT | CFG_BURST_64 | 16);
    wr(h, TCHAN(TXCH) + U_CQ, R_TXC);
    for (int f = FLOW0 - 1; f < FLOW0 + NFLOW; f++) {
        int fl = f < FLOW0 ? RXCH : f;

        wr(h, RFLOW(fl) + RFA, RFA_PSINFO | R_RX);
        wr(h, RFLOW(fl) + RFB, 0);
        wr(h, RFLOW(fl) + RFC, RFC_SRC_LO_SEL(4) | RFC_DST_LO_SEL(2));
        wr(h, RFLOW(fl) + RFD, (R_FDQ << 16) | R_FDQ);
        wr(h, RFLOW(fl) + RFE, (R_FDQ << 16) | R_FDQ);
    }
    for (int i = 0; i < nfdq; i++) {
        fdq_give(h, i);
    }
    wr(h, RCHAN(RXCH) + U_CFG, CFG_CHAN_TYPE_PKT | CFG_BURST_64 | 16);
    wr(h, RCHAN(RXCH) + U_CQ, R_RX);
    wr(h, RCHAN(RXCH) + U_RFLOW_RNG, (NFLOW << 16) | FLOW0);
    g_assert_true(psil_pair(h, UDMA_THREAD(TXCH), DST(CPSW9G_THREAD)));
    g_assert_true(psil_pair(h, CPSW9G_THREAD, DST(UDMA_THREAD(RXCH))));
    wr(h, TCHANRT(TXCH) + RT_PEER8, 1u << 31);
    wr(h, TCHANRT(TXCH) + RT_CTL, RT_EN);
    wr(h, RCHANRT(RXCH) + RT_PEER8, 1u << 31);
    wr(h, RCHANRT(RXCH) + RT_CTL, RT_EN);
    cwr(h, P0(P0_FLOW_ID_OFFSET), FLOW0);
}

static void h_end(H *h)
{
    qtest_quit(h->qts);
    for (int i = 0; i < NSLOT; i++) {
        if (h->fd[i] >= 0) {
            close(h->fd[i]);
        }
    }
}

/* A frame into port 1 from its link partner, and 2 ms */

/* A frame into port 1 from its link partner, and 2 ms */
static void sock_send(H *h, const uint8_t *f, size_t len)
{
    uint32_t be = cpu_to_be32(len);

    g_assert_cmpint(send(h->fd[SLOT_P1], &be, 4, 0), ==, 4);
    g_assert_cmpint(send(h->fd[SLOT_P1], f, len, 0), ==, (ssize_t)len);
    run(h, 20);
}

/*
 * The next packet of the host's receive ring into @buf, its descriptor
 * and buffer back on the free ring; the length, -1 if none came (waited
 * for 5 ms of virtual time, then up to 60 s of wall time).
 */
static int host_rx(H *h, uint8_t *buf, size_t max)
{
    gint64 end = g_get_monotonic_time() + 60 * G_TIME_SPAN_SECOND;
    uint64_t d, b;
    uint32_t len;

    for (int i = 0; !ring_occ(h, R_RX); i++) {
        if (i < 50) {
            run(h, 1);
        } else if (g_get_monotonic_time() >= end) {
            return -1;
        } else {
            g_usleep(1000);
        }
    }
    d = qtest_readq(h->qts, RMEM(R_RX) + 8 * (h->rxi++ % RING_N)) &
        0xffffffffffffULL;
    wr(h, RING_RT(R_RX) + RT_DB, 0xff);     /* one element taken */
    g_assert_cmphex(d, >=, RXDESC(0));
    len = qtest_readl(h->qts, d) & 0x3fffff;
    b = qtest_readl(h->qts, d + 24) |
        ((uint64_t)(qtest_readl(h->qts, d + 28) & 0xffff) << 32);
    g_assert_cmpuint(len, <=, max);
    qtest_memread(h->qts, b, buf, len);
    fdq_give(h, (d - RXDESC(0)) / 0x100);
    return len;
}

/*
 * A broadcast of 64 bytes from 02:00:00:00:00:01 with an 8100h tag of
 * priority @pcp and VLAN @vid, inner EtherType 88B5h, a counting payload
 */
static size_t bcast_tagged(uint8_t *f, unsigned pcp, unsigned vid)
{
    memset(f, 0xff, 6);
    memset(f + 6, 0, 6);
    f[6] = 0x02;
    f[11] = 0x01;
    stw_be_p(f + 12, 0x8100);
    stw_be_p(f + 14, (pcp << 13) | vid);
    stw_be_p(f + 16, 0x88b5);
    for (int i = 18; i < 64; i++) {
        f[i] = i;
    }
    return 64;
}

/*
 * The tagged frame @f from port 1 reaches the host 64 bytes long (the FCS
 * removed) with priority @pcp in its tag and everything else as sent
 */
static void expect_host_pcp(H *h, const uint8_t *f, unsigned pcp)
{
    uint8_t b[RXBUFLEN];

    sock_send(h, f, 64);
    g_assert_cmpint(host_rx(h, b, sizeof(b)), ==, 64);
    g_assert_cmpmem(b, 12, f, 12);
    g_assert_cmphex(lduw_be_p(b + 12), ==, 0x8100);
    g_assert_cmphex(lduw_be_p(b + 14), ==,
                    (pcp << 13) | (lduw_be_p(f + 14) & 0x1fff));
    g_assert_cmpmem(b + 16, 48, f + 16, 48);
    g_assert_cmpuint(ring_occ(h, R_RX), ==, 0);
}

static void test_host_pcp(void)
{
    H h;
    uint8_t f[64];

    h_up(&h, 4);
    g_assert_cmphex(crd(&h, P1(PN_RX_PRI_MAP)), ==, 0x76543210);

    /* not VLAN-aware: the frame is not modified, whatever the map says */
    cwr(&h, P1(PN_RX_PRI_MAP), 0x76543610);     /* priority 2 -> 6 */
    bcast_tagged(f, 2, 100);
    expect_host_pcp(&h, f, 2);

    /*
     * VLAN-aware (CPSW_CONTROL and the ALE), VLAN 100 with ports 0 and 1
     * as members and in both flood masks, no forced untagged egress
     * (CPSW9G VLAN entry: members 8:0, unregistered flood 20:12,
     * registered flood 44:36, VLAN_ID 59:48, type 61:60 = 2)
     */
    cwr(&h, NU_CONTROL, NU_CTL_P0_ENABLE | NU_CTL_P0_RX_PAD |
        NU_CTL_P0_TX_CRC_REMOVE |
        NU_CTL_VLAN_AWARE);
    cwr(&h, ALE(ALE_CONTROL), ALE_ENABLE | ALE_VLAN_AWARE);
    cwr(&h, ALE(ALE_TBLW0), 0x3 | (0x3 << 12));
    cwr(&h, ALE(ALE_TBLW1), (2u << 28) | (100u << 16) | (0x3 << 4));
    cwr(&h, ALE(ALE_TBLW2), 0);
    cwr(&h, ALE(ALE_TBLCTL), TBLCTL_WRITE | 0);

    /* priority 2 is remapped: the host's tag has the header priority 6 */
    expect_host_pcp(&h, f, 6);
    /* priority 5 maps to itself: as sent */
    bcast_tagged(f, 5, 100);
    expect_host_pcp(&h, f, 5);
    /* every priority through a reversing map */
    cwr(&h, P1(PN_RX_PRI_MAP), 0x01234567);
    for (unsigned p = 0; p < 8; p++) {
        bcast_tagged(f, p, 100);
        expect_host_pcp(&h, f, 7 - p);
    }
    /* the reset map: priority 2 arrives as 2 */
    cwr(&h, P1(PN_RX_PRI_MAP), 0x76543210);
    bcast_tagged(f, 2, 100);
    expect_host_pcp(&h, f, 2);
    /* the host port's own map plays no part (it is port 1's ingress) */
    cwr(&h, P0(PN_RX_PRI_MAP), 0x01234567);
    expect_host_pcp(&h, f, 2);
    h_end(&h);
}

/*
 * Host port 0 egress, VLAN-aware (TRM 12.2.2.3.6.2.1 process (4)): a tag
 * is removed when the VLAN entry's force-untagged mask names port 0 (CPSW9G
 * VLAN entry bits 32:24, port 0 = bit 24); with the mask clear the tag is
 * kept. An untagged frame reaches the host untagged: no tag is added
 * (the model's reading, HW-VERIFY(cpsw) in hw/net/ti-k3-cpsw.c).
 */
static void test_host_untag(void)
{
    H h;
    uint8_t f[64], b[RXBUFLEN];
    int n;

    h_up(&h, 4);
    cwr(&h, NU_CONTROL, NU_CTL_P0_ENABLE | NU_CTL_P0_RX_PAD |
        NU_CTL_P0_TX_CRC_REMOVE | NU_CTL_VLAN_AWARE);
    cwr(&h, ALE(ALE_CONTROL), ALE_ENABLE | ALE_VLAN_AWARE);
    cwr(&h, P1(PN_PORT_VLAN), 100);
    /* VLAN 100: ports 0 and 1, both floods, port 0 forced untagged */
    cwr(&h, ALE(ALE_TBLW0), 0x3 | (0x3 << 12) | (1u << 24));
    cwr(&h, ALE(ALE_TBLW1), (2u << 28) | (100u << 16) | (0x3 << 4));
    cwr(&h, ALE(ALE_TBLW2), 0);
    cwr(&h, ALE(ALE_TBLCTL), TBLCTL_WRITE | 0);

    /* tagged VID 100: the tag is removed, the rest as sent */
    bcast_tagged(f, 2, 100);
    sock_send(&h, f, 64);
    n = host_rx(&h, b, sizeof(b));
    g_assert_cmpint(n, >=, 60);
    g_assert_cmpmem(b, 12, f, 12);
    g_assert_cmphex(lduw_be_p(b + 12), ==, 0x88b5);
    g_assert_cmpmem(b + 14, 46, f + 18, 46);
    g_assert_cmpuint(ring_occ(&h, R_RX), ==, 0);

    /* untagged (port VLAN 100): reaches the host untagged, as sent */
    memcpy(b, f, 12);
    stw_be_p(b + 12, 0x88b5);
    memcpy(b + 14, f + 18, 46);
    memcpy(f, b, 60);
    memset(f + 60, 0x5a, 4);
    sock_send(&h, f, 64);
    n = host_rx(&h, b, sizeof(b));
    g_assert_cmpint(n, ==, 64);
    g_assert_cmpmem(b, 64, f, 64);
    g_assert_cmpuint(ring_occ(&h, R_RX), ==, 0);

    /* force-untagged mask clear: the tag is kept */
    cwr(&h, ALE(ALE_TBLW0), 0x3 | (0x3 << 12));
    cwr(&h, ALE(ALE_TBLW1), (2u << 28) | (100u << 16) | (0x3 << 4));
    cwr(&h, ALE(ALE_TBLW2), 0);
    cwr(&h, ALE(ALE_TBLCTL), TBLCTL_WRITE | 0);
    bcast_tagged(f, 2, 100);
    expect_host_pcp(&h, f, 2);
    h_end(&h);
}

/*
 * MDIO_CONTROL INT_TEST_ENABLE (bit 17, sheet 71): while set, software
 * sets USERINTRAW / LINKINTRAW bits by writing 1 (the model's reading,
 * HW-VERIFY(cpsw)); clear again, a written 1 clears them
 */
#define MDIO(off)       (0xF00 + (off))
static void test_mdio_int_test(void)
{
    H h;

    h_up(&h, 4);
    g_assert_cmphex(crd(&h, MDIO(0x20)), ==, 0);
    cwr(&h, MDIO(0x04), (1u << 30) | (1u << 17) | 0xff);
    g_assert_cmphex(crd(&h, MDIO(0x04)) & (1u << 17), ==, 1u << 17);
    cwr(&h, MDIO(0x20), 0x3);
    g_assert_cmphex(crd(&h, MDIO(0x20)), ==, 0x3);
    g_assert_cmphex(crd(&h, MDIO(0x24)), ==, 0);    /* masked off */
    cwr(&h, MDIO(0x28), 0x1);                       /* unmask channel 0 */
    g_assert_cmphex(crd(&h, MDIO(0x24)), ==, 0x1);
    cwr(&h, MDIO(0x10), 0x1);
    g_assert_cmphex(crd(&h, MDIO(0x10)) & 1, ==, 1);
    /* a written 0 changes nothing */
    cwr(&h, MDIO(0x20), 0);
    g_assert_cmphex(crd(&h, MDIO(0x20)), ==, 0x3);
    /* enable clear: write 1 to clear */
    cwr(&h, MDIO(0x04), (1u << 30) | 0xff);
    cwr(&h, MDIO(0x20), 0x3);
    cwr(&h, MDIO(0x10), 0x1);
    g_assert_cmphex(crd(&h, MDIO(0x20)), ==, 0);
    g_assert_cmphex(crd(&h, MDIO(0x24)), ==, 0);
    g_assert_cmphex(crd(&h, MDIO(0x10)) & 1, ==, 0);
    /* enable clear: a written 1 does not set a clear bit */
    cwr(&h, MDIO(0x20), 0x1);
    g_assert_cmphex(crd(&h, MDIO(0x20)), ==, 0);
    h_end(&h);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-cpsw0-avb/host-pcp", test_host_pcp);
    qtest_add_func("/j784s4-cpsw0-avb/host-untag", test_host_untag);
    qtest_add_func("/j784s4-cpsw0-avb/mdio-int-test", test_mdio_int_test);
    return g_test_run();
}
