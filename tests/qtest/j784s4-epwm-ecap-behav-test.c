/*
 * QTest: J784S4 EPWM0-5 and ECAP0-2 behaviours (TRM SPRUJ52E 12.4.1,
 * 12.4.2), the behaviours
 * that tests/qtest/j784s4-epwm-ecap-test.c
 * does not show. Expectations from TI's documents only: TRM text, the
 * register workbook J784S4_Registers_Public_20250808 sheets 113_EPWM0,
 * 103_ECAP0, 76_CTRL_MMR0 (EPWMn_CTRL), TI's appendix (GIC SPI 310 + n
 * ETINT, 316 + n TRIPZINT, 325 + n ECAP).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Times: FICLK 125 MHz (8 ns; TI's PM data, see the model), TBCLK = FICLK
 * with HSPCLKDIV = CLKDIV = 0. A sample "at tick k + 1/2" is taken half
 * a TBCLK after edge k, away from the edges.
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

/* sheet 113_EPWM0 */
#define TBCTL   0x00
#define TBSTS   0x02
#define TBPHSHR 0x04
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
#define PCCTL   0x3c
#define PID     0x5c

/* TBCTL: CTRMODE (1:0), PHSEN (2), PRDLD (3), SYNCOSEL (5:4), SWFSYNC (6) */
#define MODE_UP     0
#define MODE_DOWN   1
#define MODE_UPDOWN 2
#define MODE_FREEZE 3
#define PHSEN       0x0004
#define PRDLD       0x0008
#define SYNCOSEL(v) ((v) << 4)
#define SWFSYNC     0x0040
#define PHSDIR      0x2000

/* AQCTLx fields: ZRO 1:0, PRD 3:2, CAU 5:4, CAD 7:6, CBU 9:8, CBD 11:10 */
#define AQ_NONE 0
#define AQ_CLR  1
#define AQ_SET  2
#define AQ_TGL  3
#define ZRO(a)  ((a) << 0)
#define PRD(a)  ((a) << 2)
#define CAU(a)  ((a) << 4)
#define CAD(a)  ((a) << 6)
#define CBU(a)  ((a) << 8)
#define CBD(a)  ((a) << 10)

/* CMPCTL: LOADAMODE 1:0, LOADBMODE 3:2, SHDWAMODE 4, SHDWBMODE 6 */
#define SHDWAMODE   0x10
#define SHDWBMODE   0x40
#define SHDWAFULL   0x100
#define SHDWBFULL   0x200

/* sheet 103_ECAP0 */
#define TSCNT       0x00
#define CNTPHS      0x04
#define CAP(k)      (0x08 + 4 * ((k) - 1))
#define ECCTL       0x28
#define ECINT_EN_FLG    0x2c
#define ECINT_CLR_FRC   0x30
#define EC_RESET    0x00060000u     /* STOPVALUE 3 */
#define CAPPOL(k)   (1u << (2 * ((k) - 1)))
#define CAPLDEN     (1u << 8)
#define EVTFLTPS(n) ((uint32_t)(n) << 9)
#define CONT_ONESHT (1u << 16)
#define STOPVALUE(v) ((uint32_t)(v) << 17)
#define TSCNTSTP    (1u << 20)
#define SYNCI_EN    (1u << 21)
#define SYNCO_SEL(v) ((uint32_t)(v) << 22)
#define SWSYNC      (1u << 24)
#define CAP_APWM    (1u << 25)
#define F_INT       0x01
#define F_CEVT(k)   (1u << (k))
#define F_CNTOVF    0x20
#define F_PRDEQ     0x40
#define F_CMPEQ     0x80

#define TICK        8           /* ns per FICLK cycle = TBCLK at /1 */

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

/* interrupt pulses through the CLEC (latched per event; see the older test) */
#define CLEC            0x78000000ULL
#define CLEC_EFR(w)     (CLEC + 0xa000 + 4 * (w))
#define CLEC_EDR(w)     (CLEC + 0xb000 + 4 * (w))
#define CLEC_ECR(n)     (CLEC + 0x4000 + 0x10000ULL * (n))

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

static void tb_mode(QTestState *q, int n, uint16_t mode)
{
    ww(q, EPWM(n) + TBCTL, PRDLD | mode);
}

/* CMPA/CMPB immediate (CMPCTL SHDWAMODE = SHDWBMODE = 1) */
static void cmp_now(QTestState *q, int n, uint16_t a, uint16_t b)
{
    ww(q, EPWM(n) + CMPCTL, SHDWAMODE | SHDWBMODE);
    ww(q, EPWM(n) + CMPA, a);
    ww(q, EPWM(n) + CMPB, b);
}

/* EPWMxA/B to a level now: one-time software force (AQSFRC) */
static void force_ab(QTestState *q, int n, bool a, bool b)
{
    ww(q, EPWM(n) + AQSFRC, 0x04 | (a ? 2 : 1) | 0x20 | ((b ? 2 : 1) << 3));
}

static bool pin(QTestState *q, int o)
{
    return qtest_get_irq(q, o);
}

/* ------------------------------------------------------------------ EPWM */

/*
 * Sheet 113: resets, R/W fields, read-only and self-clearing bits, 16-bit
 * registers at their offsets, 32-bit accesses to a register pair.
 */
static void test_epwm_regs(void)
{
    static const struct {
        uint8_t off;
        uint16_t wr, rd;
    } r[] = {
        /* TBCTL without SWFSYNC (a strobe): all fields R/W */
        { TBCTL, 0xffbf, 0xffbf },
        { TBPHSHR, 0xffff, 0xff00 },    /* 7:0 reserved */
        { TBPHS, 0xffff, 0xffff },
        { TBCNT, 0xffff, 0xffff },
        { TBPRD, 0xffff, 0xffff },
        { CMPCTL, 0xffff, 0x005f },     /* FULL bits R, 5/7 reserved */
        { CMPAHR, 0xffff, 0xff00 },
        { CMPA, 0xffff, 0xffff },
        { CMPB, 0xffff, 0xffff },
        { AQCTLA, 0xffff, 0x0fff },
        { AQCTLB, 0xffff, 0x0fff },
        { AQSFRC, 0xffff, 0x00db },     /* OTSFA/OTSFB W1TC read 0 */
        { AQCSFRC, 0xffff, 0x000f },
        { DBCTL, 0xffff, 0x003f },
        { DBRED, 0xffff, 0x03ff },      /* 10-bit DEL */
        { DBFED, 0xffff, 0x03ff },
        { TZSEL, 0xffff, 0xffff },      /* inputs high: no trip */
        { TZCTL, 0xffff, 0x000f },
        { TZEINT, 0xffff, 0x0006 },     /* bit 0 reserved */
        { TZFLG, 0xffff, 0x0000 },      /* read only */
        { TZCLR, 0xffff, 0x0000 },      /* reads 0 */
        /* + SOCA/SOCB (TRM 12.4.2.3.8.3; reserved in sheet 113) */
        { ETSEL, 0xffff, 0xff0f },
        { ETPS, 0xffff, 0x3303 },       /* INT/SOCA/SOCBCNT read only */
        { ETFLG, 0xffff, 0x0000 },
        { ETCLR, 0xffff, 0x0000 },
        { PCCTL, 0xffff, 0x07ff },
    };
    static const uint8_t all[] = {
        TBCTL, TBSTS, TBPHSHR, TBPHS, TBCNT, TBPRD, CMPCTL, CMPAHR, CMPA,
        CMPB, AQCTLA, AQCTLB, AQSFRC, AQCSFRC, DBCTL, DBRED, DBFED, TZSEL,
        TZCTL, TZEINT, TZFLG, TZCLR, TZFRC, ETSEL, ETPS, ETFLG, ETCLR,
        ETFRC, PCCTL,
    };
    QTestState *q = start();

    for (int n = 0; n < 6; n++) {
        for (int i = 0; i < ARRAY_SIZE(all); i++) {
            g_assert_cmphex(rw(q, EPWM(n) + all[i]), ==,
                            all[i] == TBCTL ? 0x0083 : 0);
        }
        g_assert_cmphex(qtest_readl(q, EPWM(n) + PID), ==, 0x44d10903);
        ctrl(q, n, CTRL_EALLOW);        /* TZ registers writable */
        for (int i = 0; i < ARRAY_SIZE(r); i++) {
            ww(q, EPWM(n) + r[i].off, r[i].wr);
            g_assert_cmphex(rw(q, EPWM(n) + r[i].off), ==, r[i].rd);
        }
        g_assert_cmphex(rw(q, EPWM(n) + TZFRC), ==, 0);
        g_assert_cmphex(rw(q, EPWM(n) + ETFRC), ==, 0);
        g_assert_cmphex(rw(q, EPWM(n) + TBSTS) & ~1, ==, 0);
        qtest_writel(q, EPWM(n) + PID, 0);
        g_assert_cmphex(qtest_readl(q, EPWM(n) + PID), ==, 0x44d10903);
        /* 32-bit accesses: two 16-bit registers, low one at the address */
        qtest_writel(q, EPWM(n) + TBPHSHR, 0x5678ab00);
        g_assert_cmphex(rw(q, EPWM(n) + TBPHSHR), ==, 0xab00);
        g_assert_cmphex(rw(q, EPWM(n) + TBPHS), ==, 0x5678);
        ww(q, EPWM(n) + TBCNT, 0x1111);
        ww(q, EPWM(n) + TBPRD, 0x2222);
        g_assert_cmphex(qtest_readl(q, EPWM(n) + TBCNT), ==, 0x22221111);
    }
    qtest_quit(q);
}

/*
 * six instances, each with its own ETINT (SPI
 * 310 + n) and TRIPZINT (SPI 316 + n) and its own EPWMxA/EPWMxB outputs.
 */
static void test_epwm_instances(void)
{
    QTestState *q = start();

    for (int n = 0; n < 6; n++) {
        ctrl(q, n, CTRL_EALLOW);
        for (int m = 0; m < 6; m++) {
            unpend(q, 310 + m);
            unpend(q, 316 + m);
        }
        ww(q, EPWM(n) + ETSEL, 0x9);    /* INTEN, INTSEL = TBCNT zero */
        ww(q, EPWM(n) + ETPS, 1);
        ww(q, EPWM(n) + ETFRC, 1);
        ww(q, EPWM(n) + TZEINT, 0x4);   /* OST */
        ww(q, EPWM(n) + TZFRC, 0x4);
        for (int m = 0; m < 6; m++) {
            g_assert_cmpint(pending(q, 310 + m), ==, m == n);
            g_assert_cmpint(pending(q, 316 + m), ==, m == n);
        }
    }

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm3", "out");
    ww(q, EPWM(3) + TZCLR, 0x7);        /* end the trip forced above */
    ww(q, EPWM(3) + AQSFRC, 0x06);      /* OTSFA, ACTSFA = set */
    g_assert_true(pin(q, 0));
    g_assert_false(pin(q, 1));
    ww(q, EPWM(3) + AQSFRC, 0x30);      /* OTSFB, ACTSFB = set */
    g_assert_true(pin(q, 1));
    ww(q, EPWM(3) + AQSFRC, 0x05);      /* OTSFA, ACTSFA = clear */
    g_assert_false(pin(q, 0));
    g_assert_true(pin(q, 1));
    ww(q, EPWM(2) + AQSFRC, 0x06);      /* another instance's A */
    g_assert_false(pin(q, 0));
    qtest_quit(q);
}

