/*
 * QTests for the J784S4 MCU ADC (ti-k3-adc) and its PDMA's PSI-L threads
 * (ti-k3-pdma: TISCI RM_PSIL_PAIR/UNPAIR), and the main UDMAP as an
 * RM_IRQ_SET event source, on the j784s4-evm machine
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Expected values: the register spreadsheet's MCU_ADC0 sheet (resets),
 * TI's Linux 11.02.18 drivers/iio/adc/ti_am335x_adc.c (the step and FIFO1
 * use), k3-psil-j784s4.c (ADC threads 0x7400-0x7403, McASP 0xc400; 0x4a80
 * is unassigned there) and k3-udma.c (a TR-mode rchan's event index 0x400 + rchan);
 * the PSI-L pairs are the ones TI's Linux sent. TISCI as in
 * ti-k3-navss-test.c: host 12 writes secure proxy thread 13, reads 11.
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define SP_TARGET(t)        (0x32c00000ULL + (t) * 0x1000)
#define SP_RT(t)            (0x32400000ULL + (t) * 0x1000)
#define TISCI_RX            11
#define TISCI_TX            13
#define HOST_A72_2          12
#define MSG_BYTES           60
#define AOP                 (1U << 1)
#define ACK                 (1U << 1)
#define RM_IRQ_SET          0x1000
#define RM_IRQ_RELEASE      0x1001
#define PSIL_PAIR           0x1280
#define PSIL_UNPAIR         0x1281
#define NAVSS_DEV           280
#define DEV_UDMAP           319
#define DEV_INTA            321
#define GIC_PATH            "/machine/soc/gic"

#define ADC0                0x40200000ULL
#define ADC1                0x40210000ULL
#define ADC0_SPI            860
#define ADC1_SPI            861
#define REVISION            0x000
#define IRQ_STATUS_RAW      0x024
#define IRQ_STATUS          0x028
#define IRQ_ENABLE_SET      0x02c
#define IRQ_ENABLE_CLR      0x030
#define DMAENABLE_SET       0x038
#define DMAENABLE_CLR       0x03c
#define CONTROL             0x040
#define SEQ_STAT            0x044
#define MISC                0x050
#define STEPENABLE          0x054
#define STEPCONFIG(j)       (0x064 + 8 * (j))
#define STEPDELAY(j)        (0x068 + 8 * (j))
#define FIFO0WC             0x0e4
#define FIFO1WC             0x0f0
#define FIFO1THR            0x0f4
#define FIFO0DATA           0x100
#define FIFO_DMA_DATA0      0x8100
#define FIFO_DMA_DATA1      0x8200
#define FIFO1DATA           0x200

#define IRQ_EOS             (1U << 1)
#define IRQ_FIFO1THRS       (1U << 5)
#define IRQ_FIFO1UNFL       (1U << 7)

typedef struct Msg {
    uint8_t b[MSG_BYTES];
} Msg;

static Msg msg(uint16_t type)
{
    static uint8_t seq;
    Msg m = { { 0 } };

    stw_le_p(&m.b[0], type);
    m.b[2] = HOST_A72_2;
    m.b[3] = ++seq;
    stl_le_p(&m.b[4], AOP);
    return m;
}

static bool xfer(QTestState *qts, const Msg *req)
{
    Msg resp;

    for (int i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, SP_TARGET(TISCI_TX) + 4 + 4 * i,
                     ldl_le_p(&req->b[4 * i]));
    }
    for (int i = 0; i < 100; i++) {
        if (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
            break;
        }
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff, >, 0);
    for (int i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&resp.b[4 * i],
                 qtest_readl(qts, SP_TARGET(TISCI_RX) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&resp.b[0]), ==, lduw_le_p(&req->b[0]));
    g_assert_cmpuint(resp.b[3], ==, req->b[3]);
    return ldl_le_p(&resp.b[4]) & ACK;
}

/*
 * The FIFO RAMs' zeroing after reset (TRM 12.1.1.3.4): 512 SMPL_CLK
 * cycles in the model, 8533 ns at 60 MHz; MEM_INIT_DONE after it.
 */
#define MEM_INIT_NS         8534

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_clock_step(qts, MEM_INIT_NS);
    while (qtest_readl(qts, SP_RT(TISCI_RX)) & 0xff) {
        qtest_readl(qts, SP_TARGET(TISCI_RX) + 0x3c);
    }
    qtest_irq_intercept_in(qts, GIC_PATH);
    return qts;
}

static bool psil(QTestState *qts, uint16_t type, uint32_t src, uint32_t dst)
{
    Msg m = msg(type);

    stl_le_p(&m.b[8], NAVSS_DEV);
    stl_le_p(&m.b[12], src);
    stl_le_p(&m.b[16], dst);
    return xfer(qts, &m);
}

/* struct ti_sci_msg_req_manage_irq, the event-map form (valid 0x3c) */
static bool event_map(QTestState *qts, uint16_t type, uint16_t src_id,
                      uint16_t index, uint16_t vint, uint16_t gevt,
                      uint8_t bit)
{
    Msg m = msg(type);

    stl_le_p(&m.b[8], 0x3c);
    stw_le_p(&m.b[12], src_id);
    stw_le_p(&m.b[14], index);
    stw_le_p(&m.b[20], DEV_INTA);
    stw_le_p(&m.b[22], vint);
    stw_le_p(&m.b[24], gevt);
    m.b[26] = bit;
    m.b[27] = 0xff;
    return xfer(qts, &m);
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

/* What TI's Linux sent (and the model NAKed before the PDMA existed). */
static void test_psil_pair(void)
{
    QTestState *qts = start();

    /* ADC0 FIFO1 to rchan 5: ACK; the same pair again: ACK. */
    g_assert_true(psil(qts, PSIL_PAIR, 0x7401, 0x9005));
    g_assert_true(psil(qts, PSIL_PAIR, 0x7401, 0x9005));
    /* One peer per thread: 0x7401 elsewhere, or rchan 5 to 0x7403. */
    g_assert_false(psil(qts, PSIL_PAIR, 0x7401, 0x9006));
    g_assert_false(psil(qts, PSIL_PAIR, 0x7403, 0x9005));
    g_assert_true(psil(qts, PSIL_PAIR, 0x7403, 0x9006));
    /* No destination threads on MCU_PDMA3; 0x7404 is past it. */
    g_assert_false(psil(qts, PSIL_PAIR, 0x1005, 0xf400));
    g_assert_false(psil(qts, PSIL_PAIR, 0x7404, 0x9007));
    /* A thread no model registers (0x4a80): still NAK. */
    g_assert_false(psil(qts, PSIL_PAIR, 0x4a80, 0x9007));
    /* McASP0's TX thread, TI Linux's pair: ACK (its CFG port is modelled) */
    g_assert_true(psil(qts, PSIL_PAIR, 0x101d, 0xc400));
    g_assert_true(psil(qts, PSIL_UNPAIR, 0x101d, 0xc400));
    /* UNPAIR: ACK once, then NAK; then the thread pairs anew. */
    g_assert_true(psil(qts, PSIL_UNPAIR, 0x7401, 0x9005));
    g_assert_false(psil(qts, PSIL_UNPAIR, 0x7401, 0x9005));
    g_assert_true(psil(qts, PSIL_PAIR, 0x7401, 0x9007));
    g_assert_true(psil(qts, PSIL_UNPAIR, 0x7401, 0x9007));
    g_assert_true(psil(qts, PSIL_UNPAIR, 0x7403, 0x9006));
    qtest_quit(qts);
}

/* The UDMAP's TR event of rchan 5 (Linux's irq_udma_idx 0x400 + 5). */
static void test_udmap_event(void)
{
    QTestState *qts = start();

    g_assert_true(event_map(qts, RM_IRQ_SET, DEV_UDMAP, 0x405, 56, 60, 3));
    /* One event per source; another event index takes the next. */
    g_assert_false(event_map(qts, RM_IRQ_SET, DEV_UDMAP, 0x405, 56, 61, 4));
    g_assert_true(event_map(qts, RM_IRQ_SET, DEV_UDMAP, 0x406, 56, 61, 4));
    /* No channel at 0x3ff (between tchans and 0x400) or past the rchans. */
    g_assert_false(event_map(qts, RM_IRQ_SET, DEV_UDMAP, 0x3ff, 56, 62, 5));
    g_assert_false(event_map(qts, RM_IRQ_SET, DEV_UDMAP, 0x400 + 82, 56, 62,
                             5));
    /* Release: the wrong event NAKs, the right one ACKs, again NAKs. */
    g_assert_false(event_map(qts, RM_IRQ_RELEASE, DEV_UDMAP, 0x405, 56, 61,
                             3));
    g_assert_true(event_map(qts, RM_IRQ_RELEASE, DEV_UDMAP, 0x405, 56, 60, 3));
    g_assert_false(event_map(qts, RM_IRQ_RELEASE, DEV_UDMAP, 0x405, 56, 60,
                             3));
    g_assert_true(event_map(qts, RM_IRQ_RELEASE, DEV_UDMAP, 0x406, 56, 61, 4));
    qtest_quit(qts);
}

static void test_adc_resets(void)
{
    QTestState *qts = start();

    for (int i = 0; i < 2; i++) {
        uint64_t b = i ? ADC1 : ADC0;

        g_assert_cmphex(qtest_readl(qts, b + REVISION), ==, 0x69c03900);
        g_assert_cmphex(qtest_readl(qts, b + CONTROL), ==, 0x10);
        /* after the RAM init (start()); 0x20 during it: seq-stat */
        g_assert_cmphex(qtest_readl(qts, b + SEQ_STAT), ==, 0x50);
        g_assert_cmphex(qtest_readl(qts, b + STEPCONFIG(0)), ==, 0x40000);
        g_assert_cmphex(qtest_readl(qts, b + STEPCONFIG(15)), ==, 0x40000);
        g_assert_cmphex(qtest_readl(qts, b + STEPDELAY(15)), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + STEPENABLE), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + FIFO1WC), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + IRQ_STATUS_RAW), ==, 0);
    }
    /* REVISION is read-only; DMAENABLE set/clear. */
    qtest_writel(qts, ADC0 + REVISION, 0);
    g_assert_cmphex(qtest_readl(qts, ADC0 + REVISION), ==, 0x69c03900);
    qtest_writel(qts, ADC0 + DMAENABLE_SET, 0x3);
    qtest_writel(qts, ADC0 + DMAENABLE_CLR, 0x1);
    g_assert_cmphex(qtest_readl(qts, ADC0 + DMAENABLE_SET), ==, 0x2);
    /*
     * MISC (sheet MCU_ADC0 ADC12_MISC, reset 0): AFE_SPARE_IN [3:0] R/W,
     * AFE_SPARE_OUT [11:8] R (no spare AFE signal comes back: 0), the
     * reserved bits read 0.
     */
    for (int i = 0; i < 2; i++) {
        uint64_t b = i ? ADC1 : ADC0;

        g_assert_cmphex(qtest_readl(qts, b + MISC), ==, 0);
        qtest_writel(qts, b + MISC, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + MISC), ==, 0xf);
        qtest_writel(qts, b + MISC, 0x5a5);
        g_assert_cmphex(qtest_readl(qts, b + MISC), ==, 0x5);
    }
    qtest_quit(qts);
}

