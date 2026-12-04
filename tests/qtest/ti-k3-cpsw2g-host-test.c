/*
 * QTests for the TI K3 CPSW2G host port (ti-k3-cpsw): main CPSW1
 * (0x0c200000, register workbook sheet 69 "CPSW1", the MCU_CPSW0 layout)
 * driven through the main NAVSS UDMA and ring accelerator, its port 1 a
 * socket netdev (the second -nic).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What each test measures (TRM SPRUJ52E 12.2.1, the sections at each):
 * the priorities of frames to the host, which the receive flow shows
 * ({port - 1, switch priority} + P0 FLOW_ID_OFFSET with the ALE default
 * thread off: port 1's priority p is flow FLOW_ID_OFFSET + p), through
 * port 1's PORT_VLAN PORT_PRI, RX_PRI_MAP, RX_DSCP_MAP (CONTROL
 * DSCP_IPV4_EN), CPSW_NU VLAN_LTYPE's inner type and P0's TX_PRI_MAP;
 * the priorities and VLAN of host frames to port 1: P0 PORT_VLAN (the
 * VLAN and the header priority of an untagged frame, the tag inserted on
 * egress in VLAN-aware mode), P0 RX_PRI_MAP and RX_DSCP_MAP (CONTROL
 * DSCP_IPV4_EN) into the tag's PCP, P0 CONTROL RX_REMAP_VLAN and
 * RX_REMAP_DSCP_V4 (the packet priority, not the thread, to the switch
 * priority) and port 1's TX_PRI_MAP, seen in port 1's ENET_PN_TX_PRI
 * counts; P0 RX_MAXLEN; the ALE's VLAN mask mux registers MSK_MUX1-7
 * (the VLAN entry's unregistered multicast index); Energy Efficient
 * Ethernet (CONTROL_REG EEE_EN, EEE_PRESCALE, IDLE2LPI, LPI2WAKE,
 * EEE_STATUS of P0 and port 1); rate limiting (PRI_CIR/EIR of port 1
 * and of the host port); IEEE 802.3x receive flow control on a full host
 * port (MAC_CONTROL RX_FLOW_EN, MAC_RX_PAUSETIMER); and, below, the
 * ALE's security drops, supervisory packets, the 2G VLAN entry, ingress
 * filtering, learning and lookup, VLAN egress, the checksum offloads and
 * the IPv6 DSCP remap (TRM 12.2.1.2.6, 12.2.1.2.8); P0 FIFO_STATUS while a
 * frame
 * waits for the host port; CPSW_NU EST_TS_DOMAIN in EST time stamp events;
 * the PFC trigger rules, TX_BLK_CNT and emulation suspend (at the end).
 *
 * The UDMA set-up is TI's documented one (TRM 10.1.3, sheets 196, 202,
 * 210, 211), as tests/qtest/indep/cpsw-indep-host-test.c does it for
 * CPSW9G: host 12 (A72_2) resources of TI's RM board configuration
 * (Tx/Rx channel 4, flows 82-97, rings 900-902), the PSI-L pairing by
 * TISCI RM_PSIL_PAIR; CPSW1's threads 4640h / C640h-C647h (TI's Linux
 * k3-psil-j784s4.c; the SoC model's HW-VERIFY line has the TRM's
 * disagreement).
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include <sys/socket.h>
#include "libqtest.h"

#define CPSW1           0x0c200000ULL
#define CPSW1_PATH      "/machine/soc/main_cpsw1"
#define NU              0x20000
#define P0              0x21000
#define P1              0x22000
#define STATS(p)        (0x3a000 + 0x200 * (p))
#define ALE             0x3e000

#define NU_CONTROL      0x004
#define   NU_VLAN_AWARE         (1u << 1)
#define   NU_P0_ENABLE          (1u << 2)
#define   NU_P0_RX_PAD          (1u << 14)
#define   NU_P0_TX_CRC_REMOVE   (1u << 13)
#define NU_STAT_PORT_EN 0x014
#define NU_VLAN_LTYPE   0x050

#define PN_CONTROL      0x004
#define   PN_DSCP_IPV4_EN       (1u << 1)
#define   P0_RX_REMAP_VLAN      (1u << 16)
#define   P0_RX_REMAP_DSCP_V4   (1u << 17)
#define P0_FLOW_ID_OFFSET 0x008
#define PN_PORT_VLAN    0x014
#define PN_TX_PRI_MAP   0x018
#define PN_RX_PRI_MAP   0x020
#define PN_RX_MAXLEN    0x024
#define PN_RX_DSCP_MAP(j) (0x120 + 4 * (j))
#define PN_MAC_CONTROL  0x330
#define   MAC_UP                0xa1    /* GMII_EN | GIG | FULLDUPLEX */

#define ST_RXGOOD       0x00
#define ST_RXOVERSIZED  0x18
#define ST_ALE_DROP     0x28
#define ST_TXGOOD       0x34
#define ST_TX_PRI(k)    (0x180 + 4 * (k))

#define ALE_CONTROL     0x08
#define   ALE_ENABLE            (1u << 31)
#define   ALE_CLEAR_TABLE       (1u << 30)
#define   ALE_VLAN_AWARE        (1u << 2)
#define   ALE_EN_VID0_MODE      (1u << 6)
#define ALE_TBLCTL      0x20
#define   TBLCTL_WRITE          (1u << 31)
#define ALE_TBLW2       0x34
#define ALE_TBLW1       0x38
#define ALE_TBLW0       0x3c
#define ALE_PORTCTL(n)  (0x40 + 4 * (n))
#define   PORT_FWD              3
#define ALE_MSK_MUX(n)  (0xc0 + 4 * (n))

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

#define CPSW1_THREAD    0x4640
#define UDMA_THREAD(c)  (0x1000 + (c))
#define DST(t)          ((t) | 0x8000)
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

/* TISCI through NAVSS0_SEC_PROXY_0: host 12 sends on 13, reads 11 */
#define SP_DATA         0x32c00000ULL
#define SP_RT           0x32400000ULL
#define SP_TX           13
#define SP_RX           11
#define TISCI_HOST      12
#define MSG_RM_PSIL_PAIR 0x1280
#define DEV_NAVSS0      280

typedef struct H {
    QTestState *qts;
    int fd;                     /* test side of port 1's socket */
    unsigned txi, rxi, fdqi;    /* next Tx, receive ring, free ring slot */
    unsigned txci;              /* next Tx completion ring slot */
} H;

static uint32_t rd(H *h, uint64_t a)
{
    return qtest_readl(h->qts, a);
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

static bool tisci(H *h, uint16_t type, const uint32_t *pl, int nw)
{
    static uint8_t seq = 0x40;
    uint32_t m[15] = { 0 };

    m[0] = type | (TISCI_HOST << 16) | ((uint32_t)++seq << 24);
    m[1] = 1u << 1;                     /* flags: AOP */
    for (int i = 0; i < nw; i++) {
        m[2 + i] = pl[i];
    }
    for (int i = 0; i < 15; i++) {
        wr(h, SP_DATA + 0x1000 * SP_TX + 4 + 4 * i, m[i]);
    }
    for (int i = 0; i < 50; i++) {
        if (rd(h, SP_RT + 0x1000 * SP_RX) & 0xff) {
            uint32_t r0 = rd(h, SP_DATA + 0x1000 * SP_RX + 4);
            uint32_t r1 = rd(h, SP_DATA + 0x1000 * SP_RX + 8);

            for (int k = 2; k < 15; k++) {
                rd(h, SP_DATA + 0x1000 * SP_RX + 4 + 4 * k);
            }
            return (r0 >> 24) == seq && (r1 & (1u << 1));
        }
        qtest_clock_step(h->qts, 100000);
    }
    return false;
}

static bool psil_pair(H *h, uint32_t src, uint32_t dst)
{
    uint32_t pl[3] = { DEV_NAVSS0, src, dst };

    return tisci(h, MSG_RM_PSIL_PAIR, pl, 3);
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
    return rd(h, RING_RT(r) + RT_OCC) & 0x1fffff;
}

static uint64_t ring_pop(H *h, int r, unsigned *idx)
{
    uint64_t v = qtest_readq(h->qts, RMEM(r) + 8 * (*idx % RING_N));

    *idx += 1;
    wr(h, RING_RT(r) + RT_DB, 0xff);
    return v;
}

/*
 * Free host descriptor i with its buffer (TRM 10.1.2.7.1.7) onto the
 * free ring at its next slot, and the doorbell.
 */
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
 * Start the machine (port 1 of CPSW1 on a socket), bring the CPSW up for
 * host traffic (TRM 12.2.1.3: P0 enabled, port 1's MAC up, statistics,
 * ALE cleared and enabled, both ports forwarding) and the UDMA with
 * @nfdq free descriptors. False when a PSI-L pairing is refused.
 */
/* extra QEMU options for the next h_up() (a -global) */
static const char *h_extra = "";

static bool h_up(H *h, int nfdq)
{
    int sv[2];
    g_autofree char *cmd = NULL;

    memset(h, 0, sizeof(*h));
    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
    h->fd = sv[0];
    cmd = g_strdup_printf("-machine j784s4-evm -m 4G -nodefaults "
                          "-nic hubport,id=mcunet,hubid=61 "
                          "-nic socket,id=mainnet,fd=%d %s", sv[1], h_extra);
    h->qts = qtest_init(cmd);
    close(sv[1]);

    wr(h, CPSW1 + NU + NU_CONTROL, NU_P0_ENABLE | NU_P0_RX_PAD |
        NU_P0_TX_CRC_REMOVE);
    wr(h, CPSW1 + NU + NU_STAT_PORT_EN, 0x3);
    wr(h, CPSW1 + P1 + PN_MAC_CONTROL, MAC_UP);
    wr(h, CPSW1 + ALE + ALE_CONTROL, ALE_CLEAR_TABLE);
    for (int i = 0; i < 100 &&
         (rd(h, CPSW1 + ALE + ALE_CONTROL) & ALE_CLEAR_TABLE); i++) {
        qtest_clock_step(h->qts, 10000);
    }
    wr(h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE);
    wr(h, CPSW1 + ALE + ALE_PORTCTL(0), PORT_FWD);
    wr(h, CPSW1 + ALE + ALE_PORTCTL(1), PORT_FWD);
    qtest_clock_step(h->qts, 10000000);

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
    if (!psil_pair(h, UDMA_THREAD(TXCH), DST(CPSW1_THREAD)) ||
        !psil_pair(h, CPSW1_THREAD, DST(UDMA_THREAD(RXCH)))) {
        return false;
    }
    wr(h, TCHANRT(TXCH) + RT_PEER8, 1u << 31);
    wr(h, TCHANRT(TXCH) + RT_CTL, RT_EN);
    wr(h, RCHANRT(RXCH) + RT_PEER8, 1u << 31);
    wr(h, RCHANRT(RXCH) + RT_CTL, RT_EN);
    wr(h, CPSW1 + P0 + P0_FLOW_ID_OFFSET, FLOW0);
    return true;
}

static void h_end(H *h)
{
    qtest_quit(h->qts);
    close(h->fd);
}

/*
 * A host packet on the channel's Tx ring for @to_port (0: the ALE looks
 * it up), with the 4 protocol-specific words @ps (control words 0-2, TRM
 * 12.2.1.2.8.2) when given; no doorbell yet.
 */
static void host_queue_ps(H *h, const uint8_t *f, size_t len, int to_port,
                          const uint32_t *ps)
{
    unsigned i = h->txi++;
    uint64_t d = TXDESC(i % 32), b = TXBUF(i % 32);

    if (len) {
        qtest_memwrite(h->qts, b, f, len);
    }
    qtest_memset(h->qts, d, 0, 0x100);
    qtest_writel(h->qts, d + 0, PD_TYPE_HOST | (ps ? 4u << 22 : 0) | len);
    for (int k = 0; ps && k < 4; k++) {
        qtest_writel(h->qts, d + 48 + 4 * k, ps[k]);
    }
    qtest_writel(h->qts, d + 8, R_TXC);
    qtest_writel(h->qts, d + 12, to_port & 0xff);
    qtest_writel(h->qts, d + 24, (uint32_t)b);
    qtest_writel(h->qts, d + 28, (uint32_t)(b >> 32));
    qtest_writel(h->qts, d + 32, len);
    qtest_writel(h->qts, d + 36, len);
    qtest_writel(h->qts, d + 40, (uint32_t)b);
    qtest_writel(h->qts, d + 44, (uint32_t)(b >> 32));
    qtest_writeq(h->qts, RMEM(TXCH) + 8 * (i % RING_N), d);
}

static void host_queue(H *h, const uint8_t *f, size_t len, int to_port)
{
    host_queue_ps(h, f, len, to_port, NULL);
}

/* A host packet (the channel's thread, 0) to @to_port, and 2 ms */
static void host_send(H *h, const uint8_t *f, size_t len, int to_port)
{
    host_queue(h, f, len, to_port);
    wr(h, RING_RT(TXCH) + RT_DB, 1);
    run(h, 20);
}

static void sock_send(H *h, const uint8_t *f, size_t len)
{
    uint32_t be = cpu_to_be32(len);

    g_assert_cmpint(send(h->fd, &be, 4, 0), ==, 4);
    g_assert_cmpint(send(h->fd, f, len, 0), ==, (ssize_t)len);
    run(h, 20);
}

static int sock_recv(H *h, uint8_t *buf, size_t max)
{
    uint32_t be;
    ssize_t n;

    for (int i = 0; i < 50; i++) {
        n = recv(h->fd, &be, 4, MSG_DONTWAIT);
        if (n == 4) {
            uint32_t len = be32_to_cpu(be);

            g_assert_cmpuint(len, <=, max);
            n = recv(h->fd, buf, len, MSG_WAITALL);
            g_assert_cmpint(n, ==, len);
            return len;
        }
        qtest_clock_step(h->qts, 100000);
    }
    return -1;
}

/*
 * The flow of the next packet on the receive ring (PD word 1 13:0,
 * TRM 10.1.2.2.1), -1 when none comes; its descriptor goes back on the
 * free ring.
 */
static int host_flow(H *h)
{
    uint64_t d;
    uint32_t w1;

    for (int i = 0; i < 50 && !ring_occ(h, R_RX); i++) {
        qtest_clock_step(h->qts, 100000);
    }
    if (!ring_occ(h, R_RX)) {
        return -1;
    }
    d = ring_pop(h, R_RX, &h->rxi) & 0xffffffffffffULL;
    w1 = qtest_readl(h->qts, d + 4);
    g_assert_cmphex(d, >=, RXDESC(0));
    fdq_give(h, (d - RXDESC(0)) / 0x100);
    return w1 & 0x3fff;
}

/* A broadcast from 02:00:00:00:00:01 of @len bytes, EtherType @type */
static size_t bcast(uint8_t *f, uint16_t type, size_t len)
{
    memset(f, 0, len);
    memset(f, 0xff, 6);
    f[6] = 0x02;
    f[11] = 0x01;
    stw_be_p(f + 12, type);
    return len;
}

/* The same with a tag of type @lt, @pcp, @vid */
static size_t bcast_tagged(uint8_t *f, uint16_t lt, unsigned pcp,
                           unsigned vid, size_t len)
{
    bcast(f, lt, len);
    stw_be_p(f + 14, (pcp << 13) | vid);
    stw_be_p(f + 16, 0x88b5);
    return len;
}

/* An IPv4 broadcast with DSCP @dscp (TOS = DSCP << 2) */
static size_t bcast_ipv4(uint8_t *f, unsigned dscp, size_t len)
{
    bcast(f, 0x0800, len);
    f[14] = 0x45;
    f[15] = dscp << 2;
    stw_be_p(f + 16, len - 14);
    f[22] = 64;
    f[23] = 17;
    return len;
}

/* Set nibble @k of a priority map @map to @v */
static uint32_t pmap(uint32_t map, unsigned k, unsigned v)
{
    return (map & ~(0xfu << (4 * k))) | (v << (4 * k));
}

/*
 * Frames from port 1 to the host: their switch priority is the flow
 * (FLOW_ID_OFFSET + p for port 1, TRM 12.2.1.2.8.1 Figure 12-87 FLOW_ID
 * "{from_port-1, switch priority}" with the ALE default thread off).
 * The packet priority of an untagged non-IP frame is port 1's PORT_PRI
 * (PORT_VLAN 15:13, TRM 12.2.1.2.6.2), of a frame whose first LTYPE is
 * VLAN_LTYPE's inner type (or 8100h) the tag's PCP, of an IPv4 frame
 * with CONTROL DSCP_IPV4_EN its DSCP through RX_DSCP_MAP (12.2.1.2.6.1.11);
 * RX_PRI_MAP maps it to the header priority, P0's TX_PRI_MAP that to
 * the switch priority. FLOW_ID_OFFSET moves every flow.
 */
static void test_rx_pri(void)
{
    H h;
    uint8_t f[128];

    g_assert_true(h_up(&h, 8));
    sock_send(&h, f, bcast(f, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);

    wr(&h, CPSW1 + P1 + PN_PORT_VLAN, 5u << 13);
    sock_send(&h, f, bcast(f, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, FLOW0 + 5);

    wr(&h, CPSW1 + P1 + PN_RX_PRI_MAP, pmap(0x76543210, 5, 2));
    sock_send(&h, f, bcast(f, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, FLOW0 + 2);

    wr(&h, CPSW1 + P0 + PN_TX_PRI_MAP, pmap(0x76543210, 2, 7));
    sock_send(&h, f, bcast(f, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, FLOW0 + 7);
    wr(&h, CPSW1 + P0 + PN_TX_PRI_MAP, 0x76543210);
    wr(&h, CPSW1 + P1 + PN_RX_PRI_MAP, 0x76543210);
    wr(&h, CPSW1 + P1 + PN_PORT_VLAN, 0);

    /* a 9100h tag counts once VLAN_LTYPE's inner type is 9100h */
    sock_send(&h, f, bcast_tagged(f, 0x9100, 6, 10, 64));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    wr(&h, CPSW1 + NU + NU_VLAN_LTYPE, 0x88a89100);
    sock_send(&h, f, bcast_tagged(f, 0x9100, 6, 10, 64));
    g_assert_cmpint(host_flow(&h), ==, FLOW0 + 6);
    sock_send(&h, f, bcast_tagged(f, 0x8100, 3, 10, 64));
    g_assert_cmpint(host_flow(&h), ==, FLOW0 + 3);

    /* DSCP 46: RX_DSCP_MAP word 5 nibble 6, with DSCP_IPV4_EN */
    wr(&h, CPSW1 + P1 + PN_RX_DSCP_MAP(5), 4u << 24);
    sock_send(&h, f, bcast_ipv4(f, 46, 64));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    wr(&h, CPSW1 + P1 + PN_CONTROL, PN_DSCP_IPV4_EN);
    sock_send(&h, f, bcast_ipv4(f, 46, 64));
    g_assert_cmpint(host_flow(&h), ==, FLOW0 + 4);

    wr(&h, CPSW1 + P0 + P0_FLOW_ID_OFFSET, FLOW0 + 3);
    sock_send(&h, f, bcast_ipv4(f, 46, 64));
    g_assert_cmpint(host_flow(&h), ==, FLOW0 + 7);
    h_end(&h);
}

/*
 * Host frames to port 1, the ALE VLAN aware with VLAN 100 (the 2G's
 * NU-layout VLAN entry, port 1 not force-untagged: TRM 12.2.1.2.6.1.9.7,
 * 12.2.1.2.6.4.1): an untagged host frame is in P0 PORT_VLAN's VLAN and
 * leaves port 1 with a tag of that VID whose PCP is the header priority
 * (12.2.1.2.6.4.1.1): PORT_PRI (or with CONTROL DSCP_IPV4_EN an IPv4
 * frame's DSCP through RX_DSCP_MAP) through P0's RX_PRI_MAP. The switch
 * priority it leaves with, port 1's TX_PRI_MAP of the CPPI thread (0
 * here), or with RX_REMAP_VLAN / RX_REMAP_DSCP_V4 of the packet priority
 * (12.2.1.2.6.3), is counted in port 1's ENET_PN_TX_PRI.
 */
static void test_tx_pri(void)
{
    H h;
    uint8_t f[128], b[2048];
    uint32_t e[3] = { 0 };
    int n;

    g_assert_true(h_up(&h, 4));
    /* VLAN aware egress is CPSW_CONTROL's (12.2.1.2.6.4.1), as Linux */
    wr(&h, CPSW1 + NU + NU_CONTROL,
       NU_P0_ENABLE | NU_P0_RX_PAD | NU_P0_TX_CRC_REMOVE | NU_VLAN_AWARE);
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE | ALE_VLAN_AWARE);
    e[0] = 0x3;                         /* members: ports 0 and 1 */
    e[1] = (2u << 28) | (100u << 16);   /* type VLAN, VID 100 */
    wr(&h, CPSW1 + ALE + ALE_TBLW0, e[0]);
    wr(&h, CPSW1 + ALE + ALE_TBLW1, e[1]);
    wr(&h, CPSW1 + ALE + ALE_TBLW2, e[2]);
    wr(&h, CPSW1 + ALE + ALE_TBLCTL, TBLCTL_WRITE | 0);
    wr(&h, CPSW1 + P0 + PN_PORT_VLAN, (3u << 13) | 100);

    host_send(&h, f, bcast(f, 0x88b5, 60), 1);
    n = sock_recv(&h, b, sizeof(b));
    g_assert_cmpint(n, ==, 64);
    g_assert_cmphex(lduw_be_p(b + 12), ==, 0x8100);
    g_assert_cmphex(lduw_be_p(b + 14), ==, (3u << 13) | 100);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_TX_PRI(0)), ==, 1);

    wr(&h, CPSW1 + P0 + PN_RX_PRI_MAP, pmap(0x76543210, 3, 5));
    host_send(&h, f, bcast(f, 0x88b5, 60), 1);
    n = sock_recv(&h, b, sizeof(b));
    g_assert_cmpint(n, ==, 64);
    g_assert_cmphex(lduw_be_p(b + 14), ==, (5u << 13) | 100);

    /* DSCP 10 through P0's RX_DSCP_MAP (word 1 nibble 2) */
    wr(&h, CPSW1 + P0 + PN_RX_PRI_MAP, 0x76543210);
    wr(&h, CPSW1 + P0 + PN_RX_DSCP_MAP(1), 6u << 8);
    wr(&h, CPSW1 + P0 + PN_CONTROL, PN_DSCP_IPV4_EN);
    host_send(&h, f, bcast_ipv4(f, 10, 60), 1);
    n = sock_recv(&h, b, sizeof(b));
    g_assert_cmpint(n, ==, 64);
    g_assert_cmphex(lduw_be_p(b + 14), ==, (6u << 13) | 100);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_TX_PRI(0)), ==, 3);

    /* RX_REMAP_DSCP_V4: the packet priority 6 is the switch priority */
    wr(&h, CPSW1 + P0 + PN_CONTROL, PN_DSCP_IPV4_EN | P0_RX_REMAP_DSCP_V4);
    host_send(&h, f, bcast_ipv4(f, 10, 60), 1);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 64);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_TX_PRI(6)), ==, 1);

    /* RX_REMAP_VLAN: a tagged host frame's PCP 4; TX_PRI_MAP 4 -> 1 */
    wr(&h, CPSW1 + P0 + PN_CONTROL, P0_RX_REMAP_VLAN);
    wr(&h, CPSW1 + P1 + PN_TX_PRI_MAP, pmap(0x76543210, 4, 1));
    host_send(&h, f, bcast_tagged(f, 0x8100, 4, 100, 64), 1);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 64);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_TX_PRI(1)), ==, 1);
    /* without it the thread (0): TX_PRI_MAP 0 -> 2 */
    wr(&h, CPSW1 + P0 + PN_CONTROL, 0);
    wr(&h, CPSW1 + P1 + PN_TX_PRI_MAP, pmap(0x76543210, 0, 2));
    host_send(&h, f, bcast_tagged(f, 0x8100, 4, 100, 64), 1);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 64);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_TX_PRI(2)), ==, 1);

    /* P0 RX_MAXLEN: a frame longer with its FCS is dropped and counted */
    wr(&h, CPSW1 + P0 + PN_RX_MAXLEN, 100);
    memset(f, 0, sizeof(f));
    host_send(&h, f, bcast(f, 0x88b5, 100), 1);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), <, 0);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(0) + ST_RXOVERSIZED), ==, 1);
    host_send(&h, f, bcast(f, 0x88b5, 96), 1);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 100);
    h_end(&h);
}