/* a mode change acts from the current count */
static void test_epwm_mode_change(void)
{
    QTestState *q = start();

    ctrl(q, 0, CTRL_TBCLKEN);
    tb_setup(q, 0, 999, 0);
    tb_mode(q, 0, MODE_UP);
    ticks(q, 300);
    g_assert_cmpuint(rw(q, EPWM(0) + TBCNT), ==, 300);
    tb_mode(q, 0, MODE_DOWN);
    ticks(q, 100);
    g_assert_cmpuint(rw(q, EPWM(0) + TBCNT), ==, 200);
    tb_mode(q, 0, MODE_UP);
    ticks(q, 100);
    g_assert_cmpuint(rw(q, EPWM(0) + TBCNT), ==, 300);
    tb_mode(q, 0, MODE_FREEZE);
    ticks(q, 100);
    g_assert_cmpuint(rw(q, EPWM(0) + TBCNT), ==, 300);
    qtest_quit(q);
}

/*
 * EPWMn_CTRL.TB_CLKEN all 0 at reset (time bases
 * stopped); set together they start the time bases aligned; each gates
 * its own module.
 */
static void test_epwm_tbclk_align(void)
{
    QTestState *q = start();

    for (int n = 0; n < 6; n++) {
        g_assert_cmphex(qtest_readl(q, EPWM_CTRL(n)), ==, 0);
        tb_setup(q, n, 0xffff, 0);
        tb_mode(q, n, MODE_UP);
    }
    ticks(q, 1000);
    for (int n = 0; n < 6; n++) {
        g_assert_cmpuint(rw(q, EPWM(n) + TBCNT), ==, 0);
        ctrl(q, n, CTRL_TBCLKEN);
    }
    ticks(q, 777);
    for (int n = 0; n < 6; n++) {
        g_assert_cmpuint(rw(q, EPWM(n) + TBCNT), ==, 777);
    }
    ctrl(q, 2, 0);
    ticks(q, 100);
    for (int n = 0; n < 6; n++) {
        g_assert_cmpuint(rw(q, EPWM(n) + TBCNT), ==, n == 2 ? 777 : 877);
    }
    qtest_quit(q);
}

/*
 * SWFSYNC and SYNCI, PHSEN, TBPHS
 * loaded on the next TBCLK edge, PHSDIR in up-down mode only, TBSTS.SYNCI
 * (W1TC), SYNCOSEL pass-through / TBCNT = 0 / TBCNT = CMPB / disabled,
 * the EPWM0 SYNCI pin and EPWM3's SYNCIN select.
 */
static void test_epwm_sync_modes(void)
{
    QTestState *q = start();

    for (int n = 0; n < 6; n++) {
        ctrl(q, n, CTRL_TBCLKEN | (n == 3 ? CTRL_SYNCIN_EPWM2 : 0));
        tb_setup(q, n, 0xffff, 5);
    }
    /* SWFSYNC with PHSEN = 1 loads the module's own TBCNT */
    ww(q, EPWM(0) + TBPHS, 0x100);
    ww(q, EPWM(0) + TBCTL, PRDLD | MODE_FREEZE | PHSEN | SYNCOSEL(0));
    ww(q, EPWM(0) + TBCTL, PRDLD | MODE_FREEZE | PHSEN | SWFSYNC);
    ticks(q, 1);
    g_assert_cmpuint(rw(q, EPWM(0) + TBCNT), ==, 0x100);
    ww(q, EPWM(1) + TBSTS, 0x2);                         /* W1TC */
    g_assert_cmphex(rw(q, EPWM(1) + TBSTS) & 2, ==, 0);

    /* PHSEN = 0: the counter ignores the sync, SYNCOSEL 0 passes it on */
    ww(q, EPWM(1) + TBPHS, 0x111);
    ww(q, EPWM(2) + TBPHS, 0x222);
    ww(q, EPWM(3) + TBPHS, 0x333);
    ww(q, EPWM(2) + TBCTL, PRDLD | MODE_FREEZE | PHSEN | SYNCOSEL(3));
    ww(q, EPWM(3) + TBCTL, PRDLD | MODE_FREEZE | PHSEN);
    ww(q, EPWM(0) + TBCTL, PRDLD | MODE_FREEZE | PHSEN | SWFSYNC);
    ticks(q, 1);
    g_assert_cmpuint(rw(q, EPWM(1) + TBCNT), ==, 5);
    g_assert_cmphex(rw(q, EPWM(1) + TBSTS) & 2, ==, 2);  /* SYNCI latched */
    g_assert_cmpuint(rw(q, EPWM(2) + TBCNT), ==, 0x222);
    g_assert_cmpuint(rw(q, EPWM(3) + TBCNT), ==, 5);     /* SYNCOSEL 3 */
    ww(q, EPWM(1) + TBSTS, 0x2);                         /* W1TC */
    g_assert_cmphex(rw(q, EPWM(1) + TBSTS) & 2, ==, 0);

    /* SYNCOSEL 1: a sync out at TBCNT = 0 */
    tb_setup(q, 2, 99, 0);
    ww(q, EPWM(2) + TBCTL, PRDLD | MODE_UP | SYNCOSEL(1));
    ticks(q, 50);
    g_assert_cmpuint(rw(q, EPWM(3) + TBCNT), ==, 5);
    ticks(q, 51);                       /* zero at tick 100 */
    g_assert_cmpuint(rw(q, EPWM(3) + TBCNT), ==, 0x333);

    /* SYNCOSEL 2: a sync out at TBCNT = CMPB */
    ww(q, EPWM(2) + TBCTL, PRDLD | MODE_FREEZE | SYNCOSEL(2));
    ww(q, EPWM(2) + TBCNT, 0);
    ww(q, EPWM(3) + TBCNT, 5);
    cmp_now(q, 2, 0, 40);
    ww(q, EPWM(2) + TBCTL, PRDLD | MODE_UP | SYNCOSEL(2));
    ticks(q, 20);
    g_assert_cmpuint(rw(q, EPWM(3) + TBCNT), ==, 5);
    ticks(q, 22);                       /* CMPB at tick 40 */
    g_assert_cmpuint(rw(q, EPWM(3) + TBCNT), ==, 0x333);
    ww(q, EPWM(2) + TBCTL, PRDLD | MODE_FREEZE);

    /* the EPWM0 SYNCI pin */
    ww(q, EPWM(0) + TBCNT, 7);
    qtest_set_irq_in(q, "/machine/soc", "epwm-synci", 0, 1);
    qtest_set_irq_in(q, "/machine/soc", "epwm-synci", 0, 0);
    ticks(q, 1);
    g_assert_cmpuint(rw(q, EPWM(0) + TBCNT), ==, 0x100);
    g_assert_cmphex(rw(q, EPWM(0) + TBSTS) & 2, ==, 2);

    /*
     * Running: the load replaces the count at the next TBCLK edge, then
     * counting goes on (100 edges after the sync: TBPHS + 99). Up-down:
     * PHSDIR gives the direction after the sync; up mode ignores it.
     */
    tb_setup(q, 4, 1000, 0);
    ww(q, EPWM(4) + TBPHS, 500);
    ww(q, EPWM(4) + TBCTL, PRDLD | MODE_UPDOWN | PHSEN | PHSDIR);
    ticks(q, 50);
    ww(q, EPWM(4) + TBCTL, PRDLD | MODE_UPDOWN | PHSEN | PHSDIR | SWFSYNC);
    ticks(q, 100);
    g_assert_cmpuint(rw(q, EPWM(4) + TBCNT), ==, 599);
    ww(q, EPWM(4) + TBCTL, PRDLD | MODE_UPDOWN | PHSEN | SWFSYNC);
    ticks(q, 100);
    g_assert_cmpuint(rw(q, EPWM(4) + TBCNT), ==, 401);
    ww(q, EPWM(4) + TBCTL, PRDLD | MODE_UP | PHSEN);
    ww(q, EPWM(4) + TBCTL, PRDLD | MODE_UP | PHSEN | SWFSYNC);
    ticks(q, 100);
    g_assert_cmpuint(rw(q, EPWM(4) + TBCNT), ==, 599);
    qtest_quit(q);
}

/*
 * EPWM5 SYNCO to ECAP0 SYNCIN and the chain: one
 * SWFSYNC on EPWM0 reaches EPWM1-5 (EPWM3 by its SYNCIN select) and ECAP0.
 */
static void test_epwm_sync_chain(void)
{
    QTestState *q = start();

    for (int n = 0; n < 6; n++) {
        ctrl(q, n, CTRL_TBCLKEN | (n == 3 ? CTRL_SYNCIN_EPWM2 : 0));
        tb_setup(q, n, 0xffff, 0);
        ww(q, EPWM(n) + TBPHS, 0x1000 + n);
        ww(q, EPWM(n) + TBCTL, PRDLD | MODE_FREEZE | PHSEN | SYNCOSEL(0));
    }
    qtest_writel(q, ECAP(0) + CNTPHS, 0xabcd0000);
    qtest_writel(q, ECAP(0) + ECCTL, EC_RESET | SYNCI_EN | SYNCO_SEL(2));
    ww(q, EPWM(0) + TBCTL, PRDLD | MODE_FREEZE | PHSEN | SWFSYNC);
    ticks(q, 1);
    for (int n = 0; n < 6; n++) {
        g_assert_cmpuint(rw(q, EPWM(n) + TBCNT), ==, 0x1000 + n);
    }
    g_assert_cmphex(qtest_readl(q, ECAP(0) + TSCNT), ==, 0xabcd0000);
    /* EPWM3 SYNCIN select 0: the EPWM3_SYNCI pin, not EPWM2 */
    ctrl(q, 3, CTRL_TBCLKEN);
    for (int n = 0; n < 6; n++) {
        ww(q, EPWM(n) + TBCNT, 0);
    }
    ww(q, EPWM(0) + TBCTL, PRDLD | MODE_FREEZE | PHSEN | SWFSYNC);
    ticks(q, 1);
    g_assert_cmpuint(rw(q, EPWM(2) + TBCNT), ==, 0x1002);
    for (int n = 3; n < 6; n++) {
        g_assert_cmpuint(rw(q, EPWM(n) + TBCNT), ==, 0);
    }
    qtest_quit(q);
}

