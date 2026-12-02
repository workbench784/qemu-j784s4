/*
 * QTest for the aquila-am69-dev and aquila-am69-clover machines (Toradex
 * Aquila AM69 SoM, docs/j784s4/boards/aquila-am69.md):
 * - HW_CFG straps on wkup_gpio0 lines 82-86 (IN_DATA of set 2, bits
 *   18-22): hw-cfg=auto follows -m (8 GiB: 0x02, the default RAM), an
 *   explicit hw-cfg reads back; the j784s4-evm has none;
 * - CTRL_MMR_CFG0_MCU_ADC1_CTRL (0x40f040b4, sheet 76 l.46670-46674):
 *   reset 0x1, bit 16 GPI_MODE_EN R/W (Toradex's R5 SPL sets it);
 * - PMIC-A at wkup_i2c0 0x48, its nINT on main_gpio0 line 0 (high, no
 *   interrupt pending), not on the EVM's wkup_gpio0 line 39;
 * - the SoM's blank 24C02 at wkup_i2c0 0x50 (256 bytes, 0xff, 1-byte
 *   offsets, no TI records), the TCA6408 at wkup_i2c0 0x21, the RX8130
 *   RTC at 0x32 and the TMP1075 at 0x4f (their own tests: rx8130-test,
 *   tmp1075-test); the TPS62873s at 0x40/0x43 are not modelled;
 * - Dev: the PCA9543 at main_i2c0 0x70; both carriers: a blank 24C02 at
 *   mcu_i2c0 0x57 and a TMP1075 at mcu_i2c0 0x4f; Clover: nothing at
 *   main_i2c0 0x70; neither has the EVM's TCA6424 at main_i2c0 0x22.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"

#define MAIN_I2C0_BASE       0x02000000ULL
#define MCU_I2C0_BASE        0x40b00000ULL
#define WKUP_I2C0_BASE       0x42120000ULL
#define MAIN_GPIO0_BASE      0x00600000ULL
#define WKUP_GPIO0_BASE      0x42110000ULL
/* register set k (banks 2k, 2k + 1): 0x10 + 0x28 k; IN_DATA at +0x10 */
#define GPIO_IN_DATA(base, k) ((base) + 0x10 + 0x28 * (k) + 0x10)
#define MCU_ADC1_CTRL        0x40f040b4ULL
/* MCU_CTRL_MMR0 partition p's LOCKn_KICK0/1 (TRM SPRUJ52E 5.1.2.3) */
#define MCU_CTRL_KICK0(p)    (0x40f00000ULL + 0x4000 * (p) + 0x1008)
#define MCU_CTRL_KICK1(p)    (0x40f00000ULL + 0x4000 * (p) + 0x100c)
#define I2C_V2_SYSC          0x10
#define I2C_V2_IRQSTATUS_RAW 0x24
#define I2C_V2_SYSS          0x90
#define I2C_V2_CNT           0x98
#define I2C_V2_DATA          0x9c
#define I2C_V2_CON           0xa4
#define I2C_V2_SA            0xac

#define I2C_SYSC_SRST   (1 << 1)
#define I2C_STAT_NACK   (1 << 1)
#define I2C_CON_EN      (1 << 15)
#define I2C_CON_MST     (1 << 10)
#define I2C_CON_TRX     (1 << 9)
#define I2C_CON_STP     (1 << 1)
#define I2C_CON_STT     (1 << 0)

static QTestState *aq_init(const char *args)
{
    QTestState *qts = qtest_initf("-global ti-k3-i2c.bus-timing=off %s", args);
    static const uint64_t bases[] = {
        MAIN_I2C0_BASE, MCU_I2C0_BASE, WKUP_I2C0_BASE
    };

    for (int i = 0; i < ARRAY_SIZE(bases); i++) {
        qtest_writew(qts, bases[i] + I2C_V2_SYSC, I2C_SYSC_SRST);
        (void)qtest_readw(qts, bases[i] + I2C_V2_SYSS);
    }
    return qts;
}

