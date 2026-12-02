/*
 * QTests for the CPSW0 (CPSW9G, main_cpsw0, 0x0c000000) host port rows of
 * TRM 12.2.2 that had no case, on the j784s4-evm
 * machine with host traffic through the main NAVSS UDMA:
 * the status word 2 of a packet to the host for UDP and TCP over IPv4 and
 * IPv6 behind no, one or two VLAN tags, and its FRAGMENT bit (TRM SPRUJ52E
 * 12.2.2.3.8.1, 12.2.2.3.8.3, 12.2.2.3.8.3.1.x); the length of a packet
 * against its buffers in both directions (12.2.2.3.8.1); CHECKSUM_INV of
 * control word 2 (12.2.2.3.8.2); a frame for the host waiting, not
 * dropped, while the host has no free descriptor (12.2.2.3.8.1); the
 * supervisory exemptions of OUI accept mode (12.2.2.3.6.1.3); the 32-bit
 * preamble and the write turnaround of a bit-banged MDIO frame
 * (12.2.2.3.9.1, the frames on MDIO_MANUAL_IF as TI Linux's
 * davinci_mdio.c drives them).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Offsets: TI's register workbook J784S4_Registers_Public_20250808.xlsx,
 * sheet 70 (cpsw_9xuss_j7am0), 202/210/211 (PSILCFG, RINGACC, UDMAP).
 * The UDMA set-up is the one of tests/qtest/ti-k3-cpsw-host-test.c.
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
    cwr(h, NU_CONTROL, NU_CTL_P0_ENABLE | NU_CTL_P0_TX_CRC_REMOVE | nuctl);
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
 * One host packet of @pktlen bytes in a buffer of @buflen, TO_PORT
 * @to_port, with 4 PS words @ps (control words 0-2, TRM 12.2.2.3.8.2)
 * unless NULL.
 */
#define PD_PSCNT(n)     ((uint32_t)(n) << 22)

