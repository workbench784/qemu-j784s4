/*
 * QTest: J784S4 GPIO behaviours of TRM SPRUJ52E 12.1.2
 * that no other
 * case shows as TI writes them.
 *
 * - 12.1.2.1.1: nine banks of 16 GPIOs; GPIO n is bit n mod 32 of
 *   register set n / 32, bank 8 the low half of the ninth set.
 * - 12.1.2.1.1: SET_DATA / CLR_DATA let two software processes drive
 *   their own outputs with no critical section; a read-modify-write of
 *   OUT_DATA between them loses the other's change.
 * - 12.1.2.1.1, 12.1.2.3.2: OUT_DATA reads the drive state
 *   software set, IN_DATA the pin (wired logic: an open-drain line by DIR);
 *   on an input OUT_DATA keeps software's value whatever the pin does.
 * - 12.1.2.3.2: TI's GP8 example, high and low, by
 *   SET_DATA01 / CLR_DATA01 = 100h and by a read-modify-write of
 *   OUT_DATA01, after DIR01 = 0.
 * - 12.1.2.3.3.2: TI's GPIO0_19 example: bank 1, BINTEN[1].
 * - 12.1.2.1.2, 12.1.2.3.3.3 note: WKUP_GPIOu per-pin interrupts
 *   84-143 not pinned out (events of GPIOs 84-88 only through bank 5);
 *   a per-pin interrupt pulses on every edge with INTSTAT never cleared.
 *
 * Expectations from TI's documents only: TRM SPRUJ52E 12.1.2, Table 12-7;
 * register workbook J784S4_Registers_Public_20250808 sheet 125 (GPIO0:
 * register sets at 0x10 + 0x28 k); appendix J784S4_Appendix_Public_20250628
 * (GPIO0 bank b = GPIOMUX_INTRTR0 input 145 + b, WKUP_GPIO0 bank b =
 * WKUP_GPIOMUX_INTRTR0 input 103 + b). The per-pin input of pin n at its
 * router (input n) is the model's HW-VERIFY in hw/arm/ti-j784s4-pads.c.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"

/* sheet 125: register set k holds banks 2k, 2k + 1 */
#define SET(k)              (0x10 + 0x28 * (k))
#define DIR(k)              (SET(k) + 0x00)
#define OUT_DATA(k)         (SET(k) + 0x04)
#define SET_DATA(k)         (SET(k) + 0x08)
#define CLR_DATA(k)         (SET(k) + 0x0c)
#define IN_DATA(k)          (SET(k) + 0x10)
#define SET_RIS_TRIG(k)     (SET(k) + 0x14)
#define INTSTAT(k)          (SET(k) + 0x24)
#define BINTEN              0x08

#define GPIO0               0x00600000ULL
#define WKUP_GPIO0          0x42110000ULL
#define GPIO0_PATH          "/machine/soc/main-gpio0"
#define WKUP_GPIO0_PATH     "/machine/soc/wkup-gpio0"
#define GPIO0_DEV           "dev 163"           /* TISCI device id */
#define MAIN_ROUTER         "router 10"         /* GPIOMUX_INTRTR0 */
#define WKUP_ROUTER         "router 177"        /* WKUP_GPIOMUX_INTRTR0 */

/* every pad drives, no pad pulls: the pins are as the qtest drives them */
#define MACHINE             "-machine j784s4-evm,pad-electrical=off"

static void drive(QTestState *qts, const char *path, int pin, int level)
{
    qtest_set_irq_in(qts, path, NULL, pin, level);
}

static int count_in(const char *logpath, const char *what)
{
    g_autofree char *text = NULL;
    int n = 0;

    g_assert_true(g_file_get_contents(logpath, &text, NULL, NULL));
    for (const char *p = text; (p = strstr(p, what)); p++) {
        n++;
    }
    return n;
}

static int count_fmt(const char *logpath, const char *fmt, ...)
    G_GNUC_PRINTF(2, 3);

static int count_fmt(const char *logpath, const char *fmt, ...)
{
    g_autofree char *what = NULL;
    va_list ap;

    va_start(ap, fmt);
    what = g_strdup_vprintf(fmt, ap);
    va_end(ap);
    return count_in(logpath, what);
}

/* QEMU with the GPIO and router traces in a log file */
static QTestState *start_traced(char **logpath)
{
    int fd = g_file_open_tmp("j784s4-gpio-doc-behav-XXXXXX.log", logpath,
                             NULL);

    g_assert(fd >= 0);
    close(fd);
    return qtest_initf(MACHINE " -D %s -trace ti_k3_gpio_irq "
                       "-trace ti_k3_intr_input", *logpath);
}

static void stop_traced(QTestState *qts, char *logpath)
{
    qtest_quit(qts);
    unlink(logpath);
    g_free(logpath);
}

