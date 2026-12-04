/*
 * QTest: the NXP MC33972 switch detection interface (hw/gpio/mc33972.c),
 * added to the Rico example board (docs/config/j7/rico.cfg) on main_spi0
 * chip select 2, its INT on main_gpio0 29 by a gpio-wire.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Every frame is 24 bits: the McSPI sends three 8-bit words with chip
 * select held (FORCE), MSB first. SO carries the switch status latched
 * on the falling edge of CS (MC33972 data sheet Rev. 20, Table 17).
 *
 * Cases:
 *  - por: no switch closed reads 0, INT high, WAKE low (Normal mode).
 *  - input: closed switches read 1 (SG in bits 13-0, SP in 21-14); a
 *    change on a wake-up / interrupt enabled input pulls INT low, the INT
 *    flag (bit 22) shows it, the rising edge of CS releases INT.
 *  - wake-cmds: wake-up / interrupt SP and SG commands (Table 7) at 0
 *    keep INT high; the reset command (Table 14) enables them again.
 *  - analog: the analog command (Table 11/12) makes the selected input
 *    read 0, SG and SP channels; reset deselects it.
 *  - store-only: settings, metallic, wetting timer, tri-state and
 *    calibration commands (Tables 6, 8, 9, 10, 13) leave SO and INT as
 *    they were (their effect is analog).
 *  - int-in-cs: a change while CS is low keeps INT low past CS rising
 *    (Figure 6).
 *  - bad-frame: a 16-bit frame changes nothing.
 *  - chain: a 48-bit frame shifts the first 24 bits out after the status;
 *    the last 24 are the command.
 *  - sleep-int-timer: the sleep command (Table 18) raises WAKE; the
 *    interrupt timer (Table 19) ends it with INT low.
 *  - sleep-scan: in Sleep an input is read at the scan timer (Table 20):
 *    a change gives INT and Normal mode then, not before; a change on a
 *    disabled input does not.
 *  - sleep-wake: falling edges of CS and of the WAKE input end Sleep
 *    with no interrupt.
 *  - currents: the sgN/spN-current-ua properties follow the tri-state,
 *    metallic (Table 8), settings (Table 6) and analog (Table 11) bits:
 *    16 mA / 2.0 mA wetting / sustain both ways.
 *
 * The MC33975 variant (MC33975 data sheet Rev 12.0, 08/2023):
 *  - mc33975/rst-flag: SO bit 22 is the reset flag (Table 17): 1 in the
 *    first frame after power-on and after the reset command, cleared by
 *    the rising edge of CS; an interrupt does not set it.
 *  - mc33975/currents: as currents, with 32 mA / 4.0 mA pull-up (switch-
 *    to-ground, analog) and 16 mA / 2.0 mA pull-down (switch-to-battery).
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define CFG                 "docs/config/j7/rico.cfg"
#define MSDI                "/machine/peripheral/msdi"

/* main_spi0, McSPI, channel 2 */
#define SPI0                0x02100000ULL
#define SYSCONFIG           0x110
#define SYSSTATUS           0x114
#define MODULCTRL           0x128
#define CH                  2
#define CHCONF              (0x12c + 0x14 * CH)
#define CHSTAT              (0x130 + 0x14 * CH)
#define CHCTRL              (0x134 + 0x14 * CH)
#define TXR                 (0x138 + 0x14 * CH)
#define RXR                 (0x13c + 0x14 * CH)
#define CHCONF_WL8          (7u << 7)
#define CHCONF_EPOL         (1u << 6)
#define CHCONF_DPE1         (1u << 17)
#define CHCONF_IS           (1u << 18)
#define CHCONF_FORCE        (1u << 20)
#define CHSTAT_RXS          (1u << 0)
#define CHSTAT_TXS          (1u << 1)
#define CONF                (CHCONF_WL8 | CHCONF_EPOL | CHCONF_IS | \
                             CHCONF_DPE1)

/* main_gpio0 bank 0-1 IN_DATA: INT on pin 29 */
#define GPIO0_IN_DATA0      0x00600020ULL
#define INT_BIT             (1u << 29)

