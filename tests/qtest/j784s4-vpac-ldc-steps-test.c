/*
 * qtest for the data-format, interpolation, affine and region steps of
 * TRM SPRUJ52E 6.7.4.3 (VPAC LDC programming sequences), the fields no
 * other case sets: IP_DATAMODE YUV422 interleaved (UYVY, 0), IP_DFMT
 * 12-bit packed and unpacked, CFG YINT_TYP bilinear, the affine
 * parameters B and D, and PIXPAD of REGION_OUT_BLKSZ_j.  Rows L44, L45,
 * L48, L57, L58, L67, L85, L86, L94, L110, L111 of
 * TRM 6.7.4.
 *
 * Control path only (no pixel is read or written): each field is shown by
 * what hw/misc/ti-j784s4-vpac-ldc.c makes of it that firmware can read,
 * the pixel bytes fetched (FR_PDFTCH), the planes read (a plane in a hole
 * of the SoC map is an addressing error, ERR_STATUS VBUSMR_ERR 1 and INTD
 * VBUSM_RD_ERR) and the error bits (IFR_OUTOFBOUND, PIX_IBLK_OUTOFBOUND).
 * The fetch rule (an input block row from the 16-byte word of its first
 * byte to the one of its last, clipped to INPUT_FRSZ) and the HwPad (2
 * for bicubic, 1 for bilinear) are the model's HW-VERIFY(vpac-ldc)
 * readings.  Register offsets: TI's register workbook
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
#define LDC_CFG         0x02000c
#define LDC_MESHTABLE_CFG 0x020010
#define LDC_MESH_FRSZ   0x020014
#define LDC_COMPUTE_FRSZ 0x020018
#define LDC_INPUT_FRSZ  0x020020
#define LDC_OUT_BLKSZ   0x020024
#define LDC_AFF_AB      0x020028
#define LDC_AFF_CD      0x02002c
#define LDC_MESH_BASE_L 0x02003c
#define LDC_MESH_OFST   0x020040
#define LDC_RD_BASE_L   0x020048
#define LDC_RD_420C_BASE_L 0x020050
#define LDC_REGN_W12_SZ 0x0200e0
#define LDC_REGN_H12_SZ 0x0200e8
#define LDC_REGION_OUT_BLKSZ(j) (0x020104 + (j) * 8)
#define LDC_ERR_STATUS  0x020200
#define LDC_FR_PDFTCH   0x02020c
#define LDC_OUTOFBOUND_BLK 0x02021c

/*
 * CTRL (workbook positions): LDC_EN [0], LDMAPEN [1], IP_DATAMODE [6:3],
 * IP_DFMT [8:7], REGMODE_EN [14]; CTRL_RUN is the reset 0x22090 with
 * IP_DFMT 8-bit and LDC_EN: YUV420 (NV12), one-shot.
 */
#define CTRL_RUN        0x00022011
#define CTRL_LDMAPEN    BIT(1)
#define CTRL_REGMODE_EN BIT(14)
#define CTRL_MODE(m)    ((CTRL_RUN & ~0x78u) | ((m) << 3))
#define CTRL_DFMT(f)    (CTRL_RUN | ((f) << 7))
#define CFG_YINT_TYP    BIT(6)

/* input planes and the mesh table in DDR; 0x1000 is a hole of the map */
#define DDR_LUMA        0x80000000u
#define DDR_CHROMA      0x80100000u
#define DDR_MESH        0x80200000u
#define HOLE            0x00001000u

/* INTD group 1 (LDC0) */
#define EV_PIX_OUTB     BIT(0)
#define EV_IFR_OUTB     BIT(4)
#define EV_FR_DONE      BIT(6)
#define EV_VBUSM_RD_ERR BIT(8)

/* ERR_STATUS */
#define ERR_P_IBLK_OUTB     BIT(0)
#define ERR_IFRAME_OUTB     BIT(2)
#define ERR_VBUSMR_ADDR     (1 << 8)        /* RSTATUS 1, addressing error */

