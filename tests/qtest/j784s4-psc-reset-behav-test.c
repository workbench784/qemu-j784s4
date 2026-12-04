/*
 * QTest: J784S4 power and reset behaviours of TRM SPRUJ52E 5.2 and 5.3
 * not shown elsewhere:
 *
 * - porz-latched, resetz-latched: 5.3.7.4 / 5.3.7.5 step 1, the reset
 *   hardware latches a PORz or RESET_REQz low level and interrupts the
 *   MCU R5F (appendix: WKUP_PORZ_SYNC0 MAIN_PORZ_LATCHED and
 *   WKUP_RESETZ_SYNC0 MAIN_RESETZ_LATCHED, MCU_R5FSS0_CORE0 INTR_IN_120
 *   and 122) while the reset is held by ISO_DONE_Z (5.3.5 Table 5-31).
 * - plls-by-reset: Table 5-32, MCU_PORz resets all PLLs, PORz the MAIN
 *   PLLs only, a warm reset (MCU_RESETz class) none.
 * - thermal-plls: Table 5-32 row "warm reset triggered by a VTM thermal
 *   over-temperature event" and sheet 76 MCU_PLL_CLKSEL / MAIN_PLLn_CLKSEL
 *   BYP_WARM_RST: set by the warm reset in the PLLs it bypasses with
 *   BYPASS_SW_OVRD kept; a MAIN warm reset clears MAIN
 *   PLL1's to 0; the PLLs keep their programming.
 * - mcu-resetz-main: Table 5-29, 5.3.7.3, MCU_RESETz is a warm reset of
 *   all domains and "is also immediately passed to the MAIN domain": the
 *   ISO_DONE_Z holds of PORz and RESET_REQz do not hold it.
 * - psc-main-reset: 5.3.7.4 steps 3-6, after a MAIN reset PSC0 is back in
 *   its default states and MAIN_RST_DONE is set, while the WKUP domain
 *   (WKUP_PSC0) is not reset (Table 5-29: PORz resets MAIN only).
 * - mcu-porz: Table 5-29, 5.3.7.2 step 1: MCU_PORz resets every domain:
 *   WKUP_CTRL_MMR0, MCU_CTRL_MMR0, CTRL_MMR0, WKUP_PSC0 and PSC0.
 * - resetstat: Table 5-30, the MCU_RESETSTATz and RESETSTATz output pins
 *   show the release of the WKUP/MCU and MAIN internal resets.
 * - warm-keeps: 5.3.7.3, an MCU_RESETz-class warm reset resets the MCU
 *   domain but not the PSRAMs; the RESETSTATz pins high after it.
 * - gtc-main-warm: Table 5-28 gives MAIN_GTC_0 POR resets only
 *   (MAIN_PLL_CTRL_0 por_boot_cfg_rst_n, MAIN_PSC_0 mod_por_rst_n): a
 *   MAIN warm reset (SW_MAIN_WARMRST, RESET_REQz) leaves the GTC counting,
 *   a MAIN POR (SW_MAIN_POR, PORz) resets it.
 *
 * Register values from TI's register workbook J784S4_Registers_Public_
 * 20250808 sheets 76 (CTRL_MMR), 219/220 (PLLs), 221/222 (PSCs).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define WKUP_MMR            0x43000000ULL
#define MCU_MMR             0x40f00000ULL
#define MAIN_MMR            0x00100000ULL
#define RESET_SRC_STAT      (WKUP_MMR + 0x50)
#define MCU_PLL_CLKSEL      (WKUP_MMR + 0x8050)
#define MAIN_PLL_CLKSEL(n)  (WKUP_MMR + 0x8080 + 4 * (n))
#define MAIN_POR_TO_CTRL    (WKUP_MMR + 0x18104)
#define POR_RST_CTRL        (WKUP_MMR + 0x18170)
#define MAIN_WARM_RST_CTRL  (WKUP_MMR + 0x18174)
#define RST_STAT            (WKUP_MMR + 0x18178)
#define MCU_WARM_RST_CTRL   (WKUP_MMR + 0x1817c)
#define TIMER0_CTRL         (MAIN_MMR + 0x4200)     /* reset 0 */
#define MCU_TIMER0_CTRL     (MCU_MMR + 0x4200)      /* reset 0 */
#define BYP_WARM_RST        (1u << 23)
#define BYPASS_SW_OVRD      (1u << 31)

/* RESET_SRC_STAT bits (sheet 76) */
#define SRC_SW_MCU_WARMRST  (1u << 0)
#define SRC_SW_MAIN_WARMRST (1u << 1)
#define SRC_SW_MAIN_POR     (1u << 3)
#define SRC_MCU_RSTZ_PIN    (1u << 8)
#define SRC_RESET_REQZ_PIN  (1u << 9)
#define SRC_PORZ_PIN        (1u << 11)
#define SRC_THERMAL_RST     (1u << 24)

