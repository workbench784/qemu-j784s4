/*
 * Register reset tests: the FSS around the OSPIs, the OSPI controllers
 * and wrappers, the SDHCIs' registers beyond SDHCI 3.00, the ECC
 * aggregators of MMCSD0/1, OSPI0/1 and HyperBus, each against TI's
 * register workbook J784S4_Registers_Public_20250808 (expected values
 * generated).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"

typedef struct {
    uint64_t addr;
    uint32_t reset, rw, w1tc, w1ts, wo;
    int write_checked;
    const char *name;
} Area15Reg;

static const Area15Reg regs[] = {
#include "j784s4-fss-mmcsd-regs.h"
};

/* registers with a behaviour beyond their access (ti-k3-regstub.c) */
static bool special(const char *n)
{
    /*
     * FSS and FSAS IRQ_EOI (sheets 118, 119) clear themselves one cycle
     * after a write (ti-k3-fss)
     */
    return g_str_has_suffix(n, "GENREGS_IRQ_EOI") ||
           g_str_has_suffix(n, "IRQ_STATUS") ||
           g_str_has_suffix(n, "IRQ_STATUS_RAW") ||
           g_str_has_suffix(n, "IRQ_ENABLE_SET") ||
           g_str_has_suffix(n, "IRQ_ENABLE_CLR") ||
           g_str_has_suffix(n, "CQ_CONTROL") ||
           g_str_has_suffix(n, "CQ_TASK_CLEAR") ||
           /* the CQE takes a doorbell only while enabled; its engine
            * is tested in j784s4-mmc-behav-test */
           g_str_has_suffix(n, "CQ_TASK_DOOR_BELL") ||
           /* CTR_THRESHOLD/TIMEOUT_VAL take a write only with their
            * write enables (sheet 160 21Ch): mmc-indep cqe/coalescing-wen */
           g_str_has_suffix(n, "CQ_INTR_COALESCING") ||
           /* HOST_FULL_RESET/HOST_SDTRAN_RESET (bits 1:0) are "cleared
            * automatically at completion" (sheets 160/159): tested with
            * the force of UHS2_ERR_INTR_STS in j784s4-memif-close-test */
           g_str_has_suffix(n, "UHS2_SOFTWARE_RESET") ||
           g_str_has_suffix(n, "PHY_STAT_1_REG");
}

/*
 * Known deviations from TI's resets, each to be fixed or kept on purpose:
 * none now (DLL_OBSERVABLE_LOWER now 0 from reset, the DLLs
 * bypassed; ECC_AGGR_REV 66A0EA00h on the seven aggregators).
 */
static bool known_deviation(const char *n)
{
    return false;
}

/* every register of every block reads TI's reset value */
static void test_resets(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    int bad = 0;

    for (int i = 0; i < ARRAY_SIZE(regs); i++) {
        uint32_t v = qtest_readl(qts, regs[i].addr);
        uint32_t want = regs[i].reset;

        if (known_deviation(regs[i].name)) {
            g_test_message("known deviation 0x%" PRIx64 " %s: 0x%08x, TI 0x%08x",
                           regs[i].addr, regs[i].name, v, regs[i].reset);
            continue;
        }
        if (v != want) {
            g_test_message("0x%" PRIx64 " %s: read 0x%08x, TI's reset 0x%08x",
                           regs[i].addr, regs[i].name, v, regs[i].reset);
            bad++;
        }
    }
    g_assert_cmpint(bad, ==, 0);
    qtest_quit(qts);
}

/* the stubs store per field access: all-ones in, what the access allows out */
static void test_stub_access(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    int bad = 0;

    for (int i = 0; i < ARRAY_SIZE(regs); i++) {
        const Area15Reg *r = &regs[i];
        uint32_t ro = ~(r->rw | r->w1tc | r->w1ts | r->wo), want, v;

        if (!r->write_checked || special(r->name)) {
            continue;
        }
        qtest_writel(qts, r->addr, 0xffffffff);
        want = (r->reset & ro) | r->rw | r->w1ts;
        v = qtest_readl(qts, r->addr);
        if (v != want) {
            g_test_message("0x%" PRIx64 " %s: 0x%08x after all-ones, want 0x%08x",
                           r->addr, r->name, v, want);
            bad++;
        }
        qtest_writel(qts, r->addr, 0);
        want = (r->reset & ro) | r->w1ts;
        v = qtest_readl(qts, r->addr);
        if (v != want) {
            g_test_message("0x%" PRIx64 " %s: 0x%08x after zero, want 0x%08x",
                           r->addr, r->name, v, want);
            bad++;
        }
    }
    g_assert_cmpint(bad, ==, 0);
    /*
     * a 16-bit register by its own size (sheet 161): PRESET_VALUE1 follows
     * the SS's CTL_CFG_7, which the loop left at 0
     */
    qtest_writel(qts, 0x4f88028, 0x0004);
    g_assert_cmphex(qtest_readw(qts, 0x4f80062), ==, 0x0004); /* PRESET1 */
    g_assert_cmphex(qtest_readb(qts, 0x4f800bf), ==, 0);      /* INT_CODE */
    qtest_quit(qts);
}

/* TI's interrupt quartet (FSS genregs, sheet 118) and the CQHCI's clears */
static void test_special(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    const uint64_t fss = 0x47000000;

    qtest_writel(qts, fss + 0x14, 0x5);             /* STATUS_RAW W1TS */
    g_assert_cmphex(qtest_readl(qts, fss + 0x14), ==, 0x5);
    g_assert_cmphex(qtest_readl(qts, fss + 0x18), ==, 0);  /* not enabled */
    qtest_writel(qts, fss + 0x1c, 0x6);             /* ENABLE_SET */
    g_assert_cmphex(qtest_readl(qts, fss + 0x20), ==, 0x6);
    g_assert_cmphex(qtest_readl(qts, fss + 0x18), ==, 0x4);
    qtest_writel(qts, fss + 0x18, 0x4);             /* STATUS W1TC */
    g_assert_cmphex(qtest_readl(qts, fss + 0x14), ==, 0x1);
    qtest_writel(qts, fss + 0x20, 0x2);             /* ENABLE_CLR */
    g_assert_cmphex(qtest_readl(qts, fss + 0x1c), ==, 0x4);

    /* CQHCI: HALT reads back, CLEAR_ALL_TASKS and TASK_CLEAR complete */
    qtest_writel(qts, 0x4f8020c, 0x101);
    g_assert_cmphex(qtest_readl(qts, 0x4f8020c), ==, 0x1);
    qtest_writel(qts, 0x4f80238, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, 0x4f80238), ==, 0);
    /* Host Controller Version: TI's 1004h (vendor 10h, spec 4.10) */
    g_assert_cmphex(qtest_readw(qts, 0x4f800fe), ==, 0x1004);
    g_assert_cmphex(qtest_readw(qts, 0x4fb00fe), ==, 0x1004);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-fss-mmcsd-reset/resets", test_resets);
    qtest_add_func("/j784s4-fss-mmcsd-reset/stub-access", test_stub_access);
    qtest_add_func("/j784s4-fss-mmcsd-reset/special", test_special);
    return g_test_run();
}
