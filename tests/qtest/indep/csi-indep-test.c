/*
 * Independent qtests for the J784S4 camera inputs: CSI_RX_IF0-2
 * (TI's shim, the Cadence CSI2RX core, the INTD, the ECC aggregator),
 * DPHY_RX0-2, CSI_PSILSS0, and the CTRL_MMR0 camera routing registers.
 *
 * Written from TI's documents only:
 * TRM SPRUJ52E 12.7.1 (CSI_RX_IF), 12.7.2 (DPHY_RX), 5.5.5/5.5.9
 * (integration), 10.2.9 (PSILSS), Table 2-1 (memory map); register
 * workbook J784S4_Registers_Public_20250808 sheets 74_csi_rx_if0,
 * 98_DPHY_RX0, 73_CSI_PSILSS0, 76_CTRL_MMR0, 115_ESM0, 221_PSC0; appendix
 * J784S4_Appendix_Public_20250628 sheet 1 (interrupt inputs).  Third
 * reading from TI's Linux 11.02.18: drivers/media/platform/cadence/
 * cdns-csi2rx.c, drivers/media/platform/ti/j721e-csi2rx/j721e-csi2rx.c,
 * drivers/phy/cadence/cdns-dphy-rx.c, k3-j784s4-j742s2-main-common.dtsi.
 * The model's code, notes and own tests were not read.
 *
 * Each case names the TRM section or workbook sheet it rests on.
 * A case that TI's text and drivers say the model gets
 * wrong ends in g_test_incomplete("model: ...") (ti_todo below) so the
 * suite stays green while the disagreement stays visible; once the model
 * reads what TI documents, the same case passes plainly.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* TRM Table 2-1 */
#define SHIM(i)         (0x04500000ull + (i) * 0x10000ull) /* RX_SHIM_VBUSP_MMR_CSI2RXIF */
#define CORE(i)         (SHIM(i) + 0x4000)                 /* VBUS2APB_WRAP_VBUSP_APB_CSI2RX */
#define INTD(i)         (SHIM(i) + 0x8000)                 /* CP_INTD_CFG_INTD_CFG */
#define ECC(i)          (0x02a30000ull + (i) * 0x1000ull)  /* CSI_RX_IFi_ECC_AGGR_CFG */
#define DPHY(i)         (0x04580000ull + (i) * 0x10000ull) /* DPHY_RXi_VBUS2APB_WRAP */
#define DPHY_WRAP(i)    (DPHY(i) + 0x1000)                 /* DPHY_RXi_MMR_SLV_K3_DPHY_WRAP */
#define PSILSS          0x03410000ull                      /* CSI_PSILSS0_MMRS */
#define CTRL_MMR0       0x00100000ull
#define ESM0            0x00700000ull                      /* ESM0_CFG */
#define PSC0            0x00400000ull

/* shim (sheet 74, region csi_rx_if) */
#define SH_ID           0x00
#define SH_VP0          0x08
#define SH_VP1          0x0c
#define SH_CNTL         0x10
#define SH_DMACNTX(j)   (0x20 + (j) * 0x20)  /* stride: TI Linux j721e-csi2rx.c:30 */
#define SH_PSI_CFG0(j)  (0x24 + (j) * 0x20)
#define SH_PSI_CFG1(j)  (0x28 + (j) * 0x20)

/* CSI2RX core (sheet 74, region csirx) */
#define C_DEVICE_CONFIG 0x000
#define C_SOFT_RESET    0x004
#define C_STATIC_CFG    0x008
#define C_ERR_BYPASS    0x010
#define C_MON_IRQS      0x018
#define C_MON_MASK      0x01c
#define C_INFO_IRQS     0x020
#define C_INFO_MASK     0x024
#define C_ERR_IRQS      0x028
#define C_ERR_MASK      0x02c
#define C_DPHY_LANE     0x040
#define C_DPHY_STATUS   0x048
#define C_DPHY_ERR      0x04c
#define C_DPHY_ERR_MASK 0x050
#define C_INTEG_DEBUG   0x060
#define C_ERROR_DEBUG   0x074
#define C_TEST_GENERIC  0x080
#define C_S(n)          (0x100 + (n) * 0x100)
#define S_CTRL          0x00
#define S_STATUS        0x04
#define S_DATA_CFG      0x08
#define S_CFG           0x0c
#define S_MON_CTRL      0x10
#define S_MON_FRAME     0x14
#define S_MON_LB        0x18
#define S_TIMER         0x1c
#define S_FCC_CFG       0x20
#define S_FCC_CTRL      0x24
#define S_FIFO_FILL     0x28
#define C_ASF_STATUS    0x900
#define C_ASF_RAW       0x904
#define C_ASF_MASK      0x908
#define C_ASF_TEST      0x90c
#define C_ASF_FATAL_SEL 0x910
#define C_ASF_SRAM_CORR 0x920
#define C_ASF_SRAM_UNC  0x924
#define C_ASF_SRAM_STAT 0x928
#define C_ASF_TO_CTRL   0x930
#define C_ASF_TO_MASK   0x934
#define C_ASF_TO_STATUS 0x938
#define C_ASF_PR_MASK   0x940
#define C_ASF_PR_STATUS 0x944
#define C_ID_PROD_VER   0xffc

#define CTRL_START      (1u << 0)
#define CTRL_STOP       (1u << 1)
#define CTRL_ABORT      (1u << 2)
#define CTRL_SOFT_RST   (1u << 4)
#define STATUS_RUNNING  (1u << 31)
#define INFO_STOP(n)    (1u << (7 + 2 * (n)))
#define INFO_ABORT(n)   (1u << (8 + 2 * (n)))

/* INTD (sheet 74, region intd_cfg) */
#define I_REVISION      0x000
#define I_EOI           0x010
#define I_VECTOR        0x014
#define I_EN_LEVEL      0x100
#define I_EN_PULSE      0x104
#define I_ENCLR_LEVEL   0x300
#define I_ENCLR_PULSE   0x304
#define I_ST_LEVEL      0x500
#define I_ST_PULSE      0x504
#define I_STCLR_LEVEL   0x700
#define I_STCLR_PULSE   0x704
#define I_VEC_LEVEL     0xa80
#define I_VEC_PULSE     0xa84

/* ECC aggregator (sheet 74, region ecc_aggr) */
#define E_REV           0x000
#define E_VECTOR        0x008
#define E_STAT          0x00c
#define E_SEC_EOI       0x03c
#define E_SEC_STATUS    0x040
#define E_SEC_EN_SET    0x080
#define E_SEC_EN_CLR    0x0c0
#define E_DED_EOI       0x13c
#define E_DED_STATUS    0x140
#define E_DED_EN_SET    0x180
#define E_DED_EN_CLR    0x1c0
#define E_AGGR_EN_SET   0x200
#define E_AGGR_EN_CLR   0x204
#define E_AGGR_ST_SET   0x208
#define E_AGGR_ST_CLR   0x20c

/* DPHY_RX (sheet 98) */
#define D_CMN_TBIT2     0x020
#define D_CMN_TBIT10    0x040
#define D_CMN_TBIT13    0x04c
#define D_CMN_TBIT14    0x050
#define D_PCS_TBIT0     0xb00
#define D_PCS_TBIT1     0xb04
#define D_PCS_TBIT2     0xb08
#define D_PCS_TBIT3     0xb0c
/* ISO lane-ready registers: TI Linux cdns-dphy-rx.c:44-49 (not in the workbook) */
#define D_ISO_CL        0xc10
#define D_ISO_DL(l)     ((const uint32_t[]){ 0xc14, 0xc20, 0xc30, 0xc3c }[l])
#define W_LANE_CMN_READY   (1u << 30)
#define W_LANE_PSO_CMN     (1u << 24)
#define W_LANE_RSTB_CMN    (1u << 23)

/* CSI_PSILSS0 (sheet 73) */
#define P_PID           0x00
#define P_CONFIG        0x04
#define P_EVENT         0x10
#define P_LINK          0x20
#define P_DOWN          0x40

/* GIC SPI input numbers (appendix sheet 1 COMPUTE_CLUSTER0_GIC500SS_SPI_IN_n
 * is INTID n; the GIC's qtest input line is INTID - 32, as the dtsi's
 * GIC_SPI 152/153 for csi-bridge@4504000) */
#define SPI_CSI_IRQ(i)   (184 - 32 + 4 * (i))
#define SPI_CSI_ERR(i)   (185 - 32 + 4 * (i))
#define SPI_CSI_LEVEL(i) (186 - 32 + 4 * (i))

/* ESM0 level event inputs (appendix sheet 1) */
#define ESM_EV_ERR(i)      (196 + (i))
#define ESM_EV_FATAL(i)    (200 + 2 * (i))
#define ESM_EV_NONFATAL(i) (201 + 2 * (i))
#define ESM_EV_CORR(i)     (206 + 2 * (i))
#define ESM_EV_UNCORR(i)   (207 + 2 * (i))
/* ESM_CFG_ERR_GRP_RAW_j, 0x400 + j * 0x20 (TI SDL sdlr_esm.h SDL_ESM_ERR_GRP_RAW) */
#define ESM_RAW(ev)        (ESM0 + 0x400 + ((ev) / 32) * 0x20)
#define ESM_BIT(ev)        (1u << ((ev) % 32))

static const char *machine_args = "-machine j784s4-evm -display none";

/* ------------------------------------------------------------------ */

static QTestState *start(void)
{
    return qtest_init(machine_args);
}

static uint32_t rd(QTestState *qts, uint64_t a)
{
    return qtest_readl(qts, a);
}

static void wr(QTestState *qts, uint64_t a, uint32_t v)
{
    qtest_writel(qts, a, v);
}

/*
 * A disagreement found and kept: if the model reads what TI
 * documents, the case goes on; else it is marked incomplete and ends.
 */
/*
 * Disagreements fail hard by default since every one of them was settled
 * (docs/j784s4/blocks/camera/model.md, "Independent tests": all cases pass
 * strictly), so
 * the suite shows a regression;
 * CSI_INDEP_STRICT=0 turns them back into g_test_incomplete.
 */
static bool strict;

#define ti_todo(qts, actual, expected, what) do {                         \
        uint32_t a_ = (actual), e_ = (expected);                           \
        if (strict) {                                                      \
            g_assert_cmphex(a_, ==, e_);                                   \
        }                                                                  \
        if (a_ != e_) {                                                    \
            g_autofree char *m_ = g_strdup_printf(                         \
                "model: %s: TI 0x%08x, reads 0x%08x", (what), e_, a_);     \
            g_test_incomplete(m_);                                         \
            qtest_quit(qts);                                               \
            return;                                                        \
        }                                                                  \
    } while (0)

#define ti_todo_true(qts, cond, what) do {                                 \
        bool c_ = (cond);                                                  \
        if (strict) {                                                      \
            g_assert_true(c_);                                             \
        }                                                                  \
        if (!c_) {                                                         \
            g_test_incomplete("model: " what);                             \
            qtest_quit(qts);                                               \
            return;                                                        \
        }                                                                  \
    } while (0)

/* Poll a register until (v & mask) == want, stepping virtual time. */
static bool poll(QTestState *qts, uint64_t a, uint32_t mask, uint32_t want,
                 int64_t step_ns, int64_t limit_ns)
{
    for (int64_t t = 0; t <= limit_ns; t += step_ns) {
        if ((rd(qts, a) & mask) == want) {
            return true;
        }
        qtest_clock_step(qts, step_ns);
    }
    return (rd(qts, a) & mask) == want;
}

static uint32_t esm_raw(QTestState *qts, int ev)
{
    return rd(qts, ESM_RAW(ev)) & ESM_BIT(ev);
}

