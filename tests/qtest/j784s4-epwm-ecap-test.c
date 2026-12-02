/*
 * QTest: J784S4 EPWM0-5, ECAP0-2, EQEP0-2 (TRM SPRUJ52E 12.4.1-12.4.3)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * One case per behaviour (E/C/Q numbers in
 * the comments), registers from sheets 113_EPWM0, 103_ECAP0, 114_EQEP0,
 * interrupt lines from TI's appendix J784S4_Appendix_Public_20250628
 * (GIC SPI 310 + n ETINT, 316 + n TRIPZINT, 322 + n EQEP, 325 + n ECAP).
 * Times: FICLK 125 MHz (8 ns), TBCLK = FICLK with HSPCLKDIV = CLKDIV = 0.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS    "-machine j784s4-evm,offscope-alarm=off," \
                        "ctrlmmr-lock=off"

#define EPWM(n)         (0x03000000ULL + 0x10000 * (n))
#define ECAP(n)         (0x03100000ULL + 0x10000 * (n))
#define EQEP(n)         (0x03200000ULL + 0x10000 * (n))
#define EPWM_CTRL(n)    (0x00104140ULL + 4 * (n))   /* CTRL_MMR0 */
#define EPWM3_CTRL      EPWM_CTRL(3)

#define TBCTL   0x00
#define TBSTS   0x02
#define TBPHS   0x06
#define TBCNT   0x08
#define TBPRD   0x0a
#define CMPCTL  0x0e
#define CMPAHR  0x10
#define CMPA    0x12
#define CMPB    0x14
#define AQCTLA  0x16
#define AQCTLB  0x18
#define AQSFRC  0x1a
#define AQCSFRC 0x1c
#define DBCTL   0x1e
#define DBRED   0x20
#define DBFED   0x22
#define TZSEL   0x24
#define TZCTL   0x28
#define TZEINT  0x2a
#define TZFLG   0x2c
#define TZCLR   0x2e
#define TZFRC   0x30
#define ETSEL   0x32
#define ETPS    0x34
#define ETFLG   0x36
#define ETCLR   0x38
#define ETFRC   0x3a
#define HRCTL   0x40
#define PID     0x5c

/* TBCTL: mode, PRDLD (immediate TBPRD), HSPCLKDIV = CLKDIV = 0 */
#define TB_UP       0x0008
#define TB_DOWN     0x0009
#define TB_UPDOWN   0x000a
#define TB_PHSEN    0x0004
#define TB_SWFSYNC  0x0040

#define TSCNT       0x00
#define CNTPHS      0x04
#define CAP(k)      (0x08 + 4 * ((k) - 1))
#define ECCTL       0x28
#define ECINT_EN_FLG    0x2c
#define ECINT_CLR_FRC   0x30
#define TSCNTSTP    (1u << 20)
#define CAPLDEN     (1u << 8)
#define CAP_APWM    (1u << 25)

#define TICK        8           /* ns per FICLK cycle */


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

/*
 * Interrupt pulses are seen through the CLEC, which shares the GIC's SPI
 * inputs (TRM 9.2.2.1; CLEC event n = GIC500SS_SPI_IN_n, the model's
 * reading in ti-j784s4.c) and latches each event in EFR (routed) or EDR
 * (dropped, the MRR's reset routing); ECR_n clears both. A qtest access
 * is non-secure, and the GIC's pending bits of group-0 SPIs read 0 to it.
 */
#define CLEC            0x78000000ULL
#define CLEC_EFR(w)     (CLEC + 0xa000 + 4 * (w))
#define CLEC_EDR(w)     (CLEC + 0xb000 + 4 * (w))
#define CLEC_ECR(n)     (CLEC + 0x4000 + 0x10000ULL * (n))

static bool gic_pending(QTestState *q, int id)
{
    return (qtest_readl(q, CLEC_EFR(id / 32)) |
            qtest_readl(q, CLEC_EDR(id / 32))) & (1u << (id % 32));
}

static void gic_unpend(QTestState *q, int id)
{
    qtest_writel(q, CLEC_ECR(id), 1);
}

static void gic_edge(QTestState *q, int id)
{
    gic_unpend(q, id);
}

/* EPWMn with TBCLK on (CTRL_MMR0 EPWMn_CTRL TB_CLKEN, and EALLOW) */
static void tbclk_on(QTestState *q, int n, bool eallow)
{
    qtest_writel(q, EPWM_CTRL(n), eallow ? 0x11 : 0x01);
}

/* E4, sheets 113/103/114: reset values and identities */
static void test_reset_values(void)
{
    QTestState *q = start();

    for (int n = 0; n < 6; n++) {
        g_assert_cmphex(rw(q, EPWM(n) + TBCTL), ==, 0x83);
        g_assert_cmphex(rw(q, EPWM(n) + TBSTS), ==, 0);    /* CTRDIR 0h */
        g_assert_cmphex(qtest_readl(q, EPWM(n) + PID), ==, 0x44d10903);
        g_assert_cmphex(rw(q, EPWM(n) + PID + 2), ==, 0x44d1);
        g_assert_cmphex(rw(q, EPWM(n) + TBCNT), ==, 0);
    }
    for (int n = 0; n < 3; n++) {
        g_assert_cmphex(qtest_readl(q, ECAP(n) + ECCTL), ==, 0x60000);
        g_assert_cmphex(qtest_readl(q, ECAP(n) + PID), ==, 0x44d24100);
        g_assert_cmphex(qtest_readl(q, EQEP(n) + PID), ==, 0x44d31903);
        g_assert_cmphex(qtest_readl(q, EQEP(n) + 0x28), ==, 0);
    }
    qtest_quit(q);
}

/* the counter runs only with TB_CLKEN and CTRMODE != 3 */
static void test_tbclk_gate(void)
{
    QTestState *q = start();

    ww(q, EPWM(0) + TBCTL, TB_UP | 3);
    ww(q, EPWM(0) + TBPRD, 0xffff);         /* PRDLD 1: active */
    ww(q, EPWM(0) + TBCTL, TB_UP);
    qtest_clock_step(q, 10000);
    g_assert_cmpuint(rw(q, EPWM(0) + TBCNT), ==, 0);    /* TB_CLKEN 0 */
    ww(q, EPWM(0) + TBPRD, 0xffff);         /* again */
    tbclk_on(q, 0, false);
    qtest_clock_step(q, 1000 * TICK);
    g_assert_cmpuint(rw(q, EPWM(0) + TBCNT), ==, 1000);
    ww(q, EPWM(0) + TBCTL, TB_UP | 3);      /* frozen */
    qtest_clock_step(q, 1000 * TICK);
    g_assert_cmpuint(rw(q, EPWM(0) + TBCNT), ==, 1000);
    qtest_quit(q);
}