#define CMD(c, d)           (((uint32_t)(c) << 16) | (d))
#define STATUS              CMD(0x00, 0)
#define SETTINGS(d)         CMD(0x01, d)
#define WAKE_SP(d)          CMD(0x02, d)
#define WAKE_SG(d)          CMD(0x03, d)
#define METALLIC_SP(d)      CMD(0x04, d)
#define METALLIC_SG(d)      CMD(0x05, d)
#define ANALOG(d)           CMD(0x06, d)
#define TIMER_SP(d)         CMD(0x07, d)
#define TIMER_SG(d)         CMD(0x08, d)
#define TRI_SP(d)           CMD(0x09, d)
#define TRI_SG(d)           CMD(0x0a, d)
#define CALIBRATION         CMD(0x0b, 0)
#define SLEEP(i, s)         CMD(0x0c, ((i) << 3) | (s))
#define RESET_CMD           CMD(0x7f, 0)

#define INT_FLG             (1u << 22)
#define SG(n)               (1u << (n))
#define SP(n)               (1u << (14 + (n)))

#define MS                  1000000LL

static QTestState *start_dev(const char *type)
{
    QTestState *qts = qtest_initf("-readconfig " CFG " "
                                  "-machine pad-electrical=off "
                                  "-global ti-mcspi.bit-timing=off "
                                  "-device %s,id=msdi,bus=main_spi0,cs=2 "
                                  "-device gpio-wire,from=" MSDI ":int:0,"
                                  "to=/machine/soc/main-gpio0:29", type);

    qtest_irq_intercept_out_named(qts, MSDI, "wake");
    qtest_writel(qts, SPI0 + SYSCONFIG, 0x15 | 0x2);
    g_assert_cmphex(qtest_readl(qts, SPI0 + SYSSTATUS), ==, 1);
    qtest_writel(qts, SPI0 + MODULCTRL, 0x1);       /* single, master */
    qtest_writel(qts, SPI0 + CHCONF, CONF);
    return qts;
}

static QTestState *start(void)
{
    return start_dev("mc33972");
}

static void cs_low(QTestState *qts)
{
    qtest_writel(qts, SPI0 + CHCONF, CONF | CHCONF_FORCE);
    qtest_writel(qts, SPI0 + CHCTRL, 1);
}

static void cs_high(QTestState *qts)
{
    qtest_writel(qts, SPI0 + CHCTRL, 0);
    qtest_writel(qts, SPI0 + CHCONF, CONF);
}

static uint8_t byte(QTestState *qts, uint8_t tx)
{
    g_assert_true(qtest_readl(qts, SPI0 + CHSTAT) & CHSTAT_TXS);
    qtest_writel(qts, SPI0 + TXR, tx);
    g_assert_true(qtest_readl(qts, SPI0 + CHSTAT) & CHSTAT_RXS);
    return qtest_readl(qts, SPI0 + RXR);
}

/* one frame of n bytes (MSB first) out, the n bytes in back */
static uint64_t xfer(QTestState *qts, uint64_t tx, int n)
{
    uint64_t rx = 0;

    cs_low(qts);
    for (int i = n - 1; i >= 0; i--) {
        rx = rx << 8 | byte(qts, tx >> (8 * i));
    }
    cs_high(qts);
    return rx;
}

/* one 24-bit frame: the command out, the status latched at CS fall back */
static uint32_t frame(QTestState *qts, uint32_t cmd)
{
    return xfer(qts, cmd, 3);
}

static bool int_pin(QTestState *qts)
{
    return qtest_readl(qts, GPIO0_IN_DATA0) & INT_BIT;
}

static bool wake_pin(QTestState *qts)
{
    return qtest_get_irq(qts, 0);
}

static void set_sg(QTestState *qts, int n, int level)
{
    qtest_set_irq_in(qts, MSDI, "sg", n, level);
}

static void set_sp(QTestState *qts, int n, int level)
{
    qtest_set_irq_in(qts, MSDI, "sp", n, level);
}

