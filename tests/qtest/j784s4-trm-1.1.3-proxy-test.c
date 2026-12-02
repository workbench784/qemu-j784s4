/*
 * J784S4 device-overview behaviours (TRM SPRUJ52E 1.1.3, Table 1-1
 * "Modules Allocation and Instances within Device Domains") that no
 * other case showed at TI's instance count: PROXY -/1/1: one ring proxy
 * in the MCU domain (MCU_NAVSS0_PROXY0) and one in the MAIN domain
 * (NAVSS0_PROXY0), each the front end of its own ring accelerator.
 *
 * Written from TI's documents: Table 1-1 (counts), Table 2-1 / 2-2
 * (addresses: NAVSS0_PROXY0_TARGET 0x33000000, NAVSS0_RINGACC0_CFG
 * 0x31080000, NAVSS0_RINGACC0_RT 0x3c000000; MCU_NAVSS0_PROXY0_TARGET
 * 0x2a500000, MCU_NAVSS0_RINGACC0_CFG 0x28440000, MCU_NAVSS0_RINGACC0_RT
 * 0x2b800000), TRM 10.2.5.2.1.1 Table 10-129 (proxy MODE: head 0, tail
 * 1) and the register workbook J784S4_Registers_Public_20250808 sheets
 * 192/193 (PROXY_CTL QUEUE 15:0, MODE 17:16, ELSIZE 26:24) and 200/201
 * (RING_BA_LO/HI, RING_SIZE QMODE/ELSIZE/ELCNT, RINGRT_OCC).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

typedef struct Nav {
    const char *name;
    uint64_t ra_cfg, ra_rt, px_tgt;
    uint32_t ring;      /* a ring in no TISCI allocation */
    int proxy;
    uint64_t mem;       /* scratch DDR for the ring */
} Nav;

static const Nav nav_main = {
    .name = "main",
    .ra_cfg = 0x31080000, .ra_rt = 0x3c000000, .px_tgt = 0x33000000,
    .ring = 600, .proxy = 30, .mem = 0x90000000ULL,
};

static const Nav nav_mcu = {
    .name = "mcu",
    .ra_cfg = 0x28440000, .ra_rt = 0x2b800000, .px_tgt = 0x2a500000,
    .ring = 200, .proxy = 10, .mem = 0x90010000ULL,
};

enum { QM_MSG = 1 };
enum { ES4 = 0 };
enum { MODE_HEAD = 0, MODE_TAIL = 1 };

static void ring_setup(QTestState *q, const Nav *n, uint32_t count)
{
    uint64_t c = n->ra_cfg + 0x100ULL * n->ring;

    qtest_writel(q, c + 0x40, (uint32_t)n->mem);
    qtest_writel(q, c + 0x44, (uint32_t)(n->mem >> 32) & 0xffff);
    qtest_writel(q, c + 0x48,
                 ((uint32_t)QM_MSG << 30) | ((uint32_t)ES4 << 24) | count);
}

static uint32_t ring_occ(QTestState *q, const Nav *n)
{
    return qtest_readl(q, n->ra_rt + 0x1000ULL * n->ring + 0x18);
}

static uint64_t px(const Nav *n)
{
    return n->px_tgt + 0x1000ULL * n->proxy;
}

static void px_ctl(QTestState *q, const Nav *n, int mode)
{
    qtest_writel(q, px(n), ((uint32_t)ES4 << 24) | ((uint32_t)mode << 16) |
                 n->ring);
}

/* the 4-byte message, right justified in the 512-byte data window */
static uint64_t px_data(const Nav *n)
{
    return px(n) + 0x200 + 512 - 4;
}

/*
 * Each domain's proxy is there at TI's address and reaches its own
 * ring accelerator: a tail push through the proxy lands on that
 * accelerator's ring (OCC 1, the element in the ring's memory), the other
 * domain's ring stays empty, and a head pop through the proxy returns
 * the element and empties the ring.
 */
static void test_proxy_instances(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    const Nav *navs[] = { &nav_main, &nav_mcu };

    for (int i = 0; i < 2; i++) {
        ring_setup(q, navs[i], 8);
        g_assert_cmpuint(ring_occ(q, navs[i]), ==, 0);
    }
    for (int i = 0; i < 2; i++) {
        const Nav *n = navs[i], *o = navs[1 - i];
        uint32_t v = 0x5a000000u | (uint32_t)i;

        px_ctl(q, n, MODE_TAIL);
        qtest_writel(q, px_data(n), v);
        g_assert_cmpuint(ring_occ(q, n), ==, 1);
        g_assert_cmphex(qtest_readl(q, n->mem), ==, v);
        g_assert_cmpuint(ring_occ(q, o), ==, 0);

        px_ctl(q, n, MODE_HEAD);
        g_assert_cmphex(qtest_readl(q, px_data(n)), ==, v);
        g_assert_cmpuint(ring_occ(q, n), ==, 0);
        /* PROXY_STATUS ERROR (bit 31) stays clear */
        g_assert_cmpuint(qtest_readl(q, px(n) + 4) >> 31, ==, 0);
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-trm-1.1.3-proxy/proxy-instances",
                   test_proxy_instances);
    return g_test_run();
}
