/*
 * QTests: the j784s4-evm timers' and RTIs' clocks follow TISCI and the
 * CTRL_MMR timer and RTI clock selects, and the selects read back a TISCI
 * parent change; the clock engine: driver clock rates and
 * parents follow the PLL registers and the CTRL_MMR selects and dividers
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "j784s4-tisci.h"

#define TIMER(n)        (0x02400000ULL + (n) * 0x10000)
#define MCU_TIMER0      0x40400000ULL
#define TCLR            0x38
#define TCRR            0x3c
#define TCLR_ST         1
#define RTI0            0x02200000ULL
#define RTIDWDCTRL      0x90
#define RTIDWDPRLD      0x94
#define RTIDWDCNTR      0xa0
#define CTRL_MMR0       0x00100000ULL
#define MCU_CTRL_MMR0   0x40f00000ULL
#define CLKSEL(n)       (0x8100 + 4 * (n))
#define WWD_CLKSEL(n)   (0x8380 + 4 * (n))
#define MCU_RTI_CLKSEL(n) (0x8180 + 4 * (n))
#define AFS_SRC_EN      (1U << 23)
#define MS              1000000LL

/* Ticks in 1 ms at @hz, +-1 (the ptimer's period is rounded). */
static void check_ms(QTestState *qts, uint64_t timer, uint32_t from,
                     uint32_t hz)
{
    uint32_t got;

    qtest_clock_step(qts, MS);
    got = qtest_readl(qts, timer + TCRR) - from;
    g_assert_cmpuint(got, >=, hz / 1000 - 1);
    g_assert_cmpuint(got, <=, hz / 1000 + 1);
}

static void test_tisci_parent(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    uint32_t c, cnt;

    /* main_timer2 (99): 19.2 MHz, then 12.5 MHz (parent 6) while counting */
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 99, 2), ==, 19200000);
    qtest_writel(qts, TIMER(2) + TCRR, 0);
    qtest_writel(qts, TIMER(2) + TCLR, TCLR_ST);
    check_ms(qts, TIMER(2), 0, 19200000);
    c = qtest_readl(qts, TIMER(2) + TCRR);
    g_assert_true(tisci_set_parent(qts, 99, 2, 6));
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 99, 2), ==, 12500000);
    check_ms(qts, TIMER(2), c, 12500000);
    /* the firmware sets TIMER2_CLKSEL: parent 6 is value 3 (CLK_12M_RC) */
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + CLKSEL(2)), ==, 3);
    /* an external pin (parent 4, HFOSC1, 0 Hz): logged, the rate stays */
    c = qtest_readl(qts, TIMER(2) + TCRR);
    g_assert_true(tisci_set_parent(qts, 99, 2, 4));
    check_ms(qts, TIMER(2), c, 12500000);
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + CLKSEL(2)), ==, 1);

    /*
     * An odd timer's select is its _VD mux (TIMER1: 422), mapped: parent 10
     * (CLK_12M_RC) is value 3, parent 3 (MAIN_PLL2_HSDIV6) value 10. A
     * parent change of its TCLK mux (98/2) is no select: unchanged.
     */
    g_assert_true(tisci_set_parent(qts, 422, 0, 10));
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + CLKSEL(1)), ==, 3);
    g_assert_true(tisci_set_parent(qts, 422, 0, 3));
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + CLKSEL(1)), ==, 10);
    g_assert_true(tisci_set_parent(qts, 98, 2, 4));
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + CLKSEL(1)), ==, 10);
    /* TIMER17: the other bits (AFS_SRC_EN) stay */
    qtest_writel(qts, CTRL_MMR0 + CLKSEL(17), AFS_SRC_EN);
    g_assert_true(tisci_set_parent(qts, 430, 0, 10));
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + CLKSEL(17)), ==,
                    AFS_SRC_EN | 3);
    /* MCU: MCU_TIMER0 (35/2) parent 10 is 7; MCU_TIMER1's _VD 417 is 1+v */
    g_assert_true(tisci_set_parent(qts, 35, 2, 10));
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + CLKSEL(0)), ==, 7);
    g_assert_true(tisci_set_parent(qts, 417, 0, 8));
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + CLKSEL(1)), ==, 7);
    /* RTI15 (360) is WWD15, RTI32 (365) WWD32 at 0x8600; MCU_RTI1 (368) */
    g_assert_true(tisci_set_parent(qts, 360, 0, 3));
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + WWD_CLKSEL(15)), ==, 2);
    g_assert_true(tisci_set_parent(qts, 365, 0, 2));
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + 0x8600), ==, 1);
    g_assert_true(tisci_set_parent(qts, 368, 0, 4));
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + MCU_RTI_CLKSEL(1)), ==,
                    3);

    /* RTI0 (348): 19.2 MHz at reset; parent 4 (RCOSC_32K) as Linux sets */
    g_assert_true(tisci_set_parent(qts, 348, 0, 4));
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 348, 0), ==, 32000);
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + WWD_CLKSEL(0)), ==, 3);
    qtest_writel(qts, RTI0 + RTIDWDPRLD, 0xfff);
    qtest_writel(qts, RTI0 + RTIDWDCTRL, 0xa98559da);
    cnt = qtest_readl(qts, RTI0 + RTIDWDCNTR);
    qtest_clock_step(qts, 100 * MS);
    g_assert_cmpuint(cnt - qtest_readl(qts, RTI0 + RTIDWDCNTR), >=, 3199);
    g_assert_cmpuint(cnt - qtest_readl(qts, RTI0 + RTIDWDCNTR), <=, 3201);
    qtest_quit(qts);
}

static void test_ctrlmmr_clksel(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    uint32_t c;

    /* Partition 2's lock keys (not modelled: logged, harmless) */
    qtest_writel(qts, CTRL_MMR0 + 0x9008, 0x68ef3490);
    qtest_writel(qts, CTRL_MMR0 + 0x900c, 0xd172bc5a);
    /* main_timer1: TIMER1_CLKSEL 3 = CLK_12M_RC, TISCI 422 parent 10 */
    qtest_writel(qts, TIMER(1) + TCLR, TCLR_ST);
    check_ms(qts, TIMER(1), 0, 19200000);
    c = qtest_readl(qts, TIMER(1) + TCRR);
    qtest_writel(qts, CTRL_MMR0 + CLKSEL(1), 3);
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + CLKSEL(1)), ==, 3);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 422, 0), ==, 10);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 422, 0), ==, 12500000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 98, 2), ==, 12500000);
    check_ms(qts, TIMER(1), c, 12500000);
    /* main_timer0: value 7 = LFXOSC, 32768 Hz, TISCI 97 parent 10 */
    qtest_writel(qts, CTRL_MMR0 + CLKSEL(0), 7);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 97, 2), ==, 10);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 97, 2), ==, 32768);
    /* mcu_timer0: MCU_TIMER0_CLKSEL 7 = CLK_32K */
    qtest_writel(qts, MCU_CTRL_MMR0 + CLKSEL(0), 7);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 35, 2), ==, 32000);
    qtest_writel(qts, MCU_TIMER0 + TCLR, TCLR_ST);
    qtest_clock_step(qts, 100 * MS);
    c = qtest_readl(qts, MCU_TIMER0 + TCRR);
    g_assert_cmpuint(c, >=, 3199);
    g_assert_cmpuint(c, <=, 3201);
    /* main_timer16 with AFS_SRC_EN: logged, the rate stays */
    qtest_writel(qts, CTRL_MMR0 + CLKSEL(16), (1U << 23) | 3);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 113, 2), ==, 19200000);
    qtest_writel(qts, CTRL_MMR0 + CLKSEL(16), 3);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 113, 2), ==, 12500000);
    /* RTI selects: WWD7_CLKSEL 3 = CLK_32K (355 parent 4), MCU_RTI0 1 */
    qtest_writel(qts, CTRL_MMR0 + WWD_CLKSEL(7), 3);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 355, 0), ==, 4);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 355, 0), ==, 32000);
    qtest_writel(qts, MCU_CTRL_MMR0 + MCU_RTI_CLKSEL(0), 1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 367, 0), ==, 2);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 367, 0), ==, 32768);
    /* MCU_RTI0 has four values: 4 is logged, the parent stays */
    qtest_writel(qts, MCU_CTRL_MMR0 + MCU_RTI_CLKSEL(0), 4);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 367, 0), ==, 2);
    qtest_quit(qts);
}