/* MAIN DMTIMER0 TLDR: a MAIN-domain register a MAIN reset clears */
#define TIMER0_TLDR         (0x02400000ULL + 0x40)

#define MCU_PLL(n)          (0x40d00000ULL + (n) * 0x1000)
#define MAIN_PLL(n)         (0x00680000ULL + (n) * 0x1000)
#define PLL_KICK0           0x10
#define PLL_KICK1           0x14
#define PLL_SS_SPREAD       0x44                    /* reset 10001h */
#define SS_SPREAD_RESET     0x00010001
#define SS_SPREAD_TEST      0x00030005              /* MOD_DIV 3, 0.5 % */

#define PSC0                0x00400000ULL
#define WKUP_PSC0           0x42000000ULL
#define PSC_PTCMD           0x120
#define PSC_PTSTAT          0x128
#define PSC_MDSTAT(m)       (0x800 + 4 * (m))
#define PSC_MDCTL(m)        (0xa00 + 4 * (m))
#define PSC0_LPSC           11      /* Table 5-11, PD 0 */
#define WKUP_LPSC           17      /* Table 5-13 LPSC_wkup_spare0, PD 0 */

/* MCU R5FSS0 core 0 VIM inputs (appendix 001-interrupts-inputs) */
#define MCU_VIM             "/machine/soc/mcu-r5f0-vim"
#define VIM_MAIN_PORZ_LATCHED   120
#define VIM_MAIN_RESETZ_LATCHED 122

static QTestState *start(const char *extra)
{
    return qtest_initf("-machine j784s4-evm,ctrlmmr-lock=off%s", extra);
}

/* Wait for the RESET_SRC_STAT bits a reset sets (resets run in the loop) */
static uint32_t wait_src(QTestState *qts, uint32_t bits)
{
    uint32_t v = 0;

    for (int i = 0; i < 200; i++) {
        v = qtest_readl(qts, RESET_SRC_STAT);
        if ((v & bits) == bits) {
            break;
        }
        g_usleep(10 * 1000);
    }
    return v;
}

static void pll_unlock(QTestState *qts, uint64_t pll)
{
    qtest_writel(qts, pll + PLL_KICK0, 0x68ef3490);
    qtest_writel(qts, pll + PLL_KICK1, 0xd172bc5a);
}

/* LPSC @m of @psc (PD 0) to MDCTL.NEXT @next and GO; the state it reaches */
static uint32_t lpsc_go(QTestState *qts, uint64_t psc, int m, uint32_t next)
{
    uint32_t ctl = qtest_readl(qts, psc + PSC_MDCTL(m));

    qtest_writel(qts, psc + PSC_MDCTL(m), (ctl & ~0x1fu) | next);
    qtest_writel(qts, psc + PSC_PTCMD, 1);
    for (int i = 0; i < 100 && (qtest_readl(qts, psc + PSC_PTSTAT) & 1); i++) {
        qtest_clock_step(qts, 1000);
    }
    g_assert_cmphex(qtest_readl(qts, psc + PSC_PTSTAT) & 1, ==, 0);
    return qtest_readl(qts, psc + PSC_MDSTAT(m)) & 0x3f;
}

/* The other of Enable (3) and SwRstDisable (0) than the LPSC is in now */
static uint32_t other_state(QTestState *qts, uint64_t psc, int m)
{
    return (qtest_readl(qts, psc + PSC_MDSTAT(m)) & 0x3f) == 3 ? 0 : 3;
}

/* ---- the TPS6594 path to PORz, as tests/qtest/j784s4-mainrst-test.c ---- */

#define WKUP_ESM            0x42080000ULL
#define MCU_ESM             0x40800000ULL
#define MAIN_ESM            0x00700000ULL
#define ESM_EN              0x08
#define GRP(g, r)           (0x400 + (g) * 0x20 + (r))
#define PIN_EN_SET          0x14
#define INTR_EN_SET         0x08
#define INT_PRIO            0x10
#define WKUP_I2C0           0x42120000ULL

static void pmic_write(QTestState *qts, uint8_t reg, uint8_t v)
{
    qtest_writew(qts, WKUP_I2C0 + 0xac, 0x48);
    qtest_writew(qts, WKUP_I2C0 + 0x98, 2);
    qtest_writew(qts, WKUP_I2C0 + 0xa4, 0x8603);
    qtest_writew(qts, WKUP_I2C0 + 0x9c, reg);
    qtest_writew(qts, WKUP_I2C0 + 0x9c, v);
    g_assert_false(qtest_readw(qts, WKUP_I2C0 + 0x24) & 2);
}

/*
 * ESM0 event 690 -> SOC_SAFETY_ERRORn -> PMIC-A nERR_SoC; the PMIC's
 * ESM_SOC started: its ESM_SOC_RST pulls nRSTOUT_SOC, the SoC's PORz.
 */
