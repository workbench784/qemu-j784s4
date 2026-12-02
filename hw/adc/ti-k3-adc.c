/*
 * TI K3 ADC (ADC12, the J784S4's MCU_ADC0/1)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The 12-bit ADC of the J784S4's MCU domain (TRM SPRUJ52E §12.1.1; its
 * register sheet "MCU_ADC0" in the register spreadsheet 2025-08-08,
 * sheet 004): 8 single-ended or differential inputs, a 16-step
 * sequencer and two 256-word FIFOs. TI's dtb names it "ti,am3359-tscadc"
 * with an "ti,am3359-adc" child, so TI's Linux runs it with the AM335x
 * drivers (drivers/mfd/ti_am335x_tscadc.c, drivers/iio/adc/
 * ti_am335x_adc.c, 11.02.18, read as references only), whose register
 * layout this is.
 *
 * Registers: REVISION (0x69C03900), CONTROL (reset 0x10, PD), SEQUENCER_
 * STAT, RANGE, MISC (AFE_SPARE_IN stored, AFE_SPARE_OUT 0: no spare AFE
 * signals), STEPENABLE, STEPCONFIG/STEPDELAY 0-15 (config reset 0x40000),
 * FIFO0/1 word count, threshold and DMA request level, the FIFO data
 * windows at 0x100 and 0x200 and the same FIFOs' DMA read windows
 * FIFO_DMA_DATA0/1 at 0x8100 and 0x8200 (the sheet's region fifo_dma; TRM
 * Table 10-213's PDMA FIFO addresses), IRQ_STATUS_RAW (W1 sets),
 * IRQ_STATUS (W1 clears), IRQ_ENABLE_SET/CLR, IRQ_EOI, DMAENABLE_SET/CLR.
 * The AM335x registers TI's Linux writes that the J784S4 sheet doesn't
 * list (CLKDIV 0x4c, IRQWAKEUP 0x34, IDLECONFIG 0x58, CHARGECONFIG 0x5c,
 * CHARGEDELAY 0x60) are stored as written and change nothing.
 *
 * The sequencer (TRM §12.1.1.3.1, Figure 12-2), in simulated time on
 * QEMU_CLOCK_VIRTUAL with SMPL_CLK = the "smpl-clk-hz" property (60 MHz,
 * the rate TI's dtb assigns; a property, not taken from the clock tree):
 *  - With CONTROL.MODULE_ENABLE set it leaves Idle when a step is enabled
 *    and walks the steps from the lowest up, executing the enabled ones
 *    and skipping the rest; then ENDOFSEQUENCE, and Idle again or, with a
 *    software continuous step still enabled, straight into the next walk.
 *    STEPENABLE is latched at the start of each walk (new settings take
 *    effect only once END_OF_SEQUENCE has passed, per the STEPENABLE
 *    sheet); a one-shot step's enable bit clears after its
 *    conversion, a continuous one's stays (§12.1.1.3.1.2.1).
 *  - Step timing: OPENDELAY cycles, then per sample SAMPLEDELAY + 2
 *    acquisition and 13 conversion cycles (§12.1.1.3.2: "can sample an
 *    analog input every 15 SMPL_CLK periods"), AVERAGING 1/2/4/8/16
 *    samples with the open delay only before the first (§12.1.1.3.1.2.3;
 *    codes 5-7, which the sheet doesn't give, average 16: my reading).
 *    The step's config and delay are latched when it starts. The value
 *    stored is the integer mean of the samples, each taken at the end of
 *    its acquisition from the input as it was then.
 *  - Inputs: SEL_INP_SWC 0-7 AIN0-7, 8 REFN (0); single-ended reads INP;
 *    DIFF_CNTRL reads (INP - INM + 4096) / 2, clamped to 0-4095 (0 is
 *    -REFP, 2048 zero, 4095 +REFP: §12.1.1.3.2); CONTROL.HI_MID_EN gives
 *    REFP (4095) with HI_MID_SEL, else VMID (2048, "approximate half
 *    scale", §12.1.1.3.5) whatever the step selects.
 *  - HW-enabled steps (MODE 1x) run on a HW event: a rising edge of the
 *    "trigger" input TRIG_SEL selects (the CTRL_MMR MCU_ADCn_CTRL field,
 *    told by the SoC through ti_k3_adc_set_trig_sel()), taken when
 *    CONTROL.HW_MAP ("1 = hw events enabled") is set and no HW walk is
 *    pending or running ("a new hardware event must be generated after
 *    the previously triggered sequence has completed"). One event runs
 *    one walk of the enabled HW steps, also for continuous ones; from
 *    Idle at once, inside a software walk after the current step when
 *    CONTROL.HW_PREEMPT is set (the walk resumes after the HW steps),
 *    else when the software walk ends. ENDOFSEQUENCE comes at the end of
 *    every walk that executed a step (my reading of Figure 12-2, where
 *    the HW walk falls into the software one). The high time of more
 *    than two SYS_CLK cycles the TRM asks of EXT_TRIGGER is not
 *    checked: a rising edge is an event.
 *  - CONTROL.PD (AFE powered down): a step executed then gets no end of
 *    conversion: AFE_EOC_MISSING, no word stored (my reading of the
 *    interrupt's text "eoc from the analog front end missing at expected
 *    time after soc"). The 4 us power-up wait is not checked.
 *  - Clearing MODULE_ENABLE stops "after the current conversion"; then
 *    the FIFOs are emptied ("the FIFO pointers are reset",
 *    §12.1.1.3.3.1).
 *  - FIFOs: THRESHOLD interrupt when a store brings the count to
 *    THRESHOLD + 1 or more ("level minus 1"); a store into a full FIFO
 *    sets OVFL and the FIFO takes no more words until the ADC is disabled
 *    ("does not recover from overrun ... automatically", §12.1.1.3.1.4;
 *    my reading of what does not recover); a read of an empty FIFO sets
 *    UNFL and reads 0. OUTOFRANGE for a RANGECHECK step outside RANGE.
 *  - SEQUENCER_STAT: 0x20 (the sheet's reset: FSM_BUSY, STEP_IDLE 0,
 *    MEM_INIT_DONE 0) while the ECC aggregator zeroes the FIFO RAMs after
 *    reset (§12.1.1.3.4: the aggregator clears the whole memory once
 *    reset is released, with ADC_SEQUENCER_STAT[6] MEM_INIT_DONE reading
 *    0 until it finishes and 1 from then on), here
 *    ADC_MEM_INIT_CYCLES SMPL_CLK cycles from the reset; then
 *    MEM_INIT_DONE with STEP_IDLE 0x10 when idle, or FSM_BUSY and the
 *    step number while a step runs, GPADC_BUSY from the end of its open
 *    delay. A MODULE_ENABLE written earlier takes effect when the init
 *    ends (sheet CONTROL[0]: "Enabling the controller will be held off
 *    until mem_init_done = 1").
 *    HW-VERIFY(adc): MEM_INIT_DONE rises 512 SMPL_CLK cycles (8.5 us at 60 MHz: one cycle per word of the two 256-word FIFO RAMs) after the reset is released; TI: TRM 12.1.1.3.4 says the bit is 0 while the RAMs are zeroed and 1 after, no duration or clock given; check: after a warm reset poll 0x40200044 from the first instruction on: bit 6 is 1 by the time software can read it if the init is this short
 *  - GPI mode (TRM §5.5.1.3: MCU_CTRL_MMR0 MCU_ADCn_CTRL GPI_MODE_EN, "tied
 *    to the en_dig_test input", sheet 76): the eight pins as digital
 *    inputs, the named GPIO outputs "gpi" 0-7: high while the mode is on
 *    and the pin is at or above mid scale (code 2048 of 4095, 0.9 V on
 *    the 1.8 V pin), low with the mode off. The sequencer is unchanged by
 *    the mode (TI: "either as 8 analog inputs, or 8 digital inputs", not
 *    switched while the ADC is enabled).
 *    HW-VERIFY(adc): in GPI mode a pin reads 1 from half the reference up, and a conversion run meanwhile still gives the pin's analogue code; TI: TRM 5.5.1.3 gives "1.8V logic levels" and that the mode is not switched dynamically, no threshold and nothing on conversions in GPI mode; check: set bit 16 of 0x40F040B0, put 0 V / 1.8 V on MCU_ADC0_AIN0 and read the pin's GPI, then run a one-shot step on it and read 0x40200100
 *  - DMA requests: see ti_k3_adc_update_dma().
 * The simulation is lazy: the state is brought up to the current time on
 * every register access, input change and HW event, and a timer is armed
 * only for the next time the interrupt line or a DMA request will rise
 * (found by running the sequencer ahead on a copy).
 *
 * "adc-ch0".."adc-ch7": the inputs in raw 12-bit counts (0-4095; Linux's
 * scale is 1800 mV / 4096), settable at any time (qom-set, -global); a
 * choice: counts, not millivolts, so a test sees exactly the value it set.
 * "ain0-mv".."ain7-mv": the same inputs as a voltage on the pin, for a
 * board: code = round(mV * 4096 / "vref-mv"), at most 4095 (TRM SPRUJ52E
 * 12.1.1.3.2: 0 to 2^12 - 1 from REFN to REFP; TDA4VP-Q1 datasheet
 * SPRSP79D 6.6.7 "Full-scale Input Range" VSS to VDDA_ADC0/1, and its
 * pin table 5 gives MCU_ADCn_REFP/REFN on the 1.8 V VDDA_ADCn rail, so
 * "vref-mv" defaults to 1800, Linux's scale). Reading one gives the
 * code back in mV (round(code * vref / 4096)), whichever property set
 * it; at 0.44 mV a code, a value set in mV reads back as set. Setting
 * either kind of property is live: the sequencer is brought up to now
 * first, so a sample taken before the change keeps the old value.
 *    HW-VERIFY(adc): the code is the input rounded to the nearest LSB of VREF/4096 (first transition at 0.5 LSB), clamped to 4095 at and above 4095.5 LSB; TI: TRM 12.1.1.3.2 gives only the 0 to 4095 span from REFN to REFP, SPRSP79D 6.6.7 gives offset and gain errors of +-2 LSB, no transfer function; check: put 0.900 V from a calibrated source on MCU_ADC0_AIN0 and read in_voltage0_raw: 2048 (+-2), and 0.22 mV: 0 or 1
 * ti_k3_adc_set_input_uv() is the same in microvolts for board-side
 * models (hw/adc/ti-k3-adc-ntc.c, an NTC thermistor divider).
 *
 * ECC (TRM 12.1.1.3.4.1): the FIFO RAMs' read enable is tied on, so each
 * reads the row of its read pointer all the time; the SoC gives the ADCSS
 * ECC aggregator that row (ti_k3_adc_fifo_row()) and tells it of each move
 * (ti_k3_adc_set_row_fn()), so ECC_ROW injections hit when the read
 * pointer is at the row (hw/misc/ti-k3-safety.c ecc_wrap_row_read()).
 *
 * Not modelled: the ADCSS ECC aggregator's RAM contents (the aggregator's
 * registers are hw/misc/ti-k3-safety.c), MISC's spare AFE signals, the
 * analogue side (BIAS_SEL, settling: the input value is taken as it is),
 * wakeup (IRQWAKEUP stored). A trigger source the SoC does not connect
 * ("trig-wired": on J784S4 the reserved TRIG_SEL values) stays low;
 * selecting one logs once.
 */

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qapi/qapi-builtin-type-infos.h"
#include "qapi/visitor.h"
#include "qemu/log.h"
#include "qemu/main-loop.h"
#include "qemu/module.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "hw/adc/ti-k3-adc.h"
#include "migration/vmstate.h"
#include "trace.h"