/*
 * nine banks of 16 GPIOs (TRM 12.1.2.1.1). A pin driven from outside
 * shows in IN_DATA of set n / 32, bit n mod 32, and nowhere else: the
 * first and last GPIO of every bank with pins of GPIO0 (66) and
 * WKUP_GPIO0 (89; 5.5.16.3). Bank 8 is bits 15:0 of the ninth set
 * (sheet 125: OUT_DATA8 31:16 read 0).
 */
static void bank_layout(QTestState *qts, uint64_t base, const char *path,
                        unsigned pins)
{
    for (unsigned b = 0; b * 16 < pins; b++) {
        unsigned ends[2] = { 16 * b, MIN(16 * b + 15, pins - 1) };

        for (int e = 0; e < 2; e++) {
            unsigned n = ends[e];
            uint32_t before[5], after[5];

            for (int k = 0; k < 5; k++) {
                before[k] = qtest_readl(qts, base + IN_DATA(k));
            }
            drive(qts, path, n, !(before[n / 32] & BIT(n % 32)));
            for (int k = 0; k < 5; k++) {
                after[k] = qtest_readl(qts, base + IN_DATA(k));
                g_assert_cmphex(after[k] ^ before[k], ==,
                                k == n / 32 ? BIT(n % 32) : 0);
            }
            drive(qts, path, n, !!(before[n / 32] & BIT(n % 32)));
        }
    }
    qtest_writel(qts, base + OUT_DATA(4), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, base + OUT_DATA(4)), ==, 0xffff);
    qtest_writel(qts, base + OUT_DATA(4), 0);
}

static void test_bank_layout(void)
{
    QTestState *qts = qtest_init(MACHINE);

    bank_layout(qts, GPIO0, GPIO0_PATH, 66);
    bank_layout(qts, WKUP_GPIO0, WKUP_GPIO0_PATH, 89);
    qtest_quit(qts);
}

/*
 * set/clear by writing 1s lets several processes drive their own
 * outputs without a critical section (TRM 12.1.2.1.1). Process A owns
 * GPIO0_1, B owns GPIO0_2. A read-modify-write of OUT_DATA01 by A with
 * B's SET_DATA01 in between loses B's change (why TI offers set/clear);
 * SET_DATA / CLR_DATA writes of both, interleaved, keep each one's.
 */
static void test_setclr_no_lock(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint32_t a = BIT(1), b = BIT(2);
    uint32_t v;

    qtest_writel(qts, GPIO0 + DIR(0), ~(a | b));
    /* read-modify-write: A reads, B sets its pin, A writes back */
    v = qtest_readl(qts, GPIO0 + OUT_DATA(0));
    qtest_writel(qts, GPIO0 + SET_DATA(0), b);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + IN_DATA(0)) & b, ==, b);
    qtest_writel(qts, GPIO0 + OUT_DATA(0), v | a);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + OUT_DATA(0)) & (a | b), ==, a);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + IN_DATA(0)) & (a | b), ==, a);

    /* set/clear: no read, each write touches only its own bit */
    qtest_writel(qts, GPIO0 + CLR_DATA(0), a | b);
    qtest_writel(qts, GPIO0 + SET_DATA(0), a);         /* A */
    qtest_writel(qts, GPIO0 + SET_DATA(0), b);         /* B */
    qtest_writel(qts, GPIO0 + CLR_DATA(0), a);         /* A */
    g_assert_cmphex(qtest_readl(qts, GPIO0 + OUT_DATA(0)) & (a | b), ==, b);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + IN_DATA(0)) & (a | b), ==, b);
    qtest_writel(qts, GPIO0 + SET_DATA(0), a);         /* A */
    qtest_writel(qts, GPIO0 + CLR_DATA(0), b);         /* B */
    g_assert_cmphex(qtest_readl(qts, GPIO0 + OUT_DATA(0)) & (a | b), ==, a);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + IN_DATA(0)) & (a | b), ==, a);
    qtest_quit(qts);
}

/*
 * OUT_DATA reads the output drive state, IN_DATA the pin (TRM
 * 12.1.2.1.1), so software can run GPIO0_20 as an open-drain line: OUT 0,
 * DIR 0 pulls the line low, DIR 1 releases it to the other device.
 * on an input OUT_DATA keeps what software wrote, which may differ
 * from the pin an external device drives (TRM 12.1.2.3.2).
 */
