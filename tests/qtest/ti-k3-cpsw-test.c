/*
 * QTests for the TI K3 CPSW NUSS (ti-k3-cpsw) and its DP83867 PHY on the
 * j784s4-evm machine
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Main CPSW1 (CPSW2G) at 0x0c200000, the second -nic. The resets are the
 * register spreadsheet's (J784S4_Registers_Public_20250808.xlsx, sheet
 * 69); the MDIO sequence is TI's davinci_mdio.c (11.02.18): GO | REGADR |
 * PHYADR, then GO clear and ACK with the data. MCU_CPSW0 (0x46000000) is
 * checked too once the SoC has the MCU UDMAP (its IDVER reads non-zero).
 * CPSW9G (main_cpsw0, 0x0c000000): 8 ports, the IDVERs and ALE STATUS of
 * sheet 70, VSC8514 PHYs at MDIO 0x11, 0x12, 0x10, 0x13 on ports 5-8
 * (the EVM's quad-port board), the third to tenth -nic. The switch test
 * drives CPSW9G's ALE the way TI's Linux does in switch mode (cpsw_ale.c,
 * am65-cpsw-nuss.c, 11.02.18); the SGMII block offsets and IDVER are
 * sheet 71's.
 */

#include "qemu/osdep.h"
#include "qemu/bswap.h"
#include <poll.h>
#include "libqtest.h"
#include "qobject/qdict.h"

#define MCU_CPSW            0x46000000ULL
#define MAIN_CPSW1          0x0c200000ULL
#define CPSW9G              0x0c000000ULL

#define SS_IDVER            0x00000
#define MDIO                0x00f00
#define MDIO_VERSION        (MDIO + 0x00)
#define MDIO_CONTROL        (MDIO + 0x04)
#define MDIO_ALIVE          (MDIO + 0x08)
#define MDIO_LINK           (MDIO + 0x0c)
#define MDIO_CLAUS45        (MDIO + 0x3c)
#define MDIO_USER_ADDR0     (MDIO + 0x40)
#define MDIO_POLL_EN        (MDIO + 0x38)
#define MDIO_USER_ACCESS0   (MDIO + 0x80)
#define NU_ID_VER           0x20000
#define NU_STAT_PORT_EN     0x20014
#define P0_RX_MAXLEN        0x21024
#define P1_MAX_BLKS         0x22008
#define P1_TX_PRI_MAP       0x22018
#define P1_RX_MAXLEN        0x22024
#define P1_MAC_CONTROL      0x22330
#define P1_MAC_STATUS       0x22334
#define P1_MAC_SOFT_RESET   0x22338
#define STATS0              0x3a000
#define STATS1              0x3a200
#define CPTS                0x3d000
#define CPTS_IDVER          (CPTS + 0x00)
#define CPTS_CONTROL        (CPTS + 0x04)
#define CPTS_TS_PUSH        (CPTS + 0x0c)
#define CPTS_INTSTAT_RAW    (CPTS + 0x20)
#define CPTS_EVENT_POP      (CPTS + 0x30)
#define CPTS_EVENT_0        (CPTS + 0x34)
#define CPTS_EVENT_1        (CPTS + 0x38)
#define CPTS_EVENT_3        (CPTS + 0x40)
#define CPTS_TS_ADD_VAL     (CPTS + 0x4c)
#define ALE_MOD_VER         0x3e000
#define ALE_STATUS          0x3e004
#define ALE_MSK_MUX0        0x3e0c0

#define UA_GO               (1u << 31)
#define UA_WRITE            (1u << 30)
#define UA_ACK              (1u << 29)
#define MDIO_ENABLE         (1u << 30)
#define MDIO_IDLE           (1u << 31)

#define NICS                "-nic user,id=mcunet -nic user,id=mainnet"

static uint32_t rd(QTestState *qts, uint64_t base, uint32_t off)
{
    return qtest_readl(qts, base + off);
}

static void wr(QTestState *qts, uint64_t base, uint32_t off, uint32_t v)
{
    qtest_writel(qts, base + off, v);
}

static QTestState *start(const char *extra)
{
    return qtest_initf("-machine j784s4-evm %s", extra);
}

static bool have_mcu_cpsw(QTestState *qts)
{
    return rd(qts, MCU_CPSW, SS_IDVER) != 0;
}

/* One clause-22 transaction on user access channel 0. */
static uint32_t mdio_xfer(QTestState *qts, uint64_t base, bool write,
                          unsigned phy, unsigned reg, uint16_t data)
{
    wr(qts, base, MDIO_USER_ACCESS0, UA_GO | (write ? UA_WRITE : 0) |
       (reg << 21) | (phy << 16) | data);
    return rd(qts, base, MDIO_USER_ACCESS0);
}

static uint16_t phy_read(QTestState *qts, uint64_t base, unsigned reg)
{
    uint32_t v = mdio_xfer(qts, base, false, 0, reg, 0);

    g_assert_cmphex(v & (UA_GO | UA_ACK), ==, UA_ACK);
    return v & 0xffff;
}

static void phy_write(QTestState *qts, uint64_t base, unsigned reg,
                      uint16_t val)
{
    uint32_t v = mdio_xfer(qts, base, true, 0, reg, val);

    g_assert_cmphex(v & (UA_GO | UA_ACK), ==, UA_ACK);
}

static void check_resets(QTestState *qts, uint64_t base)
{
    g_assert_cmphex(rd(qts, base, SS_IDVER), ==, 0x6ba02102);
    g_assert_cmphex(rd(qts, base, NU_ID_VER), ==, 0x6ba82102);
    g_assert_cmphex(rd(qts, base, ALE_MOD_VER), ==, 0x00293904);
    g_assert_cmphex(rd(qts, base, ALE_STATUS), ==, 0x00000140);
    g_assert_cmphex(rd(qts, base, ALE_MSK_MUX0), ==, 3);
    g_assert_cmphex(rd(qts, base, CPTS_IDVER), ==, 0x4e8a010b);
    g_assert_cmphex(rd(qts, base, CPTS_CONTROL), ==, 4);
    g_assert_cmphex(rd(qts, base, MDIO_VERSION), ==, 0x00070907);
    g_assert_cmphex(rd(qts, base, MDIO_CONTROL), ==, 0x810000ff);
    g_assert_cmphex(rd(qts, base, MDIO_POLL_EN), ==, 0xffffffff);
    g_assert_cmphex(rd(qts, base, P0_RX_MAXLEN), ==, 0x5ee);
    g_assert_cmphex(rd(qts, base, P1_MAX_BLKS), ==, 0x1004);
    g_assert_cmphex(rd(qts, base, P1_TX_PRI_MAP), ==, 0x76543210);
    g_assert_cmphex(rd(qts, base, P1_RX_MAXLEN), ==, 0x5ee);
    g_assert_cmphex(rd(qts, base, P1_MAC_STATUS), ==, 0xf0000000);
    /* read-only IDs */
    wr(qts, base, SS_IDVER, 0);
    g_assert_cmphex(rd(qts, base, SS_IDVER), ==, 0x6ba02102);
}

static void set_link(QTestState *qts, const char *name, bool up);

/* port n's register block */
#define PN_RX_MAXLEN(n)     (0x22024 + 0x1000 * ((n) - 1))

/* clause 45 register through registers 13/14 of the PHY at addr */
static uint16_t mmd_read(QTestState *qts, uint64_t b, unsigned addr,
                         unsigned devad, unsigned reg)
{
    mdio_xfer(qts, b, true, addr, 13, devad);
    mdio_xfer(qts, b, true, addr, 14, reg);
    mdio_xfer(qts, b, true, addr, 13, 0x4000 | devad);
    return mdio_xfer(qts, b, false, addr, 14, 0) & 0xffff;
}

/*
 * Board PHYs by machine properties: port 1 c45-multigig at 1, port 2
 * base-t at 2 (100 Mb/s), port 3 none (fixed link), port 5 base-t1 at its
 * default 0x11 as master; ports 6-8 keep their VSC8514s.
 */
static void test_cpsw9g_generic(void)
{
    g_autoptr(GString) a = g_string_new(NICS);
    QTestState *qts;
    uint64_t b = CPSW9G;

    for (int n = 1; n <= 8; n++) {
        g_string_append_printf(a, " -nic user,id=c9p%d", n);
    }
    g_string_append(a, " -machine cpsw9g-port1-phy=c45-multigig,"
                    "cpsw9g-port1-phy-addr=1,cpsw9g-port1-phy-id=0x01020304,"
                    "cpsw9g-port1-phy-pma-id=0x0a0b0c0d,"
                    "cpsw9g-port2-phy=base-t,cpsw9g-port2-phy-addr=2,"
                    "cpsw9g-port2-phy-id=0x11223344,cpsw9g-port2-speed=100,"
                    "cpsw9g-port3-phy=none,cpsw9g-port3-speed=100,"
                    "cpsw9g-port3-duplex=half,"
                    "cpsw9g-port5-phy=base-t1,cpsw9g-port5-phy-id=0x0abcdef1,"
                    "cpsw9g-port5-master=on");
    qts = start(a->str);
    wr(qts, b, MDIO_CONTROL, MDIO_ENABLE | 0xc7);
    g_assert_cmphex(rd(qts, b, MDIO_ALIVE), ==, 0x000f0006);
    g_assert_cmphex(rd(qts, b, MDIO_LINK), ==, 0x000f0006);
    g_assert_cmphex(mdio_xfer(qts, b, false, 3, 2, 0) & UA_ACK, ==, 0);
    /* port 1: clause 45 2.5GBASE-T, the PMA's own ID */
    g_assert_cmphex(mdio_xfer(qts, b, false, 1, 2, 0) & 0xffff, ==, 0x0102);
    g_assert_cmphex(mmd_read(qts, b, 1, 1, 2), ==, 0x0a0b);
    g_assert_cmphex(mmd_read(qts, b, 1, 3, 3), ==, 0x0304);
    g_assert_cmphex(mmd_read(qts, b, 1, 1, 7), ==, 0x0030);
    g_assert_cmphex(mmd_read(qts, b, 1, 7, 33), ==, 0x3020);
    /* port 2: 1000BASE-T limited to 100 */
    g_assert_cmphex(mdio_xfer(qts, b, false, 2, 3, 0) & 0xffff, ==, 0x3344);
    g_assert_cmphex(mdio_xfer(qts, b, false, 2, 1, 0) & 0xffff, ==, 0x786d);
    /* port 5: BASE-T1 at 0x11, master, link follows its NIC */
    g_assert_cmphex(mdio_xfer(qts, b, false, 0x11, 2, 0) & 0xffff, ==,
                    0x0abc);
    g_assert_cmphex(mdio_xfer(qts, b, false, 0x11, 1, 0) & 0xffff, ==,
                    0x0105);
    g_assert_cmphex(mmd_read(qts, b, 0x11, 1, 7), ==, 0x003d);
    g_assert_cmphex(mmd_read(qts, b, 0x11, 1, 2100), ==, 0x4001);
    set_link(qts, "c9p5", false);
    g_assert_cmphex(rd(qts, b, MDIO_LINK), ==, 0x000d0006);
    g_assert_cmphex(mmd_read(qts, b, 0x11, 3, 2305), ==, 0);
    set_link(qts, "c9p5", true);
    g_assert_cmphex(mmd_read(qts, b, 0x11, 3, 2305), ==, 0x0004);
    /* ports 6-8 unchanged: VSC8514 (0x0007067x) */
    g_assert_cmphex(mdio_xfer(qts, b, false, 0x12, 3, 0) & 0xfff0, ==,
                    0x0670);
    qtest_quit(qts);
}

/* One clause-45 transaction (MDIO_CLAUS45 set for @phy) on channel 0. */
static uint32_t mdio_c45(QTestState *qts, uint64_t base, bool write,
                         unsigned phy, unsigned devad, unsigned reg,
                         uint16_t data)
{
    wr(qts, base, MDIO_CLAUS45, rd(qts, base, MDIO_CLAUS45) | 1u << phy);
    wr(qts, base, MDIO_USER_ADDR0, reg);
    return mdio_xfer(qts, base, write, phy, devad, data);
}

/*
 * The T1 PHY variants on CPSW9G: port 2 rtl9010 at 9 (slave),
 * port 1 rtl9010 at 12 as master at 100 Mb/s, port 3 c45-multig-t1 at 25
 * reached by clause 45 frames only; clause 45 to a DP83867/VSC8514 gets no ACK.
 */
static void test_cpsw9g_t1_phys(void)
{
    g_autoptr(GString) a = g_string_new(NICS);
    QTestState *qts;
    uint64_t b = CPSW9G;
    uint32_t v;

    for (int n = 1; n <= 8; n++) {
        g_string_append_printf(a, " -nic user,id=c9p%d", n);
    }
    g_string_append(a, " -machine cpsw9g-port2-phy=rtl9010,"
                    "cpsw9g-port2-phy-addr=9,cpsw9g-port2-phy-id=0x001ccb30,"
                    "cpsw9g-port1-phy=rtl9010,cpsw9g-port1-phy-addr=12,"
                    "cpsw9g-port1-master=on,cpsw9g-port1-speed=100,"
                    "cpsw9g-port3-phy=c45-multig-t1,cpsw9g-port3-phy-addr=25,"
                    "cpsw9g-port3-phy-id=0x002b0b80,"
                    "cpsw9g-port3-phy-pcs-id=0x002b0b81");
    qts = start(a->str);
    wr(qts, b, MDIO_CONTROL, MDIO_ENABLE | 0xc7);
    g_assert_cmphex(rd(qts, b, MDIO_LINK), ==, 0x020f1200);
    /* RTL9010 at 9: ID, BMCR 0x0140, link, slave, page store */
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 2, 0) & 0xffff, ==, 0x001c);
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 3, 0) & 0xffff, ==, 0xcb30);
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 0, 0) & 0xffff, ==, 0x0140);
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 1, 0) & 0xffff, ==, 0x0105);
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 9, 0) & 0xffff, ==, 0);
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 10, 0) & 0xffff, ==, 0x3000);
    mdio_xfer(qts, b, true, 9, 31, 0xa42);
    mdio_xfer(qts, b, true, 9, 0x14, 0x0010);
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 0x14, 0) & 0xffff, ==, 0x10);
    mdio_xfer(qts, b, true, 9, 31, 0);
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 0x14, 0) & 0xffff, ==, 0);
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 31, 0) & 0xffff, ==, 0);
    /* master by register 9 bit 11, effective at the soft reset */
    mdio_xfer(qts, b, true, 9, 9, 0x0800);
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 10, 0) & 0xffff, ==, 0x3000);
    mdio_xfer(qts, b, true, 9, 0, 0x8000);
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 0, 0) & 0xffff, ==, 0x0140);
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 9, 0) & 0xffff, ==, 0x0800);
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 10, 0) & 0xffff, ==, 0x7000);
    g_assert_cmphex(mmd_read(qts, b, 9, 1, 2100), ==, 0x4001);
    /* INSR latches the link change and clears on read */
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 0x1d, 0) & 0xffff, ==, 0);
    set_link(qts, "c9p2", false);
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 1, 0) & 0xffff, ==, 0x0101);
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 10, 0) & 0xffff, ==, 0);
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 0x1d, 0) & 0xffff, ==, 0x10);
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 0x1d, 0) & 0xffff, ==, 0);
    set_link(qts, "c9p2", true);
    /* RTL9010 at 12: master from the property, 100BASE-T1 */
    g_assert_cmphex(mdio_xfer(qts, b, false, 12, 0, 0) & 0xffff, ==, 0x2100);
    g_assert_cmphex(mdio_xfer(qts, b, false, 12, 9, 0) & 0xffff, ==, 0x0800);
    g_assert_cmphex(mdio_xfer(qts, b, false, 12, 10, 0) & 0xffff, ==, 0x7000);
    /* the same RTL9010 over clause 45 frames: MMD 1 type BASE-T1 */
    v = mdio_c45(qts, b, false, 12, 1, 7, 0);
    g_assert_cmphex(v & (UA_GO | UA_ACK | 0xffff), ==, UA_ACK | 0x003d);
    wr(qts, b, MDIO_CLAUS45, 0);
    /* Marvell class at 25: no clause 22 answer */
    v = mdio_xfer(qts, b, false, 25, 2, 0);
    g_assert_cmphex(v & (UA_ACK | 0xffff), ==, 0xffff);
    v = mdio_c45(qts, b, false, 25, 1, 2, 0);
    g_assert_cmphex(v & (UA_GO | UA_ACK | 0xffff), ==, UA_ACK | 0x002b);
    g_assert_cmphex(mdio_c45(qts, b, false, 25, 1, 3, 0) & 0xffff, ==, 0x0b80);
    g_assert_cmphex(mdio_c45(qts, b, false, 25, 3, 3, 0) & 0xffff, ==, 0x0b81);
    g_assert_cmphex(mdio_c45(qts, b, false, 25, 1, 0, 0) & 0xffff, ==, 0x2058);
    g_assert_cmphex(mdio_c45(qts, b, false, 25, 1, 7, 0) & 0xffff, ==, 0x003d);
    g_assert_cmphex(mdio_c45(qts, b, false, 25, 1, 18, 0) & 0xffff, ==, 0x10);
    g_assert_cmphex(mdio_c45(qts, b, false, 25, 1, 2100, 0) & 0xffff, ==,
                    0x0004);
    g_assert_cmphex(mdio_c45(qts, b, false, 25, 3, 1, 0) & 0xffff, ==, 0x0004);
    /* master by 1.2100 bit 14 (written by clause 45) */
    v = mdio_c45(qts, b, true, 25, 1, 2100, 0x4004);
    g_assert_cmphex(v & (UA_GO | UA_ACK), ==, UA_ACK);
    g_assert_cmphex(mdio_c45(qts, b, false, 25, 1, 2100, 0) & 0xffff, ==,
                    0x4004);
    set_link(qts, "c9p3", false);
    g_assert_cmphex(mdio_c45(qts, b, false, 25, 1, 1, 0) & 0xffff, ==, 0);
    g_assert_cmphex(rd(qts, b, MDIO_LINK), ==, 0x000f1200);
    set_link(qts, "c9p3", true);
    /* clause 45 to the VSC8514 at 0x12: no ACK */
    v = mdio_c45(qts, b, false, 0x12, 1, 2, 0);
    g_assert_cmphex(v & (UA_ACK | 0xffff), ==, 0xffff);
    wr(qts, b, MDIO_CLAUS45, 0);
    g_assert_cmphex(mdio_xfer(qts, b, false, 0x12, 3, 0) & 0xfff0, ==,
                    0x0670);
    qtest_quit(qts);
}

#define BOARD_GPIO "/machine/soc/main-gpio0"
/*
 * A board made of the generic pieces: three T1 PHYs on CPSW9G ports 5-7
 * (rtl9010 at MDIO 9 and 10, mvq324x at 11, all master), their interrupt
 * outputs on main_gpio0 1-3, a wake input from 4 to the first, one
 * reset line from pin 5 (pulled up) to all three, by gpio-wire; the
 * other ports without PHY.
 */
#define T1_PHY(p, v, a, id, sp) \
    "cpsw9g-port" #p "-phy=" v ",cpsw9g-port" #p "-phy-addr=" #a \
    ",cpsw9g-port" #p "-phy-id=" id ",cpsw9g-port" #p "-speed=" #sp \
    ",cpsw9g-port" #p "-master=on,"
#define C9PHY(n)    "/machine/soc/main_cpsw0/generic-phy[" #n "]"
#define BOARD_ARGS "-machine j784s4-evm," \
    T1_PHY(5, "rtl9010", 9, "0x0a0b1010", 1000) \
    T1_PHY(6, "rtl9010", 10, "0x0a0b1010", 1000) \
    T1_PHY(7, "mvq324x", 11, "0x0c0d2020", 2500) \
    "cpsw9g-port7-mode=2500base-x,cpsw9g-port1-phy=none,"\
    "cpsw9g-port2-phy=none,cpsw9g-port3-phy=none,cpsw9g-port4-phy=none,"\
    "cpsw9g-port8-phy=none " NICS \
    " -nic user,id=c9p1 -nic user,id=c9p2 -nic user,id=c9p3" \
    " -nic user,id=c9p4 -nic user,id=c9p5 -nic user,id=c9p6" \
    " -nic user,id=c9p7 -nic user,id=c9p8" \
    " -global ti-j784s4.main-gpio0-pull-up-lo=0x0000000000000020" \
    " -device gpio-wire,from=" C9PHY(4) ":int:0,to=" BOARD_GPIO ":1" \
    " -device gpio-wire,from=" C9PHY(5) ":int:0,to=" BOARD_GPIO ":2" \
    " -device gpio-wire,from=" C9PHY(6) ":int:0,to=" BOARD_GPIO ":3" \
    " -device gpio-wire,from=" BOARD_GPIO ":4,to=" C9PHY(4) ":wake:0" \
    " -device gpio-wire,from=" BOARD_GPIO ":5,to=" C9PHY(4) ":reset-n:0" \
    ",to1=" C9PHY(5) ":reset-n:0,to2=" C9PHY(6) ":reset-n:0"

static bool pin(QTestState *qts, unsigned n)
{
    g_autofree char *p = g_strdup_printf("pin%u", n);
    QDict *r = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                         "{ 'path': %s, 'property': %s } }", BOARD_GPIO, p);
    bool v = qdict_get_bool(r, "return");

    qobject_unref(r);
    return v;
}

static void drive_pin(QTestState *qts, unsigned n, bool v)
{
    g_autofree char *p = g_strdup_printf("pin%u", n);

    qobject_unref(qtest_qmp(qts, "{ 'execute': 'qom-set', 'arguments': "
                            "{ 'path': %s, 'property': %s, 'value': %i } }",
                            BOARD_GPIO, p, v));
}

/* a scan of MDIO 0-31: the three PHYs answer, nothing else */
static void test_t1_board_mdio_scan(void)
{
    QTestState *qts = qtest_init(BOARD_ARGS);
    uint64_t b = CPSW9G;

    wr(qts, b, MDIO_CONTROL, MDIO_ENABLE | 0xc7);
    wr(qts, b, MDIO_CLAUS45, 0);
    for (unsigned a = 0; a < 32; a++) {
        uint32_t id1 = mdio_xfer(qts, b, false, a, 2, 0);
        uint32_t id2 = mdio_xfer(qts, b, false, a, 3, 0);

        if (a == 11) {
            g_assert_cmphex(id1 & (UA_ACK | 0xffff), ==, UA_ACK | 0x0c0d);
            g_assert_cmphex(id2 & (UA_ACK | 0xffff), ==, UA_ACK | 0x2020);
        } else if (a == 9 || a == 10) {
            g_assert_cmphex(id1 & (UA_ACK | 0xffff), ==, UA_ACK | 0x0a0b);
            g_assert_cmphex(id2 & (UA_ACK | 0xffff), ==, UA_ACK | 0x1010);
        } else {
            g_assert_cmphex(id1 & UA_ACK, ==, 0);
            g_assert_cmphex(id2 & UA_ACK, ==, 0);
        }
    }
    g_assert_cmphex(rd(qts, b, MDIO_ALIVE), ==, 0x00000e00);
    g_assert_cmphex(rd(qts, b, MDIO_LINK), ==, 0x00000e00);
    /* all three master; the Marvell's c45 MMDs kept */
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 9, 0) & 0xffff, ==, 0x0800);
    g_assert_cmphex(mdio_xfer(qts, b, false, 10, 9, 0) & 0xffff, ==, 0x0800);
    g_assert_cmphex(mdio_c45(qts, b, false, 11, 1, 2100, 0) & 0x4000, ==,
                    0x4000);
    wr(qts, b, MDIO_CLAUS45, 0);
    g_assert_cmphex(mdio_xfer(qts, b, false, 11, 0, 0) & 0xffff, ==, 0x0140);
    qtest_quit(qts);
}

