/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * QTest: J784S4 NAVSS0 DMA VirtID blocks (hw/misc/ti-j784s4-navss-virtid.c).
 *
 * TI's register workbook J784S4_Registers_Public_20250808 sheets 166 and
 * 167: PID 0x0 66382100h read-only, WINDOW_j 0x10 + 4j (j 0-15) VIRTID
 * 11:0 R/W reset 0; the same registers in the base region (0x30A02000,
 * 0x30A03000) and in VIRT_ALIAS_0-15 (0x4B00000000 + 0x10000000 n +
 * base - 0x30000000).
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define PID         0x66382100
#define BLOCK(b)    (0x30a02000ULL + 0x1000ULL * (b))
#define ALIAS(n, b) (0x4b00000000ULL + 0x10000000ULL * (n) + \
                     BLOCK(b) - 0x30000000ULL)
#define WINDOW(j)   (0x10 + 4 * (j))

/* Base (n = -1) or VIRT_ALIAS_n of block b. */
static uint64_t at(int n, int b)
{
    return n < 0 ? BLOCK(b) : ALIAS(n, b);
}

/* Every workbook row of both sheets (34 each) reads TI's reset. */
static void test_resets(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    for (int b = 0; b < 2; b++) {
        for (int n = -1; n < 16; n++) {
            g_assert_cmphex(qtest_readl(qts, at(n, b)), ==, PID);
            for (int j = 0; j < 16; j++) {
                g_assert_cmphex(qtest_readl(qts, at(n, b) + WINDOW(j)), ==,
                                0);
            }
        }
    }
    qtest_quit(qts);
}

static void test_fields(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");

    /* PID read-only, through the base and an alias. */
    qtest_writel(qts, BLOCK(0), 0);
    qtest_writel(qts, ALIAS(7, 1), 0);
    g_assert_cmphex(qtest_readl(qts, BLOCK(0)), ==, PID);
    g_assert_cmphex(qtest_readl(qts, BLOCK(1)), ==, PID);

    /* VIRTID 11:0, 31:12 reserved. */
    for (int j = 0; j < 16; j++) {
        qtest_writel(qts, BLOCK(0) + WINDOW(j), 0xfffff000 | (0x100 + j));
        g_assert_cmphex(qtest_readl(qts, BLOCK(0) + WINDOW(j)), ==,
                        0x100 + j);
    }
    qtest_writel(qts, BLOCK(0) + WINDOW(3), 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, BLOCK(0) + WINDOW(3)), ==, 0xfff);

    /* The aliases are the same registers: base write seen in each alias. */
    for (int n = 0; n < 16; n++) {
        g_assert_cmphex(qtest_readl(qts, ALIAS(n, 0) + WINDOW(5)), ==, 0x105);
    }
    /* An alias write seen at the base and in the other aliases. */
    qtest_writel(qts, ALIAS(15, 0) + WINDOW(15), 0xabc);
    g_assert_cmphex(qtest_readl(qts, BLOCK(0) + WINDOW(15)), ==, 0xabc);
    g_assert_cmphex(qtest_readl(qts, ALIAS(0, 0) + WINDOW(15)), ==, 0xabc);

    /* The two blocks are separate. */
    for (int j = 0; j < 16; j++) {
        g_assert_cmphex(qtest_readl(qts, BLOCK(1) + WINDOW(j)), ==, 0);
    }
    qtest_writel(qts, ALIAS(2, 1) + WINDOW(0), 0x5a5);
    g_assert_cmphex(qtest_readl(qts, BLOCK(1) + WINDOW(0)), ==, 0x5a5);
    g_assert_cmphex(qtest_readl(qts, BLOCK(0) + WINDOW(0)), ==, 0x100);

    /* Reserved space past WINDOW_15 reads 0 and ignores writes. */
    qtest_writel(qts, BLOCK(0) + 0x50, 0x123);
    g_assert_cmphex(qtest_readl(qts, BLOCK(0) + 0x50), ==, 0);
    g_assert_cmphex(qtest_readl(qts, BLOCK(0) + 0xfc), ==, 0);

    /* Reset (mod_g_rst_n): every window 0 again. */
    qtest_system_reset(qts);
    for (int b = 0; b < 2; b++) {
        for (int j = 0; j < 16; j++) {
            g_assert_cmphex(qtest_readl(qts, BLOCK(b) + WINDOW(j)), ==, 0);
        }
    }
    qtest_quit(qts);
}

/*
 * 8- and 16-bit accesses: the addressed bytes of the 32-bit register; a
 * sub-word write leaves the other bytes (HW-VERIFY(bus) in the model: TI
 * is silent on sub-word access to this block).
 */
static void test_subword(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm");
    uint64_t w = BLOCK(0) + WINDOW(2);

    for (int b = 0; b < 2; b++) {
        g_assert_cmphex(qtest_readb(qts, BLOCK(b)), ==, 0x00);
        g_assert_cmphex(qtest_readb(qts, BLOCK(b) + 1), ==, 0x21);
        g_assert_cmphex(qtest_readb(qts, BLOCK(b) + 2), ==, 0x38);
        g_assert_cmphex(qtest_readb(qts, ALIAS(4, b) + 3), ==, 0x66);
        g_assert_cmphex(qtest_readw(qts, BLOCK(b)), ==, 0x2100);
        g_assert_cmphex(qtest_readw(qts, ALIAS(9, b) + 2), ==, 0x6638);
    }
    /* PID read-only at every width. */
    qtest_writeb(qts, BLOCK(0) + 1, 0xff);
    qtest_writew(qts, BLOCK(0) + 2, 0);
    g_assert_cmphex(qtest_readl(qts, BLOCK(0)), ==, PID);

    qtest_writel(qts, w, 0x123);
    g_assert_cmphex(qtest_readb(qts, w), ==, 0x23);
    g_assert_cmphex(qtest_readb(qts, w + 1), ==, 0x01);
    g_assert_cmphex(qtest_readb(qts, w + 2), ==, 0);
    g_assert_cmphex(qtest_readw(qts, w), ==, 0x123);
    g_assert_cmphex(qtest_readw(qts, w + 2), ==, 0);
    /* A byte write keeps the register's other byte. */
    qtest_writeb(qts, w, 0x45);
    g_assert_cmphex(qtest_readl(qts, w), ==, 0x145);
    qtest_writeb(qts, w + 1, 0xfa);         /* 15:12 reserved */
    g_assert_cmphex(qtest_readl(qts, w), ==, 0xa45);
    qtest_writew(qts, w + 2, 0xffff);       /* 31:16 reserved */
    g_assert_cmphex(qtest_readl(qts, w), ==, 0xa45);
    qtest_writew(qts, ALIAS(1, 0) + WINDOW(2), 0xf678);
    g_assert_cmphex(qtest_readl(qts, w), ==, 0x678);
    /* The neighbours are untouched. */
    g_assert_cmphex(qtest_readl(qts, BLOCK(0) + WINDOW(1)), ==, 0);
    g_assert_cmphex(qtest_readl(qts, BLOCK(0) + WINDOW(3)), ==, 0);
    /* Reserved space: 0 at every width, writes ignored. */
    qtest_writeb(qts, BLOCK(0) + 0x51, 0xff);
    g_assert_cmphex(qtest_readb(qts, BLOCK(0) + 0x51), ==, 0);
    g_assert_cmphex(qtest_readw(qts, BLOCK(0) + 0x52), ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4/navss-virtid/resets", test_resets);
    qtest_add_func("/j784s4/navss-virtid/fields", test_fields);
    qtest_add_func("/j784s4/navss-virtid/subword", test_subword);
    return g_test_run();
}
