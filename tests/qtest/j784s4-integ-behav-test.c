/*
 * QTest: J784S4 module integration behaviours of TRM SPRUJ52E 5.5
 * that no other test shows: the ePWM
 * and eCAP sync daisy chains, the ePWM trip-zone pins common to all six
 * ePWMs, the eCAP capture pins, the LBIST test-completion interrupts
 * of the instances TI's interrupt appendix routes, and the ePWMs' ORed
 * SOCA / SOCB events as the MCU_ADC HW trigger.
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Expected values from TI's documents only:
 *  - TRM SPRUJ52E 5.5.12.3 (eCAP: a dedicated pin per capture input; the
 *    sync signals daisy-chained, "each eCAP synchronized to the previous
 *    instance in the chain", eCAP0 synchronizable to ePWM5), 5.5.13.3
 *    (ePWM[2:0] SYNCI daisy-chained to each other or an external SYNCI
 *    pin, ePWM[5:3] daisy-chained to a separate pin or to ePWM[2:0]; each
 *    trip-zone input of all six ePWMs tied to a common TZn pin),
 *    12.4.2.3.2.2 (TBCTL SYNCOSEL 0: SYNCO is SYNCI or SWFSYNC; PHSEN: a
 *    sync loads TBCNT from TBPHS), 12.4.2.3.7 (TZSEL OSHTn, TZFLG OST,
 *    TZCLR), 12.4.3 (eCAP ECCTL2 SYNCI_EN, SYNCO_SEL 0 passes SYNCI on;
 *    TSCTRSTOP 0 freezes TSCNT; CAP1 on the first rising edge).
 *  - Register workbook J784S4_Registers_Public_20250808: sheet 76
 *    CTRL_MMR0 EPWMn_CTRL (TB_CLKEN bit 0, EALLOW bit 4), EPWM3_CTRL
 *    SYNCIN_SEL 10:8 (0 the PWM3_SYNCIN pin, 1 PWM2's syncout, 2-7 none),
 *    DSPn_/MPUn_/MPUn_COREm_LBIST_CTRL at 0x0010C080-0x0010C5E0; sheet
 *    113 EPWM0, sheet 103 ECAP0 (offsets).
 *  - TRM 5.5.21.1 Table 5-67 (an LBIST BIST_DONE interrupt per MAIN
 *    instance) and 5.5.21.1.1 (the runtime settings: DC_DEF 3, DIVIDE_RATIO
 *    2, static pattern count 3FC0h for C7x and A72SS, 13C0h for the A72
 *    cores, set 0, reset Fh, scan 4, seeds; expected MISR 57B0478Fh C7x,
 *    14DF0200h A72SS0/1, 87DA5A92h A72 cores); TI appendix
 *    J784S4_Appendix_Public_20250628 sheet 001-interrupts-inputs:
 *    COMPUTE_CLUSTER0_ARM0/1_CPU0-3_DFT_LBIST_BIST_DONE_OUT_0 to
 *    MCU_R5FSS0_CORE0/1_INTR_IN_276-283, ARM0/1_DFT_LBIST to 291/292,
 *    AC71_4-7_DFT_LBIST to 295, 296, 318, 319 (AC71_4-7 read as the four
 *    C71x cores in order, DSP0-3 of sheet 76; ARM0/1 as MPU0/1). The
 *    other six MAIN instances (R5FSS0-2, VPAC0/1, DMPAC) have no row in
 *    the appendix: no destination to check.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* ---- ePWM / eCAP (TRM 12.4.2, 12.4.3; sheets 113, 103) ---- */

#define EPWM(n)         (0x03000000ULL + 0x10000 * (n))
#define ECAP(n)         (0x03100000ULL + 0x10000 * (n))
#define EPWM_CTRL(n)    (0x00104140ULL + 4 * (n))   /* CTRL_MMR0, sheet 76 */
#define EPWM_NUM        6
#define ECAP_NUM        3

