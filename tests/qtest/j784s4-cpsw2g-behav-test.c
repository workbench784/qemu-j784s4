/*
 * QTests of the MCU_CPSW0 (CPSW_2G, 0x46000000) behaviours of TI's TRM
 * SPRUJ52E section 12.2.1, through its two ports: Ethernet port 1 (the
 * first -nic, a socket here) and the CPPI host port 0 on the MCU NAVSS
 * UDMA (MCU_NAVSS0_UDMAP_0, ring accelerator MCU_NAVSS0_RINGACC0).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Expectations from TI's documents only: TRM SPRUJ52E 12.2.1 (the
 * sections are named at each case) and the register workbook
 * J784S4_Registers_Public_20250808.xlsx sheet 69 (CPSW1 / MCU_CPSW0:
 * offsets, fields, resets).
 *
 * The UDMA set-up follows tests/qtest/indep/cpsw-indep-host-test.c (main
 * NAVSS) with the MCU NAVSS's addresses (TRM Table 2-1; the machine maps
 * gcfg 0x285C0000, rchanrt 0x2A800000, tchanrt 0x2AA00000, tchan
 * 0x284A0000, rchan 0x284C0000, rflow 0x28400000, ring cfg 0x28440000,
 * ring rt 0x2B800000) and the resources TI's resource board configuration
 * (rm-cfg.yaml, ti-u-boot 11.02.18) gives host 12 (A72_2) on the MCU
 * UDMAP (TISCI device 329) and ring accelerator (328): tx/rx channels
 * 2-4, rx flows 48-55, general purpose rings 96-115. PSI-L: MCU UDMAP
 * threads from 6000h (TI Linux k3-udma.c j721e_mcu_data.psil_base),
 * MCU_CPSW0 source thread 7000h and destination F000h (TI Linux
 * k3-psil-j784s4.c); the pairing through TISCI RM_PSIL_PAIR on nav_id 323
 * (MCU_NAVSS0).
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include <sys/socket.h>
#include "libqtest.h"

#define NSLOT           10
#define SLOT1           0               /* -nic of MCU_CPSW0 port 1 */

#define CPSW            0x46000000ULL
#define MDIO(off)       (0x0F00 + (off))
#define MDIO_CONTROL    0x04
#define   MDIO_ENABLE           (1u << 30)
#define MDIO_LINK       0x0C
#define MDIO_LINK_INT_RAW 0x10
#define MDIO_LINK_INT_MASK_SET 0x18
#define MDIO_POLL       0x34
#define   POLL_STATECHANGEMODE  (1u << 30)
#define MDIO_USER_ACCESS0 0x80
#define   UA_GO                 (1u << 31)
#define   UA_ACK                (1u << 29)
#define NU_CONTROL      0x20004
#define   NU_CTL_P0_ENABLE      (1u << 2)
#define   NU_CTL_P0_RX_PAD      (1u << 14)
#define   NU_CTL_P0_TX_CRC_REMOVE (1u << 13)
#define NU_STAT_PORT_EN 0x20014
#define NU_SOFT_IDLE    0x2001C
#define P0_FLOW_ID_OFFSET 0x21008
#define P1_MAC_CONTROL  0x22330
#define   MAC_FULLDUPLEX        (1u << 0)
#define   MAC_GMII_EN           (1u << 5)
#define   MAC_GIG               (1u << 7)
#define   MAC_CMD_IDLE          (1u << 11)
#define MAC_UP          (MAC_GMII_EN | MAC_GIG | MAC_FULLDUPLEX)
#define P1_MAC_STATUS   0x22334
#define   MACSTS_IDLE           (1u << 31)
#define STATS(p)        (0x3A000 + 0x200 * (p))
#define ST_RXGOOD       0x000
#define ST_RXBCAST      0x004
#define ST_TXGOOD       0x034
#define ST_ALE_DROP     0x028
#define ST_PORTMASK_DROP 0x088
#define ST_DA_EQ_SA_DROP 0x098
#define ST_BLOCK_DROP   0x09C
#define ST_SECURE_DROP  0x0A0
#define CPTS(off)       (0x3D000 + (off))
#define CPTS_CONTROL    0x04
#define   CPTS_EN               (1u << 0)
#define CPTS_TS_PUSH    0x0C
#define CPTS_INTSTAT_RAW 0x20
#define CPTS_EVENT_POP  0x30
#define CPTS_EVENT_0    0x34
#define CPTS_EVENT_1    0x38

#define ALE(off)        (0x3E000 + (off))
#define ALE_CONTROL     0x008
#define   ALE_ENABLE            (1u << 31)
#define   ALE_CLEAR_TABLE       (1u << 30)
#define   ALE_AGE_OUT_NOW       (1u << 29)
#define   ALE_EN_HOST_UNI_FLOOD (1u << 8)
#define   ALE_OUI_DENY          (1u << 5)
#define   ALE_BYPASS            (1u << 4)
#define   ALE_VLAN_AWARE        (1u << 2)
#define   ALE_AUTH_MODE         (1u << 1)
#define ALE_CTRL2       0x00C
#define   CTRL2_NODROP_SRCMCST  (1u << 22)
#define ALE_TBLCTL      0x020
#define   TBLCTL_WRITE          (1u << 31)
#define ALE_TBLW2       0x034
#define ALE_TBLW1       0x038
#define ALE_TBLW0       0x03C
#define ALE_PORTCTL(p)  (0x040 + 4 * (p))
#define   PS_DISABLED   0
#define   PS_BLOCKED    1
#define   PS_LEARNING   2
#define   PS_FORWARD    3
#define ALE_OAM_LB_CTRL 0x0BC
#define ALE_POLICECFG0  0x100
#define ALE_POLICETBLCTL 0x120
#define   POL_WRITE             (1u << 31)

/* MCU NAVSS */
#define UDMAP_TCHAN     0x284A0000ULL
#define UDMAP_RCHAN     0x284C0000ULL
#define UDMAP_RFLOW     0x28400000ULL
#define UDMAP_TCHANRT   0x2AA00000ULL
#define UDMAP_RCHANRT   0x2A800000ULL
#define RA_CFG          0x28440000ULL
#define RA_RT           0x2B800000ULL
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
#define DEV_MCU_NAVSS0  323
#define UDMA_THREAD(c)  (0x6000 + (c))
#define DST(t)          ((t) | 0x8000)
#define CPSW_THREAD     0x7000

#define TXCH            2
#define RXCH            2
#define FLOW0           48
#define NFLOW           8
#define R_TXC           96
#define R_FDQ           97
#define R_RX            98
#define RING_N          16
#define NRXD            8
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
    return rd(h, CPSW + off);
}

static void cwr(H *h, uint32_t off, uint32_t v)
{
    wr(h, CPSW + off, v);
}

static void run(H *h, int n)
{
    for (int i = 0; i < n; i++) {
        qtest_clock_step(h->qts, 100000);
    }
}

