/*
 * QTests for behaviours of TRM SPRUJ52E 12.2.1 (MCU_CPSW0, CPSW_2G) that
 * had a case on the 9-port switch or on main_cpts only (the TRM section
 * named at each case): the clocks, InterVLAN
 * routing and the egress operations, the classifiers' match fields, the
 * EST fetch RAM and the ESTF cycle, and the CPTS of a CPSW2G (software
 * and hardware pushes, Ethernet events, TS_SYNC, GENF, the host transmit
 * event).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The device is main CPSW1 (0x0c200000, register workbook sheet 69
 * "CPSW1", the MCU_CPSW0 layout and the same model) with its port 1 on a
 * socket netdev and its host port driven through the main NAVSS UDMA and
 * ring accelerator, as tests/qtest/ti-k3-cpsw2g-host-test.c and
 * tests/qtest/j784s4-cpsw-doc-behav-test.c do it (host 12 resources of
 * TI's RM board configuration: Tx/Rx channel 4, flows 82-97, rings
 * 900-902; CPSW1's PSI-L threads 4640h / C640h-C647h). The clocks case
 * uses MCU_CPSW0 itself (0x46000000). CPSW1's CPTS runs on a 250 MHz
 * RCLK (TS_ADD_VAL 3: one count per ns), its lines go through
 * TIMESYNC_INTRTR0 (TI appendix sheet 2: GENF0/1 are IN_18/19, SYNC is
 * IN_39, OUT_38/39 are its HW3/HW4 push inputs).
 *
 * A host frame is taken by the switch when the Tx ring's doorbell is
 * written (no virtual time passes: host_now() waits for the host port's
 * good-frame count in real time), so the EST cases place frames at exact
 * times of the cycle.
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include <sys/socket.h>
#include "libqtest.h"

#define CPSW1           0x0c200000ULL
#define NU              0x20000
#define P0              0x21000
#define P1              0x22000
#define STATS(p)        (0x3a000 + 0x200 * (p))
#define CPTS            0x3d000
#define ALE             0x3e000
#define FETCH(p, loc)   (0x32000 + 0x200 * ((p) - 1) + 4 * (loc))

/* CPSW_NU CONTROL_REG (sheet 69) */
#define NU_CONTROL      0x004
#define   NU_VLAN_AWARE         (1u << 1)
#define   NU_P0_ENABLE          (1u << 2)
#define   NU_P0_RX_PAD          (1u << 14)
#define   NU_P0_TX_CRC_REMOVE   (1u << 13)
#define   NU_EST_ENABLE         (1u << 18)
#define NU_STAT_PORT_EN 0x014
#define NU_EST_TS_DOMAIN 0x054

/* CPPI port 0 and Ethernet port n (sheet 69) */
#define PN_CONTROL      0x004
#define   PN_DSCP_IPV4_EN       (1u << 1)
#define   PN_DSCP_IPV6_EN       (1u << 2)
#define   P0_RX_REMAP_VLAN      (1u << 16)
#define   P0_RX_REMAP_DSCP_V6   (1u << 18)
#define   PN_EST_PORT_EN        (1u << 17)
#define P0_FLOW_ID_OFFSET 0x008
#define PN_PORT_VLAN    0x014
#define PN_TX_PRI_MAP   0x018
#define PN_RX_PRI_MAP   0x020
#define PN_RX_DSCP_MAP(j) (0x120 + 4 * (j))
#define PN_PRI_CIR(j)   (0x140 + 4 * (j))
#define PN_PRI_EIR(j)   (0x160 + 4 * (j))
#define PN_EST_CONTROL  0x060
#define   EST_TS_EN             (1u << 2)
#define   EST_TS_FIRST          (1u << 3)
#define   EST_TS_ONEPRI         (1u << 4)
#define   EST_TS_PRI(p)         ((uint32_t)(p) << 5)
#define PN_SA_L         0x308
#define PN_SA_H         0x30c
#define PN_MAC_CONTROL  0x330
#define   MAC_UP                0xa1    /* GMII_EN | GIG | FULLDUPLEX */
#define   MAC_RX_FLOW_EN        (1u << 3)
#define   MAC_GMII_EN           (1u << 5)
#define   MAC_TX_FLOW_EN        (1u << 4)
#define   MAC_RX_CMF_EN         (1u << 24)
#define PN_MAC_RX_PAUSETIMER 0x340
#define PN_MAC_TX_PAUSETIMER 0x370

/* Statistics (TRM 12.2.1.2.6.18; offsets from STATS(p)) */
#define ST_RXGOOD       0x00
#define ST_TXGOOD       0x34
#define ST_TXMCAST      0x3c
#define ST_TXPAUSE      0x40
#define ST_OCT64        0x68
#define ST_TX_PRI(k)    (0x180 + 4 * (k))

/* CPTS (sheet 69 CPTS_*) */
#define CPTS_CONTROL    0x04
#define CPTS_INTSTAT_RAW 0x20
#define CPTS_EVENT_POP  0x30
#define CPTS_EVENT(k)   (0x34 + 4 * (k))

/* ALE (sheet 69 ALE_*) */
#define ALE_CONTROL     0x08
#define   ALE_ENABLE            (1u << 31)
#define   ALE_CLEAR_TABLE       (1u << 30)
#define   ALE_EN_HOST_UNI_FLOOD (1u << 8)
#define   ALE_EN_OUI_DENY       (1u << 5)
#define   ALE_VLAN_AWARE        (1u << 2)
#define ALE_TBLCTL      0x20
#define   TBLCTL_WRITE          (1u << 31)
#define ALE_TBLW2       0x34
#define ALE_TBLW1       0x38
#define ALE_TBLW0       0x3c
#define ALE_PORTCTL(n)  (0x40 + 4 * (n))
#define   PORT_BLOCK            1
#define   PORT_LEARN            2
#define   PORT_FWD              3
#define ALE_OAM_LB_CTRL 0xbc
#define ALE_EGRESSOP    0xfc
#define   EGRESS_TTL_CHECK      (1u << 20)
#define ALE_POLICECFG0  0x100
#define   POL_PORT_MEN          (1u << 31)
#define   POL_PORT_NUM(p)       ((uint32_t)(p) << 25)
#define ALE_POLICETBLCTL 0x120
#define   POL_WRITE_ENABLE      (1u << 31)
#define ALE_THREADMAPDEF 0x134
#define   DEFTHREAD_EN          (1u << 15)
#define ALE_ENTRIES     64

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
#define   RFA_ERR_RETRY         (1u << 28)  /* RFLOW_RFA RX_ERROR_HANDLING */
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
} H;

static uint32_t rd(H *h, uint64_t a)
{
    return qtest_readl(h->qts, a);
}

