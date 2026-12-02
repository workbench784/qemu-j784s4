/*
 * TI J784S4: POK supervision (power-OK voltage monitors, PRG/PRG_PP)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The POK and PRG registers themselves are WKUP_CTRL_MMR0 partition 6
 * (j784s4_wkup_pok_regs in ti-j784s4.c). This file is what they do: each
 * POK compares its supply with the threshold its CTRL register sets, its
 * PRG samples and filters the comparator, and a filtered failure pulses
 * the POK's WKUP_ESM0 event.
 *
 * Read (TRM SPRUJ52E):
 * - 5.2.3.1.1: a POK is a comparator against 0.45 V of its tap (VDD_MON,
 *   VDD_MON1P8, VDD_MON3P3) divided by its CTRL register; OVER_VOLT_DET
 *   (bit 7) selects the direction: UV fails when the supply is below the
 *   threshold, OV when above. POK_TRIM [6:0] gives the threshold (Table
 *   5-18): CORE UV 0.475 V + 12.5 mV x trim, CORE OV 0.725 V + 12.5 mV x
 *   trim; 1P8 UV 0.7775 V + 20.45 mV x trim, 1P8 OV 1.1865 V + 20.45 mV x
 *   trim; 3P3 UV 1.425 V + 37.5 mV x trim, 3P3 OV 2.175 V + 37.5 mV x
 *   trim. POK_SA (IPOK_VDDA_PMIC_IN on VMON1_ER_VSYS) compares the pin
 *   with 0.45 V, OVER_VOLT_DET at bit 0 (Table 5-15). A new threshold
 *   settles in 9 us, an enabled comparator in 15 us.
 * - Table 5-16: each POK's PRG, tap and direction; Table 5-17 its CTRL
 *   registers.
 * - 5.2.3.1.2 / Table 5-19: a POK is on when POK_EN_SEL (PRG ctrl bit 15)
 *   and its enable bit are set. PRG_PP: OV_SEL clear and POK_PP_EN clear:
 *   the *_UV_CTRL threshold continuously; OV_SEL set: *_OV_CTRL
 *   continuously; POK_PP_EN set: *_UV_CTRL in the UV phase, *_OV_CTRL in
 *   the OV phase. The PRG samples every 1.25 us (CLK_12M_RC / 16); the
 *   output fails only when all of DEGLITCH_SEL's 4/8/12/16 samples fail.
 * - 5.2.3.1.5: static: a sliding window, updated every 1.25 us;
 *   ping-pong: each phase is 1 settle sample + N samples + 1 update.
 * - Data sheet SPRSP79D 6.4: nominal supplies (the pok-<supply>-mv
 *   defaults): VDD_CORE, VDD_CPU, VDD_MCU 0.8 V, VDDAR_* 0.85 V, VDDA_*
 *   1.8 V; 8.x (VMON1_ER_VSYS) a 5 V VSYS through 4.81 k / 40.2 k: 0.534 V.
 *
 * From TI's driver (SDL 11.02, src/sdl/pok/soc/j784s4/sdl_soc_pok.h and
 * src/ip/pok/soc/j784s4/sdl_ip_pok_defs.c): which POK drives which
 * WKUP_ESM0 event (the TRM is silent), and the register pairs:
 *   WKUP_PRG_MCU_3POKS0 = PRG_PP_MCU: out 0 CAP_VDDS_MCU_GEN, 1
 *     VDDSHV_WKUP_GEN, 2 VDDR_MCU (UV 64 + 2n, OV 65 + 2n);
 *   WKUP_PRG0 = PRG_PP_MAIN: out 0 VMON_EXT_MAIN_1P8, 1 VMON_EXT_MAIN_3P3,
 *     2 VDD_CORE, 3 VDD_CPU, 4 VDDR_CORE, 5 VMON_EXT, 6 VDD_CPU1 (UV
 *     88 + 2n, OV 89 + 2n);
 *   WKUP_PRG_MCU0 = PRG_POR: out 0 VDD_MCU UV (POKLVB), 1 VDDA_MCU OV
 *     (POKLVA), 2 VDDA_MCU UV (POKHV), 3 VDDA_PMIC_IN, 4 VDD_MCU OV
 *     (72 + 2n).
 * HW-VERIFY(pok): the POK-to-WKUP_ESM0 event map is TI SDL's j784s4 sdl_soc_pok.h (VDD_CORE UV 92, VDDR_MCU OV 69, POR POKLVA OV 74, VDDA_PMIC_IN 78); TI: TRM SPRUJ52E 5.2.3.1 and the appendix name the PRG outputs, not their POKs; TI's SDL example page shows intSrc 0x53 / 0x47 for the same two faults (another SoC's numbers, by its POK IDs); check: U-Boot, WKUP partition 6 unlocked (mw.l 0x43019008 0x68ef3490; mw.l 0x4301900c 0xd172bc5a), mw.l 0x43018110 0x80000046 (VDD_CORE UV threshold 1.35 V), mw.l 0x43018210 0x0002807f, md.l 0x42080440 1: bit 28 (event 92) set; restore 0x43018210 0x0002007f and 0x43018110 0x80000000 at once
 *
 * Model choices (not TI's):
 * - a supply is a voltage (pok-<supply>-mv, default nominal) or forced:
 *   pok-<supply> = uv reads 0 V, ov 100 V, ok the voltage;
 * HW-VERIFY(pok): Table 5-18's formulas are applied to every POK_TRIM value 0-127, also outside the ranges the table lists (e.g. 1P8 UV below 0x20); TI: Table 5-18 lists the rows 0x00-0x4A per column with "..." and gives the formulas; check: CTRL_MMR POK_VDD_CORE_UV_CTRL 0x43018110 trim 0x7f (UV 2.06 V) on a 0.8 V rail must fail (event 92 raw status)
 * HW-VERIFY(pok): hysteresis (HYST_EN) is not modelled; TI: 5.2.3.1.1 treats hysteresis as irrelevant since the supply should sit well clear of the threshold, and gives no hysteresis value;
 check: sweep a POK_TRIM step by step across the rail and back with HYST_EN 1 and 0, read the event raw status at each step
 * HW-VERIFY(pok): during the 15 us enable settle and the 9 us threshold settle the PRG sees a pass, and in ping-pong mode the UV line's failure comes only from the *_UV_CTRL comparison and the OV line's from *_OV_CTRL, each with its own OVER_VOLT_DET; TI: 5.2.3.1.6 says to discard the initial state after enable (it may be anything), Table 5-19 names the threshold registers per phase, silent on the line; check: enable VDD_CORE in ping-pong with only the OV threshold below the rail (0x43018120 = 0x80000080) and read event 93 set, 92 clear
 * HW-VERIFY(pok): while the filtered output fails the PRG gives its WKUP_ESM0 pulse event one pulse at each update (every 1.25 us static, every 2 x (N + 2) x 1.25 us per line in ping-pong), so an event cleared while the fault lasts latches again; TI: the appendix names the lines ESM_PLS_EVENT, 5.2.3.1.5 "the ESM sees an update ... every 1.25 us"; TI's SDL (SDL_POK_Thres_config_seq) clears the event after the new threshold and expects the interrupt after; check: with a POK failing (as above) clear WKUP_ESM0 raw bit 28 (write 1 to 0x42080440) and read it back set within 100 us
 * The supplies' states and voltages are this model's inputs, not TI's
 * registers. The 1.25 us clock runs only while a sample can differ from
 * the last with nothing changed from outside: a POK settling, a static
 * deglitch window filling, a ping-pong cycle begun on a change. A POK
 * that fails steadily needs no clock: its further updates would only
 * pulse an event the ESM already holds. A change (a POK or PRG register,
 * a supply, software clearing WKUP_ESM0's raw status) starts the clock
 * again, so an event cleared while the fault lasts latches again at the
 * next update, as above.
 *
 * The power glitch detectors (PGD), read from TRM 5.2.3.2.3 (Figure 5-6,
 * Table 5-21), sheet 76 *_GLDTC_CTRL / *_GLDTC_STAT and the appendix
 * (interrupt inputs of WKUP_ESM0):
 * - seven detectors, each on the supply Table 5-21 gives: IPGD_VDD_MCU_
 *   CORE VDD_MCU, _MCU_MEM VDDR_MCU, _CPU_CORE VDD_CPU, _MAIN_CORE
 *   VDD_CORE, _CPU_MEM VDDR_CPU, _MAIN_MEM VDDR_CORE, _CPU1_CORE (the
 *   table: VDD_CORE; here the pok-vdd-cpu1 supply, as its POKs);
 * - GLDTC_CTRL PWDB (31) and RSTB (30) both 1: the two comparators
 *   latch their flags; either 0 clears them (Figure 5-6: the AND of the
 *   two enables resets the latches; the Note: clearing RSTB clears the
 *   STAT flag); THRESH_HI_SEL (13:8) 93.5 % to 140 %, THRESH_LO_SEL
 *   (5:0) 106.5 % to 60 % of the monitored voltage, LP_FILTER_SEL
 *   (18:16) the low-pass filter's bandwidth, 150 kHz to 15 kHz;
 * - GLDTC_STAT THRESH_HI_FLAG (8), THRESH_LOW_FLAG (0);
 * - the flags are WKUP_ESM0 level events: VDD_MCU 20 (low) / 21 (high),
 *   VDDR_MCU 22 / 23, VDD_CORE 24 / 25, VDDR_CORE 26 / 27, VDD_CPU 28 /
 *   29, VDDR_CPU 30 / 31; the appendix gives none for VDD_CPU1.
 * HW-VERIFY(pok): each comparator compares the supply with its low-pass filtered self (a first-order filter at the LP_FILTER_SEL bandwidth) scaled by the threshold: the high flag sets when the supply is above THRESH_HI x the filtered supply, the low flag when it is below THRESH_LO x the filtered supply, so a step is a glitch and a slow drift is not; TI: Figure 5-6 draws the supply through the threshold resistors and through the programmable filter into each comparator and the sheet calls the thresholds "a percentage of the monitored voltage", silent on the filter's order and on which input is scaled; check: on a board with a programmable VDD_CORE regulator (TPS6594 BUCK, I2C VOUT) write 0x43018190 = 0xc0042121 (VDD_CORE GLDTC: enabled, 60 kHz, 110 % / 90 %), step VDD_CORE down by 15 % in one VOUT write and read 0x430181b0 bit 0 set; clear and set bit 30, ramp it back up in 1 % steps 1 ms apart and read the register 0
 * Here the comparators (ti_j784s4_pgd_cmp()), evaluated when the supply
 * or GLDTC_CTRL changes and once the filter has settled (5 time constants
 * later); ti-j784s4.c's j784s4_gldtc_update() latches them (ORed with its
 * "gldtc-glitch" gpio-in lines), clears the flags and drives WKUP_ESM0.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include <math.h>
#include "qapi/error.h"
#include "qapi/visitor.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "migration/vmstate.h"
#include "qemu/timer.h"
#include "hw/arm/ti-j784s4.h"

#define POK_SAMPLE_NS   1250    /* CLK_12M_RC / 16 (TRM 5.2.3.1.2) */
#define POK_EN_SETTLE   12      /* 15 us comparator enable settle */
#define POK_THR_SETTLE  8       /* 9 us threshold settle, rounded up */

