/*
 * QTests for the J784S4 GPIO modules and their pads, by register group:
 * every register of the six instances against TI's register workbook,
 * the per-pin interrupts and VGPIO_SEL, the wake event level, the GPIOMUX
 * routers' outputs to the R5 VIMs, ESMs and the CLEC, the PADCONFIG
 * wake-up latch and the pad debounce.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Expected values: TI's register workbook J784S4_Registers_Public_20250808
 * sheet 125 GPIO0 (reset and access of every field),
 * sheet 76 CTRL_MMR0 (PADCONFIGn, DBOUNCE_CFGn), TRM SPRUJ52E 12.1.2,
 * 5.5.16.3, 5.1.2.15 (Table 5-10), TI's appendix J784S4_Appendix_Public
 * _20250628 (router outputs), TI data sheet SPRSP79D Table 5-1 (pin ->
 * pad). See docs/j784s4/blocks/gpio/registers.md and docs/j784s4/blocks/gpio/model.md.
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"

#define SET(k)              (0x10 + 0x28 * (k))
#define DIR(k)              (SET(k) + 0x00)
#define OUT_DATA(k)         (SET(k) + 0x04)
#define SET_DATA(k)         (SET(k) + 0x08)
#define CLR_DATA(k)         (SET(k) + 0x0c)
#define IN_DATA(k)          (SET(k) + 0x10)
#define SET_RIS_TRIG(k)     (SET(k) + 0x14)
#define CLR_RIS_TRIG(k)     (SET(k) + 0x18)
#define SET_FAL_TRIG(k)     (SET(k) + 0x1c)
#define CLR_FAL_TRIG(k)     (SET(k) + 0x20)
#define INTSTAT(k)          (SET(k) + 0x24)
#define BINTEN              0x08

#define MAIN0               0x00600000ULL
#define MAIN2               0x00610000ULL
#define WKUP0               0x42110000ULL
#define WKUP1               0x42100000ULL       /* below WKUP0 */
#define MAIN4               0x00620000ULL
#define MAIN6               0x00630000ULL
#define MAIN0_PATH          "/machine/soc/main-gpio0"
#define MAIN2_PATH          "/machine/soc/main-gpio2"
#define MAIN4_PATH          "/machine/soc/main-gpio4"
#define WKUP1_PATH          "/machine/soc/wkup-gpio1"
#define WKUP0_PATH          "/machine/soc/wkup-gpio0"

#define MAIN_PAD(n)         (0x0011c000ULL + 4 * (n))
#define WKUP_PAD(n)         (0x4301c000ULL + 4 * (n))
#define DBOUNCE_CFG(k)      (0x43004084ULL + 4 * ((k) - 1))
#define PAD_LOCK            (1u << 31)
#define PAD_WKUP_EVT        (1u << 30)
#define PAD_WKUP_EN         (1u << 29)
#define PAD_DS_PULLTYPE_SEL (1u << 28)      /* WKUP pads only */
#define PAD_DS_PULLUD_EN    (1u << 27)      /* WKUP pads only, active low */
#define PAD_DSOUT_VAL       (1u << 26)
#define PAD_DSOUT_DIS       (1u << 25)
#define PAD_DS_EN           (1u << 24)
#define PAD_ISO_BYP         (1u << 23)
#define PAD_FORCE_DS_EN     (1u << 15)
#define DEEPSLEEP_CTRL      0x43018160ULL       /* WKUP partition 6 */
#define FORCE_DS_MAIN       (1u << 8)
#define FORCE_DS_WKUP       (1u << 0)
#define PAD_TX_DIS          (1u << 21)
#define PAD_PULLTYPESEL     (1u << 17)
#define PAD_PULLUDEN        (1u << 16)      /* active low */
#define PMCTRL_IO(i)        (0x43014084ULL + 4 * (i))   /* 0 WKUP, 1 MAIN */
#define PMCTRL_GLOBAL_WUEN  (1u << 16)
#define PAD_WK_LVL_POL      (1u << 8)
#define PAD_WK_LVL_EN       (1u << 7)
#define PAD_VGPIO(v)        ((v) << 4)
#define PAD_DEBOUNCE(k)     ((k) << 11)
#define PAD_GPIO_MODE       0x7

#define MAIN_GPIOMUX        0x00a00000ULL
#define WKUP_GPIOMUX        0x42200000ULL
#define CMPEVENT_INTRTR     0x00a30000ULL   /* TRM Table 2-1 */
#define NAVSS0_INTR         0x310e0000ULL   /* TRM Table 2-1 */
#define MUXCNTL(j)          (4 + 4 * (j))
#define INT_ENABLE          (1u << 16)
#define ESM0                0x00700000ULL
#define WKUP_ESM0           0x42080000ULL
#define ESM_RAW(g)          (0x400 + (g) * 0x20)

static const uint64_t bases[] = {
    0x00600000, 0x00610000, 0x00620000, 0x00630000, 0x42110000, 0x42100000,
};

/*
 * TRM SPRUJ52E 5.1.2.3: a CTRL_MMR partition takes register writes only
 * after its LOCKn_KICK0/1 got the keys (U-Boot's mmr_unlock()). The pads
 * are partition 7 of CTRL_MMR0 and WKUP_CTRL_MMR0, DBOUNCE_CFGn partition
 * 1 and PMCTRL_IO_n partition 5 of WKUP_CTRL_MMR0. A reset locks again.
 */
static void kick_unlock(QTestState *qts, uint64_t ctrl, int part)
{
    qtest_writel(qts, ctrl + part * 0x4000 + 0x1008, 0x68ef3490);
    qtest_writel(qts, ctrl + part * 0x4000 + 0x100c, 0xd172bc5a);
}

static void unlock_pads(QTestState *qts)
{
    kick_unlock(qts, 0x00100000, 7);
    kick_unlock(qts, 0x43000000, 7);
    kick_unlock(qts, 0x43000000, 1);
    kick_unlock(qts, 0x43000000, 5);
}

static QTestState *init_unlocked(const char *args)
{
    QTestState *qts = qtest_init(args);

    unlock_pads(qts);
    return qts;
}

static int count(const char *text, const char *what)
{
    int n = 0;

    for (const char *p = text; (p = strstr(p, what)); p++) {
        n++;
    }
    return n;
}

static int count_in(const char *logpath, const char *what)
{
    g_autofree char *text = NULL;

    g_assert_true(g_file_get_contents(logpath, &text, NULL, NULL));
    return count(text, what);
}

static QTestState *start_logged(char **logpath, const char *extra)
{
    int fd = g_file_open_tmp("j784s4-gpio-test-XXXXXX.log", logpath, NULL);

    QTestState *qts;

    g_assert(fd >= 0);
    close(fd);
    qts = qtest_initf("-machine j784s4-evm -D %s %s", *logpath, extra);
    unlock_pads(qts);
    return qts;
}

static void stop_logged(QTestState *qts, char *logpath)
{
    qtest_quit(qts);
    unlink(logpath);
    g_free(logpath);
}

static void drive(QTestState *qts, const char *path, int pin, int level)
{
    qtest_set_irq_in(qts, path, NULL, pin, level);
}

