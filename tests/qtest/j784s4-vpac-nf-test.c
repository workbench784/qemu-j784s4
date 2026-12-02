/*
 * qtest for the J784S4 VPAC Noise Filter (NF) sub-block
 * (hw/misc/ti-j784s4-vpac-nf.c.inc in hw/misc/ti-j784s4-vpac.c).
 * Values: TI's register workbook J784S4_Registers_Public_20250808 sheet
 * 248_VPAC0, regions VPAC_NF_S_VBUSP_MMR_VBUSP_NF_CFG and
 * VPAC_NF_LSE_CFG_VP; behaviour: TRM SPRUJ52E 6.7.6 (NF) and 6.7.2.4
 * (INTD group 2: NF FRAME_DONE 8, SL2 WR_ERR 9, SL2 RD_ERR 10).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"

#define GIC_PATH        "/machine/soc/gic"
#define VPAC0           0x03800000ULL
#define VPAC1           0x03c00000ULL
#define SPI_VPAC0(k)    (168 + (k))     /* SPI_IN 200 + k */
#define SPI_VPAC1(k)    (622 + (k))     /* SPI_IN 654 + k */

#define ENABLE          0x000004
#define   ENABLE_NF     BIT(5)
#define INTD_EN_L(n, k) (0x004100 + (n) * 0x20 + (k) * 4)
#define INTD_ST_L(n, k) (0x004500 + (n) * 0x20 + (k) * 4)
#define INTD_CLR_L(n, k) (0x004700 + (n) * 0x20 + (k) * 4)
/* set 0 level, 1 pulse; ENABLE_CLR / STATUS_CLR views at + 0x200 */
#define INTD_EN(set, n, k) (0x004100 + (set) * 0xc0 + (n) * 0x20 + (k) * 4)
#define INTD_ST(set, n, k) (0x004500 + (set) * 0xc0 + (n) * 0x20 + (k) * 4)
#define INTD_CLR_VIEW   0x200
#define INTD_VEC(set, n) (0x004a80 + (set) * 0x18 + (n) * 4)
#define PIPE_CTL(p)     (0x010000 + (p) * 4)
#define HWA6_SCH        0x010f40
#define HWA6_HOP        0x010f44

#define NF_REVISION     0x0c2000
#define NF_CONTROL      0x0c2004
#define NF_CENTER_WEIGHT 0x0c2008
#define NF_DEBUG        0x0c2080
#define NF_WEIGHT_LUT(j) (0x0c2100 + (j) * 4)
#define NF_LSE_STATUS_PARAM 0x0c3000
#define NF_LSE_STATUS_ERROR 0x0c3004
#define NF_LSE_IDLE     0x0c3008
#define NF_LSE_CFG_LSE  0x0c300c
#define NF_LSE_SRC_CFG  0x0c3010
#define NF_LSE_SRC_FRAME_SIZE 0x0c3018
#define NF_LSE_SRC_BUF_ATTR 0x0c301c
#define NF_LSE_SRC_BUF_BA 0x0c3020
#define NF_LSE_DST_BUF_CFG 0x0c3050
#define NF_LSE_DST_BUF_ATTR0 0x0c3054
#define NF_LSE_DST_BUF_BA 0x0c305c
#define NF_LSE_PSA      0x0c3140
#define NF_LSE_DBG(j)   (0x0c31e0 + (j) * 4)

/* STATUS_IDLE_MODE: VM_RD_PORT 0, VM_WR_PORT 1, LSE_IN_CHAN 4, OUT 12 */
#define IDLE_RD         (BIT(0) | BIT(4))
#define IDLE_WR         (BIT(1) | BIT(12))

/* MAIN PSC0: VPAC0 is LPSC 106 in power domain 29 (TRM 5.2.2 Table 5-11) */
#define PSC0            0x00400000ULL
#define PSC_PTCMD       0x120
#define PSC_PTSTAT      0x128
#define PSC_PDCTL(d)    (0x300 + (d) * 4)
#define PSC_MDSTAT(m)   (0x800 + (m) * 4)
#define PSC_MDCTL(m)    (0xa00 + (m) * 4)
#define VPAC0_PD        29
#define VPAC0_LPSC      106

