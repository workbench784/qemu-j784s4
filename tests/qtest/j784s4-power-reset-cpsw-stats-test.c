/*
 * QTest: J784S4 TRM SPRUJ52E 5.2 Power, 5.3 Reset
 * behaviours that no other qtest shows:
 *
 * - a new POK threshold settles for 9 us before the PRG takes its
 *   result (TRM 5.2.3.1.1);
 * - MCU_RESETz (here SW_MCU_WARMRST, Table 5-29) passes to MAIN at
 *   once: a MAIN device (TIMER0) is reset with it (TRM 5.3.7.3);
 * - PORz (here SW_MAIN_POR, Table 5-29) resets the MAIN PLLs and
 *   leaves the MCU PLLs (TRM 5.3.8 Table 5-32);
 * and more:
 * - CPSW statistics OCTETFRAMES128T255 and OCTETFRAMES256T511
 *   count frames of those sizes (workbook sheets 69/70, TRM 12.2.2.3.6.19),
 *   with the socket-netdev harness of the independent CPSW tests.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "indep/cpsw-indep-sw.h"

#define WKUP_MMR            0x43000000ULL
#define RESET_SRC_STAT      (WKUP_MMR + 0x50)
#define POR_RST_CTRL        (WKUP_MMR + 0x18170)
#define MCU_WARM_RST_CTRL   (WKUP_MMR + 0x1817c)
#define POK_VDD_CORE_UV     (WKUP_MMR + 0x18110)
#define PRG_PP_MAIN_CTRL    (WKUP_MMR + 0x18210)
#define POK_EN_SEL          (1u << 15)

/* WKUP_ESM0 group 2 raw status: events 64-95 */
#define WKUP_ESM0_RAW2      (0x42080000ULL + 0x400 + 0x20 * 2)
#define EV(e)               (1u << ((e) - 64))

#define TIMER0_TLDR         (0x02400000ULL + 0x40)

#define MCU_PLL(n)          (0x40d00000ULL + (n) * 0x1000)
#define MAIN_PLL(n)         (0x00680000ULL + (n) * 0x1000)
#define PLL_KICK0           0x10
#define PLL_KICK1           0x14
#define PLL_SS_SPREAD       0x44
#define PLL_HSDIV0          0x80

#define US                  1000

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
}

/* RESET_SRC_STAT once @bits are set (the reset runs in the main loop) */
static uint32_t wait_src(QTestState *qts, uint32_t bits)
{
    uint32_t v = 0;

    for (int i = 0; i < 200; i++) {
        v = qtest_readl(qts, RESET_SRC_STAT);
        if ((v & bits) == bits) {
            break;
        }
        qtest_clock_step(qts, 1000);
        g_usleep(10 * 1000);
    }
    return v;
}

static void pll_unlock(QTestState *qts, uint64_t pll)
{
    qtest_writel(qts, pll + PLL_KICK0, 0x68ef3490);
    qtest_writel(qts, pll + PLL_KICK1, 0xd172bc5a);
}

/*
 * TRM 5.2.3.1.1: "the POK threshold settles in 9 us". VDD_CORE UV (PRG_PP
 * MAIN output 2, WKUP_ESM0 event 92), static mode, DEGLITCH_SEL 0 (4
 * samples of 1.25 us). Healthy at trim 0 (0.475 V); a trim of 0x46
 * (1.35 V) fails the 0.8 V rail. Without the settle the event would come
 * after 4 samples (5 us); with it, nothing at 9 us, the event by 20 us.
 */
/* HW-VERIFY(pok): the PRG ignores a POK for the 9 us after its POK_TRIM or OVER_VOLT_DET changes (rounded up to 8 samples of 1.25 us), then the deglitch window starts; TI: TRM SPRUJ52E 5.2.3.1.1 gives the 9 us settle, not what the PRG output does during it; check: on an EVM with WKUP partition 6 unlocked, PRG_PP_MAIN static and enabled, write 0x43018110 = 0x80000046 and read WKUP_ESM0 0x42080440 bit 28 over JTAG at once and 20 us later */
static void test_pok_threshold_settle(void)
{
    QTestState *qts = start();

    qtest_writel(qts, PRG_PP_MAIN_CTRL, 0x0007f | POK_EN_SEL);
    qtest_clock_step(qts, 100 * US);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM0_RAW2), ==, 0);

    qtest_writel(qts, POK_VDD_CORE_UV, 0x80000046);
    qtest_clock_step(qts, 9 * US);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM0_RAW2) & EV(92), ==, 0);
    qtest_clock_step(qts, 11 * US);
    g_assert_cmphex(qtest_readl(qts, WKUP_ESM0_RAW2) & EV(92), ==, EV(92));
    qtest_quit(qts);
}

