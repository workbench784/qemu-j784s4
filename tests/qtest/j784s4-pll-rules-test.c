/*
 * QTest for the J784S4 PLLs' programming rules (PLL_CFG, TRM SPRUJ52E
 * 5.4.8; workbook sheets 219/220): what TI rules out is a guest error in
 * the -d guest_errors log, read back after the run.
 *
 * - /postdiv: POST_DIV1 and POST_DIV2 take 1-7 with POST_DIV1 >=
 *   POST_DIV2 (5.4.8.4.1.2.1 note, Table 5-44), checked when CTRL.PLL_EN
 *   turns the PLL on; the PLL still locks.
 * - /vco-range: the VCO, FREF / REF_DIV x (FB_DIV_INT + FRAC / 2^24),
 *   stays within 1500-3200 MHz (Table 5-54), FRAC only in fractional mode
 *   (CTRL.DSM_EN); REF_DIV 0 is reserved.
 * - /ss-cal: the SSMOD and the calibration cannot both be on (5.4.8.4.2
 *   note), whichever is turned on last.
 *
 * MAIN PLL14 (R5FSS, at 0x0068e000) is used: no clock QEMU runs in a
 * qtest depends on it; FREF is the j784s4-evm's 19.2 MHz HFOSC0.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define PLL14           0x0068e000ull
#define PLL_KICK0       0x10
#define PLL_KICK1       0x14
#define PLL_CTRL        0x20
#define PLL_STAT        0x24
#define PLL_FREQ_CTRL0  0x30
#define PLL_FREQ_CTRL1  0x34
#define PLL_DIV_CTRL    0x38
#define PLL_SS_CTRL     0x40
#define PLL_SS_SPREAD   0x44
#define PLL_CAL_CTRL    0x60

#define CTRL_PLL_EN     (1u << 15)
#define CTRL_DSM_EN     (1u << 1)

static QTestState *start(char **log)
{
    GError *err = NULL;
    QTestState *q;
    int fd;

    fd = g_file_open_tmp("j784s4-pll-rules-XXXXXX.log", log, &err);
    g_assert_no_error(err);
    close(fd);
    q = qtest_initf("-machine j784s4-evm -d guest_errors -D %s", *log);
    qtest_writel(q, PLL14 + PLL_KICK0, 0x68ef3490);
    qtest_writel(q, PLL14 + PLL_KICK1, 0xd172bc5a);
    return q;
}

/* Quit @q, then the log's text (freed by the caller) */
static char *finish(QTestState *q, char *log)
{
    GError *err = NULL;
    char *out;

    qtest_quit(q);
    g_assert_true(g_file_get_contents(log, &out, NULL, &err));
    g_assert_no_error(err);
    unlink(log);
    g_free(log);
    return out;
}

static int count(const char *out, const char *needle)
{
    int n = 0;

    for (const char *p = out; (p = strstr(p, needle)); p++) {
        n++;
    }
    return n;
}

/* PLL14 off, @div and @m (and @frac) written, then on again */
static void reprogram(QTestState *q, uint32_t ctrl, uint32_t div,
                      uint32_t m, uint32_t frac)
{
    qtest_writel(q, PLL14 + PLL_CTRL, ctrl & ~CTRL_PLL_EN);
    qtest_writel(q, PLL14 + PLL_DIV_CTRL, div);
    qtest_writel(q, PLL14 + PLL_FREQ_CTRL0, m);
    qtest_writel(q, PLL14 + PLL_FREQ_CTRL1, frac);
    qtest_writel(q, PLL14 + PLL_CTRL, ctrl | CTRL_PLL_EN);
}

static void test_postdiv(void)
{
    char *log, *out;
    QTestState *q = start(&log);
    uint32_t ctrl = qtest_readl(q, PLL14 + PLL_CTRL);
    uint32_t m = qtest_readl(q, PLL14 + PLL_FREQ_CTRL0);
    uint32_t frac = qtest_readl(q, PLL14 + PLL_FREQ_CTRL1);

    g_assert_cmphex(ctrl & CTRL_PLL_EN, ==, CTRL_PLL_EN);

    /* POST_DIV1 1 < POST_DIV2 2: logged; the PLL still locks */
    reprogram(q, ctrl, 0x02010001, m, frac);
    g_assert_cmphex(qtest_readl(q, PLL14 + PLL_DIV_CTRL), ==, 0x02010001);
    qtest_clock_step(q, 10000);         /* 128 cycles of 19.2 MHz: 6.7 us */
    g_assert_cmphex(qtest_readl(q, PLL14 + PLL_STAT) & 1, ==, 1);

    /* POST_DIV1 0 (reserved) */
    reprogram(q, ctrl, 0x01000001, m, frac);
    /* POST_DIV2 0 (reserved) */
    reprogram(q, ctrl, 0x00020001, m, frac);

    /* the rule kept (7 >= 7, 2 >= 1, 1 >= 1): nothing */
    reprogram(q, ctrl, 0x07070001, m, frac);
    reprogram(q, ctrl, 0x01020001, m, frac);
    reprogram(q, ctrl, 0x01010001, m, frac);

    /* a divider written while the PLL runs is checked when it is turned on */
    qtest_writel(q, PLL14 + PLL_DIV_CTRL, 0x03010001);
    qtest_writel(q, PLL14 + PLL_CTRL, ctrl);    /* PLL_EN stays 1 */

    out = finish(q, log);
    g_assert_cmpint(count(out, "POST_DIV1 1, POST_DIV2 2 "), ==, 1);
    g_assert_cmpint(count(out, "POST_DIV1 0, POST_DIV2 1 "), ==, 1);
    g_assert_cmpint(count(out, "POST_DIV1 2, POST_DIV2 0 "), ==, 1);
    g_assert_cmpint(count(out, "PLL enabled with POST_DIV1"), ==, 3);
    g_assert_cmpint(count(out, "VCO at"), ==, 0);
    g_free(out);
}

