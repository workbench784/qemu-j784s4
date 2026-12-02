/*
 * qtest for the J784S4 VPAC LDC0 behaviour (hw/misc/ti-j784s4-vpac-ldc.c).
 * Values: TI's register workbook J784S4_Registers_Public_20250808 sheet
 * 248_VPAC0 (LDC0_S_VBUSP_* rows, INTD group 1) and TRM SPRUJ52E 6.7.4.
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

#define LDC_MEMSIZE     0x020004
#define LDC_CTRL        0x020008
#define LDC_CFG         0x02000c
#define LDC_COMPUTE_FRSZ 0x020018
#define LDC_INITXY      0x02001c
#define LDC_INPUT_FRSZ  0x020020
#define LDC_OUT_BLKSZ   0x020024
#define LDC_AFF_AB      0x020028
#define LDC_AFF_CD      0x02002c
#define LDC_AFF_EF      0x020030
#define LDC_PWARP_GH    0x020034
#define LDC_MESHTABLE_CFG 0x020010
#define LDC_MESH_FRSZ   0x020014
#define LDC_MESH_BASE_L 0x02003c
#define LDC_MESH_OFST   0x020040
#define LDC_RD_BASE_L   0x020048
#define LDC_RD_420C_BASE_L 0x020050
#define LDC_RD_OFST     0x020054
#define LDC_CH_RD_OFST  0x020058
#define LDC_IBUF_PIX_START 0x020068
#define LDC_REGN_W12    0x0200e0
#define LDC_REGN_W3     0x0200e4
#define LDC_REGN_H12    0x0200e8
#define LDC_REGN_H3     0x0200ec
#define LDC_REGION_CTRL(j)  (0x020100 + (j) * 8)
#define LDC_REGION_BLKSZ(j) (0x020104 + (j) * 8)
#define LDC_ERR_STATUS  0x020200
#define LDC_DEBUG_CTRL  0x020204
#define LDC_DEBUG_STATUS 0x020208
#define LDC_FR_PDFTCH   0x02020c
#define LDC_FR_MDFTCH   0x020210
#define LDC_PIXMEMOVF_BLK 0x020214
#define LDC_MESHMEMOVF_BLK 0x020218
#define LDC_OUTOFBOUND_BLK 0x02021c
#define LSE_STATUS_ERROR 0x020404
#define LSE_IDLE        0x020408
#define LSE_DST_BUF_CFG(j) (0x020450 + (j) * 0x10)
#define LSE_DST_BUF_BA(j)  (0x02045c + (j) * 0x10)
#define LDC_MESH_RAM(j) (0x022000 + (j) * 4)
#define LDC_Y_RAM(j)    (0x028000 + (j) * 4)
#define LDC_CBCR_RAM(j) (0x030000 + (j) * 4)

/* CTRL: reset 0x22090 with IP_DFMT 8-bit and LDC_EN (YUV420, one-shot) */
#define CTRL_RUN        0x00022011
#define CTRL_BUSY       BIT(2)
#define CTRL_REGMODE_EN BIT(14)
#define CTRL_LDMAPEN    BIT(1)
#define CTRL_PWARPEN    BIT(9)
#define CTRL_CH_CHANCTRL_EN BIT(16)

/* input planes and the mesh table in DDR; 0x1000 is a hole of the map */
#define DDR_LUMA        0x80000000u
#define DDR_CHROMA      0x80100000u
#define DDR_MESH        0x80200000u
#define HOLE            0x00001000u
/* PSRAM2KECC0: 2 KB of RAM at 0x0, the hole of 0x1000 above it */
#define PSRAM2K         0x00000000u

/* INTD group 1 (LDC0) */
#define EV_PIX_OUTB     BIT(0)
#define EV_MESH_OUTB    BIT(1)
#define EV_PIX_MEMOVF   BIT(2)
#define EV_MESH_MEMOVF  BIT(3)
#define EV_IFR_OUTB     BIT(4)
#define EV_INT_SZOVF    BIT(5)
#define EV_FR_DONE      BIT(6)
#define EV_SL2_WR_ERR   BIT(7)
#define EV_VBUSM_RD_ERR BIT(8)

/* ERR_STATUS */
#define ERR_P_IBLK_OUTB     BIT(0)
#define ERR_M_IBLK_OUTB     BIT(1)
#define ERR_IFRAME_OUTB     BIT(2)
#define ERR_P_IBLK_MEMOVF   BIT(3)
#define ERR_M_IBLK_MEMOVF   BIT(4)
#define ERR_INT_SZOVF       BIT(5)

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

/* 1:1 frame of @w x @h output pixels from a @w x @h input, OBW x OBH */
static void setup_identity(QTestState *q, int w, int h, int obw, int obh)
{
    wr(q, LDC_COMPUTE_FRSZ, (h << 16) | w);
    wr(q, LDC_INPUT_FRSZ, (h << 16) | w);
    wr(q, LDC_OUT_BLKSZ, (obh << 8) | obw);
}

static void run_frame(QTestState *q)
{
    wr(q, PIPE_CTL(0), 1);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 0);
}

/*
 * TI's resets of the LDC0 MMR, LSE and LUT rows (generated from
 * docs/j784s4/blocks/vpac/registers.md, sheet 248): offset, reset, count, stride
 */