#define REG_REVISION        0x000
#define REG_IRQ_EOI         0x020
#define REG_IRQ_STATUS_RAW  0x024
#define REG_IRQ_STATUS      0x028
#define REG_IRQ_ENABLE_SET  0x02c
#define REG_IRQ_ENABLE_CLR  0x030
#define REG_IRQWAKEUP       0x034
#define REG_DMAENABLE_SET   0x038
#define REG_DMAENABLE_CLR   0x03c
#define REG_CONTROL         0x040
#define REG_SEQUENCER_STAT  0x044
#define REG_RANGE           0x048
#define REG_CLKDIV          0x04c
#define REG_MISC            0x050
#define REG_STEPENABLE      0x054
#define REG_IDLECONFIG      0x058
#define REG_CHARGECONFIG    0x05c
#define REG_CHARGEDELAY     0x060
#define REG_STEPCONFIG0     0x064
#define REG_STEP_LAST       (REG_STEPCONFIG0 + 8 * TI_K3_ADC_STEPS)
#define REG_FIFO0WC         0x0e4
#define REG_FIFO0THRESHOLD  0x0e8
#define REG_FIFO0DMAREQ     0x0ec
#define REG_FIFO1WC         0x0f0
#define REG_FIFO1THRESHOLD  0x0f4
#define REG_FIFO1DMAREQ     0x0f8
#define REG_FIFO0DATA       0x100
#define REG_FIFO1DATA       0x200
#define REG_FIFO_END        0x300
#define REG_FIFO_DMA        0x8000
#define ADC_MMIO_SIZE       0x10000

#define ADC_REVISION        0x69c03900U
#define CONTROL_RESET       0x10U
#define CONTROL_MASK        0xf1bU
#define CONTROL_ENABLE      (1U << 0)
#define CONTROL_STEP_ID_EN  (1U << 1)
#define CONTROL_PD          (1U << 4)
#define CONTROL_HW_MAP      (1U << 8)
#define CONTROL_HW_PREEMPT  (1U << 9)
#define CONTROL_HI_MID_EN   (1U << 10)
#define CONTROL_HI_MID_SEL  (1U << 11)
#define STEPCONFIG_RESET    0x40000U
#define STEPCONFIG_MASK     0x0fffffffU
#define STEPCONFIG_MODE_HW  (1U << 1)
#define STEPCONFIG_MODE_CONT (1U << 0)
#define STEPCONFIG_DIFF     (1U << 25)
#define STEPCONFIG_FIFO1    (1U << 26)
#define STEPCONFIG_RANGECHK (1U << 27)
#define STEPDELAY_MASK      0xff03ffffU
#define STEPENABLE_MASK     0x1fffeU
#define SEQ_STAT_RESET      0x20U
#define SEQ_GPADC_BUSY      (1U << 8)
#define SEQ_MEM_INIT_DONE   (1U << 6)
#define SEQ_FSM_BUSY        (1U << 5)
#define SEQ_STEP_IDLE       0x10U

#define IRQ_EOC_MISSING     (1U << 0)
#define IRQ_EOS             (1U << 1)
#define IRQ_THRS(f)         (1U << (2 + 3 * (f)))
#define IRQ_OVFL(f)         (1U << (3 + 3 * (f)))
#define IRQ_UNFL(f)         (1U << (4 + 3 * (f)))
#define IRQ_OUTOFRANGE      (1U << 8)
#define IRQ_MASK            0x1ffU

