/*
 * J784S4 EVM board: TPS6594-Q1 PMIC-A behaviour seen at its reset pins
 * and registers, from TI's documents: the TPS6594133A-Q1's power sequences with
 * their delays and the warm resets.
 *
 * Sources: TI SLVUCI2A ("Powering Jacinto J7 SoC Family For Isolated Power
 * Groups With TPS6594133A-Q1 PMIC"):
 * 5.3.2 with Figure 5-3 (TO_STANDBY), 5.3.3 with Figure 5-4
 * (ACTIVE_TO_WARM), 5.3.4 with Figure 5-5 (ESM_SOC_ERROR), 5.3.6 with
 * Figure 5-8 (MCU_TO_WARM), Table 4-3/4-4 (NVM voltages); TI SLVSEA7B
 * (TPS6594-Q1 data sheet, downloads/tps6594/md/slvsea7): 8.3.12.1 (ESM),
 * 8.4.1.3.1, 8.7.1 ENABLE_DRV_STAT, RECOV_CNT_REG_1/2, INT_MODERATE_ERR,
 * ESM_x_MODE_CFG, MASK_ESM.
 *
 * The pins are read where software sees them, ENABLE_DRV_STAT bits 2:1
 * (NRSTOUT_SOC_IN, NRSTOUT_IN: "level of the pin", 8.7.1), with the
 * J784S4's I2C bus timing off so that a read takes no guest time and the
 * sampling step is the step of the virtual clock. The reset line of the
 * warm reset under test is intercepted (irq_intercept_out), so that the
 * board does not reset the SoC (and its I2C controller) at the pin's fall:
 * the PMIC is observed alone. The independent cases of these rows
 * (tests/qtest/indep/board-indep-pmic-pfsm-test.c) sample through
 * 100 kHz I2C reads of about 0.4 ms each and the board's resets; see the
 * rows' notes.
 *
 * Copyright (c) 2026 Vectorfield
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "libqtest.h"
#include "qobject/qdict.h"

#define WKUP_I2C0       0x42120000ULL   /* PMIC-A I2C1, 0x48 */
#define MCU_I2C0        0x40b00000ULL   /* PMIC-A I2C2, 0x12 (page 4) */
#define I2C_SYSC        0x10
#define I2C_IRQSTATUS_RAW 0x24
#define I2C_SYSS        0x90
#define I2C_CNT         0x98
#define I2C_DATA        0x9c
#define I2C_CON         0xa4
#define I2C_SA          0xac
#define I2C_SYSC_SRST   (1 << 1)
#define I2C_STAT_NACK   (1 << 1)
#define I2C_CON_EN      (1 << 15)
#define I2C_CON_MST     (1 << 10)
#define I2C_CON_TRX     (1 << 9)
#define I2C_CON_STP     (1 << 1)
#define I2C_CON_STT     (1 << 0)

#define PMIC_PATH       "/machine/pmic-a"
#define PM              0x48            /* SLVUCI2A Table 4-11 I2C1_ID */
#define PM_WD           0x12            /* I2C2_ID: page 4 */

/* SLVSEA7B Table 8-23 (page 0) */
#define BUCK1_CTRL      0x04
#define BUCK3_CTRL      0x08
#define BUCK4_CTRL      0x0a
#define BUCK5_CTRL      0x0c
#define BUCK3_VOUT_1    0x12
#define BUCK5_VOUT_1    0x16
#define LDO1_CTRL       0x1d
#define LDO2_CTRL       0x1e
#define LDO3_CTRL       0x1f
#define LDO4_CTRL       0x20
#define LDO1_VOUT       0x23
#define GPIO_OUT_1      0x3d
#define GPIO_OUT_2      0x3e
#define MASK_ESM        0x59
#define INT_STARTUP     0x65
#define INT_MISC        0x66
#define INT_MODERATE_ERR 0x67
#define INT_ESM         0x6c
#define CONFIG_1        0x7d
#define ENABLE_DRV_REG  0x80
#define ENABLE_DRV_STAT 0x82
#define RECOV_CNT_REG_1 0x83
#define RECOV_CNT_REG_2 0x84
#define FSM_I2C_TRIGGERS 0x85
#define FSM_NSLEEP_TRIGGERS 0x86
#define ESM_MCU_START   0x8f
#define ESM_MCU_DELAY1  0x90
#define ESM_MCU_DELAY2  0x91
#define ESM_MCU_MODE    0x92
#define ESM_SOC_START   0x98
#define ESM_SOC_DELAY1  0x99
#define ESM_SOC_DELAY2  0x9a
#define ESM_SOC_MODE    0x9b
#define ESM_SOC_HMAX    0x9c
#define ESM_SOC_HMIN    0x9d
#define ESM_SOC_LMAX    0x9e
#define ESM_SOC_LMIN    0x9f
#define ESM_SOC_ERR_CNT 0xa0
#define ESM_SOC_PIN_INT 0x01
#define RTC_CTRL_2      0xc3
#define SCRATCH_PAD_REG_2 0xca
#define WD_THR_CFG      0x09            /* page 4 */