/* A socket on MCU_CPSW0 port 1 (nic0), hub ports on the other -nics. */
static void h_start(H *h)
{
    g_autoptr(GString) cmd = g_string_new("-machine j784s4-evm -m 4G "
                                          "-nodefaults");
    int sv[2] = { -1, -1 };

    memset(h, 0, sizeof(*h));
    for (int i = 0; i < NSLOT; i++) {
        if (i == SLOT1) {
            g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
            h->fd = sv[0];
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
    static uint8_t seq = 0x50;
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
    uint32_t pl[3] = { DEV_MCU_NAVSS0, src, dst };

    return tisci(h, MSG_RM_PSIL_PAIR, pl, 3);
}

static void rx_desc_free(H *h, int i)
{
    uint64_t d = RXDESC(i);

    qtest_memset(h->qts, d, 0, 0x100);
    qtest_writel(h->qts, d + 0, PD_TYPE_HOST);
    qtest_writel(h->qts, d + 8, R_FDQ);
    qtest_writel(h->qts, d + 36, RXBUFLEN);
    qtest_writel(h->qts, d + 40, (uint32_t)RXBUF(i));
    qtest_writel(h->qts, d + 44, (uint32_t)(RXBUF(i) >> 32));
    qtest_writeq(h->qts, RMEM(R_FDQ) + 8 * (h->fdqi % RING_N), d);
    h->fdqi++;
    wr(h, RING_RT(R_FDQ) + RT_DB, 1);
}

/*
 * MCU_CPSW0 brought up as TRM 12.2.1.3.1 lists it (CPSW_CONTROL with
 * P0_ENABLE and P0_TX_CRC_REMOVE, statistics on, ALE cleared and enabled,
 * ports 0 and 1 forwarding, MAC 1 at @macctl), then the MCU UDMA: Tx
 * channel TXCH to the CPSW's destination thread, Rx channel RXCH with
 * flows FLOW0..FLOW0+NFLOW-1, NRXD free descriptors, P0 FLOW_ID_OFFSET =
 * FLOW0.
 */
static void host_up2(H *h, uint32_t alectl, uint32_t macctl)
{
    h_start(h);
    cwr(h, NU_CONTROL, NU_CTL_P0_ENABLE | NU_CTL_P0_RX_PAD |
        NU_CTL_P0_TX_CRC_REMOVE);
    cwr(h, NU_STAT_PORT_EN, 0x3);
    cwr(h, P1_MAC_CONTROL, macctl);
    cwr(h, ALE(ALE_CONTROL), ALE_CLEAR_TABLE);
    run(h, 1);
    cwr(h, ALE(ALE_CONTROL), ALE_ENABLE | alectl);
    cwr(h, ALE(ALE_PORTCTL(0)), PS_FORWARD);
    cwr(h, ALE(ALE_PORTCTL(1)), PS_FORWARD);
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
    for (int i = 0; i < NRXD; i++) {
        rx_desc_free(h, i);
    }
    wr(h, RCHAN(RXCH) + U_CFG, CFG_CHAN_TYPE_PKT | CFG_BURST_64 | 16);
    wr(h, RCHAN(RXCH) + U_CQ, R_RX);
    wr(h, RCHAN(RXCH) + U_RFLOW_RNG, (NFLOW << 16) | FLOW0);
    g_assert_true(psil_pair(h, UDMA_THREAD(TXCH), DST(CPSW_THREAD)));
    g_assert_true(psil_pair(h, CPSW_THREAD, DST(UDMA_THREAD(RXCH))));
    wr(h, TCHANRT(TXCH) + RT_PEER8, 1u << 31);
    wr(h, TCHANRT(TXCH) + RT_CTL, RT_EN);
    wr(h, RCHANRT(RXCH) + RT_PEER8, 1u << 31);
    wr(h, RCHANRT(RXCH) + RT_CTL, RT_EN);
    cwr(h, P0_FLOW_ID_OFFSET, FLOW0);
}

static void host_up(H *h, uint32_t alectl)
{
    host_up2(h, alectl, MAC_UP);
}

/* One host packet, TO_PORT @to_port (0: switched by the ALE). */
static void host_send(H *h, const uint8_t *f, size_t len, int to_port)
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
    wr(h, RING_RT(TXCH) + RT_DB, 1);
    run(h, 20);
    while (ring_occ(h, R_TXC)) {
        ring_pop(h, R_TXC, &h->txci);
    }
}

static void sock_send(H *h, const uint8_t *f, size_t len)
{
    uint32_t be = cpu_to_be32(len);

    g_assert_cmpint(send(h->fd, &be, 4, 0), ==, 4);
    g_assert_cmpint(send(h->fd, f, len, 0), ==, (ssize_t)len);
    run(h, 20);
}

/* A frame port 1 sent within 5 ms of virtual time; -1 if none. */
static int sock_recv(H *h, uint8_t *buf, size_t max)
{
    uint32_t be;

    for (int i = 0; i < 50; i++) {
        ssize_t n = recv(h->fd, &be, 4, MSG_DONTWAIT);

        if (n == 4) {
            uint32_t len = be32_to_cpu(be);

            g_assert(len <= max);    /* fatal: buf overflow otherwise */
            g_assert_cmpint(recv(h->fd, buf, len, MSG_WAITALL), ==, len);
            return len;
        }
        run(h, 1);
    }
    return -1;
}

/*
 * The next frame given to the host (5 ms of virtual time), into @buf;
 * its length, -1 if none; @flow the destination tag low byte (the flow).
 * The descriptor goes back to the free queue.
 */
static int host_recv(H *h, uint8_t *buf, size_t max, int *flow)
{
    uint64_t d;
    uint32_t len;
    int i;

    for (i = 0; i < 50 && !ring_occ(h, R_RX); i++) {
        run(h, 1);
    }
    if (!ring_occ(h, R_RX)) {
        return -1;
    }
    d = ring_pop(h, R_RX, &h->rxi) & 0xffffffffffffULL;
    i = (d - RXDESC(0)) / 0x100;
    g_assert(i >= 0 && i < NRXD);
    len = qtest_readl(h->qts, d) & 0x3fffff;
    g_assert(len <= max);
    qtest_memread(h->qts, RXBUF(i), buf, len);
    if (flow) {
        *flow = qtest_readl(h->qts, d + 12) & 0xff;
    }
    rx_desc_free(h, i);
    return len;
}

/* Does the host get a frame with source address @sa_lo (5 ms)? */
static bool host_gets(H *h, uint8_t sa_lo)
{
    uint8_t b[RXBUFLEN];
    int n;

    while ((n = host_recv(h, b, sizeof(b), NULL)) >= 0) {
        if (n >= 14 && b[11] == sa_lo) {
            return true;
        }
    }
    return false;
}

/* Does port 1 send a frame with source address @sa_lo (5 ms)? */
static bool wire_gets(H *h, uint8_t sa_lo)
{
    uint8_t b[RXBUFLEN];
    int n;

    while ((n = sock_recv(h, b, sizeof(b))) >= 0) {
        if (n >= 14 && b[11] == sa_lo) {
            return true;
        }
    }
    return false;
}

static uint32_t pstat(H *h, int p, uint32_t off)
{
    return crd(h, STATS(p) + off);
}

static const uint8_t bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

/* 02:11:22:33:44:<lo> (unicast) or 03:... (multicast) */
static void mac(uint8_t *m, uint8_t first, uint8_t lo)
{
    m[0] = first; m[1] = 0x11; m[2] = 0x22; m[3] = 0x33; m[4] = 0x44;
    m[5] = lo;
}

/* An Ethernet frame (no FCS, as QEMU's backends carry it). */
static size_t frame(uint8_t *f, const uint8_t *da, const uint8_t *sa,
                    int vid, size_t len)
{
    size_t o = 12;

    memset(f, 0, len);
    memcpy(f, da, 6);
    memcpy(f + 6, sa, 6);
    if (vid >= 0) {
        stw_be_p(f + 12, 0x8100);
        stw_be_p(f + 14, vid);
        o = 16;
    }
    stw_be_p(f + o, 0x88b5);            /* IEEE 802 local experimental */
    for (size_t i = o + 2; i < len; i++) {
        f[i] = i;
    }
    return len;
}

/* A 64-byte frame DA @da, SA 02:11:22:33:44:@sa_lo from the wire. */
static void wire_send(H *h, const uint8_t *da, uint8_t sa_lo)
{
    uint8_t f[64], sa[6];

    mac(sa, 0x02, sa_lo);
    frame(f, da, sa, -1, sizeof(f));
    sock_send(h, f, sizeof(f));
}

/* A 64-byte frame from the host, SA ...:@sa_lo, TO_PORT @to_port. */
static void host_tx(H *h, const uint8_t *da, uint8_t sa_lo, int to_port)
{
    uint8_t f[64], sa[6];

    mac(sa, 0x02, sa_lo);
    frame(f, da, sa, -1, sizeof(f));
    host_send(h, f, sizeof(f), to_port);
}

/* ALE table (TRM 12.2.1.2.6.1.9; sheet 69 ALE_TBLCTL, ALE_TBLW0-2). */
static void ale_write(H *h, int idx, const uint32_t w[3])
{
    cwr(h, ALE(ALE_TBLW0), w[0]);
    cwr(h, ALE(ALE_TBLW1), w[1]);
    cwr(h, ALE(ALE_TBLW2), w[2]);
    cwr(h, ALE(ALE_TBLCTL), TBLCTL_WRITE | idx);
}

static void ale_read(H *h, int idx, uint32_t w[3])
{
    cwr(h, ALE(ALE_TBLCTL), idx);
    w[0] = crd(h, ALE(ALE_TBLW0));
    w[1] = crd(h, ALE(ALE_TBLW1));
    w[2] = crd(h, ALE(ALE_TBLW2));
}

/*
 * Table 12-119 unicast address entry: address 47:0, ENTRY_TYPE 61:60 =
 * 01, UNICAST_TYPE 63:62 (00 static, 01 ageable untouched, 10 OUI, 11
 * ageable touched), SECURE 64, BLOCK 65, PORT_NUMBER 67:66.
 */
static void ucast(uint32_t w[3], const uint8_t *m, int port, bool block,
                  bool secure, unsigned type)
{
    w[0] = ldl_be_p(m + 2);
    w[1] = lduw_be_p(m) | (1u << 28) | (type << 30);
    w[2] = (secure ? 1 : 0) | (block ? 2 : 0) | ((uint32_t)port << 2);
}

/*
 * Table 12-117 multicast entry: MCAST_FWD_STATE 63:62, SUPER 65,
 * PORT_MASK 67:66.
 */
static void mcast(uint32_t w[3], const uint8_t *m, unsigned portmask,
                  bool super, unsigned fwd)
{
    w[0] = ldl_be_p(m + 2);
    w[1] = lduw_be_p(m) | (1u << 28) | (fwd << 30);
    w[2] = (super ? 2 : 0) | (portmask << 2);
}

/* Table 12-120 OUI entry: UNICAST_OUI 47:24, UNICAST_TYPE 10. */
static void oui(uint32_t w[3], const uint8_t *m)
{
    w[0] = (uint32_t)m[2] << 24;
    w[1] = lduw_be_p(m) | (1u << 28) | (2u << 30);
    w[2] = 0;
}

/* Table 12-122 VLAN entry: members 1:0, ENTRY_TYPE 10, VLAN_ID 59:48. */
static void vlan(uint32_t w[3], int vid, unsigned members)
{
    w[0] = members & 3;
    w[1] = ((uint32_t)vid << 16) | (2u << 28);
    w[2] = 0;
}

/* The index of the address entry of @m among the 64, or -1. */
static int ale_find(H *h, const uint8_t *m, uint32_t w[3])
{
    for (int i = 0; i < 64; i++) {
        ale_read(h, i, w);
        if (((w[1] >> 28) & 3) == 1 && w[0] == ldl_be_p(m + 2) &&
            (w[1] & 0xffff) == lduw_be_p(m)) {
            return i;
        }
    }
    return -1;
}

/* ------------------------------------------------------------------ */

/*
 * Rows 1, 61. TRM 12.2.1.1.1: two ports, Ethernet port 1 and the CPPI
 * host port 0. 12.2.1.2.6.10.9.4: with MAC_CONTROL EXT_EN clear the RGMII
 * is in forced mode, link up, duplex from FULLDUPLEX, speed from GIG
 * (clear: 100 Mb/s). A host packet directed to port 1 (12.2.1.2.8.2)
 * leaves port 1; a broadcast received on port 1 reaches the host; the
 * statistics (12.2.1.2.6.18: port 0 RX = from the host, TX = to the host)
 * count both.
 */
static void test_two_port(void)
{
    H h;
    uint8_t f[64], b[RXBUFLEN], sa[6];
    int n, flow;

    host_up2(&h, 0, MAC_GMII_EN | MAC_FULLDUPLEX);
    mac(sa, 0x02, 0x10);
    frame(f, bcast, sa, -1, sizeof(f));
    host_send(&h, f, sizeof(f), 1);
    n = sock_recv(&h, b, sizeof(b));
    g_assert_cmpint(n, ==, sizeof(f));
    g_assert_cmpmem(b, n, f, sizeof(f));
    g_assert_cmpuint(pstat(&h, 0, ST_RXGOOD), ==, 1);
    g_assert_cmpuint(pstat(&h, 1, ST_TXGOOD), ==, 1);

    mac(sa, 0x02, 0x20);
    frame(f, bcast, sa, -1, sizeof(f));
    sock_send(&h, f, sizeof(f));
    n = host_recv(&h, b, sizeof(b), &flow);
    g_assert_cmpint(n, ==, sizeof(f));
    g_assert_cmpmem(b, n, f, sizeof(f));
    g_assert_cmpuint(pstat(&h, 1, ST_RXGOOD), ==, 1);
    g_assert_cmpuint(pstat(&h, 1, ST_RXBCAST), ==, 1);
    g_assert_cmpuint(pstat(&h, 0, ST_TXGOOD), ==, 1);
    /* nothing back out of the receiving port */
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), <, 0);
    h_end(&h);
}