enum { POK_OK, POK_UV, POK_OV };
enum { TAP_CORE, TAP_1P8, TAP_3P3, TAP_SA };
enum { PRG_MCU, PRG_MAIN, PRG_POR };

static const char *const pok_state_names[] = { "ok", "uv", "ov" };

static const QEnumLookup pok_lookup = {
    .array = pok_state_names,
    .size = ARRAY_SIZE(pok_state_names),
};

/* The monitored supplies, index into pok_supply / pok_mv. */
static const struct {
    const char *name;
    uint32_t mv;            /* nominal, data sheet SPRSP79D 6.4 */
} pok_supplies[TI_J784S4_POK_SUPPLIES] = {
    /* HW-VERIFY(pok): VDDSHV0_MCU (POK VDDSHV_WKUP_GEN, VDD_MON3P3 tap) runs at 3.3 V on the EVM; TI: TRM Table 5-16 gives the 3P3 tap, the data sheet allows 1.8 V or 3.3 V for VDDSHV*; check: EVM schematic VDDSHV0_MCU rail, or measure it */
    { "vddshv-wkup-gen", 3300 },
    { "vddr-mcu", 850 },            /* VDDAR_MCU */
    /* HW-VERIFY(pok): CAP_VDDS0_MCU (POK VMON_CAP_MCU_GEN, 1P8 tap) is 1.8 V; TI: TRM Table 5-16 gives the 1P8 tap, the data sheet calls the ball an external capacitor connection, no voltage; check: measure CAP_VDDS0_MCU (ball L27) on the EVM */
    { "vmon-cap-mcu-gen", 1800 },
    { "vdd-core", 800 },
    { "vdd-cpu", 800 },             /* VMON2_IR_VCPU, boot voltage */
    { "vddr-core", 850 },           /* VDDAR_CORE */
    { "vmon-ext", 1800 },           /* VMON3_IR_VEXT1P8 */
    { "vmon-ext-main1p8", 1800 },   /* VMON4_IR_VEXT1P8 */
    { "vmon-ext-main3p3", 3300 },   /* VMON5_IR_VEXT3P3 */
    { "vdd-cpu1", 800 },            /* Table 5-16: VDD_CORE */
    { "vdda-por-wkup", 1800 },
    { "vdd-mcu", 800 },
    /* HW-VERIFY(pok): VMON1_ER_VSYS reads 0.534 V (5 V VSYS through the data sheet's example divider 4.81 k / 40.2 k); TI: SPRSP79D 8.x System Power Supply Monitor gives the example, not the EVM's divider; check: measure VMON1_ER_VSYS (ball K28) on the EVM */
    { "vdda-pmic-in", 534 },
    { "vddr-cpu", 850 },            /* VDDAR_CPU: PGD only, no POK */
};

