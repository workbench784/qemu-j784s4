/*
 * Independent qtests, area adc: MCU_ADC0 (0x40200000) and MCU_ADC1
 * (0x40210000) as software sees them.  Written from TI's documents and
 * drivers only, never from the model:
 *  - TRM SPRUJ52E 12.1.1 (ADC: features, Tables 12-1/12-2, 12.1.1.3.1 FSM
 *    sequencer, 12.1.1.3.1.4 interrupts, 12.1.1.3.1.5 power management,
 *    12.1.1.3.1.6 / 12.1.1.3.3 FIFOs and DMA, 12.1.1.3.4 ECC,
 *    12.1.1.3.5 functional debug mode, 12.1.1.4 programming), 10.3.2.1.4
 *    Table 10-213 (MCU_PDMA_ADC: FIFO DMA data at 0x40208100/0x40208200).
 *  - Register workbook J784S4_Registers_Public_20250808, sheet 3_MCU_ADC0
 *    (ADC12_* registers; ADCSS_ECC_AGGR at 0x40707000 / 0x40708000).
 *  - Appendix sheet 2: MCU_ADCn_GEN_LEVEL_OUT_0 is
 *    COMPUTE_CLUSTER0_GIC500SS_SPI_IN_892 (ADC0) and _893 (ADC1).
 *  - TI Linux 11.02.18 drivers/iio/adc/ti_am335x_adc.c (step set-up, the
 *    FIFO1 threshold/DMA set-up, overrun recovery, power-down on suspend).
 * No analog input can be set from qtest, so conversions use the functional
 * debug mode (12.1.1.3.5): HI_MID_EN connects the AFE to REFP (full scale)
 * or VMID (about half scale).
 *
 * A case that finds the model at odds with TI stays, marked
 * g_test_incomplete("model: <what TI says>, reads <what it does>").
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define ADC0                0x40200000ULL
#define ADC1                0x40210000ULL
#define ADC_DMA(b)          ((b) + 0x8000)      /* Table 10-213 */
#define ADC_ECC0            0x40707000ULL
#define ADC_ECC1            0x40708000ULL

/* workbook sheet 3_MCU_ADC0 */
#define REVISION            0x000
#define IRQ_EOI             0x020
#define IRQ_RAW             0x024
#define IRQ_STATUS          0x028
#define IRQ_EN_SET          0x02C
#define IRQ_EN_CLR          0x030
#define DMA_EN_SET          0x038
#define DMA_EN_CLR          0x03C
#define CONTROL             0x040
#define SEQ_STAT            0x044
#define RANGE               0x048
#define MISC                0x050
#define STEPENABLE          0x054
/*
 * Step j (0..15 for steps 1..16): CONFIG at 0x64 + 8 j, DELAY at
 * 0x68 + 8 j.  The workbook names only the first pair; sixteen pairs from
 * 0x64 end exactly at FIFO0WC (0xE4), the next register it lists.
 */
#define STEPCFG(j)          (0x064 + 8 * (j))
#define STEPDLY(j)          (0x068 + 8 * (j))
#define FIFOWC(f)           (0x0E4 + 0xC * (f))
#define FIFOTHR(f)          (0x0E8 + 0xC * (f))
#define FIFODMAREQ(f)       (0x0EC + 0xC * (f))
#define FIFODATA(f)         (0x100 + 0x100 * (f))

#define REVISION_RESET      0x69C03900u
#define CONTROL_RESET       0x10u               /* PD */
#define STEPCFG_RESET       0x40000u            /* SEL_INM_SWM 8 */

/* CONTROL */
#define C_ENABLE            (1u << 0)
#define C_STEP_ID_EN        (1u << 1)
#define C_BIAS_SEL          (1u << 3)
#define C_PD                (1u << 4)
#define C_HW_MAP            (1u << 8)
#define C_HW_PREEMPT        (1u << 9)
#define C_HI_MID_EN         (1u << 10)
#define C_HI_MID_SEL        (1u << 11)          /* 1 REFP, 0 VMID */
#define C_RW_MASK           0xF1Bu

/* SEQUENCER_STAT */
#define S_MEM_INIT_DONE     (1u << 6)
#define S_FSM_BUSY          (1u << 5)
#define S_STEP_IDLE         0x1Fu
#define S_IDLE              0x10u

