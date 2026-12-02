/*
 * QTests for the TI K3 DM timer, v2 layout (ti-k3-dmtimer-v2), on the
 * j784s4-evm machine
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * main_timer11 (an odd timer, clocked through CTRL_MMR's TIMER11_CLKSEL,
 * reset HFOSC0), main_timer10 and mcu_timer0 (HFOSC0 direct): all three
 * count at 19.2 MHz. One tick is 52.083 ns, so the steps are multiples of
 * 5 us (96 ticks) or 1 ms (19200 ticks; 2400 with PTV 2). Counts are
 * checked to +-1 tick (they were ptimer-based before; the model now
 * computes exact tick times, j784s4-dmtimer-func-test checks those). The
 * GIC's inputs are intercepted, so qtest_get_irq(n) is SPI n.
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS        "-machine j784s4-evm"

#define TIMER10             0x024a0000ULL
#define TIMER11             0x024b0000ULL
#define MCU_TIMER0          0x40400000ULL
#define TIMER11_SPI         235
#define MCU_TIMER0_SPI      816

#define TIDR                0x00
#define TIOCP_CFG           0x10
#define IRQSTATUS_RAW       0x24
#define IRQSTATUS           0x28
#define IRQSTATUS_SET       0x2c
#define IRQSTATUS_CLR       0x30
#define TCLR                0x38
#define TCRR                0x3c
#define TLDR                0x40
#define TTGR                0x44
#define TWPS                0x48
#define TMAR                0x4c
#define TSICR               0x54
#define TOWR                0x6c

#define IRQ_MAT             (1u << 0)
#define IRQ_OVF             (1u << 1)
#define TCLR_ST             (1u << 0)
#define TCLR_AR             (1u << 1)
#define TCLR_PRE            (1u << 5)
#define TCLR_CE             (1u << 6)
#define TCLR_PTV(n)         ((n) << 2)

#define US                  1000
#define MS                  (1000 * US)

/* 19.2 MHz: ticks in 5 us and in 1 ms. */
#define TICKS_5US           96
#define TICKS_MS            19200

/* A count read is exact to +-1 tick (ptimer rounding). */
#define assert_count(v, want) do {                                      \
        uint32_t v_ = (v), w_ = (want);                                 \
        g_assert_cmpuint(v_, >=, w_ - 1);                               \
        g_assert_cmpuint(v_, <=, w_ + 1);                               \
    } while (0)

static QTestState *start(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_irq_intercept_in(qts, "/machine/soc/gic");
    return qts;
}

static uint32_t rd(QTestState *qts, uint64_t base, uint32_t off)
{
    return qtest_readl(qts, base + off);
}

static void wr(QTestState *qts, uint64_t base, uint32_t off, uint32_t val)
{
    qtest_writel(qts, base + off, val);
}

static void test_reset_values(void)
{
    QTestState *qts = start();

    g_assert_cmphex(rd(qts, TIMER11, TIDR), ==, 0x50003900);
    g_assert_cmphex(rd(qts, MCU_TIMER0, TIDR), ==, 0x50003900);
    g_assert_cmphex(rd(qts, TIMER11, TIOCP_CFG), ==, 0x8);
    g_assert_cmphex(rd(qts, TIMER11, TCLR), ==, 0);
    g_assert_cmphex(rd(qts, TIMER11, TCRR), ==, 0);
    g_assert_cmphex(rd(qts, TIMER11, TWPS), ==, 0);
    g_assert_cmphex(rd(qts, TIMER11, TSICR), ==, 0);
    /* Stopped after reset: no counting. */
    qtest_clock_step(qts, MS);
    g_assert_cmphex(rd(qts, TIMER11, TCRR), ==, 0);
    /*
     * Posted mode: TSICR keeps POSTED; TWPS W_PEND_TLDR (bit 2) for the
     * write's synchronization, 3 functional clock cycles (TRM SPRUJ52E
     * 12.9.3.3.12.1.1), then 0.
     */
    wr(qts, TIMER11, TSICR, 0x4);
    wr(qts, TIMER11, TLDR, 0x1234);
    g_assert_cmphex(rd(qts, TIMER11, TSICR), ==, 0x4);
    g_assert_cmphex(rd(qts, TIMER11, TWPS), ==, 0x4);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(rd(qts, TIMER11, TWPS), ==, 0);
    /* Soft reset clears the functional registers. */
    wr(qts, TIMER11, TIOCP_CFG, 0x1);
    g_assert_cmphex(rd(qts, TIMER11, TIOCP_CFG), ==, 0x8);
    g_assert_cmphex(rd(qts, TIMER11, TLDR), ==, 0);
    g_assert_cmphex(rd(qts, TIMER11, TSICR), ==, 0);
    qtest_quit(qts);
}

