/*
 * TI K3 VTM (voltage and thermal manager), J7200-type (J784S4 WKUP_VTM0)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Provenance
 * ----------
 * - Registers: TI SDL vtm/v0 sdlr_vtm.h (mcupsdk-core-k3 41a578ac80c3,
 *   read as a reference, nothing copied) and TI's J784S4 register
 *   spreadsheet (J784S4_Registers_Public_20250808, sheet 249 WKUP_VTM0):
 *   VTM_CFG1 at 0x42040000: PID 0x00 (661B8101h), DEVINFO_PWR0 0x04
 *   (CVD_CT[3:0], TMPSENS_CT[7:4], VD_RTC b12, VTM_VD_MAP[19:16]: VTM
 *   tieoffs, the sheet says 0), per voltage domain v at 0x100 + 0x20 v
 *   DEVINFO / OPPVID / EVT_STAT / EVT_SEL_SET / EVT_SEL_CLR, the
 *   GT_TH1 / GT_TH2 / LT_TH0 interrupt raw-set / enabled-clear / en-set /
 *   en-clr groups at 0x204 / 0x224 / 0x244, per sensor j at 0x300 + 0x20 j
 *   CTRL / STAT (+8) / TH (+0xc) / TH2 (+0x10). VTM_CFG2 (VTM_MMR) at
 *   0x42050000: CLK_CTRL 0x08, MISC_CTRL 0x0c, MISC_CTRL2 0x10,
 *   SAMPLE_CTRL 0x20, per sensor CTRL / TRIM at 0x300 + 0x20 j.
 * - STAT: DATA_OUT[9:0], DATA_VALID b10, EOC_FC_UPDATE b11, GT_TH1 b12,
 *   GT_TH2 b13, LT_TH0 b14, MAXT_OUTRG b15, VD_MAP[19:16] (sdlr_vtm.h).
 * - Sensor count: TRM SPRUJ52E 5.2.4: "only 7 temperature sensors and 3
 *   voltage domains"; TI's dtsi has thermal zones on sensors 0..6.
 * - Temperature to ADC code: the inverse of TI Linux 11.02.18
 *   drivers/thermal/k3_j72xx_bandgap.c's golden polynomial (no i2128
 *   errata trim for ti,j7200-vtm), so Linux decodes the property's value
 *   to within one code step (< 0.3 C at 45 C).
 * - Drivers: TI U-Boot k3_avs.c (R5 SPL: DEVINFO_PWR0, CFG2 TMPSENS CTRL,
 *   MISC_CTRL2 thresholds, MISC_CTRL alert enable; DEVINFO of each VD for
 *   AVS0_SUPPORTED b12, OPPVID), Linux k3_j72xx_bandgap.c (the same plus
 *   STAT reads three times), SDL sdl_vtm.c (STAT fields, TH/TH2).
 *
 * Inferred, not measured
 * ----------------------
 * - DEVINFO_PWR0 = VD_MAP 1 (WKUP), TMPSENS_CT 7, CVD_CT 3 (TRM text; the
 *   sheet gives tieoffs as 0).
 * - The VD_MAP tie-offs (properties "vd-devinfo-map" and "ts-vd-map", a
 *   nibble per domain / sensor): VD_DEVINFO_v VD_MAP 2 (VD_MCU), 3
 *   (VD_CORE), 4 for VD 0, 1, 2 (TRM Table 5-23: VDD_MCU, VDD_CORE,
 *   VDD_CPU_AVS); TMPSENS_STAT_j VD_MAP 2 for sensors 0-1, 3 for 2-6 (TRM
 *   Table 5-27).
 *   HW-VERIFY(vtm): VD_DEVINFO_j[11:8] VD_MAP reads 2, 3, 4 for j = 0, 1, 2 (4 for VDD_CPU_AVS is a choice among the SoC-specific codes 4h-Eh); TI: sheet 249 gives reset 0h "VTM tieoff" and the code table (2 = VD_MCU, 3 = VD_CORE, 4h-Eh vary between SoCs), TRM Table 5-23 names the domains, neither prints the tie-offs; check: read 0x42040100, 0x42040120, 0x42040140 on a board, bits 11:8
 *   HW-VERIFY(vtm): TMPSENS_STAT_j[19:16] VD_MAP reads 2 for sensors 0-1 and 3 for sensors 2-6; TI: sheet 249 gives reset 0h "VTM tieoff at POR" and the codes, TRM Table 5-27 the placement (0-1 in VDD_MCU, 2-6 in VDD_CORE), neither prints the tie-offs; check: read 0x42040308 + 0x20*j (j = 0..6) on a board, expect bits 19:16 = 2,2,3,3,3,3,3
 * - Sampling (sheet 249 CFG2 TMPSENS_CTRL CLRZ/SOC/CONT, SAMPLE_CTRL,
 *   CLK_CTRL, CFG1 TMPSENS_STAT DATA_OUT/DATA_VALID/EOC_FC_UPDATE; TRM
 *   5.2.3.2.4.2: "The temperature sensor will sample the temperature on a
 *   period defined by VTM_VTM_SAMPLE_CTRL"): a conversion lasts one
 *   sample period, max(SAMPLE_PER_CNT, 1) sensor clocks, the sensor clock
 *   being fix_ref_clk ("ref-clk-hz", HFOSC0 19.2 MHz) or with
 *   TSENS_CLK_SEL fix_ref2_clk ("ref2-clk-hz", CLK_12M_RC 12.5 MHz: TRM
 *   5.4.3 clock mapping WKUP_VTM_0 FIX_REF2_CLK <- CLK_12M_RC, Table
 *   5-37 its rate) divided by TSENS_CLK_DIV + 1 (my reading of "conversion
 *   time = the period": TI gives no separate conversion time). With CLRZ
 *   1 and CONT 1 a sensor converts back to back; at each end DATA_OUT
 *   latches the code of the temperature then, DATA_VALID and
 *   EOC_FC_UPDATE set. With CLRZ 1 and CONT 0, SOC 0 -> 1 starts one
 *   conversion, SOC clears at its end ("The bit with automatically
 *   clear"), DATA_VALID sets; EOC_FC_UPDATE stays 0 (it is held reset
 *   while continuous mode is deasserted). CLRZ 0 resets DATA_VALID,
 *   EOC_FC_UPDATE and the alerts and stops conversions (DATA_OUT is POR
 *   only and stays); CONT 0 clears EOC_FC_UPDATE. The STAT alert bits
 *   compare the latched DATA_OUT, only while DATA_VALID. TRIMO/TRIMG are
 *   stored (the analogue trim has no effect on the property's code: a
 *   choice). CLK_CTRL TSENS_CLK_DIV, SAMPLE_CTRL, the TRIMs, VD_DEVINFO
 *   AVS0_SUP and VD_OPPVID reset to their eFuse values, the properties
 *   "efuse-clk-div", "efuse-sample-per", "efuse-trim<j>", "vd<v>-avs0-sup"
 *   and "vd<v>-oppvid" (0 by default, the sheet's resets; the J784S4 SoC
 *   sets them from the machine's eFuses, hw/arm/ti-j784s4.c
 *   ti_j784s4_realize_vtm()). The sensor clock limits (1.15-1.25 MHz)
 *   and the 1 us settling of control changes are not checked.
 * - Resets (sheet 249 gives each field its "Reset Source"): a warm reset
 *   (ti_k3_vtm_next_reset_warm() before the reset) is the module reset
 *   mod_g_rst_n only: VD_EVT_SEL, the three interrupt groups' raw and
 *   enable bits, and VD_DEVINFO AVS0_SUP ("from e-fuse at module reset").
 *   Every other register is mod_por_rst_n ("Reset is at POR only"): both
 *   TMPSENS_CTRL_j, TMPSENS_STAT_j (the latched data and alerts),
 *   TMPSENS_TH_j, TH2_j, TRIM_j, VD_OPPVID_j, CLK_CTRL, MISC_CTRL,
 *   MISC_CTRL2, SAMPLE_CTRL; the sensors go on converting through a warm
 *   reset and THERM_MAXTEMP_OUTRANGE_ALERT keeps its level (TRM
 *   5.2.3.2.4.2.4.1 steps 4-7). Any other reset is a POR.
 *   HW-VERIFY(vtm): a warm reset (MCU_RESETz, the thermal reset, SW_MCU_WARMRST, the SMS warm reset) asserts the VTM's mod_g_rst_n but not mod_por_rst_n; TI: sheet 249 names each field's reset source, TRM 5.3.3 makes the thermal reset equivalent to MCU_RESETz, 5.2.3.2.4.2.4.1 has the sensor reading on through it, no table ties mod_g_rst_n to a device reset; check: on a board set 0x42040234 = 5 and thresholds at 0x42050010, issue a warm reset (MCU_RESETz), read both back (expect 0 and the thresholds)
 * - Alerts are levels compared with the current code: LT_TH0 when code <
 *   TH[9:0] and CFG1 CTRL b10, GT_TH1 when code > TH[25:16] and CTRL b8,
 *   GT_TH2 when code > TH2[9:0] and CTRL b9.
 * - MAXT_OUTRG_ALERT (STAT b15) of a sensor with CFG2 CTRL b11: set when
 *   the latched code is >= MISC_CTRL2 MAXT_OUTRG_ALERT_THR (9:0), cleared
 *   when it is <= MAXT_OUTRG_ALERT_THR0 (25:16), kept in between (sheet
 *   249 MISC_CTRL2: a reading at or above THR raises the alert, and once
 *   raised a reading at or below THR0 clears it; TRM 5.2.3.2.4.2.4.1 step 6);
 *   cleared by CLRZ 0, by
 *   MAXT_OUTRG_EN 0 and by a POR.
 *   HW-VERIFY(vtm): TMPSENS_STAT_j[15] MAXT_OUTRG_ALERT itself keeps the hysteresis (stays 1 between THR0 and THR after a trigger), not only the THERM_MAXTEMP_OUTRANGE_ALERT output; TI: sheet 249 MISC_CTRL2 THR0 has a raised alert clear at <= THR0, while TMPSENS_STAT calls the bit a delayed copy of the code comparison, not sticky; check: with ANY_MAXT_OUTRG_ALERT_EN = 0 set THR below and THR0 well below the die's code at 0x42050010, MAXT_OUTRG_EN and CONT at 0x42050300, see bit 15 of 0x42040308 set, raise THR above the reading, read bit 15 again (the model: still 1)
 *   HW-VERIFY(vtm): the alert triggers at code >= MAXT_OUTRG_ALERT_THR (not >); TI: sheet 249 MISC_CTRL2[9:0] gives >=, TMPSENS_STAT_j[15] gives >, and TRM 5.2.3.2.4.2.4.1 step 3 speaks of exceeding; check: set THR to exactly the DATA_OUT code a sensor reads (0x42040308 bits 9:0) with THR0 = 0, MAXT_OUTRG_EN and CONT set, ANY_MAXT_OUTRG_ALERT_EN = 0: bit 15 reads 1 if >= is right
 * - Per-VD DEVINFO AVS0_SUP and OPPVID reset to their eFuse values (above);
 *   AVS0_SUP and OPP_0..3 are R/W (sheet 249 l.54-63) and stored.
 * - Interrupts (TRM 5.2.3.2.4.2, Figure 5-7): a sensor's alerts count only
 *   in continuous mode (CFG2 TMPSENS_CTRL CONT); VD_EVT_STAT_v merges the
 *   sensors selected in VD_EVT_SET/CLR TSENS_EVT_SEL (23:16): GT_TH1 and
 *   GT_TH2 are the OR, LT_TH0 the AND of the selected sensors' alerts
 *   (sheet 249 VD_EVT_STAT_j: bits 0 and 1 are ORs, bit 2 an AND, of the
 *   same alert across the selected sensors; no sensor selected: 0); the
 *   GT_TH1 / GT_TH2 / LT_TH0 RAW_STAT bit v is VD v's merged level OR'd
 *   with what software set (W1TS), EN_STAT_CLR reads RAW & EN and its W1TC
 *   clears the software-set part (a level source stays: my reading of
 *   LT_TH0_INT, which TI has fire whenever the reading is below TH0).
 *   Outputs: sysbus IRQ 0 GT_TH1, 1 GT_TH2,
 *   2 LT_TH0 (appendix 001-interrupts-inputs.csv: GIC SPI 936 / 938 / 937,
 *   WKUP_ESM0 events 8 / 10 / 9, MCU R5 VIM 156 / 158 / 157, MAIN R5 VIMs
 *   366 / 367 / 368), level, high while RAW & EN != 0.
 * - THERM_MAXTEMP_OUTRANGE_ALERT also only in continuous mode (TRM
 *   01-5-2-power.md l.982-985).
 *
 * Limits
 * ------
 * - The sensor's analogue side is the property's temperature (no noise,
 *   no trim effect).
 * - THERM_MAXTEMP_OUTRANGE_ALERT (TRM SPRUJ52E 5.2, 01-5-2-power.md
 *   l.1000-1003, 1245-1276) is the named GPIO output "maxt-alert": 1 when
 *   ANY_MAXT_OUTRG_ALERT_EN is set and a sensor with MAXT_OUTRG_EN reads
 *   a code above MISC_CTRL2 MAXT_OUTRG_ALERT_THR (9:0), back to 0 when no
 *   such sensor reads above MAXT_OUTRG_ALERT_THR0 (25:16) or the
 *   enable is cleared: the OR of the continuous sensors' MAXT_OUTRG_ALERT
 *   bits under ANY_MAXT_OUTRG_ALERT_EN. The SoC turns its rise into the
 *   warm reset the TRM describes; the VTM keeps the level through that
 *   reset and lowers it when the sensors have cooled to THR0. That the
 *   SoC stays in reset meanwhile is the SoC's side (hw/arm/ti-j784s4.c).
 * - The temperature is the QOM property "temperature" (milli-Celsius, all
 *   sensors, settable at run time by qom-set) or "temperature<j>" for one.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qapi/error.h"
#include "qapi/qapi-builtin-type-infos.h"
#include "qapi/visitor.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/misc/ti-k3-vtm.h"
#include "migration/vmstate.h"

#define VTM_PID             0x661b8101

#define STAT_DATA_VALID     (1u << 10)
#define STAT_EOC_FC_UPDATE  (1u << 11)
#define STAT_GT_TH1         (1u << 12)
#define STAT_GT_TH2         (1u << 13)
#define STAT_LT_TH0         (1u << 14)
#define STAT_MAXT_OUTRG     (1u << 15)

#define CTRL1_GT_TH1_EN     (1u << 8)
#define CTRL1_GT_TH2_EN     (1u << 9)
#define CTRL1_LT_TH0_EN     (1u << 10)
#define CTRL2_MAXT_OUTRG_EN (1u << 11)
#define CTRL2_CLRZ          (1u << 6)
#define CTRL2_CONT          (1u << 4)
#define CTRL2_SOC           (1u << 5)
#define CTRL1_MASK          0x00000700  /* sheet 249 l.77-82 */
#define CTRL2_MASK          0x00000870  /* sheet 249 l.116-123 */
#define CTRL2_RESET         0x00000040  /* CLRZ 1 */
#define TRIM_MASK           0x00003f1f
#define EVT_SEL_MASK        0x00ff0000  /* TSENS_EVT_SEL 23:16 */
#define DEVINFO_AVS0_SUP    (1u << 12)
#define MISC_ANY_MAXT_EN    (1u << 0)

