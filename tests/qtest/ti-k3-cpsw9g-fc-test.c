/*
 * QTests for the TI K3 CPSW9G (main_cpsw0, 0x0c000000, register workbook
 * sheet 70 "cpsw_9xuss_j7am0") MAC sliver behaviours of TRM SPRUJ52E
 * 12.2.2.3.6.13 (Ethernet port receive flow control: IEEE 802.3x and
 * 802.1Qbb PFC pause frames the port sends), 12.2.2.3.6.15 (Energy
 * Efficient Ethernet), 12.2.2.3.6.19.8.4 (Tx pause frame statistics),
 * 12.2.2.3.6.12 (header ECC and protect CRC through the ECC aggregator) and
 * 12.2.2.3.6.17 (emulation suspend),
 * measured on port 1 (a socket netdev; receive flow control on ports 2-8
 * too, /rx-flow-ports) with host traffic through the main NAVSS UDMA.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The UDMA set-up (rings, channels, flows, TISCI PSIL_PAIR) is the one of
 * tests/qtest/ti-k3-cpsw-host-test.c and tests/qtest/ti-k3-cpsw2g-host-
 * test.c (which tests the same behaviours on CPSW1): host 12 resources,
 * Tx/Rx channel 4, flows 82-97, rings 900-902, CPSW9G thread 4A00h.
 * -nic order (hw/arm/ti-j784s4.c): MCU_CPSW0, main CPSW1, CPSW9G ports
 * 1-8; port 1 is slot 2.
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include <sys/socket.h>
#include "libqtest.h"

#define NSLOT           10
/*
 * The CPSW9G port under test (1-8; the other cases port 1) and its -nic
 * slot: /rx-flow-ports sets it
 */
static int port_n = 1;
#define SLOT_P1         (port_n + 1)

#define CPSW9G          0x0C000000ULL
#define SS_CONTROL      0x0000C
#define NU_CONTROL      0x20004
#define   NU_CTL_P0_ENABLE      (1u << 2)
#define   NU_CTL_P0_RX_PAD      (1u << 14)
#define   NU_CTL_P0_TX_CRC_REMOVE (1u << 13)
#define NU_STAT_PORT_EN 0x20014
#define NU_EEE_PRESCALE 0x2002c
#define P0(off)         (0x21000 + (off))
#define P0_FLOW_ID_OFFSET 0x008
#define P1(off)         (0x22000 + 0x1000 * (port_n - 1) + (off))
#define PN_PORT_VLAN    0x014
#define PN_PRI_CTL      0x01c
#define   PRI_CTL_RESET         0x9000  /* TX_HOST_BLKS_REM 9 */
#define   RX_FLOW_PRI(m)        ((uint32_t)(m) << 16)
#define PN_IDLE2LPI     0x030
#define PN_LPI2WAKE     0x034
#define PN_EEE_STATUS   0x038
#define PN_SA_L         0x308
#define PN_SA_H         0x30c
#define PN_MAC_CONTROL  0x330
#define   MAC_FULLDUPLEX        (1u << 0)
#define   MAC_RX_FLOW_EN        (1u << 3)
#define   MAC_TX_FLOW_EN        (1u << 4)
#define   MAC_UP                0xa1    /* GMII_EN | GIG | FULLDUPLEX */
#define PN_MAC_RX_PAUSETIMER 0x340
#define PN_MAC_RXN_PAUSETIMER(j) (0x350 + 4 * (j))
#define PN_MAC_TX_PAUSETIMER 0x370
#define PN_MAC_TXN_PAUSETIMER(j) (0x380 + 4 * (j))
#define STATS(p)        (0x3A000 + 0x200 * (p))
#define ST_RXGOOD       0x000
#define ST_TXMULTICAST  0x03c
#define ST_TXPAUSE      0x040
#define ST_FRAMES64     0x068

#define ALE(off)        (0x3E000 + (off))
#define ALE_CONTROL     0x008
#define   ALE_ENABLE            (1u << 31)
#define   ALE_CLEAR_TABLE       (1u << 30)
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
#define   RFA_ERR_RETRY         (1u << 28)  /* RX_ERROR_HANDLING */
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
    unsigned txi, fdqi;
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
 * ports 0-1 forwarding, MAC 1 up), the UDMA with @nfdq free descriptors;
 * with @retry the flows' RX_ERROR_HANDLING set (sheet 210: the UDMAP
 * waits for a descriptor instead of dropping), so a frame for the host
 * waits while there is none: the full destination of 12.2.2.3.6.13.
 */