/*
 * The VLAN mask mux registers (sheet 69 ALE_MSK_MUX1_j, TRM
 * 12.2.1.2.6.1.9.7): the 2G's VLAN entry gives the unregistered
 * multicast mask as an index (bits 22:20) into MSK_MUX0-7, ANDed with
 * the member list. An unregistered multicast from port 1 in VLAN 200
 * reaches the host while the selected MSK_MUX has port 0's bit.
 */
static void test_msk_mux(void)
{
    H h;
    uint8_t f[128];
    uint32_t e[3] = { 0 };

    g_assert_true(h_up(&h, 8));
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE | ALE_VLAN_AWARE);
    for (int idx = 1; idx < 8; idx += 6) {
        e[0] = 0x3 | ((uint32_t)idx << 20);
        e[1] = (2u << 28) | (200u << 16);
        wr(&h, CPSW1 + ALE + ALE_TBLW0, e[0]);
        wr(&h, CPSW1 + ALE + ALE_TBLW1, e[1]);
        wr(&h, CPSW1 + ALE + ALE_TBLW2, e[2]);
        wr(&h, CPSW1 + ALE + ALE_TBLCTL, TBLCTL_WRITE | 0);
        bcast_tagged(f, 0x8100, 0, 200, 64);
        f[0] = 0x01;                    /* 01:ff:...: multicast, no entry */
        wr(&h, CPSW1 + ALE + ALE_MSK_MUX(idx), 0);
        g_assert_cmphex(rd(&h, CPSW1 + ALE + ALE_MSK_MUX(idx)), ==, 0);
        sock_send(&h, f, 64);
        g_assert_cmpint(host_flow(&h), ==, -1);
        wr(&h, CPSW1 + ALE + ALE_MSK_MUX(idx), 0x1);
        g_assert_cmphex(rd(&h, CPSW1 + ALE + ALE_MSK_MUX(idx)), ==, 0x1);
        sock_send(&h, f, 64);
        g_assert_cmpint(host_flow(&h), ==, FLOW0);
    }
    /* MSK_MUX0 is read-only, 3 (sheet 69) */
    wr(&h, CPSW1 + ALE + ALE_MSK_MUX(0), 0);
    g_assert_cmphex(rd(&h, CPSW1 + ALE + ALE_MSK_MUX(0)), ==, 3);
    h_end(&h);
}

/* Anything on port 1's socket now (no time passes)? */
static bool sock_pending(H *h)
{
    uint32_t be;

    return recv(h->fd, &be, 4, MSG_DONTWAIT | MSG_PEEK) == 4;
}

/*
 * Energy Efficient Ethernet (TRM 12.2.1.2.6.14; sheet 69 CONTROL_REG
 * EEE_EN, EEE_PRESCALE, P0/PN IDLE2LPI, LPI2WAKE, EEE_STATUS): the counts
 * on CPPI_ICLK (200 MHz on main CPSW1, the model's) divided by
 * EEE_PRESCALE 100, 500 ns each. Port 1 enters transmit LPI after
 * IDLE2LPI 1000 counts (500 us) idle, the host port when both its
 * directions were idle for P0 IDLE2LPI 1000; a host frame for port 1 then
 * wakes P0 (TX_WAKE) and waits port 1's LPI2WAKE 2000 counts (1 ms) with
 * TX_FIFO_HOLD before it leaves. EEE_STATUS: WAIT_IDLE2LPI while the idle
 * count runs; RX/TX_FIFO_EMPTY; port 1's RX_LPI the PHY's (TI's reset 1).
 */
#define PN_IDLE2LPI     0x030
#define PN_LPI2WAKE     0x034
#define PN_EEE_STATUS   0x038
#define NU_EEE_PRESCALE 0x02c
#define SS_CONTROL      0x00c

static void test_eee(void)
{
    H h;
    uint8_t f[128], b[2048];
    uint32_t good;

    g_assert_true(h_up(&h, 4));
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_EEE_STATUS), ==, 0x62);
    g_assert_cmphex(rd(&h, CPSW1 + P0 + PN_EEE_STATUS), ==, 0x60);
    wr(&h, CPSW1 + NU + NU_EEE_PRESCALE, 100);
    wr(&h, CPSW1 + P1 + PN_IDLE2LPI, 1000);
    wr(&h, CPSW1 + P1 + PN_LPI2WAKE, 2000);
    wr(&h, CPSW1 + P0 + PN_IDLE2LPI, 1000);
    wr(&h, CPSW1 + P0 + PN_LPI2WAKE, 4000);
    wr(&h, CPSW1 + SS_CONTROL, 1);              /* EEE_EN */
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_EEE_STATUS), ==, 0x63);
    g_assert_cmphex(rd(&h, CPSW1 + P0 + PN_EEE_STATUS), ==, 0x61);
    qtest_clock_step(h.qts, 400000);
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_EEE_STATUS), ==, 0x63);
    qtest_clock_step(h.qts, 200000);
    /* LPI: TX_LPI, TX_FIFO_HOLD; the host port also RX_LPI */
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_EEE_STATUS), ==, 0x76);
    g_assert_cmphex(rd(&h, CPSW1 + P0 + PN_EEE_STATUS), ==, 0x76);

    /* a host frame for port 1: the host port wakes, port 1 holds it */
    good = rd(&h, CPSW1 + STATS(0) + ST_RXGOOD);
    bcast(f, 0x88b5, 60);
    qtest_memwrite(h.qts, TXBUF(0), f, 60);
    qtest_memset(h.qts, TXDESC(0), 0, 0x100);
    qtest_writel(h.qts, TXDESC(0) + 0, PD_TYPE_HOST | 60);
    qtest_writel(h.qts, TXDESC(0) + 8, R_TXC);
    qtest_writel(h.qts, TXDESC(0) + 12, 1);
    qtest_writel(h.qts, TXDESC(0) + 24, (uint32_t)TXBUF(0));
    qtest_writel(h.qts, TXDESC(0) + 32, 60);
    qtest_writel(h.qts, TXDESC(0) + 36, 60);
    qtest_writel(h.qts, TXDESC(0) + 40, (uint32_t)TXBUF(0));
    qtest_writeq(h.qts, RMEM(TXCH), TXDESC(0));
    h.txi = 1;
    wr(&h, RING_RT(TXCH) + RT_DB, 1);
    for (int i = 0; i < 40 && rd(&h, CPSW1 + STATS(0) + ST_RXGOOD) == good;
         i++) {
        qtest_clock_step(h.qts, 5000);
    }
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(0) + ST_RXGOOD), ==, good + 1);
    g_assert_false(sock_pending(&h));
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_EEE_STATUS), ==, 0x3a);
    g_assert_cmphex(rd(&h, CPSW1 + P0 + PN_EEE_STATUS), ==, 0x78);
    qtest_clock_step(h.qts, 1100000);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 60);
    /* sent: the idle count runs again */
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_EEE_STATUS), ==, 0x63);
    /* EEE_EN cleared: no count, no LPI */
    wr(&h, CPSW1 + SS_CONTROL, 0);
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_EEE_STATUS), ==, 0x62);
    g_assert_cmphex(rd(&h, CPSW1 + P0 + PN_EEE_STATUS), ==, 0x60);
    h_end(&h);
}

/*
 * The EEE clock stop interface (TRM 12.2.1.2.6.14; sheet 69
 * SUBSSYSTEM_STATUS EEE_CLKSTOP_ACK, CONTROL_REG EEE_PHY_ONLY): with the
 * LPSC's EEE_CLKSTOP_REQ (GPIO in "eee-clkstop-req") high, ACK is set
 * once the host port and port 1 are both in LPI, and stays set while REQ
 * is high; REQ falling clears it and starts each port's LPI2WAKE count
 * (counts of 500 ns as in test_eee). EEE_PHY_ONLY or EEE_EN cleared: no ACK.
 */
#define SS_STATUS       0x01c

static void test_eee_clkstop(void)
{
    H h;

    g_assert_true(h_up(&h, 4));
    g_assert_cmphex(rd(&h, CPSW1 + SS_STATUS), ==, 0);
    wr(&h, CPSW1 + NU + NU_EEE_PRESCALE, 100);
    wr(&h, CPSW1 + P1 + PN_IDLE2LPI, 1000);
    wr(&h, CPSW1 + P1 + PN_LPI2WAKE, 2000);
    wr(&h, CPSW1 + P0 + PN_IDLE2LPI, 1000);
    wr(&h, CPSW1 + P0 + PN_LPI2WAKE, 4000);
    wr(&h, CPSW1 + SS_CONTROL, 1);              /* EEE_EN */
    qtest_set_irq_in(h.qts, CPSW1_PATH, "eee-clkstop-req", 0, 1);
    g_assert_cmphex(rd(&h, CPSW1 + SS_STATUS), ==, 0);   /* not in LPI */
    qtest_clock_step(h.qts, 600000);
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_EEE_STATUS), ==, 0x76);
    g_assert_cmphex(rd(&h, CPSW1 + P0 + PN_EEE_STATUS), ==, 0x76);
    g_assert_cmphex(rd(&h, CPSW1 + SS_STATUS), ==, 1);   /* ACK */
    wr(&h, CPSW1 + SS_STATUS, 0);                        /* read-only */
    g_assert_cmphex(rd(&h, CPSW1 + SS_STATUS), ==, 1);
    qtest_clock_step(h.qts, 1000000);
    g_assert_cmphex(rd(&h, CPSW1 + SS_STATUS), ==, 1);

    /* REQ falls: ACK clears, both ports count LPI2WAKE */
    qtest_set_irq_in(h.qts, CPSW1_PATH, "eee-clkstop-req", 0, 0);
    g_assert_cmphex(rd(&h, CPSW1 + SS_STATUS), ==, 0);
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_EEE_STATUS), ==, 0x7a);
    g_assert_cmphex(rd(&h, CPSW1 + P0 + PN_EEE_STATUS), ==, 0x78);
    qtest_clock_step(h.qts, 1100000);           /* port 1's 1 ms is over */
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_EEE_STATUS), ==, 0x63);
    g_assert_cmphex(rd(&h, CPSW1 + P0 + PN_EEE_STATUS), ==, 0x78);

    /* REQ high again: no ACK until the host port is in LPI too */
    qtest_set_irq_in(h.qts, CPSW1_PATH, "eee-clkstop-req", 0, 1);
    qtest_clock_step(h.qts, 500000);            /* port 1 in LPI */
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_EEE_STATUS), ==, 0x76);
    g_assert_cmphex(rd(&h, CPSW1 + SS_STATUS), ==, 0);
    qtest_clock_step(h.qts, 1500000);           /* P0: 2 ms wake + 0.5 ms */
    g_assert_cmphex(rd(&h, CPSW1 + P0 + PN_EEE_STATUS), ==, 0x76);
    g_assert_cmphex(rd(&h, CPSW1 + SS_STATUS), ==, 1);

    /* EEE_EN cleared: ACK clears */
    wr(&h, CPSW1 + SS_CONTROL, 0);
    g_assert_cmphex(rd(&h, CPSW1 + SS_STATUS), ==, 0);
    qtest_set_irq_in(h.qts, CPSW1_PATH, "eee-clkstop-req", 0, 0);

    /* EEE_PHY_ONLY: the clock is not gated, no ACK; cleared: ACK */
    wr(&h, CPSW1 + SS_CONTROL, 3);
    g_assert_cmphex(rd(&h, CPSW1 + SS_CONTROL), ==, 3);
    qtest_set_irq_in(h.qts, CPSW1_PATH, "eee-clkstop-req", 0, 1);
    qtest_clock_step(h.qts, 600000);
    g_assert_cmphex(rd(&h, CPSW1 + P0 + PN_EEE_STATUS), ==, 0x76);
    g_assert_cmphex(rd(&h, CPSW1 + SS_STATUS), ==, 0);
    wr(&h, CPSW1 + SS_CONTROL, 1);
    g_assert_cmphex(rd(&h, CPSW1 + SS_STATUS), ==, 1);
    qtest_set_irq_in(h.qts, CPSW1_PATH, "eee-clkstop-req", 0, 0);
    g_assert_cmphex(rd(&h, CPSW1 + SS_STATUS), ==, 0);
    h_end(&h);
}

/*
 * The PHY's wakeup of the clock stop (TRM 12.2.1.2.6.14): port 1's RX_LPI
 * is its PHY's receive LPI indication (GPIO in "phy-rx-lpi", high from the
 * start as TI's reset value); while it is removed, ACK is not set ("all
 * transmit and receive ports"); with ACK set, removing it asserts
 * EEE_CLKSTOP_WAKEUP (GPIO out "eee-clkstop-wakeup"), which drops with
 * ACK: REQ falling or EEE_EN cleared.
 */
static void test_eee_clkstop_wakeup(void)
{
    H h;

    g_assert_true(h_up(&h, 4));
    qtest_irq_intercept_out_named(h.qts, CPSW1_PATH, "eee-clkstop-wakeup");
    wr(&h, CPSW1 + NU + NU_EEE_PRESCALE, 100);
    wr(&h, CPSW1 + P1 + PN_IDLE2LPI, 1000);
    wr(&h, CPSW1 + P1 + PN_LPI2WAKE, 2000);
    wr(&h, CPSW1 + P0 + PN_IDLE2LPI, 1000);
    wr(&h, CPSW1 + P0 + PN_LPI2WAKE, 4000);
    wr(&h, CPSW1 + SS_CONTROL, 1);              /* EEE_EN */
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_EEE_STATUS), ==, 0x63);
    qtest_set_irq_in(h.qts, CPSW1_PATH, "phy-rx-lpi", 0, 0);
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_EEE_STATUS), ==, 0x61);
    g_assert_false(qtest_get_irq(h.qts, 0));   /* no ACK: no wakeup */

    /* the PHY out of receive LPI: no ACK; back in LPI: ACK */
    qtest_set_irq_in(h.qts, CPSW1_PATH, "eee-clkstop-req", 0, 1);
    qtest_clock_step(h.qts, 600000);
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_EEE_STATUS), ==, 0x74);
    g_assert_cmphex(rd(&h, CPSW1 + SS_STATUS), ==, 0);
    qtest_set_irq_in(h.qts, CPSW1_PATH, "phy-rx-lpi", 0, 1);
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_EEE_STATUS), ==, 0x76);
    g_assert_cmphex(rd(&h, CPSW1 + SS_STATUS), ==, 1);
    g_assert_false(qtest_get_irq(h.qts, 0));

    /* receive LPI removed with ACK: WAKEUP; it drops with ACK at REQ low */
    qtest_set_irq_in(h.qts, CPSW1_PATH, "phy-rx-lpi", 0, 0);
    g_assert_true(qtest_get_irq(h.qts, 0));
    g_assert_cmphex(rd(&h, CPSW1 + SS_STATUS), ==, 1);
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_EEE_STATUS), ==, 0x74);
    qtest_set_irq_in(h.qts, CPSW1_PATH, "eee-clkstop-req", 0, 0);
    g_assert_false(qtest_get_irq(h.qts, 0));
    g_assert_cmphex(rd(&h, CPSW1 + SS_STATUS), ==, 0);

    /* again; EEE_EN cleared drops ACK and WAKEUP */
    qtest_set_irq_in(h.qts, CPSW1_PATH, "phy-rx-lpi", 0, 1);
    qtest_set_irq_in(h.qts, CPSW1_PATH, "eee-clkstop-req", 0, 1);
    qtest_clock_step(h.qts, 3000000);
    g_assert_cmphex(rd(&h, CPSW1 + SS_STATUS), ==, 1);
    qtest_set_irq_in(h.qts, CPSW1_PATH, "phy-rx-lpi", 0, 0);
    g_assert_true(qtest_get_irq(h.qts, 0));
    wr(&h, CPSW1 + SS_CONTROL, 0);
    g_assert_false(qtest_get_irq(h.qts, 0));
    g_assert_cmphex(rd(&h, CPSW1 + SS_STATUS), ==, 0);
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_EEE_STATUS), ==, 0x60);
    h_end(&h);
}