/* TBCLK = FICLK / (HSPCLKDIV x CLKDIV) */
static void test_tbclk_div(void)
{
    QTestState *q = start();

    tbclk_on(q, 1, false);
    ww(q, EPWM(1) + TBCTL, TB_UP);
    ww(q, EPWM(1) + TBCTL, TB_UP | 3);
    ww(q, EPWM(1) + TBPRD, 0xffff);
    ww(q, EPWM(1) + TBCTL, TB_UP | (2 << 7) | (3 << 10));   /* /4 x /8 */
    qtest_clock_step(q, 32 * TICK * 100);
    g_assert_cmpuint(rw(q, EPWM(1) + TBCNT), ==, 100);
    ww(q, EPWM(1) + TBCTL, TB_UP | 0x80);   /* the reset HSPCLKDIV: /2 */
    qtest_clock_step(q, 2 * TICK * 100);
    g_assert_cmpuint(rw(q, EPWM(1) + TBCNT), ==, 200);
    qtest_quit(q);
}

/* up, down and up-down counting; CTRDIR */
static void test_count_modes(void)
{
    QTestState *q = start();

    tbclk_on(q, 0, false);
    ww(q, EPWM(0) + TBCTL, TB_UP | 3);
    ww(q, EPWM(0) + TBCTL, TB_UP | 3);
    ww(q, EPWM(0) + TBPRD, 999);
    ww(q, EPWM(0) + TBCTL, TB_UP);
    qtest_clock_step(q, 1500 * TICK);       /* 0..999, 0..499 */
    g_assert_cmpuint(rw(q, EPWM(0) + TBCNT), ==, 500);
    g_assert_cmphex(rw(q, EPWM(0) + TBSTS) & 1, ==, 1);

    ww(q, EPWM(0) + TBCTL, TB_DOWN | 3);
    ww(q, EPWM(0) + TBCNT, 100);
    ww(q, EPWM(0) + TBCTL, TB_DOWN);
    qtest_clock_step(q, 101 * TICK);        /* 100..0, then TBPRD */
    g_assert_cmpuint(rw(q, EPWM(0) + TBCNT), ==, 999);
    g_assert_cmphex(rw(q, EPWM(0) + TBSTS) & 1, ==, 0);
    qtest_clock_step(q, 9 * TICK);
    g_assert_cmpuint(rw(q, EPWM(0) + TBCNT), ==, 990);

    ww(q, EPWM(0) + TBCTL, TB_UPDOWN | 3);
    ww(q, EPWM(0) + TBCNT, 0);
    ww(q, EPWM(0) + TBCTL, TB_UP | 3);
    ww(q, EPWM(0) + TBPRD, 1000);
    ww(q, EPWM(0) + TBCTL, TB_UPDOWN);
    qtest_clock_step(q, 1200 * TICK);       /* up to 1000, down to 800 */
    g_assert_cmpuint(rw(q, EPWM(0) + TBCNT), ==, 800);
    g_assert_cmphex(rw(q, EPWM(0) + TBSTS) & 1, ==, 0);
    qtest_clock_step(q, 900 * TICK);        /* down to 0, up to 100 */
    g_assert_cmpuint(rw(q, EPWM(0) + TBCNT), ==, 100);
    g_assert_cmphex(rw(q, EPWM(0) + TBSTS) & 1, ==, 1);
    qtest_quit(q);
}

/* CTRMAX latches at TBCNT = FFFFh, W1TC */
static void test_ctrmax(void)
{
    QTestState *q = start();

    tbclk_on(q, 0, false);
    ww(q, EPWM(0) + TBCTL, TB_UP | 3);
    ww(q, EPWM(0) + TBPRD, 0xffff);
    ww(q, EPWM(0) + TBCTL, TB_UP);
    ww(q, EPWM(0) + TBCNT, 0xfff0);
    g_assert_cmphex(rw(q, EPWM(0) + TBSTS) & 4, ==, 0);
    qtest_clock_step(q, 20 * TICK);
    g_assert_cmphex(rw(q, EPWM(0) + TBSTS) & 4, ==, 4);
    ww(q, EPWM(0) + TBSTS, 4);
    g_assert_cmphex(rw(q, EPWM(0) + TBSTS) & 4, ==, 0);
    qtest_quit(q);
}

/* TBPRD shadow (PRDLD 0) reads the shadow, loads at counter zero */
static void test_tbprd_shadow(void)
{
    QTestState *q = start();

    tbclk_on(q, 0, false);
    ww(q, EPWM(0) + TBCTL, TB_UP);
    ww(q, EPWM(0) + TBCTL, TB_UP | 3);
    ww(q, EPWM(0) + TBPRD, 99);             /* active */
    ww(q, EPWM(0) + TBCTL, TB_UP & ~8);     /* PRDLD 0 */
    ww(q, EPWM(0) + TBPRD, 199);            /* shadow */
    g_assert_cmpuint(rw(q, EPWM(0) + TBPRD), ==, 199);
    qtest_clock_step(q, 50 * TICK);         /* 50 */
    qtest_clock_step(q, 50 * TICK);         /* wrap at 99 -> 0: load */
    qtest_clock_step(q, 150 * TICK);
    g_assert_cmpuint(rw(q, EPWM(0) + TBCNT), ==, 150);  /* period 200 */
    ww(q, EPWM(0) + TBCTL, TB_UP);
    g_assert_cmpuint(rw(q, EPWM(0) + TBPRD), ==, 199);  /* active now */
    qtest_quit(q);
}

