/*
 * QTest: J784S4 behaviour cases of TRM
 * SPRUJ52E 5.1 Control Module, 5.2 Power, 5.3 Reset that the other
 * tests do not show:
 *
 * - t101/gtc-sw-mcu-warm, t101/gtc-mcu-resetz: 5.3.7.3 step 1i, the
 *   Global Timebase Counter is among the blocks MCU_RESETz does not
 *   reset. An MCU_RESETz-class warm reset (SW_MCU_WARMRST, "equivalent
 *   to MCU_RESETz", Table 5-29; the MCU_RESETz pin) leaves CNTCR,
 *   CNTFID0 and PUSHEVT as software set them and the count runs on.
 * - t101/gtc-mcu-porz: the contrast, MCU_PORz (a QEMU system reset)
 *   resets the GTC (Table 12-485 GTC_POR_RST): CNTCR, CNTFID0, PUSHEVT
 *   and the count read 0 again (the machine boots nothing here, so
 *   CNTCR's reset is TI's 0).
 * - t101/serdes-sw-mcu-warm, t101/serdes-mcu-resetz: 5.3.7.3 step 1e,
 *   the SERDES are among the blocks MCU_RESETz does not reset. On each of
 *   SERDES0, 1, 2 and 4 the WIZ (SERDES_RST PHY_RESET_N, LANECTL1) and
 *   a Torrent register keep what software wrote, and the PHY stays ready
 *   (PMA_CMN_CTRL1 cmn_ready); CTRL_MMR0's SERDES0_LN0_CTRL lane select
 *   is the CTRL_MMR's and returns to its reset (HW-VERIFY(serdes) in
 *   hw/arm/ti-j784s4.c).
 * - t101/serdes-mcu-porz: the contrast, MCU_PORz resets the SERDES.
 *
 * GTC registers from TI's register workbook J784S4_Registers_Public_
 * 20250808 sheet 129 (GTC0), CTRL_MMR registers from sheet 76.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define WKUP_MMR            0x43000000ULL
#define RESET_SRC_STAT      (WKUP_MMR + 0x50)
#define MCU_WARM_RST_CTRL   (WKUP_MMR + 0x1817c)
#define SRC_SW_MCU_WARMRST  (1u << 0)
#define SRC_MCU_RSTZ_PIN    (1u << 8)

#define GTC_CFG0            0x00a80000ULL
#define GTC_CFG1            0x00a90000ULL
#define GTC_PUSHEVT         (GTC_CFG0 + 0x8)
#define GTC_CNTCR           (GTC_CFG1 + 0x0)
#define GTC_CNTCV_LO        (GTC_CFG1 + 0x8)
#define GTC_CNTCV_HI        (GTC_CFG1 + 0xc)
#define GTC_CNTFID0         (GTC_CFG1 + 0x20)
#define CNTCR_EN            (1u << 0)
#define CNTCR_HDBG          (1u << 1)

#define TEST_FID0           19200000u   /* any value: CNTFID0 is storage */
#define TEST_PUSHEVT        20u         /* bit 20: slow enough to model */

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
}

static uint64_t gtc_cv(QTestState *qts)
{
    uint32_t hi, lo, hi2;

    do {
        hi = qtest_readl(qts, GTC_CNTCV_HI);
        lo = qtest_readl(qts, GTC_CNTCV_LO);
        hi2 = qtest_readl(qts, GTC_CNTCV_HI);
    } while (hi != hi2);
    return ((uint64_t)hi << 32) | lo;
}

/* Wait for the RESET_SRC_STAT bits a reset sets (resets run in the loop) */
static uint32_t wait_src(QTestState *qts, uint32_t bits)
{
    uint32_t v = 0;

    for (int i = 0; i < 200; i++) {
        v = qtest_readl(qts, RESET_SRC_STAT);
        if ((v & bits) == bits) {
            break;
        }
        g_usleep(10 * 1000);
    }
    return v;
}

