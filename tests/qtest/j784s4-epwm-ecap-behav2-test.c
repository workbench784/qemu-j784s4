/*
 * QTest: J784S4 EPWM0-5 and ECAP0-2 behaviours, second part: the
 * behaviours that
 * j784s4-epwm-ecap-test and j784s4-epwm-ecap-behav-test left partial or
 * missing. Expectations from TI's documents only: TRM SPRUJ52E 12.4.1,
 * 12.4.2, 5.2.2 Table 5-11 and 5.3.2 (module resets); the register
 * workbook J784S4_Registers_Public_20250808 sheets 113_EPWM0, 103_ECAP0,
 * 76_CTRL_MMR0 (EPWMn_CTRL) and the PSC sheet (MDCTL, MDSTAT, PTCMD).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Times: FICLK 125 MHz (8 ns), TBCLK = FICLK with HSPCLKDIV = CLKDIV = 0;
 * an up count from TBCNT 0 with TBPRD 99 reaches zero again at ticks 100,
 * 200, ... after the mode is set.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS    "-machine j784s4-evm,ctrlmmr-lock=off"

#define EPWM(n)         (0x03000000ULL + 0x10000 * (n))
#define ECAP(n)         (0x03100000ULL + 0x10000 * (n))
#define EPWM_CTRL(n)    (0x00104140ULL + 4 * (n))   /* CTRL_MMR0, sheet 76 */
#define CTRL_TBCLKEN    0x01
#define CTRL_EALLOW     0x10
#define CTRL_SYNCIN_EPWM2   0x100   /* EPWM3_CTRL SYNCIN_SEL = 1 */

/* PSC0 (TRM 5.2.2 Table 5-11): PD 0 GP_Core_CTL, LPSC 6 LPSC_PER_motor */
#define PSC0            0x00400000ULL
#define PSC_PTCMD       0x120
#define PSC_PDCTL(d)    (0x300 + 4 * (d))
#define PSC_MDSTAT(m)   (0x800 + 4 * (m))
#define PSC_MDCTL(m)    (0xa00 + 4 * (m))
#define LPSC_MOTOR      6
#define ST_SWRSTDISABLE 0
#define ST_SYNCRESET    1
#define ST_ENABLE       3

/* sheet 113_EPWM0 */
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
#define AQSFRC  0x1a
#define TZSEL   0x24
#define TZCTL   0x28
#define TZFLG   0x2c
#define TZCLR   0x2e
#define TZFRC   0x30
#define ETSEL   0x32
#define ETPS    0x34
#define ETFLG   0x36
#define ETCLR   0x38

#define MODE_UP     0
#define MODE_FREEZE 3
#define PHSEN       0x0004
#define PRDLD       0x0008
#define SYNCOSEL(v) ((v) << 4)
#define SWFSYNC     0x0040
#define SHDWAMODE   0x10
#define SHDWAFULL   0x100
#define TZ_CBC      0x2
#define TZ_OST      0x4

/* sheet 103_ECAP0 */
#define TSCNT       0x00
#define CNTPHS      0x04
#define CAP(k)      (0x08 + 4 * ((k) - 1))
#define ECCTL       0x28
#define ECINT_EN_FLG    0x2c
#define ECINT_CLR_FRC   0x30
#define EC_RESET    0x00060000u     /* STOPVALUE 3 */
#define CAPPOL(k)   (1u << (2 * ((k) - 1)))         /* 1 = falling */
#define CTRRST(k)   (1u << (2 * ((k) - 1) + 1))
#define CAPLDEN     (1u << 8)
#define CONT_ONESHT (1u << 16)
#define STOPVALUE(v) ((uint32_t)(v) << 17)
#define REARM       (1u << 19)
#define TSCNTSTP    (1u << 20)
#define SYNCI_EN    (1u << 21)
#define SYNCO_SEL(v) ((uint32_t)(v) << 22)
#define CAP_APWM    (1u << 25)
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

/* EPWMn frozen, TBPRD written to the active register, TBCNT = @cnt */
static void tb_setup(QTestState *q, int n, uint16_t prd, uint16_t cnt)
{
    ww(q, EPWM(n) + TBCTL, PRDLD | MODE_FREEZE);
    ww(q, EPWM(n) + TBPRD, prd);
    ww(q, EPWM(n) + TBCNT, cnt);
}