/*
 * the event-trigger
 * select counts each event; in up-down mode CMPA/CMPB match twice per
 * cycle (once up, once down), PRD and zero once.
 */
static void test_epwm_cmp_events(void)
{
    static const uint16_t sel[6] = { 1, 2, 4, 5, 6, 7 };
    QTestState *q = start();

    for (int n = 0; n < 6; n++) {
        tb_setup(q, n, 100, 0);
        cmp_now(q, n, 40, 60);
        ww(q, EPWM(n) + ETSEL, sel[n]);         /* INTEN = 0 */
        ww(q, EPWM(n) + ETPS, 3);
        tb_mode(q, n, MODE_UPDOWN);
    }
    for (int n = 0; n < 6; n++) {
        ctrl(q, n, CTRL_TBCLKEN);
    }
    ticks(q, 200);
    half(q);
    for (int n = 0; n < 6; n++) {
        g_assert_cmphex(rw(q, EPWM(n) + ETPS), ==, (1 << 2) | 3);
    }
    ticks(q, 200);
    for (int n = 0; n < 6; n++) {
        g_assert_cmphex(rw(q, EPWM(n) + ETPS), ==, (2 << 2) | 3);
    }
    qtest_quit(q);
}

/*
 * up and down mode: one compare event per cycle;
 * up-down with CMPx = 0 or CMPx = TBPRD: one per cycle (up and down
 * events together).
 */
static void test_epwm_cmp_once(void)
{
    QTestState *q = start();

    tb_setup(q, 0, 99, 0);              /* up, CAU */
    cmp_now(q, 0, 50, 0);
    ww(q, EPWM(0) + ETSEL, 4);
    tb_setup(q, 1, 99, 0);              /* down, CAD */
    cmp_now(q, 1, 50, 0);
    ww(q, EPWM(1) + ETSEL, 5);
    for (int n = 2; n < 6; n++) {       /* up-down, cycle 100 */
        tb_setup(q, n, 50, 0);
        cmp_now(q, n, 0, 50);
        ww(q, EPWM(n) + ETSEL, (uint16_t[]){ 4, 5, 6, 7 }[n - 2]);
    }
    for (int n = 0; n < 6; n++) {
        ww(q, EPWM(n) + ETPS, 3);
        tb_mode(q, n, n == 0 ? MODE_UP : n == 1 ? MODE_DOWN : MODE_UPDOWN);
        ctrl(q, n, CTRL_TBCLKEN);
    }
    ticks(q, 200);
    half(q);
    g_assert_cmpuint(rw(q, EPWM(0) + ETPS) >> 2, ==, 2);
    g_assert_cmpuint(rw(q, EPWM(1) + ETPS) >> 2, ==, 2);
    /* CMPA = 0: CAU + CAD; CMPB = TBPRD: CBU + CBD; once per cycle */
    g_assert_cmpuint((rw(q, EPWM(2) + ETPS) >> 2) +
                     (rw(q, EPWM(3) + ETPS) >> 2), ==, 2);
    g_assert_cmpuint((rw(q, EPWM(4) + ETPS) >> 2) +
                     (rw(q, EPWM(5) + ETPS) >> 2), ==, 2);
    qtest_quit(q);
}

/*
 * CMPA/CMPB shadow loads by LOADxMODE
 * (period, either, frozen), SHDWxFULL, a write while full replaces the
 * shadow, a 16-bit CMPAHR write leaves SHDWAFULL alone.
 */
static void test_epwm_cmp_load_modes(void)
{
    QTestState *q = start();

    ctrl(q, 0, CTRL_TBCLKEN);
    tb_setup(q, 0, 99, 0);              /* up: PRD at 99, zero at 100 */
    ww(q, EPWM(0) + CMPCTL, 0x1 | (0x1 << 2));      /* both on period */
    ww(q, EPWM(0) + CMPA, 30);
    ww(q, EPWM(0) + CMPA, 31);          /* full: replaces the shadow */
    ww(q, EPWM(0) + CMPB, 70);
    g_assert_cmphex(rw(q, EPWM(0) + CMPCTL) & 0x300, ==, 0x300);
    ww(q, EPWM(0) + CMPAHR, 0x1200);    /* 16-bit CMPAHR: no FULL change */
    g_assert_cmphex(rw(q, EPWM(0) + CMPCTL) & 0x300, ==, 0x300);
    tb_mode(q, 0, MODE_UP);
    ticks(q, 98);
    half(q);
    g_assert_cmphex(rw(q, EPWM(0) + CMPCTL) & 0x300, ==, 0x300);
    ticks(q, 1);                        /* 99.5: period passed */
    g_assert_cmphex(rw(q, EPWM(0) + CMPCTL) & 0x300, ==, 0);
    ww(q, EPWM(0) + CMPCTL, 0x1 | (0x1 << 2) | SHDWAMODE | SHDWBMODE);
    g_assert_cmpuint(rw(q, EPWM(0) + CMPA), ==, 31);   /* active */
    g_assert_cmpuint(rw(q, EPWM(0) + CMPB), ==, 70);

    /* LOADAMODE 2 (zero or period); LOADBMODE 3 (frozen: no load) */
    ww(q, EPWM(0) + CMPCTL, 0x2 | (0x3 << 2));
    ww(q, EPWM(0) + CMPA, 40);          /* at 99.5: next is zero (100) */
    ww(q, EPWM(0) + CMPB, 80);
    ticks(q, 1);                        /* 100.5 */
    g_assert_cmphex(rw(q, EPWM(0) + CMPCTL) & 0x300, ==, SHDWBFULL);
    ticks(q, 50);                       /* 150.5 */
    ww(q, EPWM(0) + CMPA, 45);
    g_assert_cmphex(rw(q, EPWM(0) + CMPCTL) & 0x100, ==, SHDWAFULL);
    ticks(q, 48);                       /* 198.5 */
    g_assert_cmphex(rw(q, EPWM(0) + CMPCTL) & 0x100, ==, SHDWAFULL);
    ticks(q, 1);                        /* 199.5: period passed */
    g_assert_cmphex(rw(q, EPWM(0) + CMPCTL) & 0x100, ==, 0);
    ticks(q, 300);
    g_assert_cmphex(rw(q, EPWM(0) + CMPCTL) & 0x200, ==, SHDWBFULL);
    ww(q, EPWM(0) + CMPCTL, 0x2 | (0x3 << 2) | SHDWAMODE | SHDWBMODE);
    g_assert_cmpuint(rw(q, EPWM(0) + CMPA), ==, 45);
    g_assert_cmpuint(rw(q, EPWM(0) + CMPB), ==, 70);   /* never loaded */
    qtest_quit(q);
}

/*
 * each event (ZRO, PRD, CAU, CAD, CBU, CBD)
 * with each action (toggle, set, clear, nothing) on EPWMxA/B. Up-down,
 * TBPRD 100, CMPA 30, CMPB 70: CAU 30, CBU 70, PRD 100, CBD 130, CAD 170,
 * ZRO 200 (ticks from the start at 0).
 */
static void test_epwm_aq_actions(void)
{
    static const unsigned at[6] = { 15, 50, 85, 115, 150, 185 };
    static const bool a_lvl[6] = { 0, 1, 0, 1, 0, 1 };  /* before each */
    QTestState *q = start();
    unsigned t = 0;

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm0", "out");
    ctrl(q, 0, CTRL_TBCLKEN);
    tb_setup(q, 0, 100, 0);
    cmp_now(q, 0, 30, 70);
    ww(q, EPWM(0) + AQCTLA, ZRO(AQ_TGL) | PRD(AQ_TGL) | CAU(AQ_TGL) |
                            CAD(AQ_TGL) | CBU(AQ_TGL) | CBD(AQ_TGL));
    ww(q, EPWM(0) + AQCTLB, CAU(AQ_SET) | CBU(AQ_CLR) | PRD(AQ_SET) |
                            CBD(AQ_CLR) | CAD(AQ_SET) | ZRO(AQ_CLR));
    tb_mode(q, 0, MODE_UPDOWN);
    /* cycle 1: A toggles, B set/clear: both 1 after CAU, PRD, CAD */
    for (int i = 0; i < 6; i++) {
        ticks(q, at[i] - t);
        t = at[i];
        g_assert_cmpint(pin(q, 0), ==, a_lvl[i]);
        g_assert_cmpint(pin(q, 1), ==, a_lvl[i]);
    }
    ticks(q, 200 - t);
    t = 0;
    half(q);
    g_assert_false(pin(q, 0));          /* ZRO toggled */
    g_assert_false(pin(q, 1));          /* ZRO cleared */
    /* cycle 2: the opposite actions on B; A does nothing */
    ww(q, EPWM(0) + AQCTLA, 0);
    ww(q, EPWM(0) + AQCTLB, CAU(AQ_CLR) | CBU(AQ_SET) | PRD(AQ_CLR) |
                            CBD(AQ_SET) | CAD(AQ_CLR) | ZRO(AQ_SET));
    for (int i = 0; i < 6; i++) {
        ticks(q, at[i] - t);
        t = at[i];
        g_assert_false(pin(q, 0));
        g_assert_cmpint(pin(q, 1), ==, i == 2 || i == 4);
    }
    ticks(q, 200 - t);
    g_assert_true(pin(q, 1));           /* ZRO set */
    g_assert_false(pin(q, 0));
    qtest_quit(q);
}

/* restart EPWM0 from TBCNT 0 in @mode with A/B forced to @a/@b */
static void aq_restart(QTestState *q, uint16_t prd, uint16_t cmpa,
                       uint16_t cmpb, uint16_t aqa, uint16_t aqb,
                       bool a, bool b, int mode)
{
    tb_setup(q, 0, prd, 0);
    ww(q, EPWM(0) + AQCTLA, 0);
    ww(q, EPWM(0) + AQCTLB, 0);
    force_ab(q, 0, a, b);
    cmp_now(q, 0, cmpa, cmpb);
    ww(q, EPWM(0) + AQCTLA, aqa);
    ww(q, EPWM(0) + AQCTLB, aqb);
    tb_mode(q, 0, mode);
}

/*
 * simultaneous events (Table 12-330 and
 * the up/down tables): up-down at TBCNT = 0 counts as incrementing (ZRO
 * over CAD), at TBPRD as decrementing (PRD over CAU); CBU over CAU,
 * CBD over CAD; up mode CBU over CAU, CAU over ZRO; down mode ZRO over
 * CAD, CBD over CAD, CAD over PRD; a continuous software force over all.
 */
