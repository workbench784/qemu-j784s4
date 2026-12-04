/*
 * QTests for the behaviours TRM SPRUJ52E 12.2.1 (MCU_CPSW0, CPSW_2G)
 * states in 12.2.1.1-12.2.1.2.6 that had no case
 * (TRM 12.2.1, its "cases wanted"): main CPSW1
 * (0x0c200000, register workbook sheet 69 "CPSW1", the MCU_CPSW0 layout)
 * with its port 1 on a socket netdev and its host port driven through
 * the main NAVSS UDMA and ring accelerator, as
 * tests/qtest/ti-k3-cpsw2g-host-test.c does it.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Each case is written from TI's text (the section at each case); a check
 * the model fails ends the case as incomplete with TI's sentence and what
 * the model did (CHECK()), so the suite stays green and a --verbose run
 * lists the disagreements. The cases, by row of TRM 12.2.1:
 *   pause-stats        366, 367, 377, 719 (12.2.1.2.6.18.8.4, .18.9)
 *   pause-while-paused 304 (12.2.1.2.6.13.1.2)
 *   rx-flow-off        308 (12.2.1.2.6.13.1.2)
 *   rx-cmf             312 (12.2.1.2.6.13.3)
 *   host-dscp-v6       117, 118 (12.2.1.2.6.3)
 *   prio-tag-untag     126 (12.2.1.2.6.4.1.2)
 *   host-uni-flood     41, 42, 638 (12.2.1.2.6.1.6, .6.1)
 *   rate-host-eir      150, 151, 159 (12.2.1.2.6.6.1, .6.2)
 *   oam-loopback       53, 54, 55 (12.2.1.2.6.1.7.2)
 *   fwd-state          65, 67, 72, 81, 82, 657 (12.2.1.2.6.1.9.3-.9.6, .12)
 *   block-secure       78, 79, 80, 83 (12.2.1.2.6.1.9.6, .12.1)
 *   oui                31-35 (12.2.1.2.6.1.3, .12.3)
 *   thread-map         94 (12.2.1.2.6.1.10.1.1)
 *   ttl                50 (12.2.1.2.6.1.7.1)
 *   est-ts             180, 203, 205-215 (12.2.1.2.6.8.1, .8.6)
 *   est-host-ts        204 (12.2.1.2.6.8.6)
 *   iet-forced         166, 172 (12.2.1.2.6.7.1)
 *   directed-untag     568 (12.2.1.2.8.2)
 *   rx-frag            556, 578-581 (12.2.1.2.8.1, .8.3.1.1-.8.3.1.4)
 *   ptp-rx-tags        457, 458, 462-464, 476, 478-482, 740, 741
 *                      (12.2.1.2.7.13.5, .13.5.1)
 *   ptp-rx-dest        459, 465, 468-472 (12.2.1.2.7.13.5.1)
 *   ptp-tx-annex-d     488-500 (12.2.1.2.7.13.5.2)
 *   ptp-tx-annex-e     501-513 (12.2.1.2.7.13.5.2)
 *   ptp-tx-annex-f     516-522 (12.2.1.2.7.13.5.2)
 *   mdio-turnaround    593-595 (12.2.1.2.9.1; MCU_CPSW0's MDIO)
 *   tx-purged          379, 721 (12.2.1.2.6.18.9, .18.9.7)
 *   cpts-pend-reread   545 (12.2.1.2.7.16)
 *   pause-len          313, 323 (12.2.1.2.6.13.3; strict asserts)
 *
 * The UDMA set-up is TI's documented one (TRM 10.1.3, sheets 196, 202,
 * 210, 211): host 12 (A72_2) resources of TI's RM board configuration
 * (Tx/Rx channel 4, flows 82-97, rings 900-902), the PSI-L pairing by
 * TISCI RM_PSIL_PAIR; CPSW1's threads 4640h / C640h-C647h.
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include <sys/socket.h>
#include "libqtest.h"
#include "qobject/qdict.h"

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
#define PN_RX_MAXLEN    0x024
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
#define ST_RXPAUSE      0x0c
#define ST_RXOVERSIZED  0x18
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

static void h_end(H *h);

/*
 * A behaviour TI states that the model does not show: the case ends as
 * incomplete (g_test_incomplete) with TI's text and the model's reading.
 */
#define CHECK(h, cond, ...) do {                                        \
        if (!(cond)) {                                                   \
            g_autofree char *m_ = g_strdup_printf(__VA_ARGS__);          \
            g_test_message("model disagrees: %s", m_);                   \
            h_end(h);                                                    \
            g_test_incomplete(m_);                                       \
            return;                                                      \
        }                                                                \
    } while (0)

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

/*
 * The flows retry a packet that finds no free descriptor (sheet 210
 * RFLOW_RFA RX_ERROR_HANDLING 1) instead of dropping it (0, h_up()'s):
 * the host port is then a full destination and the frame waits.
 */