#define EV_FRAME_DONE   BIT(8)
#define EV_SL2_WR_ERR   BIT(9)
#define EV_SL2_RD_ERR   BIT(10)

static QTestState *start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,offscope-alarm=off");

    qtest_irq_intercept_in(q, GIC_PATH);
    return q;
}

static uint32_t rd(QTestState *q, uint64_t b, uint32_t off)
{
    return qtest_readl(q, b + off);
}

static void wr(QTestState *q, uint64_t b, uint32_t off, uint32_t v)
{
    qtest_writel(q, b + off, v);
}

/* Sheet 248 reset values of every NF core and NF LSE word */
static const struct {
    uint32_t off, reset;
} nf_resets[] = {
    { NF_REVISION, 0x64c81900 }, { NF_CONTROL, 0 }, { NF_CENTER_WEIGHT, 0xff },
    { NF_DEBUG, 0 }, { NF_LSE_STATUS_PARAM, 0x466ac049 },
    { NF_LSE_STATUS_ERROR, 0 }, { NF_LSE_IDLE, 0 }, { NF_LSE_CFG_LSE, 0 },
    { NF_LSE_SRC_CFG, 0 }, { NF_LSE_SRC_FRAME_SIZE, 0 },
    { NF_LSE_SRC_BUF_ATTR, 0 }, { NF_LSE_SRC_BUF_BA, 0 },
    { NF_LSE_DST_BUF_CFG, 0 }, { NF_LSE_DST_BUF_ATTR0, 0 },
    { NF_LSE_DST_BUF_BA, 0 }, { NF_LSE_PSA, 0 },
};

static void check_resets(QTestState *q, uint64_t b)
{
    for (int i = 0; i < ARRAY_SIZE(nf_resets); i++) {
        g_assert_cmphex(rd(q, b, nf_resets[i].off), ==, nf_resets[i].reset);
    }
    for (int j = 0; j < 320; j++) {
        g_assert_cmphex(rd(q, b, NF_WEIGHT_LUT(j)), ==, 0);
    }
    for (int j = 0; j < 5; j++) {
        g_assert_cmphex(rd(q, b, NF_LSE_DBG(j)), ==, 0);
    }
}

static void sl2_err(QTestState *q, const char *dev, int line)
{
    qtest_set_irq_in(q, dev, "nf-sl2-err", line, 1);
    qtest_set_irq_in(q, dev, "nf-sl2-err", line, 0);
}

/*
 * Both instances at power-on, and VPAC0 again after a system reset with
 * every word written, a captured SL2 error and the LUT filled
 */
static void test_reset(void)
{
    QTestState *q = start();

    check_resets(q, VPAC0);
    check_resets(q, VPAC1);
    for (int i = 0; i < ARRAY_SIZE(nf_resets); i++) {
        wr(q, VPAC0, nf_resets[i].off, 0xffffffff);
    }
    for (int j = 0; j < 320; j++) {
        wr(q, VPAC0, NF_WEIGHT_LUT(j), 0x01010101 * (j & 0xff));
    }
    sl2_err(q, "/machine/soc/vpac0", 2);
    sl2_err(q, "/machine/soc/vpac0", 8 + 4);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_STATUS_ERROR), ==, 0x402);
    g_assert_cmphex(rd(q, VPAC0, NF_CENTER_WEIGHT), ==, 0x1ff);
    g_assert_cmphex(rd(q, VPAC0, NF_WEIGHT_LUT(5)), ==, 0x05050505);
    qtest_system_reset(q);
    check_resets(q, VPAC0);
    qtest_quit(q);
}