static void test_por(void)
{
    QTestState *qts = start();

    g_assert_true(int_pin(qts));
    g_assert_false(wake_pin(qts));
    g_assert_cmphex(frame(qts, STATUS), ==, 0);
    g_assert_true(int_pin(qts));
    qtest_quit(qts);
}

static void test_input(void)
{
    QTestState *qts = start();

    set_sg(qts, 0, 1);
    g_assert_false(int_pin(qts));
    set_sp(qts, 7, 1);
    g_assert_cmphex(frame(qts, STATUS), ==, INT_FLG | SG(0) | SP(7));
    g_assert_true(int_pin(qts));
    g_assert_cmphex(frame(qts, STATUS), ==, SG(0) | SP(7));

    /* opening is a change of state too */
    set_sg(qts, 0, 0);
    g_assert_false(int_pin(qts));
    g_assert_cmphex(frame(qts, STATUS), ==, INT_FLG | SP(7));
    g_assert_true(int_pin(qts));
    qtest_quit(qts);
}

static void test_wake_cmds(void)
{
    QTestState *qts = start();

    g_assert_cmphex(frame(qts, WAKE_SG(0x3ffe)), ==, 0);
    g_assert_cmphex(frame(qts, WAKE_SP(0x7f)), ==, 0);
    set_sg(qts, 0, 1);
    set_sp(qts, 7, 1);
    g_assert_true(int_pin(qts));
    set_sg(qts, 1, 1);
    g_assert_false(int_pin(qts));
    g_assert_cmphex(frame(qts, STATUS), ==,
                    INT_FLG | SG(0) | SG(1) | SP(7));
    set_sp(qts, 6, 1);
    g_assert_false(int_pin(qts));
    g_assert_cmphex(frame(qts, RESET_CMD), ==,
                    INT_FLG | SG(0) | SG(1) | SP(6) | SP(7));
    g_assert_true(int_pin(qts));

    /* reset: every input a wake-up / interrupt input again */
    set_sg(qts, 0, 0);
    g_assert_false(int_pin(qts));
    g_assert_cmphex(frame(qts, STATUS), ==,
                    INT_FLG | SG(1) | SP(6) | SP(7));
    set_sp(qts, 7, 0);
    g_assert_false(int_pin(qts));
    qtest_quit(qts);
}

static void test_analog(void)
{
    QTestState *qts = start();

    set_sg(qts, 3, 1);
    set_sp(qts, 0, 1);
    frame(qts, STATUS);
    /* current 16 mA (bit 6), channel 00100 = SG3 */
    g_assert_cmphex(frame(qts, ANALOG(0x40 | 0x04)), ==, SG(3) | SP(0));
    g_assert_cmphex(frame(qts, ANALOG(0x0f)), ==, SP(0));
    /* channel 01111 = SP0 */
    g_assert_cmphex(frame(qts, ANALOG(0x16)), ==, SG(3));
    /* channel 10110 = SP7 (open anyway) */
    g_assert_cmphex(frame(qts, ANALOG(0)), ==, SG(3) | SP(0));
    g_assert_cmphex(frame(qts, ANALOG(0x0e)), ==, SG(3) | SP(0));
    /* channel 01110 = SG13 */
    set_sg(qts, 13, 1);
    g_assert_cmphex(frame(qts, RESET_CMD), ==,
                    INT_FLG | SG(3) | SP(0));
    g_assert_cmphex(frame(qts, STATUS), ==, SG(3) | SG(13) | SP(0));
    qtest_quit(qts);
}

static void test_store_only(void)
{
    static const uint32_t cmds[] = {
        SETTINGS(0), METALLIC_SP(0), METALLIC_SG(0), TIMER_SP(0),
        TIMER_SG(0), TRI_SP(0), TRI_SG(0), CALIBRATION, CMD(0x55, 0xffff),
    };
    QTestState *qts = start();

    set_sg(qts, 5, 1);
    set_sp(qts, 2, 1);
    frame(qts, STATUS);
    for (size_t i = 0; i < ARRAY_SIZE(cmds); i++) {
        g_assert_cmphex(frame(qts, cmds[i]), ==, SG(5) | SP(2));
        g_assert_true(int_pin(qts));
        g_assert_false(wake_pin(qts));
    }
    /* inputs still interrupt */
    set_sp(qts, 2, 0);
    g_assert_false(int_pin(qts));
    qtest_quit(qts);
}

