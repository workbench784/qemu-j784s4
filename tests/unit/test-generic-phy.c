/*
 * Unit tests for the generic IEEE 802.3 PHYs (hw/net/generic-phy-core.c)
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "hw/net/generic-phy.h"

static void mk(GenericPhyRegs *r, unsigned variant, uint32_t id,
               uint32_t speed, bool master)
{
    memset(r, 0, sizeof(*r));
    r->variant = variant;
    r->phy_id = id;
    r->speed = speed;
    r->master = master;
    g_assert_null(generic_phy_core_check(r));
    generic_phy_core_reset(r);
}

/* clause 45 through registers 13/14, function "data, no increment" */
static uint16_t mmd_rd(GenericPhyRegs *r, unsigned devad, unsigned reg)
{
    generic_phy_core_write(r, 13, devad);
    generic_phy_core_write(r, 14, reg);
    generic_phy_core_write(r, 13, 0x4000 | devad);
    return generic_phy_core_read(r, 14);
}

static void mmd_wr(GenericPhyRegs *r, unsigned devad, unsigned reg,
                   uint16_t val)
{
    generic_phy_core_write(r, 13, devad);
    generic_phy_core_write(r, 14, reg);
    generic_phy_core_write(r, 13, 0x4000 | devad);
    generic_phy_core_write(r, 14, val);
}

static void test_check(void)
{
    GenericPhyRegs r = { .variant = GENERIC_PHY_BASE_T1, .speed = 2500 };

    g_assert_nonnull(generic_phy_core_check(&r));
    r.speed = 0;
    g_assert_null(generic_phy_core_check(&r));
    g_assert_cmpuint(r.speed, ==, 1000);
    r = (GenericPhyRegs) { .variant = GENERIC_PHY_C45_MULTIGIG };
    g_assert_null(generic_phy_core_check(&r));
    g_assert_cmpuint(r.speed, ==, 2500);
    r = (GenericPhyRegs) { .variant = GENERIC_PHY_BASE_T, .half_duplex = 1 };
    g_assert_nonnull(generic_phy_core_check(&r));
    r = (GenericPhyRegs) { .variant = GENERIC_PHY_NONE, .speed = 100,
                           .half_duplex = 1 };
    g_assert_null(generic_phy_core_check(&r));
    r.variant = GENERIC_PHY_NVARIANTS;
    g_assert_nonnull(generic_phy_core_check(&r));
    g_assert_cmpint(generic_phy_variant_parse("base-t1"), ==,
                    GENERIC_PHY_BASE_T1);
    g_assert_cmpint(generic_phy_variant_parse("nonsense"), ==, -1);
}

static void test_base_t(void)
{
    GenericPhyRegs r;

    mk(&r, GENERIC_PHY_BASE_T, 0x12345678, 1000, false);
    g_assert_cmphex(generic_phy_core_read(&r, 0), ==, 0x1140);
    g_assert_cmphex(generic_phy_core_read(&r, 1), ==, 0x7949);
    g_assert_cmphex(generic_phy_core_read(&r, 2), ==, 0x1234);
    g_assert_cmphex(generic_phy_core_read(&r, 3), ==, 0x5678);
    g_assert_cmphex(generic_phy_core_read(&r, 4), ==, 0x01e1);
    g_assert_cmphex(generic_phy_core_read(&r, 5), ==, 0);
    g_assert_cmphex(generic_phy_core_read(&r, 9), ==, 0x0300);
    g_assert_cmphex(generic_phy_core_read(&r, 10), ==, 0);
    g_assert_cmphex(generic_phy_core_read(&r, 15), ==, 0x3000);
    generic_phy_core_set_link(&r, true);
    g_assert_true(generic_phy_core_link_is_up(&r));
    g_assert_cmphex(generic_phy_core_read(&r, 1), ==, 0x796d);
    g_assert_cmphex(generic_phy_core_read(&r, 5), ==, 0x45e1);
    g_assert_cmphex(generic_phy_core_read(&r, 10), ==, 0x3c00);
    /* vendor register and EEE */
    g_assert_cmphex(generic_phy_core_read(&r, 0x1f), ==, 0);
    g_assert_cmphex(mmd_rd(&r, 3, 20), ==, 0);
    /* power down drops the link, reset restores and self-clears */
    generic_phy_core_write(&r, 0, 0x1940);
    g_assert_false(generic_phy_core_link_is_up(&r));
    generic_phy_core_write(&r, 0, 0x8000);
    g_assert_cmphex(generic_phy_core_read(&r, 0), ==, 0x1140);
    g_assert_true(generic_phy_core_link_is_up(&r));
    /* 100 Mb/s: no gigabit abilities */
    mk(&r, GENERIC_PHY_BASE_T, 0, 100, false);
    g_assert_cmphex(generic_phy_core_read(&r, 1), ==, 0x7849);
    g_assert_cmphex(generic_phy_core_read(&r, 15), ==, 0);
}

