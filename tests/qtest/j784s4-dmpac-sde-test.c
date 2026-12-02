/*
 * QTest for the J784S4 DMPAC0_SDE_0 (ti-k3-dmpac-sde) at 0x0F500000
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * From TI's register workbook J784S4_Registers_Public_20250808, sheet
 * 93_DMPAC0_SDE_0 (41 registers; the table generated from
 * it): every register reads TI's reset, every
 * R/W bit keeps a write and the others do not; then the behaviours the
 * model claims (hw/misc/ti-k3-dmpac-sde.c): CTRL.SDEEN gating a frame,
 * STATUS.SDEIDLE following it, IMGRES setting the blocks of a frame
 * (with TI's clamps), SDE_BLK_DONE / SDE_FRAME_DONE pulses, SDEEN cleared
 * mid-frame, the sub-module fields of STATUS (ACTIVE while a frame runs,
 * MEDFCGSTAT with CTRL.MEDFEN latched at init), sub-word accesses and a
 * system reset.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS "-machine j784s4-evm,offscope-alarm=off"
#define MMR 0x0f500000ULL
#define RAM 0x0f540000ULL
#define SDE "/machine/soc/dmpac-sde"

#define CTRL    0x04
#define STATUS  0x08
#define IMGRES  0x0c
#define SDEEN   (1u << 1)
#define SDEIDLE (1u << 10)
/* STATUS while a frame runs: LCC, SCA, DRCG, DPACK ACTIVE (+ MEDFCG) */
#define RUN      0x151
#define RUN_MEDF 0x155

enum { BLK_DONE, FRAME_DONE, READ_ERROR, WRITE_ERROR };

typedef struct SdeReg {
    unsigned region;
    uint32_t off;
    uint32_t count;
    uint32_t reset;
    uint32_t rw;
    const char *name;
} SdeReg;

static const SdeReg sde_regs[] = {
#include "../../hw/misc/ti-k3-dmpac-sde-regs.c.inc"
};

static uint64_t reg_addr(const SdeReg *r, uint32_t j)
{
    return (r->region ? RAM : MMR) + r->off + 4 * j;
}

/* The entries of a family tested: first, second, middle and last. */
static uint32_t pick(const SdeReg *r, unsigned k)
{
    uint32_t idx[4] = { 0, 1, r->count / 2, r->count - 1 };

    return MIN(idx[k], r->count - 1);
}

static void test_resets(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    g_assert_cmpuint(ARRAY_SIZE(sde_regs), ==, 41);
    for (size_t i = 0; i < ARRAY_SIZE(sde_regs); i++) {
        const SdeReg *r = &sde_regs[i];
        for (unsigned k = 0; k < 4; k++) {
            uint32_t v = qtest_readl(qts, reg_addr(r, pick(r, k)));
            if (v != r->reset) {
                g_test_message("%s[%u] reads 0x%08x, TI reset 0x%08x",
                               r->name, pick(r, k), v, r->reset);
            }
            g_assert_cmphex(v, ==, r->reset);
        }
    }
    qtest_quit(qts);
}

static void test_rw_bits(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    static const uint32_t pats[] = { 0xffffffff, 0x00000000, 0xa5a5a5a5,
                                     0x5a5a5a5a };

    for (size_t i = 0; i < ARRAY_SIZE(sde_regs); i++) {
        const SdeReg *r = &sde_regs[i];
        if (r->off == CTRL && r->region == 0) {
            continue;   /* SDEEN has side effects: test_frame */
        }
        for (unsigned k = 0; k < 4; k++) {
            uint64_t a = reg_addr(r, pick(r, k));
            for (size_t p = 0; p < ARRAY_SIZE(pats); p++) {
                uint32_t exp = (r->reset & ~r->rw) | (pats[p] & r->rw);
                qtest_writel(qts, a, pats[p]);
                g_assert_cmphex(qtest_readl(qts, a), ==, exp);
            }
            qtest_writel(qts, a, r->reset);
        }
    }
    /* CTRL: bits 3:1 R/W, the rest read 0 (frame not started). */
    qtest_writel(qts, MMR + CTRL, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, MMR + CTRL), ==, 0xe);
    qtest_writel(qts, MMR + CTRL, 0);
    g_assert_cmphex(qtest_readl(qts, MMR + CTRL), ==, 0);
    qtest_quit(qts);
}

