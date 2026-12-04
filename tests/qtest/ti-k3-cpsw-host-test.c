/*
 * QTests for the TI K3 CPSW CPPI host port 0 registers (ti-k3-cpsw) of
 * the CPSW9G (main_cpsw0, 0x0c000000) and main CPSW1 (CPSW2G,
 * 0x0c200000), both on the main NAVSS UDMA:
 * P0 RX_MAXLEN, PORT_VLAN, RX_PRI_MAP, TX_PRI_MAP, CONTROL (DSCP enables
 * and the RX_REMAP bits), RX_DSCP_MAP and FLOW_ID_OFFSET, measured on
 * host traffic through the main NAVSS UDMA, as TI's Linux
 * (am65-cpsw-nuss.c) moves it.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Resets and offsets: TI's register workbook J784S4_Registers_Public_
 * 20250808.xlsx, sheets 69 (CPSW1) and 70 (cpsw_9xuss_j7am0), 202/210/211
 * (PSILCFG, RINGACC, UDMAP); behaviours: TRM SPRUJ52E 12.2.2.3.6.2-3
 * (packet, header and switch priorities, host ingress), 12.2.2.3.8.1
 * (flow of a frame to the host), 12.2.2.3.6.1.17 (VLAN egress). The UDMA
 * set-up (rings, channels, flows, TISCI PSIL_PAIR) follows the one of
 * tests/qtest/indep/cpsw-indep-host-test.c.
 *
 * -nic order (hw/arm/ti-j784s4.c): MCU_CPSW0, main CPSW1, CPSW9G ports
 * 1-8.
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include <sys/socket.h>
#include "libqtest.h"

#define NSLOT           10

#define CPSW9G          0x0C000000ULL
#define MAIN_CPSW1      0x0C200000ULL
#define NU_CONTROL      0x20004
#define   NU_CTL_VLAN_AWARE     (1u << 1)
#define   NU_CTL_P0_ENABLE      (1u << 2)
#define   NU_CTL_P0_RX_PAD      (1u << 14)
#define   NU_CTL_P0_TX_CRC_REMOVE (1u << 13)
#define NU_STAT_PORT_EN 0x20014
#define P0(off)         (0x21000 + (off))
#define P0_CONTROL      0x004
#define   P0_DSCP_IPV4_EN       (1u << 1)
#define   P0_DSCP_IPV6_EN       (1u << 2)
#define   P0_RX_REMAP_VLAN      (1u << 16)
#define   P0_RX_REMAP_DSCP_V4   (1u << 17)
#define   P0_RX_REMAP_DSCP_V6   (1u << 18)
#define P0_FLOW_ID_OFFSET 0x008
#define P0_PORT_VLAN    0x014
#define P0_TX_PRI_MAP   0x018
#define P0_RX_PRI_MAP   0x020
#define P0_RX_MAXLEN    0x024
#define P0_RX_DSCP_MAP(j) (0x120 + 4 * (j))
#define PN(n, off)      (0x22000 + 0x1000 * ((n) - 1) + (off))
#define PN_PORT_VLAN    0x014
#define PN_TX_PRI_MAP   0x018
#define PN_MAX_BLKS     0x008
#define PN_PRI_CTL      0x01c
#define PN_PRI_CIR(j)   (0x140 + 4 * (j))
#define PN_PRI_EIR(j)   (0x160 + 4 * (j))
#define PN_MAC_CONTROL  0x330
#define MAC_UP          0xa1    /* GMII_EN | GIG | FULLDUPLEX */
#define STATS(p)        (0x3A000 + 0x200 * (p))
#define ST_RXGOOD       0x000
#define ST_RXOVERSIZED  0x018
#define ST_ALE_DROP     0x028
#define ST_TX_PRI(k)    (0x180 + 4 * (k))

#define ALE(off)        (0x3E000 + (off))
#define ALE_CONTROL     0x008
#define   ALE_ENABLE            (1u << 31)
#define   ALE_CLEAR_TABLE       (1u << 30)
#define   ALE_VLAN_AWARE        (1u << 2)
#define ALE_TBLCTL      0x020
#define   TBLCTL_WRITE          (1u << 31)
#define ALE_TBLW2       0x034
#define ALE_TBLW1       0x038
#define ALE_TBLW0       0x03C
#define ALE_PORTCTL(p)  (0x040 + 4 * (p))
#define PORTSTATE_FORWARD 3

/* main NAVSS (TRM Table 2-1) */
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

/* TISCI on NAVSS0_SEC_PROXY_0, host 12 (A72_2): PSIL_PAIR */
#define SP_DATA         0x32c00000ULL
#define SP_RT           0x32400000ULL
#define SP_TX           13
#define SP_RX           11
#define TISCI_HOST      12
#define MSG_RM_PSIL_PAIR 0x1280
#define DEV_NAVSS0      280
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

/* One CPSW: base, PSI-L source thread, MAC ports, -nic slot of port 1 */
typedef struct Inst {
    uint64_t base;
    uint32_t thread;
    unsigned nports;
    unsigned slot1;
} Inst;

static const Inst cpsw9g = { CPSW9G, 0x4A00, 2, 2 };   /* ports 1-2 used */
static const Inst cpsw1 = { MAIN_CPSW1, 0x4640, 1, 1 };

typedef struct H {
    QTestState *qts;
    const Inst *in;
    int fd[NSLOT];
    unsigned txi, rxi;
} H;

/* -nic slot of MAC port @p (MCU_CPSW0, CPSW1, then CPSW9G ports 1-8) */
static int slot(H *h, unsigned p)
{
    return h->in->slot1 + p - 1;
}

static uint32_t rd(H *h, uint64_t a)
{
    return qtest_readl(h->qts, a);
}

static void wr(H *h, uint64_t a, uint32_t v)
{
    qtest_writel(h->qts, a, v);
}

static uint32_t crd(H *h, uint32_t off)
{
    return rd(h, h->in->base + off);
}

static void cwr(H *h, uint32_t off, uint32_t v)
{
    wr(h, h->in->base + off, v);
}

static void run(H *h, int n)
{
    for (int i = 0; i < n; i++) {
        qtest_clock_step(h->qts, 100000);
    }
}