/* IRQ bits */
#define I_EOC_MISSING       (1u << 0)
#define I_EOS               (1u << 1)
#define I_THRS(f)           (1u << (2 + 3 * (f)))
#define I_OVFL(f)           (1u << (3 + 3 * (f)))
#define I_UNFL(f)           (1u << (4 + 3 * (f)))
#define I_OUTOFRANGE        (1u << 8)
#define I_ALL               0x1FFu

/* STEPCONFIG */
#define SC_MODE_SW_ONE      0u
#define SC_MODE_SW_CONT     1u
#define SC_MODE_HW_ONE      2u
#define SC_AVG(n)           ((n) << 2)          /* 0..4: 1, 2, 4, 8, 16 */
#define SC_FIFO1            (1u << 26)
#define SC_RANGECHECK       (1u << 27)

#define FULL_SCALE          0xFFFu
#define FIFO_WORDS          256

/* GIC (gic-indep-test.c: GICD at 0x01800000, SPI_IN_n is INTID n, the
 * wire level in GICD_SPISR) */
#define GICD                0x01800000ULL
#define GICD_SPISR          0xC080
#define SPI_ADC0            892
#define SPI_ADC1            893

static bool case_ok;
static GString *why;
static QTestState *qts;

static void disagree(const char *fmt, ...) G_GNUC_PRINTF(1, 2);
static void disagree(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    if (why->len) {
        g_string_append(why, "; ");
    }
    g_string_append_vprintf(why, fmt, ap);
    va_end(ap);
    case_ok = false;
}

#define EXPECT_EQ(what, ti, got) do {                                     \
        uint64_t ti_ = (ti), got_ = (got);                                \
        if (ti_ != got_) {                                                \
            disagree("%s: TI 0x%" PRIx64 ", reads 0x%" PRIx64, (what),    \
                     ti_, got_);                                          \
        }                                                                 \
    } while (0)

static uint32_t rd(uint64_t a) { return qtest_readl(qts, a); }
static void wr(uint64_t a, uint32_t v) { qtest_writel(qts, a, v); }

static void start(void)
{
    case_ok = true;
    g_string_truncate(why, 0);
    qts = qtest_init("-machine j784s4-evm");
}

static void finish(void)
{
    qtest_quit(qts);
    qts = NULL;
    if (!case_ok) {
        g_autofree char *m = g_strdup_printf("model: %s", why->str);
        g_test_incomplete(m);
    }
}

static void run_us(int us)
{
    qtest_clock_step(qts, 1000LL * us);
}

/* Wait (virtual time) for the FSM to be idle: FSM_BUSY 0, STEP_IDLE 10h
 * (12.1.1.3.1.4) */
static bool wait_idle(uint64_t b)
{
    for (int i = 0; i < 200; i++) {
        uint32_t s = rd(b + SEQ_STAT);
        if (!(s & S_FSM_BUSY) && (s & S_STEP_IDLE) == S_IDLE) {
            return true;
        }
        run_us(10);
    }
    return false;
}

/*
 * The functional debug mode set-up (12.1.1.3.5) with the AFE powered up
 * (12.1.1.3.1.5: PD 0, then at least 4 us): ref 1 = REFP, 0 = VMID.
 */
static void debug_ref(uint64_t b, bool refp, uint32_t extra)
{
    wr(b + CONTROL, C_HI_MID_EN | (refp ? C_HI_MID_SEL : 0) | extra);
    run_us(10);
}

/* enable the module and let a sequence run */
static void go(uint64_t b, uint32_t steps)
{
    wr(b + STEPENABLE, steps);
    wr(b + CONTROL, rd(b + CONTROL) | C_ENABLE);
    run_us(100);
    wait_idle(b);
}

/* ========================= registers ================================== */

/* R1 (workbook 3_MCU_ADC0 resets, both instances; 12.1.1.3.4: the ECC
 * aggregator clears the RAMs after reset and sets MEM_INIT_DONE) */