static void test_base_t1(void)
{
    GenericPhyRegs r;

    mk(&r, GENERIC_PHY_BASE_T1, 0x0abcdef0, 1000, true);
    /* clause 22: forced 1000 full, ESTATUS 1000BASE-T full only */
    g_assert_cmphex(generic_phy_core_read(&r, 0), ==, 0x0140);
    g_assert_cmphex(generic_phy_core_read(&r, 1), ==, 0x0101);
    g_assert_cmphex(generic_phy_core_read(&r, 15), ==, 0x2000);
    g_assert_cmphex(generic_phy_core_read(&r, 4), ==, 0);
    /* MMD 1 */
    g_assert_cmphex(mmd_rd(&r, 1, 2), ==, 0x0abc);
    g_assert_cmphex(mmd_rd(&r, 1, 3), ==, 0xdef0);
    g_assert_cmphex(mmd_rd(&r, 1, 5), ==, 0x008a);
    g_assert_cmphex(mmd_rd(&r, 1, 7), ==, 0x003d);
    g_assert_cmphex(mmd_rd(&r, 1, 8), ==, 0x8000);
    g_assert_cmphex(mmd_rd(&r, 1, 11), ==, 0x0800);
    g_assert_cmphex(mmd_rd(&r, 1, 18), ==, 0x0003);
    g_assert_cmphex(mmd_rd(&r, 1, 2100), ==, 0x4001);
    g_assert_cmphex(mmd_rd(&r, 1, 1), ==, 0);
    g_assert_cmphex(mmd_rd(&r, 3, 2305), ==, 0);
    generic_phy_core_set_link(&r, true);
    g_assert_cmphex(generic_phy_core_read(&r, 1), ==, 0x0105);
    g_assert_cmphex(mmd_rd(&r, 1, 1), ==, 0x0004);
    g_assert_cmphex(mmd_rd(&r, 3, 2305), ==, 0x0004);
    /* the role is writable; low power drops the link */
    mmd_wr(&r, 1, 2100, 0x0001);
    g_assert_cmphex(mmd_rd(&r, 1, 2100), ==, 0x0001);
    mmd_wr(&r, 1, 0, 0x0840);
    g_assert_false(generic_phy_core_link_is_up(&r));
    mmd_wr(&r, 1, 0, 0x8000);
    g_assert_true(generic_phy_core_link_is_up(&r));
    g_assert_cmphex(mmd_rd(&r, 1, 2100), ==, 0x4001);
    /* BASE-T1 AN: off at reset, completes at once when enabled */
    g_assert_cmphex(mmd_rd(&r, 7, 513), ==, 0x000c);
    g_assert_cmphex(mmd_rd(&r, 7, 515), ==, 0x0090);
    generic_phy_core_c45_write(&r, 7, 512, 0x1200);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 7, 512), ==, 0x1000);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 7, 513), ==, 0x002d);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 7, 518), ==, 0x0080);
    /* unknown and vendor MMDs read 0 */
    g_assert_cmphex(mmd_rd(&r, 30, 0x8000), ==, 0);
    g_assert_cmphex(mmd_rd(&r, 1, 0x8000), ==, 0);
    /* 100BASE-T1 */
    mk(&r, GENERIC_PHY_BASE_T1, 0, 100, false);
    g_assert_cmphex(generic_phy_core_read(&r, 0), ==, 0x2100);
    g_assert_cmphex(generic_phy_core_read(&r, 1), ==, 0x4001);
    g_assert_cmphex(generic_phy_core_read(&r, 15), ==, 0);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 1, 18), ==, 0x0001);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 1, 2100), ==, 0);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 1, 2304), ==, 0);
}

