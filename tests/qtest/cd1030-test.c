/*
 * QTest: the NXP CD1030 switch detection interface (hw/gpio/cd1030.c),
 * added to the Rico example board (docs/config/j7/rico.cfg) on main_spi0
 * chip select 2, its INT_B wired to main_gpio0 29.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Every frame is 32 bits: the McSPI sends four 8-bit words with chip
 * select held (FORCE), MSB first. The answer shifted out in a frame is
 * the answer to the previous command (CD1030 data sheet Rev. 7.0, 8.9).
 *
 * Cases:
 *  - por: the first answer is the SG switch status with FAULT STATUS and
 *    INTflg (8.9.29); SPI check answers 0x00123456; the fault status
 *    shows POR, cleared once read; the wetting current level registers
 *    carry no flags, SP register 1 does; INT_B released by an answer
 *    carrying INTflg (8.6).
 *  - regs: every configuration register's power-on value (tables 10-39).
 *  - input: closed switches in the SG and SP status words, INT_B low on
 *    a change; interrupt enable 0 keeps INT_B high; the AMUX channel
 *    reads 0, SG and SP alike (table 41).
 *  - pulse: INT_B out = pulse: a 100 us low pulse; the interrupt request
 *    command pulses INT_B and sets no INTflg (8.9.31).
 *  - polarity: an SP input's switch-to-battery/ground change interrupts
 *    (8.9.2).
 *  - reset-cmd: the reset command puts the registers back as a POR does,
 *    FAULT STATUS, INTflg and POR set (8.9.32).
 *  - bad-frame: a frame that is not 32 bits, or an unlisted address,
 *    sets SPI error (table 45).
 *  - lpm: low-power mode, woken by chip select (SPI wake) and by an
 *    input whose wake-up enable is set (8.9.27).
 *  - daisy: a 64-bit frame passes the first 32 bits through and takes
 *    the last 32 as the command (figure 17).
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define CFG                 "docs/config/j7/rico.cfg"
#define SWDET               "/machine/peripheral/cd1030"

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

/* main_gpio0 bank 0-1 IN_DATA: INT_B on pin 29 */
#define GPIO0_IN_DATA0      0x00600020ULL
#define INT_B_BIT           (1u << 29)

/* commands: address << 25 | write << 24 | data */
#define RD(a)               ((uint32_t)(a) << 25)
#define WR(a, d)            (((uint32_t)(a) << 25) | (1u << 24) | (d))
#define SPI_CHECK           RD(0x00)
#define DEVCFG              0x01
#define TRI_SG              0x03
#define WET_SP0             0x04
#define WET_SG2             0x07
#define WET_SP1             0x08
#define IE_SP               0x0d
#define IE_SG               0x0e
#define AMUX                0x1d
#define ENTER_LPM           WR(0x1c, 0)
#define STATUS_SP           RD(0x1e)
#define STATUS_SG           RD(0x1f)
#define FAULT_STATUS        RD(0x21)
#define INT_REQUEST         WR(0x23, 0)
#define RESET_CMD           WR(0x24, 0)

#define FS                  (1u << 23)
#define INTFLG              (1u << 22)
#define ST_SP               0x3c000000u     /* SP switch status answer */
#define ST                  0x3e000000u     /* SG switch status answer */
#define FAULTS              0x42000000u     /* fault status answer */
#define POR                 (1u << 0)
#define SPI_WAKE            (1u << 1)
#define SPI_ERROR           (1u << 10)

