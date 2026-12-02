/*
 * QTest: CBASS_AC_NONSAFE0's QoS maps of the VPAC LDCs' read master
 * (LDC0_M_MST) acting on the LDC's reads (hw/arm/ti-j784s4.c
 * j784s4_ldc_read(); TRM SPRUJ52E 3.2.1, 8.3.2, Table 5-85, 6.7.4.2.20;
 * workbook sheet 12 region CBASS_AC_NONSAFE_QOS):
 * - translate: MAP1 (luma, chanid 1) ATYPE 1 sends the LDC's luma reads
 *   through PVU1, which translates a hole's address into DDR: the frame
 *   reads without VBUSMR_ERR; ATYPE 0 reads the hole (RSTATUS 1);
 * - virtid: the map's VIRTID reaches the PVU: VIRTID 5 over PVU1's
 *   VIRTID_MAP2 MAX_CNT 0 faults with code 1, logged with the LDC's Route
 *   ID 2560 and the read address, and the LDC sees a bus error (RSTATUS
 *   4); VPAC1's map (0x45DC2900) and Route ID 2570 the same;
 * - channel: ATYPE 1 in MAP0 (mesh) or MAP2 (chroma) leaves a luma-only
 *   frame physical: nothing reaches the PVU;
 * - orderid: the final order ID picks the PVU (Table 5-85: PVU0 10-15,
 *   PVU1 0-9): MAP1 ORDERID 2 with the group map's reset goes to PVU1,
 *   with SLV_LINKGRP_1_GRP_MAP1 ORDERID2 = Ah to PVU0; ORDERID 9 with
 *   GRP_MAP2 ORDERID9 = Fh to PVU0, = 3 to PVU1.
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS    "-machine j784s4-evm,offscope-alarm=off"

/* CBASS_AC_NONSAFE0 QoS (sheet 12): LDC0_M_MST maps and group maps */
#define QOS_AC          0x45dc0000ULL
#define LDC_MAP(v, n)   (QOS_AC + ((v) ? 0x2900 : 0x1d00) + 4 * (n))
#define LDC_GRP1(v)     (QOS_AC + ((v) ? 0x2800 : 0x1c00))
#define LDC_GRP2(v)     (QOS_AC + ((v) ? 0x2804 : 0x1c04))
#define ATYPE(a)        ((uint32_t)(a) << 28)
#define VIRTID(v)       ((uint32_t)(v) << 16)
#define ORDERID(o)      ((uint32_t)(o) << 4)
#define EPRIO_RESET     0x7000u

/* NAVSS0 PVU0 / PVU1 (j784s4-pvu-test's registers) */
static const uint64_t pvu_mmrs[2] = { 0x30f80000ULL, 0x30f81000ULL };
static const uint64_t pvu_tlb[2] = { 0x36000000ULL, 0x36040000ULL };
#define ENABLE          0x010
#define HEADER0         0x124
#define HEADER1         0x128
#define DATA0           0x12c
#define DATA2           0x134
#define PEND_CLEAR      0x144
#define CHAIN_EN        0x80000000u
#define D2_READ         (1u << 12)
#define D2_PRIV         (1u << 9)

/* VPAC LDC0 (j784s4-cbass-isc-test's frame) */
static const uint64_t vpac_base[2] = { 0x03800000ULL, 0x03c00000ULL };
#define VPAC_ENABLE     0x000004
#define VPAC_PIPE_CTL0  0x010000
#define VPAC_HWA2_SCH   0x0105c0
#define LDC_CTRL        0x020008
#define LDC_COMPUTE_FRSZ 0x020018
#define LDC_INPUT_FRSZ  0x020020
#define LDC_OUT_BLKSZ   0x020024
#define LDC_RD_BASE_L   0x020048
#define LDC_RD_OFST     0x020054
#define LDC_ERR_STATUS  0x020200
/* CTRL reset with LDC_EN, IP_DFMT 8-bit, Y only (one-shot) */
#define LDC_CTRL_Y_RUN  ((0x00022011u & ~0x78u) | (1u << 3))
#define RSTATUS(v)      ((v) & 0x700u)

#define HOLE_VA         0x00001000u     /* a hole: read as a physical address */
#define DDR_PA          0x90000000u

static uint32_t rd(QTestState *qts, uint64_t a)
{
    return qtest_readl(qts, a);
}

/* One 64 x 32 identity luma frame of VPAC @v's LDC, luma at @luma */
static uint32_t ldc_frame(QTestState *qts, int v, uint32_t luma)
{
    uint64_t b = vpac_base[v];

    qtest_writel(qts, b + LDC_ERR_STATUS, 0x700);
    qtest_writel(qts, b + VPAC_ENABLE, 1u << 2);
    qtest_writel(qts, b + VPAC_HWA2_SCH, 1);
    qtest_writel(qts, b + LDC_COMPUTE_FRSZ, (32 << 16) | 64);
    qtest_writel(qts, b + LDC_INPUT_FRSZ, (32 << 16) | 64);
    qtest_writel(qts, b + LDC_OUT_BLKSZ, (8 << 8) | 16);
    qtest_writel(qts, b + LDC_RD_BASE_L, luma);
    qtest_writel(qts, b + LDC_RD_OFST, 64);     /* 64-byte lines: 2 KB */
    qtest_writel(qts, b + LDC_CTRL, LDC_CTRL_Y_RUN);
    qtest_writel(qts, b + VPAC_PIPE_CTL0, 1);
    qtest_clock_step(qts, 200000);
    g_assert_cmphex(rd(qts, b + VPAC_PIPE_CTL0), ==, 0);
    return RSTATUS(rd(qts, b + LDC_ERR_STATUS));
}