static void h_up(H *h, int nfdq, bool retry)
{
    g_autoptr(GString) cmd = g_string_new("-machine j784s4-evm"
        " -m 4G -nodefaults");
    int sv[2];

    /* ports 1-4 have EVM PHYs: a fixed link for the one under test */
    if (port_n <= 4) {
        g_string_append_printf(cmd, " -machine cpsw9g-port%d-phy=none",
                               port_n);
    }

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
    cwr(h, ALE(ALE_PORTCTL(port_n)), PORTSTATE_FORWARD);
    run(h, 10);

    ring_setup(h, TXCH);
    ring_setup(h, R_TXC);
    ring_setup(h, R_FDQ);
    ring_setup(h, R_RX);
    wr(h, TCHAN(TXCH) + U_CFG, CFG_CHAN_TYPE_PKT | CFG_BURST_64 | 16);
    wr(h, TCHAN(TXCH) + U_CQ, R_TXC);
    for (int f = FLOW0 - 1; f < FLOW0 + NFLOW; f++) {
        int fl = f < FLOW0 ? RXCH : f;

        wr(h, RFLOW(fl) + RFA,
           RFA_PSINFO | (retry ? RFA_ERR_RETRY : 0) | R_RX);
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
static void sock_send(H *h, const uint8_t *f, size_t len)
{
    uint32_t be = cpu_to_be32(len);

    g_assert_cmpint(send(h->fd[SLOT_P1], &be, 4, 0), ==, 4);
    g_assert_cmpint(send(h->fd[SLOT_P1], f, len, 0), ==, (ssize_t)len);
    run(h, 20);
}

/*
 * The next frame port 1 sends: waited for up to @vpolls steps of 100 us
 * of virtual time, then (with @wall) up to 60 s of wall time, since the
 * socket write may come from QEMU's main loop; -1 if none.
 */
static int sock_wait(H *h, uint8_t *buf, size_t max, int vpolls, bool wall)
{
    gint64 end = g_get_monotonic_time() + 60 * G_TIME_SPAN_SECOND;
    uint32_t be;

    for (int i = 0; ; i++) {
        if (recv(h->fd[SLOT_P1], &be, 4, MSG_DONTWAIT) == 4) {
            uint32_t len = be32_to_cpu(be);

            g_assert_cmpuint(len, <=, max);
            g_assert_cmpint(recv(h->fd[SLOT_P1], buf, len, MSG_WAITALL), ==,
                            len);
            return len;
        }
        if (i < vpolls) {
            run(h, 1);
        } else if (!wall || g_get_monotonic_time() >= end) {
            return -1;
        } else {
            g_usleep(1000);
        }
    }
}

static int sock_recv(H *h, uint8_t *buf, size_t max)
{
    return sock_wait(h, buf, max, 50, true);
}

/* No frame from port 1 within 5 ms of virtual time */
static void expect_none(H *h)
{
    uint8_t b[RXBUFLEN];

    g_assert_cmpint(sock_wait(h, b, sizeof(b), 50, false), <, 0);
}

/* A broadcast from 02:00:00:00:00:01 of 60 bytes, EtherType 88B5h */
static size_t bcast(uint8_t *f)
{
    memset(f, 0, 60);
    memset(f, 0xff, 6);
    f[6] = 0x02;
    f[11] = 0x01;
    stw_be_p(f + 12, 0x88b5);
    return 60;
}

/* Wait for the host to have @n packets on its receive ring */
static void host_wait(H *h, uint32_t n)
{
    gint64 end = g_get_monotonic_time() + 60 * G_TIME_SPAN_SECOND;

    for (int i = 0; ring_occ(h, R_RX) < n; i++) {
        if (i < 50) {
            run(h, 1);
        } else {
            g_assert_cmpint(g_get_monotonic_time(), <, end);
            g_usleep(1000);
        }
    }
    g_assert_cmpuint(ring_occ(h, R_RX), ==, n);
}

static const uint8_t pause_da[6] = { 0x01, 0x80, 0xc2, 0x00, 0x00, 0x01 };
static const uint8_t port_sa[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };

/* Port 1's SA_H/SA_L 02:11:22:33:44:55 (the pause frames' SA) */
static void set_sa(H *h)
{
    cwr(h, P1(PN_SA_H), 0x33221102);
    cwr(h, P1(PN_SA_L), 0x5544);
}

/* An 802.3x pause frame of time @t (TRM 12.2.2.3.6.13.1.2) from port 1 */
static void expect_pause(H *h, uint16_t t)
{
    uint8_t b[RXBUFLEN];

    g_assert_cmpint(sock_recv(h, b, sizeof(b)), ==, 60);
    g_assert_cmpmem(b, 6, pause_da, 6);
    g_assert_cmpmem(b + 6, 6, port_sa, 6);
    g_assert_cmphex(lduw_be_p(b + 12), ==, 0x8808);
    g_assert_cmphex(lduw_be_p(b + 14), ==, 0x0001);
    g_assert_cmphex(lduw_be_p(b + 16), ==, t);
    for (int i = 18; i < 60; i++) {
        g_assert_cmphex(b[i], ==, 0);
    }
}

/*
 * A PFC frame (TRM 12.2.2.3.6.13.2) from port 1: opcode 0101h, priority
 * enable vector @vec, time FFFFh for the priorities in @on, 0 for the
 * others, zero padding to 60 bytes (64 with the FCS)
 */
static void expect_pfc(H *h, uint8_t vec, uint8_t on)
{
    uint8_t b[RXBUFLEN];

    g_assert_cmpint(sock_recv(h, b, sizeof(b)), ==, 60);
    g_assert_cmpmem(b, 6, pause_da, 6);
    g_assert_cmpmem(b + 6, 6, port_sa, 6);
    g_assert_cmphex(lduw_be_p(b + 12), ==, 0x8808);
    g_assert_cmphex(lduw_be_p(b + 14), ==, 0x0101);
    g_assert_cmphex(lduw_be_p(b + 16), ==, vec);
    for (int j = 0; j < 8; j++) {
        g_assert_cmphex(lduw_be_p(b + 18 + 2 * j), ==,
                        (on & (1u << j)) ? 0xffff : 0);
    }
    for (int i = 34; i < 60; i++) {
        g_assert_cmphex(b[i], ==, 0);
    }
}

/*
 * IEEE 802.3x receive flow control on CPSW9G port 1 (TRM 12.2.2.3.6.13,
 * .13.1, .13.1.2; sheet 70 MAC_CONTROL RX_FLOW_EN, MAC_RX_PAUSETIMER;
 * statistics 12.2.2.3.6.19.8.4): a frame for a host port without a free
 * descriptor waits (the full destination), which with RX_FLOW_EN and
 * FULLDUPLEX makes the port send a pause frame (01-80-C2-00-00-01, its
 * SA, 8808h, opcode 1, time FFFFh, zero padded to 64 bytes) at once,
 * even while the port's own transmit is paused (TX_FLOW_EN with
 * MAC_TX_PAUSETIMER loaded); MAC_RX_PAUSETIMER counts FF00h down in
 * 512 ns quanta (1 Gb/s) and another pause goes when it runs out (about
 * 33.4 ms); the frame taken: a pause with time 0. RX_FLOW_EN cleared
 * while a request is out: a pause with time 0 at once. Without
 * FULLDUPLEX or RX_FLOW_EN no pause frame. Each pause frame counts in
 * TXPAUSEFRAMES, Tx multicast and 64-octet frames.
 */
static void test_rx_flow(void)
{
    H h;
    uint8_t f[64];
    uint32_t t, mc, f64;

    h_up(&h, 0, true);
    set_sa(&h);
    cwr(&h, P1(PN_MAC_CONTROL), MAC_UP | MAC_RX_FLOW_EN | MAC_TX_FLOW_EN);
    cwr(&h, P1(PN_MAC_TX_PAUSETIMER), 0xffff);      /* port 1 paused */
    g_assert_cmphex(crd(&h, P1(PN_MAC_TX_PAUSETIMER)), >, 0xf000);
    mc = crd(&h, STATS(1) + ST_TXMULTICAST);
    f64 = crd(&h, STATS(1) + ST_FRAMES64);
    sock_send(&h, f, bcast(f));
    expect_pause(&h, 0xffff);
    g_assert_cmpuint(crd(&h, STATS(1) + ST_TXPAUSE), ==, 1);
    g_assert_cmpuint(crd(&h, STATS(1) + ST_TXMULTICAST), ==, mc + 1);
    g_assert_cmpuint(crd(&h, STATS(1) + ST_FRAMES64), ==, f64 + 1);
    t = crd(&h, P1(PN_MAC_RX_PAUSETIMER));
    g_assert_cmphex(t, <, 0xff00);
    g_assert_cmphex(t, >, 0xe000);
    qtest_clock_step(h.qts, 1000000);
    g_assert_cmphex(crd(&h, P1(PN_MAC_RX_PAUSETIMER)), <, t);
    /* the count runs out: the request again */
    qtest_clock_step(h.qts, 33000000);
    expect_pause(&h, 0xffff);
    g_assert_cmpuint(crd(&h, STATS(1) + ST_TXPAUSE), ==, 2);
    g_assert_cmphex(crd(&h, P1(PN_MAC_RX_PAUSETIMER)), >, 0xe000);

    /* a free descriptor: the frame goes, the request is withdrawn */
    fdq_give(&h, 0);
    host_wait(&h, 1);
    expect_pause(&h, 0);
    g_assert_cmpuint(crd(&h, STATS(1) + ST_TXPAUSE), ==, 3);
    g_assert_cmphex(crd(&h, P1(PN_MAC_RX_PAUSETIMER)), ==, 0);

    /* RX_FLOW_EN cleared with the pause time running: a zero pause */
    sock_send(&h, f, bcast(f));
    expect_pause(&h, 0xffff);
    cwr(&h, P1(PN_MAC_CONTROL), MAC_UP);
    expect_pause(&h, 0);
    g_assert_cmpuint(crd(&h, STATS(1) + ST_TXPAUSE), ==, 5);
    g_assert_cmphex(crd(&h, P1(PN_MAC_RX_PAUSETIMER)), ==, 0);
    fdq_give(&h, 1);
    host_wait(&h, 2);
    expect_none(&h);

    /* half duplex: no pause frame */
    cwr(&h, P1(PN_MAC_CONTROL), (MAC_UP & ~MAC_FULLDUPLEX) | MAC_RX_FLOW_EN);
    sock_send(&h, f, bcast(f));
    expect_none(&h);
    fdq_give(&h, 2);
    host_wait(&h, 3);
    /* RX_FLOW_EN clear: no pause frame */
    cwr(&h, P1(PN_MAC_CONTROL), MAC_UP);
    sock_send(&h, f, bcast(f));
    expect_none(&h);
    g_assert_cmpuint(crd(&h, STATS(1) + ST_TXPAUSE), ==, 5);
    h_end(&h);
}

/*
 * 802.1Qbb receive PFC on CPSW9G port 1 (TRM 12.2.2.3.6.13.2; sheet 70
 * PRI_CTL RX_FLOW_PRI, MAC_RXN_PAUSETIMER_j): with RX_FLOW_PRI not 0 a
 * waiting frame of an enabled priority (the header priority: PORT_VLAN
 * PORT_PRI of an untagged frame through RX_PRI_MAP, reset identity)
 * sends a PFC frame (opcode 0101h, the priority's vector bit, FFFFh for
 * it, zero padded to 64 bytes), MAC_RXN_PAUSETIMER_j counts FF00h down
 * and another goes at 0; the frame taken, the priority's RX_FLOW_PRI bit
 * cleared or RX_FLOW_EN cleared: a frame with the vector bit and time 0.
 * A priority RX_FLOW_PRI leaves out sends nothing. PFC frames go while
 * the port's own transmit priority is paused (TX_FLOW_EN with
 * MAC_TXN_PAUSETIMER_0 loaded). PFC frames are not
 * 802.3x pause frames (TXPAUSEFRAMES stays) but count as Tx multicast.
 */
static void test_rx_pfc(void)
{
    H h;
    uint8_t f[64];
    uint32_t t, mc;

    h_up(&h, 0, true);
    set_sa(&h);
    cwr(&h, P1(PN_PRI_CTL), PRI_CTL_RESET | RX_FLOW_PRI(0x01));
    cwr(&h, P1(PN_MAC_CONTROL), MAC_UP | MAC_RX_FLOW_EN | MAC_TX_FLOW_EN);
    /* port 1's own priority 0 paused: the PFC frame still goes */
    cwr(&h, P1(PN_MAC_TXN_PAUSETIMER(0)), 0xffff);
    g_assert_cmphex(crd(&h, P1(PN_MAC_TXN_PAUSETIMER(0))), >, 0xf000);
    mc = crd(&h, STATS(1) + ST_TXMULTICAST);
    sock_send(&h, f, bcast(f));
    expect_pfc(&h, 0x01, 0x01);
    g_assert_cmpuint(crd(&h, STATS(1) + ST_TXPAUSE), ==, 0);
    g_assert_cmpuint(crd(&h, STATS(1) + ST_TXMULTICAST), ==, mc + 1);
    t = crd(&h, P1(PN_MAC_RXN_PAUSETIMER(0)));
    g_assert_cmphex(t, <, 0xff00);
    g_assert_cmphex(t, >, 0xe000);
    g_assert_cmphex(crd(&h, P1(PN_MAC_RXN_PAUSETIMER(1))), ==, 0);
    g_assert_cmphex(crd(&h, P1(PN_MAC_RX_PAUSETIMER)), ==, 0);
    qtest_clock_step(h.qts, 1000000);
    g_assert_cmphex(crd(&h, P1(PN_MAC_RXN_PAUSETIMER(0))), <, t);
    qtest_clock_step(h.qts, 33000000);
    expect_pfc(&h, 0x01, 0x01);
    /* the frame taken: cancelled */
    fdq_give(&h, 0);
    host_wait(&h, 1);
    expect_pfc(&h, 0x01, 0x00);
    g_assert_cmphex(crd(&h, P1(PN_MAC_RXN_PAUSETIMER(0))), ==, 0);

    /* priority 1 (PORT_PRI 1): its bit, cancelled by clearing it */
    cwr(&h, P1(PN_PORT_VLAN), 1u << 13);
    cwr(&h, P1(PN_PRI_CTL), PRI_CTL_RESET | RX_FLOW_PRI(0x03));
    sock_send(&h, f, bcast(f));
    expect_pfc(&h, 0x02, 0x02);
    g_assert_cmphex(crd(&h, P1(PN_MAC_RXN_PAUSETIMER(1))), >, 0xe000);
    cwr(&h, P1(PN_PRI_CTL), PRI_CTL_RESET | RX_FLOW_PRI(0x01));
    expect_pfc(&h, 0x02, 0x00);
    fdq_give(&h, 1);
    host_wait(&h, 2);
    expect_none(&h);

    /* priority 1 not enabled: nothing */
    sock_send(&h, f, bcast(f));
    expect_none(&h);
    fdq_give(&h, 2);
    host_wait(&h, 3);
    expect_none(&h);

    /* RX_FLOW_EN cleared with priority 0 paused: cancelled */
    cwr(&h, P1(PN_PORT_VLAN), 0);
    sock_send(&h, f, bcast(f));
    expect_pfc(&h, 0x01, 0x01);
    cwr(&h, P1(PN_MAC_CONTROL), MAC_UP);
    expect_pfc(&h, 0x01, 0x00);
    fdq_give(&h, 3);
    host_wait(&h, 4);
    expect_none(&h);
    g_assert_cmpuint(crd(&h, STATS(1) + ST_TXPAUSE), ==, 0);
    h_end(&h);
}

/*
 * Receive flow control on CPSW9G ports 2-8 (TRM 12.2.2.3.6.13.1.2,
 * 12.2.2.3.6.13.2; sheet 70 MAC_RX_PAUSETIMER, MAC_RXN_PAUSETIMER_j of
 * CPSW_NU_ETH_MAC_1..7; port 1 in /rx-flow and /rx-pfc): on each port a
 * frame waiting for a host port without a free descriptor sends an
 * 802.3x pause of time FFFFh and MAC_RX_PAUSETIMER counts FF00h down in
 * 512 ns quanta (1 Gb/s: exactly 100h quanta in 131072 ns of virtual
 * time); the frame taken, a zero pause and MAC_RX_PAUSETIMER 0. Then with
 * PRI_CTL RX_FLOW_PRI enabling priority j = port - 1 (PORT_VLAN PORT_PRI
 * j) a waiting frame sends a PFC frame for j alone, MAC_RXN_PAUSETIMER_j
 * counts FF00h down the same way while the other seven and
 * MAC_RX_PAUSETIMER read 0; the frame taken, the PFC frame with time 0
 * and MAC_RXN_PAUSETIMER_j 0.
 */
static void test_rx_flow_ports(void)
{
    for (port_n = 2; port_n <= 8; port_n++) {
        H h;
        uint8_t f[64];
        unsigned j = port_n - 1;
        uint32_t t;

        h_up(&h, 0, true);
        /*
         * the host flow without an ALE thread is FLOW_ID_OFFSET +
         * (port - 1) * 8 + priority (the model's cpsw_host_flow): the
         * offset brings port n's eight onto flows 82-89, inside the
         * channel's range (the UDMAP drops a flow outside it)
         */
        cwr(&h, P0(P0_FLOW_ID_OFFSET), FLOW0 - 8 * (port_n - 1));
        set_sa(&h);
        cwr(&h, P1(PN_MAC_CONTROL), MAC_UP | MAC_RX_FLOW_EN);
        g_assert_cmphex(crd(&h, P1(PN_MAC_RX_PAUSETIMER)), ==, 0);
        sock_send(&h, f, bcast(f));
        expect_pause(&h, 0xffff);
        t = crd(&h, P1(PN_MAC_RX_PAUSETIMER));
        g_assert_cmphex(t, <, 0xff00);
        g_assert_cmphex(t, >, 0xe000);
        qtest_clock_step(h.qts, 512 * 0x100);
        g_assert_cmphex(crd(&h, P1(PN_MAC_RX_PAUSETIMER)), ==, t - 0x100);
        for (unsigned k = 0; k < 8; k++) {
            g_assert_cmphex(crd(&h, P1(PN_MAC_RXN_PAUSETIMER(k))), ==, 0);
        }
        fdq_give(&h, 0);
        host_wait(&h, 1);
        expect_pause(&h, 0);
        g_assert_cmphex(crd(&h, P1(PN_MAC_RX_PAUSETIMER)), ==, 0);

        /* PFC for priority j */
        cwr(&h, P1(PN_PORT_VLAN), j << 13);
        cwr(&h, P1(PN_PRI_CTL), PRI_CTL_RESET | RX_FLOW_PRI(1u << j));
        sock_send(&h, f, bcast(f));
        expect_pfc(&h, 1u << j, 1u << j);
        t = crd(&h, P1(PN_MAC_RXN_PAUSETIMER(j)));
        g_assert_cmphex(t, <, 0xff00);
        g_assert_cmphex(t, >, 0xe000);
        for (unsigned k = 0; k < 8; k++) {
            if (k != j) {
                g_assert_cmphex(crd(&h, P1(PN_MAC_RXN_PAUSETIMER(k))), ==, 0);
            }
        }
        g_assert_cmphex(crd(&h, P1(PN_MAC_RX_PAUSETIMER)), ==, 0);
        qtest_clock_step(h.qts, 512 * 0x100);
        g_assert_cmphex(crd(&h, P1(PN_MAC_RXN_PAUSETIMER(j))), ==,
                        t - 0x100);
        fdq_give(&h, 1);
        host_wait(&h, 2);
        expect_pfc(&h, 1u << j, 0);
        g_assert_cmphex(crd(&h, P1(PN_MAC_RXN_PAUSETIMER(j))), ==, 0);
        h_end(&h);
    }
    port_n = 1;
}

/*
 * Energy Efficient Ethernet on CPSW9G (TRM 12.2.2.3.6.15; sheet 70
 * CPSW_SS CONTROL EEE_EN, CPSW_NU EEE_PRESCALE, P0/PN IDLE2LPI,
 * LPI2WAKE, EEE_STATUS): with EEE_EN and EEE_PRESCALE 100 one count is
 * 0.5 us (CPPI_ICLK 200 MHz); port 1 (IDLE2LPI 1000) enters transmit LPI
 * 0.5 ms after EEE_EN with no frame sent (TX_LPI, TX_FIFO_HOLD), the host
 * port too (also RX_LPI); a host frame for port 1 wakes P0 (TX_WAKE) and
 * waits port 1's LPI2WAKE 2000 counts (1 ms) with TX_FIFO_HOLD and
 * TX_WAKE before it leaves; after it the idle count runs again
 * (WAIT_IDLE2LPI). EEE_EN cleared: no count, no LPI. Resets 0x62 (port 1)
 * and 0x60 (P0).
 */
static void test_eee(void)
{
    H h;
    uint8_t f[64], b[RXBUFLEN];
    uint32_t good;

    h_up(&h, 4, false);
    g_assert_cmphex(crd(&h, P1(PN_EEE_STATUS)), ==, 0x62);
    g_assert_cmphex(crd(&h, P0(PN_EEE_STATUS)), ==, 0x60);
    cwr(&h, NU_EEE_PRESCALE, 100);
    cwr(&h, P1(PN_IDLE2LPI), 1000);
    cwr(&h, P1(PN_LPI2WAKE), 2000);
    cwr(&h, P0(PN_IDLE2LPI), 1000);
    cwr(&h, P0(PN_LPI2WAKE), 4000);
    /* EEE_EN clear: nothing counts */
    qtest_clock_step(h.qts, 1000000);
    g_assert_cmphex(crd(&h, P1(PN_EEE_STATUS)), ==, 0x62);
    cwr(&h, SS_CONTROL, 1);                         /* EEE_EN */
    g_assert_cmphex(crd(&h, P1(PN_EEE_STATUS)), ==, 0x63);
    g_assert_cmphex(crd(&h, P0(PN_EEE_STATUS)), ==, 0x61);
    qtest_clock_step(h.qts, 400000);
    g_assert_cmphex(crd(&h, P1(PN_EEE_STATUS)), ==, 0x63);
    qtest_clock_step(h.qts, 200000);
    g_assert_cmphex(crd(&h, P1(PN_EEE_STATUS)), ==, 0x76);
    g_assert_cmphex(crd(&h, P0(PN_EEE_STATUS)), ==, 0x76);

    /* a host frame for port 1: the host port wakes, port 1 holds it */
    good = crd(&h, STATS(0) + ST_RXGOOD);
    bcast(f);
    qtest_memwrite(h.qts, TXBUF(0), f, 60);
    qtest_memset(h.qts, TXDESC(0), 0, 0x100);
    qtest_writel(h.qts, TXDESC(0) + 0, PD_TYPE_HOST | 60);
    qtest_writel(h.qts, TXDESC(0) + 8, R_TXC);
    qtest_writel(h.qts, TXDESC(0) + 12, 1);
    qtest_writel(h.qts, TXDESC(0) + 24, (uint32_t)TXBUF(0));
    qtest_writel(h.qts, TXDESC(0) + 28, (uint32_t)(TXBUF(0) >> 32));
    qtest_writel(h.qts, TXDESC(0) + 32, 60);
    qtest_writel(h.qts, TXDESC(0) + 36, 60);
    qtest_writel(h.qts, TXDESC(0) + 40, (uint32_t)TXBUF(0));
    qtest_writel(h.qts, TXDESC(0) + 44, (uint32_t)(TXBUF(0) >> 32));
    qtest_writeq(h.qts, RMEM(TXCH), TXDESC(0));
    wr(&h, RING_RT(TXCH) + RT_DB, 1);
    for (int i = 0; i < 40 && crd(&h, STATS(0) + ST_RXGOOD) == good; i++) {
        qtest_clock_step(h.qts, 5000);
    }
    g_assert_cmpuint(crd(&h, STATS(0) + ST_RXGOOD), ==, good + 1);
    g_assert_cmpint(sock_wait(&h, b, sizeof(b), 0, false), <, 0);
    g_assert_cmphex(crd(&h, P1(PN_EEE_STATUS)), ==, 0x3a);
    g_assert_cmphex(crd(&h, P0(PN_EEE_STATUS)), ==, 0x78);
    qtest_clock_step(h.qts, 1100000);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 60);
    /* sent: the idle count runs again */
    g_assert_cmphex(crd(&h, P1(PN_EEE_STATUS)), ==, 0x63);
    /* EEE_EN cleared: no count, no LPI */
    cwr(&h, SS_CONTROL, 0);
    g_assert_cmphex(crd(&h, P1(PN_EEE_STATUS)), ==, 0x62);
    g_assert_cmphex(crd(&h, P0(PN_EEE_STATUS)), ==, 0x60);
    h_end(&h);
}

/*
 * The EEE clock stop handshake on the 9G (TRM 12.2.2.3.6.15; sheet 69
 * SUBSSYSTEM_STATUS EEE_CLKSTOP_ACK): with the LPSC's EEE_CLKSTOP_REQ
 * (GPIO in "eee-clkstop-req") high, ACK is set only once the host port and
 * all eight Ethernet ports are in LPI, and stays set while REQ is high.
 * With ACK set, a PHY ending its receive LPI (GPIO in "phy-rx-lpi")
 * asserts EEE_CLKSTOP_WAKEUP (GPIO out "eee-clkstop-wakeup"). REQ falling
 * clears ACK on the next read, WAKEUP drops with it, and each port counts
 * LPI2WAKE (TX_WAKE) before it may transmit. Counts of 500 ns as in
 * test_eee.
 */
#define SS_STATUS       0x0001C
#define CPSW9G_PATH     "/machine/soc/main_cpsw0"
#define PNX(n, off)     (0x22000 + 0x1000 * ((n) - 1) + (off))

static void test_eee_clkstop(void)
{
    H h;

    h_up(&h, 4, false);
    qtest_irq_intercept_out_named(h.qts, CPSW9G_PATH, "eee-clkstop-wakeup");
    g_assert_cmphex(crd(&h, SS_STATUS), ==, 0);
    cwr(&h, NU_EEE_PRESCALE, 100);
    cwr(&h, P0(PN_IDLE2LPI), 1000);
    cwr(&h, P0(PN_LPI2WAKE), 4000);
    for (int n = 1; n <= 8; n++) {
        cwr(&h, PNX(n, PN_IDLE2LPI), n == 8 ? 0 : 1000);   /* 8: no LPI */
        cwr(&h, PNX(n, PN_LPI2WAKE), 2000);
    }
    cwr(&h, SS_CONTROL, 1);                         /* EEE_EN */
    qtest_set_irq_in(h.qts, CPSW9G_PATH, "eee-clkstop-req", 0, 1);
    qtest_clock_step(h.qts, 600000);
    for (int n = 1; n <= 7; n++) {
        g_assert_cmphex(crd(&h, PNX(n, PN_EEE_STATUS)) & 4, ==, 4);
    }
    g_assert_cmphex(crd(&h, P0(PN_EEE_STATUS)) & 4, ==, 4);
    g_assert_cmphex(crd(&h, PNX(8, PN_EEE_STATUS)) & 4, ==, 0);
    g_assert_cmphex(crd(&h, SS_STATUS), ==, 0);     /* port 8 not in LPI */

    /* port 8 in LPI too: every port in LPI, ACK */
    cwr(&h, PNX(8, PN_IDLE2LPI), 1000);
    qtest_clock_step(h.qts, 600000);
    g_assert_cmphex(crd(&h, PNX(8, PN_EEE_STATUS)) & 4, ==, 4);
    g_assert_cmphex(crd(&h, SS_STATUS), ==, 1);
    qtest_clock_step(h.qts, 1000000);               /* held while REQ high */
    g_assert_cmphex(crd(&h, SS_STATUS), ==, 1);
    g_assert_false(qtest_get_irq(h.qts, 0));

    /* port 3's PHY ends its receive LPI: WAKEUP */
    qtest_set_irq_in(h.qts, CPSW9G_PATH, "phy-rx-lpi", 2, 0);
    g_assert_true(qtest_get_irq(h.qts, 0));
    g_assert_cmphex(crd(&h, SS_STATUS), ==, 1);

    /* REQ falls: ACK and WAKEUP drop, the ports count LPI2WAKE */
    qtest_set_irq_in(h.qts, CPSW9G_PATH, "eee-clkstop-req", 0, 0);
    g_assert_cmphex(crd(&h, SS_STATUS), ==, 0);
    g_assert_false(qtest_get_irq(h.qts, 0));
    for (int n = 1; n <= 8; n++) {
        g_assert_cmphex(crd(&h, PNX(n, PN_EEE_STATUS)) & 8, ==, 8);
    }
    g_assert_cmphex(crd(&h, P0(PN_EEE_STATUS)) & 8, ==, 8);

    /* REQ high again: port 3's PHY not in receive LPI, no ACK */
    qtest_clock_step(h.qts, 3000000);
    qtest_set_irq_in(h.qts, CPSW9G_PATH, "eee-clkstop-req", 0, 1);
    qtest_clock_step(h.qts, 600000);
    g_assert_cmphex(crd(&h, SS_STATUS), ==, 0);
    qtest_set_irq_in(h.qts, CPSW9G_PATH, "phy-rx-lpi", 2, 1);
    g_assert_cmphex(crd(&h, SS_STATUS), ==, 1);
    qtest_set_irq_in(h.qts, CPSW9G_PATH, "eee-clkstop-req", 0, 0);
    h_end(&h);
}

/*
 * Pause frames sent by software are not counted in TXPAUSEFRAMES (TRM
 * 12.2.2.3.6.19.8.4): a host frame directed to port 1 that is an 802.3x
 * pause frame (01-80-C2-00-00-01, 8808h, opcode 1) goes out as data,
 * counted as a Tx multicast frame only.
 */
static void test_host_pause(void)
{
    H h;
    uint8_t f[64], b[RXBUFLEN];
    uint32_t mc;

    h_up(&h, 4, false);
    memset(f, 0, sizeof(f));
    memcpy(f, pause_da, 6);
    memcpy(f + 6, port_sa, 6);
    stw_be_p(f + 12, 0x8808);
    stw_be_p(f + 14, 0x0001);
    stw_be_p(f + 16, 0x0010);
    mc = crd(&h, STATS(1) + ST_TXMULTICAST);
    qtest_memwrite(h.qts, TXBUF(0), f, 60);
    qtest_memset(h.qts, TXDESC(0), 0, 0x100);
    qtest_writel(h.qts, TXDESC(0) + 0, PD_TYPE_HOST | 60);
    qtest_writel(h.qts, TXDESC(0) + 8, R_TXC);
    qtest_writel(h.qts, TXDESC(0) + 12, 1);         /* to port 1 */
    qtest_writel(h.qts, TXDESC(0) + 24, (uint32_t)TXBUF(0));
    qtest_writel(h.qts, TXDESC(0) + 28, (uint32_t)(TXBUF(0) >> 32));
    qtest_writel(h.qts, TXDESC(0) + 32, 60);
    qtest_writel(h.qts, TXDESC(0) + 36, 60);
    qtest_writel(h.qts, TXDESC(0) + 40, (uint32_t)TXBUF(0));
    qtest_writel(h.qts, TXDESC(0) + 44, (uint32_t)(TXBUF(0) >> 32));
    qtest_writeq(h.qts, RMEM(TXCH), TXDESC(0));
    wr(&h, RING_RT(TXCH) + RT_DB, 1);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 60);
    g_assert_cmpmem(b, 18, f, 18);
    g_assert_cmpuint(crd(&h, STATS(1) + ST_TXPAUSE), ==, 0);
    g_assert_cmpuint(crd(&h, STATS(1) + ST_TXMULTICAST), ==, mc + 1);
    h_end(&h);
}

