/*
 * Unit tests for the VSC8514 PHY register file (hw/net/vsc8514-core.c),
 * driven in the order TI's Linux mscc driver uses (mscc_main.c 11.02.18).
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "hw/net/mii.h"
#include "hw/net/vsc8514.h"

static void phy_init(VSC8514Regs *r, unsigned port)
{
    memset(r, 0, sizeof(*r));
    r->port = port;
    vsc8514_core_reset(r);
}

static void test_ids(void)
{
    VSC8514Regs r;

    phy_init(&r, 1);
    g_assert_cmphex(vsc8514_core_read(&r, MII_PHYID1), ==, 0x0007);
    g_assert_cmphex(vsc8514_core_read(&r, MII_PHYID2), ==, 0x0670);
    g_assert_cmphex(vsc8514_core_read(&r, MII_BMSR) & MII_BMSR_LINK_ST,
                    ==, 0);
    /* vsc8584_get_base_addr(): ext1 23 bits 15:11 the package port */
    vsc8514_core_write(&r, 31, 0x0001);
    g_assert_cmphex(vsc8514_core_read(&r, 23), ==, 1 << 11);
    g_assert_cmphex(vsc8514_core_read(&r, 20) & 0x0200, ==, 0);
    /* Registers 0-15 stay standard on the extended pages. */
    g_assert_cmphex(vsc8514_core_read(&r, MII_PHYID2), ==, 0x0670);
}

static void test_pages(void)
{
    static const uint16_t pages[] = {
        0x0000, 0x0001, 0x0002, 0x0003, 0x0004, 0x0010, 0x2a30, 0x52b5,
    };
    VSC8514Regs r;

    phy_init(&r, 0);
    for (int i = 0; i < ARRAY_SIZE(pages); i++) {
        vsc8514_core_write(&r, 31, pages[i]);
        g_assert_cmphex(vsc8514_core_read(&r, 31), ==, pages[i]);
        vsc8514_core_write(&r, 21, 0x1100 + i);
    }
    for (int i = 0; i < ARRAY_SIZE(pages); i++) {
        vsc8514_core_write(&r, 31, pages[i]);
        g_assert_cmphex(vsc8514_core_read(&r, 21), ==, 0x1100 + i);
    }
    /* GPIO and test pages page the low registers too. */
    vsc8514_core_write(&r, 31, 0x2a30);
    vsc8514_core_write(&r, 8, 0x8000);
    g_assert_cmphex(vsc8514_core_read(&r, 8), ==, 0x8000);
    vsc8514_core_write(&r, 31, 0x0000);
    g_assert_cmphex(vsc8514_core_read(&r, MII_BMCR), ==, 0x1040);
    /* An unknown page reads 0. */
    vsc8514_core_write(&r, 31, 0x1234);
    g_assert_cmphex(vsc8514_core_read(&r, 21), ==, 0);
}

static void test_proc_cmd(void)
{
    VSC8514Regs r;

    phy_init(&r, 0);
    /* vsc8584_cmd(): NCOMPLETED | QSGMII MAC config, polled clear */
    vsc8514_core_write(&r, 31, 0x0010);
    vsc8514_core_write(&r, 18, 0x8000 | 0x80e0);
    g_assert_cmphex(vsc8514_core_read(&r, 18) & 0xc000, ==, 0);
    g_assert_cmphex(vsc8514_core_read(&r, 18), ==, 0x00e0);
    vsc8514_core_write(&r, 19, 0x4000);     /* MAC_CFG_QSGMII */
    g_assert_cmphex(vsc8514_core_read(&r, 19), ==, 0x4000);
}

/* vsc85xx_csr_write()/read() of a word, then an MCB trigger. */
static void csr_write(VSC8514Regs *r, unsigned target, unsigned addr,
                      uint32_t v)
{
    vsc8514_core_write(r, 31, 0x0004);
    vsc8514_core_write(r, 20, target >> 2);
    vsc8514_core_write(r, 17, v & 0xffff);
    vsc8514_core_write(r, 18, v >> 16);
    vsc8514_core_write(r, 19, 0x8000 | ((target & 3) << 12) | addr);
    g_assert_cmphex(vsc8514_core_read(r, 19) & 0x8000, ==, 0x8000);
    vsc8514_core_write(r, 31, 0);
}