#define WH(w, h)        (((h) << 16) | (w))
#define BLK(obw, obh, pixpad)   (((pixpad) << 16) | ((obh) << 8) | (obw))

/* S16Q12 affine parameters A, B (AFF_AB) and D (AFF_CD [31:16]) */
#define Q12(v)          ((uint32_t)(uint16_t)(int16_t)((v) * 4096))
#define AFF_AB(a, b)    ((Q12(b) << 16) | Q12(a))
#define AFF_D(d)        (Q12(d) << 16)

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

/*
 * The one-block frame of the format cases: a 24 x 8 output block at
 * (0, 0) of a 64 x 32 input, identity transform, PIXPAD 0.  With bicubic
 * (HwPad 2) its input block is columns 0-25 (26 pixels) of lines 0-9: ten
 * luma rows and, in YUV420, five chroma rows (lines 0-9 halved), each row
 * rounded to 16 bytes.
 */
#define FMT_W           24

/*
 * TRM 6.7.4.3.1 / .2 / .3, IP_DATAMODE UYVY (0) or NV12
 * (2): NV12 fetches 26 bytes (32 counted) from ten luma and five chroma
 * rows: 480 bytes, and reads the chroma plane (a chroma base in a hole is
 * an addressing error).  YUV422 interleaved (UYVY) is one plane of two
 * bytes a pixel: 52 bytes (64 counted) from ten rows, 640 bytes, and no
 * chroma read (the same hole is clean).
 */
static void test_data_mode(void)
{
    QTestState *q = start();

    setup(q, FMT_W, 8, 64, 32, FMT_W, 8);
    frame_clean(q, CTRL_MODE(2), 32 * 10 + 32 * 5);
    frame_clean(q, CTRL_MODE(0), 64 * 10);
    wr(q, LDC_RD_420C_BASE_L, HOLE);
    frame_clean(q, CTRL_MODE(0), 64 * 10);
    g_assert_cmphex(frame(q, CTRL_MODE(2), EV_VBUSM_RD_ERR), ==,
                    ERR_VBUSMR_ADDR);
    g_assert_cmphex(rd(q, LDC_FR_PDFTCH), ==, 32 * 10 + 32 * 5);
    wr(q, LDC_RD_420C_BASE_L, DDR_CHROMA);
    frame_clean(q, CTRL_MODE(2), 32 * 10 + 32 * 5);
    qtest_quit(q);
}

/*
 * L45, L67, L94 (IP_DFMT to the storage format): the same NV12 block of
 * 26 pixels a row in 8-bit (26 bytes, 32 counted: 480), 12-bit packed
 * (1.5 bytes a pixel, 39 bytes, 48 counted: 48 * 15 = 720) and 12-bit
 * unpacked (2 bytes a pixel, 52 bytes, 64 counted: 64 * 15 = 960); the
 * chroma plane takes the same format.  Back to 8-bit, 480 again.
 */
static void test_dfmt(void)
{
    QTestState *q = start();

    setup(q, FMT_W, 8, 64, 32, FMT_W, 8);
    frame_clean(q, CTRL_DFMT(0), 32 * 15);
    frame_clean(q, CTRL_DFMT(1), 48 * 15);
    frame_clean(q, CTRL_DFMT(2), 64 * 15);
    frame_clean(q, CTRL_DFMT(0), 32 * 15);
    qtest_quit(q);
}

/*
 * L57, L85, L110 (CFG YINT_TYP): bicubic (0, the reset) pads the input
 * block by 2 pixels, bilinear (1) by 1.  At the frame's corner the pad
 * shows below the block: lines 0-9 (ten luma, five chroma rows: 480)
 * against lines 0-8 (nine luma rows, chroma lines 0-8 halved still five:
 * 32 * 9 + 32 * 5 = 448).
 */