/* PVU p on, TLB 0 chained and empty (every virtID 0 read misses) */
static void pvu_on(QTestState *qts, int p)
{
    qtest_writel(qts, pvu_mmrs[p] + ENABLE, 1);
    qtest_writel(qts, pvu_tlb[p], CHAIN_EN);
}

/* PVU p on; TLB 0 entry 0: 4 KB at va -> pa, all permissions */
static void pvu_map_page(QTestState *qts, int p, uint32_t va, uint32_t pa)
{
    uint64_t e = pvu_tlb[p] + 0x20;

    pvu_on(qts, p);
    qtest_writel(qts, e + 0x00, va);
    qtest_writel(qts, e + 0x04, 0);
    qtest_writel(qts, e + 0x10, pa);
    qtest_writel(qts, e + 0x14, 0);
    /* MODE 2 (valid), PSIZE 0 (4 KB), PPERM 3Fh */
    qtest_writel(qts, e + 0x08, 0x80000000u | 0x3fu << 10);
}

static uint32_t pvu_header0(QTestState *qts, int p)
{
    return rd(qts, pvu_mmrs[p] + HEADER0);
}

static void pvu_clear(QTestState *qts, int p)
{
    qtest_writel(qts, pvu_mmrs[p] + PEND_CLEAR, 1);
    g_assert_cmphex(pvu_header0(qts, p), ==, 0);
}

static void test_translate(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_writel(qts, DDR_PA, 0x5a5a5a5a);
    pvu_map_page(qts, 1, HOLE_VA, DDR_PA);
    /* the reset map: physical, the hole answers a decode error */
    g_assert_cmphex(rd(qts, LDC_MAP(0, 1)), ==, EPRIO_RESET);
    g_assert_cmphex(ldc_frame(qts, 0, HOLE_VA), ==, 1u << 8);
    g_assert_cmphex(pvu_header0(qts, 1), ==, 0);
    /* ATYPE 1 (intermediate): PVU1 (final order ID 0) maps it into DDR */
    qtest_writel(qts, LDC_MAP(0, 1), EPRIO_RESET | ATYPE(1));
    g_assert_cmphex(ldc_frame(qts, 0, HOLE_VA), ==, 0);
    g_assert_cmphex(pvu_header0(qts, 1), ==, 0);
    /* ATYPE 3 (physical with coherence) and 2: physical again */
    qtest_writel(qts, LDC_MAP(0, 1), EPRIO_RESET | ATYPE(3));
    g_assert_cmphex(ldc_frame(qts, 0, HOLE_VA), ==, 1u << 8);
    qtest_writel(qts, LDC_MAP(0, 1), EPRIO_RESET | ATYPE(2));
    g_assert_cmphex(ldc_frame(qts, 0, HOLE_VA), ==, 1u << 8);
    /* a system reset restores the map: physical */
    qtest_writel(qts, LDC_MAP(0, 1), EPRIO_RESET | ATYPE(1));
    qtest_system_reset(qts);
    g_assert_cmphex(rd(qts, LDC_MAP(0, 1)), ==, EPRIO_RESET);
    qtest_quit(qts);
}

static void test_virtid(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    pvu_on(qts, 1);
    for (int v = 0; v < 2; v++) {
        /* VIRTID 5 > VIRTID_MAP2 MAX_CNT (reset 0): code 1 */
        qtest_writel(qts, LDC_MAP(v, 1), ATYPE(1) | VIRTID(5));
        g_assert_cmphex(ldc_frame(qts, v, DDR_PA), ==, 4u << 8);
        g_assert_cmphex(pvu_header0(qts, 1), ==, 0x06001100);
        g_assert_cmphex(rd(qts, pvu_mmrs[1] + HEADER1), ==, 1u << 16);
        g_assert_cmphex(rd(qts, pvu_mmrs[1] + DATA0), ==, DDR_PA);
        g_assert_cmphex(rd(qts, pvu_mmrs[1] + DATA2), ==,
                        (v ? 2570u : 2560u) << 16 | D2_READ | D2_PRIV);
        pvu_clear(qts, 1);
        /* VIRTID 0 (TLB 0, chained, empty): a miss, code 0 */
        qtest_writel(qts, LDC_MAP(v, 1), ATYPE(1) | VIRTID(0));
        g_assert_cmphex(ldc_frame(qts, v, DDR_PA), ==, 4u << 8);
        g_assert_cmphex(rd(qts, pvu_mmrs[1] + HEADER1), ==, 0);
        g_assert_cmphex(pvu_header0(qts, 1), ==, 0x06001100);
        pvu_clear(qts, 1);
        qtest_writel(qts, LDC_MAP(v, 1), EPRIO_RESET);
    }
    qtest_quit(qts);
}

