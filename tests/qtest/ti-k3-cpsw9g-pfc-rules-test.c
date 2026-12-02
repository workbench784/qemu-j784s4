/*
 * QTests for the TI K3 CPSW9G (main_cpsw0, 0x0c000000, register workbook
 * sheet 70 "cpsw_9xuss_j7am0") PFC trigger rules of TRM SPRUJ52E
 * 12.2.2.3.6.14: the destination based rule (14.1: CPSW_PN_BLK_CNT_REG
 * TX_BLK_CNT, PN_TX_D_THRESH_SET/CLR_L/H, PN_TX_D_OFLOW_ADDVAL_L/H), the
 * sum of outflows rule (14.2: CPSW_TX_G_OFLOW_THRESH_SET/CLR_REG), the sum
 * of blocks per port rule (14.3: PN_TX_G_BUF_THRESH_SET/CLR_L/H) and the
 * sum of blocks total rule (14.4: CPSW_TX_G_BUF_THRESH_SET/CLR_L/H), seen
 * as the PFC frames (12.2.2.3.6.13.2) the receive ports send.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Every CPSW9G port on a socket (ports 1-4 fixed links), switch mode as
 * in tests/qtest/ti-k3-cpsw-ports-test.c. A destination port's transmit
 * FIFO fills while a pause from its link partner holds its frames: the
 * model's frames take FIFO blocks only while held (1k blocks: a
 * 1500-byte frame 2, a 60-byte one 1). The model's readings TI leaves
 * open are HW-VERIFY lines in hw/net/ti-k3-cpsw.c ("PFC trigger rules").
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "qemu/host-utils.h"
#include <poll.h>
#include "libqtest.h"

#define CPSW9G              0x0c000000ULL
#define NU_STAT_PORT_EN     0x20014
#define NU_TX_G_OFLOW_SET   0x20030
#define NU_TX_G_OFLOW_CLR   0x20034
#define NU_TX_G_BUF_SET_L   0x20038
#define NU_TX_G_BUF_CLR_L   0x20040
#define PN(n, off)          (0x22000 + 0x1000 * ((n) - 1) + (off))
#define PN_BLK_CNT          0x010
#define PN_PORT_VLAN        0x014
#define PN_PRI_CTL          0x01c
#define   PRI_CTL_RESET     0x9000
#define   RX_FLOW_PRI(m)    ((uint32_t)(m) << 16)
#define   TX_FLOW_PRI(m)    ((uint32_t)(m) << 24)
#define PN_TX_D_SET_L       0x180
#define PN_TX_D_CLR_L       0x188
#define PN_TX_G_BUF_SET_L   0x190
#define PN_TX_G_BUF_CLR_L   0x198
#define PN_TX_D_ADDVAL_L    0x300
#define PN_MAC_CONTROL      0x330
#define PN_MAC_RXN_PAUSETIMER(j) (0x350 + 4 * (j))
#define MAC_UP              0xa1    /* GMII_EN | GIG | FULLDUPLEX */
#define MAC_RX_FLOW         0x08
#define MAC_TX_FLOW         0x10
#define STATS(n)            (0x3a000 + 0x200 * (n))
#define ST_RXGOOD           0x00
#define ALE_CONTROL         0x3e008
#define ALE_TBLCTL          0x3e020
#define ALE_TBLW2           0x3e034
#define ALE_TBLW1           0x3e038
#define ALE_TBLW0           0x3e03c
#define ALE_PORTCTL(n)      (0x3e040 + 4 * (n))
#define ALE_CTL_ENABLE      (1u << 31)
#define ALE_CTL_CLEAR       (1u << 30)
#define ALE_CTL_VLAN_AWARE  (1u << 2)
#define ALE_TBLCTL_WRITE    (1u << 31)
#define PORT_FWD            3
#define SW_VID              1
#define WAIT_S              60

typedef struct Rig {
    QTestState *qts;
    int fd[9];
    uint32_t good[9];
} Rig;

static uint32_t rd(Rig *r, uint32_t off)
{
    return qtest_readl(r->qts, CPSW9G + off);
}

static void wr(Rig *r, uint32_t off, uint32_t v)
{
    qtest_writel(r->qts, CPSW9G + off, v);
}

