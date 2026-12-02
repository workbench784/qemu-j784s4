/*
 * QTests for the TI K3 CPSW9G (main_cpsw0, 0x0c000000, register workbook
 * sheet 70 "cpsw_9xuss_j7am0") per-port registers on every MAC port 1-8
 * and the host port: their resets and write masks, Energy Efficient
 * Ethernet per port (TRM SPRUJ52E 12.2.2.3.6.15, 12.2.1.2.6.14), the
 * transmit rate limits PRI_CIR/PRI_EIR (12.2.1.2.6.6.2), emulation
 * suspend per port (MAC_EMCONTROL, 12.2.2.3.6.17) and the CPSGMII blocks
 * of ports 1-8 in loopback (12.2.1.1.1); the resets and write masks of
 * the registers it keeps without behaviour (SS, CPSGMII DIAG, PCSR, the
 * FIFO block and threshold words: /stub-regs).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Frames go port to port through the ALE in switch mode (as
 * tests/qtest/ti-k3-cpsw-ports-test.c: VLAN 1, every MAC port a member,
 * broadcasts flooded), a -nic socket on each port. -nic order
 * (hw/arm/ti-j784s4.c): MCU_CPSW0, main CPSW1, CPSW9G ports 1-8; ports
 * 1-4 have no PHY on the EVM: fixed links (cpsw9g-portN-phy=none).
 * CPPI_ICLK (ale-clock-hz) is the device default, 200 MHz.
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include <poll.h>
#include "libqtest.h"

#define CPSW9G              0x0c000000ULL
#define CPSW9G_PATH         "/machine/soc/main_cpsw0"
#define NPORT               8

#define SS_CONTROL          0x0000c
#define   SS_CTL_EEE_EN       (1u << 0)
#define NU_STAT_PORT_EN     0x20014
#define NU_EEE_PRESCALE     0x2002c

#define P0(off)             (0x21000 + (off))
/* port n's CPSW_NU ETH_MAC block (sheet 70 0x22000 + 0x1000 (n - 1)) */
#define PN(n, off)          (0x22000 + 0x1000 * ((n) - 1) + (off))
#define PN_PORT_VLAN        0x014
#define PN_IDLE2LPI         0x030
#define PN_LPI2WAKE         0x034
#define PN_EEE_STATUS       0x038
#define PN_PRI_CIR(j)       (0x140 + 4 * (j))
#define PN_PRI_EIR(j)       (0x160 + 4 * (j))
#define PN_MAC_CONTROL      0x330
#define   MAC_UP              0xa1    /* GMII_EN | GIG | FULLDUPLEX */
#define PN_MAC_RX_PAUSETIMER 0x340
#define PN_MAC_RXN_PAUSETIMER(j) (0x350 + 4 * (j))
#define PN_MAC_EMCONTROL    0x3a0
#define   EM_FREE             (1u << 0)
#define   EM_SOFT             (1u << 1)
#define PN_MAC_PORT_CONFIG  0x3a8

/* EEE_STATUS (sheet 70): reset, idle count, LPI, wake with a frame held */
#define EEE_P0_RESET        0x60
#define EEE_PN_RESET        0x62
#define EEE_PN_WAIT         0x63
#define EEE_PN_LPI          0x76
#define EEE_PN_HELD         0x3a

/* port n's CPSGMII block (sheet 70 0x100 n) */
#define SGMII(n, off)       (0x100 * (n) + (off))
#define SG_IDVER            0x00
#define SG_SOFT_RESET       0x04
#define SG_CONTROL          0x10
#define   SG_AN_ENABLE        (1u << 0)
#define   SG_AN_RESTART       (1u << 1)
#define   SG_NP_LOADED        (1u << 3)
#define   SG_LOOPBACK         (1u << 4)
#define SG_STATUS           0x14
#define   SG_ST_LINK          (1u << 0)
#define   SG_ST_AN_COMPLETE   (1u << 2)
#define SG_MR_ADV_ABILITY   0x18
#define SG_MR_NP_TX         0x1c
#define SG_MR_LP_ADV_ABILITY 0x20
#define SG_MR_LP_NP_RX      0x24

#define STATS(n)            (0x3a000 + 0x200 * (n))
#define ST_RXGOOD           0x00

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

#define WAIT_S              60

typedef struct Rig {
    QTestState *qts;
    int fd[NPORT + 1];          /* test side of port n's socket */
    uint32_t good[NPORT + 1];   /* RXGOOD expected on port n */
} Rig;

static uint32_t rd(Rig *r, uint32_t off)
{
    return qtest_readl(r->qts, CPSW9G + off);
}