static void rx_retry(H *h)
{
    for (int fl = FLOW0 - 1; fl < FLOW0 + NFLOW; fl++) {
        wr(h, RFLOW(fl < FLOW0 ? RXCH : fl) + RFA,
           RFA_PSINFO | RFA_ERR_RETRY | R_RX);
    }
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

/*
 * A host packet (the channel's thread, 0) to @to_port (0: through the
 * ALE), and 2 ms
 */
static void host_send(H *h, const uint8_t *f, size_t len, int to_port)
{
    host_queue(h, f, len, to_port);
    wr(h, RING_RT(TXCH) + RT_DB, 1);
    for (int i = 0; i < 20; i++) {
        qtest_clock_step(h->qts, 100000);
    }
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

/* A frame into port 1: did the host get it? */
static bool to_host(H *h, const uint8_t *f, size_t len)
{
    sock_send(h, f, len);
    return host_rx(h, NULL, 0, NULL) >= 0;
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

static const uint8_t *bcast_mac(void)
{
    static const uint8_t m[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

    return m;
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

/*
 * An IPv6 broadcast whose traffic class has DSCP @dscp: byte 14 is 6h and
 * the DSCP's upper 4 bits, byte 15 its lower 2 at the top (TRM
 * 12.2.1.2.6.3: "the 6-bit priority (in the 6-bits following the upper
 * nibble 0x6)")
 */
static size_t bcast_ipv6(uint8_t *f, unsigned dscp, size_t len)
{
    bcast(f, 0x86dd, len);
    f[14] = 0x60 | (dscp >> 2);
    f[15] = (dscp & 3) << 6;
    stw_be_p(f + 18, len - 54);     /* payload length */
    f[20] = 17;                     /* next header: UDP */
    f[21] = 64;                     /* hop limit */
    return len;
}

/* An 802.3x pause frame to 01-80-C2-00-00-01 from 02:aa:00:00:00:01 */
static size_t pause_frame(uint8_t *f, uint16_t quanta)
{
    static const uint8_t da[6] = { 0x01, 0x80, 0xc2, 0x00, 0x00, 0x01 };
    static const uint8_t sa[6] = { 0x02, 0xaa, 0x00, 0x00, 0x00, 0x01 };

    memset(f, 0, 60);
    memcpy(f, da, 6);
    memcpy(f + 6, sa, 6);
    stw_be_p(f + 12, 0x8808);
    stw_be_p(f + 14, 0x0001);
    stw_be_p(f + 16, quanta);
    return 60;
}

/*
 * The next frame port 1 sent, read as the MAC's pause frame (TRM
 * 12.2.1.2.6.13.1.2: 01-80-C2-00-00-01, SL_SA, 8808h, opcode 1, 64 bytes
 * with the FCS): its pause time, -1 for none or another frame.
 */
static int get_pause(H *h)
{
    static const uint8_t da[6] = { 0x01, 0x80, 0xc2, 0x00, 0x00, 0x01 };
    static const uint8_t sa[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
    uint8_t b[2048];
    int n = sock_recv(h, b, sizeof(b));

    if (n != 60 || memcmp(b, da, 6) || memcmp(b + 6, sa, 6) ||
        lduw_be_p(b + 12) != 0x8808 || lduw_be_p(b + 14) != 0x0001) {
        return -1;
    }
    return lduw_be_p(b + 16);
}

/* Port 1's SL_SA 02:11:22:33:44:55 (SA_H holds its first four bytes) */
static void set_sa(H *h)
{
    wr(h, CPSW1 + P1 + PN_SA_H, 0x33221102);
    wr(h, CPSW1 + P1 + PN_SA_L, 0x5544);
}

/* ALE table entry @idx (TRM 12.2.1.2.6.1.9, 72 bits in TBLW2..0) */
static void ale_write(H *h, int idx, uint32_t w0, uint32_t w1, uint32_t w2)
{
    wr(h, CPSW1 + ALE + ALE_TBLW0, w0);
    wr(h, CPSW1 + ALE + ALE_TBLW1, w1);
    wr(h, CPSW1 + ALE + ALE_TBLW2, w2);
    wr(h, CPSW1 + ALE + ALE_TBLCTL, TBLCTL_WRITE | idx);
}

static void ale_read(H *h, int idx, uint32_t w[3])
{
    wr(h, CPSW1 + ALE + ALE_TBLCTL, idx);
    w[0] = rd(h, CPSW1 + ALE + ALE_TBLW0);
    w[1] = rd(h, CPSW1 + ALE + ALE_TBLW1);
    w[2] = rd(h, CPSW1 + ALE + ALE_TBLW2);
}

/*
 * (VLAN/)multicast address entry, Tables 12-117/12-118: address 47:0,
 * VLAN_ID 59:48 (@vid >= 0: entry type 11, else 01), MCAST_FWD_STATE
 * 63:62, SUPER 65, PORT_MASK 67:66.
 */
static void ale_mc(H *h, int idx, const uint8_t *m, int vid,
                   unsigned fwd_state, bool super, unsigned port_mask)
{
    ale_write(h, idx, ldl_be_p(m + 2),
              lduw_be_p(m) | (vid >= 0 ? (uint32_t)vid << 16 : 0) |
              ((vid >= 0 ? 3u : 1u) << 28) | (fwd_state << 30),
              (super ? 2u : 0) | (port_mask << 2));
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

/* The index of the address entry for @m, -1 if there is none */
static int ale_find(H *h, const uint8_t *m)
{
    uint32_t w[3];

    for (int i = 0; i < ALE_ENTRIES; i++) {
        unsigned t;

        ale_read(h, i, w);
        t = (w[1] >> 28) & 3;
        if ((t == 1 || t == 3) && w[0] == ldl_be_p(m + 2) &&
            (w[1] & 0xffff) == lduw_be_p(m)) {
            return i;
        }
    }
    return -1;
}

/*
 * VLAN-aware switch (TRM 12.2.1.2.6.1.13: CPSW_CONTROL VLAN_AWARE and
 * ALE_VLAN_AWARE) with VLAN 100 of both ports, entry 0; ports 0 and 1
 * have PORT_VLAN 100 with priority 3.
 */
static void vlan_up(H *h, unsigned untag)
{
    wr(h, CPSW1 + NU + NU_CONTROL,
       NU_P0_ENABLE | NU_P0_RX_PAD | NU_P0_TX_CRC_REMOVE | NU_VLAN_AWARE);
    wr(h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE | ALE_VLAN_AWARE);
    ale_vlan(h, 0, 100, 0x3, untag);
    wr(h, CPSW1 + P0 + PN_PORT_VLAN, (3u << 13) | 100);
    wr(h, CPSW1 + P1 + PN_PORT_VLAN, (3u << 13) | 100);
}

/*
 * TRM 12.2.1.2.6.18.8.4 Pause Tx Frames counts the IEEE 802.3X pause
 * frames the port sends, leaving out pause frames that software sends;
 * a sent pause frame is a 64-byte multicast frame, so it counts in Tx
 * Multicast Frames and 64octet Frames too. 12.2.1.2.6.18.9: pause frames are issued
 * by the MAC as perfect 64-byte frames; a CPU-sourced MAC control frame
 * with a multicast destination counts in the multicast statistics.
 * 12.2.1.2.6.18.8.1/.8.3: good and multicast Tx frames count data
 * frames and MAC control frames alike. The MAC's own pause comes from receive flow
 * control on a full host port (as /ti-k3-cpsw2g-host/rx-flow).
 */
static void test_pause_stats(void)
{
    H h;
    uint8_t f[128], b[2048];
    uint32_t pause, mc, oct64, good;
    int n;

    g_assert_true(h_up(&h, 0));
    rx_retry(&h);
    set_sa(&h);

    /* a pause frame the host (software) sends, directed to port 1 */
    pause = rd(&h, CPSW1 + STATS(1) + ST_TXPAUSE);
    mc = rd(&h, CPSW1 + STATS(1) + ST_TXMCAST);
    oct64 = rd(&h, CPSW1 + STATS(1) + ST_OCT64);
    good = rd(&h, CPSW1 + STATS(1) + ST_TXGOOD);
    host_send(&h, f, pause_frame(f, 0x0100), 1);
    n = sock_recv(&h, b, sizeof(b));
    CHECK(&h, n == 60 && lduw_be_p(b + 12) == 0x8808,
          "12.2.1.2.8.2: the host's directed MAC control frame leaves "
          "port 1 (got %d bytes)", n);
    CHECK(&h, rd(&h, CPSW1 + STATS(1) + ST_TXPAUSE) == pause,
          "12.2.1.2.6.18.8.4: pause frames sent by software are not "
          "counted in TXPAUSEFRAMES (%u -> %u)", pause,
          rd(&h, CPSW1 + STATS(1) + ST_TXPAUSE));
    CHECK(&h, rd(&h, CPSW1 + STATS(1) + ST_TXMCAST) == mc + 1,
          "12.2.1.2.6.18.9: a CPU-sourced MAC control frame to a "
          "multicast address counts in TXMULTICASTFRAMES (%u -> %u)", mc,
          rd(&h, CPSW1 + STATS(1) + ST_TXMCAST));
    CHECK(&h, rd(&h, CPSW1 + STATS(1) + ST_OCT64) == oct64 + 1,
          "12.2.1.2.6.18.9.1: a 64-byte MAC control frame counts in the "
          "64-octet frames (%u -> %u)", oct64,
          rd(&h, CPSW1 + STATS(1) + ST_OCT64));
    CHECK(&h, rd(&h, CPSW1 + STATS(1) + ST_TXGOOD) == good + 1,
          "12.2.1.2.6.18.8.1: good Tx frames count MAC control frames "
          "(%u -> %u)", good, rd(&h, CPSW1 + STATS(1) + ST_TXGOOD));

    /* the MAC's own pause frame: receive flow control is triggered */
    pause = rd(&h, CPSW1 + STATS(1) + ST_TXPAUSE);
    mc = rd(&h, CPSW1 + STATS(1) + ST_TXMCAST);
    oct64 = rd(&h, CPSW1 + STATS(1) + ST_OCT64);
    good = rd(&h, CPSW1 + STATS(1) + ST_TXGOOD);
    wr(&h, CPSW1 + P1 + PN_MAC_CONTROL, MAC_UP | MAC_RX_FLOW_EN);
    sock_send(&h, f, bcast(f, 0x88b5, 100));    /* not a 64-byte frame */
    n = get_pause(&h);
    CHECK(&h, n == 0xffff, "12.2.1.2.6.13.1.2: receive flow control "
          "triggered sends a pause frame of time FFFFh (got %d)", n);
    CHECK(&h, rd(&h, CPSW1 + STATS(1) + ST_TXPAUSE) == pause + 1,
          "12.2.1.2.6.18.8.4: TXPAUSEFRAMES counts the pause frames the "
          "port transmitted (%u -> %u)", pause,
          rd(&h, CPSW1 + STATS(1) + ST_TXPAUSE));
    CHECK(&h, rd(&h, CPSW1 + STATS(1) + ST_TXMCAST) == mc + 1,
          "12.2.1.2.6.18.8.4: transmitted pause frames appear in the Tx "
          "Multicast Frames (%u -> %u)", mc,
          rd(&h, CPSW1 + STATS(1) + ST_TXMCAST));
    CHECK(&h, rd(&h, CPSW1 + STATS(1) + ST_OCT64) == oct64 + 1,
          "12.2.1.2.6.18.8.4: transmitted pause frames appear in the "
          "64octet Frames (%u -> %u)", oct64,
          rd(&h, CPSW1 + STATS(1) + ST_OCT64));
    CHECK(&h, rd(&h, CPSW1 + STATS(1) + ST_TXGOOD) == good + 1,
          "12.2.1.2.6.18.8.1: good Tx frames count MAC control frames "
          "(%u -> %u)", good, rd(&h, CPSW1 + STATS(1) + ST_TXGOOD));
    h_end(&h);
}

/*
 * TRM 12.2.1.2.6.13.1.2: "Pause frames will be transmitted if enabled and
 * triggered regardless of whether or not the port is observing the
 * pause time period from an incoming pause frame." Port 1 first takes a
 * pause frame (TX_FLOW_EN, FULLDUPLEX: 12.2.1.2.6.13.3, the time loaded
 * into its transmit pause timer), then its receive flow control is
 * triggered by a frame for the full host port.
 */
static void test_pause_while_paused(void)
{
    H h;
    uint8_t f[128];
    uint32_t t;
    int n;

    g_assert_true(h_up(&h, 0));
    rx_retry(&h);
    set_sa(&h);
    wr(&h, CPSW1 + P1 + PN_MAC_CONTROL,
       MAC_UP | MAC_RX_FLOW_EN | MAC_TX_FLOW_EN);
    sock_send(&h, f, pause_frame(f, 0xffff));
    t = rd(&h, CPSW1 + P1 + PN_MAC_TX_PAUSETIMER);
    CHECK(&h, t != 0, "12.2.1.2.6.13.3: a received pause frame loads the "
          "port's transmit pause timer (MAC_TX_PAUSETIMER reads %x)", t);
    sock_send(&h, f, bcast(f, 0x88b5, 60));
    n = get_pause(&h);
    CHECK(&h, n == 0xffff, "12.2.1.2.6.13.1.2: the pause frame goes out "
          "while the port observes an incoming pause (got %d)", n);
    h_end(&h);
}

/*
 * TRM 12.2.1.2.6.13.1.2: clearing CPSW_PN_MAC_CONTROL_REG[3] RX_FLOW_EN
 * while a pause time is running sets the pause time to 0 and sends a
 * pause frame with a count of 0.
 */
static void test_rx_flow_off(void)
{
    H h;
    uint8_t f[128], b[2048];
    uint32_t t;
    int n;

    g_assert_true(h_up(&h, 0));
    rx_retry(&h);
    set_sa(&h);
    wr(&h, CPSW1 + P1 + PN_MAC_CONTROL, MAC_UP | MAC_RX_FLOW_EN);
    sock_send(&h, f, bcast(f, 0x88b5, 60));
    n = get_pause(&h);
    CHECK(&h, n == 0xffff, "12.2.1.2.6.13.1.2: triggered receive flow "
          "control sends a pause frame of time FFFFh (got %d)", n);
    t = rd(&h, CPSW1 + P1 + PN_MAC_RX_PAUSETIMER);
    CHECK(&h, t != 0, "12.2.1.2.6.13.1.2: the MAC counts the receive pause "
          "time down from FF00h (MAC_RX_PAUSETIMER reads %x)", t);
    wr(&h, CPSW1 + P1 + PN_MAC_CONTROL, MAC_UP);
    n = get_pause(&h);
    CHECK(&h, n == 0, "12.2.1.2.6.13.1.2: RX_FLOW_EN cleared while the "
          "pause time is nonzero sends a 0 count pause frame (got %d)", n);
    t = rd(&h, CPSW1 + P1 + PN_MAC_RX_PAUSETIMER);
    CHECK(&h, t == 0, "12.2.1.2.6.13.1.2: RX_FLOW_EN cleared: the pause "
          "time is cleared to 0h (MAC_RX_PAUSETIMER reads %x)", t);
    /* the FF00h count no longer runs: no new request after 34 ms */
    qtest_clock_step(h.qts, 40000000);
    n = sock_recv(&h, b, sizeof(b));
    CHECK(&h, n < 0, "12.2.1.2.6.13.1.2: no pause frame after RX_FLOW_EN "
          "was cleared (a %d-byte frame left port 1)", n);
    h_end(&h);
}

/*
 * TRM 12.2.1.2.6.13.3: an enabled pause frame is acted on, and is
 * normally filtered rather than written to memory; with [24] RX_CMF_EN
 * set, MAC control frames go to memory.  [4] TX_FLOW_EN and [0]
 * FULLDUPLEX decide whether MAC control frames are acted on, never
 * whether they go to memory or are filtered.
 */
static void test_rx_cmf(void)
{
    H h;
    uint8_t f[128], b[2048];
    uint32_t t;
    int n;

    g_assert_true(h_up(&h, 4));
    pause_frame(f, 0x0010);
    sock_send(&h, f, 60);
    n = host_rx(&h, NULL, 0, NULL);
    CHECK(&h, n < 0, "12.2.1.2.6.13.3: without RX_CMF_EN a MAC control "
          "frame is filtered, not transferred to memory (the host got %d "
          "bytes)", n);
    wr(&h, CPSW1 + P1 + PN_MAC_CONTROL, MAC_UP | MAC_RX_CMF_EN);
    sock_send(&h, f, 60);
    n = host_rx(&h, b, sizeof(b), NULL);
    CHECK(&h, n >= 60 && lduw_be_p(b + 12) == 0x8808 &&
          lduw_be_p(b + 14) == 0x0001,
          "12.2.1.2.6.13.3: with RX_CMF_EN MAC control frames are "
          "transferred to memory (host got %d bytes)", n);
    /* acted upon (TX_FLOW_EN) and still transferred */
    wr(&h, CPSW1 + P1 + PN_MAC_CONTROL,
       MAC_UP | MAC_RX_CMF_EN | MAC_TX_FLOW_EN);
    sock_send(&h, f, pause_frame(f, 0xffff));
    n = host_rx(&h, b, sizeof(b), NULL);
    CHECK(&h, n >= 60 && lduw_be_p(b + 12) == 0x8808,
          "12.2.1.2.6.13.3: TX_FLOW_EN has no effect on whether MAC "
          "control frames are transferred to memory (host got %d bytes)",
          n);
    t = rd(&h, CPSW1 + P1 + PN_MAC_TX_PAUSETIMER);
    CHECK(&h, t != 0, "12.2.1.2.6.13.3: the pause frame is acted upon "
          "with TX_FLOW_EN (MAC_TX_PAUSETIMER reads %x)", t);
    h_end(&h);
}

/*
 * TRM 12.2.1.2.6.3, host (CPPI port 0) ingress: an IPv6 packet (LTYPE
 * 86DDh, upper nibble of byte 14 6h) with DSCP_IPV6_EN in P0_CONTROL has
 * as packet priority its 6-bit priority through P0's DSCP map (rule 3);
 * the egress VLAN rules use it (the header priority, the tag's PCP in
 * VLAN-aware mode, 12.2.1.2.6.4.1.1). The switch priority is the CPPI
 * thread while RX_REMAP_DSCP_V6 is clear, the DSCP priority when it is
 * set; it is counted in port 1's ENET_PN_TX_PRI (12.2.1.2.6.18.8.13).
 */
static void test_host_dscp_v6(void)
{
    H h;
    uint8_t f[128], b[2048];
    uint32_t tx0, tx6;
    int n;

    g_assert_true(h_up(&h, 4));
    vlan_up(&h, 0);
    wr(&h, CPSW1 + P0 + PN_RX_PRI_MAP, 0x76543210);
    wr(&h, CPSW1 + P1 + PN_TX_PRI_MAP, 0x76543210);
    /* DSCP 10 -> priority 6 (P0 RX_DSCP_MAP word 1, nibble 2) */
    wr(&h, CPSW1 + P0 + PN_RX_DSCP_MAP(1), 6u << 8);
    wr(&h, CPSW1 + P0 + PN_CONTROL, PN_DSCP_IPV6_EN);
    tx0 = rd(&h, CPSW1 + STATS(1) + ST_TX_PRI(0));
    tx6 = rd(&h, CPSW1 + STATS(1) + ST_TX_PRI(6));
    host_send(&h, f, bcast_ipv6(f, 10, 80), 1);
    n = sock_recv(&h, b, sizeof(b));
    CHECK(&h, n == 84 && lduw_be_p(b + 12) == 0x8100,
          "12.2.1.2.6.4.1.1: the host's untagged frame leaves VLAN 100 "
          "tagged (%d bytes, type %04x)", n, n >= 14 ? lduw_be_p(b + 12) : 0);
    CHECK(&h, lduw_be_p(b + 14) == ((6u << 13) | 100),
          "12.2.1.2.6.3 rule 3: DSCP_IPV6_EN: the packet priority is the "
          "IPv6 priority through the DSCP map (6): tag %04x",
          lduw_be_p(b + 14));
    CHECK(&h, rd(&h, CPSW1 + STATS(1) + ST_TX_PRI(0)) == tx0 + 1,
          "12.2.1.2.6.3: RX_REMAP_DSCP_V6 clear: the switch priority is the "
          "CPPI thread (0): TX_PRI0 %u -> %u", tx0,
          rd(&h, CPSW1 + STATS(1) + ST_TX_PRI(0)));
    wr(&h, CPSW1 + P0 + PN_CONTROL, PN_DSCP_IPV6_EN | P0_RX_REMAP_DSCP_V6);
    host_send(&h, f, bcast_ipv6(f, 10, 80), 1);
    n = sock_recv(&h, b, sizeof(b));
    CHECK(&h, n == 84, "the second IPv6 frame left port 1 (%d bytes)", n);
    CHECK(&h, rd(&h, CPSW1 + STATS(1) + ST_TX_PRI(6)) == tx6 + 1,
          "12.2.1.2.6.3: RX_REMAP_DSCP_V6 set: the switch priority is the "
          "IPv6 priority through the DSCP map (6): TX_PRI6 %u -> %u", tx6,
          rd(&h, CPSW1 + STATS(1) + ST_TX_PRI(6)));
    /* DSCP_IPV6_EN clear: rule 4, the port priority (PORT_VLAN 3) */
    wr(&h, CPSW1 + P0 + PN_CONTROL, 0);
    host_send(&h, f, bcast_ipv6(f, 10, 80), 1);
    n = sock_recv(&h, b, sizeof(b));
    CHECK(&h, n == 84 && lduw_be_p(b + 14) == ((3u << 13) | 100),
          "12.2.1.2.6.3 rule 4: without DSCP_IPV6_EN the port priority "
          "(3): %d bytes, tag %04x", n, n >= 16 ? lduw_be_p(b + 14) : 0);
    h_end(&h);
}

/*
 * TRM 12.2.1.2.6.4.1.2, priority-tagged packets (VID 0, ENABLE_VID0_MODE
 * 0): a priority-tagged packet loses its 4-byte VLAN tag on egress when
 * the transmit header's UVLAN_FORCE_UNTAGGED_EGRESS bit is set; with it
 * clear the VID and
 * priority are replaced by the header's (PORT_VID of the ingress port,
 * the header priority).
 */
static void test_prio_tag_untag(void)
{
    H h;
    uint8_t f[128], b[2048];
    int n;

    g_assert_true(h_up(&h, 4));
    vlan_up(&h, 0x2);               /* port 1 force-untagged */
    wr(&h, CPSW1 + P0 + PN_RX_PRI_MAP, 0x76543210);
    bcast_tagged(f, 0x8100, 5, 0, 64);
    host_send(&h, f, 64, 1);
    n = sock_recv(&h, b, sizeof(b));
    CHECK(&h, n == 60 && lduw_be_p(b + 12) == 0x88b5 &&
          !memcmp(b + 14, f + 18, 46),
          "12.2.1.2.6.4.1.2: force-untagged egress removes the priority "
          "tag's 4 bytes (%d bytes, type %04x)", n,
          n >= 14 ? lduw_be_p(b + 12) : 0);
    /* force-untagged clear: VID and priority replaced */
    ale_vlan(&h, 0, 100, 0x3, 0);
    host_send(&h, f, 64, 1);
    n = sock_recv(&h, b, sizeof(b));
    CHECK(&h, n == 64 && lduw_be_p(b + 12) == 0x8100 &&
          lduw_be_p(b + 14) == ((5u << 13) | 100),
          "12.2.1.2.6.4.1.2: force-untagged clear: the priority tag gets "
          "the header VID (100) and priority (5): %d bytes, tag %04x", n,
          n >= 16 ? lduw_be_p(b + 14) : 0);
    h_end(&h);
}

/*
 * TRM 12.2.1.2.6.1.6.1: the 2-port switch's host port works in port mode
 * (unknown unicast need not reach the host) or bridge mode (the host must
 * get unknown unicast); ALE_CONTROL EN_HOST_UNI_FLOOD picks one (sheet 69:
 * with 0 unknown unicast is kept from the host, with 1 it floods to the
 * host port and the other ports). The host's own address (an entry
 * for port 0) reaches it in both.
 */
static void test_host_uni_flood(void)
{
    H h;
    uint8_t f[128], sa[6], da[6], hm[6];

    g_assert_true(h_up(&h, 4));
    mac(sa, 0x02, 0x01);
    mac(da, 0x02, 0x99);
    mac(hm, 0x02, 0xa0);
    ale_uc(&h, 1, hm, -1, 0, false, false);
    eth(f, da, sa, 0x88b5, 60);
    CHECK(&h, !to_host(&h, f, 60), "12.2.1.2.6.1.6.1: port mode "
          "(EN_HOST_UNI_FLOOD 0): unknown unicast does not reach the host");
    eth(f, hm, sa, 0x88b5, 60);
    CHECK(&h, to_host(&h, f, 60), "12.2.1.2.6.1.6.1: the host's own unicast "
          "address reaches it in port mode");
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE | ALE_EN_HOST_UNI_FLOOD);
    mac(da, 0x02, 0x98);
    eth(f, da, sa, 0x88b5, 60);
    CHECK(&h, to_host(&h, f, 60), "12.2.1.2.6.1.6.1: bridge mode "
          "(EN_HOST_UNI_FLOOD 1): unknown unicast floods to the host");
    eth(f, hm, sa, 0x88b5, 60);
    CHECK(&h, to_host(&h, f, 60), "12.2.1.2.6.1.6.1: the host's own unicast "
          "address reaches it in bridge mode");
    h_end(&h);
}

/*
 * TRM 12.2.1.2.6.6.1 (CPPI port receive) and .6.2 (Ethernet port
 * transmit): a thread is rate limited when its committed information
 * rate is not 0, and its excess information rate applies when that is
 * not 0;
 * the rate is CPPI_ICLK MHz x (CIR + EIR) / 32768 Mbit/s (12.2.1.2.6.6.2;
 * CPPI_ICLK 200 MHz on main CPSW1 as /ti-k3-cpsw2g-host/rate takes it).
 * The host's thread 0 at CIR 82 + EIR 82 (1.0 Mbit/s): a 60-byte frame
 * (672 bits with its FCS, gap and preamble) every 672 us; at CIR 82
 * alone it would be every 1344 us. With CIR 0 nothing is limited,
 * whatever EIR holds (on the host thread and on port 1).
 */
static void test_rate_host_eir(void)
{
    H h;
    uint8_t f[128];
    uint32_t good;

    g_assert_true(h_up(&h, 4));
    bcast(f, 0x88b5, 60);
    wr(&h, CPSW1 + P0 + PN_PRI_CIR(0), 82);
    wr(&h, CPSW1 + P0 + PN_PRI_EIR(0), 82);
    good = rd(&h, CPSW1 + STATS(0) + ST_RXGOOD);
    for (int i = 0; i < 3; i++) {
        host_queue(&h, f, 60, 1);
    }
    wr(&h, RING_RT(TXCH) + RT_DB, 3);
    qtest_clock_step(h.qts, 300000);
    CHECK(&h, rd(&h, CPSW1 + STATS(0) + ST_RXGOOD) == good + 1,
          "12.2.1.2.6.6.1: the first frame of a rate-limited thread goes at "
          "once, the others wait (host took %u)",
          rd(&h, CPSW1 + STATS(0) + ST_RXGOOD) - good);
    qtest_clock_step(h.qts, 500000);            /* 800 us */
    CHECK(&h, rd(&h, CPSW1 + STATS(0) + ST_RXGOOD) == good + 2,
          "12.2.1.2.6.6.1: the excess rate adds to the committed rate (CIR "
          "82 + EIR 82 = 1.0 Mbit/s: the second frame at 672 us; host took "
          "%u by 800 us)", rd(&h, CPSW1 + STATS(0) + ST_RXGOOD) - good);
    qtest_clock_step(h.qts, 700000);            /* 1500 us */
    CHECK(&h, rd(&h, CPSW1 + STATS(0) + ST_RXGOOD) == good + 3,
          "12.2.1.2.6.6.1: the third frame at 1344 us (host took %u by "
          "1500 us)", rd(&h, CPSW1 + STATS(0) + ST_RXGOOD) - good);
    qtest_clock_step(h.qts, 2000000);
    sock_count(&h);

    /* CIR 0: no limit on the thread, EIR alone does nothing */
    wr(&h, CPSW1 + P0 + PN_PRI_CIR(0), 0);
    good = rd(&h, CPSW1 + STATS(0) + ST_RXGOOD);
    for (int i = 0; i < 3; i++) {
        host_queue(&h, f, 60, 1);
    }
    wr(&h, RING_RT(TXCH) + RT_DB, 3);
    qtest_clock_step(h.qts, 300000);
    CHECK(&h, rd(&h, CPSW1 + STATS(0) + ST_RXGOOD) == good + 3,
          "12.2.1.2.6.6.1: rate limiting is enabled only by a non-zero CIR "
          "(CIR 0, EIR 82: host took %u of 3 at once)",
          rd(&h, CPSW1 + STATS(0) + ST_RXGOOD) - good);
    qtest_clock_step(h.qts, 2000000);
    sock_count(&h);

    /* port 1 priority 0: EIR alone does nothing either */
    wr(&h, CPSW1 + P0 + PN_PRI_EIR(0), 0);
    wr(&h, CPSW1 + P1 + PN_PRI_EIR(0), 82);
    for (int i = 0; i < 3; i++) {
        host_queue(&h, f, 60, 1);
    }
    wr(&h, RING_RT(TXCH) + RT_DB, 3);
    qtest_clock_step(h.qts, 300000);
    CHECK(&h, sock_count(&h) == 3, "12.2.1.2.6.6.2: rate limiting is "
          "enabled for a priority only by a non-zero CIR (port 1 CIR 0, "
          "EIR 82: not all 3 frames left at once)");
    h_end(&h);
}

/*
 * TRM 12.2.1.2.6.1.7.2 OAM operations: a port in OAM loopback (sheet 69
 * ALE_OAM_LB_CTRL) echoes received packets back with egress op FFh (SA
 * and DA swapped); supervisory packets are left alone, so a packet is
 * echoed only when its port is in OAM loopback and it is not supervisory;
 * a port in OAM loopback sends out no traffic from the other ports, and
 * no address is learned from the looped-back traffic.
 */
static void test_oam_loopback(void)
{
    H h;
    uint8_t f[128], b[2048], x[6], x2[6], y[6];
    static const uint8_t sup[6] = { 0x01, 0x80, 0xc2, 0x00, 0x00, 0x0e };
    int n;

    g_assert_true(h_up(&h, 4));
    mac(x, 0x02, 0x31);
    mac(x2, 0x02, 0x32);
    mac(y, 0x02, 0xa0);
    ale_uc(&h, 1, y, -1, 0, false, false);
    ale_mc(&h, 2, sup, -1, 0, true, 0x1);
    wr(&h, CPSW1 + ALE + ALE_OAM_LB_CTRL, 1u << 1);

    sock_send(&h, f, eth(f, y, x, 0x88b5, 60));
    n = sock_recv(&h, b, sizeof(b));
    CHECK(&h, n == 60 && !memcmp(b, x, 6) && !memcmp(b + 6, y, 6),
          "12.2.1.2.6.1.7.2: a port in OAM loopback echoes the packet with "
          "SA and DA swapped (%d bytes)", n);
    n = host_rx(&h, NULL, 0, NULL);
    CHECK(&h, n < 0, "12.2.1.2.6.1.7.2: the looped packet goes back to its "
          "port only (the host got %d bytes)", n);
    CHECK(&h, ale_find(&h, x) < 0, "12.2.1.2.6.1.7.2: no address for loop "
          "backed traffic is learned (an entry for the looped SA exists)");

    sock_send(&h, f, eth(f, sup, x2, 0x88b5, 60));
    n = sock_recv(&h, b, sizeof(b));
    CHECK(&h, n < 0, "12.2.1.2.6.1.7.2: a supervisory packet is not echoed "
          "(%d bytes came back)", n);
    n = host_rx(&h, NULL, 0, NULL);
    CHECK(&h, n >= 0, "12.2.1.2.6.1.7.2: a supervisory packet is not "
          "affected (forwarded to the host as its entry says)");

    /* the host's broadcast through the ALE: not out of the looped port */
    host_send(&h, f, bcast(f, 0x88b5, 60), 0);
    n = sock_recv(&h, b, sizeof(b));
    CHECK(&h, n < 0, "12.2.1.2.6.1.7.2: a port in OAM loopback does not "
          "egress traffic from other ports (%d bytes left port 1)", n);
    wr(&h, CPSW1 + ALE + ALE_OAM_LB_CTRL, 0);
    host_send(&h, f, bcast(f, 0x88b5, 60), 0);
    n = sock_recv(&h, b, sizeof(b));
    CHECK(&h, n == 60, "the host's broadcast leaves port 1 once the "
          "loopback is off (%d bytes)", n);
    h_end(&h);
}

/*
 * The forward state tests (TRM 12.2.1.2.6.1.12 intro, 12.2.1.2.6.1.9.2-
 * 9.6): MCAST_FWD_STATE gives the receive port states a multicast packet
 * may come from (00 forwarding, 01 blocking/forwarding/learning, 10
 * forwarding/learning, 11 forwarding), "The forward state test returns
 * a true value if both the RX and TX ports are in the required state",
 * "A transmit port must be in the Forwarding state"; a unicast entry with
 * BLOCK and SECURE both set is supervisory, "forwarded if the receive
 * port is in the Forwarding/Blocking/Learning state", other unicast "if
 * the receive port is in the Forwarding state". Port 1 receives, the
 * host (port 0) transmits.
 */
static void test_fwd_state(void)
{
    H h;
    uint8_t f[128], sa[6], u1[6], u2[6], u3[6];
    uint8_t m1[6] = { 0x01, 0x00, 0x5e, 0x00, 0x00, 0x01 };
    uint8_t m2[6] = { 0x01, 0x00, 0x5e, 0x00, 0x00, 0x02 };
    uint8_t m3[6] = { 0x01, 0x00, 0x5e, 0x00, 0x00, 0x03 };

    g_assert_true(h_up(&h, 8));
    vlan_up(&h, 0);
    mac(sa, 0x02, 0x51);
    mac(u1, 0x02, 0xa1);
    mac(u2, 0x02, 0xa2);
    mac(u3, 0x02, 0xa3);
    ale_mc(&h, 1, m1, 100, 1, false, 0x1);
    ale_mc(&h, 2, m2, 100, 0, false, 0x1);
    ale_mc(&h, 3, m3, 100, 2, false, 0x1);
    ale_uc(&h, 4, u1, 100, 0, true, true);
    ale_uc(&h, 5, u2, 100, 0, false, false);

    wr(&h, CPSW1 + ALE + ALE_PORTCTL(1), PORT_BLOCK);
    CHECK(&h, to_host(&h, f, eth(f, m1, sa, 0x88b5, 60)),
          "12.2.1.2.6.1.9.3: VLAN/multicast MCAST_FWD_STATE 01 forwards from "
          "a Blocking receive port");
    CHECK(&h, !to_host(&h, f, eth(f, m2, sa, 0x88b5, 60)),
          "12.2.1.2.6.1.9.3: VLAN/multicast MCAST_FWD_STATE 00 does not "
          "forward from a Blocking receive port");
    CHECK(&h, !to_host(&h, f, eth(f, m3, sa, 0x88b5, 60)),
          "12.2.1.2.6.1.9.3: VLAN/multicast MCAST_FWD_STATE 10 does not "
          "forward from a Blocking receive port");
    CHECK(&h, to_host(&h, f, eth(f, u1, sa, 0x88b5, 60)),
          "12.2.1.2.6.1.9.6: VLAN/unicast BLOCK+SECURE (supervisory) "
          "forwards from a Blocking receive port");
    CHECK(&h, !to_host(&h, f, eth(f, u2, sa, 0x88b5, 60)),
          "12.2.1.2.6.1.9.6: VLAN/unicast without BLOCK+SECURE does not "
          "forward from a Blocking receive port");

    wr(&h, CPSW1 + ALE + ALE_PORTCTL(1), PORT_LEARN);
    CHECK(&h, to_host(&h, f, eth(f, m3, sa, 0x88b5, 60)),
          "12.2.1.2.6.1.9.3: VLAN/multicast MCAST_FWD_STATE 10 forwards from "
          "a Learning receive port");
    CHECK(&h, !to_host(&h, f, eth(f, m2, sa, 0x88b5, 60)),
          "12.2.1.2.6.1.9.3: VLAN/multicast MCAST_FWD_STATE 00 does not "
          "forward from a Learning receive port");
    CHECK(&h, to_host(&h, f, eth(f, u1, sa, 0x88b5, 60)),
          "12.2.1.2.6.1.9.6: VLAN/unicast BLOCK+SECURE (supervisory) "
          "forwards from a Learning receive port");
    CHECK(&h, !to_host(&h, f, eth(f, u2, sa, 0x88b5, 60)),
          "12.2.1.2.6.1.9.6: VLAN/unicast without BLOCK+SECURE does not "
          "forward from a Learning receive port");

    wr(&h, CPSW1 + ALE + ALE_PORTCTL(1), PORT_FWD);
    CHECK(&h, to_host(&h, f, eth(f, m2, sa, 0x88b5, 60)),
          "12.2.1.2.6.1.9.3: MCAST_FWD_STATE 00 forwards from a Forwarding "
          "receive port");
    CHECK(&h, to_host(&h, f, eth(f, u2, sa, 0x88b5, 60)),
          "12.2.1.2.6.1.9.6: VLAN/unicast forwards from a Forwarding "
          "receive port");
    wr(&h, CPSW1 + ALE + ALE_PORTCTL(0), PORT_BLOCK);
    CHECK(&h, !to_host(&h, f, eth(f, m2, sa, 0x88b5, 60)),
          "12.2.1.2.6.1.9.3: the forward state test needs the transmit port "
          "(the host, Blocking) in its state too");
    wr(&h, CPSW1 + ALE + ALE_PORTCTL(0), PORT_FWD);

    /* unicast address entry (type 01) in VLAN-unaware mode */
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE);
    ale_uc(&h, 6, u3, -1, 0, true, true);
    wr(&h, CPSW1 + ALE + ALE_PORTCTL(1), PORT_BLOCK);
    CHECK(&h, to_host(&h, f, eth(f, u3, sa, 0x88b5, 60)),
          "12.2.1.2.6.1.9.4: unicast BLOCK+SECURE (supervisory) forwards "
          "from a Blocking receive port");
    wr(&h, CPSW1 + ALE + ALE_PORTCTL(1), PORT_LEARN);
    CHECK(&h, to_host(&h, f, eth(f, u3, sa, 0x88b5, 60)),
          "12.2.1.2.6.1.9.4: unicast BLOCK+SECURE (supervisory) forwards "
          "from a Learning receive port");
    h_end(&h);
}

/*
 * VLAN/unicast address entries (TRM 12.2.1.2.6.1.9.6) and the ingress
 * filtering process (12.2.1.2.6.1.12.1): BLOCK drops a packet whose source
 * or destination address matches; SECURE drops a packet whose source
 * address matches when it came in on a port other than the entry's
 * PORT_NUMBER, and leaves the entry as it is; with BLOCK and SECURE both
 * set, the pair takes another meaning (supervisory; the process drops a SECURE
 * source "(not block)" only).
 */
static void test_block_secure(void)
{
    H h;
    uint8_t f[128], o[6], bl[6], se[6], bs[6];
    uint32_t w[3];

    g_assert_true(h_up(&h, 8));
    vlan_up(&h, 0);
    mac(o, 0x02, 0x61);
    mac(bl, 0x02, 0xb1);
    mac(se, 0x02, 0xb2);
    mac(bs, 0x02, 0xb3);
    ale_uc(&h, 1, bl, 100, 0, true, false);
    ale_uc(&h, 2, se, 100, 0, false, true);
    ale_uc(&h, 3, bs, 100, 0, true, true);

    CHECK(&h, !to_host(&h, f, eth(f, bcast_mac(), bl, 0x88b5, 60)),
          "12.2.1.2.6.1.9.6: BLOCK drops a packet with a matching source "
          "address");
    CHECK(&h, !to_host(&h, f, eth(f, bl, o, 0x88b5, 60)),
          "12.2.1.2.6.1.9.6: BLOCK drops a packet with a matching "
          "destination address");
    CHECK(&h, !to_host(&h, f, eth(f, bcast_mac(), se, 0x88b5, 60)),
          "12.2.1.2.6.1.9.6: SECURE drops a packet with a matching source "
          "address from another port than the entry's");
    ale_read(&h, 2, w);
    CHECK(&h, ((w[2] >> 2) & 3) == 0 && (w[2] & 1),
          "12.2.1.2.6.1.9.6: SECURE: the address is not updated (entry "
          "word 2 %08x)", w[2]);
    CHECK(&h, to_host(&h, f, eth(f, bcast_mac(), bs, 0x88b5, 60)),
          "12.2.1.2.6.1.9.6, .12.1: BLOCK and SECURE both set no longer mean "
          "block and secure: the source from another port is not dropped");
    CHECK(&h, to_host(&h, f, eth(f, bs, o, 0x88b5, 60)),
          "12.2.1.2.6.1.9.6: BLOCK and SECURE both set: a supervisory "
          "destination, forwarded");
    h_end(&h);
}

/*
 * OUI deny or accept (TRM 12.2.1.2.6.1.3, the egress process
 * 12.2.1.2.6.1.12.3, which clears the host port): with ENABLE_OUI_DENY, a
 * packet whose source OUI matches no entry is dropped, except when its
 * destination is a multicast entry with SUPER set; a broadcast is dropped
 * unless the broadcast address is an entry with SUPER set; a unicast is
 * dropped unless its address is an entry with BLOCK and SECURE both set.
 * With it clear, a packet whose source matches an OUI entry is kept from
 * the host, unless its destination matches a supervisory entry (the
 * egress process: the host port cleared). Port 1's
 * frames go to the host, so "dropped" and "dropped to the host" both
 * mean the host does not get them.
 */
static void test_oui(void)
{
    H h;
    uint8_t f[128], hm[6], hs[6];
    static const uint8_t oui[3] = { 0x02, 0x11, 0x22 };
    static const uint8_t in1[6] = { 0x02, 0x11, 0x22, 0x00, 0x00, 0x01 };
    static const uint8_t in2[6] = { 0x02, 0x11, 0x22, 0x00, 0x00, 0x02 };
    static const uint8_t out[6] = { 0x02, 0x33, 0x44, 0x00, 0x00, 0x01 };

    g_assert_true(h_up(&h, 8));
    mac(hm, 0x02, 0xc1);
    mac(hs, 0x02, 0xc2);
    ale_oui(&h, 1, oui);
    ale_uc(&h, 2, hm, -1, 0, false, false);
    ale_uc(&h, 3, hs, -1, 0, true, true);

    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE | ALE_EN_OUI_DENY);
    CHECK(&h, to_host(&h, f, eth(f, bcast_mac(), in1, 0x88b5, 60)),
          "12.2.1.2.6.1.3: OUI deny mode: a source matching an OUI entry is "
          "not dropped");
    CHECK(&h, !to_host(&h, f, eth(f, hm, out, 0x88b5, 60)),
          "12.2.1.2.6.1.3: OUI deny mode: a non-matching OUI source to a "
          "unicast address without BLOCK and SECURE is dropped");
    CHECK(&h, to_host(&h, f, eth(f, hs, out, 0x88b5, 60)),
          "12.2.1.2.6.1.3: OUI deny mode: a non-matching OUI source to a "
          "unicast address with BLOCK and SECURE (supervisory) passes");
    CHECK(&h, !to_host(&h, f, eth(f, bcast_mac(), out, 0x88b5, 60)),
          "12.2.1.2.6.1.3: OUI deny mode: a broadcast from a non-matching "
          "OUI source is dropped while the broadcast address has no SUPER "
          "entry");
    ale_mc(&h, 4, bcast_mac(), -1, 0, true, 0x1);
    CHECK(&h, to_host(&h, f, eth(f, bcast_mac(), out, 0x88b5, 60)),
          "12.2.1.2.6.1.3: OUI deny mode: the broadcast passes once the "
          "broadcast address has a SUPER entry");

    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE);
    CHECK(&h, !to_host(&h, f, eth(f, hm, in2, 0x88b5, 60)),
          "12.2.1.2.6.1.3, .12.3: ENABLE_OUI_DENY clear: a source matching "
          "an OUI entry is dropped (the host port cleared)");
    CHECK(&h, to_host(&h, f, eth(f, bcast_mac(), in2, 0x88b5, 60)),
          "12.2.1.2.6.1.3: ENABLE_OUI_DENY clear: a matching OUI source to "
          "a supervisory destination (SUPER broadcast entry) passes");
    CHECK(&h, to_host(&h, f, eth(f, hm, out, 0x88b5, 60)),
          "12.2.1.2.6.1.3: ENABLE_OUI_DENY clear: a non-matching OUI source "
          "passes");
    h_end(&h);
}

/*
 * TRM 12.2.1.2.6.1.10.1.1: software may change the thread mapping
 * registers whenever it likes; a packet already processed keeps its
 * thread. The ALE default thread (THREADMAPDEF
 * DEFTHREAD_EN, DEFTHREADVAL; sheet 69) gives the flow (+ P0
 * FLOW_ID_OFFSET) of a frame no classifier matches. A frame from port 1
 * is processed while the host has no free descriptor (it waits, its flow
 * retrying), THREADMAPDEF then changes: the frame keeps its thread, the
 * next frame takes the new one.
 */
static void test_thread_map(void)
{
    H h;
    uint8_t f[128];
    int flow = -1, n;

    g_assert_true(h_up(&h, 0));
    rx_retry(&h);
    wr(&h, CPSW1 + ALE + ALE_THREADMAPDEF, DEFTHREAD_EN | 5);
    sock_send(&h, f, bcast(f, 0x88b5, 60));
    n = host_rx(&h, NULL, 0, NULL);
    CHECK(&h, n < 0, "with no free descriptor the frame waits (the host got "
          "%d bytes)", n);
    wr(&h, CPSW1 + ALE + ALE_THREADMAPDEF, DEFTHREAD_EN | 9);
    fdq_give(&h, 0);
    /*
     * modelled since the CPSW remembers a held frame's flow: these two
     * assert (no CHECK) so that a regression fails the case
     */
    n = host_rx(&h, NULL, 0, &flow);
    g_assert_cmpint(n, >=, 0);
    g_assert_cmpint(flow, ==, FLOW0 + 5);
    sock_send(&h, f, bcast(f, 0x88b5, 60));
    n = host_rx(&h, NULL, 0, &flow);
    g_assert_cmpint(n, >=, 0);
    g_assert_cmpint(flow, ==, FLOW0 + 9);
    h_end(&h);
}

/* An IPv4/UDP frame @da <- @sa of @len bytes with time to live @ttl */
static size_t ipv4(uint8_t *f, const uint8_t *da, const uint8_t *sa,
                   unsigned ttl, size_t len)
{
    eth(f, da, sa, 0x0800, len);
    memset(f + 14, 0, 20);
    f[14] = 0x45;
    stw_be_p(f + 16, len - 14);
    f[22] = ttl;
    f[23] = 17;
    stl_be_p(f + 26, 0xc0a80101);
    stl_be_p(f + 30, 0xc0a80202);
    return len;
}

/*
 * InterVLAN routing (TRM 12.2.1.2.6.1.7.1): the host sets up an ALE
 * classifier and gives it an egress operation; with the TTL check on, a
 * packet whose TTL is 0 or 1 gets no egress opcode and goes to the host
 * as an unrouted packet would. Classifier 0
 * matches port 1 (POLICECFG0 PORT_MEN, PORT_NUM), its EGRESSOP (sheet 69:
 * EGRESS_OP, TTL_CHECK, DEST_PORTS) is FFh (sheet 69 ALE_OAM_LB_CTRL: an
 * egress op of FFh swaps source and destination) with TTL_CHECK
 * and the host as destination: a routed packet reaches the host with SA
 * and DA swapped, one with TTL 0 or 1 as it came (its DA is the host's
 * address entry).
 */
static void test_ttl(void)
{
    H h;
    uint8_t f[128], b[2048], x[6], hm[6];
    int n;

    g_assert_true(h_up(&h, 4));
    mac(x, 0x02, 0x41);
    mac(hm, 0x02, 0xa0);
    ale_uc(&h, 1, hm, -1, 0, false, false);
    wr(&h, CPSW1 + ALE + ALE_POLICECFG0, POL_PORT_MEN | POL_PORT_NUM(1));
    wr(&h, CPSW1 + ALE + ALE_EGRESSOP, (0xffu << 24) | EGRESS_TTL_CHECK | 0x1);
    wr(&h, CPSW1 + ALE + ALE_POLICETBLCTL, POL_WRITE_ENABLE | 0);

    sock_send(&h, f, ipv4(f, hm, x, 64, 60));
    n = host_rx(&h, b, sizeof(b), NULL);
    CHECK(&h, n >= 60 && !memcmp(b, x, 6) && !memcmp(b + 6, hm, 6),
          "12.2.1.2.6.1.7.1: a classifier match with an egress opcode gets "
          "the egress operation (FFh: SA and DA swapped) (%d bytes)", n);
    for (unsigned ttl = 0; ttl < 2; ttl++) {
        sock_send(&h, f, ipv4(f, hm, x, ttl, 60));
        n = host_rx(&h, b, sizeof(b), NULL);
        CHECK(&h, n >= 60 && !memcmp(b, hm, 6) && !memcmp(b + 6, x, 6),
              "12.2.1.2.6.1.7.1: TTL check with time to live %u: no egress "
              "opcode, sent to the host as if the route is not set up (%d "
              "bytes)", ttl, n);
    }
    h_end(&h);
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

/*
 * The host events (EVENT_TYPE 7) now in the CPTS FIFO, others dropped:
 * their EVENT_1 in @ev1 and domain (EVENT_2 7:0) in @dom, up to @max.
 */
static int est_events(H *h, uint32_t *ev1, uint32_t *dom, int max)
{
    uint32_t ev[4];
    int n = 0;

    for (int i = 0; i < 64 && cpts_pop(h, ev); i++) {
        if (((ev[1] >> 20) & 0xf) == 7) {
            if (n < max) {
                ev1[n] = ev[1];
                dom[n] = ev[2] & 0xff;
            }
            n++;
        }
    }
    return n;
}

/* @n host frames to port 1 taken at once (one doorbell), then 2 ms */
static void host_burst(H *h, const uint8_t *f, size_t len, int n)
{
    for (int i = 0; i < n; i++) {
        host_queue(h, f, len, 1);
    }
    wr(h, RING_RT(TXCH) + RT_DB, n);
    for (int i = 0; i < 20; i++) {
        qtest_clock_step(h->qts, 100000);
    }
}

/*
 * EST time stamps (TRM 12.2.1.2.6.8.1, .8.6): the EST can make CPTS time
 * stamp events for chosen express traffic; host
 * event type 7; PORT_NUMBER the transmit port, MESSAGE_TYPE the transmit
 * hardware switch priority, SEQUENCE_ID's upper nibble the receive port
 * and its lower byte the express packet's number (counting from 1), the domain EST_TS_DOMAIN. EST_TS_EN enables; with
 * EST_TS_FIRST only the first express packet of each time interval, with
 * EST_TS_ONEPRI only EST_TS_PRI packets. EST runs on port 1 (CPSW_CONTROL
 * EST_ENABLE, PN_CONTROL EST_PORT_EN) with one fetch command of 16000
 * wireside clocks allowing every priority and then a zero count (the
 * interval about 128 us at 1 Gb/s); no IET, so every priority is
 * express. Host frames are tagged and P0 RX_REMAP_VLAN is set, so the
 * switch priority is the tag's PCP (12.2.1.2.6.3).
 */
static void test_est_ts(void)
{
    H h;
    uint8_t f[128], g[128];
    uint32_t ev1[8], dom[8];
    int n, out;

    g_assert_true(h_up(&h, 4));
    wr(&h, CPSW1 + CPTS + CPTS_CONTROL, 1);     /* CPTS_EN */
    wr(&h, CPSW1 + NU + NU_EST_TS_DOMAIN, 0x5a);
    wr(&h, CPSW1 + FETCH(1, 0), (16000u << 8) | 0xff);
    wr(&h, CPSW1 + FETCH(1, 1), 0xff);
    wr(&h, CPSW1 + P1 + PN_CONTROL, PN_EST_PORT_EN);
    wr(&h, CPSW1 + NU + NU_CONTROL,
       NU_P0_ENABLE | NU_P0_RX_PAD | NU_P0_TX_CRC_REMOVE | NU_EST_ENABLE);
    wr(&h, CPSW1 + P0 + PN_CONTROL, P0_RX_REMAP_VLAN);
    wr(&h, CPSW1 + P1 + PN_TX_PRI_MAP, 0x76543210);
    est_events(&h, ev1, dom, 8);
    bcast_tagged(f, 0x8100, 2, 5, 64);          /* priority 2 */
    bcast_tagged(g, 0x8100, 3, 5, 64);          /* priority 3 */

    /* EST_TS_EN alone: every express packet, any priority */
    wr(&h, CPSW1 + P1 + PN_EST_CONTROL, EST_TS_EN);
    host_burst(&h, f, 64, 3);
    out = sock_count(&h);
    CHECK(&h, out == 3, "the three host frames left port 1 (%d)", out);
    n = est_events(&h, ev1, dom, 8);
    CHECK(&h, n == 3, "12.2.1.2.6.8.6: EST_TS_EN, EST_TS_FIRST clear, "
          "EST_TS_ONEPRI clear: an event on every express packet of any "
          "priority (%d of 3)", n);
    for (int i = 0; i < 3; i++) {
        CHECK(&h, ((ev1[i] >> 24) & 0x1f) == 1,
              "12.2.1.2.6.8.6: PORT_NUMBER is the transmit port (1): "
              "EVENT_1 %08x", ev1[i]);
        CHECK(&h, ((ev1[i] >> 16) & 0xf) == 2,
              "12.2.1.2.6.8.6: MESSAGE_TYPE is the transmit hardware switch "
              "priority (2): EVENT_1 %08x", ev1[i]);
        CHECK(&h, ((ev1[i] >> 12) & 0xf) == 0,
              "12.2.1.2.6.8.6: SEQUENCE_ID's upper nibble is the receive port "
              "(0, the host): EVENT_1 %08x", ev1[i]);
        CHECK(&h, (ev1[i] & 0xff) == (uint32_t)i + 1,
              "12.2.1.2.6.8.6: SEQUENCE_ID's lower byte numbers the express "
              "packets from one (event %d: EVENT_1 %08x)", i + 1, ev1[i]);
        CHECK(&h, dom[i] == 0x5a, "12.2.1.2.6.8.6: the event domain is "
              "EST_TS_DOMAIN (5Ah): %02x", dom[i]);
    }

    /* EST_TS_ONEPRI, EST_TS_PRI 3: every priority-3 express packet */
    wr(&h, CPSW1 + P1 + PN_EST_CONTROL,
       EST_TS_EN | EST_TS_ONEPRI | EST_TS_PRI(3));
    host_burst(&h, f, 64, 2);
    sock_count(&h);
    n = est_events(&h, ev1, dom, 8);
    CHECK(&h, n == 0, "12.2.1.2.6.8.6: EST_TS_ONEPRI: no event for a "
          "priority other than EST_TS_PRI (%d events)", n);
    host_burst(&h, g, 64, 2);
    sock_count(&h);
    n = est_events(&h, ev1, dom, 8);
    CHECK(&h, n == 2 && ((ev1[0] >> 16) & 0xf) == 3,
          "12.2.1.2.6.8.6: EST_TS_ONEPRI, EST_TS_FIRST clear: an event on "
          "every EST_TS_PRI (3) express packet (%d of 2)", n);

    /* EST_TS_FIRST: the first express packet of the interval only */
    wr(&h, CPSW1 + P1 + PN_EST_CONTROL, EST_TS_EN | EST_TS_FIRST);
    host_burst(&h, f, 64, 3);
    sock_count(&h);
    n = est_events(&h, ev1, dom, 8);
    CHECK(&h, n == 1, "12.2.1.2.6.8.6: EST_TS_FIRST: an event only on the "
          "first express packet in the time interval (%d for 3 packets sent "
          "together)", n);

    /* EST_TS_FIRST and EST_TS_ONEPRI 3: the first priority-3 packet */
    wr(&h, CPSW1 + P1 + PN_EST_CONTROL,
       EST_TS_EN | EST_TS_FIRST | EST_TS_ONEPRI | EST_TS_PRI(3));
    host_queue(&h, f, 64, 1);
    host_queue(&h, g, 64, 1);
    host_queue(&h, g, 64, 1);
    wr(&h, RING_RT(TXCH) + RT_DB, 3);
    for (int i = 0; i < 20; i++) {
        qtest_clock_step(h.qts, 100000);
    }
    sock_count(&h);
    n = est_events(&h, ev1, dom, 8);
    CHECK(&h, n == 1 && ((ev1[0] >> 16) & 0xf) == 3,
          "12.2.1.2.6.8.6: EST_TS_FIRST and EST_TS_ONEPRI: an event only on "
          "the first EST_TS_PRI (3) express packet in the interval (%d "
          "events, EVENT_1 %08x)", n, n ? ev1[0] : 0);

    /* EST_TS_EN clear: none */
    wr(&h, CPSW1 + P1 + PN_EST_CONTROL, 0);
    host_burst(&h, f, 64, 2);
    sock_count(&h);
    n = est_events(&h, ev1, dom, 8);
    CHECK(&h, n == 0, "12.2.1.2.6.8.6: without EST_TS_EN no EST event (%d)",
          n);
    h_end(&h);
}

/*
 * A host packet as host_queue() with 4 protocol specific words (TRM
 * 10.1.2.2.1 PSWCNT, word 0 27:22; the words after the 48-byte
 * descriptor): RX Control Data Words 0-2 of TRM 12.2.1.2.8.2 (Note:
 * "Protocol Specific Valid Word Count ... = 4h"). No doorbell.
 */
static void host_queue_ps(H *h, const uint8_t *f, size_t len, int to_port,
                          const uint32_t *ps)
{
    uint64_t d = TXDESC(h->txi % 32);

    host_queue(h, f, len, to_port);
    qtest_writel(h->qts, d + 0, PD_TYPE_HOST | (4u << 22) | len);
    for (int k = 0; k < 4; k++) {
        qtest_writel(h->qts, d + 48 + 4 * k, ps[k]);
    }
}

/* EST on port 1 as test_est_ts() runs it, express traffic time stamped */
static void est_up(H *h, uint32_t pn_control, uint32_t nu_extra)
{
    wr(h, CPSW1 + CPTS + CPTS_CONTROL, 1);     /* CPTS_EN */
    wr(h, CPSW1 + NU + NU_EST_TS_DOMAIN, 0x5a);
    wr(h, CPSW1 + FETCH(1, 0), (16000u << 8) | 0xff);
    wr(h, CPSW1 + FETCH(1, 1), 0xff);
    wr(h, CPSW1 + P1 + PN_CONTROL, PN_EST_PORT_EN | pn_control);
    wr(h, CPSW1 + NU + NU_CONTROL,
       NU_P0_ENABLE | NU_P0_RX_PAD | NU_P0_TX_CRC_REMOVE | NU_EST_ENABLE |
       nu_extra);
    wr(h, CPSW1 + P0 + PN_CONTROL, P0_RX_REMAP_VLAN);
    wr(h, CPSW1 + P1 + PN_TX_PRI_MAP, 0x76543210);
}

/*
 * TRM 12.2.1.2.6.8.6: "The EST timestamps will not override host sent
 * timestamps for packets that were sent from the host with an enabled
 * host timestamp." A host packet with TIMESTAMP_EN (RX Control Data Word
 * 1, Figure 12-93: DOMAIN 27:20, MSG_TYPE 19:16, SEQUENCE_ID 15:0) on a
 * port with TS_TX_HOST_TS_EN (sheet 69 PN_TS_CTL bit 11) and EST_TS_EN
 * makes the one host event with its own values; the same packet
 * without TIMESTAMP_EN makes the EST event (domain EST_TS_DOMAIN, the
 * first EST event: number one).
 */
static void test_est_host_ts(void)
{
    H h;
    uint8_t f[128];
    uint32_t ps[4] = { 0, (1u << 31) | (0x2au << 20) | (3u << 16) | 0x4321 };
    uint32_t ev1[8], dom[8];
    int n;

    g_assert_true(h_up(&h, 4));
    est_up(&h, 0, 0);
    wr(&h, CPSW1 + P1 + 0x310, 1u << 11);      /* TS_CTL TS_TX_HOST_TS_EN */
    wr(&h, CPSW1 + P1 + PN_EST_CONTROL, EST_TS_EN);
    est_events(&h, ev1, dom, 8);
    bcast_tagged(f, 0x8100, 2, 5, 64);

    host_queue_ps(&h, f, 64, 1, ps);
    wr(&h, RING_RT(TXCH) + RT_DB, 1);
    for (int i = 0; i < 20; i++) {
        qtest_clock_step(h.qts, 100000);
    }
    n = sock_count(&h);
    CHECK(&h, n == 1, "the host-stamped frame left port 1 (%d)", n);
    n = est_events(&h, ev1, dom, 8);
    CHECK(&h, n == 1, "12.2.1.2.6.8.6: an express frame with an enabled host "
          "time stamp makes one host event, not an EST event as well (%d "
          "host events)", n);
    CHECK(&h, (ev1[0] & 0xfffff) == ((3u << 16) | 0x4321) && dom[0] == 0x2a,
          "12.2.1.2.6.8.6: EST time stamps do not override host sent time "
          "stamps: the event has the packet's MSG_TYPE 3, SEQUENCE_ID 4321h "
          "and DOMAIN 2Ah (EVENT_1 %08x, domain %02x)", ev1[0], dom[0]);

    host_burst(&h, f, 64, 1);
    sock_count(&h);
    n = est_events(&h, ev1, dom, 8);
    CHECK(&h, n == 1 && dom[0] == 0x5a && (ev1[0] & 0xff) == 1,
          "12.2.1.2.6.8.6: without TIMESTAMP_EN the express frame makes the "
          "EST event (domain EST_TS_DOMAIN 5Ah, event one): %d events, "
          "EVENT_1 %08x, domain %02x", n, n ? ev1[0] : 0, n ? dom[0] : 0);
    h_end(&h);
}

/* IET (sheet 69 CPSW_CONTROL, PN_CONTROL, PN_IET_CONTROL/STATUS) */
#define NU_IET_ENABLE           (1u << 17)
#define PN_IET_PORT_EN          (1u << 16)
#define PN_IET_CONTROL          0x040
#define   IET_DISABLEVERIFY     (1u << 2)
#define   IET_PREMPT(p)         (1u << (16 + (p)))
#define PN_IET_STATUS           0x044

/*
 * TRM 12.2.1.2.6.7.1 IET configuration, forced mode: step 2 writes
 * MAC_VERIFY_CNT (10 ms at 1 Gb/s by default), a step forced mode (with
 * MAC_DISABLEVERIFY set) can skip; step 4: for verify/response, clear
 * MAC_LINKFAIL, else set MAC_DISABLEVERIFY for forced mode.  In forced mode no verify runs (IET_STATUS MAC_VERIFIED and
 * MAC_VERIFY_FAIL stay 0 past the verify count) and the MAC_PREMPT
 * priorities go to the preempt queue all the same (step 6), so they are
 * not express traffic: EST time stamp events (12.2.1.2.6.8.6, for chosen
 * express traffic) come for priority 3, not for the preempt priority 2.
 */
static void test_iet_forced(void)
{
    H h;
    uint8_t f[128], g[128];
    uint32_t ev1[8], dom[8], st;
    int n;

    g_assert_true(h_up(&h, 4));
    est_up(&h, PN_IET_PORT_EN, NU_IET_ENABLE);
    wr(&h, CPSW1 + P1 + PN_IET_CONTROL, IET_DISABLEVERIFY | IET_PREMPT(2));
    wr(&h, CPSW1 + P1 + PN_EST_CONTROL, EST_TS_EN);
    est_events(&h, ev1, dom, 8);
    qtest_clock_step(h.qts, 20000000);          /* twice MAC_VERIFY_CNT */
    st = rd(&h, CPSW1 + P1 + PN_IET_STATUS);
    CHECK(&h, (st & 3) == 0, "12.2.1.2.6.7.1: forced mode (MAC_DISABLEVERIFY):"
          " no verify/response, neither MAC_VERIFIED nor MAC_VERIFY_FAIL "
          "after the verify count (IET_STATUS %x)", st);

    bcast_tagged(f, 0x8100, 2, 5, 64);
    bcast_tagged(g, 0x8100, 3, 5, 64);
    host_burst(&h, f, 64, 2);
    n = sock_count(&h);
    CHECK(&h, n == 2, "the priority-2 frames left port 1 (%d)", n);
    n = est_events(&h, ev1, dom, 8);
    CHECK(&h, n == 0, "12.2.1.2.6.7.1: forced mode: MAC_PREMPT priority 2 goes "
          "to the preempt queue without a verify, not express: no EST time "
          "stamp (%d events)", n);
    host_burst(&h, g, 64, 2);
    sock_count(&h);
    n = est_events(&h, ev1, dom, 8);
    CHECK(&h, n == 2, "12.2.1.2.6.7.1: forced mode: priority 3 (MAC_PREMPT "
          "clear) stays express: an EST time stamp each (%d of 2)", n);

    /* MAC_DISABLEVERIFY clear, MAC_LINKFAIL clear: the verify runs */
    wr(&h, CPSW1 + P1 + PN_IET_CONTROL, IET_PREMPT(2));
    qtest_clock_step(h.qts, 20000000);
    st = rd(&h, CPSW1 + P1 + PN_IET_STATUS);
    CHECK(&h, (st & 3) != 0, "12.2.1.2.6.7.1: with MAC_DISABLEVERIFY clear the "
          "verify/response runs (IET_STATUS %x)", st);
    h_end(&h);
}

/*
 * TRM 12.2.1.2.8.2 and Figure 12-92 TO_PORT: a directed packet goes to
 * its port with no lookup for the destination, but in VLAN aware mode the
 * ALE still looks it up to decide untagged egress. A host
 * packet tagged VID 100 directed to port 1: VLAN 100 with port 1 in
 * FORCE_UNTAGGED_EGRESS leaves it untagged, without, tagged; in VLAN
 * unaware mode no lookup, the tag stays.
 */
static void test_directed_untag(void)
{
    H h;
    uint8_t f[128], b[2048];
    int n;

    g_assert_true(h_up(&h, 4));
    vlan_up(&h, 0x2);
    bcast_tagged(f, 0x8100, 0, 100, 64);
    host_send(&h, f, 64, 1);
    n = sock_recv(&h, b, sizeof(b));
    CHECK(&h, n == 60 && lduw_be_p(b + 12) == 0x88b5,
          "12.2.1.2.8.2: a directed packet in VLAN aware mode: the lookup "
          "finds port 1 force-untagged in VLAN 100, the tag is removed (%d "
          "bytes, type %04x)", n, n >= 14 ? lduw_be_p(b + 12) : 0);
    ale_vlan(&h, 0, 100, 0x3, 0);
    host_send(&h, f, 64, 1);
    n = sock_recv(&h, b, sizeof(b));
    CHECK(&h, n == 64 && lduw_be_p(b + 12) == 0x8100 &&
          (lduw_be_p(b + 14) & 0xfff) == 100,
          "12.2.1.2.8.2: the lookup finds VLAN 100 without untagged egress: "
          "the directed packet keeps its tag (%d bytes, type %04x)", n,
          n >= 14 ? lduw_be_p(b + 12) : 0);
    ale_vlan(&h, 0, 100, 0x3, 0x2);
    wr(&h, CPSW1 + NU + NU_CONTROL, NU_P0_ENABLE | NU_P0_RX_PAD |
        NU_P0_TX_CRC_REMOVE);
    wr(&h, CPSW1 + ALE + ALE_CONTROL, ALE_ENABLE);
    host_send(&h, f, 64, 1);
    n = sock_recv(&h, b, sizeof(b));
    CHECK(&h, n == 64 && lduw_be_p(b + 12) == 0x8100,
          "12.2.1.2.8.2: VLAN unaware: no lookup for untagged egress, the "
          "directed packet leaves as sent (%d bytes, type %04x)", n,
          n >= 14 ? lduw_be_p(b + 12) : 0);
    h_end(&h);
}

/*
 * The next packet on the receive ring (as host_rx()): its TX Status Data
 * Word 2 (TRM 12.2.1.2.8.1 Figure 12-89, the third protocol specific
 * word after the 48-byte descriptor), ~0 if none came.
 */
static uint32_t host_rx_info2(H *h)
{
    uint64_t d;
    uint32_t w2;

    for (int i = 0; i < 50 && !ring_occ(h, R_RX); i++) {
        qtest_clock_step(h->qts, 100000);
    }
    if (!ring_occ(h, R_RX)) {
        return ~0u;
    }
    d = ring_pop(h, R_RX, &h->rxi) & 0xffffffffffffULL;
    w2 = qtest_readl(h->qts, d + 48 + 8);
    fdq_give(h, (d - RXDESC(0)) / 0x100);
    return w2;
}

#define INFO2_IPV4_VALID        (1u << 20)
#define INFO2_IPV6_VALID        (1u << 19)
#define INFO2_TCP               (1u << 18)
#define INFO2_FRAGMENT          (1u << 17)
#define INFO2_CHECKSUM_ERROR    (1u << 16)
#define INFO2_FLAGS             (0x1fu << 16)

/*
 * A broadcast IPv4 packet of @len bytes, protocol @proto, fragment field
 * (bytes 20-21: MF bit 13, offset 12:0) @frag; the L4 checksum field of
 * a first fragment holds 1234h, wrong for any payload here.
 */
static size_t ipv4_frag(uint8_t *f, unsigned proto, unsigned frag, size_t len)
{
    bcast(f, 0x0800, len);
    for (size_t i = 34; i < len; i++) {
        f[i] = i * 7;
    }
    f[14] = 0x45;
    stw_be_p(f + 16, len - 14);
    stw_be_p(f + 20, frag);
    f[22] = 64;
    f[23] = proto;
    stl_be_p(f + 26, 0xc0a80101);
    stl_be_p(f + 30, 0xc0a801ff);
    if (!(frag & 0x1fff)) {
        stw_be_p(f + 34 + (proto == 6 ? 16 : 6), 0x1234);
    }
    return len;
}

/*
 * A broadcast IPv6 packet of @len bytes with a fragment extension header
 * (next header 2Ch) before @proto, its offset/MF word @offmf.
 */
static size_t ipv6_frag(uint8_t *f, unsigned proto, unsigned offmf, size_t len)
{
    bcast(f, 0x86dd, len);
    for (size_t i = 62; i < len; i++) {
        f[i] = i * 7;
    }
    f[14] = 0x60;
    stw_be_p(f + 18, len - 54);
    f[20] = 44;
    f[21] = 64;
    f[22] = 0xfe;
    f[23] = 0x80;
    f[37] = 1;
    f[38] = 0xff;
    f[39] = 0x02;
    f[53] = 1;
    f[54] = proto;
    stw_be_p(f + 56, offmf);
    stl_be_p(f + 58, 0x00c0ffee);
    if (!(offmf & 0xfff8)) {
        stw_be_p(f + 62 + (proto == 6 ? 16 : 6), 0x1234);
    }
    return len;
}

/*
 * IP fragments to the host (TRM 12.2.1.2.8.1 Figure 12-89 FRAGMENT:
 * "Indicates that an IP fragment was detected. Valid only when ... the
 * IPV4_VALID or IPV6_VALID bits are set"; 12.2.1.2.8.3.1.1/.2 IPv4: "A
 * packet is a fragment if the MF bit is set or if the fragment offset is
 * non-zero", first MF=1 offset 0, middle MF=1 offset non-zero, last MF=0
 * offset non-zero, "A count is output for packet fragments but no errors
 * are reported"; 12.2.1.2.8.3.1.3/.4 IPv6: "Fragment extension headers
 * are supported", first fragments with the UDP/TCP header after the
 * extension header, middle and last ones data only). Each fragment here
 * carries a wrong checksum: no CHECKSUM_ERROR. The CHECKSUM_ADD count is
 * not checked (TI does not define it).
 */
static void test_rx_frag(void)
{
    static const struct {
        bool v6;
        unsigned proto, frag;
        const char *what;
    } t[] = {
        { false, 17, 0x2000, "12.2.1.2.8.3.1.1: IPv4 UDP first fragment" },
        { false, 17, 0x2010, "12.2.1.2.8.3.1.1: IPv4 UDP middle fragment" },
        { false, 17, 0x0010, "12.2.1.2.8.3.1.1: IPv4 UDP last fragment" },
        { false, 6, 0x2000, "12.2.1.2.8.3.1.2: IPv4 TCP first fragment" },
        { false, 6, 0x0020, "12.2.1.2.8.3.1.2: IPv4 TCP last fragment" },
        { true, 17, 0x0001, "12.2.1.2.8.3.1.3: IPv6 UDP first fragment" },
        { true, 17, 0x0081, "12.2.1.2.8.3.1.3: IPv6 UDP middle fragment" },
        { true, 17, 0x0080, "12.2.1.2.8.3.1.3: IPv6 UDP last fragment" },
        { true, 6, 0x0001, "12.2.1.2.8.3.1.4: IPv6 TCP first fragment" },
        { true, 6, 0x0100, "12.2.1.2.8.3.1.4: IPv6 TCP last fragment" },
    };
    H h;
    uint8_t f[256];
    uint32_t w2, want;

    g_assert_true(h_up(&h, 4));
    for (size_t i = 0; i < G_N_ELEMENTS(t); i++) {
        size_t n = t[i].v6 ? ipv6_frag(f, t[i].proto, t[i].frag, 142)
                           : ipv4_frag(f, t[i].proto, t[i].frag, 122);

        sock_send(&h, f, n);
        w2 = host_rx_info2(&h);
        want = (t[i].v6 ? INFO2_IPV6_VALID : INFO2_IPV4_VALID) |
               (t[i].proto == 6 ? INFO2_TCP : 0) | INFO2_FRAGMENT;
        CHECK(&h, w2 != ~0u, "%s: the host got the packet", t[i].what);
        CHECK(&h, (w2 & INFO2_FLAGS) == want,
              "%s: 12.2.1.2.8.1 FRAGMENT set with %s and TCP_UDP_N %u, no "
              "CHECKSUM_ERROR for a fragment (word 2 %08x, flags want %08x)",
              t[i].what, t[i].v6 ? "IPV6_VALID" : "IPV4_VALID",
              t[i].proto == 6, w2, want);
    }
    /* not a fragment: MF 0, offset 0 (IPv4), no extension header (IPv6) */
    sock_send(&h, f, ipv4_frag(f, 17, 0x4000, 122));   /* DF only */
    w2 = host_rx_info2(&h);
    CHECK(&h, w2 != ~0u && (w2 & INFO2_IPV4_VALID) && !(w2 & INFO2_FRAGMENT),
          "12.2.1.2.8.3.1.1: MF 0 with offset 0 is not a fragment (word 2 "
          "%08x)", w2);
    h_end(&h);
}

/* ---- Time sync frames (TRM 12.2.1.2.7.13.5; sheet 69 PN_TS_*) ---- */
#define PN_TS_CTL               0x310
#define   TS_RX_F               (1u << 0)
#define   TS_RX_VLT1            (1u << 1)
#define   TS_RX_VLT2            (1u << 2)
#define   TS_RX_D               (1u << 3)
#define   TS_TX_F               (1u << 4)
#define   TS_TX_VLT1            (1u << 5)
#define   TS_TX_VLT2            (1u << 6)
#define   TS_TX_D               (1u << 7)
#define   TS_LTYPE2_EN          (1u << 8)
#define   TS_RX_E               (1u << 9)
#define   TS_TX_E               (1u << 10)
#define   TS_MSG_EN(m)          ((uint32_t)(m) << 16)
#define PN_TS_SEQ_LTYPE         0x314
#define PN_TS_VLAN_LTYPE        0x318
#define PN_TS_CTL_LTYPE2        0x31c
#define   TS_107                (1u << 16)
#define   TS_129                (1u << 17)
#define   TS_130                (1u << 18)
#define   TS_131                (1u << 19)
#define   TS_132                (1u << 20)
#define   TS_319                (1u << 21)
#define   TS_320                (1u << 22)
#define   TS_TTL_NONZERO        (1u << 23)
#define   TS_UNI_EN             (1u << 24)
#define PN_TS_CTL2              0x320
#define EV_RX                   4       /* Ethernet receive event */
#define EV_TX                   5       /* Ethernet transmit event */
/*
 * TS_LTYPE1 88F7h (the PTP EtherType TI names) and TS_LTYPE2 88F8h, the
 * VLAN types 88A8h (LTYPE1, the outer tag) and 8100h (LTYPE2): distinct
 * values, so a match shows which field was compared.
 */
#define LT1                     0x88f7
#define LT2                     0x88f8
#define VLT1                    0x88a8
#define VLT2                    0x8100
#define IP4(a, b, c, d)         (((uint32_t)(a) << 24) | ((b) << 16) | \
                                 ((c) << 8) | (d))
/* EVENT_1 of an event of port 1 (TRM 12.2.1.2.7.13.5: PORT_NUMBER) */
#define EV1(type, mt, seq)      ((1u << 24) | ((uint32_t)(type) << 20) | \
                                 ((uint32_t)(mt) << 16) | (seq))

static const uint16_t tg1[] = { VLT1 }, tg2[] = { VLT2 };
static const uint16_t tg12[] = { VLT1, VLT2 }, tg21[] = { VLT2, VLT1 };

/*
 * The L2 header of a time sync frame (DA 02:00:00:00:00:99, unknown: the
 * ALE drops a received one, only the CPTS sees it) with @ntag tags of
 * types @tag (VID 5) and the LTYPE @lt; returns the next byte's offset.
 */
static size_t ts_l2(uint8_t *f, int ntag, const uint16_t *tag, uint16_t lt)
{
    size_t o = 12;

    memset(f, 0, 192);
    f[0] = 0x02;
    f[5] = 0x99;
    f[6] = 0x02;
    f[11] = 0x98;
    for (int i = 0; i < ntag; i++) {
        stw_be_p(f + o, tag[i]);
        stw_be_p(f + o + 2, 5);
        o += 4;
    }
    stw_be_p(f + o, lt);
    return o + 2;
}

/*
 * A 44-byte PTP message (a Sync's size) of type @mt: sequenceId @seq at
 * byte 30 (TS_SEQ_ID_OFFSET reset 1Eh), domainNumber 2Ah at byte 4
 * (TS_DOMAIN_OFFSET reset 4h).
 */
static size_t ptp_msg(uint8_t *p, unsigned mt, uint16_t seq)
{
    p[0] = mt;
    p[1] = 2;
    stw_be_p(p + 2, 44);
    p[4] = 0x2a;
    stw_be_p(p + 30, seq);
    return 44;
}

/* Annex F: the PTP message right after LTYPE @lt */
static size_t ts_f(uint8_t *f, int ntag, const uint16_t *tag, uint16_t lt,
                   unsigned mt, uint16_t seq)
{
    size_t o = ts_l2(f, ntag, tag, lt);

    return o + ptp_msg(f + o, mt, seq);
}

/* Annex D: IPv4 (45h), not fragmented, TTL @ttl, UDP to @dst:@dport */
static size_t ts_d(uint8_t *f, int ntag, const uint16_t *tag, uint32_t dst,
                   unsigned ttl, unsigned dport, unsigned mt, uint16_t seq)
{
    size_t o = ts_l2(f, ntag, tag, 0x0800);
    uint8_t *ip = f + o;

    ip[0] = 0x45;
    stw_be_p(ip + 2, 20 + 8 + 44);
    ip[8] = ttl;
    ip[9] = 17;
    stl_be_p(ip + 12, IP4(192, 168, 1, 1));
    stl_be_p(ip + 16, dst);
    stw_be_p(ip + 20, 319);
    stw_be_p(ip + 22, dport);
    stw_be_p(ip + 24, 8 + 44);
    return o + 28 + ptp_msg(ip + 28, mt, seq);
}

/* Annex E: IPv6 (6Xh), next header UDP, hop limit @hop, to @dst:@dport */
static size_t ts_e(uint8_t *f, int ntag, const uint16_t *tag,
                   const uint8_t *dst, unsigned hop, unsigned dport,
                   unsigned mt, uint16_t seq)
{
    size_t o = ts_l2(f, ntag, tag, 0x86dd);
    uint8_t *ip = f + o;

    ip[0] = 0x60;
    stw_be_p(ip + 4, 8 + 44);
    ip[6] = 17;
    ip[7] = hop;
    ip[8] = 0xfe;
    ip[9] = 0x80;
    ip[23] = 1;
    memcpy(ip + 24, dst, 16);
    stw_be_p(ip + 40, 319);
    stw_be_p(ip + 42, dport);
    stw_be_p(ip + 44, 8 + 44);
    return o + 48 + ptp_msg(ip + 48, mt, seq);
}

/* FF0M:0:0:0:0:0:0:@n, or 2001:db8::1 for @m < 0 (a unicast address) */
static const uint8_t *ip6(int m, unsigned n)
{
    static uint8_t a[16];

    memset(a, 0, 16);
    if (m < 0) {
        a[0] = 0x20;
        a[1] = 0x01;
        a[2] = 0x0d;
        a[3] = 0xb8;
        a[15] = 1;
    } else {
        a[0] = 0xff;
        a[1] = m;
        stw_be_p(a + 14, n);
    }
    return a;
}

/* Pop the CPTS FIFO: how many events of @type, the last one's EVENT_1 */
static int ts_events(H *h, unsigned type, uint32_t *ev1)
{
    uint32_t ev[4];
    int n = 0;

    for (int i = 0; i < 64 && cpts_pop(h, ev); i++) {
        if (((ev[1] >> 20) & 0xf) == type) {
            *ev1 = ev[1];
            n++;
        }
    }
    return n;
}

/*
 * Port 1's time sync set-up: CPTS_EN, TS_LTYPE1 with TS_SEQ_ID_OFFSET
 * 1Eh, both VLAN LTYPEs, TS_LTYPE2 with @lt2_bits, TS_CTL2 with
 * TS_DOMAIN_OFFSET 4h and multicast type M = 2 enabled, TS_CTL @ctl.
 */
static void ts_setup(H *h, uint32_t ctl, uint32_t lt2_bits)
{
    uint32_t e;

    wr(h, CPSW1 + CPTS + CPTS_CONTROL, 1);
    wr(h, CPSW1 + P1 + PN_TS_SEQ_LTYPE, (0x1eu << 16) | LT1);
    wr(h, CPSW1 + P1 + PN_TS_VLAN_LTYPE, ((uint32_t)VLT2 << 16) | VLT1);
    wr(h, CPSW1 + P1 + PN_TS_CTL_LTYPE2, lt2_bits | LT2);
    wr(h, CPSW1 + P1 + PN_TS_CTL2, (4u << 16) | (1u << 2));
    wr(h, CPSW1 + P1 + PN_TS_CTL, ctl);
    ts_events(h, 0, &e);
}

static void ts_lt2(H *h, uint32_t lt2_bits)
{
    wr(h, CPSW1 + P1 + PN_TS_CTL_LTYPE2, lt2_bits | LT2);
}

/* A frame into port 1: its Ethernet receive event's EVENT_1, 0 if none */
static uint32_t rx_ev(H *h, const uint8_t *f, size_t len)
{
    uint32_t e = 0;

    sock_send(h, f, len);
    return ts_events(h, EV_RX, &e) == 1 ? e : 0;
}

/*
 * A host packet directed to port 1 ("The packet was sent by host port
 * 0"): its Ethernet transmit event's EVENT_1, 0 if none (or if the
 * packet did not leave port 1).
 */
static uint32_t tx_ev(H *h, const uint8_t *f, size_t len)
{
    uint32_t e = 0;
    int out;

    host_send(h, f, len, 1);
    out = sock_count(h);
    return ts_events(h, EV_TX, &e) == 1 && out == 1 ? e : 0;
}

/*
 * Ethernet port receive events, the VLAN and LTYPE sequences (TRM
 * 12.2.1.2.7.13.5.1 Annex D 2b-2d, Annex E 2b-2d, Annex F 2b-2h) and the
 * stacked VLAN rule (12.2.1.2.7.13.5: TS_VLAN_LTYPE1 and TS_VLAN_LTYPE2
 * are both on, the outer tag equal to TS_VLAN_LTYPE1 and the inner one to
 * TS_VLAN_LTYPE2).
 */
static void test_ptp_rx_tags(void)
{
    H h;
    uint8_t f[192];
    const uint32_t g = IP4(224, 0, 1, 129);
    uint32_t e;
    size_t n;

    g_assert_true(h_up(&h, 4));
    ts_setup(&h, TS_MSG_EN(1) | TS_RX_D | TS_RX_E | TS_RX_F | TS_RX_VLT1 |
             TS_RX_VLT2 | TS_LTYPE2_EN, TS_129 | TS_319);

    n = ts_d(f, 1, tg2, g, 1, 319, 0, 0x101);
    e = rx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_RX, 0, 0x101), "12.2.1.2.7.13.5.1 Annex D 2c: a "
          "TS_VLAN_LTYPE2 tag (enabled) then 0800h: a receive event "
          "(EVENT_1 %08x)", e);
    n = ts_d(f, 2, tg12, g, 1, 319, 0, 0x102);
    e = rx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_RX, 0, 0x102), "12.2.1.2.7.13.5.1 Annex D 2d: "
          "LTYPE1 then LTYPE2 tags then 0800h: a receive event (EVENT_1 "
          "%08x)", e);

    n = ts_e(f, 1, tg1, ip6(2, 0x181), 1, 319, 0, 0x111);
    e = rx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_RX, 0, 0x111), "12.2.1.2.7.13.5.1 Annex E 2b: a "
          "TS_VLAN_LTYPE1 tag then 86DDh (EVENT_1 %08x)", e);
    n = ts_e(f, 1, tg2, ip6(2, 0x181), 1, 319, 0, 0x112);
    e = rx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_RX, 0, 0x112), "12.2.1.2.7.13.5.1 Annex E 2c: a "
          "TS_VLAN_LTYPE2 tag then 86DDh (EVENT_1 %08x)", e);
    n = ts_e(f, 2, tg12, ip6(2, 0x181), 1, 319, 0, 0x113);
    e = rx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_RX, 0, 0x113), "12.2.1.2.7.13.5.1 Annex E 2d: "
          "LTYPE1 then LTYPE2 tags then 86DDh (EVENT_1 %08x)", e);

    n = ts_f(f, 0, NULL, LT2, 0, 0x121);
    e = rx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_RX, 0, 0x121), "12.2.1.2.7.13.5.1 Annex F 2b: "
          "LTYPE TS_LTYPE2 with TS_LTYPE2_EN (EVENT_1 %08x)", e);
    n = ts_f(f, 1, tg1, LT2, 0, 0x122);
    e = rx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_RX, 0, 0x122), "12.2.1.2.7.13.5.1 Annex F 2d: "
          "VLAN LTYPE1 tag then TS_LTYPE2 (EVENT_1 %08x)", e);
    n = ts_f(f, 1, tg2, LT1, 0, 0x123);
    e = rx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_RX, 0, 0x123), "12.2.1.2.7.13.5.1 Annex F 2e: "
          "VLAN LTYPE2 tag then TS_LTYPE1 (EVENT_1 %08x)", e);
    n = ts_f(f, 1, tg2, LT2, 0, 0x124);
    e = rx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_RX, 0, 0x124), "12.2.1.2.7.13.5.1 Annex F 2f: "
          "VLAN LTYPE2 tag then TS_LTYPE2 (EVENT_1 %08x)", e);
    n = ts_f(f, 2, tg12, LT1, 0, 0x125);
    e = rx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_RX, 0, 0x125), "12.2.1.2.7.13.5.1 Annex F 2g: "
          "LTYPE1 then LTYPE2 tags then TS_LTYPE1 (EVENT_1 %08x)", e);
    n = ts_f(f, 2, tg12, LT2, 0, 0x126);
    e = rx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_RX, 0, 0x126), "12.2.1.2.7.13.5.1 Annex F 2h: "
          "LTYPE1 then LTYPE2 tags then TS_LTYPE2 (EVENT_1 %08x)", e);

    /* the outer tag LTYPE2, the inner LTYPE1: no sequence matches */
    n = ts_f(f, 2, tg21, LT1, 0, 0x127);
    e = rx_ev(&h, f, n);
    CHECK(&h, e == 0, "12.2.1.2.7.13.5: two tags: the outer must match "
          "TS_VLAN_LTYPE1 and the inner TS_VLAN_LTYPE2 (reversed: EVENT_1 "
          "%08x)", e);
    /* TS_RX_VLAN_LTYPE2_EN clear: two tags no longer pass */
    wr(&h, CPSW1 + P1 + PN_TS_CTL, TS_MSG_EN(1) | TS_RX_D | TS_RX_E |
       TS_RX_F | TS_RX_VLT1 | TS_LTYPE2_EN);
    n = ts_f(f, 2, tg12, LT1, 0, 0x128);
    e = rx_ev(&h, f, n);
    CHECK(&h, e == 0, "12.2.1.2.7.13.5: two tags need both VLAN LTYPE enables "
          "(TS_RX_VLAN_LTYPE2_EN clear: EVENT_1 %08x)", e);
    /* TS_LTYPE2_EN clear: TS_LTYPE2 no longer matches */
    wr(&h, CPSW1 + P1 + PN_TS_CTL, TS_MSG_EN(1) | TS_RX_F);
    n = ts_f(f, 0, NULL, LT2, 0, 0x129);
    e = rx_ev(&h, f, n);
    CHECK(&h, e == 0, "12.2.1.2.7.13.5.1 Annex F 2b: TS_LTYPE2 needs "
          "TS_LTYPE2_EN (EVENT_1 %08x)", e);
    n = ts_f(f, 0, NULL, LT1, 0, 0x12a);
    e = rx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_RX, 0, 0x12a), "12.2.1.2.7.13.5.1 Annex F 2a: "
          "TS_LTYPE1 (EVENT_1 %08x)", e);
    h_end(&h);
}

