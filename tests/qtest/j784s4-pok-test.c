/*
 * QTest: the j784s4-evm's POR and POK (power-OK) registers in
 * WKUP_CTRL_MMR0 partition 6: reset values, write masks (writes keep the
 * writable bits and read back, as TI's SDL_POK_verifyConfig expects),
 * POR_STAT of a healthy chip, read-only status, device reset, the Proxy1
 * copies at +0x2000, and the supervision: each enabled POK compares its
 * supply (pok-<supply>-mv, or forced with pok-<supply> = uv / ov) with
 * its POK_TRIM threshold (TRM SPRUJ52E Table 5-18), the PRG settles,
 * deglitches and ping-pongs (5.2.3.1.2, 5.2.3.1.5), and a failure pulses
 * the POK's WKUP_ESM0 event.
 * Values from TI's register workbook J784S4_Registers_Public_20250808,
 * sheet 76; ESM events from TI's SDL 11.02 j784s4 sdl_soc_pok.h (see
 * hw/arm/ti-j784s4-pok.c).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define WKUP_CTRL_MMR0      0x43000000ULL
#define REG(off)            (WKUP_CTRL_MMR0 + (off))
#define POR_CTRL            REG(0x18000)
#define POR_STAT            REG(0x18004)
#define POK_VDDA_PMIC_IN    REG(0x18010)
#define POR_BANDGAP_CTRL    REG(0x1808c)
#define PRG_PP_MCU_CTRL     REG(0x18200)
#define PRG_PP_POR_CTRL     REG(0x18208)
#define PRG_PP_MAIN_CTRL    REG(0x18210)
#define POK_ISO_EVENT_SEL   REG(0x18380)
#define POK_ISO_ACTION_EN   REG(0x18384)
#define POK_ISO_ACTION_STAT REG(0x18388)
#define POK_ISO_ACTION_CLR  REG(0x1838c)
#define PROXY(off)          REG((off) + 0x2000)

/* WKUP_ESM0 raw status of group g (0x400 + 0x20 g), events 32g-32g+31 */
#define WKUP_ESM0           0x42080000ULL
#define ESM_RAW(g)          (WKUP_ESM0 + 0x400 + 0x20 * (g))
#define POK_EN_SEL          (1u << 15)
#define POK_PP_EN           (1u << 19)

/* The 24 POK/POR_POK control registers with trim and direction. */
static const uint32_t pok_ctrl[] = {
    0x18014, 0x18018, 0x1801c, 0x18020, 0x18024, 0x18028, 0x1802c,
    0x18080, 0x18084, 0x18088,
    0x18110, 0x18114, 0x18118, 0x1811c, 0x18120, 0x18124, 0x18128,
    0x1812c, 0x18130, 0x18134, 0x18138, 0x1813c, 0x18140, 0x18144,
};

static void check_resets(QTestState *qts)
{
    for (size_t i = 0; i < ARRAY_SIZE(pok_ctrl); i++) {
        g_assert_cmphex(qtest_readl(qts, REG(pok_ctrl[i])), ==, 0x80000000);
    }
    g_assert_cmphex(qtest_readl(qts, POK_VDDA_PMIC_IN), ==, 0x80000000);
    g_assert_cmphex(qtest_readl(qts, POR_CTRL), ==, 0x10);
    g_assert_cmphex(qtest_readl(qts, POR_BANDGAP_CTRL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, PRG_PP_MCU_CTRL), ==, 0x20007);
    g_assert_cmphex(qtest_readl(qts, PRG_PP_POR_CTRL), ==, 0x2001f);
    g_assert_cmphex(qtest_readl(qts, PRG_PP_MAIN_CTRL), ==, 0x2007f);
    g_assert_cmphex(qtest_readl(qts, POK_ISO_EVENT_SEL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, POK_ISO_ACTION_EN), ==, 0);
    g_assert_cmphex(qtest_readl(qts, POK_ISO_ACTION_STAT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, POK_ISO_ACTION_CLR), ==, 0);
}

static void test_reset_values(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    check_resets(qts);
    qtest_quit(qts);
}

/* All ones, then zero: the register keeps exactly @mask. */
static void check_mask(QTestState *qts, uint64_t addr, uint32_t mask)
{
    qtest_writel(qts, addr, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, addr), ==, mask);
    qtest_writel(qts, addr, 0);
    g_assert_cmphex(qtest_readl(qts, addr), ==, 0);
}