static void test_int_in_cs(void)
{
    QTestState *qts = start();

    cs_low(qts);
    g_assert_cmphex(byte(qts, 0), ==, 0);
    set_sg(qts, 9, 1);
    g_assert_false(int_pin(qts));
    g_assert_cmphex(byte(qts, 0), ==, 0);
    g_assert_cmphex(byte(qts, 0), ==, 0);
    cs_high(qts);
    /* the change came while CS was low: INT stays low */
    g_assert_false(int_pin(qts));
    g_assert_cmphex(frame(qts, STATUS), ==, INT_FLG | SG(9));
    g_assert_true(int_pin(qts));
    qtest_quit(qts);
}

static void test_bad_frame(void)
{
    QTestState *qts = start();

    /* 16 bits of wake-up SG = 0: dropped */
    g_assert_cmphex(xfer(qts, 0x0300, 2), ==, 0);
    set_sg(qts, 2, 1);
    g_assert_false(int_pin(qts));
    g_assert_cmphex(frame(qts, STATUS), ==, INT_FLG | SG(2));
    qtest_quit(qts);
}

static void test_chain(void)
{
    QTestState *qts = start();
    uint64_t rx;

    set_sg(qts, 1, 1);
    frame(qts, STATUS);
    /* first 24 bits: wake-up SG = 0 (for the next device), then status */
    rx = xfer(qts, (uint64_t)WAKE_SG(0) << 24 | STATUS, 6);
    g_assert_cmphex(rx >> 24, ==, SG(1));
    g_assert_cmphex(rx & 0xffffff, ==, WAKE_SG(0));
    /* the last 24 bits were the command: wake-up SG is unchanged */
    set_sg(qts, 4, 1);
    g_assert_false(int_pin(qts));
    frame(qts, STATUS);
    /* and the other way round: wake-up SG = 0 acts */
    xfer(qts, (uint64_t)STATUS << 24 | WAKE_SG(0), 6);
    set_sg(qts, 6, 1);
    g_assert_true(int_pin(qts));
    qtest_quit(qts);
}

static void test_sleep_int_timer(void)
{
    QTestState *qts = start();

    /* interrupt timer 000 = 32 ms, scan timer 000 = no scan */
    g_assert_cmphex(frame(qts, SLEEP(0, 0)), ==, 0);
    g_assert_true(wake_pin(qts));
    g_assert_true(int_pin(qts));
    qtest_clock_step(qts, 32 * MS - 1);
    g_assert_true(wake_pin(qts));
    g_assert_true(int_pin(qts));
    qtest_clock_step(qts, 1);
    g_assert_false(wake_pin(qts));
    g_assert_false(int_pin(qts));
    g_assert_cmphex(frame(qts, STATUS), ==, INT_FLG);
    g_assert_true(int_pin(qts));
    /* the timers stop in Normal mode */
    qtest_clock_step(qts, 100 * MS);
    g_assert_true(int_pin(qts));

    /* 011 = 256 ms */
    frame(qts, SLEEP(3, 0));
    qtest_clock_step(qts, 255 * MS);
    g_assert_true(wake_pin(qts));
    qtest_clock_step(qts, 1 * MS);
    g_assert_false(wake_pin(qts));
    g_assert_false(int_pin(qts));

    /* 111: no interrupt wake-up */
    frame(qts, SLEEP(7, 0));
    qtest_clock_step(qts, 3000 * MS);
    g_assert_true(wake_pin(qts));
    g_assert_true(int_pin(qts));
    qtest_quit(qts);
}