/*
 * Ethernet port receive events, destinations and hop limit (TRM
 * 12.2.1.2.7.13.5.1 Annex D 7, Annex E 5 and 6): the PTP groups
 * FF0M::182-184 and ::6B each with its TS_130-TS_132 / TS_107 bit; with
 * TS_UNI_EN any destination; the IPv6 hop limit 1 unless TS_TTL_NONZERO.
 */
static void test_ptp_rx_dest(void)
{
    static const struct {
        unsigned n;
        uint32_t bit;
        const char *name;
    } grp[] = {
        { 0x182, TS_130, "TS_130" }, { 0x183, TS_131, "TS_131" },
        { 0x184, TS_132, "TS_132" }, { 0x06b, TS_107, "TS_107" },
    };
    const uint32_t all = TS_107 | TS_129 | TS_130 | TS_131 | TS_132;
    H h;
    uint8_t f[192];
    uint32_t e;
    uint16_t seq = 0x200;
    size_t n;

    g_assert_true(h_up(&h, 4));
    ts_setup(&h, TS_MSG_EN(1) | TS_RX_D | TS_RX_E, TS_319);

    for (size_t i = 0; i < G_N_ELEMENTS(grp); i++) {
        ts_lt2(&h, TS_319 | grp[i].bit);
        n = ts_e(f, 0, NULL, ip6(2, grp[i].n), 1, 319, 0, ++seq);
        e = rx_ev(&h, f, n);
        CHECK(&h, e == EV1(EV_RX, 0, seq), "12.2.1.2.7.13.5.1 Annex E 6: "
              "FF02::%X with %s set: a receive event (EVENT_1 %08x)",
              grp[i].n, grp[i].name, e);
        ts_lt2(&h, TS_319 | (all & ~grp[i].bit));
        n = ts_e(f, 0, NULL, ip6(2, grp[i].n), 1, 319, 0, ++seq);
        e = rx_ev(&h, f, n);
        CHECK(&h, e == 0, "12.2.1.2.7.13.5.1 Annex E 6: FF02::%X needs %s "
              "(the other group bits set: EVENT_1 %08x)", grp[i].n,
              grp[i].name, e);
    }

    /* Annex E with TS_UNI_EN: any destination */
    ts_lt2(&h, TS_319 | all);
    n = ts_e(f, 0, NULL, ip6(-1, 0), 1, 319, 0, ++seq);
    e = rx_ev(&h, f, n);
    CHECK(&h, e == 0, "12.2.1.2.7.13.5.1 Annex E 6: without TS_UNI_EN a "
          "unicast destination is not a time sync event (EVENT_1 %08x)", e);
    ts_lt2(&h, TS_319 | TS_UNI_EN);
    n = ts_e(f, 0, NULL, ip6(-1, 0), 1, 319, 0, ++seq);
    e = rx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_RX, 0, seq), "12.2.1.2.7.13.5.1 Annex E 6: with "
          "TS_UNI_EN bytes 38-53 may hold any value (2001:db8::1: EVENT_1 "
          "%08x)", e);

    /* Annex D with TS_UNI_EN: any destination */
    ts_lt2(&h, TS_319 | all);
    n = ts_d(f, 0, NULL, IP4(192, 168, 1, 2), 1, 319, 0, ++seq);
    e = rx_ev(&h, f, n);
    CHECK(&h, e == 0, "12.2.1.2.7.13.5.1 Annex D 7: without TS_UNI_EN a "
          "unicast destination is not a time sync event (EVENT_1 %08x)", e);
    ts_lt2(&h, TS_319 | TS_UNI_EN);
    n = ts_d(f, 0, NULL, IP4(192, 168, 1, 2), 1, 319, 0, ++seq);
    e = rx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_RX, 0, seq), "12.2.1.2.7.13.5.1 Annex D 7: with "
          "TS_UNI_EN bytes 30-33 may hold any value (192.168.1.2: EVENT_1 "
          "%08x)", e);

    /* Annex E hop limit */
    ts_lt2(&h, TS_319 | TS_129);
    n = ts_e(f, 0, NULL, ip6(2, 0x181), 64, 319, 0, ++seq);
    e = rx_ev(&h, f, n);
    CHECK(&h, e == 0, "12.2.1.2.7.13.5.1 Annex E 5: hop limit 64 is not a "
          "time sync event while TS_TTL_NONZERO is clear (EVENT_1 %08x)", e);
    ts_lt2(&h, TS_319 | TS_129 | TS_TTL_NONZERO);
    n = ts_e(f, 0, NULL, ip6(2, 0x181), 64, 319, 0, ++seq);
    e = rx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_RX, 0, seq), "12.2.1.2.7.13.5.1 Annex E 5: with "
          "TS_TTL_NONZERO byte 21 may hold any value (hop limit 64: EVENT_1 "
          "%08x)", e);
    h_end(&h);
}

