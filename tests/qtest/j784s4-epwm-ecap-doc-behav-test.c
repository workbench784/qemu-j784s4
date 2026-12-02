/*
 * QTest: J784S4 EPWM0-5 and ECAP0-2, cases for the implemented rows of
 * TRM 12.4.2 that had none (TRM SPRUJ52E
 * 12.4.2.3.4.4 action-qualifier example waveforms, 12.4.2.3.7.3 the trip
 * example, 12.4.1.4.3 delta capture). Expectations from TI's documents
 * only: the TRM text and tables, the register workbook
 * J784S4_Registers_Public_20250808 sheets 113_EPWM0, 103_ECAP0 and
 * 76_CTRL_MMR0 (EPWMn_CTRL), TI's appendix (GIC SPI 325 + n ECAP). Row
 * names (PWn, CPn) in the comments.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Times: FICLK 125 MHz (8 ns), TBCLK = FICLK with HSPCLKDIV = CLKDIV = 0.
 * A count started at TBCNT 0 is at k after k TBCLKs; a sample "at
 * k + 1/2" is taken half a TBCLK after edge k, away from the edges.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS    "-machine j784s4-evm,ctrlmmr-lock=off"

#define EPWM(n)         (0x03000000ULL + 0x10000 * (n))
#define ECAP(n)         (0x03100000ULL + 0x10000 * (n))
#define EPWM_CTRL(n)    (0x00104140ULL + 4 * (n))   /* CTRL_MMR0, sheet 76 */
#define CTRL_TBCLKEN    0x01
#define CTRL_EALLOW     0x10

/* sheet 113_EPWM0 */
#define TBCTL   0x00
#define TBCNT   0x08
#define TBPRD   0x0a
#define CMPCTL  0x0e
#define CMPA    0x12
#define CMPB    0x14
#define AQCTLA  0x16
#define AQCTLB  0x18
#define AQSFRC  0x1a
#define TZSEL   0x24
#define TZCTL   0x28
#define TZFLG   0x2c
#define TZCLR   0x2e

/* TBCTL: CTRMODE (1:0), PRDLD (3) */
#define MODE_UP     0
#define MODE_UPDOWN 2
#define MODE_FREEZE 3
#define PRDLD       0x0008

/* AQCTLx fields: ZRO 1:0, PRD 3:2, CAU 5:4, CAD 7:6, CBU 9:8, CBD 11:10 */
#define AQ_CLR  1
#define AQ_SET  2
#define PRD(a)  ((a) << 2)
#define CAU(a)  ((a) << 4)
#define CBU(a)  ((a) << 8)
#define CBD(a)  ((a) << 10)

/* CMPCTL: LOADAMODE 1:0, LOADBMODE 3:2, SHDWAMODE 4, SHDWBMODE 6 */
#define LOADA_PRD   0x1
#define SHDWAMODE   0x10
#define SHDWBMODE   0x40
#define SHDWAFULL   0x100

/* TZSEL OSHTk at bit 8 + k; TZFLG / TZCLR OST bit 2 */
#define OSHT(k)     (1u << (8 + (k)))
#define TZ_OST      0x4

/* sheet 103_ECAP0 */
#define TSCNT       0x00
#define CAP(k)      (0x08 + 4 * ((k) - 1))
#define ECCTL       0x28
#define ECINT_EN_FLG    0x2c        /* ECEINT 15:0, ECFLG 31:16 */
#define ECINT_CLR_FRC   0x30        /* ECCLR 15:0, ECFRC 31:16 */
#define EC_RESET    0x00060000u     /* STOPVALUE 3 */
#define CTRRST(k)   (1u << (2 * ((k) - 1) + 1))
#define CAPLDEN     (1u << 8)
#define TSCNTSTP    (1u << 20)
#define F_INT       0x01
#define F_CEVT(k)   (1u << (k))
#define F_CNTOVF    0x20

#define TICK        8           /* ns per FICLK cycle = TBCLK at /1 */

/* interrupt pulses latched by the CLEC (as j784s4-epwm-ecap-behav-test) */
#define CLEC            0x78000000ULL
#define CLEC_EFR(w)     (CLEC + 0xa000 + 4 * (w))
#define CLEC_EDR(w)     (CLEC + 0xb000 + 4 * (w))
#define CLEC_ECR(n)     (CLEC + 0x4000 + 0x10000ULL * (n))

static QTestState *start(void)
{
    return qtest_init(MACHINE_ARGS);
}

static uint16_t rw(QTestState *q, uint64_t a)
{
    return qtest_readw(q, a);
}