/* ENABLE_DRV_STAT (8.7.1.123) */
#define ST_FORCE_EN_DRV_LOW 0x08
#define ST_NRSTOUT_SOC  0x04
#define ST_NRSTOUT      0x02
#define ST_BOTH         (ST_NRSTOUT | ST_NRSTOUT_SOC)
/* INT_ESM (8.7.1.102) */
#define ESM_MCU_RST_INT 0x20
#define ESM_SOC_RST_INT 0x04

/* rails: the EN bit (bit 0) of BUCKn_CTRL / LDOn_CTRL; BUCK12 is BUCK1 */
#define R_B12   0x01
#define R_B3    0x02
#define R_B4    0x04
#define R_B5    0x08
#define R_L1    0x10
#define R_L2    0x20
#define R_L3    0x40
#define R_L4    0x80
#define R_ALL   0xff

/* ESM0 (MAIN_ESM0, TRM SPRUJ52E 12.10.2; sheet 115), 125 MHz: 8 ns a clock */
#define ESM0            0x00700000ULL
#define ESM_PIN_CTRL    0x40
#define ESM_PIN_STS     0x44
#define ESM_PIN_CNTR_PRE 0x4c
#define ESM_PWMH_PRE    0x54
#define ESM_PWML_PRE    0x5c
#define ESM_G0_RAW      0x400
#define ESM_G0_PIN_EN_SET 0x414

#define US      ((int64_t)1000)
#define MS      (1000 * US)

static uint64_t bus_of(uint8_t addr)
{
    return addr == PM_WD ? MCU_I2C0 : WKUP_I2C0;
}

static bool tx(QTestState *qts, uint8_t addr, const uint8_t *b, int n,
               bool stop)
{
    uint64_t base = bus_of(addr);

    qtest_writew(qts, base + I2C_SA, addr);
    qtest_writew(qts, base + I2C_CNT, n);
    qtest_writew(qts, base + I2C_CON, I2C_CON_EN | I2C_CON_MST | I2C_CON_TRX |
                 I2C_CON_STT | (stop ? I2C_CON_STP : 0));
    for (int i = 0; i < n; i++) {
        qtest_writew(qts, base + I2C_DATA, b[i]);
    }
    return !(qtest_readw(qts, base + I2C_IRQSTATUS_RAW) & I2C_STAT_NACK);
}

static uint8_t rd_at(QTestState *qts, uint8_t addr, uint8_t reg)
{
    uint64_t base = bus_of(addr);

    g_assert_true(tx(qts, addr, &reg, 1, false));
    qtest_writew(qts, base + I2C_CNT, 1);
    qtest_writew(qts, base + I2C_CON,
                 I2C_CON_EN | I2C_CON_MST | I2C_CON_STT | I2C_CON_STP);
    return qtest_readw(qts, base + I2C_DATA) & 0xff;
}

static void wr_at(QTestState *qts, uint8_t addr, uint8_t reg, uint8_t v)
{
    uint8_t b[2] = { reg, v };

    g_assert_true(tx(qts, addr, b, 2, true));
}

static uint8_t rd(QTestState *qts, uint8_t reg)
{
    return rd_at(qts, PM, reg);
}

