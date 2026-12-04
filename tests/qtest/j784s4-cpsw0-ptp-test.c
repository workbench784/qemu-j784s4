/*
 * QTests for the time sync message detection of the CPSW9G (main_cpsw0,
 * 0x0c000000; ti-k3-cpsw with its CPTS): which frames received on, or
 * sent by the host through, Ethernet port 1 make an Ethernet receive
 * (type 4) or transmit (type 5) event, for the VLAN tag walks of Annex D
 * (IPv4/UDP), Annex E (IPv6/UDP) and Annex F (IEEE 802.3) and their
 * enables, and the receive time stamp the host gets in the status words.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Behaviours: TRM SPRUJ52E 12.2.2.3.7.13.5 (EtherTypes and VLAN
 * enables), 12.2.2.3.7.13.5.1 (receive criteria), 12.2.2.3.7.13.5.2
 * (transmit criteria); rows C645, C650, C654-C656, C660-C662, C667, C668,
 * C676, C678, C680, C685-C701, C704-C710 of the docs repo's
 * TRM 12.2.2. Registers: TI's register workbook
 * J784S4_Registers_Public_20250808.xlsx, sheet 70 (cpsw_9xuss_j7am0:
 * PN_TS_CTL 0x22310, PN_TS_SEQ_LTYPE, PN_TS_VLAN_LTYPE, PN_TS_CTL_LTYPE2,
 * PN_TS_CTL2, the CPTS at 0x3D000).
 *
 * The frames go between port 1's socket and the host (main NAVSS UDMA),
 * with CPSW_CONTROL VLAN_AWARE off, so no tag is added or removed on the
 * way (TRM 12.2.1.2.6.4.1) and the decoder sees the frame as it is sent:
 * received frames go to a unicast ALE entry on port 0, host frames are
 * directed to port 1 (TO_PORT). The UDMA set-up follows
 * tests/qtest/ti-k3-cpsw-host-test.c.
 *
 * Case                     rows
 *   rx-annex-d-tags        C654-C656
 *   rx-annex-e-tags        C660-C662, C667, C668
 *   rx-annex-f-ltype2-tags C676, C678, C680
 *   host-rx-tstamp         C650
 *   tx-annex-d             C645, C685-C688
 *   tx-annex-e             C689-C701
 *   tx-annex-f-ltype2      C704-C710
 *
 * -nic order (hw/arm/ti-j784s4.c): MCU_CPSW0, main CPSW1, CPSW9G ports
 * 1-8.
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include <sys/socket.h>
#include "libqtest.h"

#define NSLOT           10
#define SLOT_P1         2       /* -nic slot of CPSW9G port 1 */

#define CPSW9G          0x0C000000ULL
#define NU_CONTROL      0x20004
#define   NU_CTL_P0_ENABLE      (1u << 2)
#define   NU_CTL_P0_RX_PAD      (1u << 14)
#define   NU_CTL_P0_TX_CRC_REMOVE (1u << 13)
#define NU_STAT_PORT_EN 0x20014
#define P0_FLOW_ID_OFFSET 0x21008
#define PN(n, off)      (0x22000 + 0x1000 * ((n) - 1) + (off))
#define PN_TS_CTL       0x310
#define   TS_RX_ANNEX_F         (1u << 0)
#define   TS_RX_VLAN_LT1        (1u << 1)
#define   TS_RX_VLAN_LT2        (1u << 2)
#define   TS_RX_ANNEX_D         (1u << 3)
#define   TS_TX_ANNEX_F         (1u << 4)
#define   TS_TX_VLAN_LT1        (1u << 5)
#define   TS_TX_VLAN_LT2        (1u << 6)
#define   TS_TX_ANNEX_D         (1u << 7)
#define   TS_LTYPE2_EN          (1u << 8)
#define   TS_RX_ANNEX_E         (1u << 9)
#define   TS_TX_ANNEX_E         (1u << 10)
#define   TS_MSG_TYPE_EN(m)     ((uint32_t)(m) << 16)
#define PN_TS_SEQ_LTYPE 0x314
#define PN_TS_VLAN_LTYPE 0x318
#define PN_TS_CTL_LTYPE2 0x31c
#define   TS_107                (1u << 16)
#define   TS_129                (1u << 17)
#define   TS_130                (1u << 18)
#define   TS_131                (1u << 19)
#define   TS_132                (1u << 20)
#define   TS_319                (1u << 21)
#define   TS_320                (1u << 22)
#define   TS_TTL_NONZERO        (1u << 23)
#define   TS_UNI_EN             (1u << 24)
#define PN_TS_CTL2      0x320
#define PN_MAC_CONTROL  0x330
#define MAC_UP          0xa1    /* GMII_EN | GIG | FULLDUPLEX */

#define CPTS(off)       (0x3D000 + (off))
#define CPTS_CONTROL    0x04
#define   CPTS_CTL_EN64         0x20025 /* CPTS_EN, 64-bit, GENF_CLR_EN */
#define   CPTS_CTL_TSTAMP_EN    (1u << 3)
#define CPTS_TS_PUSH    0x0c
#define CPTS_INTSTAT_RAW 0x20
#define CPTS_EVENT_POP  0x30
#define CPTS_EVENT(n)   (0x34 + 4 * (n))
#define CPTS_TS_ADD_VAL 0x4c
#define EV_PUSH         0
#define EV_RX           4
#define EV_TX           5

#define ALE(off)        (0x3E000 + (off))
#define ALE_CONTROL     0x008
#define   ALE_ENABLE            (1u << 31)
#define   ALE_CLEAR_TABLE       (1u << 30)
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
#define CPSW9G_THREAD   0x4A00

#define TXCH            4
#define RXCH            4
#define FLOW0           82
#define NFLOW           16
#define R_TXC           900
#define R_FDQ           901
#define R_RX            902
#define RING_N          16
#define NRXDESC         8
#define MEM             0x90000000ULL
#define RMEM(r)         (MEM + 0x1000 * ((r) == R_TXC ? 1 : (r) == R_FDQ ? 2 : \
                         (r) == R_RX ? 3 : 0))