static QTestState *pmic_chain(const char *extra)
{
    QTestState *qts = qtest_initf("-global ti-k3-i2c.bus-timing=off "
                                  "-machine j784s4-evm,ctrlmmr-lock=off%s",
                                  extra);

    qtest_writew(qts, WKUP_I2C0 + 0x10, 2);
    (void)qtest_readw(qts, WKUP_I2C0 + 0x90);
    qtest_writel(qts, MAIN_ESM + GRP(21, PIN_EN_SET), 1u << 18);
    qtest_writel(qts, MAIN_ESM + GRP(21, INTR_EN_SET), 1u << 18);
    qtest_writel(qts, MAIN_ESM + GRP(21, INT_PRIO), 1u << 18);
    qtest_writel(qts, MCU_ESM + GRP(2, PIN_EN_SET), 1u << 31);
    qtest_writel(qts, WKUP_ESM + GRP(1, PIN_EN_SET), 1u << 31);
    qtest_writel(qts, MAIN_ESM + ESM_EN, 0xf);
    qtest_writel(qts, MCU_ESM + ESM_EN, 0xf);
    qtest_writel(qts, WKUP_ESM + ESM_EN, 0xf);
    pmic_write(qts, 0x6c, 0x3f);
    pmic_write(qts, 0x9b, 0x60);    /* ESM_SOC_MODE_CFG */
    pmic_write(qts, 0x59, 0x07);
    pmic_write(qts, 0x98, 0x01);    /* ESM_SOC_START */
    return qts;
}

static void inject690(QTestState *qts)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                         "{ 'path': '/machine/soc/esm0', 'property': "
                         "'inject-event', 'value': 690 } }");

    g_assert_true(qdict_haskey(r, "return"));
    qobject_unref(r);
}

/*
 * TRM 5.3.7.4 step 1: a PORz is latched and interrupts the MCU R5F
 * (MAIN_PORZ_LATCHED, MCU_R5FSS0 INTR_IN_120); with POR_RST_ISO_DONE_Z
 * set it waits (5.3.5 Table 5-31) until software clears the bit, then
 * the MAIN domain is reset.
 */
static void test_porz_latched(void)
{
    QTestState *qts = pmic_chain(",mcu-r5f=on");

    qtest_irq_intercept_in(qts, MCU_VIM);
    g_assert_false(qtest_get_irq(qts, VIM_MAIN_PORZ_LATCHED));
    qtest_writel(qts, POR_RST_CTRL, 0xf0001);
    qtest_writel(qts, MAIN_POR_TO_CTRL, 5);
    qtest_writel(qts, TIMER0_TLDR, 0x5a);
    inject690(qts);
    qtest_clock_step(qts, 100 * 1000);
    g_assert_true(qtest_get_irq(qts, VIM_MAIN_PORZ_LATCHED));
    g_assert_false(qtest_get_irq(qts, VIM_MAIN_RESETZ_LATCHED));
    g_assert_cmphex(qtest_readl(qts, TIMER0_TLDR), ==, 0x5a);
    qtest_writel(qts, POR_RST_CTRL, 0xf0000);   /* isolation done */
    g_assert_cmphex(wait_src(qts, SRC_PORZ_PIN) & SRC_PORZ_PIN, ==,
                    SRC_PORZ_PIN);
    g_assert_cmphex(qtest_readl(qts, TIMER0_TLDR), ==, 0);
    qtest_quit(qts);
}

/*
 * TRM 5.3.7.5 step 1: RESET_REQz is latched and interrupts the MCU R5F
 * (MAIN_RESETZ_LATCHED, MCU_R5FSS0 INTR_IN_122); SOC_WARMRST_ISO_DONE_Z
 * holds it, with no timeout, until software clears the bit (step 2);
 * then the MAIN domain is reset (RESET_REQZ_PIN in RESET_SRC_STAT).
 */
static void test_resetz_latched(void)
{
    QTestState *qts = start(",mcu-r5f=on");

    qtest_irq_intercept_in(qts, MCU_VIM);
    g_assert_false(qtest_get_irq(qts, VIM_MAIN_RESETZ_LATCHED));
    qtest_writel(qts, MAIN_WARM_RST_CTRL, 0xf0001);
    qtest_writel(qts, TIMER0_TLDR, 0x5a);
    qtest_set_irq_in(qts, "/machine/soc", "reset-reqz", 0, 0);
    qtest_clock_step(qts, 1000 * 1000);         /* no timeout: 1 ms */
    g_assert_true(qtest_get_irq(qts, VIM_MAIN_RESETZ_LATCHED));
    g_assert_false(qtest_get_irq(qts, VIM_MAIN_PORZ_LATCHED));
    g_assert_cmphex(qtest_readl(qts, TIMER0_TLDR), ==, 0x5a);
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT), ==, 0);
    qtest_writel(qts, MAIN_WARM_RST_CTRL, 0xf0000);     /* isolation done */
    g_assert_cmphex(wait_src(qts, SRC_RESET_REQZ_PIN), ==,
                    SRC_RESET_REQZ_PIN);
    g_assert_cmphex(qtest_readl(qts, TIMER0_TLDR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RST_STAT) & 1, ==, 1);
    qtest_set_irq_in(qts, "/machine/soc", "reset-reqz", 0, 1);
    qtest_quit(qts);
}

