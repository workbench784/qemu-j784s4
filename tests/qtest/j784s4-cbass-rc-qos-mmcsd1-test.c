/*
 * QTest: CBASS_RC0's QoS maps of MMCSD1 (IEMMCSD4SS_MAIN_0, the SD slot)
 * acting on its DMA (hw/arm/ti-j784s4.c j784s4_mmcsd1_translate(); TRM
 * SPRUJ52E 3.2.1, 8.3.2, Table 5-85; workbook sheet 22 region
 * CBASS_RC_QOS). A card read (CMD18, ADMA2) writes the block to memory
 * through EMMCSDSS_WR_MAP0 and fetches its descriptor through
 * EMMCSDSS_RD_MAP0:
 * - translate: WR_MAP0 ATYPE 1 sends the block through PVU1, which maps
 *   the buffer's address to another page: the data lands there; ATYPE 0
 *   (reset), 2 and 3 are physical; a system reset restores the map;
 * - virtid: the map's VIRTID reaches the PVU: VIRTID 5 over PVU1's
 *   VIRTID_MAP2 MAX_CNT 0 faults with code 1, logged with MMCSD1's write
 *   Route ID 258 and the buffer's address, and no data lands;
 * - read: RD_MAP0 ATYPE 1 sends the descriptor fetch to the PVU (Route
 *   ID 259, read); WR_MAP0 ATYPE 1 alone leaves the fetch physical;
 * - orderid: the final order ID through SLV_LINKGRP_0_GRP_MAP1/2 picks
 *   the PVU (Table 5-85: PVU0 10-15, PVU1 0-9): reset group map to PVU1,
 *   ORDERID2 = Ah to PVU0, GRP_MAP2 ORDERID9 = Fh to PVU0; the slave
 *   group maps SLV_GRP_0/1 do not steer it.
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS    "-machine j784s4-evm,offscope-alarm=off"

/*
 * CBASS_RC0 QoS (sheet 22): EMMCSDSS_RD / _WR maps and group maps, at
 * the workbook's offsets from 0x45D80000 (RD_MAP0 0x2900 = 0x45D82900)
 */
#define QOS_RC          0x45d80000ULL
#define RD_MAP0         (QOS_RC + 0x2900)
#define WR_MAP0         (QOS_RC + 0x2d00)
#define RD_LGRP1        (QOS_RC + 0x2808)
#define WR_LGRP1        (QOS_RC + 0x2c08)
#define WR_LGRP2        (QOS_RC + 0x2c0c)
#define WR_SGRP0_1      (QOS_RC + 0x2c00)
#define WR_SGRP1_1      (QOS_RC + 0x2c10)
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
#define HDR0_PVU0       0x06001000u
#define HDR0_PVU1       0x06001100u

/* MMCSD1 (j784s4-fidelity-test's SD sequence) */
#define SDHCI1          0x04fb0000ULL
#define SDHC_BLKSIZE    0x04
#define SDHC_ARGUMENT   0x08
#define SDHC_TRNMOD     0x0c
#define SDHC_CMDREG     0x0e
#define SDHC_RSPREG0    0x10
#define SDHC_HOSTCTL    0x28
#define SDHC_CLKCON     0x2c
#define SDHC_SWRST      0x2f
#define SDHC_NORINTSTS  0x30
#define SDHC_NORINTSTSEN 0x34
#define SDHC_ERRINTSTSEN 0x36
#define SDHC_ADMASYSADDR 0x58
#define ADMA_VALID      0x01
#define ADMA_END        0x02
#define ADMA_TRAN       0x20
/*
 * DMA, block count, Auto CMD12, read, multi-block: the Auto CMD12 stops
 * the card after each read, so the next CMD18 finds it in transfer state
 */
#define TRNS_READ_MULTI (0x0001 | 0x0002 | 0x0004 | 0x0010 | 0x0020)

#define RAM             0x80000000ULL
#define ADMA_TABLE      (RAM + 0x400000)
#define BUF_VA          (RAM + 0x700000)    /* the descriptor's address */
#define BUF_PA          (RAM + 0x500000)    /* where PVU1 maps it */
#define PAT(i)          ((uint8_t)((i) * 7 + 0x5a))

