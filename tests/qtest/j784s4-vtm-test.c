/*
 * QTest for the J784S4 WKUP_VTM0 (ti-k3-vtm) on the j784s4-evm machine:
 * registers as TI U-Boot k3_avs.c and Linux k3_j72xx_bandgap.c use them,
 * and the temperature property decoded by Linux's golden curve.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define CFG1        0x42040000
#define CFG2        0x42050000
#define VTM         "/machine/soc/wkup_vtm0"

#define PID         0x00
#define DEVINFO     0x04
#define TS_CTRL(j)  (0x300 + 0x20 * (j))
#define TS_STAT(j)  (0x308 + 0x20 * (j))
#define TS_TH(j)    (0x30c + 0x20 * (j))
#define MISC_CTRL   0x0c
#define MISC_CTRL2  0x10
#define GT_TH1_RAW  0x204
#define GT_TH1_ENST 0x208
#define GT_TH1_ENS  0x214
#define LT_TH0_RAW  0x244
#define LT_TH0_ENST 0x248
#define VD_DEVINFO(v)  (0x100 + 0x20 * (v))
#define VD_OPPVID(v)   (0x104 + 0x20 * (v))
#define VD_EVT_STAT(v) (0x108 + 0x20 * (v))
#define VD_EVT_SET(v)  (0x10c + 0x20 * (v))
#define VD_EVT_CLR(v)  (0x110 + 0x20 * (v))
#define TS_TRIM(j)  (0x304 + 0x20 * (j))

/* Linux k3_j72xx_bandgap.c compute_value() with golden_factors */
static int code_to_mc(int code)
{
    static const int64_t f[5] = {
        -490019999999999936LL, 3251200000000000LL, -1705800000000LL,
        603730000LL, -92627LL,
    };
    int64_t v = 0, p = 1;

    for (int i = 0; i < 5; i++) {
        v += f[i] * p;
        p *= code;
    }
    return v / 10000000000000LL;
}

/* Linux k3_bgp_read_temp(): three reads, the best pair's mean */
static int linux_read_mc(QTestState *q, int j)
{
    uint32_t s0 = qtest_readl(q, CFG1 + TS_STAT(j)) & 0x3ff;
    uint32_t s1 = qtest_readl(q, CFG1 + TS_STAT(j)) & 0x3ff;
    uint32_t s2 = qtest_readl(q, CFG1 + TS_STAT(j)) & 0x3ff;

    g_assert_cmpuint(s0, ==, s1);
    g_assert_cmpuint(s1, ==, s2);
    return code_to_mc((s0 + s1) / 2);
}

static void set_temp(QTestState *q, const char *prop, int mc)
{
    qobject_unref(qtest_qmp(q, "{'execute':'qom-set','arguments':{"
                            "'path':%s,'property':%s,'value':%d}}",
                            VTM, prop, mc));
}

static void test_vtm_regs(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    g_assert_cmphex(qtest_readl(q, CFG1 + PID), ==, 0x661b8101);
    /* VD_MAP 1, 7 sensors, 3 voltage domains */
    g_assert_cmphex(qtest_readl(q, CFG1 + DEVINFO), ==, 0x00010073);
    /* the EVM part's fuses and the VD_MAP tie-offs: /j784s4-vtm/efuse */
    g_assert_cmphex(qtest_readl(q, CFG1 + 0x100 + 0x20 * 2), ==, 0x1400);

    /* U-Boot / Linux init: CFG2 sensor CTRL, thresholds, alert enable */
    for (int j = 0; j < 7; j++) {
        uint32_t v = qtest_readl(q, CFG2 + TS_CTRL(j));

        qtest_writel(q, CFG2 + TS_CTRL(j), v | 0x870);
        g_assert_cmphex(qtest_readl(q, CFG2 + TS_CTRL(j)), ==, 0x870);
    }
    qtest_writel(q, CFG2 + MISC_CTRL2, (0x288 << 16) | 0x2f8);
    g_assert_cmphex(qtest_readl(q, CFG2 + MISC_CTRL2), ==,
                    (0x288 << 16) | 0x2f8);
    qtest_writel(q, CFG2 + MISC_CTRL, 1);
    g_assert_cmphex(qtest_readl(q, CFG2 + MISC_CTRL), ==, 1);

    /* data valid, first conversion done, no alert at 45 C */
    qtest_clock_step(q, 1000);
    for (int j = 0; j < 7; j++) {
        uint32_t st = qtest_readl(q, CFG1 + TS_STAT(j));

        g_assert_cmphex(st & 0xfc00, ==, 0x0c00);
    }
    qtest_quit(q);
}