static void wr(Rig *r, uint32_t off, uint32_t v)
{
    qtest_writel(r->qts, CPSW9G + off, v);
}

/* The register at @off reads @val within a wall-time deadline (frames
 * through a -nic socket run on QEMU's main loop, not in virtual time). */
static void wait_reg(Rig *r, uint32_t off, uint32_t val)
{
    gint64 end = g_get_monotonic_time() + WAIT_S * G_TIME_SPAN_SECOND;

    while (rd(r, off) != val && g_get_monotonic_time() < end) {
        g_usleep(1000);
    }
    g_assert_cmphex(rd(r, off), ==, val);
}

static void rig_start(Rig *r)
{
    g_autoptr(GString) a = g_string_new("-machine j784s4-evm"
                                        " -nic user,id=mcunet"
                                        " -nic user,id=mainnet");
    int sv[NPORT + 1][2];

    memset(r, 0, sizeof(*r));
    for (unsigned n = 1; n <= NPORT; n++) {
        g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv[n]), ==, 0);
        r->fd[n] = sv[n][0];
        g_string_append_printf(a, " -nic socket,id=c9p%u,fd=%d", n,
                               sv[n][1]);
    }
    g_string_append(a, " -machine cpsw9g-port1-phy=none,"
                    "cpsw9g-port2-phy=none,cpsw9g-port3-phy=none,"
                    "cpsw9g-port4-phy=none");
    r->qts = qtest_init(a->str);
    for (unsigned n = 1; n <= NPORT; n++) {
        close(sv[n][1]);
    }
}

static void rig_stop(Rig *r)
{
    qtest_quit(r->qts);
    for (unsigned n = 1; n <= NPORT; n++) {
        close(r->fd[n]);
    }
}

/*
 * The next frame out of port @n into @f (at most @size bytes): its length,
 * or -1 when none came within @ms of wall time.
 */
static int sock_recv(Rig *r, unsigned n, uint8_t *f, size_t size, int ms)
{
    struct pollfd pfd = { .fd = r->fd[n], .events = POLLIN };
    uint8_t hdr[4];
    uint32_t len;

    if (poll(&pfd, 1, ms) != 1) {
        return -1;
    }
    g_assert_cmpint(read(r->fd[n], hdr, 4), ==, 4);
    len = ldl_be_p(hdr);
    g_assert_cmpuint(len, <=, size);
    g_assert_cmpint(read(r->fd[n], f, len), ==, len);
    return len;
}

/* Drop whatever the CPSW sent out of every port. */
static void drain(Rig *r)
{
    uint8_t b[2100];

    for (unsigned n = 1; n <= NPORT; n++) {
        while (sock_recv(r, n, b, sizeof(b), 0) >= 0) {
            /* dropped */
        }
    }
}

/* A 60-byte broadcast from port @n's wire, tagged @tag in byte 14. */
static void send_tag(Rig *r, unsigned n, uint8_t tag)
{
    uint8_t b[4 + 60] = { 0 };

    stl_be_p(b, 60);
    memset(b + 4, 0xff, 6);
    b[4 + 6] = 0x02;
    b[4 + 11] = n;
    stw_be_p(b + 4 + 12, 0x88b5);
    b[4 + 14] = tag;
    g_assert_cmpint(write(r->fd[n], b, sizeof(b)), ==, sizeof(b));
}

/* Send a tagged frame into port @n that counts as good, wait for it. */
static void send_good(Rig *r, unsigned n, uint8_t tag)
{
    send_tag(r, n, tag);
    r->good[n]++;
    wait_reg(r, STATS(n) + ST_RXGOOD, r->good[n]);
}

/* Port @n sends the frame tagged @tag next (within the wall deadline). */
static void expect_tag(Rig *r, unsigned n, uint8_t tag)
{
    uint8_t b[2100];

    g_assert_cmpint(sock_recv(r, n, b, sizeof(b), WAIT_S * 1000), ==, 60);
    g_assert_cmphex(b[14], ==, tag);
}

/* Port @n has sent nothing (a held frame needs virtual time). */
static void expect_none(Rig *r, unsigned n)
{
    uint8_t b[2100];

    g_assert_cmpint(sock_recv(r, n, b, sizeof(b), 50), <, 0);
}

static void set_bits(uint32_t *e, unsigned start, unsigned bits, uint32_t v)
{
    for (unsigned i = 0; i < bits; i++) {
        unsigned b = start + i;

        e[b / 32] = (e[b / 32] & ~(1u << (b % 32))) |
                    (((v >> i) & 1) << (b % 32));
    }
}