static void test_write_masks(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    for (size_t i = 0; i < ARRAY_SIZE(pok_ctrl); i++) {
        check_mask(qts, REG(pok_ctrl[i]), 0x800000ff);
    }
    check_mask(qts, POK_VDDA_PMIC_IN, 0x80000001);
    check_mask(qts, POR_CTRL, 0x3f3f0090);
    check_mask(qts, POR_BANDGAP_CTRL, 0xfffff);
    check_mask(qts, PRG_PP_MCU_CTRL, 0xb8707);
    check_mask(qts, PRG_PP_POR_CTRL, 0x3801f);
    check_mask(qts, PRG_PP_MAIN_CTRL, 0xbff7f);
    check_mask(qts, POK_ISO_EVENT_SEL, 0x3);
    check_mask(qts, POK_ISO_ACTION_EN, 0x1f0100);

    /* An SDL-style read-modify-write of one POK: trim 0x45, UV. */
    qtest_writel(qts, REG(0x18110), 0x80000045);
    g_assert_cmphex(qtest_readl(qts, REG(0x18110)), ==, 0x80000045);
    /* Byte access reaches the register's bytes. */
    qtest_writeb(qts, REG(0x18110), 0x12);
    g_assert_cmphex(qtest_readl(qts, REG(0x18110)), ==, 0x80000012);
    g_assert_cmphex(qtest_readb(qts, REG(0x18113)), ==, 0x80);
    qtest_quit(qts);
}

/* HW-VERIFY(ctrl): POR_STAT reads 0x00000100 on a running chip: BGOK (bit 8) 1, SOC_POR (bit 4) 0, every other bit 0; TI: workbook sheet 76 gives the POR_STAT fields reset X and TRM SPRUJ52E 5.2.3.1.3 describes the bandgap-OK flag; no running value is given; check: U-Boot md.l 0x43018004 1 or Linux devmem2 0x43018004 w: the model is right at 0x00000100 */
static void test_por_stat(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    /* BGOK 1, SOC_POR 0 (functional mode); read only. */
    g_assert_cmphex(qtest_readl(qts, POR_STAT), ==, 0x100);
    qtest_writel(qts, POR_STAT, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, POR_STAT), ==, 0x100);
    qtest_writel(qts, POR_STAT, 0);
    g_assert_cmphex(qtest_readl(qts, POR_STAT), ==, 0x100);
    /* Isolation status read only, its clear reads 0. */
    qtest_writel(qts, POK_ISO_ACTION_STAT, 0x6);
    g_assert_cmphex(qtest_readl(qts, POK_ISO_ACTION_STAT), ==, 0);
    qtest_writel(qts, POK_ISO_ACTION_CLR, 0x6);
    g_assert_cmphex(qtest_readl(qts, POK_ISO_ACTION_CLR), ==, 0);
    qtest_quit(qts);
}

static void test_device_reset(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    for (size_t i = 0; i < ARRAY_SIZE(pok_ctrl); i++) {
        qtest_writel(qts, REG(pok_ctrl[i]), 0x7f);
    }
    qtest_writel(qts, POK_VDDA_PMIC_IN, 1);
    qtest_writel(qts, POR_CTRL, 0x80);
    qtest_writel(qts, POR_BANDGAP_CTRL, 0x12345);
    qtest_writel(qts, PRG_PP_MCU_CTRL, 0x8000);
    qtest_writel(qts, PRG_PP_POR_CTRL, 0x8000);
    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x8000);
    qtest_writel(qts, POK_ISO_EVENT_SEL, 1);
    qtest_writel(qts, POK_ISO_ACTION_EN, 0x100);
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    check_resets(qts);
    g_assert_cmphex(qtest_readl(qts, POR_STAT), ==, 0x100);
    qtest_quit(qts);
}

/* Every partition-6 register is also at its Proxy1 address, same storage. */
static void test_proxy(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    for (size_t i = 0; i < ARRAY_SIZE(pok_ctrl); i++) {
        g_assert_cmphex(qtest_readl(qts, PROXY(pok_ctrl[i])), ==,
                        0x80000000);
        qtest_writel(qts, PROXY(pok_ctrl[i]), 0x80000000 | (0x40 + i));
        g_assert_cmphex(qtest_readl(qts, REG(pok_ctrl[i])), ==,
                        0x80000000 | (0x40 + i));
    }
    g_assert_cmphex(qtest_readl(qts, PROXY(0x18004)), ==, 0x100);
    g_assert_cmphex(qtest_readl(qts, PROXY(0x18000)), ==, 0x10);
    g_assert_cmphex(qtest_readl(qts, PROXY(0x18208)), ==, 0x2001f);
    /* 0x4301a200 = PRG_PP_MCU_CTRL_PROXY */
    qtest_writel(qts, 0x4301a200, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, PRG_PP_MCU_CTRL), ==, 0xb8707);
    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x8001);
    g_assert_cmphex(qtest_readl(qts, PROXY(0x18210)), ==, 0x8001);
    qtest_writeb(qts, PROXY(0x18381), 0xff);
    qtest_writeb(qts, PROXY(0x18380), 0x2);
    g_assert_cmphex(qtest_readl(qts, POK_ISO_EVENT_SEL), ==, 2);
    qtest_quit(qts);
}

