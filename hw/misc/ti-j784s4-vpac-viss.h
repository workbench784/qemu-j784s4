/*
 * TI J784S4 VPAC: the VISS0 sub-block (ti-j784s4-vpac-viss.c) and the
 * parts of the VPAC model (ti-j784s4-vpac.c) it uses.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_MISC_TI_J784S4_VPAC_VISS_H
#define HW_MISC_TI_J784S4_VPAC_VISS_H

#include "hw/misc/ti-j784s4-vpac.h"
#include "migration/vmstate.h"

/* ti-j784s4-vpac.c: offsets are in the 2 MiB VPAC window */
uint64_t ti_vpac_mmio_read(TIJ784S4VpacState *s, hwaddr off);
void ti_vpac_mmio_write(TIJ784S4VpacState *s, hwaddr off, uint32_t val);
uint32_t *ti_vpac_word(TIJ784S4VpacState *s, hwaddr off);
uint32_t ti_vpac_w1x_mask(hwaddr off);
void ti_vpac_event(TIJ784S4VpacState *s, int k, int bit);
bool ti_vpac_hwa_busy(TIJ784S4VpacState *s, int hwa);

/* ti-j784s4-vpac-viss.c */
#define TI_VPAC_VISS_SL2_ERR    "viss-sl2-err"
void ti_vpac_viss_realize(TIJ784S4VpacState *s);
void ti_vpac_viss_reset(TIJ784S4VpacState *s);
void ti_vpac_viss_frame(TIJ784S4VpacState *s, bool start);
bool ti_vpac_viss_held(TIJ784S4VpacState *s);
extern const VMStateDescription vmstate_ti_vpac_viss;

#endif
