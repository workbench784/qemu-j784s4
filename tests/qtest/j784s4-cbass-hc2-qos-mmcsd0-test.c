/*
 * QTest: CBASS_HC2_0's QoS maps of MMCSD0 (IEMMC8SS_16FFC_MAIN_0, the
 * eMMC) acting on its DMA (hw/arm/ti-j784s4.c j784s4_mmcsd_translate();
 * TRM SPRUJ52E 3.2.1, 8.3.2, Table 5-85; workbook sheet 17_CBASS_HC2_0
 * region CBASS_HC2_QOS, IEMMC8SS_16FFC_MAIN_0_EMMCSS_RD / _WR: "the
 * initiator MMCSD0 Read / Write Port"; Route IDs EMMCSS_RD 257, _WR 256).
 * The host's memory writes (a card read) take the WR port's MAP0, its
 * memory reads (a card write) the RD port's:
 * - translate: the WR map with ATYPE 1 sends an SDMA block read through
 *   PVU1, which maps an intermediate DDR page onto another: the block
 *   lands on the translated page; at reset, with ATYPE 3, and with only
 *   the RD map at ATYPE 1 it lands on the page itself; a system reset
 *   restores the maps;
 * - write: the RD map with ATYPE 1: an SDMA block write takes its data
 *   from the translated page;
 * - fault: VIRTID 5 (over PVU1's VIRTID_MAP2 MAX_CNT 0): PVU1 logs code 1,
 *   the address, the port's Route ID (256 write, 257 read) and priv;
 * - orderid: the final order ID (MAP0 ORDERID through the port's
 *   SLV_LINKGRP_0_GRP_MAP1/2) picks the PVU (PVU0 10-15, PVU1 0-9);
 * - cross: CBASS_RC0's MMCSD1 maps leave MMCSD0's DMA physical, and
 *   CBASS_HC2_0's MMCSD0 maps leave MMCSD1's.
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS    "-machine j784s4-evm"

/* QoS maps (sheet offsets + instance bases) */
#define ATYPE(a)        ((uint32_t)(a) << 28)
#define VIRTID(v)       ((uint32_t)(v) << 16)
#define ORDERID(o)      ((uint32_t)(o) << 4)
#define EPRIO_RESET     0x7000u
#define HC2_WR_MAP0     0x45d9b500ULL
#define HC2_WR_GRP1     0x45d9b400ULL
#define HC2_WR_GRP2     0x45d9b404ULL
#define HC2_RD_MAP0     0x45d9b900ULL
#define HC2_RD_GRP1     0x45d9b800ULL
#define RC_WR_MAP0      0x45d82d00ULL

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
#define D2_WRITE        (1u << 13)
#define D2_READ         (1u << 12)
#define D2_PRIV         (1u << 9)
#define PVU0_HEADER0    0x06001000u
#define PVU1_HEADER0    0x06001100u

/* SDHCI (j784s4-cbass-hc2-test's and j784s4-mmcsd-powercycle-test's) */
#define SDHCI0          0x04f80000ULL
#define SDHCI1          0x04fb0000ULL
#define SS1             0x04fb8000ULL
#define PHY_CTRL1       0x100
#define SDHC_SYSAD      0x00
#define SDHC_BLKSIZE    0x04
#define SDHC_ARGUMENT   0x08
#define SDHC_TRNMOD     0x0c
#define SDHC_RSPREG0    0x10
#define SDHC_PWRCON     0x29
#define SDHC_CLKCON     0x2c
#define SDHC_NORINTSTS  0x30
#define SDHC_ERRINTSTS  0x32
#define SDHC_NORINTSTSEN 0x34
#define NIS_CMDCMP      0x0001
#define NIS_ERR         0x8000
#define CMD_R136        0x09
#define CMD_R48         0x02
#define CMD_R1          0x1a
#define CMD_R1B         0x1b
#define CMD_R1_DATA     0x3a
#define TRNS_DMA        0x0001
#define TRNS_READ       0x0010
/* the EVM's eMMC image: two 4 MiB boot partitions, then the user area */
#define EMMC_BOOT_SIZE  (4 * 1024 * 1024)
#define EMMC_USER       (2 * EMMC_BOOT_SIZE)
#define EMMC_SIZE       (EMMC_USER + 1024 * 1024)
#define SD_SIZE         (64 * 1024 * 1024)