static void start_frame(QTestState *qts)
{
    qtest_set_irq_in(qts, SDE, "hts-init", 0, 1);
    qtest_set_irq_in(qts, SDE, "hts-init", 0, 0);
}

static void tstart(QTestState *qts)
{
    qtest_set_irq_in(qts, SDE, "hts-tstart", 0, 1);
    qtest_set_irq_in(qts, SDE, "hts-tstart", 0, 0);
}

/* Runs a frame of IMGRES imgres; checks it takes exactly blocks starts. */
static void run_frame(QTestState *qts, uint32_t imgres, unsigned blocks)
{
    unsigned b0 = qtest_get_irq_raises(qts, BLK_DONE);
    unsigned f0 = qtest_get_irq_raises(qts, FRAME_DONE);

    qtest_writel(qts, MMR + IMGRES, imgres);
    start_frame(qts);
    g_assert_cmphex(qtest_readl(qts, MMR + STATUS), ==, RUN_MEDF);
    for (unsigned i = 1; i < blocks; i++) {
        tstart(qts);
        g_assert_cmpuint(qtest_get_irq_raises(qts, BLK_DONE), ==, b0 + i);
        g_assert_cmpuint(qtest_get_irq_raises(qts, FRAME_DONE), ==, f0);
    }
    g_assert_cmphex(qtest_readl(qts, MMR + STATUS) & SDEIDLE, ==, 0);
    tstart(qts);
    g_assert_cmpuint(qtest_get_irq_raises(qts, BLK_DONE), ==, b0 + blocks);
    g_assert_cmpuint(qtest_get_irq_raises(qts, FRAME_DONE), ==, f0 + 1);
    g_assert_cmphex(qtest_readl(qts, MMR + STATUS), ==, SDEIDLE);
    /* Idle again: a further start does nothing. */
    tstart(qts);
    g_assert_cmpuint(qtest_get_irq_raises(qts, BLK_DONE), ==, b0 + blocks);
    g_assert_cmpuint(qtest_get_irq_raises(qts, FRAME_DONE), ==, f0 + 1);
}

static void test_frame(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_irq_intercept_out_named(qts, SDE, "intr");

    /* SDEEN 0: init starts nothing, starts do nothing. */
    start_frame(qts);
    tstart(qts);
    g_assert_cmphex(qtest_readl(qts, MMR + STATUS), ==, SDEIDLE);
    g_assert_cmpuint(qtest_get_irq_raises(qts, BLK_DONE), ==, 0);
    g_assert_cmpuint(qtest_get_irq_raises(qts, FRAME_DONE), ==, 0);

    qtest_writel(qts, MMR + CTRL, SDEEN | (1u << 2) | (1u << 3));
    g_assert_cmphex(qtest_readl(qts, MMR + CTRL), ==, 0xe);
    g_assert_cmphex(qtest_readl(qts, MMR + STATUS), ==, SDEIDLE);

    /* Smallest image 128x64: 2 blocks across, 7 rows. */
    run_frame(qts, 0x00000000, 2 * 7);
    /* 1280x720 (IWINC 72, IHINC 41): 20 * 89. */
    run_frame(qts, (72 << 16) | 41, 20 * 89);
    /* Width not a multiple of 64: IWINC 1 = 144 px, 3 blocks across. */
    run_frame(qts, (1 << 16) | 0, 3 * 7);
    /* Over the limits: IWINC 127, IHINC 63 count as 120 / 60 = 2048x1024. */
    run_frame(qts, 0x007f003f, 32 * 127);
    g_assert_cmphex(qtest_readl(qts, MMR + IMGRES), ==, 0x007f003f);
    /* IMGRES is latched at init: a write mid-frame does not change it. */
    qtest_writel(qts, MMR + IMGRES, 0);
    start_frame(qts);
    qtest_writel(qts, MMR + IMGRES, 0x007f003f);
    for (unsigned i = 0; i < 14; i++) {
        tstart(qts);
    }
    g_assert_cmphex(qtest_readl(qts, MMR + STATUS), ==, SDEIDLE);

    /* SDEEN cleared mid-frame: idle at once, no frame done. */
    {
        unsigned f0 = qtest_get_irq_raises(qts, FRAME_DONE);
        qtest_writel(qts, MMR + IMGRES, 0);
        start_frame(qts);
        tstart(qts);
        g_assert_cmphex(qtest_readl(qts, MMR + STATUS), ==, RUN_MEDF);
        qtest_writel(qts, MMR + CTRL, 0);
        g_assert_cmphex(qtest_readl(qts, MMR + STATUS), ==, SDEIDLE);
        for (unsigned i = 0; i < 14; i++) {
            tstart(qts);
        }
        g_assert_cmpuint(qtest_get_irq_raises(qts, FRAME_DONE), ==, f0);
    }
    /* No error events: nothing is read or written. */
    g_assert_cmpuint(qtest_get_irq_raises(qts, READ_ERROR), ==, 0);
    g_assert_cmpuint(qtest_get_irq_raises(qts, WRITE_ERROR), ==, 0);
    qtest_quit(qts);
}