/* test 4: link up/down raises the PHY's interrupt GPIO, BMSR follows */
static void test_t1_board_link_irq(void)
{
    QTestState *qts = qtest_init(BOARD_ARGS);
    uint64_t b = CPSW9G;

    wr(qts, b, MDIO_CONTROL, MDIO_ENABLE | 0xc7);
    wr(qts, b, MDIO_CLAUS45, 0);
    /* RTL9010 at 9 (port 5, pin 1): unmask the link interrupt */
    mdio_xfer(qts, b, true, 9, 31, 0xa42);
    mdio_xfer(qts, b, true, 9, 0x14, 0xffef);
    mdio_xfer(qts, b, true, 9, 31, 0);
    g_assert_false(pin(qts, 1));
    set_link(qts, "c9p5", false);
    g_assert_true(pin(qts, 1));
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 1, 0) & 4, ==, 0);
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 0x1d, 0) & 0xffff, ==, 0x10);
    g_assert_false(pin(qts, 1));
    set_link(qts, "c9p5", true);
    g_assert_true(pin(qts, 1));
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 1, 0) & 4, ==, 4);
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 0x1d, 0) & 0xffff, ==, 0x10);
    g_assert_false(pin(qts, 1));
    /* the other RTL9010 (pin 2) stays masked */
    set_link(qts, "c9p6", false);
    g_assert_false(pin(qts, 2));
    g_assert_cmphex(mdio_xfer(qts, b, false, 10, 1, 0) & 4, ==, 0);
    /* MVQ324x at 11 (port 7, pin 3): MMD 3 0x8010/0x8011 */
    mdio_c45(qts, b, true, 11, 3, 0x8010, 0x00c0);
    wr(qts, b, MDIO_CLAUS45, 0);
    g_assert_cmphex(mdio_c45(qts, b, false, 11, 1, 0xc050, 0) & 0xffff, ==,
                    0x0010);                    /* fw ready, awake */
    wr(qts, b, MDIO_CLAUS45, 0);
    set_link(qts, "c9p7", false);
    g_assert_true(pin(qts, 3));
    g_assert_cmphex(mdio_xfer(qts, b, false, 11, 1, 0) & 4, ==, 0);
    g_assert_cmphex(mdio_c45(qts, b, false, 11, 1, 0xc050, 0) & 0xffff, ==,
                    0x0030);                    /* sleep ready */
    g_assert_cmphex(mdio_c45(qts, b, false, 11, 3, 0x8011, 0) & 0xffff, ==,
                    0x0080);
    wr(qts, b, MDIO_CLAUS45, 0);
    g_assert_false(pin(qts, 3));
    set_link(qts, "c9p7", true);
    g_assert_true(pin(qts, 3));
    g_assert_cmphex(mdio_xfer(qts, b, false, 11, 1, 0) & 4, ==, 4);
    /* wake input of the RTL9010 at 9 (pin 4): INSR bit 7 */
    mdio_xfer(qts, b, true, 9, 31, 0xa42);
    mdio_xfer(qts, b, true, 9, 0x14, 0xff6f);
    mdio_xfer(qts, b, true, 9, 31, 0);
    drive_pin(qts, 4, true);
    g_assert_true(pin(qts, 1));
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 0x1d, 0) & 0xffff, ==, 0x80);
    /* the reset line (pin 5, pulled up): low resets and silences all */
    g_assert_true(pin(qts, 5));
    drive_pin(qts, 5, false);
    for (unsigned a = 9; a <= 11; a++) {
        g_assert_cmphex(mdio_xfer(qts, b, false, a, 2, 0) & UA_ACK, ==, 0);
    }
    g_assert_false(pin(qts, 3));
    drive_pin(qts, 5, true);
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 2, 0) & 0xffff, ==, 0x0a0b);
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 1, 0) & 4, ==, 4);
    mdio_xfer(qts, b, true, 9, 31, 0xa42);
    g_assert_cmphex(mdio_xfer(qts, b, false, 9, 0x14, 0) & 0xffff, ==,
                    0xffff);                    /* masked again */
    qtest_quit(qts);
}

static void test_cpsw9g(void)
{
    g_autoptr(GString) nics = g_string_new(NICS);
    QTestState *qts;
    uint64_t b = CPSW9G;

    for (int n = 1; n <= 8; n++) {
        g_string_append_printf(nics, " -nic user,id=c9p%d", n);
    }
    qts = start(nics->str);
    g_assert_cmphex(rd(qts, b, SS_IDVER), ==, 0x6ba03102);
    g_assert_cmphex(rd(qts, b, NU_ID_VER), ==, 0x6ba82902);
    g_assert_cmphex(rd(qts, b, CPTS_IDVER), ==, 0x4e8a010c);
    /* sheet 70 row 3E000h: ALE_9g2x1ie, module 29h, revision 1.5 */
    g_assert_cmphex(rd(qts, b, ALE_MOD_VER), ==, 0x00290105);
    g_assert_cmphex(rd(qts, b, ALE_STATUS), ==, 0x80000c01);
    g_assert_cmphex(rd(qts, b, MDIO_VERSION), ==, 0x00070907);
    /* eight MAC ports, where main CPSW1 has one */
    for (int n = 1; n <= 8; n++) {
        g_assert_cmphex(rd(qts, b, PN_RX_MAXLEN(n)), ==, 0x5ee);
    }
    g_assert_cmphex(rd(qts, MAIN_CPSW1, PN_RX_MAXLEN(2)), ==, 0);
    /* PHYs only on ports 5-8; every port has a NIC, 1-4 no link */
    wr(qts, b, MDIO_CONTROL, MDIO_ENABLE | 0xc7);
    g_assert_cmphex(rd(qts, b, MDIO_ALIVE), ==, 0x000f0000);
    g_assert_cmphex(rd(qts, b, MDIO_LINK), ==, 0x000f0000);
    g_assert_cmphex(mdio_xfer(qts, b, false, 0, 2, 0) & UA_ACK, ==, 0);
    /*
     * The PHYs are VSC8514s (PHY_ID_VSC8514 0x00070670, mscc.h), each
     * with its place in the package, address - 0x10, in EXT_PHY_CNTL_4
     * (page 1, register 23, bits 15:11; vsc8584_get_base_addr()).
     */
    for (unsigned a = 0x10; a <= 0x13; a++) {
        uint32_t v = mdio_xfer(qts, b, false, a, 2, 0);

        g_assert_cmphex(v & UA_ACK, ==, UA_ACK);
        g_assert_cmphex(v & 0xffff, ==, 0x0007);
        g_assert_cmphex(mdio_xfer(qts, b, false, a, 3, 0) & 0xfff0, ==,
                        0x0670);
        mdio_xfer(qts, b, true, a, 31, 1);
        g_assert_cmphex(mdio_xfer(qts, b, false, a, 23, 0) >> 11 & 0x1f, ==,
                        a - 0x10);
        mdio_xfer(qts, b, true, a, 31, 0);
        g_assert_cmphex(mdio_xfer(qts, b, false, a, 1, 0) & 4, ==, 4);
    }
    /* port 5 (the seventh -nic) is the PHY at 0x11, port 7 at 0x10 */
    set_link(qts, "c9p5", false);
    g_assert_cmphex(rd(qts, b, MDIO_LINK), ==, 0x000d0000);
    g_assert_cmphex(mdio_xfer(qts, b, false, 0x11, 1, 0) & 4, ==, 0);
    set_link(qts, "c9p5", true);
    g_assert_cmphex(rd(qts, b, MDIO_LINK), ==, 0x000f0000);
    set_link(qts, "c9p7", false);
    g_assert_cmphex(rd(qts, b, MDIO_LINK), ==, 0x000e0000);
    set_link(qts, "c9p7", true);
    g_assert_cmphex(mdio_xfer(qts, b, false, 0x10, 1, 0) & 4, ==, 4);
    /* main CPSW1 still has its own -nic: link on its PHY 0 */
    wr(qts, MAIN_CPSW1, MDIO_CONTROL, MDIO_ENABLE | 0xc7);
    g_assert_cmphex(rd(qts, MAIN_CPSW1, MDIO_LINK) & 1, ==, 1);
    qtest_quit(qts);
}

/*
 * IET and EST registers of port 1 on MAIN_CPSW1 (sheet 70 l.936-972,
 * sheet 69 l.830-856, l.1128; TRM SPRUJ52E 12.2.1.2.6.7-8): resets and
 * write masks, the fetch RAM's 22 bits, the verify handshake TI Linux's
 * am65_cpsw_iet_verify_wait() polls, TX_E_MAC_ALLOW, and EST_BUFACT
 * taking EST_BUFSEL at a cycle start (the fetch list's own length while
 * no CPTS ESTF period is given).
 */
static void test_iet_est(void)
{
    QTestState *qts = start(NICS);
    uint64_t b = MAIN_CPSW1;

    g_assert_cmphex(rd(qts, b, 0x22040), ==, 0x8);        /* IET_CONTROL */
    g_assert_cmphex(rd(qts, b, 0x22044), ==, 0);          /* IET_STATUS */
    g_assert_cmphex(rd(qts, b, 0x22048), ==, 0x1312d0);   /* IET_VERIFY */
    g_assert_cmphex(rd(qts, b, 0x22050), ==, 0xff00);     /* FIFO_STATUS */
    g_assert_cmphex(rd(qts, b, 0x22060), ==, 0);          /* EST_CONTROL */
    wr(qts, b, 0x22040, 0xffffffff);
    g_assert_cmphex(rd(qts, b, 0x22040), ==, 0xff070f);
    wr(qts, b, 0x22048, 0xffffffff);
    g_assert_cmphex(rd(qts, b, 0x22048), ==, 0xffffff);
    wr(qts, b, 0x22044, 0xffffffff);                      /* read-only */
    wr(qts, b, 0x22060, 0xffffffff);
    g_assert_cmphex(rd(qts, b, 0x22060), ==, 0x3ffffff);
    wr(qts, b, 0x22060, 0);
    wr(qts, b, 0x32000, 0xffffffff);
    g_assert_cmphex(rd(qts, b, 0x32000), ==, 0x3fffff);
    wr(qts, b, 0x321fc, 0x12345678);
    g_assert_cmphex(rd(qts, b, 0x321fc), ==, 0x345678);

    /* verify: link up, IET_ENABLE, IET_PORT_EN, MAC_LINKFAIL 1 then 0 */
    wr(qts, b, P1_MAC_CONTROL, 0xa0);                     /* GMII_EN, GIG */
    wr(qts, b, 0x20004, rd(qts, b, 0x20004) | (1u << 17));
    wr(qts, b, 0x22004, 1u << 16);
    wr(qts, b, 0x22040, 0x8);
    g_assert_cmphex(rd(qts, b, 0x22044), ==, 0);          /* LINKFAIL set */
    wr(qts, b, 0x22040, 0x0);
    g_assert_cmphex(rd(qts, b, 0x22044), ==, 0x1);        /* VERIFIED */
    wr(qts, b, 0x22040, 0x4);                             /* forced mode */
    g_assert_cmphex(rd(qts, b, 0x22044), ==, 0);
    wr(qts, b, 0x22040, 0x00f00000);                      /* MAC_PREMPT */
    g_assert_cmphex(rd(qts, b, 0x22050) & 0xff00, ==, 0x0f00);
    wr(qts, b, 0x20004, rd(qts, b, 0x20004) & ~(1u << 17));
    g_assert_cmphex(rd(qts, b, 0x22050) & 0xff00, ==, 0xff00);

    /* EST: buffer 1 holds 100 clocks of priority 0, then a zero count */
    wr(qts, b, 0x32100, (100 << 8) | 0x01);
    wr(qts, b, 0x32104, 0xff);
    wr(qts, b, 0x22060, 0x2);                             /* EST_BUFSEL */
    g_assert_cmphex(rd(qts, b, 0x22050) & (1u << 18), ==, 0);
    wr(qts, b, 0x22004, 1u << 17);                        /* EST_PORT_EN */
    wr(qts, b, 0x20004, rd(qts, b, 0x20004) | (1u << 18)); /* EST_ENABLE */
    g_assert_cmphex(rd(qts, b, 0x22050) & (1u << 18), ==, 1u << 18);
    wr(qts, b, 0x22060, 0x0);                             /* back to 0 */
    g_assert_cmphex(rd(qts, b, 0x22050) & (1u << 18), ==, 1u << 18);
    qtest_clock_step(qts, 1000);                          /* > 800 ns */
    g_assert_cmphex(rd(qts, b, 0x22050) & (1u << 18), ==, 0);
    /* one buffer: BUFACT is the upper address bit, location 0 here */
    wr(qts, b, 0x32000, (100 << 8) | 0x01);
    wr(qts, b, 0x32004, 0xff);
    wr(qts, b, 0x22060, 0x1);
    g_assert_cmphex(rd(qts, b, 0x22050) & (1u << 18), ==, 0);
    qtest_quit(qts);
}

static void test_resets(void)
{
    QTestState *qts = start(NICS);

    check_resets(qts, MAIN_CPSW1);
    if (have_mcu_cpsw(qts)) {
        check_resets(qts, MCU_CPSW);
    }
    /* port 1's SGMII block (sheet 69); INTD REVISION (sheet 69 l.324) */
    g_assert_cmphex(rd(qts, MAIN_CPSW1, 0x100), ==, 0x4ec21102);
    g_assert_cmphex(rd(qts, MAIN_CPSW1, 0x1000), ==, 0x6690a200);
    qtest_quit(qts);
}

static void check_mdio(QTestState *qts, uint64_t base)
{
    uint32_t v;

    /* disabled: GO stays set, no transaction */
    v = mdio_xfer(qts, base, false, 0, 2, 0);
    g_assert_cmphex(v & (UA_GO | UA_ACK), ==, UA_GO);

    /* enable as Linux does (clkdiv 199): IDLE clears, the waiting one runs */
    wr(qts, base, MDIO_CONTROL, MDIO_ENABLE | 0xc7);
    g_assert_cmphex(rd(qts, base, MDIO_CONTROL), ==, 0x410000c7);
    g_assert_cmphex(rd(qts, base, MDIO_USER_ACCESS0), ==,
                    UA_ACK | (2 << 21) | 0x2000);
    g_assert_cmphex(rd(qts, base, MDIO_ALIVE) & 1, ==, 1);

    /* PHY ID: DP83867 0x2000a231 */
    v = mdio_xfer(qts, base, false, 0, 2, 0);
    g_assert_cmphex(v, ==, UA_ACK | (2 << 21) | 0x2000);
    v = mdio_xfer(qts, base, false, 0, 3, 0);
    g_assert_cmphex(v, ==, UA_ACK | (3 << 21) | 0xa231);
    /* nobody at address 5: no ACK */
    v = mdio_xfer(qts, base, false, 5, 2, 0);
    g_assert_cmphex(v & (UA_GO | UA_ACK), ==, 0);
    g_assert_cmphex(rd(qts, base, MDIO_ALIVE) & (1 << 5), ==, 0);

    /* basic status: gigabit-capable, link and AN complete */
    g_assert_cmphex(phy_read(qts, base, 1), ==, 0x796d);
    g_assert_cmphex(phy_read(qts, base, 15), ==, 0x3000);
    /*
     * PHYSTS: 1000, full duplex, resolved, link, polarity correct (SNLS484J
     * Table 8-16 bit 1 default 1)
     */
    g_assert_cmphex(phy_read(qts, base, 0x11), ==, 0xac02);

    /* MMD DEVAD 0x1f register 0x32 (RGMIICTL) through REGCR/ADDAR */
    phy_write(qts, base, 0x0d, 0x001f);
    phy_write(qts, base, 0x0e, 0x0032);
    phy_write(qts, base, 0x0d, 0x401f);
    phy_write(qts, base, 0x0e, 0x00d1);     /* rgmii-rxid, as Linux */
    phy_write(qts, base, 0x0d, 0x001f);
    phy_write(qts, base, 0x0e, 0x012c);
    phy_write(qts, base, 0x0d, 0x401f);
    phy_write(qts, base, 0x0e, 0x0e81);     /* DSP_FFE_CFG, as Linux */
    phy_write(qts, base, 0x0d, 0x001f);
    phy_write(qts, base, 0x0e, 0x0032);
    phy_write(qts, base, 0x0d, 0x401f);
    g_assert_cmphex(phy_read(qts, base, 0x0e), ==, 0x00d1);
    phy_write(qts, base, 0x0d, 0x001f);
    phy_write(qts, base, 0x0e, 0x012c);
    phy_write(qts, base, 0x0d, 0x401f);
    g_assert_cmphex(phy_read(qts, base, 0x0e), ==, 0x0e81);

    /*
     * CTRL SW_RESET resets the registers, self-clears; RGMIICTL resets to
     * 0x00d3 (SNLS484J Table 8-33, RGZ)
     */
    phy_write(qts, base, 0x1f, 0x8000);
    g_assert_cmphex(phy_read(qts, base, 0x1f), ==, 0);
    phy_write(qts, base, 0x0d, 0x001f);
    phy_write(qts, base, 0x0e, 0x0032);
    phy_write(qts, base, 0x0d, 0x401f);
    g_assert_cmphex(phy_read(qts, base, 0x0e), ==, 0x00d3);

    /*
     * TI SNLS484J: CFG2 (Table 8-19) resets to 0x2947, bits 15:14, 12, 7
     * and 5:0 read-only; STRAP_STS2 (Table 8-39) bit 8 INT_TST_MODE 1,
     * normal operation, and read-only like STRAP_STS1.
     */
    g_assert_cmphex(phy_read(qts, base, 0x14), ==, 0x2947);
    phy_write(qts, base, 0x14, 0xffff);
    g_assert_cmphex(phy_read(qts, base, 0x14), ==, 0x2f47);
    phy_write(qts, base, 0x14, 0);
    g_assert_cmphex(phy_read(qts, base, 0x14), ==, 0x0007);
    phy_write(qts, base, 0x14, 0x2947);
    phy_write(qts, base, 0x0d, 0x001f);
    phy_write(qts, base, 0x0e, 0x006f);
    phy_write(qts, base, 0x0d, 0x401f);
    g_assert_cmphex(phy_read(qts, base, 0x0e), ==, 0x0100);
    phy_write(qts, base, 0x0e, 0x0077);
    g_assert_cmphex(phy_read(qts, base, 0x0e), ==, 0x0100);
    phy_write(qts, base, 0x0d, 0x001f);
    phy_write(qts, base, 0x0e, 0x006e);
    phy_write(qts, base, 0x0d, 0x401f);
    phy_write(qts, base, 0x0e, 0x1234);
    g_assert_cmphex(phy_read(qts, base, 0x0e), ==, 0);

    /* disabled again: IDLE */
    wr(qts, base, MDIO_CONTROL, 0xc7);
    g_assert_cmphex(rd(qts, base, MDIO_CONTROL), ==, 0x810000c7);
}

static void test_mdio(void)
{
    QTestState *qts = start(NICS);

    check_mdio(qts, MAIN_CPSW1);
    if (have_mcu_cpsw(qts)) {
        check_mdio(qts, MCU_CPSW);
    }
    qtest_quit(qts);
}

static void set_link(QTestState *qts, const char *name, bool up)
{
    QDict *r = qtest_qmp(qts, "{'execute': 'set_link', 'arguments': "
                         "{'name': %s, 'up': %i}}", name, up);

    g_assert(qdict_haskey(r, "return"));
    qobject_unref(r);
}

static void test_link(void)
{
    QTestState *qts = start(NICS);
    uint64_t b = MAIN_CPSW1;

    wr(qts, b, MDIO_CONTROL, MDIO_ENABLE | 0xc7);
    g_assert_cmphex(rd(qts, b, MDIO_LINK) & 1, ==, 1);
    set_link(qts, "mainnet", false);
    g_assert_cmphex(rd(qts, b, MDIO_LINK) & 1, ==, 0);
    g_assert_cmphex(phy_read(qts, b, 1) & 0x24, ==, 0);    /* link, AN */
    /* PHYSTS: no link, AN not resolved; bit 1 polarity (Table 8-16) 1 */
    g_assert_cmphex(phy_read(qts, b, 0x11), ==, 0x0002);
    set_link(qts, "mainnet", true);
    g_assert_cmphex(rd(qts, b, MDIO_LINK) & 1, ==, 1);
    g_assert_cmphex(phy_read(qts, b, 1) & 0x24, ==, 0x24);
    /* LINK reads 0 while the MDIO state machine is off */
    wr(qts, b, MDIO_CONTROL, 0xc7);
    g_assert_cmphex(rd(qts, b, MDIO_LINK), ==, 0);
    qtest_quit(qts);
}

static void test_no_backend(void)
{
    /* no -nic: no cable, link down (a choice of the model) */
    QTestState *qts = start("");
    uint64_t b = MAIN_CPSW1;

    wr(qts, b, MDIO_CONTROL, MDIO_ENABLE | 0xc7);
    g_assert_cmphex(rd(qts, b, MDIO_ALIVE) & 1, ==, 1);
    g_assert_cmphex(rd(qts, b, MDIO_LINK) & 1, ==, 0);
    g_assert_cmphex(phy_read(qts, b, 1) & 0x24, ==, 0);
    qtest_quit(qts);
}

static void test_mac(void)
{
    QTestState *qts = start(NICS);
    uint64_t b = MAIN_CPSW1;

    /* phylink's mac_link_up: GMII_EN | GIG | FULLDUPLEX, CMD_IDLE */
    wr(qts, b, P1_MAC_CONTROL, 0x8a1);
    g_assert_cmphex(rd(qts, b, P1_MAC_CONTROL), ==, 0x8a1);
    g_assert_cmphex(rd(qts, b, P1_MAC_STATUS) & 0xf0000000, ==, 0xf0000000);
    /* cpsw_sl_reset: the bit clears at once, MAC_CONTROL resets */
    wr(qts, b, P1_MAC_SOFT_RESET, 1);
    g_assert_cmphex(rd(qts, b, P1_MAC_SOFT_RESET), ==, 0);
    g_assert_cmphex(rd(qts, b, P1_MAC_CONTROL), ==, 0);
    qtest_quit(qts);
}

static void test_stats(void)
{
    QTestState *qts = start(NICS);
    uint64_t b = MAIN_CPSW1;

    for (uint32_t o = 0; o < 0x180; o += 4) {
        g_assert_cmphex(rd(qts, b, STATS0 + o), ==, 0);
        g_assert_cmphex(rd(qts, b, STATS1 + o), ==, 0);
    }
    /* no STAT_PORT_EN bit: direct writes */
    wr(qts, b, STATS1, 5);
    g_assert_cmphex(rd(qts, b, STATS1), ==, 5);
    /* with one: write to decrement, saturating at 0 (TRM 12.2.1.2.6.18) */
    wr(qts, b, NU_STAT_PORT_EN, 3);
    wr(qts, b, STATS1, 2);
    g_assert_cmphex(rd(qts, b, STATS1), ==, 3);
    wr(qts, b, STATS1, 0xffffffff);
    g_assert_cmphex(rd(qts, b, STATS1), ==, 0);
    qtest_quit(qts);
}

/*
 * RX frame size: a frame whose length with the FCS is above the port's
 * RX_MAXLEN (reset 0x5EE = 1518, sheet 69) is dropped and counted in
 * RXOVERSIZEDFRAMES; one at or below it passes the MAC and is counted good
 * (the ALE, disabled here, drops it after). TI's Linux writes 2024.
 */
#define ST_RXGOOD           0x00
#define ST_RXOVERSIZED      0x18
#define MAC_UP              0xa1    /* GMII_EN | GIG | FULLDUPLEX */

