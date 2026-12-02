/*
 * qtest for the J784S4 CSI_TX_IF model (hw/misc/ti-j784s4-csi2tx.c).
 * Values: TI's workbook sheet 75 (CSI_TX_IF0); behaviour: TRM
 * SPRUJ52E 12.7.3 (sections named at each test).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"

#define GIC_PATH        "/machine/soc/gic"
#define TX(n)           (0x04400000ULL + (n) * 0x10000)
/* GIC SPI_IN 180/181 (TX0), 182/183 (TX1): GIC inputs SPI - 32 */
#define SPI_INT(n)      (148 + 2 * (n))
#define SPI_LEVEL(n)    (149 + 2 * (n))
#define ESM0_RAW(ev)    (0x00700400ULL + ((ev) / 32) * 0x20)

/* shim */
#define COLOR_CNTL      0x0004
#define COLOR_PARAM     0x0008
#define COLOR_START     0x000c
#define COLOR_LINE      0x0020
#define COLOR_FRAME     0x0024
#define CONTROL1        0x002c
/* CSI2TX v2 */
#define STATUS          0x4004
#define IRQ             0x4008
#define IRQ_MASK        0x400c
#define DPHY_IRQ        0x4010
#define TX_CONF         0x4020
#define DPHY_CFG        0x4028
#define CLK_WAKEUP      0x402c
#define ULPS_WAKEUP     0x4030
#define DPHY_CFG1       0x4034
#define DPHY_STATUS     0x4038
#define DT_CFG(n)       (0x4080 + 8 * (n))
#define DT_FORMAT(n)    (0x4084 + 8 * (n))
#define STREAM_IF_1     0x4104
#define DEBUG_CFG       0x4d00
#define DEBUG_LN        0x4d04
#define DEBUG_CLK       0x4d08
#define DEBUG_DATA      0x4d0c
#define DEBUG_PROT(n)   (0x4d10 + 4 * (n))
#define ASF_STATUS      0x4e00
#define ASF_RAW         0x4e04
#define ASF_MASK        0x4e08
#define ASF_TEST        0x4e0c
#define ASF_SELECT      0x4e10
#define ASF_SRAM_CORR   0x4e20
#define ASF_SRAM_UNCORR 0x4e24
#define ASF_SRAM_STATS  0x4e28
/* INTD */
#define INTD_EN_LVL     0x8100
#define INTD_EN_PLS     0x8104
#define INTD_ENCLR_LVL  0x8300
#define INTD_ST_LVL     0x8500
#define INTD_ST_PLS     0x8504
#define INTD_STCLR_LVL  0x8700
#define INTD_STCLR_PLS  0x8704
#define INTD_VEC_LVL    0x8a80
#define INTD_VEC_PLS    0x8a84

/* STATUS bits */
#define ST_SOFT_RESET   BIT(1)
#define ST_CFG          BIT(2)
#define ST_FRAME        BIT(4)
#define ST_HS           BIT(5)
#define ST_ULP          BIT(6)
/*
 * DEBUG_DATA_LN_FSM in ULPS: ULPS_ACTIVE, DATA_ULPS_ACTIVE, TX_ULPS_ESC,
 * TX_REQUEST_ESC, ULPS_REQ_SYNC, state 2 (DATA_LN_ULPS_ACTIVE)
 */
#define DL_IN_ULPS      (BIT(16) | BIT(15) | BIT(13) | BIT(12) | BIT(4) | 2)
/* IRQ bits of pixel interface 1 (the colour bar) */
#define FS1             BIT(8)
#define FE1             BIT(9)
#define LS1             BIT(10)
#define LE1             BIT(11)
#define DFE1            BIT(13)
#define BCM1            BIT(14)
#define LNE1            BIT(15)

