/*
 * QTest: J784S4 MMCSD0/1 registers of TRM SPRUJ52E 12.3.6 that the SDHCI
 * model leaves to its register stubs (register workbook sheets 160_MMCSD0
 * and 159_MMCSD1): the UHS-II block of mmc_ctlcfg (0x80-0x120; UHS-II is
 * not supported by MMCSD0/1, TRM 12.3.6.1.2, CAPABILITIES UHS2_SUPPORT 0,
 * so the sheet's reset, field access and the register-level effects it
 * names are all there is: UHS2_SOFTWARE_RESET's resets clear themselves,
 * FORCE_UHSII_ERR_INT_STS sets UHS2_ERR_INTR_STS) and the debug buses
 * MMC_SSCFG_CTL_STAT_2-6 of mmc_sscfg (read-only, TI's resets; their
 * contents are not documented).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

static const struct {
    const char *name;
    uint64_t ctl, ss;
} mmc[] = {
    { "MMCSD0", 0x04f80000ULL, 0x04f88000ULL },
    { "MMCSD1", 0x04fb0000ULL, 0x04fb8000ULL },
};

/* mmc_ctlcfg UHS-II words (sheet 160/159 rows, little-endian halves) */
#define UHS2_SOFTWARE_RESET     0x0c0   /* 16; TIMER_CONTROL at 0x0c2 */
#define UHS2_ERR_INTR_STS       0x0c4
#define UHS2_ERR_INTR_STS_ENA   0x0c8
#define FORCE_UHSII_ERR_INT_STS 0x120
#define UHS2_ERR_MASK           0xf80381bfu
#define CTL_STAT(n)             (0x060 + 4 * ((n) - 1))

/*
 * Each 32-bit word: its reset and what stays after writing all ones (R/W
 * bits; R bits keep the reset). Words of two or more registers:
 * 0x09c XFER_MODE / COMMAND, 0x0b4 MESSAGE_SELECT, 0x0bc
 * DEVICE_INTR_STATUS (W1TC) / DEVICE_SELECT / DEVICE_INT_CODE, 0x0c0
 * SOFTWARE_RESET / TIMER_CONTROL, 0x0e0 SETTINGS_PTR / CAPABILITIES_PTR,
 * 0x0e4 TEST_PTR / SHARED_BUS_CTRL_PTR, 0x0e8 VENDOR_SPECFIC_PTR, 0x108
 * and 0x118 the 64-bit LNK_TRN_SETTINGS / LNK_TRN_CAP.
 */