static void set_supply(QTestState *qts, const char *supply, const char *st)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                         "{ 'path': '/machine/soc', 'property': %s, "
                         "'value': %s } }", supply, st);

    g_assert(qdict_haskey(r, "return"));
    qobject_unref(r);
}

static void set_mv(QTestState *qts, const char *supply, unsigned mv)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                         "{ 'path': '/machine/soc', 'property': %s, "
                         "'value': %u } }", supply, mv);

    g_assert(qdict_haskey(r, "return"));
    qobject_unref(r);
}

static uint32_t esm_raw2(QTestState *qts)
{
    return qtest_readl(qts, ESM_RAW(2));
}

static uint32_t esm_raw3(QTestState *qts)
{
    return qtest_readl(qts, ESM_RAW(3));
}

/* Clear WKUP_ESM0 raw status bits of group g (write 1 to STS) */
static void esm_clear(QTestState *qts, int g, uint32_t bits)
{
    qtest_writel(qts, ESM_RAW(g) + 4, bits);
}

#define EV(e)   (1u << ((e) - 64))      /* group 2 bit of event e */
#define US      1000

/*
 * Long enough for the slowest output: 15 us enable settle, then 16
 * samples (20 us) static, or two ping-pong phases of 18 samples.
 */
#define SETTLED (100 * US)

/* Healthy default: no event, even with every POK enabled, ping-pong. */
static void test_healthy(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    QDict *r;

    qtest_writel(qts, PRG_PP_MCU_CTRL, 0x20007 | POK_EN_SEL | POK_PP_EN);
    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x2007f | POK_EN_SEL | POK_PP_EN);
    qtest_writel(qts, PRG_PP_POR_CTRL, 0x2001f | POK_EN_SEL);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, 0);
    g_assert_cmphex(esm_raw3(qts), ==, 0);
    r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                  "{ 'path': '/machine/soc', 'property': 'pok-vdd-core' } }");
    g_assert_cmpstr(qdict_get_str(r, "return"), ==, "ok");
    qobject_unref(r);
    r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                  "{ 'path': '/machine/soc', "
                  "'property': 'pok-vdd-core-mv' } }");
    g_assert_cmpint(qdict_get_int(r, "return"), ==, 800);
    qobject_unref(r);
    qtest_quit(qts);
}

/*
 * VDD_CORE UV: PRG_PP_MAIN (WKUP_PRG0) output 2, WKUP_ESM0 event 92
 * (TI SDL j784s4 sdl_soc_pok.h WKUP_ESM_ERR_SIG_VDD_CORE_UV).
 */
/* HW-VERIFY(pok): the POK-to-WKUP_ESM0 event map is TI SDL's j784s4 sdl_soc_pok.h (VDD_CORE UV 92, VDDR_MCU OV 69, POR POKLVA OV 74, VDDA_PMIC_IN 78); TI: TRM SPRUJ52E 5.2.3.1 and the appendix name the PRG outputs, not their POKs; TI's SDL example page shows intSrc 0x53 / 0x47 for the same two faults (another SoC's numbers, by its POK IDs); check: U-Boot, WKUP partition 6 unlocked (mw.l 0x43019008 0x68ef3490; mw.l 0x4301900c 0xd172bc5a), mw.l 0x43018110 0x80000046 (VDD_CORE UV threshold 1.35 V), mw.l 0x43018210 0x0002807f, md.l 0x42080440 1: bit 28 (event 92) set; restore 0x43018210 0x0002007f and 0x43018110 0x80000000 at once */
static void test_vdd_core_uv(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    set_supply(qts, "pok-vdd-core", "uv");
    /* POK_EN_SEL 0 at reset: all POKs off, the fault is not seen. */
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, 0);
    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x2007f | POK_EN_SEL);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, EV(92));
    g_assert_cmphex(esm_raw3(qts), ==, 0);
    qtest_quit(qts);
}

/*
 * VDDR_MCU OV: PRG_PP_MCU output 2 (enable bit 1, OV_SEL bit 9), event
 * 69; the OV register must say OVER_VOLT_DET (bit 7), as TI's SDL sets
 * it (SDL_pokSetControl, SDL_PWRSS_SET_OVER_VOLTAGE_DET_ENABLE).
 */
static void test_vddr_mcu_ov(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    set_supply(qts, "pok-vddr-mcu", "ov");
    qtest_writel(qts, PRG_PP_MCU_CTRL, 0x20007 | POK_EN_SEL);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, 0);          /* UV only */
    qtest_writel(qts, PROXY(0x18200), 0x20007 | POK_EN_SEL | (1u << 9));
    qtest_clock_step(qts, SETTLED);
    /* OV_CTRL resets with OVER_VOLT_DET 0: a UV comparison, no fault */
    g_assert_cmphex(esm_raw2(qts), ==, 0);
    qtest_writel(qts, REG(0x18028), 0x80000080);    /* OV, 0.725 V */
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, EV(69));
    qtest_quit(qts);
}

