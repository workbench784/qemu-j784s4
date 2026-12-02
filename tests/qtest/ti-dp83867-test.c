/*
 * QTest: TI DP83867 PHY (MCU CPSW2G, MDIO address 0) on the J784S4 EVM,
 * through the MCU CPSW MDIO user access channel (TI's davinci_mdio.c
 * sequence). Implementer's tests; data sheet TI SNLS484J.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define MCU_CPSW            0x46000000ULL
#define MDIO_CONTROL        0xf04
#define MDIO_USER_ACCESS0   0xf80
#define UA_GO               (1u << 31)
#define UA_WRITE            (1u << 30)
#define UA_ACK              (1u << 29)
#define MDIO_ENABLE         (1u << 30)

static uint32_t xfer(QTestState *qts, bool write, unsigned reg, uint16_t d)
{
    qtest_writel(qts, MCU_CPSW + MDIO_USER_ACCESS0, UA_GO |
                 (write ? UA_WRITE : 0) | (reg << 21) | d);
    return qtest_readl(qts, MCU_CPSW + MDIO_USER_ACCESS0);
}

static uint16_t phy_rd(QTestState *qts, unsigned reg)
{
    uint32_t v = xfer(qts, false, reg, 0);

    g_assert_cmphex(v & (UA_GO | UA_ACK), ==, UA_ACK);
    return v & 0xffff;
}

static void phy_wr(QTestState *qts, unsigned reg, uint16_t v)
{
    xfer(qts, true, reg, v);
}

static void set_link(QTestState *qts, bool up)
{
    QDict *r = qtest_qmp(qts, "{'execute': 'set_link', 'arguments': "
                         "{'name': 'mcunet', 'up': %i}}", up);

    g_assert(qdict_haskey(r, "return"));
    qobject_unref(r);
}

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-machine j784s4-evm "
                                 "-nic user,id=mcunet -nic user,id=mainnet");

    qtest_writel(qts, MCU_CPSW + MDIO_CONTROL, MDIO_ENABLE | 0xc7);
    return qts;
}

/*
 * SNLS484J 8.17 ISR: link change and autonegotiation complete latch and
 * clear on read; IEEE 802.3 22.2.4.2.13: BMSR link status latches low.
 */
static void test_isr_latched_link(void)
{
    QTestState *qts = start();

    g_assert_cmphex(phy_rd(qts, 0x02), ==, 0x2000);
    g_assert_cmphex(phy_rd(qts, 0x03), ==, 0xa231);
    (void)phy_rd(qts, 0x13);                    /* clear */
    g_assert_cmphex(phy_rd(qts, 0x01) & 0x24, ==, 0x24);   /* link, AN */
    set_link(qts, false);
    set_link(qts, true);
    g_assert_cmphex(phy_rd(qts, 0x13), ==, 0x0c00);
    g_assert_cmphex(phy_rd(qts, 0x13), ==, 0);
    g_assert_cmphex(phy_rd(qts, 0x01) & 0x04, ==, 0);      /* latched low */
    g_assert_cmphex(phy_rd(qts, 0x01) & 0x04, ==, 0x04);
    /* forced 100 full: speed change, AN no longer complete */
    phy_wr(qts, 0x00, 0x2100);
    g_assert_cmphex(phy_rd(qts, 0x13) & 0x4000, ==, 0x4000);
    g_assert_cmphex(phy_rd(qts, 0x11) & 0xe400, ==, 0x6400);
    phy_wr(qts, 0x00, 0x0100);                  /* 10 full */
    g_assert_cmphex(phy_rd(qts, 0x13) & 0x4000, ==, 0x4000);
    phy_wr(qts, 0x00, 0x0000);                  /* 10 half */
    g_assert_cmphex(phy_rd(qts, 0x13) & 0x6000, ==, 0x2000);
    phy_wr(qts, 0x12, 0x0c00);                  /* MICR stored */
    g_assert_cmphex(phy_rd(qts, 0x12), ==, 0x0c00);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/ti-dp83867/isr-latched-link", test_isr_latched_link);
    return g_test_run();
}
