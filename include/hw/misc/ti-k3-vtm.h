/*
 * TI K3 VTM (voltage and thermal manager), J7200-type (J784S4 WKUP_VTM0)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_K3_VTM_H
#define HW_MISC_TI_K3_VTM_H

#include "hw/core/sysbus.h"
#include "qemu/timer.h"
#include "qom/object.h"

#define TYPE_TI_K3_VTM "ti-k3-vtm"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3VtmState, TI_K3_VTM)

#define TI_K3_VTM_MMIO_SIZE     0x400
#define TI_K3_VTM_MAX_TS        8
#define TI_K3_VTM_MAX_VD        8

struct TIK3VtmState {
    SysBusDevice parent_obj;

    MemoryRegion cfg1;          /* sysbus MMIO 0: VTM_CFG1 */
    MemoryRegion cfg2;          /* sysbus MMIO 1: VTM_CFG2 (VTM_MMR) */

    /* properties */
    uint8_t num_ts;
    uint8_t num_vd;
    uint8_t vd_map;
    uint32_t vd_devinfo_map;    /* VD_DEVINFO_v VD_MAP, a nibble per VD */
    uint32_t ts_vd_map;         /* TMPSENS_STAT_j VD_MAP, a nibble per sensor */
    int32_t temp_mc[TI_K3_VTM_MAX_TS];  /* milli-Celsius, per sensor */

    /* VTM_CFG1 */
    uint32_t vd_evt_sel[TI_K3_VTM_MAX_VD];
    uint32_t vd_devinfo[TI_K3_VTM_MAX_VD];  /* AVS0_SUP b12 (R/W) */
    uint32_t vd_oppvid[TI_K3_VTM_MAX_VD];
    uint32_t int_raw[3];        /* GT_TH1, GT_TH2, LT_TH0 */
    uint32_t int_en[3];
    uint32_t ts_ctrl1[TI_K3_VTM_MAX_TS];
    uint32_t ts_th[TI_K3_VTM_MAX_TS];
    uint32_t ts_th2[TI_K3_VTM_MAX_TS];
    /* VTM_CFG2 */
    uint32_t clk_ctrl, misc_ctrl, misc_ctrl2, sample_ctrl;
    uint32_t ts_ctrl2[TI_K3_VTM_MAX_TS];
    uint32_t ts_trim[TI_K3_VTM_MAX_TS];
    /* THERM_MAXTEMP_OUTRANGE_ALERT, GPIO out "maxt-alert" */
    bool maxt_alert;
    qemu_irq maxt_irq;
    /* TMPSENS_STAT_j MAXT_OUTRG_ALERT: set at THR, held down to THR0 */
    bool maxt_stat[TI_K3_VTM_MAX_TS];
    /* the next reset is a warm one (mod_g_rst_n only); not migrated */
    bool warm_next;
    /* THERM_LVL_GT_TH1 / GT_TH2 / LT_TH0 INTR_OUT_0: sysbus IRQs 0..2 */
    qemu_irq int_irq[3];
    /*
     * The sensors' conversions (hw/misc/ti-k3-vtm.c "Sampling"): the
     * latched DATA_OUT, DATA_VALID and EOC_FC_UPDATE, when the running
     * continuous series started and how many conversions it has latched,
     * and a one-shot (SOC) conversion's end (-1: none).
     */
    uint16_t data_out[TI_K3_VTM_MAX_TS];
    bool data_valid[TI_K3_VTM_MAX_TS];
    bool eoc_fc[TI_K3_VTM_MAX_TS];
    int64_t cont_start[TI_K3_VTM_MAX_TS];
    uint64_t cont_done[TI_K3_VTM_MAX_TS];
    int64_t soc_end[TI_K3_VTM_MAX_TS];
    QEMUTimer *timer;
    /* eFuse and clock properties */
    uint32_t efuse_clk_div;
    uint32_t efuse_sample_per;
    uint32_t efuse_trim[TI_K3_VTM_MAX_TS];
    uint32_t efuse_avs0_sup[TI_K3_VTM_MAX_VD];
    uint32_t efuse_oppvid[TI_K3_VTM_MAX_VD];
    uint32_t ref_clk_hz;
    uint32_t ref2_clk_hz;
};

/* ADC code (DATA_OUT, 0..1023) of @mc milli-Celsius, golden curve. */
int ti_k3_vtm_temp_to_code(int32_t mc);
/* milli-Celsius of ADC code @code, as Linux k3_j72xx_bandgap computes it. */
int32_t ti_k3_vtm_code_to_temp(int code);

/*
 * The next reset of @s is a warm reset: the module reset mod_g_rst_n only,
 * not the POR reset mod_por_rst_n (sheet 249 gives each field's source).
 */
void ti_k3_vtm_next_reset_warm(TIK3VtmState *s);
/*
 * The next reset of @s is a power-on reset after all (mod_por_rst_n as
 * well): undoes ti_k3_vtm_next_reset_warm().
 */
void ti_k3_vtm_next_reset_cold(TIK3VtmState *s);

#endif