static void test_epwm_aq_priority(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm0", "out");
    ctrl(q, 0, CTRL_TBCLKEN);

    /* up-down, TBPRD 50, CMPA = 0 (A) and CMPB = TBPRD (B) */
    aq_restart(q, 50, 0, 50, ZRO(AQ_SET) | CAD(AQ_CLR),
               PRD(AQ_CLR) | CBU(AQ_SET), false, true, MODE_UPDOWN);
    ticks(q, 50);
    half(q);
    g_assert_false(pin(q, 1));          /* period: PRD (clear) won */
    ticks(q, 50);                       /* zero at 100 */
    g_assert_true(pin(q, 0));           /* zero: ZRO (set) won */

    /* up-down: CMPA = CMPB = 20: CBU over CAU (up), CBD over CAD (down) */
    aq_restart(q, 50, 20, 20, CAU(AQ_SET) | CBU(AQ_CLR) | CAD(AQ_CLR) |
               CBD(AQ_SET), 0, true, false, MODE_UPDOWN);
    ticks(q, 20);
    half(q);
    g_assert_false(pin(q, 0));          /* up at 20: CBU (clear) */
    ticks(q, 60);                       /* down at 20 (tick 80) */
    g_assert_true(pin(q, 0));           /* CBD (set) */

    /* up: CMPA = CMPB = 20: CBU over CAU; CMPA = 0: CAU over ZRO */
    aq_restart(q, 99, 20, 20, CAU(AQ_SET) | CBU(AQ_CLR), 0, true, false,
               MODE_UP);
    ticks(q, 20);
    half(q);
    g_assert_false(pin(q, 0));
    aq_restart(q, 99, 0, 0, CAU(AQ_CLR) | ZRO(AQ_SET), 0, true, false,
               MODE_UP);
    ticks(q, 100);
    half(q);
    g_assert_false(pin(q, 0));          /* zero at 100: CAU (clear) */

    /*
     * down (TBPRD 99: tick 1 at TBPRD, zero at tick 100): CMPA = 0 with
     * ZRO; CMPA = CMPB = 20: CBD over CAD; CMPA >= TBPRD: CAD over PRD
     */
    aq_restart(q, 99, 0, 20, ZRO(AQ_SET) | CAD(AQ_CLR),
               CAD(AQ_SET) | CBD(AQ_CLR), false, true, MODE_DOWN);
    ticks(q, 100);
    half(q);
    g_assert_true(pin(q, 0));           /* zero: ZRO (set) */
    aq_restart(q, 99, 20, 20, CAD(AQ_SET) | CBD(AQ_CLR), 0, true, false,
               MODE_DOWN);
    ticks(q, 80);
    half(q);
    g_assert_false(pin(q, 0));          /* 20 at tick 80: CBD (clear) */
    aq_restart(q, 99, 150, 0, CAD(AQ_SET) | PRD(AQ_CLR), 0, false, false,
               MODE_DOWN);
    ticks(q, 1);
    half(q);
    g_assert_true(pin(q, 0));           /* TBPRD: CAD (set) over PRD */

    /* a continuous software force holds the output against the events */
    ww(q, EPWM(0) + AQSFRC, 0xc0);      /* RLDCSF: immediate */
    ww(q, EPWM(0) + AQCSFRC, 0x1);      /* CSFA low */
    aq_restart(q, 99, 50, 50, ZRO(AQ_SET) | PRD(AQ_SET) | CAD(AQ_SET), 0,
               false, false, MODE_DOWN);
    ticks(q, 200);
    g_assert_false(pin(q, 0));
    ww(q, EPWM(0) + AQSFRC, 0xc0);
    ww(q, EPWM(0) + AQCSFRC, 0x0);      /* force off: events act again */
    ticks(q, 2);                        /* TBPRD at 201: PRD set */
    g_assert_true(pin(q, 0));
    qtest_quit(q);
}

/*
 * compare values above the period: up mode never;
 * down mode at the period match for CMPx >= TBPRD; up-down at the period
 * match for CMPx >= TBPRD.
 */
static void test_epwm_aq_cmp_above(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm0", "out");
    ctrl(q, 0, CTRL_TBCLKEN);
    aq_restart(q, 99, 150, 99, CAU(AQ_SET), CBU(AQ_SET), false, false,
               MODE_UP);
    ticks(q, 350);
    g_assert_false(pin(q, 0));          /* CMPA > TBPRD: no CAU */
    g_assert_true(pin(q, 1));           /* CMPB = TBPRD: CBU at 99 */
    aq_restart(q, 99, 150, 99, CAD(AQ_SET), CBD(AQ_SET), false, false,
               MODE_DOWN);
    ticks(q, 1);                        /* TBCNT 0 -> TBPRD */
    half(q);
    g_assert_true(pin(q, 0));
    g_assert_true(pin(q, 1));
    aq_restart(q, 50, 80, 50, CAU(AQ_SET) | CAD(AQ_SET),
               CBU(AQ_SET) | CBD(AQ_SET), false, false, MODE_UPDOWN);
    ticks(q, 49);
    half(q);
    g_assert_false(pin(q, 0));
    g_assert_false(pin(q, 1));
    ticks(q, 1);                        /* period match at 50 */
    g_assert_true(pin(q, 0));
    g_assert_true(pin(q, 1));
    qtest_quit(q);
}

/*
 * duty limits: up-down CAU set / CAD clear gives 0 %
 * at CMPA = 0 and 100 % at CMPA = TBPRD; up mode ZRO set / CAU clear 0 %
 * at CMPA = 0 and 100 % at CMPA = TBPRD + 1; in up mode the zero action
 * comes one TBCLK after the period action.
 */
static void test_epwm_aq_duty_limits(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm0", "out");
    ctrl(q, 0, CTRL_TBCLKEN);
    /* up-down TBPRD 50: A CMPA = 0 (starts high), B CMPB = TBPRD (low) */
    aq_restart(q, 50, 0, 50, CAU(AQ_SET) | CAD(AQ_CLR),
               CBU(AQ_SET) | CBD(AQ_CLR), true, false, MODE_UPDOWN);
    ticks(q, 100);                      /* first period and zero */
    half(q);
    for (int i = 0; i < 12; i++) {      /* 3 cycles, sampled 4 per cycle */
        g_assert_false(pin(q, 0));      /* 0 % */
        g_assert_true(pin(q, 1));       /* 100 % */
        ticks(q, 25);
    }
    /* up TBPRD 99: A CMPA = 0 (0 %), B CMPB = TBPRD + 1 (100 %) */
    aq_restart(q, 99, 0, 100, ZRO(AQ_SET) | CAU(AQ_CLR),
               ZRO(AQ_SET) | CBU(AQ_CLR), false, false, MODE_UP);
    ticks(q, 100);
    half(q);
    for (int i = 0; i < 12; i++) {
        g_assert_false(pin(q, 0));
        g_assert_true(pin(q, 1));
        ticks(q, 25);
    }
    /* ZRO set, PRD clear: high for exactly one TBCLK */
    aq_restart(q, 99, 0, 0, ZRO(AQ_SET) | PRD(AQ_CLR), 0, true, false,
               MODE_UP);
    ticks(q, 98);
    half(q);
    g_assert_true(pin(q, 0));
    ticks(q, 1);                        /* 99.5: period */
    g_assert_false(pin(q, 0));
    ticks(q, 1);                        /* 100.5: zero */
    g_assert_true(pin(q, 0));
    ticks(q, 1);
    g_assert_true(pin(q, 0));
    qtest_quit(q);
}

/*
 * TI's example waveforms (Figs. 12-272 to 12-275, Tables
 * 12-338 to 12-345): up-count pulse with B a 50 % square at half the
 * frequency; up-down dual-edge symmetric; symmetric complementary;
 * up-down dual-edge asymmetric; compares loaded from the shadow at zero.
 */
static void test_epwm_aq_examples(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm0", "out");
    ctrl(q, 0, CTRL_TBCLKEN);

    /* A1: up, TBPRD 99, CAU set / CBU clear on A, ZRO toggle on B */
    aq_restart(q, 99, 20, 60, CAU(AQ_SET) | CBU(AQ_CLR), ZRO(AQ_TGL),
               false, false, MODE_UP);
    ticks(q, 10);
    half(q);
    g_assert_false(pin(q, 0));
    ticks(q, 20);                       /* 30.5 */
    g_assert_true(pin(q, 0));
    ticks(q, 40);                       /* 70.5: high time 40 = CMPB-CMPA */
    g_assert_false(pin(q, 0));
    g_assert_false(pin(q, 1));
    ticks(q, 40);                       /* 110.5: B toggled at 100 */
    g_assert_true(pin(q, 1));
    ticks(q, 89);                       /* 199.5: high for a whole period */
    g_assert_true(pin(q, 1));
    ticks(q, 1);                        /* 200.5: toggled at 200 */
    g_assert_false(pin(q, 1));

    /*
     * A2/A5: up-down TBPRD 100, CMPA/CMPB through the shadow loaded at
     * zero (CMPCTL reset: shadow, load at zero): A CAU set, CAD clear;
     * B CBU set, CBD clear (both centred).
     */
    tb_setup(q, 0, 100, 0);
    ww(q, EPWM(0) + AQCTLA, 0);
    ww(q, EPWM(0) + AQCTLB, 0);
    force_ab(q, 0, false, false);
    ww(q, EPWM(0) + CMPCTL, 0);
    ww(q, EPWM(0) + CMPA, 30);
    ww(q, EPWM(0) + CMPB, 60);
    ww(q, EPWM(0) + AQCTLA, CAU(AQ_SET) | CAD(AQ_CLR));
    ww(q, EPWM(0) + AQCTLB, CBU(AQ_SET) | CBD(AQ_CLR));
    tb_mode(q, 0, MODE_UPDOWN);
    ticks(q, 200);                      /* first zero: shadows loaded */
    g_assert_cmphex(rw(q, EPWM(0) + CMPCTL) & 0x300, ==, 0);
    half(q);
    ticks(q, 35);                       /* 35.5 up */
    g_assert_true(pin(q, 0));
    g_assert_false(pin(q, 1));
    ticks(q, 30);                       /* 65.5 up */
    g_assert_true(pin(q, 1));
    ticks(q, 80);                       /* 145.5 = 54.5 down */
    g_assert_true(pin(q, 0));
    g_assert_false(pin(q, 1));          /* CBD at 60 down */
    ticks(q, 24);                       /* 169.5 = 30.5 down */
    g_assert_true(pin(q, 0));
    ticks(q, 1);                        /* 29.5 down: CAD at 30 */
    g_assert_false(pin(q, 0));

    /* A3: B complementary: CBU clear, CBD set */
    aq_restart(q, 100, 30, 40, CAU(AQ_SET) | CAD(AQ_CLR),
               CBU(AQ_CLR) | CBD(AQ_SET), false, true, MODE_UPDOWN);
    ticks(q, 35);
    half(q);
    g_assert_true(pin(q, 0));
    g_assert_true(pin(q, 1));           /* dead band CMPA..CMPB */
    ticks(q, 10);                       /* 45.5 */
    g_assert_true(pin(q, 0));
    g_assert_false(pin(q, 1));
    ticks(q, 120);                      /* 165.5 = 34.5 down */
    g_assert_true(pin(q, 0));
    g_assert_true(pin(q, 1));
    ticks(q, 10);                       /* 24.5 down */
    g_assert_false(pin(q, 0));
    g_assert_true(pin(q, 1));

    /* A4: A CAU set, CBD clear; B ZRO clear, PRD set */
    aq_restart(q, 100, 30, 60, CAU(AQ_SET) | CBD(AQ_CLR),
               ZRO(AQ_CLR) | PRD(AQ_SET), false, false, MODE_UPDOWN);
    ticks(q, 30);
    half(q);
    g_assert_true(pin(q, 0));
    g_assert_false(pin(q, 1));
    ticks(q, 70);                       /* 100.5: period */
    g_assert_true(pin(q, 0));
    g_assert_true(pin(q, 1));
    ticks(q, 40);                       /* 140.5 = 59.5 down */
    g_assert_false(pin(q, 0));
    ticks(q, 60);                       /* 200.5: zero */
    g_assert_false(pin(q, 1));
    qtest_quit(q);
}

