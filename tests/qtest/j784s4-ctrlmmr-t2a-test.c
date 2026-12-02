/*
 * QTest: CTRL_MMR registers of the first half of sheet 76's offsets whose
 * function is another block's model (ctrlmmr-t2a): the timer selects
 * TIMERn_CTRL / TIMERIOn_CTRL and MCU_ likewise (capture pin, cascade, PWM
 * pin; behaviour in j784s4-dmtimer-func-test), the GPIO debounce periods
 * WKUP DBOUNCE_CFG1-6 (behaviour in /j784s4-gpio/debounce), and the
 * read-only eFuse copies MAIN_FEATURE_STAT0/1, FUSE_CRC_STAT, MAC_ID_COUNT,
 * DIE_ID0-3, DEVICE_FEATURE0-7, WKUP_FUSE_CRC_STAT (values in
 * /j784s4-efuse/defaults and /ctrlmmr).
 *
 * Every register of the generated table (j784s4-ctrlmmr-t2a-regs.h, from
 * TI's register workbook sheet 76): the sheet reset, the R/W bits and
 * nothing else writable, the Proxy1 copy at + 0x2000 (TRM 5.1.2.4) the same
 * register both ways, and the reset value back after a machine reset; a
 * read-only register keeps its value whatever is written, at either
 * address.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "j784s4-ctrlmmr-t2a-regs.h"

#define PROXY1  0x2000

static void test_resets(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    for (int i = 0; i < ARRAY_SIZE(t2a_regs); i++) {
        const struct T2aReg *r = &t2a_regs[i];
        uint32_t v = qtest_readl(q, r->addr);

        if (!r->ro) {
            g_assert_cmphex(v, ==, r->reset);
        }
        if (r->proxy) {
            g_assert_cmphex(qtest_readl(q, r->addr + PROXY1), ==, v);
        }
    }
    qtest_quit(q);
}

static void test_rw_masks(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    for (int i = 0; i < ARRAY_SIZE(t2a_regs); i++) {
        const struct T2aReg *r = &t2a_regs[i];

        if (r->ro) {
            continue;
        }
        qtest_writel(q, r->addr, 0xffffffff);
        g_assert_cmphex(qtest_readl(q, r->addr), ==, r->mask);
        qtest_writel(q, r->addr, 0);
        g_assert_cmphex(qtest_readl(q, r->addr), ==, 0);
        if (r->proxy) {
            /* Proxy1 writes the register itself */
            qtest_writel(q, r->addr + PROXY1, r->mask);
            g_assert_cmphex(qtest_readl(q, r->addr), ==, r->mask);
            g_assert_cmphex(qtest_readl(q, r->addr + PROXY1), ==, r->mask);
        }
    }
    /* a machine reset gives every register its sheet reset again */
    qtest_system_reset(q);
    for (int i = 0; i < ARRAY_SIZE(t2a_regs); i++) {
        const struct T2aReg *r = &t2a_regs[i];

        if (!r->ro) {
            g_assert_cmphex(qtest_readl(q, t2a_regs[i].addr), ==, r->reset);
        }
    }
    qtest_quit(q);
}

static void test_read_only(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm,ctrlmmr-lock=off");

    for (int i = 0; i < ARRAY_SIZE(t2a_regs); i++) {
        const struct T2aReg *r = &t2a_regs[i];
        uint32_t v;

        if (!r->ro) {
            continue;
        }
        v = qtest_readl(q, r->addr);
        qtest_writel(q, r->addr, ~v);
        g_assert_cmphex(qtest_readl(q, r->addr), ==, v);
        qtest_writel(q, r->addr, 0);
        g_assert_cmphex(qtest_readl(q, r->addr), ==, v);
        if (r->proxy) {
            qtest_writel(q, r->addr + PROXY1, ~v);
            g_assert_cmphex(qtest_readl(q, r->addr + PROXY1), ==, v);
            g_assert_cmphex(qtest_readl(q, r->addr), ==, v);
        }
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-ctrlmmr-t2a/resets", test_resets);
    qtest_add_func("/j784s4-ctrlmmr-t2a/rw-masks", test_rw_masks);
    qtest_add_func("/j784s4-ctrlmmr-t2a/read-only", test_read_only);
    return g_test_run();
}