static void ww(QTestState *q, uint64_t a, uint16_t v)
{
    qtest_writew(q, a, v);
}

static void ticks(QTestState *q, unsigned n)
{
    qtest_clock_step(q, (int64_t)n * TICK);
}

/* to the middle of the next TBCLK period (away from the edges) */
static void half(QTestState *q)
{
    qtest_clock_step(q, TICK / 2);
}

static bool pending(QTestState *q, int id)
{
    return (qtest_readl(q, CLEC_EFR(id / 32)) |
            qtest_readl(q, CLEC_EDR(id / 32))) & (1u << (id % 32));
}

static void unpend(QTestState *q, int id)
{
    qtest_writel(q, CLEC_ECR(id), 1);
}

static void ctrl(QTestState *q, int n, uint32_t v)
{
    qtest_writel(q, EPWM_CTRL(n), v);
}

/* the level of EPWMxA (0) or EPWMxB (1) of the intercepted module */
static bool pin(QTestState *q, int o)
{
    return qtest_get_irq(q, o);
}

/*
 * EPWM0 stopped at TBCNT 0 with TBPRD @prd (written to the active
 * register), EPWMxA/B forced to @a/@b (AQSFRC one-time force), CMPA/CMPB
 * written to the active registers, then CMPCTL = @cmpctl (TI's tables:
 * the run-time mode) and the AQCTLA/B actions; the caller starts it.
 */
static void epwm0_setup(QTestState *q, uint16_t prd, bool a, bool b,
                        uint16_t cmpa, uint16_t cmpb, uint16_t cmpctl,
                        uint16_t aqa, uint16_t aqb)
{
    ww(q, EPWM(0) + TBCTL, PRDLD | MODE_FREEZE);
    ww(q, EPWM(0) + TBPRD, prd);
    ww(q, EPWM(0) + TBCNT, 0);
    ww(q, EPWM(0) + AQCTLA, 0);
    ww(q, EPWM(0) + AQCTLB, 0);
    ww(q, EPWM(0) + AQSFRC, 0x04 | (a ? 2 : 1) | 0x20 | ((b ? 2 : 1) << 3));
    ww(q, EPWM(0) + CMPCTL, SHDWAMODE | SHDWBMODE);
    ww(q, EPWM(0) + CMPA, cmpa);
    ww(q, EPWM(0) + CMPB, cmpb);
    ww(q, EPWM(0) + CMPCTL, cmpctl);
    ww(q, EPWM(0) + AQCTLA, aqa);
    ww(q, EPWM(0) + AQCTLB, aqb);
}

/* ------------------------------------------------------------------ EPWM */

/*
 * 12.4.2.3.4.4 Fig 12-271, Tables 12-336 and 12-337: up
 * count, TBPRD 600 (601 counts), CMPA 350, CMPB 200, compares through
 * the shadow loaded at TBCNT = 0; EPWMxA: PRD clear, CAU set; EPWMxB:
 * PRD clear, CBU set. Active low: each output is low from the period
 * match to its compare match, so the low time follows CMPx (CMPx + 1
 * TBCLKs: the period, the wrap to 0, then 0 .. CMPx - 1), the high time
 * TBPRD - CMPx; a run-time CMPA write (Table 12-337) acts from the next
 * zero on. Periods at 600, 1201, 1802; zeros at 601, 1202.
 */
