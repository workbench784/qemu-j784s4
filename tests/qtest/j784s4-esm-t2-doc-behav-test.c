/*
 * QTest: J784S4 ESM behaviours of TRM 12.10.2
 * (TRM 12.10.2).
 *
 * Expectations from TI's documents only: TRM SPRUJ52E 12.10.2.3 (error
 * classification per input), 12.10.2.3.1.1 (configuration error service),
 * 12.10.2.3.1.2 / 12.10.2.3.1.3 (low and high priority interrupt: the
 * conditions, the service steps through ESM_LOW_PRI / ESM_HI_PRI or
 * ESM_LOW / ESM_HI and ESM_STS_j), 12.10.2.3.1.2.1 to 12.10.2.3.1.3.2 (the
 * four clearing procedures), 12.10.2.3.2 (event inputs in groups of 32,
 * pulse edge detection), 12.10.2.3.3 (the error pin: the three conditions
 * of its release, the minimum time, ESM_WAIT), 12.10.2.3.6 (KEY and
 * ESM_PIN_CNTR_PRE checked by software), register workbook sheets 115-117
 * (ESM0, MCU_ESM0, WKUP_ESM0) and the appendix interrupt sheet 2 (ESM0's
 * outputs: GIC SPI_IN_32 configuration error, 33 high, 34 low).
 *
 * ESM0's clock (ESM_FICLK) is MAIN_SYSCLK0 / 4 = 125 MHz (TRM 5.4.3):
 * ESM_PIN_CNTR_PRE 125000 is 1 ms.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE         "-machine j784s4-evm,ctrlmmr-lock=off"

#define ESM0            0x00700000ULL
#define MCU_ESM0        0x40800000ULL
#define WKUP_ESM0       0x42080000ULL
#define INFO            0x04
#define EN              0x08
#define ERR_RAW         0x10
#define ERR_STS         0x14
#define ERR_EN_SET      0x18
#define ERR_EN_CLR      0x1c
#define LOW_PRI         0x20
#define HI_PRI          0x24
#define LOW             0x28
#define HI              0x2c
#define EOI             0x30
#define PIN_CTRL        0x40
#define PIN_STS         0x44
#define PIN_CNTR        0x48
#define PIN_CNTR_PRE    0x4c
#define GRP(g, r)       (0x400 + (g) * 0x20 + (r))
#define RAW             0x00
#define STS             0x04
#define IEN_SET         0x08
#define IEN_CLR         0x0c
#define PRIO            0x10
#define PEN_SET         0x14
#define PEN_CLR         0x18
#define KEY_CLEAR       0x5
#define KEY_FORCE       0xa

#define GIC_PATH        "/machine/soc/gic"
#define IRQ_CFG         0           /* SPI_IN_32 */
#define IRQ_HI          1           /* SPI_IN_33 */
#define IRQ_LOW         2           /* SPI_IN_34 */

#define US              1000
#define MS              (1000 * US)
#define CNT_1MS         125000      /* ESM0 at 125 MHz */

/* ESM0 inputs used here: level group 0 and 1, pulse group 20 */
#define L5      5
#define L6      6
#define L7      7
#define L40     40
#define L41     41
#define P660    660
#define P661    661

#define EBIT(n)  (1u << ((n) % 32))
#define EG(n)    ((n) / 32)

static uint32_t rd(QTestState *qts, uint64_t a)
{
    return qtest_readl(qts, a);
}

static void wr(QTestState *qts, uint64_t a, uint32_t v)
{
    qtest_writel(qts, a, v);
}

static void line(QTestState *qts, unsigned n, int level)
{
    qtest_set_irq_in(qts, "/machine/soc/esm0", NULL, n, level);
}

static void pulse(QTestState *qts, unsigned n)
{
    line(qts, n, 1);
    line(qts, n, 0);
}

static bool raw(QTestState *qts, unsigned n)
{
    return rd(qts, ESM0 + GRP(EG(n), RAW)) & EBIT(n);
}

static void w1c(QTestState *qts, unsigned n)
{
    wr(qts, ESM0 + GRP(EG(n), STS), EBIT(n));
}