static void set_bits(uint32_t *e, unsigned start, unsigned bits, uint32_t v)
{
    for (unsigned i = 0; i < bits; i++) {
        unsigned b = start + i;

        e[b / 32] = (e[b / 32] & ~(1u << (b % 32))) |
                    (((v >> i) & 1) << (b % 32));
    }
}

/* The machine, CPSW9G in switch mode (VLAN 1, all MAC ports, host off) */
static void rig_start(Rig *r)
{
    g_autoptr(GString) a = g_string_new("-machine j784s4-evm"
        " -nic user,id=mcunet -nic user,id=mainnet");
    uint32_t e[3] = { 0 };
    int sv[9][2];

    memset(r, 0, sizeof(*r));
    for (unsigned n = 1; n <= 8; n++) {
        g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv[n]), ==, 0);
        r->fd[n] = sv[n][0];
        g_string_append_printf(a, " -nic socket,id=c9p%u,fd=%d", n,
                               sv[n][1]);
    }
    g_string_append(a, " -machine cpsw9g-port1-phy=none,"
                    "cpsw9g-port2-phy=none,cpsw9g-port3-phy=none,"
                    "cpsw9g-port4-phy=none");
    r->qts = qtest_init(a->str);
    for (unsigned n = 1; n <= 8; n++) {
        close(sv[n][1]);
    }

    wr(r, NU_STAT_PORT_EN, 0x1fe);
    wr(r, ALE_CONTROL, ALE_CTL_ENABLE | ALE_CTL_CLEAR);
    wr(r, ALE_CONTROL, ALE_CTL_ENABLE | ALE_CTL_VLAN_AWARE);
    set_bits(e, 60, 2, 2);
    set_bits(e, 48, 12, SW_VID);
    set_bits(e, 0, 9, 0x1fe);
    set_bits(e, 12, 9, 0x1fe);
    set_bits(e, 24, 9, 0x1fe);
    set_bits(e, 36, 9, 0x1fe);
    wr(r, ALE_TBLW0, e[0]);
    wr(r, ALE_TBLW1, e[1]);
    wr(r, ALE_TBLW2, e[2]);
    wr(r, ALE_TBLCTL, ALE_TBLCTL_WRITE | 0);
    for (unsigned n = 1; n <= 8; n++) {
        wr(r, PN(n, PN_PORT_VLAN), SW_VID);
        wr(r, ALE_PORTCTL(n), PORT_FWD);
        wr(r, PN(n, PN_MAC_CONTROL), MAC_UP);
    }
}

static void rig_stop(Rig *r)
{
    qtest_quit(r->qts);
    for (unsigned n = 1; n <= 8; n++) {
        close(r->fd[n]);
    }
}

static bool pending(Rig *r, unsigned n)
{
    struct pollfd pfd = { .fd = r->fd[n], .events = POLLIN };

    return poll(&pfd, 1, 0) == 1;
}

/* The next frame port @n sent, into @f (2100 bytes); 0 if none */
static size_t take(Rig *r, unsigned n, uint8_t *f)
{
    uint8_t b[4];
    uint32_t len;

    if (!pending(r, n)) {
        return 0;
    }
    g_assert_cmpint(read(r->fd[n], b, 4), ==, 4);
    len = ldl_be_p(b);
    g_assert_cmpuint(len, <=, 2100);
    g_assert_cmpint(read(r->fd[n], f, len), ==, len);
    return len;
}

/* Read and drop whatever every port sent */
static void drain(Rig *r)
{
    uint8_t f[2100];

    for (unsigned n = 1; n <= 8; n++) {
        while (take(r, n, f)) {
        }
    }
}

/*
 * The MAC control frames port @n sent since the last look (other frames
 * skipped): the last one's PFC vector in *vec and the time of the
 * vector's lowest priority in *t; the count returned.
 */
static unsigned pfc_out(Rig *r, unsigned n, uint16_t *vec, uint16_t *t)
{
    static const uint8_t da[6] = { 0x01, 0x80, 0xc2, 0, 0, 0x01 };
    uint8_t f[2100];
    unsigned k = 0;
    size_t len;

    while ((len = take(r, n, f))) {
        if (len < 34 || lduw_be_p(f + 12) != 0x8808) {
            continue;
        }
        g_assert_cmpmem(f, 6, da, 6);
        g_assert_cmphex(lduw_be_p(f + 14), ==, 0x0101);
        *vec = lduw_be_p(f + 16);
        *t = *vec ? lduw_be_p(f + 18 + 2 * ctz32(*vec)) : 0;
        k++;
    }
    return k;
}