/* PD 0 on, LPSC_PER_motor to @next, GO; MDSTAT.STATE follows */
static void motor_lpsc(QTestState *q, uint32_t next)
{
    uint32_t v = qtest_readl(q, PSC0 + PSC_MDCTL(LPSC_MOTOR));

    qtest_writel(q, PSC0 + PSC_PDCTL(0), 1);
    qtest_writel(q, PSC0 + PSC_MDCTL(LPSC_MOTOR), (v & ~0x1fu) | next);
    qtest_writel(q, PSC0 + PSC_PTCMD, 1);
    g_assert_cmphex(qtest_readl(q, PSC0 + PSC_MDSTAT(LPSC_MOTOR)) & 0x1f,
                    ==, next);
}

static void ecap_edge(QTestState *q, int n, int level)
{
    qtest_set_irq_in(q, "/machine/soc", "ecap-in", n, level);
}

/*
 * one reset per module, EPWM_RST /
 * ECAP_RST (12.4.2.1.3 Table 12-320, 12.4.1.1.2 Table 12-305), driven by
 * PSC0's psc_mod_mnlp_per_motor_rst (5.3.2: MAIN_EPWM_0-5, MAIN_ECAP_0-2
 * "Module Reset"), LPSC_PER_motor 6 (5.2.2 Table 5-11). Taking LPSC 6
 * into SwRstDisable (and into SyncReset) puts every EPWM and ECAP back to
 * its sheet 113 / 103 reset, the running time base and the forced pin
 * included; CTRL_MMR0 EPWMn_CTRL (sheet 76, not a module register) keeps
 * TB_CLKEN and EALLOW, so the time base counts and the TZ registers take
 * writes again without rewriting it.
 */
static void test_lpsc_reset(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm0", "out");
    motor_lpsc(q, ST_ENABLE);
    for (int n = 0; n < 6; n++) {
        ctrl(q, n, CTRL_TBCLKEN | CTRL_EALLOW);
        tb_setup(q, n, 999, 0);
        ww(q, EPWM(n) + TZSEL, 0x0100);
        ww(q, EPWM(n) + ETSEL, 0x9);
        ww(q, EPWM(n) + CMPA, 0x1234);
        ww(q, EPWM(n) + TBCTL, PRDLD | MODE_UP);
    }
    ww(q, EPWM(0) + AQSFRC, 0x06);      /* EPWM0_A forced high */
    g_assert_true(qtest_get_irq(q, 0));
    for (int n = 0; n < 3; n++) {
        qtest_writel(q, ECAP(n) + ECCTL, EC_RESET | TSCNTSTP | CAPLDEN);
        qtest_writel(q, ECAP(n) + CAP(1), 0xdeadbeef);
    }
    ticks(q, 300);
    g_assert_cmpuint(rw(q, EPWM(4) + TBCNT), >, 0);
    g_assert_cmpuint(qtest_readl(q, ECAP(2) + TSCNT), >, 0);

    motor_lpsc(q, ST_SWRSTDISABLE);
    motor_lpsc(q, ST_ENABLE);
    for (int n = 0; n < 6; n++) {
        g_assert_cmphex(rw(q, EPWM(n) + TBCTL), ==, 0x0083);
        g_assert_cmphex(rw(q, EPWM(n) + TBPRD), ==, 0);
        g_assert_cmphex(rw(q, EPWM(n) + TBCNT), ==, 0);
        g_assert_cmphex(rw(q, EPWM(n) + CMPA), ==, 0);
        g_assert_cmphex(rw(q, EPWM(n) + TZSEL), ==, 0);
        g_assert_cmphex(rw(q, EPWM(n) + ETSEL), ==, 0);
        g_assert_cmphex(qtest_readl(q, EPWM_CTRL(n)), ==,
                        CTRL_TBCLKEN | CTRL_EALLOW);
    }
    g_assert_false(qtest_get_irq(q, 0));
    for (int n = 0; n < 3; n++) {
        g_assert_cmphex(qtest_readl(q, ECAP(n) + ECCTL), ==, EC_RESET);
        g_assert_cmphex(qtest_readl(q, ECAP(n) + CAP(1)), ==, 0);
        g_assert_cmphex(qtest_readl(q, ECAP(n) + TSCNT), ==, 0);
    }
    ticks(q, 100);                      /* TSCNTSTP 0 at reset: stopped */
    g_assert_cmphex(qtest_readl(q, ECAP(1) + TSCNT), ==, 0);

    /* EPWMn_CTRL kept: the TZ registers take writes, the TB counts */
    ww(q, EPWM(1) + TZSEL, 0x0101);
    g_assert_cmphex(rw(q, EPWM(1) + TZSEL), ==, 0x0101);
    tb_setup(q, 1, 999, 0);
    ww(q, EPWM(1) + TBCTL, PRDLD | MODE_UP);
    ticks(q, 50);
    g_assert_cmpuint(rw(q, EPWM(1) + TBCNT), >=, 49);
    g_assert_cmpuint(rw(q, EPWM(1) + TBCNT), <=, 51);

    /* SyncReset is a module reset too */
    qtest_writel(q, ECAP(0) + CAP(2), 0x5555);
    ww(q, EPWM(5) + TBPRD, 0x777);
    motor_lpsc(q, ST_SYNCRESET);
    motor_lpsc(q, ST_ENABLE);
    g_assert_cmphex(qtest_readl(q, ECAP(0) + CAP(2)), ==, 0);
    g_assert_cmphex(rw(q, EPWM(5) + TBPRD), ==, 0);
    qtest_quit(q);
}