/*
 * Table 5-32: MCU_PORz resets all PLLs, PORz (here SW_MAIN_POR,
 * "equivalent to PORz pin", Table 5-29) the MAIN PLLs only, a warm reset
 * (SW_MCU_WARMRST, "equivalent to MCU_RESETz") none: it bypasses them.
 * SS_SPREAD of MCU PLL0 and MAIN PLL14 shows a reset (10001h, sheets
 * 219/220).
 */
static void test_plls_by_reset(void)
{
    QTestState *qts = start("");

    pll_unlock(qts, MCU_PLL(0));
    pll_unlock(qts, MAIN_PLL(14));
    g_assert_cmphex(qtest_readl(qts, MCU_PLL(0) + PLL_SS_SPREAD), ==,
                    SS_SPREAD_RESET);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL(14) + PLL_SS_SPREAD), ==,
                    SS_SPREAD_RESET);
    qtest_writel(qts, MCU_PLL(0) + PLL_SS_SPREAD, SS_SPREAD_TEST);
    qtest_writel(qts, MAIN_PLL(14) + PLL_SS_SPREAD, SS_SPREAD_TEST);

    /* a warm reset: no PLL is reset */
    qtest_writel(qts, MCU_WARM_RST_CTRL, 0x60000);
    g_assert_cmphex(wait_src(qts, SRC_SW_MCU_WARMRST), ==,
                    SRC_SW_MCU_WARMRST);
    g_assert_cmphex(qtest_readl(qts, MCU_PLL(0) + PLL_SS_SPREAD), ==,
                    SS_SPREAD_TEST);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL(14) + PLL_SS_SPREAD), ==,
                    SS_SPREAD_TEST);

    /* PORz: the MAIN PLLs are reset, the MCU PLLs unaffected */
    qtest_writel(qts, POR_RST_CTRL, 0x60000);
    g_assert_cmphex(wait_src(qts, SRC_SW_MAIN_POR) & SRC_SW_MAIN_POR, ==,
                    SRC_SW_MAIN_POR);
    g_assert_cmphex(qtest_readl(qts, MCU_PLL(0) + PLL_SS_SPREAD), ==,
                    SS_SPREAD_TEST);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL(14) + PLL_SS_SPREAD), ==,
                    SS_SPREAD_RESET);

    /* MCU_PORz: all PLLs are reset */
    pll_unlock(qts, MAIN_PLL(14));
    qtest_writel(qts, MAIN_PLL(14) + PLL_SS_SPREAD, SS_SPREAD_TEST);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_PLL(0) + PLL_SS_SPREAD), ==,
                    SS_SPREAD_RESET);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL(14) + PLL_SS_SPREAD), ==,
                    SS_SPREAD_RESET);
    qtest_quit(qts);
}

static void set_temperature(QTestState *qts, int mc)
{
    QDict *r = qtest_qmp(qts, "{'execute':'qom-set','arguments':{"
                         "'path':'/machine/soc/wkup_vtm0',"
                         "'property':'temperature','value':%d}}", mc);

    g_assert_true(qdict_haskey(r, "return"));
    qobject_unref(r);
}

static void check_thermal_plls(QTestState *qts)
{
    /* MCU_PLL_CLKSEL[23]: an MCU warm reset sets it */
    g_assert_cmphex(qtest_readl(qts, MCU_PLL_CLKSEL), ==,
                    BYPASS_SW_OVRD | BYP_WARM_RST);
    /* MAIN PLL0 (Table 5-33 bypassed): set, the override kept */
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL_CLKSEL(0)), ==,
                    BYPASS_SW_OVRD | BYP_WARM_RST);
    /* MAIN PLL1: a MAIN warm reset clears it to 0 */
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL_CLKSEL(1)), ==, 0);
    /* bypassed, not reset (Table 5-32) */
    g_assert_cmphex(qtest_readl(qts, MCU_PLL(0) + PLL_SS_SPREAD), ==,
                    SS_SPREAD_TEST);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL(14) + PLL_SS_SPREAD), ==,
                    SS_SPREAD_TEST);
}

/*
 * Table 5-32, the VTM over-temperature warm reset (Table 5-29: equivalent
 * to MCU_RESETz; 5.2.3.2.4.2.4.1: held while the alert is high, released
 * at MAXT_OUTRG_ALERT_THR0): the PLLs are bypassed, not reset; the
 * selects keep BYPASS_SW_OVRD, the reset sets BYP_WARM_RST where it
 * bypasses (5.3.8) and clears MAIN PLL1's (sheet 76).
 */
