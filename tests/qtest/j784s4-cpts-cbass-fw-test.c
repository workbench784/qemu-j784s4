/*
 * QTest for TRM behaviours of MCU_CPSW0 CPTS (TRM SPRUJ52E
 * 12.2.1) and of the R5F-cluster CBASS firewalls and exception loggers
 * (workbook sheets 227/228, TRM 3.2.4) on j784s4-evm.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

/* ---- CPTS (main_cpts: the same ti-k3-cpts model as MCU_CPSW0's) ---- */
#define CPTS            0x310d0000ULL
#define CPTS_DEV        "/machine/soc/main_cpts"
#define CONTROL         0x04
#define TS_PUSH         0x0c
#define INTSTAT_RAW     0x20
#define EVENT_POP       0x30
#define EVENT_0         0x34
#define EVENT_1         0x38
#define EVENT_3         0x40
#define TS_ADD_VAL      0x4c
#define EN_64           0x25    /* CPTS_EN, MODE, TS_COMP_POLARITY */
#define SYNC_SEL(n)     ((uint32_t)(n) << 28)

static uint32_t rd(QTestState *q, uint32_t off)
{
    return qtest_readl(q, CPTS + off);
}

static void wr(QTestState *q, uint32_t off, uint32_t v)
{
    qtest_writel(q, CPTS + off, v);
}

/* the counter now, through a software push event */
static uint64_t now(QTestState *q)
{
    uint64_t t;

    wr(q, TS_PUSH, 1);
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 1);
    g_assert_cmpuint(rd(q, EVENT_1) >> 20 & 0xf, ==, 0);   /* push */
    t = rd(q, EVENT_0) | (uint64_t)rd(q, EVENT_3) << 32;
    wr(q, EVENT_POP, 1);
    return t;
}

/*
 * TRM 12.2.1.2.7.10 (CPTS TS_SYNC): TS_SYNC_SEL n (1-15) puts
 * counter bit 16 + n on TS_SYNC; 0 turns it off; a new selection holds the
 * output low until the bit next changes (no edge if it is already 1); no
 * events are pushed.
 */
static void test_cpts_ts_sync(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint64_t t, n;
    bool lvl;

    qtest_irq_intercept_out_named(q, CPTS_DEV, "ts-sync");
    wr(q, TS_ADD_VAL, 3);                   /* 250 MHz RCLK, 1 ns a count */
    wr(q, CONTROL, EN_64 | SYNC_SEL(1));    /* bit 17: 131072 ns halves */
    g_assert_false(qtest_get_irq(q, 0));
    t = now(q);
    n = ((t >> 17) + 1) << 17;              /* the next change of bit 17 */
    qtest_clock_step(q, n - t + 1000);
    lvl = (n >> 17) & 1;
    g_assert_cmpint(qtest_get_irq(q, 0), ==, lvl);
    for (int i = 0; i < 4; i++) {
        qtest_clock_step(q, 1 << 17);
        lvl = !lvl;
        g_assert_cmpint(qtest_get_irq(q, 0), ==, lvl);
    }
    g_assert_cmphex(rd(q, INTSTAT_RAW), ==, 0);    /* no events */
    /* TS_SYNC_SEL 0: off, held low */
    wr(q, CONTROL, EN_64);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_clock_step(q, 3 << 17);
    g_assert_false(qtest_get_irq(q, 0));
    qtest_quit(q);
}

/* ---- firewalls (workbook _FW regions; TRM 3.2.4.2.1) ---- */
#define FW_CFG(id)          (0x45000000ULL + 0x400ULL * (id))
#define FW_REG(id, r, off)  (FW_CFG(id) + 0x20 * (r) + (off))
#define FW_CONTROL          0x00
#define FW_START_L          0x10
#define FW_START_H          0x14
#define FW_END_L            0x18
#define FW_END_H            0x1C

/* ID and region count of each firewall of sheets 227/228 */
static const struct {
    unsigned id, regions;
} pulsar_fws[] = {
    { 2768, 4 }, { 2769, 4 }, { 2770, 1 }, { 2771, 1 }, { 2772, 3 },
    { 2773, 1 }, { 2777, 1 }, { 2778, 1 }, { 2779, 1 }, { 2780, 1 },
    { 2781, 4 }, { 2782, 4 }, { 2783, 3 }, { 2784, 1 }, { 2785, 1 },
    { 2786, 1 }, { 2787, 1 }, { 2788, 1 }, { 2789, 4 }, { 2790, 4 },
    { 2791, 3 }, { 2792, 1 }, { 2793, 1 }, { 2794, 1 }, { 2795, 1 },
    { 2796, 1 },
    { 2944, 8 }, { 2945, 1 }, { 2946, 1 }, { 2947, 1 }, { 2948, 8 },
};

/*
 * The firewalls (sheets 227 pulsar0_slv_cbass0 and 228 pulsar1_mem_cbass0,
 * _FW rows): every firewall answers with its regions (END_L 11:0 read 1s,
 * workbook sheet 6 / TRM 3.2.4.2.1), region 0 resets to the guarded range,
 * the other regions of 2944 to START 0 / END FFFh; no region is enabled.
 */