static void wr(H *h, uint64_t a, uint32_t v)
{
    qtest_writel(h->qts, a, v);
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

/* Free host descriptor i with its buffer (TRM 10.1.2.7.1.7), doorbell */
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
static bool h_up(H *h, int nfdq)
{
    int sv[2];
    g_autofree char *cmd = NULL;

    memset(h, 0, sizeof(*h));
    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
    h->fd = sv[0];
    cmd = g_strdup_printf("-machine j784s4-evm -m 4G -nodefaults "
                          "-nic hubport,id=mcunet,hubid=61 "
                          "-nic socket,id=mainnet,fd=%d", sv[1]);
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

/* A host packet on the channel's Tx ring for @to_port; no doorbell yet. */
static void host_queue(H *h, const uint8_t *f, size_t len, int to_port)
{
    unsigned i = h->txi++;
    uint64_t d = TXDESC(i % 32), b = TXBUF(i % 32);

    qtest_memwrite(h->qts, b, f, len);
    qtest_memset(h->qts, d, 0, 0x100);
    qtest_writel(h->qts, d + 0, PD_TYPE_HOST | len);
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

/* A frame into port 1 from the wire, and 2 ms */
static void sock_send(H *h, const uint8_t *f, size_t len)
{
    uint32_t be = cpu_to_be32(len);

    g_assert_cmpint(send(h->fd, &be, 4, 0), ==, 4);
    g_assert_cmpint(send(h->fd, f, len, 0), ==, (ssize_t)len);
    for (int i = 0; i < 20; i++) {
        qtest_clock_step(h->qts, 100000);
    }
}

/* The next frame port 1 sent (within 5 ms): its length, -1 if none */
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
 * The next packet on the receive ring (within 5 ms): its length, its
 * data in @buf (if given) and its flow (PD word 1 13:0, TRM 10.1.2.2.1)
 * in @flow (if given); -1 when none comes. Its descriptor goes back on
 * the free ring.
 */
static int host_rx(H *h, uint8_t *buf, size_t max, int *flow)
{
    uint64_t d, b;
    uint32_t w0, len;

    for (int i = 0; i < 50 && !ring_occ(h, R_RX); i++) {
        qtest_clock_step(h->qts, 100000);
    }
    if (!ring_occ(h, R_RX)) {
        return -1;
    }
    d = ring_pop(h, R_RX, &h->rxi) & 0xffffffffffffULL;
    g_assert_cmphex(d, >=, RXDESC(0));
    w0 = qtest_readl(h->qts, d);
    len = w0 & 0x3fffff;
    if (flow) {
        *flow = qtest_readl(h->qts, d + 4) & 0x3fff;
    }
    b = qtest_readl(h->qts, d + 24) |
        ((uint64_t)(qtest_readl(h->qts, d + 28) & 0xffff) << 32);
    if (buf && len <= max) {
        qtest_memread(h->qts, b, buf, len);
    }
    fdq_give(h, (d - RXDESC(0)) / 0x100);
    return len;
}

static void mac(uint8_t *m, uint8_t a, uint8_t b)
{
    m[0] = a;
    m[1] = 0x00;
    m[2] = 0x00;
    m[3] = 0x00;
    m[4] = 0x00;
    m[5] = b;
}

/* A frame @da <- @sa of @len bytes, EtherType @type, numbered payload */
static size_t eth(uint8_t *f, const uint8_t *da, const uint8_t *sa,
                  uint16_t type, size_t len)
{
    memset(f, 0, len);
    memcpy(f, da, 6);
    memcpy(f + 6, sa, 6);
    stw_be_p(f + 12, type);
    for (size_t i = 14; i < len; i++) {
        f[i] = i;
    }
    return len;
}

/* ALE table entry @idx (TRM 12.2.1.2.6.1.9, 72 bits in TBLW2..0) */
static void ale_write(H *h, int idx, uint32_t w0, uint32_t w1, uint32_t w2)
{
    wr(h, CPSW1 + ALE + ALE_TBLW0, w0);
    wr(h, CPSW1 + ALE + ALE_TBLW1, w1);
    wr(h, CPSW1 + ALE + ALE_TBLW2, w2);
    wr(h, CPSW1 + ALE + ALE_TBLCTL, TBLCTL_WRITE | idx);
}

/*
 * (VLAN/)unicast address entry, Tables 12-119/12-121: UNICAST_TYPE 00
 * (not ageable), SECURE 64, BLOCK 65, PORT_NUMBER 67:66.
 */
static void ale_uc(H *h, int idx, const uint8_t *m, int vid,
                   unsigned port, bool block, bool secure)
{
    ale_write(h, idx, ldl_be_p(m + 2),
              lduw_be_p(m) | (vid >= 0 ? (uint32_t)vid << 16 : 0) |
              ((vid >= 0 ? 3u : 1u) << 28),
              (secure ? 1u : 0) | (block ? 2u : 0) | (port << 2));
}

/* OUI unicast address entry, Table 12-120: UNICAST_OUI 47:24, type 10 */
static void ale_oui(H *h, int idx, const uint8_t *oui)
{
    ale_write(h, idx, (uint32_t)oui[2] << 24,
              ((uint32_t)oui[0] << 8) | oui[1] | (1u << 28) | (2u << 30), 0);
}

/*
 * VLAN entry, Table 12-122: VLAN_MEMBER_LIST 1:0, UNREG_MCAST_FLOOD_INDEX
 * 21:20 and REG_MCAST_FLOOD_INDEX 45:44 both 0 (MSK_MUX0: ports 0 and 1),
 * FORCE_UNTAGGED_EGRESS 25:24, VLAN_ID 59:48, type 10.
 */
static void ale_vlan(H *h, int idx, unsigned vid, unsigned members,
                     unsigned untag)
{
    ale_write(h, idx, members | (untag << 24), (vid << 16) | (2u << 28), 0);
}

/* Pop one CPTS event (EVENT_0-3) if the FIFO has one (TS_PEND_RAW) */
static bool cpts_pop(H *h, uint32_t ev[4])
{
    if (!(rd(h, CPSW1 + CPTS + CPTS_INTSTAT_RAW) & 1)) {
        return false;
    }
    for (int k = 0; k < 4; k++) {
        ev[k] = rd(h, CPSW1 + CPTS + CPTS_EVENT(k));
    }
    wr(h, CPSW1 + CPTS + CPTS_EVENT_POP, 1);
    return true;
}

/* ---- beyond the shared harness ---- */

#define MCU_CPSW0       0x46000000ULL
#define MCU_CTRL_MMR0   0x40f00000ULL
#define MCU_ENET_CLKSEL 0x8050          /* sheet 76: CPTS_CLKSEL 11:8 */
#define TIMESYNC        0x00a40000ULL   /* TIMESYNC_INTRTR0 */
#define MUXCNTL(j)      (0x4 + 4 * (j))
#define MUX_INT_EN      (1u << 16)

#define PN_FIFO_STATUS  0x050
#define   FIFO_EST_BUFACT       (1u << 18)
#define   EST_BUFSEL            (1u << 1)       /* PN_EST_CONTROL */
#define PN_TS_CTL       0x310
#define   TS_RX_F               (1u << 0)
#define   TS_TX_F               (1u << 4)
#define   TS_TX_HOST_TS_EN      (1u << 11)
#define   TS_MSG_EN(m)          ((uint32_t)(m) << 16)
#define PN_TS_SEQ_LTYPE 0x314
#define PN_TS_CTL2      0x320
#define PN_IVLAN_PTR    0x3ac           /* PN_INTERVLAN_OPX_POINTER_REG */
#define PN_IVLAN(k)     (0x3b0 + 4 * (k))       /* _A.._D */
#define   IVLAN_REPLACE_VID     (1u << 12)
#define   IVLAN_REPLACE_DA_SA   (1u << 13)
#define   IVLAN_UNTAG           (1u << 14)
#define   IVLAN_DEC_TTL         (1u << 15)

#define ALE_AGING_CTRL  0x14
#define ALE_POLICECFG(k) (0x100 + 4 * (k))
#define ALE_POLICETESTCTL 0x128
#define ALE_POLICEHSTAT 0x12c
#define ALE_THREADMAPCTL 0x138
#define ALE_THREADMAPVAL 0x13c
#define   THREAD_EN             (1u << 15)

#define CPTS_TS_PUSH    0x0c
#define CPTS_TS_LOAD_VAL 0x10
#define CPTS_TS_LOAD_EN 0x14
#define CPTS_TS_LOAD_HIGH 0x44
#define CPTS_TS_ADD_VAL 0x4c
#define CPTS_GENF(n, r) (0xe0 + 0x20 * (n) + (r))
#define CPTS_ESTF(n, r) (0x200 + 0x20 * (n) + (r))
#define   GEN_COMP_LOW          0x00
#define   GEN_COMP_HIGH         0x04
#define   GEN_CONTROL           0x08    /* PPM_DIR 0, POLARITY_INV 1 */
#define   GEN_LENGTH            0x0c
#define   GEN_PPM_LOW           0x10
#define   GEN_PPM_HIGH          0x14
#define   GEN_NUDGE             0x18
#define CPTS_EN_64      0x25    /* CPTS_EN, MODE (64-bit), TS_COMP_POLARITY */
#define CPTS_HW_PUSH_EN(n) (1u << (7 + (n)))    /* HWn_TS_PUSH_EN, n 1-8 */
#define CPTS_SYNC_SEL(v) ((uint32_t)(v) << 28)
#define EV_PUSH         0       /* EVENT_1 EVENT_TYPE */
#define EV_HW           3
#define EV_RX           4
#define EV_TX           5
#define EV_HOST         7

/* A machine for the cases that need no host port */
static void q_up(H *h)
{
    memset(h, 0, sizeof(*h));
    h->fd = -1;
    h->qts = qtest_init("-machine j784s4-evm");
}

static void adv(H *h, int64_t ns)
{
    qtest_clock_step(h->qts, ns);
}

/*
 * A host packet for @to_port taken by the switch now: the doorbell, then
 * the host port's good-frame count rises (waited for in real time, the
 * virtual clock stands still).
 */
static void host_now(H *h, const uint8_t *f, size_t len, int to_port)
{
    uint32_t good = rd(h, CPSW1 + STATS(0) + ST_RXGOOD);

    host_queue(h, f, len, to_port);
    wr(h, RING_RT(TXCH) + RT_DB, 1);
    for (int i = 0; i < 4000 &&
         rd(h, CPSW1 + STATS(0) + ST_RXGOOD) == good; i++) {
        g_usleep(500);
    }
    g_assert_cmpuint(rd(h, CPSW1 + STATS(0) + ST_RXGOOD), ==, good + 1);
}

/* host_now() and 2 ms */
static void host_send(H *h, const uint8_t *f, size_t len, int to_port)
{
    host_now(h, f, len, to_port);
    adv(h, 2000000);
}

/* A frame @da <- @sa with an 8100h tag (@pcp, @vid) and EtherType @type */
static size_t tagged(uint8_t *f, const uint8_t *da, const uint8_t *sa,
                     unsigned pcp, unsigned vid, uint16_t type, size_t len)
{
    eth(f, da, sa, 0x8100, len);
    stw_be_p(f + 14, (pcp << 13) | vid);
    stw_be_p(f + 16, type);
    return len;
}

/* The ones' complement sum of the @n bytes at @p (FFFFh: a good header) */
static uint16_t ip_sum(const uint8_t *p, size_t n)
{
    uint32_t s = 0;

    for (size_t i = 0; i + 1 < n; i += 2) {
        s += lduw_be_p(p + i);
    }
    while (s >> 16) {
        s = (s & 0xffff) + (s >> 16);
    }
    return s;
}

/*
 * The IPv4 header (UDP, @src to @dst, time to live @ttl, a good header
 * checksum) at offset @o of the @len-byte frame @f
 */
static void ip4_at(uint8_t *f, size_t o, uint32_t src, uint32_t dst,
                   unsigned ttl, size_t len)
{
    memset(f + o, 0, 20);
    f[o] = 0x45;
    stw_be_p(f + o + 2, len - o);
    f[o + 8] = ttl;
    f[o + 9] = 17;
    stl_be_p(f + o + 12, src);
    stl_be_p(f + o + 16, dst);
    stw_be_p(f + o + 10, (uint16_t)~ip_sum(f + o, 20));
}

#define IP4(a, b, c, d) (((uint32_t)(a) << 24) | ((b) << 16) | ((c) << 8) | (d))

static const uint8_t bc[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

/* ---- CPSW1's CPTS ---- */

/* CPTS_EN in 64-bit mode, one count per ns (TS_ADD_VAL 3 at 250 MHz) */
static void cpts_up(H *h, uint32_t control)
{
    wr(h, CPSW1 + CPTS + CPTS_TS_ADD_VAL, 3);
    wr(h, CPSW1 + CPTS + CPTS_CONTROL, CPTS_EN_64 | control);
}

static bool cpts_empty(H *h)
{
    return !(rd(h, CPSW1 + CPTS + CPTS_INTSTAT_RAW) & 1);
}

/*
 * Pop the next event, which must be of @type: its 64-bit time stamp, its
 * EVENT_1 and EVENT_2 in *@ev1 and *@ev2 (if given).
 */
static uint64_t cpts_take(H *h, unsigned type, uint32_t *ev1, uint32_t *ev2)
{
    uint32_t ev[4];

    g_assert_true(cpts_pop(h, ev));
    g_assert_cmpuint((ev[1] >> 20) & 0xf, ==, type);
    if (ev1) {
        *ev1 = ev[1];
    }
    if (ev2) {
        *ev2 = ev[2];
    }
    return ev[0] | (uint64_t)ev[3] << 32;
}

/* The time by a software push (TS_PUSH, event type 0) */
static uint64_t cpts_now(H *h)
{
    wr(h, CPSW1 + CPTS + CPTS_TS_PUSH, 1);
    return cpts_take(h, EV_PUSH, NULL, NULL);
}

/* Generator @base (CPTS_GENF(n, 0) or CPTS_ESTF(n, 0)): compare, then LENGTH */
static void gen_start(H *h, uint32_t base, uint64_t at, uint32_t length)
{
    wr(h, CPSW1 + CPTS + base + GEN_COMP_HIGH, at >> 32);
    wr(h, CPSW1 + CPTS + base + GEN_COMP_LOW, (uint32_t)at);
    wr(h, CPSW1 + CPTS + base + GEN_LENGTH, length);
}

/*
 * Row 5 (TRM 12.2.1.1.4 Table 12-113, the clocks of MCU_CPSW0):
 * CPTS_RFT_CLK is the clock CTRLMMR_MCU_ENET_CLKSEL CPTS_CLKSEL selects
 * (sheet 76: reset Fh, MCU_SYSCLK0 / 2 = 500 MHz; 0h MAIN_PLL3_HSDIV1,
 * 250 MHz): MCU_CPSW0's CPTS counts TS_ADD_VAL + 1 per RCLK, so with
 * ADD_VAL 1 a millisecond is 1 000 000 counts at 500 MHz and 500 000 at
 * 250 MHz. CPPI_ICLK is 333 MHz (MCU_SYSCLK0 / 3): the ALE's ageing
 * interval is ALE_AGING_TIMER x 1 000 000 CPPI_ICLK periods, a thousandth
 * of it with PRESCALE_1_DISABLE (sheet 69 ALE_AGING_CTRL): a timer of
 * 1000 is 10^6 clocks, 3 ms at 333 MHz; the first pass frees an ageable
 * entry that was not touched. Main CPSW1's CPPI_ICLK is 200 MHz in the
 * model (TI gives no rate): 5 ms. The machine starts with the clocks
 * TI's R5 SPL sets (spl-standin), as tests/qtest/j784s4-clk-test.c, which
 * reads the same rates through TISCI.
 */
static uint64_t raw_now(QTestState *q, uint64_t cpts)
{
    uint64_t t;

    qtest_writel(q, cpts + CPTS_TS_PUSH, 1);
    g_assert_cmphex(qtest_readl(q, cpts + CPTS_INTSTAT_RAW) & 1, ==, 1);
    t = qtest_readl(q, cpts + CPTS_EVENT(0)) |
        (uint64_t)qtest_readl(q, cpts + CPTS_EVENT(3)) << 32;
    qtest_writel(q, cpts + CPTS_EVENT_POP, 1);
    return t;
}

/* Counts of the MCU_CPSW0 CPTS in 1 ms with CPTS_CLKSEL @sel */
static uint64_t mcu_cpts_ms(QTestState *q, uint32_t sel)
{
    const uint64_t cpts = MCU_CPSW0 + CPTS;
    uint64_t t;

    /* the TRM's order: the clock is selected while CPTS_EN is 0 */
    qtest_writel(q, cpts + CPTS_CONTROL, 0);
    qtest_writel(q, MCU_CTRL_MMR0 + MCU_ENET_CLKSEL, sel << 8);
    g_assert_cmphex(qtest_readl(q, MCU_CTRL_MMR0 + MCU_ENET_CLKSEL), ==,
                    sel << 8);
    qtest_writel(q, cpts + CPTS_TS_ADD_VAL, 1);
    qtest_writel(q, cpts + CPTS_CONTROL, CPTS_EN_64);
    t = raw_now(q, cpts);
    qtest_clock_step(q, 1000000);
    return raw_now(q, cpts) - t;
}

/* Is ALE entry @idx of the CPSW at @base an address entry (type 01)? */
static bool age_entry(QTestState *q, uint64_t base, int idx)
{
    qtest_writel(q, base + ALE + ALE_TBLCTL, idx);
    return ((qtest_readl(q, base + ALE + ALE_TBLW1) >> 28) & 3) == 1;
}

/* An ageable, untouched unicast entry (UNICAST_TYPE 01), then the timer */
static void age_start(QTestState *q, uint64_t base, int idx)
{
    qtest_writel(q, base + ALE + ALE_CONTROL, ALE_ENABLE);
    qtest_writel(q, base + ALE + ALE_TBLW0, 0x00000041);
    qtest_writel(q, base + ALE + ALE_TBLW1, 0x0200 | (1u << 28) | (1u << 30));
    qtest_writel(q, base + ALE + ALE_TBLW2, 1u << 2);
    qtest_writel(q, base + ALE + ALE_TBLCTL, TBLCTL_WRITE | idx);
    g_assert_true(age_entry(q, base, idx));
    qtest_writel(q, base + ALE + ALE_AGING_CTRL, (1u << 30) | 1000);
}

static void test_clocks(void)
{
    /* as /j784s4-clk/engine: the clocks TI's R5 SPL leaves, no kick lock */
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off,"
                               "spl-standin=on");
    uint64_t n;

    if (!qtest_readl(q, MCU_CPSW0)) {
        qtest_quit(q);
        g_test_skip("no MCU_CPSW0 (the SoC has no MCU UDMAP)");
        return;
    }
    g_assert_cmphex(qtest_readl(q, MCU_CTRL_MMR0 + MCU_ENET_CLKSEL), ==,
                    0xf00);
    n = mcu_cpts_ms(q, 0xf);            /* MCU_SYSCLK0 / 2: 500 MHz */
    g_assert_cmpuint(n, >=, 1000000);
    g_assert_cmpuint(n, <=, 1000004);
    n = mcu_cpts_ms(q, 0x0);            /* MAIN_PLL3_HSDIV1: 250 MHz */
    g_assert_cmpuint(n, >=, 500000);
    g_assert_cmpuint(n, <=, 500004);
    n = mcu_cpts_ms(q, 0xf);
    g_assert_cmpuint(n, >=, 1000000);
    g_assert_cmpuint(n, <=, 1000004);

    /* CPPI_ICLK 333 MHz: 10^6 clocks are 3 ms */
    age_start(q, MCU_CPSW0, 5);
    qtest_clock_step(q, 2900000);
    g_assert_true(age_entry(q, MCU_CPSW0, 5));
    qtest_clock_step(q, 200000);
    g_assert_false(age_entry(q, MCU_CPSW0, 5));
    /* main CPSW1 (200 MHz in the model): 5 ms */
    age_start(q, CPSW1, 5);
    qtest_clock_step(q, 4900000);
    g_assert_true(age_entry(q, CPSW1, 5));
    qtest_clock_step(q, 200000);
    g_assert_false(age_entry(q, CPSW1, 5));
    qtest_quit(q);
}

/* ---- InterVLAN routing and the egress operations ---- */

/* Classifier @idx: POLICECFG0-4 @c and its egress operation @egressop */
static void classifier(H *h, int idx, const uint32_t c[5], uint32_t egressop)
{
    for (int k = 0; k < 8; k++) {
        wr(h, CPSW1 + ALE + ALE_POLICECFG(k), k < 5 ? c[k] : 0);
    }
    wr(h, CPSW1 + ALE + ALE_EGRESSOP, egressop);
    wr(h, CPSW1 + ALE + ALE_POLICETBLCTL, POL_WRITE_ENABLE | idx);
}

/*
 * Port 1's InterVLAN locations 0 and 1 (TI does not say which of them
 * egress opcode 1 names: both alike): destination @da, source @sa and
 * the operation word @d (sheet 69 PN_INTERVLAN_OPX_A-D).
 */
static void ivlan(H *h, const uint8_t *da, const uint8_t *sa, uint32_t d)
{
    for (int loc = 0; loc < 2; loc++) {
        wr(h, CPSW1 + P1 + PN_IVLAN_PTR, loc);
        wr(h, CPSW1 + P1 + PN_IVLAN(0), ldl_le_p(da));
        wr(h, CPSW1 + P1 + PN_IVLAN(1), lduw_le_p(da + 4) |
           ((uint32_t)lduw_le_p(sa) << 16));
        wr(h, CPSW1 + P1 + PN_IVLAN(2), ldl_le_p(sa + 2));
        wr(h, CPSW1 + P1 + PN_IVLAN(3), d);
    }
}

/*
 * Rows 24 and 102 (TRM 12.2.1.2.6.1.7.1, 12.2.1.2.8.5): the host sets up
 * an ALE classifier tied to an egress operation; a match
 * sends the frame to the egress opcode's destination ports, each doing
 * the operation of its InterVLAN location: the destination and source
 * address replaced, the VLAN ID replaced (a tag added to an untagged
 * frame), the tag removed, the time to live decremented with the IPv4
 * header checksum kept right. With the time-to-live check a frame whose
 * time to live is 0 or 1 gets no egress opcode and goes on "as if the
 * route is not setup". Egress opcode FFh swaps the source and
 * destination addresses (sheet 69 ALE_OAM_LB_CTRL).
 *
 * Here the route is from the host port (classifier 0 matches port 0) to
 * port 1, the frames come from the host for the ALE to look up
 * (TO_PORT 0); their destination 02:..:a1 is unknown, so an unrouted one
 * is flooded to port 1 as it came. The first parts run VLAN unaware (no
 * tag edit but the route's own); the last one VLAN aware, CPSW_CONTROL
 * VLAN_AWARE and ALE_CONTROL ALE_VLAN_AWARE both set (TRM
 * 12.2.1.2.6.1.13-14), from VLAN 100 into VLAN 123h. The port-1-to-host
 * direction of the time-to-live check is /j784s4-cpsw-doc-behav/ttl.
 */
static void test_intervlan(void)
{
    const uint32_t from_host[5] = { POL_PORT_MEN | POL_PORT_NUM(0) };
    H h;
    uint8_t f[128], b[2048], gw[6], hm[6], rdm[6], rsm[6];
    int n;

    g_assert_true(h_up(&h, 4));
    mac(gw, 0x02, 0xa1);
    mac(hm, 0x02, 0xa0);
    mac(rdm, 0x0a, 0xd0);
    mac(rsm, 0x0a, 0x50);

    /* the locations are read back through the pointer */
    ivlan(&h, rdm, rsm, IVLAN_REPLACE_DA_SA | IVLAN_REPLACE_VID |
          IVLAN_DEC_TTL | 0x123);
    wr(&h, CPSW1 + P1 + PN_IVLAN(3), 0);        /* location 1's D */
    wr(&h, CPSW1 + P1 + PN_IVLAN_PTR, 0);
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_IVLAN(3)), ==,
                    IVLAN_REPLACE_DA_SA | IVLAN_REPLACE_VID | IVLAN_DEC_TTL |
                    0x123);
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_IVLAN(0)), ==, ldl_le_p(rdm));
    wr(&h, CPSW1 + P1 + PN_IVLAN_PTR, 1);
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_IVLAN(3)), ==, 0);
    ivlan(&h, rdm, rsm, IVLAN_REPLACE_DA_SA | IVLAN_REPLACE_VID |
          IVLAN_DEC_TTL | 0x123);

    /* routed: addresses replaced, a tag with VID 123h added, TTL 64 -> 63 */
    classifier(&h, 0, from_host, (1u << 24) | EGRESS_TTL_CHECK | 0x2);
    eth(f, gw, hm, 0x0800, 60);
    ip4_at(f, 14, IP4(192, 168, 1, 1), IP4(192, 168, 2, 2), 64, 60);
    host_send(&h, f, 60, 0);
    n = sock_recv(&h, b, sizeof(b));
    g_assert_cmpint(n, ==, 64);
    g_assert_cmpmem(b, 6, rdm, 6);
    g_assert_cmpmem(b + 6, 6, rsm, 6);
    g_assert_cmphex(lduw_be_p(b + 12), ==, 0x8100);
    g_assert_cmphex(lduw_be_p(b + 14), ==, 0x0123);
    g_assert_cmphex(lduw_be_p(b + 16), ==, 0x0800);
    g_assert_cmpuint(b[18 + 8], ==, 63);
    g_assert_cmphex(ip_sum(b + 18, 20), ==, 0xffff);
    g_assert_cmpmem(b + 18 + 12, 8, f + 14 + 12, 8);    /* the addresses */
    g_assert_cmpint(sock_count(&h), ==, 0);

    /* time to live 1 and 0: no egress opcode, flooded as it came */
    for (unsigned ttl = 0; ttl < 2; ttl++) {
        eth(f, gw, hm, 0x0800, 60);
        ip4_at(f, 14, IP4(192, 168, 1, 1), IP4(192, 168, 2, 2), ttl, 60);
        host_send(&h, f, 60, 0);
        n = sock_recv(&h, b, sizeof(b));
        g_assert_cmpint(n, ==, 60);
        g_assert_cmpmem(b, 60, f, 60);
    }

    /* a tagged frame: the VLAN ID replaced, its priority kept */
    ivlan(&h, rdm, rsm, IVLAN_REPLACE_VID | 0x234);
    classifier(&h, 0, from_host, (1u << 24) | 0x2);
    tagged(f, gw, hm, 3, 5, 0x88b5, 64);
    host_send(&h, f, 64, 0);
    n = sock_recv(&h, b, sizeof(b));
    g_assert_cmpint(n, ==, 64);
    g_assert_cmpmem(b, 12, f, 12);
    g_assert_cmphex(lduw_be_p(b + 12), ==, 0x8100);
    g_assert_cmphex(lduw_be_p(b + 14), ==, (3u << 13) | 0x234);
    g_assert_cmpmem(b + 16, 48, f + 16, 48);

    /* DEST_FORCE_UNTAGGED_EGRESS: the tag removed */
    ivlan(&h, rdm, rsm, IVLAN_UNTAG);
    host_send(&h, f, 64, 0);
    n = sock_recv(&h, b, sizeof(b));
    g_assert_cmpint(n, ==, 60);
    g_assert_cmpmem(b, 12, f, 12);
    g_assert_cmpmem(b + 12, 48, f + 16, 48);

    /* egress opcode FFh: source and destination swapped */
    classifier(&h, 0, from_host, (0xffu << 24) | 0x2);
    eth(f, gw, hm, 0x88b5, 60);
    host_send(&h, f, 60, 0);
    n = sock_recv(&h, b, sizeof(b));
    g_assert_cmpint(n, ==, 60);
    g_assert_cmpmem(b, 6, hm, 6);
    g_assert_cmpmem(b + 6, 6, gw, 6);
    g_assert_cmpmem(b + 12, 48, f + 12, 48);

    /*
     * VLAN aware, the host in VLAN 100 (P0 PORT_VLAN): an untagged host
     * frame is routed out of port 1 in VLAN 123h
     */
    wr(&h, CPSW1 + NU + NU_CONTROL,
       NU_P0_ENABLE | NU_P0_RX_PAD | NU_P0_TX_CRC_REMOVE | NU_VLAN_AWARE);
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE | ALE_VLAN_AWARE);
    ale_vlan(&h, 30, 100, 0x3, 0);
    wr(&h, CPSW1 + P0 + PN_PORT_VLAN, 100);
    wr(&h, CPSW1 + P1 + PN_PORT_VLAN, 100);
    ivlan(&h, rdm, rsm, IVLAN_REPLACE_DA_SA | IVLAN_REPLACE_VID |
          IVLAN_DEC_TTL | 0x123);
    classifier(&h, 0, from_host, (1u << 24) | EGRESS_TTL_CHECK | 0x2);
    eth(f, gw, hm, 0x0800, 60);
    ip4_at(f, 14, IP4(192, 168, 1, 1), IP4(192, 168, 2, 2), 9, 60);
    host_send(&h, f, 60, 0);
    n = sock_recv(&h, b, sizeof(b));
    g_assert_cmpint(n, ==, 64);
    g_assert_cmpmem(b, 6, rdm, 6);
    g_assert_cmpmem(b + 6, 6, rsm, 6);
    g_assert_cmphex(lduw_be_p(b + 12), ==, 0x8100);
    g_assert_cmphex(lduw_be_p(b + 14) & 0xfff, ==, 0x123);
    g_assert_cmphex(lduw_be_p(b + 16), ==, 0x0800);
    g_assert_cmpuint(b[18 + 8], ==, 8);
    g_assert_cmphex(ip_sum(b + 18, 20), ==, 0xffff);
    h_end(&h);
}

