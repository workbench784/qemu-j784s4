/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * QTest: J784S4 DMPAC0 SL2 DMSC-side ISCs (hw/misc/ti-j784s4-dmpac-isc.c).
 *
 * TI's register workbook 20250808 sheet 84_DMPAC0, region
 * DMPAC_SL2_DMSC_ISC: per SL2 master (SDE, DOF_RD, DOF, FOCO_0, FOCO_1)
 * REGION_0 CONTROL 0x0, START_ADDRESS_L/H 0x10/0x14, END_ADDRESS_L/H
 * 0x18/0x1C, DEF_CONTROL 0x20, every field reset by main_srst_mod_g_rst_n;
 * TRM SPRUJ52E 3.2.3.1 Figure 3-3 (LOCK).
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define CTL     0x00
#define START_L 0x10
#define START_H 0x14
#define END_L   0x18
#define END_H   0x1c
#define DEF     0x20
#define LOCK    0x10

#define POR_RST_CTRL    0x43018170  /* WKUP CTRLMMR_WKUP_POR_RST_CTRL */

static const struct {
    uint64_t base;
    uint32_t privid;
} eps[] = {
    { 0x45859000, 0xd0 },   /* SDE_MST */
    { 0x45859400, 0xd1 },   /* DOF_RD_MST */
    { 0x45859800, 0xd2 },   /* DOF_MST */
    { 0x45859c00, 0xd3 },   /* FOCO_0_MST */
    { 0x4585a000, 0xd4 },   /* FOCO_1_MST */
};

static uint32_t rd(QTestState *qts, uint64_t a)
{
    return qtest_readl(qts, a);
}

static void check_resets(QTestState *qts)
{
    for (int e = 0; e < G_N_ELEMENTS(eps); e++) {
        uint64_t b = eps[e].base;

        g_assert_cmphex(rd(qts, b + CTL), ==, eps[e].privid << 8);
        g_assert_cmphex(rd(qts, b + START_L), ==, 0);
        g_assert_cmphex(rd(qts, b + START_H), ==, 0);
        g_assert_cmphex(rd(qts, b + END_L), ==, 0xfff);
        g_assert_cmphex(rd(qts, b + END_H), ==, 0);
        g_assert_cmphex(rd(qts, b + DEF), ==, (eps[e].privid << 8) | 0x4a);
    }
}

/* All 30 workbook registers read TI's reset. */
static void test_resets(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    check_resets(qts);
    qtest_quit(qts);
}

/* Field access: R/W masks, read-only DEF/CH_MODE/ENABLE, END 11:0. */
static void test_fields(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int e = 0; e < G_N_ELEMENTS(eps); e++) {
        uint64_t b = eps[e].base;

        /* everything but LOCK: the R/W fields; DEF (bit 6) reads 0 */
        qtest_writel(qts, b + CTL, 0xffffffef);
        g_assert_cmphex(rd(qts, b + CTL), ==, 0x0f3fff2f);
        qtest_writel(qts, b + CTL, 0x0a0a5a0a);
        g_assert_cmphex(rd(qts, b + CTL), ==, 0x0a0a5a0a);
        qtest_writel(qts, b + START_L, 0xffffffff);
        g_assert_cmphex(rd(qts, b + START_L), ==, 0xffffffff);
        qtest_writel(qts, b + START_H, 0xffffffff);
        g_assert_cmphex(rd(qts, b + START_H), ==, 0xffff);
        qtest_writel(qts, b + END_L, 0);
        g_assert_cmphex(rd(qts, b + END_L), ==, 0xfff);
        qtest_writel(qts, b + END_L, 0x12345678);
        g_assert_cmphex(rd(qts, b + END_L), ==, 0x12345fff);
        qtest_writel(qts, b + END_H, 0xffffffff);
        g_assert_cmphex(rd(qts, b + END_H), ==, 0xffff);
        /* DEF_CONTROL: DEF 1, CH_MODE 0, ENABLE Ah whatever is written */
        qtest_writel(qts, b + DEF, 0xffffffef);
        g_assert_cmphex(rd(qts, b + DEF), ==, 0x0f3fff4a);
        qtest_writel(qts, b + DEF, 0);
        g_assert_cmphex(rd(qts, b + DEF), ==, 0x4a);
        /* reserved words inside the endpoint */
        qtest_writel(qts, b + 0x4, 0xffffffff);
        g_assert_cmphex(rd(qts, b + 0x4), ==, 0);
        g_assert_cmphex(rd(qts, b + 0x24), ==, 0);
        g_assert_cmphex(rd(qts, b + 0x3fc), ==, 0);
    }
    /* endpoints are separate */
    qtest_writel(qts, eps[0].base + START_H, 0x1);
    g_assert_cmphex(rd(qts, eps[0].base + START_H), ==, 0x1);
    g_assert_cmphex(rd(qts, eps[1].base + START_H), ==, 0xffff);
    /* system reset */
    qtest_system_reset(qts);
    check_resets(qts);
    qtest_quit(qts);
}