static void sock_send_frame(int fd, size_t len)
{
    g_autofree uint8_t *b = g_malloc0(4 + len);

    stl_be_p(b, len);                   /* -netdev socket's framing */
    memset(b + 4, 0xff, 6);             /* broadcast */
    b[4 + 6] = 0x02;
    b[4 + 12] = 0x08;
    g_assert_cmpint(write(fd, b, 4 + len), ==, 4 + len);
}

static void wait_stat(QTestState *qts, uint64_t base, uint32_t off,
                      uint32_t val)
{
    for (int i = 0; i < 500 && rd(qts, base, off) != val; i++) {
        g_usleep(10 * 1000);
    }
    g_assert_cmpuint(rd(qts, base, off), ==, val);
}

static void test_rx_maxlen(void)
{
    uint64_t b = MAIN_CPSW1;
    QTestState *qts;
    int sv[2];

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
    qts = qtest_initf("-machine j784s4-evm -nic user,id=mcunet "
                      "-nic socket,id=mainnet,fd=%d", sv[1]);
    close(sv[1]);
    wr(qts, b, NU_STAT_PORT_EN, 3);
    wr(qts, b, P1_MAC_CONTROL, MAC_UP);

    sock_send_frame(sv[0], 1515);       /* 1519 with the FCS */
    wait_stat(qts, b, STATS1 + ST_RXOVERSIZED, 1);
    g_assert_cmpuint(rd(qts, b, STATS1 + ST_RXGOOD), ==, 0);
    sock_send_frame(sv[0], 1514);       /* 1518: the largest that passes */
    wait_stat(qts, b, STATS1 + ST_RXGOOD, 1);
    /* Linux's 2024: a 1500-MTU frame with a VLAN tag (1522) passes */
    wr(qts, b, P1_RX_MAXLEN, 2024);
    sock_send_frame(sv[0], 1518);
    wait_stat(qts, b, STATS1 + ST_RXGOOD, 2);
    sock_send_frame(sv[0], 2021);       /* 2025 */
    wait_stat(qts, b, STATS1 + ST_RXOVERSIZED, 2);
    g_assert_cmpuint(rd(qts, b, STATS1 + ST_RXGOOD), ==, 2);
    qtest_quit(qts);
    close(sv[0]);
}

/*
 * Switching on CPSW9G: ports 5, 6, 7 (PHYs, so link) on socket netdevs,
 * the ALE in switch mode as Linux sets it up (BYPASS off, ENABLE |
 * VLAN_AWARE, PORTCTL FORWARD, a cpswxg VLAN entry with member,
 * unregistered and registered flood masks and the force-untag mask), the
 * host port disabled so that no RX ring is needed (with the host up and
 * its ring starved, forwarding waits for the host).
 */
#define ALE                 0x3e000
#define ALE_CONTROL         (ALE + 0x08)
#define ALE_TBLCTL          (ALE + 0x20)
#define ALE_TBLW2           (ALE + 0x34)
#define ALE_TBLW1           (ALE + 0x38)
#define ALE_TBLW0           (ALE + 0x3c)
#define ALE_PORTCTL(n)      (ALE + 0x40 + 4 * (n))
#define ALE_CTL_ENABLE      (1u << 31)
#define ALE_CTL_CLEAR       (1u << 30)
#define ALE_CTL_VLAN_AWARE  (1u << 2)
#define ALE_TBLCTL_WRITE    (1u << 31)
#define PORT_BLOCK          1
#define PORT_FWD            3
#define PN_PORT_VLAN(n)     (0x22014 + 0x1000 * ((n) - 1))
#define PN_MAC_CONTROL(n)   (0x22330 + 0x1000 * ((n) - 1))
#define STATS(n)            (0x3a000 + 0x200 * (n))
#define ST_ALE_DROP         0x28
#define SW_VID              1

/*
 * The ALE as TI's Enet LLD opens it (PDK 11.02 cpsw_ale.c CpswAle_open,
 * CpswAle_getFreeEntry; CSL csl_cpsw.c CSL_CPSW_getAleStatusNumAleEntries
 * and CSL_CPSW_getALEEntryType_9G): CLEAR_TABLE, the table size as
 * TABLEIDX 3FFh read back plus 1 (sheet 69/70 ALE_TBLCTL: TABLEIDX 5:0 on
 * CPSW2G, 9:0 on CPSW9G; the LLD wants 64 and 1024), then a scan for an
 * entry of type FREE (TBLW1 29:28 = 0) up to that size for each new
 * entry: "ALE table is full" only when all of them hold one. TI's ETHFW
 * stopped there with a 512-entry CPSW9G ALE.
 */
static uint32_t ale_lld_size(QTestState *qts, uint64_t b)
{
    wr(qts, b, ALE_TBLCTL, 0x3ff);
    return (rd(qts, b, ALE_TBLCTL) & 0x3ff) + 1;
}

static int ale_lld_free_entry_from(QTestState *qts, uint64_t b,
                                   uint32_t from, uint32_t depth)
{
    for (uint32_t i = from; i < depth; i++) {
        wr(qts, b, ALE_TBLCTL, i);
        if (((rd(qts, b, ALE_TBLW1) >> 28) & 3) == 0) {
            return i;
        }
    }
    return -1;
}

static int ale_lld_free_entry(QTestState *qts, uint64_t b, uint32_t depth)
{
    return ale_lld_free_entry_from(qts, b, 0, depth);
}

static void test_ale_lld_size(void)
{
    g_autoptr(GString) nics = g_string_new(NICS);
    struct { uint64_t base; uint32_t entries; } inst[] = {
        { MCU_CPSW, 64 }, { MAIN_CPSW1, 64 }, { CPSW9G, 1024 },
    };
    QTestState *qts;

    for (int n = 1; n <= 8; n++) {
        g_string_append_printf(nics, " -nic user,id=c9p%d", n);
    }
    qts = start(nics->str);
    for (int k = 0; k < ARRAY_SIZE(inst); k++) {
        uint64_t b = inst[k].base;
        uint32_t depth;

        if (b == MCU_CPSW && !have_mcu_cpsw(qts)) {
            continue;
        }
        wr(qts, b, ALE_CONTROL, ALE_CTL_ENABLE | ALE_CTL_CLEAR);
        depth = ale_lld_size(qts, b);
        g_assert_cmpuint(depth, ==, inst[k].entries);
        /*
         * Fill it with VLAN entries (type 2) the LLD's way. The LLD scans
         * from 0 for each entry; entries 0..n-1 are written already, so the
         * scan starts at n (a full scan per entry is 0.5 M reads on the
         * 1024-entry CPSW9G ALE, about 50 s, near the test's limit); the
         * full scan below shows every entry taken.
         */
        for (uint32_t n = 0; n < depth; n++) {
            int i = ale_lld_free_entry_from(qts, b, n, depth);

            g_assert_cmpint(i, ==, n);
            wr(qts, b, ALE_TBLW2, 0);
            wr(qts, b, ALE_TBLW1, (2u << 28) | ((n & 0xfff) << 16));
            wr(qts, b, ALE_TBLW0, 0x7);
            wr(qts, b, ALE_TBLCTL, ALE_TBLCTL_WRITE | i);
        }
        /* full only now; the last entry reads back */
        g_assert_cmpint(ale_lld_free_entry(qts, b, depth), ==, -1);
        wr(qts, b, ALE_TBLCTL, depth - 1);
        g_assert_cmphex(rd(qts, b, ALE_TBLW1), ==,
                        (2u << 28) | (((depth - 1) & 0xfff) << 16));
        /* CLEAR_TABLE frees them all again */
        wr(qts, b, ALE_CONTROL, ALE_CTL_ENABLE | ALE_CTL_CLEAR);
        g_assert_cmpint(ale_lld_free_entry(qts, b, depth), ==, 0);
        g_assert_cmpuint(ale_lld_size(qts, b), ==, inst[k].entries);
    }
    qtest_quit(qts);
}

static void set_bits(uint32_t *e, unsigned start, unsigned bits, uint32_t v)
{
    for (unsigned i = 0; i < bits; i++) {
        unsigned b = start + i;

        e[b / 32] = (e[b / 32] & ~(1u << (b % 32))) |
                    (((v >> i) & 1) << (b % 32));
    }
}

static void ale_write_entry(QTestState *qts, unsigned idx, const uint32_t *e)
{
    wr(qts, CPSW9G, ALE_TBLW0, e[0]);
    wr(qts, CPSW9G, ALE_TBLW1, e[1]);
    wr(qts, CPSW9G, ALE_TBLW2, e[2]);
    wr(qts, CPSW9G, ALE_TBLCTL, ALE_TBLCTL_WRITE | idx);
}

static void mac_of(uint8_t *mac, unsigned n)
{
    static const uint8_t base[6] = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x00 };

    memcpy(mac, base, 6);
    mac[5] = n;
}

static void sock_send_to(int fd, unsigned dst, unsigned src)
{
    uint8_t b[4 + 60] = { 0 };

    stl_be_p(b, 60);
    if (dst == 0xff) {
        memset(b + 4, 0xff, 6);
    } else {
        mac_of(b + 4, dst);
    }
    mac_of(b + 4 + 6, src);
    b[4 + 12] = 0x08;
    g_assert_cmpint(write(fd, b, sizeof(b)), ==, sizeof(b));
}

/* A frame from dst..src arrives on @fd within @ms; false if none does. */
static bool sock_got(int fd, unsigned dst, unsigned src, int ms)
{
    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    uint8_t b[4 + 1600], want[12];
    uint32_t len;

    if (poll(&pfd, 1, ms) != 1) {
        return false;
    }
    g_assert_cmpint(read(fd, b, 4), ==, 4);
    len = ldl_be_p(b);
    g_assert_cmpuint(len, >=, 60);
    g_assert_cmpuint(len, <=, sizeof(b) - 4);
    g_assert_cmpint(read(fd, b + 4, len), ==, len);
    if (dst == 0xff) {
        memset(want, 0xff, 6);
    } else {
        mac_of(want, dst);
    }
    mac_of(want + 6, src);
    g_assert_cmpmem(b + 4, 12, want, 12);
    /* untagged on egress: the EtherType follows the addresses */
    g_assert_cmphex(b[4 + 12], ==, 0x08);
    return true;
}

/*
 * CPSW9G in switch mode as TI's Linux sets it up: ports pa..pc and the
 * host port members of VLAN 1, flooding, the host's MAC supervisory.
 */
static void switch_setup(QTestState *qts, unsigned pa, unsigned pc)
{
    uint32_t members = 1;
    uint64_t b = CPSW9G;
    uint32_t e[3];

    for (unsigned n = pa; n <= pc; n++) {
        members |= 1u << n;
    }
    wr(qts, b, NU_STAT_PORT_EN, 1u << pa);
    /* am65_cpsw_init_host_port_switch / cpsw_ale_start: clear, enable */
    wr(qts, b, ALE_CONTROL, ALE_CTL_ENABLE | ALE_CTL_CLEAR);
    wr(qts, b, ALE_CONTROL, ALE_CTL_ENABLE | ALE_CTL_VLAN_AWARE);
    wr(qts, b, ALE_PORTCTL(0), PORT_FWD);
    /*
     * VLAN 1 in the cpswxg layout (cpsw_ale.c vlan_entry_k3_cpswxg): the
     * member list at 0, the unregistered flood mask at 12, the force-untag
     * mask at 24, the registered flood mask at 36, 9 bits each
     */
    memset(e, 0, sizeof(e));
    set_bits(e, 60, 2, 2);                      /* type VLAN */
    set_bits(e, 48, 12, SW_VID);
    set_bits(e, 0, 9, members);
    set_bits(e, 12, 9, members);
    set_bits(e, 24, 9, members);
    set_bits(e, 36, 9, members);
    ale_write_entry(qts, 0, e);
    /* the host's own MAC: SECURE | BLOCKED on port 0 (supervisory) */
    memset(e, 0, sizeof(e));
    set_bits(e, 60, 2, 3);                      /* type VLAN_ADDR */
    set_bits(e, 48, 12, SW_VID);
    e[1] |= 0x0200;                             /* 02:00:00:00:00:01 */
    e[0] = 0x00000001;
    set_bits(e, 64, 2, 3);
    ale_write_entry(qts, 1, e);
    for (unsigned n = pa; n <= pc; n++) {
        wr(qts, b, PN_PORT_VLAN(n), SW_VID);
        wr(qts, b, ALE_PORTCTL(n), PORT_FWD);
        wr(qts, b, PN_MAC_CONTROL(n), MAC_UP);
    }
}

/* The Ethernet CRC-32 of @len bytes (the FCS, sent least significant first) */
static uint32_t eth_crc(const uint8_t *b, size_t len)
{
    uint32_t c = 0xffffffff;

    for (size_t i = 0; i < len; i++) {
        c ^= b[i];
        for (int k = 0; k < 8; k++) {
            c = (c >> 1) ^ (0xedb88320 & -(c & 1));
        }
    }
    return ~c;
}

/*
 * Tag removal pad (TRM SPRUJ52E 12.2.1.2.6.4.1.2-.3, 12.2.2.3.6.4.1.3):
 * a 64-67-byte frame (60-63 without its FCS) tagged VID 1 enters port 5;
 * VLAN 1 is force-untagged, so it leaves port 6 without its 4 tag bytes,
 * padded to 64 with the input CRC bytes: all four for 64 bytes, the
 * first two for 66, and no pad for 68 (64 already).
 */
static void test_untag_pad(void)
{
    g_autoptr(GString) nics = g_string_new(NICS);
    const unsigned pa = 5, pb = 6;
    static const unsigned lens[] = { 60, 62, 64 };
    int sa[2], sb[2];
    QTestState *qts;

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sa), ==, 0);
    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sb), ==, 0);
    for (int n = 1; n <= 4; n++) {
        g_string_append_printf(nics, " -nic user,id=c9p%d", n);
    }
    g_string_append_printf(nics, " -nic socket,id=c9p5,fd=%d"
                           " -nic socket,id=c9p6,fd=%d", sa[1], sb[1]);
    qts = start(nics->str);
    close(sa[1]);
    close(sb[1]);
    switch_setup(qts, pa, pb);
    /* CPSW_CONTROL VLAN_AWARE (0x20004 bit 1): tags edited on egress */
    wr(qts, CPSW9G, 0x20004, rd(qts, CPSW9G, 0x20004) | (1u << 1));

    for (unsigned i = 0; i < ARRAY_SIZE(lens); i++) {
        unsigned len = lens[i];
        uint8_t f[4 + 64], g[4 + 1600], want[1600];
        struct pollfd pfd = { .fd = sb[0], .events = POLLIN };
        uint32_t crc, got;
        unsigned end;

        stl_be_p(f, len);
        memset(f + 4, 0xff, 6);                 /* broadcast: flooded */
        mac_of(f + 4 + 6, pa);
        f[4 + 12] = 0x81;
        f[4 + 13] = 0x00;
        stw_be_p(f + 4 + 14, SW_VID);           /* priority 0, VID 1 */
        f[4 + 16] = 0x08;
        f[4 + 17] = 0x00;
        for (unsigned k = 18; k < len; k++) {
            f[4 + k] = 0x40 + k + i;
        }
        crc = eth_crc(f + 4, len);
        g_assert_cmpint(write(sa[0], f, 4 + len), ==, 4 + len);

        /* untagged length, bounded so the compiler sees no wrap */
        end = MIN(MAX(len, 16u), 64u) - 4;
        memcpy(want, f + 4, 12);
        for (unsigned k = 12; k < end; k++) {
            want[k] = f[4 + k + 4];         /* the tag's 4 bytes gone */
        }
        for (unsigned k = end; k < 60; k++) {
            want[k] = crc >> (8 * (k - end));
        }
        g_assert_cmpint(poll(&pfd, 1, 5000), ==, 1);
        g_assert_cmpint(read(sb[0], g, 4), ==, 4);
        got = ldl_be_p(g);
        g_assert_cmpuint(got, ==, MAX(len - 4, 60));
        g_assert_cmpint(read(sb[0], g + 4, got), ==, got);
        for (unsigned k = 0; k < got; k++) {
            /* frame, offset and byte in one value, so a failure names them */
            g_assert_cmphex(i << 24 | k << 8 | g[4 + k], ==,
                            i << 24 | k << 8 | want[k]);
        }
    }

    qtest_quit(qts);
    close(sa[0]);
    close(sb[0]);
}

static void test_switch(void)
{
    g_autoptr(GString) nics = g_string_new(NICS);
    const unsigned pa = 5, pb = 6, pc = 7;
    uint64_t b = CPSW9G;
    int sa[2], sb[2], sc[2];
    QTestState *qts;

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sa), ==, 0);
    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sb), ==, 0);
    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sc), ==, 0);
    /* -nic 3..6 are ports 1-4 (no PHY), 7..9 ports 5-7, port 8 none */
    for (int n = 1; n <= 4; n++) {
        g_string_append_printf(nics, " -nic user,id=c9p%d", n);
    }
    g_string_append_printf(nics, " -nic socket,id=c9p5,fd=%d"
                           " -nic socket,id=c9p6,fd=%d"
                           " -nic socket,id=c9p7,fd=%d", sa[1], sb[1], sc[1]);
    qts = start(nics->str);
    close(sa[1]);
    close(sb[1]);
    close(sc[1]);

    switch_setup(qts, pa, pc);

    /* unknown destination 0x99 from A: flooded to B and C */
    sock_send_to(sa[0], 0x99, pa);
    g_assert_true(sock_got(sb[0], 0x99, pa, 5000));
    g_assert_true(sock_got(sc[0], 0x99, pa, 5000));
    g_assert_false(sock_got(sa[0], 0x99, pa, 0));
    /* B broadcasts: A and C get it, B's address is learned on port 6 */
    sock_send_to(sb[0], 0xff, pb);
    g_assert_true(sock_got(sa[0], 0xff, pb, 5000));
    g_assert_true(sock_got(sc[0], 0xff, pb, 5000));
    /* A to B: B only */
    sock_send_to(sa[0], pb, pa);
    g_assert_true(sock_got(sb[0], pb, pa, 5000));
    g_assert_false(sock_got(sc[0], pb, pa, 100));
    /* C in BLOCK: A's broadcast reaches B, not C */
    wr(qts, b, ALE_PORTCTL(pc), PORT_BLOCK);
    sock_send_to(sa[0], 0xff, pa);
    g_assert_true(sock_got(sb[0], 0xff, pa, 5000));
    g_assert_false(sock_got(sc[0], 0xff, pa, 100));
    /*
     * The host's address: the supervisory entry sends it to port 0 only,
     * not flooded; with the host port disabled it is an ALE drop (host RX
     * itself needs a UDMAP ring: the UDMAP qtests and the Linux test).
     */
    g_assert_cmpuint(rd(qts, b, STATS(pa) + ST_ALE_DROP), ==, 0);
    sock_send_to(sa[0], 1, pa);
    wait_stat(qts, b, STATS(pa) + ST_ALE_DROP, 1);
    g_assert_false(sock_got(sb[0], 1, pa, 100));
    g_assert_false(sock_got(sc[0], 1, pa, 0));

    qtest_quit(qts);
    close(sa[0]);
    close(sb[0]);
    close(sc[0]);
}

/*
 * EST gating on CPSW9G port 6 (TRM SPRUJ52E 12.2.1.2.6.8.4: a fetch
 * command allows its priorities for its count of wireside clocks, 8 ns
 * each at gigabit). Frames from port 5 (switch priority = port 5's
 * PORT_PRI through the identity RX/TX_PRI_MAP resets) to port 6. The
 * fetch list of port 6 (0x32000 + 0x200 * 5): 1000 clocks of priority 0,
 * 1000 clocks of priority 1, then a zero count (the cycle is 16 us).
 * The qtest's virtual clock moves only by clock_step.
 */
#define NU_CONTROL          0x20004
#define NU_CTL_EST_EN       (1u << 18)
#define PN_CONTROL(n)       (0x22004 + 0x1000 * ((n) - 1))
#define PN_FIFO_STATUS(n)   (0x22050 + 0x1000 * ((n) - 1))
#define PN_EST_PORT_EN      (1u << 17)
#define EST_FETCH(n, j)     (0x32000 + 0x200 * ((n) - 1) + 4 * (j))

static void est_send(QTestState *qts, int fd, unsigned pa, unsigned pri,
                     uint32_t *rx)
{
    wr(qts, CPSW9G, PN_PORT_VLAN(pa), SW_VID | (pri << 13));
    sock_send_to(fd, 0x99, pa);
    wait_stat(qts, CPSW9G, STATS(pa) + ST_RXGOOD, ++*rx);
}

static void test_est_gate(void)
{
    g_autoptr(GString) nics = g_string_new(NICS);
    const unsigned pa = 5, pb = 6;
    uint64_t b = CPSW9G;
    uint32_t rx = 0;
    int sa[2], sb[2];
    QTestState *qts;

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sa), ==, 0);
    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sb), ==, 0);
    for (int n = 1; n <= 4; n++) {
        g_string_append_printf(nics, " -nic user,id=c9p%d", n);
    }
    g_string_append_printf(nics, " -nic socket,id=c9p5,fd=%d"
                           " -nic socket,id=c9p6,fd=%d", sa[1], sb[1]);
    qts = start(nics->str);
    close(sa[1]);
    close(sb[1]);
    switch_setup(qts, pa, pb);

    wr(qts, b, EST_FETCH(pb, 0), (1000 << 8) | 0x01);
    wr(qts, b, EST_FETCH(pb, 1), (1000 << 8) | 0x02);
    wr(qts, b, EST_FETCH(pb, 2), 0);
    wr(qts, b, PN_CONTROL(pb), PN_EST_PORT_EN);
    wr(qts, b, NU_CONTROL, rd(qts, b, NU_CONTROL) | NU_CTL_EST_EN);

    /* t = 0: priority 1 is closed, the frame waits; priority 0 passes */
    est_send(qts, sa[0], pa, 1, &rx);
    g_assert_false(sock_got(sb[0], 0x99, pa, 200));
    g_assert_cmphex(rd(qts, b, PN_FIFO_STATUS(pb)) & 0xff, ==, 0x02);
    est_send(qts, sa[0], pa, 0, &rx);
    g_assert_true(sock_got(sb[0], 0x99, pa, 5000));
    g_assert_false(sock_got(sb[0], 0x99, pa, 100));
    /* 7.992 us: still closed; 8 us: priority 1 opens, the frame goes */
    qtest_clock_step(qts, 7992);
    g_assert_false(sock_got(sb[0], 0x99, pa, 100));
    qtest_clock_step(qts, 8);
    g_assert_true(sock_got(sb[0], 0x99, pa, 5000));
    g_assert_cmphex(rd(qts, b, PN_FIFO_STATUS(pb)) & 0xff, ==, 0);
    /* t = 8 us: now priority 0 waits for the next cycle at 16 us */
    est_send(qts, sa[0], pa, 0, &rx);
    g_assert_false(sock_got(sb[0], 0x99, pa, 200));
    g_assert_cmphex(rd(qts, b, PN_FIFO_STATUS(pb)) & 0xff, ==, 0x01);
    est_send(qts, sa[0], pa, 1, &rx);
    g_assert_true(sock_got(sb[0], 0x99, pa, 5000));
    qtest_clock_step(qts, 8000);
    g_assert_true(sock_got(sb[0], 0x99, pa, 5000));
    /* priority 2 is never allowed: held until EST_ENABLE goes off */
    est_send(qts, sa[0], pa, 2, &rx);
    qtest_clock_step(qts, 32000);
    g_assert_false(sock_got(sb[0], 0x99, pa, 200));
    g_assert_cmphex(rd(qts, b, PN_FIFO_STATUS(pb)) & 0xff, ==, 0x04);
    wr(qts, b, NU_CONTROL, rd(qts, b, NU_CONTROL) & ~NU_CTL_EST_EN);
    g_assert_true(sock_got(sb[0], 0x99, pa, 5000));
    g_assert_cmphex(rd(qts, b, PN_FIFO_STATUS(pb)) & 0xff, ==, 0);

    qtest_quit(qts);
    close(sa[0]);
    close(sb[0]);
}