static void wr(QTestState *qts, uint8_t reg, uint8_t v)
{
    wr_at(qts, PM, reg, v);
}

/* SLVUCI2A Table 6-1 "write addr:reg:data:mask": keep the bits of keep */
static void wrm(QTestState *qts, uint8_t reg, uint8_t v, uint8_t keep)
{
    wr(qts, reg, (rd(qts, reg) & keep) | v);
}

static void i2c_reset(QTestState *qts, uint64_t base)
{
    qtest_writew(qts, base + I2C_SYSC, I2C_SYSC_SRST);
    (void)qtest_readw(qts, base + I2C_SYSS);
}

/*
 * Power-up done: the start-up interrupts (BIST_PASS_INT, ENABLE_INT) are
 * cleared and NSLEEP1B/2B set, which keeps ACTIVE (SLVUCI2A 6.1, 6.2,
 * Table 6-2), as TI's Linux tps6594-core does at probe.
 */
static QTestState *start(void)
{
    QTestState *qts = qtest_init("-global ti-k3-i2c.bus-timing=off "
                                 "-machine j784s4-evm -display none "
                                 "-no-shutdown -rtc clock=vm");

    i2c_reset(qts, WKUP_I2C0);
    i2c_reset(qts, MCU_I2C0);
    wrm(qts, FSM_NSLEEP_TRIGGERS, 0x03, 0xfc);
    wr(qts, INT_MISC, 0x01);
    wr(qts, INT_STARTUP, 0x26);
    return qts;
}

static unsigned rails(QTestState *qts)
{
    static const uint8_t reg[8] = {
        BUCK1_CTRL, BUCK3_CTRL, BUCK4_CTRL, BUCK5_CTRL,
        LDO1_CTRL, LDO2_CTRL, LDO3_CTRL, LDO4_CTRL,
    };
    unsigned r = 0;

    for (int i = 0; i < 8; i++) {
        if (rd(qts, reg[i]) & 1) {
            r |= 1u << i;
        }
    }
    return r;
}

static char *fsm_state(QTestState *qts)
{
    QDict *rsp = qtest_qmp(qts, "{ 'execute': 'qom-get', 'arguments': "
                           "{ 'path': %s, 'property': 'fsm-state' } }",
                           PMIC_PATH);
    char *s;

    g_assert(qdict_haskey(rsp, "return"));
    s = g_strdup(qdict_get_str(rsp, "return"));
    qobject_unref(rsp);
    return s;
}

static void assert_state(QTestState *qts, const char *want)
{
    g_autofree char *s = fsm_state(qts);

    g_assert_cmpstr(s, ==, want);
}

/*
 * ESM_MCU in level mode, delay-1 and delay-2 one step each, started in
 * the order of TI's U-Boot esm_pmic.c (clear, configure, unmask, start);
 * the SoC ESM's interrupts masked (MASK_ESM, 8.7.1.83).
 */
static void esm_mcu_start(QTestState *qts)
{
    qtest_set_irq_in(qts, PMIC_PATH, "nerr-mcu", 0, 1);
    wr(qts, INT_ESM, 0x3f);
    wr(qts, ESM_MCU_DELAY1, 1);
    wr(qts, ESM_MCU_DELAY2, 1);
    wr(qts, ESM_MCU_MODE, 0x40);            /* ESM_MCU_EN, level mode */
    wr(qts, MASK_ESM, 0x07);
    wr(qts, ESM_MCU_START, 0x01);
}

/*
 * Sample ENABLE_DRV_STAT every step for span after the error: per reset
 * pin the time it was low (ns) and the first and last sample it was low
 * at; while nRSTOUT is low, whether FORCE_EN_DRV_LOW and ENABLE_DRV were
 * seen set.
 */
typedef struct Pulse {
    int64_t low[2];             /* [0] nRSTOUT, [1] nRSTOUT_SOC */
    int64_t first[2];
    int64_t last[2];
    bool force_low_seen;        /* FORCE_EN_DRV_LOW while low */
    bool en_drv_seen;           /* ENABLE_DRV read 1 while low */
} Pulse;