/*
 * Memory error detection (TRM SPRUJ52E 12.2.2.3.6.12) through the
 * CPSW9G's ECC aggregator (0x02A21000, appendix sheet 9: RAM 0 the ALE
 * RAM, 1-18 the 256-bit packet header RAMs, ECC code in bits 255-208),
 * and emulation suspend (12.2.2.3.6.17, Table 12-168).
 */
#define ECC_AGGR        0x02A21000ULL
#define EA_VECTOR       0x008
#define   VEC_RD_SVBUS          (1u << 15)
#define   VEC_ADDR(a)           ((uint32_t)(a) << 16)
#define EA_SEC_STATUS0  0x040
#define EA_SEC_EN_SET0  0x080
#define EA_DED_STATUS0  0x140
#define EA_DED_EN_SET0  0x180
#define EP_CTRL         0x14
#define EP_ERR_CTRL1    0x18            /* ECC_ROW */
#define EP_ERR_CTRL2    0x1c            /* ECC_BIT1 15:0, ECC_BIT2 31:16 */
#define EP_ERR_STAT1    0x20            /* ECC_BIT1 31:16 */
#define EP_ERR_STAT2    0x24            /* ECC_ROW */
#define CTRL_BASE       0x187
#define CTRL_FORCE_SEC  (1u << 3)
#define CTRL_FORCE_DED  (1u << 4)
#define CTRL_ONCE       (1u << 6)
#define ESM0_RAW(ev)    (0x00700400ULL + ((ev) / 32) * 0x20)
#define ESM_SEC         306             /* CPSW_9XUSS_J7AM0 ECC_SEC_PEND */
#define ESM_DED         307
#define NU_CTL_ECC_CRC_MODE (1u << 31)
#define NU_EM_CONTROL   0x20010
#define INTD_STATUS     0x01500         /* bit 2: STAT_PEND */
#define P0_CONTROL      0x004
#define   P0_RX_ECC_ERR_EN      (1u << 15)
#define   P0_TX_ECC_ERR_EN      (1u << 14)
#define PN_MAC_EMCONTROL 0x3a0
#define   EM_FREE               (1u << 0)
#define   EM_SOFT               (1u << 1)
#define ST_TX_MEM_PROTECT 0x17c
#define CPSW9G_PATH     "/machine/soc/main_cpsw0"

