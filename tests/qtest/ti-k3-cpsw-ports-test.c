/*
 * QTests for the TI K3 CPSW MAC port registers (ti-k3-cpsw), every port:
 * CPSW9G (main_cpsw0, 0x0c000000) ports 1-8 and the CPSW2G port of main
 * CPSW1 (0x0c200000) and MCU_CPSW0 (0x46000000)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Resets and offsets: TI's register workbook J784S4_Registers_Public_
 * 20250808.xlsx, sheet 69 (CPSW1, the CPSW2G layout) and sheet 70
 * (cpsw_9xuss_j7am0); behaviours: TRM SPRUJ52E 12.2.1/12.2.2 (the
 * sections are named at each test). Each test measures, on every MAC
 * port, the behaviour of the port registers the docs table
 * (docs/j784s4/blocks/cpsw/registers.md) marks partial: RX_MAXLEN, MAC_CONTROL,
 * MAC_SOFT_RESET, PORT_VLAN, RX_PRI_MAP, TX_PRI_MAP, CONTROL,
 * RX_DSCP_MAP, IET_CONTROL/STATUS/VERIFY, FIFO_STATUS, EST_CONTROL and
 * the time sync registers TS_CTL, TS_SEQ_LTYPE, TS_VLAN_LTYPE,
 * TS_CTL_LTYPE2, TS_CTL2.
 *
 * -nic order (hw/arm/ti-j784s4.c): MCU_CPSW0, main CPSW1, CPSW9G ports
 * 1-8. CPSW9G ports 1-4 have no PHY on the EVM: they get fixed links
 * (cpsw9g-portN-phy=none), whose link is the NIC's.
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include <poll.h>
#include <sys/ioctl.h>
#ifdef CONFIG_LINUX
#include <linux/sockios.h>
#endif
#include "libqtest.h"

#define MCU_CPSW            0x46000000ULL
#define MAIN_CPSW1          0x0c200000ULL
#define CPSW9G              0x0c000000ULL

#define SS_IDVER            0x00000
#define NU_CONTROL          0x20004
#define NU_CTL_IET_EN       (1u << 17)
#define NU_CTL_EST_EN       (1u << 18)
#define NU_STAT_PORT_EN     0x20014

/* port n's CPSW_NU ETH_MAC block (sheet 69 0x22000, sheet 70 + 0x1000 n) */
#define PN(n, off)          (0x22000 + 0x1000 * ((n) - 1) + (off))
#define PN_CONTROL          0x004
#define PN_PORT_VLAN        0x014
#define PN_TX_PRI_MAP       0x018
#define PN_RX_PRI_MAP       0x020
#define PN_RX_MAXLEN        0x024
#define PN_IET_CONTROL      0x040
#define PN_IET_STATUS       0x044
#define PN_IET_VERIFY       0x048
#define PN_FIFO_STATUS      0x050
#define PN_EST_CONTROL      0x060
#define PN_RX_DSCP_MAP(j)   (0x120 + 4 * (j))
#define PN_TS_CTL           0x310
#define PN_TS_SEQ_LTYPE     0x314
#define PN_TS_VLAN_LTYPE    0x318
#define PN_TS_CTL_LTYPE2    0x31c
#define PN_TS_CTL2          0x320
#define PN_MAC_CONTROL      0x330
#define PN_MAC_SOFT_RESET   0x338
#define PN_MAC_EMCONTROL    0x3a0
#define PN_PRI_CTL          0x01c
#define PN_SA_L             0x308
#define PN_SA_H             0x30c
#define PN_MAC_TX_PAUSETIMER 0x370
#define PN_MAC_TXN_PAUSETIMER(j) (0x380 + 4 * (j))
#define MAC_FLOW            (MAC_UP | 0x10)     /* + TX_FLOW_EN */
#define ST_RXPAUSE          0x0c
#define PN_MAC_TX_GAP       0x3a4

#define MAC_UP              0xa1    /* GMII_EN | GIG | FULLDUPLEX */
#define MAC_CMD_IDLE        (1u << 11)
#define EST_FETCH(n, j)     (0x32000 + 0x200 * ((n) - 1) + 4 * (j))
#define FIFO_EST_BUFACT     (1u << 18)

#define STATS(n)            (0x3a000 + 0x200 * (n))
#define ST_RXGOOD           0x00
#define ST_RXOVERSIZED      0x18
#define ST_ALE_DROP         0x28
#define ST_TX_PRI(k)        (0x180 + 4 * (k))

#define CPTS                0x3d000
#define CPTS_CONTROL        (CPTS + 0x04)
#define CPTS_INTSTAT_RAW    (CPTS + 0x20)
#define CPTS_EVENT_POP      (CPTS + 0x30)
#define CPTS_EVENT_1        (CPTS + 0x38)
#define CPTS_EVENT_2        (CPTS + 0x3c)
#define CPTS_TS_ADD_VAL     (CPTS + 0x4c)

#define ALE                 0x3e000
#define ALE_CONTROL         (ALE + 0x08)
#define ALE_TBLCTL          (ALE + 0x20)
#define ALE_TBLW2           (ALE + 0x34)
#define ALE_TBLW1           (ALE + 0x38)
#define ALE_TBLW0           (ALE + 0x3c)
#define ALE_PORTCTL(n)      (ALE + 0x40 + 4 * (n))
#define ALE_CTL_ENABLE      (1u << 31)
#define ALE_CTL_CLEAR       (1u << 30)
#define ALE_CTL_VLAN_AWARE  (1u << 2)
#define ALE_TBLCTL_WRITE    (1u << 31)
#define PORT_FWD            3
#define SW_VID              1

/* One CPSW under test: its base, its MAC ports and their -nic fds. */
typedef struct Rig {
    QTestState *qts;
    uint64_t b;
    unsigned ports;
    int fd[9];                  /* test side of port n's socket */
    uint32_t good[9];           /* RXGOOD expected on port n */
} Rig;

static uint32_t rd(Rig *r, uint32_t off)
{
    return qtest_readl(r->qts, r->b + off);
}

static void wr(Rig *r, uint32_t off, uint32_t v)
{
    qtest_writel(r->qts, r->b + off, v);
}

/*
 * Wait until the register at @off reads @val. What it waits for is a
 * frame through a -nic socket (the socket's read handler, the CPSW's
 * receive and its BH, all on QEMU's main loop), which runs in wall time
 * whenever QEMU's process gets the CPU: on a loaded host that may be
 * seconds, so the bound is a generous wall-time deadline, not a count
 * of polls. Virtual time is not stepped here: the frames need none, and
 * the callers read timers (MAC_TX_PAUSETIMER, the EST cycle) that must
 * not move while they wait.
 */
#define WAIT_REG_S          60

static void wait_reg(Rig *r, uint32_t off, uint32_t val)
{
    gint64 end = g_get_monotonic_time() + WAIT_REG_S * G_TIME_SPAN_SECOND;

    /* the counters only rise while waited for: one past @val fails now */
    while (rd(r, off) < val && g_get_monotonic_time() < end) {
        g_usleep(1000);
    }
    g_assert_cmphex(rd(r, off), ==, val);
}

/*
 * Start the machine with sockets on the CPSW under test: @which 0 MCU,
 * 1 main CPSW1, 9 CPSW9G (all eight ports, 1-4 fixed links). @extra is
 * added to the command line.
 */
