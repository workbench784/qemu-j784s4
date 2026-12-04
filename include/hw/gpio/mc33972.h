/*
 * NXP MC33972 multiple switch detection interface with suppressed wake-up
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_GPIO_MC33972_H
#define HW_GPIO_MC33972_H

#include "hw/ssi/ssi.h"
#include "qom/object.h"

#define TYPE_MC33972 "mc33972"
#define TYPE_MC33975 "mc33975"
OBJECT_DECLARE_TYPE(MC33972State, MC33972Class, MC33972)

#define MC33972_NUM_SG      14
#define MC33972_NUM_SP      8

struct MC33972State {
    SSIPeripheral parent_obj;

    /* programmed registers; SP in bits 7-0, SG in bits 13-0 */
    uint8_t settings;       /* SP switch-to-battery (1) or ground (0) */
    uint8_t wake_sp;        /* wake-up / interrupt enables */
    uint16_t wake_sg;
    uint8_t metallic_sp;    /* wetting current 16 mA (1) or 2 mA (0) */
    uint16_t metallic_sg;
    uint8_t timer_sp;       /* wetting current timer on (1) */
    uint16_t timer_sg;
    uint8_t tri_sp;         /* input tri-state (1) or active (0) */
    uint16_t tri_sg;
    uint8_t analog;         /* bits 6-5 current, 4-0 channel */
    uint8_t sleep_cfg;      /* last sleep command: bits 5-3 int, 2-0 scan */
    bool calibrated;
    bool rst_flg;           /* set by power-on and reset, MC33975 SO bit 22 */

    /* switch inputs: bits 0-13 SG0-SG13, bits 14-21 SP0-SP7 (1 = closed) */
    uint32_t inputs;
    uint32_t sleep_inputs;  /* the inputs when the sleep command came */

    bool sleep;
    bool int_low;           /* the INT pin */
    bool cs_low;
    bool change_in_cs;      /* an interrupting change while CS was low */
    bool wake_in;           /* level on the WAKE pin's input side */

    /* the 24-bit shift register */
    uint32_t shift;
    uint32_t nbits;

    QEMUTimer *int_timer;
    QEMUTimer *scan_timer;
    qemu_irq int_out;
    qemu_irq wake_out;
};

/* what differs between the MC33972 and the MC33975 */
struct MC33972Class {
    SSIPeripheralClass parent_class;

    bool so_reset_flag;     /* SO bit 22: reset flag (1) or INT flag (0) */
    int32_t wet_up_ua;      /* switch-to-ground wetting current, pull-up */
    int32_t sus_up_ua;      /* switch-to-ground sustain current, pull-up */
    int32_t wet_down_ua;    /* switch-to-battery wetting current, pull-down */
    int32_t sus_down_ua;    /* switch-to-battery sustain current, pull-down */
};

#endif
