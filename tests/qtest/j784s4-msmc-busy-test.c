/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * QTest: the MSMC busy windows of TRM SPRUJ52E 8.1.2.3.2 (cache size
 * transition, CACHE_CTRL SZ_TRANSITION) and 8.1.2.3.3 / 8.1.2.14.2
 * (writeback-invalidate, WBINV_CTRL WBINV_ACTIVE), in MSMC_CFGS0 and
 * MSMC2_CFGS0 (hw/misc/ti-j7-msmc.c).
 *
 * TI's rules shown here:
 * - a new CACHE_SIZE starts the transition, SZ_TRANSITION 1 until it is
 *   complete, then 0; meanwhile CACHE_SIZE reads the previous value and
 *   further CACHE_SIZE writes are ignored; afterwards the new value reads;
 * - a trigger written to WBINV_CTRL sets WBINV_ACTIVE until all
 *   invalidations are complete; both triggers written together are done
 *   one after the other;
 * - with WBINV_ACTIVE 1 writes to EMIF_SF_WBINV, SRAM_SF_WBINV and
 *   CACHE_SIZE are ignored; the two triggers are ignored during a resize.
 * The model's own choices (TI is silent; HW-VERIFY marks in the model):
 * a window lasts WALK_NS of virtual time per snoop filter walked, a write
 * of the size CACHE_SIZE already holds starts no transition, the SRAM
 * window changes when the transition ends, and an ignored write is
 * dropped. A window ends by time alone, with no register read.
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define MSMC_CFG        0x6e000000ull
#define MSMC2_CFG       0x6c800000ull
#define CACHE_CTRL      0x1000
#define WBINV_CTRL      0x4000
#define SMIRSTAT        0x5008
#define SMIRC           0x5010
#define MSMC_SRAM       0x70000000ull
#define MSMC_SRAM_TOP   (MSMC_SRAM + 0x800000 - 0x100)  /* in the top MB */

#define CACHE_SIZE      0xfull
#define SZ_TRANSITION   (1ull << 4)
#define REPL_POLICY     (1ull << 8)
#define ALLOC_POLICY    (1ull << 10)
#define EMIF_SF_WBINV   (1ull << 0)
#define SRAM_SF_WBINV   (1ull << 4)
#define WBINV_ACTIVE    (1ull << 8)

#define WALK_NS         10000       /* the model's time per snoop filter */

static const uint64_t inst[] = { MSMC_CFG, MSMC2_CFG };

/* a new size: busy with the old size, then the new one */
static void test_resize_window(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(inst); i++) {
        uint64_t cc = inst[i] + CACHE_CTRL;

        g_assert_cmphex(qtest_readq(q, cc), ==, 0);
        qtest_writeq(q, cc, 2);
        g_assert_cmphex(qtest_readq(q, cc), ==, SZ_TRANSITION);
        qtest_clock_step(q, WALK_NS - 1);
        g_assert_cmphex(qtest_readq(q, cc), ==, SZ_TRANSITION);
        g_assert_cmphex(qtest_readl(q, cc), ==, SZ_TRANSITION);
        g_assert_cmphex(qtest_readl(q, cc + 4), ==, 0);
        qtest_clock_step(q, 1);
        g_assert_cmphex(qtest_readq(q, cc), ==, 2);
        /* non-zero to non-zero, 32-bit write: the same window */
        qtest_writel(q, cc, 5);
        g_assert_cmphex(qtest_readq(q, cc), ==, SZ_TRANSITION | 2);
        qtest_clock_step(q, WALK_NS);
        g_assert_cmphex(qtest_readq(q, cc), ==, 5);
        /* the size it already holds: no transition */
        qtest_writeq(q, cc, 5);
        g_assert_cmphex(qtest_readq(q, cc), ==, 5);
        /* SZ_TRANSITION is read-only */
        qtest_writeq(q, cc, 5 | SZ_TRANSITION);
        g_assert_cmphex(qtest_readq(q, cc), ==, 5);
    }
    qtest_quit(q);
}

