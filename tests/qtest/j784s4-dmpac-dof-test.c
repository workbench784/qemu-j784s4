/*
 * QTest: J784S4 DMPAC0_DOF_0 (ti-k3-dmpac-dof)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Expected values: TI's register workbook J784S4_Registers_Public_20250808
 * sheet 86_DMPAC0_DOF_0 (offsets, resets, R/W fields); TREE[16] stride
 * 0x20 and DOFCSHIST at 0x300 from TI's PDK overlay (cslr_dmpac.h,
 * CSL_dmpac_dofRegs). Checks every register word's reset, its R/W bits,
 * read-only and reserved bits, the engine memories, the HTS start gated
 * by CR.DOF_EN_CFG (STAT.DOFACT_STS), and the paxel rows of a frame (the
 * "hts-tstart" input: RES's size in 2x2 paxels, STAT.CURPAXADDRX/Y,
 * DOF_ROW_DONE and DOF_FRAME_DONE, no error event).
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MACHINE_ARGS "-machine j784s4-evm,offscope-alarm=off"
#define MMR 0x0f480000ULL
#define RAM 0x0f4c0000ULL
#define DOF_PATH "/machine/soc/dmpac-dof"

typedef struct Reg {
    const char *name;
    uint32_t off;
    unsigned count;
    uint32_t stride;
    uint32_t reset;
    uint32_t rw;
} Reg;

static const Reg regs[] = {
    { "PID",           0x000,  1, 0,    0x64900100, 0 },
    { "CR",            0x004,  1, 0,    0,          0x0307001f },
    { "STAT",          0x008,  1, 0,    0,          0 },
    { "RES",           0x010,  1, 0,    0,          0x07ff0fff },
    { "SR",            0x014,  1, 0,    0x303000bf, 0x3f3f00ff },
    { "SOF",           0x018,  1, 0,    0,          0x00000fff },
    { "CFGWBASE",      0x020,  1, 0,    0,          0x000fffff },
    { "CFGWWIDTH",     0x024,  1, 0,    0,          0x00001fff },
    { "CFGWHEIGHT",    0x028,  1, 0,    0,          0x0000001f },
    { "RFGWBASE",      0x030,  1, 0,    0,          0x000fffff },
    { "RFGWWIDTH",     0x034,  1, 0,    0,          0x00001fff },
    { "RFGWHEIGHT",    0x038,  1, 0,    0,          0x000000ff },
    { "SPBUFBASE",     0x040,  1, 0,    0x02000000, 0x070fffff },
    { "TPBUFBASE",     0x044,  1, 0,    0x02000000, 0x070fffff },
    { "BMBUFBASE",     0x048,  1, 0,    0x02000000, 0x070fffff },
    { "FVBUFBASE",     0x04c,  1, 0,    0x02000000, 0x070fffff },
    { "MSFR",          0x060,  1, 0,    0x00000018, 0x0000001f },
    { "CSCFGR",        0x064,  1, 0,    0,          0x03ff00ff },
    { "PSA_CTRL",      0x070,  1, 0,    0,          0x00000001 },
    { "PSA_SIGNATURE", 0x074,  1, 0,    0xffffffff, 0 },
    { "TREE_TH0",      0x080, 16, 0x20, 0,          0x0000ffff },
    { "TREE_TH10",     0x084, 16, 0x20, 0,          0x0000ffff },
    { "TREE_TH11",     0x088, 16, 0x20, 0,          0x0000ffff },
    { "TREE_WT00",     0x08c, 16, 0x20, 0,          0x0000ffff },
    { "TREE_WT01",     0x090, 16, 0x20, 0,          0x0000ffff },
    { "TREE_WT10",     0x094, 16, 0x20, 0,          0x0000ffff },
    { "TREE_WT11",     0x098, 16, 0x20, 0,          0x0000ffff },
    { "TREE_FIDS",     0x09c, 16, 0x20, 0,          0x000001ff },
    { "DOFCSHIST",     0x300, 16, 0x04, 0,          0 },
};

/* Reserved words: read 0, writes dropped (0x380: not DOFCSHIST). */
static const uint32_t reserved[] = {
    0x00c, 0x01c, 0x02c, 0x03c, 0x050, 0x05c, 0x068, 0x078, 0x07c,
    0x280, 0x2fc, 0x340, 0x380, 0x3bc, 0xffc,
};

static uint32_t rd(QTestState *qts, uint32_t off)
{
    return qtest_readl(qts, MMR + off);
}

static void wr(QTestState *qts, uint32_t off, uint32_t v)
{
    qtest_writel(qts, MMR + off, v);
}

static void check_resets(QTestState *qts)
{
    for (size_t i = 0; i < ARRAY_SIZE(regs); i++) {
        for (unsigned j = 0; j < regs[i].count; j++) {
            uint32_t off = regs[i].off + j * regs[i].stride;

            g_assert_cmphex(rd(qts, off), ==, regs[i].reset);
        }
    }
}

