/*
 * QTest of J784S4 MCU_ADC0/1 behaviours (ti-k3-adc) not asserted
 * elsewhere: the two DMA events of each converter. Expectations from
 * TI's documents only: TRM SPRUJ52E 12.1.1.1.3 Table 12-2 (DMA events
 * MCU_ADC_FIFO0 and MCU_ADC_FIFO1), 12.1.1.3.3.2 (DMA requests), register
 * workbook J784S4_Registers_Public_20250808 sheet 3 (MCU_ADC0: DMAENABLE,
 * FIFOnDMAREQ "number of words minus 1", FIFOnWC NUMWDS, the fifo_dma port).
 * No time is asserted: the steps are given far more time than they take
 * and the word counts are read from FIFOnWC.
 *
 * The doc-* cases (TRM 12.1.1),
 * on both converters: a hardware event that comes while the
 * sequence it triggered still runs schedules nothing, and a continuous HW
 * step runs once per event (12.1.1.3.1.2.2); with averaging the open
 * delay comes once, before the first sample, and the sample delay before
 * every sample (12.1.1.3.1.2.3, 12.1.1.3.1.3.1-2, 12.1.1.3.2; SMPL_CLK
 * 60 MHz, 12.1.1.1.1), the one case here that times anything; selecting
 * the functional debug mode converts nothing until software sets up the
 * FSM, then REFP converts to full scale (12.1.1.3.5). Sheet 3 CONTROL
 * (HW_MAP, HI_MID_EN/SEL), STEPCONFIG (MODE, AVERAGING), STEPDELAY,
 * SEQUENCER_STAT (FSM_BUSY, STEP_IDLE 10000b = idle). From the round-14
 * rows (TRM 12.1.1): a continuous step's walks
 * start again at the first enabled step, one-shot steps not repeated
 * (12.1.1.3.1, 12.1.1.3.1.2.1); STEPENABLE changed with the ADC disabled
 * while a continuous step never lets the FSM idle (12.1.1.3.1.1); any two
 * of the eight inputs in differential mode (12.1.1.3.2.1); the way out of
 * the functional debug mode (12.1.1.3.5). From the round-15 rows
 * (TRM 12.1.1): IRQ_STATUS names the enabled
 * sources behind the interrupt, IRQ_STATUS_RAW all pending ones
 * (12.1.1.3.1.4); one global ADC_RANGE for every step with RANGECHECK
 * (12.1.1.3.1.4, 12.1.1.3.1.2.7); the functional debug mode disconnects
 * the AFE from all eight inputs (12.1.1.3.5). trig-debounce: the
 * MCU_ADC_EXT_TRIGGER pins reach each ADC through the debounce its
 * ADCx_AIN0 PADCONFIG selects (TRM 5.1.2.15 Note, Table 5-10).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define ADC0                0x40200000ULL
#define ADC1                0x40210000ULL
#define IRQ_STATUS_RAW      0x024
#define IRQ_STATUS          0x028
#define IRQ_ENABLE_SET      0x02c
#define IRQ_ENABLE_CLR      0x030
#define DMAENABLE_SET       0x038
#define DMAENABLE_CLR       0x03c
#define CONTROL             0x040
#define SEQ_STAT            0x044
#define RANGE               0x048
#define STEPENABLE          0x054
#define STEPCONFIG(j)       (0x064 + 8 * (j))
#define STEPDELAY(j)        (0x068 + 8 * (j))
#define FIFO0WC             0x0e4
#define FIFO0DMAREQ         0x0ec
#define FIFO1WC             0x0f0
#define FIFO1DMAREQ         0x0f8
#define FIFO0DATA           0x100
#define FIFO1DATA           0x200
#define FIFO_DMA_DATA(f)    (0x8100 + 0x100 * (f))

#define CTL_ENABLE          (1u << 0)
#define CTL_STEP_ID         (1u << 1)
#define CTL_HW_MAP          (1u << 8)
#define CTL_HI_MID_EN       (1u << 10)
#define CTL_HI_MID_SEL      (1u << 11)
#define CFG_INP(n)          ((uint32_t)(n) << 19)
#define CFG_INM(n)          ((uint32_t)(n) << 15)
#define CFG_INM_REFN        CFG_INM(8)
#define CFG_DIFF            (1u << 25)
#define CFG_FIFO1           (1u << 26)
#define CFG_RANGECHECK      (1u << 27)
#define CFG_AVG(code)       ((uint32_t)(code) << 2)
#define CFG_SW_CONT         1u                  /* MODE 01b */
#define CFG_HW_CONT         3u                  /* MODE 11b */
#define STEP_BIT(j)         (1u << ((j) + 1))
#define SEQ_FSM_BUSY        (1u << 5)
#define SEQ_STEP_IDLE       0x10u
#define SEQ_STATE           0x3fu               /* FSM_BUSY, STEP_IDLE */
#define STEP_ID(w)          (((w) >> 16) & 0xf)
#define IRQ_EOS             (1u << 1)           /* ENDOFEQUENCE */
#define IRQ_FIFO0THRS       (1u << 2)
#define IRQ_FIFO1UNFL       (1u << 7)
#define IRQ_OUTOFRANGE      (1u << 8)
#define IRQ_ALL             0x1ffu
/* the GIC input of MCU_ADCn's interrupt (device tree GIC_SPI 860, 861) */
#define ADC_GIC_IN(n)       (860 + (n))

/* far longer than a few conversions and the FIFO memories' init */
#define SETTLE_NS           1000000