/* STATUS sub-module fields: MEDFCGSTAT follows MEDFEN as latched at init. */
static void test_status_submodules(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_irq_intercept_out_named(qts, SDE, "intr");
    qtest_writel(qts, MMR + IMGRES, 0);

    /* Without MEDFEN: LCC, SCA, DRCG, DPACK ACTIVE, MEDFCG IDLE. */
    qtest_writel(qts, MMR + CTRL, SDEEN);
    start_frame(qts);
    g_assert_cmphex(qtest_readl(qts, MMR + STATUS), ==, RUN);
    /* MEDFEN set mid-frame: no change until the next init. */
    qtest_writel(qts, MMR + CTRL, SDEEN | (1u << 2));
    tstart(qts);
    g_assert_cmphex(qtest_readl(qts, MMR + STATUS), ==, RUN);
    /* STATUS is read-only. */
    qtest_writel(qts, MMR + STATUS, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, MMR + STATUS), ==, RUN);
    for (unsigned i = 1; i < 14; i++) {
        tstart(qts);
    }
    g_assert_cmphex(qtest_readl(qts, MMR + STATUS), ==, SDEIDLE);

    /* The next frame latches MEDFEN 1. */
    start_frame(qts);
    g_assert_cmphex(qtest_readl(qts, MMR + STATUS), ==, RUN_MEDF);
    /* MEDFEN cleared mid-frame: still shown until the frame ends. */
    qtest_writel(qts, MMR + CTRL, SDEEN);
    g_assert_cmphex(qtest_readl(qts, MMR + STATUS), ==, RUN_MEDF);
    /* SDEEN cleared: every sub-module IDLE at once. */
    qtest_writel(qts, MMR + CTRL, 0);
    g_assert_cmphex(qtest_readl(qts, MMR + STATUS), ==, SDEIDLE);
    qtest_quit(qts);
}

static void test_subword_and_reset(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    /* PNLTY (0x1C, R/W 0x007f00ff): bytes go to their lanes only. */
    qtest_writeb(qts, MMR + 0x1e, 0x55);
    g_assert_cmphex(qtest_readl(qts, MMR + 0x1c), ==, 0x005500c0);
    qtest_writew(qts, MMR + 0x1c, 0x1234);
    g_assert_cmphex(qtest_readl(qts, MMR + 0x1c), ==, 0x00550034);
    g_assert_cmphex(qtest_readb(qts, MMR + 0x1e), ==, 0x55);
    g_assert_cmphex(qtest_readw(qts, MMR + 0x00), ==, 0x0100);
    g_assert_cmphex(qtest_readw(qts, MMR + 0x02), ==, 0x6484);

    /* A frame in progress and changed registers: reset restores TI's. */
    qtest_writel(qts, MMR + CTRL, SDEEN);
    start_frame(qts);
    g_assert_cmphex(qtest_readl(qts, MMR + STATUS), ==, RUN);
    qtest_system_reset(qts);
    g_assert_cmphex(qtest_readl(qts, MMR + CTRL), ==, 0);
    g_assert_cmphex(qtest_readl(qts, MMR + STATUS), ==, 0x400);
    g_assert_cmphex(qtest_readl(qts, MMR + 0x1c), ==, 0x001000c0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("j784s4/dmpac-sde/resets", test_resets);
    qtest_add_func("j784s4/dmpac-sde/rw-bits", test_rw_bits);
    qtest_add_func("j784s4/dmpac-sde/frame", test_frame);
    qtest_add_func("j784s4/dmpac-sde/status-submodules",
                   test_status_submodules);
    qtest_add_func("j784s4/dmpac-sde/subword-reset", test_subword_and_reset);
    return g_test_run();
}
