/*
 * QTest: J784S4 GPIO behaviours of TRM SPRUJ52E 12.1.2 not covered by the
 * other GPIO tests (behaviour/gpio.md).
 *
 * - module reset (Table 12-6 GPIO_RST; 5.3.2 Table 5-28: MAIN_PSC_0
 *   psc_mod_mnlp_per_vpfe_rst -> MAIN_GPIO_2/4/6, WKUP_PSC_0
 *   psc_mod_wklp_wkup_gpio_rst -> WKUP_GPIO_0/1, MAIN_GPIO_0 from the
 *   always-on LPSC; 5.2.2: LPSC_PER_VPFE 9, LPSC_wkup_gpio 3): taking the
 *   LPSC to SwRstDisable or SyncReset returns its GPIO modules' registers
 *   to the workbook's reset values (sheet 125: BINTEN 0, DIR all ones,
 *   OUT_DATA 0, RIS/FAL_TRIG 0, INTSTAT 0), the others keep theirs.
 *
 * - the GPIO routers' outputs: every
 *   GPIOMUX_INTRTR0 / WKUP_GPIOMUX_INTRTR0 output at the R5F VIM inputs,
 *   MAIN2MCU_PLS_INTRTR0 and ESM events of TI's interrupt appendix.
 *
 * Expectations from TI's documents only.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"

/* GPIO instances (TRM Table 2-1; sheet 125) */
#define GPIO0           0x00600000ULL
#define GPIO2           0x00610000ULL
#define GPIO4           0x00620000ULL
#define GPIO6           0x00630000ULL
#define WKUP_GPIO0      0x42110000ULL
#define WKUP_GPIO1      0x42100000ULL

/* sheet 125, register set 01 */
#define BINTEN          0x08
#define DIR01           0x10
#define OUT_DATA01      0x14
#define SET_RIS_TRIG01  0x24
#define SET_FAL_TRIG01  0x2c

/* PSCs (sheets 221 PSC0, WKUP_PSC0): PTCMD, PTSTAT, MDSTAT_j, MDCTL_j */
#define MAIN_PSC        0x00400000ULL
#define WKUP_PSC        0x42000000ULL
#define PTCMD           0x120
#define PTSTAT          0x128
#define MDSTAT(j)       (0x800 + 4 * (j))
#define MDCTL(j)        (0xa00 + 4 * (j))
#define LPSC_PER_VPFE   9               /* PSC0, PD 0 (GP_Core_CTL) */
#define LPSC_WKUP_GPIO  3               /* WKUP_PSC0, PD 0 */

#define ST_SWRSTDISABLE 0
#define ST_SYNCRESET    1
#define ST_DISABLE      2
#define ST_ENABLE       3

static const uint64_t gpios[] = {
    GPIO0, GPIO2, GPIO4, GPIO6, WKUP_GPIO0, WKUP_GPIO1,
};

/* Takes LPSC @lpsc of PD 0 of the PSC at @psc to @next (TRM 5.2). */
static void psc_go(QTestState *qts, uint64_t psc, int lpsc, uint32_t next)
{
    uint32_t c = qtest_readl(qts, psc + MDCTL(lpsc));

    qtest_writel(qts, psc + MDCTL(lpsc), (c & ~0x1fu) | next);
    qtest_writel(qts, psc + PTCMD, 1u);
    for (int i = 0; i < 1000; i++) {
        if (!(qtest_readl(qts, psc + PTSTAT) & 1u) &&
            (qtest_readl(qts, psc + MDSTAT(lpsc)) & 0x1f) == next) {
            return;
        }
        qtest_clock_step(qts, 1000);
    }
    g_assert_cmphex(qtest_readl(qts, psc + MDSTAT(lpsc)) & 0x1f, ==, next);
}

static void set_regs(QTestState *qts, uint64_t g)
{
    qtest_writel(qts, g + BINTEN, 0x3);
    qtest_writel(qts, g + DIR01, 0xfffffff0);
    qtest_writel(qts, g + OUT_DATA01, 0x5);
    qtest_writel(qts, g + SET_RIS_TRIG01, 0x100);
    qtest_writel(qts, g + SET_FAL_TRIG01, 0x200);
}

