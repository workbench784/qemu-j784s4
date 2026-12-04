/*
 * qtest for the VISS0 sub-block of the J784S4 VPAC model
 * (hw/misc/ti-j784s4-vpac-viss.c over hw/misc/ti-j784s4-vpac.c).
 * Values and behaviour: TI register workbook J784S4_Registers_Public_20250808
 * sheet 248_VPAC0 (VISS rows) and TRM SPRUJ52E 6.7.3 (VISS).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"

#define VPAC0           0x03800000ULL
#define VPAC1           0x03c00000ULL

#define ENABLE          0x000004
#define   VISS0_ENABLE  BIT(0)
#define INTD_EN_L0(k)   (0x004100 + (k) * 4)    /* line 0, level set */
#define INTD_ST_L0(k)   (0x004500 + (k) * 4)
#define PIPE_CTL(p)     (0x010000 + (p) * 4)
#define HWA0_SCH        0x010100

#define VISS_REVISION   0x100000
#define VISS_FUSE       0x100004
#define VISS_LINEMEM    0x100008
#define VISS_CNTL       0x100010
#define FCP2_CNTL       0x100040
#define VISS_DBG_CTL    0x100080
#define VISS_DBG_STAT   0x100084
#define GLBCECONFIG     0x100100
#define GLBCE_INT_STAT  0x100108
#define GLBCE_DBG_CTL   0x10010c
#define GLBCE_DBG_STAT  0x100110
#define NSF4V_INT_STAT  0x100180
#define NSF4V_DBG_CTL   0x100184
#define NSF4V_DBG_STAT  0x100188
#define LSE_PARAM       0x100400
#define LSE_IDLE        0x100408
#define LSE_SRC_BUF_BA0 0x100420
#define LSE_DST_CFG(j)  (0x100450 + (j) * 0x10)
#define LSE_DST_BA(j)   (0x10045c + (j) * 0x10)
#define LSE_H3A_BUF_BA  0x1004f8
#define GLBCE_CFG       0x103800
#define GLBCE_LUT_FI0   0x10382c
#define GLBCE_STATMEM0  0x104000
#define CFA_COEF0       0x10900c
#define CFA_INT_STATUS  0x109dd0
#define FCC_CFG_1       0x110004
#define FCC_CFG_2       0x110008
#define FCC_INT_STATUS  0x110068
#define FCC_DEBUG_CTL   0x110100
#define FCC_DEBUG_STAT  0x110104
#define FCC_CONTRAST0   0x110800
#define FCC_HIST(j)     (0x113800 + (j) * 4)
#define RAWFE_INT_STAT  0x120198
#define RAWFE_DBG_CTL   0x120200
#define RAWFE_DBG_STAT1 0x120208
#define RAWFE_DBG_HWBP  0x120204
#define RAWFE_DBG_STAT2 0x12020c
#define LSE_SRC_FRAME   0x100418
#define H3A_PCR         0x120404
#define RAWFE_LUT1      0x121800
#define HIST_CTRL       0x1405f0
#define RAWHIST(j)      (0x140800 + (j) * 4)
#define NSF4V_LUT0      0x141000
#define NSF4V_DBG_MEM0  0x144000
#define FCP2_CFA_LUT0   0x168000
#define CAC_INT_STAT    0x180080
#define CAC_LUT0        0x182000
#define CAC_DBG_CTL     0x180100
#define CAC_DBG_STAT    0x180104
#define CFA_DEBUG_CTL   0x10a000
#define CFA_DEBUG_STAT  0x10a004
#define EE_INT_STATUS   0x150100
#define EE_LUT0         0x152000
#define GLBCE_MODE      0x103804
#define GLBCE_CONTROL0  0x103808
#define GLBCE_CONTROL1  0x10380c
#define EE_CFG_0        0x150000
#define EE_ENABLE       0x150008
#define FCP2_EE         0x010000            /* FCP2 EE = FCP EE + this */

/* INTD group 0 (VISS0) bits, sheet 248 ENABLE_REG_LEVEL_VPAC_OUT_0_0 */
#define EV_RAWFE_CFG_ERR        BIT(0)
#define EV_H3A_AEW              BIT(1)
#define EV_H3A_AF               BIT(2)
#define EV_H3A                  BIT(3)
#define EV_H3A_BUF_OVF          BIT(4)
#define EV_NSF4V_LINEMEM        BIT(5)
#define EV_GLBCE_CFG_ERR        BIT(8)
#define EV_GLBCE_FILT_START     BIT(9)
#define EV_GLBCE_FILT_DONE      BIT(10)
#define EV_FCFA_CFG_ERR         BIT(14)
#define EV_FCC_CFG_ERR          BIT(15)
#define EV_FCC_OUTIF_OVF        BIT(16)
#define EV_FCC_HIST_READ_ERR    BIT(17)
#define EV_EE_CFG_ERR           BIT(18)
#define EV_LSE_FR_DONE          BIT(20)
#define EV_LSE_OUT_FR_START     BIT(24)
#define EV_CAC_CFG_ERR          BIT(26)

static uint32_t rd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, VPAC0 + off);
}

static void wr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, VPAC0 + off, v);
}

/* VISS0 enabled, HWA0 scheduled on pipeline 0, all group-0 events on */
static QTestState *viss_start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    wr(q, ENABLE, VISS0_ENABLE);
    wr(q, HWA0_SCH, 1);                 /* SCH_EN, PIPELINE_NUM 0 */
    wr(q, INTD_EN_L0(0), 0xffffffff);
    return q;
}

static void frame_begin(QTestState *q)
{
    wr(q, PIPE_CTL(0), 1);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 1);
}

static void frame_end(QTestState *q)
{
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 0);
}

/* Sheet 248 VISS_TOP: the read-only constants, both instances */
static void test_constants(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    for (int i = 0; i < 2; i++) {
        uint64_t b = i ? VPAC1 : VPAC0;

        g_assert_cmphex(qtest_readl(q, b + VISS_REVISION), ==, 0x64c40100);
        g_assert_cmphex(qtest_readl(q, b + VISS_FUSE), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + VISS_LINEMEM), ==, 0x1000);
        qtest_writel(q, b + VISS_FUSE, 0xffffffff);
        qtest_writel(q, b + VISS_LINEMEM, 0xffffffff);
        g_assert_cmphex(qtest_readl(q, b + VISS_FUSE), ==, 0);
        g_assert_cmphex(qtest_readl(q, b + VISS_LINEMEM), ==, 0x1000);
    }
    qtest_quit(q);
}