/* Sockets on the instance's MAC ports, hub ports elsewhere. */
static void h_start(H *h, const Inst *in)
{
    g_autoptr(GString) cmd = g_string_new("-machine j784s4-evm"
        ",cpsw9g-port1-phy=none,cpsw9g-port2-phy=none -m 4G -nodefaults");
    int sv[NSLOT][2] = { { 0 } };

    memset(h, 0, sizeof(*h));
    h->in = in;
    for (int i = 0; i < NSLOT; i++) {
        h->fd[i] = -1;
        if (i >= (int)in->slot1 && i < (int)(in->slot1 + in->nports)) {
            g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv[i]), ==,
                            0);
            h->fd[i] = sv[i][0];
            g_string_append_printf(cmd, " -nic socket,id=nic%d,fd=%d", i,
                                   sv[i][1]);
        } else {
            g_string_append_printf(cmd, " -nic hubport,id=nic%d,hubid=%d", i,
                                   60 + i);
        }
    }
    h->qts = qtest_init(cmd->str);
    for (int i = 0; i < NSLOT; i++) {
        if (h->fd[i] >= 0) {
            close(sv[i][1]);
        }
    }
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
        run(h, 1);
    }
    return false;
}

static bool psil_pair(H *h, uint32_t src, uint32_t dst)
{
    uint32_t pl[3] = { DEV_NAVSS0, src, dst };

    return tisci(h, MSG_RM_PSIL_PAIR, pl, 3);
}

/*
 * The CPSW9G as TI's Linux brings it up for host traffic (port 0
 * enabled, CRC removed towards the host, statistics on, ALE cleared and
 * enabled, ports 0-2 forwarding, MACs 1-2 up), then the UDMA: Tx channel
 * TXCH to the CPSW's destination thread, Rx channel RXCH with flows
 * FLOW0..FLOW0+NFLOW-1 (destination tag low = flow id), 8 free
 * descriptors, P0 FLOW_ID_OFFSET = FLOW0.
 */
static void host_up(H *h, const Inst *in, uint32_t nuctl, uint32_t alectl)
{
    h_start(h, in);
    cwr(h, NU_CONTROL, NU_CTL_P0_ENABLE | NU_CTL_P0_RX_PAD |
        NU_CTL_P0_TX_CRC_REMOVE | nuctl);
    cwr(h, NU_STAT_PORT_EN, 0x1ff);
    for (unsigned p = 1; p <= in->nports; p++) {
        cwr(h, PN(p, PN_MAC_CONTROL), MAC_UP);
    }
    cwr(h, ALE(ALE_CONTROL), ALE_CLEAR_TABLE);
    cwr(h, ALE(ALE_CONTROL), ALE_ENABLE | alectl);
    for (unsigned p = 0; p <= in->nports; p++) {
        cwr(h, ALE(ALE_PORTCTL(p)), PORTSTATE_FORWARD);
    }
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
    for (int i = 0; i < 8; i++) {
        uint64_t d = RXDESC(i);

        qtest_memset(h->qts, d, 0, 0x100);
        qtest_writel(h->qts, d + 0, PD_TYPE_HOST);
        qtest_writel(h->qts, d + 8, R_FDQ);
        qtest_writel(h->qts, d + 36, RXBUFLEN);
        qtest_writel(h->qts, d + 40, (uint32_t)RXBUF(i));
        qtest_writel(h->qts, d + 44, (uint32_t)(RXBUF(i) >> 32));
        qtest_writeq(h->qts, RMEM(R_FDQ) + 8 * i, d);
    }
    wr(h, RING_RT(R_FDQ) + RT_DB, 8);
    wr(h, RCHAN(RXCH) + U_CFG, CFG_CHAN_TYPE_PKT | CFG_BURST_64 | 16);
    wr(h, RCHAN(RXCH) + U_CQ, R_RX);
    wr(h, RCHAN(RXCH) + U_RFLOW_RNG, (NFLOW << 16) | FLOW0);
    g_assert_true(psil_pair(h, UDMA_THREAD(TXCH), DST(in->thread)));
    g_assert_true(psil_pair(h, in->thread, DST(UDMA_THREAD(RXCH))));
    wr(h, TCHANRT(TXCH) + RT_PEER8, 1u << 31);
    wr(h, TCHANRT(TXCH) + RT_CTL, RT_EN);
    wr(h, RCHANRT(RXCH) + RT_PEER8, 1u << 31);
    wr(h, RCHANRT(RXCH) + RT_CTL, RT_EN);
    cwr(h, P0(P0_FLOW_ID_OFFSET), FLOW0);
}

/*
 * One host packet, TO_PORT @to_port (0: switched by the ALE), with 4 PS
 * words @ps (control words 0-2, TRM 12.2.2.3.8.2) unless NULL.
 */
#define PD_PSCNT(n)     ((uint32_t)(n) << 22)

static void host_send_ps(H *h, const uint8_t *f, size_t len, int to_port,
                         const uint32_t *ps)
{
    unsigned i = h->txi++;
    uint64_t d = TXDESC(i % 32), b = TXBUF(i % 32);

    qtest_memwrite(h->qts, b, f, len);
    qtest_memset(h->qts, d, 0, 0x100);
    qtest_writel(h->qts, d + 0, PD_TYPE_HOST | (ps ? PD_PSCNT(4) : 0) | len);
    qtest_writel(h->qts, d + 8, R_TXC);
    qtest_writel(h->qts, d + 12, to_port & 0xff);
    qtest_writel(h->qts, d + 24, (uint32_t)b);
    qtest_writel(h->qts, d + 28, (uint32_t)(b >> 32));
    qtest_writel(h->qts, d + 32, len);
    qtest_writel(h->qts, d + 36, len);
    qtest_writel(h->qts, d + 40, (uint32_t)b);
    qtest_writel(h->qts, d + 44, (uint32_t)(b >> 32));
    for (int k = 0; ps && k < 4; k++) {
        qtest_writel(h->qts, d + 48 + 4 * k, ps[k]);
    }
    qtest_writeq(h->qts, RMEM(TXCH) + 8 * (i % RING_N), d);
    wr(h, RING_RT(TXCH) + RT_DB, 1);
    g_assert_cmpuint(i, <, RING_N);         /* no completion ring pops */
    run(h, 20);
}

