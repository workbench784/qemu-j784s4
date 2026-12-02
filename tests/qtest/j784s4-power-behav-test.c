/*
 * QTest: J784S4 power behaviours of TRM SPRUJ52E 5.2 and 5.3 not shown
 * elsewhere:
 *
 * - pgd-*: the power glitch detectors (TRM 5.2.3.2.3, Figure 5-6, Table
 *   5-21; workbook sheet 76 *_GLDTC_CTRL / *_GLDTC_STAT; appendix:
 *   WKUP_ESM0 level events 20-31 are the GLDTC_STAT flags). A detector
 *   latches THRESH_LOW_FLAG / THRESH_HI_FLAG when its supply moves below
 *   THRESH_LO_SEL / above THRESH_HI_SEL percent of the monitored voltage
 *   while GLDTC_CTRL PWDB and RSTB are both 1; clearing RSTB clears the
 *   flags (5.2.3.2.3 Note); a glitch is a fast change: the reference is
 *   the supply through the LP_FILTER_SEL low-pass filter (Figure 5-6), so
 *   a slow drift is no glitch. The flags and controls survive an
 *   MCU_RESETz-class warm reset (5.3.7.3 step 1: the power monitors,
 *   PGD among them, are not reset by MCU_RESETz).
 * - pmic-power-en1: the PMIC_POWER_EN1 output (data sheet: power enable
 *   for the MAIN domain supplies; TRM Figure 5-8 "Default is ON") follows
 *   WKUP_CTRL_MMR0 PMCTRL_SYS PMIC_EN (sheet 76: "Drives PMIC_EN output
 *   port"), written only together with its write-enable.
 * - vtm-ref2-clk: VTM CLK_CTRL TSENS_CLK_SEL 1 clocks the sensors from
 *   fix_ref2_clk, CLK_12M_RC (TRM 5.4.3 clock mapping), 12.5 MHz (Table
 *   5-37), divided by TSENS_CLK_DIV + 1; a conversion lasts one sample
 *   period of SAMPLE_PER_CNT sensor clocks (5.2.3.2.4.2).
 *
 * The supplies are the SoC's pok-<supply>-mv properties (the board's
 * rails, in mV). Thresholds and filter bandwidths from sheet 76's field
 * tables.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define WKUP_MMR            0x43000000ULL
#define PMCTRL_SYS          (WKUP_MMR + 0x14080)
#define WKUP_ESM0           0x42080000ULL
#define ESM_RAW0            (WKUP_ESM0 + 0x400)     /* events 0-31 */
#define ESM_STS0            (WKUP_ESM0 + 0x404)     /* write 1: clear */

#define GLDTC_PWDB          (1u << 31)
#define GLDTC_RSTB          (1u << 30)
#define LP_FILTER(c)        ((uint32_t)(c) << 16)
#define THRESH_HI(c)        ((uint32_t)(c) << 8)
#define THRESH_LO(c)        ((uint32_t)(c))
#define HI_FLAG             (1u << 8)
#define LO_FLAG             (1u << 0)
/* enabled, 60 kHz, high 110.0 % (21h), low 90.0 % (21h) */
#define GLDTC_ON            (GLDTC_PWDB | GLDTC_RSTB | LP_FILTER(4) | \
                             THRESH_HI(0x21) | THRESH_LO(0x21))
/* far past the slowest filter's settle (15 kHz: tau 10.6 us) */
#define SETTLE_NS           (200 * 1000)

/* Table 5-21 with sheet 76 offsets and the appendix's WKUP_ESM0 events */
static const struct {
    const char *supply;     /* the SoC's pok-<supply>-mv */
    uint32_t mv;            /* its default (data sheet nominal) */
    uint32_t ctrl, stat;    /* WKUP_CTRL_MMR0 offsets */
    int event;              /* low flag; high flag event + 1; -1 none */
} pgd[] = {
    { "pok-vdd-mcu-mv", 800, 0x181c0, 0x181d0, 20 },    /* VDD_MCU */
    { "pok-vddr-mcu-mv", 850, 0x181c4, 0x181d4, 22 },   /* VDDR_MCU */
    { "pok-vdd-core-mv", 800, 0x18190, 0x181b0, 24 },   /* VDD_CORE */
    { "pok-vddr-core-mv", 850, 0x18198, 0x181b8, 26 },  /* VDDR_CORE */
    { "pok-vdd-cpu-mv", 800, 0x18180, 0x181a0, 28 },    /* VDD_CPU */
    { "pok-vddr-cpu-mv", 850, 0x18194, 0x181b4, 30 },   /* VDDR_CPU */
    { "pok-vdd-cpu1-mv", 800, 0x18184, 0x181a4, -1 },   /* VDD_CPU1 */
};
#define CORE 2              /* pgd[] index of VDD_CORE */

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
}