/* Switch mode as TI's Linux sets it: VLAN 1, every MAC port a member. */
static void switch_all(Rig *r)
{
    uint32_t e[3] = { 0 };
    uint32_t members = (1u << (NPORT + 1)) - 2;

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
    for (unsigned n = 1; n <= NPORT; n++) {
        wr(r, PN(n, PN_PORT_VLAN), SW_VID);
        wr(r, ALE_PORTCTL(n), PORT_FWD);
        wr(r, PN(n, PN_MAC_CONTROL), MAC_UP);
    }
}

/* @off resets to @rst, keeps the bits of @mask, reads back 0 after 0 */
static void check_rw(Rig *r, uint32_t off, uint32_t rst, uint32_t mask)
{
    g_assert_cmphex(rd(r, off), ==, rst);
    wr(r, off, 0xffffffff);
    g_assert_cmphex(rd(r, off), ==, mask);
    wr(r, off, 0);
    g_assert_cmphex(rd(r, off), ==, 0);
}

/*
 * Resets and write masks (sheet 70) of every MAC port's IDLE2LPI,
 * LPI2WAKE (23:0), EEE_STATUS (read-only, 62h), PRI_CIR_j/PRI_EIR_j
 * (27:0), MAC_RX_PAUSETIMER and MAC_RXN_PAUSETIMER_j (15:0, stored while
 * no flow control request is out), MAC_EMCONTROL (SOFT, FREE) and the
 * read-only MAC_PORT_CONFIG (310h on ports 1-2: IET, XGMII, 16 InterVLAN
 * routes; 208h on ports 3-8: IET, 8 routes); the host port's IDLE2LPI,
 * LPI2WAKE, EEE_STATUS (60h) and PRI_CIR_j/PRI_EIR_j; NU EEE_PRESCALE
 * (11:0).
 */
static void test_resets(void)
{
    Rig r;

    rig_start(&r);
    for (unsigned n = 1; n <= NPORT; n++) {
        uint32_t cfg = n <= 2 ? 0x310 : 0x208;

        check_rw(&r, PN(n, PN_IDLE2LPI), 0, 0xffffff);
        check_rw(&r, PN(n, PN_LPI2WAKE), 0, 0xffffff);
        g_assert_cmphex(rd(&r, PN(n, PN_EEE_STATUS)), ==, EEE_PN_RESET);
        wr(&r, PN(n, PN_EEE_STATUS), 0xffffffff);
        g_assert_cmphex(rd(&r, PN(n, PN_EEE_STATUS)), ==, EEE_PN_RESET);
        for (unsigned j = 0; j < 8; j++) {
            check_rw(&r, PN(n, PN_PRI_CIR(j)), 0, 0xfffffff);
            check_rw(&r, PN(n, PN_PRI_EIR(j)), 0, 0xfffffff);
            check_rw(&r, PN(n, PN_MAC_RXN_PAUSETIMER(j)), 0, 0xffff);
        }
        check_rw(&r, PN(n, PN_MAC_RX_PAUSETIMER), 0, 0xffff);
        check_rw(&r, PN(n, PN_MAC_EMCONTROL), 0, 0x3);
        g_assert_cmphex(rd(&r, PN(n, PN_MAC_PORT_CONFIG)), ==, cfg);
        wr(&r, PN(n, PN_MAC_PORT_CONFIG), 0);
        g_assert_cmphex(rd(&r, PN(n, PN_MAC_PORT_CONFIG)), ==, cfg);
    }
    check_rw(&r, P0(PN_IDLE2LPI), 0, 0xffffff);
    check_rw(&r, P0(PN_LPI2WAKE), 0, 0xffffff);
    g_assert_cmphex(rd(&r, P0(PN_EEE_STATUS)), ==, EEE_P0_RESET);
    for (unsigned j = 0; j < 8; j++) {
        check_rw(&r, P0(PN_PRI_CIR(j)), 0, 0xfffffff);
        check_rw(&r, P0(PN_PRI_EIR(j)), 0, 0xfffffff);
    }
    check_rw(&r, NU_EEE_PRESCALE, 0, 0xfff);
    rig_stop(&r);
}