static void test_vtm_temp(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    int t;

    qtest_irq_intercept_out(q, "/machine/soc/wkup_vtm0-irq0-split");
    /* sensors converting (Linux's CLRZ | CONT), sensor 1 by one SOC */
    for (int j = 0; j < 7; j++) {
        qtest_writel(q, CFG2 + TS_CTRL(j), j == 1 ? 0x60 : 0x50);
    }
    qtest_clock_step(q, 1000);

    /* default 45 C, decoded within one code step */
    t = linux_read_mc(q, 0);
    g_assert_cmpint(t, >=, 45000);
    g_assert_cmpint(t, <, 45300);

    set_temp(q, "temperature", 100000);
    qtest_writel(q, CFG2 + TS_CTRL(1), 0x60);      /* sensor 1: one SOC */
    qtest_clock_step(q, 1000);
    for (int j = 0; j < 7; j++) {
        t = linux_read_mc(q, j);
        g_assert_cmpint(t, >=, 100000);
        g_assert_cmpint(t, <, 100300);
    }
    set_temp(q, "temperature3", -20000);
    qtest_clock_step(q, 1000);
    t = linux_read_mc(q, 3);
    g_assert_cmpint(t, >=, -20000);
    g_assert_cmpint(t, <, -19500);
    g_assert_cmpint(linux_read_mc(q, 2), >=, 100000);

    /* above the 123 C MAXT threshold U-Boot programs: MAXT_OUTRG alert */
    qtest_writel(q, CFG2 + TS_CTRL(0), 0x870);
    qtest_writel(q, CFG2 + MISC_CTRL2, (0x288 << 16) | 0x2f8);
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(0)) & 0x8000, ==, 0);
    set_temp(q, "temperature0", 130000);
    qtest_clock_step(q, 1000);
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(0)) & 0x8000, ==, 0x8000);

    /* GT_TH1 alert (SDL style): TH1 below the code, enabled */
    qtest_writel(q, CFG1 + TS_TH(1), 0x100 << 16);
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_TH(1)), ==, 0x100 << 16);
    qtest_writel(q, CFG1 + TS_CTRL(1), 1 << 8);
    qtest_writel(q, CFG2 + TS_CTRL(1), 0x60);      /* CLRZ, SOC */
    qtest_clock_step(q, 1000);
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(1)) & 0x1000, ==, 0x1000);
    /* not selected for any VD, not continuous: no VD event, no raw bit */
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_EVT_STAT(1)), ==, 0);
    g_assert_cmphex(qtest_readl(q, CFG1 + GT_TH1_RAW), ==, 0);
    /* sensor 1 into VD 1 (sheet: TSENS_EVT_SEL 23:16), still one-shot */
    qtest_writel(q, CFG1 + VD_EVT_SET(1), 0xffu << 16 | 0xffff);
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_EVT_SET(1)), ==, 0xffu << 16);
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_EVT_STAT(1)), ==, 0);
    qtest_writel(q, CFG2 + TS_CTRL(1), 0x50);      /* CLRZ, CONT */
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_EVT_STAT(1)), ==, 1);
    g_assert_cmphex(qtest_readl(q, CFG1 + GT_TH1_RAW), ==, 2);
    g_assert_cmphex(qtest_readl(q, CFG1 + GT_TH1_ENST), ==, 0);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_writel(q, CFG1 + GT_TH1_ENS, 2);
    g_assert_cmphex(qtest_readl(q, CFG1 + GT_TH1_ENST), ==, 2);
    g_assert_true(qtest_get_irq(q, 0));            /* GIC SPI 936 */
    /* a level: the W1TC does not clear it while hot */
    qtest_writel(q, CFG1 + GT_TH1_ENST, 2);
    g_assert_cmphex(qtest_readl(q, CFG1 + GT_TH1_ENST), ==, 2);
    qtest_writel(q, CFG1 + VD_EVT_CLR(1), 2u << 16);
    g_assert_cmphex(qtest_readl(q, CFG1 + GT_TH1_ENST), ==, 0);
    g_assert_false(qtest_get_irq(q, 0));
    /* software set (W1TS) of LT_TH0 VD 2, cleared by W1TC */
    qtest_writel(q, CFG1 + LT_TH0_RAW, 0x104);
    g_assert_cmphex(qtest_readl(q, CFG1 + LT_TH0_RAW), ==, 4);
    qtest_writel(q, CFG1 + LT_TH0_ENST, 4);
    g_assert_cmphex(qtest_readl(q, CFG1 + LT_TH0_RAW), ==, 0);
    /* AVS0_SUP and OPPVID are R/W, VD_MAP (4, VD 2) is read-only */
    qtest_writel(q, CFG1 + VD_DEVINFO(2), 0);
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_DEVINFO(2)), ==, 0x400);
    qtest_writel(q, CFG1 + VD_DEVINFO(2), 0xffffffff);
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_DEVINFO(2)), ==, 0x1400);
    qtest_writel(q, CFG1 + VD_OPPVID(2), 0x11223344);
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_OPPVID(2)), ==, 0x11223344);
    /* masks of the sheet: CFG1 CTRL 10:8, CFG2 CTRL 11,6:4, TRIM 13:8,4:0 */
    qtest_writel(q, CFG1 + TS_CTRL(2), 0xffffffff);
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_CTRL(2)), ==, 0x700);
    /*
     * sensor 2 is continuous since above: SOC "not valid when already in
     * continuous mode", cleared at once (the series' first end is past)
     */
    qtest_writel(q, CFG2 + TS_CTRL(2), 0xffffffff);
    g_assert_cmphex(qtest_readl(q, CFG2 + TS_CTRL(2)), ==, 0x850);
    qtest_writel(q, CFG2 + TS_TRIM(2), 0xffffffff);
    g_assert_cmphex(qtest_readl(q, CFG2 + TS_TRIM(2)), ==, 0x3f1f);
    /* the VTM's ECC aggregator (sheet 249 region ecc_aggr) */
    g_assert_cmphex(qtest_readl(q, 0x42810000), ==, 0x66a02a01);
    g_assert_cmphex(qtest_readl(q, 0x4281000c), ==, 4);
    g_assert_cmphex(qtest_readl(q, 0x40707000), ==, 0x66a0ea00);
    g_assert_cmphex(qtest_readl(q, 0x4070800c), ==, 2);

    /* reset: registers cleared, temperatures kept */
    qobject_unref(qtest_qmp(q, "{'execute':'system_reset'}"));
    qtest_qmp_eventwait(q, "RESET");
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_CTRL(1)), ==, 0);
    g_assert_cmphex(qtest_readl(q, CFG2 + TS_CTRL(1)), ==, 0x40);  /* CLRZ */
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_OPPVID(2)), ==, 0x3700);
    g_assert_cmphex(qtest_readl(q, CFG2 + MISC_CTRL2), ==, 0);
    /* no conversion yet after reset: DATA_VALID 0 (sheet: POR) */
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(2)) & 0xc00, ==, 0);
    qtest_writel(q, CFG2 + TS_CTRL(2), 0x50);
    qtest_clock_step(q, 1000);
    g_assert_cmpint(linux_read_mc(q, 2), >=, 100000);
    qtest_quit(q);
}

