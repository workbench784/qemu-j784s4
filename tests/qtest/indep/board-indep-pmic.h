/*
 * Independent tests for the board devices: the TPS6594-Q1 PMIC of the
 * J784S4 EVM, shared definitions.
 *
 * Written from TI's documents only:
 *  - TPS6594-Q1 data sheet SLVSEA7B (register map 8.7, features 8.3,
 *    functional modes 8.4, interfaces 8.5, register pages and locks 8.6);
 *  - SLVUCI2A, the user's guide of the EVM's orderable part TPS6594133A-Q1:
 *    NVM settings (chapter 4), PFSM triggers (Table 5-1), I2C sequences
 *    (chapter 6), control mapping (Table 2-5: I2C1 = WKUP_I2C0, I2C2 on
 *    GPIO1/2 = MCU_I2C0);
 *  - TI's device tree: wkup_i2c0 pmic@48 "ti,tps6594-q1", interrupt
 *    WKUP_GPIO0_39 falling edge;
 *  - third reading: Linux drivers/mfd/tps6594-*.c, rtc-tps6594.c,
 *    tps6594-esm.c, tps6594-pfsm.c; U-Boot esm_pmic.c.
 *
 * Pins are reached as a black box through the gpio lists that "info qtree"
 * shows on /machine/pmic-a: in "enable", "gpio"[11], "nerr-mcu",
 * "nerr-soc"; out "nint", "nrstout", "nrstout-soc", "gpio-out"[11].
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef BOARD_INDEP_PMIC_H
#define BOARD_INDEP_PMIC_H

#include "board-indep-common.h"

#define PMIC       "/machine/pmic-a"
#define PM_BUS     BI2C_WKUP0
#define PM_ADDR    0x48        /* dts reg, SLVUCI2A I2C1_ID */
#define PM_WD_ADDR 0x12        /* SLVUCI2A I2C2_ID, on MCU_I2C0 */

/* Page 0 (SLVSEA7B Table 8-23) */
#define DEV_REV            0x01
#define NVM_CODE_1         0x02
#define NVM_CODE_2         0x03
#define BUCK1_CTRL         0x04
#define BUCK1_VOUT_1       0x0e
#define BUCK1_VOUT_2       0x0f
#define BUCK3_CTRL         0x08
#define BUCK1_PG_WINDOW    0x18
#define LDO3_CTRL          0x1f
#define GPIO1_CONF         0x31
#define GPIO_CONF(n)       (0x30 + (n))   /* n = 1..11 */
#define NPWRON_CONF        0x3c
#define GPIO_OUT_1         0x3d
#define GPIO_OUT_2         0x3e
#define GPIO_IN_1          0x3f
#define GPIO_IN_2          0x40
#define FSM_TRIG_MASK_3    0x48
#define MASK_BUCK1_2       0x49
#define MASK_GPIO1_8_FALL  0x4f
#define MASK_GPIO1_8_RISE  0x50
#define MASK_GPIO9_11      0x51
#define MASK_STARTUP       0x52
#define MASK_MISC          0x53
#define MASK_ESM           0x59
#define INT_TOP            0x5a
#define INT_BUCK           0x5b
#define INT_GPIO           0x63
#define INT_GPIO1_8        0x64
#define INT_STARTUP        0x65
#define INT_MISC           0x66
#define INT_MODERATE_ERR   0x67
#define INT_SEVERE_ERR     0x68
#define INT_FSM_ERR        0x69
#define INT_COMM_ERR       0x6a
#define INT_READBACK_ERR   0x6b
#define INT_ESM            0x6c
#define STAT_BUCK1_2       0x6d
#define STAT_STARTUP       0x73
#define CONFIG_1           0x7d
#define ENABLE_DRV_REG     0x80
#define MISC_CTRL          0x81
#define ENABLE_DRV_STAT    0x82
#define RECOV_CNT_REG_1    0x83
#define RECOV_CNT_REG_2    0x84
#define FSM_I2C_TRIGGERS   0x85
#define FSM_NSLEEP_TRIGGERS 0x86
#define USER_SPARE_REGS    0x8e
#define ESM_MCU_START_REG  0x8f
#define ESM_MCU_DELAY1_REG 0x90
#define ESM_MCU_DELAY2_REG 0x91
#define ESM_MCU_MODE_CFG   0x92
#define ESM_MCU_HMAX_REG   0x93
#define ESM_MCU_HMIN_REG   0x94
#define ESM_MCU_LMAX_REG   0x95
#define ESM_MCU_LMIN_REG   0x96
#define ESM_MCU_ERR_CNT_REG 0x97
#define ESM_SOC_START_REG  0x98
#define REGISTER_LOCK      0xa1
#define MANUFACTURING_VER  0xa6
#define SOFT_REBOOT_REG    0xab
#define RTC_SECONDS        0xb5
#define RTC_MINUTES        0xb6
#define RTC_HOURS          0xb7
#define RTC_DAYS           0xb8
#define RTC_MONTHS         0xb9
#define RTC_YEARS          0xba
#define RTC_WEEKS          0xbb
#define ALARM_SECONDS      0xbc
#define RTC_CTRL_1         0xc2
#define RTC_CTRL_2         0xc3
#define RTC_STATUS         0xc4
#define RTC_INTERRUPTS     0xc5
#define RTC_COMP_LSB       0xc6
#define RTC_COMP_MSB       0xc7
#define RTC_RESET_STATUS   0xc8
#define SCRATCH_PAD_REG_1  0xc9
#define SCRATCH_PAD_REG_2  0xca
#define SCRATCH_PAD_REG_3  0xcb