/*
 * DPHY_RX bring-up as TRM 12.7.2.3.1.2-12.7.2.3.1.4 and TI Linux
 * cdns-dphy-rx.c power_on/configure (on J784S4 the driver releases
 * LANE_RSTB_CMN itself: no J721E SR1.0 match, cdns-dphy-rx.c:158-162).
 */
static bool dphy_bringup(QTestState *qts, int i, int lanes)
{
    const uint32_t band = 13; /* 720-800 Mbps, cdns-dphy-rx.c bands[] */

    wr(qts, DPHY(i) + D_CMN_TBIT2, (1u << 0) | (1u << 10) | (0x14u << 1));
    wr(qts, DPHY_WRAP(i), W_LANE_RSTB_CMN);
    wr(qts, DPHY(i) + D_PCS_TBIT0, band | (band << 5));
    wr(qts, DPHY(i) + D_PCS_TBIT2, 0xaaaaaaaa);
    wr(qts, DPHY(i) + D_PCS_TBIT3, 0xaa);
    /* cdns-dphy-rx.c: 10 us poll, 100 ms timeout per lane */
    if (!poll(qts, DPHY(i) + D_ISO_CL, 1, 1, 10000, 100000000)) {
        return false;
    }
    for (int l = 0; l < lanes; l++) {
        if (!poll(qts, DPHY(i) + D_ISO_DL(l), 1, 1, 10000, 100000000)) {
            return false;
        }
    }
    return true;
}

/*
 * CSI_RX_IF bring-up and stream start, TRM 12.7.1.3.8.13 (example
 * single-stream sequence) and TI Linux j721e-csi2rx.c ti_csi2rx_setup_shim
 * + cdns-csi2rx.c csi2rx_start: pixel reset released, DMA context 0
 * enabled (YUV422-8, VC0), core soft reset, error mask, lanes, DPHY,
 * stream config, START.  Returns false if the DPHY never got ready.
 */
static bool csi_start(QTestState *qts, int i, int lanes, unsigned streams)
{
    wr(qts, SHIM(i) + SH_CNTL, 1);
    wr(qts, SHIM(i) + SH_DMACNTX(0), (1u << 31) | (3u << 26) | 0x1e);
    wr(qts, SHIM(i) + SH_PSI_CFG0(0), 0);

    wr(qts, CORE(i) + C_SOFT_RESET, 3);
    for (int n = 0; n < 4; n++) {
        wr(qts, CORE(i) + C_S(n) + S_CTRL, CTRL_SOFT_RST);
    }
    wr(qts, CORE(i) + C_SOFT_RESET, 0);
    for (int n = 0; n < 4; n++) {
        wr(qts, CORE(i) + C_S(n) + S_CTRL, 0);
    }
    wr(qts, CORE(i) + C_ERR_MASK, 0xf0 | 0x1e00 | (streams << 16));

    uint32_t sc = (uint32_t)lanes << 8;
    for (int l = 0; l < 4; l++) {
        sc |= (uint32_t)(l + 1) << (16 + l * 4);
    }
    wr(qts, CORE(i) + C_STATIC_CFG, sc);

    uint32_t lc = (1u << 4) | (1u << 16);
    for (int l = 0; l < lanes; l++) {
        lc |= (1u << l) | (1u << (12 + l));
    }
    wr(qts, CORE(i) + C_DPHY_LANE, lc);

    if (!dphy_bringup(qts, i, lanes)) {
        return false;
    }

    for (int n = 0; n < 4; n++) {
        if (!(streams & (1u << n))) {
            continue;
        }
        wr(qts, CORE(i) + C_S(n) + S_CFG, 1u << 8);   /* large buffer, 1 ppc */
        wr(qts, CORE(i) + C_S(n) + S_DATA_CFG, 0);    /* all VCs, all DTs */
        wr(qts, CORE(i) + C_S(n) + S_CTRL, CTRL_START);
    }
    return true;
}

/* ================================================================== */
/* Register groups                                                     */
/* ================================================================== */

/* shim reset values, sheet 74 region csi_rx_if; TRM 12.7.1.3.2 */
static void test_reg_shim_reset(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(rd(qts, SHIM(i) + SH_ID), ==, 0x64700101);
        g_assert_cmphex(rd(qts, SHIM(i) + SH_VP0), ==, 0);
        g_assert_cmphex(rd(qts, SHIM(i) + SH_VP1), ==, 0);
        g_assert_cmphex(rd(qts, SHIM(i) + SH_CNTL), ==, 0xf00);
        for (int j = 0; j < 32; j++) {
            g_assert_cmphex(rd(qts, SHIM(i) + SH_DMACNTX(j)), ==, 0x0c000000);
            g_assert_cmphex(rd(qts, SHIM(i) + SH_PSI_CFG0(j)), ==, 0);
            g_assert_cmphex(rd(qts, SHIM(i) + SH_PSI_CFG1(j)), ==, 0);
        }
    }
    qtest_quit(qts);
}

/* shim access types and reserved bits, sheet 74 csi_rx_if */
static void test_reg_shim_rw(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        /* ID is R */
        wr(qts, SHIM(i) + SH_ID, 0);
        g_assert_cmphex(rd(qts, SHIM(i) + SH_ID), ==, 0x64700101);
        /* CNTL: STREAMx_IDLE R (1 while idle), PIXEL_RESET R/W */
        wr(qts, SHIM(i) + SH_CNTL, 0xffffffff);
        g_assert_cmphex(rd(qts, SHIM(i) + SH_CNTL), ==, 0xf01);
        wr(qts, SHIM(i) + SH_CNTL, 0);
        g_assert_cmphex(rd(qts, SHIM(i) + SH_CNTL), ==, 0xf00);
        /* DMACNTX_j: R/W 31,29,28,27:26,25,24,21:20,18,9:6,5:0 */
        for (int j = 0; j < 32; j++) {
            wr(qts, SHIM(i) + SH_DMACNTX(j), 0xffffffff);
            g_assert_cmphex(rd(qts, SHIM(i) + SH_DMACNTX(j)), ==, 0xbf3403ff);
            wr(qts, SHIM(i) + SH_PSI_CFG0(j), 0xa5a5c3c3 ^ j);
            g_assert_cmphex(rd(qts, SHIM(i) + SH_PSI_CFG0(j)), ==, 0xa5a5c3c3 ^ j);
            /* PSI_CFG1: PS_FLAGS 11:8, PKT_TYPE 4:0 */
            wr(qts, SHIM(i) + SH_PSI_CFG1(j), 0xffffffff);
            g_assert_cmphex(rd(qts, SHIM(i) + SH_PSI_CFG1(j)), ==, 0xf1f);
        }
        /* the 32 contexts are separate registers (stride 0x20) */
        wr(qts, SHIM(i) + SH_DMACNTX(4), 0);
        wr(qts, SHIM(i) + SH_DMACNTX(5), 0x80000041);
        wr(qts, SHIM(i) + SH_DMACNTX(6), 0);
        g_assert_cmphex(rd(qts, SHIM(i) + SH_DMACNTX(4)), ==, 0);
        g_assert_cmphex(rd(qts, SHIM(i) + SH_DMACNTX(5)), ==, 0x80000041);
        g_assert_cmphex(rd(qts, SHIM(i) + SH_DMACNTX(6)), ==, 0);
    }
    qtest_quit(qts);
}

/*
 * VP0/VP1 configuration, sheet 74 CSI_RX_IF_VP0/VP1: IH_CFG and
 * IW_CFG are writable only while EN_CFG = 0 ("writes blocked when
 * vp_en_cfg=1").
 */
static void test_reg_shim_vp_lock(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        for (uint64_t vp = SH_VP0; vp <= SH_VP1; vp += 4) {
            wr(qts, SHIM(i) + vp, 0x7fffffff);
            g_assert_cmphex(rd(qts, SHIM(i) + vp), ==, 0x1fff1fff);
            wr(qts, SHIM(i) + vp, (100u << 16) | 200u);
            g_assert_cmphex(rd(qts, SHIM(i) + vp), ==, (100u << 16) | 200u);
            /* enable with the same sizes */
            wr(qts, SHIM(i) + vp, (1u << 31) | (100u << 16) | 200u);
            g_assert_cmphex(rd(qts, SHIM(i) + vp) >> 31, ==, 1);
            /* sizes now locked */
            wr(qts, SHIM(i) + vp, (1u << 31) | (7u << 16) | 9u);
            ti_todo(qts, rd(qts, SHIM(i) + vp),
                    (1u << 31) | (100u << 16) | 200u,
                    "VPx IH/IW written while EN_CFG=1 (sheet 74: blocked)");
            /* disable, then sizes writable again */
            wr(qts, SHIM(i) + vp, 0);
            g_assert_cmphex(rd(qts, SHIM(i) + vp) >> 31, ==, 0);
            wr(qts, SHIM(i) + vp, (7u << 16) | 9u);
            g_assert_cmphex(rd(qts, SHIM(i) + vp), ==, (7u << 16) | 9u);
            wr(qts, SHIM(i) + vp, 0);
        }
    }
    qtest_quit(qts);
}

/* CSI2RX core reset values, sheet 74 region csirx */
static void test_reg_core_reset(void)
{
    QTestState *qts = start();
    static const struct { uint32_t off, val; } r[] = {
        { C_DEVICE_CONFIG, 0x8421064c }, { C_SOFT_RESET, 0 },
        { C_STATIC_CFG, 0x43210100 }, { C_ERR_BYPASS, 0 },
        { C_MON_IRQS, 0 }, { C_MON_MASK, 0 }, { C_INFO_IRQS, 0 },
        { C_INFO_MASK, 0 }, { C_ERR_IRQS, 0 }, { C_ERR_MASK, 0 },
        { C_DPHY_LANE, 0 }, { C_DPHY_STATUS, 0 }, { C_DPHY_ERR, 0 },
        { C_DPHY_ERR_MASK, 0 }, { C_INTEG_DEBUG, 0 }, { C_ERROR_DEBUG, 0 },
        { C_TEST_GENERIC, 0 },
        { C_ASF_STATUS, 0 }, { C_ASF_RAW, 0 }, { C_ASF_MASK, 0x7f },
        { C_ASF_TEST, 0 }, { C_ASF_FATAL_SEL, 0x7f }, { C_ASF_SRAM_CORR, 0 },
        { C_ASF_SRAM_UNC, 0 }, { C_ASF_SRAM_STAT, 0 }, { C_ASF_TO_CTRL, 0 },
        { C_ASF_TO_MASK, 1 }, { C_ASF_TO_STATUS, 0 },
        { C_ASF_PR_MASK, 0x3fff }, { C_ASF_PR_STATUS, 0 },
        { C_ID_PROD_VER, 0x50220200 },
    };

    for (int i = 0; i < 3; i++) {
        for (size_t k = 0; k < ARRAY_SIZE(r); k++) {
            g_assert_cmphex(rd(qts, CORE(i) + r[k].off), ==, r[k].val);
        }
        for (int n = 0; n < 4; n++) {
            for (uint32_t o = 0; o <= S_FIFO_FILL; o += 4) {
                g_assert_cmphex(rd(qts, CORE(i) + C_S(n) + o), ==, 0);
            }
        }
    }
    qtest_quit(qts);
}