#define RESUME_NONE         (-2)
/* the FIFO RAMs' zeroing after reset: one SMPL_CLK per word (a choice) */
#define ADC_MEM_INIT_CYCLES (2 * TI_K3_ADC_FIFO_DEPTH)
/* look-ahead: step ends tried before the timer re-evaluates */
#define LOOKAHEAD_STEPS     256

/*
 * The DMA requests (TRM SPRUJ52E §12.1.1.3.3.2): FIFO f's request is
 * made when DMAENABLE bit f is set and the FIFO holds DMAREQLEVEL + 1
 * words (the sheet: the field holds the FIFOn word count, less one, at
 * which a DMA request is made); when a DMA access ends with words still
 * left in the FIFO, the hardware raises the next request by itself. Here
 * a level, the named GPIO output "dma-req" f, high
 * while the FIFO holds DMAREQLEVEL + 1 words or more and the request is
 * enabled: the PDMA serves it by bursts of DMAREQLEVEL + 1 words (TI's
 * Linux sets the burst to that) for as long as it stays high (my reading
 * of "did not empty": a burst never reads past what the request level
 * promised).
 */
/* HW-VERIFY(vtm): an MCU_ADC FIFO DMA request is a level, high while DMAENABLE bit f is set and FIFOf holds at least DMAREQLEVEL + 1 words, and the PDMA takes DMAREQLEVEL + 1 words per request; TI: TRM 12.1.1.3.3.2: once a DMA access ends with the FIFO not yet empty, another request follows on its own; the appendix names the outputs MCU_ADC0_FIFOn_PULSE_OUT_0 (a pulse) and Table 10-213 lists MCU_ADC1's as level; check: no direct check (the request line is internal); closest: a Linux IIO buffered capture on iio:device0 at the full rate over minutes with IRQ_STATUS_RAW (0x40200024) bits 3 and 6 staying 0 and no stall, and the PDMA's byte counts advancing in steps of DMAREQLEVEL + 1 words */
static bool adc_dma_req(TIK3AdcState *s, const TIK3AdcSim *m, int f)
{
    return (s->dma_enable & (1U << f)) &&
           m->count[f] >= s->fifo[f].dmareq + 1;
}

static void ti_k3_adc_update_dma(TIK3AdcState *s)
{
    for (int f = 0; f < 2; f++) {
        bool req = adc_dma_req(s, &s->sim, f);

        if (req != s->dma_req_level[f]) {
            s->dma_req_level[f] = req;
            qemu_set_irq(s->dma_req[f], req);
        }
    }
}

static void ti_k3_adc_update_irq(TIK3AdcState *s)
{
    qemu_set_irq(s->irq, !!(s->sim.irq_raw & s->irq_enable));
    ti_k3_adc_update_dma(s);
}

/* SMPL_CLK cycles to ns, at least 1 so time always moves on */
static int64_t adc_ns(TIK3AdcState *s, uint64_t cycles)
{
    uint32_t hz = s->smpl_clk_hz ? s->smpl_clk_hz : 60000000;

    return MAX(muldiv64(cycles, NANOSECONDS_PER_SECOND, hz), 1);
}

static uint32_t step_cfg(TIK3AdcState *s, int j)
{
    return s->stepconfig[j];
}

/* HW-VERIFY(vtm): MCU_ADC STEPCONFIG AVERAGING codes 5, 6 and 7 average 16 samples, as code 4 does; TI: sheet MCU_ADC0 STEPCONFIG AVERAGING lists codes 0-4 (1, 2, 4, 8, 16 samples) only; check: MCU_ADC0 (0x40200000) from U-Boot: mw.l 0x40200040 1; mw.l 0x40200064 1c (step 1 one-shot, AVERAGING 7); mw.l 0x40200068 ff000000 (SAMPLEDELAY 255); mw.l 0x40200054 2 and time until END_OF_SEQUENCE (0x40200024 bit 1) sets: 16 x (255 + 15) SMPL_CLK cycles = 72 us at 60 MHz means the model is right */
static unsigned step_avg(uint32_t cfg)
{
    return 1U << MIN(extract32(cfg, 2, 3), 4);
}

/* end of acquisition k of the running step, ns after its start */
static int64_t acq_end(TIK3AdcState *s, const TIK3AdcSim *m, unsigned k)
{
    uint32_t d = s->stepdelay[m->step];
    uint64_t od = extract32(d, 0, 18), sd = extract32(d, 24, 8);

    return m->step_start + adc_ns(s, od + k * (sd + 15) + sd + 2);
}

static int64_t step_end(TIK3AdcState *s, const TIK3AdcSim *m)
{
    uint32_t d = s->stepdelay[m->step];
    uint64_t od = extract32(d, 0, 18), sd = extract32(d, 24, 8);

    return m->step_start +
           adc_ns(s, od + step_avg(step_cfg(s, m->step)) * (sd + 15));
}

static uint32_t adc_input(TIK3AdcState *s, uint32_t cfg)
{
    uint32_t inp = extract32(cfg, 19, 4), inm = extract32(cfg, 15, 4);
    int vp, vm;

    if (s->control & CONTROL_HI_MID_EN) {
        return s->control & CONTROL_HI_MID_SEL ? 0xfff : 0x800;
    }
    vp = inp < TI_K3_ADC_CHANNELS ? s->ch[inp] & 0xfff : 0;
    if (!(cfg & STEPCONFIG_DIFF)) {
        return vp;
    }
    vm = inm < TI_K3_ADC_CHANNELS ? s->ch[inm] & 0xfff : 0;
    return MIN(MAX((vp - vm + 4096) / 2, 0), 0xfff);
}

static void adc_take_samples(TIK3AdcState *s, TIK3AdcSim *m, int64_t t)
{
    uint32_t cfg = step_cfg(s, m->step);
    unsigned n = step_avg(cfg);

    while (m->samples < n && acq_end(s, m, m->samples) <= t) {
        m->acc += adc_input(s, cfg);
        m->samples++;
    }
}

static void adc_raw_set(TIK3AdcSim *m, uint32_t bits)
{
    if (bits & ~m->irq_raw) {
        m->irq_raw |= bits;
        m->walk_changed = true;
    }
}

static void adc_push(TIK3AdcState *s, TIK3AdcSim *m, int f, uint32_t word,
                     bool dry)
{
    TIK3AdcFifo *q = &s->fifo[f];

    /* HW-VERIFY(vtm): after an MCU_ADC FIFO overflow (FIFOnOVFL) the FIFO stores no further samples until the ADC is disabled (MODULE_ENABLE = 0), even when software reads words out and clears the interrupt; TI: TRM 12.1.1.3.1.4 says the ADC "does not recover from overrun ... automatically"; what stops and what restarts it is not said; check: MCU_ADC0 with a continuous step and nothing reading: wait for IRQ_STATUS_RAW (0x40200024) bit 3, read ten words from 0x40200100, write 8 to 0x40200028 and read FIFO0WC (0x402000E4) a few times: staying at 246 means the model is right, climbing back to 256 means the FIFO recovers by itself */
    if (m->ovf[f]) {
        return;
    }
    if (m->count[f] == TI_K3_ADC_FIFO_DEPTH) {
        m->ovf[f] = true;
        m->walk_changed = true;
        adc_raw_set(m, IRQ_OVFL(f));
        return;
    }
    if (!dry) {
        q->data[(q->head + m->count[f]) % TI_K3_ADC_FIFO_DEPTH] = word;
    }
    m->count[f]++;
    m->walk_changed = true;
    if (m->count[f] >= q->threshold + 1) {
        adc_raw_set(m, IRQ_THRS(f));
    }
}