/*
 * the sync input and output of
 * EPWM0 and EPWM3 are brought out to pins (12.4.2.1.1; 12.4.2.2 Table
 * 12-322 EPWM0SYNCO, EPWM3SYNCO, outputs): the SoC's "epwm-synco" 0 and
 * 1. TBCTL.SYNCOSEL (sheet 113) picks what goes out: 0 the sync input
 * (or SWFSYNC, ORed with it), 1 TBCNT = 0, 3 nothing; the pulse still
 * reaches the next EPWM in the chain (EPWM1 / EPWM4 load TBPHS).
 */
static void test_synco_pins(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc", "epwm-synco");
    for (int n = 0; n < 6; n++) {
        tb_setup(q, n, 999, 0);         /* frozen, SYNCOSEL 0 */
    }
    /* EPWM0 SWFSYNC with SYNCOSEL 0: one pulse on EPWM0SYNCO */
    ww(q, EPWM(1) + TBPHS, 0x123);
    ww(q, EPWM(1) + TBCTL, PRDLD | MODE_FREEZE | PHSEN);
    ww(q, EPWM(0) + TBCTL, PRDLD | MODE_FREEZE | SWFSYNC);
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 1);
    g_assert_false(qtest_get_irq(q, 0));            /* a pulse */
    g_assert_cmphex(rw(q, EPWM(1) + TBCNT), ==, 0x123);
    /* the chain EPWM1 -> EPWM2 -> (SYNCIN_SEL 0) not EPWM3: pin 1 quiet */
    g_assert_cmpuint(qtest_get_irq_raises(q, 1), ==, 0);

    /* EPWM3SYNCI pin (SYNCIN_SEL 0) passes through to EPWM3SYNCO */
    ww(q, EPWM(4) + TBPHS, 0x45);
    ww(q, EPWM(4) + TBCTL, PRDLD | MODE_FREEZE | PHSEN);
    qtest_set_irq_in(q, "/machine/soc", "epwm-synci", 1, 1);
    qtest_set_irq_in(q, "/machine/soc", "epwm-synci", 1, 0);
    g_assert_cmpuint(qtest_get_irq_raises(q, 1), ==, 1);
    g_assert_cmphex(rw(q, EPWM(4) + TBCNT), ==, 0x45);
    /* with SYNCIN_SEL 1 the EPWM0 chain reaches EPWM3 and its pin */
    ctrl(q, 3, CTRL_SYNCIN_EPWM2);
    ww(q, EPWM(0) + TBCTL, PRDLD | MODE_FREEZE | SWFSYNC);
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 2);
    g_assert_cmpuint(qtest_get_irq_raises(q, 1), ==, 2);

    /* SYNCOSEL 3: no output, pin and chain quiet */
    ww(q, EPWM(0) + TBCTL, PRDLD | MODE_FREEZE | SYNCOSEL(3));
    ww(q, EPWM(1) + TBCNT, 0);
    ww(q, EPWM(0) + TBCTL, PRDLD | MODE_FREEZE | SYNCOSEL(3) | SWFSYNC);
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 2);
    g_assert_cmphex(rw(q, EPWM(1) + TBCNT), ==, 0);

    /* SYNCOSEL 1: one pulse per TBCNT = 0 of a running time base */
    ctrl(q, 0, CTRL_TBCLKEN);
    tb_setup(q, 0, 99, 0);
    ww(q, EPWM(0) + TBCTL, PRDLD | MODE_UP | SYNCOSEL(1));
    ticks(q, 50);
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 2);
    ticks(q, 100);                      /* zero at 100 */
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 3);
    ticks(q, 200);                      /* zeros at 200, 300 */
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 5);
    qtest_quit(q);
}

/*
 * on a trip TZCTL TZA/TZB (sheet 113) 0 puts
 * EPWMxA/B in high impedance, 1 forces high, 2 low, 3 no change. The
 * pins' output enables ("out-en" of /machine/soc/epwmN, 1 = driven): low
 * only for action 0, for a one-shot and a cycle-by-cycle trip, driven
 * again when the trip ends (TZCLR.OST; the CBC trip at TBCNT = 0 with no
 * input low, 12.4.2.3.7.3).
 */