/*
 * Header ECC and packet protect CRC of the CPSW2G RAMs (TRM 12.2.1.2.6.12,
 * through MAIN_CPSW1's ECC aggregator, RAM IDs 0-3 the packet header
 * RAMs): a forced single-bit error in a header RAM with an ECC_ERR_EN bit
 * is reported with its row and bit, a bit of the ECC code (208-255) as
 * bit 0, with the SEC event to the ESM (ECC_PULSE_INTR). With ECC_CRC_MODE
 * no header bit is flipped; the next frame out has a protect CRC error:
 * to the host dropped, to port 1 not delivered; TX_MEMORY_PROTECT_ERROR of
 * the egress port counts it and raises STAT_PEND.
 */
#define ECC1_AGGR       0x02A22000ULL
#define E1_VECTOR       0x008
#define   E1_VEC_RD             (1u << 15)
#define   E1_VEC_ADDR(a)        ((uint32_t)(a) << 16)
#define E1_SEC_STATUS0  0x040
#define E1_SEC_EN_SET0  0x080
#define E1_CTRL         0x14
#define E1_ERR_CTRL1    0x18
#define E1_ERR_CTRL2    0x1c
#define E1_ERR_STAT1    0x20
#define E1_ERR_STAT2    0x24
#define E1_CTRL_SEC     0x1cf           /* 0x187 | FORCE_SEC | ERROR_ONCE */
#define E1_CTRL_ONCE    0x40            /* ERROR_ONCE */
#define ESM0_RAW_38     0x00700420ULL   /* event 38: MAIN_CPSW1 ECC SEC */
#define NU_ECC_CRC_MODE (1u << 31)
#define P0_ECC_ERR_EN_RX (1u << 15)
#define P0_ECC_ERR_EN_TX (1u << 14)
#define ST_TX_MEM_PROT  0x17c
#define CPSW1_INTD_STAT 0x01500         /* bit 2: STAT_PEND */

static void e1wr(QTestState *q, uint32_t ram, uint32_t off, uint32_t v)
{
    qtest_writel(q, ECC1_AGGR + E1_VECTOR, ram);
    qtest_writel(q, ECC1_AGGR + off, v);
}

static uint32_t e1rd(QTestState *q, uint32_t ram, uint32_t off)
{
    qtest_writel(q, ECC1_AGGR + E1_VECTOR, ram | E1_VEC_RD | E1_VEC_ADDR(off));
    return qtest_readl(q, ECC1_AGGR + off);
}

static void test_ecc_header(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm -m 4G -nodefaults");

    qtest_writel(q, ECC1_AGGR + E1_SEC_EN_SET0, 0xf);
    e1wr(q, 1, E1_ERR_CTRL1, 7);
    e1wr(q, 1, E1_ERR_CTRL2, 5);
    e1wr(q, 1, E1_CTRL, E1_CTRL_SEC);           /* no ECC_ERR_EN: none */
    g_assert_cmphex(qtest_readl(q, ECC1_AGGR + E1_SEC_STATUS0), ==, 0);
    g_assert_cmphex(qtest_readl(q, ESM0_RAW_38) & (1u << 6), ==, 0);

    qtest_writel(q, CPSW1 + P0 + PN_CONTROL, P0_ECC_ERR_EN_TX);
    e1wr(q, 1, E1_CTRL, E1_CTRL_SEC);
    g_assert_cmphex(qtest_readl(q, ECC1_AGGR + E1_SEC_STATUS0), ==, 0x2);
    g_assert_cmphex(qtest_readl(q, ESM0_RAW_38) & (1u << 6), ==, 1u << 6);
    g_assert_cmphex(e1rd(q, 1, E1_ERR_STAT1) >> 16, ==, 5);
    g_assert_cmphex(e1rd(q, 1, E1_ERR_STAT2), ==, 7);

    /* bit 230: in the ECC code, reported as bit 0 */
    qtest_writel(q, CPSW1 + P0 + PN_CONTROL, P0_ECC_ERR_EN_RX);
    e1wr(q, 2, E1_ERR_CTRL1, 3);
    e1wr(q, 2, E1_ERR_CTRL2, 230);
    e1wr(q, 2, E1_CTRL, E1_CTRL_SEC);
    g_assert_cmphex(qtest_readl(q, ECC1_AGGR + E1_SEC_STATUS0), ==, 0x6);
    g_assert_cmphex(e1rd(q, 2, E1_ERR_STAT1) >> 16, ==, 0);
    g_assert_cmphex(e1rd(q, 2, E1_ERR_STAT2), ==, 3);

    /* ECC_CRC_MODE: no header bit flipped, nothing reported */
    qtest_writel(q, CPSW1 + NU + NU_CONTROL, NU_ECC_CRC_MODE);
    e1wr(q, 3, E1_CTRL, E1_CTRL_SEC);
    g_assert_cmphex(qtest_readl(q, ECC1_AGGR + E1_SEC_STATUS0), ==, 0x6);
    qtest_quit(q);
}

static void test_ecc_protect(void)
{
    H h;
    uint8_t f[64], b[2048];

    g_assert_true(h_up(&h, 4));
    wr(&h, CPSW1 + NU + NU_CONTROL, NU_P0_ENABLE | NU_P0_RX_PAD |
       NU_P0_TX_CRC_REMOVE | NU_ECC_CRC_MODE);
    wr(&h, CPSW1 + P0 + PN_CONTROL, P0_ECC_ERR_EN_RX);
    g_assert_cmphex(rd(&h, CPSW1 + CPSW1_INTD_STAT) & 4, ==, 0);

    /* host egress: dropped, counted, STAT_PEND; no ECC status */
    e1wr(h.qts, 1, E1_ERR_CTRL2, 3);
    e1wr(h.qts, 1, E1_CTRL, E1_CTRL_SEC);
    sock_send(&h, f, bcast(f, 0x88b5, 60));
    run(&h, 20);
    g_assert_cmpuint(ring_occ(&h, R_RX), ==, 0);
    g_assert_cmphex(rd(&h, CPSW1 + STATS(0) + ST_TX_MEM_PROT), ==, 1);
    g_assert_cmphex(rd(&h, CPSW1 + CPSW1_INTD_STAT) & 4, ==, 4);
    g_assert_cmphex(qtest_readl(h.qts, ECC1_AGGR + E1_SEC_STATUS0), ==, 0);
    sock_send(&h, f, bcast(f, 0x88b5, 60));     /* ERROR_ONCE: good */
    run(&h, 20);
    g_assert_cmpuint(ring_occ(&h, R_RX), ==, 1);
    g_assert_cmphex(rd(&h, CPSW1 + STATS(0) + ST_TX_MEM_PROT), ==, 1);
    wr(&h, CPSW1 + STATS(0) + ST_TX_MEM_PROT, 1);  /* write to decrement */
    g_assert_cmphex(rd(&h, CPSW1 + CPSW1_INTD_STAT) & 4, ==, 0);

    /* Ethernet egress: not delivered (bad CRC), counted on port 1 */
    e1wr(h.qts, 1, E1_CTRL, E1_CTRL_SEC);
    host_send(&h, f, bcast(f, 0x88b5, 60), 1);
    g_assert_false(sock_pending(&h));
    g_assert_cmphex(rd(&h, CPSW1 + STATS(1) + ST_TX_MEM_PROT), ==, 1);
    host_send(&h, f, bcast(f, 0x88b5, 60), 1);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 60);
    g_assert_cmphex(rd(&h, CPSW1 + STATS(1) + ST_TX_MEM_PROT), ==, 1);

    /* no ECC_ERR_EN: no protect error */
    wr(&h, CPSW1 + P0 + PN_CONTROL, 0);
    e1wr(h.qts, 1, E1_CTRL, E1_CTRL_SEC);
    host_send(&h, f, bcast(f, 0x88b5, 60), 1);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 60);
    g_assert_cmphex(rd(&h, CPSW1 + STATS(1) + ST_TX_MEM_PROT), ==, 1);

    /* the 8-bit count stops at FFh, no rollover (TRM 12.2.1.2.6.18.8.15) */
    wr(&h, CPSW1 + P0 + PN_CONTROL, P0_ECC_ERR_EN_RX);
    e1wr(h.qts, 1, E1_CTRL, E1_CTRL_SEC & ~E1_CTRL_ONCE);
    for (int i = 0; i < 257; i++) {
        sock_send(&h, f, bcast(f, 0x88b5, 60));
        run(&h, 1);
    }
    run(&h, 20);
    g_assert_cmpuint(ring_occ(&h, R_RX), ==, 1);
    g_assert_cmphex(rd(&h, CPSW1 + STATS(0) + ST_TX_MEM_PROT), ==, 0xff);
    wr(&h, CPSW1 + STATS(0) + ST_TX_MEM_PROT, 1);
    g_assert_cmphex(rd(&h, CPSW1 + STATS(0) + ST_TX_MEM_PROT), ==, 0xfe);
    h_end(&h);
}

/* Frames now on port 1's socket (read; no time passes) */
static int sock_count(H *h)
{
    uint8_t b[2048];
    uint32_t be;
    int n = 0;

    while (recv(h->fd, &be, 4, MSG_DONTWAIT) == 4) {
        uint32_t len = be32_to_cpu(be);

        g_assert_cmpuint(len, <=, sizeof(b));
        g_assert_cmpint(recv(h->fd, b, len, MSG_WAITALL), ==, len);
        n++;
    }
    return n;
}

/*
 * Rate limiting (TRM 12.2.1.2.6.6.2 Ethernet port transmit, 12.2.1.2.6.6.1
 * CPPI port receive; sheet 69 PN/P0 PRI_CIR_REG_j, PRI_EIR_REG_j): the
 * rate is CPPI_ICLK MHz x (CIR + EIR) / 32768 Mbit/s with 20 bytes of
 * gap and preamble per frame. Port 1 priority 0 at CIR 82 + EIR 82
 * (200 x 164 / 32768 = 1.0 Mbit/s): three 60-byte host frames (64 with
 * the FCS, 672 bits with gap and preamble: 672 us each) leave port 1 at
 * 0, 672 and 1344 us, all three taken by the host port at once. Then the
 * host port's thread 0 at CIR 164: the host port takes them at that rate
 * (the rest wait in the UDMAP), and they leave port 1 as taken.
 */
static void test_rate(void)
{
    H h;
    uint8_t f[128];
    uint32_t good;

    g_assert_true(h_up(&h, 4));
    wr(&h, CPSW1 + P1 + 0x140, 82);             /* PRI_CIR_REG_0 */
    wr(&h, CPSW1 + P1 + 0x160, 82);             /* PRI_EIR_REG_0 */
    good = rd(&h, CPSW1 + STATS(0) + ST_RXGOOD);
    bcast(f, 0x88b5, 60);
    for (int i = 0; i < 3; i++) {
        host_queue(&h, f, 60, 1);
    }
    wr(&h, RING_RT(TXCH) + RT_DB, 3);
    qtest_clock_step(h.qts, 300000);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(0) + ST_RXGOOD), ==, good + 3);
    g_assert_cmpint(sock_count(&h), ==, 1);
    qtest_clock_step(h.qts, 500000);            /* 800 us */
    g_assert_cmpint(sock_count(&h), ==, 1);
    qtest_clock_step(h.qts, 700000);            /* 1500 us */
    g_assert_cmpint(sock_count(&h), ==, 1);
    qtest_clock_step(h.qts, 1000000);
    g_assert_cmpint(sock_count(&h), ==, 0);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_TX_PRI(0)), ==, 3);

    /* the host port's thread 0 instead */
    wr(&h, CPSW1 + P1 + 0x140, 0);
    wr(&h, CPSW1 + P0 + 0x140, 164);            /* P0 PRI_CIR_REG_0 */
    for (int i = 0; i < 3; i++) {
        host_queue(&h, f, 60, 1);
    }
    wr(&h, RING_RT(TXCH) + RT_DB, 3);
    qtest_clock_step(h.qts, 300000);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(0) + ST_RXGOOD), ==, good + 4);
    g_assert_cmpint(sock_count(&h), ==, 1);
    qtest_clock_step(h.qts, 500000);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(0) + ST_RXGOOD), ==, good + 5);
    g_assert_cmpint(sock_count(&h), ==, 1);
    qtest_clock_step(h.qts, 700000);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(0) + ST_RXGOOD), ==, good + 6);
    g_assert_cmpint(sock_count(&h), ==, 1);
    h_end(&h);
}

/*
 * IEEE 802.3x receive flow control (TRM 12.2.1.2.6.13.1, .13.1.2; sheet 69
 * MAC_CONTROL RX_FLOW_EN, MAC_RX_PAUSETIMER, SA_H/SA_L, STAT TXPAUSEFRAMES
 * 12.2.1.2.6.18.8.4): with no free descriptor and the flows' RFLOW_RFA
 * RX_ERROR_HANDLING set (sheet 210: 1 re-tries the descriptor allocation;
 * 0, TI's reset and h_up()'s, drops the packet, so nothing waits) the
 * host port is a full destination, so a frame from port 1 (RX_FLOW_EN,
 * FULLDUPLEX) waits and the port sends a pause frame (01-80-C2-00-00-01
 * from its SA, 8808h, opcode 1, time FFFFh, 64 bytes); MAC_RX_PAUSETIMER
 * counts FF00h down in quanta of 512 ns (1 Gb/s), another pause goes when
 * it runs out (about 33.4 ms); once a descriptor comes and the frame has
 * gone, a pause with time 0. Without RX_FLOW_EN no pause frame.
 */
#define PN_SA_L         0x308
#define PN_SA_H         0x30c
#define PN_MAC_RX_PAUSETIMER 0x340
#define ST_TXPAUSE      0x40
#define MAC_RX_FLOW_EN  (1u << 3)
#define RFA_ERR_RETRY   (1u << 28)  /* RFLOW_RFA RX_ERROR_HANDLING */

static void expect_pause(H *h, uint16_t t)
{
    static const uint8_t da[6] = { 0x01, 0x80, 0xc2, 0x00, 0x00, 0x01 };
    static const uint8_t sa[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
    uint8_t b[2048];

    g_assert_cmpint(sock_recv(h, b, sizeof(b)), ==, 60);
    g_assert_cmpmem(b, 6, da, 6);
    g_assert_cmpmem(b + 6, 6, sa, 6);
    g_assert_cmphex(lduw_be_p(b + 12), ==, 0x8808);
    g_assert_cmphex(lduw_be_p(b + 14), ==, 0x0001);
    g_assert_cmphex(lduw_be_p(b + 16), ==, t);
}

static void test_rx_flow(void)
{
    H h;
    uint8_t f[128], b[2048];
    uint32_t t;

    g_assert_true(h_up(&h, 0));
    for (int fl = FLOW0 - 1; fl < FLOW0 + NFLOW; fl++) {
        wr(&h, RFLOW(fl < FLOW0 ? RXCH : fl) + RFA,
           RFA_PSINFO | RFA_ERR_RETRY | R_RX);
    }
    wr(&h, CPSW1 + P1 + PN_SA_H, 0x33221102);
    wr(&h, CPSW1 + P1 + PN_SA_L, 0x5544);
    wr(&h, CPSW1 + P1 + PN_MAC_CONTROL, MAC_UP | MAC_RX_FLOW_EN);
    sock_send(&h, f, bcast(f, 0x88b5, 60));
    expect_pause(&h, 0xffff);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_TXPAUSE), ==, 1);
    t = rd(&h, CPSW1 + P1 + PN_MAC_RX_PAUSETIMER);
    g_assert_cmphex(t, <, 0xff00);
    g_assert_cmphex(t, >, 0xe000);
    qtest_clock_step(h.qts, 1000000);
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_MAC_RX_PAUSETIMER), <, t);
    /* the count runs out: the request again */
    qtest_clock_step(h.qts, 33000000);
    expect_pause(&h, 0xffff);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_TXPAUSE), ==, 2);
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_MAC_RX_PAUSETIMER), >, 0xe000);

    /* a free descriptor: the frame goes, the request is withdrawn */
    fdq_give(&h, 0);
    for (int i = 0; i < 50 && !ring_occ(&h, R_RX); i++) {
        qtest_clock_step(h.qts, 100000);
    }
    g_assert_cmpuint(ring_occ(&h, R_RX), ==, 1);
    expect_pause(&h, 0);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_TXPAUSE), ==, 3);
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_MAC_RX_PAUSETIMER), ==, 0);

    /* RX_FLOW_EN clear: a frame waits, no pause frame */
    wr(&h, CPSW1 + P1 + PN_MAC_CONTROL, MAC_UP);
    sock_send(&h, f, bcast(f, 0x88b5, 60));
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), <, 0);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_TXPAUSE), ==, 3);
    h_end(&h);
}

/* ------------------------------------------------------------------ */
/*
 * The ALE, VLAN, checksum and priority behaviours of TRM 12.2.1.2.6 and
 * 12.2.1.2.8 between port 1 and the host.
 * Entry layouts of the 2G (TRM 12.2.1.2.6.1.9):
 * unicast SECURE 64, BLOCK 65, PORT_NUMBER 66, UNICAST_TYPE 63:62;
 * multicast SUPER 65, PORT_MASK 67:66, MCAST_FWD_STATE 63:62; VLAN
 * (Table 12-122) VLAN_MEMBER_LIST 1:0, UNREG_MCAST_FLOOD_INDEX 22:20,
 * FORCE_UNTAGGED_EGRESS 25:24, REG_MCAST_FLOOD_INDEX 46:44,
 * VLAN_FORCE_INGRESS_CHECK 65, NO_LEARN_MASK 67:66.
 */
/* ------------------------------------------------------------------ */