static void test_thermal_plls(void)
{
    QTestState *qts = start("");

    pll_unlock(qts, MCU_PLL(0));
    pll_unlock(qts, MAIN_PLL(14));
    qtest_writel(qts, MCU_PLL(0) + PLL_SS_SPREAD, SS_SPREAD_TEST);
    qtest_writel(qts, MAIN_PLL(14) + PLL_SS_SPREAD, SS_SPREAD_TEST);
    qtest_writel(qts, MCU_PLL_CLKSEL, BYPASS_SW_OVRD);
    qtest_writel(qts, MAIN_PLL_CLKSEL(0), BYPASS_SW_OVRD);
    qtest_writel(qts, MAIN_PLL_CLKSEL(1), BYP_WARM_RST);

    /* VTM_CFG2: TS0 MAXT_OUTRG_EN, THR 1022 / THR0 1000, ANY_EN */
    qtest_writel(qts, 0x42050300, (1u << 11) | 0x50);   /* CLRZ, CONT */
    qtest_writel(qts, 0x42050010, (1000u << 16) | 1022);
    qtest_writel(qts, 0x4205000c, 1);
    set_temperature(qts, 160000);
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmphex(wait_src(qts, SRC_THERMAL_RST), ==, SRC_THERMAL_RST);
    check_thermal_plls(qts);

    /* cooled: the alert falls and releases the reset, same rules */
    qtest_writel(qts, RESET_SRC_STAT, SRC_THERMAL_RST);
    qtest_writel(qts, MAIN_PLL_CLKSEL(1), BYP_WARM_RST);
    set_temperature(qts, 45000);
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmphex(wait_src(qts, SRC_THERMAL_RST), ==, SRC_THERMAL_RST);
    check_thermal_plls(qts);
    qtest_quit(qts);
}

/*
 * Table 5-29 / 5.3.7.3: MCU_RESETz warm-resets every domain and passes to
 * MAIN at once: POR_RST_ISO_DONE_Z and SOC_WARMRST_ISO_DONE_Z, which hold
 * PORz and RESET_REQz (Table 5-31), do not hold it.
 */
static void test_mcu_resetz_main(void)
{
    QTestState *qts = start("");

    qtest_writel(qts, POR_RST_CTRL, 0xf0001);
    qtest_writel(qts, MAIN_WARM_RST_CTRL, 0xf0001);
    qtest_writel(qts, TIMER0_TLDR, 0x5a);
    qtest_writel(qts, TIMER0_CTRL, 1);
    g_assert_cmphex(qtest_readl(qts, TIMER0_CTRL), ==, 1);
    qtest_set_irq_in(qts, "/machine/soc", "mcu-resetz", 0, 0);
    g_assert_cmphex(wait_src(qts, SRC_MCU_RSTZ_PIN), ==, SRC_MCU_RSTZ_PIN);
    g_assert_cmphex(qtest_readl(qts, TIMER0_TLDR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, TIMER0_CTRL), ==, 0);
    /* the hold bits themselves are back at their reset value F0000h */
    g_assert_cmphex(qtest_readl(qts, POR_RST_CTRL), ==, 0xf0000);
    g_assert_cmphex(qtest_readl(qts, MAIN_WARM_RST_CTRL), ==, 0xf0000);
    qtest_set_irq_in(qts, "/machine/soc", "mcu-resetz", 0, 1);
    qtest_quit(qts);
}

/*
 * 5.3.7.4 steps 3-6 (PORz; SW_MAIN_POR is "equivalent to PORz pin"):
 * PSC0 initializes its default power domain and LPSC states, the resets
 * are released and RST_STAT MAIN_RST_DONE is set; WKUP_PSC0, in the WKUP
 * domain, is not reset (Table 5-29: PORz resets MAIN only).
 */
static void test_psc_main_reset(void)
{
    QTestState *qts = start("");
    uint32_t st0 = qtest_readl(qts, PSC0 + PSC_MDSTAT(PSC0_LPSC));
    uint32_t ctl0 = qtest_readl(qts, PSC0 + PSC_MDCTL(PSC0_LPSC));
    uint32_t to0 = other_state(qts, PSC0, PSC0_LPSC);
    uint32_t tow = other_state(qts, WKUP_PSC0, WKUP_LPSC);

    g_assert_cmphex(lpsc_go(qts, PSC0, PSC0_LPSC, to0), ==, to0);
    g_assert_cmphex(lpsc_go(qts, WKUP_PSC0, WKUP_LPSC, tow), ==, tow);
    qtest_writel(qts, POR_RST_CTRL, 0x60000);           /* SW_MAIN_POR */
    g_assert_cmphex(wait_src(qts, SRC_SW_MAIN_POR), ==, SRC_SW_MAIN_POR);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_MDSTAT(PSC0_LPSC)), ==, st0);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_MDCTL(PSC0_LPSC)), ==, ctl0);
    g_assert_cmphex(qtest_readl(qts, WKUP_PSC0 + PSC_MDSTAT(WKUP_LPSC)) &
                    0x3f, ==, tow);
    g_assert_cmphex(qtest_readl(qts, RST_STAT), ==, 0x10001);
    qtest_quit(qts);
}