static void test_count_and_stop(void)
{
    QTestState *qts = start();
    uint32_t t;

    wr(qts, TIMER11, TCRR, 0x1000);
    wr(qts, TIMER11, TCLR, TCLR_ST);
    qtest_clock_step(qts, MS);
    /* 19.2 MHz: 1 ms is 19200 ticks. */
    assert_count(rd(qts, TIMER11, TCRR), 0x1000 + TICKS_MS);
    wr(qts, TIMER11, TCLR, 0);
    t = rd(qts, TIMER11, TCRR);
    qtest_clock_step(qts, MS);
    g_assert_cmpuint(rd(qts, TIMER11, TCRR), ==, t);
    /* TTGR loads TLDR, running or not. */
    wr(qts, TIMER11, TLDR, 0x500);
    wr(qts, TIMER11, TTGR, 0);
    g_assert_cmphex(rd(qts, TIMER11, TCRR), ==, 0x500);

    /* main_timer10, HFOSC0 direct, counts at the same 19.2 MHz. */
    wr(qts, TIMER10, TCLR, TCLR_ST);
    qtest_clock_step(qts, MS);
    assert_count(rd(qts, TIMER10, TCRR), TICKS_MS);
    qtest_quit(qts);
}

static void test_prescaler(void)
{
    QTestState *qts = start();

    uint32_t t;

    /* PRE, PTV 2: 19.2 MHz / 2^3 = 2.4 MHz, 2400 ticks per ms. */
    wr(qts, TIMER11, TCLR, TCLR_ST | TCLR_PRE | TCLR_PTV(2));
    qtest_clock_step(qts, MS);
    t = rd(qts, TIMER11, TCRR);
    assert_count(t, TICKS_MS / 8);
    /* Changing the prescaler only affects the time after the write. */
    wr(qts, TIMER11, TCLR, TCLR_ST);
    qtest_clock_step(qts, MS);
    assert_count(rd(qts, TIMER11, TCRR), t + TICKS_MS);
    qtest_quit(qts);
}

static void test_overflow_oneshot_irq(void)
{
    QTestState *qts = start();

    wr(qts, TIMER11, IRQSTATUS_SET, IRQ_OVF);
    g_assert_cmphex(rd(qts, TIMER11, IRQSTATUS_SET), ==, IRQ_OVF);
    /* 192 ticks (10 us) to the wrap. */
    wr(qts, TIMER11, TCRR, 0xffffffff - (2 * TICKS_5US - 1));
    wr(qts, TIMER11, TCLR, TCLR_ST);
    qtest_clock_step(qts, 5 * US);
    g_assert_false(qtest_get_irq(qts, TIMER11_SPI));
    assert_count(rd(qts, TIMER11, TCRR), 0xffffffff - (TICKS_5US - 1));
    qtest_clock_step(qts, 4 * US);
    g_assert_false(qtest_get_irq(qts, TIMER11_SPI));
    qtest_clock_step(qts, 2 * US);
    g_assert_true(qtest_get_irq(qts, TIMER11_SPI));
    g_assert_cmphex(rd(qts, TIMER11, IRQSTATUS), ==, IRQ_OVF);
    g_assert_cmphex(rd(qts, TIMER11, IRQSTATUS_RAW), ==, IRQ_OVF);
    /* One-shot: stopped, the counter stays at 0. */
    g_assert_cmphex(rd(qts, TIMER11, TCLR) & TCLR_ST, ==, 0);
    g_assert_cmphex(rd(qts, TIMER11, TCRR), ==, 0);
    qtest_clock_step(qts, MS);
    g_assert_cmphex(rd(qts, TIMER11, TCRR), ==, 0);
    /* Write 1 to clear: the line drops. */
    wr(qts, TIMER11, IRQSTATUS, IRQ_OVF);
    g_assert_false(qtest_get_irq(qts, TIMER11_SPI));
    g_assert_cmphex(rd(qts, TIMER11, IRQSTATUS_RAW), ==, 0);
    qtest_quit(qts);
}