/* Sheet 076 rows: offset, count, stride, reset (99 registers). */
static const struct { uint32_t off, cnt, stride, reset; } resets[] = {
    { 0x0000,  1, 0x0, 0x64781a00 },  /* TX_SHIM_VBUSP_MMR_CSI2TXIF_V2_CSITX_ID */
    { 0x0004,  1, 0x0, 0x00000000 },  /* TX_SHIM_VBUSP_MMR_CSI2TXIF_V2_COLOR_CNTL */
    { 0x0008,  1, 0x0, 0x00000000 },  /* X_SHIM_VBUSP_MMR_CSI2TXIF_V2_COLOR_PARAM */
    { 0x000c,  1, 0x0, 0x00000000 },  /* _VBUSP_MMR_CSI2TXIF_V2_COLOR_START_DELAY */
    { 0x0020,  1, 0x0, 0x00000000 },  /* M_VBUSP_MMR_CSI2TXIF_V2_COLOR_LINE_DELAY */
    { 0x0024,  1, 0x0, 0x00000000 },  /* _VBUSP_MMR_CSI2TXIF_V2_COLOR_FRAME_DELAY */
    { 0x002c,  1, 0x0, 0x00000300 },  /* TX_SHIM_VBUSP_MMR_CSI2TXIF_V2_CONTROL1 */
    { 0x0040, 16, 0x4, 0x00000000 },  /* X_SHIM_VBUSP_MMR_CSI2TXIF_V2_F2F_DELAY_j */
    { 0x0100,  1, 0x0, 0x0c200000 },  /* HIM_VBUSP_MMR_CSI2TXIF_V2_CNTL_DMACNTX_j */
    { 0x0104,  1, 0x0, 0x00000000 },  /* M_VBUSP_MMR_CSI2TXIF_V2_CNTL_L2L_DELAY_j */
    { 0x0108,  1, 0x0, 0x00000000 },  /* HIM_VBUSP_MMR_CSI2TXIF_V2_CNTL_BYTECNT_j */
    { 0x010c,  1, 0x0, 0x00000000 },  /* M_VBUSP_MMR_CSI2TXIF_V2_CNTL_L2F_DELAY_j */
    { 0x4000,  1, 0x0, 0x021a202c },  /* B_WRAP_VBUSP_APB_CSI2TX_V2_DEVICE_CONFIG */
    { 0x4004,  1, 0x0, 0x00000004 },  /* VBUS2APB_WRAP_VBUSP_APB_CSI2TX_V2_STATUS */
    { 0x4008,  1, 0x0, 0x00000000 },  /* VBUS2APB_WRAP_VBUSP_APB_CSI2TX_V2_IRQ */
    { 0x400c,  1, 0x0, 0x00000000 },  /* US2APB_WRAP_VBUSP_APB_CSI2TX_V2_IRQ_MASK */
    { 0x4010,  1, 0x0, 0x00000000 },  /* US2APB_WRAP_VBUSP_APB_CSI2TX_V2_DPHY_IRQ */
    { 0x4014,  1, 0x0, 0x00000000 },  /* B_WRAP_VBUSP_APB_CSI2TX_V2_DPHY_IRQ_MASK */
    { 0x4020,  1, 0x0, 0x00000004 },  /* BUS2APB_WRAP_VBUSP_APB_CSI2TX_V2_TX_CONF */
    { 0x4024,  1, 0x0, 0x00050005 },  /* WRAP_VBUSP_APB_CSI2TX_V2_WAIT_BURST_TIME */
    { 0x4028,  1, 0x0, 0x00000200 },  /* US2APB_WRAP_VBUSP_APB_CSI2TX_V2_DPHY_CFG */
    { 0x402c,  1, 0x0, 0x00004e20 },  /* WRAP_VBUSP_APB_CSI2TX_V2_DPHY_CLK_WAKEUP */
    { 0x4030,  1, 0x0, 0x00004e20 },  /* RAP_VBUSP_APB_CSI2TX_V2_DPHY_ULPS_WAKEUP */
    { 0x4034,  1, 0x0, 0x00000000 },  /* S2APB_WRAP_VBUSP_APB_CSI2TX_V2_DPHY_CFG1 */
    { 0x4038,  1, 0x0, 0x00001f1f },  /* APB_WRAP_VBUSP_APB_CSI2TX_V2_DPHY_STATUS */
    { 0x4040,  1, 0x0, 0x00010000 },  /* BUS2APB_WRAP_VBUSP_APB_CSI2TX_V2_VC0_CFG */
    { 0x4044,  1, 0x0, 0x00010000 },  /* BUS2APB_WRAP_VBUSP_APB_CSI2TX_V2_VC1_CFG */
    { 0x4048,  1, 0x0, 0x00010000 },  /* BUS2APB_WRAP_VBUSP_APB_CSI2TX_V2_VC2_CFG */
    { 0x404c,  1, 0x0, 0x00010000 },  /* BUS2APB_WRAP_VBUSP_APB_CSI2TX_V2_VC3_CFG */
    { 0x4050,  1, 0x0, 0x00010000 },  /* BUS2APB_WRAP_VBUSP_APB_CSI2TX_V2_VC4_CFG */
    { 0x4054,  1, 0x0, 0x00010000 },  /* BUS2APB_WRAP_VBUSP_APB_CSI2TX_V2_VC5_CFG */
    { 0x4058,  1, 0x0, 0x00010000 },  /* BUS2APB_WRAP_VBUSP_APB_CSI2TX_V2_VC6_CFG */
    { 0x405c,  1, 0x0, 0x00010000 },  /* BUS2APB_WRAP_VBUSP_APB_CSI2TX_V2_VC7_CFG */
    { 0x4060,  1, 0x0, 0x00010000 },  /* BUS2APB_WRAP_VBUSP_APB_CSI2TX_V2_VC8_CFG */
    { 0x4064,  1, 0x0, 0x00010000 },  /* BUS2APB_WRAP_VBUSP_APB_CSI2TX_V2_VC9_CFG */
    { 0x4068,  1, 0x0, 0x00010000 },  /* US2APB_WRAP_VBUSP_APB_CSI2TX_V2_VC10_CFG */
    { 0x406c,  1, 0x0, 0x00010000 },  /* US2APB_WRAP_VBUSP_APB_CSI2TX_V2_VC11_CFG */
    { 0x4070,  1, 0x0, 0x00010000 },  /* US2APB_WRAP_VBUSP_APB_CSI2TX_V2_VC12_CFG */
    { 0x4074,  1, 0x0, 0x00010000 },  /* US2APB_WRAP_VBUSP_APB_CSI2TX_V2_VC13_CFG */
    { 0x4078,  1, 0x0, 0x00010000 },  /* US2APB_WRAP_VBUSP_APB_CSI2TX_V2_VC14_CFG */
    { 0x407c,  1, 0x0, 0x00010000 },  /* US2APB_WRAP_VBUSP_APB_CSI2TX_V2_VC15_CFG */
    { 0x4080,  1, 0x0, 0x00000048 },  /* BUS2APB_WRAP_VBUSP_APB_CSI2TX_V2_DT0_CFG */
    { 0x4084,  1, 0x0, 0x00640001 },  /* 2APB_WRAP_VBUSP_APB_CSI2TX_V2_DT0_FORMAT */
    { 0x4088,  1, 0x0, 0x00000078 },  /* BUS2APB_WRAP_VBUSP_APB_CSI2TX_V2_DT1_CFG */
    { 0x408c,  1, 0x0, 0x00640000 },  /* 2APB_WRAP_VBUSP_APB_CSI2TX_V2_DT1_FORMAT */
    { 0x4090,  1, 0x0, 0x000000a8 },  /* BUS2APB_WRAP_VBUSP_APB_CSI2TX_V2_DT2_CFG */
    { 0x4094,  1, 0x0, 0x00640000 },  /* 2APB_WRAP_VBUSP_APB_CSI2TX_V2_DT2_FORMAT */
    { 0x4098,  1, 0x0, 0x00000090 },  /* BUS2APB_WRAP_VBUSP_APB_CSI2TX_V2_DT3_CFG */
    { 0x409c,  1, 0x0, 0x00640000 },  /* 2APB_WRAP_VBUSP_APB_CSI2TX_V2_DT3_FORMAT */
    { 0x40a0,  1, 0x0, 0x00000000 },  /* BUS2APB_WRAP_VBUSP_APB_CSI2TX_V2_DT4_CFG */
    { 0x40a4,  1, 0x0, 0x00640000 },  /* 2APB_WRAP_VBUSP_APB_CSI2TX_V2_DT4_FORMAT */
    { 0x40a8,  1, 0x0, 0x00000000 },  /* BUS2APB_WRAP_VBUSP_APB_CSI2TX_V2_DT5_CFG */
    { 0x40ac,  1, 0x0, 0x00640000 },  /* 2APB_WRAP_VBUSP_APB_CSI2TX_V2_DT5_FORMAT */
    { 0x40b0,  1, 0x0, 0x00000000 },  /* BUS2APB_WRAP_VBUSP_APB_CSI2TX_V2_DT6_CFG */
    { 0x40b4,  1, 0x0, 0x00640000 },  /* 2APB_WRAP_VBUSP_APB_CSI2TX_V2_DT6_FORMAT */
    { 0x40b8,  1, 0x0, 0x00000000 },  /* BUS2APB_WRAP_VBUSP_APB_CSI2TX_V2_DT7_CFG */
    { 0x40bc,  1, 0x0, 0x00640000 },  /* 2APB_WRAP_VBUSP_APB_CSI2TX_V2_DT7_FORMAT */
    { 0x4100,  1, 0x0, 0x00000000 },  /* WRAP_VBUSP_APB_CSI2TX_V2_STREAM_IF_0_CFG */
    { 0x4104,  1, 0x0, 0x00000000 },  /* WRAP_VBUSP_APB_CSI2TX_V2_STREAM_IF_1_CFG */
    { 0x4200,  1, 0x0, 0x00000000 },  /* 2APB_WRAP_VBUSP_APB_CSI2TX_V2_EPD_EN_SSP */
    { 0x4204,  1, 0x0, 0x00000000 },  /* 2APB_WRAP_VBUSP_APB_CSI2TX_V2_EPD_OP_SLP */
    { 0x4208,  1, 0x0, 0x00000010 },  /* AP_VBUSP_APB_CSI2TX_V2_EPD_CLKIDLEHS_MIN */
    { 0x4d00,  1, 0x0, 0x00000000 },  /* S2APB_WRAP_VBUSP_APB_CSI2TX_V2_DEBUG_CFG */
    { 0x4d04,  1, 0x0, 0x00000000 },  /* PB_WRAP_VBUSP_APB_CSI2TX_V2_DEBUG_LN_FSM */
    { 0x4d08,  1, 0x0, 0x00000000 },  /* RAP_VBUSP_APB_CSI2TX_V2_DEBUG_CLK_LN_FSM */
    { 0x4d0c,  1, 0x0, 0x00000000 },  /* AP_VBUSP_APB_CSI2TX_V2_DEBUG_DATA_LN_FSM */
    { 0x4d10,  1, 0x0, 0x00000000 },  /* WRAP_VBUSP_APB_CSI2TX_V2_DEBUG_PROT0_FSM */
    { 0x4d14,  1, 0x0, 0x00000000 },  /* WRAP_VBUSP_APB_CSI2TX_V2_DEBUG_PROT1_FSM */
    { 0x4d18,  1, 0x0, 0x00000000 },  /* WRAP_VBUSP_APB_CSI2TX_V2_DEBUG_PROT2_FSM */
    { 0x4d1c,  1, 0x0, 0x00000000 },  /* WRAP_VBUSP_APB_CSI2TX_V2_DEBUG_PROT3_FSM */
    { 0x4df8,  1, 0x0, 0x00000000 },  /* _VBUSP_APB_CSI2TX_V2_TEST_GENERIC_STATUS */
    { 0x4dfc,  1, 0x0, 0x00000000 },  /* AP_VBUSP_APB_CSI2TX_V2_TEST_GENERIC_CTRL */
    { 0x4e00,  1, 0x0, 0x00000000 },  /* _WRAP_VBUSP_APB_CSI2TX_V2_ASF_INT_STATUS */
    { 0x4e04,  1, 0x0, 0x00000000 },  /* P_VBUSP_APB_CSI2TX_V2_ASF_INT_RAW_STATUS */
    { 0x4e08,  1, 0x0, 0x0000007f },  /* PB_WRAP_VBUSP_APB_CSI2TX_V2_ASF_INT_MASK */
    { 0x4e0c,  1, 0x0, 0x00000000 },  /* PB_WRAP_VBUSP_APB_CSI2TX_V2_ASF_INT_TEST */
    { 0x4e10,  1, 0x0, 0x0000007f },  /* _APB_CSI2TX_V2_ASF_FATAL_NONFATAL_SELECT */
    { 0x4e20,  1, 0x0, 0x00000000 },  /* APB_CSI2TX_V2_ASF_SRAM_CORR_FAULT_STATUS */
    { 0x4e24,  1, 0x0, 0x00000000 },  /* B_CSI2TX_V2_ASF_SRAM_UNCORR_FAULT_STATUS */
    { 0x4e28,  1, 0x0, 0x00000000 },  /* VBUSP_APB_CSI2TX_V2_ASF_SRAM_FAULT_STATS */
    { 0x4e30,  1, 0x0, 0x00000000 },  /* AP_VBUSP_APB_CSI2TX_V2_ASF_TRANS_TO_CTRL */
    { 0x4e34,  1, 0x0, 0x0000001f },  /* SP_APB_CSI2TX_V2_ASF_TRANS_TO_FAULT_MASK */
    { 0x4e38,  1, 0x0, 0x00000000 },  /* _APB_CSI2TX_V2_ASF_TRANS_TO_FAULT_STATUS */
    { 0x4e40,  1, 0x0, 0x0001ffff },  /* SP_APB_CSI2TX_V2_ASF_PROTOCOL_FAULT_MASK */
    { 0x4e44,  1, 0x0, 0x00000000 },  /* _APB_CSI2TX_V2_ASF_PROTOCOL_FAULT_STATUS */
    { 0x4ffc,  1, 0x0, 0x50250300 },  /* APB_WRAP_VBUSP_APB_CSI2TX_V2_ID_PROD_VER */
    { 0x8000,  1, 0x0, 0x6690a200 },  /* CP_INTD_CFG_INTD_CFG_REVISION */
    { 0x8010,  1, 0x0, 0x00000000 },  /* CP_INTD_CFG_INTD_CFG_EOI_REG */
    { 0x8014,  1, 0x0, 0x00000000 },  /* CP_INTD_CFG_INTD_CFG_INTR_VECTOR_REG */
    { 0x8100,  1, 0x0, 0x00000000 },  /* CP_INTD_CFG_INTD_CFG_ENABLE_REG_LEVEL_0 */
    { 0x8104,  1, 0x0, 0x00000000 },  /* CP_INTD_CFG_INTD_CFG_ENABLE_REG_PULSE_0 */
    { 0x8300,  1, 0x0, 0x00000000 },  /* INTD_CFG_INTD_CFG_ENABLE_CLR_REG_LEVEL_0 */
    { 0x8304,  1, 0x0, 0x00000000 },  /* INTD_CFG_INTD_CFG_ENABLE_CLR_REG_PULSE_0 */
    { 0x8500,  1, 0x0, 0x00000000 },  /* CP_INTD_CFG_INTD_CFG_STATUS_REG_LEVEL_0 */
    { 0x8504,  1, 0x0, 0x00000000 },  /* CP_INTD_CFG_INTD_CFG_STATUS_REG_PULSE_0 */
    { 0x8700,  1, 0x0, 0x00000000 },  /* INTD_CFG_INTD_CFG_STATUS_CLR_REG_LEVEL_0 */
    { 0x8704,  1, 0x0, 0x00000000 },  /* INTD_CFG_INTD_CFG_STATUS_CLR_REG_PULSE_0 */
    { 0x8a80,  1, 0x0, 0x00000000 },  /* _INTD_CFG_INTD_CFG_INTR_VECTOR_REG_LEVEL */
    { 0x8a84,  1, 0x0, 0x00000000 },  /* _INTD_CFG_INTD_CFG_INTR_VECTOR_REG_PULSE */
};

static QTestState *start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_in(q, GIC_PATH);
    return q;
}

static uint32_t rd(QTestState *q, int n, uint32_t off)
{
    return qtest_readl(q, TX(n) + off);
}

static void wr(QTestState *q, int n, uint32_t off, uint32_t v)
{
    qtest_writel(q, TX(n) + off, v);
}

static bool esm(QTestState *q, int ev)
{
    return qtest_readl(q, ESM0_RAW(ev)) & BIT(ev % 32);
}