static void host_tx(H *h, const uint8_t *f, size_t pktlen, size_t buflen,
                    int to_port, const uint32_t *ps)
{
    unsigned i = h->txi++;
    uint64_t d = TXDESC(i % 32), b = TXBUF(i % 32);

    qtest_memwrite(h->qts, b, f, buflen);
    qtest_memset(h->qts, d, 0, 0x100);
    qtest_writel(h->qts, d + 0,
                 PD_TYPE_HOST | (ps ? PD_PSCNT(4) : 0) | pktlen);
    qtest_writel(h->qts, d + 8, R_TXC);
    qtest_writel(h->qts, d + 12, to_port & 0xff);
    qtest_writel(h->qts, d + 24, (uint32_t)b);
    qtest_writel(h->qts, d + 28, (uint32_t)(b >> 32));
    qtest_writel(h->qts, d + 32, buflen);
    qtest_writel(h->qts, d + 36, buflen);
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

#define P0_RX_CHECKSUM_EN       (1u << 0)
#define ALE_EN_OUI_DENY         (1u << 6)
#define ST_TXGOOD       0x034

/* The host's own address: an ALE unicast entry on port 0. */
static const uint8_t hm[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x60 };

static void ale_write(H *h, unsigned idx, uint32_t w0, uint32_t w1,
                      uint32_t w2)
{
    cwr(h, ALE(ALE_TBLW0), w0);
    cwr(h, ALE(ALE_TBLW1), w1);
    cwr(h, ALE(ALE_TBLW2), w2);
    cwr(h, ALE(ALE_TBLCTL), TBLCTL_WRITE | idx);
}

/* The next slot of the free descriptor ring (8 are filled by host_up) */
static unsigned fdq_slot;

static void up(H *h)
{
    host_up(h, &cpsw9g, 0, 0);
    fdq_slot = 8;
    ale_write(h, 10, ldl_be_p(hm + 2), lduw_be_p(hm) | (1u << 28), 0);
}

/* Free descriptor @i (0-7) given to the UDMAP again. */
static void fdq_give(H *h, unsigned i)
{
    uint64_t d = RXDESC(i);

    qtest_memset(h->qts, d, 0, 0x100);
    qtest_writel(h->qts, d + 0, PD_TYPE_HOST);
    qtest_writel(h->qts, d + 8, R_FDQ);
    qtest_writel(h->qts, d + 36, RXBUFLEN);
    qtest_writel(h->qts, d + 40, (uint32_t)RXBUF(i));
    qtest_writel(h->qts, d + 44, (uint32_t)(RXBUF(i) >> 32));
    qtest_writeq(h->qts, RMEM(R_FDQ) + 8 * (fdq_slot % RING_N), d);
    fdq_slot++;
    wr(h, RING_RT(R_FDQ) + RT_DB, 1);
}

/* A packet the host received, read back from its descriptor. */
typedef struct Rx {
    unsigned desc;          /* index of its descriptor */
    uint32_t len;           /* packet length (info word 0) */
    uint32_t buflen;        /* buffer length the UDMAP wrote */
    uint32_t obuflen;       /* original buffer length */
    unsigned nps;
    uint32_t ps[4];
    uint8_t data[RXBUFLEN];
} Rx;

/* The next packet of the receive ring; waited for with @wait. */
static bool host_rx(H *h, Rx *rx, bool wait)
{
    gint64 end = wait ?
                 g_get_monotonic_time() + WAIT_S * G_TIME_SPAN_SECOND : 0;
    uint64_t d, b;
    uint32_t w0;

    for (int i = 0; !ring_occ(h, R_RX); i++) {
        if (!wait_poll(h, i, end)) {
            return false;
        }
    }
    d = ring_pop(h, R_RX, &h->rxi) & 0xffffffffffffULL;
    g_assert_cmphex(d & ~0x700ULL, ==, RXDESC(0));
    memset(rx, 0, sizeof(*rx));
    rx->desc = (d - RXDESC(0)) / 0x100;
    w0 = qtest_readl(h->qts, d);
    rx->len = w0 & 0x3fffff;
    rx->nps = (w0 >> 22) & 0x3f;
    rx->buflen = qtest_readl(h->qts, d + 32) & 0x3fffff;
    rx->obuflen = qtest_readl(h->qts, d + 36) & 0x3fffff;
    for (unsigned k = 0; k < 4 && k < rx->nps; k++) {
        /* the PS words follow the 16-byte EPIB when the flow has one */
        rx->ps[k] = qtest_readl(h->qts, d + 48 +
                                ((w0 >> 29) & 1 ? 16 : 0) + 4 * k);
    }
    g_assert_cmpuint(rx->len, <=, RXBUFLEN);
    b = qtest_readl(h->qts, d + 40) |
        (uint64_t)(qtest_readl(h->qts, d + 44) & 0xffff) << 32;
    qtest_memread(h->qts, b, rx->data, rx->len);
    return true;
}

/*
 * Frame @f from MAC port 1 to the host: received whole, and its
 * descriptor given back.
 */
static void rx_one(H *h, const uint8_t *f, size_t len, Rx *rx)
{
    sock_send(h, slot(h, 1), f, len);
    g_assert_true(host_rx(h, rx, true));
    g_assert_cmpuint(rx->len, ==, len);
    g_assert_cmpmem(rx->data, len, f, len);
    g_assert_cmpuint(rx->nps, ==, 4);
    fdq_give(h, rx->desc);
}

static uint32_t sum16(const uint8_t *p, size_t n, uint32_t s)
{
    for (size_t i = 0; i < n; i++) {
        s += (i & 1) ? p[i] : (uint32_t)p[i] << 8;
    }
    return s;
}

static uint16_t csum_fin(uint32_t s)
{
    while (s >> 16) {
        s = (s & 0xffff) + (s >> 16);
    }
    return ~s & 0xffff;
}

/*
 * A UDP or TCP packet with a good checksum over IPv4 or IPv6 for the
 * host, behind @ntags VLAN tags (2: an S-tag 88A8h, then a C-tag 8100h);
 * @v4frag is the IPv4 flags and fragment offset field, @v6frag puts an
 * IPv6 fragment header (next header 44) before the UDP or TCP header.
 * The frame's length, at most 120.
 */
#define L4_PAYLOAD      30
#define IPV4_MF         0x2000
#define IPV4_DF         0x4000

static size_t ip_frame(uint8_t *f, int ntags, bool v6, bool tcp,
                       uint16_t v4frag, bool v6frag)
{
    static const uint8_t sa[6] = { 0x06, 0x11, 0x22, 0x33, 0x44, 0x09 };
    size_t o = 12, l3, l4, l4len = (tcp ? 20 : 8) + L4_PAYLOAD;
    unsigned proto = tcp ? 6 : 17;
    uint32_t s;

    memset(f, 0, 128);
    memcpy(f, hm, 6);
    memcpy(f + 6, sa, 6);
    if (ntags == 2) {
        stw_be_p(f + o, 0x88a8);
        stw_be_p(f + o + 2, 100);
        o += 4;
    }
    if (ntags >= 1) {
        stw_be_p(f + o, 0x8100);
        stw_be_p(f + o + 2, (3u << 13) | 7);
        o += 4;
    }
    stw_be_p(f + o, v6 ? 0x86dd : 0x0800);
    l3 = o + 2;
    if (v6) {
        f[l3] = 0x60;
        stw_be_p(f + l3 + 4, l4len + (v6frag ? 8 : 0));
        f[l3 + 6] = v6frag ? 44 : proto;
        f[l3 + 7] = 64;
        for (int i = 0; i < 32; i++) {
            f[l3 + 8 + i] = 0x20 + i;
        }
        l4 = l3 + 40;
        if (v6frag) {
            f[l4] = proto;
            stw_be_p(f + l4 + 2, 1);            /* offset 0, M */
            stl_be_p(f + l4 + 4, 0x1234);
            l4 += 8;
        }
        s = sum16(f + l3 + 8, 32, proto + l4len);
    } else {
        f[l3] = 0x45;
        stw_be_p(f + l3 + 2, 20 + l4len);
        stw_be_p(f + l3 + 6, v4frag);
        f[l3 + 8] = 64;
        f[l3 + 9] = proto;
        stl_be_p(f + l3 + 12, 0x0a000001);
        stl_be_p(f + l3 + 16, 0x0a000002);
        stw_be_p(f + l3 + 10, csum_fin(sum16(f + l3, 20, 0)));
        l4 = l3 + 20;
        s = sum16(f + l3 + 12, 8, proto + l4len);
    }
    stw_be_p(f + l4, 1000);
    stw_be_p(f + l4 + 2, 2000);
    if (tcp) {
        f[l4 + 12] = 0x50;                      /* data offset 5 */
        f[l4 + 13] = 0x10;                      /* ACK */
        stw_be_p(f + l4 + 14, 512);
    } else {
        stw_be_p(f + l4 + 4, l4len);
    }
    for (int i = 0; i < L4_PAYLOAD; i++) {
        f[l4 + (tcp ? 20 : 8) + i] = 0xa0 + i;
    }
    stw_be_p(f + l4 + (tcp ? 16 : 6), csum_fin(sum16(f + l4, l4len, s)));
    return l4 + l4len;
}

/* Status word 2 of a packet to the host (TRM Figure 12-119) */
#define ST2_IPV4_VALID  (1u << 20)
#define ST2_IPV6_VALID  (1u << 19)
#define ST2_TCP         (1u << 18)
#define ST2_FRAGMENT    (1u << 17)
#define ST2_CSUM_ERROR  (1u << 16)
#define ST2_FLAGS       (0x1fu << 16)

/*
 * C742, C766, C769 (TRM 12.2.2.3.8.1, 12.2.2.3.8.3, 12.2.2.3.8.3.1):
 * status word 2 of a packet to the host says IPV4_VALID or IPV6_VALID,
 * TCP_UDP_N (1 for TCP) and CHECKSUM_ADD FFFFh for a good UDP or TCP
 * packet over IPv4 or IPv6, and CHECKSUM_ERROR for a bad one, the same
 * with one VLAN tag and with two in front (CPSW_CONTROL VLAN_AWARE clear,
 * so the host gets the frame with its tags). A frame that is neither has
 * no valid bit. C741 (12.2.2.3.8.1): the packet length and the buffer
 * length the host gets are the frame's, in a 2048-byte buffer.
 */
static void test_rx_status(void)
{
    H h;
    uint8_t f[128];
    Rx rx;
    size_t len;

    up(&h);
    for (int ntags = 0; ntags <= 2; ntags++) {
        for (int v6 = 0; v6 <= 1; v6++) {
            for (int tcp = 0; tcp <= 1; tcp++) {
                uint32_t want = (v6 ? ST2_IPV6_VALID : ST2_IPV4_VALID) |
                                (tcp ? ST2_TCP : 0);

                len = ip_frame(f, ntags, v6, tcp, 0, false);
                rx_one(&h, f, len, &rx);
                g_test_message("tags %d v6 %d tcp %d: word 2 %08x", ntags,
                               v6, tcp, rx.ps[2]);
                g_assert_cmphex(rx.ps[2] & (ST2_FLAGS | 0xffff), ==,
                                want | 0xffff);
                g_assert_cmpuint(rx.buflen, ==, len);
                g_assert_cmpuint(rx.obuflen, ==, RXBUFLEN);
                f[len - 1] ^= 0x5a;
                rx_one(&h, f, len, &rx);
                g_assert_cmphex(rx.ps[2] & ST2_FLAGS, ==,
                                want | ST2_CSUM_ERROR);
            }
        }
    }
    len = frame(f, hm, 7, 0x88b5, 80);
    rx_one(&h, f, len, &rx);
    g_assert_cmphex(rx.ps[2] & (ST2_IPV4_VALID | ST2_IPV6_VALID), ==, 0);
    g_assert_cmpuint(crd(&h, STATS(1) + ST_RXGOOD), ==, 25);
    h_end(&h);
}

/*
 * C743, C770, C771 (TRM 12.2.2.3.8.1, 12.2.2.3.8.3.1.1-2): status word 2
 * FRAGMENT for an IPv4 UDP or TCP packet with MF set or with a non-zero
 * fragment offset, with the valid bit and TCP_UDP_N and without
 * CHECKSUM_ERROR; DF alone is no fragment. The same behind a VLAN tag
 * and for an IPv6 packet with a fragment header. (The CHECKSUM_ADD of a
 * fragment is not looked at: TI calls it a count and does not define
 * it, HW-VERIFY(cpsw) in hw/net/ti-k3-cpsw.c.)
 */
static void test_rx_fragment(void)
{
    static const uint16_t frag[] = { IPV4_MF, 0x0010, IPV4_MF | 0x0100 };
    H h;
    uint8_t f[128];
    Rx rx;
    size_t len;

    up(&h);
    for (int tcp = 0; tcp <= 1; tcp++) {
        uint32_t t = tcp ? ST2_TCP : 0;

        for (size_t i = 0; i < ARRAY_SIZE(frag); i++) {
            len = ip_frame(f, 0, false, tcp, frag[i], false);
            rx_one(&h, f, len, &rx);
            g_test_message("tcp %d frag %04x: word 2 %08x", tcp, frag[i],
                           rx.ps[2]);
            g_assert_cmphex(rx.ps[2] & ST2_FLAGS, ==,
                            ST2_IPV4_VALID | t | ST2_FRAGMENT);
        }
        len = ip_frame(f, 0, false, tcp, IPV4_DF, false);
        rx_one(&h, f, len, &rx);
        g_assert_cmphex(rx.ps[2] & (ST2_FLAGS | 0xffff), ==,
                        ST2_IPV4_VALID | t | 0xffff);
        len = ip_frame(f, 1, false, tcp, IPV4_MF, false);
        rx_one(&h, f, len, &rx);
        g_assert_cmphex(rx.ps[2] & ST2_FLAGS, ==,
                        ST2_IPV4_VALID | t | ST2_FRAGMENT);
        len = ip_frame(f, 0, true, tcp, 0, true);
        rx_one(&h, f, len, &rx);
        g_assert_cmphex(rx.ps[2] & ST2_FLAGS, ==,
                        ST2_IPV6_VALID | t | ST2_FRAGMENT);
    }
    h_end(&h);
}

/*
 * C763 (TRM 12.2.2.3.8.2, control word 2 of a host packet, with
 * P0_CONTROL RX_CHECKSUM_EN): a checksum that comes out zero is sent as
 * 0000h without CHECKSUM_INV (bit 15) and as FFFFh with it; a non-zero
 * one is not changed by the bit. Here bytes 35-84 are summed and the
 * result goes to bytes 41-42 (numbered from 1); the range holds FFFFh in
 * the result field and zeros, so its checksum is 0.
 * C741 (12.2.2.3.8.1): a host packet whose packet length (90) is below
 * its buffer's length (150) leaves with the packet length.
 */
static void test_tx_csum_inv(void)
{
    H h;
    uint8_t f[160], b[RXBUFLEN];
    uint32_t ps[4] = { 0 };
    const uint32_t req = (41u << 24) | (35u << 16) | 50;

    up(&h);
    cwr(&h, P0(P0_CONTROL), P0_RX_CHECKSUM_EN);
    frame(f, bcast, 2, 0x88b5, 160);
    memset(f + 34, 0, 50);
    stw_be_p(f + 40, 0xffff);

    ps[2] = req;
    host_tx(&h, f, 100, 100, 1, ps);
    g_assert_cmpint(sock_recv(&h, slot(&h, 1), b, sizeof(b)), ==, 100);
    g_assert_cmphex(lduw_be_p(b + 40), ==, 0x0000);
    g_assert_cmpmem(b, 40, f, 40);
    g_assert_cmpmem(b + 42, 58, f + 42, 58);

    ps[2] = req | (1u << 15);
    host_tx(&h, f, 100, 100, 1, ps);
    g_assert_cmpint(sock_recv(&h, slot(&h, 1), b, sizeof(b)), ==, 100);
    g_assert_cmphex(lduw_be_p(b + 40), ==, 0xffff);
    g_assert_cmpmem(b + 42, 58, f + 42, 58);

    /* a non-zero checksum (of 1234h: EDCBh) with and without the bit */
    stw_be_p(f + 40, 0x1234);
    host_tx(&h, f, 100, 100, 1, ps);
    g_assert_cmpint(sock_recv(&h, slot(&h, 1), b, sizeof(b)), ==, 100);
    g_assert_cmphex(lduw_be_p(b + 40), ==, 0xedcb);
    ps[2] = req;
    host_tx(&h, f, 100, 100, 1, ps);
    g_assert_cmpint(sock_recv(&h, slot(&h, 1), b, sizeof(b)), ==, 100);
    g_assert_cmphex(lduw_be_p(b + 40), ==, 0xedcb);

    /* packet length 90 in a 150-byte buffer: 90 bytes leave */
    cwr(&h, P0(P0_CONTROL), 0);
    host_tx(&h, f, 90, 150, 1, NULL);
    g_assert_cmpint(sock_recv(&h, slot(&h, 1), b, sizeof(b)), ==, 90);
    g_assert_cmpmem(b, 90, f, 90);
    g_assert_cmpint(sock_peek(&h, slot(&h, 1), b, sizeof(b)), ==, -1);
    h_end(&h);
}

/*
 * C735 (TRM 12.2.2.3.8.1): a frame for the host is not dropped when the
 * host does not take it. With the 8 free descriptors used up, two more
 * frames from port 1 wait; each comes, in order, when the host gives a
 * descriptor back, and port 1 counts all ten as good with no drop.
 * The Rx flows have RX_ERROR_HANDLING 1 (RFLOW_RFA bit 28, as TI's Linux
 * sets it: the UDMAP retries on starvation; with 0 the UDMAP itself
 * drops the packet, which is not the CPSW's doing).
 */
#define RFA_ERR_RETRY           (1u << 28)

static void test_host_pushback(void)
{
    H h;
    uint8_t f[64];
    Rx rx;

    up(&h);
    for (int fl = FLOW0; fl < FLOW0 + NFLOW; fl++) {
        wr(&h, RFLOW(fl) + RFA, RFA_PSINFO | RFA_ERR_RETRY | R_RX);
    }
    frame(f, hm, 5, 0x88b5, 60);
    for (int k = 0; k < 8; k++) {
        f[20] = k;
        sock_send(&h, slot(&h, 1), f, 60);
        g_assert_true(host_rx(&h, &rx, true));
        g_assert_cmpuint(rx.len, ==, 60);
        g_assert_cmpuint(rx.data[20], ==, k);
    }
    g_assert_cmpuint(crd(&h, STATS(1) + ST_RXGOOD), ==, 8);
    for (int k = 8; k < 10; k++) {
        f[20] = k;
        sock_send(&h, slot(&h, 1), f, 60);
    }
    /* no descriptor: nothing comes, nothing is counted or dropped */
    g_assert_false(host_rx(&h, &rx, false));
    g_assert_cmpuint(crd(&h, STATS(1) + ST_RXGOOD), ==, 8);
    for (int k = 8; k < 10; k++) {
        fdq_give(&h, k - 8);
        /* past the UDMAP's starvation wait (GCFG PERF_CTRL) */
        qtest_clock_step(h.qts, 100 * 1000 * 1000);
        g_assert_true(host_rx(&h, &rx, true));
        g_assert_cmpuint(rx.len, ==, 60);
        g_assert_cmpuint(rx.data[20], ==, k);
        g_assert_cmpuint(rx.desc, ==, k - 8);
        g_assert_false(host_rx(&h, &rx, false));
    }
    g_assert_cmpuint(crd(&h, STATS(1) + ST_RXGOOD), ==, 10);
    g_assert_cmpuint(crd(&h, STATS(1) + ST_ALE_DROP), ==, 0);
    g_assert_cmpuint(crd(&h, STATS(1) + ST_RXOVERSIZED), ==, 0);
    g_assert_cmpuint(crd(&h, STATS(0) + ST_TXGOOD), ==, 10);
    h_end(&h);
}

/*
 * A frame to @da from port 1 with a source of OUI 02-11-22 (@oui) or of
 * 06-11-22, then a marker frame from a source without OUI entry to the
 * host's address: the host gets the first one or not, then the marker.
 */
static void oui_send(H *h, const uint8_t *da, bool oui, bool to_host)
{
    uint8_t f[64], m[64];
    Rx rx;

    frame(f, da, 0x31, 0x88b5, 60);
    f[6] = oui ? 0x02 : 0x06;
    frame(m, hm, 0x32, 0x88b5, 60);
    m[6] = 0x0a;
    sock_send(h, slot(h, 1), f, 60);
    sock_send(h, slot(h, 1), m, 60);
    g_assert_true(host_rx(h, &rx, true));
    fdq_give(h, rx.desc);
    if (to_host) {
        g_assert_cmpmem(rx.data, 60, f, 60);
        g_assert_true(host_rx(h, &rx, true));
        fdq_give(h, rx.desc);
    }
    g_assert_cmpmem(rx.data, 60, m, 60);
}

/*
 * C29, C30, C31 (TRM 12.2.2.3.6.1.3), OUI accept mode (ALE_CONTROL
 * ENABLE_OUI_DENY clear) with an OUI entry for 02-11-22: a source of
 * that OUI does not reach the host, unless the destination is
 * supervisory: a multicast entry with SUPER, the broadcast address as an
 * entry with SUPER, or a unicast entry with BLOCK and SECURE. A unicast
 * entry without them, a multicast or broadcast entry without SUPER and
 * no entry at all do not exempt it. (C27, C28, deny mode:
 * /j784s4-cpsw9g/oui.)
 */
static void test_oui_super(void)
{
    static const uint8_t mc[6] = { 0x01, 0x00, 0x5e, 0x00, 0x00, 0x42 };
    const uint32_t oui = 0x021122, ports = 0x7u << 2;
    H h;

    up(&h);
    g_assert_cmphex(crd(&h, ALE(ALE_CONTROL)) & ALE_EN_OUI_DENY, ==, 0);
    /* no OUI entry: every source reaches the host */
    oui_send(&h, hm, true, true);
    oui_send(&h, bcast, true, true);
    oui_send(&h, mc, true, true);
    /* OUI entry (unicast type 2) for 02-11-22 */
    ale_write(&h, 20, (oui & 0xff) << 24,
              (2u << 30) | (1u << 28) | (oui >> 8), 0);
    oui_send(&h, hm, false, true);
    oui_send(&h, hm, true, false);
    oui_send(&h, bcast, false, true);
    oui_send(&h, bcast, true, false);
    oui_send(&h, mc, true, false);

    /* multicast entry for ports 0-2, forwarding: without SUPER, with */
    ale_write(&h, 21, ldl_be_p(mc + 2),
              lduw_be_p(mc) | (1u << 28) | (3u << 30), ports);
    oui_send(&h, mc, true, false);
    oui_send(&h, mc, false, true);
    ale_write(&h, 21, ldl_be_p(mc + 2),
              lduw_be_p(mc) | (1u << 28) | (3u << 30), ports | 2);
    oui_send(&h, mc, true, true);

    /* the broadcast address as an entry: without SUPER, with */
    ale_write(&h, 22, 0xffffffff, 0xffff | (1u << 28) | (3u << 30), ports);
    oui_send(&h, bcast, true, false);
    ale_write(&h, 22, 0xffffffff, 0xffff | (1u << 28) | (3u << 30),
              ports | 2);
    oui_send(&h, bcast, true, true);

    /* the host's unicast entry with BLOCK and SECURE: supervisory */
    ale_write(&h, 10, ldl_be_p(hm + 2), lduw_be_p(hm) | (1u << 28), 3);
    oui_send(&h, hm, true, true);
    ale_write(&h, 10, ldl_be_p(hm + 2), lduw_be_p(hm) | (1u << 28), 0);
    oui_send(&h, hm, true, false);
    h_end(&h);
}

/*
 * MDIO of the CPSW9G in manual mode (TRM 12.2.2.3.9.1 for the frame,
 * 12.2.2.3.5.5 for MDIO_MANUAL_IF: MDIO_PIN 0, MDIO_OE 1, MDIO_MDCLK_O
 * 2), bit-banged as TI Linux's davinci_mdio.c does: data set, MDCLK
 * high, MDCLK low; a read samples after MDCLK low.
 */
#define MDIO(off)       (0x00f00 + (off))
#define MDIO_CONTROL    0x04
#define   MDIO_ENABLE           (1u << 30)
#define MDIO_MANUAL_IF  0x30
#define   MAN_PIN               1u
#define   MAN_OE                2u
#define   MAN_MDC               4u
#define MDIO_POLL       0x34
#define   POLL_MANUALMODE       (1u << 31)
#define MDIO_USER_ACCESS0 0x80
#define   UA_GO                 (1u << 31)
#define   UA_WRITE              (1u << 30)
#define   UA_ACK                (1u << 29)
#define PHY_ADDR        2

static void mwr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, CPSW9G + MDIO(off), v);
}