/*
 * Sampling (sheet 249 CFG2 TMPSENS_CTRL, SAMPLE_CTRL, CLK_CTRL; CFG1
 * TMPSENS_STAT): one conversion per sample period of SAMPLE_PER_CNT
 * sensor clocks, HFOSC0 (19.2 MHz) / (TSENS_CLK_DIV + 1): 100 x 16 clocks
 * = 83333 ns. SOC one-shot clears itself; EOC_FC_UPDATE only continuous;
 * CLRZ 0 resets the outputs. eFuse resets from properties.
 */
static void test_vtm_sampling(void)
{
    /* the VTM's fuses through the machine's efuse= */
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off,efuse="
                               "VTM_CFG1_VD_OPPVID_2=0x5a4b3c2d,,"
                               "VTM_CFG2_SAMPLE_CTRL=100,,"
                               "vtm_cfg2_clk_ctrl=15");

    g_assert_cmphex(qtest_readl(q, CFG1 + VD_DEVINFO(2)), ==, 0x1400);
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_OPPVID(2)), ==, 0x5a4b3c2d);
    g_assert_cmphex(qtest_readl(q, CFG2 + 0x20), ==, 100);
    g_assert_cmphex(qtest_readl(q, CFG2 + 0x08), ==, 15);
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(0)), ==, 2u << 16);
    /* one-shot */
    qtest_writel(q, CFG2 + TS_CTRL(0), 0x60);
    qtest_clock_step(q, 83332);
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(0)) & 0xc00, ==, 0);
    g_assert_cmphex(qtest_readl(q, CFG2 + TS_CTRL(0)), ==, 0x60);
    qtest_clock_step(q, 1);
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(0)) & 0xc00, ==, 0x400);
    g_assert_cmpint(linux_read_mc(q, 0), >=, 45000);
    g_assert_cmphex(qtest_readl(q, CFG2 + TS_CTRL(0)), ==, 0x40);
    /* the latched value stays until the next conversion */
    set_temp(q, "temperature0", 90000);
    qtest_clock_step(q, 200000);
    g_assert_cmpint(linux_read_mc(q, 0), <, 46000);
    /* continuous: the next period's end latches, EOC_FC_UPDATE sets */
    qtest_writel(q, CFG2 + TS_CTRL(0), 0x50);
    qtest_clock_step(q, 83333);
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(0)) & 0xc00, ==, 0xc00);
    g_assert_cmpint(linux_read_mc(q, 0), >=, 90000);
    /* CONT off: EOC_FC_UPDATE clears, the data stays valid */
    qtest_writel(q, CFG2 + TS_CTRL(0), 0x40);
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(0)) & 0xc00, ==, 0x400);
    /* CLRZ 0: outputs reset (DATA_OUT kept: POR only) */
    qtest_writel(q, CFG2 + TS_CTRL(0), 0x00);
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(0)) & 0xfc00, ==, 0);
    qtest_quit(q);
}

#define TS_TH2(j)   (0x310 + 0x20 * (j))
#define GT_TH2_ENS  0x234
#define LT_TH0_ENS  0x254
#define WKUP_RESET_SRC_STAT 0x43000050
#define THERMAL_RST (1u << 24)

static void warm_reset(QTestState *q)
{
    /* MCU_RESETz: a falling edge is a device warm reset */
    qtest_set_irq_in(q, "/machine/soc", "mcu-resetz", 0, 0);
    qtest_set_irq_in(q, "/machine/soc", "mcu-resetz", 0, 1);
    qtest_qmp_eventwait(q, "RESET");
}

static void por(QTestState *q)
{
    qobject_unref(qtest_qmp(q, "{'execute':'system_reset'}"));
    qtest_qmp_eventwait(q, "RESET");
}

/*
 * eFuse and tie-off resets of the EVM part (hw/arm/ti-j784s4.c
 * j784s4_vtm_fuses, the model's choice): VD 2 (VDD_CPU_AVS) AVS0_SUP with
 * OPP_1 37h (0.8 V), TSENS_CLK_DIV 15; VD_MAP 2 / 3 / 4 for VD 0-2 and
 * 2, 2, 3, 3, 3, 3, 3 for the sensors (TRM Tables 5-23, 5-27). efuse=
 * replaces a fuse; VD_MAP is no fuse.
 */