/* Every register of both instances reads its sheet reset value. */
static void test_reset(void)
{
    QTestState *q = start();

    for (int n = 0; n < 2; n++) {
        for (int i = 0; i < ARRAY_SIZE(resets); i++) {
            for (uint32_t j = 0; j < resets[i].cnt; j++) {
                uint32_t off = resets[i].off + j * resets[i].stride;

                g_assert_cmphex(rd(q, n, off), ==, resets[i].reset);
            }
        }
    }
    qtest_quit(q);
}

/* Access types of the sheet: R, R/W masks, R/W1TC, W, R/W1TS. */
static void test_access(void)
{
    QTestState *q = start();

    wr(q, 0, 0x0000, 0);                                 /* CSITX_ID R */
    g_assert_cmphex(rd(q, 0, 0x0000), ==, 0x64781a00);
    wr(q, 0, 0x4000, 0);                                 /* DEVICE_CONFIG */
    g_assert_cmphex(rd(q, 0, 0x4000), ==, 0x021a202c);
    wr(q, 0, 0x4ffc, 0);                                 /* ID_PROD_VER */
    g_assert_cmphex(rd(q, 0, 0x4ffc), ==, 0x50250300);
    wr(q, 0, 0x8000, 0);                                 /* INTD REVISION */
    g_assert_cmphex(rd(q, 0, 0x8000), ==, 0x6690a200);
    wr(q, 0, COLOR_CNTL, 0xfffffffe);
    g_assert_cmphex(rd(q, 0, COLOR_CNTL), ==, 0x000f0700);
    wr(q, 0, COLOR_PARAM, 0xffffffff);
    g_assert_cmphex(rd(q, 0, COLOR_PARAM), ==, 0x1fff1fff);
    wr(q, 0, CONTROL1, 0xfffffffe);                      /* idle bits R */
    g_assert_cmphex(rd(q, 0, CONTROL1), ==, 0x00010300);
    wr(q, 0, 0x0100, 0xffffffff);                        /* DMACNTX */
    g_assert_cmphex(rd(q, 0, 0x0100), ==, 0x0cb003ff);
    wr(q, 0, 0x007c, 0x12345678);                        /* F2F_DELAY_15 */
    g_assert_cmphex(rd(q, 0, 0x007c), ==, 0x12345678);
    wr(q, 0, 0x4024, 0xffffffff);                        /* WAIT_BURST */
    g_assert_cmphex(rd(q, 0, 0x4024), ==, 0x00ff00ff);
    wr(q, 0, 0x407c, 0xffffffff);                        /* VC15_CFG */
    g_assert_cmphex(rd(q, 0, 0x407c), ==, 0xffff0001);
    wr(q, 0, DT_CFG(7), 0xffffffff);
    g_assert_cmphex(rd(q, 0, DT_CFG(7)), ==, 0x3ff);
    wr(q, 0, DPHY_STATUS, 0);                            /* R */
    g_assert_cmphex(rd(q, 0, DPHY_STATUS), ==, 0x1f1f);
    wr(q, 0, ASF_TEST, 0);                               /* W reads 0 */
    g_assert_cmphex(rd(q, 0, ASF_TEST), ==, 0);
    wr(q, 0, 0x4e40, 0);                                 /* PROTOCOL MASK */
    g_assert_cmphex(rd(q, 0, 0x4e40), ==, 0);
    wr(q, 0, 0x4e30, 0xffffffff);                        /* TRANS_TO_CTRL */
    g_assert_cmphex(rd(q, 0, 0x4e30), ==, 0x8000ffff);
    wr(q, 1, COLOR_PARAM, 0x00050006);                   /* other instance */
    g_assert_cmphex(rd(q, 0, COLOR_PARAM), ==, 0x1fff1fff);
    g_assert_cmphex(rd(q, 1, COLOR_PARAM), ==, 0x00050006);
    qtest_quit(q);
}

/*
 * Configuration mode (TRM 12.7.3.5.1): the state after reset, left when
 * CONFIGURATION_REQUEST is cleared, entered again when it is set; soft
 * reset (12.7.3.4.2) shows in STATUS; the TX_CONF flags show in STATUS.
 */
static void test_config_mode(void)
{
    QTestState *q = start();

    g_assert_cmphex(rd(q, 0, TX_CONF), ==, 4);
    g_assert_cmphex(rd(q, 0, STATUS), ==, ST_CFG);
    wr(q, 0, TX_CONF, 0);
    g_assert_cmphex(rd(q, 0, STATUS), ==, 0);
    wr(q, 0, TX_CONF, BIT(1));                           /* SOFT_RESET */
    g_assert_cmphex(rd(q, 0, STATUS), ==, ST_SOFT_RESET);
    wr(q, 0, TX_CONF, BIT(4) | BIT(3) | BIT(0));         /* RXC, SCR, BYP */
    g_assert_cmphex(rd(q, 0, STATUS), ==, BIT(7) | BIT(3) | BIT(0));
    wr(q, 0, TX_CONF, BIT(2));
    g_assert_cmphex(rd(q, 0, STATUS), ==, ST_CFG);
    /* the other instance stays in configuration mode */
    wr(q, 0, TX_CONF, 0);
    g_assert_cmphex(rd(q, 1, STATUS), ==, ST_CFG);
    qtest_quit(q);
}

/*
 * Colour bar setup (TRM 12.7.3.5.13, 12.7.3.5.3): D-PHY out of reset with
 * the clock lane and data lane 0, pixel interface out of reset, 2 lines
 * of 4 pixels, 100-cycle lines (200 ns), DT0 matching (8 bytes, 2 lines).
 */
static void cb_setup(QTestState *q, int n, uint32_t frame_delay)
{
    wr(q, n, DPHY_CFG, BIT(12) | BIT(4) | BIT(0));
    wr(q, n, CONTROL1, 1);
    wr(q, n, COLOR_PARAM, (1 << 16) | 3);
    wr(q, n, COLOR_START, 50);                           /* 100 ns */
    wr(q, n, COLOR_LINE, 100);                           /* 200 ns */
    wr(q, n, COLOR_FRAME, frame_delay);
    wr(q, n, DT_FORMAT(0), (8 << 16) | 2);
    wr(q, n, IRQ_MASK, FS1 | FE1);
    wr(q, n, TX_CONF, BIT(31));                          /* run, IRQs on */
}

/* Frame start and end events and the state during a frame (12.7.3.5.11). */
static void test_colour_bar(void)
{
    QTestState *q = start();

    cb_setup(q, 0, 300);                                 /* gap 600 ns */
    wr(q, 0, DEBUG_CFG, 1);
    wr(q, 0, COLOR_CNTL, (5 << 16) | 1);                 /* VC 5, DT sel 0 */
    qtest_clock_step(q, 99);
    g_assert_cmphex(rd(q, 0, IRQ), ==, 0);
    g_assert_false(qtest_get_irq(q, SPI_INT(0)));
    g_assert_cmphex(rd(q, 0, DEBUG_LN), ==, BIT(9));     /* idle */
    qtest_clock_step(q, 1);                              /* FS at 100 ns */
    g_assert_cmphex(rd(q, 0, IRQ), ==, FS1 | LS1);
    g_assert_cmphex(rd(q, 0, STATUS), ==, ST_FRAME | ST_HS);
    g_assert_cmphex(rd(q, 0, CONTROL1), ==, 0x101);      /* stream 1 busy */
    g_assert_cmphex(rd(q, 0, DPHY_STATUS), ==, 0x1f0e);  /* clk, DL0 HS */
    g_assert_true(qtest_get_irq(q, SPI_INT(0)));
    g_assert_cmphex(rd(q, 0, DEBUG_LN), ==, BIT(5) | BIT(4));
    g_assert_cmphex(rd(q, 0, DEBUG_CLK), ==, BIT(9) | BIT(7) | BIT(4));
    g_assert_cmphex(rd(q, 0, DEBUG_PROT(1)), ==, BIT(11) | (1 << 15));
    g_assert_cmphex(rd(q, 0, DEBUG_PROT(0)), ==, BIT(7));
    wr(q, 0, IRQ, FS1);                                  /* W1C */
    g_assert_false(qtest_get_irq(q, SPI_INT(0)));
    qtest_clock_step(q, 400);                            /* 2 lines: FE */
    g_assert_cmphex(rd(q, 0, IRQ), ==, LS1 | LE1 | FE1);
    g_assert_cmphex(rd(q, 0, STATUS), ==, 0);
    g_assert_cmphex(rd(q, 0, CONTROL1), ==, 0x301);
    g_assert_cmphex(rd(q, 0, DPHY_STATUS), ==, 0x1f1f);
    g_assert_true(qtest_get_irq(q, SPI_INT(0)));
    wr(q, 0, IRQ, 0xffffffff);
    /* next FS: last line start (300 ns) + FRAME_DELAY 600 ns = 900 ns */
    qtest_clock_step(q, 399);
    g_assert_cmphex(rd(q, 0, IRQ), ==, 0);
    qtest_clock_step(q, 1);
    g_assert_cmphex(rd(q, 0, IRQ), ==, FS1 | LS1);
    /* disabling the generator ends the frame */
    wr(q, 0, COLOR_CNTL, 0);
    g_assert_cmphex(rd(q, 0, STATUS), ==, 0);
    qtest_clock_step(q, 10000);
    g_assert_cmphex(rd(q, 0, IRQ), ==, FS1 | LS1);
    qtest_quit(q);
}

/* DBG_EN low: "other DEBUG registers read 0" (sheet 076 DEBUG_CFG). */
static void test_debug_gate(void)
{
    QTestState *q = start();

    cb_setup(q, 0, 0);
    wr(q, 0, COLOR_CNTL, 1);
    qtest_clock_step(q, 100);
    g_assert_cmphex(rd(q, 0, STATUS) & ST_FRAME, ==, ST_FRAME);
    for (uint32_t off = DEBUG_LN; off <= DEBUG_PROT(3); off += 4) {
        g_assert_cmphex(rd(q, 0, off), ==, 0);
    }
    qtest_quit(q);
}