/* CMPA/CMPB events act on EPWMxA/B; up mode */
static void test_aq_up(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm0", "out");
    tbclk_on(q, 0, false);
    ww(q, EPWM(0) + TBCTL, TB_UP | 3);
    ww(q, EPWM(0) + TBPRD, 999);
    ww(q, EPWM(0) + CMPCTL, 0x50);          /* CMPA/CMPB immediate */
    ww(q, EPWM(0) + CMPA, 250);
    ww(q, EPWM(0) + CMPB, 750);
    ww(q, EPWM(0) + AQCTLA, 0x12);          /* ZRO set, CAU clear */
    ww(q, EPWM(0) + AQCTLB, 0x102);         /* ZRO set, CBU clear */
    ww(q, EPWM(0) + TBCTL, TB_UP);
    qtest_clock_step(q, 1001 * TICK);       /* past the wrap to 0 */
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_true(qtest_get_irq(q, 1));
    qtest_clock_step(q, 300 * TICK);        /* 301 */
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_true(qtest_get_irq(q, 1));
    qtest_clock_step(q, 500 * TICK);        /* 801 */
    g_assert_false(qtest_get_irq(q, 1));
    qtest_clock_step(q, 200 * TICK);        /* 1 of the next period */
    g_assert_true(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/* up-down mode, CAU sets and CAD clears: centred pulse */
static void test_aq_updown(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm2", "out");
    tbclk_on(q, 2, false);
    ww(q, EPWM(2) + TBCTL, TB_UP | 3);
    ww(q, EPWM(2) + TBPRD, 1000);
    ww(q, EPWM(2) + CMPCTL, 0x50);
    ww(q, EPWM(2) + CMPA, 600);
    ww(q, EPWM(2) + AQCTLA, 0x60);          /* CAU set, CAD clear */
    ww(q, EPWM(2) + TBCTL, TB_UPDOWN);
    qtest_clock_step(q, 500 * TICK);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_clock_step(q, 200 * TICK);        /* 700 up */
    g_assert_true(qtest_get_irq(q, 0));
    qtest_clock_step(q, 600 * TICK);        /* 700 down */
    g_assert_true(qtest_get_irq(q, 0));
    qtest_clock_step(q, 200 * TICK);        /* 500 down */
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/* simultaneous events in up mode: PRD over CAU (CMPA = TBPRD) */
static void test_aq_priority(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm0", "out");
    tbclk_on(q, 0, false);
    ww(q, EPWM(0) + TBCTL, TB_UP | 3);
    ww(q, EPWM(0) + TBPRD, 100);
    ww(q, EPWM(0) + CMPCTL, 0x50);
    ww(q, EPWM(0) + CMPA, 100);
    ww(q, EPWM(0) + AQCTLA, 0x18);          /* PRD set, CAU clear */
    ww(q, EPWM(0) + TBCTL, TB_UP);
    qtest_clock_step(q, 100 * TICK + 1);
    g_assert_true(qtest_get_irq(q, 0));     /* PRD won */
    qtest_quit(q);
}

/* CMPA shadow: SHDWAFULL until the load at zero */
static void test_cmp_shadow(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm0", "out");
    tbclk_on(q, 0, false);
    ww(q, EPWM(0) + TBCTL, TB_UP | 3);
    ww(q, EPWM(0) + TBPRD, 999);
    ww(q, EPWM(0) + AQCTLA, 0x12);          /* ZRO set, CAU clear */
    ww(q, EPWM(0) + CMPA, 200);             /* shadow (reset mode) */
    g_assert_cmphex(rw(q, EPWM(0) + CMPCTL) & 0x100, ==, 0x100);
    ww(q, EPWM(0) + TBCTL, TB_UP);
    qtest_clock_step(q, 1001 * TICK);       /* zero: loaded */
    g_assert_cmphex(rw(q, EPWM(0) + CMPCTL) & 0x100, ==, 0);
    /*
     * At that zero the active CMPA was still 0: CAU (clear) and ZRO (set)
     * together, CAU wins in up mode (Table 12-330): A stays low.
     */
    g_assert_false(qtest_get_irq(q, 0));
    qtest_clock_step(q, 1000 * TICK);       /* next zero, CMPA 200 */
    g_assert_true(qtest_get_irq(q, 0));
    ww(q, EPWM(0) + CMPA, 500);             /* shadow: not before zero */
    qtest_clock_step(q, 300 * TICK);        /* 301 */
    g_assert_false(qtest_get_irq(q, 0));    /* cleared at 200 */
    g_assert_cmpuint(rw(q, EPWM(0) + CMPA), ==, 500);   /* the shadow */
    /* a 32-bit CMPA:CMPAHR write fills the shadow too (E19/E20) */
    qtest_clock_step(q, 1000 * TICK);
    qtest_writel(q, EPWM(0) + CMPAHR, (300u << 16) | 0x8000);
    g_assert_cmphex(rw(q, EPWM(0) + CMPCTL) & 0x100, ==, 0x100);
    g_assert_cmphex(rw(q, EPWM(0) + CMPAHR), ==, 0x8000);
    qtest_quit(q);
}

/* software forces */
static void test_sw_force(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm0", "out");
    ww(q, EPWM(0) + AQSFRC, 0x06);          /* OTSFA, ACTSFA = set */
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmphex(rw(q, EPWM(0) + AQSFRC), ==, 0x02);  /* OTSFA reads 0 */
    ww(q, EPWM(0) + AQSFRC, 0x07);          /* toggle */
    g_assert_false(qtest_get_irq(q, 0));
    /* continuous force, immediate (RLDCSF 3) */
    ww(q, EPWM(0) + AQSFRC, 0xc0);
    ww(q, EPWM(0) + AQCSFRC, 0x8);          /* CSFB high */
    g_assert_true(qtest_get_irq(q, 1));
    /* shadowed (RLDCSF 0): only at the next counter zero */
    tbclk_on(q, 0, false);
    ww(q, EPWM(0) + TBCTL, TB_UP | 3);
    ww(q, EPWM(0) + TBPRD, 99);
    ww(q, EPWM(0) + AQSFRC, 0x00);
    ww(q, EPWM(0) + AQCSFRC, 0x4);          /* CSFB low (shadow) */
    g_assert_true(qtest_get_irq(q, 1));
    ww(q, EPWM(0) + TBCTL, TB_UP);
    qtest_clock_step(q, 101 * TICK);
    g_assert_false(qtest_get_irq(q, 1));
    qtest_quit(q);
}

/* E40-E42: event trigger, INTPRD 2, ETINT to GIC SPI 310 + n */
static void test_etint(void)
{
    QTestState *q = start();

    gic_edge(q, 311);
    tbclk_on(q, 1, false);
    ww(q, EPWM(1) + TBCTL, TB_UP | 3);
    ww(q, EPWM(1) + TBPRD, 99);
    ww(q, EPWM(1) + ETSEL, 0x9);            /* INTEN, INTSEL zero */
    ww(q, EPWM(1) + ETPS, 2);
    ww(q, EPWM(1) + TBCTL, TB_UP);
    qtest_clock_step(q, 101 * TICK);        /* first zero */
    g_assert_cmphex(rw(q, EPWM(1) + ETPS), ==, 0x6);    /* INTCNT 1 */
    g_assert_false(gic_pending(q, 311));
    qtest_clock_step(q, 100 * TICK);        /* second: interrupt */
    g_assert_cmphex(rw(q, EPWM(1) + ETFLG), ==, 1);
    g_assert_true(gic_pending(q, 311));
    g_assert_cmphex(rw(q, EPWM(1) + ETPS), ==, 0x2);
    gic_unpend(q, 311);
    qtest_clock_step(q, 200 * TICK);        /* two more: held at 2 */
    g_assert_false(gic_pending(q, 311));
    g_assert_cmphex(rw(q, EPWM(1) + ETPS), ==, 0xa);
    ww(q, EPWM(1) + ETCLR, 1);              /* the pending one fires */
    g_assert_true(gic_pending(q, 311));
    g_assert_cmphex(rw(q, EPWM(1) + ETFLG), ==, 1);
    g_assert_cmphex(rw(q, EPWM(1) + ETCLR), ==, 0);
    qtest_quit(q);
}

/* ETFRC counts an event; INTPRD 0 ignores it */
static void test_etfrc(void)
{
    QTestState *q = start();

    gic_edge(q, 310);
    ww(q, EPWM(0) + ETSEL, 0x9);
    ww(q, EPWM(0) + ETFRC, 1);              /* INTPRD 0: ignored */
    g_assert_cmphex(rw(q, EPWM(0) + ETPS), ==, 0);
    ww(q, EPWM(0) + ETPS, 1);
    ww(q, EPWM(0) + ETFRC, 1);
    g_assert_true(gic_pending(q, 310));
    g_assert_cmphex(rw(q, EPWM(0) + ETFLG), ==, 1);
    qtest_quit(q);
}

/*
 * SOCA/SOCB pulse generators (TRM 12.4.2.3.8.3, Figures 12-291/12-292;
 * TRM 12.4.2). ETSEL SOCASEL
 * 10:8, SOCAEN 11, SOCBSEL 14:12, SOCBEN 15; ETPS SOCAPRD 9:8, SOCACNT
 * 11:10, SOCBPRD 13:12, SOCBCNT 15:14; ETFLG/ETCLR/ETFRC SOCA 2, SOCB 3.
 * The pulses: the EPWM's GPIO outputs "soc" 0 / 1, counted by rising edge.
 */
#define ET_SOCA     (1u << 2)
#define ET_SOCB     (1u << 3)
#define SOCACNT(v)  (((v) >> 10) & 3)
#define SOCBCNT(v)  (((v) >> 14) & 3)

/*
 * SOCAEN = 0 stops the pulses while SOCACNT still counts up to
 * SOCAPRD and holds there; enabled, the pulses are continuous: ETFLG.SOCA
 * latches one but does not stop the next (unlike ETFLG.INT).
 */
static void test_soc_enable(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm1", "soc");
    tbclk_on(q, 1, false);
    ww(q, EPWM(1) + TBCTL, TB_UP | 3);
    ww(q, EPWM(1) + TBPRD, 99);
    /* SOCA: zero, SOCAEN 0, SOCAPRD 2; SOCB: zero, SOCBEN 0, SOCBPRD 1 */
    ww(q, EPWM(1) + ETSEL, (1 << 8) | (1 << 12));
    ww(q, EPWM(1) + ETPS, (2 << 8) | (1 << 12));
    ww(q, EPWM(1) + TBCTL, TB_UP);
    qtest_clock_step(q, 101 * TICK);        /* first zero */
    g_assert_cmpuint(SOCACNT(rw(q, EPWM(1) + ETPS)), ==, 1);
    g_assert_cmpuint(SOCBCNT(rw(q, EPWM(1) + ETPS)), ==, 1);
    qtest_clock_step(q, 200 * TICK);        /* two more: held at 2 / 1 */
    g_assert_cmphex(rw(q, EPWM(1) + ETPS), ==,
                    (1 << 14) | (1 << 12) | (2 << 10) | (2 << 8));
    g_assert_cmphex(rw(q, EPWM(1) + ETFLG), ==, 0);
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 0);
    g_assert_cmpuint(qtest_get_irq_raises(q, 1), ==, 0);
    /* SOCAEN 1: the held count pulses SOCA, SOCACNT clears */
    ww(q, EPWM(1) + ETSEL, (1 << 11) | (1 << 8) | (1 << 12));
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 1);
    g_assert_cmpuint(SOCACNT(rw(q, EPWM(1) + ETPS)), ==, 0);
    g_assert_cmphex(rw(q, EPWM(1) + ETFLG), ==, ET_SOCA);
    /* every second zero from now on, the flag still set */
    qtest_clock_step(q, 400 * TICK);
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 3);
    g_assert_cmphex(rw(q, EPWM(1) + ETFLG), ==, ET_SOCA);
    g_assert_cmpuint(qtest_get_irq_raises(q, 1), ==, 0);    /* SOCBEN 0 */
    ww(q, EPWM(1) + ETCLR, ET_SOCA);
    g_assert_cmphex(rw(q, EPWM(1) + ETFLG), ==, 0);
    g_assert_cmphex(rw(q, EPWM(1) + ETCLR), ==, 0);
    /* SOCAEN 0 again: no more pulses, the count holds at SOCAPRD */
    ww(q, EPWM(1) + ETSEL, (1 << 8) | (1 << 12));
    qtest_clock_step(q, 400 * TICK);
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 3);
    g_assert_cmpuint(SOCACNT(rw(q, EPWM(1) + ETPS)), ==, 2);
    g_assert_cmphex(rw(q, EPWM(1) + ETFLG), ==, 0);
    /* ETFRC.SOCB counts like an event; SOCBEN 1 then pulses */
    ww(q, EPWM(1) + TBCTL, TB_UP | 3);
    ww(q, EPWM(1) + ETSEL, (1 << 15) | (1 << 12));
    g_assert_cmpuint(qtest_get_irq_raises(q, 1), ==, 1);
    ww(q, EPWM(1) + ETFRC, ET_SOCB);
    g_assert_cmpuint(qtest_get_irq_raises(q, 1), ==, 2);
    g_assert_cmphex(rw(q, EPWM(1) + ETFLG), ==, ET_SOCB);
    g_assert_cmphex(rw(q, EPWM(1) + ETFRC), ==, 0);
    /* SOCAPRD 0: ETFRC.SOCA ignored */
    ww(q, EPWM(1) + ETPS, 0);
    ww(q, EPWM(1) + ETSEL, (1 << 11) | (1 << 8));
    ww(q, EPWM(1) + ETFRC, ET_SOCA);
    g_assert_cmphex(rw(q, EPWM(1) + ETPS), ==, 0);
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 3);
    qtest_quit(q);
}