static const struct {
    uint32_t off, reset, ones;
    const char *name;
} uhs2[] = {
    { 0x080, 0, 0x00007fff, "UHS2_BLOCK_SIZE" },
    { 0x084, 0, 0xffffffff, "UHS2_BLOCK_COUNT" },
    { 0x088, 0, 0xffffffff, "UHS2_COMMAND_PKT 0-3" },
    { 0x08c, 0, 0xffffffff, "UHS2_COMMAND_PKT 4-7" },
    { 0x090, 0, 0xffffffff, "UHS2_COMMAND_PKT 8-11" },
    { 0x094, 0, 0xffffffff, "UHS2_COMMAND_PKT 12-15" },
    { 0x098, 0, 0xffffffff, "UHS2_COMMAND_PKT 16-19" },
    { 0x09c, 0, 0x1fe4c1f3, "UHS2_XFER_MODE / UHS2_COMMAND" },
    { 0x0a0, 0, 0, "UHS2_RESPONSE 0-3" },
    { 0x0a4, 0, 0, "UHS2_RESPONSE 4-7" },
    { 0x0a8, 0, 0, "UHS2_RESPONSE 8-11" },
    { 0x0ac, 0, 0, "UHS2_RESPONSE 12-15" },
    { 0x0b0, 0, 0, "UHS2_RESPONSE 16-19" },
    { 0x0b4, 0, 0x00000003, "UHS2_MESSAGE_SELECT" },
    { 0x0b8, 0, 0, "UHS2_MESSAGE" },
    /* DEV_INT_STS W1TC: nothing set, the ones clear nothing */
    { 0x0bc, 0, 0x008f0000, "UHS2_DEVICE_INTR_STATUS / SELECT / INT_CODE" },
    /* HOST_FULL_RESET, HOST_SDTRAN_RESET: written 1, done at once */
    { 0x0c0, 0, 0x00ff0000, "UHS2_SOFTWARE_RESET / UHS2_TIMER_CONTROL" },
    { 0x0e0, 0x01100100, 0x01100100, "UHS2_SETTINGS_PTR / CAPABILITIES_PTR" },
    { 0x0e4, 0x01300120, 0x01300120, "UHS2_TEST_PTR / SHARED_BUS_CTRL_PTR" },
    { 0x0e8, 0x00000140, 0x00000140, "VENDOR_SPECFIC_PTR" },
    { 0x100, 0, 0x00003f01, "UHS2_GEN_SETTINGS" },
    { 0x104, 0, 0x00ff80c0, "UHS2_PHY_SETTINGS" },
    { 0x108, 0, 0x0003ff00, "UHS2_LNK_TRN_SETTINGS 31:0" },
    { 0x10c, 0, 0x000000ff, "UHS2_LNK_TRN_SETTINGS 63:32" },
    { 0x110, 0x00044f11, 0x00044f11, "UHS2_GEN_CAP" },
    { 0x114, 0x00110000, 0x00110000, "UHS2_PHY_CAP" },
    { 0x118, 0x20000100, 0x20000100, "UHS2_LNK_TRN_CAP 31:0" },
    { 0x11c, 0x00000081, 0x00000081, "UHS2_LNK_TRN_CAP 63:32" },
    /* not physically implemented: reads 0 */
    { 0x120, 0, 0, "FORCE_UHSII_ERR_INT_STS" },
};

/* CTL_STAT_2-6 (mmc_sscfg 0x64-0x74), debug buses: TI's resets, R */
static const uint32_t ctl_stat_reset[7] = { 0, 0, 0x10, 0, 0, 0x8, 0 };

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm -display none");
}

static void test_uhs2_regs(void)
{
    QTestState *q = start();

    for (int k = 0; k < ARRAY_SIZE(mmc); k++) {
        for (int i = 0; i < ARRAY_SIZE(uhs2); i++) {
            uint64_t a = mmc[k].ctl + uhs2[i].off;
            uint32_t v = qtest_readl(q, a);

            if (v != uhs2[i].reset) {
                g_test_message("%s %s (%03xh) resets to %08xh, reads %08xh",
                               mmc[k].name, uhs2[i].name, uhs2[i].off,
                               uhs2[i].reset, v);
            }
            g_assert_cmphex(v, ==, uhs2[i].reset);
            qtest_writel(q, a, 0xffffffff);
            v = qtest_readl(q, a);
            if (v != uhs2[i].ones) {
                g_test_message("%s %s (%03xh) after all ones: %08xh, "
                               "reads %08xh", mmc[k].name, uhs2[i].name,
                               uhs2[i].off, uhs2[i].ones, v);
            }
            g_assert_cmphex(v, ==, uhs2[i].ones);
            qtest_writel(q, a, 0);
            g_assert_cmphex(qtest_readl(q, a), ==, uhs2[i].reset);
        }
        /* the all-ones write to FORCE_UHSII_ERR_INT_STS set every error */
        g_assert_cmphex(qtest_readl(q, mmc[k].ctl + UHS2_ERR_INTR_STS), ==,
                        UHS2_ERR_MASK);
        qtest_writel(q, mmc[k].ctl + UHS2_ERR_INTR_STS, 0xffffffff);
        g_assert_cmphex(qtest_readl(q, mmc[k].ctl + UHS2_ERR_INTR_STS), ==,
                        0);
    }
    qtest_quit(q);
}