#define ALE_CTRL2       0x0c
#define   CTRL2_DROP_BADLEN     (1u << 23)
#define   CTRL2_NODROP_SRCMCST  (1u << 22)
#define   CTRL2_DEFNOFRAG       (1u << 21)
#define   CTRL2_DEFLMTNXTHDR    (1u << 20)
#define ALE_NXT_HDR     0x1c
#define ALE_UVLAN_MEMBER 0x90
#define   ALE_UVLAN_NO_LEARN    (1u << 13)
#define   ALE_HOST_UNI_FLOOD    (1u << 8)
#define   ALE_LEARN_NO_VLANID   (1u << 7)
#define   ALE_AUTH_MODE         (1u << 1)
#define   PORT_DISABLED         0
#define   PORT_BLOCKED          1
#define   PORT_LEARN            2
#define   PCTL_DROP_UNTAGGED    (1u << 2)
#define   PCTL_VID_INGRESS      (1u << 3)
#define   PCTL_NO_LEARN         (1u << 4)
#define   PCTL_NO_SA_UPDATE     (1u << 5)
#define   PN_DSCP_IPV6_EN       (1u << 2)
#define   P0_RX_CHECKSUM_EN     (1u << 0)
#define   P0_RX_REMAP_DSCP_V6   (1u << 18)
#define ST_PORTMASK_DROP 0x88
#define ST_VID_INGRESS  0x94
#define ST_DA_EQ_SA     0x98
#define ST_BLOCK        0x9c
#define ST_SECURE       0xa0
#define ST_AUTH         0xa4
#define ST_MULT_SA      0xcc
#define ST_LEN_ERR      0xd4
#define ST_NXT_HDR      0xd8
#define ST_FRAG         0xdc

static const uint8_t BCAST[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

static uint32_t st(H *h, int port, uint32_t off)
{
    return rd(h, CPSW1 + STATS(port) + off);
}

static void ale_put(H *h, int idx, const uint32_t w[3])
{
    wr(h, CPSW1 + ALE + ALE_TBLW0, w[0]);
    wr(h, CPSW1 + ALE + ALE_TBLW1, w[1]);
    wr(h, CPSW1 + ALE + ALE_TBLW2, w[2]);
    wr(h, CPSW1 + ALE + ALE_TBLCTL, TBLCTL_WRITE | idx);
}

static void ale_get(H *h, int idx, uint32_t w[3])
{
    wr(h, CPSW1 + ALE + ALE_TBLCTL, idx);
    w[0] = rd(h, CPSW1 + ALE + ALE_TBLW0);
    w[1] = rd(h, CPSW1 + ALE + ALE_TBLW1);
    w[2] = rd(h, CPSW1 + ALE + ALE_TBLW2);
}

/* Unicast entry (VID > 0: VLAN/unicast); UNICAST_TYPE 1 when ageable */
static void ale_ucast(H *h, int idx, const uint8_t *m, int vid, int port,
                      bool block, bool secure, bool ageable)
{
    uint32_t w[3];

    w[0] = ldl_be_p(m + 2);
    w[1] = lduw_be_p(m) | ((uint32_t)(vid > 0 ? vid : 0) << 16) |
           ((vid > 0 ? 3u : 1u) << 28) | ((uint32_t)ageable << 30);
    w[2] = (secure ? 1 : 0) | (block ? 2 : 0) | ((uint32_t)port << 2);
    ale_put(h, idx, w);
}

static void ale_mcast(H *h, int idx, const uint8_t *m, unsigned mask,
                      bool super, unsigned fwd_state)
{
    uint32_t w[3];

    w[0] = ldl_be_p(m + 2);
    w[1] = lduw_be_p(m) | (1u << 28) | (fwd_state << 30);
    w[2] = (super ? 2 : 0) | (mask << 2);
    ale_put(h, idx, w);
}

static void ale_vlan(H *h, int idx, unsigned vid, unsigned members,
                     unsigned untag, unsigned unreg_idx, unsigned reg_idx,
                     bool force_ingress, unsigned no_learn)
{
    uint32_t w[3];

    w[0] = members | (unreg_idx << 20) | (untag << 24);
    w[1] = (reg_idx << 12) | (vid << 16) | (2u << 28);
    w[2] = (force_ingress ? 2 : 0) | (no_learn << 2);
    ale_put(h, idx, w);
}

/* The index of the address entry for @m, -1 when none; its words in @w */
static int ale_find(H *h, const uint8_t *m, uint32_t w[3])
{
    for (int i = 0; i < 64; i++) {
        unsigned t;

        ale_get(h, i, w);
        t = (w[1] >> 28) & 3;
        if ((t == 1 || t == 3) && w[0] == ldl_be_p(m + 2) &&
            (w[1] & 0xffff) == lduw_be_p(m)) {
            return i;
        }
    }
    return -1;
}

static void addr(uint8_t *m, uint8_t a, uint8_t b)
{
    m[0] = a; m[1] = 0x11; m[2] = 0x22; m[3] = 0x33; m[4] = 0x44; m[5] = b;
}

/* A frame @da <- @sa, tagged 8100h @pcp/@vid when @vid >= 0, zeros */
static size_t eth(uint8_t *f, const uint8_t *da, const uint8_t *sa, int vid,
                  unsigned pcp, uint16_t type, size_t len)
{
    size_t o = 12;

    memset(f, 0, len);
    memcpy(f, da, 6);
    memcpy(f + 6, sa, 6);
    if (vid >= 0) {
        stw_be_p(f + 12, 0x8100);
        stw_be_p(f + 14, (pcp << 13) | vid);
        o = 16;
    }
    stw_be_p(f + o, type);
    return len;
}

/* An untagged IPv4 frame of protocol @proto, flags/fragment word @fo */
static size_t ip4(uint8_t *f, const uint8_t *da, const uint8_t *sa,
                  unsigned proto, uint16_t fo, size_t len)
{
    eth(f, da, sa, -1, 0, 0x0800, len);
    f[14] = 0x45;
    stw_be_p(f + 16, len - 14);
    stw_be_p(f + 20, fo);
    f[22] = 64;
    f[23] = proto;
    stl_be_p(f + 26, 0x0a000001);
    stl_be_p(f + 30, 0x0a000002);
    return len;
}

static uint32_t csum_add(uint32_t s, const uint8_t *p, size_t n)
{
    for (size_t i = 0; i + 1 < n; i += 2) {
        s += lduw_be_p(p + i);
    }
    if (n & 1) {
        s += p[n - 1] << 8;
    }
    return s;
}

static uint16_t csum_fold(uint32_t s)
{
    while (s >> 16) {
        s = (s & 0xffff) + (s >> 16);
    }
    return s;
}

/*
 * IPv4/UDP: Ethernet 14, IPv4 20 (header checksum set), UDP 8, @plen
 * payload bytes; @pseudo_only leaves the folded pseudo-header sum in the
 * UDP checksum field (what a host puts there for the offload).
 */
static size_t udp4(uint8_t *f, const uint8_t *da, const uint8_t *sa,
                   size_t plen, bool pseudo_only)
{
    size_t ulen = 8 + plen, len = 14 + 20 + ulen;
    uint8_t *ip = f + 14, *u = f + 34;
    uint32_t s;

    eth(f, da, sa, -1, 0, 0x0800, len);
    ip[0] = 0x45;
    stw_be_p(ip + 2, 20 + ulen);
    stw_be_p(ip + 4, 0x1234);
    ip[8] = 64;
    ip[9] = 17;
    stl_be_p(ip + 12, 0xc0a80001);
    stl_be_p(ip + 16, 0xc0a80002);
    stw_be_p(ip + 10, ~csum_fold(csum_add(0, ip, 20)) & 0xffff);
    stw_be_p(u, 1000);
    stw_be_p(u + 2, 2000);
    stw_be_p(u + 4, ulen);
    for (size_t i = 0; i < plen; i++) {
        u[8 + i] = 0x30 + i;
    }
    s = csum_add(0, ip + 12, 8) + 17 + ulen;
    if (pseudo_only) {
        stw_be_p(u + 6, csum_fold(s));
    } else {
        uint16_t c = ~csum_fold(csum_add(s, u, ulen)) & 0xffff;

        stw_be_p(u + 6, c ? c : 0xffff);
    }
    return len;
}

static bool udp4_ok(const uint8_t *f)
{
    const uint8_t *ip = f + 14, *u = f + 34;
    size_t ulen = lduw_be_p(u + 4);
    uint32_t s = csum_add(0, ip + 12, 8) + 17 + ulen;

    return csum_fold(csum_add(s, u, ulen)) == 0xffff;
}

/* IPv6/UDP with a correct checksum, traffic class @tc */
static size_t udp6(uint8_t *f, const uint8_t *da, const uint8_t *sa,
                   size_t plen, unsigned tc)
{
    size_t ulen = 8 + plen, len = 14 + 40 + ulen;
    uint8_t *ip = f + 14, *u = f + 54;
    uint32_t s;

    eth(f, da, sa, -1, 0, 0x86dd, len);
    ip[0] = 0x60 | (tc >> 4);
    ip[1] = (tc & 0xf) << 4;
    stw_be_p(ip + 4, ulen);
    ip[6] = 17;
    ip[7] = 64;
    ip[8] = 0xfe; ip[9] = 0x80; ip[23] = 1;
    ip[24] = 0xfe; ip[25] = 0x80; ip[39] = 2;
    stw_be_p(u, 1000);
    stw_be_p(u + 2, 2000);
    stw_be_p(u + 4, ulen);
    for (size_t i = 0; i < plen; i++) {
        u[8 + i] = 0x50 + i;
    }
    s = csum_add(0, ip + 8, 32) + 17 + ulen;
    stw_be_p(u + 6, ~csum_fold(csum_add(s, u, ulen)) & 0xffff);
    return len;
}

/* A packet the host received: PD word 0, flow, PS words, the data */
typedef struct Rx {
    uint32_t w0;
    int flow;
    int nps;
    uint32_t ps[4];
    uint32_t len;
    uint8_t data[RXBUFLEN];
} Rx;

static bool host_rx(H *h, Rx *rx)
{
    uint64_t d, b;

    for (int i = 0; i < 50 && !ring_occ(h, R_RX); i++) {
        qtest_clock_step(h->qts, 100000);
    }
    if (!ring_occ(h, R_RX)) {
        return false;
    }
    d = ring_pop(h, R_RX, &h->rxi) & 0xffffffffffffULL;
    memset(rx, 0, sizeof(*rx));
    rx->w0 = qtest_readl(h->qts, d);
    rx->flow = qtest_readl(h->qts, d + 4) & 0x3fff;
    rx->nps = MIN((rx->w0 >> 22) & 0x3f, 4);
    for (int k = 0; k < rx->nps; k++) {
        /* TRM 10.1.2.2.1: the PS words follow the (optional) EPIB */
        rx->ps[k] = qtest_readl(h->qts, d + 48 +
                                ((rx->w0 >> 29) & 1 ? 16 : 0) + 4 * k);
    }
    rx->len = rx->w0 & 0x3fffff;
    b = qtest_readl(h->qts, d + 24) |
        ((uint64_t)(qtest_readl(h->qts, d + 28) & 0xffff) << 32);
    qtest_memread(h->qts, b, rx->data, MIN(rx->len, RXBUFLEN));
    g_assert_cmphex(d, >=, RXDESC(0));
    fdq_give(h, (d - RXDESC(0)) / 0x100);
    return true;
}

static void host_send_ps(H *h, const uint8_t *f, size_t len, int to_port,
                         const uint32_t *ps)
{
    host_queue_ps(h, f, len, to_port, ps);
    wr(h, RING_RT(TXCH) + RT_DB, 1);
    run(h, 20);
}

/*
 * (TRM 12.2.1.2.6.1.5, sheet 69 ALE_CTRL2, ALE_NXT_HDR) and
 * row 78 (12.2.1.2.6.18.1.19): frames from port 1 for the host's address
 * are dropped, each counted in port 1's own ALE statistic, for a source
 * address with bit 40 set (unless NODROP_SRCMCST), an IEEE 802.3 length
 * the frame does not contain (DROP_BADLEN), an IPv4 fragment where no
 * VLAN entry applies (DEFNOFRAG), an IP protocol not among ALE_NXT_HDR's
 * four (DEFLMTNXTHDR), a source address secured to another port, and a
 * blocked source or destination address.
 */
static void test_security(void)
{
    H h;
    uint8_t f[128], hm[6], sa[6], x[6], y[6];

    g_assert_true(h_up(&h, 8));
    addr(hm, 0x02, 0x60);
    addr(sa, 0x02, 0x61);
    addr(x, 0x02, 0x62);
    addr(y, 0x02, 0x63);
    ale_ucast(&h, 63, hm, 0, 0, false, false, false);
    sock_send(&h, f, eth(f, hm, sa, -1, 0, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);

    /* a source address with the group bit (bit 40) set */
    sa[0] = 0x03;
    sock_send(&h, f, eth(f, hm, sa, -1, 0, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, -1);
    g_assert_cmpuint(st(&h, 1, ST_MULT_SA), ==, 1);
    wr(&h, CPSW1 + ALE + ALE_CTRL2, CTRL2_NODROP_SRCMCST);
    sock_send(&h, f, 60);
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    sa[0] = 0x02;

    /* the IEEE 802.3 length check: length 100 in a 60-byte frame */
    wr(&h, CPSW1 + ALE + ALE_CTRL2, 0);
    sock_send(&h, f, eth(f, hm, sa, -1, 0, 100, 60));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    wr(&h, CPSW1 + ALE + ALE_CTRL2, CTRL2_DROP_BADLEN);
    sock_send(&h, f, 60);
    g_assert_cmpint(host_flow(&h), ==, -1);
    g_assert_cmpuint(st(&h, 1, ST_LEN_ERR), ==, 1);
    sock_send(&h, f, eth(f, hm, sa, -1, 0, 40, 60));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);

    /* IPv4 fragments (MF, or a fragment offset) with DEFNOFRAG */
    wr(&h, CPSW1 + ALE + ALE_CTRL2, CTRL2_DEFNOFRAG);
    sock_send(&h, f, ip4(f, hm, sa, 17, 0x4000, 64));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    sock_send(&h, f, ip4(f, hm, sa, 17, 0x2000, 64));
    g_assert_cmpint(host_flow(&h), ==, -1);
    sock_send(&h, f, ip4(f, hm, sa, 17, 0x0010, 64));
    g_assert_cmpint(host_flow(&h), ==, -1);
    g_assert_cmpuint(st(&h, 1, ST_FRAG), ==, 2);

    /* the IP protocols allowed: ALE_NXT_HDR with DEFLMTNXTHDR */
    wr(&h, CPSW1 + ALE + ALE_CTRL2, CTRL2_DEFLMTNXTHDR);
    wr(&h, CPSW1 + ALE + ALE_NXT_HDR, 6);
    sock_send(&h, f, ip4(f, hm, sa, 6, 0, 64));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    sock_send(&h, f, ip4(f, hm, sa, 17, 0, 64));
    g_assert_cmpint(host_flow(&h), ==, -1);
    g_assert_cmpuint(st(&h, 1, ST_NXT_HDR), ==, 1);
    wr(&h, CPSW1 + ALE + ALE_NXT_HDR, (17u << 8) | 6);
    sock_send(&h, f, 64);
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    wr(&h, CPSW1 + ALE + ALE_CTRL2, 0);

    /* a source address secured to port 0 arriving on port 1 */
    ale_ucast(&h, 62, x, 0, 0, false, true, false);
    sock_send(&h, f, eth(f, hm, x, -1, 0, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, -1);
    g_assert_cmpuint(st(&h, 1, ST_SECURE), ==, 1);

    /* a blocked source address; a blocked destination address */
    ale_ucast(&h, 62, x, 0, 1, true, false, false);
    sock_send(&h, f, 60);
    g_assert_cmpint(host_flow(&h), ==, -1);
    ale_ucast(&h, 61, y, 0, 0, true, false, false);
    sock_send(&h, f, eth(f, y, sa, -1, 0, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, -1);
    g_assert_cmpuint(st(&h, 1, ST_BLOCK), ==, 2);
    h_end(&h);
}

/*
 * TRM 12.2.1.2.6.1.8: supervisory packets, to a multicast
 * entry with SUPER or a unicast entry with BLOCK and SECURE, reach the
 * host from a port in the blocking state, where an ordinary multicast is
 * dropped; in VLAN-aware mode they skip the VLAN ingress check that
 * drops the ordinary multicast (counted in ALE_VID_INGRESS_DROP).
 */
static void test_supervisory(void)
{
    H h;
    uint8_t f[128], hs[6], a1[6];
    const uint8_t m1[6] = { 0x01, 0x80, 0xc2, 0, 0, 0 };
    const uint8_t m2[6] = { 0x01, 0x80, 0xc2, 0, 0, 0x22 };

    g_assert_true(h_up(&h, 8));
    addr(hs, 0x02, 0x60);
    addr(a1, 0x02, 0x61);
    ale_mcast(&h, 63, m1, 0x1, true, 1);
    ale_mcast(&h, 62, m2, 0x1, false, 3);
    ale_ucast(&h, 61, hs, 0, 0, true, true, false);
    wr(&h, CPSW1 + ALE + ALE_PORTCTL(1), PORT_BLOCKED);
    sock_send(&h, f, eth(f, m2, a1, -1, 0, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, -1);
    sock_send(&h, f, eth(f, m1, a1, -1, 0, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    sock_send(&h, f, eth(f, hs, a1, -1, 0, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);

    /* VLAN aware; port 1 not a member of VLAN 100, its ingress check on */
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE | ALE_VLAN_AWARE);
    ale_vlan(&h, 60, 100, 0x1, 0, 0, 0, false, 0);
    wr(&h, CPSW1 + ALE + ALE_PORTCTL(1), PORT_FWD | PCTL_VID_INGRESS);
    sock_send(&h, f, eth(f, m2, a1, 100, 0, 0x88b5, 64));
    g_assert_cmpint(host_flow(&h), ==, -1);
    g_assert_cmpuint(st(&h, 1, ST_VID_INGRESS), ==, 1);
    sock_send(&h, f, eth(f, m1, a1, 100, 0, 0x88b5, 64));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    sock_send(&h, f, eth(f, hs, a1, 100, 0, 0x88b5, 64));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    h_end(&h);
}

/*
 * TRM 12.2.1.2.6.1.9.7 Table 12-122: the 2G's VLAN entry.
 * VLAN_FORCE_INGRESS_CHECK drops a frame from a port not in
 * VLAN_MEMBER_LIST; the member list decides whether the host gets the
 * VLAN's broadcast; NO_LEARN_MASK stops learning from its ports;
 * REG_MCAST_FLOOD_INDEX picks the ALE_MSK_MUX mask of a registered
 * multicast; FORCE_UNTAGGED_EGRESS takes the tag off on port 1.
 */
static void test_vlan_entry(void)
{
    H h;
    uint8_t f[128], b[2048], a[6], hm[6];
    const uint8_t m[6] = { 0x01, 0x00, 0x5e, 0, 0, 1 };
    uint32_t w[3];
    int n;

    g_assert_true(h_up(&h, 8));
    addr(hm, 0x02, 0x60);
    /* VLAN aware egress is CPSW_CONTROL's (12.2.1.2.6.1.13), as Linux */
    wr(&h, CPSW1 + NU + NU_CONTROL,
       NU_P0_ENABLE | NU_P0_RX_PAD | NU_P0_TX_CRC_REMOVE | NU_VLAN_AWARE);
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE | ALE_VLAN_AWARE);

    /* VLAN_FORCE_INGRESS_CHECK; port 1 not a member */
    addr(a, 0x02, 0x61);
    ale_vlan(&h, 63, 100, 0x1, 0, 0, 0, true, 0);
    sock_send(&h, f, eth(f, BCAST, a, 100, 0, 0x88b5, 64));
    g_assert_cmpint(host_flow(&h), ==, -1);
    g_assert_cmpuint(st(&h, 1, ST_VID_INGRESS), ==, 1);
    g_assert_cmpint(ale_find(&h, a, w), <, 0);
    ale_vlan(&h, 63, 100, 0x1, 0, 0, 0, false, 0);
    sock_send(&h, f, 64);
    g_assert_cmpint(host_flow(&h), ==, FLOW0);

    /* the member list without the host */
    ale_vlan(&h, 63, 100, 0x2, 0, 0, 0, false, 0);
    sock_send(&h, f, 64);
    g_assert_cmpint(host_flow(&h), ==, -1);

    /* NO_LEARN_MASK: port 1's bit (67), then port 0's only (66) */
    addr(a, 0x02, 0x62);
    ale_vlan(&h, 63, 100, 0x3, 0, 0, 0, false, 0x2);
    sock_send(&h, f, eth(f, BCAST, a, 100, 0, 0x88b5, 64));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    g_assert_cmpint(ale_find(&h, a, w), <, 0);
    ale_vlan(&h, 63, 100, 0x3, 0, 0, 0, false, 0x1);
    sock_send(&h, f, 64);
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    g_assert_cmpint(ale_find(&h, a, w), >=, 0);
    g_assert_cmphex((w[1] >> 28) & 3, ==, 3);
    g_assert_cmpuint((w[1] >> 16) & 0xfff, ==, 100);
    g_assert_cmpuint((w[2] >> 2) & 1, ==, 1);

    /* REG_MCAST_FLOOD_INDEX 2: MSK_MUX2 masks a registered multicast */
    ale_vlan(&h, 63, 100, 0x3, 0, 0, 2, false, 0);
    ale_mcast(&h, 62, m, 0x1, false, 3);
    wr(&h, CPSW1 + ALE + ALE_MSK_MUX(2), 0);
    sock_send(&h, f, eth(f, m, a, 100, 0, 0x88b5, 64));
    g_assert_cmpint(host_flow(&h), ==, -1);
    wr(&h, CPSW1 + ALE + ALE_MSK_MUX(2), 0x1);
    sock_send(&h, f, 64);
    g_assert_cmpint(host_flow(&h), ==, FLOW0);

    /* FORCE_UNTAGGED_EGRESS: host frames in VLAN 100 to port 1 */
    ale_vlan(&h, 63, 100, 0x3, 0x2, 0, 0, false, 0);
    host_send(&h, f, eth(f, BCAST, hm, 100, 0, 0x88b5, 64), 0);
    n = sock_recv(&h, b, sizeof(b));
    g_assert_cmpint(n, ==, 60);
    g_assert_cmphex(lduw_be_p(b + 12), ==, 0x88b5);
    ale_vlan(&h, 63, 100, 0x3, 0, 0, 0, false, 0);
    host_send(&h, f, 64, 0);
    n = sock_recv(&h, b, sizeof(b));
    g_assert_cmpint(n, ==, 64);
    g_assert_cmphex(lduw_be_p(b + 12), ==, 0x8100);
    g_assert_cmphex(lduw_be_p(b + 14) & 0xfff, ==, 100);
    h_end(&h);
}

/*
 * TRM 12.2.1.2.6.4.1: VLAN-aware egress on port 1 of host
 * frames looked up by the ALE: an untagged frame gets a tag of P0
 * PORT_VLAN's VID and its header priority; a priority-tagged one (VID 0,
 * EN_VID0_MODE clear) the VID and the priority replaced; a VLAN-tagged
 * one the priority replaced by the header priority (P0 RX_PRI_MAP of its
 * PCP). With ALE_CONTROL ENABLE_VID0_MODE set a VID-0 frame is a VLAN
 * tagged one (12.2.1.2.6.4.1.2 note, 12.2.1.2.6.4.1.3): looked up in VLAN
 * 0, it leaves with VID 0 kept and only its priority replaced. In
 * VLAN-unaware mode (12.2.1.2.6.1.14) frames leave unchanged.
 */
static void test_vlan_egress(void)
{
    H h;
    uint8_t f[128], b[2048], hm[6];
    size_t len;

    g_assert_true(h_up(&h, 8));
    addr(hm, 0x02, 0x60);
    /* VLAN aware egress is CPSW_CONTROL's (12.2.1.2.6.1.13), as Linux */
    wr(&h, CPSW1 + NU + NU_CONTROL,
       NU_P0_ENABLE | NU_P0_RX_PAD | NU_P0_TX_CRC_REMOVE | NU_VLAN_AWARE);
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE | ALE_VLAN_AWARE);
    ale_vlan(&h, 63, 100, 0x3, 0, 0, 0, false, 0);
    wr(&h, CPSW1 + P0 + PN_PORT_VLAN, (3u << 13) | 100);

    host_send(&h, f, eth(f, BCAST, hm, -1, 0, 0x88b5, 60), 0);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 64);
    g_assert_cmphex(lduw_be_p(b + 12), ==, 0x8100);
    g_assert_cmphex(lduw_be_p(b + 14), ==, (3u << 13) | 100);
    g_assert_cmphex(lduw_be_p(b + 16), ==, 0x88b5);

    host_send(&h, f, eth(f, BCAST, hm, 0, 5, 0x88b5, 64), 0);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 64);
    g_assert_cmphex(lduw_be_p(b + 14), ==, (5u << 13) | 100);

    wr(&h, CPSW1 + P0 + PN_RX_PRI_MAP, pmap(0x76543210, 2, 6));
    host_send(&h, f, eth(f, BCAST, hm, 100, 2, 0x88b5, 64), 0);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 64);
    g_assert_cmphex(lduw_be_p(b + 14), ==, (6u << 13) | 100);

    /* ENABLE_VID0_MODE: VID 0 is a VLAN of its own, only PRI replaced */
    ale_vlan(&h, 62, 0, 0x3, 0, 0, 0, false, 0);
    wr(&h, CPSW1 + ALE + ALE_CONTROL,
       ALE_ENABLE | ALE_VLAN_AWARE | ALE_EN_VID0_MODE);
    host_send(&h, f, eth(f, BCAST, hm, 0, 2, 0x88b5, 64), 0);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 64);
    g_assert_cmphex(lduw_be_p(b + 12), ==, 0x8100);
    g_assert_cmphex(lduw_be_p(b + 14), ==, (6u << 13) | 0);
    g_assert_cmphex(lduw_be_p(b + 16), ==, 0x88b5);
    /* with it clear again the same frame takes PORT_VLAN's VID 100 */
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE | ALE_VLAN_AWARE);
    host_send(&h, f, eth(f, BCAST, hm, 0, 2, 0x88b5, 64), 0);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 64);
    g_assert_cmphex(lduw_be_p(b + 14), ==, (6u << 13) | 100);
    ale_vlan(&h, 62, 0, 0, 0, 0, 0, false, 0);

    /* VLAN unaware: the tagged frame and an untagged one unchanged */
    wr(&h, CPSW1 + NU + NU_CONTROL, NU_P0_ENABLE | NU_P0_RX_PAD |
        NU_P0_TX_CRC_REMOVE);
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE);
    len = eth(f, BCAST, hm, 100, 2, 0x88b5, 64);
    host_send(&h, f, len, 0);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 64);
    g_assert_cmpint(memcmp(b, f, len), ==, 0);
    len = eth(f, BCAST, hm, -1, 0, 0x88b5, 60);
    host_send(&h, f, len, 0);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 60);
    g_assert_cmpint(memcmp(b, f, len), ==, 0);
    h_end(&h);
}