static void sample(QTestState *qts, int64_t span, int64_t step, Pulse *p)
{
    memset(p, 0, sizeof(*p));
    p->first[0] = p->first[1] = p->last[0] = p->last[1] = -1;
    for (int64_t t = 0; t < span; t += step) {
        uint8_t st = rd(qts, ENABLE_DRV_STAT);

        for (int k = 0; k < 2; k++) {
            if (!(st & (k ? ST_NRSTOUT_SOC : ST_NRSTOUT))) {
                p->low[k] += step;
                if (p->first[k] < 0) {
                    p->first[k] = t;
                }
                p->last[k] = t;
            }
        }
        if (!(st & ST_NRSTOUT)) {
            if (st & ST_FORCE_EN_DRV_LOW) {
                p->force_low_seen = true;
            }
            if (rd(qts, ENABLE_DRV_REG) & 1) {
                p->en_drv_seen = true;
            }
        }
        qtest_clock_step(qts, step);
    }
}

/*
 * B-PFSM-18.  SLVUCI2A 5.3.3 ACTIVE_TO_WARM (an ESM_MCU error in ACTIVE,
 * Table 5-1 trigger 7): "the nRSTOUT and nRSTOUT_SOC signals are driven
 * low and the recovery count (register RECOV_CNT_REG_1) increments. Then,
 * all BUCKs and LDOs are reset to their default voltages. The PMIC remains
 * in the ACTIVE state"; "GPIOs do not reset during the sequence"; "Set
 * FORCE_EN_DRV_LOW" first and "At the end of the sequence the
 * 'FORCE_EN_DRV_LOW' bit is cleared"; Figure 5-4: both resets at 0 us and
 * high again at 2000 us. NVM voltages: Table 4-3 BUCK3_VOUT_1 0x41,
 * Table 4-4 LDO1_VSET 0x1c (LDO1_VOUT 0x38).
 */
static void test_warm_reset_active(void)
{
    QTestState *qts = start();
    Pulse p;
    uint8_t v;

    qtest_irq_intercept_out_named(qts, PMIC_PATH, "nrstout");
    /* WD_EN 0 (8.7.1.193): ENABLE_DRV may be set with the ESM started */
    v = rd_at(qts, PM_WD, WD_THR_CFG);
    wr_at(qts, PM_WD, WD_THR_CFG, v & ~0x40);
    wr(qts, BUCK3_VOUT_1, 0x55);
    wr(qts, LDO1_VOUT, 0x34);
    wrm(qts, GPIO_OUT_1, 0x10, 0xef);           /* GPIO5 high */
    wr(qts, SCRATCH_PAD_REG_2, 0x5a);
    g_assert_cmphex(rd(qts, RECOV_CNT_REG_1) & 0x0f, ==, 0);
    esm_mcu_start(qts);
    wr(qts, ENABLE_DRV_REG, 0x01);
    g_assert_cmphex(rd(qts, ENABLE_DRV_REG) & 1, ==, 1);
    g_assert_cmphex(rd(qts, ENABLE_DRV_STAT) & ST_BOTH, ==, ST_BOTH);

    qtest_set_irq_in(qts, PMIC_PATH, "nerr-mcu", 0, 0);
    sample(qts, 20 * MS, 100 * US, &p);
    qtest_set_irq_in(qts, PMIC_PATH, "nerr-mcu", 0, 1);

    /* both low together for 2 ms, released together */
    g_assert_cmpint(p.first[0], >=, 0);
    g_assert_cmpint(p.first[0], ==, p.first[1]);
    g_assert_cmpint(p.last[0], ==, p.last[1]);
    g_assert_cmpint(p.low[0], >=, 1900 * US);
    g_assert_cmpint(p.low[0], <=, 2100 * US);
    g_assert_cmpint(p.low[1], ==, p.low[0]);
    g_assert_true(p.force_low_seen);
    g_assert_false(p.en_drv_seen);
    g_assert_true(qtest_get_irq(qts, 0));       /* nRSTOUT rose again */

    g_assert_cmphex(rd(qts, ENABLE_DRV_STAT) & ST_BOTH, ==, ST_BOTH);
    assert_state(qts, "ACTIVE");
    g_assert_cmphex(rails(qts), ==, R_ALL);
    g_assert_cmphex(rd(qts, RECOV_CNT_REG_1) & 0x0f, ==, 1);
    g_assert_cmphex(rd(qts, BUCK3_VOUT_1), ==, 0x41);
    g_assert_cmphex(rd(qts, LDO1_VOUT), ==, 0x38);
    g_assert_cmphex(rd(qts, GPIO_OUT_1) & 0x10, ==, 0x10);
    g_assert_cmphex(rd(qts, SCRATCH_PAD_REG_2), ==, 0x5a);
    g_assert_cmphex(rd(qts, ENABLE_DRV_REG) & 1, ==, 0);
    g_assert_cmphex(rd(qts, ENABLE_DRV_STAT) & ST_FORCE_EN_DRV_LOW, ==, 0);
    g_assert_cmphex(rd(qts, INT_ESM) & ESM_MCU_RST_INT, ==, ESM_MCU_RST_INT);
    qtest_quit(qts);
}