static void test_masked_status(void)
{
    QTestState *qts = start();

    /* Not enabled: the raw bit is set, IRQSTATUS and the line stay 0. */
    /* 10 ticks (0.52 us) to the wrap. */
    wr(qts, TIMER11, TCRR, 0xffffffff - 9);
    wr(qts, TIMER11, TCLR, TCLR_ST);
    qtest_clock_step(qts, 1 * US);
    g_assert_cmphex(rd(qts, TIMER11, IRQSTATUS_RAW), ==, IRQ_OVF);
    g_assert_cmphex(rd(qts, TIMER11, IRQSTATUS), ==, 0);
    g_assert_false(qtest_get_irq(qts, TIMER11_SPI));
    /* Enabling it afterwards raises the line; disabling drops it. */
    wr(qts, TIMER11, IRQSTATUS_SET, IRQ_OVF);
    g_assert_true(qtest_get_irq(qts, TIMER11_SPI));
    wr(qts, TIMER11, IRQSTATUS_CLR, IRQ_OVF);
    g_assert_false(qtest_get_irq(qts, TIMER11_SPI));
    g_assert_cmphex(rd(qts, TIMER11, IRQSTATUS_SET), ==, 0);
    /* IRQSTATUS_RAW: write 1 sets (software test of the line). */
    wr(qts, TIMER11, IRQSTATUS, IRQ_OVF);
    wr(qts, TIMER11, IRQSTATUS_SET, IRQ_MAT);
    wr(qts, TIMER11, IRQSTATUS_RAW, IRQ_MAT);
    g_assert_true(qtest_get_irq(qts, TIMER11_SPI));
    qtest_quit(qts);
}

static void test_auto_reload(void)
{
    QTestState *qts = start();
    /* Period 96 ticks, 5 us. */
    const uint32_t ldr = 0xffffffff - (TICKS_5US - 1);
    uint32_t t;

    wr(qts, TIMER11, IRQSTATUS_SET, IRQ_OVF);
    wr(qts, TIMER11, TLDR, ldr);
    wr(qts, TIMER11, TTGR, 1);
    wr(qts, TIMER11, TCLR, TCLR_ST | TCLR_AR);
    for (int i = 0; i < 3; i++) {
        qtest_clock_step(qts, 4 * US);
        g_assert_false(qtest_get_irq(qts, TIMER11_SPI));
        qtest_clock_step(qts, 1 * US);
        g_assert_true(qtest_get_irq(qts, TIMER11_SPI));
        /* Reloaded from TLDR at the wrap. */
        assert_count(rd(qts, TIMER11, TCRR), ldr);
        wr(qts, TIMER11, IRQSTATUS, IRQ_OVF);
        g_assert_false(qtest_get_irq(qts, TIMER11_SPI));
    }
    g_assert_cmphex(rd(qts, TIMER11, TCLR) & TCLR_ST, ==, TCLR_ST);
    /* Overflow filter: TOWR 1 masks every other overflow interrupt. */
    wr(qts, TIMER11, TOWR, 1);
    qtest_clock_step(qts, 5 * US);
    g_assert_false(qtest_get_irq(qts, TIMER11_SPI));
    qtest_clock_step(qts, 5 * US);
    g_assert_true(qtest_get_irq(qts, TIMER11_SPI));
    t = rd(qts, TIMER11, TCRR);
    assert_count(t, ldr);
    qtest_quit(qts);
}

