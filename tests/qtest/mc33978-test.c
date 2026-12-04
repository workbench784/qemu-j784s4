/*
 * QTest: the NXP MC33978 switch detection interface (hw/gpio/mc33978.c)
 * on the Rico example board, docs/config/j7/rico.cfg: main_spi0 chip
 * select 1, INT_B on main_gpio0 31.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Every frame is 32 bits: the McSPI sends four 8-bit words with chip
 * select held (FORCE), MSB first. The answer shifted out in a frame is
 * the answer to the previous command (MC33978 data sheet Rev. 10, 9.9).
 *
 * Cases:
 *  - por: the first answer is the switch status with FAULT STATUS and
 *    INTflg (9.10.27); SPI check answers 0x00123456; the fault status
 *    shows POR, cleared once read; the device configuration's power-on
 *    value; INT_B released by an answer carrying INTflg (9.7).
 *  - input: a closed switch in the status word, INT_B low on its change;
 *    interrupt enable 0 keeps INT_B high; the AMUX channel reads 0.
 *  - pulse: INT_B out = pulse: a 100 us low pulse; the interrupt request
 *    command pulses INT_B and sets no INTflg (9.10.29).
 *  - reset-cmd: the reset command puts the registers back (9.10.30).
 *  - bad-frame: a frame that is not 32 bits sets SPI error (9.9).
 *  - lpm: low-power mode, woken by chip select (SPI wake) and by an
 *    input whose wake-up enable is set (9.10.25).
 *  - daisy: a 64-bit frame passes the first 32 bits through and takes
 *    the last 32 as the command (9.9, daisy chain).
 *  - mc34978: an MC34978 added on chip select 2 (the same data sheet;
 *    the part differs only in temperature range) answers the power-on
 *    sequence and the switch status as the MC33978, and every register
 *    address 0x00-0x24 reads back the same as on the MC33978.
 *  - fields: the MC33978's Aconfig bits, interrupt timer and registers
 *    0x18-0x1b take writes.
 *  - cd1020: the variant mc33cd1020 (NXP CD1020 data sheet Rev. 5),
 *    added on chip select 2: every configuration register's power-on
 *    value (CD1020 tables 6-33); device configuration bits 9-8 (table 7)
 *    and low-power mode configuration bits 7-4 (table 19) unused, read
 *    0; addresses 0x18-0x1b absent (table 4): an SPI error (table 35).
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define CFG                 "docs/config/j7/rico.cfg"
#define SWDET               "/machine/peripheral/swdet"

/* main_spi0, McSPI, channel 1 */
#define SPI0                0x02100000ULL
#define SYSCONFIG           0x110
#define SYSSTATUS           0x114
#define MODULCTRL           0x128
static int ch = 1;                          /* chip select */
#define CH                  ch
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

/* main_gpio0 bank 0-1 IN_DATA: INT_B on pin 31 */
#define GPIO0_IN_DATA0      0x00600020ULL
#define INT_B_BIT           (1u << 31)

/* commands: address << 25 | write << 24 | data */
#define RD(a)               ((uint32_t)(a) << 25)
#define WR(a, d)            (((uint32_t)(a) << 25) | (1u << 24) | (d))
#define SPI_CHECK           RD(0x00)
#define DEVCFG              0x01
#define TRI_SG              0x03
#define IE_SG               0x0e
#define AMUX                0x1d
#define ENTER_LPM           WR(0x1c, 0)
#define SWITCH_STATUS       RD(0x1f)
#define FAULT_STATUS        RD(0x21)
#define INT_REQUEST         WR(0x23, 0)
#define RESET_CMD           WR(0x24, 0)

#define FS                  (1u << 23)
#define INTFLG              (1u << 22)
#define ST                  0x3e000000u     /* switch status answer */
#define FAULTS              0x42000000u     /* fault status answer */
#define POR                 (1u << 0)
#define SPI_WAKE            (1u << 1)
#define SPI_ERROR           (1u << 10)

static QTestState *start_with(const char *extra)
{
    QTestState *qts = qtest_initf("-readconfig " CFG " "
                                  "-machine pad-electrical=off "
                                  "-global ti-mcspi.bit-timing=off %s",
                                  extra);

    qtest_writel(qts, SPI0 + SYSCONFIG, 0x15 | 0x2);
    g_assert_cmphex(qtest_readl(qts, SPI0 + SYSSTATUS), ==, 1);
    qtest_writel(qts, SPI0 + MODULCTRL, 0x1);       /* single, master */
    ch = 1;
    qtest_writel(qts, SPI0 + CHCONF, CONF);
    return qts;
}

static QTestState *start(void)
{
    ch = 1;
    return start_with("");
}