/*
 * B-PFSM-19.  SLVUCI2A 5.3.6 MCU_TO_WARM (Table 5-1 trigger 10): "The
 * event and sequence originate from the MCU_ONLY state and stays in the
 * MCU_ONLY state. In the sequence, the recover counter ... is incremented
 * and the nRSTOUT (MCU_PORz) signal is driven low. The MCU relevant BUCK
 * and LDOs are reset to their default voltages ..., and finally the
 * MCU_PORz signal is set high after 2ms" (Figure 5-8: nRSTOUT 0 us and
 * 2000 us; LDO1, LDO4, LDO2, BUCK5, BUCK12). MCU ONLY by NSLEEP1B 0,
 * NSLEEP2B 1 with I2C_7 (DDR retention: BUCK12 kept), SLVUCI2A 5.3.7,
 * Table 6-2; nRSTOUT_SOC low there.
 */
static void test_warm_reset_mcu_only(void)
{
    QTestState *qts = start();
    Pulse p;

    qtest_irq_intercept_out_named(qts, PMIC_PATH, "nrstout");
    wrm(qts, FSM_I2C_TRIGGERS, 0x80, 0x70);     /* TRIGGER_I2C_7 */
    wrm(qts, FSM_NSLEEP_TRIGGERS, 0x02, 0xfc);
    qtest_clock_step(qts, 100 * MS);
    assert_state(qts, "MCU_ONLY");
    g_assert_cmphex(rd(qts, ENABLE_DRV_STAT) & ST_BOTH, ==, ST_NRSTOUT);
    wr(qts, BUCK5_VOUT_1, 0x55);
    wr(qts, LDO1_VOUT, 0x34);
    esm_mcu_start(qts);

    qtest_set_irq_in(qts, PMIC_PATH, "nerr-mcu", 0, 0);
    sample(qts, 20 * MS, 100 * US, &p);
    qtest_set_irq_in(qts, PMIC_PATH, "nerr-mcu", 0, 1);

    g_assert_cmpint(p.first[0], >=, 0);
    g_assert_cmpint(p.low[0], >=, 1900 * US);
    g_assert_cmpint(p.low[0], <=, 2100 * US);
    g_assert_cmpint(p.low[1], ==, 20 * MS);     /* SoC kept off */
    g_assert_true(qtest_get_irq(qts, 0));

    g_assert_cmphex(rd(qts, ENABLE_DRV_STAT) & ST_BOTH, ==, ST_NRSTOUT);
    assert_state(qts, "MCU_ONLY");
    g_assert_cmphex(rails(qts), ==, R_B12 | R_B5 | R_L1 | R_L2 | R_L4);
    g_assert_cmphex(rd(qts, RECOV_CNT_REG_1) & 0x0f, ==, 1);
    g_assert_cmphex(rd(qts, BUCK5_VOUT_1), ==, 0x41);
    g_assert_cmphex(rd(qts, LDO1_VOUT), ==, 0x38);
    qtest_quit(qts);
}

/*
 * B-PFSM-21.  SLVUCI2A 5.3.4 ESM_SOC_ERROR (Table 5-1 trigger 8): "the
 * nRSTOUT_SOC signal is driven low and then driven high again after
 * 200 us. There is no change to the power rails" (Figure 5-5); nRSTOUT is
 * not in the sequence. ESM_SoC in level mode as ESM_MCU above
 * (8.3.12.1, ESM_SOC_MODE_CFG).
 */