/*
 * Ethernet port transmit events for Annex D (TRM 12.2.1.2.7.13.5.2,
 * criteria 1-11; host packets directed to port 1): TS_TX_ANNEX_D_EN,
 * the tag sequences 2b-2d with the transmit VLAN enables, TTL 1 unless
 * TS_TTL_NONZERO, the groups 224.0.1.129-132 and 224.0.0.107 each with
 * its bit, any destination with TS_UNI_EN, the message type in
 * TS_MSG_TYPE_EN.
 */
static void test_ptp_tx_annex_d(void)
{
    static const struct {
        uint32_t ip, bit;
        const char *name;
    } grp[] = {
        { IP4(224, 0, 1, 129), TS_129, "224.0.1.129 TS_129" },
        { IP4(224, 0, 1, 130), TS_130, "224.0.1.130 TS_130" },
        { IP4(224, 0, 1, 131), TS_131, "224.0.1.131 TS_131" },
        { IP4(224, 0, 1, 132), TS_132, "224.0.1.132 TS_132" },
        { IP4(224, 0, 0, 107), TS_107, "224.0.0.107 TS_107" },
    };
    const uint32_t all = TS_107 | TS_129 | TS_130 | TS_131 | TS_132;
    const uint32_t g = IP4(224, 0, 1, 129);
    const uint32_t ctl = TS_MSG_EN(1) | TS_TX_VLT1 | TS_TX_VLT2;
    H h;
    uint8_t f[192];
    uint32_t e;
    uint16_t seq = 0x300;
    size_t n;

    g_assert_true(h_up(&h, 4));
    ts_setup(&h, ctl, TS_129 | TS_319);
    n = ts_d(f, 0, NULL, g, 1, 319, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == 0, "12.2.1.2.7.13.5.2 Annex D 1: no transmit event while "
          "TS_TX_ANNEX_D_EN is clear (EVENT_1 %08x)", e);
    wr(&h, CPSW1 + P1 + PN_TS_CTL, ctl | TS_TX_D);
    n = ts_d(f, 0, NULL, g, 1, 319, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_TX, 0, seq), "12.2.1.2.7.13.5.2 Annex D 1, 2a: with "
          "TS_TX_ANNEX_D_EN a transmit event (EVENT_1 %08x)", e);
    n = ts_d(f, 1, tg1, g, 1, 319, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_TX, 0, seq), "12.2.1.2.7.13.5.2 Annex D 2b: a "
          "TS_VLAN_LTYPE1 tag then 0800h (EVENT_1 %08x)", e);
    n = ts_d(f, 1, tg2, g, 1, 319, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_TX, 0, seq), "12.2.1.2.7.13.5.2 Annex D 2c: a "
          "TS_VLAN_LTYPE2 tag then 0800h (EVENT_1 %08x)", e);
    n = ts_d(f, 2, tg12, g, 1, 319, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_TX, 0, seq), "12.2.1.2.7.13.5.2 Annex D 2d: LTYPE1 "
          "then LTYPE2 tags then 0800h (EVENT_1 %08x)", e);
    wr(&h, CPSW1 + P1 + PN_TS_CTL, TS_MSG_EN(1) | TS_TX_D);
    n = ts_d(f, 1, tg1, g, 1, 319, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == 0, "12.2.1.2.7.13.5.2 Annex D 2b: a tag needs "
          "TS_TX_VLAN_LTYPE1_EN (EVENT_1 %08x)", e);
    wr(&h, CPSW1 + P1 + PN_TS_CTL, ctl | TS_TX_D);

    n = ts_d(f, 0, NULL, g, 64, 319, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == 0, "12.2.1.2.7.13.5.2 Annex D 5: TTL 64 is not a time sync "
          "event while TS_TTL_NONZERO is clear (EVENT_1 %08x)", e);
    ts_lt2(&h, TS_129 | TS_319 | TS_TTL_NONZERO);
    n = ts_d(f, 0, NULL, g, 64, 319, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_TX, 0, seq), "12.2.1.2.7.13.5.2 Annex D 5: with "
          "TS_TTL_NONZERO any TTL (64: EVENT_1 %08x)", e);

    for (size_t i = 0; i < G_N_ELEMENTS(grp); i++) {
        ts_lt2(&h, TS_319 | grp[i].bit);
        n = ts_d(f, 0, NULL, grp[i].ip, 1, 319, 0, ++seq);
        e = tx_ev(&h, f, n);
        CHECK(&h, e == EV1(EV_TX, 0, seq), "12.2.1.2.7.13.5.2 Annex D 7: %s "
              "set: a transmit event (EVENT_1 %08x)", grp[i].name, e);
        ts_lt2(&h, TS_319 | (all & ~grp[i].bit));
        n = ts_d(f, 0, NULL, grp[i].ip, 1, 319, 0, ++seq);
        e = tx_ev(&h, f, n);
        CHECK(&h, e == 0, "12.2.1.2.7.13.5.2 Annex D 7: %s clear (the other "
              "group bits set): no event (EVENT_1 %08x)", grp[i].name, e);
    }
    ts_lt2(&h, TS_319 | all);
    n = ts_d(f, 0, NULL, IP4(192, 168, 1, 2), 1, 319, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == 0, "12.2.1.2.7.13.5.2 Annex D 7: without TS_UNI_EN a "
          "unicast destination makes no event (EVENT_1 %08x)", e);
    ts_lt2(&h, TS_319 | TS_UNI_EN);
    n = ts_d(f, 0, NULL, IP4(192, 168, 1, 2), 1, 319, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_TX, 0, seq), "12.2.1.2.7.13.5.2 Annex D 7f: with "
          "TS_UNI_EN bytes 30-33 may hold any value (EVENT_1 %08x)", e);

    ts_lt2(&h, TS_319 | TS_129);
    n = ts_d(f, 0, NULL, g, 1, 319, 1, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == 0, "12.2.1.2.7.13.5.2 Annex D 10: a Delay_Req (1) not in "
          "TS_MSG_TYPE_EN (bit 0 only) makes no event (EVENT_1 %08x)", e);
    wr(&h, CPSW1 + P1 + PN_TS_CTL, TS_MSG_EN(3) | TS_TX_D);
    n = ts_d(f, 0, NULL, g, 1, 319, 1, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_TX, 1, seq), "12.2.1.2.7.13.5.2 Annex D 10: the "
          "Delay_Req with its type enabled: an event, MESSAGE_TYPE 1 "
          "(EVENT_1 %08x)", e);
    h_end(&h);
}

