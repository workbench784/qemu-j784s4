/*
 * qtest for rows L5, L15 and L41 (mesh half) of
 * TRM 6.7.4: TRM SPRUJ52E 6.7.4.2.1 (HTS between the
 * VPAC blocks and the DMA), 6.7.4.2.9.1 with 6.7.4.2.4.1.1 (every output
 * pixel of a block inside the corners' box plus PIXPAD) and 6.7.4.2.4.1.8
 * (MESH_IBLK_MEMOVF by an input block side over 1010).
 * Model: hw/misc/ti-j784s4-vpac.c, hw/misc/ti-j784s4-vpac-ldc.c.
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
#define HWA2_HOP        0x0105c4
#define HWA6_SCH        0x010f40
#define HWA6_HOP        0x010f44
#define DMA48_SCH       0x016340
#define DMA48_HOP       0x016344
#define NF_CONTROL      0x0c2004

#define LDC_CTRL        0x020008
#define LDC_MESHTABLE_CFG 0x020010
#define LDC_MESH_FRSZ   0x020014
#define LDC_COMPUTE_FRSZ 0x020018
#define LDC_INITXY      0x02001c
#define LDC_INPUT_FRSZ  0x020020
#define LDC_OUT_BLKSZ   0x020024
#define LDC_AFF_AB      0x020028
#define LDC_AFF_EF      0x020030
#define LDC_MESH_BASE_L 0x02003c
#define LDC_MESH_OFST   0x020040
#define LDC_RD_BASE_L   0x020048
#define LDC_RD_420C_BASE_L 0x020050
#define LDC_ERR_STATUS  0x020200
#define LDC_FR_MDFTCH   0x020210
#define LDC_PIXMEMOVF_BLK 0x020214
#define LDC_MESHMEMOVF_BLK 0x020218
#define LDC_OUTOFBOUND_BLK 0x02021c

/* CTRL: reset 0x22090 with IP_DFMT 8-bit and LDC_EN (YUV420, one-shot) */
#define CTRL_RUN        0x00022011
#define CTRL_LDC_EN     BIT(0)
#define CTRL_LDMAPEN    BIT(1)
#define CTRL_BUSY       BIT(2)

#define DDR_LUMA        0x80000000u
#define DDR_CHROMA      0x80100000u
#define DDR_MESH        0x80200000u

/* INTD group 1 (LDC0) and ERR_STATUS */
#define EV_PIX_OUTB     BIT(0)
#define EV_MESH_MEMOVF  BIT(3)
#define EV_FR_DONE      BIT(6)
#define ERR_P_IBLK_OUTB     BIT(0)
#define ERR_M_IBLK_MEMOVF   BIT(4)

#define WH(w, h)        (((uint32_t)(h) << 16) | (w))
#define BLK(w, h, pad)  (((uint32_t)(pad) << 16) | ((h) << 8) | (w))
#define SCH_STATE(v)    extract32(v, 7, 4)
#define HOP_TDONE(v)    extract32(v, 17, 13)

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
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    wr(q, ENABLE, BIT(2));
    wr(q, HWA2_SCH, 1);
    wr(q, INTD_EN_L(0, 1), 0x1ff);
    wr(q, LDC_RD_BASE_L, DDR_LUMA);
    wr(q, LDC_RD_420C_BASE_L, DDR_CHROMA);
    return q;
}

/* A zero mesh table (fresh RAM), @ofst bytes a row, MESHTABLE_CFG.M @m */
static void setup_mesh(QTestState *q, int w, int h, int ofst, int m)
{
    wr(q, LDC_MESH_BASE_L, DDR_MESH);
    wr(q, LDC_MESH_OFST, ofst);
    wr(q, LDC_MESHTABLE_CFG, m);
    wr(q, LDC_MESH_FRSZ, WH(w, h));
}

/* One frame: FR_DONE plus the events @ev; returns and clears ERR_STATUS */
static uint32_t frame(QTestState *q, uint32_t ctrl, uint32_t ev)
{
    uint32_t err;

    wr(q, LDC_CTRL, ctrl);
    wr(q, PIPE_CTL(0), 1);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)), ==, ev | EV_FR_DONE);
    wr(q, INTD_CLR_L(0, 1), 0x1ff);
    err = rd(q, LDC_ERR_STATUS);
    wr(q, LDC_ERR_STATUS, 0xffffffff);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    return err;
}