static void test_esm_soc_error_pulse(void)
{
    QTestState *qts = start();
    Pulse p;

    qtest_irq_intercept_out_named(qts, PMIC_PATH, "nrstout-soc");
    wr(qts, BUCK3_VOUT_1, 0x55);
    qtest_set_irq_in(qts, PMIC_PATH, "nerr-soc", 0, 1);
    wr(qts, INT_ESM, 0x3f);
    wr(qts, ESM_SOC_DELAY1, 1);
    wr(qts, ESM_SOC_DELAY2, 1);
    wr(qts, ESM_SOC_MODE, 0x40);
    wr(qts, MASK_ESM, 0x38);
    wr(qts, ESM_SOC_START, 0x01);

    qtest_set_irq_in(qts, PMIC_PATH, "nerr-soc", 0, 0);
    sample(qts, 10 * MS, 10 * US, &p);
    qtest_set_irq_in(qts, PMIC_PATH, "nerr-soc", 0, 1);

    g_assert_cmpint(p.first[1], >=, 0);
    g_assert_cmpint(p.low[1], >=, 190 * US);
    g_assert_cmpint(p.low[1], <=, 210 * US);
    g_assert_cmpint(p.low[0], ==, 0);           /* nRSTOUT stays high */
    g_assert_true(qtest_get_irq(qts, 0));

    g_assert_cmphex(rd(qts, ENABLE_DRV_STAT) & ST_BOTH, ==, ST_BOTH);
    assert_state(qts, "ACTIVE");
    g_assert_cmphex(rails(qts), ==, R_ALL);
    g_assert_cmphex(rd(qts, BUCK3_VOUT_1), ==, 0x55);
    g_assert_cmphex(rd(qts, INT_ESM) & ESM_SOC_RST_INT, ==, ESM_SOC_RST_INT);
    qtest_quit(qts);
}

/*
 * B-PFSM-17.  SLVUCI2A 5.3.2, Figure 5-3 (TO_STANDBY): nRSTOUT_SOC,
 * nRSTOUT, GPIO6, GPIO5 0 us; BUCK12, BUCK3 500 us; LDO3 1000 us; BUCK5
 * 2000 us; BUCK4, LDO1, LDO4 3000 us; GPIO9, LDO2 3500 us. The OFF
 * request is TRIGGER_I2C_0 with both NSLEEP masks set and LP_STANDBY_SEL
 * 0 (SLVUCI2A 6.3, Table 5-1 notes 3 and 8). GPIO5 and GPIO6 are set
 * first so that their fall at 0 us shows.
 */
static void test_to_standby_timing(void)
{
    QTestState *qts = start();
    static const struct {
        int64_t at;
        unsigned on;
        bool g9;
    } t[] = {
        { 250 * US, R_ALL, true },
        { 750 * US, R_ALL & ~(R_B12 | R_B3), true },
        { 1250 * US, R_B4 | R_B5 | R_L1 | R_L2 | R_L4, true },
        { 2250 * US, R_B4 | R_L1 | R_L2 | R_L4, true },
        { 3250 * US, R_L2, true },
        { 3750 * US, 0, false },
    };
    int64_t now = 0;

    wrm(qts, GPIO_OUT_1, 0x30, 0xcf);           /* GPIO5, GPIO6 high */
    g_assert_cmphex(rd(qts, GPIO_OUT_1) & 0x30, ==, 0x30);
    g_assert_cmphex(rails(qts), ==, R_ALL);
    wrm(qts, RTC_CTRL_2, 0x00, 0xf7);           /* LP_STANDBY_SEL 0 */
    wrm(qts, CONFIG_1, 0xc0, 0x3f);             /* NSLEEP1/2_MASK */
    wrm(qts, FSM_I2C_TRIGGERS, 0x01, 0xf0);     /* TRIGGER_I2C_0 */
    for (size_t i = 0; i < ARRAY_SIZE(t); i++) {
        qtest_clock_step(qts, t[i].at - now);
        now = t[i].at;
        g_test_message("at %" PRId64 " us: rails 0x%02x", now / US,
                       rails(qts));
        g_assert_cmphex(rails(qts), ==, t[i].on);
        g_assert_cmphex(rd(qts, ENABLE_DRV_STAT) & ST_BOTH, ==, 0);
        g_assert_cmphex(rd(qts, GPIO_OUT_1) & 0x30, ==, 0);
        g_assert_cmphex(rd(qts, GPIO_OUT_2) & 0x01, ==, t[i].g9 ? 1 : 0);
    }
    assert_state(qts, "STANDBY");
    qtest_quit(qts);
}