static void ien(QTestState *qts, unsigned n)
{
    wr(qts, ESM0 + GRP(EG(n), IEN_SET), EBIT(n));
}

static void pen(QTestState *qts, unsigned n)
{
    wr(qts, ESM0 + GRP(EG(n), PEN_SET), EBIT(n));
}

static void hi_prio(QTestState *qts, unsigned n)
{
    uint64_t a = ESM0 + GRP(EG(n), PRIO);

    wr(qts, a, rd(qts, a) | EBIT(n));
}

static bool pin_active(QTestState *qts)
{
    return !(rd(qts, ESM0 + PIN_STS) & 1);
}

static bool irq(QTestState *qts, int n)
{
    return qtest_get_irq(qts, n);
}

static QTestState *start(void)
{
    static const unsigned ev[] = { L5, L6, L7, L40, L41, P660, P661 };
    QTestState *qts = qtest_init(MACHINE);

    qtest_irq_intercept_in(qts, GIC_PATH);
    for (int i = 0; i < ARRAY_SIZE(ev); i++) {
        g_assert_false(raw(qts, ev[i]));        /* nothing drives them */
    }
    wr(qts, ESM0 + EN, 0xf);
    return qts;
}

/*
 * 12.10.2.3: the response is chosen per error input. Three events
 * of one group: interrupt low, interrupt high, error pin only.
 */
static void test_per_input(void)
{
    QTestState *qts = start();

    ien(qts, L5);
    ien(qts, L6);
    hi_prio(qts, L6);
    pen(qts, L7);

    line(qts, L5, 1);
    g_assert_true(irq(qts, IRQ_LOW));
    g_assert_false(irq(qts, IRQ_HI));
    g_assert_false(pin_active(qts));
    line(qts, L5, 0);
    w1c(qts, L5);
    g_assert_false(irq(qts, IRQ_LOW));

    line(qts, L6, 1);
    g_assert_true(irq(qts, IRQ_HI));
    g_assert_false(irq(qts, IRQ_LOW));
    g_assert_false(pin_active(qts));
    line(qts, L6, 0);
    w1c(qts, L6);
    g_assert_false(irq(qts, IRQ_HI));

    line(qts, L7, 1);
    g_assert_true(pin_active(qts));
    g_assert_false(irq(qts, IRQ_HI));
    g_assert_false(irq(qts, IRQ_LOW));
    g_assert_cmphex(rd(qts, ESM0 + LOW_PRI), ==, 0xffffffff);
    g_assert_cmphex(rd(qts, ESM0 + HI_PRI), ==, 0xffffffff);
    qtest_quit(qts);
}

/*
 * 12.10.2.3.1.2, 12.10.2.3.1.3: an interrupt of a priority
 * needs all three: the interrupt enable, the mapping to that priority
 * and the raw status. Event 5, its raw status forced (RAW_j W1TS).
 */
static void test_irq_conditions(void)
{
    QTestState *qts = start();

    /* raw, mapped low (default), not enabled: nothing */
    wr(qts, ESM0 + GRP(0, RAW), EBIT(L5));
    g_assert_false(irq(qts, IRQ_LOW));
    g_assert_false(irq(qts, IRQ_HI));
    /* enabled and raw: low */
    ien(qts, L5);
    g_assert_true(irq(qts, IRQ_LOW));
    g_assert_false(irq(qts, IRQ_HI));
    /* mapped high: the low one goes, the high one comes */
    hi_prio(qts, L5);
    g_assert_false(irq(qts, IRQ_LOW));
    g_assert_true(irq(qts, IRQ_HI));
    /* enable taken away: neither */
    wr(qts, ESM0 + GRP(0, IEN_CLR), EBIT(L5));
    g_assert_false(irq(qts, IRQ_HI));
    g_assert_false(irq(qts, IRQ_LOW));
    /* enabled and mapped high, raw cleared: neither */
    ien(qts, L5);
    g_assert_true(irq(qts, IRQ_HI));
    w1c(qts, L5);
    g_assert_false(raw(qts, L5));
    g_assert_false(irq(qts, IRQ_HI));
    /* enabled, mapped low again, no raw: nothing until the raw is set */
    wr(qts, ESM0 + GRP(0, PRIO), 0);
    g_assert_false(irq(qts, IRQ_LOW));
    wr(qts, ESM0 + GRP(0, RAW), EBIT(L5));
    g_assert_true(irq(qts, IRQ_LOW));
    qtest_quit(qts);
}