/*
 * SOCA and SOCB start on the interrupt's events: zero, period, CMPA
 * up / down, CMPB up / down (SOCxSEL 1, 2, 4-7; 0 and 3 no event). Up-down
 * TBPRD 100, CMPA 30, CMPB 60: each event once per 200-tick cycle, the
 * window starting 5 ticks off any event. SOCAPRD = SOCBPRD = 1.
 */
static void test_soc_events(void)
{
    static const struct {
        unsigned sel;
        unsigned at;        /* ticks into the cycle (documentation) */
    } ev[] = {
        { 1, 0 }, { 2, 100 }, { 4, 30 }, { 5, 170 }, { 6, 60 }, { 7, 140 },
    };
    QTestState *q = start();
    unsigned na = 0, nb = 0;

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm2", "soc");
    tbclk_on(q, 2, false);
    ww(q, EPWM(2) + TBCTL, TB_UPDOWN | 3);
    ww(q, EPWM(2) + TBPRD, 100);
    ww(q, EPWM(2) + CMPCTL, 0x50);          /* CMPA/CMPB immediate */
    ww(q, EPWM(2) + CMPA, 30);
    ww(q, EPWM(2) + CMPB, 60);
    ww(q, EPWM(2) + ETPS, (1 << 12) | (1 << 8));
    ww(q, EPWM(2) + TBCTL, TB_UPDOWN);
    qtest_clock_step(q, 5 * TICK);
    for (int i = 0; i < ARRAY_SIZE(ev); i++) {
        /* SOCA on this event, SOCB on the next one in the list */
        unsigned bsel = ev[(i + 1) % ARRAY_SIZE(ev)].sel;

        ww(q, EPWM(2) + ETSEL, (1 << 15) | (bsel << 12) | (1 << 11) |
                               (ev[i].sel << 8));
        qtest_clock_step(q, 200 * TICK);
        g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, ++na);
        g_assert_cmpuint(qtest_get_irq_raises(q, 1), ==, ++nb);
        g_assert_cmphex(rw(q, EPWM(2) + ETFLG), ==, ET_SOCA | ET_SOCB);
        ww(q, EPWM(2) + ETCLR, ET_SOCA | ET_SOCB);
    }
    /* SOCxSEL 0 and 3: no event */
    ww(q, EPWM(2) + ETSEL, (1 << 15) | (3 << 12) | (1 << 11));
    qtest_clock_step(q, 400 * TICK);
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, na);
    g_assert_cmpuint(qtest_get_irq_raises(q, 1), ==, nb);
    g_assert_cmphex(rw(q, EPWM(2) + ETFLG), ==, 0);
    /* the SOCA pulse at CMPA up comes at TBCNT = 30, not before */
    ww(q, EPWM(2) + TBCTL, TB_UPDOWN | 3);
    ww(q, EPWM(2) + TBCNT, 0);
    ww(q, EPWM(2) + ETSEL, (1 << 11) | (4 << 8));
    ww(q, EPWM(2) + TBCTL, TB_UPDOWN);
    qtest_clock_step(q, 29 * TICK);
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, na);
    qtest_clock_step(q, 2 * TICK);
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, na + 1);
    qtest_quit(q);
}