/* one frame of n bytes, chip select held; the bytes read back in rx */
static void xfer(QTestState *qts, const uint8_t *tx, uint8_t *rx, int n)
{
    qtest_writel(qts, SPI0 + CHCONF, CONF | CHCONF_FORCE);
    qtest_writel(qts, SPI0 + CHCTRL, 1);
    for (int i = 0; i < n; i++) {
        g_assert_true(qtest_readl(qts, SPI0 + CHSTAT) & CHSTAT_TXS);
        qtest_writel(qts, SPI0 + TXR, tx[i]);
        g_assert_true(qtest_readl(qts, SPI0 + CHSTAT) & CHSTAT_RXS);
        rx[i] = qtest_readl(qts, SPI0 + RXR);
    }
    qtest_writel(qts, SPI0 + CHCTRL, 0);
    qtest_writel(qts, SPI0 + CHCONF, CONF);         /* chip select off */
}

/* one 32-bit frame: the command out, the answer to the last one back */
static uint32_t frame(QTestState *qts, uint32_t cmd)
{
    uint8_t tx[4], rx[4];

    for (int i = 0; i < 4; i++) {
        tx[i] = cmd >> (24 - 8 * i);
    }
    xfer(qts, tx, rx, 4);
    return (uint32_t)rx[0] << 24 | rx[1] << 16 | rx[2] << 8 | rx[3];
}

static bool int_b(QTestState *qts)
{
    return qtest_readl(qts, GPIO0_IN_DATA0) & INT_B_BIT;
}

static void set_sg(QTestState *qts, int n, int level)
{
    qtest_set_irq_in(qts, SWDET, "sg", n, level);
}

/* started, the power-on flags read and cleared; the next answer: status */
static QTestState *fresh(void)
{
    QTestState *qts = start();

    g_assert_cmphex(frame(qts, FAULT_STATUS), ==, ST | FS | INTFLG);
    g_assert_cmphex(frame(qts, SWITCH_STATUS), ==, FAULTS | POR);
    g_assert_true(int_b(qts));
    return qts;
}

static void test_por(void)
{
    QTestState *qts = start();

    g_assert_cmphex(frame(qts, SPI_CHECK), ==, ST | FS | INTFLG);
    g_assert_true(int_b(qts));
    g_assert_cmphex(frame(qts, FAULT_STATUS), ==, 0x00123456);
    g_assert_cmphex(frame(qts, RD(DEVCFG)), ==, FAULTS | POR);
    g_assert_cmphex(frame(qts, SWITCH_STATUS), ==, 0x020008ff);
    g_assert_cmphex(frame(qts, FAULT_STATUS), ==, ST);
    g_assert_cmphex(frame(qts, SPI_CHECK), ==, FAULTS);
    g_assert_cmphex(frame(qts, SPI_CHECK), ==, 0x00123456);
    qtest_quit(qts);
}

static void test_input(void)
{
    QTestState *qts = fresh();

    set_sg(qts, 3, 1);
    g_assert_false(int_b(qts));
    g_assert_cmphex(frame(qts, WR(IE_SG, 0)), ==, ST | INTFLG | (1u << 3));
    g_assert_true(int_b(qts));

    /* interrupt enable 0: the input reads, INT_B stays high */
    set_sg(qts, 4, 1);
    g_assert_true(int_b(qts));
    g_assert_cmphex(frame(qts, WR(AMUX, 4)), ==, 0x1d000000);

    /* the AMUX on channel 4 (SG3): SG3 reads 0 */
    g_assert_cmphex(frame(qts, SWITCH_STATUS), ==, 0x3b000004);
    g_assert_cmphex(frame(qts, SWITCH_STATUS), ==, ST | (1u << 4));
    qtest_quit(qts);
}

static void test_pulse(void)
{
    QTestState *qts = fresh();

    g_assert_cmphex(frame(qts, WR(DEVCFG, 0x0cff)), ==, ST);
    g_assert_cmphex(frame(qts, INT_REQUEST), ==, 0x03000cff);
    g_assert_false(int_b(qts));
    qtest_clock_step(qts, 99000);
    g_assert_false(int_b(qts));
    qtest_clock_step(qts, 1000);
    g_assert_true(int_b(qts));
    g_assert_cmphex(frame(qts, SWITCH_STATUS), ==, 0x47000000);

    /* an input change in pulse mode: a pulse, INTflg kept */
    qtest_set_irq_in(qts, SWDET, "sp", 0, 1);
    g_assert_false(int_b(qts));
    qtest_clock_step(qts, 100000);
    g_assert_true(int_b(qts));
    g_assert_cmphex(frame(qts, SWITCH_STATUS), ==, ST | INTFLG | (1u << 14));
    qtest_quit(qts);
}

