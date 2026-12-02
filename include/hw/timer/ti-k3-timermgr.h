/*
 * TI K3 NAVSS Timer Manager (NAVSS0_TIMERMGR_0/1, TRM SPRUJ52E 11.2)
 *
 * See hw/timer/ti-k3-timermgr.c for the provenance and limits.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_TIMER_TI_K3_TIMERMGR_H
#define HW_TIMER_TI_K3_TIMERMGR_H

#include "hw/core/sysbus.h"
#include "qemu/timer.h"
#include "qom/object.h"

#define TYPE_TI_K3_TIMERMGR "ti-k3-timermgr"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3TimermgrState, TI_K3_TIMERMGR)

#define TI_K3_TIMERMGR_NUM_TIMERS   1024
#define TI_K3_TIMERMGR_CFG_SIZE     0x200
#define TI_K3_TIMERMGR_OES_SIZE     0x1000
#define TI_K3_TIMERMGR_TIMERS_SIZE  0x40000     /* 64 pages of 4 KB */
#define TI_K3_TIMERMGR_PAGE_SIZE    0x1000
#define TI_K3_TIMERMGR_OES_NONE     0xffff

/* sysbus MMIO 0: CFG_CONFIG, 1: CFG_OES, 2: CFG_TIMERS */

typedef struct TIK3TimermgrTimer {
    uint64_t deadline;      /* 64-bit tick count it expires past */
    uint32_t setup;         /* SETUP_j_k COUNT (the reprogramming RAM) */
    uint32_t control;       /* AUTO_RESET (8) and TIMER_ENABLED (0) */
    uint32_t expired_seq;   /* order of expiry, 0: not expired */
    uint16_t oes;           /* OES_EVENTIDX_j */
} TIK3TimermgrTimer;

struct TIK3TimermgrState {
    SysBusDevice parent_obj;
    MemoryRegion cfg;
    MemoryRegion oes;
    MemoryRegion timers;
    QEMUTimer *qtimer;

    TIK3TimermgrTimer timer[TI_K3_TIMERMGR_NUM_TIMERS];
    uint32_t cntl;          /* MAX_TIMER (10:1), ENABLE (0) */
    uint64_t count_base;    /* 64-bit tick count at ns_base */
    int64_t ns_base;        /* virtual clock at the last ENABLE change */
    uint32_t next_seq;      /* expiry order counter */

    /* properties */
    uint64_t tick_hz;
    uint16_t tisci_dev_id;
    Object *inta;           /* the INTA its events go to (TIK3IntaState) */
};

#endif