/*
 * Row 75. TRM 12.2.1.2.6.18: with no STAT_PORT_EN bit set a write to a
 * statistic is direct; the counters are 32 bits and roll over from
 * FFFFFFFFh to 0; with a bit set a write decrements, not below 0.
 */
static void test_stats_rollover(void)
{
    H h;

    host_up(&h, 0);
    cwr(&h, NU_STAT_PORT_EN, 0);
    cwr(&h, STATS(1) + ST_RXGOOD, 0xffffffff);
    g_assert_cmphex(pstat(&h, 1, ST_RXGOOD), ==, 0xffffffff);
    cwr(&h, NU_STAT_PORT_EN, 0x3);
    wire_send(&h, bcast, 0x21);
    g_assert_true(host_gets(&h, 0x21));
    g_assert_cmphex(pstat(&h, 1, ST_RXGOOD), ==, 0);
    wire_send(&h, bcast, 0x22);
    g_assert_cmphex(pstat(&h, 1, ST_RXGOOD), ==, 1);
    cwr(&h, STATS(1) + ST_RXGOOD, 5);           /* decrement, floor 0 */
    g_assert_cmphex(pstat(&h, 1, ST_RXGOOD), ==, 0);
    h_end(&h);
}

/*
 * Row 2. TRM 12.2.1.1.1: an ALE of 64 entries and 8 classifier/policer
 * engines. Sheet 69 ALE_STATUS 140h (POLCNTDIV8 1, RAMDEPTH32); the last
 * table index 63 is written and read back; POLICETBLCTL POL_TBL_IDX
 * (bits 2:0) selects one of the 8 entries, each keeping its own
 * POLICECFG0.
 */
static void test_ale_size(void)
{
    H h;
    uint32_t w[3], r[3];
    uint8_t m[6];

    h_start(&h);
    g_assert_cmphex(crd(&h, ALE(0x004)), ==, 0x140);
    mac(m, 0x02, 0x63);
    ucast(w, m, 1, false, false, 0);
    ale_write(&h, 63, w);
    ale_read(&h, 63, r);
    g_assert_cmpmem(r, sizeof(r), w, sizeof(w));
    for (int i = 0; i < 8; i++) {
        /* PRI_MEN, PRI_VAL i, ONU_INDEX 10 + i */
        cwr(&h, ALE(ALE_POLICECFG0), (1u << 19) | (i << 16) | (10 + i));
        cwr(&h, ALE(ALE_POLICETBLCTL), POL_WRITE | i);
    }
    for (int i = 0; i < 8; i++) {
        cwr(&h, ALE(ALE_POLICETBLCTL), i);
        g_assert_cmphex(crd(&h, ALE(ALE_POLICECFG0)), ==,
                        (1u << 19) | (i << 16) | (10 + i));
    }
    h_end(&h);
}

/*
 * Row 16. TRM 12.2.1.2.6.1: the ALE gives each received frame its port
 * mask from the receive port, the destination and source addresses and
 * the VLAN; sheet 69 ALE_CONTROL ENABLE_ALE "0 - Drop all packets".
 * Unicast DA entry on port 0: to the host; on port 1 (the receive port):
 * nowhere (12.2.1.2.6.1.9.4 "but not the receiving port"); SA with a
 * BLOCK entry: dropped (12.2.1.2.6.1.12.1); multicast entry PORT_MASK
 * host / port 1 only; VLAN aware, VLAN entry members port 1 only / ports
 * 0-1 (12.2.1.2.6.1.12.2: broadcast to the member list).
 */