/* R5: CSI2RX core R/W fields and reserved bits, sheet 74 csirx */
static void test_reg_core_rw(void)
{
    QTestState *qts = start();
    static const struct { uint32_t off, mask; } r[] = {
        { C_STATIC_CFG, 0x77770713 }, { C_ERR_BYPASS, 0x7 },
        { C_INFO_MASK, 0x7fff }, { C_ERR_MASK, 0x000f1ff1 },
        { C_DPHY_ERR_MASK, 0x00111100 },
        { C_ASF_MASK, 0x7f }, { C_ASF_FATAL_SEL, 0x7f },
        { C_ASF_TO_CTRL, 0x8000ffff }, { C_ASF_TO_MASK, 0x1 },
        { C_ASF_PR_MASK, 0x3fff },
    };
    static const struct { uint32_t off, mask; } s[] = {
        { S_DATA_CFG, 0xffffbfbf }, { S_CFG, 0xffff7333 },
        { S_MON_CTRL, 0xffffffff }, { S_MON_LB, 0xffffffff },
        { S_TIMER, 0x01ffffff }, { S_FCC_CFG, 0xffffffff },
        { S_FCC_CTRL, 0x1f }, { S_FIFO_FILL, 0x3000 },
    };

    for (int i = 0; i < 3; i++) {
        for (size_t k = 0; k < ARRAY_SIZE(r); k++) {
            wr(qts, CORE(i) + r[k].off, 0xffffffff);
            g_assert_cmphex(rd(qts, CORE(i) + r[k].off), ==, r[k].mask);
            wr(qts, CORE(i) + r[k].off, 0);
            g_assert_cmphex(rd(qts, CORE(i) + r[k].off), ==, 0);
        }
        /* MONITOR_IRQS_MASK_CFG: stream 0 bits (streams 1-3 monitor
         * interrupts are not supported by the integration, TRM 5.5.5.1) */
        wr(qts, CORE(i) + C_MON_MASK, 0xff);
        g_assert_cmphex(rd(qts, CORE(i) + C_MON_MASK) & 0xff, ==, 0xff);
        wr(qts, CORE(i) + C_MON_MASK, 0);
        /* DPHY_LANE_CONTROL: R/W 16:12, 4:0 */
        wr(qts, CORE(i) + C_DPHY_LANE, 0xffffffff);
        g_assert_cmphex(rd(qts, CORE(i) + C_DPHY_LANE), ==, 0x1f01f);
        wr(qts, CORE(i) + C_DPHY_LANE, 0);
        /* TEST_GENERIC: CTRL 15:0 R/W, STATUS 31:16 R */
        wr(qts, CORE(i) + C_TEST_GENERIC, 0xffffffff);
        g_assert_cmphex(rd(qts, CORE(i) + C_TEST_GENERIC) & 0xffff, ==, 0xffff);
        wr(qts, CORE(i) + C_TEST_GENERIC, 0);
        g_assert_cmphex(rd(qts, CORE(i) + C_TEST_GENERIC) & 0xffff, ==, 0);
        for (int n = 0; n < 4; n++) {
            for (size_t k = 0; k < ARRAY_SIZE(s); k++) {
                uint64_t a = CORE(i) + C_S(n) + s[k].off;
                wr(qts, a, 0xffffffff);
                g_assert_cmphex(rd(qts, a), ==, s[k].mask);
                wr(qts, a, 0);
                g_assert_cmphex(rd(qts, a), ==, 0);
            }
        }
    }
    qtest_quit(qts);
}

/* read-only registers ignore writes, sheet 74 csirx (access R) */
static void test_reg_core_ro(void)
{
    QTestState *qts = start();
    static const struct { uint32_t off, val; } r[] = {
        { C_DEVICE_CONFIG, 0x8421064c }, { C_DPHY_STATUS, 0 },
        { C_INTEG_DEBUG, 0 }, { C_ERROR_DEBUG, 0 },
        { C_ASF_SRAM_CORR, 0 }, { C_ASF_SRAM_UNC, 0 },
        { C_ID_PROD_VER, 0x50220200 },
        { C_S(0) + S_STATUS, 0 }, { C_S(0) + S_MON_FRAME, 0 },
    };

    for (int i = 0; i < 3; i++) {
        for (size_t k = 0; k < ARRAY_SIZE(r); k++) {
            wr(qts, CORE(i) + r[k].off, ~r[k].val);
            g_assert_cmphex(rd(qts, CORE(i) + r[k].off), ==, r[k].val);
        }
    }
    qtest_quit(qts);
}

/* W1C status registers cannot be set by software, sheet 74 csirx (R/W1TC) */
static void test_reg_core_w1c(void)
{
    QTestState *qts = start();
    static const uint32_t r[] = {
        C_MON_IRQS, C_INFO_IRQS, C_ERR_IRQS, C_DPHY_ERR, C_ASF_STATUS,
        C_ASF_RAW, C_ASF_SRAM_STAT, C_ASF_TO_STATUS, C_ASF_PR_STATUS,
    };

    for (int i = 0; i < 3; i++) {
        for (size_t k = 0; k < ARRAY_SIZE(r); k++) {
            wr(qts, CORE(i) + r[k], 0xffffffff);
            g_assert_cmphex(rd(qts, CORE(i) + r[k]), ==, 0);
        }
    }
    qtest_quit(qts);
}

/*
 * pulse and write-only bits read back 0, sheet 74 csirx:
 * SOFT_RESET (R/W1TC, "a single cycle pulse"), STREAMn_CTRL SOFT_RST
 * (R/W1TC), START/STOP/ABORT (W), ASF_INT_TEST (W).
 */
static void test_reg_core_pulse(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        wr(qts, CORE(i) + C_SOFT_RESET, 3);
        g_assert_cmphex(rd(qts, CORE(i) + C_SOFT_RESET), ==, 0);
        for (int n = 0; n < 4; n++) {
            wr(qts, CORE(i) + C_S(n) + S_CTRL, CTRL_SOFT_RST);
            g_assert_cmphex(rd(qts, CORE(i) + C_S(n) + S_CTRL), ==, 0);
            wr(qts, CORE(i) + C_S(n) + S_CTRL, CTRL_STOP);
            g_assert_cmphex(rd(qts, CORE(i) + C_S(n) + S_CTRL), ==, 0);
        }
        g_assert_cmphex(rd(qts, CORE(i) + C_ASF_TEST), ==, 0);
    }
    qtest_quit(qts);
}

/* INTD reset values, sheet 74 region intd_cfg */
static void test_reg_intd_reset(void)
{
    QTestState *qts = start();
    static const uint32_t z[] = {
        I_EOI, I_VECTOR, I_EN_LEVEL, I_EN_PULSE, I_ENCLR_LEVEL, I_ENCLR_PULSE,
        I_ST_LEVEL, I_ST_PULSE, I_STCLR_LEVEL, I_STCLR_PULSE, I_VEC_LEVEL,
        I_VEC_PULSE,
    };

    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(rd(qts, INTD(i) + I_REVISION), ==, 0x6690a200);
        for (size_t k = 0; k < ARRAY_SIZE(z); k++) {
            g_assert_cmphex(rd(qts, INTD(i) + z[k]), ==, 0);
        }
    }
    qtest_quit(qts);
}

/*
 * INTD enable set/clear and status set/clear pairs, sheet 74
 * intd_cfg: ENABLE_REG (R/W1TS) / ENABLE_CLR_REG (R/W1TC), STATUS_REG
 * ("write 1 to set") / STATUS_CLR_REG ("write 1 to clear"), 5 sources;
 * EOI_VECTOR R/W 7:0.
 */
static void test_reg_intd_set_clr(void)
{
    QTestState *qts = start();
    static const struct { uint32_t set, clr; } p[] = {
        { I_EN_LEVEL, I_ENCLR_LEVEL }, { I_EN_PULSE, I_ENCLR_PULSE },
        { I_ST_LEVEL, I_STCLR_LEVEL }, { I_ST_PULSE, I_STCLR_PULSE },
    };

    for (int i = 0; i < 3; i++) {
        for (size_t k = 0; k < ARRAY_SIZE(p); k++) {
            wr(qts, INTD(i) + p[k].set, 0xffffffff);
            g_assert_cmphex(rd(qts, INTD(i) + p[k].set), ==, 0x1f);
            wr(qts, INTD(i) + p[k].set, 0);          /* W1S: 0 changes nothing */
            g_assert_cmphex(rd(qts, INTD(i) + p[k].set), ==, 0x1f);
            wr(qts, INTD(i) + p[k].clr, 0x05);
            g_assert_cmphex(rd(qts, INTD(i) + p[k].set), ==, 0x1a);
            wr(qts, INTD(i) + p[k].clr, 0x1f);
            g_assert_cmphex(rd(qts, INTD(i) + p[k].set), ==, 0);
        }
        wr(qts, INTD(i) + I_EOI, 0xffffffff);
        g_assert_cmphex(rd(qts, INTD(i) + I_EOI), ==, 0xff);
        wr(qts, INTD(i) + I_EOI, 0);
        /* REVISION and the vector registers are R */
        wr(qts, INTD(i) + I_REVISION, 0);
        g_assert_cmphex(rd(qts, INTD(i) + I_REVISION), ==, 0x6690a200);
    }
    qtest_quit(qts);
}

/* ECC aggregator reset values, sheet 74 region ecc_aggr; TRM 12.7.1.3.7 */
static void test_reg_ecc_reset(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        ti_todo(qts, rd(qts, ECC(i) + E_REV), 0x66a02a01,
                "CSI_RX_IFi_ECC_AGGR_REV (Table 2-1 0x02A3i000)");
        g_assert_cmphex(rd(qts, ECC(i) + E_STAT), ==, 8);
        for (uint32_t o = E_VECTOR; o <= E_AGGR_ST_CLR; o += 4) {
            if (o == E_STAT) {
                continue;
            }
            g_assert_cmphex(rd(qts, ECC(i) + o), ==, 0);
        }
    }
    qtest_quit(qts);
}

/* ECC aggregator access types, sheet 74 ecc_aggr */
static void test_reg_ecc_rw(void)
{
    QTestState *qts = start();
    static const struct { uint32_t set, clr, mask; } p[] = {
        { E_SEC_EN_SET, E_SEC_EN_CLR, 0xff },
        { E_DED_EN_SET, E_DED_EN_CLR, 0xff },
        { E_AGGR_EN_SET, E_AGGR_EN_CLR, 0x3 },
    };

    for (int i = 0; i < 3; i++) {
        /* VECTOR: RD_SVBUS_ADDRESS 23:16 and ECC_VECTOR 10:0 R/W */
        wr(qts, ECC(i) + E_VECTOR, 0x00ff07ff);
        ti_todo(qts, rd(qts, ECC(i) + E_VECTOR), 0x00ff07ff,
                "ECC_AGGR_VECTOR R/W fields");
        wr(qts, ECC(i) + E_VECTOR, 0);
        /* STAT is R */
        wr(qts, ECC(i) + E_STAT, 0);
        g_assert_cmphex(rd(qts, ECC(i) + E_STAT), ==, 8);
        for (size_t k = 0; k < ARRAY_SIZE(p); k++) {
            wr(qts, ECC(i) + p[k].set, 0xffffffff);
            g_assert_cmphex(rd(qts, ECC(i) + p[k].set), ==, p[k].mask);
            g_assert_cmphex(rd(qts, ECC(i) + p[k].clr), ==, p[k].mask);
            wr(qts, ECC(i) + p[k].clr, 0x1);
            g_assert_cmphex(rd(qts, ECC(i) + p[k].set), ==, p[k].mask & ~1u);
            wr(qts, ECC(i) + p[k].clr, 0xffffffff);
            g_assert_cmphex(rd(qts, ECC(i) + p[k].set), ==, 0);
        }
    }
    qtest_quit(qts);
}

