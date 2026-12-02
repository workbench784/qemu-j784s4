/*
 * QTest for TRM SPRUJ52E 12.1.2 GPIO and
 * 12.10.1 DCC behaviours that the other GPIO and DCC cases (TRM
 * 12.1.2, 12.10, 12.10.1, 12.10.4) do not show. Each case
 * names its TRM section. Values are TI's
 * (TRM text, workbook sheets 125 GPIO and 77 DCC).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* ---- GPIO0 (sheet 125, register set 01 = pins 0-31, banks 0 and 1) ---- */

/*
 * pad-electrical=off: every pad drives, no pad pulls (hw/arm/j784s4-evm.c),
 * so a GPIO0 output reaches its pad without a PADCONFIG write (the MAIN
 * pads reset to mux mode 7, VGPIO_SEL 0 = GPIO0, sheet 76).
 */
#define GPIO_MACHINE    "-machine j784s4-evm,pad-electrical=off"
#define GPIO0_QOM       "/machine/soc/main-gpio0"
#define GPIO0           0x00600000ULL
#define GPIO_BINTEN     0x08
#define DIR01           0x10
#define OUT_DATA01      0x14
#define SET_DATA01      0x18
#define CLR_DATA01      0x1c
#define IN_DATA01       0x20
#define SET_RIS_TRIG01  0x24
#define SET_FAL_TRIG01  0x2c
#define INTSTAT01       0x34

#define M(n)            (1u << (n))
#define PA              17      /* GPIO0_17, bank 1 */
#define PB              19      /* GPIO0_19, bank 1 (TI's example pin) */

static uint32_t g_r(QTestState *q, uint32_t off)
{
    return qtest_readl(q, GPIO0 + off);
}

static void g_w(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, GPIO0 + off, v);
}

/* the level an external device drives on pin @n */
static void ext(QTestState *q, unsigned n, int level)
{
    qtest_set_irq_in(q, GPIO0_QOM, NULL, n, level);
}

static bool in_bit(QTestState *q, unsigned n)
{
    return (g_r(q, IN_DATA01) >> n) & 1;
}

/*
 * 12.1.2.3.2: each pin's direction is its own DIR bit: with pin A
 * made an output and pin B of the same register left an input, A shows
 * what OUT_DATA drives and B what the outside drives, though OUT_DATA
 * holds 1 for both.
 */
static void test_gpio_dir_per_pin(void)
{
    QTestState *q = qtest_init(GPIO_MACHINE);

    ext(q, PA, 0);
    ext(q, PB, 0);
    g_w(q, OUT_DATA01, M(PA) | M(PB));
    g_w(q, DIR01, ~M(PA));
    g_assert_cmphex(g_r(q, DIR01), ==, ~M(PA));
    g_assert_true(in_bit(q, PA));               /* driven by OUT_DATA */
    g_assert_false(in_bit(q, PB));              /* the outside's 0 */
    ext(q, PB, 1);
    g_assert_true(in_bit(q, PB));
    ext(q, PB, 0);
    g_assert_false(in_bit(q, PB));
    g_assert_true(in_bit(q, PA));
    qtest_quit(q);
}

/*
 * 12.1.2.1.1, 12.1.2.3.3.2: the trigger edge is chosen per pin: in
 * one bank, pin A on its rising edge only and pin B on its falling edge
 * only; the same two edges on both pins latch A's bit on the rise and
 * B's on the fall.
 */
static void test_gpio_edge_per_pin(void)
{
    QTestState *q = qtest_init(GPIO_MACHINE);

    ext(q, PA, 0);
    ext(q, PB, 0);
    g_w(q, GPIO_BINTEN, 0x1ff);
    g_w(q, SET_RIS_TRIG01, M(PA));
    g_w(q, SET_FAL_TRIG01, M(PB));
    g_w(q, INTSTAT01, 0xffffffffu);
    ext(q, PA, 1);
    ext(q, PB, 1);
    g_assert_cmphex(g_r(q, INTSTAT01), ==, M(PA));
    g_w(q, INTSTAT01, M(PA));
    ext(q, PA, 0);
    ext(q, PB, 0);
    g_assert_cmphex(g_r(q, INTSTAT01), ==, M(PB));
    qtest_quit(q);
}

/*
 * 12.1.2.3.2 (note), 12.1.2.3.3: what software set through SET_DATA
 * while the pin was an input is the level the pin drives once DIR makes
 * it an output; the change of the pin is an edge like any other.
 */