/* ---- the classifiers' match fields ---- */

/* Classifier @idx's thread (THREADMAPCTL CLASSINDEX, THREADMAPVAL) */
static void class_thread(H *h, int idx, unsigned thread)
{
    wr(h, CPSW1 + ALE + ALE_THREADMAPCTL, idx);
    wr(h, CPSW1 + ALE + ALE_THREADMAPVAL, THREAD_EN | thread);
}

/* The classifiers hit since the last call (POLICEHSTAT POL_HIT), bit i */
static unsigned class_hits(H *h)
{
    unsigned m = 0;

    for (int i = 0; i < 8; i++) {
        wr(h, CPSW1 + ALE + ALE_POLICETESTCTL, i);
        if (rd(h, CPSW1 + ALE + ALE_POLICEHSTAT) & (1u << 31)) {
            m |= 1u << i;
        }
    }
    wr(h, CPSW1 + ALE + ALE_POLICETESTCTL, 1u << 31);   /* CLRALL_HIT */
    return m;
}

/*
 * A frame into port 1: the classifiers it hit in *@hits and the flow the
 * host got it on, less P0 FLOW_ID_OFFSET (its thread); -1 if the host
 * got none.
 */
static int classify(H *h, const uint8_t *f, size_t len, unsigned *hits)
{
    int flow = -1;

    class_hits(h);
    sock_send(h, f, len);
    *hits = class_hits(h);
    if (host_rx(h, NULL, 0, &flow) < 0) {
        return -1;
    }
    return flow - FLOW0;
}