/*
 * TRM 12.2.1.2.8.3.1, Figure 12-89: the checksum status
 * the host gets in PS word 2: IPv4 UDP good (IPV4_VALID, CHECKSUM_ADD
 * FFFFh), bad (CHECKSUM_ERROR), with checksum 0 (none: no error), a
 * fragment (FRAGMENT, no error); IPv6 UDP good (IPV6_VALID).
 * Row 101 (12.2.1.2.8.4, Figure 12-94): with P0 RX_CHECKSUM_EN the
 * checksum of control word 2's byte range is inserted in a host frame,
 * also when the frame gains a VLAN tag on egress; without it the frame
 * leaves unchanged.
 */
static void test_csum(void)
{
    H h;
    uint8_t f[128], b[2048], c[2048], hm[6], sa[6];
    uint32_t ps[4] = { 0 };
    size_t len;
    Rx rx;
    int n;

    g_assert_true(h_up(&h, 8));
    addr(hm, 0x02, 0x60);
    addr(sa, 0x02, 0x61);
    len = udp4(f, BCAST, sa, 26, false);
    g_assert_true(udp4_ok(f));
    sock_send(&h, f, len);
    g_assert_true(host_rx(&h, &rx));
    g_assert_cmpint(rx.nps, >=, 3);
    g_assert_cmphex(rx.ps[2] & 0x1fffff, ==, (1u << 20) | 0xffff);
    f[len - 1] ^= 0x5a;
    sock_send(&h, f, len);
    g_assert_true(host_rx(&h, &rx));
    g_assert_cmphex(rx.ps[2] & 0x1f0000, ==, (1u << 20) | (1u << 16));
    stw_be_p(f + 40, 0);
    sock_send(&h, f, len);
    g_assert_true(host_rx(&h, &rx));
    g_assert_cmphex(rx.ps[2] & 0x1fffff, ==, (1u << 20) | 0xffff);
    len = udp4(f, BCAST, sa, 26, false);
    stw_be_p(f + 20, 0x2000);
    sock_send(&h, f, len);
    g_assert_true(host_rx(&h, &rx));
    g_assert_cmphex(rx.ps[2] & 0x1f0000, ==, (1u << 20) | (1u << 17));
    len = udp6(f, BCAST, sa, 26, 0);
    sock_send(&h, f, len);
    g_assert_true(host_rx(&h, &rx));
    g_assert_cmphex(rx.ps[2] & 0x1fffff, ==, (1u << 19) | 0xffff);

    /* insertion: result at byte 41, from byte 35 (the UDP header) */
    len = udp4(f, sa, hm, 26, true);
    ps[2] = (41u << 24) | (35u << 16) | (len - 34);
    wr(&h, CPSW1 + P0 + PN_CONTROL, P0_RX_CHECKSUM_EN);
    host_send_ps(&h, f, len, 1, ps);
    n = sock_recv(&h, b, sizeof(b));
    g_assert_cmpint(n, ==, len);
    g_assert_true(udp4_ok(b));
    g_assert_cmpint(memcmp(b, f, 40), ==, 0);
    wr(&h, CPSW1 + P0 + PN_CONTROL, 0);
    host_send_ps(&h, f, len, 1, ps);
    n = sock_recv(&h, b, sizeof(b));
    g_assert_cmpint(n, ==, len);
    g_assert_cmpint(memcmp(b, f, len), ==, 0);

    /* VLAN aware, a tag inserted: the checksum still at its UDP field */
    wr(&h, CPSW1 + P0 + PN_CONTROL, P0_RX_CHECKSUM_EN);
    /* VLAN aware egress is CPSW_CONTROL's (12.2.1.2.6.1.13), as Linux */
    wr(&h, CPSW1 + NU + NU_CONTROL,
       NU_P0_ENABLE | NU_P0_RX_PAD | NU_P0_TX_CRC_REMOVE | NU_VLAN_AWARE);
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE | ALE_VLAN_AWARE);
    ale_vlan(&h, 63, 100, 0x3, 0, 0, 0, false, 0);
    wr(&h, CPSW1 + P0 + PN_PORT_VLAN, 100);
    host_send_ps(&h, f, len, 1, ps);
    n = sock_recv(&h, b, sizeof(b));
    g_assert_cmpint(n, ==, len + 4);
    g_assert_cmphex(lduw_be_p(b + 12), ==, 0x8100);
    memcpy(c, b, 12);
    memcpy(c + 12, b + 16, n - 16);
    g_assert_true(udp4_ok(c));
    h_end(&h);
}

/*
 * (TRM 12.2.1.2.6.1.12.1, .12.4,
 * 12.2.1.2.6.18.1.19): ingress from port 1 by its state (disabled and
 * blocking drop and learn nothing, learning drops and learns); PORTCTL
 * DROP_UNTAGGED drops untagged and priority-tagged frames; MAC
 * authorization mode drops (ALE_AUTH_DROP) and does not learn an unknown
 * source; DA = SA is dropped (ALE_DA_EQ_SA_DROP); NO_LEARN stops
 * learning, NO_SA_UPDATE keeps an address on its port, without it the
 * address moves and is touched; in an unknown VLAN UVLAN_NO_LEARN stops
 * learning, LEARN_NO_VLANID learns without the VID.
 */
static void test_ingress(void)
{
    H h;
    uint8_t f[128], hm[6], a[6];
    uint32_t w[3];

    g_assert_true(h_up(&h, 8));
    addr(hm, 0x02, 0x60);
    ale_ucast(&h, 63, hm, 0, 0, false, false, false);

    wr(&h, CPSW1 + ALE + ALE_PORTCTL(1), PORT_DISABLED);
    addr(a, 0x02, 0x70);
    sock_send(&h, f, eth(f, hm, a, -1, 0, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, -1);
    g_assert_cmpint(ale_find(&h, a, w), <, 0);
    wr(&h, CPSW1 + ALE + ALE_PORTCTL(1), PORT_BLOCKED);
    addr(a, 0x02, 0x71);
    sock_send(&h, f, eth(f, hm, a, -1, 0, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, -1);
    g_assert_cmpint(ale_find(&h, a, w), <, 0);
    wr(&h, CPSW1 + ALE + ALE_PORTCTL(1), PORT_LEARN);
    addr(a, 0x02, 0x72);
    sock_send(&h, f, eth(f, hm, a, -1, 0, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, -1);
    g_assert_cmpint(ale_find(&h, a, w), >=, 0);
    g_assert_cmpuint((w[2] >> 2) & 1, ==, 1);
    wr(&h, CPSW1 + ALE + ALE_PORTCTL(1), PORT_FWD);
    sock_send(&h, f, 60);
    g_assert_cmpint(host_flow(&h), ==, FLOW0);

    /* DROP_UNTAGGED */
    wr(&h, CPSW1 + ALE + ALE_PORTCTL(1), PORT_FWD | PCTL_DROP_UNTAGGED);
    sock_send(&h, f, eth(f, hm, a, -1, 0, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, -1);
    sock_send(&h, f, eth(f, hm, a, 0, 0, 0x88b5, 64));
    g_assert_cmpint(host_flow(&h), ==, -1);
    sock_send(&h, f, eth(f, hm, a, 5, 0, 0x88b5, 64));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    wr(&h, CPSW1 + ALE + ALE_PORTCTL(1), PORT_FWD);

    /* MAC authorization mode: 0x72 is known, 0x73 not */
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE | ALE_AUTH_MODE);
    sock_send(&h, f, eth(f, hm, a, -1, 0, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    addr(a, 0x02, 0x73);
    sock_send(&h, f, eth(f, hm, a, -1, 0, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, -1);
    g_assert_cmpuint(st(&h, 1, ST_AUTH), ==, 1);
    g_assert_cmpint(ale_find(&h, a, w), <, 0);
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE);

    /* DA = SA */
    addr(a, 0x02, 0x74);
    sock_send(&h, f, eth(f, a, a, -1, 0, 0x88b5, 60));
    g_assert_cmpuint(st(&h, 1, ST_DA_EQ_SA), ==, 1);

    /* NO_LEARN */
    wr(&h, CPSW1 + ALE + ALE_PORTCTL(1), PORT_FWD | PCTL_NO_LEARN);
    addr(a, 0x02, 0x75);
    sock_send(&h, f, eth(f, hm, a, -1, 0, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    g_assert_cmpint(ale_find(&h, a, w), <, 0);

    /* NO_SA_UPDATE: an ageable address of port 0 seen on port 1 */
    addr(a, 0x02, 0x76);
    ale_ucast(&h, 62, a, 0, 0, false, false, true);
    wr(&h, CPSW1 + ALE + ALE_PORTCTL(1), PORT_FWD | PCTL_NO_SA_UPDATE);
    sock_send(&h, f, eth(f, hm, a, -1, 0, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    g_assert_cmpint(ale_find(&h, a, w), ==, 62);
    g_assert_cmpuint((w[2] >> 2) & 1, ==, 0);
    wr(&h, CPSW1 + ALE + ALE_PORTCTL(1), PORT_FWD);
    sock_send(&h, f, 60);
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    g_assert_cmpint(ale_find(&h, a, w), ==, 62);
    g_assert_cmpuint((w[2] >> 2) & 1, ==, 1);
    g_assert_cmpuint(w[1] >> 30, ==, 3);

    /* an unknown VLAN (300): UVLAN_NO_LEARN, then LEARN_NO_VLANID */
    wr(&h, CPSW1 + ALE + ALE_UVLAN_MEMBER, 0x3);
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE | ALE_VLAN_AWARE |
       ALE_UVLAN_NO_LEARN);
    addr(a, 0x02, 0x77);
    sock_send(&h, f, eth(f, hm, a, 300, 0, 0x88b5, 64));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    g_assert_cmpint(ale_find(&h, a, w), <, 0);
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE | ALE_VLAN_AWARE);
    addr(a, 0x02, 0x78);
    sock_send(&h, f, eth(f, hm, a, 300, 0, 0x88b5, 64));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    g_assert_cmpint(ale_find(&h, a, w), >=, 0);
    g_assert_cmpuint((w[1] >> 28) & 3, ==, 3);
    g_assert_cmpuint((w[1] >> 16) & 0xfff, ==, 300);
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE | ALE_VLAN_AWARE |
       ALE_LEARN_NO_VLANID);
    addr(a, 0x02, 0x79);
    sock_send(&h, f, eth(f, hm, a, 300, 0, 0x88b5, 64));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    g_assert_cmpint(ale_find(&h, a, w), >=, 0);
    g_assert_cmpuint((w[1] >> 28) & 3, ==, 1);
    h_end(&h);
}

/*
 * TRM 12.2.1.2.6.1.12.2, .12.3: the lookup of frames
 * from port 1: a known unicast goes to its port; an unknown unicast not
 * to the host unless EN_HOST_UNI_FLOOD (else an empty mask, dropped and
 * counted in ALE_DROP / PORTMASK_DROP); a registered multicast to its
 * port mask, never back to the receive port; an unregistered one
 * flooded; in VLAN-aware mode a broadcast to the VLAN's members. Egress:
 * a host frame is not sent to a port in the blocking state, a
 * supervisory one is.
 */
static void test_lookup(void)
{
    H h;
    uint8_t f[128], b[2048], hm[6], a1[6], x[6];
    const uint8_t m[6] = { 0x01, 0x00, 0x5e, 0, 0, 1 };
    const uint8_t m2[6] = { 0x01, 0x00, 0x5e, 0, 0, 2 };

    g_assert_true(h_up(&h, 8));
    addr(hm, 0x02, 0x60);
    addr(a1, 0x02, 0x61);
    addr(x, 0x02, 0x62);
    ale_ucast(&h, 63, hm, 0, 0, false, false, false);
    sock_send(&h, f, eth(f, hm, a1, -1, 0, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);

    sock_send(&h, f, eth(f, x, a1, -1, 0, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, -1);
    g_assert_cmpuint(st(&h, 1, ST_ALE_DROP), ==, 1);
    g_assert_cmpuint(st(&h, 1, ST_PORTMASK_DROP), ==, 1);
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE | ALE_HOST_UNI_FLOOD);
    sock_send(&h, f, 60);
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE);

    ale_mcast(&h, 62, m, 0x1, false, 3);
    sock_send(&h, f, eth(f, m, a1, -1, 0, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    ale_mcast(&h, 62, m, 0x2, false, 3);
    sock_send(&h, f, 60);
    g_assert_cmpint(host_flow(&h), ==, -1);
    sock_send(&h, f, eth(f, m2, a1, -1, 0, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);

    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE | ALE_VLAN_AWARE);
    ale_vlan(&h, 61, 100, 0x3, 0, 0, 0, false, 0);
    sock_send(&h, f, eth(f, BCAST, a1, 100, 0, 0x88b5, 64));
    g_assert_cmpint(host_flow(&h), ==, FLOW0);
    ale_vlan(&h, 61, 100, 0x2, 0, 0, 0, false, 0);
    sock_send(&h, f, 64);
    g_assert_cmpint(host_flow(&h), ==, -1);

    /* egress to a blocking port: only the supervisory frame */
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE);
    wr(&h, CPSW1 + ALE + ALE_PORTCTL(1), PORT_BLOCKED);
    host_send(&h, f, eth(f, BCAST, hm, -1, 0, 0x88b5, 60), 0);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), <, 0);
    ale_mcast(&h, 62, m, 0x2, true, 1);
    host_send(&h, f, eth(f, m, hm, -1, 0, 0x88b5, 60), 0);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 60);
    h_end(&h);
}

/*
 * TRM 12.2.1.2.6.3: an untagged IPv6 host frame takes the
 * CPPI thread (0) as its switch priority; with P0 DSCP_IPV6_EN and
 * RX_REMAP_DSCP_V6 its DSCP through P0's RX_DSCP_MAP instead, seen in
 * port 1's ENET_PN_TX_PRI counts.
 */
static void test_remap_v6(void)
{
    H h;
    uint8_t f[128], b[2048], hm[6], da[6];
    size_t len;

    g_assert_true(h_up(&h, 4));
    addr(hm, 0x02, 0x60);
    addr(da, 0x02, 0x61);
    len = udp6(f, da, hm, 26, 10 << 2);     /* DSCP 10 */
    wr(&h, CPSW1 + P0 + PN_RX_DSCP_MAP(1), 6u << 8);
    wr(&h, CPSW1 + P0 + PN_CONTROL, PN_DSCP_IPV6_EN);
    host_send(&h, f, len, 1);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, len);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_TX_PRI(0)), ==, 1);
    wr(&h, CPSW1 + P0 + PN_CONTROL, PN_DSCP_IPV6_EN | P0_RX_REMAP_DSCP_V6);
    host_send(&h, f, len, 1);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, len);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_TX_PRI(6)), ==, 1);
    h_end(&h);
}