static void test_match_irq(void)
{
    QTestState *qts = start();

    wr(qts, TIMER11, IRQSTATUS_SET, IRQ_MAT);
    wr(qts, TIMER11, TMAR, 10 * TICKS_5US);     /* 960 ticks, 50 us */
    wr(qts, TIMER11, TCLR, TCLR_ST | TCLR_CE);
    qtest_clock_step(qts, 49 * US);
    g_assert_false(qtest_get_irq(qts, TIMER11_SPI));
    qtest_clock_step(qts, 1 * US);
    g_assert_true(qtest_get_irq(qts, TIMER11_SPI));
    g_assert_cmphex(rd(qts, TIMER11, IRQSTATUS), ==, IRQ_MAT);
    assert_count(rd(qts, TIMER11, TCRR), 10 * TICKS_5US);
    wr(qts, TIMER11, IRQSTATUS, IRQ_MAT);
    g_assert_false(qtest_get_irq(qts, TIMER11_SPI));
    /* Counting on past TMAR: no second match before the wrap. */
    qtest_clock_step(qts, MS);
    g_assert_false(qtest_get_irq(qts, TIMER11_SPI));
    /* Without CE no match. */
    wr(qts, TIMER11, TCLR, TCLR_ST);
    wr(qts, TIMER11, TCRR, 0);
    qtest_clock_step(qts, 100 * US);
    g_assert_false(qtest_get_irq(qts, TIMER11_SPI));
    /* Setting CE while TCRR == TMAR matches at once (stopped counter). */
    wr(qts, TIMER11, TCLR, 0);
    wr(qts, TIMER11, TCRR, 0x77);
    wr(qts, TIMER11, TMAR, 0x77);
    g_assert_false(qtest_get_irq(qts, TIMER11_SPI));
    wr(qts, TIMER11, TCLR, TCLR_CE);
    g_assert_true(qtest_get_irq(qts, TIMER11_SPI));
    qtest_quit(qts);
}

static void test_mcu_timer_irq(void)
{
    QTestState *qts = start();

    /* mcu_timer0: 19.2 MHz, 192 ticks are 10 us. */
    wr(qts, MCU_TIMER0, IRQSTATUS_SET, IRQ_OVF);
    wr(qts, MCU_TIMER0, TCRR, 0xffffffff - 191);
    wr(qts, MCU_TIMER0, TCLR, TCLR_ST);
    qtest_clock_step(qts, 9 * US);
    g_assert_false(qtest_get_irq(qts, MCU_TIMER0_SPI));
    qtest_clock_step(qts, 2 * US);
    g_assert_true(qtest_get_irq(qts, MCU_TIMER0_SPI));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/ti-k3-dmtimer-v2/reset-values", test_reset_values);
    qtest_add_func("/ti-k3-dmtimer-v2/count-and-stop", test_count_and_stop);
    qtest_add_func("/ti-k3-dmtimer-v2/prescaler", test_prescaler);
    qtest_add_func("/ti-k3-dmtimer-v2/overflow-oneshot-irq",
                   test_overflow_oneshot_irq);
    qtest_add_func("/ti-k3-dmtimer-v2/masked-status", test_masked_status);
    qtest_add_func("/ti-k3-dmtimer-v2/auto-reload", test_auto_reload);
    qtest_add_func("/ti-k3-dmtimer-v2/match-irq", test_match_irq);
    qtest_add_func("/ti-k3-dmtimer-v2/mcu-timer-irq", test_mcu_timer_irq);

    return g_test_run();
}