/*
 * Row 30 (TRM 12.2.1.2.6.1.10): the policer engines as classifiers. Each
 * of the eight entries matches on the fields it enables: the receive
 * port, the priority, and through an ALE table index the ONU (an OUI
 * entry against the source address in the model), the destination and
 * the source address entry, the VLAN entry, the EtherType entry and the
 * IPv4 source and destination entries with their ignored low bits ("full
 * CIDR masking"). A frame may match several: every match is recorded
 * (POLICEHSTAT), and the highest matching entry with a thread gives the
 * host flow (THREADMAPVAL; P0 FLOW_ID_OFFSET + thread). Frames come in
 * on port 1 for the host (broadcast, or the host's address entry).
 * Classifiers 0-6, threads 1-7: port 1; priority 5; ONU entry 23
 * (02:11:22); destination entry 24; source entry 25; EtherType entry 20
 * (0800h); IPv4 source entry 21 (10.0.0.0/24) with destination entry 22
 * (10.0.1.2). Classifier 7 is port 0 (never a port 1 frame), then VLAN
 * entry 30 (VLAN 100, VLAN aware with both VLAN_AWARE bits) with thread
 * 9. Not here: the outer VLAN and the IPv6 address matches.
 */
static void test_classify(void)
{
    static const uint32_t cls[8][5] = {
        { POL_PORT_MEN | POL_PORT_NUM(1) },
        { (1u << 19) | (5u << 16) },                /* PRI_MEN, PRI_VAL */
        { (1u << 15) | 23 },                        /* ONU_MEN, ONU_INDEX */
        { 0, (1u << 31) | (24u << 16) },            /* DST_MEN, DST_INDEX */
        { 0, (1u << 15) | 25 },                     /* SRC_MEN, SRC_INDEX */
        { 0, 0, 0, (1u << 31) | (20u << 16) },      /* ETHERTYPE */
        { 0, 0, 0, (1u << 15) | 21, (1u << 31) | (22u << 16) },  /* IPs */
        { POL_PORT_MEN | POL_PORT_NUM(0) },
    };
    static const uint32_t vlan100[5] = { 0, 0, (1u << 15) | 30 };
    static const uint8_t oui[3] = { 0x02, 0x11, 0x22 };
    H h;
    uint8_t f[128], hm[6], x1[6], x7[6], x9[6];
    unsigned hits;
    int t;

    g_assert_true(h_up(&h, 4));
    mac(hm, 0x02, 0xa0);
    mac(x9, 0x02, 0x09);
    mac(x1, 0x02, 0x41);            /* 02:11:22:00:00:41, entry 25 */
    x1[1] = 0x11;
    x1[2] = 0x22;
    memcpy(x7, x1, 6);              /* the same OUI, no entry */
    x7[5] = 0x07;
    ale_write(&h, 20, 0x0800, 1u << 28, 0);             /* EtherType */
    ale_write(&h, 21, IP4(10, 0, 0, 0), 2u << 28, 8u << 1); /* IGNMBITS 8 */
    ale_write(&h, 22, IP4(10, 0, 1, 2), 2u << 28, 0);
    ale_oui(&h, 23, oui);
    ale_uc(&h, 24, hm, -1, 0, false, false);
    ale_uc(&h, 25, x1, -1, 1, false, false);
    /*
     * ENABLE_OUI_DENY clear: a frame whose source matches an OUI entry is
     * not given to the host unless its destination is supervisory (TRM
     * 12.2.1.2.6.1.3, egress process 12.2.1.2.6.1.12.3). The broadcast
     * address as a supervisory multicast entry (SUPER 65, PORT_MASK 67:66
     * = host) lets the 02:11:22 sources' broadcasts reach the host.
     */
    ale_write(&h, 26, 0xffffffffu, 0xffffu | (1u << 28), 2u | (1u << 2));
    for (int i = 0; i < 8; i++) {
        classifier(&h, i, cls[i], 0);
        class_thread(&h, i, i + 1);
    }

    /* an untagged broadcast of another type from an unknown station */
    t = classify(&h, f, eth(f, bc, x9, 0x88b5, 60), &hits);
    g_assert_cmphex(hits, ==, 0x01);
    g_assert_cmpint(t, ==, 1);
    /* priority 5 (a priority tag) */
    t = classify(&h, f, tagged(f, bc, x9, 5, 0, 0x88b5, 64), &hits);
    g_assert_cmphex(hits, ==, 0x03);
    g_assert_cmpint(t, ==, 2);
    t = classify(&h, f, tagged(f, bc, x9, 4, 0, 0x88b5, 64), &hits);
    g_assert_cmphex(hits, ==, 0x01);
    g_assert_cmpint(t, ==, 1);
    /* the OUI of the source address */
    t = classify(&h, f, eth(f, bc, x7, 0x88b5, 60), &hits);
    g_assert_cmphex(hits, ==, 0x05);
    g_assert_cmpint(t, ==, 3);
    /* the destination address entry */
    t = classify(&h, f, eth(f, hm, x9, 0x88b5, 60), &hits);
    g_assert_cmphex(hits, ==, 0x09);
    g_assert_cmpint(t, ==, 4);
    /* the source address entry (and its OUI) */
    t = classify(&h, f, eth(f, bc, x1, 0x88b5, 60), &hits);
    g_assert_cmphex(hits, ==, 0x15);
    g_assert_cmpint(t, ==, 5);
    /* EtherType 0800h; the addresses 192.168.x.x match no IPv4 entry */
    eth(f, bc, x9, 0x0800, 60);
    ip4_at(f, 14, IP4(192, 168, 1, 1), IP4(192, 168, 2, 2), 64, 60);
    t = classify(&h, f, 60, &hits);
    g_assert_cmphex(hits, ==, 0x21);
    g_assert_cmpint(t, ==, 6);
    /* 10.0.0.77 is in 10.0.0.0/24, 10.0.1.2 the destination entry */
    ip4_at(f, 14, IP4(10, 0, 0, 77), IP4(10, 0, 1, 2), 64, 60);
    t = classify(&h, f, 60, &hits);
    g_assert_cmphex(hits, ==, 0x61);
    g_assert_cmpint(t, ==, 7);
    /* both must hold: another destination, a source outside the /24 */
    ip4_at(f, 14, IP4(10, 0, 0, 77), IP4(10, 0, 1, 3), 64, 60);
    t = classify(&h, f, 60, &hits);
    g_assert_cmphex(hits, ==, 0x21);
    g_assert_cmpint(t, ==, 6);
    ip4_at(f, 14, IP4(10, 0, 1, 77), IP4(10, 0, 1, 2), 64, 60);
    t = classify(&h, f, 60, &hits);
    g_assert_cmphex(hits, ==, 0x21);
    g_assert_cmpint(t, ==, 6);
    /*
     * one frame, every field: classifiers 0-6 all hit, the highest's
     * thread. Its source has the OUI, so the host's address entry is made
     * supervisory (BLOCK and SECURE) for the host to get it.
     */
    ale_uc(&h, 24, hm, -1, 0, true, true);
    tagged(f, hm, x1, 5, 0, 0x0800, 64);
    ip4_at(f, 18, IP4(10, 0, 0, 77), IP4(10, 0, 1, 2), 64, 64);
    t = classify(&h, f, 64, &hits);
    g_assert_cmphex(hits, ==, 0x7f);
    g_assert_cmpint(t, ==, 7);

    ale_uc(&h, 24, hm, -1, 0, false, false);
    ale_write(&h, 26, 0, 0, 0);

    /* the VLAN entry: VLAN aware, VLAN 100 of both ports */
    wr(&h, CPSW1 + NU + NU_CONTROL,
       NU_P0_ENABLE | NU_P0_RX_PAD | NU_P0_TX_CRC_REMOVE | NU_VLAN_AWARE);
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE | ALE_VLAN_AWARE);
    ale_vlan(&h, 30, 100, 0x3, 0);
    ale_vlan(&h, 31, 101, 0x3, 0);
    classifier(&h, 7, vlan100, 0);
    class_thread(&h, 7, 9);
    t = classify(&h, f, tagged(f, bc, x9, 0, 100, 0x88b5, 64), &hits);
    g_assert_cmphex(hits, ==, 0x81);
    g_assert_cmpint(t, ==, 9);
    t = classify(&h, f, tagged(f, bc, x9, 0, 101, 0x88b5, 64), &hits);
    g_assert_cmphex(hits, ==, 0x01);
    g_assert_cmpint(t, ==, 1);
    h_end(&h);
}