/*
 * FIFO @f's read pointer moved: the FIFO RAM, whose read enable is tied
 * on (TRM 12.1.1.3.4.1), now reads another row (ECC_ROW injection)
 */
static void adc_row_moved(TIK3AdcState *s, int f)
{
    if (s->row_fn) {
        s->row_fn(s->row_opaque, f);
    }
}

static void adc_fifo_reset(TIK3AdcState *s, TIK3AdcSim *m, bool dry)
{
    for (int f = 0; f < 2; f++) {
        m->count[f] = 0;
        m->ovf[f] = false;
        if (!dry && s->fifo[f].head) {
            s->fifo[f].head = 0;
            adc_row_moved(s, f);
        }
    }
}

static void adc_start_step(TIK3AdcSim *m, int j, int64_t t)
{
    m->step = j;
    m->pos = j;
    m->step_start = t;
    m->samples = 0;
    m->acc = 0;
}

/* The running step's end: its word to the FIFO (TRM §12.1.1.3.2). */
static void adc_complete_step(TIK3AdcState *s, TIK3AdcSim *m, bool dry)
{
    int j = m->step;
    uint32_t cfg = step_cfg(s, j);
    unsigned n = step_avg(cfg);
    int f = !!(cfg & STEPCONFIG_FIFO1);

    adc_take_samples(s, m, step_end(s, m));
    if (s->control & CONTROL_PD) {
        adc_raw_set(m, IRQ_EOC_MISSING);
    } else {
        uint32_t val = m->acc / n;
        uint32_t lo = extract32(s->range, 0, 12);
        uint32_t hi = extract32(s->range, 16, 12);

        if (!dry) {
            trace_ti_k3_adc_sample(j, extract32(cfg, 19, 4), f, val);
        }
        adc_push(s, m, f, val | (s->control & CONTROL_STEP_ID_EN ?
                                 (uint32_t)j << 16 : 0), dry);
        if ((cfg & STEPCONFIG_RANGECHK) && (val > hi || val < lo)) {
            adc_raw_set(m, IRQ_OUTOFRANGE);
        }
    }
    if (!(cfg & STEPCONFIG_MODE_CONT)) {
        m->stepenable &= ~(1U << (j + 1));
        m->walk_changed = true;
    }
    m->walk_ran = true;
    m->step = -1;
}

/* the next step after @from in @mask whose MODE is HW (@hw) or SW */
static int adc_next(TIK3AdcState *s, uint32_t mask, int from, bool hw)
{
    for (int j = from + 1; j < TI_K3_ADC_STEPS; j++) {
        if ((mask & (1U << (j + 1))) &&
            !!(step_cfg(s, j) & STEPCONFIG_MODE_HW) == hw) {
            return j;
        }
    }
    return -1;
}

static void adc_go_idle(TIK3AdcSim *m)
{
    m->running = false;
    m->hw_walk = false;
    m->step = -1;
    m->resume = RESUME_NONE;
}

static void adc_start_hw_walk(TIK3AdcSim *m, int resume)
{
    m->hw_pending = false;
    m->hw_walk = true;
    m->hw_mask = m->stepenable;
    m->resume = resume;
    m->pos = -1;
}

/*
 * Between steps at time @t (Figure 12-2): start the next step, or end the
 * walk (ENDOFSEQUENCE) and start the next one or go idle. @now bounds the
 * steady-state skip.
 */
static void adc_schedule(TIK3AdcState *s, TIK3AdcSim *m, int64_t t,
                         int64_t now, bool dry)
{
    for (;;) {
        int j;

        if (m->stopping || !(s->control & CONTROL_ENABLE)) {
            m->stopping = false;
            adc_go_idle(m);
            adc_fifo_reset(s, m, dry);
            return;
        }
        if (m->hw_walk) {
            j = adc_next(s, m->hw_mask, m->pos, true);
            if (j >= 0) {
                adc_start_step(m, j, t);
                return;
            }
            m->hw_walk = false;
            if (m->resume != RESUME_NONE) {
                m->pos = m->resume;
                m->resume = RESUME_NONE;
            } else {
                m->walk_mask = m->stepenable;
                m->pos = -1;
                m->walk_start = t;
                m->walk_changed = true;     /* not a steady walk */
            }
            continue;
        }
        if (m->hw_pending && m->pos >= 0 &&
            (s->control & CONTROL_HW_PREEMPT) &&
            adc_next(s, m->stepenable, -1, true) >= 0) {
            adc_start_hw_walk(m, m->pos);
            continue;
        }
        j = adc_next(s, m->walk_mask, m->pos, false);
        if (j >= 0) {
            adc_start_step(m, j, t);
            return;
        }
        /* the end of the walk */
        if (m->walk_ran) {
            adc_raw_set(m, IRQ_EOS);
            m->walk_ran = false;
        }
        m->steady = !m->walk_changed && t > m->walk_start &&
                    m->walk_mask == m->stepenable && !m->hw_pending;
        if (m->hw_pending) {
            if (adc_next(s, m->stepenable, -1, true) >= 0) {
                adc_start_hw_walk(m, RESUME_NONE);
                continue;
            }
            m->hw_pending = false;
        }
        if (adc_next(s, m->stepenable, -1, false) >= 0) {
            if (m->steady && now > t) {
                /* nothing a walk does shows any more: skip whole walks */
                int64_t len = t - m->walk_start;

                t += (now - t) / len * len;
            }
            m->walk_mask = m->stepenable;
            m->pos = -1;
            m->walk_start = t;
            m->walk_changed = false;
            continue;
        }
        adc_go_idle(m);
        return;
    }
}

/* Leave Idle if there is something to do (from a register write or event) */
static void adc_kick(TIK3AdcState *s, int64_t t)
{
    TIK3AdcSim *m = &s->sim;

    if (m->running || !(s->control & CONTROL_ENABLE)) {
        return;
    }
    /* "held off until mem_init_done = 1" */
    t = MAX(t, s->init_end);
    m->running = true;
    m->hw_walk = false;
    m->resume = RESUME_NONE;
    m->walk_mask = 0;
    m->pos = -1;
    m->walk_ran = false;
    m->walk_start = t;
    m->walk_changed = true;
    adc_schedule(s, m, t, t, false);
}

static void adc_run_to(TIK3AdcState *s, TIK3AdcSim *m, int64_t now, bool dry)
{
    while (m->running && m->step >= 0) {
        int64_t end = step_end(s, m);

        if (end > now) {
            adc_take_samples(s, m, now);
            return;
        }
        adc_complete_step(s, m, dry);
        adc_schedule(s, m, end, now, dry);
    }
}

static void ti_k3_adc_advance(TIK3AdcState *s)
{
    adc_run_to(s, &s->sim, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL), false);
}

/*
 * When the interrupt line or a DMA request will next rise, running the
 * sequencer ahead on a copy; -1: not before the inputs or registers
 * change (idle, or a steady state).
 */
