/*
 * qtest for behaviours of TRM SPRUJ52E 6.7.4 (VPAC LDC) that firmware sees
 * and that the VPAC model already does (hw/misc/ti-j784s4-vpac.c,
 * hw/misc/ti-j784s4-vpac-ldc.c), rows of TRM 6.7.4.
 * Register offsets and resets: TI's register workbook
 * J784S4_Registers_Public_20250808 sheet 248_VPAC0 (LDC0_S_VBUSP_* rows,
 * INTD group 1).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"

#define VPAC0           0x03800000ULL

#define ENABLE          0x000004
#define INTD_EN_L(n, k) (0x004100 + (n) * 0x20 + (k) * 4)
#define INTD_ST_L(n, k) (0x004500 + (n) * 0x20 + (k) * 4)
#define INTD_CLR_L(n, k) (0x004700 + (n) * 0x20 + (k) * 4)
#define PIPE_CTL(p)     (0x010000 + (p) * 4)
#define HWA2_SCH        0x0105c0

#define LDC_CTRL        0x020008
#define LDC_COMPUTE_FRSZ 0x020018
#define LDC_INPUT_FRSZ  0x020020
#define LDC_OUT_BLKSZ   0x020024
#define LDC_AFF_CD      0x02002c
#define LDC_REGN_W12    0x0200e0
#define LDC_REGN_W3     0x0200e4
#define LDC_REGN_H12    0x0200e8
#define LDC_REGN_H3     0x0200ec
#define LDC_REGION_CTRL(j)  (0x020100 + (j) * 8)
#define LDC_REGION_BLKSZ(j) (0x020104 + (j) * 8)
#define LDC_ERR_STATUS  0x020200
#define LDC_PIXMEMOVF_BLK 0x020214

/* CTRL: reset 0x22090 with IP_DFMT 8-bit and LDC_EN (YUV420, one-shot) */
#define CTRL_RUN        0x00022011
#define CTRL_EN         BIT(0)
#define CTRL_BUSY       BIT(2)
#define CTRL_REGMODE_EN BIT(14)

/* INTD group 1 (LDC0) */
#define EV_PIX_MEMOVF   BIT(2)
#define EV_IFR_OUTB     BIT(4)
#define EV_FR_DONE      BIT(6)

/* ERR_STATUS */
#define ERR_IFRAME_OUTB     BIT(2)
#define ERR_P_IBLK_MEMOVF   BIT(3)

/* an output block whose input block overflows a bank (see the LDC qtest) */
#define BLK_OVF         ((254 << 8) | 248)
#define BLK_OK          ((8 << 8) | 16)

static uint32_t rd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, VPAC0 + off);
}

static void wr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, VPAC0 + off, v);
}

/* LDC0 on pipeline 0, all group 1 events enabled on VPAC_LEVEL_OUT_0 */
static QTestState *start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    wr(q, ENABLE, BIT(2));
    wr(q, HWA2_SCH, 1);
    wr(q, INTD_EN_L(0, 1), 0x1ff);
    return q;
}

static void run_frame(QTestState *q)
{
    wr(q, PIPE_CTL(0), 1);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 0);
}

/*
 * TRM 6.7.4.2.19 / 6.7.4.3.5 item 4: the LDC waits for hts_init once
 * enabled, so LDC_EN has to be set before the pipeline starts.  Started
 * without it, the LDC task does not run: no BUSY, no FR_DONE, the pipeline
 * holds; LDC_EN written then lets the frame end, and in one-shot mode
 * LDC_EN clears at its end (6.7.4.3.1 steps 18-20).
 */
static void test_en_before_init(void)
{
    QTestState *q = start();

    wr(q, LDC_COMPUTE_FRSZ, (32 << 16) | 64);
    wr(q, LDC_INPUT_FRSZ, (32 << 16) | 64);
    wr(q, LDC_OUT_BLKSZ, BLK_OK);
    wr(q, LDC_CTRL, CTRL_RUN & ~CTRL_EN);
    wr(q, PIPE_CTL(0), 1);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 1);         /* held */
    g_assert_cmphex(rd(q, LDC_CTRL) & CTRL_BUSY, ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)), ==, 0);
    wr(q, LDC_CTRL, CTRL_RUN);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)), ==, EV_FR_DONE);
    g_assert_cmphex(rd(q, LDC_CTRL) & CTRL_EN, ==, 0);  /* one-shot */
    qtest_quit(q);
}