static uint32_t count(QTestState *qts, uint64_t b, int f)
{
    return qtest_readl(qts, b + (f ? FIFO1WC : FIFO0WC)) & 0x1ff;
}

/* one software one-shot step j, single-ended AIN0, into FIFO f */
static void one_shot(QTestState *qts, uint64_t b, int f, int j)
{
    qtest_writel(qts, b + STEPCONFIG(j),
                 CFG_INM_REFN | CFG_INP(0) | (f ? CFG_FIFO1 : 0));
}

/* run the one-shot steps first..last once; the walk ends by itself */
static void run_steps(QTestState *qts, uint64_t b, int first, int last)
{
    uint32_t en = 0;

    for (int j = first; j <= last; j++) {
        en |= STEP_BIT(j);
    }
    qtest_writel(qts, b + STEPENABLE, en);
    qtest_clock_step(qts, SETTLE_NS);
}

/*
 * Each FIFO has its own DMA request, enabled by DMAENABLE_SET and
 * disabled by DMAENABLE_CLR (bit f for FIFOf); the first request comes
 * once the FIFO has filled to DMAREQLEVEL (+ 1 words: the field is the
 * number of words minus 1); after a DMA access that did not empty the
 * FIFO a new request follows; none once it is empty. The request is the
 * named output "dma-req" f of the ADC, seen as pending (high) or not.
 * The other FIFO's request stays quiet throughout.
 */
static void dma_events(int n, int f)
{
    const char *path = n ? "/machine/soc/mcu-adc1" : "/machine/soc/mcu-adc0";
    uint64_t b = n ? ADC1 : ADC0;
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_out_named(qts, path, "dma-req");
    qtest_clock_step(qts, SETTLE_NS);
    g_assert_false(qtest_get_irq(qts, 0));
    g_assert_false(qtest_get_irq(qts, 1));

    /* DMAREQLEVEL 3: four words */
    qtest_writel(qts, b + (f ? FIFO1DMAREQ : FIFO0DMAREQ), 3);
    for (int j = 0; j < 16; j++) {
        one_shot(qts, b, f, j);
    }
    qtest_writel(qts, b + CONTROL, CTL_ENABLE);

    /* not enabled: no request even with words in the FIFO */
    run_steps(qts, b, 0, 4);
    g_assert_cmpuint(count(qts, b, f), ==, 5);
    g_assert_false(qtest_get_irq(qts, f));
    /* the other FIFO's enable does not serve this one */
    qtest_writel(qts, b + DMAENABLE_SET, 1u << !f);
    g_assert_false(qtest_get_irq(qts, f));
    qtest_writel(qts, b + DMAENABLE_CLR, 3);
    for (int k = 0; k < 5; k++) {
        qtest_readl(qts, b + FIFO_DMA_DATA(f));
    }
    g_assert_cmpuint(count(qts, b, f), ==, 0);

    /* enabled: three words, below the level, no request */
    qtest_writel(qts, b + DMAENABLE_SET, 1u << f);
    run_steps(qts, b, 0, 2);
    g_assert_cmpuint(count(qts, b, f), ==, 3);
    g_assert_false(qtest_get_irq(qts, f));
    /* the fourth word reaches DMAREQLEVEL + 1: the first request */
    run_steps(qts, b, 3, 3);
    g_assert_cmpuint(count(qts, b, f), ==, 4);
    g_assert_true(qtest_get_irq(qts, f));
    g_assert_false(qtest_get_irq(qts, !f));

    /* four more: eight words; a DMA burst of four leaves four: again */
    run_steps(qts, b, 4, 7);
    g_assert_cmpuint(count(qts, b, f), ==, 8);
    for (int k = 0; k < 4; k++) {
        qtest_readl(qts, b + FIFO_DMA_DATA(f));
    }
    g_assert_cmpuint(count(qts, b, f), ==, 4);
    g_assert_true(qtest_get_irq(qts, f));
    /* the next burst empties it: no request */
    for (int k = 0; k < 4; k++) {
        qtest_readl(qts, b + FIFO_DMA_DATA(f));
    }
    g_assert_cmpuint(count(qts, b, f), ==, 0);
    g_assert_false(qtest_get_irq(qts, f));

    /* filled to the level again: a request; DMAENABLE_CLR disables it */
    run_steps(qts, b, 0, 3);
    g_assert_true(qtest_get_irq(qts, f));
    qtest_writel(qts, b + DMAENABLE_CLR, 1u << f);
    g_assert_false(qtest_get_irq(qts, f));
    g_assert_false(qtest_get_irq(qts, !f));
    qtest_quit(qts);
}

static void test_dma_events(void)
{
    for (int n = 0; n < 2; n++) {
        for (int f = 0; f < 2; f++) {
            dma_events(n, f);
        }
    }
}

/* SMPL_CLK cycles in ns at the 60 MHz of TRM 12.1.1.1.1 */
#define CYC_NS(c)           ((c) * 1000 / 60)

/* a rising edge of the HW event input of ADCn (its TRIG_SEL reset: n) */
static void hw_event(QTestState *qts, int n)
{
    qtest_set_irq_in(qts, "/machine/soc", "mcu-adc-ext-trigger", n, 0);
    qtest_set_irq_in(qts, "/machine/soc", "mcu-adc-ext-trigger", n, 1);
}