static void ewr(QTestState *q, uint32_t ram, uint32_t off, uint32_t v)
{
    qtest_writel(q, ECC_AGGR + EA_VECTOR, ram);
    qtest_writel(q, ECC_AGGR + off, v);
}

/* a serial read of RAM @ram's wrapper register @off */
static uint32_t erd(QTestState *q, uint32_t ram, uint32_t off)
{
    qtest_writel(q, ECC_AGGR + EA_VECTOR, ram | VEC_RD_SVBUS | VEC_ADDR(off));
    return qtest_readl(q, ECC_AGGR + off);
}

static bool esm0(QTestState *q, int ev)
{
    return qtest_readl(q, ESM0_RAW(ev)) & (1u << (ev % 32));
}

/*
 * Packet header ECC (12.2.2.3.6.12.1): an injection into a header RAM
 * needs P0_CONTROL RX_ECC_ERR_EN or TX_ECC_ERR_EN; then the aggregator
 * reports ECC_ERR_CTRL1's row in ECC_ERR_STAT2 and ECC_ERR_CTRL2's bit in
 * ECC_ERR_STAT1, a bit of the ECC code (255-208) as bit 0, and its ESM
 * event (ECC_PULSE_INTR); a double-bit error in the unused bits 207-200
 * as DED; with ECC_CRC_MODE no header bit is flipped (nothing reported).
 * The ALE RAM is not a header RAM: reported at once as before.
 */
