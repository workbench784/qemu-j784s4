/*
 * TI K3 (J784S4) I2C controller: the multi-controller HS I2C module of
 * TRM SPRUJ52E section 12.1.3, registers of TI's register workbook
 * J784S4_Registers_Public_20250808 sheet 131 (I2C0).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_I2C_TI_K3_I2C_H
#define HW_I2C_TI_K3_I2C_H

#include "hw/core/sysbus.h"
#include "hw/i2c/i2c.h"
#include "qemu/fifo8.h"
#include "qapi/qapi-types-common.h"
#include "qom/object.h"

#define TYPE_TI_K3_I2C "ti-k3-i2c"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3I2CState, TI_K3_I2C)

/*
 * The target (slave) side of a controller on a bus: an I2C device that
 * answers at the controller's own addresses (I2C_OA, OA1-3) and the
 * general call, on the bus it is plugged into (another controller's,
 * or any I2C bus):
 *   -device ti-k3-i2c-target,bus=i2c-bus.1,controller=/machine/soc/main_i2c2
 */
#define TYPE_TI_K3_I2C_TARGET "ti-k3-i2c-target"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3I2CTargetState, TI_K3_I2C_TARGET)

#define TI_K3_I2C_REG_SIZE  0x100

struct TIK3I2CState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;
    I2CBus *bus;

    /* properties */
    uint16_t revnb_lo;
    uint16_t revnb_hi;
    uint32_t fifo_depth;        /* bytes per FIFO: 8, 16, 32 or 64 */
    bool hs_capable;            /* OPMODE 1 (HS) supported */
    bool wakeup_capable;        /* CLKSTOP_WAKEUP output connected */
    uint32_t sys_clk_hz;        /* I2Ci_SYS_CLK */
    OnOffAuto bus_timing;
    bool timing;                /* bus-timing resolved at realize */

    /* registers */
    uint16_t sysc;
    uint16_t events;            /* sticky IRQSTATUS_RAW bits (W1C) */
    uint16_t cond;              /* level IRQSTATUS_RAW bits, recomputed */
    uint16_t ie;
    uint16_t we;
    uint16_t dmarxwake;
    uint16_t dmatxwake;
    uint8_t dmarx_en;
    uint8_t dmatx_en;
    uint16_t buf;
    uint16_t cnt;               /* DCOUNT: counts down during an access */
    uint16_t con;
    uint16_t oa[4];             /* I2C_OA (with MCODE), OA1-3 */
    uint16_t sa;
    uint16_t psc;
    uint16_t scll;
    uint16_t sclh;
    uint16_t systest;
    uint16_t sblock;

    /* transfer state */
    Fifo8 rx;
    Fifo8 tx;
    uint8_t xfer;               /* access in progress: none, TX, RX */
    bool bb;                    /* the bus is held by this controller */
    bool done;                  /* DCOUNT reached, ARDY to come */
    bool pend_start;            /* START and address phase to run */
    bool pend_stop;             /* STOP to run */
    bool in_hs;                 /* the bus is in the second phase of HS */
    uint8_t step;               /* the bus step the timer is running */
    QEMUTimer *timer;
    bool loopback;              /* this access runs in SYSTEST loop-back */
    uint8_t cur_addr;           /* 7-bit target address of the open bus
                                   (bit 7 set: 10-bit, 0x80 | 11110XX) */

    /*
     * Input "arbitration" (TRM 12.1.3.2.2.9): another controller on this
     * bus transmits and pulls SDA low where this one sends a 1.
     */
    bool arb_in;

    /* input "line-held" (TRM 12.1.3.2.2.10 note): SCL bit 0, SDA bit 1 */
    uint8_t line_held;

    /* target mode (TRM 12.1.3.2.2.7/8, 12.1.3.3.6, 12.1.3.3.2.2) */
    uint8_t tgt;                /* target access: none, receive, transmit */
    uint8_t actoa;              /* I2C_ACTOA: the own address(es) matched */
    bool tgt_block;             /* SBLOCK: SCL held after the address */
    uint8_t tgt_match;          /* the last address match (not migrated) */
    uint8_t tgt_match10;        /* 10-bit own addresses whose first byte
                                   matched (not migrated) */
    uint8_t tgt_cand10;         /* waiting for the second address byte */
    bool tgt_ten;               /* addressed by a 10-bit own address */
    I2CSlave *port;             /* the ti-k3-i2c-target linked to it */

    /*
     * The LPSC's clock stop request (GPIO in "clkstop-req") and its
     * acknowledge (GPIO out "clkstop-ack"), as SYSC.IDLEMODE says.
     */
    qemu_irq clkstop_ack;
    bool cs_req;                /* the request, as last driven */
    bool cs_ack;                /* acknowledged, until the request drops */
    qemu_irq clkstop_wakeup;    /* GPIO out "clkstop-wakeup" */
    bool wake;                  /* its level (derived, not migrated) */

    /* "logged once" flags, per controller lifetime (not migrated) */
    uint32_t logged;

    /* tracing only (not migrated) */
    char *trace_name;           /* QOM name, made at the first event */
    int trace_irq;              /* the line's last traced level, -1 none */
};

struct TIK3I2CTargetState {
    I2CSlave parent_obj;

    TIK3I2CState *ctrl;         /* property "controller" */
};

I2CBus *ti_k3_i2c_bus(DeviceState *dev);
void ti_k3_i2c_module_reset(DeviceState *dev);

#endif
