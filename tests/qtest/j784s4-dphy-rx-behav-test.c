/*
 * Behaviour qtests for the J784S4 DPHY_RX0-2 test procedures
 * (TRM 12.7.2; each case names
 * its rows).
 *
 * Expectations from TI's documents: TRM SPRUJ52E 12.7.2.3.1.2 (start-up),
 * 12.7.2.3.1.5.2 (clock lane LP receiver test), 12.7.2.3.1.6.2 (data lane
 * LP receiver test), 12.7.2.3.1.7.2 (HS receiver BIST); register workbook
 * sheet 98_DPHY_RX0 (CMN0_CMN_DIG_TBIT2, wrapper LANE).  The test registers
 * the TRM names without offsets sit at the model's layout
 * (hw/misc/ti-j784s4-csi2.c, HW-VERIFY(csi)): CMN0_CMN_DIG_TBITn at
 * 0x18 + 4n, CLK0_RX_DIG_TBITn at 0x11c + 4n, DLk_RX_DIG_TBITn at
 * 0x21c + 0x100k + 4n, ISO_PHY_ISO_CMN_CTRL at 0xc00.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"
#include "qobject/qdict.h"

#define DPHY(i)         (0x04580000ULL + (i) * 0x10000ULL)
#define CMN_TBIT(n)     (0x18 + 4 * (n))
#define CLK0_TBIT(n)    (0x11c + 4 * (n))
#define DL_TBIT(k, n)   (0x21c + 0x100 * (k) + 4 * (n))
#define CMN_SSM         CMN_TBIT(2)     /* sheet 98 CMN0_CMN_DIG_TBIT2 */
#define SSM_EN_RX       (BIT(0) | BIT(10) | (0x14 << 1))
#define ISO_CMN_CTRL    0xc00
#define ISO_CL_CTRL     0xc10
#define CSI_BASE(i)     (0x04500000ULL + (i) * 0x10000ULL)
#define WRAP_LANE       0x1000
#define LANE_RSTB_CMN   BIT(23)
#define PSO_CMN         BIT(24)
#define CMN_READY       BIT(30)

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm,offscope-alarm=off");
}

/* TRM 12.7.2.3.1.2 without the release (step 1 of the test procedures). */
static void configure(QTestState *q, uint64_t p)
{
    qtest_writel(q, p + 0xb00, 0x2b5);          /* PCS_TX_DIG_TBIT0 band */
    qtest_writel(q, p + 0xb08, 0xaaaaaaaa);     /* PCS_TX_DIG_TBIT2 */
    qtest_writel(q, p + 0xb0c, 0xaa);           /* PCS_TX_DIG_TBIT3 */
    qtest_writel(q, p + CMN_SSM, SSM_EN_RX);
}

/* Release the common and wait for the three things the TRM polls. */
static void release(QTestState *q, uint64_t p)
{
    qtest_writel(q, p + WRAP_LANE, LANE_RSTB_CMN);
    g_assert_cmphex(qtest_readl(q, p + ISO_CMN_CTRL) & BIT(5), ==, BIT(5));
    g_assert_cmphex(qtest_readl(q, p + ISO_CMN_CTRL) & BIT(8), ==, BIT(8));
    g_assert_cmphex(qtest_readl(q, p + CMN_TBIT(56)) & 0x1ff800, ==,
                    0x100 << 11);
}

/*
 * Rows 12.7.2-47, -48, -49: ISO_PHY_ISO_CMN_CTRL O_CMN_READY (5) and
 * LANE_READY_CMN (8), CMN0_CMN_DIG_TBIT56 I_CMN_RX_SSM_STATE (20:11) =
 * 100000000b once the common and lanes are out of reset, read-only, back
 * to 0 when the common is powered off or its state machine stopped.
 */
