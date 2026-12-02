/*
 * QTest: J784S4 ESM (TRM SPRUJ52E 12.10.2) behaviours.
 * Each case names its row and TI's paragraph.
 *
 * Expectations from TI's documents only: the TRM text of 12.10.2.1.2
 * (Tables 12-505 / 12-506), 12.10.2.3 to 12.10.2.3.6 (Figure 12-570,
 * Tables 12-508 / 12-509), the register workbook
 * J784S4_Registers_Public_20250808 (sheets 115-117: ESM0 / MCU_ESM0 /
 * WKUP_ESM0, ESM_INFO GROUPS 22 / PULSE_GROUPS 2 on ESM0), the appendix
 * (sheet 2: ESM0's interrupts on GIC SPI_IN_32 / 33 / 34 = configuration
 * error / high / low) and TRM 5.4.3 for ESM0's clock (ESM_FICLK
 * MAIN_SYSCLK0 / 4 = 125 MHz: 125 cycles per microsecond).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE         "-machine j784s4-evm,ctrlmmr-lock=off"

/* ESM (sheets 115-117) */
#define ESM0            0x00700000ULL
#define ESM_INFO        0x04
#define ESM_EN          0x08
#define ESM_ERR_RAW     0x10
#define ESM_ERR_STS     0x14
#define ESM_ERR_EN_SET  0x18
#define ESM_ERR_EN_CLR  0x1c
#define ESM_LOW_PRI     0x20
#define ESM_HI_PRI      0x24
#define ESM_LOW         0x28
#define ESM_HI          0x2c
#define ESM_PIN_CTRL    0x40
#define ESM_PIN_STS     0x44
#define ESM_PIN_CNTR    0x48
#define ESM_PIN_CNTR_PRE 0x4c
#define ESM_PWMH_CNTR   0x50
#define ESM_PWMH_PRE    0x54
#define ESM_PWML_CNTR   0x58
#define ESM_PWML_PRE    0x5c
#define ESM_RAW(j)      (0x400 + (j) * 0x20)
#define ESM_STS(j)      (0x404 + (j) * 0x20)
#define ESM_IEN_SET(j)  (0x408 + (j) * 0x20)
#define ESM_IEN_CLR(j)  (0x40c + (j) * 0x20)
#define ESM_PRIO(j)     (0x410 + (j) * 0x20)
#define ESM_PEN_SET(j)  (0x414 + (j) * 0x20)
#define ESM_PEN_CLR(j)  (0x418 + (j) * 0x20)
#define EN_KEY          0xf
#define PIN_KEY_NORMAL  0x0
#define PIN_KEY_CLEAR   0x5
#define PIN_KEY_FORCE   0xa
#define PWM_EN          0xf0            /* PIN_CTRL PWM_EN 7:4 = Fh */
#define ESM0_INFO       0x216           /* GROUPS 22, PULSE_GROUPS 2 */
#define INFO_LAST_WARM  (1u << 31)
#define NONE            0xffffffffu     /* LOW_PRI / HI_PRI: nothing */

/* CTRLMMR_WKUP (sheet 76) reset controls, as j784s4-safety-behav-test */
#define WKUP_CTRL       0x43000000ULL
#define POR_RST_CTRL    (WKUP_CTRL + 0x18170)
#define MAIN_WARM_RST   (WKUP_CTRL + 0x18174)
#define SW_RST_6        0x00060000

/* ESM0's interrupt requests on the GIC (appendix sheet 2), SPI n - 32 */
#define GIC_PATH        "/machine/soc/gic"
#define GIC_CFG         (32 - 32)
#define GIC_HI          (33 - 32)
#define GIC_LOW         (34 - 32)

#define US              1000LL

static uint32_t rd(QTestState *qts, uint64_t off)
{
    return qtest_readl(qts, ESM0 + off);
}

static void wr(QTestState *qts, uint64_t off, uint32_t v)
{
    qtest_writel(qts, ESM0 + off, v);
}