/*
 * B-PFSM-25.  SLVUCI2A 5.3.3 note: "If the recovery counter exceeds the
 * recovery count threshold the PMIC stays in the safe recovery state";
 * SLVSEA7B INT_MODERATE_ERR.RECOV_CNT_INT "RECOV_CNT has reached the
 * limit (RECOV_CNT_THR)", 8.4.1.3.1: "the device stays in the SAFE
 * RECOVERY state until VCCA voltage is below the VCCA_UVLO threshold and
 * the device is power cycled". RECOV_CNT_THR 1, two ESM_MCU warm resets:
 * the first (count 1, not above 1) is a warm reset, the second stays.
 * The power cycle is the machine reset (system_reset); the board, which
 * the PMIC switched off, was stopped (-no-shutdown).
 */
static void test_recov_cnt_threshold(void)
{
    QTestState *qts = start();

    qtest_irq_intercept_out_named(qts, PMIC_PATH, "nrstout");
    wrm(qts, RECOV_CNT_REG_2, 0x01, 0xf0);
    for (int k = 0; k < 2; k++) {
        esm_mcu_start(qts);
        qtest_set_irq_in(qts, PMIC_PATH, "nerr-mcu", 0, 0);
        qtest_clock_step(qts, 20 * MS);
        qtest_set_irq_in(qts, PMIC_PATH, "nerr-mcu", 0, 1);
        qtest_clock_step(qts, 100 * MS);
        if (k == 0) {
            g_assert_cmphex(rd(qts, ENABLE_DRV_STAT) & ST_BOTH, ==, ST_BOTH);
            g_assert_cmphex(rd(qts, RECOV_CNT_REG_1) & 0x0f, ==, 1);
            g_assert_cmphex(rd(qts, INT_MODERATE_ERR) & 0x08, ==, 0);
            assert_state(qts, "ACTIVE");
        }
    }
    assert_state(qts, "SAFE_RECOVERY");
    g_assert_cmphex(rd(qts, ENABLE_DRV_STAT) & ST_BOTH, ==, 0);
    g_assert_cmphex(rails(qts), ==, 0);
    g_assert_cmphex(rd(qts, INT_MODERATE_ERR) & 0x08, ==, 0x08);
    qtest_clock_step(qts, 5000 * MS);
    assert_state(qts, "SAFE_RECOVERY");
    g_assert_cmphex(rd(qts, ENABLE_DRV_STAT) & ST_BOTH, ==, 0);

    qtest_system_reset(qts);                    /* the power cycle */
    i2c_reset(qts, WKUP_I2C0);
    assert_state(qts, "ACTIVE");
    g_assert_cmphex(rd(qts, ENABLE_DRV_STAT) & ST_BOTH, ==, ST_BOTH);
    g_assert_cmphex(rails(qts), ==, R_ALL);
    qtest_quit(qts);
}

/*
 * ESM0's error pin in PWM mode watched by PMIC-A's ESM_SoC in PWM mode, on
 * the EVM's wiring (SOC_SAFETY_ERRORn -> nERR_SoC, SLVUCI2A Table 2-5).
 * TRM SPRUJ52E 12.10.2.3.4: "an external monitoring device (e.g. a PMIC)
 * that is watching for a toggling signal will see an error" when the pin
 * stops toggling; SLVSEA7B 8.3.12.1.2: pulses inside HMIN..HMAX and
 * LMIN..LMAX are good (the counter stays 0), a pin held past HMAX or LMAX is
 * a bad event (+2) each time, ESM_SOC_PIN_INT above ESM_SOC_ERR_CNT_TH.
 * ESM0: 1 ms high, 1 ms low (125000 clocks each); the PMIC: 0.99 ms to
 * 3.0 ms both ways, threshold 5, delay-1 and delay-2 the longest (522 ms),
 * so no ESM_SoC reset has started at the end (nRSTOUT_SOC intercepted).
 * The PMIC's input is driven only by the SoC's pin here.
 */