/*
 * TRM 5.3.7.3: "MCU_RESETz passes to MAIN at once"; Table 5-29:
 * SW_MCU_WARMRST acts as MCU_RESETz. A MAIN device (TIMER0's TLDR) is
 * back at reset after it; RESET_SRC_STAT SW_MCU_WARMRST (bit 0) is set.
 */
static void test_mcu_warm_reaches_main(void)
{
    QTestState *qts = start();

    qtest_writel(qts, TIMER0_TLDR, 0x5a);
    g_assert_cmphex(qtest_readl(qts, TIMER0_TLDR), ==, 0x5a);
    qtest_writel(qts, MCU_WARM_RST_CTRL, 0x60000);
    g_assert_cmphex(wait_src(qts, 1) & 1, ==, 1);
    g_assert_cmphex(qtest_readl(qts, TIMER0_TLDR), ==, 0);
    qtest_quit(qts);
}

/*
 * TRM 5.3.8 Table 5-32: PORz resets the MAIN PLLs, MCU_PORz the MCU
 * PLLs. SW_MAIN_POR (POR_RST_CTRL 4'b0110, Table 5-29) is the software
 * PORz: MAIN PLL14's HSDIV0 goes back to its reset value, MCU PLL0's
 * SS_SPREAD keeps what software wrote.
 */
static void test_porz_main_plls(void)
{
    QTestState *qts = start();
    uint32_t main_reset = qtest_readl(qts, MAIN_PLL(14) + PLL_HSDIV0);
    uint32_t mcu_set;

    pll_unlock(qts, MAIN_PLL(14));
    qtest_writel(qts, MAIN_PLL(14) + PLL_HSDIV0, main_reset ^ 0x5);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL(14) + PLL_HSDIV0), !=,
                    main_reset);
    pll_unlock(qts, MCU_PLL(0));
    qtest_writel(qts, MCU_PLL(0) + PLL_SS_SPREAD, 0x00010001);
    mcu_set = qtest_readl(qts, MCU_PLL(0) + PLL_SS_SPREAD);
    g_assert_cmphex(mcu_set, !=, 0);

    qtest_writel(qts, POR_RST_CTRL, 0x60000);
    g_assert_cmphex(wait_src(qts, 0x8) & 0x8, ==, 0x8);
    g_assert_cmphex(qtest_readl(qts, MAIN_PLL(14) + PLL_HSDIV0), ==,
                    main_reset);
    g_assert_cmphex(qtest_readl(qts, MCU_PLL(0) + PLL_SS_SPREAD), ==,
                    mcu_set);
    qtest_quit(qts);
}

/*
 * Workbook sheet 70 STAT OCTETFRAMES128T255 (+0x70) and OCTETFRAMES256T511
 * (+0x74): frames of 128-255 and 256-511 octets, received and
 * transmitted, on the port (TRM 12.2.2.3.6.19). A 200-byte broadcast
 * (204 on the wire with its CRC) enters CPSW9G port 1 and leaves port 2,
 * then a 300-byte one (304).
 */
#define ST_OCT128_255   0x070
#define ST_OCT256_511   0x074

static void test_cpsw_size_buckets(void)
{
    Sw sw;
    uint8_t f[512], a1[6];

    sw_start(&sw, CPSW9G_BASE, 0x3 << SLOT_9G(1), NULL);
    sw_setup(&sw, 2, 0);
    mac(a1, 0x02, 1);
    g_assert_cmpuint(pstat(&sw, 1, ST_OCT128_255), ==, 0);
    g_assert_cmpuint(pstat(&sw, 1, ST_OCT256_511), ==, 0);
    frame(f, bcast, a1, -1, 0, 0x0806, 200);
    sw_send(&sw, SLOT_9G(1), f, 200);
    g_assert_cmpuint(pstat(&sw, 1, ST_OCT128_255), ==, 1);
    g_assert_cmpuint(pstat(&sw, 2, ST_OCT128_255), ==, 1);
    g_assert_cmpuint(pstat(&sw, 1, ST_OCT256_511), ==, 0);
    frame(f, bcast, a1, -1, 0, 0x0806, 300);
    sw_send(&sw, SLOT_9G(1), f, 300);
    g_assert_cmpuint(pstat(&sw, 1, ST_OCT128_255), ==, 1);
    g_assert_cmpuint(pstat(&sw, 1, ST_OCT256_511), ==, 1);
    g_assert_cmpuint(pstat(&sw, 2, ST_OCT256_511), ==, 1);
    sw_end(&sw);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-power-reset-cpsw-stats/pok-threshold-settle",
                   test_pok_threshold_settle);
    qtest_add_func("/j784s4-power-reset-cpsw-stats/mcu-warm-reaches-main",
                   test_mcu_warm_reaches_main);
    qtest_add_func("/j784s4-power-reset-cpsw-stats/porz-main-plls", test_porz_main_plls);
    qtest_add_func("/j784s4-power-reset-cpsw-stats/cpsw-size-buckets",
                   test_cpsw_size_buckets);
    return g_test_run();
}
