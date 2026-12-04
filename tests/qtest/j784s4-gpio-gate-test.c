/*
 * QTest: J784S4 GPIO, what gates a module from its pins and its bus
 * (TRM 12.1.2):
 * - pinmux: TRM SPRUJ52E 12.1.2.2 Table 12-8 note 2 ("Only GPIOs enabled
 *   through ... the CTRLMMR_PADCONFIG ... registers for a particular
 *   instance can operate on I/O pins"), register sheet 76 PADCONFIGn
 *   VGPIO_SEL ("no effect if GPIO mode (muxmode=7) is not selected");
 * - the WKUP_GPIO clock stop: TRM 5.5.16.3 (the LPSC's clock stop request
 *   blocks the register accesses; with WKUP_GPIO_CTRL WAKEN the modules
 *   keep detecting wake-up events, latched in INTSTAT and sent to the SMS
 *   as gpio_lvl_intr; a module without its clock detects no transition).
 * - the WKUP_GPIO wake clock: TRM 5.5.16.3 (with WKUP_GPIO_CLKSEL on
 *   CLK_32K or CLK_12M_RC a transition must hold 2 of its periods to be
 *   detected; the model takes the nominal 32.768 kHz and 12.5 MHz).
 * TI is silent on what the input of a pin muxed away reads and on what a
 * blocked access answers: the model's choices (0; 0 and no bus error)
 * are the HW-VERIFY(gpio) lines of hw/gpio/ti-k3-gpio.c, asserted here as
 * the model has them.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"

/* GPIO (sheet 125): register set k at 0x10 + 0x28 k */
#define SET(k)              (0x10 + 0x28 * (k))
#define DIR(k)              (SET(k) + 0x00)
#define SET_DATA(k)         (SET(k) + 0x08)
#define IN_DATA(k)          (SET(k) + 0x10)
#define SET_RIS_TRIG(k)     (SET(k) + 0x14)
#define SET_FAL_TRIG(k)     (SET(k) + 0x1c)
#define INTSTAT(k)          (SET(k) + 0x24)
#define GPIO_PID            0x44832905

#define MAIN0               0x00600000ULL
#define MAIN2               0x00610000ULL
#define WKUP0               0x42110000ULL
#define WKUP1               0x42100000ULL
#define MAIN0_PATH          "/machine/soc/main-gpio0"
#define MAIN2_PATH          "/machine/soc/main-gpio2"
#define WKUP0_PATH          "/machine/soc/wkup-gpio0"

/* PADCONFIGn (sheet 76); MAIN n = GPIO0_n, WKUP 48 = WKUP_GPIO0_0 */
#define MAIN_PAD(n)         (0x0011c000ULL + 4 * (n))
#define WKUP_PAD(n)         (0x4301c000ULL + 4 * (n))
#define PAD_TX_DIS          (1u << 21)
#define PAD_PULLUDEN        (1u << 16)      /* active low: 1 = no pull */
#define PAD_VGPIO(v)        ((v) << 4)
#define PAD_GPIO_MODE       0x7

/* WKUP_CTRL_MMR0 WKUP_GPIO_CTRL (sheet 76): bit 0 WAKEN */
#define WKUP_GPIO_CTRL      0x43004020ULL

/* WKUP_CTRL_MMR0 WKUP_GPIO_CLKSEL (sheet 76): WAKE_CLK_SEL 1:0 */
#define WKUP_GPIO_CLKSEL    0x43008070ULL

/* WKUP_PSC0 (sheet 221): LPSC 3 = LPSC_wkup_gpio, PD 0 (TRM Table 5-13) */
#define WKUP_PSC            0x42000000ULL
#define PTCMD               0x120
#define MDSTAT(j)           (0x800 + 4 * (j))
#define MDCTL(j)            (0xa00 + 4 * (j))
#define LPSC_WKUP_GPIO      3
#define ST_DISABLE          2
#define ST_ENABLE           3

/* TRM 5.1.2.3: a CTRL_MMR partition takes writes after its kick keys */
static void kick_unlock(QTestState *qts, uint64_t ctrl, int part)
{
    qtest_writel(qts, ctrl + part * 0x4000 + 0x1008, 0x68ef3490);
    qtest_writel(qts, ctrl + part * 0x4000 + 0x100c, 0xd172bc5a);
}