static void test_ready_status(void)
{
    QTestState *q = start();

    for (int i = 0; i < 3; i++) {
        uint64_t p = DPHY(i);

        g_assert_cmphex(qtest_readl(q, p + ISO_CMN_CTRL), ==, 0);
        g_assert_cmphex(qtest_readl(q, p + CMN_TBIT(56)), ==, 0);
        qtest_writel(q, p + ISO_CMN_CTRL, BIT(5) | BIT(8));
        qtest_writel(q, p + CMN_TBIT(56), 0x1ff800);
        g_assert_cmphex(qtest_readl(q, p + ISO_CMN_CTRL), ==, 0);
        g_assert_cmphex(qtest_readl(q, p + CMN_TBIT(56)), ==, 0);

        configure(q, p);
        /* configured, the common still in reset: not ready */
        g_assert_cmphex(qtest_readl(q, p + ISO_CMN_CTRL), ==, 0);
        release(q, p);
        g_assert_cmphex(qtest_readl(q, p + WRAP_LANE), ==,
                        CMN_READY | LANE_RSTB_CMN);
        /* the clock lane is still disabled and in reset in CSI_RX_IFn */
        g_assert_cmphex(qtest_readl(q, p + ISO_CL_CTRL) & 1, ==, 0);
        qtest_writel(q, CSI_BASE(i) + 0x4040, BIT(16) | BIT(4));
        g_assert_cmphex(qtest_readl(q, p + ISO_CL_CTRL) & 1, ==, 1);
        /* the other bits of TBIT56 are stored, the state field is not */
        qtest_writel(q, p + CMN_TBIT(56), 0xffffffff);
        g_assert_cmphex(qtest_readl(q, p + CMN_TBIT(56)), ==, 0xffe807ff);

        qtest_writel(q, p + WRAP_LANE, LANE_RSTB_CMN | PSO_CMN);
        g_assert_cmphex(qtest_readl(q, p + ISO_CMN_CTRL), ==, 0);
        g_assert_cmphex(qtest_readl(q, p + CMN_TBIT(56)), ==, 0xffe007ff);
        qtest_writel(q, p + WRAP_LANE, LANE_RSTB_CMN);
        g_assert_cmphex(qtest_readl(q, p + ISO_CMN_CTRL), ==, BIT(5) | BIT(8));
        qtest_writel(q, p + CMN_SSM, 0);
        g_assert_cmphex(qtest_readl(q, p + ISO_CMN_CTRL), ==, 0);
    }
    qtest_quit(q);
}

static uint32_t lp_val(uint32_t enables, int sh, int v)
{
    return enables | ((v & 2) << (sh + 1)) | ((v & 1) << sh);
}

/*
 * Rows 12.7.2-42 to -46 and -50: TRM 12.7.2.3.1.5.2, the clock lane LP
 * receiver test: island on, override on and LP-11 driven, DL0 TBIT2 mux
 * and forced ULPS receiver; each LP value written to CMN TBIT28[22,20]
 * reads back in CLK0 TBIT4[13:12] and [9:8].
 */
static void test_clk_lp(void)
{
    QTestState *q = start();
    uint64_t p = DPHY(1);
    static const int vals[] = { 1, 0, 2, 3 };

    configure(q, p);
    qtest_writel(q, p + CMN_TBIT(21), 1);               /* BIST island */
    qtest_writel(q, p + CMN_TBIT(28), 0x00f00000);      /* override, LP-11 */
    qtest_writel(q, p + DL_TBIT(0, 2), BIT(24) | 3);    /* mux, ULPS rx on */
    /* not released yet: the lane reads what was stored */
    g_assert_cmphex(qtest_readl(q, p + CLK0_TBIT(4)), ==, 0);
    release(q, p);
    /* -44: TBIT28[23:20] = 1111b drives LP-11 to the clock lane */
    g_assert_cmphex(qtest_readl(q, p + CLK0_TBIT(4)), ==, 0x3300);
    for (int i = 0; i < ARRAY_SIZE(vals); i++) {
        qtest_writel(q, p + CMN_TBIT(28), lp_val(0x00a00000, 20, vals[i]));
        g_assert_cmphex((qtest_readl(q, p + CLK0_TBIT(4)) >> 12) & 3, ==,
                        vals[i]);
        g_assert_cmphex((qtest_readl(q, p + CLK0_TBIT(4)) >> 8) & 3, ==,
                        vals[i]);
    }
    /* -46: without the forced ULPS receiver, bits 9:8 read 0 */
    qtest_writel(q, p + DL_TBIT(0, 2), BIT(24));
    g_assert_cmphex(qtest_readl(q, p + CLK0_TBIT(4)), ==, 0x3000);
    /* -45: without the LP mux, the stored value (none of the override) */
    qtest_writel(q, p + DL_TBIT(0, 2), 0);
    g_assert_cmphex(qtest_readl(q, p + CLK0_TBIT(4)), ==, 0);
    /* the clock lane's own TBIT2 is taken as well */
    qtest_writel(q, p + CLK0_TBIT(2), BIT(24) | 3);
    g_assert_cmphex(qtest_readl(q, p + CLK0_TBIT(4)), ==, 0x3300);
    /* -43: with the BIST island off, no override */
    qtest_writel(q, p + CMN_TBIT(21), 0);
    g_assert_cmphex(qtest_readl(q, p + CLK0_TBIT(4)), ==, 0);
    qtest_writel(q, p + CMN_TBIT(21), 1);
    /* the data lanes' half of TBIT28 does not reach the clock lane */
    qtest_writel(q, p + CMN_TBIT(28), 0x000f0000);
    g_assert_cmphex(qtest_readl(q, p + CLK0_TBIT(4)), ==, 0);
    qtest_quit(q);
}