static void test_ecc_header(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm -m 4G -nodefaults");

    qtest_writel(q, ECC_AGGR + EA_SEC_EN_SET0, 0x1f);
    qtest_writel(q, ECC_AGGR + EA_DED_EN_SET0, 0x1f);
    ewr(q, 1, EP_ERR_CTRL1, 7);
    ewr(q, 1, EP_ERR_CTRL2, 5);
    ewr(q, 1, EP_CTRL, CTRL_BASE | CTRL_FORCE_SEC | CTRL_ONCE);
    g_assert_cmphex(qtest_readl(q, ECC_AGGR + EA_SEC_STATUS0), ==, 0);
    g_assert_false(esm0(q, ESM_SEC));

    qtest_writel(q, CPSW9G + P0(P0_CONTROL), P0_TX_ECC_ERR_EN);
    ewr(q, 1, EP_CTRL, CTRL_BASE | CTRL_FORCE_SEC | CTRL_ONCE);
    g_assert_cmphex(qtest_readl(q, ECC_AGGR + EA_SEC_STATUS0), ==, 0x2);
    g_assert_true(esm0(q, ESM_SEC));
    g_assert_cmphex(erd(q, 1, EP_ERR_STAT1) >> 16, ==, 5);
    g_assert_cmphex(erd(q, 1, EP_ERR_STAT2), ==, 7);
    g_assert_cmphex(erd(q, 1, EP_CTRL) & CTRL_FORCE_SEC, ==, 0);

    /* bit 230: in the ECC code, reported as bit 0 */
    qtest_writel(q, CPSW9G + P0(P0_CONTROL), P0_RX_ECC_ERR_EN);
    ewr(q, 2, EP_ERR_CTRL1, 3);
    ewr(q, 2, EP_ERR_CTRL2, 230);
    ewr(q, 2, EP_CTRL, CTRL_BASE | CTRL_FORCE_SEC | CTRL_ONCE);
    g_assert_cmphex(qtest_readl(q, ECC_AGGR + EA_SEC_STATUS0), ==, 0x6);
    g_assert_cmphex(erd(q, 2, EP_ERR_STAT1) >> 16, ==, 0);
    g_assert_cmphex(erd(q, 2, EP_ERR_STAT2), ==, 3);

    /* double-bit in the unused bits 200/201 */
    g_assert_false(esm0(q, ESM_DED));
    ewr(q, 4, EP_ERR_CTRL2, (201u << 16) | 200);
    ewr(q, 4, EP_CTRL, CTRL_BASE | CTRL_FORCE_DED | CTRL_ONCE);
    g_assert_cmphex(qtest_readl(q, ECC_AGGR + EA_DED_STATUS0), ==, 0x10);
    g_assert_true(esm0(q, ESM_DED));

    /* ECC_CRC_MODE: no header bit flipped */
    qtest_writel(q, CPSW9G + NU_CONTROL, NU_CTL_ECC_CRC_MODE);
    ewr(q, 3, EP_CTRL, CTRL_BASE | CTRL_FORCE_SEC | CTRL_ONCE);
    g_assert_cmphex(qtest_readl(q, ECC_AGGR + EA_SEC_STATUS0), ==, 0x6);
    g_assert_cmphex(erd(q, 3, EP_CTRL) & CTRL_FORCE_SEC, ==, CTRL_FORCE_SEC);

    /* the ALE RAM: at once */
    ewr(q, 0, EP_CTRL, CTRL_BASE | CTRL_FORCE_SEC | CTRL_ONCE);
    g_assert_cmphex(qtest_readl(q, ECC_AGGR + EA_SEC_STATUS0), ==, 0x7);
    qtest_quit(q);
}