static void test_gpio_dir_switch_drives(void)
{
    QTestState *q = qtest_init(GPIO_MACHINE);

    ext(q, PA, 0);
    g_w(q, GPIO_BINTEN, 0x1ff);
    g_w(q, SET_RIS_TRIG01, M(PA));
    g_w(q, INTSTAT01, 0xffffffffu);
    g_w(q, SET_DATA01, M(PA));
    g_assert_false(in_bit(q, PA));              /* still an input */
    g_assert_cmphex(g_r(q, OUT_DATA01) & M(PA), ==, M(PA));
    g_assert_cmphex(g_r(q, INTSTAT01), ==, 0);
    g_w(q, DIR01, ~M(PA));
    g_assert_true(in_bit(q, PA));               /* drives the stored 1 */
    g_assert_cmphex(g_r(q, INTSTAT01), ==, M(PA));
    qtest_quit(q);
}

/*
 * 12.1.2.3.3: only a change of the pin is an edge: writing an output
 * the level it already drives (OUT_DATA, SET_DATA) latches nothing; the
 * next real change does.
 */
static void test_gpio_no_change_no_edge(void)
{
    QTestState *q = qtest_init(GPIO_MACHINE);

    ext(q, PA, 0);
    g_w(q, GPIO_BINTEN, 0x1ff);
    g_w(q, DIR01, ~M(PA));
    g_w(q, SET_DATA01, M(PA));
    g_w(q, SET_RIS_TRIG01, M(PA));
    g_w(q, SET_FAL_TRIG01, M(PA));
    g_w(q, INTSTAT01, 0xffffffffu);
    g_w(q, OUT_DATA01, M(PA));
    g_w(q, SET_DATA01, M(PA));
    g_assert_cmphex(g_r(q, INTSTAT01), ==, 0);
    g_w(q, CLR_DATA01, M(PA));
    g_assert_cmphex(g_r(q, INTSTAT01), ==, M(PA));
    g_w(q, INTSTAT01, M(PA));
    g_w(q, CLR_DATA01, M(PA));
    g_w(q, OUT_DATA01, 0);
    g_assert_cmphex(g_r(q, INTSTAT01), ==, 0);
    qtest_quit(q);
}

/*
 * 12.1.2.3.2: a pin turned back from output to input reads the
 * outside again (IN_DATA), while OUT_DATA keeps what software wrote.
 */
static void test_gpio_back_to_input(void)
{
    QTestState *q = qtest_init(GPIO_MACHINE);

    ext(q, PA, 0);
    g_w(q, DIR01, ~M(PA));
    g_w(q, SET_DATA01, M(PA));
    g_assert_true(in_bit(q, PA));
    g_w(q, DIR01, 0xffffffffu);
    g_assert_false(in_bit(q, PA));
    g_assert_cmphex(g_r(q, OUT_DATA01) & M(PA), ==, M(PA));
    ext(q, PA, 1);
    g_assert_true(in_bit(q, PA));
    qtest_quit(q);
}

/* ---- DCC (MCU_DCC0, sheet 77; sources TRM Table 5-35 MCU_DCC_0) ---- */

#define DCC_MACHINE     "-machine j784s4-evm,ctrlmmr-lock=off"
#define MCU_DCC0        0x40100000u
#define DCC_GCTRL       0x00
#define DCC_CNTSEED0    0x08
#define DCC_VALIDSEED0  0x0c
#define DCC_CNTSEED1    0x10
#define DCC_STATUS      0x14
#define DCC_CNT0        0x18
#define DCC_CNT1        0x20
#define DCC_CLKSRC1     0x24
#define DCC_CLKSRC0     0x28
#define DCC_GCTRL2      0x2c
#define DCC_STATUS2     0x30
#define DCC_ERRCNT      0x34
#define ERRFLG          0x1

/* GCTRL: DONEENA 15:12, SINGLESHOT 11:8, ERRENA 7:4, DCCENA 3:0 */
#define GCTRL_SINGLE    0xaaaa      /* single shot (0xA), all enabled */
#define GCTRL_CONT      0xa5aa      /* continuous (SINGLESHOT 5) */

#define STEP_US(q, us)  qtest_clock_step((q), (int64_t)(us) * 1000)

/*
 * Clock0 CLK_12M_RC (CLKSRC0 2), Clock1 MCU_SYSCLK0/6 = 166.67 MHz
 * (CLKSRC1 9): COUNT0 12000 = 1 ms, VALID0 1200 = 0.1 ms, so COUNT1 must
 * run out in [1.0, 1.1] ms = [166667, 183333] Clock1 counts.
 */
#define CNT1_OK         175000      /* 1.05 ms: inside VALID0 */
#define CNT1_EARLY      100000      /* 0.6 ms: before COUNT0 reaches 0 */

static uint32_t dcc_r(QTestState *q, uint32_t off)
{
    return qtest_readl(q, MCU_DCC0 + off);
}

static void dcc_w(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, MCU_DCC0 + off, v);
}

static QTestState *dcc_start(uint32_t cnt1)
{
    QTestState *q = qtest_init(DCC_MACHINE);

    dcc_w(q, DCC_CLKSRC0, 0xa002);
    dcc_w(q, DCC_CLKSRC1, 0xa009);
    dcc_w(q, DCC_CNTSEED0, 12000);
    dcc_w(q, DCC_VALIDSEED0, 1200);
    dcc_w(q, DCC_CNTSEED1, cnt1);
    return q;
}