/*
 * TRM 12.1.1.3.1.2.2: a hardware event schedules one complete sequence of
 * the HW-enabled steps, also for continuous mode; to run them again a new
 * event is needed after the triggered sequence has completed. A HW
 * continuous step (MODE 11b) averaging 16 samples (240 SMPL_CLK, 4 us):
 * an event 1 us into its sequence adds nothing; one after it, a second
 * word. The step stays enabled throughout.
 */
static void test_doc_hw_event_once(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_clock_step(qts, SETTLE_NS);
    for (int n = 0; n < 2; n++) {
        uint64_t b = n ? ADC1 : ADC0;

        qtest_writel(qts, b + CONTROL, CTL_ENABLE | CTL_HW_MAP);
        qtest_writel(qts, b + STEPCONFIG(0),
                     CFG_INM_REFN | CFG_INP(0) | CFG_AVG(4) | CFG_HW_CONT);
        qtest_writel(qts, b + STEPENABLE, STEP_BIT(0));
        qtest_clock_step(qts, 10000);
        g_assert_cmpuint(count(qts, b, 0), ==, 0);       /* waits */

        hw_event(qts, n);
        qtest_clock_step(qts, 1000);
        g_assert_cmpuint(count(qts, b, 0), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + SEQ_STAT) & SEQ_FSM_BUSY, ==,
                        SEQ_FSM_BUSY);
        hw_event(qts, n);                               /* too early */
        qtest_clock_step(qts, 100000);
        g_assert_cmpuint(count(qts, b, 0), ==, 1);
        g_assert_cmphex(qtest_readl(qts, b + SEQ_STAT) & 0x3f, ==,
                        SEQ_STEP_IDLE);
        g_assert_cmphex(qtest_readl(qts, b + STEPENABLE), ==, STEP_BIT(0));

        hw_event(qts, n);                               /* after it: runs */
        qtest_clock_step(qts, 100000);
        g_assert_cmpuint(count(qts, b, 0), ==, 2);
        qtest_writel(qts, b + CONTROL, 0);
    }
    qtest_quit(qts);
}

/*
 * TRM 12.1.1.3.1.2.3: the samples of an averaged step are taken back to
 * back, the open delay only before the first, the sample delay before
 * every one. 12.1.1.3.1.3.1/2 and 12.1.1.3.2: OPENDELAY cycles, then per
 * sample SAMPLEDELAY + 2 acquisition and 13 conversion cycles. OPENDELAY
 * 30, SAMPLEDELAY 5, four samples: 30 + 4 x 20 = 110 cycles to the word
 * (once-only sample delay would give 95, an open delay per sample 200).
 */
static void test_doc_avg_delays(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_clock_step(qts, SETTLE_NS);
    for (int n = 0; n < 2; n++) {
        uint64_t b = n ? ADC1 : ADC0;

        qtest_writel(qts, b + CONTROL, CTL_ENABLE);
        qtest_writel(qts, b + STEPCONFIG(0),
                     CFG_INM_REFN | CFG_INP(0) | CFG_AVG(2));
        qtest_writel(qts, b + STEPDELAY(0), (5u << 24) | 30);
        qtest_writel(qts, b + STEPENABLE, STEP_BIT(0));
        qtest_clock_step(qts, CYC_NS(105));
        g_assert_cmpuint(count(qts, b, 0), ==, 0);
        qtest_clock_step(qts, CYC_NS(115) - CYC_NS(105));
        g_assert_cmpuint(count(qts, b, 0), ==, 1);
        qtest_clock_step(qts, SETTLE_NS);
        g_assert_cmpuint(count(qts, b, 0), ==, 1);      /* one word */
        qtest_writel(qts, b + CONTROL, 0);
    }
    qtest_quit(qts);
}

/*
 * TRM 12.1.1.3.5: HI_MID_EN connects the AFE to a reference (HI_MID_SEL
 * 1: REFP) but does not set up the FSM to convert it: with the ADC
 * enabled and no step enabled nothing is converted and the FSM stays idle.
 * Once software enables a step the result is full scale.
 */
static void test_doc_debug_no_start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_clock_step(qts, SETTLE_NS);
    for (int n = 0; n < 2; n++) {
        uint64_t b = n ? ADC1 : ADC0;

        qtest_writel(qts, b + CONTROL, CTL_HI_MID_EN | CTL_HI_MID_SEL);
        qtest_writel(qts, b + CONTROL,
                     CTL_ENABLE | CTL_HI_MID_EN | CTL_HI_MID_SEL);
        qtest_clock_step(qts, SETTLE_NS);
        g_assert_cmpuint(count(qts, b, 0), ==, 0);
        g_assert_cmpuint(count(qts, b, 1), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + SEQ_STAT) & 0x3f, ==,
                        SEQ_STEP_IDLE);

        qtest_writel(qts, b + STEPCONFIG(0), CFG_INM_REFN | CFG_INP(0));
        qtest_writel(qts, b + STEPENABLE, STEP_BIT(0));
        qtest_clock_step(qts, SETTLE_NS);
        g_assert_cmpuint(count(qts, b, 0), ==, 1);
        g_assert_cmphex(qtest_readl(qts, b + FIFO0DATA) & 0xfff, ==, 0xfff);
        qtest_writel(qts, b + CONTROL, 0);
    }
    qtest_quit(qts);
}