/* The supplies before vddr-cpu: those "ti-j784s4/pok" migrates */
#define POK_SUPPLIES_V2 13

/* pok_supplies[] of the glitch detectors */
enum {
    SUP_VDDR_MCU = 1, SUP_VDD_CORE = 3, SUP_VDD_CPU = 4, SUP_VDDR_CORE = 5,
    SUP_VDD_CPU1 = 9, SUP_VDD_MCU = 11, SUP_VDDR_CPU = 13,
};

/* The PRG control registers (WKUP_CTRL_MMR0 offsets) */
static const struct {
    hwaddr ctrl;
    bool pp;
} pok_prg[TI_J784S4_POK_PRGS] = {
    [PRG_MCU] = { 0x18200, true },
    [PRG_MAIN] = { 0x18210, true },
    [PRG_POR] = { 0x18208, false },
};

/* One PRG output line to WKUP_ESM0: a POK seen through one CTRL register */
static const struct {
    uint8_t prg;
    uint8_t en;             /* enable bit (and OV_SEL 8 + en) */
    bool ov;                /* the OV line of a PRG_PP POK */
    uint8_t supply;
    uint8_t tap;
    uint32_t reg;           /* the POK CTRL register */
    uint8_t event;          /* WKUP_ESM0 event */
} pok_lines[TI_J784S4_POK_LINES] = {
    { PRG_MCU, 2, false, 2, TAP_1P8, 0x1801c, 64 },  /* CAP_VDDS_MCU_GEN */
    { PRG_MCU, 2, true, 2, TAP_1P8, 0x1802c, 65 },
    { PRG_MCU, 0, false, 0, TAP_3P3, 0x18014, 66 },  /* VDDSHV_WKUP_GEN */
    { PRG_MCU, 0, true, 0, TAP_3P3, 0x18024, 67 },
    { PRG_MCU, 1, false, 1, TAP_CORE, 0x18018, 68 }, /* VDDR_MCU */
    { PRG_MCU, 1, true, 1, TAP_CORE, 0x18028, 69 },
    { PRG_MAIN, 4, false, 7, TAP_1P8, 0x18130, 88 }, /* VMON_EXT_MAIN1P8 */
    { PRG_MAIN, 4, true, 7, TAP_1P8, 0x18134, 89 },
    { PRG_MAIN, 5, false, 8, TAP_3P3, 0x18138, 90 }, /* VMON_EXT_MAIN3P3 */
    { PRG_MAIN, 5, true, 8, TAP_3P3, 0x1813c, 91 },
    { PRG_MAIN, 0, false, 3, TAP_CORE, 0x18110, 92 }, /* VDD_CORE */
    { PRG_MAIN, 0, true, 3, TAP_CORE, 0x18120, 93 },
    { PRG_MAIN, 1, false, 4, TAP_CORE, 0x18114, 94 }, /* VDD_CPU */
    { PRG_MAIN, 1, true, 4, TAP_CORE, 0x18124, 95 },
    { PRG_MAIN, 2, false, 5, TAP_CORE, 0x1811c, 96 }, /* VDDR_CORE */
    { PRG_MAIN, 2, true, 5, TAP_CORE, 0x1812c, 97 },
    { PRG_MAIN, 3, false, 6, TAP_1P8, 0x18118, 98 }, /* VMON_EXT */
    { PRG_MAIN, 3, true, 6, TAP_1P8, 0x18128, 99 },
    { PRG_MAIN, 6, false, 9, TAP_CORE, 0x18140, 100 }, /* VDD_CPU1 */
    { PRG_MAIN, 6, true, 9, TAP_CORE, 0x18144, 101 },
    { PRG_POR, 2, false, 11, TAP_CORE, 0x18084, 72 }, /* POR_POKLVB UV */
    { PRG_POR, 1, false, 10, TAP_1P8, 0x18088, 74 },  /* POR_POKLVA OV */
    { PRG_POR, 0, false, 10, TAP_1P8, 0x18080, 76 },  /* POR_POKHV UV */
    { PRG_POR, 4, false, 12, TAP_SA, 0x18010, 78 },   /* VDDA_PMIC_IN */
    { PRG_POR, 3, false, 11, TAP_CORE, 0x18020, 80 }, /* VDD_MCU OV */
};