/*
 * Transmit queues and EST fill of CPSW9G port 6, frames
 * from port 5 (the ports, VLAN and switch as in test_est_gate). Each
 * frame from port 5 carries the source MAC 02:00:00:00:00:@src and the
 * switch priority of port 5's PORT_VLAN PRI, so the order frames leave
 * port 6 in is seen.
 */
#define Q_EST_CONTROL(n)    (0x22060 + 0x1000 * ((n) - 1))
#define Q_PRI_CIR(n, j)     (0x22140 + 0x1000 * ((n) - 1) + 4 * (j))
#define Q_EST_FILL_EN       (1u << 8)

static QTestState *q_start(int *sa, int *sb, unsigned pa, unsigned pb)
{
    g_autoptr(GString) nics = g_string_new(NICS);
    QTestState *qts;

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sa), ==, 0);
    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sb), ==, 0);
    for (int n = 1; n <= 4; n++) {
        g_string_append_printf(nics, " -nic user,id=c9p%d", n);
    }
    g_string_append_printf(nics, " -nic socket,id=c9p5,fd=%d"
                           " -nic socket,id=c9p6,fd=%d", sa[1], sb[1]);
    qts = start(nics->str);
    close(sa[1]);
    close(sb[1]);
    switch_setup(qts, pa, pb);
    return qts;
}

static void q_end(QTestState *qts, int *sa, int *sb)
{
    qtest_quit(qts);
    close(sa[0]);
    close(sb[0]);
}

/* A frame from source MAC @src into port @pa with switch priority @pri */
static void q_send(QTestState *qts, int fd, unsigned pa, unsigned pri,
                   unsigned src, uint32_t *rx)
{
    wr(qts, CPSW9G, PN_PORT_VLAN(pa), SW_VID | (pri << 13));
    sock_send_to(fd, 0x99, src);
    wait_stat(qts, CPSW9G, STATS(pa) + ST_RXGOOD, ++*rx);
}

/* EST on port @pb with the fetch list @cmd (ending with a zero word) */
static void q_est(QTestState *qts, unsigned pb, const uint32_t *cmd)
{
    uint64_t b = CPSW9G;

    wr(qts, b, NU_CONTROL, rd(qts, b, NU_CONTROL) & ~NU_CTL_EST_EN);
    for (unsigned j = 0; ; j++) {
        wr(qts, b, EST_FETCH(pb, j), cmd[j]);
        if (!cmd[j]) {
            break;
        }
    }
    wr(qts, b, PN_CONTROL(pb), PN_EST_PORT_EN);
    wr(qts, b, NU_CONTROL, rd(qts, b, NU_CONTROL) | NU_CTL_EST_EN);
}

/*
 * TRM SPRUJ52E 12.2.2.3.6.5 (eight transmit queues, 7 the highest) and
 * 12.2.2.3.6.6: frames waiting in port 6's queues leave in strict
 * priority order, arrival order within a queue (FIFO_STATUS
 * TX_PRI_ACTIVE shows the queues holding frames); a rate-limited
 * priority (12.2.2.3.6.6.2, the Qav shaping of 12.2.2.3.6.9.2) holds
 * only its own queue: a lower priority goes past it.
 */
static void test_tx_queue_order(void)
{
    const unsigned pa = 5, pb = 6;
    static const uint32_t closed_open[] = {
        1000 << 8, (1000 << 8) | 0xff, 0
    };
    uint64_t b = CPSW9G;
    uint32_t rx = 0;
    int sa[2], sb[2];
    QTestState *qts = q_start(sa, sb, pa, pb);

    /* 0-8 us nothing may go, 8-16 us everything */
    q_est(qts, pb, closed_open);
    q_send(qts, sa[0], pa, 0, 0x10, &rx);
    q_send(qts, sa[0], pa, 7, 0x11, &rx);
    q_send(qts, sa[0], pa, 3, 0x12, &rx);
    q_send(qts, sa[0], pa, 0, 0x13, &rx);
    g_assert_false(sock_got(sb[0], 0x99, 0x10, 200));
    g_assert_cmphex(rd(qts, b, PN_FIFO_STATUS(pb)) & 0xff, ==, 0x89);
    qtest_clock_step(qts, 8000);
    g_assert_true(sock_got(sb[0], 0x99, 0x11, 5000));
    g_assert_true(sock_got(sb[0], 0x99, 0x12, 5000));
    g_assert_true(sock_got(sb[0], 0x99, 0x10, 5000));
    g_assert_true(sock_got(sb[0], 0x99, 0x13, 5000));
    g_assert_cmphex(rd(qts, b, PN_FIFO_STATUS(pb)) & 0xff, ==, 0);

    /* EST off; priority 7 at 0.5 Mbit/s (CIR 82, CPPI_ICLK 200 MHz) */
    wr(qts, b, NU_CONTROL, rd(qts, b, NU_CONTROL) & ~NU_CTL_EST_EN);
    wr(qts, b, Q_PRI_CIR(pb, 7), 82);
    q_send(qts, sa[0], pa, 7, 0x20, &rx);
    g_assert_true(sock_got(sb[0], 0x99, 0x20, 5000));
    q_send(qts, sa[0], pa, 7, 0x21, &rx);           /* waits 1344 us */
    q_send(qts, sa[0], pa, 0, 0x22, &rx);
    g_assert_true(sock_got(sb[0], 0x99, 0x22, 5000));
    g_assert_cmphex(rd(qts, b, PN_FIFO_STATUS(pb)) & 0xff, ==, 0x80);
    qtest_clock_step(qts, 1300000);
    g_assert_false(sock_got(sb[0], 0x99, 0x21, 100));
    qtest_clock_step(qts, 44000);
    g_assert_true(sock_got(sb[0], 0x99, 0x21, 5000));
    q_end(qts, sa, sb);
}

/*
 * EST packet fill (TRM SPRUJ52E 12.2.2.3.6.8.5): fetch list priority 0
 * for 8 us, a zero allow for 8 us, priority 7 for 8 us (a 24 us cycle,
 * 1000 clocks of 8 ns each). In the zero-allow fetch a priority-0 frame
 * waits for the next cycle without EST_FILL_EN; with it, it goes when it
 * fits (72 bytes on the wire: 576 ns) with EST_FILL_MARGIN clocks to
 * spare before the next fetch; priority 7 (not in the previous allow)
 * never fills.
 */
static void test_est_fill(void)
{
    const unsigned pa = 5, pb = 6;
    static const uint32_t list[] = {
        (1000 << 8) | 0x01, 1000 << 8, (1000 << 8) | 0x80, 0
    };
    uint64_t b = CPSW9G;
    uint32_t rx = 0;
    int sa[2], sb[2];
    QTestState *qts = q_start(sa, sb, pa, pb);

    q_est(qts, pb, list);                           /* t = 0 */
    /* no fill: at 8 us priority 0 waits for the cycle at 24 us */
    qtest_clock_step(qts, 8000);
    q_send(qts, sa[0], pa, 0, 0x30, &rx);
    g_assert_false(sock_got(sb[0], 0x99, 0x30, 200));
    qtest_clock_step(qts, 15992);
    g_assert_false(sock_got(sb[0], 0x99, 0x30, 100));
    qtest_clock_step(qts, 8);
    g_assert_true(sock_got(sb[0], 0x99, 0x30, 5000));

    /* fill: at 32 us priority 0 goes at once, priority 7 waits to 40 us */
    wr(qts, b, Q_EST_CONTROL(pb), Q_EST_FILL_EN);
    g_assert_cmphex(rd(qts, b, Q_EST_CONTROL(pb)), ==, Q_EST_FILL_EN);
    qtest_clock_step(qts, 8000);
    q_send(qts, sa[0], pa, 0, 0x31, &rx);
    g_assert_true(sock_got(sb[0], 0x99, 0x31, 5000));
    q_send(qts, sa[0], pa, 7, 0x32, &rx);
    g_assert_false(sock_got(sb[0], 0x99, 0x32, 200));
    qtest_clock_step(qts, 8000);
    g_assert_true(sock_got(sb[0], 0x99, 0x32, 5000));

    /* a margin of 990 clocks: 72 + 990 > 1000, no fill at 56 us */
    wr(qts, b, Q_EST_CONTROL(pb), Q_EST_FILL_EN | (990 << 16));
    qtest_clock_step(qts, 16000);
    q_send(qts, sa[0], pa, 0, 0x33, &rx);
    g_assert_false(sock_got(sb[0], 0x99, 0x33, 200));
    qtest_clock_step(qts, 16000);                   /* cycle at 72 us */
    g_assert_true(sock_got(sb[0], 0x99, 0x33, 5000));
    /* margin 920: 72 + 920 <= 1000, fills at the fetch's start (80 us) */
    wr(qts, b, Q_EST_CONTROL(pb), Q_EST_FILL_EN | (920 << 16));
    qtest_clock_step(qts, 8000);
    q_send(qts, sa[0], pa, 0, 0x34, &rx);
    g_assert_true(sock_got(sb[0], 0x99, 0x34, 5000));
    /* margin 0, 400 ns (50 clocks) left at 87.6 us: no fill */
    wr(qts, b, Q_EST_CONTROL(pb), Q_EST_FILL_EN);
    qtest_clock_step(qts, 7600);
    q_send(qts, sa[0], pa, 0, 0x35, &rx);
    g_assert_false(sock_got(sb[0], 0x99, 0x35, 200));
    qtest_clock_step(qts, 8400);                    /* 96 us */
    g_assert_true(sock_got(sb[0], 0x99, 0x35, 5000));
    q_end(qts, sa, sb);
}

/* Frames read from @fd within @ms, discarded. */
static unsigned sock_drain(int fd, int ms)
{
    int64_t end = g_get_monotonic_time() + ms * 1000;
    uint8_t buf[65536];
    size_t bytes = 0;
    int64_t now;

    while ((now = g_get_monotonic_time()) < end) {
        struct pollfd pfd = { .fd = fd, .events = POLLIN };
        ssize_t n;

        if (poll(&pfd, 1, (end - now) / 1000 + 1) != 1) {
            break;
        }
        n = read(fd, buf, sizeof(buf));
        if (n <= 0) {
            break;
        }
        bytes += n;
    }
    return bytes / (4 + 60);
}

/*
 * CPSW9G ports 5 and 6 on one QEMU hub, flooding,
 * no STP. A broadcast from a third hub port goes round between them for
 * ever. Before the forwarding budget it did so inside one
 * qemu_net_queue_flush() loop: the frame each port forwarded re-entered
 * the other port's queue while it was delivering, so the flush never
 * emptied it and QEMU's main loop never ran again (measured: 100 % of a
 * host CPU, a qtest read not answered for 88 s, SIGTERM ignored).
 * Now the loop still floods (port 5's RXGOODFRAMES keeps rising, port 7
 * sees the frames, the budget holds frames back: x-fwd-held), while
 * qtest reads are answered and qtest_quit()'s SIGTERM ends QEMU.
 */
#define CPSW9G_PATH         "/machine/soc/main_cpsw0"
#define ST_RXGOOD           0x00

static uint32_t fwd_held(QTestState *qts)
{
    QDict *r = qtest_qmp(qts, "{'execute': 'qom-get', 'arguments': "
                         "{'path': '" CPSW9G_PATH "', "
                         "'property': 'x-fwd-held'}}");
    uint32_t v;

    g_assert_true(qdict_haskey(r, "return"));
    v = qdict_get_int(r, "return");
    qobject_unref(r);
    return v;
}

static void test_hub_loop(void)
{
    g_autoptr(GString) nics = g_string_new(NICS);
    const unsigned pa = 5, pc = 7;
    uint32_t rx0, rx1, rx2, held0, held1;
    int64_t t, worst = 0;
    int inj[2], obs[2];
    unsigned n1, n2;
    QTestState *qts;

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, inj), ==, 0);
    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, obs), ==, 0);
    for (int n = 1; n <= 4; n++) {
        g_string_append_printf(nics, " -nic user,id=c9p%d", n);
    }
    g_string_append_printf(nics, " -nic hubport,hubid=0,id=c9p5"
                           " -nic hubport,hubid=0,id=c9p6"
                           " -nic socket,id=c9p7,fd=%d"
                           " -netdev socket,id=inj,fd=%d"
                           " -netdev hubport,id=hinj,hubid=0,netdev=inj",
                           obs[1], inj[1]);
    qts = start(nics->str);
    close(inj[1]);
    close(obs[1]);
    switch_setup(qts, pa, pc);
    g_assert_cmpuint(fwd_held(qts), ==, 0);

    sock_send_to(inj[0], 0xff, 0x42);
    n1 = sock_drain(obs[0], 500);
    rx0 = rd(qts, CPSW9G, STATS(pa) + ST_RXGOOD);
    held0 = fwd_held(qts);
    /* 200 reads while it floods, each answered in bounded time */
    for (int i = 0; i < 200; i++) {
        t = g_get_monotonic_time();
        rx1 = rd(qts, CPSW9G, STATS(pa) + ST_RXGOOD);
        worst = MAX(worst, g_get_monotonic_time() - t);
    }
    n2 = sock_drain(obs[0], 500);
    rx2 = rd(qts, CPSW9G, STATS(pa) + ST_RXGOOD);
    held1 = fwd_held(qts);
    g_test_message("hub loop: %u frames on port 7 in the first 0.5 s, %u in "
                   "a later 0.5 s; port 5 RXGOODFRAMES %u, %u, %u; "
                   "x-fwd-held %u, %u; slowest of 200 reads %" PRId64 " us",
                   n1, n2, rx0, rx1, rx2, held0, held1, worst);
    g_assert_cmpuint(worst, <, 2 * G_USEC_PER_SEC);
    /* the loop is modelled: it keeps going, not dropped */
    g_assert_cmpuint(rx0, >=, 100);
    g_assert_cmpuint(rx2, >, rx1);
    g_assert_cmpuint(rx1, >, rx0);
    g_assert_cmpuint(n2, >=, 100);
    g_assert_cmpuint(held1, >, held0);
    g_assert_cmpuint(held0, >, 0);

    /* SIGTERM and wait: QEMU's main loop runs, so this ends it */
    qtest_quit(qts);
    close(inj[0]);
    close(obs[0]);
}

/* Port n's SGMII block at SS + 0x100 n; MAC_CONTROL's XGMII bits kept. */
#define SGMII(n)            (0x100 * (n))

/*
 * The SerDes lanes up, as TI's sequences leave them (phy-j721e-wiz.c,
 * csl_serdes3.c): WIZ LANECTL0-3 P_ENABLE, then SERDES_RST PHY_RESET_N.
 * At the lane function selects' resets SERDES1 drives Q/SGMII lanes 1-4,
 * SERDES2 lanes 5-8 (TRM table 12-196): CPSGMII STATUS LOCK needs them.
 */
static void serdes_up(QTestState *qts, uint64_t serdes)
{
    for (int l = 0; l < 4; l++) {
        qtest_writel(qts, serdes + 0x480 + 0x40 * l, 1u << 31);
    }
    qtest_writel(qts, serdes + 0x40c, 1u << 31);
}
#define SERDES1             0x05070000ULL
#define SERDES2             0x05020000ULL

static void test_sgmii(void)
{
    g_autoptr(GString) a = g_string_new(NICS);
    QTestState *qts;
    uint64_t b = CPSW9G;

    for (int n = 1; n <= 8; n++) {
        g_string_append_printf(a, " -nic user,id=c9p%d", n);
    }
    qts = start(a->str);
    /* no SerDes lane up yet: no lock, no link */
    for (int n = 1; n <= 8; n++) {
        g_assert_cmphex(rd(qts, b, SGMII(n) + 0x14), ==, 0);
    }
    serdes_up(qts, SERDES2);
    /* the EVM's modes: ports 1-4 rgmii (no lane), 5-8 qsgmii (link up) */
    for (int n = 1; n <= 8; n++) {
        g_assert_cmphex(rd(qts, b, SGMII(n)), ==, 0x4ec21102);
        g_assert_cmphex(rd(qts, b, SGMII(n) + 0x10), ==, 0);
        g_assert_cmphex(rd(qts, b, SGMII(n) + 0x14), ==, n <= 4 ? 0 : 0x11);
    }
    /* mac_config for SGMII: ADVERTISE_SGMII, then MR_AN_ENABLE */
    wr(qts, b, SGMII(5) + 0x18, 0x0001);
    wr(qts, b, SGMII(5) + 0x10, 1);
    g_assert_cmphex(rd(qts, b, SGMII(5) + 0x18), ==, 1);
    g_assert_cmphex(rd(qts, b, SGMII(5) + 0x10), ==, 1);
    g_assert_cmphex(rd(qts, b, SGMII(5) + 0x14), ==, 0x15);
    g_assert_cmphex(rd(qts, b, SGMII(6) + 0x10), ==, 0);
    /*
     * MR_LP_ADV_ABILITY: the PHY's SGMII word after auto-negotiation
     * (1000 Mb/s full duplex, acknowledge, link), 0 without MR_AN_ENABLE
     */
    g_assert_cmphex(rd(qts, b, SGMII(5) + 0x20), ==, 0xd801);
    g_assert_cmphex(rd(qts, b, SGMII(6) + 0x20), ==, 0);
    /* MR_AN_RESTART is done at once; SOFT_RESET resets the block */
    wr(qts, b, SGMII(5) + 0x10, 3);
    g_assert_cmphex(rd(qts, b, SGMII(5) + 0x10), ==, 1);
    wr(qts, b, SGMII(5) + 0x04, 1);
    g_assert_cmphex(rd(qts, b, SGMII(5) + 0x04), ==, 0);
    g_assert_cmphex(rd(qts, b, SGMII(5) + 0x10), ==, 0);
    g_assert_cmphex(rd(qts, b, SGMII(5) + 0x18), ==, 0);
    g_assert_cmphex(rd(qts, b, SGMII(5) + 0x20), ==, 0);
    /*
     * USXGMII's XGIG | XGMII_EN read back on ports 1-2 only (sheet 70:
     * ETH_MAC_0/1 have them, the other ports reserved); EXT_EN on all
     */
    wr(qts, b, PN_MAC_CONTROL(5), MAC_UP | 1u << 8 | 1u << 13 | 1u << 18);
    g_assert_cmphex(rd(qts, b, PN_MAC_CONTROL(5)), ==, MAC_UP | 1u << 18);
    wr(qts, b, PN_MAC_CONTROL(2), MAC_UP | 1u << 8 | 1u << 13 | 1u << 18);
    g_assert_cmphex(rd(qts, b, PN_MAC_CONTROL(2)), ==,
                    MAC_UP | 1u << 8 | 1u << 13 | 1u << 18);
    qtest_quit(qts);
}

/*
 * Port modes by machine property: port 1 sgmii with a base-t PHY, port 2
 * usxgmii with a c45-multigig PHY, port 3 a fixed link at 2500 on usxgmii.
 * SGMII STATUS follows the PHY's link in SerDes modes, LOCK the SerDes.
 */
static void test_port_mode(void)
{
    g_autoptr(GString) a = g_string_new(NICS);
    QTestState *qts;
    uint64_t b = CPSW9G;

    for (int n = 1; n <= 8; n++) {
        g_string_append_printf(a, " -nic user,id=c9p%d", n);
    }
    g_string_append(a, " -machine cpsw9g-port1-phy=base-t,"
                    "cpsw9g-port1-phy-addr=1,cpsw9g-port1-mode=sgmii,"
                    "cpsw9g-port2-phy=c45-multigig,cpsw9g-port2-phy-addr=2,"
                    "cpsw9g-port2-mode=usxgmii,"
                    "cpsw9g-port3-phy=none,cpsw9g-port3-speed=2500,"
                    "cpsw9g-port3-mode=usxgmii,mcu-cpsw-port1-mode=rmii");
    qts = start(a->str);
    serdes_up(qts, SERDES1);
    serdes_up(qts, SERDES2);
    /* mac_config for SGMII, then MR_AN_ENABLE: link, AN complete, lock */
    wr(qts, b, SGMII(1) + 0x18, 0x0001);
    g_assert_cmphex(rd(qts, b, SGMII(1) + 0x14), ==, 0x11);
    wr(qts, b, SGMII(1) + 0x10, 1);
    g_assert_cmphex(rd(qts, b, SGMII(1) + 0x14), ==, 0x15);
    /* the PHY's link down: the SerDes lane keeps its lock */
    set_link(qts, "c9p1", false);
    g_assert_cmphex(rd(qts, b, SGMII(1) + 0x14), ==, 0x10);
    set_link(qts, "c9p1", true);
    g_assert_cmphex(rd(qts, b, SGMII(1) + 0x14), ==, 0x15);
    /* Linux's link up for SGMII (EXT_EN) and USXGMII (XGIG | XGMII_EN) */
    wr(qts, b, PN_MAC_CONTROL(1), MAC_UP | 1u << 18);
    wr(qts, b, PN_MAC_CONTROL(2), MAC_UP | 1u << 8 | 1u << 13);
    g_assert_cmphex(rd(qts, b, SGMII(2) + 0x14), ==, 0x11);
    g_assert_cmphex(rd(qts, b, SGMII(3) + 0x14), ==, 0x11);
    set_link(qts, "c9p3", false);
    g_assert_cmphex(rd(qts, b, SGMII(3) + 0x14), ==, 0x10);
    /* port 4 stays rgmii, port 5 qsgmii */
    g_assert_cmphex(rd(qts, b, SGMII(4) + 0x14), ==, 0);
    g_assert_cmphex(rd(qts, b, SGMII(5) + 0x14), ==, 0x11);
    qtest_quit(qts);
}

/*
 * The CPSW2Gs' port 1 interface is chosen by the CTRL_MMR MODE_SEL (TRM
 * SPRUJ52E 12.2.1.2.2.1; sheet 76 MCU_ENET_CTRL 0x40F04040 reset 1h RMII,
 * CPSW2_ENET1_CTRL 0x00104034 reset 2h RGMII; 1 RMII, 2 RGMII, 0 and 3
 * not supported). RGMII_STATUS (SS + 48h) shows the RGMII PHY's in-band
 * link, 1000 Mb/s full duplex (0xd), only while RGMII is selected: the
 * MCU port at its reset (RMII) reads 0 though the board's PHY has link,
 * 0xd once phy-gmii-sel writes 2, 0 again on RMII or a reserved value;
 * CPSW1 at its reset (RGMII) reads 0xd. RGMII_ID_MODE (bit 4) changes
 * nothing here.
 */
#define MCU_ENET_CTRL       0x40f04040ULL
#define CPSW2_ENET1_CTRL    0x00104034ULL