/* A 60-byte frame @f from the host, directed to port 1 */
static void host_send(H *h, const uint8_t *f)
{
    unsigned i = h->txi++ % RING_N;

    qtest_memwrite(h->qts, TXBUF(i), f, 60);
    qtest_memset(h->qts, TXDESC(i), 0, 0x100);
    qtest_writel(h->qts, TXDESC(i) + 0, PD_TYPE_HOST | 60);
    qtest_writel(h->qts, TXDESC(i) + 8, R_TXC);
    qtest_writel(h->qts, TXDESC(i) + 12, 1);        /* to port 1 */
    qtest_writel(h->qts, TXDESC(i) + 24, (uint32_t)TXBUF(i));
    qtest_writel(h->qts, TXDESC(i) + 28, (uint32_t)(TXBUF(i) >> 32));
    qtest_writel(h->qts, TXDESC(i) + 32, 60);
    qtest_writel(h->qts, TXDESC(i) + 36, 60);
    qtest_writel(h->qts, TXDESC(i) + 40, (uint32_t)TXBUF(i));
    qtest_writel(h->qts, TXDESC(i) + 44, (uint32_t)(TXBUF(i) >> 32));
    qtest_writeq(h->qts, RMEM(TXCH) + 8 * i, TXDESC(i));
    wr(h, RING_RT(TXCH) + RT_DB, 1);
}