#define AVS_TEMP_DEFAULT    45000

enum { INT_GT_TH1, INT_GT_TH2, INT_LT_TH0 };

/* HW-VERIFY(vtm): TMPSENS_STAT DATA_OUT codes follow the inverse of TI Linux k3_j72xx_bandgap.c's golden polynomial for ti,j7200-vtm, with no per-device trim and no erratum correction: code c stands for -49.002 + 0.32512 c - 1.7058e-4 c^2 + 6.0373e-8 c^3 - 9.2627e-12 c^4 degrees Celsius; TI: silent in the TRM and sheet 249 on the code-to-temperature curve (the polynomial is the Linux driver's); check: on a board that has settled at a known temperature (thermal chamber, or minutes after a cold power-up at room temperature) read sensor 0's code, md.l 0x42040308 1 bits 9:0, and compare the formula with the real temperature; /sys/class/thermal/thermal_zone0/temp in Linux shows the same decode */
/* TI Linux k3_j72xx_bandgap.c golden_factors, 10^-13 */
static const int64_t vtm_golden[5] = {
    -490019999999999936LL, 3251200000000000LL, -1705800000000LL,
    603730000LL, -92627LL,
};

int32_t ti_k3_vtm_code_to_temp(int code)
{
    int64_t v = 0, p = 1;

    for (int i = 0; i < 5; i++) {
        v += vtm_golden[i] * p;
        p *= code;
    }
    return v / 10000000000000LL;
}