/*
 * The clock engine. Expected rates: TI TISCI 12.02.03 pll_data defaults
 * (MAIN PLL0 2000 MHz VCO, M2 2; MAIN PLL1 1920 MHz; MAIN PLL3 2500 MHz;
 * MCU PLL0 2000 MHz) and TRM Table 5-35's fixed dividers; select and
 * divider resets from the register workbook, sheet 77.
 */
#define MAIN_PLL0           0x00680000ULL
#define MAIN_PLL1           0x00681000ULL
#define GTC                 0x00a90000ULL
#define GTC_CNTFID0         0x20
#define PLL_KICK0           0x10
#define PLL_KICK1           0x14
#define PLL_HSDIV(n)        (0x80 + 4 * (n))
#define USART_CLK_CTRL(n)   (0x81c0 + 4 * (n))
#define USART_CLK_DIV_LD    (1u << 16)
#define EMMC1_CLKSEL        0x80b4
#define MCU_ENET_CLKSEL     0x8050
#define GTC_CLKSEL          0x8030

static void main_pll1_hsdiv0(QTestState *qts, uint32_t div)
{
    qtest_writel(qts, MAIN_PLL1 + PLL_KICK0, 0x68ef3490);
    qtest_writel(qts, MAIN_PLL1 + PLL_KICK1, 0xd172bc5a);
    qtest_writel(qts, MAIN_PLL1 + PLL_HSDIV(0), 0x8000 | (div - 1));
    qtest_writel(qts, MAIN_PLL1 + PLL_KICK0, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL1 + PLL_HSDIV(0)), ==,
                    0x8000 | (div - 1));
}

static void check_reset_rates(QTestState *qts)
{
    uint32_t gtc;

    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 48000000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 270, 2), ==, 96000000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 377, 0), ==, 50000000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 64, 0), ==, 320000000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 63, 0), ==, 333333333);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 141, 4), ==, 192000000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 141, 4), ==, 6);
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + EMMC1_CLKSEL), ==, 1);
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + USART_CLK_CTRL(4)), ==, 3);
    /* MCU_ENET_CLKSEL CPTS_CLKSEL Fh (sheet 76): 63/3 parent 19, SYSCLK0/2 */
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + MCU_ENET_CLKSEL), ==,
                    0xf00);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 63, 3), ==, 19);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 63, 3), ==, 500000000);
    /*
     * GTC: GTC_CLKSEL value v is parent 1 + v. Its reset 0 is MAIN PLL3
     * HSDIV1 (250 MHz); with spl-standin=on (-kernel, tispl=) the DMSC
     * stands in for TI's R5 SPL at reset exit: GTC_CLKSEL 1 (MAIN PLL0
     * HSDIV6), HSDIV6 / 5.
     */
    gtc = qtest_readl(qts, CTRL_MMR0 + GTC_CLKSEL) & 0xf;
    g_assert_cmpuint(gtc, ==, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL0 + PLL_HSDIV(6)), ==, 0x8004);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 61, 0), ==, 1 + gtc);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 61, 0), ==,
                     tisci_get(qts, TISCI_GET_FREQ, 61, 1 + gtc));
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 61, 0), ==, 200000000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 61, 1), ==, 250000000);
    g_assert_cmphex(qtest_readl(qts, GTC + GTC_CNTFID0), ==, 200000000);
}

/*
 * TI's R5 SPL's GTC sequence through TISCI (U-Boot clk-sci: SET_FREQ(0,
 * rate, ULONG_MAX)): SET_CLOCK_PARENT 61/0 -> 2, SET_FREQ 200 MHz picks
 * MAIN PLL0 HSDIV6's divider; not while another clock runs on HSDIV6.
 */
static void test_gtc_tisci(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off,spl-standin=on");
    uint64_t r;

    g_assert_true(tisci_set_parent(qts, 61, 0, 1));
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + GTC_CLKSEL), ==, 0);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 61, 0), ==, 250000000);
    /* MAIN PLL3 HSDIV1 is not reprogrammed (it is not the SPL's parent) */
    g_assert_true(tisci_set_parent(qts, 61, 0, 2));
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + GTC_CLKSEL), ==, 1);
    /* HSDIV6 / 4: 250 MHz, then back to / 5 as the SPL asks */
    g_assert_true(tisci_freq(qts, TISCI_SET_FREQ, 61, 0, 0, 250000000,
                             UINT64_MAX, NULL));
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL0 + PLL_HSDIV(6)), ==, 0x8003);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 61, 0), ==, 250000000);
    g_assert_true(tisci_freq(qts, TISCI_QUERY_FREQ, 61, 0, 0, 200000000,
                             UINT64_MAX, &r));
    g_assert_cmpuint(r, ==, 200000000);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL0 + PLL_HSDIV(6)), ==, 0x8003);
    g_assert_true(tisci_freq(qts, TISCI_SET_FREQ, 61, 0, 0, 200000000,
                             UINT64_MAX, NULL));
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL0 + PLL_HSDIV(6)), ==, 0x8004);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 61, 0), ==, 200000000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 61, 2), ==, 200000000);
    /* nearest in range: 190 MHz in [150, 199] MHz is / 6, 166666666 */
    g_assert_true(tisci_freq(qts, TISCI_QUERY_FREQ, 61, 0, 150000000,
                             190000000, 199000000, &r));
    g_assert_cmpuint(r, ==, 166666666);
    g_assert_false(tisci_freq(qts, TISCI_SET_FREQ, 61, 0, 1, 1, 1, NULL));

    /* CPSW2 CPTS 62/3 on HSDIV6 too, its device on: the divider stays */
    g_assert_true(tisci_set_parent(qts, 62, 3, 5));
    g_assert_true(tisci_set_device(qts, 62, 2));
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 62, 3), ==, 200000000);
    g_assert_false(tisci_freq(qts, TISCI_SET_FREQ, 61, 0, 250000000,
                              250000000, 250000000, NULL));
    g_assert_true(tisci_freq(qts, TISCI_QUERY_FREQ, 61, 0, 0, 250000000,
                             UINT64_MAX, &r));
    g_assert_cmpuint(r, ==, 200000000);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL0 + PLL_HSDIV(6)), ==, 0x8004);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 62, 3), ==, 200000000);
    /* a system reset: the stand-in's state again */
    g_assert_true(tisci_set_parent(qts, 61, 0, 1));
    qtest_system_reset(qts);
    check_reset_rates(qts);
    qtest_quit(qts);
}

static void test_engine(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off,spl-standin=on");

    check_reset_rates(qts);

    /*
     * USART4_CLK_CTRL CLK_DIV 1, loaded by CLK_DIV_LD: MAIN PLL1 HSDIV0
     * 192 MHz / 2
     */
    qtest_writel(qts, CTRL_MMR0 + USART_CLK_CTRL(4), 1);
    qtest_writel(qts, CTRL_MMR0 + USART_CLK_CTRL(4), USART_CLK_DIV_LD | 1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 96000000);
    qtest_writel(qts, CTRL_MMR0 + USART_CLK_CTRL(4), 3);
    qtest_writel(qts, CTRL_MMR0 + USART_CLK_CTRL(4), USART_CLK_DIV_LD | 3);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 48000000);

    /* SET_CLOCK_PARENT 141/4 to 5 (MAIN PLL0 HSDIV2) writes EMMC1_CLKSEL */
    g_assert_true(tisci_set_parent(qts, 141, 4, 5));
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + EMMC1_CLKSEL), ==, 0);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 141, 4), ==, 200000000);
    /* and a register write moves the TISCI parent back */
    qtest_writel(qts, CTRL_MMR0 + EMMC1_CLKSEL, 1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 141, 4), ==, 6);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 141, 4), ==, 192000000);

    /* SET_CLOCK_PARENT 63/3 to 5 (TI's Linux) writes CPTS_CLKSEL 1 */
    g_assert_true(tisci_set_parent(qts, 63, 3, 5));
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + MCU_ENET_CLKSEL), ==,
                    0x100);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 63, 3), ==,
                     tisci_get(qts, TISCI_GET_FREQ, 63, 5));
    /* RMII_CLK_SEL is R/W and leaves the mux; CPTS_CLKSEL 0 is parent 4 */
    qtest_writel(qts, MCU_CTRL_MMR0 + MCU_ENET_CLKSEL, 0x001);
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + MCU_ENET_CLKSEL), ==, 1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 63, 3), ==, 4);
    qtest_writel(qts, MCU_CTRL_MMR0 + MCU_ENET_CLKSEL, 0xf00);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 63, 3), ==, 19);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 63, 3), ==, 500000000);

    /* MAIN PLL1 HSDIV0 /20 through KICK: the UART and I2C clocks halve */
    main_pll1_hsdiv0(qts, 20);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 24000000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 270, 2), ==, 48000000);
    main_pll1_hsdiv0(qts, 10);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 48000000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 270, 2), ==, 96000000);
    qtest_quit(qts);
}