static void rig_start(Rig *r, int which, const char *extra)
{
    g_autoptr(GString) a = g_string_new("-machine j784s4-evm");
    int sv[9][2];

    memset(r, 0, sizeof(*r));
    r->b = which == 9 ? CPSW9G : which == 1 ? MAIN_CPSW1 : MCU_CPSW;
    r->ports = which == 9 ? 8 : 1;
    for (unsigned n = 1; n <= r->ports; n++) {
        g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv[n]), ==, 0);
        r->fd[n] = sv[n][0];
    }
    if (which == 0) {
        g_string_append_printf(a, " -nic socket,id=mcunet,fd=%d"
                               " -nic user,id=mainnet", sv[1][1]);
    } else if (which == 1) {
        g_string_append_printf(a, " -nic user,id=mcunet"
                               " -nic socket,id=mainnet,fd=%d", sv[1][1]);
    } else {
        g_string_append(a, " -nic user,id=mcunet -nic user,id=mainnet");
        for (unsigned n = 1; n <= 8; n++) {
            g_string_append_printf(a, " -nic socket,id=c9p%u,fd=%d", n,
                                   sv[n][1]);
        }
        g_string_append(a, " -machine cpsw9g-port1-phy=none,"
                        "cpsw9g-port2-phy=none,cpsw9g-port3-phy=none,"
                        "cpsw9g-port4-phy=none");
    }
    if (extra) {
        g_string_append_printf(a, " %s", extra);
    }
    r->qts = qtest_init(a->str);
    for (unsigned n = 1; n <= r->ports; n++) {
        close(sv[n][1]);
    }
}

static bool rig_present(Rig *r)
{
    return rd(r, SS_IDVER) != 0;
}

static void rig_stop(Rig *r)
{
    qtest_quit(r->qts);
    for (unsigned n = 1; n <= r->ports; n++) {
        close(r->fd[n]);
    }
}

/* Read and drop whatever the CPSW sent out of every port. */
static void drain(Rig *r)
{
    uint8_t b[4 + 2100];

    for (unsigned n = 1; n <= r->ports; n++) {
        struct pollfd pfd = { .fd = r->fd[n], .events = POLLIN };

        while (poll(&pfd, 1, 0) == 1) {
            uint32_t len;

            g_assert_cmpint(read(r->fd[n], b, 4), ==, 4);
            len = ldl_be_p(b);
            g_assert_cmpuint(len, <=, sizeof(b) - 4);
            g_assert_cmpint(read(r->fd[n], b + 4, len), ==, len);
        }
    }
}

/* @f (@len bytes, padded to 60) into port @n from the wire. */
static void send_raw(Rig *r, unsigned n, const uint8_t *f, size_t len)
{
    uint8_t b[4 + 2100] = { 0 };

    len = MAX(len, 60);
    g_assert_cmpuint(len, <=, sizeof(b) - 4);
    stl_be_p(b, len);
    memcpy(b + 4, f, len);
    g_assert_cmpint(write(r->fd[n], b, 4 + len), ==, 4 + len);
}

/*
 * @f into port @n while the port drops it (MAC down or idle), then wait
 * until QEMU has read it off the socket. The register write that brings
 * the port back up goes by the qtest socket, and QEMU's main loop may
 * serve that one first: the frame would then be taken as good and every
 * later count of the port would be one ahead (seen on the boxes:
 * RXGOOD 3 for 2 until the 60 s deadline). QEMU's socket netdev hands a
 * frame to the CPSW in the same main-loop callback as its read, so once
 * the bytes have left the socket (SIOCOUTQ: the bytes the peer has not
 * yet read) the CPSW has dropped it.
 */
static void send_dropped(Rig *r, unsigned n, const uint8_t *f, size_t len)
{
    send_raw(r, n, f, len);
#ifdef SIOCOUTQ
    for (gint64 end = g_get_monotonic_time() +
                      WAIT_REG_S * G_TIME_SPAN_SECOND; ;) {
        int q = -1;

        g_assert_cmpint(ioctl(r->fd[n], SIOCOUTQ, &q), ==, 0);
        if (q == 0) {
            break;
        }
        g_assert_cmpint(g_get_monotonic_time(), <, end);
        g_usleep(1000);
    }
#else
    g_usleep(100 * 1000);
#endif
}

/* A broadcast of @len bytes from 02:00:00:00:00:<n>, EtherType @type. */
static size_t bcast(uint8_t *f, unsigned n, uint16_t type, size_t len)
{
    memset(f, 0, len);
    memset(f, 0xff, 6);
    f[6] = 0x02;
    f[11] = n;
    stw_be_p(f + 12, type);
    return len;
}

/* Send a frame that counts as good on port @n and wait for its count. */
static void send_good(Rig *r, unsigned n, const uint8_t *f, size_t len)
{
    send_raw(r, n, f, len);
    r->good[n]++;
    wait_reg(r, STATS(n) + ST_RXGOOD, r->good[n]);
}

/* A plain 60-byte broadcast as a marker: what was sent before is done. */
static void sync_port(Rig *r, unsigned n)
{
    uint8_t f[60];

    send_good(r, n, f, bcast(f, n, 0x88b5, sizeof(f)));
}

static void set_bits(uint32_t *e, unsigned start, unsigned bits, uint32_t v)
{
    for (unsigned i = 0; i < bits; i++) {
        unsigned b = start + i;

        e[b / 32] = (e[b / 32] & ~(1u << (b % 32))) |
                    (((v >> i) & 1) << (b % 32));
    }
}

/*
 * CPSW9G in switch mode as TI's Linux sets it up (am65-cpsw-nuss.c,
 * cpsw_ale.c 11.02.18): ALE enabled and VLAN aware, VLAN 1 (cpswxg
 * layout) with every MAC port a member, flooded and untagged on egress;
 * the host port off; statistics on every MAC port.
 */
static void switch_all(Rig *r)
{
    uint32_t e[3] = { 0 };
    uint32_t members = (1u << (r->ports + 1)) - 2;

    wr(r, NU_STAT_PORT_EN, members);
    wr(r, ALE_CONTROL, ALE_CTL_ENABLE | ALE_CTL_CLEAR);
    wr(r, ALE_CONTROL, ALE_CTL_ENABLE | ALE_CTL_VLAN_AWARE);
    set_bits(e, 60, 2, 2);                      /* type VLAN */
    set_bits(e, 48, 12, SW_VID);
    set_bits(e, 0, 9, members);
    set_bits(e, 12, 9, members);
    set_bits(e, 24, 9, members);
    set_bits(e, 36, 9, members);
    wr(r, ALE_TBLW0, e[0]);
    wr(r, ALE_TBLW1, e[1]);
    wr(r, ALE_TBLW2, e[2]);
    wr(r, ALE_TBLCTL, ALE_TBLCTL_WRITE | 0);
    for (unsigned n = 1; n <= r->ports; n++) {
        wr(r, PN(n, PN_PORT_VLAN), SW_VID);
        wr(r, ALE_PORTCTL(n), PORT_FWD);
        wr(r, PN(n, PN_MAC_CONTROL), MAC_UP);
    }
}

/*
 * The resets of the registers measured here, every port (sheet 69
 * l.786-1150, sheet 70 the same per port): TI's values, before the
 * guest writes anything.
 */