/* during the transition: CACHE_SIZE writes ignored, the other fields not */
static void test_resize_ignores(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(inst); i++) {
        uint64_t cc = inst[i] + CACHE_CTRL;
        uint64_t wb = inst[i] + WBINV_CTRL;

        qtest_writeq(q, cc, 3);
        qtest_writeq(q, cc, 6);                     /* ignored */
        g_assert_cmphex(qtest_readq(q, cc), ==, SZ_TRANSITION);
        /* the policy fields are stored, the size written with them not */
        qtest_writeq(q, cc, ALLOC_POLICY | REPL_POLICY | 7);
        g_assert_cmphex(qtest_readq(q, cc), ==,
                        ALLOC_POLICY | REPL_POLICY | SZ_TRANSITION);
        /* a 32-bit write of the upper half changes nothing */
        qtest_writel(q, cc + 4, 0xffffffff);
        g_assert_cmphex(qtest_readq(q, cc), ==,
                        ALLOC_POLICY | REPL_POLICY | SZ_TRANSITION);
        /* the triggers are ignored during a resize */
        qtest_writeq(q, wb, EMIF_SF_WBINV | SRAM_SF_WBINV);
        g_assert_cmphex(qtest_readq(q, wb), ==, 0);
        qtest_clock_step(q, WALK_NS);
        g_assert_cmphex(qtest_readq(q, cc), ==,
                        ALLOC_POLICY | REPL_POLICY | 3);
        /* none of the ignored writes is done afterwards */
        g_assert_cmphex(qtest_readq(q, wb), ==, 0);
        qtest_clock_step(q, 4 * WALK_NS);
        g_assert_cmphex(qtest_readq(q, cc), ==,
                        ALLOC_POLICY | REPL_POLICY | 3);
        g_assert_cmphex(qtest_readq(q, wb), ==, 0);
    }
    qtest_quit(q);
}

/* the SRAM window follows CACHE_SIZE: it changes when the window ends */
static void test_resize_carve(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint64_t cc = MSMC_CFG + CACHE_CTRL;

    qtest_writel(q, MSMC_SRAM_TOP, 0x11112222);
    qtest_writeq(q, cc, 1);
    /* still memory during the transition */
    g_assert_cmphex(qtest_readl(q, MSMC_SRAM_TOP), ==, 0x11112222);
    g_assert_cmphex(qtest_readq(q, MSMC_CFG + SMIRSTAT), ==, 0);
    /*
     * The end by time alone: no MSMC register is read between the write
     * and the access that finds the top MB gone (the null slave).
     */
    qtest_clock_step(q, WALK_NS);
    g_assert_cmphex(qtest_readl(q, MSMC_SRAM_TOP), ==, 0);
    g_assert_cmphex(qtest_readq(q, MSMC_CFG + SMIRSTAT), ==, 1);
    g_assert_cmphex(qtest_readq(q, cc), ==, 1);
    qtest_writeq(q, MSMC_CFG + SMIRC, 1);
    /* back to all SRAM: cache until the transition ends, contents kept */
    qtest_writeq(q, cc, 0);
    g_assert_cmphex(qtest_readl(q, MSMC_SRAM_TOP), ==, 0);
    g_assert_cmphex(qtest_readq(q, MSMC_CFG + SMIRSTAT), ==, 1);
    qtest_clock_step(q, WALK_NS);
    g_assert_cmphex(qtest_readl(q, MSMC_SRAM_TOP), ==, 0x11112222);
    g_assert_cmphex(qtest_readq(q, cc), ==, 0);
    qtest_quit(q);
}

/* WBINV_ACTIVE: one walk per snoop filter named, the triggers read 0 */
static void test_wbinv_window(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(inst); i++) {
        uint64_t wb = inst[i] + WBINV_CTRL;

        g_assert_cmphex(qtest_readq(q, wb), ==, 0);
        qtest_writeq(q, wb, EMIF_SF_WBINV);
        g_assert_cmphex(qtest_readq(q, wb), ==, WBINV_ACTIVE);
        qtest_clock_step(q, WALK_NS - 1);
        g_assert_cmphex(qtest_readq(q, wb), ==, WBINV_ACTIVE);
        qtest_clock_step(q, 1);
        g_assert_cmphex(qtest_readq(q, wb), ==, 0);
        qtest_writel(q, wb, SRAM_SF_WBINV);         /* 32-bit */
        g_assert_cmphex(qtest_readl(q, wb), ==, WBINV_ACTIVE);
        qtest_clock_step(q, WALK_NS);
        g_assert_cmphex(qtest_readq(q, wb), ==, 0);
        /* both: the external filter, then the internal one */
        qtest_writeq(q, wb, EMIF_SF_WBINV | SRAM_SF_WBINV);
        qtest_clock_step(q, 2 * WALK_NS - 1);
        g_assert_cmphex(qtest_readq(q, wb), ==, WBINV_ACTIVE);
        qtest_clock_step(q, 1);
        g_assert_cmphex(qtest_readq(q, wb), ==, 0);
        /* no trigger bit: nothing starts; the upper half holds none */
        qtest_writeq(q, wb, WBINV_ACTIVE | 0xee);
        g_assert_cmphex(qtest_readq(q, wb), ==, 0);
        qtest_writel(q, wb + 4, 0xffffffff);
        g_assert_cmphex(qtest_readq(q, wb), ==, 0);
    }
    qtest_quit(q);
}

