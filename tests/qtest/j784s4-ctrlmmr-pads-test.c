/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * QTest: J784S4 CTRL_MMR PADCONFIGn, the wake-up fields of every pad with
 * a GPIO ball, at the register's Proxy0 address and at its Proxy1 copy
 * (offset + 0x2000, TRM SPRUJ52E 5.1.2.4): 66 MAIN pads (CTRL_MMR0) and 73
 * WKUP pads (WKUP_CTRL_MMR0), each register its own case.
 *
 * TI (register workbook J784S4_Registers_Public_20250808 sheet 76,
 * PADCONFIGn): WKUP_EN 29 "Wakeup enable", WKUP_EVT 30 R "Wake event
 * occurred on pin", WK_LVL_EN 7 ("0 - Wakeup is triggered by change of the
 * pin input value, 1 - when the pin matches the value specified by
 * wk_lvl_pol"), WK_LVL_POL 8, LOCK 31 ("locked from further writes");
 * PMCTRL_IO_0/1 GLOBAL_WUEN 16 ("0 - All individual IO WUEN are gated"):
 * PMCTRL_IO_0 the MCU/WKUP IOs, PMCTRL_IO_1 the MAIN IOs.
 * Pin -> pad: TI data sheet SPRSP79D Table 5-1 (the model's
 * hw/arm/ti-j784s4-padmap.c.inc, copied below). The model's readings where
 * TI is silent (WKUP_EN 0 clears WKUP_EVT; GLOBAL_WUEN gates the pad's own
 * latch) are the HW-VERIFY(gpio) lines of hw/arm/ti-j784s4-pads.c.
 *
 * Per pad, with MUXMODE 7 and WKUP_EN written at Proxy0 or Proxy1:
 * - edge: WKUP_EN with WK_LVL_EN 0, the ball goes 0 -> 1: WKUP_EVT set,
 *   read at both addresses; a write of WKUP_EVT does not clear it, WKUP_EN
 *   0 does;
 * - level: the ball high, WK_LVL_POL 0 latches nothing, WK_LVL_POL 1
 *   latches at the write;
 * - GLOBAL_WUEN 0: a matching level latches nothing, setting GLOBAL_WUEN
 *   latches it;
 * - LOCK: written through one address, a later write through either
 *   leaves the register as it was.
 *
 * The 16 ADC pads (/j784s4-ctrlmmr-pads/adc-pads): WKUP_PADCONFIG77-92 are
 * the balls of MCU_ADC0_AIN0-7 and MCU_ADC1_AIN0-7, read digitally as
 * WKUP_GPIO0_71-86 (data sheet SPRSP79D Table 5-1, mode "7 (1)", I;
 * footnote (1): MUXMODE does not select the function), with the ADC's
 * GPI mode on (MCU_CTRL_MMR0 MCU_ADCn_CTRL bit 16 GPI_MODE_EN). Sheet 76
 * gives these pads only LOCK 31, DEBOUNCE_SEL 13:11 and VGPIO_SEL 5:4,
 * reset 0h. Per pad, at Proxy0 or Proxy1:
 * - the fields: all ones written, 80003830h less LOCK read;
 * - the level: WKUP_GPIO0 and WKUP_GPIO1 both read the ADC input;
 * - VGPIO_SEL: 0 sends the pin's per-pin interrupt from WKUP_GPIO0, 1 from
 *   WKUP_GPIO1 (pins 84-86: none, TRM 12.1.2.1.2);
 * - DEBOUNCE_SEL 1 with WKUP DBOUNCE_CFG1 1 (64 cycles of 32.768 kHz,
 *   TRM 5.1.2.15 Table 5-10): the level reaches IN_DATA after 1.95 ms;
 * - an input: WKUP_GPIO0 set as an output does not drive it;
 * - LOCK as above.
 * The model's readings (HW-VERIFY(gpio) in hw/arm/ti-j784s4-pads.c).
 *
 * Copyright (c) 2026 Vectorfield
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"
#include "qemu/bitops.h"

#define MACHINE             "-machine j784s4-evm,ctrlmmr-lock=off"
#define PAD(wkup, n)        ((wkup) ? 0x4301c000ULL + 4 * (n) : \
                                      0x0011c000ULL + 4 * (n))