static uint32_t pok_reg(TIJ784S4State *s, hwaddr off)
{
    uint32_t v = 0;

    ti_k3_ctrlmmr_rw_get(&s->wkup_ctrlmmr, off, &v);
    return v;
}

/* The supply as its POK sees it, in uV */
static int64_t pok_supply_uv(TIJ784S4State *s, int i)
{
    switch (s->pok_supply[i]) {
    case POK_UV:
        return 0;
    case POK_OV:
        return 100000000;
    default:
        return (int64_t)s->pok_mv[i] * 1000;
    }
}

/* TRM Tables 5-14, 5-15 and 5-18: does this comparator fail? */
static bool pok_compare(int tap, uint32_t cfg, int64_t v)
{
    bool ovd = cfg & (tap == TAP_SA ? 1u : 0x80u);
    int64_t t = cfg & 0x7f, thr;

    switch (tap) {
    case TAP_CORE:
        thr = (ovd ? 725000 : 475000) + t * 12500;
        break;
    case TAP_1P8:
        thr = (ovd ? 1186500 : 777500) + t * 20450;
        break;
    case TAP_3P3:
        thr = (ovd ? 2175000 : 1425000) + t * 37500;
        break;
    default:
        thr = 450000;
        break;
    }
    return ovd ? v > thr : v < thr;
}

/* The comparator config that matters for settling: OVER_VOLT_DET, trim */
static uint32_t pok_cfg_bits(int tap, uint32_t cfg)
{
    return cfg & (tap == TAP_SA ? 1u : 0xffu);
}

/* N of DEGLITCH_SEL (bits 17:16): 4, 8, 12 or 16 samples */
static int pok_deglitch(uint32_t ctrl)
{
    return 4 * (((ctrl >> 16) & 3) + 1);
}

/* Is the line watched, and is it in ping-pong? */
static bool pok_line_on(uint32_t ctrl, int l, bool *pp)
{
    bool on = (ctrl & BIT(15)) && (ctrl & BIT(pok_lines[l].en));

    *pp = false;
    if (!pok_prg[pok_lines[l].prg].pp) {
        return on;
    }
    if (ctrl & BIT(8 + pok_lines[l].en)) {          /* OV_SEL */
        return on && pok_lines[l].ov;
    }
    if (ctrl & BIT(19)) {                           /* POK_PP_EN */
        *pp = on;
        return on;
    }
    return on && !pok_lines[l].ov;
}

/*
 * POK isolation (sheet 76 POK_ISO_EVENT_SEL / ACTION_EN / ACTION_STAT /
 * ACTION_CLR, WKUP_CTRL_MMR0 0x18380-0x1838c): a VDD_CORE UV (EVENT_SEL
 * bit 0) or OV (bit 1) detection that is selected asserts the enabled
 * actions, the timeout gasket flushes (ACTION_EN 20:16) and the isolate
 * (8); ACTION_STAT FLUSH (2) and ISOLATE (1) show them "until a 1 is
 * written to" ACTION_CLR's bit of the same number, which reads 0.
 * Not modelled: what the flush and the isolation do to the bus (the
 * gaskets' effect), so MAIN accesses go on working.
 */