static uint32_t mrd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, CPSW9G + MDIO(off));
}

/* One clause 22 access by the MDIO state machine (not manual mode). */
static uint16_t sm_xfer(QTestState *q, bool write, unsigned reg,
                        uint16_t data)
{
    uint32_t v;

    mwr(q, MDIO_POLL, 0);
    mwr(q, MDIO_USER_ACCESS0, UA_GO | (write ? UA_WRITE : 0) | (reg << 21) |
        (PHY_ADDR << 16) | data);
    v = mrd(q, MDIO_USER_ACCESS0);
    g_assert_cmphex(v & (UA_GO | UA_ACK), ==, UA_ACK);
    mwr(q, MDIO_POLL, POLL_MANUALMODE);
    return v & 0xffff;
}

static void bb_bits(QTestState *q, uint32_t v, int n)
{
    for (int i = n - 1; i >= 0; i--) {
        unsigned b = (v >> i) & 1;

        mwr(q, MDIO_MANUAL_IF, MAN_OE | b);
        mwr(q, MDIO_MANUAL_IF, MAN_OE | MAN_MDC | b);
        mwr(q, MDIO_MANUAL_IF, MAN_OE | b);
    }
}

static unsigned bb_get(QTestState *q)
{
    mwr(q, MDIO_MANUAL_IF, MAN_MDC);
    mwr(q, MDIO_MANUAL_IF, 0);
    return mrd(q, MDIO_MANUAL_IF) & MAN_PIN;
}