/* Line count and byte count checks against the selected DTn_FORMAT. */
static void test_frame_errors(void)
{
    QTestState *q = start();

    cb_setup(q, 0, 0);
    wr(q, 0, DT_CFG(3), BIT(0));                         /* LINE_COUNT_EN */
    wr(q, 0, DT_FORMAT(3), (8 << 16) | 2);
    wr(q, 0, COLOR_CNTL, (3 << 8) | 1);                  /* DT sel 3 */
    qtest_clock_step(q, 500);
    g_assert_cmphex(rd(q, 0, IRQ) & (BCM1 | LNE1), ==, 0);
    g_assert_cmphex(rd(q, 0, IRQ) & FE1, ==, FE1);
    wr(q, 0, IRQ, 0xffffffff);
    wr(q, 0, DT_FORMAT(3), 0x00640001);                  /* sheet reset */
    qtest_clock_step(q, 400);                            /* next frame */
    g_assert_cmphex(rd(q, 0, IRQ) & (BCM1 | LNE1), ==, BCM1 | LNE1);
    /* LINE_COUNT_EN off: no line number error */
    wr(q, 0, IRQ, 0xffffffff);
    wr(q, 0, DT_CFG(3), 0);
    qtest_clock_step(q, 400);
    g_assert_cmphex(rd(q, 0, IRQ) & (BCM1 | LNE1), ==, BCM1);
    qtest_quit(q);
}

/* A frame while the D-PHY is not ready: DATA_FLOW_ERR, no frame. */
static void test_data_flow_error(void)
{
    QTestState *q = start();

    cb_setup(q, 0, 0);
    wr(q, 0, DPHY_CFG, BIT(4) | BIT(0));                 /* still in reset */
    wr(q, 0, COLOR_CNTL, 1);
    qtest_clock_step(q, 100);
    g_assert_cmphex(rd(q, 0, IRQ), ==, DFE1);
    g_assert_cmphex(rd(q, 0, STATUS) & ST_FRAME, ==, 0);
    qtest_quit(q);
}

/* STREAM_IF_1 SLAVE_MODE suppresses the stream's FS/FE packets. */
static void test_slave_mode(void)
{
    QTestState *q = start();

    cb_setup(q, 0, 0);
    wr(q, 0, STREAM_IF_1, BIT(23));
    wr(q, 0, COLOR_CNTL, 1);
    qtest_clock_step(q, 500);
    g_assert_cmphex(rd(q, 0, IRQ), ==, LS1 | LE1);
    qtest_quit(q);
}

/*
 * A configuration request during a frame takes effect at its end
 * (12.7.3.5.1); no frames in configuration mode; leaving it restarts
 * from COLOR_START_DELAY.
 */
static void test_config_at_frame_end(void)
{
    QTestState *q = start();

    cb_setup(q, 0, 0);
    wr(q, 0, COLOR_CNTL, 1);
    qtest_clock_step(q, 100);
    wr(q, 0, TX_CONF, BIT(31) | BIT(2));
    g_assert_cmphex(rd(q, 0, STATUS), ==, ST_FRAME | ST_HS);
    qtest_clock_step(q, 400);
    g_assert_cmphex(rd(q, 0, STATUS), ==, ST_CFG);
    g_assert_cmphex(rd(q, 0, IRQ) & FE1, ==, FE1);
    wr(q, 0, IRQ, 0xffffffff);
    qtest_clock_step(q, 10000);
    g_assert_cmphex(rd(q, 0, IRQ), ==, 0);
    wr(q, 0, TX_CONF, BIT(31));
    qtest_clock_step(q, 99);
    g_assert_cmphex(rd(q, 0, IRQ), ==, 0);
    qtest_clock_step(q, 1);
    g_assert_cmphex(rd(q, 0, IRQ), ==, FS1 | LS1);
    /* soft reset drops the frame and holds the generator */
    wr(q, 0, TX_CONF, BIT(31) | BIT(1));
    g_assert_cmphex(rd(q, 0, STATUS), ==, ST_SOFT_RESET);
    wr(q, 0, IRQ, 0xffffffff);
    qtest_clock_step(q, 10000);
    g_assert_cmphex(rd(q, 0, IRQ), ==, 0);
    qtest_quit(q);
}

/* CSI_INTERRUPT gating: masks, IRQ_ENABLE, configuration mode. */
static void test_irq_gating(void)
{
    QTestState *q = start();

    cb_setup(q, 1, 0);                                   /* instance 1 */
    wr(q, 1, IRQ_MASK, 0);
    wr(q, 1, COLOR_CNTL, 1);
    qtest_clock_step(q, 100);
    g_assert_cmphex(rd(q, 1, IRQ), ==, FS1 | LS1);
    g_assert_false(qtest_get_irq(q, SPI_INT(1)));        /* masked */
    wr(q, 1, IRQ_MASK, LS1);
    g_assert_true(qtest_get_irq(q, SPI_INT(1)));
    g_assert_false(qtest_get_irq(q, SPI_INT(0)));
    wr(q, 1, TX_CONF, 0);                                /* IRQ_ENABLE 0 */
    g_assert_false(qtest_get_irq(q, SPI_INT(1)));
    wr(q, 1, TX_CONF, BIT(31));
    g_assert_true(qtest_get_irq(q, SPI_INT(1)));
    wr(q, 1, COLOR_CNTL, 0);
    wr(q, 1, TX_CONF, BIT(31) | BIT(2));                 /* config mode */
    g_assert_cmphex(rd(q, 1, STATUS), ==, ST_CFG);
    g_assert_false(qtest_get_irq(q, SPI_INT(1)));
    g_assert_cmphex(rd(q, 1, IRQ) & LS1, ==, LS1);       /* still latched */
    qtest_quit(q);
}

/*
 * Lane status (12.7.3.5.9) and ULPS (12.7.3.5.10): DPHY_MODE 00 in
 * non-continuous clock mode puts the enabled lanes in ULPS at once; the
 * exit takes the wakeup time (20000 escape clocks of 50 ns = 1 ms).
 */
static void test_ulps(void)
{
    QTestState *q = start();

    wr(q, 0, TX_CONF, 0);
    wr(q, 0, DPHY_CFG, BIT(12) | BIT(10) | 0x1f);        /* mode 00 */
    g_assert_cmphex(rd(q, 0, STATUS), ==, ST_ULP);
    g_assert_cmphex(rd(q, 0, DPHY_STATUS), ==, 0);
    wr(q, 0, DEBUG_CFG, 1);
    g_assert_cmphex(rd(q, 0, DEBUG_CLK), ==, BIT(13) | BIT(12) | BIT(5));
    /* ULPS_ACTIVE, DATA_ULPS_ACTIVE, TX_ULPS_ESC, TX_REQUEST_ESC, REQ_SYNC */
    g_assert_cmphex(rd(q, 0, DEBUG_DATA), ==, DL_IN_ULPS);
    wr(q, 0, DPHY_CFG, BIT(12) | BIT(10) | (2 << 8) | 0x1f);  /* LP stop */
    qtest_clock_step(q, 999999);
    g_assert_cmphex(rd(q, 0, DPHY_STATUS), ==, 0);
    qtest_clock_step(q, 1);
    g_assert_cmphex(rd(q, 0, DPHY_STATUS), ==, 0x1f1f);
    g_assert_cmphex(rd(q, 0, STATUS), ==, 0);
    /* IDLE, ULPS_ACTIVE_N 1, ULPS_WAKEUP_COUNT_DONE_DL */
    g_assert_cmphex(rd(q, 0, DEBUG_DATA), ==, (0xf << 6) | BIT(10));
    /* only enabled lanes: clock lane and DL2, shorter wakeup */
    wr(q, 0, CLK_WAKEUP, 10);
    wr(q, 0, ULPS_WAKEUP, 20);
    wr(q, 0, DPHY_CFG, BIT(12) | BIT(10) | BIT(4) | BIT(2));
    g_assert_cmphex(rd(q, 0, DPHY_STATUS), ==, 0x1f1f & ~0x1414);
    wr(q, 0, DPHY_CFG, BIT(12) | BIT(4) | BIT(2));       /* continuous */
    qtest_clock_step(q, 999);
    g_assert_cmphex(rd(q, 0, STATUS), ==, ST_ULP);
    qtest_clock_step(q, 1);
    g_assert_cmphex(rd(q, 0, STATUS), ==, 0);
    /* D-PHY in reset: no ULPS */
    wr(q, 0, DPHY_CFG, BIT(10) | 0x1f);
    g_assert_cmphex(rd(q, 0, DPHY_STATUS), ==, 0x1f1f);
    qtest_quit(q);
}

/* DPHY_CFG1 FORCE_STOP_MODE keeps a data lane in stop state. */
static void test_force_stop(void)
{
    QTestState *q = start();

    cb_setup(q, 0, 0);
    wr(q, 0, DPHY_CFG, BIT(12) | BIT(4) | 0x3);
    wr(q, 0, DPHY_CFG1, BIT(1));                         /* DL1 */
    wr(q, 0, COLOR_CNTL, 1);
    qtest_clock_step(q, 100);
    g_assert_cmphex(rd(q, 0, DPHY_STATUS), ==, 0x1f1f & ~(BIT(4) | BIT(0)));
    qtest_quit(q);
}

/*
 * ASF (sheet 076 ASF_INT_*, TRM Table 12-478): TEST sets the raw status,
 * STATUS is raw & ~MASK, a write to either clears both, SELECT picks
 * CSI_FATAL (ESM0 212 / 278) or CSI_NONFATAL (213 / 279).
 */
static void test_asf(void)
{
    QTestState *q = start();

    wr(q, 0, ASF_TEST, BIT(2));                          /* masked */
    g_assert_cmphex(rd(q, 0, ASF_RAW), ==, BIT(2));
    g_assert_cmphex(rd(q, 0, ASF_STATUS), ==, 0);
    g_assert_false(esm(q, 212));
    wr(q, 0, ASF_MASK, 0x7f & ~BIT(2));
    g_assert_cmphex(rd(q, 0, ASF_STATUS), ==, BIT(2));
    g_assert_true(esm(q, 212));
    g_assert_false(esm(q, 213));
    wr(q, 0, ASF_STATUS, BIT(2));                        /* clears both */
    g_assert_cmphex(rd(q, 0, ASF_RAW), ==, 0);
    g_assert_cmphex(rd(q, 0, ASF_STATUS), ==, 0);
    wr(q, 0, ASF_SELECT, 0);                             /* non-fatal */
    wr(q, 0, ASF_TEST, BIT(2));
    g_assert_true(esm(q, 213));
    wr(q, 0, ASF_RAW, BIT(2));
    g_assert_cmphex(rd(q, 0, ASF_STATUS), ==, 0);
    /* instance 1: ESM0 278 */
    wr(q, 1, ASF_MASK, 0);
    wr(q, 1, ASF_TEST, BIT(6));
    g_assert_cmphex(rd(q, 1, ASF_STATUS), ==, BIT(6));
    g_assert_true(esm(q, 278));
    g_assert_false(esm(q, 279));
    /* SRAM_FAULT_STATS: any write clears it (reads 0 here) */
    wr(q, 1, ASF_SRAM_STATS, 0);
    g_assert_cmphex(rd(q, 1, ASF_SRAM_STATS), ==, 0);
    qtest_quit(q);
}