static const struct {
    uint32_t off, reset, n, stride;
} ldc_resets[] = {
    { 0x020000, 0x64c60001, 1, 0x0 },  /* REVISION_REG */
    { 0x020004, 0x000a2a2a, 1, 0x0 },  /* PRIVATE_MEMSIZE */
    { 0x020008, 0x00022090, 1, 0x0 },  /* CTRL */
    { 0x02000c, 0x00000000, 1, 0x0 },  /* CFG */
    { 0x020010, 0x00000000, 1, 0x0 },  /* MESHTABLE_CFG */
    { 0x020014, 0x00000000, 1, 0x0 },  /* MESH_FRSZ */
    { 0x020018, 0x00000000, 1, 0x0 },  /* COMPUTE_FRSZ */
    { 0x02001c, 0x00000000, 1, 0x0 },  /* INITXY */
    { 0x020020, 0x00000000, 1, 0x0 },  /* INPUT_FRSZ */
    { 0x020024, 0x00000000, 1, 0x0 },  /* OUT_BLKSZ */
    { 0x020028, 0x00001000, 1, 0x0 },  /* AFF_AB */
    { 0x02002c, 0x00000000, 1, 0x0 },  /* AFF_CD */
    { 0x020030, 0x00001000, 1, 0x0 },  /* AFF_EF */
    { 0x020034, 0x00000000, 1, 0x0 },  /* PWARP_GH */
    { 0x020038, 0x00000000, 1, 0x0 },  /* MESH_BASE_H */
    { 0x02003c, 0x00000000, 1, 0x0 },  /* MESH_BASE_L */
    { 0x020040, 0x00000000, 1, 0x0 },  /* MESH_OFST */
    { 0x020044, 0x00000000, 1, 0x0 },  /* RD_BASE_H */
    { 0x020048, 0x00000000, 1, 0x0 },  /* RD_BASE_L */
    { 0x02004c, 0x00000000, 1, 0x0 },  /* RD_420C_BASE_H */
    { 0x020050, 0x00000000, 1, 0x0 },  /* RD_420C_BASE_L */
    { 0x020054, 0x00000000, 1, 0x0 },  /* RD_OFST */
    { 0x020058, 0x00000000, 1, 0x0 },  /* CH_RD_OFST */
    { 0x02005c, 0x000000fa, 1, 0x0 },  /* VBUSMR_CFG */
    { 0x020060, 0x00000000, 1, 0x0 },  /* COREOUT_CHANCFG */
    { 0x020064, 0x01180118, 1, 0x0 },  /* DUALOUT_CFG */
    { 0x020068, 0x00000000, 1, 0x0 },  /* IBUF_PIX_START */
    { 0x02006c, 0x1fff1fff, 1, 0x0 },  /* HYBD_CBUFF_PARAM */
    { 0x020070, 0x00000000, 1, 0x0 },  /* HYBD_CBUFF_BA_H */
    { 0x020074, 0x00000000, 1, 0x0 },  /* HYBD_CBUFF_BA_L */
    { 0x020078, 0x00000000, 1, 0x0 },  /* HYBD_BUFF2_BA_H */
    { 0x02007c, 0x00000000, 1, 0x0 },  /* HYBD_BUFF2_BA_L */
    { 0x020080, 0x1fff1fff, 1, 0x0 },  /* HYBD_CHCBUFF_PARAM */
    { 0x020084, 0x00000000, 1, 0x0 },  /* HYBD_CHCBUFF_BA_H */
    { 0x020088, 0x00000000, 1, 0x0 },  /* HYBD_CHCBUFF_BA_L */
    { 0x02008c, 0x00000000, 1, 0x0 },  /* HYBD_CHBUFF2_BA_H */
    { 0x020090, 0x00000000, 1, 0x0 },  /* HYBD_CHBUFF2_BA_L */
    { 0x0200e0, 0x00000000, 1, 0x0 },  /* REGN_W12_SZ */
    { 0x0200e4, 0x00000000, 1, 0x0 },  /* REGN_W3_SZ */
    { 0x0200e8, 0x00000000, 1, 0x0 },  /* REGN_H12_SZ */
    { 0x0200ec, 0x00000000, 1, 0x0 },  /* REGN_H3_SZ */
    { 0x020100, 0x00000001, 9, 0x8 },  /* REGION_CTRL_j */
    { 0x020104, 0x00000000, 9, 0x8 },  /* REGION_OUT_BLKSZ_j */
    { 0x020200, 0x00000000, 1, 0x0 },  /* ERR_STATUS */
    { 0x020204, 0x00000000, 1, 0x0 },  /* DEBUG_CTRL */
    { 0x020208, 0x01000000, 1, 0x0 },  /* DEBUG_STATUS */
    { 0x02020c, 0x00000000, 1, 0x0 },  /* FR_PDFTCH */
    { 0x020210, 0x00000000, 1, 0x0 },  /* FR_MDFTCH */
    { 0x020214, 0x00000000, 1, 0x0 },  /* PIXMEMOVF_BLK */
    { 0x020218, 0x00000000, 1, 0x0 },  /* MESHMEMOVF_BLK */
    { 0x02021c, 0x00000000, 1, 0x0 },  /* OUTOFBOUND_BLK */
    { 0x020400, 0x1602c101, 1, 0x0 },  /* LSE_STATUS_PARAM */
    { 0x020404, 0x00000000, 1, 0x0 },  /* LSE_STATUS_ERROR */
    { 0x020408, 0x00000000, 1, 0x0 },  /* LSE_STATUS_IDLE_MODE */
    { 0x02040c, 0x00000000, 1, 0x0 },  /* LSE_CFG_LSE */
    { 0x020450, 0x00000000, 10, 0x10 },  /* LSE_DST_BUF_CFG_j */
    { 0x020454, 0x00000000, 10, 0x10 },  /* LSE_DST_BUF_ATTR0_j */
    { 0x020458, 0x00000000, 10, 0x10 },  /* LSE_DST_BUF_ATTR1_j */
    { 0x02045c, 0x00000000, 10, 0x10 },  /* LSE_DST_BUF_BA_j */
    { 0x020500, 0x00000000, 3, 0x4 },  /* LSE_COMMON_CFG__ROW_j */
    { 0x02053c, 0x00000008, 1, 0x0 },  /* LSE_DST_COMMON_CFG */
    { 0x020540, 0x00000000, 4, 0x4 },  /* LSE_PSA_SIGNATURE_j */
    { 0x0205e0, 0x00000000, 5, 0x4 },  /* LSE_DBG_j */
    { 0x020800, 0x00000000, 257, 0x4 },  /* DUALY_LUTCFG_DUALY_LUT_LUT_j */
    { 0x021000, 0x00000000, 257, 0x4 },  /* DUALC_LUTCFG_DUALC_LUT_LUT_j */
};

/* Reset values of the LDC rows this file acts on */
static void test_reset(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (unsigned i = 0; i < ARRAY_SIZE(ldc_resets); i++) {
        for (unsigned k = 0; k < ldc_resets[i].n; k++) {
            uint32_t off = ldc_resets[i].off + k * ldc_resets[i].stride;

            g_assert_cmphex(rd(q, off), ==, ldc_resets[i].reset);
        }
    }
    qtest_quit(q);
    q = start();

    g_assert_cmphex(rd(q, LDC_MEMSIZE), ==, 0x000a2a2a);
    g_assert_cmphex(rd(q, LDC_AFF_AB), ==, 0x1000);      /* A = 1.0 */
    g_assert_cmphex(rd(q, LDC_AFF_EF), ==, 0x1000);      /* E = 1.0 */
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    g_assert_cmphex(rd(q, LDC_DEBUG_CTRL), ==, 0);
    g_assert_cmphex(rd(q, LDC_DEBUG_STATUS), ==, 0x01000000);
    g_assert_cmphex(rd(q, LDC_PIXMEMOVF_BLK), ==, 0);
    g_assert_cmphex(rd(q, LDC_REGION_CTRL(0)), ==, 1);
    /* R fields keep their value */
    wr(q, LDC_MEMSIZE, 0);
    wr(q, LDC_DEBUG_STATUS, 0);
    wr(q, LDC_PIXMEMOVF_BLK, 0xffffffff);
    g_assert_cmphex(rd(q, LDC_MEMSIZE), ==, 0x000a2a2a);
    g_assert_cmphex(rd(q, LDC_DEBUG_STATUS), ==, 0x01000000);
    g_assert_cmphex(rd(q, LDC_PIXMEMOVF_BLK), ==, 0);
    wr(q, LDC_FR_PDFTCH, 0xffffffff);
    wr(q, LDC_OUTOFBOUND_BLK, 0xffffffff);
    wr(q, LSE_IDLE, 0xffffffff);
    g_assert_cmphex(rd(q, LDC_FR_PDFTCH), ==, 0);
    g_assert_cmphex(rd(q, LDC_OUTOFBOUND_BLK), ==, 0);
    g_assert_cmphex(rd(q, LSE_IDLE), ==, 0);
    qtest_quit(q);
}