/*
 * P0 FIFO_STATUS TX_PRI_ACTIVE (sheet 69, Port 0 FIFO Status): a frame
 * from port 1 that waits for the host port (no free descriptor, its
 * flow's RX_ERROR_HANDLING 1) shows its switch priority (P0 TX_PRI_MAP
 * of its header priority, TRM 12.2.1.2.6.2) until the host takes it;
 * the field is read-only.
 */
#define P0_FIFO_STATUS  0x050

/* The flow of the next packet on the receive ring, its descriptor kept */
static int host_flow_keep(H *h)
{
    uint64_t d;

    for (int i = 0; i < 50 && !ring_occ(h, R_RX); i++) {
        qtest_clock_step(h->qts, 100000);
    }
    if (!ring_occ(h, R_RX)) {
        return -1;
    }
    d = ring_pop(h, R_RX, &h->rxi) & 0xffffffffffffULL;
    return qtest_readl(h->qts, d + 4) & 0x3fff;
}

static void test_p0_fifo(void)
{
    H h;
    uint8_t f[128];

    g_assert_true(h_up(&h, 0));
    for (int fl = FLOW0 - 1; fl < FLOW0 + NFLOW; fl++) {
        wr(&h, RFLOW(fl < FLOW0 ? RXCH : fl) + RFA,
           RFA_PSINFO | RFA_ERR_RETRY | R_RX);
    }
    g_assert_cmphex(rd(&h, CPSW1 + P0 + P0_FIFO_STATUS), ==, 0);
    wr(&h, CPSW1 + P0 + P0_FIFO_STATUS, 0xffffffff);
    g_assert_cmphex(rd(&h, CPSW1 + P0 + P0_FIFO_STATUS), ==, 0);

    /* header priority 0 to switch priority 5 */
    wr(&h, CPSW1 + P0 + PN_TX_PRI_MAP, pmap(0x76543210, 0, 5));
    sock_send(&h, f, bcast(f, 0x88b5, 60));
    g_assert_cmphex(rd(&h, CPSW1 + P0 + P0_FIFO_STATUS), ==, 1u << 5);
    wr(&h, CPSW1 + P0 + P0_FIFO_STATUS, 0);
    g_assert_cmphex(rd(&h, CPSW1 + P0 + P0_FIFO_STATUS), ==, 1u << 5);
    fdq_give(&h, 0);
    g_assert_cmpint(host_flow_keep(&h), ==, FLOW0 + 5);
    g_assert_cmphex(rd(&h, CPSW1 + P0 + P0_FIFO_STATUS), ==, 0);

    /* PORT_PRI 3: header priority 3, switch priority 3 (reset map) */
    wr(&h, CPSW1 + P1 + PN_PORT_VLAN, 3u << 13);
    sock_send(&h, f, bcast(f, 0x88b5, 60));
    g_assert_cmphex(rd(&h, CPSW1 + P0 + P0_FIFO_STATUS), ==, 1u << 3);
    fdq_give(&h, 1);
    g_assert_cmpint(host_flow_keep(&h), ==, FLOW0 + 3);
    g_assert_cmphex(rd(&h, CPSW1 + P0 + P0_FIFO_STATUS), ==, 0);
    h_end(&h);
}

/*
 * CPSW_NU EST_TS_DOMAIN (TRM 12.2.1.2.6.8.6): host frames to port 1 with
 * EST on (fetch location 0 allows every priority for the whole cycle) and
 * PN EST_CONTROL EST_TS_EN push a CPTS host event (type 7) each: port 1,
 * MESSAGE_TYPE the switch priority (port 1's TX_PRI_MAP maps thread 0 to
 * 5), SEQUENCE_ID bits 15:12 the receive port 0 and 7:0 the count from
 * one, the domain the EST_TS_DOMAIN value at the time (8 bits, R/W).
 */
#define NU_EST_EN       (1u << 18)
#define NU_EST_TS_DOMAIN 0x054
#define PN_EST_PORT_EN  (1u << 17)
#define PN_EST_CONTROL  0x060
#define   EST_TS_EN             (1u << 2)
#define EST_FETCH(j)    (0x32000 + 4 * (j))     /* port 1's fetch RAM */
#define CPTS            0x3d000
#define CPTS_CONTROL    0x04
#define CPTS_INTSTAT_RAW 0x20
#define CPTS_EVENT_POP  0x30
#define CPTS_EVENT_1    0x38
#define CPTS_EVENT_2    0x3c

static void est_ts_expect(H *h, unsigned seq, unsigned dom)
{
    uint8_t f[128], b[2048];
    uint32_t e1;

    host_send(h, f, bcast(f, 0x88b5, 60), 1);
    /* not VLAN aware: the frame leaves as sent (TRM 12.2.1.2.6.4.1) */
    g_assert_cmpint(sock_recv(h, b, sizeof(b)), ==, 60);
    g_assert_cmphex(rd(h, CPSW1 + CPTS + CPTS_INTSTAT_RAW) & 1, ==, 1);
    e1 = rd(h, CPSW1 + CPTS + CPTS_EVENT_1);
    g_assert_cmphex(e1 >> 20 & 0xf, ==, 7);
    g_assert_cmphex(e1 >> 24 & 0x1f, ==, 1);
    g_assert_cmphex(e1 & 0xfffff, ==, (5u << 16) | (0u << 12) | seq);
    g_assert_cmphex(rd(h, CPSW1 + CPTS + CPTS_EVENT_2) & 0xff, ==, dom);
    wr(h, CPSW1 + CPTS + CPTS_EVENT_POP, 1);
    g_assert_cmphex(rd(h, CPSW1 + CPTS + CPTS_INTSTAT_RAW) & 1, ==, 0);
}

static void test_est_ts_domain(void)
{
    H h;

    g_assert_true(h_up(&h, 4));
    g_assert_cmphex(rd(&h, CPSW1 + NU + NU_EST_TS_DOMAIN), ==, 0);
    wr(&h, CPSW1 + NU + NU_EST_TS_DOMAIN, 0xffffffff);
    g_assert_cmphex(rd(&h, CPSW1 + NU + NU_EST_TS_DOMAIN), ==, 0xff);
    wr(&h, CPSW1 + NU + NU_EST_TS_DOMAIN, 0x5a);
    wr(&h, CPSW1 + CPTS + CPTS_CONTROL, 0x25);  /* CPTS_EN, 64-bit mode */
    wr(&h, CPSW1 + P1 + PN_TX_PRI_MAP, pmap(0x76543210, 0, 5));
    wr(&h, CPSW1 + EST_FETCH(0), 0xff);
    wr(&h, CPSW1 + P1 + PN_CONTROL, PN_EST_PORT_EN);
    wr(&h, CPSW1 + NU + NU_CONTROL,
       NU_P0_ENABLE | NU_P0_RX_PAD | NU_P0_TX_CRC_REMOVE | NU_EST_EN);
    wr(&h, CPSW1 + P1 + PN_EST_CONTROL, EST_TS_EN);
    est_ts_expect(&h, 1, 0x5a);
    est_ts_expect(&h, 2, 0x5a);
    wr(&h, CPSW1 + NU + NU_EST_TS_DOMAIN, 0xa5);
    est_ts_expect(&h, 3, 0xa5);
    wr(&h, CPSW1 + NU + NU_EST_TS_DOMAIN, 0);
    est_ts_expect(&h, 4, 0);
    h_end(&h);
}

/*
 * Long frames from the wire with MAC_CONTROL RX_CEF_EN (TRM SPRUJ52E
 * 12.2.1.2.6.10.10, TRM 12.2.1):
 * without it a frame above RX_MAXLEN (1518 at reset) is dropped and
 * counted oversized; with it the host gets RX_MAXLEN bytes, the frame's
 * FCS bytes at the end when RX_MAXLEN reaches into it (1519: three FCS
 * bytes, 1520: two, 1521: one, 1522: the last data byte), whatever
 * P0_TX_CRC_REMOVE; such a frame counts oversized, not good.
 * Such an error frame, and a MAC control frame RX_CMF_EN passes, is not
 * learned (12.2.1.2.6.1.1 "No ALE learning occurs on packets with errors
 * or mac control frames"): its unknown source address gets no ALE entry,
 * while a good frame from it does.
 */
#define MAC_RX_CEF_EN   (1u << 22)
#define MAC_RX_CMF_EN   (1u << 24)

static uint32_t eth_fcs(const uint8_t *b, size_t n)
{
    uint32_t c = 0xffffffff;

    for (size_t i = 0; i < n; i++) {
        c ^= b[i];
        for (int k = 0; k < 8; k++) {
            c = (c >> 1) ^ (0xedb88320u & -(c & 1));
        }
    }
    return ~c;
}

static void long_frame(uint8_t *f, size_t len, uint8_t seed)
{
    bcast(f, 0x88b5, len);
    for (size_t i = 14; i < len; i++) {
        f[i] = (uint8_t)(seed + i);
    }
}

static void rx_long_expect(H *h, size_t len, uint8_t seed)
{
    uint8_t f[RXBUFLEN];
    uint8_t want[RXBUFLEN + 4];
    g_autofree Rx *rx = g_new0(Rx, 1);

    long_frame(f, len, seed);
    memcpy(want, f, len);
    stl_le_p(want + len, eth_fcs(f, len));
    sock_send(h, f, len);
    g_assert_true(host_rx(h, rx));
    g_assert_cmpuint(rx->len, ==, 1518);
    g_assert_cmpmem(rx->data, 1518, want, 1518);
}

static void test_rx_cef_long(void)
{
    H h;
    uint8_t f[RXBUFLEN];
    static const uint8_t bc[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    uint8_t a[6];
    uint32_t w[3];
    g_autofree Rx *rx = g_new0(Rx, 1);

    g_assert_true(h_up(&h, 8));
    g_assert_cmpuint(rd(&h, CPSW1 + P1 + PN_RX_MAXLEN), ==, 1518);

    /* RX_CEF_EN clear: 1519 bytes on the wire is dropped */
    long_frame(f, 1515, 1);
    sock_send(&h, f, 1515);
    g_assert_false(host_rx(&h, rx));
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXOVERSIZED), ==, 1);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXGOOD), ==, 0);

    wr(&h, CPSW1 + P1 + PN_MAC_CONTROL, MAC_UP | MAC_RX_CEF_EN);
    /* 1518 is no long frame: whole, its FCS removed */
    long_frame(f, 1514, 2);
    sock_send(&h, f, 1514);
    g_assert_true(host_rx(&h, rx));
    g_assert_cmpuint(rx->len, ==, 1514);
    g_assert_cmpmem(rx->data, 1514, f, 1514);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXGOOD), ==, 1);

    rx_long_expect(&h, 1515, 3);        /* 1519: 3 FCS bytes at the end */
    rx_long_expect(&h, 1516, 4);        /* 1520: 2 */
    rx_long_expect(&h, 1517, 5);        /* 1521: 1 */
    rx_long_expect(&h, 1518, 6);        /* 1522: the last data byte */
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXOVERSIZED), ==, 5);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXGOOD), ==, 1);

    /* the same with P0_TX_CRC_REMOVE clear */
    wr(&h, CPSW1 + NU + NU_CONTROL, NU_P0_ENABLE | NU_P0_RX_PAD);
    rx_long_expect(&h, 1515, 7);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXOVERSIZED), ==, 6);

    /* a long frame from an unknown source: to the host, not learned */
    addr(a, 0x02, 0xa0);
    long_frame(f, 1515, 8);
    memcpy(f + 6, a, 6);
    sock_send(&h, f, 1515);
    g_assert_true(host_rx(&h, rx));
    g_assert_cmpuint(rx->len, ==, 1518);
    g_assert_cmpint(ale_find(&h, a, w), <, 0);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXOVERSIZED), ==, 7);
    /* a good frame from it is learned */
    sock_send(&h, f, eth(f, bc, a, -1, 0, 0x88b5, 60));
    g_assert_true(host_rx(&h, rx));
    g_assert_cmpint(ale_find(&h, a, w), >=, 0);

    /* a MAC control frame passed by RX_CMF_EN: to the host, not learned */
    wr(&h, CPSW1 + P1 + PN_MAC_CONTROL, MAC_UP | MAC_RX_CMF_EN);
    addr(a, 0x02, 0xa1);
    eth(f, bc, a, -1, 0, 0x8808, 60);
    stw_be_p(f + 14, 0x0002);           /* no pause opcode */
    sock_send(&h, f, 60);
    g_assert_true(host_rx(&h, rx));
    g_assert_cmpuint(lduw_be_p(rx->data + 12), ==, 0x8808);
    g_assert_cmpint(ale_find(&h, a, w), <, 0);
    h_end(&h);
}

/* ------------------------------------------------------------------ */
/*
 * PFC trigger rules on the CPSW2G (main CPSW1, sheet 69; TRM SPRUJ52E
 * 12.2.2.3.6.14.2-.4, the rules hw/net/ti-k3-cpsw.c cpsw_pfc_update()
 * applies to every instance), TX_BLK_CNT, MAC_RXN_PAUSETIMER_j, and
 * emulation suspend (12.2.2.3.6.17, Table 12-168) on CPSW1.
 * Port 1 is the only Ethernet port: its transmit FIFO fills with host
 * frames while an 802.3x pause from its link partner holds them (the
 * model's frames take FIFO blocks only while held: a 60-byte frame 1,
 * a 1500-byte one 2). The model's readings TI leaves open are the
 * HW-VERIFY lines "PFC trigger rules" and "EMUSUSP" there.
 */
/* ------------------------------------------------------------------ */
/* HW-VERIFY(cpsw): the CPSW2G applies the PFC trigger rules of the CPSW9G (sum of outflows, sum of blocks per port, sum of blocks total) to its one Ethernet port: CPSW_NU TX_G_BUF_THRESH and TX_G_OFLOW_THRESH trigger PFC on port 1, its own PN_TX_G_BUF_THRESH triggers nothing (no other port); TI: the register workbook gives sheet 69 (CPSW1) these registers with sheet 70's fields, but the rules are written only in 12.2.2.3.6.14 (CPSW9G), 12.2.1.2.6.13.2 names only RX_FLOW_THRESH; check: on the EVM, main CPSW1 port 1 linked to a PC with tcpdump that sends it an 802.3x pause with time FFFFh, 0x0C22201C = 0x00019000 (RX_FLOW_PRI 0), MAC_CONTROL |= RX_FLOW_EN | TX_FLOW_EN, 0x0C220038 (TX_G_BUF_THRESH_SET_L) = 0xFFFFFF02, then send two 1500-byte frames from the host to port 1: a PFC frame with vector 1 and time FFFFh on the wire means the model is right */

#define PN_PRI_CTL      0x01c
#define   PRI_CTL_RESET         0x9000
#define   RX_FLOW_PRI(m)        ((uint32_t)(m) << 16)
#define   TX_FLOW_PRI(m)        ((uint32_t)(m) << 24)
#define PN_BLK_CNT      0x010
#define PN_TX_G_BUF_SET_L 0x190
#define PN_TX_G_BUF_CLR_L 0x198
#define PN_MAC_RXN_PAUSETIMER(j) (0x350 + 4 * (j))
#define PN_MAC_EMCONTROL 0x3a0
#define NU_EM_CONTROL   0x010
#define NU_TX_G_OFLOW_SET 0x030
#define NU_TX_G_OFLOW_CLR 0x034
#define NU_TX_G_BUF_SET_L 0x038
#define NU_TX_G_BUF_CLR_L 0x040
#define MAC_TX_FLOW     0x10
#define EM_FREE         0x1
#define EM_SOFT         0x2

/*
 * Port 1's MAC: PFC sent for the priorities in @rxpri (RX_FLOW_EN, PRI_CTL
 * RX_FLOW_PRI), pauses from the partner taken (TX_FLOW_EN; PFC ones for
 * @txpri, TX_FLOW_PRI)
 */
static void p1_fc(H *h, uint8_t rxpri, uint8_t txpri)
{
    wr(h, CPSW1 + P1 + PN_PRI_CTL, PRI_CTL_RESET | RX_FLOW_PRI(rxpri) |
       TX_FLOW_PRI(txpri));
    wr(h, CPSW1 + P1 + PN_MAC_CONTROL, MAC_UP | MAC_TX_FLOW |
       (rxpri ? MAC_RX_FLOW_EN : 0));
}

/* A pause into port 1: 802.3x (@op 1) or PFC (@op 0x101, vector @vec) */
static void wire_pause(H *h, uint16_t op, uint16_t vec, uint16_t t)
{
    uint8_t f[60] = { 0x01, 0x80, 0xc2, 0, 0, 0x01, 0x02, 0, 0, 0, 0xcc,
                      0x01 };

    stw_be_p(f + 12, 0x8808);
    stw_be_p(f + 14, op);
    if (op == 1) {
        stw_be_p(f + 16, t);
    } else {
        stw_be_p(f + 16, vec);
        for (unsigned j = 0; j < 8; j++) {
            stw_be_p(f + 18 + 2 * j, t);
        }
    }
    sock_send(h, f, sizeof(f));
}

/*
 * What port 1 sent since the last look (no time passes): the PFC frames'
 * count returned, the last one's vector in *vec and the time of its lowest
 * priority in *t; the other frames counted in *data.
 */