/* a sync that jumps TBCNT past CMPA skips that compare event */
static void test_epwm_sync_skip(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm0", "out");
    ctrl(q, 0, CTRL_TBCLKEN);
    tb_setup(q, 0, 99, 0);
    cmp_now(q, 0, 50, 0);
    ww(q, EPWM(0) + TBPHS, 60);
    ww(q, EPWM(0) + AQCTLA, CAU(AQ_SET));
    ww(q, EPWM(0) + TBCTL, PRDLD | MODE_UP | PHSEN);
    ticks(q, 40);
    ww(q, EPWM(0) + TBCTL, PRDLD | MODE_UP | PHSEN | SWFSYNC);
    ticks(q, 80);                       /* 60 .. 99, 0 .. 39 */
    half(q);
    g_assert_false(pin(q, 0));          /* 50 jumped over */
    ticks(q, 20);                       /* past 50 in the next cycle */
    g_assert_true(pin(q, 0));
    qtest_quit(q);
}

/*
 * AQCSFRC shadow reload by RLDCSF (1: at
 * the period, 2: at zero or period), CSFx 3 = no force, one-time force
 * bits read 0.
 */
static void test_epwm_csf_reload(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm0", "out");
    ctrl(q, 0, CTRL_TBCLKEN);
    tb_setup(q, 0, 99, 0);
    ww(q, EPWM(0) + AQSFRC, 0x40);      /* RLDCSF 1: period */
    tb_mode(q, 0, MODE_UP);
    ticks(q, 10);
    ww(q, EPWM(0) + AQCSFRC, 0x2);      /* CSFA high, shadow */
    ticks(q, 88);
    half(q);                            /* 98.5 */
    g_assert_false(pin(q, 0));
    ticks(q, 1);                        /* 99.5 */
    g_assert_true(pin(q, 0));
    ww(q, EPWM(0) + AQSFRC, 0x80);      /* RLDCSF 2: zero or period */
    ww(q, EPWM(0) + AQCSFRC, 0x1);      /* CSFA low: at zero (100) */
    ticks(q, 1);
    g_assert_false(pin(q, 0));
    ticks(q, 20);                       /* 120.5 */
    ww(q, EPWM(0) + AQCSFRC, 0x2);      /* at the period (199) */
    ticks(q, 78);                       /* 198.5 */
    g_assert_false(pin(q, 0));
    ticks(q, 1);
    g_assert_true(pin(q, 0));
    /* CSFA 3: no force; the action qualifier drives A again */
    ww(q, EPWM(0) + AQCTLA, ZRO(AQ_CLR));
    ww(q, EPWM(0) + AQCSFRC, 0x3);
    ticks(q, 2);                        /* load at zero (200) */
    ticks(q, 100);                      /* zero at 300: ZRO clears */
    g_assert_false(pin(q, 0));
    ww(q, EPWM(0) + AQSFRC, 0xe6);      /* OTSFA set, RLDCSF 3 */
    g_assert_true(pin(q, 0));
    g_assert_cmphex(rw(q, EPWM(0) + AQSFRC), ==, 0xc2);
    qtest_quit(q);
}

/* drive EPWM0's action-qualifier outputs (continuous force, immediate) */
static void aq_lvl(QTestState *q, bool a, bool b)
{
    ww(q, EPWM(0) + AQCSFRC, (a ? 2 : 1) | ((b ? 2 : 1) << 2));
}

/*
 * dead band: OUT_MODE 0 bypass (POLSEL and
 * IN_MODE no effect), OUT_MODE 3 with POLSEL AH / ALC / AL, IN_MODE
 * sources (A, B, mixed), OUT_MODE 1 and 2, delays of DEL TBCLKs (10
 * bits, TBCLK divided), the trip zone after the dead band.
 */
static void test_epwm_db_modes(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm0", "out");
    ctrl(q, 0, CTRL_TBCLKEN | CTRL_EALLOW);
    ww(q, EPWM(0) + TBCTL, PRDLD | MODE_FREEZE);    /* TBCLK = FICLK */
    ww(q, EPWM(0) + AQSFRC, 0xc0);      /* RLDCSF 3: immediate */
    ww(q, EPWM(0) + DBRED, 20);
    ww(q, EPWM(0) + DBFED, 10);

    /* OUT_MODE 0: bypass */
    ww(q, EPWM(0) + DBCTL, 0x3c);       /* IN_MODE 3, POLSEL 3 */
    aq_lvl(q, true, false);
    g_assert_true(pin(q, 0));
    g_assert_false(pin(q, 1));
    aq_lvl(q, false, true);
    g_assert_false(pin(q, 0));
    g_assert_true(pin(q, 1));

    /* OUT_MODE 3, POLSEL 0 (AH), IN_MODE 0: A = RED(A), B = FED(A) */
    aq_lvl(q, false, false);
    ticks(q, 30);
    ww(q, EPWM(0) + DBCTL, 0x03);
    aq_lvl(q, true, false);
    g_assert_false(pin(q, 0));
    g_assert_true(pin(q, 1));           /* FED: rising at once */
    ticks(q, 19);
    half(q);
    g_assert_false(pin(q, 0));
    ticks(q, 1);                        /* 20.5: RED done */
    g_assert_true(pin(q, 0));
    aq_lvl(q, false, false);
    g_assert_false(pin(q, 0));          /* RED: falling at once */
    g_assert_true(pin(q, 1));
    ticks(q, 10);
    g_assert_false(pin(q, 1));          /* FED: 10 later */

    /* POLSEL 1 (ALC): A inverted; POLSEL 3 (AL): both inverted */
    ww(q, EPWM(0) + DBCTL, 0x07);
    ticks(q, 1);
    g_assert_true(pin(q, 0));
    g_assert_false(pin(q, 1));
    ww(q, EPWM(0) + DBCTL, 0x0f);
    ticks(q, 1);
    g_assert_true(pin(q, 0));
    g_assert_true(pin(q, 1));

    /* IN_MODE 3: B for both delays; A in has no effect */
    ww(q, EPWM(0) + DBCTL, 0x33);
    aq_lvl(q, true, false);
    ticks(q, 30);
    g_assert_false(pin(q, 0));
    g_assert_false(pin(q, 1));
    aq_lvl(q, false, true);
    g_assert_true(pin(q, 1));
    ticks(q, 21);
    g_assert_true(pin(q, 0));
    aq_lvl(q, false, false);
    ticks(q, 30);

    /* IN_MODE 1: B for RED (A out), A for FED (B out) */
    ww(q, EPWM(0) + DBCTL, 0x13);
    aq_lvl(q, true, false);
    ticks(q, 30);
    g_assert_false(pin(q, 0));
    g_assert_true(pin(q, 1));
    aq_lvl(q, false, true);
    ticks(q, 30);
    g_assert_true(pin(q, 0));
    g_assert_false(pin(q, 1));
    /* IN_MODE 2: A for RED, B for FED */
    ww(q, EPWM(0) + DBCTL, 0x23);
    ticks(q, 30);
    g_assert_false(pin(q, 0));
    g_assert_true(pin(q, 1));
    aq_lvl(q, false, false);
    ticks(q, 30);

    /* OUT_MODE 1: A = A in, B = FED(A in); OUT_MODE 2: A = RED, B = B in */
    ww(q, EPWM(0) + DBCTL, 0x01);
    aq_lvl(q, true, false);
    g_assert_true(pin(q, 0));
    g_assert_true(pin(q, 1));
    aq_lvl(q, false, false);
    g_assert_false(pin(q, 0));
    g_assert_true(pin(q, 1));
    ticks(q, 10);
    g_assert_false(pin(q, 1));
    ww(q, EPWM(0) + DBCTL, 0x02);
    aq_lvl(q, true, true);
    g_assert_false(pin(q, 0));
    g_assert_true(pin(q, 1));
    ticks(q, 20);
    g_assert_true(pin(q, 0));
    aq_lvl(q, false, false);
    ticks(q, 30);

    /* DEL 10 bits, counted in TBCLKs: HSPCLKDIV 1 (/2) doubles the time */
    ww(q, EPWM(0) + TBCTL, PRDLD | MODE_FREEZE | (1 << 7));
    ww(q, EPWM(0) + DBRED, 0x400 | 30); /* bit 10 not stored */
    g_assert_cmphex(rw(q, EPWM(0) + DBRED), ==, 30);
    ww(q, EPWM(0) + DBCTL, 0x03);
    aq_lvl(q, true, false);
    ticks(q, 59);
    half(q);
    g_assert_false(pin(q, 0));
    ticks(q, 1);
    g_assert_true(pin(q, 0));

    /* trip zone after the dead band: TZA force low wins */
    ww(q, EPWM(0) + TZCTL, 0x2);
    ww(q, EPWM(0) + TZFRC, 0x4);
    g_assert_false(pin(q, 0));
    ww(q, EPWM(0) + TZCLR, 0x5);
    g_assert_true(pin(q, 0));
    qtest_quit(q);
}

/*
 * PCCTL.CHPEN = 0 (reset) bypasses the chopper: the pins follow
 * the dead band output.
 */