/* DEBUG_CTRL.CFG_MEMACC_SEL: ping and pong banks behind one address */
static void test_pingpong(void)
{
    QTestState *q = start();

    wr(q, LDC_MESH_RAM(0), 0x11111111);
    wr(q, LDC_Y_RAM(5), 0x00222222);
    wr(q, LDC_CBCR_RAM(7167), 0x00333333);
    wr(q, LDC_DEBUG_CTRL, 1);                           /* pong */
    g_assert_cmphex(rd(q, LDC_DEBUG_CTRL), ==, 1);
    g_assert_cmphex(rd(q, LDC_MESH_RAM(0)), ==, 0);
    g_assert_cmphex(rd(q, LDC_Y_RAM(5)), ==, 0);
    g_assert_cmphex(rd(q, LDC_CBCR_RAM(7167)), ==, 0);
    wr(q, LDC_MESH_RAM(0), 0x44444444);
    wr(q, LDC_Y_RAM(5), 0x00555555);
    wr(q, LDC_DEBUG_CTRL, 1);                           /* no change */
    g_assert_cmphex(rd(q, LDC_MESH_RAM(0)), ==, 0x44444444);
    wr(q, LDC_DEBUG_CTRL, 0);                           /* ping */
    g_assert_cmphex(rd(q, LDC_MESH_RAM(0)), ==, 0x11111111);
    g_assert_cmphex(rd(q, LDC_Y_RAM(5)), ==, 0x00222222);
    g_assert_cmphex(rd(q, LDC_CBCR_RAM(7167)), ==, 0x00333333);
    wr(q, LDC_DEBUG_CTRL, 1);
    g_assert_cmphex(rd(q, LDC_MESH_RAM(0)), ==, 0x44444444);
    g_assert_cmphex(rd(q, LDC_Y_RAM(5)), ==, 0x00555555);
    /* a reset selects ping and clears both banks */
    qtest_system_reset(q);
    g_assert_cmphex(rd(q, LDC_DEBUG_CTRL), ==, 0);
    g_assert_cmphex(rd(q, LDC_MESH_RAM(0)), ==, 0);
    wr(q, LDC_DEBUG_CTRL, 1);
    g_assert_cmphex(rd(q, LDC_MESH_RAM(0)), ==, 0);
    qtest_quit(q);
}

/* A clean 1:1 frame: BUSY and DEBUG_STATUS while it runs, no error */
static void test_clean_frame(void)
{
    QTestState *q = start();

    setup_identity(q, 64, 32, 16, 8);
    wr(q, LDC_CTRL, CTRL_RUN);
    wr(q, PIPE_CTL(0), 1);
    g_assert_cmphex(rd(q, LDC_CTRL), ==, CTRL_RUN | CTRL_BUSY);
    g_assert_cmphex(rd(q, LDC_DEBUG_STATUS) & BIT(24), ==, 0);
    g_assert_cmphex(rd(q, LDC_DEBUG_STATUS) & 0xf, !=, 0);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 0);
    g_assert_cmphex(rd(q, LDC_CTRL), ==, CTRL_RUN & ~1u);  /* one-shot */
    g_assert_cmphex(rd(q, LDC_DEBUG_STATUS), ==, 0x01000000);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)), ==, EV_FR_DONE);
    /*
     * FR_PDFTCH: the 16 input blocks (corners + HwPad 2, clipped to the
     * frame), each row from its first to its last 16-byte word: luma 160
     * bytes a block row x 44 lines, YUV420 chroma 160 x 22 half lines.
     */
    g_assert_cmphex(rd(q, LDC_FR_PDFTCH), ==, 160 * 44 + 160 * 22);
    g_assert_cmphex(rd(q, LDC_FR_MDFTCH), ==, 0);           /* no LDMAPEN */
    /* the next frame clears it at its start */
    wr(q, LDC_CTRL, CTRL_RUN);
    wr(q, PIPE_CTL(0), 1);
    g_assert_cmphex(rd(q, LDC_FR_PDFTCH), ==, 0);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, LDC_FR_PDFTCH), ==, 160 * 44 + 160 * 22);
    qtest_quit(q);
}

/* CFG.CNTU_MODE: LDC_EN stays set, a second hts_init runs a second frame */
static void test_continuous(void)
{
    QTestState *q = start();

    setup_identity(q, 64, 32, 16, 8);
    wr(q, LDC_CFG, BIT(2));
    wr(q, LDC_CTRL, CTRL_RUN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_CTRL), ==, CTRL_RUN);
    wr(q, PIPE_CTL(0), 1);
    g_assert_cmphex(rd(q, LDC_CTRL), ==, CTRL_RUN | CTRL_BUSY);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, LDC_CTRL), ==, CTRL_RUN);
    qtest_quit(q);
}

/*
 * An input block far larger than a bank of the private memory (248 x 254
 * 8-bit pixels, 63 KB, against 21 KB of luma per bank): P_IBLK_MEMOVF,
 * PIX_IBLK_MEMOVF and PIXMEMOVF_BLK the first block; ERR_STATUS is W1TC.
 */
static void test_pix_memovf(void)
{
    QTestState *q = start();

    setup_identity(q, 496, 508, 248, 254);
    wr(q, LDC_INITXY, (2 << 16) | 0);
    wr(q, LDC_COMPUTE_FRSZ, (506 << 16) | 496);
    wr(q, LDC_CTRL, CTRL_RUN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, ERR_P_IBLK_MEMOVF);
    g_assert_cmphex(rd(q, LDC_PIXMEMOVF_BLK), ==, (2 << 16) | 0);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)), ==, EV_PIX_MEMOVF | EV_FR_DONE);
    wr(q, LDC_ERR_STATUS, ERR_P_IBLK_MEMOVF);           /* W1TC */
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    g_assert_cmphex(rd(q, LDC_PIXMEMOVF_BLK), ==, (2 << 16) | 0);
    qtest_quit(q);
}

/* A shifted mapping (C = +16.0) reads beyond the input frame: IFR */
static void test_ifr_outofbound(void)
{
    QTestState *q = start();

    setup_identity(q, 64, 32, 16, 8);
    wr(q, LDC_AFF_CD, 16 << 3);                         /* c = 16.0 */
    wr(q, LDC_CTRL, CTRL_RUN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, ERR_IFRAME_OUTB);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)), ==, EV_IFR_OUTB | EV_FR_DONE);
    qtest_quit(q);
}

