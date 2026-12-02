/*
 * qtest for the address steps of TRM SPRUJ52E 6.7.4.3 (VPAC LDC
 * programming sequences): the upper base words MESH_BASE_H, RD_BASE_H and
 * RD_420C_BASE_H, the 16-byte alignment of the input bases and the line
 * offset RD_OFST, one case per statement of the rows L55, L83, L108
 * (mesh base), L70, L97 (input base), L71, L98 (line offset), L82, L107
 * (chroma base) of TRM 6.7.4.
 *
 * Control path only (no pixel is read back): each word is shown by where
 * hw/misc/ti-j784s4-vpac-ldc.c fetches.  A fetch from a hole of the SoC
 * map is an addressing error (ERR_STATUS VBUSMR_ERR 1, INTD VBUSM_RD_ERR),
 * one from DDR is clean, and the mesh table's entries decide
 * PIX_IBLK_OUTOFBOUND.  The map used: DDR 0x8000_0000-0xFFFF_FFFF, with
 * -m 3G a second bank from 0x8_8000_0000 (TRM Table 2-1 DDR high region),
 * nothing from 0x1_0000_0000 to 0x3_FFFF_FFFF.
 * Register offsets: TI's register workbook J784S4_Registers_Public_20250808
 * sheet 248_VPAC0 (LDC0_S_VBUSP_* rows, INTD group 1).  The fetch
 * addresses follow the model's HW-VERIFY(vpac-ldc) rule (the first byte of
 * a block's first row and the last byte of its last row are read).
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
#define LDC_MESHTABLE_CFG 0x020010
#define LDC_MESH_FRSZ   0x020014
#define LDC_COMPUTE_FRSZ 0x020018
#define LDC_INPUT_FRSZ  0x020020
#define LDC_OUT_BLKSZ   0x020024
#define LDC_MESH_BASE_H 0x020038
#define LDC_MESH_BASE_L 0x02003c
#define LDC_MESH_OFST   0x020040
#define LDC_RD_BASE_H   0x020044
#define LDC_RD_BASE_L   0x020048
#define LDC_RD_420C_BASE_H 0x02004c
#define LDC_RD_420C_BASE_L 0x020050
#define LDC_RD_OFST     0x020054
#define LDC_ERR_STATUS  0x020200
#define LDC_FR_PDFTCH   0x02020c
#define LDC_FR_MDFTCH   0x020210
#define LDC_OUTOFBOUND_BLK 0x02021c

/*
 * CTRL (workbook positions): LDC_EN [0], LDMAPEN [1], IP_DATAMODE [6:3];
 * the reset 0x22090 with IP_DFMT 8-bit and LDC_EN is YUV420 (NV12),
 * one-shot.
 */
#define CTRL_RUN        0x00022011
#define CTRL_LDMAPEN    BIT(1)
#define CTRL_Y_ONLY     ((CTRL_RUN & ~0x78u) | (1 << 3))    /* IP_DATAMODE 1 */

/* input planes and the mesh table in DDR (low words) */
#define DDR_LUMA        0x80000000u
#define DDR_CHROMA      0x80100000u
#define DDR_MESH        0x80200000u
/* the upper word of the DDR high region, 0x8_8000_0000 (-m 3G: 1 GiB) */
#define DDR_HI_H        8
/* an upper word with nothing behind it: 0x1_8000_0000 is in no region */
#define HOLE_H          1
/* one past the last byte of the DDR low region; a hole from there */
#define DDR_LO_END      0x100000000ULL

/* INTD group 1 (LDC0) */
#define EV_PIX_OUTB     BIT(0)
#define EV_FR_DONE      BIT(6)
#define EV_VBUSM_RD_ERR BIT(8)

/* ERR_STATUS */
#define ERR_P_IBLK_OUTB     BIT(0)
#define ERR_VBUSMR_ADDR     (1 << 8)        /* RSTATUS 1, addressing error */

#define WH(w, h)        (((h) << 16) | (w))
#define BLK(obw, obh, pixpad)   (((pixpad) << 16) | ((obh) << 8) | (obw))