static void test_reset(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    check_resets(qts);
    for (size_t i = 0; i < ARRAY_SIZE(reserved); i++) {
        g_assert_cmphex(rd(qts, reserved[i]), ==, 0);
    }
    qtest_quit(qts);
}

static void test_rw(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    for (size_t i = 0; i < ARRAY_SIZE(regs); i++) {
        const Reg *r = &regs[i];

        if (!strcmp(r->name, "CR")) {
            continue;           /* test_start covers CR */
        }
        for (unsigned j = 0; j < r->count; j++) {
            uint32_t off = r->off + j * r->stride;

            wr(qts, off, 0xffffffff);
            g_assert_cmphex(rd(qts, off), ==, (r->reset & ~r->rw) | r->rw);
            wr(qts, off, 0);
            g_assert_cmphex(rd(qts, off), ==, r->reset & ~r->rw);
            /* a distinct value per array entry: entries are separate */
            wr(qts, off, 0x5a5a5a00u | j);
            g_assert_cmphex(rd(qts, off), ==,
                            (r->reset & ~r->rw) |
                            ((0x5a5a5a00u | j) & r->rw));
        }
    }
    for (unsigned j = 0; j < 16; j++) {
        g_assert_cmphex(rd(qts, 0x080 + j * 0x20) & 0xff, ==, j);
    }
    wr(qts, 0x004, 0xffffffff);
    g_assert_cmphex(rd(qts, 0x004), ==, 0x0307001f);
    for (size_t i = 0; i < ARRAY_SIZE(reserved); i++) {
        wr(qts, reserved[i], 0xffffffff);
        g_assert_cmphex(rd(qts, reserved[i]), ==, 0);
    }
    qtest_system_reset(qts);
    check_resets(qts);
    qtest_quit(qts);
}

static void test_ram(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);
    static const uint32_t offs[] = {
        0x00000, 0x01ffc, 0x02000, 0x20000, 0x22000, 0x24000, 0x28000,
        0x2c000, 0x2fffc, 0x3fffc,
    };

    for (size_t i = 0; i < ARRAY_SIZE(offs); i++) {
        g_assert_cmphex(qtest_readl(qts, RAM + offs[i]), ==, 0);
        qtest_writel(qts, RAM + offs[i], 0x12345678);
        g_assert_cmphex(qtest_readl(qts, RAM + offs[i]), ==, 0);
    }
    qtest_quit(qts);
}

static void start(QTestState *qts)
{
    qtest_set_irq_in(qts, DOF_PATH, "hts-start", 0, 1);
    qtest_set_irq_in(qts, DOF_PATH, "hts-start", 0, 0);
}

static void check_no_intd(QTestState *qts)
{
    for (int n = 0; n < 5; n++) {
        g_assert_false(qtest_get_irq(qts, n));
    }
}

static void test_start(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_irq_intercept_out_named(qts, DOF_PATH, "intd");

    /* DOF_EN_CFG = 0: a start is ignored */
    wr(qts, 0x004, 0x0000001e);
    start(qts);
    g_assert_cmphex(rd(qts, 0x008), ==, 0);

    /* DOF_EN_CFG = 1 alone does not start a frame */
    wr(qts, 0x004, 0x00000001);
    g_assert_cmphex(rd(qts, 0x008), ==, 0);

    /* the start's rising edge does; STAT is read-only */
    qtest_set_irq_in(qts, DOF_PATH, "hts-start", 0, 1);
    g_assert_cmphex(rd(qts, 0x008), ==, 1);
    wr(qts, 0x008, 0);
    g_assert_cmphex(rd(qts, 0x008), ==, 1);
    qtest_set_irq_in(qts, DOF_PATH, "hts-start", 0, 0);
    g_assert_cmphex(rd(qts, 0x008), ==, 1);

    /* no row (hts-tstart) is processed: the frame stays active */
    for (int i = 0; i < 4; i++) {
        qtest_clock_step(qts, 1000000);
        g_assert_cmphex(rd(qts, 0x008), ==, 1);
    }
    check_no_intd(qts);
    g_assert_cmphex(rd(qts, 0x074), ==, 0xffffffff);

    /* other CR bits written during the frame leave it running */
    wr(qts, 0x004, 0x03070001);
    g_assert_cmphex(rd(qts, 0x008), ==, 1);

    /* clearing DOF_EN_CFG ends it; enabling again does not restart */
    wr(qts, 0x004, 0x03070000);
    g_assert_cmphex(rd(qts, 0x008), ==, 0);
    wr(qts, 0x004, 0x00000001);
    g_assert_cmphex(rd(qts, 0x008), ==, 0);
    start(qts);
    g_assert_cmphex(rd(qts, 0x008), ==, 1);

    /* a system reset ends the frame and clears CR */
    qtest_system_reset(qts);
    g_assert_cmphex(rd(qts, 0x008), ==, 0);
    g_assert_cmphex(rd(qts, 0x004), ==, 0);
    start(qts);
    g_assert_cmphex(rd(qts, 0x008), ==, 0);
    check_no_intd(qts);
    qtest_quit(qts);
}