/* haff = 1.999 * 4199 + 4095.875 leaves U16Q3: INT_SZOVF */
static void test_int_szovf(void)
{
    QTestState *q = start();

    wr(q, LDC_INITXY, 4000);
    wr(q, LDC_COMPUTE_FRSZ, (2 << 16) | 200);
    wr(q, LDC_INPUT_FRSZ, (16 << 16) | 16000);
    wr(q, LDC_OUT_BLKSZ, (2 << 8) | 8);
    wr(q, LDC_AFF_AB, 0x1fff);                          /* a = 1.999 */
    wr(q, LDC_AFF_CD, 0x7fff);                          /* c = 4095.875 */
    wr(q, LDC_CTRL, CTRL_RUN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS) & ERR_INT_SZOVF, ==,
                    ERR_INT_SZOVF);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)) & EV_INT_SZOVF, ==, EV_INT_SZOVF);
    qtest_quit(q);
}

/* REGMODE_EN: region 0's own block size; REGION_CTRL_0 ENABLE 0 skips it */
static void test_regions(void)
{
    QTestState *q = start();

    setup_identity(q, 496, 508, 16, 8);                 /* OUT_BLKSZ fits */
    wr(q, LDC_REGN_W12, 496);                           /* W1, one slice */
    wr(q, LDC_REGN_H12, 508);                           /* H1 */
    wr(q, LDC_REGION_BLKSZ(0), (254 << 8) | 248);       /* overflows */
    wr(q, LDC_CTRL, CTRL_RUN | CTRL_REGMODE_EN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, ERR_P_IBLK_MEMOVF);
    wr(q, LDC_ERR_STATUS, 0xffffffff);
    wr(q, LDC_REGION_CTRL(0), 0);                       /* skip region 0 */
    wr(q, LDC_CTRL, CTRL_RUN | CTRL_REGMODE_EN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    wr(q, LDC_REGION_CTRL(0), 1);
    wr(q, LDC_CTRL, CTRL_RUN);                          /* no region mode */
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    qtest_quit(q);
}

/* AFF_EF: E scales and F shifts the rows; out of the input frame: IFR */
static void test_aff_ef(void)
{
    QTestState *q = start();

    setup_identity(q, 64, 32, 16, 8);
    wr(q, LDC_AFF_EF, (16 << 3) << 16 | 0x1000);      /* e = 1, f = 16.0 */
    wr(q, LDC_CTRL, CTRL_RUN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, ERR_IFRAME_OUTB);
    wr(q, LDC_ERR_STATUS, ERR_IFRAME_OUTB);
    wr(q, LDC_AFF_EF, 0x2000);                          /* e = 2.0 */
    wr(q, LDC_CTRL, CTRL_RUN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, ERR_IFRAME_OUTB);
    wr(q, LDC_ERR_STATUS, ERR_IFRAME_OUTB);
    wr(q, LDC_AFF_EF, 0x0800);                          /* e = 0.5 */
    wr(q, LDC_CTRL, CTRL_RUN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    qtest_quit(q);
}

/*
 * PWARP_GH with PWARPEN: z = g x + h y + 1 reaches 0 at x (or y) 256 for
 * g (or h) = -2^-8 (S16Q23 0x8000): INT_SZOVF; without PWARPEN no error.
 */
static void test_pwarp(void)
{
    for (int k = 0; k < 2; k++) {
        QTestState *q = start();
        uint32_t frsz = k ? (512 << 16) | 8 : (2 << 16) | 512;

        wr(q, LDC_COMPUTE_FRSZ, frsz);
        wr(q, LDC_INPUT_FRSZ, k ? (16000 << 16) | 16 : (16 << 16) | 16000);
        wr(q, LDC_OUT_BLKSZ, (2 << 8) | 8);
        wr(q, LDC_PWARP_GH, k ? 0x80000000 : 0x8000);
        wr(q, LDC_CTRL, CTRL_RUN);
        run_frame(q);
        g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
        wr(q, LDC_CTRL, CTRL_RUN | CTRL_PWARPEN);
        run_frame(q);
        g_assert_cmphex(rd(q, LDC_ERR_STATUS) & ERR_INT_SZOVF, ==,
                        ERR_INT_SZOVF);
        g_assert_cmphex(rd(q, INTD_ST_L(0, 1)) & EV_INT_SZOVF, ==,
                        EV_INT_SZOVF);
        qtest_quit(q);
    }
}

/* REGN_W3_SZ / REGN_H3_SZ: the third column and row of the 3x3 regions */
static void test_regions3(void)
{
    QTestState *q = start();

    setup_identity(q, 496, 508, 16, 8);
    wr(q, LDC_REGN_W12, (16 << 16) | 16);               /* W1, W2 */
    wr(q, LDC_REGN_W3, 464);
    wr(q, LDC_REGN_H12, 508);                           /* H1, H2 0 */
    wr(q, LDC_REGION_BLKSZ(2), (254 << 8) | 248);       /* row 0, col 2 */
    wr(q, LDC_CTRL, CTRL_RUN | CTRL_REGMODE_EN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, ERR_P_IBLK_MEMOVF);
    g_assert_cmphex(rd(q, LDC_PIXMEMOVF_BLK), ==, 32);  /* W1 + W2 */
    qtest_quit(q);

    q = start();
    setup_identity(q, 496, 508, 16, 8);
    wr(q, LDC_REGN_W12, 496);                           /* W1, W2 0 */
    wr(q, LDC_REGN_H12, (8 << 16) | 8);                 /* H1, H2 */
    wr(q, LDC_REGN_H3, 492);
    wr(q, LDC_REGION_BLKSZ(6), (254 << 8) | 248);       /* row 2, col 0 */
    wr(q, LDC_CTRL, CTRL_RUN | CTRL_REGMODE_EN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, ERR_P_IBLK_MEMOVF);
    g_assert_cmphex(rd(q, LDC_PIXMEMOVF_BLK), ==, 16 << 16);  /* H1 + H2 */
    qtest_quit(q);
}

/* A mesh table of @w x @h entries, @ofst bytes a row, in DDR */
static void mesh_put(QTestState *q, int w, int h, int ofst, int col,
                     int row0, uint32_t v)
{
    for (int r = 0; r < h; r++) {
        for (int c = 0; c < w; c++) {
            qtest_writel(q, DDR_MESH + r * ofst + c * 4,
                         c == col && r >= row0 ? v : 0);
        }
    }
    wr(q, LDC_MESH_BASE_L, DDR_MESH);
    wr(q, LDC_MESH_OFST, ofst);
}

/*
 * LDMAPEN, MESHTABLE_CFG.M 3 (a grid point every 8 pixels), 64x32: a zero
 * mesh is clean and FR_MDFTCH counts the mesh blocks (16 blocks, two grid
 * rows of 16 or 32 bytes each: 768); a mesh frame narrower than the
 * mapped corners: IFRAME_OUTB.
 */
static void test_mesh_clean(void)
{
    QTestState *q = start();

    setup_identity(q, 64, 32, 16, 8);
    mesh_put(q, 9, 5, 48, -1, 0, 0);
    wr(q, LDC_MESHTABLE_CFG, 3);
    wr(q, LDC_MESH_FRSZ, (32 << 16) | 64);
    wr(q, LDC_CTRL, CTRL_RUN | CTRL_LDMAPEN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    g_assert_cmphex(rd(q, LDC_FR_MDFTCH), ==, 768);
    g_assert_cmphex(rd(q, LDC_FR_PDFTCH), ==, 160 * 44 + 160 * 22);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)), ==, EV_FR_DONE);

    wr(q, LDC_MESH_FRSZ, (32 << 16) | 32);
    wr(q, LDC_CTRL, CTRL_RUN | CTRL_LDMAPEN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, ERR_IFRAME_OUTB);
    qtest_quit(q);
}

