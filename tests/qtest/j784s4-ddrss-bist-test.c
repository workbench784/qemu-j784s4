/*
 * J784S4 DDRSS0-3: the DDR controller's BIST_GO (DENALI_CTL_194)
 *
 * TRM SPRUJ52E 8.2.3.6.5: "BIST Engine is not supported" on this SoC, and
 * TI says nothing on what its registers then do. Register workbook sheet
 * 79 (DDRSS_CTL_194, 308h): BIST_GO bit 0 (W), BIST_RESULT 9:8 (R),
 * ADDR_SPACE 21:16 and BIST_DATA_CHECK bit 24 (R/W); DDRSS_CTL_195 (30Ch):
 * BIST_ADDR_CHECK bit 0 (R/W). The controller interrupt BIST_DONE is
 * INT_STATUS_0 bit 11 (TI U-Boot lpddr4_j721e_if.h).
 *
 * The model's answer (hw/misc/ti-j7-ddrss.c, a stub: no memory is
 * written or checked): a write with BIST_GO set ends at once with
 * BIST_DONE and BIST_RESULT bit 0 (data) / bit 1 (address) set for the
 * checks that are enabled; BIST_GO reads 0; the other DDRSS instances
 * are not touched. This file shows that answer.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define NDDR                4
#define CTL(n)              (0x02990000ULL + (n) * 0x20000)
#define C(k)                (4 * (k))
#define PI(k)               (0x2000 + 4 * (k))

#define INT_STATUS_0        C(293)
#define INT_STATUS_1        C(294)
#define INT_ACK_0           C(295)
#define INT_ACK_1           C(296)
#define INT_MASK_0          C(297)
#define INT_MASK_1          C(298)
#define PI_INT_STATUS       PI(79)
#define PI_INT_ACK          PI(80)
#define MC_INIT_DONE        (1u << 9)
#define BIST_DONE           (1u << 11)

#define BIST_GO             (1u << 0)       /* CTL_194 */
#define BIST_RESULT(v)      ((uint32_t)(v) << 8)
#define ADDR_SPACE(v)       ((uint32_t)(v) << 16)
#define BIST_DATA_CHECK     (1u << 24)
#define BIST_ADDR_CHECK     (1u << 0)       /* CTL_195 */

/* QEMU GIC inputs: the appendix's SPI_IN_n (INTID n) less 32 */
static const int spi_controller[NDDR] = {
    248 - 32, 252 - 32, 276 - 32, 566 - 32
};

static uint32_t rd(QTestState *qts, int n, uint32_t off)
{
    return qtest_readl(qts, CTL(n) + off);
}

static void wr(QTestState *qts, int n, uint32_t off, uint32_t v)
{
    qtest_writel(qts, CTL(n) + off, v);
}

/* DRAM_CLASS 0xa: the init is done at once; then all status off, masked */
static void init_quiet(QTestState *qts, int n)
{
    wr(qts, n, C(0), 0xa00);
    wr(qts, n, C(0), 0xa01);
    g_assert_cmphex(rd(qts, n, INT_STATUS_0) & MC_INIT_DONE, ==,
                    MC_INIT_DONE);
    wr(qts, n, INT_MASK_0, 0xffffffff);
    wr(qts, n, INT_MASK_1, 0x1fff);
    wr(qts, n, INT_ACK_0, 0xffffffff);
    wr(qts, n, INT_ACK_1, 0xfff);
    wr(qts, n, PI_INT_ACK, 0x7ffffff);
    g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==, 0);
    g_assert_cmphex(rd(qts, n, INT_STATUS_1), ==, 0);
    g_assert_cmphex(rd(qts, n, PI_INT_STATUS), ==, 0);
}

/* BIST_DONE alone is up; acknowledged, nothing is */
static void done_and_ack(QTestState *qts, int n)
{
    g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==, BIST_DONE);
    g_assert_cmphex(rd(qts, n, PI_INT_STATUS), ==, 0);
    wr(qts, n, INT_ACK_0, BIST_DONE);
    g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==, 0);
}

static void test_bist_go(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    /* CTRL_MMR0 partition 5 (the DDR registers) unlocked */
    qtest_writel(qts, 0x00115008, 0x68ef3490);
    qtest_writel(qts, 0x0011500c, 0xd172bc5a);
    qtest_irq_intercept_in(qts, "/machine/soc/gic");

    for (int n = 0; n < NDDR; n++) {
        init_quiet(qts, n);
        g_assert_cmphex(rd(qts, n, C(194)), ==, 0);
        g_assert_cmphex(rd(qts, n, C(195)), ==, 0);

        /* the R/W fields without BIST_GO: stored, no run */
        wr(qts, n, C(195), BIST_ADDR_CHECK);
        wr(qts, n, C(194), BIST_DATA_CHECK | ADDR_SPACE(8));
        g_assert_cmphex(rd(qts, n, C(194)), ==,
                        BIST_DATA_CHECK | ADDR_SPACE(8));
        g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==, 0);

        /* both checks: done at once, both results pass, BIST_GO reads 0 */
        wr(qts, n, C(194), BIST_DATA_CHECK | ADDR_SPACE(8) | BIST_GO);
        g_assert_cmphex(rd(qts, n, C(194)), ==,
                        BIST_DATA_CHECK | ADDR_SPACE(8) | BIST_RESULT(3));
        g_assert_cmphex(rd(qts, n, INT_STATUS_0), ==, BIST_DONE);
        /* masked: no interrupt; unmasked: the controller's line */
        g_assert_false(qtest_get_irq(qts, spi_controller[n]));
        wr(qts, n, INT_MASK_0, ~BIST_DONE);
        g_assert_true(qtest_get_irq(qts, spi_controller[n]));
        done_and_ack(qts, n);
        g_assert_false(qtest_get_irq(qts, spi_controller[n]));
        wr(qts, n, INT_MASK_0, 0xffffffff);

        /* the data check alone */
        wr(qts, n, C(195), 0);
        wr(qts, n, C(194), BIST_DATA_CHECK | BIST_GO);
        g_assert_cmphex(rd(qts, n, C(194)), ==,
                        BIST_DATA_CHECK | BIST_RESULT(1));
        done_and_ack(qts, n);

        /* the address check alone */
        wr(qts, n, C(195), BIST_ADDR_CHECK);
        wr(qts, n, C(194), BIST_GO);
        g_assert_cmphex(rd(qts, n, C(194)), ==, BIST_RESULT(2));
        done_and_ack(qts, n);

        /* no check enabled: done, the result reads 0 */
        wr(qts, n, C(195), 0);
        wr(qts, n, C(194), BIST_GO);
        g_assert_cmphex(rd(qts, n, C(194)), ==, 0);
        done_and_ack(qts, n);

        /* the instances not yet run are as reset */
        for (int o = n + 1; o < NDDR; o++) {
            g_assert_cmphex(rd(qts, o, C(194)), ==, 0);
            g_assert_cmphex(rd(qts, o, INT_STATUS_0) & BIST_DONE, ==, 0);
        }
    }
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-ddrss-bist/ctl-bist-go", test_bist_go);
    return g_test_run();
}