#define IRQ_EOC_MISSING     (1U << 0)
#define IRQ_FIFO0THRS       (1U << 2)
#define IRQ_FIFO0OVFL       (1U << 3)
#define IRQ_OUTOFRANGE      (1U << 8)
#define RANGE               0x048
#define FIFO0THR            0x0e8
#define FIFO1DMAREQ         0x0f8
#define CTL_ENABLE          (1U << 0)
#define CTL_STEP_ID         (1U << 1)
#define CTL_PD              (1U << 4)
#define CTL_HW_MAP          (1U << 8)
#define CTL_HW_PREEMPT      (1U << 9)
#define CTL_HI_MID_EN       (1U << 10)
#define CTL_HI_MID_SEL      (1U << 11)
/* STEPCONFIG fields (sheet MCU_ADC0 STEPCONTROL_CONFIG_j) */
#define CFG_INP(n)          ((uint32_t)(n) << 19)
#define CFG_INM(n)          ((uint32_t)(n) << 15)
#define CFG_SE              CFG_INM(8)          /* INM = REFN */
#define CFG_FIFO1           (1U << 26)
#define CFG_DIFF            (1U << 25)
#define CFG_RANGECHK        (1U << 27)
#define CFG_AVG(n)          ((uint32_t)(n) << 2)
#define CFG_CONT            1U
#define CFG_HW              2U
#define STEP_BIT(j)         (1U << ((j) + 1))
/* 15 SMPL_CLK cycles at 60 MHz: one sample, no delays (TRM 12.1.1.3.2) */
#define T_STEP              250
#define MCU_CTRL            0x40f00000ULL
#define MCU_ADC0_CTRL       (MCU_CTRL + 0x40b0)
#define MCU_ADC1_CTRL       (MCU_CTRL + 0x40b4)
#define SOC_PATH            "/machine/soc"

static void ext_trigger(QTestState *qts, int pin, int level)
{
    qtest_set_irq_in(qts, SOC_PATH, "mcu-adc-ext-trigger", pin, level);
}

static void trigger_edge(QTestState *qts, int pin)
{
    ext_trigger(qts, pin, 0);
    ext_trigger(qts, pin, 1);
}

/*
 * TI's Linux's raw read (tiadc_read_raw()) on ADC0 AIN3 and ADC1 AIN7,
 * in simulated time: a step of no delays and no averaging takes 15
 * SMPL_CLK cycles (TRM SPRUJ52E 12.1.1.3.2), 250 ns at 60 MHz.
 */
static void test_adc_oneshot(void)
{
    QTestState *qts = start();
    /* STEPCONFIG_FIFO1 | INP | INM_ADCREFM | RFP_VREFP | RFM_VREFN */
    uint32_t cfg = (1U << 26) | (8U << 15) | (3U << 12) | (3U << 23);

    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch3", 0x5a5);
    qom_set_uint(qts, "/machine/soc/mcu-adc1", "adc-ch7", 0xfff);
    /* Linux's tscadc probe: STEPID, then SSENB (MODULE_ENABLE). */
    qtest_writel(qts, ADC0 + CONTROL, 0x6);
    qtest_writel(qts, ADC0 + CONTROL, 0x7);
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT), ==, 0x50);
    qtest_writel(qts, ADC0 + STEPCONFIG(2), cfg | (3U << 19));
    qtest_writel(qts, ADC0 + FIFO1THR, 0);
    qtest_writel(qts, ADC0 + IRQ_ENABLE_SET, IRQ_FIFO1THRS);
    g_assert_false(qtest_get_irq(qts, ADC0_SPI));
    /* Step 2 is STEPENABLE bit 3: it runs (FSM_BUSY, GPADC_BUSY, step 2) */
    qtest_writel(qts, ADC0 + STEPENABLE, 1U << 3);
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT), ==, 0x162);
    g_assert_cmphex(qtest_readl(qts, ADC0 + STEPENABLE), ==, 1U << 3);
    qtest_clock_step(qts, T_STEP - 1);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO1WC), ==, 0);
    g_assert_false(qtest_get_irq(qts, ADC0_SPI));
    qtest_clock_step(qts, 1);
    /* a one-shot step clears itself */
    g_assert_cmphex(qtest_readl(qts, ADC0 + STEPENABLE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT), ==, 0x50);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO1WC), ==, 1);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ADC0 + IRQ_STATUS_RAW), ==,
                    IRQ_EOS | IRQ_FIFO1THRS);
    g_assert_cmphex(qtest_readl(qts, ADC0 + IRQ_STATUS), ==, IRQ_FIFO1THRS);
    g_assert_true(qtest_get_irq(qts, ADC0_SPI));
    /* The word: step id 2 in 19:16, the value in 11:0. */
    g_assert_cmphex(qtest_readl(qts, ADC0 + FIFO1DATA), ==, 0x205a5);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO1WC), ==, 0);
    /* An empty FIFO reads 0 and flags underflow (not enabled: no irq). */
    g_assert_cmphex(qtest_readl(qts, ADC0 + FIFO1DATA), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ADC0 + IRQ_STATUS_RAW) & IRQ_FIFO1UNFL,
                    ==, IRQ_FIFO1UNFL);
    qtest_writel(qts, ADC0 + IRQ_STATUS, IRQ_FIFO1THRS);
    g_assert_false(qtest_get_irq(qts, ADC0_SPI));
    qtest_writel(qts, ADC0 + IRQ_ENABLE_CLR, IRQ_FIFO1THRS);

    /* ADC1, no step id, FIFO0, its own SPI; disabled ADC samples nothing. */
    qtest_writel(qts, ADC1 + STEPCONFIG(0), (7U << 19) | (8U << 15));
    qtest_writel(qts, ADC1 + STEPENABLE, 1U << 1);
    qtest_clock_step(qts, 10 * T_STEP);
    g_assert_cmpuint(qtest_readl(qts, ADC1 + FIFO0WC), ==, 0);
    qtest_writel(qts, ADC1 + IRQ_ENABLE_SET, IRQ_EOS);
    qtest_writel(qts, ADC1 + CONTROL, 0x1);
    qtest_clock_step(qts, T_STEP);
    g_assert_cmpuint(qtest_readl(qts, ADC1 + FIFO0WC), ==, 1);
    g_assert_cmphex(qtest_readl(qts, ADC1 + FIFO0DATA), ==, 0xfff);
    g_assert_true(qtest_get_irq(qts, ADC1_SPI));
    g_assert_false(qtest_get_irq(qts, ADC0_SPI));
    qtest_quit(qts);
}

/*
 * Step timing (TRM 12.1.1.3.1.3, 12.1.1.3.2, 12.1.1.3.1.2.3): OPENDELAY
 * once, then per sample SAMPLEDELAY + 2 acquisition + 13 conversion
 * cycles. TI's Linux's defaults (open delay 0x98, sample delay 0, 16
 * averages): 152 + 16 * 15 = 392 cycles, 6533 ns at 60 MHz. Steps follow
 * each other in step order, ENDOFSEQUENCE after the last.
 */