/*
 * TRM 6.7.4.2.1: the HTS carries the messages between LDC, the other
 * blocks and the DMA.  One pipeline of LDC (HWA2, head of pipe, 8 blocks),
 * NF (HWA6) and the DMA scheduler DMA48: while NF is clock-gated the LDC
 * frame does not end either (BUSY, no FR_DONE, all three schedulers
 * running); once NF runs all three end together, the consumers with LDC's
 * task count, with LDC FR_DONE, NF FRAME_DONE, the task-done events of
 * HWA2 and HWA6 and PIPE_DONE_0.
 */
static void test_l5_hts_ldc_nf_dma(void)
{
    QTestState *q = start();
    const uint32_t hts_ev = BIT(0) | BIT(9) | BIT(13);

    wr(q, LDC_COMPUTE_FRSZ, WH(64, 32));
    wr(q, LDC_INPUT_FRSZ, WH(64, 32));
    wr(q, LDC_OUT_BLKSZ, BLK(16, 8, 0));
    wr(q, NF_CONTROL, 0);
    wr(q, HWA2_HOP, BIT(16) | (8 << 1) | 1);            /* head, 8 tasks */
    wr(q, HWA6_SCH, 0x1000 | 1);
    wr(q, HWA6_HOP, BIT(16) | (8 << 1));
    wr(q, DMA48_SCH, 0x1000 | 1);
    wr(q, DMA48_HOP, BIT(16) | (8 << 1));
    wr(q, INTD_EN_L(0, 2), BIT(8));                     /* NF FRAME_DONE */
    wr(q, INTD_EN_L(0, 3), hts_ev);
    wr(q, LDC_CTRL, CTRL_RUN);
    wr(q, PIPE_CTL(0), 1);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 1);         /* held by NF */
    g_assert_cmphex(rd(q, LDC_CTRL), ==, CTRL_RUN | CTRL_BUSY);
    g_assert_cmphex(SCH_STATE(rd(q, HWA2_SCH)), ==, 1);
    g_assert_cmphex(SCH_STATE(rd(q, HWA6_SCH)), ==, 1);
    g_assert_cmphex(SCH_STATE(rd(q, DMA48_SCH)), ==, 1);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 3)), ==, 0);

    wr(q, ENABLE, BIT(2) | BIT(5));                     /* NF runs */
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 0);
    g_assert_cmphex(rd(q, LDC_CTRL), ==, CTRL_RUN & ~CTRL_LDC_EN);
    g_assert_cmphex(SCH_STATE(rd(q, HWA2_SCH)), ==, 0);
    g_assert_cmphex(SCH_STATE(rd(q, HWA6_SCH)), ==, 0);
    g_assert_cmphex(SCH_STATE(rd(q, DMA48_SCH)), ==, 0);
    g_assert_cmphex(HOP_TDONE(rd(q, HWA2_HOP)), ==, 8);
    g_assert_cmphex(HOP_TDONE(rd(q, HWA6_HOP)), ==, 8);
    g_assert_cmphex(HOP_TDONE(rd(q, DMA48_HOP)), ==, 8);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)), ==, EV_FR_DONE);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 2)), ==, BIT(8));
    g_assert_cmphex(rd(q, INTD_ST_L(0, 3)), ==, hts_ev);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    qtest_quit(q);
}

/*
 * TRM 6.7.4.2.9.1 and 6.7.4.2.4.1.1: every output pixel of a block,
 * not only its border, must map inside the corners' box plus PIXPAD.
 * 64 x 32 in two 32 x 32 blocks, a mesh grid point every 8 pixels; the one
 * at (48, 16), in the middle of block (32, 0), moves the input 24 pixels
 * left: output pixel (48, 16) reads column 24, 8 left of the box (32-63),
 * and no border pixel of the block moves.  PIXPAD 0 and 7: P_IBLK_OUTB,
 * PIX_IBLK_OUTOFBOUND and OUTOFBOUND_BLK (32, 0); PIXPAD 8 covers it.
 */
static void test_l15_interior_pixel(void)
{
    QTestState *q = start();
    const uint32_t ctrl = CTRL_RUN | CTRL_LDMAPEN;

    wr(q, LDC_COMPUTE_FRSZ, WH(64, 32));
    wr(q, LDC_INPUT_FRSZ, WH(64, 32));
    wr(q, LDC_OUT_BLKSZ, BLK(32, 32, 0));
    setup_mesh(q, 64, 32, 48, 3);
    g_assert_cmphex(frame(q, ctrl, 0), ==, 0);
    g_assert_cmphex(rd(q, LDC_FR_MDFTCH), ==, 320);

    qtest_writel(q, DDR_MESH + 2 * 48 + 6 * 4, 0x0000ff40);    /* dx -24.0 */
    g_assert_cmphex(frame(q, ctrl, EV_PIX_OUTB), ==, ERR_P_IBLK_OUTB);
    g_assert_cmphex(rd(q, LDC_OUTOFBOUND_BLK), ==, WH(32, 0));
    wr(q, LDC_OUT_BLKSZ, BLK(32, 32, 7));
    g_assert_cmphex(frame(q, ctrl, EV_PIX_OUTB), ==, ERR_P_IBLK_OUTB);
    wr(q, LDC_OUT_BLKSZ, BLK(32, 32, 8));
    g_assert_cmphex(frame(q, ctrl, 0), ==, 0);
    /* without the mesh the same table is not read */
    wr(q, LDC_OUT_BLKSZ, BLK(32, 32, 0));
    g_assert_cmphex(frame(q, CTRL_RUN, 0), ==, 0);
    qtest_quit(q);
}