/* 8/16/64-bit accesses; VISS_DBG_CTL.PRTL_WR_EN / VISS_DBG_STAT.PRTL_WR */
static void test_widths_partial_write(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    g_assert_cmphex(qtest_readb(q, VPAC0 + VISS_REVISION + 3), ==, 0x64);
    g_assert_cmphex(qtest_readw(q, VPAC0 + VISS_REVISION + 2), ==, 0x64c4);
    g_assert_cmphex(qtest_readw(q, VPAC0 + VISS_REVISION), ==, 0x0100);
    g_assert_cmphex(qtest_readq(q, VPAC0 + VISS_REVISION), ==,
                    0x0000000064c40100ULL);

    /* partial write, capture off: bytes written, nothing captured */
    wr(q, FCP2_CNTL, 0x00120001);
    qtest_writeb(q, VPAC0 + FCP2_CNTL + 2, 0x34);
    g_assert_cmphex(rd(q, FCP2_CNTL), ==, 0x00340001);
    g_assert_cmphex(rd(q, VISS_DBG_STAT), ==, 0);

    /* capture on: a 16-bit write sets PRTL_WR, a 32-bit one does not */
    wr(q, VISS_DBG_CTL, 2);
    wr(q, FCP2_CNTL, 0);
    g_assert_cmphex(rd(q, VISS_DBG_STAT), ==, 0);
    qtest_writew(q, VPAC0 + FCP2_CNTL, 0x0005);
    g_assert_cmphex(rd(q, FCP2_CNTL), ==, 0x00000005);
    g_assert_cmphex(rd(q, VISS_DBG_STAT), ==, 2);
    wr(q, VISS_DBG_STAT, 2);                            /* R/W1TC */
    g_assert_cmphex(rd(q, VISS_DBG_STAT), ==, 0);

    /* a byte write to a W1TC register leaves the other bytes' bits */
    wr(q, VISS_CNTL, 1);
    wr(q, GLBCECONFIG, 1);                  /* GLBCE warm-up: FILT_* */
    g_assert_cmphex(rd(q, GLBCE_INT_STAT), ==, 0xc);
    qtest_writeb(q, VPAC0 + GLBCE_INT_STAT + 1, 0xff);
    g_assert_cmphex(rd(q, GLBCE_INT_STAT), ==, 0xc);
    qtest_writeb(q, VPAC0 + GLBCE_INT_STAT, 0x08);
    g_assert_cmphex(rd(q, GLBCE_INT_STAT), ==, 0x4);

    /* 64-bit write: two words, not partial */
    wr(q, VISS_DBG_STAT, 2);
    qtest_writeq(q, VPAC0 + LSE_SRC_BUF_BA0, 0x80000040800000c0ULL);
    g_assert_cmphex(rd(q, LSE_SRC_BUF_BA0), ==, 0x800000c0);
    g_assert_cmphex(rd(q, LSE_SRC_BUF_BA0 + 4), ==, 0x80000040);
    g_assert_cmphex(rd(q, VISS_DBG_STAT), ==, 0);
    qtest_quit(q);
}

/* TRM 6.7.3.1.8.4.2: GLBCE bypassed, its window answers with an error */
static void test_glbce_bypass(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    wr(q, INTD_EN_L0(0), EV_GLBCE_CFG_ERR);
    wr(q, GLBCE_CFG, 1);
    g_assert_cmphex(rd(q, GLBCE_CFG), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L0(0)), ==, EV_GLBCE_CFG_ERR);
    wr(q, INTD_ST_L0(0) + 0x200, EV_GLBCE_CFG_ERR);     /* STATUS_CLR */
    g_assert_cmphex(rd(q, GLBCE_STATMEM0), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L0(0)), ==, EV_GLBCE_CFG_ERR);
    wr(q, INTD_ST_L0(0) + 0x200, EV_GLBCE_CFG_ERR);

    /* GLBCE on: ordinary register and memory, no event */
    wr(q, VISS_CNTL, 1);
    wr(q, GLBCE_CFG, 1);
    g_assert_cmphex(rd(q, GLBCE_CFG), ==, 1);
    wr(q, GLBCE_STATMEM0, 0x12345678);
    g_assert_cmphex(rd(q, GLBCE_STATMEM0), !=, 0);
    g_assert_cmphex(rd(q, INTD_ST_L0(0)), ==, 0);
    wr(q, VISS_CNTL, 0);
    g_assert_cmphex(rd(q, GLBCE_CFG), ==, 0);
    wr(q, VISS_CNTL, 1);
    g_assert_cmphex(rd(q, GLBCE_CFG), ==, 1);           /* kept */
    qtest_quit(q);
}