static void check_port_resets(Rig *r, unsigned n)
{
    static const struct { uint32_t off, val; } t[] = {
        { PN_CONTROL, 0 }, { PN_PORT_VLAN, 0 },
        { PN_TX_PRI_MAP, 0x76543210 }, { PN_RX_PRI_MAP, 0x76543210 },
        { PN_RX_MAXLEN, 0x5ee }, { PN_IET_CONTROL, 0x8 },
        { PN_IET_STATUS, 0 }, { PN_IET_VERIFY, 0x1312d0 },
        { PN_FIFO_STATUS, 0xff00 }, { PN_EST_CONTROL, 0 },
        { PN_TS_CTL, 0 }, { PN_TS_SEQ_LTYPE, 0x001e0000 },
        { PN_TS_VLAN_LTYPE, 0 }, { PN_TS_CTL_LTYPE2, 0 },
        { PN_TS_CTL2, 0x00040000 }, { PN_MAC_CONTROL, 0 },
        { PN_MAC_SOFT_RESET, 0 }, { PN_MAC_TX_GAP, 0xc },
    };

    for (size_t i = 0; i < ARRAY_SIZE(t); i++) {
        g_assert_cmphex(rd(r, PN(n, t[i].off)), ==, t[i].val);
    }
    for (unsigned j = 0; j < 8; j++) {
        g_assert_cmphex(rd(r, PN(n, PN_RX_DSCP_MAP(j))), ==, 0);
    }
}

/*
 * MAC_CONTROL, MAC_SOFT_RESET and RX_MAXLEN of port @n (TRM SPRUJ52E
 * 12.2.1.2.6.4 and sheet 69 l.1094-1110): no frame enters while GMII_EN
 * is clear or CMD_IDLE set; MAC_SOFT_RESET self-clears and puts the MAC
 * registers back to reset (MAC_CONTROL 0: the port is down until the
 * guest sets it up again); a frame whose length with the FCS is above
 * RX_MAXLEN is dropped and counted in RXOVERSIZEDFRAMES.
 */
static void check_port_mac(Rig *r, unsigned n)
{
    uint8_t f[2100];

    wr(r, PN(n, PN_MAC_CONTROL), MAC_UP & ~0x20u);     /* GMII_EN clear */
    send_dropped(r, n, f, bcast(f, n, 0x88b5, 60));
    wr(r, PN(n, PN_MAC_CONTROL), MAC_UP);
    sync_port(r, n);
    wr(r, PN(n, PN_MAC_CONTROL), MAC_UP | MAC_CMD_IDLE);
    send_dropped(r, n, f, bcast(f, n, 0x88b5, 60));
    wr(r, PN(n, PN_MAC_CONTROL), MAC_UP);
    sync_port(r, n);

    wr(r, PN(n, PN_MAC_EMCONTROL), 3);
    wr(r, PN(n, PN_MAC_TX_GAP), 0x20);
    wr(r, PN(n, PN_MAC_SOFT_RESET), 1);
    g_assert_cmphex(rd(r, PN(n, PN_MAC_SOFT_RESET)), ==, 0);
    g_assert_cmphex(rd(r, PN(n, PN_MAC_CONTROL)), ==, 0);
    g_assert_cmphex(rd(r, PN(n, PN_MAC_EMCONTROL)), ==, 0);
    g_assert_cmphex(rd(r, PN(n, PN_MAC_TX_GAP)), ==, 0xc);
    send_dropped(r, n, f, bcast(f, n, 0x88b5, 60));    /* port down */
    wr(r, PN(n, PN_MAC_CONTROL), MAC_UP);
    sync_port(r, n);

    /* 1515 + FCS = 1519 > 1518 (0x5EE): dropped, counted oversize */
    send_raw(r, n, f, bcast(f, n, 0x88b5, 1515));
    sync_port(r, n);
    g_assert_cmpuint(rd(r, STATS(n) + ST_RXOVERSIZED), ==, 1);
    send_good(r, n, f, bcast(f, n, 0x88b5, 1514));
    wr(r, PN(n, PN_RX_MAXLEN), 2024);
    send_good(r, n, f, bcast(f, n, 0x88b5, 2020));
    send_raw(r, n, f, bcast(f, n, 0x88b5, 2021));
    sync_port(r, n);
    g_assert_cmpuint(rd(r, STATS(n) + ST_RXOVERSIZED), ==, 2);
    wr(r, PN(n, PN_RX_MAXLEN), 0x5ee);
    drain(r);
}

/* One frame from @n; the egress port @m's TX_PRI[@k] count goes up by 1. */
static void expect_pri(Rig *r, unsigned n, unsigned m, const uint8_t *f,
                       size_t len, unsigned k)
{
    uint32_t want = rd(r, STATS(m) + ST_TX_PRI(k)) + 1;

    send_good(r, n, f, len);
    wait_reg(r, STATS(m) + ST_TX_PRI(k), want);
    drain(r);
}

/*
 * Priorities of a frame from port @n forwarded to port @m (TRM SPRUJ52E
 * 12.2.2.3.6.2-3): the received packet priority (PORT_VLAN PORT_PRI for
 * an untagged non-IP frame; the IPv4/IPv6 DSCP through RX_DSCP_MAP while
 * CONTROL DSCP_IPV4_EN / DSCP_IPV6_EN is set) through @n's RX_PRI_MAP,
 * then through @m's TX_PRI_MAP, is the switch priority the frame leaves
 * @m with (counted in ENET_PN_TX_PRI[k]). PORT_VLAN PORT_VID is the VLAN
 * of an untagged frame: VID 2, which has no ALE entry, drops it.
 */
static void check_port_pri(Rig *r, unsigned n, unsigned m)
{
    uint8_t f[100];
    uint32_t drops = rd(r, STATS(n) + ST_ALE_DROP);

    bcast(f, n, 0x88b5, 60);
    expect_pri(r, n, m, f, 60, 0);
    wr(r, PN(n, PN_PORT_VLAN), SW_VID | (3u << 13));
    expect_pri(r, n, m, f, 60, 3);
    wr(r, PN(n, PN_RX_PRI_MAP), 0x76545210);            /* 3 -> 5 */
    expect_pri(r, n, m, f, 60, 5);
    wr(r, PN(m, PN_TX_PRI_MAP), 0x76643210);            /* 5 -> 6 */
    expect_pri(r, n, m, f, 60, 6);
    wr(r, PN(m, PN_TX_PRI_MAP), 0x76543210);
    wr(r, PN(n, PN_RX_PRI_MAP), 0x76543210);
    wr(r, PN(n, PN_PORT_VLAN), 2);                      /* VID 2: none */
    send_good(r, n, f, 60);
    g_assert_cmpuint(rd(r, STATS(n) + ST_ALE_DROP), ==, drops + 1);
    wr(r, PN(n, PN_PORT_VLAN), SW_VID);
    expect_pri(r, n, m, f, 60, 0);

    /*
     * DSCP 9 j (word j, nibble j) maps to priority j + 1 mod 8 (word j
     * holds DSCP 8 j .. 8 j + 7). IPv4 first, then IPv6.
     */
    for (unsigned j = 0; j < 8; j++) {
        wr(r, PN(n, PN_RX_DSCP_MAP(j)), ((j + 1) & 7) << (4 * j));
    }
    wr(r, PN(n, PN_CONTROL), 2);                        /* DSCP_IPV4_EN */
    for (unsigned j = 0; j < 8; j++) {
        bcast(f, n, 0x0800, sizeof(f));
        f[14] = 0x45;
        f[15] = (9 * j) << 2;
        expect_pri(r, n, m, f, sizeof(f), (j + 1) & 7);
    }
    bcast(f, n, 0x86dd, sizeof(f));
    f[14] = 0x60 | ((9 * 5) << 2) >> 4;
    f[15] = (((9 * 5) << 2) & 0xf) << 4;
    expect_pri(r, n, m, f, sizeof(f), 0);               /* V6 not on */
    wr(r, PN(n, PN_CONTROL), 4);                        /* DSCP_IPV6_EN */
    expect_pri(r, n, m, f, sizeof(f), 6);
    bcast(f, n, 0x0800, sizeof(f));
    f[14] = 0x45;
    f[15] = (9 * 5) << 2;
    expect_pri(r, n, m, f, sizeof(f), 0);               /* V4 now off */
    wr(r, PN(n, PN_CONTROL), 0);
    for (unsigned j = 0; j < 8; j++) {
        wr(r, PN(n, PN_RX_DSCP_MAP(j)), 0);
    }
}

