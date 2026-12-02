/*
 * TI K3 (J784S4) EPWM and ECAP
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * EPWM (TRM SPRUJ52E 12.4.2): time base, counter compare, action
 * qualifier, dead band, trip zones, event trigger; ECAP (12.4.1): time
 * stamp counter, four-event capture, APWM.
 * docs/j784s4/blocks/epwm-ecap-eqep/model.md. The
 * EQEP (12.4.3) is ti-k3-eqep (hw/timer/ti-k3-eqep.h).
 */
#ifndef HW_TIMER_TI_K3_EPWM_H
#define HW_TIMER_TI_K3_EPWM_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_TI_K3_EPWM "ti-k3-epwm"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3EpwmState, TI_K3_EPWM)

#define TYPE_TI_K3_ECAP "ti-k3-ecap"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3EcapState, TI_K3_ECAP)

/*
 * GPIO names: outputs "out" (0 EPWMxA, 1 EPWMxB), "out-en" (their output
 * enables: 1 driven, 0 high impedance), "synco", "soc" (0 SOCA, 1 SOCB:
 * one pulse per start of conversion); inputs below
 */
#define TI_K3_EPWM_OUT      "out"
#define TI_K3_EPWM_OUT_EN   "out-en"
#define TI_K3_EPWM_SYNCO    "synco"
#define TI_K3_EPWM_SOC      "soc"
#define TI_K3_EPWM_SYNCI    "synci"     /* rising edge = sync pulse */
#define TI_K3_EPWM_TZ       "tz"        /* 6 trip inputs, active low */
#define TI_K3_EPWM_TBCLKEN  "tb-clken"  /* CTRL_MMR EPWMn_CTRL.TB_CLKEN */
#define TI_K3_EPWM_EALLOW   "eallow"    /* CTRL_MMR EPWMn_CTRL.EALLOW */
#define TI_K3_EPWM_TZ_NUM   6

#define TI_K3_ECAP_IN       "capin"     /* ECAPx_IN_APWM_OUT as input */
#define TI_K3_ECAP_OUT      "apwm"      /* ECAPx_IN_APWM_OUT as output */
#define TI_K3_ECAP_SYNCI    "synci"
#define TI_K3_ECAP_SYNCO    "synco"

struct TIK3EpwmState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    QEMUTimer *timer;           /* next time-base event that matters */
    QEMUTimer *db_timer;        /* dead-band delayed edges */
    qemu_irq etint;             /* sysbus IRQ 0: EPWM_ETINT (pulse) */
    qemu_irq tripzint;          /* sysbus IRQ 1: EPWM_TRIPZINT (pulse) */
    qemu_irq out[2];
    qemu_irq out_en[2];
    qemu_irq synco;
    qemu_irq soc[2];            /* PWM_SOCA / PWM_SOCB (pulse) */
    uint32_t ficlk_hz;

    /* registers (16-bit) */
    uint16_t tbctl, tbsts, tbphshr, tbphs, tbprd, tbprd_sh;
    uint16_t cmpctl, cmpahr, cmpa, cmpa_sh, cmpb, cmpb_sh;
    uint16_t cmpahr_sh;
    bool cmpahr_pending;        /* CMPAHR shadow written since the load */
    uint16_t aqctl[2], aqsfrc, aqcsfrc, aqcsfrc_sh;
    uint16_t dbctl, dbred, dbfed, pcctl, hrctl;
    uint16_t tzsel, tzctl, tzeint, tzflg;
    uint16_t etsel, etps, etflg;
    bool prd_pending, csf_pending;
    bool phs_pending;           /* sync: TBPHS load at the next TBCLK */

    /* time base */
    uint16_t cnt;
    bool up;                    /* TBSTS.CTRDIR */
    bool running;
    int64_t epoch_ns;           /* virtual time of tick 0 */
    uint64_t ticks;             /* ticks done since epoch_ns */
    uint32_t div;               /* FICLK cycles per TBCLK */

    /* signals */
    bool aq[2];                 /* action-qualifier outputs */
    bool red, fed;              /* dead-band RED / FED signals */
    int64_t red_at, fed_at;     /* pending delayed edge, -1 none */
    bool pin[2];
    bool pin_en[2];             /* output enables (high impedance: 0) */
    bool ost, cbc;              /* trip conditions in force */
    uint8_t tz_in;              /* input levels, bit n = TZn high */
    bool tb_clken, eallow;
};

struct TIK3EcapState {
    SysBusDevice parent_obj;

    MemoryRegion iomem;
    QEMUTimer *timer;
    qemu_irq irq;               /* ECAP_INT (pulse) */
    qemu_irq apwm;
    qemu_irq synco;
    uint32_t ficlk_hz;

    uint32_t cap[4], cntphs;
    uint32_t ecctl;             /* ECCTL1 low, ECCTL2 high */
    uint16_t eceint, ecflg;
    bool cap_sh_written[2];     /* APWM shadow CAP3/CAP4 written */

    uint32_t tscnt;             /* at epoch */
    int64_t epoch_ns;
    bool running;
    uint8_t mod4;
    bool frozen;                /* one-shot stop reached */
    uint8_t pscnt;              /* prescaler edge count */
    bool psout;                 /* prescaled signal level */
    bool in_level;
    bool out_level;
    bool prd_hit;               /* APWM: TSCNT = PRD, 0 at the next tick */
};

void ti_k3_epwm_set_ficlk(TIK3EpwmState *s, uint32_t hz);

#endif