/* TRM 6.7.3.1.12.2 Table 6-133: memory accesses during an active frame */
static void test_cfg_errors(void)
{
    QTestState *q = viss_start();

    /* outside a frame: no error */
    rd(q, RAWFE_LUT1);
    wr(q, VISS_CNTL, 0x7);                  /* GLBCE, NSF4V, CAC on */
    wr(q, HIST_CTRL, 0x2101);               /* raw histogram with LUT */
    wr(q, GLBCE_LUT_FI0, 0x10);
    g_assert_cmphex(rd(q, RAWFE_INT_STAT), ==, 0);
    g_assert_cmphex(rd(q, GLBCE_INT_STAT), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L0(0)), ==, 0);

    frame_begin(q);
    rd(q, RAWFE_LUT1);                                  /* RAWFE LUT1 */
    g_assert_cmphex(rd(q, RAWFE_INT_STAT), ==, BIT(0));
    g_assert_cmphex(rd(q, INTD_ST_L0(0)) & EV_RAWFE_CFG_ERR, !=, 0);

    wr(q, GLBCE_CFG, 1);                                /* not a LUT */
    g_assert_cmphex(rd(q, GLBCE_INT_STAT), ==, 0);
    rd(q, GLBCE_LUT_FI0);                               /* LUT read */
    g_assert_cmphex(rd(q, GLBCE_INT_STAT), ==, 0);
    wr(q, GLBCE_LUT_FI0, 0x20);                         /* LUT write */
    g_assert_cmphex(rd(q, GLBCE_INT_STAT), ==, BIT(0));
    rd(q, GLBCE_STATMEM0);                              /* STATMEM */
    g_assert_cmphex(rd(q, GLBCE_INT_STAT), ==, BIT(0) | BIT(1));
    g_assert_cmphex(rd(q, INTD_ST_L0(0)) & EV_GLBCE_CFG_ERR, !=, 0);

    wr(q, NSF4V_LUT0, 1);                               /* NSF4V LUT */
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, BIT(1));
    g_assert_cmphex(rd(q, INTD_ST_L0(0)) & EV_NSF4V_LINEMEM, ==, 0);
    wr(q, NSF4V_DBG_MEM0, 1);                           /* write: none */
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, BIT(1));
    rd(q, NSF4V_DBG_MEM0);                              /* diag read */
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, BIT(1) | BIT(0));
    g_assert_cmphex(rd(q, INTD_ST_L0(0)) & EV_NSF4V_LINEMEM, !=, 0);

    rd(q, CFA_COEF0);                                   /* FIR read: none */
    g_assert_cmphex(rd(q, CFA_INT_STATUS), ==, 0);
    wr(q, CFA_COEF0, 1);                                /* FIR write */
    g_assert_cmphex(rd(q, CFA_INT_STATUS), ==, BIT(2));
    g_assert_cmphex(rd(q, INTD_ST_L0(0)) & EV_FCFA_CFG_ERR, !=, 0);

    wr(q, FCP2_CFA_LUT0, 1);                            /* FCP2 off */
    g_assert_cmphex(rd(q, CFA_INT_STATUS + 0x60000), ==, 0);
    wr(q, FCP2_CNTL, 1);                                /* PIXCLK_EN */
    wr(q, FCP2_CFA_LUT0, 1);
    g_assert_cmphex(rd(q, CFA_INT_STATUS + 0x60000), ==, BIT(0));

    wr(q, FCC_CONTRAST0, 1);                            /* LUT disabled */
    g_assert_cmphex(rd(q, FCC_INT_STATUS), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L0(0)) & EV_FCC_CFG_ERR, ==, 0);
    wr(q, FCC_CFG_2, BIT(8));                           /* CONTRASTEN */
    wr(q, FCC_CONTRAST0, 1);
    g_assert_cmphex(rd(q, FCC_INT_STATUS), ==, BIT(5));
    g_assert_cmphex(rd(q, INTD_ST_L0(0)) & EV_FCC_CFG_ERR, !=, 0);

    rd(q, EE_LUT0);                                     /* EE LUT */
    g_assert_cmphex(rd(q, EE_INT_STATUS), ==, BIT(0));
    g_assert_cmphex(rd(q, INTD_ST_L0(0)) & EV_EE_CFG_ERR, !=, 0);

    rd(q, CAC_LUT0);                                    /* CAC LUT */
    g_assert_cmphex(rd(q, CAC_INT_STAT), ==, BIT(0));
    g_assert_cmphex(rd(q, INTD_ST_L0(0)) & EV_CAC_CFG_ERR, !=, 0);

    frame_end(q);
    rd(q, RAWFE_LUT1);
    wr(q, RAWFE_INT_STAT, BIT(0));                      /* R/W1TC */
    g_assert_cmphex(rd(q, RAWFE_INT_STAT), ==, 0);
    wr(q, GLBCE_INT_STAT, 0x7f);
    wr(q, CFA_COEF0, 2);                                /* after the frame */
    g_assert_cmphex(rd(q, CFA_INT_STATUS), ==, BIT(2));
    g_assert_cmphex(rd(q, GLBCE_INT_STAT), ==, 0);
    qtest_quit(q);
}

/*
 * Every RAWFE and FLEXCFA configuration-error bit (sheet 248 RAWFE_INT_STAT
 * bits 0-9, FLEXCFA_INT_STATUS bits 0-4, both R/W1TC; TRM 6.7.3.1.12.2
 * Table 6-133, 6.7.3.2.3.1 Table 6-136): an access to each memory window
 * during the VISS frame sets its bit and the INTD event, writing 0 keeps
 * it, writing 1 clears it.  FCP2's FLEXCFA needs FCP2_CNTL.PIXCLK_EN.
 */
static void cfg_err_one(QTestState *q, uint32_t win, bool write,
                        uint32_t stat, int bit, uint32_t ev)
{
    if (write) {
        wr(q, win, 1);
    } else {
        rd(q, win);
    }
    g_assert_cmphex(rd(q, stat), ==, BIT(bit));
    g_assert_cmphex(rd(q, INTD_ST_L0(0)) & ev, !=, 0);
    wr(q, stat, 0);                                     /* write 0: no effect */
    g_assert_cmphex(rd(q, stat), ==, BIT(bit));
    wr(q, stat, BIT(bit));                              /* W1TC */
    g_assert_cmphex(rd(q, stat), ==, 0);
}

static void test_cfg_errors_all(void)
{
    static const struct {
        uint32_t win;
        bool write;
        int bit;
    } rawfe[] = {
        { 0x121800, false, 0 },         /* PWL LUT1 */
        { 0x121000, true,  1 },         /* PWL LUT2 */
        { 0x120800, false, 2 },         /* PWL LUT3 */
        { 0x122000, true,  3 },         /* WDR LUT */
        { 0x122800, false, 4 },         /* H3A LUT */
        { 0x132000, true,  5 },         /* H3A line RAM */
        { 0x130000, false, 6 },         /* H3A accumulator RAM */
        { 0x123000, true,  7 },         /* DPC LUT */
        { 0x124000, false, 8 },         /* DPC line RAM */
        { 0x128000, true,  9 },         /* LSC table */
    }, cfa[] = {
        { 0x108000, false, 0 },         /* LUT */
        { 0x10c000, true,  1 },         /* pixel (line) array */
        { 0x10900c, true,  2 },         /* FIR filter MMRs: writes */
        { 0x158000, false, 3 },         /* DLUT */
        { 0x10ac00, true,  4 },         /* CLUT */
    };
    QTestState *q = viss_start();
    size_t i;

    wr(q, FCP2_CNTL, 1);                                /* FCP2 PIXCLK_EN */
    for (i = 0; i < ARRAY_SIZE(rawfe); i++) {           /* outside a frame */
        rd(q, rawfe[i].win);
    }
    g_assert_cmphex(rd(q, RAWFE_INT_STAT), ==, 0);

    frame_begin(q);
    for (i = 0; i < ARRAY_SIZE(rawfe); i++) {
        cfg_err_one(q, rawfe[i].win, rawfe[i].write, RAWFE_INT_STAT,
                    rawfe[i].bit, EV_RAWFE_CFG_ERR);
    }
    for (i = 0; i < ARRAY_SIZE(cfa); i++) {
        cfg_err_one(q, cfa[i].win, cfa[i].write, CFA_INT_STATUS,
                    cfa[i].bit, EV_FCFA_CFG_ERR);
        /* FCP2's DLUT window is 0x15c000, the rest FCP's + 0x60000 */
        cfg_err_one(q, cfa[i].bit == 3 ? 0x15c000 : cfa[i].win + 0x60000,
                    cfa[i].write, CFA_INT_STATUS + 0x60000, cfa[i].bit,
                    EV_FCFA_CFG_ERR);
    }
    frame_end(q);
    qtest_quit(q);
}