static void test_fw_pulsar_regions(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (size_t i = 0; i < G_N_ELEMENTS(pulsar_fws); i++) {
        unsigned id = pulsar_fws[i].id;

        for (unsigned r = 0; r < pulsar_fws[i].regions; r++) {
            g_assert_cmphex(qtest_readl(q, FW_REG(id, r, FW_END_L)) & 0xfff,
                            ==, 0xfff);
            g_assert_cmphex(qtest_readl(q, FW_REG(id, r, FW_CONTROL)) & 0xf,
                            !=, 0xa);
        }
    }
    /* 2768 region 0: R5FSS0_CORE0 0x05C00000-0x05C0FFFF */
    g_assert_cmphex(qtest_readl(q, FW_REG(2768, 0, FW_START_L)), ==,
                    0x05c00000);
    g_assert_cmphex(qtest_readl(q, FW_REG(2768, 0, FW_START_H)), ==, 0);
    g_assert_cmphex(qtest_readl(q, FW_REG(2768, 0, FW_END_L)), ==,
                    0x05c0ffff);
    g_assert_cmphex(qtest_readl(q, FW_REG(2768, 0, FW_END_H)), ==, 0);
    /* 2944 region 0: MSRAM_512K1 0x4F_02300000-0x4F_0237FFFF */
    g_assert_cmphex(qtest_readl(q, FW_REG(2944, 0, FW_START_L)), ==,
                    0x02300000);
    g_assert_cmphex(qtest_readl(q, FW_REG(2944, 0, FW_START_H)), ==, 0x4f);
    g_assert_cmphex(qtest_readl(q, FW_REG(2944, 0, FW_END_L)), ==,
                    0x0237ffff);
    g_assert_cmphex(qtest_readl(q, FW_REG(2944, 0, FW_END_H)), ==, 0x4f);
    for (unsigned r = 1; r < 8; r++) {
        g_assert_cmphex(qtest_readl(q, FW_REG(2944, r, FW_START_L)), ==, 0);
        g_assert_cmphex(qtest_readl(q, FW_REG(2944, r, FW_START_H)), ==, 0);
        g_assert_cmphex(qtest_readl(q, FW_REG(2944, r, FW_END_L)), ==, 0xfff);
        g_assert_cmphex(qtest_readl(q, FW_REG(2944, r, FW_END_H)), ==, 0);
    }
    qtest_quit(q);
}

/* ---- exception loggers (_GLB; TRM 3.2.4.2.1, workbook _GLB rows) ---- */
#define GLB_PID             0x00
#define GLB_DEST_ID         0x04
#define GLB_LOG_CONTROL     0x20
#define GLB_HEADER0         0x24
#define GLB_DATA3           0x38
#define GLB_PEND_SET        0x40
#define GLB_PEND_CLEAR      0x44

/*
 * The _GLB loggers of pulsar0_slv_cbass0 (0x45B23400),
 * pulsar1_mem_cbass0 (0x45B23800) and pulsar1_periph_switch_cbass0
 * (0x45B23C00): PID, empty log at reset, DESTINATION_ID 7:0,
 * LOGGING_CONTROL DISABLE_F/DISABLE_PEND, PEND_SET/PEND_CLEAR.
 * HW-VERIFY(bus): the pulsar1_periph_switch_cbass GLB block has the full
 * logger layout and PID 6600D101h of its siblings; TI: the workbook lists
 * only its PID row; check: read 0x45B23C00-0x45B23C44 on a board.
 */
static void test_glb_pulsar(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    static const uint64_t glb[] = { 0x45B23400, 0x45B23800, 0x45B23C00 };

    for (size_t i = 0; i < G_N_ELEMENTS(glb); i++) {
        uint64_t b = glb[i];

        g_assert_cmphex(qtest_readl(q, b + GLB_PID), ==, 0x6600D101);
        for (unsigned o = GLB_HEADER0; o <= GLB_DATA3; o += 4) {
            g_assert_cmphex(qtest_readl(q, b + o), ==, 0);
        }
        qtest_writel(q, b + GLB_DEST_ID, 0xFFFFFFFF);
        g_assert_cmphex(qtest_readl(q, b + GLB_DEST_ID), ==, 0xFF);
        qtest_writel(q, b + GLB_DEST_ID, 0);
        qtest_writel(q, b + GLB_LOG_CONTROL, 0xFFFFFFFF);
        g_assert_cmphex(qtest_readl(q, b + GLB_LOG_CONTROL), ==, 3);
        qtest_writel(q, b + GLB_LOG_CONTROL, 0);
        g_assert_cmphex(qtest_readl(q, b + GLB_PEND_SET) & 1, ==, 0);
        qtest_writel(q, b + GLB_PEND_SET, 1);
        g_assert_cmphex(qtest_readl(q, b + GLB_PEND_SET) & 1, ==, 1);
        g_assert_cmphex(qtest_readl(q, b + GLB_PEND_CLEAR) & 1, ==, 1);
        qtest_writel(q, b + GLB_PEND_CLEAR, 1);
        g_assert_cmphex(qtest_readl(q, b + GLB_PEND_SET) & 1, ==, 0);
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-cpts-cbass-fw/cpts/ts-sync", test_cpts_ts_sync);
    qtest_add_func("/j784s4-cpts-cbass-fw/fw/pulsar-regions",
                   test_fw_pulsar_regions);
    qtest_add_func("/j784s4-cpts-cbass-fw/glb/pulsar", test_glb_pulsar);
    return g_test_run();
}