/*
 * Table 5-29, 5.3.7.2 step 1: MCU_PORz (a QEMU system reset) resets all
 * domains: WKUP_CTRL_MMR0, MCU_CTRL_MMR0 and CTRL_MMR0 registers, and both
 * PSCs (5.3.7.2 steps 5-6: default states).
 */
static void test_mcu_porz(void)
{
    QTestState *qts = start("");
    uint32_t stw = qtest_readl(qts, WKUP_PSC0 + PSC_MDSTAT(WKUP_LPSC));
    uint32_t st0 = qtest_readl(qts, PSC0 + PSC_MDSTAT(PSC0_LPSC));
    uint32_t tow = other_state(qts, WKUP_PSC0, WKUP_LPSC);
    uint32_t to0 = other_state(qts, PSC0, PSC0_LPSC);

    qtest_writel(qts, TIMER0_CTRL, 1);
    qtest_writel(qts, MCU_TIMER0_CTRL, 1);
    qtest_writel(qts, POR_RST_CTRL, 0xf0001);
    g_assert_cmphex(qtest_readl(qts, TIMER0_CTRL), ==, 1);
    g_assert_cmphex(qtest_readl(qts, MCU_TIMER0_CTRL), ==, 1);
    g_assert_cmphex(qtest_readl(qts, POR_RST_CTRL), ==, 0xf0001);
    g_assert_cmphex(lpsc_go(qts, WKUP_PSC0, WKUP_LPSC, tow), ==, tow);
    g_assert_cmphex(lpsc_go(qts, PSC0, PSC0_LPSC, to0), ==, to0);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, TIMER0_CTRL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_TIMER0_CTRL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, POR_RST_CTRL), ==, 0xf0000);
    g_assert_cmphex(qtest_readl(qts, WKUP_PSC0 + PSC_MDSTAT(WKUP_LPSC)), ==,
                    stw);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_MDSTAT(PSC0_LPSC)), ==, st0);
    g_assert_cmphex(qtest_readl(qts, RESET_SRC_STAT), ==, 0);
    qtest_quit(qts);
}

/*
 * Table 5-30: MCU_RESETSTATz (line 0) and RESETSTATz (line 1) indicate the
 * release of the WKUP/MCU and MAIN internal resets: high once a reset is
 * over; RESETSTATz still high while POR_RST_ISO_DONE_Z blocks a PORz from
 * the MAIN domain (5.3.7.4, Table 5-31); both low while the VTM's
 * maximum-temperature alert holds the SoC in reset (5.2.3.2.4.2.4.1).
 */
static void test_resetstat(void)
{
    QTestState *qts = start("");

    qtest_irq_intercept_out_named(qts, "/machine/soc", "resetstatz");
    qtest_system_reset(qts);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_true(qtest_get_irq(qts, 1));

    qtest_writel(qts, POR_RST_CTRL, 0xf0001);
    qtest_writel(qts, MAIN_POR_TO_CTRL, 5);
    qtest_writel(qts, POR_RST_CTRL, 0x60001);   /* SW_MAIN_POR, held */
    qtest_clock_step(qts, 100 * 1000);
    g_assert_true(qtest_get_irq(qts, 1));
    qtest_writel(qts, POR_RST_CTRL, 0xf0000);
    g_assert_cmphex(wait_src(qts, SRC_SW_MAIN_POR), ==, SRC_SW_MAIN_POR);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_true(qtest_get_irq(qts, 1));

    qtest_writel(qts, 0x42050300, (1u << 11) | 0x50);
    qtest_writel(qts, 0x42050010, (1000u << 16) | 1022);
    qtest_writel(qts, 0x4205000c, 1);
    set_temperature(qts, 160000);
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmphex(wait_src(qts, SRC_THERMAL_RST) & SRC_THERMAL_RST, ==,
                    SRC_THERMAL_RST);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_false(qtest_get_irq(qts, 1));
    qtest_writel(qts, RESET_SRC_STAT, SRC_THERMAL_RST);
    set_temperature(qts, 45000);
    qtest_clock_step(qts, 1000 * 1000);
    g_assert_cmphex(wait_src(qts, SRC_THERMAL_RST) & SRC_THERMAL_RST, ==,
                    SRC_THERMAL_RST);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_true(qtest_get_irq(qts, 1));
    qtest_quit(qts);
}

/*
 * TRM SPRUJ52E 5.3.7.3 (MCU_RESETz sequence; SW_MCU_WARMRST is "equivalent
 * to MCU_RESETz", Table 5-29): step 1 "Much of the device is reset" (an
 * MCU domain register, MCU_TIMER0_CTRL, back at 0) while "PSRAM" is among
 * the blocks that are not reset (1l: PSRAM2KECC0 at 0x0 and PSRAMECC0 at
 * 0x200000 keep their contents); step 3: MCU_RESETSTATz (and, the MAIN
 * domain reset with it, RESETSTATz) high again once the reset is over.
 */