/*
 * Energy Efficient Ethernet on every port (TRM 12.2.1.2.6.14): with
 * EEE_EN (SS CONTROL) and EEE_PRESCALE 100 (a count of 500 ns at
 * 200 MHz) each port counts its own IDLE2LPI (port n: 100 n counts,
 * 50 n us) before transmit LPI (EEE_STATUS WAIT_IDLE2LPI, then TX_LPI
 * and TX_FIFO_HOLD); a frame for a port in LPI waits its LPI2WAKE count
 * (2000 counts, 1 ms: TX_WAKE, TX_FIFO_HOLD, the FIFO not empty), then
 * goes and the idle count starts again. Receiving does not wake a port.
 */
static void test_eee(void)
{
    Rig r;

    rig_start(&r);
    switch_all(&r);
    wr(&r, NU_EEE_PRESCALE, 100);
    for (unsigned n = 1; n <= NPORT; n++) {
        wr(&r, PN(n, PN_IDLE2LPI), 100 * n);
        wr(&r, PN(n, PN_LPI2WAKE), 2000);
    }
    /* EEE_EN clear: no count */
    qtest_clock_step(r.qts, 1000000);
    for (unsigned n = 1; n <= NPORT; n++) {
        g_assert_cmphex(rd(&r, PN(n, PN_EEE_STATUS)), ==, EEE_PN_RESET);
    }
    wr(&r, SS_CONTROL, SS_CTL_EEE_EN);
    qtest_clock_step(r.qts, 25000);
    for (unsigned n = 1; n <= NPORT; n++) {
        /* 50 n - 25 us after EEE_EN: port n in LPI, n + 1 counting */
        qtest_clock_step(r.qts, 50000);
        g_assert_cmphex(rd(&r, PN(n, PN_EEE_STATUS)), ==, EEE_PN_LPI);
        if (n < NPORT) {
            g_assert_cmphex(rd(&r, PN(n + 1, PN_EEE_STATUS)), ==,
                            EEE_PN_WAIT);
        }
    }

    /* a broadcast into port 1: held on ports 2-8 for their wake */
    send_good(&r, 1, 0x11);
    g_assert_cmphex(rd(&r, PN(1, PN_EEE_STATUS)), ==, EEE_PN_LPI);
    for (unsigned n = 2; n <= NPORT; n++) {
        g_assert_cmphex(rd(&r, PN(n, PN_EEE_STATUS)), ==, EEE_PN_HELD);
        expect_none(&r, n);
    }
    qtest_clock_step(r.qts, 900000);
    for (unsigned n = 2; n <= NPORT; n++) {
        expect_none(&r, n);
    }
    qtest_clock_step(r.qts, 150000);
    for (unsigned n = 2; n <= NPORT; n++) {
        expect_tag(&r, n, 0x11);
        g_assert_cmphex(rd(&r, PN(n, PN_EEE_STATUS)), ==, EEE_PN_WAIT);
    }

    /* port 1 (still in LPI) the same, from port 2 */
    send_good(&r, 2, 0x12);
    g_assert_cmphex(rd(&r, PN(1, PN_EEE_STATUS)), ==, EEE_PN_HELD);
    expect_none(&r, 1);
    qtest_clock_step(r.qts, 1010000);   /* < its IDLE2LPI after it goes */
    expect_tag(&r, 1, 0x12);
    g_assert_cmphex(rd(&r, PN(1, PN_EEE_STATUS)), ==, EEE_PN_WAIT);
    drain(&r);

    /* EEE_EN cleared: no count, no LPI */
    wr(&r, SS_CONTROL, 0);
    for (unsigned n = 1; n <= NPORT; n++) {
        g_assert_cmphex(rd(&r, PN(n, PN_EEE_STATUS)), ==, EEE_PN_RESET);
    }
    rig_stop(&r);
}

/*
 * Transmit rate limits (TRM 12.2.1.2.6.6.2) on every port: switch
 * priority 0 with CIR 164 + EIR 164 sends at 200 MHz x 328 / 32768
 * = 2 Mbit/s; a 60-byte frame (64 with FCS, 84 with gap and preamble)
 * takes 336 us, so of two frames back to back the second leaves 336 us
 * after the first. CIR 0: no limit, whatever EIR.
 */