#define VA              0x90001000u     /* the intermediate page */
#define PA              0x90002000u     /* its translation */
#define OUT             0x90003000u     /* a plain buffer */
#define BLK0            0xa5u           /* card block 0 */

static uint32_t rd(QTestState *qts, uint64_t a)
{
    return qtest_readl(qts, a);
}

static void fill(QTestState *qts, uint64_t a, uint8_t v)
{
    qtest_memset(qts, a, v, 512);
}

/* 512 bytes at @a all @v */
static bool all(QTestState *qts, uint64_t a, uint8_t v)
{
    uint8_t b[512];

    qtest_memread(qts, a, b, sizeof(b));
    for (int i = 0; i < 512; i++) {
        if (b[i] != v) {
            return false;
        }
    }
    return true;
}

static void sd_cmd(QTestState *qts, uint64_t h, unsigned idx, uint32_t arg,
                   unsigned flags, unsigned trnmod)
{
    qtest_writew(qts, h + SDHC_NORINTSTS, 0xffff);
    qtest_writew(qts, h + SDHC_ERRINTSTS, 0xffff);
    qtest_writel(qts, h + SDHC_ARGUMENT, arg);
    qtest_writel(qts, h + SDHC_TRNMOD, ((idx << 8 | flags) << 16) | trnmod);
    g_assert_cmphex(qtest_readw(qts, h + SDHC_NORINTSTS) &
                    (NIS_CMDCMP | NIS_ERR), ==, NIS_CMDCMP);
    qtest_writew(qts, h + SDHC_NORINTSTS, NIS_CMDCMP);
}

static char *make_img(const char *tmpl, off_t size, off_t blk0)
{
    uint8_t blk[512];
    char *img = NULL;
    int fd = g_file_open_tmp(tmpl, &img, NULL);

    g_assert_cmpint(fd, >=, 0);
    g_assert(ftruncate(fd, size) == 0);
    memset(blk, BLK0, sizeof(blk));
    g_assert(pwrite(fd, blk, sizeof(blk), blk0) == sizeof(blk));
    close(fd);
    return img;
}

/* MMCSD0's eMMC with BLK0 in user-area block 0, selected (byte mode) */
static QTestState *emmc_start(char **img)
{
    QTestState *qts;

    *img = make_img("mmcsd-qos-emmc-XXXXXX.img", EMMC_SIZE, EMMC_USER);
    qts = qtest_initf(MACHINE_ARGS " -drive if=sd,index=0,format=raw,file=%s",
                      *img);
    qtest_writeb(qts, SDHCI0 + SDHC_PWRCON, 0x0b);      /* 1.8 V, on */
    qtest_writew(qts, SDHCI0 + SDHC_CLKCON, 0x0001);
    qtest_writew(qts, SDHCI0 + SDHC_CLKCON, 0x0007);
    qtest_writel(qts, SDHCI0 + SDHC_NORINTSTSEN, 0xffffffff);
    sd_cmd(qts, SDHCI0, 0, 0, 0, 0);                    /* GO_IDLE */
    sd_cmd(qts, SDHCI0, 1, 0, CMD_R48, 0);
    sd_cmd(qts, SDHCI0, 1, 0x40000080, CMD_R48, 0);
    sd_cmd(qts, SDHCI0, 2, 0, CMD_R136, 0);
    sd_cmd(qts, SDHCI0, 3, 0x00010000, CMD_R1, 0);      /* SET_RCA 1 */
    sd_cmd(qts, SDHCI0, 7, 0x00010000, CMD_R1, 0);      /* SELECT */
    return qts;
}

