/*
 * QTests for rows of TRM 12.2.1
 * (TRM SPRUJ52E 12.2.1, MCU_CPSW0 / CPSW_2G) that were marked
 * implemented with no case:
 *   write-32bit    713 (12.2.1.2.6.18: write accesses must be 32-bit)
 * on both CPSW_2G instances of the j784s4-evm machine, MCU_CPSW0
 * (0x46000000) and main CPSW1 (0x0c200000).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Offsets: TI's register workbook J784S4_Registers_Public_20250808.xlsx,
 * sheets 69/70 (CPSW1 / MCU_CPSW0): P0_PORT_VLAN_REG 0x21014 and
 * P1_PORT_VLAN_REG 0x22014, PORT_VID 11:0, PORT_CFI 12, PORT_PRI 15:13,
 * reset 0.
 */

#include "qemu/osdep.h"
#include "libqtest.h"

#define MCU_CPSW0       0x46000000ULL
#define CPSW1           0x0c200000ULL
#define P0_PORT_VLAN    0x21014
#define P1_PORT_VLAN    0x22014

/*
 * One register: a 32-bit write takes effect, byte and halfword writes at
 * every lane leave it as it was (the subsystem takes 32-bit accesses
 * only).
 */
static void check_reg(QTestState *q, uint64_t a)
{
    g_assert_cmphex(qtest_readl(q, a), ==, 0);
    qtest_writel(q, a, 0x2123);
    g_assert_cmphex(qtest_readl(q, a), ==, 0x2123);

    for (int i = 0; i < 4; i++) {
        qtest_writeb(q, a + i, 0x55);
        g_assert_cmphex(qtest_readl(q, a), ==, 0x2123);
    }
    for (int i = 0; i < 4; i += 2) {
        qtest_writew(q, a + i, 0xbeef);
        g_assert_cmphex(qtest_readl(q, a), ==, 0x2123);
    }

    qtest_writel(q, a, 0xa005);
    g_assert_cmphex(qtest_readl(q, a), ==, 0xa005);
}

/* TRM 12.2.1.2.6.18 (row 713): write accesses must be 32-bit. */
static void test_write_32bit(void)
{
    QTestState *q = qtest_init("-machine j784s4-evm -m 4G -nodefaults");
    static const uint64_t base[] = { MCU_CPSW0, CPSW1 };

    for (int i = 0; i < ARRAY_SIZE(base); i++) {
        check_reg(q, base[i] + P0_PORT_VLAN);
        check_reg(q, base[i] + P1_PORT_VLAN);
    }
    qtest_quit(q);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-cpsw2g-rows/write-32bit", test_write_32bit);
    return g_test_run();
}