static void test_adc_timing(void)
{
    QTestState *qts = start();

    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch0", 0x123);
    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch1", 0x456);
    qtest_writel(qts, ADC0 + CONTROL, CTL_ENABLE | CTL_STEP_ID);
    qtest_writel(qts, ADC0 + STEPCONFIG(0), CFG_SE | CFG_INP(0) | CFG_AVG(4));
    qtest_writel(qts, ADC0 + STEPDELAY(0), 0x98);
    qtest_writel(qts, ADC0 + STEPENABLE, STEP_BIT(0));
    /* GPADC_BUSY only after the open delay (152 cycles, 2533 ns) */
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT), ==, 0x60);
    qtest_clock_step(qts, 2533);
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT), ==, 0x160);
    qtest_clock_step(qts, 6532 - 2533);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 1);
    g_assert_cmphex(qtest_readl(qts, ADC0 + FIFO0DATA), ==, 0x123);

    /* SAMPLEDELAY 10: (10 + 15) cycles a sample; steps 3 then 5 */
    qtest_writel(qts, ADC0 + STEPCONFIG(3), CFG_SE | CFG_INP(1));
    qtest_writel(qts, ADC0 + STEPDELAY(3), 10U << 24);
    qtest_writel(qts, ADC0 + STEPCONFIG(5), CFG_SE | CFG_INP(0));
    qtest_writel(qts, ADC0 + IRQ_STATUS, 0x1ff);
    qtest_writel(qts, ADC0 + STEPENABLE, STEP_BIT(3) | STEP_BIT(5));
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT), ==, 0x163);
    qtest_clock_step(qts, 416);                 /* 25 cycles: 416.67 ns */
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 1);
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT), ==, 0x165);
    /* FIFO0THRESHOLD 0: the first word raised FIFO0_THRESHOLD already */
    g_assert_cmphex(qtest_readl(qts, ADC0 + IRQ_STATUS_RAW) & IRQ_EOS, ==, 0);
    qtest_clock_step(qts, T_STEP);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 2);
    g_assert_cmphex(qtest_readl(qts, ADC0 + IRQ_STATUS_RAW) & IRQ_EOS, ==,
                    IRQ_EOS);
    g_assert_cmphex(qtest_readl(qts, ADC0 + FIFO0DATA), ==, 0x30456);
    g_assert_cmphex(qtest_readl(qts, ADC0 + FIFO0DATA), ==, 0x50123);
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT), ==, 0x50);
    qtest_quit(qts);
}

/*
 * Averaging (TRM 12.1.1.3.1.2.3): the samples are taken back to back,
 * each at the end of its acquisition, and their mean stored. Two samples:
 * acquisitions end at 2 and 17 cycles (33 and 283 ns), the step at 30.
 */
static void test_adc_average(void)
{
    QTestState *qts = start();

    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch6", 100);
    qtest_writel(qts, ADC0 + CONTROL, CTL_ENABLE);
    qtest_writel(qts, ADC0 + STEPCONFIG(0), CFG_SE | CFG_INP(6) | CFG_AVG(1));
    qtest_writel(qts, ADC0 + STEPENABLE, STEP_BIT(0));
    qtest_clock_step(qts, 100);
    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch6", 301);
    qtest_clock_step(qts, 399);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readl(qts, ADC0 + FIFO0DATA), ==, 200);
    /* 16 samples of a steady input give the input */
    qtest_writel(qts, ADC0 + STEPCONFIG(0), CFG_SE | CFG_INP(6) | CFG_AVG(4));
    qtest_writel(qts, ADC0 + STEPENABLE, STEP_BIT(0));
    qtest_clock_step(qts, 16 * T_STEP);
    g_assert_cmphex(qtest_readl(qts, ADC0 + FIFO0DATA), ==, 301);
    qtest_quit(qts);
}

/*
 * Continuous mode (TRM 12.1.1.3.1, 12.1.1.3.1.2.1): the walk repeats while
 * a continuous step stays enabled; THRESHOLD + 1 words raise FIFO0THRS;
 * a full FIFO overflows and takes no more words until the ADC is
 * disabled (12.1.1.3.1.4); disabling stops after the current step and
 * resets the FIFO pointers (12.1.1.3.3.1). A long run (10 s simulated) at
 * 4 MSPS must not take long either.
 */
static void test_adc_continuous(void)
{
    QTestState *qts = start();
    gint64 t0;

    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch2", 0x222);
    qtest_writel(qts, ADC0 + CONTROL, CTL_ENABLE);
    qtest_writel(qts, ADC0 + FIFO0THR, 9);
    qtest_writel(qts, ADC0 + IRQ_ENABLE_SET, IRQ_FIFO0THRS);
    qtest_writel(qts, ADC0 + STEPCONFIG(4), CFG_SE | CFG_INP(2) | CFG_CONT);
    qtest_writel(qts, ADC0 + STEPENABLE, STEP_BIT(4));
    qtest_clock_step(qts, 10 * T_STEP - 1);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 9);
    g_assert_false(qtest_get_irq(qts, ADC0_SPI));
    qtest_clock_step(qts, 1);
    g_assert_true(qtest_get_irq(qts, ADC0_SPI));
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 10);
    g_assert_cmphex(qtest_readl(qts, ADC0 + IRQ_STATUS_RAW), ==,
                    IRQ_EOS | IRQ_FIFO0THRS);
    g_assert_cmphex(qtest_readl(qts, ADC0 + STEPENABLE), ==, STEP_BIT(4));
    /* to 256 words, then the overflow */
    qtest_clock_step(qts, 246 * T_STEP);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 256);
    g_assert_cmphex(qtest_readl(qts, ADC0 + IRQ_STATUS_RAW) & IRQ_FIFO0OVFL,
                    ==, 0);
    qtest_clock_step(qts, T_STEP);
    g_assert_cmphex(qtest_readl(qts, ADC0 + IRQ_STATUS_RAW) & IRQ_FIFO0OVFL,
                    ==, IRQ_FIFO0OVFL);
    /* no recovery: a read makes room, still no word comes in */
    g_assert_cmphex(qtest_readl(qts, ADC0 + FIFO0DATA), ==, 0x222);
    t0 = g_get_monotonic_time();
    qtest_clock_step(qts, 10000000000LL);  /* 10 s */
    g_assert_cmpint(g_get_monotonic_time() - t0, <, 2 * G_USEC_PER_SEC);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 255);
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT) & 0x3f, ==, 0x24);
    /* disable: after the current step, idle, FIFO emptied */
    qtest_writel(qts, ADC0 + CONTROL, 0);
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT) & 0x3f, ==, 0x24);
    qtest_clock_step(qts, T_STEP);
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT), ==, 0x50);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 0);
    /* enabled again, the step (still enabled) runs on, words come in */
    qtest_writel(qts, ADC0 + IRQ_STATUS, 0x1ff);
    qtest_writel(qts, ADC0 + CONTROL, CTL_ENABLE);
    qtest_clock_step(qts, 3 * T_STEP);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 3);
    /* clearing the step: the walk in progress ends, then idle */
    qtest_writel(qts, ADC0 + STEPENABLE, 0);
    qtest_clock_step(qts, T_STEP);
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT), ==, 0x50);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 4);
    qtest_quit(qts);
}

/*
 * HW-enabled steps (TRM 12.1.1.3.1.2.2, 5.5.1.3): a rising edge of the
 * trigger MCU_CTRL_MMR0 MCU_ADCn_CTRL TRIG_SEL selects runs the enabled
 * HW steps once, also continuous ones, with CONTROL.HW_MAP set. ADC0's
 * TRIG_SEL resets to 0 (EXT_TRIGGER0), ADC1's to 1 (sheet 76).
 */
static void test_adc_hw_trigger(void)
{
    QTestState *qts = start();

    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch5", 0x555);
    qom_set_uint(qts, "/machine/soc/mcu-adc1", "adc-ch5", 0x515);
    g_assert_cmphex(qtest_readl(qts, MCU_ADC0_CTRL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_ADC1_CTRL), ==, 1);
    qtest_writel(qts, ADC0 + CONTROL, CTL_ENABLE | CTL_HW_MAP);
    qtest_writel(qts, ADC0 + STEPCONFIG(3), CFG_SE | CFG_INP(5) | CFG_HW);
    qtest_writel(qts, ADC0 + STEPENABLE, STEP_BIT(3));
    qtest_clock_step(qts, 4 * T_STEP);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT), ==, 0x50);
    trigger_edge(qts, 1);                       /* not ADC0's */
    qtest_clock_step(qts, 4 * T_STEP);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 0);
    trigger_edge(qts, 0);
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT), ==, 0x163);
    qtest_clock_step(qts, T_STEP);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 1);
    g_assert_cmphex(qtest_readl(qts, ADC0 + FIFO0DATA), ==, 0x555);
    g_assert_cmphex(qtest_readl(qts, ADC0 + STEPENABLE), ==, 0);
    /* FIFO0_THRESHOLD too: one word over FIFO0THRESHOLD 0 */
    g_assert_cmphex(qtest_readl(qts, ADC0 + IRQ_STATUS_RAW) & ~IRQ_FIFO0THRS,
                    ==, IRQ_EOS);
    /* HW_MAP clear: events are not taken */
    qtest_writel(qts, ADC0 + CONTROL, CTL_ENABLE);
    qtest_writel(qts, ADC0 + STEPENABLE, STEP_BIT(3));
    trigger_edge(qts, 0);
    qtest_clock_step(qts, 4 * T_STEP);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 0);

    /* ADC1: HW continuous runs once per event, on EXT_TRIGGER1 */
    qtest_writel(qts, ADC1 + CONTROL, CTL_ENABLE | CTL_HW_MAP);
    qtest_writel(qts, ADC1 + STEPCONFIG(0),
                 CFG_SE | CFG_INP(5) | CFG_HW | CFG_CONT);
    qtest_writel(qts, ADC1 + STEPENABLE, STEP_BIT(0));
    trigger_edge(qts, 1);
    qtest_clock_step(qts, 4 * T_STEP);
    g_assert_cmpuint(qtest_readl(qts, ADC1 + FIFO0WC), ==, 1);
    g_assert_cmphex(qtest_readl(qts, ADC1 + STEPENABLE), ==, STEP_BIT(0));
    trigger_edge(qts, 1);
    qtest_clock_step(qts, 4 * T_STEP);
    g_assert_cmpuint(qtest_readl(qts, ADC1 + FIFO0WC), ==, 2);
    /* TRIG_SEL 0 for ADC1 (partition 1 unlocked first) */
    qtest_writel(qts, MCU_CTRL + 0x5008, 0x68ef3490);
    qtest_writel(qts, MCU_CTRL + 0x500c, 0xd172bc5a);
    qtest_writel(qts, MCU_ADC1_CTRL, 0);
    g_assert_cmphex(qtest_readl(qts, MCU_ADC1_CTRL), ==, 0);
    trigger_edge(qts, 1);
    qtest_clock_step(qts, 4 * T_STEP);
    g_assert_cmpuint(qtest_readl(qts, ADC1 + FIFO0WC), ==, 2);
    trigger_edge(qts, 0);
    qtest_clock_step(qts, 4 * T_STEP);
    g_assert_cmpuint(qtest_readl(qts, ADC1 + FIFO0WC), ==, 3);
    qtest_quit(qts);
}

