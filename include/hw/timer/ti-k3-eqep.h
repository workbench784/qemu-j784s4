/*
 * TI K3 enhanced quadrature encoder pulse module (EQEP), as on J784S4
 * (EQEP0-2)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_TIMER_TI_K3_EQEP_H
#define HW_TIMER_TI_K3_EQEP_H

#include "hw/core/sysbus.h"
#include "hw/core/clock.h"
#include "qemu/timer.h"
#include "qom/object.h"

#define TYPE_TI_K3_EQEP "ti-k3-eqep"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3EqepState, TI_K3_EQEP)

#define TI_K3_EQEP_MMIO_SIZE 0x100

/* GPIO inputs "in": 0 = EQEPA, 1 = EQEPB, 2 = EQEPI (index), 3 = EQEPS */
#define TI_K3_EQEP_IN       "in"
#define TI_K3_EQEP_IN_NUM   4
/* EQEP phase error output: QINT_EN_FLG QPEI_FLG (CTRL_MMR0 EQEP_STAT) */
#define TI_K3_EQEP_PHASE_ERR "phase-err"

struct TIK3EqepState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    qemu_irq irq;
    qemu_irq phase_err;     /* TI_K3_EQEP_PHASE_ERR: QFLG PHE level */
    /* the next unit time-out or watchdog time-out that can interrupt */
    QEMUTimer *timer;
    /* the module clock (EQEP_VBUS_CLK, SYSCLKOUT); unconnected: freq_hz */
    Clock *clk;
    uint32_t freq_hz;

    uint32_t poscnt;
    uint32_t posinit;
    uint32_t posmax;
    uint32_t poscmp;        /* active */
    uint32_t poscmp_sh;
    bool poscmp_pending;
    uint32_t posilat;
    uint32_t posslat;
    uint32_t poslat;
    uint32_t utmr;
    uint32_t uprd;
    uint16_t wdtmr;
    uint16_t wdprd;
    uint32_t dec_ctl;       /* QDECCTL (15:0), QEPCTL (31:16) */
    uint32_t cap_pos;       /* QCAPCTL (15:0), QPOSCTL (31:16) */
    uint16_t qeint;
    uint16_t qflg;
    uint16_t qepsts;        /* the stored bits; QDF from qdf */
    uint16_t qctmr;
    uint16_t qcprd;
    uint16_t qctmrlat;
    uint16_t qcprdlat;

    /* time: ticks at seg_hz from seg_ns, 'done' taken */
    int64_t seg_ns;
    uint32_t seg_hz;
    uint64_t done;
    uint32_t wd_sub;        /* SYSCLKOUT ticks toward the next /64 */
    uint32_t cap_sub;       /* SYSCLKOUT ticks toward the next CCPS tick */

    uint8_t pins;           /* raw input levels, bit n = input n */
    bool qdf;               /* direction: true = forward (count up) */
    bool first_idx;         /* the first index marker was seen */
    bool dir_changed;       /* since the last unit position event */
    uint16_t upps_cnt;      /* QCLKs toward the next unit position event */
};

#endif
