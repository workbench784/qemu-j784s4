/*
 * Independent CPSW tests: the switching harness shared by
 * cpsw-indep-switch-test.c and cpsw-indep-ale-test.c.  Frames enter and
 * leave through socket netdevs on the ports (-nic order: MCU_CPSW0,
 * CPSW1, then CPSW9G ports 1-8).  From TI's documents only
 * (cpsw-indep-common.h lists them).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef CPSW_INDEP_SW_H
#define CPSW_INDEP_SW_H

#include "cpsw-indep-common.h"
#include "qemu/bswap.h"
#include <sys/socket.h>

#define NSLOT 10                /* -nic slots */
#define SLOT_MCU 0
#define SLOT_CPSW1 1
#define SLOT_9G(p) (1 + (p))    /* 9G port p (1-8) */

typedef struct Sw {
    QTestState *qts;
    int fd[NSLOT];              /* test side of each socket, or -1 */
    uint64_t base;
} Sw;

#define MODEL_DISAGREES(...) do {                                       \
        g_autofree char *_m = g_strdup_printf(__VA_ARGS__);              \
        g_test_message("%s", _m);                                        \
        g_test_incomplete(_m);                                           \
    } while (0)

/* Check a model behaviour; on failure end the case as a disagreement. */
#define EXPECT(sw, cond, ...) do {                                      \
        if (!(cond)) {                                                   \
            g_autofree char *_e = g_strdup_printf(__VA_ARGS__);          \
            sw_end(sw);                                                  \
            g_test_message("%s", _e);                                    \
            g_test_incomplete(_e);                                       \
            return;                                                      \
        }                                                                \
    } while (0)

static inline uint64_t ale(Sw *sw)
{
    return sw->base + ALE_OFF;
}

static inline uint32_t pstat(Sw *sw, int port, uint32_t off)
{
    return rd(sw->qts, sw->base + STAT_OFF(port) + off);
}

/* Start the machine with socket netdevs on the slots in mask. */
static inline void sw_start(Sw *sw, uint64_t base, unsigned mask, const char *mprops)
{
    g_autoptr(GString) cmd = g_string_new("-machine j784s4-evm");
    int sv[2];

    /*
     * CPSW9G ports 1-4 get a PHY each (the machine's port properties):
     * without a PHY and link a port passes no traffic, as on the board.
     */
    if (!mprops && base == CPSW9G_BASE) {
        mprops = ",cpsw9g-port1-phy=dp83867,cpsw9g-port1-phy-addr=0,"
                 "cpsw9g-port2-phy=dp83867,cpsw9g-port2-phy-addr=1,"
                 "cpsw9g-port3-phy=dp83867,cpsw9g-port3-phy-addr=2,"
                 "cpsw9g-port4-phy=dp83867,cpsw9g-port4-phy-addr=3";
    }
    g_string_append_printf(cmd, "%s -m 4G -nodefaults", mprops ? mprops : "");
    for (int i = 0; i < NSLOT; i++) {
        sw->fd[i] = -1;
        if (mask & (1u << i)) {
            g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
            sw->fd[i] = sv[0];
            g_string_append_printf(cmd, " -nic socket,id=nic%d,fd=%d", i,
                                   sv[1]);
        } else {
            g_string_append_printf(cmd, " -nic hubport,id=nic%d,hubid=%d", i,
                                   60 + i);
        }
    }
    sw->base = base;
    sw->qts = qtest_init(cmd->str);
}

static inline void sw_end(Sw *sw)
{
    qtest_quit(sw->qts);
    for (int i = 0; i < NSLOT; i++) {
        if (sw->fd[i] >= 0) {
            close(sw->fd[i]);
        }
    }
}

/*
 * 12.2.2.4.1 programming steps 5-10 for switching between Ethernet ports:
 * MACs enabled (GMII_EN, full duplex, gigabit), statistics on, ALE table
 * cleared and the ALE enabled, every port in the forwarding state.
 */
static inline void sw_setup(Sw *sw, int nports, uint32_t alectl)
{
    QTestState *qts = sw->qts;

    wr(qts, sw->base + NU_OFF + NU_CONTROL, NU_CTL_P0_ENABLE |
        NU_CTL_P0_RX_PAD);
    wr(qts, sw->base + NU_OFF + NU_STAT_PORT_EN, 0x1ff);
    for (int p = 1; p <= nports; p++) {
        wr(qts, sw->base + PN_OFF(p) + PN_MAC_CONTROL,
           MACCTL_GMII_EN | MACCTL_FULLDUPLEX | MACCTL_GIG);
    }
    wr(qts, ale(sw) + ALE_CONTROL, ALE_CLEAR_TABLE);
    for (int i = 0; i < 100 && (rd(qts, ale(sw) + ALE_CONTROL) &
                                ALE_CLEAR_TABLE); i++) {
        tick(qts, 10000);
    }
    wr(qts, ale(sw) + ALE_CONTROL, ALE_ENABLE | alectl);
    for (int p = 0; p <= nports; p++) {
        wr(qts, ale(sw) + ALE_PORTCTL(p), PORTSTATE_FORWARD);
    }
    tick(qts, 10000000);
}

static inline void mac(uint8_t *m, uint8_t a, uint8_t b)
{
    m[0] = a; m[1] = 0x11; m[2] = 0x22; m[3] = 0x33; m[4] = 0x44; m[5] = b;
}