static void set_mv(QTestState *q, const char *prop, unsigned mv)
{
    QDict *r = qtest_qmp(q, "{ 'execute': 'qom-set', 'arguments': "
                         "{ 'path': '/machine/soc', 'property': %s, "
                         "'value': %u } }", prop, mv);

    g_assert(qdict_haskey(r, "return"));
    qobject_unref(r);
}

static void ctrl(QTestState *q, int i, uint32_t v)
{
    qtest_writel(q, WKUP_MMR + pgd[i].ctrl, v);
}

static uint32_t gstat(QTestState *q, int i)
{
    return qtest_readl(q, WKUP_MMR + pgd[i].stat);
}

/* WKUP_ESM0 raw status of the glitch events 20-31 */
static uint32_t esm_pgd(QTestState *q)
{
    return qtest_readl(q, ESM_RAW0) & 0xfff00000u;
}

static void esm_clear(QTestState *q)
{
    qtest_writel(q, ESM_STS0, 0xfff00000u);
}

/*
 * Each of the seven detectors watches its own supply (Table 5-21): a 20 %
 * dip sets its low flag, the step back up (125 % of the dipped level)
 * its high flag; the flags are its WKUP_ESM0 events (none for VDD_CPU1)
 * and nobody else's; clearing RSTB clears both and the ESM inputs fall.
 */
static void test_pgd_each(void)
{
    QTestState *q = start();

    for (int i = 0; i < ARRAY_SIZE(pgd); i++) {
        uint32_t ev = pgd[i].event < 0 ? 0 : 3u << pgd[i].event;

        ctrl(q, i, GLDTC_ON);
        qtest_clock_step(q, SETTLE_NS);
        g_assert_cmphex(gstat(q, i), ==, 0);
        set_mv(q, pgd[i].supply, pgd[i].mv * 8 / 10);
        g_assert_cmphex(gstat(q, i), ==, LO_FLAG);
        qtest_clock_step(q, SETTLE_NS);
        set_mv(q, pgd[i].supply, pgd[i].mv);
        g_assert_cmphex(gstat(q, i), ==, LO_FLAG | HI_FLAG);
        g_assert_cmphex(esm_pgd(q), ==, ev);
        for (int j = 0; j < ARRAY_SIZE(pgd); j++) {
            if (j != i) {
                g_assert_cmphex(gstat(q, j), ==, 0);
            }
        }
        ctrl(q, i, GLDTC_ON & ~GLDTC_RSTB);
        g_assert_cmphex(gstat(q, i), ==, 0);
        esm_clear(q);
        qtest_clock_step(q, SETTLE_NS);
        g_assert_cmphex(esm_pgd(q), ==, 0);
        ctrl(q, i, 0);
    }
    qtest_quit(q);
}

/*
 * The enables (sheet 76 GLDTC_CTRL, Figure 5-6): PWDB 0 ("disable all
 * functions") or RSTB 0 ("reset glitch detector flags"): no flag; with
 * both a flag latches and stays after the supply is back; RSTB 0 clears
 * it (5.2.3.2.3 Note) and the level event stays clear.
 */