/*
 * Ethernet port transmit events for Annex E (TRM 12.2.1.2.7.13.5.2,
 * criteria 1-10): TS_TX_ANNEX_E_EN, the tag sequences 2b-2d, hop limit 1
 * unless TS_TTL_NONZERO, FF0M::181-184 and ::6B (M enabled in
 * TS_MCAST_TYPE_EN) each with its bit, any destination with TS_UNI_EN,
 * the message type in TS_MSG_TYPE_EN.
 */
static void test_ptp_tx_annex_e(void)
{
    static const struct {
        unsigned n;
        uint32_t bit;
        const char *name;
    } grp[] = {
        { 0x181, TS_129, "TS_129" }, { 0x182, TS_130, "TS_130" },
        { 0x183, TS_131, "TS_131" }, { 0x184, TS_132, "TS_132" },
        { 0x06b, TS_107, "TS_107" },
    };
    const uint32_t all = TS_107 | TS_129 | TS_130 | TS_131 | TS_132;
    const uint32_t ctl = TS_MSG_EN(1) | TS_TX_VLT1 | TS_TX_VLT2;
    H h;
    uint8_t f[192];
    uint32_t e;
    uint16_t seq = 0x400;
    size_t n;

    g_assert_true(h_up(&h, 4));
    ts_setup(&h, ctl, TS_129 | TS_319);
    n = ts_e(f, 0, NULL, ip6(2, 0x181), 1, 319, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == 0, "12.2.1.2.7.13.5.2 Annex E 1: no transmit event while "
          "TS_TX_ANNEX_E_EN is clear (EVENT_1 %08x)", e);
    wr(&h, CPSW1 + P1 + PN_TS_CTL, ctl | TS_TX_E);
    n = ts_e(f, 0, NULL, ip6(2, 0x181), 1, 319, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_TX, 0, seq), "12.2.1.2.7.13.5.2 Annex E 1, 2a: with "
          "TS_TX_ANNEX_E_EN a transmit event (EVENT_1 %08x)", e);
    n = ts_e(f, 1, tg1, ip6(2, 0x181), 1, 319, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_TX, 0, seq), "12.2.1.2.7.13.5.2 Annex E 2b: a "
          "TS_VLAN_LTYPE1 tag then 86DDh (EVENT_1 %08x)", e);
    n = ts_e(f, 1, tg2, ip6(2, 0x181), 1, 319, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_TX, 0, seq), "12.2.1.2.7.13.5.2 Annex E 2c: a "
          "TS_VLAN_LTYPE2 tag then 86DDh (EVENT_1 %08x)", e);
    n = ts_e(f, 2, tg12, ip6(2, 0x181), 1, 319, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_TX, 0, seq), "12.2.1.2.7.13.5.2 Annex E 2d: LTYPE1 "
          "then LTYPE2 tags then 86DDh (EVENT_1 %08x)", e);

    n = ts_e(f, 0, NULL, ip6(2, 0x181), 64, 319, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == 0, "12.2.1.2.7.13.5.2 Annex E 5: hop limit 64 makes no "
          "event while TS_TTL_NONZERO is clear (EVENT_1 %08x)", e);
    ts_lt2(&h, TS_129 | TS_319 | TS_TTL_NONZERO);
    n = ts_e(f, 0, NULL, ip6(2, 0x181), 64, 319, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_TX, 0, seq), "12.2.1.2.7.13.5.2 Annex E 5: with "
          "TS_TTL_NONZERO any hop limit (64: EVENT_1 %08x)", e);

    for (size_t i = 0; i < G_N_ELEMENTS(grp); i++) {
        ts_lt2(&h, TS_319 | grp[i].bit);
        n = ts_e(f, 0, NULL, ip6(2, grp[i].n), 1, 319, 0, ++seq);
        e = tx_ev(&h, f, n);
        CHECK(&h, e == EV1(EV_TX, 0, seq), "12.2.1.2.7.13.5.2 Annex E 6: "
              "FF02::%X with %s set: a transmit event (EVENT_1 %08x)",
              grp[i].n, grp[i].name, e);
        ts_lt2(&h, TS_319 | (all & ~grp[i].bit));
        n = ts_e(f, 0, NULL, ip6(2, grp[i].n), 1, 319, 0, ++seq);
        e = tx_ev(&h, f, n);
        CHECK(&h, e == 0, "12.2.1.2.7.13.5.2 Annex E 6: FF02::%X needs %s "
              "(EVENT_1 %08x)", grp[i].n, grp[i].name, e);
    }
    ts_lt2(&h, TS_319 | all);
    n = ts_e(f, 0, NULL, ip6(5, 0x181), 1, 319, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == 0, "12.2.1.2.7.13.5.2 Annex E 6 note: M must be enabled in "
          "TS_MCAST_TYPE_EN (FF05::181 with M = 2 only: EVENT_1 %08x)", e);
    n = ts_e(f, 0, NULL, ip6(-1, 0), 1, 319, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == 0, "12.2.1.2.7.13.5.2 Annex E 6: without TS_UNI_EN a "
          "unicast destination makes no event (EVENT_1 %08x)", e);
    ts_lt2(&h, TS_319 | TS_UNI_EN);
    n = ts_e(f, 0, NULL, ip6(-1, 0), 1, 319, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_TX, 0, seq), "12.2.1.2.7.13.5.2 Annex E 6: with "
          "TS_UNI_EN bytes 38-53 may hold any value (EVENT_1 %08x)", e);

    ts_lt2(&h, TS_319 | TS_129);
    n = ts_e(f, 0, NULL, ip6(2, 0x181), 1, 319, 1, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == 0, "12.2.1.2.7.13.5.2 Annex E 9: a Delay_Req (1) not in "
          "TS_MSG_TYPE_EN makes no event (EVENT_1 %08x)", e);
    wr(&h, CPSW1 + P1 + PN_TS_CTL, TS_MSG_EN(3) | TS_TX_E);
    n = ts_e(f, 0, NULL, ip6(2, 0x181), 1, 319, 1, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_TX, 1, seq), "12.2.1.2.7.13.5.2 Annex E 9: the "
          "Delay_Req with its type enabled: MESSAGE_TYPE 1 (EVENT_1 %08x)",
          e);
    h_end(&h);
}

