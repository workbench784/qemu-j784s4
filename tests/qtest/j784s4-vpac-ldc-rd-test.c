/*
 * qtest for the J784S4 VPAC LDC0 read interface addressing
 * (hw/misc/ti-j784s4-vpac-ldc.c, ldc_planes / ldc_fetch_block / the mesh
 * fetch): RD_BASE_H, RD_420C_BASE_H, MESH_BASE_H (address bits 47:32),
 * RD_OFST and CH_RD_OFST (line offset, MOD with CTRL.IP_CIRCEN) and
 * IBUF_PIX_START (the input buffer's first pixel). Values: TI's register
 * workbook J784S4_Registers_Public_20250808 sheet 248_VPAC0 (LDC0_S_VBUSP_
 * MMR_VBUSP rows) and TRM SPRUJ52E 6.7.4.2.20-21.
 *
 * DDR: a bank at 0x9_0000_0000 (ddr-layout; the first 2 GiB of DDRSS
 * region 1 at 0x8_0000_0000 cannot be reached, TRM 8.2.3.3) gives memory
 * whose address needs the _H registers. 0x1000 is a hole of the TRM map (the catch-all's
 * hole policy faults: RSTATUS 1). Past the bank's end the DDR window is
 * the catch-all's external region NAVSS0_DDR0/1_MEM1, whose default policy
 * "log" reads 0 with no error; the override below makes it fault (MEMTX_
 * ERROR: RSTATUS 4), so a fetch past the bank sets ERR_STATUS.VBUSMR_ERR.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"

#define VPAC0           0x03800000ULL

#define ENABLE          0x000004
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
#define LDC_CH_RD_OFST  0x020058
#define LDC_IBUF_PIX_START 0x020068
#define LDC_ERR_STATUS  0x020200
#define LDC_FR_PDFTCH   0x02020c
#define LDC_FR_MDFTCH   0x020210

/* CTRL: LDC_EN, IP_DATAMODE 2 (YUV420), 8-bit, one-shot */
#define CTRL_RUN        0x00022011
#define CTRL_LDMAPEN    BIT(1)
#define CTRL_IP_CIRCEN  BIT(11)
#define CTRL_CH_CHANCTRL_EN BIT(16)
#define CTRL_CH_IP_DFMT (3u << 17)
#define ERR_VBUSMR      (7u << 8)

#define DDR_LUMA        0x80000000u
#define DDR_CHROMA      0x80100000u
#define DDR_HI          0x900000000ULL      /* bank 1: 1 GiB */
#define DDR_HI_END      (DDR_HI + 0x40000000ULL)
#define HOLE            0x00001000u

/* 64x32 identity frame, OBW 16 x OBH 8 (j784s4-vpac-ldc-test clean-frame) */
#define PD_LUMA         (160 * 44)
#define PD_CHROMA       (160 * 22)

static uint32_t rd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, VPAC0 + off);
}

static void wr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, VPAC0 + off, v);
}

static QTestState *start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off,"
                               "ddr-layout=0x80000000:1G+0x900000000:1G"
                               " -m 2G -global ti-j784s4.unmodelled-override="
                               "NAVSS0_DDR*_MEM1=fault");

    wr(q, ENABLE, BIT(2));
    wr(q, HWA2_SCH, 1);
    wr(q, LDC_RD_BASE_L, DDR_LUMA);
    wr(q, LDC_RD_420C_BASE_L, DDR_CHROMA);
    wr(q, LDC_COMPUTE_FRSZ, (32 << 16) | 64);
    wr(q, LDC_INPUT_FRSZ, (32 << 16) | 64);
    wr(q, LDC_OUT_BLKSZ, (8 << 8) | 16);
    return q;
}

/* One frame with @ctrl; returns ERR_STATUS.VBUSMR_ERR and clears it */
static uint32_t frame(QTestState *q, uint32_t ctrl)
{
    uint32_t err;

    wr(q, LDC_CTRL, ctrl);
    wr(q, PIPE_CTL(0), 1);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 0);
    err = rd(q, LDC_ERR_STATUS) & ERR_VBUSMR;
    wr(q, LDC_ERR_STATUS, ERR_VBUSMR);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS) & ERR_VBUSMR, ==, 0);
    return err;
}

/*
 * RD_BASE_H / RD_420C_BASE_H: bits 47:32 of the luma / chroma plane. With
 * _L 0x1000 the plane is in a hole (VBUSMR_ERR 1, addressing error); with
 * _H 9 it is at 0x9_0000_1000, in DDR bank 1: a clean frame with the same
 * bytes fetched.
 */