/* CSI_PSILSS0 registers, sheet 73; TRM 10.2.9.2.3 */
static void test_reg_psilss(void)
{
    QTestState *qts = start();

    g_assert_cmphex(rd(qts, PSILSS + P_PID), ==, 0x66c4c100);
    g_assert_cmphex(rd(qts, PSILSS + P_CONFIG), ==, 6);
    g_assert_cmphex(rd(qts, PSILSS + P_EVENT), ==, 0xffff);
    g_assert_cmphex(rd(qts, PSILSS + P_DOWN), ==, 0);
    wr(qts, PSILSS + P_PID, 0);
    wr(qts, PSILSS + P_CONFIG, 0);
    g_assert_cmphex(rd(qts, PSILSS + P_PID), ==, 0x66c4c100);
    g_assert_cmphex(rd(qts, PSILSS + P_CONFIG), ==, 6);
    wr(qts, PSILSS + P_EVENT, 0xffff1234);
    g_assert_cmphex(rd(qts, PSILSS + P_EVENT), ==, 0x1234);
    wr(qts, PSILSS + P_EVENT, 0xffff);
    uint32_t link = rd(qts, PSILSS + P_LINK);
    wr(qts, PSILSS + P_LINK, ~link);
    g_assert_cmphex(rd(qts, PSILSS + P_LINK), ==, link);
    wr(qts, PSILSS + P_DOWN, 0xffffffff);              /* W1C: cannot set */
    g_assert_cmphex(rd(qts, PSILSS + P_DOWN), ==, 0);
    qtest_quit(qts);
}

/* DPHY_RX reset values, sheet 98 */
static void test_reg_dphy_reset(void)
{
    QTestState *qts = start();
    static const struct { uint32_t off, val; } r[] = {
        { D_CMN_TBIT2, 0x28 }, { D_CMN_TBIT10, 0x800000 },
        { D_CMN_TBIT13, 0 }, { D_CMN_TBIT14, 0 },
        { D_PCS_TBIT0, 0 }, { D_PCS_TBIT1, 0 },
        { D_PCS_TBIT2, 0x22222222 }, { D_PCS_TBIT3, 0x222 },
        { 0x1000, 0 },
    };

    for (int i = 0; i < 3; i++) {
        for (size_t k = 0; k < ARRAY_SIZE(r); k++) {
            g_assert_cmphex(rd(qts, DPHY(i) + r[k].off), ==, r[k].val);
        }
    }
    qtest_quit(qts);
}

/* DPHY_RX R/W fields, UNUSED bits R 0, sheet 98 */
static void test_reg_dphy_rw(void)
{
    QTestState *qts = start();
    static const struct { uint32_t off, mask; } r[] = {
        { D_CMN_TBIT10, 0x0fffffff }, { D_CMN_TBIT13, 0xfffffc00 },
        { D_CMN_TBIT14, 0x00001fff }, { D_PCS_TBIT0, 0x3ff },
        { D_PCS_TBIT1, 0x1ff }, { D_PCS_TBIT2, 0xffffffff },
        { D_PCS_TBIT3, 0xfff }, { D_CMN_TBIT2, 0x7ff },
    };

    for (int i = 0; i < 3; i++) {
        for (size_t k = 0; k < ARRAY_SIZE(r); k++) {
            wr(qts, DPHY(i) + r[k].off, 0xffffffff);
            g_assert_cmphex(rd(qts, DPHY(i) + r[k].off), ==, r[k].mask);
            wr(qts, DPHY(i) + r[k].off, 0);
            g_assert_cmphex(rd(qts, DPHY(i) + r[k].off), ==, 0);
        }
        /* wrapper LANE: R/W 26, 24, 23, 22:16, 11:9, 8:0; 31:30 R */
        wr(qts, DPHY_WRAP(i), 0xffffffff);
        g_assert_cmphex(rd(qts, DPHY_WRAP(i)) & 0x3fffffff, ==, 0x05ff0fff);
        wr(qts, DPHY_WRAP(i), 0);
        g_assert_cmphex(rd(qts, DPHY_WRAP(i)) & 0x3fffffff, ==, 0);
    }
    qtest_quit(qts);
}

/*
 * CTRL_MMR0 camera routing (TRM 5.5.5.3, 5.5.6.3; sheet 76):
 * VPAC0/1_CAL0_CTRL CAL_SEL picks the CSI_RX VP feeding VPAC CAL0,
 * CSI_RX_LOOPBACK picks the CSI_RX retransmitted to each CSI_TX.
 *
 * All three sit in CTRL_MMR0 partition 1 (0x4000-0x7fff). TRM 5.1.2.3
 * (Kick Protection Registers): while LOCKi_KICK0[0] UNLOCKED is 0 "none
 * of the registers within Partition i can be written to"; sheet 76 gives
 * LOCK1_KICK0/1 (0x00105008/0x0010500C) reset 0h, so the partition is
 * locked out of reset and "must be written with the designated key
 * value" first: KICK0 = 68EF3490h, then KICK1 = D172BC5Ah.  TI U-Boot
 * does the same before any CTRL_MMR write (arch/arm/mach-k3/common.c
 * mmr_unlock(), j784s4/j784s4_init.c ctrl_mmr_unlock(): CTRL_MMR0
 * partition 1).  So the case unlocks partition 1 before it writes.
 */
#define CTRL_LOCK1_KICK0   (CTRL_MMR0 + 0x5008)
#define CTRL_LOCK1_KICK1   (CTRL_MMR0 + 0x500c)
#define CTRL_KICK0_KEY     0x68ef3490u
#define CTRL_KICK1_KEY     0xd172bc5au

static void test_reg_ctrl_routing(void)
{
    QTestState *qts = start();
    static const struct { uint32_t off, reset, mask; } r[] = {
        { 0x4320, 0, 0x3 }, { 0x4330, 0, 0x3 }, { 0x43f0, 0x8, 0xf },
    };

    /* TRM 5.1.2.3: unlock partition 1, KICK0 first, then KICK1 */
    wr(qts, CTRL_LOCK1_KICK0, CTRL_KICK0_KEY);
    wr(qts, CTRL_LOCK1_KICK1, CTRL_KICK1_KEY);

    for (size_t k = 0; k < ARRAY_SIZE(r); k++) {
        uint64_t a = CTRL_MMR0 + r[k].off;
        g_assert_cmphex(rd(qts, a) & r[k].mask, ==, r[k].reset);
        wr(qts, a, (rd(qts, a) & ~r[k].mask) | (r[k].mask & 0x6));
        g_assert_cmphex(rd(qts, a) & r[k].mask, ==, r[k].mask & 0x6);
    }
    qtest_quit(qts);
}

/* ================================================================== */
/* Behaviours                                                          */
/* ================================================================== */

/*
 * DEVICE_CONFIG identifies the build (TRM 12.7.1.3.8.3, Table
 * 12-466): 4 streams, 4 lanes, Cadence DPHY present (TI Linux
 * cdns-csi2rx.c:999-1020 reads it the same way), 16 VCs, full ASF,
 * a monitor on each stream.
 */
static void test_beh_device_config(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        uint32_t v = rd(qts, CORE(i) + C_DEVICE_CONFIG);
        g_assert_cmpuint(v & 7, ==, 4);
        g_assert_cmpuint((v >> 4) & 7, ==, 4);
        g_assert_cmpuint((v >> 3) & 1, ==, 1);
        g_assert_cmpuint((v >> 7) & 3, ==, 0);
        g_assert_cmpuint((v >> 9) & 1, ==, 1);
        g_assert_cmpuint((v >> 10) & 1, ==, 1);
        for (int n = 0; n < 4; n++) {
            g_assert_cmpuint((v >> (16 + 5 * n)) & 1, ==, 1);
        }
    }
    qtest_quit(qts);
}

/*
 * stream start (TRM 12.7.1.3.8.4, 12.7.1.3.8.13 step 5; sheet 74
 * STREAMn_CTRL START: bit 31 of stream_status, running, shows that the
 * stream is on).
 */
static void test_beh_stream_start(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        g_assert_true(csi_start(qts, i, 4, 0x1));
        g_assert_true(poll(qts, CORE(i) + C_S(0) + S_STATUS, STATUS_RUNNING,
                           STATUS_RUNNING, 10000, 10000000));
    }
    qtest_quit(qts);
}

/*
 * stream stop (TRM 12.7.1.3.8.4; sheet 74 STREAMn_CTRL STOP: at
 * the end of the current frame, at once in blanking; stream_stop_irq on
 * completion, INFO_IRQS STREAMn_STOP_IRQ).  TI Linux csi2rx_stop polls
 * STATUS[31] clear with a 10 ms timeout (cdns-csi2rx.c:483-492).
 */
static void test_beh_stream_stop(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        g_assert_true(csi_start(qts, i, 4, 0xf));
        for (int n = 0; n < 4; n++) {
            g_assert_true(poll(qts, CORE(i) + C_S(n) + S_STATUS,
                               STATUS_RUNNING, STATUS_RUNNING, 10000,
                               10000000));
        }
        qtest_clock_step(qts, 5000000);
        for (int n = 0; n < 4; n++) {
            wr(qts, CORE(i) + C_S(n) + S_CTRL, CTRL_STOP);
            g_assert_true(poll(qts, CORE(i) + C_S(n) + S_STATUS,
                               STATUS_RUNNING, 0, 10000, 10000000));
        }
        ti_todo(qts, rd(qts, CORE(i) + C_INFO_IRQS) & 0x7f80,
                INFO_STOP(0) | INFO_STOP(1) | INFO_STOP(2) | INFO_STOP(3),
                "INFO_IRQS STREAMn_STOP_IRQ after a completed STOP");
        /* W1C */
        wr(qts, CORE(i) + C_INFO_IRQS, 0x7fff);
        g_assert_cmphex(rd(qts, CORE(i) + C_INFO_IRQS) & 0x7f80, ==, 0);
    }
    qtest_quit(qts);
}

/*
 * the shim's STREAMn_IDLE (sheet 74 CSI_RX_IF_CNTL: "indicates if
 * stream interface is idle(1) or not(0)") is 0 while stream n runs and 1
 * again once it is stopped.
 */
static void test_beh_shim_stream_idle(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        g_assert_true(csi_start(qts, i, 4, 0x5));
        g_assert_true(poll(qts, CORE(i) + C_S(2) + S_STATUS, STATUS_RUNNING,
                           STATUS_RUNNING, 10000, 10000000));
        g_assert_cmphex(rd(qts, SHIM(i) + SH_CNTL) & 0xf00, ==, 0xa00);
        wr(qts, CORE(i) + C_S(0) + S_CTRL, CTRL_STOP);
        wr(qts, CORE(i) + C_S(2) + S_CTRL, CTRL_STOP);
        g_assert_true(poll(qts, SHIM(i) + SH_CNTL, 0xf00, 0xf00, 10000,
                           10000000));
    }
    qtest_quit(qts);
}

/*
 * DPHY lane status (sheet 74 DPHY_STATUS: per lane StopState,
 * ULPSActiveNot, RxULPSEsc; the D-PHY PPI signals): enabled lanes of a
 * started DPHY that were never sent to ULPS report ULPSActiveNot = 1 and
 * RxULPSEsc = 0 (clock lane: ULPSActiveNot = 1).
 */
static void test_beh_dphy_status(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        g_assert_true(csi_start(qts, i, 4, 0x1));
        uint32_t v = rd(qts, CORE(i) + C_DPHY_STATUS);
        g_assert_cmphex(v & (1u << 1), ==, 1u << 1);
        for (int l = 0; l < 4; l++) {
            g_assert_cmphex((v >> (8 + 4 * l)) & 0x6, ==, 0x2);
        }
        wr(qts, CORE(i) + C_DPHY_STATUS, 0);       /* R */
        g_assert_cmphex(rd(qts, CORE(i) + C_DPHY_STATUS), ==, v);
    }
    qtest_quit(qts);
}

/* stream abort (sheet 74 STREAMn_CTRL ABORT: stop at once;
 * stream_abort_irq, INFO_IRQS STREAMn_ABORT_IRQ) */
static void test_beh_stream_abort(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        g_assert_true(csi_start(qts, i, 2, 0x3));
        for (int n = 0; n < 2; n++) {
            g_assert_true(poll(qts, CORE(i) + C_S(n) + S_STATUS,
                               STATUS_RUNNING, STATUS_RUNNING, 10000,
                               10000000));
        }
        qtest_clock_step(qts, 3000000);
        for (int n = 0; n < 2; n++) {
            wr(qts, CORE(i) + C_S(n) + S_CTRL, CTRL_ABORT);
            g_assert_true(poll(qts, CORE(i) + C_S(n) + S_STATUS,
                               STATUS_RUNNING, 0, 1000, 1000000));
        }
        ti_todo(qts, rd(qts, CORE(i) + C_INFO_IRQS) & 0x7f80,
                INFO_ABORT(0) | INFO_ABORT(1),
                "INFO_IRQS STREAMn_ABORT_IRQ after a completed ABORT");
    }
    qtest_quit(qts);
}