static void test_vtm_efuse(void)
{
    static const uint32_t devinfo[3] = { 0x200, 0x300, 0x1400 };
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    for (int v = 0; v < 3; v++) {
        g_assert_cmphex(qtest_readl(q, CFG1 + VD_DEVINFO(v)), ==, devinfo[v]);
        g_assert_cmphex(qtest_readl(q, CFG1 + VD_OPPVID(v)), ==,
                        v == 2 ? 0x3700 : 0);
    }
    for (int j = 0; j < 7; j++) {
        g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(j)), ==,
                        (j < 2 ? 2u : 3u) << 16);
        g_assert_cmphex(qtest_readl(q, CFG2 + TS_TRIM(j)), ==, 0);
    }
    g_assert_cmphex(qtest_readl(q, CFG2 + 0x08), ==, 15);
    g_assert_cmphex(qtest_readl(q, CFG2 + 0x20), ==, 0);
    qtest_quit(q);

    q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off,"
                   "efuse=VTM_CFG1_VD_DEVINFO_2=0,,"
                   "VTM_CFG1_VD_DEVINFO_0=0x1000,,VTM_CFG1_VD_OPPVID_0=0x91,,"
                   "VTM_CFG2_TMPSENS_TRIM_6=0x3f1f,,VTM_CFG2_CLK_CTRL=7");
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_DEVINFO(2)), ==, 0x400);
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_DEVINFO(0)), ==, 0x1200);
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_OPPVID(0)), ==, 0x91);
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_OPPVID(2)), ==, 0x3700);
    g_assert_cmphex(qtest_readl(q, CFG2 + TS_TRIM(6)), ==, 0x3f1f);
    g_assert_cmphex(qtest_readl(q, CFG2 + TS_TRIM(5)), ==, 0);
    g_assert_cmphex(qtest_readl(q, CFG2 + 0x08), ==, 7);
    qtest_quit(q);
}

/*
 * Reset domains (sheet 249, each field's "Reset Source"): a warm reset
 * (MCU_RESETz) is mod_g_rst_n: VD_EVT_SEL, the interrupt groups' raw and
 * enable bits and VD_DEVINFO AVS0_SUP (reloaded from its fuse) reset; the
 * mod_por_rst_n registers keep their values and the sensors go on
 * converting. A POR (system_reset) resets all of them.
 */
static void test_vtm_reset_domains(void)
{
    static const struct { uint32_t a, v, por; } keep[] = {
        { CFG1 + VD_OPPVID(1), 0x11223344, 0 },
        { CFG1 + VD_OPPVID(2), 0x55667788, 0x3700 },
        { CFG1 + TS_CTRL(3), 0x700, 0 },
        { CFG1 + TS_TH(3), 0x03000100, 0 },
        { CFG1 + TS_TH2(3), 0x3ff, 0 },
        { CFG2 + 0x08, 0x8000000f, 15 },
        { CFG2 + MISC_CTRL2, 0x03ff03fe, 0 },
        { CFG2 + 0x20, 0x20, 0 },
        { CFG2 + TS_CTRL(3), 0x850, 0x40 },
        { CFG2 + TS_TRIM(3), 0x3f1f, 0 },
    };
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    for (int i = 0; i < ARRAY_SIZE(keep); i++) {
        qtest_writel(q, keep[i].a, keep[i].v);
    }
    qtest_writel(q, CFG1 + VD_EVT_SET(1), 0x7fu << 16);
    qtest_writel(q, CFG1 + VD_DEVINFO(0), 0x1000);
    qtest_writel(q, CFG1 + VD_DEVINFO(2), 0);
    qtest_writel(q, CFG1 + GT_TH1_ENS, 7);
    qtest_writel(q, CFG1 + GT_TH2_ENS, 5);
    qtest_writel(q, CFG1 + LT_TH0_ENS, 2);
    qtest_writel(q, CFG1 + LT_TH0_RAW, 4);
    qtest_clock_step(q, 1000000);
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(3)) & 0xc00, ==, 0xc00);

    warm_reset(q);
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_EVT_SET(1)), ==, 0);
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_DEVINFO(0)), ==, 0x200);
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_DEVINFO(2)), ==, 0x1400);
    g_assert_cmphex(qtest_readl(q, CFG1 + GT_TH1_ENS), ==, 0);
    g_assert_cmphex(qtest_readl(q, CFG1 + GT_TH2_ENS), ==, 0);
    g_assert_cmphex(qtest_readl(q, CFG1 + LT_TH0_ENS), ==, 0);
    g_assert_cmphex(qtest_readl(q, CFG1 + LT_TH0_RAW), ==, 0);
    for (int i = 0; i < ARRAY_SIZE(keep); i++) {
        g_assert_cmphex(qtest_readl(q, keep[i].a), ==, keep[i].v);
    }
    /* still valid, still converting: the new temperature is latched */
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(3)) & 0xc00, ==, 0xc00);
    set_temp(q, "temperature3", 80000);
    qtest_clock_step(q, 1000000);
    g_assert_cmpint(linux_read_mc(q, 3), >=, 80000);
    g_assert_cmpint(linux_read_mc(q, 3), <, 80300);

    por(q);
    for (int i = 0; i < ARRAY_SIZE(keep); i++) {
        g_assert_cmphex(qtest_readl(q, keep[i].a), ==, keep[i].por);
    }
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(3)), ==, 3u << 16);
    qtest_quit(q);
}

/*
 * VD_EVT_STAT LT_TH0 is the AND of the selected sensors (sheet 249), GT
 * the OR; a selected sensor that is not continuous keeps the AND at 0
 * (the model's reading), no sensor selected reads 0.
 */