int ti_k3_vtm_temp_to_code(int32_t mc)
{
    /* the curve rises over 0..1023: the first code at or above @mc */
    for (int c = 0; c < 1024; c++) {
        if (ti_k3_vtm_code_to_temp(c) >= mc) {
            return c;
        }
    }
    return 1023;
}

static int vtm_code(TIK3VtmState *s, int j)
{
    return ti_k3_vtm_temp_to_code(s->temp_mc[j]);
}

/* HW-VERIFY(vtm): a VTM temperature conversion lasts exactly one sample period, max(SAMPLE_PER_CNT, 1) x (TSENS_CLK_DIV + 1) reference clock cycles: in continuous mode DATA_OUT is refreshed once per period and a one-shot (SOC) result is valid one period after the request; TI: TRM 5.2.3.2.4.2 (the sensor samples once per period set in VTM_VTM_SAMPLE_CTRL) and the sheet 249 field texts; no separate conversion time is given; check: in U-Boot read SAMPLE_CTRL (0x42050020) and CLK_CTRL (0x42050008), start a one-shot on sensor 0 (mw.l 0x42050300 60) and time, with the GTC or a scope on a toggled GPIO, how long SOC (bit 5 of 0x42050300) stays 1: SAMPLE_PER_CNT x (TSENS_CLK_DIV + 1) / 19.2 MHz means the model is right */
/* One sensor clock in ns (CLK_CTRL), and one sample period */
static int64_t vtm_period_ns(TIK3VtmState *s)
{
    uint64_t hz = s->clk_ctrl & (1u << 31) ? s->ref2_clk_hz : s->ref_clk_hz;
    uint64_t per = MAX(s->sample_ctrl & 0xffff, 1);

    hz = MAX(hz, 1);
    return MAX(muldiv64(per * ((s->clk_ctrl & 0x1f) + 1),
                        NANOSECONDS_PER_SECOND, hz), 1);
}