static int64_t adc_next_event(TIK3AdcState *s)
{
    TIK3AdcSim m = s->sim;
    bool irq = m.irq_raw & s->irq_enable;
    bool req[2] = { adc_dma_req(s, &m, 0), adc_dma_req(s, &m, 1) };

    /* a line already high can't rise before software lowers it */
    if ((irq || !s->irq_enable) &&
        (req[0] || !(s->dma_enable & 1)) && (req[1] || !(s->dma_enable & 2))) {
        return -1;
    }
    for (int i = 0; i < LOOKAHEAD_STEPS && m.running && m.step >= 0; i++) {
        int64_t end = step_end(s, &m);

        m.steady = false;
        adc_complete_step(s, &m, true);
        adc_schedule(s, &m, end, end, true);
        if ((!irq && (m.irq_raw & s->irq_enable)) ||
            (!req[0] && adc_dma_req(s, &m, 0)) ||
            (!req[1] && adc_dma_req(s, &m, 1))) {
            return end;
        }
        if (m.steady) {
            return -1;
        }
        if (i == LOOKAHEAD_STEPS - 1) {
            return end;
        }
    }
    return -1;
}

static void ti_k3_adc_rearm(TIK3AdcState *s)
{
    int64_t t = adc_next_event(s);

    if (t < 0) {
        timer_del(s->timer);
    } else {
        timer_mod(s->timer, t);
    }
}

static void ti_k3_adc_sync(TIK3AdcState *s)
{
    ti_k3_adc_update_irq(s);
    ti_k3_adc_rearm(s);
}

/*
 * A DMA-window read (the PDMA's X-Y burst, Y reads in a row) lowers the
 * DMA request at once; the lookahead for the next rise runs once after
 * the burst, from a bottom half, not after each word: a cost choice (at
 * Linux's 16 averages a lookahead can run some 64 steps ahead, too much
 * at 150 k reads/s). The virtual time does not move within the burst.
 */
static void ti_k3_adc_rearm_bh(void *opaque)
{
    TIK3AdcState *s = opaque;

    ti_k3_adc_advance(s);
    ti_k3_adc_sync(s);
}

static void ti_k3_adc_timer(void *opaque)
{
    TIK3AdcState *s = opaque;

    ti_k3_adc_advance(s);
    ti_k3_adc_sync(s);
}

static uint32_t ti_k3_adc_pop(TIK3AdcState *s, int f)
{
    TIK3AdcFifo *q = &s->fifo[f];
    TIK3AdcSim *m = &s->sim;
    uint32_t word;

    if (!m->count[f]) {
        m->irq_raw |= IRQ_UNFL(f);
        return 0;
    }
    word = q->data[q->head];
    q->head = (q->head + 1) % TI_K3_ADC_FIFO_DEPTH;
    m->count[f]--;
    adc_row_moved(s, f);
    return word;
}

/* The selected HW event source (TRIG_SEL) and its edges */
static bool adc_trig(TIK3AdcState *s)
{
    return s->trig_levels & (1U << (s->trig_sel & 31));
}

static void adc_hw_event(TIK3AdcState *s)
{
    TIK3AdcSim *m = &s->sim;

    ti_k3_adc_advance(s);
    if (!(s->control & CONTROL_ENABLE) || !(s->control & CONTROL_HW_MAP) ||
        m->hw_pending || m->hw_walk) {
        return;
    }
    m->hw_pending = true;
    adc_kick(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
}

static void ti_k3_adc_trigger(void *opaque, int n, int level)
{
    TIK3AdcState *s = opaque;
    bool before = adc_trig(s);

    s->trig_levels = deposit32(s->trig_levels, n, 1, !!level);
    if (!before && adc_trig(s)) {
        adc_hw_event(s);
        ti_k3_adc_sync(s);
    }
}

void ti_k3_adc_set_trig_sel(TIK3AdcState *s, uint32_t sel)
{
    bool before = adc_trig(s);

    s->trig_sel = sel & 31;
    if (!(s->trig_wired & BIT(s->trig_sel)) && !s->logged_trig) {
        g_autofree char *path = object_get_canonical_path(OBJECT(s));

        s->logged_trig = true;
        qemu_log_mask(LOG_UNIMP, "%s: TRIG_SEL %u selects a HW event "
                      "source with no input in this SoC (a reserved "
                      "value): it stays low (logged once)\n",
                      path, s->trig_sel);
    }
    if (!before && adc_trig(s)) {
        adc_hw_event(s);
        ti_k3_adc_sync(s);
    }
}

/* The pins as digital inputs ("gpi" 0-7), see the header's "GPI mode" */
static void adc_update_gpi(TIK3AdcState *s)
{
    uint8_t lv = 0;

    for (int i = 0; s->gpi_mode && i < TI_K3_ADC_CHANNELS; i++) {
        lv |= ((s->ch[i] & 0xfff) >= 0x800) << i;
    }
    for (int i = 0; i < TI_K3_ADC_CHANNELS; i++) {
        if ((lv ^ s->gpi_levels) & (1U << i)) {
            s->gpi_levels ^= 1U << i;
            qemu_set_irq(s->gpi[i], (lv >> i) & 1);
        }
    }
}

void ti_k3_adc_set_gpi_mode(TIK3AdcState *s, bool on)
{
    if (on != s->gpi_mode && (s->control & CONTROL_ENABLE)) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-adc: GPI_MODE_EN changed "
                      "while the ADC is enabled (TRM 5.5.1.3: \"cannot be "
                      "switched dynamically\")\n");
    }
    s->gpi_mode = on;
    adc_update_gpi(s);
}

void ti_k3_adc_set_row_fn(TIK3AdcState *s, TIK3AdcRowFn *fn, void *opaque)
{
    s->row_fn = fn;
    s->row_opaque = opaque;
}

uint32_t ti_k3_adc_fifo_row(TIK3AdcState *s, unsigned fifo)
{
    return fifo < 2 ? s->fifo[fifo].head : 0;
}

static uint32_t adc_seq_stat(TIK3AdcState *s)
{
    const TIK3AdcSim *m = &s->sim;
    uint32_t val;

    if (qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) < s->init_end) {
        return SEQ_STAT_RESET;
    }
    val = SEQ_MEM_INIT_DONE;
    if (m->running && m->step >= 0) {
        uint32_t od = extract32(s->stepdelay[m->step], 0, 18);

        val |= SEQ_FSM_BUSY | m->step;
        if (qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) >=
            m->step_start + (od ? adc_ns(s, od) : 0)) {
            val |= SEQ_GPADC_BUSY;
        }
    } else {
        val |= SEQ_STEP_IDLE;
    }
    return val;
}