static void test_aq_up_active_low(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm0", "out");
    ctrl(q, 0, CTRL_TBCLKEN);
    epwm0_setup(q, 600, false, false, 350, 200, 0,
                PRD(AQ_CLR) | CAU(AQ_SET), PRD(AQ_CLR) | CBU(AQ_SET));
    ww(q, EPWM(0) + TBCTL, PRDLD | MODE_UP);
    ticks(q, 199);
    half(q);                            /* 199.5 */
    g_assert_false(pin(q, 0));
    g_assert_false(pin(q, 1));
    ticks(q, 1);                        /* 200.5: CBU */
    g_assert_false(pin(q, 0));
    g_assert_true(pin(q, 1));
    ticks(q, 149);                      /* 349.5 */
    g_assert_false(pin(q, 0));
    ticks(q, 1);                        /* 350.5: CAU */
    g_assert_true(pin(q, 0));
    g_assert_true(pin(q, 1));
    ticks(q, 249);                      /* 599.5 */
    g_assert_true(pin(q, 0));
    g_assert_true(pin(q, 1));
    ticks(q, 1);                        /* 600.5: the period clears both */
    g_assert_false(pin(q, 0));
    g_assert_false(pin(q, 1));
    ticks(q, 200);                      /* 800.5: TBCNT 199.5 */
    g_assert_false(pin(q, 1));
    ticks(q, 1);                        /* 801.5: B low for CMPB + 1 */
    g_assert_true(pin(q, 1));
    ticks(q, 149);                      /* 950.5: TBCNT 349.5 */
    g_assert_false(pin(q, 0));
    ticks(q, 1);                        /* 951.5: A low for CMPA + 1 */
    g_assert_true(pin(q, 0));

    /* run time: CMPA 100 into the shadow, taken at the zero at 1202 */
    ww(q, EPWM(0) + CMPA, 100);
    g_assert_cmphex(rw(q, EPWM(0) + CMPCTL) & SHDWAFULL, ==, SHDWAFULL);
    ticks(q, 249);                      /* 1200.5: TBCNT 599.5 */
    g_assert_true(pin(q, 0));
    ticks(q, 1);                        /* 1201.5: period */
    g_assert_false(pin(q, 0));
    ticks(q, 1);                        /* 1202.5: zero, shadow loaded */
    g_assert_cmphex(rw(q, EPWM(0) + CMPCTL) & SHDWAFULL, ==, 0);
    g_assert_false(pin(q, 0));
    ticks(q, 99);                       /* 1301.5: TBCNT 99.5 */
    g_assert_false(pin(q, 0));
    ticks(q, 1);                        /* 1302.5: A low for 100 + 1 */
    g_assert_true(pin(q, 0));
    ticks(q, 499);                      /* 1801.5: TBCNT 599.5 */
    g_assert_true(pin(q, 0));
    ticks(q, 1);                        /* 1802.5: period */
    g_assert_false(pin(q, 0));
    qtest_quit(q);
}

/*
 * 12.4.2.3.4.4 Fig 12-275 note E, Tables 12-344 and 12-345:
 * up-down count, TBPRD 600, CMPA 250, CMPB 450, compares loaded at zero.
 * TI's EPWMxA (active low) is set at CMPA counting up and cleared at
 * CMPB counting down; to make it active high the two actions swap (CAU
 * clear, CBD set). EPWMxA here has the swapped actions, EPWMxB TI's
 * table ones (AQCTLB CAU set, CBD clear, started from the opposite
 * level): the two are complements at every point of the cycle. CAU at
 * 250, CBD at 750 (TBCNT 450 counting down), zero at 1200; the next
 * cycle's CAU at 1450, CBD at 1950.
 */
static void test_aq_asym_active_high(void)
{
    static const unsigned at[] = {
        249, 250, 499, 500, 749, 750, 999, 1199, 1200, 1449, 1450, 1949,
        1950,
    };
    static const bool a_lvl[] = {
        1, 0, 0, 0, 0, 1, 1, 1, 1, 1, 0, 0,
        1,
    };
    QTestState *q = start();
    unsigned t = 0;

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm0", "out");
    ctrl(q, 0, CTRL_TBCLKEN);
    epwm0_setup(q, 600, true, false, 250, 450, 0,
                CAU(AQ_CLR) | CBD(AQ_SET), CAU(AQ_SET) | CBD(AQ_CLR));
    ww(q, EPWM(0) + TBCTL, PRDLD | MODE_UPDOWN);
    half(q);
    for (size_t i = 0; i < ARRAY_SIZE(at); i++) {
        ticks(q, at[i] - t);            /* to at[i] + 1/2 */
        t = at[i];
        g_assert_cmpint(pin(q, 0), ==, a_lvl[i]);
        g_assert_cmpint(pin(q, 1), ==, !a_lvl[i]);
    }
    qtest_quit(q);
}

/*
 * 12.4.2.3.4.4 note, up-down asymmetric 50-0 %: CMPA loaded from
 * the shadow at the period (CMPCTL LOADAMODE 1), EPWMxA cleared by the
 * period action and set by CAU: high from the CMPA match counting up to
 * the period, (TBPRD - CMPA) of the 2 x TBPRD cycle. TBPRD 100: CMPA 1
 * gives 99 of 200, CMPA 50 25 %, CMPA = TBPRD 0 % (the period's clear
 * wins over CAU at the same count, Table 12-330); a CMPA write acts from
 * the period after it, not from the zero. Periods at 100, 300, 500, ...;
 * zeros at 200, 400, ... The CMPA = 0 end of TI's range is left out:
 * TI's texts disagree on it (see the PW16 row).
 */
