/*
 * qtest for the J784S4 VPAC HTS producer counts (hw/misc/ti-j784s4-vpac.c):
 * a scheduler enabled after its pipeline started, PROD_DEC, and the spare
 * schedulers' external channel start with START_LOOP_BACK, and an HWA
 * scheduler's BW limiter stretching the frame.
 *
 * Values: TI's register workbook J784S4_Registers_Public_20250808 sheet
 * 248_VPAC0, region VPAC_HTS_S_VBUSP: HWAn_SCHEDULER_CONTROL (SCH_EN 0,
 * PIPELINE_NUM 3:1, STATE 10:7), PRODm_CONTROL (PROD_EN 0, PROD_DEC 30
 * write-only), PRODm_BUF_CONTROL (COUNT_DEC 30:23, reset 0x00802000),
 * PRODm_COUNT (COUNT 31:19, COUNT_POSTLOAD 18:10, COUNT_PRELOAD 8:0),
 * CONS0_CONTROL (SET_PEND 30 write-only), PIPELINE_CONTROL_p (PIPE_EN),
 * HWA12/HWA13_SCHEDULER_CONTROL START_LOOP_BACK (bit 23), HWA1_HOP
 * (HOP 0, HOP_THREAD_COUNT 13:1, TDONE_COUNT_EN 16, TDONE_COUNT 29:17),
 * HWA1_BW_LIMITER (BW_LIMITER_EN 0, BW_TOKEN_COUNT 4:1, BW_CYCLE_COUNT
 * 22:8).
 * Behaviour: TRM SPRUJ52E 6.7.2.13 (HTS), instances VPAC0 0x03800000,
 * VPAC1 0x03C00000.
 *
 * Copyright (c) 2026 Vectorfield
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qemu/bitops.h"

#define VPAC(i)         ((i) ? 0x03c00000ULL : 0x03800000ULL)

#define PIPE_CTL(p)     (0x010000 + (p) * 4)
#define HWA12_SCH       0x011d80
#define HWA12_PROD_CTL(m) (0x011e20 + (m) * 0x20)
#define HWA12_PROD_CNT(m) (0x011e28 + (m) * 0x20)
#define HWA13_SCH       0x012020
#define HWA13_CONS0_CTL 0x012080
#define HWA13_PROD0_CTL 0x0120c0
#define HWA13_PROD0_BUF 0x0120c4
#define HWA13_PROD0_CNT 0x0120c8

#define HWA1_SCH        0x010360
#define HWA1_HOP        0x010364
#define HWA1_BW         0x01036c

#define SCH(p)          (0x1000 | ((p) << 1) | 1)       /* DEBUG_RDY, SCH_EN */
#define PROD_DEC        BIT(30)
#define START_LOOP_BACK BIT(23)

static QTestState *start(void)
{
    return qtest_init("-machine j784s4-evm,offscope-alarm=off");
}

static uint32_t rd(QTestState *q, int i, uint32_t off)
{
    return qtest_readl(q, VPAC(i) + off);
}

static void wr(QTestState *q, int i, uint32_t off, uint32_t v)
{
    qtest_writel(q, VPAC(i) + off, v);
}

static uint32_t count(QTestState *q, int i, uint32_t off)
{
    return extract32(rd(q, i, off), 19, 13);
}

static uint32_t state(QTestState *q, int i, uint32_t off)
{
    return extract32(rd(q, i, off), 7, 4);
}

/*
 * SCH_EN written after PIPE_EN: the scheduler joins the active pipeline
 * (STATE running, COUNT_PRELOAD of its PROD_EN sockets only) and ends with
 * it (STATE 0, COUNT_POSTLOAD); one enabled for an idle pipeline loads
 * nothing, a rewrite of an enabled one reloads nothing.
 */