static bool vtm_cont(TIK3VtmState *s, int j)
{
    return (s->ts_ctrl2[j] & (CTRL2_CLRZ | CTRL2_CONT)) ==
           (CTRL2_CLRZ | CTRL2_CONT);
}

/*
 * Sensor @j's MAXT_OUTRG_ALERT from its latched code: set at THR, cleared
 * at THR0, kept in between (the header's "MAXT_OUTRG_ALERT").
 */
static void vtm_maxt_eval(TIK3VtmState *s, int j)
{
    int code = s->data_out[j];

    if (!(s->ts_ctrl2[j] & CTRL2_MAXT_OUTRG_EN) ||
        !(s->ts_ctrl2[j] & CTRL2_CLRZ) || !s->data_valid[j]) {
        s->maxt_stat[j] = false;
    } else if (code >= (s->misc_ctrl2 & 0x3ff)) {
        s->maxt_stat[j] = true;
    } else if (code <= ((s->misc_ctrl2 >> 16) & 0x3ff)) {
        s->maxt_stat[j] = false;
    }
}

static void vtm_latch(TIK3VtmState *s, int j)
{
    s->data_out[j] = vtm_code(s, j);
    s->data_valid[j] = true;
    vtm_maxt_eval(s, j);
}

/* Bring sensor @j's conversions up to @now (before any input change) */
static void vtm_advance(TIK3VtmState *s, int64_t now)
{
    int64_t per = vtm_period_ns(s);

    for (int j = 0; j < s->num_ts; j++) {
        if (s->soc_end[j] >= 0 && now >= s->soc_end[j]) {
            s->soc_end[j] = -1;
            s->ts_ctrl2[j] &= ~CTRL2_SOC;
            vtm_latch(s, j);
        }
        if (vtm_cont(s, j)) {
            uint64_t k = (now - s->cont_start[j]) / per;

            if (k > s->cont_done[j]) {
                s->cont_done[j] = k;
                vtm_latch(s, j);
                s->eoc_fc[j] = true;
            }
        }
    }
}

/* When a conversion end changes what software or the outputs see */
static void vtm_rearm(TIK3VtmState *s)
{
    int64_t per = vtm_period_ns(s), t = INT64_MAX;

    for (int j = 0; j < s->num_ts; j++) {
        if (s->soc_end[j] >= 0) {
            t = MIN(t, s->soc_end[j]);
        }
        if (vtm_cont(s, j) &&
            (!s->eoc_fc[j] || s->data_out[j] != vtm_code(s, j))) {
            t = MIN(t, s->cont_start[j] + (int64_t)(s->cont_done[j] + 1) *
                       per);
        }
    }
    if (t == INT64_MAX) {
        timer_del(s->timer);
    } else {
        timer_mod(s->timer, t);
    }
}

static uint32_t vtm_stat(TIK3VtmState *s, int j)
{
    int code = s->data_out[j];
    uint32_t st = code | (((s->ts_vd_map >> (4 * j)) & 0xf) << 16);

    if (!(s->ts_ctrl2[j] & CTRL2_CLRZ) || !s->data_valid[j]) {
        return st;
    }
    st |= STAT_DATA_VALID | (s->eoc_fc[j] ? STAT_EOC_FC_UPDATE : 0);

    if ((s->ts_ctrl1[j] & CTRL1_LT_TH0_EN) && code < (s->ts_th[j] & 0x3ff)) {
        st |= STAT_LT_TH0;
    }
    if ((s->ts_ctrl1[j] & CTRL1_GT_TH1_EN) &&
        code > ((s->ts_th[j] >> 16) & 0x3ff)) {
        st |= STAT_GT_TH1;
    }
    if ((s->ts_ctrl1[j] & CTRL1_GT_TH2_EN) && code > (s->ts_th2[j] & 0x3ff)) {
        st |= STAT_GT_TH2;
    }
    if (s->maxt_stat[j]) {
        st |= STAT_MAXT_OUTRG;
    }
    return st;
}

/*
 * VD_EVT_STAT_v: GT_TH1 b0 and GT_TH2 b1, each the OR, and LT_TH0 b2, the
 * AND, of the alerts of the sensors selected in TSENS_EVT_SEL (23:16, bit
 * 16 + j) (sheet 249 VD_EVT_STAT_j: "resulting from the OR" for bits 0
 * and 1, "resulting from the AND of all the similar alerts" for bit 2:
 * the domain may relax only when all of it is cool). A sensor's alerts
 * count only in continuous mode (TRM 5.2.3.2.4.2: "The interrupts are only
 * active when the sensor is in continuous mode").
 * HW-VERIFY(vtm): a selected sensor that is not in continuous mode gives no alert to its domain, so it keeps the domain's LT_TH0 (the AND) at 0, and a domain with no sensor selected reads 0; TI: sheet 249 VD_EVT_STAT_j[2] says "the AND of all the similar alerts produced by the temp sensors selected", TRM 5.2.3.2.4.2 says the comparators drive interrupts only in continuous mode, neither says what a one-shot sensor contributes to the AND; check: VD 0 selecting sensors 0 and 1 (0x4204010c = 0x30000), both LT_TH0_EN with TH0 above the die's code, sensor 0 continuous and sensor 1 one-shot: read bit 2 of 0x42040108 (the model: 0)
 */
static uint32_t vtm_vd_evt_stat(TIK3VtmState *s, int v)
{
    uint32_t sel = (s->vd_evt_sel[v] >> 16) & ((1u << s->num_ts) - 1);
    uint32_t st = 0;
    bool lt = sel != 0;

    for (int j = 0; j < s->num_ts; j++) {
        uint32_t a;

        if (!(sel & (1u << j))) {
            continue;
        }
        a = s->ts_ctrl2[j] & CTRL2_CONT ? vtm_stat(s, j) : 0;
        st |= (a & STAT_GT_TH1 ? 1 : 0) | (a & STAT_GT_TH2 ? 2 : 0);
        lt = lt && (a & STAT_LT_TH0);
    }
    return st | (lt ? 4 : 0);
}

/* Live alert bits of interrupt group @g (INT_GT_TH1...), one bit per VD. */
static uint32_t vtm_alerts(TIK3VtmState *s, int g)
{
    static const uint32_t bit[3] = { 1, 2, 4 };
    uint32_t m = 0;

    for (int v = 0; v < s->num_vd; v++) {
        if (vtm_vd_evt_stat(s, v) & bit[g]) {
            m |= 1u << v;
        }
    }
    return m;
}