static void test_rd_base_h(void)
{
    QTestState *q = start();

    g_assert_cmphex(frame(q, CTRL_RUN), ==, 0);
    g_assert_cmphex(rd(q, LDC_FR_PDFTCH), ==, PD_LUMA + PD_CHROMA);

    wr(q, LDC_RD_BASE_L, HOLE);
    g_assert_cmphex(frame(q, CTRL_RUN), ==, 1 << 8);
    wr(q, LDC_RD_BASE_H, 9);
    g_assert_cmphex(rd(q, LDC_RD_BASE_H), ==, 9);
    g_assert_cmphex(frame(q, CTRL_RUN), ==, 0);
    g_assert_cmphex(rd(q, LDC_FR_PDFTCH), ==, PD_LUMA + PD_CHROMA);

    wr(q, LDC_RD_420C_BASE_L, HOLE);
    g_assert_cmphex(frame(q, CTRL_RUN), ==, 1 << 8);
    wr(q, LDC_RD_420C_BASE_H, 9);
    g_assert_cmphex(frame(q, CTRL_RUN), ==, 0);
    /* only bits 15:0 are stored (sheet 248: RD_BASE_H 15:0) */
    wr(q, LDC_RD_420C_BASE_H, 0xffff0009);
    g_assert_cmphex(rd(q, LDC_RD_420C_BASE_H), ==, 9);
    g_assert_cmphex(frame(q, CTRL_RUN), ==, 0);
    qtest_quit(q);
}

/*
 * MESH_BASE_H: bits 47:32 of the mesh table (LDMAPEN, M 3, 9 x 5 grid
 * entries 48 bytes a row). At 0x1000 the mesh read fails; at 0x9_0000_1000
 * (zero memory: an identity mesh) the frame is clean and FR_MDFTCH counts
 * the 768 mesh bytes.
 */
static void test_mesh_base_h(void)
{
    QTestState *q = start();

    wr(q, LDC_MESHTABLE_CFG, 3);
    wr(q, LDC_MESH_FRSZ, (32 << 16) | 64);
    wr(q, LDC_MESH_OFST, 48);
    wr(q, LDC_MESH_BASE_L, HOLE);
    g_assert_cmphex(frame(q, CTRL_RUN | CTRL_LDMAPEN), ==, 1 << 8);
    wr(q, LDC_MESH_BASE_H, 9);
    g_assert_cmphex(frame(q, CTRL_RUN | CTRL_LDMAPEN), ==, 0);
    g_assert_cmphex(rd(q, LDC_ERR_STATUS), ==, 0);
    g_assert_cmphex(rd(q, LDC_FR_MDFTCH), ==, 768);
    qtest_quit(q);
}

/*
 * RD_OFST: the luma line offset (bits 15:4, 16-byte units) and, with
 * CTRL.IP_CIRCEN, MOD (bits 29:16) lines of a circular buffer. The luma
 * plane ends 64 KiB before the end of DDR bank 1: its 32 lines fit at
 * 2 KiB a line, not at 4 KiB; a circular buffer of 8 lines fits at 4 KiB.
 * FR_PDFTCH does not depend on the offset.
 */
static void test_rd_ofst(void)
{
    QTestState *q = start();
    uint64_t base = DDR_HI_END - 0x10000;

    wr(q, LDC_RD_BASE_H, base >> 32);
    wr(q, LDC_RD_BASE_L, (uint32_t)base);
    wr(q, LDC_RD_OFST, 0x800);
    g_assert_cmphex(frame(q, CTRL_RUN), ==, 0);
    g_assert_cmphex(rd(q, LDC_FR_PDFTCH), ==, PD_LUMA + PD_CHROMA);
    wr(q, LDC_RD_OFST, 0x1000);
    g_assert_cmphex(frame(q, CTRL_RUN), !=, 0);
    g_assert_cmphex(rd(q, LDC_FR_PDFTCH), ==, PD_LUMA + PD_CHROMA);
    /* IP_CIRCEN off: MOD has no effect */
    wr(q, LDC_RD_OFST, (8 << 16) | 0x1000);
    g_assert_cmphex(frame(q, CTRL_RUN), !=, 0);
    g_assert_cmphex(frame(q, CTRL_RUN | CTRL_IP_CIRCEN), ==, 0);
    /* bits 31:30 are not stored (sheet 248: R/W 29:0) */
    wr(q, LDC_RD_OFST, 0xffffffff);
    g_assert_cmphex(rd(q, LDC_RD_OFST), ==, 0x3fffffff);
    qtest_quit(q);
}