/*
 * 1. Every register of every instance: the sheet's reset, then each
 * field's access (R/W, R/W1TS, R/W1TC, R) with no pin driven, the
 * reserved bits of bank 8 and of BINTEN.
 */
static void test_registers(void)
{
    QTestState *qts = init_unlocked("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(bases); i++) {
        uint64_t b = bases[i];
        bool wkup = b >= 0x42000000;

        /* PID 44832905h, PCR 1h: R */
        g_assert_cmphex(qtest_readl(qts, b + 0x00), ==, 0x44832905);
        g_assert_cmphex(qtest_readl(qts, b + 0x04), ==, 0x1);
        qtest_writel(qts, b + 0x00, 0);
        qtest_writel(qts, b + 0x04, 0);
        g_assert_cmphex(qtest_readl(qts, b + 0x00), ==, 0x44832905);
        g_assert_cmphex(qtest_readl(qts, b + 0x04), ==, 0x1);
        /* BINTEN: 15:0 R/W, 31:16 R 0 */
        g_assert_cmphex(qtest_readl(qts, b + BINTEN), ==, 0);
        qtest_writel(qts, b + BINTEN, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + BINTEN), ==, 0xffff);
        qtest_writel(qts, b + BINTEN, 0);
        for (int k = 0; k < 5; k++) {
            uint32_t m = k == 4 ? 0xffff : 0xffffffff;
            uint32_t res = k == 4 ? 0xffff0000 : 0;   /* DIR8 31:16 R FFFFh */

            /* resets */
            g_assert_cmphex(qtest_readl(qts, b + DIR(k)), ==, 0xffffffff);
            for (int r = 0x04; r <= 0x24; r += 4) {
                if (r == 0x10) {
                    continue;
                }
                g_assert_cmphex(qtest_readl(qts, b + SET(k) + r), ==, 0);
            }
            /*
             * 0: wkup_gpio0/1 39 (the shared pad) is PMIC-A's nINT, low
             * after power-up until software clears BIST_PASS_INT and
             * ENABLE_INT (TI SLVUCI2A 6.1; the tps6594 model).
             */
            g_assert_cmphex(qtest_readl(qts, b + IN_DATA(k)), ==, 0);
            /* DIR R/W (outputs everywhere, then inputs again) */
            qtest_writel(qts, b + DIR(k), 0);
            g_assert_cmphex(qtest_readl(qts, b + DIR(k)), ==, res);
            /* OUT_DATA R/W; SET/CLR_DATA read OUT_DATA */
            qtest_writel(qts, b + OUT_DATA(k), 0xa5a5a5a5);
            g_assert_cmphex(qtest_readl(qts, b + OUT_DATA(k)), ==,
                            0xa5a5a5a5 & m);
            g_assert_cmphex(qtest_readl(qts, b + SET_DATA(k)), ==,
                            0xa5a5a5a5 & m);
            g_assert_cmphex(qtest_readl(qts, b + CLR_DATA(k)), ==,
                            0xa5a5a5a5 & m);
            /* SET_DATA W1TS, CLR_DATA W1TC */
            qtest_writel(qts, b + SET_DATA(k), 0x0f0f0f0f);
            g_assert_cmphex(qtest_readl(qts, b + OUT_DATA(k)), ==,
                            0xafafafaf & m);
            qtest_writel(qts, b + CLR_DATA(k), 0xf0000001);
            g_assert_cmphex(qtest_readl(qts, b + OUT_DATA(k)), ==,
                            0x0fafafae & m);
            qtest_writel(qts, b + CLR_DATA(k), 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, b + OUT_DATA(k)), ==, 0);
            qtest_writel(qts, b + DIR(k), 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, b + DIR(k)), ==, 0xffffffff);
            /* IN_DATA R: a write changes nothing */
            qtest_writel(qts, b + IN_DATA(k), 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, b + IN_DATA(k)), ==, 0);
            /* SET/CLR_RIS_TRIG, SET/CLR_FAL_TRIG: W1TS/W1TC of hidden regs */
            qtest_writel(qts, b + SET_RIS_TRIG(k), 0x00ff00ff);
            qtest_writel(qts, b + SET_FAL_TRIG(k), 0xff00ff00);
            g_assert_cmphex(qtest_readl(qts, b + CLR_RIS_TRIG(k)), ==,
                            0x00ff00ff & m);
            g_assert_cmphex(qtest_readl(qts, b + CLR_FAL_TRIG(k)), ==,
                            0xff00ff00 & m);
            qtest_writel(qts, b + CLR_RIS_TRIG(k), 0x000f000f);
            qtest_writel(qts, b + CLR_FAL_TRIG(k), 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, b + SET_RIS_TRIG(k)), ==,
                            0x00f000f0 & m);
            g_assert_cmphex(qtest_readl(qts, b + SET_FAL_TRIG(k)), ==, 0);
            qtest_writel(qts, b + CLR_RIS_TRIG(k), 0xffffffff);
            /* INTSTAT W1TC: nothing latched, a write of 1s keeps 0 */
            qtest_writel(qts, b + INTSTAT(k), 0xffffffff);
            g_assert_cmphex(qtest_readl(qts, b + INTSTAT(k)), ==, 0);
        }
        /* reserved offsets RAZ/WI */
        qtest_writel(qts, b + 0x0c, 0xffffffff);
        g_assert_cmphex(qtest_readl(qts, b + 0x0c), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + 0xd8), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + 0xfc), ==, 0);
        (void)wkup;
    }
    qtest_quit(qts);
}

/*
 * 2. Per-pin interrupts: a pulse per enabled edge, gated by BINTEN, not
 * by INTSTAT, to the router input of the pin (inferred: input n = pin
 * n) from the instance the pad's VGPIO_SEL selects. Counted from the
 * traces ti_k3_gpio_pin_irq and ti_k3_intr_input.
 */