static void test_vtm_lt_and(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    for (int j = 0; j < 3; j++) {
        qtest_writel(q, CFG1 + TS_TH(j), (0x3ff << 16) | 0x3ff);
        qtest_writel(q, CFG1 + TS_CTRL(j), 1 << 10);        /* LT_TH0_EN */
        qtest_writel(q, CFG2 + TS_CTRL(j), j == 2 ? 0x60 : 0x50);
    }
    qtest_clock_step(q, 100000);
    for (int j = 0; j < 3; j++) {
        g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(j)) & 0x4000, ==,
                        0x4000);
    }
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_EVT_STAT(0)), ==, 0);
    qtest_writel(q, CFG1 + VD_EVT_SET(0), 3u << 16);
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_EVT_STAT(0)), ==, 4);
    g_assert_cmphex(qtest_readl(q, CFG1 + LT_TH0_RAW), ==, 1);
    /* sensor 2, cold but one-shot, joins: no longer all */
    qtest_writel(q, CFG1 + VD_EVT_SET(0), 4u << 16);
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_EVT_STAT(0)), ==, 0);
    qtest_writel(q, CFG2 + TS_CTRL(2), 0x50);
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_EVT_STAT(0)), ==, 4);
    /* one of the three warm: the AND falls */
    qtest_writel(q, CFG1 + TS_TH(1), 0x3ff << 16);
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_EVT_STAT(0)), ==, 0);
    g_assert_cmphex(qtest_readl(q, CFG1 + LT_TH0_RAW), ==, 0);
    qtest_quit(q);
}

/* the SoC's "thermal-hold": the last reset left every CPU off */
static int halted_cpus(QTestState *q)
{
    QDict *r = qtest_qmp(q, "{'execute':'qom-get','arguments':{"
                         "'path':'/machine/soc','property':'thermal-hold'}}");
    int n = qdict_get_bool(r, "return") ? 8 : 0;

    qobject_unref(r);
    return n;
}

/*
 * The maximum temperature alert (TRM 5.2.3.2.4.2.4.1; sheet 249
 * MISC_CTRL2): STAT bit 15 sets at code >= THR, stays between THR0 and
 * THR, clears at <= THR0. With ANY_MAXT_OUTRG_ALERT_EN the rise is a warm
 * reset (THERMAL_RST); the VTM keeps its POR registers and goes on
 * sampling; every CPU stays off while the alert is high (the held reset);
 * when the sensor has cooled to THR0 the alert falls and the machine is
 * reset again, from which it boots.
 */
static void test_vtm_maxt(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    int running = halted_cpus(q);
    uint32_t code;

    /* thresholds first: THR 0 (the reset) would trigger at once */
    qtest_writel(q, CFG2 + MISC_CTRL2, 0x03ff03ff);
    qtest_writel(q, CFG2 + TS_CTRL(0), 0x850);
    qtest_clock_step(q, 1000000);
    code = qtest_readl(q, CFG1 + TS_STAT(0)) & 0x3ff;
    /* >= THR sets, exactly at the code */
    qtest_writel(q, CFG2 + MISC_CTRL2, ((code - 20) << 16) | (code + 1));
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(0)) & 0x8000, ==, 0);
    qtest_writel(q, CFG2 + MISC_CTRL2, ((code - 20) << 16) | code);
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(0)) & 0x8000, ==, 0x8000);
    /* between: stays; at THR0: clears; between again: stays clear */
    qtest_writel(q, CFG2 + MISC_CTRL2, ((code - 1) << 16) | (code + 20));
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(0)) & 0x8000, ==, 0x8000);
    qtest_writel(q, CFG2 + MISC_CTRL2, (code << 16) | (code + 20));
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(0)) & 0x8000, ==, 0);
    qtest_writel(q, CFG2 + MISC_CTRL2, ((code - 1) << 16) | (code + 20));
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(0)) & 0x8000, ==, 0);

    /* U-Boot's and Linux's 123 C / 105 C, armed */
    qtest_writel(q, CFG2 + MISC_CTRL2, (0x288 << 16) | 0x2f8);
    qtest_writel(q, CFG2 + MISC_CTRL, 1);
    qtest_writel(q, CFG1 + GT_TH1_ENS, 1);
    set_temp(q, "temperature0", 130000);
    qtest_clock_step(q, 1000000);
    qtest_qmp_eventwait(q, "RESET");
    g_assert_cmphex(qtest_readl(q, WKUP_RESET_SRC_STAT) & THERMAL_RST, ==,
                    THERMAL_RST);
    g_assert_cmphex(qtest_readl(q, CFG1 + GT_TH1_ENS), ==, 0);
    g_assert_cmphex(qtest_readl(q, CFG2 + MISC_CTRL2), ==,
                    (0x288 << 16) | 0x2f8);
    g_assert_cmphex(qtest_readl(q, CFG2 + MISC_CTRL), ==, 1);
    g_assert_cmphex(qtest_readl(q, CFG2 + TS_CTRL(0)), ==, 0x850);
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(0)) & 0x8000, ==, 0x8000);
    /* held: every CPU is off */
    g_assert_cmpint(halted_cpus(q), ==, 8);
    /* 110 C, above THR0: still held, no reset */
    set_temp(q, "temperature0", 110000);
    qtest_clock_step(q, 1000000);
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(0)) & 0x8000, ==, 0x8000);
    g_assert_cmpint(halted_cpus(q), ==, 8);
    qtest_writel(q, WKUP_RESET_SRC_STAT, THERMAL_RST);
    g_assert_cmphex(qtest_readl(q, WKUP_RESET_SRC_STAT) & THERMAL_RST, ==, 0);
    /* 100 C, below THR0: released, the machine boots */
    set_temp(q, "temperature0", 100000);
    qtest_clock_step(q, 1000000);
    qtest_qmp_eventwait(q, "RESET");
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(0)) & 0x8000, ==, 0);
    g_assert_cmpint(halted_cpus(q), ==, running);
    g_assert_cmphex(qtest_readl(q, CFG2 + TS_CTRL(0)), ==, 0x850);
    /* a POR while the alert is high clears it: no hold, no second reset */
    set_temp(q, "temperature0", 130000);
    qtest_clock_step(q, 1000000);
    qtest_qmp_eventwait(q, "RESET");
    g_assert_cmpint(halted_cpus(q), ==, 8);
    por(q);
    g_assert_cmphex(qtest_readl(q, CFG2 + MISC_CTRL), ==, 0);
    g_assert_cmphex(qtest_readl(q, CFG1 + TS_STAT(0)), ==, 2u << 16);
    g_assert_cmpint(halted_cpus(q), ==, running);
    qtest_clock_step(q, 1000000);
    g_assert_null(qtest_qmp_event_ref(q, "RESET"));
    qtest_quit(q);
}