/*
 * Rows 12.7.2-51 to -55 (and -43, -47 to -49 again): TRM 12.7.2.3.1.6.2,
 * the data lane LP receiver test, on all four data lanes: each value
 * written to CMN TBIT28[18,16] reads back in DLk TBIT34[13:12] and [9:8].
 */
static void test_data_lp(void)
{
    QTestState *q = start();
    uint64_t p = DPHY(0);
    static const int vals[] = { 1, 0, 2, 3 };

    configure(q, p);
    qtest_writel(q, p + CMN_TBIT(21), 1);
    qtest_writel(q, p + CMN_TBIT(28), 0x000f0000);
    for (int k = 0; k < 4; k++) {
        qtest_writel(q, p + DL_TBIT(k, 30), BIT(1));     /* LP mux */
        qtest_writel(q, p + DL_TBIT(k, 1), 0x300);       /* ULPS rx on */
    }
    release(q, p);
    for (int k = 0; k < 4; k++) {
        g_assert_cmphex(qtest_readl(q, p + DL_TBIT(k, 34)), ==, 0x3300);
    }
    for (int i = 0; i < ARRAY_SIZE(vals); i++) {
        qtest_writel(q, p + CMN_TBIT(28), lp_val(0x000a0000, 16, vals[i]));
        for (int k = 0; k < 4; k++) {
            uint32_t v = qtest_readl(q, p + DL_TBIT(k, 34));

            g_assert_cmphex((v >> 12) & 3, ==, vals[i]);
            g_assert_cmphex((v >> 8) & 3, ==, vals[i]);
        }
    }
    /* -54: DL1 without the forced ULPS receiver: bits 9:8 read 0 */
    qtest_writel(q, p + CMN_TBIT(28), 0x000f0000);
    qtest_writel(q, p + DL_TBIT(1, 1), 0);
    g_assert_cmphex(qtest_readl(q, p + DL_TBIT(1, 34)), ==, 0x3000);
    /* -53: DL2 without its LP mux: the stored value */
    qtest_writel(q, p + DL_TBIT(2, 30), 0);
    g_assert_cmphex(qtest_readl(q, p + DL_TBIT(2, 34)), ==, 0);
    /* the clock lanes' half of TBIT28 does not reach the data lanes */
    qtest_writel(q, p + CMN_TBIT(28), 0x00f00000);
    g_assert_cmphex(qtest_readl(q, p + DL_TBIT(0, 34)), ==, 0);
    qtest_quit(q);
}

/*
 * Rows 12.7.2-56 to -70: TRM 12.7.2.3.1.7.2, the HS receiver BIST with
 * the default pattern: DL0-2 with their HS muxes pass (sync, no error,
 * 15 packets, 0 errors), DL3 without them does not; the clears, a rerun
 * and the infinite mode.
 */