static void test_pgd_enables(void)
{
    QTestState *q = start();

    ctrl(q, CORE, GLDTC_ON & ~GLDTC_PWDB);
    set_mv(q, pgd[CORE].supply, 640);
    g_assert_cmphex(gstat(q, CORE), ==, 0);
    qtest_clock_step(q, SETTLE_NS);
    set_mv(q, pgd[CORE].supply, 800);
    g_assert_cmphex(gstat(q, CORE), ==, 0);
    qtest_clock_step(q, SETTLE_NS);

    ctrl(q, CORE, GLDTC_ON & ~GLDTC_RSTB);
    set_mv(q, pgd[CORE].supply, 640);
    g_assert_cmphex(gstat(q, CORE), ==, 0);
    qtest_clock_step(q, SETTLE_NS);
    set_mv(q, pgd[CORE].supply, 800);
    g_assert_cmphex(gstat(q, CORE), ==, 0);
    qtest_clock_step(q, SETTLE_NS);
    g_assert_cmphex(esm_pgd(q), ==, 0);

    ctrl(q, CORE, GLDTC_ON);
    qtest_clock_step(q, SETTLE_NS);
    g_assert_cmphex(gstat(q, CORE), ==, 0);
    set_mv(q, pgd[CORE].supply, 700);               /* 87.5 % */
    g_assert_cmphex(gstat(q, CORE), ==, LO_FLAG);
    g_assert_cmphex(esm_pgd(q), ==, 1u << 24);
    /* latched: back to 800 mV in 1 % steps (no high glitch), still set */
    for (unsigned mv = 707; mv <= 800; mv += 7) {
        qtest_clock_step(q, 50 * 1000);
        set_mv(q, pgd[CORE].supply, mv);
    }
    set_mv(q, pgd[CORE].supply, 800);
    qtest_clock_step(q, SETTLE_NS);
    g_assert_cmphex(gstat(q, CORE), ==, LO_FLAG);
    /* a level event: cleared in the ESM it is raised again */
    esm_clear(q);
    qtest_clock_step(q, 1000);
    g_assert_cmphex(esm_pgd(q), ==, 1u << 24);
    ctrl(q, CORE, GLDTC_ON & ~GLDTC_RSTB);
    g_assert_cmphex(gstat(q, CORE), ==, 0);
    esm_clear(q);
    qtest_clock_step(q, 1000);
    g_assert_cmphex(esm_pgd(q), ==, 0);
    /* armed again on a steady supply: nothing */
    ctrl(q, CORE, GLDTC_ON);
    qtest_clock_step(q, SETTLE_NS);
    g_assert_cmphex(gstat(q, CORE), ==, 0);
    g_assert_cmphex(esm_pgd(q), ==, 0);
    qtest_quit(q);
}

/*
 * A glitch, not a level (5.2.3.2.3: "short duration glitches"): VDD_CORE
 * drifting down 15 % in 1 % steps 50 us apart (the 60 kHz filter follows)
 * sets no flag; a 12 % step from there does.
 */
static void test_pgd_drift(void)
{
    QTestState *q = start();
    unsigned mv;

    ctrl(q, CORE, GLDTC_ON);
    qtest_clock_step(q, SETTLE_NS);
    for (mv = 792; mv >= 680; mv -= 8) {
        set_mv(q, pgd[CORE].supply, mv);
        qtest_clock_step(q, 50 * 1000);
        g_assert_cmphex(gstat(q, CORE), ==, 0);
    }
    g_assert_cmphex(esm_pgd(q), ==, 0);
    set_mv(q, pgd[CORE].supply, 598);               /* 88 % of 680 */
    g_assert_cmphex(gstat(q, CORE), ==, LO_FLAG);
    qtest_quit(q);
}

/*
 * THRESH_HI_SEL / THRESH_LO_SEL (sheet 76 GLDTC_CTRL field tables): 120 %
 * (2Bh) / 80 % (2Bh) and 103.5 % (14h) / 96.5 % (14h): a step just inside
 * sets nothing, one just outside sets its flag.
 */
static void step_check(QTestState *q, uint32_t c, unsigned to, uint32_t f)
{
    ctrl(q, CORE, c & ~GLDTC_RSTB);
    set_mv(q, pgd[CORE].supply, 800);
    qtest_clock_step(q, SETTLE_NS);
    ctrl(q, CORE, c);
    set_mv(q, pgd[CORE].supply, to);
    g_assert_cmphex(gstat(q, CORE), ==, f);
    qtest_clock_step(q, SETTLE_NS);
}

static void test_pgd_thresholds(void)
{
    QTestState *q = start();
    uint32_t wide = GLDTC_PWDB | GLDTC_RSTB | LP_FILTER(4) |
                    THRESH_HI(0x2b) | THRESH_LO(0x2b);
    uint32_t tight = GLDTC_PWDB | GLDTC_RSTB | LP_FILTER(4) |
                     THRESH_HI(0x14) | THRESH_LO(0x14);

    step_check(q, wide, 940, 0);                    /* 117.5 % */
    step_check(q, wide, 1000, HI_FLAG);             /* 125 % */
    step_check(q, wide, 660, 0);                    /* 82.5 % */
    step_check(q, wide, 600, LO_FLAG);              /* 75 % */
    step_check(q, tight, 824, 0);                   /* 103 % */
    step_check(q, tight, 832, HI_FLAG);             /* 104 % */
    step_check(q, tight, 776, 0);                   /* 97 % */
    step_check(q, tight, 768, LO_FLAG);             /* 96 % */
    qtest_quit(q);
}