static void test_ale_enable(void)
{
    H h;
    uint32_t w[3];
    uint8_t da[6], f[68], sa[6];

    host_up(&h, 0);
    /* ALE disabled: nothing either way */
    cwr(&h, ALE(ALE_CONTROL), 0);
    wire_send(&h, bcast, 0x30);
    g_assert_false(host_gets(&h, 0x30));
    host_tx(&h, bcast, 0x31, 0);
    g_assert_false(wire_gets(&h, 0x31));
    cwr(&h, ALE(ALE_CONTROL), ALE_ENABLE);
    wire_send(&h, bcast, 0x32);
    g_assert_true(host_gets(&h, 0x32));
    host_tx(&h, bcast, 0x33, 0);
    g_assert_true(wire_gets(&h, 0x33));

    /* destination: unicast entries */
    mac(da, 0x02, 0xa0);
    ucast(w, da, 0, false, false, 0);
    ale_write(&h, 1, w);
    wire_send(&h, da, 0x34);
    g_assert_true(host_gets(&h, 0x34));
    mac(da, 0x02, 0xa1);
    ucast(w, da, 1, false, false, 0);
    ale_write(&h, 2, w);
    wire_send(&h, da, 0x35);
    g_assert_false(host_gets(&h, 0x35));
    /* source: BLOCK */
    mac(sa, 0x02, 0x36);
    ucast(w, sa, 1, true, false, 0);
    ale_write(&h, 3, w);
    wire_send(&h, bcast, 0x36);
    g_assert_false(host_gets(&h, 0x36));
    /* multicast entries */
    mac(da, 0x03, 0xa2);
    mcast(w, da, 0x1, false, 0);
    ale_write(&h, 4, w);
    wire_send(&h, da, 0x37);
    g_assert_true(host_gets(&h, 0x37));
    mcast(w, da, 0x2, false, 0);
    ale_write(&h, 4, w);
    wire_send(&h, da, 0x38);
    g_assert_false(host_gets(&h, 0x38));

    /* VLAN: members port 1 only, then ports 0 and 1 */
    cwr(&h, ALE(ALE_CONTROL), ALE_ENABLE | ALE_VLAN_AWARE);
    vlan(w, 100, 0x2);
    ale_write(&h, 5, w);
    mac(sa, 0x02, 0x39);
    frame(f, bcast, sa, 100, sizeof(f));
    sock_send(&h, f, sizeof(f));
    g_assert_false(host_gets(&h, 0x39));
    vlan(w, 100, 0x3);
    ale_write(&h, 5, w);
    mac(sa, 0x02, 0x3a);
    frame(f, bcast, sa, 100, sizeof(f));
    sock_send(&h, f, sizeof(f));
    g_assert_true(host_gets(&h, 0x3a));
    h_end(&h);
}

/*
 * Row 18. TRM 12.2.1.2.6.1.2: with ENABLE_BYPASS every frame received
 * on port 1 goes to the host only (an unknown unicast without
 * EN_HOST_UNI_FLOOD, a destination with a BLOCK entry: bypass is the
 * first test of 12.2.1.2.6.1.12.1, before the port state); "the ALE
 * processes host port transmit packets the same as in normal mode": a
 * switched host broadcast and a host unicast to an entry on port 1 leave
 * port 1.
 */
static void test_bypass(void)
{
    H h;
    uint32_t w[3];
    uint8_t da[6];

    host_up(&h, ALE_BYPASS);
    mac(da, 0x02, 0xb0);                    /* unknown unicast */
    wire_send(&h, da, 0x40);
    g_assert_true(host_gets(&h, 0x40));
    mac(da, 0x02, 0xb1);
    ucast(w, da, 0, true, false, 0);         /* BLOCK */
    ale_write(&h, 1, w);
    wire_send(&h, da, 0x41);
    g_assert_true(host_gets(&h, 0x41));
    cwr(&h, ALE(ALE_PORTCTL(1)), PS_DISABLED);
    wire_send(&h, bcast, 0x42);
    g_assert_true(host_gets(&h, 0x42));
    cwr(&h, ALE(ALE_PORTCTL(1)), PS_FORWARD);

    host_tx(&h, bcast, 0x43, 0);
    g_assert_true(wire_gets(&h, 0x43));
    mac(da, 0x02, 0xb2);
    ucast(w, da, 1, false, false, 0);
    ale_write(&h, 2, w);
    host_tx(&h, da, 0x44, 0);
    g_assert_true(wire_gets(&h, 0x44));
    h_end(&h);
}

/*
 * Row 21. TRM 12.2.1.2.6.1.6.1: the 2-port switch's host in "port mode"
 * does not see unknown unicast; with ALE_CONTROL[8] EN_HOST_UNI_FLOOD
 * ("bridge mode") unknown unicast floods to the host. Known unicast to
 * the host and broadcast reach it in both.
 */
static void test_host_uni_flood(void)
{
    H h;
    uint32_t w[3];
    uint8_t da[6], me[6];

    host_up(&h, 0);
    mac(me, 0x02, 0xc0);
    ucast(w, me, 0, false, false, 0);
    ale_write(&h, 1, w);
    mac(da, 0x02, 0xc1);                    /* not in the table */
    wire_send(&h, da, 0x50);
    g_assert_false(host_gets(&h, 0x50));
    wire_send(&h, me, 0x51);
    g_assert_true(host_gets(&h, 0x51));
    wire_send(&h, bcast, 0x52);
    g_assert_true(host_gets(&h, 0x52));
    cwr(&h, ALE(ALE_CONTROL), ALE_ENABLE | ALE_EN_HOST_UNI_FLOOD);
    wire_send(&h, da, 0x53);
    g_assert_true(host_gets(&h, 0x53));
    wire_send(&h, me, 0x54);
    g_assert_true(host_gets(&h, 0x54));
    h_end(&h);
}

/*
 * Rows 33, 26 (MCAST_FWD_STATE). TRM 12.2.1.2.6.1.12 and .12.1: port 1
 * Disabled (the reset state) discards and learns nothing; Blocked
 * forwards nothing and learns nothing; Learning learns and forwards
 * nothing; Forwarding does both. The transmit port (the host) must be
 * Forwarding. Forward state tests: a unicast entry with BLOCK and
 * SECURE (supervisory) is forwarded from a Blocked or Learning port;
 * multicast MCAST_FWD_STATE 01 from Blocked/Learning/Forwarding, 10 from
 * Learning/Forwarding, 00 and 11 from Forwarding only (Table 12-117).
 */
