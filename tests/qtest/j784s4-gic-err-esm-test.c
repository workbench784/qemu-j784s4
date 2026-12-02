/*
 * QTest: the J784S4 GIC-500's error and wake outputs (TRM SPRUJ52E
 * 9.2.1.2.4 Table 9-1, 9.2.1.2.5; CLEC ESM map Table 9-2; appendix
 * J784S4_Appendix_Public_20250628 sheet 2)
 *
 * /j784s4-gic-err-esm/axim-err: the ITS's command queue in a hole of the
 *   map: the read gets a decode error, GIC_AXIM_ERR raises ESM0 pulse
 *   input 660 and the CLEC's ESM out 61 (GIC500SS_VBUSM_TO_GASKET) ESM0
 *   input 88; the same queue in DDR raises neither.
 * /j784s4-gic-err-esm/ecc-aggr: the GIC ECC aggregator (0x4D200C0000):
 *   uncorrected -> CLEC ESM out 62 -> ESM0 89, corrected -> 63 -> ESM0 90.
 * /j784s4-gic-err-esm/wake-mcu, wake-main: GIC_PWRm_WAKE_REQUEST_n, high
 *   while A72 4m + n has GICR_WAKER.ProcessorSleep set and an interrupt
 *   pending for it, at the MCU R5F VIM inputs 144, 145, 352-357 and the
 *   MAIN R5F VIM inputs 370-373, 380-383.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define ESM0                0x00700000ULL
#define ESM_RAW(g)          (ESM0 + 0x400 + 0x20 * (g))
#define ESM_STS(g)          (ESM0 + 0x404 + 0x20 * (g))

/* ESM0 inputs (appendix sheet 1): group, bit */
#define AXIM_ERR_G          20          /* 660: GIC_AXIM_ERR (pulse) */
#define AXIM_ERR_BIT        (1u << 20)
#define CLEC_G              2           /* 88-90: CLEC ESM out 61-63 */
#define CLEC61_BIT          (1u << 24)
#define CLEC62_BIT          (1u << 25)
#define CLEC63_BIT          (1u << 26)

#define GITS                0x01820000ULL
#define GITS_CTLR           (GITS + 0x00)
#define GITS_CBASER         (GITS + 0x80)
#define GITS_CWRITER        (GITS + 0x88)
#define GITS_CREADR         (GITS + 0x90)
#define CBASER_VALID        (1ull << 63)
#define HOLE                0x1000ULL   /* no TRM region: decode error */
#define DDR                 0x80000000ULL

#define GIC_ECC_AGGR        0x4d200c0000ULL
#define SEC_STATUS_REG0     0x040
#define SEC_ENABLE_SET_REG0 0x080
#define DED_STATUS_REG0     0x140
#define DED_ENABLE_SET_REG0 0x180

#define GICD                0x01800000ULL
#define GICD_CTLR           (GICD + 0x0000)
#define GICD_ISENABLER(n)   (GICD + 0x0100 + 4 * (n))
#define GICD_ISPENDR(n)     (GICD + 0x0200 + 4 * (n))
#define GICD_ICPENDR(n)     (GICD + 0x0280 + 4 * (n))
#define GICD_IROUTER(i)     (GICD + 0x6000 + 8 * (i))
#define GICR_WAKER(c)       (0x01900000ULL + 0x20000 * (c) + 0x14)
#define WAKER_SLEEP         0x2         /* ProcessorSleep */

#define SPI                 40          /* INTID; nothing drives it */

static uint32_t esm_raw(QTestState *q, int g)
{
    return qtest_readl(q, ESM_RAW(g));
}

/* the command queue at base, one command (CWRITER 0x20), ITS on */
static void its_run_queue(QTestState *q, uint64_t base)
{
    qtest_writel(q, GITS_CTLR, 0);
    qtest_writeq(q, GITS_CBASER, CBASER_VALID | base);
    qtest_writeq(q, GITS_CWRITER, 0x20);
    qtest_writel(q, GITS_CTLR, 1);
}

static void test_axim_err(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(esm_raw(q, AXIM_ERR_G) & AXIM_ERR_BIT, ==, 0);
    g_assert_cmphex(esm_raw(q, CLEC_G) & CLEC61_BIT, ==, 0);

    /* a zero command in DDR: read fine (an unknown command, skipped) */
    qtest_memset(q, DDR, 0, 0x20);
    its_run_queue(q, DDR);
    g_assert_cmphex(qtest_readq(q, GITS_CREADR), ==, 0x20);
    g_assert_cmphex(esm_raw(q, AXIM_ERR_G) & AXIM_ERR_BIT, ==, 0);
    g_assert_cmphex(esm_raw(q, CLEC_G) & CLEC61_BIT, ==, 0);

    /* the queue in a hole: decode error, both events */
    its_run_queue(q, HOLE);
    g_assert_cmphex(esm_raw(q, AXIM_ERR_G) & AXIM_ERR_BIT, ==,
                    AXIM_ERR_BIT);
    g_assert_cmphex(esm_raw(q, CLEC_G) & CLEC61_BIT, ==, CLEC61_BIT);

    /* pulses: cleared, they stay clear */
    qtest_writel(q, ESM_STS(AXIM_ERR_G), AXIM_ERR_BIT);
    qtest_writel(q, ESM_STS(CLEC_G), CLEC61_BIT);
    g_assert_cmphex(esm_raw(q, AXIM_ERR_G) & AXIM_ERR_BIT, ==, 0);
    g_assert_cmphex(esm_raw(q, CLEC_G) & CLEC61_BIT, ==, 0);
    qtest_quit(q);
}