/*
 * Ping-pong watches both thresholds; PRG_POR's VDD_MCU OV (IPOK_VDD_MCU_OV,
 * enable bit 3) is output 4, event 80.
 */
static void test_pingpong_por(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    set_supply(qts, "pok-vdd-cpu", "ov");           /* MAIN output 3 */
    set_supply(qts, "pok-vmon-cap-mcu-gen", "uv");  /* MCU output 0 */
    set_supply(qts, "pok-vdd-mcu", "ov");           /* POR outputs 0, 4 */
    qtest_writel(qts, REG(0x18124), 0x80000080);    /* VDD_CPU OV */
    qtest_writel(qts, REG(0x18020), 0x80000080);    /* VDD_MCU OV */
    /*
     * An *_OV_CTRL left at OVER_VOLT_DET 0 compares for undervoltage in
     * the OV phase too: CAP_VDDS_MCU_GEN's would see the 0 V as well.
     */
    qtest_writel(qts, REG(0x1802c), 0x800000b0);    /* CAP OV 2.168 V */
    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x2007f | POK_EN_SEL | POK_PP_EN);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, EV(95));
    qtest_writel(qts, PRG_PP_MCU_CTRL, 0x20007 | POK_EN_SEL | POK_PP_EN);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, EV(95) | EV(64));
    qtest_writel(qts, PRG_PP_POR_CTRL, 0x2001f | POK_EN_SEL);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, EV(95) | EV(64) | EV(80));
    qtest_quit(qts);
}

/* A disabled POK raises nothing: its enable bit clear, or POK_EN_SEL 0. */
static void test_disabled(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    set_supply(qts, "pok-vdd-core", "uv");
    set_supply(qts, "pok-vddr-mcu", "uv");
    set_supply(qts, "pok-vdda-pmic-in", "uv");
    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x2007e | POK_EN_SEL | POK_PP_EN);
    qtest_writel(qts, PRG_PP_MCU_CTRL, 0x20005 | POK_EN_SEL | POK_PP_EN);
    qtest_writel(qts, PRG_PP_POR_CTRL, 0x2000f | POK_EN_SEL);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, 0);
    /* Enables set, POK_EN_SEL clear: still off. */
    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x2007f | POK_PP_EN);
    qtest_writel(qts, PRG_PP_MCU_CTRL, 0x20007 | POK_PP_EN);
    qtest_writel(qts, PRG_PP_POR_CTRL, 0x2001f);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, 0);
    /* VDDA_PMIC_IN (POK_SA) UV: POR output 3, event 78. */
    qtest_writel(qts, PRG_PP_POR_CTRL, 0x2001f | POK_EN_SEL);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, EV(78));
    qtest_quit(qts);
}

/* Reset clears the event and turns the POKs off again. */
static void test_event_reset(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    set_supply(qts, "pok-vdd-core", "uv");
    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x2007f | POK_EN_SEL);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, EV(92));
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, 0);
    g_assert_cmphex(qtest_readl(qts, PRG_PP_MAIN_CTRL), ==, 0x2007f);
    /* The supply is still low: enabling the POK again raises it again. */
    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x2007f | POK_EN_SEL);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, EV(92));
    qtest_quit(qts);
}

/*
 * TRM Table 5-18, CORE tap: UV threshold 0.475 V + 12.5 mV x POK_TRIM.
 * VDD_CORE at its nominal 0.8 V: trim 0x1a is 0.8 V (not below: pass),
 * 0x1b 0.8125 V (fail); TI SDL's trigger value 70 (1.35 V) fails, its
 * restore value 0 (0.475 V) passes. The rail itself (pok-vdd-core-mv)
 * moves the other way.
 */
static void test_core_uv_threshold(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x2007f | POK_EN_SEL);
    qtest_writel(qts, REG(0x18110), 0x8000001a);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, 0);
    qtest_writel(qts, REG(0x18110), 0x8000001b);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, EV(92));
    esm_clear(qts, 2, EV(92));
    qtest_writel(qts, REG(0x18110), 0x80000000);
    qtest_clock_step(qts, SETTLED);
    esm_clear(qts, 2, EV(92));
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, 0);
    qtest_writel(qts, REG(0x18110), 0x80000046);    /* SDL trigger */
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, EV(92));
    /* threshold 0.675 V: the rail at 0.7 V passes, at 0.65 V fails */
    qtest_writel(qts, REG(0x18110), 0x80000010);
    set_mv(qts, "pok-vdd-core-mv", 700);
    qtest_clock_step(qts, SETTLED);
    esm_clear(qts, 2, EV(92));
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, 0);
    set_mv(qts, "pok-vdd-core-mv", 650);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, EV(92));
    qtest_quit(qts);
}

/*
 * CORE OV (OVER_VOLT_DET 1): 0.725 V + 12.5 mV x trim; VDD_CORE OV_SEL
 * (bit 8): the *_OV_CTRL threshold continuously, event 93.
 */