static void test_reset_cmd(void)
{
    QTestState *qts = fresh();

    g_assert_cmphex(frame(qts, WR(TRI_SG, 0)), ==, ST);
    g_assert_cmphex(frame(qts, RD(TRI_SG)), ==, 0x07000000);
    g_assert_cmphex(frame(qts, RESET_CMD), ==, 0x06000000);
    g_assert_cmphex(frame(qts, RD(TRI_SG)), ==, ST);
    g_assert_cmphex(frame(qts, SPI_CHECK), ==, 0x06003fff);
    qtest_quit(qts);
}

static void test_bad_frame(void)
{
    QTestState *qts = fresh();
    uint8_t tx[3] = { 0x02, 0x00, 0x00 }, rx[3];

    xfer(qts, tx, rx, 3);
    g_assert_false(int_b(qts));
    g_assert_cmphex(frame(qts, FAULT_STATUS), ==, ST | FS | INTFLG);
    g_assert_true(int_b(qts));
    g_assert_cmphex(frame(qts, SPI_CHECK), ==, FAULTS | SPI_ERROR);
    qtest_quit(qts);
}

static void test_lpm(void)
{
    QTestState *qts = fresh();

    g_assert_cmphex(frame(qts, ENTER_LPM), ==, ST);
    g_assert_true(int_b(qts));
    /* chip select wakes it: the status answer, SPI wake flagged */
    g_assert_cmphex(frame(qts, FAULT_STATUS), ==, ST | FS | INTFLG);
    g_assert_cmphex(frame(qts, ENTER_LPM), ==, FAULTS | SPI_WAKE);

    /* a closed switch with its wake-up enable set wakes it */
    set_sg(qts, 0, 1);
    g_assert_false(int_b(qts));
    g_assert_cmphex(frame(qts, SPI_CHECK), ==, ST | FS | INTFLG | 1);
    g_assert_true(int_b(qts));
    qtest_quit(qts);
}

static void test_daisy(void)
{
    QTestState *qts = fresh();
    uint8_t tx[8] = { 0xde, 0xad, 0xbe, 0xef, 0x00, 0x00, 0x00, 0x00 };
    uint8_t rx[8];
    static const uint8_t want[8] = { 0x3e, 0, 0, 0, 0xde, 0xad, 0xbe, 0xef };

    xfer(qts, tx, rx, 8);
    for (int i = 0; i < 8; i++) {
        g_assert_cmphex(rx[i], ==, want[i]);
    }
    g_assert_cmphex(frame(qts, SWITCH_STATUS), ==, 0x00123456);
    qtest_quit(qts);
}

/* talk on McSPI channel n from now on */
static void use_cs(QTestState *qts, int n)
{
    ch = n;
    qtest_writel(qts, SPI0 + CHCONF, CONF);
}

/*
 * The answers to reading addresses 0x00-0x24 in turn, then the fault
 * status those reads left (an address that is no register sets SPI
 * error), read and so cleared: ans[0..0x26].
 */
#define NANS                0x27

static void read_all(QTestState *qts, uint32_t *ans)
{
    frame(qts, RD(0x00));
    for (int a = 1; a <= 0x24; a++) {
        ans[a - 1] = frame(qts, RD(a));
    }
    ans[0x24] = frame(qts, FAULT_STATUS);
    ans[0x25] = frame(qts, SPI_CHECK);
    ans[0x26] = frame(qts, SPI_CHECK);
}

static void test_mc34978(void)
{
    QTestState *qts = start_with("-device mc34978,bus=main_spi0,cs=2,"
                                 "id=swdet2");
    uint32_t want[NANS], got[NANS];

    /* the MC33978 on chip select 1: power-on flags cleared, then all */
    g_assert_cmphex(frame(qts, FAULT_STATUS), ==, ST | FS | INTFLG);
    g_assert_cmphex(frame(qts, SWITCH_STATUS), ==, FAULTS | POR);
    read_all(qts, want);

    /* the MC34978 on chip select 2: the same power-on sequence */
    use_cs(qts, 2);
    g_assert_cmphex(frame(qts, SPI_CHECK), ==, ST | FS | INTFLG);
    g_assert_cmphex(frame(qts, FAULT_STATUS), ==, 0x00123456);
    g_assert_cmphex(frame(qts, RD(DEVCFG)), ==, FAULTS | POR);
    g_assert_cmphex(frame(qts, SWITCH_STATUS), ==, 0x020008ff);
    g_assert_cmphex(frame(qts, FAULT_STATUS), ==, ST);
    g_assert_cmphex(frame(qts, SPI_CHECK), ==, FAULTS);
    read_all(qts, got);
    for (int a = 0; a < NANS; a++) {
        g_assert_cmphex(got[a], ==, want[a]);
    }

    /* read switch status: SG3 and SP0 closed on the MC34978 only */
    frame(qts, SPI_CHECK);
    qtest_set_irq_in(qts, "/machine/peripheral/swdet2", "sg", 3, 1);
    qtest_set_irq_in(qts, "/machine/peripheral/swdet2", "sp", 0, 1);
    g_assert_cmphex(frame(qts, SWITCH_STATUS), ==, 0x00123456);
    g_assert_cmphex(frame(qts, SPI_CHECK), ==,
                    ST | INTFLG | (1u << 14) | (1u << 3));
    use_cs(qts, 1);
    frame(qts, SWITCH_STATUS);
    g_assert_cmphex(frame(qts, SPI_CHECK), ==, ST);
    qtest_quit(qts);
}

