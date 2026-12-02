/*
 * QTest: J784S4 ESM behaviours of TRM 12.10.2 that had no row of their
 * own (TRM 12.10.2).
 *
 * Expectations from TI's documents only: TRM SPRUJ52E 12.10.2.3.1.3.1 and
 * 12.10.2.3.1.3.2 step 4 (the CLEAR is optional for an event that has no
 * pin influence and may be written anyway), 12.10.2.3.3 (a Global Soft
 * Reset immediately takes the error pin to ESM_IDLE), register workbook
 * sheets 115-117 (ESM_SFT_RST KEY Fh, ESM_PIN_STS VAL, ESM_PIN_CNTR) and
 * the appendix interrupt sheet 2 (ESM0's high priority output: GIC
 * SPI_IN_33).
 *
 * ESM0's clock is MAIN_SYSCLK0 / 4 = 125 MHz (TRM 5.4.3): ESM_PIN_CNTR_PRE
 * 125000 is 1 ms.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE         "-machine j784s4-evm,ctrlmmr-lock=off"

#define ESM0            0x00700000ULL
#define EN              0x08
#define SFT_RST         0x0c
#define PIN_CTRL        0x40
#define PIN_STS         0x44
#define PIN_CNTR        0x48
#define PIN_CNTR_PRE    0x4c
#define GRP(g, r)       (0x400 + (g) * 0x20 + (r))
#define RAW             0x00
#define STS             0x04
#define IEN_SET         0x08
#define PRIO            0x10
#define PEN_SET         0x14
#define KEY_CLEAR       0x5
#define KEY_FORCE       0xa

#define GIC_PATH        "/machine/soc/gic"
#define IRQ_HI          1           /* SPI_IN_33 */

#define US              1000
#define CNT_1MS         125000      /* ESM0 at 125 MHz */

#define L5      5
#define L6      6
#define P660    660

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

static bool raw(QTestState *qts, unsigned n)
{
    return rd(qts, ESM0 + GRP(EG(n), RAW)) & EBIT(n);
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

static QTestState *start(void)
{
    QTestState *qts = qtest_init(MACHINE);

    qtest_irq_intercept_in(qts, GIC_PATH);
    g_assert_false(raw(qts, L5));
    g_assert_false(raw(qts, L6));
    g_assert_false(raw(qts, P660));
    wr(qts, ESM0 + EN, 0xf);
    return qts;
}

/*
 * 12.10.2.3.1.3.1 and 12.10.2.3.1.3.2 step 4: the CLEAR of
 * step 4 is optional for a high priority event without pin influence and
 * may be written anyway: with a high level event (input still high) and
 * a high pulse event pending, neither pin-enabled, a CLEAR leaves the pin
 * high, both raw bits set and the high interrupt asserted; after the
 * events are serviced a further CLEAR still leaves the pin high.
 */
static void test_hi_clear_optional(void)
{
    QTestState *qts = start();

    ien(qts, L5);
    ien(qts, P660);
    hi_prio(qts, L5);
    hi_prio(qts, P660);
    line(qts, L5, 1);
    line(qts, P660, 1);
    line(qts, P660, 0);
    g_assert_true(raw(qts, L5));
    g_assert_true(raw(qts, P660));
    g_assert_true(qtest_get_irq(qts, IRQ_HI));
    g_assert_false(pin_active(qts));

    wr(qts, ESM0 + PIN_CTRL, KEY_CLEAR);
    g_assert_false(pin_active(qts));
    g_assert_true(raw(qts, L5));
    g_assert_true(raw(qts, P660));
    g_assert_true(qtest_get_irq(qts, IRQ_HI));
    g_assert_cmphex(rd(qts, ESM0 + PIN_CTRL) & 0xf, ==, 0);

    /* the procedures' steps 1-2, then the optional CLEAR once more */
    line(qts, L5, 0);
    wr(qts, ESM0 + GRP(EG(L5), STS), EBIT(L5));
    wr(qts, ESM0 + GRP(EG(P660), STS), EBIT(P660));
    g_assert_false(qtest_get_irq(qts, IRQ_HI));
    wr(qts, ESM0 + PIN_CTRL, KEY_CLEAR);
    g_assert_false(pin_active(qts));
    g_assert_false(raw(qts, L5));
    g_assert_false(raw(qts, P660));
    g_assert_false(qtest_get_irq(qts, IRQ_HI));
    qtest_quit(qts);
}

/*
 * 12.10.2.3.3: a Global Soft Reset (ESM_SFT_RST KEY Fh) takes the
 * error pin at once to ESM_IDLE: a pin asserted by an event, inside its
 * 1 ms minimum time and with no CLEAR written, is released by the soft
 * reset and the interval counter stops (PIN_CNTR 0); a pin in force error
 * mode is released likewise.
 */
static void test_soft_reset_pin_idle(void)
{
    QTestState *qts = start();

    wr(qts, ESM0 + PIN_CNTR_PRE, CNT_1MS);
    pen(qts, L6);
    line(qts, L6, 1);
    line(qts, L6, 0);
    g_assert_true(pin_active(qts));
    qtest_clock_step(qts, 100 * US);
    g_assert_true(pin_active(qts));
    g_assert_cmpuint(rd(qts, ESM0 + PIN_CNTR), >, 0);
    wr(qts, ESM0 + SFT_RST, 0xf);
    g_assert_false(pin_active(qts));
    g_assert_cmpuint(rd(qts, ESM0 + PIN_CNTR), ==, 0);
    qtest_clock_step(qts, 2000 * US);
    g_assert_false(pin_active(qts));

    /* force error mode (from ESM_IDLE), then the soft reset */
    wr(qts, ESM0 + EN, 0xf);
    wr(qts, ESM0 + PIN_CTRL, KEY_FORCE);
    g_assert_true(pin_active(qts));
    wr(qts, ESM0 + SFT_RST, 0xf);
    g_assert_false(pin_active(qts));
    g_assert_cmphex(rd(qts, ESM0 + PIN_CTRL), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-esm-split/hi-clear-optional",
                   test_hi_clear_optional);
    qtest_add_func("/j784s4-esm-split/soft-reset-pin-idle",
                   test_soft_reset_pin_idle);
    return g_test_run();
}