/*
 * 12.10.2.3.1.2 / .1.3 step 1a: LOW_PRI (HI_PRI) reads
 * FFFF_FFFFh exactly when its interrupt is not asserted.
 */
static void test_pri_none(void)
{
    QTestState *qts = start();

    g_assert_cmphex(rd(qts, ESM0 + LOW_PRI), ==, 0xffffffff);
    g_assert_cmphex(rd(qts, ESM0 + HI_PRI), ==, 0xffffffff);
    /* raw, not enabled */
    line(qts, L5, 1);
    g_assert_cmphex(rd(qts, ESM0 + LOW_PRI), ==, 0xffffffff);
    g_assert_false(irq(qts, IRQ_LOW));
    /* enabled, high: HI_PRI names it, LOW_PRI still none */
    hi_prio(qts, L5);
    ien(qts, L5);
    g_assert_true(irq(qts, IRQ_HI));
    g_assert_cmphex(rd(qts, ESM0 + HI_PRI), ==, 0xffff0000 | L5);
    g_assert_cmphex(rd(qts, ESM0 + LOW_PRI), ==, 0xffffffff);
    g_assert_false(irq(qts, IRQ_LOW));
    /* low: the other way round */
    wr(qts, ESM0 + GRP(0, PRIO), 0);
    g_assert_true(irq(qts, IRQ_LOW));
    g_assert_cmphex(rd(qts, ESM0 + LOW_PRI), ==, 0xffff0000 | L5);
    g_assert_cmphex(rd(qts, ESM0 + HI_PRI), ==, 0xffffffff);
    g_assert_false(irq(qts, IRQ_HI));
    /* serviced: none again, the line is low */
    line(qts, L5, 0);
    w1c(qts, L5);
    g_assert_cmphex(rd(qts, ESM0 + LOW_PRI), ==, 0xffffffff);
    g_assert_false(irq(qts, IRQ_LOW));
    qtest_quit(qts);
}

/*
 * 12.10.2.3.1.2 / .1.3 step 1b option i: a level and a
 * pulse event outstanding at once: both fields are valid in one read.
 */
static void test_pri_both_fields(void)
{
    QTestState *qts = start();

    ien(qts, L5);
    ien(qts, P660);
    line(qts, L5, 1);
    pulse(qts, P660);
    g_assert_cmphex(rd(qts, ESM0 + LOW_PRI), ==, (P660 << 16) | L5);
    g_assert_cmphex(rd(qts, ESM0 + HI_PRI), ==, 0xffffffff);
    hi_prio(qts, L5);
    hi_prio(qts, P660);
    g_assert_cmphex(rd(qts, ESM0 + HI_PRI), ==, (P660 << 16) | L5);
    g_assert_cmphex(rd(qts, ESM0 + LOW_PRI), ==, 0xffffffff);
    /* the pulse serviced: PLS none, LVL still the level event */
    w1c(qts, P660);
    g_assert_cmphex(rd(qts, ESM0 + HI_PRI), ==, 0xffff0000 | L5);
    line(qts, L5, 0);
    w1c(qts, L5);
    g_assert_cmphex(rd(qts, ESM0 + HI_PRI), ==, 0xffffffff);
    qtest_quit(qts);
}

/*
 * 12.10.2.3.1.2 / .1.3 step 1b option ii: ESM_LOW / ESM_HI
 * name the groups, the group's ESM_STS_j the events (of both
 * priorities: INT_PRIO_j tells them apart).
 */