/*
 * IET and EST of port @n (TRM SPRUJ52E 12.2.1.2.6.7-8; the model's verify
 * handshake and EST buffer choice, hw/net/ti-k3-cpsw.c cpsw_iet_status(),
 * cpsw_fifo_status()): with IET_ENABLE and the port's IET_PORT_EN, clearing
 * MAC_LINKFAIL gives MAC_VERIFIED (link partner answering, the default);
 * MAC_PREMPT's complement is FIFO_STATUS TX_E_MAC_ALLOW; EST_BUFSEL is
 * taken at a cycle start as FIFO_STATUS EST_BUFACT.
 */
static void check_port_iet_est(Rig *r, unsigned n)
{
    uint32_t ctl = rd(r, NU_CONTROL);

    wr(r, PN(n, PN_MAC_CONTROL), MAC_UP);
    wr(r, NU_CONTROL, ctl | NU_CTL_IET_EN);
    wr(r, PN(n, PN_CONTROL), 1u << 16);                 /* IET_PORT_EN */
    wr(r, PN(n, PN_IET_CONTROL), 0x8);                  /* LINKFAIL */
    g_assert_cmphex(rd(r, PN(n, PN_IET_STATUS)), ==, 0);
    wr(r, PN(n, PN_IET_CONTROL), 0x0);
    g_assert_cmphex(rd(r, PN(n, PN_IET_STATUS)), ==, 0x1);
    wr(r, PN(n, PN_IET_CONTROL), 0x4);                  /* DISABLEVERIFY */
    g_assert_cmphex(rd(r, PN(n, PN_IET_STATUS)), ==, 0);
    wr(r, PN(n, PN_IET_CONTROL), 0x00a50000);           /* MAC_PREMPT */
    g_assert_cmphex(rd(r, PN(n, PN_FIFO_STATUS)) & 0xff00, ==, 0x5a00);
    wr(r, PN(n, PN_CONTROL), 0);
    g_assert_cmphex(rd(r, PN(n, PN_FIFO_STATUS)) & 0xff00, ==, 0xff00);
    wr(r, PN(n, PN_IET_CONTROL), 0x8);
    wr(r, NU_CONTROL, ctl);

    /* EST: buffer 1 holds 100 clocks of priority 0, then a zero count */
    wr(r, EST_FETCH(n, 64), (100 << 8) | 0x01);
    wr(r, EST_FETCH(n, 65), 0xff);
    wr(r, PN(n, PN_EST_CONTROL), 0x2);                  /* EST_BUFSEL */
    g_assert_cmphex(rd(r, PN(n, PN_FIFO_STATUS)) & FIFO_EST_BUFACT, ==, 0);
    wr(r, PN(n, PN_CONTROL), 1u << 17);                 /* EST_PORT_EN */
    wr(r, NU_CONTROL, ctl | NU_CTL_EST_EN);
    g_assert_cmphex(rd(r, PN(n, PN_FIFO_STATUS)) & FIFO_EST_BUFACT, ==,
                    FIFO_EST_BUFACT);
    wr(r, PN(n, PN_EST_CONTROL), 0x0);
    g_assert_cmphex(rd(r, PN(n, PN_FIFO_STATUS)) & FIFO_EST_BUFACT, ==,
                    FIFO_EST_BUFACT);
    qtest_clock_step(r->qts, 1000);                     /* > 800 ns */
    g_assert_cmphex(rd(r, PN(n, PN_FIFO_STATUS)) & FIFO_EST_BUFACT, ==, 0);
    wr(r, NU_CONTROL, ctl);
    wr(r, PN(n, PN_CONTROL), 0);
    wr(r, EST_FETCH(n, 64), 0);
    wr(r, EST_FETCH(n, 65), 0);
}

/*
 * IET_VERIFY of port @n with a link partner that does not answer
 * (iet-partner off): MAC_VERIFY_FAIL once MAC_VERIFY_CNT wireside clocks
 * (8 ns each at gigabit) have passed after MAC_LINKFAIL is cleared.
 */
static void check_port_iet_verify(Rig *r, unsigned n)
{
    uint32_t ctl = rd(r, NU_CONTROL);

    wr(r, PN(n, PN_MAC_CONTROL), MAC_UP);
    wr(r, NU_CONTROL, ctl | NU_CTL_IET_EN);
    wr(r, PN(n, PN_CONTROL), 1u << 16);
    wr(r, PN(n, PN_IET_VERIFY), 1000 * n);              /* 8 n us */
    wr(r, PN(n, PN_IET_CONTROL), 0x8);
    wr(r, PN(n, PN_IET_CONTROL), 0x0);
    g_assert_cmphex(rd(r, PN(n, PN_IET_STATUS)), ==, 0);
    qtest_clock_step(r->qts, 8000 * n - 100);
    g_assert_cmphex(rd(r, PN(n, PN_IET_STATUS)), ==, 0);
    qtest_clock_step(r->qts, 200);
    g_assert_cmphex(rd(r, PN(n, PN_IET_STATUS)), ==, 0x2);
    wr(r, PN(n, PN_IET_CONTROL), 0x8);
    wr(r, PN(n, PN_CONTROL), 0);
    wr(r, NU_CONTROL, ctl);
}

/* A PTP header at @p: messageType, domainNumber, sequenceId. */
static void ptp_hdr(uint8_t *p, unsigned mt, unsigned dom, unsigned seq)
{
    p[0] = mt;
    p[1] = 2;                           /* versionPTP */
    p[4] = dom;
    p[5] = 0x55;                        /* for a moved TS_DOMAIN_OFFSET */
    stw_be_p(p + 30, seq);
    stw_be_p(p + 32, seq ^ 0xffff);     /* for a moved TS_SEQ_ID_OFFSET */
}

/* An Annex F frame from port @n: [@tag VLAN tag], LTYPE @lt, PTP. */
static size_t ptp_l2(uint8_t *f, unsigned n, uint16_t tag, uint16_t lt,
                     unsigned mt, unsigned seq)
{
    static const uint8_t ptp_mc[6] = { 0x01, 0x1b, 0x19, 0, 0, 0 };
    size_t o = 12;

    memset(f, 0, 100);
    memcpy(f, ptp_mc, 6);
    f[6] = 0x02;
    f[11] = n;
    if (tag) {
        stw_be_p(f + o, tag);
        stw_be_p(f + o + 2, SW_VID);
        o += 4;
    }
    stw_be_p(f + o, lt);
    ptp_hdr(f + o + 2, mt, 0x2a, seq);
    return o + 2 + 44;
}