static uint32_t csr_read(VSC8514Regs *r, unsigned target, unsigned addr)
{
    uint32_t v;

    vsc8514_core_write(r, 31, 0x0004);
    vsc8514_core_write(r, 20, target >> 2);
    vsc8514_core_write(r, 19, 0xc000 | ((target & 3) << 12) | addr);
    g_assert_cmphex(vsc8514_core_read(r, 19) & 0x8000, ==, 0x8000);
    v = vsc8514_core_read(r, 17) | (vsc8514_core_read(r, 18) << 16);
    vsc8514_core_write(r, 31, 0);
    return v;
}

static void test_csr_mcb(void)
{
    VSC8514Regs r;

    phy_init(&r, 0);
    g_assert_cmphex(csr_read(&r, 0x07, 0x11), ==, 0);
    csr_write(&r, 0x07, 0x12, 0x00123456);
    csr_write(&r, 0x2c, 0x12, 0xdeadbeef);
    g_assert_cmphex(csr_read(&r, 0x07, 0x12), ==, 0x00123456);
    g_assert_cmphex(csr_read(&r, 0x2c, 0x12), ==, 0xdeadbeef);
    g_assert_cmphex(vsc8514_core_csr(&r, 0x2c, 0x12), ==, 0xdeadbeef);
    /* vsc8584_mcb_rd_trig()/wr_trig(): bits 30/31 read clear at once */
    csr_write(&r, 0x07, 0x11, 0x40000001);
    g_assert_cmphex(csr_read(&r, 0x07, 0x11), ==, 0x00000001);
    csr_write(&r, 0x07, 0x11, 0x80000001);
    g_assert_cmphex(csr_read(&r, 0x07, 0x11) & 0xc0000000, ==, 0);
    /* The S6G MCB (__phy_write_mcb_s6g()) uses the same target. */
    csr_write(&r, 0x07, 0x3f, 0x80000002);
    g_assert_cmphex(csr_read(&r, 0x07, 0x3f), ==, 0x00000002);
}

/*
 * vsc85xx_sd6g_config_v2() (TI's mscc_serdes.c): after each MCB update it
 * reads MCB target 0x07 IB_STATUS0 (0x2f) until bit 8 sets and PLL_STATUS
 * (0x31) until bit 12 clears, 500 ms each, else -ETIMEDOUT: before this
 * was modelled, the first PHY's ifup failed "Connection timed out".
 */
static void test_s6g_cal(void)
{
    VSC8514Regs r;

    phy_init(&r, 0);
    g_assert_cmphex(csr_read(&r, 0x07, 0x2f) & 0x100, ==, 0x100);
    g_assert_cmphex(csr_read(&r, 0x07, 0x31) & 0x1000, ==, 0);
    /* stored words keep their other bits; only the status bits are forced */
    csr_write(&r, 0x07, 0x2f, 0x00000005);
    g_assert_cmphex(csr_read(&r, 0x07, 0x2f), ==, 0x00000105);
    csr_write(&r, 0x07, 0x31, 0x00001003);
    g_assert_cmphex(csr_read(&r, 0x07, 0x31), ==, 0x00000003);
    /* another target at the same address is a plain word */
    g_assert_cmphex(csr_read(&r, 0x2c, 0x2f), ==, 0);
}

/* phy_read_mmd()/phy_write_mmd() over registers 13/14 (EEE 3.20, 7.60). */
static void test_mmd(void)
{
    VSC8514Regs r;

    phy_init(&r, 1);
    /* genphy_c45 EEE ability read: 3.20 reads 0 until written */
    vsc8514_core_write(&r, 13, 0x0003);
    vsc8514_core_write(&r, 14, 0x0014);
    g_assert_cmphex(vsc8514_core_read(&r, 14), ==, 0x0014);
    vsc8514_core_write(&r, 13, 0x4003);
    g_assert_cmphex(vsc8514_core_read(&r, 13), ==, 0x4003);
    g_assert_cmphex(vsc8514_core_read(&r, 14), ==, 0);
    /* write 7.60, read it back; 3.20 is a different word */
    vsc8514_core_write(&r, 13, 0x0007);
    vsc8514_core_write(&r, 14, 60);
    vsc8514_core_write(&r, 13, 0x4007);
    vsc8514_core_write(&r, 14, 0x0006);
    g_assert_cmphex(vsc8514_core_read(&r, 14), ==, 0x0006);
    vsc8514_core_write(&r, 13, 0x0003);
    vsc8514_core_write(&r, 14, 0x0014);
    vsc8514_core_write(&r, 13, 0x4003);
    g_assert_cmphex(vsc8514_core_read(&r, 14), ==, 0);
    /* function 2: post-increment on read; function 3: on write only */
    vsc8514_core_write(&r, 13, 0x0007);
    vsc8514_core_write(&r, 14, 59);
    vsc8514_core_write(&r, 13, 0x8007);
    g_assert_cmphex(vsc8514_core_read(&r, 14), ==, 0);
    g_assert_cmphex(vsc8514_core_read(&r, 14), ==, 0x0006);
    vsc8514_core_write(&r, 13, 0x0007);
    vsc8514_core_write(&r, 14, 61);
    vsc8514_core_write(&r, 13, 0xc007);
    vsc8514_core_write(&r, 14, 0x1111);
    vsc8514_core_write(&r, 14, 0x2222);
    vsc8514_core_write(&r, 13, 0x0007);
    g_assert_cmphex(vsc8514_core_read(&r, 14), ==, 63);
    vsc8514_core_write(&r, 14, 62);
    vsc8514_core_write(&r, 13, 0x4007);
    g_assert_cmphex(vsc8514_core_read(&r, 14), ==, 0x2222);
    /* reset clears the store */
    vsc8514_core_reset(&r);
    vsc8514_core_write(&r, 13, 0x0007);
    vsc8514_core_write(&r, 14, 60);
    vsc8514_core_write(&r, 13, 0x4007);
    g_assert_cmphex(vsc8514_core_read(&r, 14), ==, 0);
}