static void test_cpsw2g_mode_sel(void)
{
    /* a base-t PHY on the MCU port: link at once, as CPSW1's */
    QTestState *qts = start(NICS " -machine mcu-cpsw-port1-phy=base-t,"
                            "mcu-cpsw-port1-phy-addr=0");
    static const struct {
        uint64_t base, ctrl;
        uint32_t reset;
    } c[] = {
        { MCU_CPSW, MCU_ENET_CTRL, 1 },
        { MAIN_CPSW1, CPSW2_ENET1_CTRL, 2 },
    };

    /* partition 1 of both CTRL_MMRs unlocked (LOCK1_KICK0/1), as Linux */
    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        uint64_t p1 = (c[i].ctrl & ~0x3fffULL) + 0x1008;

        qtest_writel(qts, p1, 0x68ef3490);
        qtest_writel(qts, p1 + 4, 0xd172bc5a);
    }
    for (int i = 0; i < ARRAY_SIZE(c); i++) {
        uint64_t b = c[i].base;

        if (b == MCU_CPSW && !have_mcu_cpsw(qts)) {
            continue;
        }
        g_assert_cmphex(qtest_readl(qts, c[i].ctrl), ==, c[i].reset);
        g_assert_cmphex(rd(qts, b, 0x00048), ==, c[i].reset == 2 ? 0xd : 0);
        qtest_writel(qts, c[i].ctrl, 2);                /* RGMII */
        g_assert_cmphex(qtest_readl(qts, c[i].ctrl), ==, 2);
        g_assert_cmphex(rd(qts, b, 0x00048), ==, 0xd);
        qtest_writel(qts, c[i].ctrl, 0x12);             /* no private delay */
        g_assert_cmphex(rd(qts, b, 0x00048), ==, 0xd);
        qtest_writel(qts, c[i].ctrl, 1);                /* RMII */
        g_assert_cmphex(rd(qts, b, 0x00048), ==, 0);
        for (uint32_t v = 0; v <= 3; v += 3) {          /* not supported */
            qtest_writel(qts, c[i].ctrl, v);
            g_assert_cmphex(qtest_readl(qts, c[i].ctrl), ==, v);
            g_assert_cmphex(rd(qts, b, 0x00048), ==, 0);
        }
        qtest_writel(qts, c[i].ctrl, 2);
        g_assert_cmphex(rd(qts, b, 0x00048), ==, 0xd);
        /* the other 2G's select does not move this one */
        qtest_writel(qts, c[1 - i].ctrl, 1);
        g_assert_cmphex(rd(qts, b, 0x00048), ==, 0xd);
        qtest_writel(qts, c[1 - i].ctrl, c[1 - i].reset);
    }
    /* link down with RGMII selected: 0 */
    set_link(qts, "mainnet", false);
    g_assert_cmphex(rd(qts, MAIN_CPSW1, 0x00048), ==, 0);
    qtest_quit(qts);
}

/* A bad port mode stops QEMU with a message naming the property. */
static void check_bad_mode(const char *props, const char *msg)
{
    g_autofree char *m = g_strdup_printf("j784s4-evm,%s", props);
    const char *argv[] = {
        getenv("QTEST_QEMU_BINARY"), "-machine", m, "-display", "none",
        "-nodefaults", "-S", NULL,
    };
    g_autofree char *out = NULL, *err = NULL;
    g_autoptr(GError) gerr = NULL;
    int status;

    g_assert(argv[0]);
    g_assert(g_spawn_sync(NULL, (char **)argv, NULL, G_SPAWN_DEFAULT, NULL,
                          NULL, &out, &err, &status, &gerr));
    g_assert_true(WIFEXITED(status) && WEXITSTATUS(status) != 0);
    if (!strstr(err, msg)) {
        g_printerr("stderr: %s\n", err);
    }
    g_assert_nonnull(strstr(err, msg));
}

static void test_port_mode_bad(void)
{
    check_bad_mode("cpsw9g-port5-mode=xaui",
                   "cpsw9g-port5-mode: 'xaui' is not a port mode");
    check_bad_mode("mcu-cpsw-port1-mode=sgmii",
                   "mcu-cpsw-port1-mode: 'sgmii' is not a port mode of "
                   "mcu-cpsw");
    check_bad_mode("cpsw9g-port3-phy=none,cpsw9g-port3-speed=2500",
                   "port 3: a fixed link at 2500 Mb/s needs port mode "
                   "usxgmii, not rgmii");
}

static void test_cpts(void)
{
    QTestState *qts = start(NICS);
    uint64_t b = MAIN_CPSW1;
    uint64_t t1, t2;

    g_assert_cmphex(rd(qts, b, CPTS_INTSTAT_RAW), ==, 0);
    /* no events while CPTS_EN is 0 */
    wr(qts, b, CPTS_TS_PUSH, 1);
    g_assert_cmphex(rd(qts, b, CPTS_INTSTAT_RAW), ==, 0);
    /* as Linux's am65-cpts: 250 MHz RCLK, ADD_VAL 3, CPTS_EN | 64-bit */
    wr(qts, b, CPTS_TS_ADD_VAL, 3);
    wr(qts, b, CPTS_CONTROL, 0x25);
    wr(qts, b, CPTS_TS_PUSH, 1);
    g_assert_cmphex(rd(qts, b, CPTS_INTSTAT_RAW), ==, 1);
    g_assert_cmphex(rd(qts, b, CPTS_EVENT_1) >> 20 & 0xf, ==, 0);  /* push */
    t1 = rd(qts, b, CPTS_EVENT_0) |
         (uint64_t)rd(qts, b, CPTS_EVENT_3) << 32;
    wr(qts, b, CPTS_EVENT_POP, 1);
    g_assert_cmphex(rd(qts, b, CPTS_INTSTAT_RAW), ==, 0);
    qtest_clock_step(qts, 1000000);
    wr(qts, b, CPTS_TS_PUSH, 1);
    t2 = rd(qts, b, CPTS_EVENT_0) |
         (uint64_t)rd(qts, b, CPTS_EVENT_3) << 32;
    g_assert_cmpuint(t2 - t1, >=, 1000000);
    g_assert_cmpuint(t2 - t1, <=, 1000004);
    wr(qts, b, CPTS_EVENT_POP, 1);
    qtest_quit(qts);
}

/*
 * Write masks from the sheets' access column (sheet 69/70): read-only and
 * reserved bits keep their reset value; the SS registers of sheet 70 that
 * follow the link; MDIO user and link interrupts; the INTD.
 */
static void test_regs_masks(void)
{
    QTestState *qts = start(NICS);
    uint64_t b = MAIN_CPSW1;

    /*
     * per-port masks of the 9G (sheet 70 l.497, l.508): MAC_CONTROL
     * 0x03ffbdff on ETH_MAC_0/1, 0x01ff9cff on 2-7; INTERVLAN_OPX_POINTER
     * 5 bits on 0/1, 4 on 2-7
     */
    for (int n = 1; n <= 8; n++) {
        uint32_t pb = 0x22000 + 0x1000 * (n - 1);

        wr(qts, CPSW9G, pb + 0x330, 0xffffffff);
        g_assert_cmphex(rd(qts, CPSW9G, pb + 0x330), ==,
                        n <= 2 ? 0x03ffbdff : 0x01ff9cff);
        wr(qts, CPSW9G, pb + 0x330, 0);
        wr(qts, CPSW9G, pb + 0x3ac, 0xffffffff);
        g_assert_cmphex(rd(qts, CPSW9G, pb + 0x3ac), ==, n <= 2 ? 0x1f : 0xf);
    }

    /* masks: TX_PRI_MAP 0x77777777, MAC_PORT_CONFIG R, PAUSETIMER 15:0 */
    wr(qts, b, P1_TX_PRI_MAP, 0xffffffff);
    g_assert_cmphex(rd(qts, b, P1_TX_PRI_MAP), ==, 0x77777777);
    wr(qts, b, 0x223a8, 0);
    g_assert_cmphex(rd(qts, b, 0x223a8), ==, 0x204);
    wr(qts, b, 0x22340, 0xffffffff);
    g_assert_cmphex(rd(qts, b, 0x22340), ==, 0xffff);
    wr(qts, b, 0x00010, 0xff);                  /* SGMII_MODE: 1 bit */
    g_assert_cmphex(rd(qts, b, 0x00010), ==, 1);
    wr(qts, b, 0x20004, 0xffffffff);            /* NU CONTROL */
    g_assert_cmphex(rd(qts, b, 0x20004), ==, 0x8007efff);
    g_assert_cmphex(rd(qts, b, 0x00020), ==, 0); /* 9G only */
    /* RGMII_STATUS follows the link: 1000 Mb/s full duplex */
    g_assert_cmphex(rd(qts, b, 0x00048), ==, 0xd);
    set_link(qts, "mainnet", false);
    g_assert_cmphex(rd(qts, b, 0x00048), ==, 0);

    /* MDIO user interrupt, INTD status and enable */
    g_assert_cmphex(rd(qts, b, 0x01000), ==, 0x6690a200);
    wr(qts, b, MDIO_CONTROL, MDIO_ENABLE | 0xc7);
    wr(qts, b, MDIO + 0x28, 1);                 /* USERINTMASKSET */
    mdio_xfer(qts, b, false, 0, 2, 0);
    g_assert_cmphex(rd(qts, b, MDIO + 0x20), ==, 1);
    g_assert_cmphex(rd(qts, b, MDIO + 0x24), ==, 1);
    g_assert_cmphex(rd(qts, b, 0x01500), ==, 2);
    wr(qts, b, MDIO + 0x20, 1);
    g_assert_cmphex(rd(qts, b, MDIO + 0x24), ==, 0);
    g_assert_cmphex(rd(qts, b, 0x01500), ==, 0);
    wr(qts, b, 0x01100, 7);
    wr(qts, b, 0x01300, 2);
    g_assert_cmphex(rd(qts, b, 0x01100), ==, 5);
    /* link interrupt for the PHY at PHYADR_MON 0, LINKINT_ENABLE */
    wr(qts, b, MDIO + 0x84, 0x40);
    g_assert_cmphex(rd(qts, b, 0x00f84), ==, 0x40);
    /* LINKINTMASKSET: MASKED bit 0 needs it (sheets 69/70) */
    wr(qts, b, MDIO + 0x18, 1);
    rd(qts, b, MDIO_LINK);
    g_assert_cmphex(rd(qts, b, MDIO + 0x14), ==, 0);
    set_link(qts, "mainnet", true);
    g_assert_cmphex(rd(qts, b, MDIO + 0x10), ==, 1);
    g_assert_cmphex(rd(qts, b, MDIO + 0x14), ==, 1);
    g_assert_cmphex(rd(qts, b, 0x01500), ==, 2);
    wr(qts, b, MDIO + 0x14, 1);
    g_assert_cmphex(rd(qts, b, MDIO + 0x10), ==, 0);
    wr(qts, b, MDIO + 0x30, 0xff);              /* MANUAL_IF: 3 bits */
    g_assert_cmphex(rd(qts, b, MDIO + 0x30), ==, 7);
    qtest_quit(qts);

    /* the 9G's own SS registers and resets (sheet 70) */
    qts = start("");
    b = CPSW9G;
    g_assert_cmphex(rd(qts, b, 0x00010), ==, 0xff);
    g_assert_cmphex(rd(qts, b, 0x00020), ==, 0x002f0209);
    g_assert_cmphex(rd(qts, b, 0x00080), ==, 3);
    wr(qts, b, 0x00084, 0xffffffff);
    g_assert_cmphex(rd(qts, b, 0x00084), ==, 0x17);
    g_assert_cmphex(rd(qts, b, 0x00030), ==, 0); /* no backend: no link */
    g_assert_cmphex(rd(qts, b, 0x00078), ==, 0);
    /* MAC_PORT_CONFIG (sheet 70): 310h on ETH_MAC_0/1, 208h on 2-7 */
    g_assert_cmphex(rd(qts, b, 0x223a8), ==, 0x310);
    g_assert_cmphex(rd(qts, b, 0x233a8), ==, 0x310);
    g_assert_cmphex(rd(qts, b, 0x243a8), ==, 0x208);
    wr(qts, b, 0x223ac, 0xff);          /* ETH_MAC_0: 5 bits (l.508) */
    g_assert_cmphex(rd(qts, b, 0x223ac), ==, 0x1f);
    qtest_quit(qts);
}

/*
 * MDIO manual mode (TRM SPRUJ52E 12.2.1.2.5.5): MDIO frames bit-banged on
 * MANUAL_IF as TI Linux's davinci_mdio.c + mdio-bitbang.c drive them
 * (data set, MDC high, MDC low; a read samples after MDC low).
 */
#define MDIO_POLL           (MDIO + 0x34)
#define MDIO_MANUAL_IF      (MDIO + 0x30)
#define MAN_MDC             4u
#define MAN_OE              2u
#define MAN_PIN             1u

static void bb_send(QTestState *qts, uint64_t b, unsigned v)
{
    wr(qts, b, MDIO_MANUAL_IF, MAN_OE | v);
    wr(qts, b, MDIO_MANUAL_IF, MAN_OE | MAN_MDC | v);
    wr(qts, b, MDIO_MANUAL_IF, MAN_OE | v);
}

static unsigned bb_get(QTestState *qts, uint64_t b)
{
    wr(qts, b, MDIO_MANUAL_IF, MAN_MDC);
    wr(qts, b, MDIO_MANUAL_IF, 0);
    return rd(qts, b, MDIO_MANUAL_IF) & MAN_PIN;
}

static void bb_num(QTestState *qts, uint64_t b, uint32_t v, int n)
{
    for (int i = n - 1; i >= 0; i--) {
        bb_send(qts, b, (v >> i) & 1);
    }
}

/* st 1: clause 22 (op 2 read, 1 write); st 0: clause 45 */
static void bb_cmd(QTestState *qts, uint64_t b, unsigned st, unsigned op,
                   unsigned phy, unsigned reg)
{
    bb_num(qts, b, 0xffffffff, 32);
    bb_num(qts, b, (st << 12) | (op << 10) | (phy << 5) | reg, 14);
}

/* the read's TA and data; -1 when no PHY drove TA low */
static int bb_read_data(QTestState *qts, uint64_t b)
{
    uint32_t v = 0;
    unsigned ta;

    wr(qts, b, MDIO_MANUAL_IF, 0);      /* direction in */
    ta = bb_get(qts, b);
    for (int i = 0; i < 16; i++) {
        v = (v << 1) | bb_get(qts, b);
    }
    bb_get(qts, b);
    return ta ? -1 : (int)v;
}

static void bb_write_data(QTestState *qts, uint64_t b, uint16_t v)
{
    bb_num(qts, b, 2, 2);               /* TA 10 */
    bb_num(qts, b, v, 16);
    wr(qts, b, MDIO_MANUAL_IF, 0);
    bb_get(qts, b);
}

static void test_mdio_manual(void)
{
    QTestState *qts = start(NICS);
    uint64_t b = MAIN_CPSW1;
    uint16_t id1, anar;

    wr(qts, b, MDIO_CONTROL, MDIO_ENABLE | 0xff);
    id1 = phy_read(qts, b, 2);
    anar = phy_read(qts, b, 4);
    /* not in manual mode: MANUAL_IF is kept, the pin reads what was set */
    wr(qts, b, MDIO_MANUAL_IF, 7);
    g_assert_cmphex(rd(qts, b, MDIO_MANUAL_IF), ==, 7);
    wr(qts, b, MDIO_MANUAL_IF, 0);
    g_assert_cmphex(rd(qts, b, MDIO_MANUAL_IF), ==, 0);
    wr(qts, b, MDIO_POLL, 1u << 31);
    /* nothing drives the line: the pull-up */
    g_assert_cmphex(rd(qts, b, MDIO_MANUAL_IF), ==, MAN_PIN);
    /* clause 22 read of the DP83867 at 0 */
    bb_cmd(qts, b, 1, 2, 0, 2);
    g_assert_cmpint(bb_read_data(qts, b), ==, id1);
    bb_cmd(qts, b, 1, 2, 0, 4);
    g_assert_cmpint(bb_read_data(qts, b), ==, anar);
    /* no PHY at 31: TA stays high */
    bb_cmd(qts, b, 1, 2, 31, 2);
    g_assert_cmpint(bb_read_data(qts, b), ==, -1);
    /* a short preamble is no frame */
    bb_num(qts, b, 0xffff, 16);
    bb_num(qts, b, (1 << 12) | (2 << 10) | 2, 14);
    g_assert_cmpint(bb_read_data(qts, b), ==, -1);
    /* clause 22 write, seen by the state machine's read */
    bb_cmd(qts, b, 1, 1, 0, 4);
    bb_write_data(qts, b, 0x0061);
    wr(qts, b, MDIO_POLL, 0);
    g_assert_cmphex(phy_read(qts, b, 4), ==, 0x0061);
    qtest_quit(qts);

    /* clause 45 frames to a clause 45 PHY on the 9G */
    qts = start(NICS " -nic user,id=c9p1 -machine "
                "cpsw9g-port1-phy=c45-multigig,cpsw9g-port1-phy-addr=1,"
                "cpsw9g-port1-phy-id=0x01020304,"
                "cpsw9g-port1-phy-pma-id=0x0a0b0c0d");
    b = CPSW9G;
    wr(qts, b, MDIO_POLL, 1u << 31);
    bb_cmd(qts, b, 0, 0, 1, 1);         /* address: PMA/PMD reg 2 */
    bb_write_data(qts, b, 2);
    bb_cmd(qts, b, 0, 2, 1, 1);         /* read, post-increment */
    g_assert_cmpint(bb_read_data(qts, b), ==, 0x0a0b);
    bb_cmd(qts, b, 0, 3, 1, 1);         /* read reg 3 */
    g_assert_cmpint(bb_read_data(qts, b), ==, 0x0c0d);
    bb_cmd(qts, b, 0, 3, 5, 1);         /* no PHY at 5 */
    g_assert_cmpint(bb_read_data(qts, b), ==, -1);
    qtest_quit(qts);
}

/*
 * STAT_PEND (TRM 12.2.2.3.5.2, 12.2.1.2.5.2): a counter at 0x80000000 or
 * more asserts it (INTD STATUS bit 2), with STAT_PORT_EN or without; a
 * write decrementing it below clears it; the 8-bit Tx memory protect
 * error count (0x17c) asserts it when non-zero on a port whose statistics
 * are enabled. ALE_STAT_DIAG counts the
 * selected ALE statistic for each frame received on the selected port.
 */
#define INTD_STATUS         0x01500

static void test_stat_pend_diag(void)
{
    uint64_t b = MAIN_CPSW1;
    QTestState *qts;
    int sv[2];

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
    qts = qtest_initf("-machine j784s4-evm -nic user,id=mcunet "
                      "-nic socket,id=mainnet,fd=%d", sv[1]);
    close(sv[1]);
    g_assert_cmphex(rd(qts, b, INTD_STATUS) & 4, ==, 0);
    wr(qts, b, STATS1 + 0x30, 0x80000000);  /* direct write, disabled */
    g_assert_cmphex(rd(qts, b, INTD_STATUS) & 4, ==, 4);
    wr(qts, b, NU_STAT_PORT_EN, 2);
    g_assert_cmphex(rd(qts, b, INTD_STATUS) & 4, ==, 4);
    wr(qts, b, STATS1 + 0x30, 1);           /* decrement below */
    g_assert_cmphex(rd(qts, b, STATS1 + 0x30), ==, 0x7fffffff);
    g_assert_cmphex(rd(qts, b, INTD_STATUS) & 4, ==, 0);
    wr(qts, b, NU_STAT_PORT_EN, 0);
    wr(qts, b, STATS1 + 0x17c, 1);
    g_assert_cmphex(rd(qts, b, INTD_STATUS) & 4, ==, 0);
    wr(qts, b, NU_STAT_PORT_EN, 2);
    g_assert_cmphex(rd(qts, b, INTD_STATUS) & 4, ==, 4);
    wr(qts, b, STATS1 + 0x17c, 1);
    g_assert_cmphex(rd(qts, b, INTD_STATUS) & 4, ==, 0);

    /* STAT_DIAG 13 (blocked address drop, 0x9c) on port 1 */
    g_assert_cmphex(rd(qts, b, 0x3e0b8), ==, 0);
    wr(qts, b, 0x3e0b8, 0xffffffff);
    g_assert_cmphex(rd(qts, b, 0x3e0b8), ==, 0x810f);
    wr(qts, b, 0x3e0b8, 0x010d);
    wr(qts, b, NU_STAT_PORT_EN, 3);
    wr(qts, b, P1_MAC_CONTROL, MAC_UP);
    wr(qts, b, ALE_CONTROL, ALE_CTL_ENABLE);
    sock_send_frame(sv[0], 100);
    wait_stat(qts, b, STATS1 + ST_RXGOOD, 1);
    g_assert_cmpuint(rd(qts, b, STATS1 + 0x9c), ==, 1);
    g_assert_cmpuint(rd(qts, b, STATS0 + 0x9c), ==, 0);
    wr(qts, b, 0x3e0b8, 0);
    sock_send_frame(sv[0], 100);
    wait_stat(qts, b, STATS1 + ST_RXGOOD, 2);
    g_assert_cmpuint(rd(qts, b, STATS1 + 0x9c), ==, 1);
    /*
     * port 1 is not forwarding (ALE port state 0): both dropped with no
     * port (ALE_DROP, PORTMASK_DROP), the source unknown (not learned)
     * to a broadcast: ALE_UNKN_BRD and its byte count (100 + FCS)
     */
    g_assert_cmpuint(rd(qts, b, STATS1 + 0x28), ==, 2);
    g_assert_cmpuint(rd(qts, b, STATS1 + 0x88), ==, 2);
    g_assert_cmpuint(rd(qts, b, STATS1 + 0xb8), ==, 2);
    g_assert_cmpuint(rd(qts, b, STATS1 + 0xbc), ==, 208);
    g_assert_cmpuint(rd(qts, b, STATS1 + 0xa8), ==, 0);
    /* the 2G has no FAST_LUT */
    g_assert_cmphex(rd(qts, b, 0x3e0b4), ==, 0);
    qtest_quit(qts);
    close(sv[0]);
}

/*
 * Register groups made stubs on 2026-11-29: the 9G's PCSR (sheet 70
 * l.422-475), FAST_LUT and STAT_DIAG, the 2G's SGMII TX/RX/AUX_CFG (sheet
 * 69 l.239-244), the CPSW ECC aggregators (sheets 69/70 CPSW_ECC).
 */
static void test_stub_groups(void)
{
    QTestState *qts = start(NICS);
    uint64_t b = CPSW9G;

    /* PCSR resets, write masks, R/WC bits never set */
    g_assert_cmphex(rd(qts, b, 0x2100), ==, 0x100);
    for (uint32_t o = 0x2104; o < 0x2130; o += 4) {
        g_assert_cmphex(rd(qts, b, o), ==, 0);
    }
    static const uint32_t m[12] = { 0x1ff, 0, 0x1ff, 0, 0xffffffff,
        0x3ffffff, 0xffffffff, 0x3ffffff, 3, 3, 0, 0 };
    for (int i = 0; i < 12; i++) {
        wr(qts, b, 0x2100 + 4 * i, 0xffffffff);
        g_assert_cmphex(rd(qts, b, 0x2100 + 4 * i), ==, m[i]);
    }
    /* FAST_LUT and STAT_DIAG on the 9G */
    wr(qts, b, 0x3e0b4, 0xffffffff);
    g_assert_cmphex(rd(qts, b, 0x3e0b4), ==, 0x1ff);
    wr(qts, b, 0x3e0b8, 0xffffffff);
    g_assert_cmphex(rd(qts, b, 0x3e0b8), ==, 0x8f0f);
    /* the 2G SGMII CFG words (port 1 at SS + 0x100) */
    b = MAIN_CPSW1;
    for (uint32_t o = 0x130; o < 0x13c; o += 4) {
        g_assert_cmphex(rd(qts, b, o), ==, 0);
        wr(qts, b, o, 0xa5a5a5a5 ^ o);
        g_assert_cmphex(rd(qts, b, o), ==, 0xa5a5a5a5 ^ o);
    }
    wr(qts, b, 0x104, 1);               /* SGMII soft reset */
    g_assert_cmphex(rd(qts, b, 0x130), ==, 0);
    /* ECC aggregators: REV, NUM_RAMS, an SVBUS read completing */
    g_assert_cmphex(qtest_readl(qts, 0x40709000), ==, 0x66a02a01);
    g_assert_cmphex(qtest_readl(qts, 0x02a22000), ==, 0x66a02a01);
    g_assert_cmphex(qtest_readl(qts, 0x02a21000), ==, 0x66a03a01);
    g_assert_cmphex(qtest_readl(qts, 0x02a21000 + 0xc), ==, 0x14);
    qtest_writel(qts, 0x02a21000 + 8, (1u << 15) | (0x10 << 16) | 3);
    g_assert_cmphex(qtest_readl(qts, 0x02a21000 + 8) & (1u << 24), ==,
                    1u << 24);
    qtest_quit(qts);
}