/* Field access per the sheet: R kept, R/W stored, reserved bits read 0 */
static void test_access(void)
{
    QTestState *q = start();

    wr(q, VPAC0, NF_REVISION, 0xffffffff);
    g_assert_cmphex(rd(q, VPAC0, NF_REVISION), ==, 0x64c81900);
    /* CONTROL 10:6 RSVD; bit 0 RESERVED is R/W in the sheet */
    wr(q, VPAC0, NF_CONTROL, 0xffffffff);
    g_assert_cmphex(rd(q, VPAC0, NF_CONTROL), ==, 0xfffff83f);
    /* CENTRAL_PIXEL_WEIGHT_W00 8:0 */
    wr(q, VPAC0, NF_CENTER_WEIGHT, 0xffffffff);
    g_assert_cmphex(rd(q, VPAC0, NF_CENTER_WEIGHT), ==, 0x1ff);
    /* DEBUG: BYPASS R/W, OUT_COUNT/IN_COUNT/T_STATE R (idle 0) */
    wr(q, VPAC0, NF_DEBUG, 0xffffffff);
    g_assert_cmphex(rd(q, VPAC0, NF_DEBUG), ==, 0x80000000);
    /* WEIGHT_LUT_j, j 0..319: four 8-bit weights each */
    wr(q, VPAC0, NF_WEIGHT_LUT(0), 0x11223344);
    wr(q, VPAC0, NF_WEIGHT_LUT(319), 0xa5a55a5a);
    g_assert_cmphex(rd(q, VPAC0, NF_WEIGHT_LUT(0)), ==, 0x11223344);
    g_assert_cmphex(rd(q, VPAC0, NF_WEIGHT_LUT(319)), ==, 0xa5a55a5a);
    g_assert_cmphex(rd(q, VPAC1, NF_WEIGHT_LUT(0)), ==, 0);  /* own copy */
    /* LSE: STATUS_PARAM R; CFG_LSE 8, 4, 1, 0; buffers' ADDR_6_LSB R 0 */
    wr(q, VPAC0, NF_LSE_STATUS_PARAM, 0);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_STATUS_PARAM), ==, 0x466ac049);
    wr(q, VPAC0, NF_LSE_CFG_LSE, 0xffffffff);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_CFG_LSE), ==, 0x113);
    wr(q, VPAC0, NF_LSE_SRC_CFG, 0xffffffff);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_SRC_CFG), ==, 0x003fff9f);
    wr(q, VPAC0, NF_LSE_SRC_FRAME_SIZE, 0xffffffff);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_SRC_FRAME_SIZE), ==, 0x1fff1fff);
    wr(q, VPAC0, NF_LSE_SRC_BUF_BA, 0xffffffff);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_SRC_BUF_BA), ==, 0x80ffffc0);
    wr(q, VPAC0, NF_LSE_DST_BUF_BA, 0xffffffff);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_DST_BUF_BA), ==, 0x80ffffc0);
    wr(q, VPAC0, NF_LSE_DST_BUF_CFG, 0xffffffff);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_DST_BUF_CFG), ==, 0x1f);
    /* STATUS_IDLE_MODE and PSA_SIGNATURE are R */
    wr(q, VPAC0, NF_LSE_IDLE, 0xffffffff);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_IDLE), ==, 0);
    wr(q, VPAC0, NF_LSE_PSA, 0xffffffff);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_PSA), ==, 0);
    /* buffer attributes: BUF_STRIDE_6_LSB R 0, DST 31:25 reserved */
    wr(q, VPAC0, NF_LSE_SRC_BUF_ATTR, 0xffffffff);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_SRC_BUF_ATTR), ==, 0xffffffc0);
    wr(q, VPAC0, NF_LSE_DST_BUF_ATTR0, 0xffffffff);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_DST_BUF_ATTR0), ==, 0x01ffffc0);
    /* DBG_j R; STATUS_ERROR R/W1TC: writing 1s to a clear register */
    for (int j = 0; j < 5; j++) {
        wr(q, VPAC0, NF_LSE_DBG(j), 0xffffffff);
        g_assert_cmphex(rd(q, VPAC0, NF_LSE_DBG(j)), ==, 0);
    }
    wr(q, VPAC0, NF_LSE_STATUS_ERROR, 0xffffffff);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_STATUS_ERROR), ==, 0);
    /*
     * TRM 6.7.6.4.1.1: the configuration slave gives no error response;
     * offsets with no register (NF_CFG 0x00C, past WEIGHT_LUT 0x600, NF
     * LSE 0x230, see the DBG_j HW-VERIFY) read 0 and keep no write
     */
    wr(q, VPAC0, 0x0c200c, 0xffffffff);
    g_assert_cmphex(rd(q, VPAC0, 0x0c200c), ==, 0);
    wr(q, VPAC0, 0x0c2600, 0xffffffff);
    g_assert_cmphex(rd(q, VPAC0, 0x0c2600), ==, 0);
    wr(q, VPAC0, 0x0c3230, 0xffffffff);
    g_assert_cmphex(rd(q, VPAC0, 0x0c3230), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_DBG(0)), ==, 0);
    qtest_quit(q);
}