static void test_yint_typ(void)
{
    QTestState *q = start();

    setup(q, FMT_W, 8, 64, 32, FMT_W, 8);
    g_assert_cmphex(rd(q, LDC_CFG), ==, 0);
    frame_clean(q, CTRL_RUN, 32 * 10 + 32 * 5);
    wr(q, LDC_CFG, CFG_YINT_TYP);
    g_assert_cmphex(rd(q, LDC_CFG), ==, CFG_YINT_TYP);
    frame_clean(q, CTRL_RUN, 32 * 9 + 32 * 5);
    wr(q, LDC_CFG, 0);
    frame_clean(q, CTRL_RUN, 32 * 10 + 32 * 5);
    qtest_quit(q);
}

/*
 * L58, L86, L111 (the affine parameters; B and D, the two no other case
 * sets): TRM 6.7.4.2.5, h = A x + B y + C, v = D x + E y + F, B and D
 * S16Q12.  A 16 x 8 block from a 16 x 8 input is clean with the identity
 * (16 bytes from eight luma and four chroma rows: 192).  B = 1.0 moves
 * corner (15, 7) to h = 22: IFR_OUTOFBOUND on a 16-wide input, clean on a
 * 32-wide one (columns 0-24: 25 bytes, 32 counted: 32 * 12 = 384); B =
 * -1.0 moves corner (0, 7) to h = -7.  D = 1.0 moves corner (15, 7) to
 * v = 22: IFR_OUTOFBOUND on an 8-line input, clean on a 32-line one
 * (lines 0-24: 25 luma rows of 16 bytes, chroma lines 0-24 halved, 13
 * rows: 16 * 38 = 608); D = -1.0 moves corner (15, 0) to v = -15.  So B
 * moves only the horizontal coordinate and D only the vertical.
 */
static void test_aff_bd(void)
{
    QTestState *q = start();

    setup(q, 16, 8, 16, 8, 16, 8);
    g_assert_cmphex(rd(q, LDC_AFF_AB), ==, AFF_AB(1.0, 0));
    g_assert_cmphex(rd(q, LDC_AFF_CD), ==, 0);
    frame_clean(q, CTRL_RUN, 16 * 8 + 16 * 4);

    wr(q, LDC_AFF_AB, AFF_AB(1.0, 1.0));
    g_assert_cmphex(rd(q, LDC_AFF_AB), ==, 0x10001000);
    g_assert_cmphex(frame(q, CTRL_RUN, EV_IFR_OUTB), ==, ERR_IFRAME_OUTB);
    wr(q, LDC_INPUT_FRSZ, WH(32, 8));
    frame_clean(q, CTRL_RUN, 32 * 8 + 32 * 4);
    wr(q, LDC_INPUT_FRSZ, WH(16, 8));
    wr(q, LDC_AFF_AB, AFF_AB(1.0, -1.0));
    g_assert_cmphex(rd(q, LDC_AFF_AB), ==, 0xf0001000);
    g_assert_cmphex(frame(q, CTRL_RUN, EV_IFR_OUTB), ==, ERR_IFRAME_OUTB);
    wr(q, LDC_AFF_AB, AFF_AB(1.0, 0));
    frame_clean(q, CTRL_RUN, 16 * 8 + 16 * 4);

    wr(q, LDC_AFF_CD, AFF_D(1.0));
    g_assert_cmphex(rd(q, LDC_AFF_CD), ==, 0x10000000);
    g_assert_cmphex(frame(q, CTRL_RUN, EV_IFR_OUTB), ==, ERR_IFRAME_OUTB);
    wr(q, LDC_INPUT_FRSZ, WH(16, 32));
    frame_clean(q, CTRL_RUN, 16 * 25 + 16 * 13);
    wr(q, LDC_INPUT_FRSZ, WH(16, 8));
    wr(q, LDC_AFF_CD, AFF_D(-1.0));
    g_assert_cmphex(rd(q, LDC_AFF_CD), ==, 0xf0000000);
    g_assert_cmphex(frame(q, CTRL_RUN, EV_IFR_OUTB), ==, ERR_IFRAME_OUTB);
    wr(q, LDC_AFF_CD, 0);
    frame_clean(q, CTRL_RUN, 16 * 8 + 16 * 4);
    qtest_quit(q);
}