/*
 * PLL bypass and the HSDIV gates (TRM SPRUJ52E 5.4.8.4.1.2.2-3, Table
 * 5-45, Figure 5-19): MAIN PLL1 in bypass gives FREF, 19.2 MHz, on every
 * HSDIV output, so UART FCLK (HSDIV0 / CLK_DIV + 1, 4) is 4.8 MHz and
 * I2C PISYS_CLK (HSDIV0 / 2) 9.6 MHz; PLL_EN clear without bypass gives
 * nothing; BYP_ON_LOCKLOSS with the PLL not locked (PLL_EN clear) FREF;
 * an HSDIV with CLKOUT_EN clear or RESET set gives nothing.
 */
#define PLL_CTRL            0x20
#define CTRL_BYPASS_EN      (1U << 31)
#define CTRL_BYP_LOCKLOSS   (1U << 16)
#define CTRL_PLL_EN         (1U << 15)

static void main_pll1_write(QTestState *qts, uint32_t off, uint32_t v)
{
    qtest_writel(qts, MAIN_PLL1 + PLL_KICK0, 0x68ef3490);
    qtest_writel(qts, MAIN_PLL1 + PLL_KICK1, 0xd172bc5a);
    qtest_writel(qts, MAIN_PLL1 + off, v);
    qtest_writel(qts, MAIN_PLL1 + PLL_KICK0, 0);
}

static void test_pll_bypass(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    uint32_t ctrl = qtest_readl(qts, MAIN_PLL1 + PLL_CTRL);

    /* MAIN PLL1 integer M 100: started, no DSM/DAC (U-Boot clk-k3-pll.c) */
    g_assert_cmphex(ctrl, ==, 0x00018010);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 48000000);

    main_pll1_write(qts, PLL_CTRL, ctrl | CTRL_BYPASS_EN);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 4800000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 270, 2), ==, 9600000);
    main_pll1_write(qts, PLL_CTRL, ctrl);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 48000000);

    /* PLL_EN clear, BYP_ON_LOCKLOSS set: unlocked, so FREF */
    main_pll1_write(qts, PLL_CTRL, ctrl & ~CTRL_PLL_EN);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 4800000);
    /* and without BYP_ON_LOCKLOSS: no clock */
    main_pll1_write(qts, PLL_CTRL, ctrl & ~(CTRL_PLL_EN | CTRL_BYP_LOCKLOSS));
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 0);
    /* enabled again: FREF until the lock window (6.7 us) is over */
    main_pll1_write(qts, PLL_CTRL, ctrl);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 4800000);
    qtest_clock_step(qts, 20 * 1000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 48000000);

    /* HSDIV0 CLKOUT_EN clear, then RESET set: nothing; back again */
    main_pll1_write(qts, PLL_HSDIV(0), 9);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 0);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 270, 2), ==, 0);
    main_pll1_write(qts, PLL_HSDIV(0), 0x80008009);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 0);
    /* in bypass FREF whatever the HSDIV (Table 5-45; my reading of 5-19) */
    main_pll1_write(qts, PLL_CTRL, ctrl | CTRL_BYPASS_EN);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 4800000);
    main_pll1_write(qts, PLL_CTRL, ctrl);
    main_pll1_write(qts, PLL_HSDIV(0), 0x8009);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 48000000);
    qtest_quit(qts);
}

/*
 * CTRL_MMR clock registers of ti-j784s4-clk-regs.c.inc and HFOSC1_CTRL
 * (review F3; TRM 5.1): TI's reset and write mask (register workbook
 * sheet 77), the _PROXY copy at +0x2000, the kick lock. Those no clock
 * engine link names are stubs (LOG_UNIMP on first access); the linked
 * selects' effect is /j784s4-clk/clksel-links.
 */
#define WKUP_MMR        0x43000000ULL
static void test_clk_reg_stubs(void)
{
    static const struct {
        uint64_t addr;
        uint32_t reset, mask;
    } r[] = {
        { CTRL_MMR0 + 0x8000, 0x1d, 0x1ff1f },      /* OBSCLK0_CTRL */
        { CTRL_MMR0 + 0x8004, 0, 0x3 },             /* OBSCLK1_CTRL */
        { CTRL_MMR0 + 0x8010, 0, 0x11 },            /* CLKOUT_CTRL */
        { CTRL_MMR0 + 0x82e0, 0x1f, 0x801f },       /* AUDIO_REFCLK0_CTRL */
        { CTRL_MMR0 + 0x82e4, 0x1f, 0x801f },       /* AUDIO_REFCLK1_CTRL */
        { WKUP_MMR + 0x8000, 0x3, 0x01010f0f }, /* MCU_OBSCLK_CTRL */
        { WKUP_MMR + 0x8100, 0, 0x101 },      /* MAIN_SYSCLK_CTRL */
        { WKUP_MMR + 0x18280, 0x33, 0xfffffff7 }, /* WKUP_CLKGATE */
        { WKUP_MMR + 0x18284, 0x3, 0xffffffff },  /* MCU_CLKGATE */
        { WKUP_MMR + 0x18288, 0x1a0010a0, 0xffffffff },
        { WKUP_MMR + 0x1828c, 0x8, 0xffffffff },
        { WKUP_MMR + 0x18290, 0, 0xffffffff },
        { WKUP_MMR + 0x18294, 0, 0xffffffff },
        { CTRL_MMR0 + 0x803c, 0, 0x1 },             /* EFUSE_CLKSEL */
        { CTRL_MMR0 + 0x8070, 0, 0x103 },           /* PCIE_REFCLK0 */
        { CTRL_MMR0 + 0x8074, 0, 0x103 },
        { CTRL_MMR0 + 0x8078, 0, 0x103 },
        { CTRL_MMR0 + 0x807c, 0, 0x103 },           /* PCIE_REFCLK3 */
        { CTRL_MMR0 + 0x80c0, 0, 0x3 },             /* UFS0_CLKSEL */
        { CTRL_MMR0 + 0x80f0, 0, 0x1 },             /* VPAC_CLKSEL */
        { CTRL_MMR0 + 0x819c, 0, 0x10000 },         /* SPI3_CLKSEL */
        { CTRL_MMR0 + 0x8240, 0, 0xf0f },           /* MCASP0_AHCLKSEL */
        { CTRL_MMR0 + 0x8250, 0, 0xf0f },           /* MCASP4_AHCLKSEL */
        { CTRL_MMR0 + 0x8300, 0, 0x301 },           /* DPI0_CLK_CTRL */
        { CTRL_MMR0 + 0x8324, 0, 0x3 },             /* DSS_DISPC0_CLKSEL1 */
        { CTRL_MMR0 + 0x8328, 0, 0x1 },
        { CTRL_MMR0 + 0x832c, 0, 0x7 },             /* DSS_DISPC0_CLKSEL3 */
        { CTRL_MMR0 + 0x8350, 0, 0x100 },           /* EDP0_CLK_CTRL */
        { MCU_CTRL_MMR0 + 0x8018, 0, 0x1 },         /* MCU_EFUSE_CLKSEL */
        { WKUP_MMR + 0x8014, 0x80, 0x90 },          /* HFOSC1_CTRL */
        { WKUP_MMR + 0x8064, 0, 0x1 },              /* WKUP_USART_CLKSEL */
        { WKUP_MMR + 0x8070, 0, 0x3 },              /* WKUP_GPIO_CLKSEL */
        { WKUP_MMR + 0x8114, 0, 0x10000 },          /* MCU_SPI1_CLKSEL */
    };
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    for (size_t i = 0; i < ARRAY_SIZE(r); i++) {
        g_assert_cmphex(qtest_readl(qts, r[i].addr), ==, r[i].reset);
    }
    for (size_t i = 0; i < ARRAY_SIZE(r); i++) {
        uint64_t part = r[i].addr & ~0x3fffULL;

        qtest_writel(qts, part + 0x1008, 0x68ef3490);
        qtest_writel(qts, part + 0x100c, 0xd172bc5a);
        qtest_writel(qts, r[i].addr, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, r[i].addr), ==, r[i].mask);
        /* the _PROXY copy (Proxy1, +0x2000) is the same register */
        g_assert_cmphex(qtest_readl(qts, r[i].addr + 0x2000), ==, r[i].mask);
        qtest_writel(qts, r[i].addr + 0x2000, 0);
        g_assert_cmphex(qtest_readl(qts, r[i].addr), ==, 0);
    }
    qtest_quit(qts);

    /* locked (the partitions' power-on state): writes are refused */
    qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=on");
    for (size_t i = 0; i < ARRAY_SIZE(r); i++) {
        qtest_writel(qts, r[i].addr, 0xffffffff);
        qtest_writel(qts, r[i].addr + 0x2000, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, r[i].addr), ==, r[i].reset);
    }
    qtest_quit(qts);
}