/*
 * Packet protect CRC (12.2.2.3.6.12.2): with ECC_CRC_MODE and an ECC_ERR_EN
 * bit, a forced error in a header RAM gives the next frame out a protect
 * CRC error: to the host it is dropped, to port 1 it does not reach the
 * link partner; the egress port's TX_MEMORY_PROTECT_ERROR counts it,
 * STAT_PEND follows; no ECC status. ERROR_ONCE: the next frame is good.
 */
static void test_ecc_protect(void)
{
    H h;
    uint8_t f[64], b[RXBUFLEN];

    h_up(&h, 4, false);
    cwr(&h, NU_CONTROL, NU_CTL_P0_ENABLE | NU_CTL_P0_RX_PAD |
                        NU_CTL_P0_TX_CRC_REMOVE |
                        NU_CTL_ECC_CRC_MODE);
    cwr(&h, P0(P0_CONTROL), P0_RX_ECC_ERR_EN);
    g_assert_cmphex(crd(&h, INTD_STATUS) & 4, ==, 0);

    /* host egress */
    ewr(h.qts, 5, EP_ERR_CTRL2, 3);
    ewr(h.qts, 5, EP_CTRL, CTRL_BASE | CTRL_FORCE_SEC | CTRL_ONCE);
    sock_send(&h, f, bcast(f));
    run(&h, 20);
    g_assert_cmpuint(ring_occ(&h, R_RX), ==, 0);
    g_assert_cmphex(crd(&h, STATS(0) + ST_TX_MEM_PROTECT), ==, 1);
    g_assert_cmphex(crd(&h, INTD_STATUS) & 4, ==, 4);
    g_assert_cmphex(qtest_readl(h.qts, ECC_AGGR + EA_SEC_STATUS0), ==, 0);
    sock_send(&h, f, bcast(f));
    host_wait(&h, 1);
    g_assert_cmphex(crd(&h, STATS(0) + ST_TX_MEM_PROTECT), ==, 1);
    cwr(&h, STATS(0) + ST_TX_MEM_PROTECT, 1);       /* write to decrement */
    g_assert_cmphex(crd(&h, INTD_STATUS) & 4, ==, 0);

    /* Ethernet egress */
    bcast(f);
    ewr(h.qts, 5, EP_CTRL, CTRL_BASE | CTRL_FORCE_SEC | CTRL_ONCE);
    host_send(&h, f);
    expect_none(&h);
    g_assert_cmphex(crd(&h, STATS(1) + ST_TX_MEM_PROTECT), ==, 1);
    host_send(&h, f);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 60);
    g_assert_cmphex(crd(&h, STATS(1) + ST_TX_MEM_PROTECT), ==, 1);

    /* no ECC_ERR_EN: no protect error */
    cwr(&h, P0(P0_CONTROL), 0);
    ewr(h.qts, 5, EP_CTRL, CTRL_BASE | CTRL_FORCE_SEC | CTRL_ONCE);
    host_send(&h, f);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 60);
    g_assert_cmphex(crd(&h, STATS(1) + ST_TX_MEM_PROTECT), ==, 1);
    h_end(&h);
}