static void test_pin_irq(void)
{
    char *log;
    QTestState *qts = start_logged(&log, "-trace ti_k3_gpio_pin_irq "
                                   "-trace ti_k3_intr_input");

    qtest_writel(qts, MAIN0 + SET_RIS_TRIG(0), BIT(3));
    /* BINTEN off: latched, no per-pin pulse */
    drive(qts, MAIN0_PATH, 3, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, BIT(3));
    g_assert_cmpint(count_in(log, "dev 163 pin 3 irq pulse"), ==, 0);
    drive(qts, MAIN0_PATH, 3, 0);
    /* BINTEN bank 0: a pulse per rising edge, INTSTAT still set */
    qtest_writel(qts, MAIN0 + BINTEN, 0x1);
    drive(qts, MAIN0_PATH, 3, 1);
    drive(qts, MAIN0_PATH, 3, 0);
    drive(qts, MAIN0_PATH, 3, 1);
    g_assert_cmpint(count_in(log, "dev 163 pin 3 irq pulse"), ==, 2);
    g_assert_cmpint(count_in(log, "router 10 input 3 level 1"), ==, 2);
    g_assert_cmpint(count_in(log, "router 10 input 3 level 0"), ==, 2);
    /* VGPIO_SEL of PADCONFIG3 = 1 (GPIO2): GPIO0's pulse stays inside */
    qtest_writel(qts, MAIN_PAD(3), PAD_VGPIO(1) | PAD_GPIO_MODE);
    drive(qts, MAIN0_PATH, 3, 0);
    drive(qts, MAIN0_PATH, 3, 1);
    g_assert_cmpint(count_in(log, "dev 163 pin 3 irq pulse"), ==, 3);
    g_assert_cmpint(count_in(log, "router 10 input 3 level 1"), ==, 2);
    /* ... and GPIO2's reaches the router */
    qtest_writel(qts, MAIN2 + SET_FAL_TRIG(0), BIT(3));
    qtest_writel(qts, MAIN2 + BINTEN, 0x1);
    drive(qts, MAIN2_PATH, 3, 1);
    drive(qts, MAIN2_PATH, 3, 0);
    g_assert_cmpint(count_in(log, "dev 164 pin 3 irq pulse"), ==, 1);
    g_assert_cmpint(count_in(log, "router 10 input 3 level 1"), ==, 3);
    /* GPIO0_64 is on PADCONFIG65 (data sheet), its VGPIO_SEL 0 */
    qtest_writel(qts, MAIN0 + SET_RIS_TRIG(2), BIT(0));
    qtest_writel(qts, MAIN0 + BINTEN, 0x10);
    drive(qts, MAIN0_PATH, 64, 1);
    g_assert_cmpint(count_in(log, "router 10 input 64 level 1"), ==, 1);
    qtest_writel(qts, MAIN_PAD(65), PAD_VGPIO(3) | PAD_GPIO_MODE);
    drive(qts, MAIN0_PATH, 64, 0);
    drive(qts, MAIN0_PATH, 64, 1);
    g_assert_cmpint(count_in(log, "dev 163 pin 64 irq pulse"), ==, 2);
    g_assert_cmpint(count_in(log, "router 10 input 64 level 1"), ==, 1);
    /* wkup_gpio0 pin 5, both edges, to WKUP_GPIOMUX input 5 */
    qtest_writel(qts, WKUP0 + SET_RIS_TRIG(0), BIT(5));
    qtest_writel(qts, WKUP0 + SET_FAL_TRIG(0), BIT(5));
    qtest_writel(qts, WKUP0 + BINTEN, 0x1);
    drive(qts, WKUP0_PATH, 5, 1);
    drive(qts, WKUP0_PATH, 5, 0);
    g_assert_cmpint(count_in(log, "dev 167 pin 5 irq pulse"), ==, 2);
    g_assert_cmpint(count_in(log, "router 177 input 5 level 1"), ==, 2);
    stop_logged(qts, log);
}

/* 3. The wake event level "lvl-irq": high while any INTSTAT bit is set. */
static void test_lvl_irq(void)
{
    QTestState *qts = init_unlocked("-machine j784s4-evm");

    qtest_irq_intercept_out_named(qts, WKUP0_PATH, "lvl-irq");
    /* WKUP_GPIO0_68's pad resets to mux mode 0: GPIO mode, as an input */
    qtest_writel(qts, WKUP_PAD(71), PAD_GPIO_MODE | PAD_TX_DIS);
    qtest_writel(qts, WKUP0 + SET_RIS_TRIG(2), BIT(4));    /* pin 68 */
    g_assert_false(qtest_get_irq(qts, 0));
    drive(qts, WKUP0_PATH, 68, 1);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + INTSTAT(2)), ==, BIT(4));
    g_assert_true(qtest_get_irq(qts, 0));       /* BINTEN plays no part */
    qtest_writel(qts, WKUP0 + INTSTAT(2), BIT(4));
    g_assert_false(qtest_get_irq(qts, 0));
    drive(qts, WKUP0_PATH, 68, 0);
    drive(qts, WKUP0_PATH, 68, 1);
    g_assert_true(qtest_get_irq(qts, 0));
    qtest_system_reset(qts);
    g_assert_false(qtest_get_irq(qts, 0));
    qtest_quit(qts);
}

/*
 * 4. GPIOMUX router outputs to the R5 VIMs (appendix): a router input
 * held high, routed to an output, is seen on the VIM input the appendix
 * names. One VIM intercepted per run (qtest allows one device).
 */
static void route_case(const char *vim, uint64_t router, const char *rpath,
                       int in, int out, int vim_in)
{
    QTestState *qts = init_unlocked("-machine j784s4-evm,r5f=all");

    qtest_irq_intercept_in(qts, vim);
    qtest_writel(qts, router + MUXCNTL(out), in | INT_ENABLE);
    qtest_set_irq_in(qts, rpath, NULL, in, 1);
    g_assert_true(qtest_get_irq(qts, vim_in));
    qtest_set_irq_in(qts, rpath, NULL, in, 0);
    g_assert_false(qtest_get_irq(qts, vim_in));
    qtest_quit(qts);
}

static void test_router_r5(void)
{
    /* WKUP_GPIOMUX OUTP 0-15 -> MCU_R5FSS0 CORE0/1 VIM 124-139 */
    route_case("/machine/soc/mcu-r5f0-vim", WKUP_GPIOMUX,
               "/machine/soc/wkup-gpio-intr", 103, 0, 124);
    route_case("/machine/soc/mcu-r5f1-vim", WKUP_GPIOMUX,
               "/machine/soc/wkup-gpio-intr", 104, 15, 139);
    /* WKUP_GPIOMUX OUTP 16-31 -> MAIN R5 VIM 488-503 */
    route_case("/machine/soc/main-r5f2-1-vim", WKUP_GPIOMUX,
               "/machine/soc/wkup-gpio-intr", 112, 31, 503);
    /* GPIOMUX OUTP 0-15 -> MAIN R5 VIM 396-411, 16-31 -> 176-191 */
    route_case("/machine/soc/main-r5f0-0-vim", MAIN_GPIOMUX,
               "/machine/soc/main-gpio-intr", 145, 2, 398);
    route_case("/machine/soc/main-r5f1-0-vim", MAIN_GPIOMUX,
               "/machine/soc/main-gpio-intr", 172, 16, 176);
}

/* 5. GPIOMUX OUTP 0-7 -> ESM0 664-671, WKUP 8-15 -> WKUP_ESM0 120-127 */
static void test_router_esm(void)
{
    QTestState *qts = init_unlocked("-machine j784s4-evm");

    qtest_writel(qts, MAIN_GPIOMUX + MUXCNTL(7), 3 | INT_ENABLE);
    qtest_set_irq_in(qts, "/machine/soc/main-gpio-intr", NULL, 3, 1);
    qtest_set_irq_in(qts, "/machine/soc/main-gpio-intr", NULL, 3, 0);
    g_assert_cmphex(qtest_readl(qts, ESM0 + ESM_RAW(671 / 32)), ==,
                    BIT(671 % 32));
    qtest_writel(qts, WKUP_GPIOMUX + MUXCNTL(8), 7 | INT_ENABLE);
    qtest_set_irq_in(qts, "/machine/soc/wkup-gpio-intr", NULL, 7, 1);
    qtest_set_irq_in(qts, "/machine/soc/wkup-gpio-intr", NULL, 7, 0);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM0 + ESM_RAW(120 / 32)), ==,
                    BIT(120 % 32));
    qtest_quit(qts);
}