static void test_core_ov_threshold(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    qtest_writel(qts, REG(0x18120), 0x80000086);    /* 0.8 V: pass */
    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x2007f | POK_EN_SEL | (1u << 8));
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, 0);
    qtest_writel(qts, REG(0x18120), 0x80000085);    /* 0.7875 V: fail */
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, EV(93));
    /* the UV register is not used with OV_SEL set */
    qtest_writel(qts, REG(0x18110), 0x8000007f);
    esm_clear(qts, 2, EV(93));
    qtest_writel(qts, REG(0x18120), 0x80000090);
    qtest_clock_step(qts, SETTLED);
    esm_clear(qts, 2, EV(93));
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, 0);
    qtest_quit(qts);
}

/*
 * 1P8 tap (VMON_EXT_MAIN1P8, output 0, events 88/89): UV 0.7775 V +
 * 20.45 mV x trim, OV 1.1865 V + 20.45 mV x trim; 3P3 tap
 * (VMON_EXT_MAIN3P3, output 1, events 90/91): UV 1.425 V + 37.5 mV x
 * trim. TI SDL's 1P8 OV trigger 12 (1.432 V) fails at 1.8 V, its restore
 * 48 (2.168 V) passes.
 */
static void test_1p8_3p3_threshold(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    qtest_writel(qts, REG(0x18130), 0x80000033);    /* 1.8205 V */
    qtest_writel(qts, REG(0x18138), 0x80000032);    /* 3.3 V */
    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x20030 | POK_EN_SEL);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, EV(88));
    qtest_writel(qts, REG(0x18138), 0x80000033);    /* 3.3375 V */
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, EV(88) | EV(90));
    qtest_writel(qts, REG(0x18130), 0x80000030);    /* 1.759 V */
    qtest_writel(qts, REG(0x18138), 0x80000000);
    qtest_clock_step(qts, SETTLED);
    esm_clear(qts, 2, EV(88) | EV(90));
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, 0);
    /* OV on 1P8: OV_SEL bit 12 */
    qtest_writel(qts, REG(0x18134), 0x800000b0);    /* 2.168 V: pass */
    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x20030 | POK_EN_SEL | (1u << 12));
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, 0);
    qtest_writel(qts, REG(0x18134), 0x8000008c);    /* 1.432 V: fail */
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, EV(89));
    qtest_quit(qts);
}

/*
 * POK_SA (VDDA_PMIC_IN on VMON1_ER_VSYS, POR output 3, event 78): the pin
 * against 0.45 V, OVER_VOLT_DET at bit 0 (TRM Table 5-15). POR_POKLVA
 * (VDDA_POR_WKUP OV, output 1, event 74) with TI SDL's trigger 12.
 */
static void test_por_sa(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    qtest_writel(qts, PRG_PP_POR_CTRL, 0x2001f | POK_EN_SEL);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, 0);
    set_mv(qts, "pok-vdda-pmic-in-mv", 440);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, EV(78));
    set_mv(qts, "pok-vdda-pmic-in-mv", 534);
    qtest_writel(qts, POK_VDDA_PMIC_IN, 0x80000001); /* OV: 0.534 > 0.45 */
    qtest_clock_step(qts, SETTLED);
    esm_clear(qts, 2, EV(78));
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, EV(78));
    qtest_writel(qts, POK_VDDA_PMIC_IN, 0x80000000);
    qtest_writel(qts, REG(0x18088), 0x8000008c);    /* POKLVA 1.432 V */
    qtest_clock_step(qts, SETTLED);
    esm_clear(qts, 2, EV(78) | EV(74));
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, EV(74));
    qtest_quit(qts);
}

/*
 * Timing (TRM 5.2.3.1.1, 5.2.3.1.2, 5.2.3.1.5): an enabled POK settles
 * 15 us, then DEGLITCH_SEL's 4/8/12/16 samples of 1.25 us must all fail.
 * DEGLITCH_SEL 0 (4 samples): no event at 15 us, one by 25 us;
 * DEGLITCH_SEL 3 (16 samples): none at 30 us, one by 40 us.
 */
static void test_deglitch(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    set_supply(qts, "pok-vdd-core", "uv");
    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x0007f | POK_EN_SEL);
    qtest_clock_step(qts, 15 * US);
    g_assert_cmphex(esm_raw2(qts), ==, 0);
    qtest_clock_step(qts, 10 * US);
    g_assert_cmphex(esm_raw2(qts), ==, EV(92));
    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x3007f);   /* off */
    qtest_clock_step(qts, 5 * US);
    esm_clear(qts, 2, EV(92));
    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x3007f | POK_EN_SEL);
    qtest_clock_step(qts, 30 * US);
    g_assert_cmphex(esm_raw2(qts), ==, 0);
    qtest_clock_step(qts, 10 * US);
    g_assert_cmphex(esm_raw2(qts), ==, EV(92));
    qtest_quit(qts);
}