/*
 * TRIG_SEL's timer sources (sheet 76 MCU_ADCn_CTRL, TRM 5.5.1.3): 4-7 MCU
 * timers 0-3, 8-19 timers 0-11, 24-29 MCU timers 4-9, the timers' PWM
 * outputs (the SoC's "timer-pwm" inputs: MAIN 0-19, MCU 20-29). A rising
 * edge of the selected one runs the HW steps, another timer's does not;
 * MAIN timers 12-19 reach no TRIG_SEL value (2 is the eHRPWM SOCA:
 * test_adc_epwm_soc()).
 */
static void timer_pwm(QTestState *qts, int i, int level)
{
    qtest_set_irq_in(qts, SOC_PATH, "timer-pwm", i, level);
}

static void test_adc_timer_trigger(void)
{
    static const struct {
        uint32_t sel;
        int pwm;
    } src[] = {
        { 8, 0 }, { 19, 11 }, { 4, 20 }, { 7, 23 }, { 24, 24 }, { 29, 29 },
    };
    QTestState *qts = start();
    uint32_t n = 0;

    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch5", 0x555);
    qtest_writel(qts, MCU_CTRL + 0x5008, 0x68ef3490);   /* partition 1 */
    qtest_writel(qts, MCU_CTRL + 0x500c, 0xd172bc5a);
    qtest_writel(qts, ADC0 + CONTROL, CTL_ENABLE | CTL_HW_MAP);
    qtest_writel(qts, ADC0 + STEPCONFIG(3),
                 CFG_SE | CFG_INP(5) | CFG_HW | CFG_CONT);
    qtest_writel(qts, ADC0 + STEPENABLE, STEP_BIT(3));
    for (size_t k = 0; k < ARRAY_SIZE(src); k++) {
        int other = src[k].pwm ? 0 : 1;

        qtest_writel(qts, MCU_ADC0_CTRL, src[k].sel);
        g_assert_cmphex(qtest_readl(qts, MCU_ADC0_CTRL), ==, src[k].sel);
        timer_pwm(qts, other, 1);
        timer_pwm(qts, other, 0);
        qtest_clock_step(qts, 4 * T_STEP);
        g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, n);
        timer_pwm(qts, src[k].pwm, 1);
        qtest_clock_step(qts, 4 * T_STEP);
        g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, ++n);
        timer_pwm(qts, src[k].pwm, 0);
    }
    qtest_writel(qts, MCU_ADC0_CTRL, 2);
    timer_pwm(qts, 12, 1);
    timer_pwm(qts, 12, 0);
    qtest_clock_step(qts, 4 * T_STEP);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, n);
    qtest_quit(qts);
}

/*
 * TRIG_SEL 2 / 3 (sheet 76 MCU_ADCn_CTRL, TRM 5.5.13.3 "ePWM SOC
 * Outputs"): the OR of the six EPWMs' SOCA / SOCB pulses (TRM
 * 12.4.2.3.8.3); TRM 12.1.1. ADC0 on SOCA,
 * ADC1 on SOCB, each one HW continuous step: one word per pulse. Pulses
 * from ETFRC (any EPWM) and from EPWM0's counter (TBCNT = 0 every 100
 * TBCLK, 800 ns at 125 MHz, CTRL_MMR0 EPWM0_CTRL TB_CLKEN).
 */
#define EPWM(n)             (0x03000000ULL + 0x10000 * (n))
#define EPWM_TBCTL          0x00
#define EPWM_TBPRD          0x0a
#define EPWM_ETSEL          0x32
#define EPWM_ETPS           0x34
#define EPWM_ETFLG          0x36
#define EPWM_ETFRC          0x3a
#define EPWM_SOCA           (1U << 2)
#define EPWM_SOCB           (1U << 3)
#define MAIN_CTRL           0x00100000ULL

static void test_adc_epwm_soc(void)
{
    QTestState *qts = start();

    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch5", 0x555);
    qom_set_uint(qts, "/machine/soc/mcu-adc1", "adc-ch5", 0x515);
    qtest_writel(qts, MCU_CTRL + 0x5008, 0x68ef3490);   /* partition 1 */
    qtest_writel(qts, MCU_CTRL + 0x500c, 0xd172bc5a);
    qtest_writel(qts, MCU_ADC0_CTRL, 2);
    qtest_writel(qts, MCU_ADC1_CTRL, 3);
    g_assert_cmphex(qtest_readl(qts, MCU_ADC0_CTRL), ==, 2);
    g_assert_cmphex(qtest_readl(qts, MCU_ADC1_CTRL), ==, 3);
    for (int k = 0; k < 2; k++) {
        uint64_t adc = k ? ADC1 : ADC0;

        qtest_writel(qts, adc + CONTROL, CTL_ENABLE | CTL_HW_MAP);
        qtest_writel(qts, adc + STEPCONFIG(3),
                     CFG_SE | CFG_INP(5) | CFG_HW | CFG_CONT);
        qtest_writel(qts, adc + STEPENABLE, STEP_BIT(3));
    }
    /* every EPWM: SOCAPRD = SOCBPRD = 1, SOCAEN, SOCBEN (SOCxSEL 0) */
    for (int n = 0; n < 6; n++) {
        qtest_writew(qts, EPWM(n) + EPWM_ETSEL, (1 << 15) | (1 << 11));
        qtest_writew(qts, EPWM(n) + EPWM_ETPS, (1 << 12) | (1 << 8));
    }
    for (int n = 0; n < 6; n++) {
        qtest_writew(qts, EPWM(n) + EPWM_ETFRC, EPWM_SOCA);
        g_assert_cmphex(qtest_readw(qts, EPWM(n) + EPWM_ETFLG), ==,
                        EPWM_SOCA);
        qtest_clock_step(qts, 4 * T_STEP);
        g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, n + 1);
        g_assert_cmpuint(qtest_readl(qts, ADC1 + FIFO0WC), ==, n);
        qtest_writew(qts, EPWM(n) + EPWM_ETFRC, EPWM_SOCB);
        qtest_clock_step(qts, 4 * T_STEP);
        g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, n + 1);
        g_assert_cmpuint(qtest_readl(qts, ADC1 + FIFO0WC), ==, n + 1);
    }
    g_assert_cmphex(qtest_readl(qts, ADC0 + FIFO0DATA), ==, 0x555);
    g_assert_cmphex(qtest_readl(qts, ADC1 + FIFO0DATA), ==, 0x515);

    /* SOCAEN 0: no pulse, no conversion */
    qtest_writew(qts, EPWM(4) + EPWM_ETSEL, 1 << 15);
    qtest_writew(qts, EPWM(4) + EPWM_ETFRC, EPWM_SOCA);
    qtest_clock_step(qts, 4 * T_STEP);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 5);

    /* EPWM0's counter: SOCA at TBCNT = 0, up mode, TBPRD 99 */
    qtest_writel(qts, MAIN_CTRL + 0x5008, 0x68ef3490);  /* partition 1 */
    qtest_writel(qts, MAIN_CTRL + 0x500c, 0xd172bc5a);
    qtest_writel(qts, MAIN_CTRL + 0x4140, 1);           /* EPWM0 TB_CLKEN */
    qtest_writew(qts, EPWM(0) + EPWM_TBCTL, 0x000b);    /* stop, PRDLD */
    qtest_writew(qts, EPWM(0) + EPWM_TBPRD, 99);
    qtest_writew(qts, EPWM(0) + EPWM_ETSEL, (1 << 11) | (1 << 8));
    qtest_writew(qts, EPWM(0) + EPWM_TBCTL, 0x0008);    /* up */
    qtest_clock_step(qts, 800 - 8);                     /* TBCNT 99 */
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 5);
    qtest_clock_step(qts, 8 + 300);         /* zero at 800 ns, + a step */
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 6);
    qtest_clock_step(qts, 3 * 800);         /* zeros at 1600-3200 ns */
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 9);
    g_assert_cmpuint(qtest_readl(qts, ADC1 + FIFO0WC), ==, 5);
    qtest_quit(qts);
}

/*
 * HW_PREEMPT (TRM Figure 12-2): an event during a software walk runs the
 * HW steps after the current step, then the walk resumes; without it the
 * HW steps wait for the walk's end.
 */