#define PROXY1              0x2000
#define PMCTRL_IO(wkup)     ((wkup) ? 0x43014084ULL : 0x43014088ULL)
#define GLOBAL_WUEN         (1u << 16)
#define PAD_LOCK            (1u << 31)
#define PAD_WKUP_EVT        (1u << 30)
#define PAD_WKUP_EN         (1u << 29)
#define PAD_DEBOUNCE_SEL    (7u << 11)
#define PAD_WK_LVL_POL      (1u << 8)
#define PAD_WK_LVL_EN       (1u << 7)
#define PAD_VGPIO_SEL       (3u << 4)
#define PAD_MUXMODE         0xfu
#define PAD_GPIO_MODE       0x7u
#define GPIO_PATH(wkup)     ((wkup) ? "/machine/soc/wkup-gpio0" : \
                                      "/machine/soc/main-gpio0")

/* { GPIO pin, PADCONFIG n } of GPIO0 (MAIN) and WKUP_GPIO0 (WKUP) */
static const uint8_t main_pads[][2] = {
    { 0, 0 }, { 1, 1 }, { 2, 2 }, { 3, 3 }, { 4, 4 }, { 5, 5 }, { 6, 6 },
    { 7, 7 }, { 8, 8 }, { 9, 9 }, { 10, 10 }, { 11, 11 }, { 12, 12 },
    { 13, 13 }, { 14, 14 }, { 15, 15 }, { 16, 16 }, { 17, 17 }, { 18, 18 },
    { 19, 19 }, { 20, 20 }, { 21, 21 }, { 22, 22 }, { 23, 23 }, { 24, 24 },
    { 25, 25 }, { 26, 26 }, { 27, 27 }, { 28, 28 }, { 29, 29 }, { 30, 30 },
    { 31, 31 }, { 32, 32 }, { 33, 33 }, { 34, 34 }, { 35, 35 }, { 36, 36 },
    { 37, 37 }, { 38, 38 }, { 39, 39 }, { 40, 40 }, { 41, 41 }, { 42, 42 },
    { 43, 43 }, { 44, 44 }, { 45, 45 }, { 46, 46 }, { 47, 47 }, { 48, 48 },
    { 49, 49 }, { 50, 50 }, { 51, 51 }, { 52, 52 }, { 53, 53 }, { 54, 54 },
    { 55, 55 }, { 56, 56 }, { 57, 57 }, { 58, 58 }, { 59, 59 }, { 60, 60 },
    { 61, 61 }, { 62, 62 }, { 63, 63 }, { 64, 65 }, { 65, 66 },
};
static const uint8_t wkup_pads[][2] = {
    { 0, 48 }, { 1, 49 }, { 2, 50 }, { 3, 51 }, { 4, 52 }, { 5, 53 },
    { 6, 54 }, { 7, 55 }, { 8, 56 }, { 9, 57 }, { 10, 58 }, { 11, 59 },
    { 12, 60 }, { 13, 61 }, { 14, 62 }, { 15, 63 }, { 16, 0 }, { 17, 1 },
    { 18, 2 }, { 19, 3 }, { 20, 4 }, { 21, 5 }, { 22, 6 }, { 23, 7 },
    { 24, 8 }, { 25, 9 }, { 26, 10 }, { 27, 11 }, { 28, 12 }, { 29, 14 },
    { 30, 15 }, { 31, 16 }, { 32, 17 }, { 33, 18 }, { 34, 19 }, { 35, 20 },
    { 36, 21 }, { 37, 22 }, { 38, 23 }, { 39, 24 }, { 40, 26 }, { 41, 27 },
    { 42, 28 }, { 43, 29 }, { 44, 30 }, { 45, 31 }, { 46, 32 }, { 47, 33 },
    { 48, 34 }, { 49, 100 }, { 50, 36 }, { 51, 37 }, { 52, 38 }, { 53, 39 },
    { 54, 40 }, { 55, 41 }, { 56, 72 }, { 57, 95 }, { 58, 44 }, { 59, 45 },
    { 60, 46 }, { 61, 47 }, { 62, 35 }, { 63, 64 }, { 64, 65 }, { 65, 66 },
    { 66, 96 }, { 67, 97 }, { 68, 71 }, { 69, 42 }, { 70, 43 }, { 87, 67 },
    { 88, 68 },
};

typedef void (*pad_fn)(QTestState *qts, bool wkup, int pin, int pad,
                       uint64_t wr, uint64_t rd);

static void drive(QTestState *qts, bool wkup, int pin, int level)
{
    qtest_set_irq_in(qts, GPIO_PATH(wkup), NULL, pin, level);
}

