/*
 * QTest: J784S4 DMPAC0 top registers (ti-j784s4-dmpac-top) at 0x0F400000
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Expected values: TI's register workbook J784S4_Registers_Public_20250808
 * sheet 84_DMPAC0, region DMPAC_REGS_CFG_IP_MMRS: PID 0x0 (64801100h, all
 * fields R), ENABLE 0x18 (SDE_EN 2, DOF_EN 1, DMPAC_EN 0, R/W, reset 0),
 * CG_ENABLE_OVERRIDE 0x1C (CG_OVERRIDE 0, R/W, reset 0).
 *
 * - reset: the three registers read TI's resets, reserved words read 0.
 * - rw: only TI's R/W bits take a write, PID and reserved words keep
 *   theirs; a system reset and DMPAC0's LPSC module reset (MAIN PSC0
 *   LPSC 103 through SwRstDisable, as j784s4-atl-test) bring the resets
 *   back.
 * - gate-dof: an HTS start and task start of the DOF ("hts" lines 0 and
 *   1 of the block) reach the engine only with DMPAC_EN and DOF_EN set
 *   (DOFCORE STAT.DOFACT_STS and the paxel address show it).
 * - gate-sde: an HTS init and task start of the SDE ("hts" lines 2 and
 *   3) reach it only with DMPAC_EN and SDE_EN set (STATUS.SDEIDLE and the
 *   SDE_BLK_DONE output show it).
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS "-machine j784s4-evm,offscope-alarm=off"
#define TOP         0x0f400000ULL
#define TOP_PATH    "/machine/soc/dmpac-top"
#define PID         0x00
#define ENABLE      0x18
#define CG          0x1c

#define DMPAC_EN    (1u << 0)
#define DOF_EN      (1u << 1)
#define SDE_EN      (1u << 2)

/* the "hts" lines of the block */
enum { DOF_START, DOF_TSTART, SDE_INIT, SDE_TSTART };

#define DOF         0x0f480000ULL
#define DOF_CR      0x004
#define DOF_STAT    0x008
#define DOF_RES     0x010

#define SDE         0x0f500000ULL
#define SDE_PATH    "/machine/soc/dmpac-sde"
#define SDE_CTRL    0x04
#define SDE_STATUS  0x08
#define SDE_SDEEN   (1u << 1)
#define SDE_IDLE    0x400
#define SDE_RUN     0x151       /* LCC, SCA, DRCG, DPACK ACTIVE */
#define SDE_BLK_DONE 0

/* MAIN PSC0 (0x00400000), LPSC 103 (DMPAC) in power domain 28 */
#define PSC         0x00400000ULL
#define PSC_PTCMD   0x120
#define PSC_PDCTL(n) (0x300 + 4 * (n))
#define PSC_MDSTAT(n) (0x800 + 4 * (n))
#define PSC_MDCTL(n) (0xa00 + 4 * (n))
#define LPSC_DMPAC  103
#define PD_DMPAC    28

static uint32_t rd(QTestState *qts, uint32_t off)
{
    return qtest_readl(qts, TOP + off);
}

static void wr(QTestState *qts, uint32_t off, uint32_t v)
{
    qtest_writel(qts, TOP + off, v);
}

static void pulse(QTestState *qts, int line)
{
    qtest_set_irq_in(qts, TOP_PATH, "hts", line, 1);
    qtest_set_irq_in(qts, TOP_PATH, "hts", line, 0);
}

static const uint32_t reserved[] = { 0x04, 0x08, 0x10, 0x14, 0x20, 0x100,
                                     0x3fc };

static void check_resets(QTestState *qts)
{
    g_assert_cmphex(rd(qts, PID), ==, 0x64801100);
    g_assert_cmphex(rd(qts, ENABLE), ==, 0);
    g_assert_cmphex(rd(qts, CG), ==, 0);
    for (size_t i = 0; i < ARRAY_SIZE(reserved); i++) {
        g_assert_cmphex(rd(qts, reserved[i]), ==, 0);
    }
}

static void test_reset(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    check_resets(qts);
    qtest_quit(qts);
}

static void dirty(QTestState *qts)
{
    wr(qts, ENABLE, 0xffffffff);
    wr(qts, CG, 0xffffffff);
    g_assert_cmphex(rd(qts, ENABLE), ==, 0x7);
    g_assert_cmphex(rd(qts, CG), ==, 0x1);
}

/* LPSC 103's next state (as j784s4-atl-test): true once MDSTAT shows it */
static bool lpsc_set(QTestState *qts, uint32_t next)
{
    qtest_writel(qts, PSC + PSC_PDCTL(PD_DMPAC), 1);
    qtest_writel(qts, PSC + PSC_MDCTL(LPSC_DMPAC),
                 (qtest_readl(qts, PSC + PSC_MDCTL(LPSC_DMPAC)) & ~0x1fu) |
                 next);
    qtest_writel(qts, PSC + PSC_PTCMD, 1u << PD_DMPAC);
    return (qtest_readl(qts, PSC + PSC_MDSTAT(LPSC_DMPAC)) & 0x1f) == next;
}