/*
 * The one-block frame of the plane cases: a 16 x 8 output block at (0, 0)
 * of a 64 x 32 NV12 input, identity transform, PIXPAD 0, bicubic (HwPad
 * 2).  Its input block is columns 0-17 of lines 0-9: the luma fetch reads
 * RD_BASE + 0 and RD_BASE + 9 * OFST + 17, the chroma fetch (half the
 * lines) RD_420C_BASE + 0 and RD_420C_BASE + 4 * OFST + 17, and FR_PDFTCH
 * counts 32 bytes a row: 10 luma and 5 chroma rows.
 */
#define BLK_LUMA_LAST(ofst)     (9 * (ofst) + 17)
#define BLK_CHROMA_LAST(ofst)   (4 * (ofst) + 17)
#define BLK_PDFTCH              (32 * 10 + 32 * 5)
#define BLK_PDFTCH_Y            (32 * 10)

static uint32_t rd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, VPAC0 + off);
}

static void wr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, VPAC0 + off, v);
}

/* LDC0 on pipeline 0, all group 1 events enabled on VPAC_LEVEL_OUT_0 */
static QTestState *start(const char *args)
{
    QTestState *q = qtest_initf("-machine j784s4-evm,offscope-alarm=off %s",
                                args);

    wr(q, ENABLE, BIT(2));
    wr(q, HWA2_SCH, 1);
    wr(q, INTD_EN_L(0, 1), 0x1ff);
    wr(q, LDC_RD_BASE_L, DDR_LUMA);
    wr(q, LDC_RD_420C_BASE_L, DDR_CHROMA);
    return q;
}

/* @w x @h output pixels at (0, 0) from an @iw x @ih input, OBW x OBH */
static void setup(QTestState *q, int w, int h, int iw, int ih, int obw,
                  int obh)
{
    wr(q, LDC_COMPUTE_FRSZ, WH(w, h));
    wr(q, LDC_INPUT_FRSZ, WH(iw, ih));
    wr(q, LDC_OUT_BLKSZ, BLK(obw, obh, 0));
}

/*
 * One frame with CTRL = @ctrl (TRM 6.7.4.3.1 steps 18-20: LDC_EN, hts_init,
 * end of frame): the pipeline ends, the INTD group 1 status is FR_DONE plus
 * the error events @ev.  Returns ERR_STATUS; clears it (W1TC) and the
 * events.
 */
static uint32_t frame(QTestState *q, uint32_t ctrl, uint32_t ev)
{
    uint32_t err;

    wr(q, LDC_CTRL, ctrl);
    wr(q, PIPE_CTL(0), 1);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)), ==, ev | EV_FR_DONE);
    wr(q, INTD_CLR_L(0, 1), 0x1ff);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)), ==, 0);
    err = rd(q, LDC_ERR_STATUS);
    wr(q, LDC_ERR_STATUS, 0xffffffff);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    return err;
}

/* a frame without an error: ERR_STATUS 0, FR_DONE alone, @pdftch bytes */
static void frame_clean(QTestState *q, uint32_t ctrl, uint32_t pdftch)
{
    g_assert_cmphex(frame(q, ctrl, 0), ==, 0);
    g_assert_cmphex(rd(q, LDC_FR_PDFTCH), ==, pdftch);
}

/* a frame with a fetch from a hole: RSTATUS 1 and VBUSM_RD_ERR, no more */
static void frame_rd_err(QTestState *q, uint32_t ctrl, uint32_t pdftch)
{
    g_assert_cmphex(frame(q, ctrl, EV_VBUSM_RD_ERR), ==, ERR_VBUSMR_ADDR);
    g_assert_cmphex(rd(q, LDC_FR_PDFTCH), ==, pdftch);
}

/*
 * A mesh table of 9 x 5 entries, 48 bytes a row, at @base: a grid point
 * every 8 pixels (M 3) of a 64 x 32 frame.  With @bump grid column 3 has
 * delta(x) = -16.0 (S16Q3 in bits 15:0) from row 1 down, else all is 0.
 */