static void test_wired_logic(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const unsigned n = 20;
    const uint32_t m = BIT(n);

    /* the other device holds the line high; GPIO0_20 released (input) */
    qtest_writel(qts, GPIO0 + CLR_DATA(0), m);
    drive(qts, GPIO0_PATH, n, 1);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + OUT_DATA(0)) & m, ==, 0);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + IN_DATA(0)) & m, ==, m);
    /* GPIO0_20 pulls it low */
    qtest_writel(qts, GPIO0 + DIR(0), ~m);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + IN_DATA(0)) & m, ==, 0);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + OUT_DATA(0)) & m, ==, 0);
    /* released again: the line is the other device's */
    qtest_writel(qts, GPIO0 + DIR(0), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + IN_DATA(0)) & m, ==, m);
    drive(qts, GPIO0_PATH, n, 0);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + IN_DATA(0)) & m, ==, 0);

    /* input, pin low; software sets OUT: OUT 1, pin still 0 */
    qtest_writel(qts, GPIO0 + SET_DATA(0), m);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + OUT_DATA(0)) & m, ==, m);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + SET_DATA(0)) & m, ==, m);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + CLR_DATA(0)) & m, ==, m);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + IN_DATA(0)) & m, ==, 0);
    /* the external device changes the pin: OUT keeps software's value */
    drive(qts, GPIO0_PATH, n, 1);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + IN_DATA(0)) & m, ==, m);
    qtest_writel(qts, GPIO0 + OUT_DATA(0), 0);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + OUT_DATA(0)) & m, ==, 0);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + IN_DATA(0)) & m, ==, m);
    qtest_quit(qts);
}

/*
 * TI's example (TRM 12.1.2.3.2): GP8 is bit 8 of the 01
 * registers. DIR01 = 0 makes it an output; SET_DATA01 = 100h drives it
 * high, CLR_DATA01 = 100h low; so does OUT_DATA01 read, bit 8 changed,
 * written back. The pin seen on GPIO0's pin-8 out-line and in IN_DATA01.
 */
static void test_gp8_example(void)
{
    QTestState *qts = qtest_init(MACHINE);
    const uint32_t gp8 = 0x100;
    uint32_t v;

    qtest_irq_intercept_out(qts, GPIO0_PATH);
    qtest_writel(qts, GPIO0 + DIR(0), 0);
    g_assert_false(qtest_get_irq(qts, 8));

    /* high: SET_DATA01 = 100h */
    qtest_writel(qts, GPIO0 + SET_DATA(0), gp8);
    g_assert_true(qtest_get_irq(qts, 8));
    g_assert_cmphex(qtest_readl(qts, GPIO0 + IN_DATA(0)), ==, gp8);
    /* low: CLR_DATA01 = 100h */
    qtest_writel(qts, GPIO0 + CLR_DATA(0), gp8);
    g_assert_false(qtest_get_irq(qts, 8));
    g_assert_cmphex(qtest_readl(qts, GPIO0 + IN_DATA(0)), ==, 0);
    /* high: read OUT_DATA01, bit 8 to 1, write back */
    qtest_writel(qts, GPIO0 + SET_DATA(0), BIT(3));
    v = qtest_readl(qts, GPIO0 + OUT_DATA(0));
    qtest_writel(qts, GPIO0 + OUT_DATA(0), v | gp8);
    g_assert_true(qtest_get_irq(qts, 8));
    g_assert_true(qtest_get_irq(qts, 3));
    g_assert_cmphex(qtest_readl(qts, GPIO0 + IN_DATA(0)), ==, gp8 | BIT(3));
    /* low: read OUT_DATA01, bit 8 to 0, write back */
    v = qtest_readl(qts, GPIO0 + OUT_DATA(0));
    qtest_writel(qts, GPIO0 + OUT_DATA(0), v & ~gp8);
    g_assert_false(qtest_get_irq(qts, 8));
    g_assert_true(qtest_get_irq(qts, 3));
    g_assert_cmphex(qtest_readl(qts, GPIO0 + IN_DATA(0)), ==, BIT(3));
    /* writing 0s to SET_DATA01 / CLR_DATA01 leaves GP8 as it is */
    qtest_writel(qts, GPIO0 + SET_DATA(0), 0);
    qtest_writel(qts, GPIO0 + CLR_DATA(0), 0);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + OUT_DATA(0)), ==, BIT(3));
    qtest_quit(qts);
}

/*
 * TI's example (TRM 12.1.2.3.3.2): GPIO0_19 is in bank 1, so its
 * interrupt needs BINTEN[1]; BINTEN[0] alone does not do. Bank 1 of
 * GPIO0 is GPIOMUX_INTRTR0 input 146 (appendix).
 */