/* Page 4 (watchdog) */
#define WD_ANSWER_REG      0x01
#define WD_QUESTION_ANSW_CNT 0x02
#define WD_WIN1_CFG        0x03
#define WD_WIN2_CFG        0x04
#define WD_LONGWIN_CFG     0x05
#define WD_MODE_REG        0x06
#define WD_QA_CFG          0x07
#define WD_ERR_STATUS      0x08
#define WD_THR_CFG         0x09
#define WD_FAIL_CNT_REG    0x0a

/* bits */
#define TOP_FSM_ERR   0x80
#define TOP_SEVERE    0x40
#define TOP_MODERATE  0x20
#define TOP_MISC      0x10
#define TOP_STARTUP   0x08
#define TOP_GPIO      0x04
#define ST_ENABLE_INT 0x02
#define ST_RTC_INT    0x04
#define ST_SOFT_REBOOT_INT 0x20
#define MISC_BIST_PASS 0x01
#define FSM_WD_INT    0x80
#define FSM_ESM_INT   0x40
#define ESM_MCU_RST   0x20
#define ESM_MCU_FAIL  0x10
#define ESM_MCU_PIN   0x08
#define ESM_SOC_RST   0x04
#define ESM_SOC_FAIL  0x02
#define ESM_SOC_PIN   0x01
#define STAT_NRSTOUT_SOC_IN 0x04
#define STAT_NRSTOUT_IN     0x02
#define STAT_EN_DRV_IN      0x01

#define MS 1000000ll

static inline QTestState *pm_start_args(const char *extra)
{
    QTestState *qts = qtest_initf("-machine j784s4-evm%s -display none "
                                  "-no-shutdown -rtc clock=vm",
                                  extra ? extra : "");

    bi2c_init(qts, BI2C_WKUP0);
    bi2c_init(qts, BI2C_MCU0);
    return qts;
}

static inline QTestState *pm_start(void)
{
    return pm_start_args(NULL);
}

static inline int pm_rd(QTestState *qts, uint8_t reg)
{
    return bi2c_read(qts, PM_BUS, PM_ADDR, reg);
}

static inline bool pm_wr(QTestState *qts, uint8_t reg, uint8_t v)
{
    return bi2c_write(qts, PM_BUS, PM_ADDR, reg, v);
}

/* "Write addr:reg:data:mask" of SLVUCI2A Table 6-1 */
static inline void pm_wrm(QTestState *qts, uint8_t reg, uint8_t v,
                          uint8_t keep)
{
    pm_wr(qts, reg, (pm_rd(qts, reg) & keep) | v);
}

/*
 * The watchdog page.  TI: page 4 answers at I2C2_ID (0x12) on the I2C2
 * interface (GPIO1/GPIO2 = SCL_I2C2/SDA_I2C2 in this NVM, wired to
 * MCU_I2C0, SLVUCI2A Table 2-5) and "I2C1 interface no longer has access
 * to the Watchdog registers" (SLVSEA7B 8.5).  TI's Linux driver addresses
 * a page as client address + page (tps6594-i2c.c: 0x48 + 4 = 0x4c on
 * WKUP_I2C0).  The behaviour cases use whichever answers, TI's data sheet
 * place first; /board-indep/pmic/wd/page-address reports where it is.
 */
static uint64_t pm_wd_bus;
static uint8_t pm_wd_addr;

static inline bool pm_wd_find(QTestState *qts)
{
    if (bi2c_probe(qts, BI2C_MCU0, PM_WD_ADDR)) {
        pm_wd_bus = BI2C_MCU0;
        pm_wd_addr = PM_WD_ADDR;
        return true;
    }
    if (bi2c_probe(qts, BI2C_WKUP0, PM_ADDR + 4)) {
        pm_wd_bus = BI2C_WKUP0;
        pm_wd_addr = PM_ADDR + 4;
        return true;
    }
    pm_wd_bus = 0;
    return false;
}

static inline int wd_rd(QTestState *qts, uint8_t reg)
{
    return bi2c_read(qts, pm_wd_bus, pm_wd_addr, reg);
}

static inline bool wd_wr(QTestState *qts, uint8_t reg, uint8_t v)
{
    return bi2c_write(qts, pm_wd_bus, pm_wd_addr, reg, v);
}

/* Write 1 to every W1C interrupt bit (8.3.9), watchdog and RTC included. */
static inline void pm_clear_ints(QTestState *qts)
{
    static const uint8_t w1c[] = {
        0x5c, 0x5d, 0x5e, 0x60, 0x61, 0x62, INT_GPIO, INT_GPIO1_8,
        INT_STARTUP, INT_MISC, INT_MODERATE_ERR, INT_SEVERE_ERR, INT_FSM_ERR,
        INT_COMM_ERR, INT_READBACK_ERR, INT_ESM,
    };

    for (size_t i = 0; i < ARRAY_SIZE(w1c); i++) {
        pm_wr(qts, w1c[i], 0xff);
    }
    pm_wr(qts, RTC_STATUS, 0x60);
    if (pm_wd_bus) {
        wd_wr(qts, WD_ERR_STATUS, 0xff);
    }
}

static inline void pm_pin(QTestState *qts, const char *name, int n, int lvl)
{
    qtest_set_irq_in(qts, PMIC, name, n, lvl);
}

/* GPIOn pin, n = 1..11 */
static inline void pm_gpio(QTestState *qts, int n, int lvl)
{
    pm_pin(qts, "gpio", n - 1, lvl);
}

/* SLVUCI2A 6.1/6.2.1: keep ACTIVE: set NSLEEP1B/2B, clear the start-up
 * interrupts. */
static inline void pm_stay_active(QTestState *qts)
{
    pm_wrm(qts, FSM_NSLEEP_TRIGGERS, 0x03, 0xfc);
    pm_wr(qts, INT_MISC, 0x01);
    pm_wr(qts, INT_STARTUP, 0x26);
}

#endif