static void test_epwm_chopper_bypass(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm1", "out");
    g_assert_cmphex(rw(q, EPWM(1) + PCCTL), ==, 0);
    ww(q, EPWM(1) + AQSFRC, 0xc0);
    ww(q, EPWM(1) + AQCSFRC, 0x2 | (0x1 << 2));
    g_assert_true(pin(q, 0));
    g_assert_false(pin(q, 1));
    ctrl(q, 1, CTRL_TBCLKEN);
    qtest_clock_step(q, 10000);
    g_assert_true(pin(q, 0));
    g_assert_false(pin(q, 1));
    qtest_quit(q);
}

/*
 * six active-low trip inputs shared
 * by all six EPWMs, pin k at TZSEL bit k (CBC) and 8 + k (OSHT), a short
 * low pulse latches a one-shot trip with the time bases stopped, a
 * module that selects no input is not tripped.
 */
static void test_epwm_tz_shared(void)
{
    QTestState *q = start();

    for (int n = 0; n < 6; n++) {
        ctrl(q, n, CTRL_EALLOW);        /* TB_CLKEN 0 */
    }
    ww(q, EPWM(2) + TZSEL, 1 << (8 + 3));
    ww(q, EPWM(5) + TZSEL, 1 << (8 + 3));
    ww(q, EPWM(1) + TZSEL, 1 << 5);
    ww(q, EPWM(4) + TZSEL, 1 << (8 + 5));
    qtest_set_irq_in(q, "/machine/soc", "epwm-tz", 3, 0);
    qtest_set_irq_in(q, "/machine/soc", "epwm-tz", 3, 1);
    for (int n = 0; n < 6; n++) {
        g_assert_cmphex(rw(q, EPWM(n) + TZFLG), ==,
                        n == 2 || n == 5 ? 0x4 : 0);
    }
    qtest_set_irq_in(q, "/machine/soc", "epwm-tz", 5, 0);
    g_assert_cmphex(rw(q, EPWM(1) + TZFLG), ==, 0x2);
    g_assert_cmphex(rw(q, EPWM(4) + TZFLG), ==, 0x4);
    g_assert_cmphex(rw(q, EPWM(0) + TZFLG), ==, 0);
    qtest_set_irq_in(q, "/machine/soc", "epwm-tz", 5, 1);
    qtest_quit(q);
}

/*
 * CBC trip with TZEINT.CBC
 * pulses TRIPZINT (SPI 316); TZFLG.INT holds off further pulses until
 * TZCLR.INT, and clearing INT with a flag still set pulses again; a CBC
 * input still low at TBCNT = 0 keeps the trip, and sets TZFLG.CBC again
 * at once after TZCLR.CBC; TZCLR 0 bits do nothing.
 */
static void test_epwm_tz_int(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/epwm0", "out");
    ctrl(q, 0, CTRL_TBCLKEN | CTRL_EALLOW);
    unpend(q, 316);
    tb_setup(q, 0, 99, 0);
    tb_mode(q, 0, MODE_UP);
    ww(q, EPWM(0) + AQSFRC, 0xc0);
    ww(q, EPWM(0) + AQCSFRC, 0x2);      /* A high */
    ww(q, EPWM(0) + TZSEL, 1 << 2);     /* TZ2 CBC */
    ww(q, EPWM(0) + TZCTL, 0x2);        /* TZA low */
    ww(q, EPWM(0) + TZEINT, 0x6);
    qtest_set_irq_in(q, "/machine/soc", "epwm-tz", 2, 0);
    g_assert_false(pin(q, 0));
    g_assert_cmphex(rw(q, EPWM(0) + TZFLG), ==, 0x3);
    g_assert_true(pending(q, 316));
    unpend(q, 316);
    ww(q, EPWM(0) + TZFRC, 0x4);        /* OST too: INT still set */
    g_assert_cmphex(rw(q, EPWM(0) + TZFLG), ==, 0x7);
    g_assert_false(pending(q, 316));
    ww(q, EPWM(0) + TZCLR, 0);          /* nothing */
    g_assert_cmphex(rw(q, EPWM(0) + TZFLG), ==, 0x7);
    ww(q, EPWM(0) + TZCLR, 0x1);        /* INT: CBC/OST set: again */
    g_assert_true(pending(q, 316));
    g_assert_cmphex(rw(q, EPWM(0) + TZFLG), ==, 0x7);
    unpend(q, 316);
    ww(q, EPWM(0) + TZCLR, 0x4);        /* OST off; CBC held by TZ2 */
    ticks(q, 250);                      /* zeros at 100, 200 */
    g_assert_false(pin(q, 0));
    ww(q, EPWM(0) + TZCLR, 0x2);        /* input still low: CBC again */
    g_assert_cmphex(rw(q, EPWM(0) + TZFLG) & 0x2, ==, 0x2);
    qtest_set_irq_in(q, "/machine/soc", "epwm-tz", 2, 1);
    ticks(q, 30);
    g_assert_false(pin(q, 0));          /* until the next zero */
    ticks(q, 30);                       /* zero at 300 */
    g_assert_true(pin(q, 0));
    qtest_quit(q);
}

/*
 * without CTRL_MMR EPWMn_CTRL.EALLOW the TZ registers
 * (TZSEL, TZCTL, TZEINT, TZCLR, TZFRC) take no writes.
 */
static void test_epwm_eallow(void)
{
    QTestState *q = start();

    ctrl(q, 0, CTRL_EALLOW);
    ww(q, EPWM(0) + TZSEL, 0x0100);
    ww(q, EPWM(0) + TZCTL, 0x5);
    ww(q, EPWM(0) + TZEINT, 0x2);
    ww(q, EPWM(0) + TZFRC, 0x4);
    g_assert_cmphex(rw(q, EPWM(0) + TZFLG), ==, 0x4);
    ctrl(q, 0, 0);
    ww(q, EPWM(0) + TZSEL, 0x0202);
    ww(q, EPWM(0) + TZCTL, 0xa);
    ww(q, EPWM(0) + TZEINT, 0x4);
    ww(q, EPWM(0) + TZCLR, 0x4);
    ww(q, EPWM(0) + TZFRC, 0x2);
    g_assert_cmphex(rw(q, EPWM(0) + TZSEL), ==, 0x0100);
    g_assert_cmphex(rw(q, EPWM(0) + TZCTL), ==, 0x5);
    g_assert_cmphex(rw(q, EPWM(0) + TZEINT), ==, 0x2);
    g_assert_cmphex(rw(q, EPWM(0) + TZFLG), ==, 0x4);   /* OST kept */
    ctrl(q, 0, CTRL_EALLOW);
    ww(q, EPWM(0) + TZCLR, 0x4);
    g_assert_cmphex(rw(q, EPWM(0) + TZFLG), ==, 0);
    qtest_quit(q);
}

/*
 * INTPRD 1 and 3, INTCNT read-only and
 * counting while INTEN = 0 up to INTPRD (no pulse), ETINT SPI 312.
 */
static void test_epwm_et_prescale(void)
{
    QTestState *q = start();

    ctrl(q, 2, CTRL_TBCLKEN);
    unpend(q, 312);
    tb_setup(q, 2, 99, 0);
    ww(q, EPWM(2) + ETSEL, 0x2);        /* INTSEL PRD, INTEN 0 */
    ww(q, EPWM(2) + ETPS, 0x3 | 0xc);   /* INTCNT bits not written */
    g_assert_cmphex(rw(q, EPWM(2) + ETPS), ==, 0x3);
    tb_mode(q, 2, MODE_UP);
    ticks(q, 250);                      /* periods at 99, 199 */
    g_assert_cmphex(rw(q, EPWM(2) + ETPS), ==, (2 << 2) | 3);
    ticks(q, 300);                      /* held at INTPRD */
    g_assert_cmphex(rw(q, EPWM(2) + ETPS), ==, (3 << 2) | 3);
    g_assert_false(pending(q, 312));

    /* INTPRD 1, INTEN 1: each period (after ETCLR) pulses */
    ctrl(q, 3, CTRL_TBCLKEN);
    unpend(q, 313);
    tb_setup(q, 3, 99, 0);
    ww(q, EPWM(3) + ETSEL, 0xa);
    ww(q, EPWM(3) + ETPS, 1);
    tb_mode(q, 3, MODE_UP);
    ticks(q, 100);
    g_assert_true(pending(q, 313));
    g_assert_cmphex(rw(q, EPWM(3) + ETFLG), ==, 1);
    g_assert_cmphex(rw(q, EPWM(3) + ETPS) >> 2, ==, 0);
    unpend(q, 313);
    ww(q, EPWM(3) + ETCLR, 1);
    ticks(q, 100);
    g_assert_true(pending(q, 313));

    /* INTPRD 3: the third event pulses */
    ctrl(q, 4, CTRL_TBCLKEN);
    unpend(q, 314);
    tb_setup(q, 4, 99, 0);
    ww(q, EPWM(4) + ETSEL, 0x9);        /* zero */
    ww(q, EPWM(4) + ETPS, 3);
    tb_mode(q, 4, MODE_UP);
    ticks(q, 250);                      /* zeros at 100, 200 */
    g_assert_false(pending(q, 314));
    g_assert_cmphex(rw(q, EPWM(4) + ETPS) >> 2, ==, 2);
    ticks(q, 100);                      /* 300 */
    g_assert_true(pending(q, 314));
    g_assert_cmphex(rw(q, EPWM(4) + ETPS) >> 2, ==, 0);
    qtest_quit(q);
}

/*
 * TI's interrupt init order: a flag set before the
 * interrupt is enabled interrupts at the enable unless it is cleared
 * first (TZCLR / ETCLR), so clearing spurious flags first gives none.
 */
static void test_epwm_init_order(void)
{
    QTestState *q = start();

    for (int n = 0; n < 2; n++) {
        ctrl(q, n, CTRL_EALLOW);
        unpend(q, 316 + n);
        ww(q, EPWM(n) + TZFRC, 0x4);    /* spurious OST, TZEINT 0 */
        g_assert_cmphex(rw(q, EPWM(n) + TZFLG), ==, 0x4);
        g_assert_false(pending(q, 316 + n));
    }
    ww(q, EPWM(0) + TZCLR, 0x5);        /* cleared first */
    ww(q, EPWM(0) + TZEINT, 0x4);
    ww(q, EPWM(1) + TZEINT, 0x4);       /* not cleared */
    g_assert_false(pending(q, 316));
    g_assert_true(pending(q, 317));

    /* ET: a flag left from an earlier interrupt, cleared by ETCLR */
    unpend(q, 310);
    ww(q, EPWM(0) + ETSEL, 0x9);
    ww(q, EPWM(0) + ETPS, 1);
    ww(q, EPWM(0) + ETFRC, 1);
    g_assert_true(pending(q, 310));
    ww(q, EPWM(0) + ETSEL, 0x1);        /* disable */
    ww(q, EPWM(0) + ETCLR, 1);
    g_assert_cmphex(rw(q, EPWM(0) + ETFLG), ==, 0);
    unpend(q, 310);
    ww(q, EPWM(0) + ETSEL, 0x9);        /* enable: nothing pending */
    g_assert_false(pending(q, 310));
    qtest_quit(q);
}