static void test_link(void)
{
    VSC8514Regs r;
    uint16_t bmsr;

    phy_init(&r, 2);
    vsc8514_core_set_link(&r, true);
    g_assert_true(vsc8514_core_link_is_up(&r));
    bmsr = vsc8514_core_read(&r, MII_BMSR);
    g_assert_cmphex(bmsr & (MII_BMSR_LINK_ST | MII_BMSR_AN_COMP), ==,
                    MII_BMSR_LINK_ST | MII_BMSR_AN_COMP);
    g_assert_cmphex(vsc8514_core_read(&r, MII_ANLPAR), ==, 0x45e1);
    g_assert_cmphex(vsc8514_core_read(&r, MII_STAT1000), ==, 0x3c00);

    /* genphy_soft_reset(): BMCR reset self-clears */
    vsc8514_core_write(&r, MII_BMCR, MII_BMCR_RESET | 0x1040);
    g_assert_cmphex(vsc8514_core_read(&r, MII_BMCR), ==, 0x1040);

    vsc8514_core_write(&r, MII_BMCR, 0x1040 | MII_BMCR_PDOWN);
    g_assert_false(vsc8514_core_link_is_up(&r));
    vsc8514_core_write(&r, MII_BMCR, 0x1040);
    vsc8514_core_set_link(&r, false);
    bmsr = vsc8514_core_read(&r, MII_BMSR);
    g_assert_cmphex(bmsr & (MII_BMSR_LINK_ST | MII_BMSR_AN_COMP), ==, 0);
    g_assert_cmphex(vsc8514_core_read(&r, MII_ANLPAR), ==, 0);
}

/* Reset values of Microchip VMDS-10446 rev 4.0 Tables 13-69. */
static void test_defaults(void)
{
    VSC8514Regs r;

    phy_init(&r, 0);
    g_assert_cmphex(vsc8514_core_read(&r, MII_BMCR), ==, 0x1040);
    g_assert_cmphex(vsc8514_core_read(&r, MII_BMSR), ==, 0x79c9);
    g_assert_cmphex(vsc8514_core_read(&r, MII_ANAR), ==, 0x01e1);
    g_assert_cmphex(vsc8514_core_read(&r, MII_CTRL1000), ==, 0x0700);
    g_assert_cmphex(vsc8514_core_read(&r, 15), ==, 0x3000);
    g_assert_cmphex(vsc8514_core_read(&r, 18), ==, 0x0088);
    g_assert_cmphex(vsc8514_core_read(&r, 29), ==, 0x8021);
    vsc8514_core_write(&r, 31, 0x0002);
    g_assert_cmphex(vsc8514_core_read(&r, 16), ==, 0x02be);
    vsc8514_core_write(&r, 31, 0x0010);
    g_assert_cmphex(vsc8514_core_read(&r, 19), ==, 0x000f);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/vsc8514/ids", test_ids);
    g_test_add_func("/vsc8514/defaults", test_defaults);
    g_test_add_func("/vsc8514/pages", test_pages);
    g_test_add_func("/vsc8514/proc-cmd", test_proc_cmd);
    g_test_add_func("/vsc8514/csr-mcb", test_csr_mcb);
    g_test_add_func("/vsc8514/s6g-cal", test_s6g_cal);
    g_test_add_func("/vsc8514/mmd", test_mmd);
    g_test_add_func("/vsc8514/link", test_link);
    return g_test_run();
}