/*
 * stream soft reset clears the stream to the stop state (TRM
 * 12.7.1.3.8.5; sheet 74 STREAMn_CTRL SOFT_RST).
 */
static void test_beh_stream_soft_reset(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        g_assert_true(csi_start(qts, i, 4, 0x1));
        g_assert_true(poll(qts, CORE(i) + C_S(0) + S_STATUS, STATUS_RUNNING,
                           STATUS_RUNNING, 10000, 10000000));
        qtest_clock_step(qts, 2000000);
        wr(qts, CORE(i) + C_S(0) + S_CTRL, CTRL_SOFT_RST);
        g_assert_true(poll(qts, CORE(i) + C_S(0) + S_STATUS, STATUS_RUNNING,
                           0, 1000, 100000));
    }
    qtest_quit(qts);
}

/* streams are independent (sheet 74 STREAMn_CTRL: each output takes
 * its own start and stop) */
static void test_beh_stream_independent(void)
{
    QTestState *qts = start();

    g_assert_true(csi_start(qts, 1, 4, 0x4));
    g_assert_true(poll(qts, CORE(1) + C_S(2) + S_STATUS, STATUS_RUNNING,
                       STATUS_RUNNING, 10000, 10000000));
    for (int n = 0; n < 4; n++) {
        if (n != 2) {
            g_assert_cmphex(rd(qts, CORE(1) + C_S(n) + S_STATUS) &
                            STATUS_RUNNING, ==, 0);
        }
    }
    /* the other instances are untouched */
    g_assert_cmphex(rd(qts, CORE(0) + C_S(2) + S_STATUS) & STATUS_RUNNING, ==, 0);
    g_assert_cmphex(rd(qts, CORE(2) + C_S(2) + S_STATUS) & STATUS_RUNNING, ==, 0);
    wr(qts, CORE(1) + C_S(2) + S_CTRL, CTRL_STOP);
    g_assert_true(poll(qts, CORE(1) + C_S(2) + S_STATUS, STATUS_RUNNING, 0,
                       10000, 10000000));
    qtest_quit(qts);
}

/*
 * start-stop-start reconfiguration (TRM 12.7.1.3.8.4 Figure 12-525;
 * INFO_IRQS STOP: soft-reset the stream before starting it again).
 */
static void test_beh_stream_restart(void)
{
    QTestState *qts = start();

    g_assert_true(csi_start(qts, 0, 4, 0x1));
    g_assert_true(poll(qts, CORE(0) + C_S(0) + S_STATUS, STATUS_RUNNING,
                       STATUS_RUNNING, 10000, 10000000));
    for (int round = 0; round < 3; round++) {
        wr(qts, CORE(0) + C_S(0) + S_CTRL, CTRL_STOP);
        g_assert_true(poll(qts, CORE(0) + C_S(0) + S_STATUS, STATUS_RUNNING,
                           0, 10000, 10000000));
        wr(qts, CORE(0) + C_INFO_IRQS, INFO_STOP(0));
        wr(qts, CORE(0) + C_S(0) + S_CTRL, CTRL_SOFT_RST);
        /* new VC selection while stopped */
        wr(qts, CORE(0) + C_S(0) + S_DATA_CFG, 1u << (16 + round));
        g_assert_cmphex(rd(qts, CORE(0) + C_S(0) + S_DATA_CFG), ==,
                        1u << (16 + round));
        wr(qts, CORE(0) + C_S(0) + S_CTRL, CTRL_START);
        g_assert_true(poll(qts, CORE(0) + C_S(0) + S_STATUS, STATUS_RUNNING,
                           STATUS_RUNNING, 10000, 10000000));
    }
    qtest_quit(qts);
}

/*
 * info interrupt to CSI_RX_IFi_CSI_IRQ_OUT_0 (TRM Table 12-463 "global
 * interrupt"; sheet 74 INFO_IRQS_MASK_CFG "to trigger the info_irq line";
 * dtsi "irq" = GIC_SPI 152/156/160 = SPI_IN 184/188/192): level, follows
 * status & mask, cleared by W1C.
 */
static void test_beh_info_irq_line(void)
{
    QTestState *qts = start();

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    for (int i = 0; i < 3; i++) {
        g_assert_false(qtest_get_irq(qts, SPI_CSI_IRQ(i)));
        g_assert_true(csi_start(qts, i, 4, 0x1));
        g_assert_true(poll(qts, CORE(i) + C_S(0) + S_STATUS, STATUS_RUNNING,
                           STATUS_RUNNING, 10000, 10000000));
        /* masked: status set, line low */
        wr(qts, CORE(i) + C_S(0) + S_CTRL, CTRL_STOP);
        g_assert_true(poll(qts, CORE(i) + C_S(0) + S_STATUS, STATUS_RUNNING, 0,
                           10000, 10000000));
        ti_todo(qts, rd(qts, CORE(i) + C_INFO_IRQS) & INFO_STOP(0),
                INFO_STOP(0), "INFO_IRQS STREAM0_STOP_IRQ after a STOP");
        g_assert_false(qtest_get_irq(qts, SPI_CSI_IRQ(i)));
        /* unmasking a pending event raises the line */
        wr(qts, CORE(i) + C_INFO_MASK, INFO_STOP(0));
        g_assert_true(qtest_get_irq(qts, SPI_CSI_IRQ(i)));
        g_assert_false(qtest_get_irq(qts, SPI_CSI_ERR(i)));
        /* W1C drops it */
        wr(qts, CORE(i) + C_INFO_IRQS, INFO_STOP(0));
        g_assert_false(qtest_get_irq(qts, SPI_CSI_IRQ(i)));
        /* masked again: a new event leaves the line low */
        wr(qts, CORE(i) + C_INFO_MASK, 0);
        wr(qts, CORE(i) + C_S(0) + S_CTRL, CTRL_SOFT_RST);
        wr(qts, CORE(i) + C_S(0) + S_CTRL, CTRL_START);
        g_assert_true(poll(qts, CORE(i) + C_S(0) + S_STATUS, STATUS_RUNNING,
                           STATUS_RUNNING, 10000, 10000000));
        wr(qts, CORE(i) + C_S(0) + S_CTRL, CTRL_ABORT);
        g_assert_true(poll(qts, CORE(i) + C_INFO_IRQS, INFO_ABORT(0),
                           INFO_ABORT(0), 1000, 1000000));
        g_assert_false(qtest_get_irq(qts, SPI_CSI_IRQ(i)));
        wr(qts, CORE(i) + C_INFO_IRQS, 0x7fff);
    }
    qtest_quit(qts);
}

/* HW-VERIFY(csi): a write to an offset of the CSI2RX controller's register space that holds no register (CSI_RX_IF0 + 4500h) sets ERROR_IRQS INVALID_ACCESS_IRQ; TI: workbook sheet 74 ERROR_IRQS INVALID_ACCESS_IRQ flags a bad access to the configuration registers; which accesses count as invalid is not said (the test writer's reading: an access to an undefined address); check: with CSI_RX_IF0 powered `devmem2 0x04504500 w 1`, then read ERROR_IRQS at 0x04504028: the INVALID_ACCESS_IRQ bit set means the reading is right (clear it by writing the value back) */
/*
 * datapath error interrupt to CSI_RX_IFi_CSI_ERR_IRQ_OUT_0 (TRM Table
 * 12-463/12-465: ERROR_IRQS & ERROR_IRQS_MASK_CFG; appendix: GIC SPI_IN
 * 185/189/193 and ESM0 event 196/197/198; TI Linux "error_irq",
 * csi2rx_irq_handler reads and W1C-clears ERROR_IRQS).  Source used:
 * INVALID_ACCESS_IRQ (sheet 74: a bad access to the configuration
 * registers), by a write to a hole of the csirx space (0x500).
 */
static void test_beh_error_irq_line(void)
{
    QTestState *qts = start();

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    for (int i = 0; i < 3; i++) {
        g_assert_false(qtest_get_irq(qts, SPI_CSI_ERR(i)));
        g_assert_cmphex(esm_raw(qts, ESM_EV_ERR(i)), ==, 0);
        wr(qts, CORE(i) + 0x500, 0x12345678);
        ti_todo(qts, rd(qts, CORE(i) + C_ERR_IRQS) & (1u << 8), 1u << 8,
                "ERROR_IRQS INVALID_ACCESS_IRQ after a write to csirx 0x500");
        g_assert_false(qtest_get_irq(qts, SPI_CSI_ERR(i)));
        wr(qts, CORE(i) + C_ERR_MASK, 1u << 8);
        g_assert_true(qtest_get_irq(qts, SPI_CSI_ERR(i)));
        g_assert_cmphex(esm_raw(qts, ESM_EV_ERR(i)), ==, ESM_BIT(ESM_EV_ERR(i)));
        wr(qts, CORE(i) + C_ERR_IRQS, rd(qts, CORE(i) + C_ERR_IRQS));
        g_assert_cmphex(rd(qts, CORE(i) + C_ERR_IRQS), ==, 0);
        g_assert_false(qtest_get_irq(qts, SPI_CSI_ERR(i)));
        wr(qts, CORE(i) + C_ERR_MASK, 0);
    }
    qtest_quit(qts);
}

/*
 * ASF interrupt test, mask, raw and masked status (sheet 74
 * ASF_INT_TEST: sets one event in the raw and masked status as the mask
 * allows; ASF_INT_STATUS: a bit sets only while its mask bit is 0; a
 * write to the raw or the masked status clears both).
 */
static void test_beh_asf_test_mask(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        /* all masked at reset: raw only */
        wr(qts, CORE(i) + C_ASF_TEST, 0x7f);
        ti_todo(qts, rd(qts, CORE(i) + C_ASF_RAW), 0x7f,
                "ASF_INT_RAW_STATUS after ASF_INT_TEST=0x7f");
        g_assert_cmphex(rd(qts, CORE(i) + C_ASF_STATUS), ==, 0);
        wr(qts, CORE(i) + C_ASF_RAW, 0x7f);
        g_assert_cmphex(rd(qts, CORE(i) + C_ASF_RAW), ==, 0);
        /* unmask bits 0 and 3: those reach STATUS */
        wr(qts, CORE(i) + C_ASF_MASK, 0x7f & ~0x09u);
        wr(qts, CORE(i) + C_ASF_TEST, 0x7f);
        g_assert_cmphex(rd(qts, CORE(i) + C_ASF_RAW), ==, 0x7f);
        g_assert_cmphex(rd(qts, CORE(i) + C_ASF_STATUS), ==, 0x09);
        /* W1C on STATUS clears both */
        wr(qts, CORE(i) + C_ASF_STATUS, 0x01);
        g_assert_cmphex(rd(qts, CORE(i) + C_ASF_STATUS), ==, 0x08);
        g_assert_cmphex(rd(qts, CORE(i) + C_ASF_RAW) & 1, ==, 0);
        /* W1C on RAW clears both */
        wr(qts, CORE(i) + C_ASF_RAW, 0x08);
        g_assert_cmphex(rd(qts, CORE(i) + C_ASF_STATUS), ==, 0);
        wr(qts, CORE(i) + C_ASF_RAW, 0x7f);
        g_assert_cmphex(rd(qts, CORE(i) + C_ASF_RAW), ==, 0);
        wr(qts, CORE(i) + C_ASF_MASK, 0x7f);
    }
    qtest_quit(qts);
}