/*
 * TRM 6.7.4.2.4.1.3: an error event comes for the first occurrence in each
 * frame: cleared after one frame (ERR_STATUS W1TC, INTD STATUS_CLR), the
 * same error in the next frame sets both again.
 */
static void test_error_each_frame(void)
{
    QTestState *q = start();

    wr(q, LDC_COMPUTE_FRSZ, (32 << 16) | 64);
    wr(q, LDC_INPUT_FRSZ, (32 << 16) | 64);
    wr(q, LDC_OUT_BLKSZ, BLK_OK);
    wr(q, LDC_AFF_CD, 16 << 3);                         /* c = 16.0 */
    for (int i = 0; i < 2; i++) {
        wr(q, LDC_CTRL, CTRL_RUN);
        run_frame(q);
        g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, ERR_IFRAME_OUTB);
        g_assert_cmphex(rd(q, INTD_ST_L(0, 1)), ==, EV_IFR_OUTB | EV_FR_DONE);
        wr(q, LDC_ERR_STATUS, ERR_IFRAME_OUTB);
        wr(q, INTD_CLR_L(0, 1), EV_IFR_OUTB | EV_FR_DONE);
        g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
        g_assert_cmphex(rd(q, INTD_ST_L(0, 1)), ==, 0);
    }
    qtest_quit(q);
}

/*
 * TRM 6.7.4.2.10, 6.7.4.2.10.1-2: a 2x2 split by W3 = H3 = 0 keeps the 3x3
 * numbering, regions run in raster order each with its own block size:
 * region 2 (zero width) is absent even with an overflowing block size,
 * region 3 is the lower-left one, and it is the first to overflow
 * (PIXMEMOVF_BLK = its upper-left output pixel, X 0, Y = H1).
 */
static void test_regions_2x2(void)
{
    QTestState *q = start();

    wr(q, LDC_COMPUTE_FRSZ, (508 << 16) | 496);
    wr(q, LDC_INPUT_FRSZ, (508 << 16) | 496);
    wr(q, LDC_REGN_W12, (240 << 16) | 256);             /* W2, W1 */
    wr(q, LDC_REGN_W3, 0);
    wr(q, LDC_REGN_H12, (254 << 16) | 254);             /* H2, H1 */
    wr(q, LDC_REGN_H3, 0);
    for (int j = 0; j < 9; j++) {
        g_assert_cmphex(rd(q, LDC_REGION_CTRL(j)), ==, 1);
        wr(q, LDC_REGION_BLKSZ(j), BLK_OK);
    }
    wr(q, LDC_REGION_BLKSZ(2), BLK_OVF);                /* absent */
    wr(q, LDC_REGION_BLKSZ(3), BLK_OVF);                /* lower left */
    wr(q, LDC_CTRL, CTRL_RUN | CTRL_REGMODE_EN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, ERR_P_IBLK_MEMOVF);
    g_assert_cmphex(rd(q, LDC_PIXMEMOVF_BLK), ==, (254 << 16) | 0);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)), ==, EV_PIX_MEMOVF | EV_FR_DONE);
    /* region 3 skipped (REGION_CTRL_3 ENABLE 0): a clean frame */
    wr(q, LDC_ERR_STATUS, 0xffffffff);
    wr(q, LDC_REGION_CTRL(3), 0);
    wr(q, LDC_CTRL, CTRL_RUN | CTRL_REGMODE_EN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-vpac-ldc-behav/en-before-init",
                   test_en_before_init);
    qtest_add_func("/j784s4-vpac-ldc-behav/error-each-frame",
                   test_error_each_frame);
    qtest_add_func("/j784s4-vpac-ldc-behav/regions-2x2", test_regions_2x2);
    return g_test_run();
}
