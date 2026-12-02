/*
 * QTest: the Kowalski example board, docs/config/j7/kowalski.cfg, a
 * made-up networked board given to j784s4-evm as configuration only.
 * Each part answers where the file puts it:
 *  - part: TDA4VH88, WKUP_CTRL_MMR0 JTAG_USER_ID 0x2bc00005;
 *  - MDIO: the DP83867s at 0 on MCU_CPSW0 and main CPSW1; on CPSW9G the
 *    1000BASE-T1 PHY at 1 (master), the 2.5G clause 45 PHY at 2, the
 *    VSC8514 at 0x10-0x13, nothing else;
 *  - wkup_i2c0: TPS6594 at 0x48 (DEV_REV), the board ID EEPROM at 0x50,
 *    TMP1075 at 0x4f (device ID, the board's 41.5 C after the first
 *    conversion), TPS389006 at 0x30 (its own address register, NIRQ
 *    released), the 24C02 at 0x51 (blank, written and read back, 256
 *    bytes wide);
 *  - CAN: both TJA1043s in Standby at power-on, Normal with STB_N and EN
 *    high on their wkup_gpio0 pins, ERR_N on its pin; a frame each way
 *    between mcu_mcan0 and mcu_mcan1 on the board's bus, none through a
 *    transceiver put back in Standby;
 *  - OSPI1: the flash's JEDEC ID and its SFDP signature (MT25QU512A).
 *
 * The configuration file is read as readconfig-test reads QEMU's own:
 * by a path under docs/config, which configure links into the build tree.
 * pad-electrical=off on the command line lets the GPIO outputs drive their
 * pads without a pinmux (TI's R5 SPL would program it on a real board).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define CFG                 "docs/config/j7/kowalski.cfg"

/* part */
#define WKUP_JTAG_USER_ID   0x43000018ULL

/* MDIO (CPSW MDIO module at +0xf00) */
#define MCU_CPSW            0x46000000ULL
#define MAIN_CPSW1          0x0c200000ULL
#define CPSW9G              0x0c000000ULL
#define MDIO_CONTROL        0xf04
#define MDIO_ALIVE          0xf08
#define MDIO_USER_ACCESS0   0xf80
#define UA_GO               (1u << 31)
#define UA_WRITE            (1u << 30)
#define UA_ACK              (1u << 29)
#define MDIO_ENABLE         (1u << 30)

/* wkup_i2c0, OMAP I2C V2 registers */
#define I2C                 0x42120000ULL
#define I2C_SYSC            0x10
#define I2C_IRQSTATUS_RAW   0x24
#define I2C_SYSS            0x90
#define I2C_CNT             0x98
#define I2C_DATA            0x9c
#define I2C_CON             0xa4
#define I2C_SA              0xac
#define I2C_SYSC_SRST       (1 << 1)
#define I2C_STAT_NACK       (1 << 1)
#define I2C_CON_EN          (1 << 15)
#define I2C_CON_MST         (1 << 10)
#define I2C_CON_TRX         (1 << 9)
#define I2C_CON_STP         (1 << 1)
#define I2C_CON_STT         (1 << 0)

#define PMIC_A              0x48
#define BOARD_ID            0x50
#define TMP1075             0x4f
#define TPS389006           0x30
#define EE24C02             0x51

/* wkup_gpio0: set k = pins 32k..32k+31; DIR, OUT, SET, CLR, IN */
#define WKUP_GPIO0          0x42110000ULL
#define GSET(k)             (0x10 + 0x28 * (k))
#define G_SET               0x08
#define G_CLR               0x0c
#define G_IN                0x10

#define TRCV(n)             "/machine/mcan-mcu" #n "-transceiver"

/* mcu_mcan0 and mcu_mcan1: subsystem, core and message RAM */
#define MCAN_SS(n)          (0x40520000ULL + (n) * 0x40000)
#define MCAN_CORE(n)        (MCAN_SS(n) + 0x8000)
#define MCAN_MRAM(n)        (MCAN_SS(n) - 0x20000)
#define CCCR                0x18
#define SIDFC               0x84
#define XIDFC               0x88
#define RXF0C               0xa0
#define RXF0S               0xa4
#define RXF0A               0xa8
#define RXESC               0xbc
#define TXBC                0xc0
#define TXFQS               0xc4
#define TXESC               0xc8
#define TXBAR               0xd0
#define RXF0_OFF            0x0400
#define TXB_OFF             0x3b00
#define ELEM                72