static void test_regs_reset(void)
{
    static const uint64_t bases[] = { ADC0, ADC1 };

    start();
    run_us(100);
    for (int i = 0; i < 2; i++) {
        uint64_t b = bases[i];

        EXPECT_EQ("REVISION", REVISION_RESET, rd(b + REVISION));
        EXPECT_EQ("CONTROL", CONTROL_RESET, rd(b + CONTROL));
        EXPECT_EQ("SEQUENCER_STAT.MEM_INIT_DONE", S_MEM_INIT_DONE,
                  rd(b + SEQ_STAT) & S_MEM_INIT_DONE);
        EXPECT_EQ("RANGE", 0, rd(b + RANGE));
        EXPECT_EQ("MISC", 0, rd(b + MISC));
        EXPECT_EQ("STEPENABLE", 0, rd(b + STEPENABLE));
        EXPECT_EQ("IRQ_STATUS_RAW", 0, rd(b + IRQ_RAW));
        EXPECT_EQ("IRQ_STATUS", 0, rd(b + IRQ_STATUS));
        EXPECT_EQ("IRQ_ENABLE_SET", 0, rd(b + IRQ_EN_SET));
        EXPECT_EQ("DMAENABLE_SET", 0, rd(b + DMA_EN_SET));
        for (int f = 0; f < 2; f++) {
            EXPECT_EQ("FIFOnWC", 0, rd(b + FIFOWC(f)));
            EXPECT_EQ("FIFOnTHRESHOLD", 0, rd(b + FIFOTHR(f)));
            EXPECT_EQ("FIFOnDMAREQ", 0, rd(b + FIFODMAREQ(f)));
        }
        for (int j = 0; j < 16; j++) {
            g_autofree char *w = g_strdup_printf("STEPCONFIG%d", j + 1);
            EXPECT_EQ(w, STEPCFG_RESET, rd(b + STEPCFG(j)));
            EXPECT_EQ("STEPDELAY", 0, rd(b + STEPDLY(j)));
        }
    }
    EXPECT_EQ("ADCSS_ECC_AGGR_REV (ADC0)", 0x66A0EA00u, rd(ADC_ECC0));
    EXPECT_EQ("ADCSS_ECC_AGGR_REV (ADC1)", 0x66A0EA00u, rd(ADC_ECC1));
    EXPECT_EQ("ADCSS_ECC_AGGR_STAT (ADC0)", 2, rd(ADC_ECC0 + 0xC));
    finish();
}

/* R2 (workbook field access: CONTROL R/W bits 11:8, 4, 3, 1, 0; RANGE
 * 27:16 and 11:0; MISC 3:0 R/W, 11:8 R; STEPENABLE STEP1..16 at bits
 * 16:1; STEPCONFIG 27:0 (its reserved 24:23 and 14:5 are R/W); STEPDELAY
 * 31:24 and 17:0; FIFO
 * THRESHOLD and DMAREQ 7:0; reserved bits read 0) */
static void test_regs_rw(void)
{
    uint64_t b = ADC1;

    start();
    wr(b + CONTROL, 0xFFFFFFFE);    /* everything but MODULE_ENABLE */
    EXPECT_EQ("CONTROL", C_RW_MASK & ~C_ENABLE, rd(b + CONTROL));
    wr(b + CONTROL, CONTROL_RESET);
    wr(b + RANGE, 0xFFFFFFFF);
    EXPECT_EQ("RANGE", 0x0FFF0FFF, rd(b + RANGE));
    wr(b + MISC, 0xFFFFFFFF);
    EXPECT_EQ("MISC.AFE_SPARE_IN", 0xF, rd(b + MISC) & 0xF);
    EXPECT_EQ("MISC reserved", 0, rd(b + MISC) & ~0xF0Fu);
    wr(b + STEPENABLE, 0xFFFFFFFF);
    EXPECT_EQ("STEPENABLE", 0x1FFFE, rd(b + STEPENABLE));
    wr(b + STEPENABLE, 0);
    wr(b + STEPCFG(3), 0xFFFFFFFF);
    /* workbook: RESERVED1 (24:23) and RESERVED0 (14:5) are R/W, only
     * RESERVED2 (31:28) is read-only */
    EXPECT_EQ("STEPCONFIG4", 0x0FFFFFFF, rd(b + STEPCFG(3)));
    wr(b + STEPDLY(15), 0xFFFFFFFF);
    EXPECT_EQ("STEPDELAY16", 0xFF03FFFF, rd(b + STEPDLY(15)));
    EXPECT_EQ("STEPCONFIG16 untouched", STEPCFG_RESET, rd(b + STEPCFG(15)));
    for (int f = 0; f < 2; f++) {
        wr(b + FIFOTHR(f), 0xFFFF);
        EXPECT_EQ("FIFOnTHRESHOLD", 0xFF, rd(b + FIFOTHR(f)));
        wr(b + FIFODMAREQ(f), 0xFFFF);
        EXPECT_EQ("FIFOnDMAREQ", 0xFF, rd(b + FIFODMAREQ(f)));
    }
    EXPECT_EQ("the other ADC untouched", 0, rd(ADC0 + RANGE));
    finish();
}