/*
 * A bump in the mesh: grid column 3 (x 24) of rows 1-4 moves the input
 * 16 pixels left. Block (16, 0)'s corners do not see it, its bottom edge
 * does (x 10 against the corners' 16..31): P_IBLK_OUTB, OUTOFBOUND_BLK
 * (16, 0) and PIX_IBLK_OUTOFBOUND; PIXPAD 8 covers it.
 */
static void test_mesh_outofbound(void)
{
    QTestState *q = start();

    setup_identity(q, 64, 32, 16, 8);
    mesh_put(q, 9, 5, 48, 3, 1, 0x0000ff80);            /* dx = -16.0 */
    wr(q, LDC_MESHTABLE_CFG, 3);
    wr(q, LDC_MESH_FRSZ, (32 << 16) | 64);
    wr(q, LDC_CTRL, CTRL_RUN | CTRL_LDMAPEN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, ERR_P_IBLK_OUTB);
    g_assert_cmphex(rd(q, LDC_OUTOFBOUND_BLK), ==, 16);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)), ==, EV_PIX_OUTB | EV_FR_DONE);
    wr(q, LDC_ERR_STATUS, ERR_P_IBLK_OUTB);
    wr(q, LDC_OUT_BLKSZ, (8 << 16) | (8 << 8) | 16);    /* PIXPAD 8 */
    wr(q, LDC_CTRL, CTRL_RUN | CTRL_LDMAPEN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    g_assert_cmphex(rd(q, LDC_OUTOFBOUND_BLK), ==, 16);
    qtest_quit(q);
}

/*
 * M 0 (a grid point a pixel): the mesh block of a 64x32 output block is
 * 65 x 33 entries, 8976 bytes, over a 5 KB bank of the mesh memory:
 * M_IBLK_MEMOVF, MESHMEMOVF_BLK and MESH_IBLK_MEMOVF; M 3 fits.
 */
static void test_mesh_memovf(void)
{
    QTestState *q = start();

    wr(q, LDC_INITXY, 2 << 16);
    wr(q, LDC_COMPUTE_FRSZ, (64 << 16) | 128);
    wr(q, LDC_INPUT_FRSZ, (66 << 16) | 128);
    wr(q, LDC_OUT_BLKSZ, (32 << 8) | 64);
    mesh_put(q, 17, 10, 0x50, -1, 0, 0);
    wr(q, LDC_MESH_FRSZ, (66 << 16) | 128);
    wr(q, LDC_CTRL, CTRL_RUN | CTRL_LDMAPEN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, ERR_M_IBLK_MEMOVF);
    g_assert_cmphex(rd(q, LDC_MESHMEMOVF_BLK), ==, 2 << 16);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)), ==, EV_MESH_MEMOVF | EV_FR_DONE);
    wr(q, LDC_ERR_STATUS, 0xffffffff);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    wr(q, LDC_MESHTABLE_CFG, 3);
    wr(q, LDC_CTRL, CTRL_RUN | CTRL_LDMAPEN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    g_assert_cmphex(rd(q, LDC_MESHMEMOVF_BLK), ==, 2 << 16);
    qtest_quit(q);
}

/*
 * An input plane in a hole of the map: the read's RSTATUS 1 (addressing
 * error, TRM Table 6-170) in VBUSMR_ERR (R/W1TC) and VBUSM_RD_ERR.
 */
static void test_vbusm_err(void)
{
    QTestState *q = start();

    setup_identity(q, 64, 32, 16, 8);
    wr(q, LDC_RD_BASE_L, HOLE);
    wr(q, LDC_CTRL, CTRL_RUN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 1 << 8);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)), ==, EV_VBUSM_RD_ERR | EV_FR_DONE);
    wr(q, LDC_ERR_STATUS, 1 << 8);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    wr(q, LDC_RD_BASE_L, DDR_LUMA);
    wr(q, LDC_RD_420C_BASE_L, HOLE);                   /* YUV420 chroma */
    wr(q, LDC_CTRL, CTRL_RUN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 1 << 8);
    wr(q, LDC_ERR_STATUS, 0x700);
    wr(q, LDC_CTRL, (CTRL_RUN & ~0x78u) | (1 << 3));  /* Y only */
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    qtest_quit(q);
}

/* LDC LSE: CH_DISABLED of the chroma channel of a YUV422 luma channel */
static void test_lse_yuv422(void)
{
    QTestState *q = start();

    wr(q, LSE_DST_BUF_CFG(0), 0x10000000);              /* YUV422_OUT_EN */
    g_assert_cmphex(rd(q, LSE_DST_BUF_CFG(0)), ==, 0x10000000);
    g_assert_cmphex(rd(q, LSE_DST_BUF_CFG(1)), ==, 0x80000000);
    wr(q, LSE_DST_BUF_CFG(1), 0xffffffff);              /* bit 31 is R */
    g_assert_cmphex(rd(q, LSE_DST_BUF_CFG(1)), ==, 0xb000061f);
    wr(q, LSE_DST_BUF_CFG(0), 0);
    g_assert_cmphex(rd(q, LSE_DST_BUF_CFG(1)), ==, 0x3000061f);
    wr(q, LSE_DST_BUF_CFG(2), 0x10000000);
    g_assert_cmphex(rd(q, LSE_DST_BUF_CFG(3)), ==, 0x80000000);
    g_assert_cmphex(rd(q, LSE_DST_BUF_CFG(2)), ==, 0x10000000);
    g_assert_cmphex(rd(q, LSE_DST_BUF_CFG(4)), ==, 0);
    qtest_system_reset(q);
    g_assert_cmphex(rd(q, LSE_DST_BUF_CFG(3)), ==, 0);
    qtest_quit(q);
}

/*
 * LDC LSE STATUS_IDLE_MODE: the write port and the enabled output
 * channels 0 and 1 active while LDC runs a frame, not while it is gated.
 */
static void test_lse_idle(void)
{
    QTestState *q = start();

    setup_identity(q, 64, 32, 16, 8);
    wr(q, LSE_DST_BUF_BA(0), 0x80000000);
    wr(q, LSE_DST_BUF_BA(1), 0x80000040);
    wr(q, ENABLE, 0);                                   /* LDC0 gated */
    wr(q, LDC_CTRL, CTRL_RUN);
    wr(q, PIPE_CTL(0), 1);
    g_assert_cmphex(rd(q, LSE_IDLE), ==, 0);
    wr(q, ENABLE, BIT(2));
    g_assert_cmphex(rd(q, LSE_IDLE), ==, 0x3002);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 0);
    g_assert_cmphex(rd(q, LSE_IDLE), ==, 0);
    qtest_quit(q);
}