/*
 * TRM 12.1.1.3.1: once the sequencer has gone through all the steps and a
 * software continuous step is still enabled, it starts again with the
 * first enabled step; 12.1.1.3.1.2.1: a one-shot step was disabled after
 * its conversion, so only the continuous step runs again. Step 1 one-shot
 * into FIFO1, step 2 continuous into FIFO0, STEP_ID_EN tagging the words
 * with the step (sheet 3 CONTROL, FIFOnDATA [19:16], 0 for step 1): after
 * 20 us (about 80 conversions) FIFO1 holds step 1's one word, FIFO0 many,
 * all of step 2, and STEPENABLE has step 2 alone.
 */
static void test_doc_continuous_restart(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_clock_step(qts, SETTLE_NS);
    for (int n = 0; n < 2; n++) {
        uint64_t b = n ? ADC1 : ADC0;
        uint32_t w0;

        qtest_writel(qts, b + CONTROL, CTL_ENABLE | CTL_STEP_ID);
        qtest_writel(qts, b + STEPCONFIG(0),
                     CFG_INM_REFN | CFG_INP(0) | CFG_FIFO1);
        qtest_writel(qts, b + STEPCONFIG(1),
                     CFG_INM_REFN | CFG_INP(1) | CFG_SW_CONT);
        qtest_writel(qts, b + STEPENABLE, STEP_BIT(0) | STEP_BIT(1));
        qtest_clock_step(qts, 20000);
        g_assert_cmphex(qtest_readl(qts, b + STEPENABLE), ==, STEP_BIT(1));
        g_assert_cmpuint(count(qts, b, 1), ==, 1);
        g_assert_cmphex(STEP_ID(qtest_readl(qts, b + FIFO1DATA)), ==, 0);
        w0 = count(qts, b, 0);
        g_assert_cmpuint(w0, >=, 10);
        g_assert_cmpuint(w0, <, 256);
        for (uint32_t k = 0; k < w0; k++) {
            g_assert_cmphex(STEP_ID(qtest_readl(qts, b + FIFO0DATA)), ==, 1);
        }
        qtest_writel(qts, b + STEPENABLE, 0);
        qtest_writel(qts, b + CONTROL, 0);
        qtest_clock_step(qts, 10000);
    }
    qtest_quit(qts);
}

/* the FSM idle: FSM_BUSY 0, STEP_IDLE 10000b (TRM 12.1.1.3.1.4) */
static void wait_idle(QTestState *qts, uint64_t b)
{
    for (int k = 0; k < 1000 &&
         (qtest_readl(qts, b + SEQ_STAT) & SEQ_STATE) != SEQ_STEP_IDLE; k++) {
        qtest_clock_step(qts, 100);
    }
    g_assert_cmphex(qtest_readl(qts, b + SEQ_STAT) & SEQ_STATE, ==,
                    SEQ_STEP_IDLE);
}

/*
 * TRM 12.1.1.3.1.1: STEPENABLE is to be written only with the ADC
 * disabled or the sequencer idle; a sequencer running back-to-back
 * continuous steps never goes idle, so software disables the ADC to
 * change it. Step 1 continuous runs on (FSM_BUSY 1 at every look, 1.01 us
 * apart); software clears MODULE_ENABLE, waits for the FSM to be idle,
 * writes STEPENABLE with step 3 alone (one-shot, FIFO1) and enables the
 * ADC: step 3 converts once, step 1 no more (its FIFO0 words went with
 * the disable, 12.1.1.3.3.1, and none come after).
 */
static void test_doc_stepenable_disabled(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_clock_step(qts, SETTLE_NS);
    for (int n = 0; n < 2; n++) {
        uint64_t b = n ? ADC1 : ADC0;

        qtest_writel(qts, b + CONTROL, CTL_ENABLE);
        qtest_writel(qts, b + STEPCONFIG(0),
                     CFG_INM_REFN | CFG_INP(0) | CFG_SW_CONT);
        qtest_writel(qts, b + STEPCONFIG(2),
                     CFG_INM_REFN | CFG_INP(2) | CFG_FIFO1);
        qtest_writel(qts, b + STEPENABLE, STEP_BIT(0));
        for (int k = 0; k < 8; k++) {
            qtest_clock_step(qts, 1010);
            g_assert_cmphex(qtest_readl(qts, b + SEQ_STAT) & SEQ_FSM_BUSY, ==,
                            SEQ_FSM_BUSY);
        }
        g_assert_cmpuint(count(qts, b, 0), >, 0);

        qtest_writel(qts, b + CONTROL, 0);
        wait_idle(qts, b);
        qtest_writel(qts, b + STEPENABLE, STEP_BIT(2));
        qtest_writel(qts, b + CONTROL, CTL_ENABLE);
        qtest_clock_step(qts, SETTLE_NS);
        g_assert_cmpuint(count(qts, b, 1), ==, 1);
        g_assert_cmpuint(count(qts, b, 0), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + STEPENABLE), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + SEQ_STAT) & SEQ_STATE, ==,
                        SEQ_STEP_IDLE);
        qtest_writel(qts, b + CONTROL, 0);
    }
    qtest_quit(qts);
}

static void qom_set_uint(QTestState *qts, const char *path, const char *prop,
                         uint64_t val)
{
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                         "{ 'path': %s, 'property': %s, 'value': %" PRIu64
                         " } }", path, prop, val);

    g_assert(qdict_haskey(r, "return"));
    qobject_unref(r);
}