static void wait_migration(QTestState *qts)
{
    for (int i = 0; i < 30000; i++) {
        QDict *rsp = qtest_qmp(qts, "{ 'execute': 'query-migrate' }");
        QDict *ret = qdict_get_qdict(rsp, "return");
        const char *st = ret && qdict_haskey(ret, "status") ?
                         qdict_get_str(ret, "status") : "none";
        bool done = !strcmp(st, "completed");

        g_assert_cmpstr(st, !=, "failed");
        qobject_unref(rsp);
        if (done) {
            return;
        }
        g_usleep(1000);
    }
    g_assert_not_reached();
}

/* The engine's state (PLL registers, selects, rates, parents) migrates. */
/*
 * USARTn_CLK_CTRL (sheet 76): a new divider value takes effect when
 * CLK_DIV_LD is cleared and then set; a 1 written to CLK_DIV_LD makes the
 * load pulse. The UART functional clock (TISCI
 * 391/0 for UART4: MAIN PLL1 HSDIV0 192 MHz / (CLK_DIV + 1)) follows the
 * loaded divider only. TISCI SET_FREQ loads its divider the same way.
 */
static void test_usart_clk_div_ld(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    uint64_t r;

    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + USART_CLK_CTRL(4)), ==, 3);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 48000000);
    /* CLK_DIV alone: stored, read back, no new rate */
    qtest_writel(qts, CTRL_MMR0 + USART_CLK_CTRL(4), 1);
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + USART_CLK_CTRL(4)), ==, 1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 48000000);
    /* CLK_DIV_LD 0 -> 1: /2 loaded */
    qtest_writel(qts, CTRL_MMR0 + USART_CLK_CTRL(4), USART_CLK_DIV_LD | 1);
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + USART_CLK_CTRL(4)), ==,
                    USART_CLK_DIV_LD | 1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 96000000);
    /* a new CLK_DIV with CLK_DIV_LD already 1: no load pulse */
    qtest_writel(qts, CTRL_MMR0 + USART_CLK_CTRL(4), USART_CLK_DIV_LD | 0);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 96000000);
    /* cleared, then set: /1 loaded */
    qtest_writel(qts, CTRL_MMR0 + USART_CLK_CTRL(4), 0);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 96000000);
    qtest_writel(qts, CTRL_MMR0 + USART_CLK_CTRL(4), USART_CLK_DIV_LD | 0);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 192000000);
    /* the other UARTs keep their own divider (UART5: 392/0, /4) */
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 392, 0), ==, 48000000);
    /* TISCI SET_FREQ 391/0 48 MHz: CLK_DIV 3 loaded, CLK_DIV_LD reads 1 */
    g_assert_true(tisci_freq(qts, TISCI_SET_FREQ, 391, 0, 0, 48000000,
                             UINT64_MAX, NULL));
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + USART_CLK_CTRL(4)), ==,
                    USART_CLK_DIV_LD | 3);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 48000000);
    g_assert_true(tisci_freq(qts, TISCI_QUERY_FREQ, 391, 0, 0, 96000000,
                             UINT64_MAX, &r));
    g_assert_cmpuint(r, ==, 96000000);
    /* a machine reset: register 3h and the /4 divider again */
    qtest_writel(qts, CTRL_MMR0 + USART_CLK_CTRL(4), 1);
    qtest_writel(qts, CTRL_MMR0 + USART_CLK_CTRL(4), 0);
    qtest_writel(qts, CTRL_MMR0 + USART_CLK_CTRL(4), USART_CLK_DIV_LD | 1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 96000000);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + USART_CLK_CTRL(4)), ==, 3);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 391, 0), ==, 48000000);
    qtest_quit(qts);
}

/*
 * MCU_OBSCLK_CTRL (sheet 76, WKUP_CTRL_MMR0 8000h): the MCU_OBSCLK output
 * divider divides by CLK_DIV (bits 11:8) + 1, loaded by a 1 written to
 * CLK_DIV_LD (bit 16); TISCI's MCU_OBSCLK_DIV_OUT0 (157/192, 200 MHz at
 * CLK_DIV 0) and the pin mux MCU_OBSCLK0_IN (157/191, OUT_MUX_SEL 0)
 * follow the loaded divider only.
 */
static void test_mcu_obsclk_div_ld(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    const uint64_t r = 0x43008000ULL;  /* WKUP_CTRL_MMR0 MCU_OBSCLK_CTRL */

    g_assert_cmphex(qtest_readl(qts, r), ==, 3);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 157, 191), ==, 200000000);
    /* CLK_DIV alone: stored, no new rate */
    qtest_writel(qts, r, 0x303);
    g_assert_cmphex(qtest_readl(qts, r), ==, 0x303);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 157, 191), ==, 200000000);
    /* CLK_DIV_LD 0 -> 1: /4 loaded */
    qtest_writel(qts, r, 0x10303);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 157, 192), ==, 50000000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 157, 191), ==, 50000000);
    /* a new CLK_DIV with CLK_DIV_LD already 1: no load pulse */
    qtest_writel(qts, r, 0x10103);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 157, 191), ==, 50000000);
    /* cleared, then set: /2 loaded */
    qtest_writel(qts, r, 0x103);
    qtest_writel(qts, r, 0x10103);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 157, 191), ==, 100000000);
    /* the HFOSC0 path (OUT_MUX_SEL 1) bypasses the divider */
    qtest_writel(qts, r, 0x01010101);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 157, 191), ==, 19200000);
    qtest_writel(qts, r, 0x10103);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 157, 191), ==, 100000000);
    /* a machine reset: register 3h, the divider /1 */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, r), ==, 3);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 157, 191), ==, 200000000);
    qtest_quit(qts);
}

static void test_engine_vmstate(void)
{
    g_autofree char *dir = g_dir_make_tmp("j784s4-clk-XXXXXX", NULL);
    g_autofree char *sock = g_strdup_printf("%s/mig.sock", dir);
    g_autofree char *uri = g_strdup_printf("unix:%s", sock);
    QTestState *src, *dst;

    g_assert(dir);
    src = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    dst = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off -incoming defer");
    qtest_writel(src, CTRL_MMR0 + USART_CLK_CTRL(4), 1);
    qtest_writel(src, CTRL_MMR0 + USART_CLK_CTRL(4), USART_CLK_DIV_LD | 1);
    /* CLK_DIV 3 stored, not loaded: the loaded /2 must migrate */
    qtest_writel(src, CTRL_MMR0 + USART_CLK_CTRL(4), USART_CLK_DIV_LD | 3);
    g_assert_true(tisci_set_parent(src, 141, 4, 5));
    main_pll1_hsdiv0(src, 20);
    g_assert_cmpuint(tisci_get(src, TISCI_GET_FREQ, 391, 0), ==, 48000000);

    qtest_qmp_assert_success(dst, "{ 'execute': 'migrate-incoming',"
                             " 'arguments': { 'uri': %s } }", uri);
    qtest_qmp_assert_success(src, "{ 'execute': 'migrate',"
                             " 'arguments': { 'uri': %s } }", uri);
    wait_migration(src);
    wait_migration(dst);
    qtest_quit(src);

    g_assert_cmphex(qtest_readl(dst, CTRL_MMR0 + USART_CLK_CTRL(4)), ==,
                    USART_CLK_DIV_LD | 3);
    /* a CTRL_MMR0 write re-evaluates the clocks: still the loaded /2 */
    qtest_writel(dst, CTRL_MMR0 + USART_CLK_CTRL(5), 3);
    g_assert_cmpuint(tisci_get(dst, TISCI_GET_FREQ, 391, 0), ==, 48000000);
    g_assert_cmphex(qtest_readl(dst, CTRL_MMR0 + EMMC1_CLKSEL), ==, 0);
    g_assert_cmphex(qtest_readl(dst, MAIN_PLL1 + PLL_HSDIV(0)), ==, 0x8013);
    g_assert_cmpuint(tisci_get(dst, TISCI_GET_FREQ, 391, 0), ==, 48000000);
    g_assert_cmpuint(tisci_get(dst, TISCI_GET_FREQ, 270, 2), ==, 48000000);
    g_assert_cmpuint(tisci_get(dst, TISCI_GET_PARENT, 141, 4), ==, 5);
    g_assert_cmpuint(tisci_get(dst, TISCI_GET_FREQ, 141, 4), ==, 200000000);
    /* the destination's engine goes on from the migrated registers */
    main_pll1_hsdiv0(dst, 10);
    g_assert_cmpuint(tisci_get(dst, TISCI_GET_FREQ, 391, 0), ==, 96000000);
    qtest_writel(dst, CTRL_MMR0 + EMMC1_CLKSEL, 1);
    g_assert_cmpuint(tisci_get(dst, TISCI_GET_FREQ, 141, 4), ==, 192000000);
    qtest_quit(dst);

    unlink(sock);
    g_assert_cmpint(rmdir(dir), ==, 0);
}