static void test_rate(void)
{
    Rig r;

    rig_start(&r);
    switch_all(&r);
    for (unsigned n = 1; n <= NPORT; n++) {
        wr(&r, PN(n, PN_PRI_CIR(0)), 164);
        wr(&r, PN(n, PN_PRI_EIR(0)), 164);
    }
    for (unsigned src = 1; src <= 2; src++) {
        unsigned lo = src == 1 ? 2 : 1, hi = src == 1 ? NPORT : 1;

        send_good(&r, src, 0x21);
        send_good(&r, src, 0x22);
        for (unsigned n = lo; n <= hi; n++) {
            expect_tag(&r, n, 0x21);
            expect_none(&r, n);
        }
        qtest_clock_step(r.qts, 300000);
        for (unsigned n = lo; n <= hi; n++) {
            expect_none(&r, n);
        }
        qtest_clock_step(r.qts, 50000);
        for (unsigned n = lo; n <= hi; n++) {
            expect_tag(&r, n, 0x22);
        }
        qtest_clock_step(r.qts, 1000000);
        drain(&r);
    }

    /* CIR 0: EIR alone limits nothing */
    for (unsigned n = 1; n <= NPORT; n++) {
        wr(&r, PN(n, PN_PRI_CIR(0)), 0);
    }
    send_good(&r, 1, 0x23);
    send_good(&r, 1, 0x24);
    for (unsigned n = 2; n <= NPORT; n++) {
        expect_tag(&r, n, 0x23);
        expect_tag(&r, n, 0x24);
    }
    rig_stop(&r);
}

/*
 * Emulation suspend per port (TRM 12.2.2.3.6.17, Table 12-168): with
 * EMUSUSP high, MAC_EMCONTROL SOFT 1 FREE 0 stops port n (frames from
 * its wire ignored and not counted, frames for it not sent); FREE 1, or
 * SOFT 0, or EMUSUSP low: normal. The other ports go on.
 */
static void test_emususp(void)
{
    Rig r;

    rig_start(&r);
    switch_all(&r);
    for (unsigned n = 1; n <= NPORT; n++) {
        wr(&r, PN(n, PN_MAC_EMCONTROL), EM_SOFT);
    }
    send_good(&r, 1, 0x30);                 /* EMUSUSP low: normal */
    for (unsigned n = 2; n <= NPORT; n++) {
        expect_tag(&r, n, 0x30);
    }
    for (unsigned n = 1; n <= NPORT; n++) {
        wr(&r, PN(n, PN_MAC_EMCONTROL), 0);
    }

    qtest_set_irq_in(r.qts, CPSW9G_PATH, "emususp", 0, 1);
    for (unsigned n = 1; n <= NPORT; n++) {
        unsigned m = n % NPORT + 1;

        wr(&r, PN(n, PN_MAC_EMCONTROL), EM_SOFT);
        /*
         * ignored, uncounted: read off the socket by the main loop with
         * send_good()'s qtest round trips below, before FREE is written
         */
        send_tag(&r, n, 0x40 + n);
        send_good(&r, m, 0x50 + n);         /* not sent on port n */
        expect_tag(&r, m % NPORT + 1, 0x50 + n);
        wr(&r, PN(n, PN_MAC_EMCONTROL), EM_SOFT | EM_FREE);
        send_good(&r, n, 0x60 + n);         /* FREE: normal */
        g_assert_cmpuint(rd(&r, STATS(n) + ST_RXGOOD), ==, r.good[n]);
        expect_tag(&r, m, 0x60 + n);
        wr(&r, PN(n, PN_MAC_EMCONTROL), 0);
        send_good(&r, m, 0x70 + n);         /* SOFT 0: normal */
        expect_tag(&r, n, 0x70 + n);
        drain(&r);
    }
    qtest_set_irq_in(r.qts, CPSW9G_PATH, "emususp", 0, 0);
    rig_stop(&r);
}

/*
 * The CPSGMII block of every port (sheet 70 0x100 n): IDVER; in
 * LOOPBACK (TRM 12.2.1.1.1) STATUS LINK, MR_AN_COMPLETE with
 * MR_AN_ENABLE, the partner words the block's own (MR_LP_ADV_ABILITY =
 * MR_ADV_ABILITY, MR_LP_NP_RX = MR_NP_TX with MR_NP_LOADED);
 * MR_AN_RESTART done at once; SOFT_RESET and RT_SOFT_RESET put the block
 * back to reset and read 0. LOCK (bit 4) is the SerDes lane's: masked.
 */