/* ---- EST ---- */

/*
 * Host frames get their switch priority from their tag (P0 CONTROL
 * RX_REMAP_VLAN, TRM 12.2.1.2.6.3) and port 1 maps it one to one.
 */
static void est_ports(H *h)
{
    wr(h, CPSW1 + P0 + PN_CONTROL, P0_RX_REMAP_VLAN);
    wr(h, CPSW1 + P1 + PN_TX_PRI_MAP, 0x76543210);
}

/* A host frame of switch priority @pri directed to port 1, taken now */
static void est_host(H *h, unsigned pri)
{
    uint8_t f[64];
    uint8_t sa[6];

    mac(sa, 0x02, 0x01);
    tagged(f, bc, sa, pri, 5, 0x88b5, 64);
    host_now(h, f, 64, 1);
}

/* Port 1's priorities holding a frame (FIFO_STATUS TX_PRI_ACTIVE) */
static uint32_t est_held(H *h)
{
    return rd(h, CPSW1 + P1 + PN_FIFO_STATUS) & 0xff;
}

static bool est_bufact(H *h)
{
    return rd(h, CPSW1 + P1 + PN_FIFO_STATUS) & FIFO_EST_BUFACT;
}

static void est_on(H *h, bool on)
{
    wr(h, CPSW1 + NU + NU_CONTROL,
       NU_P0_ENABLE | NU_P0_RX_PAD | NU_P0_TX_CRC_REMOVE |
       (on ? NU_EST_ENABLE : 0));
}