/*
 * MCU_TIMER0/1_CLKSEL value 1 = MCU_SYSCLK0 / 4 (sheet 76 l.50462): 250 MHz
 * at TISCI 35/2 parent 4 and 417/0 parent 2; a TISCI parent change writes
 * the select back.
 */
static void test_mcu_timer_sysclk4(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    qtest_writel(qts, MCU_CTRL_MMR0 + CLKSEL(0), 1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 35, 2), ==, 4);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 35, 2), ==, 250000000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 35, 4), ==, 250000000);
    qtest_writel(qts, MCU_CTRL_MMR0 + CLKSEL(1), 1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 417, 0), ==, 2);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 417, 0), ==, 250000000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 117, 2), ==, 250000000);
    g_assert_true(tisci_set_parent(qts, 35, 2, 3));
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + CLKSEL(0)), ==, 0);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 35, 2), ==, 19200000);
    g_assert_true(tisci_set_parent(qts, 118, 2, 4));
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + CLKSEL(2)), ==, 1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 118, 2), ==, 250000000);
    qtest_quit(qts);
}

/*
 * MCU_SYSCLK0 and MAIN_SYSCLK0 are the PLL controllers' SYSCLKOUT /
 * PLLDIV1 (WKUP_PLLCTRL0 0x42010000, PLLCTRL0 0x00410000; TRM SPRUJ52E
 * 5.4.8.6, Table 5-55; offsets U-Boot clk-data.c l.297, 409, TF-A
 * ti_clk_pllctrl.c): a PLLDIV1 write applies at GOSET, and the TISCI
 * clocks on CHIP_DIV1 follow, with their fixed dividers (TRM Table 5-35),
 * as do the muxes selecting them. PLLCTL PLLENSRC 0 and PLLEN 0: SYSCLKOUT
 * is the bypass clock (HFOSC0).
 */
#define WKUP_PLLCTRL0   0x42010000ULL
#define PLLCTRL0        0x00410000ULL
#define PLLCTL          0x100
#define PLLDIV1         0x118
#define PLLCMD          0x138

static void test_pllctrl_sysclk(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    /* reset: PLLDIV1 / 1 (MCU 1 GHz, MAIN 500 MHz) */
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 63, 0), ==, 333333333);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 63, 19), ==, 500000000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 61, 16), ==, 500000000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 146, 3), ==, 125000000);
    /* GPMC parent 4: sheet 76 GPMC_CLKSEL 3, "MAIN_SYSCLK0 / 4" */
    g_assert_true(tisci_set_parent(qts, 169, 0, 4));
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 169, 0), ==, 125000000);
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + 0x80d0), ==, 3);

    /* WKUP: PLLDIV1 / 2 is held until GOSET */
    qtest_writel(qts, WKUP_PLLCTRL0 + PLLDIV1, 0x8001);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 63, 0), ==, 333333333);
    qtest_writel(qts, WKUP_PLLCTRL0 + PLLCMD, 1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 63, 0), ==, 166666666);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 63, 19), ==, 250000000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 63, 3), ==, 19);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 63, 3), ==, 250000000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 35, 4), ==, 125000000);
    /* bypass: HFOSC0 19.2 MHz / 2 */
    qtest_writel(qts, WKUP_PLLCTRL0 + PLLCTL, 0);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 63, 19), ==, 4800000);
    qtest_writel(qts, WKUP_PLLCTRL0 + PLLCTL, 0x20);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 63, 19), ==, 250000000);

    /* MAIN: PLLDIV1 / 4 */
    qtest_writel(qts, PLLCTRL0 + PLLCMD, 0);
    qtest_writel(qts, PLLCTRL0 + PLLDIV1, 0x8003);
    qtest_writel(qts, PLLCTRL0 + PLLCMD, 1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 61, 16), ==, 125000000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 146, 3), ==, 31250000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 169, 0), ==, 31250000);
    /* and the WKUP side is untouched by it */
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 63, 0), ==, 166666666);
    qtest_quit(qts);
}

/*
 * PLLCTRL ALNCTL (TRM SPRUJ52E Table 5-55: ALNCTL = 3, then GOSET): the
 * ALNn bits align the SYSCLK dividers' phases at a GO and gate no ratio
 * change: an ALNCTL write alone changes no rate and keeps DCHANGE, and a
 * GOSET applies the held PLLDIV1 with ALNCTL 3 as with ALNCTL 0.
 */
#define ALNCTL          0x140
#define DCHANGE         0x144

static void test_pllctrl_alnctl(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    /* ALNCTL 3, PLLDIV1 / 2: held, an ALNCTL write does not apply it */
    qtest_writel(qts, WKUP_PLLCTRL0 + ALNCTL, 3);
    qtest_writel(qts, WKUP_PLLCTRL0 + PLLDIV1, 0x8001);
    g_assert_cmphex(qtest_readl(qts, WKUP_PLLCTRL0 + DCHANGE), ==, 0x1);
    qtest_writel(qts, WKUP_PLLCTRL0 + ALNCTL, 0);
    qtest_writel(qts, WKUP_PLLCTRL0 + ALNCTL, 3);
    g_assert_cmphex(qtest_readl(qts, WKUP_PLLCTRL0 + ALNCTL), ==, 3);
    g_assert_cmphex(qtest_readl(qts, WKUP_PLLCTRL0 + DCHANGE), ==, 0x1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 63, 0), ==, 333333333);
    /* Table 5-55's GO with ALNCTL 3: applied */
    qtest_writel(qts, WKUP_PLLCTRL0 + PLLCMD, 1);
    g_assert_cmphex(qtest_readl(qts, WKUP_PLLCTRL0 + DCHANGE), ==, 0);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 63, 0), ==, 166666666);

    /* ALNCTL 0: the next GO applies PLLDIV1 / 4 too */
    qtest_writel(qts, WKUP_PLLCTRL0 + ALNCTL, 0);
    qtest_writel(qts, WKUP_PLLCTRL0 + PLLCMD, 0);
    qtest_writel(qts, WKUP_PLLCTRL0 + PLLDIV1, 0x8003);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 63, 0), ==, 166666666);
    qtest_writel(qts, WKUP_PLLCTRL0 + PLLCMD, 1);
    g_assert_cmphex(qtest_readl(qts, WKUP_PLLCTRL0 + DCHANGE), ==, 0);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 63, 0), ==, 83333333);
    qtest_quit(qts);
}

/*
 * PLLCTRL0 is in the MAIN domain (TRM SPRUJ52E 5.3, the reset figure:
 * PLLCTRL0 with MOD_POR_RST / MOD_G_RST; Table l.160 its VBUS reset from
 * rstctl_chip_0_early_rst_n): a MAIN warm reset (SW_MAIN_WARMRST) puts
 * PLLDIV1 back to /1 and the engine's MAIN_SYSCLK0 rates with it, while
 * WKUP_PLLCTRL0 (WKUP domain) keeps its divider.
 */
static void test_pllctrl_main_reset(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    qtest_writel(qts, PLLCTRL0 + PLLDIV1, 0x8003);
    qtest_writel(qts, PLLCTRL0 + PLLCMD, 1);
    qtest_writel(qts, WKUP_PLLCTRL0 + PLLDIV1, 0x8001);
    qtest_writel(qts, WKUP_PLLCTRL0 + PLLCMD, 1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 61, 16), ==, 125000000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 63, 19), ==, 250000000);
    qtest_writel(qts, 0x43000000 + 0x18174, 0x60000);  /* MAIN_WARM_RST */
    qtest_clock_step(qts, 1000);
    g_assert_cmphex(qtest_readl(qts, PLLCTRL0 + PLLDIV1), ==, 0x8000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 61, 16), ==, 500000000);
    g_assert_cmphex(qtest_readl(qts, WKUP_PLLCTRL0 + PLLDIV1), ==, 0x8001);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 63, 19), ==, 250000000);
    qtest_quit(qts);
}