/* The next CPTS event: type, port, EVENT_1 low 20 bits, domain; or -1. */
static int cpts_pop(Rig *r, unsigned *port, uint32_t *ev1, uint32_t *dom)
{
    uint32_t e1;

    if (!(rd(r, CPTS_INTSTAT_RAW) & 1)) {
        return -1;
    }
    e1 = rd(r, CPTS_EVENT_1);
    *port = e1 >> 24 & 0x1f;
    *ev1 = e1 & 0xfffff;
    *dom = rd(r, CPTS_EVENT_2) & 0xff;
    wr(r, CPTS_EVENT_POP, 1);
    return e1 >> 20 & 0xf;
}

/* Send @f on port @n; expect one receive event (4) with @ev1, @dom, or none. */
static void ptp_expect(Rig *r, unsigned n, const uint8_t *f, size_t len,
                       bool ev, uint32_t ev1, uint32_t dom)
{
    unsigned port;
    uint32_t e, d;

    send_good(r, n, f, len);
    drain(r);
    if (!ev) {
        g_assert_cmpint(cpts_pop(r, &port, &e, &d), ==, -1);
        return;
    }
    g_assert_cmpint(cpts_pop(r, &port, &e, &d), ==, 4);
    g_assert_cmpuint(port, ==, n);
    g_assert_cmphex(e, ==, ev1);
    g_assert_cmphex(d, ==, dom);
    g_assert_cmpint(cpts_pop(r, &port, &e, &d), ==, -1);
}

/*
 * The time sync registers of port @n (TRM SPRUJ52E 12.2.1.2.7.13.5.1,
 * Ethernet receive events): TS_CTL's RX Annex F enable, VLAN LTYPE1
 * enable, LTYPE2 enable and MSG_TYPE_EN; TS_SEQ_LTYPE's LTYPE1 and
 * TS_SEQ_ID_OFFSET; TS_VLAN_LTYPE's LTYPE1; TS_CTL_LTYPE2's LTYPE2;
 * TS_CTL2's TS_DOMAIN_OFFSET. The CPTS of the same CPSW takes the events.
 */
static void check_port_ts(Rig *r, unsigned n)
{
    uint8_t f[100];
    size_t len;

    wr(r, CPTS_TS_ADD_VAL, 3);
    wr(r, CPTS_CONTROL, 0x20025);       /* CPTS_EN, 64-bit, GENF_CLR_EN */
    wr(r, PN(n, PN_TS_SEQ_LTYPE), (0x1e << 16) | 0x88f7);
    wr(r, PN(n, PN_TS_VLAN_LTYPE), 0x8100);
    wr(r, PN(n, PN_TS_CTL_LTYPE2), 0x88f9);
    /* MSG_TYPE_EN 0-3, RX Annex F, RX VLAN LTYPE1 */
    wr(r, PN(n, PN_TS_CTL), (0xf << 16) | 0x3);

    len = ptp_l2(f, n, 0, 0x88f7, 0, 0x1230 + n);
    ptp_expect(r, n, f, len, true, 0x01230 + n, 0x2a);
    len = ptp_l2(f, n, 0, 0x88f7, 11, 5);               /* Announce */
    ptp_expect(r, n, f, len, false, 0, 0);
    len = ptp_l2(f, n, 0x8100, 0x88f7, 2, 0x77);        /* tagged */
    ptp_expect(r, n, f, len, true, 0x20077, 0x2a);
    wr(r, PN(n, PN_TS_VLAN_LTYPE), 0x9100);             /* not 8100 now */
    ptp_expect(r, n, f, len, false, 0, 0);
    wr(r, PN(n, PN_TS_VLAN_LTYPE), 0x8100);
    wr(r, PN(n, PN_TS_CTL), (0xf << 16) | 0x1);         /* VLAN LT1 off */
    ptp_expect(r, n, f, len, false, 0, 0);
    /* LTYPE2 0x88f9 counts only with TS_LTYPE2_EN */
    len = ptp_l2(f, n, 0, 0x88f9, 1, 0x99);
    ptp_expect(r, n, f, len, false, 0, 0);
    wr(r, PN(n, PN_TS_CTL), (0xf << 16) | 0x101);
    ptp_expect(r, n, f, len, true, 0x10099, 0x2a);
    /* LTYPE1 moved to 0x88f8: 0x88f7 no longer an event */
    wr(r, PN(n, PN_TS_SEQ_LTYPE), (0x1e << 16) | 0x88f8);
    len = ptp_l2(f, n, 0, 0x88f7, 0, 0x10);
    ptp_expect(r, n, f, len, false, 0, 0);
    len = ptp_l2(f, n, 0, 0x88f8, 0, 0x10);
    ptp_expect(r, n, f, len, true, 0x00010, 0x2a);
    /* TS_SEQ_ID_OFFSET 0x20 and TS_DOMAIN_OFFSET 5 */
    wr(r, PN(n, PN_TS_SEQ_LTYPE), (0x20 << 16) | 0x88f8);
    wr(r, PN(n, PN_TS_CTL2), 5u << 16);
    ptp_expect(r, n, f, len, true, 0x0ffef, 0x55);
    /* RX Annex F off: none */
    wr(r, PN(n, PN_TS_CTL), (0xf << 16) | 0x100);
    ptp_expect(r, n, f, len, false, 0, 0);
    wr(r, PN(n, PN_TS_CTL), 0);
    wr(r, PN(n, PN_TS_SEQ_LTYPE), 0x001e0000);
    wr(r, PN(n, PN_TS_VLAN_LTYPE), 0);
    wr(r, PN(n, PN_TS_CTL_LTYPE2), 0);
    wr(r, PN(n, PN_TS_CTL2), 0x00040000);
}

/*
 * CPSW_NU registers of a CPSW9G (sheet 70 l.470-560; TRM SPRUJ52E
 * 12.2.2.3.6.2 and 12.2.2.3.6.19): STAT_PORT_EN gates port @n's
 * statistics (the frame still goes through) and selects how a write to
 * a statistic acts (direct with no bit set, decrement with one);
 * VLAN_LTYPE's inner type is the LTYPE whose tag gives the packet
 * priority (with 0x8100). Port @m takes the forwarded frames.
 */
static void check_nu(Rig *r, unsigned n, unsigned m)
{
    uint32_t en = rd(r, NU_STAT_PORT_EN), want;
    uint8_t f[60];

    /* the statistics of port n stop, the frame is still forwarded */
    wr(r, NU_STAT_PORT_EN, en & ~(1u << n));
    want = rd(r, STATS(m) + ST_TX_PRI(0)) + 1;
    send_raw(r, n, f, bcast(f, n, 0x88b5, sizeof(f)));
    wait_reg(r, STATS(m) + ST_TX_PRI(0), want);
    g_assert_cmpuint(rd(r, STATS(n) + ST_RXGOOD), ==, r->good[n]);
    wr(r, NU_STAT_PORT_EN, en);
    sync_port(r, n);
    drain(r);
    /* writes: decrement while a bit is set, direct while none is */
    wr(r, STATS(n) + ST_RXGOOD, 1);
    r->good[n]--;
    g_assert_cmpuint(rd(r, STATS(n) + ST_RXGOOD), ==, r->good[n]);
    wr(r, NU_STAT_PORT_EN, 0);
    wr(r, STATS(n) + ST_RXGOOD, 1000);
    g_assert_cmpuint(rd(r, STATS(n) + ST_RXGOOD), ==, 1000);
    r->good[n] = 1000;
    wr(r, NU_STAT_PORT_EN, en);

    /* a 0x9100 tag, PCP 5: a tag only once VLAN_LTYPE's inner type says */
    bcast(f, n, 0x9100, sizeof(f));
    f[14] = 5 << 5;
    f[15] = SW_VID;
    stw_be_p(f + 16, 0x88b5);
    expect_pri(r, n, m, f, sizeof(f), 0);
    g_assert_cmphex(rd(r, 0x20050), ==, 0x88a88100);
    wr(r, 0x20050, 0x88a89100);
    expect_pri(r, n, m, f, sizeof(f), 5);
    wr(r, 0x20050, 0x88a88100);
    expect_pri(r, n, m, f, sizeof(f), 0);
}