/* E31-E38: trip zones (EALLOW, OST, CBC, TRIPZINT SPI 316 + n) */
static void test_trip_zone(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm0", "out");
    gic_edge(q, 316);
    ww(q, EPWM(0) + TZSEL, 0x0101);         /* EALLOW 0: ignored */
    g_assert_cmphex(rw(q, EPWM(0) + TZSEL), ==, 0);
    tbclk_on(q, 0, true);
    ww(q, EPWM(0) + TZSEL, 0x0100);         /* TZ0 one-shot */
    ww(q, EPWM(0) + TZCTL, 0x2);            /* TZA force low */
    ww(q, EPWM(0) + TZEINT, 0x4);           /* OST */
    ww(q, EPWM(0) + AQSFRC, 0xc0);
    ww(q, EPWM(0) + AQCSFRC, 0x2);          /* A high */
    g_assert_true(qtest_get_irq(q, 0));
    qtest_set_irq_in(q, "/machine/soc", "epwm-tz", 0, 0);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_cmphex(rw(q, EPWM(0) + TZFLG), ==, 0x5);
    g_assert_true(gic_pending(q, 316));
    qtest_set_irq_in(q, "/machine/soc", "epwm-tz", 0, 1);
    g_assert_false(qtest_get_irq(q, 0));    /* latched until TZCLR */
    ww(q, EPWM(0) + TZCLR, 0x5);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmphex(rw(q, EPWM(0) + TZFLG), ==, 0);
    g_assert_cmphex(rw(q, EPWM(0) + TZCLR), ==, 0);

    /* cycle-by-cycle: ends at counter zero once the input is high */
    ww(q, EPWM(0) + TZSEL, 0x0001);
    ww(q, EPWM(0) + TZCTL, 0x1 << 2 | 0x2); /* TZB high, TZA low */
    ww(q, EPWM(0) + TBCTL, TB_UP | 3);
    ww(q, EPWM(0) + TBPRD, 99);
    ww(q, EPWM(0) + TBCTL, TB_UP);
    ww(q, EPWM(0) + TZFRC, 0x2);            /* force a CBC trip */
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_true(qtest_get_irq(q, 1));
    g_assert_cmphex(rw(q, EPWM(0) + TZFLG) & 2, ==, 2);
    qtest_clock_step(q, 101 * TICK);        /* zero: trip over */
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmphex(rw(q, EPWM(0) + TZFLG) & 2, ==, 2);  /* flag stays */
    qtest_quit(q);
}

/* E26-E29: dead band, classic active-high complementary (POLSEL 2) */
static void test_dead_band(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm0", "out");
    tbclk_on(q, 0, false);
    ww(q, EPWM(0) + DBCTL, 0x0b);           /* OUT_MODE 3, POLSEL 2 */
    ww(q, EPWM(0) + DBRED, 50);
    ww(q, EPWM(0) + DBFED, 30);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_true(qtest_get_irq(q, 1));     /* B = not FED(A) */
    ww(q, EPWM(0) + TBCTL, TB_UP | 3);
    ww(q, EPWM(0) + TBPRD, 999);
    ww(q, EPWM(0) + CMPCTL, 0x50);
    ww(q, EPWM(0) + CMPA, 500);
    ww(q, EPWM(0) + AQCTLA, 0x12);          /* ZRO set, CAU clear */
    ww(q, EPWM(0) + TBCTL, TB_UP);
    qtest_clock_step(q, 1000 * TICK + 4);   /* A rises at zero */
    g_assert_false(qtest_get_irq(q, 0));    /* RED: not yet */
    g_assert_false(qtest_get_irq(q, 1));    /* B falls at once */
    qtest_clock_step(q, 50 * TICK);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_clock_step(q, 450 * TICK);        /* A falls at 500 */
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_false(qtest_get_irq(q, 1));    /* FED: B rises 30 later */
    qtest_clock_step(q, 30 * TICK);
    g_assert_true(qtest_get_irq(q, 1));
    qtest_quit(q);
}