/*
 * The CTRL_MMR CLKSEL selects linked to TISCI muxes (tools/clk/
 * j784s4-mux-links.py and the hand LMUX lines): a register write moves
 * the TISCI parent and rate, a SET_CLOCK_PARENT writes the field.
 */
#define WKUP_CTRL_MMR0 0x43000000
static void test_mux_selects(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    /* GPMC_CLKSEL 1: MAIN PLL2 HSDIV1 (600 MHz) / 6; 2: / 4 */
    qtest_writel(qts, CTRL_MMR0 + 0x80d0, 1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 169, 0), ==, 2);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 169, 0), ==, 100000000);
    qtest_writel(qts, CTRL_MMR0 + 0x80d0, 2);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 169, 0), ==, 150000000);
    /* MCU_CLKOUT0_CTRL CLK_SEL: 50 MHz, then / 2 (CLK_EN bit 4 kept) */
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 157, 174), ==, 50000000);
    qtest_writel(qts, MCU_CTRL_MMR0 + 0x8010, 0x11);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 157, 174), ==, 25000000);
    g_assert_true(tisci_set_parent(qts, 157, 174, 175));
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + 0x8010), ==, 0x10);
    /* MCU_R5_CORE0_CLKSEL 1: MCU_SYSCLK0 / 3 */
    qtest_writel(qts, MCU_CTRL_MMR0 + 0x8080, 1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 346, 0), ==, 333333333);
    /* PCIE0_CLKSEL 1: parent 4, MAIN PLL0 HSDIV6 */
    qtest_writel(qts, CTRL_MMR0 + 0x8080, 1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 332, 2), ==, 4);
    /* SERDES2_CLKSEL 2: parent 9 (MAIN PLL3 HSDIV4) */
    qtest_writel(qts, CTRL_MMR0 + 0x8420, 2);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 406, 6), ==, 9);
    /* WKUP_PER_CLKSEL (WKUP_CTRL_MMR0): WKUP_UART0 and WKUP_I2C0 */
    qtest_writel(qts, WKUP_CTRL_MMR0 + 0x8060, 1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 397, 0), ==, 2);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 279, 2), ==, 4);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 397, 0), ==, 19200000);
    /* SPI0_CLKSEL bit 16 */
    g_assert_true(tisci_set_parent(qts, 376, 1, 3));
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + 0x8190) & 0x10000, ==,
                    0x10000);
    /*
     * SET_CLOCK_PARENT writes: MCASP0 AUX 265/0 -> 2 (MAIN PLL2 HSDIV2,
     * AUXCLK_SEL 1; TISCI has no parents 3-4, values 2-3 reserved)
     */
    g_assert_true(tisci_set_parent(qts, 265, 0, 2));
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + 0x8200), ==, 1);
    g_assert_false(tisci_set_parent(qts, 265, 0, 3));
    g_assert_true(tisci_set_parent(qts, 162, 7, 9));
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + 0x8034) & 1, ==, 1);
    g_assert_true(tisci_set_parent(qts, 149, 0, 2));
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + 0x81c0), ==, 1);
    /* _CTRL selects: TIMER1_CTRL CASCADE_EN (CAP_SEL kept), MCU_TIMER1 */
    qtest_writel(qts, CTRL_MMR0 + 0x4204, 0x105);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 98, 2), ==, 4);
    g_assert_true(tisci_set_parent(qts, 98, 2, 3));
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + 0x4204), ==, 0x5);
    g_assert_true(tisci_set_parent(qts, 117, 2, 4));
    g_assert_cmphex(qtest_readl(qts, MCU_CTRL_MMR0 + 0x4204), ==, 0x100);
    /* USB0_CTRL SERDES_SEL: the five PIPE clocks; MCU_SPI1_CTRL LINKDIS */
    qtest_writel(qts, CTRL_MMR0 + 0x4000, 1u << 27);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 398, 4), ==, 6);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 398, 17), ==, 19);
    qtest_writel(qts, MCU_CTRL_MMR0 + 0x4060, 1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 385, 1), ==, 3);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 379, 1), ==, 3);
    /*
     * PLL reference selects (WKUP_CTRL_MMR0): MCU_PLL_CLKSEL bit 8
     * CLKLOSS_SWTCH_EN only arms the switch to CLK_12M_RC on an HFOSC0
     * loss (TRM 5.4.7.2; tests/qtest/j784s4-clkloss-test.c): MCU_SYSCLK0
     * / 2 (63/19) stays 500 MHz; MAIN_PLL1_CLKSEL 1 (HFOSC1, no rate)
     * stops MAIN PLL1, and so the UART0 functional clock (146/0).
     */
    qtest_writel(qts, WKUP_CTRL_MMR0 + 0x8050,
                 qtest_readl(qts, WKUP_CTRL_MMR0 + 0x8050) | 0x100);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 63, 19), ==, 500000000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 146, 0), !=, 0);
    qtest_writel(qts, WKUP_CTRL_MMR0 + 0x8084, 1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 146, 0), ==, 0);
    qtest_writel(qts, WKUP_CTRL_MMR0 + 0x8084, 0);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 146, 0), !=, 0);
    /*
     * eMMC: the host's base clock (CAPABILITIES 15:8, the sheet's
     * BASE_CLK_FREQ C8h) and the clock tree's EMMCSS_XIN_CLK agree, 200 MHz
     */
    g_assert_cmphex((qtest_readl(qts, 0x04f80040) >> 8) & 0xff, ==, 0xc8);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 140, 2), ==, 200000000);
    g_assert_true(tisci_set_parent(qts, 2, 0, 2));
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + 0x82c0), ==, 1);
    qtest_quit(qts);
}

/* SET_CLOCK_PARENT / GET_CLOCK_PARENT with a parent id of 255 or more */
static bool set_parent32(QTestState *qts, uint32_t dev, uint8_t clk,
                         uint32_t parent)
{
    uint8_t req[TISCI_MSG_BYTES] = { 0 }, resp[TISCI_MSG_BYTES];

    stw_le_p(&req[0], TISCI_SET_PARENT);
    stl_le_p(&req[8], dev);
    req[12] = clk;
    req[13] = 255;
    stl_le_p(&req[14], clk);
    stl_le_p(&req[18], parent);
    return tisci_xfer(qts, req, resp) & (1U << 1);
}

static uint32_t get_parent32(QTestState *qts, uint32_t dev, uint8_t clk)
{
    uint8_t req[TISCI_MSG_BYTES] = { 0 }, resp[TISCI_MSG_BYTES];

    stw_le_p(&req[0], TISCI_GET_PARENT);
    stl_le_p(&req[8], dev);
    req[12] = clk;
    stl_le_p(&req[13], clk);
    g_assert_true(tisci_xfer(qts, req, resp) & (1U << 1));
    return resp[8] == 255 ? ldl_le_p(&resp[9]) : resp[8];
}

/*
 * TRM 5.1 clock selects linked by hand (hw/misc/ti-dmsc-j784s4-clk.c):
 * per family, a register write moves TISCI's mux (a reserved value
 * leaves it), a SET_CLOCK_PARENT writes the field and keeps the other
 * bits, and the _PROXY copy and the kick lock act as for any register.
 */