/*
 * TRM 12.1.1.3.2.1: in differential mode a step takes any 2 of the 8
 * inputs (SEL_INP_SWC and SEL_INM_SWC each one of AIN0-7, sheet 3
 * STEPCONFIG); 12.1.1.3.2: the result is below mid scale (2048) when INP
 * is below INM, above it when INP is above. Inputs given in raw counts
 * ("adc-chN"): AIN6 3500, AIN3 500, AIN7 4000, AIN0 100; the pairs 6-3,
 * 3-6, 7-0, 0-7 and 5-2 / 2-5 the other way round (AIN5 300, AIN2 3900).
 */
static void test_doc_diff_any_pair(void)
{
    static const struct {
        int ch;
        uint32_t v;
    } in[] = { { 6, 3500 }, { 3, 500 }, { 7, 4000 }, { 0, 100 },
               { 5, 300 }, { 2, 3900 } };
    static const struct {
        int p, m;
        bool above;
    } pair[] = { { 6, 3, true }, { 3, 6, false }, { 7, 0, true },
                 { 0, 7, false }, { 5, 2, false }, { 2, 5, true } };
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_clock_step(qts, SETTLE_NS);
    for (int n = 0; n < 2; n++) {
        const char *path = n ? "/machine/soc/mcu-adc1"
                             : "/machine/soc/mcu-adc0";
        uint64_t b = n ? ADC1 : ADC0;

        for (int i = 0; i < ARRAY_SIZE(in); i++) {
            g_autofree char *prop = g_strdup_printf("adc-ch%d", in[i].ch);

            qom_set_uint(qts, path, prop, in[i].v);
        }
        qtest_writel(qts, b + CONTROL, CTL_ENABLE);
        for (int i = 0; i < ARRAY_SIZE(pair); i++) {
            qtest_writel(qts, b + STEPCONFIG(i), CFG_DIFF |
                         CFG_INP(pair[i].p) | CFG_INM(pair[i].m));
        }
        run_steps(qts, b, 0, ARRAY_SIZE(pair) - 1);
        g_assert_cmpuint(count(qts, b, 0), ==, ARRAY_SIZE(pair));
        for (int i = 0; i < ARRAY_SIZE(pair); i++) {
            uint32_t w = qtest_readl(qts, b + FIFO0DATA) & 0xfff;

            if (pair[i].above) {
                g_assert_cmphex(w, >, 0x800);
            } else {
                g_assert_cmphex(w, <, 0x800);
            }
        }
        qtest_writel(qts, b + CONTROL, 0);
    }
    qtest_quit(qts);
}

/*
 * TRM 12.1.1.3.5, the end of a debug run: disable the ADC, wait until the
 * FSM is not busy, program the FSM for functional operation and enable
 * the ADC again. With HI_MID_EN and HI_MID_SEL a step on AIN0 gives full
 * scale (REFP); after the exit sequence, HI_MID_EN cleared, the same step
 * converts AIN0 (0x234 raw counts).
 */
static void test_doc_debug_exit(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_clock_step(qts, SETTLE_NS);
    for (int n = 0; n < 2; n++) {
        const char *path = n ? "/machine/soc/mcu-adc1"
                             : "/machine/soc/mcu-adc0";
        uint64_t b = n ? ADC1 : ADC0;

        qom_set_uint(qts, path, "adc-ch0", 0x234);
        qtest_writel(qts, b + CONTROL,
                     CTL_ENABLE | CTL_HI_MID_EN | CTL_HI_MID_SEL);
        qtest_writel(qts, b + STEPCONFIG(0), CFG_INM_REFN | CFG_INP(0));
        run_steps(qts, b, 0, 0);
        g_assert_cmpuint(count(qts, b, 0), ==, 1);
        g_assert_cmphex(qtest_readl(qts, b + FIFO0DATA) & 0xfff, ==, 0xfff);

        qtest_writel(qts, b + CONTROL, CTL_HI_MID_EN | CTL_HI_MID_SEL);
        wait_idle(qts, b);
        qtest_writel(qts, b + CONTROL, 0);
        qtest_writel(qts, b + STEPCONFIG(0), CFG_INM_REFN | CFG_INP(0));
        qtest_writel(qts, b + CONTROL, CTL_ENABLE);
        run_steps(qts, b, 0, 0);
        g_assert_cmpuint(count(qts, b, 0), ==, 1);
        g_assert_cmphex(qtest_readl(qts, b + FIFO0DATA) & 0xfff, ==, 0x234);
        qtest_writel(qts, b + CONTROL, 0);
    }
    qtest_quit(qts);
}

/*
 * TRM 12.1.1.3.1.4: the nine events are enabled one by one (IRQ_ENABLE_SET
 * / _CLR) and ORed into the one interrupt; once it is raised software
 * reads the status register to see which source(s) caused it, and clears
 * them by writing 1. A one-shot step into FIFO0 (FIFO0 THRESHOLD 0: one
 * word) gives ENDOFEQUENCE and FIFO0THRS, a read of the empty FIFO1 gives
 * FIFO1UNFL (sheet 3 FIFO1DATA). With ENDOFEQUENCE alone enabled the line
 * is high and IRQ_STATUS shows ENDOFEQUENCE alone, IRQ_STATUS_RAW all
 * three; enabling FIFO1UNFL adds it to IRQ_STATUS; each cleared source
 * leaves IRQ_STATUS, and the line falls with the last enabled one.
 */