/* INTD: set/clear views, vectors, CSI_LEVEL (SPI_IN 181 / 183). */
static void test_intd(void)
{
    QTestState *q = start();

    wr(q, 0, INTD_ST_LVL, BIT(1));                       /* W1TS */
    g_assert_cmphex(rd(q, 0, INTD_ST_LVL), ==, BIT(1));
    g_assert_cmphex(rd(q, 0, INTD_STCLR_LVL), ==, BIT(1));
    g_assert_cmphex(rd(q, 0, INTD_VEC_LVL), ==, 0);
    g_assert_false(qtest_get_irq(q, SPI_LEVEL(0)));
    wr(q, 0, INTD_EN_LVL, BIT(1) | BIT(0));
    g_assert_cmphex(rd(q, 0, INTD_ENCLR_LVL), ==, 3);
    g_assert_cmphex(rd(q, 0, INTD_VEC_LVL), ==, BIT(1));
    g_assert_true(qtest_get_irq(q, SPI_LEVEL(0)));
    g_assert_false(qtest_get_irq(q, SPI_INT(0)));
    wr(q, 0, INTD_ENCLR_LVL, BIT(1));                    /* W1TC */
    g_assert_cmphex(rd(q, 0, INTD_EN_LVL), ==, BIT(0));
    g_assert_false(qtest_get_irq(q, SPI_LEVEL(0)));
    wr(q, 0, INTD_STCLR_LVL, BIT(1));
    g_assert_cmphex(rd(q, 0, INTD_ST_LVL), ==, 0);
    /* pulse side, instance 1 */
    wr(q, 1, INTD_EN_PLS, BIT(0));
    wr(q, 1, INTD_ST_PLS, BIT(0));
    g_assert_cmphex(rd(q, 1, INTD_VEC_PLS), ==, BIT(0));
    g_assert_true(qtest_get_irq(q, SPI_LEVEL(1)));
    wr(q, 1, INTD_STCLR_PLS, BIT(0));
    g_assert_cmphex(rd(q, 1, INTD_VEC_PLS), ==, 0);
    g_assert_false(qtest_get_irq(q, SPI_LEVEL(1)));
    qtest_quit(q);
}

/*
 * ULPS exit per lane (TRM 12.7.3.5.7 Table 12-480 DATA_LN_ULPS_EXIT;
 * sheet 076 DPHY_CLK_WAKEUP, DPHY_ULPS_WAKEUP in 20 MHz escape clocks):
 * the data lanes leave ULPS after DPHY_ULPS_WAKEUP, the clock lane after
 * DPHY_CLK_WAKEUP, each on its own; the data lane FSM in
 * DEBUG_DATA_LN_FSM.
 */
static void test_ulps_wakeup(void)
{
    QTestState *q = start();

    wr(q, 0, TX_CONF, 0);
    wr(q, 0, DEBUG_CFG, 1);
    wr(q, 0, CLK_WAKEUP, 40);                            /* 2000 ns */
    wr(q, 0, ULPS_WAKEUP, 10);                           /* 500 ns */
    /* IDLE, ULPS_ACTIVE_N 1 (DPHY_STATUS reset value) */
    g_assert_cmphex(rd(q, 0, DEBUG_DATA), ==, 0xf << 6);
    wr(q, 0, DPHY_CFG, 0x141f);                          /* ULPS */
    g_assert_cmphex(rd(q, 0, DEBUG_DATA), ==, DL_IN_ULPS);
    g_assert_cmphex(rd(q, 0, DEBUG_CLK), ==, BIT(13) | BIT(12) | BIT(5));
    wr(q, 0, DPHY_CFG, 0x161f);                          /* exit */
    /* DATA_LN_ULPS_EXIT (3) with TX_ULPS_EXIT_ESC, request gone */
    g_assert_cmphex(rd(q, 0, DEBUG_DATA), ==,
                    BIT(16) | BIT(15) | BIT(14) | BIT(13) | BIT(12) | 3);
    g_assert_cmphex(rd(q, 0, DEBUG_CLK), ==, BIT(13) | BIT(12));
    qtest_clock_step(q, 499);
    g_assert_cmphex(rd(q, 0, DPHY_STATUS), ==, 0);
    g_assert_cmphex(rd(q, 0, STATUS), ==, ST_ULP);
    qtest_clock_step(q, 1);                              /* data lanes out */
    g_assert_cmphex(rd(q, 0, DPHY_STATUS), ==, 0x0f0f);
    g_assert_cmphex(rd(q, 0, STATUS), ==, ST_ULP);
    g_assert_cmphex(rd(q, 0, DEBUG_DATA), ==, (0xf << 6) | BIT(10));
    g_assert_cmphex(rd(q, 0, DEBUG_CLK), ==, BIT(13) | BIT(12));
    qtest_clock_step(q, 1499);
    g_assert_cmphex(rd(q, 0, DPHY_STATUS), ==, 0x0f0f);
    qtest_clock_step(q, 1);                              /* clock lane out */
    g_assert_cmphex(rd(q, 0, DPHY_STATUS), ==, 0x1f1f);
    g_assert_cmphex(rd(q, 0, STATUS), ==, 0);
    g_assert_cmphex(rd(q, 0, DEBUG_CLK), ==, BIT(6));    /* COUNT_DONE_CL */
    g_assert_cmphex(rd(q, 0, DEBUG_DATA), ==, (0xf << 6) | BIT(10));
    /* a new request clears the expired flags */
    wr(q, 0, DPHY_CFG, 0x141f);
    g_assert_cmphex(rd(q, 0, DEBUG_DATA), ==, DL_IN_ULPS);
    g_assert_cmphex(rd(q, 0, DEBUG_CLK), ==, BIT(13) | BIT(12) | BIT(5));
    /* clock lane first: CLK_WAKEUP 500 ns, ULPS_WAKEUP 2000 ns */
    wr(q, 0, CLK_WAKEUP, 10);
    wr(q, 0, ULPS_WAKEUP, 40);
    wr(q, 0, DPHY_CFG, 0x161f);
    qtest_clock_step(q, 500);
    g_assert_cmphex(rd(q, 0, DPHY_STATUS), ==, 0x1010);
    g_assert_cmphex(rd(q, 0, DEBUG_CLK), ==, BIT(12) | BIT(6));
    /* data lanes still waking, the clock lane no longer in ULPS */
    g_assert_cmphex(rd(q, 0, DEBUG_DATA), ==,
                    BIT(15) | BIT(14) | BIT(13) | BIT(12) | 3);
    qtest_clock_step(q, 1500);
    g_assert_cmphex(rd(q, 0, DPHY_STATUS), ==, 0x1f1f);
    g_assert_cmphex(rd(q, 0, STATUS), ==, 0);
    g_assert_cmphex(rd(q, 0, DEBUG_DATA), ==, (0xf << 6) | BIT(10));
    /* HS_MODE_REQ_SYNC while a frame is sent (only DL0 enabled) */
    cb_setup(q, 0, 0);
    wr(q, 0, COLOR_CNTL, 1);
    qtest_clock_step(q, 100);
    g_assert_cmphex(rd(q, 0, STATUS) & ST_FRAME, ==, ST_FRAME);
    g_assert_cmphex(rd(q, 0, DEBUG_DATA), ==,
                    (0xf << 6) | BIT(10) | BIT(5));
    qtest_quit(q);
}

/* ECC aggregators of CSI_TX_IFn (main, byte): base, endpoint VECTOR */
#define TX_ECC(n)       (0x02a38000ULL + (n) * 0x1000)
#define TX_ECC_BYTE(n)  (0x02a38400ULL + (n) * 0x1000)
#define EA_VECTOR       0x08
#define EP_CTRL         0x14
#define EP_ERR_CTRL1    0x18
#define EP_CTRL_BASE    0x187       /* ECC_CTRL reset: enable, check, RMW */
#define EP_FORCE_SEC    BIT(3)
#define EP_FORCE_DED    BIT(4)
#define EP_ONCE         BIT(6)

/* Force one error on RAM wrapper @ram of the aggregator at @b, row @row */
static void ecc_force(QTestState *q, uint64_t b, uint32_t ram, uint32_t row,
                      bool ded)
{
    qtest_writel(q, b + EA_VECTOR, ram);
    qtest_writel(q, b + EP_ERR_CTRL1, row);
    qtest_writel(q, b + EA_VECTOR, ram);
    qtest_writel(q, b + EP_CTRL, EP_CTRL_BASE | EP_ONCE |
                                 (ded ? EP_FORCE_DED : EP_FORCE_SEC));
}

/*
 * ASF SRAM faults (TRM Table 12-478: CORR_LEVEL / UNCORR_LEVEL, "Interrupt
 * on internal FIFO RAM", status ASF_SRAM_CORR/UNCORR_FAULT_STATUS, mask
 * ASF_INT_MASK): an error of a CSI_TX_IF RAM's ECC wrapper sets the raw
 * status, loads the fault instance (HW-VERIFY numbering: main aggregator
 * endpoint, byte aggregator 3 + endpoint) and row, and counts SEC in
 * ASF_SRAM_FAULT_STATS, which any write clears.
 */