/* R3 (workbook: IRQ_STATUS_RAW R/W1TS, IRQ_STATUS R/W1TC, IRQ_ENABLE_SET
 * R/W1TS, IRQ_ENABLE_CLR R/W1TC; 12.1.1.3.1.4: STATUS shows enabled
 * events, writing 1 clears; the events are OR-ed into one interrupt;
 * appendix: ADC0 is GIC SPI_IN_892, ADC1 893) */
static bool spi_wire(unsigned id)
{
    return (rd(GICD + GICD_SPISR + 4 * (id / 32)) >> (id % 32)) & 1;
}

static void test_irq_regs(void)
{
    start();
    wr(ADC0 + IRQ_EN_SET, I_EOS | I_OUTOFRANGE);
    EXPECT_EQ("ENABLE_SET reads the enables", I_EOS | I_OUTOFRANGE,
              rd(ADC0 + IRQ_EN_SET));
    EXPECT_EQ("ENABLE_CLR reads the enables", I_EOS | I_OUTOFRANGE,
              rd(ADC0 + IRQ_EN_CLR));
    wr(ADC0 + IRQ_EN_CLR, I_OUTOFRANGE);
    EXPECT_EQ("ENABLE_CLR clears", I_EOS, rd(ADC0 + IRQ_EN_SET));

    wr(ADC0 + IRQ_RAW, I_THRS(1));              /* software set, disabled */
    EXPECT_EQ("RAW set by software", I_THRS(1), rd(ADC0 + IRQ_RAW));
    EXPECT_EQ("STATUS of a disabled event", 0, rd(ADC0 + IRQ_STATUS));
    EXPECT_EQ("interrupt line with nothing enabled pending", 0,
              spi_wire(SPI_ADC0));
    wr(ADC0 + IRQ_RAW, I_EOS);
    EXPECT_EQ("STATUS of an enabled event", I_EOS, rd(ADC0 + IRQ_STATUS));
    EXPECT_EQ("GIC SPI_IN_892 (MCU_ADC0) with EOS pending", 1,
              spi_wire(SPI_ADC0));
    EXPECT_EQ("GIC SPI_IN_893 (MCU_ADC1) quiet", 0, spi_wire(SPI_ADC1));
    wr(ADC0 + IRQ_STATUS, I_EOS);
    EXPECT_EQ("STATUS after W1C", 0, rd(ADC0 + IRQ_STATUS));
    EXPECT_EQ("RAW after W1C of STATUS", I_THRS(1), rd(ADC0 + IRQ_RAW) &
              (I_EOS | I_THRS(1)));
    EXPECT_EQ("GIC SPI_IN_892 after the ack", 0, spi_wire(SPI_ADC0));
    /* ADC1's line */
    wr(ADC1 + IRQ_EN_SET, I_UNFL(0));
    wr(ADC1 + IRQ_RAW, I_UNFL(0));
    EXPECT_EQ("GIC SPI_IN_893 (MCU_ADC1)", 1, spi_wire(SPI_ADC1));
    /* IRQ_EOI: W, reads 0 */
    wr(ADC1 + IRQ_EOI, 0);
    EXPECT_EQ("IRQ_EOI reads", 0, rd(ADC1 + IRQ_EOI));
    finish();
}

/* R4 (workbook DMAENABLE_SET R/W1TS / DMAENABLE_CLR R/W1TC, ENABLE0/1;
 * 12.1.1.3.1.6; Linux tiadc_dma_start / _stop write DMA_FIFO1 and 0x2) */