/* MMCSD1's SD card (SDSC, byte addresses) with BLK0 in block 0, selected */
static QTestState *sd_start(char **img)
{
    QTestState *qts;
    uint32_t rca;
    int i;

    *img = make_img("mmcsd-qos-sd-XXXXXX.img", SD_SIZE, 0);
    qts = qtest_initf(MACHINE_ARGS " -drive if=sd,index=1,format=raw,file=%s",
                      *img);
    qtest_writel(qts, SS1 + PHY_CTRL1, 0);              /* pads to MMCSD1 */
    qtest_writeb(qts, SDHCI1 + SDHC_PWRCON, 0x0f);      /* 3.3 V, on */
    qtest_writew(qts, SDHCI1 + SDHC_CLKCON, 0x8001);
    for (i = 0; i < 1500 && !(qtest_readw(qts, SDHCI1 + SDHC_CLKCON) & 2);
         i++) {
        qtest_clock_step(qts, 100000);
    }
    qtest_writew(qts, SDHCI1 + SDHC_CLKCON, 0x8005);
    qtest_writel(qts, SDHCI1 + SDHC_NORINTSTSEN, 0x7fff7fff);
    sd_cmd(qts, SDHCI1, 0, 0, 0, 0);                    /* GO_IDLE */
    sd_cmd(qts, SDHCI1, 8, 0x1aa, CMD_R1, 0);
    for (i = 0; i < 100; i++) {
        sd_cmd(qts, SDHCI1, 55, 0, CMD_R1, 0);
        sd_cmd(qts, SDHCI1, 41, 0x40300000, CMD_R48, 0);
        if (rd(qts, SDHCI1 + SDHC_RSPREG0) & 0x80000000u) {
            break;
        }
        qtest_clock_step(qts, 10000000);
    }
    g_assert_cmpint(i, <, 100);
    sd_cmd(qts, SDHCI1, 2, 0, CMD_R136, 0);
    sd_cmd(qts, SDHCI1, 3, 0, CMD_R1, 0);
    rca = rd(qts, SDHCI1 + SDHC_RSPREG0) & 0xffff0000u;
    g_assert_cmphex(rca, !=, 0);
    sd_cmd(qts, SDHCI1, 7, rca, CMD_R1B, 0);
    return qts;
}

/* CMD17 by SDMA: card block @blk written by the host's DMA to @dst */
static void card_read_to(QTestState *qts, uint64_t h, unsigned blk,
                         uint64_t dst)
{
    qtest_writel(qts, h + SDHC_SYSAD, dst);
    qtest_writew(qts, h + SDHC_BLKSIZE, 512);
    qtest_writew(qts, h + SDHC_BLKSIZE + 2, 1);
    sd_cmd(qts, h, 17, blk * 512, CMD_R1_DATA, TRNS_DMA | TRNS_READ);
}

/* CMD24 by SDMA: card block @blk from the host's DMA read of @src */
static void card_write_from(QTestState *qts, uint64_t h, unsigned blk,
                            uint64_t src)
{
    qtest_writel(qts, h + SDHC_SYSAD, src);
    qtest_writew(qts, h + SDHC_BLKSIZE, 512);
    qtest_writew(qts, h + SDHC_BLKSIZE + 2, 1);
    sd_cmd(qts, h, 24, blk * 512, CMD_R1_DATA, TRNS_DMA);
}

/* PVU p on, TLB 0 chained and empty (every virtID 0 access misses) */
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

static void stop(QTestState *qts, char *img)
{
    qtest_quit(qts);
    unlink(img);
    g_free(img);
}

static void test_translate(void)
{
    char *img;
    QTestState *qts = emmc_start(&img);

    pvu_map_page(qts, 1, VA, PA);
    g_assert_cmphex(rd(qts, HC2_WR_MAP0), ==, EPRIO_RESET);
    g_assert_cmphex(rd(qts, HC2_RD_MAP0), ==, EPRIO_RESET);
    /* reset map (ATYPE 0, physical): the block lands on VA */
    fill(qts, VA, 0);
    fill(qts, PA, 0);
    card_read_to(qts, SDHCI0, 0, VA);
    g_assert_true(all(qts, VA, BLK0));
    g_assert_true(all(qts, PA, 0));
    /* WR map ATYPE 1 (intermediate): PVU1 (final order ID 0) maps it */
    fill(qts, VA, 0);
    qtest_writel(qts, HC2_WR_MAP0, ATYPE(1) | EPRIO_RESET);
    card_read_to(qts, SDHCI0, 0, VA);
    g_assert_true(all(qts, PA, BLK0));
    g_assert_true(all(qts, VA, 0));
    g_assert_cmphex(pvu_header0(qts, 1), ==, 0);
    /* ATYPE 3 (physical with coherence): VA itself */
    fill(qts, PA, 0);
    qtest_writel(qts, HC2_WR_MAP0, ATYPE(3) | EPRIO_RESET);
    card_read_to(qts, SDHCI0, 0, VA);
    g_assert_true(all(qts, VA, BLK0));
    g_assert_true(all(qts, PA, 0));
    /* only the RD port's map at ATYPE 1: a memory write is not its */
    fill(qts, VA, 0);
    qtest_writel(qts, HC2_WR_MAP0, EPRIO_RESET);
    qtest_writel(qts, HC2_RD_MAP0, ATYPE(1) | EPRIO_RESET);
    card_read_to(qts, SDHCI0, 0, VA);
    g_assert_true(all(qts, VA, BLK0));
    g_assert_true(all(qts, PA, 0));
    /* a system reset: the maps back at 7000h, the DMA physical */
    qtest_writel(qts, HC2_WR_MAP0, ATYPE(1) | EPRIO_RESET);
    qtest_system_reset(qts);
    g_assert_cmphex(rd(qts, HC2_WR_MAP0), ==, EPRIO_RESET);
    g_assert_cmphex(rd(qts, HC2_RD_MAP0), ==, EPRIO_RESET);
    stop(qts, img);
}