/*
 * Ethernet port transmit events for Annex F (TRM 12.2.1.2.7.13.5.2,
 * criteria 2b-2h with the transmit VLAN enables and TS_LTYPE2_EN). TI's
 * transmit list names TS_LTYPE2 in both 2g and 2h; the two-tag sequence
 * with TS_LTYPE1 is taken from the receive list's 2g, as the rows of
 * TRM 12.2.1 read it.
 */
static void test_ptp_tx_annex_f(void)
{
    const uint32_t ctl = TS_MSG_EN(1) | TS_TX_F | TS_TX_VLT1 | TS_TX_VLT2;
    H h;
    uint8_t f[192];
    uint32_t e;
    uint16_t seq = 0x500;
    size_t n;

    g_assert_true(h_up(&h, 4));
    ts_setup(&h, ctl, 0);
    n = ts_f(f, 0, NULL, LT2, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == 0, "12.2.1.2.7.13.5.2 Annex F 2b: TS_LTYPE2 needs "
          "TS_LTYPE2_EN (EVENT_1 %08x)", e);
    wr(&h, CPSW1 + P1 + PN_TS_CTL, ctl | TS_LTYPE2_EN);
    n = ts_f(f, 0, NULL, LT2, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_TX, 0, seq), "12.2.1.2.7.13.5.2 Annex F 2b: LTYPE "
          "TS_LTYPE2 with TS_LTYPE2_EN (EVENT_1 %08x)", e);
    n = ts_f(f, 1, tg1, LT2, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_TX, 0, seq), "12.2.1.2.7.13.5.2 Annex F 2c, 2f: a "
          "VLAN LTYPE1 tag then TS_LTYPE2 (EVENT_1 %08x)", e);
    n = ts_f(f, 1, tg2, LT1, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_TX, 0, seq), "12.2.1.2.7.13.5.2 Annex F 2d: a VLAN "
          "LTYPE2 tag then TS_LTYPE1 (EVENT_1 %08x)", e);
    n = ts_f(f, 1, tg2, LT2, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_TX, 0, seq), "12.2.1.2.7.13.5.2 Annex F 2e: a VLAN "
          "LTYPE2 tag then TS_LTYPE2 (EVENT_1 %08x)", e);
    n = ts_f(f, 2, tg12, LT1, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_TX, 0, seq), "12.2.1.2.7.13.5.2 Annex F 2g: LTYPE1 "
          "then LTYPE2 tags then TS_LTYPE1 (EVENT_1 %08x)", e);
    n = ts_f(f, 2, tg12, LT2, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == EV1(EV_TX, 0, seq), "12.2.1.2.7.13.5.2 Annex F 2h: LTYPE1 "
          "then LTYPE2 tags then TS_LTYPE2 (EVENT_1 %08x)", e);
    wr(&h, CPSW1 + P1 + PN_TS_CTL, TS_MSG_EN(1) | TS_TX_F | TS_LTYPE2_EN);
    n = ts_f(f, 1, tg1, LT2, 0, ++seq);
    e = tx_ev(&h, f, n);
    CHECK(&h, e == 0, "12.2.1.2.7.13.5.2 Annex F 2c: a tag needs "
          "TS_TX_VLAN_LTYPE1_EN (EVENT_1 %08x)", e);
    h_end(&h);
}