static void test_hs_bist(void)
{
    QTestState *q = start();
    uint64_t p = DPHY(2);

    configure(q, p);
    qtest_writel(q, p + CMN_TBIT(21), 1);               /* -43 island */
    /* the generator does nothing while the PHY is not ready */
    qtest_writel(q, p + CMN_TBIT(22), 1);
    g_assert_cmphex(qtest_readl(q, p + CMN_TBIT(50)), ==, 0);
    qtest_writel(q, p + CMN_TBIT(22), 0);
    for (int k = 0; k < 4; k++) {
        qtest_writel(q, p + DL_TBIT(k, 2), BIT(24) | BIT(21) | BIT(20));
        qtest_writel(q, p + DL_TBIT(k, 30), k < 3 ? 3 : 2);   /* -57 */
    }
    release(q, p);
    qtest_writel(q, p + CMN_TBIT(36), BIT(1));          /* -58 1.5 Gbps */
    /* BIST_COMPLETE is read-only */
    qtest_writel(q, p + CMN_TBIT(50), 0xffffffff);
    g_assert_cmphex(qtest_readl(q, p + CMN_TBIT(50)), ==, 0xfffffffd);
    qtest_writel(q, p + CMN_TBIT(50), 0);

    for (int k = 0; k < 4; k++) {
        qtest_writel(q, p + DL_TBIT(k, 27), 1);         /* -61 checkers */
    }
    qtest_writel(q, p + CMN_TBIT(22), 1);               /* -62 generator */
    g_assert_cmphex(qtest_readl(q, p + CMN_TBIT(50)), ==, BIT(1));  /* -63 */
    for (int k = 0; k < 3; k++) {
        /* -64, -65, -66: pass, sync, no error; -67, -68: 15 packets */
        g_assert_cmphex(qtest_readl(q, p + DL_TBIT(k, 48)) & 7, ==, 3);
        g_assert_cmphex(qtest_readl(q, p + DL_TBIT(k, 47)), ==, 15);
    }
    g_assert_cmphex(qtest_readl(q, p + DL_TBIT(3, 48)) & 7, ==, 0);
    g_assert_cmphex(qtest_readl(q, p + DL_TBIT(3, 47)), ==, 0);

    /* -69: toggle TM_CLEAR_BIST in each lane, then the generator clear */
    for (int k = 0; k < 4; k++) {
        uint32_t v = qtest_readl(q, p + DL_TBIT(k, 29));

        qtest_writel(q, p + DL_TBIT(k, 29), v ^ BIT(28));
        g_assert_cmphex(qtest_readl(q, p + DL_TBIT(k, 48)) & 7, ==, 0);
        g_assert_cmphex(qtest_readl(q, p + DL_TBIT(k, 47)), ==, 0);
        qtest_writel(q, p + DL_TBIT(k, 27), 0);
    }
    qtest_writel(q, p + CMN_TBIT(24), BIT(6));
    g_assert_cmphex(qtest_readl(q, p + CMN_TBIT(50)), ==, 0);
    qtest_writel(q, p + CMN_TBIT(24), 0);
    qtest_writel(q, p + CMN_TBIT(22), 0);
    g_assert_cmphex(qtest_readl(q, p + CMN_TBIT(50)), ==, 0);

    /* -70 and -60: again without the set-up, in infinite mode */
    qtest_writel(q, p + DL_TBIT(0, 27), 1);
    qtest_writel(q, p + CMN_TBIT(24), BIT(15));
    qtest_writel(q, p + CMN_TBIT(22), 1);
    g_assert_cmphex(qtest_readl(q, p + CMN_TBIT(50)), ==, 0);
    g_assert_cmphex(qtest_readl(q, p + DL_TBIT(0, 48)) & 7, ==, 0);
    qtest_writel(q, p + CMN_TBIT(24), 0);
    g_assert_cmphex(qtest_readl(q, p + CMN_TBIT(50)), ==, BIT(1));
    g_assert_cmphex(qtest_readl(q, p + DL_TBIT(0, 48)) & 7, ==, 3);
    g_assert_cmphex(qtest_readl(q, p + DL_TBIT(0, 47)), ==, 15);
    /* DL1's checker is off: its cleared result stays */
    g_assert_cmphex(qtest_readl(q, p + DL_TBIT(1, 48)) & 7, ==, 0);

    /* with the BIST island off, a new start does nothing */
    qtest_writel(q, p + CMN_TBIT(24), BIT(6));
    qtest_writel(q, p + CMN_TBIT(24), 0);
    qtest_writel(q, p + CMN_TBIT(22), 0);
    qtest_writel(q, p + CMN_TBIT(21), 0);
    qtest_writel(q, p + CMN_TBIT(22), 1);
    g_assert_cmphex(qtest_readl(q, p + CMN_TBIT(50)), ==, 0);
    qtest_quit(q);
}