/* Port @n sent exactly one PFC frame: vector @vec, its time @t */
static void expect_pfc(Rig *r, unsigned n, uint16_t vec, uint16_t t)
{
    uint16_t v = 0, tt = 0;

    g_assert_cmpuint(pfc_out(r, n, &v, &tt), ==, 1);
    g_assert_cmphex(v, ==, vec);
    g_assert_cmphex(tt, ==, t);
}

static void expect_no_pfc(Rig *r, unsigned n)
{
    uint16_t v, t;

    g_assert_cmpuint(pfc_out(r, n, &v, &t), ==, 0);
}

/* @len bytes (padded to 60) into port @n; wait until it has counted it */
static void send_good(Rig *r, unsigned n, const uint8_t *f, size_t len)
{
    uint8_t b[4 + 2100] = { 0 };
    gint64 end = g_get_monotonic_time() + WAIT_S * G_TIME_SPAN_SECOND;

    len = MAX(len, 60);
    stl_be_p(b, len);
    memcpy(b + 4, f, len);
    g_assert_cmpint(write(r->fd[n], b, 4 + len), ==, 4 + len);
    r->good[n]++;
    while (rd(r, STATS(n) + ST_RXGOOD) < r->good[n] &&
           g_get_monotonic_time() < end) {
        g_usleep(1000);
    }
    g_assert_cmpuint(rd(r, STATS(n) + ST_RXGOOD), ==, r->good[n]);
}

/*
 * A broadcast of @len bytes into port @n; untagged, it takes the
 * priority of the port's PORT_VLAN PRI (set by use_pri())
 */
static void send_bcast(Rig *r, unsigned n, size_t len)
{
    uint8_t f[1500] = { 0 };

    memset(f, 0xff, 6);
    f[6] = 0x02;
    f[11] = n;
    stw_be_p(f + 12, 0x88b5);
    send_good(r, n, f, len);
}

/* A pause into port @n: 802.3x (@op 1) or PFC (@op 0x101, vector @vec) */
static void send_pause(Rig *r, unsigned n, uint16_t op, uint16_t vec,
                       uint16_t t)
{
    uint8_t f[60] = { 0x01, 0x80, 0xc2, 0, 0, 0x01, 0x02, 0, 0, 0, 0xcc };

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
 * Port @n's MAC: receive PFC on the priorities in @rxpri (RX_FLOW_EN,
 * PRI_CTL RX_FLOW_PRI), transmit flow control on (TX_FLOW_EN) with PFC
 * pauses taken for @txpri (TX_FLOW_PRI)
 */
static void port_fc(Rig *r, unsigned n, uint8_t rxpri, uint8_t txpri)
{
    wr(r, PN(n, PN_PRI_CTL), PRI_CTL_RESET | RX_FLOW_PRI(rxpri) |
       TX_FLOW_PRI(txpri));
    wr(r, PN(n, PN_MAC_CONTROL), MAC_UP | MAC_TX_FLOW |
       (rxpri ? MAC_RX_FLOW : 0));
}

/* Frames from port @n take priority @pri (PORT_VLAN PRI, the maps 1:1) */
static void use_pri(Rig *r, unsigned n, unsigned pri)
{
    wr(r, PN(n, PN_PORT_VLAN), SW_VID | (pri << 13));
}

/*
 * Write priority @pri's field of the L/H pair at @off of port @n (or the
 * CPSW_NU pair when @n is 0): @v there, @other in every other field
 */
static void pri_word(Rig *r, unsigned n, uint32_t off, unsigned pri,
                     uint32_t v, uint32_t other)
{
    uint32_t base = n ? PN(n, off) : off;

    for (unsigned h = 0; h < 2; h++) {
        uint32_t w = 0;

        for (unsigned k = 0; k < 4; k++) {
            w |= (h * 4 + k == pri ? v : other) << (8 * k);
        }
        wr(r, base + 4 * h, w);
    }
}