/* Anything waiting on port @n's socket? */
static bool pending(Rig *r, unsigned n)
{
    struct pollfd pfd = { .fd = r->fd[n], .events = POLLIN };

    return poll(&pfd, 1, 0) == 1;
}

/*
 * A pause frame into port @n: 802.3x (@op 1, @t the time) or PFC (@op
 * 0x101, @vec, @t for every priority) to @da (NULL: 01-80-C2-00-00-01).
 * Waits until the port has taken it (a MAC control frame is a good
 * frame, TRM 12.2.2.3.6.19.1.1).
 */
static void send_pause(Rig *r, unsigned n, const uint8_t *da, uint16_t op,
                       uint16_t vec, uint16_t t)
{
    static const uint8_t mc[6] = { 0x01, 0x80, 0xc2, 0, 0, 0x01 };
    uint8_t f[60] = { 0 };

    memcpy(f, da ? da : mc, 6);
    f[6] = 0x02;
    f[10] = 0xcc;
    f[11] = n;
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
    send_good(r, n, f, sizeof(f));
}

/*
 * Transmit flow control on port @n (TRM SPRUJ52E 12.2.2.3.6.13.3, the
 * receive side's statistic 12.2.2.3.6.19.1.4; PFC and the timer
 * registers as the model reads them, HW-VERIFY in hw/net/ti-k3-cpsw.c):
 * with FULLDUPLEX and TX_FLOW_EN a pause frame to 01-80-C2-00-00-01 or
 * to SA_H/SA_L loads MAC_TX_PAUSETIMER (quanta of 512 ns at gigabit,
 * counting down) and nothing leaves the port until it runs out; it is
 * counted (RXPAUSEFRAMES) and not forwarded; a zero time or another
 * destination ends the pause, so does clearing TX_FLOW_EN; without
 * FULLDUPLEX it is not acted upon; a write loads the timer. PFC: the
 * priorities PRI_CTL TX_FLOW_PRI enables, per MAC_TXN_PAUSETIMER_j.
 * @src (0: none, the CPSW2G) sends the frames that port @n should hold.
 */
static void check_port_pause(Rig *r, unsigned n, unsigned src)
{
    static const uint8_t other[6] = { 0x02, 0, 0, 0, 0xbb, 0x01 };
    uint8_t sa[6] = { 0x02, 0, 0, 0, 0xaa, n };
    uint8_t f[60];
    uint32_t tx0 = src ? rd(r, STATS(n) + ST_TX_PRI(0)) : 0;
    uint32_t pauses = rd(r, STATS(n) + ST_RXPAUSE);

    wr(r, PN(n, PN_MAC_CONTROL), MAC_FLOW);
    g_assert_cmphex(rd(r, PN(n, PN_MAC_TX_PAUSETIMER)), ==, 0);
    send_pause(r, n, NULL, 1, 0, 0x100);        /* 256 x 512 ns */
    g_assert_cmpuint(rd(r, STATS(n) + ST_RXPAUSE), ==, ++pauses);
    g_assert_cmphex(rd(r, PN(n, PN_MAC_TX_PAUSETIMER)), ==, 0x100);
    for (unsigned k = 1; k <= r->ports; k++) {
        g_assert_false(pending(r, k));          /* filtered */
    }
    if (src) {
        send_good(r, src, f, bcast(f, src, 0x88b5, sizeof(f)));
        g_assert_cmpuint(rd(r, STATS(n) + ST_TX_PRI(0)), ==, tx0);
        g_assert_cmphex(rd(r, PN(n, PN_FIFO_STATUS)) & 0xff, ==, 1);
        g_assert_false(pending(r, n));
        drain(r);
    }
    qtest_clock_step(r->qts, 100000);
    g_assert_cmphex(rd(r, PN(n, PN_MAC_TX_PAUSETIMER)), ==, 61);
    if (src) {
        g_assert_cmpuint(rd(r, STATS(n) + ST_TX_PRI(0)), ==, tx0);
    }
    qtest_clock_step(r->qts, 40000);
    g_assert_cmphex(rd(r, PN(n, PN_MAC_TX_PAUSETIMER)), ==, 0);
    if (src) {
        wait_reg(r, STATS(n) + ST_TX_PRI(0), ++tx0);
        g_assert_cmphex(rd(r, PN(n, PN_FIFO_STATUS)) & 0xff, ==, 0);
        g_assert_true(pending(r, n));
        drain(r);
    }

    /* a zero time ends it; SA_H/SA_L is a pause destination too */
    send_pause(r, n, NULL, 1, 0, 0xffff);
    g_assert_cmphex(rd(r, PN(n, PN_MAC_TX_PAUSETIMER)), ==, 0xffff);
    send_pause(r, n, NULL, 1, 0, 0);
    g_assert_cmphex(rd(r, PN(n, PN_MAC_TX_PAUSETIMER)), ==, 0);
    send_pause(r, n, sa, 1, 0, 0x10);
    g_assert_cmphex(rd(r, PN(n, PN_MAC_TX_PAUSETIMER)), ==, 0);
    wr(r, PN(n, PN_SA_H), 0x00000002);
    wr(r, PN(n, PN_SA_L), 0xaa | (n << 8));
    send_pause(r, n, sa, 1, 0, 0x10);
    g_assert_cmphex(rd(r, PN(n, PN_MAC_TX_PAUSETIMER)), ==, 0x10);
    send_pause(r, n, other, 1, 0, 0x20);        /* not ours: ends it */
    g_assert_cmphex(rd(r, PN(n, PN_MAC_TX_PAUSETIMER)), ==, 0);
    pauses += 5;
    g_assert_cmpuint(rd(r, STATS(n) + ST_RXPAUSE), ==, pauses);

    /* TX_FLOW_EN cleared: the pause ends, held frames go */
    send_pause(r, n, NULL, 1, 0, 0xffff);
    pauses++;
    if (src) {
        send_good(r, src, f, bcast(f, src, 0x88b5, sizeof(f)));
        g_assert_cmpuint(rd(r, STATS(n) + ST_TX_PRI(0)), ==, tx0);
        drain(r);
    }
    wr(r, PN(n, PN_MAC_CONTROL), MAC_UP);
    g_assert_cmphex(rd(r, PN(n, PN_MAC_TX_PAUSETIMER)), ==, 0);
    if (src) {
        wait_reg(r, STATS(n) + ST_TX_PRI(0), ++tx0);
        drain(r);
    }
    /* not counted without TX_FLOW_EN; not acted upon without FULLDUPLEX */
    send_pause(r, n, NULL, 1, 0, 0x30);
    g_assert_cmpuint(rd(r, STATS(n) + ST_RXPAUSE), ==, pauses);
    wr(r, PN(n, PN_MAC_CONTROL), MAC_FLOW & ~1u);
    send_pause(r, n, NULL, 1, 0, 0x30);
    g_assert_cmpuint(rd(r, STATS(n) + ST_RXPAUSE), ==, ++pauses);
    g_assert_cmphex(rd(r, PN(n, PN_MAC_TX_PAUSETIMER)), ==, 0);
    wr(r, PN(n, PN_MAC_CONTROL), MAC_FLOW);

    /* a write loads the timer */
    wr(r, PN(n, PN_MAC_TX_PAUSETIMER), 0x20);
    g_assert_cmphex(rd(r, PN(n, PN_MAC_TX_PAUSETIMER)), ==, 0x20);
    qtest_clock_step(r->qts, 0x10 * 512);
    g_assert_cmphex(rd(r, PN(n, PN_MAC_TX_PAUSETIMER)), ==, 0x10);
    qtest_clock_step(r->qts, 0x10 * 512);
    g_assert_cmphex(rd(r, PN(n, PN_MAC_TX_PAUSETIMER)), ==, 0);

    /* PFC: priorities 0 and 3 in the frame, only 3 enabled (TX_FLOW_PRI) */
    wr(r, PN(n, PN_PRI_CTL), 0x08009000);
    send_pause(r, n, NULL, 0x101, 0x0009, 0x40);
    g_assert_cmphex(rd(r, PN(n, PN_MAC_TXN_PAUSETIMER(3))), ==, 0x40);
    g_assert_cmphex(rd(r, PN(n, PN_MAC_TXN_PAUSETIMER(0))), ==, 0);
    g_assert_cmphex(rd(r, PN(n, PN_MAC_TX_PAUSETIMER)), ==, 0);
    if (src) {
        uint32_t tx3 = rd(r, STATS(n) + ST_TX_PRI(3));

        send_good(r, src, f, bcast(f, src, 0x88b5, sizeof(f)));
        wait_reg(r, STATS(n) + ST_TX_PRI(0), ++tx0);    /* priority 0 goes */
        drain(r);
        wr(r, PN(src, PN_PORT_VLAN), SW_VID | (3u << 13));
        send_good(r, src, f, sizeof(f));
        g_assert_cmpuint(rd(r, STATS(n) + ST_TX_PRI(3)), ==, tx3);
        g_assert_cmphex(rd(r, PN(n, PN_FIFO_STATUS)) & 0xff, ==, 8);
        drain(r);
        qtest_clock_step(r->qts, 0x40 * 512);
        wait_reg(r, STATS(n) + ST_TX_PRI(3), tx3 + 1);
        wr(r, PN(src, PN_PORT_VLAN), SW_VID);
        drain(r);
    } else {
        qtest_clock_step(r->qts, 0x40 * 512);
    }
    g_assert_cmphex(rd(r, PN(n, PN_MAC_TXN_PAUSETIMER(3))), ==, 0);
    wr(r, PN(n, PN_MAC_TXN_PAUSETIMER(5)), 7);          /* a write, too */
    g_assert_cmphex(rd(r, PN(n, PN_MAC_TXN_PAUSETIMER(5))), ==, 7);
    wr(r, PN(n, PN_MAC_SOFT_RESET), 1);                 /* ends it */
    wr(r, PN(n, PN_MAC_CONTROL), MAC_FLOW);
    g_assert_cmphex(rd(r, PN(n, PN_MAC_TXN_PAUSETIMER(5))), ==, 0);
    wr(r, PN(n, PN_PRI_CTL), 0x9000);
    wr(r, PN(n, PN_SA_H), 0);
    wr(r, PN(n, PN_SA_L), 0);
    wr(r, PN(n, PN_MAC_CONTROL), MAC_UP);
}