static void test_port_states(void)
{
    H h;
    uint32_t w[3];
    uint8_t sa[6], m[6], su[6];
    uint8_t lo = 0x60;

    h_start(&h);
    /* reset state of both ports: Disabled */
    g_assert_cmphex(crd(&h, ALE(ALE_PORTCTL(0))) & 3, ==, PS_DISABLED);
    g_assert_cmphex(crd(&h, ALE(ALE_PORTCTL(1))) & 3, ==, PS_DISABLED);
    h_end(&h);

    host_up(&h, 0);
    for (unsigned st = PS_DISABLED; st <= PS_FORWARD; st++, lo++) {
        cwr(&h, ALE(ALE_PORTCTL(1)), st);
        wire_send(&h, bcast, lo);
        g_assert_cmpint(host_gets(&h, lo), ==, st == PS_FORWARD);
        mac(sa, 0x02, lo);
        g_assert_cmpint(ale_find(&h, sa, w) >= 0, ==, st >= PS_LEARNING);
    }
    /* host port not Forwarding: nothing reaches it */
    cwr(&h, ALE(ALE_PORTCTL(0)), PS_BLOCKED);
    wire_send(&h, bcast, 0x68);
    g_assert_false(host_gets(&h, 0x68));
    cwr(&h, ALE(ALE_PORTCTL(0)), PS_FORWARD);

    /* unicast forward state test: supervisory entry to the host */
    mac(su, 0x02, 0xd0);
    ucast(w, su, 0, true, true, 0);
    ale_write(&h, 40, w);
    for (unsigned st = PS_BLOCKED; st <= PS_LEARNING; st++) {
        cwr(&h, ALE(ALE_PORTCTL(1)), st);
        wire_send(&h, su, 0x69 + st);
        g_assert_true(host_gets(&h, 0x69 + st));
    }
    /* multicast forward state test, entry to the host */
    mac(m, 0x03, 0xd1);
    for (unsigned fwd = 0; fwd < 4; fwd++) {
        mcast(w, m, 0x1, false, fwd);
        ale_write(&h, 41, w);
        for (unsigned st = PS_BLOCKED; st <= PS_FORWARD; st++) {
            uint8_t s = 0x70 + 4 * fwd + st;
            bool want = st == PS_FORWARD || (fwd == 1) ||
                        (fwd == 2 && st == PS_LEARNING);

            cwr(&h, ALE(ALE_PORTCTL(1)), st);
            wire_send(&h, m, s);
            g_assert_cmpint(host_gets(&h, s), ==, want);
        }
    }
    h_end(&h);
}

/*
 * Row 25. TRM 12.2.1.2.6.1.9 Table 12-115: a learned source address is
 * an address entry (type 01) with UNICAST_TYPE 11 (ageable, touched),
 * BLOCK 0, SECURE 0, PORT_NUMBER the receive port; a second frame makes
 * no second entry; a multicast source has its group bit (40) cleared
 * before processing (learned as the unicast address; ALE_CTRL2
 * NODROP_SRCMCST so it is not dropped as a security violation,
 * 12.2.1.2.6.1.5); DA equal to SA: learned and dropped (ALE_DA_EQ_SA_DROP,
 * 12.2.1.2.6.1.4).
 */
static void test_learn(void)
{
    H h;
    uint32_t w[3];
    uint8_t sa[6], f[64];
    int idx, n = 0;

    host_up(&h, 0);
    wire_send(&h, bcast, 0x80);
    g_assert_true(host_gets(&h, 0x80));
    wire_send(&h, bcast, 0x80);
    g_assert_true(host_gets(&h, 0x80));
    mac(sa, 0x02, 0x80);
    idx = ale_find(&h, sa, w);
    g_assert_cmpint(idx, >=, 0);
    g_assert_cmphex(w[1] >> 28, ==, 0xd);       /* type 01, UNICAST 11 */
    g_assert_cmphex(w[2], ==, 1u << 2);         /* port 1, no BLOCK/SECURE */
    for (int i = 0; i < 64; i++) {
        uint32_t r[3];

        ale_read(&h, i, r);
        n += r[0] == w[0] && r[1] == w[1];
    }
    g_assert_cmpint(n, ==, 1);

    cwr(&h, ALE(ALE_CTRL2), CTRL2_NODROP_SRCMCST);
    mac(sa, 0x03, 0x81);
    frame(f, bcast, sa, -1, sizeof(f));
    sock_send(&h, f, sizeof(f));
    g_assert_true(host_gets(&h, 0x81));
    mac(sa, 0x02, 0x81);
    idx = ale_find(&h, sa, w);
    g_assert_cmpint(idx, >=, 0);
    g_assert_cmphex(w[2], ==, 1u << 2);

    mac(sa, 0x02, 0x82);
    frame(f, sa, sa, -1, sizeof(f));
    sock_send(&h, f, sizeof(f));
    g_assert_false(host_gets(&h, 0x82));
    g_assert_cmpuint(pstat(&h, 1, ST_DA_EQ_SA_DROP), ==, 1);
    g_assert_cmpint(ale_find(&h, sa, w), >=, 0);

    /*
     * VLAN aware (12.2.1.2.6.1.12.4.1, LEARN_NO_VLANID clear): the source
     * is learned with its VLAN, a VLAN address entry (type 11, Table
     * 12-121) holding VLAN_ID 59:48.
     */
    cwr(&h, ALE(ALE_CONTROL), ALE_ENABLE | ALE_VLAN_AWARE);
    vlan(w, 7, 0x3);
    ale_write(&h, 60, w);
    mac(sa, 0x02, 0x83);
    frame(f, bcast, sa, 7, sizeof(f));
    sock_send(&h, f, sizeof(f));
    g_assert_true(host_gets(&h, 0x83));
    n = 0;
    for (int i = 0; i < 64; i++) {
        uint32_t r[3];

        ale_read(&h, i, r);
        if (((r[1] >> 28) & 3) == 3 && r[0] == ldl_be_p(sa + 2) &&
            (r[1] & 0xffff) == lduw_be_p(sa)) {
            g_assert_cmphex((r[1] >> 16) & 0xfff, ==, 7);
            g_assert_cmphex(r[1] >> 30, ==, 3);     /* ageable, touched */
            g_assert_cmphex(r[2], ==, 1u << 2);     /* port 1 */
            n++;
        }
    }
    g_assert_cmpint(n, ==, 1);
    h_end(&h);
}

/*
 * Row 27. TRM 12.2.1.2.6.1.9.4 Table 12-119: PORT_NUMBER is the one port
 * a unicast DA goes to, never the receive port; BLOCK drops a frame with
 * the address as source or destination (ALE_BLOCK_DROP); SECURE drops a
 * source from another port than PORT_NUMBER (ALE_SECURE_DROP);
 * UNICAST_TYPE with AGE_OUT_NOW (sheet 69 ALE_CONTROL: it frees every
 * entry that can age and whose touch bit is clear): 01 freed; 11
 * (touched), 00 (static) and 10 (OUI, which never ages) stay entries.
 */
static void test_unicast_entry(void)
{
    H h;
    uint32_t w[3];
    uint8_t a[6];

    host_up(&h, 0);
    mac(a, 0x02, 0xe0);
    ucast(w, a, 1, false, false, 0);
    ale_write(&h, 1, w);
    host_tx(&h, a, 0x90, 0);
    g_assert_true(wire_gets(&h, 0x90));
    wire_send(&h, a, 0x91);                     /* to its own port */
    g_assert_false(host_gets(&h, 0x91));

    mac(a, 0x02, 0xe1);                         /* BLOCK as destination */
    ucast(w, a, 0, true, false, 0);
    ale_write(&h, 2, w);
    wire_send(&h, a, 0x92);
    g_assert_false(host_gets(&h, 0x92));
    mac(a, 0x02, 0x93);                         /* BLOCK as source */
    ucast(w, a, 1, true, false, 0);
    ale_write(&h, 3, w);
    wire_send(&h, bcast, 0x93);
    g_assert_false(host_gets(&h, 0x93));
    g_assert_cmpuint(pstat(&h, 1, ST_BLOCK_DROP), ==, 2);

    mac(a, 0x02, 0x94);                         /* SECURE on port 0 */
    ucast(w, a, 0, false, true, 0);
    ale_write(&h, 4, w);
    wire_send(&h, bcast, 0x94);
    g_assert_false(host_gets(&h, 0x94));
    g_assert_cmpuint(pstat(&h, 1, ST_SECURE_DROP), ==, 1);
    mac(a, 0x02, 0x95);                         /* SECURE on port 1 */
    ucast(w, a, 1, false, true, 0);
    ale_write(&h, 5, w);
    wire_send(&h, bcast, 0x95);
    g_assert_true(host_gets(&h, 0x95));

    /* UNICAST_TYPE and AGE_OUT_NOW */
    for (unsigned t = 0; t < 4; t++) {
        mac(a, 0x02, 0xf0 + t);
        if (t == 2) {
            oui(w, a);                  /* reserved bits 23:0 zero */
        } else {
            ucast(w, a, 1, false, false, t);
        }
        ale_write(&h, 10 + t, w);
    }
    cwr(&h, ALE(ALE_CONTROL), ALE_ENABLE | ALE_AGE_OUT_NOW);
    for (int i = 0; i < 100 && (crd(&h, ALE(ALE_CONTROL)) & ALE_AGE_OUT_NOW);
         i++) {
        run(&h, 1);
    }
    g_assert_cmphex(crd(&h, ALE(ALE_CONTROL)) & ALE_AGE_OUT_NOW, ==, 0);
    ale_read(&h, 10, w);
    g_assert_cmphex((w[1] >> 28) & 0xf, ==, 0x1);   /* static kept */
    ale_read(&h, 11, w);
    g_assert_cmphex((w[1] >> 28) & 3, ==, 0);       /* untouched freed */
    ale_read(&h, 12, w);
    g_assert_cmphex((w[1] >> 28) & 0xf, ==, 0x9);   /* OUI kept */
    ale_read(&h, 13, w);
    g_assert_cmphex((w[1] >> 28) & 3, ==, 1);       /* touched kept */
    h_end(&h);
}