/* write all ones to a register; the answer: the bits it keeps */
static void check_mask(QTestState *qts, int addr, uint32_t keep)
{
    g_assert_cmphex(frame(qts, WR(addr, 0xffffff)), ==, ST);
    g_assert_cmphex(frame(qts, SWITCH_STATUS), ==, WR(addr, keep));
}

static void test_fields(void)
{
    QTestState *qts = fresh();

    check_mask(qts, DEVCFG, 0x3fff);
    check_mask(qts, 0x0f, 0xff);
    for (int a = 0x18; a <= 0x1b; a++) {
        check_mask(qts, a, a & 1 ? 0x3fff : 0xff);
    }
    g_assert_cmphex(frame(qts, FAULT_STATUS), ==, ST);
    g_assert_cmphex(frame(qts, SPI_CHECK), ==, FAULTS);
    qtest_quit(qts);
}

static void test_cd1020(void)
{
    static const struct {
        uint8_t addr;
        uint32_t por;
    } regs[] = {
        { 0x01, 0x0008ff }, { 0x02, 0xff }, { 0x03, 0x3fff },
        { 0x04, 0xdb6db6 }, { 0x05, 0xdb6db6 }, { 0x06, 0x036db6 },
        { 0x0b, 0 }, { 0x0c, 0 }, { 0x0d, 0xff }, { 0x0e, 0x3fff },
        { 0x0f, 0x0f }, { 0x10, 0xff }, { 0x11, 0x3fff },
        { 0x12, 0 }, { 0x13, 0 }, { 0x14, 0 }, { 0x15, 0 },
        { 0x16, 0 }, { 0x17, 0 }, { 0x1d, 0 },
    };
    QTestState *qts;
    uint32_t expect;

    qts = start_with("-device mc33cd1020,bus=main_spi0,cs=2,id=cd");
    use_cs(qts, 2);
    g_assert_cmphex(frame(qts, FAULT_STATUS), ==, ST | FS | INTFLG);
    g_assert_cmphex(frame(qts, SWITCH_STATUS), ==, FAULTS | POR);
    expect = ST;
    for (size_t i = 0; i < ARRAY_SIZE(regs); i++) {
        g_assert_cmphex(frame(qts, RD(regs[i].addr)), ==, expect);
        expect = RD(regs[i].addr) | regs[i].por;
    }
    g_assert_cmphex(frame(qts, SWITCH_STATUS), ==, expect);

    /* the unused fields */
    check_mask(qts, DEVCFG, 0x3cff);
    check_mask(qts, 0x0f, 0x0f);

    /* no slow polling or wake-up debounce registers */
    for (int a = 0x18; a <= 0x1b; a++) {
        g_assert_cmphex(frame(qts, WR(a, 0xff)), ==, ST);
        g_assert_cmphex(frame(qts, FAULT_STATUS), ==,
                        WR(a, 0) | FS | INTFLG);
        g_assert_cmphex(frame(qts, SPI_CHECK), ==, FAULTS | SPI_ERROR);
        g_assert_cmphex(frame(qts, RD(a)), ==, 0x00123456);
        g_assert_cmphex(frame(qts, FAULT_STATUS), ==,
                        RD(a) | FS | INTFLG);
        g_assert_cmphex(frame(qts, SWITCH_STATUS), ==, FAULTS | SPI_ERROR);
    }
    g_assert_cmphex(frame(qts, SPI_CHECK), ==, ST);
    qtest_quit(qts);
    ch = 1;
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/mc33978/por", test_por);
    qtest_add_func("/mc33978/input", test_input);
    qtest_add_func("/mc33978/pulse", test_pulse);
    qtest_add_func("/mc33978/reset-cmd", test_reset_cmd);
    qtest_add_func("/mc33978/bad-frame", test_bad_frame);
    qtest_add_func("/mc33978/lpm", test_lpm);
    qtest_add_func("/mc33978/daisy", test_daisy);
    qtest_add_func("/mc33978/mc34978", test_mc34978);
    qtest_add_func("/mc33978/fields", test_fields);
    qtest_add_func("/mc33978/cd1020", test_cd1020);
    return g_test_run();
}