static unsigned pfc_out(H *h, unsigned *data, uint16_t *vec, uint16_t *t)
{
    static const uint8_t da[6] = { 0x01, 0x80, 0xc2, 0x00, 0x00, 0x01 };
    uint8_t b[2048];
    uint32_t be;
    unsigned k = 0;

    *data = 0;
    while (recv(h->fd, &be, 4, MSG_DONTWAIT) == 4) {
        uint32_t len = be32_to_cpu(be);

        g_assert_cmpuint(len, <=, sizeof(b));
        g_assert_cmpint(recv(h->fd, b, len, MSG_WAITALL), ==, len);
        if (len < 34 || lduw_be_p(b + 12) != 0x8808) {
            (*data)++;
            continue;
        }
        g_assert_cmpmem(b, 6, da, 6);
        g_assert_cmphex(lduw_be_p(b + 14), ==, 0x0101);
        *vec = lduw_be_p(b + 16);
        *t = 0;
        for (unsigned j = 0; j < 8; j++) {
            if (*vec & (1u << j)) {
                *t = lduw_be_p(b + 18 + 2 * j);
                break;
            }
        }
        k++;
    }
    return k;
}

/* Port 1 sent exactly one PFC frame, vector @vec, time @t, and @data others */
static void expect_pfc(H *h, uint16_t vec, uint16_t t, unsigned data)
{
    uint16_t v = 0, tt = 0;
    unsigned d;

    g_assert_cmpuint(pfc_out(h, &d, &v, &tt), ==, 1);
    g_assert_cmphex(v, ==, vec);
    g_assert_cmphex(tt, ==, t);
    g_assert_cmpuint(d, ==, data);
}

static void expect_no_pfc(H *h, unsigned data)
{
    uint16_t v, t;
    unsigned d;

    g_assert_cmpuint(pfc_out(h, &d, &v, &t), ==, 0);
    g_assert_cmpuint(d, ==, data);
}

/*
 * Write priority @pri's byte of the L/H pair at @a: @v there, @other in
 * the others
 */
static void pri_word(H *h, uint64_t a, unsigned pri, uint32_t v,
                     uint32_t other)
{
    for (unsigned k = 0; k < 2; k++) {
        uint32_t w = 0;

        for (unsigned j = 0; j < 4; j++) {
            w |= (k * 4 + j == pri ? v : other) << (8 * j);
        }
        wr(h, a + 4 * k, w);
    }
}

/*
 * A host broadcast of @len bytes to port 1; the completion ring emptied
 * (a descriptor comes back once the CPSW holds its frame)
 */
static void host_to_p1(H *h, size_t len)
{
    uint8_t f[1600];

    host_send(h, f, bcast(f, 0x88b5, len), 1);
    while (ring_occ(h, R_TXC)) {
        ring_pop(h, R_TXC, &h->txci);
    }
}

/*
 * 12.2.2.3.6.14.4 on priority @pri: the blocks of all transmit FIFOs (port
 * 1's here) >= CPSW_NU TX_G_BUF_THRESH_SET's field triggers @pri on every
 * port with PFC on it, <= TX_G_BUF_THRESH_CLR's clears it, in between it
 * stays; PN_BLK_CNT TX_BLK_CNT (12:8) counts the blocks; port 1 sends the
 * PFC frame, MAC_RXN_PAUSETIMER_@pri counts its FF00h down.
 */
static void check_blocks_total(H *h, unsigned pri)
{
    uint16_t bit = 1u << pri;
    uint32_t t;

    p1_fc(h, bit, 0);
    pri_word(h, CPSW1 + NU + NU_TX_G_BUF_SET_L, pri, 3, 0xff);
    pri_word(h, CPSW1 + NU + NU_TX_G_BUF_CLR_L, pri, 1, 0);
    wire_pause(h, 1, 0, 0xffff);                    /* port 1 holds */
    host_to_p1(h, 60);
    g_assert_cmphex(rd(h, CPSW1 + P1 + PN_BLK_CNT), ==, 0x101);
    expect_no_pfc(h, 0);                            /* 1 < 3 */
    host_to_p1(h, 1500);
    g_assert_cmphex(rd(h, CPSW1 + P1 + PN_BLK_CNT), ==, 0x301);
    expect_pfc(h, bit, 0xffff, 0);                  /* 3 >= 3 */
    t = rd(h, CPSW1 + P1 + PN_MAC_RXN_PAUSETIMER(pri));
    g_assert_cmphex(t, <=, 0xff00);
    g_assert_cmphex(t, >, 0xe000);
    g_assert_cmphex(rd(h, CPSW1 + P1 + PN_MAC_RXN_PAUSETIMER(pri ^ 1)), ==,
                    0);
    host_to_p1(h, 60);                              /* still on */
    expect_no_pfc(h, 0);
    g_assert_cmphex(rd(h, CPSW1 + P1 + PN_BLK_CNT), ==, 0x401);

    /* between the thresholds it stays: CLR 3, SET 5 with 4 blocks */
    pri_word(h, CPSW1 + NU + NU_TX_G_BUF_CLR_L, pri, 3, 0);
    pri_word(h, CPSW1 + NU + NU_TX_G_BUF_SET_L, pri, 5, 0xff);
    expect_no_pfc(h, 0);
    pri_word(h, CPSW1 + NU + NU_TX_G_BUF_CLR_L, pri, 4, 0);  /* 4 <= 4 */
    expect_pfc(h, bit, 0, 0);
    g_assert_cmphex(rd(h, CPSW1 + P1 + PN_MAC_RXN_PAUSETIMER(pri)), ==, 0);
    pri_word(h, CPSW1 + NU + NU_TX_G_BUF_SET_L, pri, 4, 0xff); /* 4 >= 4 */
    expect_pfc(h, bit, 0xffff, 0);
    pri_word(h, CPSW1 + NU + NU_TX_G_BUF_CLR_L, pri, 1, 0);

    /* the pause ends: the frames go, 0 <= 1 clears */
    wire_pause(h, 1, 0, 0);
    g_assert_cmphex(rd(h, CPSW1 + P1 + PN_BLK_CNT), ==, 0x1);
    expect_pfc(h, bit, 0, 3);

    /* without @pri in RX_FLOW_PRI the trigger sends nothing */
    p1_fc(h, bit ^ 0xff, 0);
    wire_pause(h, 1, 0, 0xffff);
    host_to_p1(h, 1500);
    host_to_p1(h, 1500);
    g_assert_cmphex(rd(h, CPSW1 + P1 + PN_BLK_CNT), ==, 0x401);
    expect_no_pfc(h, 0);
    wire_pause(h, 1, 0, 0);
    expect_no_pfc(h, 2);

    pri_word(h, CPSW1 + NU + NU_TX_G_BUF_SET_L, pri, 0xff, 0xff);
    pri_word(h, CPSW1 + NU + NU_TX_G_BUF_CLR_L, pri, 0, 0);
    p1_fc(h, 0, 0);
}

static void test_pfc_blocks_total(void)
{
    H h;

    g_assert_true(h_up(&h, 8));
    wr(&h, CPSW1 + P1 + PN_SA_H, 0x33221102);
    wr(&h, CPSW1 + P1 + PN_SA_L, 0x5544);
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_BLK_CNT), ==, 0x1);    /* reset */
    g_assert_cmphex(rd(&h, CPSW1 + NU + NU_TX_G_BUF_SET_L), ==, 0xffffffff);
    g_assert_cmphex(rd(&h, CPSW1 + NU + NU_TX_G_BUF_SET_L + 4), ==,
                    0xffffffff);
    g_assert_cmphex(rd(&h, CPSW1 + NU + NU_TX_G_BUF_CLR_L), ==, 0);
    g_assert_cmphex(rd(&h, CPSW1 + NU + NU_TX_G_BUF_CLR_L + 4), ==, 0);
    for (unsigned pri = 0; pri < 8; pri++) {
        check_blocks_total(&h, pri);
    }
    h_end(&h);
}

/*
 * Host packets that carry their CRC (TRM SPRUJ52E 12.2.1.2.8.2,
 * 12.2.1.2.6.4.4, 12.2.1.2.6.10.1, 12.2.1.2.6.18.1.15;
 * TRM 12.2.1):
 * INFO0 PASS_CRC, the host descriptor's word 1 bit 27 (the model's
 * reading, HW-VERIFY in ti-k3-cpsw.c). With a good CRC the last four
 * bytes are the frame's CRC (the netdev gets the frame without them);
 * with an error CRC the frame is dropped, or with P0_RX_PASS_CRC_ERR
 * switched and sent with an inverted CRC (counted sent on port 1, not on
 * the netdev); under 64 bytes with PASS_CRC it is dropped whatever
 * P0_RX_PAD, counted in port 0's RX bottom of FIFO drop from 17 bytes.
 */
#define PD_W1_PASS_CRC  (1u << 27)
#define NU_P0_RX_PASS_CRC_ERR (1u << 15)
#define ST_RX_BOTTOM_DROP 0x84

static void host_send_w1(H *h, const uint8_t *f, size_t len, uint32_t w1)
{
    host_queue(h, f, len, 1);
    qtest_writel(h->qts, TXDESC((h->txi - 1) % 32) + 4, w1);
    wr(h, RING_RT(TXCH) + RT_DB, 1);
    run(h, 20);
}

static void test_pass_crc(void)
{
    H h;
    uint8_t f[128], got[RXBUFLEN];
    uint32_t tx;

    g_assert_true(h_up(&h, 8));
    long_frame(f, 96, 9);
    stl_le_p(f + 96, eth_fcs(f, 96));

    /* a good passed CRC: the 96 bytes before it go out */
    host_send_w1(&h, f, 100, PD_W1_PASS_CRC);
    g_assert_cmpint(sock_recv(&h, got, sizeof(got)), ==, 96);
    g_assert_cmpmem(got, 96, f, 96);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_TXGOOD), ==, 1);

    /* without PASS_CRC the same 100 bytes are all data */
    host_send_w1(&h, f, 100, 0);
    g_assert_cmpint(sock_recv(&h, got, sizeof(got)), ==, 100);
    g_assert_cmpmem(got, 100, f, 100);

    /* an error CRC, P0_RX_PASS_CRC_ERR clear: dropped */
    f[97] ^= 0x10;
    host_send_w1(&h, f, 100, PD_W1_PASS_CRC);
    g_assert_cmpint(sock_recv(&h, got, sizeof(got)), ==, -1);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_TXGOOD), ==, 2);

    /* with P0_RX_PASS_CRC_ERR: sent with a bad CRC, lost to the netdev */
    wr(&h, CPSW1 + NU + NU_CONTROL,
       NU_P0_ENABLE | NU_P0_TX_CRC_REMOVE | NU_P0_RX_PASS_CRC_ERR);
    host_send_w1(&h, f, 100, PD_W1_PASS_CRC);
    g_assert_cmpint(sock_recv(&h, got, sizeof(got)), ==, -1);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_TXGOOD), ==, 3);

    /* 64 bytes with PASS_CRC (60 + CRC) is the shortest passed */
    tx = 3;
    long_frame(f, 60, 4);
    stl_le_p(f + 60, eth_fcs(f, 60));
    host_send_w1(&h, f, 64, PD_W1_PASS_CRC);
    g_assert_cmpint(sock_recv(&h, got, sizeof(got)), ==, 60);
    g_assert_cmpmem(got, 60, f, 60);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_TXGOOD), ==, ++tx);

    /* shorter ones with PASS_CRC dropped, P0_RX_PAD set or not */
    wr(&h, CPSW1 + NU + NU_CONTROL,
       NU_P0_ENABLE | NU_P0_TX_CRC_REMOVE | NU_P0_RX_PAD);
    long_frame(f, 59, 5);
    stl_le_p(f + 59, eth_fcs(f, 59));
    host_send_w1(&h, f, 63, PD_W1_PASS_CRC);
    g_assert_cmpint(sock_recv(&h, got, sizeof(got)), ==, -1);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(0) + ST_RX_BOTTOM_DROP), ==, 1);
    wr(&h, CPSW1 + NU + NU_CONTROL, NU_P0_ENABLE | NU_P0_TX_CRC_REMOVE);
    host_send_w1(&h, f, 17, PD_W1_PASS_CRC);
    g_assert_cmpint(sock_recv(&h, got, sizeof(got)), ==, -1);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(0) + ST_RX_BOTTOM_DROP), ==, 2);
    /* 16 bytes: dropped, not counted */
    host_send_w1(&h, f, 16, PD_W1_PASS_CRC);
    g_assert_cmpint(sock_recv(&h, got, sizeof(got)), ==, -1);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(0) + ST_RX_BOTTOM_DROP), ==, 2);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_TXGOOD), ==, tx);
    h_end(&h);
}

/*
 * TRM SPRUJ52E 12.2.1.2.8.2: a host packet without PASS_CRC under 60
 * bytes is padded with zeros to 60 (64 with the CRC port 1 adds) when
 * CPSW_CONTROL P0_RX_PAD (bit 14) is set, and dropped when it is clear,
 * counted in port 0's RX bottom of FIFO drop (12.2.1.2.6.18.1.15) from 17
 * bytes (HW-VERIFY in ti-k3-cpsw.c on the bound).
 */
static void test_rx_pad(void)
{
    H h;
    uint8_t f[128], got[RXBUFLEN];
    uint32_t tx;

    g_assert_true(h_up(&h, 8));
    tx = rd(&h, CPSW1 + STATS(1) + ST_TXGOOD);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(0) + ST_RX_BOTTOM_DROP), ==, 0);
    long_frame(f, 42, 6);

    /* P0_RX_PAD clear: 42 bytes dropped and counted, 17 too, 16 not */
    wr(&h, CPSW1 + NU + NU_CONTROL, NU_P0_ENABLE | NU_P0_TX_CRC_REMOVE);
    host_send_w1(&h, f, 42, 0);
    g_assert_cmpint(sock_recv(&h, got, sizeof(got)), ==, -1);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(0) + ST_RX_BOTTOM_DROP), ==, 1);
    host_send_w1(&h, f, 17, 0);
    g_assert_cmpint(sock_recv(&h, got, sizeof(got)), ==, -1);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(0) + ST_RX_BOTTOM_DROP), ==, 2);
    host_send_w1(&h, f, 16, 0);
    g_assert_cmpint(sock_recv(&h, got, sizeof(got)), ==, -1);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(0) + ST_RX_BOTTOM_DROP), ==, 2);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_TXGOOD), ==, tx);

    /* P0_RX_PAD set: the same 42 bytes go out zero padded to 60 */
    wr(&h, CPSW1 + NU + NU_CONTROL,
       NU_P0_ENABLE | NU_P0_TX_CRC_REMOVE | NU_P0_RX_PAD);
    host_send_w1(&h, f, 42, 0);
    g_assert_cmpint(sock_recv(&h, got, sizeof(got)), ==, 60);
    g_assert_cmpmem(got, 42, f, 42);
    for (int i = 42; i < 60; i++) {
        g_assert_cmpuint(got[i], ==, 0);
    }
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_TXGOOD), ==, tx + 1);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(0) + ST_RX_BOTTOM_DROP), ==, 2);
    h_end(&h);
}

/*
 * 12.2.2.3.6.14.2 on priority @pri: the number of other Ethernet ports
 * with an outflow on it (none on the CPSW2G) >= CPSW_NU TX_G_OFLOW_THRESH
 * _SET's field triggers it, <= _CLR's clears it. Port 1's own outflow (a
 * PFC pause from its partner on @pri) does not count: with SET 1 nothing
 * happens; SET 0 (0 >= 0) triggers at once, SET back to Fh with CLR 0
 * clears.
 */
static void check_outflows(H *h, unsigned pri)
{
    uint16_t bit = 1u << pri;

    p1_fc(h, bit, bit);
    wr(h, CPSW1 + NU + NU_TX_G_OFLOW_SET, ~(0xeu << (4 * pri)));    /* 1 */
    wr(h, CPSW1 + NU + NU_TX_G_OFLOW_CLR, 0);
    wire_pause(h, 0x101, bit, 0xffff);      /* port 1's own outflow */
    expect_no_pfc(h, 0);
    wr(h, CPSW1 + NU + NU_TX_G_OFLOW_SET, ~(0xfu << (4 * pri)));    /* 0 */
    expect_pfc(h, bit, 0xffff, 0);
    wr(h, CPSW1 + NU + NU_TX_G_OFLOW_CLR, 0xffffffff);
    expect_no_pfc(h, 0);                    /* SET holds it */
    wr(h, CPSW1 + NU + NU_TX_G_OFLOW_SET, 0xffffffff);
    expect_pfc(h, bit, 0, 0);               /* 0 <= Fh */
    wr(h, CPSW1 + NU + NU_TX_G_OFLOW_CLR, 0);
    wire_pause(h, 0x101, bit, 0);           /* the partner's pause ends */
    expect_no_pfc(h, 0);
    p1_fc(h, 0, 0);
}

static void test_pfc_outflows(void)
{
    H h;

    g_assert_true(h_up(&h, 8));
    wr(&h, CPSW1 + P1 + PN_SA_H, 0x33221102);
    wr(&h, CPSW1 + P1 + PN_SA_L, 0x5544);
    g_assert_cmphex(rd(&h, CPSW1 + NU + NU_TX_G_OFLOW_SET), ==, 0xffffffff);
    g_assert_cmphex(rd(&h, CPSW1 + NU + NU_TX_G_OFLOW_CLR), ==, 0);
    for (unsigned pri = 0; pri < 8; pri++) {
        check_outflows(&h, pri);
    }
    h_end(&h);
}

/*
 * 12.2.2.3.6.14.3: a port's TX_BLK_CNT >= its PN_TX_G_BUF_THRESH_SET field
 * triggers the priority on every other Ethernet port, never on itself: the
 * CPSW2G has no other, so port 1's own blocks over its thresholds trigger
 * nothing (fields stored, TI's resets).
 */
static void test_pfc_blocks_per_port(void)
{
    H h;

    g_assert_true(h_up(&h, 8));
    wr(&h, CPSW1 + P1 + PN_SA_H, 0x33221102);
    wr(&h, CPSW1 + P1 + PN_SA_L, 0x5544);
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_TX_G_BUF_SET_L), ==, 0x1f1f1f1f);
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_TX_G_BUF_SET_L + 4), ==,
                    0x1f1f1f1f);
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_TX_G_BUF_CLR_L), ==, 0);
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_TX_G_BUF_CLR_L + 4), ==, 0);
    for (unsigned pri = 0; pri < 8; pri += 5) {
        p1_fc(&h, 0xff, 0);
        pri_word(&h, CPSW1 + P1 + PN_TX_G_BUF_SET_L, pri, 1, 0x1f);
        pri_word(&h, CPSW1 + P1 + PN_TX_G_BUF_CLR_L, pri, 0, 0);
        g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_TX_G_BUF_SET_L + 4 * (pri / 4)),
                        ==, (0x1f1f1f1fu & ~(0x1fu << (8 * (pri & 3)))) |
                        1u << (8 * (pri & 3)));
        wire_pause(&h, 1, 0, 0xffff);
        host_to_p1(&h, 1500);
        host_to_p1(&h, 60);
        g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_BLK_CNT), ==, 0x301);
        expect_no_pfc(&h, 0);               /* 3 >= 1: not on itself */
        wire_pause(&h, 1, 0, 0);
        expect_no_pfc(&h, 2);
        pri_word(&h, CPSW1 + P1 + PN_TX_G_BUF_SET_L, pri, 0x1f, 0x1f);
    }
    p1_fc(&h, 0, 0);
    h_end(&h);
}

/*
 * Emulation suspend (12.2.2.3.6.17, Table 12-168) on CPSW1: EMUSUSP high
 * and a submodule's SOFT set, FREE clear suspends it; EMUSUSP low, SOFT
 * clear or FREE set: normal. The suspended port 1 (PN_MAC_EMCONTROL)
 * ignores the frames it receives (not counted) and sends none; the
 * suspended core (CPSW_NU EM_CONTROL) holds frames until it ends.
 */