#define TBCTL           0x00
#define TBPHS           0x06
#define TBCNT           0x08
#define TZSEL           0x24
#define TZFLG           0x2c
#define TZCLR           0x2e

#define TB_FREEZE       0x0003      /* CTRMODE 3: stopped */
#define TB_PHSEN        0x0004
#define TB_PRDLD        0x0008
#define TZ_OST          0x0004      /* TZFLG / TZCLR OST */

#define TSCNT           0x00
#define CNTPHS          0x04
#define ECCTL           0x28        /* ECCTL1 15:0, ECCTL2 31:16 */
#define ECFLG           0x2c        /* ECEINT 15:0, ECFLG 31:16 */
#define ECCLR           0x30        /* ECCLR 15:0, ECFRC 31:16 */
#define ECCTL_RESET     0x00060000u /* sheet 103: STOP_WRAP 3 */
#define CAPLDEN         (1u << 8)
#define SYNCI_EN        (1u << 21)
#define CEVT1           (1u << 1)   /* in ECFLG */

#define MACHINE_ARGS    "-machine j784s4-evm,ctrlmmr-lock=off"

static uint16_t rw(QTestState *q, uint64_t a)
{
    return qtest_readw(q, a);
}

static void ww(QTestState *q, uint64_t a, uint16_t v)
{
    qtest_writew(q, a, v);
}

static void synci_pulse(QTestState *q, int pin)
{
    qtest_set_irq_in(q, "/machine/soc", "epwm-synci", pin, 1);
    qtest_set_irq_in(q, "/machine/soc", "epwm-synci", pin, 0);
}

/*
 * Every ePWM stopped with PHSEN and SYNCOSEL 0 (pass SYNCI on), TBPHS
 * 100 + n; every eCAP stopped with SYNCI_EN and SYNCO_SEL 0, CNTPHS
 * (n + 1) * 1000h. A sync reaching a module loads its phase; the counters
 * then stay there. The counts are cleared between steps.
 */
static void chain_setup(QTestState *q)
{
    for (int n = 0; n < EPWM_NUM; n++) {
        ww(q, EPWM(n) + TBPHS, 100 + n);
        ww(q, EPWM(n) + TBCTL, TB_PRDLD | TB_FREEZE | TB_PHSEN);
    }
    for (int n = 0; n < ECAP_NUM; n++) {
        qtest_writel(q, ECAP(n) + CNTPHS, (n + 1) * 0x1000);
        qtest_writel(q, ECAP(n) + ECCTL, ECCTL_RESET | SYNCI_EN);
    }
}

static void chain_clear(QTestState *q)
{
    for (int n = 0; n < EPWM_NUM; n++) {
        ww(q, EPWM(n) + TBCNT, 0);
    }
    for (int n = 0; n < ECAP_NUM; n++) {
        qtest_writel(q, ECAP(n) + TSCNT, 0);
    }
}

/* epwm_mask: ePWMs expected synced; ecaps: whether the eCAPs are too */
static void chain_expect(QTestState *q, unsigned epwm_mask, bool ecaps)
{
    for (int n = 0; n < EPWM_NUM; n++) {
        g_assert_cmpuint(rw(q, EPWM(n) + TBCNT), ==,
                         (epwm_mask >> n) & 1 ? 100 + n : 0);
    }
    for (int n = 0; n < ECAP_NUM; n++) {
        g_assert_cmphex(qtest_readl(q, ECAP(n) + TSCNT), ==,
                        ecaps ? (n + 1) * 0x1000 : 0);
    }
}

/*
 * TRM 5.5.13.3, 5.5.12.3: the SYNCI chains. The
 * EPWM0_SYNCI pin syncs ePWM0 -> 1 -> 2; EPWM3_CTRL SYNCIN_SEL 0 (reset)
 * gives ePWM3 the PWM3_SYNCIN pin, whose sync runs ePWM3 -> 4 -> 5 ->
 * eCAP0 -> 1 -> 2; SYNCIN_SEL 1 joins the two chains (ePWM2's SYNCO to
 * ePWM3), SYNCIN_SEL 2 ("None") cuts ePWM3 off both.
 */