/*
 * 12.10.1.2.5.1: CONT_ON_ERR (GCTRL2 3:0) enables continue on error
 * with any value but 0101b, not only 1010b: with Clock1 too fast (an
 * error every 0.6 ms) the DCC counts on after the first error for 0000b,
 * 0011b and 1111b (two errors in 1.3 ms) and stops after one for 0101b.
 */
static void test_dcc_cont_on_err_values(void)
{
    static const uint32_t v[] = { 0x0, 0x3, 0xf, 0x5 };

    for (size_t i = 0; i < ARRAY_SIZE(v); i++) {
        QTestState *q = dcc_start(CNT1_EARLY);

        dcc_w(q, DCC_GCTRL2, 0x550 | v[i]);
        dcc_w(q, DCC_GCTRL, GCTRL_CONT);
        STEP_US(q, 1300);
        g_assert_cmphex(dcc_r(q, DCC_STATUS) & ERRFLG, ==, ERRFLG);
        g_assert_cmpuint(dcc_r(q, DCC_ERRCNT), ==, v[i] == 0x5 ? 1 : 2);
        qtest_quit(q);
    }
}

/*
 * 12.10.1.2.7.2: FIFO_NONERR (GCTRL2 11:8) turns the capture of
 * every window on with any value but 0101b (TI recommends 1010b): in
 * continuous mode one error-free window leaves the three FIFOs non-empty
 * (STATUS2 2:0 0) for 0000b, 1010b and 1111b, empty (7h) for 0101b.
 */
static void test_dcc_fifo_nonerr_values(void)
{
    static const uint32_t v[] = { 0x0, 0xa, 0xf, 0x5 };

    for (size_t i = 0; i < ARRAY_SIZE(v); i++) {
        QTestState *q = dcc_start(CNT1_OK);

        dcc_w(q, DCC_GCTRL2, (v[i] << 8) | 0x55);
        dcc_w(q, DCC_GCTRL, GCTRL_CONT);
        STEP_US(q, 1200);
        g_assert_cmphex(dcc_r(q, DCC_STATUS) & ERRFLG, ==, 0);
        g_assert_cmphex(dcc_r(q, DCC_STATUS2) & 0x7, ==, v[i] == 0x5 ? 0x7 : 0);
        qtest_quit(q);
    }
}

/*
 * 12.10.1.2.8: in the default mode (FIFO_READ 0101b, its reset) a
 * read of DCCCNT0 / DCCCNT1 gives the present count while the DCC runs:
 * two reads 0.3 ms apart in one window show both counts gone down by what
 * their clocks gave (12 MHz: 3600; 166.67 MHz: 50000).
 */
static void test_dcc_live_counts(void)
{
    QTestState *q = dcc_start(CNT1_OK);
    uint32_t a0, a1, b0, b1;

    g_assert_cmphex(dcc_r(q, DCC_GCTRL2), ==, 0x555);
    dcc_w(q, DCC_GCTRL, GCTRL_SINGLE);
    STEP_US(q, 200);
    a0 = dcc_r(q, DCC_CNT0);
    a1 = dcc_r(q, DCC_CNT1);
    STEP_US(q, 300);
    b0 = dcc_r(q, DCC_CNT0);
    b1 = dcc_r(q, DCC_CNT1);
    g_assert_cmpuint(a0, >, b0);
    g_assert_cmpuint(a0 - b0, >=, 3400);
    g_assert_cmpuint(a0 - b0, <=, 3800);
    g_assert_cmpuint(a1, >, b1);
    g_assert_cmpuint(a1 - b1, >=, 48000);
    g_assert_cmpuint(a1 - b1, <=, 52000);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);

    qtest_add_func("/j784s4-periph-t2/gpio/dir-per-pin", test_gpio_dir_per_pin);
    qtest_add_func("/j784s4-periph-t2/gpio/edge-per-pin", test_gpio_edge_per_pin);
    qtest_add_func("/j784s4-periph-t2/gpio/dir-switch-drives",
                   test_gpio_dir_switch_drives);
    qtest_add_func("/j784s4-periph-t2/gpio/no-change-no-edge",
                   test_gpio_no_change_no_edge);
    qtest_add_func("/j784s4-periph-t2/gpio/back-to-input", test_gpio_back_to_input);
    qtest_add_func("/j784s4-periph-t2/dcc/cont-on-err-values",
                   test_dcc_cont_on_err_values);
    qtest_add_func("/j784s4-periph-t2/dcc/fifo-nonerr-values",
                   test_dcc_fifo_nonerr_values);
    qtest_add_func("/j784s4-periph-t2/dcc/live-counts", test_dcc_live_counts);
    return g_test_run();
}