/*
 * Row 52 (TRM 12.2.1.2.6.8.1-4): the fetch RAM has 128 locations for
 * port 1, each a 14-bit count and an 8-bit allow; a command holds its
 * allow for its count of wireside clocks (bytes at 1 Gb/s, nibbles at
 * 10/100); nothing leaves while the allow is zero; a zero count ends the
 * list. With two buffers (EST_ONEBUF 0) EST_BUFSEL is taken at the next
 * cycle start and FIFO_STATUS EST_BUFACT shows the buffer in use.
 *
 * No ESTF runs here (the model then repeats the list from the moment EST
 * was enabled; estf has the generator and the zero count held to the
 * cycle's end). Buffer 0: 1000 clocks priority 0, 1000 nothing, 1000
 * priority 1 (8 us each at 1 Gb/s: a 24 us cycle); buffer 1: 2000
 * clocks priority 2 (16 us).
 */
static void test_est_fetch(void)
{
    H h;

    g_assert_true(h_up(&h, 4));
    est_ports(&h);
    wr(&h, CPSW1 + FETCH(1, 127), 0xffffffff);
    g_assert_cmphex(rd(&h, CPSW1 + FETCH(1, 127)), ==, 0x3fffff);
    wr(&h, CPSW1 + FETCH(1, 127), 0);
    wr(&h, CPSW1 + FETCH(1, 0), (1000u << 8) | 0x01);
    wr(&h, CPSW1 + FETCH(1, 1), (1000u << 8) | 0x00);
    wr(&h, CPSW1 + FETCH(1, 2), (1000u << 8) | 0x02);
    wr(&h, CPSW1 + FETCH(1, 3), 0);
    wr(&h, CPSW1 + FETCH(1, 64), (2000u << 8) | 0x04);
    wr(&h, CPSW1 + FETCH(1, 65), 0);
    g_assert_cmphex(rd(&h, CPSW1 + FETCH(1, 2)), ==, (1000u << 8) | 0x02);
    g_assert_cmphex(rd(&h, CPSW1 + FETCH(1, 64)), ==, (2000u << 8) | 0x04);
    wr(&h, CPSW1 + P1 + PN_CONTROL, PN_EST_PORT_EN);
    est_on(&h, true);                           /* t = 0 */

    /* 0-8 us: priority 0 only */
    est_host(&h, 1);
    g_assert_cmpint(sock_count(&h), ==, 0);
    g_assert_cmphex(est_held(&h), ==, 0x02);
    est_host(&h, 0);
    g_assert_cmpint(sock_count(&h), ==, 1);
    adv(&h, 7992);
    g_assert_cmpint(sock_count(&h), ==, 0);
    /* 8-16 us: a zero allow, nothing leaves */
    adv(&h, 8);
    g_assert_cmpint(sock_count(&h), ==, 0);
    est_host(&h, 0);
    g_assert_cmpint(sock_count(&h), ==, 0);
    g_assert_cmphex(est_held(&h), ==, 0x03);
    adv(&h, 7992);
    g_assert_cmpint(sock_count(&h), ==, 0);
    /* 16-24 us: priority 1 */
    adv(&h, 8);
    g_assert_cmpint(sock_count(&h), ==, 1);
    g_assert_cmphex(est_held(&h), ==, 0x01);
    adv(&h, 7992);
    g_assert_cmpint(sock_count(&h), ==, 0);
    /* 24 us: the zero count ended the list, the cycle starts again */
    adv(&h, 8);
    g_assert_cmpint(sock_count(&h), ==, 1);
    g_assert_cmphex(est_held(&h), ==, 0);
    g_assert_false(est_bufact(&h));

    /* EST_BUFSEL 1 during the cycle: buffer 1 from the next cycle start */
    wr(&h, CPSW1 + P1 + PN_EST_CONTROL, EST_BUFSEL);
    g_assert_false(est_bufact(&h));
    est_host(&h, 2);
    g_assert_cmpint(sock_count(&h), ==, 0);
    g_assert_cmphex(est_held(&h), ==, 0x04);
    adv(&h, 23992);
    g_assert_cmpint(sock_count(&h), ==, 0);
    g_assert_false(est_bufact(&h));
    adv(&h, 8);                                /* 48 us */
    g_assert_cmpint(sock_count(&h), ==, 1);
    g_assert_true(est_bufact(&h));
    /* and back: buffer 1's cycle is 16 us */
    wr(&h, CPSW1 + P1 + PN_EST_CONTROL, 0);
    g_assert_true(est_bufact(&h));
    adv(&h, 15992);
    g_assert_true(est_bufact(&h));
    adv(&h, 8);                                /* 64 us */
    g_assert_false(est_bufact(&h));

    /*
     * 100 Mb/s (MAC_CONTROL GIG clear): a count is a nibble, 40 ns, so
     * buffer 0's parts are 40 us each and priority 1 leaves at 80 us
     */
    est_on(&h, false);
    wr(&h, CPSW1 + P1 + PN_MAC_CONTROL, MAC_GMII_EN | 1);   /* FULLDUPLEX */
    est_on(&h, true);                           /* t = 0 */
    est_host(&h, 1);
    g_assert_cmpint(sock_count(&h), ==, 0);
    adv(&h, 16000);                            /* open by now at 1 Gb/s */
    g_assert_cmpint(sock_count(&h), ==, 0);
    adv(&h, 63992);
    g_assert_cmpint(sock_count(&h), ==, 0);
    adv(&h, 8);                                /* 80 us */
    g_assert_cmpint(sock_count(&h), ==, 1);
    h_end(&h);
}

/*
 * Row 91 (TRM 12.2.1.2.7.12, 12.2.1.2.6.8): "EST operates on a repeating
 * time interval generated by the CPTS EST function generator": ESTF0 is
 * port 1's, programmed as a GENF (compare value, then LENGTH); its cycle
 * start starts the fetch list, and a zero count holds its allow to the
 * cycle's end (row 52). ESTF0 with a 100 us cycle (25000 RCLK periods of
 * 4 ns); the list: 1000 clocks priority 0 (8 us), then priority 1 with a
 * zero count. With LENGTH 0 the generator stops (the model then runs the
 * list by itself, from that moment).
 */
static void test_estf(void)
{
    H h;
    uint64_t c;

    g_assert_true(h_up(&h, 4));
    est_ports(&h);
    wr(&h, CPSW1 + FETCH(1, 0), (1000u << 8) | 0x01);
    wr(&h, CPSW1 + FETCH(1, 1), 0x02);
    wr(&h, CPSW1 + P1 + PN_CONTROL, PN_EST_PORT_EN);
    est_on(&h, true);
    cpts_up(&h, 0);
    c = cpts_now(&h) + 20000;
    gen_start(&h, CPTS_ESTF(0, 0), c, 25000);
    g_assert_cmphex(rd(&h, CPSW1 + CPTS + CPTS_ESTF(0, GEN_COMP_LOW)), ==,
                    (uint32_t)c);
    g_assert_cmphex(rd(&h, CPSW1 + CPTS + CPTS_ESTF(0, GEN_LENGTH)), ==,
                    25000);
    adv(&h, 20000);                            /* the first cycle starts */

    /* in the priority 0 window priority 1 waits 8 us */
    est_host(&h, 1);
    g_assert_cmpint(sock_count(&h), ==, 0);
    g_assert_cmphex(est_held(&h), ==, 0x02);
    adv(&h, 7992);
    g_assert_cmpint(sock_count(&h), ==, 0);
    adv(&h, 8);
    g_assert_cmpint(sock_count(&h), ==, 1);
    /* at 50 us priority 0 waits for the next ESTF cycle, at 100 us */
    adv(&h, 42000);
    est_host(&h, 0);
    g_assert_cmpint(sock_count(&h), ==, 0);
    g_assert_cmphex(est_held(&h), ==, 0x01);
    est_host(&h, 1);
    g_assert_cmpint(sock_count(&h), ==, 1);
    adv(&h, 49996);
    g_assert_cmpint(sock_count(&h), ==, 0);
    adv(&h, 4);
    g_assert_cmpint(sock_count(&h), ==, 1);
    g_assert_cmphex(est_held(&h), ==, 0);
    /* at 150 us (priority 1's part) LENGTH 0: priority 0 passes at once */
    adv(&h, 50000);
    wr(&h, CPSW1 + CPTS + CPTS_ESTF(0, GEN_LENGTH), 0);
    est_host(&h, 0);
    g_assert_cmpint(sock_count(&h), ==, 1);
    h_end(&h);
}

