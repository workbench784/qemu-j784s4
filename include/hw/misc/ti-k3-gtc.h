/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Copyright (c) 2026 CMBLU Energy AG
 * Author: Wadim Mueller <wafgo01@gmail.com>
 */
#ifndef HW_MISC_TI_K3_GTC_H
#define HW_MISC_TI_K3_GTC_H

#include "hw/core/sysbus.h"
#include "hw/core/clock.h"
#include "hw/core/irq.h"
#include "qemu/notify.h"
#include "qemu/timer.h"
#include "qom/object.h"

#define TYPE_TI_K3_GTC "ti-k3-gtc"
/* qdev GPIO output 0: GTC_GTC_PUSH_EVENT_0, bit PUSHEVT of the count */
#define TI_K3_GTC_PUSH_EVENT "push-event"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3GtcState, TI_K3_GTC)

struct TIK3GtcState {
    SysBusDevice parent_obj;
    MemoryRegion iomem;     /* mmio 0: GTC_CFG1, counter control */
    MemoryRegion iomem_cfg0;    /* mmio 1: GTC_CFG0, peripheral MMRs */
    MemoryRegion iomem_cfg2;    /* mmio 2: GTC_CFG2, counter status */
    MemoryRegion iomem_cfg3;    /* mmio 3: GTC_CFG3, timer control */

    uint32_t cntcr;    /* CNTCR: bit 0 EN, bit 1 HDBG */
    uint32_t cntfid0;  /* GTC frequency id 0, in Hz. */
    uint32_t pushevt;  /* GTC_PUSHEVT EXPBIT_SEL (5:0) */
    uint64_t cntcv_base;    /* CNTCV at base_ns (EN set) */
    int64_t base_ns;        /* QEMU_CLOCK_VIRTUAL time of cntcv_base */
    uint64_t cntcv_held;    /* CNTCV while CNTCR.EN is clear */
    Clock *clk;             /* GTC_CLK, when connected: the count's rate */
    bool warned_fid;        /* LOG_UNIMP once */
    uint32_t warned_fid_hz;  /* last CNTFID0 warned of (not migrated) */
    NotifierList count_changed;  /* EN changed, CNTCV loaded, reset */
    bool warm_next;         /* the next reset is a warm one: keep all */

    /* the push event output (GPIO TI_K3_GTC_PUSH_EVENT) */
    qemu_irq push_out;
    QEMUTimer *push_timer;  /* at the next toggle of the selected bit */
    uint64_t push_next;     /* the count of that toggle */
    bool push_level;        /* the output's level */
    uint32_t warned_push_sel;  /* last too-fast PUSHEVT logged + 1 */

    /* properties */
    uint32_t reset_cntcr;
    uint32_t reset_cntfid0;
    uint32_t counter_hz;    /* CNTCV's rate without "clk"; 0: no CNTCV */
};

/*
 * The system counter as the CPUs see it (only with "counter-hz" set):
 * the count now, and the QEMU_CLOCK_VIRTUAL time in ns at which the
 * count reaches @count (INT64_MAX: never, the counter is stopped or the
 * time is out of range). A listener is told whenever the count stops,
 * starts or is loaded, so a CPU can recompute its timers' deadlines.
 */
uint64_t ti_k3_gtc_count(TIK3GtcState *s);
int64_t ti_k3_gtc_count_to_ns(TIK3GtcState *s, uint64_t count);
void ti_k3_gtc_add_listener(TIK3GtcState *s, Notifier *n);
void ti_k3_gtc_next_reset_warm(TIK3GtcState *s);
void ti_k3_gtc_next_reset_cold(TIK3GtcState *s);

#endif /* HW_MISC_TI_K3_GTC_H */