/*
 * 5b. Router outputs to the C7x cluster's CLEC (appendix sheet 2,
 * 002-interrupts-outputs: every router output with a
 * COMPUTE_CLUSTER0_CLEC destination also goes to GIC500SS_SPI_IN_n of
 * the same n, 268 of them): GPIOMUX_INTRTR0 OUTP 8-63 -> CLEC
 * SOC_EVENTS_IN 392-447, WKUP_GPIOMUX_INTRTR0 OUTP 16-31 -> 960-975,
 * CMPEVENT_INTRTR0 OUTP 0-3 -> 544-547, NAVSS0_INTR_0 OUTL 0-63 -> 64-127,
 * 64-127 -> 448-511, 128-191 -> 672-735. The CLEC's unnamed GPIO input n
 * is SOC_EVENTS_IN_n (ti_j784s4_gic_spi_tap()). A route without
 * INT_ENABLE leaves the line low; clearing the source drops it.
 */
static void clec_case(QTestState *qts, uint64_t router, const char *rpath,
                      int in, int out, int clec_in)
{
    qtest_writel(qts, router + MUXCNTL(out), in);
    qtest_set_irq_in(qts, rpath, NULL, in, 1);
    g_assert_false(qtest_get_irq(qts, clec_in));
    qtest_writel(qts, router + MUXCNTL(out), in | INT_ENABLE);
    g_assert_true(qtest_get_irq(qts, clec_in));
    qtest_set_irq_in(qts, rpath, NULL, in, 0);
    g_assert_false(qtest_get_irq(qts, clec_in));
    qtest_writel(qts, router + MUXCNTL(out), 0);
}

static void test_router_clec(void)
{
    QTestState *qts = init_unlocked("-machine j784s4-evm");

    qtest_irq_intercept_in(qts, "/machine/soc/clec");
    clec_case(qts, MAIN_GPIOMUX, "/machine/soc/main-gpio-intr", 145, 8, 392);
    clec_case(qts, MAIN_GPIOMUX, "/machine/soc/main-gpio-intr", 172, 63, 447);
    clec_case(qts, WKUP_GPIOMUX, "/machine/soc/wkup-gpio-intr", 103, 16, 960);
    clec_case(qts, WKUP_GPIOMUX, "/machine/soc/wkup-gpio-intr", 112, 31, 975);
    clec_case(qts, CMPEVENT_INTRTR, "/machine/soc/cmpevent-intr", 0, 0, 544);
    clec_case(qts, CMPEVENT_INTRTR, "/machine/soc/cmpevent-intr", 11, 3, 547);
    clec_case(qts, NAVSS0_INTR, "/machine/soc/main-navss-intr", 0, 0, 64);
    clec_case(qts, NAVSS0_INTR, "/machine/soc/main-navss-intr", 1, 64, 448);
    clec_case(qts, NAVSS0_INTR, "/machine/soc/main-navss-intr", 2, 191, 735);
    qtest_quit(qts);
}

/*
 * 6. PADCONFIG wake-up latch: WKUP_EVT on a change (WK_LVL_EN 0) or on
 * the level (WK_LVL_EN 1) while WKUP_EN, from the instance VGPIO_SEL
 * selects; cleared by WKUP_EN = 0; read-only; LOCK; the deep-sleep
 * controls logged under -d unimp.
 */
static void test_pad_wake(void)
{
    char *log;
    QTestState *qts = start_logged(&log, "-d unimp");
    uint32_t base = PAD_GPIO_MODE;

    /*
     * PMCTRL_IO_1 GLOBAL_WUEN 0 (reset): "All individual IO WUEN are
     * gated" (sheet 76), no pad of the MAIN chain latches; neither does a
     * level that already matches when WKUP_EN is written.
     */
    qtest_writel(qts, MAIN_PAD(7), base | PAD_WKUP_EN);
    qtest_writel(qts, MAIN_PAD(9), base | PAD_WKUP_EN | PAD_WK_LVL_EN);
    drive(qts, MAIN0_PATH, 7, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(7)), ==, base | PAD_WKUP_EN);
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(9)) & PAD_WKUP_EVT, ==, 0);
    /* the WKUP chain's GLOBAL_WUEN (PMCTRL_IO_0) is not the MAIN pads' */
    qtest_writel(qts, PMCTRL_IO(0), PMCTRL_GLOBAL_WUEN);
    drive(qts, MAIN0_PATH, 7, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(7)) & PAD_WKUP_EVT, ==, 0);
    /* GLOBAL_WUEN 1: the level that matches latches at once, a change does */
    qtest_writel(qts, PMCTRL_IO(1), PMCTRL_GLOBAL_WUEN);
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(9)) & PAD_WKUP_EVT, ==,
                    PAD_WKUP_EVT);
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(7)) & PAD_WKUP_EVT, ==, 0);
    drive(qts, MAIN0_PATH, 7, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(7)) & PAD_WKUP_EVT, ==,
                    PAD_WKUP_EVT);
    /* GLOBAL_WUEN back to 0 keeps what is latched */
    qtest_writel(qts, PMCTRL_IO(1), 0);
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(7)) & PAD_WKUP_EVT, ==,
                    PAD_WKUP_EVT);
    qtest_writel(qts, MAIN_PAD(7), base);
    qtest_writel(qts, MAIN_PAD(9), base);
    qtest_writel(qts, PMCTRL_IO(1), PMCTRL_GLOBAL_WUEN);

    /* MAIN PADCONFIG3 = GPIO0_3; no WKUP_EN: nothing latched */
    drive(qts, MAIN0_PATH, 3, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(3)) & PAD_WKUP_EVT, ==, 0);
    qtest_writel(qts, MAIN_PAD(3), base | PAD_WKUP_EN);
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(3)), ==, base | PAD_WKUP_EN);
    /* WKUP_EVT is read-only */
    qtest_writel(qts, MAIN_PAD(3), base | PAD_WKUP_EN | PAD_WKUP_EVT);
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(3)) & PAD_WKUP_EVT, ==, 0);
    drive(qts, MAIN0_PATH, 3, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(3)), ==,
                    base | PAD_WKUP_EN | PAD_WKUP_EVT);
    /* stays set while WKUP_EN; WKUP_EN = 0 clears it */
    qtest_writel(qts, MAIN_PAD(3), base | PAD_WKUP_EN);
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(3)) & PAD_WKUP_EVT, ==,
                    PAD_WKUP_EVT);
    qtest_writel(qts, MAIN_PAD(3), base);
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(3)), ==, base);
    /* level mode: pin low, WK_LVL_POL 0: set at once on the write */
    qtest_writel(qts, MAIN_PAD(3), base | PAD_WKUP_EN | PAD_WK_LVL_EN);
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(3)) & PAD_WKUP_EVT, ==,
                    PAD_WKUP_EVT);
    qtest_writel(qts, MAIN_PAD(3), base);
    /* level mode, POL 1: not while low, set when it goes high */
    qtest_writel(qts, MAIN_PAD(3), base | PAD_WKUP_EN | PAD_WK_LVL_EN |
                 PAD_WK_LVL_POL);
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(3)) & PAD_WKUP_EVT, ==, 0);
    drive(qts, MAIN0_PATH, 3, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(3)) & PAD_WKUP_EVT, ==,
                    PAD_WKUP_EVT);
    qtest_writel(qts, MAIN_PAD(3), base);
    /* an output drives the pad: its own toggle is a change */
    qtest_writel(qts, MAIN_PAD(4), base | PAD_WKUP_EN);
    qtest_writel(qts, MAIN0 + DIR(0), (uint32_t)~BIT(4));
    qtest_writel(qts, MAIN0 + SET_DATA(0), BIT(4));
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(4)) & PAD_WKUP_EVT, ==,
                    PAD_WKUP_EVT);
    /*
     * VGPIO_SEL 1: GPIO2 drives pad 3 (high from outside so far); an
     * output of GPIO0 reaches no pad, GPIO2's does.
     */
    qtest_writel(qts, MAIN_PAD(3), base | PAD_VGPIO(1) | PAD_WKUP_EN);
    qtest_writel(qts, MAIN0 + DIR(0), (uint32_t)~(BIT(3) | BIT(4)));
    qtest_writel(qts, MAIN0 + CLR_DATA(0), BIT(3));
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(3)) & PAD_WKUP_EVT, ==, 0);
    qtest_writel(qts, MAIN2 + DIR(0), (uint32_t)~BIT(3));
    qtest_writel(qts, MAIN2 + CLR_DATA(0), BIT(3));
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(3)) & PAD_WKUP_EVT, ==,
                    PAD_WKUP_EVT);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)) & BIT(3), ==, 0);
    /* WKUP: WKUP_GPIO0_0 is WKUP_PADCONFIG48, WKUP_GPIO0_49 is 100 */
    qtest_writel(qts, WKUP_PAD(48), base | PAD_WKUP_EN);
    qtest_writel(qts, WKUP_PAD(100), base | PAD_WKUP_EN);
    drive(qts, WKUP0_PATH, 0, 1);
    g_assert_cmphex(qtest_readl(qts, WKUP_PAD(48)) & PAD_WKUP_EVT, ==,
                    PAD_WKUP_EVT);
    g_assert_cmphex(qtest_readl(qts, WKUP_PAD(100)) & PAD_WKUP_EVT, ==, 0);
    drive(qts, WKUP0_PATH, 49, 1);
    g_assert_cmphex(qtest_readl(qts, WKUP_PAD(100)) & PAD_WKUP_EVT, ==,
                    PAD_WKUP_EVT);
    /* LOCK: writes refused (WKUP_EN = 0 too), the latch still works */
    qtest_writel(qts, WKUP_PAD(50), base | PAD_WKUP_EN | PAD_LOCK);
    qtest_writel(qts, WKUP_PAD(50), base);
    g_assert_cmphex(qtest_readl(qts, WKUP_PAD(50)), ==,
                    base | PAD_WKUP_EN | PAD_LOCK);
    drive(qts, WKUP0_PATH, 2, 1);       /* WKUP_GPIO0_2: PADCONFIG50 */
    qtest_writel(qts, WKUP_PAD(50), base);
    g_assert_cmphex(qtest_readl(qts, WKUP_PAD(50)), ==,
                    base | PAD_WKUP_EN | PAD_LOCK | PAD_WKUP_EVT);
    /* reset: back to the sheet's reset values */
    qtest_writel(qts, MAIN_PAD(5), base | PAD_DS_EN);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, WKUP_PAD(50)), ==, 0x08254007);
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(3)), ==, 0x08214007);
    stop_logged(qts, log);
}