/*
 * ALE policing seen through the statistics (sheet 69 STAT_n_ALE_POL_MATCH
 * 0xc0, _RED 0xc4, ALE_DROP 0x28): classifier 0 matches priority 0 (every
 * untagged frame), PIR_IDLE_INC_VAL 1 with POLICING and RED_DROP: the
 * first frame is green, the next red and dropped (no virtual time passes
 * under qtest), and after 10 s of virtual time the PIR has refilled.
 */
static void test_policer_stats(void)
{
    uint64_t b = MAIN_CPSW1;
    QTestState *qts;
    int sv[2];

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
    qts = qtest_initf("-machine j784s4-evm -nic user,id=mcunet "
                      "-nic socket,id=mainnet,fd=%d", sv[1]);
    close(sv[1]);
    wr(qts, b, NU_STAT_PORT_EN, 3);
    wr(qts, b, P1_MAC_CONTROL, MAC_UP);
    wr(qts, b, ALE_CONTROL, ALE_CTL_ENABLE);
    wr(qts, b, ALE + 0x100, 1u << 19);          /* PRI_MEN, PRI_VAL 0 */
    wr(qts, b, ALE + 0x118, 1);                 /* PIR_IDLE_INC_VAL */
    wr(qts, b, ALE + 0x120, 1u << 31);          /* write entry 0 */
    wr(qts, b, ALE + 0x124, (1u << 31) | (1u << 29));
    sock_send_frame(sv[0], 100);
    wait_stat(qts, b, STATS1 + 0xc0, 1);
    g_assert_cmpuint(rd(qts, b, STATS1 + 0xc4), ==, 0);
    sock_send_frame(sv[0], 100);
    wait_stat(qts, b, STATS1 + 0xc0, 2);
    g_assert_cmpuint(rd(qts, b, STATS1 + 0xc4), ==, 1);
    g_assert_cmpuint(rd(qts, b, STATS1 + 0x28), >=, 1);
    qtest_clock_step(qts, 10000000000LL);
    sock_send_frame(sv[0], 100);
    wait_stat(qts, b, STATS1 + 0xc0, 3);
    g_assert_cmpuint(rd(qts, b, STATS1 + 0xc4), ==, 1);
    /* statistics off for the port: the policer still runs, no counts */
    wr(qts, b, NU_STAT_PORT_EN, 1);
    sock_send_frame(sv[0], 100);
    sock_send_frame(sv[0], 100);
    g_usleep(100 * 1000);
    g_assert_cmpuint(rd(qts, b, STATS1 + 0xc0), ==, 3);
    qtest_quit(qts);
    close(sv[0]);
}

/*
 * DSCP to priority before the classifier match (TRM 12.2.2.3.6.1.16):
 * port 1 DSCP_IPV4_EN, RX_DSCP_MAP DSCP 46 -> 5; classifier 0 matches
 * priority 5. An untagged IPv4 frame with DSCP 46 matches, a non-IP one
 * does not, nor the IPv4 one once DSCP_IPV4_EN is clear.
 */
static void sock_send_ip(int fd, uint16_t type, uint8_t tos)
{
    uint8_t b[4 + 100] = { 0 };

    stl_be_p(b, 100);
    memset(b + 4, 0xff, 6);
    b[4 + 6] = 0x02;
    stw_be_p(b + 4 + 12, type);
    b[4 + 14] = 0x45;
    b[4 + 15] = tos;
    g_assert_cmpint(write(fd, b, sizeof(b)), ==, sizeof(b));
}

static void test_dscp_classify(void)
{
    uint64_t b = MAIN_CPSW1;
    QTestState *qts;
    int sv[2];

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv), ==, 0);
    qts = qtest_initf("-machine j784s4-evm -nic user,id=mcunet "
                      "-nic socket,id=mainnet,fd=%d", sv[1]);
    close(sv[1]);
    wr(qts, b, NU_STAT_PORT_EN, 3);
    wr(qts, b, P1_MAC_CONTROL, MAC_UP);
    wr(qts, b, ALE_CONTROL, ALE_CTL_ENABLE);
    wr(qts, b, 0x22004, 2);                     /* DSCP_IPV4_EN */
    wr(qts, b, 0x22120 + 4 * (46 / 8), 5u << (4 * (46 % 8)));
    wr(qts, b, ALE + 0x100, (1u << 19) | (5u << 16));
    wr(qts, b, ALE + 0x120, 1u << 31);
    sock_send_ip(sv[0], 0x0800, 46 << 2);
    wait_stat(qts, b, STATS1 + ST_RXGOOD, 1);
    g_assert_cmpuint(rd(qts, b, STATS1 + 0xc0), ==, 1);
    sock_send_ip(sv[0], 0x88b5, 46 << 2);       /* not IP */
    wait_stat(qts, b, STATS1 + ST_RXGOOD, 2);
    g_assert_cmpuint(rd(qts, b, STATS1 + 0xc0), ==, 1);
    wr(qts, b, 0x22004, 0);
    sock_send_ip(sv[0], 0x0800, 46 << 2);
    wait_stat(qts, b, STATS1 + ST_RXGOOD, 3);
    g_assert_cmpuint(rd(qts, b, STATS1 + 0xc0), ==, 1);
    qtest_quit(qts);
    close(sv[0]);
}

/*
 * CPTS Ethernet receive events (TRM SPRUJ52E 12.2.1.2.7.13.5.1) on
 * CPSW9G port 5, the port's time sync registers as TI's Linux 11.02.18
 * am65_cpsw_hwtstamp_set() writes them (TS_SEQ_LTYPE 0x1e << 16 | 0x88f7,
 * TS_VLAN_LTYPE 0x8100, TS_CTL_LTYPE2 0x88f7 with 107, 129-132, 319, 320
 * and TTL_NONZERO, TS_CTL MSG_TYPE_EN 0xf, RX Annex D/E/F, RX VLAN LTYPE1)
 * plus TS_CTL2 TS_MCAST_TYPE_EN bit 2 for ff02:: and TTL_NONZERO off.
 * Frames go on to port 6 (switch mode, host port off): no transmit events,
 * those are made only for frames from host port 0.
 */
#define PN_TS_CTL(n)        (0x22310 + 0x1000 * ((n) - 1))
#define PN_TS_SEQ_LTYPE(n)  (0x22314 + 0x1000 * ((n) - 1))
#define PN_TS_VLAN_LTYPE(n) (0x22318 + 0x1000 * ((n) - 1))
#define PN_TS_CTL_LTYPE2(n) (0x2231c + 0x1000 * ((n) - 1))
#define PN_TS_CTL2(n)       (0x22320 + 0x1000 * ((n) - 1))
#define CPTS_EVENT_2        (CPTS + 0x3c)

/* A frame of @len bytes (at least 60) in @f, sent on @fd. */
static void sock_send_raw(int fd, const uint8_t *f, size_t len)
{
    uint8_t b[4 + 1600] = { 0 };

    len = MAX(len, 60);
    stl_be_p(b, len);
    memcpy(b + 4, f, len);
    g_assert_cmpint(write(fd, b, 4 + len), ==, 4 + len);
}

/* A PTP header at @p: messageType, domainNumber, sequenceId. */
static void ptp_hdr(uint8_t *p, unsigned mt, unsigned dom, unsigned seq)
{
    p[0] = mt;
    p[1] = 2;                           /* versionPTP */
    p[4] = dom;
    stw_be_p(p + 30, seq);
}

/* Ethernet header to 01:1b:19:00:00:00 from port @src; returns 12. */
static size_t eth_hdr(uint8_t *f, unsigned src)
{
    static const uint8_t ptp_mc[6] = { 0x01, 0x1b, 0x19, 0, 0, 0 };

    memcpy(f, ptp_mc, 6);
    mac_of(f + 6, src);
    return 12;
}

static size_t ptp_l2(uint8_t *f, unsigned src, bool vlan, unsigned mt,
                     unsigned seq)
{
    size_t o = eth_hdr(f, src);

    if (vlan) {
        stw_be_p(f + o, 0x8100);
        stw_be_p(f + o + 2, SW_VID);
        o += 4;
    }
    stw_be_p(f + o, 0x88f7);
    ptp_hdr(f + o + 2, mt, 0x2a, seq);
    return o + 2 + 44;
}

static size_t ptp_udp4(uint8_t *f, unsigned src, unsigned ttl,
                       unsigned dport, unsigned mt, unsigned seq)
{
    size_t o = eth_hdr(f, src);
    uint8_t *ip = f + o + 2;

    stw_be_p(f + o, 0x0800);
    ip[0] = 0x45;
    ip[8] = ttl;
    ip[9] = 17;
    ip[16] = 224, ip[17] = 0, ip[18] = 1, ip[19] = 129;
    stw_be_p(ip + 20, 319);
    stw_be_p(ip + 22, dport);
    ptp_hdr(ip + 28, mt, 3, seq);
    return o + 2 + 28 + 44;
}

static size_t ptp_udp6(uint8_t *f, unsigned src, unsigned mcast,
                       unsigned mt, unsigned seq)
{
    size_t o = eth_hdr(f, src);
    uint8_t *ip = f + o + 2;

    stw_be_p(f + o, 0x86dd);
    ip[0] = 0x60;
    ip[6] = 17;
    ip[7] = 1;
    ip[24] = 0xff, ip[25] = mcast;      /* ff0M::181 */
    ip[38] = 0x01, ip[39] = 0x81;
    stw_be_p(ip + 42, 319);
    ptp_hdr(ip + 48, mt, 4, seq);
    return o + 2 + 48 + 44;
}

/* The next event: type, port, EVENT_1 low 20 bits, domain; -1 if none. */
static int cpts_pop(QTestState *qts, uint64_t b, unsigned *port,
                    uint32_t *ev1, uint32_t *dom)
{
    uint32_t e1;

    if (!(rd(qts, b, CPTS_INTSTAT_RAW) & 1)) {
        return -1;
    }
    e1 = rd(qts, b, CPTS_EVENT_1);
    *port = e1 >> 24 & 0x1f;
    *ev1 = e1 & 0xfffff;
    *dom = rd(qts, b, CPTS_EVENT_2) & 0xff;
    wr(qts, b, CPTS_EVENT_POP, 1);
    return e1 >> 20 & 0xf;
}

/* One frame from @fd within @ms (its contents not checked). */
static bool sock_recv_one(int fd, int ms)
{
    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    uint8_t b[1600];
    uint32_t len;

    if (poll(&pfd, 1, ms) != 1) {
        return false;
    }
    g_assert_cmpint(read(fd, b, 4), ==, 4);
    len = ldl_be_p(b);
    g_assert_cmpuint(len, <=, sizeof(b));
    g_assert_cmpint(read(fd, b, len), ==, len);
    return true;
}

static void ptp_expect(QTestState *qts, int fd_out, unsigned pa,
                       int type, uint32_t ev1, uint32_t dom)
{
    unsigned port;
    uint32_t e, d;

    /* the frame was forwarded: its event (if any) is in the FIFO */
    g_assert_true(sock_recv_one(fd_out, 5000));
    g_assert_cmpint(cpts_pop(qts, CPSW9G, &port, &e, &d), ==, type);
    if (type >= 0) {
        g_assert_cmpuint(port, ==, pa);
        g_assert_cmphex(e, ==, ev1);
        g_assert_cmphex(d, ==, dom);
        g_assert_cmpint(cpts_pop(qts, CPSW9G, &port, &e, &d), ==, -1);
    }
}

static void test_ptp_rx(void)
{
    g_autoptr(GString) nics = g_string_new(NICS);
    const unsigned pa = 5, pb = 6;
    uint64_t b = CPSW9G;
    uint8_t f[200];
    int sa[2], sb[2];
    QTestState *qts;
    size_t n;

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sa), ==, 0);
    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sb), ==, 0);
    for (int i = 1; i <= 4; i++) {
        g_string_append_printf(nics, " -nic user,id=c9p%d", i);
    }
    g_string_append_printf(nics, " -nic socket,id=c9p5,fd=%d"
                           " -nic socket,id=c9p6,fd=%d", sa[1], sb[1]);
    qts = start(nics->str);
    close(sa[1]);
    close(sb[1]);
    switch_setup(qts, pa, pb);
    wr(qts, b, CPTS_TS_ADD_VAL, 3);
    wr(qts, b, CPTS_CONTROL, 0x20025);  /* CPTS_EN, 64-bit, GENF_CLR_EN */
    wr(qts, b, PN_TS_SEQ_LTYPE(pa), (0x1e << 16) | 0x88f7);
    wr(qts, b, PN_TS_VLAN_LTYPE(pa), 0x8100);
    wr(qts, b, PN_TS_CTL_LTYPE2(pa), 0x88f7 | (0x7f << 16));
    wr(qts, b, PN_TS_CTL2(pa), (4 << 16) | (1 << 2));
    /* MSG_TYPE_EN 0-3, RX Annex F 0, VLAN LTYPE1 1, Annex D 3, E 9 */
    wr(qts, b, PN_TS_CTL(pa), (0xf << 16) | 0x20b);

    /* Annex F: a Sync, sequence 0x1234, domain 0x2a */
    n = ptp_l2(memset(f, 0, sizeof(f)), pa, false, 0, 0x1234);
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, 4, 0x01234, 0x2a);
    /* an Announce (11): its type not in MSG_TYPE_EN, no event */
    n = ptp_l2(memset(f, 0, sizeof(f)), pa, false, 11, 5);
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, -1, 0, 0);
    /* Annex F behind an 802.1Q tag (TS_VLAN_LTYPE1): a Pdelay_Req */
    n = ptp_l2(memset(f, 0, sizeof(f)), pa, true, 2, 0x77);
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, 4, 0x20077, 0x2a);
    /* Annex D: UDP 224.0.1.129:319, Delay_Req; TTL 1, then TTL 64 */
    n = ptp_udp4(memset(f, 0, sizeof(f)), pa, 1, 319, 1, 7);
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, 4, 0x10007, 3);
    n = ptp_udp4(memset(f, 0, sizeof(f)), pa, 64, 319, 1, 8);
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, -1, 0, 0);      /* TTL_NONZERO is off */
    wr(qts, b, PN_TS_CTL_LTYPE2(pa), 0x88f7 | (0xff << 16));
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, 4, 0x10008, 3);
    /* UDP port 320 without TS_320: none */
    wr(qts, b, PN_TS_CTL_LTYPE2(pa), 0x88f7 | (0xbf << 16));
    n = ptp_udp4(memset(f, 0, sizeof(f)), pa, 1, 320, 0, 9);
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, -1, 0, 0);
    /* Annex E: ff02::181 (M = 2 enabled), then ff05::181 (not) */
    n = ptp_udp6(memset(f, 0, sizeof(f)), pa, 2, 3, 0xabcd);
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, 4, 0x3abcd, 4);
    n = ptp_udp6(memset(f, 0, sizeof(f)), pa, 5, 3, 0xabce);
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, -1, 0, 0);
    /* Annex F off on the port: none; TS_RX_NO_EVENT: none */
    wr(qts, b, PN_TS_CTL(pa), (0xf << 16) | 0x20a);
    n = ptp_l2(memset(f, 0, sizeof(f)), pa, false, 0, 1);
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, -1, 0, 0);
    wr(qts, b, PN_TS_CTL(pa), (0xf << 16) | 0x20b);
    wr(qts, b, CPTS_CONTROL, 0x30025);
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, -1, 0, 0);
    wr(qts, b, CPTS_CONTROL, 0x20025);
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, 4, 0x00001, 0x2a);

    qtest_quit(qts);
    close(sa[0]);
    close(sb[0]);
}

/*
 * TRM SPRUJ52E 12.2.2.3.7.13.5 / .13.5.1 receive criteria beyond ptp-rx
 * (TRM 12.2.2): TS_LTYPE2 with
 * TS_LTYPE2_EN; a single tag matching TS_VLAN_LTYPE2; two tags, the outer
 * TS_VLAN_LTYPE1 and the inner TS_VLAN_LTYPE2, both enables needed;
 * TS_UNI_EN for Annex D and E; the Annex E groups 130 and 107 by their
 * TS_n bits; the IPv6 hop limit with TS_TTL_NONZERO.
 */
static void test_ptp_rx_tags(void)
{
    g_autoptr(GString) nics = g_string_new(NICS);
    const unsigned pa = 5, pb = 6;
    const uint32_t ctl = (0xf << 16) | 0x30f;  /* F, V1, V2, D, LT2_EN, E */
    const uint32_t lt2 = 0x88f8 | (0x7f << 16); /* TS_107, 129-132, 319/320 */
    uint64_t b = CPSW9G;
    uint8_t f[200];
    int sa[2], sb[2];
    QTestState *qts;
    size_t n;

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sa), ==, 0);
    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sb), ==, 0);
    for (int i = 1; i <= 4; i++) {
        g_string_append_printf(nics, " -nic user,id=c9p%d", i);
    }
    g_string_append_printf(nics, " -nic socket,id=c9p5,fd=%d"
                           " -nic socket,id=c9p6,fd=%d", sa[1], sb[1]);
    qts = start(nics->str);
    close(sa[1]);
    close(sb[1]);
    switch_setup(qts, pa, pb);
    wr(qts, b, CPTS_TS_ADD_VAL, 3);
    wr(qts, b, CPTS_CONTROL, 0x20025);  /* CPTS_EN, 64-bit, GENF_CLR_EN */
    wr(qts, b, PN_TS_SEQ_LTYPE(pa), (0x1e << 16) | 0x88f7);
    /* TS_VLAN_LTYPE1 88A8h (outer), TS_VLAN_LTYPE2 8100h */
    wr(qts, b, PN_TS_VLAN_LTYPE(pa), (0x8100u << 16) | 0x88a8);
    wr(qts, b, PN_TS_CTL_LTYPE2(pa), lt2);
    wr(qts, b, PN_TS_CTL2(pa), (4 << 16) | (1 << 2));
    wr(qts, b, PN_TS_CTL(pa), ctl);

    /* Annex F on TS_LTYPE2 (88F8h): with TS_LTYPE2_EN only */
    n = ptp_l2(memset(f, 0, sizeof(f)), pa, false, 0, 0x11);
    stw_be_p(f + 12, 0x88f8);
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, 4, 0x00011, 0x2a);
    wr(qts, b, PN_TS_CTL(pa), ctl & ~(1u << 8));
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, -1, 0, 0);
    wr(qts, b, PN_TS_CTL(pa), ctl);

    /* one 8100h tag: TS_VLAN_LTYPE2 with TS_RX_VLAN_LTYPE2_EN only */
    n = ptp_l2(memset(f, 0, sizeof(f)), pa, true, 2, 0x22);
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, 4, 0x20022, 0x2a);
    wr(qts, b, PN_TS_CTL(pa), ctl & ~(1u << 2));
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, -1, 0, 0);
    wr(qts, b, PN_TS_CTL(pa), ctl);

    /* 88A8h then 8100h then 88F7h: both VLAN enables needed */
    memset(f, 0, sizeof(f));
    n = eth_hdr(f, pa);
    stw_be_p(f + n, 0x88a8);
    stw_be_p(f + n + 2, SW_VID);
    stw_be_p(f + n + 4, 0x8100);
    stw_be_p(f + n + 6, SW_VID);
    stw_be_p(f + n + 8, 0x88f7);
    ptp_hdr(f + n + 10, 3, 0x2a, 0x33);
    n += 10 + 44;
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, 4, 0x30033, 0x2a);
    wr(qts, b, PN_TS_CTL(pa), ctl & ~(1u << 2));
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, -1, 0, 0);
    wr(qts, b, PN_TS_CTL(pa), ctl);

    /* Annex D to a unicast IP: only with TS_UNI_EN */
    n = ptp_udp4(memset(f, 0, sizeof(f)), pa, 1, 319, 1, 0x44);
    f[14 + 16] = 10, f[14 + 17] = 0, f[14 + 18] = 0, f[14 + 19] = 1;
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, -1, 0, 0);
    wr(qts, b, PN_TS_CTL_LTYPE2(pa), lt2 | (1u << 24));
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, 4, 0x10044, 3);
    wr(qts, b, PN_TS_CTL_LTYPE2(pa), lt2);

    /* Annex E: ff02::182 with TS_130 (bit 18), then without */
    n = ptp_udp6(memset(f, 0, sizeof(f)), pa, 2, 3, 0x55);
    f[14 + 39] = 0x82;
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, 4, 0x30055, 4);
    wr(qts, b, PN_TS_CTL_LTYPE2(pa), lt2 & ~(1u << 18));
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, -1, 0, 0);
    wr(qts, b, PN_TS_CTL_LTYPE2(pa), lt2);
    /* ff02::6b with TS_107 (bit 16), then without */
    f[14 + 38] = 0x00, f[14 + 39] = 0x6b;
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, 4, 0x30055, 4);
    wr(qts, b, PN_TS_CTL_LTYPE2(pa), lt2 & ~(1u << 16));
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, -1, 0, 0);
    wr(qts, b, PN_TS_CTL_LTYPE2(pa), lt2);

    /* Annex E hop limit 64: only with TS_TTL_NONZERO (bit 23) */
    n = ptp_udp6(memset(f, 0, sizeof(f)), pa, 2, 1, 0x66);
    f[14 + 7] = 64;
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, -1, 0, 0);
    wr(qts, b, PN_TS_CTL_LTYPE2(pa), lt2 | (1u << 23));
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, 4, 0x10066, 4);
    wr(qts, b, PN_TS_CTL_LTYPE2(pa), lt2);

    /* Annex E to a unicast address (2001:db8::1): only with TS_UNI_EN */
    n = ptp_udp6(memset(f, 0, sizeof(f)), pa, 2, 0, 0x77);
    f[14 + 24] = 0x20, f[14 + 25] = 0x01, f[14 + 26] = 0x0d;
    f[14 + 27] = 0xb8, f[14 + 38] = 0x00, f[14 + 39] = 0x01;
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, -1, 0, 0);
    wr(qts, b, PN_TS_CTL_LTYPE2(pa), lt2 | (1u << 24));
    sock_send_raw(sa[0], f, n);
    ptp_expect(qts, sb[0], pa, 4, 0x00077, 4);

    qtest_quit(qts);
    close(sa[0]);
    close(sb[0]);
}

/*
 * The CPTS ESTF generator as the EST cycle (TRM 12.2.1.2.6.8: "EST
 * operates on a repeating time interval generated by the CPTS EST
 * function generator"): port 6's ESTF5 (0x3d200 + 5 * 0x20) with a
 * 100 us cycle (25000 RCLK at 250 MHz), the fetch list 1000 clocks of
 * priority 0 then priority 1 to the cycle's end (a zero count). Without
 * the generator the cycle would be the list's 8 us.
 */
#define ESTF(n, r)          (CPTS + 0x200 + 0x20 * (n) + (r))