static void test_sch_en_late(void)
{
    QTestState *q = start();

    for (int i = 0; i < 2; i++) {
        wr(q, i, HWA12_PROD_CTL(0), 1);
        wr(q, i, HWA12_PROD_CNT(0), (6 << 10) | 4);
        wr(q, i, HWA12_PROD_CTL(1), 0);
        wr(q, i, HWA12_PROD_CNT(1), (2 << 10) | 3);
        wr(q, i, HWA13_PROD0_CTL, 1);
        wr(q, i, HWA13_PROD0_CNT, 5);

        wr(q, i, PIPE_CTL(3), 1);
        g_assert_cmphex(state(q, i, HWA12_SCH), ==, 0);
        g_assert_cmphex(count(q, i, HWA12_PROD_CNT(0)), ==, 0);

        wr(q, i, HWA12_SCH, SCH(3));
        g_assert_cmphex(state(q, i, HWA12_SCH), ==, 1);
        g_assert_cmphex(count(q, i, HWA12_PROD_CNT(0)), ==, 4);
        g_assert_cmphex(count(q, i, HWA12_PROD_CNT(1)), ==, 0);

        /* no reload on a rewrite: PROD_DEC first, then SCH_EN again */
        wr(q, i, HWA12_PROD_CTL(0), PROD_DEC | 1);
        g_assert_cmphex(count(q, i, HWA12_PROD_CNT(0)), ==, 3);
        wr(q, i, HWA12_SCH, SCH(3));
        g_assert_cmphex(count(q, i, HWA12_PROD_CNT(0)), ==, 3);

        /* pipeline 4 is idle */
        wr(q, i, HWA13_SCH, SCH(4));
        g_assert_cmphex(state(q, i, HWA13_SCH), ==, 0);
        g_assert_cmphex(count(q, i, HWA13_PROD0_CNT), ==, 0);
    }
    qtest_clock_step(q, 200000);
    for (int i = 0; i < 2; i++) {
        g_assert_cmphex(rd(q, i, PIPE_CTL(3)), ==, 0);
        g_assert_cmphex(state(q, i, HWA12_SCH), ==, 0);
        g_assert_cmphex(count(q, i, HWA12_PROD_CNT(0)), ==, 6);
        g_assert_cmphex(count(q, i, HWA12_PROD_CNT(1)), ==, 0);
    }
    qtest_quit(q);
}

/*
 * PROD_DEC: COUNT less COUNT_DEC at once, floor 0, running or not; the
 * bit reads 0; SET_PEND of a consumer socket changes no producer count.
 */
static void test_prod_dec(void)
{
    QTestState *q = start();

    for (int i = 0; i < 2; i++) {
        g_assert_cmphex(rd(q, i, HWA13_PROD0_BUF), ==, 0x00802000);
        wr(q, i, HWA13_PROD0_CTL, 1);
        wr(q, i, HWA13_PROD0_CNT, (2 << 10) | 3);
        wr(q, i, HWA13_SCH, SCH(5));
        wr(q, i, PIPE_CTL(5), 1);
        g_assert_cmphex(count(q, i, HWA13_PROD0_CNT), ==, 3);

        wr(q, i, HWA13_CONS0_CTL, PROD_DEC | 1);        /* SET_PEND */
        g_assert_cmphex(count(q, i, HWA13_PROD0_CNT), ==, 3);
        g_assert_cmphex(rd(q, i, HWA13_CONS0_CTL), ==, 1);

        wr(q, i, HWA13_PROD0_CTL, PROD_DEC | 1);
        g_assert_cmphex(count(q, i, HWA13_PROD0_CNT), ==, 2);
        g_assert_cmphex(rd(q, i, HWA13_PROD0_CTL), ==, 1);
        /* a write without the bit decrements nothing */
        wr(q, i, HWA13_PROD0_CTL, 1);
        g_assert_cmphex(count(q, i, HWA13_PROD0_CNT), ==, 2);

        wr(q, i, HWA13_PROD0_BUF, (3 << 23) | (1 << 13));
        wr(q, i, HWA13_PROD0_CTL, PROD_DEC | 1);
        g_assert_cmphex(count(q, i, HWA13_PROD0_CNT), ==, 0);
        wr(q, i, HWA13_PROD0_CTL, PROD_DEC | 1);
        g_assert_cmphex(count(q, i, HWA13_PROD0_CNT), ==, 0);
        /* the preload and postload fields stay */
        g_assert_cmphex(rd(q, i, HWA13_PROD0_CNT), ==, (2 << 10) | 3);
    }
    qtest_clock_step(q, 200000);
    for (int i = 0; i < 2; i++) {
        g_assert_cmphex(rd(q, i, PIPE_CTL(5)), ==, 0);
        g_assert_cmphex(count(q, i, HWA13_PROD0_CNT), ==, 2);  /* postload */
        wr(q, i, HWA13_PROD0_BUF, (1 << 23) | (1 << 13));
        wr(q, i, HWA13_PROD0_CTL, PROD_DEC | 1);        /* idle */
        g_assert_cmphex(count(q, i, HWA13_PROD0_CNT), ==, 1);
    }
    qtest_quit(q);
}

/*
 * Spare schedulers 0/1 (HWA12/HWA13, TRM 6.7.2.8.5) start their external
 * host: the model's "hts-spare-start" line n is high from the start to
 * the pipeline's done. Sheet 248 START_LOOP_BACK: the start loops back
 * onto done without asserting the external channel start, so the line
 * stays low while the scheduler runs and finishes as before.
 */