/*
 * The three interrupts at the R5F cores (appendix 001-interrupts-inputs:
 * MCU_R5FSS0 INTR_IN_156 / 157 / 158 and R5FSS0-2 INTR_IN_366 / 367 / 368
 * for GT_TH1 / LT_TH0 / GT_TH2 in the MCU and GT_TH1 / GT_TH2 / LT_TH0
 * order of the SoC's table), seen at a VIM's inputs; one QEMU per VIM.
 */
static void vtm_r5_route(const char *machine, const char *vim,
                         const int in[3])
{
    static const uint32_t raw[3] = { GT_TH1_RAW, 0x224, LT_TH0_RAW };
    QTestState *q = qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off,%s",
                                machine);

    qtest_irq_intercept_in(q, vim);
    for (int g = 0; g < 3; g++) {
        qtest_writel(q, CFG1 + raw[g] + 0x10, 1);       /* INT_EN_SET */
        for (int k = 0; k < 3; k++) {
            g_assert_false(qtest_get_irq(q, in[k]));
        }
        qtest_writel(q, CFG1 + raw[g], 1);
        for (int k = 0; k < 3; k++) {
            g_assert_cmpint(qtest_get_irq(q, in[k]), ==, k == g);
        }
        qtest_writel(q, CFG1 + raw[g] + 4, 1);          /* EN_STAT_CLR */
        g_assert_false(qtest_get_irq(q, in[g]));
    }
    qtest_quit(q);
}

static void test_vtm_r5_routes(void)
{
    /* GT_TH1, GT_TH2, LT_TH0 */
    static const int mcu[3] = { 156, 158, 157 }, mainr5[3] = { 366, 367, 368 };

    vtm_r5_route("r5f=mcu0", "/machine/soc/mcu-r5f0-vim", mcu);
    vtm_r5_route("r5f=all", "/machine/soc/main-r5f0-0-vim", mainr5);
}

/*
 * ECC error injection (TRM 5.2.3.2.4.2.3; sheet 249 ecc_aggr): through
 * the aggregator's VECTOR to one of the 4 endpoints. TI's ECC appendix
 * (sheet 9, hw/misc/ti-k3-ecc-endpoints.c.inc) gives the 4 as EDC
 * (interconnect) endpoints whose checkers are parity checkers: CTRL
 * FORCE_SE or FORCE_DE with ECC_CHECK (TRM 12.10.6.2.6, 12.10.6.3.9)
 * injects once, a parity checker only detects (12.10.6.2.7.1), so either
 * sets the endpoint's uncorrected (DED) pending bit, with the enable
 * WKUP_ESM0 level event 12 (appendix); ERR_STAT1 CLR_INJ_UNC (bits 15:14)
 * clears it.
 * HW-VERIFY(vtm): a FORCE_SE on a VTM ECC aggregator endpoint reads as uncorrected (DED status, ESM event 12), not corrected; TI: TRM 5.2.3.2.4.2.3 names SEC/DED injection, the ECC appendix gives the endpoints as EDC endpoints with parity checkers; check: U-Boot: mw.l 0x42810008 0 (VECTOR), mw.l 0x42810180 1 and 0x42810080 1, mw.l 0x42810014 0x0000000a (ECC_CHECK | FORCE_SE), md.l 0x42810040 1 and md.l 0x42810140 1: bit 0 set in 0x140 and clear in 0x40 means the model is right
 */
static void test_vtm_ecc_inject(void)
{
    const uint64_t agg = 0x42810000, esm = 0x42080000;
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    for (int ram = 0; ram < 4; ram++) {
        for (int ded = 0; ded < 2; ded++) {
            uint64_t st = agg + 0x140;

            qtest_writel(q, agg + 0x180, 1u << ram);
            qtest_writel(q, agg + 0x08, ram);
            g_assert_cmphex(qtest_readl(q, st), ==, 0);
            qtest_writel(q, agg + 0x14, 0x2 | (ded ? 0x10 : 0x08));
            g_assert_cmphex(qtest_readl(q, st), ==, 1u << ram);
            g_assert_cmphex(qtest_readl(q, agg + 0x40), ==, 0);
            g_assert_cmphex(qtest_readl(q, esm + 0x400) & (3u << 11), ==,
                            1u << 12);
            qtest_writel(q, agg + 0x14, 0x2);
            qtest_writel(q, agg + 0x20, 1u << 14);
            g_assert_cmphex(qtest_readl(q, st), ==, 0);
            qtest_writel(q, agg + 0x1c0, 1u << ram);
            qtest_writel(q, esm + 0x400, 3u << 11);
            qtest_writel(q, esm + 0x404, 3u << 11);
            g_assert_cmphex(qtest_readl(q, esm + 0x400) & (3u << 11), ==, 0);
        }
    }
    qtest_quit(q);
}

/*
 * ECC_AGGR_RESERVED_SVBUS_j (0x10-0x2c) of the VTM aggregator: the serial
 * VBUS window onto the selected endpoint's registers (TRM 12.10.6.2.3):
 * a write goes to the endpoint ECC_VECTOR selects; a read returns what
 * the last RD_SVBUS read fetched (RD_SVBUS_ADDRESS 23:16, RD_SVBUS 15,
 * RD_SVBUS_DONE 24), only at that offset, 0 elsewhere. The 4 endpoints
 * are EDC ones: ECC_ERR_CTRL1 (0x18) holds 24:0, ECC_CBASS_REV (0x10)
 * reads 0.
 */