/* with WBINV_ACTIVE 1: the triggers and CACHE_SIZE ignore writes */
static void test_wbinv_ignores(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");

    for (int i = 0; i < ARRAY_SIZE(inst); i++) {
        uint64_t cc = inst[i] + CACHE_CTRL;
        uint64_t wb = inst[i] + WBINV_CTRL;

        qtest_writeq(q, wb, EMIF_SF_WBINV);
        qtest_clock_step(q, WALK_NS / 2);
        /* a second trigger neither restarts nor lengthens the walk */
        qtest_writeq(q, wb, SRAM_SF_WBINV);
        qtest_writeq(q, wb, EMIF_SF_WBINV | SRAM_SF_WBINV);
        /* CACHE_SIZE ignored (no transition), the policy field stored */
        qtest_writeq(q, cc, REPL_POLICY | 4);
        g_assert_cmphex(qtest_readq(q, cc), ==, REPL_POLICY);
        g_assert_cmphex(qtest_readq(q, wb), ==, WBINV_ACTIVE);
        qtest_clock_step(q, WALK_NS - WALK_NS / 2);
        g_assert_cmphex(qtest_readq(q, wb), ==, 0);
        g_assert_cmphex(qtest_readq(q, cc), ==, REPL_POLICY);
        /* nothing ignored is done afterwards */
        qtest_clock_step(q, 4 * WALK_NS);
        g_assert_cmphex(qtest_readq(q, wb), ==, 0);
        g_assert_cmphex(qtest_readq(q, cc), ==, REPL_POLICY);
        /* idle again: both operations start as before */
        qtest_writeq(q, cc, REPL_POLICY | 4);
        g_assert_cmphex(qtest_readq(q, cc), ==, REPL_POLICY | SZ_TRANSITION);
        qtest_clock_step(q, WALK_NS);
        g_assert_cmphex(qtest_readq(q, cc), ==, REPL_POLICY | 4);
        qtest_writeq(q, wb, SRAM_SF_WBINV);
        g_assert_cmphex(qtest_readq(q, wb), ==, WBINV_ACTIVE);
        qtest_clock_step(q, WALK_NS);
        g_assert_cmphex(qtest_readq(q, wb), ==, 0);
    }
    qtest_quit(q);
}

/* a reset inside a window: idle, reset values, nothing completes later */
static void test_reset_in_window(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm");
    uint64_t cc = MSMC_CFG + CACHE_CTRL;
    uint64_t wb = MSMC_CFG + WBINV_CTRL;

    qtest_writel(q, MSMC_SRAM_TOP, 0x33334444);
    qtest_writeq(q, cc, 8);
    g_assert_cmphex(qtest_readq(q, cc), ==, SZ_TRANSITION);
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readq(q, cc), ==, 0);
    qtest_clock_step(q, 4 * WALK_NS);
    g_assert_cmphex(qtest_readq(q, cc), ==, 0);
    qtest_writel(q, MSMC_SRAM_TOP, 0x55556666);
    g_assert_cmphex(qtest_readl(q, MSMC_SRAM_TOP), ==, 0x55556666);
    g_assert_cmphex(qtest_readq(q, MSMC_CFG + SMIRSTAT), ==, 0);

    qtest_writeq(q, wb, EMIF_SF_WBINV | SRAM_SF_WBINV);
    g_assert_cmphex(qtest_readq(q, wb), ==, WBINV_ACTIVE);
    qtest_system_reset(q);
    g_assert_cmphex(qtest_readq(q, wb), ==, 0);
    /* idle: a resize starts at once */
    qtest_writeq(q, cc, 1);
    g_assert_cmphex(qtest_readq(q, cc), ==, SZ_TRANSITION);
    qtest_clock_step(q, WALK_NS);
    g_assert_cmphex(qtest_readq(q, cc), ==, 1);
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-msmc-busy/resize-window", test_resize_window);
    qtest_add_func("/j784s4-msmc-busy/resize-ignores", test_resize_ignores);
    qtest_add_func("/j784s4-msmc-busy/resize-carve", test_resize_carve);
    qtest_add_func("/j784s4-msmc-busy/wbinv-window", test_wbinv_window);
    qtest_add_func("/j784s4-msmc-busy/wbinv-ignores", test_wbinv_ignores);
    qtest_add_func("/j784s4-msmc-busy/reset-in-window",
                   test_reset_in_window);
    return g_test_run();
}