static void test_sgmii(void)
{
    Rig r;

    rig_start(&r);
    for (unsigned n = 1; n <= NPORT; n++) {
        g_assert_cmphex(rd(&r, SGMII(n, SG_IDVER)), ==, 0x4ec21102);
        check_rw(&r, SGMII(n, SG_MR_ADV_ABILITY), 0, 0xffff);
        check_rw(&r, SGMII(n, SG_MR_NP_TX), 0, 0xffff);
        g_assert_cmphex(rd(&r, SGMII(n, SG_CONTROL)), ==, 0);
        g_assert_cmphex(rd(&r, SGMII(n, SG_MR_LP_ADV_ABILITY)), ==, 0);
        g_assert_cmphex(rd(&r, SGMII(n, SG_MR_LP_NP_RX)), ==, 0);
        wr(&r, SGMII(n, SG_MR_ADV_ABILITY), 0x1000 + n);
        wr(&r, SGMII(n, SG_MR_NP_TX), 0x2000 + n);
        wr(&r, SGMII(n, SG_CONTROL),
           SG_LOOPBACK | SG_AN_RESTART | SG_AN_ENABLE);
        g_assert_cmphex(rd(&r, SGMII(n, SG_CONTROL)), ==,
                        SG_LOOPBACK | SG_AN_ENABLE);
        g_assert_cmphex(rd(&r, SGMII(n, SG_STATUS)) &
                        (SG_ST_LINK | SG_ST_AN_COMPLETE), ==,
                        SG_ST_LINK | SG_ST_AN_COMPLETE);
        g_assert_cmphex(rd(&r, SGMII(n, SG_MR_LP_ADV_ABILITY)), ==,
                        0x1000 + n);
        g_assert_cmphex(rd(&r, SGMII(n, SG_MR_LP_NP_RX)), ==, 0);
        wr(&r, SGMII(n, SG_CONTROL),
           SG_LOOPBACK | SG_NP_LOADED | SG_AN_ENABLE);
        g_assert_cmphex(rd(&r, SGMII(n, SG_MR_LP_NP_RX)), ==, 0x2000 + n);
        wr(&r, SGMII(n, SG_CONTROL), SG_LOOPBACK);   /* AN off */
        g_assert_cmphex(rd(&r, SGMII(n, SG_STATUS)) &
                        (SG_ST_LINK | SG_ST_AN_COMPLETE), ==, SG_ST_LINK);
        g_assert_cmphex(rd(&r, SGMII(n, SG_MR_LP_ADV_ABILITY)), ==, 0);
        g_assert_cmphex(rd(&r, SGMII(n, SG_MR_LP_NP_RX)), ==, 0);
    }
    for (unsigned n = 1; n <= NPORT; n++) {
        /* the other blocks keep theirs */
        g_assert_cmphex(rd(&r, SGMII(n, SG_MR_ADV_ABILITY)), ==, 0x1000 + n);
        wr(&r, SGMII(n, SG_SOFT_RESET), n & 1 ? 0x1 : 0x2);
        g_assert_cmphex(rd(&r, SGMII(n, SG_SOFT_RESET)), ==, 0);
        g_assert_cmphex(rd(&r, SGMII(n, SG_CONTROL)), ==, 0);
        g_assert_cmphex(rd(&r, SGMII(n, SG_MR_ADV_ABILITY)), ==, 0);
        g_assert_cmphex(rd(&r, SGMII(n, SG_MR_NP_TX)), ==, 0);
        if (n < NPORT) {
            g_assert_cmphex(rd(&r, SGMII(n + 1, SG_MR_ADV_ABILITY)), ==,
                            0x1000 + n + 1);
        }
    }
    rig_stop(&r);
}

/* @off is read-only: reads @val, before and after writes of all ones and 0 */
static void check_ro(Rig *r, uint32_t off, uint32_t val)
{
    g_assert_cmphex(rd(r, off), ==, val);
    wr(r, off, 0xffffffff);
    g_assert_cmphex(rd(r, off), ==, val);
    wr(r, off, 0);
    g_assert_cmphex(rd(r, off), ==, val);
}

typedef struct StubReg {
    uint32_t off;
    uint32_t reset;
    uint32_t mask;      /* TI's writable bits; 0: read-only (or W1C never set) */
} StubReg;

/* SS (sheet 70 0x0-0x84): kept only, no behaviour in TI's text */
static const StubReg ss_stubs[] = {
    { 0x004, 0, 0xffffffff },   /* SYNCE_COUNT_REG */
    { 0x008, 0, 0x3f },         /* SYNCE_MUX_REG */
    { 0x010, 0xff, 0xff },      /* SGMII_NON_FIBER_MODE_REG (9G: 8 bits) */
    { 0x014, 0, 0xff },         /* SERDES_RESET_ISO_REG */
    { 0x01c, 0, 0 },            /* SUBSSYSTEM_STATUS_REG */
    { 0x060, 0, 0x3 },          /* QSGMII_CONTROL_REG */
    { 0x080, 0x3, 0x17 },       /* SUBSYSTEM_USXGMII1_CONTROL */
    { 0x084, 0x3, 0x17 },       /* SUBSYSTEM_USXGMII2_CONTROL */
};

