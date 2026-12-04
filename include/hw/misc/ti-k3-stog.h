/*
 * TI K3 target timeout gasket (STOG)
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The register block and its error interrupt (TRM SPRUJ52E 3.2.7.3), and
 * a "target window": a second MMIO region the SoC maps over the targets
 * behind the gasket, enabled only while the gasket would end a transaction
 * there (software flush, or a timeout shorter than the target's answer).
 * Provenance and readings: hw/misc/ti-k3-stog.c,
 * docs/j784s4/blocks/interconnect/model.md.
 */

#ifndef HW_MISC_TI_K3_STOG_H
#define HW_MISC_TI_K3_STOG_H

#include "hw/core/sysbus.h"
#include "qom/object.h"
#include "qemu/timer.h"

#define TYPE_TI_K3_STOG "ti-k3-stog"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3Stog, TI_K3_STOG)

#define TI_K3_STOG_SIZE 0x400

/* ERR_RAW / ERR / ERR_MSK_SET / ERR_MSK_CLR bits */
#define TI_K3_STOG_ERR_TIMEOUT  (1u << 0)
#define TI_K3_STOG_ERR_UNEXP    (1u << 1)
#define TI_K3_STOG_ERR_CMD      (1u << 2)
#define TI_K3_STOG_ERR_ALL      7u

/* late responses of timed-out transactions held until they arrive */
#define TI_K3_STOG_LATE_MAX     16

typedef void (*TIK3StogIdsFn)(MemTxAttrs attrs, bool write, uint16_t *routeid,
                              uint8_t *privid);

struct TIK3Stog {
    SysBusDevice parent_obj;

    MemoryRegion iomem;     /* MMIO 0: the registers */
    MemoryRegion window;    /* MMIO 1: the target window (SoC maps it) */
    qemu_irq irq;           /* TRANS_ERR_LVL_OUT_0: ERR != 0 */

    /* properties */
    uint32_t pid;
    uint32_t cfg;
    uint64_t window_base;       /* where the SoC maps the window */
    uint64_t window_size;
    uint32_t target_latency;    /* gasket clocks a target takes to answer */
    uint32_t accept_latency;    /* gasket clocks to accept a command */
    bool late_response;         /* a timed-out target answers later */
    uint32_t clock_hz;          /* the gasket's clock, for TIMER */
    bool bus_error;             /* an ended access answers a bus error */
    uint32_t err_mask_reset;    /* ERR_MSK_SET/CLR reset (sheet) */

    /* registers */
    uint32_t enable;
    uint32_t flush;             /* FL 3:0 */
    uint32_t timeout;           /* TO 29:0 */
    uint32_t raw;
    uint32_t mask;
    uint32_t tm_cnt;
    uint32_t un_cnt;
    uint32_t err_val;
    uint32_t err_tag;
    uint32_t err_byt;
    uint32_t err_addr_u;
    uint32_t err_addr_l;
    /* TIMER: cycles counted while enabled */
    uint64_t timer_cycles;      /* at timer_ns, or for good when stopped */
    int64_t timer_ns;           /* virtual time of the last update */

    /* statistics, read-only QOM properties */
    uint32_t flushed;           /* accesses answered in flush mode */
    uint32_t timed_out;         /* accesses ended by a timeout */
    uint32_t cmd_timed_out;     /* of them, command timeouts */
    bool ext_flush;             /* input "ext-flush": FLUSH.EXT_FL */
    uint32_t unexpected;        /* late responses taken as unexpected */
    uint32_t discarded;         /* late responses discarded in flush mode */

    /*
     * Late responses on their way (property late-response): arrival time
     * (virtual ns), ERR_VAL's DIR and RID bits, the byte count.
     */
    QEMUTimer *late_timer;
    uint32_t late_n;
    int64_t late_at[TI_K3_STOG_LATE_MAX];
    uint32_t late_val[TI_K3_STOG_LATE_MAX];
    uint32_t late_byt[TI_K3_STOG_LATE_MAX];

    TIK3StogIdsFn ids;
};

/* The SoC's Route ID / Priv ID lookup for the error record (NULL: 0). */
void ti_k3_stog_set_ids(TIK3Stog *s, TIK3StogIdsFn fn);

#endif