static void test_epwm_sync_chain(void)
{
    QTestState *q = qtest_init(MACHINE_ARGS);

    chain_setup(q);
    chain_expect(q, 0, false);

    synci_pulse(q, 0);
    chain_expect(q, 0x07, false);
    chain_clear(q);

    synci_pulse(q, 1);
    chain_expect(q, 0x38, true);
    chain_clear(q);

    /* SYNCIN_SEL 1: ePWM2's syncout; the PWM3_SYNCIN pin is ignored */
    qtest_writel(q, EPWM_CTRL(3), 1u << 8);
    g_assert_cmphex(qtest_readl(q, EPWM_CTRL(3)), ==, 1u << 8);
    synci_pulse(q, 1);
    chain_expect(q, 0, false);
    synci_pulse(q, 0);
    chain_expect(q, 0x3f, true);
    chain_clear(q);

    /* SYNCIN_SEL 2: none */
    qtest_writel(q, EPWM_CTRL(3), 2u << 8);
    synci_pulse(q, 0);
    chain_expect(q, 0x07, false);
    chain_clear(q);
    synci_pulse(q, 1);
    chain_expect(q, 0, false);

    /* an eCAP without SYNCI_EN keeps its count but passes the sync on */
    qtest_writel(q, EPWM_CTRL(3), 0);
    qtest_writel(q, ECAP(1) + ECCTL, ECCTL_RESET);
    synci_pulse(q, 1);
    g_assert_cmphex(qtest_readl(q, ECAP(0) + TSCNT), ==, 0x1000);
    g_assert_cmphex(qtest_readl(q, ECAP(1) + TSCNT), ==, 0);
    g_assert_cmphex(qtest_readl(q, ECAP(2) + TSCNT), ==, 0x3000);
    qtest_quit(q);
}

/*
 * TRM 5.5.13.3: trip-zone input n of every ePWM is the common
 * TZn pin (active low). Each ePWM selects one-shot trip n (TZSEL OSHTn,
 * bit 8 + n; EALLOW set in EPWMn_CTRL): another pin trips none, pin n
 * trips all six; TZCLR OST clears the latched flag once the pin is high.
 */
static void tz_pin(QTestState *q, int pin, int level)
{
    qtest_set_irq_in(q, "/machine/soc", "epwm-tz", pin, level);
}

static void test_epwm_tz_common(void)
{
    QTestState *q = qtest_init(MACHINE_ARGS);

    for (int m = 0; m < EPWM_NUM; m++) {
        qtest_writel(q, EPWM_CTRL(m), 0x11);        /* TB_CLKEN, EALLOW */
    }
    for (int k = 0; k < 6; k++) {
        int other = (k + 1) % 6;

        for (int m = 0; m < EPWM_NUM; m++) {
            ww(q, EPWM(m) + TZSEL, 1u << (8 + k));
            g_assert_cmphex(rw(q, EPWM(m) + TZSEL), ==, 1u << (8 + k));
            g_assert_cmphex(rw(q, EPWM(m) + TZFLG) & TZ_OST, ==, 0);
        }
        tz_pin(q, other, 0);
        for (int m = 0; m < EPWM_NUM; m++) {
            g_assert_cmphex(rw(q, EPWM(m) + TZFLG) & TZ_OST, ==, 0);
        }
        tz_pin(q, other, 1);
        tz_pin(q, k, 0);
        for (int m = 0; m < EPWM_NUM; m++) {
            g_assert_cmphex(rw(q, EPWM(m) + TZFLG) & TZ_OST, ==, TZ_OST);
        }
        tz_pin(q, k, 1);
        for (int m = 0; m < EPWM_NUM; m++) {
            g_assert_cmphex(rw(q, EPWM(m) + TZFLG) & TZ_OST, ==, TZ_OST);
            ww(q, EPWM(m) + TZCLR, TZ_OST);
            g_assert_cmphex(rw(q, EPWM(m) + TZFLG) & TZ_OST, ==, 0);
        }
    }
    qtest_quit(q);
}