/* A VISS frame: H3A busy and events, LSE, GLBCE filter, debug events */
static void test_frame(void)
{
    QTestState *q = viss_start();

    wr(q, H3A_PCR, 0xffc007f8 | BIT(0) | BIT(16));     /* AF_EN, AEW_EN */
    wr(q, LSE_SRC_BUF_BA0, BIT(31));
    wr(q, LSE_DST_BA(0), BIT(31));
    wr(q, LSE_H3A_BUF_BA, BIT(31));
    wr(q, VISS_CNTL, 7);                        /* GLBCE, NSF4V, CAC on */
    wr(q, GLBCE_DBG_CTL, 0x1f);
    wr(q, CAC_DBG_CTL, 0x1b);                           /* not SOF */
    wr(q, CFA_DEBUG_CTL, 0x7);
    wr(q, NSF4V_DBG_CTL, 0x1e);                         /* DBG_EN off */
    wr(q, RAWFE_DBG_CTL, 0xff9);    /* DBG_EN, VS/VE/HS/HE, PIPE_ADV... */
    wr(q, FCC_CFG_1, BIT(11));                          /* Y12 only */
    wr(q, FCC_DEBUG_CTL, 0x1fff);
    g_assert_cmphex(rd(q, LSE_IDLE), ==, 0);

    frame_begin(q);
    g_assert_cmphex(rd(q, H3A_PCR) & (BIT(15) | BIT(18)), ==,
                    BIT(15) | BIT(18));
    g_assert_cmphex(rd(q, LSE_IDLE), ==,
                    BIT(0) | BIT(1) | BIT(4) | BIT(12) | BIT(24));
    g_assert_cmphex(rd(q, INTD_ST_L0(0)), ==, EV_LSE_OUT_FR_START);
    g_assert_cmphex(rd(q, GLBCE_DBG_STAT), ==, 0x06);  /* SOL, SOF */
    g_assert_cmphex(rd(q, RAWFE_DBG_STAT1), ==, 0x828);
    g_assert_cmphex(rd(q, CAC_DBG_STAT), ==, 0x02);    /* SOL */
    g_assert_cmphex(rd(q, CFA_DEBUG_STAT), ==, 0x06);  /* SOL, SOF */

    frame_end(q);
    g_assert_cmphex(rd(q, H3A_PCR) & (BIT(15) | BIT(18)), ==, 0);
    g_assert_cmphex(rd(q, LSE_IDLE), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L0(0)), ==,
                    EV_LSE_OUT_FR_START | EV_H3A_AEW | EV_H3A_AF | EV_H3A |
                    EV_GLBCE_FILT_START | EV_GLBCE_FILT_DONE |
                    EV_LSE_FR_DONE);
    g_assert_cmphex(rd(q, GLBCE_INT_STAT), ==, 0xc);
    g_assert_cmphex(rd(q, GLBCE_DBG_STAT), ==, 0x1e);
    g_assert_cmphex(rd(q, NSF4V_DBG_STAT), ==, 0);
    g_assert_cmphex(rd(q, CAC_DBG_STAT), ==, 0x1a);
    g_assert_cmphex(rd(q, CFA_DEBUG_STAT), ==, 0x06);
    g_assert_cmphex(rd(q, RAWFE_DBG_STAT1), ==, 0x878);
    g_assert_cmphex(rd(q, FCC_DEBUG_STAT), ==, BIT(12) | BIT(3) | BIT(2));
    wr(q, GLBCE_DBG_STAT, 0x1e);                        /* R/W1TC */
    g_assert_cmphex(rd(q, GLBCE_DBG_STAT), ==, 0);
    qtest_quit(q);
}

/* VISS gated (VPAC ENABLE bit 0 clear): no frame, no frame events */
static void test_frame_gated(void)
{
    QTestState *q = viss_start();

    wr(q, ENABLE, 0);
    wr(q, H3A_PCR, 0xffc007f8 | BIT(0));
    frame_begin(q);
    g_assert_cmphex(rd(q, H3A_PCR) & BIT(15), ==, 0);
    rd(q, RAWFE_LUT1);
    g_assert_cmphex(rd(q, RAWFE_INT_STAT), ==, 0);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 1);         /* held */
    g_assert_cmphex(rd(q, INTD_ST_L0(0)), ==, 0);
    qtest_quit(q);
}

/* FCC HIST and NSF4V RAWHIST: a read begun and not finished */
static void test_histograms(void)
{
    QTestState *q = viss_start();

    wr(q, VISS_CNTL, 2);                                /* NSF4V on */
    wr(q, HIST_CTRL, 0x2001);                           /* HIST_EN */
    rd(q, FCC_HIST(0));
    rd(q, FCC_HIST(255));                               /* complete */
    rd(q, RAWHIST(0));
    rd(q, RAWHIST(127));
    frame_begin(q);
    frame_end(q);
    g_assert_cmphex(rd(q, FCC_INT_STATUS), ==, 0);
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, 0);

    rd(q, FCC_HIST(0));                                 /* incomplete */
    rd(q, RAWHIST(0));
    frame_begin(q);
    g_assert_cmphex(rd(q, FCC_INT_STATUS), ==, BIT(11));
    g_assert_cmphex(rd(q, INTD_ST_L0(0)) & EV_FCC_HIST_READ_ERR, !=, 0);
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, 0);
    frame_end(q);
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, BIT(2));
    wr(q, NSF4V_INT_STAT, BIT(2));
    wr(q, FCC_INT_STATUS, BIT(11));
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, 0);
    g_assert_cmphex(rd(q, FCC_INT_STATUS), ==, 0);

    /* reported once */
    frame_begin(q);
    frame_end(q);
    g_assert_cmphex(rd(q, FCC_INT_STATUS), ==, 0);
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, 0);
    qtest_quit(q);
}