static void test_write(void)
{
    char *img;
    QTestState *qts = emmc_start(&img);

    pvu_map_page(qts, 1, VA, PA);
    fill(qts, VA, 0x11);
    fill(qts, PA, 0x22);
    /* RD map ATYPE 1: the host reads its data from PA */
    qtest_writel(qts, HC2_RD_MAP0, ATYPE(1) | EPRIO_RESET);
    card_write_from(qts, SDHCI0, 1, VA);
    g_assert_cmphex(pvu_header0(qts, 1), ==, 0);
    qtest_writel(qts, HC2_RD_MAP0, EPRIO_RESET);
    card_read_to(qts, SDHCI0, 1, OUT);
    g_assert_true(all(qts, OUT, 0x22));
    /* RD map at reset: from VA */
    card_write_from(qts, SDHCI0, 2, VA);
    card_read_to(qts, SDHCI0, 2, OUT);
    g_assert_true(all(qts, OUT, 0x11));
    stop(qts, img);
}

static void test_fault(void)
{
    char *img;
    QTestState *qts = emmc_start(&img);

    pvu_on(qts, 1);
    /* the WR port, VIRTID 5 > VIRTID_MAP2 MAX_CNT (reset 0): code 1 */
    qtest_writel(qts, HC2_WR_MAP0, ATYPE(1) | VIRTID(5) | EPRIO_RESET);
    card_read_to(qts, SDHCI0, 0, VA);
    g_assert_cmphex(pvu_header0(qts, 1), ==, PVU1_HEADER0);
    g_assert_cmphex(rd(qts, pvu_mmrs[1] + HEADER1), ==, 1u << 16);
    g_assert_cmphex(rd(qts, pvu_mmrs[1] + DATA0), ==, VA);
    g_assert_cmphex(rd(qts, pvu_mmrs[1] + DATA2), ==,
                    256u << 16 | D2_WRITE | D2_PRIV);
    pvu_clear(qts, 1);
    qtest_writel(qts, HC2_WR_MAP0, EPRIO_RESET);
    /* the RD port: Route ID 257, a read */
    qtest_writel(qts, HC2_RD_MAP0, ATYPE(1) | VIRTID(5) | EPRIO_RESET);
    card_write_from(qts, SDHCI0, 1, VA);
    g_assert_cmphex(pvu_header0(qts, 1), ==, PVU1_HEADER0);
    g_assert_cmphex(rd(qts, pvu_mmrs[1] + HEADER1), ==, 1u << 16);
    g_assert_cmphex(rd(qts, pvu_mmrs[1] + DATA0), ==, VA);
    g_assert_cmphex(rd(qts, pvu_mmrs[1] + DATA2), ==,
                    257u << 16 | D2_READ | D2_PRIV);
    pvu_clear(qts, 1);
    stop(qts, img);
}