static void test_adc_preempt(void)
{
    for (int pre = 0; pre < 2; pre++) {
        QTestState *qts = start();
        uint32_t w[3];

        qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch1", 0x111);
        qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch2", 0x222);
        qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch3", 0x333);
        qtest_writel(qts, ADC0 + CONTROL, CTL_ENABLE | CTL_STEP_ID |
                     CTL_HW_MAP | (pre ? CTL_HW_PREEMPT : 0));
        qtest_writel(qts, ADC0 + STEPCONFIG(0), CFG_SE | CFG_INP(1));
        qtest_writel(qts, ADC0 + STEPCONFIG(1), CFG_SE | CFG_INP(2));
        qtest_writel(qts, ADC0 + STEPCONFIG(2), CFG_SE | CFG_INP(3) | CFG_HW);
        qtest_writel(qts, ADC0 + STEPENABLE,
                     STEP_BIT(0) | STEP_BIT(1) | STEP_BIT(2));
        qtest_clock_step(qts, 100);
        trigger_edge(qts, 0);
        qtest_clock_step(qts, 3 * T_STEP);
        g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 3);
        for (int i = 0; i < 3; i++) {
            w[i] = qtest_readl(qts, ADC0 + FIFO0DATA);
        }
        g_assert_cmphex(w[0], ==, 0x00111);
        g_assert_cmphex(w[1], ==, pre ? 0x20333 : 0x10222);
        g_assert_cmphex(w[2], ==, pre ? 0x10222 : 0x20333);
        g_assert_cmphex(qtest_readl(qts, ADC0 + STEPENABLE), ==, 0);
        qtest_quit(qts);
    }
}

/*
 * Input selection (TRM 12.1.1.3.1.2.4-5, 12.1.1.3.2, 12.1.1.3.5):
 * differential (INP - INM) on 0..4095 with 2048 for zero; the functional
 * debug mode's REFP (full scale) and VMID (half scale); RANGE check.
 */
static void test_adc_inputs(void)
{
    QTestState *qts = start();
    static const struct {
        uint32_t ctl, cfg, word;
    } c[] = {
        { 0, CFG_DIFF | CFG_INP(0) | CFG_INM(1), 3048 },
        { 0, CFG_DIFF | CFG_INP(1) | CFG_INM(0), 1048 },
        { 0, CFG_SE | CFG_INP(8), 0 },                  /* REFN */
        { CTL_HI_MID_EN | CTL_HI_MID_SEL, CFG_SE | CFG_INP(0), 0xfff },
        { CTL_HI_MID_EN, CFG_SE | CFG_INP(0), 0x800 },
    };

    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch0", 3000);
    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch1", 1000);
    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        qtest_writel(qts, ADC0 + CONTROL, CTL_ENABLE | c[i].ctl);
        qtest_writel(qts, ADC0 + STEPCONFIG(0), c[i].cfg);
        qtest_writel(qts, ADC0 + STEPENABLE, STEP_BIT(0));
        qtest_clock_step(qts, T_STEP);
        g_assert_cmphex(qtest_readl(qts, ADC0 + FIFO0DATA), ==, c[i].word);
    }
    /* RANGE: 100..200; 1000 is out, 150 is in */
    qtest_writel(qts, ADC0 + CONTROL, CTL_ENABLE);
    qtest_writel(qts, ADC0 + RANGE, (200U << 16) | 100);
    qtest_writel(qts, ADC0 + IRQ_STATUS, 0x1ff);
    qtest_writel(qts, ADC0 + STEPCONFIG(0), CFG_SE | CFG_INP(1) |
                 CFG_RANGECHK);
    qtest_writel(qts, ADC0 + STEPENABLE, STEP_BIT(0));
    qtest_clock_step(qts, T_STEP);
    g_assert_cmphex(qtest_readl(qts, ADC0 + IRQ_STATUS_RAW) & IRQ_OUTOFRANGE,
                    ==, IRQ_OUTOFRANGE);
    qtest_writel(qts, ADC0 + IRQ_STATUS, 0x1ff);
    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch1", 150);
    qtest_writel(qts, ADC0 + STEPENABLE, STEP_BIT(0));
    qtest_clock_step(qts, T_STEP);
    g_assert_cmphex(qtest_readl(qts, ADC0 + IRQ_STATUS_RAW) & ~IRQ_FIFO0THRS,
                    ==, IRQ_EOS);
    qtest_quit(qts);
}

/* CONTROL.PD: the AFE gives no end of conversion: AFE_EOC_MISSING. */
static void test_adc_powerdown(void)
{
    QTestState *qts = start();

    qtest_writel(qts, ADC0 + IRQ_ENABLE_SET, IRQ_EOC_MISSING);
    qtest_writel(qts, ADC0 + CONTROL, CTL_ENABLE | CTL_PD);
    qtest_writel(qts, ADC0 + STEPCONFIG(0), CFG_SE | CFG_INP(0));
    qtest_writel(qts, ADC0 + STEPENABLE, STEP_BIT(0));
    qtest_clock_step(qts, T_STEP);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ADC0 + IRQ_STATUS_RAW), ==,
                    IRQ_EOC_MISSING | IRQ_EOS);
    g_assert_true(qtest_get_irq(qts, ADC0_SPI));
    qtest_quit(qts);
}

/*
 * The DMA request (TRM 12.1.1.3.3.2, sheet FIFOnDMAREQ "Number of words
 * minus 1"): "dma-req" 1 high while DMAENABLE ENABLE1 is set and FIFO1
 * holds DMAREQLEVEL + 1 words; a read of the DMA window drains it.
 */
static void test_adc_dma_req(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_out_named(qts, "/machine/soc/mcu-adc0", "dma-req");
    qtest_clock_step(qts, MEM_INIT_NS);
    qtest_writel(qts, ADC0 + CONTROL, CTL_ENABLE);
    qtest_writel(qts, ADC0 + FIFO1DMAREQ, 3);
    qtest_writel(qts, ADC0 + DMAENABLE_SET, 0x2);
    qtest_writel(qts, ADC0 + STEPCONFIG(0), CFG_SE | CFG_INP(0) | CFG_FIFO1 |
                 CFG_CONT);
    qtest_writel(qts, ADC0 + STEPENABLE, STEP_BIT(0));
    qtest_clock_step(qts, 4 * T_STEP - 1);
    g_assert_false(qtest_get_irq(qts, 1));
    qtest_clock_step(qts, 1);
    g_assert_true(qtest_get_irq(qts, 1));
    g_assert_false(qtest_get_irq(qts, 0));
    for (int i = 0; i < 4; i++) {
        qtest_readl(qts, ADC0 + FIFO_DMA_DATA1);
    }
    g_assert_false(qtest_get_irq(qts, 1));
    qtest_clock_step(qts, 4 * T_STEP);
    g_assert_true(qtest_get_irq(qts, 1));
    qtest_writel(qts, ADC0 + DMAENABLE_CLR, 0x2);
    g_assert_false(qtest_get_irq(qts, 1));
    qtest_quit(qts);
}

/*
 * SEQUENCER_STAT (TRM 12.1.1.3.4, sheet MCU_ADC0): 0x20 (the reset value:
 * FSM_BUSY, MEM_INIT_DONE 0) while the FIFO RAMs are zeroed after reset,
 * 512 SMPL_CLK cycles in the model; then 0x50 (idle, MEM_INIT_DONE) by
 * itself, also on an ADC never enabled, and after a disable. A
 * MODULE_ENABLE written during the init is held off until it ends
 * (sheet CONTROL[0]): the step then takes its 15 cycles. A system reset
 * starts the init again.
 */
static void test_adc_seq_stat(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch1", 0x321);
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT), ==, 0x20);
    qtest_writel(qts, ADC0 + STEPCONFIG(0), CFG_SE | CFG_INP(1));
    qtest_writel(qts, ADC0 + STEPENABLE, STEP_BIT(0));
    qtest_writel(qts, ADC0 + CONTROL, CTL_ENABLE);
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT), ==, 0x20);
    qtest_clock_step(qts, MEM_INIT_NS - 2);
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT), ==, 0x20);
    g_assert_cmphex(qtest_readl(qts, ADC1 + SEQ_STAT), ==, 0x20);
    qtest_clock_step(qts, 2);
    /* the held-off enable takes effect: step 0 runs, 250 ns */
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT), ==, 0x160);
    g_assert_cmphex(qtest_readl(qts, ADC1 + SEQ_STAT), ==, 0x50);
    qtest_clock_step(qts, T_STEP - 2);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 0);
    qtest_clock_step(qts, 2);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 1);
    g_assert_cmphex(qtest_readl(qts, ADC0 + FIFO0DATA), ==, 0x321);
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT), ==, 0x50);
    qtest_writel(qts, ADC0 + CONTROL, 0);
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT), ==, 0x50);
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT), ==, 0x20);
    qtest_clock_step(qts, MEM_INIT_NS);
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT), ==, 0x50);
    qtest_quit(qts);
}

/*
 * STEPENABLE written during a sequence (sheet MCU_ADC0 STEPENABLE: "the HW
 * will make sure the new settings are updated after the END_OF_SEQUENCE
 * event"): while one-shot step 1 runs (a long open delay), steps 0 and 2
 * are enabled too. The running walk ends with step 1 alone
 * (END_OF_SEQUENCE, one word); the next walk runs 0 then 2. Without the
 * latch step 2 would have followed step 1 in the first walk.
 */