static void host_send(H *h, const uint8_t *f, size_t len, int to_port)
{
    host_send_ps(h, f, len, to_port, NULL);
}

static void sock_send(H *h, int sl, const uint8_t *f, size_t len)
{
    uint32_t be = cpu_to_be32(len);

    g_assert_cmpint(send(h->fd[sl], &be, 4, 0), ==, 4);
    g_assert_cmpint(send(h->fd[sl], f, len, 0), ==, (ssize_t)len);
    run(h, 20);
}

/*
 * One poll of a wait that began with @end the wall-time deadline (0:
 * none). The first WAIT_VPOLLS polls step 100 us of virtual time each,
 * as before; after them, what is still awaited is a socket frame or a
 * ring completion that runs on QEMU's main loop in wall time whenever
 * QEMU's process gets the CPU, which on a loaded host may be seconds:
 * so the bound is a generous wall-time deadline, not a count of polls
 * (as in ti-k3-cpsw-ports-test's wait_reg), and virtual time no longer
 * moves. False: give up.
 */
#define WAIT_VPOLLS         50
#define WAIT_S              60

static bool wait_poll(H *h, int i, gint64 end)
{
    if (i < WAIT_VPOLLS) {
        run(h, 1);
        return true;
    }
    if (g_get_monotonic_time() >= end) {
        return false;
    }
    g_usleep(1000);
    return true;
}

static int sock_wait(H *h, int sl, uint8_t *buf, size_t max, gint64 end)
{
    uint32_t be;

    for (int i = 0; ; i++) {
        ssize_t n = recv(h->fd[sl], &be, 4, MSG_DONTWAIT);

        if (n == 4) {
            uint32_t len = be32_to_cpu(be);

            g_assert_cmpuint(len, <=, max);
            g_assert_cmpint(recv(h->fd[sl], buf, len, MSG_WAITALL), ==,
                            len);
            return len;
        }
        if (!wait_poll(h, i, end)) {
            return -1;
        }
    }
}

/* A frame that should come from slot @sl, waited for; -1 if none. */
static int sock_recv(H *h, int sl, uint8_t *buf, size_t max)
{
    return sock_wait(h, sl, buf, max,
                     g_get_monotonic_time() + WAIT_S * G_TIME_SPAN_SECOND);
}

/*
 * A frame from slot @sl within 5 ms of virtual time; -1 if none. For
 * frames that must not come and for draining: not waited for longer.
 */
static int sock_peek(H *h, int sl, uint8_t *buf, size_t max)
{
    return sock_wait(h, sl, buf, max, 0);
}

static void drain(H *h)
{
    uint8_t b[RXBUFLEN];

    for (unsigned p = 1; p <= h->in->nports; p++) {
        while (sock_peek(h, slot(h, p), b, sizeof(b)) >= 0) {
            ;
        }
    }
}

/* The destination tag low byte (flow id, RFC sel 2) of the next frame. */
static int host_recv_flow(H *h)
{
    gint64 end = g_get_monotonic_time() + WAIT_S * G_TIME_SPAN_SECOND;
    uint64_t d;

    for (int i = 0; !ring_occ(h, R_RX); i++) {
        if (!wait_poll(h, i, end)) {
            return -1;
        }
    }
    d = ring_pop(h, R_RX, &h->rxi) & 0xffffffffffffULL;
    g_assert_cmpuint(h->rxi, <=, 8);        /* 8 free descriptors */
    return qtest_readl(h->qts, d + 12) & 0xff;
}

static size_t frame(uint8_t *f, const uint8_t *da, uint8_t sa_lo,
                    uint16_t type, size_t len)
{
    static const uint8_t sa[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0 };

    memset(f, 0, len);
    memcpy(f, da, 6);
    memcpy(f + 6, sa, 6);
    f[11] = sa_lo;
    stw_be_p(f + 12, type);
    for (size_t i = 14; i < len; i++) {
        f[i] = i;
    }
    return len;
}

static const uint8_t bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

/*
 * P0 RX_MAXLEN (sheet 70 0x21024, reset 5EEh): a host packet whose
 * length with the FCS is above it is dropped and counted in port 0's
 * RXOVERSIZEDFRAMES; at the limit it goes out.
 */
static void test_p0_rx_maxlen(gconstpointer data)
{
    const Inst *in = data;
    H h;
    uint8_t f[200], b[RXBUFLEN];

    host_up(&h, in, 0, 0);
    g_assert_cmphex(crd(&h, P0(P0_RX_MAXLEN)), ==, 0x5ee);
    frame(f, bcast, 1, 0x88b5, 150);
    host_send(&h, f, 150, 1);
    g_assert_cmpint(sock_recv(&h, slot(&h, 1), b, sizeof(b)), ==, 150);
    cwr(&h, P0(P0_RX_MAXLEN), 0xffffc000 | 153);    /* RX_MAXLEN 13:0 */
    g_assert_cmphex(crd(&h, P0(P0_RX_MAXLEN)), ==, 153);
    host_send(&h, f, 150, 1);
    g_assert_cmpint(sock_peek(&h, slot(&h, 1), b, sizeof(b)), ==, -1);
    g_assert_cmpuint(crd(&h, STATS(0) + ST_RXOVERSIZED), ==, 1);
    cwr(&h, P0(P0_RX_MAXLEN), 154);
    host_send(&h, f, 150, 1);
    g_assert_cmpint(sock_recv(&h, slot(&h, 1), b, sizeof(b)), ==, 150);
    g_assert_cmpuint(crd(&h, STATS(0) + ST_RXOVERSIZED), ==, 1);
    g_assert_cmpuint(crd(&h, STATS(0) + ST_RXGOOD), ==, 2);
    h_end(&h);
}

/*
 * P0 PORT_VLAN and RX_PRI_MAP in VLAN-aware mode (TRM 12.2.2.3.6.2-3,
 * 12.2.2.3.6.1.17): an untagged host frame belongs to PORT_VID, its
 * packet priority is PORT_PRI and its header priority RX_PRI_MAP of it;
 * it leaves a member port that is not force-untagged with a tag of
 * PORT_VID and that header priority. A PORT_VID without a VLAN entry
 * (unknown VLAN, UVLAN_MEMBER 0) drops it at the ALE.
 */