static void test_vco_range(void)
{
    char *log, *out;
    QTestState *q = start(&log);
    uint32_t ctrl = qtest_readl(q, PLL14 + PLL_CTRL) & ~CTRL_DSM_EN;

    /* integer mode, 19.2 MHz x M */
    reprogram(q, ctrl, 0x01020001, 50, 0);      /* 960 MHz */
    reprogram(q, ctrl, 0x01020001, 78, 0);      /* 1497.6 MHz */
    reprogram(q, ctrl, 0x01020001, 79, 0);      /* 1516.8 MHz: in */
    reprogram(q, ctrl, 0x01020001, 166, 0);     /* 3187.2 MHz: in */
    reprogram(q, ctrl, 0x01020001, 167, 0);     /* 3206.4 MHz */
    /* REF_DIV 2: 19.2 / 2 x 166 = 1593.6 MHz: in */
    reprogram(q, ctrl, 0x01020002, 166, 0);
    /* REF_DIV 2, M 79: 758.4 MHz */
    reprogram(q, ctrl, 0x01020002, 79, 0);
    /* FRAC 0x800000 (0.5) is unused out of fractional mode: 1497.6 MHz */
    reprogram(q, ctrl, 0x01020001, 78, 0x800000);
    /* ... and counts in it (DSM_EN): 19.2 x 78.5 = 1507.2 MHz: in */
    reprogram(q, ctrl | CTRL_DSM_EN, 0x01020001, 78, 0x800000);
    /* REF_DIV 0 (reserved) */
    reprogram(q, ctrl, 0x01020000, 104, 0);

    out = finish(q, log);
    g_assert_cmpint(count(out, "VCO at 960000000 Hz"), ==, 1);
    g_assert_cmpint(count(out, "VCO at 1497600000 Hz"), ==, 2);
    g_assert_cmpint(count(out, "VCO at 3206400000 Hz"), ==, 1);
    g_assert_cmpint(count(out, "VCO at 758400000 Hz"), ==, 1);
    g_assert_cmpint(count(out, "VCO at"), ==, 5);
    g_assert_cmpint(count(out, "REF_DIV 0 (reserved)"), ==, 1);
    g_assert_cmpint(count(out, "PLL enabled with POST_DIV1"), ==, 0);
    g_free(out);
}

static void test_ss_cal(void)
{
    const char *needle = "spread spectrum and calibration enabled together";
    char *log, *out;
    QTestState *q = start(&log);

    /* the SSMOD on (down spread 1.0 %), then the calibration: logged */
    qtest_writel(q, PLL14 + PLL_SS_SPREAD, 0x0001000a);
    qtest_writel(q, PLL14 + PLL_SS_CTRL, 0x00000010);
    qtest_writel(q, PLL14 + PLL_CAL_CTRL, 0x80020000);
    /* the SSMOD bypassed: nothing; on again with CAL_EN set: logged */
    qtest_writel(q, PLL14 + PLL_SS_CTRL, 0x80000010);
    qtest_writel(q, PLL14 + PLL_SS_CTRL, 0x00000010);
    /* the calibration off: nothing */
    qtest_writel(q, PLL14 + PLL_CAL_CTRL, 0x00020000);
    qtest_writel(q, PLL14 + PLL_SS_CTRL, 0x00000010);
    /* the SSMOD in reset (SS_CTRL.RESET) with CAL_EN: nothing */
    qtest_writel(q, PLL14 + PLL_SS_CTRL, 0x00008010);
    qtest_writel(q, PLL14 + PLL_CAL_CTRL, 0x80020000);

    out = finish(q, log);
    g_assert_cmpint(count(out, needle), ==, 2);
    g_free(out);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-pll-rules/postdiv", test_postdiv);
    qtest_add_func("/j784s4-pll-rules/vco-range", test_vco_range);
    qtest_add_func("/j784s4-pll-rules/ss-cal", test_ss_cal);
    return g_test_run();
}