static void test_tz_hiz(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm0", "out-en");
    ctrl(q, 0, CTRL_TBCLKEN | CTRL_EALLOW);
    ww(q, EPWM(0) + TZCTL, 0x0);        /* TZA, TZB high impedance */
    ww(q, EPWM(0) + TZFRC, TZ_OST);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_false(qtest_get_irq(q, 1));
    ww(q, EPWM(0) + TZCLR, TZ_OST);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_true(qtest_get_irq(q, 1));
    g_assert_cmpuint(qtest_get_irq_raises(q, 0), ==, 1);
    g_assert_cmpuint(qtest_get_irq_raises(q, 1), ==, 1);

    /* force high, force low, no change: driven throughout */
    ww(q, EPWM(0) + TZCTL, 0x9);        /* TZA high, TZB low */
    ww(q, EPWM(0) + TZFRC, TZ_OST);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_true(qtest_get_irq(q, 1));
    ww(q, EPWM(0) + TZCTL, 0xf);        /* no change on both */
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_true(qtest_get_irq(q, 1));
    /* TZA 0 while the trip is in force: A floats, B (2, low) driven */
    ww(q, EPWM(0) + TZCTL, 0x8);
    ww(q, EPWM(0) + TZFRC, TZ_OST);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_true(qtest_get_irq(q, 1));
    ww(q, EPWM(0) + TZCLR, TZ_OST);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_cmpuint(qtest_get_irq_raises(q, 1), ==, 1);

    /* a CBC trip: high impedance until the next TBCNT = 0 */
    tb_setup(q, 0, 99, 0);
    ww(q, EPWM(0) + TBCTL, PRDLD | MODE_UP);
    ticks(q, 10);
    ww(q, EPWM(0) + TZFRC, TZ_CBC);
    g_assert_cmphex(rw(q, EPWM(0) + TZFLG) & TZ_CBC, ==, TZ_CBC);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_true(qtest_get_irq(q, 1));
    ticks(q, 80);                       /* 90 */
    g_assert_false(qtest_get_irq(q, 0));
    ticks(q, 20);                       /* zero at 100 */
    g_assert_true(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/*
 * HR: CMPAHR is shadowed with CMPA (12.4.2.3.9.3
 * Table 12-353 "Shadowed: Yes"; 12.4.2.3.9.1 the 24-bit CMPA shadow;
 * 12.4.2.3.9.4 "the same shadowing ... as in regular PWM mode"; the
 * CMPA rules of 12.4.2.3.3.3): with CMPCTL.SHDWAMODE = 0 a CMPAHR access
 * goes to the shadow, taken into the active register at the LOADAMODE
 * strobe (here TBCNT = 0); with SHDWAMODE = 1 it goes to the active
 * register; LOADAMODE 3 freezes it. A 16-bit CMPAHR write does not set
 * SHDWAFULL (12.4.2.3.3.3: CMPA:CMPAHR as one 32-bit write).
 */
static void test_cmpahr_shadow(void)
{
    QTestState *q = start();

    ctrl(q, 0, CTRL_TBCLKEN);
    tb_setup(q, 0, 99, 0);
    ww(q, EPWM(0) + CMPCTL, 0);         /* shadow, load at zero */
    ww(q, EPWM(0) + CMPAHR, 0x1200);
    g_assert_cmphex(rw(q, EPWM(0) + CMPAHR), ==, 0x1200);   /* shadow */
    g_assert_cmphex(rw(q, EPWM(0) + CMPCTL) & SHDWAFULL, ==, 0);
    ww(q, EPWM(0) + CMPCTL, SHDWAMODE);
    g_assert_cmphex(rw(q, EPWM(0) + CMPAHR), ==, 0);        /* active */
    ww(q, EPWM(0) + CMPCTL, 0);
    ww(q, EPWM(0) + TBCTL, PRDLD | MODE_UP);
    ticks(q, 50);
    ww(q, EPWM(0) + CMPCTL, SHDWAMODE);
    g_assert_cmphex(rw(q, EPWM(0) + CMPAHR), ==, 0);        /* not yet */
    ww(q, EPWM(0) + CMPCTL, 0);
    ticks(q, 100);                      /* zero at 100: loaded */
    ww(q, EPWM(0) + CMPCTL, SHDWAMODE);
    g_assert_cmphex(rw(q, EPWM(0) + CMPAHR), ==, 0x1200);

    /* 32-bit CMPA:CMPAHR into the shadows, both taken at the zero */
    ww(q, EPWM(0) + CMPCTL, 0);
    qtest_writel(q, EPWM(0) + CMPAHR, (40u << 16) | 0x3400);
    g_assert_cmphex(rw(q, EPWM(0) + CMPCTL) & SHDWAFULL, ==, SHDWAFULL);
    g_assert_cmphex(qtest_readl(q, EPWM(0) + CMPAHR), ==,
                    (40u << 16) | 0x3400);
    ww(q, EPWM(0) + CMPCTL, SHDWAMODE);
    g_assert_cmphex(qtest_readl(q, EPWM(0) + CMPAHR), ==, 0x1200);
    ww(q, EPWM(0) + CMPCTL, 0);
    ticks(q, 100);                      /* zero at 200 */
    ww(q, EPWM(0) + CMPCTL, SHDWAMODE);
    g_assert_cmphex(qtest_readl(q, EPWM(0) + CMPAHR), ==,
                    (40u << 16) | 0x3400);

    /* immediate mode writes the active register at once */
    ww(q, EPWM(0) + CMPAHR, 0x5600);
    g_assert_cmphex(rw(q, EPWM(0) + CMPAHR), ==, 0x5600);
    /* LOADAMODE 3: no load at the zero */
    ww(q, EPWM(0) + CMPCTL, 3);
    ww(q, EPWM(0) + CMPAHR, 0x7800);
    ticks(q, 100);                      /* zero at 300 */
    ww(q, EPWM(0) + CMPCTL, SHDWAMODE | 3);
    g_assert_cmphex(rw(q, EPWM(0) + CMPAHR), ==, 0x5600);
    qtest_quit(q);
}

/*
 * a write to ETPS.INTPRD clears INTCNT with no
 * interrupt (12.4.2.3.8.3), a write of INTPRD equal to INTCNT fires if
 * INTEN = 1 and ETFLG.INT = 0 (sheet 113 ETPS INTPRD text), clearing
 * INTCNT as every interrupt does. EPWM1, INTSEL TBCNT = 0, SPI 311.
 */
static void test_intprd_write(void)
{
    QTestState *q = start();

    ctrl(q, 1, CTRL_TBCLKEN);
    unpend(q, 311);
    tb_setup(q, 1, 99, 0);
    ww(q, EPWM(1) + ETSEL, 0x1);        /* zero, INTEN 0 */
    ww(q, EPWM(1) + ETPS, 3);
    ww(q, EPWM(1) + TBCTL, PRDLD | MODE_UP);
    ticks(q, 250);                      /* zeros at 100, 200 */
    g_assert_cmphex(rw(q, EPWM(1) + ETPS), ==, (2 << 2) | 3);
    ww(q, EPWM(1) + ETPS, 3);           /* same INTPRD: INTCNT cleared */
    g_assert_cmphex(rw(q, EPWM(1) + ETPS), ==, 3);
    ww(q, EPWM(1) + ETSEL, 0x9);        /* INTEN 1 */
    ticks(q, 100);                      /* zero at 300 */
    g_assert_cmphex(rw(q, EPWM(1) + ETPS), ==, (1 << 2) | 3);
    ww(q, EPWM(1) + ETPS, 2);           /* 2 != INTCNT 1: cleared */
    g_assert_cmphex(rw(q, EPWM(1) + ETPS), ==, 2);
    g_assert_false(pending(q, 311));
    g_assert_cmphex(rw(q, EPWM(1) + ETFLG), ==, 0);
    ww(q, EPWM(1) + ETPS, 3);
    ticks(q, 100);                      /* zero at 400: INTCNT 1 */
    ww(q, EPWM(1) + ETPS, 1);           /* equal to INTCNT: fires */
    g_assert_true(pending(q, 311));
    g_assert_cmphex(rw(q, EPWM(1) + ETFLG), ==, 1);
    g_assert_cmphex(rw(q, EPWM(1) + ETPS), ==, 1);  /* INTCNT 0 */
    unpend(q, 311);
    ww(q, EPWM(1) + ETCLR, 1);
    qtest_quit(q);
}

/*
 * one-shot capture (CONT_ONESHT = 1, STOPVALUE 1): after
 * the second event Mod4 freezes, ECCTL.CAPLDEN is cleared (12.4.1.3.1.1.5
 * "cleared (loading is inhibited) automatically when a stop condition
 * occurs") and further edges load nothing and flag nothing; REARM_RESET
 * (sheet 103: Mod4 to 0, unfrozen, "Enables Capture Register Loads")
 * starts a new sequence: the next edge loads CAP1. Model reading of the
 * re-arm: CAPLDEN reads 1 again (HW-VERIFY(ecap) in ti-k3-ecap.c).
 */
static void test_ecap_oneshot_capld(void)
{
    QTestState *q = start();
    uint32_t c1, c2;

    qtest_writel(q, ECAP(0) + ECCTL, TSCNTSTP | CAPLDEN | CONT_ONESHT |
                 STOPVALUE(1));
    for (int i = 0; i < 2; i++) {
        ticks(q, 100);
        ecap_edge(q, 0, 1);
        ticks(q, 100);
        ecap_edge(q, 0, 0);
    }
    g_assert_cmphex(qtest_readl(q, ECAP(0) + ECCTL) & CAPLDEN, ==, 0);
    c1 = qtest_readl(q, ECAP(0) + CAP(1));
    c2 = qtest_readl(q, ECAP(0) + CAP(2));
    g_assert_cmpuint(c1, !=, 0);
    g_assert_cmpuint(c2 - c1, ==, 200);
    g_assert_cmphex(qtest_readw(q, ECAP(0) + ECINT_EN_FLG + 2), ==, 0x6);
    for (int i = 0; i < 3; i++) {       /* stopped: no loads, no flags */
        ticks(q, 100);
        ecap_edge(q, 0, 1);
        ticks(q, 100);
        ecap_edge(q, 0, 0);
    }
    g_assert_cmphex(qtest_readl(q, ECAP(0) + CAP(1)), ==, c1);
    g_assert_cmphex(qtest_readl(q, ECAP(0) + CAP(2)), ==, c2);
    g_assert_cmphex(qtest_readl(q, ECAP(0) + CAP(3)), ==, 0);
    g_assert_cmphex(qtest_readw(q, ECAP(0) + ECINT_EN_FLG + 2), ==, 0x6);
    /* re-arm alone (the high half): loads again from CAP1 */
    qtest_writew(q, ECAP(0) + ECCTL + 2,
                 (TSCNTSTP | CONT_ONESHT | STOPVALUE(1) | REARM) >> 16);
    g_assert_cmphex(qtest_readl(q, ECAP(0) + ECCTL) & (REARM | CAPLDEN), ==,
                    CAPLDEN);
    ticks(q, 100);
    ecap_edge(q, 0, 1);
    g_assert_cmpuint(qtest_readl(q, ECAP(0) + CAP(1)), >, c2);
    g_assert_cmphex(qtest_readl(q, ECAP(0) + CAP(2)), ==, c2);
    qtest_quit(q);
}

/* one input period on ECAPn: rising edge, @hi ticks high, @lo ticks low */
static void ecap_period(QTestState *q, int n, unsigned hi, unsigned lo)
{
    ecap_edge(q, n, 1);
    ticks(q, hi);
    ecap_edge(q, n, 0);
    ticks(q, lo);
}

/*
 * 12.4.1.4.1 (absolute time stamps, rising edges): continuous capture,
 * TSCNT never reset, CAP1-CAP4 take the time of four rising edges in turn
 * (time stamp first, then Mod4 steps), the period is the difference of
 * two; the fourth event (CEVT4) is the point to read all four and can
 * raise the interrupt (SPI 325); the fifth edge goes to CAP1 again;
 * TSCNT wraps FFFFFFFFh -> 0 setting CNTOVF and the interrupt if enabled.
 */
static void test_ecap_uc_abs_rising(void)
{
    QTestState *q = start();

    unpend(q, 325);
    qtest_writew(q, ECAP(0) + ECINT_EN_FLG, F_CEVT(4));     /* ECEINT */
    qtest_writel(q, ECAP(0) + ECCTL, EC_RESET | TSCNTSTP | CAPLDEN);
    ticks(q, 100);
    for (int i = 0; i < 3; i++) {
        ecap_period(q, 0, 50, 200);     /* rising at 100, 350, 600 */
    }
    g_assert_false(pending(q, 325));
    ecap_period(q, 0, 50, 200);         /* 850: CEVT4 */
    g_assert_true(pending(q, 325));
    for (int k = 1; k <= 4; k++) {
        g_assert_cmpuint(qtest_readl(q, ECAP(0) + CAP(k)), ==,
                         100 + 250 * (k - 1));
    }
    ecap_period(q, 0, 50, 200);         /* 1100: CAP1 again */
    g_assert_cmpuint(qtest_readl(q, ECAP(0) + CAP(1)), ==, 1100);
    g_assert_cmpuint(qtest_readl(q, ECAP(0) + CAP(2)), ==, 350);
    /* the overflow: flag and (enabled) interrupt */
    qtest_writew(q, ECAP(0) + ECINT_CLR_FRC, 0xff);         /* ECCLR all */
    unpend(q, 325);
    qtest_writew(q, ECAP(0) + ECINT_EN_FLG, F_CNTOVF);
    qtest_writel(q, ECAP(0) + TSCNT, 0xffffff00u);
    ticks(q, 0x80);
    g_assert_cmphex(qtest_readw(q, ECAP(0) + ECINT_EN_FLG + 2), ==, 0);
    ticks(q, 0x100);
    g_assert_cmphex(qtest_readw(q, ECAP(0) + ECINT_EN_FLG + 2), ==,
                    F_CNTOVF | F_INT);
    g_assert_true(pending(q, 325));
    g_assert_cmpuint(qtest_readl(q, ECAP(0) + TSCNT), ==, 0x80);
    qtest_quit(q);
}

/*
 * 12.4.1.4.2 (absolute time stamps, rising and falling edges): CAP1/CAP3
 * on rising, CAP2/CAP4 on falling edges give period (CAP3 - CAP1) and
 * on-time (CAP2 - CAP1) / off-time (CAP3 - CAP2).
 */
static void test_ecap_uc_abs_both(void)
{
    QTestState *q = start();
    uint32_t c[5];

    qtest_writel(q, ECAP(1) + ECCTL, EC_RESET | TSCNTSTP | CAPLDEN |
                 CAPPOL(2) | CAPPOL(4));
    ticks(q, 100);
    ecap_period(q, 1, 60, 140);
    ecap_period(q, 1, 60, 140);
    for (int k = 1; k <= 4; k++) {
        c[k] = qtest_readl(q, ECAP(1) + CAP(k));
    }
    g_assert_cmpuint(c[1], ==, 100);
    g_assert_cmpuint(c[3] - c[1], ==, 200);     /* period */
    g_assert_cmpuint(c[2] - c[1], ==, 60);      /* on-time */
    g_assert_cmpuint(c[3] - c[2], ==, 140);     /* off-time */
    g_assert_cmpuint(c[4] - c[3], ==, 60);
    qtest_quit(q);
}

/*
 * 12.4.1.4.3 (delta, rising edges): CTRRST1-4 reset TSCNT after each time
 * stamp, so CAPn holds the period directly; at CEVT1 (the read point TI
 * names, interrupt SPI 327 for ECAP2) all four hold a period.
 */
static void test_ecap_uc_delta_rising(void)
{
    QTestState *q = start();

    unpend(q, 327);
    qtest_writel(q, ECAP(2) + ECCTL, EC_RESET | TSCNTSTP | CAPLDEN |
                 CTRRST(1) | CTRRST(2) | CTRRST(3) | CTRRST(4));
    ticks(q, 100);
    ecap_period(q, 2, 50, 200);             /* CAP1 = 100 (from start) */
    g_assert_cmpuint(qtest_readl(q, ECAP(2) + CAP(1)), ==, 100);
    g_assert_cmpuint(qtest_readl(q, ECAP(2) + TSCNT), ==, 250);
    for (int i = 0; i < 3; i++) {
        ecap_period(q, 2, 50, 200);
    }
    qtest_writew(q, ECAP(2) + ECINT_EN_FLG, F_CEVT(1));
    ecap_edge(q, 2, 1);                     /* the fifth: CEVT1 */
    g_assert_true(pending(q, 327));
    for (int k = 1; k <= 4; k++) {
        g_assert_cmpuint(qtest_readl(q, ECAP(2) + CAP(k)), ==, 250);
    }
    g_assert_cmpuint(qtest_readl(q, ECAP(2) + TSCNT), ==, 0);
    qtest_quit(q);
}

/*
 * 12.4.1.4.4 (delta, rising and falling edges): with a reset at every
 * event CAP2/CAP4 (falling) hold the on-times, CAP1/CAP3 (rising) the
 * off-times; period = on + off.
 */
static void test_ecap_uc_delta_both(void)
{
    QTestState *q = start();

    qtest_writel(q, ECAP(0) + ECCTL, EC_RESET | TSCNTSTP | CAPLDEN |
                 CAPPOL(2) | CAPPOL(4) |
                 CTRRST(1) | CTRRST(2) | CTRRST(3) | CTRRST(4));
    ticks(q, 100);
    ecap_period(q, 0, 60, 140);
    ecap_period(q, 0, 70, 130);
    g_assert_cmpuint(qtest_readl(q, ECAP(0) + CAP(2)), ==, 60);    /* on */
    g_assert_cmpuint(qtest_readl(q, ECAP(0) + CAP(3)), ==, 140);   /* off */
    g_assert_cmpuint(qtest_readl(q, ECAP(0) + CAP(4)), ==, 70);
    ecap_edge(q, 0, 1);
    g_assert_cmpuint(qtest_readl(q, ECAP(0) + CAP(1)), ==, 130);
    qtest_quit(q);
}

/*
 * 12.4.1.4.5.2 / 12.4.1.4.5.3 (APWM channels synchronised by a master):
 * ECAP0 in APWM mode, period 1000, sends its sync at TSCNT = PRD
 * (SYNCO_SEL 1); ECAP1 (period 500, twice the frequency, CNTPHS 0) and
 * ECAP2 (period 1000, CNTPHS 333: a third of a period of phase) load
 * CNTPHS on it (SYNCI_EN; ECAP1 passes the sync on, SYNCO_SEL 0), so
 * after the master's first period the slaves keep their phase to it.
 * The chain ECAP0 -> ECAP1 -> ECAP2 is the model's (HW-VERIFY(ecap) in
 * hw/arm/ti-j784s4.c); the load instant within one count of the sync is
 * TI-silent, hence the +-1.
 */
static uint32_t ecap_phase(QTestState *q, int n, uint32_t period)
{
    uint32_t m = qtest_readl(q, ECAP(0) + TSCNT);
    uint32_t s = qtest_readl(q, ECAP(n) + TSCNT);

    return (s + period - (m % period)) % period;
}

static void test_ecap_uc_apwm_sync(void)
{
    QTestState *q = start();
    uint32_t p;

    qtest_writel(q, ECAP(0) + ECCTL, EC_RESET | CAP_APWM | SYNCO_SEL(1));
    qtest_writel(q, ECAP(0) + CAP(1), 999);
    qtest_writel(q, ECAP(0) + CAP(2), 700);
    qtest_writel(q, ECAP(1) + ECCTL, EC_RESET | CAP_APWM | SYNCI_EN |
                 SYNCO_SEL(0));
    qtest_writel(q, ECAP(1) + CAP(1), 499);
    qtest_writel(q, ECAP(1) + CAP(2), 200);
    qtest_writel(q, ECAP(1) + CNTPHS, 0);
    qtest_writel(q, ECAP(2) + ECCTL, EC_RESET | CAP_APWM | SYNCI_EN |
                 SYNCO_SEL(2));
    qtest_writel(q, ECAP(2) + CAP(1), 999);
    qtest_writel(q, ECAP(2) + CAP(2), 700);
    qtest_writel(q, ECAP(2) + CNTPHS, 333);
    /* slaves started at unrelated times, the master last */
    qtest_writel(q, ECAP(1) + ECCTL, EC_RESET | CAP_APWM | SYNCI_EN |
                 SYNCO_SEL(0) | TSCNTSTP);
    ticks(q, 123);
    qtest_writel(q, ECAP(2) + ECCTL, EC_RESET | CAP_APWM | SYNCI_EN |
                 SYNCO_SEL(2) | TSCNTSTP);
    ticks(q, 77);
    qtest_writel(q, ECAP(0) + ECCTL, EC_RESET | CAP_APWM | SYNCO_SEL(1) |
                 TSCNTSTP);
    ticks(q, 1000 + 250);               /* past the master's first PRD */
    for (int i = 0; i < 3; i++) {
        p = ecap_phase(q, 1, 500);
        g_assert_cmpuint(p <= 1 || p >= 499, ==, true);
        p = ecap_phase(q, 2, 1000);
        g_assert_cmpuint(p, >=, 332);
        g_assert_cmpuint(p, <=, 334);
        ticks(q, 1777);
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("j784s4-epwm-behav2/lpsc-reset", test_lpsc_reset);
    qtest_add_func("j784s4-epwm-behav2/synco-pins", test_synco_pins);
    qtest_add_func("j784s4-epwm-behav2/tz-hiz", test_tz_hiz);
    qtest_add_func("j784s4-epwm-behav2/cmpahr-shadow", test_cmpahr_shadow);
    qtest_add_func("j784s4-epwm-behav2/intprd-write", test_intprd_write);
    qtest_add_func("j784s4-ecap-behav2/oneshot-capld",
                   test_ecap_oneshot_capld);
    qtest_add_func("j784s4-ecap-behav2/uc-abs-rising",
                   test_ecap_uc_abs_rising);
    qtest_add_func("j784s4-ecap-behav2/uc-abs-both", test_ecap_uc_abs_both);
    qtest_add_func("j784s4-ecap-behav2/uc-delta-rising",
                   test_ecap_uc_delta_rising);
    qtest_add_func("j784s4-ecap-behav2/uc-delta-both",
                   test_ecap_uc_delta_both);
    qtest_add_func("j784s4-ecap-behav2/uc-apwm-sync", test_ecap_uc_apwm_sync);
    return g_test_run();
}