/*
 * TRM 5.5.12.3: each eCAP's capture event comes from its own
 * pin (ECAPn_IN_APWM_OUT): a rising edge on pin n sets CEVT1 in eCAPn
 * only (CAPLDEN, counter running).
 */
static void test_ecap_pins(void)
{
    QTestState *q = qtest_init(MACHINE_ARGS);

    for (int n = 0; n < ECAP_NUM; n++) {
        qtest_writel(q, ECAP(n) + ECCTL,
                     ECCTL_RESET | (1u << 20) | CAPLDEN);   /* TSCTRSTOP */
    }
    for (int k = 0; k < ECAP_NUM; k++) {
        qtest_clock_step(q, 1000);
        qtest_set_irq_in(q, "/machine/soc", "ecap-in", k, 1);
        for (int n = 0; n < ECAP_NUM; n++) {
            g_assert_cmphex((qtest_readl(q, ECAP(n) + ECFLG) >> 16) & CEVT1,
                            ==, n == k ? CEVT1 : 0);
        }
        qtest_set_irq_in(q, "/machine/soc", "ecap-in", k, 0);
        qtest_writel(q, ECAP(k) + ECCLR, CEVT1);
        g_assert_cmphex((qtest_readl(q, ECAP(k) + ECFLG) >> 16) & CEVT1,
                        ==, 0);
    }
    qtest_quit(q);
}

/* ---- LBIST (TRM 5.5.21, 12.10.4; sheet 76) ---- */

#define CTRL_MMR0       0x00100000ULL
#define LB_CTRL         0x00
#define LB_PATCOUNT     0x04
#define LB_SEED0        0x08
#define LB_SEED1        0x0c
#define LB_SPARE0       0x10
#define LB_STAT         0x18
#define LB_MISR         0x1c
#define VIM_PATH        "/machine/soc/mcu-r5f0-vim"

typedef struct {
    const char *name;       /* sheet 76 */
    uint32_t off;
    uint32_t static_pc;
    uint32_t misr;
    int vim;                /* MCU_R5FSS0_CORE0_INTR_IN_n */
} LbistIrq;

static const LbistIrq lbist_irqs[] = {
    { "DSP0",       0xc080, 0x3fc0, 0x57b0478f, 295 },
    { "DSP1",       0xc0a0, 0x3fc0, 0x57b0478f, 296 },
    { "DSP2",       0xc0c0, 0x3fc0, 0x57b0478f, 318 },
    { "DSP3",       0xc0e0, 0x3fc0, 0x57b0478f, 319 },
    { "MPU0",       0xc100, 0x3fc0, 0x14df0200, 291 },
    { "MPU1",       0xc120, 0x3fc0, 0x14df0200, 292 },
    { "MPU0_CORE0", 0xc500, 0x13c0, 0x87da5a92, 276 },
    { "MPU0_CORE1", 0xc520, 0x13c0, 0x87da5a92, 277 },
    { "MPU0_CORE2", 0xc540, 0x13c0, 0x87da5a92, 278 },
    { "MPU0_CORE3", 0xc560, 0x13c0, 0x87da5a92, 279 },
    { "MPU1_CORE0", 0xc580, 0x13c0, 0x87da5a92, 280 },
    { "MPU1_CORE1", 0xc5a0, 0x13c0, 0x87da5a92, 281 },
    { "MPU1_CORE2", 0xc5c0, 0x13c0, 0x87da5a92, 282 },
    { "MPU1_CORE3", 0xc5e0, 0x13c0, 0x87da5a92, 283 },
};