static void vtm_check_maxt(TIK3VtmState *s);

/* the three level outputs and the warm-reset alert after any change */
static void vtm_update(TIK3VtmState *s)
{
    vtm_advance(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    vtm_rearm(s);
    for (int j = 0; j < s->num_ts; j++) {
        vtm_maxt_eval(s, j);
    }
    for (int g = 0; g < 3; g++) {
        uint32_t raw = s->int_raw[g] | vtm_alerts(s, g);

        qemu_set_irq(s->int_irq[g], (raw & s->int_en[g]) != 0);
    }
    vtm_check_maxt(s);
}

/* A new sample period: running series restart their count from now */
static void vtm_restart(TIK3VtmState *s)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    for (int j = 0; j < s->num_ts; j++) {
        s->cont_start[j] = now;
        s->cont_done[j] = 0;
    }
}

/* CFG2 TMPSENS_CTRL_j: CLRZ, SOC, CONT as sheet 249 l.224-240 give them */
static void vtm_ctrl2_write(TIK3VtmState *s, int j, uint32_t v)
{
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint32_t old = s->ts_ctrl2[j];
    bool was_cont = vtm_cont(s, j);

    vtm_advance(s, now);
    s->ts_ctrl2[j] = v;
    if (!(v & CTRL2_CLRZ)) {
        /* CLRZ 0 resets every digital output of the temperature monitor */
        s->data_valid[j] = s->eoc_fc[j] = s->maxt_stat[j] = false;
        s->soc_end[j] = -1;
        s->ts_ctrl2[j] &= ~CTRL2_SOC;
        return;
    }
    if (!(v & CTRL2_CONT)) {
        s->eoc_fc[j] = false;
    }
    if (vtm_cont(s, j) && !was_cont) {
        s->cont_start[j] = now;
        s->cont_done[j] = 0;
    }
    if ((v & CTRL2_SOC) && !(old & CTRL2_SOC)) {
        if (vtm_cont(s, j)) {
            /* "not valid when already in continuous mode": cleared at the
             * series' first conversion (my reading) */
            s->soc_end[j] = s->cont_start[j] + vtm_period_ns(s);
        } else {
            s->soc_end[j] = now + vtm_period_ns(s);
        }
    } else if (!(v & CTRL2_SOC)) {
        s->soc_end[j] = -1;
    }
}

static void vtm_timer(void *opaque)
{
    vtm_update(opaque);
}

static uint64_t vtm_cfg1_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3VtmState *s = opaque;

    vtm_update(s);

    if (addr == 0x00) {
        return VTM_PID;
    }
    if (addr == 0x04) {
        return (s->vd_map << 16) | (s->num_ts << 4) | s->num_vd;
    }
    if (addr >= 0x100 && addr < 0x200) {
        int v = (addr - 0x100) / 0x20;

        if (v >= s->num_vd) {
            return 0;   /* unused voltage domains (TRM Table 5-23) */
        }
        switch (addr & 0x1f) {
        case 0x00:      /* AVS0_SUP b12, the VD_MAP tie-off 11:8 */
            return s->vd_devinfo[v] |
                   (((s->vd_devinfo_map >> (4 * v)) & 0xf) << 8);
        case 0x04:
            return s->vd_oppvid[v];
        case 0x08:
            return vtm_vd_evt_stat(s, v);
        case 0x0c:
        case 0x10:
            return s->vd_evt_sel[v];
        default:
            return 0;
        }
    }
    if (addr >= 0x204 && addr < 0x260) {
        int g = (addr - 0x200) / 0x20;
        uint32_t raw = s->int_raw[g] | vtm_alerts(s, g);

        switch (addr & 0x1f) {
        case 0x04:
            return raw;
        case 0x08:
            return raw & s->int_en[g];
        case 0x14:
        case 0x18:
            return s->int_en[g];
        }
    }
    if (addr >= 0x300 && addr < 0x300 + 0x20 * s->num_ts) {
        int j = (addr - 0x300) / 0x20;

        switch (addr & 0x1f) {
        case 0x00:
            return s->ts_ctrl1[j];
        case 0x08:
            return vtm_stat(s, j);
        case 0x0c:
            return s->ts_th[j];
        case 0x10:
            return s->ts_th2[j];
        }
    }
    qemu_log_mask(LOG_GUEST_ERROR, "%s: cfg1 bad read offset 0x%" HWADDR_PRIx
                  "\n", TYPE_TI_K3_VTM, addr);
    return 0;
}

static void vtm_cfg1_write(void *opaque, hwaddr addr, uint64_t val,
                           unsigned size)
{
    TIK3VtmState *s = opaque;
    uint32_t v = val;

    if (addr >= 0x100 && addr < 0x200) {
        int vd = (addr - 0x100) / 0x20;

        if (vd >= s->num_vd) {
            return;
        }
        switch (addr & 0x1f) {
        case 0x00:
            s->vd_devinfo[vd] = v & DEVINFO_AVS0_SUP;
            return;
        case 0x04:
            s->vd_oppvid[vd] = v;
            return;
        case 0x0c:
            s->vd_evt_sel[vd] |= v & EVT_SEL_MASK;
            break;
        case 0x10:
            s->vd_evt_sel[vd] &= ~(v & EVT_SEL_MASK);
            break;
        default:
            return;     /* EVT_STAT is read-only */
        }
        vtm_update(s);
        return;
    }
    if (addr >= 0x204 && addr < 0x260) {
        int g = (addr - 0x200) / 0x20;
        uint32_t m = 0xff;      /* INT_VD 7:0 */

        switch (addr & 0x1f) {
        case 0x04:
            s->int_raw[g] |= v & m;
            break;
        case 0x08:
            /* HW-VERIFY(vtm): a write of 1 to a VTM interrupt group's enabled-status/clear register (GT_TH1 0x42040208, GT_TH2 0x42040228, LT_TH0 0x42040248) clears only a bit that software set through the raw-status/set register; while the temperature condition still holds the bit reads 1 again at once and the interrupt line stays high; TI: TRM 5.2.3.2.4.2 "LT_TH0_INT ... will get triggered always when the temperature being read is less than TH0" (the model's reading of it); sheet 249 gives the access (W1TC) only; check: sensor 0 in continuous mode with its LT_TH0 alert enabled and TH0 programmed above the die temperature, VD 0 selecting sensor 0, the LT_TH0 enable set (mw.l 0x42040254 1): mw.l 0x42040248 1; md.l 0x42040244 2: bit 0 still 1 in both words means the model is right */
            s->int_raw[g] &= ~v;
            break;
        case 0x14:
            s->int_en[g] |= v & m;
            break;
        case 0x18:
            s->int_en[g] &= ~v;
            break;
        default:
            return;
        }
        vtm_update(s);
        return;
    }
    if (addr >= 0x300 && addr < 0x300 + 0x20 * s->num_ts) {
        int j = (addr - 0x300) / 0x20;

        switch (addr & 0x1f) {
        case 0x00:
            s->ts_ctrl1[j] = v & CTRL1_MASK;
            break;
        case 0x08:
            return;     /* STAT is read-only */
        case 0x0c:
            s->ts_th[j] = v & 0x03ff03ff;
            break;
        case 0x10:
            s->ts_th2[j] = v & 0x3ff;
            break;
        default:
            return;
        }
        vtm_update(s);
        return;
    }
    if (addr == 0x00 || addr == 0x04) {
        return;
    }
    qemu_log_mask(LOG_GUEST_ERROR, "%s: cfg1 bad write offset 0x%"
                  HWADDR_PRIx " value 0x%" PRIx32 "\n", TYPE_TI_K3_VTM,
                  addr, v);
}