static void test_cpsw9g_ports(void)
{
    Rig r;

    rig_start(&r, 9, NULL);
    for (unsigned n = 1; n <= 8; n++) {
        check_port_resets(&r, n);
    }
    switch_all(&r);
    for (unsigned n = 1; n <= 8; n++) {
        check_port_mac(&r, n);
        check_port_pri(&r, n, n % 8 + 1);
        check_port_iet_est(&r, n);
        check_port_ts(&r, n);
    }
    for (unsigned n = 1; n <= 8; n++) {
        check_nu(&r, n, n % 8 + 1);
    }
    for (unsigned n = 1; n <= 8; n++) {
        check_port_pause(&r, n, n % 8 + 1);
    }
    rig_stop(&r);
}

static void test_cpsw9g_iet_verify(void)
{
    Rig r;

    rig_start(&r, 9, "-global ti-k3-cpsw.iet-partner=off");
    for (unsigned n = 1; n <= 8; n++) {
        check_port_iet_verify(&r, n);
    }
    rig_stop(&r);
}

/*
 * The CPSW2G port (sheet 69) of main CPSW1 and, where the SoC has it,
 * MCU_CPSW0: the same checks but the forwarding priorities (one MAC port:
 * nothing to forward to; the ALE is left disabled, which drops every
 * frame after it is counted).
 */
static void test_cpsw2g_port(gconstpointer data)
{
    int which = GPOINTER_TO_INT(data);
    Rig r;

    rig_start(&r, which, NULL);
    if (!rig_present(&r)) {
        g_test_skip("no such CPSW on this SoC");
        rig_stop(&r);
        return;
    }
    check_port_resets(&r, 1);
    wr(&r, NU_STAT_PORT_EN, 2);
    wr(&r, PN(1, PN_MAC_CONTROL), MAC_UP);
    check_port_mac(&r, 1);
    check_port_iet_est(&r, 1);
    check_port_ts(&r, 1);
    check_port_pause(&r, 1, 0);
    /* STAT_PORT_EN: a write decrements while a bit is set, else sets */
    g_assert_cmpuint(rd(&r, STATS(1) + ST_RXGOOD), ==, r.good[1]);
    wr(&r, STATS(1) + ST_RXGOOD, 2);
    g_assert_cmpuint(rd(&r, STATS(1) + ST_RXGOOD), ==, r.good[1] - 2);
    wr(&r, NU_STAT_PORT_EN, 0);
    wr(&r, STATS(1) + ST_RXGOOD, 7);
    g_assert_cmpuint(rd(&r, STATS(1) + ST_RXGOOD), ==, 7);
    rig_stop(&r);

    rig_start(&r, which, "-global ti-k3-cpsw.iet-partner=off");
    check_port_iet_verify(&r, 1);
    rig_stop(&r);
}

/* MDIO (sheet 69 at 0xf00) and the CPSGMII block (SS + 0x100) */
#define MDIO_CONTROL        0x0f04
#define MDIO_CLAUS45        0x0f3c
#define MDIO_USER_ADDR(k)   (0x0f40 + 4 * (k))
#define MDIO_USER_ACCESS(k) (0x0f80 + 8 * (k))
#define UA_GO               (1u << 31)
#define UA_ACK              (1u << 29)
#define SGMII_BLK(off)      (0x100 + (off))
#define PN_MAC_PORT_CONFIG  0x3a8

/* One MDIO read on user channel @k, the USER_ACCESS word after GO clears */
static uint32_t mdio_read(Rig *r, int k, unsigned phy, unsigned reg)
{
    wr(r, MDIO_USER_ACCESS(k), UA_GO | (reg << 21) | (phy << 16));
    for (int i = 0; i < 100 && (rd(r, MDIO_USER_ACCESS(k)) & UA_GO); i++) {
        qtest_clock_step(r->qts, 10000);
    }
    return rd(r, MDIO_USER_ACCESS(k));
}