/*
 * each routed instance, run with TI's settings by the
 * 12.10.4.2.4.2 sequence, raises its BIST_DONE line at the MCU R5F0 VIM
 * input the appendix names, and reads its expected MISR; one QEMU, the
 * instances one after the other (each line checked low before its run).
 */
static void test_lbist_done_irqs(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,mcu-r5f=on");

    qtest_irq_intercept_in(q, VIM_PATH);
    qtest_writel(q, CTRL_MMR0 + 0xd008, 0x68ef3490);    /* LOCK3_KICK0 */
    qtest_writel(q, CTRL_MMR0 + 0xd00c, 0xd172bc5a);
    for (int i = 0; i < ARRAY_SIZE(lbist_irqs); i++) {
        const LbistIrq *l = &lbist_irqs[i];
        uint64_t b = CTRL_MMR0 + l->off;
        uint32_t st = 0;

        g_test_message("%s_LBIST -> VIM %d", l->name, l->vim);
        g_assert_false(qtest_get_irq(q, l->vim));
        qtest_writel(q, b + LB_CTRL, (3u << 8) | 2);
        qtest_writel(q, b + LB_CTRL, (3u << 8) | (1u << 7) | 2);
        qtest_writel(q, b + LB_PATCOUNT,
                     (l->static_pc << 16) | (0xfu << 4) | 4);
        qtest_writel(q, b + LB_SEED0, 0xffffffff);
        qtest_writel(q, b + LB_SEED1, 0x1fffff);
        qtest_writel(q, b + LB_SPARE0, 1);
        qtest_writel(q, b + LB_CTRL, (3u << 8) | (1u << 7) | 2 | (0xfu << 12));
        qtest_writel(q, b + LB_CTRL,
                     (1u << 31) | (3u << 8) | (1u << 7) | 2 | (0xfu << 12));
        qtest_writel(q, b + LB_CTRL, (1u << 31) | (0xfu << 24) |
                     (0xfu << 12) | (3u << 8) | (1u << 7) | 2);
        for (int t = 0; t < 1000 && !(st & (1u << 31)); t++) {
            qtest_clock_step(q, 100 * 1000);
            st = qtest_readl(q, b + LB_STAT);
        }
        g_assert_cmphex(st & (1u << 31), ==, 1u << 31);     /* BIST_DONE */
        g_assert_true(qtest_get_irq(q, l->vim));
        qtest_writel(q, b + LB_STAT, 2u << 8);              /* MISR mux */
        g_assert_cmphex(qtest_readl(q, b + LB_MISR), ==, l->misr);
        /* exit: the sequence's last two writes (12.10.4.2.4.2) */
        qtest_writel(q, b + LB_CTRL,
                     (1u << 31) | (0xfu << 12) | (3u << 8) | (1u << 7) | 2);
        qtest_writel(q, b + LB_CTRL, (0xfu << 12) | (3u << 8) | (1u << 7) | 2);
    }
    qtest_quit(q);
}

/*
 * /j784s4-integ/epwm-soc-adc: TRM SPRUJ52E 5.5.13.3 and
 * CTRL_MMR0 SOCA_SEL / SOCB_SEL (sheet 76): the SOCA outputs of all six
 * ePWMs are ORed, so whichever of them fires gives the event; sheet 76
 * MCU_ADCn_CTRL TRIG_SEL 2 / 3: the eHRPWM SOCA / SOCB event as the ADC's
 * HW event. The SOC generators (TRM 12.4.2.3.8.3, Figure 12-291): the
 * SOCxCNT counter counts the SOCxSEL events (or an ETFRC SOCx) up to
 * SOCxPRD; with SOCxEN each period sends a pulse and latches ETFLG SOCx
 * (it does not stop further pulses, ETCLR clears it); without SOCxEN the
 * count holds at the period. The bit positions: HW-VERIFY(epwm) in
 * hw/timer/ti-k3-epwm.c. MCU_ADC0: a HW step, continuous, runs once per
 * event (TRM 12.1.1.3; ti-k3-adc-test.c hw-trigger).
 */