static bool pin_active(QTestState *qts)
{
    return !(rd(qts, ESM_PIN_STS) & 1);         /* VAL: the pin level */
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

static QTestState *start(void)
{
    QTestState *qts = qtest_init(MACHINE);

    qtest_irq_intercept_in(qts, GIC_PATH);
    wr(qts, ESM_EN, EN_KEY);
    return qts;
}

static void lines_are(QTestState *qts, bool cfg, bool hi, bool low)
{
    g_assert_cmpint(qtest_get_irq(qts, GIC_CFG), ==, cfg);
    g_assert_cmpint(qtest_get_irq(qts, GIC_HI), ==, hi);
    g_assert_cmpint(qtest_get_irq(qts, GIC_LOW), ==, low);
}

/*
 * TRM 12.10.2.3.1 / Table 12-506: three separate interrupt outputs.
 * A configuration error raises only the configuration error line; a low
 * event only the low line; the same event mapped high only the high line.
 */
static void test_outputs(void)
{
    QTestState *qts = start();

    lines_are(qts, false, false, false);
    wr(qts, ESM_ERR_EN_SET, 1);
    wr(qts, ESM_ERR_RAW, 1);
    lines_are(qts, true, false, false);
    g_assert_cmphex(rd(qts, ESM_LOW), ==, 0);
    g_assert_cmphex(rd(qts, ESM_HI), ==, 0);
    wr(qts, ESM_ERR_STS, 1);
    lines_are(qts, false, false, false);

    wr(qts, ESM_IEN_SET(0), 1u << 3);
    wr(qts, ESM_RAW(0), 1u << 3);
    lines_are(qts, false, false, true);
    g_assert_cmphex(rd(qts, ESM_ERR_STS), ==, 0);
    wr(qts, ESM_PRIO(0), 1u << 3);
    lines_are(qts, false, true, false);
    wr(qts, ESM_STS(0), 1u << 3);
    lines_are(qts, false, false, false);
    qtest_quit(qts);
}

/*
 * TRM 12.10.2.3.1.1 (and its step 3): a configuration error and its
 * service (W1C to ESM_ERR_STS) leave the group's pending event, its low
 * interrupt and the error pin as they were; a configuration error is
 * not an error pin event (event 3's pin influence set: no pin).
 */
static void test_cfg_keeps_events(void)
{
    QTestState *qts = start();

    wr(qts, ESM_PIN_CNTR_PRE, 125);             /* 1 us */
    wr(qts, ESM_PEN_SET(0), 1u << 3);
    wr(qts, ESM_ERR_EN_SET, 1);
    wr(qts, ESM_ERR_RAW, 1);
    lines_are(qts, true, false, false);
    g_assert_false(pin_active(qts));
    wr(qts, ESM_ERR_STS, 1);
    g_assert_cmphex(rd(qts, ESM_ERR_RAW), ==, 0);

    wr(qts, ESM_IEN_SET(0), 1u << 3);
    wr(qts, ESM_RAW(0), 1u << 3);
    g_assert_true(pin_active(qts));
    lines_are(qts, false, false, true);
    wr(qts, ESM_ERR_RAW, 1);
    lines_are(qts, true, false, true);
    g_assert_cmphex(rd(qts, ESM_RAW(0)) & (1u << 3), ==, 1u << 3);
    g_assert_cmphex(rd(qts, ESM_STS(0)), ==, 1u << 3);
    wr(qts, ESM_ERR_STS, 1);
    lines_are(qts, false, false, true);
    g_assert_cmphex(rd(qts, ESM_RAW(0)) & (1u << 3), ==, 1u << 3);
    g_assert_cmphex(rd(qts, ESM_LOW_PRI), ==, 0xffff0003);
    g_assert_true(pin_active(qts));
    qtest_quit(qts);
}

/*
 * TRM 12.10.2.3.1.2.1 step 1 (X5 the same for high, 12.10.2.3.1.3.1
 * step 1): clearing a level event at its source alone does not end it:
 * the raw status and the interrupt stay until the W1C to ESM_STS_j.
 */
static void level_source(bool hi)
{
    QTestState *qts = start();
    const uint32_t b = 1u << 7;

    g_assert_cmphex(rd(qts, ESM_RAW(0)) & b, ==, 0);
    wr(qts, ESM_IEN_SET(0), b);
    if (hi) {
        wr(qts, ESM_PRIO(0), b);
    }
    line(qts, 7, 1);
    lines_are(qts, false, hi, !hi);
    line(qts, 7, 0);
    qtest_clock_step(qts, 10 * US);
    g_assert_cmphex(rd(qts, ESM_RAW(0)) & b, ==, b);
    g_assert_cmphex(rd(qts, ESM_STS(0)) & b, ==, b);
    g_assert_cmphex(rd(qts, hi ? ESM_HI_PRI : ESM_LOW_PRI), ==, 0xffff0007);
    lines_are(qts, false, hi, !hi);
    wr(qts, ESM_STS(0), b);
    g_assert_cmphex(rd(qts, ESM_RAW(0)) & b, ==, 0);
    g_assert_cmphex(rd(qts, hi ? ESM_HI_PRI : ESM_LOW_PRI), ==, NONE);
    lines_are(qts, false, false, false);
    qtest_quit(qts);
}

static void test_low_level_source(void)
{
    level_source(false);
}

static void test_high_level_source(void)
{
    level_source(true);
}

/*
 * TRM 12.10.2.3.1.2.1 step 2 ("the appropriate bit"): the W1C is per
 * bit: two low level events of group 0, a 0 written changes nothing, the
 * first's bit clears only the first (ESM_LOW_PRI moves on to the second,
 * the low interrupt stays), the second's ends it.
 */
static void test_per_bit_level(void)
{
    QTestState *qts = start();

    wr(qts, ESM_IEN_SET(0), (1u << 7) | (1u << 9));
    pulse(qts, 7);
    pulse(qts, 9);
    g_assert_cmphex(rd(qts, ESM_LOW_PRI), ==, 0xffff0007);
    wr(qts, ESM_STS(0), 0);
    g_assert_cmphex(rd(qts, ESM_RAW(0)) & 0x280, ==, 0x280);
    wr(qts, ESM_STS(0), 1u << 7);
    g_assert_cmphex(rd(qts, ESM_RAW(0)) & 0x280, ==, 1u << 9);
    g_assert_cmphex(rd(qts, ESM_LOW_PRI), ==, 0xffff0009);
    lines_are(qts, false, false, true);
    wr(qts, ESM_STS(0), 1u << 9);
    g_assert_cmphex(rd(qts, ESM_LOW_PRI), ==, NONE);
    lines_are(qts, false, false, false);
    qtest_quit(qts);
}

/*
 * TRM 12.10.2.3.1.3.2 step 1: the same for high priority pulse
 * events, ESM0 inputs 660 and 661 (pulse group 20, bits 20 and 21).
 */
static void test_per_bit_pulse_high(void)
{
    QTestState *qts = start();
    const uint32_t b0 = 1u << 20, b1 = 1u << 21;

    wr(qts, ESM_IEN_SET(20), b0 | b1);
    wr(qts, ESM_PRIO(20), b0 | b1);
    pulse(qts, 660);
    pulse(qts, 661);
    g_assert_cmphex(rd(qts, ESM_HI_PRI), ==, (660u << 16) | 0xffff);
    wr(qts, ESM_STS(20), b0);
    g_assert_cmphex(rd(qts, ESM_RAW(20)) & (b0 | b1), ==, b1);
    g_assert_cmphex(rd(qts, ESM_HI_PRI), ==, (661u << 16) | 0xffff);
    lines_are(qts, false, true, false);
    wr(qts, ESM_STS(20), b1);
    g_assert_cmphex(rd(qts, ESM_HI_PRI), ==, NONE);
    lines_are(qts, false, false, false);
    qtest_quit(qts);
}

/*
 * TRM 12.10.2.3.2 ("synchronized ... captured in to a flop"): a level
 * input high for a moment with nothing enabled is held in ESM_RAW_j;
 * ESM_STS_j and ESM_LOW leave it out, the low line stays low.
 * TRM 12.10.2.3.1.1 / 12.10.2.3.1.2 (the interrupt is the AND of
 * enable and raw status): enabling afterwards raises the interrupt at
 * once; the same for a configuration error (ESM_ERR_EN_SET after
 * ESM_ERR_RAW), whose ESM_ERR_EN_CLR then drops it with the raw kept.
 */
static void test_capture_late_enable(void)
{
    QTestState *qts = start();
    const uint32_t b = 1u << 9;

    pulse(qts, 9);
    g_assert_cmphex(rd(qts, ESM_RAW(0)) & b, ==, b);
    g_assert_cmphex(rd(qts, ESM_STS(0)) & b, ==, 0);
    g_assert_cmphex(rd(qts, ESM_LOW), ==, 0);
    lines_are(qts, false, false, false);
    wr(qts, ESM_IEN_SET(0), b);
    g_assert_cmphex(rd(qts, ESM_STS(0)) & b, ==, b);
    lines_are(qts, false, false, true);
    wr(qts, ESM_STS(0), b);
    lines_are(qts, false, false, false);

    wr(qts, ESM_ERR_RAW, 2);
    g_assert_cmphex(rd(qts, ESM_ERR_STS), ==, 0);
    lines_are(qts, false, false, false);
    wr(qts, ESM_ERR_EN_SET, 2);
    g_assert_cmphex(rd(qts, ESM_ERR_STS), ==, 2);
    lines_are(qts, true, false, false);
    wr(qts, ESM_ERR_EN_CLR, 2);
    lines_are(qts, false, false, false);
    g_assert_cmphex(rd(qts, ESM_ERR_RAW), ==, 2);
    qtest_quit(qts);
}

/*
 * TRM 12.10.2.1.2 Table 12-506 (level interrupt requests): reading
 * the status and priority registers acknowledges nothing; the lines stay
 * until the W1C.
 */
static void test_reads_no_ack(void)
{
    QTestState *qts = start();

    wr(qts, ESM_IEN_SET(0), 1u << 3);
    wr(qts, ESM_RAW(0), 1u << 3);
    wr(qts, ESM_ERR_EN_SET, 1);
    wr(qts, ESM_ERR_RAW, 1);
    for (int i = 0; i < 3; i++) {
        g_assert_cmphex(rd(qts, ESM_LOW_PRI), ==, 0xffff0003);
        g_assert_cmphex(rd(qts, ESM_LOW), ==, 1);
        g_assert_cmphex(rd(qts, ESM_STS(0)), ==, 1u << 3);
        g_assert_cmphex(rd(qts, ESM_RAW(0)) & (1u << 3), ==, 1u << 3);
        g_assert_cmphex(rd(qts, ESM_ERR_STS), ==, 1);
        g_assert_cmphex(rd(qts, ESM_ERR_RAW), ==, 1);
        g_assert_cmphex(rd(qts, ESM_HI_PRI), ==, NONE);
        lines_are(qts, true, false, true);
        qtest_clock_step(qts, 100 * US);
    }
    qtest_quit(qts);
}

/*
 * TRM 12.10.2.3.1 (ESM_INT_PRIO_j selects the interrupt): re-mapping
 * a pending event moves it at once between the low and the high
 * interrupt (lines, ESM_LOW/ESM_HI, LOW_PRI/HI_PRI); clearing its
 * interrupt enable drops both with the raw status kept.
 */
static void test_remap(void)
{
    QTestState *qts = start();

    wr(qts, ESM_IEN_SET(0), 1u << 3);
    wr(qts, ESM_RAW(0), 1u << 3);
    lines_are(qts, false, false, true);
    wr(qts, ESM_PRIO(0), 1u << 3);
    lines_are(qts, false, true, false);
    g_assert_cmphex(rd(qts, ESM_HI), ==, 1);
    g_assert_cmphex(rd(qts, ESM_LOW), ==, 0);
    g_assert_cmphex(rd(qts, ESM_HI_PRI), ==, 0xffff0003);
    g_assert_cmphex(rd(qts, ESM_LOW_PRI), ==, NONE);
    wr(qts, ESM_PRIO(0), 0);
    lines_are(qts, false, false, true);
    g_assert_cmphex(rd(qts, ESM_LOW_PRI), ==, 0xffff0003);
    wr(qts, ESM_IEN_CLR(0), 1u << 3);
    lines_are(qts, false, false, false);
    g_assert_cmphex(rd(qts, ESM_RAW(0)) & (1u << 3), ==, 1u << 3);
    qtest_quit(qts);
}

/*
 * TRM 12.10.2.3.3 ("a pending error interrupt event is any error
 * event with the raw state set and the error pin influence enabled"):
 * with the pin asserted and the minimum time over, clearing the event's
 * pin influence (ESM_PIN_EN_CLR_j) makes it no longer pending: a CLEAR
 * then releases the pin although its raw status is still set.
 */
static void test_pin_en_clr(void)
{
    QTestState *qts = start();

    wr(qts, ESM_PIN_CNTR_PRE, 1250);            /* 10 us */
    wr(qts, ESM_PEN_SET(0), 1u << 5);
    wr(qts, ESM_RAW(0), 1u << 5);
    g_assert_true(pin_active(qts));
    qtest_clock_step(qts, 20 * US);
    wr(qts, ESM_PIN_CTRL, PIN_KEY_CLEAR);
    g_assert_true(pin_active(qts));             /* still pending */
    wr(qts, ESM_PEN_CLR(0), 1u << 5);
    g_assert_true(pin_active(qts));             /* no CLEAR yet */
    wr(qts, ESM_PIN_CTRL, PIN_KEY_CLEAR);
    g_assert_false(pin_active(qts));
    g_assert_cmphex(rd(qts, ESM_RAW(0)) & (1u << 5), ==, 1u << 5);
    qtest_quit(qts);
}

/*
 * TRM 12.10.2.3.3 Figure 12-570 ("Re-Load and Start Minimum Interval
 * Counter" on the way from ESM_IDLE to ESM_ERROR): every assertion from
 * idle loads ESM_PIN_CNTR from ESM_PIN_CNTR_PRE, a new pre-load included,
 * and the counter counts ESM clocks down; 0 in ESM_IDLE.
 */
static void test_interval_reload(void)
{
    QTestState *qts = start();

    wr(qts, ESM_PIN_CNTR_PRE, 1250);            /* 10 us */
    wr(qts, ESM_PEN_SET(0), 1u << 5);
    g_assert_cmpuint(rd(qts, ESM_PIN_CNTR), ==, 0);
    wr(qts, ESM_RAW(0), 1u << 5);
    g_assert_cmpuint(rd(qts, ESM_PIN_CNTR), ==, 1250);
    qtest_clock_step(qts, 5 * US);
    g_assert_cmpuint(rd(qts, ESM_PIN_CNTR), ==, 625);
    wr(qts, ESM_STS(0), 1u << 5);
    qtest_clock_step(qts, 10 * US);
    wr(qts, ESM_PIN_CTRL, PIN_KEY_CLEAR);
    g_assert_false(pin_active(qts));
    g_assert_cmpuint(rd(qts, ESM_PIN_CNTR), ==, 0);

    wr(qts, ESM_PIN_CNTR_PRE, 2500);            /* 20 us */
    wr(qts, ESM_RAW(0), 1u << 5);
    g_assert_true(pin_active(qts));
    g_assert_cmpuint(rd(qts, ESM_PIN_CNTR), ==, 2500);
    qtest_clock_step(qts, 15 * US);
    wr(qts, ESM_STS(0), 1u << 5);
    wr(qts, ESM_PIN_CTRL, PIN_KEY_CLEAR);
    g_assert_true(pin_active(qts));             /* 5 us of 20 left */
    qtest_clock_step(qts, 6 * US);
    g_assert_false(pin_active(qts));
    qtest_quit(qts);
}

/*
 * TRM 12.10.2.3.3 Figure 12-570 (ESM_FORCE_ERROR goes back to
 * ESM_IDLE on "CLEAR Event or Normal Mode", no interval) and Table
 * 12-509: a forced pin starts no minimum time interval (ESM_PIN_CNTR 0,
 * a 1 ms pre-load) and KEY written back to 0h releases it at once.
 */
static void test_force_no_interval(void)
{
    QTestState *qts = start();

    wr(qts, ESM_PIN_CNTR_PRE, 125000);          /* 1 ms */
    wr(qts, ESM_PIN_CTRL, PIN_KEY_FORCE);
    g_assert_true(pin_active(qts));
    g_assert_cmpuint(rd(qts, ESM_PIN_CNTR), ==, 0);
    qtest_clock_step(qts, 1 * US);
    wr(qts, ESM_PIN_CTRL, PIN_KEY_NORMAL);
    g_assert_false(pin_active(qts));
    qtest_quit(qts);
}

/*
 * TRM 12.10.2.3.3 Figure 12-570: an error event with pin influence
 * that comes while the pin is forced: leaving force error mode (KEY 0h)
 * goes through ESM_IDLE, finds the event pending and enters ESM_ERROR:
 * the pin stays asserted, the minimum interval starts then, and it needs
 * the event's clear and a CLEAR.
 */
static void test_event_in_force(void)
{
    QTestState *qts = start();

    wr(qts, ESM_PIN_CNTR_PRE, 1250);            /* 10 us */
    wr(qts, ESM_PEN_SET(0), 1u << 5);
    wr(qts, ESM_PIN_CTRL, PIN_KEY_FORCE);
    wr(qts, ESM_RAW(0), 1u << 5);
    g_assert_true(pin_active(qts));
    g_assert_cmpuint(rd(qts, ESM_PIN_CNTR), ==, 0);
    wr(qts, ESM_PIN_CTRL, PIN_KEY_NORMAL);
    g_assert_true(pin_active(qts));
    g_assert_cmpuint(rd(qts, ESM_PIN_CNTR), ==, 1250);
    qtest_clock_step(qts, 20 * US);
    g_assert_true(pin_active(qts));
    wr(qts, ESM_STS(0), 1u << 5);
    g_assert_true(pin_active(qts));
    wr(qts, ESM_PIN_CTRL, PIN_KEY_CLEAR);
    g_assert_false(pin_active(qts));
    qtest_quit(qts);
}

/*
 * TRM 12.10.2.3.3 Table 12-508 ("After de-assertion of Warm Reset,
 * error was not asserted"): a MAIN warm reset (SW_MAIN_WARMRST) with
 * ESM0's pin idle leaves it high and KEY 0h.
 * TRM 12.10.2.1.2 Table 12-505 (ESM_RST and ESM_POR_RST): ESM_INFO
 * LAST_RESET (bit 31) tells them apart: 0 after the power-on reset, 1
 * after the warm reset, 0 again after a MAIN power-on reset (SW_MAIN_POR).
 */
static void test_warm_reset_idle(void)
{
    QTestState *qts = qtest_init(MACHINE);

    g_assert_cmphex(rd(qts, ESM_INFO), ==, ESM0_INFO);
    g_assert_false(pin_active(qts));
    qtest_writel(qts, MAIN_WARM_RST, SW_RST_6);
    qtest_clock_step(qts, 1000);
    g_assert_false(pin_active(qts));
    g_assert_cmphex(rd(qts, ESM_PIN_CTRL) & 0xf, ==, PIN_KEY_NORMAL);
    g_assert_cmphex(rd(qts, ESM_INFO), ==, INFO_LAST_WARM | ESM0_INFO);
    qtest_clock_step(qts, 100 * US);
    g_assert_false(pin_active(qts));
    qtest_writel(qts, POR_RST_CTRL, SW_RST_6);
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(rd(qts, ESM_INFO), ==, ESM0_INFO);
    g_assert_false(pin_active(qts));
    qtest_quit(qts);
}

/*
 * TRM 12.10.2.3 ("the external I/O (ERROR pin) can operate in level
 * or PWM modes") with the workbook's PIN_CTRL reset 0: level mode is the
 * mode after reset: with PWM pre-loads written but PWM_EN 0 the pin stays
 * high without an error (no toggling, PWM counters 0) and low with one,
 * past the minimum time while the error is not cleared.
 */
static void test_level_default(void)
{
    QTestState *qts = start();

    g_assert_cmphex(rd(qts, ESM_PIN_CTRL), ==, 0);
    wr(qts, ESM_PWMH_PRE, 125);                 /* 1 us */
    wr(qts, ESM_PWML_PRE, 125);
    for (int i = 0; i < 10; i++) {
        qtest_clock_step(qts, 700);
        g_assert_false(pin_active(qts));
        g_assert_cmpuint(rd(qts, ESM_PWMH_CNTR), ==, 0);
        g_assert_cmpuint(rd(qts, ESM_PWML_CNTR), ==, 0);
    }
    wr(qts, ESM_PIN_CNTR_PRE, 125);             /* 1 us */
    wr(qts, ESM_PEN_SET(0), 1u << 5);
    wr(qts, ESM_RAW(0), 1u << 5);
    for (int i = 0; i < 10; i++) {
        g_assert_true(pin_active(qts));
        qtest_clock_step(qts, 700);
    }
    qtest_quit(qts);
}

/*
 * TRM 12.10.2.3 (PWM mode: the pattern goes on only "if the error has
 * been cleared"; else an outside agent should step in) and 12.10.2.3.4
 * ("remains constant until the error is cleared"): an error not cleared
 * keeps the PWM pin constant and its count stopped long past the minimum
 * time; the event's clear alone does not restart it; the CLEAR does
 * (the count goes on from where it stopped).
 */
static void test_pwm_error_held(void)
{
    QTestState *qts = start();

    wr(qts, ESM_PWMH_PRE, 12500);               /* 100 us */
    wr(qts, ESM_PWML_PRE, 12500);
    wr(qts, ESM_PIN_CNTR_PRE, 1250);            /* 10 us */
    wr(qts, ESM_PEN_SET(0), 1u << 5);
    wr(qts, ESM_PIN_CTRL, PWM_EN);
    g_assert_cmpuint(rd(qts, ESM_PWMH_CNTR), ==, 12500);
    qtest_clock_step(qts, 40 * US);
    g_assert_cmpuint(rd(qts, ESM_PWMH_CNTR), ==, 7500);
    wr(qts, ESM_RAW(0), 1u << 5);
    for (int i = 0; i < 4; i++) {
        qtest_clock_step(qts, 500 * US);
        g_assert_cmphex(rd(qts, ESM_PIN_STS), ==, 1);
        g_assert_cmpuint(rd(qts, ESM_PWMH_CNTR), ==, 7500);
        g_assert_cmpuint(rd(qts, ESM_PWML_CNTR), ==, 0);
    }
    wr(qts, ESM_STS(0), 1u << 5);
    qtest_clock_step(qts, 300 * US);
    g_assert_cmpuint(rd(qts, ESM_PWMH_CNTR), ==, 7500);
    wr(qts, ESM_PIN_CTRL, PWM_EN | PIN_KEY_CLEAR);
    g_assert_cmphex(rd(qts, ESM_PIN_CTRL), ==, PWM_EN);
    qtest_clock_step(qts, 20 * US);
    g_assert_cmpuint(rd(qts, ESM_PWMH_CNTR), ==, 5000);
    qtest_clock_step(qts, 60 * US);
    g_assert_cmphex(rd(qts, ESM_PIN_STS), ==, 0);   /* the low phase */
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-esm-t3-doc-behav/outputs", test_outputs);
    qtest_add_func("/j784s4-esm-t3-doc-behav/cfg-keeps-events",
                   test_cfg_keeps_events);
    qtest_add_func("/j784s4-esm-t3-doc-behav/low-level-source",
                   test_low_level_source);
    qtest_add_func("/j784s4-esm-t3-doc-behav/high-level-source",
                   test_high_level_source);
    qtest_add_func("/j784s4-esm-t3-doc-behav/per-bit-level",
                   test_per_bit_level);
    qtest_add_func("/j784s4-esm-t3-doc-behav/per-bit-pulse-high",
                   test_per_bit_pulse_high);
    qtest_add_func("/j784s4-esm-t3-doc-behav/capture-late-enable",
                   test_capture_late_enable);
    qtest_add_func("/j784s4-esm-t3-doc-behav/reads-no-ack",
                   test_reads_no_ack);
    qtest_add_func("/j784s4-esm-t3-doc-behav/remap", test_remap);
    qtest_add_func("/j784s4-esm-t3-doc-behav/pin-en-clr", test_pin_en_clr);
    qtest_add_func("/j784s4-esm-t3-doc-behav/interval-reload",
                   test_interval_reload);
    qtest_add_func("/j784s4-esm-t3-doc-behav/force-no-interval",
                   test_force_no_interval);
    qtest_add_func("/j784s4-esm-t3-doc-behav/event-in-force",
                   test_event_in_force);
    qtest_add_func("/j784s4-esm-t3-doc-behav/warm-reset-idle",
                   test_warm_reset_idle);
    qtest_add_func("/j784s4-esm-t3-doc-behav/level-default",
                   test_level_default);
    qtest_add_func("/j784s4-esm-t3-doc-behav/pwm-error-held",
                   test_pwm_error_held);
    return g_test_run();
}