static void test_vtm_ecc_svbus(void)
{
    const uint64_t agg = 0x42810000;
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    for (uint32_t ram = 0; ram < 4; ram++) {
        qtest_writel(q, agg + 0x08, ram);
        qtest_writel(q, agg + 0x18, 0x100 + ram);
    }
    /* no serial read yet: the window reads 0 */
    g_assert_cmphex(qtest_readl(q, agg + 0x18), ==, 0);
    for (uint32_t ram = 0; ram < 4; ram++) {
        qtest_writel(q, agg + 0x08, ram | 0x18 << 16 | 0x8000);
        g_assert_cmphex(qtest_readl(q, agg + 0x08) & 0x01000000, ==,
                        0x01000000);
        g_assert_cmphex(qtest_readl(q, agg + 0x18), ==, 0x100 + ram);
        g_assert_cmphex(qtest_readl(q, agg + 0x1c), ==, 0);
        g_assert_cmphex(qtest_readl(q, agg + 0x14), ==, 0);
    }
    /* the field's width: 24:0 */
    qtest_writel(q, agg + 0x08, 2);
    qtest_writel(q, agg + 0x18, 0xffffffff);
    /* a VECTOR write without RD_SVBUS: the window reads 0 again */
    g_assert_cmphex(qtest_readl(q, agg + 0x18), ==, 0);
    qtest_writel(q, agg + 0x08, 2 | 0x18 << 16 | 0x8000);
    g_assert_cmphex(qtest_readl(q, agg + 0x18), ==, 0x01ffffff);
    /* ECC_CBASS_REV of an EDC endpoint */
    qtest_writel(q, agg + 0x08, 1 | 0x10 << 16 | 0x8000);
    g_assert_cmphex(qtest_readl(q, agg + 0x08) & 0x01000000, ==, 0x01000000);
    g_assert_cmphex(qtest_readl(q, agg + 0x10), ==, 0);
    /* RAM 1 kept its value through the other endpoints' writes */
    qtest_writel(q, agg + 0x08, 1 | 0x18 << 16 | 0x8000);
    g_assert_cmphex(qtest_readl(q, agg + 0x18), ==, 0x101);
    qtest_quit(q);
}

/*
 * The EVM's TPS62873 at wkup_i2c0 0x40 (VDD_CPU_AVS) as TI U-Boot's
 * tps6287x_regulator.c drives it for k3_avs: register resets (SLVSFJ3E
 * section 8: CONTROL1 2Ah, CONTROL2 09h, STATUS 02h; VSET 50h = 0.800 V,
 * Table 7-5), set_value(): CONTROL2 VRANGE read, VSET written. Through
 * the WKUP_I2C0 controller (0x42120000, OMAP I2C).
 */
#define I2C_BASE    0x42120000
#define I2C_STAT    0x24
#define I2C_CNT     0x98
#define I2C_DATA    0x9c
#define I2C_CON     0xa4
#define I2C_SA      0xac

static void reg_wr(QTestState *q, uint8_t addr, uint8_t reg, uint8_t v)
{
    qtest_writew(q, I2C_BASE + I2C_SA, addr);
    qtest_writew(q, I2C_BASE + I2C_CNT, 2);
    qtest_writew(q, I2C_BASE + I2C_CON, 0x8603);    /* EN MST TRX STT STP */
    qtest_writew(q, I2C_BASE + I2C_DATA, reg);
    qtest_writew(q, I2C_BASE + I2C_DATA, v);
    g_assert_false(qtest_readw(q, I2C_BASE + I2C_STAT) & 2);    /* NACK */
}

static uint8_t reg_rd(QTestState *q, uint8_t addr, uint8_t reg)
{
    qtest_writew(q, I2C_BASE + I2C_SA, addr);
    qtest_writew(q, I2C_BASE + I2C_CNT, 1);
    qtest_writew(q, I2C_BASE + I2C_CON, 0x8601);    /* EN MST TRX STT */
    qtest_writew(q, I2C_BASE + I2C_DATA, reg);
    g_assert_false(qtest_readw(q, I2C_BASE + I2C_STAT) & 2);
    qtest_writew(q, I2C_BASE + I2C_CNT, 1);
    qtest_writew(q, I2C_BASE + I2C_CON, 0x8403);    /* EN MST STT STP */
    return qtest_readw(q, I2C_BASE + I2C_DATA) & 0xff;
}

static uint32_t microvolt(QTestState *q, const char *path)
{
    QDict *r = qtest_qmp(q, "{'execute':'qom-get','arguments':{"
                         "'path':%s,'property':'microvolt'}}", path);
    uint32_t v = qdict_get_int(r, "return");

    qobject_unref(r);
    return v;
}