static void mesh_put(QTestState *q, uint64_t base, bool bump)
{
    for (int r = 0; r < 5; r++) {
        for (int c = 0; c < 9; c++) {
            qtest_writel(q, base + r * 48 + c * 4,
                         bump && c == 3 && r >= 1 ? 0x0000ff80 : 0);
        }
    }
}

/*
 * TRM 6.7.4.3.1 / .2 / .3, mesh table base: MESH_BASE_H
 * is the upper word of the mesh table's address.  Two tables with one low
 * word: a zero table at 0x8020_0000 and one with a bump in grid column 3
 * at 0x8_8020_0000.  MESH_BASE_H 0 reads the zero table (clean frame),
 * MESH_BASE_H 8 the one above 4 GB: the bump moves a border pixel of the
 * block at (16, 0) out of its bound (PIX_IBLK_OUTOFBOUND, OUTOFBOUND_BLK),
 * as /j784s4-vpac-ldc/mesh-outofbound has it for a table below 4 GB.  The
 * word is 16 bits wide; the mesh bytes fetched are the same either way.
 */
static void test_mesh_base_h(void)
{
    QTestState *q = start("-m 3G");
    const uint64_t hi = ((uint64_t)DDR_HI_H << 32) | DDR_MESH;

    setup(q, 64, 32, 64, 32, 16, 8);
    mesh_put(q, DDR_MESH, false);
    mesh_put(q, hi, true);
    g_assert_cmphex(qtest_readl(q, DDR_MESH + 48 + 12), ==, 0);
    g_assert_cmphex(qtest_readl(q, hi + 48 + 12), ==, 0x0000ff80);
    wr(q, LDC_MESH_BASE_L, DDR_MESH);
    wr(q, LDC_MESH_OFST, 48);
    wr(q, LDC_MESHTABLE_CFG, 3);
    wr(q, LDC_MESH_FRSZ, WH(64, 32));

    g_assert_cmphex(rd(q, LDC_MESH_BASE_H), ==, 0);
    frame_clean(q, CTRL_RUN | CTRL_LDMAPEN, 160 * 44 + 160 * 22);
    g_assert_cmphex(rd(q, LDC_FR_MDFTCH), ==, 768);
    g_assert_cmphex(rd(q, LDC_OUTOFBOUND_BLK), ==, 0);

    wr(q, LDC_MESH_BASE_H, 0xffff0000 | DDR_HI_H);
    g_assert_cmphex(rd(q, LDC_MESH_BASE_H), ==, DDR_HI_H);
    g_assert_cmphex(frame(q, CTRL_RUN | CTRL_LDMAPEN, EV_PIX_OUTB), ==,
                    ERR_P_IBLK_OUTB);
    g_assert_cmphex(rd(q, LDC_OUTOFBOUND_BLK), ==, WH(16, 0));
    g_assert_cmphex(rd(q, LDC_FR_MDFTCH), ==, 768);

    /* back below 4 GB: the zero table again */
    wr(q, LDC_MESH_BASE_H, 0);
    frame_clean(q, CTRL_RUN | CTRL_LDMAPEN, 160 * 44 + 160 * 22);
    g_assert_cmphex(rd(q, LDC_FR_MDFTCH), ==, 768);
    qtest_quit(q);
}

/*
 * TRM 6.7.4.3.2 / .3, input base: RD_BASE_H is the upper word
 * of the luma plane's address.  With RD_BASE_L 0x8000_0000 the plane is in
 * DDR for RD_BASE_H 0 and 8 (the frame above 4 GB, 0x8_8000_0000) and in
 * no region for RD_BASE_H 1 (0x1_8000_0000): the fetch is an addressing
 * error.  Y-only data fetches the same luma plane.  The chroma base is
 * not moved by the luma word.
 */