static void test_group_walk(void)
{
    QTestState *qts = start();

    ien(qts, L5);
    ien(qts, L40);
    ien(qts, L41);
    hi_prio(qts, L41);
    line(qts, L5, 1);
    line(qts, L40, 1);
    line(qts, L41, 1);
    g_assert_cmphex(rd(qts, ESM0 + LOW) & 3, ==, 3);
    g_assert_cmphex(rd(qts, ESM0 + HI) & 3, ==, 2);
    g_assert_cmphex(rd(qts, ESM0 + GRP(1, STS)) & (EBIT(L40) | EBIT(L41)), ==,
                    EBIT(L40) | EBIT(L41));
    g_assert_cmphex(rd(qts, ESM0 + GRP(1, PRIO)) & (EBIT(L40) | EBIT(L41)), ==,
                    EBIT(L41));
    /* group 1's low event serviced: group 1 leaves ESM_LOW, stays in HI */
    line(qts, L40, 0);
    w1c(qts, L40);
    g_assert_cmphex(rd(qts, ESM0 + LOW) & 3, ==, 1);
    g_assert_cmphex(rd(qts, ESM0 + HI) & 3, ==, 2);
    g_assert_cmphex(rd(qts, ESM0 + GRP(1, STS)) & (EBIT(L40) | EBIT(L41)), ==,
                    EBIT(L41));
    qtest_quit(qts);
}

/*
 * 12.10.2.3.1.1 steps 1-2: ESM_ERR_STS names every enabled
 * group with a configuration error (a group not enabled is left out);
 * rewriting a group's five configuration registers with the saved
 * values restores them and leaves its pending raw status as it was.
 */
static void test_cfg_service(void)
{
    QTestState *qts = start();
    uint32_t ien0 = EBIT(L5) | EBIT(L6), prio0 = EBIT(L6), pen0 = EBIT(L7);

    wr(qts, ESM0 + GRP(0, IEN_SET), ien0);
    wr(qts, ESM0 + GRP(0, PRIO), prio0);
    wr(qts, ESM0 + GRP(0, PEN_SET), pen0);
    line(qts, L5, 1);

    wr(qts, ESM0 + ERR_EN_SET, 0x3);
    wr(qts, ESM0 + ERR_RAW, 0x7);
    g_assert_cmphex(rd(qts, ESM0 + ERR_RAW), ==, 0x7);
    g_assert_cmphex(rd(qts, ESM0 + ERR_STS), ==, 0x3);
    g_assert_true(irq(qts, IRQ_CFG));

    /* step 2: write the correct values (the "lost" ones first) */
    wr(qts, ESM0 + GRP(0, IEN_CLR), 0xffffffff);
    wr(qts, ESM0 + GRP(0, PEN_CLR), 0xffffffff);
    wr(qts, ESM0 + GRP(0, PRIO), 0);
    wr(qts, ESM0 + GRP(0, IEN_SET), ien0);
    wr(qts, ESM0 + GRP(0, IEN_CLR), ~ien0);
    wr(qts, ESM0 + GRP(0, PRIO), prio0);
    wr(qts, ESM0 + GRP(0, PEN_SET), pen0);
    wr(qts, ESM0 + GRP(0, PEN_CLR), ~pen0);
    g_assert_cmphex(rd(qts, ESM0 + GRP(0, IEN_SET)), ==, ien0);
    g_assert_cmphex(rd(qts, ESM0 + GRP(0, IEN_CLR)), ==, ien0);
    g_assert_cmphex(rd(qts, ESM0 + GRP(0, PRIO)), ==, prio0);
    g_assert_cmphex(rd(qts, ESM0 + GRP(0, PEN_SET)), ==, pen0);
    g_assert_cmphex(rd(qts, ESM0 + GRP(0, PEN_CLR)), ==, pen0);
    g_assert_true(raw(qts, L5));
    g_assert_true(irq(qts, IRQ_LOW));
    g_assert_true(irq(qts, IRQ_CFG));       /* until ESM_ERR_STS W1C */
    wr(qts, ESM0 + ERR_STS, 0x3);
    g_assert_false(irq(qts, IRQ_CFG));
    g_assert_cmphex(rd(qts, ESM0 + ERR_RAW), ==, 0x4);  /* not enabled */
    qtest_quit(qts);
}