/*
 * Rows 12.7.2-1, -5, -6, -14, -20: CSI_RX_IFn receives over the PPI from
 * DPHY_RXn, which gives it its byte clock (TRM 12.7.2.1.3.1, Figure
 * 12-535, Table 12-468); the clock lane receives the sensor's HS clock
 * (12.7.2.1.1; sheet 98 wrapper LANE RXCLKACTIVEHSCLK, bit 31).  A stream
 * with its lanes up gets no packets (CSI_RX_IF INFO_IRQS SP_RCVD, LP_RCVD)
 * until its PHY is started, and none while the PHY's common is held in
 * reset or powered off.
 */
#define CSI(i)          (0x04500000ULL + (i) * 0x10000ULL)
#define C_INFO_IRQS     0x4020
#define C_DPHY_LANE     0x4040
#define C_S0_CTRL       0x4100
#define HSCLK           BIT(31)
#define FRAME_WAIT      (40 * 1000 * 1000)

static uint32_t packets(QTestState *q, int i)
{
    qtest_writel(q, CSI(i) + C_INFO_IRQS, 0x7fff);
    qtest_clock_step(q, FRAME_WAIT);
    return qtest_readl(q, CSI(i) + C_INFO_IRQS) & 3;
}

static void test_ppi(void)
{
    QTestState *q = start();

    for (int i = 0; i < 3; i++) {
        uint64_t p = DPHY(i);

        /* reset STATIC_CFG: one lane on physical lane 0 */
        qtest_writel(q, CSI(i) + C_DPHY_LANE,
                     BIT(16) | BIT(4) | BIT(12) | BIT(0));
        qtest_writel(q, CSI(i) + C_S0_CTRL, 1);         /* START */
        g_assert_cmphex(packets(q, i), ==, 0);
        g_assert_cmphex(qtest_readl(q, p + WRAP_LANE) & HSCLK, ==, 0);

        configure(q, p);
        g_assert_cmphex(packets(q, i), ==, 0);          /* not released */
        release(q, p);
        g_assert_cmphex(packets(q, i), ==, 3);
        g_assert_cmphex(qtest_readl(q, p + WRAP_LANE) & HSCLK, ==, HSCLK);
        qtest_writel(q, p + WRAP_LANE, HSCLK | LANE_RSTB_CMN);  /* RO bit */
        g_assert_cmphex(qtest_readl(q, p + WRAP_LANE),
                        ==, HSCLK | CMN_READY | LANE_RSTB_CMN);

        qtest_writel(q, p + WRAP_LANE, 0);              /* common in reset */
        g_assert_cmphex(packets(q, i), ==, 0);
        g_assert_cmphex(qtest_readl(q, p + WRAP_LANE) & HSCLK, ==, 0);
        qtest_writel(q, p + WRAP_LANE, LANE_RSTB_CMN | PSO_CMN);
        g_assert_cmphex(packets(q, i), ==, 0);          /* powered off */
        qtest_writel(q, p + WRAP_LANE, LANE_RSTB_CMN);
        g_assert_cmphex(packets(q, i), ==, 3);

        /* the other PHYs feed only their own CSI_RX_IF */
        for (int j = i + 1; j < 3; j++) {
            g_assert_cmphex(qtest_readl(q, DPHY(j) + WRAP_LANE) & HSCLK,
                            ==, 0);
        }

        qtest_writel(q, CSI(i) + C_S0_CTRL, 2);         /* STOP */
        g_assert_cmphex(qtest_readl(q, p + WRAP_LANE) & HSCLK, ==, 0);
        g_assert_cmphex(packets(q, i), ==, 0);
    }
    qtest_quit(q);
}

/*
 * Rows 12.7.2-27, -28, -29: TRM 12.7.2.3.1.2.1 (Figure 12-537) and its
 * text: registers written after the module reset and before the common's
 * release take effect at the release; each lane comes ready after its own
 * reset release once the common is ready.  The PHY's lane enables and
 * resets are the PPI's, from CSI_RX_IFn DPHY_LANE_CONTROL (CL_ENABLE 4,
 * CL_RESET 16, DLk_ENABLE k, DLk_RESET 12 + k; cdns-csi2rx.c:400-406 sets
 * them before it starts the PHY); lane ready is ISO +C10h (clock),
 * +C14h/C20h/C30h/C3Ch (data lanes 0-3) bit 0 (cdns-dphy-rx.c:42-48).
 */