static void tstart(QTestState *qts)
{
    qtest_set_irq_in(qts, DOF_PATH, "hts-tstart", 0, 1);
    qtest_set_irq_in(qts, DOF_PATH, "hts-tstart", 0, 0);
}

#define STAT_PAX(x, y)  (((uint32_t)(x) << 10) | ((uint32_t)(y) << 1))

/*
 * Runs a frame of RES res: rows paxel rows of cols paxels; checks STAT
 * and the row / frame done events after every row.
 */
static void run_frame(QTestState *qts, uint32_t res, unsigned cols,
                      unsigned rows)
{
    unsigned r0 = qtest_get_irq_raises(qts, 0);
    unsigned f0 = qtest_get_irq_raises(qts, 1);

    wr(qts, 0x010, res);
    start(qts);
    g_assert_cmphex(rd(qts, 0x008), ==, 1);
    for (unsigned y = 0; y < rows; y++) {
        tstart(qts);
        g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, r0 + y + 1);
        if (y + 1 < rows) {
            g_assert_cmphex(rd(qts, 0x008), ==, STAT_PAX(cols - 1, y) | 1);
            g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, f0);
        }
    }
    /* the last row ends the frame; the address keeps the last paxel */
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, f0 + 1);
    g_assert_cmphex(rd(qts, 0x008), ==, STAT_PAX(cols - 1, rows - 1));
    /* idle: a further row start does nothing */
    tstart(qts);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, r0 + rows);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, f0 + 1);
    g_assert_cmphex(rd(qts, 0x008), ==, STAT_PAX(cols - 1, rows - 1));
}

static void test_rows(void)
{
    QTestState *qts = qtest_init(MACHINE_ARGS);

    qtest_irq_intercept_out_named(qts, DOF_PATH, "intd");

    /* no frame: a row start does nothing */
    tstart(qts);
    g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, 0);
    g_assert_cmphex(rd(qts, 0x008), ==, 0);

    wr(qts, 0x004, 0x00000001);
    /* 1280x720: 640 paxels across, 360 rows */
    run_frame(qts, (720u << 16) | 1280, 640, 360);
    g_assert_cmphex(rd(qts, 0x008), ==, 0x0009fece);
    /* TI's minimum 32x16 and maximum 2048x1024 */
    run_frame(qts, (16u << 16) | 32, 16, 8);
    run_frame(qts, (1024u << 16) | 2048, 1024, 512);
    /* outside TI's range: clamped (0x0 as 32x16, 4095x2047 as 2048x1024) */
    run_frame(qts, 0, 16, 8);
    run_frame(qts, 0x07ff0fff, 1024, 512);

    /* a frame start clears the paxel address; RES is latched there */
    wr(qts, 0x010, (16u << 16) | 64);
    start(qts);
    g_assert_cmphex(rd(qts, 0x008), ==, 1);
    wr(qts, 0x010, (1024u << 16) | 2048);
    for (unsigned y = 0; y < 8; y++) {
        tstart(qts);
    }
    g_assert_cmphex(rd(qts, 0x008), ==, STAT_PAX(31, 7));

    /* DOF_EN_CFG cleared mid-frame: no more rows, no frame done */
    {
        unsigned r0, f0;

        wr(qts, 0x010, (16u << 16) | 32);
        start(qts);
        tstart(qts);
        g_assert_cmphex(rd(qts, 0x008), ==, STAT_PAX(15, 0) | 1);
        wr(qts, 0x004, 0);
        g_assert_cmphex(rd(qts, 0x008), ==, STAT_PAX(15, 0));
        r0 = qtest_get_irq_raises(qts, 0);
        f0 = qtest_get_irq_raises(qts, 1);
        for (unsigned y = 0; y < 8; y++) {
            tstart(qts);
        }
        g_assert_cmpuint(qtest_get_irq_raises(qts, 0), ==, r0);
        g_assert_cmpuint(qtest_get_irq_raises(qts, 1), ==, f0);
    }

    /* no transfer is made: no read, write or MP0 error event */
    for (int n = 2; n < 5; n++) {
        g_assert_cmpuint(qtest_get_irq_raises(qts, n), ==, 0);
    }
    /* a system reset clears the paxel address */
    qtest_system_reset(qts);
    g_assert_cmphex(rd(qts, 0x008), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/dmpac-dof/reset", test_reset);
    qtest_add_func("/j784s4/dmpac-dof/rw", test_rw);
    qtest_add_func("/j784s4/dmpac-dof/ram", test_ram);
    qtest_add_func("/j784s4/dmpac-dof/start", test_start);
    qtest_add_func("/j784s4/dmpac-dof/rows", test_rows);
    return g_test_run();
}