/*
 * LP_FILTER_SEL (sheet 76: the low-pass filter's bandwidth, 150 kHz to
 * 15 kHz): two 6 % steps 2 us apart. At 15 kHz the filtered level is
 * still near 800 mV at the second step (88 % of it): low flag; at
 * 150 kHz it has followed the first step (93 %): none.
 */
static void test_pgd_filter(void)
{
    QTestState *q = start();
    uint32_t base = GLDTC_PWDB | THRESH_HI(0x21) | THRESH_LO(0x21);

    ctrl(q, CORE, base | GLDTC_RSTB | LP_FILTER(7));    /* 15 kHz */
    qtest_clock_step(q, SETTLE_NS);
    set_mv(q, pgd[CORE].supply, 752);
    g_assert_cmphex(gstat(q, CORE), ==, 0);
    qtest_clock_step(q, 2000);
    set_mv(q, pgd[CORE].supply, 707);
    g_assert_cmphex(gstat(q, CORE), ==, LO_FLAG);

    ctrl(q, CORE, base | LP_FILTER(0));     /* 150 kHz, RSTB 0: flags 0 */
    set_mv(q, pgd[CORE].supply, 800);
    qtest_clock_step(q, SETTLE_NS);
    ctrl(q, CORE, base | LP_FILTER(0) | GLDTC_RSTB);
    qtest_clock_step(q, SETTLE_NS);
    g_assert_cmphex(gstat(q, CORE), ==, 0);
    set_mv(q, pgd[CORE].supply, 752);
    qtest_clock_step(q, 2000);
    set_mv(q, pgd[CORE].supply, 707);
    g_assert_cmphex(gstat(q, CORE), ==, 0);
    qtest_quit(q);
}

/*
 * 5.3.7.3 step 1: an MCU_RESETz warm reset does not reset the power
 * monitors (PGD): VDD_MCU's GLDTC_CTRL and its latched flag are kept and
 * the flag is WKUP_ESM0 event 20 again after the ESM's own reset; an
 * MCU_PORz (QEMU system reset) clears them.
 */
static void test_pgd_warm_reset(void)
{
    QTestState *q = start();

    ctrl(q, 0, GLDTC_ON);
    qtest_clock_step(q, SETTLE_NS);
    set_mv(q, pgd[0].supply, 600);
    g_assert_cmphex(gstat(q, 0), ==, LO_FLAG);
    qtest_clock_step(q, SETTLE_NS);                 /* filter at 600 mV */
    set_mv(q, pgd[0].supply, 800);                  /* 133 % of it */
    g_assert_cmphex(gstat(q, 0), ==, LO_FLAG | HI_FLAG);
    qtest_clock_step(q, SETTLE_NS);
    ctrl(q, 0, GLDTC_ON & ~GLDTC_RSTB);
    ctrl(q, 0, GLDTC_ON);
    esm_clear(q);
    qtest_clock_step(q, SETTLE_NS);
    g_assert_cmphex(esm_pgd(q), ==, 0);
    set_mv(q, pgd[0].supply, 600);
    g_assert_cmphex(gstat(q, 0), ==, LO_FLAG);
    g_assert_cmphex(esm_pgd(q), ==, 1u << 20);

    qtest_set_irq_in(q, "/machine/soc", "mcu-resetz", 0, 0);
    qtest_set_irq_in(q, "/machine/soc", "mcu-resetz", 0, 1);
    qtest_qmp_eventwait(q, "RESET");
    g_assert_cmphex(qtest_readl(q, WKUP_MMR + pgd[0].ctrl), ==, GLDTC_ON);
    g_assert_cmphex(gstat(q, 0), ==, LO_FLAG);
    g_assert_cmphex(esm_pgd(q), ==, 1u << 20);

    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, WKUP_MMR + pgd[0].ctrl), ==, 0);
    g_assert_cmphex(gstat(q, 0), ==, 0);
    g_assert_cmphex(esm_pgd(q), ==, 0);
    qtest_quit(q);
}

/*
 * PMIC_POWER_EN1 (Figure 5-8 "Main Power Enable - Default is ON"): high
 * out of reset with PMCTRL_SYS 10h; PMIC_EN 0 written with its write
 * enable drives it low, a write without the enable changes nothing, PMIC_EN
 * 1 drives it high again.
 */