/*
 * CH_RD_OFST: the chroma line offset when CTRL.CH_CHANCTRL_EN is set;
 * without it chroma lines use RD_OFST. Chroma ends 64 KiB before the end
 * of DDR bank 1: its 16 half lines fit at 2 KiB, not at 32 KiB.
 */
static void test_ch_rd_ofst(void)
{
    QTestState *q = start();
    uint64_t base = DDR_HI_END - 0x10000;
    uint32_t chctl = (CTRL_RUN & ~CTRL_CH_IP_DFMT) | CTRL_CH_CHANCTRL_EN;

    wr(q, LDC_RD_420C_BASE_H, base >> 32);
    wr(q, LDC_RD_420C_BASE_L, (uint32_t)base);
    wr(q, LDC_RD_OFST, 0x8000);
    wr(q, LDC_CH_RD_OFST, 0x800);
    g_assert_cmphex(frame(q, CTRL_RUN), !=, 0);
    g_assert_cmphex(frame(q, chctl), ==, 0);
    g_assert_cmphex(rd(q, LDC_FR_PDFTCH), ==, PD_LUMA + PD_CHROMA);
    wr(q, LDC_CH_RD_OFST, 0x8000);
    g_assert_cmphex(frame(q, chctl), !=, 0);
    wr(q, LDC_RD_OFST, 0x800);
    g_assert_cmphex(frame(q, CTRL_RUN), ==, 0);
    /* CH_IP_CIRCEN shares CTRL.IP_CIRCEN, MOD from CH_RD_OFST */
    wr(q, LDC_CH_RD_OFST, (4 << 16) | 0x8000);
    g_assert_cmphex(frame(q, chctl | CTRL_IP_CIRCEN), !=, 0);
    wr(q, LDC_CH_RD_OFST, (1 << 16) | 0x8000);
    g_assert_cmphex(frame(q, chctl | CTRL_IP_CIRCEN), ==, 0);
    qtest_quit(q);
}

/*
 * IBUF_PIX_START: the input pixel (X 12:0, Y 28:16) at the plane bases;
 * the parts of input blocks above or left of it are not fetched. 64x32
 * identity frame, OBW 16 x OBH 8, HwPad 2: block columns fetch input
 * x 0-17, 14-33, 30-49, 46-63 (16-byte rows 32 + 48 + 48 + 32 bytes),
 * block rows y 0-9, 6-17, 14-25, 22-31 (44 luma lines, 22 chroma).
 * Y 8: luma lines 8-9, 8-17, 14-25, 22-31 (34), chroma rows (y - 8) / 2
 * 0, 0-4, 3-8, 7-11 (17). X 16: columns 16-17, 16-33, 30-49, 46-63 at
 * x - 16: 16 + 32 + 48 + 32 = 128 bytes a line.
 */
static void test_ibuf_pix_start(void)
{
    QTestState *q = start();

    wr(q, LDC_IBUF_PIX_START, 8 << 16);
    g_assert_cmphex(frame(q, CTRL_RUN), ==, 0);
    g_assert_cmphex(rd(q, LDC_FR_PDFTCH), ==, 160 * 34 + 160 * 17);
    wr(q, LDC_IBUF_PIX_START, 16);
    g_assert_cmphex(frame(q, CTRL_RUN), ==, 0);
    g_assert_cmphex(rd(q, LDC_FR_PDFTCH), ==, 128 * 44 + 128 * 22);
    wr(q, LDC_IBUF_PIX_START, (8 << 16) | 16);
    g_assert_cmphex(frame(q, CTRL_RUN), ==, 0);
    g_assert_cmphex(rd(q, LDC_FR_PDFTCH), ==, 128 * 34 + 128 * 17);
    /* 13-bit fields (sheet 248: 28:16, 12:0) */
    wr(q, LDC_IBUF_PIX_START, 0xffffffff);
    g_assert_cmphex(rd(q, LDC_IBUF_PIX_START), ==, 0x1fff1fff);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-vpac-ldc-rd/rd-base-h", test_rd_base_h);
    qtest_add_func("/j784s4-vpac-ldc-rd/mesh-base-h", test_mesh_base_h);
    qtest_add_func("/j784s4-vpac-ldc-rd/rd-ofst", test_rd_ofst);
    qtest_add_func("/j784s4-vpac-ldc-rd/ch-rd-ofst", test_ch_rd_ofst);
    qtest_add_func("/j784s4-vpac-ldc-rd/ibuf-pix-start", test_ibuf_pix_start);
    return g_test_run();
}