/*
 * 6a. Shared pads (TRM 5.5.16.3 "GPIO Virtualization"): GPIO0/2/4/6 on
 * the MAIN pads, WKUP_GPIO0/1 on the WKUP pads. One external level per
 * pad, from any instance's in-line; every instance reads it and latches
 * its edges; only the instance VGPIO_SEL selects drives the pad.
 */
static void test_shared_pads(void)
{
    QTestState *qts = init_unlocked("-machine j784s4-evm");

    /* driven from outside on GPIO0's line: all four read it */
    drive(qts, MAIN0_PATH, 5, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, BIT(5));
    g_assert_cmphex(qtest_readl(qts, MAIN2 + IN_DATA(0)), ==, BIT(5));
    g_assert_cmphex(qtest_readl(qts, MAIN4 + IN_DATA(0)), ==, BIT(5));
    g_assert_cmphex(qtest_readl(qts, MAIN6 + IN_DATA(0)), ==, BIT(5));
    g_assert_true(qtest_qom_get_bool(qts, MAIN2_PATH, "pin5"));
    /* GPIO2 as an output, unselected (VGPIO_SEL 0): the pad stays high */
    qtest_writel(qts, MAIN2 + DIR(0), (uint32_t)~BIT(5));
    g_assert_cmphex(qtest_readl(qts, MAIN2 + IN_DATA(0)), ==, BIT(5));
    /* VGPIO_SEL 1: GPIO2 drives its OUT (0) onto the pad */
    qtest_writel(qts, MAIN_PAD(5), PAD_GPIO_MODE | PAD_VGPIO(1));
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN6 + IN_DATA(0)), ==, 0);
    g_assert_false(qtest_qom_get_bool(qts, MAIN0_PATH, "pin5"));
    qtest_writel(qts, MAIN2 + SET_DATA(0), BIT(5));
    g_assert_cmphex(qtest_readl(qts, MAIN4 + IN_DATA(0)), ==, BIT(5));
    /* GPIO0 as an output now reaches no pad */
    qtest_writel(qts, MAIN0 + DIR(0), (uint32_t)~BIT(5));
    qtest_writel(qts, MAIN0 + CLR_DATA(0), BIT(5));
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, BIT(5));
    /* back to VGPIO_SEL 0: GPIO0's OUT 0 drives it */
    qtest_writel(qts, MAIN_PAD(5), PAD_GPIO_MODE);
    g_assert_cmphex(qtest_readl(qts, MAIN2 + IN_DATA(0)), ==, 0);
    qtest_writel(qts, MAIN0 + DIR(0), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, MAIN2 + IN_DATA(0)), ==, BIT(5));
    /* an edge from any instance's line is latched by every instance */
    qtest_writel(qts, MAIN4 + SET_RIS_TRIG(0), BIT(6));
    qtest_writel(qts, MAIN0 + SET_RIS_TRIG(0), BIT(6));
    drive(qts, MAIN2_PATH, 6, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN4 + INTSTAT(0)), ==, BIT(6));
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, BIT(6));
    g_assert_cmphex(qtest_readl(qts, MAIN2 + INTSTAT(0)), ==, 0);
    /*
     * WKUP: WKUP_GPIO1 reads PMIC-A's nINT (pin 39), low until software
     * clears its start-up interrupts (TI SLVUCI2A 6.1)
     */
    g_assert_cmphex(qtest_readl(qts, WKUP1 + IN_DATA(1)), ==, 0);
    /* WKUP_GPIO0_2 on WKUP_PADCONFIG50: VGPIO_SEL 1, then reserved 2 */
    qtest_writel(qts, WKUP1 + DIR(0), (uint32_t)~BIT(2));
    qtest_writel(qts, WKUP1 + SET_DATA(0), BIT(2));
    g_assert_cmphex(qtest_readl(qts, WKUP0 + IN_DATA(0)) & BIT(2), ==, 0);
    qtest_writel(qts, WKUP_PAD(50), PAD_GPIO_MODE | PAD_VGPIO(1));
    g_assert_cmphex(qtest_readl(qts, WKUP0 + IN_DATA(0)) & BIT(2), ==,
                    BIT(2));
    qtest_writel(qts, WKUP_PAD(50), PAD_GPIO_MODE | PAD_VGPIO(2));
    g_assert_cmphex(qtest_readl(qts, WKUP0 + IN_DATA(0)) & BIT(2), ==, 0);
    drive(qts, WKUP1_PATH, 2, 1);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + IN_DATA(0)) & BIT(2), ==,
                    BIT(2));
    /*
     * Every wired pin has a ball (MAIN 0-65, WKUP 0-88 with WKUP_GPIO0_71-86
     * on the ADC pads), so no pin keeps a pad per instance; MAIN pin 70 is
     * not wired (ti-k3-gpio-test unwired pin).
     */
    /*
     * WKUP_GPIO0_71 is MCU_ADC0_AIN0's ball, WKUP_PADCONFIG77 (data sheet
     * SPRSP79D Table 5-1): a shared pad, WKUP_GPIO1 reads it too
     */
    drive(qts, WKUP0_PATH, 71, 1);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + IN_DATA(2)) & BIT(7), ==,
                    BIT(7));
    g_assert_cmphex(qtest_readl(qts, WKUP1 + IN_DATA(2)) & BIT(7), ==,
                    BIT(7));
    /* reset: VGPIO_SEL 0, GPIO0 an input, the outside level kept */
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, MAIN6 + IN_DATA(0)), ==,
                    BIT(5) | BIT(6));
    qtest_quit(qts);

    /* a pull-up given on one instance pulls the shared pad */
    qts = init_unlocked("-machine j784s4-evm"
                     " -global ti-j784s4.main-gpio2-pull-up-lo=0x100");
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, BIT(8));
    g_assert_cmphex(qtest_readl(qts, MAIN6 + IN_DATA(0)), ==, BIT(8));
    qtest_quit(qts);
}