static char *img;

static uint32_t rd(QTestState *qts, uint64_t a)
{
    return qtest_readl(qts, a);
}

static void sd_cmd(QTestState *qts, uint8_t cmd, uint32_t arg, uint16_t fl)
{
    qtest_writel(qts, SDHCI1 + SDHC_ARGUMENT, arg);
    qtest_writew(qts, SDHCI1 + SDHC_CMDREG, ((uint16_t)cmd << 8) | fl);
    g_assert_cmphex(qtest_readw(qts, SDHCI1 + SDHC_NORINTSTS) & 1, ==, 1);
    qtest_writew(qts, SDHCI1 + SDHC_NORINTSTS, 0xffff);
}

/* the machine with the card at MMCSD1, identified, 512-byte blocks, ADMA2 */
static QTestState *start(void)
{
    QTestState *qts = qtest_initf(MACHINE_ARGS
                                  " -drive if=sd,index=1,format=raw,file=%s",
                                  img);

    /* PHY_CTRL_1 IOMUX_ENABLE 0: pads to the controller */
    qtest_writel(qts, 0x04fb8100ULL, 0);
    qtest_writeb(qts, SDHCI1 + SDHC_SWRST, 1);
    qtest_writew(qts, SDHCI1 + SDHC_CLKCON, 0x5);
    qtest_writew(qts, SDHCI1 + SDHC_NORINTSTSEN, 0xffff);
    qtest_writew(qts, SDHCI1 + SDHC_ERRINTSTSEN, 0xffff);
    sd_cmd(qts, 0, 0, 0);
    sd_cmd(qts, 8, 0x1aa, 2);
    sd_cmd(qts, 55, 0, 2);
    sd_cmd(qts, 41, 0x40ff8000, 2);
    sd_cmd(qts, 2, 0, 1);
    sd_cmd(qts, 3, 0, 2);
    sd_cmd(qts, 7, rd(qts, SDHCI1 + SDHC_RSPREG0) & 0xffff0000, 3);
    sd_cmd(qts, 16, 512, 2);
    qtest_writeb(qts, SDHCI1 + SDHC_HOSTCTL, 0x10);    /* ADMA2 32-bit */
    return qts;
}

/* block 0 of the card by CMD18 / ADMA2 into BUF_VA */
static void card_read(QTestState *qts)
{
    uint8_t zero[512] = { 0 };

    qtest_memwrite(qts, BUF_VA, zero, sizeof(zero));
    qtest_memwrite(qts, BUF_PA, zero, sizeof(zero));
    qtest_writel(qts, ADMA_TABLE,
                 (512u << 16) | ADMA_VALID | ADMA_TRAN | ADMA_END);
    qtest_writel(qts, ADMA_TABLE + 4, (uint32_t)BUF_VA);
    qtest_writel(qts, SDHCI1 + SDHC_ADMASYSADDR, (uint32_t)ADMA_TABLE);
    qtest_writel(qts, SDHCI1 + SDHC_ADMASYSADDR + 4, ADMA_TABLE >> 32);
    qtest_writel(qts, SDHCI1 + SDHC_BLKSIZE, 512 | (1u << 16));
    qtest_writew(qts, SDHCI1 + SDHC_TRNMOD, TRNS_READ_MULTI);
    qtest_writel(qts, SDHCI1 + SDHC_ARGUMENT, 0);
    qtest_writew(qts, SDHCI1 + SDHC_NORINTSTS, 0xffff);
    qtest_writew(qts, SDHCI1 + SDHC_CMDREG, (18 << 8) | (1 << 5) | 2);
    for (int i = 0; i < 10; i++) {
        qtest_clock_step(qts, 1000 * 1000);
    }
}

/* the card's block 0 is at @a */
static bool block_at(QTestState *qts, uint64_t a)
{
    uint8_t b[512];

    qtest_memread(qts, a, b, sizeof(b));
    for (int i = 0; i < 512; i++) {
        if (b[i] != PAT(i)) {
            return false;
        }
    }
    return true;
}

