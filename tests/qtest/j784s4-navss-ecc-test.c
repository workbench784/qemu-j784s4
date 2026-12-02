/*
 * QTest: the J784S4 NAVSS ECC aggregators that have no sheet in TI's
 * register workbook (TRM 12.10.6, appendix sheet 9): NAVSS0 MODSS
 * (0x31000000), NAVSS0 UDMASS (0x31001000), NAVSS0 NBSS (0x03701000) and
 * MCU_NAVSS0 MODSS (0x28380000). Each at its address with REV and the
 * sheet 9 RAM count in NUM_RAMS, the MAIN NAVSS pair also at the
 * NAVSS0_VIRT_ALIAS_n windows (TRM 2.1); status and enable to the ESM
 * events of appendix 002-interrupts-outputs; an interconnect injection on
 * RAM 0 (EDC group 1, sheet 9) and an ECC wrapper injection.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define ESM0        0x00700000ULL
#define MCU_ESM0    0x40800000ULL

/* aggregator registers (TRM 12.10.6.3) */
#define EA_REV          0x000
#define EA_VECTOR       0x008
#define EA_STAT         0x00c
#define EA_SEC_STATUS0  0x040
#define EA_SEC_EN_SET0  0x080
#define EA_DED_STATUS0  0x140
#define EA_DED_EN_SET0  0x180
/* endpoint registers by VECTOR */
#define EP_CTRL         0x14            /* ECC_CTRL / ECC_CBASS_CTRL */
#define EP_ERR_CTRL1    0x18
#define CTRL_BASE       0x187           /* ECC_CTRL reset, ECC mode */
#define CTRL_FORCE_SEC  (1u << 3)
#define CBASS_CHECK     0x2
#define CBASS_FORCE_SE  0x8
#define CBASS_FORCE_DE  0x10

static const struct {
    const char *name;
    uint64_t addr;
    uint32_t rev, num_rams;
    uint64_t esm;
    int corr, uncorr;
    int wrapper;        /* an ECC wrapper RAM ID (sheet 9), -1 none */
} aggr[] = {
    { "navss0_modss_ecc_aggr_0", 0x31000000, 0x66a03a01, 105,
      ESM0, 160, 161, 3 },
    { "navss0_udmass_ecc_aggr_0", 0x31001000, 0x66a03a01, 176,
      ESM0, 162, 163, 132 },
    { "navss0_nbss_ecc_aggr_0", 0x03701000, 0x66a03a01, 48,
      ESM0, 164, 165, -1 },
    { "mcu_navss0_modss_ecc_aggr0", 0x28380000, 0x66a02a01, 59,
      MCU_ESM0, 40, 41, 19 },
};

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");
}

static bool esm_raw(QTestState *q, uint64_t esm, int ev)
{
    return qtest_readl(q, esm + 0x400 + (ev / 32) * 0x20) & (1u << (ev % 32));
}

static void test_reset(void)
{
    QTestState *q = start();

    for (int i = 0; i < ARRAY_SIZE(aggr); i++) {
        g_test_message("%s @0x%" PRIx64, aggr[i].name, aggr[i].addr);
        g_assert_cmphex(qtest_readl(q, aggr[i].addr + EA_REV), ==,
                        aggr[i].rev);
        g_assert_cmpuint(qtest_readl(q, aggr[i].addr + EA_STAT) & 0x7ff, ==,
                         aggr[i].num_rams);
        g_assert_cmphex(qtest_readl(q, aggr[i].addr + EA_SEC_STATUS0), ==, 0);
        g_assert_cmphex(qtest_readl(q, aggr[i].addr + EA_DED_STATUS0), ==, 0);
    }
    /* NAVSS0_VIRT_ALIAS_n_ECCAGGR0 / _UDMASS_ECCAGGR_CFG (TRM 2.1) */
    for (int n = 0; n < 16; n += 15) {
        uint64_t a = 0x4b00000000ULL + 0x10000000ULL * n;

        g_assert_cmpuint(qtest_readl(q, a + 0x01000000 + EA_STAT) & 0x7ff,
                         ==, 105);
        g_assert_cmpuint(qtest_readl(q, a + 0x01001000 + EA_STAT) & 0x7ff,
                         ==, 176);
    }
    qtest_writel(q, 0x4b11000000ULL + EA_SEC_EN_SET0, 4);
    g_assert_cmphex(qtest_readl(q, 0x31000000 + EA_SEC_EN_SET0), ==, 4);
    qtest_quit(q);
}