/*
 * 6b. The pad's driver and pulls (sheet 76 PADCONFIGn: TX_DIS "1 - Driver
 * is disabled", PULLUDEN active low, PULLTYPESEL 1 pull-up): at reset
 * (08214007h: TX_DIS 1, no pull) a GPIO output does not reach its pad.
 * The machine's default (pad-electrical=auto with nothing booted: as the
 * hardware); with pad-electrical=off every pad drives and no pad pulls.
 */
static void test_pad_driver(void)
{
    QTestState *qts = init_unlocked("-machine j784s4-evm,pad-electrical=off");
    const uint32_t off = PAD_GPIO_MODE | PAD_TX_DIS;

    /* off: TX_DIS and the pull-up are stored, without effect */
    qtest_writel(qts, MAIN0 + DIR(0), (uint32_t)~BIT(10));
    qtest_writel(qts, MAIN0 + SET_DATA(0), BIT(10));
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, BIT(10));
    qtest_writel(qts, MAIN_PAD(11), off | PAD_PULLTYPESEL);
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(11)), ==,
                    off | PAD_PULLTYPESEL);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, BIT(10));
    qtest_quit(qts);

    qts = init_unlocked("-machine j784s4-evm");

    /* reset state: output 1, driver off, no pull: the pad reads 0 */
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(10)), ==, 0x08214007);
    qtest_writel(qts, MAIN0 + DIR(0), (uint32_t)~BIT(10));
    qtest_writel(qts, MAIN0 + SET_DATA(0), BIT(10));
    g_assert_cmphex(qtest_readl(qts, MAIN0 + OUT_DATA(0)), ==, BIT(10));
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, 0);
    g_assert_false(qtest_qom_get_bool(qts, MAIN0_PATH, "pin10"));
    /* driver on: the output reaches the pad, every instance reads it */
    qtest_writel(qts, MAIN_PAD(10), PAD_GPIO_MODE | PAD_PULLUDEN);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, BIT(10));
    g_assert_cmphex(qtest_readl(qts, MAIN4 + IN_DATA(0)), ==, BIT(10));
    /* driver off, pull-down: 0; pull-up: 1; pull off: 0 */
    qtest_writel(qts, MAIN_PAD(10), off);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, 0);
    qtest_writel(qts, MAIN_PAD(10), off | PAD_PULLTYPESEL);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, BIT(10));
    g_assert_true(qtest_qom_get_bool(qts, MAIN2_PATH, "pin10"));
    qtest_writel(qts, MAIN_PAD(10), off | PAD_PULLTYPESEL | PAD_PULLUDEN);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, 0);
    /* a pull-up is an edge for the GPIO like any other pad change */
    qtest_writel(qts, MAIN0 + SET_RIS_TRIG(0), BIT(10));
    qtest_writel(qts, MAIN_PAD(10), off | PAD_PULLTYPESEL);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, BIT(10));
    /* driver on with a pull-up and output 0: the output wins */
    qtest_writel(qts, MAIN0 + CLR_DATA(0), BIT(10));
    qtest_writel(qts, MAIN_PAD(10), PAD_GPIO_MODE | PAD_PULLTYPESEL);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, 0);
    /* an input with a pull-up reads 1 until something outside drives it */
    qtest_writel(qts, MAIN_PAD(11), off | PAD_PULLTYPESEL);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, BIT(11));
    drive(qts, MAIN0_PATH, 11, 0);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, 0);
    drive(qts, MAIN0_PATH, 11, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, BIT(11));
    drive(qts, MAIN0_PATH, 11, 0);
    /* WKUP_GPIO0_0 on WKUP_PADCONFIG48: pull-up, then WKUP_GPIO1 drives */
    qtest_writel(qts, WKUP_PAD(48), off | PAD_PULLTYPESEL);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + IN_DATA(0)) & 1, ==, 1);
    g_assert_cmphex(qtest_readl(qts, WKUP1 + IN_DATA(0)) & 1, ==, 1);
    qtest_writel(qts, WKUP1 + DIR(0), (uint32_t)~BIT(0));
    qtest_writel(qts, WKUP_PAD(48), PAD_GPIO_MODE | PAD_VGPIO(1) |
                 PAD_PULLTYPESEL);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + IN_DATA(0)) & 1, ==, 0);
    /* WKUP_GPIO0_71's pad (MCU_ADC0_AIN0, an input): no output drives it */
    qtest_writel(qts, WKUP0 + DIR(2), (uint32_t)~BIT(7));
    qtest_writel(qts, WKUP0 + SET_DATA(2), BIT(7));
    g_assert_cmphex(qtest_readl(qts, WKUP0 + IN_DATA(2)) & BIT(7), ==, 0);
    qtest_quit(qts);
}

/*
 * 6c. The pads' wake event into the IO daisy chain (TISCI LPM, sheet 76
 * PMCTRL_IO_0/1): in IO_ONLY_PLUS_DDR a WKUP_EVT of any pad of a chain
 * with GLOBAL_WUEN drives PMIC_WAKE; not while the machine runs.
 */