static void test_aq_asym_50_0(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm0", "out");
    ctrl(q, 0, CTRL_TBCLKEN);
    epwm0_setup(q, 100, false, false, 1, 0, LOADA_PRD,
                PRD(AQ_CLR) | CAU(AQ_SET), 0);
    ww(q, EPWM(0) + TBCTL, PRDLD | MODE_UPDOWN);
    half(q);                            /* 0.5 */
    g_assert_false(pin(q, 0));
    ticks(q, 1);                        /* 1.5: CAU at CMPA 1 */
    g_assert_true(pin(q, 0));
    ticks(q, 98);                       /* 99.5 */
    g_assert_true(pin(q, 0));
    ticks(q, 1);                        /* 100.5: period clears */
    g_assert_false(pin(q, 0));

    /* CMPA 50 into the shadow: not at the zero (200), at the period 300 */
    ww(q, EPWM(0) + CMPA, 50);
    ticks(q, 100);                      /* 200.5: zero passed */
    g_assert_cmphex(rw(q, EPWM(0) + CMPCTL) & SHDWAFULL, ==, SHDWAFULL);
    g_assert_false(pin(q, 0));
    ticks(q, 1);                        /* 201.5: CAU still at 1 */
    g_assert_true(pin(q, 0));
    ticks(q, 99);                       /* 300.5: period, CMPA 50 loaded */
    g_assert_false(pin(q, 0));
    g_assert_cmphex(rw(q, EPWM(0) + CMPCTL) & SHDWAFULL, ==, 0);
    ticks(q, 149);                      /* 449.5 */
    g_assert_false(pin(q, 0));
    ticks(q, 1);                        /* 450.5: CAU at 50 */
    g_assert_true(pin(q, 0));
    ticks(q, 49);                       /* 499.5: high 50 of 200 */
    g_assert_true(pin(q, 0));
    ticks(q, 1);                        /* 500.5 */
    g_assert_false(pin(q, 0));

    /* CMPA = TBPRD from the period at 700 on: 0 % */
    ww(q, EPWM(0) + CMPA, 100);
    ticks(q, 150);                      /* 650.5: CAU at 50 */
    g_assert_true(pin(q, 0));
    ticks(q, 50);                       /* 700.5: period, CMPA 100 */
    g_assert_false(pin(q, 0));
    for (int i = 0; i < 24; i++) {      /* 3 cycles, 8 samples each */
        ticks(q, 25);
        g_assert_false(pin(q, 0));
    }
    qtest_quit(q);
}

/*
 * 12.4.2.3.7.3, TI's trip-zone example: EPWM1 and EPWM2
 * both take TZ0 as a one-shot source (TZSEL OSHT0, bit 8); EPWM1 TZA =
 * TZB = 2 (force low), EPWM2 TZA = TZB = 1 (force high). One low pulse
 * on TZ0 (active low) pulls EPWM1A/B low and drives EPWM2A/B high, sets
 * TZFLG.OST in both and nowhere else; the one-shot trip holds after the
 * input is high again until TZCLR.OST. QTest intercepts one device's
 * pins at a time: the same sequence runs once watching EPWM1, once
 * EPWM2. EALLOW on (the TZ registers), TB_CLKEN off (the outputs keep
 * the levels forced before the trip: EPWM1 high, EPWM2 low).
 */
static void tz_example(int watch)
{
    QTestState *q = start();
    bool lvl1 = watch == 1;             /* before the trip: 1 high, 2 low */

    qtest_irq_intercept_out_named(q, watch == 1 ? "/machine/soc/epwm1" :
                                  "/machine/soc/epwm2", "out");
    for (int n = 0; n < 6; n++) {
        ctrl(q, n, CTRL_EALLOW);
    }
    ww(q, EPWM(1) + AQSFRC, 0x04 | 2 | 0x20 | (2 << 3));    /* A, B high */
    ww(q, EPWM(2) + AQSFRC, 0x04 | 1 | 0x20 | (1 << 3));    /* A, B low */
    ww(q, EPWM(1) + TZSEL, OSHT(0));
    ww(q, EPWM(1) + TZCTL, (2 << 2) | 2);
    ww(q, EPWM(2) + TZSEL, OSHT(0));
    ww(q, EPWM(2) + TZCTL, (1 << 2) | 1);
    g_assert_cmpint(pin(q, 0), ==, lvl1);
    g_assert_cmpint(pin(q, 1), ==, lvl1);

    qtest_set_irq_in(q, "/machine/soc", "epwm-tz", 0, 0);
    qtest_set_irq_in(q, "/machine/soc", "epwm-tz", 0, 1);
    for (int n = 0; n < 6; n++) {
        g_assert_cmphex(rw(q, EPWM(n) + TZFLG), ==,
                        n == 1 || n == 2 ? TZ_OST : 0);
    }
    g_assert_cmpint(pin(q, 0), ==, watch == 2);     /* 1 low, 2 high */
    g_assert_cmpint(pin(q, 1), ==, watch == 2);

    qtest_clock_step(q, 100000);        /* one-shot: held */
    g_assert_cmpint(pin(q, 0), ==, watch == 2);
    g_assert_cmpint(pin(q, 1), ==, watch == 2);
    ww(q, EPWM(watch) + TZCLR, TZ_OST);
    g_assert_cmphex(rw(q, EPWM(watch) + TZFLG), ==, 0);
    g_assert_cmpint(pin(q, 0), ==, lvl1);
    g_assert_cmpint(pin(q, 1), ==, lvl1);
    qtest_quit(q);
}