/* A valid 1920x1080 luma NF set-up (TRM 6.7.6.6.1) on pipeline @p */
static void nf_setup(QTestState *q, int p, bool src, bool dst)
{
    wr(q, VPAC0, NF_CONTROL, 0);
    wr(q, VPAC0, NF_LSE_SRC_CFG, (2 << 19) | (2 << 16) | (5 << 8) |
       (1 << 2) | 1);                           /* 5 lines, pad 2, 12-bit */
    wr(q, VPAC0, NF_LSE_SRC_FRAME_SIZE, (1080 << 16) | 1920);
    wr(q, VPAC0, NF_LSE_SRC_BUF_ATTR, (6 << 16) | 0xb40);
    wr(q, VPAC0, NF_LSE_SRC_BUF_BA, (src ? BIT(31) : 0) | 0x0000);
    wr(q, VPAC0, NF_LSE_DST_BUF_CFG, (1 << 2) | 1);
    wr(q, VPAC0, NF_LSE_DST_BUF_ATTR0, (2 << 16) | 0xb40);
    wr(q, VPAC0, NF_LSE_DST_BUF_BA, (dst ? BIT(31) : 0) | 0x8000);
    wr(q, VPAC0, HWA6_SCH, 1 | (p << 1));
    wr(q, VPAC0, HWA6_HOP, BIT(16) | (1080 << 1) | 1);
}

/* STATUS_IDLE_MODE: ACTIVE ports/channels while an NF frame runs */
static void test_idle_mode(void)
{
    QTestState *q = start();

    wr(q, VPAC0, ENABLE, ENABLE_NF);
    nf_setup(q, 1, true, true);
    wr(q, VPAC0, INTD_EN_L(2, 2), EV_FRAME_DONE);
    wr(q, VPAC0, PIPE_CTL(1), 1);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_IDLE), ==, IDLE_RD | IDLE_WR);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(2, 2)), ==, 0);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_IDLE), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(2, 2)), ==, EV_FRAME_DONE);
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(2)));
    wr(q, VPAC0, INTD_CLR_L(2, 2), EV_FRAME_DONE);

    /* only the input channel enabled: only the read side is active */
    nf_setup(q, 3, true, false);
    wr(q, VPAC0, PIPE_CTL(3), 1);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_IDLE), ==, IDLE_RD);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_IDLE), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(2, 2)), ==, EV_FRAME_DONE);

    /* VPAC1's NF is idle all along */
    g_assert_cmphex(rd(q, VPAC1, NF_LSE_IDLE), ==, 0);
    qtest_quit(q);
}

/* A gated NF (ENABLE.NF 0) holds the frame and its LSE stays idle */
static void test_gated(void)
{
    QTestState *q = start();

    nf_setup(q, 2, true, true);
    wr(q, VPAC0, INTD_EN_L(2, 2), EV_FRAME_DONE);
    wr(q, VPAC0, PIPE_CTL(2), 1);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(2)), ==, 1);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_IDLE), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(2, 2)), ==, 0);
    wr(q, VPAC0, ENABLE, ENABLE_NF);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_IDLE), ==, IDLE_RD | IDLE_WR);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(2)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_IDLE), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(2, 2)), ==, EV_FRAME_DONE);
    qtest_quit(q);
}