/* the pad's reset with GPIO mode, VGPIO_SEL 0, no debounce, no wake */
static uint32_t pad_base(QTestState *qts, uint64_t addr)
{
    uint32_t v = qtest_readl(qts, addr);

    return (v & ~(PAD_LOCK | PAD_WKUP_EVT | PAD_WKUP_EN | PAD_WK_LVL_EN |
                  PAD_WK_LVL_POL | PAD_DEBOUNCE_SEL | PAD_VGPIO_SEL |
                  PAD_MUXMODE)) | PAD_GPIO_MODE;
}

static uint32_t evt(QTestState *qts, uint64_t addr)
{
    return qtest_readl(qts, addr) & PAD_WKUP_EVT;
}

static void pad_edge(QTestState *qts, bool wkup, int pin, int pad,
                     uint64_t wr, uint64_t rd)
{
    uint32_t base = pad_base(qts, rd);

    qtest_writel(qts, wr, base);
    drive(qts, wkup, pin, 0);
    qtest_writel(qts, wr, base | PAD_WKUP_EN);
    g_assert_cmphex(qtest_readl(qts, rd), ==, base | PAD_WKUP_EN);
    drive(qts, wkup, pin, 1);
    g_assert_cmphex(qtest_readl(qts, rd), ==,
                    base | PAD_WKUP_EN | PAD_WKUP_EVT);
    g_assert_cmphex(evt(qts, wr), ==, PAD_WKUP_EVT);
    /* WKUP_EVT is read-only: writing it 0 with WKUP_EN keeps it */
    qtest_writel(qts, wr, base | PAD_WKUP_EN);
    g_assert_cmphex(evt(qts, rd), ==, PAD_WKUP_EVT);
    /* WKUP_EN 0 clears it, and no change latches again */
    qtest_writel(qts, wr, base);
    g_assert_cmphex(qtest_readl(qts, rd), ==, base);
    drive(qts, wkup, pin, 0);
    g_assert_cmphex(evt(qts, rd), ==, 0);
}

static void pad_level(QTestState *qts, bool wkup, int pin, int pad,
                      uint64_t wr, uint64_t rd)
{
    uint32_t base = pad_base(qts, rd);

    qtest_writel(qts, wr, base);
    drive(qts, wkup, pin, 1);
    qtest_writel(qts, wr, base | PAD_WKUP_EN | PAD_WK_LVL_EN);
    g_assert_cmphex(evt(qts, rd), ==, 0);
    qtest_writel(qts, wr, base | PAD_WKUP_EN | PAD_WK_LVL_EN |
                 PAD_WK_LVL_POL);
    g_assert_cmphex(evt(qts, rd), ==, PAD_WKUP_EVT);
    qtest_writel(qts, wr, base);
    /* POL 0 latches once the ball goes low */
    qtest_writel(qts, wr, base | PAD_WKUP_EN | PAD_WK_LVL_EN);
    g_assert_cmphex(evt(qts, rd), ==, 0);
    drive(qts, wkup, pin, 0);
    g_assert_cmphex(evt(qts, rd), ==, PAD_WKUP_EVT);
    qtest_writel(qts, wr, base);
    g_assert_cmphex(evt(qts, rd), ==, 0);
}

static void pad_wuen(QTestState *qts, bool wkup, int pin, int pad,
                     uint64_t wr, uint64_t rd)
{
    uint32_t base = pad_base(qts, rd);

    qtest_writel(qts, PMCTRL_IO(wkup), 0);
    qtest_writel(qts, wr, base);
    drive(qts, wkup, pin, 1);
    qtest_writel(qts, wr, base | PAD_WKUP_EN | PAD_WK_LVL_EN |
                 PAD_WK_LVL_POL);
    g_assert_cmphex(evt(qts, rd), ==, 0);
    /* nor does a change while gated */
    drive(qts, wkup, pin, 0);
    drive(qts, wkup, pin, 1);
    g_assert_cmphex(evt(qts, rd), ==, 0);
    qtest_writel(qts, PMCTRL_IO(wkup), GLOBAL_WUEN);
    g_assert_cmphex(evt(qts, rd), ==, PAD_WKUP_EVT);
    qtest_writel(qts, wr, base);
    drive(qts, wkup, pin, 0);
}

static void pad_lock(QTestState *qts, bool wkup, int pin, int pad,
                     uint64_t wr, uint64_t rd)
{
    uint32_t base = pad_base(qts, rd);
    uint32_t locked = base | PAD_LOCK | PAD_WK_LVL_POL;

    qtest_writel(qts, wr, locked);
    g_assert_cmphex(qtest_readl(qts, rd), ==, locked);
    qtest_writel(qts, rd, base);
    qtest_writel(qts, wr, base | PAD_WKUP_EN);
    g_assert_cmphex(qtest_readl(qts, rd), ==, locked);
    g_assert_cmphex(qtest_readl(qts, wr), ==, locked);
}