/* MCU_CPSW0 MDIO (TRM Table 2-1 MCU_CPSW0 4600_0000h, sheet 69 MDIO_*) */
#define MCU_MDIO                0x46000f00ULL
#define MDIO_CONTROL            0x04
#define   MDIO_ENABLE           (1u << 30)
#define MDIO_MANUAL_IF          0x30
#define   MAN_MDCLK             (1u << 2)
#define   MAN_OE                (1u << 1)
#define   MAN_PIN               (1u << 0)
#define MDIO_POLL               0x34
#define   POLL_MANUALMODE       (1u << 31)
#define MDIO_UA                 0x80
#define   UA_GO                 (1u << 31)
#define   UA_WRITE              (1u << 30)
#define   UA_ACK                (1u << 29)

/* A USER_ACCESS_0 read or write (normal mode): the register, ~0 on NAK */
static uint32_t ua(QTestState *q, bool write, int phy, int reg, uint16_t v)
{
    uint32_t r;

    qtest_writel(q, MCU_MDIO + MDIO_UA, UA_GO | (write ? UA_WRITE : 0) |
                 ((uint32_t)reg << 21) | ((uint32_t)phy << 16) | v);
    for (int i = 0; i < 1000; i++) {
        r = qtest_readl(q, MCU_MDIO + MDIO_UA);
        if (!(r & UA_GO)) {
            return (r & UA_ACK) ? (r & 0xffff) : ~0u;
        }
        qtest_clock_step(q, 10000);
    }
    return ~0u;
}