/*
 * 12.2.2.3.6.14.1 with port @dst as the destination and @src receiving,
 * on priority @pri: TX_BLK_CNT counts the blocks of the frames waiting
 * in @dst's transmit FIFO (a 1500-byte frame 2, a 60-byte one 1); a
 * frame for @dst triggers @pri on @src once @dst's count reaches
 * TX_D_THRESH_SET (the count before the frame is added), cleared when it
 * falls to TX_D_THRESH_CLR. Then with @dst's outflow on @pri (a PFC
 * pause from its partner) TX_D_OFLOW_ADDVAL is added to both sums.
 */
static void check_destination(Rig *r, unsigned src, unsigned dst,
                              unsigned pri)
{
    uint16_t bit = 1u << pri;

    port_fc(r, src, bit, 0);
    port_fc(r, dst, 0, bit);
    use_pri(r, src, pri);
    pri_word(r, dst, PN_TX_D_SET_L, pri, 2, 0x1f);
    pri_word(r, dst, PN_TX_D_CLR_L, pri, 0, 0);
    send_pause(r, dst, 1, 0, 0xffff);                   /* dst holds */
    send_bcast(r, src, 1500);
    g_assert_cmphex(rd(r, PN(dst, PN_BLK_CNT)), ==, 0x201);  /* 2 blocks */
    expect_no_pfc(r, src);                  /* 0 < 2 at its reception */
    send_bcast(r, src, 60);
    g_assert_cmphex(rd(r, PN(dst, PN_BLK_CNT)), ==, 0x301);
    expect_pfc(r, src, bit, 0xffff);        /* 2 >= 2 */
    g_assert_cmphex(rd(r, PN(src, PN_MAC_RXN_PAUSETIMER(pri))), ==, 0xff00);
    drain(r);
    send_bcast(r, src, 60);                 /* still on: no new frame */
    expect_no_pfc(r, src);
    send_pause(r, dst, 1, 0, 0);            /* dst's frames go */
    g_assert_cmphex(rd(r, PN(dst, PN_BLK_CNT)), ==, 0x1);
    expect_pfc(r, src, bit, 0);             /* 0 <= 0: cleared */
    g_assert_cmphex(rd(r, PN(src, PN_MAC_RXN_PAUSETIMER(pri))), ==, 0);
    drain(r);

    /* the outflow add value: dst paused on @pri by PFC */
    pri_word(r, dst, PN_TX_D_SET_L, pri, 3, 0x1f);
    pri_word(r, dst, PN_TX_D_CLR_L, pri, 2, 0);
    pri_word(r, dst, PN_TX_D_ADDVAL_L, pri, 2, 0);
    send_pause(r, dst, 0x101, bit, 0xffff);
    send_bcast(r, src, 60);
    expect_no_pfc(r, src);                  /* 2 + 0 < 3 */
    g_assert_cmphex(rd(r, PN(dst, PN_BLK_CNT)), ==, 0x101);
    send_bcast(r, src, 60);
    expect_pfc(r, src, bit, 0xffff);        /* 2 + 1 >= 3 */
    drain(r);
    pri_word(r, dst, PN_TX_D_ADDVAL_L, pri, 0, 0);  /* 0 + 2 <= 2 */
    expect_pfc(r, src, bit, 0);
    send_pause(r, dst, 0x101, bit, 0);
    g_assert_cmphex(rd(r, PN(dst, PN_BLK_CNT)), ==, 0x1);
    drain(r);

    pri_word(r, dst, PN_TX_D_SET_L, pri, 0x1f, 0x1f);
    pri_word(r, dst, PN_TX_D_CLR_L, pri, 0, 0);
    use_pri(r, src, 0);
    port_fc(r, src, 0, 0);
    port_fc(r, dst, 0, 0);
}

/* Every port the destination, once on a priority of each register half */
static void test_destination(void)
{
    Rig r;

    rig_start(&r);
    g_assert_cmphex(rd(&r, PN(2, PN_BLK_CNT)), ==, 0x1);    /* reset */
    g_assert_cmphex(rd(&r, PN(2, PN_TX_D_SET_L)), ==, 0x1f1f1f1f);
    g_assert_cmphex(rd(&r, PN(2, PN_TX_D_ADDVAL_L)), ==, 0);
    for (unsigned d = 1; d <= 8; d++) {
        check_destination(&r, d == 1 ? 2 : 1, d, (d + 1) & 3);
        check_destination(&r, d == 1 ? 2 : 1, d, 4 + (d & 3));
    }
    rig_stop(&r);
}