/*
 * @fn on every GPIO pad, written at Proxy0 and read at Proxy1 for the
 * even pads, the other way round for the odd ones.
 */
static void each_pad(pad_fn fn)
{
    QTestState *qts = qtest_init(MACHINE);

    qtest_writel(qts, PMCTRL_IO(false), GLOBAL_WUEN);
    qtest_writel(qts, PMCTRL_IO(true), GLOBAL_WUEN);
    for (int wkup = 0; wkup < 2; wkup++) {
        const uint8_t (*t)[2] = wkup ? wkup_pads : main_pads;
        size_t n = wkup ? ARRAY_SIZE(wkup_pads) : ARRAY_SIZE(main_pads);

        for (size_t i = 0; i < n; i++) {
            uint64_t a = PAD(wkup, t[i][1]);
            bool odd = t[i][1] & 1;

            fn(qts, wkup, t[i][0], t[i][1], odd ? a + PROXY1 : a,
               odd ? a : a + PROXY1);
        }
    }
    qtest_quit(qts);
}

static void test_edge(void)
{
    each_pad(pad_edge);
}

static void test_level(void)
{
    each_pad(pad_level);
}

static void test_wuen(void)
{
    each_pad(pad_wuen);
}

static void test_lock(void)
{
    each_pad(pad_lock);
}

/* WKUP_GPIO0 / WKUP_GPIO1 register set 2 (pins 64-95), TRM 12.1.2.4 */
#define WKUP_GPIO(i)        ((i) ? 0x42100000ULL : 0x42110000ULL)
#define BINTEN              0x08
#define SET2                (0x10 + 0x28 * 2)
#define G_DIR               (SET2 + 0x00)
#define G_SET_DATA          (SET2 + 0x08)
#define G_CLR_DATA          (SET2 + 0x0c)
#define G_IN_DATA           (SET2 + 0x10)
#define G_SET_RIS_TRIG      (SET2 + 0x14)
#define G_INTSTAT           (SET2 + 0x24)
#define MCU_ADC_CTRL(n)     (0x40f040b0ULL + 4 * (n))
#define GPI_MODE_EN         (1u << 16)
#define DBOUNCE_CFG1        0x43004084ULL
#define ADC_PAD_FIRST       77
#define ADC_PIN_FIRST       71
#define DB_NS               1953125     /* 64 / 32768 s */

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

/* per-pin interrupts of WKUP_GPIO@i's pin @pin so far */
static int pin_irqs(const char *log, int i, int pin)
{
    g_autofree char *what = g_strdup_printf("gpio %d pin %d:", 4 + i, pin);

    return count_in(log, what);
}

static void adc_level(QTestState *qts, int k, int level)
{
    g_autofree char *path = g_strdup_printf("/machine/soc/mcu-adc%d", k / 8);
    g_autofree char *prop = g_strdup_printf("adc-ch%d", k % 8);
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                         "{ 'path': %s, 'property': %s, 'value': %d } }",
                         path, prop, level ? 4095 : 0);

    g_assert(qdict_haskey(r, "return"));
    qobject_unref(r);
}

static uint32_t in_bit(QTestState *qts, int i, int pin)
{
    return qtest_readl(qts, WKUP_GPIO(i) + G_IN_DATA) & BIT(pin % 32);
}