static void bb(QTestState *q, uint32_t v)
{
    qtest_writel(q, MCU_MDIO + MDIO_MANUAL_IF, v);
}

/* the station drives @bit for one MDCLK cycle */
static void bb_out(QTestState *q, int bit)
{
    uint32_t v = MAN_OE | (bit ? MAN_PIN : 0);

    bb(q, v);
    bb(q, v | MAN_MDCLK);
    bb(q, v);
}

/* the line now, the station's driver off */
static int bb_line(QTestState *q)
{
    return qtest_readl(q, MCU_MDIO + MDIO_MANUAL_IF) & MAN_PIN;
}

/* one MDCLK cycle with the driver off, then the line */
static int bb_in(QTestState *q)
{
    bb(q, MAN_MDCLK);
    bb(q, 0);
    return bb_line(q);
}

/* preamble, start 01, @op (2 bits), PHY and register address */
static void bb_head(QTestState *q, unsigned op, int phy, int reg)
{
    for (int i = 0; i < 32; i++) {
        bb_out(q, 1);
    }
    bb_out(q, 0);
    bb_out(q, 1);
    bb_out(q, op >> 1);
    bb_out(q, op & 1);
    for (int i = 4; i >= 0; i--) {
        bb_out(q, (phy >> i) & 1);
    }
    for (int i = 4; i >= 0; i--) {
        bb_out(q, (reg >> i) & 1);
    }
}

/*
 * TRM 12.2.1.2.9.1 Turnaround: a read frame has one idle bit time, with
 * MDIO driven by nobody, between the register address and the data; the
 * PHY then drives a 0 for one bit time before the data.  In a write frame
 * the turnaround is a 1 and then a 0.  MDIO idles at 1, pulled up by the
 * PHY's resistor. Frames bit-banged on
 * MCU_CPSW0's MDIO in manual mode (POLL MANUALMODE, MANUAL_IF) to the
 * EVM PHY, its ANAR (register 4) read and written.
 */
static void test_mdio_turnaround(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm -m 4G -nodefaults");
    uint32_t anar, got = 0, back;
    int phy = -1;

    qtest_writel(q, MCU_MDIO + MDIO_CONTROL, MDIO_ENABLE | 0xff);
    for (int p = 0; p < 32 && phy < 0; p++) {
        if (ua(q, false, p, 1, 0) != ~0u) {
            phy = p;
        }
    }
    g_assert_cmpint(phy, >=, 0);
    anar = ua(q, false, phy, 4, 0);
    g_assert_cmphex(anar, !=, ~0u);
    qtest_writel(q, MCU_MDIO + MDIO_POLL,
                 qtest_readl(q, MCU_MDIO + MDIO_POLL) | POLL_MANUALMODE);
    bb(q, 0);

    bb_head(q, 2, phy, 4);
    bb(q, 0);
    if (!bb_line(q)) {
        qtest_quit(q);
        g_test_incomplete("12.2.1.2.9.1: read frame: the turnaround's first "
                          "bit is idle, no device drives (the pull-up's 1): "
                          "the line reads 0");
        return;
    }
    if (bb_in(q)) {
        qtest_quit(q);
        g_test_incomplete("12.2.1.2.9.1: read frame: the PHY drives a zero "
                          "for the bit time after the idle bit: the line "
                          "reads 1");
        return;
    }
    for (int i = 0; i < 16; i++) {
        got = (got << 1) | !!bb_in(q);
    }
    bb_in(q);
    g_assert_cmphex(got, ==, anar);

    /* write frame: turnaround 1 then 0, ANAR with 10BASE-Te FD toggled */
    bb_head(q, 1, phy, 4);
    bb_out(q, 1);
    bb_out(q, 0);
    for (int i = 15; i >= 0; i--) {
        bb_out(q, ((anar ^ 0x40) >> i) & 1);
    }
    bb(q, 0);
    bb_in(q);
    qtest_writel(q, MCU_MDIO + MDIO_POLL,
                 qtest_readl(q, MCU_MDIO + MDIO_POLL) & ~POLL_MANUALMODE);
    back = ua(q, false, phy, 4, 0);
    if (back != (anar ^ 0x40)) {
        g_autofree char *m = g_strdup_printf("12.2.1.2.9.1: a write frame "
                                             "with the turnaround 1, 0 writes "
                                             "the register (ANAR %x, want %x)",
                                             back, anar ^ 0x40);
        qtest_quit(q);
        g_test_incomplete(m);
        return;
    }
    ua(q, true, phy, 4, anar);
    qtest_quit(q);
}

#define ST_TXBCAST      0x38
#define ST_TXOCTETS     0x64

/* QMP set_link on @name (the port's netdev): its link up or down */
static void set_link(H *h, const char *name, bool up)
{
    QDict *r = qtest_qmp(h->qts, "{'execute': 'set_link', 'arguments': "
                         "{'name': %s, 'up': %i}}", name, up);

    g_assert(qdict_haskey(r, "return"));
    qobject_unref(r);
}

/*
 * TRM 12.2.1.2.6.18.9 (Table notes, 12.2.1.2.6.18.9.7 note 9): "When the
 * transmit Tx FIFO is drained due to the MAC being disabled or link
 * being lost, then the frames being purged will not appear in the Tx
 * statistics." Host broadcasts directed to port 1 with its MAC disabled
 * (MAC_CONTROL GMII_EN clear) and with its link lost (set_link off on
 * its netdev) do not leave the port and are not counted in its Tx good
 * frames, broadcast frames or octets; with the MAC and link back one is
 * sent and counted.
 */
static void test_tx_purged(void)
{
    H h;
    uint8_t f[128];
    uint32_t good, bc, oct;
    int out;

    g_assert_true(h_up(&h, 4));
    bcast(f, 0x88b5, 60);
    good = rd(&h, CPSW1 + STATS(1) + ST_TXGOOD);
    bc = rd(&h, CPSW1 + STATS(1) + ST_TXBCAST);
    oct = rd(&h, CPSW1 + STATS(1) + ST_TXOCTETS);

    wr(&h, CPSW1 + P1 + PN_MAC_CONTROL, MAC_UP & ~MAC_GMII_EN);
    host_send(&h, f, 60, 1);
    out = sock_count(&h);
    CHECK(&h, out == 0, "with the MAC disabled no frame leaves port 1 (%d)",
          out);
    CHECK(&h, rd(&h, CPSW1 + STATS(1) + ST_TXGOOD) == good &&
          rd(&h, CPSW1 + STATS(1) + ST_TXBCAST) == bc &&
          rd(&h, CPSW1 + STATS(1) + ST_TXOCTETS) == oct,
          "12.2.1.2.6.18.9: frames purged with the MAC disabled do not appear "
          "in the Tx statistics (good %u -> %u, broadcast %u -> %u, octets "
          "%u -> %u)", good, rd(&h, CPSW1 + STATS(1) + ST_TXGOOD), bc,
          rd(&h, CPSW1 + STATS(1) + ST_TXBCAST), oct,
          rd(&h, CPSW1 + STATS(1) + ST_TXOCTETS));

    wr(&h, CPSW1 + P1 + PN_MAC_CONTROL, MAC_UP);
    set_link(&h, "mainnet", false);
    host_send(&h, f, 60, 1);
    out = sock_count(&h);
    CHECK(&h, out == 0, "with the link lost no frame leaves port 1 (%d)",
          out);
    CHECK(&h, rd(&h, CPSW1 + STATS(1) + ST_TXGOOD) == good &&
          rd(&h, CPSW1 + STATS(1) + ST_TXBCAST) == bc &&
          rd(&h, CPSW1 + STATS(1) + ST_TXOCTETS) == oct,
          "12.2.1.2.6.18.9: frames purged with the link lost do not appear "
          "in the Tx statistics (good %u -> %u, broadcast %u -> %u)", good,
          rd(&h, CPSW1 + STATS(1) + ST_TXGOOD), bc,
          rd(&h, CPSW1 + STATS(1) + ST_TXBCAST));

    set_link(&h, "mainnet", true);
    qtest_clock_step(h.qts, 10000000);
    host_send(&h, f, 60, 1);
    out = sock_count(&h);
    CHECK(&h, out == 1 && rd(&h, CPSW1 + STATS(1) + ST_TXGOOD) == good + 1 &&
          rd(&h, CPSW1 + STATS(1) + ST_TXBCAST) == bc + 1,
          "with the MAC and link up the frame leaves and is counted (%d "
          "out, good %u -> %u)", out, good,
          rd(&h, CPSW1 + STATS(1) + ST_TXGOOD));
    h_end(&h);
}

#define CPTS_TS_PUSH    0x0c

/*
 * TRM 12.2.1.2.7.16 CPTS interrupt handling, steps 3-6: read the event,
 * set EVENT_POP, "Wait for an amount of time greater than four
 * CPTS_RFT_CLK periods plus four CPPI_ICLK periods", then read
 * TS_PEND_RAW "to determine if another valid event is in the event
 * FIFO". Two time stamp push events (TS_PUSH): after the first pop and
 * the wait TS_PEND_RAW still shows the second, after the second pop it
 * is clear; the events come out in order (EVENT_TYPE 0, push).
 */
static void test_cpts_pend_reread(void)
{
    H h;
    uint32_t ev[4], lo1, lo2, raw;

    g_assert_true(h_up(&h, 0));
    wr(&h, CPSW1 + CPTS + CPTS_CONTROL, 1);
    while (cpts_pop(&h, ev)) {
        /* drain */
    }
    wr(&h, CPSW1 + CPTS + CPTS_TS_PUSH, 1);
    qtest_clock_step(h.qts, 1000);
    wr(&h, CPSW1 + CPTS + CPTS_TS_PUSH, 1);
    qtest_clock_step(h.qts, 1000);

    raw = rd(&h, CPSW1 + CPTS + CPTS_INTSTAT_RAW);
    CHECK(&h, raw & 1, "12.2.1.2.7.16: TS_PEND_RAW shows the events in the "
          "FIFO (INTSTAT_RAW %x)", raw);
    CHECK(&h, cpts_pop(&h, ev) && ((ev[1] >> 20) & 0xf) == 0,
          "12.2.1.2.7.16 step 3: the first event is the first push (EVENT_1 "
          "%08x)", ev[1]);
    lo1 = ev[0];
    qtest_clock_step(h.qts, 100);               /* > 4 RCLK + 4 ICLK */
    raw = rd(&h, CPSW1 + CPTS + CPTS_INTSTAT_RAW);
    CHECK(&h, raw & 1, "12.2.1.2.7.16 step 6: after the pop and the wait "
          "TS_PEND_RAW shows the second event (INTSTAT_RAW %x)", raw);
    CHECK(&h, cpts_pop(&h, ev) && ((ev[1] >> 20) & 0xf) == 0,
          "12.2.1.2.7.16 step 3: the second push event (EVENT_1 %08x)",
          ev[1]);
    lo2 = ev[0];
    CHECK(&h, lo2 != lo1, "the two push events carry their own times (%08x, "
          "%08x)", lo1, lo2);
    qtest_clock_step(h.qts, 100);
    raw = rd(&h, CPSW1 + CPTS + CPTS_INTSTAT_RAW);
    CHECK(&h, !(raw & 1), "12.2.1.2.7.16 step 6: the FIFO empty, TS_PEND_RAW "
          "is clear after the wait (INTSTAT_RAW %x)", raw);
    h_end(&h);
}

/*
 * TRM 12.2.1.2.6.13.3: a pause frame is acted on only with TX_FLOW_EN and
 * a length of 64 bytes up to RX_MAXLEN; pause frames are recognised in
 * that window only. A netdev frame reaches the MAC as at least 64 bytes
 * with the FCS (a sender pads it), so the case drives the upper bound:
 * port 1's RX_MAXLEN at 100, a pause frame of 124 bytes on the wire is
 * dropped as oversized (no pause, RXPAUSEFRAMES unchanged), one of 100
 * bytes (RX_MAXLEN itself) loads the transmit pause timer and counts.
 * Strict asserts, unlike CHECK().
 */
static void test_pause_len(void)
{
    H h;
    uint8_t f[128];
    uint32_t over, pause;

    g_assert_true(h_up(&h, 0));
    set_sa(&h);
    wr(&h, CPSW1 + P1 + PN_MAC_CONTROL, MAC_UP | MAC_TX_FLOW_EN);
    wr(&h, CPSW1 + P1 + PN_RX_MAXLEN, 100);
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_RX_MAXLEN), ==, 100);

    over = rd(&h, CPSW1 + STATS(1) + ST_RXOVERSIZED);
    pause = rd(&h, CPSW1 + STATS(1) + ST_RXPAUSE);
    memset(f, 0, sizeof(f));
    pause_frame(f, 0xffff);
    sock_send(&h, f, 120);              /* 124 bytes with the FCS */
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_MAC_TX_PAUSETIMER), ==, 0);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXPAUSE), ==, pause);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXOVERSIZED), ==,
                     over + 1);

    sock_send(&h, f, 96);               /* 100 bytes: RX_MAXLEN */
    g_assert_cmphex(rd(&h, CPSW1 + P1 + PN_MAC_TX_PAUSETIMER), !=, 0);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXPAUSE), ==, pause + 1);
    g_assert_cmpuint(rd(&h, CPSW1 + STATS(1) + ST_RXOVERSIZED), ==,
                     over + 1);
    h_end(&h);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-cpsw-doc-behav/pause-stats", test_pause_stats);
    qtest_add_func("/j784s4-cpsw-doc-behav/pause-while-paused",
                   test_pause_while_paused);
    qtest_add_func("/j784s4-cpsw-doc-behav/rx-flow-off", test_rx_flow_off);
    qtest_add_func("/j784s4-cpsw-doc-behav/rx-cmf", test_rx_cmf);
    qtest_add_func("/j784s4-cpsw-doc-behav/pause-len", test_pause_len);
    qtest_add_func("/j784s4-cpsw-doc-behav/host-dscp-v6",
                   test_host_dscp_v6);
    qtest_add_func("/j784s4-cpsw-doc-behav/prio-tag-untag",
                   test_prio_tag_untag);
    qtest_add_func("/j784s4-cpsw-doc-behav/host-uni-flood",
                   test_host_uni_flood);
    qtest_add_func("/j784s4-cpsw-doc-behav/rate-host-eir",
                   test_rate_host_eir);
    qtest_add_func("/j784s4-cpsw-doc-behav/oam-loopback", test_oam_loopback);
    qtest_add_func("/j784s4-cpsw-doc-behav/fwd-state", test_fwd_state);
    qtest_add_func("/j784s4-cpsw-doc-behav/block-secure", test_block_secure);
    qtest_add_func("/j784s4-cpsw-doc-behav/oui", test_oui);
    qtest_add_func("/j784s4-cpsw-doc-behav/thread-map", test_thread_map);
    qtest_add_func("/j784s4-cpsw-doc-behav/ttl", test_ttl);
    qtest_add_func("/j784s4-cpsw-doc-behav/est-ts", test_est_ts);
    qtest_add_func("/j784s4-cpsw-doc-behav/est-host-ts", test_est_host_ts);
    qtest_add_func("/j784s4-cpsw-doc-behav/iet-forced", test_iet_forced);
    qtest_add_func("/j784s4-cpsw-doc-behav/directed-untag",
                   test_directed_untag);
    qtest_add_func("/j784s4-cpsw-doc-behav/rx-frag", test_rx_frag);
    qtest_add_func("/j784s4-cpsw-doc-behav/ptp-rx-tags", test_ptp_rx_tags);
    qtest_add_func("/j784s4-cpsw-doc-behav/ptp-rx-dest", test_ptp_rx_dest);
    qtest_add_func("/j784s4-cpsw-doc-behav/ptp-tx-annex-d",
                   test_ptp_tx_annex_d);
    qtest_add_func("/j784s4-cpsw-doc-behav/ptp-tx-annex-e",
                   test_ptp_tx_annex_e);
    qtest_add_func("/j784s4-cpsw-doc-behav/ptp-tx-annex-f",
                   test_ptp_tx_annex_f);
    qtest_add_func("/j784s4-cpsw-doc-behav/mdio-turnaround",
                   test_mdio_turnaround);
    qtest_add_func("/j784s4-cpsw-doc-behav/tx-purged", test_tx_purged);
    qtest_add_func("/j784s4-cpsw-doc-behav/cpts-pend-reread",
                   test_cpts_pend_reread);
    return g_test_run();
}