static void test_p0_port_vlan(gconstpointer data)
{
    const Inst *in = data;
    H h;
    uint8_t f[100], b[RXBUFLEN];
    uint32_t e[3] = { 0 };

    host_up(&h, in, NU_CTL_VLAN_AWARE, ALE_VLAN_AWARE);
    g_assert_cmphex(crd(&h, P0(P0_PORT_VLAN)), ==, 0);
    g_assert_cmphex(crd(&h, P0(P0_RX_PRI_MAP)), ==, 0x76543210);
    /* VLAN 5: ports 0-2 members, unregistered multicast flooding */
    e[1] = (2u << 28) | (5u << 16);             /* type VLAN, VID 5 */
    e[0] = 0x7 | (0x7 << 12);                   /* members, unreg mcast */
    e[1] |= 0x7 << 4;                           /* reg mcast (36) */
    cwr(&h, ALE(ALE_TBLW0), e[0]);
    cwr(&h, ALE(ALE_TBLW1), e[1]);
    cwr(&h, ALE(ALE_TBLW2), e[2]);
    cwr(&h, ALE(ALE_TBLCTL), TBLCTL_WRITE | 0);
    cwr(&h, P0(P0_PORT_VLAN), 5 | (3u << 13));
    cwr(&h, P0(P0_RX_PRI_MAP), 0x76546210);    /* 3 -> 6 */

    frame(f, bcast, 2, 0x88b5, 60);
    host_send(&h, f, 60, 0);
    for (unsigned p = 1; p <= in->nports; p++) {
        g_assert_cmpint(sock_recv(&h, slot(&h, p), b, sizeof(b)), ==, 64);
        g_assert_cmphex(lduw_be_p(b + 12), ==, 0x8100);
        g_assert_cmphex(lduw_be_p(b + 14), ==, (6u << 13) | 5);
        g_assert_cmphex(lduw_be_p(b + 16), ==, 0x88b5);
    }
    /* PORT_PRI 1: header priority 1 by the map */
    cwr(&h, P0(P0_PORT_VLAN), 5 | (1u << 13));
    host_send(&h, f, 60, 0);
    g_assert_cmpint(sock_recv(&h, slot(&h, 1), b, sizeof(b)), ==, 64);
    g_assert_cmphex(lduw_be_p(b + 14), ==, (1u << 13) | 5);
    drain(&h);
    /* VID 7 has no entry: dropped */
    cwr(&h, P0(P0_PORT_VLAN), 7);
    host_send(&h, f, 60, 0);
    for (unsigned p = 1; p <= in->nports; p++) {
        g_assert_cmpint(sock_peek(&h, slot(&h, p), b, sizeof(b)), ==, -1);
    }
    g_assert_cmpuint(crd(&h, STATS(0) + ST_ALE_DROP), ==, 1);
    h_end(&h);
}

/* One host broadcast; port 1's TX_PRI[@k] goes up by one. */
static void expect_tx_pri(H *h, const uint8_t *f, size_t len, unsigned k)
{
    uint32_t want = crd(h, STATS(1) + ST_TX_PRI(k)) + 1;

    host_send(h, f, len, 0);
    g_assert_cmpuint(crd(h, STATS(1) + ST_TX_PRI(k)), ==, want);
    drain(h);
}

/* An IPv4 (@v6 false) or IPv6 frame with DSCP @dscp. */
static size_t ip_frame(uint8_t *f, bool v6, unsigned dscp)
{
    frame(f, bcast, 3, v6 ? 0x86dd : 0x0800, 100);
    if (v6) {
        f[14] = 0x60 | ((dscp << 2) >> 4);
        f[15] = ((dscp << 2) & 0xf) << 4;
    } else {
        f[14] = 0x45;
        f[15] = dscp << 2;
    }
    return 100;
}

/*
 * P0 CONTROL and RX_DSCP_MAP (TRM 12.2.2.3.6.3, sheet 70 0x21004,
 * 0x21120): the switch priority of a host frame is the CPPI thread it
 * came on (0 here), unless RX_REMAP_VLAN (a tagged frame),
 * RX_REMAP_DSCP_V4 with DSCP_IPV4_EN (IPv4) or RX_REMAP_DSCP_V6 with
 * DSCP_IPV6_EN (IPv6) make it the packet priority: the tag's PCP, or the
 * DSCP through P0 RX_DSCP_MAP. Measured in port 1's ENET_PN_TX_PRI
 * counts, port 1's TX_PRI_MAP the identity.
 */
static void test_p0_control_remap(gconstpointer data)
{
    const Inst *in = data;
    H h;
    uint8_t f[100];

    host_up(&h, in, 0, 0);
    g_assert_cmphex(crd(&h, P0(P0_CONTROL)), ==, 0);
    /* tagged, PCP 4, VID 9 */
    frame(f, bcast, 4, 0x8100, 64);
    stw_be_p(f + 14, (4u << 13) | 9);
    stw_be_p(f + 16, 0x88b5);
    expect_tx_pri(&h, f, 64, 0);
    cwr(&h, P0(P0_CONTROL), P0_RX_REMAP_VLAN);
    g_assert_cmphex(crd(&h, P0(P0_CONTROL)), ==, P0_RX_REMAP_VLAN);
    expect_tx_pri(&h, f, 64, 4);
    cwr(&h, PN(1, PN_TX_PRI_MAP), 0x76523210);     /* 4 -> 2 at port 1 */
    expect_tx_pri(&h, f, 64, 2);
    cwr(&h, PN(1, PN_TX_PRI_MAP), 0x76543210);

    /* DSCP 10 -> 5 (word 1, nibble 2), DSCP 20 -> 3 (word 2, nibble 4) */
    cwr(&h, P0(P0_RX_DSCP_MAP(1)), 5u << 8);
    cwr(&h, P0(P0_RX_DSCP_MAP(2)), 3u << 16);
    g_assert_cmphex(crd(&h, P0(P0_RX_DSCP_MAP(1))), ==, 5u << 8);
    ip_frame(f, false, 10);
    expect_tx_pri(&h, f, 100, 0);                   /* no remap */
    cwr(&h, P0(P0_CONTROL), P0_DSCP_IPV4_EN);
    expect_tx_pri(&h, f, 100, 0);                   /* enable alone */
    cwr(&h, P0(P0_CONTROL), P0_DSCP_IPV4_EN | P0_RX_REMAP_DSCP_V4);
    expect_tx_pri(&h, f, 100, 5);
    cwr(&h, P0(P0_CONTROL), P0_RX_REMAP_DSCP_V4);
    expect_tx_pri(&h, f, 100, 0);                   /* DSCP not used */
    ip_frame(f, true, 20);
    cwr(&h, P0(P0_CONTROL), P0_DSCP_IPV6_EN | P0_RX_REMAP_DSCP_V6);
    expect_tx_pri(&h, f, 100, 3);
    cwr(&h, P0(P0_CONTROL), P0_DSCP_IPV4_EN | P0_RX_REMAP_DSCP_V4);
    expect_tx_pri(&h, f, 100, 0);                   /* V6 not enabled */
    h_end(&h);
}