/* status (R/W1TS) and enable -> the level -> the ESM event */
static void test_esm(void)
{
    QTestState *q = start();

    for (int i = 0; i < ARRAY_SIZE(aggr); i++) {
        uint64_t b = aggr[i].addr;
        uint32_t last = aggr[i].num_rams - 1;

        g_test_message("%s -> %s %d / %d", aggr[i].name,
                       aggr[i].esm == ESM0 ? "ESM0" : "MCU_ESM0",
                       aggr[i].corr, aggr[i].uncorr);
        g_assert_false(esm_raw(q, aggr[i].esm, aggr[i].corr));
        qtest_writel(q, b + EA_SEC_STATUS0, 1);
        g_assert_false(esm_raw(q, aggr[i].esm, aggr[i].corr));
        qtest_writel(q, b + EA_SEC_EN_SET0, 1);
        g_assert_true(esm_raw(q, aggr[i].esm, aggr[i].corr));
        /* the last RAM's DED bit exists, the one past it does not */
        g_assert_false(esm_raw(q, aggr[i].esm, aggr[i].uncorr));
        qtest_writel(q, b + EA_DED_EN_SET0 + 4 * (last / 32),
                     3u << (last % 32));
        qtest_writel(q, b + EA_DED_STATUS0 + 4 * (last / 32),
                     3u << (last % 32));
        g_assert_cmphex(qtest_readl(q, b + EA_DED_STATUS0 + 4 * (last / 32)),
                        ==, 1u << (last % 32));
        g_assert_true(esm_raw(q, aggr[i].esm, aggr[i].uncorr));
    }
    qtest_quit(q);
}

static void ep_write(QTestState *q, uint64_t b, uint32_t ram, uint32_t off,
                     uint32_t v)
{
    qtest_writel(q, b + EA_VECTOR, ram);
    qtest_writel(q, b + off, v);
}

/*
 * RAM 0 of each is the aggregator's own EDC_CTRL interconnect endpoint
 * (sheet 9: group 1 a 32-bit error detect and correct checker): FORCE_SE
 * is a corrected error, FORCE_DE an uncorrected one; an ECC wrapper's
 * FORCE_SEC (no RAM in the model) reports at once.
 */
static void test_inject(void)
{
    for (int i = 0; i < ARRAY_SIZE(aggr); i++) {
        QTestState *q = start();
        uint64_t b = aggr[i].addr;
        int w = aggr[i].wrapper;

        g_test_message("%s", aggr[i].name);
        qtest_writel(q, b + EA_SEC_EN_SET0, 1);
        qtest_writel(q, b + EA_DED_EN_SET0, 1);
        ep_write(q, b, 0, EP_CTRL, CBASS_CHECK);
        ep_write(q, b, 0, EP_ERR_CTRL1, (7u << 16) | 1);
        ep_write(q, b, 0, EP_CTRL, CBASS_CHECK | CBASS_FORCE_SE);
        g_assert_cmphex(qtest_readl(q, b + EA_SEC_STATUS0), ==, 1);
        g_assert_true(esm_raw(q, aggr[i].esm, aggr[i].corr));
        g_assert_false(esm_raw(q, aggr[i].esm, aggr[i].uncorr));
        ep_write(q, b, 0, EP_CTRL, CBASS_CHECK | CBASS_FORCE_DE);
        g_assert_cmphex(qtest_readl(q, b + EA_DED_STATUS0), ==, 1);
        g_assert_true(esm_raw(q, aggr[i].esm, aggr[i].uncorr));
        if (w >= 0) {
            uint64_t st = b + EA_SEC_STATUS0 + 4 * (w / 32);

            qtest_writel(q, b + EA_SEC_EN_SET0 + 4 * (w / 32),
                         1u << (w % 32));
            ep_write(q, b, w, EP_CTRL, CTRL_BASE | CTRL_FORCE_SEC);
            g_assert_cmphex(qtest_readl(q, st) & (1u << (w % 32)), ==,
                            1u << (w % 32));
        }
        qtest_quit(q);
    }
}

static uint32_t ep_read(QTestState *q, uint64_t b, uint32_t ram, uint32_t off)
{
    qtest_writel(q, b + EA_VECTOR, ram | (off << 16) | 0x8000);
    g_assert_cmphex(qtest_readl(q, b + EA_VECTOR) & 0x01000000, ==,
                    0x01000000);
    return qtest_readl(q, b + off);
}

/*
 * The aggregator's own parity / timeout counts (ECC_AGGR_STATUS) raise
 * ECC_DED_INT when enabled in ECC_AGGR_ENABLE (TRM 12.10.6.1.1,
 * 12.10.6.2.5, 12.10.6.2.7.4.2)
 */