/*
 * 12.10.2.3.1.2.1, .1.2.2, .1.3.1, .1.3.2 EOI
 * steps: with a further event of the same kind and priority still
 * pending, the level interrupt stays after the first is cleared and an
 * EOI leaves it; once none is left it is low and an EOI does not raise
 * it.
 */
static void eoi_case(QTestState *qts, unsigned a, unsigned b, bool hi,
                     bool is_pulse)
{
    int out = hi ? IRQ_HI : IRQ_LOW;

    ien(qts, a);
    ien(qts, b);
    if (hi) {
        hi_prio(qts, a);
        hi_prio(qts, b);
    }
    if (is_pulse) {
        pulse(qts, a);
        pulse(qts, b);
    } else {
        line(qts, a, 1);
        line(qts, b, 1);
        line(qts, a, 0);
    }
    w1c(qts, a);
    g_assert_false(raw(qts, a));
    g_assert_true(irq(qts, out));
    for (uint32_t k = 0; k < 3; k++) {
        wr(qts, ESM0 + EOI, k);
        g_assert_true(irq(qts, out));
    }
    if (!is_pulse) {
        line(qts, b, 0);
    }
    w1c(qts, b);
    g_assert_false(irq(qts, out));
    for (uint32_t k = 0; k < 3; k++) {
        wr(qts, ESM0 + EOI, k);
        g_assert_false(irq(qts, out));
    }
}

static void test_eoi_more(void)
{
    QTestState *qts = start();

    eoi_case(qts, L5, L6, false, false);
    eoi_case(qts, P660, P661, false, true);
    qtest_quit(qts);
    qts = start();
    eoi_case(qts, L5, L6, true, false);
    eoi_case(qts, P660, P661, true, true);
    qtest_quit(qts);
}

/*
 * 12.10.2.3.1.2.2 / .1.3.2 step 3: a pulse event's raw
 * status is latched: the source's line going low does not clear it,
 * only the W1C to ESM_STS_j does; a new pulse after that is a new event.
 */
static void test_pulse_latched(void)
{
    QTestState *qts = start();

    ien(qts, P660);
    ien(qts, P661);
    hi_prio(qts, P661);
    line(qts, P660, 1);
    line(qts, P661, 1);
    line(qts, P660, 0);
    line(qts, P661, 0);
    qtest_clock_step(qts, 100 * US);
    g_assert_true(raw(qts, P660));
    g_assert_true(raw(qts, P661));
    g_assert_true(irq(qts, IRQ_LOW));
    g_assert_true(irq(qts, IRQ_HI));
    w1c(qts, P660);
    w1c(qts, P661);
    g_assert_false(irq(qts, IRQ_LOW));
    g_assert_false(irq(qts, IRQ_HI));
    pulse(qts, P660);
    pulse(qts, P661);
    g_assert_true(irq(qts, IRQ_LOW));
    g_assert_true(irq(qts, IRQ_HI));
    qtest_quit(qts);
}

/*
 * T21 / T24 / T28 / T31b (the step 4 CLEAR of the four procedures): an
 * event with interrupt and pin influence: source cleared and status
 * cleared, the pin stays until the CLEAR, which releases it.
 */
static void pin_flow(QTestState *qts, unsigned n, bool hi, bool is_pulse)
{
    int out = hi ? IRQ_HI : IRQ_LOW;

    ien(qts, n);
    pen(qts, n);
    if (hi) {
        hi_prio(qts, n);
    }
    line(qts, n, 1);
    if (is_pulse) {
        line(qts, n, 0);
    }
    g_assert_true(irq(qts, out));
    g_assert_true(pin_active(qts));
    qtest_clock_step(qts, 10 * US);         /* past the 1 us interval */
    if (!is_pulse) {
        line(qts, n, 0);                    /* step 1: at the source */
    }
    w1c(qts, n);                            /* step 2 */
    g_assert_false(irq(qts, out));
    g_assert_true(pin_active(qts));
    wr(qts, ESM0 + EOI, hi ? 1 : 2);        /* step 3 */
    g_assert_true(pin_active(qts));
    wr(qts, ESM0 + PIN_CTRL, KEY_CLEAR);    /* step 4 */
    g_assert_false(pin_active(qts));
    wr(qts, ESM0 + GRP(EG(n), PEN_CLR), EBIT(n));
}