/* Start the GTC with non-reset settings; the count after 1 ms */
static uint64_t gtc_setup(QTestState *qts)
{
    uint64_t c0;

    g_assert_cmphex(qtest_readl(qts, GTC_CNTCR), ==, 0);
    qtest_writel(qts, GTC_CNTFID0, TEST_FID0);
    qtest_writel(qts, GTC_PUSHEVT, TEST_PUSHEVT);
    qtest_writel(qts, GTC_CNTCR, CNTCR_EN | CNTCR_HDBG);
    qtest_clock_step(qts, 1000 * 1000);
    c0 = gtc_cv(qts);
    g_assert_cmpuint(c0, >, 0);
    return c0;
}

/* After a warm reset: the settings kept and the count running on */
static void gtc_kept(QTestState *qts, uint64_t c0)
{
    uint64_t c1, c2;

    g_assert_cmphex(qtest_readl(qts, GTC_CNTCR), ==, CNTCR_EN | CNTCR_HDBG);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTFID0), ==, TEST_FID0);
    g_assert_cmphex(qtest_readl(qts, GTC_PUSHEVT), ==, TEST_PUSHEVT);
    c1 = gtc_cv(qts);
    g_assert_cmpuint(c1, >=, c0);
    qtest_clock_step(qts, 1000 * 1000);
    c2 = gtc_cv(qts);
    g_assert_cmpuint(c2, >, c1);
}

static void test_gtc_sw_mcu_warm(void)
{
    QTestState *qts = start();
    uint64_t c0 = gtc_setup(qts);

    qtest_writel(qts, MCU_WARM_RST_CTRL, 0x60000);
    g_assert_cmphex(wait_src(qts, SRC_SW_MCU_WARMRST) & SRC_SW_MCU_WARMRST,
                    ==, SRC_SW_MCU_WARMRST);
    gtc_kept(qts, c0);
    qtest_quit(qts);
}

static void test_gtc_mcu_resetz(void)
{
    QTestState *qts = start();
    uint64_t c0 = gtc_setup(qts);

    qtest_set_irq_in(qts, "/machine/soc", "mcu-resetz", 0, 0);
    g_assert_cmphex(wait_src(qts, SRC_MCU_RSTZ_PIN) & SRC_MCU_RSTZ_PIN, ==,
                    SRC_MCU_RSTZ_PIN);
    qtest_set_irq_in(qts, "/machine/soc", "mcu-resetz", 0, 1);
    gtc_kept(qts, c0);
    qtest_quit(qts);
}

static void test_gtc_mcu_porz(void)
{
    QTestState *qts = start();

    gtc_setup(qts);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTCR), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GTC_CNTFID0), ==, 0);
    g_assert_cmphex(qtest_readl(qts, GTC_PUSHEVT), ==, 0);
    g_assert_cmpuint(gtc_cv(qts), ==, 0);
    qtest_quit(qts);
}

/* SERDES0, 1, 2 and 4 (WIZ at 0x400, Torrent's 16-bit registers) */
static const uint64_t serdes_base[] = {
    0x05060000ULL, 0x05070000ULL, 0x05020000ULL, 0x05050000ULL,
};
#define WIZ_SERDES_RST      0x40c
#define WIZ_PHY_RESET_N     (1u << 31)
#define WIZ_LANECTL1        0x4c0
#define WIZ_P_ENABLES       0xc0000000u     /* P_ENABLE, P_FORCE_ENABLE */
#define TORRENT_CDB_REG     0x0094          /* a common CDB word: storage */
#define TEST_CDB            0x1234
#define PMA_CMN_CTRL1       0xe000
#define CMN_READY           1u
#define SERDES0_LN0_CTRL    (0x00100000ULL + 0x4080)

/* Bring each SERDES out of reset with non-reset settings */
static void serdes_setup(QTestState *qts)
{
    for (int i = 0; i < ARRAY_SIZE(serdes_base); i++) {
        uint64_t b = serdes_base[i];

        g_assert_cmphex(qtest_readl(qts, b + WIZ_SERDES_RST), ==, 0);
        qtest_writel(qts, b + WIZ_LANECTL1, WIZ_P_ENABLES);
        qtest_writel(qts, b + WIZ_SERDES_RST, WIZ_PHY_RESET_N);
        qtest_writew(qts, b + TORRENT_CDB_REG, TEST_CDB);
        g_assert_cmphex(qtest_readw(qts, b + PMA_CMN_CTRL1) & CMN_READY, ==,
                        CMN_READY);
    }
    qtest_writel(qts, SERDES0_LN0_CTRL, 1);
    g_assert_cmphex(qtest_readl(qts, SERDES0_LN0_CTRL), ==, 1);
}