static void test_adc_stepenable_latch(void)
{
    QTestState *qts = start();

    for (int j = 0; j < 3; j++) {
        qom_set_uint(qts, "/machine/soc/mcu-adc0",
                     j == 0 ? "adc-ch0" : j == 1 ? "adc-ch1" : "adc-ch2",
                     0x100 + j);
        qtest_writel(qts, ADC0 + STEPCONFIG(j), CFG_SE | CFG_INP(j));
    }
    qtest_writel(qts, ADC0 + STEPDELAY(1), 600);    /* 10 us open delay */
    qtest_writel(qts, ADC0 + CONTROL, CTL_ENABLE | CTL_STEP_ID);
    qtest_writel(qts, ADC0 + STEPENABLE, STEP_BIT(1));
    qtest_clock_step(qts, 5000);
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT) & 0x3f, ==, 0x21);
    qtest_writel(qts, ADC0 + STEPENABLE,
                 STEP_BIT(0) | STEP_BIT(1) | STEP_BIT(2));
    g_assert_cmphex(qtest_readl(qts, ADC0 + STEPENABLE), ==,
                    STEP_BIT(0) | STEP_BIT(1) | STEP_BIT(2));
    /* step 1 ends at 615 cycles = 10250 ns: its walk is over */
    qtest_clock_step(qts, 5250);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 1);
    g_assert_cmphex(qtest_readl(qts, ADC0 + IRQ_STATUS_RAW) & IRQ_EOS, ==,
                    IRQ_EOS);
    qtest_writel(qts, ADC0 + IRQ_STATUS, IRQ_EOS);
    /* the new walk: step 0 is running now, not step 2 */
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT) & 0x3f, ==, 0x20);
    g_assert_cmphex(qtest_readl(qts, ADC0 + STEPENABLE), ==,
                    STEP_BIT(0) | STEP_BIT(2));
    qtest_clock_step(qts, 2 * T_STEP);
    g_assert_cmphex(qtest_readl(qts, ADC0 + IRQ_STATUS_RAW) & IRQ_EOS, ==,
                    IRQ_EOS);
    g_assert_cmphex(qtest_readl(qts, ADC0 + FIFO0DATA), ==, 0x10101);
    g_assert_cmphex(qtest_readl(qts, ADC0 + FIFO0DATA), ==, 0x00100);
    g_assert_cmphex(qtest_readl(qts, ADC0 + FIFO0DATA), ==, 0x20102);
    g_assert_cmphex(qtest_readl(qts, ADC0 + STEPENABLE), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ADC0 + SEQ_STAT), ==, 0x50);
    qtest_quit(qts);
}

/*
 * GPI mode (TRM 5.5.1.3; sheet 76 MCU_ADCn_CTRL bit 16 GPI_MODE_EN, "tied
 * to the en_dig_test input"): the eight pins as digital inputs, read as
 * WKUP_GPIO0_71-78: low with the mode off, with it on high for a pin
 * at or above half the reference; ADC1's bit does nothing to ADC0; a
 * system reset turns the mode off.
 */
/* MCU_ADC0_AINn as WKUP_GPIO0_(71 + n) (SPRSP79D Table 5-1): IN_DATA45 */
static bool gpi(QTestState *qts, int n)
{
    return (qtest_readl(qts, 0x42110070) >> (7 + n)) & 1;
}

static void test_adc_gpi_mode(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch0", 4095);
    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch5", 2048);
    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch6", 2047);
    for (int i = 0; i < 8; i++) {
        g_assert_false(gpi(qts, i));
    }
    qtest_writel(qts, MCU_CTRL + 0x5008, 0x68ef3490);
    qtest_writel(qts, MCU_CTRL + 0x500c, 0xd172bc5a);
    qtest_writel(qts, MCU_ADC1_CTRL, 0x10001);
    g_assert_false(gpi(qts, 0));
    qtest_writel(qts, MCU_ADC0_CTRL, 0x10000);
    g_assert_cmphex(qtest_readl(qts, MCU_ADC0_CTRL), ==, 0x10000);
    for (int i = 0; i < 8; i++) {
        g_assert_cmpint(gpi(qts, i), ==, i == 0 || i == 5);
    }
    /* the pins follow their levels */
    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch0", 0);
    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch7", 3000);
    g_assert_false(gpi(qts, 0));
    g_assert_true(gpi(qts, 7));
    /* a conversion still reads the pin's analogue level (the model) */
    qtest_clock_step(qts, MEM_INIT_NS);
    qtest_writel(qts, ADC0 + CONTROL, CTL_ENABLE);
    qtest_writel(qts, ADC0 + STEPCONFIG(0), CFG_SE | CFG_INP(7));
    qtest_writel(qts, ADC0 + STEPENABLE, STEP_BIT(0));
    qtest_clock_step(qts, T_STEP);
    g_assert_cmphex(qtest_readl(qts, ADC0 + FIFO0DATA), ==, 3000);
    qtest_writel(qts, ADC0 + CONTROL, 0);
    /* mode off: all low */
    qtest_writel(qts, MCU_ADC0_CTRL, 0);
    for (int i = 0; i < 8; i++) {
        g_assert_false(gpi(qts, i));
    }
    qtest_writel(qts, MCU_ADC0_CTRL, 0x10000);
    g_assert_true(gpi(qts, 5));
    qtest_qmp_assert_success(qts, "{ 'execute': 'system_reset' }");
    qtest_qmp_eventwait(qts, "RESET");
    g_assert_cmphex(qtest_readl(qts, MCU_ADC0_CTRL), ==, 0);
    g_assert_false(gpi(qts, 5));
    qtest_quit(qts);
}

/*
 * The ADCs' interrupt at the R5F cores (appendix 001-interrupts-inputs:
 * MCU_ADCn_GEN_LEVEL_OUT_0 to MCU_R5FSS0 INTR_IN_6 / 7 and R5FSS0-2
 * INTR_IN_444 / 445), seen at the VIM's inputs: one QEMU per VIM (qtest
 * intercepts one device), the MCU core 0's with r5f=mcu0, a MAIN core's
 * with r5f=all.
 */
static void adc_r5_route(const char *machine, const char *vim, int in0)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm,%s", machine);

    qtest_irq_intercept_in(qts, vim);
    for (int n = 0; n < 2; n++) {
        uint64_t b = n ? ADC1 : ADC0;

        g_assert_false(qtest_get_irq(qts, in0 + n));
        qtest_writel(qts, b + IRQ_ENABLE_SET, IRQ_EOS);
        qtest_writel(qts, b + IRQ_STATUS_RAW, IRQ_EOS);
        g_assert_true(qtest_get_irq(qts, in0 + n));
        g_assert_false(qtest_get_irq(qts, in0 + !n));
        qtest_writel(qts, b + IRQ_STATUS, IRQ_EOS);
        g_assert_false(qtest_get_irq(qts, in0 + n));
    }
    qtest_quit(qts);
}

static void test_adc_r5_routes(void)
{
    adc_r5_route("r5f=mcu0", "/machine/soc/mcu-r5f0-vim", 6);
    adc_r5_route("r5f=all", "/machine/soc/main-r5f1-1-vim", 444);
}

/*
 * ECC error injection on the FIFO RAMs (TRM 12.1.1.3.4.1: ADC_ECC_CTRL
 * FORCE_SEC with ERROR_ONCE, ADC_ECC_ERR_CTRL1 ECC_ROW; the RAMs' read
 * enable is tied to 1, so "the ECC error occurs immediately"): through
 * the ADCSS ECC aggregator's VECTOR to RAM 0 or 1, the wrapper's ECC_CTRL
 * (0x14) with FORCE_SEC (bit 3) / FORCE_DED (bit 4), ECC_ENABLE and
 * ECC_CHECK kept as reset (187h, TRM 12.10.6.3.2), sets that RAM's SEC /
 * DED pending bit, which with its enable is MCU_ESM0 level event 10 / 11
 * (ADC0), 12 / 13 (ADC1) (appendix); CLR_ECC_SEC / CLR_ECC_DED (bits 8 /
 * 10) of the wrapper's ERR_STAT1 clear it. The model sets the pending
 * bit at once whatever ECC_ROW is.
 */
static void test_adc_ecc_inject(void)
{
    const uint64_t esm = 0x40800000ULL;

    QTestState *qts = start();

    for (int n = 0; n < 2; n++) {
        uint64_t agg = n ? 0x40708000ULL : 0x40707000ULL;

        for (int ram = 0; ram < 2; ram++) {
            for (int ded = 0; ded < 2; ded++) {
                uint32_t ev = 1U << (10 + 2 * n + ded);
                uint64_t st = agg + (ded ? 0x140 : 0x40);

                qtest_writel(qts, agg + (ded ? 0x180 : 0x80), 1U << ram);
                qtest_writel(qts, agg + 0x08, ram);
                qtest_writel(qts, agg + 0x18, 5);           /* ECC_ROW */
                g_assert_cmphex(qtest_readl(qts, st), ==, 0);
                qtest_writel(qts, agg + 0x14,
                             0x187 | 0x40 | (ded ? 0x10 : 0x08));
                g_assert_cmphex(qtest_readl(qts, st), ==, 1U << ram);
                g_assert_cmphex(qtest_readl(qts, esm + 0x400) & (0xfU << 10),
                                ==, ev);
                qtest_writel(qts, agg + 0x14, 0x187);
                /* ERR_STAT1 CLR_ECC_DED / CLR_ECC_SEC */
                qtest_writel(qts, agg + 0x20, ded ? 1U << 10 : 1U << 8);
                g_assert_cmphex(qtest_readl(qts, st), ==, 0);
                qtest_writel(qts, agg + (ded ? 0x1c0 : 0xc0), 1U << ram);
                qtest_writel(qts, esm + 0x400, 0xfU << 10);
                qtest_writel(qts, esm + 0x404, 0xfU << 10);
                g_assert_cmphex(qtest_readl(qts, esm + 0x400) & (0xfU << 10),
                                ==, 0);
            }
        }
    }
    qtest_quit(qts);
}