/* the USXGMII PCS, PCSR (0x2100-0x212c); RX_STATUS is checked apart */
static const StubReg pcsr_stubs[] = {
    { 0x2100, 0x100, 0x1ff },   /* PCSR_TX_CTL_REG: TX_DATAPATH_EN */
    { 0x2104, 0, 0 },           /* PCSR_TX_STATUS_REG (R/WC, never set) */
    { 0x2108, 0, 0x1ff },       /* PCSR_RX_CTL_REG */
    { 0x2110, 0, 0xffffffff },  /* PCSR_SEED_A_LO_REG */
    { 0x2114, 0, 0x3ffffff },   /* PCSR_SEED_A_HI_REG */
    { 0x2118, 0, 0xffffffff },  /* PCSR_SEED_B_LO_REG */
    { 0x211c, 0, 0x3ffffff },   /* PCSR_SEED_B_HI_REG */
    { 0x2120, 0, 0x3 },         /* PCSR_FEC_REG */
    { 0x2124, 0, 0x3 },         /* PCSR_CTL_REG */
    { 0x2128, 0, 0 },           /* PCSR_FEC_CNT_REG (R/WC, never set) */
    { 0x212c, 0, 0 },           /* PCSR_ERROR_FIFO_REG (R/WC, never set) */
};

/* CPSW_NU (0x20000): the FIFO, gap and rate words */
static const StubReg nu_stubs[] = {
    { 0x20018, 0, 0x1ff1f },            /* PTYPE_REG */
    { 0x20020, 0x3001, 0xf00f },        /* THRU_RATE_REG */
    { 0x20024, 0xb, 0x1f },             /* GAP_THRESH_REG */
    { 0x20028, 0x8, 0x7ff },            /* TX_START_WDS_REG */
    { 0x20030, 0xffffffff, 0xffffffff },/* TX_G_OFLOW_THRESH_SET_REG */
    { 0x20034, 0, 0xffffffff },         /* TX_G_OFLOW_THRESH_CLR_REG */
    { 0x20038, 0xffffffff, 0xffffffff },/* TX_G_BUF_THRESH_SET_L_REG */
    { 0x2003c, 0xffffffff, 0xffffffff },/* TX_G_BUF_THRESH_SET_H_REG */
    { 0x20040, 0, 0xffffffff },         /* TX_G_BUF_THRESH_CLR_L_REG */
    { 0x20044, 0, 0xffffffff },         /* TX_G_BUF_THRESH_CLR_H_REG */
};

/* the host port (0x21000): FIFO blocks and thresholds */
static const StubReg p0_stubs[] = {
    { 0x010, 1, 0 },                    /* BLK_CNT_REG */
    { 0x028, 0x01245678, 0xffffffff },  /* TX_BLKS_PRI_REG */
    { 0x180, 0x1f1f1f1f, 0x1f1f1f1f },  /* TX_D_THRESH_SET_L_REG */
    { 0x184, 0x1f1f1f1f, 0x1f1f1f1f },  /* TX_D_THRESH_SET_H_REG */
    { 0x188, 0, 0x1f1f1f1f },           /* TX_D_THRESH_CLR_L_REG */
    { 0x18c, 0, 0x1f1f1f1f },           /* TX_D_THRESH_CLR_H_REG */
    { 0x190, 0x1f1f1f1f, 0x1f1f1f1f },  /* TX_G_BUF_THRESH_SET_L_REG */
    { 0x194, 0x1f1f1f1f, 0x1f1f1f1f },  /* TX_G_BUF_THRESH_SET_H_REG */
    { 0x198, 0, 0x1f1f1f1f },           /* TX_G_BUF_THRESH_CLR_L_REG */
    { 0x19c, 0, 0x1f1f1f1f },           /* TX_G_BUF_THRESH_CLR_H_REG */
    { 0x320, 0, 0xffffffff },           /* HOST_BLKS_PRI_REG */
};