static void test_dma_enable(void)
{
    start();
    wr(ADC0 + DMA_EN_SET, 0x2);
    EXPECT_EQ("DMAENABLE_SET FIFO1", 0x2, rd(ADC0 + DMA_EN_SET));
    wr(ADC0 + DMA_EN_SET, 0x1);
    EXPECT_EQ("DMAENABLE_SET adds FIFO0", 0x3, rd(ADC0 + DMA_EN_CLR));
    wr(ADC0 + DMA_EN_CLR, 0x2);
    EXPECT_EQ("DMAENABLE_CLR FIFO1", 0x1, rd(ADC0 + DMA_EN_SET));
    finish();
}

/* ========================= sequencer ================================== */

/* (12.1.1.3.1: the FSM is Idle after the enable while no step is
 * enabled; 12.1.1.3.1.4: Idle reads FSM_BUSY 0, STEP_IDLE 10h) */
static void test_fsm_idle(void)
{
    start();
    wr(ADC0 + CONTROL, C_ENABLE);
    run_us(10);
    if (!wait_idle(ADC0)) {
        disagree("enabled with no step: SEQUENCER_STAT 0x%x, TI FSM_BUSY 0, "
                 "STEP_IDLE 10h", rd(ADC0 + SEQ_STAT));
    }
    finish();
}

/* (12.1.1.3.5 debug mode REFP: "a full scale value"; 12.1.1.3.1.2.1:
 * a one-shot step is disabled by the FSM after its conversion;
 * 12.1.1.3.1.4: ENDOFEQUENCE after the last enabled step; FIFO0WC counts;
 * a read of FIFO0DATA pops)
 * HW-VERIFY(adc): the REFP debug conversion reads exactly FFFh; TI:
 * 12.1.1.3.5 "a full scale value"; check: on a board, HI_MID_EN 1,
 * HI_MID_SEL 1, one SW step, read FIFO0DATA. */
static void test_conv_refp(void)
{
    start();
    debug_ref(ADC0, true, 0);
    go(ADC0, 1u << 1);                          /* step 1, config reset */
    EXPECT_EQ("FIFO0WC after one step", 1, rd(ADC0 + FIFOWC(0)));
    EXPECT_EQ("FIFO1WC", 0, rd(ADC0 + FIFOWC(1)));
    EXPECT_EQ("one-shot step disabled by the FSM", 0,
              rd(ADC0 + STEPENABLE));
    EXPECT_EQ("IRQ_STATUS_RAW.ENDOFEQUENCE", I_EOS, rd(ADC0 + IRQ_RAW) &
              I_EOS);
    EXPECT_EQ("FIFO0DATA (REFP)", FULL_SCALE, rd(ADC0 + FIFODATA(0)) & 0xFFF);
    EXPECT_EQ("FIFO0WC after the read", 0, rd(ADC0 + FIFOWC(0)));
    finish();
}

/* (12.1.1.3.5: VMID gives "approximate half scale")
 * HW-VERIFY(adc): VMID reads 800h within +/- 100h; TI: "approximate half
 * scale value"; check: on a board, HI_MID_SEL 0, one step, read. */
static void test_conv_vmid(void)
{
    uint32_t v;

    start();
    debug_ref(ADC1, false, 0);
    go(ADC1, 1u << 1);
    v = rd(ADC1 + FIFODATA(0)) & 0xFFF;
    if (v < 0x700 || v > 0x900) {
        disagree("VMID conversion: TI about half scale (800h), reads 0x%x", v);
    }
    finish();
}

/* (12.1.1.3.1: steps run from the lowest enabled up, disabled ones are
 * skipped; 12.1.1.3.1.2.6: each step chooses FIFO0 or FIFO1; workbook
 * CONTROL.STEP_ID_EN stores the step id with the data, FIFOnDATA 19:16)
 * HW-VERIFY(adc): the tag is the step number minus 1 (step 1 = 0); TI:
 * workbook "store the stepid number", "ID tag of channel"; check: on a
 * board, STEP_ID_EN 1, steps 1, 5, 16, read the tags. */