/*
 * Row 26. TRM 12.2.1.2.6.1.9.2 Table 12-117: PORT_MASK (2 bits) is where
 * a matching multicast goes, never the receive port: port 1 only from
 * port 1 goes nowhere, from the host (switched) out of port 1; SUPER
 * makes it supervisory: with ENABLE_AUTH_MODE (sheet 69 ALE_CONTROL) a
 * frame from an unknown source is dropped unless its destination is a
 * multicast entry with SUPER set.
 */
static void test_multicast_entry(void)
{
    H h;
    uint32_t w[3];
    uint8_t m[6];

    host_up(&h, 0);
    mac(m, 0x03, 0xe8);
    mcast(w, m, 0x2, false, 0);
    ale_write(&h, 1, w);
    wire_send(&h, m, 0xa0);
    g_assert_false(host_gets(&h, 0xa0));
    host_tx(&h, m, 0xa1, 0);
    g_assert_true(wire_gets(&h, 0xa1));
    mcast(w, m, 0x3, false, 0);
    ale_write(&h, 1, w);
    wire_send(&h, m, 0xa2);
    g_assert_true(host_gets(&h, 0xa2));

    cwr(&h, ALE(ALE_CONTROL), ALE_ENABLE | ALE_AUTH_MODE);
    mcast(w, m, 0x1, false, 0);
    ale_write(&h, 1, w);
    wire_send(&h, m, 0xa3);
    g_assert_false(host_gets(&h, 0xa3));
    mcast(w, m, 0x1, true, 0);
    ale_write(&h, 1, w);
    wire_send(&h, m, 0xa4);
    g_assert_true(host_gets(&h, 0xa4));
    h_end(&h);
}

/*
 * Rows 19, 28. TRM 12.2.1.2.6.1.3 and the egress process 12.2.1.2.6.1.12.3:
 * with ENABLE_OUI_DENY a source whose OUI (upper 24 bits, Table 12-120)
 * has no OUI entry is not given to the host, unless the destination is a
 * multicast entry with SUPER or a unicast entry with BLOCK and SECURE;
 * with it clear a source whose OUI has an entry is not given to the host,
 * with the same exceptions (12.2.1.2.6.1.8: supervisory packets, SUPER or
 * BLOCK and SECURE, "are not dropped due to ... OUI").
 */
static void test_oui(void)
{
    H h;
    uint32_t w[3];
    uint8_t m[6], u[6], o[6], f[64];

    host_up(&h, ALE_OUI_DENY);
    mac(m, 0x03, 0xe9);
    mcast(w, m, 0x1, true, 0);
    ale_write(&h, 1, w);
    mac(u, 0x02, 0xea);
    ucast(w, u, 0, true, true, 0);
    ale_write(&h, 2, w);
    /* no OUI entry yet: SA 02:11:22 denied */
    wire_send(&h, bcast, 0xb0);
    g_assert_false(host_gets(&h, 0xb0));
    wire_send(&h, m, 0xb1);
    g_assert_true(host_gets(&h, 0xb1));
    wire_send(&h, u, 0xb2);
    g_assert_true(host_gets(&h, 0xb2));
    mac(o, 0x02, 0);
    oui(w, o);
    ale_write(&h, 3, w);
    wire_send(&h, bcast, 0xb3);
    g_assert_true(host_gets(&h, 0xb3));
    /* a source of another OUI (06:11:22) is still denied */
    mac(o, 0x06, 0xb4);
    frame(f, bcast, o, -1, sizeof(f));
    sock_send(&h, f, sizeof(f));
    g_assert_false(host_gets(&h, 0xb4));

    /* accept mode: the OUI entry's sources dropped */
    cwr(&h, ALE(ALE_CONTROL), ALE_ENABLE);
    wire_send(&h, bcast, 0xb5);
    g_assert_false(host_gets(&h, 0xb5));
    wire_send(&h, m, 0xb6);
    g_assert_true(host_gets(&h, 0xb6));
    wire_send(&h, u, 0xb7);
    g_assert_true(host_gets(&h, 0xb7));
    sock_send(&h, f, sizeof(f));                /* OUI 06:11:22 */
    g_assert_true(host_gets(&h, 0xb4));
    h_end(&h);
}

/*
 * Row 22. TRM 12.2.1.2.6.1.7.2 and sheet 69 ALE_OAM_LB_CTRL: a
 * Forwarding port in OAM loopback echoes what it receives back out of
 * itself with source and destination swapped (egress op FFh), unless the
 * frame is supervisory or its DA equals its SA; it sends nothing from
 * other ports (a host broadcast); loop-backed sources are not learned.
 */
static void test_oam_loopback(void)
{
    H h;
    uint32_t w[3];
    uint8_t da[6], sa[6], m[6], f[64], b[RXBUFLEN];
    int n;

    host_up(&h, 0);
    cwr(&h, ALE(ALE_OAM_LB_CTRL), 0x2);
    mac(da, 0x02, 0xc8);
    mac(sa, 0x02, 0xc9);
    frame(f, da, sa, -1, sizeof(f));
    sock_send(&h, f, sizeof(f));
    n = sock_recv(&h, b, sizeof(b));
    g_assert_cmpint(n, ==, sizeof(f));
    g_assert_cmpmem(b, 6, sa, 6);
    g_assert_cmpmem(b + 6, 6, da, 6);
    g_assert_cmpmem(b + 12, n - 12, f + 12, sizeof(f) - 12);
    g_assert_cmpint(ale_find(&h, sa, w), <, 0);
    g_assert_false(host_gets(&h, 0xc9));
    /* the host's traffic does not leave a loop-back port */
    host_tx(&h, bcast, 0xca, 0);
    g_assert_false(wire_gets(&h, 0xca));
    /* a supervisory frame is not echoed but handled as usual */
    mac(m, 0x03, 0xcb);
    mcast(w, m, 0x1, true, 0);
    ale_write(&h, 1, w);
    wire_send(&h, m, 0xcc);
    g_assert_false(wire_gets(&h, 0xcc));
    g_assert_true(host_gets(&h, 0xcc));
    /* loopback off: normal again */
    cwr(&h, ALE(ALE_OAM_LB_CTRL), 0);
    host_tx(&h, bcast, 0xcd, 0);
    g_assert_true(wire_gets(&h, 0xcd));
    h_end(&h);
}

/*
 * Rows 10, 74. TRM 12.2.1.2.4: SOFT_IDLE stops packet transfer between
 * the FIFOs (a frame from port 1 does not reach the host while set);
 * clearing it resumes. 12.2.1.2.6.17: MAC_CONTROL CMD_IDLE stops the MAC
 * at a frame boundary (MAC_STATUS IDLE); frames received after it are
 * ignored and not counted in the statistics.
 */