static void test_asf_sram(void)
{
    QTestState *q = start();

    ecc_force(q, TX_ECC(0), 1, 5, false);
    g_assert_cmphex(rd(q, 0, ASF_RAW), ==, BIT(0));
    g_assert_cmphex(rd(q, 0, ASF_STATUS), ==, 0);        /* masked */
    g_assert_cmphex(rd(q, 0, ASF_SRAM_CORR), ==, 0x01000005);
    g_assert_cmphex(rd(q, 0, ASF_SRAM_UNCORR), ==, 0);
    g_assert_cmphex(rd(q, 0, ASF_SRAM_STATS), ==, 1);
    g_assert_false(esm(q, 212));
    wr(q, 0, ASF_MASK, 0x7f & ~BIT(0));
    g_assert_cmphex(rd(q, 0, ASF_STATUS), ==, BIT(0));
    g_assert_true(esm(q, 212));                          /* fatal */
    /* byte aggregator endpoint 1: instance 4 */
    ecc_force(q, TX_ECC_BYTE(0), 1, 0x23, false);
    g_assert_cmphex(rd(q, 0, ASF_SRAM_CORR), ==, 0x04000023);
    g_assert_cmphex(rd(q, 0, ASF_SRAM_STATS), ==, 2);
    /* DED on endpoint 2 row 7: the uncorrectable side, no count */
    ecc_force(q, TX_ECC(0), 2, 7, true);
    g_assert_cmphex(rd(q, 0, ASF_RAW), ==, BIT(1) | BIT(0));
    g_assert_cmphex(rd(q, 0, ASF_SRAM_UNCORR), ==, 0x02000007);
    g_assert_cmphex(rd(q, 0, ASF_SRAM_CORR), ==, 0x04000023);
    g_assert_cmphex(rd(q, 0, ASF_SRAM_STATS), ==, 2);
    /* byte aggregator endpoint 0 DED: instance 3 */
    ecc_force(q, TX_ECC_BYTE(0), 0, 0x11, true);
    g_assert_cmphex(rd(q, 0, ASF_SRAM_UNCORR), ==, 0x03000011);
    /* the fault status registers are R */
    wr(q, 0, ASF_SRAM_CORR, 0xffffffff);
    wr(q, 0, ASF_SRAM_UNCORR, 0);
    g_assert_cmphex(rd(q, 0, ASF_SRAM_CORR), ==, 0x04000023);
    g_assert_cmphex(rd(q, 0, ASF_SRAM_UNCORR), ==, 0x03000011);
    /* STATS: any write clears it */
    wr(q, 0, ASF_SRAM_STATS, 0);
    g_assert_cmphex(rd(q, 0, ASF_SRAM_STATS), ==, 0);
    /* raw/status W1TC */
    wr(q, 0, ASF_RAW, 3);
    g_assert_cmphex(rd(q, 0, ASF_RAW), ==, 0);
    g_assert_cmphex(rd(q, 0, ASF_STATUS), ==, 0);
    /* instance 1's aggregators feed instance 1 only */
    ecc_force(q, TX_ECC(1), 2, 2, false);
    g_assert_cmphex(rd(q, 1, ASF_SRAM_CORR), ==, 0x02000002);
    g_assert_cmphex(rd(q, 1, ASF_RAW), ==, BIT(0));
    g_assert_cmphex(rd(q, 1, ASF_SRAM_STATS), ==, 1);
    g_assert_cmphex(rd(q, 0, ASF_RAW), ==, 0);
    g_assert_cmphex(rd(q, 0, ASF_SRAM_STATS), ==, 0);
    qtest_quit(q);
}

/*
 * Registers with no function behind them in the model (no wire, no PSI-L
 * stream 0 source, no D-PHY error or SRAM fault source): TI's reset value
 * and access (sheet 076) on both instances.  {offset, reset, value read
 * after writing all ones from reset}.
 */
static const struct {
    uint32_t off, reset, ones;
} tx_stored[] = {
    { 0x0040, 0x00000000, 0xffffffff },  /* F2F_DELAY_0 */
    { 0x007c, 0x00000000, 0xffffffff },  /* F2F_DELAY_15 */
    { 0x0100, 0x0c200000, 0x0cb003ff },  /* CNTL_DMACNTX_j */
    { 0x0104, 0x00000000, 0xffffffff },  /* CNTL_L2L_DELAY_j */
    { 0x0108, 0x00000000, 0x0000ffff },  /* CNTL_BYTECNT_j */
    { 0x010c, 0x00000000, 0xffffffff },  /* CNTL_L2F_DELAY_j */
    { 0x4010, 0x00000000, 0x00000000 },  /* DPHY_IRQ, W1TC */
    { 0x4014, 0x00000000, 0x0000fff0 },  /* DPHY_IRQ_MASK */
    { 0x4024, 0x00050005, 0x00ff00ff },  /* WAIT_BURST_TIME */
    { 0x4100, 0x00000000, 0x00000fff },  /* STREAM_IF_0_CFG */
    { 0x4200, 0x00000000, 0x0000ffff },  /* EPD_EN_SSP */
    { 0x4204, 0x00000000, 0x0000ffff },  /* EPD_OP_SLP */
    { 0x4208, 0x00000010, 0x0000ffff },  /* EPD_CLKIDLEHS_MIN */
    { 0x4df8, 0x00000000, 0x00000000 },  /* TEST_GENERIC_STATUS, R */
    { 0x4dfc, 0x00000000, 0x0000ffff },  /* TEST_GENERIC_CTRL */
    { 0x4e20, 0x00000000, 0x00000000 },  /* ASF_SRAM_CORR_FAULT_STATUS */
    { 0x4e24, 0x00000000, 0x00000000 },  /* ASF_SRAM_UNCORR_FAULT_STATUS */
    { 0x4e28, 0x00000000, 0x00000000 },  /* ASF_SRAM_FAULT_STATS */
    { 0x4e30, 0x00000000, 0x8000ffff },  /* ASF_TRANS_TO_CTRL */
    { 0x4e34, 0x0000001f, 0x0000001f },  /* ASF_TRANS_TO_FAULT_MASK */
    { 0x4e38, 0x00000000, 0x00000000 },  /* ASF_TRANS_TO_FAULT_STATUS */
    { 0x4e40, 0x0001ffff, 0x0001ffff },  /* ASF_PROTOCOL_FAULT_MASK */
    { 0x4e44, 0x00000000, 0x00000000 },  /* ASF_PROTOCOL_FAULT_STATUS */
    { 0x8010, 0x00000000, 0x000000ff },  /* INTD EOI_REG */
};

static void test_stored(void)
{
    QTestState *q = start();

    for (int n = 0; n < 2; n++) {
        for (size_t i = 0; i < ARRAY_SIZE(tx_stored); i++) {
            uint32_t off = tx_stored[i].off;

            g_assert_cmphex(rd(q, n, off), ==, tx_stored[i].reset);
            wr(q, n, off, 0xffffffff);
            g_assert_cmphex(rd(q, n, off), ==, tx_stored[i].ones);
            wr(q, n, off, 0);
            g_assert_cmphex(rd(q, n, off), ==, 0);
        }
        /* VCn_CFG, n 0-15: reset 10000h, R/W 31:16 and 0 */
        for (int vc = 0; vc < 16; vc++) {
            uint32_t off = 0x4040 + 4 * vc;

            g_assert_cmphex(rd(q, n, off), ==, 0x00010000);
            wr(q, n, off, 0xffffffff);
            g_assert_cmphex(rd(q, n, off), ==, 0xffff0001);
            wr(q, n, off, 0x00010000);
        }
        /* the D-PHY error status raises nothing while it reads 0 */
        wr(q, n, 0x4014, 0xfff0);
        g_assert_false(qtest_get_irq(q, SPI_INT(n)));
        wr(q, n, 0x4014, 0);
    }
    qtest_quit(q);
}

/*
 * INTD INTR_VECTOR_REG: the input number of the lowest pending enabled
 * source over the level and pulse sets (the model's reading, HW-VERIFY in
 * hw/misc/ti-j784s4-csi2tx.c), 0 with none; EOI_REG only stores.
 */
static void test_intr_vector(void)
{
    QTestState *q = start();

    g_assert_cmphex(rd(q, 0, 0x8014), ==, 0);
    wr(q, 0, INTD_EN_LVL, BIT(1));
    wr(q, 0, INTD_ST_LVL, BIT(1));
    g_assert_cmphex(rd(q, 0, 0x8014), ==, 1);
    wr(q, 0, INTD_EN_PLS, BIT(0));
    wr(q, 0, INTD_ST_PLS, BIT(0));
    g_assert_cmphex(rd(q, 0, 0x8014), ==, 0);
    wr(q, 0, INTD_STCLR_PLS, BIT(0));
    g_assert_cmphex(rd(q, 0, 0x8014), ==, 1);
    wr(q, 0, 0x8014, 0xffffffff);                         /* R */
    g_assert_cmphex(rd(q, 0, 0x8014), ==, 1);
    wr(q, 0, 0x8010, 1);                                  /* EOI */
    g_assert_cmphex(rd(q, 0, 0x8010), ==, 1);
    g_assert_cmphex(rd(q, 0, INTD_ST_LVL), ==, BIT(1));
    g_assert_true(qtest_get_irq(q, SPI_LEVEL(0)));
    wr(q, 0, INTD_STCLR_LVL, BIT(1));
    g_assert_cmphex(rd(q, 0, 0x8014), ==, 0);
    g_assert_false(qtest_get_irq(q, SPI_LEVEL(0)));
    qtest_quit(q);
}

/*
 * The router and R5 copies of CSI_INTERRUPT / CSI_LEVEL (TRM SPRUJ52E
 * 5.5.6.2, TRM 5.5 S55A-27; appendix
 * 002-interrupts-outputs.csv): IF0 to MAIN2MCU_LVL_INTRTR0 IN 250 / 251,
 * IF1 to IN 248 / 249; both to every MAIN R5F core's VIM, IF0 at 72 / 73,
 * IF1 at 74 / 75. The GIC copies are irq-gating / intd above, the
 * FATAL / NONFATAL ESM0 copies asf, the RAM / ECC levels
 * /j784s4-periph-ecc.
 */
static void route_raise(QTestState *q, int n, bool level)
{
    if (level) {
        wr(q, n, INTD_EN_LVL, BIT(1));
        wr(q, n, INTD_ST_LVL, BIT(1));                   /* W1TS */
    } else {
        cb_setup(q, n, 0);
        wr(q, n, COLOR_CNTL, 1);
        qtest_clock_step(q, 100);                        /* FS1 latched */
    }
}