static void test_ecc_aggr(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    g_assert_cmphex(esm_raw(q, CLEC_G) & (CLEC62_BIT | CLEC63_BIT), ==, 0);
    /* uncorrected (DED) on RAM 0 */
    qtest_writel(q, GIC_ECC_AGGR + DED_ENABLE_SET_REG0, 1);
    qtest_writel(q, GIC_ECC_AGGR + DED_STATUS_REG0, 1);
    g_assert_cmphex(esm_raw(q, CLEC_G) & (CLEC62_BIT | CLEC63_BIT), ==,
                    CLEC62_BIT);
    /* corrected (SEC) on RAM 5, the last of six */
    qtest_writel(q, GIC_ECC_AGGR + SEC_ENABLE_SET_REG0, 1u << 5);
    qtest_writel(q, GIC_ECC_AGGR + SEC_STATUS_REG0, 1u << 5);
    g_assert_cmphex(esm_raw(q, CLEC_G) & (CLEC62_BIT | CLEC63_BIT), ==,
                    CLEC62_BIT | CLEC63_BIT);
    qtest_quit(q);
}

/*
 * Without EL3 the GIC has one security state, so qtest's accesses reach
 * Group 0 (every interrupt's reset group).
 */
static QTestState *wake_start(const char *vim)
{
    QTestState *q = qtest_init("-machine j784s4-evm,r5f=all "
                               "-global ti-j784s4.a72-has-el3=off");

    qtest_irq_intercept_in(q, vim);
    qtest_writel(q, GICD_CTLR, 1);                  /* EnableGrp0 */
    qtest_writel(q, GICD_ISENABLER(SPI / 32), 1u << (SPI % 32));
    return q;
}

static void wake_case(const char *vim, const int line[8])
{
    QTestState *q = wake_start(vim);

    for (int i = 0; i < 8; i++) {
        g_assert_false(qtest_get_irq(q, line[i]));
    }
    /* SPI to A72 0 (IROUTER 0), pending: core 0 asleep at reset */
    qtest_writel(q, GICD_ISPENDR(SPI / 32), 1u << (SPI % 32));
    g_assert_true(qtest_get_irq(q, line[0]));
    for (int i = 1; i < 8; i++) {
        g_assert_false(qtest_get_irq(q, line[i]));
    }
    /* core 0 awake: no wake request; asleep again: back */
    qtest_writel(q, GICR_WAKER(0), 0);
    g_assert_false(qtest_get_irq(q, line[0]));
    qtest_writel(q, GICR_WAKER(0), WAKER_SLEEP);
    g_assert_true(qtest_get_irq(q, line[0]));
    /* nothing pending: none */
    qtest_writel(q, GICD_ICPENDR(SPI / 32), 1u << (SPI % 32));
    g_assert_false(qtest_get_irq(q, line[0]));
    /* to A72 5 (cluster 1 core 1, MPIDR 0x101): PWR1_WAKE_REQUEST_1 */
    qtest_writeq(q, GICD_IROUTER(SPI), 0x101);
    qtest_writel(q, GICD_ISPENDR(SPI / 32), 1u << (SPI % 32));
    for (int i = 0; i < 8; i++) {
        g_assert_cmpint(qtest_get_irq(q, line[i]), ==, i == 5);
    }
    /* the group disabled: nothing is pending for the core */
    qtest_writel(q, GICD_CTLR, 0);
    g_assert_false(qtest_get_irq(q, line[5]));
    qtest_quit(q);
}

static void test_wake_mcu(void)
{
    static const int line[8] = { 144, 145, 352, 353, 354, 355, 356, 357 };

    wake_case("/machine/soc/mcu-r5f0-vim", line);
    wake_case("/machine/soc/mcu-r5f1-vim", line);
}

static void test_wake_main(void)
{
    static const int line[8] = { 370, 371, 372, 373, 380, 381, 382, 383 };

    wake_case("/machine/soc/main-r5f0-0-vim", line);
    wake_case("/machine/soc/main-r5f2-1-vim", line);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-gic-err-esm/axim-err", test_axim_err);
    qtest_add_func("/j784s4-gic-err-esm/ecc-aggr", test_ecc_aggr);
    qtest_add_func("/j784s4-gic-err-esm/wake-mcu", test_wake_mcu);
    qtest_add_func("/j784s4-gic-err-esm/wake-main", test_wake_main);
    return g_test_run();
}