/* LSE DST_BUF_CFG_j: YUV422_OUT_EN of a luma channel disables its chroma */
static void test_lse_yuv422(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    wr(q, LSE_DST_CFG(0), BIT(28));
    g_assert_cmphex(rd(q, LSE_DST_CFG(0)), ==, BIT(28));
    g_assert_cmphex(rd(q, LSE_DST_CFG(1)), ==, BIT(31));
    wr(q, LSE_DST_CFG(1), 0xffffffff);                  /* bit 31 is R */
    g_assert_cmphex(rd(q, LSE_DST_CFG(1)), ==, 0xb000061f);
    wr(q, LSE_DST_CFG(0), 0);
    g_assert_cmphex(rd(q, LSE_DST_CFG(1)), ==, 0x3000061f);
    wr(q, LSE_DST_CFG(2), BIT(28) | BIT(29));
    g_assert_cmphex(rd(q, LSE_DST_CFG(3)), ==, BIT(31));
    g_assert_cmphex(rd(q, LSE_DST_CFG(4)), ==, 0);
    qtest_quit(q);
}

/*
 * TRM 6.7.3.1.4, 6.7.3.1.8.1-6.7.3.1.8.3: CAC, NSF4V and GLBCE are off and
 * FCP2's pixel clock gated at reset, so a frame raises none of their
 * configuration errors or debug events; the LSE parameters are read-only.
 */
static void test_defaults(void)
{
    QTestState *q = viss_start();

    g_assert_cmphex(rd(q, VISS_CNTL), ==, 0);
    g_assert_cmphex(rd(q, FCP2_CNTL), ==, 0);
    g_assert_cmphex(rd(q, LSE_PARAM), ==, 0xe613055d);
    wr(q, LSE_PARAM, 0);
    g_assert_cmphex(rd(q, LSE_PARAM), ==, 0xe613055d);

    wr(q, NSF4V_DBG_CTL, 0x1f);
    wr(q, CAC_DBG_CTL, 0x1f);
    frame_begin(q);
    wr(q, NSF4V_LUT0, 1);
    rd(q, NSF4V_DBG_MEM0);
    rd(q, CAC_LUT0);
    wr(q, FCP2_CFA_LUT0, 1);
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, 0);
    g_assert_cmphex(rd(q, CAC_INT_STAT), ==, 0);
    g_assert_cmphex(rd(q, CFA_INT_STATUS + 0x60000), ==, 0);
    frame_end(q);
    g_assert_cmphex(rd(q, NSF4V_DBG_STAT), ==, 0);
    g_assert_cmphex(rd(q, CAC_DBG_STAT), ==, 0);
    g_assert_cmphex(rd(q, GLBCE_INT_STAT), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L0(0)) &
                    (EV_NSF4V_LINEMEM | EV_CAC_CFG_ERR | EV_FCFA_CFG_ERR |
                     EV_GLBCE_FILT_START | EV_GLBCE_FILT_DONE), ==, 0);

    /* the enables are R/W */
    wr(q, VISS_CNTL, 0xffffffff);
    g_assert_cmphex(rd(q, VISS_CNTL), ==, 0x7);
    wr(q, FCP2_CNTL, 0xffffffff);
    g_assert_cmphex(rd(q, FCP2_CNTL), ==, 0x00ff0007);
    qtest_quit(q);
}

/* TRM 6.7.3.2.4.6.8: only the engine enabled at the frame start is busy */
static void test_h3a_one_engine(void)
{
    QTestState *q = viss_start();

    wr(q, H3A_PCR, 0xffc007f8 | BIT(16));               /* AEW_EN only */
    frame_begin(q);
    g_assert_cmphex(rd(q, H3A_PCR) & (BIT(15) | BIT(18)), ==, BIT(18));
    frame_end(q);
    g_assert_cmphex(rd(q, H3A_PCR) & (BIT(15) | BIT(18)), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L0(0)) & (EV_H3A_AEW | EV_H3A_AF | EV_H3A),
                    ==, EV_H3A_AEW | EV_H3A);
    qtest_quit(q);
}

/*
 * Sheet 248 H3A_PCR.OVF (R/W1TC) and TRM 6.7.3.2.3.1 H3A_BUF_OVRFLOW: an
 * H3A engine on with no LSE H3A output channel (H3A_BUF_BA.ENABLE 0)
 * overflows the H3A output buffer at the frame's end; with the channel on
 * it does not.
 */
static void test_h3a_overflow(void)
{
    QTestState *q = viss_start();

    wr(q, H3A_PCR, 0xffc007f8);                         /* engines off */
    frame_begin(q);
    frame_end(q);
    g_assert_cmphex(rd(q, H3A_PCR), ==, 0xffc007f8);

    wr(q, H3A_PCR, 0xffc007f8 | BIT(0));                /* AF_EN */
    wr(q, LSE_H3A_BUF_BA, BIT(31));                     /* channel on */
    frame_begin(q);
    frame_end(q);
    g_assert_cmphex(rd(q, H3A_PCR), ==, 0xffc007f8 | BIT(0));
    g_assert_cmphex(rd(q, INTD_ST_L0(0)) & EV_H3A_BUF_OVF, ==, 0);

    wr(q, LSE_H3A_BUF_BA, 0);                           /* channel off */
    frame_begin(q);
    g_assert_cmphex(rd(q, H3A_PCR) & BIT(21), ==, 0);
    frame_end(q);
    g_assert_cmphex(rd(q, H3A_PCR), ==, 0xffc007f8 | BIT(0) | BIT(21));
    g_assert_cmphex(rd(q, INTD_ST_L0(0)) & EV_H3A_BUF_OVF, ==,
                    EV_H3A_BUF_OVF);
    wr(q, H3A_PCR, 0xffc007f8 | BIT(0));                /* 0: OVF kept */
    g_assert_cmphex(rd(q, H3A_PCR) & BIT(21), ==, BIT(21));
    wr(q, H3A_PCR, 0xffc007f8 | BIT(0) | BIT(21));      /* W1TC */
    g_assert_cmphex(rd(q, H3A_PCR), ==, 0xffc007f8 | BIT(0));
    qtest_quit(q);
}

/*
 * FLEXCC_INT_STATUS OVERFLOW_IF_* (VPAC0 0x03910068 bits 4:0, R/W1TC) and
 * VISS event 16 FCC_OUTIF_OVF_ERR (TRM 6.7.2.4): an FCC output interface
 * enabled in FLEXCC_CFG_1 that no enabled LSE output channel takes through
 * LSEOUT_MUX_CNTL (reset 2200h) overflows at the frame's end; FCP2's only
 * with FCP2_CNTL.PIXCLK_EN.  The FIFO cause itself is a HW-VERIFY choice.
 */