/* ---- the CPTS of a CPSW2G ---- */

/* An Annex F time sync frame (LTYPE 88F7h): PTP message type @mt, @seq */
static size_t sync_frame(uint8_t *f, unsigned mt, uint16_t seq)
{
    memset(f, 0, 60);
    f[0] = 0x02;
    f[5] = 0x99;
    f[6] = 0x02;
    f[11] = 0x98;
    stw_be_p(f + 12, 0x88f7);
    f[14] = mt;
    f[15] = 2;                      /* versionPTP */
    stw_be_p(f + 16, 44);           /* messageLength */
    f[18] = 0x2a;                   /* domainNumber, TS_DOMAIN_OFFSET 4 */
    stw_be_p(f + 14 + 30, seq);     /* sequenceId, TS_SEQ_ID_OFFSET 1Eh */
    return 60;
}

/*
 * Row 83 (TRM 12.2.1.2.7.2): the CPTS time stamps the frames of port 1
 * and decodes them: a time sync frame makes an Ethernet receive or
 * transmit event with its message type, sequence ID and domain, another
 * frame makes none; a software push (TS_PUSH) and a hardware push read
 * the time into the event FIFO (event types 0 and 3). No event while
 * CPTS_EN is 0. The hardware push is CPSW1's HW4 input, driven from its
 * own GENF1 through TIMESYNC_INTRTR0 (IN_19 to OUT_39): PORT_NUMBER 4,
 * only with HW4_TS_PUSH_EN.
 */
static void test_cpts_push(void)
{
    H h;
    uint8_t f[128], sa[6];
    uint64_t t1, t2, ts;
    uint32_t ev1, ev2;

    g_assert_true(h_up(&h, 4));
    wr(&h, CPSW1 + CPTS + CPTS_TS_PUSH, 1);
    g_assert_true(cpts_empty(&h));
    cpts_up(&h, CPTS_HW_PUSH_EN(4));
    t1 = cpts_now(&h);
    g_assert_true(cpts_empty(&h));
    adv(&h, 1000000);
    t2 = cpts_now(&h);
    g_assert_cmpuint(t2 - t1, >=, 1000000);
    g_assert_cmpuint(t2 - t1, <=, 1000004);

    /* the hardware push */
    wr(&h, TIMESYNC + MUXCNTL(39), MUX_INT_EN | 19);
    t1 = cpts_now(&h) + 1000;
    gen_start(&h, CPTS_GENF(1, 0), t1, 2500);   /* 10 us cycles */
    adv(&h, 1000);
    ts = cpts_take(&h, EV_HW, &ev1, NULL);
    g_assert_cmpuint((ev1 >> 24) & 0x1f, ==, 4);
    g_assert_cmpuint(ts, ==, t1);
    g_assert_true(cpts_empty(&h));
    adv(&h, 7000);                             /* the cycle's low half */
    wr(&h, CPSW1 + CPTS + CPTS_CONTROL, CPTS_EN_64);
    adv(&h, 4000);                             /* past the next rise */
    g_assert_true(cpts_empty(&h));
    wr(&h, CPSW1 + CPTS + CPTS_GENF(1, GEN_LENGTH), 0);

    /* Ethernet events: Annex F, message type 0 (Sync), receive and transmit */
    wr(&h, CPSW1 + P1 + PN_TS_SEQ_LTYPE, (0x1eu << 16) | 0x88f7);
    wr(&h, CPSW1 + P1 + PN_TS_CTL2, 4u << 16);
    wr(&h, CPSW1 + P1 + PN_TS_CTL, TS_MSG_EN(1) | TS_RX_F | TS_TX_F);
    t1 = cpts_now(&h);
    sock_send(&h, f, sync_frame(f, 0, 0x1234));
    ts = cpts_take(&h, EV_RX, &ev1, &ev2);
    t2 = cpts_now(&h);
    g_assert_cmphex(ev1 & 0x1f0fffff, ==, (1u << 24) | 0x1234);
    g_assert_cmphex(ev2 & 0xff, ==, 0x2a);
    g_assert_cmpuint(ts, >=, t1);
    g_assert_cmpuint(ts, <=, t2);
    /* a Follow_Up (type 8) is not enabled, another LTYPE is no time sync */
    sock_send(&h, f, sync_frame(f, 8, 0x1235));
    g_assert_true(cpts_empty(&h));
    mac(sa, 0x02, 0x98);
    sock_send(&h, f, eth(f, bc, sa, 0x88b5, 60));
    g_assert_true(cpts_empty(&h));

    t1 = cpts_now(&h);
    host_send(&h, f, sync_frame(f, 0, 0x4321), 1);
    g_assert_cmpint(sock_count(&h), ==, 1);
    ts = cpts_take(&h, EV_TX, &ev1, &ev2);
    t2 = cpts_now(&h);
    g_assert_cmphex(ev1 & 0x1f0fffff, ==, (1u << 24) | 0x4321);
    g_assert_cmphex(ev2 & 0xff, ==, 0x2a);
    g_assert_cmpuint(ts, >=, t1);
    g_assert_cmpuint(ts, <=, t2);
    host_send(&h, f, eth(f, bc, sa, 0x88b5, 60), 1);
    g_assert_cmpint(sock_count(&h), ==, 1);
    g_assert_true(cpts_empty(&h));
    h_end(&h);
}

/*
 * Row 89 (TRM 12.2.1.2.7.10): TS_SYNC follows the counter bit TS_SYNC_SEL
 * selects (1: bit 17, at one count per ns a 262144 ns period); it makes
 * no event, and the output follows the count two RCLK late
 * (11.1.2.7); with the bit already 1 when the select is written there is
 * no rising edge until the bit next goes to 1; select 0 is off. CPSW1's
 * TS_SYNC is TIMESYNC_INTRTR0 IN_39: routed to OUT_39, its rising edges
 * are HW4 pushes of the same CPTS, whose time stamps give the edge.
 */
static void test_cpts_sync(void)
{
    H h;
    uint64_t t1, t2;
    uint32_t ev1;

    q_up(&h);
    /* not routed: the edges make no event */
    cpts_up(&h, CPTS_HW_PUSH_EN(4) | CPTS_SYNC_SEL(1));
    adv(&h, 0x48000);
    g_assert_true(cpts_empty(&h));
    /* routed; the select written while bit 17 is 1 */
    wr(&h, CPSW1 + CPTS + CPTS_CONTROL, CPTS_EN_64 | CPTS_HW_PUSH_EN(4));
    wr(&h, TIMESYNC + MUXCNTL(39), MUX_INT_EN | 39);
    wr(&h, CPSW1 + CPTS + CPTS_TS_LOAD_HIGH, 0);
    wr(&h, CPSW1 + CPTS + CPTS_TS_LOAD_VAL, 0x30000);
    wr(&h, CPSW1 + CPTS + CPTS_TS_LOAD_EN, 1);
    wr(&h, CPSW1 + CPTS + CPTS_CONTROL,
       CPTS_EN_64 | CPTS_HW_PUSH_EN(4) | CPTS_SYNC_SEL(1));
    g_assert_true(cpts_empty(&h));
    adv(&h, 0x8000);                           /* ~38000h: still 1 */
    g_assert_true(cpts_empty(&h));
    adv(&h, 0x10000);                          /* ~48000h: 0 */
    g_assert_true(cpts_empty(&h));
    adv(&h, 0x20000);                          /* ~68000h: rose at 60000h */
    t1 = cpts_take(&h, EV_HW, &ev1, NULL);
    g_assert_cmpuint((ev1 >> 24) & 0x1f, ==, 4);
    /* 11.1.2.7: TS_SYNC two RCLK (8 counts) after the count */
    g_assert_cmphex(t1, >=, 0x60008);
    g_assert_cmphex(t1, <, 0x60010);
    g_assert_true(cpts_empty(&h));
    adv(&h, 0x20000);                          /* ~88000h: 0 */
    g_assert_true(cpts_empty(&h));
    adv(&h, 0x20000);                          /* ~a8000h: rose at a0000h */
    t2 = cpts_take(&h, EV_HW, NULL, NULL);
    g_assert_cmphex(t2 - t1, ==, 0x40000);
    g_assert_true(cpts_empty(&h));
    /* select 0: off */
    wr(&h, CPSW1 + CPTS + CPTS_CONTROL, CPTS_EN_64 | CPTS_HW_PUSH_EN(4));
    adv(&h, 0x80000);
    g_assert_true(cpts_empty(&h));
    qtest_quit(h.qts);
}