/*
 * ECC_ROW (TRM 12.1.1.3.4.1): with ERROR_ONCE and FORCE_N_ROW clear, a
 * FORCE_SEC on FIFO0's RAM (ADC0 aggregator RAM 0) is seen when the RAM
 * reads row ECC_ROW; its read enable is tied on, so it reads the row of
 * the FIFO's read pointer all the time (the model's reading, its
 * HW-VERIFY(adc) at ecc_wrap_row_read()): nothing while the pointer is at
 * rows 0 and 1, the SEC pending bit when a FIFO read brings it to row 2.
 * FORCE_N_ROW: the row being read, at once.
 */
static void test_adc_ecc_row(void)
{
    const uint64_t agg = 0x40707000ULL;
    const uint64_t st = agg + 0x40;             /* SEC_STATUS_REG0 */
    uint32_t cfg = (8U << 15) | (3U << 12) | (3U << 23);
    QTestState *qts = start();

    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch1", 0x123);
    qtest_writel(qts, ADC0 + CONTROL, 0x7);
    for (int j = 0; j < 3; j++) {               /* steps 0-2 to FIFO0 */
        qtest_writel(qts, ADC0 + STEPCONFIG(j), cfg | (1U << 19));
    }
    qtest_writel(qts, agg + 0x80, 1);           /* SEC_ENABLE_SET RAM 0 */
    qtest_writel(qts, agg + 0x08, 0);           /* ECC_VECTOR: RAM 0 */
    qtest_writel(qts, agg + 0x18, 2);           /* ECC_ROW 2 */
    qtest_writel(qts, agg + 0x14, 0x187 | 0x08);    /* FORCE_SEC */
    g_assert_cmphex(qtest_readl(qts, st), ==, 0);
    qtest_writel(qts, ADC0 + STEPENABLE, 0xe);
    qtest_clock_step(qts, 4 * T_STEP);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 3);
    g_assert_cmphex(qtest_readl(qts, st), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ADC0 + FIFO0DATA), ==, 0x00123);
    g_assert_cmphex(qtest_readl(qts, st), ==, 0);   /* row 1 */
    g_assert_cmphex(qtest_readl(qts, ADC0 + FIFO0DATA), ==, 0x10123);
    g_assert_cmphex(qtest_readl(qts, st), ==, 1);   /* row 2 */

    /* clear; FORCE_N_ROW: the error at once, on the row being read */
    qtest_writel(qts, agg + 0x14, 0x187);
    qtest_writel(qts, agg + 0x20, 1U << 8);     /* ERR_STAT1 CLR_ECC_SEC */
    g_assert_cmphex(qtest_readl(qts, st), ==, 0);
    qtest_writel(qts, agg + 0x18, 7);
    qtest_writel(qts, agg + 0x14, 0x187 | 0x20 | 0x08);
    g_assert_cmphex(qtest_readl(qts, st), ==, 1);
    qtest_quit(qts);
}

/*
 * The fifo_dma windows (sheet MCU_ADC0 region fifo_dma; TRM Table 10-213's
 * PDMA FIFO addresses 0x40208100/0x40208200, 0x40218100/0x40218200) pop
 * the same FIFOs as FIFO0/1DATA, word for word.
 */
static void test_adc_fifo_dma(void)
{
    QTestState *qts = start();
    uint32_t cfg = (8U << 15) | (3U << 12) | (3U << 23);

    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch1", 0x111);
    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch2", 0x222);
    qom_set_uint(qts, "/machine/soc/mcu-adc1", "adc-ch4", 0x444);
    qtest_writel(qts, ADC0 + CONTROL, 0x7);
    /* Steps 0, 1 to FIFO0 (AIN1, AIN2), step 2 to FIFO1 (AIN1). */
    qtest_writel(qts, ADC0 + STEPCONFIG(0), cfg | (1U << 19));
    qtest_writel(qts, ADC0 + STEPCONFIG(1), cfg | (2U << 19));
    qtest_writel(qts, ADC0 + STEPCONFIG(2), cfg | (1U << 19) | (1U << 26));
    qtest_writel(qts, ADC0 + STEPENABLE, 0xe);
    qtest_clock_step(qts, 3 * T_STEP);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 2);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO1WC), ==, 1);
    g_assert_cmphex(qtest_readl(qts, ADC0 + FIFO_DMA_DATA0), ==, 0x00111);
    g_assert_cmphex(qtest_readl(qts, ADC0 + FIFO0DATA), ==, 0x10222);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ADC0 + FIFO_DMA_DATA1), ==, 0x20111);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO1WC), ==, 0);
    /* Writes are ignored; ADC1's window is its own. */
    qtest_writel(qts, ADC0 + FIFO_DMA_DATA0, 0x5);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 0);
    qtest_writel(qts, ADC1 + CONTROL, 0x1);
    qtest_writel(qts, ADC1 + STEPCONFIG(5), cfg | (4U << 19));
    qtest_writel(qts, ADC1 + STEPENABLE, 1U << 6);
    qtest_clock_step(qts, T_STEP);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO0WC), ==, 0);
    g_assert_cmphex(qtest_readl(qts, ADC1 + FIFO_DMA_DATA0), ==, 0x444);
    g_assert_cmpuint(qtest_readl(qts, ADC1 + FIFO0WC), ==, 0);
    qtest_quit(qts);
}

static int count_lines(const char *log, const char *needle)
{
    int n = 0;

    for (const char *p = strstr(log, needle); p; p = strstr(p + 1, needle)) {
        n++;
    }
    return n;
}

/*
 * A TRIG_SEL value with no source in the SoC (the reserved ones) is
 * logged once per ADC; the pins (0, 1), the eHRPWM SOCA / SOCB (2, 3:
 * test_adc_epwm_soc()) and the timers' PWM outputs (4-19, 24-29:
 * test_adc_timer_trigger()) are not.
 */
static void test_adc_unimp_log(void)
{
    g_autofree char *path = NULL;
    g_autofree char *log = NULL;
    int fd = g_file_open_tmp("ti-k3-adc-log-XXXXXX", &path, NULL);
    QTestState *qts;

    g_assert(fd >= 0);
    close(fd);
    qts = qtest_initf("-machine j784s4-evm -d unimp -D %s", path);
    qtest_writel(qts, MCU_CTRL + 0x5008, 0x68ef3490);
    qtest_writel(qts, MCU_CTRL + 0x500c, 0xd172bc5a);
    qtest_writel(qts, MCU_ADC0_CTRL, 1);
    qtest_writel(qts, MCU_ADC0_CTRL, 5);
    qtest_writel(qts, MCU_ADC0_CTRL, 2);
    qtest_writel(qts, MCU_ADC0_CTRL, 9);
    qtest_writel(qts, MCU_ADC0_CTRL, 3);
    qtest_writel(qts, MCU_ADC0_CTRL, 21);
    qtest_writel(qts, MCU_ADC0_CTRL, 30);
    qtest_quit(qts);

    g_assert(g_file_get_contents(path, &log, NULL, NULL));
    unlink(path);
    g_assert_cmpint(count_lines(log, "mcu-adc0: TRIG_SEL 21 selects"), ==, 1);
    g_assert_cmpint(count_lines(log, "TRIG_SEL"), ==, 1);
}

/*
 * ADC step C, the DMA data path: ADC0 FIFO1's DMA request -> MCU_PDMA3
 * thread 0x7401 (X-Y FIFO mode, TRM 10.3.1.2.5.3.1: Y reads of X bytes
 * from 0x40208200) -> PSI-L -> main UDMAP rchan 5 in TR mode (type 10)
 * running a cyclic TR descriptor (reload 0x1ff, two type 1 TRs of one
 * period each), as TI's Linux sets it up for IIO buffered capture
 * (ti_am335x_adc.c tiadc_start_dma(), k3-udma udma_prep_dma_cyclic_tr(),
 * udma_start()): each TR's end raises rchan 5's TR event (index 0x405)
 * in the INTA; the descriptor loops; PEER_RT_EN teardown ends it with
 * the teardown-complete message in the rchan's CQ.
 */
#define RCHANRT5            0x34005000ULL
#define RT_CTL_EN           (1U << 31)
#define RT_PEER0            0x200
#define RT_PEER4            0x210
#define RT_PEER_RT_EN       0x220
#define RT_BCNT             0x408
#define RING_FIFO(r)        (0x38000000ULL + (r) * 0x1000)
#define RING_RT(r)          (0x3c000000ULL + (r) * 0x1000)
#define INTA_STATUS(v)      (0x33d00000ULL + (v) * 0x1000 + 0x10)
#define INTA_STATUS_CLR(v)  (0x33d00000ULL + (v) * 0x1000 + 0x18)
#define FDQ                 878
#define RXQ                 879
#define DMA_MEM             0x90000000ULL
#define DESC                DMA_MEM
#define BUF                 (DMA_MEM + 0x1000)

