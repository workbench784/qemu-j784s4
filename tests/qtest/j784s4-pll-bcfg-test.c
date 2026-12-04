/*
 * QTest: the J784S4 PLLs at the PM board configuration
 *
 * TI's firmware sets each PLL to its "PLL Defaults" when the PM board
 * configuration (TISCI_MSG_BOARD_CONFIG_PM, 0x000E) is received, except
 * the outputs the "PLL No Reinit Defaults" table excludes: MAIN_0 HSDIV6
 * and MAIN_8, 9, 12, 26, 27, 28 CLKOUT and HSDIV0 (TISCI 12.02.03
 * 5_soc_doc/j784s4/pll_data). TRM SPRUJ52E 4.3.18.6 note: the clocking
 * the boot ROM leaves is what the SPL finds before SYSFW is set up.
 *
 * - /reinit: a guest change to MAIN PLL1 (PER0) M and HSDIV0 is undone
 *   by BOARD_CONFIG_PM; changes to MAIN PLL0 HSDIV6 and MAIN PLL8 HSDIV0
 *   and M (No Reinit) are kept; MAIN PLL8 and PLL12 HSDIV0, which the
 *   boot ROM does not set up, start at the reset 0h and PLL12's stays
 *   so; another board configuration
 *   (BOARD_CONFIG_RM) changes nothing.
 *
 * The request goes from A72_2 (host 12) on secure proxy thread 13 and is
 * answered on 11 (TISCI 12.02.03 J784S4 sec_proxy page).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include "libqtest.h"

#define RT              0x32400000ULL
#define TARGET          0x32c00000ULL
#define STATUS(t)       (RT + 0x1000ULL * (t))
#define DATA(t)         (TARGET + 0x1000ULL * (t))
#define REQ_THREAD      13
#define ANS_THREAD      11
#define HOST            12
#define MSG_BYTES       60

#define BOARD_CONFIG_RM 0x000c
#define BOARD_CONFIG_PM 0x000e

#define MAIN_PLL(n)     (0x00680000ULL + 0x1000ULL * (n))
#define PLL_KICK0       0x10
#define PLL_KICK1       0x14
#define PLL_CTRL        0x20
#define PLL_FREQ_CTRL0  0x30
#define PLL_HSDIV(h)    (0x80 + 4 * (h))
#define CTRL_PLL_EN     (1u << 15)

static bool wait_cur(QTestState *qts, unsigned want)
{
    for (int i = 0; i < 500; i++) {
        if ((qtest_readl(qts, STATUS(ANS_THREAD)) & 0xff) == want) {
            return true;
        }
        qtest_clock_step(qts, 100000);
        g_usleep(1000);
    }
    return false;
}

/* Send a board configuration from A72_2; true: ACK */
static bool board_config(QTestState *qts, uint16_t type)
{
    static uint8_t seq;
    uint8_t b[MSG_BYTES] = { 0 };
    uint8_t r[MSG_BYTES];
    int i;

    while (qtest_readl(qts, STATUS(ANS_THREAD)) & 0xff) {
        qtest_readl(qts, DATA(ANS_THREAD) + 0x3c);
    }
    stw_le_p(&b[0], type);
    b[2] = HOST;
    b[3] = ++seq;
    stl_le_p(&b[4], 1u << 1);           /* ACK on processed */
    stl_le_p(&b[8], 0x80200000);        /* boardcfgp_low */
    stw_le_p(&b[16], 16);               /* boardcfg_size */
    for (i = 0; i < MSG_BYTES / 4; i++) {
        qtest_writel(qts, DATA(REQ_THREAD) + 4 + 4 * i, ldl_le_p(&b[4 * i]));
    }
    g_assert_true(wait_cur(qts, 1));
    for (i = 0; i < MSG_BYTES / 4; i++) {
        stl_le_p(&r[4 * i], qtest_readl(qts, DATA(ANS_THREAD) + 4 + 4 * i));
    }
    g_assert_cmphex(lduw_le_p(&r[0]), ==, type);
    g_assert_cmpuint(r[3], ==, seq);
    return ldl_le_p(&r[4]) & (1u << 1);
}