/* A GO of VPAC0's power domain with its LPSC's next state @next */
static void psc_go(QTestState *q, uint32_t next)
{
    uint32_t v = qtest_readl(q, PSC0 + PSC_MDCTL(VPAC0_LPSC));

    qtest_writel(q, PSC0 + PSC_PDCTL(VPAC0_PD), 1);
    qtest_writel(q, PSC0 + PSC_MDCTL(VPAC0_LPSC), (v & ~0x1fu) | next);
    qtest_writel(q, PSC0 + PSC_PTCMD, BIT(VPAC0_PD));
}

static uint32_t lpsc_state(QTestState *q)
{
    return qtest_readl(q, PSC0 + PSC_MDSTAT(VPAC0_LPSC)) & 0x1f;
}

/*
 * Clock stop (TRM 6.7.6.6.5): the VPAC LPSC's request is acknowledged at
 * once by an idle NF (the LPSC moves at its GO); requested during a frame
 * the acknowledge, and the LPSC, wait for the frame's end. Once stopped no
 * new work runs: an NF frame started then holds until the request drops
 * (the LPSC enabled again), then completes.
 */
static void test_clkstop(void)
{
    QTestState *q = start();

    psc_go(q, 3);
    g_assert_cmphex(lpsc_state(q), ==, 3);
    wr(q, VPAC0, ENABLE, ENABLE_NF);
    wr(q, VPAC0, INTD_EN_L(2, 2), EV_FRAME_DONE);

    /* idle NF: the LPSC goes to Disable at its GO */
    psc_go(q, 2);
    g_assert_cmphex(lpsc_state(q), ==, 2);
    g_assert_cmphex(qtest_readl(q, PSC0 + PSC_PTSTAT) & BIT(VPAC0_PD), ==, 0);

    /* new work with NF_CLK stopped: held, the LSE idle, no FRAME_DONE */
    nf_setup(q, 1, true, true);
    wr(q, VPAC0, PIPE_CTL(1), 1);
    qtest_clock_step(q, 300000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 1);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_IDLE), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(2, 2)), ==, 0);

    /* the request drops with the LPSC enabled: the frame goes on */
    psc_go(q, 3);
    g_assert_cmphex(lpsc_state(q), ==, 3);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_IDLE), ==, IDLE_RD | IDLE_WR);
    qtest_clock_step(q, 300000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(2, 2)), ==, EV_FRAME_DONE);
    wr(q, VPAC0, INTD_CLR_L(2, 2), EV_FRAME_DONE);

    /* requested during a frame: the LPSC waits (GOSTAT) for its end */
    wr(q, VPAC0, PIPE_CTL(1), 1);
    psc_go(q, 2);
    g_assert_cmphex(lpsc_state(q), ==, 3);
    g_assert_cmphex(qtest_readl(q, PSC0 + PSC_PTSTAT) & BIT(VPAC0_PD), ==,
                    BIT(VPAC0_PD));
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_IDLE), ==, IDLE_RD | IDLE_WR);
    qtest_clock_step(q, 300000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(2, 2)), ==, EV_FRAME_DONE);
    g_assert_cmphex(lpsc_state(q), ==, 2);
    g_assert_cmphex(qtest_readl(q, PSC0 + PSC_PTSTAT) & BIT(VPAC0_PD), ==, 0);
    qtest_quit(q);
}

/*
 * NF_SL2_READ_ERROR / NF_SL2_WRITE_ERROR (TRM 6.7.6.3.2.2-3): the last
 * non-zero VBUSM status in STATUS_ERROR (R/W1TC) and an INTD pulse event
 */