/*
 * 12.2.2.3.6.14.2: the number of other Ethernet ports with an outflow on
 * a priority (a PFC pause running there) >= TX_G_OFLOW_THRESH_SET's field
 * triggers it on every other port with no receive traffic, until the
 * count falls to TX_G_OFLOW_THRESH_CLR's (the pause runs out); the
 * paused port's own outflow does not count.
 */
static void check_outflows(Rig *r, unsigned pri)
{
    uint16_t bit = 1u << pri;

    port_fc(r, 1, bit, 0);
    port_fc(r, 3, bit, 0);
    port_fc(r, 2, bit, bit);
    wr(r, NU_TX_G_OFLOW_SET, ~(0xeu << (4 * pri)));     /* 1 */
    wr(r, NU_TX_G_OFLOW_CLR, 0);
    expect_no_pfc(r, 1);
    send_pause(r, 2, 0x101, bit, 0x100);    /* 256 x 512 ns */
    expect_pfc(r, 1, bit, 0xffff);
    expect_pfc(r, 3, bit, 0xffff);
    expect_no_pfc(r, 2);
    qtest_clock_step(r->qts, 0x100 * 512 + 1000);
    expect_pfc(r, 1, bit, 0);
    expect_pfc(r, 3, bit, 0);
    expect_no_pfc(r, 2);

    /* threshold 2: one outflow is not enough; 3 and clear 1: two are */
    wr(r, NU_TX_G_OFLOW_SET, ~(0xdu << (4 * pri)));     /* 2 */
    send_pause(r, 2, 0x101, bit, 0x100);
    expect_no_pfc(r, 1);
    port_fc(r, 4, 0, bit);
    send_pause(r, 4, 0x101, bit, 0x200);
    expect_pfc(r, 1, bit, 0xffff);
    expect_pfc(r, 3, bit, 0xffff);
    wr(r, NU_TX_G_OFLOW_CLR, 1u << (4 * pri));          /* 1 */
    qtest_clock_step(r->qts, 0x100 * 512 + 1000);       /* port 2's ends */
    expect_pfc(r, 1, bit, 0);
    expect_pfc(r, 3, bit, 0);
    qtest_clock_step(r->qts, 0x100 * 512);
    expect_no_pfc(r, 1);
    wr(r, NU_TX_G_OFLOW_SET, 0xffffffff);
    wr(r, NU_TX_G_OFLOW_CLR, 0);
    for (unsigned n = 1; n <= 4; n++) {
        port_fc(r, n, 0, 0);
    }
}

static void test_outflows(void)
{
    Rig r;

    rig_start(&r);
    g_assert_cmphex(rd(&r, NU_TX_G_OFLOW_SET), ==, 0xffffffff);
    g_assert_cmphex(rd(&r, NU_TX_G_OFLOW_CLR), ==, 0);
    for (unsigned pri = 0; pri < 8; pri++) {
        check_outflows(&r, pri);
    }
    rig_stop(&r);
}

/*
 * 12.2.2.3.6.14.3: port @p's TX_BLK_CNT >= its TX_G_BUF_THRESH_SET field
 * of @pri triggers @pri on every other port, not on @p, until it falls
 * to TX_G_BUF_THRESH_CLR's.
 */
static void check_blocks_per_port(Rig *r, unsigned p, unsigned pri)
{
    unsigned a = p == 1 ? 2 : 1, b = p == 3 ? 4 : 3;
    uint16_t bit = 1u << pri;

    port_fc(r, a, bit, 0);
    port_fc(r, b, bit, 0);
    port_fc(r, p, bit, 0);
    pri_word(r, p, PN_TX_G_BUF_SET_L, pri, 2, 0x1f);
    pri_word(r, p, PN_TX_G_BUF_CLR_L, pri, 0, 0);
    send_pause(r, p, 1, 0, 0xffff);
    send_bcast(r, a, 60);
    expect_no_pfc(r, a);                    /* 1 block < 2 */
    send_bcast(r, a, 60);
    expect_pfc(r, a, bit, 0xffff);
    expect_pfc(r, b, bit, 0xffff);
    expect_no_pfc(r, p);
    drain(r);
    send_pause(r, p, 1, 0, 0);
    expect_pfc(r, a, bit, 0);
    expect_pfc(r, b, bit, 0);
    expect_no_pfc(r, p);
    drain(r);
    pri_word(r, p, PN_TX_G_BUF_SET_L, pri, 0x1f, 0x1f);
    port_fc(r, a, 0, 0);
    port_fc(r, b, 0, 0);
    port_fc(r, p, 0, 0);
}