/*
 * A glitch shorter than the deglitch window is filtered: a fault that
 * lasts 2 samples with DEGLITCH_SEL 0 (4 samples) raises nothing.
 */
static void test_glitch_filtered(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x0007f | POK_EN_SEL);
    qtest_clock_step(qts, SETTLED);
    set_mv(qts, "pok-vdd-core-mv", 400);
    qtest_clock_step(qts, 3 * US);
    set_mv(qts, "pok-vdd-core-mv", 800);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, 0);
    set_mv(qts, "pok-vdd-core-mv", 400);
    qtest_clock_step(qts, 10 * US);
    g_assert_cmphex(esm_raw2(qts), ==, EV(92));
    qtest_quit(qts);
}

/*
 * While the fault lasts the PRG updates the ESM every sample: an event
 * cleared by software latches again (TI SDL clears the event after it
 * sets a threshold and then expects the interrupt); once the fault is
 * gone it stays clear.
 */
static void test_event_repeats(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    set_supply(qts, "pok-vdd-core", "uv");
    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x2007f | POK_EN_SEL);
    qtest_clock_step(qts, SETTLED);
    esm_clear(qts, 2, EV(92));
    g_assert_cmphex(esm_raw2(qts), ==, 0);
    qtest_clock_step(qts, 3 * US);
    g_assert_cmphex(esm_raw2(qts), ==, EV(92));
    set_supply(qts, "pok-vdd-core", "ok");
    qtest_clock_step(qts, 5 * US);
    esm_clear(qts, 2, EV(92));
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, 0);
    qtest_quit(qts);
}

/*
 * Ping-pong (TRM Table 5-19): the UV line compares *_UV_CTRL, the OV line
 * *_OV_CTRL; each phase is 1 + N + 1 samples, so with N = 4 a line is
 * updated every 12 samples (15 us).
 */
static void test_pingpong_lines(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    qtest_writel(qts, REG(0x18120), 0x80000080);    /* VDD_CORE OV 0.725 V */
    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x0007f | POK_EN_SEL | POK_PP_EN);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, EV(93));
    esm_clear(qts, 2, EV(93));
    qtest_clock_step(qts, 16 * US);
    g_assert_cmphex(esm_raw2(qts), ==, EV(93));     /* updated again */
    qtest_writel(qts, REG(0x18120), 0x80000090);    /* OV 0.925 V: pass */
    qtest_writel(qts, REG(0x18110), 0x80000046);    /* UV 1.35 V: fail */
    qtest_clock_step(qts, SETTLED);
    esm_clear(qts, 2, EV(93) | EV(92));
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts), ==, EV(92));
    qtest_quit(qts);
}

/*
 * POK isolation status (workbook sheet 76 POK_ISO_EVENT_SEL, ACTION_EN,
 * ACTION_STAT, ACTION_CLR; TRM SPRUJ52E 5.2.3.1): a VDD_CORE UV (event
 * 92) detection selected by EVENT_SEL bit 0 (OV: bit 1) asserts the
 * enabled actions; ACTION_STAT ISOLATE (1) with ACTION_EN ISOLATE (8),
 * FLUSH (2) with any gasket flush enable (20:16); each stays "until a 1
 * is written to" ACTION_CLR's bit, which reads 0. The model sets the
 * status at the event itself (HW-VERIFY in hw/arm/ti-j784s4-pok.c).
 */
static void test_iso_action(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    /* every action enabled, no event selected: nothing */
    qtest_writel(qts, POK_ISO_ACTION_EN, 0x1f0100);
    set_supply(qts, "pok-vdd-core", "uv");
    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x2007f | POK_EN_SEL);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(esm_raw2(qts) & EV(92), ==, EV(92));
    g_assert_cmphex(qtest_readl(qts, POK_ISO_ACTION_STAT), ==, 0);
    /* only the OV detection selected: the UV event asserts nothing */
    qtest_writel(qts, POK_ISO_EVENT_SEL, 2);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(qtest_readl(qts, POK_ISO_ACTION_STAT), ==, 0);

    /* UV selected, isolate only */
    qtest_writel(qts, POK_ISO_ACTION_EN, 0x100);
    qtest_writel(qts, POK_ISO_EVENT_SEL, 1);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(qtest_readl(qts, POK_ISO_ACTION_STAT), ==, 0x2);
    /* the supply good again: the status stays until cleared */
    set_supply(qts, "pok-vdd-core", "ok");
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(qtest_readl(qts, POK_ISO_ACTION_STAT), ==, 0x2);
    /* the flush clear leaves ISOLATE; the clear register reads 0 */
    qtest_writel(qts, POK_ISO_ACTION_CLR, 0x4);
    g_assert_cmphex(qtest_readl(qts, POK_ISO_ACTION_STAT), ==, 0x2);
    g_assert_cmphex(qtest_readl(qts, POK_ISO_ACTION_CLR), ==, 0);
    qtest_writel(qts, POK_ISO_ACTION_CLR, 0x2);
    g_assert_cmphex(qtest_readl(qts, POK_ISO_ACTION_STAT), ==, 0);
    g_assert_cmphex(qtest_readl(qts, POK_ISO_ACTION_CLR), ==, 0);

    /* one gasket flush (MAIN2MCU MTOG, bit 16) and the isolate: both */
    qtest_writel(qts, POK_ISO_ACTION_EN, 0x10100);
    set_supply(qts, "pok-vdd-core", "uv");
    qtest_clock_step(qts, SETTLED);
    g_assert_cmphex(qtest_readl(qts, POK_ISO_ACTION_STAT), ==, 0x6);
    set_supply(qts, "pok-vdd-core", "ok");
    qtest_clock_step(qts, SETTLED);
    qtest_writel(qts, POK_ISO_ACTION_CLR, 0x6);
    g_assert_cmphex(qtest_readl(qts, POK_ISO_ACTION_STAT), ==, 0);
    qtest_quit(qts);
}