static void test_doc_irqstatus_enabled(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    qtest_clock_step(qts, SETTLE_NS);
    for (int n = 0; n < 2; n++) {
        uint64_t b = n ? ADC1 : ADC0;

        qtest_writel(qts, b + CONTROL, CTL_ENABLE);
        one_shot(qts, b, 0, 0);
        qtest_writel(qts, b + IRQ_ENABLE_SET, IRQ_EOS);
        g_assert_false(qtest_get_irq(qts, ADC_GIC_IN(n)));
        run_steps(qts, b, 0, 0);
        (void)qtest_readl(qts, b + FIFO1DATA);
        g_assert_cmphex(qtest_readl(qts, b + IRQ_STATUS_RAW), ==,
                        IRQ_EOS | IRQ_FIFO0THRS | IRQ_FIFO1UNFL);
        g_assert_cmphex(qtest_readl(qts, b + IRQ_STATUS), ==, IRQ_EOS);
        g_assert_true(qtest_get_irq(qts, ADC_GIC_IN(n)));

        qtest_writel(qts, b + IRQ_ENABLE_SET, IRQ_FIFO1UNFL);
        g_assert_cmphex(qtest_readl(qts, b + IRQ_STATUS), ==,
                        IRQ_EOS | IRQ_FIFO1UNFL);
        qtest_writel(qts, b + IRQ_STATUS, IRQ_EOS);
        g_assert_cmphex(qtest_readl(qts, b + IRQ_STATUS), ==, IRQ_FIFO1UNFL);
        g_assert_true(qtest_get_irq(qts, ADC_GIC_IN(n)));
        qtest_writel(qts, b + IRQ_STATUS, IRQ_FIFO1UNFL);
        g_assert_cmphex(qtest_readl(qts, b + IRQ_STATUS), ==, 0);
        g_assert_false(qtest_get_irq(qts, ADC_GIC_IN(n)));
        g_assert_cmphex(qtest_readl(qts, b + IRQ_STATUS_RAW), ==,
                        IRQ_FIFO0THRS);

        qtest_writel(qts, b + IRQ_ENABLE_CLR, IRQ_ALL);
        qtest_writel(qts, b + IRQ_STATUS, IRQ_ALL);
        qtest_writel(qts, b + CONTROL, 0);
    }
    qtest_quit(qts);
}

/*
 * TRM 12.1.1.3.1.4 (OUTOFRANGE) and 12.1.1.3.1.2.7: the range check is
 * chosen per step (STEPCONFIG RANGECHECK), and the data of every such step
 * is compared with the one global ADC_RANGE: above HIRANGE or below
 * LOWRANGE raises OUTOFRANGE (sheet 3 RANGE: "> value", "< value"). Steps
 * 0 (AIN0) and 5 (AIN5) check, step 9 (AIN7) does not; RANGE 400h-600h.
 * Step 5 above the range, or step 0 below it, raises it; both at the
 * limits and step 9 at full scale do not.
 */
static void test_doc_range_global(void)
{
    static const struct {
        uint32_t ain0, ain5, ain7;
        bool out;
    } t[] = {
        { 0x500, 0x700, 0x500, true },
        { 0x3ff, 0x500, 0x500, true },
        { 0x400, 0x600, 0xfff, false },
        { 0x500, 0x601, 0x000, true },
    };
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_clock_step(qts, SETTLE_NS);
    for (int n = 0; n < 2; n++) {
        const char *path = n ? "/machine/soc/mcu-adc1"
                             : "/machine/soc/mcu-adc0";
        uint64_t b = n ? ADC1 : ADC0;

        qtest_writel(qts, b + RANGE, (0x600u << 16) | 0x400);
        qtest_writel(qts, b + CONTROL, CTL_ENABLE);
        qtest_writel(qts, b + STEPCONFIG(0),
                     CFG_INM_REFN | CFG_INP(0) | CFG_RANGECHECK);
        qtest_writel(qts, b + STEPCONFIG(5),
                     CFG_INM_REFN | CFG_INP(5) | CFG_RANGECHECK);
        qtest_writel(qts, b + STEPCONFIG(9), CFG_INM_REFN | CFG_INP(7));
        for (int i = 0; i < ARRAY_SIZE(t); i++) {
            qom_set_uint(qts, path, "adc-ch0", t[i].ain0);
            qom_set_uint(qts, path, "adc-ch5", t[i].ain5);
            qom_set_uint(qts, path, "adc-ch7", t[i].ain7);
            qtest_writel(qts, b + IRQ_STATUS, IRQ_ALL);
            qtest_writel(qts, b + STEPENABLE,
                         STEP_BIT(0) | STEP_BIT(5) | STEP_BIT(9));
            qtest_clock_step(qts, SETTLE_NS);
            g_assert_cmpuint(count(qts, b, 0), ==, 3);
            g_assert_cmphex(qtest_readl(qts, b + FIFO0DATA) & 0xfff, ==,
                            t[i].ain0);
            g_assert_cmphex(qtest_readl(qts, b + FIFO0DATA) & 0xfff, ==,
                            t[i].ain5);
            g_assert_cmphex(qtest_readl(qts, b + FIFO0DATA) & 0xfff, ==,
                            t[i].ain7);
            g_assert_cmphex(qtest_readl(qts, b + IRQ_STATUS_RAW) &
                            IRQ_OUTOFRANGE, ==, t[i].out ? IRQ_OUTOFRANGE : 0);
        }
        qtest_writel(qts, b + IRQ_STATUS, IRQ_ALL);
        qtest_writel(qts, b + CONTROL, 0);
    }
    qtest_quit(qts);
}