/* HW-VERIFY(ctrl): ACTION_STAT ISOLATE sets at the selected POK event itself, with no delay after the enabled flushes ("after all enabled flush signals have been asserted for 4 of their respective time-out gasket clocks"), and only the VDD_CORE UV/OV detections (WKUP_ESM0 events 92/93) count; TI: workbook sheet 76 POK_ISO_EVENT_SEL names only VDD_CORE UV and OV, POK_ISO_ACTION_EN gives the 4-clock order, silent on the time to the status; check: U-Boot on the EVM with WKUP partition 6 unlocked (mw.l 0x43019008 0x68ef3490; mw.l 0x4301900c 0xd172bc5a): mw.l 0x43018380 1; mw.l 0x43018384 0x100 (isolate only, no flush); then a VDD_CORE UV threshold above the rail as in the event map check (mw.l 0x43018110 0x80000046; mw.l 0x43018210 0x0002807f) and md.l 0x43018388 1 reads 2; this isolates the MAIN domain: run it from the MCU R5F over JTAG, not from the A72 */
#define POK_ISO_EVENT_SEL       0x18380
#define POK_ISO_ACTION_EN       0x18384
#define POK_ISO_ACTION_STAT     0x18388
#define POK_ISO_ACTION_CLR      0x1838c
#define POK_ISO_FLUSH_EN        0x1f0000u
#define POK_ISO_ISOLATE_EN      0x100u
#define POK_ISO_STAT_FLUSH      0x4u
#define POK_ISO_STAT_ISOLATE    0x2u
#define POK_EVENT_VDD_CORE_UV   92
#define POK_EVENT_VDD_CORE_OV   93

static void pok_iso(TIJ784S4State *s, int l)
{
    uint32_t sel = pok_reg(s, POK_ISO_EVENT_SEL), en, stat = 0;

    if (!((pok_lines[l].event == POK_EVENT_VDD_CORE_UV && (sel & 1)) ||
          (pok_lines[l].event == POK_EVENT_VDD_CORE_OV && (sel & 2)))) {
        return;
    }
    en = pok_reg(s, POK_ISO_ACTION_EN);
    if (en & POK_ISO_FLUSH_EN) {
        stat |= POK_ISO_STAT_FLUSH;
    }
    if (en & POK_ISO_ISOLATE_EN) {
        stat |= POK_ISO_STAT_ISOLATE;
    }
    if (stat) {
        ti_k3_ctrlmmr_rw_force(&s->wkup_ctrlmmr, POK_ISO_ACTION_STAT, stat,
                               stat);
    }
}

static void pok_pulse(TIJ784S4State *s, int l)
{
    DeviceState *esm = s->esm[TI_J784S4_ESM_WKUP];
    qemu_irq irq;

    if (!esm) {
        return;
    }
    irq = qdev_get_gpio_in(esm, pok_lines[l].event);
    qemu_irq_raise(irq);
    qemu_irq_lower(irq);
    pok_iso(s, l);
}

/*
 * One 1.25 us sample of every PRG. True while the next sample can differ
 * with no change from outside: a POK settling, a static deglitch window
 * filling (failing samples, output not yet failed), a ping-pong cycle
 * that began on a change or saw a POK settling (pok_dirty). A static POK
 * failing steadily, and a ping-pong PRG whose last whole cycle saw no
 * change, give the same result at every further update.
 */
static bool pok_sample(TIJ784S4State *s)
{
    uint32_t ctrl[TI_J784S4_POK_PRGS];
    bool busy = false, pp_used[TI_J784S4_POK_PRGS] = { false };

    for (int p = 0; p < TI_J784S4_POK_PRGS; p++) {
        ctrl[p] = pok_reg(s, pok_prg[p].ctrl);
        if (!s->pok_phase[p]) {
            s->pok_dirty[p] = false;    /* a ping-pong cycle begins */
        }
    }
    for (int l = 0; l < TI_J784S4_POK_LINES; l++) {
        int p = pok_lines[l].prg, n = pok_deglitch(ctrl[p]);
        int tap = pok_lines[l].tap;
        uint32_t cfg = pok_cfg_bits(tap, pok_reg(s, pok_lines[l].reg));
        bool pp, on = pok_line_on(ctrl[p], l, &pp), fail;

        if (!on) {
            s->pok_active[l] = false;
            s->pok_settle[l] = 0;
            s->pok_fails[l] = 0;
            s->pok_out[l] = false;
            continue;
        }
        if (!s->pok_active[l]) {
            s->pok_active[l] = true;
            s->pok_settle[l] = POK_EN_SETTLE;
            s->pok_fails[l] = 0;
            s->pok_out[l] = false;
        } else if (cfg != s->pok_cfg[l]) {
            s->pok_settle[l] = MAX(s->pok_settle[l], POK_THR_SETTLE);
        }
        s->pok_cfg[l] = cfg;
        fail = pok_compare(tap, cfg, pok_supply_uv(s, pok_lines[l].supply));

        if (!pp) {
            /* static: a sliding window of the last n samples */
            if (s->pok_settle[l]) {
                s->pok_settle[l]--;
                s->pok_fails[l] = 0;
            } else if (fail) {
                s->pok_fails[l] = MIN(s->pok_fails[l] + 1, n);
            } else {
                s->pok_fails[l] = 0;
            }
            s->pok_out[l] = s->pok_fails[l] >= n;
            if (s->pok_out[l]) {
                pok_pulse(s, l);
            }
            if (s->pok_settle[l] || (fail && !s->pok_out[l])) {
                busy = true;
            }
        } else {
            /* ping-pong: UV phase then OV phase, n + 2 samples each */
            int ph = s->pok_phase[p], q = ph - (pok_lines[l].ov ? n + 2 : 0);

            pp_used[p] = true;
            if (s->pok_settle[l]) {
                s->pok_settle[l]--;
            }
            if (q == 0) {
                s->pok_fails[l] = 0;            /* threshold settle */
            } else if (q >= 1 && q <= n) {
                if (fail && !s->pok_settle[l]) {
                    s->pok_fails[l]++;
                }
            } else if (q == n + 1) {
                s->pok_out[l] = s->pok_fails[l] == n;
                if (s->pok_out[l]) {
                    pok_pulse(s, l);
                }
            }
            if (s->pok_settle[l]) {
                s->pok_dirty[p] = true;
            }
        }
    }
    for (int p = 0; p < TI_J784S4_POK_PRGS; p++) {
        int next = (s->pok_phase[p] + 1) % (2 * (pok_deglitch(ctrl[p]) + 2));

        if (!pp_used[p] || (!next && !s->pok_dirty[p])) {
            /* no ping-pong, or a whole cycle with no change: rest at 0 */
            s->pok_phase[p] = 0;
            s->pok_dirty[p] = false;
        } else {
            s->pok_phase[p] = next;
            busy = true;
        }
    }
    return busy;
}