/* E13-E15: sync chain EPWM0 -> EPWM1 (SWFSYNC, PHSEN, TBPHS, SYNCI) */
static void test_sync(void)
{
    QTestState *q = start();

    ww(q, EPWM(1) + TBPHS, 1234);
    ww(q, EPWM(1) + TBCTL, TB_UP | 3 | TB_PHSEN);
    ww(q, EPWM(0) + TBCTL, TB_UP | 3 | TB_SWFSYNC);  /* SYNCOSEL 0 */
    g_assert_cmpuint(rw(q, EPWM(1) + TBCNT), ==, 1234);
    g_assert_cmphex(rw(q, EPWM(1) + TBSTS) & 2, ==, 2);
    g_assert_cmphex(rw(q, EPWM(0) + TBCTL) & TB_SWFSYNC, ==, 0);
    /* EPWM3's SYNCI: the pin (SYNCIN_SEL 0) or EPWM2's SYNCO (1) */
    ww(q, EPWM(3) + TBPHS, 77);
    ww(q, EPWM(3) + TBCTL, TB_UP | 3 | TB_PHSEN);
    ww(q, EPWM(2) + TBCTL, TB_UP | 3 | TB_SWFSYNC);
    g_assert_cmpuint(rw(q, EPWM(3) + TBCNT), ==, 0);
    qtest_set_irq_in(q, "/machine/soc", "epwm-synci", 1, 1);
    g_assert_cmpuint(rw(q, EPWM(3) + TBCNT), ==, 77);
    qtest_set_irq_in(q, "/machine/soc", "epwm-synci", 1, 0);
    ww(q, EPWM(3) + TBCNT, 0);
    qtest_writel(q, EPWM3_CTRL, 0x100);
    ww(q, EPWM(2) + TBCTL, TB_UP | 3 | TB_SWFSYNC);
    g_assert_cmpuint(rw(q, EPWM(3) + TBCNT), ==, 77);
    qtest_quit(q);
}

/* E44 + HRCTL: HRPWM registers stored (HRCTL under EALLOW) */
static void test_hrpwm_regs(void)
{
    QTestState *q = start();

    ww(q, EPWM(4) + HRCTL, 0xf);
    g_assert_cmphex(rw(q, EPWM(4) + HRCTL), ==, 0);
    tbclk_on(q, 4, true);
    ww(q, EPWM(4) + HRCTL, 0xffff);
    g_assert_cmphex(rw(q, EPWM(4) + HRCTL), ==, 0xf);
    ww(q, EPWM(4) + 0x04, 0xffff);          /* TBPHSHR */
    g_assert_cmphex(rw(q, EPWM(4) + 0x04), ==, 0xff00);
    qtest_quit(q);
}

/* C3, C8, C9, C19: capture of rising/falling edges, CEVT2 interrupt */
static void test_ecap_capture(void)
{
    QTestState *q = start();

    gic_edge(q, 325);
    qtest_writel(q, ECAP(0) + ECCTL, 0x60000 | TSCNTSTP | CAPLDEN | 0x4);
    qtest_writel(q, ECAP(0) + ECINT_EN_FLG, 0x4);   /* CEVT2 */
    qtest_clock_step(q, 1000);
    qtest_set_irq_in(q, "/machine/soc", "ecap-in", 0, 1);
    qtest_clock_step(q, 2000);
    qtest_set_irq_in(q, "/machine/soc", "ecap-in", 0, 0);
    g_assert_cmpuint(qtest_readl(q, ECAP(0) + CAP(2)) -
                     qtest_readl(q, ECAP(0) + CAP(1)), ==, 2000 / TICK);
    g_assert_cmphex(qtest_readl(q, ECAP(0) + ECINT_EN_FLG) >> 16, ==, 0x7);
    g_assert_true(gic_pending(q, 325));
    /* clear CEVT1/2 and INT: no new pulse */
    gic_unpend(q, 325);
    qtest_writel(q, ECAP(0) + ECINT_CLR_FRC, 0x7);
    g_assert_cmphex(qtest_readl(q, ECAP(0) + ECINT_EN_FLG) >> 16, ==, 0);
    g_assert_false(gic_pending(q, 325));
    /* C19: INT cleared while CEVT2 still set: another pulse */
    qtest_writel(q, ECAP(0) + ECINT_CLR_FRC, 0x40000);  /* force CEVT2 */
    g_assert_true(gic_pending(q, 325));
    gic_unpend(q, 325);
    qtest_writew(q, ECAP(0) + ECINT_CLR_FRC, 0x1);      /* INT only */
    g_assert_true(gic_pending(q, 325));
    qtest_quit(q);
}

/* C10, C11: one-shot after two events, re-arm */
static void test_ecap_oneshot(void)
{
    QTestState *q = start();
    uint32_t c3;

    /* CONT_ONESHT, STOPVALUE 1, all rising, loads on */
    qtest_writel(q, ECAP(1) + ECCTL, (1 << 16) | (1 << 17) | TSCNTSTP |
                 CAPLDEN);
    for (int i = 0; i < 4; i++) {
        qtest_clock_step(q, 800);
        qtest_set_irq_in(q, "/machine/soc", "ecap-in", 1, 1);
        qtest_clock_step(q, 800);
        qtest_set_irq_in(q, "/machine/soc", "ecap-in", 1, 0);
    }
    g_assert_cmpuint(qtest_readl(q, ECAP(1) + CAP(1)), !=, 0);
    g_assert_cmpuint(qtest_readl(q, ECAP(1) + CAP(2)), !=, 0);
    g_assert_cmpuint(qtest_readl(q, ECAP(1) + CAP(3)), ==, 0);
    g_assert_cmphex(qtest_readl(q, ECAP(1) + ECINT_EN_FLG) >> 16, ==, 0x6);
    qtest_writew(q, ECAP(1) + ECCTL + 2, ((1 << 16) | (1 << 17) | TSCNTSTP |
                                         (1 << 19)) >> 16);  /* REARM */
    g_assert_cmphex(qtest_readl(q, ECAP(1) + ECCTL) & (1 << 19), ==, 0);
    qtest_clock_step(q, 800);
    qtest_set_irq_in(q, "/machine/soc", "ecap-in", 1, 1);
    c3 = qtest_readl(q, ECAP(1) + CAP(1));
    g_assert_cmpuint(c3, >, qtest_readl(q, ECAP(1) + CAP(2)));
    qtest_quit(q);
}

/* C12: delta mode (CTRRST1): CAP2 is the time since event 1 */
static void test_ecap_delta(void)
{
    QTestState *q = start();

    qtest_writel(q, ECAP(2) + ECCTL, 0x60000 | TSCNTSTP | CAPLDEN | 0x2);
    qtest_clock_step(q, 5000);
    qtest_set_irq_in(q, "/machine/soc", "ecap-in", 2, 1);
    qtest_set_irq_in(q, "/machine/soc", "ecap-in", 2, 0);
    qtest_clock_step(q, 4000);
    qtest_set_irq_in(q, "/machine/soc", "ecap-in", 2, 1);
    g_assert_cmpuint(qtest_readl(q, ECAP(2) + CAP(2)), ==, 4000 / TICK);
    qtest_quit(q);
}