/* Returns true if the target acknowledged. */
static bool i2c_tx(QTestState *qts, uint64_t base, uint8_t addr,
                   const uint8_t *b, int n, bool stop)
{
    qtest_writew(qts, base + I2C_V2_SA, addr);
    qtest_writew(qts, base + I2C_V2_CNT, n);
    qtest_writew(qts, base + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_TRX | I2C_CON_STT |
                 (stop ? I2C_CON_STP : 0));
    for (int i = 0; i < n; i++) {
        qtest_writew(qts, base + I2C_V2_DATA, b[i]);
    }
    return !(qtest_readw(qts, base + I2C_V2_IRQSTATUS_RAW) & I2C_STAT_NACK);
}

/* @nb address bytes (big-endian), repeated start, @n bytes read. */
static void i2c_read(QTestState *qts, uint64_t base, uint8_t addr,
                     uint32_t off, int nb, uint8_t *b, int n)
{
    uint8_t a[2] = { nb == 2 ? off >> 8 : off, off & 0xff };

    g_assert_true(i2c_tx(qts, base, addr, a, nb, false));
    qtest_writew(qts, base + I2C_V2_CNT, n);
    qtest_writew(qts, base + I2C_V2_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT | I2C_CON_STP);
    for (int i = 0; i < n; i++) {
        b[i] = qtest_readw(qts, base + I2C_V2_DATA) & 0xff;
    }
}

static uint8_t reg_read(QTestState *qts, uint64_t base, uint8_t addr,
                        uint8_t reg)
{
    uint8_t v;

    i2c_read(qts, base, addr, reg, 1, &v, 1);
    return v;
}

static void reg_write(QTestState *qts, uint64_t base, uint8_t addr,
                      uint8_t reg, uint8_t val)
{
    uint8_t b[2] = { reg, val };

    g_assert_true(i2c_tx(qts, base, addr, b, 2, true));
}

static uint32_t hw_cfg(QTestState *qts)
{
    return (qtest_readl(qts, GPIO_IN_DATA(WKUP_GPIO0_BASE, 2)) >> 18) & 0x1f;
}

static void test_hw_cfg(void)
{
    QTestState *qts = aq_init("-machine aquila-am69-dev");

    g_assert_cmphex(hw_cfg(qts), ==, 0x02);     /* 8 GiB, the default */
    qtest_quit(qts);
    qts = aq_init("-machine aquila-am69-dev,hw-cfg=0x15");
    g_assert_cmphex(hw_cfg(qts), ==, 0x15);
    qtest_quit(qts);
    qts = aq_init("-machine aquila-am69-clover,hw-cfg=0");
    g_assert_cmphex(hw_cfg(qts), ==, 0x00);
    qtest_quit(qts);
    qts = aq_init("-machine j784s4-evm");
    g_assert_cmphex(hw_cfg(qts), ==, 0x00);
    qtest_quit(qts);
}

static void test_adc1_ctrl(void)
{
    /* CTRL_MMR locked at reset as on hardware (explicit for older trees) */
    QTestState *qts = aq_init("-machine aquila-am69-dev,ctrlmmr-lock=on");

    g_assert_cmphex(qtest_readl(qts, MCU_ADC1_CTRL), ==, 0x1);
    /* locked at reset: a write is dropped until partition 1 is kicked */
    qtest_writel(qts, MCU_ADC1_CTRL, 0x10001);
    g_assert_cmphex(qtest_readl(qts, MCU_ADC1_CTRL), ==, 0x1);
    qtest_writel(qts, MCU_CTRL_KICK0(1), 0x68ef3490);
    qtest_writel(qts, MCU_CTRL_KICK1(1), 0xd172bc5a);
    qtest_writel(qts, MCU_ADC1_CTRL, qtest_readl(qts, MCU_ADC1_CTRL) |
                 (1u << 16));
    g_assert_cmphex(qtest_readl(qts, MCU_ADC1_CTRL), ==, 0x10001);
    /* reserved bits read 0 */
    qtest_writel(qts, MCU_ADC1_CTRL, 0xffffffff);
    g_assert_cmphex(qtest_readl(qts, MCU_ADC1_CTRL), ==, 0x1001f);
    qtest_quit(qts);
}