#define PSRAM2K_WORD        0x00000400ULL
#define PSRAM1K_WORD        0x002003f0ULL

static void test_warm_keeps(void)
{
    QTestState *qts = start("");

    qtest_irq_intercept_out_named(qts, "/machine/soc", "resetstatz");
    qtest_writel(qts, PSRAM2K_WORD, 0x5a5aa5a5);
    qtest_writel(qts, PSRAM1K_WORD, 0x12345678);
    qtest_writel(qts, MCU_TIMER0_CTRL, 1);
    g_assert_cmphex(qtest_readl(qts, MCU_TIMER0_CTRL), ==, 1);
    qtest_writel(qts, MCU_WARM_RST_CTRL, 0x60000);
    g_assert_cmphex(wait_src(qts, SRC_SW_MCU_WARMRST) & SRC_SW_MCU_WARMRST,
                    ==, SRC_SW_MCU_WARMRST);
    g_assert_cmphex(qtest_readl(qts, MCU_TIMER0_CTRL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSRAM2K_WORD), ==, 0x5a5aa5a5);
    g_assert_cmphex(qtest_readl(qts, PSRAM1K_WORD), ==, 0x12345678);
    g_assert_true(qtest_get_irq(qts, 0));
    g_assert_true(qtest_get_irq(qts, 1));
    qtest_quit(qts);
}

/* MAIN_GTC_0 GTC_CFG1 (TRM Table 2-1, sheet 129) */
#define GTC_CNTCR           0x00a90000ULL
#define GTC_CNTCV_LO        0x00a90008ULL
#define GTC_CNTCV_HI        0x00a9000cULL
#define GTC_MARK            0x1234u     /* CNTCV_HI loaded while stopped */

static uint64_t gtc_count(QTestState *qts)
{
    uint32_t hi, lo;

    do {
        hi = qtest_readl(qts, GTC_CNTCV_HI);
        lo = qtest_readl(qts, GTC_CNTCV_LO);
    } while (qtest_readl(qts, GTC_CNTCV_HI) != hi);
    return ((uint64_t)hi << 32) | lo;
}

/*
 * Table 5-28: MAIN_GTC_0 has only POR resets, so a MAIN warm reset
 * (SW_MAIN_WARMRST, "equivalent to RESET_REQz", Table 5-29) keeps it:
 * CNTCR stays enabled and the count goes on from where it was, while the
 * same reset clears a MAIN DMTIMER (MOD_G_RST). A MAIN POR (SW_MAIN_POR)
 * resets the GTC: CNTCR back to its power-on value, the count restarts.
 */
static void test_gtc_main_warm(void)
{
    QTestState *qts = start("");
    uint32_t cr0 = qtest_readl(qts, GTC_CNTCR);
    uint64_t c0, c1;

    /* stop, load a count no reset gives, start */
    qtest_writel(qts, GTC_CNTCR, 0);
    qtest_writel(qts, GTC_CNTCV_LO, 0);
    qtest_writel(qts, GTC_CNTCV_HI, GTC_MARK);
    qtest_writel(qts, GTC_CNTCR, 1);
    qtest_clock_step(qts, 1000 * 1000);
    c0 = gtc_count(qts);
    g_assert_cmphex(c0 >> 32, ==, GTC_MARK);
    g_assert_cmphex((uint32_t)c0, >, 0);

    /* MAIN warm reset: the GTC keeps its setting and its count */
    qtest_writel(qts, TIMER0_TLDR, 0x5a);
    qtest_writel(qts, MAIN_WARM_RST_CTRL, 0x60000);     /* SW_MAIN_WARMRST */
    g_assert_cmphex(wait_src(qts, SRC_SW_MAIN_WARMRST), ==,
                    SRC_SW_MAIN_WARMRST);
    g_assert_cmphex(qtest_readl(qts, TIMER0_TLDR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, RST_STAT) & 1, ==, 1);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTCR) & 1, ==, 1);
    qtest_clock_step(qts, 1000 * 1000);
    c1 = gtc_count(qts);
    g_assert_cmphex(c1 >> 32, ==, GTC_MARK);
    g_assert_cmpuint(c1, >, c0);

    /* MAIN POR: the GTC is reset */
    qtest_writel(qts, POR_RST_CTRL, 0x60000);           /* SW_MAIN_POR */
    g_assert_cmphex(wait_src(qts, SRC_SW_MAIN_POR) & SRC_SW_MAIN_POR, ==,
                    SRC_SW_MAIN_POR);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTCR), ==, cr0);
    g_assert_cmphex(gtc_count(qts) >> 32, ==, 0);
    qtest_quit(qts);
}