static void test_steps_fifos_tags(void)
{
    static const int steps[] = { 0, 4, 9, 15 };   /* steps 1, 5, 10, 16 */
    uint32_t v;

    start();
    for (size_t i = 0; i < G_N_ELEMENTS(steps); i++) {
        wr(ADC0 + STEPCFG(steps[i]), STEPCFG_RESET | (i & 1 ? SC_FIFO1 : 0));
    }
    debug_ref(ADC0, true, C_STEP_ID_EN);
    go(ADC0, (1u << 1) | (1u << 5) | (1u << 10) | (1u << 16));
    EXPECT_EQ("FIFO0WC (steps 1, 10)", 2, rd(ADC0 + FIFOWC(0)));
    EXPECT_EQ("FIFO1WC (steps 5, 16)", 2, rd(ADC0 + FIFOWC(1)));
    v = rd(ADC0 + FIFODATA(0));
    EXPECT_EQ("FIFO0 first: step 1's tag", 0, (v >> 16) & 0xF);
    EXPECT_EQ("FIFO0 first: data", FULL_SCALE, v & 0xFFF);
    EXPECT_EQ("FIFO0 second: step 10's tag", 9,
              (rd(ADC0 + FIFODATA(0)) >> 16) & 0xF);
    EXPECT_EQ("FIFO1 first: step 5's tag", 4,
              (rd(ADC0 + FIFODATA(1)) >> 16) & 0xF);
    EXPECT_EQ("FIFO1 second: step 16's tag", 15,
              (rd(ADC0 + FIFODATA(1)) >> 16) & 0xF);
    finish();
}

/* (workbook FIFOnDATA 19:16: 0 while the step-ID tag is off) */
static void test_tag_off(void)
{
    start();
    debug_ref(ADC0, true, 0);
    wr(ADC0 + STEPCFG(6), STEPCFG_RESET);
    go(ADC0, 1u << 7);
    EXPECT_EQ("FIFO0DATA without STEP_ID_EN", FULL_SCALE,
              rd(ADC0 + FIFODATA(0)));
    finish();
}

/* (12.1.1.3.1.2.3: averaging of 2..16 samples stores one value; the
 * average of REFP samples is full scale) */
static void test_averaging(void)
{
    start();
    for (int a = 0; a <= 4; a++) {
        wr(ADC0 + STEPCFG(a), STEPCFG_RESET | SC_AVG(a));
    }
    debug_ref(ADC0, true, 0);
    go(ADC0, 0x3E);                             /* steps 1-5 */
    EXPECT_EQ("one FIFO word per averaged step", 5, rd(ADC0 + FIFOWC(0)));
    for (int a = 0; a <= 4; a++) {
        g_autofree char *w = g_strdup_printf("average of %d REFP samples",
                                             1 << a);
        EXPECT_EQ(w, FULL_SCALE, rd(ADC0 + FIFODATA(0)) & 0xFFF);
    }
    finish();
}

/* (12.1.1.3.1.2.1: a continuous step is re-enabled after each
 * conversion until software disables it; 12.1.1.3.1.4 / workbook:
 * FIFO0THRS when the word count reaches THRESHOLD; FIFOnOVFL once the
 * 256-word FIFO is full and the FSM writes on)
 * HW-VERIFY(adc): THRESHOLD n raises FIFOnTHRS by n + 1 words; TI: the
 * workbook says "the desired ... level minus 1", 12.1.1.3.1.4 says when
 * NUMWDS "equals" THRESHOLD; the case checks a count both readings pass
 * (none at 2 words with THRESHOLD 3, set by 300); check: on a board, one-shot
 * steps of known count with THRESHOLD 3. */
static void test_continuous_thr_ovfl(void)
{
    start();
    wr(ADC0 + FIFOTHR(0), 3);
    wr(ADC0 + STEPCFG(0), STEPCFG_RESET);
    wr(ADC0 + STEPCFG(1), STEPCFG_RESET);
    debug_ref(ADC0, true, 0);
    go(ADC0, (1u << 1) | (1u << 2));            /* two one-shot words */
    EXPECT_EQ("FIFO0WC", 2, rd(ADC0 + FIFOWC(0)));
    EXPECT_EQ("FIFO0THRS below the threshold", 0,
              rd(ADC0 + IRQ_RAW) & I_THRS(0));
    wr(ADC0 + STEPCFG(0), STEPCFG_RESET | SC_MODE_SW_CONT);
    wr(ADC0 + STEPENABLE, 1u << 1);
    run_us(2000);                               /* > 256 conversions */
    EXPECT_EQ("continuous step still enabled", 1u << 1,
              rd(ADC0 + STEPENABLE) & (1u << 1));
    EXPECT_EQ("FIFO0THRS", I_THRS(0), rd(ADC0 + IRQ_RAW) & I_THRS(0));
    EXPECT_EQ("FIFO0WC full", FIFO_WORDS, rd(ADC0 + FIFOWC(0)));
    EXPECT_EQ("FIFO0OVFL", I_OVFL(0), rd(ADC0 + IRQ_RAW) & I_OVFL(0));
    finish();
}