static void test_fcc_overflow(void)
{
    const uint64_t lseout_mux = 0x100044, fcp2 = 0x60000;
    QTestState *q = viss_start();

    g_assert_cmphex(rd(q, lseout_mux), ==, 0x2200);
    wr(q, LSE_DST_BA(0), BIT(31));                      /* LSE[0]: FCP Y12 */
    wr(q, FCC_CFG_1, BIT(11));                          /* Y12 */
    frame_begin(q);
    frame_end(q);
    g_assert_cmphex(rd(q, FCC_INT_STATUS), ==, 0);
    g_assert_cmphex(rd(q, INTD_ST_L0(0)) & EV_FCC_OUTIF_OVF, ==, 0);

    wr(q, FCC_CFG_1, BIT(11) | BIT(12));                /* Y12, UV12 */
    frame_begin(q);
    g_assert_cmphex(rd(q, FCC_INT_STATUS), ==, 0);
    frame_end(q);
    g_assert_cmphex(rd(q, FCC_INT_STATUS), ==, BIT(1));  /* UV12 lost */
    g_assert_cmphex(rd(q, INTD_ST_L0(0)) & EV_FCC_OUTIF_OVF, ==,
                    EV_FCC_OUTIF_OVF);
    wr(q, FCC_INT_STATUS, 0);                           /* 0: kept */
    g_assert_cmphex(rd(q, FCC_INT_STATUS), ==, BIT(1));
    wr(q, FCC_INT_STATUS, BIT(1));                      /* W1TC */
    g_assert_cmphex(rd(q, FCC_INT_STATUS), ==, 0);

    wr(q, LSE_DST_CFG(0), BIT(28));     /* YUV422: LSE[1]'s FCP UV12 too */
    frame_begin(q);
    frame_end(q);
    g_assert_cmphex(rd(q, FCC_INT_STATUS), ==, 0);

    /* LSE[0] to FCP2 Y12: FCP's Y12 lost; FCP2's Y12 taken */
    wr(q, lseout_mux, 0x2201);
    wr(q, fcp2 + FCC_CFG_1, BIT(11) | (2 << 18));       /* Y12, B8 */
    frame_begin(q);
    frame_end(q);
    g_assert_cmphex(rd(q, FCC_INT_STATUS), ==, BIT(0));
    g_assert_cmphex(rd(q, fcp2 + FCC_INT_STATUS), ==, 0);   /* no PIXCLK */
    wr(q, FCP2_CNTL, BIT(0));
    frame_begin(q);
    frame_end(q);
    g_assert_cmphex(rd(q, fcp2 + FCC_INT_STATUS), ==, BIT(4));  /* S8B8 */
    wr(q, LSE_DST_BA(4), BIT(31));
    wr(q, lseout_mux, 0x12201);                         /* LSE[4]: FCP2 S8 */
    wr(q, fcp2 + FCC_INT_STATUS, 0x1f);
    wr(q, FCC_INT_STATUS, 0x1f);
    wr(q, FCC_CFG_1, BIT(12));                          /* UV12 only */
    frame_begin(q);
    frame_end(q);
    g_assert_cmphex(rd(q, fcp2 + FCC_INT_STATUS), ==, 0);
    g_assert_cmphex(rd(q, FCC_INT_STATUS), ==, 0);
    qtest_quit(q);
}

/*
 * H3A_ADVANCED (VPAC0 0x0392047C): AF_MODE is stored R/W (its effect needs
 * the ID key, sheet 248), AEW_MODE takes a write only after the ID key
 * 0xDC00; the key is taken at [31:16] (sheet 248) or [31:15] (TRM
 * 6.7.3.2.4.6.5.1); the ID field reads 0.  Statistics are not computed:
 * only the register shows.
 */
static void test_h3a_advanced(void)
{
    const uint32_t h3a_adv = 0x12047c;
    QTestState *q = viss_start();

    g_assert_cmphex(rd(q, h3a_adv), ==, 0);
    wr(q, h3a_adv, 0x11);                       /* no key: AF_MODE stored */
    g_assert_cmphex(rd(q, h3a_adv), ==, 0x01);
    wr(q, h3a_adv, 0x12340010);                 /* not a key */
    g_assert_cmphex(rd(q, h3a_adv), ==, 0);
    wr(q, h3a_adv, 0xca000000);                 /* AF key at [31:16] */
    g_assert_cmphex(rd(q, h3a_adv), ==, 0);
    wr(q, h3a_adv, 0x11);
    g_assert_cmphex(rd(q, h3a_adv), ==, 0x01); /* AEW_MODE needs 0xDC00 */
    wr(q, h3a_adv, 0xdc000011);                 /* key and modes at once */
    g_assert_cmphex(rd(q, h3a_adv), ==, 0x11);
    wr(q, h3a_adv, 0x00000010);                 /* key kept: AF_MODE off */
    g_assert_cmphex(rd(q, h3a_adv), ==, 0x10);
    wr(q, h3a_adv, 0x56780001);                 /* wrong key: AEW_MODE kept */
    g_assert_cmphex(rd(q, h3a_adv), ==, 0x11);
    qtest_system_reset(q);
    g_assert_cmphex(rd(q, h3a_adv), ==, 0);
    wr(q, h3a_adv, 0x10);                       /* reset drops the key */
    g_assert_cmphex(rd(q, h3a_adv), ==, 0);
    wr(q, h3a_adv, 0x6e000010);                 /* 0xDC00 at [31:15] */
    g_assert_cmphex(rd(q, h3a_adv), ==, 0x10);
    wr(q, h3a_adv, 0x65000000);                 /* 0xCA00 at [31:15] */
    wr(q, h3a_adv, 0x00000000);                 /* AEW_MODE locked again */
    g_assert_cmphex(rd(q, h3a_adv), ==, 0x10);
    qtest_quit(q);
}

/*
 * Sheet 248 NSF4VCORE_HIST_CTRL.BANK: the RAWHIST window is the bank the
 * datapath does not have; BANK is shadowed (taken outside a frame, at the
 * frame end inside one); TRM 6.7.3.1.8.3: with HIST_EN the datapath's bank
 * is initialised at the frame start.  HIST_VAL is 22 bits.
 */