static void test_rw(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    /* each R/W bit alone, and a pattern with none of them */
    for (int b = 0; b < 3; b++) {
        wr(qts, ENABLE, 1u << b);
        g_assert_cmphex(rd(qts, ENABLE), ==, 1u << b);
    }
    wr(qts, ENABLE, 0xfffffff8);
    g_assert_cmphex(rd(qts, ENABLE), ==, 0);
    wr(qts, CG, 0xfffffffe);
    g_assert_cmphex(rd(qts, CG), ==, 0);
    dirty(qts);
    wr(qts, ENABLE, 0);
    wr(qts, CG, 0);
    g_assert_cmphex(rd(qts, ENABLE), ==, 0);
    g_assert_cmphex(rd(qts, CG), ==, 0);

    /* PID and the reserved words ignore writes */
    wr(qts, PID, 0);
    for (size_t i = 0; i < ARRAY_SIZE(reserved); i++) {
        wr(qts, reserved[i], 0xffffffff);
    }
    check_resets(qts);

    /* resets */
    dirty(qts);
    qtest_system_reset(qts);
    check_resets(qts);
    g_assert_true(lpsc_set(qts, 3));
    dirty(qts);
    g_assert_true(lpsc_set(qts, 0));        /* SwRstDisable */
    g_assert_true(lpsc_set(qts, 3));
    check_resets(qts);
    qtest_quit(qts);
}

static uint32_t dof_stat(QTestState *qts)
{
    return qtest_readl(qts, DOF + DOF_STAT);
}

static void test_gate_dof(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    static const uint32_t gated[] = { 0, DMPAC_EN, DOF_EN,
                                      DMPAC_EN | SDE_EN, DOF_EN | SDE_EN };

    /* the engine itself enabled; a 64x32 frame: 16 rows of 32 paxels */
    qtest_writel(qts, DOF + DOF_RES, (32u << 16) | 64);
    qtest_writel(qts, DOF + DOF_CR, 1);

    for (size_t i = 0; i < ARRAY_SIZE(gated); i++) {
        wr(qts, ENABLE, gated[i]);
        pulse(qts, DOF_START);
        g_assert_cmphex(dof_stat(qts), ==, 0);
    }
    wr(qts, ENABLE, DMPAC_EN | DOF_EN);
    pulse(qts, DOF_START);
    g_assert_cmphex(dof_stat(qts), ==, 1);

    /* a task start (one paxel row) is gated the same way */
    for (size_t i = 0; i < ARRAY_SIZE(gated); i++) {
        wr(qts, ENABLE, gated[i]);
        pulse(qts, DOF_TSTART);
        g_assert_cmphex(dof_stat(qts), ==, 1);
    }
    wr(qts, ENABLE, DMPAC_EN | DOF_EN | SDE_EN);
    pulse(qts, DOF_TSTART);
    /* row 0 done, X = its last paxel (31), the frame still active */
    g_assert_cmphex(dof_stat(qts), ==, (31u << 10) | 1);
    pulse(qts, DOF_TSTART);
    g_assert_cmphex(dof_stat(qts), ==, (31u << 10) | (1u << 1) | 1);
    qtest_quit(qts);
}

static void test_gate_sde(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    static const uint32_t gated[] = { 0, DMPAC_EN, SDE_EN,
                                      DMPAC_EN | DOF_EN, DOF_EN | SDE_EN };
    unsigned b0;

    qtest_irq_intercept_out_named(qts, SDE_PATH, "intr");
    qtest_writel(qts, SDE + SDE_CTRL, SDE_SDEEN);

    for (size_t i = 0; i < ARRAY_SIZE(gated); i++) {
        wr(qts, ENABLE, gated[i]);
        pulse(qts, SDE_INIT);
        g_assert_cmphex(qtest_readl(qts, SDE + SDE_STATUS), ==, SDE_IDLE);
    }
    wr(qts, ENABLE, DMPAC_EN | SDE_EN);
    pulse(qts, SDE_INIT);
    g_assert_cmphex(qtest_readl(qts, SDE + SDE_STATUS), ==, SDE_RUN);

    b0 = qtest_get_irq_raises(qts, SDE_BLK_DONE);
    for (size_t i = 0; i < ARRAY_SIZE(gated); i++) {
        wr(qts, ENABLE, gated[i]);
        pulse(qts, SDE_TSTART);
        g_assert_cmpuint(qtest_get_irq_raises(qts, SDE_BLK_DONE), ==, b0);
    }
    wr(qts, ENABLE, DMPAC_EN | DOF_EN | SDE_EN);
    pulse(qts, SDE_TSTART);
    g_assert_cmpuint(qtest_get_irq_raises(qts, SDE_BLK_DONE), ==, b0 + 1);
    g_assert_cmphex(qtest_readl(qts, SDE + SDE_STATUS), ==, SDE_RUN);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/dmpac-top/reset", test_reset);
    qtest_add_func("/j784s4/dmpac-top/rw", test_rw);
    qtest_add_func("/j784s4/dmpac-top/gate-dof", test_gate_dof);
    qtest_add_func("/j784s4/dmpac-top/gate-sde", test_gate_sde);
    return g_test_run();
}