static void test_sl2_err(void)
{
    QTestState *q = start();

    wr(q, VPAC0, INTD_EN_L(2, 2), EV_SL2_RD_ERR | EV_SL2_WR_ERR);
    sl2_err(q, "/machine/soc/vpac0", 0);                /* status 0: none */
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_STATUS_ERROR), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(2, 2)), ==, 0);
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(2)));

    sl2_err(q, "/machine/soc/vpac0", 3);                /* read, status 3 */
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_STATUS_ERROR), ==, 0x3);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(2, 2)), ==, EV_SL2_RD_ERR);
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(2)));
    sl2_err(q, "/machine/soc/vpac0", 5);                /* last one kept */
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_STATUS_ERROR), ==, 0x5);
    sl2_err(q, "/machine/soc/vpac0", 8 + 6);            /* write, status 6 */
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_STATUS_ERROR), ==, 0x605);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST_L(2, 2)), ==,
                    EV_SL2_RD_ERR | EV_SL2_WR_ERR);
    g_assert_cmphex(rd(q, VPAC1, NF_LSE_STATUS_ERROR), ==, 0);

    /* R/W1TC: a 1 clears, a 0 keeps; then the INTD STATUS_CLR */
    wr(q, VPAC0, NF_LSE_STATUS_ERROR, 0x0007);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_STATUS_ERROR), ==, 0x600);
    wr(q, VPAC0, NF_LSE_STATUS_ERROR, 0x7f1f);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_STATUS_ERROR), ==, 0);
    wr(q, VPAC0, INTD_CLR_L(2, 2), EV_SL2_RD_ERR | EV_SL2_WR_ERR);
    g_assert_false(qtest_get_irq(q, SPI_VPAC0(2)));

    /* VPAC1: its own register and line */
    wr(q, VPAC1, INTD_EN_L(2, 2), EV_SL2_WR_ERR);
    sl2_err(q, "/machine/soc/vpac1", 8 + 1);
    g_assert_cmphex(rd(q, VPAC1, NF_LSE_STATUS_ERROR), ==, 0x100);
    g_assert_true(qtest_get_irq(q, SPI_VPAC1(2)));
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_STATUS_ERROR), ==, 0);
    qtest_quit(q);
}

/*
 * The NF's INTD group 2 events (8 FRAME_DONE, 9 SL2 WR_ERR, 10 SL2 RD_ERR,
 * TRM 6.7.6.3: single pulses into the aggregator) on every output line n
 * 0-5 of both register sets, both instances: ENABLE and its ENABLE_CLR
 * view, STATUS and its STATUS_CLR view, the SPI, INTR_VECTOR of the line
 */