static void test_sleep_scan(void)
{
    QTestState *qts = start();

    frame(qts, WAKE_SG(0x3ffe));
    /* no interrupt timer, scan 011 = 4 ms */
    frame(qts, SLEEP(7, 3));
    g_assert_true(wake_pin(qts));
    qtest_clock_step(qts, 1 * MS);
    /* SG0 is not a wake-up input: two scans pass */
    set_sg(qts, 0, 1);
    qtest_clock_step(qts, 8 * MS);
    g_assert_true(wake_pin(qts));
    g_assert_true(int_pin(qts));
    /* SG1 is: read at the next scan (at 12 ms) */
    set_sg(qts, 1, 1);
    g_assert_true(wake_pin(qts));
    g_assert_true(int_pin(qts));
    qtest_clock_step(qts, 3 * MS - 1);
    g_assert_true(wake_pin(qts));
    qtest_clock_step(qts, 1);
    g_assert_false(wake_pin(qts));
    g_assert_false(int_pin(qts));
    g_assert_cmphex(frame(qts, STATUS), ==, INT_FLG | SG(0) | SG(1));

    /* a change and back between two scans is not seen */
    frame(qts, SLEEP(7, 1));
    set_sg(qts, 1, 0);
    set_sg(qts, 1, 1);
    qtest_clock_step(qts, 5 * MS);
    g_assert_true(wake_pin(qts));
    g_assert_true(int_pin(qts));
    qtest_quit(qts);
}

static void test_sleep_wake(void)
{
    QTestState *qts = start();

    frame(qts, SLEEP(7, 0));
    g_assert_true(wake_pin(qts));
    /* CS falling: Normal mode, no interrupt */
    g_assert_cmphex(frame(qts, STATUS), ==, 0);
    g_assert_false(wake_pin(qts));
    g_assert_true(int_pin(qts));

    frame(qts, SLEEP(7, 0));
    g_assert_true(wake_pin(qts));
    qtest_set_irq_in(qts, MSDI, "wake-in", 0, 0);
    g_assert_false(wake_pin(qts));
    g_assert_true(int_pin(qts));
    qtest_set_irq_in(qts, MSDI, "wake-in", 0, 1);

    /* registers kept through Sleep: SG0 disabled stays disabled */
    frame(qts, WAKE_SG(0x3ffe));
    frame(qts, SLEEP(7, 0));
    frame(qts, STATUS);
    set_sg(qts, 0, 1);
    g_assert_true(int_pin(qts));
    qtest_quit(qts);
}

static int64_t current(QTestState *qts, const char *prop)
{
    QDict *rsp = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                           "{ 'path': %s, 'property': %s } }", MSDI, prop);
    int64_t ua;

    g_assert(qdict_haskey(rsp, "return"));
    ua = qdict_get_int(rsp, "return");
    qobject_unref(rsp);
    return ua;
}