/* After an MCU_RESETz-class warm reset: every SERDES as it was */
static void serdes_kept(QTestState *qts)
{
    for (int i = 0; i < ARRAY_SIZE(serdes_base); i++) {
        uint64_t b = serdes_base[i];

        g_assert_cmphex(qtest_readl(qts, b + WIZ_SERDES_RST) &
                        WIZ_PHY_RESET_N, ==, WIZ_PHY_RESET_N);
        g_assert_cmphex(qtest_readl(qts, b + WIZ_LANECTL1), ==,
                        WIZ_P_ENABLES);
        g_assert_cmphex(qtest_readw(qts, b + TORRENT_CDB_REG), ==, TEST_CDB);
        g_assert_cmphex(qtest_readw(qts, b + PMA_CMN_CTRL1) & CMN_READY, ==,
                        CMN_READY);
    }
    /* the lane select is CTRL_MMR0's: reset with it */
    g_assert_cmphex(qtest_readl(qts, SERDES0_LN0_CTRL), ==, 0);
}

static void test_serdes_sw_mcu_warm(void)
{
    QTestState *qts = start();

    serdes_setup(qts);
    qtest_writel(qts, MCU_WARM_RST_CTRL, 0x60000);
    g_assert_cmphex(wait_src(qts, SRC_SW_MCU_WARMRST) & SRC_SW_MCU_WARMRST,
                    ==, SRC_SW_MCU_WARMRST);
    serdes_kept(qts);
    qtest_quit(qts);
}

static void test_serdes_mcu_resetz(void)
{
    QTestState *qts = start();

    serdes_setup(qts);
    qtest_set_irq_in(qts, "/machine/soc", "mcu-resetz", 0, 0);
    g_assert_cmphex(wait_src(qts, SRC_MCU_RSTZ_PIN) & SRC_MCU_RSTZ_PIN, ==,
                    SRC_MCU_RSTZ_PIN);
    qtest_set_irq_in(qts, "/machine/soc", "mcu-resetz", 0, 1);
    serdes_kept(qts);
    qtest_quit(qts);
}

static void test_serdes_mcu_porz(void)
{
    QTestState *qts = start();

    serdes_setup(qts);
    qtest_system_reset(qts);
    for (int i = 0; i < ARRAY_SIZE(serdes_base); i++) {
        uint64_t b = serdes_base[i];

        g_assert_cmphex(qtest_readl(qts, b + WIZ_SERDES_RST), ==, 0);
        g_assert_cmphex(qtest_readl(qts, b + WIZ_LANECTL1), ==, 0);
        g_assert_cmphex(qtest_readw(qts, b + TORRENT_CDB_REG), ==, 0);
        g_assert_cmphex(qtest_readw(qts, b + PMA_CMN_CTRL1) & CMN_READY, ==,
                        0);
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-trm-5.3-reset/t101/gtc-sw-mcu-warm",
                   test_gtc_sw_mcu_warm);
    qtest_add_func("/j784s4-trm-5.3-reset/t101/gtc-mcu-resetz",
                   test_gtc_mcu_resetz);
    qtest_add_func("/j784s4-trm-5.3-reset/t101/gtc-mcu-porz",
                   test_gtc_mcu_porz);
    qtest_add_func("/j784s4-trm-5.3-reset/t101/serdes-sw-mcu-warm",
                   test_serdes_sw_mcu_warm);
    qtest_add_func("/j784s4-trm-5.3-reset/t101/serdes-mcu-resetz",
                   test_serdes_mcu_resetz);
    qtest_add_func("/j784s4-trm-5.3-reset/t101/serdes-mcu-porz",
                   test_serdes_mcu_porz);
    return g_test_run();
}