static uint64_t vtm_cfg2_read(void *opaque, hwaddr addr, unsigned size)
{
    TIK3VtmState *s = opaque;

    vtm_update(s);

    switch (addr) {
    case 0x08:
        return s->clk_ctrl;
    case 0x0c:
        return s->misc_ctrl;
    case 0x10:
        return s->misc_ctrl2;
    case 0x20:
        return s->sample_ctrl;
    }
    if (addr >= 0x300 && addr < 0x300 + 0x20 * s->num_ts) {
        int j = (addr - 0x300) / 0x20;

        switch (addr & 0x1f) {
        case 0x00:
            return s->ts_ctrl2[j];
        case 0x04:
            return s->ts_trim[j];
        }
    }
    qemu_log_mask(LOG_GUEST_ERROR, "%s: cfg2 bad read offset 0x%" HWADDR_PRIx
                  "\n", TYPE_TI_K3_VTM, addr);
    return 0;
}

static void vtm_check_maxt(TIK3VtmState *s)
{
    bool alert = false;

    /*
     * sheet 249 MISC_CTRL: high while any enabled sensor's maxt_outrg_alert
     * is high, low again once all of them are low; a sensor
     * drives it only in continuous mode (TRM 5.2.3.2.4.2).
     */
    if (s->misc_ctrl & MISC_ANY_MAXT_EN) {
        for (int j = 0; j < s->num_ts; j++) {
            if (s->maxt_stat[j] && (s->ts_ctrl2[j] & CTRL2_CONT)) {
                alert = true;
            }
        }
    }
    if (alert != s->maxt_alert) {
        s->maxt_alert = alert;
        qemu_set_irq(s->maxt_irq, alert);
    }
}