/*
 * Emulation suspend (12.2.2.3.6.17, Table 12-168): EMUSUSP high and a
 * submodule's SOFT set, FREE clear suspends it; EMUSUSP low, SOFT clear or
 * FREE set: normal. A suspended port ignores the frames it receives (not
 * counted) and sends none; a suspended core (CPSW_EM_CONTROL_REG) holds
 * frames until the suspend ends.
 */
static void test_emususp(void)
{
    H h;
    uint8_t f[64], b[RXBUFLEN];
    uint32_t good;

    h_up(&h, 8, false);
    cwr(&h, P1(PN_MAC_EMCONTROL), EM_SOFT);
    sock_send(&h, f, bcast(f));             /* EMUSUSP low: normal */
    host_wait(&h, 1);

    qtest_set_irq_in(h.qts, CPSW9G_PATH, "emususp", 0, 1);
    good = crd(&h, STATS(1) + ST_RXGOOD);
    sock_send(&h, f, bcast(f));             /* port 1 suspended */
    run(&h, 20);
    g_assert_cmpuint(ring_occ(&h, R_RX), ==, 1);
    g_assert_cmpuint(crd(&h, STATS(1) + ST_RXGOOD), ==, good);
    host_send(&h, f);
    expect_none(&h);

    cwr(&h, P1(PN_MAC_EMCONTROL), EM_SOFT | EM_FREE);  /* FREE: normal */
    sock_send(&h, f, bcast(f));
    host_wait(&h, 2);
    cwr(&h, P1(PN_MAC_EMCONTROL), 0);                  /* SOFT 0: normal */
    sock_send(&h, f, bcast(f));
    host_wait(&h, 3);
    host_send(&h, f);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 60);

    /* the core suspended (port 1 not): the frame waits */
    cwr(&h, NU_EM_CONTROL, EM_SOFT);
    good = crd(&h, STATS(1) + ST_RXGOOD);
    sock_send(&h, f, bcast(f));
    run(&h, 20);
    g_assert_cmpuint(ring_occ(&h, R_RX), ==, 3);
    qtest_set_irq_in(h.qts, CPSW9G_PATH, "emususp", 0, 0);
    host_wait(&h, 4);
    g_assert_cmpuint(crd(&h, STATS(1) + ST_RXGOOD), ==, good + 1);
    h_end(&h);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-k3-cpsw9g-fc/rx-flow", test_rx_flow);
    qtest_add_func("/ti-k3-cpsw9g-fc/rx-pfc", test_rx_pfc);
    qtest_add_func("/ti-k3-cpsw9g-fc/rx-flow-ports", test_rx_flow_ports);
    qtest_add_func("/ti-k3-cpsw9g-fc/eee", test_eee);
    qtest_add_func("/ti-k3-cpsw9g-fc/eee-clkstop", test_eee_clkstop);
    qtest_add_func("/ti-k3-cpsw9g-fc/host-pause", test_host_pause);
    qtest_add_func("/ti-k3-cpsw9g-fc/ecc-header", test_ecc_header);
    qtest_add_func("/ti-k3-cpsw9g-fc/ecc-protect", test_ecc_protect);
    qtest_add_func("/ti-k3-cpsw9g-fc/emususp", test_emususp);
    return g_test_run();
}