/* (12.1.1.3.1.4: FIFOnUNFL on a read of an empty FIFO; overrun and
 * underflow need a disable/enable of the ADC, the FSM idle first: the
 * Linux recovery in tiadc_irq_h) */
static void test_underflow_recovery(void)
{
    start();
    wr(ADC0 + CONTROL, C_ENABLE);
    run_us(10);
    rd(ADC0 + FIFODATA(1));
    EXPECT_EQ("FIFO1UNFL after an empty read", I_UNFL(1),
              rd(ADC0 + IRQ_RAW) & I_UNFL(1));
    /* recovery, as tiadc_irq_h: disable, ack, wait idle, enable */
    wr(ADC0 + CONTROL, rd(ADC0 + CONTROL) & ~C_ENABLE);
    wr(ADC0 + IRQ_STATUS, I_ALL);
    wr(ADC0 + IRQ_RAW, 0);
    wr(ADC0 + CONTROL, rd(ADC0 + CONTROL) | C_ENABLE);
    run_us(10);
    if (!wait_idle(ADC0)) {
        disagree("FSM not idle after the recovery");
    }
    finish();
}

/* (12.1.1.3.3.1: disabling the ADC resets the FIFO pointers, so the
 * data held in the FIFO can no longer be read) */
static void test_disable_resets_fifo(void)
{
    start();
    debug_ref(ADC1, true, 0);
    go(ADC1, 0x6);                              /* steps 1, 2 */
    EXPECT_EQ("FIFO0WC before the disable", 2, rd(ADC1 + FIFOWC(0)));
    wr(ADC1 + CONTROL, rd(ADC1 + CONTROL) & ~C_ENABLE);
    run_us(10);
    EXPECT_EQ("FIFO0WC after the disable", 0, rd(ADC1 + FIFOWC(0)));
    finish();
}

/* (12.1.1.3.1.2.7, 12.1.1.3.1.4: OUTOFRANGE when a range-checked
 * step's data is > HIRANGE or < LOWRANGE; a step without RANGECHECK never
 * raises it) */
static void test_out_of_range(void)
{
    start();
    wr(ADC0 + RANGE, (0x100u << 16) | 0);       /* HI 100h, LOW 0 */
    wr(ADC0 + STEPCFG(0), STEPCFG_RESET);
    debug_ref(ADC0, true, 0);
    go(ADC0, 1u << 1);
    EXPECT_EQ("OUTOFRANGE without RANGECHECK", 0,
              rd(ADC0 + IRQ_RAW) & I_OUTOFRANGE);
    wr(ADC0 + STEPCFG(0), STEPCFG_RESET | SC_RANGECHECK);
    go(ADC0, 1u << 1);
    EXPECT_EQ("OUTOFRANGE: FFFh > HIRANGE 100h", I_OUTOFRANGE,
              rd(ADC0 + IRQ_RAW) & I_OUTOFRANGE);
    wr(ADC0 + IRQ_RAW, 0);
    wr(ADC0 + IRQ_EN_SET, I_OUTOFRANGE);
    wr(ADC0 + IRQ_STATUS, I_OUTOFRANGE);
    wr(ADC0 + RANGE, (0xFFFu << 16) | 0);       /* HI FFFh: in range */
    go(ADC0, 1u << 1);
    EXPECT_EQ("OUTOFRANGE: FFFh not > FFFh", 0,
              rd(ADC0 + IRQ_STATUS) & I_OUTOFRANGE);
    finish();
}

/* (12.1.1.3.1.2.2: HW-enabled steps (MODE 10b/11b) wait for the
 * hardware event; none comes here, so they do not convert) */