static void route_lower(QTestState *q, int n, bool level)
{
    if (level) {
        wr(q, n, INTD_STCLR_LVL, BIT(1));
    } else {
        wr(q, n, COLOR_CNTL, 0);
        wr(q, n, IRQ_MASK, 0);
        wr(q, n, IRQ, 0xffffffff);                       /* W1C */
    }
}

static void test_irq_routes(void)
{
    static const int rtr[2][2] = { { 250, 251 }, { 248, 249 } };
    static const char *const vim[] = {
        "/machine/soc/main-r5f0-0-vim", "/machine/soc/main-r5f2-1-vim",
    };

    for (int n = 0; n < 2; n++) {
        for (int l = 0; l < 2; l++) {
            int in = rtr[n][l], other = rtr[n][!l];
            QTestState *q = qtest_init("-machine j784s4-evm");

            qtest_irq_intercept_in(q, "/machine/soc/main2mcu-lvl-intr");
            g_assert_false(qtest_get_irq(q, in));
            route_raise(q, n, l);
            g_assert_true(qtest_get_irq(q, in));
            g_assert_false(qtest_get_irq(q, other));
            g_assert_false(qtest_get_irq(q, rtr[!n][0]));
            g_assert_false(qtest_get_irq(q, rtr[!n][1]));
            route_lower(q, n, l);
            g_assert_false(qtest_get_irq(q, in));
            qtest_quit(q);

            for (int c = 0; c < ARRAY_SIZE(vim); c++) {
                int v = 72 + 2 * n + l;

                q = qtest_init("-machine j784s4-evm,r5f=all");
                qtest_irq_intercept_in(q, vim[c]);
                g_assert_false(qtest_get_irq(q, v));
                route_raise(q, n, l);
                g_assert_true(qtest_get_irq(q, v));
                for (int o = 72; o < 76; o++) {
                    if (o != v) {
                        g_assert_false(qtest_get_irq(q, o));
                    }
                }
                route_lower(q, n, l);
                g_assert_false(qtest_get_irq(q, v));
                qtest_quit(q);
            }
        }
    }
}

/* MAIN PSC0 (sheet 221; TRM 5.2.2 Table 5-11) */
#define PSC0            0x00400000ULL
#define PSC_PTCMD       0x120
#define PSC_PTCMD_H     0x124
#define PSC_PDCTL(d)    (0x300 + 4 * (d))
#define PSC_MDSTAT(m)   (0x800 + 4 * (m))
#define PSC_MDCTL(m)    (0xa00 + 4 * (m))
#define ST_SWRSTDISABLE 0
#define ST_SYNCRESET    1
#define ST_DISABLE      2
#define ST_ENABLE       3

/* PD @pd on, LPSC @lpsc to @next, GO; MDSTAT.STATE must follow */
static void psc_set(QTestState *q, int pd, int lpsc, uint32_t next)
{
    uint32_t v = qtest_readl(q, PSC0 + PSC_MDCTL(lpsc));

    qtest_writel(q, PSC0 + PSC_PDCTL(pd),
                 qtest_readl(q, PSC0 + PSC_PDCTL(pd)) | 1);
    qtest_writel(q, PSC0 + PSC_MDCTL(lpsc), (v & ~0x1fu) | next);
    qtest_writel(q, PSC0 + (pd < 32 ? PSC_PTCMD : PSC_PTCMD_H),
                 1u << (pd % 32));
    g_assert_cmphex(qtest_readl(q, PSC0 + PSC_MDSTAT(lpsc)) & 0x1f, ==,
                    next);
}

/*
 * Hardware reset (TRM 12.7.3.4.2: the device LPSC provides CSI_TX_IF's
 * asynchronous hardware reset; 12.7.3.5.14: recovery is a PSC reset of
 * the whole CSI_TX_IF; TRM 5.2.2 Table 5-11: LPSC_CSITX_0 56 in PD_DSS 2,
 * LPSC_CSITX_1 116 in PD_DSI_1 36). SwRstDisable and SyncReset end a
 * running colour bar stream and return every register to sheet 076's
 * value (configuration mode, CSI_INTERRUPT low, no further frame);
 * Disable keeps the state; the other instance is untouched.
 */
static void test_lpsc_reset(void)
{
    static const struct {
        int pd, lpsc;
    } lp[2] = { { 2, 56 }, { 36, 116 } };

    for (int n = 0; n < 2; n++) {
        for (uint32_t st = ST_SWRSTDISABLE; st <= ST_DISABLE; st++) {
            QTestState *q = start();
            bool reset = st != ST_DISABLE;

            g_test_message("CSI_TX_IF%d, LPSC %d through state %u", n,
                           lp[n].lpsc, st);
            psc_set(q, lp[0].pd, lp[0].lpsc, ST_ENABLE);
            psc_set(q, lp[1].pd, lp[1].lpsc, ST_ENABLE);
            cb_setup(q, n, 0);
            wr(q, n, COLOR_CNTL, 1);
            wr(q, 1 - n, COLOR_PARAM, 0x00050006);
            qtest_clock_step(q, 100);
            g_assert_cmphex(rd(q, n, IRQ), ==, FS1 | LS1);
            g_assert_cmphex(rd(q, n, STATUS), ==, ST_FRAME | ST_HS);
            g_assert_true(qtest_get_irq(q, SPI_INT(n)));

            psc_set(q, lp[n].pd, lp[n].lpsc, st);
            psc_set(q, lp[n].pd, lp[n].lpsc, ST_ENABLE);

            if (reset) {
                for (int i = 0; i < ARRAY_SIZE(resets); i++) {
                    for (uint32_t j = 0; j < resets[i].cnt; j++) {
                        uint32_t off = resets[i].off + j * resets[i].stride;

                        g_assert_cmphex(rd(q, n, off), ==, resets[i].reset);
                    }
                }
                g_assert_false(qtest_get_irq(q, SPI_INT(n)));
                qtest_clock_step(q, 10000);
                g_assert_cmphex(rd(q, n, IRQ), ==, 0);
                g_assert_cmphex(rd(q, n, STATUS), ==, ST_CFG);
            } else {
                g_assert_cmphex(rd(q, n, COLOR_PARAM), ==, (1 << 16) | 3);
                g_assert_cmphex(rd(q, n, IRQ) & (FS1 | LS1), ==, FS1 | LS1);
                g_assert_true(qtest_get_irq(q, SPI_INT(n)));
            }
            g_assert_cmphex(rd(q, 1 - n, COLOR_PARAM), ==, 0x00050006);
            g_assert_cmphex(rd(q, 1 - n, TX_CONF), ==, 4);
            qtest_quit(q);
        }
    }
}

/*
 * The other copies of the two interrupt lines (TRM 5.5.6.2; appendix
 * J784S4_Appendix_Public_20250628 sheet 1, csi-tx-if0/1): CSI_INTERRUPT
 * and CSI_LEVEL also reach MAIN2MCU_LVL_INTRTR0 IN 250/251 (TX0) and
 * 248/249 (TX1), and the R5FSS0-2 CORE0/1 VIMs' INTR_IN 72/73 (TX0) and
 * 74/75 (TX1); seen here on R5FSS0 core 0 and on router output 5.
 * CSI_INTERRUPT comes from a colour-bar line start (LS1 unmasked),
 * CSI_LEVEL from INTD level input 1 set and enabled.
 */
#define LVL_ROUTER      0x00a10000ULL   /* MAIN2MCU_LVL_INTRTR0 */
#define VIM_PATH        "/machine/soc/main-r5f0-0-vim"

static void tx_line(QTestState *q, int n, int lvl, bool on)
{
    if (lvl) {
        wr(q, n, INTD_EN_LVL, BIT(1));
        wr(q, n, on ? INTD_ST_LVL : INTD_STCLR_LVL, BIT(1));
    } else if (on) {
        cb_setup(q, n, 0);
        wr(q, n, IRQ_MASK, 0);
        wr(q, n, COLOR_CNTL, 1);
        qtest_clock_step(q, 100);
        g_assert_cmphex(rd(q, n, IRQ) & LS1, ==, LS1);
        wr(q, n, IRQ_MASK, LS1);
    } else {
        wr(q, n, IRQ_MASK, 0);
    }
}

static void test_line_routes(void)
{
    static const int rtr[2][2] = { { 250, 251 }, { 248, 249 } };
    static const int vim[2][2] = { { 72, 73 }, { 74, 75 } };
    QTestState *q = qtest_init("-machine j784s4-evm,r5f=all");

    qtest_irq_intercept_in(q, VIM_PATH);
    for (int n = 0; n < 2; n++) {
        for (int l = 0; l < 2; l++) {
            g_assert_false(qtest_get_irq(q, vim[n][l]));
            tx_line(q, n, l, true);
            g_assert_true(qtest_get_irq(q, vim[n][l]));
            g_assert_false(qtest_get_irq(q, vim[n][!l]));
            g_assert_false(qtest_get_irq(q, vim[!n][l]));
            tx_line(q, n, l, false);
            g_assert_false(qtest_get_irq(q, vim[n][l]));
        }
    }
    qtest_quit(q);

    q = qtest_init("-machine j784s4-evm");
    qtest_irq_intercept_out(q, "/machine/soc/main2mcu-lvl-intr");
    for (int n = 0; n < 2; n++) {
        for (int l = 0; l < 2; l++) {
            qtest_writel(q, LVL_ROUTER + 0x4 + 4 * 5, BIT(16) | rtr[n][l]);
            g_assert_false(qtest_get_irq(q, 5));
            tx_line(q, n, l, true);
            g_assert_true(qtest_get_irq(q, 5));
            tx_line(q, n, l, false);
            g_assert_false(qtest_get_irq(q, 5));
        }
    }
    qtest_quit(q);
}

/*
 * The CSI_RX_IF to CSI_TX_IF loopback (TRM 5.5.6.3, 12.7.1.3.1,
 * 12.7.3.4.1, 12.7.3.4.4 Table 12-478; CTRL_MMR0 CSI_RX_LOOPBACK
 * 0x001043F0, reset 8h: CSI_TX_IF0 takes CSI-RX 0, CSI_TX_IF1 CSI-RX 2):
 * a frame of CSI_RX_IFn's Stream1 goes to stream 0 of each CSI_TX_IF
 * whose LB_SEL is n.  With CONTROL1 STRM_SEL 0 (DMA) it is the INTD's
 * unselected-stream error (STATUS bit 1, CSI_LEVEL); with STRM_SEL 1 and
 * TX_CONF RX_COMPATIBILITY_MODE it is sent: stream 0 frame start/end and
 * line events, CSI_INTERRUPT through IRQ_MASK; a D-PHY not ready is
 * DATA_FLOW_ERR; without compatibility mode nothing is sent.
 */