/* sheet 160/159 UHS2_SOFTWARE_RESET: "cleared automatically at completion" */
static void test_uhs2_software_reset(void)
{
    QTestState *q = start();

    for (int k = 0; k < ARRAY_SIZE(mmc); k++) {
        uint64_t a = mmc[k].ctl + UHS2_SOFTWARE_RESET;

        qtest_writew(q, a + 2, 0x0055);         /* TIMER_CONTROL, 8 bits */
        qtest_writew(q, a, 0x0001);             /* HOST_FULL_RESET */
        g_assert_cmphex(qtest_readw(q, a), ==, 0);
        qtest_writew(q, a, 0x0002);             /* HOST_SDTRAN_RESET */
        g_assert_cmphex(qtest_readw(q, a), ==, 0);
        g_assert_cmphex(qtest_readl(q, a), ==, 0x00550000);
        qtest_writew(q, a + 2, 0xff00);         /* 15:8 reserved */
        g_assert_cmphex(qtest_readw(q, a + 2), ==, 0);
    }
    qtest_quit(q);
}

/*
 * sheet 160/159 FORCE_UHSII_ERR_INT_STS: each bit written 1 sets that
 * bit of UHS2_ERR_INTR_STS (R/W1TC there); the force reads 0
 */
static void test_uhs2_force_error(void)
{
    QTestState *q = start();

    for (int k = 0; k < ARRAY_SIZE(mmc); k++) {
        uint64_t sts = mmc[k].ctl + UHS2_ERR_INTR_STS;
        uint64_t force = mmc[k].ctl + FORCE_UHSII_ERR_INT_STS;

        g_assert_cmphex(qtest_readl(q, sts), ==, 0);
        qtest_writel(q, force, 0x00000001);     /* bit 0 */
        g_assert_cmphex(qtest_readl(q, sts), ==, 0x00000001);
        g_assert_cmphex(qtest_readl(q, force), ==, 0);
        qtest_writew(q, force + 2, 0x0002);     /* 17 TIMEOUT_DEADLOCK */
        g_assert_cmphex(qtest_readl(q, sts), ==, 0x00020001);
        qtest_writel(q, sts, 0x00000001);       /* W1TC one of them */
        g_assert_cmphex(qtest_readl(q, sts), ==, 0x00020000);
        qtest_writel(q, force, 0xffffffff);     /* only TI's error bits */
        g_assert_cmphex(qtest_readl(q, sts), ==, UHS2_ERR_MASK);
        qtest_writel(q, sts, 0xffffffff);
        g_assert_cmphex(qtest_readl(q, sts), ==, 0);
        /* the enable plays no part in the force (HW-VERIFY in the model) */
        g_assert_cmphex(qtest_readl(q, mmc[k].ctl + UHS2_ERR_INTR_STS_ENA),
                        ==, 0);
    }
    /* each MMCSD's force reaches its own status only */
    qtest_writel(q, mmc[0].ctl + FORCE_UHSII_ERR_INT_STS, 0x10);
    g_assert_cmphex(qtest_readl(q, mmc[0].ctl + UHS2_ERR_INTR_STS), ==, 0x10);
    g_assert_cmphex(qtest_readl(q, mmc[1].ctl + UHS2_ERR_INTR_STS), ==, 0);
    qtest_quit(q);
}

static void test_ctl_stat_debug(void)
{
    QTestState *q = start();

    for (int k = 0; k < ARRAY_SIZE(mmc); k++) {
        for (int n = 2; n <= 6; n++) {
            uint64_t a = mmc[k].ss + CTL_STAT(n);

            g_assert_cmphex(qtest_readl(q, a), ==, ctl_stat_reset[n]);
            qtest_writel(q, a, 0xffffffff);
            g_assert_cmphex(qtest_readl(q, a), ==, ctl_stat_reset[n]);
            qtest_writel(q, a, 0);
            g_assert_cmphex(qtest_readl(q, a), ==, ctl_stat_reset[n]);
        }
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-memif/mmcsd/uhs2-regs", test_uhs2_regs);
    qtest_add_func("/j784s4-memif/mmcsd/uhs2-software-reset",
                   test_uhs2_software_reset);
    qtest_add_func("/j784s4-memif/mmcsd/uhs2-force-error",
                   test_uhs2_force_error);
    qtest_add_func("/j784s4-memif/mmcsd/ctl-stat-debug", test_ctl_stat_debug);
    return g_test_run();
}