/* The next event: GENF0's rising edge as CPSW1's HW3 push, its time */
static uint64_t genf_rise(H *h)
{
    uint32_t ev1;
    uint64_t t = cpts_take(h, EV_HW, &ev1, NULL);

    g_assert_cmpuint((ev1 >> 24) & 0x1f, ==, 3);
    return t;
}

/*
 * Row 90 (TRM 12.2.1.2.7.11): GENFn starts when the counter reaches its
 * 64-bit compare value and then repeats every LENGTH RCLK periods (the
 * length is written last); the nudge changes one cycle by its two's
 * complement value, once, and reads 0 after; the PPM value adds one RCLK
 * period per PPM periods, or removes it with PPM_DIR; a GENF makes no
 * event. CPSW1's GENF0 is TIMESYNC_INTRTR0 IN_18: routed to OUT_38, its
 * rising edges are HW3 pushes of the same CPTS, whose time stamps give
 * each edge to the count (4 counts per RCLK period, 2500 periods: 10 us).
 */
static void test_cpts_genf(void)
{
    const uint32_t g = CPTS_GENF(0, 0);
    H h;
    uint64_t t0, t;

    q_up(&h);
    cpts_up(&h, CPTS_HW_PUSH_EN(3));
    /* not routed: no event */
    t0 = cpts_now(&h) + 1000;
    gen_start(&h, g, t0, 2500);
    adv(&h, 30000);
    g_assert_true(cpts_empty(&h));
    wr(&h, CPSW1 + CPTS + g + GEN_LENGTH, 0);
    /* routed: the first edge at the compare value M, then every 10 us */
    wr(&h, TIMESYNC + MUXCNTL(38), MUX_INT_EN | 18);
    t0 = cpts_now(&h) + 1000;
    gen_start(&h, g, t0, 2500);
    adv(&h, 1000);                             /* M */
    g_assert_cmpuint(genf_rise(&h), ==, t0);
    /* nudge FFh: the next cycle one RCLK period shorter, once */
    wr(&h, CPSW1 + CPTS + g + GEN_NUDGE, 0xff);
    adv(&h, 5000);
    g_assert_cmphex(rd(&h, CPSW1 + CPTS + g + GEN_NUDGE), ==, 0xff);
    adv(&h, 5100);                             /* M + 10100 */
    g_assert_cmpuint(genf_rise(&h), ==, t0 + 10000);
    g_assert_cmphex(rd(&h, CPSW1 + CPTS + g + GEN_NUDGE), ==, 0);
    adv(&h, 10000);                            /* M + 20100 */
    t = genf_rise(&h);
    g_assert_cmpuint(t, ==, t0 + 20000 - 4);
    /* nudge 01h: one longer */
    wr(&h, CPSW1 + CPTS + g + GEN_NUDGE, 0x01);
    adv(&h, 10000);                            /* M + 30100 */
    g_assert_cmpuint(genf_rise(&h), ==, t + 10000);
    adv(&h, 10000);                            /* M + 40100 */
    g_assert_cmpuint(genf_rise(&h), ==, t + 20000 + 4);
    adv(&h, 6000);                             /* the low half */
    wr(&h, CPSW1 + CPTS + g + GEN_LENGTH, 0);
    g_assert_true(cpts_empty(&h));
    /* PPM 1000: a 2500-period cycle gets 2 periods more */
    wr(&h, CPSW1 + CPTS + g + GEN_PPM_LOW, 1000);
    wr(&h, CPSW1 + CPTS + g + GEN_PPM_HIGH, 0);
    t0 = cpts_now(&h) + 1000;
    gen_start(&h, g, t0, 2500);
    adv(&h, 1000);
    g_assert_cmpuint(genf_rise(&h), ==, t0);
    adv(&h, 10100);
    g_assert_cmpuint(genf_rise(&h), ==, t0 + 10000 + 8);
    adv(&h, 6000);                             /* the low half */
    wr(&h, CPSW1 + CPTS + g + GEN_LENGTH, 0);
    /* PPM_DIR 1: 2 periods less */
    wr(&h, CPSW1 + CPTS + g + GEN_CONTROL, 1);
    t0 = cpts_now(&h) + 1000;
    gen_start(&h, g, t0, 2500);
    adv(&h, 1000);
    g_assert_cmpuint(genf_rise(&h), ==, t0);
    adv(&h, 10000);
    g_assert_cmpuint(genf_rise(&h), ==, t0 + 10000 - 8);
    qtest_quit(h.qts);
}

/*
 * A host packet as host_queue() with 4 protocol specific words (TRM
 * 10.1.2.2.1 PSWCNT, word 0 27:22; the words after the 48-byte
 * descriptor): RX Control Data Words 0-2 of TRM 12.2.1.2.8.2. Taken now,
 * then 2 ms.
 */
static void host_send_ps(H *h, const uint8_t *f, size_t len, int to_port,
                         const uint32_t *ps)
{
    uint32_t good = rd(h, CPSW1 + STATS(0) + ST_RXGOOD);
    uint64_t d = TXDESC(h->txi % 32);

    host_queue(h, f, len, to_port);
    qtest_writel(h->qts, d + 0, PD_TYPE_HOST | (4u << 22) | len);
    for (int k = 0; k < 4; k++) {
        qtest_writel(h->qts, d + 48 + 4 * k, ps[k]);
    }
    wr(h, RING_RT(TXCH) + RT_DB, 1);
    for (int i = 0; i < 4000 &&
         rd(h, CPSW1 + STATS(0) + ST_RXGOOD) == good; i++) {
        g_usleep(500);
    }
    g_assert_cmpuint(rd(h, CPSW1 + STATS(0) + ST_RXGOOD), ==, good + 1);
    adv(h, 2000000);
}

/*
 * Row 96 (TRM 12.2.1.2.7.15): a host packet whose RX Control Data Word 1
 * has TIMESTAMP_EN (bit 31; DOMAIN 27:20, MSG_TYPE 19:16, SEQUENCE_ID
 * 15:0, Figure 12-93) makes a host transmit event (type 7) when it
 * leaves a port with TS_TX_HOST_TS_EN (sheet 69 PN_TS_CTL bit 11): the
 * port number, the packet's own domain, message type and sequence ID,
 * and the time it left. No event without the port's enable or without
 * the packet's. (With EST time stamps: /j784s4-cpsw-doc-behav/est-host-ts.)
 */
static void test_host_tx_event(void)
{
    const uint32_t stamp[4] = { 0, (1u << 31) | (0x2au << 20) | (3u << 16) |
                                   0x4321 };
    const uint32_t plain[4] = { 0, (0x2au << 20) | (3u << 16) | 0x4322 };
    H h;
    uint8_t f[128], sa[6];
    uint64_t t1, t2, ts;
    uint32_t ev1, ev2;

    g_assert_true(h_up(&h, 4));
    cpts_up(&h, 0);
    mac(sa, 0x02, 0xa0);
    eth(f, bc, sa, 0x88b5, 60);

    host_send_ps(&h, f, 60, 1, stamp);          /* TS_TX_HOST_TS_EN clear */
    g_assert_cmpint(sock_count(&h), ==, 1);
    g_assert_true(cpts_empty(&h));

    wr(&h, CPSW1 + P1 + PN_TS_CTL, TS_TX_HOST_TS_EN);
    t1 = cpts_now(&h);
    host_send_ps(&h, f, 60, 1, stamp);
    g_assert_cmpint(sock_count(&h), ==, 1);
    ts = cpts_take(&h, EV_HOST, &ev1, &ev2);
    t2 = cpts_now(&h);
    g_assert_cmphex(ev1 & 0x1f0fffff, ==, (1u << 24) | (3u << 16) | 0x4321);
    g_assert_cmphex(ev2 & 0xff, ==, 0x2a);
    g_assert_cmpuint(ts, >=, t1);
    g_assert_cmpuint(ts, <=, t2);
    g_assert_true(cpts_empty(&h));

    host_send_ps(&h, f, 60, 1, plain);          /* TIMESTAMP_EN clear */
    g_assert_cmpint(sock_count(&h), ==, 1);
    g_assert_true(cpts_empty(&h));
    h_end(&h);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-k3-cpsw2g-cases/clocks", test_clocks);
    qtest_add_func("/ti-k3-cpsw2g-cases/intervlan", test_intervlan);
    qtest_add_func("/ti-k3-cpsw2g-cases/classify", test_classify);
    qtest_add_func("/ti-k3-cpsw2g-cases/est-fetch", test_est_fetch);
    qtest_add_func("/ti-k3-cpsw2g-cases/estf", test_estf);
    qtest_add_func("/ti-k3-cpsw2g-cases/cpts-push", test_cpts_push);
    qtest_add_func("/ti-k3-cpsw2g-cases/cpts-sync", test_cpts_sync);
    qtest_add_func("/ti-k3-cpsw2g-cases/cpts-genf", test_cpts_genf);
    qtest_add_func("/ti-k3-cpsw2g-cases/host-tx-event", test_host_tx_event);
    return g_test_run();
}