/*
 * TRM 12.1.1.3.5: HI_MID_EN disconnects the AFE from all the analog inputs
 * and connects it to a reference, HI_MID_SEL picking REFP (full scale) or
 * VMID (about half scale): four single-ended steps on AIN0, AIN3, AIN5 and
 * AIN7, the pins at 100h, 9ABh, 7FFh and 0, all give the reference's
 * value. Between the runs the ADC is disabled and the FSM idle (the
 * section's procedure); with HI_MID_EN clear the steps convert the pins.
 */
static void test_doc_debug_all_inputs(void)
{
    static const struct {
        int ch;
        uint32_t v;
    } in[] = { { 0, 0x100 }, { 3, 0x9ab }, { 5, 0x7ff }, { 7, 0x000 } };
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_clock_step(qts, SETTLE_NS);
    for (int n = 0; n < 2; n++) {
        const char *path = n ? "/machine/soc/mcu-adc1"
                             : "/machine/soc/mcu-adc0";
        uint64_t b = n ? ADC1 : ADC0;

        for (int i = 0; i < ARRAY_SIZE(in); i++) {
            g_autofree char *prop = g_strdup_printf("adc-ch%d", in[i].ch);

            qom_set_uint(qts, path, prop, in[i].v);
            qtest_writel(qts, b + STEPCONFIG(i),
                         CFG_INM_REFN | CFG_INP(in[i].ch));
        }
        qtest_writel(qts, b + CONTROL, CTL_HI_MID_EN | CTL_HI_MID_SEL);
        qtest_writel(qts, b + CONTROL,
                     CTL_ENABLE | CTL_HI_MID_EN | CTL_HI_MID_SEL);
        run_steps(qts, b, 0, ARRAY_SIZE(in) - 1);
        g_assert_cmpuint(count(qts, b, 0), ==, ARRAY_SIZE(in));
        for (int i = 0; i < ARRAY_SIZE(in); i++) {
            g_assert_cmphex(qtest_readl(qts, b + FIFO0DATA) & 0xfff, ==,
                            0xfff);
        }

        qtest_writel(qts, b + CONTROL, CTL_HI_MID_EN | CTL_HI_MID_SEL);
        wait_idle(qts, b);
        qtest_writel(qts, b + CONTROL, CTL_HI_MID_EN);
        qtest_writel(qts, b + CONTROL, CTL_ENABLE | CTL_HI_MID_EN);
        run_steps(qts, b, 0, ARRAY_SIZE(in) - 1);
        g_assert_cmpuint(count(qts, b, 0), ==, ARRAY_SIZE(in));
        for (int i = 0; i < ARRAY_SIZE(in); i++) {
            uint32_t w = qtest_readl(qts, b + FIFO0DATA) & 0xfff;

            g_assert_cmphex(w, >=, 0x7c0);
            g_assert_cmphex(w, <=, 0x840);
        }

        qtest_writel(qts, b + CONTROL, CTL_HI_MID_EN);
        wait_idle(qts, b);
        qtest_writel(qts, b + CONTROL, 0);
        qtest_writel(qts, b + CONTROL, CTL_ENABLE);
        run_steps(qts, b, 0, ARRAY_SIZE(in) - 1);
        g_assert_cmpuint(count(qts, b, 0), ==, ARRAY_SIZE(in));
        for (int i = 0; i < ARRAY_SIZE(in); i++) {
            g_assert_cmphex(qtest_readl(qts, b + FIFO0DATA) & 0xfff, ==,
                            in[i].v);
        }
        qtest_writel(qts, b + CONTROL, 0);
    }
    qtest_quit(qts);
}

#define KICK(ctrl, part)    ((ctrl) + (part) * 0x4000ULL + 0x1008)
#define WKUP_CTRL           0x43000000ULL
#define MCU_CTRL            0x40f00000ULL
#define DBOUNCE_CFG(k)      (0x43004084ULL + 4 * ((k) - 1))
/* MCU_ADCn_AIN0's pad: WKUP_PADCONFIG_(77 + 8 n), data sheet Table 5-1 */
#define AIN0_PAD(n)         (0x4301c000ULL + 4 * (77 + 8 * (n)))
#define PAD_DEBOUNCE(k)     ((uint32_t)(k) << 11)
#define MCU_ADC_CTRL(n)     (0x40f040b0ULL + 4 * (n))
/* DB_CFG 1, Table 5-10 GPIO case: 64 cycles of 32.768 kHz (1.95 ms) */
#define DB1_NS              1953125

static void kick_unlock(QTestState *qts, uint64_t ctrl, int part)
{
    qtest_writel(qts, KICK(ctrl, part), 0x68ef3490);
    qtest_writel(qts, KICK(ctrl, part) + 4, 0xd172bc5a);
}

static void ext_trigger(QTestState *qts, int pin, int level)
{
    qtest_set_irq_in(qts, "/machine/soc", "mcu-adc-ext-trigger", pin, level);
}

/*
 * TRM SPRUJ52E 5.1.2.15 Note: the ADC trigger inputs debounce through the
 * PADCONFIG of ADCx_AIN0 (DEBOUNCE_SEL k, DBOUNCE_CFGk, Table 5-10). Both
 * ADCs on MCU_ADC_EXT_TRIGGER0 (TRIG_SEL 0), a HW continuous step each:
 * with ADC0's AIN0 pad at DEBOUNCE_SEL 1 (DB_CFG 1, 1.95 ms) and ADC1's
 * at 0, a rising edge reaches ADC1 at once and ADC0 only once it has held
 * for the period; a low glitch shorter than the period never makes a
 * second rising edge at ADC0, a high one shorter than it no first one;
 * DEBOUNCE_SEL back to 0 lets the next edge through at once. ADC1's own
 * AIN0 pad then debounces ADC1 alone.
 */