static void sl2_err(QTestState *q, int line)
{
    qtest_set_irq_in(q, "/machine/soc/vpac0", "ldc-sl2-err", line, 1);
    qtest_set_irq_in(q, "/machine/soc/vpac0", "ldc-sl2-err", line, 0);
}

/* LDC_SL2_WR_ERR: the last channel and status in VM_WR_ERR, INTD 1.7 */
static void test_lse_sl2_err(void)
{
    QTestState *q = start();

    sl2_err(q, 1 * 8 + 0);                              /* status 0 */
    g_assert_cmphex(rd(q, LSE_STATUS_ERROR), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)), ==, 0);
    sl2_err(q, 1 * 8 + 3);                              /* chan 1, 3 */
    g_assert_cmphex(rd(q, LSE_STATUS_ERROR), ==, 0x0b00);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)), ==, EV_SL2_WR_ERR);
    sl2_err(q, 3 * 8 + 1);                              /* last kept */
    g_assert_cmphex(rd(q, LSE_STATUS_ERROR), ==, 0x1900);
    g_assert_cmphex(qtest_readl(q, 0x03c00000ULL + LSE_STATUS_ERROR), ==, 0);
    wr(q, LSE_STATUS_ERROR, 0x0100);                    /* R/W1TC */
    g_assert_cmphex(rd(q, LSE_STATUS_ERROR), ==, 0x1800);
    wr(q, LSE_STATUS_ERROR, 0x7f00);
    g_assert_cmphex(rd(q, LSE_STATUS_ERROR), ==, 0);
    qtest_quit(q);
}

/*
 * TRM 6.7.4.2.10 region mode over the 496 x 508 input of setup_identity():
 * REGN_W12_SZ / REGN_W3_SZ and REGN_H12_SZ / REGN_H3_SZ as given; the
 * regions in @ovf get a 248 x 254 output block that overflows a bank of the
 * pixel memory (21 KB of luma), the others 16 x 8. Returns ERR_STATUS and
 * clears it (W1TC); PIXMEMOVF_BLK is the first overflowing block.
 */
#define WH(lo, hi)      (((hi) << 16) | (lo))
#define BLK_OVF         ((254 << 8) | 248)
#define BLK_FIT         ((8 << 8) | 16)

static uint32_t region_frame(QTestState *q, uint32_t w12, uint32_t w3,
                             uint32_t h12, uint32_t h3, unsigned ovf)
{
    uint32_t err;

    wr(q, LDC_REGN_W12, w12);
    wr(q, LDC_REGN_W3, w3);
    wr(q, LDC_REGN_H12, h12);
    wr(q, LDC_REGN_H3, h3);
    for (int j = 0; j < 9; j++) {
        wr(q, LDC_REGION_BLKSZ(j), (ovf & BIT(j)) ? BLK_OVF : BLK_FIT);
    }
    wr(q, LDC_CTRL, CTRL_RUN | CTRL_REGMODE_EN);
    run_frame(q);
    err = rd(q, LDC_ERR_STATUS);
    wr(q, LDC_ERR_STATUS, 0xffffffff);
    return err;
}

/*
 * TRM 6.7.4.2.10: the vertical slices are W1, W2 (REGN_W12_SZ) and W3
 * (REGN_W3_SZ) wide: column 1 starts at W1, column 2 at W1 + W2, and a
 * slice of 8 cuts an overflowing 248-wide block to one that fits.
 */
static void test_region_widths(void)
{
    QTestState *q = start();

    setup_identity(q, 496, 508, 16, 8);
    g_assert_cmphex(region_frame(q, WH(16, 232), 248, 508, 0, BIT(1)), ==,
                    ERR_P_IBLK_MEMOVF);
    g_assert_cmphex(rd(q, LDC_PIXMEMOVF_BLK), ==, 16);
    g_assert_cmphex(region_frame(q, WH(16, 232), 248, 508, 0, BIT(2)), ==,
                    ERR_P_IBLK_MEMOVF);
    g_assert_cmphex(rd(q, LDC_PIXMEMOVF_BLK), ==, 16 + 232);
    g_assert_cmphex(region_frame(q, WH(248, 0), 0, 508, 0, BIT(0)), ==,
                    ERR_P_IBLK_MEMOVF);
    g_assert_cmphex(rd(q, LDC_PIXMEMOVF_BLK), ==, 0);
    /* W1, W2, W3 = 8 in turn: that column's blocks are 8 wide and fit */
    g_assert_cmphex(region_frame(q, WH(8, 240), 248, 508, 0, BIT(0)), ==, 0);
    g_assert_cmphex(region_frame(q, WH(16, 8), 472, 508, 0, BIT(1)), ==, 0);
    g_assert_cmphex(region_frame(q, WH(16, 232), 8, 508, 0, BIT(2)), ==, 0);
    qtest_quit(q);
}

/*
 * TRM 6.7.4.2.10: the horizontal slices are H1, H2 (REGN_H12_SZ) and
 * H3 (REGN_H3_SZ) high: row 1 starts at H1, row 2 at H1 + H2, and a slice
 * of 8 cuts an overflowing 254-high block to one that fits.
 */
static void test_region_heights(void)
{
    QTestState *q = start();

    setup_identity(q, 496, 508, 16, 8);
    g_assert_cmphex(region_frame(q, 496, 0, WH(8, 248), 252, BIT(3)), ==,
                    ERR_P_IBLK_MEMOVF);
    g_assert_cmphex(rd(q, LDC_PIXMEMOVF_BLK), ==, 8 << 16);
    g_assert_cmphex(region_frame(q, 496, 0, WH(8, 248), 252, BIT(6)), ==,
                    ERR_P_IBLK_MEMOVF);
    g_assert_cmphex(rd(q, LDC_PIXMEMOVF_BLK), ==, (8 + 248) << 16);
    /* H1, H2, H3 = 8 in turn: that row's blocks are 8 high and fit */
    g_assert_cmphex(region_frame(q, 496, 0, WH(8, 248), 252, BIT(0)), ==, 0);
    g_assert_cmphex(region_frame(q, 496, 0, WH(8, 8), 492, BIT(3)), ==, 0);
    g_assert_cmphex(region_frame(q, 496, 0, WH(8, 248), 8, BIT(6)), ==, 0);
    qtest_quit(q);
}

/*
 * TRM 6.7.4.2.10: each region is processed as a frame of its own: the
 * block walk of region 4 starts at its corner (W1, H1) = (20, 10), off the
 * 16 x 8 grid of the other regions, and a 64 x 32 region fetches exactly
 * what a 64 x 32 frame at INITXY (20, 10) with the same blocks fetches.
 */