static void test_estf_cycle(void)
{
    g_autoptr(GString) nics = g_string_new(NICS);
    const unsigned pa = 5, pb = 6;
    uint64_t b = CPSW9G, c;
    uint32_t rx = 0;
    int sa[2], sb[2];
    QTestState *qts;

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sa), ==, 0);
    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sb), ==, 0);
    for (int n = 1; n <= 4; n++) {
        g_string_append_printf(nics, " -nic user,id=c9p%d", n);
    }
    g_string_append_printf(nics, " -nic socket,id=c9p5,fd=%d"
                           " -nic socket,id=c9p6,fd=%d", sa[1], sb[1]);
    qts = start(nics->str);
    close(sa[1]);
    close(sb[1]);
    switch_setup(qts, pa, pb);

    wr(qts, b, EST_FETCH(pb, 0), (1000 << 8) | 0x01);
    wr(qts, b, EST_FETCH(pb, 1), 0x02);
    wr(qts, b, PN_CONTROL(pb), PN_EST_PORT_EN);
    wr(qts, b, NU_CONTROL, rd(qts, b, NU_CONTROL) | NU_CTL_EST_EN);
    wr(qts, b, CPTS_TS_ADD_VAL, 3);
    wr(qts, b, CPTS_CONTROL, 0x20025);
    wr(qts, b, CPTS_TS_PUSH, 1);
    c = rd(qts, b, CPTS_EVENT_0) | (uint64_t)rd(qts, b, CPTS_EVENT_3) << 32;
    wr(qts, b, CPTS_EVENT_POP, 1);
    c += 20000;
    wr(qts, b, ESTF(5, 4), c >> 32);
    wr(qts, b, ESTF(5, 0), c);
    wr(qts, b, ESTF(5, 0xc), 25000);
    qtest_clock_step(qts, 20000);              /* the first cycle starts */

    /* in the priority-0 window priority 1 waits 8 us */
    est_send(qts, sa[0], pa, 1, &rx);
    g_assert_false(sock_got(sb[0], 0x99, pa, 200));
    qtest_clock_step(qts, 8000);
    g_assert_true(sock_got(sb[0], 0x99, pa, 5000));
    /* at 50 us priority 0 waits for the next ESTF cycle at 100 us */
    qtest_clock_step(qts, 42000);
    est_send(qts, sa[0], pa, 0, &rx);
    g_assert_false(sock_got(sb[0], 0x99, pa, 200));
    est_send(qts, sa[0], pa, 1, &rx);
    g_assert_true(sock_got(sb[0], 0x99, pa, 5000));
    qtest_clock_step(qts, 49996);
    g_assert_false(sock_got(sb[0], 0x99, pa, 100));
    qtest_clock_step(qts, 4);
    g_assert_true(sock_got(sb[0], 0x99, pa, 5000));
    /*
     * At 150 us (priority 1's part of the ESTF cycle) LENGTH 0: the
     * fetch list's own cycle starts now, priority 0 passes at once
     */
    qtest_clock_step(qts, 50000);
    wr(qts, b, ESTF(5, 0xc), 0);
    est_send(qts, sa[0], pa, 0, &rx);
    g_assert_true(sock_got(sb[0], 0x99, pa, 5000));

    qtest_quit(qts);
    close(sa[0]);
    close(sb[0]);
}

/*
 * EST time stamp events (TRM SPRUJ52E 12.2.2.3.6.8.6): CPSW9G port 6
 * with EST on and a fetch list that allows every priority for the whole
 * cycle (location 0: allow FFh, count 0), frames switched in from port 5.
 * With EST_TS_EN an express frame leaving port 6 pushes a CPTS host event
 * (type 7): PORT_NUMBER the transmit port 6, MESSAGE_TYPE the frame's
 * transmit switch priority (here port 6's TX_PRI_MAP maps header
 * priority 3 to 5), SEQUENCE_ID bits 15:12 the receive port 5 and bits
 * 7:0 the event count from one, rolling over to 0 after FFh, the domain
 * EST_TS_DOMAIN. EST_TS_ONEPRI limits the events to EST_TS_PRI; with IET
 * on, the MAC_PREMPT priorities are not express and get none. With
 * EST_TS_FIRST only the first (EST_TS_PRI with ONEPRI) express frame of
 * each time interval, the CPTS ESTF5 cycle of 100 us (as estf-cycle).
 */
#define NU_CTL_IET_EN       (1u << 17)
#define NU_EST_TS_DOMAIN    0x20054
#define PN_IET_PORT_EN      (1u << 16)
#define PN_TX_PRI_MAP(n)    (0x22018 + 0x1000 * ((n) - 1))
#define PN_IET_CONTROL(n)   (0x22040 + 0x1000 * ((n) - 1))
#define PN_EST_CONTROL(n)   (0x22060 + 0x1000 * ((n) - 1))
#define EST_ONEBUF          (1u << 0)
#define EST_TS_EN           (1u << 2)
#define EST_TS_FIRST        (1u << 3)
#define EST_TS_ONEPRI       (1u << 4)
#define EST_TS_PRI(p)       ((uint32_t)(p) << 5)

/*
 * A frame of header priority @pri from port @pa out of port @pa + 1: its
 * EST event (message type @msg, sequence byte @seq), or none (@msg < 0).
 */
static void est_ts_expect(QTestState *qts, int fd_in, int fd_out,
                          unsigned pa, unsigned pri, uint32_t *rx,
                          int msg, unsigned seq)
{
    unsigned port;
    uint32_t e, d;

    est_send(qts, fd_in, pa, pri, rx);
    g_assert_true(sock_got(fd_out, 0x99, pa, 5000));
    if (msg < 0) {
        g_assert_cmpint(cpts_pop(qts, CPSW9G, &port, &e, &d), ==, -1);
        return;
    }
    g_assert_cmpint(cpts_pop(qts, CPSW9G, &port, &e, &d), ==, 7);
    g_assert_cmpuint(port, ==, pa + 1);
    g_assert_cmphex(e, ==, ((uint32_t)msg << 16) | (pa << 12) | (seq & 0xff));
    g_assert_cmphex(d, ==, 0x5a);
    g_assert_cmpint(cpts_pop(qts, CPSW9G, &port, &e, &d), ==, -1);
}

static void test_est_ts(void)
{
    g_autoptr(GString) nics = g_string_new(NICS);
    const unsigned pa = 5, pb = 6;
    uint64_t b = CPSW9G, c;
    unsigned seq = 0;
    uint32_t rx = 0;
    int sa[2], sb[2];
    QTestState *qts;

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sa), ==, 0);
    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sb), ==, 0);
    for (int n = 1; n <= 4; n++) {
        g_string_append_printf(nics, " -nic user,id=c9p%d", n);
    }
    g_string_append_printf(nics, " -nic socket,id=c9p5,fd=%d"
                           " -nic socket,id=c9p6,fd=%d", sa[1], sb[1]);
    qts = start(nics->str);
    close(sa[1]);
    close(sb[1]);
    switch_setup(qts, pa, pb);
    wr(qts, b, CPTS_TS_ADD_VAL, 3);
    wr(qts, b, CPTS_CONTROL, 0x20025);
    wr(qts, b, NU_EST_TS_DOMAIN, 0x5a);
    wr(qts, b, PN_TX_PRI_MAP(pb), 0x76545210);  /* header 3: switch 5 */
    wr(qts, b, EST_FETCH(pb, 0), 0xff);         /* all, the whole cycle */
    wr(qts, b, PN_CONTROL(pb), PN_EST_PORT_EN);
    wr(qts, b, NU_CONTROL, rd(qts, b, NU_CONTROL) | NU_CTL_EST_EN);

    /* EST_TS_EN clear: no event */
    est_ts_expect(qts, sa[0], sb[0], pa, 0, &rx, -1, 0);
    /* EST_TS_EN, ONEPRI clear: every express frame, any priority */
    wr(qts, b, PN_EST_CONTROL(pb), EST_TS_EN);
    est_ts_expect(qts, sa[0], sb[0], pa, 0, &rx, 0, ++seq);
    est_ts_expect(qts, sa[0], sb[0], pa, 3, &rx, 5, ++seq);
    est_ts_expect(qts, sa[0], sb[0], pa, 3, &rx, 5, ++seq);
    /* ONEPRI, EST_TS_PRI 5: every switch priority 5 frame, no other */
    wr(qts, b, PN_EST_CONTROL(pb), EST_TS_EN | EST_TS_ONEPRI | EST_TS_PRI(5));
    est_ts_expect(qts, sa[0], sb[0], pa, 0, &rx, -1, 0);
    est_ts_expect(qts, sa[0], sb[0], pa, 3, &rx, 5, ++seq);
    est_ts_expect(qts, sa[0], sb[0], pa, 3, &rx, 5, ++seq);
    /* IET on with priority 5 preemptable: only priority 0 is express */
    wr(qts, b, PN_EST_CONTROL(pb), EST_TS_EN);
    wr(qts, b, PN_IET_CONTROL(pb), (1u << (16 + 5)) | 0x4);
    wr(qts, b, PN_CONTROL(pb), PN_EST_PORT_EN | PN_IET_PORT_EN);
    wr(qts, b, NU_CONTROL, rd(qts, b, NU_CONTROL) | NU_CTL_IET_EN);
    est_ts_expect(qts, sa[0], sb[0], pa, 3, &rx, -1, 0);
    est_ts_expect(qts, sa[0], sb[0], pa, 0, &rx, 0, ++seq);
    wr(qts, b, NU_CONTROL, rd(qts, b, NU_CONTROL) & ~NU_CTL_IET_EN);
    wr(qts, b, PN_CONTROL(pb), PN_EST_PORT_EN);
    /* the sequence byte counts events from one and rolls over after FFh */
    while (seq < 0x101) {
        est_ts_expect(qts, sa[0], sb[0], pa, 0, &rx, 0, ++seq);
    }

    /* EST_TS_FIRST: the ESTF5 cycle of 100 us is the time interval */
    wr(qts, b, CPTS_TS_PUSH, 1);
    c = rd(qts, b, CPTS_EVENT_0) | (uint64_t)rd(qts, b, CPTS_EVENT_3) << 32;
    wr(qts, b, CPTS_EVENT_POP, 1);
    c += 20000;
    wr(qts, b, ESTF(5, 4), c >> 32);
    wr(qts, b, ESTF(5, 0), c);
    wr(qts, b, ESTF(5, 0xc), 25000);
    qtest_clock_step(qts, 20000);              /* the first cycle starts */
    wr(qts, b, PN_EST_CONTROL(pb), EST_TS_EN | EST_TS_FIRST);
    est_ts_expect(qts, sa[0], sb[0], pa, 0, &rx, 0, ++seq);
    est_ts_expect(qts, sa[0], sb[0], pa, 0, &rx, -1, 0);
    est_ts_expect(qts, sa[0], sb[0], pa, 3, &rx, -1, 0);
    /* next interval: the first express frame on any priority */
    qtest_clock_step(qts, 100000);
    est_ts_expect(qts, sa[0], sb[0], pa, 3, &rx, 5, ++seq);
    est_ts_expect(qts, sa[0], sb[0], pa, 0, &rx, -1, 0);
    /* FIRST with ONEPRI: the first priority 5 frame of the interval */
    wr(qts, b, PN_EST_CONTROL(pb),
       EST_TS_EN | EST_TS_FIRST | EST_TS_ONEPRI | EST_TS_PRI(5));
    qtest_clock_step(qts, 100000);
    est_ts_expect(qts, sa[0], sb[0], pa, 0, &rx, -1, 0);
    est_ts_expect(qts, sa[0], sb[0], pa, 3, &rx, 5, ++seq);
    est_ts_expect(qts, sa[0], sb[0], pa, 3, &rx, -1, 0);
    est_ts_expect(qts, sa[0], sb[0], pa, 0, &rx, -1, 0);

    qtest_quit(qts);
    close(sa[0]);
    close(sb[0]);
}

/*
 * EST fetch RAM buffers (TRM 12.2.2.3.6.8.2): with EST_ONEBUF the port's
 * 128 locations are one fetch list, and FIFO_STATUS EST_BUFACT is the
 * upper address bit of the location in use. Port 6: locations 0-63 allow
 * priority 0 for 10 clocks each (64 x 80 ns = 5.12 us at GIG), location
 * 64 priority 1 for 1000 clocks (8 us), location 65 ends the list. A
 * priority 1 frame waits for location 64; in two-buffer mode (ONEBUF
 * clear, EST_BUFSEL 0) the list is locations 0-63 and priority 1 never
 * goes until EST is turned off.
 */
static void test_est_onebuf(void)
{
    g_autoptr(GString) nics = g_string_new(NICS);
    const unsigned pa = 5, pb = 6;
    uint64_t b = CPSW9G;
    uint32_t rx = 0;
    int sa[2], sb[2];
    QTestState *qts;

    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sa), ==, 0);
    g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sb), ==, 0);
    for (int n = 1; n <= 4; n++) {
        g_string_append_printf(nics, " -nic user,id=c9p%d", n);
    }
    g_string_append_printf(nics, " -nic socket,id=c9p5,fd=%d"
                           " -nic socket,id=c9p6,fd=%d", sa[1], sb[1]);
    qts = start(nics->str);
    close(sa[1]);
    close(sb[1]);
    switch_setup(qts, pa, pb);

    for (int j = 0; j < 64; j++) {
        wr(qts, b, EST_FETCH(pb, j), (10 << 8) | 0x01);
    }
    wr(qts, b, EST_FETCH(pb, 64), (1000 << 8) | 0x02);
    wr(qts, b, EST_FETCH(pb, 65), 0);
    wr(qts, b, PN_EST_CONTROL(pb), EST_ONEBUF);
    wr(qts, b, PN_CONTROL(pb), PN_EST_PORT_EN);
    wr(qts, b, NU_CONTROL, rd(qts, b, NU_CONTROL) | NU_CTL_EST_EN);

    /* t = 0: location 0, lower half; priority 1 waits for location 64 */
    est_send(qts, sa[0], pa, 1, &rx);
    g_assert_false(sock_got(sb[0], 0x99, pa, 200));
    g_assert_cmphex(rd(qts, b, PN_FIFO_STATUS(pb)) & (1u << 18), ==, 0);
    qtest_clock_step(qts, 5112);
    g_assert_false(sock_got(sb[0], 0x99, pa, 100));
    qtest_clock_step(qts, 8);
    g_assert_true(sock_got(sb[0], 0x99, pa, 5000));
    g_assert_cmphex(rd(qts, b, PN_FIFO_STATUS(pb)) & (1u << 18), ==,
                    1u << 18);
    /* 13.12 us: location 64's 8 us are over, the list starts again */
    qtest_clock_step(qts, 8000);
    g_assert_cmphex(rd(qts, b, PN_FIFO_STATUS(pb)) & (1u << 18), ==, 0);
    est_send(qts, sa[0], pa, 0, &rx);
    g_assert_true(sock_got(sb[0], 0x99, pa, 5000));

    /* two buffers, buffer 0: locations 0-63 only, priority 1 never */
    wr(qts, b, PN_EST_CONTROL(pb), 0);
    est_send(qts, sa[0], pa, 1, &rx);
    for (int k = 0; k < 8; k++) {
        qtest_clock_step(qts, 2560);
        g_assert_cmphex(rd(qts, b, PN_FIFO_STATUS(pb)) & (1u << 18), ==, 0);
    }
    g_assert_false(sock_got(sb[0], 0x99, pa, 200));
    g_assert_cmphex(rd(qts, b, PN_FIFO_STATUS(pb)) & 0xff, ==, 0x02);
    wr(qts, b, NU_CONTROL, rd(qts, b, NU_CONTROL) & ~NU_CTL_EST_EN);
    g_assert_true(sock_got(sb[0], 0x99, pa, 5000));

    qtest_quit(qts);
    close(sa[0]);
    close(sb[0]);
}

/*
 * Line rates ("line-rate" on, hw/net/ti-k3-cpsw.c "Line rates"): a
 * frame of 60 bytes is 84 bytes on the wire (FCS, preamble and SFD,
 * inter-packet gap), 672 ns at 1000 Mb/s, 268 ns (268.8 floored) at
 * 2500. CPSW9G ports 5 and 6 RTL9010 at 1000, 7 and 8 MVQ324x at 2500
 * (2500base-x), all on -netdev socket; switch mode (switch_setup()).
 * The qtest's virtual clock moves only by clock_step, so a port's frames
 * come one per wire time and not earlier, none lost below the rate.
 */
#define LR_1G_NS            672
#define LR_2G5_NS           268
#define LR_TOP_DROP         0x8c    /* STAT_n RX top of FIFO drop */

static uint32_t pace_prop(QTestState *qts, const char *name)
{
    QDict *r = qtest_qmp(qts, "{'execute': 'qom-get', 'arguments': "
                         "{'path': '" CPSW9G_PATH "', 'property': %s}}",
                         name);
    uint32_t v;

    g_assert_true(qdict_haskey(r, "return"));
    v = qdict_get_int(r, "return");
    qobject_unref(r);
    return v;
}

/* Frames on @fd within @ms, then none more within 30 ms. */
static unsigned sock_count(int fd, unsigned dst, unsigned src, int ms)
{
    unsigned n = 0;

    while (sock_got(fd, dst, src, n ? 30 : ms)) {
        n++;
    }
    return n;
}

/* N frames src -> dst: one at once, then one per @ns of virtual time. */
static void lr_paced(QTestState *qts, int in, int out, unsigned src,
                     unsigned dst, unsigned n, int64_t ns)
{
    for (unsigned k = 0; k < n; k++) {
        sock_send_to(in, dst, src);
    }
    g_assert_cmpuint(sock_count(out, dst, src, 2000), ==, 1);
    for (unsigned k = 1; k < n; k++) {
        qtest_clock_step(qts, ns - 1);
        g_assert_false(sock_got(out, dst, src, 30));
        qtest_clock_step(qts, 1);
        g_assert_true(sock_got(out, dst, src, 2000));
    }
    qtest_clock_step(qts, 10 * ns);
    g_assert_false(sock_got(out, dst, src, 30));
}

static void test_line_rate(void)
{
    g_autoptr(GString) args = g_string_new("-machine j784s4-evm,"
        T1_PHY(5, "rtl9010", 9, "0x0a0b1010", 1000)
        T1_PHY(6, "rtl9010", 10, "0x0a0b1010", 1000)
        T1_PHY(7, "mvq324x", 11, "0x0c0d2020", 2500)
        T1_PHY(8, "mvq324x", 12, "0x0c0d2020", 2500)
        "cpsw9g-port7-mode=2500base-x,cpsw9g-port8-mode=2500base-x,"
        "cpsw9g-port1-phy=none,cpsw9g-port2-phy=none,"
        "cpsw9g-port3-phy=none,cpsw9g-port4-phy=none "
        "-global ti-k3-cpsw.line-rate=on " NICS);
    int sv[4][2];
    QTestState *qts;
    unsigned got, got6, got8, drops, top;

    for (int n = 1; n <= 4; n++) {
        g_string_append_printf(args, " -nic user,id=c9p%d", n);
    }
    for (int i = 0; i < 4; i++) {
        g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv[i]), ==, 0);
        g_string_append_printf(args, " -nic socket,id=c9p%d,fd=%d",
                               5 + i, sv[i][1]);
    }
    qts = qtest_init(args->str);
    for (int i = 0; i < 4; i++) {
        close(sv[i][1]);
    }
    switch_setup(qts, 5, 8);

    /* each port's address learned: a broadcast from it, flooded */
    for (int i = 0; i < 4; i++) {
        sock_send_to(sv[i][0], 0xff, 5 + i);
        qtest_clock_step(qts, 10000);
        for (int j = 0; j < 4; j++) {
            if (j != i) {
                g_assert_cmpuint(sock_count(sv[j][0], 0xff, 5 + i, 2000),
                                 ==, 1);
            }
        }
    }
    qtest_clock_step(qts, 100000);

    /* 1000 Mb/s: port 5 to port 6, 8 frames */
    lr_paced(qts, sv[0][0], sv[1][0], 5, 6, 8, LR_1G_NS);
    /* 2500 Mb/s: port 7 to port 8, 8 frames */
    lr_paced(qts, sv[2][0], sv[3][0], 7, 8, 8, LR_2G5_NS);
    g_assert_cmpuint(pace_prop(qts, "x-pace-drops"), ==, 0);
    g_assert_cmpuint(pace_prop(qts, "x-pace-rx-waits"), >, 0);

    /*
     * 2500 into 1000: port 7's frames reach port 5's TX FIFO faster than
     * its wire; past the FIFO's 4 frames they are dropped and counted.
     */
    for (unsigned k = 0; k < 12; k++) {
        sock_send_to(sv[2][0], 5, 7);
    }
    got = sock_count(sv[0][0], 5, 7, 2000);
    for (unsigned k = 0; k < 60; k++) {
        qtest_clock_step(qts, LR_2G5_NS);
        got += sock_count(sv[0][0], 5, 7, 0);
    }
    qtest_clock_step(qts, 100000);
    got += sock_count(sv[0][0], 5, 7, 200);
    drops = pace_prop(qts, "x-pace-drops");
    g_assert_cmpuint(drops, >, 0);
    g_assert_cmpuint(got + drops, ==, 12);
    /* statistics were off: TRM 12.2.1.2.6.18.1.17 counts nothing yet */
    g_assert_cmpuint(rd(qts, CPSW9G, STATS(7) + LR_TOP_DROP), ==, 0);

    /*
     * RX top of FIFO drop (TRM SPRUJ52E 12.2.1.2.6.18.1.17): a frame with
     * a SOF overrun on a destination port's egress counts on its ingress
     * port, once per destination port that dropped it. Statistics on for
     * all ports; 12 frames from port 7 to port 5 at 2500 into 1000 Mb/s.
     */
    wr(qts, CPSW9G, NU_STAT_PORT_EN, 0x1ff);
    for (unsigned k = 0; k < 12; k++) {
        sock_send_to(sv[2][0], 5, 7);
    }
    got = sock_count(sv[0][0], 5, 7, 2000);
    for (unsigned k = 0; k < 60; k++) {
        qtest_clock_step(qts, LR_2G5_NS);
        got += sock_count(sv[0][0], 5, 7, 0);
    }
    qtest_clock_step(qts, 100000);
    got += sock_count(sv[0][0], 5, 7, 200);
    g_assert_cmpuint(got, <, 12);
    g_assert_cmpuint(rd(qts, CPSW9G, STATS(7) + LR_TOP_DROP), ==, 12 - got);
    g_assert_cmpuint(pace_prop(qts, "x-pace-drops"), ==, drops + 12 - got);
    drops += 12 - got;
    /* the egress port and the others count none */
    g_assert_cmpuint(rd(qts, CPSW9G, STATS(5) + LR_TOP_DROP), ==, 0);
    g_assert_cmpuint(rd(qts, CPSW9G, STATS(8) + LR_TOP_DROP), ==, 0);

    top = rd(qts, CPSW9G, STATS(7) + LR_TOP_DROP);

    /*
     * 12 broadcasts from port 7: ports 5 and 6 (1000 Mb/s) both overrun,
     * port 8 (2500) takes them all; each drop counts once on port 7.
     */
    for (unsigned k = 0; k < 12; k++) {
        sock_send_to(sv[2][0], 0xff, 7);
    }
    got = sock_count(sv[0][0], 0xff, 7, 2000);
    got6 = sock_count(sv[1][0], 0xff, 7, 2000);
    got8 = sock_count(sv[3][0], 0xff, 7, 2000);
    for (unsigned k = 0; k < 60; k++) {
        qtest_clock_step(qts, LR_2G5_NS);
        got += sock_count(sv[0][0], 0xff, 7, 0);
        got6 += sock_count(sv[1][0], 0xff, 7, 0);
        got8 += sock_count(sv[3][0], 0xff, 7, 0);
    }
    qtest_clock_step(qts, 100000);
    got += sock_count(sv[0][0], 0xff, 7, 200);
    got6 += sock_count(sv[1][0], 0xff, 7, 200);
    got8 += sock_count(sv[3][0], 0xff, 7, 200);
    g_assert_cmpuint(got8, ==, 12);
    g_assert_cmpuint(got, <, 12);
    g_assert_cmpuint(got6, <, 12);
    g_assert_cmpuint(pace_prop(qts, "x-pace-drops"), ==,
                     drops + (12 - got) + (12 - got6));
    g_assert_cmpuint(rd(qts, CPSW9G, STATS(7) + LR_TOP_DROP), ==,
                     top + (12 - got) + (12 - got6));

    qtest_quit(qts);
    for (int i = 0; i < 4; i++) {
        close(sv[i][0]);
    }
}