static void test_gpio0_19_bank1(void)
{
    char *log;
    QTestState *qts = start_traced(&log);
    const uint32_t m = BIT(19);

    qtest_writel(qts, GPIO0 + SET_RIS_TRIG(0), m);
    qtest_writel(qts, GPIO0 + BINTEN, BIT(0));
    drive(qts, GPIO0_PATH, 19, 1);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + INTSTAT(0)), ==, m);
    g_assert_cmpint(count_in(log, GPIO0_DEV " bank 1 irq pulse"), ==, 0);
    g_assert_cmpint(count_in(log, GPIO0_DEV " bank 0 irq pulse"), ==, 0);
    g_assert_cmpint(count_in(log, MAIN_ROUTER " input 146 level 1"), ==, 0);
    qtest_writel(qts, GPIO0 + INTSTAT(0), m);
    drive(qts, GPIO0_PATH, 19, 0);

    qtest_writel(qts, GPIO0 + BINTEN, BIT(1));
    drive(qts, GPIO0_PATH, 19, 1);
    g_assert_cmphex(qtest_readl(qts, GPIO0 + INTSTAT(0)), ==, m);
    g_assert_cmpint(count_in(log, GPIO0_DEV " bank 1 irq pulse"), ==, 1);
    g_assert_cmpint(count_in(log, GPIO0_DEV " bank 0 irq pulse"), ==, 0);
    g_assert_cmpint(count_in(log, MAIN_ROUTER " input 146 level 1"), ==, 1);
    g_assert_cmpint(count_in(log, MAIN_ROUTER " input 145 level 1"), ==, 0);
    stop_traced(qts, log);
}

/*
 * WKUP_GPIOu per-pin interrupts 84-143 are not pinned out (TRM
 * 12.1.2.1.2): an event of WKUP_GPIO0_84 or _87 (87 has a ball, data
 * sheet) reaches the bank 5 interrupt (WKUP_GPIOMUX_INTRTR0 input 108)
 * and no per-pin input; WKUP_GPIO0_83's per-pin interrupt does leave.
 * the per-pin interrupt pulses on every occurrence of its edge with
 * INTSTAT never cleared (12.1.2.3.3.3 note).
 */
static void test_wkup_pin_irq_84(void)
{
    char *log;
    QTestState *qts = start_traced(&log);
    const unsigned pins[] = { 83, 84, 87 };

    for (int i = 0; i < ARRAY_SIZE(pins); i++) {
        qtest_writel(qts, WKUP_GPIO0 + SET_RIS_TRIG(2), BIT(pins[i] % 32));
    }
    qtest_writel(qts, WKUP_GPIO0 + BINTEN, BIT(5));

    /* 83: per-pin pulse at its input, twice with INTSTAT left set */
    drive(qts, WKUP_GPIO0_PATH, 83, 1);
    drive(qts, WKUP_GPIO0_PATH, 83, 0);
    drive(qts, WKUP_GPIO0_PATH, 83, 1);
    g_assert_cmphex(qtest_readl(qts, WKUP_GPIO0 + INTSTAT(2)), ==,
                    BIT(83 % 32));
    g_assert_cmpint(count_in(log, WKUP_ROUTER " input 83 level 1"), ==, 2);
    g_assert_cmpint(count_in(log, WKUP_ROUTER " input 108 level 1"), >=, 1);
    qtest_writel(qts, WKUP_GPIO0 + INTSTAT(2), 0xffffffff);

    /* 84, 87: the event latches and reaches bank 5, no per-pin input */
    for (int i = 1; i < ARRAY_SIZE(pins); i++) {
        unsigned n = pins[i];
        int bank5 = count_in(log, WKUP_ROUTER " input 108 level 1");

        drive(qts, WKUP_GPIO0_PATH, n, 1);
        g_assert_cmphex(qtest_readl(qts, WKUP_GPIO0 + INTSTAT(2)), ==,
                        BIT(n % 32));
        g_assert_cmpint(count_in(log, WKUP_ROUTER " input 108 level 1"), ==,
                        bank5 + 1);
        g_assert_cmpint(count_fmt(log, WKUP_ROUTER " input %u level", n),
                        ==, 0);
        qtest_writel(qts, WKUP_GPIO0 + INTSTAT(2), 0xffffffff);
    }
    stop_traced(qts, log);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-gpio-doc-behav/bank-layout", test_bank_layout);
    qtest_add_func("/j784s4-gpio-doc-behav/setclr-no-lock",
                   test_setclr_no_lock);
    qtest_add_func("/j784s4-gpio-doc-behav/wired-logic", test_wired_logic);
    qtest_add_func("/j784s4-gpio-doc-behav/gp8-example", test_gp8_example);
    qtest_add_func("/j784s4-gpio-doc-behav/gpio0-19-bank1",
                   test_gpio0_19_bank1);
    qtest_add_func("/j784s4-gpio-doc-behav/wkup-pin-irq-84",
                   test_wkup_pin_irq_84);
    return g_test_run();
}
