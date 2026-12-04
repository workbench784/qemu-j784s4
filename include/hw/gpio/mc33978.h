/*
 * NXP MC33978 22-channel multiple switch detection interface
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_GPIO_MC33978_H
#define HW_GPIO_MC33978_H

#include "hw/ssi/ssi.h"
#include "qom/object.h"

#define TYPE_MC33978 "mc33978"
/* MC34978: the same device for a wider temperature range */
#define TYPE_MC34978 "mc34978"
#define TYPE_MC33CD1020 "mc33cd1020"   /* NXP CD1020, a variant */
OBJECT_DECLARE_SIMPLE_TYPE(MC33978State, MC33978)

#define MC33978_NUM_SG      14
#define MC33978_NUM_SP      8
#define MC33978_NUM_REGS    0x1e    /* configuration addresses 0x00-0x1d */

struct MC33978State {
    SSIPeripheral parent_obj;

    /* the variant's write masks by SPI address; 0 = no such register */
    const uint32_t *wmask;

    /* configuration registers, by SPI address */
    uint32_t regs[MC33978_NUM_REGS];

    /* switch inputs: bits 0-13 SG0-SG13, bits 14-21 SP0-SP7 (1 = closed) */
    uint32_t inputs;

    /* fault status register bits (data sheet table 46) */
    uint32_t faults;
    bool fault_status;
    bool intflg;
    bool int_b_low;         /* latched INT_B */
    bool int_pulse;         /* a 100 us pulse running */
    bool lpm;

    /* the 32-bit frame */
    uint32_t shift;         /* MOSI bits in, MISO bits out */
    uint32_t nbits;         /* bits clocked since CS_B fell */
    uint8_t last_cmd;       /* command byte of the last accepted frame */

    QEMUTimer *pulse_timer;
    qemu_irq int_b;
};

#endif