/* OSPI1: Cadence registers and the direct-access data window */
#define OSPI1               0x47050000ULL
#define OSPI1_DATA          0x700000000ULL
#define DEV_INSTR_RD        0x04
#define DEV_SIZE            0x14
#define CMD_CTRL            0x90
#define CMD_RD_LO           0xa0
#define CMD_RD_HI           0xa4
#define CMD_OPCODE(op)      ((uint32_t)(op) << 24)
#define CMD_RD(n)           ((1u << 23) | (((n) - 1) << 20))
#define CMD_EXEC            1u
#define INSTR_DUMMY(c)      ((uint32_t)(c) << 24)
#define RDID                0x9f
#define RDSFDP              0x5a

static QTestState *start(void)
{
    QTestState *qts = qtest_init("-readconfig " CFG " "
                                 "-machine pad-electrical=off "
                                 "-global ti-k3-i2c.bus-timing=off "
                                 "-global m_can.timing=instant "
                                 "-global m_can.force-ack=on "
                                 "-nic user -nic user -nic user -nic user "
                                 "-nic user -nic user -nic user -nic user "
                                 "-nic user -nic user");

    qtest_writew(qts, I2C + I2C_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, I2C + I2C_SYSS);
    return qts;
}

/* part */

static void test_part(void)
{
    QTestState *qts = start();

    g_assert_cmphex(qtest_readl(qts, WKUP_JTAG_USER_ID), ==, 0x2bc00005);
    qtest_quit(qts);
}

/* MDIO */

static uint32_t mdio(QTestState *qts, uint64_t b, bool write, unsigned phy,
                     unsigned reg, uint16_t data)
{
    qtest_writel(qts, b + MDIO_USER_ACCESS0, UA_GO | (write ? UA_WRITE : 0) |
                 (reg << 21) | (phy << 16) | data);
    return qtest_readl(qts, b + MDIO_USER_ACCESS0);
}

static uint16_t phy_rd(QTestState *qts, uint64_t b, unsigned phy,
                       unsigned reg)
{
    uint32_t v = mdio(qts, b, false, phy, reg, 0);

    g_assert_cmphex(v & (UA_GO | UA_ACK), ==, UA_ACK);
    return v & 0xffff;
}

/* clause 45 register through registers 13/14 */
static uint16_t mmd_rd(QTestState *qts, uint64_t b, unsigned phy,
                       unsigned devad, unsigned reg)
{
    mdio(qts, b, true, phy, 13, devad);
    mdio(qts, b, true, phy, 14, reg);
    mdio(qts, b, true, phy, 13, 0x4000 | devad);
    return phy_rd(qts, b, phy, 14);
}

static void test_mdio(void)
{
    QTestState *qts = start();
    static const uint64_t cpsw2g[] = { MCU_CPSW, MAIN_CPSW1 };

    /* DP83867 at 0 on the two CPSW2Gs (EVM default) */
    for (int i = 0; i < ARRAY_SIZE(cpsw2g); i++) {
        qtest_writel(qts, cpsw2g[i] + MDIO_CONTROL, MDIO_ENABLE | 0xc7);
        g_assert_cmphex(phy_rd(qts, cpsw2g[i], 0, 2), ==, 0x2000);
        g_assert_cmphex(phy_rd(qts, cpsw2g[i], 0, 3), ==, 0xa231);
    }

    qtest_writel(qts, CPSW9G + MDIO_CONTROL, MDIO_ENABLE | 0xc7);
    /* PHYs at 1, 2 and 0x10-0x13 only */
    g_assert_cmphex(qtest_readl(qts, CPSW9G + MDIO_ALIVE), ==, 0x000f0006);
    g_assert_cmphex(mdio(qts, CPSW9G, false, 3, 2, 0) & UA_ACK, ==, 0);

    /* port 1: 1000BASE-T1 with the board's ID, master */
    g_assert_cmphex(phy_rd(qts, CPSW9G, 1, 2), ==, 0x0abc);
    g_assert_cmphex(phy_rd(qts, CPSW9G, 1, 3), ==, 0xd101);
    g_assert_cmphex(mmd_rd(qts, CPSW9G, 1, 1, 7), ==, 0x003d);
    g_assert_cmphex(mmd_rd(qts, CPSW9G, 1, 1, 2100) & 0x4000, ==, 0x4000);

    /* port 2: 2.5GBASE-T class clause 45 PHY, its ID in the PMA too */
    g_assert_cmphex(phy_rd(qts, CPSW9G, 2, 2), ==, 0x0abc);
    g_assert_cmphex(phy_rd(qts, CPSW9G, 2, 3), ==, 0xd201);
    g_assert_cmphex(mmd_rd(qts, CPSW9G, 2, 1, 2), ==, 0x0abc);
    g_assert_cmphex(mmd_rd(qts, CPSW9G, 2, 1, 7), ==, 0x0030);

    /* ports 5-8: VSC8514 (0x0007067x) */
    for (unsigned a = 0x10; a <= 0x13; a++) {
        g_assert_cmphex(phy_rd(qts, CPSW9G, a, 2), ==, 0x0007);
        g_assert_cmphex(phy_rd(qts, CPSW9G, a, 3) & 0xfff0, ==, 0x0670);
    }
    qtest_quit(qts);
}