static void test_pad_chain(void)
{
    QTestState *qts = init_unlocked("-machine j784s4-evm");

    qtest_irq_intercept_out_named(qts, "/machine/soc", "pmic-wake");
    qtest_writel(qts, PMCTRL_IO(1), PMCTRL_GLOBAL_WUEN);
    qtest_writel(qts, MAIN_PAD(12), PAD_GPIO_MODE | PAD_WKUP_EN);
    drive(qts, MAIN0_PATH, 12, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN_PAD(12)) & PAD_WKUP_EVT, ==,
                    PAD_WKUP_EVT);
    g_assert_false(qtest_get_irq(qts, 0));      /* not suspended */
    qtest_quit(qts);
}

/*
 * The isolation controls ISO_BYP / ISO_OVR are logged once per domain;
 * the deep-sleep controls are modelled (test_pad_deep_sleep), not logged.
 */
static void test_pad_unimp_log(void)
{
    char *log;
    QTestState *qts = start_logged(&log, "-d unimp");

    qtest_writel(qts, MAIN_PAD(4), PAD_GPIO_MODE | PAD_DS_EN |
                 PAD_FORCE_DS_EN);
    qtest_writel(qts, MAIN_PAD(5), PAD_GPIO_MODE | PAD_ISO_BYP);
    qtest_writel(qts, MAIN_PAD(6), PAD_GPIO_MODE | PAD_ISO_BYP);
    qtest_writel(qts, WKUP_PAD(5), PAD_GPIO_MODE | (1u << 22));
    qtest_quit(qts);
    g_assert_cmpint(count_in(log, "sets isolation controls"), ==, 2);
    g_assert_cmpint(count_in(log, "MAIN PADCONFIG4:"), ==, 0);
    g_assert_cmpint(count_in(log, "MAIN PADCONFIG5: 0x00800007"), ==, 1);
    g_assert_cmpint(count_in(log, "WKUP PADCONFIG5: 0x00400007"), ==, 1);
    unlink(log);
    g_free(log);
}

static uint32_t main_in(QTestState *qts, uint64_t base, int pin)
{
    return qtest_readl(qts, base + IN_DATA(0)) & BIT(pin);
}

/*
 * 6d. Deep-sleep pad state (sheet 76 PADCONFIG DS_EN, DSOUT_VAL,
 * DSOUT_DIS, DS_PULLUD_EN, DS_PULLTYPE_SEL, FORCE_DS_EN; WKUP_CTRL_MMR0
 * DEEPSLEEP_CTRL FORCE_DS_MAIN / FORCE_DS_WKUP): in deep-sleep mode a
 * DS_EN 1 pad is forced to its OFF-mode value (DSOUT_VAL, or no driver
 * and the off-mode pull with DSOUT_DIS), a DS_EN 0 pad keeps its
 * previous state; the GPIO's own DIR and OUT no longer reach the pad.
 */
static void test_pad_deep_sleep(void)
{
    QTestState *qts = init_unlocked("-machine j784s4-evm");
    const uint32_t on = PAD_GPIO_MODE | PAD_PULLUDEN;   /* driver, no pull */

    kick_unlock(qts, 0x43000000, 6);
    g_assert_cmphex(qtest_readl(qts, DEEPSLEEP_CTRL), ==, 0);

    /* GPIO0_10 drives 0; DS_EN and DSOUT_VAL alone change nothing */
    qtest_writel(qts, MAIN0 + DIR(0), (uint32_t)~BIT(10));
    qtest_writel(qts, MAIN0 + CLR_DATA(0), BIT(10));
    qtest_writel(qts, MAIN_PAD(10), on | PAD_DS_EN | PAD_DSOUT_VAL);
    g_assert_cmphex(main_in(qts, MAIN0, 10), ==, 0);
    /* FORCE_DS_EN: the pad drives DSOUT_VAL, every instance reads it */
    qtest_writel(qts, MAIN0 + SET_RIS_TRIG(0), BIT(10));
    qtest_writel(qts, MAIN_PAD(10), on | PAD_DS_EN | PAD_DSOUT_VAL |
                 PAD_FORCE_DS_EN);
    g_assert_cmphex(main_in(qts, MAIN0, 10), ==, BIT(10));
    g_assert_cmphex(main_in(qts, MAIN4, 10), ==, BIT(10));
    g_assert_true(qtest_qom_get_bool(qts, MAIN0_PATH, "pin10"));
    g_assert_cmphex(qtest_readl(qts, MAIN0 + INTSTAT(0)), ==, BIT(10));
    /* the GPIO's OUT and DIR do not reach it */
    qtest_writel(qts, MAIN0 + SET_DATA(0), BIT(10));
    qtest_writel(qts, MAIN0 + CLR_DATA(0), BIT(10));
    g_assert_cmphex(main_in(qts, MAIN0, 10), ==, BIT(10));
    /* DSOUT_VAL 0 */
    qtest_writel(qts, MAIN_PAD(10), on | PAD_DS_EN | PAD_FORCE_DS_EN);
    g_assert_cmphex(main_in(qts, MAIN0, 10), ==, 0);
    /* DSOUT_DIS: no driver; a MAIN pad keeps its own pull (pull-up) */
    qtest_writel(qts, MAIN_PAD(10), PAD_GPIO_MODE | PAD_PULLTYPESEL |
                 PAD_DS_EN | PAD_DSOUT_DIS | PAD_FORCE_DS_EN);
    g_assert_cmphex(main_in(qts, MAIN0, 10), ==, BIT(10));
    qtest_writel(qts, MAIN_PAD(10), on | PAD_DS_EN | PAD_DSOUT_DIS |
                 PAD_FORCE_DS_EN);
    g_assert_cmphex(main_in(qts, MAIN0, 10), ==, 0);
    /* (no pull from here on: an outside level reaches the pad) */
    drive(qts, MAIN0_PATH, 10, 1);
    g_assert_cmphex(main_in(qts, MAIN0, 10), ==, BIT(10));
    drive(qts, MAIN0_PATH, 10, 0);
    g_assert_cmphex(main_in(qts, MAIN0, 10), ==, 0);
    /* out of deep sleep: the GPIO's output (0) again */
    qtest_writel(qts, MAIN_PAD(10), on | PAD_DS_EN);
    qtest_writel(qts, MAIN0 + SET_DATA(0), BIT(10));
    g_assert_cmphex(main_in(qts, MAIN0, 10), ==, BIT(10));
    qtest_writel(qts, MAIN0 + CLR_DATA(0), BIT(10));
    g_assert_cmphex(main_in(qts, MAIN0, 10), ==, 0);

    /* DS_EN 0: the pad keeps what it drove at entry (1) */
    qtest_writel(qts, MAIN0 + SET_DATA(0), BIT(10));
    qtest_writel(qts, MAIN_PAD(10), on | PAD_FORCE_DS_EN);
    qtest_writel(qts, MAIN0 + CLR_DATA(0), BIT(10));
    g_assert_cmphex(main_in(qts, MAIN0, 10), ==, BIT(10));
    qtest_writel(qts, MAIN0 + DIR(0), 0xffffffff);
    g_assert_cmphex(main_in(qts, MAIN0, 10), ==, BIT(10));
    /* left: the pin is an input now, nothing drives it: 0 */
    qtest_writel(qts, MAIN_PAD(10), on);
    g_assert_cmphex(main_in(qts, MAIN0, 10), ==, 0);
    /* a DS_EN 0 pad that drove nothing at entry stays undriven */
    qtest_writel(qts, MAIN_PAD(10), on | PAD_FORCE_DS_EN);
    qtest_writel(qts, MAIN0 + DIR(0), (uint32_t)~BIT(10));
    qtest_writel(qts, MAIN0 + SET_DATA(0), BIT(10));
    g_assert_cmphex(main_in(qts, MAIN0, 10), ==, 0);
    qtest_writel(qts, MAIN_PAD(10), on);
    g_assert_cmphex(main_in(qts, MAIN0, 10), ==, BIT(10));

    /*
     * DEEPSLEEP_CTRL: WKUP_GPIO0_0 (WKUP_PADCONFIG48) drives 1; DS_EN 1
     * with DSOUT_DIS and the off-mode pull-down (DS_PULLUD_EN 0)
     */
    qtest_writel(qts, WKUP0 + DIR(0), (uint32_t)~BIT(0));
    qtest_writel(qts, WKUP0 + SET_DATA(0), BIT(0));
    qtest_writel(qts, WKUP_PAD(48), on | PAD_DS_EN | PAD_DSOUT_DIS);
    g_assert_cmphex(main_in(qts, WKUP0, 0), ==, 1);
    /* FORCE_DS_MAIN: the MAIN pads only (GPIO0_10 keeps driving 1) */
    qtest_writel(qts, DEEPSLEEP_CTRL, FORCE_DS_MAIN);
    g_assert_cmphex(main_in(qts, WKUP0, 0), ==, 1);
    qtest_writel(qts, MAIN0 + CLR_DATA(0), BIT(10));
    g_assert_cmphex(main_in(qts, MAIN0, 10), ==, BIT(10));
    /* FORCE_DS_WKUP: the WKUP pad's off-mode pull-down, then pull-up */
    qtest_writel(qts, DEEPSLEEP_CTRL, FORCE_DS_MAIN | FORCE_DS_WKUP);
    g_assert_cmphex(main_in(qts, WKUP0, 0), ==, 0);
    g_assert_cmphex(main_in(qts, WKUP1, 0), ==, 0);
    qtest_writel(qts, WKUP_PAD(48), on | PAD_DS_EN | PAD_DSOUT_DIS |
                 PAD_DS_PULLTYPE_SEL);
    g_assert_cmphex(main_in(qts, WKUP0, 0), ==, 1);
    /* off-mode pull disabled (DS_PULLUD_EN 1): nothing drives it */
    qtest_writel(qts, WKUP_PAD(48), on | PAD_DS_EN | PAD_DSOUT_DIS |
                 PAD_DS_PULLTYPE_SEL | PAD_DS_PULLUD_EN);
    g_assert_cmphex(main_in(qts, WKUP0, 0), ==, 0);
    /* both cleared: each pad back to its GPIO's output */
    qtest_writel(qts, WKUP0 + CLR_DATA(0), BIT(0));
    qtest_writel(qts, WKUP0 + SET_DATA(0), BIT(0));
    qtest_writel(qts, DEEPSLEEP_CTRL, 0);
    g_assert_cmphex(main_in(qts, WKUP0, 0), ==, 1);
    g_assert_cmphex(main_in(qts, MAIN0, 10), ==, 0);
    qtest_quit(qts);
}