static bool ring_cfg(QTestState *qts, uint16_t ring, uint64_t base)
{
    Msg m = msg(0x1110);                /* RM_RING_CFG */

    stl_le_p(&m.b[8], 0x9f);
    stw_le_p(&m.b[12], 315);            /* main ringacc */
    stw_le_p(&m.b[14], ring);
    stl_le_p(&m.b[16], base);
    stl_le_p(&m.b[20], base >> 32);
    stl_le_p(&m.b[24], 16);
    m.b[28] = 1;                        /* MESSAGE mode */
    m.b[29] = 1;                        /* 8-byte elements */
    return xfer(qts, &m);
}

static bool rx_tr_ch_cfg(QTestState *qts, uint16_t index, uint16_t cq)
{
    Msg m = msg(0x1215);                /* RM_UDMAP_RX_CH_CFG */

    stl_le_p(&m.b[8], 0x5e1f);
    stw_le_p(&m.b[12], DEV_UDMAP);
    stw_le_p(&m.b[14], index);
    stw_le_p(&m.b[16], 4);              /* rx_fetch_size */
    stw_le_p(&m.b[18], cq);
    m.b[30] = 10;                       /* 3RDP_PBRR: TR mode */
    m.b[33] = 3;
    return xfer(qts, &m);
}

static bool rx_flow_cfg(QTestState *qts, uint16_t flow, uint16_t dest,
                        uint16_t fdq)
{
    Msg m = msg(0x1230);                /* RM_UDMAP_FLOW_CFG */

    /* dest_qnum (5), the four free queues (14-17) */
    stl_le_p(&m.b[8], (1U << 5) | (0xfU << 14));
    stw_le_p(&m.b[12], DEV_UDMAP);
    stw_le_p(&m.b[14], flow);
    stw_le_p(&m.b[22], dest);
    for (int i = 0; i < 4; i++) {
        stw_le_p(&m.b[32 + 2 * i], fdq);
    }
    return xfer(qts, &m);
}

static void wait_inta(QTestState *qts, unsigned vint, uint64_t bit)
{
    for (int i = 0; i < 100 &&
         !(qtest_readq(qts, INTA_STATUS(vint)) & bit); i++) {
        qtest_clock_step(qts, 1000);
    }
    g_assert_cmphex(qtest_readq(qts, INTA_STATUS(vint)) & bit, ==, bit);
}

static void test_adc_dma_capture(void)
{
    QTestState *qts = start();
    uint8_t d[96] = { 0 }, b[16];

    g_assert_true(ring_cfg(qts, FDQ, DMA_MEM + 0x8000));
    g_assert_true(ring_cfg(qts, RXQ, DMA_MEM + 0x9000));
    g_assert_true(rx_tr_ch_cfg(qts, 5, RXQ));
    g_assert_true(rx_flow_cfg(qts, 5, RXQ, FDQ));
    g_assert_true(psil(qts, PSIL_PAIR, 0x7401, 0x9005));
    g_assert_true(event_map(qts, RM_IRQ_SET, DEV_UDMAP, 0x405, 56, 60, 3));

    /* TR descriptor: 32-byte records, 2 TRs, reload forever */
    stl_le_p(&d[0], (3U << 30) | (0x1ffU << 20) | 1);
    stl_le_p(&d[4], 1U << 24);
    stl_le_p(&d[8], RXQ);
    for (int i = 0; i < 2; i++) {
        uint8_t *tr = &d[32 * (1 + i)];

        stl_le_p(tr, 1);                /* type 1, EVENT_SIZE completion */
        stw_le_p(tr + 4, 8);            /* icnt0: 4 samples x 2 bytes */
        stw_le_p(tr + 6, 1);
        stq_le_p(tr + 8, BUF + 8 * i);
        stl_le_p(tr + 16, 8);
    }
    qtest_memwrite(qts, DESC, d, sizeof(d));
    qtest_memset(qts, BUF, 0, 16);
    qtest_writeq(qts, RING_FIFO(FDQ) + 0x200 + 0x1f8, DESC);

    /* udma_start(): static TR X 1 (2 bytes) Y 4, EN, PEER_RT_EN */
    qtest_writel(qts, RCHANRT5 + RT_PEER0, (1U << 24) | 4);
    qtest_writel(qts, RCHANRT5 + 0, RT_CTL_EN);
    qtest_writel(qts, RCHANRT5 + RT_PEER_RT_EN, 1U << 31);

    /* the ADC: AIN3 continuous to FIFO1, DMA request at 4 words */
    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch3", 0x123);
    qtest_writel(qts, ADC0 + CONTROL, CTL_ENABLE);
    qtest_writel(qts, ADC0 + FIFO1DMAREQ, 3);
    qtest_writel(qts, ADC0 + DMAENABLE_SET, 0x2);
    qtest_writel(qts, ADC0 + STEPCONFIG(0), CFG_SE | CFG_INP(3) |
                 CFG_FIFO1 | CFG_CONT);
    qtest_writel(qts, ADC0 + STEPENABLE, STEP_BIT(0));
    qtest_clock_step(qts, 4 * T_STEP);
    wait_inta(qts, 56, 1U << 3);
    qtest_memread(qts, BUF, b, 16);
    for (int i = 0; i < 4; i++) {
        g_assert_cmphex(lduw_le_p(&b[2 * i]), ==, 0x123);
    }
    g_assert_cmphex(lduw_le_p(&b[8]), ==, 0);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT5 + RT_BCNT), ==, 8);
    g_assert_cmpuint(qtest_readl(qts, RCHANRT5 + RT_PEER4), ==, 8);
    g_assert_cmpuint(qtest_readl(qts, ADC0 + FIFO1WC), <, 4);
    /* the second period, then the loop back to the first */
    qtest_writeq(qts, INTA_STATUS_CLR(56), 1U << 3);
    qom_set_uint(qts, "/machine/soc/mcu-adc0", "adc-ch3", 0x456);
    wait_inta(qts, 56, 1U << 3);
    qtest_memread(qts, BUF, b, 16);
    g_assert_cmphex(lduw_le_p(&b[14]), !=, 0);
    qtest_writeq(qts, INTA_STATUS_CLR(56), 1U << 3);
    wait_inta(qts, 56, 1U << 3);
    qtest_writeq(qts, INTA_STATUS_CLR(56), 1U << 3);
    wait_inta(qts, 56, 1U << 3);
    qtest_memread(qts, BUF, b, 16);
    g_assert_cmphex(lduw_le_p(&b[0]), ==, 0x456);
    g_assert_cmphex(lduw_le_p(&b[8]), ==, 0x456);
    /* the cyclic descriptor never completes: nothing in its ring */
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ) + 0x18), ==, 0);
    /* teardown: the PDMA answers, the marker (rchan 5) comes to the CQ */
    qtest_writel(qts, ADC0 + DMAENABLE_CLR, 0x2);
    qtest_writel(qts, RCHANRT5 + RT_PEER_RT_EN, (1U << 31) | (1U << 30));
    /*
     * Teardown flush (TRM 10.1.2.4.1.1.6): the TR descriptor fetched for
     * more data comes back first, then the marker.
     */
    g_assert_cmpuint(qtest_readl(qts, RING_RT(RXQ) + 0x18), ==, 2);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(RXQ) + 0x1f8), ==, DESC);
    g_assert_cmphex(qtest_readq(qts, RING_FIFO(RXQ) + 0x1f8), ==, 0x51);
    g_assert_cmphex(qtest_readl(qts, RCHANRT5 + 0) & RT_CTL_EN, ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("ti-k3-adc/psil-pair", test_psil_pair);
    qtest_add_func("ti-k3-adc/udmap-event", test_udmap_event);
    qtest_add_func("ti-k3-adc/resets", test_adc_resets);
    qtest_add_func("ti-k3-adc/oneshot", test_adc_oneshot);
    qtest_add_func("ti-k3-adc/timing", test_adc_timing);
    qtest_add_func("ti-k3-adc/average", test_adc_average);
    qtest_add_func("ti-k3-adc/continuous", test_adc_continuous);
    qtest_add_func("ti-k3-adc/hw-trigger", test_adc_hw_trigger);
    qtest_add_func("ti-k3-adc/timer-trigger", test_adc_timer_trigger);
    qtest_add_func("ti-k3-adc/epwm-soc", test_adc_epwm_soc);
    qtest_add_func("ti-k3-adc/preempt", test_adc_preempt);
    qtest_add_func("ti-k3-adc/inputs", test_adc_inputs);
    qtest_add_func("ti-k3-adc/powerdown", test_adc_powerdown);
    qtest_add_func("ti-k3-adc/dma-req", test_adc_dma_req);
    qtest_add_func("ti-k3-adc/dma-capture", test_adc_dma_capture);
    qtest_add_func("ti-k3-adc/fifo-dma", test_adc_fifo_dma);
    qtest_add_func("ti-k3-adc/seq-stat", test_adc_seq_stat);
    qtest_add_func("ti-k3-adc/stepenable-latch", test_adc_stepenable_latch);
    qtest_add_func("ti-k3-adc/gpi-mode", test_adc_gpi_mode);
    qtest_add_func("ti-k3-adc/ecc-inject", test_adc_ecc_inject);
    qtest_add_func("ti-k3-adc/ecc-row", test_adc_ecc_row);
    qtest_add_func("ti-k3-adc/r5-routes", test_adc_r5_routes);
    qtest_add_func("ti-k3-adc/unimp-log", test_adc_unimp_log);
    return g_test_run();
}