/*
 * 5.3.7.5 step 3 and its Note (PD_R5FSS_0: LPSCs 93, 94, 95 in PSC0 power
 * domain 24): a RESET_REQz-class warm reset does not reset a domain with
 * a reset-isolated LPSC (MDCTL.RESETISO, bit 12), nor that LPSC ("resets
 * and clocks are not affected"); LPSC 95 next to it is reset. SW_MAIN_POR
 * resets them all; without RESETISO the warm reset resets them too.
 */
#define PSC_PDCTL(p)        (0x300 + 4 * (p))
#define PSC_PDSTAT(p)       (0x200 + 4 * (p))
#define MDCTL_RESETISO      (1u << 12)
#define R5FSS0_PD           24

static void pd24_go(QTestState *qts, uint32_t ctl93, uint32_t ctl95)
{
    qtest_writel(qts, PSC0 + PSC_PDCTL(R5FSS0_PD), 1);
    qtest_writel(qts, PSC0 + PSC_MDCTL(93), ctl93);
    qtest_writel(qts, PSC0 + PSC_MDCTL(95), ctl95);
    qtest_writel(qts, PSC0 + PSC_PTCMD, 1u << R5FSS0_PD);
    for (int i = 0; i < 100 &&
         (qtest_readl(qts, PSC0 + PSC_PTSTAT) & (1u << R5FSS0_PD)); i++) {
        qtest_clock_step(qts, 1000);
    }
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_MDSTAT(93)) & 0x1f, ==,
                    ctl93 & 0x1f);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_MDSTAT(95)) & 0x1f, ==,
                    ctl95 & 0x1f);
}

static void main_reset_src(QTestState *qts, uint64_t reg, uint32_t src)
{
    qtest_writel(qts, RESET_SRC_STAT, src);             /* W1C */
    qtest_writel(qts, reg, 0x60000);
    g_assert_cmphex(wait_src(qts, src) & src, ==, src);
}

static void test_reset_iso_warm(void)
{
    QTestState *qts = start("");

    /* LPSC 93 isolated: it and PD 24 are kept, LPSC 95 is reset */
    pd24_go(qts, MDCTL_RESETISO | 3, 3);
    main_reset_src(qts, MAIN_WARM_RST_CTRL, SRC_SW_MAIN_WARMRST);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_MDCTL(93)), ==,
                    MDCTL_RESETISO | 3);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_MDSTAT(93)) & 0x1f, ==, 3);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_MDCTL(95)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_MDSTAT(95)) & 0x1f, ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_PDCTL(R5FSS0_PD)) & 1, ==,
                    1);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_PDSTAT(R5FSS0_PD)) & 0x1f,
                    ==, 1);

    /* isolated in Disable: kept in Disable */
    pd24_go(qts, MDCTL_RESETISO | 2, 0);
    main_reset_src(qts, MAIN_WARM_RST_CTRL, SRC_SW_MAIN_WARMRST);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_MDCTL(93)), ==,
                    MDCTL_RESETISO | 2);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_MDSTAT(93)) & 0x1f, ==, 2);

    /* SW_MAIN_POR: everything back to reset, RESETISO or not */
    pd24_go(qts, MDCTL_RESETISO | 3, 3);
    main_reset_src(qts, POR_RST_CTRL, SRC_SW_MAIN_POR);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_MDCTL(93)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_MDSTAT(93)) & 0x1f, ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_PDSTAT(R5FSS0_PD)) & 0x1f,
                    ==, 0);

    /* not isolated: the warm reset resets LPSC 93 and PD 24 */
    pd24_go(qts, 3, 3);
    main_reset_src(qts, MAIN_WARM_RST_CTRL, SRC_SW_MAIN_WARMRST);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_MDCTL(93)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_MDSTAT(93)) & 0x1f, ==, 0);
    g_assert_cmphex(qtest_readl(qts, PSC0 + PSC_PDSTAT(R5FSS0_PD)) & 0x1f,
                    ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-psc-reset/porz-latched", test_porz_latched);
    qtest_add_func("/j784s4-psc-reset/resetz-latched", test_resetz_latched);
    qtest_add_func("/j784s4-psc-reset/plls-by-reset", test_plls_by_reset);
    qtest_add_func("/j784s4-psc-reset/thermal-plls", test_thermal_plls);
    qtest_add_func("/j784s4-psc-reset/mcu-resetz-main",
                   test_mcu_resetz_main);
    qtest_add_func("/j784s4-psc-reset/psc-main-reset", test_psc_main_reset);
    qtest_add_func("/j784s4-psc-reset/mcu-porz", test_mcu_porz);
    qtest_add_func("/j784s4-psc-reset/resetstat", test_resetstat);
    qtest_add_func("/j784s4-psc-reset/warm-keeps", test_warm_keeps);
    qtest_add_func("/j784s4-psc-reset/gtc-main-warm", test_gtc_main_warm);
    qtest_add_func("/j784s4-psc-reset/reset-iso-warm", test_reset_iso_warm);
    return g_test_run();
}
