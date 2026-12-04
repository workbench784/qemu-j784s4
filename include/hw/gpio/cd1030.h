/*
 * NXP CD1030 33-channel multiple switch detection interface
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_GPIO_CD1030_H
#define HW_GPIO_CD1030_H

#include "hw/ssi/ssi.h"
#include "qom/object.h"

#define TYPE_CD1030 "cd1030"
OBJECT_DECLARE_SIMPLE_TYPE(CD1030State, CD1030)

#define CD1030_NUM_SG       21
#define CD1030_NUM_SP       12
#define CD1030_NUM_REGS     0x1e    /* configuration addresses 0x00-0x1d */

struct CD1030State {
    SSIPeripheral parent_obj;

    /* configuration registers, by SPI address */
    uint32_t regs[CD1030_NUM_REGS];

    /* switch inputs, 1 = closed: bits 0-20 SG0-SG20, bits 0-11 SP0-SP11 */
    uint32_t sg;
    uint32_t sp;

    /* fault status register bits (data sheet table 44) */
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