static void test_tz_example(void)
{
    tz_example(1);
    tz_example(2);
}

/* ------------------------------------------------------------------ ECAP */

static void ecap_edge(QTestState *q, int n, int level)
{
    qtest_set_irq_in(q, "/machine/soc", "ecap-in", n, level);
}

static uint16_t ecflg(QTestState *q, int n)
{
    return qtest_readw(q, ECAP(n) + ECINT_EN_FLG + 2);
}

/*
 * 12.4.1.4.3, delta mode, rising edges: with CTRRST1-CTRRST4 the
 * counter restarts from 0 at every event; if it passes FFFF FFFFh before
 * the next event it wraps to 0 and counts on, setting CNTOVF, and the
 * interrupt (ECAP1: SPI 326) comes only if CNTOVF is enabled in ECEINT;
 * the next event then takes the count since the wrap and resets it.
 */
static void test_ecap_delta_overflow(void)
{
    QTestState *q = start();

    unpend(q, 326);
    qtest_writel(q, ECAP(1) + ECCTL, EC_RESET | TSCNTSTP | CAPLDEN |
                 CTRRST(1) | CTRRST(2) | CTRRST(3) | CTRRST(4));
    ticks(q, 100);
    ecap_edge(q, 1, 1);                 /* CEVT1: stamp, then reset */
    ecap_edge(q, 1, 0);
    g_assert_cmpuint(qtest_readl(q, ECAP(1) + CAP(1)), ==, 100);
    g_assert_cmpuint(qtest_readl(q, ECAP(1) + TSCNT), ==, 0);
    qtest_writew(q, ECAP(1) + ECINT_CLR_FRC, 0xff);         /* ECCLR */

    /* the wrap with CNTOVF not enabled: the flag only */
    qtest_writel(q, ECAP(1) + TSCNT, 0xffffff00u);
    ticks(q, 0x80);
    g_assert_cmphex(ecflg(q, 1), ==, 0);
    ticks(q, 0x100);
    g_assert_cmphex(ecflg(q, 1), ==, F_CNTOVF);
    g_assert_cmpuint(qtest_readl(q, ECAP(1) + TSCNT), ==, 0x80);
    g_assert_false(pending(q, 326));
    ticks(q, 0x20);                     /* counting on from 0 */
    ecap_edge(q, 1, 1);                 /* CEVT2: the count since the wrap */
    ecap_edge(q, 1, 0);
    g_assert_cmpuint(qtest_readl(q, ECAP(1) + CAP(2)), ==, 0xa0);
    g_assert_cmpuint(qtest_readl(q, ECAP(1) + TSCNT), ==, 0);
    g_assert_cmphex(ecflg(q, 1), ==, F_CNTOVF | F_CEVT(2));

    /* enabled: the wrap interrupts */
    qtest_writew(q, ECAP(1) + ECINT_CLR_FRC, 0xff);
    qtest_writew(q, ECAP(1) + ECINT_EN_FLG, F_CNTOVF);      /* ECEINT */
    g_assert_false(pending(q, 326));
    qtest_writel(q, ECAP(1) + TSCNT, 0xffffff00u);
    ticks(q, 0x180);
    g_assert_cmphex(ecflg(q, 1), ==, F_CNTOVF | F_INT);
    g_assert_true(pending(q, 326));
    g_assert_cmpuint(qtest_readl(q, ECAP(1) + TSCNT), ==, 0x80);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("j784s4-epwm-doc-behav/aq-up-active-low",
                   test_aq_up_active_low);
    qtest_add_func("j784s4-epwm-doc-behav/aq-asym-active-high",
                   test_aq_asym_active_high);
    qtest_add_func("j784s4-epwm-doc-behav/aq-asym-50-0", test_aq_asym_50_0);
    qtest_add_func("j784s4-epwm-doc-behav/tz-example", test_tz_example);
    qtest_add_func("j784s4-ecap-doc-behav/delta-overflow",
                   test_ecap_delta_overflow);
    return g_test_run();
}