static void test_pin_flows(void)
{
    QTestState *qts = start();

    wr(qts, ESM0 + PIN_CNTR_PRE, 125);      /* 1 us */
    pin_flow(qts, L5, false, false);
    pin_flow(qts, P660, false, true);
    pin_flow(qts, L6, true, false);
    pin_flow(qts, P661, true, true);
    qtest_quit(qts);
}

/*
 * T25 / T39 (step 4 optional; 12.10.2.3.3 the two kinds of clear): a
 * CLEAR with only events that have no pin influence pending leaves the
 * pin high and their status and interrupts as they are; the W1C of a
 * pin event alone does not release the pin, the CLEAR alone does not
 * clear its status.
 */
static void test_clear_kinds(void)
{
    QTestState *qts = start();

    ien(qts, P660);
    ien(qts, L5);
    pulse(qts, P660);
    line(qts, L5, 1);
    wr(qts, ESM0 + PIN_CTRL, KEY_CLEAR);
    g_assert_false(pin_active(qts));
    g_assert_true(raw(qts, P660));
    g_assert_true(raw(qts, L5));
    g_assert_true(irq(qts, IRQ_LOW));
    w1c(qts, P660);
    line(qts, L5, 0);
    w1c(qts, L5);

    pen(qts, L7);
    line(qts, L7, 1);
    line(qts, L7, 0);
    g_assert_true(pin_active(qts));
    wr(qts, ESM0 + PIN_CTRL, KEY_CLEAR);    /* CLEAR, status still set */
    g_assert_true(raw(qts, L7));
    g_assert_true(pin_active(qts));
    w1c(qts, L7);                           /* status, no CLEAR */
    g_assert_false(raw(qts, L7));
    g_assert_true(pin_active(qts));
    wr(qts, ESM0 + PIN_CTRL, KEY_CLEAR);
    g_assert_false(pin_active(qts));
    qtest_quit(qts);
}

/*
 * 12.10.2.3.2: error event inputs come in groups of 32: ESM_INFO
 * GROUPS gives ESM0 22 (704 inputs), MCU_ESM0 and WKUP_ESM0 4 (128); the
 * last group is there, a group past it is not (reads 0, a write sets
 * nothing).
 */
static void test_groups(void)
{
    static const struct {
        uint64_t b;
        unsigned groups;
    } e[] = { { ESM0, 22 }, { MCU_ESM0, 4 }, { WKUP_ESM0, 4 } };
    QTestState *qts = start();

    for (int i = 0; i < ARRAY_SIZE(e); i++) {
        uint64_t b = e[i].b;
        unsigned last = e[i].groups - 1;

        g_assert_cmpuint(rd(qts, b + INFO) & 0xff, ==, e[i].groups);
        wr(qts, b + GRP(last, IEN_SET), 0x80000000);
        g_assert_cmphex(rd(qts, b + GRP(last, IEN_SET)), ==, 0x80000000);
        wr(qts, b + GRP(last, IEN_CLR), 0x80000000);
        wr(qts, b + GRP(last + 1, IEN_SET), 0xffffffff);
        g_assert_cmphex(rd(qts, b + GRP(last + 1, IEN_SET)), ==, 0);
        wr(qts, b + GRP(last + 1, RAW), 0xffffffff);
        g_assert_cmphex(rd(qts, b + GRP(last + 1, RAW)), ==, 0);
        g_assert_cmphex(rd(qts, b + LOW), ==, 0);
    }
    qtest_quit(qts);
}

/*
 * 12.10.2.3.2: more pulses on a pulse event before software
 * reacts add nothing: one raw bit, one W1C clears it.
 */