static void test_trig_debounce(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_clock_step(qts, SETTLE_NS);
    kick_unlock(qts, WKUP_CTRL, 7);     /* the pads */
    kick_unlock(qts, WKUP_CTRL, 1);     /* DBOUNCE_CFGk */
    kick_unlock(qts, MCU_CTRL, 1);      /* MCU_ADCn_CTRL */
    qtest_writel(qts, MCU_ADC_CTRL(1), 0);          /* ADC1 TRIG_SEL 0 */
    qtest_writel(qts, DBOUNCE_CFG(1), 1);
    g_assert_cmphex(qtest_readl(qts, DBOUNCE_CFG(1)), ==, 1);
    qtest_writel(qts, AIN0_PAD(0), PAD_DEBOUNCE(1));
    g_assert_cmphex(qtest_readl(qts, AIN0_PAD(0)) & PAD_DEBOUNCE(7), ==,
                    PAD_DEBOUNCE(1));
    for (int n = 0; n < 2; n++) {
        uint64_t b = n ? ADC1 : ADC0;

        qtest_writel(qts, b + CONTROL, CTL_ENABLE | CTL_HW_MAP);
        qtest_writel(qts, b + STEPCONFIG(0),
                     CFG_INM_REFN | CFG_INP(0) | CFG_HW_CONT);
        qtest_writel(qts, b + STEPENABLE, STEP_BIT(0));
    }
    ext_trigger(qts, 0, 0);
    qtest_clock_step(qts, 10000);
    g_assert_cmpuint(count(qts, ADC0, 0), ==, 0);
    g_assert_cmpuint(count(qts, ADC1, 0), ==, 0);

    /* the edge: ADC1 at once, ADC0 after the period */
    ext_trigger(qts, 0, 1);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(count(qts, ADC1, 0), ==, 1);
    g_assert_cmpuint(count(qts, ADC0, 0), ==, 0);
    qtest_clock_step(qts, DB1_NS - 100000 - 1);
    g_assert_cmpuint(count(qts, ADC0, 0), ==, 0);
    qtest_clock_step(qts, 1 + 100000);
    g_assert_cmpuint(count(qts, ADC0, 0), ==, 1);

    /* a low glitch of 1 ms: no new rising edge at ADC0 (ADC1 sees it) */
    ext_trigger(qts, 0, 0);
    qtest_clock_step(qts, 1000000);
    ext_trigger(qts, 0, 1);
    qtest_clock_step(qts, 3 * DB1_NS);
    g_assert_cmpuint(count(qts, ADC0, 0), ==, 1);
    g_assert_cmpuint(count(qts, ADC1, 0), ==, 2);

    /* low for longer than the period, then a high glitch of 1 ms */
    ext_trigger(qts, 0, 0);
    qtest_clock_step(qts, 3 * DB1_NS);
    ext_trigger(qts, 0, 1);
    qtest_clock_step(qts, 1000000);
    ext_trigger(qts, 0, 0);
    qtest_clock_step(qts, 3 * DB1_NS);
    g_assert_cmpuint(count(qts, ADC0, 0), ==, 1);
    g_assert_cmpuint(count(qts, ADC1, 0), ==, 3);

    /* DEBOUNCE_SEL 0 on ADC0's pad, 1 on ADC1's: the roles swap */
    qtest_writel(qts, AIN0_PAD(0), 0);
    qtest_writel(qts, AIN0_PAD(1), PAD_DEBOUNCE(1));
    ext_trigger(qts, 0, 1);
    qtest_clock_step(qts, 100000);
    g_assert_cmpuint(count(qts, ADC0, 0), ==, 2);
    g_assert_cmpuint(count(qts, ADC1, 0), ==, 3);
    qtest_clock_step(qts, DB1_NS);
    g_assert_cmpuint(count(qts, ADC1, 0), ==, 4);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-adc-behav/dma-events", test_dma_events);
    qtest_add_func("/j784s4-adc-behav/doc-hw-event-once",
                   test_doc_hw_event_once);
    qtest_add_func("/j784s4-adc-behav/doc-avg-delays", test_doc_avg_delays);
    qtest_add_func("/j784s4-adc-behav/doc-debug-no-start",
                   test_doc_debug_no_start);
    qtest_add_func("/j784s4-adc-behav/doc-continuous-restart",
                   test_doc_continuous_restart);
    qtest_add_func("/j784s4-adc-behav/doc-stepenable-disabled",
                   test_doc_stepenable_disabled);
    qtest_add_func("/j784s4-adc-behav/doc-diff-any-pair",
                   test_doc_diff_any_pair);
    qtest_add_func("/j784s4-adc-behav/doc-debug-exit", test_doc_debug_exit);
    qtest_add_func("/j784s4-adc-behav/doc-irqstatus-enabled",
                   test_doc_irqstatus_enabled);
    qtest_add_func("/j784s4-adc-behav/doc-range-global",
                   test_doc_range_global);
    qtest_add_func("/j784s4-adc-behav/trig-debounce", test_trig_debounce);
    qtest_add_func("/j784s4-adc-behav/doc-debug-all-inputs",
                   test_doc_debug_all_inputs);
    return g_test_run();
}