static void test_mmd_increment(void)
{
    GenericPhyRegs r;

    mk(&r, GENERIC_PHY_BASE_T1, 0x11112222, 1000, false);
    generic_phy_core_write(&r, 13, 1);
    generic_phy_core_write(&r, 14, 2);
    generic_phy_core_write(&r, 13, 0x8001);     /* post-increment r/w */
    g_assert_cmphex(generic_phy_core_read(&r, 14), ==, 0x1111);
    g_assert_cmphex(generic_phy_core_read(&r, 14), ==, 0x2222);
    generic_phy_core_write(&r, 13, 1);
    g_assert_cmphex(generic_phy_core_read(&r, 14), ==, 4);
}

static void test_multigig(void)
{
    GenericPhyRegs r;

    mk(&r, GENERIC_PHY_C45_MULTIGIG, 0x01020304, 0, false);
    r.pcs_id = 0x05060708;
    g_assert_cmphex(generic_phy_core_c45_read(&r, 1, 2), ==, 0x0102);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 3, 2), ==, 0x0506);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 7, 3), ==, 0x0304);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 1, 5), ==, 0x008b);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 1, 0), ==, 0x2058);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 1, 4), ==, 0x2030);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 1, 7), ==, 0x0030);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 1, 11), ==, 0x40a0);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 1, 21), ==, 0x0001);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 7, 32), ==, 0x0080);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 7, 1), ==, 0x0008);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 7, 33), ==, 0);
    generic_phy_core_set_link(&r, true);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 7, 1), ==, 0x002d);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 7, 33), ==, 0x3020);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 3, 32), ==, 0x1001);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 1, 1), ==, 0x0004);
    /* the clause 22 view is a 1000BASE-T PHY */
    g_assert_cmphex(generic_phy_core_read(&r, 2), ==, 0x0102);
    g_assert_cmphex(generic_phy_core_read(&r, 1), ==, 0x796d);
    /* AN off: no completion; vendor register reads 0 */
    generic_phy_core_c45_write(&r, 7, 0, 0x0000);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 7, 33), ==, 0);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 31, 0xa400), ==, 0);
}

static void test_none(void)
{
    GenericPhyRegs r;

    mk(&r, GENERIC_PHY_NONE, 0, 0, false);
    g_assert_cmpuint(r.speed, ==, 1000);
    g_assert_cmphex(generic_phy_core_read(&r, 1), ==, 0xffff);
    g_assert_cmphex(generic_phy_core_c45_read(&r, 1, 2), ==, 0xffff);
    g_assert_false(generic_phy_core_link_is_up(&r));
    generic_phy_core_set_link(&r, true);
    generic_phy_core_write(&r, 0, 0x0800);      /* ignored: no PHY */
    g_assert_true(generic_phy_core_link_is_up(&r));
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/generic-phy/check", test_check);
    g_test_add_func("/generic-phy/base-t", test_base_t);
    g_test_add_func("/generic-phy/base-t1", test_base_t1);
    g_test_add_func("/generic-phy/mmd-increment", test_mmd_increment);
    g_test_add_func("/generic-phy/c45-multigig", test_multigig);
    g_test_add_func("/generic-phy/none", test_none);
    return g_test_run();
}