static QTestState *start(void)
{
    QTestState *qts = qtest_initf("-readconfig " CFG " "
                                  "-machine pad-electrical=off "
                                  "-global ti-mcspi.bit-timing=off "
                                  "-device cd1030,id=cd1030,"
                                  "bus=main_spi0,cs=2 "
                                  "-device gpio-wire,"
                                  "from=" SWDET ":int-b:0,"
                                  "to=/machine/soc/main-gpio0:29");

    qtest_writel(qts, SPI0 + SYSCONFIG, 0x15 | 0x2);
    g_assert_cmphex(qtest_readl(qts, SPI0 + SYSSTATUS), ==, 1);
    qtest_writel(qts, SPI0 + MODULCTRL, 0x1);       /* single, master */
    qtest_writel(qts, SPI0 + CHCONF, CONF);
    return qts;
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

static void set_sp(QTestState *qts, int n, int level)
{
    qtest_set_irq_in(qts, SWDET, "sp", n, level);
}

/* started, the power-on flags read and cleared; the next answer: status */
static QTestState *fresh(void)
{
    QTestState *qts = start();

    g_assert_cmphex(frame(qts, FAULT_STATUS), ==, ST | FS | INTFLG);
    g_assert_cmphex(frame(qts, STATUS_SG), ==, FAULTS | POR);
    g_assert_true(int_b(qts));
    return qts;
}

static void test_por(void)
{
    QTestState *qts = start();

    g_assert_cmphex(frame(qts, SPI_CHECK), ==, ST | FS | INTFLG);
    g_assert_true(int_b(qts));
    g_assert_cmphex(frame(qts, RD(WET_SP0)), ==, 0x00123456);
    /* no flags on wetting current level SP 0, FAULT STATUS still set */
    g_assert_cmphex(frame(qts, RD(WET_SP1)), ==, 0x08db6db6);
    g_assert_cmphex(frame(qts, FAULT_STATUS), ==, 0x10000db6 | FS);
    g_assert_cmphex(frame(qts, RD(DEVCFG)), ==, FAULTS | POR);
    g_assert_cmphex(frame(qts, STATUS_SP), ==, 0x02008fff);
    g_assert_cmphex(frame(qts, FAULT_STATUS), ==, ST_SP);
    g_assert_cmphex(frame(qts, SPI_CHECK), ==, FAULTS);
    g_assert_cmphex(frame(qts, SPI_CHECK), ==, 0x00123456);
    qtest_quit(qts);
}

static void test_regs(void)
{
    static const struct {
        uint8_t addr;
        uint32_t por;
    } regs[] = {
        { 0x01, 0x008fff }, { 0x02, 0x000fff }, { 0x03, 0x1fffff },
        { 0x04, 0xdb6db6 }, { 0x05, 0xdb6db6 }, { 0x06, 0xdb6db6 },
        { 0x07, 0x006db6 }, { 0x08, 0x000db6 }, { 0x0b, 0 }, { 0x0c, 0 },
        { 0x0d, 0x000fff }, { 0x0e, 0x1fffff }, { 0x0f, 0x00000f },
        { 0x10, 0x000fff }, { 0x11, 0x1fffff }, { 0x12, 0 }, { 0x13, 0 },
        { 0x14, 0 }, { 0x15, 0 }, { 0x16, 0 }, { 0x17, 0 }, { 0x18, 0 },
        { 0x19, 0 }, { 0x1a, 0 }, { 0x1b, 0 }, { 0x1d, 0 },
    };
    QTestState *qts = fresh();
    int n = ARRAY_SIZE(regs);

    g_assert_cmphex(frame(qts, RD(regs[0].addr)), ==, ST);
    for (int i = 1; i <= n; i++) {
        uint32_t next = i < n ? RD(regs[i].addr) : SPI_CHECK;

        g_assert_cmphex(frame(qts, next), ==,
                        RD(regs[i - 1].addr) | regs[i - 1].por);
    }
    /* every register written all ones reads back its writable bits */
    g_assert_cmphex(frame(qts, WR(DEVCFG, 0xffffff)), ==, 0x00123456);
    g_assert_cmphex(frame(qts, WR(WET_SG2, 0xffffff)), ==, 0x0303ffff);
    g_assert_cmphex(frame(qts, WR(AMUX, 0xffffff)), ==, 0x0f007fff);
    g_assert_cmphex(frame(qts, SPI_CHECK), ==, 0x3b00007f);
    qtest_quit(qts);
}

static void test_input(void)
{
    QTestState *qts = fresh();

    set_sg(qts, 20, 1);
    g_assert_false(int_b(qts));
    g_assert_cmphex(frame(qts, WR(IE_SG, 0)), ==, ST | INTFLG | (1u << 20));
    g_assert_true(int_b(qts));

    /* interrupt enable 0: the input reads, INT_B stays high */
    set_sg(qts, 4, 1);
    g_assert_true(int_b(qts));
    set_sp(qts, 11, 1);
    g_assert_false(int_b(qts));
    g_assert_cmphex(frame(qts, STATUS_SP), ==, 0x1d000000 | INTFLG);
    g_assert_true(int_b(qts));
    g_assert_cmphex(frame(qts, WR(AMUX, 33)), ==, ST_SP | (1u << 11));

    /* the AMUX on channel 33 (SP11): SP11 reads 0 */
    g_assert_cmphex(frame(qts, STATUS_SP), ==, 0x3b000021);
    g_assert_cmphex(frame(qts, WR(AMUX, 21)), ==, ST_SP);

    /* the AMUX on channel 21 (SG20): SG20 reads 0 */
    g_assert_cmphex(frame(qts, STATUS_SG), ==, 0x3b000015);
    g_assert_cmphex(frame(qts, STATUS_SP), ==, ST | (1u << 4));
    g_assert_cmphex(frame(qts, SPI_CHECK), ==, ST_SP | (1u << 11));
    qtest_quit(qts);
}

static void test_pulse(void)
{
    QTestState *qts = fresh();

    g_assert_cmphex(frame(qts, WR(DEVCFG, 0x4fff)), ==, ST);
    g_assert_cmphex(frame(qts, INT_REQUEST), ==, 0x03004fff);
    g_assert_false(int_b(qts));
    qtest_clock_step(qts, 99000);
    g_assert_false(int_b(qts));
    qtest_clock_step(qts, 1000);
    g_assert_true(int_b(qts));
    g_assert_cmphex(frame(qts, STATUS_SP), ==, 0x47000000);

    /* an input change in pulse mode: a pulse, INTflg kept */
    set_sp(qts, 0, 1);
    g_assert_false(int_b(qts));
    qtest_clock_step(qts, 100000);
    g_assert_true(int_b(qts));
    g_assert_cmphex(frame(qts, SPI_CHECK), ==, ST_SP | INTFLG | 1);
    qtest_quit(qts);
}

static void test_polarity(void)
{
    QTestState *qts = fresh();

    g_assert_cmphex(frame(qts, WR(IE_SP, 0)), ==, ST);
    g_assert_true(int_b(qts));
    g_assert_cmphex(frame(qts, WR(DEVCFG, 0x8ffe)), ==, 0x1b000000);
    g_assert_false(int_b(qts));
    g_assert_cmphex(frame(qts, SPI_CHECK), ==, 0x03008ffe | INTFLG);
    g_assert_true(int_b(qts));
    qtest_quit(qts);
}

static void test_reset_cmd(void)
{
    QTestState *qts = fresh();

    g_assert_cmphex(frame(qts, WR(TRI_SG, 0)), ==, ST);
    g_assert_cmphex(frame(qts, RD(TRI_SG)), ==, 0x07000000);
    g_assert_cmphex(frame(qts, RESET_CMD), ==, 0x06000000);
    g_assert_false(int_b(qts));
    g_assert_cmphex(frame(qts, RD(TRI_SG)), ==, ST | FS | INTFLG);
    g_assert_true(int_b(qts));
    g_assert_cmphex(frame(qts, FAULT_STATUS), ==, 0x06000000 | FS | 0x1fffff);
    g_assert_cmphex(frame(qts, SPI_CHECK), ==, FAULTS | POR);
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

    /* address 0x09 is not listed: SPI error, its own byte answered */
    g_assert_cmphex(frame(qts, RD(0x09)), ==, 0x00123456);
    g_assert_false(int_b(qts));
    g_assert_cmphex(frame(qts, FAULT_STATUS), ==, 0x12000000 | FS | INTFLG);
    g_assert_cmphex(frame(qts, SPI_CHECK), ==, FAULTS | SPI_ERROR);
    qtest_quit(qts);
}

static void test_lpm(void)
{
    QTestState *qts = fresh();

    g_assert_cmphex(frame(qts, ENTER_LPM), ==, ST);
    g_assert_true(int_b(qts));
    /* chip select wakes it: the SG status answer, SPI wake flagged */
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
    g_assert_cmphex(frame(qts, STATUS_SG), ==, 0x00123456);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/cd1030/por", test_por);
    qtest_add_func("/cd1030/regs", test_regs);
    qtest_add_func("/cd1030/input", test_input);
    qtest_add_func("/cd1030/pulse", test_pulse);
    qtest_add_func("/cd1030/polarity", test_polarity);
    qtest_add_func("/cd1030/reset-cmd", test_reset_cmd);
    qtest_add_func("/cd1030/bad-frame", test_bad_frame);
    qtest_add_func("/cd1030/lpm", test_lpm);
    qtest_add_func("/cd1030/daisy", test_daisy);
    return g_test_run();
}