/*
 * A zero bit (so that no earlier ones count), @pre ones of preamble,
 * then ST 01, the operation (2 read, 1 write), the PHY and the register.
 */
static void bb_head(QTestState *q, int pre, unsigned op, unsigned reg)
{
    bb_bits(q, 0, 1);
    for (int i = 0; i < pre; i++) {
        bb_bits(q, 1, 1);
    }
    bb_bits(q, (1u << 12) | (op << 10) | (PHY_ADDR << 5) | reg, 14);
}

/* A read frame with @pre ones of preamble; -1: the PHY did not answer. */
static int bb_read(QTestState *q, int pre, unsigned reg)
{
    uint32_t v = 0;
    unsigned ta;

    bb_head(q, pre, 2, reg);
    mwr(q, MDIO_MANUAL_IF, 0);          /* released: the PHY's turn */
    ta = bb_get(q);
    for (int i = 0; i < 16; i++) {
        v = (v << 1) | bb_get(q);
    }
    bb_get(q);
    return ta ? -1 : (int)v;
}

/* A write frame: the turnaround driven as 1 then 0, then the data. */
static void bb_write(QTestState *q, int pre, unsigned reg, uint16_t v)
{
    bb_head(q, pre, 1, reg);
    bb_bits(q, 2, 2);
    bb_bits(q, v, 16);
    mwr(q, MDIO_MANUAL_IF, 0);
    bb_get(q);
}