static void pok_tick(void *opaque)
{
    TIJ784S4State *s = opaque;

    if (pok_sample(s)) {
        timer_mod(s->pok_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + POK_SAMPLE_NS);
    }
}

/* Something changed: the next sample takes it in */
static void pok_kick(TIJ784S4State *s)
{
    for (int p = 0; p < TI_J784S4_POK_PRGS; p++) {
        s->pok_dirty[p] = true;
    }
    if (s->pok_timer && !timer_pending(s->pok_timer)) {
        timer_mod(s->pok_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + POK_SAMPLE_NS);
    }
}

/* ---- power glitch detectors: the comparators on the supplies ---- */

/*
 * Table 5-21's supply and sheet 76's GLDTC_CTRL of each detector, in the
 * order of ti-j784s4.c's j784s4_gldtc[] (which latches the flags and
 * drives WKUP_ESM0)
 */
static const struct {
    hwaddr ctrl;
    uint8_t supply;
} pgd_mon[TI_J784S4_GLDTC_NUM] = {
    { 0x18180, SUP_VDD_CPU },       /* IPGD_VDD_CPU_CORE */
    { 0x18184, SUP_VDD_CPU1 },      /* IPGD_VDD_CPU1_CORE */
    { 0x18190, SUP_VDD_CORE },      /* IPGD_VDD_MAIN_CORE */
    { 0x18194, SUP_VDDR_CPU },      /* IPGD_VDD_CPU_MEM */
    { 0x18198, SUP_VDDR_CORE },     /* IPGD_VDD_MAIN_MEM */
    { 0x181c0, SUP_VDD_MCU },       /* IPGD_VDD_MCU_CORE */
    { 0x181c4, SUP_VDDR_MCU },      /* IPGD_VDD_MCU_MEM */
};

/* LP_FILTER_SEL's bandwidth as a time constant 1 / (2 pi f), in ns */
static double pgd_tau_ns(uint32_t ctrl)
{
    static const uint16_t khz[8] = { 150, 125, 100, 80, 60, 45, 30, 15 };

    return 1e6 / (2 * M_PI * khz[(ctrl >> 16) & 7]);
}

/* THRESH_HI_SEL: 93.5 % + 0.5 % steps to 110 %, then 1 % steps to 140 % */
static int pgd_hi_permille(uint32_t ctrl)
{
    int c = (ctrl >> 8) & 0x3f;

    return c <= 0x21 ? 935 + 5 * c : 1100 + 10 * (c - 0x21);
}

/* THRESH_LO_SEL: 106.5 % - 0.5 % steps to 90 %, then 1 % steps to 60 % */
static int pgd_lo_permille(uint32_t ctrl)
{
    int c = ctrl & 0x3f;

    return c <= 0x21 ? 1065 - 5 * c : 900 - 10 * (c - 0x21);
}

/* Detector @i's filter, comparators and timing back at rest on its supply */
static void pgd_settle(TIJ784S4State *s, int i)
{
    s->pgd_in[i] = s->pgd_avg[i] = pok_supply_uv(s, pgd_mon[i].supply);
    s->pgd_t[i] = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    s->pgd_ctrl[i] = pok_reg(s, pgd_mon[i].ctrl);
}

/*
 * Detector @i's comparators now: its filter runs on with the input it
 * had since pgd_t (and the bandwidth of the GLDTC_CTRL then), then both
 * comparators see the supply as it is now against the filtered value.
 */
uint32_t ti_j784s4_pgd_cmp(TIJ784S4State *s, int i)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint32_t ctrl = pok_reg(s, pgd_mon[i].ctrl), cmp = 0;
    int64_t in = pok_supply_uv(s, pgd_mon[i].supply);
    double avg = s->pgd_in[i] + (double)(s->pgd_avg[i] - s->pgd_in[i]) *
                 exp(-(double)(now - s->pgd_t[i]) /
                     pgd_tau_ns(s->pgd_ctrl[i]));

    if ((double)in * 1000 < avg * pgd_lo_permille(ctrl)) {
        cmp |= 1;
    }
    if ((double)in * 1000 > avg * pgd_hi_permille(ctrl)) {
        cmp |= 2;
    }
    s->pgd_avg[i] = llround(avg);
    if (llabs(s->pgd_avg[i] - in) <= 1) {
        s->pgd_avg[i] = in;
    }
    s->pgd_t[i] = now;
    s->pgd_in[i] = in;
    s->pgd_ctrl[i] = ctrl;
    return cmp;
}

/*
 * A supply or a GLDTC_CTRL changed: every detector latches what its
 * comparators give now, and again once its filter has settled (5 time
 * constants on), where a threshold inside the band trips for good.
 */