/* every MAC port's ETH_MAC block: FIFO, thresholds, back-off, gap */
static const StubReg pn_stubs[] = {
    { 0x010, 1, 0 },                    /* BLK_CNT_REG */
    { 0x028, 0x01245678, 0xffffffff },  /* TX_BLKS_PRI_REG */
    { 0x180, 0x1f1f1f1f, 0x1f1f1f1f },  /* TX_D_THRESH_SET_L_REG */
    { 0x184, 0x1f1f1f1f, 0x1f1f1f1f },  /* TX_D_THRESH_SET_H_REG */
    { 0x188, 0, 0x1f1f1f1f },           /* TX_D_THRESH_CLR_L_REG */
    { 0x18c, 0, 0x1f1f1f1f },           /* TX_D_THRESH_CLR_H_REG */
    { 0x190, 0x1f1f1f1f, 0x1f1f1f1f },  /* TX_G_BUF_THRESH_SET_L_REG */
    { 0x194, 0x1f1f1f1f, 0x1f1f1f1f },  /* TX_G_BUF_THRESH_SET_H_REG */
    { 0x198, 0, 0x1f1f1f1f },           /* TX_G_BUF_THRESH_CLR_L_REG */
    { 0x19c, 0, 0x1f1f1f1f },           /* TX_G_BUF_THRESH_CLR_H_REG */
    { 0x300, 0, 0x1f1f1f1f },           /* TX_D_OFLOW_ADDVAL_L_REG */
    { 0x304, 0, 0x1f1f1f1f },           /* TX_D_OFLOW_ADDVAL_H_REG */
    { 0x33c, 0, 0x7fff0000 },           /* MAC_BOFFTEST_REG */
    { 0x3a4, 0xc, 0xffff },             /* MAC_TX_GAP_REG */
};

static void check_stubs(Rig *r, uint32_t base, const StubReg *t, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (t[i].mask) {
            check_rw(r, base + t[i].off, t[i].reset, t[i].mask);
        } else {
            check_ro(r, base + t[i].off, t[i].reset);
        }
    }
}

/*
 * The CPSW9G registers the model keeps without behaviour (a stub: TI's
 * text gives none the model can show, or a FIFO/line the model does not
 * have): TI's resets and write masks (sheet 70) of the SS words
 * (SyncE, SGMII_NON_FIBER_MODE FFh 8 bits, SERDES_RESET_ISO, the
 * read-only SUBSSYSTEM_STATUS, QSGMII running disparity, USXGMII rate),
 * each CPSGMII block's DIAG words and partner ability outside loopback,
 * the USXGMII PCS (PCSR: RX_STATUS reads 0 but RX_BLOCK_LOCK, the R/WC
 * counts never set), the CPSW_NU FIFO/gap/rate words, the host port's
 * and every MAC port's FIFO block counts and thresholds, MAC_BOFFTEST and
 * MAC_TX_GAP.
 */
static void test_stub_regs(void)
{
    Rig r;

    rig_start(&r);
    check_stubs(&r, 0, ss_stubs, ARRAY_SIZE(ss_stubs));
    for (unsigned n = 1; n <= NPORT; n++) {
        check_rw(&r, SGMII(n, 0x40), 0, 0x1);           /* DIAG_CLEAR */
        check_rw(&r, SGMII(n, 0x44), 0, 0x73);          /* DIAG_CONTROL */
        check_ro(&r, SGMII(n, 0x48), 0);                /* DIAG_STATUS */
        check_ro(&r, SGMII(n, SG_MR_LP_ADV_ABILITY), 0);
    }
    check_stubs(&r, 0, pcsr_stubs, ARRAY_SIZE(pcsr_stubs));
    /* PCSR_RX_STATUS_REG: read-only; bit 30 follows a USXGMII port's link */
    g_assert_cmphex(rd(&r, 0x210c) & ~(1u << 30), ==, 0);
    wr(&r, 0x210c, 0xffffffff);
    g_assert_cmphex(rd(&r, 0x210c) & ~(1u << 30), ==, 0);
    check_stubs(&r, 0, nu_stubs, ARRAY_SIZE(nu_stubs));
    check_stubs(&r, P0(0), p0_stubs, ARRAY_SIZE(p0_stubs));
    for (unsigned n = 1; n <= NPORT; n++) {
        check_stubs(&r, PN(n, 0), pn_stubs, ARRAY_SIZE(pn_stubs));
        check_rw(&r, PN(n, 0x008), 0x1004, 0xffff);     /* MAX_BLKS */
        wr(&r, PN(n, 0x008), 0x1004);
    }
    rig_stop(&r);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-k3-cpsw9g-regs/resets", test_resets);
    qtest_add_func("/ti-k3-cpsw9g-regs/eee", test_eee);
    qtest_add_func("/ti-k3-cpsw9g-regs/rate", test_rate);
    qtest_add_func("/ti-k3-cpsw9g-regs/emususp", test_emususp);
    qtest_add_func("/ti-k3-cpsw9g-regs/sgmii", test_sgmii);
    qtest_add_func("/ti-k3-cpsw9g-regs/stub-regs", test_stub_regs);
    return g_test_run();
}