/* I2C */

/* Returns true if every byte was acknowledged. */
static bool i2c_tx(QTestState *qts, uint8_t addr, const uint8_t *b, int n,
                   bool stop)
{
    bool ack;

    qtest_writew(qts, I2C + I2C_SA, addr);
    qtest_writew(qts, I2C + I2C_CNT, n);
    qtest_writew(qts, I2C + I2C_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_TRX | I2C_CON_STT |
                 (stop ? I2C_CON_STP : 0));
    for (int i = 0; i < n; i++) {
        qtest_writew(qts, I2C + I2C_DATA, b[i]);
    }
    ack = !(qtest_readw(qts, I2C + I2C_IRQSTATUS_RAW) & I2C_STAT_NACK);
    if (!ack) {
        qtest_writew(qts, I2C + I2C_SYSC, I2C_SYSC_SRST);
        (void)qtest_readw(qts, I2C + I2C_SYSS);
    }
    return ack;
}

/* Write the n_off offset bytes, then read n bytes (repeated start). */
static void i2c_rd(QTestState *qts, uint8_t addr, const uint8_t *off,
                   int n_off, uint8_t *b, int n)
{
    g_assert_true(i2c_tx(qts, addr, off, n_off, false));
    qtest_writew(qts, I2C + I2C_CNT, n);
    qtest_writew(qts, I2C + I2C_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT | I2C_CON_STP);
    for (int i = 0; i < n; i++) {
        b[i] = qtest_readw(qts, I2C + I2C_DATA) & 0xff;
    }
}

static uint8_t rd8(QTestState *qts, uint8_t addr, uint8_t reg)
{
    uint8_t v;

    i2c_rd(qts, addr, &reg, 1, &v, 1);
    return v;
}

/* TMP1075 registers are 16 bits, MSB first */
static uint16_t rd16(QTestState *qts, uint8_t addr, uint8_t reg)
{
    uint8_t b[2];

    i2c_rd(qts, addr, &reg, 1, b, 2);
    return b[0] << 8 | b[1];
}

static bool qom_bool(QTestState *qts, const char *path, const char *prop)
{
    QDict *r = qtest_qmp(qts, "{'execute':'qom-get','arguments':{"
                         "'path':%s,'property':%s}}", path, prop);
    bool v = qdict_get_bool(r, "return");

    qobject_unref(r);
    return v;
}