static void pgd_update(TIJ784S4State *s)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    double wait = 0;

    ti_j784s4_gldtc_changed(s);
    for (int i = 0; i < TI_J784S4_GLDTC_NUM; i++) {
        if (s->pgd_avg[i] != s->pgd_in[i]) {
            wait = MAX(wait, 5 * pgd_tau_ns(s->pgd_ctrl[i]));
        }
    }
    if (wait > 0) {
        timer_mod(s->pgd_timer, now + (int64_t)ceil(wait));
    } else {
        timer_del(s->pgd_timer);
    }
}

static void pgd_tick(void *opaque)
{
    pgd_update(opaque);
}

void ti_j784s4_pok_write(TIJ784S4State *s, hwaddr offset, uint32_t value)
{
    if (offset == POK_ISO_ACTION_CLR) {
        /* W1 clears the ACTION_STAT bit of the same number; reads 0 */
        uint32_t clr = value & (POK_ISO_STAT_FLUSH | POK_ISO_STAT_ISOLATE);

        if (clr) {
            ti_k3_ctrlmmr_rw_force(&s->wkup_ctrlmmr, POK_ISO_ACTION_STAT, 0,
                                   clr);
        }
        ti_k3_ctrlmmr_rw_force(&s->wkup_ctrlmmr, POK_ISO_ACTION_CLR, 0,
                               0xffffffffu);
        return;
    }
    if (offset == POK_ISO_EVENT_SEL || offset == POK_ISO_ACTION_EN) {
        /*
         * A detection already failing counts at once: the sample clock
         * rests in a steady fault (no further pulse), so the selection or
         * enable takes the POK outputs as they stand.
         */
        for (int l = 0; l < TI_J784S4_POK_LINES; l++) {
            if (s->pok_out[l]) {
                pok_iso(s, l);
            }
        }
        return;
    }
    if (offset >= 0x18180 && offset <= 0x181c4) {
        pgd_update(s);
        return;
    }
    if ((offset >= 0x18010 && offset <= 0x1802c) ||
        (offset >= 0x18080 && offset <= 0x18088) ||
        (offset >= 0x18110 && offset <= 0x18144) ||
        (offset >= 0x18200 && offset <= 0x18210)) {
        pok_kick(s);
    }
}

void ti_j784s4_pok_esm_cleared(void *opaque)
{
    pok_kick(opaque);
}

void ti_j784s4_pok_reset(TIJ784S4State *s)
{
    timer_del(s->pok_timer);
    memset(s->pok_cfg, 0, sizeof(s->pok_cfg));
    memset(s->pok_settle, 0, sizeof(s->pok_settle));
    memset(s->pok_fails, 0, sizeof(s->pok_fails));
    memset(s->pok_active, 0, sizeof(s->pok_active));
    memset(s->pok_out, 0, sizeof(s->pok_out));
    memset(s->pok_phase, 0, sizeof(s->pok_phase));
    /* a warm reset keeps the POK registers: watch again what they say */
    pok_kick(s);
    /*
     * The glitch detectors: the filters stand on their supplies (the
     * flags, kept by a warm reset, go to WKUP_ESM0 again at
     * ti_j784s4_reset_end()).
     */
    timer_del(s->pgd_timer);
    for (int i = 0; i < TI_J784S4_GLDTC_NUM; i++) {
        pgd_settle(s, i);
    }
}

void ti_j784s4_pok_realize(TIJ784S4State *s)
{
    s->pok_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, pok_tick, s);
    s->pgd_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, pgd_tick, s);
    for (int i = 0; i < TI_J784S4_GLDTC_NUM; i++) {
        pgd_settle(s, i);
    }
}

void ti_j784s4_pok_instance_init(TIJ784S4State *s)
{
    for (int i = 0; i < TI_J784S4_POK_SUPPLIES; i++) {
        s->pok_mv[i] = pok_supplies[i].mv;
    }
}

static void pok_get(Object *obj, Visitor *v, const char *name,
                    void *opaque, Error **errp)
{
    TIJ784S4State *s = TI_J784S4(obj);
    int st = s->pok_supply[(uintptr_t)opaque];

    visit_type_enum(v, name, &st, &pok_lookup, errp);
}

static void pok_set(Object *obj, Visitor *v, const char *name,
                    void *opaque, Error **errp)
{
    TIJ784S4State *s = TI_J784S4(obj);
    int st;

    if (!visit_type_enum(v, name, &st, &pok_lookup, errp)) {
        return;
    }
    s->pok_supply[(uintptr_t)opaque] = st;
    pok_kick(s);
    if (s->pgd_timer) {
        pgd_update(s);
    }
}

static void pok_get_mv(Object *obj, Visitor *v, const char *name,
                       void *opaque, Error **errp)
{
    TIJ784S4State *s = TI_J784S4(obj);

    visit_type_uint32(v, name, &s->pok_mv[(uintptr_t)opaque], errp);
}

static void pok_set_mv(Object *obj, Visitor *v, const char *name,
                       void *opaque, Error **errp)
{
    TIJ784S4State *s = TI_J784S4(obj);
    uint32_t mv;

    if (!visit_type_uint32(v, name, &mv, errp)) {
        return;
    }
    s->pok_mv[(uintptr_t)opaque] = mv;
    pok_kick(s);
    if (s->pgd_timer) {
        pgd_update(s);
    }
}