static void test_region_frame(void)
{
    QTestState *q = start();
    uint32_t pd;

    setup_identity(q, 496, 508, 16, 8);
    g_assert_cmphex(region_frame(q, WH(20, 300), 0, WH(10, 300), 0, BIT(4)),
                    ==, ERR_P_IBLK_MEMOVF);
    g_assert_cmphex(rd(q, LDC_PIXMEMOVF_BLK), ==, (10 << 16) | 20);

    for (int j = 0; j < 9; j++) {
        wr(q, LDC_REGION_CTRL(j), j == 4);              /* region 4 alone */
    }
    g_assert_cmphex(region_frame(q, WH(20, 64), 0, WH(10, 32), 0, 0), ==, 0);
    pd = rd(q, LDC_FR_PDFTCH);
    g_assert_cmphex(pd, !=, 0);
    wr(q, LDC_INITXY, (10 << 16) | 20);
    wr(q, LDC_COMPUTE_FRSZ, (32 << 16) | 64);
    wr(q, LDC_CTRL, CTRL_RUN);                          /* no region mode */
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    g_assert_cmphex(rd(q, LDC_FR_PDFTCH), ==, pd);
    qtest_quit(q);
}

/*
 * TRM 6.7.4.2.10: after a region the next one in raster order runs
 * (row by row, left to right): of two overflowing regions PIXMEMOVF_BLK
 * keeps the block of the one earlier in that order. Columns 160, 160, 176,
 * rows 168, 168, 172.
 */
static void test_region_order(void)
{
    static const struct {
        unsigned ovf;
        uint32_t blk;
    } c[] = {
        { BIT(1) | BIT(3), 160 },                       /* not column order */
        { BIT(2) | BIT(3), 320 },                       /* row 0 first */
        { BIT(4) | BIT(5), (168 << 16) | 160 },         /* left to right */
        { BIT(5) | BIT(7), (168 << 16) | 320 },
        { BIT(7) | BIT(8), (336 << 16) | 160 },
    };
    QTestState *q = start();

    setup_identity(q, 496, 508, 16, 8);
    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        g_assert_cmphex(region_frame(q, WH(160, 160), 176, WH(168, 168), 172,
                                     c[i].ovf), ==, ERR_P_IBLK_MEMOVF);
        g_assert_cmphex(rd(q, LDC_PIXMEMOVF_BLK), ==, c[i].blk);
    }
    qtest_quit(q);
}

/*
 * TRM 6.7.4.2.10.2: two slices, the last width (RW3, @cols) or
 * height (RH3) zero: the third column (row) of regions is absent: its
 * overflowing blocks raise nothing and it fetches what a skipped one does;
 * the second slice still runs.
 */
static void region_two_slices(bool cols)
{
    QTestState *q = start();
    uint32_t w12 = cols ? WH(248, 248) : 496;
    uint32_t h12 = cols ? 508 : WH(254, 254);
    unsigned last = cols ? BIT(2) | BIT(5) | BIT(8) : BIT(6) | BIT(7) | BIT(8);
    uint32_t pd;

    setup_identity(q, 496, 508, 16, 8);
    g_assert_cmphex(region_frame(q, w12, 0, h12, 0, last), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)), ==, EV_FR_DONE);
    pd = rd(q, LDC_FR_PDFTCH);
    g_assert_cmphex(pd, !=, 0);
    wr(q, LDC_REGION_CTRL(cols ? 2 : 6), 0);            /* skip it */
    g_assert_cmphex(region_frame(q, w12, 0, h12, 0, last), ==, 0);
    g_assert_cmphex(rd(q, LDC_FR_PDFTCH), ==, pd);
    wr(q, LDC_REGION_CTRL(cols ? 2 : 6), 1);
    g_assert_cmphex(region_frame(q, w12, 0, h12, 0, cols ? BIT(1) : BIT(3)),
                    ==, ERR_P_IBLK_MEMOVF);
    g_assert_cmphex(rd(q, LDC_PIXMEMOVF_BLK), ==, cols ? 248 : 254 << 16);
    qtest_quit(q);
}

static void test_region_two_cols(void)
{
    region_two_slices(true);
}

static void test_region_two_rows(void)
{
    region_two_slices(false);
}

/*
 * MESH_IBLK_OUTOFBOUND (TRM 6.7.4.2.4.1.2): a border pixel of the output
 * block needs mesh data outside the mesh block fetched for its corners.
 * One 16x2 block at x 248..263, A = -1.0, C = 260.0, perspective
 * G = -1/256 (z = 1 - x / 256): corner x 248 maps to 12 / (8/256) = 384,
 * corner x 263 has z 0 and a negative numerator (-MAX, mesh column 0);
 * the mesh block (M 3) is columns 0..49. Border pixel x 255 maps to
 * 5 / (1/256) = 1280, mesh column 160: M_IBLK_OUTB, MESH_IBLK_OUTOFBOUND.
 * With C = 252.0 the mapping falls monotonically from 128 to -MAX and every
 * border pixel stays inside the corners' mesh block: no M_IBLK_OUTB.
 * (The same frame also sets the pixel bound, frame, memory and size
 * errors; only bit 1 is asserted.)
 */
static void mesh_outb_frame(QTestState *q, int c)
{
    wr(q, LDC_INITXY, 248);
    wr(q, LDC_COMPUTE_FRSZ, (2 << 16) | 16);
    wr(q, LDC_INPUT_FRSZ, (16 << 16) | 512);
    wr(q, LDC_OUT_BLKSZ, (2 << 8) | 16);
    wr(q, LDC_AFF_AB, 0xf000);                          /* a = -1.0 */
    wr(q, LDC_AFF_CD, c << 3);                          /* c */
    wr(q, LDC_AFF_EF, 0);                               /* e = f = 0 */
    wr(q, LDC_PWARP_GH, 0x8000);                        /* g = -1/256 */
    wr(q, LDC_MESHTABLE_CFG, 3);
    wr(q, LDC_MESH_FRSZ, (8 << 16) | 2048);
    wr(q, LDC_MESH_BASE_L, DDR_MESH);
    wr(q, LDC_MESH_OFST, 2048 * 4);
    wr(q, LDC_CTRL, CTRL_RUN | CTRL_LDMAPEN | CTRL_PWARPEN);
    run_frame(q);
}

static void test_mesh_iblk_outb(void)
{
    QTestState *q = start();

    mesh_outb_frame(q, 260);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS) & ERR_M_IBLK_OUTB, ==,
                    ERR_M_IBLK_OUTB);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)) & (EV_MESH_OUTB | EV_FR_DONE), ==,
                    EV_MESH_OUTB | EV_FR_DONE);
    wr(q, LDC_ERR_STATUS, ERR_M_IBLK_OUTB);             /* W1TC */
    g_assert_cmphex(rd(q, LDC_ERR_STATUS) & ERR_M_IBLK_OUTB, ==, 0);
    wr(q, LDC_ERR_STATUS, 0xffffffff);
    wr(q, INTD_CLR_L(0, 1), 0x1ff);
    mesh_outb_frame(q, 252);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS) & ERR_M_IBLK_OUTB, ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)) & EV_MESH_OUTB, ==, 0);
    qtest_quit(q);
}

