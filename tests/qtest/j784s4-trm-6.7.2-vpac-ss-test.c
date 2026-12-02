/*
 * Behaviour cases of TRM 6.7.2 (TRM SPRUJ52E
 * 6.7.2, VPAC subsystem level) that the area's own qtests leave out.
 *
 * utc-intd-lines (rows V33 / V34): TRM 6.7.2.4 maps the UTC TR-complete
 * events (Table 6-125: UTC0 COMPLETE[31:0] in VPAC_OUT_0_4 .. VPAC_OUT_5_4,
 * UTC1 COMPLETE[n] in VPAC_OUT_n_5 / _6) and the UTC error events (Table
 * 6-126: UTC0_ERR, UTC1_ERR, UTC0/1_PROT_ERR in VPAC_OUT_0_7 ..
 * VPAC_OUT_5_7) into every one of the six INTD output lines, as single
 * pulses. j784s4-vpac-utc-test shows them on line 0 of the level set; here
 * each event goes through the UTC's SET register (sheet 248
 * VPAC_DRU_UTC_VPAC0/1 DRU_SET) to each line n 0-5 of both register sets
 * of both VPACs: STATUS and its STATUS_CLR view, the line's SPI and its
 * INTR_VECTOR, no other line, and no latch while the line has it disabled.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"

#define GIC_PATH        "/machine/soc/gic"
#define SPI_VPAC0(n)    (168 + (n))     /* SPI_IN 200 + n */
#define SPI_VPAC1(n)    (622 + (n))     /* SPI_IN 654 + n */

#define VPAC(i)         ((i) ? 0x03c00000ULL : 0x03800000ULL)
#define UTC(i, k)       (VPAC(i) + 0x200000 + (k) * 0x100000)

/* DRU_SET region of a UTC (sheet 248) */
#define SHARED_EVT_SET  0x4000
#define COMP_EVT_SET0   0x4040
#define ERR_EVT_SET0    0x4080

/* VPAC INTD: set 0 level, 1 pulse; ENABLE_CLR / STATUS_CLR at + 0x200 */
#define INTD_EN(set, n, k) (0x004100 + (set) * 0xc0 + (n) * 0x20 + (k) * 4)
#define INTD_ST(set, n, k) (0x004500 + (set) * 0xc0 + (n) * 0x20 + (k) * 4)
#define INTD_CLR_VIEW   0x200
#define INTD_VEC(set, n) (0x004a80 + (set) * 0x18 + (n) * 4)

static const struct {
    int utc;            /* UTC0 / UTC1 */
    uint32_t reg;       /* its SET register */
    uint64_t val;
    int grp, bit;       /* the INTD event it gives */
} utc_ev[] = {
    { 0, COMP_EVT_SET0, BIT_ULL(31), 4, 31 },   /* UTC0_COMPLETE_INTR[31] */
    { 0, COMP_EVT_SET0, BIT_ULL(0), 4, 0 },     /* UTC0_COMPLETE_INTR[0] */
    { 1, COMP_EVT_SET0, BIT_ULL(0), 5, 0 },     /* UTC1_COMPLETE_INTR[0] */
    { 1, COMP_EVT_SET0, BIT_ULL(31), 5, 31 },   /* UTC1_COMPLETE_INTR[31] */
    { 0, ERR_EVT_SET0, BIT_ULL(3), 7, 0 },      /* UTC0_ERR */
    { 1, ERR_EVT_SET0, BIT_ULL(9), 7, 1 },      /* UTC1_ERR (channel 9) */
    { 0, SHARED_EVT_SET, 1, 7, 2 },             /* UTC0_PROT_ERR_INTR */
    { 1, SHARED_EVT_SET, 1, 7, 3 },             /* UTC1_PROT_ERR_INTR */
};

static QTestState *start(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    qtest_irq_intercept_in(q, GIC_PATH);
    return q;
}

static uint32_t rd(QTestState *q, int i, uint32_t off)
{
    return qtest_readl(q, VPAC(i) + off);
}

static void wr(QTestState *q, int i, uint32_t off, uint32_t v)
{
    qtest_writel(q, VPAC(i) + off, v);
}

static int spi(int i, int n)
{
    return i ? SPI_VPAC1(n) : SPI_VPAC0(n);
}

static void fire(QTestState *q, int i, int e)
{
    qtest_writeq(q, UTC(i, utc_ev[e].utc) + utc_ev[e].reg, utc_ev[e].val);
}

/* Nothing pending in any line of either set of VPAC i, groups 4-7 */
static void assert_quiet(QTestState *q, int i)
{
    for (int set = 0; set < 2; set++) {
        for (int n = 0; n < 6; n++) {
            for (int k = 4; k < 8; k++) {
                g_assert_cmphex(rd(q, i, INTD_ST(set, n, k)), ==, 0);
            }
            g_assert_cmphex(rd(q, i, INTD_VEC(set, n)), ==, 0);
        }
    }
    for (int n = 0; n < 6; n++) {
        g_assert_false(qtest_get_irq(q, spi(i, n)));
    }
}

static void test_utc_intd_lines(void)
{
    QTestState *q = start();

    assert_quiet(q, 0);
    assert_quiet(q, 1);
    for (int i = 0; i < 2; i++) {
        for (int e = 0; e < ARRAY_SIZE(utc_ev); e++) {
            int k = utc_ev[e].grp;
            uint32_t bit = BIT(utc_ev[e].bit);

            for (int set = 0; set < 2; set++) {
                for (int n = 0; n < 6; n++) {
                    uint32_t en = INTD_EN(set, n, k), st = INTD_ST(set, n, k);

                    /* disabled in the line: the event does not latch */
                    fire(q, i, e);
                    assert_quiet(q, i);

                    wr(q, i, en, bit);
                    g_assert_cmphex(rd(q, i, en + INTD_CLR_VIEW), ==, bit);
                    g_assert_false(qtest_get_irq(q, spi(i, n)));
                    fire(q, i, e);
                    g_assert_cmphex(rd(q, i, st), ==, bit);
                    g_assert_cmphex(rd(q, i, st + INTD_CLR_VIEW), ==, bit);
                    g_assert_cmphex(rd(q, i, INTD_VEC(set, n)), ==,
                                    k * 32 + utc_ev[e].bit);
                    g_assert_true(qtest_get_irq(q, spi(i, n)));
                    /* only this line of this set, only this VPAC */
                    for (int m = 0; m < 6; m++) {
                        if (m != n) {
                            g_assert_cmphex(rd(q, i, INTD_ST(set, m, k)), ==,
                                            0);
                            g_assert_false(qtest_get_irq(q, spi(i, m)));
                        }
                    }
                    g_assert_cmphex(rd(q, i, INTD_ST(!set, n, k)), ==, 0);
                    assert_quiet(q, !i);

                    /* a pulse: STATUS_CLR clears it and it stays clear */
                    wr(q, i, st + INTD_CLR_VIEW, bit);
                    g_assert_cmphex(rd(q, i, st), ==, 0);
                    g_assert_cmphex(rd(q, i, INTD_VEC(set, n)), ==, 0);
                    g_assert_false(qtest_get_irq(q, spi(i, n)));

                    wr(q, i, en + INTD_CLR_VIEW, bit);
                    g_assert_cmphex(rd(q, i, en), ==, 0);
                }
            }
        }
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-trm-6.7.2-vpac-ss/utc-intd-lines",
                   test_utc_intd_lines);
    return g_test_run();
}