static void test_pulse_absorbed(void)
{
    QTestState *qts = start();

    ien(qts, P660);
    for (int k = 0; k < 3; k++) {
        pulse(qts, P660);
        qtest_clock_step(qts, 1 * US);
    }
    g_assert_cmphex(rd(qts, ESM0 + GRP(EG(P660), RAW)) &
                    (EBIT(P660) | EBIT(P661)), ==, EBIT(P660));
    g_assert_cmphex(rd(qts, ESM0 + LOW_PRI), ==, (P660 << 16) | 0xffff);
    w1c(qts, P660);
    g_assert_false(raw(qts, P660));
    g_assert_false(irq(qts, IRQ_LOW));
    qtest_quit(qts);
}

/*
 * 12.10.2.3.3 the three conditions: the pin is released only
 * once the interval is over, the event cleared and a CLEAR written;
 * any two of them leave it asserted.
 */
static void test_three_conditions(void)
{
    QTestState *qts = start();

    wr(qts, ESM0 + PIN_CNTR_PRE, CNT_1MS);
    pen(qts, L5);
    /* (a) cleared + CLEAR, interval running */
    line(qts, L5, 1);
    line(qts, L5, 0);
    w1c(qts, L5);
    wr(qts, ESM0 + PIN_CTRL, KEY_CLEAR);
    qtest_clock_step(qts, 500 * US);
    g_assert_true(pin_active(qts));
    qtest_clock_step(qts, 600 * US);
    g_assert_false(pin_active(qts));
    /* (b) interval over + CLEAR, event not cleared */
    line(qts, L5, 1);
    line(qts, L5, 0);
    qtest_clock_step(qts, 1100 * US);
    wr(qts, ESM0 + PIN_CTRL, KEY_CLEAR);
    g_assert_true(pin_active(qts));
    /* (c) interval over + event cleared, no CLEAR */
    w1c(qts, L5);
    qtest_clock_step(qts, 1100 * US);
    g_assert_true(pin_active(qts));
    /* all three */
    wr(qts, ESM0 + PIN_CTRL, KEY_CLEAR);
    g_assert_false(pin_active(qts));
    qtest_quit(qts);
}

/*
 * 12.10.2.3.3: however many CLEARs come during the minimum time,
 * the pin stays asserted until its end.
 */
static void test_min_time_many_clears(void)
{
    QTestState *qts = start();

    wr(qts, ESM0 + PIN_CNTR_PRE, CNT_1MS);
    pen(qts, L5);
    pen(qts, L6);
    line(qts, L5, 1);
    line(qts, L5, 0);
    w1c(qts, L5);
    for (int k = 0; k < 4; k++) {
        wr(qts, ESM0 + PIN_CTRL, KEY_CLEAR);
        g_assert_true(pin_active(qts));
        qtest_clock_step(qts, 200 * US);
    }
    /* 0.8 ms: another event, cleared, more CLEARs */
    line(qts, L6, 1);
    line(qts, L6, 0);
    w1c(qts, L6);
    wr(qts, ESM0 + PIN_CTRL, KEY_CLEAR);
    qtest_clock_step(qts, 150 * US);
    wr(qts, ESM0 + PIN_CTRL, KEY_CLEAR);
    g_assert_true(pin_active(qts));         /* 0.95 ms */
    qtest_clock_step(qts, 60 * US);
    g_assert_false(pin_active(qts));        /* 1.01 ms */
    qtest_quit(qts);
}

/*
 * 12.10.2.3.3, Figure 12-576: back from ESM_WAIT to ESM_ERROR on a
 * new event, the minimum interval counter goes on (PIN_CNTR is not
 * reloaded from PIN_CNTR_PRE); the new event needs its own CLEAR.
 */