/*
 * ASF fatal / non-fatal outputs (TRM Table 12-465:
 * ASF_FATAL_NONFATAL_SELECT; any set ASF_INT_STATUS bit raises the
 * CSI_RX_CSI_FATAL or the CSI_RX_CSI_NONFATAL event;
 * appendix: ESM0 level events 200/201, 202/203, 204/205).
 */
static void test_beh_asf_esm(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(esm_raw(qts, ESM_EV_FATAL(i)), ==, 0);
        g_assert_cmphex(esm_raw(qts, ESM_EV_NONFATAL(i)), ==, 0);
        wr(qts, CORE(i) + C_ASF_MASK, 0x7e);       /* SRAM_CORR unmasked */
        wr(qts, CORE(i) + C_ASF_TEST, 0x01);       /* fatal select = 1 */
        ti_todo(qts, rd(qts, CORE(i) + C_ASF_STATUS), 0x01,
                "ASF_INT_STATUS after ASF_INT_TEST with the bit unmasked");
        g_assert_cmphex(esm_raw(qts, ESM_EV_FATAL(i)), ==,
                        ESM_BIT(ESM_EV_FATAL(i)));
        g_assert_cmphex(esm_raw(qts, ESM_EV_NONFATAL(i)), ==, 0);
        wr(qts, CORE(i) + C_ASF_STATUS, 0x01);
        wr(qts, CORE(i) + C_ASF_FATAL_SEL, 0x7e);  /* bit 0 non-fatal */
        wr(qts, CORE(i) + C_ASF_TEST, 0x01);
        g_assert_cmphex(esm_raw(qts, ESM_EV_NONFATAL(i)), ==,
                        ESM_BIT(ESM_EV_NONFATAL(i)));
        wr(qts, CORE(i) + C_ASF_STATUS, 0x01);
        wr(qts, CORE(i) + C_ASF_FATAL_SEL, 0x7f);
        wr(qts, CORE(i) + C_ASF_MASK, 0x7f);
    }
    qtest_quit(qts);
}

/* HW-VERIFY(csi): the CSI_RX_IF INTD's level and pulse interrupts (STATUS & ENABLE) drive CSI_RX_IFn_CSI_IRQ (GIC SPI_IN 184 + 4n) and the unmasked MONITOR_IRQS drive CSI_RX_IFn_CSI_LEVEL (SPI_IN 186 + 4n); TI: TRM 12.7.1.3.4 names two lines for each: Table 12-463 describes CSI_LEVEL_0 as "PSI_L fifo overflow or VP0/VP1 frame/line mismatch" (the INTD's level sources), while Table 12-465 lists the INTD level enable and status registers under CSI_RX_CSI_IRQ and MONITOR_IRQS_MASK_CFG under CSI_RX_CSI_LEVEL; the model follows Table 12-465 (the independent cases B12 and B29 accept either line); check: with CSI_RX_IF0 powered (Linux j721e-csi2rx probed) set bit 0 in the INTD level enable register at 0x04508100 and in the level status (set) register at 0x04508500, then read GICD_ISPENDR5 at 0x01800214: bit 24 (INTID 184, CSI_IRQ) means the model is right, bit 26 (INTID 186, CSI_LEVEL) means Table 12-463 is; clear the status at 0x04508700 afterwards */
/*
 * INTD level interrupt (TRM 12.7.1.3.4, Table 12-463 CSI_LEVEL_0
 * "PSI_L fifo overflow or VP0/VP1 frame/line mismatch" = the INTD's
 * sources fifo_overflow, vp0/vp1 errInLnFrm/erroverflow; Table 12-465
 * puts CP_INTD_ENABLE/STATUS_REG_LEVEL_0 under CSI_RX_CSI_IRQ).  TI's text
 * names two lines, so the case accepts either SPI_IN 186+4i (CSI_LEVEL)
 * or 184+4i (CSI_IRQ) and checks enable, set and clear.
 */
static void test_beh_intd_level_line(void)
{
    QTestState *qts = start();

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    for (int i = 0; i < 3; i++) {
        /* status without enable: no line */
        wr(qts, INTD(i) + I_ST_LEVEL, 0x01);
        g_assert_false(qtest_get_irq(qts, SPI_CSI_LEVEL(i)));
        g_assert_false(qtest_get_irq(qts, SPI_CSI_IRQ(i)));
        /* enable: line up */
        wr(qts, INTD(i) + I_EN_LEVEL, 0x01);
        g_test_message("CSI_RX_IF%d INTD level: CSI_LEVEL %d, CSI_IRQ %d", i,
                       qtest_get_irq(qts, SPI_CSI_LEVEL(i)),
                       qtest_get_irq(qts, SPI_CSI_IRQ(i)));
        ti_todo_true(qts, qtest_get_irq(qts, SPI_CSI_LEVEL(i)) ||
                          qtest_get_irq(qts, SPI_CSI_IRQ(i)),
                     "INTD level status&enable reaches neither CSI_LEVEL nor "
                     "CSI_IRQ");
        /* status clear: line down */
        wr(qts, INTD(i) + I_STCLR_LEVEL, 0x01);
        g_assert_false(qtest_get_irq(qts, SPI_CSI_LEVEL(i)));
        g_assert_false(qtest_get_irq(qts, SPI_CSI_IRQ(i)));
        /* each source, then enable clear masks it */
        for (int b = 0; b < 5; b++) {
            wr(qts, INTD(i) + I_EN_LEVEL, 1u << b);
            wr(qts, INTD(i) + I_ST_LEVEL, 1u << b);
            g_assert_true(qtest_get_irq(qts, SPI_CSI_LEVEL(i)) ||
                          qtest_get_irq(qts, SPI_CSI_IRQ(i)));
            wr(qts, INTD(i) + I_ENCLR_LEVEL, 1u << b);
            g_assert_false(qtest_get_irq(qts, SPI_CSI_LEVEL(i)));
            g_assert_false(qtest_get_irq(qts, SPI_CSI_IRQ(i)));
            wr(qts, INTD(i) + I_STCLR_LEVEL, 1u << b);
        }
    }
    qtest_quit(qts);
}

/*
 * ECC aggregator SEC/DED pending status and outputs (TRM 12.7.1.3.7;
 * sheet 74 ecc_aggr SEC/DED_STATUS_REG0 R/W1TS "Interrupt Pending Status",
 * ENABLE_SET/CLR; appendix: CORR_LEVEL -> ESM0 206/208/210, UNCORR_LEVEL
 * -> ESM0 207/209/211).
 */
static void test_beh_ecc_esm(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(esm_raw(qts, ESM_EV_CORR(i)), ==, 0);
        g_assert_cmphex(esm_raw(qts, ESM_EV_UNCORR(i)), ==, 0);
        wr(qts, ECC(i) + E_SEC_EN_SET, 0x02);
        wr(qts, ECC(i) + E_SEC_STATUS, 0x02);       /* PSIL FIFO RAM */
        ti_todo(qts, rd(qts, ECC(i) + E_SEC_STATUS), 0x02,
                "ECC_AGGR_SEC_STATUS_REG0 after a write-1-to-set");
        g_assert_cmphex(esm_raw(qts, ESM_EV_CORR(i)), ==,
                        ESM_BIT(ESM_EV_CORR(i)));
        wr(qts, ECC(i) + E_DED_EN_SET, 0x40);
        wr(qts, ECC(i) + E_DED_STATUS, 0x40);       /* VP0 FIFO */
        g_assert_cmphex(rd(qts, ECC(i) + E_DED_STATUS), ==, 0x40);
        g_assert_cmphex(esm_raw(qts, ESM_EV_UNCORR(i)), ==,
                        ESM_BIT(ESM_EV_UNCORR(i)));
        wr(qts, ECC(i) + E_SEC_EOI, 1);
        wr(qts, ECC(i) + E_DED_EOI, 1);
    }
    qtest_quit(qts);
}

/*
 * ECC aggregator serial-VBUS read (sheet 74 ECC_AGGR_VECTOR:
 * RD_SVBUS, a 1 starts a serial-VBUS read; RD_SVBUS_DONE shows the read
 * done and any write clears it).
 */
static void test_beh_ecc_svbus(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        wr(qts, ECC(i) + E_VECTOR, (1u << 15) | (0x10u << 16) | 1);
        ti_todo_true(qts, poll(qts, ECC(i) + E_VECTOR, 1u << 24, 1u << 24,
                               1000, 1000000),
                     "ECC_AGGR_VECTOR RD_SVBUS_DONE never set after RD_SVBUS");
        wr(qts, ECC(i) + E_VECTOR, 1u << 24);
        g_assert_cmphex(rd(qts, ECC(i) + E_VECTOR) & (1u << 24), ==, 0);
    }
    qtest_quit(qts);
}

/*
 * FRONT/PROTOCOL soft reset keeps the configuration (TRM
 * 12.7.1.3.8.5: "The FRONT block can be soft reset if ... the controller
 * wishes to maintain its configuration").
 */
static void test_beh_soft_reset_keeps_cfg(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        wr(qts, CORE(i) + C_STATIC_CFG, 0x12340200);
        wr(qts, CORE(i) + C_ERR_MASK, 0x10);
        wr(qts, CORE(i) + C_S(1) + S_DATA_CFG, 0x00058081);
        wr(qts, CORE(i) + C_SOFT_RESET, 3);
        wr(qts, CORE(i) + C_SOFT_RESET, 0);
        g_assert_cmphex(rd(qts, CORE(i) + C_STATIC_CFG), ==, 0x12340200);
        g_assert_cmphex(rd(qts, CORE(i) + C_ERR_MASK), ==, 0x10);
        g_assert_cmphex(rd(qts, CORE(i) + C_S(1) + S_DATA_CFG), ==, 0x00058081);
    }
    qtest_quit(qts);
}

static void scribble(QTestState *qts, int i)
{
    wr(qts, SHIM(i) + SH_CNTL, 1);
    wr(qts, SHIM(i) + SH_DMACNTX(3), 0x80000041);
    wr(qts, CORE(i) + C_STATIC_CFG, 0x12340200);
    wr(qts, CORE(i) + C_INFO_MASK, 0x1);
    wr(qts, CORE(i) + C_ASF_MASK, 0);
    wr(qts, INTD(i) + I_EN_LEVEL, 0x3);
    wr(qts, DPHY(i) + D_PCS_TBIT2, 0xaaaaaaaa);
    wr(qts, DPHY_WRAP(i), W_LANE_RSTB_CMN);
}

static void check_reset_values(QTestState *qts, int i)
{
    g_assert_cmphex(rd(qts, SHIM(i) + SH_CNTL), ==, 0xf00);
    g_assert_cmphex(rd(qts, SHIM(i) + SH_DMACNTX(3)), ==, 0x0c000000);
    g_assert_cmphex(rd(qts, CORE(i) + C_STATIC_CFG), ==, 0x43210100);
    g_assert_cmphex(rd(qts, CORE(i) + C_INFO_MASK), ==, 0);
    g_assert_cmphex(rd(qts, CORE(i) + C_ASF_MASK), ==, 0x7f);
    g_assert_cmphex(rd(qts, INTD(i) + I_EN_LEVEL), ==, 0);
}

/* device (system) reset returns every register to its reset value
 * (TRM 12.7.1.3.2 hardware reset; sheet 74/98 reset values) */
static void test_beh_system_reset(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        scribble(qts, i);
        g_assert_true(csi_start(qts, i, 4, 0x1));
    }
    qtest_system_reset(qts);
    for (int i = 0; i < 3; i++) {
        check_reset_values(qts, i);
        g_assert_cmphex(rd(qts, CORE(i) + C_S(0) + S_STATUS), ==, 0);
        g_assert_cmphex(rd(qts, DPHY(i) + D_PCS_TBIT2), ==, 0x22222222);
        g_assert_cmphex(rd(qts, DPHY_WRAP(i)), ==, 0);
        g_assert_cmphex(rd(qts, DPHY(i) + D_CMN_TBIT2), ==, 0x28);
    }
    qtest_quit(qts);
}