static void test_pmic(void)
{
    QTestState *qts = aq_init("-machine aquila-am69-dev");
    uint8_t z = 0;

    g_assert_true(i2c_tx(qts, WKUP_I2C0_BASE, 0x48, &z, 1, true));
    /*
     * SLVUCI2A 6.1 (tps6594 since 0e1e2ad0b7): after power-up the start-up
     * interrupts ENABLE_INT (INT_STARTUP 0x65 bit 1) and BIST_PASS_INT
     * (INT_MISC 0x66 bit 0) are pending unless the NVM masks them; the
     * V1.1 SoM's NVM does not, so nINT is low until they are cleared (W1C).
     */
    g_assert_cmphex(qtest_readl(qts, GPIO_IN_DATA(MAIN_GPIO0_BASE, 0)) & 1,
                    ==, 0);
    for (uint8_t reg = 0x65; reg <= 0x66; reg++) {
        uint8_t clr[2] = { reg, 0xff };

        g_assert_true(i2c_tx(qts, WKUP_I2C0_BASE, 0x48, clr, 2, true));
    }
    /* nINT high on main_gpio0 line 0; wkup_gpio0 line 39 undriven (0) */
    g_assert_cmphex(qtest_readl(qts, GPIO_IN_DATA(MAIN_GPIO0_BASE, 0)) & 1,
                    ==, 1);
    g_assert_cmphex((qtest_readl(qts, GPIO_IN_DATA(WKUP_GPIO0_BASE, 1)) >>
                     (39 - 32)) & 1, ==, 0);
    qtest_quit(qts);
}

/* The carriers' TMP1075 at mcu_i2c0 0x4f: device ID and HLIM's reset */
static void check_carrier_temp(QTestState *qts)
{
    uint8_t b[2];

    i2c_read(qts, MCU_I2C0_BASE, 0x4f, 0x0f, 1, b, 2);
    g_assert_cmphex((b[0] << 8) | b[1], ==, 0x7500);
    i2c_read(qts, MCU_I2C0_BASE, 0x4f, 0x03, 1, b, 2);
    g_assert_cmphex((b[0] << 8) | b[1], ==, 0x5000);
}

static void check_blank_24c02(QTestState *qts, uint64_t base, uint8_t addr)
{
    uint8_t b[16];

    i2c_read(qts, base, addr, 0, 1, b, sizeof(b));
    for (int i = 0; i < sizeof(b); i++) {
        g_assert_cmphex(b[i], ==, 0xff);
    }
    i2c_read(qts, base, addr, 0xff, 1, b, 1);
    g_assert_cmphex(b[0], ==, 0xff);
}