/*
 * VLAN aware egress is CPSW_CONTROL VLAN_AWARE (TRM SPRUJ52E
 * 12.2.2.3.6.1.18-19, 12.2.2.3.6.4.1; CPSW2G 12.2.1.2.6.1.13-14,
 * 12.2.1.2.6.4.1): with it clear "transmit (egress) packets are not
 * modified on egress" even while the ALE looks up VLAN aware (TI's Linux
 * clears only CPSW_CONTROL's bit for DSA ports): an untagged host frame
 * of P0 PORT_VLAN 5 leaves untagged, a tagged one with its own PCP. With
 * the bit set the same frames leave tagged with VID 5 and with the header
 * priority (P0 RX_PRI_MAP of the PCP) as their PCP.
 */
static void test_p0_vlan_unaware_egress(gconstpointer data)
{
    const Inst *in = data;
    H h;
    uint8_t f[100], b[RXBUFLEN];
    uint32_t e[3] = { 0 };

    host_up(&h, in, 0, ALE_VLAN_AWARE);
    e[1] = (2u << 28) | (5u << 16);             /* type VLAN, VID 5 */
    e[0] = 0x7 | (0x7 << 12);                   /* members, unreg mcast */
    e[1] |= 0x7 << 4;                           /* reg mcast (36) */
    cwr(&h, ALE(ALE_TBLW0), e[0]);
    cwr(&h, ALE(ALE_TBLW1), e[1]);
    cwr(&h, ALE(ALE_TBLW2), e[2]);
    cwr(&h, ALE(ALE_TBLCTL), TBLCTL_WRITE | 0);
    cwr(&h, P0(P0_PORT_VLAN), 5 | (3u << 13));
    cwr(&h, P0(P0_RX_PRI_MAP), 0x76516210);    /* 3 -> 6, 4 -> 1 */

    for (int aware = 0; aware < 2; aware++) {
        cwr(&h, NU_CONTROL, NU_CTL_P0_ENABLE | NU_CTL_P0_RX_PAD |
            NU_CTL_P0_TX_CRC_REMOVE |
            (aware ? NU_CTL_VLAN_AWARE : 0));
        frame(f, bcast, 2, 0x88b5, 60);
        host_send(&h, f, 60, 0);
        for (unsigned p = 1; p <= in->nports; p++) {
            int n = sock_recv(&h, slot(&h, p), b, sizeof(b));

            if (aware) {
                g_assert_cmpint(n, ==, 64);
                g_assert_cmphex(lduw_be_p(b + 12), ==, 0x8100);
                g_assert_cmphex(lduw_be_p(b + 14), ==, (6u << 13) | 5);
                g_assert_cmphex(lduw_be_p(b + 16), ==, 0x88b5);
            } else {
                g_assert_cmpint(n, ==, 60);
                g_assert_cmphex(lduw_be_p(b + 12), ==, 0x88b5);
            }
        }
        /* tagged VID 5, PCP 4 */
        frame(f, bcast, 2, 0x8100, 64);
        stw_be_p(f + 14, (4u << 13) | 5);
        stw_be_p(f + 16, 0x88b5);
        host_send(&h, f, 64, 0);
        for (unsigned p = 1; p <= in->nports; p++) {
            g_assert_cmpint(sock_recv(&h, slot(&h, p), b, sizeof(b)), ==, 64);
            g_assert_cmphex(lduw_be_p(b + 12), ==, 0x8100);
            g_assert_cmphex(lduw_be_p(b + 14), ==,
                            ((aware ? 1u : 4u) << 13) | 5);
        }
    }
    h_end(&h);
}

/*
 * Rate limiting (TRM SPRUJ52E 12.2.2.3.6.6.1 CPPI port, 12.2.2.3.6.6.2
 * Ethernet ports; sheet 70 P0/PN PRI_CIR_REG_j, PRI_EIR_REG_j): a
 * priority with CIR not 0 is limited to CPPI_ICLK MHz x (CIR + EIR) /
 * 32768 Mbit/s (200 MHz in the model), 20 bytes of gap and preamble
 * counted with the frame and FCS; CIR 0 is not limited (EIR alone does
 * nothing). Port 1 priority 0 at CIR 82 + EIR 82 (1.0 Mbit/s): three
 * 60-byte host frames (64 with the FCS: 672 bits, 672 us each) leave at
 * 0, 672 and 1344 us, the host port taking all three at once. Then P0
 * thread 0 at CIR 164 alone: the host port takes one frame per 672 us
 * (the rest wait in the UDMAP), port 1 sends each as taken.
 */