static void test_hist_bank(void)
{
    QTestState *q = viss_start();

    g_assert_cmphex(rd(q, HIST_CTRL), ==, 0x2000);
    wr(q, RAWHIST(0), 0xffffffff);
    g_assert_cmphex(rd(q, RAWHIST(0)), ==, 0x3fffff);  /* HIST_VAL 21:0 */
    wr(q, RAWHIST(0), 0x1234);
    wr(q, RAWHIST(127), 0x5678);

    /* idle: BANK swaps at once, both banks keep their words */
    wr(q, HIST_CTRL, 0x2020);
    g_assert_cmphex(rd(q, HIST_CTRL), ==, 0x2020);
    g_assert_cmphex(rd(q, RAWHIST(0)), ==, 0);
    g_assert_cmphex(rd(q, RAWHIST(127)), ==, 0);
    wr(q, RAWHIST(0), 0xabc);
    wr(q, HIST_CTRL, 0x2000);
    g_assert_cmphex(rd(q, RAWHIST(0)), ==, 0x1234);
    g_assert_cmphex(rd(q, RAWHIST(127)), ==, 0x5678);
    wr(q, HIST_CTRL, 0x2020);
    g_assert_cmphex(rd(q, RAWHIST(0)), ==, 0xabc);

    /* in a frame: taken at its end */
    frame_begin(q);
    wr(q, HIST_CTRL, 0x2000);
    g_assert_cmphex(rd(q, HIST_CTRL), ==, 0x2000);
    g_assert_cmphex(rd(q, RAWHIST(0)), ==, 0xabc);
    rd(q, RAWHIST(127));                    /* the read from HIST_0 ends */
    frame_end(q);
    g_assert_cmphex(rd(q, RAWHIST(0)), ==, 0x1234);
    rd(q, RAWHIST(127));

    /* a frame with HIST_EN initialises the datapath's bank, not the MMR's */
    wr(q, HIST_CTRL, 0x2001);
    frame_begin(q);
    frame_end(q);
    g_assert_cmphex(rd(q, RAWHIST(0)), ==, 0x1234);
    g_assert_cmphex(rd(q, NSF4V_INT_STAT), ==, 0);
    wr(q, HIST_CTRL, 0x2021);
    g_assert_cmphex(rd(q, RAWHIST(0)), ==, 0);         /* was 0xabc */
    wr(q, RAWHIST(5), 0x77);

    /* without HIST_EN the datapath's bank is kept */
    wr(q, HIST_CTRL, 0x2000);
    frame_begin(q);
    frame_end(q);
    wr(q, HIST_CTRL, 0x2020);
    g_assert_cmphex(rd(q, RAWHIST(5)), ==, 0x77);

    /* reset: bank 0 to the MMR side again, both banks 0 */
    qtest_system_reset(q);
    g_assert_cmphex(rd(q, HIST_CTRL), ==, 0x2000);
    g_assert_cmphex(rd(q, RAWHIST(0)), ==, 0);
    wr(q, HIST_CTRL, 0x2020);
    g_assert_cmphex(rd(q, RAWHIST(0)), ==, 0);
    g_assert_cmphex(rd(q, RAWHIST(5)), ==, 0);
    qtest_quit(q);
}

/*
 * TRM 6.7.3.5.3.3.3-4, sheet 248 GLBCE_CONTROL0/1: resets 0x8 and 0x6,
 * ONOFF and MB R/W, CCTL and the rest read-only 0, CONTROL1 8 bits.  TRM
 * 6.7.3.7.2 Table 6-156, sheet 248 FLEXEE EE_CFG_0 (WIDTH 12:0, HEIGHT
 * 28:16) and EE_ENABLE.YEE_ENABLE, FCP and FCP2: reset 0, fields R/W.
 * What they do to pixels is image processing (vision ruling): not modelled.
 */
static void test_glbce_ee_control(void)
{
    QTestState *q = viss_start();

    wr(q, VISS_CNTL, 1);                                /* GLBCE_EN */
    g_assert_cmphex(rd(q, GLBCE_CONTROL0), ==, 0x8);
    g_assert_cmphex(rd(q, GLBCE_CONTROL1), ==, 0x6);
    wr(q, GLBCE_CONTROL0, 0xffffffff);
    g_assert_cmphex(rd(q, GLBCE_CONTROL0), ==, 0x9);   /* MB, ONOFF */
    wr(q, GLBCE_CONTROL0, 0);
    g_assert_cmphex(rd(q, GLBCE_CONTROL0), ==, 0);
    wr(q, GLBCE_CONTROL1, 0xffffffff);
    g_assert_cmphex(rd(q, GLBCE_CONTROL1), ==, 0xff);

    for (int f = 0; f < 2; f++) {
        uint32_t b = f ? FCP2_EE : 0;

        g_assert_cmphex(rd(q, b + EE_CFG_0), ==, 0);
        g_assert_cmphex(rd(q, b + EE_ENABLE), ==, 0);
        wr(q, b + EE_CFG_0, 0xffffffff);
        g_assert_cmphex(rd(q, b + EE_CFG_0), ==, 0x1fff1fff);
        wr(q, b + EE_ENABLE, 0xffffffff);
        g_assert_cmphex(rd(q, b + EE_ENABLE), ==, 1);
    }
    g_assert_cmphex(rd(q, INTD_ST_L0(0)) & EV_EE_CFG_ERR, ==, 0);
    qtest_system_reset(q);
    g_assert_cmphex(rd(q, EE_ENABLE), ==, 0);
    g_assert_cmphex(rd(q, FCP2_EE + EE_CFG_0), ==, 0);
    wr(q, VISS_CNTL, 1);
    g_assert_cmphex(rd(q, GLBCE_CONTROL0), ==, 0x8);
    g_assert_cmphex(rd(q, GLBCE_CONTROL1), ==, 0x6);
    qtest_quit(q);
}

/*
 * Sheet 248 GLBCE_MODE.OST: one-shot mode turns GLBCE off after each frame
 * (CONTROL0.ONOFF cleared); continuous mode keeps it on.
 */