/*
 * L41 (mesh half), TRM 6.7.4.2.4.1.8 and 6.7.4.3.5 item 3: with the mesh an
 * input block side over 1010 gives MESH_IBLK_MEMOVF.  One 248 x 2 output
 * block at (0, 2) scaled by A = 4.0625, a zero mesh (33 x 2 grid points,
 * 288 bytes, far below a mesh bank): the corners span 1004 input pixels,
 * the block is 1010 wide with PIXPAD 1 (clean) and 1012 with PIXPAD 2:
 * M_IBLK_MEMOVF, MESH_IBLK_MEMOVF and MESHMEMOVF_BLK, not the pixel event
 * (1012 is under 1023), and nothing without LDMAPEN.  The same for the
 * height with an 8 x 248 block at (8, 0) scaled by E.
 */
static void test_l41_mesh_iblk_side(void)
{
    QTestState *q = start();
    const uint32_t ctrl = CTRL_RUN | CTRL_LDMAPEN;

    wr(q, LDC_INITXY, WH(0, 2));
    wr(q, LDC_COMPUTE_FRSZ, WH(248, 2));
    wr(q, LDC_INPUT_FRSZ, WH(1024, 4));
    wr(q, LDC_AFF_AB, 0x4100);                          /* a = 4.0625 */
    setup_mesh(q, 1024, 4, 144, 5);
    wr(q, LDC_OUT_BLKSZ, BLK(248, 2, 1));
    g_assert_cmphex(frame(q, ctrl, 0), ==, 0);
    g_assert_cmphex(rd(q, LDC_FR_MDFTCH), ==, 288);
    wr(q, LDC_OUT_BLKSZ, BLK(248, 2, 2));
    g_assert_cmphex(frame(q, CTRL_RUN, 0), ==, 0);
    g_assert_cmphex(rd(q, LDC_MESHMEMOVF_BLK), ==, 0);
    g_assert_cmphex(frame(q, ctrl, EV_MESH_MEMOVF), ==, ERR_M_IBLK_MEMOVF);
    g_assert_cmphex(rd(q, LDC_MESHMEMOVF_BLK), ==, WH(0, 2));
    g_assert_cmphex(rd(q, LDC_FR_MDFTCH), ==, 288);     /* still fetched */
    g_assert_cmphex(rd(q, LDC_PIXMEMOVF_BLK), ==, 0);

    wr(q, LDC_INITXY, WH(8, 0));
    wr(q, LDC_COMPUTE_FRSZ, WH(8, 248));
    wr(q, LDC_INPUT_FRSZ, WH(16, 1024));
    wr(q, LDC_AFF_AB, 0x1000);
    wr(q, LDC_AFF_EF, 0x4100);                          /* e = 4.0625 */
    setup_mesh(q, 16, 1024, 16, 5);
    wr(q, LDC_OUT_BLKSZ, BLK(8, 248, 1));
    g_assert_cmphex(frame(q, ctrl, 0), ==, 0);
    g_assert_cmphex(rd(q, LDC_MESHMEMOVF_BLK), ==, WH(0, 2));  /* kept */
    wr(q, LDC_OUT_BLKSZ, BLK(8, 248, 2));
    g_assert_cmphex(frame(q, ctrl, EV_MESH_MEMOVF), ==, ERR_M_IBLK_MEMOVF);
    g_assert_cmphex(rd(q, LDC_MESHMEMOVF_BLK), ==, WH(8, 0));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-vpac-ldc-rows2/l5-hts-ldc-nf-dma",
                   test_l5_hts_ldc_nf_dma);
    qtest_add_func("/j784s4-vpac-ldc-rows2/l15-interior-pixel",
                   test_l15_interior_pixel);
    qtest_add_func("/j784s4-vpac-ldc-rows2/l41-mesh-iblk-side",
                   test_l41_mesh_iblk_side);
    return g_test_run();
}