/* An Ethernet frame (no FCS, as QEMU's backends carry it). */
static inline size_t frame(uint8_t *f, const uint8_t *da, const uint8_t *sa,
                    int vid, int pcp, uint16_t type, size_t len)
{
    size_t o = 12;

    memset(f, 0, len);
    memcpy(f, da, 6);
    memcpy(f + 6, sa, 6);
    if (vid >= 0) {
        stw_be_p(f + 12, 0x8100);
        stw_be_p(f + 14, (pcp << 13) | vid);
        o = 16;
    }
    stw_be_p(f + o, type);
    for (size_t i = o + 2; i < len; i++) {
        f[i] = i;
    }
    return len;
}

static inline void sw_send(Sw *sw, int slot, const uint8_t *f, size_t len)
{
    uint32_t be = cpu_to_be32(len);

    g_assert_cmpint(send(sw->fd[slot], &be, 4, 0), ==, 4);
    g_assert_cmpint(send(sw->fd[slot], f, len, 0), ==, (ssize_t)len);
    for (int i = 0; i < 20; i++) {
        tick(sw->qts, 100000);
    }
}

/* Returns the length of a frame the machine sent on slot, or -1. */
static inline int sw_recv(Sw *sw, int slot, uint8_t *buf, size_t max)
{
    uint32_t be;
    ssize_t n;

    for (int i = 0; i < 50; i++) {
        n = recv(sw->fd[slot], &be, 4, MSG_DONTWAIT);
        if (n == 4) {
            uint32_t len = be32_to_cpu(be);
            g_assert_cmpuint(len, <=, max);
            n = recv(sw->fd[slot], buf, len, MSG_WAITALL);
            g_assert_cmpint(n, ==, len);
            return len;
        }
        tick(sw->qts, 100000);
    }
    return -1;
}

static inline void sw_drain(Sw *sw)
{
    uint8_t b[2048];
    for (int s = 0; s < NSLOT; s++) {
        if (sw->fd[s] >= 0) {
            while (sw_recv(sw, s, b, sizeof(b)) >= 0) {
                ;
            }
        }
    }
}

/* ALE table access (12.2.2.3.6.1.9, sheet 71 ALE_TBLCTL/TBLWx). */
static inline void ale_read(Sw *sw, int idx, uint32_t w[3])
{
    wr(sw->qts, ale(sw) + ALE_TBLCTL, idx);
    w[0] = rd(sw->qts, ale(sw) + ALE_TBLW0);
    w[1] = rd(sw->qts, ale(sw) + ALE_TBLW1);
    w[2] = rd(sw->qts, ale(sw) + ALE_TBLW2);
}

static inline void ale_write(Sw *sw, int idx, const uint32_t w[3])
{
    wr(sw->qts, ale(sw) + ALE_TBLW0, w[0]);
    wr(sw->qts, ale(sw) + ALE_TBLW1, w[1]);
    wr(sw->qts, ale(sw) + ALE_TBLW2, w[2]);
    wr(sw->qts, ale(sw) + ALE_TBLCTL, TBLCTL_WRITE | idx);
}

/* 9G unicast address entry, Table 12-151 (bits 74:0). */
static inline void ale_ucast(uint32_t w[3], const uint8_t *m, int vid, int port,
                      bool block, bool secure, bool ageable, bool touch)
{
    w[0] = ldl_be_p(m + 2);
    w[1] = lduw_be_p(m) | ((vid > 0 ? vid : 0) << 16) |
           ((vid > 0 ? 3u : 1u) << 28) | ((uint32_t)ageable << 30) |
           ((uint32_t)touch << 31);
    w[2] = (secure ? 1 : 0) | (block ? 2 : 0) | (port << 2);
}

/* 9G multicast address entry, Table 12-150. */
static inline void ale_mcast(uint32_t w[3], const uint8_t *m, unsigned portmask,
                      bool super, int fwdstlvl)
{
    w[0] = ldl_be_p(m + 2);
    w[1] = lduw_be_p(m) | (1u << 28) | ((uint32_t)fwdstlvl << 30);
    w[2] = (super ? 2 : 0) | (portmask << 2);
}

/* 9G VLAN entry, Table 12-155 (third reading cpsw_ale.c:233-236). */
static inline void ale_vlan(uint32_t w[3], int vid, unsigned members,
                     unsigned untag, unsigned unreg, unsigned reg,
                     bool force_ingress)
{
    w[0] = members | (unreg << 12) | ((untag & 0xff) << 24);
    w[1] = (untag >> 8) | (reg << 4) | (vid << 16) | (2u << 28);
    w[2] = force_ingress ? 2 : 0;
}

static inline int addr_type(const uint32_t w[3])
{
    return (w[1] >> 28) & 3;
}

/* Index of the address entry for m, or -1 (scan of the 1024 entries). */
static inline int ale_find(Sw *sw, const uint8_t *m, uint32_t w[3])
{
    uint32_t lo = ldl_be_p(m + 2), hi = lduw_be_p(m);
    int n = (sw->base == CPSW9G_BASE) ? 1024 : 64;

    for (int i = 0; i < n; i++) {
        ale_read(sw, i, w);
        int t = addr_type(w);
        if ((t == 1 || t == 3) && w[0] == lo && (w[1] & 0xffff) == hi) {
            return i;
        }
    }
    return -1;
}

static const uint8_t bcast[6] G_GNUC_UNUSED = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

#endif
