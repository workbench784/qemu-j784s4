/*
 * J784S4 NAVSS behaviours of TRM SPRUJ52E 10.2.4 (ring accelerator) and
 * 10.2.5 (proxy) that the earlier lists had no row or case for: rows N5
 * and N8 of TRM 10.2.
 *
 * Written from TI's documents: the TRM sections each case names, Table
 * 2-1 (addresses) and the register workbook J784S4_Registers_Public_20250808
 * (sheets 193 and 201: offsets and fields).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* NAVSS0 ring accelerator and proxy (Table 2-1) */
#define RA_CFG          0x31080000ULL       /* + 0x100 a ring (sheet 201) */
#define RA_RT           0x3c000000ULL       /* + 0x1000 a ring */
#define RA_FIFO         0x38000000ULL       /* + 0x1000 a ring */
#define PX_TGT          0x33000000ULL       /* + 0x1000 a proxy (sheet 193) */
#define RING            600                 /* a ring TISCI gives nobody here */

enum { QM_MSG = 1 };
enum { ES4 = 0, ES16 = 2 };
enum { PX_HEAD = 0, PX_TAIL = 1 };

#define MEM(i)          (0x90000000ULL + (uint64_t)(i) * 0x2000)

static QTestState *qts;

static uint32_t rd(uint64_t a) { return qtest_readl(qts, a); }
static void wr(uint64_t a, uint32_t v) { qtest_writel(qts, a, v); }

static uint64_t r_cfg(uint32_t r) { return RA_CFG + 0x100ULL * r; }
static uint64_t r_rt(uint32_t r) { return RA_RT + 0x1000ULL * r; }
static uint64_t r_fifo(uint32_t r) { return RA_FIFO + 0x1000ULL * r; }

/* RING_BA_LO/HI, RING_SIZE (QMODE 31:30, ELSIZE 26:24, ELCNT) */
static void ring_setup(uint32_t r, uint64_t ba, int mode, int es,
                       uint32_t count)
{
    wr(r_cfg(r) + 0x40, (uint32_t)ba);
    wr(r_cfg(r) + 0x44, (uint32_t)(ba >> 32) & 0xffff);
    wr(r_cfg(r) + 0x48, ((uint32_t)mode << 30) | ((uint32_t)es << 24) |
       count);
}

static uint32_t ring_occ(uint32_t r) { return rd(r_rt(r) + 0x18); }

/* 4-byte elements, right justified in the 512-byte spaces (Table 10-121) */
static void push_tail(uint32_t r, uint32_t v) { wr(r_fifo(r) + 0x3fc, v); }
static uint32_t pop_head(uint32_t r) { return rd(r_fifo(r) + 0x1fc); }

/* proxy p: PROXY_CTL at 0 (ELSIZE 26:24, MODE 17:16, QUEUE 15:0), the
 * message at 0x200, ending on the space's last byte (10.2.5.2.5) */
static uint64_t px(int p) { return PX_TGT + 0x1000ULL * p; }

static void px_ctl(int p, uint32_t q, int mode, int es)
{
    wr(px(p), ((uint32_t)es << 24) | ((uint32_t)mode << 16) | q);
}

static uint64_t px_data(int p, int bytes, int word)
{
    return px(p) + 0x200 + 512 - bytes + 4 * word;
}

static uint32_t px_error(int p) { return rd(px(p) + 4) >> 31; }

/*
 * TRM 10.2.4.2.2.1.2: in messaging mode every access goes through the
 * ring accelerator, so the accesses of different masters to one queue are
 * kept in one order: pushes by the CPU's own window and by a proxy come
 * out, through either path, in the order they were pushed.
 */
static void test_msg_order_masters(void)
{
    uint32_t r = RING;

    qts = qtest_init("-machine j784s4-evm");
    ring_setup(r, MEM(0), QM_MSG, ES4, 8);
    px_ctl(20, r, PX_TAIL, ES4);
    px_ctl(21, r, PX_HEAD, ES4);

    push_tail(r, 0x11);
    wr(px_data(20, 4, 0), 0x22);        /* the last byte: the proxy pushes */
    push_tail(r, 0x33);
    wr(px_data(20, 4, 0), 0x44);
    g_assert_cmpuint(ring_occ(r), ==, 4);

    g_assert_cmphex(rd(px_data(21, 4, 0)), ==, 0x11);
    g_assert_cmphex(pop_head(r), ==, 0x22);
    g_assert_cmphex(rd(px_data(21, 4, 0)), ==, 0x33);
    g_assert_cmphex(pop_head(r), ==, 0x44);
    g_assert_cmpuint(ring_occ(r), ==, 0);
    g_assert_cmpuint(px_error(20), ==, 0);
    g_assert_cmpuint(px_error(21), ==, 0);
    qtest_quit(qts);
}

/*
 * TRM 10.2.5.2: the proxy lets a host that makes only small accesses
 * (8 bytes at most) build and read a message the target takes in one
 * burst: a 16-byte element written as two 8-byte stores reaches the ring
 * as one element only at the last store, and a 16-byte element popped by
 * the proxy is read back as four 4-byte loads with one pop.
 */
static void test_proxy_small_accesses(void)
{
    uint32_t r = RING;

    qts = qtest_init("-machine j784s4-evm");
    ring_setup(r, MEM(0), QM_MSG, ES16, 8);
    px_ctl(22, r, PX_TAIL, ES16);
    qtest_writeq(qts, px_data(22, 16, 0), 0x0000000200000001ULL);
    g_assert_cmpuint(ring_occ(r), ==, 0);   /* nothing reaches the target */
    qtest_writeq(qts, px_data(22, 16, 2), 0x0000000400000003ULL);
    g_assert_cmpuint(ring_occ(r), ==, 1);   /* one element, whole */
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(qtest_readl(qts, MEM(0) + 4 * i), ==, i + 1);
    }

    px_ctl(23, r, PX_HEAD, ES16);
    g_assert_cmphex(rd(px_data(23, 16, 0)), ==, 1);
    g_assert_cmpuint(ring_occ(r), ==, 0);   /* the first read popped it */
    g_assert_cmphex(rd(px_data(23, 16, 1)), ==, 2);
    g_assert_cmphex(rd(px_data(23, 16, 2)), ==, 3);
    g_assert_cmphex(rd(px_data(23, 16, 3)), ==, 4);
    g_assert_cmpuint(px_error(22), ==, 0);
    g_assert_cmpuint(px_error(23), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-navss-t2-behav/ring/msg-order-masters",
                   test_msg_order_masters);
    qtest_add_func("/j784s4-navss-t2-behav/proxy/small-accesses",
                   test_proxy_small_accesses);
    return g_test_run();
}