static void rate_queue(H *h, const uint8_t *f, size_t len, int n)
{
    for (int k = 0; k < n; k++) {
        unsigned i = h->txi++;
        uint64_t d = TXDESC(i % 32), b = TXBUF(i % 32);

        g_assert_cmpuint(i, <, RING_N);
        qtest_memwrite(h->qts, b, f, len);
        qtest_memset(h->qts, d, 0, 0x100);
        qtest_writel(h->qts, d + 0, PD_TYPE_HOST | len);
        qtest_writel(h->qts, d + 8, R_TXC);
        qtest_writel(h->qts, d + 12, 1);        /* TO_PORT 1 */
        qtest_writel(h->qts, d + 24, (uint32_t)b);
        qtest_writel(h->qts, d + 28, (uint32_t)(b >> 32));
        qtest_writel(h->qts, d + 32, len);
        qtest_writel(h->qts, d + 36, len);
        qtest_writel(h->qts, d + 40, (uint32_t)b);
        qtest_writel(h->qts, d + 44, (uint32_t)(b >> 32));
        qtest_writeq(h->qts, RMEM(TXCH) + 8 * (i % RING_N), d);
    }
    wr(h, RING_RT(TXCH) + RT_DB, n);
}

static int rate_count(H *h)
{
    uint8_t b[RXBUFLEN];
    uint32_t be;
    int n = 0;

    while (recv(h->fd[slot(h, 1)], &be, 4, MSG_DONTWAIT) == 4) {
        uint32_t len = be32_to_cpu(be);

        g_assert_cmpuint(len, <=, sizeof(b));
        g_assert_cmpint(recv(h->fd[slot(h, 1)], b, len, MSG_WAITALL), ==,
                        len);
        n++;
    }
    return n;
}

static void test_p0_pn_rate(gconstpointer data)
{
    const Inst *in = data;
    H h;
    uint8_t f[100];
    uint32_t good, pri0;

    host_up(&h, in, 0, 0);
    good = crd(&h, STATS(0) + ST_RXGOOD);
    pri0 = crd(&h, STATS(1) + ST_TX_PRI(0));
    frame(f, bcast, 2, 0x88b5, 60);

    /* EIR without CIR: not limited */
    cwr(&h, PN(1, PN_PRI_EIR(0)), 82);
    rate_queue(&h, f, 60, 3);
    qtest_clock_step(h.qts, 300000);
    g_assert_cmpuint(crd(&h, STATS(0) + ST_RXGOOD), ==, good + 3);
    g_assert_cmpint(rate_count(&h), ==, 3);

    /* port 1 priority 0 at 1.0 Mbit/s */
    cwr(&h, PN(1, PN_PRI_CIR(0)), 82);
    g_assert_cmphex(crd(&h, PN(1, PN_PRI_CIR(0))), ==, 82);
    rate_queue(&h, f, 60, 3);
    qtest_clock_step(h.qts, 300000);
    g_assert_cmpuint(crd(&h, STATS(0) + ST_RXGOOD), ==, good + 6);
    g_assert_cmpint(rate_count(&h), ==, 1);
    qtest_clock_step(h.qts, 500000);            /* 800 us */
    g_assert_cmpint(rate_count(&h), ==, 1);
    qtest_clock_step(h.qts, 700000);            /* 1500 us */
    g_assert_cmpint(rate_count(&h), ==, 1);
    qtest_clock_step(h.qts, 1000000);
    g_assert_cmpint(rate_count(&h), ==, 0);
    g_assert_cmpuint(crd(&h, STATS(1) + ST_TX_PRI(0)), ==, pri0 + 6);

    /* the host port's thread 0 at CIR 164 instead */
    cwr(&h, PN(1, PN_PRI_CIR(0)), 0);
    cwr(&h, P0(PN_PRI_CIR(0)), 164);
    g_assert_cmphex(crd(&h, P0(PN_PRI_CIR(0))), ==, 164);
    rate_queue(&h, f, 60, 3);
    qtest_clock_step(h.qts, 300000);
    g_assert_cmpuint(crd(&h, STATS(0) + ST_RXGOOD), ==, good + 7);
    g_assert_cmpint(rate_count(&h), ==, 1);
    qtest_clock_step(h.qts, 500000);
    g_assert_cmpuint(crd(&h, STATS(0) + ST_RXGOOD), ==, good + 8);
    g_assert_cmpint(rate_count(&h), ==, 1);
    qtest_clock_step(h.qts, 700000);
    g_assert_cmpuint(crd(&h, STATS(0) + ST_RXGOOD), ==, good + 9);
    g_assert_cmpint(rate_count(&h), ==, 1);
    h_end(&h);
}

/*
 * TX_HOST_BLKS_REM (TRM SPRUJ52E 12.2.2.3.6.6.1) against TX_MAX_BLKS
 * (12.2.2.3.6.5): port 1's priority 0 at 0.5 Mbit/s (CIR 82: a 60-byte
 * frame every 1343 us) holds host frames in port 1's transmit FIFO, one
 * 1k block each. The host's thread 0 is not rate limited, so it may send
 * only while port 1 has PRI_CTL TX_HOST_BLKS_REM (reset 9) blocks free of
 * TX_MAX_BLKS (reset 16): of 12 frames the host port takes 9 (one sent,
 * eight held), the rest wait in the UDMAP; one more each time a frame
 * leaves; TX_MAX_BLKS 17 lets one more in. With TX_HOST_BLKS_REM 15
 * none goes, until thread 0 is rate limited itself (P0 PRI_CIR_0 not 0):
 * a rate-limited thread does not wait for blocks.
 */
static void test_p0_host_blks(gconstpointer data)
{
    const Inst *in = data;
    H h;
    uint8_t f[100];
    uint32_t good;

    host_up(&h, in, 0, 0);
    g_assert_cmphex(crd(&h, PN(1, PN_MAX_BLKS)), ==, 0x1004);
    g_assert_cmphex(crd(&h, PN(1, PN_PRI_CTL)), ==, 0x9000);
    good = crd(&h, STATS(0) + ST_RXGOOD);
    frame(f, bcast, 2, 0x88b5, 60);
    cwr(&h, PN(1, PN_PRI_CIR(0)), 82);
    rate_queue(&h, f, 60, 12);
    qtest_clock_step(h.qts, 300000);
    g_assert_cmpuint(crd(&h, STATS(0) + ST_RXGOOD), ==, good + 9);
    g_assert_cmpint(rate_count(&h), ==, 1);
    qtest_clock_step(h.qts, 1100000);           /* 1400 us */
    g_assert_cmpuint(crd(&h, STATS(0) + ST_RXGOOD), ==, good + 10);
    g_assert_cmpint(rate_count(&h), ==, 1);
    cwr(&h, PN(1, PN_MAX_BLKS), 0x1104);
    run(&h, 2);
    g_assert_cmpuint(crd(&h, STATS(0) + ST_RXGOOD), ==, good + 11);
    cwr(&h, PN(1, PN_PRI_CTL), 0xf000);
    run(&h, 2);
    g_assert_cmpuint(crd(&h, STATS(0) + ST_RXGOOD), ==, good + 11);
    cwr(&h, P0(PN_PRI_CIR(0)), 0x100000);      /* 6.4 Gbit/s */
    cwr(&h, PN(1, PN_PRI_CTL), 0xf000);         /* offered again */
    run(&h, 2);
    g_assert_cmpuint(crd(&h, STATS(0) + ST_RXGOOD), ==, good + 12);
    g_assert_cmpint(rate_count(&h), ==, 0);
    h_end(&h);
}