/*
 * The sample clock rests while no sample can differ from the last: a POK
 * failing steadily pulses its WKUP_ESM0 event when its output first fails
 * and then only at the update after a change (here software clearing the
 * event, which latches again at the next update, as /event-repeats
 * expects), not at every 1.25 us. The deglitch window is TI's
 * (5.2.3.1.5), as in /deglitch. Pulses are counted at WKUP_ESM0's input.
 * Static (DEGLITCH_SEL 0, 4 samples): VDD_CORE UV, event 92; ping-pong
 * (N 4, each line updated every 12 samples): VDD_CORE OV, event 93.
 */
static void test_steady_fault(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    qtest_irq_intercept_in(qts, "/machine/soc/wkup_esm0");
    set_supply(qts, "pok-vdd-core", "uv");
    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x0007f | POK_EN_SEL);
    qtest_clock_step(qts, 15 * US);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 92), ==, 0);
    qtest_clock_step(qts, 10 * US);         /* fails at 20 us */
    g_assert_cmpuint(qtest_get_irq_raises(qts, 92), ==, 1);
    g_assert_cmphex(esm_raw2(qts), ==, EV(92));
    qtest_clock_step(qts, SETTLED);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 92), ==, 1);
    /* cleared while the fault lasts: latched again at the next update */
    esm_clear(qts, 2, EV(92));
    g_assert_cmphex(esm_raw2(qts), ==, 0);
    qtest_clock_step(qts, 2 * US);
    g_assert_cmphex(esm_raw2(qts), ==, EV(92));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 92), ==, 2);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 92), ==, 2);
    /* the fault goes, then comes back: the 4-sample window again */
    set_supply(qts, "pok-vdd-core", "ok");
    qtest_clock_step(qts, 2 * US);
    esm_clear(qts, 2, EV(92));
    set_supply(qts, "pok-vdd-core", "uv");
    qtest_clock_step(qts, 4 * US);          /* 3 samples */
    g_assert_cmphex(esm_raw2(qts), ==, 0);
    qtest_clock_step(qts, 2 * US);          /* the 4th */
    g_assert_cmphex(esm_raw2(qts), ==, EV(92));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 92), ==, 3);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 92), ==, 3);

    /* ping-pong */
    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x0007f);
    set_supply(qts, "pok-vdd-core", "ok");
    qtest_writel(qts, REG(0x18120), 0x80000080);    /* VDD_CORE OV 0.725 V */
    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x0007f | POK_EN_SEL | POK_PP_EN);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 93), ==, 1);
    g_assert_cmphex(esm_raw2(qts) & EV(93), ==, EV(93));
    qtest_clock_step(qts, SETTLED);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 93), ==, 1);
    esm_clear(qts, 2, EV(93));
    qtest_clock_step(qts, 16 * US);         /* the OV line's next update */
    g_assert_cmphex(esm_raw2(qts) & EV(93), ==, EV(93));
    g_assert_cmpuint(qtest_get_irq_raises(qts, 93), ==, 2);
    qtest_clock_step(qts, SETTLED);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 93), ==, 2);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 92), ==, 3);
    qtest_quit(qts);
}

static const char *mig_status(QTestState *qts)
{
    static char buf[32];
    QDict *rsp = qtest_qmp(qts, "{ 'execute': 'query-migrate' }");
    QDict *ret = qdict_get_qdict(rsp, "return");

    g_assert(ret);
    g_strlcpy(buf, qdict_haskey(ret, "status") ?
              qdict_get_str(ret, "status") : "none", sizeof(buf));
    qobject_unref(rsp);
    return buf;
}

static void mig_wait(QTestState *qts)
{
    for (int i = 0; i < 60000; i++) {
        const char *st = mig_status(qts);

        g_assert_cmpstr(st, !=, "failed");
        if (!strcmp(st, "completed")) {
            return;
        }
        g_usleep(1000);
    }
    g_assert_not_reached();
}