static void test_idle(void)
{
    H h;
    uint32_t rx;

    host_up(&h, 0);
    cwr(&h, NU_SOFT_IDLE, 1);
    wire_send(&h, bcast, 0xd8);
    g_assert_false(host_gets(&h, 0xd8));
    cwr(&h, NU_SOFT_IDLE, 0);
    run(&h, 10);
    wire_send(&h, bcast, 0xd9);
    g_assert_true(host_gets(&h, 0xd9));

    rx = pstat(&h, 1, ST_RXGOOD);
    cwr(&h, P1_MAC_CONTROL, MAC_UP | MAC_CMD_IDLE);
    run(&h, 1);
    g_assert_cmphex(crd(&h, P1_MAC_STATUS) & MACSTS_IDLE, ==, MACSTS_IDLE);
    wire_send(&h, bcast, 0xda);
    g_assert_false(host_gets(&h, 0xda));
    g_assert_cmpuint(pstat(&h, 1, ST_RXGOOD), ==, rx);
    /*
     * Sheet 69 gives MAC_STATUS IDLE reset 1h and no rule for leaving
     * it: only the frames are checked after CMD_IDLE is cleared.
     */
    cwr(&h, P1_MAC_CONTROL, MAC_UP);
    run(&h, 1);
    wire_send(&h, bcast, 0xdb);
    {
        /* the frame of the idle time was ignored, not held */
        uint8_t b[RXBUFLEN];

        g_assert_cmpint(host_recv(&h, b, sizeof(b), NULL), >=, 14);
        g_assert_cmphex(b[11], ==, 0xdb);
    }
    h_end(&h);
}

/*
 * Row 87. TRM 12.2.1.2.7.8: "There are 32 locations in the event FIFO"
 * with no overrun indication: 40 pushes leave 32 events to pop, in push
 * order (time stamps rising). 12.2.1.2.7.4: the time stamp value is 0
 * while CPTS_EN is 0 and counts CPTS_RFT_CLK edges from the enable on, so
 * a push in the instant of the enable would carry 0: the clock is stepped
 * before the first push (the qtest clock only moves when stepped).
 */
static void test_cpts_fifo(void)
{
    H h;
    unsigned n = 0;
    uint32_t last = 0;

    h_start(&h);
    cwr(&h, CPTS(CPTS_CONTROL), CPTS_EN);
    qtest_clock_step(h.qts, 10000);
    for (int i = 0; i < 40; i++) {
        cwr(&h, CPTS(CPTS_TS_PUSH), 1);
        qtest_clock_step(h.qts, 10000);
    }
    while (n < 100 && (crd(&h, CPTS(CPTS_INTSTAT_RAW)) & 1)) {
        uint32_t t = crd(&h, CPTS(CPTS_EVENT_0));

        g_assert_cmphex((crd(&h, CPTS(CPTS_EVENT_1)) >> 20) & 0xf, ==, 0);
        g_assert_cmpuint(t, >, last);
        last = t;
        cwr(&h, CPTS(CPTS_EVENT_POP), 1);
        n++;
    }
    g_assert_cmpuint(n, ==, 32);
    h_end(&h);
}

/*
 * Row 14. TRM 12.2.1.2.5.5: in state change mode (MDIO_POLL bit 30)
 * LINKINT[0] is set on any ALIVE or LINK change; LINKINT[1] and
 * USER_PHY_SEL are unused. The link change: QMP set_link on port 1's
 * backend (the PHY then reports no link, IEEE 802.3 22.2.4.2).
 */
static void test_mdio_state_change(void)
{
    H h;
    int phy = -1;

    h_start(&h);
    cwr(&h, MDIO(MDIO_CONTROL), MDIO_ENABLE | 0xff);
    for (int p = 0; p < 32 && phy < 0; p++) {
        cwr(&h, MDIO(MDIO_USER_ACCESS0), UA_GO | (1u << 21) | (p << 16));
        for (int i = 0; i < 100 && (crd(&h, MDIO(MDIO_USER_ACCESS0)) & UA_GO);
             i++) {
            qtest_clock_step(h.qts, 10000);
        }
        if (crd(&h, MDIO(MDIO_USER_ACCESS0)) & UA_ACK) {
            phy = p;
        }
    }
    g_assert_cmpint(phy, >=, 0);
    run(&h, 500);
    g_assert_cmphex(crd(&h, MDIO(MDIO_LINK)) & (1u << phy), ==, 1u << phy);
    cwr(&h, MDIO(MDIO_POLL), crd(&h, MDIO(MDIO_POLL)) | POLL_STATECHANGEMODE);
    cwr(&h, MDIO(MDIO_LINK_INT_MASK_SET), 3);
    run(&h, 500);
    cwr(&h, MDIO(MDIO_LINK_INT_RAW), 3);
    g_assert_cmphex(crd(&h, MDIO(MDIO_LINK_INT_RAW)) & 3, ==, 0);
    qtest_qmp_assert_success(h.qts, "{'execute':'set_link', 'arguments':"
                             "{'name':'nic0', 'up':false}}");
    run(&h, 500);
    g_assert_cmphex(crd(&h, MDIO(MDIO_LINK)) & (1u << phy), ==, 0);
    g_assert_cmphex(crd(&h, MDIO(MDIO_LINK_INT_RAW)) & 3, ==, 1);
    cwr(&h, MDIO(MDIO_LINK_INT_RAW), 1);
    qtest_qmp_assert_success(h.qts, "{'execute':'set_link', 'arguments':"
                             "{'name':'nic0', 'up':true}}");
    run(&h, 500);
    g_assert_cmphex(crd(&h, MDIO(MDIO_LINK_INT_RAW)) & 3, ==, 1);
    h_end(&h);
}

/* IEEE 802.3 CRC-32 of @len bytes (reflected, polynomial EDB88320h). */
static uint32_t eth_crc(const uint8_t *d, size_t len)
{
    uint32_t c = 0xffffffff;

    for (size_t i = 0; i < len; i++) {
        c ^= d[i];
        for (int k = 0; k < 8; k++) {
            c = (c >> 1) ^ (0xedb88320 & -(c & 1));
        }
    }
    return ~c;
}

/*
 * Row 42. TRM 12.2.1.2.6.4 and .4.5: with CPSW_CONTROL P0_TX_CRC_REMOVE
 * set the frames given to the host carry no CRC; with it clear they carry
 * one, an Ethernet CRC with MAC_CONTROL CRC_TYPE 0 (the reset).
 */
static void test_crc_remove(void)
{
    H h;
    uint8_t f[64], b[RXBUFLEN], sa[6];
    uint32_t fcs;
    int n;

    host_up(&h, 0);
    mac(sa, 0x02, 0xe4);
    frame(f, bcast, sa, -1, sizeof(f));
    sock_send(&h, f, sizeof(f));
    n = host_recv(&h, b, sizeof(b), NULL);
    g_assert_cmpint(n, ==, sizeof(f));
    g_assert_cmpmem(b, n, f, sizeof(f));
    cwr(&h, NU_CONTROL, NU_CTL_P0_ENABLE | NU_CTL_P0_RX_PAD);
    f[63] ^= 0xff;
    sock_send(&h, f, sizeof(f));
    n = host_recv(&h, b, sizeof(b), NULL);
    g_assert_cmpint(n, ==, sizeof(f) + 4);
    g_assert_cmpmem(b, sizeof(f), f, sizeof(f));
    fcs = eth_crc(f, sizeof(f));
    g_assert_cmphex(ldl_le_p(b + sizeof(f)), ==, fcs);
    h_end(&h);
}

/*
 * Row 95. TRM 12.2.1.2.7.14: a compare event (type 6) also in 64-bit
 * mode (CPTS_CONTROL MODE), when the 64-bit time stamp reaches
 * TS_COMP_HIGH_VAL:TS_COMP_VAL, the LENGTH written after the value; its
 * EVENT_3 holds the upper word.
 */