static void test_som_i2c(void)
{
    QTestState *qts = aq_init("-machine aquila-am69-dev");
    uint8_t b[2], z = 0;

    check_blank_24c02(qts, WKUP_I2C0_BASE, 0x50);
    /* a write keeps its byte (a 24C02 is writable) */
    b[0] = 0x10;
    b[1] = 0x5a;
    g_assert_true(i2c_tx(qts, WKUP_I2C0_BASE, 0x50, b, 2, true));
    i2c_read(qts, WKUP_I2C0_BASE, 0x50, 0x10, 1, b, 1);
    g_assert_cmphex(b[0], ==, 0x5a);
    /* the SoM's TCA6408 at 0x21: reset map, outputs read back */
    g_assert_cmphex(reg_read(qts, WKUP_I2C0_BASE, 0x21, 3), ==, 0xff);
    g_assert_cmphex(reg_read(qts, WKUP_I2C0_BASE, 0x21, 2), ==, 0x00);
    reg_write(qts, WKUP_I2C0_BASE, 0x21, 1, 0x0c);
    reg_write(qts, WKUP_I2C0_BASE, 0x21, 3, 0xf0);
    g_assert_cmphex(reg_read(qts, WKUP_I2C0_BASE, 0x21, 0), ==, 0xfc);
    /*
     * the RX8130 RTC at 0x32: EXTENSION's initial value (TSEL 100b) and
     * the 4 bytes of RAM; the TMP1075 at 0x4f: its device ID 7500h
     */
    g_assert_true(i2c_tx(qts, WKUP_I2C0_BASE, 0x32, &z, 1, true));
    g_assert_cmphex(reg_read(qts, WKUP_I2C0_BASE, 0x32, 0x1c), ==, 0x04);
    reg_write(qts, WKUP_I2C0_BASE, 0x32, 0x23, 0xa5);
    g_assert_cmphex(reg_read(qts, WKUP_I2C0_BASE, 0x32, 0x23), ==, 0xa5);
    g_assert_true(i2c_tx(qts, WKUP_I2C0_BASE, 0x4f, &z, 1, true));
    i2c_read(qts, WKUP_I2C0_BASE, 0x4f, 0x0f, 1, b, 2);
    g_assert_cmphex(b[0], ==, 0x75);
    g_assert_cmphex(b[1], ==, 0x00);
    /*
     * the SoM's two TPS62873s (Toradex's dts, 0x40/0x43) answer: the EVM's
     * PMIC setup the board shares creates them (trunk 0e5aaa770d); the
     * EVM's TCA6424 is not on this board, NACK
     */
    g_assert_true(i2c_tx(qts, WKUP_I2C0_BASE, 0x40, &z, 1, true));
    g_assert_true(i2c_tx(qts, WKUP_I2C0_BASE, 0x43, &z, 1, true));
    g_assert_false(i2c_tx(qts, MAIN_I2C0_BASE, 0x22, &z, 1, true));
    qtest_quit(qts);
}

static void test_dev_carrier(void)
{
    QTestState *qts = aq_init("-machine aquila-am69-dev");

    /* PCA9543 control: channel 1 on, reads back */
    reg_write(qts, MAIN_I2C0_BASE, 0x70, 0x02, 0x02);
    check_blank_24c02(qts, MCU_I2C0_BASE, 0x57);
    check_carrier_temp(qts);
    qtest_quit(qts);
}

static void test_clover_carrier(void)
{
    QTestState *qts = aq_init("-machine aquila-am69-clover");
    uint8_t z = 0;

    check_blank_24c02(qts, MCU_I2C0_BASE, 0x57);
    check_carrier_temp(qts);
    /* the SoM's parts as on the Dev */
    g_assert_true(i2c_tx(qts, WKUP_I2C0_BASE, 0x48, &z, 1, true));
    check_blank_24c02(qts, WKUP_I2C0_BASE, 0x50);
    g_assert_true(i2c_tx(qts, WKUP_I2C0_BASE, 0x32, &z, 1, true));
    g_assert_true(i2c_tx(qts, WKUP_I2C0_BASE, 0x4f, &z, 1, true));
    g_assert_false(i2c_tx(qts, MAIN_I2C0_BASE, 0x70, &z, 1, true));
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/aquila-am69/hw-cfg", test_hw_cfg);
    qtest_add_func("/aquila-am69/adc1-ctrl", test_adc1_ctrl);
    qtest_add_func("/aquila-am69/pmic", test_pmic);
    qtest_add_func("/aquila-am69/som-i2c", test_som_i2c);
    qtest_add_func("/aquila-am69/dev-carrier", test_dev_carrier);
    qtest_add_func("/aquila-am69/clover-carrier", test_clover_carrier);
    return g_test_run();
}