static void test_clksel_links(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    /* OBSCLK0_CTRL CLK_SEL: reset 1Dh (PLLCTRL_OBSCLK) is parent 277 */
    g_assert_cmpuint(get_parent32(qts, 157, 247), ==, 277);
    qtest_writel(qts, CTRL_MMR0 + 0x8000, 0x51f);       /* HFOSC0, DIV 5 */
    g_assert_cmpuint(get_parent32(qts, 157, 247), ==, 279);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 157, 247), ==, 19200000);
    qtest_writel(qts, CTRL_MMR0 + 0x8000, 0x50a);       /* "0": stays */
    g_assert_cmpuint(get_parent32(qts, 157, 247), ==, 279);
    g_assert_true(set_parent32(qts, 157, 247, 264));    /* MAIN PLL16 */
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + 0x8000), ==, 0x510);
    qtest_writel(qts, CTRL_MMR0 + 0xa000, 0x1b);        /* via the proxy */
    g_assert_cmpuint(get_parent32(qts, 157, 247), ==, 275);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 157, 247), ==, 12500000);

    /* MCU_OBSCLK_CTRL OUT_MUX_SEL (WKUP_CTRL_MMR0) */
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 157, 191), ==, 192);
    qtest_writel(qts, WKUP_CTRL_MMR0 + 0x8000, 0x01000001);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 157, 191), ==, 193);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 157, 191), ==, 19200000);
    g_assert_true(tisci_set_parent(qts, 157, 191, 192));
    g_assert_cmphex(qtest_readl(qts, WKUP_CTRL_MMR0 + 0x8000), ==, 0x1);

    /*
     * AUDIO_REFCLKn_CTRL: reset 1Fh ("0") leaves the mux; Linux's
     * assigned parent 63 of 157/34 (MAIN PLL4 HSDIV2) is CLK_SEL 1Ch,
     * CLKOUT_EN (bit 15) kept
     */
    qtest_writel(qts, CTRL_MMR0 + 0x82e4, 0x801f);
    g_assert_true(tisci_set_parent(qts, 157, 34, 63));
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + 0x82e4), ==, 0x801c);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 157, 34), ==,
                     tisci_get(qts, TISCI_GET_FREQ, 157, 63));
    qtest_writel(qts, CTRL_MMR0 + 0x82e0, 0x0c);        /* MCASP0 AHCLKX */
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 157, 0), ==, 13);
    qtest_writel(qts, CTRL_MMR0 + 0x82e0, 0x05);        /* reserved */
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 157, 0), ==, 13);

    /* MCASP2_AHCLKSEL: AHCLKR HFOSC0, AHCLKX ATCLK1 */
    qtest_writel(qts, CTRL_MMR0 + 0x8248, 0x901);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 267, 15), ==, 17);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 267, 15), ==, 19200000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 267, 33), ==, 43);
    g_assert_true(tisci_set_parent(qts, 267, 33, 36));  /* AUDIO_EXT_REFCLK0 */
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + 0x8248), ==, 0x201);
    qtest_writel(qts, CTRL_MMR0 + 0x8248, 0x205);       /* AHCLKR "0" */
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 267, 15), ==, 17);
    /* MCASP4 at its own register */
    qtest_writel(qts, CTRL_MMR0 + 0x8250, 0x3);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 269, 15), ==, 19);

    /* UFS0_CLKSEL: Linux's assigned parent 6 (MAIN PLL1 HSDIV6) is 2 */
    g_assert_true(tisci_set_parent(qts, 387, 3, 6));
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + 0x80c0), ==, 2);
    qtest_writel(qts, CTRL_MMR0 + 0x80c0, 0);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 387, 3), ==, 4);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 387, 3), ==, 19200000);

    /* VPAC_CLKSEL: one select, both VPACs */
    qtest_writel(qts, CTRL_MMR0 + 0x80f0, 1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 399, 1), ==, 3);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 400, 1), ==, 3);
    g_assert_true(tisci_set_parent(qts, 399, 1, 2));
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + 0x80f0), ==, 0);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 400, 1), ==, 2);

    /* DSS_DISPC0_CLKSEL1-3: DPI lanes 1, 2, 3 */
    qtest_writel(qts, CTRL_MMR0 + 0x8324, 3);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 218, 5), ==, 9);
    qtest_writel(qts, CTRL_MMR0 + 0x8328, 1);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 218, 10), ==, 12);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 218, 14), ==, 16);
    qtest_writel(qts, CTRL_MMR0 + 0x832c, 4);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 218, 18), ==, 23);
    qtest_writel(qts, CTRL_MMR0 + 0x832c, 7);           /* not modelled */
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_PARENT, 218, 18), ==, 23);
    g_assert_true(tisci_set_parent(qts, 218, 18, 20));
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + 0x832c), ==, 1);
    qtest_quit(qts);

    /* locked: a write is refused and the mux stays */
    qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=on");
    qtest_writel(qts, CTRL_MMR0 + 0x8000, 0x1f);
    g_assert_cmphex(qtest_readl(qts, CTRL_MMR0 + 0x8000), ==, 0x1d);
    g_assert_cmpuint(get_parent32(qts, 157, 247), ==, 277);
    qtest_writel(qts, CTRL_MMR0 + 0x9008, 0x68ef3490);
    qtest_writel(qts, CTRL_MMR0 + 0x900c, 0xd172bc5a);
    qtest_writel(qts, CTRL_MMR0 + 0x8000, 0x1f);
    g_assert_cmpuint(get_parent32(qts, 157, 247), ==, 279);
    qtest_quit(qts);
}


/*
 * Every TISCI clock named as a PLL HSDIV output follows that PLL's
 * registers (ti-dmsc-j784s4-hsdiv.c.inc), and a mux that selects it.
 */
static void test_hsdiv_links(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    /* TIMER8 parent 12: MAIN PLL1 HSDIV3, 1920 MHz / 10 */
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 105, 12), ==, 192000000);
    main_pll1_write(qts, PLL_HSDIV(3), 0x8000 | 19);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 105, 12), ==, 96000000);
    g_assert_true(tisci_set_parent(qts, 105, 2, 12));
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 105, 2), ==, 96000000);
    main_pll1_write(qts, PLL_HSDIV(3), 0x8000 | 9);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 105, 2), ==, 192000000);
    /* the output gated: nothing */
    main_pll1_write(qts, PLL_HSDIV(3), 9);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 105, 12), ==, 0);
    qtest_quit(qts);
}

/*
 * SET_FREQ against the registers (TISCI pm/clocks.html): the HSDIV of a
 * mux's selected parent is reprogrammed while every other clock on it is
 * disabled or has ALLOW_FREQ_CHANGE; the clock itself must be disabled or
 * have the flag.
 */
static void test_set_freq_hsdiv(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint64_t r;

    /* MCAN0 CCLK on MAIN PLL0 HSDIV4 (2000 MHz / 25), all MCANs off */
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 245, 1), ==, 80000000);
    g_assert_true(tisci_freq(qts, TISCI_QUERY_FREQ, 245, 1, 40000000,
                             40000000, 40000000, &r));
    g_assert_cmpuint(r, ==, 40000000);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL0 + PLL_HSDIV(4)), ==, 0x8018);
    g_assert_true(tisci_freq(qts, TISCI_SET_FREQ, 245, 1, 40000000,
                             40000000, 40000000, NULL));
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL0 + PLL_HSDIV(4)), ==, 0x8031);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 245, 1), ==, 40000000);
    /* MCAN1's parent is the same output */
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 246, 1), ==, 40000000);
    /* the parent id itself takes a SET_FREQ too */
    g_assert_true(tisci_freq(qts, TISCI_SET_FREQ, 245, 2, 80000000,
                             80000000, 80000000, NULL));
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL0 + PLL_HSDIV(4)), ==, 0x8018);

    /* MCAN1 on (its clock AUTO, so enabled): the divider stays */
    g_assert_true(tisci_set_device(qts, 246, 2));
    g_assert_false(tisci_freq(qts, TISCI_SET_FREQ, 245, 1, 40000000,
                              40000000, 40000000, NULL));
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL0 + PLL_HSDIV(4)), ==, 0x8018);
    /* in range as it is: ACK, nothing changed */
    g_assert_true(tisci_freq(qts, TISCI_SET_FREQ, 245, 1, 0, 40000000,
                             UINT64_MAX, NULL));
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 245, 1), ==, 80000000);
    /* MCAN1's clock allows the change */
    g_assert_true(tisci_set_clock(qts, 246, 1, 1, 1U << 9));
    g_assert_true(tisci_freq(qts, TISCI_SET_FREQ, 245, 1, 40000000,
                             40000000, 40000000, NULL));
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL0 + PLL_HSDIV(4)), ==, 0x8031);

    /* MCAN0 itself on, no flag: refused; with the flag: taken */
    g_assert_true(tisci_set_device(qts, 245, 2));
    g_assert_false(tisci_freq(qts, TISCI_SET_FREQ, 245, 1, 80000000,
                              80000000, 80000000, NULL));
    g_assert_true(tisci_set_clock(qts, 245, 1, 1, 1U << 9));
    g_assert_true(tisci_freq(qts, TISCI_SET_FREQ, 245, 1, 80000000,
                             80000000, 80000000, NULL));
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL0 + PLL_HSDIV(4)), ==, 0x8018);
    /* MAIN PLL0 itself is never reprogrammed: other clocks run on it */
    g_assert_false(tisci_freq(qts, TISCI_SET_FREQ, 245, 1, 123456789,
                              123456789, 123456789, NULL));
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL0 + 0x30), ==, 104);
    /* a reset clears the flags and brings the defaults back */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL0 + PLL_HSDIV(4)), ==, 0x8018);
    qtest_quit(qts);
}

/*
 * A PLL no other clock runs on is reprogrammed for a rate its dividers
 * can't give: VPAC0's MAIN_CLK parent 2 is MAIN PLL25 HSDIV1; the other
 * clocks on PLL25 are VPAC1's and two observation-clock options.
 */