static uint64_t ti_k3_adc_read(void *opaque, hwaddr off, unsigned size)
{
    TIK3AdcState *s = opaque;
    uint64_t val = 0;

    ti_k3_adc_advance(s);
    if (off >= REG_FIFO_DMA) {
        hwaddr d = off - REG_FIFO_DMA;

        if (d >= REG_FIFO0DATA && d < REG_FIFO_END) {
            /* HW-VERIFY(vtm): a read of MCU_ADC0 FIFO_DMA_DATA0 (0x40208100) or FIFO_DMA_DATA1 (0x40208200) by any master, the CPU included, takes the next word off the same FIFO that FIFO0DATA (0x40200100) or FIFO1DATA (0x40200200) reads, and FIFOnWC drops by one; TI: workbook sheet MCU_ADC0 region fifo_dma lists FIFO_DMA_DATA0/1 and TRM SPRUJ52E Table 10-213 gives them as the PDMA's FIFO addresses; TRM 12.1.1.3.3.2 describes the DMA requests but not that this window and the CPU's window share one FIFO; check: Linux with the ADC idle (no IIO buffer running) or U-Boot: let the ADC put a few samples into FIFO0 (enable one software one-shot step in STEPENABLE 0x40200054 with the module enabled), read FIFO0WC with devmem2 0x402000e4 w, read devmem2 0x40208100 w once, read FIFO0WC again: the model is right if the count dropped by one and the value is the sample FIFO0DATA would have given next */
            val = ti_k3_adc_pop(s, d >= REG_FIFO1DATA);
            trace_ti_k3_adc_read(off, val);
            ti_k3_adc_update_irq(s);
            qemu_bh_schedule(s->rearm_bh);
            return val;
        } else {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-adc: read of reserved "
                          "fifo_dma offset 0x%04" HWADDR_PRIx "\n", off);
        }
    } else if (off >= REG_STEPCONFIG0 && off < REG_STEP_LAST) {
        int j = (off - REG_STEPCONFIG0) / 8;

        val = (off - REG_STEPCONFIG0) % 8 ? s->stepdelay[j] :
              s->stepconfig[j];
    } else if (off >= REG_FIFO0DATA && off < REG_FIFO_END) {
        val = ti_k3_adc_pop(s, off >= REG_FIFO1DATA);
    } else {
        switch (off) {
        case REG_REVISION:
            val = ADC_REVISION;
            break;
        case REG_IRQ_STATUS_RAW:
            val = s->sim.irq_raw;
            break;
        case REG_IRQ_STATUS:
            val = s->sim.irq_raw & s->irq_enable;
            break;
        case REG_IRQ_ENABLE_SET:
        case REG_IRQ_ENABLE_CLR:
            val = s->irq_enable;
            break;
        case REG_IRQWAKEUP:
            val = s->irqwakeup;
            break;
        case REG_DMAENABLE_SET:
        case REG_DMAENABLE_CLR:
            val = s->dma_enable;
            break;
        case REG_CONTROL:
            val = s->control;
            break;
        case REG_SEQUENCER_STAT:
            val = adc_seq_stat(s);
            break;
        case REG_RANGE:
            val = s->range;
            break;
        /* HW-VERIFY(vtm): the AM335x registers that TI's Linux driver writes but the J784S4 sheet does not list (CLKDIV 4Ch, IRQWAKEUP 34h, IDLECONFIG 58h, CHARGECONFIG 5Ch, CHARGEDELAY 60h) exist on MCU_ADC0/1 as read/write storage without function; TI: sheet MCU_ADC0 does not list these offsets; the layout is that of Linux ti_am335x_tscadc.h; check: from U-Boot with the ADC clocked: mw.l 0x4020004c 7; mw.l 0x40200058 00a5a5a5; md.l 0x4020004c 1; md.l 0x40200058 1 (likewise 0x40200034, 0x4020005C, 0x40200060): reading the values back means the model is right, 0 means the offsets are reserved */
        case REG_CLKDIV:
            val = s->clkdiv;
            break;
        case REG_MISC:
            /* HW-VERIFY(adc): AFE_SPARE_OUT [11:8] reads 0 whatever AFE_SPARE_IN holds (the spare AFE outputs are not looped from the inputs); TI: sheet MCU_ADC0 ADC12_MISC gives reset 0h and says only spare inputs to / outputs from the AFE; check: from U-Boot with MCU_ADC0 clocked: mw.l 0x40200050 f; md.l 0x40200050 1: the model is right if it reads 0000000f */
            val = s->misc;
            break;
        case REG_STEPENABLE:
            val = s->sim.stepenable;
            break;
        case REG_IDLECONFIG:
            val = s->idleconfig;
            break;
        case REG_CHARGECONFIG:
            val = s->chargeconfig;
            break;
        case REG_CHARGEDELAY:
            val = s->chargedelay;
            break;
        case REG_FIFO0WC:
        case REG_FIFO1WC:
            val = s->sim.count[off == REG_FIFO1WC];
            break;
        case REG_FIFO0THRESHOLD:
        case REG_FIFO1THRESHOLD:
            val = s->fifo[off == REG_FIFO1THRESHOLD].threshold;
            break;
        case REG_FIFO0DMAREQ:
        case REG_FIFO1DMAREQ:
            val = s->fifo[off == REG_FIFO1DMAREQ].dmareq;
            break;
        case REG_IRQ_EOI:
            break;
        default:
            qemu_log_mask(LOG_UNIMP, "ti-k3-adc: read of unmodelled offset "
                          "0x%03" HWADDR_PRIx "\n", off);
            break;
        }
    }
    trace_ti_k3_adc_read(off, val);
    ti_k3_adc_sync(s);
    return val;
}

static void ti_k3_adc_write(void *opaque, hwaddr off, uint64_t val,
                            unsigned size)
{
    TIK3AdcState *s = opaque;
    TIK3AdcSim *m = &s->sim;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    trace_ti_k3_adc_write(off, val);
    ti_k3_adc_advance(s);
    if (off >= REG_FIFO_DMA) {
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-adc: write to read-only "
                      "fifo_dma offset 0x%04" HWADDR_PRIx "\n", off);
        return;
    }
    if (off >= REG_STEPCONFIG0 && off < REG_STEP_LAST) {
        int j = (off - REG_STEPCONFIG0) / 8;

        if (m->step == j) {
            qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-adc: STEPCONTROL_%s_%d "
                          "written while step %d runs\n",
                          (off - REG_STEPCONFIG0) % 8 ? "DELAY" : "CONFIG",
                          j, j);
        }
        if ((off - REG_STEPCONFIG0) % 8) {
            s->stepdelay[j] = val & STEPDELAY_MASK;
        } else {
            s->stepconfig[j] = val & STEPCONFIG_MASK;
        }
        ti_k3_adc_sync(s);
        return;
    }
    switch (off) {
    case REG_IRQ_EOI:
        break;
    case REG_IRQ_STATUS_RAW:
        m->irq_raw |= val & IRQ_MASK;
        break;
    case REG_IRQ_STATUS:
        m->irq_raw &= ~(val & IRQ_MASK);
        break;
    case REG_IRQ_ENABLE_SET:
        s->irq_enable |= val & IRQ_MASK;
        break;
    case REG_IRQ_ENABLE_CLR:
        s->irq_enable &= ~(val & IRQ_MASK);
        break;
    case REG_IRQWAKEUP:
        s->irqwakeup = val;
        break;
    case REG_DMAENABLE_SET:
        s->dma_enable |= val & 3;
        break;
    case REG_DMAENABLE_CLR:
        s->dma_enable &= ~(val & 3);
        break;
    case REG_CONTROL: {
        bool was = s->control & CONTROL_ENABLE;

        s->control = val & CONTROL_MASK;
        if (s->control & CONTROL_ENABLE) {
            m->stopping = false;
            if (!was) {
                adc_kick(s, now);
            }
        } else if (was) {
            /* the module stops once the conversion under way ends */

            if (m->running && m->step >= 0) {
                m->stopping = true;
            } else {
                adc_go_idle(m);
                adc_fifo_reset(s, m, false);
            }
        }
        break;
    }
    case REG_RANGE:
        s->range = val & 0x0fff0fff;
        break;
    case REG_CLKDIV:
        s->clkdiv = val & 0xffff;
        break;
    case REG_MISC:
        s->misc = val & 0xf;
        break;
    case REG_STEPENABLE:
        m->stepenable = val & STEPENABLE_MASK;
        adc_kick(s, now);
        break;
    case REG_IDLECONFIG:
        s->idleconfig = val;
        break;
    case REG_CHARGECONFIG:
        s->chargeconfig = val;
        break;
    case REG_CHARGEDELAY:
        s->chargedelay = val;
        break;
    case REG_FIFO0THRESHOLD:
    case REG_FIFO1THRESHOLD:
        s->fifo[off == REG_FIFO1THRESHOLD].threshold = val & 0xff;
        break;
    case REG_FIFO0DMAREQ:
    case REG_FIFO1DMAREQ:
        s->fifo[off == REG_FIFO1DMAREQ].dmareq = val & 0xff;
        break;
    case REG_REVISION:
    case REG_SEQUENCER_STAT:
    case REG_FIFO0WC:
    case REG_FIFO1WC:
        qemu_log_mask(LOG_GUEST_ERROR, "ti-k3-adc: write to read-only "
                      "offset 0x%03" HWADDR_PRIx "\n", off);
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "ti-k3-adc: write of unmodelled offset "
                      "0x%03" HWADDR_PRIx "\n", off);
        break;
    }
    ti_k3_adc_sync(s);
}