/*
 * C781, C787 (TRM 12.2.2.3.9.1): a PHY answers a frame only after 32
 * ones of preamble: a read with 31 gets no answer (the turnaround bit
 * and the data stay high), with 32 the PHY's register; a write with 31
 * changes nothing. A write frame with the turnaround 1 then 0 from the
 * master sets the register, as the state machine's read then shows.
 * The PHY: a generic clause 22 1000BASE-T PHY at address 2 on port 2
 * (ID 11223344h), register 4 (advertisement) written.
 */
static void test_mdio_bitbang(void)
{
    g_autoptr(GString) cmd = g_string_new("-machine j784s4-evm"
        ",cpsw9g-port1-phy=none,cpsw9g-port2-phy=base-t"
        ",cpsw9g-port2-phy-addr=2,cpsw9g-port2-phy-id=0x11223344"
        ",cpsw9g-port2-speed=100"
        " -m 4G -nodefaults");
    QTestState *q;
    uint16_t a, b;

    for (int i = 0; i < NSLOT; i++) {
        g_string_append_printf(cmd, " -nic hubport,id=nic%d,hubid=%d", i,
                               60 + i);
    }
    q = qtest_init(cmd->str);
    mwr(q, MDIO_CONTROL, MDIO_ENABLE | 0xff);
    g_assert_cmphex(sm_xfer(q, false, 2, 0), ==, 0x1122);
    g_assert_cmphex(sm_xfer(q, false, 3, 0), ==, 0x3344);
    /* what register 4 reads after each of two values is written */
    sm_xfer(q, true, 4, 0x0061);
    a = sm_xfer(q, false, 4, 0);
    sm_xfer(q, true, 4, 0x0181);
    b = sm_xfer(q, false, 4, 0);
    g_assert_cmphex(a, !=, b);

    /* manual mode (left on by sm_xfer); an idle line reads 1 */
    g_assert_cmphex(mrd(q, MDIO_POLL) & POLL_MANUALMODE, ==,
                    POLL_MANUALMODE);
    mwr(q, MDIO_MANUAL_IF, 0);
    g_assert_cmphex(mrd(q, MDIO_MANUAL_IF) & MAN_PIN, ==, MAN_PIN);
    /* 32 ones: the PHY answers; 31: it does not; 33: it does */
    g_assert_cmpint(bb_read(q, 32, 3), ==, 0x3344);
    g_assert_cmpint(bb_read(q, 31, 3), ==, -1);
    g_assert_cmpint(bb_read(q, 32, 2), ==, 0x1122);
    g_assert_cmpint(bb_read(q, 33, 4), ==, b);

    /* a write frame, turnaround 10 */
    bb_write(q, 32, 4, 0x0061);
    g_assert_cmpint(bb_read(q, 32, 4), ==, a);
    g_assert_cmphex(sm_xfer(q, false, 4, 0), ==, a);
    /* a write with 31 ones of preamble changes nothing */
    bb_write(q, 31, 4, 0x0181);
    g_assert_cmpint(bb_read(q, 32, 4), ==, a);
    g_assert_cmphex(sm_xfer(q, false, 4, 0), ==, a);
    bb_write(q, 32, 4, 0x0181);
    g_assert_cmphex(sm_xfer(q, false, 4, 0), ==, b);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-cpsw0-host/rx-status", test_rx_status);
    qtest_add_func("/j784s4-cpsw0-host/rx-fragment", test_rx_fragment);
    qtest_add_func("/j784s4-cpsw0-host/tx-csum-inv", test_tx_csum_inv);
    qtest_add_func("/j784s4-cpsw0-host/pushback", test_host_pushback);
    qtest_add_func("/j784s4-cpsw0-host/oui-super", test_oui_super);
    qtest_add_func("/j784s4-cpsw0-host/mdio-bitbang", test_mdio_bitbang);
    return g_test_run();
}