/* HW-VERIFY(ctrl): PMCTRL_SYS's pmic_en_we write enable is bit 5 (the model's existing choice, ti-j784s4.c J784S4_PMCTRL_SYS_PMIC_EN_WE); TI: sheet 76 names the field in PMIC_EN's text but lists bits 31:5 as reserved; check: on a board whose PMIC_POWER_EN1 (ball L38, WKUP_PADCONFIG_68 mode 0) is not used, unlock WKUP partition 5 (mw.l 0x43015008 0x68ef3490; mw.l 0x4301500c 0xd172bc5a), mw.l 0x43014080 0x00000000 then md.l 0x43014080 1: 10h means a write enable is needed; then mw.l 0x43014080 0x00000020 and read 00h if bit 5 is it (scope L38 low); restore with 0x00000030 */
static void test_pmic_power_en1(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc", "pmic-power-en1");
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readl(q, PMCTRL_SYS), ==, 0x10);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_writel(q, PMCTRL_SYS, 0x20);              /* WE, PMIC_EN 0 */
    g_assert_cmphex(qtest_readl(q, PMCTRL_SYS), ==, 0);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_writel(q, PMCTRL_SYS, 0x10);              /* no WE */
    g_assert_cmphex(qtest_readl(q, PMCTRL_SYS), ==, 0);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_writel(q, PMCTRL_SYS, 0x30);              /* WE, PMIC_EN 1 */
    g_assert_cmphex(qtest_readl(q, PMCTRL_SYS), ==, 0x10);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/*
 * VTM sensor clock (sheet 249 CLK_CTRL TSENS_CLK_SEL; TRM 5.4.3: WKUP_VTM_0
 * FIX_REF_CLK HFOSC0, FIX_REF2_CLK CLK_12M_RC; Table 5-37: 12.5 MHz): a
 * one-shot conversion of SAMPLE_PER_CNT 100 sensor clocks at divider 16
 * takes 83333 ns from HFOSC0 (19.2 MHz) and 128000 ns from CLK_12M_RC.
 */
#define VTM_CFG1            0x42040000ULL
#define VTM_CFG2            0x42050000ULL
#define VTM_CLK_CTRL        (VTM_CFG2 + 0x08)
#define VTM_SAMPLE_CTRL     (VTM_CFG2 + 0x20)
#define VTM_TS_CTRL0        (VTM_CFG2 + 0x300)
#define VTM_TS_STAT0        (VTM_CFG1 + 0x308)
#define VTM_DATA_VALID      (1u << 10)

static void one_shot(QTestState *q, uint64_t ns)
{
    qtest_writel(q, VTM_TS_CTRL0, 0x00);            /* CLRZ 0: outputs off */
    qtest_writel(q, VTM_TS_CTRL0, 0x60);            /* CLRZ, SOC */
    qtest_clock_step(q, ns - 1);
    g_assert_cmphex(qtest_readl(q, VTM_TS_STAT0) & VTM_DATA_VALID, ==, 0);
    qtest_clock_step(q, 1);
    g_assert_cmphex(qtest_readl(q, VTM_TS_STAT0) & VTM_DATA_VALID, ==,
                    VTM_DATA_VALID);
}

static void test_vtm_ref2_clk(void)
{
    QTestState *q = start();

    qtest_writel(q, VTM_SAMPLE_CTRL, 100);
    qtest_writel(q, VTM_CLK_CTRL, 15);              /* HFOSC0 / 16 */
    one_shot(q, 83333);
    qtest_writel(q, VTM_CLK_CTRL, (1u << 31) | 15); /* CLK_12M_RC / 16 */
    one_shot(q, 128000);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-power/pgd-each", test_pgd_each);
    qtest_add_func("/j784s4-power/pgd-enables", test_pgd_enables);
    qtest_add_func("/j784s4-power/pgd-drift", test_pgd_drift);
    qtest_add_func("/j784s4-power/pgd-thresholds", test_pgd_thresholds);
    qtest_add_func("/j784s4-power/pgd-filter", test_pgd_filter);
    qtest_add_func("/j784s4-power/pgd-warm-reset", test_pgd_warm_reset);
    qtest_add_func("/j784s4-power/pmic-power-en1", test_pmic_power_en1);
    qtest_add_func("/j784s4-power/vtm-ref2-clk", test_vtm_ref2_clk);
    return g_test_run();
}