/*
 * PIX_IBLK_MEMOVF for a side over 1023 alone (TRM 6.7.4.2.4.1.8): a
 * 248x2 block scaled by A = 4.25 needs an input block 1054 x 6 (corners
 * 0..1049.75 plus HwPad 2), 6 KB, well inside a 21 KB bank: P_IBLK_MEMOVF
 * and PIXMEMOVF_BLK; A = 4.0 (993 wide) is clean.
 */
static void side_frame(QTestState *q, uint32_t a)
{
    wr(q, LDC_COMPUTE_FRSZ, (2 << 16) | 248);
    wr(q, LDC_INPUT_FRSZ, (2 << 16) | 1100);
    wr(q, LDC_OUT_BLKSZ, (2 << 8) | 248);
    wr(q, LDC_AFF_AB, a);
    wr(q, LDC_CTRL, CTRL_RUN);
    run_frame(q);
}

static void test_pix_memovf_side(void)
{
    QTestState *q = start();

    side_frame(q, 0x4000);                              /* a = 4.0 */
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    side_frame(q, 0x4400);                              /* a = 4.25 */
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, ERR_P_IBLK_MEMOVF);
    g_assert_cmphex(rd(q, LDC_PIXMEMOVF_BLK), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)), ==, EV_PIX_MEMOVF | EV_FR_DONE);
    qtest_quit(q);
}

/*
 * CTRL.CH_CHANCTRL_EN (TRM 6.7.4.2.14): the chroma plane's line offset
 * comes from CH_RD_OFST instead of RD_OFST. Chroma in the 2 KB PSRAM2K at
 * 0x0, a 64x32 YUV420 frame: its 16 chroma lines end at 15 * 64 + 63 with
 * a 64-byte offset, at 15 * 256 + 63 (in the hole above 0x800) with 256.
 * RD_OFST 64, CH_RD_OFST 256: clean without CH_CHANCTRL_EN, VBUSMR_ERR
 * with it; RD_OFST 256 (luma in DDR), CH_RD_OFST 64: clean with it.
 */
#define CTRL_CH         ((CTRL_RUN & ~(3u << 17)) | CTRL_CH_CHANCTRL_EN)

static void test_ch_rd_ofst(void)
{
    QTestState *q = start();

    setup_identity(q, 64, 32, 16, 8);
    wr(q, LDC_RD_420C_BASE_L, PSRAM2K);
    wr(q, LDC_RD_OFST, 64);
    wr(q, LDC_CH_RD_OFST, 256);
    wr(q, LDC_CTRL, CTRL_RUN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    wr(q, LDC_CTRL, CTRL_CH);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 1 << 8);
    g_assert_cmphex(rd(q, INTD_ST_L(0, 1)) & EV_VBUSM_RD_ERR, ==,
                    EV_VBUSM_RD_ERR);
    wr(q, LDC_ERR_STATUS, 0x700);
    wr(q, LDC_RD_OFST, 256);
    wr(q, LDC_CH_RD_OFST, 64);
    wr(q, LDC_CTRL, CTRL_CH);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    qtest_quit(q);
}

/*
 * IBUF_PIX_START (TRM 6.7.4.2.21): the stored input starts at StartX, so
 * RD_BASE holds input column 8 and the fetch of each block begins there.
 * The 64x32 identity frame of clean-frame fetches 160 bytes a block row
 * (32 + 48 + 48 + 32); with StartX 8 the first block's row is columns
 * 8..17 (one word) and the others shift by 8 bytes: 16 + 32 + 32 + 32 =
 * 112 bytes a row, over the same 44 luma and 22 chroma lines.
 */
static void test_ibuf_pix_start(void)
{
    QTestState *q = start();

    setup_identity(q, 64, 32, 16, 8);
    wr(q, LDC_IBUF_PIX_START, 8);
    g_assert_cmphex(rd(q, LDC_IBUF_PIX_START), ==, 8);
    wr(q, LDC_CTRL, CTRL_RUN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    g_assert_cmphex(rd(q, LDC_FR_PDFTCH), ==, 112 * 44 + 112 * 22);
    wr(q, LDC_IBUF_PIX_START, 0);
    wr(q, LDC_CTRL, CTRL_RUN);
    run_frame(q);
    g_assert_cmphex(rd(q, LDC_FR_PDFTCH), ==, 160 * 44 + 160 * 22);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-vpac-ldc/reset", test_reset);
    qtest_add_func("/j784s4-vpac-ldc/pingpong", test_pingpong);
    qtest_add_func("/j784s4-vpac-ldc/clean-frame", test_clean_frame);
    qtest_add_func("/j784s4-vpac-ldc/continuous", test_continuous);
    qtest_add_func("/j784s4-vpac-ldc/pix-memovf", test_pix_memovf);
    qtest_add_func("/j784s4-vpac-ldc/ifr-outofbound", test_ifr_outofbound);
    qtest_add_func("/j784s4-vpac-ldc/int-szovf", test_int_szovf);
    qtest_add_func("/j784s4-vpac-ldc/regions", test_regions);
    qtest_add_func("/j784s4-vpac-ldc/aff-ef", test_aff_ef);
    qtest_add_func("/j784s4-vpac-ldc/pwarp", test_pwarp);
    qtest_add_func("/j784s4-vpac-ldc/regions3", test_regions3);
    qtest_add_func("/j784s4-vpac-ldc/region-widths", test_region_widths);
    qtest_add_func("/j784s4-vpac-ldc/region-heights", test_region_heights);
    qtest_add_func("/j784s4-vpac-ldc/region-frame", test_region_frame);
    qtest_add_func("/j784s4-vpac-ldc/region-order", test_region_order);
    qtest_add_func("/j784s4-vpac-ldc/region-two-cols", test_region_two_cols);
    qtest_add_func("/j784s4-vpac-ldc/region-two-rows", test_region_two_rows);
    qtest_add_func("/j784s4-vpac-ldc/mesh-iblk-outb", test_mesh_iblk_outb);
    qtest_add_func("/j784s4-vpac-ldc/pix-memovf-side", test_pix_memovf_side);
    qtest_add_func("/j784s4-vpac-ldc/ch-rd-ofst", test_ch_rd_ofst);
    qtest_add_func("/j784s4-vpac-ldc/ibuf-pix-start", test_ibuf_pix_start);
    qtest_add_func("/j784s4-vpac-ldc/mesh-clean", test_mesh_clean);
    qtest_add_func("/j784s4-vpac-ldc/mesh-outofbound", test_mesh_outofbound);
    qtest_add_func("/j784s4-vpac-ldc/mesh-memovf", test_mesh_memovf);
    qtest_add_func("/j784s4-vpac-ldc/vbusm-err", test_vbusm_err);
    qtest_add_func("/j784s4-vpac-ldc/lse-yuv422", test_lse_yuv422);
    qtest_add_func("/j784s4-vpac-ldc/lse-idle", test_lse_idle);
    qtest_add_func("/j784s4-vpac-ldc/lse-sl2-err", test_lse_sl2_err);
    return g_test_run();
}