static void test_orderid(void)
{
    char *img;
    QTestState *qts = emmc_start(&img);

    pvu_on(qts, 0);
    pvu_on(qts, 1);
    /* initial ORDERID 2, group map reset 0: final 0, PVU1 (0-9) */
    qtest_writel(qts, HC2_WR_MAP0, ATYPE(1) | ORDERID(2) | EPRIO_RESET);
    card_read_to(qts, SDHCI0, 0, VA);
    g_assert_cmphex(pvu_header0(qts, 1), ==, PVU1_HEADER0);
    g_assert_cmphex(pvu_header0(qts, 0), ==, 0);
    pvu_clear(qts, 1);
    /* SLV_LINKGRP_0_GRP_MAP1 ORDERID2 (11:8) = Ah: final 10, PVU0 */
    qtest_writel(qts, HC2_WR_GRP1, 0xau << 8);
    card_read_to(qts, SDHCI0, 0, VA);
    g_assert_cmphex(pvu_header0(qts, 0), ==, PVU0_HEADER0);
    g_assert_cmphex(pvu_header0(qts, 1), ==, 0);
    pvu_clear(qts, 0);
    /* initial 9: GRP_MAP2 ORDERID9 (7:4) = Fh to PVU0, = 3 to PVU1 */
    qtest_writel(qts, HC2_WR_MAP0, ATYPE(1) | ORDERID(9) | EPRIO_RESET);
    qtest_writel(qts, HC2_WR_GRP2, 0xfu << 4);
    card_read_to(qts, SDHCI0, 0, VA);
    g_assert_cmphex(pvu_header0(qts, 0), ==, PVU0_HEADER0);
    g_assert_cmphex(pvu_header0(qts, 1), ==, 0);
    pvu_clear(qts, 0);
    qtest_writel(qts, HC2_WR_GRP2, 0x3u << 4);
    card_read_to(qts, SDHCI0, 0, VA);
    g_assert_cmphex(pvu_header0(qts, 1), ==, PVU1_HEADER0);
    g_assert_cmphex(pvu_header0(qts, 0), ==, 0);
    pvu_clear(qts, 1);
    /* the RD port's group map is its own: the WR one's leaves a read */
    qtest_writel(qts, HC2_WR_MAP0, EPRIO_RESET);
    qtest_writel(qts, HC2_WR_GRP1, 0xau << 8);
    qtest_writel(qts, HC2_RD_MAP0, ATYPE(1) | ORDERID(2) | EPRIO_RESET);
    card_write_from(qts, SDHCI0, 1, VA);
    g_assert_cmphex(pvu_header0(qts, 1), ==, PVU1_HEADER0);
    g_assert_cmphex(pvu_header0(qts, 0), ==, 0);
    pvu_clear(qts, 1);
    qtest_writel(qts, HC2_RD_GRP1, 0xau << 8);
    card_write_from(qts, SDHCI0, 1, VA);
    g_assert_cmphex(pvu_header0(qts, 0), ==, PVU0_HEADER0);
    g_assert_cmphex(pvu_header0(qts, 1), ==, 0);
    stop(qts, img);
}

static void test_cross(void)
{
    char *img;
    QTestState *qts = emmc_start(&img);

    pvu_map_page(qts, 1, VA, PA);
    fill(qts, VA, 0);
    fill(qts, PA, 0);
    /* MMCSD1's WR map at ATYPE 1: MMCSD0's block lands on VA itself */
    qtest_writel(qts, RC_WR_MAP0, ATYPE(1) | EPRIO_RESET);
    card_read_to(qts, SDHCI0, 0, VA);
    g_assert_true(all(qts, VA, BLK0));
    g_assert_true(all(qts, PA, 0));
    g_assert_cmphex(pvu_header0(qts, 1), ==, 0);
    stop(qts, img);

    qts = sd_start(&img);
    pvu_map_page(qts, 1, VA, PA);
    fill(qts, VA, 0);
    fill(qts, PA, 0);
    /* MMCSD0's WR map at ATYPE 1: MMCSD1's block lands on VA itself */
    qtest_writel(qts, HC2_WR_MAP0, ATYPE(1) | EPRIO_RESET);
    card_read_to(qts, SDHCI1, 0, VA);
    g_assert_true(all(qts, VA, BLK0));
    g_assert_true(all(qts, PA, 0));
    g_assert_cmphex(pvu_header0(qts, 1), ==, 0);
    stop(qts, img);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-cbass-hc2-qos-mmcsd0/translate", test_translate);
    qtest_add_func("/j784s4-cbass-hc2-qos-mmcsd0/write", test_write);
    qtest_add_func("/j784s4-cbass-hc2-qos-mmcsd0/fault", test_fault);
    qtest_add_func("/j784s4-cbass-hc2-qos-mmcsd0/orderid", test_orderid);
    qtest_add_func("/j784s4-cbass-hc2-qos-mmcsd0/cross", test_cross);
    return g_test_run();
}