void ti_j784s4_pok_class_props(ObjectClass *oc)
{
    for (int i = 0; i < TI_J784S4_POK_SUPPLIES; i++) {
        g_autofree char *name = g_strdup_printf("pok-%s",
                                                pok_supplies[i].name);
        g_autofree char *mv = g_strdup_printf("pok-%s-mv",
                                              pok_supplies[i].name);
        g_autofree char *desc = g_strdup_printf(
            "Supply voltage in mV seen by its POK(s) and glitch detector "
            "(default %u, the data sheet's nominal); compared with the "
            "POK_TRIM threshold and the GLDTC_CTRL thresholds",
            pok_supplies[i].mv);

        object_class_property_add(oc, name, "str", NULL, pok_get, pok_set, NULL,
                                  (void *)(uintptr_t)i);
        object_class_property_set_description(oc, name,
            "Supply state seen by its POK(s) and glitch detector: ok (its "
            "voltage, pok-<supply>-mv), uv (0 V) or ov (100 V)");
        object_class_property_add(oc, mv, "uint32", NULL, pok_get_mv, pok_set_mv,
                                  NULL, (void *)(uintptr_t)i);
        object_class_property_set_description(oc, mv, desc);
    }
}

/*
 * Anything away from the state reset leaves: a supply forced or not at
 * its nominal voltage, a POK watched, a ping-pong cycle or a sample
 * under way. (A POK not watched has its counters and output at 0; its
 * last comparator config is not used until it is watched again.)
 */
static bool pok_vmstate_needed(void *opaque)
{
    TIJ784S4State *s = opaque;

    if (s->pok_timer && timer_pending(s->pok_timer)) {
        return true;
    }
    for (int i = 0; i < POK_SUPPLIES_V2; i++) {
        if (s->pok_supply[i] != POK_OK || s->pok_mv[i] != pok_supplies[i].mv) {
            return true;
        }
    }
    for (int l = 0; l < TI_J784S4_POK_LINES; l++) {
        if (s->pok_active[l]) {
            return true;
        }
    }
    for (int p = 0; p < TI_J784S4_POK_PRGS; p++) {
        if (s->pok_phase[p] || s->pok_dirty[p]) {
            return true;
        }
    }
    return false;
}

const VMStateDescription vmstate_ti_j784s4_pok = {
    .name = "ti-j784s4/pok",
    .version_id = 2,
    .minimum_version_id = 1,
    .needed = pok_vmstate_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_SUB_ARRAY(pok_mv, TIJ784S4State, 0, POK_SUPPLIES_V2),
        VMSTATE_UINT32_ARRAY(pok_cfg, TIJ784S4State, TI_J784S4_POK_LINES),
        VMSTATE_UINT8_ARRAY(pok_settle, TIJ784S4State, TI_J784S4_POK_LINES),
        VMSTATE_UINT8_ARRAY(pok_fails, TIJ784S4State, TI_J784S4_POK_LINES),
        VMSTATE_BOOL_ARRAY(pok_active, TIJ784S4State, TI_J784S4_POK_LINES),
        VMSTATE_BOOL_ARRAY(pok_out, TIJ784S4State, TI_J784S4_POK_LINES),
        VMSTATE_UINT8_ARRAY(pok_phase, TIJ784S4State, TI_J784S4_POK_PRGS),
        VMSTATE_TIMER_PTR(pok_timer, TIJ784S4State),
        VMSTATE_SUB_ARRAY(pok_supply, TIJ784S4State, 0, POK_SUPPLIES_V2, 2,
                          vmstate_info_uint8, uint8_t),
        VMSTATE_BOOL_ARRAY_V(pok_dirty, TIJ784S4State, TI_J784S4_POK_PRGS, 2),
        VMSTATE_END_OF_LIST()
    },
};

/*
 * The glitch detectors' supply side: a filter not yet settled, its settle
 * check pending, or the vddr-cpu supply (no POK) away from its nominal.
 */
static bool pgd_vmstate_needed(void *opaque)
{
    TIJ784S4State *s = opaque;

    if (s->pgd_timer && timer_pending(s->pgd_timer)) {
        return true;
    }
    for (int i = 0; i < TI_J784S4_GLDTC_NUM; i++) {
        if (s->pgd_avg[i] != s->pgd_in[i]) {
            return true;
        }
    }
    return s->pok_supply[SUP_VDDR_CPU] != POK_OK ||
           s->pok_mv[SUP_VDDR_CPU] != pok_supplies[SUP_VDDR_CPU].mv;
}

const VMStateDescription vmstate_ti_j784s4_pgd = {
    .name = "ti-j784s4/pgd",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = pgd_vmstate_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_INT64_ARRAY(pgd_avg, TIJ784S4State, TI_J784S4_GLDTC_NUM),
        VMSTATE_INT64_ARRAY(pgd_t, TIJ784S4State, TI_J784S4_GLDTC_NUM),
        VMSTATE_INT64_ARRAY(pgd_in, TIJ784S4State, TI_J784S4_GLDTC_NUM),
        VMSTATE_UINT32_ARRAY(pgd_ctrl, TIJ784S4State, TI_J784S4_GLDTC_NUM),
        VMSTATE_TIMER_PTR(pgd_timer, TIJ784S4State),
        VMSTATE_UINT32_SUB_ARRAY(pok_mv, TIJ784S4State, POK_SUPPLIES_V2,
                                 TI_J784S4_POK_SUPPLIES - POK_SUPPLIES_V2),
        VMSTATE_UINT8_SUB_ARRAY(pok_supply, TIJ784S4State, POK_SUPPLIES_V2,
                                TI_J784S4_POK_SUPPLIES - POK_SUPPLIES_V2),
        VMSTATE_END_OF_LIST()
    },
};