static void test_cpts_compare64(void)
{
    H h;
    bool seen = false;

    h_start(&h);
    cwr(&h, CPTS(CPTS_CONTROL), CPTS_EN | (1u << 5));
    cwr(&h, CPTS(0x44), 0x3);                   /* TS_LOAD_HIGH_VAL */
    cwr(&h, CPTS(0x10), 0x1000);                /* TS_LOAD_VAL */
    cwr(&h, CPTS(0x14), 1);                     /* TS_LOAD_EN */
    cwr(&h, CPTS(0x1C), 0);                     /* TS_COMP_LENGTH */
    cwr(&h, CPTS(0x48), 0x3);                   /* TS_COMP_HIGH_VAL */
    cwr(&h, CPTS(0x18), 0x2000);                /* TS_COMP_VAL */
    cwr(&h, CPTS(0x1C), 10);
    run(&h, 10);
    while (crd(&h, CPTS(CPTS_INTSTAT_RAW)) & 1) {
        if (((crd(&h, CPTS(CPTS_EVENT_1)) >> 20) & 0xf) == 6) {
            g_assert_cmphex(crd(&h, CPTS(CPTS_EVENT_0)), ==, 0x2000);
            g_assert_cmphex(crd(&h, CPTS(0x40)), ==, 0x3);  /* EVENT_3 */
            seen = true;
        }
        cwr(&h, CPTS(CPTS_EVENT_POP), 1);
    }
    g_assert_true(seen);
    h_end(&h);
}

/*
 * Rows 31, 39, 40, 98. TRM 12.2.1.2.6.2: the received packet priority is
 * the VLAN tag's PCP, else (no DSCP enable) the port priority PORT_PRI of
 * Pn_PORT_VLAN; RX_PRI_MAP of the receive port gives the header priority,
 * P0 TX_PRI_MAP the switch priority (resets 76543210h, sheet 69).
 * 12.2.1.2.8.1: without thread mapping the host flow is (from port - 1)
 * x 8 + switch priority plus P0_FLOW_ID_OFFSET; on the 2-port this equals
 * the remapped priority of 12.2.1.2.6.1.10.1.1. With ALE THREADMAPDEF
 * DEFTHREAD_EN (bit 15) the flow is DEFTHREADVAL + offset.
 */
#define P1_PORT_VLAN    0x22014
#define P1_RX_PRI_MAP   0x22020
#define ALE_THREADMAPDEF 0x134

static int wire_flow(H *h, int vid, uint8_t sa_lo)
{
    uint8_t f[64], sa[6], b[RXBUFLEN];
    int n, flow = -1;

    mac(sa, 0x02, sa_lo);
    frame(f, bcast, sa, vid, sizeof(f));
    sock_send(h, f, sizeof(f));
    n = host_recv(h, b, sizeof(b), &flow);
    g_assert_cmpint(n, >=, 14);
    g_assert_cmphex(b[11], ==, sa_lo);
    return flow;
}

static void test_host_flow(void)
{
    H h;

    host_up(&h, 0);
    g_assert_cmphex(crd(&h, P1_RX_PRI_MAP), ==, 0x76543210);
    g_assert_cmpint(wire_flow(&h, -1, 0xe8), ==, FLOW0);
    g_assert_cmpint(wire_flow(&h, 3 << 13, 0xe9), ==, FLOW0 + 3);
    g_assert_cmpint(wire_flow(&h, 7 << 13, 0xea), ==, FLOW0 + 7);
    cwr(&h, P1_PORT_VLAN, 6 << 13);              /* PORT_PRI 6 */
    g_assert_cmpint(wire_flow(&h, -1, 0xeb), ==, FLOW0 + 6);
    g_assert_cmpint(wire_flow(&h, 2 << 13, 0xec), ==, FLOW0 + 2);
    cwr(&h, P1_RX_PRI_MAP, 0x01234567);         /* priority p -> 7 - p */
    g_assert_cmpint(wire_flow(&h, 3 << 13, 0xed), ==, FLOW0 + 4);
    g_assert_cmpint(wire_flow(&h, -1, 0xee), ==, FLOW0 + 1);
    cwr(&h, ALE(ALE_THREADMAPDEF), (1u << 15) | 5);
    g_assert_cmpint(wire_flow(&h, 3 << 13, 0xef), ==, FLOW0 + 5);
    cwr(&h, ALE(ALE_THREADMAPDEF), 5);           /* DEFTHREAD_EN clear */
    g_assert_cmpint(wire_flow(&h, 3 << 13, 0xf0), ==, FLOW0 + 4);
    h_end(&h);
}

/*
 * Rows 76, 81. TRM 12.2.1.2.6.18.1 and .18.9: RXOCTETS / TXOCTETS count
 * the frame's bytes with the CRC (a 60-byte frame from QEMU's backend is
 * 64 on the wire); the size buckets (64, 65-127, 128-255, 256-511,
 * 512-1023, 1024 and up; 3A068h-3A07Ch) and NETOCTETS are shared by the
 * port's received and sent frames.
 */
#define ST_RXOCTETS     0x030
#define ST_TXOCTETS     0x064
#define ST_OCT(b)       (0x068 + 4 * (b))
#define ST_NETOCTETS    0x080

static void test_size_buckets(void)
{
    H h;
    uint8_t f[300], sa[6], b[RXBUFLEN];

    host_up(&h, 0);
    mac(sa, 0x02, 0xf8);
    frame(f, bcast, sa, -1, 60);
    sock_send(&h, f, 60);
    g_assert_true(host_gets(&h, 0xf8));
    g_assert_cmpuint(pstat(&h, 1, ST_OCT(0)), ==, 1);
    g_assert_cmpuint(pstat(&h, 1, ST_RXOCTETS), ==, 64);
    g_assert_cmpuint(pstat(&h, 1, ST_NETOCTETS), ==, 64);

    mac(sa, 0x02, 0xf9);
    frame(f, bcast, sa, -1, 100);
    host_send(&h, f, 100, 1);
    g_assert_cmpint(sock_recv(&h, b, sizeof(b)), ==, 100);
    g_assert_cmpuint(pstat(&h, 1, ST_OCT(1)), ==, 1);
    g_assert_cmpuint(pstat(&h, 1, ST_TXOCTETS), ==, 104);
    g_assert_cmpuint(pstat(&h, 1, ST_NETOCTETS), ==, 64 + 104);

    mac(sa, 0x02, 0xfa);
    frame(f, bcast, sa, -1, 300);
    sock_send(&h, f, 300);
    g_assert_true(host_gets(&h, 0xfa));
    g_assert_cmpuint(pstat(&h, 1, ST_OCT(3)), ==, 1);
    g_assert_cmpuint(pstat(&h, 1, ST_OCT(0)), ==, 1);
    g_assert_cmpuint(pstat(&h, 1, ST_OCT(2)), ==, 0);
    g_assert_cmpuint(pstat(&h, 1, ST_RXOCTETS), ==, 64 + 304);
    h_end(&h);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    /* every failing check is reported, not only the first */
    g_test_set_nonfatal_assertions();
    qtest_add_func("/j784s4-cpsw2g/two-port", test_two_port);
    qtest_add_func("/j784s4-cpsw2g/stats-rollover", test_stats_rollover);
    qtest_add_func("/j784s4-cpsw2g/ale-size", test_ale_size);
    qtest_add_func("/j784s4-cpsw2g/ale-enable", test_ale_enable);
    qtest_add_func("/j784s4-cpsw2g/bypass", test_bypass);
    qtest_add_func("/j784s4-cpsw2g/host-uni-flood", test_host_uni_flood);
    qtest_add_func("/j784s4-cpsw2g/port-states", test_port_states);
    qtest_add_func("/j784s4-cpsw2g/learn", test_learn);
    qtest_add_func("/j784s4-cpsw2g/unicast-entry", test_unicast_entry);
    qtest_add_func("/j784s4-cpsw2g/multicast-entry", test_multicast_entry);
    qtest_add_func("/j784s4-cpsw2g/oui", test_oui);
    qtest_add_func("/j784s4-cpsw2g/oam-loopback", test_oam_loopback);
    qtest_add_func("/j784s4-cpsw2g/idle", test_idle);
    qtest_add_func("/j784s4-cpsw2g/cpts-fifo", test_cpts_fifo);
    qtest_add_func("/j784s4-cpsw2g/mdio-state-change",
                   test_mdio_state_change);
    qtest_add_func("/j784s4-cpsw2g/crc-remove", test_crc_remove);
    qtest_add_func("/j784s4-cpsw2g/cpts-compare64", test_cpts_compare64);
    qtest_add_func("/j784s4-cpsw2g/host-flow", test_host_flow);
    qtest_add_func("/j784s4-cpsw2g/size-buckets", test_size_buckets);
    return g_test_run();
}