/* ------------------------------------------------------------------ ECAP */

static void ecap_edge(QTestState *q, int n, int level)
{
    qtest_set_irq_in(q, "/machine/soc", "ecap-in", n, level);
}

/*
 * Three instances ECAP0-2, each with
 * its own input pin, interrupt (SPI 325 + n) and registers; TI's 16-bit
 * halves (ECCTL1/2, ECEINT/ECFLG, ECCLR/ECFRC) at +0/+2; PID 44D24100h.
 */
static void test_ecap_instances(void)
{
    QTestState *q = start();

    for (int n = 0; n < 3; n++) {
        g_assert_cmphex(qtest_readl(q, ECAP(n) + 0x5c), ==, 0x44d24100);
        g_assert_cmphex(qtest_readw(q, ECAP(n) + ECCTL + 2), ==, 0x0006);
        qtest_writew(q, ECAP(n) + ECCTL, CAPLDEN);          /* ECCTL1 */
        qtest_writew(q, ECAP(n) + ECCTL + 2, 0x0010);       /* TSCNTSTP */
        g_assert_cmphex(qtest_readl(q, ECAP(n) + ECCTL), ==,
                        TSCNTSTP | CAPLDEN);
    }
    for (int n = 0; n < 3; n++) {
        for (int m = 0; m < 3; m++) {
            unpend(q, 325 + m);
        }
        qtest_clock_step(q, 1000);
        ecap_edge(q, n, 1);
        ecap_edge(q, n, 0);
        for (int m = 0; m < 3; m++) {
            /* CEVT1 in ECFLG (bits 31:16, the +2 half) of ECAPn only */
            g_assert_cmphex(qtest_readw(q, ECAP(m) + ECINT_EN_FLG + 2), ==,
                            m == n ? F_CEVT(1) : 0);
            g_assert_cmpint(qtest_readl(q, ECAP(m) + CAP(1)) != 0, ==,
                            m <= n);
            /* the falling edge: slot 2 waits for a rising one */
            g_assert_cmpuint(qtest_readl(q, ECAP(m) + CAP(2)), ==, 0);
        }
        qtest_writew(q, ECAP(n) + ECINT_EN_FLG, F_CEVT(2)); /* ECEINT */
        qtest_writew(q, ECAP(n) + ECINT_CLR_FRC + 2, F_CEVT(2)); /* ECFRC */
        for (int m = 0; m < 3; m++) {
            g_assert_cmpint(pending(q, 325 + m), ==, m == n);
        }
        qtest_writew(q, ECAP(n) + ECINT_CLR_FRC, 0xff);     /* ECCLR */
        g_assert_cmphex(qtest_readl(q, ECAP(n) + ECINT_EN_FLG), ==,
                        F_CEVT(2));
    }
    qtest_quit(q);
}

/* TSCNT frozen at reset (TSCNTSTP 0), counts at FICLK when 1 */
static void test_ecap_tscnt(void)
{
    QTestState *q = start();

    qtest_clock_step(q, 10000);
    g_assert_cmphex(qtest_readl(q, ECAP(0) + TSCNT), ==, 0);
    qtest_writel(q, ECAP(0) + TSCNT, 1000);
    qtest_writel(q, ECAP(0) + ECCTL, EC_RESET | TSCNTSTP);
    qtest_clock_step(q, 800 * TICK);
    g_assert_cmpuint(qtest_readl(q, ECAP(0) + TSCNT), ==, 1800);
    qtest_writel(q, ECAP(0) + ECCTL, EC_RESET);
    qtest_clock_step(q, 800 * TICK);
    g_assert_cmpuint(qtest_readl(q, ECAP(0) + TSCNT), ==, 1800);
    qtest_quit(q);
}

/*
 * SYNCI_EN loads CNTPHS on SYNCI or SWSYNC; SWSYNC also
 * reaches downstream modules through SYNCO_SEL 0 (pass-through); SYNCO_SEL
 * 2 disables the sync out; SYNCO_SEL 1 sends it at the APWM period.
 */
static void test_ecap_sync(void)
{
    QTestState *q = start();

    qtest_writel(q, ECAP(0) + CNTPHS, 0x100);
    qtest_writel(q, ECAP(1) + CNTPHS, 0x200);
    qtest_writel(q, ECAP(2) + CNTPHS, 0x300);
    /* ECAP0 SYNCI_EN 0 but pass-through; ECAP1 SYNCI_EN */
    qtest_writel(q, ECAP(0) + ECCTL, EC_RESET | SYNCO_SEL(0));
    qtest_writel(q, ECAP(1) + ECCTL, EC_RESET | SYNCI_EN | SYNCO_SEL(2));
    qtest_writel(q, ECAP(2) + ECCTL, EC_RESET | SYNCI_EN);
    ww(q, EPWM(5) + TBCTL, PRDLD | MODE_FREEZE | SWFSYNC);  /* SYNCO 0 */
    g_assert_cmphex(qtest_readl(q, ECAP(0) + TSCNT), ==, 0);
    g_assert_cmphex(qtest_readl(q, ECAP(1) + TSCNT), ==, 0x200);
    g_assert_cmphex(qtest_readl(q, ECAP(2) + TSCNT), ==, 0);  /* SYNCO 2 */
    /* SWSYNC of ECAP0 (SYNCO_SEL 0) loads ECAP1 downstream */
    qtest_writel(q, ECAP(1) + TSCNT, 0);
    qtest_writel(q, ECAP(0) + ECCTL, EC_RESET | SYNCI_EN | SWSYNC);
    g_assert_cmphex(qtest_readl(q, ECAP(0) + TSCNT), ==, 0x100);
    g_assert_cmphex(qtest_readl(q, ECAP(1) + TSCNT), ==, 0x200);
    /* SYNCO_SEL 1: ECAP1 in APWM, period CAP1 + 1 = 100: ECAP2 at PRD */
    qtest_writel(q, ECAP(1) + ECCTL, EC_RESET | CAP_APWM | SYNCO_SEL(1));
    qtest_writel(q, ECAP(1) + CAP(1), 99);
    qtest_writel(q, ECAP(1) + CAP(2), 50);
    qtest_writel(q, ECAP(1) + TSCNT, 0);
    qtest_writel(q, ECAP(1) + ECCTL, EC_RESET | CAP_APWM | SYNCO_SEL(1) |
                 TSCNTSTP);
    qtest_clock_step(q, 50 * TICK);
    g_assert_cmphex(qtest_readl(q, ECAP(2) + TSCNT), ==, 0);
    qtest_clock_step(q, 50 * TICK);
    g_assert_cmphex(qtest_readl(q, ECAP(2) + TSCNT), ==, 0x300);
    qtest_quit(q);
}

/*
 * Continuous wrap; four polarity selects, Mod4
 * steps one slot per qualified edge and loads CAPk; continuous mode wraps
 * (circular buffer); CAPLDEN 0 keeps the CAPs while flags still set.
 */
static void test_ecap_polarity_mod4(void)
{
    QTestState *q = start();
    uint32_t c[5];

    qtest_writel(q, ECAP(0) + ECCTL, EC_RESET | TSCNTSTP | CAPLDEN |
                 CAPPOL(2) | CAPPOL(4));    /* R, F, R, F */
    for (int i = 0; i < 4; i++) {
        qtest_clock_step(q, (100 + 10 * i) * TICK);
        ecap_edge(q, 0, !(i & 1));
    }
    for (int k = 1; k <= 4; k++) {
        c[k] = qtest_readl(q, ECAP(0) + CAP(k));
    }
    g_assert_cmpuint(c[1], ==, 100);
    g_assert_cmpuint(c[2] - c[1], ==, 110);
    g_assert_cmpuint(c[3] - c[2], ==, 120);
    g_assert_cmpuint(c[4] - c[3], ==, 130);
    g_assert_cmphex(qtest_readw(q, ECAP(0) + ECINT_EN_FLG + 2), ==, 0x1e);
    /* continuous: Mod4 wraps, the next two edges go to CAP1, CAP2 */
    ecap_edge(q, 0, 1);
    qtest_clock_step(q, 10 * TICK);
    ecap_edge(q, 0, 0);
    g_assert_cmpuint(qtest_readl(q, ECAP(0) + CAP(1)), ==, c[4]);
    g_assert_cmpuint(qtest_readl(q, ECAP(0) + CAP(2)), ==, c[4] + 10);
    /* CAPLDEN 0: slots and flags go on, no loads */
    qtest_writel(q, ECAP(0) + ECINT_CLR_FRC, 0xff);
    qtest_writel(q, ECAP(0) + ECCTL, EC_RESET | TSCNTSTP |
                 CAPPOL(2) | CAPPOL(4));
    qtest_clock_step(q, 10 * TICK);
    ecap_edge(q, 0, 1);                 /* slot 3 */
    qtest_clock_step(q, 10 * TICK);
    ecap_edge(q, 0, 0);                 /* slot 4 */
    g_assert_cmpuint(qtest_readl(q, ECAP(0) + CAP(3)), ==, c[3]);
    g_assert_cmpuint(qtest_readl(q, ECAP(0) + CAP(4)), ==, c[4]);
    g_assert_cmphex(qtest_readw(q, ECAP(0) + ECINT_EN_FLG + 2), ==, 0x18);
    /* CTRRST3: absolute after CEVT3 is lost, TSCNT restarts at 0 */
    qtest_writel(q, ECAP(0) + ECCTL, EC_RESET | TSCNTSTP | CAPLDEN |
                 CAPPOL(2) | CAPPOL(4) | (1u << 5));
    qtest_clock_step(q, 10 * TICK);
    ecap_edge(q, 0, 1);                 /* slot 1 */
    ecap_edge(q, 0, 0);                 /* slot 2 */
    ecap_edge(q, 0, 1);                 /* slot 3: reset after capture */
    qtest_clock_step(q, 40 * TICK);
    g_assert_cmpuint(qtest_readl(q, ECAP(0) + TSCNT), ==, 40);
    qtest_quit(q);
}

/*
 * EVTFLTPS divides the input edges by 2N up to N = 31 (/62):
 * the time between two qualified rising events is 62 input periods; with
 * 1 (/2) two input periods.
 */