static const uint32_t iso_lane[5] = { 0xc14, 0xc20, 0xc30, 0xc3c, 0xc10 };

static uint32_t lanes_ready(QTestState *q, uint64_t p)
{
    uint32_t r = 0;

    for (int b = 0; b < 5; b++) {
        r |= (qtest_readl(q, p + iso_lane[b]) & 1) << b;
    }
    return r;
}

static void test_lane_ready(void)
{
    QTestState *q = start();

    for (int i = 0; i < 3; i++) {
        uint64_t p = DPHY(i), lc = CSI_BASE(i) + 0x4040;

        /* lanes released first (Linux's order), common not yet ready */
        qtest_writel(q, lc, 0x1f01f);
        g_assert_cmphex(lanes_ready(q, p), ==, 0);
        /* row -29: configured while the common is in reset ... */
        configure(q, p);
        g_assert_cmphex(qtest_readl(q, p + 0xb08), ==, 0xaaaaaaaa);
        g_assert_cmphex(lanes_ready(q, p), ==, 0);
        /* ... the lanes come ready with the common at its release */
        release(q, p);
        g_assert_cmphex(lanes_ready(q, p), ==, 0x1f);

        /* row -27: each lane on its own reset and enable */
        qtest_writel(q, lc, BIT(16) | BIT(4) | BIT(12) | BIT(0));
        g_assert_cmphex(lanes_ready(q, p), ==, BIT(4) | BIT(0));
        qtest_writel(q, lc, BIT(16) | BIT(4) | BIT(12) | BIT(0) | BIT(2));
        g_assert_cmphex(lanes_ready(q, p), ==, BIT(4) | BIT(0)); /* in reset */
        qtest_writel(q, lc, BIT(16) | BIT(4) | BIT(14) | BIT(12) | BIT(0) |
                     BIT(2));
        g_assert_cmphex(lanes_ready(q, p), ==, BIT(4) | BIT(2) | BIT(0));
        qtest_writel(q, lc, BIT(16) | BIT(4) | BIT(14) | BIT(2));
        g_assert_cmphex(lanes_ready(q, p), ==, BIT(4) | BIT(2));
        qtest_writel(q, lc, BIT(4) | BIT(14) | BIT(2));  /* clock in reset */
        g_assert_cmphex(lanes_ready(q, p), ==, BIT(2));
        /* the common's own status does not follow the lanes */
        g_assert_cmphex(qtest_readl(q, p + ISO_CMN_CTRL), ==, BIT(5) | BIT(8));
        g_assert_cmphex(qtest_readl(q, p + WRAP_LANE), ==,
                        CMN_READY | LANE_RSTB_CMN);

        /*
         * row -28: TI's Linux stops the PHY with CMN_DIG_TBIT2 = 0 and
         * leaves LANE_RSTB_CMN released; the next power_on writes the
         * state machine enables after the release, and the PHY comes ready
         * again (the model's choice, HW-VERIFY(csi) in dphy_ready()).
         */
        qtest_writel(q, lc, 0x1f01f);
        qtest_writel(q, p + CMN_SSM, 0);                /* power_off */
        g_assert_cmphex(lanes_ready(q, p), ==, 0);
        qtest_writel(q, p + CMN_SSM, SSM_EN_RX);        /* power_on */
        g_assert_cmphex(lanes_ready(q, p), ==, 0x1f);
        /* common back in reset: no lane ready, whatever the lanes say */
        qtest_writel(q, p + WRAP_LANE, 0);
        g_assert_cmphex(lanes_ready(q, p), ==, 0);
    }
    qtest_quit(q);
}

/*
 * Rows 12.7.2-7, -9: forward escape mode on the data lanes, ULPS entry
 * and exit (TRM 12.7.2.1.1), each data lane in HS or ULP on its own.  The
 * sensor's ULPS lanes are the model's property "ulps-lanes" (bits 0-3
 * data lanes 0-3, bit 4 the clock lane); CSI_RX_IFn DPHY_STATUS (sheet
 * 74) shows a lane in ULPS as StopState 0, ULPSActiveNot 0, RxULPSEsc 1
 * (clock lane: RxULPSClkNot 0), the others in stop state.  A stream over
 * data lanes 0-1 receives while lanes 2-3 are in ULPS and stops receiving
 * when one of its lanes or the clock lane enters ULPS.
 */