static void test_esm0_pwm_to_pmic(void)
{
    QTestState *qts = start();
    uint32_t pin;

    qtest_irq_intercept_out_named(qts, PMIC_PATH, "nrstout-soc");
    wr(qts, INT_ESM, 0x3f);
    wr(qts, ESM_SOC_DELAY1, 0xff);
    wr(qts, ESM_SOC_DELAY2, 0xff);
    wr(qts, ESM_SOC_HMAX, 199);                 /* 3.0 ms */
    wr(qts, ESM_SOC_HMIN, 65);                  /* 0.99 ms */
    wr(qts, ESM_SOC_LMAX, 199);
    wr(qts, ESM_SOC_LMIN, 65);
    wr(qts, ESM_SOC_MODE, 0xc0 | 5);            /* PWM, EN, TH = 5 */
    wr(qts, MASK_ESM, 0x38);

    qtest_writel(qts, ESM0 + ESM_PWMH_PRE, 125000);
    qtest_writel(qts, ESM0 + ESM_PWML_PRE, 125000);
    qtest_writel(qts, ESM0 + ESM_PIN_CNTR_PRE, 125000);
    qtest_writel(qts, ESM0 + ESM_G0_PIN_EN_SET, 1u << 5);
    g_assert_cmphex(qtest_readl(qts, ESM0 + ESM_PIN_STS), ==, 1);
    wr(qts, ESM_SOC_START, 0x01);
    qtest_writel(qts, ESM0 + ESM_PIN_CTRL, 0xf0);   /* PWM_EN 0xF */

    /* the pin toggles every 1 ms; the PMIC counts no error */
    qtest_clock_step(qts, 500 * US);
    for (int k = 0; k < 20; k++) {
        g_assert_cmphex(qtest_readl(qts, ESM0 + ESM_PIN_STS), ==,
                        (k & 1) ? 0 : 1);
        qtest_clock_step(qts, 1 * MS);
    }
    g_assert_cmphex(rd(qts, ESM_SOC_ERR_CNT), ==, 0);
    g_assert_cmphex(rd(qts, INT_ESM) & 0x07, ==, 0);

    /* an error: ESM0's pin stops toggling, the PMIC sees it */
    pin = qtest_readl(qts, ESM0 + ESM_PIN_STS);
    qtest_writel(qts, ESM0 + ESM_G0_RAW, 1u << 5);
    qtest_clock_step(qts, 20 * MS);
    g_assert_cmphex(qtest_readl(qts, ESM0 + ESM_PIN_STS), ==, pin);
    g_assert_cmpuint(rd(qts, ESM_SOC_ERR_CNT), >, 5);
    g_assert_cmphex(rd(qts, INT_ESM) & ESM_SOC_PIN_INT, ==, ESM_SOC_PIN_INT);
    /* still in delay-1: no reset yet (ESM_SOC_RST_INT clear) */
    g_assert_cmphex(rd(qts, INT_ESM) & ESM_SOC_RST_INT, ==, 0);
    qtest_quit(qts);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    qtest_add_func("/j784s4-pmic/warm-reset-active", test_warm_reset_active);
    qtest_add_func("/j784s4-pmic/warm-reset-mcu-only",
                   test_warm_reset_mcu_only);
    qtest_add_func("/j784s4-pmic/esm-soc-error-pulse",
                   test_esm_soc_error_pulse);
    qtest_add_func("/j784s4-pmic/to-standby-timing", test_to_standby_timing);
    qtest_add_func("/j784s4-pmic/recov-cnt-threshold",
                   test_recov_cnt_threshold);
    qtest_add_func("/j784s4-pmic/esm0-pwm-to-pmic", test_esm0_pwm_to_pmic);
    return g_test_run();
}
