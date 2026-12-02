/*
 * TI K3 ADC (ADC12, the J784S4's MCU_ADC0/1)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_ADC_TI_K3_ADC_H
#define HW_ADC_TI_K3_ADC_H

#include "hw/core/sysbus.h"
#include "qemu/timer.h"
#include "qom/object.h"

#define TYPE_TI_K3_ADC "ti-k3-adc"
OBJECT_DECLARE_SIMPLE_TYPE(TIK3AdcState, TI_K3_ADC)

#define TI_K3_ADC_STEPS         16
#define TI_K3_ADC_CHANNELS      8
#define TI_K3_ADC_FIFO_DEPTH    256     /* TRM §12.1.1.1.1 */
/* HW event sources (CTRL_MMR MCU_ADCn_CTRL TRIG_SEL, 5 bits) */
#define TI_K3_ADC_TRIG_SOURCES  32

typedef struct TIK3AdcFifo {
    uint32_t data[TI_K3_ADC_FIFO_DEPTH];
    uint32_t head;
    uint32_t count;
    uint32_t threshold;
    uint32_t dmareq;
} TIK3AdcFifo;

/*
 * What the sequencer changes as it runs (hw/adc/ti-k3-adc.c): kept apart
 * so a look-ahead can run on a copy to find when the interrupt or a DMA
 * request will next rise.
 */
/* FIFO @fifo's read pointer (its RAM's read row) has moved */
typedef void TIK3AdcRowFn(void *opaque, unsigned fifo);

typedef struct TIK3AdcSim {
    uint32_t irq_raw;
    uint32_t stepenable;
    uint32_t count[2];          /* FIFO word counts */
    bool ovf[2];                /* FIFO overflowed: words dropped */
    bool running;               /* a walk of the steps is in progress */
    bool hw_walk;               /* ... and it is the HW-enabled steps' one */
    bool hw_pending;            /* a HW event waits for its walk */
    bool walk_ran;              /* a step ran since the last ENDOFSEQUENCE */
    bool walk_changed;          /* the SW walk changed state (steady test) */
    bool steady;                /* the last walk changed nothing */
    bool stopping;              /* MODULE_ENABLE cleared during a step */
    int32_t step;               /* step being executed, -1 none */
    int32_t pos;                /* the walk's last step started, -1 none */
    int32_t resume;             /* preempted SW walk: last step done */
    uint32_t walk_mask;         /* STEPENABLE latched at the walk's start */
    uint32_t hw_mask;           /* ... at the HW walk's start */
    int64_t step_start;         /* ns, QEMU_CLOCK_VIRTUAL */
    int64_t walk_start;
    uint32_t samples;           /* acquisitions taken in this step */
    uint32_t acc;               /* their sum */
} TIK3AdcSim;

struct TIK3AdcState {
    SysBusDevice parent_obj;

    MemoryRegion mmio;
    qemu_irq irq;
    /* "dma-req" 0 / 1: FIFO0 / FIFO1 DMA request, a level (see the .c) */
    qemu_irq dma_req[2];
    bool dma_req_level[2];
    QEMUTimer *timer;
    /* the lookahead after DMA-window reads, once per burst (see the .c) */
    QEMUBH *rearm_bh;

    uint32_t irq_enable;
    uint32_t dma_enable;
    uint32_t control;
    uint32_t range;
    uint32_t clkdiv;
    uint32_t misc;
    uint32_t idleconfig;
    uint32_t chargeconfig;
    uint32_t chargedelay;
    uint32_t irqwakeup;
    uint32_t stepconfig[TI_K3_ADC_STEPS];
    uint32_t stepdelay[TI_K3_ADC_STEPS];
    TIK3AdcFifo fifo[2];
    TIK3AdcSim sim;

    /* "trigger" GPIO inputs: their levels; TRIG_SEL from the CTRL_MMR */
    uint32_t trig_levels;
    uint32_t trig_sel;
    uint32_t trig_sel_reset;
    uint32_t trig_wired;    /* bit n: "trigger" input n has a source */

    /* "adc-ch<n>": the input's value in raw 12-bit counts, any time. */
    uint32_t ch[TI_K3_ADC_CHANNELS];
    /* "vref-mv": REFP - REFN, the full scale of "ain<n>-mv" (1800) */
    uint32_t vref_mv;
    /* "smpl-clk-hz": SMPL_CLK (MCU_ADC_CLK), TI's dtb sets 60 MHz */
    uint32_t smpl_clk_hz;
    /* unused since vmstate version 4 (was: MODULE_ENABLE seen) */
    bool init_done;
    /* MEM_INIT_DONE: when the FIFO RAMs' zeroing after reset ends (ns) */
    int64_t init_end;
    /*
     * GPI mode (CTRL_MMR MCU_ADCn_CTRL GPI_MODE_EN, the AFE's en_dig_test):
     * the eight pins as digital inputs, the named GPIO outputs "gpi" 0-7.
     */
    bool gpi_mode;
    uint8_t gpi_levels;
    qemu_irq gpi[TI_K3_ADC_CHANNELS];
    /* LOG_UNIMP once per device; not device state, not migrated */
    bool logged_trig;
    /* told when a FIFO's read pointer moves (SoC wiring, not migrated) */
    TIK3AdcRowFn *row_fn;
    void *row_opaque;
};

/*
 * The MCU_CTRL_MMR0 MCU_ADCn_CTRL TRIG_SEL field (4:0) for this ADC, as
 * the SoC sees it written: selects which "trigger" input is the HW event.
 */
void ti_k3_adc_set_trig_sel(TIK3AdcState *s, uint32_t sel);
/* The same register's GPI_MODE_EN bit (16) for this ADC. */
void ti_k3_adc_set_gpi_mode(TIK3AdcState *s, bool on);
/*
 * Board side: input @ch (AIN0-7) is now @uv microvolts on the pin; it
 * converts as "ain<n>-mv" does (round to the code, clamped to 4095).
 */
void ti_k3_adc_set_input_uv(TIK3AdcState *s, unsigned ch, uint64_t uv);
/*
 * ECC side (TRM 12.1.1.3.4.1): the row FIFO @fifo's RAM reads now (its
 * read pointer, one 16-bit word a row), and @fn, told when it moves.
 */
uint32_t ti_k3_adc_fifo_row(TIK3AdcState *s, unsigned fifo);
void ti_k3_adc_set_row_fn(TIK3AdcState *s, TIK3AdcRowFn *fn, void *opaque);

#endif /* HW_ADC_TI_K3_ADC_H */