static void check_currents(const char *type, int64_t wet_up, int64_t sus_up)
{
    QTestState *qts = start_dev(type);

    /* power-on: every input tri-state */
    g_assert_cmpint(current(qts, "sg0-current-ua"), ==, 0);
    g_assert_cmpint(current(qts, "sp0-current-ua"), ==, 0);
    frame(qts, TRI_SG(0));
    frame(qts, TRI_SP(0));
    /* metallic on: wetting; SP switch-to-battery sinks 16 mA */
    g_assert_cmpint(current(qts, "sg0-current-ua"), ==, wet_up);
    g_assert_cmpint(current(qts, "sg13-current-ua"), ==, wet_up);
    g_assert_cmpint(current(qts, "sp0-current-ua"), ==, -16000);
    g_assert_cmpint(current(qts, "sp7-current-ua"), ==, -16000);
    /* metallic off: sustain */
    frame(qts, METALLIC_SG(0x3ffe));
    g_assert_cmpint(current(qts, "sg0-current-ua"), ==, sus_up);
    g_assert_cmpint(current(qts, "sg1-current-ua"), ==, wet_up);
    frame(qts, METALLIC_SP(0x00fe));
    g_assert_cmpint(current(qts, "sp0-current-ua"), ==, -2000);
    g_assert_cmpint(current(qts, "sp1-current-ua"), ==, -16000);
    /* SP switch-to-ground: a pull-up like SG */
    frame(qts, SETTINGS(0));
    g_assert_cmpint(current(qts, "sp0-current-ua"), ==, sus_up);
    g_assert_cmpint(current(qts, "sp1-current-ua"), ==, wet_up);
    /* tri-state wins over metallic */
    frame(qts, TRI_SG(0x0001));
    g_assert_cmpint(current(qts, "sg0-current-ua"), ==, 0);
    /* analog select SG0 (00001): bits 6-5 give the pull-up */
    frame(qts, ANALOG(0x40 | 0x01));
    g_assert_cmpint(current(qts, "sg0-current-ua"), ==, wet_up);
    frame(qts, ANALOG(0x20 | 0x01));
    g_assert_cmpint(current(qts, "sg0-current-ua"), ==, sus_up);
    frame(qts, ANALOG(0x60 | 0x01));
    g_assert_cmpint(current(qts, "sg0-current-ua"), ==, 0);
    frame(qts, ANALOG(0x00 | 0x01));
    g_assert_cmpint(current(qts, "sg0-current-ua"), ==, 0);
    /* analog select SP0 (01111) set to switch-to-battery: a pull-up */
    frame(qts, SETTINGS(0xff));
    frame(qts, ANALOG(0x40 | 0x0f));
    g_assert_cmpint(current(qts, "sp0-current-ua"), ==, wet_up);
    g_assert_cmpint(current(qts, "sp1-current-ua"), ==, -16000);
    /* reset: all tri-state again */
    frame(qts, RESET_CMD);
    g_assert_cmpint(current(qts, "sg1-current-ua"), ==, 0);
    g_assert_cmpint(current(qts, "sp1-current-ua"), ==, 0);
    qtest_quit(qts);
}

static void test_currents(void)
{
    check_currents("mc33972", 16000, 2000);
}

static void test_mc33975_currents(void)
{
    check_currents("mc33975", 32000, 4000);
}

static void test_mc33975_rst_flag(void)
{
    QTestState *qts = start_dev("mc33975");

    /* power-on sets it, the first frame's CS rise clears it */
    g_assert_cmphex(frame(qts, STATUS), ==, INT_FLG);
    g_assert_cmphex(frame(qts, STATUS), ==, 0);
    /* an interrupt pulls INT low but leaves bit 22 at 0 */
    set_sg(qts, 3, 1);
    g_assert_false(int_pin(qts));
    g_assert_cmphex(frame(qts, STATUS), ==, SG(3));
    g_assert_true(int_pin(qts));
    /* the reset command sets it for the next frame */
    g_assert_cmphex(frame(qts, RESET_CMD), ==, SG(3));
    g_assert_cmphex(frame(qts, STATUS), ==, INT_FLG | SG(3));
    g_assert_cmphex(frame(qts, STATUS), ==, SG(3));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/mc33972/por", test_por);
    qtest_add_func("/mc33972/input", test_input);
    qtest_add_func("/mc33972/wake-cmds", test_wake_cmds);
    qtest_add_func("/mc33972/analog", test_analog);
    qtest_add_func("/mc33972/store-only", test_store_only);
    qtest_add_func("/mc33972/int-in-cs", test_int_in_cs);
    qtest_add_func("/mc33972/bad-frame", test_bad_frame);
    qtest_add_func("/mc33972/chain", test_chain);
    qtest_add_func("/mc33972/sleep-int-timer", test_sleep_int_timer);
    qtest_add_func("/mc33972/sleep-scan", test_sleep_scan);
    qtest_add_func("/mc33972/sleep-wake", test_sleep_wake);
    qtest_add_func("/mc33972/currents", test_currents);
    qtest_add_func("/mc33975/rst-flag", test_mc33975_rst_flag);
    qtest_add_func("/mc33975/currents", test_mc33975_currents);
    return g_test_run();
}