/*
 * Packets per priority (TRM SPRUJ52E 12.2.1.2.6.8.7): port 1's priority 0
 * at 0.5 Mbit/s holds host frames in its transmit FIFO as in
 * p0-host-blks. P0 RX_PKTS_PRI PRI0 3 with RX_GAP RX_GAP_EN bit 0 lets
 * three thread 0 frames wait there: of 12 the host port takes 4 (one
 * sent, three held), the rest wait in the UDMAP. RX_GAP_EN clear lets
 * one more in ("one or two more"); a frame leaving lets the next in;
 * RX_PKTS_PRI 0 leaves only TX_HOST_BLKS_REM: eight held.
 */
#define P0_RX_PKTS_PRI  0x03c
#define P0_RX_GAP       0x04c

static void test_p0_pkts_pri(gconstpointer data)
{
    const Inst *in = data;
    H h;
    uint8_t f[100];
    uint32_t good;

    host_up(&h, in, 0, 0);
    g_assert_cmphex(crd(&h, P0(P0_RX_PKTS_PRI)), ==, 0);
    g_assert_cmphex(crd(&h, P0(P0_RX_GAP)), ==, 0x01000000);
    cwr(&h, P0(P0_RX_PKTS_PRI), 0x87654323);
    g_assert_cmphex(crd(&h, P0(P0_RX_PKTS_PRI)), ==, 0x87654323);
    cwr(&h, P0(P0_RX_GAP), 0xffffffff);
    g_assert_cmphex(crd(&h, P0(P0_RX_GAP)), ==, 0x03ff00ff);
    cwr(&h, P0(P0_RX_GAP), 0x01000001);
    good = crd(&h, STATS(0) + ST_RXGOOD);
    frame(f, bcast, 2, 0x88b5, 60);
    cwr(&h, PN(1, PN_PRI_CIR(0)), 82);
    rate_queue(&h, f, 60, 12);
    qtest_clock_step(h.qts, 300000);
    g_assert_cmpuint(crd(&h, STATS(0) + ST_RXGOOD), ==, good + 4);
    g_assert_cmpint(rate_count(&h), ==, 1);
    cwr(&h, P0(P0_RX_GAP), 0x01000000);         /* gap off: one more */
    run(&h, 2);
    g_assert_cmpuint(crd(&h, STATS(0) + ST_RXGOOD), ==, good + 5);
    run(&h, 2);
    g_assert_cmpuint(crd(&h, STATS(0) + ST_RXGOOD), ==, good + 5);
    qtest_clock_step(h.qts, 1000000);           /* 1700 us: one left */
    g_assert_cmpuint(crd(&h, STATS(0) + ST_RXGOOD), ==, good + 6);
    g_assert_cmpint(rate_count(&h), ==, 1);
    cwr(&h, P0(P0_RX_PKTS_PRI), 0);             /* no cap: 8 held */
    run(&h, 2);
    g_assert_cmpuint(crd(&h, STATS(0) + ST_RXGOOD), ==, good + 10);
    g_assert_cmpint(rate_count(&h), ==, 0);
    h_end(&h);
}

/*
 * P0 TX_PRI_MAP and FLOW_ID_OFFSET (TRM 12.2.2.3.8.1, Figure 12-113;
 * the ALE default thread off): a frame from port n to the host goes to
 * flow FLOW_ID_OFFSET + {n - 1, switch priority}, the switch priority
 * being the header priority (port n's PORT_PRI through its RX_PRI_MAP)
 * through P0 TX_PRI_MAP.
 */
static void test_p0_flow(gconstpointer data)
{
    const Inst *in = data;
    H h;
    uint8_t f[100];
    static const uint8_t hm[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x60 };
    unsigned n = in->nports, base = (n - 1) * 8;
    uint32_t e[3];

    host_up(&h, in, 0, 0);
    g_assert_cmphex(crd(&h, P0(P0_TX_PRI_MAP)), ==, 0x76543210);
    g_assert_cmphex(crd(&h, P0(P0_FLOW_ID_OFFSET)), ==, FLOW0);
    /* unicast entry for the host address on port 0 */
    e[0] = ldl_be_p(hm + 2);
    e[1] = lduw_be_p(hm) | (1u << 28);
    e[2] = 0;
    cwr(&h, ALE(ALE_TBLW0), e[0]);
    cwr(&h, ALE(ALE_TBLW1), e[1]);
    cwr(&h, ALE(ALE_TBLW2), e[2]);
    cwr(&h, ALE(ALE_TBLCTL), TBLCTL_WRITE | 10);
    frame(f, hm, 5, 0x88b5, 60);

    /* port n = the last MAC port used: flows (n - 1) * 8 + priority */
    sock_send(&h, slot(&h, n), f, 60);
    g_assert_cmpint(host_recv_flow(&h), ==, FLOW0 + base);
    cwr(&h, PN(n, PN_PORT_VLAN), 3u << 13);
    sock_send(&h, slot(&h, n), f, 60);
    g_assert_cmpint(host_recv_flow(&h), ==, FLOW0 + base + 3);
    cwr(&h, P0(P0_TX_PRI_MAP), 0x76545210);        /* 3 -> 5 */
    sock_send(&h, slot(&h, n), f, 60);
    g_assert_cmpint(host_recv_flow(&h), ==, FLOW0 + base + 5);
    if (n > 1) {
        sock_send(&h, slot(&h, 1), f, 60);         /* port 1, PRI 0 */
        g_assert_cmpint(host_recv_flow(&h), ==, FLOW0 + 0);
    }
    cwr(&h, P0(P0_FLOW_ID_OFFSET), 0xffffc000 | (FLOW0 + 1));
    g_assert_cmphex(crd(&h, P0(P0_FLOW_ID_OFFSET)), ==, FLOW0 + 1);
    sock_send(&h, slot(&h, n), f, 60);
    g_assert_cmpint(host_recv_flow(&h), ==, FLOW0 + 1 + base + 5);
    h_end(&h);
}