static const MemoryRegionOps ti_k3_adc_ops = {
    .read = ti_k3_adc_read,
    .write = ti_k3_adc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

static void ti_k3_adc_reset_hold(Object *obj, ResetType type)
{
    TIK3AdcState *s = TI_K3_ADC(obj);

    timer_del(s->timer);
    s->irq_enable = s->dma_enable = 0;
    s->control = CONTROL_RESET;
    s->init_done = false;
    s->init_end = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  adc_ns(s, ADC_MEM_INIT_CYCLES);
    s->gpi_mode = false;
    s->range = s->clkdiv = s->misc = 0;
    s->idleconfig = s->chargeconfig = s->chargedelay = s->irqwakeup = 0;
    for (int j = 0; j < TI_K3_ADC_STEPS; j++) {
        s->stepconfig[j] = STEPCONFIG_RESET;
        s->stepdelay[j] = 0;
    }
    memset(s->fifo, 0, sizeof(s->fifo));
    memset(&s->sim, 0, sizeof(s->sim));
    s->sim.step = -1;
    s->sim.pos = -1;
    s->sim.resume = RESUME_NONE;
    /*
     * MCU_CTRL_MMR0's MCU_ADCn_CTRL TRIG_SEL resets with the MCU domain to
     * the ADC's own EXT_TRIGGER pin (sheet 76: MCU_ADC0_CTRL 0h,
     * MCU_ADC1_CTRL 1h; TRM §5.5.1.3), the SoC's "trig-sel-reset".
     */
    s->trig_sel = s->trig_sel_reset & 31;
}

static void ti_k3_adc_reset_exit(Object *obj, ResetType type)
{
    ti_k3_adc_update_irq(TI_K3_ADC(obj));
    adc_update_gpi(TI_K3_ADC(obj));
}

/* An input changes: bring the sequencer up to now first (see the header) */
static void adc_set_code(TIK3AdcState *s, unsigned n, uint32_t code)
{
    if (s->timer) {
        ti_k3_adc_advance(s);
    }
    s->ch[n] = code;
    if (s->timer) {
        ti_k3_adc_sync(s);
        adc_update_gpi(s);
    }
}

/* µV on the pin to the 12-bit code (see the header's "ain0-mv") */
static uint32_t adc_uv_to_code(TIK3AdcState *s, uint64_t uv)
{
    uint64_t vref_uv = (uint64_t)s->vref_mv * 1000;
    uint64_t code;

    if (uv >= vref_uv) {
        return 0xfff;
    }
    code = (uv * 4096 + vref_uv / 2) / vref_uv;
    return MIN(code, 0xfff);
}

void ti_k3_adc_set_input_uv(TIK3AdcState *s, unsigned ch, uint64_t uv)
{
    assert(ch < TI_K3_ADC_CHANNELS);
    adc_set_code(s, ch, adc_uv_to_code(s, uv));
}

/* "ain<n>-mv": the input as mV on the pin; opaque is the channel */
static void adc_ain_get(Object *obj, Visitor *v, const char *name,
                        void *opaque, Error **errp)
{
    TIK3AdcState *s = TI_K3_ADC(obj);
    unsigned n = GPOINTER_TO_UINT(opaque);
    uint32_t mv = ((uint64_t)(s->ch[n] & 0xfff) * s->vref_mv + 2048) / 4096;

    visit_type_uint32(v, name, &mv, errp);
}

static void adc_ain_set(Object *obj, Visitor *v, const char *name,
                        void *opaque, Error **errp)
{
    TIK3AdcState *s = TI_K3_ADC(obj);
    uint32_t mv;

    if (!visit_type_uint32(v, name, &mv, errp)) {
        return;
    }
    if (!s->vref_mv) {
        error_setg(errp, "%s: vref-mv is 0", name);
        return;
    }
    ti_k3_adc_set_input_uv(s, GPOINTER_TO_UINT(opaque), (uint64_t)mv * 1000);
}

/* "adc-ch<n>": the input as a raw code */
static void adc_ch_get(Object *obj, Visitor *v, const char *name,
                       void *opaque, Error **errp)
{
    uint32_t *p = opaque;

    visit_type_uint32(v, name, p, errp);
}

static void adc_ch_set(Object *obj, Visitor *v, const char *name,
                       void *opaque, Error **errp)
{
    TIK3AdcState *s = TI_K3_ADC(obj);
    uint32_t *p = opaque;
    uint32_t val;

    if (!visit_type_uint32(v, name, &val, errp)) {
        return;
    }
    adc_set_code(s, p - s->ch, val);
}

static void ti_k3_adc_init(Object *obj)
{
    TIK3AdcState *s = TI_K3_ADC(obj);

    memory_region_init_io(&s->mmio, obj, &ti_k3_adc_ops, s, "ti-k3-adc",
                          ADC_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(obj), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(obj), &s->irq);
    qdev_init_gpio_out_named(DEVICE(obj), s->dma_req, "dma-req", 2);
    qdev_init_gpio_in_named(DEVICE(obj), ti_k3_adc_trigger, "trigger",
                            TI_K3_ADC_TRIG_SOURCES);
    qdev_init_gpio_out_named(DEVICE(obj), s->gpi, "gpi", TI_K3_ADC_CHANNELS);
    for (int i = 0; i < TI_K3_ADC_CHANNELS; i++) {
        g_autofree char *name = g_strdup_printf("adc-ch%d", i);

        object_property_add(obj, name, "uint32", &uint32_type_info,
                            adc_ch_get, adc_ch_set,
                            NULL, &s->ch[i]);
    }
    for (int i = 0; i < TI_K3_ADC_CHANNELS; i++) {
        g_autofree char *name = g_strdup_printf("ain%d-mv", i);

        object_property_add(obj, name, "uint32", &uint32_type_info,
                            adc_ain_get, adc_ain_set,
                            NULL, GUINT_TO_POINTER(i));
    }
}

static void ti_k3_adc_realize(DeviceState *dev, Error **errp)
{
    TIK3AdcState *s = TI_K3_ADC(dev);

    if (!s->vref_mv) {
        error_setg(errp, "vref-mv must not be 0");
        return;
    }
    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, ti_k3_adc_timer, s);
    s->rearm_bh = qemu_bh_new_guarded(ti_k3_adc_rearm_bh, s,
                                      &dev->mem_reentrancy_guard);
}

static void ti_k3_adc_unrealize(DeviceState *dev)
{
    TIK3AdcState *s = TI_K3_ADC(dev);

    timer_free(s->timer);
    qemu_bh_delete(s->rearm_bh);
    s->timer = NULL;
}