#define TXDESC(i)       (MEM + 0x10000 + 0x100 * (i))
#define RXDESC(i)       (MEM + 0x20000 + 0x100 * (i))
#define TXBUF(i)        (MEM + 0x100000 + 0x800 * (i))
#define RXBUF(i)        (MEM + 0x200000 + 0x800 * (i))
#define RXBUFLEN        2048
#define PD_TYPE_HOST    (1u << 30)
#define PD_EPIB         (1u << 29)

typedef struct H {
    QTestState *qts;
    int fd;
    unsigned txi, txci, rxi, fdqi;
} H;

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
    return rd(h, CPSW9G + off);
}

static void cwr(H *h, uint32_t off, uint32_t v)
{
    wr(h, CPSW9G + off, v);
}

static void run(H *h, int n)
{
    for (int i = 0; i < n; i++) {
        qtest_clock_step(h->qts, 100000);
    }
}

/* A socket on CPSW9G port 1, hub ports elsewhere. */
static void h_start(H *h)
{
    g_autoptr(GString) cmd = g_string_new("-machine j784s4-evm"
        ",cpsw9g-port1-phy=none,cpsw9g-port2-phy=none -m 4G -nodefaults");
    int sv[2];

    memset(h, 0, sizeof(*h));
    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
    h->fd = sv[0];
    for (int i = 0; i < NSLOT; i++) {
        if (i == SLOT_P1) {
            g_string_append_printf(cmd, " -nic socket,id=nic%d,fd=%d", i,
                                   sv[1]);
        } else {
            g_string_append_printf(cmd, " -nic hubport,id=nic%d,hubid=%d", i,
                                   60 + i);
        }
    }
    h->qts = qtest_init(cmd->str);
    close(sv[1]);
}