static QTestState *start(const char *args)
{
    QTestState *qts = qtest_init(args);

    kick_unlock(qts, 0x00100000, 7);    /* the MAIN pads */
    kick_unlock(qts, 0x43000000, 7);    /* the WKUP pads */
    kick_unlock(qts, 0x43000000, 1);    /* WKUP_GPIO_CTRL */
    kick_unlock(qts, 0x43000000, 2);    /* WKUP_GPIO_CLKSEL */
    return qts;
}

static void drive(QTestState *qts, const char *path, int pin, int level)
{
    qtest_set_irq_in(qts, path, NULL, pin, level);
}

static void psc_go(QTestState *qts, int lpsc, uint32_t next)
{
    uint32_t c = qtest_readl(qts, WKUP_PSC + MDCTL(lpsc));

    qtest_writel(qts, WKUP_PSC + MDCTL(lpsc), (c & ~0x1fu) | next);
    qtest_writel(qts, WKUP_PSC + PTCMD, 1u);
    g_assert_cmphex(qtest_readl(qts, WKUP_PSC + MDSTAT(lpsc)) & 0x3f, ==,
                    next);
}

/*
 * A GPIO output reaches its pad only in mux mode 7, whichever
 * instance VGPIO_SEL names (GPIO0_10 on PADCONFIG10).
 */
static void test_mux_output(void)
{
    QTestState *qts = start("-machine j784s4-evm");

    qtest_writel(qts, MAIN0 + DIR(0), (uint32_t)~BIT(10));
    qtest_writel(qts, MAIN0 + SET_DATA(0), BIT(10));
    qtest_writel(qts, MAIN2 + DIR(0), (uint32_t)~BIT(10));
    qtest_writel(qts, MAIN2 + SET_DATA(0), BIT(10));

    /* mux mode 7, driver on, VGPIO_SEL 0: GPIO0 drives the pad */
    qtest_writel(qts, MAIN_PAD(10), PAD_GPIO_MODE | PAD_PULLUDEN);
    g_assert_true(qtest_qom_get_bool(qts, MAIN0_PATH, "pin10"));
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, BIT(10));
    /* mux mode 0: the pad is another function's, nothing drives it */
    qtest_writel(qts, MAIN_PAD(10), PAD_PULLUDEN);
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(10)) & 0xf, ==, 0);
    g_assert_false(qtest_qom_get_bool(qts, MAIN0_PATH, "pin10"));
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, 0);
    /* VGPIO_SEL 1 (GPIO2) has no effect there; in mode 7 GPIO2 drives */
    qtest_writel(qts, MAIN_PAD(10), PAD_VGPIO(1) | PAD_PULLUDEN);
    g_assert_false(qtest_qom_get_bool(qts, MAIN0_PATH, "pin10"));
    qtest_writel(qts, MAIN_PAD(10), PAD_VGPIO(1) | PAD_GPIO_MODE |
                 PAD_PULLUDEN);
    g_assert_true(qtest_qom_get_bool(qts, MAIN0_PATH, "pin10"));
    g_assert_cmphex(qtest_readl(qts, MAIN2 + IN_DATA(0)), ==, BIT(10));
    qtest_quit(qts);
}

/*
 * A GPIO reads its pin only in mux mode 7 (GPIO0_11 on PADCONFIG11,
 * driven high from outside). The model's reading where TI is silent: the
 * input of a pin muxed away is 0, so the mux change is an edge.
 */