static void vtm_cfg2_write(void *opaque, hwaddr addr, uint64_t val,
                           unsigned size)
{
    TIK3VtmState *s = opaque;
    uint32_t v = val;

    switch (addr) {
    case 0x08:
        vtm_advance(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
        s->clk_ctrl = v & 0x8000001f;
        vtm_restart(s);
        vtm_update(s);
        return;
    case 0x0c:
        s->misc_ctrl = v & 1;
        vtm_update(s);
        return;
    case 0x10:
        s->misc_ctrl2 = v & 0x03ff03ff;
        vtm_update(s);
        return;
    case 0x20:
        vtm_advance(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
        s->sample_ctrl = v & 0xffff;
        vtm_restart(s);
        vtm_update(s);
        return;
    }
    if (addr >= 0x300 && addr < 0x300 + 0x20 * s->num_ts) {
        int j = (addr - 0x300) / 0x20;

        switch (addr & 0x1f) {
        case 0x00:
            vtm_ctrl2_write(s, j, v & CTRL2_MASK);
            vtm_update(s);
            return;
        case 0x04:
            s->ts_trim[j] = v & TRIM_MASK;
            return;
        }
    }
    qemu_log_mask(LOG_GUEST_ERROR, "%s: cfg2 bad write offset 0x%"
                  HWADDR_PRIx " value 0x%" PRIx32 "\n", TYPE_TI_K3_VTM,
                  addr, v);
}

static const MemoryRegionOps vtm_cfg1_ops = {
    .read = vtm_cfg1_read,
    .write = vtm_cfg1_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

static const MemoryRegionOps vtm_cfg2_ops = {
    .read = vtm_cfg2_read,
    .write = vtm_cfg2_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

/* "temperature": all sensors (get: sensor 0); "temperature<j>": one */
static void vtm_get_temp(Object *obj, Visitor *v, const char *name,
                         void *opaque, Error **errp)
{
    int32_t *t = opaque;

    visit_type_int32(v, name, t, errp);
}

static void vtm_set_temp(Object *obj, Visitor *v, const char *name,
                         void *opaque, Error **errp)
{
    TIK3VtmState *s = TI_K3_VTM(obj);
    int32_t *t = opaque, val;

    if (!visit_type_int32(v, name, &val, errp)) {
        return;
    }
    if (val < -50000 || val > 160000) {
        error_setg(errp, "%s: %d mC is outside -50000..160000", name, val);
        return;
    }
    if (s->timer) {
        vtm_advance(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    }
    if (t == &s->temp_mc[0] && !strcmp(name, "temperature")) {
        for (int j = 0; j < TI_K3_VTM_MAX_TS; j++) {
            s->temp_mc[j] = val;
        }
    } else {
        *t = val;
    }
    if (s->timer) {
        vtm_update(s);
    }
}

void ti_k3_vtm_next_reset_warm(TIK3VtmState *s)
{
    s->warm_next = true;
}

/* the next reset is a power-on after all: mod_por_rst_n too */
void ti_k3_vtm_next_reset_cold(TIK3VtmState *s)
{
    s->warm_next = false;
}

/*
 * The header's "Resets": mod_g_rst_n registers on every reset, the
 * mod_por_rst_n ones (and the sensors' conversions) only on a POR.
 */
static void vtm_reset_hold(Object *obj, ResetType type)
{
    TIK3VtmState *s = TI_K3_VTM(obj);
    bool warm = s->warm_next;

    s->warm_next = false;
    memset(s->vd_evt_sel, 0, sizeof(s->vd_evt_sel));
    for (int v = 0; v < TI_K3_VTM_MAX_VD; v++) {
        /* reset from the eFuse on a module reset (sheet 249) */
        s->vd_devinfo[v] = s->efuse_avs0_sup[v] ? DEVINFO_AVS0_SUP : 0;
    }
    memset(s->int_raw, 0, sizeof(s->int_raw));
    memset(s->int_en, 0, sizeof(s->int_en));
    if (warm) {
        return;
    }
    for (int v = 0; v < TI_K3_VTM_MAX_VD; v++) {
        /* reset from the eFuse on a POR (sheet 249) */
        s->vd_oppvid[v] = s->efuse_oppvid[v];
    }
    memset(s->ts_ctrl1, 0, sizeof(s->ts_ctrl1));
    memset(s->ts_th, 0, sizeof(s->ts_th));
    memset(s->ts_th2, 0, sizeof(s->ts_th2));
    for (int j = 0; j < TI_K3_VTM_MAX_TS; j++) {
        s->ts_ctrl2[j] = CTRL2_RESET;
        s->ts_trim[j] = s->efuse_trim[j] & TRIM_MASK;
        s->data_out[j] = 0;
        s->data_valid[j] = s->eoc_fc[j] = s->maxt_stat[j] = false;
        s->cont_start[j] = 0;
        s->cont_done[j] = 0;
        s->soc_end[j] = -1;
    }
    s->clk_ctrl = s->efuse_clk_div & 0x1f;
    s->sample_ctrl = s->efuse_sample_per & 0xffff;
    s->misc_ctrl = s->misc_ctrl2 = 0;
    if (s->timer) {
        timer_del(s->timer);
    }
}

static void vtm_reset_exit(Object *obj, ResetType type)
{
    /* the three lines low; the alert low after a POR, kept by a warm reset */
    vtm_update(TI_K3_VTM(obj));
}

static void vtm_init(Object *obj)
{
    TIK3VtmState *s = TI_K3_VTM(obj);

    memory_region_init_io(&s->cfg1, obj, &vtm_cfg1_ops, s,
                          TYPE_TI_K3_VTM ".cfg1", TI_K3_VTM_MMIO_SIZE);
    memory_region_init_io(&s->cfg2, obj, &vtm_cfg2_ops, s,
                          TYPE_TI_K3_VTM ".cfg2", TI_K3_VTM_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->cfg1);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->cfg2);
    qdev_init_gpio_out_named(DEVICE(s), &s->maxt_irq, "maxt-alert", 1);
    for (int g = 0; g < 3; g++) {
        sysbus_init_irq(SYS_BUS_DEVICE(s), &s->int_irq[g]);
    }

    for (int j = 0; j < TI_K3_VTM_MAX_TS; j++) {
        g_autofree char *n = g_strdup_printf("temperature%d", j);

        s->temp_mc[j] = AVS_TEMP_DEFAULT;
        object_property_add(obj, n, "int32", &int32_type_info,
                            vtm_get_temp, vtm_set_temp, NULL, &s->temp_mc[j]);
    }
    object_property_add(obj, "temperature", "int32", &int32_type_info,
                        vtm_get_temp, vtm_set_temp, NULL, &s->temp_mc[0]);
}

static void vtm_realize(DeviceState *dev, Error **errp)
{
    TIK3VtmState *s = TI_K3_VTM(dev);

    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, vtm_timer, s);

    if (s->num_ts > TI_K3_VTM_MAX_TS || s->num_vd > TI_K3_VTM_MAX_VD) {
        error_setg(errp, "%s: at most %d sensors and %d voltage domains",
                   TYPE_TI_K3_VTM, TI_K3_VTM_MAX_TS, TI_K3_VTM_MAX_VD);
    }
}

static const Property vtm_props[] = {
    DEFINE_PROP_UINT8("num-sensors", TIK3VtmState, num_ts, 7),
    DEFINE_PROP_UINT8("num-vd", TIK3VtmState, num_vd, 3),
    DEFINE_PROP_UINT8("vd-map", TIK3VtmState, vd_map, 1),
    DEFINE_PROP_UINT32("vd-devinfo-map", TIK3VtmState, vd_devinfo_map, 0x432),
    DEFINE_PROP_UINT32("ts-vd-map", TIK3VtmState, ts_vd_map, 0x3333322),
    DEFINE_PROP_UINT32("efuse-clk-div", TIK3VtmState, efuse_clk_div, 0),
    DEFINE_PROP_UINT32("efuse-sample-per", TIK3VtmState, efuse_sample_per, 0),
    DEFINE_PROP_UINT32("efuse-trim0", TIK3VtmState, efuse_trim[0], 0),
    DEFINE_PROP_UINT32("efuse-trim1", TIK3VtmState, efuse_trim[1], 0),
    DEFINE_PROP_UINT32("efuse-trim2", TIK3VtmState, efuse_trim[2], 0),
    DEFINE_PROP_UINT32("efuse-trim3", TIK3VtmState, efuse_trim[3], 0),
    DEFINE_PROP_UINT32("efuse-trim4", TIK3VtmState, efuse_trim[4], 0),
    DEFINE_PROP_UINT32("efuse-trim5", TIK3VtmState, efuse_trim[5], 0),
    DEFINE_PROP_UINT32("efuse-trim6", TIK3VtmState, efuse_trim[6], 0),
    DEFINE_PROP_UINT32("efuse-trim7", TIK3VtmState, efuse_trim[7], 0),
    DEFINE_PROP_UINT32("vd0-avs0-sup", TIK3VtmState, efuse_avs0_sup[0], 0),
    DEFINE_PROP_UINT32("vd1-avs0-sup", TIK3VtmState, efuse_avs0_sup[1], 0),
    DEFINE_PROP_UINT32("vd2-avs0-sup", TIK3VtmState, efuse_avs0_sup[2], 0),
    DEFINE_PROP_UINT32("vd0-oppvid", TIK3VtmState, efuse_oppvid[0], 0),
    DEFINE_PROP_UINT32("vd1-oppvid", TIK3VtmState, efuse_oppvid[1], 0),
    DEFINE_PROP_UINT32("vd2-oppvid", TIK3VtmState, efuse_oppvid[2], 0),
    DEFINE_PROP_UINT32("ref-clk-hz", TIK3VtmState, ref_clk_hz, 19200000),
    /*
     * fix_ref2_clk: CLK_12M_RC (TRM SPRUJ52E 5.4.3, WKUP_VTM_0
     * FIX_REF2_CLK), WKUP_RC_OSC_12M at 12.5 MHz (Table 5-37)
     */
    DEFINE_PROP_UINT32("ref2-clk-hz", TIK3VtmState, ref2_clk_hz, 12500000),
};

static int vtm_post_load(void *opaque, int version_id)
{
    TIK3VtmState *s = opaque;

    if (version_id < 4) {
        /* from a model whose data was always valid: latch it now */
        for (int j = 0; j < TI_K3_VTM_MAX_TS; j++) {
            vtm_latch(s, j);
            s->eoc_fc[j] = vtm_cont(s, j);
            s->soc_end[j] = -1;
        }
        vtm_restart(s);
    }
    if (version_id < 5) {
        /* the alert bit had no state: what the code says now, the output's
         * old hysteresis for a sensor between the thresholds */
        for (int j = 0; j < TI_K3_VTM_MAX_TS; j++) {
            s->maxt_stat[j] = s->maxt_alert &&
                              (s->ts_ctrl2[j] & CTRL2_CONT) != 0;
            vtm_maxt_eval(s, j);
        }
    }
    vtm_rearm(s);
    return 0;
}

static bool vtm_warm_needed(void *opaque)
{
    return TI_K3_VTM(opaque)->warm_next;
}

/* a warm reset requested and not yet done: mod_g_rst_n, not mod_por_rst_n */
static const VMStateDescription vmstate_ti_k3_vtm_warm = {
    .name = TYPE_TI_K3_VTM "/warm-next",
    .version_id = 1,
    .minimum_version_id = 1,
    .needed = vtm_warm_needed,
    .fields = (const VMStateField[]) {
        VMSTATE_BOOL(warm_next, TIK3VtmState),
        VMSTATE_END_OF_LIST()
    },
};

static int vtm_pre_load(void *opaque)
{
    TI_K3_VTM(opaque)->warm_next = false;   /* no warm-next: none pending */
    return 0;
}

static const VMStateDescription vmstate_ti_k3_vtm = {
    .name = TYPE_TI_K3_VTM,
    .version_id = 5,
    .pre_load = vtm_pre_load,
    .post_load = vtm_post_load,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_INT32_ARRAY(temp_mc, TIK3VtmState, TI_K3_VTM_MAX_TS),
        VMSTATE_UINT32_ARRAY(vd_evt_sel, TIK3VtmState, TI_K3_VTM_MAX_VD),
        VMSTATE_UINT32_ARRAY(int_raw, TIK3VtmState, 3),
        VMSTATE_UINT32_ARRAY(int_en, TIK3VtmState, 3),
        VMSTATE_UINT32_ARRAY(ts_ctrl1, TIK3VtmState, TI_K3_VTM_MAX_TS),
        VMSTATE_UINT32_ARRAY(ts_th, TIK3VtmState, TI_K3_VTM_MAX_TS),
        VMSTATE_UINT32_ARRAY(ts_th2, TIK3VtmState, TI_K3_VTM_MAX_TS),
        VMSTATE_UINT32(clk_ctrl, TIK3VtmState),
        VMSTATE_UINT32(misc_ctrl, TIK3VtmState),
        VMSTATE_UINT32(misc_ctrl2, TIK3VtmState),
        VMSTATE_UINT32(sample_ctrl, TIK3VtmState),
        VMSTATE_UINT32_ARRAY(ts_ctrl2, TIK3VtmState, TI_K3_VTM_MAX_TS),
        VMSTATE_UINT32_ARRAY(ts_trim, TIK3VtmState, TI_K3_VTM_MAX_TS),
        VMSTATE_BOOL_V(maxt_alert, TIK3VtmState, 2),
        VMSTATE_UINT32_ARRAY_V(vd_devinfo, TIK3VtmState, TI_K3_VTM_MAX_VD, 3),
        VMSTATE_UINT32_ARRAY_V(vd_oppvid, TIK3VtmState, TI_K3_VTM_MAX_VD, 3),
        VMSTATE_UINT16_ARRAY_V(data_out, TIK3VtmState, TI_K3_VTM_MAX_TS, 4),
        VMSTATE_BOOL_ARRAY_V(data_valid, TIK3VtmState, TI_K3_VTM_MAX_TS, 4),
        VMSTATE_BOOL_ARRAY_V(eoc_fc, TIK3VtmState, TI_K3_VTM_MAX_TS, 4),
        VMSTATE_INT64_ARRAY_V(cont_start, TIK3VtmState, TI_K3_VTM_MAX_TS, 4),
        VMSTATE_UINT64_ARRAY_V(cont_done, TIK3VtmState, TI_K3_VTM_MAX_TS, 4),
        VMSTATE_INT64_ARRAY_V(soc_end, TIK3VtmState, TI_K3_VTM_MAX_TS, 4),
        VMSTATE_BOOL_ARRAY_V(maxt_stat, TIK3VtmState, TI_K3_VTM_MAX_TS, 5),
        VMSTATE_END_OF_LIST()
    },
    .subsections = (const VMStateDescription * const []) {
        &vmstate_ti_k3_vtm_warm,
        NULL
    },
};

static void ti_k3_vtm_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);
    ResettableClass *rc = RESETTABLE_CLASS(oc);

    dc->vmsd = &vmstate_ti_k3_vtm;
    dc->desc = "TI K3 VTM voltage and thermal manager";
    dc->realize = vtm_realize;
    device_class_set_props(dc, vtm_props);
    rc->phases.hold = vtm_reset_hold;
    rc->phases.exit = vtm_reset_exit;
}

static const TypeInfo ti_k3_vtm_info = {
    .name = TYPE_TI_K3_VTM,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3VtmState),
    .instance_init = vtm_init,
    .class_init = ti_k3_vtm_class_init,
};

static void ti_k3_vtm_register_types(void)
{
    type_register_static(&ti_k3_vtm_info);
}

type_init(ti_k3_vtm_register_types)