#define C_STATIC_CFG    0x4008
#define C_DPHY_STATUS   0x4048
#define ST_STOP_ALL     0x333307u

static void set_ulps(QTestState *q, int i, uint32_t lanes)
{
    g_autofree char *path = g_strdup_printf("/machine/soc/dphy-rx%d", i);
    QDict *r = qtest_qmp(q, "{ 'execute': 'qom-set', 'arguments': "
                         "{ 'path': %s, 'property': 'ulps-lanes', "
                         "'value': %u } }", path, lanes);

    g_assert(qdict_haskey(r, "return"));
    qobject_unref(r);
}

static void test_ulps(void)
{
    QTestState *q = start();

    for (int i = 0; i < 3; i++) {
        uint64_t p = DPHY(i), c = CSI_BASE(i);

        /* two lanes on physical lanes 0-1, the others mapped to 2-3 */
        qtest_writel(q, c + C_STATIC_CFG, (2u << 8) | (1u << 16) |
                     (2u << 20) | (3u << 24) | (4u << 28));
        qtest_writel(q, c + C_DPHY_LANE, 0x1f01f);
        g_assert_cmphex(qtest_readl(q, c + C_DPHY_STATUS), ==, ST_STOP_ALL);
        /* the sensor's lanes 2-3 in ULPS: not reported before the PHY runs */
        set_ulps(q, i, BIT(2) | BIT(3));
        g_assert_cmphex(qtest_readl(q, c + C_DPHY_STATUS), ==, ST_STOP_ALL);
        configure(q, p);
        release(q, p);
        g_assert_cmphex(qtest_readl(q, c + C_DPHY_STATUS), ==, 0x443307);

        /* row -9: HS on lanes 0-1 while lanes 2-3 sit in ULPS */
        qtest_writel(q, c + C_S0_CTRL, 1);              /* START */
        g_assert_cmphex(packets(q, i), ==, 3);
        /* data lane 1 enters ULPS: the link has no HS, no packets */
        set_ulps(q, i, BIT(1) | BIT(2) | BIT(3));
        g_assert_cmphex(qtest_readl(q, c + C_DPHY_STATUS), ==, 0x444307);
        g_assert_cmphex(packets(q, i), ==, 0);
        /* lane 1 leaves ULPS (exit to stop state): packets again */
        set_ulps(q, i, BIT(2) | BIT(3));
        g_assert_cmphex(qtest_readl(q, c + C_DPHY_STATUS), ==, 0x443307);
        g_assert_cmphex(packets(q, i), ==, 3);
        /* the clock lane in ULPS: RxULPSClkNot, ULPSActiveNot, Stop 0 */
        set_ulps(q, i, BIT(4));
        g_assert_cmphex(qtest_readl(q, c + C_DPHY_STATUS), ==, 0x333300);
        g_assert_cmphex(packets(q, i), ==, 0);
        g_assert_cmphex(qtest_readl(q, p + WRAP_LANE) & HSCLK, ==, 0);
        /* a lane held in reset reports nothing, ULPS or not */
        set_ulps(q, i, 0xf);
        qtest_writel(q, c + C_DPHY_LANE, 0x1f01f & ~BIT(15));
        g_assert_cmphex(qtest_readl(q, c + C_DPHY_STATUS), ==, 0x044407);
        /* all lanes out of ULPS: stop state everywhere, packets */
        qtest_writel(q, c + C_DPHY_LANE, 0x1f01f);
        set_ulps(q, i, 0);
        g_assert_cmphex(qtest_readl(q, c + C_DPHY_STATUS), ==, ST_STOP_ALL);
        g_assert_cmphex(packets(q, i), ==, 3);
        qtest_writel(q, c + C_S0_CTRL, 2);              /* STOP */
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-dphy-rx/ready-status", test_ready_status);
    qtest_add_func("/j784s4-dphy-rx/ppi", test_ppi);
    qtest_add_func("/j784s4-dphy-rx/lane-ready", test_lane_ready);
    qtest_add_func("/j784s4-dphy-rx/ulps", test_ulps);
    qtest_add_func("/j784s4-dphy-rx/clk-lp", test_clk_lp);
    qtest_add_func("/j784s4-dphy-rx/data-lp", test_data_lp);
    qtest_add_func("/j784s4-dphy-rx/hs-bist", test_hs_bist);
    return g_test_run();
}