/*
 * TRM 6.7.4.3.1, the pixel pad of REGION_OUT_BLKSZ_j PIXPAD: the
 * mesh bump of /j784s4-vpac-ldc/mesh-outofbound (grid column 3, x 24, of
 * rows 1-4 moves the input 16 pixels left: block (16, 0)'s bottom edge
 * maps to x 10 against its corners' 16..31) with one region of 64 x 32
 * (W1, H1, region 0).  In region mode the pad is the region's own: PIXPAD
 * 0 there gives PIX_IBLK_OUTOFBOUND at block (16, 0) though OUT_BLKSZ says
 * 8, PIXPAD 8 there covers it though OUT_BLKSZ says 0; without REGMODE_EN
 * OUT_BLKSZ's PIXPAD decides.
 */
static void test_region_pixpad(void)
{
    QTestState *q = start();

    setup(q, 64, 32, 64, 32, 16, 8);
    for (int r = 0; r < 5; r++) {
        for (int c = 0; c < 9; c++) {
            qtest_writel(q, DDR_MESH + r * 48 + c * 4,
                         c == 3 && r >= 1 ? 0x0000ff80 : 0);  /* -16.0 */
        }
    }
    wr(q, LDC_MESH_BASE_L, DDR_MESH);
    wr(q, LDC_MESH_OFST, 48);
    wr(q, LDC_MESHTABLE_CFG, 3);
    wr(q, LDC_MESH_FRSZ, WH(64, 32));
    wr(q, LDC_REGN_W12_SZ, 64);                         /* W1, one slice */
    wr(q, LDC_REGN_H12_SZ, 32);                         /* H1 */

    wr(q, LDC_OUT_BLKSZ, BLK(16, 8, 8));
    wr(q, LDC_REGION_OUT_BLKSZ(0), BLK(16, 8, 0));
    g_assert_cmphex(rd(q, LDC_REGION_OUT_BLKSZ(0)), ==, BLK(16, 8, 0));
    g_assert_cmphex(frame(q, CTRL_RUN | CTRL_LDMAPEN | CTRL_REGMODE_EN,
                          EV_PIX_OUTB), ==, ERR_P_IBLK_OUTB);
    g_assert_cmphex(rd(q, LDC_OUTOFBOUND_BLK), ==, WH(16, 0));
    g_assert_cmphex(frame(q, CTRL_RUN | CTRL_LDMAPEN, 0), ==, 0);

    wr(q, LDC_OUT_BLKSZ, BLK(16, 8, 0));
    wr(q, LDC_REGION_OUT_BLKSZ(0), BLK(16, 8, 8));
    g_assert_cmphex(rd(q, LDC_REGION_OUT_BLKSZ(0)), ==, BLK(16, 8, 8));
    g_assert_cmphex(frame(q, CTRL_RUN | CTRL_LDMAPEN | CTRL_REGMODE_EN, 0),
                    ==, 0);
    g_assert_cmphex(frame(q, CTRL_RUN | CTRL_LDMAPEN, EV_PIX_OUTB), ==,
                    ERR_P_IBLK_OUTB);
    g_assert_cmphex(rd(q, LDC_OUTOFBOUND_BLK), ==, WH(16, 0));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-vpac-ldc-steps/data-mode", test_data_mode);
    qtest_add_func("/j784s4-vpac-ldc-steps/dfmt", test_dfmt);
    qtest_add_func("/j784s4-vpac-ldc-steps/yint-typ", test_yint_typ);
    qtest_add_func("/j784s4-vpac-ldc-steps/aff-bd", test_aff_bd);
    qtest_add_func("/j784s4-vpac-ldc-steps/region-pixpad",
                   test_region_pixpad);
    return g_test_run();
}
