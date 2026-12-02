/*
 * TI J784S4 VPAC LDC0 (lens distortion correction): the sub-block's
 * behaviour on top of the VPAC register file (ti-j784s4-vpac.c).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_J784S4_VPAC_LDC_H
#define HW_MISC_TI_J784S4_VPAC_LDC_H

#include "hw/misc/ti-j784s4-vpac.h"
#include "migration/vmstate.h"

/* LDC0 window offsets in the VPAC window (sheet 248_VPAC0) */
#define TI_LDC_BASE             0x020000
#define TI_LDC_END              0x038000
#define TI_LDC_DEBUG_CTRL       0x020204

/* INTD group 1 (LDC0) event bits (sheet 248 ENABLE_REG_*_1) */
#define TI_LDC_EV_PIX_IBLK_OUTOFBOUND   0
#define TI_LDC_EV_MESH_IBLK_OUTOFBOUND  1
#define TI_LDC_EV_PIX_IBLK_MEMOVF       2
#define TI_LDC_EV_MESH_IBLK_MEMOVF      3
#define TI_LDC_EV_IFR_OUTOFBOUND        4
#define TI_LDC_EV_INT_SZOVF             5
#define TI_LDC_EV_SL2_WR_ERR            7
#define TI_LDC_EV_VBUSM_RD_ERR          8

/*
 * Named GPIO input of the VPAC device: an SL2 write status of the LDC
 * LSE, line channel * 8 + status (status 1-7, TRM Table 6-171), from the
 * SL2 side.
 */
#define TI_VPAC_LDC_SL2_ERR             "ldc-sl2-err"
#define TI_VPAC_LDC_SL2_ERR_LINES       128

/* The word at @off of the VPAC window (ti-j784s4-vpac.c) */
uint32_t *ti_vpac_reg(TIJ784S4VpacState *s, hwaddr off);

void ti_vpac_ldc_realize(TIJ784S4VpacState *s);
void ti_vpac_ldc_reset(TIJ784S4VpacState *s);
/* A guest read of the LDC0 window: @v the stored value, returns the read */
uint32_t ti_vpac_ldc_read(TIJ784S4VpacState *s, hwaddr off, uint32_t v);
/* A guest write to the LDC0 window, after the register file stored it */
void ti_vpac_ldc_write(TIJ784S4VpacState *s, hwaddr off, uint32_t old,
                       uint32_t nv);
/* hts_init with LDC_EN set: the frame starts */
void ti_vpac_ldc_start(TIJ784S4VpacState *s);
/* The frame ends: error checks; returns the INTD group 1 events to raise */
uint32_t ti_vpac_ldc_frame(TIJ784S4VpacState *s);

extern const VMStateDescription vmstate_ti_vpac_ldc;

#endif