static void test_channel(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    pvu_on(qts, 1);
    /* mesh (MAP0) and chroma (MAP2) maps do not steer the luma reads */
    qtest_writel(qts, LDC_MAP(0, 0), ATYPE(1));
    qtest_writel(qts, LDC_MAP(0, 2), ATYPE(1));
    g_assert_cmphex(ldc_frame(qts, 0, DDR_PA), ==, 0);
    g_assert_cmphex(pvu_header0(qts, 1), ==, 0);
    /* VPAC1's maps do not steer VPAC0's LDC */
    qtest_writel(qts, LDC_MAP(1, 1), ATYPE(1));
    g_assert_cmphex(ldc_frame(qts, 0, DDR_PA), ==, 0);
    g_assert_cmphex(pvu_header0(qts, 1), ==, 0);
    /* MAP1 does */
    qtest_writel(qts, LDC_MAP(0, 1), ATYPE(1));
    g_assert_cmphex(ldc_frame(qts, 0, DDR_PA), ==, 4u << 8);
    g_assert_cmphex(pvu_header0(qts, 1), ==, 0x06001100);
    qtest_quit(qts);
}

static void test_orderid(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    pvu_on(qts, 0);
    pvu_on(qts, 1);
    /* initial ORDERID 2, group map reset 0: final 0, PVU1 (0-9) */
    qtest_writel(qts, LDC_MAP(0, 1), ATYPE(1) | ORDERID(2));
    g_assert_cmphex(ldc_frame(qts, 0, DDR_PA), ==, 4u << 8);
    g_assert_cmphex(pvu_header0(qts, 1), ==, 0x06001100);
    g_assert_cmphex(pvu_header0(qts, 0), ==, 0);
    pvu_clear(qts, 1);
    /* GRP_MAP1 ORDERID2 (11:8) = Ah: final 10, PVU0 (10-15) */
    qtest_writel(qts, LDC_GRP1(0), 0xau << 8);
    g_assert_cmphex(ldc_frame(qts, 0, DDR_PA), ==, 4u << 8);
    g_assert_cmphex(pvu_header0(qts, 0), ==, 0x06001000);
    g_assert_cmphex(pvu_header0(qts, 1), ==, 0);
    pvu_clear(qts, 0);
    /* another field of GRP_MAP1 does not apply */
    qtest_writel(qts, LDC_GRP1(0), 0xfffff0ffu);
    g_assert_cmphex(ldc_frame(qts, 0, DDR_PA), ==, 4u << 8);
    g_assert_cmphex(pvu_header0(qts, 1), ==, 0x06001100);
    g_assert_cmphex(pvu_header0(qts, 0), ==, 0);
    pvu_clear(qts, 1);
    /* initial 9: GRP_MAP2 ORDERID9 (7:4) = Fh to PVU0, = 3 to PVU1 */
    qtest_writel(qts, LDC_MAP(0, 1), ATYPE(1) | ORDERID(9));
    qtest_writel(qts, LDC_GRP2(0), 0xfu << 4);
    g_assert_cmphex(ldc_frame(qts, 0, DDR_PA), ==, 4u << 8);
    g_assert_cmphex(pvu_header0(qts, 0), ==, 0x06001000);
    g_assert_cmphex(pvu_header0(qts, 1), ==, 0);
    pvu_clear(qts, 0);
    qtest_writel(qts, LDC_GRP2(0), 0x3u << 4);
    g_assert_cmphex(ldc_frame(qts, 0, DDR_PA), ==, 4u << 8);
    g_assert_cmphex(pvu_header0(qts, 1), ==, 0x06001100);
    g_assert_cmphex(pvu_header0(qts, 0), ==, 0);
    /* VPAC1's group map is its own: VPAC0's GRP_MAP2 Fh leaves it */
    pvu_clear(qts, 1);
    qtest_writel(qts, LDC_GRP2(0), 0xfu << 4);
    qtest_writel(qts, LDC_MAP(1, 1), ATYPE(1) | ORDERID(9));
    g_assert_cmphex(ldc_frame(qts, 1, DDR_PA), ==, 4u << 8);
    g_assert_cmphex(pvu_header0(qts, 1), ==, 0x06001100);
    g_assert_cmphex(pvu_header0(qts, 0), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-cbass-ac-qos-ldc/translate", test_translate);
    qtest_add_func("/j784s4-cbass-ac-qos-ldc/virtid", test_virtid);
    qtest_add_func("/j784s4-cbass-ac-qos-ldc/channel", test_channel);
    qtest_add_func("/j784s4-cbass-ac-qos-ldc/orderid", test_orderid);
    return g_test_run();
}