static void test_emususp(void)
{
    H h;
    uint8_t f[128], b[2048];
    uint32_t good;

    g_assert_true(h_up(&h, 8));
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_MAC_EMCONTROL), ==, 0);
    g_assert_cmphex(rd(&h, CPSW1 + NU + NU_EM_CONTROL), ==, 0);
    wr(&h, CPSW1 + P1 + PN_MAC_EMCONTROL, EM_SOFT);
    good = rd(&h, CPSW1 + STATS(1) + ST_RXGOOD);
    sock_send(&h, f, bcast(f, 0x88b5, 60));         /* EMUSUSP low */
    g_assert_cmpint(host_flow(&h), >=, 0);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXGOOD), ==, good + 1);

    qtest_set_irq_in(h.qts, CPSW1_PATH, "emususp", 0, 1);
    sock_send(&h, f, bcast(f, 0x88b5, 60));         /* port 1 suspended */
    g_assert_cmpint(host_flow(&h), <, 0);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXGOOD), ==, good + 1);
    host_to_p1(&h, 60);
    g_assert_false(sock_pending(&h));

    wr(&h, CPSW1 + P1 + PN_MAC_EMCONTROL, EM_SOFT | EM_FREE); /* FREE */
    sock_send(&h, f, bcast(f, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), >=, 0);
    wr(&h, CPSW1 + P1 + PN_MAC_EMCONTROL, 0);                 /* SOFT 0 */
    sock_send(&h, f, bcast(f, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), >=, 0);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXGOOD), ==, good + 3);
    host_to_p1(&h, 60);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 60);

    /* the core suspended (port 1 not): the frame waits for the host */
    wr(&h, CPSW1 + NU + NU_EM_CONTROL, EM_SOFT);
    sock_send(&h, f, bcast(f, 0x88b5, 60));
    g_assert_cmpint(host_flow(&h), <, 0);
    qtest_set_irq_in(h.qts, CPSW1_PATH, "emususp", 0, 0);
    g_assert_cmpint(host_flow(&h), >=, 0);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXGOOD), ==, good + 4);
    h_end(&h);
}

/*
 * TRM SPRUJ52E 12.2.2.3.6.1.1: a packet with errors or a MAC control frame
 * passed to the host has "no ... drop due to rate limiting"; sheets 70/71
 * ALE_PRESCALE, PORTCTL BCAST_LIMIT, ALE_CONTROL ENABLE_RATE_LIMIT: each
 * prescale pulse loads the port's broadcast counter, each broadcast
 * received takes one, and at 0 the rest are dropped (STAT ALE_RATE_LIMIT
 * _DROP) until the next pulse. Port 1's limit is 1 per pulse. Four
 * broadcasts are written to the socket back to back, before the virtual
 * clock is stepped, so all four reach the ALE at the same virtual time
 * (one prescale period): a good one (takes the one count), a long frame
 * RX_CEF_EN passes, a MAC control frame RX_CMF_EN passes (both exempt:
 * neither dropped nor counted), and a second good one (dropped).
 */
#define ALE_PRESCALE        0x10
#define ALE_RATE_LIMIT_EN   (1u << 0)
#define ST_ALE_RATE_LIMIT   0x90

static void sock_put(H *h, const uint8_t *f, size_t len)
{
    uint32_t be = cpu_to_be32(len);

    g_assert_cmpint(send(h->fd, &be, 4, 0), ==, 4);
    g_assert_cmpint(send(h->fd, f, len, 0), ==, (ssize_t)len);
}

static void test_rx_rate_limit_err_exempt(void)
{
    H h;
    static const uint8_t bc[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    uint8_t good[64], lng[RXBUFLEN], cmf[64], a[6];
    g_autofree Rx *rx = g_new0(Rx, 1);
    size_t glen;

    g_assert_true(h_up(&h, 8));
    wr(&h, CPSW1 + P1 + PN_MAC_CONTROL,
       MAC_UP | MAC_RX_CEF_EN | MAC_RX_CMF_EN);
    wr(&h, CPSW1 + ALE + ALE_PRESCALE, 0xfffff);
    wr(&h, CPSW1 + ALE + ALE_PORTCTL(1), PORT_FWD | (1u << 24));
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE | ALE_RATE_LIMIT_EN);

    addr(a, 0x02, 0xb0);
    glen = eth(good, bc, a, -1, 0, 0x88b5, 60);
    long_frame(lng, 1515, 9);
    eth(cmf, bc, a, -1, 0, 0x8808, 60);
    stw_be_p(cmf + 14, 0x0002);         /* no pause opcode */

    sock_put(&h, good, glen);
    sock_put(&h, lng, 1515);
    sock_put(&h, cmf, 60);
    sock_put(&h, good, glen);
    run(&h, 20);

    g_assert_true(host_rx(&h, rx));
    g_assert_cmpuint(rx->len, ==, glen);
    g_assert_cmpuint(lduw_be_p(rx->data + 12), ==, 0x88b5);
    g_assert_true(host_rx(&h, rx));
    g_assert_cmpuint(rx->len, ==, 1518);
    g_assert_true(host_rx(&h, rx));
    g_assert_cmpuint(lduw_be_p(rx->data + 12), ==, 0x8808);
    g_assert_false(host_rx(&h, rx));    /* the second good one dropped */
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_ALE_RATE_LIMIT), ==, 1);
    h_end(&h);
}

/*
 * The CRC the host gets (P0_TX_CRC_REMOVE clear) is of the type port 1's
 * MAC_CONTROL CRC_TYPE (bit 12) selects (TRM SPRUJ52E 12.2.1.2.6.4;
 * TRM 12.2.1): the Ethernet CRC at 0, the
 * Castagnoli CRC (CRC-32C) at 1, in the FCS's byte order.
 */
#define MAC_CRC_TYPE    (1u << 12)

static uint32_t crc32c_fcs(const uint8_t *b, size_t n)
{
    uint32_t c = 0xffffffff;

    for (size_t i = 0; i < n; i++) {
        c ^= b[i];
        for (int k = 0; k < 8; k++) {
            c = (c >> 1) ^ (0x82f63b78u & -(c & 1));
        }
    }
    return ~c;
}

static void test_crc_type(void)
{
    H h;
    uint8_t f[128];
    g_autofree Rx *rx = g_new0(Rx, 1);

    g_assert_true(h_up(&h, 8));
    wr(&h, CPSW1 + NU + NU_CONTROL, NU_P0_ENABLE | NU_P0_RX_PAD);
    long_frame(f, 80, 3);

    sock_send(&h, f, 80);
    g_assert_true(host_rx(&h, rx));
    g_assert_cmpuint(rx->len, ==, 84);
    g_assert_cmpmem(rx->data, 80, f, 80);
    g_assert_cmphex((uint32_t)ldl_le_p(rx->data + 80), ==, eth_fcs(f, 80));

    wr(&h, CPSW1 + P1 + PN_MAC_CONTROL, MAC_UP | MAC_CRC_TYPE);
    sock_send(&h, f, 80);
    g_assert_true(host_rx(&h, rx));
    g_assert_cmpuint(rx->len, ==, 84);
    g_assert_cmpmem(rx->data, 80, f, 80);
    g_assert_cmphex((uint32_t)ldl_le_p(rx->data + 80), ==, crc32c_fcs(f, 80));
    g_assert_cmphex(crc32c_fcs(f, 80), !=, eth_fcs(f, 80));
    h_end(&h);
}

/*
 * TRM SPRUJ52E 12.2.1.2.6.18.9 (the shared statistics, note 6 of the
 * receive table): the unicast, multicast and broadcast columns count data
 * frames, but a MAC control or pause frame with a multicast or broadcast
 * destination counts in the multicast or broadcast statistic too. A pause
 * frame to 01-80-C2-00-00-01 counts as good, multicast and pause; a MAC
 * control frame of another opcode to ff-ff-ff-ff-ff-ff as good and
 * broadcast; a pause to the port's own address (unicast) as good and
 * pause, in neither group statistic.
 */
#define ST_RXBCAST      0x04
#define ST_RXMCAST      0x08
#define ST_RXPAUSE      0x0c

static void group_ctl_expect(H *h, unsigned good, unsigned bc, unsigned mc,
                             unsigned pause)
{
    g_assert_cmpuint(rd(h, CPSW1 + STATS(1) + ST_RXGOOD), ==, good);
    g_assert_cmpuint(rd(h, CPSW1 + STATS(1) + ST_RXBCAST), ==, bc);
    g_assert_cmpuint(rd(h, CPSW1 + STATS(1) + ST_RXMCAST), ==, mc);
    g_assert_cmpuint(rd(h, CPSW1 + STATS(1) + ST_RXPAUSE), ==, pause);
}

static void test_rx_group_ctl_stats(void)
{
    static const uint8_t own[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
    H h;
    uint8_t f[60];
    unsigned good, bc, mc, pause;

    g_assert_true(h_up(&h, 8));
    wr(&h, CPSW1 + P1 + PN_MAC_CONTROL, MAC_UP | MAC_TX_FLOW);
    wr(&h, CPSW1 + P1 + PN_SA_H, 0x33221102);
    wr(&h, CPSW1 + P1 + PN_SA_L, 0x5544);
    good = rd(&h, CPSW1 + STATS(1) + ST_RXGOOD);
    bc = rd(&h, CPSW1 + STATS(1) + ST_RXBCAST);
    mc = rd(&h, CPSW1 + STATS(1) + ST_RXMCAST);
    pause = rd(&h, CPSW1 + STATS(1) + ST_RXPAUSE);

    wire_pause(&h, 1, 0, 0);                    /* to 01-80-C2-00-00-01 */
    group_ctl_expect(&h, ++good, bc, ++mc, ++pause);

    memset(f, 0, sizeof(f));                    /* opcode 2 to broadcast */
    memset(f, 0xff, 6);
    f[6] = 0x02;
    f[11] = 0x01;
    stw_be_p(f + 12, 0x8808);
    stw_be_p(f + 14, 0x0002);
    sock_send(&h, f, sizeof(f));
    group_ctl_expect(&h, ++good, ++bc, mc, pause);

    memset(f, 0, sizeof(f));                    /* pause to own address */
    memcpy(f, own, 6);
    f[6] = 0x02;
    f[11] = 0x01;
    stw_be_p(f + 12, 0x8808);
    stw_be_p(f + 14, 0x0001);
    sock_send(&h, f, sizeof(f));
    group_ctl_expect(&h, ++good, bc, mc, ++pause);
    g_assert_cmpint(host_flow(&h), <, 0);       /* none passed to host */
    h_end(&h);
}

/*
 * TRM SPRUJ52E 12.2.1.2.8.1: a host packet's length must be above zero.
 * A zero-length packet on the transmit channel reaches no port: nothing
 * on the wire, not counted as received by port 0 nor sent by port 1; the
 * next packet on the channel leaves as usual.
 */
static void test_tx_zero_len(void)
{
    H h;
    uint8_t f[64] = { 0 }, b[2048];
    uint32_t p0good, p1tx;

    g_assert_true(h_up(&h, 8));
    p0good = rd(&h, CPSW1 + STATS(0) + ST_RXGOOD);
    p1tx = rd(&h, CPSW1 + STATS(1) + ST_TXGOOD);
    host_send(&h, f, 0, 1);
    g_assert_false(sock_pending(&h));
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(0) + ST_RXGOOD), ==, p0good);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_TXGOOD), ==, p1tx);

    host_to_p1(&h, 60);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 60);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(0) + ST_RXGOOD), ==, p0good + 1);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_TXGOOD), ==, p1tx + 1);
    h_end(&h);
}

/*
 * TRM SPRUJ52E 12.2.1.2.6.10.10: "Ethernet port received frames shorter
 * than 33 bytes are dropped in all cases", RX_CSF_EN and RX_CEF_EN set or
 * not. A 32-byte frame (28 bytes and its FCS) reaches no port and is not
 * counted as received; a 33-byte one reaches the host.
 */
static void test_rx_runt(void)
{
    H h;
    uint8_t f[64];
    uint32_t good, ctl;

    g_assert_true(h_up(&h, 8));
    good = rd(&h, CPSW1 + STATS(1) + ST_RXGOOD);
    for (int i = 0; i < 2; i++) {
        sock_send(&h, f, bcast(f, 0x88b5, 28));
        g_assert_cmpint(host_flow(&h), <, 0);
        g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXGOOD), ==, good);
        sock_send(&h, f, bcast(f, 0x88b5, 14));
        g_assert_cmpint(host_flow(&h), <, 0);
        g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXGOOD), ==, good);
        /* again with RX_CSF_EN (bit 23) and RX_CEF_EN (bit 22) */
        ctl = rd(&h, CPSW1 + P1 + PN_MAC_CONTROL);
        wr(&h, CPSW1 + P1 + PN_MAC_CONTROL, ctl | (3u << 22));
    }
    sock_send(&h, f, bcast(f, 0x88b5, 29));
    g_assert_cmpint(host_flow(&h), >=, 0);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXGOOD), ==, good + 1);
    h_end(&h);
}

/*
 * Undersized frames, 33-63 bytes with the FCS (TRM 12.2.1.2.6.10.10,
 * 12.2.1.2.6.1.1, 12.2.1.2.6.18.1.9), with the "rx-short-frames" property
 * (a socket frame of n bytes is n + 4 on the wire, unpadded): dropped
 * and counted undersized while MAC_CONTROL RX_CSF_EN is clear; with it
 * set, to the host as they came, counted undersized (not good), the
 * source not learned. Under 33 still dropped, 64 a good frame.
 */
#define ST_RXUNDERSIZED 0x20
#define MAC_RX_CSF_EN   (1u << 23)

static void test_rx_short(void)
{
    H h;
    uint8_t f[64];
    static const uint8_t bc[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    uint8_t a[6];
    uint32_t w[3];
    uint32_t good, und, ctl;
    g_autofree Rx *rx = g_new0(Rx, 1);

    h_extra = "-global ti-k3-cpsw.rx-short-frames=on";
    g_assert_true(h_up(&h, 8));
    h_extra = "";
    good = rd(&h, CPSW1 + STATS(1) + ST_RXGOOD);
    und = rd(&h, CPSW1 + STATS(1) + ST_RXUNDERSIZED);

    /* RX_CSF_EN clear: 44 bytes on the wire dropped, counted undersized */
    sock_send(&h, f, bcast(f, 0x88b5, 40));
    g_assert_cmpint(host_flow(&h), <, 0);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXUNDERSIZED), ==, und + 1);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXGOOD), ==, good);

    ctl = rd(&h, CPSW1 + P1 + PN_MAC_CONTROL);
    wr(&h, CPSW1 + P1 + PN_MAC_CONTROL, ctl | MAC_RX_CSF_EN);
    /* RX_CSF_EN: to the host unpadded, from an unknown source not learned */
    addr(a, 0x02, 0xb0);
    eth(f, bc, a, -1, 0, 0x88b5, 40);
    f[39] = 0x5a;
    sock_send(&h, f, 40);
    g_assert_true(host_rx(&h, rx));
    g_assert_cmpuint(rx->len, ==, 40);
    g_assert_cmpmem(rx->data, 40, f, 40);
    g_assert_cmpint(ale_find(&h, a, w), <, 0);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXUNDERSIZED), ==, und + 2);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXGOOD), ==, good);

    /* 63 bytes on the wire: still undersized */
    sock_send(&h, f, bcast(f, 0x88b5, 59));
    g_assert_true(host_rx(&h, rx));
    g_assert_cmpuint(rx->len, ==, 59);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXUNDERSIZED), ==, und + 3);

    /* 32 bytes on the wire: dropped in all cases, counted nowhere */
    sock_send(&h, f, bcast(f, 0x88b5, 28));
    g_assert_cmpint(host_flow(&h), <, 0);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXUNDERSIZED), ==, und + 3);

    /* 64 bytes: a good frame */
    sock_send(&h, f, bcast(f, 0x88b5, 60));
    g_assert_true(host_rx(&h, rx));
    g_assert_cmpuint(rx->len, ==, 60);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXUNDERSIZED), ==, und + 3);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXGOOD), ==, good + 1);
    h_end(&h);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-k3-cpsw2g-host/rx-pri", test_rx_pri);
    qtest_add_func("/ti-k3-cpsw2g-host/tx-pri", test_tx_pri);
    qtest_add_func("/ti-k3-cpsw2g-host/msk-mux", test_msk_mux);
    qtest_add_func("/ti-k3-cpsw2g-host/eee", test_eee);
    qtest_add_func("/ti-k3-cpsw2g-host/eee-clkstop", test_eee_clkstop);
    qtest_add_func("/ti-k3-cpsw2g-host/rate", test_rate);
    qtest_add_func("/ti-k3-cpsw2g-host/rx-flow", test_rx_flow);
    qtest_add_func("/ti-k3-cpsw2g-host/security", test_security);
    qtest_add_func("/ti-k3-cpsw2g-host/supervisory", test_supervisory);
    qtest_add_func("/ti-k3-cpsw2g-host/vlan-entry", test_vlan_entry);
    qtest_add_func("/ti-k3-cpsw2g-host/vlan-egress", test_vlan_egress);
    qtest_add_func("/ti-k3-cpsw2g-host/csum", test_csum);
    qtest_add_func("/ti-k3-cpsw2g-host/ingress", test_ingress);
    qtest_add_func("/ti-k3-cpsw2g-host/lookup", test_lookup);
    qtest_add_func("/ti-k3-cpsw2g-host/remap-v6", test_remap_v6);
    qtest_add_func("/ti-k3-cpsw2g-host/p0-fifo-status", test_p0_fifo);
    qtest_add_func("/ti-k3-cpsw2g-host/est-ts-domain", test_est_ts_domain);
    qtest_add_func("/ti-k3-cpsw2g-host/rx-cef-long", test_rx_cef_long);
    qtest_add_func("/ti-k3-cpsw2g-host/pfc-blocks-total",
                   test_pfc_blocks_total);
    qtest_add_func("/ti-k3-cpsw2g-host/pfc-outflows", test_pfc_outflows);
    qtest_add_func("/ti-k3-cpsw2g-host/pfc-blocks-per-port",
                   test_pfc_blocks_per_port);
    qtest_add_func("/ti-k3-cpsw2g-host/emususp", test_emususp);
    qtest_add_func("/ti-k3-cpsw2g-host/rx-rate-limit-err-exempt",
                   test_rx_rate_limit_err_exempt);
    qtest_add_func("/ti-k3-cpsw2g-host/pass-crc", test_pass_crc);
    qtest_add_func("/ti-k3-cpsw2g-host/rx-group-ctl-stats",
                   test_rx_group_ctl_stats);
    qtest_add_func("/ti-k3-cpsw2g-host/tx-zero-len", test_tx_zero_len);
    qtest_add_func("/ti-k3-cpsw2g-host/rx-runt", test_rx_runt);
    qtest_add_func("/ti-k3-cpsw2g-host/rx-short", test_rx_short);
    qtest_add_func("/ti-k3-cpsw2g-host/rx-pad", test_rx_pad);
    qtest_add_func("/ti-k3-cpsw2g-host/crc-type", test_crc_type);
    qtest_add_func("/ti-k3-cpsw2g-host/eee-clkstop-wakeup",
                   test_eee_clkstop_wakeup);
    qtest_add_func("/ti-k3-cpsw2g-host/ecc-header", test_ecc_header);
    qtest_add_func("/ti-k3-cpsw2g-host/ecc-protect", test_ecc_protect);
    return g_test_run();
}