/*
 * EST time stamps and host time stamps (TRM 12.2.2.3.6.8.6: "EST
 * timestamps will not override host sent timestamps"): port 1 with EST on
 * (fetch location 0 allows every priority for the whole cycle),
 * EST_TS_EN, EST_TS_DOMAIN 5Ah and TS_CTL TS_TX_HOST_TS_EN. A host packet
 * with TIMESTAMP_EN in control word 1 gives its host event (type 7, its
 * own domain, message type and sequence id) and no EST event; one without
 * gives the EST event: transmit port 1, receive port 0 (the host) in
 * SEQUENCE_ID bits 15:12, the first EST event (1) in bits 7:0, domain 5Ah.
 */
#define CPTS(off)       (0x3D000 + (off))
#define NU_EST_TS_DOMAIN 0x20054
#define   NU_CTL_EST_EN         (1u << 18)
#define PN_CONTROL      0x004
#define   PN_EST_PORT_EN        (1u << 17)
#define PN_TS_CTL       0x310
#define   TS_TX_HOST_TS_EN      (1u << 11)
#define PN_EST_CONTROL  0x060
#define   EST_TS_EN             (1u << 2)
#define EST_FETCH(n, j) (0x32000 + 0x200 * ((n) - 1) + 4 * (j))

/* The next CPTS event's EVENT_1 and EVENT_2 into @ev; false if none. */
static bool cpts_next(H *h, uint32_t ev[2])
{
    if (!(crd(h, CPTS(0x20)) & 1)) {                /* INTSTAT_RAW */
        return false;
    }
    ev[0] = crd(h, CPTS(0x38));
    ev[1] = crd(h, CPTS(0x3c));
    cwr(h, CPTS(0x30), 1);                          /* EVENT_POP */
    return true;
}

static void test_est_ts_host(gconstpointer data)
{
    H h;
    uint8_t f[100], b[RXBUFLEN];
    uint32_t ps[4] = { 0 }, ev[2];

    host_up(&h, data, 0, 0);
    cwr(&h, CPTS(0x4c), 3);                         /* TS_ADD_VAL */
    cwr(&h, CPTS(0x04), 0x20025);                   /* CPTS_EN, 64-bit */
    cwr(&h, NU_EST_TS_DOMAIN, 0x5a);
    cwr(&h, EST_FETCH(1, 0), 0xff);
    cwr(&h, PN(1, PN_CONTROL), PN_EST_PORT_EN);
    cwr(&h, NU_CONTROL, crd(&h, NU_CONTROL) | NU_CTL_EST_EN);
    cwr(&h, PN(1, PN_EST_CONTROL), EST_TS_EN);
    cwr(&h, PN(1, PN_TS_CTL), TS_TX_HOST_TS_EN);
    drain(&h);
    while (cpts_next(&h, ev)) {
        ;
    }
    frame(f, bcast, 1, 0x88b5, 60);

    ps[1] = (1u << 31) | (0x2a << 20) | (3u << 16) | 0x4321;
    host_send_ps(&h, f, 60, 1, ps);
    g_assert_cmpint(sock_recv(&h, slot(&h, 1), b, sizeof(b)), ==, 60);
    g_assert_true(cpts_next(&h, ev));
    g_assert_cmphex(ev[0] & 0x1fffffff, ==, (1u << 24) | (7u << 20) |
                    (3u << 16) | 0x4321);
    g_assert_cmphex(ev[1] & 0xff, ==, 0x2a);
    g_assert_false(cpts_next(&h, ev));

    ps[1] = 0;
    host_send_ps(&h, f, 60, 1, ps);
    g_assert_cmpint(sock_recv(&h, slot(&h, 1), b, sizeof(b)), ==, 60);
    g_assert_true(cpts_next(&h, ev));
    g_assert_cmphex(ev[0] & 0x1ff0ffff, ==, (1u << 24) | (7u << 20) | 0x0001);
    g_assert_cmphex(ev[1] & 0xff, ==, 0x5a);
    g_assert_false(cpts_next(&h, ev));
    h_end(&h);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    static const struct {
        const char *name;
        const Inst *in;
    } insts[] = { { "cpsw9g", &cpsw9g }, { "main-cpsw1", &cpsw1 } };
    static const struct {
        const char *name;
        GTestDataFunc fn;
    } cases[] = {
        { "p0-vlan-unaware-egress", test_p0_vlan_unaware_egress },
        { "p0-pn-rate", test_p0_pn_rate },
        { "p0-host-blks", test_p0_host_blks },
        { "p0-pkts-pri", test_p0_pkts_pri },
        { "p0-rx-maxlen", test_p0_rx_maxlen },
        { "p0-port-vlan", test_p0_port_vlan },
        { "p0-control-remap", test_p0_control_remap },
        { "p0-flow", test_p0_flow },
    };

    for (size_t i = 0; i < ARRAY_SIZE(insts); i++) {
        for (size_t k = 0; k < ARRAY_SIZE(cases); k++) {
            g_autofree char *path = g_strdup_printf("/ti-k3-cpsw-host/%s/%s",
                                                    insts[i].name,
                                                    cases[k].name);

            qtest_add_data_func(path, insts[i].in, cases[k].fn);
        }
    }
    qtest_add_data_func("/ti-k3-cpsw-host/cpsw9g/est-ts-host", &cpsw9g,
                        test_est_ts_host);
    return g_test_run();
}