static void test_start_loop_back(void)
{
    QTestState *q = start();

    qtest_irq_intercept_out_named(q, "/machine/soc/vpac0", "hts-spare-start");
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_false(qtest_get_irq(q, 1));

    /* without loop back: spare 0 on pipeline 2 asserts its start */
    wr(q, 0, HWA12_PROD_CTL(0), 1);
    wr(q, 0, HWA12_PROD_CNT(0), (6 << 10) | 4);
    wr(q, 0, HWA12_SCH, SCH(2));
    wr(q, 0, PIPE_CTL(2), 1);
    g_assert_cmphex(state(q, 0, HWA12_SCH), !=, 0);
    g_assert_true(qtest_get_irq(q, 0));
    g_assert_false(qtest_get_irq(q, 1));
    /* a late joiner (spare 1) asserts its start when it joins */
    wr(q, 0, HWA13_SCH, SCH(2));
    g_assert_true(qtest_get_irq(q, 1));
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, 0, PIPE_CTL(2)), ==, 0);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_false(qtest_get_irq(q, 1));
    g_assert_cmphex(count(q, 0, HWA12_PROD_CNT(0)), ==, 6);

    /* with loop back: no start, the scheduler still runs and finishes */
    wr(q, 0, HWA12_PROD_CNT(0), (6 << 10) | 4);
    wr(q, 0, HWA12_SCH, START_LOOP_BACK | SCH(2));
    g_assert_cmphex(rd(q, 0, HWA12_SCH), ==, START_LOOP_BACK | SCH(2));
    wr(q, 0, HWA13_SCH, START_LOOP_BACK | SCH(2));
    wr(q, 0, PIPE_CTL(2), 1);
    g_assert_cmphex(state(q, 0, HWA12_SCH), !=, 0);
    g_assert_cmphex(count(q, 0, HWA12_PROD_CNT(0)), ==, 4);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_false(qtest_get_irq(q, 1));
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, 0, PIPE_CTL(2)), ==, 0);
    g_assert_cmphex(state(q, 0, HWA12_SCH), ==, 0);
    g_assert_cmphex(count(q, 0, HWA12_PROD_CNT(0)), ==, 6);
    g_assert_false(qtest_get_irq(q, 0));

    /* loop back on spare 0 only: spare 1 still starts its host */
    wr(q, 0, HWA13_SCH, SCH(2));
    wr(q, 0, PIPE_CTL(2), 1);
    g_assert_false(qtest_get_irq(q, 0));
    g_assert_true(qtest_get_irq(q, 1));
    qtest_clock_step(q, 200000);
    g_assert_false(qtest_get_irq(q, 1));
    qtest_quit(q);
}

/*
 * HWA1_BW_LIMITER: 100 tasks, 4 tokens, 7200 cycles (10 us at the
 * 720 MHz VPAC clock) between task starts: the frame takes 96 * 10 us
 * instead of frame-ns (100 us), TDONE_COUNT rising with it; cleared, the
 * next frame takes frame-ns again.
 */
static void test_bw_limiter(void)
{
    QTestState *q = start();
    uint32_t hop = BIT(16) | (100 << 1) | 1;     /* TDONE_COUNT_EN, HOP */
    uint32_t bw = (7200 << 8) | (4 << 1) | 1;

    wr(q, 0, HWA1_BW, bw);
    g_assert_cmphex(rd(q, 0, HWA1_BW), ==, bw);
    wr(q, 0, HWA1_HOP, hop);
    wr(q, 0, HWA1_SCH, SCH(3));
    wr(q, 0, PIPE_CTL(3), 1);
    qtest_clock_step(q, 200000);
    g_assert_cmphex(rd(q, 0, PIPE_CTL(3)), ==, 1);
    g_assert_cmpuint(extract32(rd(q, 0, HWA1_HOP), 17, 13), ==, 20);
    qtest_clock_step(q, 759000);
    g_assert_cmphex(rd(q, 0, PIPE_CTL(3)), ==, 1);
    qtest_clock_step(q, 2000);
    g_assert_cmphex(rd(q, 0, PIPE_CTL(3)), ==, 0);
    g_assert_cmpuint(extract32(rd(q, 0, HWA1_HOP), 17, 13), ==, 100);

    /* tokens cover all tasks: no limit */
    wr(q, 0, HWA1_HOP, BIT(16) | (4 << 1) | 1);
    wr(q, 0, PIPE_CTL(3), 1);
    qtest_clock_step(q, 101000);
    g_assert_cmphex(rd(q, 0, PIPE_CTL(3)), ==, 0);

    /* limiter off: frame-ns again */
    wr(q, 0, HWA1_HOP, hop);
    wr(q, 0, HWA1_BW, bw & ~1u);
    wr(q, 0, PIPE_CTL(3), 1);
    qtest_clock_step(q, 101000);
    g_assert_cmphex(rd(q, 0, PIPE_CTL(3)), ==, 0);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("j784s4/vpac-hts/sch-en-late", test_sch_en_late);
    qtest_add_func("j784s4/vpac-hts/prod-dec", test_prod_dec);
    qtest_add_func("j784s4/vpac-hts/start-loop-back", test_start_loop_back);
    qtest_add_func("j784s4/vpac-hts/bw-limiter", test_bw_limiter);
    return g_test_run();
}
