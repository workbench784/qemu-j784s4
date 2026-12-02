/*
 * J784S4 MCU NAVSS ring accelerator: the MCU UDMASS MSRAMs as ring memory
 * (TRM 10.2).
 *
 * Written from TI's documents: TRM SPRUJ52E 10.2.4.1.3 Table 10-118
 * (MCU_NAVSS0_UDMASS_MSRAM0 depth 3594, MSRAM1 4096, 64-bit words, at
 * 0x28000000 / 0x28010000, "accessible only from the ring accelerator
 * (DST port)"), Table 2-1 (MCU ring accelerator CFG 0x28440000, RT
 * 0x2B800000, FIFOs 0x2B000000; no MCU MSRAM listed), the register
 * workbook sheet 200 (RING_BA_LO/HI, RING_SIZE) and 10.2.4.2.2 (FIFO
 * window: the element right-justified in each 512-byte space).
 * HW-VERIFY(dma) in hw/arm/ti-j784s4.c says what TI leaves open (the
 * firewall sheet's 32 KB MSRAM0 range).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define RA_CFG          0x28440000ULL   /* + 0x100 * ring */
#define RA_RT           0x2b800000ULL   /* + 0x1000 * ring */
#define RA_FIFO         0x2b000000ULL   /* + 0x1000 * ring */
#define RING            200             /* free MCU ring (of 286) */

#define MSRAM0          0x28000000ULL
#define MSRAM0_SIZE     (3594 * 8)
#define MSRAM1          0x28010000ULL

#define QM_MSG          1
#define ES4             0

static QTestState *qts;

static void ring_setup(uint32_t r, uint64_t ba, uint32_t count)
{
    uint64_t cfg = RA_CFG + 0x100ULL * r;

    qtest_writel(qts, cfg + 0x40, (uint32_t)ba);
    qtest_writel(qts, cfg + 0x44, (uint32_t)(ba >> 32) & 0xffff);
    qtest_writel(qts, cfg + 0x48, ((uint32_t)QM_MSG << 30) |
                 ((uint32_t)ES4 << 24) | count);
}

static uint32_t ring_occ(uint32_t r)
{
    return qtest_readl(qts, RA_RT + 0x1000ULL * r + 0x18);
}

/* 4-byte elements: tail push at +0x3FC, head pop at +0x1FC */
static void push_tail(uint32_t r, uint32_t v)
{
    qtest_writel(qts, RA_FIFO + 0x1000ULL * r + 0x3fc, v);
}

static uint32_t pop_head(uint32_t r)
{
    return qtest_readl(qts, RA_FIFO + 0x1000ULL * r + 0x1fc);
}

/*
 * A ring based in MSRAM0 and one in MSRAM1 keep their elements
 * (TRM Table 10-118): eight pushes fill an 8-element ring in MSRAM1 and
 * eight pops return them in order.
 */
static void test_msram_ring(void)
{
    qts = qtest_init("-machine j784s4-evm");
    ring_setup(RING, MSRAM0, 4);
    push_tail(RING, 0x11223344);
    push_tail(RING, 0x55667788);
    g_assert_cmpuint(ring_occ(RING), ==, 2);
    g_assert_cmphex(pop_head(RING), ==, 0x11223344);
    g_assert_cmphex(pop_head(RING), ==, 0x55667788);
    g_assert_cmpuint(ring_occ(RING), ==, 0);

    ring_setup(RING, MSRAM1, 8);
    for (uint32_t i = 0; i < 8; i++) {
        push_tail(RING, 0xa5000000 | i);
    }
    g_assert_cmpuint(ring_occ(RING), ==, 8);
    for (uint32_t i = 0; i < 8; i++) {
        g_assert_cmphex(pop_head(RING), ==, 0xa5000000 | i);
    }
    qtest_quit(qts);
}

/*
 * Only the ring accelerator reaches the MSRAMs: a bus write at the
 * MSRAM0 address does not change the ring's element, and a bus read there
 * does not return it.
 */
static void test_msram_dst_only(void)
{
    qts = qtest_init("-machine j784s4-evm");
    ring_setup(RING, MSRAM0, 4);
    push_tail(RING, 0xcafe0001);
    qtest_writel(qts, MSRAM0, 0x0badf00d);
    g_assert_cmphex(qtest_readl(qts, MSRAM0), !=, 0xcafe0001);
    g_assert_cmphex(pop_head(RING), ==, 0xcafe0001);
    qtest_quit(qts);
}

/*
 * MSRAM0 is 3594 64-bit words (Table 10-118): a ring element just
 * past its end is no MSRAM, so the element does not come back.
 */
static void test_msram0_end(void)
{
    qts = qtest_init("-machine j784s4-evm");
    ring_setup(RING, MSRAM0 + MSRAM0_SIZE - 4, 2);
    push_tail(RING, 0x600d0001);
    push_tail(RING, 0x0bad0002);
    g_assert_cmphex(pop_head(RING), ==, 0x600d0001);
    g_assert_cmphex(pop_head(RING), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    if (!qtest_has_machine("j784s4-evm")) {
        return g_test_run();
    }

    qtest_add_func("/j784s4-mcu-ring-msram/mcu-msram/ring", test_msram_ring);
    qtest_add_func("/j784s4-mcu-ring-msram/mcu-msram/dst-only",
                   test_msram_dst_only);
    qtest_add_func("/j784s4-mcu-ring-msram/mcu-msram/msram0-end",
                   test_msram0_end);
    return g_test_run();
}