static void test_set_freq_pll(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    const uint64_t pll25 = 0x00680000ULL + 25 * 0x1000;
    uint64_t r, m, vco, got;
    uint32_t h;

    /* VPAC1's mux 400/1 selects the same output at reset: move it away */
    g_assert_true(tisci_set_parent(qts, 400, 1, 3));
    /* 19.2 MHz x 150 = 2880 MHz, HSDIV1 / 4 */
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 399, 2), ==, 720000000);
    /* a divider's rate: only the divider moves */
    g_assert_true(tisci_freq(qts, TISCI_SET_FREQ, 399, 2, 480000000,
                             480000000, 480000000, NULL));
    g_assert_cmphex(qtest_readl(qts, pll25 + PLL_HSDIV(1)), ==, 0x8005);
    g_assert_cmphex(qtest_readl(qts, pll25 + 0x30), ==, 150);
    /* 297 MHz: no divider of 2880 MHz; the PLL moves */
    g_assert_true(tisci_freq(qts, TISCI_QUERY_FREQ, 399, 2, 296900000,
                             297000000, 297100000, &r));
    g_assert_cmpuint(r, >=, 296999990);
    g_assert_cmpuint(r, <=, 297000010);
    g_assert_cmphex(qtest_readl(qts, pll25 + 0x30), ==, 150);
    g_assert_true(tisci_freq(qts, TISCI_SET_FREQ, 399, 2, 296900000,
                             297000000, 297100000, NULL));
    m = ((uint64_t)(qtest_readl(qts, pll25 + 0x30) & 0xfff) << 24) |
        (qtest_readl(qts, pll25 + 0x34) & 0xffffff);
    h = qtest_readl(qts, pll25 + PLL_HSDIV(1));
    vco = (19200000ULL * m) >> 24;
    g_assert_cmpuint(vco, >, 1500000000ULL);
    g_assert_cmpuint(vco, <=, 3200000000ULL);
    g_assert_cmphex(h & 0x8000, ==, 0x8000);
    got = tisci_get(qts, TISCI_GET_FREQ, 399, 2);
    g_assert_cmpuint(got, ==, vco / ((h & 0x7f) + 1));
    g_assert_cmpuint(got, ==, r);
    /* a fraction: DSM_EN and DAC_EN on, as TI's drivers program it */
    if (m & 0xffffff) {
        g_assert_cmphex(qtest_readl(qts, pll25 + 0x20) & 3, ==, 3);
    }
    /* VPAC1 selects that output and is on: PLL and divider stay */
    g_assert_true(tisci_set_parent(qts, 400, 1, 2));
    g_assert_true(tisci_set_device(qts, 400, 2));
    g_assert_false(tisci_freq(qts, TISCI_SET_FREQ, 399, 2, 720000000,
                              720000000, 720000000, NULL));
    g_assert_cmphex(qtest_readl(qts, pll25 + PLL_HSDIV(1)), ==, h);
    qtest_quit(qts);
}

/*
 * SET_FREQ of a clock output of the SoC pseudo-device BOARD0 tells the
 * firmware a board clock's rate (TISCI pm/clocks.html): the parent
 * options that are this clock, and a mux selecting one, have it.
 */
static void test_board_clock(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    /* 157/99 EXT_REFCLK1_OUT is TIMER8's parent 9 (TIMER8_CLKSEL 6) */
    g_assert_true(tisci_freq(qts, TISCI_SET_FREQ, 157, 99, 25000000,
                             25000000, 25000000, NULL));
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 157, 99), ==, 25000000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 105, 9), ==, 25000000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 107, 9), ==, 25000000);
    g_assert_true(tisci_set_parent(qts, 105, 2, 9));
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 105, 2), ==, 25000000);
    /* a new rate reaches the mux that selects it; 0: the clock is off */
    g_assert_true(tisci_freq(qts, TISCI_SET_FREQ, 157, 99, 10000000,
                             10000000, 10000000, NULL));
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 105, 2), ==, 10000000);
    g_assert_true(tisci_freq(qts, TISCI_SET_FREQ, 157, 99, 0, 0, 0, NULL));
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 105, 2), ==, 0);
    qtest_quit(qts);
}

/*
 * TRM SPRUJ52E 5.4.8.3.2, Table 5-43: MAIN PLL4
 * (AUDIO0) has a second reference mux, WKUP_CTRL_MMR0 MAIN_PLL4_CLKSEL[4]
 * XREF_SEL: 0 the reference CLK_SEL (bit 0) picks, 1 EXT_REFCLK1 from the
 * pins, whatever CLK_SEL says. EXT_REFCLK1's rate is what the firmware was
 * told (SET_FREQ of BOARD0 157/99), 0 Hz before. Seen on MCASP0's AUX
 * parent 265/1, MAIN PLL4 HSDIV0.
 */
static void test_pll4_xref(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
    const uint64_t sel = WKUP_CTRL_MMR0 + 0x8090;
    uint64_t r0 = tisci_get(qts, TISCI_GET_FREQ, 265, 1);
    uint64_t want = r0 * 24000000 / 19200000;
    uint64_t hz;

    g_assert_cmpuint(r0, !=, 0);
    g_assert_cmphex(qtest_readl(qts, sel), ==, 0x00800000);
    /* XREF_SEL 1, EXT_REFCLK1 not told: no reference */
    qtest_writel(qts, sel, 0x00800010);
    g_assert_cmphex(qtest_readl(qts, sel), ==, 0x00800010);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 265, 1), ==, 0);
    /* EXT_REFCLK1 at 24 MHz: the PLL's outputs scale by 24 / 19.2 */
    g_assert_true(tisci_freq(qts, TISCI_SET_FREQ, 157, 99, 24000000,
                             24000000, 24000000, NULL));
    hz = tisci_get(qts, TISCI_GET_FREQ, 265, 1);
    g_assert_cmpuint(hz, >=, want - 4);
    g_assert_cmpuint(hz, <=, want + 4);
    /* CLK_SEL 1 (HFOSC1, no rate) is passed by: still EXT_REFCLK1 */
    qtest_writel(qts, sel, 0x00800011);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 265, 1), ==, hz);
    /* XREF_SEL 0 with CLK_SEL 1: HFOSC1, 0 Hz; CLK_SEL 0: HFOSC0 again */
    qtest_writel(qts, sel, 0x00800001);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 265, 1), ==, 0);
    qtest_writel(qts, sel, 0x00800000);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 265, 1), ==, r0);
    /* the other PLLs never look at bit 4: MAIN PLL1 (UART0 146/0) */
    hz = tisci_get(qts, TISCI_GET_FREQ, 146, 0);
    qtest_writel(qts, WKUP_CTRL_MMR0 + 0x8084, 0x10);
    g_assert_cmpuint(tisci_get(qts, TISCI_GET_FREQ, 146, 0), ==, hz);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-clk/tisci-parent", test_tisci_parent);
    qtest_add_func("/j784s4-clk/ctrlmmr-clksel", test_ctrlmmr_clksel);
    qtest_add_func("/j784s4-clk/engine", test_engine);
    qtest_add_func("/j784s4-clk/pll-bypass", test_pll_bypass);
    qtest_add_func("/j784s4-clk/clk-reg-stubs", test_clk_reg_stubs);
    qtest_add_func("/j784s4-clk/engine-vmstate", test_engine_vmstate);
    qtest_add_func("/j784s4-clk/usart-clk-div-ld", test_usart_clk_div_ld);
    qtest_add_func("/j784s4-clk/mcu-obsclk-div-ld", test_mcu_obsclk_div_ld);
    qtest_add_func("/j784s4-clk/gtc-tisci", test_gtc_tisci);
    qtest_add_func("/j784s4-clk/mcu-timer-sysclk4", test_mcu_timer_sysclk4);
    qtest_add_func("/j784s4-clk/pllctrl-sysclk", test_pllctrl_sysclk);
    qtest_add_func("/j784s4-clk/pllctrl-alnctl", test_pllctrl_alnctl);
    qtest_add_func("/j784s4-clk/mux-selects", test_mux_selects);
    qtest_add_func("/j784s4-clk/clksel-links", test_clksel_links);
    qtest_add_func("/j784s4-clk/pllctrl-main-reset", test_pllctrl_main_reset);
    qtest_add_func("/j784s4-clk/hsdiv-links", test_hsdiv_links);
    qtest_add_func("/j784s4-clk/set-freq-hsdiv", test_set_freq_hsdiv);
    qtest_add_func("/j784s4-clk/set-freq-pll", test_set_freq_pll);
    qtest_add_func("/j784s4-clk/board-clock", test_board_clock);
    qtest_add_func("/j784s4-clk/pll4-xref", test_pll4_xref);
    return g_test_run();
}