static bool regs_set(QTestState *qts, uint64_t g)
{
    return qtest_readl(qts, g + BINTEN) == 0x3 &&
           qtest_readl(qts, g + DIR01) == 0xfffffff0 &&
           qtest_readl(qts, g + OUT_DATA01) == 0x5 &&
           qtest_readl(qts, g + SET_RIS_TRIG01) == 0x100 &&
           qtest_readl(qts, g + SET_FAL_TRIG01) == 0x200;
}

static void assert_reset(QTestState *qts, uint64_t g)
{
    g_assert_cmphex(qtest_readl(qts, g + BINTEN), ==, 0);
    g_assert_cmphex(qtest_readl(qts, g + DIR01), ==, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, g + OUT_DATA01), ==, 0);
    g_assert_cmphex(qtest_readl(qts, g + SET_RIS_TRIG01), ==, 0);
    g_assert_cmphex(qtest_readl(qts, g + SET_FAL_TRIG01), ==, 0);
}

/* GPIO_RST is the module reset of the GPIO's LPSC */
static void test_lpsc_reset(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    psc_go(qts, MAIN_PSC, LPSC_PER_VPFE, ST_ENABLE);
    psc_go(qts, WKUP_PSC, LPSC_WKUP_GPIO, ST_ENABLE);
    for (int i = 0; i < ARRAY_SIZE(gpios); i++) {
        set_regs(qts, gpios[i]);
        g_assert_true(regs_set(qts, gpios[i]));
    }

    /* SwRstDisable of LPSC 9: GPIO2/4/6 reset, GPIO0 and WKUP kept */
    psc_go(qts, MAIN_PSC, LPSC_PER_VPFE, ST_SWRSTDISABLE);
    assert_reset(qts, GPIO2);
    assert_reset(qts, GPIO4);
    assert_reset(qts, GPIO6);
    g_assert_true(regs_set(qts, GPIO0));
    g_assert_true(regs_set(qts, WKUP_GPIO0));
    g_assert_true(regs_set(qts, WKUP_GPIO1));

    /* SyncReset is a module reset too */
    psc_go(qts, MAIN_PSC, LPSC_PER_VPFE, ST_ENABLE);
    set_regs(qts, GPIO4);
    psc_go(qts, MAIN_PSC, LPSC_PER_VPFE, ST_SYNCRESET);
    assert_reset(qts, GPIO4);

    /* WKUP LPSC 3: WKUP_GPIO0/1 reset, GPIO0 kept */
    psc_go(qts, WKUP_PSC, LPSC_WKUP_GPIO, ST_SWRSTDISABLE);
    assert_reset(qts, WKUP_GPIO0);
    assert_reset(qts, WKUP_GPIO1);
    g_assert_true(regs_set(qts, GPIO0));
    qtest_quit(qts);
}

/*
 * G1, the reading the model takes where TI is silent (HW-VERIFY(gpio) at
 * ti_j784s4_gpio_lpsc()): Disable (clock off, module reset released) is
 * no module reset.
 */
static void test_lpsc_disable_keeps(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    psc_go(qts, MAIN_PSC, LPSC_PER_VPFE, ST_ENABLE);
    set_regs(qts, GPIO6);
    psc_go(qts, MAIN_PSC, LPSC_PER_VPFE, ST_DISABLE);
    psc_go(qts, MAIN_PSC, LPSC_PER_VPFE, ST_ENABLE);
    g_assert_true(regs_set(qts, GPIO6));
    qtest_quit(qts);
}

/*
 * The register bits of the GPIOs without a ball
 * (MAIN 66-143, WKUP 89-143; TRM 5.5.16.3 "reserved") are R/W like the
 * others (sheet 125: DIRnm, OUT_DATAnm R/W, SET/CLR_DATA R/W1TS/R/W1TC,
 * SET/CLR_RIS/FAL_TRIG on all 32 bits of sets 0-3, bits 15:0 of set 4;
 * set 4's bits 31:16 reserved, DIR8 reading FFFFh there).
 */