static void test_mux_input(void)
{
    const uint32_t in = PAD_TX_DIS | PAD_PULLUDEN;
    QTestState *qts = start("-machine j784s4-evm");

    qtest_writel(qts, MAIN_PAD(11), in | PAD_GPIO_MODE);
    drive(qts, MAIN0_PATH, 11, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, BIT(11));
    g_assert_cmphex(qtest_readl(qts, MAIN2 + IN_DATA(0)), ==, BIT(11));
    qtest_writel(qts, MAIN0 + SET_RIS_TRIG(0), BIT(11));
    qtest_writel(qts, MAIN0 + SET_FAL_TRIG(0), BIT(11));
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, 0);

    /* mux mode 0: no instance reads the pad, which keeps its level */
    qtest_writel(qts, MAIN_PAD(11), in);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN2 + IN_DATA(0)), ==, 0);
    g_assert_true(qtest_qom_get_bool(qts, MAIN0_PATH, "pin11"));
    /* (the input fell with the mux change: HW-VERIFY(gpio)) */
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, BIT(11));
    qtest_writel(qts, MAIN0 + INTSTAT(0), BIT(11));
    /* edges on the pad are not the GPIO's */
    drive(qts, MAIN0_PATH, 11, 0);
    drive(qts, MAIN0_PATH, 11, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, 0);

    /* back in mux mode 7 the GPIOs read the pad again */
    qtest_writel(qts, MAIN_PAD(11), in | PAD_GPIO_MODE);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, BIT(11));
    g_assert_cmphex(qtest_readl(qts, MAIN2 + IN_DATA(0)), ==, BIT(11));
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, BIT(11));
    drive(qts, MAIN0_PATH, 11, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, 0);
    qtest_quit(qts);
}

/*
 * The model's pad-electrical=off (no SPL has programmed the pads): every
 * GPIO pad acts as one whatever MUXMODE holds, as TX_DIS and the pulls.
 */
static void test_mux_electrical_off(void)
{
    QTestState *qts = start("-machine j784s4-evm,pad-electrical=off");

    qtest_writel(qts, MAIN_PAD(10), PAD_PULLUDEN);          /* mode 0 */
    qtest_writel(qts, MAIN0 + DIR(0), (uint32_t)~BIT(10));
    qtest_writel(qts, MAIN0 + SET_DATA(0), BIT(10));
    g_assert_true(qtest_qom_get_bool(qts, MAIN0_PATH, "pin10"));
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, BIT(10));
    qtest_quit(qts);
}

/*
 * The clock stop request of LPSC_wkup_gpio (Disable) with
 * WKUP_GPIO_CTRL WAKEN @waken, an edge on WKUP_GPIO0_0 while it is in
 * force, then Enable again.
 */
static void clkstop_case(bool waken)
{
    QTestState *qts = start("-machine j784s4-evm");

    qtest_irq_intercept_out_named(qts, WKUP0_PATH, "lvl-irq");
    /* before any PSC write (the model's reset state) nothing is blocked */
    g_assert_cmphex(qtest_readl(qts, WKUP0), ==, GPIO_PID);
    psc_go(qts, LPSC_WKUP_GPIO, ST_ENABLE);
    qtest_writel(qts, WKUP_PAD(48), PAD_GPIO_MODE | PAD_TX_DIS |
                 PAD_PULLUDEN);
    qtest_writel(qts, WKUP0 + SET_RIS_TRIG(0), BIT(0));
    qtest_writel(qts, WKUP_GPIO_CTRL, waken);
    g_assert_cmphex(qtest_readl(qts, WKUP_GPIO_CTRL), ==, waken);

    psc_go(qts, LPSC_WKUP_GPIO, ST_DISABLE);
    /* no access reaches WKUP_GPIO0/1 (the answer 0: HW-VERIFY(gpio)) */
    g_assert_cmphex(qtest_readl(qts, WKUP0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP1), ==, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + SET_RIS_TRIG(0)), ==, 0);
    qtest_writel(qts, WKUP0 + SET_FAL_TRIG(0), BIT(0));
    qtest_writel(qts, WKUP0 + DIR(0), 0);
    g_assert_false(qtest_get_irq(qts, 0));
    drive(qts, WKUP0_PATH, 0, 1);
    /* WAKEN: the event is latched and sent on as gpio_lvl_intr */
    g_assert_cmpint(qtest_get_irq(qts, 0), ==, waken);

    psc_go(qts, LPSC_WKUP_GPIO, ST_ENABLE);
    g_assert_cmphex(qtest_readl(qts, WKUP0), ==, GPIO_PID);
    g_assert_cmphex(qtest_readl(qts, WKUP1), ==, GPIO_PID);
    /* the registers are as before the stop: the writes went nowhere */
    g_assert_cmphex(qtest_readl(qts, WKUP0 + SET_RIS_TRIG(0)), ==, BIT(0));
    g_assert_cmphex(qtest_readl(qts, WKUP0 + SET_FAL_TRIG(0)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + DIR(0)), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + IN_DATA(0)) & 1, ==, 1);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + INTSTAT(0)), ==, waken);
    /* clocked again, an edge is latched whatever WAKEN holds */
    qtest_writel(qts, WKUP0 + INTSTAT(0), BIT(0));
    g_assert_false(qtest_get_irq(qts, 0));
    drive(qts, WKUP0_PATH, 0, 0);
    drive(qts, WKUP0_PATH, 0, 1);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + INTSTAT(0)), ==, BIT(0));
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