static void test_rd_base_h(void)
{
    QTestState *q = start("-m 3G");

    setup(q, 16, 8, 64, 32, 16, 8);
    g_assert_cmphex(rd(q, LDC_RD_BASE_H), ==, 0);
    frame_clean(q, CTRL_RUN, BLK_PDFTCH);

    wr(q, LDC_RD_BASE_H, 0xffff0000 | DDR_HI_H);
    g_assert_cmphex(rd(q, LDC_RD_BASE_H), ==, DDR_HI_H);
    g_assert_cmphex(rd(q, LDC_RD_420C_BASE_H), ==, 0);
    frame_clean(q, CTRL_RUN, BLK_PDFTCH);

    wr(q, LDC_RD_BASE_H, HOLE_H);
    frame_rd_err(q, CTRL_RUN, BLK_PDFTCH);
    frame_rd_err(q, CTRL_Y_ONLY, BLK_PDFTCH_Y);

    wr(q, LDC_RD_BASE_H, 0);
    frame_clean(q, CTRL_RUN, BLK_PDFTCH);
    qtest_quit(q);
}

/*
 * TRM 6.7.4.3.2 / .3, NV12 UV plane base: RD_420C_BASE_H is
 * the upper word of the chroma plane's address, used only by the data
 * modes that have a chroma plane.  RD_420C_BASE_L 0x8010_0000: in DDR for
 * RD_420C_BASE_H 0 and 8, in no region for 1: an addressing error in NV12
 * and none with Y-only data.
 */
static void test_rd_420c_base_h(void)
{
    QTestState *q = start("-m 3G");

    setup(q, 16, 8, 64, 32, 16, 8);
    g_assert_cmphex(rd(q, LDC_RD_420C_BASE_H), ==, 0);
    frame_clean(q, CTRL_RUN, BLK_PDFTCH);

    wr(q, LDC_RD_420C_BASE_H, 0xffff0000 | DDR_HI_H);
    g_assert_cmphex(rd(q, LDC_RD_420C_BASE_H), ==, DDR_HI_H);
    g_assert_cmphex(rd(q, LDC_RD_BASE_H), ==, 0);
    frame_clean(q, CTRL_RUN, BLK_PDFTCH);

    wr(q, LDC_RD_420C_BASE_H, HOLE_H);
    frame_rd_err(q, CTRL_RUN, BLK_PDFTCH);
    frame_clean(q, CTRL_Y_ONLY, BLK_PDFTCH_Y);

    wr(q, LDC_RD_420C_BASE_H, 0);
    frame_clean(q, CTRL_RUN, BLK_PDFTCH);
    qtest_quit(q);
}

/*
 * L70, L97, L82, L107 ("16-byte aligned"): the low 4 bits of RD_BASE_L and
 * RD_420C_BASE_L do not move the fetch.  The plane is put so that its
 * block's last byte is 15 bytes under the end of DDR (0xFFFF_FFF1) with
 * RD_OFST 0x40: clean with the low bits 0 and with the low bits Fh (bytes
 * counted, the last one would be at 0x1_0000_0000, a hole), and an
 * addressing error with the base 16 bytes up.
 */
static void test_rd_base_align(void)
{
    QTestState *q = start("");
    const uint32_t luma = DDR_LO_END - 15 - BLK_LUMA_LAST(0x40);
    const uint32_t chroma = DDR_LO_END - 15 - BLK_CHROMA_LAST(0x40);

    g_assert_cmphex(luma & 0xf, ==, 0);
    g_assert_cmphex(chroma & 0xf, ==, 0);
    setup(q, 16, 8, 64, 32, 16, 8);
    wr(q, LDC_RD_OFST, 0x40);

    wr(q, LDC_RD_BASE_L, luma);
    frame_clean(q, CTRL_RUN, BLK_PDFTCH);
    wr(q, LDC_RD_BASE_L, luma | 0xf);
    frame_clean(q, CTRL_RUN, BLK_PDFTCH);
    wr(q, LDC_RD_BASE_L, luma + 0x10);
    frame_rd_err(q, CTRL_RUN, BLK_PDFTCH);
    wr(q, LDC_RD_BASE_L, DDR_LUMA);

    wr(q, LDC_RD_420C_BASE_L, chroma);
    frame_clean(q, CTRL_RUN, BLK_PDFTCH);
    wr(q, LDC_RD_420C_BASE_L, chroma | 0xf);
    frame_clean(q, CTRL_RUN, BLK_PDFTCH);
    wr(q, LDC_RD_420C_BASE_L, chroma + 0x10);
    frame_rd_err(q, CTRL_RUN, BLK_PDFTCH);
    qtest_quit(q);
}