static void test_intd_lines(void)
{
    QTestState *q = start();

    for (int i = 0; i < 2; i++) {
        uint64_t b = i ? VPAC1 : VPAC0;
        const char *dev = i ? "/machine/soc/vpac1" : "/machine/soc/vpac0";

        for (int set = 0; set < 2; set++) {
            for (int n = 0; n < 6; n++) {
                uint32_t en = INTD_EN(set, n, 2), st = INTD_ST(set, n, 2);
                uint32_t vec = INTD_VEC(set, n);
                int spi = i ? SPI_VPAC1(n) : SPI_VPAC0(n);

                wr(q, b, en, EV_SL2_RD_ERR | EV_SL2_WR_ERR);
                g_assert_cmphex(rd(q, b, en + INTD_CLR_VIEW), ==,
                                EV_SL2_RD_ERR | EV_SL2_WR_ERR);
                g_assert_cmphex(rd(q, b, vec), ==, 0);
                g_assert_false(qtest_get_irq(q, spi));

                sl2_err(q, dev, 1);                     /* read error */
                g_assert_cmphex(rd(q, b, st), ==, EV_SL2_RD_ERR);
                g_assert_cmphex(rd(q, b, st + INTD_CLR_VIEW), ==,
                                EV_SL2_RD_ERR);
                g_assert_true(qtest_get_irq(q, spi));
                g_assert_cmphex(rd(q, b, vec), ==, 2 * 32 + 10);
                sl2_err(q, dev, 8 + 2);                 /* write error */
                g_assert_cmphex(rd(q, b, st), ==,
                                EV_SL2_RD_ERR | EV_SL2_WR_ERR);
                g_assert_cmphex(rd(q, b, vec), ==, 2 * 32 + 9);
                for (int m = 0; m < 6; m++) {
                    if (m != n) {
                        g_assert_cmphex(rd(q, b, INTD_ST(set, m, 2)), ==, 0);
                        g_assert_false(qtest_get_irq(q, i ? SPI_VPAC1(m)
                                                          : SPI_VPAC0(m)));
                    }
                }
                g_assert_cmphex(rd(q, b, INTD_ST(!set, n, 2)), ==, 0);

                /* ENABLE_CLR: the line follows, STATUS is kept */
                wr(q, b, en + INTD_CLR_VIEW, EV_SL2_WR_ERR);
                g_assert_cmphex(rd(q, b, en), ==, EV_SL2_RD_ERR);
                g_assert_cmphex(rd(q, b, vec), ==, 2 * 32 + 10);
                g_assert_true(qtest_get_irq(q, spi));
                wr(q, b, en + INTD_CLR_VIEW, EV_SL2_RD_ERR);
                g_assert_cmphex(rd(q, b, en), ==, 0);
                g_assert_cmphex(rd(q, b, vec), ==, 0);
                g_assert_false(qtest_get_irq(q, spi));
                g_assert_cmphex(rd(q, b, st), ==,
                                EV_SL2_RD_ERR | EV_SL2_WR_ERR);

                /* an event with the line disabled does not latch */
                wr(q, b, st + INTD_CLR_VIEW, EV_SL2_RD_ERR | EV_SL2_WR_ERR);
                g_assert_cmphex(rd(q, b, st), ==, 0);
                sl2_err(q, dev, 3);
                g_assert_cmphex(rd(q, b, st), ==, 0);
                wr(q, b, NF_LSE_STATUS_ERROR, 0x7f1f);
            }
        }
    }
    qtest_quit(q);
}

/*
 * A frame with LSE PSA_EN and LOOPBACK_EN and DEBUG.BYPASS set (no data
 * path in the model, logged as unimplemented) still runs to FRAME_DONE;
 * PSA_SIGNATURE stays 0
 */
static void test_unmodelled_modes(void)
{
    QTestState *q = start();

    wr(q, VPAC0, ENABLE, ENABLE_NF);
    nf_setup(q, 1, true, true);
    wr(q, VPAC0, NF_LSE_CFG_LSE, 0x103);
    wr(q, VPAC0, NF_DEBUG, BIT(31));
    wr(q, VPAC0, INTD_EN(1, 2, 2), EV_FRAME_DONE);      /* pulse set */
    wr(q, VPAC0, PIPE_CTL(1), 1);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_IDLE), ==, IDLE_RD | IDLE_WR);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, VPAC0, PIPE_CTL(1)), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, INTD_ST(1, 2, 2)), ==, EV_FRAME_DONE);
    g_assert_cmphex(rd(q, VPAC0, INTD_VEC(1, 2)), ==, 2 * 32 + 8);
    g_assert_true(qtest_get_irq(q, SPI_VPAC0(2)));
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_PSA), ==, 0);
    g_assert_cmphex(rd(q, VPAC0, NF_LSE_CFG_LSE), ==, 0x103);
    g_assert_cmphex(rd(q, VPAC0, NF_DEBUG), ==, BIT(31));
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-vpac-nf/reset", test_reset);
    qtest_add_func("/j784s4-vpac-nf/access", test_access);
    qtest_add_func("/j784s4-vpac-nf/idle-mode", test_idle_mode);
    qtest_add_func("/j784s4-vpac-nf/gated", test_gated);
    qtest_add_func("/j784s4-vpac-nf/clkstop", test_clkstop);
    qtest_add_func("/j784s4-vpac-nf/sl2-err", test_sl2_err);
    qtest_add_func("/j784s4-vpac-nf/intd-lines", test_intd_lines);
    qtest_add_func("/j784s4-vpac-nf/unmodelled-modes", test_unmodelled_modes);
    return g_test_run();
}