/* PVU p on, TLB 0 chained and empty (every virtID 0 access misses) */
static void pvu_on(QTestState *qts, int p)
{
    qtest_writel(qts, pvu_mmrs[p] + ENABLE, 1);
    qtest_writel(qts, pvu_tlb[p], CHAIN_EN);
}

/* PVU p on; TLB 0 entry k: 4 KB at va -> pa, all permissions */
static void pvu_map_page(QTestState *qts, int p, int k, uint32_t va,
                         uint32_t pa)
{
    uint64_t e = pvu_tlb[p] + 0x20 + 0x20 * k;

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

static void test_translate(void)
{
    QTestState *qts = start();

    pvu_map_page(qts, 1, 0, (uint32_t)BUF_VA, (uint32_t)BUF_PA);
    /* the reset maps: physical, the block lands at the descriptor's address */
    g_assert_cmphex(rd(qts, WR_MAP0), ==, EPRIO_RESET);
    g_assert_cmphex(rd(qts, RD_MAP0), ==, EPRIO_RESET);
    card_read(qts);
    g_assert_true(block_at(qts, BUF_VA));
    g_assert_false(block_at(qts, BUF_PA));
    /* WR_MAP0 ATYPE 1 (intermediate): PVU1 (final order ID 0) maps it */
    qtest_writel(qts, WR_MAP0, EPRIO_RESET | ATYPE(1));
    card_read(qts);
    g_assert_true(block_at(qts, BUF_PA));
    g_assert_false(block_at(qts, BUF_VA));
    g_assert_cmphex(pvu_header0(qts, 1), ==, 0);
    /* ATYPE 3 (physical with coherence) and 2: physical again */
    qtest_writel(qts, WR_MAP0, EPRIO_RESET | ATYPE(3));
    card_read(qts);
    g_assert_true(block_at(qts, BUF_VA));
    qtest_writel(qts, WR_MAP0, EPRIO_RESET | ATYPE(2));
    card_read(qts);
    g_assert_true(block_at(qts, BUF_VA));
    /* a system reset restores the map */
    qtest_writel(qts, WR_MAP0, EPRIO_RESET | ATYPE(1));
    qtest_system_reset(qts);
    g_assert_cmphex(rd(qts, WR_MAP0), ==, EPRIO_RESET);
    qtest_quit(qts);
}

static void test_virtid(void)
{
    QTestState *qts = start();

    pvu_on(qts, 1);
    /* VIRTID 5 > VIRTID_MAP2 MAX_CNT (reset 0): code 1, nothing lands */
    qtest_writel(qts, WR_MAP0, ATYPE(1) | VIRTID(5));
    card_read(qts);
    g_assert_false(block_at(qts, BUF_VA));
    g_assert_cmphex(pvu_header0(qts, 1), ==, HDR0_PVU1);
    g_assert_cmphex(rd(qts, pvu_mmrs[1] + HEADER1), ==, 1u << 16);
    g_assert_cmphex(rd(qts, pvu_mmrs[1] + DATA0), ==, (uint32_t)BUF_VA);
    g_assert_cmphex(rd(qts, pvu_mmrs[1] + DATA2) >> 16, ==, 258);
    g_assert_cmphex(rd(qts, pvu_mmrs[1] + DATA2) & D2_READ, ==, 0);
    g_assert_cmphex(pvu_header0(qts, 0), ==, 0);
    qtest_quit(qts);
}

static void test_read(void)
{
    QTestState *qts = start();

    pvu_on(qts, 1);
    /* WR_MAP0 alone: the descriptor fetch stays physical, PVU1 sees it not */
    pvu_map_page(qts, 1, 0, (uint32_t)BUF_VA, (uint32_t)BUF_PA);
    qtest_writel(qts, WR_MAP0, ATYPE(1));
    card_read(qts);
    g_assert_true(block_at(qts, BUF_PA));
    g_assert_cmphex(pvu_header0(qts, 1), ==, 0);
    qtest_quit(qts);

    qts = start();
    pvu_on(qts, 1);
    /* RD_MAP0 ATYPE 1 VIRTID 5: the descriptor fetch faults, read, 259 */
    qtest_writel(qts, RD_MAP0, ATYPE(1) | VIRTID(5));
    card_read(qts);
    g_assert_false(block_at(qts, BUF_VA));
    g_assert_cmphex(pvu_header0(qts, 1), ==, HDR0_PVU1);
    g_assert_cmphex(rd(qts, pvu_mmrs[1] + DATA0), ==, (uint32_t)ADMA_TABLE);
    g_assert_cmphex(rd(qts, pvu_mmrs[1] + DATA2) >> 16, ==, 259);
    g_assert_cmphex(rd(qts, pvu_mmrs[1] + DATA2) & D2_READ, ==, D2_READ);
    qtest_quit(qts);
}

/* one faulting card read with WR_MAP0 @map; the PVU that logged it */
static int fault_pvu(uint32_t map, uint64_t grp, uint32_t gval)
{
    QTestState *qts = start();
    int p;

    pvu_on(qts, 0);
    pvu_on(qts, 1);
    if (grp) {
        qtest_writel(qts, grp, gval);
    }
    qtest_writel(qts, WR_MAP0, map);
    card_read(qts);
    g_assert_false(block_at(qts, BUF_VA));
    p = pvu_header0(qts, 0) == HDR0_PVU0 ? 0 :
        pvu_header0(qts, 1) == HDR0_PVU1 ? 1 : -1;
    g_assert_cmphex(pvu_header0(qts, !p), ==, 0);
    qtest_quit(qts);
    return p;
}

static void test_orderid(void)
{
    uint32_t m2 = ATYPE(1) | VIRTID(5) | ORDERID(2);
    uint32_t m9 = ATYPE(1) | VIRTID(5) | ORDERID(9);

    /* initial ORDERID 2, group map reset 0: final 0, PVU1 (0-9) */
    g_assert_cmpint(fault_pvu(m2, 0, 0), ==, 1);
    /* SLV_LINKGRP_0_GRP_MAP1 ORDERID2 (11:8) = Ah: final 10, PVU0 */
    g_assert_cmpint(fault_pvu(m2, WR_LGRP1, 0xau << 8), ==, 0);
    /* another field of it does not apply */
    g_assert_cmpint(fault_pvu(m2, WR_LGRP1, 0xfffff0ffu), ==, 1);
    /* initial 9: GRP_MAP2 ORDERID9 (7:4) = Fh to PVU0, = 3 to PVU1 */
    g_assert_cmpint(fault_pvu(m9, WR_LGRP2, 0xfu << 4), ==, 0);
    g_assert_cmpint(fault_pvu(m9, WR_LGRP2, 0x3u << 4), ==, 1);
    /* the slave group maps and the read side's link map do not steer it */
    g_assert_cmpint(fault_pvu(m2, WR_SGRP0_1, 0xffffffffu), ==, 1);
    g_assert_cmpint(fault_pvu(m2, WR_SGRP1_1, 0xffffffffu), ==, 1);
    g_assert_cmpint(fault_pvu(m2, RD_LGRP1, 0xffffffffu), ==, 1);
}

int main(int argc, char **argv)
{
    GError *err = NULL;
    uint8_t blk[4096];
    int fd, ret;

    fd = g_file_open_tmp("j784s4-rc-qos-sd-XXXXXX.raw", &img, &err);
    g_assert_no_error(err);
    for (int i = 0; i < (int)sizeof(blk); i++) {
        blk[i] = PAT(i % 512);
    }
    g_assert_cmpint(write(fd, blk, sizeof(blk)), ==, sizeof(blk));
    g_assert_cmpint(ftruncate(fd, 1024 * 1024), ==, 0);
    close(fd);

    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-cbass-rc-qos-mmcsd1/translate", test_translate);
    qtest_add_func("/j784s4-cbass-rc-qos-mmcsd1/virtid", test_virtid);
    qtest_add_func("/j784s4-cbass-rc-qos-mmcsd1/read", test_read);
    qtest_add_func("/j784s4-cbass-rc-qos-mmcsd1/orderid", test_orderid);
    ret = g_test_run();
    unlink(img);
    g_free(img);
    return ret;
}