static int ti_k3_adc_post_load(void *opaque, int version_id)
{
    TIK3AdcState *s = opaque;
    TIK3AdcSim *m = &s->sim;

    for (int f = 0; f < 2; f++) {
        if (s->fifo[f].head >= TI_K3_ADC_FIFO_DEPTH ||
            m->count[f] > TI_K3_ADC_FIFO_DEPTH) {
            return -EINVAL;
        }
    }
    if (m->step < -1 || m->step >= TI_K3_ADC_STEPS ||
        m->pos < -1 || m->pos >= TI_K3_ADC_STEPS ||
        m->resume < RESUME_NONE || m->resume >= TI_K3_ADC_STEPS) {
        return -EINVAL;
    }
    ti_k3_adc_rearm(s);
    return 0;
}

static const VMStateDescription vmstate_ti_k3_adc_fifo = {
    .name = "ti-k3-adc/fifo",
    .version_id = 2,
    .minimum_version_id = 2,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32_ARRAY(data, TIK3AdcFifo, TI_K3_ADC_FIFO_DEPTH),
        VMSTATE_UINT32(head, TIK3AdcFifo),
        VMSTATE_UINT32(threshold, TIK3AdcFifo),
        VMSTATE_UINT32(dmareq, TIK3AdcFifo),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_k3_adc_sim = {
    .name = "ti-k3-adc/sim",
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(irq_raw, TIK3AdcSim),
        VMSTATE_UINT32(stepenable, TIK3AdcSim),
        VMSTATE_UINT32_ARRAY(count, TIK3AdcSim, 2),
        VMSTATE_BOOL_ARRAY(ovf, TIK3AdcSim, 2),
        VMSTATE_BOOL(running, TIK3AdcSim),
        VMSTATE_BOOL(hw_walk, TIK3AdcSim),
        VMSTATE_BOOL(hw_pending, TIK3AdcSim),
        VMSTATE_BOOL(walk_ran, TIK3AdcSim),
        VMSTATE_BOOL(walk_changed, TIK3AdcSim),
        VMSTATE_BOOL(steady, TIK3AdcSim),
        VMSTATE_BOOL(stopping, TIK3AdcSim),
        VMSTATE_INT32(step, TIK3AdcSim),
        VMSTATE_INT32(pos, TIK3AdcSim),
        VMSTATE_INT32(resume, TIK3AdcSim),
        VMSTATE_UINT32(walk_mask, TIK3AdcSim),
        VMSTATE_UINT32(hw_mask, TIK3AdcSim),
        VMSTATE_INT64(step_start, TIK3AdcSim),
        VMSTATE_INT64(walk_start, TIK3AdcSim),
        VMSTATE_UINT32(samples, TIK3AdcSim),
        VMSTATE_UINT32(acc, TIK3AdcSim),
        VMSTATE_END_OF_LIST()
    },
};

static const VMStateDescription vmstate_ti_k3_adc = {
    .name = "ti-k3-adc",
    .version_id = 4,
    .minimum_version_id = 3,
    .post_load = ti_k3_adc_post_load,
    .fields = (const VMStateField[]) {
        VMSTATE_UINT32(irq_enable, TIK3AdcState),
        VMSTATE_UINT32(dma_enable, TIK3AdcState),
        VMSTATE_UINT32(control, TIK3AdcState),
        VMSTATE_UINT32(range, TIK3AdcState),
        VMSTATE_UINT32(clkdiv, TIK3AdcState),
        VMSTATE_UINT32(misc, TIK3AdcState),
        VMSTATE_UINT32(idleconfig, TIK3AdcState),
        VMSTATE_UINT32(chargeconfig, TIK3AdcState),
        VMSTATE_UINT32(chargedelay, TIK3AdcState),
        VMSTATE_UINT32(irqwakeup, TIK3AdcState),
        VMSTATE_UINT32_ARRAY(stepconfig, TIK3AdcState, TI_K3_ADC_STEPS),
        VMSTATE_UINT32_ARRAY(stepdelay, TIK3AdcState, TI_K3_ADC_STEPS),
        VMSTATE_STRUCT_ARRAY(fifo, TIK3AdcState, 2, 2,
                             vmstate_ti_k3_adc_fifo, TIK3AdcFifo),
        VMSTATE_STRUCT(sim, TIK3AdcState, 1, vmstate_ti_k3_adc_sim,
                       TIK3AdcSim),
        VMSTATE_UINT32(trig_levels, TIK3AdcState),
        VMSTATE_UINT32(trig_sel, TIK3AdcState),
        VMSTATE_UINT32_ARRAY(ch, TIK3AdcState, TI_K3_ADC_CHANNELS),
        VMSTATE_BOOL(init_done, TIK3AdcState),
        VMSTATE_BOOL_ARRAY(dma_req_level, TIK3AdcState, 2),
        /* version 3: no init time (0: the init is long over), no GPI mode */
        VMSTATE_INT64_V(init_end, TIK3AdcState, 4),
        VMSTATE_BOOL_V(gpi_mode, TIK3AdcState, 4),
        VMSTATE_UINT8_V(gpi_levels, TIK3AdcState, 4),
        VMSTATE_END_OF_LIST()
    },
};

static const Property ti_k3_adc_properties[] = {
    /* HW-VERIFY(vtm): the MCU_ADC sample clock SMPL_CLK is a fixed 60 MHz (15 cycles per sample: 4 MSPS), whatever the clock tree and the CLKDIV register say; TI: TRM 12.1.1.3.2 gives 15 SMPL_CLK periods per sample; the 60 MHz is the rate TI's device tree assigns to the tscadc nodes (assigned-clock-rates), not a TRM statement checked in this pass; check: in Linux read the tscadc functional clock in /sys/kernel/debug/clk/clk_summary (or k3conf dump clock for the MCU_ADC0 device): 60000000; or let a continuous step with no delays fill FIFO0: 256 words in 64 us */
    DEFINE_PROP_UINT32("smpl-clk-hz", TIK3AdcState, smpl_clk_hz, 60000000),
    DEFINE_PROP_UINT32("trig-sel-reset", TIK3AdcState, trig_sel_reset, 0),
    /* the "trigger" inputs the SoC drives (bit n: input n), for the log */
    DEFINE_PROP_UINT32("trig-wired", TIK3AdcState, trig_wired, 0x3),
    /*
     * REFP - REFN in mV, the "ain<n>-mv" full scale (see the header).
     * HW-VERIFY(adc): MCU_ADCn_REFP is tied to VDDA_ADCn = 1.800 V and REFN to VSS on the board; TI: SPRSP79D Table 5 lists REFP/REFN on the 1.8 V VDDA_ADC0/1 rail, 6.6.7 full scale VSS to VDDA_ADC0/1, the reference wiring is the board's; check: on a TDA4VP88 board's schematic, MCU_ADC0_REFP/MCU_ADC1_REFP nets and the VDDA_ADC rail's nominal voltage
     */
    DEFINE_PROP_UINT32("vref-mv", TIK3AdcState, vref_mv, 1800),
};

static void ti_k3_adc_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    ResettableClass *rc = RESETTABLE_CLASS(klass);

    dc->desc = "TI K3 ADC12 (MCU ADC)";
    dc->vmsd = &vmstate_ti_k3_adc;
    dc->realize = ti_k3_adc_realize;
    dc->unrealize = ti_k3_adc_unrealize;
    device_class_set_props(dc, ti_k3_adc_properties);
    rc->phases.hold = ti_k3_adc_reset_hold;
    rc->phases.exit = ti_k3_adc_reset_exit;
}

static const TypeInfo ti_k3_adc_info = {
    .name = TYPE_TI_K3_ADC,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(TIK3AdcState),
    .instance_init = ti_k3_adc_init,
    .class_init = ti_k3_adc_class_init,
};

static void ti_k3_adc_register_types(void)
{
    type_register_static(&ti_k3_adc_info);
}

type_init(ti_k3_adc_register_types)