static void test_i2c(void)
{
    QTestState *qts = start();
    static const uint8_t zero2[2] = { 0, 0 };
    static const uint8_t wr[5] = { 0x10, 0x4b, 0x6f, 0x77, 0x61 };
    uint8_t b[4];

    /* the EVM's own: PMIC-A and the board ID EEPROM (2-byte offsets) */
    g_assert_cmphex(rd8(qts, PMIC_A, 0x01), ==, 0x82);          /* DEV_REV */
    i2c_rd(qts, BOARD_ID, zero2, 2, b, 4);
    g_assert_cmphex(b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24,
                    ==, 0xee3355aa);

    /* TMP1075: DIEID; TEMP 0 before the first conversion, 41.5 C after */
    g_assert_cmphex(rd16(qts, TMP1075, 0x0f), ==, 0x7500);
    g_assert_cmphex(rd16(qts, TMP1075, 0x00), ==, 0);
    qtest_clock_step(qts, 10 * 1000 * 1000);
    g_assert_cmphex(rd16(qts, TMP1075, 0x00), ==, (41500 * 16 / 1000) << 4);

    /* TPS389006: its own address in I2CADDR, NIRQ released */
    g_assert_cmphex(rd8(qts, TPS389006, 0xf9), ==, TPS389006);
    g_assert_cmphex(rd8(qts, TPS389006, 0xf3), ==, 0x3f);       /* PROT_MON */
    g_assert_true(qom_bool(qts, "/machine/peripheral/svs", "nirq"));

    /* 24C02: blank, a write read back, one-byte offsets that wrap at 256 */
    i2c_rd(qts, EE24C02, zero2, 1, b, 4);
    g_assert_cmphex(b[0] | b[1] | b[2] | b[3], ==, 0);
    g_assert_true(i2c_tx(qts, EE24C02, wr, sizeof(wr), true));
    i2c_rd(qts, EE24C02, wr, 1, b, 4);
    g_assert_cmpmem(b, 4, wr + 1, 4);
    g_assert_true(i2c_tx(qts, EE24C02, (const uint8_t[]){ 0xff, 0x5a, 0xa5 },
                         3, true));
    i2c_rd(qts, EE24C02, (const uint8_t[]){ 0xff }, 1, b, 2);
    g_assert_cmphex(b[0], ==, 0x5a);
    i2c_rd(qts, EE24C02, zero2, 1, b, 1);
    g_assert_cmphex(b[0], ==, 0xa5);                /* wrapped to 0 */

    /* nothing at the other addresses the board leaves free */
    g_assert_false(i2c_tx(qts, 0x52, zero2, 1, true));
    qtest_quit(qts);
}

/* CAN */

static char *trcv_mode(QTestState *qts, const char *path)
{
    QDict *r = qtest_qmp(qts, "{'execute':'qom-get','arguments':{"
                         "'path':%s,'property':'mode'}}", path);
    char *m = g_strdup(qdict_get_str(r, "return"));

    qobject_unref(r);
    return m;
}

static void assert_mode(QTestState *qts, const char *path, const char *want)
{
    g_autofree char *m = trcv_mode(qts, path);

    g_assert_cmpstr(m, ==, want);
}

/* the cfg's pins: STB_N, EN outputs and ERR_N input of each transceiver */
static const struct {
    const char *path;
    int stb_n, en, err_n;
} trcv[2] = {
    { TRCV(0), 69, 70, 66 },
    { TRCV(1), 2, 3, 4 },
};

static void gpio(QTestState *qts, int pin, int reg, bool val)
{
    if (reg == G_SET && !val) {
        reg = G_CLR;
    }
    qtest_writel(qts, WKUP_GPIO0 + GSET(pin / 32) + reg, 1u << (pin % 32));
}

static bool gpio_in(QTestState *qts, int pin)
{
    return qtest_readl(qts, WKUP_GPIO0 + GSET(pin / 32) + G_IN) &
           (1u << (pin % 32));
}

static void gpio_out(QTestState *qts, int pin)
{
    uint64_t dir = WKUP_GPIO0 + GSET(pin / 32);

    qtest_writel(qts, dir, qtest_readl(qts, dir) & ~(1u << (pin % 32)));
}

/* Normal: EN, then STB_N high; Standby: EN, then STB_N low */
static void trcv_set(QTestState *qts, int t, bool normal)
{
    gpio(qts, trcv[t].en, G_SET, normal);
    gpio(qts, trcv[t].stb_n, G_SET, normal);
}

static void mcan_up(QTestState *qts, int n)
{
    uint64_t c = MCAN_CORE(n);

    qtest_writel(qts, c + CCCR, 1);
    qtest_writel(qts, c + CCCR, 3);
    qtest_writel(qts, c + SIDFC, 0);
    qtest_writel(qts, c + XIDFC, 0x200);
    qtest_writel(qts, c + RXF0C, RXF0_OFF | 64 << 16);
    qtest_writel(qts, c + TXBC, TXB_OFF | 32 << 24);
    qtest_writel(qts, c + RXESC, 0x777);
    qtest_writel(qts, c + TXESC, 7);
    qtest_writel(qts, c + CCCR, 0);
}