static void test_blocks_per_port(void)
{
    Rig r;

    rig_start(&r);
    g_assert_cmphex(rd(&r, PN(2, PN_TX_G_BUF_SET_L)), ==, 0x1f1f1f1f);
    g_assert_cmphex(rd(&r, PN(2, PN_TX_G_BUF_CLR_L)), ==, 0);
    for (unsigned p = 1; p <= 8; p++) {
        check_blocks_per_port(&r, p, (p + 2) & 3);
        check_blocks_per_port(&r, p, 4 + ((p + 1) & 3));
    }
    rig_stop(&r);
}

/*
 * 12.2.2.3.6.14.4: the blocks of all transmit FIFOs >= CPSW
 * TX_G_BUF_THRESH_SET's field of @pri triggers @pri on every port with
 * PFC on it (port 2, whose FIFO it is, too), cleared at
 * TX_G_BUF_THRESH_CLR's; a port whose RX_FLOW_PRI lacks it sends nothing.
 */
static void check_blocks_total(Rig *r, unsigned pri)
{
    uint16_t bit = 1u << pri;

    port_fc(r, 1, bit, 0);
    port_fc(r, 2, bit, 0);
    port_fc(r, 3, bit, 0);
    port_fc(r, 4, bit ^ 0xff, 0);           /* every priority but @pri */
    use_pri(r, 1, pri ^ 1);                 /* the frames' priority: any */
    pri_word(r, 0, NU_TX_G_BUF_SET_L, pri, 3, 0xff);
    pri_word(r, 0, NU_TX_G_BUF_CLR_L, pri, 1, 0);
    send_pause(r, 2, 1, 0, 0xffff);
    send_pause(r, 3, 1, 0, 0xffff);
    send_bcast(r, 1, 60);                   /* 2 blocks: ports 2 and 3 */
    expect_no_pfc(r, 1);
    send_bcast(r, 1, 60);                   /* 4 >= 3 */
    expect_pfc(r, 1, bit, 0xffff);
    expect_pfc(r, 2, bit, 0xffff);
    expect_pfc(r, 3, bit, 0xffff);
    expect_no_pfc(r, 4);
    drain(r);
    send_pause(r, 2, 1, 0, 0);              /* 2: between, stays on */
    expect_no_pfc(r, 1);
    send_pause(r, 3, 1, 0, 0);              /* 0 <= 1: cleared */
    expect_pfc(r, 1, bit, 0);
    expect_pfc(r, 2, bit, 0);
    expect_pfc(r, 3, bit, 0);
    expect_no_pfc(r, 4);
    drain(r);
    pri_word(r, 0, NU_TX_G_BUF_SET_L, pri, 0xff, 0xff);
    pri_word(r, 0, NU_TX_G_BUF_CLR_L, pri, 0, 0);
    use_pri(r, 1, 0);
    for (unsigned n = 1; n <= 4; n++) {
        port_fc(r, n, 0, 0);
    }
}

static void test_blocks_total(void)
{
    Rig r;

    rig_start(&r);
    g_assert_cmphex(rd(&r, NU_TX_G_BUF_SET_L), ==, 0xffffffff);
    g_assert_cmphex(rd(&r, NU_TX_G_BUF_SET_L + 4), ==, 0xffffffff);
    for (unsigned pri = 0; pri < 8; pri++) {
        check_blocks_total(&r, pri);
    }
    rig_stop(&r);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-k3-cpsw9g-pfc/destination", test_destination);
    qtest_add_func("/ti-k3-cpsw9g-pfc/outflows", test_outflows);
    qtest_add_func("/ti-k3-cpsw9g-pfc/blocks-per-port", test_blocks_per_port);
    qtest_add_func("/ti-k3-cpsw9g-pfc/blocks-total", test_blocks_total);
    return g_test_run();
}