static void test_glbce_one_shot(void)
{
    QTestState *q = viss_start();

    wr(q, LSE_SRC_BUF_BA0, BIT(31));
    wr(q, LSE_DST_BA(0), BIT(31));
    wr(q, VISS_CNTL, 1);                                /* GLBCE_EN */
    g_assert_cmphex(rd(q, GLBCE_MODE), ==, 0);
    wr(q, GLBCE_MODE, 0xffffffff);
    g_assert_cmphex(rd(q, GLBCE_MODE), ==, 1);          /* OST only */
    wr(q, GLBCE_MODE, 0);

    /* continuous: ON stays on across a frame */
    wr(q, GLBCE_CONTROL0, 0x9);                         /* MB, ONOFF */
    frame_begin(q);
    frame_end(q);
    g_assert_cmphex(rd(q, GLBCE_INT_STAT), ==, 0xc);
    g_assert_cmphex(rd(q, GLBCE_CONTROL0), ==, 0x9);

    /* one shot: ON during the frame, off after it; OST and MB kept */
    wr(q, GLBCE_INT_STAT, 0xc);
    wr(q, GLBCE_MODE, 1);
    frame_begin(q);
    g_assert_cmphex(rd(q, GLBCE_CONTROL0), ==, 0x9);
    frame_end(q);
    g_assert_cmphex(rd(q, GLBCE_INT_STAT), ==, 0xc);
    g_assert_cmphex(rd(q, GLBCE_CONTROL0), ==, 0x8);
    g_assert_cmphex(rd(q, GLBCE_MODE), ==, 1);

    /* software turns it on again for the next one-shot frame */
    wr(q, GLBCE_CONTROL0, 0x9);
    g_assert_cmphex(rd(q, GLBCE_CONTROL0), ==, 0x9);
    qtest_quit(q);
}

/*
 * TRM 6.7.3.2.3.2 Table 6-137, sheet 248 RAWFE DBG_CTL / DBG_HWBP /
 * DBG_STAT1 / DBG_STAT2: the x,y position match event and halt, and the
 * LSE "no data in the frame" event.
 */
static void test_rawfe_xy(void)
{
    QTestState *q = viss_start();

    wr(q, LSE_SRC_FRAME, (32 << 16) | 64);              /* 64 x 32 */
    wr(q, LSE_SRC_BUF_BA0, BIT(31));
    wr(q, RAWFE_DBG_HWBP, (16 << 16) | 32);
    g_assert_cmphex(rd(q, RAWFE_DBG_HWBP), ==, (16 << 16) | 32);
    wr(q, RAWFE_DBG_CTL, 0x87);         /* DBG_EN, X_Y halt + event, SLV */

    /* inside the frame: event and halt; the frame holds at the pixel */
    frame_begin(q);
    g_assert_cmphex(rd(q, RAWFE_DBG_STAT1), ==, 0x6);   /* input: no SLV */
    g_assert_cmphex(rd(q, RAWFE_DBG_STAT2), ==, (16 << 16) | 32);
    qtest_clock_step(q, 400000);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 1);
    g_assert_cmphex(rd(q, INTD_ST_L0(0)) & EV_LSE_FR_DONE, ==, 0);
    wr(q, RAWFE_DBG_STAT1, 0x2);        /* W1TC the halt status: still held */
    qtest_clock_step(q, 400000);
    g_assert_cmphex(rd(q, PIPE_CTL(0)), ==, 1);
    g_assert_cmphex(rd(q, RAWFE_DBG_STAT1), ==, 0x4);
    wr(q, RAWFE_DBG_CTL, 0x85);         /* clear X_Y_EN_HALT: resume */
    frame_end(q);
    g_assert_cmphex(rd(q, INTD_ST_L0(0)) & EV_LSE_FR_DONE, ==,
                    EV_LSE_FR_DONE);
    g_assert_cmphex(rd(q, RAWFE_DBG_STAT2), ==, (31 << 16) | 63);
    wr(q, RAWFE_DBG_STAT1, 0x4);
    g_assert_cmphex(rd(q, RAWFE_DBG_STAT1), ==, 0);

    /* outside the frame (x == width): no event, no halt */
    wr(q, RAWFE_DBG_HWBP, (16 << 16) | 64);
    wr(q, RAWFE_DBG_CTL, 0x7);
    frame_begin(q);
    g_assert_cmphex(rd(q, RAWFE_DBG_STAT1), ==, 0);
    frame_end(q);

    /* DBG_EN clear: no event, no halt */
    wr(q, RAWFE_DBG_HWBP, 0);
    wr(q, RAWFE_DBG_CTL, 0x6);
    frame_begin(q);
    frame_end(q);
    g_assert_cmphex(rd(q, RAWFE_DBG_STAT1), ==, 0);

    /* no LSE input in the frame: LSE_SLV_STALL_EVENT */
    wr(q, LSE_SRC_BUF_BA0, 0);
    wr(q, RAWFE_DBG_CTL, 0x81);
    frame_begin(q);
    g_assert_cmphex(rd(q, RAWFE_DBG_STAT1), ==, BIT(7));
    frame_end(q);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-vpac-viss/constants", test_constants);
    qtest_add_func("/j784s4-vpac-viss/widths", test_widths_partial_write);
    qtest_add_func("/j784s4-vpac-viss/glbce-bypass", test_glbce_bypass);
    qtest_add_func("/j784s4-vpac-viss/cfg-errors", test_cfg_errors);
    qtest_add_func("/j784s4-vpac-viss/cfg-errors-all", test_cfg_errors_all);
    qtest_add_func("/j784s4-vpac-viss/frame", test_frame);
    qtest_add_func("/j784s4-vpac-viss/frame-gated", test_frame_gated);
    qtest_add_func("/j784s4-vpac-viss/histograms", test_histograms);
    qtest_add_func("/j784s4-vpac-viss/lse-yuv422", test_lse_yuv422);
    qtest_add_func("/j784s4-vpac-viss/defaults", test_defaults);
    qtest_add_func("/j784s4-vpac-viss/h3a-one-engine", test_h3a_one_engine);
    qtest_add_func("/j784s4-vpac-viss/h3a-overflow", test_h3a_overflow);
    qtest_add_func("/j784s4-vpac-viss/fcc-overflow", test_fcc_overflow);
    qtest_add_func("/j784s4-vpac-viss/h3a-advanced", test_h3a_advanced);
    qtest_add_func("/j784s4-vpac-viss/hist-bank", test_hist_bank);
    qtest_add_func("/j784s4-vpac-viss/glbce-ee-control", test_glbce_ee_control);
    qtest_add_func("/j784s4-vpac-viss/rawfe-xy", test_rawfe_xy);
    qtest_add_func("/j784s4-vpac-viss/glbce-one-shot", test_glbce_one_shot);
    return g_test_run();
}