static void test_unpinned_bits(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    static const struct {
        uint64_t base;
        unsigned set;
        uint32_t bits;          /* the set's bits of GPIOs without a ball */
    } t[] = {
        { GPIO0, 2, 0xfffffffc },       /* GPIO0_66-95 */
        { GPIO6, 3, 0xffffffff },       /* GPIO6_96-127 */
        { GPIO2, 4, 0x0000ffff },       /* GPIO2_128-143 */
        { WKUP_GPIO0, 2, 0xfe000000 },  /* WKUP_GPIO0_89-95 */
        { WKUP_GPIO1, 4, 0x0000ffff },  /* WKUP_GPIO1_128-143 */
    };

    for (int i = 0; i < ARRAY_SIZE(t); i++) {
        uint64_t b = t[i].base + 0x28 * t[i].set;    /* DIR of the set */
        uint32_t u = t[i].bits;
        uint32_t rsv = t[i].set == 4 ? 0xffff0000 : 0;

        qtest_writel(qts, b + DIR01, ~u);
        g_assert_cmphex(qtest_readl(qts, b + DIR01), ==, ~u | rsv);
        qtest_writel(qts, b + DIR01, 0xffffffff);
        qtest_writel(qts, b + OUT_DATA01 + 4, u);           /* SET_DATA */
        g_assert_cmphex(qtest_readl(qts, b + OUT_DATA01), ==, u);
        qtest_writel(qts, b + OUT_DATA01 + 8, u & 0x5555aaaa); /* CLR */
        g_assert_cmphex(qtest_readl(qts, b + OUT_DATA01), ==,
                        u & ~0x5555aaaau);
        qtest_writel(qts, b + OUT_DATA01, 0);
        qtest_writel(qts, b + SET_RIS_TRIG01, u);
        g_assert_cmphex(qtest_readl(qts, b + SET_RIS_TRIG01), ==, u);
        qtest_writel(qts, b + SET_FAL_TRIG01, u);
        g_assert_cmphex(qtest_readl(qts, b + SET_FAL_TRIG01), ==, u);
        qtest_writel(qts, b + SET_RIS_TRIG01 + 4, u);       /* CLR_RIS */
        qtest_writel(qts, b + SET_FAL_TRIG01 + 4, u);       /* CLR_FAL */
        g_assert_cmphex(qtest_readl(qts, b + SET_RIS_TRIG01), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + SET_FAL_TRIG01), ==, 0);
    }
    qtest_quit(qts);
}

/* GPIO routers (sheets 126, 251; TRM 9.3.1) and their destinations */
#define MAIN_GPIOMUX    0x00a00000ULL
#define WKUP_GPIOMUX    0x42200000ULL
#define MAIN2MCU_PLS    0x00a20000ULL
#define MUXCNTL(j)      (4 + 4 * (j))
#define INT_ENABLE      (1u << 16)
#define ESM0            0x00700000ULL
#define WKUP_ESM0       0x42080000ULL
#define ESM_RAW(g)      (0x400 + (g) * 0x20)

/* Router @rtr output @out takes input @in; pulse @in of @rpath */
static void rtr_pulse(QTestState *qts, uint64_t rtr, const char *rpath,
                      int in, int out, bool hold)
{
    qtest_writel(qts, rtr + MUXCNTL(out), INT_ENABLE | in);
    qtest_set_irq_in(qts, rpath, NULL, in, 1);
    if (!hold) {
        qtest_set_irq_in(qts, rpath, NULL, in, 0);
    }
}

/*
 * TI appendix J784S4_Appendix_Public_20250628 sheet
 * 2, 002-interrupts-outputs; sheet 1 for MAIN2MCU_PLS_INTRTR0's inputs):
 * GPIOMUX_INTRTR0_OUTP_OUT_j goes to the MAIN R5FSS cores' INTR_IN_396+j
 * (j 0-15) and 176+j-16 (j 16-31), to MAIN2MCU_PLS_INTRTR0 IN_63+j (and
 * through it to the MCU R5FSS0 cores' INTR_IN_224+k of its output k), and
 * j 0-7 to ESM0 events 664+j; WKUP_GPIOMUX_INTRTR0_OUTP_OUT_j to the MCU
 * R5FSS0 cores' INTR_IN_124+j (j 0-15) and the MAIN R5FSS cores'
 * 488+j-16 (j 16-31), j 8-15 to WKUP_ESM0 events 120+j-8. Every output,
 * driven from GPIO router input 3 (MAIN) / 5 (WKUP).
 */