static void unlock(QTestState *qts, unsigned n)
{
    qtest_writel(qts, MAIN_PLL(n) + PLL_KICK0, 0x68ef3490);
    qtest_writel(qts, MAIN_PLL(n) + PLL_KICK1, 0xd172bc5a);
}

/* A new M the way TI's U-Boot does it: PLL_EN off, M, PLL_EN on */
static void set_m(QTestState *qts, unsigned n, uint32_t m)
{
    uint32_t ctrl = qtest_readl(qts, MAIN_PLL(n) + PLL_CTRL);

    qtest_writel(qts, MAIN_PLL(n) + PLL_CTRL, ctrl & ~CTRL_PLL_EN);
    qtest_writel(qts, MAIN_PLL(n) + PLL_FREQ_CTRL0, m);
    qtest_writel(qts, MAIN_PLL(n) + PLL_CTRL, ctrl);
}

static void test_reinit(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint32_t p1_m, p1_h0, p0_h6, p8_h0, p8_m;

    unlock(qts, 0);
    unlock(qts, 1);
    unlock(qts, 8);
    /* the firmware's defaults the model starts with */
    p1_m = qtest_readl(qts, MAIN_PLL(1) + PLL_FREQ_CTRL0);
    p1_h0 = qtest_readl(qts, MAIN_PLL(1) + PLL_HSDIV(0));
    p0_h6 = qtest_readl(qts, MAIN_PLL(0) + PLL_HSDIV(6));
    p8_h0 = qtest_readl(qts, MAIN_PLL(8) + PLL_HSDIV(0));
    p8_m = qtest_readl(qts, MAIN_PLL(8) + PLL_FREQ_CTRL0);
    g_assert_cmphex(p1_h0 & 0x8000, ==, 0x8000);    /* CLKOUT_EN */
    g_assert_cmphex(p0_h6, ==, 0x8004);             /* the ROM's / 5 */
    /*
     * MAIN PLL8 HSDIV0 (No Reinit): the boot ROM sets up only MCU PLL0-2
     * and MAIN PLL0-3 (TRM SPRUJ52E 4.3.18, HSDIV values 4.3.18.5), so it
     * holds the workbook's reset 0h: CLKOUT_EN clear, divider 0.
     */
    g_assert_cmphex(p8_h0, ==, 0);
    /* so does the DDR PLL's (MAIN PLL12) HSDIV0, also No Reinit */
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL(12) + PLL_HSDIV(0)), ==, 0);

    /* a guest changes them before the PM board configuration */
    set_m(qts, 1, p1_m + 2);
    qtest_writel(qts, MAIN_PLL(1) + PLL_HSDIV(0), 0x8000 | 19);
    qtest_writel(qts, MAIN_PLL(0) + PLL_HSDIV(6), 0x8000 | 7);
    qtest_writel(qts, MAIN_PLL(8) + PLL_HSDIV(0), 0x8000 | 3);
    set_m(qts, 8, p8_m + 2);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL(1) + PLL_FREQ_CTRL0), ==,
                    p1_m + 2);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL(1) + PLL_HSDIV(0)), ==,
                    0x8000 | 19);

    /* another board configuration leaves the PLLs alone */
    g_assert_true(board_config(qts, BOARD_CONFIG_RM));
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL(1) + PLL_FREQ_CTRL0), ==,
                    p1_m + 2);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL(1) + PLL_HSDIV(0)), ==,
                    0x8000 | 19);

    /* the PM one sets the defaults again, the No Reinit outputs aside */
    g_assert_true(board_config(qts, BOARD_CONFIG_PM));
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL(1) + PLL_FREQ_CTRL0), ==, p1_m);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL(1) + PLL_HSDIV(0)), ==, p1_h0);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL(0) + PLL_HSDIV(6)), ==,
                    0x8000 | 7);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL(8) + PLL_HSDIV(0)), ==,
                    0x8000 | 3);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL(8) + PLL_FREQ_CTRL0), ==,
                    p8_m + 2);
    /* the untouched No Reinit HSDIV0 of MAIN PLL12 is not set either */
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL(12) + PLL_HSDIV(0)), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-pll-bcfg/reinit", test_reinit);
    return g_test_run();
}