/* LOCK: R/W1TS, freezes its region until reset. */
static void test_lock(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int e = 0; e < G_N_ELEMENTS(eps); e++) {
        uint64_t b = eps[e].base;
        uint32_t id = eps[e].privid << 8;

        /* REGION_0: configure, then lock with the same write */
        qtest_writel(qts, b + START_L, 0x80000000);
        qtest_writel(qts, b + END_L, 0x8000f000);
        qtest_writel(qts, b + CTL, 0x000a3c00 | LOCK | 0xa);
        g_assert_cmphex(rd(qts, b + CTL), ==, 0x000a3c1a);
        /* writing 0 does not clear LOCK, nor any other field */
        qtest_writel(qts, b + CTL, 0);
        g_assert_cmphex(rd(qts, b + CTL), ==, 0x000a3c1a);
        /* the region's addresses are frozen too */
        qtest_writel(qts, b + START_L, 0x1000);
        qtest_writel(qts, b + START_H, 0x1);
        qtest_writel(qts, b + END_L, 0x2000);
        qtest_writel(qts, b + END_H, 0x1);
        g_assert_cmphex(rd(qts, b + START_L), ==, 0x80000000);
        g_assert_cmphex(rd(qts, b + START_H), ==, 0);
        g_assert_cmphex(rd(qts, b + END_L), ==, 0x8000ffff);
        g_assert_cmphex(rd(qts, b + END_H), ==, 0);
        /* the default region is not locked by REGION_0's LOCK */
        qtest_writel(qts, b + DEF, 0x00201100);
        g_assert_cmphex(rd(qts, b + DEF), ==, 0x0020114a);
        /* DEF_CONTROL's own LOCK */
        qtest_writel(qts, b + DEF, LOCK);
        g_assert_cmphex(rd(qts, b + DEF), ==, 0x5a);
        qtest_writel(qts, b + DEF, id);
        g_assert_cmphex(rd(qts, b + DEF), ==, 0x5a);
    }
    /* only a reset unlocks */
    qtest_system_reset(qts);
    check_resets(qts);
    qtest_writel(qts, eps[4].base + START_L, 0x1000);
    g_assert_cmphex(rd(qts, eps[4].base + START_L), ==, 0x1000);
    qtest_quit(qts);
}

/*
 * Reset source main_srst_mod_g_rst_n: a software MAIN power-on reset
 * (POR_RST_CTRL SW_MAIN_POR = 4'b0110) takes every register, LOCK
 * included, back to TI's reset, although the block is in the DMSC's
 * MCU-side window.
 */
static void test_main_reset(void)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off "
                                 "-machine j784s4-evm,ctrlmmr-lock=off");

    for (int e = 0; e < G_N_ELEMENTS(eps); e++) {
        uint64_t b = eps[e].base;

        qtest_writel(qts, b + START_L, 0x1000);
        qtest_writel(qts, b + END_H, 0x2);
        qtest_writel(qts, b + CTL, 0x00a0000a | LOCK);
        qtest_writel(qts, b + DEF, 0x00100000 | LOCK);
    }
    g_assert_cmphex(rd(qts, eps[2].base + START_L), ==, 0x1000);
    qtest_writel(qts, POR_RST_CTRL, 0x60000);
    qtest_clock_step(qts, 1000);
    check_resets(qts);
    qtest_writel(qts, eps[0].base + START_L, 0x2000);
    g_assert_cmphex(rd(qts, eps[0].base + START_L), ==, 0x2000);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/dmpac-isc/resets", test_resets);
    qtest_add_func("/j784s4/dmpac-isc/fields", test_fields);
    qtest_add_func("/j784s4/dmpac-isc/lock", test_lock);
    qtest_add_func("/j784s4/dmpac-isc/main-reset", test_main_reset);
    return g_test_run();
}