#define ETSEL           0x32
#define ETPS            0x34
#define ETFLG           0x36
#define ETCLR           0x38
#define ETFRC           0x3a
#define TBPRD           0x0a
#define ET_SOCA(sel, en)    (((sel) << 8) | ((en) ? 0x0800 : 0))
#define ET_SOCB(sel, en)    (((sel) << 12) | ((en) ? 0x8000 : 0))
#define ET_SOCAPRD(n)       ((n) << 8)
#define ET_SOCBPRD(n)       ((n) << 12)
#define ET_SOCACNT(n)       ((n) << 10)
#define ETFLG_SOCA          0x4
#define ETFLG_SOCB          0x8
#define MCU_CTRL            0x40f00000ULL
#define MCU_ADC0_CTRL       (MCU_CTRL + 0x40b0)
#define ADC0                0x40200000ULL
#define ADC_CONTROL         0x040
#define ADC_STEPENABLE      0x054
#define ADC_STEPCONFIG(j)   (0x064 + 8 * (j))
#define ADC_FIFO0WC         0x0e4

static uint32_t adc0_words(QTestState *q)
{
    qtest_clock_step(q, 2000);          /* > one 250 ns step */
    return qtest_readl(q, ADC0 + ADC_FIFO0WC);
}

static void test_epwm_soc_adc(void)
{
    QTestState *q = qtest_init(MACHINE_ARGS);
    uint32_t n;

    /* the ADC's FIFO RAM init after reset: 512 SMPL_CLKs at 60 MHz */
    qtest_clock_step(q, 8534);
    qtest_writel(q, MCU_CTRL + 0x5008, 0x68ef3490);     /* partition 1 */
    qtest_writel(q, MCU_CTRL + 0x500c, 0xd172bc5a);
    qtest_writel(q, MCU_ADC0_CTRL, 2);                  /* SOCA */
    /* CONTROL ENABLE | HW_MAP; step 3: INP 5, INM REFN, HW continuous */
    qtest_writel(q, ADC0 + ADC_CONTROL, 0x101);
    qtest_writel(q, ADC0 + ADC_STEPCONFIG(3), (5u << 19) | (8u << 15) | 3);
    qtest_writel(q, ADC0 + ADC_STEPENABLE, 1u << 4);
    g_assert_cmpuint(adc0_words(q), ==, 0);

    /* each EPWM's SOCA reaches the ADC: ETFRC SOCA, SOCAPRD 1 */
    for (int i = 0; i < EPWM_NUM; i++) {
        ww(q, EPWM(i) + ETSEL, ET_SOCA(1, 1));
        ww(q, EPWM(i) + ETPS, ET_SOCAPRD(1));
        g_assert_cmphex(rw(q, EPWM(i) + ETSEL), ==, 0x0900);
        g_assert_cmphex(rw(q, EPWM(i) + ETPS), ==, 0x0100);
        ww(q, EPWM(i) + ETFRC, ETFLG_SOCA);
        g_assert_cmphex(rw(q, EPWM(i) + ETFLG), ==, ETFLG_SOCA);
        g_assert_cmphex(rw(q, EPWM(i) + ETPS), ==, 0x0100);   /* CNT 0 */
        g_assert_cmphex(rw(q, EPWM(i) + ETFRC), ==, 0);
        g_assert_cmpuint(adc0_words(q), ==, 3 * i + 1);
        /* the flag is latched, it does not stop the next pulse */
        ww(q, EPWM(i) + ETFRC, ETFLG_SOCA);
        g_assert_cmpuint(adc0_words(q), ==, 3 * i + 2);
        ww(q, EPWM(i) + ETCLR, ETFLG_SOCA);
        g_assert_cmphex(rw(q, EPWM(i) + ETFLG), ==, 0);
        /* a TRIG_SEL 2 ADC ignores SOCB */
        ww(q, EPWM(i) + ETSEL, ET_SOCB(1, 1));
        ww(q, EPWM(i) + ETPS, ET_SOCBPRD(1));
        ww(q, EPWM(i) + ETFRC, ETFLG_SOCB);
        g_assert_cmphex(rw(q, EPWM(i) + ETFLG), ==, ETFLG_SOCB);
        g_assert_cmpuint(adc0_words(q), ==, 3 * i + 2);
        qtest_writel(q, MCU_ADC0_CTRL, 3);              /* SOCB */
        ww(q, EPWM(i) + ETFRC, ETFLG_SOCB);
        g_assert_cmpuint(adc0_words(q), ==, 3 * i + 3);
        qtest_writel(q, MCU_ADC0_CTRL, 2);
        ww(q, EPWM(i) + ETCLR, ETFLG_SOCB);
        ww(q, EPWM(i) + ETSEL, 0);
        ww(q, EPWM(i) + ETPS, 0);
    }

    /* SOCAEN 0: the events count up to SOCAPRD and hold, no pulse */
    ww(q, EPWM(2) + ETSEL, ET_SOCA(1, 0));
    ww(q, EPWM(2) + ETPS, ET_SOCAPRD(2));
    for (int k = 1; k <= 3; k++) {
        ww(q, EPWM(2) + ETFRC, ETFLG_SOCA);
        g_assert_cmphex(rw(q, EPWM(2) + ETPS), ==,
                        ET_SOCAPRD(2) | ET_SOCACNT(MIN(k, 2)));
    }
    g_assert_cmphex(rw(q, EPWM(2) + ETFLG), ==, 0);
    g_assert_cmpuint(adc0_words(q), ==, 3 * EPWM_NUM);
    ww(q, EPWM(2) + ETPS, 0);                           /* PRD 0 clears */
    g_assert_cmphex(rw(q, EPWM(2) + ETPS), ==, 0);
    ww(q, EPWM(2) + ETSEL, 0);

    /*
     * The time base: EPWM1 counting up, TBPRD 99 (100 TBCLKs of 16 ns at
     * the reset dividers, 1.6 us), SOCA on TBCNT = 0 every period: one
     * conversion per period; SOCAEN 0 stops them.
     */
    ww(q, EPWM(1) + TBCTL, 0x0088);         /* up, PRDLD: TBPRD direct */
    ww(q, EPWM(1) + TBPRD, 99);
    ww(q, EPWM(1) + ETSEL, ET_SOCA(1, 1));
    ww(q, EPWM(1) + ETPS, ET_SOCAPRD(1));
    qtest_writel(q, EPWM_CTRL(1), 1);                   /* TB_CLKEN */
    qtest_clock_step(q, 10 * 1600);
    n = adc0_words(q) - 3 * EPWM_NUM;    /* 3 words per EPWM above */
    g_assert_cmpuint(n, >=, 10);
    g_assert_cmpuint(n, <=, 12);
    g_assert_cmphex(rw(q, EPWM(1) + ETFLG), ==, ETFLG_SOCA);
    ww(q, EPWM(1) + ETSEL, ET_SOCA(1, 0));
    n = adc0_words(q);
    qtest_clock_step(q, 10 * 1600);
    g_assert_cmpuint(adc0_words(q), ==, n);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-integ/epwm-sync-chain", test_epwm_sync_chain);
    qtest_add_func("/j784s4-integ/epwm-tz-common", test_epwm_tz_common);
    qtest_add_func("/j784s4-integ/ecap-pins", test_ecap_pins);
    qtest_add_func("/j784s4-integ/lbist-done-irqs", test_lbist_done_irqs);
    qtest_add_func("/j784s4-integ/epwm-soc-adc", test_epwm_soc_adc);
    return g_test_run();
}