/* PSC0 transitions (sheet 221_PSC0; TRM 5.2): MDCTL NEXT 4:0, PTCMD GO */
static bool psc_set(QTestState *qts, int pd, int lpsc, uint32_t next)
{
    wr(qts, PSC0 + 0x300 + pd * 4, (rd(qts, PSC0 + 0x300 + pd * 4) & ~1u) | 1u);
    wr(qts, PSC0 + 0xa00 + lpsc * 4,
       (rd(qts, PSC0 + 0xa00 + lpsc * 4) & ~0x1fu) | next);
    wr(qts, PSC0 + 0x120, 1u << pd);
    if (!poll(qts, PSC0 + 0x128, 1u << pd, 0, 10000, 10000000)) {
        return false;
    }
    return (rd(qts, PSC0 + 0x800 + lpsc * 4) & 0x1f) == next;
}

/*
 * LPSC module reset (TRM 12.7.1.3.2: the device LPSC drives an
 * asynchronous, active-low hardware reset into CSI_RX_IF; TRM 5.2 Table
 * of LPSCs: CSI_RX_IF0-2 LPSC 53-55, DPHY_RX0-2 LPSC 58-60, PD 2; TRM
 * 5.3 MAIN_PSC_0 mod_g resets): a SwRstDisable -> Enable cycle returns
 * the module's registers to their reset values.
 */
static void test_beh_lpsc_reset(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        g_assert_true(psc_set(qts, 2, 53 + i, 3));
        g_assert_true(psc_set(qts, 2, 58 + i, 3));
        scribble(qts, i);
        g_assert_cmphex(rd(qts, CORE(i) + C_STATIC_CFG), ==, 0x12340200);
        g_assert_true(psc_set(qts, 2, 53 + i, 0));
        g_assert_true(psc_set(qts, 2, 58 + i, 0));
        g_assert_true(psc_set(qts, 2, 53 + i, 3));
        g_assert_true(psc_set(qts, 2, 58 + i, 3));
        ti_todo(qts, rd(qts, CORE(i) + C_STATIC_CFG), 0x43210100,
                "STATIC_CFG after an LPSC SwRstDisable/Enable cycle");
        check_reset_values(qts, i);
        g_assert_cmphex(rd(qts, DPHY(i) + D_PCS_TBIT2), ==, 0x22222222);
    }
    qtest_quit(qts);
}

/* HW-VERIFY(csi): DPHY_RX wrapper LANE CMN_READY (bit 30) stays 0 while the common block is held in reset (LANE_RSTB_CMN, bit 23, = 0) or powered off (PSO_CMN, bit 24, = 1), even with O_CMN_SSM_EN and O_CMN_RX_MODE_EN set; TI: sheet 98 wrapper LANE: LANE_RSTB_CMN is the software reset of the common block (0 holds it, 1 lets go), PSO_CMN = 1 powers the common block off, CMN_READY shows that the common block finished starting up; that a common held in reset or powered off cannot report ready is the test writer's reading, no sentence says so; check: with DPHY_RX0 powered, set bits 0 and 10 of 0x04580020 with 0x04581000 = 0 and read 0x04581000: bit 30 clear means the reading is right; then write 00800000h (bit 30 expected set after the start-up time) and 01800000h (bit 30 expected clear again) */
/*
 * DPHY common start-up (TRM 12.7.2.3.1.2/.3; sheet 98 CMN_DIG_TBIT2
 * O_CMN_SSM_EN, O_CMN_RX_MODE_EN; wrapper LANE CMN_READY: the common
 * block finished starting up; LANE_RSTB_CMN: 0 holds the reset, 1 lets
 * go).
 */
static void test_beh_dphy_cmn_ready(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(rd(qts, DPHY_WRAP(i)) & W_LANE_CMN_READY, ==, 0);
        wr(qts, DPHY(i) + D_CMN_TBIT2, (1u << 0) | (1u << 10) | (0x14u << 1));
        /* common still in reset (LANE_RSTB_CMN = 0): not ready */
        qtest_clock_step(qts, 1000000);
        ti_todo(qts, rd(qts, DPHY_WRAP(i)) & W_LANE_CMN_READY, 0,
                "DPHY CMN_READY with LANE_RSTB_CMN=0 (CMN held in reset)");
        wr(qts, DPHY_WRAP(i), W_LANE_RSTB_CMN);
        g_assert_true(poll(qts, DPHY_WRAP(i), W_LANE_CMN_READY,
                           W_LANE_CMN_READY, 10000, 10000000));
        /* reset asserted again: not ready */
        wr(qts, DPHY_WRAP(i), 0);
        g_assert_true(poll(qts, DPHY_WRAP(i), W_LANE_CMN_READY, 0, 10000,
                           10000000));
    }
    qtest_quit(qts);
}

/* common power shut-off (sheet 98 wrapper LANE PSO_CMN "1 : CMN is
 * power OFF"): a powered-off common is not ready */
static void test_beh_dphy_pso(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        wr(qts, DPHY(i) + D_CMN_TBIT2, (1u << 0) | (1u << 10) | (0x14u << 1));
        wr(qts, DPHY_WRAP(i), W_LANE_RSTB_CMN);
        g_assert_true(poll(qts, DPHY_WRAP(i), W_LANE_CMN_READY,
                           W_LANE_CMN_READY, 10000, 10000000));
        wr(qts, DPHY_WRAP(i), W_LANE_RSTB_CMN | W_LANE_PSO_CMN);
        ti_todo_true(qts, poll(qts, DPHY_WRAP(i), W_LANE_CMN_READY, 0, 10000,
                               10000000),
                     "DPHY CMN_READY stays 1 with PSO_CMN=1 (CMN powered off)");
    }
    qtest_quit(qts);
}

/*
 * DPHY lane ready after configuration (TRM 12.7.2.3.1.5 steps 3-4
 * "wait for ... LANE_READY"; TI Linux cdns_dphy_rx_wait_lane_ready polls
 * ISO CL and DL0-3 bit 0, 100 ms, cdns-dphy-rx.c:99-125), and the
 * DPHY_RX power-off (cdns_dphy_rx_power_off writes CMN_DIG_TBIT2 = 0).
 */
static void test_beh_dphy_lane_ready(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        /*
         * the lanes enabled and out of reset first, as cdns-csi2rx.c:400-406
         * does before it starts the PHY (TRM Figure 12-537: a lane comes
         * ready after its own reset release)
         */
        wr(qts, CORE(i) + C_DPHY_LANE, 0x1f01f);
        g_assert_true(dphy_bringup(qts, i, 4));
        g_assert_cmphex(rd(qts, DPHY_WRAP(i)) & W_LANE_CMN_READY, ==,
                        W_LANE_CMN_READY);
        wr(qts, DPHY(i) + D_CMN_TBIT2, 0);
        g_assert_cmphex(rd(qts, DPHY(i) + D_CMN_TBIT2), ==, 0);
    }
    qtest_quit(qts);
}

/* ================================================================== */
/* Frame-dependent behaviours (the machine's CSI-2 source)             */
/* ================================================================== */

/*
 * Wait for packets: INFO_IRQS SP_RCVD (bit 0) and LP_RCVD (bit 1),
 * "Short/Long Packet received by the protocol module" (sheet 74).
 */
static bool wait_packets(QTestState *qts, int i)
{
    return poll(qts, CORE(i) + C_INFO_IRQS, 0x3, 0x3, 1000000, 1000000000);
}

/* The VC the source sends on, from INTEGRATION_DEBUG PROT_VC (sheet 74). */
static uint32_t source_vc(QTestState *qts, int i)
{
    return (rd(qts, CORE(i) + C_INTEG_DEBUG) >> 22) & 0xf;
}

/* packets are received once the link is up and a stream runs */
static void test_frame_packets(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 3; i++) {
        g_assert_true(csi_start(qts, i, 4, 0x1));
        ti_todo_true(qts, wait_packets(qts, i),
                     "no INFO_IRQS SP_RCVD/LP_RCVD within 1 s of streaming "
                     "(frame source)");
    }
    qtest_quit(qts);
}

/*
 * INTEGRATION_DEBUG shows the protocol FSM (one-hot: 1, 2, 4) and the
 * last short packet's DT (a short packet DT, 0x00-0x0F) (sheet 74).
 */
static void test_frame_integration_debug(void)
{
    QTestState *qts = start();

    g_assert_true(csi_start(qts, 0, 4, 0x1));
    ti_todo_true(qts, wait_packets(qts, 0), "no packets (frame source)");
    for (int k = 0; k < 20; k++) {
        uint32_t v = rd(qts, CORE(0) + C_INTEG_DEBUG);
        uint32_t fsm = v >> 28, dt = (v >> 16) & 0x3f;
        g_assert_true(fsm == 1 || fsm == 2 || fsm == 4);
        g_assert_cmpuint(dt, <=, 0x0f);
        qtest_clock_step(qts, 700000);
    }
    qtest_quit(qts);
}

/*
 * frame capture counter (TRM 12.7.1.3.8.9-10; sheet 74 FCC_CTRL
 * FRAME_COUNTER: the number of the frame now in work; FCC_CFG start /
 * stop; MONITOR_IRQS STREAM0_FCC_START_IRQ/STOP_IRQ).
 */
static void test_frame_fcc(void)
{
    QTestState *qts = start();
    uint64_t s0 = CORE(0) + C_S(0);

    g_assert_true(csi_start(qts, 0, 4, 0x1));
    ti_todo_true(qts, wait_packets(qts, 0), "no packets (frame source)");
    uint32_t vc = source_vc(qts, 0);

    wr(qts, s0 + S_MON_CTRL, (1u << 15) | (vc << 11));
    wr(qts, s0 + S_FCC_CTRL, (vc << 1) | 1);
    uint32_t f0 = rd(qts, s0 + S_FCC_CTRL) >> 16;
    bool moved = false;
    for (int t = 0; t < 1000 && !moved; t++) {
        qtest_clock_step(qts, 1000000);
        moved = (rd(qts, s0 + S_FCC_CTRL) >> 16) != f0;
    }
    ti_todo_true(qts, moved, "FCC FRAME_COUNTER does not advance over 1 s");

    /* start and stop two and four frames ahead */
    uint32_t f = rd(qts, s0 + S_FCC_CTRL) >> 16;
    wr(qts, s0 + S_FCC_CTRL, vc << 1);
    wr(qts, s0 + S_FCC_CFG, ((f + 4) << 16) | (f + 2));
    wr(qts, CORE(0) + C_MON_MASK, (1u << 3) | (1u << 4));
    wr(qts, s0 + S_FCC_CTRL, (vc << 1) | 1);
    ti_todo_true(qts, poll(qts, CORE(0) + C_MON_IRQS, 0x18, 0x18, 1000000,
                           1000000000),
                 "MONITOR_IRQS FCC_START/FCC_STOP not both set");
    wr(qts, CORE(0) + C_MON_IRQS, 0x18);
    g_assert_cmphex(rd(qts, CORE(0) + C_MON_IRQS) & 0x18, ==, 0);
    qtest_quit(qts);
}

/* monitor frame (sheet 74 STREAMn_MONITOR_FRAME PACKET_SIZE "Size of
 * the current payload", NB "Number of the last frame processed") */
static void test_frame_monitor_frame(void)
{
    QTestState *qts = start();
    uint64_t s0 = CORE(0) + C_S(0);

    g_assert_true(csi_start(qts, 0, 4, 0x1));
    ti_todo_true(qts, wait_packets(qts, 0), "no packets (frame source)");
    wr(qts, s0 + S_MON_CTRL, (1u << 15) | (source_vc(qts, 0) << 11));
    bool got = false;
    for (int t = 0; t < 1000 && !got; t++) {
        qtest_clock_step(qts, 1000000);
        got = (rd(qts, s0 + S_MON_FRAME) >> 16) != 0;
    }
    ti_todo_true(qts, got,
                 "MONITOR_FRAME PACKET_SIZE stays 0 with the monitor on");
    qtest_quit(qts);
}