/* C7: prescaler divide by 4 (EVTFLTPS 2): one event per 4 edges in */
static void test_ecap_prescale(void)
{
    QTestState *q = start();

    qtest_writel(q, ECAP(0) + ECCTL, 0x60000 | TSCNTSTP | CAPLDEN |
                 (2 << 9));
    for (int i = 0; i < 8; i++) {
        qtest_clock_step(q, 100);
        qtest_set_irq_in(q, "/machine/soc", "ecap-in", 0, 1);
        qtest_clock_step(q, 100);
        qtest_set_irq_in(q, "/machine/soc", "ecap-in", 0, 0);
    }
    /* prescaled rising edges after edges 2 and 6 (toggles at 2, 4, 6, 8) */
    g_assert_cmphex(qtest_readl(q, ECAP(0) + ECINT_EN_FLG) >> 16, ==, 0x6);
    g_assert_cmpuint(qtest_readl(q, ECAP(0) + CAP(2)) -
                     qtest_readl(q, ECAP(0) + CAP(1)), ==, 800 / TICK);
    qtest_quit(q);
}

/* C15-C17: APWM: period CAP1 + 1, high while TSCNT < CAP2, shadows */
static void test_ecap_apwm(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/ecap0", "apwm");
    qtest_writel(q, ECAP(0) + ECCTL, 0x60000 | CAP_APWM);
    qtest_writel(q, ECAP(0) + CAP(1), 999);
    qtest_writel(q, ECAP(0) + CAP(2), 250);
    g_assert_cmpuint(qtest_readl(q, ECAP(0) + CAP(3)), ==, 999);
    g_assert_true(qtest_get_irq(q, 0));     /* TSCNT 0 < 250 */
    qtest_writel(q, ECAP(0) + ECCTL, 0x60000 | CAP_APWM | TSCNTSTP);
    qtest_clock_step(q, 200 * TICK);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_clock_step(q, 100 * TICK);        /* 300 */
    g_assert_false(qtest_get_irq(q, 0));
    qtest_writel(q, ECAP(0) + CAP(4), 500); /* shadow: at the period */
    qtest_clock_step(q, 800 * TICK);        /* 100 of period 2 */
    g_assert_cmpuint(qtest_readl(q, ECAP(0) + CAP(2)), ==, 500);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmphex(qtest_readl(q, ECAP(0) + ECINT_EN_FLG) >> 16, ==, 0xc0);
    qtest_clock_step(q, 300 * TICK);        /* 400 < 500 */
    g_assert_true(qtest_get_irq(q, 0));
    qtest_writel(q, ECAP(0) + ECCTL, 0x60000 | CAP_APWM | TSCNTSTP |
                 (1u << 26));               /* APWMPOL: active low */
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/* C4, C5: SWSYNC loads TSCNT from CNTPHS with SYNCI_EN */
static void test_ecap_swsync(void)
{
    QTestState *q = start();

    qtest_writel(q, ECAP(0) + CNTPHS, 0x12345678);
    qtest_writel(q, ECAP(0) + ECCTL, 0x60000 | (1 << 24));
    g_assert_cmphex(qtest_readl(q, ECAP(0) + TSCNT), ==, 0);
    qtest_writel(q, ECAP(0) + ECCTL, 0x60000 | (1 << 21) | (1 << 24));
    g_assert_cmphex(qtest_readl(q, ECAP(0) + TSCNT), ==, 0x12345678);
    g_assert_cmphex(qtest_readl(q, ECAP(0) + ECCTL) & (1 << 24), ==, 0);
    qtest_quit(q);
}

/* C13: counter overflow flag and interrupt */
static void test_ecap_overflow(void)
{
    QTestState *q = start();

    gic_edge(q, 326);
    qtest_writel(q, ECAP(1) + TSCNT, 0xffffff00);
    qtest_writel(q, ECAP(1) + ECINT_EN_FLG, 0x20);
    qtest_writel(q, ECAP(1) + ECCTL, 0x60000 | TSCNTSTP);
    qtest_clock_step(q, 0x100 * TICK + 4);
    g_assert_cmphex(qtest_readl(q, ECAP(1) + ECINT_EN_FLG) >> 16, ==, 0x21);
    g_assert_true(gic_pending(q, 326));
    qtest_quit(q);
}

/* Q25, Q28: EQEP flags force/clear, INT gating, SPI 322 + n; R/W masks */
static void test_eqep_regs(void)
{
    QTestState *q = start();

    gic_edge(q, 323);
    qtest_writel(q, EQEP(1) + 0x28, 0xffffffff);
    g_assert_cmphex(qtest_readl(q, EQEP(1) + 0x28), ==, 0xffffffe0);
    qtest_writel(q, EQEP(1) + 0x10, 0x1234);        /* QPOSILAT: R */
    g_assert_cmphex(qtest_readl(q, EQEP(1) + 0x10), ==, 0);
    qtest_writel(q, EQEP(1) + 0x30, 0x800);         /* UTOI_EN */
    qtest_writel(q, EQEP(1) + 0x34, 0x08000000);    /* UTOI_FRC */
    g_assert_cmphex(qtest_readl(q, EQEP(1) + 0x30), ==, 0x08010800);
    g_assert_true(gic_pending(q, 323));
    qtest_writel(q, EQEP(1) + 0x34, 0x801);         /* clear UTOI, INT */
    g_assert_cmphex(qtest_readl(q, EQEP(1) + 0x30), ==, 0x800);
    g_assert_cmphex(qtest_readl(q, EQEP(1) + 0x34), ==, 0);
    qtest_quit(q);
}

/* reset: a system reset returns the counters and pins to reset */
static void test_reset(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm5", "out");
    tbclk_on(q, 5, false);
    ww(q, EPWM(5) + AQSFRC, 0x06);
    ww(q, EPWM(5) + TBCTL, TB_UP | 3);
    ww(q, EPWM(5) + TBPRD, 500);
    ww(q, EPWM(5) + TBCTL, TB_UP);
    qtest_clock_step(q, 100 * TICK);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_qmp_assert_success(q, "{'execute': 'system_reset'}");
    qtest_clock_step(q, 100 * TICK);
    g_assert_cmphex(rw(q, EPWM(5) + TBCTL), ==, 0x83);
    g_assert_cmpuint(rw(q, EPWM(5) + TBCNT), ==, 0);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/*
 * TRM 5.5.13.3 / 5.5.12.3: EPWM5's SYNCO is ECAP0's SYNCI, and the ECAP
 * sync inputs are daisy-chained (ECAP0 SYNCO to ECAP1, ECAP1 to ECAP2;
 * HW-VERIFY mark (ecap) in ti-j784s4.c for the ECAP-to-ECAP links)
 */
static void test_ecap_sync_chain(void)
{
    QTestState *q = start();

    for (int n = 0; n < 3; n++) {
        qtest_writel(q, ECAP(n) + CNTPHS, 0x1000 * (n + 1));
        /* SYNCI_EN, SYNCO_SEL 0 (pass SYNCI on), counter stopped */
        qtest_writel(q, ECAP(n) + ECCTL, 0x60000 | (1 << 21));
        g_assert_cmphex(qtest_readl(q, ECAP(n) + TSCNT), ==, 0);
    }
    ww(q, EPWM(5) + TBCTL, TB_UP | 3 | TB_SWFSYNC);  /* SYNCOSEL 0 */
    for (int n = 0; n < 3; n++) {
        g_assert_cmphex(qtest_readl(q, ECAP(n) + TSCNT), ==,
                        0x1000 * (n + 1));
    }
    qtest_quit(q);
}

/* PSC0 LPSC n to state @next (PD 0 GP_Core_CTL) */
static bool lpsc_set(QTestState *q, int lpsc, uint32_t next)
{
    const uint64_t psc = 0x00400000;

    qtest_writel(q, psc + 0x300, 1);
    qtest_writel(q, psc + 0xa00 + 4 * lpsc,
                 (qtest_readl(q, psc + 0xa00 + 4 * lpsc) & ~0x1fu) | next);
    qtest_writel(q, psc + 0x120, 1);
    return (qtest_readl(q, psc + 0x800 + 4 * lpsc) & 0x1f) == next;
}

/*
 * TRM 5.2.2 Table 5-11: EPWM0-5, ECAP0-2 and EQEP0-2 are LPSC_PER_motor 6
 * (PD 0). Its module reset (SwRstDisable, SyncReset; not Disable) resets
 * all twelve; CTRL_MMR0 EPWMn_CTRL is not reset and still gates TBCLK.
 */
static void test_motor_lpsc_reset(void)
{
    QTestState *q = start();

    g_assert_true(lpsc_set(q, 6, 3));
    for (uint32_t st = 0; st <= 2; st++) {
        bool reset = st < 2;

        tbclk_on(q, 0, false);
        for (int n = 0; n < 6; n++) {
            ww(q, EPWM(n) + TBPHS, 0x100 + n);
            ww(q, EPWM(n) + TBCTL, TB_UP | 3);
        }
        for (int n = 0; n < 3; n++) {
            qtest_writel(q, ECAP(n) + CNTPHS, 0x200 + n);
            qtest_writel(q, EQEP(n) + 0x28, 0xffffffff);
        }
        g_assert_true(lpsc_set(q, 6, st));
        g_assert_true(lpsc_set(q, 6, 3));
        for (int n = 0; n < 6; n++) {
            g_assert_cmphex(rw(q, EPWM(n) + TBPHS), ==, reset ? 0 : 0x100 + n);
            g_assert_cmphex(rw(q, EPWM(n) + TBCTL), ==,
                            reset ? 0x83 : (TB_UP | 3));
        }
        for (int n = 0; n < 3; n++) {
            g_assert_cmphex(qtest_readl(q, ECAP(n) + CNTPHS), ==,
                            reset ? 0 : 0x200 + n);
            g_assert_cmphex(qtest_readl(q, EQEP(n) + 0x28), ==,
                            reset ? 0 : 0xffffffe0);
        }
        /* EPWM0_CTRL TB_CLKEN (1 since tbclk_on) still runs the counter */
        g_assert_cmphex(qtest_readl(q, EPWM_CTRL(0)), ==, 1);
        ww(q, EPWM(0) + TBCTL, TB_UP | 3);
        ww(q, EPWM(0) + TBPRD, 0xffff);
        ww(q, EPWM(0) + TBCNT, 0);
        ww(q, EPWM(0) + TBCTL, TB_UP);
        qtest_clock_step(q, 1000 * TICK);
        g_assert_cmpuint(rw(q, EPWM(0) + TBCNT), ==, 1000);
        ww(q, EPWM(0) + TBCTL, TB_UP | 3);
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("j784s4-epwm/reset-values", test_reset_values);
    qtest_add_func("j784s4-epwm/tbclk-gate", test_tbclk_gate);
    qtest_add_func("j784s4-epwm/tbclk-div", test_tbclk_div);
    qtest_add_func("j784s4-epwm/count-modes", test_count_modes);
    qtest_add_func("j784s4-epwm/ctrmax", test_ctrmax);
    qtest_add_func("j784s4-epwm/tbprd-shadow", test_tbprd_shadow);
    qtest_add_func("j784s4-epwm/aq-up", test_aq_up);
    qtest_add_func("j784s4-epwm/aq-updown", test_aq_updown);
    qtest_add_func("j784s4-epwm/aq-priority", test_aq_priority);
    qtest_add_func("j784s4-epwm/cmp-shadow", test_cmp_shadow);
    qtest_add_func("j784s4-epwm/sw-force", test_sw_force);
    qtest_add_func("j784s4-epwm/etint", test_etint);
    qtest_add_func("j784s4-epwm/etfrc", test_etfrc);
    qtest_add_func("j784s4-epwm/soc-enable", test_soc_enable);
    qtest_add_func("j784s4-epwm/soc-events", test_soc_events);
    qtest_add_func("j784s4-epwm/trip-zone", test_trip_zone);
    qtest_add_func("j784s4-epwm/dead-band", test_dead_band);
    qtest_add_func("j784s4-epwm/sync", test_sync);
    qtest_add_func("j784s4-epwm/hrpwm-regs", test_hrpwm_regs);
    qtest_add_func("j784s4-epwm/reset", test_reset);
    qtest_add_func("j784s4-ecap/capture", test_ecap_capture);
    qtest_add_func("j784s4-ecap/oneshot", test_ecap_oneshot);
    qtest_add_func("j784s4-ecap/delta", test_ecap_delta);
    qtest_add_func("j784s4-ecap/prescale", test_ecap_prescale);
    qtest_add_func("j784s4-ecap/apwm", test_ecap_apwm);
    qtest_add_func("j784s4-ecap/swsync", test_ecap_swsync);
    qtest_add_func("j784s4-ecap/overflow", test_ecap_overflow);
    qtest_add_func("j784s4-eqep/regs", test_eqep_regs);
    qtest_add_func("j784s4-ecap/sync-chain", test_ecap_sync_chain);
    qtest_add_func("j784s4-motor/lpsc-reset", test_motor_lpsc_reset);
    return g_test_run();
}