/*
 * TRM 6.7.4.3.2 / .3, input line offset: RD_OFST OFST is the
 * distance in bytes between two lines of the input planes, a multiple of
 * 16 (the low 4 bits are not used).  A luma plane whose line 9 ends 15
 * bytes under the end of DDR with OFST 0x40 is clean with 0x40, 0x4F and
 * 0 and leaves DDR with 0x50 (addressing error); the same with OFST 0x100
 * against 0x110 for a plane 9 * 0x100 + 32 bytes under the end, which
 * OFST 0x40 keeps well inside.  The chroma plane steps by the same OFST
 * (4 lines down for the block's 5 chroma rows).
 */
static void test_rd_ofst(void)
{
    QTestState *q = start("");

    setup(q, 16, 8, 64, 32, 16, 8);
    g_assert_cmphex(rd(q, LDC_RD_OFST), ==, 0);

    wr(q, LDC_RD_BASE_L, DDR_LO_END - 15 - BLK_LUMA_LAST(0x40));
    frame_clean(q, CTRL_RUN, BLK_PDFTCH);
    wr(q, LDC_RD_OFST, 0x40);
    g_assert_cmphex(rd(q, LDC_RD_OFST), ==, 0x40);
    frame_clean(q, CTRL_RUN, BLK_PDFTCH);
    wr(q, LDC_RD_OFST, 0x4f);
    frame_clean(q, CTRL_RUN, BLK_PDFTCH);
    wr(q, LDC_RD_OFST, 0x50);
    frame_rd_err(q, CTRL_RUN, BLK_PDFTCH);
    frame_rd_err(q, CTRL_Y_ONLY, BLK_PDFTCH_Y);

    wr(q, LDC_RD_BASE_L, DDR_LO_END - 15 - BLK_LUMA_LAST(0x100));
    wr(q, LDC_RD_OFST, 0x40);
    frame_clean(q, CTRL_RUN, BLK_PDFTCH);
    wr(q, LDC_RD_OFST, 0x100);
    frame_clean(q, CTRL_RUN, BLK_PDFTCH);
    wr(q, LDC_RD_OFST, 0x110);
    frame_rd_err(q, CTRL_RUN, BLK_PDFTCH);
    wr(q, LDC_RD_BASE_L, DDR_LUMA);
    frame_clean(q, CTRL_RUN, BLK_PDFTCH);

    /* the chroma plane at the end of DDR, the luma plane at its start */
    wr(q, LDC_RD_420C_BASE_L, DDR_LO_END - 15 - BLK_CHROMA_LAST(0x40));
    wr(q, LDC_RD_OFST, 0x40);
    frame_clean(q, CTRL_RUN, BLK_PDFTCH);
    wr(q, LDC_RD_OFST, 0x50);
    frame_rd_err(q, CTRL_RUN, BLK_PDFTCH);
    frame_clean(q, CTRL_Y_ONLY, BLK_PDFTCH_Y);
    wr(q, LDC_RD_OFST, 0);
    frame_clean(q, CTRL_RUN, BLK_PDFTCH);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-vpac-ldc-rows3/mesh-base-h", test_mesh_base_h);
    qtest_add_func("/j784s4-vpac-ldc-rows3/rd-base-h", test_rd_base_h);
    qtest_add_func("/j784s4-vpac-ldc-rows3/rd-420c-base-h",
                   test_rd_420c_base_h);
    qtest_add_func("/j784s4-vpac-ldc-rows3/rd-base-align",
                   test_rd_base_align);
    qtest_add_func("/j784s4-vpac-ldc-rows3/rd-ofst", test_rd_ofst);
    return g_test_run();
}