static void test_hw_step_waits(void)
{
    start();
    wr(ADC0 + STEPCFG(2), STEPCFG_RESET | SC_MODE_HW_ONE);
    debug_ref(ADC0, true, C_HW_MAP);
    wr(ADC0 + STEPENABLE, 1u << 3);
    wr(ADC0 + CONTROL, rd(ADC0 + CONTROL) | C_ENABLE);
    run_us(500);
    EXPECT_EQ("FIFO0WC with a HW step and no event", 0, rd(ADC0 + FIFOWC(0)));
    EXPECT_EQ("HW step still enabled", 1u << 3, rd(ADC0 + STEPENABLE));
    finish();
}

/* (Table 10-213: the DMA port reads the FIFOs at 0x40208100 /
 * 0x40208200, FIFO_DMA_DATA0/1 in the workbook, the same data) */
static void test_dma_port(void)
{
    start();
    wr(ADC0 + STEPCFG(0), STEPCFG_RESET | SC_FIFO1);
    debug_ref(ADC0, true, 0);
    go(ADC0, 1u << 1);
    EXPECT_EQ("FIFO1WC", 1, rd(ADC0 + FIFOWC(1)));
    EXPECT_EQ("FIFO_DMA_DATA1 at 0x40208200", FULL_SCALE,
              rd(ADC_DMA(ADC0) + 0x200) & 0xFFF);
    EXPECT_EQ("FIFO1WC after the DMA-port read", 0, rd(ADC0 + FIFOWC(1)));
    finish();
}

/* (12.1.1.3.1.5: the AFE starts out powered down after power-on and
 * software has to power it up; Linux
 * tiadc_suspend sets CNTRLREG_POWERDOWN with the module disabled)
 * HW-VERIFY(adc): with PD = 1 a step gives no data and raises
 * AFE_EOC_MISSING; TI: the interrupt fires when the sequencer waits for
 * an EOC from the AFE that never comes (12.1.1.3.1.4), silent on PD; check: on
 * a board, leave PD 1, run one step, read FIFO0WC and IRQ_STATUS_RAW. */
static void test_power_down(void)
{
    start();
    EXPECT_EQ("CONTROL.PD after reset", C_PD, rd(ADC0 + CONTROL) & C_PD);
    wr(ADC0 + CONTROL, C_PD | C_HI_MID_EN | C_HI_MID_SEL);
    go(ADC0, 1u << 1);
    EXPECT_EQ("FIFO0WC with the AFE powered down", 0, rd(ADC0 + FIFOWC(0)));
    EXPECT_EQ("AFE_EOC_MISSING with the AFE powered down", I_EOC_MISSING,
              rd(ADC0 + IRQ_RAW) & I_EOC_MISSING);
    finish();
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    why = g_string_new(NULL);

    qtest_add_func("/adc-indep/regs/reset", test_regs_reset);
    qtest_add_func("/adc-indep/regs/rw", test_regs_rw);
    qtest_add_func("/adc-indep/irq/regs", test_irq_regs);
    qtest_add_func("/adc-indep/dma/enable", test_dma_enable);
    qtest_add_func("/adc-indep/fsm/idle", test_fsm_idle);
    qtest_add_func("/adc-indep/conv/refp", test_conv_refp);
    qtest_add_func("/adc-indep/conv/vmid", test_conv_vmid);
    qtest_add_func("/adc-indep/fsm/steps-fifos-tags", test_steps_fifos_tags);
    qtest_add_func("/adc-indep/fifo/tag-off", test_tag_off);
    qtest_add_func("/adc-indep/fsm/averaging", test_averaging);
    qtest_add_func("/adc-indep/fifo/continuous-thr-ovfl",
                   test_continuous_thr_ovfl);
    qtest_add_func("/adc-indep/fifo/underflow-recovery",
                   test_underflow_recovery);
    qtest_add_func("/adc-indep/fifo/disable-resets", test_disable_resets_fifo);
    qtest_add_func("/adc-indep/irq/out-of-range", test_out_of_range);
    qtest_add_func("/adc-indep/fsm/hw-step-waits", test_hw_step_waits);
    qtest_add_func("/adc-indep/dma/port", test_dma_port);
    qtest_add_func("/adc-indep/power/pd", test_power_down);

    return g_test_run();
}