#define CTRL_LB         0x001043f0ULL
#define RXB(n)          (0x04500000ULL + (n) * 0x10000)
#define RX_PHY(n)       (0x04580000ULL + (n) * 0x10000)
#define FS0             BIT(0)
#define FE0             BIT(1)
#define LS0             BIT(2)
#define LE0             BIT(3)
#define DFE0            BIT(5)
#define STRM_SEL        BIT(16)
#define RX_COMP         BIT(4)
#define INTD_RETRANS    BIT(0)
#define INTD_STRM_SEL   BIT(1)

/*
 * CSI_RX_IFn's link up as TI's Linux brings it up (j784s4-csi2-test
 * phy_on(): DPHY_RX CMN_DIG_TBIT2, LANE_RSTB_CMN; STATIC_CFG lanes) and
 * its Stream1 started with DATA_CFG at reset (every VC and data type).
 */
static void lb_rx_on(QTestState *q, int n)
{
    qtest_writel(q, RX_PHY(n) + 0x20, BIT(0) | BIT(10) | (0x14 << 1));
    qtest_writel(q, RX_PHY(n) + 0x1000, BIT(23));
    qtest_writel(q, RXB(n) + 0x4040, BIT(16) | BIT(4) | BIT(12) | BIT(0));
    qtest_writel(q, RXB(n) + 0x4200, 1);                /* STREAM1 START */
}

/* Run to CSI_RX_IFn's next frame (INFO_IRQS SP_RCVD, 30 frames/s). */
static void lb_rx_frame(QTestState *q, int n)
{
    int ms;

    qtest_writel(q, RXB(n) + 0x4020, 0x7fff);
    for (ms = 0; ms < 50 && !(qtest_readl(q, RXB(n) + 0x4020) & 1); ms++) {
        qtest_clock_step(q, 1000 * 1000);
    }
    g_assert_cmpint(ms, <, 50);
}

/* CSI_TX_IFn running, D-PHY ready, stream 0 on @control1's path. */
static void lb_tx_on(QTestState *q, int n, uint32_t control1)
{
    wr(q, n, DPHY_CFG, BIT(12) | BIT(4) | BIT(0));
    wr(q, n, CONTROL1, control1);
    wr(q, n, IRQ_MASK, FS0 | FE0);
    wr(q, n, INTD_EN_LVL, INTD_RETRANS | INTD_STRM_SEL);
    wr(q, n, TX_CONF, BIT(31) | RX_COMP);               /* run, IRQs on */
}

static void lb_clear(QTestState *q)
{
    for (int n = 0; n < 2; n++) {
        wr(q, n, IRQ, 0xffffffff);
        wr(q, n, INTD_STCLR_LVL, 3);
        wr(q, n, INTD_STCLR_PLS, 3);
    }
}

static void test_loopback(void)
{
    QTestState *q = start();

    g_assert_cmphex(qtest_readl(q, CTRL_LB), ==, 0x8);
    /* TRM 5.1.2.3: CTRL_MMR0 partition 1 unlocked, KICK0 then KICK1 */
    qtest_writel(q, 0x00105008ULL, 0x68ef3490);
    qtest_writel(q, 0x0010500cULL, 0xd172bc5a);
    lb_tx_on(q, 0, 1);                                  /* DMA selected */
    lb_tx_on(q, 1, STRM_SEL | 1);
    lb_rx_on(q, 0);
    lb_rx_frame(q, 0);
    /* CSI-RX 0 -> CSI_TX_IF0, not selected: unselected-stream error */
    g_assert_cmphex(rd(q, 0, INTD_ST_LVL), ==, INTD_STRM_SEL);
    g_assert_cmphex(rd(q, 0, INTD_ST_PLS), ==, INTD_STRM_SEL);
    g_assert_cmphex(rd(q, 0, IRQ), ==, 0);
    g_assert_true(qtest_get_irq(q, SPI_LEVEL(0)));
    g_assert_false(qtest_get_irq(q, SPI_INT(0)));
    /* CSI_TX_IF1 takes CSI-RX 2: nothing */
    g_assert_cmphex(rd(q, 1, IRQ), ==, 0);
    g_assert_cmphex(rd(q, 1, INTD_ST_LVL), ==, 0);
    lb_clear(q);
    g_assert_false(qtest_get_irq(q, SPI_LEVEL(0)));

    /* retransmit selected: the frame on stream 0 */
    wr(q, 0, CONTROL1, STRM_SEL | 1);
    g_assert_cmphex(rd(q, 0, CONTROL1), ==, STRM_SEL | 0x301);
    lb_rx_frame(q, 0);
    g_assert_cmphex(rd(q, 0, IRQ), ==, FS0 | FE0 | LS0 | LE0);
    g_assert_cmphex(rd(q, 0, INTD_ST_LVL), ==, 0);
    g_assert_true(qtest_get_irq(q, SPI_INT(0)));
    g_assert_cmphex(rd(q, 1, IRQ), ==, 0);
    lb_clear(q);
    g_assert_false(qtest_get_irq(q, SPI_INT(0)));

    /* CSI_TX_IF0 now takes CSI-RX 1, CSI_TX_IF1 CSI-RX 0 */
    qtest_writel(q, CTRL_LB, 0x1);
    g_assert_cmphex(qtest_readl(q, CTRL_LB), ==, 0x1);
    lb_rx_frame(q, 0);
    g_assert_cmphex(rd(q, 0, IRQ), ==, 0);
    g_assert_cmphex(rd(q, 1, IRQ), ==, FS0 | FE0 | LS0 | LE0);
    lb_clear(q);

    /* both take CSI-RX 0; LB_SEL 3 (reserved) takes none */
    qtest_writel(q, CTRL_LB, 0x0);
    lb_rx_frame(q, 0);
    g_assert_cmphex(rd(q, 0, IRQ), ==, FS0 | FE0 | LS0 | LE0);
    g_assert_cmphex(rd(q, 1, IRQ), ==, FS0 | FE0 | LS0 | LE0);
    lb_clear(q);
    qtest_writel(q, CTRL_LB, 0xf);
    lb_rx_frame(q, 0);
    g_assert_cmphex(rd(q, 0, IRQ), ==, 0);
    g_assert_cmphex(rd(q, 1, IRQ), ==, 0);
    qtest_writel(q, CTRL_LB, 0x8);

    /* without compatibility mode nothing is sent */
    wr(q, 0, TX_CONF, BIT(31));
    lb_rx_frame(q, 0);
    g_assert_cmphex(rd(q, 0, IRQ), ==, 0);
    /* a D-PHY in reset: DATA_FLOW_ERR on stream 0 */
    wr(q, 0, TX_CONF, BIT(31) | RX_COMP);
    wr(q, 0, DPHY_CFG, BIT(4) | BIT(0));
    lb_rx_frame(q, 0);
    g_assert_cmphex(rd(q, 0, IRQ), ==, DFE0);
    qtest_quit(q);
}

/*
 * A loopback frame with a packet error (the source's payload CRC error,
 * no bypass: CSI_RX_IF0 drops the frame and stops the stream, TRM
 * 12.7.1.3.8.6) is the retransmit error (INTD STATUS bit 0); nothing is
 * sent on stream 0.
 */
static void test_loopback_error(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm "
                               "-global ti-j784s4-csi2rx.error-inject=1");

    qtest_irq_intercept_in(q, GIC_PATH);
    lb_tx_on(q, 0, STRM_SEL | 1);
    lb_rx_on(q, 0);
    lb_rx_frame(q, 0);
    g_assert_cmphex(qtest_readl(q, RXB(0) + 0x4204) & BIT(31), ==, 0);
    g_assert_cmphex(rd(q, 0, INTD_ST_LVL), ==, INTD_RETRANS);
    g_assert_cmphex(rd(q, 0, IRQ), ==, 0);
    g_assert_true(qtest_get_irq(q, SPI_LEVEL(0)));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-csi2tx/reset", test_reset);
    qtest_add_func("/j784s4-csi2tx/access", test_access);
    qtest_add_func("/j784s4-csi2tx/config-mode", test_config_mode);
    qtest_add_func("/j784s4-csi2tx/colour-bar", test_colour_bar);
    qtest_add_func("/j784s4-csi2tx/debug-gate", test_debug_gate);
    qtest_add_func("/j784s4-csi2tx/frame-errors", test_frame_errors);
    qtest_add_func("/j784s4-csi2tx/data-flow-error", test_data_flow_error);
    qtest_add_func("/j784s4-csi2tx/slave-mode", test_slave_mode);
    qtest_add_func("/j784s4-csi2tx/config-at-frame-end",
                   test_config_at_frame_end);
    qtest_add_func("/j784s4-csi2tx/irq-gating", test_irq_gating);
    qtest_add_func("/j784s4-csi2tx/ulps", test_ulps);
    qtest_add_func("/j784s4-csi2tx/ulps-wakeup", test_ulps_wakeup);
    qtest_add_func("/j784s4-csi2tx/asf-sram", test_asf_sram);
    qtest_add_func("/j784s4-csi2tx/force-stop", test_force_stop);
    qtest_add_func("/j784s4-csi2tx/asf", test_asf);
    qtest_add_func("/j784s4-csi2tx/intd", test_intd);
    qtest_add_func("/j784s4-csi2tx/stored", test_stored);
    qtest_add_func("/j784s4-csi2tx/intr-vector", test_intr_vector);
    qtest_add_func("/j784s4-csi2tx/irq-routes", test_irq_routes);
    qtest_add_func("/j784s4-csi2tx/line-routes", test_line_routes);
    qtest_add_func("/j784s4-csi2tx/lpsc-reset", test_lpsc_reset);
    qtest_add_func("/j784s4-csi2tx/loopback", test_loopback);
    qtest_add_func("/j784s4-csi2tx/loopback-error", test_loopback_error);
    return g_test_run();
}