static void h_end(H *h)
{
    qtest_quit(h->qts);
    close(h->fd);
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

    seq++;
    m[0] = type | (TISCI_HOST << 16) | ((uint32_t)seq << 24);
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

/* Free host descriptor @i with its buffer, on the free ring. */
static void fdq_give(H *h, unsigned i)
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

/* The address frames for the host carry (a unicast ALE entry, port 0) */
static const uint8_t host_mac[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x60 };
/* The PTP multicast address of host frames (they are directed) */
static const uint8_t ptp_mac[6] = { 0x01, 0x1b, 0x19, 0x00, 0x00, 0x00 };

/*
 * The CPSW9G up for host traffic, VLAN_AWARE off (port 0 enabled, CRC
 * removed towards the host, ALE cleared and enabled with the host's
 * address on port 0, ports 0 and 1 forwarding, MAC 1 up), then the
 * UDMA: Tx channel TXCH to the CPSW's destination thread, Rx channel RXCH
 * with flows FLOW0..FLOW0+NFLOW-1 that pass the status words (psdata),
 * NRXDESC free descriptors, P0 FLOW_ID_OFFSET = FLOW0. Then the CPTS:
 * enabled, 64-bit, and port 1's time sync registers: TS_LTYPE1 88F7h with
 * the sequence id at offset 30, TS_VLAN_LTYPE1 88A8h, TS_VLAN_LTYPE2
 * 8100h, the domain at offset 4, TS_MCAST_TYPE_EN M = 2, and
 * PN_TS_CTL_LTYPE2 = @lt2, PN_TS_CTL = @ctl.
 */
static void host_up(H *h, uint32_t ctl, uint32_t lt2)
{
    h_start(h);
    cwr(h, NU_CONTROL, NU_CTL_P0_ENABLE | NU_CTL_P0_RX_PAD |
        NU_CTL_P0_TX_CRC_REMOVE);
    cwr(h, NU_STAT_PORT_EN, 0x1ff);
    cwr(h, PN(1, PN_MAC_CONTROL), MAC_UP);
    cwr(h, ALE(ALE_CONTROL), ALE_CLEAR_TABLE);
    cwr(h, ALE(ALE_CONTROL), ALE_ENABLE);
    for (unsigned p = 0; p <= 1; p++) {
        cwr(h, ALE(ALE_PORTCTL(p)), PORTSTATE_FORWARD);
    }
    cwr(h, ALE(ALE_TBLW0), ldl_be_p(host_mac + 2));
    cwr(h, ALE(ALE_TBLW1), lduw_be_p(host_mac) | (1u << 28));
    cwr(h, ALE(ALE_TBLW2), 0);
    cwr(h, ALE(ALE_TBLCTL), TBLCTL_WRITE | 10);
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
    for (unsigned i = 0; i < NRXDESC; i++) {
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
    cwr(h, P0_FLOW_ID_OFFSET, FLOW0);

    cwr(h, CPTS(CPTS_TS_ADD_VAL), 3);
    cwr(h, CPTS(CPTS_CONTROL), CPTS_CTL_EN64);
    cwr(h, PN(1, PN_TS_SEQ_LTYPE), (30u << 16) | 0x88f7);
    cwr(h, PN(1, PN_TS_VLAN_LTYPE), (0x8100u << 16) | 0x88a8);
    cwr(h, PN(1, PN_TS_CTL2), (4u << 16) | (1u << 2));
    cwr(h, PN(1, PN_TS_CTL_LTYPE2), lt2);
    cwr(h, PN(1, PN_TS_CTL), ctl);
}

/*
 * One poll of a wait with @end the wall-time deadline. The first
 * WAIT_VPOLLS polls step 100 us of virtual time each; after them what
 * is still awaited (a socket frame, a ring entry) runs on QEMU's main
 * loop in wall time, which on a loaded host may be seconds: so the bound
 * is a wall-time deadline and virtual time no longer moves (as in
 * ti-k3-cpsw-host-test.c). False: give up.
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

static bool ring_wait(H *h, int r)
{
    gint64 end = g_get_monotonic_time() + WAIT_S * G_TIME_SPAN_SECOND;

    for (int i = 0; !ring_occ(h, r); i++) {
        if (!wait_poll(h, i, end)) {
            return false;
        }
    }
    return true;
}

/*
 * One host packet directed to port 1 (TO_PORT), waited for on port 1's
 * socket: it must leave as it was written (at least the 60 byte
 * minimum), tags and all. Its descriptor is taken from the completion
 * ring.
 */
static void host_send(H *h, const uint8_t *f, size_t len)
{
    gint64 end = g_get_monotonic_time() + WAIT_S * G_TIME_SPAN_SECOND;
    unsigned i = h->txi++;
    uint64_t d = TXDESC(i % 32), b = TXBUF(i % 32);
    uint8_t got[RXBUFLEN];
    uint32_t be;

    g_assert_cmpuint(len, >=, 60);
    qtest_memwrite(h->qts, b, f, len);
    qtest_memset(h->qts, d, 0, 0x100);
    qtest_writel(h->qts, d + 0, PD_TYPE_HOST | len);
    qtest_writel(h->qts, d + 8, R_TXC);
    qtest_writel(h->qts, d + 12, 1);                /* TO_PORT 1 */
    qtest_writel(h->qts, d + 24, (uint32_t)b);
    qtest_writel(h->qts, d + 28, (uint32_t)(b >> 32));
    qtest_writel(h->qts, d + 32, len);
    qtest_writel(h->qts, d + 36, len);
    qtest_writel(h->qts, d + 40, (uint32_t)b);
    qtest_writel(h->qts, d + 44, (uint32_t)(b >> 32));
    qtest_writeq(h->qts, RMEM(TXCH) + 8 * (i % RING_N), d);
    wr(h, RING_RT(TXCH) + RT_DB, 1);
    run(h, 20);

    for (int k = 0; ; k++) {
        if (recv(h->fd, &be, 4, MSG_DONTWAIT) == 4) {
            break;
        }
        g_assert_true(wait_poll(h, k, end));
    }
    g_assert_cmpuint(be32_to_cpu(be), ==, len);
    g_assert_cmpint(recv(h->fd, got, len, MSG_WAITALL), ==, (ssize_t)len);
    g_assert_cmpmem(got, len, f, len);
    g_assert_true(ring_wait(h, R_TXC));
    g_assert_cmphex(ring_pop(h, R_TXC, &h->txci) & 0xffffffffffffULL, ==, d);
}

/*
 * One frame into port 1 from the wire, waited for at the host: it must
 * arrive as it was sent. Its status words 0 and 1 (the receive time
 * stamp, TRM Figures 12-87, 12-88) into @ts if given; the descriptor
 * goes back on the free ring.
 */
static void wire_send(H *h, const uint8_t *f, size_t len, uint64_t *ts)
{
    uint32_t be = cpu_to_be32(len), w0;
    uint8_t got[RXBUFLEN];
    uint64_t d, b;

    g_assert_cmpuint(len, >=, 60);
    g_assert_cmpint(send(h->fd, &be, 4, 0), ==, 4);
    g_assert_cmpint(send(h->fd, f, len, 0), ==, (ssize_t)len);
    run(h, 20);
    g_assert_true(ring_wait(h, R_RX));
    d = ring_pop(h, R_RX, &h->rxi) & 0xffffffffffffULL;
    g_assert_cmphex(d, >=, RXDESC(0));
    g_assert_cmphex(d, <, RXDESC(NRXDESC));
    w0 = qtest_readl(h->qts, d);
    g_assert_cmpuint(w0 & 0x3fffff, ==, len);
    b = qtest_readl(h->qts, d + 24) |
        ((uint64_t)(qtest_readl(h->qts, d + 28) & 0xffff) << 32);
    qtest_memread(h->qts, b, got, len);
    g_assert_cmpmem(got, len, f, len);
    if (ts) {
        /* no EPIB by the flow: the status words follow the fixed words */
        g_assert_false(w0 & PD_EPIB);
        g_assert_cmpuint((w0 >> 22) & 0x3f, >=, 2);
        *ts = qtest_readl(h->qts, d + 48) |
              ((uint64_t)qtest_readl(h->qts, d + 52) << 32);
    }
    fdq_give(h, (d - RXDESC(0)) / 0x100);
}

/* The next CPTS event's EVENT_0 to EVENT_3 into @ev; false if none. */
static bool cpts_next(H *h, uint32_t ev[4])
{
    if (!(crd(h, CPTS(CPTS_INTSTAT_RAW)) & 1)) {
        return false;
    }
    for (int i = 0; i < 4; i++) {
        ev[i] = crd(h, CPTS(CPTS_EVENT(i)));
    }
    cwr(h, CPTS(CPTS_EVENT_POP), 1);
    return true;
}

/*
 * The event FIFO now: with @ev exactly one event of @type from port 1
 * with message type @mt, sequence id @seq and domain @dom; else none.
 * Its time stamp into @ts if given.
 */
static void expect_event(H *h, bool ev, unsigned type, unsigned mt,
                         unsigned seq, unsigned dom, uint64_t *ts)
{
    uint32_t e[4];

    if (ev) {
        g_assert_true(cpts_next(h, e));
        g_assert_cmphex(e[1] & 0x1fffffff, ==,
                        (1u << 24) | (type << 20) | (mt << 16) | seq);
        g_assert_cmphex(e[2] & 0xff, ==, dom);
        if (ts) {
            *ts = e[0] | ((uint64_t)e[3] << 32);
        }
    }
    g_assert_false(cpts_next(h, e));
}

/* ---- frames ---- */

typedef struct Frame {
    uint8_t b[160];
    size_t len;
    uint8_t *ip;        /* the byte after the LTYPE */
} Frame;

#define TAG_LT1         0x88a8  /* TS_VLAN_LTYPE1 as host_up() sets it */
#define TAG_LT2         0x8100  /* TS_VLAN_LTYPE2 */
#define DOM_F           0x2a
#define DOM_D           0x03
#define DOM_E           0x04

/* A PTP header at @p: messageType, domainNumber, sequenceId. */
static void ptp_hdr(uint8_t *p, unsigned mt, unsigned dom, unsigned seq)
{
    p[0] = mt;
    p[1] = 2;                           /* versionPTP */
    p[4] = dom;
    stw_be_p(p + 30, seq);
}

/*
 * The addresses (to the host with @rx, else the PTP group address), the
 * tags @tag1 and @tag2 (0: none), each with VID 5, and the LTYPE @lt.
 */
static void eth_hdr(Frame *f, bool rx, uint16_t tag1, uint16_t tag2,
                    uint16_t lt)
{
    static const uint8_t sa[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x01 };
    size_t o = 12;

    memset(f, 0, sizeof(*f));
    memcpy(f->b, rx ? host_mac : ptp_mac, 6);
    memcpy(f->b + 6, sa, 6);
    if (tag1) {
        stw_be_p(f->b + o, tag1);
        stw_be_p(f->b + o + 2, 5);
        o += 4;
    }
    if (tag2) {
        stw_be_p(f->b + o, tag2);
        stw_be_p(f->b + o + 2, 5);
        o += 4;
    }
    stw_be_p(f->b + o, lt);
    f->ip = f->b + o + 2;
    f->len = o + 2;
}

/* Annex F: the PTP message after the LTYPE @lt, domain 2Ah. */
static void frame_f(Frame *f, bool rx, uint16_t tag1, uint16_t tag2,
                    uint16_t lt, unsigned mt, unsigned seq)
{
    eth_hdr(f, rx, tag1, tag2, lt);
    ptp_hdr(f->ip, mt, DOM_F, seq);
    f->len = MAX(f->len + 44, 60);
}

/* Annex D: IPv4 UDP to 224.0.1.129 port 319, TTL 1, domain 3. */
static void frame_d(Frame *f, bool rx, uint16_t tag1, uint16_t tag2,
                    unsigned mt, unsigned seq)
{
    uint8_t *ip;

    eth_hdr(f, rx, tag1, tag2, 0x0800);
    ip = f->ip;
    ip[0] = 0x45;
    ip[8] = 1;
    ip[9] = 17;
    ip[16] = 224, ip[17] = 0, ip[18] = 1, ip[19] = 129;
    stw_be_p(ip + 20, 319);
    stw_be_p(ip + 22, 319);
    ptp_hdr(ip + 28, mt, DOM_D, seq);
    f->len += 28 + 44;
}

/*
 * Annex E: IPv6 UDP to ff0@m::@group port 319, hop limit 1, domain 4.
 */
static void frame_e(Frame *f, bool rx, uint16_t tag1, uint16_t tag2,
                    unsigned m, unsigned group, unsigned mt, unsigned seq)
{
    uint8_t *ip;

    eth_hdr(f, rx, tag1, tag2, 0x86dd);
    ip = f->ip;
    ip[0] = 0x60;
    ip[6] = 17;
    ip[7] = 1;
    ip[24] = 0xff, ip[25] = m;
    stw_be_p(ip + 38, group);
    stw_be_p(ip + 40, 319);
    stw_be_p(ip + 42, 319);
    ptp_hdr(ip + 48, mt, DOM_E, seq);
    f->len += 48 + 44;
}

/* The domain of the frame's annex, from the LTYPE before @f->ip. */
static unsigned frame_dom(const Frame *f)
{
    uint16_t lt = lduw_be_p(f->ip - 2);

    return lt == 0x0800 ? DOM_D : lt == 0x86dd ? DOM_E : DOM_F;
}

/* The PTP message of @f: its type and sequence id. */
static void frame_ptp(const Frame *f, unsigned *mt, unsigned *seq)
{
    uint16_t lt = lduw_be_p(f->ip - 2);
    const uint8_t *p = f->ip + (lt == 0x0800 ? 28 : lt == 0x86dd ? 48 : 0);

    *mt = p[0] & 0xf;
    *seq = lduw_be_p(p + 30);
}

/*
 * @f in the direction @tx (from the host out of port 1, or from the wire
 * into port 1) with PN_TS_CTL = @ctl and PN_TS_CTL_LTYPE2 = @lt2: an
 * Ethernet transmit / receive event of its message with @ev, else none.
 */
static void check(H *h, bool tx, const Frame *f, uint32_t ctl, uint32_t lt2,
                  bool ev)
{
    unsigned mt, seq;

    cwr(h, PN(1, PN_TS_CTL), ctl);
    cwr(h, PN(1, PN_TS_CTL_LTYPE2), lt2);
    frame_ptp(f, &mt, &seq);
    if (tx) {
        host_send(h, f->b, f->len);
    } else {
        wire_send(h, f->b, f->len, NULL);
    }
    expect_event(h, ev, tx ? EV_TX : EV_RX, mt, seq, frame_dom(f), NULL);
}

#define MSG03           TS_MSG_TYPE_EN(0xf)     /* Sync .. Pdelay_Resp */
#define LT2_ALL         (0x88f8 | TS_107 | TS_129 | TS_130 | TS_131 | \
                         TS_132 | TS_319 | TS_320)

/*
 * Receive, Annex D behind VLAN tags (12.2.2.3.7.13.5.1 Annex D item 2
 * b-d; C654-C656): one TS_VLAN_LTYPE1 tag with TS_RX_VLAN_LTYPE1_EN, one
 * TS_VLAN_LTYPE2 tag with TS_RX_VLAN_LTYPE2_EN, the two in that order
 * with both enables; the transmit enables do not serve, and the tags the
 * other way round are no listed sequence.
 */
static void test_rx_annex_d_tags(void)
{
    const uint32_t ctl = MSG03 | TS_RX_ANNEX_D | TS_RX_VLAN_LT1 |
                         TS_RX_VLAN_LT2;
    const uint32_t txv = TS_TX_VLAN_LT1 | TS_TX_VLAN_LT2;
    Frame f;
    H h;

    host_up(&h, ctl, LT2_ALL);
    frame_d(&f, true, 0, 0, 1, 0x100);
    check(&h, false, &f, ctl, LT2_ALL, true);
    /* C654: a TS_VLAN_LTYPE1 tag, then 0800h */
    frame_d(&f, true, TAG_LT1, 0, 1, 0x101);
    check(&h, false, &f, ctl, LT2_ALL, true);
    check(&h, false, &f, (ctl & ~TS_RX_VLAN_LT1) | txv, LT2_ALL, false);
    /* C655: a TS_VLAN_LTYPE2 tag, then 0800h */
    frame_d(&f, true, TAG_LT2, 0, 0, 0x102);
    check(&h, false, &f, ctl, LT2_ALL, true);
    check(&h, false, &f, (ctl & ~TS_RX_VLAN_LT2) | txv, LT2_ALL, false);
    /* C656: LTYPE1 then LTYPE2 tags, then 0800h */
    frame_d(&f, true, TAG_LT1, TAG_LT2, 2, 0x103);
    check(&h, false, &f, ctl, LT2_ALL, true);
    check(&h, false, &f, ctl & ~TS_RX_VLAN_LT2, LT2_ALL, false);
    check(&h, false, &f, ctl & ~TS_RX_VLAN_LT1, LT2_ALL, false);
    /* LTYPE2 then LTYPE1: not one of TI's sequences */
    frame_d(&f, true, TAG_LT2, TAG_LT1, 2, 0x104);
    check(&h, false, &f, ctl, LT2_ALL, false);
    /* the tags alone do not make it Annex D: TS_RX_ANNEX_D_EN off */
    frame_d(&f, true, TAG_LT1, TAG_LT2, 3, 0x105);
    check(&h, false, &f, (ctl & ~TS_RX_ANNEX_D) | TS_TX_ANNEX_D, LT2_ALL,
          false);
    check(&h, false, &f, ctl, LT2_ALL, true);
    h_end(&h);
}

/*
 * Receive, Annex E behind VLAN tags (Annex E item 2 b-d; C660-C662) and
 * the groups FF0M::183 with TS_131 and FF0M::184 with TS_132 (item 6 c,
 * d; C667, C668).
 */
static void test_rx_annex_e_tags(void)
{
    const uint32_t ctl = MSG03 | TS_RX_ANNEX_E | TS_RX_VLAN_LT1 |
                         TS_RX_VLAN_LT2;
    const uint32_t txv = TS_TX_VLAN_LT1 | TS_TX_VLAN_LT2;
    Frame f;
    H h;

    host_up(&h, ctl, LT2_ALL);
    frame_e(&f, true, 0, 0, 2, 0x181, 0, 0x200);
    check(&h, false, &f, ctl, LT2_ALL, true);
    /* C660: a TS_VLAN_LTYPE1 tag, then 86DDh */
    frame_e(&f, true, TAG_LT1, 0, 2, 0x181, 1, 0x201);
    check(&h, false, &f, ctl, LT2_ALL, true);
    check(&h, false, &f, (ctl & ~TS_RX_VLAN_LT1) | txv, LT2_ALL, false);
    /* C661: a TS_VLAN_LTYPE2 tag, then 86DDh */
    frame_e(&f, true, TAG_LT2, 0, 2, 0x181, 2, 0x202);
    check(&h, false, &f, ctl, LT2_ALL, true);
    check(&h, false, &f, (ctl & ~TS_RX_VLAN_LT2) | txv, LT2_ALL, false);
    /* C662: LTYPE1 then LTYPE2 tags, then 86DDh */
    frame_e(&f, true, TAG_LT1, TAG_LT2, 2, 0x181, 3, 0x203);
    check(&h, false, &f, ctl, LT2_ALL, true);
    check(&h, false, &f, ctl & ~TS_RX_VLAN_LT2, LT2_ALL, false);
    check(&h, false, &f, ctl & ~TS_RX_VLAN_LT1, LT2_ALL, false);
    frame_e(&f, true, TAG_LT2, TAG_LT1, 2, 0x181, 3, 0x204);
    check(&h, false, &f, ctl, LT2_ALL, false);
    /* C667: ff02::183 with TS_131 only */
    frame_e(&f, true, 0, 0, 2, 0x183, 1, 0x205);
    check(&h, false, &f, ctl, LT2_ALL & ~TS_131, false);
    check(&h, false, &f, ctl, 0x88f8 | TS_131 | TS_319, true);
    /* C668: ff02::184 with TS_132 only */
    frame_e(&f, true, 0, 0, 2, 0x184, 2, 0x206);
    check(&h, false, &f, ctl, LT2_ALL & ~TS_132, false);
    check(&h, false, &f, ctl, 0x88f8 | TS_132 | TS_319, true);
    h_end(&h);
}

/*
 * Receive, Annex F with TS_LTYPE2 (88F8h here) behind VLAN tags (Annex F
 * item 2; C676, C678, C680): after a TS_VLAN_LTYPE1 tag, after a
 * TS_VLAN_LTYPE2 tag and after both, each time only with TS_LTYPE2_EN
 * and the tag's receive enable.
 */
static void test_rx_annex_f_ltype2_tags(void)
{
    const uint32_t ctl = MSG03 | TS_RX_ANNEX_F | TS_RX_VLAN_LT1 |
                         TS_RX_VLAN_LT2 | TS_LTYPE2_EN;
    Frame f;
    H h;

    host_up(&h, ctl, LT2_ALL);
    /* C676: a TS_VLAN_LTYPE1 tag, then TS_LTYPE2 */
    frame_f(&f, true, TAG_LT1, 0, 0x88f8, 0, 0x301);
    check(&h, false, &f, ctl, LT2_ALL, true);
    check(&h, false, &f, ctl & ~TS_LTYPE2_EN, LT2_ALL, false);
    check(&h, false, &f, ctl & ~TS_RX_VLAN_LT1, LT2_ALL, false);
    /* C678: a TS_VLAN_LTYPE2 tag, then TS_LTYPE2 */
    frame_f(&f, true, TAG_LT2, 0, 0x88f8, 1, 0x302);
    check(&h, false, &f, ctl, LT2_ALL, true);
    check(&h, false, &f, ctl & ~TS_LTYPE2_EN, LT2_ALL, false);
    check(&h, false, &f, ctl & ~TS_RX_VLAN_LT2, LT2_ALL, false);
    /* C680: LTYPE1 then LTYPE2 tags, then TS_LTYPE2 */
    frame_f(&f, true, TAG_LT1, TAG_LT2, 0x88f8, 2, 0x303);
    check(&h, false, &f, ctl, LT2_ALL, true);
    check(&h, false, &f, ctl & ~TS_LTYPE2_EN, LT2_ALL, false);
    check(&h, false, &f, ctl & ~TS_RX_VLAN_LT2, LT2_ALL, false);
    /* a LTYPE that is neither TS_LTYPE1 nor TS_LTYPE2 */
    frame_f(&f, true, TAG_LT1, TAG_LT2, 0x88f9, 2, 0x304);
    check(&h, false, &f, ctl, LT2_ALL, false);
    h_end(&h);
}

/* A time stamp event (TS_PUSH) now: the CPTS time. */
static uint64_t cpts_time(H *h)
{
    uint32_t e[4];

    cwr(h, CPTS(CPTS_TS_PUSH), 1);
    g_assert_true(cpts_next(h, e));
    g_assert_cmpuint((e[1] >> 20) & 0xf, ==, EV_PUSH);
    g_assert_false(cpts_next(h, e));
    return e[0] | ((uint64_t)e[3] << 32);
}

/*
 * The receive time stamp of every frame (12.2.2.3.7.13.5.1: each
 * received packet is time stamped whether or not it is a time sync
 * packet; C650): with CPTS CONTROL TSTAMP_EN the host's status words 0
 * and 1 carry the time the frame arrived, for a frame that is no time
 * sync frame too (between two TS_PUSH times around it); for a time sync
 * frame it is the time stamp of its Ethernet receive event. Without
 * TSTAMP_EN the words are 0.
 */
static void test_host_rx_tstamp(void)
{
    const uint32_t ctl = MSG03 | TS_RX_ANNEX_F;
    uint64_t t0, t1, ts, ev_ts = 0;
    unsigned mt, seq;
    Frame f, g;
    H h;

    host_up(&h, ctl, LT2_ALL);
    /* no time sync frame: an experimental EtherType */
    eth_hdr(&g, true, 0, 0, 0x88b5);
    g.len = 64;
    frame_f(&f, true, 0, 0, 0x88f7, 0, 0x401);
    frame_ptp(&f, &mt, &seq);

    /* TSTAMP_EN off: no time stamp in the status words */
    wire_send(&h, g.b, g.len, &ts);
    g_assert_cmphex(ts, ==, 0);
    expect_event(&h, false, EV_RX, 0, 0, 0, NULL);
    wire_send(&h, f.b, f.len, &ts);
    g_assert_cmphex(ts, ==, 0);
    expect_event(&h, true, EV_RX, mt, seq, DOM_F, NULL);

    cwr(&h, CPTS(CPTS_CONTROL), CPTS_CTL_EN64 | CPTS_CTL_TSTAMP_EN);
    t0 = cpts_time(&h);
    run(&h, 5);
    wire_send(&h, g.b, g.len, &ts);
    expect_event(&h, false, EV_RX, 0, 0, 0, NULL);
    run(&h, 5);
    t1 = cpts_time(&h);
    g_assert_cmphex(ts, >, t0);
    g_assert_cmphex(ts, <, t1);

    run(&h, 5);
    wire_send(&h, f.b, f.len, &ts);
    expect_event(&h, true, EV_RX, mt, seq, DOM_F, &ev_ts);
    g_assert_cmphex(ts, ==, ev_ts);
    g_assert_cmphex(ts, >, t1);
    h_end(&h);
}

/*
 * Transmit, Annex D and the transmit VLAN enables (12.2.2.3.7.13.5: a
 * tag is recognised only with TS_TX_VLAN_LTYPE1_EN / LTYPE2_EN;
 * 12.2.2.3.7.13.5.2 Annex D items 1, 2; C645, C685-C688): the receive
 * enables of the same things do not serve for a frame the host sends.
 */
static void test_tx_annex_d(void)
{
    const uint32_t ctl = MSG03 | TS_TX_ANNEX_D | TS_TX_VLAN_LT1 |
                         TS_TX_VLAN_LT2;
    const uint32_t rxv = TS_RX_VLAN_LT1 | TS_RX_VLAN_LT2;
    Frame f;
    H h;

    host_up(&h, ctl, LT2_ALL);
    /* C685: TS_TX_ANNEX_D_EN */
    frame_d(&f, false, 0, 0, 0, 0x500);
    check(&h, true, &f, ctl, LT2_ALL, true);
    check(&h, true, &f, (ctl & ~TS_TX_ANNEX_D) | TS_RX_ANNEX_D, LT2_ALL,
          false);
    /* C686, C645: a TS_VLAN_LTYPE1 tag with TS_TX_VLAN_LTYPE1_EN */
    frame_d(&f, false, TAG_LT1, 0, 1, 0x501);
    check(&h, true, &f, ctl, LT2_ALL, true);
    check(&h, true, &f, (ctl & ~TS_TX_VLAN_LT1) | rxv, LT2_ALL, false);
    /* C687, C645: a TS_VLAN_LTYPE2 tag with TS_TX_VLAN_LTYPE2_EN */
    frame_d(&f, false, TAG_LT2, 0, 2, 0x502);
    check(&h, true, &f, ctl, LT2_ALL, true);
    check(&h, true, &f, (ctl & ~TS_TX_VLAN_LT2) | rxv, LT2_ALL, false);
    /* C688: LTYPE1 then LTYPE2 tags */
    frame_d(&f, false, TAG_LT1, TAG_LT2, 3, 0x503);
    check(&h, true, &f, ctl, LT2_ALL, true);
    check(&h, true, &f, (ctl & ~TS_TX_VLAN_LT2) | rxv, LT2_ALL, false);
    check(&h, true, &f, (ctl & ~TS_TX_VLAN_LT1) | rxv, LT2_ALL, false);
    frame_d(&f, false, TAG_LT2, TAG_LT1, 3, 0x504);
    check(&h, true, &f, ctl, LT2_ALL, false);
    h_end(&h);
}

/*
 * Transmit, Annex E (12.2.2.3.7.13.5.2 Annex E items 1, 2, 5, 6, 9;
 * C689-C701): the enable, the tag walks, the hop limit with
 * TS_TTL_NONZERO, the FF0M:: groups with their TS_n bits and M in
 * TS_MCAST_TYPE_EN, any destination with TS_UNI_EN, and the message
 * type's bit in TS_MSG_TYPE_EN.
 */
static void test_tx_annex_e(void)
{
    static const struct {
        unsigned group;
        uint32_t bit;
    } groups[] = {
        { 0x181, TS_129 },      /* C695 */
        { 0x182, TS_130 },      /* C696 */
        { 0x183, TS_131 },      /* C697 */
        { 0x184, TS_132 },      /* C698 */
        { 0x06b, TS_107 },      /* C699 */
    };
    const uint32_t ctl = MSG03 | TS_TX_ANNEX_E | TS_TX_VLAN_LT1 |
                         TS_TX_VLAN_LT2;
    const uint32_t rxv = TS_RX_VLAN_LT1 | TS_RX_VLAN_LT2;
    Frame f;
    H h;

    host_up(&h, ctl, LT2_ALL);
    /* C689: TS_TX_ANNEX_E_EN */
    frame_e(&f, false, 0, 0, 2, 0x181, 0, 0x600);
    check(&h, true, &f, ctl, LT2_ALL, true);
    check(&h, true, &f, (ctl & ~TS_TX_ANNEX_E) | TS_RX_ANNEX_E, LT2_ALL,
          false);
    /* C690: a TS_VLAN_LTYPE1 tag, then 86DDh */
    frame_e(&f, false, TAG_LT1, 0, 2, 0x181, 1, 0x601);
    check(&h, true, &f, ctl, LT2_ALL, true);
    check(&h, true, &f, (ctl & ~TS_TX_VLAN_LT1) | rxv, LT2_ALL, false);
    /* C691: a TS_VLAN_LTYPE2 tag, then 86DDh */
    frame_e(&f, false, TAG_LT2, 0, 2, 0x181, 2, 0x602);
    check(&h, true, &f, ctl, LT2_ALL, true);
    check(&h, true, &f, (ctl & ~TS_TX_VLAN_LT2) | rxv, LT2_ALL, false);
    /* C692: LTYPE1 then LTYPE2 tags, then 86DDh */
    frame_e(&f, false, TAG_LT1, TAG_LT2, 2, 0x181, 3, 0x603);
    check(&h, true, &f, ctl, LT2_ALL, true);
    check(&h, true, &f, (ctl & ~TS_TX_VLAN_LT2) | rxv, LT2_ALL, false);
    check(&h, true, &f, (ctl & ~TS_TX_VLAN_LT1) | rxv, LT2_ALL, false);

    /* C693: hop limit 64 only with TS_TTL_NONZERO */
    frame_e(&f, false, 0, 0, 2, 0x181, 0, 0x604);
    f.ip[7] = 64;
    check(&h, true, &f, ctl, LT2_ALL, false);
    check(&h, true, &f, ctl, LT2_ALL | TS_TTL_NONZERO, true);

    /*
     * C694: TS_UNI_EN clear: the destination must be an enabled group:
     * ff02::1 is none, ff05::181 has M = 5, which TS_MCAST_TYPE_EN (M =
     * 2) does not enable; with M = 5 enabled it is one
     */
    frame_e(&f, false, 0, 0, 2, 0x001, 0, 0x605);
    check(&h, true, &f, ctl, LT2_ALL, false);
    frame_e(&f, false, 0, 0, 5, 0x181, 0, 0x606);
    check(&h, true, &f, ctl, LT2_ALL, false);
    cwr(&h, PN(1, PN_TS_CTL2), (4u << 16) | (1u << 5));
    check(&h, true, &f, ctl, LT2_ALL, true);
    cwr(&h, PN(1, PN_TS_CTL2), (4u << 16) | (1u << 2));

    /* C695-C699: each group only with its own TS_n bit */
    for (size_t i = 0; i < ARRAY_SIZE(groups); i++) {
        frame_e(&f, false, 0, 0, 2, groups[i].group, 1, 0x610 + i);
        check(&h, true, &f, ctl, LT2_ALL & ~groups[i].bit, false);
        check(&h, true, &f, ctl, 0x88f8 | groups[i].bit | TS_319, true);
    }

    /* C700: a unicast destination (2001:db8::1) only with TS_UNI_EN */
    frame_e(&f, false, 0, 0, 2, 0x001, 2, 0x620);
    f.ip[24] = 0x20, f.ip[25] = 0x01, f.ip[26] = 0x0d, f.ip[27] = 0xb8;
    check(&h, true, &f, ctl, LT2_ALL, false);
    check(&h, true, &f, ctl, LT2_ALL | TS_UNI_EN, true);

    /* C701: an Announce (Bh) only with its bit in TS_MSG_TYPE_EN */
    frame_e(&f, false, 0, 0, 2, 0x181, 0xb, 0x621);
    check(&h, true, &f, ctl, LT2_ALL, false);
    check(&h, true, &f, ctl | TS_MSG_TYPE_EN(1u << 0xb), LT2_ALL, true);
    h_end(&h);
}

/*
 * Transmit, Annex F with TS_LTYPE2 (88F8h) and the tag walks
 * (12.2.2.3.7.13.5.2 Annex F item 2 b-h; C704-C710): TS_LTYPE2 as the
 * first LTYPE, after a TS_VLAN_LTYPE1 tag, after a TS_VLAN_LTYPE2 tag
 * and after both, and TS_LTYPE1 after a TS_VLAN_LTYPE2 tag. The model
 * wants TS_LTYPE2_EN for every TS_LTYPE2 match (TI's items b, f, h name
 * it; c, e, g, the same sequences, do not).
 */
static void test_tx_annex_f_ltype2(void)
{
    const uint32_t ctl = MSG03 | TS_TX_ANNEX_F | TS_TX_VLAN_LT1 |
                         TS_TX_VLAN_LT2 | TS_LTYPE2_EN;
    const uint32_t rxv = TS_RX_VLAN_LT1 | TS_RX_VLAN_LT2;
    Frame f;
    H h;

    host_up(&h, ctl, LT2_ALL);
    /* C704: TS_LTYPE2 first, with TS_LTYPE2_EN */
    frame_f(&f, false, 0, 0, 0x88f8, 0, 0x700);
    check(&h, true, &f, ctl, LT2_ALL, true);
    check(&h, true, &f, ctl & ~TS_LTYPE2_EN, LT2_ALL, false);
    /* C705, C708: a TS_VLAN_LTYPE1 tag, then TS_LTYPE2 */
    frame_f(&f, false, TAG_LT1, 0, 0x88f8, 1, 0x701);
    check(&h, true, &f, ctl, LT2_ALL, true);
    check(&h, true, &f, ctl & ~TS_LTYPE2_EN, LT2_ALL, false);
    check(&h, true, &f, (ctl & ~TS_TX_VLAN_LT1) | rxv, LT2_ALL, false);
    /* C706: a TS_VLAN_LTYPE2 tag, then TS_LTYPE1 (no TS_LTYPE2_EN) */
    frame_f(&f, false, TAG_LT2, 0, 0x88f7, 2, 0x702);
    check(&h, true, &f, ctl & ~TS_LTYPE2_EN, LT2_ALL, true);
    check(&h, true, &f, (ctl & ~TS_TX_VLAN_LT2) | rxv, LT2_ALL, false);
    /* C707: a TS_VLAN_LTYPE2 tag, then TS_LTYPE2 */
    frame_f(&f, false, TAG_LT2, 0, 0x88f8, 3, 0x703);
    check(&h, true, &f, ctl, LT2_ALL, true);
    check(&h, true, &f, ctl & ~TS_LTYPE2_EN, LT2_ALL, false);
    check(&h, true, &f, (ctl & ~TS_TX_VLAN_LT2) | rxv, LT2_ALL, false);
    /* C709, C710: LTYPE1 then LTYPE2 tags, then TS_LTYPE2 */
    frame_f(&f, false, TAG_LT1, TAG_LT2, 0x88f8, 0, 0x704);
    check(&h, true, &f, ctl, LT2_ALL, true);
    check(&h, true, &f, ctl & ~TS_LTYPE2_EN, LT2_ALL, false);
    check(&h, true, &f, (ctl & ~TS_TX_VLAN_LT2) | rxv, LT2_ALL, false);
    check(&h, true, &f, (ctl & ~TS_TX_VLAN_LT1) | rxv, LT2_ALL, false);
    h_end(&h);
}

/*
 * Transmit, forwarded frames (12.2.2.3.7.13.5.2: every frame sent on an
 * Ethernet port is parsed, and "the packet was sent by host port 0" is
 * one of each annex's criteria): an Annex F Sync from the host out of
 * port 1 makes a type 5 event; the same frame into port 1 forwarded by
 * the ALE out of port 2, with port 2's time sync set the same way, is
 * transmitted (port 2 TXGOODFRAMES) and makes no event.
 */
#define STAT2_TXGOOD    (0x3A000 + 0x200 * 2 + 0x34)

static void test_tx_forwarded(void)
{
    static const uint8_t fwd_mac[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x62 };
    const uint32_t ctl = MSG03 | TS_TX_ANNEX_F;
    gint64 end = g_get_monotonic_time() + WAIT_S * G_TIME_SPAN_SECOND;
    unsigned mt, seq;
    uint32_t be;
    Frame f;
    H h;

    host_up(&h, ctl, LT2_ALL);
    cwr(&h, PN(2, PN_MAC_CONTROL), MAC_UP);
    cwr(&h, ALE(ALE_PORTCTL(2)), PORTSTATE_FORWARD);
    cwr(&h, PN(2, PN_TS_SEQ_LTYPE), (30u << 16) | 0x88f7);
    cwr(&h, PN(2, PN_TS_VLAN_LTYPE), (0x8100u << 16) | 0x88a8);
    cwr(&h, PN(2, PN_TS_CTL2), (4u << 16) | (1u << 2));
    cwr(&h, PN(2, PN_TS_CTL_LTYPE2), LT2_ALL);
    cwr(&h, PN(2, PN_TS_CTL), ctl);
    /* a unicast entry: fwd_mac on port 2 (port number, bits 69:66) */
    cwr(&h, ALE(ALE_TBLW0), ldl_be_p(fwd_mac + 2));
    cwr(&h, ALE(ALE_TBLW1), lduw_be_p(fwd_mac) | (1u << 28));
    cwr(&h, ALE(ALE_TBLW2), 2u << 2);
    cwr(&h, ALE(ALE_TBLCTL), TBLCTL_WRITE | 11);
    run(&h, 10);

    frame_f(&f, false, 0, 0, 0x88f7, 0, 0x700);
    memcpy(f.b, fwd_mac, 6);
    frame_ptp(&f, &mt, &seq);
    /* from the host: an event */
    host_send(&h, f.b, f.len);
    expect_event(&h, true, EV_TX, mt, seq, frame_dom(&f), NULL);

    /* forwarded from port 1 to port 2: sent, no event */
    g_assert_cmpuint(crd(&h, STAT2_TXGOOD), ==, 0);
    be = cpu_to_be32(f.len);
    g_assert_cmpint(send(h.fd, &be, 4, 0), ==, 4);
    g_assert_cmpint(send(h.fd, f.b, f.len, 0), ==, (ssize_t)f.len);
    run(&h, 20);
    for (int k = 0; crd(&h, STAT2_TXGOOD) == 0; k++) {
        g_assert_true(wait_poll(&h, k, end));
    }
    g_assert_cmpuint(crd(&h, STAT2_TXGOOD), ==, 1);
    expect_event(&h, false, EV_TX, mt, seq, frame_dom(&f), NULL);
    h_end(&h);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-cpsw0-ptp/rx-annex-d-tags",
                   test_rx_annex_d_tags);
    qtest_add_func("/j784s4-cpsw0-ptp/rx-annex-e-tags",
                   test_rx_annex_e_tags);
    qtest_add_func("/j784s4-cpsw0-ptp/rx-annex-f-ltype2-tags",
                   test_rx_annex_f_ltype2_tags);
    qtest_add_func("/j784s4-cpsw0-ptp/host-rx-tstamp", test_host_rx_tstamp);
    qtest_add_func("/j784s4-cpsw0-ptp/tx-annex-d", test_tx_annex_d);
    qtest_add_func("/j784s4-cpsw0-ptp/tx-annex-e", test_tx_annex_e);
    qtest_add_func("/j784s4-cpsw0-ptp/tx-annex-f-ltype2",
                   test_tx_annex_f_ltype2);
    qtest_add_func("/j784s4-cpsw0-ptp/tx-forwarded", test_tx_forwarded);
    return g_test_run();
}