static void test_router_outputs(void)
{
    QTestState *qts;
    int j;

    qts = qtest_init("-machine j784s4-evm,r5f=all");
    qtest_irq_intercept_in(qts, "/machine/soc/main-r5f0-0-vim");
    for (j = 0; j < 32; j++) {
        int vim = j < 16 ? 396 + j : 176 + j - 16;

        rtr_pulse(qts, MAIN_GPIOMUX, "/machine/soc/main-gpio-intr", 3, j,
                  true);
        g_assert_true(qtest_get_irq(qts, vim));
        qtest_set_irq_in(qts, "/machine/soc/main-gpio-intr", NULL, 3, 0);
        g_assert_false(qtest_get_irq(qts, vim));
        qtest_writel(qts, MAIN_GPIOMUX + MUXCNTL(j), 0);
    }
    qtest_quit(qts);

    qts = qtest_init("-machine j784s4-evm,r5f=all");
    qtest_irq_intercept_in(qts, "/machine/soc/mcu-r5f0-vim");
    for (j = 0; j < 32; j++) {
        /* through MAIN2MCU_PLS_INTRTR0 output 2: MCU R5F INTR_IN_226 */
        qtest_writel(qts, MAIN2MCU_PLS + MUXCNTL(2), INT_ENABLE | (63 + j));
        rtr_pulse(qts, MAIN_GPIOMUX, "/machine/soc/main-gpio-intr", 3, j,
                  true);
        g_assert_true(qtest_get_irq(qts, 226));
        qtest_set_irq_in(qts, "/machine/soc/main-gpio-intr", NULL, 3, 0);
        g_assert_false(qtest_get_irq(qts, 226));
        qtest_writel(qts, MAIN_GPIOMUX + MUXCNTL(j), 0);
    }
    for (j = 0; j < 16; j++) {
        rtr_pulse(qts, WKUP_GPIOMUX, "/machine/soc/wkup-gpio-intr", 5, j,
                  true);
        g_assert_true(qtest_get_irq(qts, 124 + j));
        qtest_set_irq_in(qts, "/machine/soc/wkup-gpio-intr", NULL, 5, 0);
        g_assert_false(qtest_get_irq(qts, 124 + j));
        qtest_writel(qts, WKUP_GPIOMUX + MUXCNTL(j), 0);
    }
    qtest_quit(qts);

    qts = qtest_init("-machine j784s4-evm,r5f=all");
    qtest_irq_intercept_in(qts, "/machine/soc/main-r5f1-1-vim");
    for (j = 16; j < 32; j++) {
        rtr_pulse(qts, WKUP_GPIOMUX, "/machine/soc/wkup-gpio-intr", 5, j,
                  true);
        g_assert_true(qtest_get_irq(qts, 488 + j - 16));
        qtest_set_irq_in(qts, "/machine/soc/wkup-gpio-intr", NULL, 5, 0);
        g_assert_false(qtest_get_irq(qts, 488 + j - 16));
        qtest_writel(qts, WKUP_GPIOMUX + MUXCNTL(j), 0);
    }
    qtest_quit(qts);

    qts = qtest_init("-machine j784s4-evm");
    for (j = 0; j < 8; j++) {
        int ev = 664 + j;

        rtr_pulse(qts, MAIN_GPIOMUX, "/machine/soc/main-gpio-intr", 3, j,
                  false);
        g_assert_cmphex(qtest_readl(qts, ESM0 + ESM_RAW(ev / 32)) &
                        BIT(ev % 32), ==, BIT(ev % 32));
        qtest_writel(qts, MAIN_GPIOMUX + MUXCNTL(j), 0);
    }
    for (j = 8; j < 16; j++) {
        int ev = 120 + j - 8;

        rtr_pulse(qts, WKUP_GPIOMUX, "/machine/soc/wkup-gpio-intr", 5, j,
                  false);
        g_assert_cmphex(qtest_readl(qts, WKUP_ESM0 + ESM_RAW(ev / 32)) &
                        BIT(ev % 32), ==, BIT(ev % 32));
        qtest_writel(qts, WKUP_GPIOMUX + MUXCNTL(j), 0);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-gpio-behav/unpinned-bits", test_unpinned_bits);
    qtest_add_func("/j784s4-gpio-behav/lpsc-reset", test_lpsc_reset);
    qtest_add_func("/j784s4-gpio-behav/lpsc-disable-keeps",
                   test_lpsc_disable_keeps);
    qtest_add_func("/j784s4-gpio-behav/router-outputs", test_router_outputs);
    return g_test_run();
}