/*
 * 7. Pad debounce (TRM 5.1.2.15, Table 5-10): DEBOUNCE_SEL k selects
 * DBOUNCE_CFGk; a change reaches the GPIO after the period, a glitch
 * shorter than it is filtered out.
 */
static void test_debounce(void)
{
    QTestState *qts = init_unlocked("-machine j784s4-evm -accel qtest");

    /* DB_CFG 1: 64 cycles of 32.768 kHz = 1953125 ns (1.95 ms) */
    qtest_writel(qts, DBOUNCE_CFG(1), 1);
    g_assert_cmphex(qtest_readl(qts, DBOUNCE_CFG(1)), ==, 1);
    qtest_writel(qts, MAIN_PAD(3), PAD_GPIO_MODE | PAD_DEBOUNCE(1));
    drive(qts, MAIN0_PATH, 3, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, 0);
    qtest_clock_step(qts, 1953000);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, 0);
    qtest_clock_step(qts, 200);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, BIT(3));
    /* a glitch: low for less than the period */
    drive(qts, MAIN0_PATH, 3, 0);
    qtest_clock_step(qts, 1000000);
    drive(qts, MAIN0_PATH, 3, 1);
    qtest_clock_step(qts, 3000000);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, BIT(3));
    /* DB_CFG 33 on DBOUNCE_CFG6: 2 cycles of 20 MHz = 100 ns */
    qtest_writel(qts, DBOUNCE_CFG(6), 33);
    qtest_writel(qts, MAIN_PAD(3), PAD_GPIO_MODE | PAD_DEBOUNCE(6));
    drive(qts, MAIN0_PATH, 3, 0);
    qtest_clock_step(qts, 99);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, BIT(3));
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, 0);
    /* DEBOUNCE_SEL 0: at once; a pin without debounce on wkup too */
    qtest_writel(qts, MAIN_PAD(3), PAD_GPIO_MODE);
    drive(qts, MAIN0_PATH, 3, 1);
    g_assert_cmphex(qtest_readl(qts, MAIN0 + IN_DATA(0)), ==, BIT(3));
    /* WKUP_GPIO0_0 on WKUP_PADCONFIG48, DB_CFG 22: 512 cycles, 15.63 ms */
    qtest_writel(qts, DBOUNCE_CFG(2), 22);
    qtest_writel(qts, WKUP_PAD(48), PAD_GPIO_MODE | PAD_DEBOUNCE(2));
    drive(qts, WKUP0_PATH, 0, 1);
    qtest_clock_step(qts, 15624999);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + IN_DATA(0)) & 1, ==, 0);
    qtest_clock_step(qts, 1);
    g_assert_cmphex(qtest_readl(qts, WKUP0 + IN_DATA(0)) & 1, ==, 1);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-gpio/registers", test_registers);
    qtest_add_func("/j784s4-gpio/pin-irq", test_pin_irq);
    qtest_add_func("/j784s4-gpio/lvl-irq", test_lvl_irq);
    qtest_add_func("/j784s4-gpio/router-r5", test_router_r5);
    qtest_add_func("/j784s4-gpio/router-esm", test_router_esm);
    qtest_add_func("/j784s4-gpio/router-clec", test_router_clec);
    qtest_add_func("/j784s4-gpio/pad-wake", test_pad_wake);
    qtest_add_func("/j784s4-gpio/shared-pads", test_shared_pads);
    qtest_add_func("/j784s4-gpio/pad-driver", test_pad_driver);
    qtest_add_func("/j784s4-gpio/pad-chain", test_pad_chain);
    qtest_add_func("/j784s4-gpio/pad-unimp-log", test_pad_unimp_log);
    qtest_add_func("/j784s4-gpio/pad-deep-sleep", test_pad_deep_sleep);
    qtest_add_func("/j784s4-gpio/debounce", test_debounce);
    return g_test_run();
}