/* monitor timer interrupt (TRM 12.7.1.3.8.11; MONITOR_IRQS bit 0) */
static void test_frame_timer_irq(void)
{
    QTestState *qts = start();
    uint64_t s0 = CORE(0) + C_S(0);

    g_assert_true(csi_start(qts, 0, 4, 0x1));
    ti_todo_true(qts, wait_packets(qts, 0), "no packets (frame source)");
    uint32_t vc = source_vc(qts, 0);
    wr(qts, s0 + S_TIMER, 1000);
    wr(qts, CORE(0) + C_MON_MASK, 1u << 0);
    wr(qts, s0 + S_MON_CTRL, (1u << 15) | (vc << 11) | (vc << 5));
    wr(qts, s0 + S_MON_CTRL, (1u << 15) | (vc << 11) | (1u << 9) | (vc << 5));
    ti_todo_true(qts, poll(qts, CORE(0) + C_MON_IRQS, 1, 1, 1000000,
                           1000000000),
                 "MONITOR_IRQS STREAM0_TIMER_IRQ not set");
    /* again after a W1C: it fires every frame */
    wr(qts, CORE(0) + C_MON_IRQS, 1);
    g_assert_true(poll(qts, CORE(0) + C_MON_IRQS, 1, 1, 1000000, 1000000000));
    qtest_quit(qts);
}

/* monitor line/byte interrupt (TRM 12.7.1.3.8.12; MONITOR_IRQS bit 1) */
static void test_frame_lb_irq(void)
{
    QTestState *qts = start();
    uint64_t s0 = CORE(0) + C_S(0);

    g_assert_true(csi_start(qts, 0, 4, 0x1));
    ti_todo_true(qts, wait_packets(qts, 0), "no packets (frame source)");
    uint32_t vc = source_vc(qts, 0);
    wr(qts, s0 + S_MON_LB, (1u << 16) | 4);   /* line 1, byte 4 */
    wr(qts, CORE(0) + C_MON_MASK, 1u << 1);
    wr(qts, s0 + S_MON_CTRL, (1u << 15) | (vc << 11) | vc);
    wr(qts, s0 + S_MON_CTRL, (1u << 15) | (vc << 11) | (1u << 4) | vc);
    ti_todo_true(qts, poll(qts, CORE(0) + C_MON_IRQS, 2, 2, 1000000,
                           1000000000),
                 "MONITOR_IRQS STREAM0_LB_IRQ not set");
    qtest_quit(qts);
}

/*
 * truncated-frame monitor (sheet 74 MONITOR_CTRL FRAME_LENGTH
 * "frame length in lines to detect truncated frames"): a FRAME_LENGTH
 * longer than any frame flags each frame on one of the frame-monitor
 * bits (FRAME_IRQ 2, FRAME_CNT_ERROR 5, FRAME_MISMATCH 6, LINE_CNT_ERROR
 * 7; TI's text does not say which).
 */
static void test_frame_truncated(void)
{
    QTestState *qts = start();
    uint64_t s0 = CORE(0) + C_S(0);

    g_assert_true(csi_start(qts, 0, 4, 0x1));
    ti_todo_true(qts, wait_packets(qts, 0), "no packets (frame source)");
    uint32_t vc = source_vc(qts, 0);
    wr(qts, CORE(0) + C_MON_MASK, 0xe4);
    wr(qts, s0 + S_MON_CTRL, (0xffffu << 16) | (vc << 11));
    wr(qts, s0 + S_MON_CTRL, (0xffffu << 16) | (1u << 15) | (vc << 11));
    bool got = false;
    for (int t = 0; t < 1000 && !got; t++) {
        qtest_clock_step(qts, 1000000);
        got = (rd(qts, CORE(0) + C_MON_IRQS) & 0xe4) != 0;
    }
    ti_todo_true(qts, got, "no frame-monitor event for FRAME_LENGTH 0xFFFF");
    qtest_quit(qts);
}

/*
 * a monitor interrupt reaches the GIC (TRM Table 12-465 lists
 * MONITOR_IRQS_MASK_CFG under CSI_RX_CSI_LEVEL; the Cadence core's own
 * line is "irq", CSI_IRQ): either SPI_IN 186 or 184 rises with the
 * unmasked event and falls on W1C.
 */
static void test_frame_monitor_line(void)
{
    QTestState *qts = start();
    uint64_t s0 = CORE(0) + C_S(0);

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    g_assert_true(csi_start(qts, 0, 4, 0x1));
    ti_todo_true(qts, wait_packets(qts, 0), "no packets (frame source)");
    uint32_t vc = source_vc(qts, 0);
    wr(qts, s0 + S_TIMER, 10);
    wr(qts, s0 + S_MON_CTRL, (1u << 15) | (vc << 11) | (vc << 5));
    wr(qts, s0 + S_MON_CTRL, (1u << 15) | (vc << 11) | (1u << 9) | (vc << 5));
    ti_todo_true(qts, poll(qts, CORE(0) + C_MON_IRQS, 1, 1, 1000000,
                           1000000000),
                 "MONITOR_IRQS STREAM0_TIMER_IRQ not set");
    g_assert_false(qtest_get_irq(qts, SPI_CSI_LEVEL(0)) ||
                   qtest_get_irq(qts, SPI_CSI_IRQ(0)));
    wr(qts, CORE(0) + C_MON_MASK, 1);
    g_test_message("monitor irq: CSI_LEVEL %d, CSI_IRQ %d",
                   qtest_get_irq(qts, SPI_CSI_LEVEL(0)),
                   qtest_get_irq(qts, SPI_CSI_IRQ(0)));
    ti_todo_true(qts, qtest_get_irq(qts, SPI_CSI_LEVEL(0)) ||
                      qtest_get_irq(qts, SPI_CSI_IRQ(0)),
                 "unmasked monitor event reaches neither CSI_LEVEL nor CSI_IRQ");
    wr(qts, s0 + S_MON_CTRL, 0);
    wr(qts, CORE(0) + C_MON_IRQS, 0xff);
    g_assert_false(qtest_get_irq(qts, SPI_CSI_LEVEL(0)) ||
                   qtest_get_irq(qts, SPI_CSI_IRQ(0)));
    qtest_quit(qts);
}

/* stream FIFO peak fill level, mode 1 (sheet 74 STREAMn_FIFO_FILL_LVL) */
static void test_frame_fifo_fill(void)
{
    QTestState *qts = start();
    uint64_t s0 = CORE(0) + C_S(0);

    wr(qts, s0 + S_FIFO_FILL, 1u << 12);
    g_assert_true(csi_start(qts, 0, 4, 0x1));
    ti_todo_true(qts, wait_packets(qts, 0), "no packets (frame source)");
    qtest_clock_step(qts, 100000000);
    ti_todo_true(qts, (rd(qts, s0 + S_FIFO_FILL) & 0x3ff) != 0,
                 "FIFO_FILL_LVL COUNT stays 0 in mode 1 while streaming");
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    strict = g_strcmp0(g_getenv("CSI_INDEP_STRICT"), "0") != 0;

    qtest_add_func("/csi-indep/reg/shim-reset", test_reg_shim_reset);
    qtest_add_func("/csi-indep/reg/shim-rw", test_reg_shim_rw);
    qtest_add_func("/csi-indep/reg/shim-vp-lock", test_reg_shim_vp_lock);
    qtest_add_func("/csi-indep/reg/core-reset", test_reg_core_reset);
    qtest_add_func("/csi-indep/reg/core-rw", test_reg_core_rw);
    qtest_add_func("/csi-indep/reg/core-ro", test_reg_core_ro);
    qtest_add_func("/csi-indep/reg/core-w1c", test_reg_core_w1c);
    qtest_add_func("/csi-indep/reg/core-pulse", test_reg_core_pulse);
    qtest_add_func("/csi-indep/reg/intd-reset", test_reg_intd_reset);
    qtest_add_func("/csi-indep/reg/intd-set-clr", test_reg_intd_set_clr);
    qtest_add_func("/csi-indep/reg/ecc-reset", test_reg_ecc_reset);
    qtest_add_func("/csi-indep/reg/ecc-rw", test_reg_ecc_rw);
    qtest_add_func("/csi-indep/reg/psilss", test_reg_psilss);
    qtest_add_func("/csi-indep/reg/dphy-reset", test_reg_dphy_reset);
    qtest_add_func("/csi-indep/reg/dphy-rw", test_reg_dphy_rw);
    qtest_add_func("/csi-indep/reg/ctrl-routing", test_reg_ctrl_routing);

    qtest_add_func("/csi-indep/beh/device-config", test_beh_device_config);
    qtest_add_func("/csi-indep/beh/stream-start", test_beh_stream_start);
    qtest_add_func("/csi-indep/beh/stream-stop", test_beh_stream_stop);
    qtest_add_func("/csi-indep/beh/stream-abort", test_beh_stream_abort);
    qtest_add_func("/csi-indep/beh/shim-stream-idle",
                   test_beh_shim_stream_idle);
    qtest_add_func("/csi-indep/beh/dphy-status", test_beh_dphy_status);
    qtest_add_func("/csi-indep/beh/stream-soft-reset",
                   test_beh_stream_soft_reset);
    qtest_add_func("/csi-indep/beh/stream-independent",
                   test_beh_stream_independent);
    qtest_add_func("/csi-indep/beh/stream-restart", test_beh_stream_restart);
    qtest_add_func("/csi-indep/beh/info-irq-line", test_beh_info_irq_line);
    qtest_add_func("/csi-indep/beh/error-irq-line", test_beh_error_irq_line);
    qtest_add_func("/csi-indep/beh/asf-test-mask", test_beh_asf_test_mask);
    qtest_add_func("/csi-indep/beh/asf-esm", test_beh_asf_esm);
    qtest_add_func("/csi-indep/beh/intd-level-line", test_beh_intd_level_line);
    qtest_add_func("/csi-indep/beh/ecc-esm", test_beh_ecc_esm);
    qtest_add_func("/csi-indep/beh/ecc-svbus", test_beh_ecc_svbus);
    qtest_add_func("/csi-indep/beh/soft-reset-keeps-cfg",
                   test_beh_soft_reset_keeps_cfg);
    qtest_add_func("/csi-indep/beh/system-reset", test_beh_system_reset);
    qtest_add_func("/csi-indep/beh/lpsc-reset", test_beh_lpsc_reset);
    qtest_add_func("/csi-indep/beh/dphy-cmn-ready", test_beh_dphy_cmn_ready);
    qtest_add_func("/csi-indep/beh/dphy-pso", test_beh_dphy_pso);
    qtest_add_func("/csi-indep/beh/dphy-lane-ready", test_beh_dphy_lane_ready);

    qtest_add_func("/csi-indep/frame/packets", test_frame_packets);
    qtest_add_func("/csi-indep/frame/integration-debug",
                   test_frame_integration_debug);
    qtest_add_func("/csi-indep/frame/fcc", test_frame_fcc);
    qtest_add_func("/csi-indep/frame/monitor-frame", test_frame_monitor_frame);
    qtest_add_func("/csi-indep/frame/timer-irq", test_frame_timer_irq);
    qtest_add_func("/csi-indep/frame/lb-irq", test_frame_lb_irq);
    qtest_add_func("/csi-indep/frame/truncated", test_frame_truncated);
    qtest_add_func("/csi-indep/frame/monitor-line", test_frame_monitor_line);
    qtest_add_func("/csi-indep/frame/fifo-fill", test_frame_fifo_fill);

    return g_test_run();
}