static void test_adc_pads(void)
{
    char *log;
    int fd = g_file_open_tmp("j784s4-ctrlmmr-pads-XXXXXX.log", &log, NULL);
    QTestState *qts;

    g_assert(fd >= 0);
    close(fd);
    qts = qtest_initf(MACHINE " -D %s -trace ti_j784s4_pad_pin_irq", log);
    qtest_writel(qts, MCU_ADC_CTRL(0), GPI_MODE_EN);
    qtest_writel(qts, MCU_ADC_CTRL(1), GPI_MODE_EN);
    qtest_writel(qts, DBOUNCE_CFG1, 1);
    for (int i = 0; i < 2; i++) {
        qtest_writel(qts, WKUP_GPIO(i) + BINTEN, BIT(4) | BIT(5));
    }
    for (int k = 0; k < 16; k++) {
        int pad = ADC_PAD_FIRST + k, pin = ADC_PIN_FIRST + k;
        uint32_t m = BIT(pin % 32);
        uint64_t a = PAD(true, pad);
        uint64_t wr = pad & 1 ? a + PROXY1 : a, rd = pad & 1 ? a : a + PROXY1;
        int before[2];

        /* the fields: LOCK, DEBOUNCE_SEL, VGPIO_SEL only */
        g_assert_cmphex(qtest_readl(qts, rd), ==, 0);
        qtest_writel(qts, wr, 0x7fffffff);
        g_assert_cmphex(qtest_readl(qts, rd), ==, 0x3830);
        qtest_writel(qts, wr, 0);

        /* one pad, read by both instances */
        adc_level(qts, k, 1);
        g_assert_cmphex(in_bit(qts, 0, pin), ==, m);
        g_assert_cmphex(in_bit(qts, 1, pin), ==, m);
        adc_level(qts, k, 0);
        g_assert_cmphex(in_bit(qts, 0, pin), ==, 0);
        g_assert_cmphex(in_bit(qts, 1, pin), ==, 0);

        /* VGPIO_SEL: whose per-pin interrupt leaves */
        for (int i = 0; i < 2; i++) {
            qtest_writel(qts, WKUP_GPIO(i) + G_SET_RIS_TRIG, m);
        }
        for (int sel = 0; sel < 2; sel++) {
            qtest_writel(qts, wr, sel << 4);
            before[0] = pin_irqs(log, 0, pin);
            before[1] = pin_irqs(log, 1, pin);
            adc_level(qts, k, 1);
            g_assert_cmphex(qtest_readl(qts, WKUP_GPIO(0) + G_INTSTAT), ==, m);
            g_assert_cmphex(qtest_readl(qts, WKUP_GPIO(1) + G_INTSTAT), ==, m);
            for (int i = 0; i < 2; i++) {
                g_assert_cmpint(pin_irqs(log, i, pin), ==,
                                before[i] + (i == sel && pin < 84));
                qtest_writel(qts, WKUP_GPIO(i) + G_INTSTAT, m);
            }
            adc_level(qts, k, 0);
        }
        qtest_writel(qts, wr, 0);

        /* DEBOUNCE_SEL 1: DBOUNCE_CFG1's period */
        qtest_writel(qts, wr, 1 << 11);
        g_assert_cmphex(qtest_readl(qts, rd), ==, 1 << 11);
        adc_level(qts, k, 1);
        g_assert_cmphex(in_bit(qts, 0, pin), ==, 0);
        qtest_clock_step(qts, DB_NS - 1000);
        g_assert_cmphex(in_bit(qts, 0, pin), ==, 0);
        qtest_clock_step(qts, 2000);
        g_assert_cmphex(in_bit(qts, 0, pin), ==, m);
        g_assert_cmphex(in_bit(qts, 1, pin), ==, m);
        adc_level(qts, k, 0);
        qtest_clock_step(qts, DB_NS + 1000);
        g_assert_cmphex(in_bit(qts, 0, pin), ==, 0);
        qtest_writel(qts, wr, 0);

        /* an input pad: a GPIO output does not drive it */
        qtest_writel(qts, WKUP_GPIO(0) + G_DIR, ~m);
        qtest_writel(qts, WKUP_GPIO(0) + G_SET_DATA, m);
        g_assert_cmphex(in_bit(qts, 0, pin), ==, 0);
        g_assert_cmphex(in_bit(qts, 1, pin), ==, 0);
        qtest_writel(qts, WKUP_GPIO(0) + G_CLR_DATA, m);
        qtest_writel(qts, WKUP_GPIO(0) + G_DIR, 0xffffffff);
        for (int i = 0; i < 2; i++) {
            qtest_writel(qts, WKUP_GPIO(i) + G_INTSTAT, 0xffffffff);
        }

        /* LOCK */
        qtest_writel(qts, wr, PAD_LOCK | (1 << 4));
        qtest_writel(qts, rd, 0);
        qtest_writel(qts, wr, 0);
        g_assert_cmphex(qtest_readl(qts, rd), ==, PAD_LOCK | (1 << 4));
    }
    qtest_quit(qts);
    unlink(log);
    g_free(log);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-ctrlmmr-pads/wake-edge", test_edge);
    qtest_add_func("/j784s4-ctrlmmr-pads/wake-level", test_level);
    qtest_add_func("/j784s4-ctrlmmr-pads/global-wuen", test_wuen);
    qtest_add_func("/j784s4-ctrlmmr-pads/lock", test_lock);
    qtest_add_func("/j784s4-ctrlmmr-pads/adc-pads", test_adc_pads);
    return g_test_run();
}