static void test_ecap_prescale_range(void)
{
    QTestState *q = start();

    /* one-shot, STOPVALUE 1: CAP1/CAP2 freeze after two events */
    qtest_writel(q, ECAP(1) + ECCTL, TSCNTSTP | CAPLDEN | EVTFLTPS(31) |
                 CONT_ONESHT | STOPVALUE(1));
    for (int i = 0; i < 140; i++) {
        qtest_clock_step(q, 50 * TICK);
        ecap_edge(q, 1, 1);
        qtest_clock_step(q, 50 * TICK);
        ecap_edge(q, 1, 0);
    }
    g_assert_cmphex(qtest_readw(q, ECAP(1) + ECINT_EN_FLG + 2), ==, 0x6);
    g_assert_cmpuint(qtest_readl(q, ECAP(1) + CAP(2)) -
                     qtest_readl(q, ECAP(1) + CAP(1)), ==, 62 * 100);
    qtest_writel(q, ECAP(2) + ECCTL, TSCNTSTP | CAPLDEN | EVTFLTPS(1) |
                 CONT_ONESHT | STOPVALUE(1));
    for (int i = 0; i < 8; i++) {
        qtest_clock_step(q, 50 * TICK);
        ecap_edge(q, 2, 1);
        qtest_clock_step(q, 50 * TICK);
        ecap_edge(q, 2, 0);
    }
    g_assert_cmpuint(qtest_readl(q, ECAP(2) + CAP(2)) -
                     qtest_readl(q, ECAP(2) + CAP(1)), ==, 2 * 100);
    qtest_quit(q);
}

/*
 * capture mode: TSCNT runs past CAP1, no shadow loads, no
 * PRDEQ/CMPEQ flags; APWM mode: TSCNT restarts after CAP1, CAP3 is the
 * period shadow taken at the period, no CEVT flags or time stamps from
 * the pin, CNTOVF in both modes; APWM duty 0 % at CMP = 0, all but one
 * cycle at CMP = PRD, 100 % at CMP = PRD + 1.
 */
static void test_ecap_apwm_modes(void)
{
    QTestState *q = start();

    /* capture mode */
    qtest_writel(q, ECAP(0) + CAP(1), 100);
    qtest_writel(q, ECAP(0) + CAP(2), 50);
    qtest_writel(q, ECAP(0) + CAP(3), 300);
    qtest_writel(q, ECAP(0) + ECCTL, EC_RESET | TSCNTSTP);
    qtest_clock_step(q, 250 * TICK);
    g_assert_cmpuint(qtest_readl(q, ECAP(0) + TSCNT), ==, 250);
    g_assert_cmpuint(qtest_readl(q, ECAP(0) + CAP(1)), ==, 100);
    g_assert_cmphex(qtest_readw(q, ECAP(0) + ECINT_EN_FLG + 2), ==, 0);

    /* APWM mode: period CAP1 + 1 */
    qtest_writel(q, ECAP(1) + ECCTL, EC_RESET | CAP_APWM);
    qtest_writel(q, ECAP(1) + CAP(1), 99);
    qtest_writel(q, ECAP(1) + CAP(2), 0);
    qtest_writel(q, ECAP(1) + ECCTL, EC_RESET | CAP_APWM | TSCNTSTP);
    qtest_clock_step(q, 150 * TICK);
    g_assert_cmpuint(qtest_readl(q, ECAP(1) + TSCNT), ==, 50);
    qtest_writel(q, ECAP(1) + CAP(3), 199); /* shadow */
    g_assert_cmpuint(qtest_readl(q, ECAP(1) + CAP(1)), ==, 99);
    ecap_edge(q, 1, 1);                 /* pin is an output: ignored */
    ecap_edge(q, 1, 0);
    qtest_clock_step(q, 60 * TICK);     /* period at 99: CAP1 = 199 */
    g_assert_cmpuint(qtest_readl(q, ECAP(1) + CAP(1)), ==, 199);
    g_assert_cmpuint(qtest_readl(q, ECAP(1) + TSCNT), ==, 10);
    g_assert_cmphex(qtest_readw(q, ECAP(1) + ECINT_EN_FLG + 2) & 0x1e, ==,
                    0);
    g_assert_cmphex(qtest_readw(q, ECAP(1) + ECINT_EN_FLG + 2) & F_PRDEQ,
                    ==, F_PRDEQ);
    /* CNTOVF in APWM mode: a count above CAP1 runs to the wrap */
    qtest_writel(q, ECAP(1) + TSCNT, 0xffffff00);
    qtest_clock_step(q, 0x100 * TICK + 4);
    g_assert_cmphex(qtest_readw(q, ECAP(1) + ECINT_EN_FLG + 2) & F_CNTOVF,
                    ==, F_CNTOVF);
    qtest_quit(q);
}

static void test_ecap_apwm_duty(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/ecap2", "apwm");
    qtest_writel(q, ECAP(2) + ECCTL, EC_RESET | CAP_APWM);
    qtest_writel(q, ECAP(2) + CAP(1), 99);      /* PRD */
    qtest_writel(q, ECAP(2) + CAP(2), 0);       /* CMP 0: 0 % */
    qtest_writel(q, ECAP(2) + ECCTL, EC_RESET | CAP_APWM | TSCNTSTP);
    for (int i = 0; i < 12; i++) {
        qtest_clock_step(q, 17 * TICK + 4);
        g_assert_false(qtest_get_irq(q, 0));
    }
    qtest_writel(q, ECAP(2) + CAP(2), 100);     /* PRD + 1: 100 % */
    for (int i = 0; i < 12; i++) {
        qtest_clock_step(q, 17 * TICK + 4);
        g_assert_true(qtest_get_irq(q, 0));
    }
    /* CMP = PRD: low only while TSCNT = PRD */
    qtest_writel(q, ECAP(2) + CAP(2), 99);
    qtest_writel(q, ECAP(2) + ECCTL, EC_RESET | CAP_APWM);
    qtest_writel(q, ECAP(2) + TSCNT, 0);
    qtest_writel(q, ECAP(2) + ECCTL, EC_RESET | CAP_APWM | TSCNTSTP);
    qtest_clock_step(q, 98 * TICK + 4);
    g_assert_true(qtest_get_irq(q, 0));
    qtest_clock_step(q, TICK);          /* TSCNT 99 */
    g_assert_false(qtest_get_irq(q, 0));
    qtest_clock_step(q, TICK);          /* 0 */
    g_assert_true(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/*
 * ECFRC sets each of the seven flags (reads 0); a flag
 * not enabled in ECEINT gives no interrupt; an enabled one sets INT and
 * pulses once; ECCLR clears flags and INT.
 */
static void test_ecap_int_force(void)
{
    QTestState *q = start();

    unpend(q, 325);
    qtest_writel(q, ECAP(0) + ECINT_CLR_FRC, 0xfe << 16);
    g_assert_cmphex(qtest_readl(q, ECAP(0) + ECINT_EN_FLG), ==, 0xfe << 16);
    g_assert_cmphex(qtest_readl(q, ECAP(0) + ECINT_CLR_FRC), ==, 0);
    g_assert_false(pending(q, 325));
    qtest_writel(q, ECAP(0) + ECINT_EN_FLG, F_CMPEQ);
    g_assert_true(pending(q, 325));
    g_assert_cmphex(qtest_readl(q, ECAP(0) + ECINT_EN_FLG), ==,
                    (0xffu << 16) | F_CMPEQ);
    unpend(q, 325);
    qtest_writel(q, ECAP(0) + ECINT_CLR_FRC, F_CMPEQ | F_INT);
    g_assert_cmphex(qtest_readl(q, ECAP(0) + ECINT_EN_FLG), ==,
                    (0x7eu << 16) | F_CMPEQ);
    g_assert_false(pending(q, 325));    /* the others not enabled */
    qtest_writel(q, ECAP(0) + ECINT_CLR_FRC, 0xff);
    g_assert_cmphex(qtest_readl(q, ECAP(0) + ECINT_EN_FLG), ==, F_CMPEQ);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("j784s4-epwm-behav/regs", test_epwm_regs);
    qtest_add_func("j784s4-epwm-behav/instances", test_epwm_instances);
    qtest_add_func("j784s4-epwm-behav/mode-change", test_epwm_mode_change);
    qtest_add_func("j784s4-epwm-behav/tbclk-align", test_epwm_tbclk_align);
    qtest_add_func("j784s4-epwm-behav/sync-modes", test_epwm_sync_modes);
    qtest_add_func("j784s4-epwm-behav/sync-chain", test_epwm_sync_chain);
    qtest_add_func("j784s4-epwm-behav/cmp-events", test_epwm_cmp_events);
    qtest_add_func("j784s4-epwm-behav/cmp-once", test_epwm_cmp_once);
    qtest_add_func("j784s4-epwm-behav/cmp-load-modes",
                   test_epwm_cmp_load_modes);
    qtest_add_func("j784s4-epwm-behav/aq-actions", test_epwm_aq_actions);
    qtest_add_func("j784s4-epwm-behav/aq-priority", test_epwm_aq_priority);
    qtest_add_func("j784s4-epwm-behav/aq-cmp-above", test_epwm_aq_cmp_above);
    qtest_add_func("j784s4-epwm-behav/aq-duty-limits",
                   test_epwm_aq_duty_limits);
    qtest_add_func("j784s4-epwm-behav/aq-examples", test_epwm_aq_examples);
    qtest_add_func("j784s4-epwm-behav/sync-skip", test_epwm_sync_skip);
    qtest_add_func("j784s4-epwm-behav/csf-reload", test_epwm_csf_reload);
    qtest_add_func("j784s4-epwm-behav/db-modes", test_epwm_db_modes);
    qtest_add_func("j784s4-epwm-behav/chopper-bypass",
                   test_epwm_chopper_bypass);
    qtest_add_func("j784s4-epwm-behav/tz-shared", test_epwm_tz_shared);
    qtest_add_func("j784s4-epwm-behav/tz-int", test_epwm_tz_int);
    qtest_add_func("j784s4-epwm-behav/eallow", test_epwm_eallow);
    qtest_add_func("j784s4-epwm-behav/et-prescale", test_epwm_et_prescale);
    qtest_add_func("j784s4-epwm-behav/init-order", test_epwm_init_order);
    qtest_add_func("j784s4-ecap-behav/instances", test_ecap_instances);
    qtest_add_func("j784s4-ecap-behav/tscnt", test_ecap_tscnt);
    qtest_add_func("j784s4-ecap-behav/sync", test_ecap_sync);
    qtest_add_func("j784s4-ecap-behav/polarity-mod4",
                   test_ecap_polarity_mod4);
    qtest_add_func("j784s4-ecap-behav/prescale-range",
                   test_ecap_prescale_range);
    qtest_add_func("j784s4-ecap-behav/apwm-modes", test_ecap_apwm_modes);
    qtest_add_func("j784s4-ecap-behav/apwm-duty", test_ecap_apwm_duty);
    qtest_add_func("j784s4-ecap-behav/int-force", test_ecap_int_force);
    return g_test_run();
}