static void test_clkstop_wake(void)
{
    clkstop_case(true);
}

static void test_clkstop(void)
{
    clkstop_case(false);
}

/*
 * In the WAKEN clock stop with WAKE_CLK_SEL @sel, a rising edge on
 * WKUP_GPIO0_0 is latched (gpio_lvl_intr) only once the pin has held its
 * new level @hold_ns (2 periods of the selected clock); a shorter pulse
 * is not detected.
 */
static void wake_clk_case(uint32_t sel, int64_t hold_ns)
{
    QTestState *qts = start("-machine j784s4-evm");

    qtest_irq_intercept_out_named(qts, WKUP0_PATH, "lvl-irq");
    psc_go(qts, LPSC_WKUP_GPIO, ST_ENABLE);
    qtest_writel(qts, WKUP_PAD(48), PAD_GPIO_MODE | PAD_TX_DIS |
                 PAD_PULLUDEN);
    qtest_writel(qts, WKUP0 + SET_RIS_TRIG(0), BIT(0));
    qtest_writel(qts, WKUP_GPIO_CTRL, 1);
    psc_go(qts, LPSC_WKUP_GPIO, ST_DISABLE);
    qtest_writel(qts, WKUP_GPIO_CLKSEL, sel);
    g_assert_cmphex(qtest_readl(qts, WKUP_GPIO_CLKSEL), ==, sel);

    if (hold_ns == 0) {
        /* MCU_SYSCLK0 / 8: the edge is latched at once */
        drive(qts, WKUP0_PATH, 0, 1);
        g_assert_true(qtest_get_irq(qts, 0));
        qtest_quit(qts);
        return;
    }
    /* a pulse one nanosecond short of the hold: not detected */
    drive(qts, WKUP0_PATH, 0, 1);
    qtest_clock_step(qts, hold_ns - 1);
    g_assert_false(qtest_get_irq(qts, 0));
    drive(qts, WKUP0_PATH, 0, 0);
    qtest_clock_step(qts, 4 * hold_ns);
    g_assert_false(qtest_get_irq(qts, 0));
    /* held the 2 periods: latched and sent to the SMS */
    drive(qts, WKUP0_PATH, 0, 1);
    qtest_clock_step(qts, hold_ns - 1);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_clock_step(qts, 1);
    g_assert_true(qtest_get_irq(qts, 0));

    /* clocked again: INTSTAT holds the one event */
    psc_go(qts, LPSC_WKUP_GPIO, ST_ENABLE);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + INTSTAT(0)), ==, BIT(0));
    qtest_quit(qts);
}

static void test_wake_clk_32k(void)
{
    wake_clk_case(2, 61035);        /* 2 / 32.768 kHz */
}

static void test_wake_clk_12m_rc(void)
{
    wake_clk_case(3, 160);          /* 2 / 12.5 MHz */
}

static void test_wake_clk_sysclk(void)
{
    wake_clk_case(0, 0);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-gpio-gate/mux-output", test_mux_output);
    qtest_add_func("/j784s4-gpio-gate/mux-input", test_mux_input);
    qtest_add_func("/j784s4-gpio-gate/mux-electrical-off",
                   test_mux_electrical_off);
    qtest_add_func("/j784s4-gpio-gate/clkstop-wake", test_clkstop_wake);
    qtest_add_func("/j784s4-gpio-gate/clkstop", test_clkstop);
    qtest_add_func("/j784s4-gpio-gate/wake-clk-32k", test_wake_clk_32k);
    qtest_add_func("/j784s4-gpio-gate/wake-clk-12m-rc",
                   test_wake_clk_12m_rc);
    qtest_add_func("/j784s4-gpio-gate/wake-clk-sysclk",
                   test_wake_clk_sysclk);
    return g_test_run();
}