/*
 * IET preemption on the wire ("line-rate" on, hw/net/ti-k3-cpsw.c
 * cpsw_iet_preempt()): CPSW9G port 5 at 1000 Mb/s with IET_ENABLE,
 * IET_PORT_EN, MAC_PENABLE, forced mode (MAC_DISABLEVERIFY) and
 * priority 1 preemptable (MAC_PREMPT 02h). A 1500-byte frame from port 7
 * (PORT_VLAN priority 1) takes 1524 byte times = 12192 ns; a 60-byte
 * express frame from port 8 (priority 0) 2000 ns in goes out at once, and
 * the preempted frame ends 672 + 192 ns (its fragment's mCRC, resuming
 * preamble/SMD-C/frag count and gap: 24 bytes) later, at 13056 ns.
 * IET_TX_FRAG of port 5 counts the preemption. With MAC_PENABLE clear
 * the express frame waits for the whole preemptable frame.
 */
#define IET_BIG             1500
#define PN_IET_CTL(n)       (0x22040 + 0x1000 * ((n) - 1))
#define IET_BIG_NS          12192
#define IET_EXTRA_NS        192
#define STAT_IET_TX_FRAG(n) (0x3a154 + 0x200 * (n))
#define STAT_RXGOOD(n)      (0x3a000 + 0x200 * (n))

static void sock_send_big(int fd, unsigned dst, unsigned src, size_t len)
{
    g_autofree uint8_t *b = g_malloc0(4 + len);

    stl_be_p(b, len);
    mac_of(b + 4, dst);
    mac_of(b + 4 + 6, src);
    b[4 + 12] = 0x08;
    g_assert_cmpint(write(fd, b, 4 + len), ==, 4 + len);
}

/* One preemptable frame 7 -> 5, an express frame 8 -> 5 @at ns in. */
static void iet_round(QTestState *qts, int sv[4][2], bool penable)
{
    uint64_t b = CPSW9G;
    uint32_t rx7 = rd(qts, b, STAT_RXGOOD(7));
    uint32_t frag = rd(qts, b, STAT_IET_TX_FRAG(5));
    int64_t end = penable ? IET_BIG_NS + LR_1G_NS + IET_EXTRA_NS
                          : IET_BIG_NS;

    wr(qts, b, PN_IET_CTL(5), 0x20004 | (penable ? 1 : 0));
    sock_send_big(sv[2][0], 5, 7, IET_BIG);
    wait_stat(qts, b, STAT_RXGOOD(7), rx7 + 1);
    if (penable) {
        /* on the wire, not yet whole at the link partner */
        g_assert_false(sock_got(sv[0][0], 5, 7, 100));
    } else {
        g_assert_true(sock_got(sv[0][0], 5, 7, 2000));
    }
    qtest_clock_step(qts, 2000);
    sock_send_to(sv[3][0], 5, 8);
    if (penable) {
        g_assert_true(sock_got(sv[0][0], 5, 8, 2000));
        g_assert_cmpuint(rd(qts, b, STAT_IET_TX_FRAG(5)), ==, frag + 1);
        qtest_clock_step(qts, end - 2000 - 1);
        g_assert_false(sock_got(sv[0][0], 5, 7, 30));
        qtest_clock_step(qts, 1);
        g_assert_true(sock_got(sv[0][0], 5, 7, 2000));
    } else {
        g_assert_false(sock_got(sv[0][0], 5, 8, 100));
        qtest_clock_step(qts, end - 2000 - 1);
        g_assert_false(sock_got(sv[0][0], 5, 8, 30));
        qtest_clock_step(qts, 1);
        g_assert_true(sock_got(sv[0][0], 5, 8, 2000));
        g_assert_cmpuint(rd(qts, b, STAT_IET_TX_FRAG(5)), ==, frag);
    }
    qtest_clock_step(qts, 100000);
}

static void test_iet_preempt(void)
{
    g_autoptr(GString) args = g_string_new("-machine j784s4-evm,"
        T1_PHY(5, "rtl9010", 9, "0x0a0b1010", 1000)
        T1_PHY(6, "rtl9010", 10, "0x0a0b1010", 1000)
        T1_PHY(7, "mvq324x", 11, "0x0c0d2020", 2500)
        T1_PHY(8, "mvq324x", 12, "0x0c0d2020", 2500)
        "cpsw9g-port7-mode=2500base-x,cpsw9g-port8-mode=2500base-x,"
        "cpsw9g-port1-phy=none,cpsw9g-port2-phy=none,"
        "cpsw9g-port3-phy=none,cpsw9g-port4-phy=none "
        "-global ti-k3-cpsw.line-rate=on " NICS);
    uint64_t b = CPSW9G;
    int sv[4][2];
    QTestState *qts;

    for (int n = 1; n <= 4; n++) {
        g_string_append_printf(args, " -nic user,id=c9p%d", n);
    }
    for (int i = 0; i < 4; i++) {
        g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv[i]), ==, 0);
        g_string_append_printf(args, " -nic socket,id=c9p%d,fd=%d",
                               5 + i, sv[i][1]);
    }
    qts = qtest_init(args->str);
    for (int i = 0; i < 4; i++) {
        close(sv[i][1]);
    }
    switch_setup(qts, 5, 8);
    for (int i = 0; i < 4; i++) {
        sock_send_to(sv[i][0], 0xff, 5 + i);
        qtest_clock_step(qts, 10000);
        for (int j = 0; j < 4; j++) {
            if (j != i) {
                g_assert_cmpuint(sock_count(sv[j][0], 0xff, 5 + i, 2000),
                                 ==, 1);
            }
        }
    }
    qtest_clock_step(qts, 100000);
    wr(qts, b, NU_STAT_PORT_EN, (1u << 5) | (1u << 7));
    /* port 7's frames priority 1, port 8's 0 */
    wr(qts, b, PN_PORT_VLAN(7), (rd(qts, b, PN_PORT_VLAN(7)) & 0x1fff) |
       (1u << 13));
    wr(qts, b, PN_PORT_VLAN(8), rd(qts, b, PN_PORT_VLAN(8)) & 0x1fff);
    /* IET on port 5: IET_PORT_EN, IET_ENABLE */
    wr(qts, b, PN_CONTROL(5), rd(qts, b, PN_CONTROL(5)) | (1u << 16));
    wr(qts, b, NU_CONTROL, rd(qts, b, NU_CONTROL) | (1u << 17));
    g_assert_cmpuint(rd(qts, b, STAT_IET_TX_FRAG(5)), ==, 0);

    iet_round(qts, sv, true);
    iet_round(qts, sv, false);
    /* IET_ENABLE clear: all express, MAC_PENABLE no effect */
    wr(qts, b, NU_CONTROL, rd(qts, b, NU_CONTROL) & ~(1u << 17));
    sock_send_big(sv[2][0], 5, 7, IET_BIG);
    g_assert_true(sock_got(sv[0][0], 5, 7, 2000));
    g_assert_cmpuint(rd(qts, b, STAT_IET_TX_FRAG(5)), ==, 1);

    qtest_quit(qts);
    for (int i = 0; i < 4; i++) {
        close(sv[i][0]);
    }
}

/*
 * EST together with IET preemption (TRM SPRUJ52E 12.2.1.2.6.8.1: "EST
 * can be used with or without premption"; MAC_PREMPT decides whether a
 * priority is on the express or prempt queue, which "only effects the
 * wire clear time"; 12.2.1.2.6.8.4: a transmission "may carry over into
 * the next fetch count"). The ports of test_iet_preempt, and EST on
 * port 5: fetch 0 allows priority 1 (preemptable) for 1000 byte times
 * (8000 ns at 1 Gb/s), fetch 1 priority 0 (express) for 2000. The
 * 1500-byte priority 1 frame starts at 0 and carries over into fetch 1;
 * the express frame sent at 2000 ns waits for its gate until 8000 ns.
 * With MAC_PENABLE it then preempts the frame on the wire and goes out at
 * once, the preemptable frame ending at 13056 ns (12192 + 672 + 192);
 * with MAC_PENABLE clear it waits for the wire, until 12192 ns.
 */
#define EI_OPEN_NS          8000

static void est_iet_round(QTestState *qts, int sv[4][2], bool penable)
{
    uint64_t b = CPSW9G;
    uint32_t rx7 = rd(qts, b, STAT_RXGOOD(7));
    uint32_t frag = rd(qts, b, STAT_IET_TX_FRAG(5));
    int64_t end = penable ? IET_BIG_NS + LR_1G_NS + IET_EXTRA_NS
                          : IET_BIG_NS;

    wr(qts, b, PN_IET_CTL(5), 0x20004 | (penable ? 1 : 0));
    wr(qts, b, EST_FETCH(5, 0), (1000 << 8) | 0x02);
    wr(qts, b, EST_FETCH(5, 1), (2000 << 8) | 0x01);
    wr(qts, b, EST_FETCH(5, 2), 0);
    wr(qts, b, PN_CONTROL(5), rd(qts, b, PN_CONTROL(5)) | PN_EST_PORT_EN);
    /* the cycle starts here (no ESTF generator: the list's own length) */
    wr(qts, b, NU_CONTROL, rd(qts, b, NU_CONTROL) | NU_CTL_EST_EN);
    sock_send_big(sv[2][0], 5, 7, IET_BIG);
    wait_stat(qts, b, STAT_RXGOOD(7), rx7 + 1);
    if (penable) {
        g_assert_false(sock_got(sv[0][0], 5, 7, 100));
    } else {
        g_assert_true(sock_got(sv[0][0], 5, 7, 2000));
    }
    qtest_clock_step(qts, 2000);
    /* priority 0's gate is shut: held by EST */
    sock_send_to(sv[3][0], 5, 8);
    g_assert_false(sock_got(sv[0][0], 5, 8, 200));
    g_assert_cmphex(rd(qts, b, PN_FIFO_STATUS(5)) & 0xff, ==, 0x01);
    qtest_clock_step(qts, EI_OPEN_NS - 2000 - 1);
    g_assert_false(sock_got(sv[0][0], 5, 8, 30));
    qtest_clock_step(qts, 1);
    if (penable) {
        /* the gate opens on a preemptable frame: cut at once */
        g_assert_true(sock_got(sv[0][0], 5, 8, 2000));
        g_assert_cmpuint(rd(qts, b, STAT_IET_TX_FRAG(5)), ==, frag + 1);
        qtest_clock_step(qts, end - EI_OPEN_NS - 1);
        g_assert_false(sock_got(sv[0][0], 5, 7, 30));
        qtest_clock_step(qts, 1);
        g_assert_true(sock_got(sv[0][0], 5, 7, 2000));
    } else {
        /* an express frame on the wire: the gated frame waits for it */
        g_assert_false(sock_got(sv[0][0], 5, 8, 100));
        qtest_clock_step(qts, end - EI_OPEN_NS - 1);
        g_assert_false(sock_got(sv[0][0], 5, 8, 30));
        qtest_clock_step(qts, 1);
        g_assert_true(sock_got(sv[0][0], 5, 8, 2000));
        g_assert_cmpuint(rd(qts, b, STAT_IET_TX_FRAG(5)), ==, frag);
    }
    g_assert_cmphex(rd(qts, b, PN_FIFO_STATUS(5)) & 0xff, ==, 0);
    wr(qts, b, NU_CONTROL, rd(qts, b, NU_CONTROL) & ~NU_CTL_EST_EN);
    qtest_clock_step(qts, 100000);
}

static void test_est_iet(void)
{
    g_autoptr(GString) args = g_string_new("-machine j784s4-evm,"
        T1_PHY(5, "rtl9010", 9, "0x0a0b1010", 1000)
        T1_PHY(6, "rtl9010", 10, "0x0a0b1010", 1000)
        T1_PHY(7, "mvq324x", 11, "0x0c0d2020", 2500)
        T1_PHY(8, "mvq324x", 12, "0x0c0d2020", 2500)
        "cpsw9g-port7-mode=2500base-x,cpsw9g-port8-mode=2500base-x,"
        "cpsw9g-port1-phy=none,cpsw9g-port2-phy=none,"
        "cpsw9g-port3-phy=none,cpsw9g-port4-phy=none "
        "-global ti-k3-cpsw.line-rate=on " NICS);
    uint64_t b = CPSW9G;
    int sv[4][2];
    QTestState *qts;

    for (int n = 1; n <= 4; n++) {
        g_string_append_printf(args, " -nic user,id=c9p%d", n);
    }
    for (int i = 0; i < 4; i++) {
        g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv[i]), ==, 0);
        g_string_append_printf(args, " -nic socket,id=c9p%d,fd=%d",
                               5 + i, sv[i][1]);
    }
    qts = qtest_init(args->str);
    for (int i = 0; i < 4; i++) {
        close(sv[i][1]);
    }
    switch_setup(qts, 5, 8);
    for (int i = 0; i < 4; i++) {
        sock_send_to(sv[i][0], 0xff, 5 + i);
        qtest_clock_step(qts, 10000);
        for (int j = 0; j < 4; j++) {
            if (j != i) {
                g_assert_cmpuint(sock_count(sv[j][0], 0xff, 5 + i, 2000),
                                 ==, 1);
            }
        }
    }
    qtest_clock_step(qts, 100000);
    wr(qts, b, NU_STAT_PORT_EN, (1u << 5) | (1u << 7));
    wr(qts, b, PN_PORT_VLAN(7), (rd(qts, b, PN_PORT_VLAN(7)) & 0x1fff) |
       (1u << 13));
    wr(qts, b, PN_PORT_VLAN(8), rd(qts, b, PN_PORT_VLAN(8)) & 0x1fff);
    wr(qts, b, PN_CONTROL(5), rd(qts, b, PN_CONTROL(5)) | (1u << 16));
    wr(qts, b, NU_CONTROL, rd(qts, b, NU_CONTROL) | (1u << 17));

    est_iet_round(qts, sv, true);
    est_iet_round(qts, sv, false);

    qtest_quit(qts);
    for (int i = 0; i < 4; i++) {
        close(sv[i][0]);
    }
}

/* Frames of any address on @fd within @ms, then none more within 30 ms. */
static unsigned sock_count_any(int fd, int ms)
{
    struct pollfd pfd = { .fd = fd, .events = POLLIN };
    uint8_t b[1600];
    unsigned n = 0;
    uint32_t len;

    while (poll(&pfd, 1, n ? 30 : ms) == 1) {
        g_assert_cmpint(read(fd, b, 4), ==, 4);
        len = ldl_be_p(b);
        g_assert_cmpuint(len, >=, 60);
        g_assert_cmpuint(len, <=, sizeof(b));
        g_assert_cmpint(read(fd, b, len), ==, len);
        n++;
    }
    return n;
}

/*
 * TRM SPRUJ52E 12.2.2.3.6.1.14: several source ports may be mirrored at
 * once (ALE_CONTROL MIRROR_SEN, PORTCTL MIRROR_SP on each), with the
 * bandwidth of the mirror port (MIRROR_TOP) possibly suffering. With
 * "line-rate" on, all ports at 1000 Mb/s: port 6 mirrored alone, port 5
 * (MIRROR_TOP) carries every copy; ports 6 and 7 mirrored at once, each
 * sending at its full line rate, port 5 gets two frames per wire time,
 * sends one, and past its TX FIFO drops the rest, while the frames' own
 * destinations get them all.
 */
static void test_mirror_bandwidth(void)
{
    g_autoptr(GString) args = g_string_new("-machine j784s4-evm,"
        T1_PHY(5, "rtl9010", 9, "0x0a0b1010", 1000)
        T1_PHY(6, "rtl9010", 10, "0x0a0b1010", 1000)
        T1_PHY(7, "rtl9010", 11, "0x0a0b1010", 1000)
        T1_PHY(8, "rtl9010", 12, "0x0a0b1010", 1000)
        "cpsw9g-port1-phy=none,cpsw9g-port2-phy=none,"
        "cpsw9g-port3-phy=none,cpsw9g-port4-phy=none "
        "-global ti-k3-cpsw.line-rate=on " NICS);
    const unsigned n = 12;
    uint64_t b = CPSW9G;
    int sv[4][2];
    QTestState *qts;
    unsigned got5, got6, got7, drops;

    for (int p = 1; p <= 4; p++) {
        g_string_append_printf(args, " -nic user,id=c9p%d", p);
    }
    for (int i = 0; i < 4; i++) {
        g_assert_cmpint(socketpair(PF_UNIX, SOCK_STREAM, 0, sv[i]), ==, 0);
        g_string_append_printf(args, " -nic socket,id=c9p%d,fd=%d",
                               5 + i, sv[i][1]);
    }
    qts = qtest_init(args->str);
    for (int i = 0; i < 4; i++) {
        close(sv[i][1]);
    }
    switch_setup(qts, 5, 8);
    for (int i = 0; i < 4; i++) {
        sock_send_to(sv[i][0], 0xff, 5 + i);
        qtest_clock_step(qts, 10000);
        for (int j = 0; j < 4; j++) {
            if (j != i) {
                g_assert_cmpuint(sock_count(sv[j][0], 0xff, 5 + i, 2000),
                                 ==, 1);
            }
        }
    }
    qtest_clock_step(qts, 100000);

    /* MIRROR_SEN, MIRROR_TOP port 5; port 6 MIRROR_SP */
    wr(qts, b, ALE_CONTROL, ALE_CTL_ENABLE | ALE_CTL_VLAN_AWARE |
       (1u << 10) | (5u << 16));
    wr(qts, b, ALE_PORTCTL(6), PORT_FWD | (1u << 7));

    /* one source at its line rate: every copy on the mirror port */
    for (unsigned k = 0; k < n; k++) {
        sock_send_to(sv[1][0], 7, 6);
    }
    got7 = sock_count(sv[2][0], 7, 6, 2000);
    got5 = sock_count_any(sv[0][0], 2000);
    for (unsigned k = 0; k < 4 * n; k++) {
        qtest_clock_step(qts, LR_1G_NS);
        got7 += sock_count(sv[2][0], 7, 6, 0);
        got5 += sock_count_any(sv[0][0], 0);
    }
    qtest_clock_step(qts, 100000);
    got7 += sock_count(sv[2][0], 7, 6, 200);
    got5 += sock_count_any(sv[0][0], 200);
    g_assert_cmpuint(got7, ==, n);
    g_assert_cmpuint(got5, ==, n);
    g_assert_cmpuint(pace_prop(qts, "x-pace-drops"), ==, 0);

    /* ports 6 and 7 mirrored at once, both at their line rate */
    wr(qts, b, ALE_PORTCTL(7), PORT_FWD | (1u << 7));
    for (unsigned k = 0; k < n; k++) {
        sock_send_to(sv[1][0], 7, 6);
        sock_send_to(sv[2][0], 6, 7);
    }
    got7 = sock_count(sv[2][0], 7, 6, 2000);
    got6 = sock_count(sv[1][0], 6, 7, 2000);
    got5 = sock_count_any(sv[0][0], 2000);
    for (unsigned k = 0; k < 4 * n; k++) {
        qtest_clock_step(qts, LR_1G_NS);
        got7 += sock_count(sv[2][0], 7, 6, 0);
        got6 += sock_count(sv[1][0], 6, 7, 0);
        got5 += sock_count_any(sv[0][0], 0);
    }
    qtest_clock_step(qts, 100000);
    got7 += sock_count(sv[2][0], 7, 6, 200);
    got6 += sock_count(sv[1][0], 6, 7, 200);
    got5 += sock_count_any(sv[0][0], 200);
    drops = pace_prop(qts, "x-pace-drops");
    g_assert_cmpuint(got7, ==, n);
    g_assert_cmpuint(got6, ==, n);
    g_assert_cmpuint(drops, >, 0);
    g_assert_cmpuint(got5, <, 2 * n);
    g_assert_cmpuint(got5 + drops, ==, 2 * n);

    qtest_quit(qts);
    for (int i = 0; i < 4; i++) {
        close(sv[i][0]);
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
#ifdef CONFIG_SLIRP
    qtest_add_func("/ti-k3-cpsw/resets", test_resets);
    qtest_add_func("/ti-k3-cpsw/iet-est", test_iet_est);
    qtest_add_func("/ti-k3-cpsw/regs-masks", test_regs_masks);
    qtest_add_func("/ti-k3-cpsw/mdio", test_mdio);
    qtest_add_func("/ti-k3-cpsw/link", test_link);
    qtest_add_func("/ti-k3-cpsw/mac", test_mac);
    qtest_add_func("/ti-k3-cpsw/stats", test_stats);
    qtest_add_func("/ti-k3-cpsw/cpts", test_cpts);
    qtest_add_func("/ti-k3-cpsw/rx-maxlen", test_rx_maxlen);
    qtest_add_func("/ti-k3-cpsw/cpsw9g", test_cpsw9g);
    qtest_add_func("/ti-k3-cpsw/ale-lld-size", test_ale_lld_size);
    qtest_add_func("/ti-k3-cpsw/cpsw9g-generic", test_cpsw9g_generic);
    qtest_add_func("/ti-k3-cpsw/cpsw9g-t1-phys", test_cpsw9g_t1_phys);
    qtest_add_func("/ti-k3-cpsw/t1-board-mdio-scan", test_t1_board_mdio_scan);
    qtest_add_func("/ti-k3-cpsw/t1-board-link-irq", test_t1_board_link_irq);
    qtest_add_func("/ti-k3-cpsw/switch", test_switch);
    qtest_add_func("/ti-k3-cpsw/untag-pad", test_untag_pad);
    qtest_add_func("/ti-k3-cpsw/est-gate", test_est_gate);
    qtest_add_func("/ti-k3-cpsw/tx-queue-order", test_tx_queue_order);
    qtest_add_func("/ti-k3-cpsw/est-fill", test_est_fill);
    qtest_add_func("/ti-k3-cpsw/ptp-rx", test_ptp_rx);
    qtest_add_func("/ti-k3-cpsw/ptp-rx-tags", test_ptp_rx_tags);
    qtest_add_func("/ti-k3-cpsw/estf-cycle", test_estf_cycle);
    qtest_add_func("/ti-k3-cpsw/est-ts", test_est_ts);
    qtest_add_func("/ti-k3-cpsw/est-onebuf", test_est_onebuf);
    qtest_add_func("/ti-k3-cpsw/mdio-manual", test_mdio_manual);
    qtest_add_func("/ti-k3-cpsw/stat-pend-diag", test_stat_pend_diag);
    qtest_add_func("/ti-k3-cpsw/stub-groups", test_stub_groups);
    qtest_add_func("/ti-k3-cpsw/policer-stats", test_policer_stats);
    qtest_add_func("/ti-k3-cpsw/dscp-classify", test_dscp_classify);
    qtest_add_func("/ti-k3-cpsw/sgmii", test_sgmii);
    qtest_add_func("/ti-k3-cpsw/port-mode", test_port_mode);
    qtest_add_func("/ti-k3-cpsw/port-mode-bad", test_port_mode_bad);
    qtest_add_func("/ti-k3-cpsw/cpsw2g-mode-sel", test_cpsw2g_mode_sel);
    qtest_add_func("/ti-k3-cpsw/hub-loop", test_hub_loop);
#endif
    qtest_add_func("/ti-k3-cpsw/no-backend", test_no_backend);
    qtest_add_func("/ti-k3-cpsw/line-rate", test_line_rate);
    qtest_add_func("/ti-k3-cpsw/iet-preempt", test_iet_preempt);
    qtest_add_func("/ti-k3-cpsw/est-preempt", test_est_iet);
    qtest_add_func("/ti-k3-cpsw/mirror-bandwidth", test_mirror_bandwidth);
    return g_test_run();
}