/* Save @qts to @path; true if the stream holds the POK subsection */
static bool mig_save_has_pok(QTestState *qts, const char *path)
{
    g_autofree char *uri = g_strdup_printf("file:%s", path);
    g_autofree char *buf = NULL;
    static const char name[] = "ti-j784s4/pok";
    gsize len;

    qtest_qmp_assert_success(qts, "{ 'execute': 'migrate', "
                             "'arguments': { 'uri': %s } }", uri);
    mig_wait(qts);
    g_assert_true(g_file_get_contents(path, &buf, &len, NULL));
    return memmem(buf, len, name, sizeof(name) - 1) != NULL;
}

/*
 * Migration: the SoC's "ti-j784s4/pok" subsection goes only when the POK
 * state is away from what reset leaves (a supply forced or off nominal, a
 * POK watched, the clock running). A forced supply goes with it (version
 * 2): the destination sees VDD_CORE still low, its event latched, and,
 * with the event cleared, latches it again at the next update.
 */
static void test_migrate(void)
{
    g_autofree char *dir = g_dir_make_tmp("j784s4-pok-mig-XXXXXX", NULL);
    g_autofree char *p1 = g_strdup_printf("%s/mig1", dir);
    g_autofree char *p2 = g_strdup_printf("%s/mig2", dir);
    g_autofree char *uri2 = g_strdup_printf("file:%s", p2);
    QTestState *src, *dst;
    QDict *r;

    g_assert(dir);
    /* reset's resync sample taken: nothing to send */
    src = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    qtest_clock_step(src, 10 * US);
    g_assert_false(mig_save_has_pok(src, p1));
    qtest_quit(src);

    src = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    set_supply(src, "pok-vdd-core", "uv");
    qtest_writel(src, PRG_PP_MAIN_CTRL, 0x2007f | POK_EN_SEL);
    qtest_clock_step(src, SETTLED);
    g_assert_cmphex(esm_raw2(src), ==, EV(92));
    g_assert_true(mig_save_has_pok(src, p2));
    qtest_quit(src);

    dst = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off -incoming defer");
    qtest_qmp_assert_success(dst, "{ 'execute': 'migrate-incoming', "
                             "'arguments': { 'uri': %s } }", uri2);
    mig_wait(dst);
    r = qtest_qmp(dst, "{ 'execute': 'qom-get', 'arguments': "
                  "{ 'path': '/machine/soc', 'property': 'pok-vdd-core' } }");
    g_assert_cmpstr(qdict_get_str(r, "return"), ==, "uv");
    qobject_unref(r);
    g_assert_cmphex(esm_raw2(dst), ==, EV(92));
    esm_clear(dst, 2, EV(92));
    g_assert_cmphex(esm_raw2(dst), ==, 0);
    qtest_clock_step(dst, 2 * US);
    g_assert_cmphex(esm_raw2(dst), ==, EV(92));
    qtest_quit(dst);

    unlink(p1);
    unlink(p2);
    rmdir(dir);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-pok/reset-values", test_reset_values);
    qtest_add_func("/j784s4-pok/write-masks", test_write_masks);
    qtest_add_func("/j784s4-pok/por-stat", test_por_stat);
    qtest_add_func("/j784s4-pok/device-reset", test_device_reset);
    qtest_add_func("/j784s4-pok/proxy", test_proxy);
    qtest_add_func("/j784s4-pok/healthy", test_healthy);
    qtest_add_func("/j784s4-pok/vdd-core-uv", test_vdd_core_uv);
    qtest_add_func("/j784s4-pok/vddr-mcu-ov", test_vddr_mcu_ov);
    qtest_add_func("/j784s4-pok/pingpong-por", test_pingpong_por);
    qtest_add_func("/j784s4-pok/disabled", test_disabled);
    qtest_add_func("/j784s4-pok/event-reset", test_event_reset);
    qtest_add_func("/j784s4-pok/core-uv-threshold", test_core_uv_threshold);
    qtest_add_func("/j784s4-pok/core-ov-threshold", test_core_ov_threshold);
    qtest_add_func("/j784s4-pok/1p8-3p3-threshold", test_1p8_3p3_threshold);
    qtest_add_func("/j784s4-pok/por-sa", test_por_sa);
    qtest_add_func("/j784s4-pok/deglitch", test_deglitch);
    qtest_add_func("/j784s4-pok/glitch-filtered", test_glitch_filtered);
    qtest_add_func("/j784s4-pok/event-repeats", test_event_repeats);
    qtest_add_func("/j784s4-pok/pingpong-lines", test_pingpong_lines);
    qtest_add_func("/j784s4-pok/iso-action", test_iso_action);
    qtest_add_func("/j784s4-pok/steady-fault", test_steady_fault);
    qtest_add_func("/j784s4-pok/migrate", test_migrate);
    return g_test_run();
}
