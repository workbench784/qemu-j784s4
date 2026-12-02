/*
 * TI K3 GPIO module ("ti,keystone-gpio" IP), as on the J784S4
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * See hw/gpio/ti-k3-gpio.c for the sources and the limits.
 */

#ifndef HW_GPIO_TI_K3_GPIO_H
#define HW_GPIO_TI_K3_GPIO_H

#include "hw/core/sysbus.h"
#include "qom/object.h"
#include "qemu/timer.h"

#define TYPE_TI_K3_GPIO "ti-k3-gpio"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3GpioState, TI_K3_GPIO)

/* 144 pins in five register sets of 32 (the last one only 16 wide) */
#define TI_K3_GPIO_MAX_PINS     144
#define TI_K3_GPIO_NUM_SETS     5
#define TI_K3_GPIO_MAX_BANKS    9       /* 16-pin banks */
#define TI_K3_GPIO_MAX_GROUP    4       /* instances sharing pads */
#define TI_K3_GPIO_MMIO_SIZE    0x100

struct TIK3GpioState {
    SysBusDevice parent_obj;

    MemoryRegion mmio;

    /* properties */
    uint32_t num_pins;          /* pins with a pad; the bits above: no pad */
    uint32_t num_bank_irqs;     /* bank interrupt outputs */
    uint16_t tisci_dev_id;      /* for the traces */

    /* registers, per register set k (banks 2k, 2k + 1) */
    uint32_t dir[TI_K3_GPIO_NUM_SETS];      /* 1: input */
    uint32_t out[TI_K3_GPIO_NUM_SETS];
    uint32_t ris[TI_K3_GPIO_NUM_SETS];
    uint32_t fal[TI_K3_GPIO_NUM_SETS];
    uint32_t intstat[TI_K3_GPIO_NUM_SETS];
    uint32_t binten;
    uint64_t pull_up[2];        /* properties: pins high when undriven */

    /* the levels driven onto the pads from outside (in-lines, pin<N>) */
    uint32_t ext[TI_K3_GPIO_NUM_SETS];
    /* pins something outside has driven (in-line, pin<N>): no pad pull */
    uint32_t drv[TI_K3_GPIO_NUM_SETS];

    /* cached, recomputed from the above (not migrated) */
    uint32_t level[TI_K3_GPIO_NUM_SETS];    /* pad levels */
    /* pins whose pad is not muxed to GPIO: the input reads 0 (migrated) */
    uint32_t cut[TI_K3_GPIO_NUM_SETS];
    bool unpinned_logged;
    bool lvl;                   /* the lvl-irq level (any INTSTAT bit) */

    qemu_irq pin_out[TI_K3_GPIO_MAX_PINS];
    qemu_irq pad_out[TI_K3_GPIO_MAX_PINS];  /* named "pad" */
    qemu_irq pin_irq[TI_K3_GPIO_MAX_PINS];  /* named "pin-irq" */
    qemu_irq bank_irq[TI_K3_GPIO_MAX_BANKS];
    qemu_irq lvl_irq;                       /* named "lvl-irq" */

    /* debounce: the period per pin from the SoC, the changes pending */
    int64_t (*debounce_ns)(void *opaque, TIK3GpioState *s, int pin);
    void *debounce_opaque;
    QEMUTimer *db_timer;
    uint32_t db_pend[TI_K3_GPIO_NUM_SETS];
    uint32_t db_val[TI_K3_GPIO_NUM_SETS];
    int64_t db_deadline[TI_K3_GPIO_MAX_PINS];

    /*
     * Pads shared with other instances (the J784S4's VGPIO_SEL), set by
     * the SoC with ti_k3_gpio_share_pads(): grp[] in VGPIO_SEL order,
     * pad_ctl() the index in grp[] of the instance driving @pin's pad,
     * TI_K3_GPIO_PAD_OWN (the pin has a pad of its own) or
     * TI_K3_GPIO_PAD_NONE (no instance drives it: an input); *@flags (0
     * on entry) takes the pad's TI_K3_GPIO_PADF_* bits.
     */
    TIK3GpioState *grp[TI_K3_GPIO_MAX_GROUP];
    int grp_n;
    int (*pad_ctl)(void *opaque, TIK3GpioState *s, int pin, unsigned *flags);
    void *pad_ctl_opaque;

    /* the module's clock, asked at each access and pad change */
    int (*clk)(void *opaque, TIK3GpioState *s);
    void *clk_opaque;
};

#define TI_K3_GPIO_PAD_OWN      (-1)
#define TI_K3_GPIO_PAD_NONE     (-2)

/* pad_ctl flags: the pad's output driver is off; its pull resistor */
#define TI_K3_GPIO_PADF_TX_DIS      1u
#define TI_K3_GPIO_PADF_PULL_UP     2u
#define TI_K3_GPIO_PADF_PULL_DOWN   4u
/* the pad is muxed to another function: no GPIO drives or reads it */
#define TI_K3_GPIO_PADF_NOT_GPIO    8u
/*
 * the pad drives a level of its own (the J784S4's deep-sleep pad state):
 * 1 with DRIVE_HI, else 0, whatever the GPIOs and the outside do
 */
#define TI_K3_GPIO_PADF_DRIVE       16u
#define TI_K3_GPIO_PADF_DRIVE_HI    32u

/*
 * What the clock function answers: the module is clocked; its clock is
 * stopped (no register access, no edge detection); or the clock stop
 * request was acknowledged for the module, which keeps a clock to detect
 * wake-up edges (no register access; the J784S4's WKUP_GPIO_CTRL WAKEN).
 */
#define TI_K3_GPIO_CLK_ON           0
#define TI_K3_GPIO_CLK_STOPPED      1
#define TI_K3_GPIO_CLK_WAKE         2

/*
 * @n instances (VGPIO_SEL order) share their pads: one external level
 * per pad, seen by every member (IN_DATA, edges), driven by the member
 * @ctl names. Call after realize, before reset; the members' pull-ups
 * are ORed per shared pad.
 */
void ti_k3_gpio_share_pads(TIK3GpioState **members, int n,
                           int (*ctl)(void *opaque, TIK3GpioState *s,
                                      int pin, unsigned *flags),
                           void *opaque);
/* What @ctl answers may have changed (a VGPIO_SEL write): recompute. */
void ti_k3_gpio_pads_changed(TIK3GpioState *s);

/*
 * @fn gives the debounce period of @pin in ns (0: none), asked at each
 * change of the pin's external level.
 */
void ti_k3_gpio_set_debounce_fn(TIK3GpioState *s,
                                int64_t (*fn)(void *opaque, TIK3GpioState *g,
                                              int pin),
                                void *opaque);

/* @fn gives the state of the module's clock (TI_K3_GPIO_CLK_*). */
void ti_k3_gpio_set_clk_fn(TIK3GpioState *s,
                           int (*fn)(void *opaque, TIK3GpioState *g),
                           void *opaque);

#endif /* HW_GPIO_TI_K3_GPIO_H */