/*
 * The CPSW2G's other registers with TI behaviour (sheet 69):
 * - MDIO_CLAUS45 and USER_ADDR0/1 (TRM 12.2.1.2.9.1, Clause 45 support of
 *   12.2.1.1.1): with the PHY address's CLAUS45 bit a user access is a
 *   clause 45 access, its address frame USER_ADDR0 (channel 0) or
 *   USER_ADDR1 (channel 1), REGADR the MMD: a clause-45 PHY (the board's
 *   c45-multigig at 5, PMA ID 12345678h) answers with the MMD register,
 *   without the bit the same access is a clause 22 one (BMSR);
 * - MAC_PORT_CONFIG, read-only: IET 1, XGMII 0, INTERVLAN_ROUTES 4 (204h);
 * - CPSGMII (sheet 69 0x100-0x148): SOFT_RESET (and RT_SOFT_RESET) put
 *   the block back to reset and read 0; MR_AN_RESTART is done at once;
 *   in an RGMII port (the EVM's) STATUS reads 0 (no lane) but with
 *   LOOPBACK (TRM 12.2.1.1.1 "CPSGMII Loopback Modes (transmit to
 *   receive)") LINK, and MR_AN_COMPLETE with MR_AN_ENABLE; the partner
 *   words are the block's own: MR_LP_ADV_ABILITY = MR_ADV_ABILITY,
 *   MR_LP_NP_RX = MR_NP_TX with MR_NP_LOADED.
 */
static void test_cpsw2g_regs(gconstpointer data)
{
    int which = GPOINTER_TO_INT(data);
    const char *pfx = which ? "cpsw1" : "mcu-cpsw";
    g_autofree char *m = g_strdup_printf("-machine %s-port1-phy=c45-multigig,"
                                         "%s-port1-phy-addr=5,"
                                         "%s-port1-phy-pma-id=0x12345678",
                                         pfx, pfx, pfx);
    uint32_t v;
    Rig r;

    rig_start(&r, which, m);
    if (!rig_present(&r)) {
        g_test_skip("no such CPSW on this SoC");
        rig_stop(&r);
        return;
    }
    /* MDIO clause 45 */
    g_assert_cmphex(rd(&r, MDIO_CLAUS45), ==, 0);
    g_assert_cmphex(rd(&r, MDIO_USER_ADDR(0)), ==, 0);
    g_assert_cmphex(rd(&r, MDIO_USER_ADDR(1)), ==, 0);
    wr(&r, MDIO_USER_ADDR(1), 0xffffffff);
    g_assert_cmphex(rd(&r, MDIO_USER_ADDR(1)), ==, 0xffff);
    wr(&r, MDIO_CONTROL, (1u << 30) | 0xff);
    wr(&r, MDIO_USER_ADDR(0), 2);
    v = mdio_read(&r, 0, 5, 1);                 /* clause 22: BMSR */
    g_assert_cmphex(v & UA_ACK, ==, UA_ACK);
    g_assert_cmphex(v & 0xffff, !=, 0x1234);
    wr(&r, MDIO_CLAUS45, 1u << 5);
    wr(&r, MDIO_USER_ADDR(0), 2);
    v = mdio_read(&r, 0, 5, 1);
    g_assert_cmphex(v & UA_ACK, ==, UA_ACK);
    g_assert_cmphex(v & 0xffff, ==, 0x1234);
    wr(&r, MDIO_USER_ADDR(0), 3);
    g_assert_cmphex(mdio_read(&r, 0, 5, 1) & 0xffff, ==, 0x5678);
    wr(&r, MDIO_USER_ADDR(1), 2);
    v = mdio_read(&r, 1, 5, 1);
    g_assert_cmphex(v & (UA_ACK | 0xffff), ==, UA_ACK | 0x1234);
    wr(&r, MDIO_CLAUS45, 0);
    g_assert_cmphex(mdio_read(&r, 0, 5, 1) & 0xffff, !=, 0x5678);

    /* MAC_PORT_CONFIG */
    g_assert_cmphex(rd(&r, PN(1, PN_MAC_PORT_CONFIG)), ==, 0x204);
    wr(&r, PN(1, PN_MAC_PORT_CONFIG), 0);
    g_assert_cmphex(rd(&r, PN(1, PN_MAC_PORT_CONFIG)), ==, 0x204);

    /* CPSGMII */
    g_assert_cmphex(rd(&r, SGMII_BLK(0x00)), ==, 0x4ec21102);
    wr(&r, SGMII_BLK(0x10), 1);                 /* MR_AN_ENABLE */
    g_assert_cmphex(rd(&r, SGMII_BLK(0x14)), ==, 0);
    wr(&r, SGMII_BLK(0x18), 0x1234);
    wr(&r, SGMII_BLK(0x1c), 0x5678);
    wr(&r, SGMII_BLK(0x10), 0x13);              /* + LOOPBACK, AN_RESTART */
    g_assert_cmphex(rd(&r, SGMII_BLK(0x10)), ==, 0x11);
    g_assert_cmphex(rd(&r, SGMII_BLK(0x14)), ==, 0x5);
    g_assert_cmphex(rd(&r, SGMII_BLK(0x20)), ==, 0x1234);
    g_assert_cmphex(rd(&r, SGMII_BLK(0x24)), ==, 0);
    wr(&r, SGMII_BLK(0x10), 0x19);              /* + MR_NP_LOADED */
    g_assert_cmphex(rd(&r, SGMII_BLK(0x24)), ==, 0x5678);
    wr(&r, SGMII_BLK(0x10), 0x10);              /* AN off: no partner */
    g_assert_cmphex(rd(&r, SGMII_BLK(0x14)), ==, 0x1);
    g_assert_cmphex(rd(&r, SGMII_BLK(0x20)), ==, 0);
    g_assert_cmphex(rd(&r, SGMII_BLK(0x24)), ==, 0);
    wr(&r, SGMII_BLK(0x10), 0x19);
    wr(&r, SGMII_BLK(0x04), 0x1);               /* SOFT_RESET */
    g_assert_cmphex(rd(&r, SGMII_BLK(0x04)), ==, 0);
    g_assert_cmphex(rd(&r, SGMII_BLK(0x10)), ==, 0);
    g_assert_cmphex(rd(&r, SGMII_BLK(0x18)), ==, 0);
    g_assert_cmphex(rd(&r, SGMII_BLK(0x1c)), ==, 0);
    g_assert_cmphex(rd(&r, SGMII_BLK(0x14)), ==, 0);
    wr(&r, SGMII_BLK(0x18), 0x1);
    wr(&r, SGMII_BLK(0x04), 0x2);               /* RT_SOFT_RESET */
    g_assert_cmphex(rd(&r, SGMII_BLK(0x04)), ==, 0);
    g_assert_cmphex(rd(&r, SGMII_BLK(0x18)), ==, 0);
    rig_stop(&r);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-k3-cpsw-ports/cpsw9g", test_cpsw9g_ports);
    qtest_add_func("/ti-k3-cpsw-ports/cpsw9g-iet-verify",
                   test_cpsw9g_iet_verify);
    qtest_add_data_func("/ti-k3-cpsw-ports/main-cpsw1", GINT_TO_POINTER(1),
                        test_cpsw2g_port);
    qtest_add_data_func("/ti-k3-cpsw-ports/mcu-cpsw0", GINT_TO_POINTER(0),
                        test_cpsw2g_port);
    qtest_add_data_func("/ti-k3-cpsw-ports/main-cpsw1-regs",
                        GINT_TO_POINTER(1), test_cpsw2g_regs);
    qtest_add_data_func("/ti-k3-cpsw-ports/mcu-cpsw0-regs",
                        GINT_TO_POINTER(0), test_cpsw2g_regs);
    return g_test_run();
}