static void test_vtm_avs_regulator(void)
{
    static const uint8_t reset[8] = { 0x50, 0x2a, 0x09, 0x00, 0x02 };
    /* polls WKUP_I2C0 without stepping the clock: no bus timing */
    QTestState *q = qtest_init("-global ti-k3-i2c.bus-timing=off "
                               "-machine j784s4-evm,ctrlmmr-lock=off");
    uint32_t vid, uv;

    qtest_writew(q, I2C_BASE + 0x10, 2);            /* SYSC SRST */
    (void)qtest_readw(q, I2C_BASE + 0x90);

    for (int a = 0x40; a <= 0x43; a += 3) {
        for (int r = 0; r < 8; r++) {
            g_assert_cmphex(reg_rd(q, a, r), ==, reset[r]);
        }
        g_assert_cmphex(reg_rd(q, a, 4), ==, 0);    /* PBUV cleared by read */
    }
    g_assert_cmpuint(microvolt(q, "/machine/vdd-cpu-avs"), ==, 800000);
    /* k3_avs: AVS0_SUP, OPP_1's VID to microvolts, VSET for the range */
    g_assert_true(qtest_readl(q, CFG1 + VD_DEVINFO(2)) & (1u << 12));
    qtest_writel(q, CFG1 + VD_OPPVID(2), 0x3c00);   /* 825 mV */
    vid = (qtest_readl(q, CFG1 + VD_OPPVID(2)) >> 8) & 0xff;
    uv = 600000 + 5000 * (vid - 15);
    g_assert_cmphex((reg_rd(q, 0x40, 2) >> 2) & 3, ==, 2);
    reg_wr(q, 0x40, 0, (uv - 400000) / 5000);
    g_assert_cmphex(reg_rd(q, 0x40, 0), ==, 0x55);
    /* DVS ramps at VRAMP 10b, 1.25 mV/us: 25 mV in 20 us */
    qtest_clock_step(q, 100 * 1000);
    g_assert_cmpuint(microvolt(q, "/machine/vdd-cpu-avs"), ==, 825000);
    g_assert_cmpuint(microvolt(q, "/machine/vdd-core-0v8"), ==, 800000);
    /* a VRANGE change counts from the next VSET write (7.3.6.1) */
    reg_wr(q, 0x40, 2, 0x0d);
    g_assert_cmpuint(microvolt(q, "/machine/vdd-cpu-avs"), ==, 825000);
    reg_wr(q, 0x40, 0, 0x05);
    qtest_clock_step(q, 100 * 1000);
    g_assert_cmpuint(microvolt(q, "/machine/vdd-cpu-avs"), ==, 850000);
    /* reserved bits and STATUS are not writable; CONTROL1 RESET */
    reg_wr(q, 0x40, 3, 0xff);
    g_assert_cmphex(reg_rd(q, 0x40, 3), ==, 0x03);
    reg_wr(q, 0x40, 4, 0xff);
    g_assert_cmphex(reg_rd(q, 0x40, 4), ==, 0);
    reg_wr(q, 0x40, 1, 0x80);
    g_assert_cmphex(reg_rd(q, 0x40, 1), ==, 0x2a);
    g_assert_cmphex(reg_rd(q, 0x40, 0), ==, 0x50);
    qtest_clock_step(q, 100 * 1000);
    g_assert_cmpuint(microvolt(q, "/machine/vdd-cpu-avs"), ==, 800000);
    /* SWEN off: no output */
    reg_wr(q, 0x40, 1, 0x0a);
    g_assert_cmpuint(microvolt(q, "/machine/vdd-cpu-avs"), ==, 0);
    qtest_quit(q);
}

/*
 * TRM 5.2.4.1: "Separate VID values are fused for the different OPPs that
 * the supply supports", in VD_OPPVID_j (sheet 249: OPP_0-3, one byte
 * each, reset from eFuse at POR). A part fused with four VIDs on
 * VDD_CPU_AVS (VD 2) shows each OPP's own VID; software may rewrite one
 * OPP's byte and the others keep theirs; a warm reset keeps the register
 * (mod_por_rst_n), a POR reloads the fused word.
 */
static void test_vtm_oppvid_per_opp(void)
{
    const uint32_t fused = 0x91553c1e;
    const uint32_t mine = (fused & ~0xff00u) | 0x4000;
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off,"
                               "efuse=VTM_CFG1_VD_OPPVID_2=0x91553c1e");
    uint32_t v = qtest_readl(q, CFG1 + VD_OPPVID(2));

    for (int o = 0; o < 4; o++) {
        g_assert_cmphex((v >> (8 * o)) & 0xff, ==, (fused >> (8 * o)) & 0xff);
    }
    /* VD 0 and VD 1 support no AVS: nothing fused */
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_OPPVID(0)), ==, 0);
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_OPPVID(1)), ==, 0);

    qtest_writel(q, CFG1 + VD_OPPVID(2), mine);
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_OPPVID(2)), ==, mine);
    warm_reset(q);
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_OPPVID(2)), ==, mine);
    por(q);
    g_assert_cmphex(qtest_readl(q, CFG1 + VD_OPPVID(2)), ==, fused);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-vtm/oppvid-per-opp", test_vtm_oppvid_per_opp);
    qtest_add_func("/j784s4-vtm/sampling", test_vtm_sampling);
    qtest_add_func("/j784s4-vtm/efuse", test_vtm_efuse);
    qtest_add_func("/j784s4-vtm/reset-domains", test_vtm_reset_domains);
    qtest_add_func("/j784s4-vtm/lt-and", test_vtm_lt_and);
    qtest_add_func("/j784s4-vtm/maxt", test_vtm_maxt);
    qtest_add_func("/j784s4-vtm/ecc-inject", test_vtm_ecc_inject);
    qtest_add_func("/j784s4-vtm/ecc-svbus", test_vtm_ecc_svbus);
    qtest_add_func("/j784s4-vtm/avs-regulator", test_vtm_avs_regulator);
    qtest_add_func("/j784s4-vtm/r5-routes", test_vtm_r5_routes);
    qtest_add_func("/j784s4-vtm/regs", test_vtm_regs);
    qtest_add_func("/j784s4-vtm/temperature", test_vtm_temp);
    return g_test_run();
}