static void mcan_tx(QTestState *qts, int n, uint32_t id)
{
    int put = (qtest_readl(qts, MCAN_CORE(n) + TXFQS) >> 16) & 0x1f;
    uint64_t a = MCAN_MRAM(n) + TXB_OFF + put * ELEM;

    qtest_writel(qts, a, id << 18);
    qtest_writel(qts, a + 4, 1 << 16);
    qtest_writel(qts, a + 8, 0x5a);
    qtest_writel(qts, MCAN_CORE(n) + TXBAR, 1u << put);
}

/* frames in n's RX FIFO0, popped; *id the last one's */
static int mcan_rx(QTestState *qts, int n, uint32_t *id)
{
    uint64_t c = MCAN_CORE(n);
    int fill = qtest_readl(qts, c + RXF0S) & 0x7f;

    for (int i = 0; i < fill; i++) {
        int gi = (qtest_readl(qts, c + RXF0S) >> 8) & 0x3f;

        *id = (qtest_readl(qts, MCAN_MRAM(n) + RXF0_OFF + gi * ELEM) >> 18) &
              0x7ff;
        qtest_writel(qts, c + RXF0A, gi);
    }
    return fill;
}

static void test_can(void)
{
    QTestState *qts = start();
    uint32_t id = 0;

    for (int t = 0; t < 2; t++) {
        /* power-on: STB_N = EN = 0 */
        assert_mode(qts, trcv[t].path, "standby");
        gpio_out(qts, trcv[t].stb_n);
        gpio_out(qts, trcv[t].en);
        trcv_set(qts, t, true);
        assert_mode(qts, trcv[t].path, "normal");
        /* ERR_N reaches its pin */
        g_assert_cmpint(gpio_in(qts, trcv[t].err_n), ==,
                        qom_bool(qts, trcv[t].path, "err-n"));
        mcan_up(qts, t);
    }

    /* one frame each way on the board's bus */
    mcan_tx(qts, 0, 0x123);
    g_assert_cmpint(mcan_rx(qts, 1, &id), ==, 1);
    g_assert_cmphex(id, ==, 0x123);
    mcan_tx(qts, 1, 0x456);
    g_assert_cmpint(mcan_rx(qts, 0, &id), ==, 1);
    g_assert_cmphex(id, ==, 0x456);

    /* mcu_mcan1's transceiver in Standby: nothing reaches it */
    trcv_set(qts, 1, false);
    assert_mode(qts, TRCV(1), "standby");
    mcan_tx(qts, 0, 0x124);
    g_assert_cmpint(mcan_rx(qts, 1, &id), ==, 0);
    qtest_quit(qts);
}

/* OSPI1 */

static void test_ospi1(void)
{
    QTestState *qts = start();
    static const uint8_t want[6] = { 0x20, 0xbb, 0x20, 0x10, 0x44, 0x00 };
    uint32_t size;
    uint64_t id;

    qtest_writel(qts, OSPI1 + CMD_CTRL, CMD_OPCODE(RDID) | CMD_RD(6) |
                 CMD_EXEC);
    g_assert_cmphex(qtest_readl(qts, OSPI1 + CMD_CTRL) & CMD_EXEC, ==, 0);
    id = qtest_readl(qts, OSPI1 + CMD_RD_LO) |
         (uint64_t)qtest_readl(qts, OSPI1 + CMD_RD_HI) << 32;
    for (int i = 0; i < 6; i++) {
        g_assert_cmphex((id >> (8 * i)) & 0xff, ==, want[i]);
    }

    /* SFDP by a direct read: 3-byte address, 8 dummy cycles */
    size = qtest_readl(qts, OSPI1 + DEV_SIZE);
    qtest_writel(qts, OSPI1 + DEV_SIZE, (size & ~0xfu) | 2);
    qtest_writel(qts, OSPI1 + DEV_INSTR_RD, RDSFDP | INSTR_DUMMY(8));
    g_assert_cmphex(qtest_readl(qts, OSPI1_DATA), ==, 0x50444653);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-kowalski/part", test_part);
    qtest_add_func("/j784s4-kowalski/mdio", test_mdio);
    qtest_add_func("/j784s4-kowalski/i2c", test_i2c);
    qtest_add_func("/j784s4-kowalski/can", test_can);
    qtest_add_func("/j784s4-kowalski/ospi1", test_ospi1);
    return g_test_run();
}