static void test_aggr_err(void)
{
    QTestState *q = start();
    uint64_t b = 0x03701000;            /* NAVSS0 NBSS, ESM0 165 */

    qtest_writel(q, b + 0x208, 0x4);    /* timeout count 1, not enabled */
    g_assert_cmphex(qtest_readl(q, b + 0x208), ==, 0x4);
    g_assert_false(esm_raw(q, ESM0, 165));
    qtest_writel(q, b + 0x200, 0x1);    /* parity only: still nothing */
    g_assert_false(esm_raw(q, ESM0, 165));
    qtest_writel(q, b + 0x200, 0x2);    /* timeout */
    g_assert_true(esm_raw(q, ESM0, 165));
    g_assert_cmphex(qtest_readl(q, b + EA_DED_STATUS0), ==, 0);
    qtest_quit(q);
}

/*
 * A wrapper's CTR_REG_ERR (ECC_ERR_STAT1) and SVBUS_TIMEOUT_ERR
 * (ECC_ERR_STAT3) are non-correctable: the RAM's DED status until cleared
 */
static void test_wrap_errs(void)
{
    QTestState *q = start();
    uint64_t b = 0x28380000;            /* MCU_NAVSS0 MODSS, MCU_ESM0 41 */
    uint32_t ram = 19, bit = 1u << 19;  /* an ECC wrapper (sheet 9) */

    qtest_writel(q, b + EA_DED_EN_SET0, bit);
    ep_write(q, b, ram, 0x20, 0x10);                /* CTR_REG_ERR */
    g_assert_cmphex(ep_read(q, b, ram, 0x20) & 0x10, ==, 0x10);
    g_assert_cmphex(qtest_readl(q, b + EA_DED_STATUS0), ==, bit);
    g_assert_true(esm_raw(q, MCU_ESM0, 41));
    ep_write(q, b, ram, 0x20, 0x1000);              /* CLR_CTRL_REG_ERR */
    g_assert_cmphex(qtest_readl(q, b + EA_DED_STATUS0), ==, 0);
    ep_write(q, b, ram, 0x28, 0x2);                 /* SVBUS_TIMEOUT_ERR */
    g_assert_cmphex(ep_read(q, b, ram, 0x28), ==, 0x2);
    g_assert_cmphex(qtest_readl(q, b + EA_DED_STATUS0), ==, bit);
    ep_write(q, b, ram, 0x28, 0x200);
    g_assert_cmphex(qtest_readl(q, b + EA_DED_STATUS0), ==, 0);
    qtest_quit(q);
}

/* ECC_CBASS_ERR_STAT1 captures only when all its counts are 0 */
static void test_capture_lock(void)
{
    QTestState *q = start();
    uint64_t b = 0x31000000;            /* NAVSS0 MODSS RAM 0 */
    uint32_t st;

    ep_write(q, b, 0, EP_CTRL, CBASS_CHECK);
    ep_write(q, b, 0, EP_ERR_CTRL1, (5u << 16) | 1);    /* EDC, bit 5 */
    ep_write(q, b, 0, EP_CTRL, CBASS_CHECK | CBASS_FORCE_SE);
    ep_write(q, b, 0, EP_ERR_CTRL1, 0);                 /* redundant */
    ep_write(q, b, 0, EP_CTRL, CBASS_CHECK | CBASS_FORCE_SE);
    st = ep_read(q, b, 0, 0x20);
    g_assert_cmphex(st, ==, (1u << 16) | 0x5050);   /* both counted */
    g_assert_cmphex(ep_read(q, b, 0, 0x24), ==, 5);
    ep_write(q, b, 0, 0x20, st & 0xff00);               /* read, write back */
    g_assert_cmphex(ep_read(q, b, 0, 0x20), ==, 1u << 16);
    ep_write(q, b, 0, EP_CTRL, CBASS_CHECK | CBASS_FORCE_SE);
    g_assert_cmphex(ep_read(q, b, 0, 0x20) >> 16, ==, 0);
    g_assert_cmphex(ep_read(q, b, 0, 0x24), ==, 0);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-navss-ecc/reset", test_reset);
    qtest_add_func("/j784s4-navss-ecc/esm", test_esm);
    qtest_add_func("/j784s4-navss-ecc/inject", test_inject);
    qtest_add_func("/j784s4-navss-ecc/aggr-err", test_aggr_err);
    qtest_add_func("/j784s4-navss-ecc/wrap-errs", test_wrap_errs);
    qtest_add_func("/j784s4-navss-ecc/capture-lock", test_capture_lock);
    return g_test_run();
}