static void test_wait_no_reload(void)
{
    QTestState *qts = start();
    uint32_t c;

    wr(qts, ESM0 + PIN_CNTR_PRE, CNT_1MS);
    pen(qts, L5);
    line(qts, L5, 1);
    line(qts, L5, 0);
    w1c(qts, L5);
    qtest_clock_step(qts, 300 * US);
    wr(qts, ESM0 + PIN_CTRL, KEY_CLEAR);    /* ESM_WAIT */
    qtest_clock_step(qts, 200 * US);
    line(qts, L5, 1);                       /* 0.5 ms: ESM_ERROR again */
    line(qts, L5, 0);
    c = rd(qts, ESM0 + PIN_CNTR);
    g_assert_cmpuint(c, >=, CNT_1MS / 2 - 2);
    g_assert_cmpuint(c, <=, CNT_1MS / 2 + 2);
    w1c(qts, L5);
    qtest_clock_step(qts, 600 * US);        /* 1.1 ms: interval over */
    g_assert_true(pin_active(qts));         /* no CLEAR for the new one */
    wr(qts, ESM0 + PIN_CTRL, KEY_CLEAR);
    g_assert_false(pin_active(qts));
    qtest_quit(qts);
}

/*
 * 12.10.2.3.6: the KEY that software checks periodically
 * reads 0 in normal operation (after reset, after a CLEAR, after force
 * error mode is left); PIN_CNTR_PRE keeps the programmed value through
 * an error, its interval and the CLEAR.
 */
static void test_periodic_checks(void)
{
    QTestState *qts = start();

    g_assert_cmphex(rd(qts, ESM0 + PIN_CTRL) & 0xf, ==, 0);
    g_assert_cmphex(rd(qts, ESM0 + PIN_CNTR_PRE), ==, 0);
    wr(qts, ESM0 + PIN_CNTR_PRE, 0x1e848);  /* 1 ms */
    wr(qts, ESM0 + PIN_CTRL, KEY_FORCE);
    g_assert_cmphex(rd(qts, ESM0 + PIN_CTRL) & 0xf, ==, KEY_FORCE);
    g_assert_true(pin_active(qts));
    wr(qts, ESM0 + PIN_CTRL, 0);
    g_assert_cmphex(rd(qts, ESM0 + PIN_CTRL) & 0xf, ==, 0);
    g_assert_false(pin_active(qts));

    pen(qts, L5);
    line(qts, L5, 1);
    line(qts, L5, 0);
    g_assert_cmphex(rd(qts, ESM0 + PIN_CNTR_PRE), ==, 0x1e848);
    qtest_clock_step(qts, 500 * US);
    g_assert_cmphex(rd(qts, ESM0 + PIN_CNTR_PRE), ==, 0x1e848);
    w1c(qts, L5);
    qtest_clock_step(qts, 600 * US);
    wr(qts, ESM0 + PIN_CTRL, KEY_CLEAR);
    g_assert_false(pin_active(qts));
    g_assert_cmphex(rd(qts, ESM0 + PIN_CTRL) & 0xf, ==, 0);
    g_assert_cmphex(rd(qts, ESM0 + PIN_CNTR_PRE), ==, 0x1e848);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-esm-t2/per-input", test_per_input);
    qtest_add_func("/j784s4-esm-t2/irq-conditions", test_irq_conditions);
    qtest_add_func("/j784s4-esm-t2/pri-none", test_pri_none);
    qtest_add_func("/j784s4-esm-t2/pri-both-fields", test_pri_both_fields);
    qtest_add_func("/j784s4-esm-t2/group-walk", test_group_walk);
    qtest_add_func("/j784s4-esm-t2/cfg-service", test_cfg_service);
    qtest_add_func("/j784s4-esm-t2/eoi-more", test_eoi_more);
    qtest_add_func("/j784s4-esm-t2/pulse-latched", test_pulse_latched);
    qtest_add_func("/j784s4-esm-t2/pin-flows", test_pin_flows);
    qtest_add_func("/j784s4-esm-t2/clear-kinds", test_clear_kinds);
    qtest_add_func("/j784s4-esm-t2/groups", test_groups);
    qtest_add_func("/j784s4-esm-t2/pulse-absorbed", test_pulse_absorbed);
    qtest_add_func("/j784s4-esm-t2/three-conditions", test_three_conditions);
    qtest_add_func("/j784s4-esm-t2/min-time-many-clears",
                   test_min_time_many_clears);
    qtest_add_func("/j784s4-esm-t2/wait-no-reload", test_wait_no_reload);
    qtest_add_func("/j784s4-esm-t2/periodic-checks", test_periodic_checks);
    return g_test_run();
}
